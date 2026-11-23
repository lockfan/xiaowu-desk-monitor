#pragma once

#include <algorithm>
#include <cstdint>

namespace dashboard_refresh_schedule {

// A first valid SNTP day after boot is a clock correction, not midnight. The
// boot path already initialized the display; only compare days after a known
// local day has been committed.
inline bool should_initialize_daily_gray(int32_t today, int32_t previous_day) {
    return today >= 0 && previous_day >= 0 && today > previous_day;
}

// Protected static content can change without changing the 3x6 layout
// revision (for example, first SNTP date correction or quote/title updates).
// Reinitialize only when its rendered fingerprint is missing or different.
inline bool protected_gray_changed(bool fingerprint_valid, bool same_fingerprint) {
    return !fingerprint_valid || !same_fingerprint;
}

// Return the remaining whole milliseconds before a staged display phase may
// advance. Elapsed time is supplied by a monotonic microsecond clock; rounding
// up prevents the next phase from starting early due to truncation.
inline uint32_t phase_wait_ms(int64_t elapsed_us, uint32_t minimum_elapsed_ms) {
    if (elapsed_us < 0) return minimum_elapsed_ms;
    const int64_t target_us = int64_t(minimum_elapsed_ms) * 1000;
    if (elapsed_us >= target_us) return 0;
    return static_cast<uint32_t>((target_us - elapsed_us + 999) / 1000);
}

// Schedule at the normal cadence except for the last interval before local
// midnight. This is pure arithmetic so the boundary behavior is host-testable.
inline uint32_t next_delay_ms(bool synchronized, int hour, int minute, int second,
                              int32_t microseconds, uint32_t cadence_ms,
                              uint32_t retry_ms, uint32_t minimum_ms = 20) {
    if (!synchronized || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 59 || microseconds < 0 || microseconds >= 1000000)
        return cadence_ms;
    const int64_t seconds_to_midnight = (24LL - hour) * 3600LL -
        int64_t(minute) * 60LL - second;
    const int64_t microseconds_to_midnight = seconds_to_midnight * 1000000LL - microseconds;
    if (microseconds_to_midnight <= 0) return retry_ms;
    const int64_t until_midnight_ms = (microseconds_to_midnight + 999LL) / 1000LL;
    return static_cast<uint32_t>(std::min<int64_t>(cadence_ms,
        std::max<int64_t>(minimum_ms, until_midnight_ms)));
}

} // namespace dashboard_refresh_schedule
