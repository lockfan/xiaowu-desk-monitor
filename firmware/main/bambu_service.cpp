#include "bambu_service.hpp"

#include <algorithm>
#include <atomic>
#include "component_storage.hpp"
#include "time_service.hpp"
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <strings.h>
#include <unistd.h>

#include "bambu_component.hpp"
#include "bambu_json_fields.hpp"
#include "bambu_metrics_mailbox.hpp"
#include "bambu_subscription_policy.hpp"
#include "fault_injection.hpp"
#include "component_runtime.hpp"
#include "network_scheduler.hpp"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mbedtls/platform_util.h"
#include "mqtt_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

extern "C" {
extern const char bambu_ca_pem_start[] asm("_binary_bambu_ca_pem_start");
}

namespace {
constexpr bool consume_char(const char *&cursor, char expected) {
    if (!cursor || *cursor == '\0' || *cursor != expected) return false;
    ++cursor;
    return true;
}
constexpr bool consume_char_boundary_test() {
    const char input[] = {':', '\0'};
    const char *cursor = input + 1;
    if (consume_char(cursor, ':') || cursor != input + 1) return false;
    cursor = input;
    return consume_char(cursor, ':') && cursor == input + 1 &&
           !consume_char(cursor, 'x') && cursor == input + 1;
}
static_assert(consume_char_boundary_test(), "MQTT parser must not advance past NUL");

constexpr char TAG[] = "bambu-lan";
constexpr EventBits_t EVENT_CONFIG_CHANGED = 1U << 0;
constexpr EventBits_t EVENT_NETWORK_CHANGED = 1U << 1;
constexpr EventBits_t EVENT_MQTT_REPORT = 1U << 2;
constexpr EventBits_t EVENT_BLE_SECURITY_CHANGED = 1U << 3;
constexpr uint32_t METRICS_PUBLISH_INTERVAL_MS = 1000;
constexpr int64_t METRICS_PUBLISH_INTERVAL_US = 1000LL * 1000LL;
constexpr uint32_t METRICS_IDLE_INTERVAL_MS = 60U * 1000U;
constexpr int64_t METRICS_LOG_INTERVAL_US = 60LL * 1000LL * 1000LL;
constexpr int64_t BAMBU_POLL_INTERVAL_US = 60LL * 1000LL * 1000LL;
constexpr uint32_t DISCOVERY_WINDOW_MS = 8000;
constexpr uint32_t MQTT_RECONNECT_DELAY_MS = 5000;
constexpr uint32_t MQTT_POLL_MAX_MS = 15000;
constexpr uint32_t MQTT_QUIET_WINDOW_MS = 1500;
constexpr uint32_t MQTT_RETRY_MIN_MS = 30000;
constexpr uint32_t MQTT_RETRY_MAX_MS = 300000;
constexpr int64_t MQTT_TLS_RESUME_DELAY_US = 1000LL * 1000LL;
constexpr size_t MQTT_BUFFER_BYTES = 2048;
constexpr size_t SCAN_TAIL_BYTES = 112;
constexpr size_t SCAN_BUFFER_BYTES = MQTT_BUFFER_BYTES + SCAN_TAIL_BYTES + 1;
constexpr size_t MAX_TOPIC_BYTES = 72;
constexpr size_t MAX_SERIAL_BYTES = 32;
constexpr int64_t SECOND_US = 1000000;
constexpr int64_t DATA_FRESHNESS_US = 300LL * SECOND_US; // allow one full nine-printer serial poll sweep

struct BambuConfigScratch {
    BambuPrinterConfig *configs = nullptr;
    size_t capacity = 0;
    ~BambuConfigScratch() {
        if (configs) {
            std::memset(configs, 0, sizeof(BambuPrinterConfig) * capacity);
            heap_caps_free(configs);
        }
    }
};

using PendingMetrics = bambu_metrics::PendingMetrics;

struct BambuSession {
    size_t slot = 0;
    BambuPrinterConfig config{};
    bool has_config = false;
    bool serial_ready = false;
    bool persistent_subscription = false;
    char discovered_serial[MAX_SERIAL_BYTES]{};
    char report_topic[MAX_TOPIC_BYTES]{};
    char request_topic[MAX_TOPIC_BYTES]{};
    bambu_metrics::Mailbox pending_metrics{};
    int64_t last_metrics_publish_us = 0;
    int64_t last_metrics_log_us = 0;
    int64_t next_discovery_attempt_us = 0;
    int64_t poll_started_us = 0;
    std::atomic<int64_t> last_report_us{0};
    uint8_t consecutive_failures = 0;
    std::atomic<bool> report_seen{false};
    std::atomic<bool> connected{false};
    std::atomic<bool> disconnected{false};
    std::atomic<bool> intentional_stop{false};
    std::atomic<uint32_t> revision{1};
    std::atomic<uint32_t> mqtt_revision{1};
    esp_mqtt_client_handle_t mqtt_client = nullptr;
    network::TlsSessionLease tls_lease{};
    portMUX_TYPE pending_metrics_mux = portMUX_INITIALIZER_UNLOCKED;
};

EventGroupHandle_t service_events = nullptr;
TaskHandle_t service_task = nullptr;
std::atomic<bool> ble_security_pending{false};
component::DataBuffer<BambuPrinterStatus, BAMBU_MAX_PRINTERS> latest_data;
BambuSession sessions[BAMBU_MAX_PRINTERS]{};
static_assert(BAMBU_MAX_PRINTERS <= 32, "Bambu due-slot mask supports at most 32 printers");
// Only one printer connection is active at a time. The MQTT parser and TLS
// task are shared; each configured printer keeps an isolated latest-value slot.
// A single configured printer can stay subscribed. Multiple printers retain
// bounded round-robin polling so every configured slot continues to update.
BambuSession *active_session = nullptr;
size_t next_session_slot = 0;
char scan_buffer[SCAN_BUFFER_BYTES]{};
size_t scan_tail_length = 0;
bool active_report_message = false;
bool report_state_seen = false;
PendingMetrics report_metrics{};
portMUX_TYPE sessions_mux = portMUX_INITIALIZER_UNLOCKED;

void clear_shared_parser() {
    scan_tail_length = 0;
    active_report_message = false;
    report_metrics = PendingMetrics{};
    report_state_seen = false;
    scan_buffer[0] = '\0';
}

uint32_t bounded_retry_delay(int64_t last_publish_us, int64_t now_us) {
    if (last_publish_us == 0) return METRICS_PUBLISH_INTERVAL_MS;
    const int64_t elapsed = std::max<int64_t>(0, now_us - last_publish_us);
    if (elapsed >= METRICS_PUBLISH_INTERVAL_US) return 20;
    const int64_t remaining_us = METRICS_PUBLISH_INTERVAL_US - elapsed;
    return static_cast<uint32_t>((remaining_us + 999) / 1000);
}

uint32_t publish_metrics_job(void *, uint32_t) {
    const int64_t now = esp_timer_get_time();
    uint32_t next_delay = METRICS_IDLE_INTERVAL_MS;
    for (auto &session : sessions) {
        char printer_name[BAMBU_NAME_MAX_BYTES + 1]{};
        portENTER_CRITICAL(&sessions_mux);
        const bool configured = session.has_config;
        if (configured) std::strncpy(printer_name, session.config.name, sizeof(printer_name) - 1);
        portEXIT_CRITICAL(&sessions_mux);
        if (!configured) continue;
        bambu_metrics::Snapshot pending{};
        int64_t last_publish_us = 0;
        int64_t last_log_us = 0;
        bool has_pending = false;
        portENTER_CRITICAL(&session.pending_metrics_mux);
        has_pending = session.pending_metrics.has_pending();
        last_publish_us = session.last_metrics_publish_us;
        last_log_us = session.last_metrics_log_us;
        const bool publish_pending = session.pending_metrics.take_if_due(
            now, last_publish_us, METRICS_PUBLISH_INTERVAL_US, pending);
        portEXIT_CRITICAL(&session.pending_metrics_mux);
        if (has_pending && !publish_pending)
            next_delay = std::min(next_delay, bounded_retry_delay(last_publish_us, now));
        if (!publish_pending) continue;
        BambuPrinterStatus published_status{};
        const bool accepted = latest_data.edit(session.slot, pending.revision,
            [&](BambuPrinterStatus &printer_status, component::DataMeta &meta) {
                if (pending.metrics.has_current_layer) printer_status.current_layer = pending.metrics.current_layer;
                if (pending.metrics.has_total_layers) printer_status.total_layers = pending.metrics.total_layers;
                if (pending.metrics.has_remaining_minutes) printer_status.remaining_minutes = pending.metrics.remaining_minutes;
                if (pending.metrics.has_percent) printer_status.percent = pending.metrics.percent;
                if (pending.metrics.has_bed_temperature) {
                    printer_status.bed_temperature_deci_c = pending.metrics.bed_temperature_deci_c;
                    printer_status.bed_temperature_known = true;
                }
                printer_status.metrics_known = true;
                printer_status.metrics_updated_us = pending.observed_us;
                component::DataBuffer<BambuPrinterStatus, BAMBU_MAX_PRINTERS>::mark_observed(
                    meta, component::Source::Mqtt, pending.observed_us, DATA_FRESHNESS_US);
                published_status = printer_status;
                return true;
            });
        if (accepted) {
            portENTER_CRITICAL(&session.pending_metrics_mux);
            session.last_metrics_publish_us = now;
            portEXIT_CRITICAL(&session.pending_metrics_mux);
        } else {
            // Preserve data if the bounded view was temporarily unavailable;
            // a revision change means this snapshot belongs to an old config.
            portENTER_CRITICAL(&session.pending_metrics_mux);
            session.pending_metrics.restore_if_current(pending, session.revision.load());
            portEXIT_CRITICAL(&session.pending_metrics_mux);
        }
        if (published_status.metrics_known &&
            (last_log_us == 0 || now - last_log_us >= METRICS_LOG_INTERVAL_US)) {
            ESP_LOGI(TAG, "MQTT metrics snapshot: name=%s state=%s percent=%u current_layer=%u/%u remaining_minutes=%u bed=%s%u.%uC",
                printer_name,
                !published_status.state_known ? "unknown" : (published_status.running ? "running" : "idle"),
                static_cast<unsigned>(published_status.percent),
                static_cast<unsigned>(published_status.current_layer),
                static_cast<unsigned>(published_status.total_layers),
                static_cast<unsigned>(published_status.remaining_minutes),
                published_status.bed_temperature_known ? "" : "unknown/",
                static_cast<unsigned>(published_status.bed_temperature_deci_c / 10),
                static_cast<unsigned>(published_status.bed_temperature_deci_c % 10));
            portENTER_CRITICAL(&session.pending_metrics_mux);
            session.last_metrics_log_us = now;
            portEXIT_CRITICAL(&session.pending_metrics_mux);
        }
    }
    return next_delay;
}

bool wifi_ready() {
    wifi_ap_record_t ap{};
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

bool service_restart_requested() {
    return service_events && (xEventGroupGetBits(service_events) &
                              (EVENT_CONFIG_CHANGED | EVENT_NETWORK_CHANGED)) != 0;
}

const char *find_header(const char *message, const char *wanted) {
    if (!message || !wanted) return nullptr;
    const size_t wanted_length = std::strlen(wanted);
    const char *line = message;
    while (*line) {
        const char *end = std::strstr(line, "\r\n");
        if (!end) end = line + std::strlen(line);
        if (static_cast<size_t>(end - line) >= wanted_length && strncasecmp(line, wanted, wanted_length) == 0) {
            const char *value = line + wanted_length;
            while (value < end && (*value == ' ' || *value == '\t')) ++value;
            return value;
        }
        if (*end == '\0') break;
        line = end + 2;
    }
    return nullptr;
}

bool valid_serial_characters(const char *serial, size_t length) {
    if (length < 8 || length >= MAX_SERIAL_BYTES) return false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(serial[i]);
        if (!std::isalnum(c) && c != '-') return false;
    }
    return true;
}

bool parse_serial_from_ssdp(const char *message, char *serial, size_t serial_size) {
    const char *value = find_header(message, "USN:");
    if (!value || serial_size == 0) return false;
    const char *end = std::strstr(value, "\r\n");
    if (!end) end = value + std::strlen(value);
    if (static_cast<size_t>(end - value) >= 5 && strncasecmp(value, "uuid:", 5) == 0) value += 5;
    const char *separator = std::strstr(value, "::");
    if (separator && separator < end) end = separator;
    while (value < end && (*value == ' ' || *value == '\t')) ++value;
    while (end > value && (end[-1] == ' ' || end[-1] == '\t')) --end;
    const size_t length = static_cast<size_t>(end - value);
    if (length >= serial_size || !valid_serial_characters(value, length)) return false;
    std::memcpy(serial, value, length);
    serial[length] = '\0';
    return true;
}

bool discover_printer_serial(const char *printer_ip, char *serial, size_t serial_size) {
    const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return false;
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(2021);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0) {
        close(fd);
        ESP_LOGW(TAG, "SSDP listener bind failed (%d)", errno);
        return false;
    }
    ip_mreq membership{};
    membership.imr_multiaddr.s_addr = inet_addr("239.255.255.250");
    membership.imr_interface.s_addr = htonl(INADDR_ANY);
    (void)setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership));

    constexpr char search[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:2021\r\n"
        "MAN: \"ssdp:discover\"\r\nMX: 2\r\n"
        "ST: urn:bambulab-com:device:*\r\n\r\n";
    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(2021);
    destination.sin_addr.s_addr = inet_addr("239.255.255.250");
    (void)sendto(fd, search, sizeof(search) - 1, 0,
                 reinterpret_cast<sockaddr *>(&destination), sizeof(destination));
    if (inet_pton(AF_INET, printer_ip, &destination.sin_addr) == 1) {
        (void)sendto(fd, search, sizeof(search) - 1, 0,
                     reinterpret_cast<sockaddr *>(&destination), sizeof(destination));
    }

    in_addr expected{};
    const bool expected_valid = inet_pton(AF_INET, printer_ip, &expected) == 1;
    char packet[1024];
    const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(DISCOVERY_WINDOW_MS) * 1000;
    bool found = false;
    while (esp_timer_get_time() < deadline && !service_restart_requested()) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(fd, &read_set);
        timeval timeout{0, 250000};
        const int ready = select(fd + 1, &read_set, nullptr, nullptr, &timeout);
        if (ready <= 0 || !FD_ISSET(fd, &read_set)) continue;
        sockaddr_in source{};
        socklen_t source_length = sizeof(source);
        const ssize_t length = recvfrom(fd, packet, sizeof(packet) - 1, 0,
                                        reinterpret_cast<sockaddr *>(&source), &source_length);
        if (length <= 0 || static_cast<size_t>(length) >= sizeof(packet) - 1 ||
            !expected_valid || source.sin_addr.s_addr != expected.s_addr) continue;
        packet[length] = '\0';
        if (!parse_serial_from_ssdp(packet, serial, serial_size)) continue;
        found = true;
        break;
    }
    (void)setsockopt(fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &membership, sizeof(membership));
    close(fd);
    return found;
}



