#pragma once

#include <cstddef>
#include <cstdint>

namespace weather_component::policy {

template <size_t Capacity>
struct StableSlotPlan {
    int8_t config_index_by_slot[Capacity]{};
    int8_t previous_index_by_slot[Capacity]{};
    uint32_t configured_mask = 0;
    bool valid = true;
};

constexpr bool same_id(const char *left, const char *right) {
    if (!left || !right) return left == right;
    while (*left && *right) {
        if (*left++ != *right++) return false;
    }
    return *left == *right;
}

template <size_t Capacity>
constexpr StableSlotPlan<Capacity> plan_stable_slots(
    const char *const (&previous_ids)[Capacity],
    const int8_t (&previous_slot_by_config)[Capacity], size_t previous_count,
    const char *const (&next_ids)[Capacity], size_t next_count) {
    StableSlotPlan<Capacity> plan{};
    for (size_t slot = 0; slot < Capacity; ++slot) {
        plan.config_index_by_slot[slot] = -1;
        plan.previous_index_by_slot[slot] = -1;
    }
    if (previous_count > Capacity || next_count > Capacity) {
        plan.valid = false;
        return plan;
    }

    bool next_assigned[Capacity]{};
    for (size_t next_index = 0; next_index < next_count; ++next_index) {
        for (size_t previous_index = 0; previous_index < previous_count; ++previous_index) {
            if (!same_id(previous_ids[previous_index], next_ids[next_index])) continue;
            const int8_t slot = previous_slot_by_config[previous_index];
            if (slot < 0) break;
            if (static_cast<size_t>(slot) >= Capacity ||
                plan.config_index_by_slot[static_cast<size_t>(slot)] >= 0) {
                plan.valid = false;
                return plan;
            }
            plan.config_index_by_slot[static_cast<size_t>(slot)] = static_cast<int8_t>(next_index);
            plan.previous_index_by_slot[static_cast<size_t>(slot)] = static_cast<int8_t>(previous_index);
            plan.configured_mask |= 1U << static_cast<size_t>(slot);
            next_assigned[next_index] = true;
            break;
        }
    }

    for (size_t next_index = 0; next_index < next_count; ++next_index) {
        if (next_assigned[next_index]) continue;
        size_t slot = 0;
        while (slot < Capacity && plan.config_index_by_slot[slot] >= 0) ++slot;
        if (slot == Capacity) {
            plan.valid = false;
            return plan;
        }
        plan.config_index_by_slot[slot] = static_cast<int8_t>(next_index);
        plan.configured_mask |= 1U << slot;
    }
    return plan;
}

namespace tests {
constexpr size_t CAPACITY = 18;
constexpr const char *EMPTY_IDS[CAPACITY]{};

constexpr const char *AB_IDS[CAPACITY] = {"A", "B"};
constexpr int8_t AB_SLOTS[CAPACITY] = {0, 1};
constexpr const char *B_IDS[CAPACITY] = {"B"};
constexpr auto DELETE_FIRST = plan_stable_slots(AB_IDS, AB_SLOTS, 2, B_IDS, 1);
static_assert(DELETE_FIRST.valid && DELETE_FIRST.config_index_by_slot[1] == 0 &&
              DELETE_FIRST.previous_index_by_slot[1] == 1 && DELETE_FIRST.config_index_by_slot[0] == -1,
              "deleting an earlier sorted ID preserves the remaining runtime slot");

constexpr const char *AB_REVERSED_IDS[CAPACITY] = {"A", "B"};
constexpr const char *BA_IDS[CAPACITY] = {"B", "A"};
constexpr auto REORDERED = plan_stable_slots(AB_REVERSED_IDS, AB_SLOTS, 2, BA_IDS, 2);
static_assert(REORDERED.valid && REORDERED.config_index_by_slot[0] == 1 &&
              REORDERED.config_index_by_slot[1] == 0,
              "sorted configuration order does not move existing runtime slots");

constexpr const char *BC_IDS[CAPACITY] = {"B", "C"};
constexpr auto REPLACED = plan_stable_slots(AB_IDS, AB_SLOTS, 2, BC_IDS, 2);
static_assert(REPLACED.valid && REPLACED.config_index_by_slot[1] == 0 &&
              REPLACED.config_index_by_slot[0] == 1 && REPLACED.previous_index_by_slot[0] == -1,
              "replacing one ID reuses a free slot while preserving the other ID");

constexpr const char *FULL_IDS[CAPACITY] = {
    "00", "01", "02", "03", "04", "05", "06", "07", "08",
    "09", "10", "11", "12", "13", "14", "15", "16", "17"};
constexpr int8_t FULL_SLOTS[CAPACITY] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17};
constexpr auto OVER_CAPACITY = plan_stable_slots(FULL_IDS, FULL_SLOTS, 18, EMPTY_IDS, 19);
static_assert(!OVER_CAPACITY.valid, "the stable slot planner rejects a 19th instance");
}  // namespace tests

}  // namespace weather_component::policy
