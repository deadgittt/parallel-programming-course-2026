#include "consistency.hpp"

#include <atomic>
#include <latch>
#include <numeric>
#include <stdexcept>
#include <thread>

ConsistencyResult run_consistency_test(MetricsCollector& collector,
                                       const std::vector<uint64_t>& values,
                                       std::size_t thread_count,
                                       uint64_t snapshot_count) {
    if (values.empty() || thread_count == 0 || snapshot_count == 0) {
        throw std::invalid_argument("values, thread count and snapshot count must be positive");
    }

    std::atomic<bool> stop{false};
    std::latch ready(static_cast<std::ptrdiff_t>(thread_count));
    std::latch start(1);
    std::vector<uint64_t> operations(thread_count);
    std::vector<std::thread> writers;
    writers.reserve(thread_count);
    for (std::size_t k = 0; k < thread_count; ++k) {
        writers.emplace_back([&, k] {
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
            operations[k] = local_count;
        });
    }

    ConsistencyResult result;
    result.snapshots = snapshot_count;
    ready.wait();
    start.count_down();
    for (uint64_t i = 0; i < snapshot_count; ++i) {
        Snapshot snapshot = collector.snapshot();
        uint64_t bucket_count = std::accumulate(snapshot.buckets.begin(), snapshot.buckets.end(), uint64_t{0});
        if (bucket_count < snapshot.count) {
            ++result.less_count;
        } else if (bucket_count > snapshot.count) {
            ++result.greater_count;
        }
    }

    stop.store(true, std::memory_order_relaxed);
    for (std::thread& writer : writers) {
        writer.join();
    }
    result.total_operations = std::accumulate(operations.begin(), operations.end(), uint64_t{0});
    result.final_snapshot = collector.snapshot();
    return result;
}
