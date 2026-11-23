#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "component_storage_policy.hpp"
#include "esp_timer.h"
#include "fault_injection.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"

namespace component {

// All component settings use this one serialized NVS writer. No NVS operation
// may run inside a critical section or the cooperative component scheduler.
esp_err_t settings_writer_enter();
void settings_writer_exit();
esp_err_t settings_storage_init();
using SettingsWorkCallback = esp_err_t (*)(void *context);
using SettingsWorkCompletionCallback = void (*)(void *context, esp_err_t result);
// Bounded shared owner for persistence work requested by cooperative runtime jobs.
// One pending item per owner is retained; a newer request coalesces the older one.
esp_err_t settings_work_submit(const void *owner, SettingsWorkCallback callback, void *context);
// Variant for one-shot operations that must publish an explicit terminal result.
// The completion callback runs after the work callback has returned.
esp_err_t settings_work_submit_with_completion(const void *owner, SettingsWorkCallback callback,
                                               SettingsWorkCompletionCallback completion,
                                               void *context);
esp_err_t settings_blob_size(const char *key, size_t &size, bool &found);
esp_err_t settings_read_blob(const char *key, void *output, size_t size, bool &found);
esp_err_t settings_read_blob_bounded(const char *key, void *output, size_t capacity,
                                     size_t minimum_size, size_t &actual_size, bool &found);
esp_err_t settings_write_blob(const char *key, const void *input, size_t size);
// Manager-only opaque snapshots bypass the legacy 8 KiB transaction workspace
// limit while retaining the CSG1 envelope and common NVS writer lock. Buffers
// must be PSRAM-owned by the manager. Read reserves an envelope prefix in the
// provided buffer and returns the payload at buffer[0]. Write expects the
// payload at buffer + SETTINGS_MANAGER_ENVELOPE_BYTES and clears that prefix
// before returning. Neither API falls back to internal RAM.
constexpr size_t SETTINGS_MANAGER_ENVELOPE_BYTES = 12;
constexpr size_t SETTINGS_MANAGER_BLOB_MAX_BYTES = 24 * 1024;
esp_err_t settings_manager_read_blob_bounded(const char *key, uint8_t *buffer,
                                             size_t buffer_capacity,
                                             size_t minimum_size, size_t maximum_size,
                                             size_t &actual_size, bool &found);
esp_err_t settings_manager_write_blob(const char *key, uint8_t *buffer,
                                      size_t payload_size, size_t buffer_capacity);
void settings_report_invalid(const char *key, esp_err_t error);
using ActiveKind = storage_policy::ActiveKind;
esp_err_t active_workset_register(ActiveKind kind, size_t count);
esp_err_t active_workset_lock();
esp_err_t active_workset_admit_locked(ActiveKind kind, size_t next_count);
void active_workset_publish_locked(ActiveKind kind, size_t next_count);
void active_workset_unlock();
void *settings_blob_allocate(size_t size);
void settings_blob_free(void *memory);

constexpr size_t SETTINGS_WORKSPACE_CAPACITY = 8192;
constexpr int64_t SETTINGS_WORKSPACE_LEASE_US = 60LL * 1000000;
esp_err_t workspace_acquire(const void *owner, size_t required, uint32_t &generation, void *&memory);
esp_err_t workspace_access_begin(const void *owner, uint32_t generation, void *&memory);
void workspace_access_end(const void *owner, uint32_t generation);
void workspace_touch(const void *owner, uint32_t generation, int64_t now_us);
void workspace_release(const void *owner, uint32_t generation);
void workspace_clear_and_release(const void *owner, uint32_t generation);

template<class Persist>
esp_err_t active_workset_replace(ActiveKind kind, size_t next_count, Persist persist) {
    esp_err_t result = active_workset_lock();
    if (result != ESP_OK) return result;
    result = active_workset_admit_locked(kind, next_count);
    if (result == ESP_OK) {
        result = persist();
        if (result == ESP_OK) active_workset_publish_locked(kind, next_count);
    }
    active_workset_unlock();
    return result;
}

inline uint32_t next_revision(uint32_t value) { return value == UINT32_MAX ? 1 : value + 1; }

// Blob layouts remain owned by the adapter so existing on-flash schemas can be
// read without destructive migrations. The framework owns durability, locking,
// no-op write suppression, publication and revisions.
template<class Blob> class Settings {
    static_assert(std::is_trivially_copyable_v<Blob>);
    StaticSemaphore_t active_mutex_storage_{};
    SemaphoreHandle_t active_mutex_ = nullptr;
    Blob *active_ = nullptr;
    const char *key_ = nullptr;
    uint32_t revision_ = 1;
public:
    Settings() = default;
    Settings(const Settings &) = delete;
    Settings &operator=(const Settings &) = delete;
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    const void *fault_test_active_address() const { return active_; }
    void fault_test_reset() {
        if (active_) {
            std::memset(active_, 0, sizeof(Blob));
            active_->~Blob();
            settings_blob_free(active_);
            active_ = nullptr;
        }
        key_ = nullptr;
        revision_ = 1;
    }
#endif
    esp_err_t load(const char *key, esp_err_t (*validate)(const Blob &)) {
        if (!key || !validate || active_ || key_) return ESP_ERR_INVALID_ARG;
        if (!active_mutex_) active_mutex_ = xSemaphoreCreateMutexStatic(&active_mutex_storage_);
        if (!active_mutex_) return ESP_ERR_NO_MEM;
        void *memory = settings_blob_allocate(sizeof(Blob));
        if (!memory) return ESP_ERR_NO_MEM;
        auto *loaded = new (memory) Blob{};
        bool found = false;
        esp_err_t result = settings_read_blob(key, loaded, sizeof(Blob), found);
        if (result == ESP_OK && found) result = validate(*loaded);
        if (result == ESP_ERR_INVALID_SIZE || result == ESP_ERR_INVALID_STATE) {
            // Preserve the bad blob for recovery. A corrupt component setting
            // must not put the whole device into an endless boot/panic loop.
            settings_report_invalid(key, result);
            *loaded = Blob{};
            result = ESP_OK;
        }
        if (result != ESP_OK) {
            loaded->~Blob();
            settings_blob_free(loaded);
            return result;
        }
        active_ = loaded;
        key_ = key;
        return ESP_OK;
    }
    esp_err_t load_bounded(const char *key, size_t minimum_size,
                           esp_err_t (*validate)(const Blob &, size_t)) {
        if (!key || !validate || active_ || key_) return ESP_ERR_INVALID_ARG;
        if (!active_mutex_) active_mutex_ = xSemaphoreCreateMutexStatic(&active_mutex_storage_);
        if (!active_mutex_) return ESP_ERR_NO_MEM;
        void *memory = settings_blob_allocate(sizeof(Blob));
        if (!memory) return ESP_ERR_NO_MEM;
        auto *loaded = new (memory) Blob{};
        bool found = false;
        size_t actual_size = 0;
        esp_err_t result = settings_read_blob_bounded(
            key, loaded, sizeof(Blob), minimum_size, actual_size, found);
        if (result == ESP_OK && found) result = validate(*loaded, actual_size);
        if (result == ESP_ERR_INVALID_SIZE || result == ESP_ERR_INVALID_STATE) {
            settings_report_invalid(key, result);
            *loaded = Blob{};
            result = ESP_OK;
        }
        if (result != ESP_OK) {
            loaded->~Blob();
            settings_blob_free(loaded);
            return result;
        }
        active_ = loaded;
        key_ = key;
        return ESP_OK;
    }
    // Migration callback may normalize a valid legacy blob in PSRAM before it
    // becomes the active in-memory store. It must not write NVS during boot.
    esp_err_t load_bounded_migrating(const char *key, size_t minimum_size,
                                     esp_err_t (*migrate)(Blob &, size_t)) {
        if (!key || !migrate || active_ || key_) return ESP_ERR_INVALID_ARG;
        if (!active_mutex_) active_mutex_ = xSemaphoreCreateMutexStatic(&active_mutex_storage_);
        if (!active_mutex_) return ESP_ERR_NO_MEM;
        void *memory = settings_blob_allocate(sizeof(Blob));
        if (!memory) return ESP_ERR_NO_MEM;
        auto *loaded = new (memory) Blob{};
        bool found = false;
        size_t actual_size = 0;
        esp_err_t result = settings_read_blob_bounded(
            key, loaded, sizeof(Blob), minimum_size, actual_size, found);
        if (result == ESP_OK && found) result = migrate(*loaded, actual_size);
        if (result == ESP_ERR_INVALID_SIZE || result == ESP_ERR_INVALID_STATE) {
            settings_report_invalid(key, result);
            *loaded = Blob{};
            result = ESP_OK;
        }
        if (result != ESP_OK) {
            loaded->~Blob();
            settings_blob_free(loaded);
            return result;
        }
        active_ = loaded;
        key_ = key;
        return ESP_OK;
    }
    // Release an optional component's loaded settings after its last active
    // instance is removed. The static mutex remains available for a later load.
    esp_err_t unload() {
        if (!active_mutex_) return ESP_OK;
        if (xSemaphoreTake(active_mutex_, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
        if (active_) {
            std::memset(active_, 0, sizeof(Blob));
            settings_blob_free(active_);
            active_ = nullptr;
        }
        key_ = nullptr;
        revision_ = 1;
        xSemaphoreGive(active_mutex_);
        return ESP_OK;
    }
    template<class Reader> void read(Reader reader) {
        if (!active_mutex_ || xSemaphoreTake(active_mutex_, portMAX_DELAY) != pdTRUE) return;
        if (active_) reader(*active_, revision_); // body is PSRAM; lock does not disable cache or interrupts
        xSemaphoreGive(active_mutex_);
    }
    esp_err_t replace(const Blob &next, bool &changed, bool erase = false) {
        return replace(next, changed, erase, [](const Blob &, uint32_t) {});
    }
    template<class AfterPublish>
    esp_err_t replace(const Blob &next, bool &changed, bool erase, AfterPublish after_publish) {
        changed = false;
        if (!key_ || !active_ || !active_mutex_) return ESP_ERR_INVALID_STATE;
        esp_err_t result = settings_writer_enter();
        if (result != ESP_OK) return result;
        if (xSemaphoreTake(active_mutex_, pdMS_TO_TICKS(250)) != pdTRUE) {
            settings_writer_exit();
            ESP_LOGW("component-storage", "Settings %s active lock timed out", key_);
            return ESP_ERR_TIMEOUT;
        }
        const bool equal = std::memcmp(active_, &next, sizeof(Blob)) == 0;
        xSemaphoreGive(active_mutex_);
        if (!equal) {
            result = storage_policy::persist_then_publish(
                [&]() { return settings_write_blob(key_, erase ? nullptr : &next, sizeof(Blob)); },
                [&]() {
                    (void)xSemaphoreTake(active_mutex_, portMAX_DELAY);
                    std::memcpy(active_, &next, sizeof(Blob));
                    revision_ = next_revision(revision_);
                    after_publish(*active_, revision_);
                    xSemaphoreGive(active_mutex_);
                    changed = true;
                });
        }
        settings_writer_exit();
        return result;
    }
    template<class AfterPublish>
    esp_err_t replace_bounded(const Blob &next, size_t persisted_size, bool &changed,
                              bool erase, AfterPublish after_publish) {
        changed = false;
        if ((!erase && (persisted_size == 0 || persisted_size > sizeof(Blob))) ||
            (erase && persisted_size != 0)) return ESP_ERR_INVALID_SIZE;
        if (!key_ || !active_ || !active_mutex_) return ESP_ERR_INVALID_STATE;
        esp_err_t result = settings_writer_enter();
        if (result != ESP_OK) return result;
        if (xSemaphoreTake(active_mutex_, pdMS_TO_TICKS(250)) != pdTRUE) {
            settings_writer_exit();
            ESP_LOGW("component-storage", "Settings %s active lock timed out", key_);
            return ESP_ERR_TIMEOUT;
        }
        const bool equal = std::memcmp(active_, &next, sizeof(Blob)) == 0;
        xSemaphoreGive(active_mutex_);
        if (!equal) {
            result = storage_policy::persist_then_publish(
                [&]() { return settings_write_blob(key_, erase ? nullptr : &next, persisted_size); },
                [&]() {
                    (void)xSemaphoreTake(active_mutex_, portMAX_DELAY);
                    std::memcpy(active_, &next, sizeof(Blob));
                    revision_ = next_revision(revision_);
                    after_publish(*active_, revision_);
                    xSemaphoreGive(active_mutex_);
                    changed = true;
                });
        }
        settings_writer_exit();
        return result;
    }
};

// Fixed-size replace transaction shared by all multi-instance components.
// No candidate can be mutated while its persist callback is running.
template<class Record, size_t Capacity, class Blob> class ReplaceTransaction {
    static_assert(Capacity > 0 && std::is_trivially_copyable_v<Record> && std::is_trivially_copyable_v<Blob>);
    static constexpr size_t STAGED_BYTES = Capacity * sizeof(Record);
    static constexpr size_t BLOB_OFFSET = ((STAGED_BYTES + alignof(Blob) - 1) / alignof(Blob)) * alignof(Blob);
    static constexpr size_t REQUIRED_WORKSPACE_BYTES = BLOB_OFFSET + sizeof(Blob);
    static_assert(REQUIRED_WORKSPACE_BYTES <= SETTINGS_WORKSPACE_CAPACITY,
                  "Component settings transaction exceeds the shared PSRAM workspace");
    StaticSemaphore_t transaction_mutex_storage_{};
    SemaphoreHandle_t transaction_mutex_ = xSemaphoreCreateMutexStatic(&transaction_mutex_storage_);
    uint32_t workspace_generation_ = 0;
    Record *staged_ = nullptr;
    Blob *persist_ = nullptr;
    size_t count_ = 0;
    bool staging_ = false;
    bool committing_ = false;
    int64_t touched_us_ = 0;
    static constexpr int64_t LEASE_US = SETTINGS_WORKSPACE_LEASE_US;

    esp_err_t lock() {
        if (!transaction_mutex_) return ESP_ERR_NO_MEM;
        return xSemaphoreTake(transaction_mutex_, pdMS_TO_TICKS(250)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
    }
    void unlock() { xSemaphoreGive(transaction_mutex_); }
    void clear_local_state() {
        staged_ = nullptr;
        persist_ = nullptr;
        workspace_generation_ = 0;
        count_ = 0;
        staging_ = false;
        committing_ = false;
        touched_us_ = 0;
    }
public:
    ReplaceTransaction() = default;
    ReplaceTransaction(const ReplaceTransaction &) = delete;
    ReplaceTransaction &operator=(const ReplaceTransaction &) = delete;

    esp_err_t begin() {
        esp_err_t result = lock();
        if (result != ESP_OK) return result;
        const int64_t now = esp_timer_get_time();
        if (committing_ || (staging_ && esp_timer_get_time() - touched_us_ < LEASE_US)) {
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        if (staging_) {
            workspace_clear_and_release(this, workspace_generation_);
            clear_local_state();
        }
        void *memory = nullptr;
        uint32_t generation = 0;
        result = workspace_acquire(this, REQUIRED_WORKSPACE_BYTES, generation, memory);
        if (result != ESP_OK) {
            unlock();
            return result;
        }
        result = workspace_access_begin(this, generation, memory);
        if (result != ESP_OK) {
            workspace_release(this, generation);
            unlock();
            return result;
        }
        std::memset(memory, 0, SETTINGS_WORKSPACE_CAPACITY);
        staged_ = static_cast<Record *>(memory);
        persist_ = reinterpret_cast<Blob *>(static_cast<uint8_t *>(memory) + BLOB_OFFSET);
        workspace_access_end(this, generation);
        workspace_touch(this, generation, now);
        workspace_generation_ = generation;
        count_ = 0;
        staging_ = true;
        touched_us_ = now;
        unlock();
        return ESP_OK;
    }
    esp_err_t put(const Record &record, const char *(*id)(const Record &)) {
        esp_err_t result = lock();
        if (result != ESP_OK) return result;
        const int64_t now = esp_timer_get_time();
        if (!staging_ || committing_ || esp_timer_get_time() - touched_us_ >= LEASE_US) {
            if (staging_ && !committing_) {
                workspace_clear_and_release(this, workspace_generation_);
                clear_local_state();
            }
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        void *memory = nullptr;
        result = workspace_access_begin(this, workspace_generation_, memory);
        if (result != ESP_OK) {
            workspace_clear_and_release(this, workspace_generation_);
            clear_local_state();
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        staged_ = static_cast<Record *>(memory);
        size_t target = 0;
        while (target < count_ && std::strcmp(id(staged_[target]), id(record)) != 0) ++target;
        if (target == Capacity) {
            workspace_access_end(this, workspace_generation_);
            unlock();
            return ESP_ERR_NO_MEM;
        }
        staged_[target] = record;
        if (target == count_) ++count_;
        workspace_access_end(this, workspace_generation_);
        workspace_touch(this, workspace_generation_, now);
        touched_us_ = now;
        unlock();
        return ESP_OK;
    }
    template<class Mutator>
    esp_err_t update(const char *target_id, const char *(*id)(const Record &), Mutator mutate) {
        if (!target_id || !*target_id || !id) return ESP_ERR_INVALID_ARG;
        esp_err_t result = lock();
        if (result != ESP_OK) return result;
        const int64_t now = esp_timer_get_time();
        if (!staging_ || committing_ || now - touched_us_ >= LEASE_US) {
            if (staging_ && !committing_) {
                workspace_clear_and_release(this, workspace_generation_);
                clear_local_state();
            }
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        void *memory = nullptr;
        result = workspace_access_begin(this, workspace_generation_, memory);
        if (result != ESP_OK) {
            workspace_clear_and_release(this, workspace_generation_);
            clear_local_state();
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        staged_ = static_cast<Record *>(memory);
        size_t target = 0;
        while (target < count_ && std::strcmp(id(staged_[target]), target_id) != 0) ++target;
        if (target == count_) result = ESP_ERR_NOT_FOUND;
        else if (!mutate(staged_[target])) result = ESP_ERR_INVALID_ARG;
        workspace_access_end(this, workspace_generation_);
        if (result == ESP_OK) {
            workspace_touch(this, workspace_generation_, now);
            touched_us_ = now;
        }
        unlock();
        return result;
    }
    size_t size() {
        if (lock() != ESP_OK) return 0;
        const size_t result = staging_ && !committing_ &&
            esp_timer_get_time() - touched_us_ < LEASE_US ? count_ : 0;
        unlock();
        return result;
    }
    template<class Commit> esp_err_t commit(Commit callback) {
        esp_err_t result = lock();
        if (result != ESP_OK) return result;
        if (!staging_ || committing_ || esp_timer_get_time() - touched_us_ >= LEASE_US) {
            if (staging_ && !committing_) {
                workspace_clear_and_release(this, workspace_generation_);
                clear_local_state();
            }
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        void *memory = nullptr;
        result = workspace_access_begin(this, workspace_generation_, memory);
        if (result != ESP_OK) {
            workspace_clear_and_release(this, workspace_generation_);
            clear_local_state();
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
        staged_ = static_cast<Record *>(memory);
        persist_ = reinterpret_cast<Blob *>(static_cast<uint8_t *>(memory) + BLOB_OFFSET);
        committing_ = true;
        staging_ = false;
        const size_t count = count_;
        // Commit adapters populate the complete trivially-copyable blob. Avoid
        // materializing a large aggregate temporary on constrained Xtensa GCC.
        std::memset(persist_, 0, sizeof(Blob));
        result = callback(staged_, count, *persist_);
        workspace_access_end(this, workspace_generation_);
        workspace_clear_and_release(this, workspace_generation_);
        clear_local_state();
        unlock();
        return result;
    }
    void abort() {
        if (lock() != ESP_OK) return;
        if (staging_ && !committing_) {
            workspace_clear_and_release(this, workspace_generation_);
            clear_local_state();
        }
        unlock();
    }
};

namespace detail {
struct StorageBlobFootprintProbe { uint8_t bytes[4096]; };
struct StorageRecordFootprintProbe { uint8_t bytes[64]; };
static_assert(sizeof(Settings<StorageBlobFootprintProbe>) <= 256,
              "Settings must not embed the active configuration blob");
static_assert(sizeof(ReplaceTransaction<StorageRecordFootprintProbe, 18, StorageBlobFootprintProbe>) <= 256,
              "ReplaceTransaction must not embed staged and candidate arrays");
} // namespace detail

enum class Source : uint8_t { None, SystemTime, Http, Mqtt };
struct DataMeta {
    uint32_t config_revision = 0;
    uint32_t sequence = 0;
    int64_t observed_us = 0; // monotonic reception time, not the time a reader copied it
    int64_t expires_us = 0;
    Source source = Source::None;
    bool valid = false;
    bool stale = false;
    char error[40]{};
};

// One normalized latest value per slot. Bodies and metadata live in PSRAM;
// the bounded control mutex stays internal. Producers merge fields without
// allocating. Errors retain the last value; revisions reject old results.
template<class Data, size_t Capacity> class DataBuffer {
    static_assert(Capacity > 0 && std::is_trivially_copyable_v<Data>);
    struct Entry { Data value{}; DataMeta meta{}; };
    static_assert(std::is_trivially_destructible_v<Entry>);
    StaticSemaphore_t mutex_storage_{};
    SemaphoreHandle_t mutex_ = nullptr;
    Entry *entries_ = nullptr;

    bool take() const {
        return entries_ && mutex_ && xSemaphoreTake(mutex_, portMAX_DELAY) == pdTRUE;
    }
    void give() const { xSemaphoreGive(mutex_); }
public:
    DataBuffer() = default;
    DataBuffer(const DataBuffer &) = delete;
    DataBuffer &operator=(const DataBuffer &) = delete;

    // Optional adapters serialize lifecycle with their update owner. No producer
    // or reader may run concurrently with init/release.
    void release() {
        if (!entries_) return;
        (void)xSemaphoreTake(mutex_, portMAX_DELAY);
        std::memset(entries_, 0, sizeof(Entry) * Capacity);
        heap_caps_free(entries_);
        entries_ = nullptr;
        xSemaphoreGive(mutex_);
    }
    void relocate(size_t from, size_t to) {
        if (from >= Capacity || to >= Capacity || !take()) return;
        entries_[to] = entries_[from];
        give();
    }

    // Call during component initialization, before its producers or readers start.
    // Snapshot bodies and metadata live in PSRAM; only the mutex control block stays internal.
    esp_err_t init() {
        if (entries_) return ESP_OK;
        if (!mutex_) {
            mutex_ = xSemaphoreCreateMutexStatic(&mutex_storage_);
            if (!mutex_) return ESP_ERR_NO_MEM;
        }
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
        if (fault_injection::consume_snapshot_allocation_failure()) return ESP_ERR_NO_MEM;
#endif
        auto *storage = static_cast<Entry *>(heap_caps_malloc(
            sizeof(Entry) * Capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!storage) return ESP_ERR_NO_MEM;
        for (size_t index = 0; index < Capacity; ++index) new (&storage[index]) Entry{};
        entries_ = storage;
        return ESP_OK;
    }

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    const void *fault_test_storage_address() const { return entries_; }
    static constexpr size_t fault_test_storage_bytes() { return sizeof(Entry) * Capacity; }
#endif

    void reset(size_t index, uint32_t revision) {
        if (index >= Capacity || !take()) return;
        entries_[index] = Entry{};
        entries_[index].meta.config_revision = revision;
        give();
    }
    bool rebind_revision(size_t index, uint32_t expected_revision, uint32_t next_revision_value) {
        if (index >= Capacity || expected_revision == 0 || next_revision_value == 0 || !take()) return false;
        auto &entry = entries_[index];
        const bool accepted = entry.meta.config_revision == expected_revision;
        if (accepted && expected_revision != next_revision_value) {
            entry.meta.config_revision = next_revision_value;
            entry.meta.sequence = next_revision(entry.meta.sequence);
        }
        give();
        return accepted;
    }
    template<class Mutator> bool edit(size_t index, uint32_t revision, Mutator mutate) {
        if (index >= Capacity || revision == 0 || !take()) return false;
        auto &entry = entries_[index];
        const bool accepted = entry.meta.config_revision == revision;
        if (accepted) {
            bool changed = true;
            if constexpr (std::is_void_v<std::invoke_result_t<Mutator, Data &, DataMeta &>>)
                mutate(entry.value, entry.meta);
            else changed = mutate(entry.value, entry.meta);
            if (changed) entry.meta.sequence = next_revision(entry.meta.sequence);
        } // No I/O; bounded field updates only.
        give();
        return accepted;
    }
    bool publish(size_t index, uint32_t revision, const Data &value, Source source,
                 int64_t observed_us, int64_t ttl_us) {
        bool published = false;
        edit(index, revision, [&](Data &data, DataMeta &meta) {
            if (observed_us < meta.observed_us) return false;
            data = value;
            mark_observed(meta, source, observed_us, ttl_us);
            published = true;
            return true;
        });
        return published;
    }
    static void mark_observed(DataMeta &meta, Source source, int64_t now, int64_t ttl_us) {
        if (now > meta.observed_us) meta.observed_us = now;
        meta.expires_us = ttl_us > 0 && meta.observed_us <= INT64_MAX - ttl_us
            ? meta.observed_us + ttl_us : 0;
        meta.source = source;
        meta.valid = true;
        meta.stale = false;
        meta.error[0] = '\0';
    }
    void fail(size_t index, uint32_t revision, const char *error) {
        edit(index, revision, [&](Data &, DataMeta &meta) {
            const bool changed = !meta.stale || std::strncmp(meta.error, error ? error : "unknown", sizeof(meta.error)) != 0;
            meta.stale = true;
            std::strncpy(meta.error, error ? error : "unknown", sizeof(meta.error) - 1);
            meta.error[sizeof(meta.error) - 1] = '\0';
            return changed;
        });
    }
    bool copy(size_t index, uint32_t revision, Data &value, DataMeta &meta) {
        if (index >= Capacity || revision == 0 || !take()) {
            value.~Data();
            new (&value) Data{};
            meta = DataMeta{};
            return false;
        }
        const auto &entry = entries_[index];
        const bool accepted = entry.meta.config_revision == revision;
        if (accepted) {
            value = entry.value;
            meta = entry.meta;
        } else {
            value.~Data();
            new (&value) Data{};
            meta = DataMeta{};
        }
        give();
        if (meta.valid && meta.expires_us && esp_timer_get_time() >= meta.expires_us) meta.stale = true;
        return accepted;
    }
};
} // namespace component
