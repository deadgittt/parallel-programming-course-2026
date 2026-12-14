#include "benchmark.hpp"

#include <atomic>
#include <latch>
#include <numeric>
#include <stdexcept>
#include <thread>

RunResult run_benchmark(MetricsCollector& collector,
                        const std::vector<uint64_t>& values,
                        std::size_t thread_count,
                        std::chrono::milliseconds duration) {
    if (values.empty() || thread_count == 0 || duration.count() <= 0) {
        throw std::invalid_argument("values, thread count and duration must be positive");
    }

    std::latch ready(static_cast<std::ptrdiff_t>(thread_count));
    std::latch start(1);
    std::atomic<bool> stop{false};
    std::vector<uint64_t> operations(thread_count);
    std::vector<std::thread> workers;
    workers.reserve(thread_count);

    for (std::size_t k = 0; k < thread_count; ++k) {
        workers.emplace_back([&, k] {
            uint64_t local_count = 0;
            std::size_t i = (k * 1000) % values.size();
            ready.count_down();
            start.wait();

            while (!stop.load(std::memory_order_relaxed)) {
                collector.record(values[i]);
                ++local_count;
                ++i;
                if (i == values.size()) {
                    i = 0;
                }
            }
            // общий массив результатов заполняем только при выходе
            operations[k] = local_count;
        });
    }

    // создание и подготовка потоков не входят в измеряемое время
    ready.wait();
    auto t0 = std::chrono::steady_clock::now();
    start.count_down();
    std::this_thread::sleep_until(t0 + duration);
    stop.store(true, std::memory_order_relaxed);
    auto t1 = std::chrono::steady_clock::now();

    for (std::thread& worker : workers) {
        worker.join();
    }

    uint64_t total = std::accumulate(operations.begin(), operations.end(), uint64_t{0});
    double seconds = std::chrono::duration<double>(t1 - t0).count();
    return {total, seconds};
}
