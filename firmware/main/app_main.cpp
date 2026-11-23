#include "network_manager.hpp"
#include "display_driver.hpp"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "component_storage.hpp"
#include "fault_injection.hpp"
#include "lunar_almanac_data.hpp"

extern "C" void app_main() {
    // Keep the panel deselected and out of reset before NVS/network startup.
    // This only establishes static GPIO idle levels; it sends no screen command.
    const esp_err_t display_idle_result = park_display_interface_idle();
    if (display_idle_result != ESP_OK)
        ESP_LOGE("base", "Panel idle pin setup failed (%s); screen refresh remains disabled at boot",
                 esp_err_to_name(display_idle_result));
    // Fail without destructive auto-erase. Manufacturing identity lives in another partition.
    ESP_ERROR_CHECK(nvs_flash_init());
    const esp_err_t component_settings_result = component::settings_storage_init();
    if (component_settings_result != ESP_OK)
        ESP_LOGE("base", "Component settings NVS unavailable (%s); legacy settings remain readable, writes are blocked",
                 esp_err_to_name(component_settings_result));
    ESP_LOGI("base", "Reset reason=%d", static_cast<int>(esp_reset_reason()));
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI("base", "Firmware %s: scheduled QWeather and Bambu LAN data; display refresh remains separate",
             app ? app->version : "unknown");
    const esp_err_t almanac_data_result = lunar_almanac_data::validate();
    if (almanac_data_result != ESP_OK)
        ESP_LOGW("base", "Optional lunar almanac table unavailable (%s); existing services continue",
                 esp_err_to_name(almanac_data_result));
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    ESP_LOGW("base", "TEST-ONLY fault injection image: application networking and provisioning are disabled");
    const esp_err_t fault_test = run_fault_injection_selftest();
    if (fault_test != ESP_OK) {
        ESP_LOGE("base", "FAULT INJECTION SELFTEST FAIL (%s); application startup suppressed",
                 esp_err_to_name(fault_test));
        return;
    }
    ESP_LOGI("base", "FAULT INJECTION SELFTEST PASS; application startup remains suppressed");
    return;
#endif
    static NetworkManager network;
    network.run();
}
