#pragma once

#include "metrics_collector.hpp"

#include <atomic>
#include <limits>
#include <mutex>

class ShardedCollector : public MetricsCollector {
public:
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    std::array<uint64_t, 256> buckets_{};
    std::array<std::mutex, 16> mutexes_;    // 16 мутехов
    std::atomic<uint64_t> count_{0};    // атомики
    std::atomic<uint64_t> sum_{0};
    std::atomic<uint64_t> min_{std::numeric_limits<uint64_t>::max()};
    std::atomic<uint64_t> max_{0};
};
