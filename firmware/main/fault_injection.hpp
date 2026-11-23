#pragma once

#include "esp_err.h"
#include <cstdint>

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
namespace component::fault_injection {
void fail_next_settings_blob_allocation();
void fail_next_workspace_allocation();
void fail_next_snapshot_allocation();
void fail_next_probe_nvs_write();
bool consume_settings_blob_allocation_failure();
bool consume_workspace_allocation_failure();
bool consume_snapshot_allocation_failure();
bool consume_probe_nvs_write_failure(const char *key);
}

enum class ImageReceiverInitFailPoint : uint8_t { None, Buffer, Mutex, Queue };
void image_receiver_fault_inject_once(ImageReceiverInitFailPoint fail_point);
bool image_receiver_fault_test_resources_clean(const class ImageReceiver &receiver);

esp_err_t run_fault_injection_selftest();
esp_err_t clock_date_fault_test_response_lifetime();
esp_err_t countdown_fault_test_response_lifetime();
esp_err_t bambu_service_fault_test_mqtt_fragment_callback();
#endif
