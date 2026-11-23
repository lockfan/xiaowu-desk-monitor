#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "esp_err.h"

namespace network {

constexpr size_t JOB_PAYLOAD_BYTES = 256;

enum class JobKind : uint8_t {
    QWeatherCityLookup = 1,
    QWeatherWeatherRefresh = 2,
    CodexUsagePreview = 3,
    CodexUsagePoll = 4,
    AgendaTodayPoll = 5,
    GmailUnreadPoll = 6,
    Socks5ProxyProbe = 8,
};

enum class JobPriority : uint8_t {
    Background = 1,
    Normal = 2,
    Interactive = 3,
};

// Queued jobs gain one effective priority level per 15 seconds, capped at
// Interactive. A retry starts a new aging interval after its backoff expires.

struct Job {
    uint32_t id = 0;
    JobKind kind = JobKind::QWeatherCityLookup;
    JobPriority priority = JobPriority::Normal;
    uint8_t attempt = 0;
    uint8_t maxAttempts = 1;
    bool requiresTimeSync = false;
    uint16_t retryDelayMs = 0;
    uint16_t payloadLength = 0;
    int64_t notBeforeUs = 0;
    int64_t deadlineUs = 0;
    uint8_t payload[JOB_PAYLOAD_BYTES]{};
};

struct JobResult {
    char error[40]{};
    bool retryable = false;

    JobResult() = default;
    JobResult(const char *message, bool canRetry = false) : retryable(canRetry) {
        if (message) {
            std::strncpy(error, message, sizeof(error) - 1);
            error[sizeof(error) - 1] = '\0';
        }
    }
};

enum class JobTerminal : uint8_t {
    Succeeded,
    Failed,
    Cancelled,
};

// Handlers run on the one bounded network worker. A prerequisite error means
// the job expired while waiting for Wi-Fi or synchronized system time.
using JobHandler = JobResult (*)(const Job &, const char *prerequisiteError, void *context);
// Called exactly once after a submitted job succeeds, reaches a terminal
// failure, or is cancelled while queued. Runs outside the scheduler mutex;
// retries do not finalize and the job ID stays reserved until this returns.
using JobCompletion = void (*)(const Job &, JobTerminal, const JobResult &, void *context);

esp_err_t init();
esp_err_t register_handler(JobKind kind, JobHandler handler, JobCompletion completion, void *context);
esp_err_t start();
esp_err_t submit(const Job &job);
// Finalizes and removes a queued job. A job already running cannot be canceled.
esp_err_t cancel(JobKind kind, uint32_t id);
// Serialize TLS transports because both mbedTLS sessions consume scarce
// internal RAM even when PSRAM is available.
class TlsSessionLease final {
public:
    TlsSessionLease() = default;
    TlsSessionLease(const TlsSessionLease &) = delete;
    TlsSessionLease &operator=(const TlsSessionLease &) = delete;

    esp_err_t acquire(uint32_t timeout_ms);
    esp_err_t try_acquire();
    void release();
    bool held() const { return held_; }

private:
    bool held_ = false;
};

class ScopedTlsSessionLease final {
public:
    ScopedTlsSessionLease() = default;
    ~ScopedTlsSessionLease();
    ScopedTlsSessionLease(const ScopedTlsSessionLease &) = delete;
    ScopedTlsSessionLease &operator=(const ScopedTlsSessionLease &) = delete;

    esp_err_t acquire(uint32_t timeout_ms);
    esp_err_t try_acquire();
    void release();
    bool held() const { return lease_.held(); }

private:
    TlsSessionLease lease_{};
};

void set_tls_security_interlock(bool pending);
// Bounded network owners waiting on the exclusive TLS-session lease.
uint32_t waiting_tls_session_count();
void notify_link_changed();
void notify_time_synced();

}  // namespace network