bool is_active_job_state(const char *state, bool &running) {
    if (!state || !*state) return false;
    if (strcasecmp(state, "PREPARE") == 0 || strcasecmp(state, "RUNNING") == 0 ||
        strcasecmp(state, "PAUSE") == 0 || strcasecmp(state, "SLICING") == 0) {
        running = true;
        return true;
    }
    static constexpr const char *TERMINAL[] = {
        "IDLE", "FINISH", "FINISHED", "FAILED", "STOP", "STOPPED",
        "CANCELED", "CANCELLED", "COMPLETE", "COMPLETED"
    };
    for (const auto *value : TERMINAL) {
        if (strcasecmp(state, value) == 0) { running = false; return true; }
    }
    return false; // Preserve the last known state for an unknown vendor value.
}

void process_report_fragment(BambuSession &session, const char *data, size_t length) {
    if (!data || length == 0) return;
    const size_t take = std::min(length, MQTT_BUFFER_BYTES);
    std::memcpy(scan_buffer + scan_tail_length, data, take);
    const size_t combined = scan_tail_length + take;
    scan_buffer[combined] = '\0';
    const std::string_view report(scan_buffer, combined);

    char state_value[24]{};
    bool state_running = false;
    const bool parsed_state = bambu_json::parse_string_field(report, "gcode_state", state_value);
    const bool have_state = parsed_state && is_active_job_state(state_value, state_running);
    report_state_seen = report_state_seen || have_state;
    uint16_t current_layer = 0, total_layers = 0, remaining_minutes = 0, percent = 0;
    uint16_t bed_temperature_deci_c = 0;
    const bool have_current = bambu_json::parse_uint_field(report, "layer_num", 9999, current_layer);
    const bool have_total = bambu_json::parse_uint_field(report, "total_layer_num", 9999, total_layers);
    const bool have_remaining = bambu_json::parse_uint_field(report, "mc_remaining_time", 10080, remaining_minutes);
    const bool have_percent = bambu_json::parse_uint_field(report, "mc_percent", 100, percent);
    const bool have_bed_temperature =
        bambu_json::parse_temperature_tenths_field(report, "bed_temper", bed_temperature_deci_c);
    // Assemble only the dashboard fields, never the raw message. Metrics are
    // merged at the report boundary so the first snapshot is not half a report.
    if (have_current) { report_metrics.current_layer = current_layer; report_metrics.has_current_layer = true; }
    if (have_total) { report_metrics.total_layers = total_layers; report_metrics.has_total_layers = true; }
    if (have_remaining) { report_metrics.remaining_minutes = remaining_minutes; report_metrics.has_remaining_minutes = true; }
    if (have_percent) { report_metrics.percent = static_cast<uint8_t>(percent); report_metrics.has_percent = true; }
    if (have_bed_temperature) {
        report_metrics.bed_temperature_deci_c = bed_temperature_deci_c;
        report_metrics.has_bed_temperature = true;
    }
    report_metrics.any = report_metrics.any || have_current || have_total || have_remaining || have_percent ||
                         have_bed_temperature;
    bool state_changed = false;
    const int64_t received_us = esp_timer_get_time();
    if (parsed_state) latest_data.edit(session.slot, session.mqtt_revision.load(), [&](BambuPrinterStatus &printer_status, component::DataMeta &meta) {
        if (have_state && state_running && (!printer_status.state_known || !printer_status.running)) {
            portENTER_CRITICAL(&session.pending_metrics_mux);
            session.pending_metrics.reset(session.mqtt_revision.load());
            portEXIT_CRITICAL(&session.pending_metrics_mux);
            printer_status.metrics_known = false;
            printer_status.percent = 0;
            printer_status.current_layer = printer_status.total_layers = printer_status.remaining_minutes = 0;
            printer_status.bed_temperature_deci_c = 0;
            printer_status.bed_temperature_known = false;
        }
        if (parsed_state && !have_state) {
            printer_status.state_known = false;
            meta.stale = true;
            std::strcpy(meta.error, "unknown-printer-state");
        }
    if (have_state) {
        printer_status.state_updated_us = received_us;
        component::DataBuffer<BambuPrinterStatus, BAMBU_MAX_PRINTERS>::mark_observed(
            meta, component::Source::Mqtt, received_us, DATA_FRESHNESS_US);
    }
    if (have_state && (!printer_status.state_known || printer_status.running != state_running)) {
        if (printer_status.state_known && printer_status.running && !state_running) {
            printer_status.last_terminal_event_known = true;
            printer_status.last_terminal_event_us = received_us;
        }
        printer_status.state_known = true;
        printer_status.running = state_running;
        state_changed = true;
    }
    });
    if (state_changed) {
        ESP_LOGI(TAG, "Print state changed: %s", state_running ? "running" : "idle");
        component_runtime_notify(COMPONENT_EVENT_BAMBU_DATA_AVAILABLE);
    }

    const size_t keep = std::min(combined, SCAN_TAIL_BYTES);
    if (keep) std::memmove(scan_buffer, scan_buffer + combined - keep, keep);
    scan_tail_length = keep;
    scan_buffer[scan_tail_length] = '\0';
}

