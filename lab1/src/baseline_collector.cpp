#include "baseline_collector.hpp"

#include <algorithm>

void BaselineCollector::record(uint64_t value) {
    uint64_t bucket = std::min(value / 4, uint64_t{255});
    ++buckets_[bucket];
    ++count_;
    sum_ += value;
    min_ = std::min(min_, value);
    max_ = std::max(max_, value);
}

Snapshot BaselineCollector::snapshot() {
    Snapshot result;
    if (count_ == 0) {
        return result;
    }

    result.buckets = buckets_;
    result.count = count_;
    result.sum = sum_;
    result.min = min_;
    result.max = max_;

    calculate_percentiles(result);
    return result;
}
