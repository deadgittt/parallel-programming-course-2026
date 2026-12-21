// версия на корутинах: ./run.sh --impl coro --rate 25
#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "stage2_common.hpp"

namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;

class coroutine_aggregator : public lab3::aggregator {
    // данные одного поиска сохраняются на всё время ожидания ответов
    struct search_state {
        std::shared_ptr<const lab3::search> request;
        std::function<void(lab3::answer)> done;
        stage2::prepared_search prepared;
        std::vector<lab3::price_result> replies;
        // каждой активной операции нужен собственный сигнал отмены
        std::vector<std::shared_ptr<asio::cancellation_signal>> cancellations;
        asio::steady_timer timer;
        lab3::clock::time_point stop_at;
        std::size_t pending;
        bool closing = false;
        bool finished = false;

        search_state(asio::io_context& control, std::shared_ptr<const lab3::search> s,
                     std::function<void(lab3::answer)> callback)
            : request(std::move(s)),
              done(std::move(callback)),
              prepared(stage2::prepare_search(*request)),
              replies(prepared.keys.size()),
              cancellations(prepared.keys.size()),
              timer(control),
              stop_at(request->deadline - 10ms),
              pending(prepared.keys.size())
        {}
    };

    // одна задача запрашивает цены по одному ключу конкретного поиска
    struct task {
        std::shared_ptr<search_state> state;
        std::size_t key_index;
        int attempt = 0;
    };

public:
    explicit coroutine_aggregator(lab3::kit& kit)
        : kit_(kit),
        retries_(kit.int_option("retries", 2)),
        work_(asio::make_work_guard(control_)) 
    {
        if (retries_ < 0) {
            throw std::invalid_argument("retries must be nonnegative");
        }
        for (const auto& [airline, limit] : kit_.limits) {
            if (limit <= 0) {
                throw std::invalid_argument("airline limit must be positive");
            }
            in_flight_[airline] = 0;
        }
        coordinator_ = std::jthread([this] {
            control_.run();
        });
    }

    ~coroutine_aggregator() override {
        asio::post(control_, [this] {
            stopping_ = true;
            // close_search может удалить поиск из searches_, поэтому обходим копию указателей
            std::vector<std::shared_ptr<search_state>> active;
            for (const auto& [id, state] : searches_) {
                active.push_back(state);
            }
            for (const auto& state : active) {
                close_search(state);
            }
            if (searches_.empty()) {
                work_.reset();
            }
        });
        // координатор обработает завершения отменённых операций перед выходом
        coordinator_.join();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        // поток стенда передаёт подготовку поиска координатору
        asio::post(control_, [this, s = std::move(s), done = std::move(done)]() mutable {
            auto state = std::make_shared<search_state>(control_, std::move(s), std::move(done));
            searches_.emplace(state->request->id, state);
            for (std::size_t k = 0; k < state->prepared.keys.size(); ++k) {
                waiting_.push_back({state, k});
            }
            if (lab3::clock::now() >= state->stop_at) {
                close_search(state);
            } else if (state->pending == 0) {
                finish(state);
            } else {
                state->timer.expires_at(state->stop_at);
                state->timer.async_wait([this, state](boost::system::error_code error) {
                    if (!error) {
                        close_search(state);
                        dispatch();
                    }
                });
            }
            dispatch();
        });
    }

private:
    void dispatch() {
        while (!stopping_) {
            const auto next = std::find_if(waiting_.begin(), waiting_.end(), [this](const task& job) {
                const auto& airline = job.state->prepared.keys[job.key_index].airline;
                return in_flight_.at(airline) < kit_.limit(airline);
            });
            if (next == waiting_.end()) {
                break;
            }

            const auto job = *next;
            waiting_.erase(next);
            const auto& key = job.state->prepared.keys[job.key_index];
            // резервируем место до запуска корутины
            ++in_flight_.at(key.airline);
            // запускаем нашу неблокирующую поток корутину с коллбеком accept_reply
            start_request(job, [this, job](lab3::price_result reply) {
                accept_reply(job, std::move(reply));
            });
            // ответа не дожидаемся продолжаем выдавать задачи
        }
    }

