#include "double_buffer_collector.hpp"

#include <algorithm>
#include <cstddef>
#include <thread>
#include <utility>

namespace {

uint64_t next_collector_id() {
    static std::atomic<uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

}

DoubleBufferCollector::DoubleBufferCollector() : id_(next_collector_id()) {
}

void DoubleBufferCollector::Buf::clear() {
    buckets.fill(0);
    count = 0;
    sum = 0;
    min = std::numeric_limits<uint64_t>::max();
    max = 0;
}

DoubleBufferCollector::ThreadBuffers* DoubleBufferCollector::get_my_state() {
    struct TLSSlot {
        uint64_t id = 0;
        ThreadBuffers* state = nullptr;
    };
    static thread_local TLSSlot slot;

    if (slot.id != id_) {
        auto state = std::make_unique<ThreadBuffers>();
        ThreadBuffers* raw = state.get();
        {
            // регистрация и обход списка снимком защищены одним мьютексом
            std::lock_guard<std::mutex> lock(snapshot_mutex_);
            all_states_.push_back(std::move(state));
        }
        slot.id = id_;
        slot.state = raw;
    }
    return slot.state;
}

void DoubleBufferCollector::record(uint64_t value) {
    ThreadBuffers* state = get_my_state();
    int index;
    while (true) {
        index = active_.load(std::memory_order_seq_cst);
        // ...
        // <- читатель вклинился и сделал БУГАГА если не проверить повторно active_ == index
        state->inside.store(index, std::memory_order_seq_cst);
#ifndef LAB1_SKIP_ACTIVE_CHECK
        // если читатель успел переключить буфер, снимаем флаг и пробуем снова
        if (active_.load(std::memory_order_seq_cst) != index) {
            state->inside.store(nowhere, std::memory_order_release);
            continue;
        }
#endif
        break;
    }

    Buf& buffer = state->buffers[index];
    uint64_t bucket = std::min(value / 4, uint64_t{255});
    ++buffer.buckets[bucket];
    ++buffer.count;
    buffer.sum += value;
    buffer.min = std::min(buffer.min, value);
    buffer.max = std::max(buffer.max, value);
    // закончили писать и вышли из буфера
    state->inside.store(nowhere, std::memory_order_release);
}

Snapshot DoubleBufferCollector::snapshot() {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    int old = active_.load(std::memory_order_seq_cst);
    active_.store(1 - old, std::memory_order_seq_cst);

    for (const auto& state : all_states_) {
        // подождем пока потоки ещё пишущие в старый буфер не закончат в него писать
        while (state->inside.load(std::memory_order_seq_cst) == old) {
            std::this_thread::yield();
        }

        Buf& frozen = state->buffers[old];
        for (std::size_t i = 0; i < global_.buckets.size(); ++i) {
            global_.buckets[i] += frozen.buckets[i];
        }
        global_.count += frozen.count;
        global_.sum += frozen.sum;
        global_.min = std::min(global_.min, frozen.min);
        global_.max = std::max(global_.max, frozen.max);
        frozen.clear();
    }

    // возвращаем накопленный итог, а не только записи с предыдущего снимка
    Snapshot result;
    result.buckets = global_.buckets;
    result.count = global_.count;
    result.sum = global_.sum;
    result.min = result.count == 0 ? 0 : global_.min;
    result.max = global_.max;
    calculate_percentiles(result);
    return result;
}