void commit_report_metrics(BambuSession &session) {
    if (!report_metrics.any) return;
    latest_data.edit(session.slot, session.mqtt_revision.load(), [&](BambuPrinterStatus &, component::DataMeta &) {
        portENTER_CRITICAL(&session.pending_metrics_mux);
        session.pending_metrics.merge(report_metrics, session.mqtt_revision.load(), esp_timer_get_time());
        portEXIT_CRITICAL(&session.pending_metrics_mux);
        return false; // pending adapter fields do not change the public snapshot yet
    });
}

bool topic_is_report(const BambuSession &session, const char *topic, int topic_length) {
    if (!topic || topic_length <= 0) return false;
    const size_t expected_length = std::strlen(session.report_topic);
    return expected_length == static_cast<size_t>(topic_length) &&
           std::memcmp(topic, session.report_topic, expected_length) == 0;
}

void mqtt_event_handler(void *handler_arg, esp_event_base_t, int32_t event_id, void *event_data) {
    auto *session = static_cast<BambuSession *>(handler_arg);
    auto *event = static_cast<esp_mqtt_event_handle_t>(event_data);
    if (!session || !event) return;
    if (event_id == MQTT_EVENT_CONNECTED) {
        clear_shared_parser();
        latest_data.edit(session->slot, session->mqtt_revision.load(), [&](BambuPrinterStatus &status, component::DataMeta &) {
            status.connected = true;
        });
        session->connected.store(true, std::memory_order_release);
        const int subscribed = esp_mqtt_client_subscribe(event->client, session->report_topic, 0);
        if (subscribed < 0) {
            ESP_LOGW(TAG, "%s MQTT report subscription failed", session->config.name);
            return;
        }
        // Request one initial snapshot. Later changes arrive on the subscribed
        // report topic; raw MQTT messages are never queued.
        constexpr char request[] =
            "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\",\"version\":1,\"push_target\":1}}";
        const int published = esp_mqtt_client_publish(event->client, session->request_topic, request,
                                                       sizeof(request) - 1, 0, 0);
        if (published < 0) ESP_LOGW(TAG, "%s initial status request failed", session->config.name);
        ESP_LOGI(TAG, "%s authenticated MQTT %s established", session->config.name,
                 session->persistent_subscription ? "subscription" : "poll session");
        // The MQTT task continues using TLS after the handshake. The owner
        // retains this lease until stop/destroy; waiting HTTP TLS work asks
        // the service task to pause and later resume the subscription.
    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        session->disconnected.store(true);
        latest_data.edit(session->slot, session->mqtt_revision.load(), [](BambuPrinterStatus &status, component::DataMeta &meta) {
            status.connected = false;
            if (meta.valid) {
                // Keep the last successful dashboard values across reconnects.
                meta.stale = false;
                meta.error[0] = '\0';
            }
        });
        session->connected.store(false, std::memory_order_release);
        if (!session->intentional_stop.load()) {
            latest_data.fail(session->slot, session->mqtt_revision.load(), "mqtt-disconnected");
            ESP_LOGW(TAG, "%s MQTT session disconnected unexpectedly; shared manager will back off", session->config.name);
        }
    } else if (event_id == MQTT_EVENT_ERROR) {
        const auto *error = event->error_handle;
        if (error) {
            ESP_LOGW(TAG, "%s MQTT error: type=%u tls_esp=%s(%d) tls_stack=0x%x cert_flags=0x%x connack=%d sock_errno=%d",
                session->config.name,
                static_cast<unsigned>(error->error_type),
                esp_err_to_name(error->esp_tls_last_esp_err),
                static_cast<int>(error->esp_tls_last_esp_err),
                error->esp_tls_stack_err,
                error->esp_tls_cert_verify_flags,
                static_cast<int>(error->connect_return_code),
                error->esp_transport_sock_errno);
        } else {
            ESP_LOGW(TAG, "%s MQTT error event without transport detail", session->config.name);
        }
    } else if (event_id == MQTT_EVENT_DATA) {
        if (event->current_data_offset == 0) {
            scan_tail_length = 0;
            report_metrics = PendingMetrics{};
            report_state_seen = false;
            active_report_message = topic_is_report(*session, event->topic, event->topic_len);
        }
        const bool valid_lengths = event->current_data_offset >= 0 && event->data_len >= 0 &&
                                   event->total_data_len >= 0 &&
                                   static_cast<int64_t>(event->current_data_offset) + event->data_len <=
                                       event->total_data_len;
        if (!valid_lengths) {
            active_report_message = false;
            scan_tail_length = 0;
            return;
        }
        if (active_report_message && event->data) {
            for (size_t offset = 0; offset < static_cast<size_t>(event->data_len); offset += MQTT_BUFFER_BYTES) {
                process_report_fragment(*session, event->data + offset,
                    std::min(MQTT_BUFFER_BYTES, static_cast<size_t>(event->data_len) - offset));
            }
        }
        if (static_cast<int64_t>(event->current_data_offset) + event->data_len >= event->total_data_len) {
            if (active_report_message) {
                const bool useful_report = report_metrics.any || report_state_seen;
                commit_report_metrics(*session);
                if (useful_report) {
                    const bool first_report = !session->report_seen.exchange(true);
                    component_runtime_notify(COMPONENT_EVENT_BAMBU_DATA_AVAILABLE);
                    if (first_report) {
                        session->last_report_us.store(esp_timer_get_time());
                        if (service_events) xEventGroupSetBits(service_events, EVENT_MQTT_REPORT);
                    }
                }
            }
            active_report_message = false;
            scan_tail_length = 0;
            report_state_seen = false;
        }
    }
}

