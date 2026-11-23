#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace agenda::provider_history {

struct HistoryEntry {
    uint8_t digest[12]{};
    uint8_t used = 0;
    uint8_t completed = 0;
    uint8_t overdue = 0;
    uint8_t reserved = 0; // Set when this ID appeared in the latest active-task response.
};

// Merge one fully successful poll into the in-memory daily ID set. Capacity is
// checked before mutation, so a limit failure leaves the previous day state intact.
inline bool apply_observation(HistoryEntry *history, size_t &history_count,
                              const HistoryEntry *observed, size_t observed_count,
                              size_t capacity, size_t &latest_active_count) {
    latest_active_count = 0;
    if (!history || (observed_count && !observed) || history_count > capacity || observed_count > capacity) return false;
    const auto find = [](const HistoryEntry *entries, size_t count, const uint8_t *digest) {
        size_t index = 0;
        while (index < count && (!entries[index].used ||
               std::memcmp(entries[index].digest, digest, sizeof(entries[index].digest)) != 0)) ++index;
        return index;
    };

    size_t additional = 0;
    for (size_t i = 0; i < observed_count; ++i) {
        if (!observed[i].used) continue;
        if (find(history, history_count, observed[i].digest) < history_count) continue;
        if (find(observed, i, observed[i].digest) == i) ++additional;
    }
    if (additional > capacity - history_count) return false;

    for (size_t i = 0; i < history_count; ++i) history[i].reserved = 0;
    for (size_t i = 0; i < observed_count; ++i) {
        if (!observed[i].used) continue;
        size_t target = find(history, history_count, observed[i].digest);
        if (target == history_count) {
            target = history_count++;
            history[target] = {};
            std::memcpy(history[target].digest, observed[i].digest, sizeof(history[target].digest));
            history[target].used = 1;
        }
        if (observed[i].reserved && !history[target].reserved) {
            history[target].reserved = 1;
            ++latest_active_count;
        }
    }
    return latest_active_count <= history_count;
}

} // namespace agenda::provider_history
