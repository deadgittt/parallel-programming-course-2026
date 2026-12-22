#pragma once
// Этап 1: планировщик, который ведёт настоящие потоки строго по одному (передача хода через семафоры).
// Этап 2: обнаружение deadlock в главном цикле и корректное завершение застрявших потоков.
// Внутреннее устройство (поля, семафоры, вспомогательные функции для shared и sched_mutex) придумываете сами.
#include <functional>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#include <thread>
#include <semaphore>

#include "strategy.hpp"

namespace sched {

class sched_mutex;

class Scheduler {
private:
    friend class sched_mutex;
    friend void await(std::function<bool()> cond);

    struct thread_state {
        std::function<void()> body;
        std::thread worker;
        std::binary_semaphore permit{0};
        bool finished = false;
        bool touched = true;
        sched_mutex* waiting_on = nullptr;
        std::function<bool()> condition;
        std::exception_ptr error;
    };
    std::vector<std::unique_ptr<thread_state>> threads_;
    std::vector<sched_mutex*> mutexes_;
    std::binary_semaphore returned_{0};
    std::string trace_;
    bool stopped_ = false;

    static thread_local Scheduler* current_scheduler_;
    static thread_local int current_thread_;

    void stop_and_join();
    void yield_to_sched();

public:
    Scheduler();
    ~Scheduler();
    // Зарегистрировать поток. Потоки получают буквы A, B, C… в порядке вызова spawn.
    void spawn(std::function<void()> body);
    // Запустить потоки и вести их по одному: на каждой паузе спросить strategy.pick(enabled, last).
    void run(Strategy& strategy);
    // Трасса прогона: буквы потоков, выбранных во всех решениях подряд, например "AAAABB".
    std::string trace_string() const;

    // доступ к планировщику из выполняющейся задачи
    static Scheduler& current();
    // пауза перед операцией, если после предыдущей паузы было общее действие
    void pause();
    void mark_touched();
    void record(const std::string& operation);

    // Если true, каждая операция с общими данными добавляет строку в log. Выставляет runner.
    bool logging = false;
    // Лог прогона: строки "<поток>  <операция>", например "A  lock mu", "A  balance -> 100".
    std::vector<std::string> log;
    // Пустая строка, если deadlock не было; иначе "held={a:A, b:B}" (этап 2).
    std::string deadlock;
};

// window() из тестовых программ: пауза перед следующей операцией с общими данными обязательна.
void point();
// Ждать, пока cond не станет true. До этого поток не попадает в enabled.
void await(std::function<bool()> cond);

}  // namespace sched
