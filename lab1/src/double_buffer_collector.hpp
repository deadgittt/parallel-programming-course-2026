#pragma once

#include "metrics_collector.hpp"

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

class DoubleBufferCollector : public MetricsCollector {
public:
    DoubleBufferCollector();
    void record(uint64_t value) override;
    Snapshot snapshot() override;

private:
    static constexpr int nowhere = -1;

    struct Buf {
        std::array<uint64_t, 256> buckets{};
        uint64_t count = 0;
        uint64_t sum = 0;
        uint64_t min = std::numeric_limits<uint64_t>::max();
        uint64_t max = 0;

        void clear();
    };

    struct alignas(64) ThreadBuffers {
        std::atomic<int> inside{nowhere};
        Buf buffers[2];
    };

    ThreadBuffers* get_my_state();

    const uint64_t id_;
    std::atomic<int> active_{0};
    std::mutex snapshot_mutex_;
    std::vector<std::unique_ptr<ThreadBuffers>> all_states_;
    Buf global_;
};
