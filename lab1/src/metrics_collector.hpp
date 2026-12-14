#pragma once

#include <array>
#include <cstdint>

struct Snapshot {
    std::array<uint64_t, 256> buckets{};
    uint64_t count = 0;
    uint64_t sum = 0;
    uint64_t min = 0;
    uint64_t max = 0;
    uint64_t p50 = 0;
    uint64_t p99 = 0;
};

void calculate_percentiles(Snapshot& snapshot);

class MetricsCollector {
public:
    virtual ~MetricsCollector() = default;
    virtual void record(uint64_t value) = 0;
    virtual Snapshot snapshot() = 0;
};
