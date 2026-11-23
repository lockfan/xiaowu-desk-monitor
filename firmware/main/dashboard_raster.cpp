#include "dashboard_raster.hpp"

namespace dashboard_raster {
namespace {
void put_pixel(uint8_t *frame, int16_t x, int16_t y, uint8_t gray_level) {
    if (x < 0 || y < 0 || size_t(x) >= width || size_t(y) >= height || gray_level > 3) return;
    const size_t pixel = size_t(y) * width + size_t(x);
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    const uint8_t mask = uint8_t(3U << shift);
    frame[pixel >> 2] = uint8_t((frame[pixel >> 2] & ~mask) | (gray_level << shift));
}

}

bool begin_gray2(uint8_t *frame, size_t bytes) {
    if (!frame || bytes != gray2_bytes) return false;
    for (size_t i = 0; i < bytes; ++i) frame[i] = 0xFF;
    return true;
}

bool fill_gray2(uint8_t *frame, size_t bytes, uint16_t x, uint16_t y,
                uint16_t w, uint16_t h, uint8_t level) {
    if (!frame || bytes != gray2_bytes || !w || !h || level > 3 ||
        unsigned(x) + w > width || unsigned(y) + h > height) return false;
    for (unsigned row = y; row < unsigned(y) + h; ++row)
        for (unsigned col = x; col < unsigned(x) + w; ++col)
            put_pixel(frame, static_cast<int16_t>(col), static_cast<int16_t>(row), level);
    return true;
}

bool gradient_gray2(uint8_t *frame, size_t bytes, uint16_t x, uint16_t y,
                    uint16_t w, uint16_t h, uint8_t first_level,
                    uint8_t last_level, bool horizontal) {
    if (!frame || bytes != gray2_bytes || !w || !h || first_level > 3 || last_level > 3 ||
        unsigned(x) + w > width || unsigned(y) + h > height) return false;
    const unsigned steps = horizontal ? w : h;
    for (unsigned i = 0; i < steps; ++i) {
        const int delta = int(last_level) - int(first_level);
        const unsigned denominator = steps > 1 ? steps - 1 : 1;
        const int offset = steps > 1 ? (delta * int(i) + (delta >= 0 ? int(denominator / 2) : -int(denominator / 2))) / int(denominator) : 0;
        const uint8_t level = static_cast<uint8_t>(int(first_level) + offset);
        if (horizontal) {
            if (!fill_gray2(frame, bytes, uint16_t(x + i), y, 1, h, level)) return false;
        } else if (!fill_gray2(frame, bytes, x, uint16_t(y + i), w, 1, level)) return false;
    }
    return true;
}

bool extract_black_ink(const uint8_t *gray2, size_t gray_bytes,
                       uint8_t *mono1, size_t mono_bytes) {
    if (!gray2 || !mono1 || gray_bytes != gray2_bytes || mono_bytes != mono1_bytes) return false;
    for (size_t i = 0; i < mono_bytes; ++i) mono1[i] = 0;
    for (size_t pixel = 0; pixel < width * height; ++pixel) {
        const unsigned gray_shift = 6U - unsigned(pixel & 3U) * 2U;
        const uint8_t gray = uint8_t((gray2[pixel >> 2] >> gray_shift) & 3U);
        if (gray == 0) mono1[pixel >> 3] |= uint8_t(0x80U >> (pixel & 7U));
    }
    return true;
}
} // namespace dashboard_raster
