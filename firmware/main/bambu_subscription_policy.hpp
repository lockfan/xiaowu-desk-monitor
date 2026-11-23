#pragma once

#include <cstddef>
#include <cstdint>

namespace bambu_subscription_policy {

constexpr bool persistent_for_config_count(size_t configured_count) {
    return configured_count == 1;
}

// Select at most one due printer per service-task turn, starting after the
// previously selected slot to preserve bounded round-robin fairness.
constexpr size_t next_due_slot(uint32_t eligible_mask, size_t slot_count, size_t start_slot) {
    if (slot_count == 0 || slot_count > 32) return slot_count;
    start_slot %= slot_count;
    for (size_t offset = 0; offset < slot_count; ++offset) {
        const size_t slot = (start_slot + offset) % slot_count;
        if ((eligible_mask & (UINT32_C(1) << slot)) != 0) return slot;
    }
    return slot_count;
}

// A live MQTT TLS session owns the global lease. Pause it when another TLS
// operation is waiting so bounded HTTP work can acquire the same lease.
constexpr bool preempt_mqtt_for_tls_waiter(bool lease_held, uint32_t waiter_count) {
    return lease_held && waiter_count > 0;
}

constexpr bool stop_after_quiet_window(bool persistent_subscription, bool report_seen,
                                       int64_t quiet_us, int64_t quiet_window_us) {
    return !persistent_subscription && report_seen && quiet_us >= quiet_window_us;
}

constexpr bool connection_timed_out(bool persistent_subscription, bool report_seen,
                                    int64_t elapsed_us, int64_t timeout_us) {
    return elapsed_us >= timeout_us && (!persistent_subscription || !report_seen);
}

}  // namespace bambu_subscription_policy
