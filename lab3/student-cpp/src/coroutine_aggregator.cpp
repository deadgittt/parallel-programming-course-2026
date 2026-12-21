// каркас версии на корутинах, выполнение запросов добавим следующим шагом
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

class coroutine_aggregator : public lab3::aggregator {
    // данные одного поиска сохраняются на всё время ожидания ответов
    struct search_state {
        std::shared_ptr<const lab3::search> request;
        std::function<void(lab3::answer)> done;
        stage2::prepared_search prepared;
        std::vector<lab3::price_result> replies;
        std::size_t pending;

        search_state(std::shared_ptr<const lab3::search> s,
                     std::function<void(lab3::answer)> callback)
            : request(std::move(s)),
              done(std::move(callback)),
              prepared(stage2::prepare_search(*request)),
              replies(prepared.keys.size()),
              pending(prepared.keys.size())
        {}
    };

    // одна задача запрашивает цены по одному ключу конкретного поиска
    struct task {
        std::shared_ptr<search_state> state;
        std::size_t key_index;
    };

public:
    explicit coroutine_aggregator(lab3::kit& kit)
        : kit_(kit),
        work_(asio::make_work_guard(control_)) 
    {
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
        // активных операций пока нет, просто закончиваем работу координатора
        work_.reset();
        coordinator_.join();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        // поток стенда передаёт подготовку поиска координатору
        asio::post(control_, [this, s = std::move(s), done = std::move(done)]() mutable {
            auto state = std::make_shared<search_state>(std::move(s), std::move(done));
            searches_.emplace(state->request->id, state);
            for (std::size_t k = 0; k < state->prepared.keys.size(); ++k) {
                waiting_.push_back({state, k});
            }
        });
    }

private:
    void start_request(lab3::price_key key, uint64_t search_id,
                       std::function<void(lab3::price_result)> on_reply) {
        asio::co_spawn(
            control_,
            request_price(std::move(key), search_id),
            [on_reply = std::move(on_reply)](
                std::exception_ptr error,
                lab3::price_result reply
            ) mutable {
                if (error) {
                    try {
                        std::rethrow_exception(error);
                    } catch (const std::exception& exception) {
                        std::cerr << "coroutine request: " << exception.what() << '\n';
                    }
                    reply = {};
                }
                // даже при исключении вызывающий код должен узнать о завершении попытки
                on_reply(std::move(reply));
            });
    }

    // ключ передаём по значению, чтобы он сохранился на время ожидания
    asio::awaitable<lab3::price_result>
    request_price(
        lab3::price_key key,
        uint64_t search_id
    ) {
        auto reply = co_await kit_.client.async_get(key, search_id);  // навешиваем co_await для асинхронности
        co_return reply; // тут звершим корутину и сделаем reply результатом её выполнения
    }

    // пула работников для асинхронщины вроде не надо (будут корутины)
    lab3::kit& kit_;
    asio::io_context control_;
    asio::executor_work_guard<asio::io_context::executor_type> work_;
    std::deque<task> waiting_;
    // активные запросы к каждой авиакомпании суммарно по всем поискам
    std::map<std::string, int> in_flight_;
    std::unordered_map<uint64_t, std::shared_ptr<search_state>> searches_;
    std::jthread coordinator_;
};

LAB3_REGISTER("coro", coroutine_aggregator);

}  // namespace
