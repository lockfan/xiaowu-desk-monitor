#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

inline bool dashboard_format_lunar_date(int8_t lunar_month, uint8_t lunar_day, char *out, size_t capacity) {
    static constexpr const char *MONTHS[] = {"正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"};
    static constexpr const char *DAYS[] = {"初一","初二","初三","初四","初五","初六","初七","初八","初九","初十",
        "十一","十二","十三","十四","十五","十六","十七","十八","十九","二十",
        "廿一","廿二","廿三","廿四","廿五","廿六","廿七","廿八","廿九","三十"};
    const int month = lunar_month < 0 ? -int(lunar_month) : int(lunar_month);
    if (!out || !capacity || month < 1 || month > 12 || lunar_day < 1 || lunar_day > 30) return false;
    const int written = std::snprintf(out, capacity, "%s%s月%s", lunar_month < 0 ? "闰" : "", MONTHS[month - 1], DAYS[lunar_day - 1]);
    return written > 0 && static_cast<size_t>(written) < capacity;
}
