#include "time_service.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <sys/time.h>
#include "component_runtime.hpp"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "network_scheduler.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {
constexpr char TAG[] = "time-service";
constexpr int64_t MIN_VALID_EPOCH = 1704067200; // 2024-01-01 UTC; rejects an unset RTC clock.

struct Zone {
    const char *iana;
    const char *posix;
};

// ESP-IDF/newlib accepts POSIX TZ rules, not IANA names. Keep this explicit
// allowlist aligned with the timezone choices offered by the H5.
constexpr Zone ZONES[] = {
    {"Asia/Shanghai", "CST-8"},
    {"Asia/Hong_Kong", "HKT-8"},
    {"Asia/Taipei", "CST-8"},
    {"Asia/Tokyo", "JST-9"},
    {"Asia/Seoul", "KST-9"},
    {"Asia/Singapore", "SGT-8"},
    {"Asia/Bangkok", "ICT-7"},
    {"Asia/Jakarta", "WIB-7"},
    {"Asia/Kolkata", "IST-5:30"},
    {"Asia/Dubai", "GST-4"},
    {"Europe/London", "GMT0BST,M3.5.0/1,M10.5.0/2"},
    {"Europe/Paris", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"Europe/Berlin", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"America/New_York", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"America/Chicago", "CST6CDT,M3.2.0/2,M11.1.0/2"},
    {"America/Denver", "MST7MDT,M3.2.0/2,M11.1.0/2"},
    {"America/Los_Angeles", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    {"America/Toronto", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"America/Vancouver", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    {"Australia/Sydney", "AEST-10AEDT,M10.1.0/2,M4.1.0/3"},
    {"Pacific/Auckland", "NZST-12NZDT,M9.5.0/2,M4.1.0/3"},
    {"UTC", "UTC0"},
};

std::atomic<bool> synchronized{false};
bool initialized = false;
bool started = false;
char active_posix_zone[64]{};
StaticSemaphore_t zone_mutex_memory;
SemaphoreHandle_t zone_mutex = xSemaphoreCreateMutexStatic(&zone_mutex_memory);

void on_time_sync(struct timeval *) {
    synchronized.store(true, std::memory_order_release);
    ESP_LOGI(TAG, "SNTP synchronized the system clock");
    network::notify_time_synced();
    component_runtime_notify(COMPONENT_EVENT_TIME_SYNCED);
}

const Zone *find_zone(const char *iana_zone) {
    if (!iana_zone) return nullptr;
    for (const auto &zone : ZONES) {
        if (std::strcmp(zone.iana, iana_zone) == 0) return &zone;
    }
    return nullptr;
}
}

esp_err_t time_service_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        3, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.cloudflare.com", "time.google.com"));
    config.start = false;
    config.wait_for_sync = false;
    config.sync_cb = on_time_sync;
    const esp_err_t result = esp_netif_sntp_init(&config);
    if (result != ESP_OK) return result;
    initialized = true;
    ESP_LOGI(TAG, "SNTP initialized asynchronously with three public NTP peers");
    return ESP_OK;
}

esp_err_t time_service_start() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (started) return ESP_OK;
    const esp_err_t result = esp_netif_sntp_start();
    if (result == ESP_OK) {
        started = true;
        ESP_LOGI(TAG, "SNTP started after Wi-Fi obtained an IP address");
    }
    return result;
}

bool time_service_is_synchronized() {
    return synchronized.load(std::memory_order_acquire);
}

bool time_service_get_utc(time_t &utc, int32_t &microseconds) {
    timeval now{};
    if (gettimeofday(&now, nullptr) != 0 || now.tv_sec < MIN_VALID_EPOCH) return false;
    utc = now.tv_sec;
    microseconds = static_cast<int32_t>(now.tv_usec);
    return true;
}

esp_err_t time_service_to_local(time_t utc, const char *iana_zone, struct tm &local) {
    const Zone *zone = find_zone(iana_zone);
    if (!zone) return ESP_ERR_NOT_SUPPORTED;
    // TZ is process-global in newlib. Keep conversion atomic across future
    // screen/web consumers, without blocking the cooperative scheduler.
    if (xSemaphoreTake(zone_mutex, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_OK;
    if (std::strcmp(active_posix_zone, zone->posix) != 0) {
        const size_t length = std::strlen(zone->posix);
        if (length >= sizeof(active_posix_zone)) result = ESP_ERR_INVALID_SIZE;
        else if (setenv("TZ", zone->posix, 1) != 0) result = ESP_ERR_NO_MEM;
        else {
            tzset();
            std::memcpy(active_posix_zone, zone->posix, length + 1);
        }
    }
    if (result == ESP_OK && !localtime_r(&utc, &local)) result = ESP_FAIL;
    xSemaphoreGive(zone_mutex);
    return result;
}

bool time_service_timezone_supported(const char *iana_zone) {
    return find_zone(iana_zone) != nullptr;
}
