#include "device_state.hpp"
#include "display_config.hpp"
#include "display_driver.hpp"
#include "work_mode.hpp"
#include "component_runtime.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "cJSON.h"
#include "esp_mac.h"
#include "esp_check.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mbedtls/platform_util.h"
#include "wifi_provisioning/manager.h"

namespace {
esp_err_t state_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                        uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len) return ESP_ERR_INVALID_ARG;
    const bool read_state = input_len == 1 && (input[0] == 1 || input[0] == 2);
    const bool set_profile = input_len == 2 && input[0] == 3 && input[1] <= 2;
    const bool set_work_mode = input_len == 2 && input[0] == 8 &&
        (input[1] == static_cast<uint8_t>(WorkMode::StaticImages) ||
         input[1] == static_cast<uint8_t>(WorkMode::Dashboard));
    if (!read_state && !set_profile && !set_work_mode) return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_len = 0;
    if (set_profile) {
        invalidate_display_baseline();
        const esp_err_t saved = set_display_profile_selection(static_cast<DisplayProfileSelection>(input[1]));
        if (saved != ESP_OK) return saved;
    }
    if (set_work_mode) {
        invalidate_display_baseline();
        const esp_err_t saved = set_work_mode_selection(static_cast<WorkMode>(input[1]));
        if(saved==ESP_OK) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
        if (saved != ESP_OK) return saved;
    }
    const DisplayDetection display = get_display_detection();
    wifi_config_t config{};
    const bool configured = esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK && config.sta.ssid[0];
    char ssid[33]{};
    memcpy(ssid, config.sta.ssid, 32);
    mbedtls_platform_zeroize(&config, sizeof(config));
    wifi_ap_record_t ap{};
    const bool associated = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    if (associated) memcpy(ssid, ap.ssid, 32);
    char ip[16]{};
    char bssid[18]{};
    char netmask[16]{};
    char gateway[16]{};
    esp_netif_ip_info_t info{};
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (associated && netif && esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr) {
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&info.ip));
        snprintf(netmask, sizeof(netmask), IPSTR, IP2STR(&info.netmask));
        snprintf(gateway, sizeof(gateway), IPSTR, IP2STR(&info.gw));
        snprintf(bssid, sizeof(bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
                 ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    }
    uint8_t mac[6]{};
    ESP_RETURN_ON_ERROR(esp_efuse_mac_get_default(mac), "state", "Read factory hardware identity failed");
    char hardware_id[18];
    snprintf(hardware_id, sizeof(hardware_id), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;
    cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON *screen = cJSON_AddObjectToObject(root, "display");
    const char *source = display.checked && display.present ? "assumed-online" : "unknown";
    const auto selected_profile = get_display_profile_selection();
    const auto selected_work_mode = get_work_mode_selection();
    const char *selected_profile_name = selected_profile == DisplayProfileSelection::Epd037E6 ? "epd037-e6" :
        selected_profile == DisplayProfileSelection::Gdey075T7 ? "gdey075t7-gray4" : nullptr;
    bool ok = wifi && cJSON_AddNumberToObject(root, "version", 1) &&
        cJSON_AddStringToObject(root, "deviceId", hardware_id) &&
        cJSON_AddNumberToObject(root, "uptimeMs", esp_timer_get_time() / 1000) &&
        cJSON_AddStringToObject(root, "selectedWorkMode", work_mode_name(selected_work_mode)) &&
        screen && cJSON_AddBoolToObject(screen, "checked", display.checked) &&
        cJSON_AddBoolToObject(screen, "present", display.present) &&
        cJSON_AddBoolToObject(screen, "busyDetected", display.busy_present) &&
        cJSON_AddBoolToObject(screen, "online", display.checked && display.present) &&
        cJSON_AddStringToObject(screen, "presenceMethod", display.checked && display.present ? "assumed-online" : "unknown") &&
        cJSON_AddNullToObject(screen, "profile") != nullptr &&
        (selected_profile_name ? cJSON_AddStringToObject(screen, "selectedProfile", selected_profile_name) != nullptr
                               : cJSON_AddNullToObject(screen, "selectedProfile") != nullptr) &&
        cJSON_AddStringToObject(screen, "source", source) &&
        cJSON_AddBoolToObject(wifi, "configured", configured) &&
        cJSON_AddBoolToObject(wifi, "connected", associated && ip[0]) &&
        cJSON_AddStringToObject(wifi, "ssid", ssid) &&
        cJSON_AddStringToObject(wifi, "ipv4", ip) &&
        cJSON_AddStringToObject(wifi, "bssid", bssid) &&
        cJSON_AddStringToObject(wifi, "netmask", netmask) &&
        cJSON_AddStringToObject(wifi, "gateway", gateway);
    if (ok) ok = associated ? cJSON_AddNumberToObject(wifi, "rssi", ap.rssi) != nullptr
                           : cJSON_AddNullToObject(wifi, "rssi") != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(root) : nullptr;
    cJSON_Delete(root);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = strlen(json);
    return ESP_OK;
}
}

esp_err_t register_device_state() {
    const esp_err_t loaded = load_display_profile_selection();
    if (loaded != ESP_OK) return loaded;
    const esp_err_t mode_loaded = load_work_mode_selection();
    if (mode_loaded != ESP_OK) return mode_loaded;
    return wifi_prov_mgr_endpoint_register("device-state", state_handler, nullptr);
}
