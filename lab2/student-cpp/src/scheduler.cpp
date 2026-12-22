// этап 1–2: планировщик, передача хода и завершение рабочих потоков
#include "scheduler.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace sched {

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
        for (auto& state : threads_) {
            state->worker = std::thread([this, state = state.get()] {
                // сначала ждём первого разрешения от планировщика
                state->permit.acquire();
                try {
                    if (!stopped_) {
                        state->body();
                    }
                } catch (...) {
                    state->error = std::current_exception();
                }
                state->finished = true;
                returned_.release();
            });
        }

        int last = -1;
        while (true) {
            std::vector<int> enabled;
            for (int i = 0; i < static_cast<int>(threads_.size()); ++i) {
                if (!threads_[i]->finished) {
                    enabled.push_back(i);
                }
            }
            if (enabled.empty()) {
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
            // будим ещё не запущенную задачу для выхода без выполнения body
            state->permit.release();
            returned_.acquire();
        }
        state->worker.join();
    }
}

void point() {
    throw std::logic_error("TODO этап 1: sched::point");
}

void await(std::function<bool()>) {
    throw std::logic_error("TODO этап 1: sched::await");
}

}  // namespace sched
