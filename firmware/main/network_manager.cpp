#include "network_manager.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "wifi_provisioning/scheme_ble.h"
#include "protocomm_ble.h"
#include "protocomm_security.h"
#include "device_state.hpp"
#include "clock_date_component.hpp"
#include "weather_component.hpp"
#include "bambu_component.hpp"
#include "bambu_service.hpp"
#include "countdown_component.hpp"
#include "ai_usage_component.hpp"
#include "ai_usage_service.hpp"
#include "daily_quote_component.hpp"
#include "agenda_today_component.hpp"
#include "gmail_unread_component.hpp"
#include "qweather_service.hpp"
#include "component_runtime.hpp"
#include "component_storage.hpp"
#include "component_config_manager.hpp"
#include "time_service.hpp"
#include "network_scheduler.hpp"
#include "dashboard_layout.hpp"
#include "display_config.hpp"
#include "display_driver.hpp"
#include "work_mode.hpp"
#include "resource_telemetry.hpp"
#include "socks5_proxy.hpp"

namespace {
constexpr char TAG[] = "network";
constexpr int64_t SECOND = 1000000;
// Conservative budget for ESP-IDF 5.5.5 cJSON_Print framing, Security 2 and
// provisioning metadata. Includes whitespace, quotes, separators and a margin.
// This must stay below NimBLE's 512-byte attribute limit as features are added.
template<size_t Count>
constexpr size_t capability_response_budget(const char *const (&caps)[Count]) {
    size_t bytes = 160 + Count * 4;
    for (const auto *cap : caps) for (; *cap; ++cap) ++bytes;
    return bytes;
}
// 79ce0001-6ca8-4d38-a139-cb4974f90251 (BLE wire order).
uint8_t SERVICE_UUID[] = {0x51,0x02,0xf9,0x74,0x49,0xcb,0x39,0xa1,
                         0x38,0x4d,0xa8,0x6c,0x01,0x00,0xce,0x79};
}

void NetworkManager::on_event(void *context, esp_event_base_t base, int32_t id, void *) {
    auto *self = static_cast<NetworkManager *>(context);
    // Event loop callbacks never wait for the screen or perform application NVS writes.
    if (base == PROTOCOMM_TRANSPORT_BLE_EVENT) {
        if (id == PROTOCOMM_TRANSPORT_BLE_CONNECTED) {
            network::set_tls_security_interlock(true);
            bambu_service_set_ble_security_pending(true);
        } else if (id == PROTOCOMM_TRANSPORT_BLE_DISCONNECTED) {
            network::set_tls_security_interlock(false);
            bambu_service_set_ble_security_pending(false);
        }
    } else if (base == PROTOCOMM_SECURITY_SESSION_EVENT) {
        const bool authenticated = id == PROTOCOMM_SECURITY_SESSION_SETUP_OK;
        if (authenticated) {
            network::set_tls_security_interlock(false);
            bambu_service_set_ble_security_pending(false);
        }
    }
    Event event{base, id};
    if (xQueueSend(self->events_, &event, 0) != pdTRUE) {
        // Fail closed: a lost end/disconnect event must not leave pairing open indefinitely.
        ESP_LOGE(TAG, "Event queue overflow; restarting to discard all active sessions");
        esp_restart();
    }
}

void NetworkManager::schedule_reconnect() {
    if (!saved_network_) return;
    const unsigned seconds = std::min(1U << std::min(retry_++, 6U), 60U);
    reconnect_at_ = esp_timer_get_time() + seconds * SECOND;
}

