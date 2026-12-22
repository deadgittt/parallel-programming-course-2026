// этап 1–2: планировщик, передача хода и завершение рабочих потоков
#include "scheduler.hpp"
#include "sched_mutex.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace sched {

namespace {
struct run_stopped {};
}

thread_local Scheduler* Scheduler::current_scheduler_ = nullptr;
thread_local int Scheduler::current_thread_ = -1;

Scheduler::Scheduler() {}

Scheduler::~Scheduler() {
    stop_and_join();
}

void Scheduler::spawn(std::function<void()> body) {
    auto state = std::make_unique<thread_state>();
    state->body = std::move(body);
    threads_.push_back(std::move(state));
}

void Scheduler::run(Strategy& strategy) {
    try {
        for (int i = 0; i < static_cast<int>(threads_.size()); ++i) {
            auto* state = threads_[i].get();
            state->worker = std::thread([this, state, i] {
                current_scheduler_ = this;
                current_thread_ = i;
                try {
                    state->body();
                } catch (const run_stopped&) {
                } catch (...) {
                    state->error = std::current_exception();
                }
                state->finished = true;
                current_scheduler_ = nullptr;
                current_thread_ = -1;
                returned_.release();
            });
            // доводим каждый поток до первой паузы или завершения
            returned_.acquire();
            if (state->error) {
                std::rethrow_exception(state->error);
            }
        }

        int last = -1;
        while (true) {
            std::vector<int> enabled;
            int alive = 0;
            for (int i = 0; i < static_cast<int>(threads_.size()); ++i) {
                auto& state = *threads_[i];
                if (state.finished) {
                    continue;
                }
                ++alive;
                if (state.waiting_on != nullptr && state.waiting_on->owner_ != -1) {
                    continue;
                }
                if (state.condition && !state.condition()) {
                    continue;
                }
                enabled.push_back(i);
            }
            if (enabled.empty()) {
                if (alive != 0) {
                    deadlock = "held={";
                    bool first = true;
                    for (auto* mutex : mutexes_) {
                        if (mutex->owner_ == -1) {
                            continue;
                        }
                        if (!first) {
                            deadlock += ", ";
                        }
                        first = false;
                        deadlock += mutex->name + ":" + static_cast<char>('A' + mutex->owner_);
                    }
                    deadlock += "}";
                }
                break;
            }

            int picked = strategy.pick(enabled, last);
            if (std::find(enabled.begin(), enabled.end(), picked) == enabled.end()) {
                throw std::logic_error("strategy picked a disabled thread");
            }
            last = picked;
            trace_.push_back('A' + picked);

            // выдаём ход одному выбранному потоку и ждём его ответа
            threads_[picked]->permit.release();
            returned_.acquire();
            if (threads_[picked]->error) {
                std::rethrow_exception(threads_[picked]->error);
            }
        }
    } catch (...) {
        stop_and_join();
        throw;
    }
    stop_and_join();
}

std::string Scheduler::trace_string() const {
    return trace_;
}

void Scheduler::stop_and_join() {
    stopped_ = true;
    for (auto& state : threads_) {
        if (!state->worker.joinable()) {
            continue;
        }
        if (!state->finished) {
            // будим поток для выхода из паузы и завершения задачи
            state->permit.release();
            returned_.acquire();
        }
        state->worker.join();
    }
}

Scheduler& Scheduler::current() {
    if (current_scheduler_ == nullptr) {
        throw std::logic_error("scheduler operation outside a worker");
    }
    return *current_scheduler_;
}

void Scheduler::yield_to_sched() {
    auto& state = *threads_[current_thread_];
    returned_.release();    // поток работяга отдал ход (например A)
    state.permit.acquire();     // A ждёт разрешения продолжать
    if (stopped_) {
        throw run_stopped{};
    }
}

void Scheduler::pause() {
    auto& state = *threads_[current_thread_];
    if (state.touched) {    // при первом чтении условие выполняется (останавливаемся перед первым обращением)
        state.touched = false; // сбрасываем флаг
        yield_to_sched();   // передаём управление
    }
}

void Scheduler::mark_touched() {
    threads_[current_thread_]->touched = true;
}

void Scheduler::record(const std::string& operation) {
    if (logging && !stopped_) {
        log.push_back(std::string(1, 'A' + current_thread_) + "  " + operation);
    }
}

void point() {
    auto& scheduler = Scheduler::current();
    scheduler.mark_touched();
    scheduler.record("window");
}

void await(std::function<bool()> cond) {
    auto& scheduler = Scheduler::current();
    auto& state = *scheduler.threads_[Scheduler::current_thread_];
    if (state.touched || !cond()) {
        state.touched = false;
        state.condition = std::move(cond);
        scheduler.yield_to_sched(); // уйти в ожидание выполнения условия cond
        state.condition = nullptr; // сбросить cond когда нас выпустят из чистилища
    }
    scheduler.mark_touched();
    scheduler.record("await done");
}

}  // namespace sched
