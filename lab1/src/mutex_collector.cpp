#include "mutex_collector.hpp"

void MutexCollector::record(uint64_t value) {
    std::lock_guard<std::mutex> lock(mutex_);   // захват лок гардом на время его жизни
    collector_.record(value);
}

Snapshot MutexCollector::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    return collector_.snapshot();
}

void EmptyLockCollector::record(uint64_t) {
    std::lock_guard<std::mutex> lock(mutex_);
}

Snapshot EmptyLockCollector::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    return {};
}
