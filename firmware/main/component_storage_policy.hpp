#pragma once

#include <cstdint>
#include <cstddef>

namespace component::storage_policy {

enum class ActiveKind : uint8_t { ClockDate, Weather, Countdown, Bambu, AiUsage, DailyQuote, Agenda, Gmail };

// Reconstructs the device-wide active set from the existing per-type stores.
// It deliberately keeps counts only; the component stores remain the owners of
// stable IDs and their existing NVS schemas.
class ActiveWorksetState {
public:
    static constexpr uint8_t LIMIT = 18;

private:
    static constexpr uint8_t KIND_COUNT = 8;
    static constexpr uint8_t READY_MASK = (1U << KIND_COUNT) - 1U;
    uint8_t counts_[KIND_COUNT]{};
    uint8_t registered_mask_ = 0;

    static constexpr uint8_t index(ActiveKind kind) {
        return static_cast<uint8_t>(kind);
    }
    static constexpr uint8_t kind_capacity(ActiveKind kind) {
        return kind == ActiveKind::Bambu || kind == ActiveKind::AiUsage ? 9 :
            kind == ActiveKind::Agenda ? 1 :
            kind == ActiveKind::Gmail ? 1 :
            kind == ActiveKind::DailyQuote ? 1 : 18;
    }

public:
    constexpr bool register_count(ActiveKind kind, size_t count) {
        const uint8_t slot = index(kind);
        if (slot >= KIND_COUNT || count > kind_capacity(kind)) return false;
        const uint8_t bit = 1U << slot;
        if (registered_mask_ & bit) return counts_[slot] == count;
        counts_[slot] = static_cast<uint8_t>(count);
        registered_mask_ |= bit;
        return true;
    }

    constexpr bool ready() const { return registered_mask_ == READY_MASK; }

    constexpr uint8_t total() const {
        uint8_t sum = 0;
        for (uint8_t count : counts_) sum = static_cast<uint8_t>(sum + count);
        return sum;
    }

    constexpr bool over_capacity() const { return ready() && total() > LIMIT; }

    constexpr uint8_t count(ActiveKind kind) const {
        const uint8_t slot = index(kind);
        return slot < KIND_COUNT ? counts_[slot] : 0;
    }

    constexpr bool can_replace(ActiveKind kind, size_t next_count) const {
        const uint8_t slot = index(kind);
        if (!ready() || slot >= KIND_COUNT || next_count > kind_capacity(kind)) return false;
        const uint8_t current = counts_[slot];
        if (total() > LIMIT) return next_count <= current;
        return static_cast<size_t>(total() - current) + next_count <= LIMIT;
    }

    constexpr bool publish_count(ActiveKind kind, size_t next_count) {
        const uint8_t slot = index(kind);
        if (!can_replace(kind, next_count)) return false;
        counts_[slot] = static_cast<uint8_t>(next_count);
        return true;
    }
};

constexpr bool active_workset_contract() {
    ActiveWorksetState at_limit;
    if (!at_limit.register_count(ActiveKind::ClockDate, 18) ||
        !at_limit.register_count(ActiveKind::Weather, 0) ||
        !at_limit.register_count(ActiveKind::Countdown, 0) ||
        !at_limit.register_count(ActiveKind::Bambu, 0) ||
        !at_limit.register_count(ActiveKind::AiUsage, 0) ||
        !at_limit.register_count(ActiveKind::DailyQuote, 0) ||
        !at_limit.register_count(ActiveKind::Agenda, 0) ||
        !at_limit.register_count(ActiveKind::Gmail, 0) ||
        !at_limit.ready() || at_limit.total() != 18 || at_limit.over_capacity()) return false;
    if (at_limit.can_replace(ActiveKind::Weather, 1) ||
        !at_limit.can_replace(ActiveKind::ClockDate, 17) ||
        !at_limit.publish_count(ActiveKind::ClockDate, 17) ||
        !at_limit.can_replace(ActiveKind::Weather, 1) ||
        !at_limit.publish_count(ActiveKind::Weather, 1) || at_limit.total() != 18) return false;

    ActiveWorksetState legacy_over_limit;
    if (!legacy_over_limit.register_count(ActiveKind::ClockDate, 18) ||
        !legacy_over_limit.register_count(ActiveKind::Weather, 1) ||
        !legacy_over_limit.register_count(ActiveKind::Countdown, 0) ||
        !legacy_over_limit.register_count(ActiveKind::Bambu, 0) ||
        !legacy_over_limit.register_count(ActiveKind::AiUsage, 0) ||
        !legacy_over_limit.register_count(ActiveKind::DailyQuote, 0) ||
        !legacy_over_limit.register_count(ActiveKind::Agenda, 0) ||
        !legacy_over_limit.register_count(ActiveKind::Gmail, 0) ||
        !legacy_over_limit.over_capacity() ||
        legacy_over_limit.can_replace(ActiveKind::ClockDate, 19) ||
        legacy_over_limit.can_replace(ActiveKind::Weather, 2) ||
        !legacy_over_limit.can_replace(ActiveKind::ClockDate, 17) ||
        !legacy_over_limit.publish_count(ActiveKind::ClockDate, 17) ||
        legacy_over_limit.over_capacity() || legacy_over_limit.total() != 18) return false;
    return true;
}

// Pure ownership state. The production wrapper protects it with a short
// internal-RAM critical section; tests exercise expiry and stale-token rules.
class WorkspaceLeaseState {
    uintptr_t owner_ = 0;
    uint32_t generation_ = 0;
    int64_t touched_us_ = 0;
    uint16_t active_users_ = 0;

public:
    constexpr bool acquire(uintptr_t owner, int64_t now_us, int64_t lease_us,
                           uint32_t &generation) {
        if (owner == 0 || lease_us <= 0) return false;
        const bool expired = owner_ == 0 ||
            (active_users_ == 0 && now_us >= touched_us_ && now_us - touched_us_ >= lease_us);
        if (!expired) return false;
        owner_ = owner;
        ++generation_;
        if (generation_ == 0) ++generation_;
        touched_us_ = now_us;
        generation = generation_;
        return true;
    }

