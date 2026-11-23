#pragma once

#include <algorithm>
#include <cstdint>

namespace bambu_metrics {

struct PendingMetrics {
    bool any = false;
    bool has_current_layer = false;
    bool has_total_layers = false;
    bool has_remaining_minutes = false;
    bool has_percent = false;
    bool has_bed_temperature = false;
    uint16_t current_layer = 0;
    uint16_t total_layers = 0;
    uint16_t remaining_minutes = 0;
    uint16_t bed_temperature_deci_c = 0;
    uint8_t percent = 0;
};

struct Snapshot {
    PendingMetrics metrics{};
    uint32_t revision = 0;
    int64_t observed_us = 0;
    bool valid = false;
};

// Caller serializes every method with its platform lock. The mailbox retains
// only the latest value per field; it never queues MQTT payloads.
class Mailbox final {
public:
    void reset(uint32_t revision) {
        pending_ = PendingMetrics{};
        revision_ = revision;
        observed_us_ = 0;
    }

    void merge(const PendingMetrics &incoming, uint32_t revision, int64_t observed_us) {
        if (revision == 0 || !incoming.any) return;
        if (revision_ != revision) reset(revision);
        merge_fields(pending_, incoming, false);
        pending_.any = true;
        observed_us_ = std::max(observed_us_, observed_us);
    }

    bool take_if_due(int64_t now_us, int64_t last_publish_us, int64_t interval_us, Snapshot &out) {
        if (!pending_.any || (last_publish_us > 0 && now_us - last_publish_us < interval_us)) return false;
        out.metrics = pending_;
        out.revision = revision_;
        out.observed_us = observed_us_;
        out.valid = true;
        pending_ = PendingMetrics{};
        observed_us_ = 0;
        return true;
    }

    bool restore_if_current(const Snapshot &snapshot, uint32_t current_revision) {
        if (!snapshot.valid || snapshot.revision == 0 || snapshot.revision != current_revision ||
            revision_ != current_revision) return false;
        merge_fields(pending_, snapshot.metrics, true);
        pending_.any = pending_.any || snapshot.metrics.any;
        observed_us_ = std::max(observed_us_, snapshot.observed_us);
        return true;
    }

    bool has_pending() const { return pending_.any; }

private:
    static void merge_fields(PendingMetrics &target, const PendingMetrics &source, bool missing_only) {
#define MSP_MERGE_FIELD(name, value) \
        if (source.has_##name && (!missing_only || !target.has_##name)) { \
            target.value = source.value; \
            target.has_##name = true; \
        }
        MSP_MERGE_FIELD(current_layer, current_layer)
        MSP_MERGE_FIELD(total_layers, total_layers)
        MSP_MERGE_FIELD(remaining_minutes, remaining_minutes)
        MSP_MERGE_FIELD(percent, percent)
        MSP_MERGE_FIELD(bed_temperature, bed_temperature_deci_c)
#undef MSP_MERGE_FIELD
    }

    PendingMetrics pending_{};
    uint32_t revision_ = 1;
    int64_t observed_us_ = 0;
};

}  // namespace bambu_metrics
