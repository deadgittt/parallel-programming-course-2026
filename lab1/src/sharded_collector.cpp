#include "sharded_collector.hpp"

#include <algorithm>
#include <cstddef>

void ShardedCollector::record(uint64_t value) {
    uint64_t bucket = std::min(value / 4, uint64_t{255});
    {
        // непосредственный захват соответсвующего мутеха
        std::lock_guard<std::mutex> lock(mutexes_[bucket % mutexes_.size()]);
        ++buckets_[bucket];
    }

    // сводка обновляется после освобождения мьютекса корзины
    count_.fetch_add(1, std::memory_order_relaxed); // атомарный фетч-эдд
    sum_.fetch_add(value, std::memory_order_relaxed);

    // мин и макс обновляем через КАСы

    uint64_t current_min = min_.load(std::memory_order_relaxed);
    // другой поток: бугага
    // при неудаче cas записывает актуальное значение в current_min
    while (value < current_min &&
           !min_.compare_exchange_weak(current_min, value, std::memory_order_relaxed)) {
    }

    uint64_t current_max = max_.load(std::memory_order_relaxed);
    while (value > current_max &&
           !max_.compare_exchange_weak(current_max, value, std::memory_order_relaxed)) {
    }
}

Snapshot ShardedCollector::snapshot() {
    Snapshot result;
    for (std::size_t group = 0; group < mutexes_.size(); ++group) {
        std::lock_guard<std::mutex> lock(mutexes_[group]);
        for (std::size_t bucket = group; bucket < buckets_.size(); bucket += mutexes_.size()) {
            result.buckets[bucket] = buckets_[bucket];
        }
    }

    // каждая часть прочитана безопасно, но все части могут относиться к разным моментам
    // (писатели могут вклиниваться)
    result.count = count_.load(std::memory_order_relaxed);
    result.sum = sum_.load(std::memory_order_relaxed);
    result.min = result.count == 0 ? 0 : min_.load(std::memory_order_relaxed);
    result.max = max_.load(std::memory_order_relaxed);
    calculate_percentiles(result);
    return result;
}
