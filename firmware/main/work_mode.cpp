#include "work_mode.hpp"

#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

namespace {
constexpr char NVS_NAMESPACE[] = "device";
constexpr char WORK_MODE_KEY[] = "work_mode";
portMUX_TYPE work_mode_mux = portMUX_INITIALIZER_UNLOCKED;
WorkMode selected_work_mode = WorkMode::Dashboard;

void store_mode(WorkMode mode) {
    portENTER_CRITICAL(&work_mode_mux);
    selected_work_mode = mode;
    portEXIT_CRITICAL(&work_mode_mux);
}
}

esp_err_t load_work_mode_selection() {
    nvs_handle_t handle{};
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        store_mode(WorkMode::Dashboard);
        return ESP_OK;
    }
    if (result != ESP_OK) return result;

    uint8_t value = static_cast<uint8_t>(WorkMode::StaticImages);
    result = nvs_get_u8(handle, WORK_MODE_KEY, &value);
    nvs_close(handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        store_mode(WorkMode::Dashboard);
        return ESP_OK;
    }
    if (result != ESP_OK) return result;
    if (value != static_cast<uint8_t>(WorkMode::StaticImages) &&
        value != static_cast<uint8_t>(WorkMode::Dashboard)) {
        store_mode(WorkMode::StaticImages);
        return ESP_OK;
    }
    store_mode(static_cast<WorkMode>(value));
    return ESP_OK;
}

esp_err_t set_work_mode_selection(WorkMode mode) {
    const auto value = static_cast<uint8_t>(mode);
    if (value != static_cast<uint8_t>(WorkMode::StaticImages) &&
        value != static_cast<uint8_t>(WorkMode::Dashboard)) return ESP_ERR_INVALID_ARG;

    nvs_handle_t handle{};
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) return result;
    result = nvs_set_u8(handle, WORK_MODE_KEY, value);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result == ESP_OK) store_mode(mode);
    return result;
}

WorkMode get_work_mode_selection() {
    portENTER_CRITICAL(&work_mode_mux);
    const auto mode = selected_work_mode;
    portEXIT_CRITICAL(&work_mode_mux);
    return mode;
}

const char *work_mode_name(WorkMode mode) {
    return mode == WorkMode::Dashboard ? "dashboard" : "photos";
}
