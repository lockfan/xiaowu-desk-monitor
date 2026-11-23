#include "bambu_presentation.hpp"

#include <cstdio>

void bambu_format_last_event_age(bool known,
                                 uint32_t age_seconds,
                                 bool english,
                                 char *output,
                                 size_t output_size) {
    if (!output || output_size == 0) return;
    if (!known) {
        std::snprintf(output, output_size, english ? "Last: —" : "上次结束：—");
        return;
    }

    if (age_seconds < 3600U) {
        const uint32_t minutes = age_seconds / 60U == 0U ? 1U : age_seconds / 60U;
        if (english) std::snprintf(output, output_size, "Last: %lum ago", static_cast<unsigned long>(minutes));
        else std::snprintf(output, output_size, "上次结束：%lu分钟前", static_cast<unsigned long>(minutes));
        return;
    }
    if (age_seconds < 86400U) {
        const uint32_t hours = age_seconds / 3600U;
        if (english) std::snprintf(output, output_size, "Last: %luh ago", static_cast<unsigned long>(hours));
        else std::snprintf(output, output_size, "上次结束：%lu小时前", static_cast<unsigned long>(hours));
        return;
    }

    const uint32_t days = age_seconds / 86400U;
    if (english) std::snprintf(output, output_size, "Last: %lud ago", static_cast<unsigned long>(days));
    else std::snprintf(output, output_size, "上次结束：%lu天前", static_cast<unsigned long>(days));
}