    constexpr bool enter(uintptr_t owner, uint32_t generation, int64_t now_us,
                         int64_t lease_us) {
        if (owner == 0 || owner != owner_ || generation != generation_ ||
            active_users_ == UINT16_MAX || now_us < touched_us_ ||
            now_us - touched_us_ >= lease_us) return false;
        ++active_users_;
        return true;
    }

    constexpr bool exit(uintptr_t owner, uint32_t generation) {
        if (owner != owner_ || generation != generation_ || active_users_ == 0) return false;
        --active_users_;
        return true;
    }

    constexpr bool begin_reclaim(uintptr_t owner, uint32_t generation) {
        if (owner != owner_ || generation != generation_ || active_users_ != 0 ||
            active_users_ == UINT16_MAX) return false;
        ++active_users_;
        return true;
    }

    constexpr bool touch(uintptr_t owner, uint32_t generation, int64_t now_us) {
        if (owner != owner_ || generation != generation_ || active_users_ != 0 || now_us < touched_us_)
            return false;
        touched_us_ = now_us;
        return true;
    }

    constexpr bool release(uintptr_t owner, uint32_t generation) {
        if (owner != owner_ || generation != generation_ || active_users_ != 0) return false;
        owner_ = 0;
        touched_us_ = 0;
        return true;
    }
};

template<class Persist, class Publish>
constexpr int persist_then_publish(Persist persist, Publish publish) {
    const int result = persist();
    if (result == 0) publish();
    return result;
}

constexpr bool workspace_lease_contract() {
    WorkspaceLeaseState state;
    uint32_t first = 0, second = 0;
    if (!state.acquire(1, 100, 10, first) || !state.enter(1, first, 105, 10)) return false;
    if (state.acquire(2, 200, 10, second)) return false; // active operation pins expired owner
    if (!state.exit(1, first) || !state.acquire(2, 200, 10, second)) return false;
    if (state.enter(1, first, 201, 10) || !state.begin_reclaim(2, second)) return false;
    if (state.acquire(3, 300, 10, first) || !state.exit(2, second) || !state.release(2, second)) return false;
    return state.acquire(3, 300, 10, first);
}

constexpr bool persist_failure_does_not_publish() {
    int published = 7;
    const int failed = persist_then_publish([] { return -1; }, [&] { published = 9; });
    if (failed != -1 || published != 7) return false;
    const int succeeded = persist_then_publish([] { return 0; }, [&] { published = 9; });
    return succeeded == 0 && published == 9;
}

static_assert(workspace_lease_contract(), "PSRAM workspace ownership and stale-token contract changed");
static_assert(persist_failure_does_not_publish(), "Failed persistence must not publish active settings");
static_assert(active_workset_contract(), "Device-wide active workset admission contract changed");

} // namespace component::storage_policy
