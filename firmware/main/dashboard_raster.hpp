#pragma once

#include "dashboard_fonts.hpp"
#include <cstddef>
#include <cstdint>

namespace dashboard_raster {
constexpr size_t width = 800, height = 480;
constexpr size_t gray2_bytes = width * height / 4;
constexpr size_t mono1_bytes = width * height / 8;

// Caller owns both fixed-size frame buffers. GRAY2 uses 00=black, 01/10=gray,
// 11=white; MONO1 uses MSB-first, 1=black. No scaling or allocation occurs.
bool begin_gray2(uint8_t *frame, size_t bytes);
// GRAY2: 0=black, 1/2=gray, 3=white. Rectangles are half-open and rejected
// without writes when they cross the 800x480 frame or use an invalid level.
bool fill_gray2(uint8_t *frame, size_t bytes, uint16_t x, uint16_t y,
                uint16_t w, uint16_t h, uint8_t level);
bool gradient_gray2(uint8_t *frame, size_t bytes, uint16_t x, uint16_t y,
                    uint16_t w, uint16_t h, uint8_t first_level,
                    uint8_t last_level, bool horizontal);
bool extract_black_ink(const uint8_t *gray2, size_t gray_bytes,
                       uint8_t *mono1, size_t mono_bytes);
} // namespace dashboard_raster