void destroy_mqtt_client(BambuSession &session, bool planned = false) {
    if (session.mqtt_client) {
        session.intentional_stop.store(planned);
        const esp_err_t stop_result=esp_mqtt_client_stop(session.mqtt_client);
        const esp_err_t destroy_result=esp_mqtt_client_destroy(session.mqtt_client);
        if (stop_result != ESP_OK) {
            ESP_LOGW(TAG, "%s MQTT stop returned %s(%d); destroy=%s(%d)", session.config.name,
                esp_err_to_name(stop_result), static_cast<int>(stop_result),
                esp_err_to_name(destroy_result), static_cast<int>(destroy_result));
        }
        if (destroy_result != ESP_OK) {
            ESP_LOGE(TAG, "%s MQTT destroy failed; TLS lease remains held: %s(%d)",
                session.config.name, esp_err_to_name(destroy_result), static_cast<int>(destroy_result));
            return;
        }
        session.mqtt_client = nullptr;
        session.intentional_stop.store(false);
    }
    latest_data.edit(session.slot, session.revision.load(), [](BambuPrinterStatus &status, component::DataMeta &meta) {
        status.connected = false;
        if (meta.valid) {
            meta.stale = false;
            meta.error[0] = '\0';
        }
    });
    session.disconnected.store(false);
    session.connected.store(false, std::memory_order_release);
    if (active_session == &session) active_session = nullptr;
    clear_shared_parser();
    const bool released_tls_lease = session.tls_lease.held();
    session.tls_lease.release();
    if (released_tls_lease)
        ESP_LOGI(TAG, "%s MQTT TLS lease released after client destruction", session.config.name);
    if (!planned) latest_data.fail(session.slot, session.revision.load(), "mqtt-disconnected");
}

