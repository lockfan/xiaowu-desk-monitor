#pragma once

#include <cstddef>
#include <cstdint>

namespace display_frame {

// GRAY2 stores four pixels per byte, MSB first. Equal bits in every 2-bit
// pixel mean only endpoint colors are present: 00=black, 11=white.
constexpr bool gray4_byte_is_black_or_white(uint8_t value) {
    return ((value ^ (value >> 1)) & 0x55U) == 0;
}

constexpr bool gray4_frame_is_black_or_white(const uint8_t *frame, size_t bytes) {
    if (!frame || bytes == 0) return false;
    for (size_t i = 0; i < bytes; ++i) {
        if (!gray4_byte_is_black_or_white(frame[i])) return false;
    }
    return true;
}

// MONO1 panel RAM uses 0 for white and 1 for black, MSB first. The caller
// must first confirm that every GRAY2 pixel is an endpoint (0 or 3).
constexpr uint8_t gray4_binary_to_mono1_byte(const uint8_t *frame, size_t monoByte) {
    uint8_t packed = 0;
    const size_t firstPixel = monoByte * 8;
    for (size_t bit = 0; bit < 8; ++bit) {
        const size_t pixel = firstPixel + bit;
        const uint8_t level = static_cast<uint8_t>((frame[pixel >> 2] >> (6 - ((pixel & 3) * 2))) & 0x03);
        packed = static_cast<uint8_t>((packed << 1) | (level == 0 ? 1U : 0U));
    }
    return packed;
}

} // namespace display_frame
