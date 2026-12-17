#pragma once

#include "metrics_collector.hpp"

#include <limits>

// однопоточная база, record и snapshot вызываются только из одного потока
class BaselineCollector : public MetricsCollector {
public:
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    std::array<uint64_t, 256> buckets_{};
    uint64_t count_ = 0;
    uint64_t sum_ = 0;
    uint64_t min_ = std::numeric_limits<uint64_t>::max();
    uint64_t max_ = 0;
};
