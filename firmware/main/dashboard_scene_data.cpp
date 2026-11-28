#include "dashboard_scene_data.hpp"

#include "ai_usage_component.hpp"
#include "agenda_today_component.hpp"
#include "bambu_service.hpp"
#include "clock_date_component.hpp"
#include "countdown_component.hpp"
#include "daily_quote_component.hpp"
#include "esp_heap_caps.h"
#include "gmail_unread_component.hpp"
#include "dashboard_status_renderer.hpp"
#include "dashboard_countdown_locale.hpp"
#include "dashboard_weather_renderer.hpp"
#include "dashboard_agenda_renderer.hpp"
#include "dashboard_calendar_renderer.hpp"
#include "dashboard_lunar_renderer.hpp"
#include "dashboard_lunar_date.hpp"
#include "esp_log.h"
#include "weather_component.hpp"
#include "time_service.hpp"
#include "lunar_almanac_data.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <cstring>

namespace dashboard_scene_data {
namespace {
constexpr char TAG[] = "dashboard-data";
constexpr size_t MAX_SNAPSHOT_BYTES = 32 * 1024;
constexpr size_t PSRAM_RESERVE_BYTES = 256 * 1024;
static_assert(sizeof(dashboard_quote_renderer::QuoteView::text) == DAILY_QUOTE_TEXT_MAX_BYTES + 1,
              "Scene capture must retain the complete bounded quote snapshot");

struct Counts {
    size_t clocks = 0, countdowns = 0, quotes = 0, printers = 0, gmail = 0, ai = 0, weather = 0, agenda = 0, calendars = 0, lunar = 0;
};

size_t active_kind(const dashboard_layout::Snapshot &layout, const char *kind) {
    size_t count = 0;
    for (size_t i = 0; i < layout.count; ++i)
        count += layout.items[i].enabled && std::strcmp(layout.items[i].kind, kind) == 0;
    return count;
}

bool align_offset(size_t &offset, size_t alignment) {
    if (!alignment || offset > SIZE_MAX - (alignment - 1)) return false;
    offset = (offset + alignment - 1) & ~(alignment - 1);
    return true;
}

uint8_t days_in_month(int year, int month) {
    static constexpr uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month != 2) return days[month - 1];
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return leap ? 29 : 28;
}

bool copy_text_view(lunar_almanac_data::TextView text, char *output, size_t capacity) {
    if (!output || !capacity || !text.data || text.size >= capacity) return false;
    std::memcpy(output, text.data, text.size);
    output[text.size] = '\0';
    return true;
}

bool local_day_equal(time_t first, time_t second, const char *time_zone) {
    tm first_local{}, second_local{};
    if (time_service_to_local(first, time_zone, first_local) != ESP_OK ||
        time_service_to_local(second, time_zone, second_local) != ESP_OK) return false;
    return first_local.tm_year == second_local.tm_year && first_local.tm_yday == second_local.tm_yday;
}

bool format_local_day(time_t instant, const char *time_zone, char output[11]) {
    tm local{};
    if (time_service_to_local(instant, time_zone, local) != ESP_OK) return false;
    return std::strftime(output, 11, "%Y-%m-%d", &local) == 10;
}

bool copy_lunar_actions(const lunar_almanac_data::TokenListView &list, char output[10][24], uint8_t &count) {
    count = list.count;
    for (size_t i = 0; i < std::min<size_t>(count, 10); ++i) {
        lunar_almanac_data::TextView text{};
        if (lunar_almanac_data::list_token(list, static_cast<uint8_t>(i), text) != ESP_OK ||
            !copy_text_view(text, output[i], sizeof(output[i]))) return false;
    }
    return true;
}

template<typename T>
bool reserve_block(size_t count, size_t &offset, size_t &start) {
    start = 0;
    if (!count) return true;
    if (!align_offset(offset, alignof(T)) || count > (MAX_SNAPSHOT_BYTES - offset) / sizeof(T)) return false;
    start = offset;
    offset += count * sizeof(T);
    return true;
}

template<typename T>
esp_err_t count_views(esp_err_t (*copy)(T *, size_t, size_t &), size_t maximum,
                      size_t &count, bool required, const char *name, bool isolate_errors) {
    count = 0;
    if (!required) return ESP_OK;
    const esp_err_t result = copy(nullptr, 0, count);
    if ((result == ESP_ERR_INVALID_SIZE || count > maximum) && !isolate_errors)
        return ESP_ERR_INVALID_SIZE;
    if (result != ESP_OK || count > maximum) {
        ESP_LOGW(TAG, "code=SNAPSHOT_%s_COUNT_FAILED result=%s count=%u max=%u; source omitted",
                 name, esp_err_to_name(result), unsigned(count), unsigned(maximum));
        count = 0;
        return ESP_OK;
    }
    return ESP_OK;
}

template<typename T>
esp_err_t read_views(esp_err_t (*copy)(T *, size_t, size_t &), T *items,
                     size_t capacity, size_t expected) {
    if (!expected) return ESP_OK;
    size_t copied = 0;
    const esp_err_t result = copy(items, capacity, copied);
    if (result != ESP_OK) return result;
    return copied == expected ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

template<typename Destination, typename Source>
void copy_id(Destination &destination, const Source &source) {
    std::strncpy(destination.id, source.id, sizeof(destination.id) - 1);
}
} // namespace

void release(Capture &capture) {
    if (capture.storage) heap_caps_free(capture.storage);
    capture = {};
}

esp_err_t capture(const dashboard_layout::Snapshot &layout, Capture &out, bool isolate_component_errors) {
    release(out);
    if (!dashboard_layout::valid_snapshot(layout)) return ESP_ERR_INVALID_STATE;

    const bool need_clock = active_kind(layout, "clock") != 0;
    const bool need_countdown = active_kind(layout, "countdown_anniversary") != 0;
    const bool need_quote = active_kind(layout, "daily_quote") != 0;
    const bool need_printer = active_kind(layout, "bambu") != 0;
    const bool need_gmail = active_kind(layout, "gmail_unread") != 0;
    const bool need_ai = active_kind(layout, "ai_usage") != 0;
    const bool need_weather = active_kind(layout, "weather") != 0;
    const bool need_agenda = active_kind(layout, "agenda_today") != 0;
    const bool need_calendar = active_kind(layout, "calendar") != 0;
    const bool need_lunar = active_kind(layout, "lunar_almanac") != 0;
    Counts counts{};
    counts.calendars = active_kind(layout, "calendar");
    counts.lunar = active_kind(layout, "lunar_almanac");
    esp_err_t result = count_views(clock_date_component_copy_views, CLOCK_DATE_MAX_INSTANCES, counts.clocks, need_clock, "clock", isolate_component_errors);
    if (result == ESP_OK) result = count_views(countdown_component_copy_views, COUNTDOWN_MAX_INSTANCES, counts.countdowns, need_countdown, "countdown", isolate_component_errors);
    if (result == ESP_OK) result = count_views(daily_quote_component_copy_views, DAILY_QUOTE_MAX_INSTANCES, counts.quotes, need_quote, "daily_quote", isolate_component_errors);
    if (result == ESP_OK) result = count_views(bambu_service_copy_views, BAMBU_MAX_PRINTERS, counts.printers, need_printer, "bambu", isolate_component_errors);
    if (result == ESP_OK) result = count_views(gmail_unread_component_copy_views, 1, counts.gmail, need_gmail, "gmail_unread", isolate_component_errors);
    if (result == ESP_OK) result = count_views(ai_usage_component_copy_views, AI_USAGE_MAX_INSTANCES, counts.ai, need_ai, "ai_usage", isolate_component_errors);
    if (result == ESP_OK) result = count_views(weather_component_copy_views, WEATHER_MAX_INSTANCES, counts.weather, need_weather, "weather", isolate_component_errors);
    if (result == ESP_OK) result = count_views(agenda_today_component_copy_views, 1, counts.agenda, need_agenda, "agenda_today", isolate_component_errors);
    if (result != ESP_OK) return result;
    size_t total = 0;
    size_t clock_source = 0, countdown_source = 0, quote_source = 0;
    size_t printer_source = 0, gmail_source = 0, ai_source = 0, weather_source = 0, agenda_source = 0;
    size_t clock_render = 0, countdown_render = 0, quote_render = 0;
    size_t printer_render = 0, gmail_render = 0, ai_render = 0, weather_render = 0, agenda_render = 0, calendar_render = 0, lunar_render = 0;
#define RESERVE_SOURCE(TYPE, COUNT, OFFSET) \
    if (!reserve_block<TYPE>((COUNT), total, (OFFSET))) return ESP_ERR_INVALID_SIZE
    RESERVE_SOURCE(ClockDateComponentView, counts.clocks, clock_source);
    RESERVE_SOURCE(CountdownComponentView, counts.countdowns, countdown_source);
    RESERVE_SOURCE(DailyQuoteComponentView, counts.quotes, quote_source);
    RESERVE_SOURCE(BambuPrinterView, counts.printers, printer_source);
    RESERVE_SOURCE(GmailUnreadComponentView, counts.gmail, gmail_source);
    RESERVE_SOURCE(::AiUsageView, counts.ai, ai_source);
    RESERVE_SOURCE(WeatherComponentView, counts.weather, weather_source);
    RESERVE_SOURCE(AgendaTodayComponentView, counts.agenda, agenda_source);
    RESERVE_SOURCE(dashboard_clock_renderer::ClockView, counts.clocks, clock_render);
    RESERVE_SOURCE(dashboard_countdown_renderer::CountdownView, counts.countdowns, countdown_render);
    RESERVE_SOURCE(dashboard_quote_renderer::QuoteView, counts.quotes, quote_render);
    RESERVE_SOURCE(dashboard_printer_renderer::PrinterView, counts.printers, printer_render);
    RESERVE_SOURCE(dashboard_gmail_renderer::GmailView, counts.gmail, gmail_render);
    RESERVE_SOURCE(dashboard_status_renderer::AiUsageView, counts.ai, ai_render);
    RESERVE_SOURCE(dashboard_weather_renderer::WeatherView, counts.weather, weather_render);
    RESERVE_SOURCE(dashboard_agenda_renderer::AgendaView, counts.agenda, agenda_render);
    RESERVE_SOURCE(dashboard_calendar_renderer::CalendarView, counts.calendars, calendar_render);
    RESERVE_SOURCE(dashboard_lunar_renderer::LunarView, counts.lunar, lunar_render);
#undef RESERVE_SOURCE
    if (total > MAX_SNAPSHOT_BYTES) return ESP_ERR_INVALID_SIZE;

    if (total) {
        constexpr uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        if (heap_caps_get_largest_free_block(caps) < total ||
            heap_caps_get_free_size(caps) < total + PSRAM_RESERVE_BYTES) return ESP_ERR_NO_MEM;
        out.storage = heap_caps_calloc(1, total, caps);
        if (!out.storage) return ESP_ERR_NO_MEM;
        out.storage_bytes = total;
    }
    auto *base = static_cast<uint8_t *>(out.storage);
#define PTR(TYPE, OFFSET) (counts.TYPE == 0 ? nullptr : reinterpret_cast<decltype(std::declval<TYPE>()) *>(base + (OFFSET)))
    // The explicit pointer declarations avoid persisting component settings or
    // credentials inside this temporary display snapshot.
    auto *clock_src = counts.clocks ? reinterpret_cast<ClockDateComponentView *>(base + clock_source) : nullptr;
    auto *countdown_src = counts.countdowns ? reinterpret_cast<CountdownComponentView *>(base + countdown_source) : nullptr;
    auto *quote_src = counts.quotes ? reinterpret_cast<DailyQuoteComponentView *>(base + quote_source) : nullptr;
    auto *printer_src = counts.printers ? reinterpret_cast<BambuPrinterView *>(base + printer_source) : nullptr;
    auto *gmail_src = counts.gmail ? reinterpret_cast<GmailUnreadComponentView *>(base + gmail_source) : nullptr;
    auto *ai_src = counts.ai ? reinterpret_cast<::AiUsageView *>(base + ai_source) : nullptr;
    auto *weather_src = counts.weather ? reinterpret_cast<WeatherComponentView *>(base + weather_source) : nullptr;
    auto *agenda_src = counts.agenda ? reinterpret_cast<AgendaTodayComponentView *>(base + agenda_source) : nullptr;
    auto *clock_dst = counts.clocks ? reinterpret_cast<dashboard_clock_renderer::ClockView *>(base + clock_render) : nullptr;
    auto *countdown_dst = counts.countdowns ? reinterpret_cast<dashboard_countdown_renderer::CountdownView *>(base + countdown_render) : nullptr;
    auto *quote_dst = counts.quotes ? reinterpret_cast<dashboard_quote_renderer::QuoteView *>(base + quote_render) : nullptr;
    auto *printer_dst = counts.printers ? reinterpret_cast<dashboard_printer_renderer::PrinterView *>(base + printer_render) : nullptr;
    auto *gmail_dst = counts.gmail ? reinterpret_cast<dashboard_gmail_renderer::GmailView *>(base + gmail_render) : nullptr;
    auto *ai_dst = counts.ai ? reinterpret_cast<dashboard_status_renderer::AiUsageView *>(base + ai_render) : nullptr;
    auto *weather_dst = counts.weather ? reinterpret_cast<dashboard_weather_renderer::WeatherView *>(base + weather_render) : nullptr;
    auto *agenda_dst = counts.agenda ? reinterpret_cast<dashboard_agenda_renderer::AgendaView *>(base + agenda_render) : nullptr;
    auto *calendar_dst = counts.calendars ? reinterpret_cast<dashboard_calendar_renderer::CalendarView *>(base + calendar_render) : nullptr;
    auto *lunar_dst = counts.lunar ? reinterpret_cast<dashboard_lunar_renderer::LunarView *>(base + lunar_render) : nullptr;
#undef PTR

    size_t calendar_index = 0;
    for (size_t i = 0; i < layout.count && calendar_index < counts.calendars; ++i) {
        const auto &item = layout.items[i];
        if (!item.enabled || std::strcmp(item.kind, "calendar") != 0) continue;
        auto &calendar = calendar_dst[calendar_index++];
        std::strncpy(calendar.id, item.id, sizeof(calendar.id) - 1);
        calendar.english = item.language == 2;
    }
    if (calendar_index != counts.calendars) { release(out); return ESP_ERR_INVALID_STATE; }
    size_t lunar_index = 0;
    for (size_t i = 0; i < layout.count && lunar_index < counts.lunar; ++i) {
        const auto &item = layout.items[i];
        if (!item.enabled || std::strcmp(item.kind, "lunar_almanac") != 0) continue;
        std::strncpy(lunar_dst[lunar_index++].id, item.id, sizeof(lunar_dst[0].id) - 1);
    }
    if (lunar_index != counts.lunar) { release(out); return ESP_ERR_INVALID_STATE; }

#define READ(COPY, SRC, CAPACITY, COUNT, NAME) \
    result = read_views((COPY), (SRC), (CAPACITY), (COUNT)); \
    if (result != ESP_OK) { \
        ESP_LOGW(TAG, "code=SNAPSHOT_%s_READ_FAILED component=%s result=%s; source omitted", NAME, NAME, esp_err_to_name(result)); \
        COUNT = 0; SRC = nullptr; result = ESP_OK; \
    }
    READ(clock_date_component_copy_views, clock_src, counts.clocks, counts.clocks, "clock");
    READ(countdown_component_copy_views, countdown_src, counts.countdowns, counts.countdowns, "countdown");
    READ(daily_quote_component_copy_views, quote_src, counts.quotes, counts.quotes, "daily_quote");
    READ(bambu_service_copy_views, printer_src, counts.printers, counts.printers, "bambu");
    READ(gmail_unread_component_copy_views, gmail_src, counts.gmail, counts.gmail, "gmail_unread");
    READ(ai_usage_component_copy_views, ai_src, counts.ai, counts.ai, "ai_usage");
    READ(weather_component_copy_views, weather_src, counts.weather, counts.weather, "weather");
    READ(agenda_today_component_copy_views, agenda_src, counts.agenda, counts.agenda, "agenda_today");
#undef READ

    time_t current_utc = 0;
    int32_t current_microseconds = 0;
    const bool current_time_ready = time_service_is_synchronized() &&
        time_service_get_utc(current_utc, current_microseconds);

    for (size_t i = 0; i < counts.clocks; ++i) {
        auto &dst = clock_dst[i]; const auto &src = clock_src[i];
        copy_id(dst, src.config); dst.valid = src.data.valid; dst.synchronized = src.data.synchronized;
        dst.current_day = current_time_ready && dst.valid && dst.synchronized &&
            local_day_equal(static_cast<time_t>(src.data.unix_seconds), current_utc, src.config.time_zone);
        const bool source_english = src.config.language == ClockDateLanguage::English;
        dst.english = dashboard_layout::effective_english(layout, dst.id, source_english);
        std::strncpy(dst.time, src.data.time, sizeof(dst.time) - 1);
        std::strncpy(dst.date, src.data.date, sizeof(dst.date) - 1);
        if (dst.valid && dst.english != source_english) {
            tm local{};
            if (time_service_to_local(static_cast<time_t>(src.data.unix_seconds), src.config.time_zone, local) != ESP_OK ||
                local.tm_wday < 0 || local.tm_wday > 6 || local.tm_mon < 0 || local.tm_mon > 11) {
                if (!isolate_component_errors) { release(out); return ESP_ERR_INVALID_STATE; }
                ESP_LOGW(TAG,"code=SNAPSHOT_clock_CONVERT_FAILED instance=%s",dst.id); dst.valid=false; continue;
            }
            static constexpr const char *WEEKDAYS_EN[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
            static constexpr const char *MONTHS_EN[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
            static constexpr const char *WEEKDAYS_ZH[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
            const int n = dst.english ? std::snprintf(dst.date, sizeof(dst.date), "%s, %d %s",
                    WEEKDAYS_EN[local.tm_wday], local.tm_mday, MONTHS_EN[local.tm_mon])
                : std::snprintf(dst.date, sizeof(dst.date), "%s，%d月%d日",
                    WEEKDAYS_ZH[local.tm_wday], local.tm_mon + 1, local.tm_mday);
            if (n < 0 || size_t(n) >= sizeof(dst.date)) {
                if (!isolate_component_errors) { release(out); return ESP_ERR_INVALID_SIZE; }
                ESP_LOGW(TAG,"code=SNAPSHOT_clock_FORMAT_FAILED instance=%s",dst.id); dst.valid=false; continue;
            }
        }
    }
    for (size_t i = 0; i < counts.countdowns; ++i) {
        auto &dst = countdown_dst[i]; const auto &src = countdown_src[i];
        copy_id(dst, src.config); dst.valid = src.data.valid; dst.synchronized = src.data.synchronized;
        char current_day[11]{};
        dst.current_day = current_time_ready && dst.valid && dst.synchronized &&
            format_local_day(current_utc, "Asia/Shanghai", current_day) &&
            std::strncmp(src.data.today_date, current_day, sizeof(current_day)) == 0;
        dst.numeric_days = !src.data.today;
        dst.reverse = src.data.reverse;
        std::strncpy(dst.icon, src.config.icon_id, sizeof(dst.icon) - 1);
        std::strncpy(dst.title, src.config.name, sizeof(dst.title) - 1);
        std::strncpy(dst.date_label, src.data.date_label, sizeof(dst.date_label) - 1);
        std::strncpy(dst.prefix, src.data.prefix, sizeof(dst.prefix) - 1);
        std::strncpy(dst.number, src.data.number, sizeof(dst.number) - 1);
        std::strncpy(dst.unit, src.data.unit, sizeof(dst.unit) - 1);
        std::strncpy(dst.side, src.data.side, sizeof(dst.side) - 1);
        std::strncpy(dst.footer_left, src.data.footer_left, sizeof(dst.footer_left) - 1);
        std::strncpy(dst.footer_right, src.data.footer_right, sizeof(dst.footer_right) - 1);
        dst.progress_percent = src.data.progress_percent;
        dst.english = dashboard_layout::effective_english(layout, dst.id, false);
        dst.together_preset = std::strcmp(src.config.preset_id, "together") == 0;
        dst.wedding_preset = std::strcmp(src.config.preset_id, "wedding") == 0;
        if (dst.english && !dashboard_countdown_locale::english(dst,
                {src.data.today, src.data.cumulative, src.data.milestone, src.data.days, src.config.preset_id})) {
            if (!isolate_component_errors) { release(out); return ESP_ERR_INVALID_SIZE; }
            ESP_LOGW(TAG,"code=SNAPSHOT_countdown_FORMAT_FAILED instance=%s",dst.id); dst.valid=false; continue;
        }
    }
    for (size_t i = 0; i < counts.quotes; ++i) {
        auto &dst = quote_dst[i]; const auto &src = quote_src[i];
        copy_id(dst, src); dst.valid = src.data.valid; dst.synchronized = src.data.synchronized;
        char current_day[11]{};
        dst.current_day = current_time_ready && dst.valid && dst.synchronized &&
            format_local_day(current_utc, "Asia/Shanghai", current_day) &&
            std::strncmp(src.data.date, current_day, sizeof(current_day)) == 0;
        dst.english = src.language == DailyQuoteLanguage::English;
        dst.catalog_index = src.data.catalog_index;
        std::strncpy(dst.text, src.data.text, sizeof(dst.text) - 1);
        std::strncpy(dst.author, src.data.author, sizeof(dst.author) - 1);
    }
    for (size_t i = 0; i < counts.printers; ++i) {
        auto &dst = printer_dst[i]; const auto &src = printer_src[i];
        std::strncpy(dst.id, src.id, sizeof(dst.id) - 1);
        std::strncpy(dst.name, src.name, sizeof(dst.name) - 1);
        dst.english = dashboard_layout::effective_english(layout, dst.id, src.language == 1);
        dst.state_known = src.status.state_known; dst.running = src.status.running;
        dst.metrics_known = src.status.metrics_known; dst.bed_temperature_known = src.status.bed_temperature_known;
        dst.last_terminal_event_known = src.status.last_terminal_event_known;
        dst.percent = src.status.percent; dst.current_layer = src.status.current_layer;
        dst.total_layers = src.status.total_layers; dst.remaining_minutes = src.status.remaining_minutes;
        dst.bed_temperature_deci_c = src.status.bed_temperature_deci_c;
        dst.last_terminal_event_age_seconds = src.status.last_terminal_event_age_seconds;
        dst.stale = src.metadata.stale;
        dst.dynamic_ready = !src.metadata.stale && !src.metadata.error[0];
    }
    for (size_t i = 0; i < counts.gmail; ++i) {
        auto &dst = gmail_dst[i]; const auto &src = gmail_src[i];
        copy_id(dst, src); dst.valid = src.meta.valid; dst.unread_count = src.data.unread_count;
        dst.dynamic_ready = !src.meta.stale && !src.meta.error[0];
    }
    for (size_t i = 0; i < counts.ai; ++i) {
        auto &dst = ai_dst[i]; const auto &src = ai_src[i];
        copy_id(dst, src); dst.has_data = src.has_data;
        dst.dynamic_ready = !src.stale && !src.error[0];
        dst.language = dashboard_layout::effective_english(layout, dst.id, src.language == AiUsageLanguage::English)
            ? dashboard_status_renderer::Language::English : dashboard_status_renderer::Language::Chinese;
        dst.data.five_hour_used = src.data.five_hour_used;
        dst.data.seven_day_used = src.data.seven_day_used;
        dst.claude = src.claude;
        dst.data.five_hour_reset_at = src.data.five_hour_reset_at;
        dst.data.seven_day_reset_at = src.data.seven_day_reset_at;
        dst.data.has_five_hour = src.data.has_five_hour;
        dst.data.has_seven_day = src.data.has_seven_day;
    }
    for (size_t i = 0; i < counts.weather; ++i) {
        auto &dst = weather_dst[i]; const auto &src = weather_src[i];
        std::strncpy(dst.id, src.config.id, sizeof(dst.id) - 1);
        std::strncpy(dst.city, src.config.city, sizeof(dst.city) - 1);
        dst.english = dashboard_layout::effective_english(layout, dst.id, src.config.language == WeatherLanguage::English);
        dst.fahrenheit = src.config.temperature_unit == WeatherTemperatureUnit::Fahrenheit;
        dst.valid = src.hasData && src.meta.valid;
        dst.dynamic_ready = !src.meta.stale && !src.meta.error[0] && !src.lastError[0];
        std::strncpy(dst.temperature, src.data.temperature, sizeof(dst.temperature) - 1);
        std::strncpy(dst.condition, src.data.condition, sizeof(dst.condition) - 1);
        std::strncpy(dst.humidity, src.data.humidity, sizeof(dst.humidity) - 1);
        std::strncpy(dst.wind, src.data.windScale, sizeof(dst.wind) - 1);
        std::strncpy(dst.aqi, src.data.aqi, sizeof(dst.aqi) - 1);
        std::strncpy(dst.aqi_category, src.data.aqiCategory, sizeof(dst.aqi_category) - 1);
        std::strncpy(dst.icon, src.data.icon, sizeof(dst.icon) - 1);
        dst.hour_count = static_cast<uint8_t>(std::min<size_t>(src.data.forecastCount, 4));
        for (size_t h = 0; h < dst.hour_count; ++h) {
            std::strncpy(dst.hours[h].time, src.data.forecast[h].time, sizeof(dst.hours[h].time) - 1);
            std::strncpy(dst.hours[h].temperature, src.data.forecast[h].temperature, sizeof(dst.hours[h].temperature) - 1);
            std::strncpy(dst.hours[h].icon, src.data.forecast[h].icon, sizeof(dst.hours[h].icon) - 1);
        }
    }
    for (size_t i = 0; i < counts.agenda; ++i) {
        auto &dst = agenda_dst[i]; const auto &src = agenda_src[i];
        std::strncpy(dst.id, src.id, sizeof(dst.id) - 1);
        dst.english = dashboard_layout::effective_english(layout, dst.id, src.settings.language == AgendaLanguage::English);
        dst.valid = src.data.valid && src.meta.valid;
        dst.dynamic_ready = !src.meta.stale && !src.meta.error[0];
        dst.completed_count = src.data.completed_count;
        dst.total_count = src.data.total_count;
        dst.pending_count = src.data.pending_count;
        uint8_t order[AGENDA_TODAY_MAX_ITEMS]{};
        size_t pending = 0;
        for (size_t a = 0; a < std::min<size_t>(src.data.item_count, AGENDA_TODAY_MAX_ITEMS); ++a)
            if (!src.data.items[a].completed) order[pending++] = static_cast<uint8_t>(a);
        for (size_t a = 1; a < pending; ++a) {
            const uint8_t selected = order[a]; size_t b = a;
            const auto &item = src.data.items[selected];
            while (b) {
                const auto &prev = src.data.items[order[b - 1]];
                const bool before = item.overdue != prev.overdue ? item.overdue > prev.overdue :
                    bool(item.due_time[0]) != bool(prev.due_time[0]) ? bool(item.due_time[0]) :
                    std::strcmp(item.due_time, prev.due_time) < 0;
                if (!before) break;
                order[b] = order[b - 1]; --b;
            }
            order[b] = selected;
        }
        const bool overflow = pending > 4 || src.data.pending_count > 4;
        dst.item_count = static_cast<uint8_t>(std::min<size_t>(pending, overflow ? 3 : 4));
        for (size_t a = 0; a < dst.item_count; ++a) {
            const auto &from = src.data.items[order[a]]; auto &to = dst.items[a];
            std::strncpy(to.title, from.title, sizeof(to.title) - 1);
            if (from.due_time[0] && std::strcmp(from.due_date, src.data.date) == 0)
                std::memcpy(to.time, from.due_time, std::min<size_t>(5, sizeof(to.time) - 1));
            to.completed = from.completed != 0; to.overdue = from.overdue != 0;
            to.high_priority = from.highest_priority != 0;
        }
    }

    if ((need_calendar || need_lunar) && time_service_is_synchronized()) {
        time_t utc = 0;
        int32_t microseconds = 0;
        struct tm local{};
        if (time_service_get_utc(utc, microseconds) &&
            time_service_to_local(utc, "Asia/Shanghai", local) == ESP_OK) {
            const int year = local.tm_year + 1900;
            const int month = local.tm_mon + 1;
            const uint8_t month_days = days_in_month(year, month);
            const int weekday_sunday_first = (local.tm_wday - ((local.tm_mday - 1) % 7) + 7) % 7;
            const uint8_t weekday_monday_first = uint8_t((weekday_sunday_first + 6) % 7);
            for (size_t index = 0; need_calendar && index < counts.calendars; ++index) {
                auto &dst = calendar_dst[index];
                dst.year = static_cast<int16_t>(year);
                dst.month = static_cast<uint8_t>(month);
                dst.today = static_cast<uint8_t>(local.tm_mday);
                dst.weekday_first_monday = weekday_monday_first;
                dst.days_in_month = month_days;
                dst.valid = month_days != 0;
            }
            if (need_lunar) {
                lunar_almanac_data::DayView date{};
                if (lunar_almanac_data::lookup(year, month, local.tm_mday, date) == ESP_OK) {
                    lunar_almanac_data::TextView year_gan_zhi{}, zodiac{}, month_gan_zhi{}, day_gan_zhi{};
                    lunar_almanac_data::DeityView day_deity{};
                    const bool day_source_valid = lunar_almanac_data::token(date.year_gan_zhi_token, year_gan_zhi) == ESP_OK &&
                        lunar_almanac_data::year_zodiac(date, zodiac) == ESP_OK &&
                        lunar_almanac_data::token(date.month_gan_zhi_token, month_gan_zhi) == ESP_OK &&
                        lunar_almanac_data::token(date.day_gan_zhi_token, day_gan_zhi) == ESP_OK &&
                        lunar_almanac_data::day_deity(date, day_deity) == ESP_OK;
                    static constexpr const char *BRANCHES[] = {"子","丑","寅","卯","辰","巳","午","未","申","酉","戌","亥"};
                    uint8_t current_hour = 0;
                    lunar_almanac_data::DeityView current_deity{};
                    const bool current_hour_valid =
                        lunar_almanac_data::shichen_index_for_local_hour(static_cast<uint8_t>(local.tm_hour), current_hour) == ESP_OK &&
                        lunar_almanac_data::hour_deity(date, current_hour, current_deity) == ESP_OK;
                    for (size_t instance = 0; instance < counts.lunar; ++instance) {
                        auto &dst = lunar_dst[instance];
                        bool protected_valid = day_source_valid && dashboard_format_lunar_date(
                            date.lunar_month, date.lunar_day, dst.lunar_date, sizeof(dst.lunar_date));
                        char year_text[16]{}, zodiac_name[12]{};
                        if (protected_valid) protected_valid = copy_text_view(year_gan_zhi, year_text, sizeof(year_text)) &&
                            copy_text_view(zodiac, zodiac_name, sizeof(zodiac_name));
                        if (protected_valid) {
                            const int count = std::snprintf(dst.zodiac, sizeof(dst.zodiac), "%s年 属%s", year_text, zodiac_name);
                            protected_valid = count > 0 && size_t(count) < sizeof(dst.zodiac);
                        }
                        char month_text[16]{}, day_text[16]{};
                        if (protected_valid) protected_valid = copy_text_view(month_gan_zhi, month_text, sizeof(month_text)) &&
                            copy_text_view(day_gan_zhi, day_text, sizeof(day_text));
                        if (protected_valid) {
                            const int count = std::snprintf(dst.gan_zhi, sizeof(dst.gan_zhi), "%s月 %s日", month_text, day_text);
                            protected_valid = count > 0 && size_t(count) < sizeof(dst.gan_zhi);
                        }
                        if (protected_valid) protected_valid = copy_text_view(day_deity.category, dst.day_category, sizeof(dst.day_category)) &&
                            copy_lunar_actions(date.yi, dst.yi, dst.yi_count) && copy_lunar_actions(date.ji, dst.ji, dst.ji_count);
                        lunar_almanac_data::TextView occasion{};
                        if (protected_valid && date.festivals.count) {
                            protected_valid = lunar_almanac_data::list_token(date.festivals, 0, occasion) == ESP_OK &&
                                copy_text_view(occasion, dst.festival, sizeof(dst.festival));
                        } else if (protected_valid && date.solar_terms.count) {
                            protected_valid = lunar_almanac_data::list_token(date.solar_terms, 0, occasion) == ESP_OK &&
                                copy_text_view(occasion, dst.solar_term, sizeof(dst.solar_term));
                        }
                        dst.protected_valid = protected_valid;

                        bool hours_valid = protected_valid && current_hour_valid &&
                            copy_text_view(day_deity.name, dst.day_deity, sizeof(dst.day_deity)) &&
                            copy_text_view(day_deity.luck, dst.day_luck, sizeof(dst.day_luck)) &&
                            copy_text_view(current_deity.name, dst.current_deity, sizeof(dst.current_deity)) &&
                            copy_text_view(current_deity.luck, dst.current_luck, sizeof(dst.current_luck)) &&
                            copy_text_view(current_deity.luck, dst.hours[current_hour].luck, sizeof(dst.hours[current_hour].luck));
                        if (hours_valid) {
                            std::strncpy(dst.current_branch, BRANCHES[current_hour], sizeof(dst.current_branch) - 1);
                            dst.hours[current_hour].current = true;
                            for (uint8_t h = 0; h < 12 && hours_valid; ++h) {
                                auto &hour = dst.hours[h];
                                std::strncpy(hour.branch, BRANCHES[h], sizeof(hour.branch) - 1);
                                lunar_almanac_data::DeityView deity{};
                                hours_valid = lunar_almanac_data::hour_deity(date, h, deity) == ESP_OK &&
                                    copy_text_view(deity.luck, hour.luck, sizeof(hour.luck));
                            }
                        }
                        dst.valid = protected_valid && hours_valid;
                    }
                }
            }
        }
    }

    out.views.clocks = clock_dst; out.views.clock_count = counts.clocks;
    out.views.countdowns = countdown_dst; out.views.countdown_count = counts.countdowns;
    out.views.quotes = quote_dst; out.views.quote_count = counts.quotes;
    out.views.printers = printer_dst; out.views.printer_count = counts.printers;
    out.views.gmail = gmail_dst; out.views.gmail_count = counts.gmail;
    out.views.ai_usage = ai_dst; out.views.ai_usage_count = counts.ai;
    out.views.weather = weather_dst; out.views.weather_count = counts.weather;
    out.views.agenda = agenda_dst; out.views.agenda_count = counts.agenda;
    out.views.calendars = calendar_dst; out.views.calendar_count = counts.calendars;
    out.views.lunar = lunar_dst; out.views.lunar_count = counts.lunar;
    ESP_LOGD(TAG, "Captured current scene views: bytes=%u clocks=%u countdowns=%u quotes=%u printers=%u gmail=%u ai=%u",
        static_cast<unsigned>(total), static_cast<unsigned>(counts.clocks),
        static_cast<unsigned>(counts.countdowns), static_cast<unsigned>(counts.quotes),
        static_cast<unsigned>(counts.printers), static_cast<unsigned>(counts.gmail),
        static_cast<unsigned>(counts.ai));
    return ESP_OK;
}
} // namespace dashboard_scene_data
