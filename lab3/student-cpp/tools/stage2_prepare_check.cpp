#include <exception>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "stage2_common.hpp"

int main() {
    try {
        // небольшой искусственный поиск: разные рейсы одного сегмента и пересадка через полночь
        lab3::search request;
        request.id = 42;
        request.from = "YKR";
        request.to = "VKO";
        request.day = 5;

        const lab3::flight first{11, "IB", "YKR", "MAD", 5 * 1440 + 20 * 60,
                                5 * 1440 + 21 * 60, 1000};
        const lab3::flight second{21, "IB", "MAD", "VKO", 6 * 1440 + 60,
                                 6 * 1440 + 180, 2000};
        auto same_key = first;
        same_key.id = 12;
        same_key.dep += 15;
        same_key.arr += 15;
        auto other_airline = first;
        other_airline.id = 13;
        other_airline.airline = "LH";
        auto other_day = second;
        other_day.id = 22;
        other_day.dep = 5 * 1440 + 23 * 60;
        other_day.arr = 6 * 1440 + 60;
        request.routes = {{{first, second}}, {{same_key, second}}, {{other_airline, other_day}}};

        const auto prepared = stage2::prepare_search(request);
        const std::vector<lab3::price_key> expected_keys{
            {"IB", "YKR", "MAD", 5}, {"IB", "MAD", "VKO", 6},
            {"LH", "YKR", "MAD", 5}, {"IB", "MAD", "VKO", 5},
        };
        const std::vector<std::vector<std::size_t>> expected_routes{{0, 1}, {0, 1}, {2, 3}};
        if (prepared.keys != expected_keys || prepared.route_keys != expected_routes) {
            throw std::runtime_error("incorrect keys or route mapping");
        }

        std::cout << "synthetic search: 3 routes, 6 flight occurrences, " << prepared.keys.size()
                  << " unique keys\n";
        for (std::size_t k = 0; k < prepared.keys.size(); ++k) {
            std::cout << "key " << k << ": " << prepared.keys[k].str() << '\n';
        }
        for (std::size_t r = 0; r < prepared.route_keys.size(); ++r) {
            std::cout << "route " << r << ":";
            for (const auto key_index : prepared.route_keys[r]) {
                std::cout << ' ' << key_index;
            }
            std::cout << '\n';
        }

        using kind = lab3::price_result::kind;
        using status = lab3::answer::status;
        const std::vector<lab3::price_result> complete_replies{
            {kind::ok, {{11, 1100}, {12, 1200}}}, {kind::ok, {{21, 2100}}},
            {kind::ok, {{13, 1300}}}, {kind::ok, {{22, 2200}}},
        };
        auto answer = stage2::build_answer(request, prepared, complete_replies);
        if (answer.routes.size() != 3 || answer.top != std::vector<int>{0, 1, 2}
            || answer.routes[0].st != status::priced || answer.routes[0].price != 3200
            || answer.routes[1].st != status::priced || answer.routes[1].price != 3300
            || answer.routes[2].st != status::priced || answer.routes[2].price != 3500) {
            throw std::runtime_error("incorrect live prices or top");
        }

        // один общий ответ может подтвердить места на одном рейсе и их отсутствие на другом
        auto replies = complete_replies;
        replies[0].flights = {{12, 1200}};
        answer = stage2::build_answer(request, prepared, replies);
        if (answer.routes[0].st != status::no_seats || answer.routes[1].st != status::priced
            || answer.routes[1].price != 3300 || answer.top != std::vector<int>{1, 2}) {
            throw std::runtime_error("incorrect handling of a missing flight in an OK reply");
        }

        // ни ошибка, ни таймаут не означают отсутствие мест
        for (const auto failure : {kind::err, kind::limit, kind::timeout}) {
            replies = complete_replies;
            replies[0] = {failure, {}};
            answer = stage2::build_answer(request, prepared, replies);
            if (answer.routes[0].st != status::unpriced || answer.routes[1].st != status::unpriced
                || answer.top != std::vector<int>{2}) {
                throw std::runtime_error("incorrect handling of an unanswered key");
            }
        }

        // неизвестная цена первого рейса не скрывает подтверждённое отсутствие мест на втором
        replies = complete_replies;
        replies[0] = {};
        replies[1] = {kind::ok, {}};
        answer = stage2::build_answer(request, prepared, replies);
        if (answer.routes[0].st != status::no_seats || answer.routes[1].st != status::no_seats
            || answer.top != std::vector<int>{2}) {
            throw std::runtime_error("NO_SEATS must take precedence over UNPRICED");
        }
        std::cout << "answer checks passed: live prices, shared keys, missing seats, failures, status priority\n";
        std::cout << "checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
