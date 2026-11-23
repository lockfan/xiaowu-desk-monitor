#include "network_scheduler.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "network_scheduler_policy.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "time_service.hpp"

namespace network {
namespace {
constexpr char TAG[] = "network-scheduler";
constexpr size_t MAX_PENDING_JOBS = 8;
constexpr size_t MAX_HANDLERS = 8;
constexpr uint32_t TASK_STACK_BYTES = 12 * 1024;
constexpr UBaseType_t TASK_PRIORITY = 4;
constexpr uint32_t MAX_IDLE_RECHECK_MS = 1000;
constexpr TickType_t MUTEX_TIMEOUT = pdMS_TO_TICKS(100);

struct Slot {
    policy::SlotPhase phase = policy::SlotPhase::Free;
    uint64_t sequence = 0;
    int64_t queuedAtUs = 0;
    Job job{};
};

struct HandlerRegistration {
    JobKind kind{};
    JobHandler handler = nullptr;
    JobCompletion completion = nullptr;
    void *context = nullptr;
};

Slot slots[MAX_PENDING_JOBS]{};
HandlerRegistration handlers[MAX_HANDLERS]{};
SemaphoreHandle_t scheduler_mutex = nullptr;
SemaphoreHandle_t tls_session_mutex = nullptr;
std::atomic<bool> tls_security_interlock{false};
std::atomic<uint32_t> tls_session_waiters{0};
TaskHandle_t scheduler_task = nullptr;
uint64_t next_sequence = 1;
bool initialized = false;
bool started = false;

const HandlerRegistration *find_handler(JobKind kind) {
    for (const auto &item : handlers) if (item.handler && item.kind == kind) return &item;
    return nullptr;
}

bool wifi_ready() {
    wifi_ap_record_t ap{};
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

void log_sntp_reachability() {
    for (unsigned int index = 0; index < CONFIG_LWIP_SNTP_MAX_SERVERS; ++index) {
        unsigned int reachability = 0;
        if (esp_netif_sntp_reachability(index, &reachability) != ESP_OK) break;
        ESP_LOGW(TAG, "NTP peer[%u] reachability=0x%02x", index, reachability & 0xffU);
    }
}

uint32_t retry_delay_ms(const Job &job) {
    return policy::retry_delay_ms(job.retryDelayMs, job.attempt);
}

uint8_t effective_priority(const Slot &slot, int64_t now) {
    return policy::effective_priority(static_cast<uint8_t>(slot.job.priority), slot.queuedAtUs,
                                      now, static_cast<uint8_t>(JobPriority::Interactive));
}

void scheduler_task_main(void *) {
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const bool linkReady = wifi_ready();
        const bool timeReady = time_service_is_synchronized();
        size_t selected = MAX_PENDING_JOBS;
        uint64_t selectedSequence = UINT64_MAX;
        uint8_t selectedPriority = static_cast<uint8_t>(JobPriority::Background);
        uint32_t waitMs = MAX_IDLE_RECHECK_MS;
        bool anyPending = false;

        if (xSemaphoreTake(scheduler_mutex, MUTEX_TIMEOUT) != pdTRUE) continue;
        for (size_t index = 0; index < MAX_PENDING_JOBS; ++index) {
            const Slot &slot = slots[index];
            if (!policy::queued(slot.phase)) continue;
            anyPending = true;
            const Job &job = slot.job;
            const bool expired = now >= job.deadlineUs;
            const bool blocked = !linkReady || (job.requiresTimeSync && !timeReady);
            const bool retryWaiting = now < job.notBeforeUs;
            if (!expired && (blocked || retryWaiting)) {
                const int64_t due = retryWaiting ? job.notBeforeUs : job.deadlineUs;
                const uint64_t delayMs = due > now
                    ? static_cast<uint64_t>((due - now + 999) / 1000)
                    : MAX_IDLE_RECHECK_MS;
                waitMs = std::min(waitMs, static_cast<uint32_t>(std::min<uint64_t>(delayMs, MAX_IDLE_RECHECK_MS)));
                continue;
            }
            const uint8_t priority = effective_priority(slot, now);
            if (policy::precedes(priority, slot.sequence, selected != MAX_PENDING_JOBS,
                                 selectedPriority, selectedSequence)) {
                selected = index;
                selectedPriority = priority;
                selectedSequence = slot.sequence;
            }
        }

        Job selectedJob{};
        const HandlerRegistration *registration = nullptr;
        if (selected != MAX_PENDING_JOBS) {
            slots[selected].phase = policy::claim_queued(slots[selected].phase);
            selectedJob = slots[selected].job;
            registration = find_handler(selectedJob.kind);
        }
        xSemaphoreGive(scheduler_mutex);

        if (selected == MAX_PENDING_JOBS) {
            const TickType_t waitTicks = anyPending
                ? std::max<TickType_t>(1, pdMS_TO_TICKS(waitMs))
                : portMAX_DELAY;
            (void)xTaskNotifyWait(0, UINT32_MAX, nullptr, waitTicks);
            continue;
        }

        // Selection can wait behind the scheduler mutex. Recheck the absolute
        // deadline at dispatch so lock contention cannot start an expired job.
        const bool dispatchLinkReady = wifi_ready();
        const bool dispatchTimeReady = time_service_is_synchronized();
        const int64_t dispatchNow = esp_timer_get_time();
        const bool expired = dispatchNow >= selectedJob.deadlineUs;
        const char *prerequisiteError = nullptr;
        if (!dispatchLinkReady) prerequisiteError = "wifi-disconnected";
        else if (selectedJob.requiresTimeSync && !dispatchTimeReady) prerequisiteError = "time-not-synced";
        else if (expired) prerequisiteError = "job-deadline-exceeded";

        if (expired && std::strcmp(prerequisiteError ? prerequisiteError : "", "time-not-synced") == 0) {
            log_sntp_reachability();
        }

        const JobResult result = registration && registration->handler
            ? registration->handler(selectedJob, prerequisiteError, registration->context)
            : JobResult{"handler-unavailable", false};
        const int64_t completedAt = esp_timer_get_time();
        const uint32_t delayMs = retry_delay_ms(selectedJob);
        int64_t retryAt = 0;
        const bool retry = policy::retry_deadline_allows(result.retryable, selectedJob.attempt,
            selectedJob.maxAttempts, delayMs, completedAt, selectedJob.deadlineUs, retryAt);

        bool retry_scheduled = false;
        if (retry && xSemaphoreTake(scheduler_mutex, portMAX_DELAY) == pdTRUE) {
            Slot &slot = slots[selected];
            if (policy::reserved(slot.phase) && slot.phase == policy::SlotPhase::Running &&
                slot.job.id == selectedJob.id) {
                slot.job.attempt = static_cast<uint8_t>(slot.job.attempt + 1);
                slot.job.notBeforeUs = retryAt;
                slot.phase = policy::SlotPhase::Queued;
                slot.sequence = next_sequence++;
                // A retry rejoins at the back and starts a fresh aging window.
                slot.queuedAtUs = retryAt;
                retry_scheduled = true;
            }
            xSemaphoreGive(scheduler_mutex);
        }

        if (retry_scheduled) {
            ESP_LOGW(TAG, "Job retry scheduled: kind=%u id=%lu attempt=%u delay_ms=%u reason=%s",
                     static_cast<unsigned>(selectedJob.kind), static_cast<unsigned long>(selectedJob.id),
                     static_cast<unsigned>(selectedJob.attempt + 2), delayMs,
                     result.error[0] ? result.error : "transient-error");
            xTaskNotify(scheduler_task, 1U, eSetBits);
            continue;
        }

        const JobResult terminalResult = retry ? JobResult{"scheduler-slot-lost", false} :
            result.retryable && !result.error[0] ? JobResult{"retry-exhausted", false} : result;
        const JobTerminal terminal = terminalResult.error[0] ? JobTerminal::Failed : JobTerminal::Succeeded;
        if (registration && registration->completion)
            registration->completion(selectedJob, terminal, terminalResult, registration->context);

        // Keep the slot reserved until the completion hook returns. This stops
        // duplicate IDs from being resubmitted while domain state is finalized.
        if (xSemaphoreTake(scheduler_mutex, portMAX_DELAY) == pdTRUE) {
            Slot &slot = slots[selected];
            if (slot.phase == policy::SlotPhase::Running && slot.job.id == selectedJob.id) {
                slot.phase = policy::release_running(slot.phase);
                slot.sequence = 0;
                slot.queuedAtUs = 0;
                slot.job = Job{};
            }
            xSemaphoreGive(scheduler_mutex);
        }

        ESP_LOGI(TAG, "Job finished: kind=%u id=%lu result=%s attempts=%u",
                 static_cast<unsigned>(selectedJob.kind), static_cast<unsigned long>(selectedJob.id),
                 terminalResult.error[0] ? terminalResult.error : "ok",
                 static_cast<unsigned>(selectedJob.attempt + 1));
    }
}

}  // namespace

esp_err_t init() {
    if (initialized) return ESP_OK;
    scheduler_mutex = xSemaphoreCreateMutex();
    if (!scheduler_mutex) return ESP_ERR_NO_MEM;
    tls_session_mutex = xSemaphoreCreateMutex();
    if (!tls_session_mutex) {
        vSemaphoreDelete(scheduler_mutex);
        scheduler_mutex = nullptr;
        return ESP_ERR_NO_MEM;
    }
    initialized = true;
    return ESP_OK;
}

esp_err_t register_handler(JobKind kind, JobHandler handler, JobCompletion completion, void *context) {
    if (!initialized || started || !handler || !completion) return ESP_ERR_INVALID_STATE;
    for (auto &item : handlers) {
        if (item.handler && item.kind == kind) return ESP_ERR_INVALID_STATE;
        if (!item.handler) {
            item = HandlerRegistration{kind, handler, completion, context};
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t start() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (started) return ESP_OK;
    if (xTaskCreate(scheduler_task_main, "network-scheduler", TASK_STACK_BYTES, nullptr,
                    TASK_PRIORITY, &scheduler_task) != pdPASS) return ESP_ERR_NO_MEM;
    started = true;
    ESP_LOGI(TAG, "Bounded outbound request scheduler started: queue=%u stack_bytes=%u",
             static_cast<unsigned>(MAX_PENDING_JOBS), static_cast<unsigned>(TASK_STACK_BYTES));
    return ESP_OK;
}

esp_err_t submit(const Job &job) {
    if (!initialized || !started || job.id == 0 || job.payloadLength > JOB_PAYLOAD_BYTES ||
        job.maxAttempts == 0 || job.maxAttempts > 3 ||
        static_cast<uint8_t>(job.priority) < static_cast<uint8_t>(JobPriority::Background) ||
        static_cast<uint8_t>(job.priority) > static_cast<uint8_t>(JobPriority::Interactive) ||
        !find_handler(job.kind)) return ESP_ERR_INVALID_ARG;
    const int64_t submittedAtUs = esp_timer_get_time();
    if (job.deadlineUs <= submittedAtUs) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(scheduler_mutex, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    size_t freeIndex = MAX_PENDING_JOBS;
    for (size_t index = 0; index < MAX_PENDING_JOBS; ++index) {
        if (policy::reserved(slots[index].phase) && slots[index].job.kind == job.kind &&
            slots[index].job.id == job.id) {
            xSemaphoreGive(scheduler_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        if (slots[index].phase == policy::SlotPhase::Free && freeIndex == MAX_PENDING_JOBS) freeIndex = index;
    }
    if (freeIndex == MAX_PENDING_JOBS) {
        xSemaphoreGive(scheduler_mutex);
        return ESP_ERR_NO_MEM;
    }
    Slot &slot = slots[freeIndex];
    slot.phase = policy::SlotPhase::Queued;
    slot.sequence = next_sequence++;
    slot.queuedAtUs = submittedAtUs;
    slot.job = job;
    slot.job.attempt = 0;
    slot.job.notBeforeUs = submittedAtUs;
    xSemaphoreGive(scheduler_mutex);
    xTaskNotify(scheduler_task, 1U, eSetBits);
    return ESP_OK;
}

esp_err_t cancel(JobKind kind, uint32_t id) {
    if (!initialized || !started || id == 0) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(scheduler_mutex, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    Job cancelledJob{};
    HandlerRegistration completion{};
    bool found = false;
    for (auto &slot : slots) {
        if (slot.phase == policy::SlotPhase::Free || slot.job.kind != kind || slot.job.id != id) continue;
        if (slot.phase == policy::SlotPhase::Running) {
            xSemaphoreGive(scheduler_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        const HandlerRegistration *registration = find_handler(kind);
        if (!registration || !registration->completion) {
            xSemaphoreGive(scheduler_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        slot.phase = policy::claim_queued(slot.phase);
        cancelledJob = slot.job;
        completion = *registration;
        found = true;
        break;
    }
    xSemaphoreGive(scheduler_mutex);
    if (!found) return ESP_ERR_NOT_FOUND;

    const JobResult cancelledResult{"cancelled", false};
    completion.completion(cancelledJob, JobTerminal::Cancelled, cancelledResult, completion.context);
    ESP_LOGI(TAG, "Job cancelled: kind=%u id=%lu", static_cast<unsigned>(kind),
             static_cast<unsigned long>(id));

    if (xSemaphoreTake(scheduler_mutex, portMAX_DELAY) == pdTRUE) {
        for (auto &slot : slots) {
            if (slot.phase != policy::SlotPhase::Running || slot.job.kind != kind || slot.job.id != id) continue;
            slot.phase = policy::release_running(slot.phase);
            slot.sequence = 0;
            slot.queuedAtUs = 0;
            slot.job = Job{};
            break;
        }
        xSemaphoreGive(scheduler_mutex);
    }
    xTaskNotify(scheduler_task, 1U, eSetBits);
    return ESP_OK;
}

namespace {

bool try_acquire_tls_session() {
    if (!tls_session_mutex || tls_security_interlock.load(std::memory_order_acquire) ||
        xSemaphoreTake(tls_session_mutex, 0) != pdTRUE) return false;
    if (tls_security_interlock.load(std::memory_order_acquire)) {
        xSemaphoreGive(tls_session_mutex);
        return false;
    }
    return true;
}

esp_err_t acquire_tls_session(uint32_t timeout_ms) {
    if (!tls_session_mutex) return ESP_ERR_INVALID_STATE;
    if (timeout_ms == 0) return try_acquire_tls_session() ? ESP_OK : ESP_ERR_TIMEOUT;
    const int64_t deadline_us = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
    bool registered_waiter = false;
    const auto unregister_waiter = [&]() {
        if (registered_waiter) {
            tls_session_waiters.fetch_sub(1, std::memory_order_release);
            registered_waiter = false;
        }
    };
    for (;;) {
        // Check before AND after acquisition: a delayed wakeup must not obtain
        // a transport lease after its caller's wait budget has expired.
        if (esp_timer_get_time() >= deadline_us) {
            unregister_waiter();
            return ESP_ERR_TIMEOUT;
        }
        if (try_acquire_tls_session()) {
            unregister_waiter();
            if (esp_timer_get_time() < deadline_us) return ESP_OK;
            (void)xSemaphoreGive(tls_session_mutex);
            return ESP_ERR_TIMEOUT;
        }
        if (!registered_waiter) {
            tls_session_waiters.fetch_add(1, std::memory_order_release);
            registered_waiter = true;
        }
        const uint32_t remaining_ms = policy::remaining_timeout_ms(
            deadline_us, esp_timer_get_time(), 20);
        if (!remaining_ms) {
            unregister_waiter();
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(remaining_ms)));
    }
}

void release_tls_session() {
    if (tls_session_mutex) (void)xSemaphoreGive(tls_session_mutex);
}

}  // namespace

esp_err_t TlsSessionLease::acquire(uint32_t timeout_ms) {
    if (held_) return ESP_ERR_INVALID_STATE;
    const esp_err_t result = acquire_tls_session(timeout_ms);
    held_ = result == ESP_OK;
    return result;
}

esp_err_t TlsSessionLease::try_acquire() {
    if (held_) return ESP_ERR_INVALID_STATE;
    if (!try_acquire_tls_session()) return ESP_ERR_TIMEOUT;
    held_ = true;
    return ESP_OK;
}

void TlsSessionLease::release() {
    if (!held_) return;
    held_ = false;
    release_tls_session();
}

ScopedTlsSessionLease::~ScopedTlsSessionLease() {
    release();
}

esp_err_t ScopedTlsSessionLease::acquire(uint32_t timeout_ms) {
    return lease_.acquire(timeout_ms);
}

esp_err_t ScopedTlsSessionLease::try_acquire() {
    return lease_.try_acquire();
}

void ScopedTlsSessionLease::release() {
    lease_.release();
}

void set_tls_security_interlock(bool pending) {
    tls_security_interlock.store(pending, std::memory_order_release);
}

uint32_t waiting_tls_session_count() {
    return tls_session_waiters.load(std::memory_order_acquire);
}

void notify_link_changed() {
    if (scheduler_task) xTaskNotify(scheduler_task, 1U, eSetBits);
}

void notify_time_synced() {
    if (scheduler_task) xTaskNotify(scheduler_task, 1U, eSetBits);
}

}  // namespace network
