#pragma once

#include "metrics_collector.hpp"

#include <cstddef>
#include <vector>

struct ConsistencyResult {
    uint64_t snapshots = 0;
    uint64_t less_count = 0;
    uint64_t greater_count = 0;
    uint64_t total_operations = 0;
    Snapshot final_snapshot;
};

ConsistencyResult run_consistency_test(MetricsCollector& collector,
                                       const std::vector<uint64_t>& values,
                                       std::size_t thread_count,
                                       uint64_t snapshot_count);
