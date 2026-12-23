#pragma once
// Этап 2: лок, о котором знает планировщик. Поток, ждущий занятый лок, не попадает в enabled;
// обычный std::mutex здесь нельзя — поток уснёт с ходом в руках и всё зависнет.
// Лог: "lock <имя>", "unlock <имя>". Планировщик должен знать все локи, чтобы печатать held={a:A, b:B}.
#include <stdexcept>
#include <string>
#include <utility>

#include "scheduler.hpp"

namespace sched {

class sched_mutex {
    friend class Scheduler;

public:
    // Создаётся в setup() тестовой программы; зарегистрируйте лок в планировщике s.
    sched_mutex(Scheduler& s, std::string name)
        : name(std::move(name)), scheduler_(s) {
        s.mutexes_.push_back(this);
    }
    sched_mutex(const sched_mutex&) = delete;

    // Пауза; если лок занят — ждать, не участвуя в выборе; затем стать владельцем.
    void lock() {
        auto& state = *scheduler_.threads_[Scheduler::current_thread_];
        if (state.touched || owner_ != -1) {
            do {
                state.touched = false;
                state.waiting_on = this;    // отмечаем адрес данного лока в данном потоке
                scheduler_.yield_to_sched();
                state.waiting_on = nullptr;
            } while (owner_ != -1);
        }
        owner_ = Scheduler::current_thread_;
        scheduler_.mark_touched();
        scheduler_.record("lock " + name);
    }
    // Пауза; освободить лок, ждавшие потоки снова могут быть выбраны.
    void unlock() {
        if (scheduler_.stopped_) {
            return;
        }
        scheduler_.pause();
        owner_ = -1;
        scheduler_.mark_touched();
        scheduler_.record("unlock " + name);
    }

    const std::string name;

private:
    Scheduler& scheduler_;
    int owner_ = -1;
};

// RAII: lock сейчас, unlock на закрывающей скобке. Выдан готовым.
class sched_guard {
public:
    explicit sched_guard(sched_mutex& m) : m_(m) { m_.lock(); }
    ~sched_guard() noexcept(false) { m_.unlock(); }
    sched_guard(const sched_guard&) = delete;

private:
    sched_mutex& m_;
};

}  // namespace sched
