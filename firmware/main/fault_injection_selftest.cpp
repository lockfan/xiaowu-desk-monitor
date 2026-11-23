#include "fault_injection.hpp"

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
#include "bambu_component.hpp"
#include "component_storage.hpp"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/task.h"
#include "image_receiver.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
constexpr char TAG[] = "fault-selftest";
constexpr char PROBE_KEY[] = "__fi_probe";
constexpr uint32_t BASELINE_MARKER = 0x53414645;
struct ProbeSettings {
    uint32_t marker;
    uint32_t value;
};
static_assert(std::is_trivially_copyable_v<ProbeSettings>);

struct SnapshotProbe {
    uint32_t sequence = 0;
    uint32_t inverse = 0;
    uint8_t repeated[48]{};
};
static_assert(std::is_trivially_copyable_v<SnapshotProbe>);
using SnapshotProbeBuffer = component::DataBuffer<SnapshotProbe, 2>;
SnapshotProbeBuffer snapshot_probe;
SnapshotProbeBuffer failed_snapshot_probe;
struct SnapshotStressContext {
    SnapshotProbeBuffer *buffer = nullptr;
    std::atomic<bool> finished{false};
    std::atomic<bool> passed{true};
};
SnapshotStressContext snapshot_stress;

bool coherent_snapshot(const SnapshotProbe &snapshot) {
    if (snapshot.inverse != ~snapshot.sequence) return false;
    const uint8_t expected = static_cast<uint8_t>(snapshot.sequence & 0xffU);
    for (const uint8_t value : snapshot.repeated) if (value != expected) return false;
    return true;
}

