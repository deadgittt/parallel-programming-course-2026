#include "thread_local_collector.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace {

uint64_t next_collector_id() {
    static std::atomic<uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

void relaxed_add(std::atomic<uint64_t>& counter, uint64_t delta) {
    // у каждого счётчика один писатель, поэтому достаточно load и store
    counter.store(counter.load(std::memory_order_relaxed) + delta, std::memory_order_relaxed);
}

}

ThreadLocalCollector::ThreadLocalCollector() : id_(next_collector_id()) {
}

ThreadLocalCollector::ThreadState* ThreadLocalCollector::get_my_state() {
    struct TLSSlot {
        uint64_t id = 0;
        ThreadState* state = nullptr;
    };
    static thread_local TLSSlot slot;

    if (slot.id != id_) {
        auto state = std::make_unique<ThreadState>();
        ThreadState* raw = state.get();
        {
            std::lock_guard<std::mutex> lock(list_mutex_);
            all_states_.push_back(std::move(state));
        }
        slot.id = id_;
        slot.state = raw;
    }
    return slot.state;
}

void ThreadLocalCollector::record(uint64_t value) {
    ThreadState* state = get_my_state();
    uint64_t bucket = std::min(value / 4, uint64_t{255});
    relaxed_add(state->buckets[bucket], 1);
    relaxed_add(state->count, 1);
    relaxed_add(state->sum, value);

    if (value < state->min.load(std::memory_order_relaxed)) {
        state->min.store(value, std::memory_order_relaxed);
    }
    if (value > state->max.load(std::memory_order_relaxed)) {
        state->max.store(value, std::memory_order_relaxed);
    }
}

Snapshot ThreadLocalCollector::snapshot() {
    std::vector<ThreadState*> states;
    {
        std::lock_guard<std::mutex> lock(list_mutex_);
        states.reserve(all_states_.size());
        for (const auto& state : all_states_) {
            states.push_back(state.get());
        }
    }

    // состояния принадлежат коллектору и сохраняются после завершения потоков
    Snapshot result;
    result.min = std::numeric_limits<uint64_t>::max();
    for (ThreadState* state : states) {
        for (std::size_t i = 0; i < result.buckets.size(); ++i) {
            result.buckets[i] += state->buckets[i].load(std::memory_order_relaxed);
        }
        result.count += state->count.load(std::memory_order_relaxed);
        result.sum += state->sum.load(std::memory_order_relaxed);
        result.min = std::min(result.min, state->min.load(std::memory_order_relaxed));
        result.max = std::max(result.max, state->max.load(std::memory_order_relaxed));
    }
    if (result.count == 0) {
        result.min = 0;
    }
    calculate_percentiles(result);
    return result;
}
