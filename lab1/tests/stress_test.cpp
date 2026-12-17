#include "consistency.hpp"
#include "double_buffer_collector.hpp"
#include "mutex_collector.hpp"
#include "sharded_collector.hpp"
#include "thread_local_collector.hpp"
#include "workload.hpp"

#include <iomanip>
#include <iostream>
#include <numeric>
#include <string_view>

namespace {

int check_and_print(MetricsCollector& collector,
                    std::string_view name,
                    const std::vector<uint64_t>& values) {
    ConsistencyResult result = run_consistency_test(collector, values, 4, 10000);
    const Snapshot& snapshot = result.final_snapshot;
    uint64_t bucket_count = std::accumulate(snapshot.buckets.begin(), snapshot.buckets.end(), uint64_t{0});
    double inconsistent = 100.0 * (result.less_count + result.greater_count) / result.snapshots;
    std::cout << "collector,writers,snapshots,inconsistent_percent,less_count,greater_count,"
                 "final_count,total_operations,count_difference,final_bucket_count\n"
              << std::fixed << std::setprecision(2)
              << name << ",4," << result.snapshots << ',' << inconsistent << ','
              << result.less_count << ',' << result.greater_count << ','
              << snapshot.count << ',' << result.total_operations << ',';
    // не вычитаем unsigned в обратном порядке, чтобы отрицательная разница не переполнилась
    if (snapshot.count >= result.total_operations) {
        std::cout << snapshot.count - result.total_operations;
    } else {
        std::cout << '-' << result.total_operations - snapshot.count;
    }
    std::cout << ',' << bucket_count << '\n';

    bool final_ok = snapshot.count == result.total_operations && bucket_count == snapshot.count;
    bool needs_consistent_snapshots = name == "mutex" || name == "double-buffer";
    bool snapshots_ok = !needs_consistent_snapshots || (result.less_count == 0 && result.greater_count == 0);
    if (!final_ok || !snapshots_ok) {
        std::cerr << "consistency check failed\n";
        return 1;
    }
    return 0;
}

}

int main(int argc, char* argv[]) {
    if (argc != 2 || (std::string_view(argv[1]) != "mutex" &&
                      std::string_view(argv[1]) != "sharded" && std::string_view(argv[1]) != "tls" &&
                      std::string_view(argv[1]) != "double-buffer")) {
        std::cerr << "usage: " << argv[0] << " mutex|sharded|tls|double-buffer\n";
        return 1;
    }

    std::vector<uint64_t> values = generate_values();
    if (std::string_view(argv[1]) == "mutex") {
        MutexCollector collector;
        return check_and_print(collector, "mutex", values);
    }
    if (std::string_view(argv[1]) == "sharded") {
        ShardedCollector collector;
        return check_and_print(collector, "sharded", values);
    }
    if (std::string_view(argv[1]) == "tls") {
        ThreadLocalCollector collector;
        return check_and_print(collector, "tls", values);
    }
    DoubleBufferCollector collector;
#ifdef LAB1_SKIP_ACTIVE_CHECK
    return check_and_print(collector, "double-buffer-no-check", values);
#else
    return check_and_print(collector, "double-buffer", values);
#endif
}
