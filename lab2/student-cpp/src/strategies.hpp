#pragma once
// Стратегии выбора следующего потока.
// FirstAlive — этап 1, Replay — этап 2, RandomPick — этап 3, Dfs — этап 4 (ограничение bound — этап 5).
// enabled — номера потоков, которые могут сделать шаг, по возрастанию; last — прошлый выбранный (-1 в начале).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "strategy.hpp"

namespace sched {

// Всегда первый поток из enabled.
struct FirstAlive : Strategy {
    int pick(const std::vector<int>& enabled, int) override {
        return enabled[0];
        //throw std::logic_error("TODO этап 1: FirstAlive::pick");
    }
};

// Проигрывает трассу: на i-м решении выбирает поток trace[i] ('A' -> 0, 'B' -> 1).
struct Replay : Strategy {
    explicit Replay(std::string trace) : trace_(std::move(trace)) {}

    // Сбросить позицию в трассе перед прогоном.
    void begin_run() override { position_ = 0; }

    int pick(const std::vector<int>& enabled, int) override {
        if (position_ >= trace_.size()) {
            throw std::logic_error("replay: trace ended before the run");
        }
        int picked = trace_[position_] - 'A';
        if (std::find(enabled.begin(), enabled.end(), picked) == enabled.end()) {
            throw std::logic_error("replay: selected thread is not enabled");
        }
        ++position_;
        return picked;
    }

private:
    std::string trace_;
    std::size_t position_ = 0;
};

// Случайный поток: enabled[rnd() % enabled.size()], rnd — std::mt19937(seed).
struct RandomPick : Strategy {
    explicit RandomPick(uint32_t seed) : rnd_(seed) {}

    int pick(const std::vector<int>& enabled, int) override {
        return enabled[rnd_() % enabled.size()];
    }

private:
    std::mt19937 rnd_;
};

// Stateless DFS по дереву выборов: каждый прогон с нуля, повторяет префикс прошлого и берёт следующий вариант.
// bound — максимум вытеснений (этап 5); для dfs runner передаёт INT_MAX.
struct Dfs : Strategy {
    explicit Dfs(int bound) : bound_(bound) {}
    // начинаем читать сохранённый путь с первого решения
    void begin_run() override {
        position_ = 0;
        preemptions_ = 0;
    }

    int pick(const std::vector<int>& enabled, int last) override {
        bool last_enabled = std::find(enabled.begin(), enabled.end(), last) != enabled.end();
        if (position_ == path_.size()) {
            node next;
            for (int candidate : enabled) {
                if (last_enabled && candidate != last && preemptions_ >= bound_) {
                    // пропускаем кандидатов которые потребуют вытеснений, которых уже не осталось
                    continue;
                }
                next.options.push_back(candidate);
            }
            path_.push_back(std::move(next));
        }
        auto& current = path_[position_];
        int picked = current.options[current.choice];
        if (last_enabled && picked != last) {
            ++preemptions_; // произошло вытеснение так как выбранный != крайнему
        }
        ++position_;
        return picked;
    }
    // Выбрать следующий путь; false — дерево обойдено.
    bool end_run() override {
        path_.resize(position_);
        while (!path_.empty()) {
            auto& current = path_.back();
            if (current.choice + 1 < current.options.size()) {
                ++current.choice;
                return true;
            }
            path_.pop_back();
        }
        return false;
    }

private:
    struct node {
        std::vector<int> options; // какие потоки были доступны в момент выбора
        std::size_t choice = 0; // индекс выбранного варианта среди options
    };

    int bound_;
    int preemptions_ = 0;
    std::vector<node> path_;
    std::size_t position_ = 0;  // текущая позиция в path_
};

}  // namespace sched
