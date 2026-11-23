#include "bambu_metrics_mailbox.hpp"
#include "bambu_subscription_policy.hpp"

#include <cassert>

int main() {
    using namespace bambu_subscription_policy;
    static_assert(!persistent_for_config_count(0));
    static_assert(persistent_for_config_count(1));
    static_assert(!persistent_for_config_count(2));
    constexpr uint32_t three_due_slots = (UINT32_C(1) << 0) | (UINT32_C(1) << 1) | (UINT32_C(1) << 3);
    static_assert(next_due_slot(three_due_slots, 4, 0) == 0);
    static_assert(next_due_slot(three_due_slots, 4, 1) == 1);
    static_assert(next_due_slot(three_due_slots, 4, 2) == 3);
    static_assert(next_due_slot(three_due_slots, 4, 4) == 0);
    static_assert(next_due_slot(0, 3, 2) == 3);
    static_assert(next_due_slot(three_due_slots, 0, 0) == 0);
    static_assert(next_due_slot(UINT32_MAX, 33, 0) == 33);
    static_assert(preempt_mqtt_for_tls_waiter(true, 1));
    static_assert(preempt_mqtt_for_tls_waiter(true, 3));
    static_assert(!preempt_mqtt_for_tls_waiter(true, 0));
    static_assert(!preempt_mqtt_for_tls_waiter(false, 1));
    static_assert(!stop_after_quiet_window(true, true, 9000000, 1500000));
    static_assert(stop_after_quiet_window(false, true, 1500000, 1500000));
    static_assert(!stop_after_quiet_window(false, false, 2000000, 1500000));
    static_assert(!connection_timed_out(true, true, 20000000, 15000000));
    static_assert(connection_timed_out(true, false, 15000000, 15000000));
    static_assert(connection_timed_out(false, true, 15000000, 15000000));

    bambu_metrics::Mailbox mailbox;
    mailbox.reset(7);
    bambu_metrics::PendingMetrics first{};
    first.any = first.has_current_layer = first.has_total_layers = true;
    first.current_layer = 10;
    first.total_layers = 345;
    mailbox.merge(first, 7, 100);

    bambu_metrics::Snapshot snapshot{};
    assert(!mailbox.take_if_due(900, 500, 1000, snapshot));
    assert(mailbox.take_if_due(1500, 500, 1000, snapshot));
    assert(snapshot.valid && snapshot.revision == 7 && snapshot.observed_us == 100);
    assert(snapshot.metrics.current_layer == 10 && snapshot.metrics.total_layers == 345);

    bambu_metrics::PendingMetrics newer{};
    newer.any = newer.has_current_layer = newer.has_percent = true;
    newer.current_layer = 11;
    newer.percent = 4;
    mailbox.merge(newer, 7, 200);
    assert(mailbox.restore_if_current(snapshot, 7));
    assert(mailbox.take_if_due(3000, 0, 1000, snapshot));
    assert(snapshot.metrics.current_layer == 11); // newer field wins
    assert(snapshot.metrics.total_layers == 345); // missing older field restored
    assert(snapshot.metrics.percent == 4);
    assert(snapshot.observed_us == 200);

    mailbox.merge(first, 8, 300);
    assert(!mailbox.restore_if_current(snapshot, 8)); // stale config generation is discarded
    bambu_metrics::Snapshot current{};
    assert(mailbox.take_if_due(4000, 0, 1000, current));
    assert(current.revision == 8 && current.metrics.current_layer == 10);

    return 0;
}
