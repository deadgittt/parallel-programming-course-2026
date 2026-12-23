#pragma once
// Этап 1: общая переменная. Перед каждым чтением/записью — точка переключения (пауза планировщика),
// после — строка в лог: чтение "<имя> -> <значение>", запись "<имя> = <значение>".
// get_acquire/set_release для планировщика ведут себя так же, как get/set.
#include <string>
#include <utility>

#include "scheduler.hpp"

namespace sched {

template <class T>
class shared {
public:
    shared(std::string name, T value) : name_(std::move(name)), v_(value) {}
    shared(const shared&) = delete;
    shared& operator=(const shared&) = delete;

    // Чтение с паузой перед ним.
    T get() {
        auto& scheduler = Scheduler::current(); // ссылка на планировщик, управляющий этим потоком
        scheduler.pause();  // мехагнизм паузы до чтения числа
        T value = v_;
        scheduler.mark_touched();   // поток обратился к общим данным
        scheduler.record(name_ + " -> " + std::to_string(value));   // журналируем чтение
        return value;
    }
    // Запись с паузой перед ней.
    void set(T value) {
        auto& scheduler = Scheduler::current();
        scheduler.pause();
        v_ = value;
        scheduler.mark_touched();
        scheduler.record(name_ + " = " + std::to_string(value));
    }
    // То же, что get(): планировщик не моделирует порядки памяти.
    T get_acquire() { return get(); }
    // То же, что set(x).
    void set_release(T x) { set(x); }
    // Чтение без паузы и без лога: для проверок после прогона и условий await.
    T peek() const { return v_; }

    operator T() { return get(); }
    shared& operator=(T x) { set(x); return *this; }
    // Чтение + запись: две точки переключения.
    shared& operator+=(T x) { T t = get(); set(t + x); return *this; }
    shared& operator-=(T x) { T t = get(); set(t - x); return *this; }

private:
    std::string name_;
    T v_;
};

}  // namespace sched