esp_err_t start_mqtt_client(BambuSession &session, const char *serial) {
    if (active_session || session.mqtt_client) return ESP_ERR_INVALID_STATE;
    const esp_err_t tls_lease_result = session.tls_lease.try_acquire();
    if (tls_lease_result != ESP_OK) return tls_lease_result;
    clear_shared_parser();
    if (std::snprintf(session.report_topic, sizeof(session.report_topic), "device/%s/report", serial) >=
            static_cast<int>(sizeof(session.report_topic)) ||
        std::snprintf(session.request_topic, sizeof(session.request_topic), "device/%s/request", serial) >=
            static_cast<int>(sizeof(session.request_topic))) {
        session.tls_lease.release();
        return ESP_ERR_INVALID_SIZE;
    }
    std::strncpy(session.discovered_serial, serial, sizeof(session.discovered_serial) - 1);

    esp_mqtt_client_config_t mqtt{};
    mqtt.broker.address.hostname = session.config.printer_ip;
    mqtt.broker.address.port = 8883;
    mqtt.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
    mqtt.broker.verification.certificate = bambu_ca_pem_start;
    mqtt.broker.verification.common_name = session.discovered_serial;
    mqtt.broker.verification.skip_cert_common_name_check = false;
    mqtt.credentials.username = "bblp";
    mqtt.credentials.authentication.password = session.config.access_code;
    mqtt.session.keepalive = 30;
    mqtt.network.timeout_ms = 8000;
    mqtt.network.reconnect_timeout_ms = MQTT_RECONNECT_DELAY_MS;
    mqtt.network.disable_auto_reconnect = true;
    mqtt.task.priority = 4;
    mqtt.task.stack_size = 6144;
    mqtt.buffer.size = MQTT_BUFFER_BYTES;
    mqtt.buffer.out_size = 512;
    mqtt.outbox.limit = 4096;

    session.mqtt_client = esp_mqtt_client_init(&mqtt);
    if (!session.mqtt_client) {
        ESP_LOGE(TAG, "%s MQTT client allocation failed", session.config.name);
        session.tls_lease.release();
        return ESP_ERR_NO_MEM;
    }
    active_session = &session;
    session.disconnected.store(false);
    session.connected.store(false, std::memory_order_release);
    session.intentional_stop.store(false);
    session.poll_started_us = esp_timer_get_time();
    session.last_report_us.store(0);
    session.report_seen.store(false);
    session.mqtt_revision.store(session.revision.load());
    esp_err_t result = esp_mqtt_client_register_event(session.mqtt_client, MQTT_EVENT_ANY,
                                                       mqtt_event_handler, &session);
    if (result == ESP_OK) result = esp_mqtt_client_start(session.mqtt_client);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s MQTT client start failed: %s", session.config.name, esp_err_to_name(result));
        destroy_mqtt_client(session, false);
        return result;
    }
    ESP_LOGI(TAG, "%s MQTT TLS %s client started; single-client scheduler", session.config.name,
             session.persistent_subscription ? "persistent" : "poll");
    return ESP_OK;
}

void reset_printer_snapshot(BambuSession &session, bool configured) {
    const uint32_t revision = component::next_revision(session.revision.load());
    session.revision.store(revision);
    session.mqtt_revision.store(revision);
    latest_data.reset(session.slot, revision);
    latest_data.edit(session.slot, revision, [&](BambuPrinterStatus &status, component::DataMeta &) {
        portENTER_CRITICAL(&session.pending_metrics_mux);
        session.pending_metrics.reset(revision);
        session.last_metrics_publish_us = 0;
        session.last_metrics_log_us = 0;
        portEXIT_CRITICAL(&session.pending_metrics_mux);
        if (active_session == &session) clear_shared_parser();
        status.configured = configured;
    });
}

bool same_transport(const BambuPrinterConfig &left, const BambuPrinterConfig &right) {
    return std::strcmp(left.id, right.id) == 0 &&
           std::strcmp(left.printer_ip, right.printer_ip) == 0 &&
           std::strcmp(left.access_code, right.access_code) == 0;
}

