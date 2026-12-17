#pragma once

#include "metrics_collector.hpp"

#include <chrono>
#include <cstddef>
#include <vector>

struct RunResult {
    uint64_t operations;
    double seconds;

    double ops_per_second() const {
        return static_cast<double>(operations) / seconds;
    }
};

RunResult run_benchmark(MetricsCollector& collector,
                        const std::vector<uint64_t>& values,
                        std::size_t thread_count,
                        std::chrono::milliseconds duration);

struct PointResult {
    double median_ops_per_second;
    uint64_t total_operations;
    Snapshot snapshot;
};

PointResult measure_point(MetricsCollector& collector,
                          const std::vector<uint64_t>& values,
                          std::size_t thread_count,
                          std::chrono::milliseconds duration);
