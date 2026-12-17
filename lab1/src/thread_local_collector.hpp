#pragma once

#include "metrics_collector.hpp"

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

class ThreadLocalCollector : public MetricsCollector {
public:
    ThreadLocalCollector();
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    struct alignas(64) ThreadState {
        std::array<std::atomic<uint64_t>, 256> buckets{};
        std::atomic<uint64_t> count{0};
        std::atomic<uint64_t> sum{0};
        std::atomic<uint64_t> min{std::numeric_limits<uint64_t>::max()};
        std::atomic<uint64_t> max{0};
    };

    ThreadState* get_my_state();

    const uint64_t id_;
    std::mutex list_mutex_;
    std::vector<std::unique_ptr<ThreadState>> all_states_;
};
