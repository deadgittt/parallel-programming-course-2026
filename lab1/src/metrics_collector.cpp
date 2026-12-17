#include "metrics_collector.hpp"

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
    // у несогласованного снимка сумма корзин может не достигнуть порога
    return 0;
}

}

void calculate_percentiles(Snapshot& snapshot) {
    snapshot.p50 = 0;
    snapshot.p99 = 0;
    if (snapshot.count == 0) {
        return;
    }

    // округляем пороги вверх, не используя дробные числа и умножение count
    snapshot.p50 = percentile(snapshot.buckets, snapshot.count / 2 + snapshot.count % 2);
    snapshot.p99 = percentile(snapshot.buckets, snapshot.count - snapshot.count / 100);
}
