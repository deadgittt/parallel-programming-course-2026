#include "workload.hpp"

#include <cmath>
#include <cstddef>
#include <random>

std::vector<uint64_t> generate_values() {
    std::vector<double> weights(1023);
    for (std::size_t k = 1; k <= weights.size(); ++k) {
        weights[k - 1] = 1.0 / std::pow(static_cast<double>(k), 1.15);
    }

    std::mt19937_64 generator(42);
    std::discrete_distribution<int> distribution(weights.begin(), weights.end());
    std::vector<uint64_t> values(1 << 20);
    for (uint64_t& value : values) {
        // распределение возвращает индекс 0..1022, а значения нужны 1..1023
        value = distribution(generator) + 1;
    }
    return values;
}