void NetworkManager::start_ble() {
    if (ble_running_ || manager_ready_ || !identity_ready_) {
        ESP_LOGW(TAG, "BLE start ignored: running=%d manager_ready=%d identity_ready=%d",
                 ble_running_, manager_ready_, identity_ready_);
        return;
    }
    ESP_LOGI(TAG, "Initializing BLE provisioning manager");
    wifi_prov_mgr_config_t config{};
    config.scheme = wifi_prov_scheme_ble;
    // Keep the BLE transport usable across disconnect/reconnect cycles.
    config.scheme_event_handler = WIFI_PROV_EVENT_HANDLER_NONE;
    config.wifi_prov_conn_cfg.wifi_conn_attempts = 3;
    const auto check_start = [this](esp_err_t result, const char *stage) {
        if (result == ESP_OK) return true;
        ESP_LOGE(TAG, "BLE %s failed: %s; retrying without resetting Wi-Fi", stage, esp_err_to_name(result));
        if (manager_ready_) wifi_prov_mgr_deinit();
        manager_ready_ = false;
        ble_running_ = false;
        ble_retry_at_ = esp_timer_get_time() + 5 * SECOND;
        return false;
    };
    if (!check_start(wifi_prov_mgr_init(config), "manager initialization")) return;
    manager_ready_ = true;
    // Wi-Fi success must not tear down the authenticated image transport.
    if (!check_start(wifi_prov_mgr_disable_auto_stop(100), "auto-stop configuration")) return;
    if (!check_start(wifi_prov_scheme_ble_set_service_uuid(SERVICE_UUID), "service UUID")) return;
    // Component settings/layout are now read and committed through the shared
    // Wi-Fi HTTP config endpoint. BLE remains responsible for provisioning,
    // owner identity, IP/ticket setup, and device-state reads.
    constexpr const char *capabilities[] = {"e6-4bpp", "e6-display", "image-wifi-upload", "presence-v1", "profile-v1", "gdey-gray4", "gray4-msb2", "mode-v1", "clock", "weather-v1", "w-f", "weather-r", "bambu9", "countdown-v1", "ai-v3", "almanac", "dash-v1", "ss-r5", "cfg-v1", "quote-v1", "agenda-v1", "ag-net-v1", "gmail-v1", "s5-v1"};
    static_assert(capability_response_budget(capabilities) <= 512,
                  "proto-ver exceeds the BLE attribute budget");
    constexpr size_t capability_count = sizeof(capabilities) / sizeof(capabilities[0]);
    const char *advertised[capability_count]{};
    std::copy(capabilities, capabilities + capability_count, advertised);
    const esp_app_desc_t *app = esp_app_get_description();
    if (!app || !check_start(wifi_prov_mgr_set_app_info("moshuiping", app->version, advertised, capability_count), "capabilities")) return;
    if (!check_start(wifi_prov_mgr_endpoint_create("owner"), "owner endpoint creation")) return;
    if (!check_start(wifi_prov_mgr_endpoint_create("device-state"), "state endpoint creation")) return;
    if (!check_start(wifi_prov_mgr_endpoint_create("socks5-config"), "SOCKS5 endpoint creation")) return;
    if (!check_start(wifi_prov_mgr_endpoint_create("weather-auth"), "weather HTTP auth endpoint creation")) return;
    if (image_receiver_.ready()) {
        if (!check_start(image_receiver_.create_endpoints(), "image endpoint creation")) return;
    }
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    char name[20];
    snprintf(name, sizeof(name), "MSP_%02X%02X%02X", mac[3], mac[4], mac[5]);
    // Mark service state before start; BLE startup must not change Wi-Fi state.
    ble_running_ = true;
    authenticated_ = false;
    esp_err_t result = wifi_prov_mgr_start_provisioning(
        WIFI_PROV_SECURITY_2, identity_.parameters(), name, nullptr);
    if (result != ESP_OK) {
        ble_running_ = false;
        wifi_prov_mgr_deinit();
        manager_ready_ = false;
        ESP_LOGE(TAG, "Pairing start failed: %s", esp_err_to_name(result));
        ble_retry_at_ = esp_timer_get_time() + 5 * SECOND;
        schedule_reconnect();
        return;
    }
    // Component configuration no longer has per-component BLE write routes.
    if (image_receiver_.ready()) {
        result = image_receiver_.register_endpoints();
        if (result != ESP_OK) {
            ESP_LOGE(TAG, "Image endpoints could not be registered: %s", esp_err_to_name(result));
            wifi_prov_mgr_stop_provisioning();
            return;
        }
    }
    result = identity_.register_endpoint();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Owner endpoint registration failed: %s", esp_err_to_name(result));
        wifi_prov_mgr_stop_provisioning();
        return;
    }
    result = register_device_state();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "State endpoint registration failed: %s", esp_err_to_name(result));
        wifi_prov_mgr_stop_provisioning();
        return;
    }
    result = socks5_proxy::register_endpoint();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "SOCKS5 endpoint registration failed: %s", esp_err_to_name(result));
        wifi_prov_mgr_stop_provisioning();
        return;
    }
    result = register_weather_auth_endpoint();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Weather HTTP auth endpoint registration failed: %s", esp_err_to_name(result));
        wifi_prov_mgr_stop_provisioning();
        return;
    }
    ble_retry_at_ = 0;
    ESP_LOGI(TAG, "BLE available continuously: %s; every connection requires Security 2", name);
}

