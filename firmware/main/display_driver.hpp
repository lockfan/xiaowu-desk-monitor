#pragma once
#include <cstdint>
#include "esp_err.h"
#include <cstddef>
#include "display_diff.hpp"

struct DisplayTiming {
    uint32_t write_ms = 0;
    uint32_t waveform_ms = 0;
    uint32_t total_ms = 0;
};

struct DisplayDetection {
    bool checked = false;
    bool present = false;
    bool busy_present = false;
    int busy_with_pullup = -1;
    int busy_with_pulldown = -1;
};

// Initialize mutex/state. Physical panel presence is assumed online by product policy.
void initialize_display_state();
// Park only the panel control pins at idle levels before other startup work.
// This does not initialize SPI, pulse RESET, write image RAM, or refresh.
esp_err_t park_display_interface_idle();
// Return the current assumed-online state. No panel commands are sent.
esp_err_t detect_display(DisplayDetection &result);
DisplayDetection get_display_detection();
// EPD037A02/E6 only. Display commands run only on an explicit show request.
esp_err_t display_six_color(const uint8_t *frame, size_t bytes, DisplayTiming &timing);
// GDEY075T7 UC8179 frame: 800x480, GRAY2 2bpp MSB-first, 96,000 bytes.
// Endpoint-only frames use the official MONO1 full waveform; other frames use FP4G four-gray.
esp_err_t display_gray4(const uint8_t *frame, size_t bytes, DisplayTiming &timing, uint32_t *generation = nullptr);
// Experimental manual MONO1 transaction. Partial requests require the last
// successful generation; any intervening panel operation invalidates it.
esp_err_t display_mono_demo(const uint8_t *old_frame, const uint8_t *new_frame,
                           display_diff::Windows windows, bool full,
                           uint32_t expected_generation, uint32_t &generation,
                           DisplayTiming &timing);
// Shared field refresh entry point for dashboard rendering. Index regions
// are complete white-clear/redraw units; pixel differences only suppress
// fields with no visible change. Protected gray/ink/divider regions are
// split safely or the request is rejected without touching the panel.
esp_err_t display_mono_fields(const uint8_t *old_frame, const uint8_t *new_frame,
                              const display_diff::Field *old_fields, size_t old_count,
                              const display_diff::Field *new_fields, size_t new_count,
                              const display_diff::Rect *protected_rects, size_t protected_count,
                              uint32_t expected_generation, uint32_t &generation,
                              DisplayTiming &timing);
void invalidate_display_baseline();
bool display_baseline_current(uint32_t generation);

