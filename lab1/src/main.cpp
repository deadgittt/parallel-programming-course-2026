#include "baseline_collector.hpp"
#include "benchmark.hpp"
#include "double_buffer_collector.hpp"
#include "mutex_collector.hpp"
#include "sharded_collector.hpp"
#include "thread_local_collector.hpp"
#include "workload.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string_view>
#include <thread>

namespace {

bool measure_and_print(MetricsCollector& collector,
                       std::string_view name,
                       const std::vector<uint64_t>& values,
                       std::size_t thread_count,
                       std::chrono::milliseconds duration,
                       bool quick) {
    std::cerr << "collector=" << name << " threads=" << thread_count << '\n';
    PointResult point = measure_point(collector, values, thread_count, duration);
    const Snapshot& snapshot = point.snapshot;
    uint64_t bucket_count = std::accumulate(snapshot.buckets.begin(), snapshot.buckets.end(), uint64_t{0});

    // пустой лок не сохраняет записи, для него измеряем только скорость вызовов
    if (name != "empty-lock" &&
        (snapshot.count != point.total_operations || bucket_count != snapshot.count)) {
        std::cerr << "count mismatch: expected=" << point.total_operations
                  << " count=" << snapshot.count << " buckets=" << bucket_count << '\n';
        return false;
    }

    std::cerr << "median_mops=" << point.median_ops_per_second / 1e6
              << " snapshot_count=" << snapshot.count
              << " total_operations=" << point.total_operations << '\n';
    std::cout << name << ',' << thread_count << ',' << (quick ? "quick" : "full") << ','
              << point.median_ops_per_second << ',' << snapshot.count << ',' << snapshot.sum << ','
              << snapshot.min << ',' << snapshot.max << ','
              << snapshot.p50 << ',' << snapshot.p99 << std::endl;
    return true;
}

}

int main(int argc, char* argv[]) {
    bool quick = false;
    bool selected = false;
    std::string_view name = "baseline";
    for (int i = 1; i < argc; ++i) {
        std::string_view argument = argv[i];
        if (argument == "--quick" && !quick) {
            quick = true;
        } else if (!selected && (argument == "baseline" || argument == "mutex" ||
                                 argument == "empty-lock" || argument == "stage1" ||
                                 argument == "sharded" || argument == "tls" ||
                                 argument == "double-buffer")) {
            name = argument;
            selected = true;
        } else {
            std::cerr << "usage: " << argv[0]
                      << " [baseline|mutex|empty-lock|stage1|sharded|tls|double-buffer] [--quick]\n";
            return 1;
        }
    }

    // весь массив генерируем до прогрева и измерений
    std::vector<uint64_t> values = generate_values();
    auto first_bucket = std::count_if(values.begin(), values.end(), [](uint64_t value) {
        return value < 4;
    });
    std::cerr << "mode=" << (quick ? "quick" : "full")
              << " values=" << values.size() << " seed=42"
              << " first_bucket_percent=" << 100.0 * first_bucket / values.size() << '\n';

    std::chrono::milliseconds duration = quick ? std::chrono::milliseconds{100}
                                               : std::chrono::milliseconds{5000};
    // итог в csv удобно сохранить перенаправлением stdout в файл
    std::cout << "collector,threads,mode,median_ops_per_second,count,sum,min,max,p50,p99\n"
              << std::fixed << std::setprecision(3);

    if (name == "baseline") {
        BaselineCollector collector;
        return measure_and_print(collector, name, values, 1, duration, quick) ? 0 : 1;
    }

    unsigned int hardware_threads = std::thread::hardware_concurrency();
    for (std::size_t thread_count : std::array<std::size_t, 5>{1, 2, 4, 8, 16}) {
        if (hardware_threads != 0 && thread_count > hardware_threads) {
            continue;
        }
        // на каждую точку графика создаём новый коллектор
        if (name == "empty-lock" || name == "stage1") {
            EmptyLockCollector collector;
            if (!measure_and_print(collector, "empty-lock", values, thread_count, duration, quick)) {
                return 1;
            }
        }
        if (name == "mutex" || name == "stage1") {
            MutexCollector collector;
            if (!measure_and_print(collector, "mutex", values, thread_count, duration, quick)) {
                return 1;
            }
        }
        if (name == "sharded") {
            ShardedCollector collector;
            if (!measure_and_print(collector, name, values, thread_count, duration, quick)) {
                return 1;
            }
        }
        if (name == "tls") {
            ThreadLocalCollector collector;
            if (!measure_and_print(collector, name, values, thread_count, duration, quick)) {
                return 1;
            }
        }
        if (name == "double-buffer") {
            DoubleBufferCollector collector;
            if (!measure_and_print(collector, name, values, thread_count, duration, quick)) {
                return 1;
            }
        }
    }
}
