#include "baseline_collector.hpp"
#include "benchmark.hpp"
#include "workload.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string_view>

int main(int argc, char* argv[]) {
    bool quick = argc == 2 && std::string_view(argv[1]) == "--quick";
    if (argc != 1 && !quick) {
        std::cerr << "usage: " << argv[0] << " [--quick]\n";
        return 1;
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
    BaselineCollector collector;
    RunResult warmup = run_benchmark(collector, values, 1, duration);
    uint64_t expected_count = warmup.operations;
    std::cerr << "warmup seconds=" << warmup.seconds << '\n';

    std::array<double, 5> results;
    for (std::size_t i = 0; i < results.size(); ++i) {
        RunResult run = run_benchmark(collector, values, 1, duration);
        results[i] = run.ops_per_second();
        expected_count += run.operations;
        std::cerr << "run=" << i + 1 << " operations=" << run.operations
                  << " seconds=" << run.seconds
                  << " mops=" << results[i] / 1e6 << '\n';
    }

    std::sort(results.begin(), results.end());
    double median = results[results.size() / 2];
    Snapshot snapshot = collector.snapshot();
    uint64_t bucket_count = std::accumulate(snapshot.buckets.begin(), snapshot.buckets.end(), uint64_t{0});
    if (snapshot.count != expected_count || bucket_count != snapshot.count) {
        std::cerr << "count mismatch: expected=" << expected_count
                  << " count=" << snapshot.count << " buckets=" << bucket_count << '\n';
        return 1;
    }

    std::cerr << "median_mops=" << median / 1e6 << " count_check=ok\n";
    // итог в csv удобно сохранить перенаправлением stdout в файл
    std::cout << "collector,threads,mode,median_ops_per_second,count,sum,min,max,p50,p99\n"
              << std::fixed << std::setprecision(3)
              << "baseline,1," << (quick ? "quick" : "full") << ',' << median << ','
              << snapshot.count << ',' << snapshot.sum << ','
              << snapshot.min << ',' << snapshot.max << ','
              << snapshot.p50 << ',' << snapshot.p99 << '\n';
}