void NetworkManager::handle(const Event &event) {
    if (event.base == PROTOCOMM_SECURITY_SESSION_EVENT && ble_running_ &&
        event.id == PROTOCOMM_SECURITY_SESSION_SETUP_OK) {
        authenticated_ = true;
        ESP_LOGI(TAG, "Authenticated BLE session ready; Wi-Fi is independent");
    } else if (event.base == PROTOCOMM_TRANSPORT_BLE_EVENT &&
               event.id == PROTOCOMM_TRANSPORT_BLE_DISCONNECTED) {
        authenticated_ = false;
        image_receiver_.abort_incomplete();
        ESP_LOGI(TAG, "BLE disconnected; advertising resumes without changing Wi-Fi");
    }
    if (event.base == WIFI_PROV_EVENT) {
        if (event.id == WIFI_PROV_SET_STA_CONFIG || event.id == WIFI_PROV_CRED_RECV) {
            provisioning_controls_wifi_ = true;
            reconnect_at_ = 0;
            ESP_LOGI(TAG, "Authenticated Wi-Fi configuration received (credentials redacted)");
        } else if (event.id == WIFI_PROV_CRED_FAIL) {
            // Keep failure readable by the client. ctrlReset resets the official state machine
            // after getWiFiStatus has reported AuthError or NetworkNotFound.
            ESP_LOGW(TAG, "Wi-Fi configuration failed; client may reset and retry");
        } else if (event.id == WIFI_PROV_CRED_SUCCESS) {
            provisioning_controls_wifi_ = false;
            saved_network_ = true;
            ESP_LOGI(TAG, "Wi-Fi configuration connected; BLE remains continuously available");
        } else if (event.id == WIFI_PROV_END && manager_ready_) {
            image_receiver_.abort_incomplete();
            wifi_prov_mgr_deinit();
            manager_ready_ = false;
            ble_running_ = false;
            provisioning_controls_wifi_ = false;
            authenticated_ = false;
            if (identity_.reload_pending()) {
                const esp_err_t result = identity_.load();
                identity_ready_ = result == ESP_OK;
                identity_reload_at_ = 0;
                ESP_LOGI(TAG, "Owner identity reloaded: %s; Wi-Fi and assets retained", esp_err_to_name(result));
            }
            ble_retry_at_ = esp_timer_get_time() + 3 * SECOND;
            // NVS is the SDK's Wi-Fi credential store, separate from display configuration.
            wifi_config_t stored{};
            ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &stored));
            saved_network_ = stored.sta.ssid[0] != 0;
            memset(&stored, 0, sizeof(stored));
            ESP_LOGW(TAG, "BLE service stopped unexpectedly; restart scheduled");
            wifi_ap_record_t ap{};
            if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) schedule_reconnect();
        }
    } else if (event.base == IP_EVENT && event.id == IP_EVENT_STA_GOT_IP) {
        network::notify_link_changed();
        bambu_service_notify_network_changed();
        const esp_err_t time_result = time_service_start();
        if (time_result != ESP_OK) ESP_LOGW(TAG, "SNTP start failed: %s", esp_err_to_name(time_result));
        component_runtime_notify(COMPONENT_EVENT_NETWORK_READY);
        if(image_receiver_.ready()) {
            const esp_err_t result=image_receiver_.start_preview_server();
            if(result!=ESP_OK) ESP_LOGE(TAG,"Preview HTTP start: %s",esp_err_to_name(result));
        }
        retry_ = 0;
        reconnect_at_ = 0;
        ESP_LOGI(TAG, "Wi-Fi connected; IPv4 acquired (internet access not yet verified)");
    } else if (event.base == WIFI_EVENT && event.id == WIFI_EVENT_STA_DISCONNECTED) {
        network::notify_link_changed();
        bambu_service_notify_network_changed();
        if (!provisioning_controls_wifi_) {
            ESP_LOGW(TAG, "Wi-Fi disconnected");
            schedule_reconnect();
        }
    }
}

