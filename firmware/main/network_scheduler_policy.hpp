#pragma once

#include <cstdint>
#include <limits>

namespace network::policy {

constexpr int64_t PRIORITY_AGING_INTERVAL_US = 15LL * 1000000LL;
constexpr uint32_t MAX_RETRY_DELAY_MS = 15000;

enum class SlotPhase : uint8_t {
    Free,
    Queued,
    Running,
};

constexpr bool reserved(SlotPhase phase) {
    return phase != SlotPhase::Free;
}

constexpr bool queued(SlotPhase phase) {
    return phase == SlotPhase::Queued;
}

constexpr SlotPhase claim_queued(SlotPhase phase) {
    return phase == SlotPhase::Queued ? SlotPhase::Running : phase;
}

constexpr SlotPhase release_running(SlotPhase phase) {
    return phase == SlotPhase::Running ? SlotPhase::Free : phase;
}

constexpr uint8_t effective_priority(uint8_t base, int64_t queued_at_us,
                                    int64_t now_us, uint8_t maximum) {
    if (now_us <= queued_at_us) return base;
    const uint64_t promotions = static_cast<uint64_t>(now_us - queued_at_us) /
                                static_cast<uint64_t>(PRIORITY_AGING_INTERVAL_US);
    const uint64_t aged = static_cast<uint64_t>(base) + promotions;
    return static_cast<uint8_t>(aged < maximum ? aged : maximum);
}

constexpr bool precedes(uint8_t candidate_priority, uint64_t candidate_sequence,
                        bool has_selection, uint8_t selected_priority,
                        uint64_t selected_sequence) {
    return !has_selection || candidate_priority > selected_priority ||
        (candidate_priority == selected_priority && candidate_sequence < selected_sequence);
}

constexpr uint32_t retry_delay_ms(uint16_t initial_delay_ms, uint8_t attempt) {
    uint64_t delay = initial_delay_ms;
    for (uint8_t index = 0; index < attempt && delay < MAX_RETRY_DELAY_MS; ++index)
        delay *= 2;
    return static_cast<uint32_t>(delay < MAX_RETRY_DELAY_MS ? delay : MAX_RETRY_DELAY_MS);
}

constexpr bool retry_deadline_allows(bool retryable, uint8_t attempt,
                                     uint8_t max_attempts, uint32_t delay_ms,
                                     int64_t completed_at_us, int64_t deadline_us,
                                     int64_t &retry_at_us) {
    if (!retryable || static_cast<uint16_t>(attempt) + 1 >= max_attempts)
        return false;
    if (delay_ms == 0) {
        retry_at_us = completed_at_us;
        return retry_at_us < deadline_us;
    }
    const int64_t maximum = std::numeric_limits<int64_t>::max();
    if (completed_at_us > maximum - static_cast<int64_t>(delay_ms) * 1000) return false;
    retry_at_us = completed_at_us + static_cast<int64_t>(delay_ms) * 1000;
    return retry_at_us < deadline_us;
}

constexpr uint32_t remaining_timeout_ms(int64_t deadline_us, int64_t now_us,
                                        uint32_t maximum_ms) {
    if (deadline_us <= now_us) return 0;
    const uint64_t remaining_us = static_cast<uint64_t>(deadline_us - now_us);
    const uint64_t remaining_ms = remaining_us / 1000 + (remaining_us % 1000 ? 1U : 0U);
    return static_cast<uint32_t>(remaining_ms < maximum_ms ? remaining_ms : maximum_ms);
}

}  // namespace network::policy
