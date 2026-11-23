#pragma once

#include <cstdint>
#include "esp_err.h"

// Events are coalesced task-notification bits. Job callbacks must be short,
// non-blocking, and must not perform I/O or call display drivers.
constexpr uint32_t COMPONENT_EVENT_TIME_SYNCED = 1U << 0;
constexpr uint32_t COMPONENT_EVENT_CONFIG_CHANGED = 1U << 1;
constexpr uint32_t COMPONENT_EVENT_NETWORK_READY = 1U << 2;
constexpr uint32_t COMPONENT_EVENT_WEATHER_REFRESH_REQUESTED = 1U << 3;
constexpr uint32_t COMPONENT_EVENT_WEATHER_RESULT = 1U << 4;
constexpr uint32_t COMPONENT_EVENT_BAMBU_DATA_AVAILABLE = 1U << 5;
constexpr uint32_t COMPONENT_EVENT_GMAIL_RESULT = 1U << 6;
constexpr uint32_t COMPONENT_EVENT_COMPONENT_CONFIG_COMMITTED = 1U << 7;
constexpr uint32_t COMPONENT_RUNTIME_NO_RESCHEDULE = 0xffffffffU;

using component_job_callback_t = uint32_t (*)(void *context, uint32_t events);

esp_err_t component_runtime_register(component_job_callback_t callback,
                                     void *context,
                                     uint32_t initial_delay_ms,
                                     uint32_t event_mask = UINT32_MAX);
// An already-dispatched callback may finish once after unregister returns;
// it must revalidate shared state under its owner lock before using it.
esp_err_t component_runtime_unregister(component_job_callback_t callback, void *context);
esp_err_t component_runtime_start();
void component_runtime_notify(uint32_t events);
