#include "broker.hpp"
#include <charconv>
#include <chrono>
#include <limits>
#include <map>
#include <thread>
#include <unordered_set>

namespace {

bool is_blank(const std::string& field) {
    return field.find_first_not_of(" \t\n\r\f\v") == std::string::npos;
}

bool parse_amount(const std::string& field, std::int64_t& amount) {
    if (field.empty() || field.front() < '0' || field.front() > '9') return false;

    const char* end = field.data() + field.size();
    const auto parsed = std::from_chars(field.data(), end, amount);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

std::string order_key(const std::string& id) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string key;
    key.reserve(id.size());
    // кодируем байты, которые нельзя передавать в ключе протокола
    for (unsigned char byte : id) {
        if (byte > ' ' && byte < 127 && byte != ',' && byte != ';' && byte != '|' && byte != '%') {
            key += static_cast<char>(byte);
        } else {
            key += '%';
            key += hex[byte >> 4];
            key += hex[byte & 15];
        }
    }
    return key;
}

void add_amount(std::int64_t& total, std::int64_t amount) {
    if (amount > std::numeric_limits<std::int64_t>::max() - total) {
        throw std::overflow_error("сумма по категории не помещается в int64_t");
    }
    total += amount;
}

} // namespace

int partition(const std::string& category, int partitions) {
    // fnv-1a одинаково распределяет категории между процессами
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char byte : category) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    return static_cast<int>(hash % static_cast<std::uint64_t>(partitions));
}

void map(const Chunk& chunk, int partitions, int level, Broker& broker) {
    std::map<std::string, std::int64_t> totals;
    for (const auto& row : chunk.rows) {
        const auto fields = split(row, ',');
        std::int64_t amount = 0;
        if (fields.size() != 4 || is_blank(fields[0]) || is_blank(fields[1]) ||
            !parse_amount(fields[2], amount) ||
            (fields[3] != "PAID" && fields[3] != "PENDING" && fields[3] != "CANCELLED"))
        {
            if (level >= 3) broker.dlq(row);    // DLQ для третьего уровня
            continue;
        }
        if (fields[3] != "PAID") continue;

        const auto& category = fields[1];
        if (level == 1) {
            broker.append(partition(category, partitions), order_key(fields[0]), category, amount);
        } else {
            add_amount(totals[category], amount);   // локальная группировка при level >= 2
        }
    }

    // на первом уровне скипается
    for (const auto& [category, total] : totals) {
        // при повторной доставке id пачки останется тем же
        broker.append(partition(category, partitions), chunk.id + ":" + category, category, total);
    }
    broker.ack(chunk.tag);
}

void reduce(int partition, int level, Broker& broker) {
    std::map<std::string, std::int64_t> totals;
    std::unordered_set<std::string> seen;   // множество учтённых ключей
    int next = broker.offset(partition);

    while (true) {
        const auto batch = broker.read(partition, next, 128);
        if (batch.state == State::END) break;
        if (batch.state == State::WAIT) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        for (const auto& record : batch.records) {
            if (level == 4 && !seen.insert(record.key).second) {
                continue;   // пропускаем уже обработанные записи чтобы не дублировались
            }
            add_amount(totals[record.category], record.value);
        }
        // всегда двигаем оффсет (и для записей, которые уже учтены, чтобы всегда продвигаться вперёд)
        next = batch.records.back().offset + 1;
        broker.commit(partition, next);
    }

    for (const auto& [category, total] : totals) {
        if (total != 0) broker.result(partition, category, total);
    }
}
