#include "component_runtime.hpp"

#include <algorithm>
#include <limits>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr char TAG[] = "component-runtime";
// Bounded type-level jobs: clock, countdown, weather and Bambu snapshot merge.
constexpr size_t MAX_JOBS = 32;
constexpr uint32_t MAX_DELAY_MS = 24U * 60U * 60U * 1000U;
constexpr uint32_t MAX_WAIT_MS = 30000;
constexpr uint32_t MIN_DELAY_MS = 20;
constexpr uint32_t STACK_BYTES = 6144;
constexpr UBaseType_t TASK_PRIORITY = 3;

struct Job {
    component_job_callback_t callback = nullptr;
    void *context = nullptr;
    int64_t due_us = 0;
    uint32_t generation = 0;
    uint32_t event_mask = UINT32_MAX;
    bool armed = false;
};

Job jobs[MAX_JOBS]{};
portMUX_TYPE jobs_mux = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t scheduler_task = nullptr;

int64_t add_delay_saturated(int64_t now, uint32_t delay_ms) {
    constexpr int64_t max_value = std::numeric_limits<int64_t>::max();
    const int64_t delay_us = static_cast<int64_t>(delay_ms) * 1000;
    return now > max_value - delay_us ? max_value : now + delay_us;
}

void scheduler_task_main(void *) {
    for (;;) {
        const int64_t now = esp_timer_get_time();
        uint32_t wait_ms = MAX_WAIT_MS;
        portENTER_CRITICAL(&jobs_mux);
        for (const auto &job : jobs) {
            if (!job.callback || !job.armed) continue;
            if (job.due_us <= now) {
                wait_ms = 0;
                break;
            }
            const int64_t delta_us = job.due_us - now;
            const uint64_t rounded_ms = (static_cast<uint64_t>(delta_us) + 999U) / 1000U;
            wait_ms = std::min(wait_ms, static_cast<uint32_t>(std::min<uint64_t>(rounded_ms, MAX_WAIT_MS)));
        }
        portEXIT_CRITICAL(&jobs_mux);

        uint32_t events = 0;
        const TickType_t wait_ticks = wait_ms == 0 ? 0 : std::max<TickType_t>(1, pdMS_TO_TICKS(wait_ms));
        (void)xTaskNotifyWait(0, UINT32_MAX, &events, wait_ticks);
        const int64_t dispatch_now = esp_timer_get_time();

        for (size_t i = 0; i < MAX_JOBS; ++i) {
            Job current{};
            bool due = false;
            portENTER_CRITICAL(&jobs_mux);
            current = jobs[i];
            due = current.callback && ((events & current.event_mask) != 0 || (current.armed && current.due_us <= dispatch_now));
            portEXIT_CRITICAL(&jobs_mux);
            if (!due) continue;

            const uint32_t next_delay = current.callback(current.context, events & current.event_mask);
            portENTER_CRITICAL(&jobs_mux);
            auto &stored = jobs[i];
            if (stored.generation == current.generation && stored.callback == current.callback &&
                stored.context == current.context) {
                if (next_delay == COMPONENT_RUNTIME_NO_RESCHEDULE) {
                    uint32_t next_generation = stored.generation + 1;
                    if (next_generation == 0) ++next_generation;
                    stored.callback = nullptr;
                    stored.context = nullptr;
                    stored.due_us = 0;
                    stored.event_mask = UINT32_MAX;
                    stored.armed = false;
                    stored.generation = next_generation;
                } else if (next_delay == 0) {
                    stored.armed = false;
                } else {
                    const uint32_t bounded_ms = std::clamp(next_delay, MIN_DELAY_MS, MAX_DELAY_MS);
                    // Skip missed periods. Never replay a backlog after a long callback or sleep.
                    stored.due_us = add_delay_saturated(esp_timer_get_time(), bounded_ms);
                    stored.armed = true;
                }
            }
            portEXIT_CRITICAL(&jobs_mux);
        }
    }
}
}

esp_err_t component_runtime_register(component_job_callback_t callback,
                                     void *context,
                                     uint32_t initial_delay_ms, uint32_t event_mask) {
    if (!callback || initial_delay_ms > MAX_DELAY_MS) return ESP_ERR_INVALID_ARG;
    int target = -1;
    portENTER_CRITICAL(&jobs_mux);
    for (size_t i = 0; i < MAX_JOBS; ++i) {
        if (jobs[i].callback == callback && jobs[i].context == context) {
            target = static_cast<int>(i);
            break;
        }
        if (!jobs[i].callback && target < 0) target = static_cast<int>(i);
    }
    if (target >= 0) {
        auto &job = jobs[target];
        job.callback = callback;
        job.context = context;
        job.event_mask = event_mask;
        job.due_us = add_delay_saturated(esp_timer_get_time(), initial_delay_ms);
        job.armed = true;
        ++job.generation;
        if (job.generation == 0) ++job.generation;
    }
    portEXIT_CRITICAL(&jobs_mux);
    if (target < 0) return ESP_ERR_NO_MEM;
    component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return ESP_OK;
}

esp_err_t component_runtime_unregister(component_job_callback_t callback, void *context) {
    if (!callback) return ESP_ERR_INVALID_ARG;
    bool found = false;
    portENTER_CRITICAL(&jobs_mux);
    for (auto &job : jobs) {
        if (job.callback != callback || job.context != context) continue;
        uint32_t next_generation = job.generation + 1;
        if (next_generation == 0) ++next_generation;
        job.callback = nullptr;
        job.context = nullptr;
        job.due_us = 0;
        job.event_mask = UINT32_MAX;
        job.armed = false;
        job.generation = next_generation;
        found = true;
        break;
    }
    portEXIT_CRITICAL(&jobs_mux);
    if (!found) return ESP_ERR_NOT_FOUND;
    component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return ESP_OK;
}

esp_err_t component_runtime_start() {
    if (scheduler_task) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(scheduler_task_main, "component-runtime", STACK_BYTES, nullptr,
                    TASK_PRIORITY, &scheduler_task) != pdPASS) {
        scheduler_task = nullptr;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Bounded cooperative scheduler started: slots=%u stack_bytes=%u",
             static_cast<unsigned>(MAX_JOBS), static_cast<unsigned>(STACK_BYTES));
    return ESP_OK;
}

void component_runtime_notify(uint32_t events) {
    const auto task = scheduler_task;
    if (task && events) (void)xTaskNotify(task, events, eSetBits);
}
