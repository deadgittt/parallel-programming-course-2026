// каркас версии на корутинах, выполнение запросов добавим следующим шагом
#include <stdexcept>
#include <thread>

#include "aggregator.hpp"

namespace {

namespace asio = boost::asio;

class coroutine_aggregator : public lab3::aggregator {
public:
    explicit coroutine_aggregator(lab3::kit& kit)
        : kit_(kit),
        work_(asio::make_work_guard(control_)) 
    {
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
        // не сделано пока
    }

private:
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
    std::jthread coordinator_;
};

LAB3_REGISTER("coro", coroutine_aggregator);

}  // namespace