void snapshot_writer_task(void *argument) {
    auto &context = *static_cast<SnapshotStressContext *>(argument);
    for (uint32_t sequence = 1; sequence <= 300; ++sequence) {
        SnapshotProbe snapshot{};
        snapshot.sequence = sequence;
        snapshot.inverse = ~sequence;
        std::memset(snapshot.repeated, static_cast<int>(sequence & 0xffU), sizeof(snapshot.repeated));
        if (!context.buffer->publish(0, 3, snapshot, component::Source::SystemTime,
                                     esp_timer_get_time(), 0)) {
            context.passed.store(false, std::memory_order_release);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    context.finished.store(true, std::memory_order_release);
    vTaskDelete(nullptr);
}

bool read_coherent_snapshot(SnapshotProbeBuffer &buffer, size_t index, uint32_t revision) {
    SnapshotProbe value{};
    component::DataMeta metadata{};
    return buffer.copy(index, revision, value, metadata) && metadata.valid && coherent_snapshot(value);
}

esp_err_t validate_probe(const ProbeSettings &blob) {
    return blob.marker == BASELINE_MARKER ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void report(const char *name, bool passed, bool &all_passed) {
    ESP_LOGI(TAG, "%s: %s", name, passed ? "PASS" : "FAIL");
    all_passed = all_passed && passed;
}
}

esp_err_t run_fault_injection_selftest() {
    bool all_passed = true;
    bool found = false;
    ProbeSettings saved{};
    ProbeSettings baseline{BASELINE_MARKER, 11};
    ProbeSettings next{BASELINE_MARKER, 12};
    bool changed = false;
    uint32_t revision_before = 0;
    uint8_t workspace_owner = 0;
    uint32_t workspace_generation = 0;
    void *workspace = nullptr;

    esp_err_t result = component::settings_write_blob(PROBE_KEY, nullptr, sizeof(ProbeSettings));
    if (result == ESP_OK) result = component::settings_write_blob(PROBE_KEY, &baseline, sizeof(baseline));
    if (result != ESP_OK) return result;

    static component::Settings<ProbeSettings> settings;
    component::fault_injection::fail_next_settings_blob_allocation();
    const esp_err_t allocation_result = settings.load(PROBE_KEY, validate_probe);
    report("settings PSRAM allocation failure returns NO_MEM",
           allocation_result == ESP_ERR_NO_MEM, all_passed);
    result = component::settings_read_blob(PROBE_KEY, &saved, sizeof(saved), found);
    report("settings allocation failure leaves persisted value unchanged",
           result == ESP_OK && found && std::memcmp(&saved, &baseline, sizeof(saved)) == 0,
           all_passed);

    result = settings.load(PROBE_KEY, validate_probe);
    report("settings load recovers after allocation failure", result == ESP_OK, all_passed);
    if (result != ESP_OK) all_passed = false;
    if (result == ESP_OK) {
        report("recovered settings allocation resides in PSRAM",
               esp_ptr_external_ram(settings.fault_test_active_address()), all_passed);
        settings.read([&](const ProbeSettings &, uint32_t revision) { revision_before = revision; });
    }

    result = clock_date_fault_test_response_lifetime();
    report("clock config response survives request deletion", result == ESP_OK, all_passed);
    result = countdown_fault_test_response_lifetime();
    report("countdown config response survives request deletion", result == ESP_OK, all_passed);
    result = bambu_service_fault_test_mqtt_fragment_callback();
    report("Bambu MQTT callback parses a split report and bounded fields", result == ESP_OK, all_passed);

    result = snapshot_probe.init();
    report("snapshot buffer initializes in PSRAM", result == ESP_OK &&
           snapshot_probe.fault_test_storage_address() &&
           esp_ptr_external_ram(snapshot_probe.fault_test_storage_address()) &&
           snapshot_probe.fault_test_storage_bytes() > sizeof(SnapshotProbe) * 2,
           all_passed);
    SnapshotProbe stable{};
    stable.sequence = 41;
    stable.inverse = ~stable.sequence;
    std::memset(stable.repeated, 41, sizeof(stable.repeated));
    snapshot_probe.reset(0, 1);
    snapshot_probe.reset(1, 1);
    const bool stable_published = snapshot_probe.publish(0, 1, stable, component::Source::Http,
                                                        esp_timer_get_time(), 0);
    component::fault_injection::fail_next_snapshot_allocation();
    const esp_err_t snapshot_alloc_failure = failed_snapshot_probe.init();
    SnapshotProbe retained{};
    component::DataMeta retained_meta{};
    const bool retained_after_failure = snapshot_probe.copy(0, 1, retained, retained_meta) &&
        retained_meta.valid && std::memcmp(&retained, &stable, sizeof(stable)) == 0;
    report("snapshot allocation failure returns NO_MEM and preserves the active last-good value",
           stable_published && snapshot_alloc_failure == ESP_ERR_NO_MEM && retained_after_failure,
           all_passed);
    result = failed_snapshot_probe.init();
    report("snapshot allocation recovers without internal-RAM fallback", result == ESP_OK &&
           failed_snapshot_probe.fault_test_storage_address() &&
           esp_ptr_external_ram(failed_snapshot_probe.fault_test_storage_address()), all_passed);

    snapshot_probe.fail(0, 1, "snapshot-probe-error");
    retained = SnapshotProbe{};
    retained_meta = component::DataMeta{};
    const bool failure_retains_value = snapshot_probe.copy(0, 1, retained, retained_meta) &&
        retained_meta.valid && retained_meta.stale &&
        std::strcmp(retained_meta.error, "snapshot-probe-error") == 0 &&
        std::memcmp(&retained, &stable, sizeof(stable)) == 0;
    report("snapshot source failure marks stale and retains last-good body", failure_retains_value, all_passed);

    SnapshotProbe older = stable;
    older.sequence = 40;
    older.inverse = ~older.sequence;
    std::memset(older.repeated, 40, sizeof(older.repeated));
    const bool older_rejected = !snapshot_probe.publish(0, 1, older, component::Source::Http,
                                                        retained_meta.observed_us - 1, 0) &&
        snapshot_probe.copy(0, 1, retained, retained_meta) &&
        std::memcmp(&retained, &stable, sizeof(stable)) == 0;
    report("out-of-order snapshot result is rejected", older_rejected, all_passed);

    SnapshotProbe other{};
    other.sequence = 73;
    other.inverse = ~other.sequence;
    std::memset(other.repeated, 73, sizeof(other.repeated));
    const bool isolated_publish = snapshot_probe.publish(1, 1, other, component::Source::Http,
                                                          esp_timer_get_time(), 0);
    snapshot_probe.reset(0, 2);
    const bool stale_revision_rejected = !snapshot_probe.publish(0, 1, stable, component::Source::Http,
                                                                 esp_timer_get_time(), 0) &&
        !snapshot_probe.edit(0, 1, [](SnapshotProbe &value, component::DataMeta &) {
            value.sequence = 99;
        });
    SnapshotProbe isolated{};
    component::DataMeta isolated_meta{};
    const bool sibling_slot_retained = snapshot_probe.copy(1, 1, isolated, isolated_meta) &&
        isolated_meta.valid && std::memcmp(&isolated, &other, sizeof(other)) == 0;
    report("stale revision is rejected and instance slots remain isolated",
           isolated_publish && stale_revision_rejected && sibling_slot_retained, all_passed);

    SnapshotProbe seed{};
    seed.inverse = ~seed.sequence;
    snapshot_probe.reset(0, 3);
    const bool seed_ok = snapshot_probe.publish(0, 3, seed, component::Source::SystemTime,
                                                esp_timer_get_time(), 0);
    snapshot_stress.buffer = &snapshot_probe;
    snapshot_stress.finished.store(false, std::memory_order_release);
    snapshot_stress.passed.store(seed_ok, std::memory_order_release);
    TaskHandle_t snapshot_writer = nullptr;
    const BaseType_t task_created = xTaskCreate(snapshot_writer_task, "snapshot-coherence", 3072,
        &snapshot_stress, tskIDLE_PRIORITY + 2, &snapshot_writer);
    bool coherence_ok = task_created == pdPASS;
    const TickType_t stress_started = xTaskGetTickCount();
    while (task_created == pdPASS && !snapshot_stress.finished.load(std::memory_order_acquire) &&
           xTaskGetTickCount() - stress_started < pdMS_TO_TICKS(5000)) {
        coherence_ok = read_coherent_snapshot(snapshot_probe, 0, 3) && coherence_ok;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (coherence_ok && !snapshot_stress.finished.load(std::memory_order_acquire)) coherence_ok = false;
    if (coherence_ok) coherence_ok = snapshot_stress.passed.load(std::memory_order_acquire) &&
                                      read_coherent_snapshot(snapshot_probe, 0, 3);
    report("concurrent snapshot reads never observe a torn value", coherence_ok, all_passed);

    component::fault_injection::fail_next_workspace_allocation();
    const esp_err_t workspace_failure = component::workspace_acquire(
        &workspace_owner, 64, workspace_generation, workspace);
    report("shared PSRAM workspace allocation failure returns NO_MEM",
           workspace_failure == ESP_ERR_NO_MEM && workspace == nullptr, all_passed);
    result = component::workspace_acquire(&workspace_owner, 64, workspace_generation, workspace);
    const bool workspace_is_psram = result == ESP_OK && workspace && esp_ptr_external_ram(workspace);
    report("shared workspace recovers in PSRAM without internal fallback", workspace_is_psram, all_passed);
    if (result == ESP_OK) component::workspace_release(&workspace_owner, workspace_generation);

    component::fault_injection::fail_next_probe_nvs_write();
    const esp_err_t write_failure = settings.replace(next, changed);
    settings.read([&](const ProbeSettings &active, uint32_t revision) {
        report("NVS write failure keeps active value and revision",
               write_failure == ESP_FAIL && !changed &&
                   std::memcmp(&active, &baseline, sizeof(active)) == 0 && revision == revision_before,
               all_passed);
    });
    result = component::settings_read_blob(PROBE_KEY, &saved, sizeof(saved), found);
    report("NVS write failure leaves old durable value",
           result == ESP_OK && found && std::memcmp(&saved, &baseline, sizeof(saved)) == 0,
           all_passed);

    changed = false;
    result = settings.replace(next, changed);
    settings.read([&](const ProbeSettings &active, uint32_t revision) {
        report("settings replace recovers after NVS write failure",
               result == ESP_OK && changed && std::memcmp(&active, &next, sizeof(active)) == 0 &&
                   revision == component::next_revision(revision_before),
               all_passed);
    });
    result = component::settings_read_blob(PROBE_KEY, &saved, sizeof(saved), found);
    report("recovered settings value is durable",
           result == ESP_OK && found && std::memcmp(&saved, &next, sizeof(saved)) == 0,
           all_passed);

    const ImageReceiverInitFailPoint fail_points[] = {
        ImageReceiverInitFailPoint::Buffer,
        ImageReceiverInitFailPoint::Mutex,
        ImageReceiverInitFailPoint::Queue,
    };
    const char *const fail_names[] = {"buffer", "mutex", "queue"};
    static ImageReceiver receivers[3];
    for (size_t i = 0; i < 3; ++i) {
        image_receiver_fault_inject_once(fail_points[i]);
        const esp_err_t init_result = receivers[i].init();
        const bool clean = image_receiver_fault_test_resources_clean(receivers[i]);
        char label[96];
        std::snprintf(label, sizeof(label), "ImageReceiver %s-init failure cleans partial resources", fail_names[i]);
        report(label, init_result == ESP_ERR_NO_MEM && clean, all_passed);
    }

    const esp_err_t cleanup_result = component::settings_write_blob(
        PROBE_KEY, nullptr, sizeof(ProbeSettings));
    report("test-only NVS key removed", cleanup_result == ESP_OK, all_passed);
    result = bambu_component_fault_test_bam2_migration();
    report("Bambu BAM2 fixture migrates and retires old store", result == ESP_OK, all_passed);
    result = bambu_component_fault_test_legacy_migration();
    report("Bambu legacy single-printer fixture migrates and clears old key", result == ESP_OK, all_passed);
    if (!all_passed) return ESP_FAIL;
    ESP_LOGI(TAG, "All storage and image-init runtime checks passed; no network or display operations were run");
    return ESP_OK;
}
#endif