BambuSession *find_session_by_id(const char *id) {
    if (!id || !*id) return nullptr;
    BambuSession *found = nullptr;
    portENTER_CRITICAL(&sessions_mux);
    for (auto &session : sessions)
        if (session.has_config && std::strcmp(session.config.id, id) == 0) { found = &session; break; }
    portEXIT_CRITICAL(&sessions_mux);
    return found;
}

void bambu_service_task(void *) {
    for (size_t index = 0; index < BAMBU_MAX_PRINTERS; ++index) sessions[index].slot = index;
    bool config_loaded = false;
    BambuPrinterConfig *next_configs = nullptr;
    for (;;) {
        const EventBits_t changed = xEventGroupWaitBits(service_events,
            EVENT_CONFIG_CHANGED | EVENT_NETWORK_CHANGED | EVENT_MQTT_REPORT | EVENT_BLE_SECURITY_CHANGED,
            pdTRUE, pdFALSE, pdMS_TO_TICKS(250));
        const bool config_change = (changed & EVENT_CONFIG_CHANGED) != 0;
        const bool network_change = (changed & EVENT_NETWORK_CHANGED) != 0;
        if (config_change || !config_loaded) {
            size_t next_count = 0;
            esp_err_t result = bambu_component_copy_configs(nullptr, 0, next_count);
            if (result == ESP_OK && next_count && !next_configs) {
                next_configs = static_cast<BambuPrinterConfig *>(heap_caps_calloc(
                    BAMBU_MAX_PRINTERS, sizeof(BambuPrinterConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                if (!next_configs || !esp_ptr_external_ram(next_configs)) {
                    if (next_configs) heap_caps_free(next_configs);
                    next_configs = nullptr;
                    result = ESP_ERR_NO_MEM;
                }
            }
            if (result == ESP_OK && next_count)
                result = bambu_component_copy_configs(next_configs, BAMBU_MAX_PRINTERS, next_count);
            if (result != ESP_OK) {
                ESP_LOGW(TAG, "Cannot read saved printer configurations: %s", esp_err_to_name(result));
                if (next_configs) mbedtls_platform_zeroize(next_configs, sizeof(BambuPrinterConfig) * BAMBU_MAX_PRINTERS);
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            for (auto &session : sessions) {
                const BambuPrinterConfig *replacement = nullptr;
                for (size_t index = 0; index < next_count; ++index)
                    if (session.has_config && std::strcmp(session.config.id, next_configs[index].id) == 0)
                        replacement = &next_configs[index];
                if (replacement && same_transport(session.config, *replacement)) {
                    continue;
                }
                if (session.has_config) {
                    if (session.mqtt_client) destroy_mqtt_client(session, false);
                    portENTER_CRITICAL(&sessions_mux);
                    std::memset(&session.config, 0, sizeof(session.config));
                    session.has_config = false;
                    portEXIT_CRITICAL(&sessions_mux);
                    session.serial_ready = false;
                    session.persistent_subscription = false;
                    session.next_discovery_attempt_us = 0;
                    session.consecutive_failures = 0;
                    session.report_seen.store(false);
                    std::memset(session.discovered_serial, 0, sizeof(session.discovered_serial));
                    reset_printer_snapshot(session, false);
                }
            }
            for (size_t index = 0; index < next_count; ++index) {
                if (find_session_by_id(next_configs[index].id)) continue;
                BambuSession *free_session = nullptr;
                for (auto &session : sessions) if (!session.has_config) { free_session = &session; break; }
                if (!free_session) {
                    ESP_LOGE(TAG, "Configured printer count exceeded bounded session capacity");
                    break;
                }
                portENTER_CRITICAL(&sessions_mux);
                free_session->config = next_configs[index];
                free_session->has_config = true;
                portEXIT_CRITICAL(&sessions_mux);
                free_session->serial_ready = false;
                free_session->persistent_subscription =
                    bambu_subscription_policy::persistent_for_config_count(next_count);
                free_session->next_discovery_attempt_us = esp_timer_get_time();
                free_session->consecutive_failures = 0;
                free_session->report_seen.store(false);
                reset_printer_snapshot(*free_session, true);
                ESP_LOGI(TAG, "Configured printer instance: name=%s ip=%s slot=%u",
                    free_session->config.name, free_session->config.printer_ip,
                    static_cast<unsigned>(free_session->slot));
            }
            const bool persistent_subscription =
                bambu_subscription_policy::persistent_for_config_count(next_count);
            const int64_t mode_change_at = esp_timer_get_time();
            for (auto &session : sessions) {
                if (!session.has_config || session.persistent_subscription == persistent_subscription) continue;
                if (session.mqtt_client) destroy_mqtt_client(session, true);
                session.persistent_subscription = persistent_subscription;
                session.report_seen.store(false);
                session.last_report_us.store(0);
                session.consecutive_failures = 0;
                session.next_discovery_attempt_us = mode_change_at;
            }
            if (next_configs) {
                mbedtls_platform_zeroize(next_configs, sizeof(BambuPrinterConfig) * BAMBU_MAX_PRINTERS);
                if (!next_count) {
                    heap_caps_free(next_configs);
                    next_configs = nullptr;
                }
            }
            config_loaded = true;
        }

        if (network_change) {
            if (active_session && active_session->mqtt_client) destroy_mqtt_client(*active_session, false);
            const int64_t retry_at = esp_timer_get_time();
            for (auto &session : sessions) if (session.has_config) session.next_discovery_attempt_us = retry_at;
        }
        if ((changed & EVENT_MQTT_REPORT) && active_session && active_session->persistent_subscription) {
            active_session->consecutive_failures = 0;
            ESP_LOGI(TAG, "%s persistent MQTT subscription receiving dashboard reports", active_session->config.name);
        }
        if (ble_security_pending.load(std::memory_order_acquire) && active_session && active_session->mqtt_client) {
            BambuSession &session = *active_session;
            ESP_LOGI(TAG, "Pausing Bambu MQTT session for BLE Security 2 handshake");
            destroy_mqtt_client(session, true);
            session.next_discovery_attempt_us = esp_timer_get_time() + 250000;
        }
        const int64_t now = esp_timer_get_time();
        if (active_session && active_session->mqtt_client) {
            BambuSession &session = *active_session;
            const uint32_t tls_waiters = network::waiting_tls_session_count();
            if (bambu_subscription_policy::preempt_mqtt_for_tls_waiter(
                    session.tls_lease.held(), tls_waiters)) {
                ESP_LOGI(TAG, "%s pausing MQTT TLS for %lu waiting TLS request(s)",
                    session.config.name, static_cast<unsigned long>(tls_waiters));
                destroy_mqtt_client(session, true);
                session.consecutive_failures = 0;
                session.next_discovery_attempt_us = esp_timer_get_time() + MQTT_TLS_RESUME_DELAY_US;
                continue;
            }
            if (session.disconnected.load()) {
                destroy_mqtt_client(session, false);
                const uint8_t failures = std::min<uint8_t>(session.consecutive_failures, 4);
                const uint32_t delay_ms = std::min<uint32_t>(MQTT_RETRY_MIN_MS << failures, MQTT_RETRY_MAX_MS);
                session.consecutive_failures = static_cast<uint8_t>(std::min<unsigned>(session.consecutive_failures + 1, 8));
                session.next_discovery_attempt_us = esp_timer_get_time() + static_cast<int64_t>(delay_ms) * 1000;
                ESP_LOGW(TAG, "%s poll failed; retry in %us", session.config.name, static_cast<unsigned>(delay_ms / 1000));
                continue;
            }
            const int64_t current = esp_timer_get_time();
            if (bambu_subscription_policy::stop_after_quiet_window(
                    session.persistent_subscription, session.report_seen.load(),
                    current - session.last_report_us.load(), static_cast<int64_t>(MQTT_QUIET_WINDOW_MS) * 1000)) {
                destroy_mqtt_client(session, true);
                session.consecutive_failures = 0;
                session.next_discovery_attempt_us = current + BAMBU_POLL_INTERVAL_US;
                ESP_LOGI(TAG, "%s poll complete; next poll in 60s", session.config.name);
                continue;
            }
            if (bambu_subscription_policy::connection_timed_out(
                    session.persistent_subscription, session.report_seen.load(),
                    current - session.poll_started_us, static_cast<int64_t>(MQTT_POLL_MAX_MS) * 1000)) {
                ESP_LOGW(TAG, "%s MQTT session timed out before a usable report", session.config.name);
                destroy_mqtt_client(session, false);
                const uint8_t failures = std::min<uint8_t>(session.consecutive_failures, 4);
                const uint32_t delay_ms = std::min<uint32_t>(MQTT_RETRY_MIN_MS << failures, MQTT_RETRY_MAX_MS);
                session.consecutive_failures = static_cast<uint8_t>(std::min<unsigned>(session.consecutive_failures + 1, 8));
                session.next_discovery_attempt_us = current + static_cast<int64_t>(delay_ms) * 1000;
                continue;
            }
            continue;
        }

        if (!wifi_ready() || !time_service_is_synchronized() ||
            ble_security_pending.load(std::memory_order_acquire) ||
            network::waiting_tls_session_count() != 0) continue;

        uint32_t eligible_sessions = 0;
        for (size_t index = 0; index < BAMBU_MAX_PRINTERS; ++index) {
            const auto &candidate = sessions[index];
            if (candidate.has_config && !candidate.mqtt_client &&
                now >= candidate.next_discovery_attempt_us) {
                eligible_sessions |= UINT32_C(1) << index;
            }
        }
        const size_t due_index = bambu_subscription_policy::next_due_slot(
            eligible_sessions, BAMBU_MAX_PRINTERS, next_session_slot);
        BambuSession *due = due_index < BAMBU_MAX_PRINTERS ? &sessions[due_index] : nullptr;
        if (due) next_session_slot = (due_index + 1) % BAMBU_MAX_PRINTERS;
        if (due) {
            auto &session = *due;
            if (!session.serial_ready) {
            char serial[MAX_SERIAL_BYTES]{};
            if (!discover_printer_serial(session.config.printer_ip, serial, sizeof(serial))) {
                    const uint8_t failures = std::min<uint8_t>(session.consecutive_failures, 4);
                    const uint32_t delay_ms = std::min<uint32_t>(MQTT_RETRY_MIN_MS << failures, MQTT_RETRY_MAX_MS);
                    session.consecutive_failures = static_cast<uint8_t>(std::min<unsigned>(session.consecutive_failures + 1, 8));
                    session.next_discovery_attempt_us = esp_timer_get_time() + static_cast<int64_t>(delay_ms) * 1000;
                    ESP_LOGW(TAG, "%s SSDP serial not seen on configured IP; retry in %us",
                        session.config.name, static_cast<unsigned>(delay_ms / 1000));
                    continue;
                }
                session.serial_ready = true;
                std::strncpy(session.discovered_serial, serial, sizeof(session.discovered_serial) - 1);
                ESP_LOGI(TAG, "%s serial discovered; starting authenticated MQTT %s", session.config.name,
                         session.persistent_subscription ? "subscription" : "poll");
            }
            const esp_err_t start_result = start_mqtt_client(session, session.discovered_serial);
            if (start_result == ESP_ERR_TIMEOUT) {
                session.next_discovery_attempt_us = esp_timer_get_time() + 250000;
                continue;
            }
            if (start_result != ESP_OK) {
                const uint8_t failures = std::min<uint8_t>(session.consecutive_failures, 4);
                const uint32_t delay_ms = std::min<uint32_t>(MQTT_RETRY_MIN_MS << failures, MQTT_RETRY_MAX_MS);
                session.consecutive_failures = static_cast<uint8_t>(std::min<unsigned>(session.consecutive_failures + 1, 8));
                session.next_discovery_attempt_us = esp_timer_get_time() + static_cast<int64_t>(delay_ms) * 1000;
            }
        }
    }
}
}  // namespace

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
esp_err_t bambu_service_fault_test_mqtt_fragment_callback() {
    constexpr char payload[] =
        "{\"print\":{\"gcode_state\":\"IDLE\",\"layer_num\":12,\"total_layer_num\":34,"
        "\"mc_remaining_time\":56,\"mc_percent\":78,\"bed_temper\":23.4}}";
    char topic[] = "device/selftest/report";
    BambuSession session{};
    std::strncpy(session.report_topic, topic, sizeof(session.report_topic) - 1);
    clear_shared_parser();

    const char *split_marker = std::strstr(payload, "\"layer_num\":12");
    if (!split_marker) return ESP_FAIL;
    const size_t split = static_cast<size_t>(split_marker - payload) + std::strlen("\"layer_num\":12");
    const size_t total = sizeof(payload) - 1;
    esp_mqtt_event_t event{};
    event.data = const_cast<char *>(payload);
    event.data_len = static_cast<int>(split);
    event.total_data_len = static_cast<int>(total);
    event.current_data_offset = 0;
    event.topic = topic;
    event.topic_len = static_cast<int>(std::strlen(topic));
    mqtt_event_handler(&session, nullptr, MQTT_EVENT_DATA, &event);

    event.data = const_cast<char *>(payload + split);
    event.data_len = static_cast<int>(total - split);
    event.current_data_offset = static_cast<int>(split);
    event.topic = nullptr;
    event.topic_len = 0;
    mqtt_event_handler(&session, nullptr, MQTT_EVENT_DATA, &event);

    const bool fragmented_report_passed = report_metrics.has_current_layer && report_metrics.current_layer == 12 &&
        report_metrics.has_total_layers && report_metrics.total_layers == 34 &&
        report_metrics.has_remaining_minutes && report_metrics.remaining_minutes == 56 &&
        report_metrics.has_percent && report_metrics.percent == 78 &&
        report_metrics.has_bed_temperature && report_metrics.bed_temperature_deci_c == 234 &&
        session.report_seen.load();
    clear_shared_parser();
    return fragmented_report_passed ? ESP_OK : ESP_FAIL;
}
#endif

esp_err_t bambu_service_init() {
    if (service_task) return ESP_ERR_INVALID_STATE;
    esp_err_t result = latest_data.init();
    if (result != ESP_OK) return result;
    for (size_t index = 0; index < BAMBU_MAX_PRINTERS; ++index) sessions[index].slot = index;
    service_events = xEventGroupCreate();
    if (!service_events) return ESP_ERR_NO_MEM;
    result = component_runtime_register(publish_metrics_job, nullptr, METRICS_IDLE_INTERVAL_MS,
        COMPONENT_EVENT_BAMBU_DATA_AVAILABLE);
    if (result != ESP_OK) {
        vEventGroupDelete(service_events);
        service_events = nullptr;
        return result;
    }
    if (xTaskCreate(bambu_service_task, "bambu-lan-state", 6144, nullptr, 4, &service_task) != pdPASS) {
        vEventGroupDelete(service_events);
        service_events = nullptr;
        service_task = nullptr;
        return ESP_ERR_NO_MEM;
    }
    xEventGroupSetBits(service_events, EVENT_CONFIG_CHANGED | EVENT_NETWORK_CHANGED);
    ESP_LOGI(TAG, "Shared Bambu manager started: printers<=%u, one MQTT/TLS client, single-printer persistent subscription, multi-printer round-robin poll, raw-message queue=0",
             static_cast<unsigned>(BAMBU_MAX_PRINTERS));
    return ESP_OK;
}

void bambu_service_notify_config_changed() {
    if (service_events) xEventGroupSetBits(service_events, EVENT_CONFIG_CHANGED);
}

void bambu_service_notify_network_changed() {
    if (service_events) xEventGroupSetBits(service_events, EVENT_NETWORK_CHANGED);
}

void bambu_service_set_ble_security_pending(bool pending) {
    ble_security_pending.store(pending, std::memory_order_release);
    if (service_events) xEventGroupSetBits(service_events, EVENT_BLE_SECURITY_CHANGED);
}

esp_err_t bambu_service_copy_views(BambuPrinterView *views, size_t capacity, size_t &count) {
    count = 0;
    if (!service_events) return ESP_ERR_INVALID_STATE;
    if ((!views && capacity != 0) || capacity > BAMBU_MAX_PRINTERS) return ESP_ERR_INVALID_ARG;

    size_t config_count = 0;
    const esp_err_t count_result = bambu_component_copy_configs(nullptr, 0, config_count);
    if (count_result != ESP_OK) return count_result;
    if (!views) {
        count = config_count;
        return ESP_OK;
    }
    if (config_count > capacity) return ESP_ERR_INVALID_SIZE;
    if (config_count == 0) return ESP_OK;

    BambuConfigScratch scratch{};
    scratch.capacity = config_count;
    scratch.configs = static_cast<BambuPrinterConfig *>(heap_caps_malloc(
        sizeof(BambuPrinterConfig) * config_count, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!scratch.configs) return ESP_ERR_NO_MEM;

    size_t copied_configs = 0;
    const esp_err_t config_result = bambu_component_copy_configs(
        scratch.configs, config_count, copied_configs);
    if (config_result != ESP_OK) return config_result;
    if (copied_configs != config_count) return ESP_ERR_INVALID_SIZE;
    std::memset(views, 0, sizeof(BambuPrinterView) * config_count);
    const int64_t now = esp_timer_get_time();
    for (size_t index = 0; index < config_count; ++index) {
        auto &view = views[index];
        std::strncpy(view.id, scratch.configs[index].id, sizeof(view.id) - 1);
        std::strncpy(view.name, scratch.configs[index].name, sizeof(view.name) - 1);
        view.language = scratch.configs[index].language;
        view.status.configured = true;
        size_t slot = BAMBU_MAX_PRINTERS;
        uint32_t revision = 0;
        portENTER_CRITICAL(&sessions_mux);
        for (const auto &session : sessions) {
            // The saved IP/credentials can change before the service task has
            // reconciled its session. Never label the old printer's data as the new one.
            if (session.has_config && same_transport(session.config, scratch.configs[index])) {
                slot = session.slot;
                revision = session.revision.load();
                break;
            }
        }
        portEXIT_CRITICAL(&sessions_mux);
        const bool copied = slot < BAMBU_MAX_PRINTERS && revision != 0 &&
            latest_data.copy(slot, revision, view.status, view.metadata);
        if (!copied) {
            view.status = BambuPrinterStatus{};
            view.status.configured = true;
            view.metadata = component::DataMeta{};
            view.metadata.stale = true;
        }
        view.status.last_terminal_event_age_seconds = 0;
        if (view.status.last_terminal_event_known && view.status.last_terminal_event_us > 0 &&
            now >= view.status.last_terminal_event_us) {
            const uint64_t age_seconds = static_cast<uint64_t>(now - view.status.last_terminal_event_us) /
                                         static_cast<uint64_t>(SECOND_US);
            view.status.last_terminal_event_age_seconds = age_seconds > UINT32_MAX
                ? UINT32_MAX : static_cast<uint32_t>(age_seconds);
        }
        if (!view.status.state_known) view.metadata.stale = true;
    }
    count = config_count;
    return ESP_OK;
}