    void accept_reply(const task& job, lab3::price_result reply) {
        const auto& state = job.state;
        state->cancellations[job.key_index].reset();
        --in_flight_.at(state->prepared.keys[job.key_index].airline);

        if (reply.k == lab3::price_result::kind::err && job.attempt < retries_ && !state->closing
            && lab3::clock::now() < state->stop_at) {
            // ключ ещё не завершён, повторная попытка снова пройдёт через лимиты
            waiting_.push_back({state, job.key_index, job.attempt + 1});
        } else {
            state->replies[job.key_index] = std::move(reply);
            --state->pending;
            if (state->pending == 0) {
                finish(state);
            }
        }
        // освободившееся место может использовать задача любого поиска
        dispatch();
    }

    void close_search(const std::shared_ptr<search_state>& state) {
        if (state->closing || state->finished) {
            return;
        }
        state->closing = true;
        std::erase_if(waiting_, [&](const task& job) {
            if (job.state != state) {
                return false;
            }
            --state->pending;
            return true;
        });
        for (const auto& slot : state->cancellations) {
            // удерживаем сигнал живым на время вызова обработчика отмены
            auto cancellation = slot;
            if (cancellation) {
                cancellation->emit(asio::cancellation_type::terminal);
            }
        }
        if (state->pending == 0) {
            finish(state);
        }
    }

    void finish(const std::shared_ptr<search_state>& state) {
        if (state->finished) {
            return;
        }
        state->finished = true;
        state->timer.cancel();
        auto answer = stage2::build_answer(*state->request, state->prepared, state->replies);
        searches_.erase(state->request->id);
        auto done = std::move(state->done);
        done(std::move(answer));
        if (stopping_ && searches_.empty()) {
            work_.reset();
        }
    }

    void start_request(task job,
                       std::function<void(lab3::price_result)> on_reply) {
        auto cancellation = std::make_shared<asio::cancellation_signal>();
        job.state->cancellations[job.key_index] = cancellation;
        asio::co_spawn(
            control_,
            request_price(job),
            asio::bind_cancellation_slot(cancellation->slot(),
            [state = job.state, cancellation, on_reply = std::move(on_reply)](
                std::exception_ptr error,
                lab3::price_result reply
            ) mutable {
                if (error) {
                    if (!state->closing) {
                        try {
                            std::rethrow_exception(error);
                        } catch (const std::exception& exception) {
                            std::cerr << "coroutine request: " << exception.what() << '\n';
                        } catch (...) {
                            std::cerr << "coroutine request: unknown exception\n";
                        }
                    }
                    reply = {};
                }
                // даже при исключении вызывающий код должен узнать о завершении попытки
                on_reply(std::move(reply));
            }));
    }

    // задача удерживает состояние поиска и его ключи на всё время ожидания
    asio::awaitable<lab3::price_result>
    request_price(
        task job
    ) {
        const auto& state = job.state;
        if (state->closing || lab3::clock::now() >= state->stop_at) {
            co_return lab3::price_result{};
        }
        const auto& key = state->prepared.keys[job.key_index];
        auto reply = co_await kit_.client.async_get(key, state->request->id);  // навешиваем co_await для асинхронности
        co_return reply; // тут звершим корутину и сделаем reply результатом её выполнения
    }

    // пула работников для асинхронщины вроде не надо (будут корутины)
    lab3::kit& kit_;
    const int retries_;
    asio::io_context control_;
    asio::executor_work_guard<asio::io_context::executor_type> work_;
    std::deque<task> waiting_;
    // активные запросы к каждой авиакомпании суммарно по всем поискам
    std::map<std::string, int> in_flight_;
    std::unordered_map<uint64_t, std::shared_ptr<search_state>> searches_;
    bool stopping_ = false;
    std::jthread coordinator_;
};

LAB3_REGISTER("coro", coroutine_aggregator);

}  // namespace
