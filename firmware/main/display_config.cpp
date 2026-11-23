#include "display_config.hpp"

#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

namespace {
constexpr char NVS_NAMESPACE[] = "display";
constexpr char PROFILE_KEY[] = "profile";
portMUX_TYPE profile_mux = portMUX_INITIALIZER_UNLOCKED;
DisplayProfileSelection selected_profile = DisplayProfileSelection::None;

void store_profile(DisplayProfileSelection profile) {
    portENTER_CRITICAL(&profile_mux);
    selected_profile = profile;
    portEXIT_CRITICAL(&profile_mux);
}
}

esp_err_t load_display_profile_selection() {
    nvs_handle_t handle{};
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        store_profile(DisplayProfileSelection::None);
        return ESP_OK;
    }
    if (result != ESP_OK) return result;

    uint8_t value = 0;
    result = nvs_get_u8(handle, PROFILE_KEY, &value);
    nvs_close(handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        store_profile(DisplayProfileSelection::None);
        return ESP_OK;
    }
    if (result != ESP_OK) return result;
    if (value > static_cast<uint8_t>(DisplayProfileSelection::Gdey075T7)) {
        store_profile(DisplayProfileSelection::None);
        return ESP_OK;
    }
    store_profile(static_cast<DisplayProfileSelection>(value));
    return ESP_OK;
}

esp_err_t set_display_profile_selection(DisplayProfileSelection profile) {
    const auto value = static_cast<uint8_t>(profile);
    if (value > static_cast<uint8_t>(DisplayProfileSelection::Gdey075T7)) return ESP_ERR_INVALID_ARG;

    nvs_handle_t handle{};
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) return result;
    result = nvs_set_u8(handle, PROFILE_KEY, value);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result == ESP_OK) store_profile(profile);
    return result;
}

DisplayProfileSelection get_display_profile_selection() {
    portENTER_CRITICAL(&profile_mux);
    const auto profile = selected_profile;
    portEXIT_CRITICAL(&profile_mux);
    return profile;
}
