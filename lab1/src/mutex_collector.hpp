#pragma once

#include "baseline_collector.hpp"

#include <mutex>

class MutexCollector : public MetricsCollector {
public:
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    std::mutex mutex_;              // тот самый мутих вокруг базе коллектора
    BaselineCollector collector_;
};

class EmptyLockCollector : public MetricsCollector {
public:
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    std::mutex mutex_;
};
