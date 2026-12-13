#include "baseline_collector.hpp"

#include <algorithm>
#include <cstddef>

namespace {

uint64_t percentile(const std::array<uint64_t, 256>& buckets, uint64_t rank) {
    uint64_t accumulated = 0;
    for (std::size_t i = 0; i < buckets.size(); ++i) {
        accumulated += buckets[i];
        if (accumulated >= rank) {
            // возвращаем нижнюю границу корзины в миллисекундах
            return i * 4;
        }
    }
    return 0;
}

}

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

    // округляем пороги вверх, не используя дробные числа и умножение count
    result.p50 = percentile(result.buckets, count_ / 2 + count_ % 2);
    result.p99 = percentile(result.buckets, count_ - count_ / 100);
    return result;
}