void NetworkManager::run() {
    initialize_display_state();
    const esp_err_t profile_result=load_display_profile_selection();
    if(profile_result!=ESP_OK) ESP_LOGW(TAG,"Display profile load failed: %s",esp_err_to_name(profile_result));
    const esp_err_t mode_result=load_work_mode_selection();
    if(mode_result!=ESP_OK) ESP_LOGW(TAG,"Work mode load failed: %s",esp_err_to_name(mode_result));
    const esp_err_t image_result = image_receiver_.init();
    if (image_result != ESP_OK) {
        ESP_LOGW(TAG, "Image transfer unavailable: %s", esp_err_to_name(image_result));
    }
    events_ = xQueueCreate(24, sizeof(Event));
    ESP_ERROR_CHECK(events_ ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(time_service_init());
    ESP_ERROR_CHECK(socks5_proxy::init());
    ESP_ERROR_CHECK(network::init());
    const esp_err_t socks_probe_handler = socks5_proxy::register_network_handler();
    if (socks_probe_handler != ESP_OK)
        ESP_LOGW(TAG, "SOCKS5 probe unavailable: %s", esp_err_to_name(socks_probe_handler));
    const auto initialize_component = [](const char *name, esp_err_t result) {
        if (result == ESP_OK) return true;
        ESP_LOGE(TAG, "Startup stopped: %s initialization failed (%s); persisted settings preserved",
                 name, esp_err_to_name(result));
        return false;
    };
    const auto initialize_optional_component = [](const char *name, esp_err_t result) {
        if (result == ESP_OK) return true;
        ESP_LOGW(TAG, "Optional %s unavailable (%s); continuing existing device services",
                 name, esp_err_to_name(result));
        return false;
    };
    if (!initialize_component("clock/date", clock_date_component_init())) return;
    if (!initialize_component("weather", weather_component_init())) return;
    if (!initialize_component("Bambu configuration", bambu_component_init())) return;
    if (!initialize_component("countdown", countdown_component_init())) return;
    if (!initialize_optional_component("daily quote", daily_quote_component_init())) {
        const esp_err_t quote_workset_result =
            component::active_workset_register(component::ActiveKind::DailyQuote, 0);
        if (quote_workset_result != ESP_OK)
            ESP_LOGW(TAG, "Optional daily quote workset fallback failed: %s",
                     esp_err_to_name(quote_workset_result));
    }
    if (!initialize_optional_component("today agenda", agenda_today_component_init())) {
        const esp_err_t agenda_workset_result =
            component::active_workset_register(component::ActiveKind::Agenda, 0);
        if (agenda_workset_result != ESP_OK)
            ESP_LOGW(TAG, "Optional agenda workset fallback failed: %s",
                     esp_err_to_name(agenda_workset_result));
    }
    if (!initialize_optional_component("Gmail legacy settings", gmail_unread_component_prepare_legacy())) {
        const esp_err_t gmail_workset_result =
            component::active_workset_register(component::ActiveKind::Gmail, 0);
        if (gmail_workset_result != ESP_OK)
            ESP_LOGW(TAG, "Optional Gmail workset fallback failed: %s", esp_err_to_name(gmail_workset_result));
    }
    const bool ai_component_ready = initialize_optional_component(
        "AI usage credentials", ai_usage_component_init());
    const esp_err_t layout_load = dashboard_layout::init();
    if (layout_load != ESP_OK)
        ESP_LOGW(TAG, "Dashboard layout unavailable to config manager: %s", esp_err_to_name(layout_load));
    const bool config_manager_ready = initialize_optional_component(
        "component config manager", component_config::init());
    if (config_manager_ready && !initialize_optional_component("Gmail unread", gmail_unread_component_init())) {
        const esp_err_t gmail_workset_result =
            component::active_workset_register(component::ActiveKind::Gmail, 0);
        if (gmail_workset_result != ESP_OK)
            ESP_LOGW(TAG, "Optional Gmail workset fallback failed: %s", esp_err_to_name(gmail_workset_result));
    }
    if (config_manager_ready) {
        const esp_err_t agenda_sync = agenda_today_component_sync_manager_config();
        if (agenda_sync != ESP_OK)
            ESP_LOGW(TAG, "Agenda runtime reconciliation after component registration failed: %s",
                     esp_err_to_name(agenda_sync));
    }
    if (!initialize_component("QWeather service", qweather_service_init())) return;
    if (config_manager_ready && ai_component_ready)
        (void)initialize_optional_component("AI usage service", ai_usage_service_init());
    if (!initialize_component("Bambu service", bambu_service_init())) return;
    ESP_ERROR_CHECK(network::start());
    ESP_ERROR_CHECK(component_runtime_start());
    if (image_receiver_.ready()) {
        const esp_err_t dashboard_result=image_receiver_.start_dashboard_refresh_schedule();
        if (dashboard_result!=ESP_OK)
            ESP_LOGW(TAG,"Dashboard refresh scheduler unavailable: %s",esp_err_to_name(dashboard_result));
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, this));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, this));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_PROV_EVENT, ESP_EVENT_ANY_ID, on_event, this));
    ESP_ERROR_CHECK(esp_event_handler_register(PROTOCOMM_SECURITY_SESSION_EVENT, ESP_EVENT_ANY_ID, on_event, this));
    ESP_ERROR_CHECK(esp_event_handler_register(PROTOCOMM_TRANSPORT_BLE_EVENT, ESP_EVENT_ANY_ID, on_event, this));
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() ? ESP_OK : ESP_ERR_NO_MEM);
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    wifi_config_t saved{};
    ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &saved));
    saved_network_ = saved.sta.ssid[0] != 0;
    memset(&saved, 0, sizeof(saved));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (saved_network_) schedule_reconnect();
    esp_err_t identity_result = identity_.load();
    identity_ready_ = identity_result == ESP_OK;
    if (!identity_ready_) ESP_LOGE(TAG, "Pairing disabled: identity partition unavailable (%s)", esp_err_to_name(identity_result));

    constexpr int button = CONFIG_MSP_PAIR_BUTTON_GPIO;
    if (button >= 0) {
        if (!GPIO_IS_VALID_GPIO(button) || button == 4 || button == 9 || button == 10 ||
            button == 11 || button == 12 || button == 14 || (button >= 26 && button <= 37)) {
            ESP_LOGE(TAG, "Pairing GPIO conflicts with screen or Flash/PSRAM; refusing to run");
            return;
        }
        gpio_config_t io{};
        io.pin_bit_mask = 1ULL << button;
        io.mode = GPIO_MODE_INPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        ESP_ERROR_CHECK(gpio_config(&io));
        ESP_LOGI(TAG, "Pairing button configured on GPIO%d; current level=%d",
                 button, gpio_get_level(static_cast<gpio_num_t>(button)));
    } else {
        ESP_LOGW(TAG, "Pairing button disabled; confirm PCB GPIO through menuconfig");
    }

    ESP_LOGI(TAG, "Network manager ready: identity_ready=%d saved_network=%d button_gpio=%d",
             identity_ready_, saved_network_, button);

    start_ble();

    int64_t pressed_at = 0;
    int64_t waterline_at = esp_timer_get_time() + 60 * SECOND;
    bool armed = false; // Debug button events require a release after boot.
    bool reported_unarmed_low = false;
    while (true) {
        Event event{};
        if (xQueueReceive(events_, &event, pdMS_TO_TICKS(50)) == pdTRUE) handle(event);
        const int64_t now = esp_timer_get_time();
        if (button >= 0) {
            if (gpio_get_level(static_cast<gpio_num_t>(button))) {
                if (!armed) ESP_LOGI(TAG, "Pairing button released; long-press detection armed");
                pressed_at = 0;
                armed = true;
                reported_unarmed_low = false;
            } else if (armed) {
                if (!pressed_at) {
                    pressed_at = now;
                    ESP_LOGI(TAG, "Pairing button pressed; hold for 2 seconds");
                }
                if (now - pressed_at >= 2 * SECOND) {
                    armed = false;
                    reported_unarmed_low = true;
                    ESP_LOGI(TAG, "Pairing button long-press recognized");
                    const esp_err_t result = identity_.revoke();
                    if (result == ESP_OK) {
                        image_receiver_.abort_incomplete();
                        authenticated_ = false;
                        identity_reload_at_ = now; // Revoke current transport immediately.
                        ESP_LOGI(TAG, "Owner revoked by BOOT; enrollment enabled after BLE restart; Wi-Fi and assets retained");
                    } else ESP_LOGE(TAG, "Owner revocation failed: %s", esp_err_to_name(result));
                }
            } else if (!reported_unarmed_low) {
                ESP_LOGW(TAG, "BOOT is low before release; release it once to arm debug input");
                reported_unarmed_low = true;
            }
        }
        const esp_err_t claim_result = identity_.process_claim();
        if (claim_result == ESP_OK && identity_.reload_pending()) {
            identity_reload_at_ = esp_timer_get_time() + SECOND;
            ESP_LOGI(TAG, "Owner claim committed; restarting only BLE with new verifier");
        } else if (claim_result != ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Owner claim failed: %s", esp_err_to_name(claim_result));
        }
        if (identity_reload_at_ && now >= identity_reload_at_) {
            identity_reload_at_ = 0;
            if (manager_ready_) wifi_prov_mgr_stop_provisioning();
            else {
                identity_ready_ = identity_.load() == ESP_OK;
                ble_retry_at_ = now + SECOND;
            }
        }
        if (now >= waterline_at) {
            resource_telemetry::sample_waterline();
            waterline_at = now + 60 * SECOND;
        }
        if (!manager_ready_ && identity_ready_ && ble_retry_at_ && now >= ble_retry_at_) {
            start_ble();
        }
        if (!provisioning_controls_wifi_ && reconnect_at_ && now >= reconnect_at_) {
            reconnect_at_ = 0;
            if (esp_wifi_connect() != ESP_OK) schedule_reconnect();
        }
    }
}

