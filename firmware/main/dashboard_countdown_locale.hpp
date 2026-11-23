#pragma once

#include "dashboard_countdown_renderer.hpp"
#include <cstdio>
#include <cstring>

namespace dashboard_countdown_locale {
struct State { bool today, cumulative, milestone; int32_t days; const char *preset; };

template<size_t N> bool copy(char (&out)[N], const char *value) {
    const size_t length = std::strlen(value);
    if (length >= N) return false;
    std::memcpy(out, value, length + 1); return true;
}

// Pure translation of the existing derived values. No configuration, clock,
// network or storage work happens in this presentation step.
inline bool english(dashboard_countdown_renderer::CountdownView &view, const State &state) {
    const char *preset = state.preset ? state.preset : "";
    struct Preset { const char *id, *zh, *en; };
    static constexpr Preset presets[] = {
        {"gaokao", "高考", "College Entrance Exam"}, {"birthday", "生日", "Birthday"},
        {"wedding", "结婚纪念日", "Wedding Anniversary"}, {"together", "在一起", "Together Since"},
    };
    for (const auto &entry : presets)
        if (std::strcmp(preset, entry.id) == 0 && std::strcmp(view.title, entry.zh) == 0 && !copy(view.title, entry.en)) return false;
    if (!view.valid) return true;
    if (state.today) {
        const char *phrase = std::strcmp(preset, "gaokao") == 0 ? "Good luck!" :
            std::strcmp(preset, "birthday") == 0 ? "Happy Birthday!" :
            (std::strcmp(preset, "wedding") == 0 || std::strcmp(preset, "together") == 0) ? "Happy Anniversary!" : "";
        return copy(view.number, "Today") && copy(view.footer_left, phrase);
    }
    char buffer[64]{}; unsigned a=0,b=0; int consumed=0;
    const auto full = [&](int assignments) { return assignments > 0 && consumed > 0 && size_t(consumed) == std::strlen(view.side); };
    if (full(std::sscanf(view.side, "%u岁%n", &a, &consumed))) std::snprintf(buffer, sizeof(buffer), "Age %u", a);
    else if ((consumed=0, full(std::sscanf(view.side, "第 %u 年%n", &a, &consumed)))) std::snprintf(buffer, sizeof(buffer), "Year %u", a);
    else if ((consumed=0, full(std::sscanf(view.side, "约 %u 周%n", &a, &consumed)))) std::snprintf(buffer, sizeof(buffer), "~%u weeks", a);
    else if ((consumed=0, full(std::sscanf(view.side, "%u年%u个月%n", &a, &b, &consumed))) ||
             (consumed=0, full(std::sscanf(view.side, "%u年%u月%n", &a, &b, &consumed)))) std::snprintf(buffer, sizeof(buffer), "%u years, %u months", a, b);
    else if ((consumed=0, full(std::sscanf(view.side, "%u个月%u天%n", &a, &b, &consumed))) ||
             (consumed=0, full(std::sscanf(view.side, "%u月%u天%n", &a, &b, &consumed)))) std::snprintf(buffer, sizeof(buffer), "%u months, %u days", a, b);
    if (buffer[0] && !copy(view.side, buffer)) return false;
    if (state.cumulative && state.milestone) {
        const bool years = std::strcmp(view.unit, "周年") == 0;
        return copy(view.prefix, years ? "Year" : "Day") && copy(view.unit, "") &&
            copy(view.footer_left, "Milestone reached") && copy(view.footer_right, "");
    }
    if (state.cumulative) {
        if (!copy(view.prefix, "For") || !copy(view.unit, "days")) return false;
        consumed=0;
        if (std::sscanf(view.footer_left, "下一个 %u 天%n", &a, &consumed)==1 && consumed>0 && size_t(consumed)==std::strlen(view.footer_left)) {
            std::snprintf(buffer, sizeof(buffer), "Next %u-day milestone", a); if (!copy(view.footer_left, buffer)) return false;
        } else {
            consumed=0;
            if (std::sscanf(view.footer_left, "距离 %u 周年%n", &a, &consumed)==1 && consumed>0 && size_t(consumed)==std::strlen(view.footer_left)) {
                std::snprintf(buffer, sizeof(buffer), "%u-year anniversary", a); if (!copy(view.footer_left, buffer)) return false;
            }
        }
        consumed=0;
        if (std::sscanf(view.footer_right, "还有 %u 天%n", &a, &consumed)==1 && consumed>0 && size_t(consumed)==std::strlen(view.footer_right)) {
            std::snprintf(buffer, sizeof(buffer), "%u days left", a); if (!copy(view.footer_right, buffer)) return false;
        }
        return true;
    }
    if (!copy(view.prefix, "In") || !copy(view.unit, state.days == 1 ? "day" : "days")) return false;
    unsigned month=0, day=0; consumed=0;
    if (std::sscanf(view.footer_left, "上次 %u.%u%n", &month, &day, &consumed)==2 && consumed>0 && size_t(consumed)==std::strlen(view.footer_left)) {
        std::snprintf(buffer, sizeof(buffer), "Last %02u.%02u", month, day); if (!copy(view.footer_left, buffer)) return false;
    } else {
        consumed=0;
        if (std::sscanf(view.footer_left, "自 %u.%u 开始%n", &month, &day, &consumed)==2 && consumed>0 && size_t(consumed)==std::strlen(view.footer_left)) {
            std::snprintf(buffer, sizeof(buffer), "Since %02u.%02u", month, day); if (!copy(view.footer_left, buffer)) return false;
        }
    }
    consumed=0;
    if (std::sscanf(view.footer_right, "已过 %u%%%n", &a, &consumed)==1 && consumed>0 && size_t(consumed)==std::strlen(view.footer_right)) {
        std::snprintf(buffer, sizeof(buffer), "%u%% elapsed", a); if (!copy(view.footer_right, buffer)) return false;
    }
    return true;
}
} // namespace dashboard_countdown_locale
