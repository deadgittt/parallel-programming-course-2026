// блокирующий агрегатор: ./run.sh --impl blocking --rate 25 --opt pool=200
#include <algorithm>
#include <chrono>
#include <deque>
#include <future>
#include <iostream>
#include <map>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <unordered_map>

#include "stage2_common.hpp"

namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;

int pool_size(lab3::kit& kit) {
    const int value = kit.int_option("pool", 200);
    if (value <= 0) {
        throw std::invalid_argument("pool must be positive");
    }
    return value;
}

class blocking_aggregator : public lab3::aggregator {
    struct search_state {
        std::shared_ptr<const lab3::search> request;
        std::function<void(lab3::answer)> done;
        stage2::prepared_search prepared;
        std::vector<lab3::price_result> replies;
        asio::steady_timer timer;
        std::stop_source stop;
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
                timer(control),
                stop_at(request->deadline - 10ms),
                pending(prepared.keys.size())
        {}
    };

    struct task {
        std::shared_ptr<search_state> state;
        std::size_t key_index;
        int attempt = 0;
    };

public:
    explicit blocking_aggregator(lab3::kit& kit)
        : kit_(kit), 
        pool_size_(pool_size(kit)),
        retries_(kit.int_option("retries", 2)),
        work_(asio::make_work_guard(control_)),
        pool_(pool_size_)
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

    ~blocking_aggregator() override {
        // сначала прекращаем выдачу задач и отменяем активные запросы
        std::promise<void> closing;
        auto ready = closing.get_future();
        asio::post(control_, [this, &closing] {
            stopping_ = true;
            std::vector<std::shared_ptr<search_state>> active;
            for (const auto& [id, state] : searches_) {
                active.push_back(state);
            }
            for (const auto& state : active) {
                close_search(state);
            }
            closing.set_value();
        });
        ready.wait();

        // рабочие завершают get и передают последние результаты координатору
        pool_.join();
        work_.reset();
        coordinator_.join();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        // поток стенда только передаёт поиск координатору и сразу продолжает работу
        asio::post(control_, [this, s = std::move(s), done = std::move(done)]() mutable {
            auto state = std::make_shared<search_state>(control_, std::move(s), std::move(done));
            searches_.emplace(state->request->id, state);   // сохраняем в общей таблице активных поисков указатель на состояние данного поиска
            // далее для каждого уникального ключа данного поиска создаём по одной задаче и закидываем её в очередь
            for (std::size_t k = 0; k < state->prepared.keys.size(); ++k) {
                waiting_.push_back({state, k});
            }
            if (lab3::clock::now() >= state->stop_at) {
                close_search(state);
            } else if (state->pending == 0) {
                finish(state);
            } else {
                state->timer.expires_at(state->stop_at); // настраиваем таймер
                state->timer.async_wait([this, state](boost::system::error_code error) { // действие нп момент срабатывания таймера
                    if (!error) {
                        close_search(state);    // закрываем данный поиск по истечению таймера
                        dispatch();     // затем пробуем выдать доступные задачи из общей очереди (для других поисков)
                    }
                });
            }
            dispatch();     // запускаем выдачу задач после настройки таймера (а не после его срабатывания)
        });
    }

private:
    void dispatch() {
        while (!stopping_ && running_ < pool_size_) {
            // занятая авиакомпания не мешает выдавать задачи к остальным
            const auto next = std::find_if(
                waiting_.begin(),
                waiting_.end(),
                [this](const task& job) {
                    const auto& airline =
                        job.state->prepared.keys[job.key_index].airline;
                    return in_flight_.at(airline) < kit_.limit(airline);
            });
            if (next == waiting_.end()) {
                break;
            }
            const auto job = *next;
            waiting_.erase(next);
            ++running_;
            ++in_flight_.at(job.state->prepared.keys[job.key_index].airline);

            // лямбда джобы передаётся постом в пул, один из потоков её возмьмёт
            asio::post(pool_, [this, job] {
                lab3::price_result reply;
                const auto& state = job.state;
                const auto left = state->stop_at - lab3::clock::now();
                try {
                    if (left > lab3::clock::duration::zero() && !state->stop.stop_requested()) {
                        const auto& key = state->prepared.keys[job.key_index];
                        // поток пула остаётся занят до ответа или таймаута на блокирующем методе клиента
                        reply = kit_.client.get(key, state->request->id,
                                               std::chrono::duration_cast<std::chrono::nanoseconds>(left),
                                               state->stop.get_token());
                    }
                } catch (const std::exception& error) {
                    std::cerr << "airline client: " << error.what() << '\n';
                }
                asio::post(control_, [this, job, reply = std::move(reply)]() mutable {
                    accept_reply(job, std::move(reply));
                });
            });
        }
    }

    void accept_reply(const task& job, lab3::price_result reply) {
        const auto& state = job.state;
        --running_;
        --in_flight_.at(state->prepared.keys[job.key_index].airline);

        if (reply.k == lab3::price_result::kind::err && job.attempt < retries_ && !state->closing
            && lab3::clock::now() < state->stop_at) {
            waiting_.push_back({state, job.key_index, job.attempt + 1});
        } else {
            state->replies[job.key_index] = std::move(reply);
            --state->pending;
            if (state->pending == 0) {      // все ключи обработаны (или таймаут) можно собирать ответ
                finish(state);
            }
        }
        dispatch();     // снова пробуем выдать задачи из очереди
    }

    void close_search(const std::shared_ptr<search_state>& state) {
        if (state->closing || state->finished) {
            return;
        }
        state->closing = true;
        state->stop.request_stop();     // завершаем уже выданные
        std::erase_if(waiting_, [&](const task& job) {  // удаляем ещё не выданные (waiting_)
            if (job.state != state) {
                return false;
            }
            --state->pending;
            return true;
        });
        // pending теперь учитывает только get, которые ещё должны закончиться отменой или ответом
        if (state->pending == 0) {
            finish(state);
        }
        // если еще не от всех воркеров пришел ответ то возвращаемся и не блокируем координатор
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
        done(std::move(answer));    // возвращаем ответ коллбеком переданным при вызове search стендом
    }

    lab3::kit& kit_;
    const std::size_t pool_size_;
    const int retries_;
    // все поля поисков и счётчики меняет только поток control_, рабочие выполняют только get
    asio::io_context control_;  // создаётся перед work_
    asio::executor_work_guard<asio::io_context::executor_type> work_;
    asio::thread_pool pool_;
    std::deque<task> waiting_;
    std::map<std::string, int> in_flight_;
    std::unordered_map<uint64_t, std::shared_ptr<search_state>> searches_;
    std::size_t running_ = 0;
    bool stopping_ = false;
    std::jthread coordinator_;
};

LAB3_REGISTER("blocking", blocking_aggregator);

}  // namespace
