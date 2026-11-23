#include "countdown_component.hpp"
#include "bounded_text.hpp"
#include "fault_injection.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <type_traits>
#include <climits>
#include "cJSON.h"
#include "component_config_manager.hpp"
#include "component_runtime.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "time_service.hpp"
#include "wifi_provisioning/manager.h"

namespace {
constexpr char TAG[] = "countdown";
constexpr char NVS_KEY[] = "countdown_v1";
constexpr uint32_t STORE_MAGIC = 0x43444E31; // CDN1
constexpr uint8_t STORE_VERSION = 1;
constexpr uint32_t UNSYNCED_RETRY_MS = 60000;
constexpr int64_t DAY_SECONDS = 86400;
constexpr int64_t DAY_MICROSECONDS = DAY_SECONDS * 1000000LL;
constexpr char DEVICE_TIME_ZONE[] = "Asia/Shanghai";

struct StoredCountdown {
    CountdownConfig config{};
    uint8_t used = 0;
    uint8_t reserved[7]{};
};
struct CountdownStore {
    uint32_t magic = STORE_MAGIC;
    uint8_t version = STORE_VERSION;
    uint8_t count = 0;
    uint16_t reserved = 0;
    StoredCountdown records[COUNTDOWN_MAX_INSTANCES]{};
};
constexpr size_t persisted_store_size(const CountdownStore &store) {
    return offsetof(CountdownStore, records) + static_cast<size_t>(store.count) * sizeof(StoredCountdown);
}
static_assert(std::is_trivially_copyable_v<CountdownStore>);
static_assert(sizeof(CountdownStore) == 3356,
              "countdown_v1 persisted store size changed; review schema and resource budget");

component::Settings<CountdownStore> settings;
component::ReplaceTransaction<StoredCountdown, COUNTDOWN_MAX_INSTANCES, CountdownStore> transaction;
component::DataBuffer<CountdownSnapshot, COUNTDOWN_MAX_INSTANCES> latest_data;
bool initialized = false;

struct CountdownConfigScratch {
    CountdownConfig *configs = nullptr;
    uint32_t *revisions = nullptr;
    StaticSemaphore_t mutex_storage{};
    SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    bool init() const { return mutex != nullptr; }
    bool ensure() {
        if (!configs) configs = static_cast<CountdownConfig *>(heap_caps_calloc(
            COUNTDOWN_MAX_INSTANCES, sizeof(CountdownConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!revisions) revisions = static_cast<uint32_t *>(heap_caps_calloc(
            COUNTDOWN_MAX_INSTANCES, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (ready()) return true;
        release();
        return false;
    }
    bool ready() const { return configs && revisions; }
    void release() {
        if (configs) { std::memset(configs, 0, sizeof(CountdownConfig) * COUNTDOWN_MAX_INSTANCES); heap_caps_free(configs); configs = nullptr; }
        if (revisions) { std::memset(revisions, 0, sizeof(uint32_t) * COUNTDOWN_MAX_INSTANCES); heap_caps_free(revisions); revisions = nullptr; }
    }
    bool lock(TickType_t timeout = portMAX_DELAY) { return mutex && xSemaphoreTake(mutex, timeout) == pdTRUE; }
    void unlock() { if (mutex) xSemaphoreGive(mutex); }
};
CountdownConfigScratch countdown_config_scratch{};
struct CountdownConfigScratchLease {
    CountdownConfigScratch &scratch = countdown_config_scratch;
    bool held = scratch.lock();
    ~CountdownConfigScratchLease() { if (held) scratch.unlock(); }
    explicit operator bool() const { return held; }
};

esp_err_t copy_manager_configs(CountdownConfigScratch &scratch, size_t &count) {
    esp_err_t result = ESP_OK;
    count = 0;
    if (!scratch.ready()) {
        result = component_config::copy_countdown_configs(nullptr, nullptr, 0, count);
        if (result != ESP_OK || count == 0) return result;
        if (count > COUNTDOWN_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
        if (!scratch.ensure()) return ESP_ERR_NO_MEM;
    }
    result = component_config::copy_countdown_configs(scratch.configs, scratch.revisions,
        COUNTDOWN_MAX_INSTANCES, count);
    if (result == ESP_OK && count == 0) scratch.release();
    return result;
}

bool valid_id(const char *value, size_t limit) {
    if (!value || !*value || std::strlen(value) > limit) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
        if (!(std::isalnum(*p) || *p == '_' || *p == '-')) return false;
    return true;
}

int64_t days_from_civil(int year, unsigned month, unsigned day) {
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned month_prime = month > 2 ? month - 3 : month + 9;
    const unsigned day_of_year = (153 * month_prime + 2) / 5 + day - 1;
    const unsigned day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(day_of_era) - 719468;
}

void civil_from_days(int64_t ordinal, int &year, unsigned &month, unsigned &day) {
    ordinal += 719468;
    const int64_t era = (ordinal >= 0 ? ordinal : ordinal - 146096) / 146097;
    const unsigned day_of_era = static_cast<unsigned>(ordinal - era * 146097);
    const unsigned year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    year = static_cast<int>(year_of_era) + static_cast<int>(era * 400);
    const unsigned day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const unsigned month_prime = (5 * day_of_year + 2) / 153;
    day = day_of_year - (153 * month_prime + 2) / 5 + 1;
    month = month_prime < 10 ? month_prime + 3 : month_prime - 9;
    year += month <= 2;
}

bool leap_year(int year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

bool parse_date(const char *value, int &year, unsigned &month, unsigned &day, int64_t &ordinal) {
    if (!value || std::strlen(value) != 10 || value[4] != '-' || value[7] != '-') return false;
    for (size_t i = 0; i < 10; ++i) if (i != 4 && i != 7 && (value[i] < '0' || value[i] > '9')) return false;
    year = (value[0]-'0')*1000 + (value[1]-'0')*100 + (value[2]-'0')*10 + (value[3]-'0');
    month = static_cast<unsigned>((value[5]-'0')*10 + (value[6]-'0'));
    day = static_cast<unsigned>((value[8]-'0')*10 + (value[9]-'0'));
    if (year < 1900 || year > 9999 || month < 1 || month > 12 || day < 1) return false;
    static constexpr unsigned MONTH_DAYS[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const unsigned limit = MONTH_DAYS[month - 1] + ((month == 2 && leap_year(year)) ? 1U : 0U);
    if (day > limit) return false;
    ordinal = days_from_civil(year, month, day);
    return true;
}

bool valid_config(const CountdownConfig &config) {
    if (!std::memchr(config.id, '\0', sizeof(config.id)) || !valid_id(config.id, COUNTDOWN_ID_MAX_BYTES) ||
        !std::memchr(config.name, '\0', sizeof(config.name)) || !*config.name || std::strlen(config.name) > 48 ||
        !std::memchr(config.date, '\0', sizeof(config.date)) ||
        !std::memchr(config.start_date, '\0', sizeof(config.start_date)) ||
        !std::memchr(config.preset_id, '\0', sizeof(config.preset_id)) ||
        !std::memchr(config.icon_id, '\0', sizeof(config.icon_id))) return false;
    int year = 0; unsigned month = 0, day = 0; int64_t ordinal = 0;
    if (!parse_date(config.date, year, month, day, ordinal) ||
        !parse_date(config.start_date, year, month, day, ordinal)) return false;
    static constexpr const char *ICONS[] = {"hourglass","graduation","cake","rings","heart","star","calendar"};
    bool icon_found = false;
    for (const char *icon : ICONS) if (std::strcmp(config.icon_id, icon) == 0) icon_found = true;
    if (!icon_found) return false;
    if (config.preset_id[0] && !valid_id(config.preset_id, sizeof(config.preset_id) - 1)) return false;
    return true;
}

esp_err_t validate_store(const CountdownStore &store) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION || store.count > COUNTDOWN_MAX_INSTANCES)
        return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < store.count; ++i) {
        if (store.records[i].used != 1 || !valid_config(store.records[i].config)) return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (std::strcmp(store.records[i].config.id, store.records[j].config.id) == 0) return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t validate_persisted_store(const CountdownStore &store, size_t stored_size) {
    const esp_err_t valid = validate_store(store);
    if (valid != ESP_OK) return valid;
    if (stored_size != sizeof(CountdownStore) && stored_size != persisted_store_size(store))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

void sort_records(StoredCountdown *values, size_t count) {
    for (size_t i = 1; i < count; ++i) {
        const StoredCountdown value = values[i];
        size_t position = i;
        while (position > 0 && std::strcmp(values[position - 1].config.id, value.config.id) > 0) {
            values[position] = values[position - 1];
            --position;
        }
        values[position] = value;
    }
}

esp_err_t apply_records(StoredCountdown *values, size_t count, CountdownStore &store) {
    if (count > COUNTDOWN_MAX_INSTANCES) return ESP_ERR_NO_MEM;
    sort_records(values, count);
    std::memset(&store, 0, sizeof(store));
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.count = static_cast<uint8_t>(count);
    for (size_t i = 0; i < count; ++i) {
        if (!valid_config(values[i].config)) { std::memset(&store, 0, sizeof(store)); return ESP_ERR_INVALID_ARG; }
        values[i].used = 1;
        store.records[i] = values[i];
    }
    bool changed = false;
    const esp_err_t result = component::active_workset_replace(
        component::ActiveKind::Countdown, count, [&]() {
            return settings.replace_bounded(store, persisted_store_size(store), changed, false,
                                            [](const CountdownStore &, uint32_t) {});
        });
    std::memset(&store, 0, sizeof(store));
    if (result == ESP_OK && changed) {
        component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
        ESP_LOGI(TAG, "Countdown settings %s: instances=%u capacity=%u", changed ? "saved" : "unchanged",
                 static_cast<unsigned>(count), static_cast<unsigned>(COUNTDOWN_MAX_INSTANCES));
    }
    return result;
}

void format_date_label(int64_t ordinal, char output[11]) {
    int year = 0; unsigned month = 0, day = 0;
    civil_from_days(ordinal, year, month, day);
    std::snprintf(output, 11, "%04d.%02u.%02u", year, month, day);
}

int64_t annual_ordinal(int base_year, unsigned month, unsigned day, int target_year) {
    if (month == 2 && day == 29 && !leap_year(target_year)) day = 28;
    return days_from_civil(target_year, month, day);
}

int32_t clamp_percent(int64_t numerator, int64_t denominator) {
    if (denominator <= 0 || numerator <= 0) return 0;
    if (numerator >= denominator) return 100;
    return static_cast<int32_t>((numerator * 100 + denominator / 2) / denominator);
}

void format_number(int32_t value, char output[16]) {
    char digits[12]{};
    std::snprintf(digits, sizeof(digits), "%ld", static_cast<long>(std::max<int32_t>(0, value)));
    const size_t length = std::strlen(digits);
    size_t output_index = 0;
    for (size_t i = 0; i < length && output_index + 1 < 16; ++i) {
        if (i && (length - i) % 3 == 0 && output_index + 1 < 16) output[output_index++] = ',';
        output[output_index++] = digits[i];
    }
    output[output_index] = '\0';
}

int64_t month_ordinal_clamped(int year, unsigned month, unsigned day, int month_delta) {
    const int month_index = year * 12 + static_cast<int>(month) - 1 + month_delta;
    const int next_year = month_index >= 0 ? month_index / 12 : (month_index - 11) / 12;
    const unsigned next_month = static_cast<unsigned>(month_index - next_year * 12 + 1);
    static constexpr unsigned MONTH_DAYS[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const unsigned max_day = MONTH_DAYS[next_month - 1] + ((next_month == 2 && leap_year(next_year)) ? 1U : 0U);
    return days_from_civil(next_year, next_month, std::min(day, max_day));
}

struct CalendarParts { unsigned years; unsigned months; unsigned days; };
CalendarParts elapsed_parts(int start_year, unsigned start_month, unsigned start_day,
                            int today_year, unsigned today_month, unsigned today_day, int64_t today) {
    unsigned years = static_cast<unsigned>(std::max(0, today_year - start_year));
    int64_t cursor = annual_ordinal(start_year, start_month, start_day, start_year + static_cast<int>(years));
    if (cursor > today && years) {
        --years;
        cursor = annual_ordinal(start_year, start_month, start_day, start_year + static_cast<int>(years));
    }
    unsigned months = static_cast<unsigned>(std::max(0, (today_year - (start_year + static_cast<int>(years))) * 12 +
        static_cast<int>(today_month) - static_cast<int>(start_month)));
    int64_t month_cursor = month_ordinal_clamped(start_year + static_cast<int>(years), start_month,
                                                  std::min(start_day, static_cast<unsigned>(31)), static_cast<int>(months));
    while (month_cursor > today && months) {
        --months;
        month_cursor = month_ordinal_clamped(start_year + static_cast<int>(years), start_month,
                                              start_day, static_cast<int>(months));
    }
    return {years, months, static_cast<unsigned>(std::max<int64_t>(0, today - month_cursor))};
}

void derive_snapshot(const CountdownConfig &config, int today_year, unsigned today_month,
                     unsigned today_day, int64_t today_ordinal, bool synchronized,
                     CountdownSnapshot &out) {
    int target_year = 0, start_year = 0;
    unsigned target_month = 0, target_day = 0, start_month = 0, start_day = 0;
    int64_t target_ordinal = 0, start_ordinal = 0;
    if (!parse_date(config.date, target_year, target_month, target_day, target_ordinal) ||
        !parse_date(config.start_date, start_year, start_month, start_day, start_ordinal)) return;
    out = CountdownSnapshot{};
    out.valid = true;
    out.synchronized = synchronized;
    std::snprintf(out.today_date, sizeof(out.today_date), "%04d-%02u-%02u", today_year, today_month, today_day);
    const bool repeat = config.repeat;
    const bool count_up = config.count_up;
    int next_year = target_year;
    int64_t next_ordinal = target_ordinal;
    int64_t previous_ordinal = 0;
    int64_t remaining = target_ordinal - today_ordinal;
    if (repeat) {
        next_year = today_year;
        next_ordinal = annual_ordinal(target_year, target_month, target_day, next_year);
        if (next_ordinal < today_ordinal) {
            ++next_year;
            next_ordinal = annual_ordinal(target_year, target_month, target_day, next_year);
        }
        previous_ordinal = annual_ordinal(target_year, target_month, target_day, next_year - 1);
        remaining = next_ordinal - today_ordinal;
    }
    const bool cumulative = (repeat && target_ordinal < today_ordinal && count_up) || (!repeat && remaining < 0);
    out.cumulative = cumulative;
    if (cumulative) {
        const int64_t elapsed = std::max<int64_t>(0, today_ordinal - target_ordinal);
        const bool annual_only = repeat && count_up;
        const int32_t completed_hundreds = static_cast<int32_t>(elapsed / 100);
        int completed_years = std::max(0, today_year - target_year);
        int64_t last_anniversary = annual_ordinal(target_year, target_month, target_day, target_year + completed_years);
        if (last_anniversary > today_ordinal && completed_years > 0) {
            --completed_years;
            last_anniversary = annual_ordinal(target_year, target_month, target_day, target_year + completed_years);
        }
        const int64_t next_anniversary = annual_ordinal(target_year, target_month, target_day, target_year + completed_years + 1);
        int64_t previous = target_ordinal;
        if (!annual_only && completed_hundreds > 0)
            previous = std::max(previous, target_ordinal + static_cast<int64_t>(completed_hundreds) * 100);
        if (completed_years > 0) previous = std::max(previous, last_anniversary);
        int64_t next = next_anniversary;
        bool next_is_annual = true;
        if (!annual_only) {
            const int64_t next_hundred = target_ordinal + static_cast<int64_t>(completed_hundreds + 1) * 100;
            if (next_hundred < next) { next = next_hundred; next_is_annual = false; }
        }
        const bool exact_hundred = !annual_only && elapsed > 0 && elapsed % 100 == 0;
        const bool exact_anniversary = completed_years > 0 && last_anniversary == today_ordinal;
        const bool exact = exact_hundred || exact_anniversary;
        out.today = false;
        out.milestone = exact;
        out.reverse = exact;
        out.days = static_cast<int32_t>(std::min<int64_t>(elapsed, INT32_MAX));
        out.progress_percent = static_cast<uint8_t>(exact ? 100 : clamp_percent(today_ordinal - previous, next - previous));
        const CalendarParts parts = elapsed_parts(target_year, target_month, target_day,
                                                   today_year, today_month, today_day, today_ordinal);
        out.years = static_cast<uint16_t>(std::min<unsigned>(parts.years, UINT16_MAX));
        out.months = static_cast<uint8_t>(std::min<unsigned>(parts.months, 255));
        out.days_remainder = static_cast<uint8_t>(std::min<unsigned>(parts.days, 255));
        if (parts.years) std::snprintf(out.side, sizeof(out.side), "%u年%u月", parts.years, parts.months);
        else if (parts.months) std::snprintf(out.side, sizeof(out.side), "%u月%u天", parts.months, parts.days);
        if (exact) {
            std::strcpy(out.prefix, "第");
            format_number(exact_hundred ? out.days : completed_years, out.number);
            std::strcpy(out.unit, exact_hundred ? "天" : "周年");
            std::strcpy(out.footer_left, "里程碑达成");
        } else {
            std::strcpy(out.prefix, "已");
            format_number(out.days, out.number);
            std::strcpy(out.unit, "天");
            if (annual_only || next_is_annual)
                std::snprintf(out.footer_left, sizeof(out.footer_left), "距离 %d 周年", completed_years + 1);
            else
                std::snprintf(out.footer_left, sizeof(out.footer_left), "下一个 %ld 天",
                              static_cast<long>((next - target_ordinal)));
            std::snprintf(out.footer_right, sizeof(out.footer_right), "还有 %ld 天", static_cast<long>(next - today_ordinal));
        }
        format_date_label(target_ordinal, out.date_label);
        return;
    }

    format_date_label(next_ordinal, out.date_label);
    if (remaining == 0) {
        out.today = true;
        out.reverse = true;
        out.days = 0;
        out.progress_percent = 100;
        std::strcpy(out.number, "就是今天");
        if (std::strcmp(config.preset_id, "gaokao") == 0) std::strcpy(out.footer_left, "加油！");
        else if (std::strcmp(config.preset_id, "birthday") == 0) std::strcpy(out.footer_left, "生日快乐");
        else if (std::strcmp(config.preset_id, "wedding") == 0 || std::strcmp(config.preset_id, "together") == 0)
            std::strcpy(out.footer_left, "纪念日快乐");
        return;
    }

    out.days = static_cast<int32_t>(std::min<int64_t>(remaining, INT32_MAX));
    out.reverse = remaining <= 3;
    int64_t progress_start = start_ordinal;
    if (repeat) progress_start = previous_ordinal;
    else if (progress_start >= next_ordinal) progress_start = next_ordinal - 365;
    out.progress_percent = static_cast<uint8_t>(clamp_percent(today_ordinal - progress_start, next_ordinal - progress_start));
    std::strcpy(out.prefix, "还有");
    std::strcpy(out.unit, "天");
    format_number(out.days, out.number);
    if (repeat) {
        int previous_year = 0; unsigned previous_month = 0, previous_day = 0;
        civil_from_days(previous_ordinal, previous_year, previous_month, previous_day);
        std::snprintf(out.footer_left, sizeof(out.footer_left), "上次 %02u.%02u", previous_month, previous_day);
    } else {
        int progress_year = 0; unsigned progress_month = 0, progress_day = 0;
        civil_from_days(progress_start, progress_year, progress_month, progress_day);
        std::snprintf(out.footer_left, sizeof(out.footer_left), "已过 %02u.%02u 开始", progress_month, progress_day);
    }
    std::snprintf(out.footer_right, sizeof(out.footer_right), "已过 %u%%", out.progress_percent);
    if (repeat && target_ordinal < today_ordinal) {
        const unsigned age = static_cast<unsigned>(std::max(0, next_year - target_year));
        if (std::strcmp(config.preset_id, "birthday") == 0) std::snprintf(out.side, sizeof(out.side), "%u岁", age);
        else std::snprintf(out.side, sizeof(out.side), "第 %u 年", age);
    } else if (remaining >= 14) {
        std::snprintf(out.side, sizeof(out.side), "约 %ld 周", static_cast<long>((remaining + 6) / 7));
    }
}

uint32_t countdown_runtime_job(void *, uint32_t) {
    CountdownConfigScratchLease lease{};
    if (!lease) return UNSYNCED_RETRY_MS;
    CountdownConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    if (copy_manager_configs(scratch, count) != ESP_OK || count > COUNTDOWN_MAX_INSTANCES)
        return UNSYNCED_RETRY_MS;
    time_t utc{};
    int32_t microseconds = 0;
    if (!time_service_get_utc(utc, microseconds)) {
        for (size_t index = 0; index < count; ++index)
            latest_data.fail(index, scratch.revisions[index], "time-not-synced");
        return UNSYNCED_RETRY_MS;
    }
    tm local{};
    const esp_err_t conversion = time_service_to_local(utc, DEVICE_TIME_ZONE, local);
    if (conversion != ESP_OK) return conversion == ESP_ERR_TIMEOUT ? 1000 : UNSYNCED_RETRY_MS;
    const int year = local.tm_year + 1900;
    const unsigned month = static_cast<unsigned>(local.tm_mon + 1);
    const unsigned day = static_cast<unsigned>(local.tm_mday);
    const int64_t today = days_from_civil(year, month, day);
    uint32_t next_delay = UINT32_MAX;
    bool any = false;
    const bool synchronized = time_service_is_synchronized();
    for (size_t index = 0; index < count; ++index) {
        const CountdownConfig &config = scratch.configs[index];
        const uint32_t revision = scratch.revisions[index];
        any = true;
        CountdownSnapshot previous{};
        component::DataMeta previous_meta{};
        if (!latest_data.copy(index, revision, previous, previous_meta)) latest_data.reset(index, revision);
        CountdownSnapshot snapshot{};
        derive_snapshot(config, year, month, day, today, synchronized, snapshot);
        if (!snapshot.valid) {
            latest_data.fail(index, revision, "invalid-countdown-date");
            continue;
        }
        latest_data.publish(index, revision, snapshot, component::Source::SystemTime,
                            esp_timer_get_time(), 26LL * 60 * 60 * 1000000);
    }
    if (!any) return 0;
    // Recompute at the next local midnight; the runtime re-arms from the actual monotonic time.
    const int64_t until_midnight_us = static_cast<int64_t>(24 - local.tm_hour) * 3600LL * 1000000LL -
        static_cast<int64_t>(local.tm_min) * 60LL * 1000000LL -
        static_cast<int64_t>(local.tm_sec) * 1000000LL - microseconds;
    next_delay = static_cast<uint32_t>(std::clamp<int64_t>((until_midnight_us + 999) / 1000, 1000, 86400000));
    return next_delay;
}

bool decode_config(const cJSON *json, CountdownConfig &config) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(json, "name");
    const cJSON *date = cJSON_GetObjectItemCaseSensitive(json, "date");
    const cJSON *start = cJSON_GetObjectItemCaseSensitive(json, "startDate");
    const cJSON *preset = cJSON_GetObjectItemCaseSensitive(json, "presetId");
    const cJSON *icon = cJSON_GetObjectItemCaseSensitive(json, "icon");
    const cJSON *repeat = cJSON_GetObjectItemCaseSensitive(json, "repeat");
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(json, "mode");
    if (!cJSON_IsString(id) || !id->valuestring || !cJSON_IsString(name) || !name->valuestring ||
        !cJSON_IsString(date) || !date->valuestring || !cJSON_IsString(start) || !start->valuestring ||
        !cJSON_IsString(preset) || !preset->valuestring || !cJSON_IsString(icon) || !icon->valuestring ||
        !cJSON_IsBool(repeat) || !cJSON_IsString(mode) || !mode->valuestring ||
        std::strlen(id->valuestring) > COUNTDOWN_ID_MAX_BYTES || std::strlen(name->valuestring) > 48 ||
        std::strlen(date->valuestring) > 10 || std::strlen(start->valuestring) > 10 ||
        std::strlen(preset->valuestring) > 23 || std::strlen(icon->valuestring) > 15) return false;
    std::memset(&config, 0, sizeof(config));
    std::strncpy(config.id, id->valuestring, sizeof(config.id) - 1);
    std::strncpy(config.name, name->valuestring, sizeof(config.name) - 1);
    std::strncpy(config.date, date->valuestring, sizeof(config.date) - 1);
    std::strncpy(config.start_date, start->valuestring, sizeof(config.start_date) - 1);
    std::strncpy(config.preset_id, preset->valuestring, sizeof(config.preset_id) - 1);
    std::strncpy(config.icon_id, icon->valuestring, sizeof(config.icon_id) - 1);
    config.repeat = cJSON_IsTrue(repeat);
    if (std::strcmp(mode->valuestring, "up") == 0) config.count_up = true;
    else if (std::strcmp(mode->valuestring, "down") != 0) return false;
    return valid_config(config);
}

bool handler_add_bool(cJSON *response, const char *key, bool value) {
    return cJSON_AddBoolToObject(response, key, value) != nullptr;
}

esp_err_t countdown_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                                   uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len || input_len <= 0 || input_len > 512) return ESP_ERR_INVALID_ARG;
    *output = nullptr; *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_len));
    if (!request || !cJSON_IsObject(request)) { cJSON_Delete(request); return ESP_ERR_INVALID_ARG; }

    cJSON *op = cJSON_GetObjectItemCaseSensitive(request, "op");
    const char *operation = cJSON_IsString(op) && op->valuestring ? op->valuestring : "";
    cJSON *response_operation = nullptr;
    if (cJSON_IsString(op) && op->valuestring) {
        response_operation = cJSON_DetachItemFromObjectCaseSensitive(request, "op");
        if (!response_operation) {
            cJSON_Delete(request);
            return ESP_ERR_INVALID_ARG;
        }

    }
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (std::strcmp(operation, "replace-begin") == 0) result = countdown_component_replace_begin();
    else if (std::strcmp(operation, "replace-put") == 0) {
        CountdownConfig config{};
        result = decode_config(request, config) ? countdown_component_replace_put(config) : ESP_ERR_INVALID_ARG;
        std::memset(&config, 0, sizeof(config));
    } else if (std::strcmp(operation, "replace-commit") == 0) result = countdown_component_replace_commit();
    else if (std::strcmp(operation, "replace-abort") == 0) { countdown_component_replace_abort(); result = ESP_OK; }
    cJSON_Delete(request);
    const char *error = result == ESP_OK ? nullptr : result == ESP_ERR_INVALID_SIZE ? "active-limit" :
        result == ESP_ERR_NO_MEM ? "capacity" :
        result == ESP_ERR_INVALID_STATE ? "transaction-state" : result == ESP_ERR_INVALID_ARG ? "invalid-config" : "storage";
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        cJSON_Delete(response_operation);
        return ESP_ERR_NO_MEM;
    }
    bool ok = handler_add_bool(response, "ok", result == ESP_OK);
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    if (ok && response_operation) {
        if (cJSON_AddItemToObject(response, "op", response_operation)) response_operation = nullptr;
        else ok = false;
    } else if (ok) ok = cJSON_AddStringToObject(response, "op", operation) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    cJSON_Delete(response_operation);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(std::strlen(json));
    return ESP_OK;
}
} // namespace

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
esp_err_t countdown_fault_test_response_lifetime() {
    constexpr char request[] = "{\"op\":\"fi-invalid-op\"}";
    uint8_t *output = nullptr;
    ssize_t output_length = 0;
    const esp_err_t handler_result = countdown_config_handler(
        0, reinterpret_cast<const uint8_t *>(request), sizeof(request) - 1,
        &output, &output_length, nullptr);
    bool passed = false;
    if (handler_result == ESP_OK && output && output_length > 0) {
        cJSON *response = cJSON_ParseWithLength(reinterpret_cast<const char *>(output),
                                                static_cast<size_t>(output_length));
        const cJSON *ok = cJSON_GetObjectItemCaseSensitive(response, "ok");
        const cJSON *op = cJSON_GetObjectItemCaseSensitive(response, "op");
        const cJSON *error = cJSON_GetObjectItemCaseSensitive(response, "error");
        passed = cJSON_IsBool(ok) && !cJSON_IsTrue(ok) && cJSON_IsString(op) && op->valuestring &&
                 std::strcmp(op->valuestring, "fi-invalid-op") == 0 && cJSON_IsString(error) &&
                 std::strcmp(error->valuestring, "invalid-config") == 0;
        cJSON_Delete(response);
    }
    cJSON_free(output);
    return passed ? ESP_OK : ESP_FAIL;
}
#endif

esp_err_t countdown_component_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    if (!countdown_config_scratch.init()) return ESP_ERR_NO_MEM;
    esp_err_t result = settings.load_bounded(NVS_KEY, offsetof(CountdownStore, records), validate_persisted_store);
    if (result != ESP_OK) return result;
    result = latest_data.init();
    if (result != ESP_OK) return result;
    result = component_runtime_register(countdown_runtime_job, nullptr, 0,
        COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_TIME_SYNCED);
    if (result != ESP_OK) return result;
    initialized = true;
    uint8_t count = 0;
    settings.read([&](const CountdownStore &store, uint32_t) { count = store.count; });
    result = component::active_workset_register(component::ActiveKind::Countdown, count);
    if (result != ESP_OK) {
        initialized = false;
        return result;
    }
    ESP_LOGI(TAG, "Loaded countdown configs: instances=%u capacity=%u; one type-level scheduler slot",
        static_cast<unsigned>(count), static_cast<unsigned>(COUNTDOWN_MAX_INSTANCES));
    return ESP_OK;
}

esp_err_t countdown_component_replace_begin() { return transaction.begin(); }

esp_err_t countdown_component_replace_put(const CountdownConfig &config) {
    if (!valid_config(config)) return ESP_ERR_INVALID_ARG;
    StoredCountdown value{};
    value.config = config;
    value.used = 1;
    return transaction.put(value, [](const StoredCountdown &record) { return record.config.id; });
}

esp_err_t countdown_component_replace_commit() {
    return transaction.commit([](StoredCountdown *values, size_t count, CountdownStore &store) {
        return apply_records(values, count, store);
    });
}

void countdown_component_replace_abort() { transaction.abort(); }

esp_err_t countdown_component_copy_views(CountdownComponentView *views, size_t capacity, size_t &count) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    count = 0;
    if (!views && capacity != 0) return ESP_ERR_INVALID_ARG;
    if (!views) return component_config::copy_countdown_configs(nullptr, nullptr, 0, count);
    CountdownConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    CountdownConfigScratch &scratch = lease.scratch;
    size_t copied = 0;
    const esp_err_t result = copy_manager_configs(scratch, copied);
    if (result != ESP_OK) return result;
    if (copied > capacity) return ESP_ERR_INVALID_SIZE;
    if (capacity) std::memset(views, 0, sizeof(CountdownComponentView) * capacity);
    for (size_t index = 0; index < copied; ++index) {
        views[index].config = scratch.configs[index];
        (void)latest_data.copy(index, scratch.revisions[index], views[index].data, views[index].meta);
    }
    count = copied;
    return ESP_OK;
}

esp_err_t countdown_component_export_legacy_configs(CountdownConfig *configs, size_t capacity,
                                                     size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > COUNTDOWN_MAX_INSTANCES)
        return ESP_ERR_INVALID_ARG;
    bool insufficient_capacity = false;
    bool invalid_store = false;
    settings.read([&](const CountdownStore &store, uint32_t) {
        if (store.count > COUNTDOWN_MAX_INSTANCES) {
            invalid_store = true;
            return;
        }
        size_t required = 0;
        for (size_t index = 0; index < store.count; ++index)
            if (store.records[index].used) ++required;
        count = required;
        if (!configs) return;
        if (required > capacity) {
            insufficient_capacity = true;
            return;
        }
        size_t copied = 0;
        for (size_t index = 0; index < store.count; ++index) {
            const auto &record = store.records[index];
            if (!record.used) continue;
            configs[copied++] = record.config;
        }
    });
    if (invalid_store || insufficient_capacity) {
        if (configs && capacity) std::memset(configs, 0, sizeof(CountdownConfig) * capacity);
        count = 0;
        return invalid_store ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t register_countdown_config_endpoint() {
    return wifi_prov_mgr_endpoint_register("countdown-config", countdown_config_handler, nullptr);
}
