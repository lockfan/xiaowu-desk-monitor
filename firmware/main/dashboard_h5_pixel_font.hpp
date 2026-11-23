#pragma once
#include "dashboard_fonts.hpp"

namespace dashboard_h5_pixel_font {
// Owned by one render. Scratch is borrowed from the not-yet-exported MONO buffer.
struct State {
    const uint8_t *data = nullptr;
    size_t bytes = 0;
    uint8_t *scratch = nullptr;
    size_t scratch_bytes = 0;
    uint32_t pages = 0;
    uint32_t cached_page = 0xffffffffU;
    uint16_t cached_length = 0;
    uint8_t glyph_bitmap[128]{};
};
bool open(State &state, dashboard_fonts::FontView &font, const uint8_t *data, size_t bytes,
          uint8_t *scratch, size_t scratch_bytes);
bool unpack(const uint8_t *input, size_t compressed, uint8_t *output, size_t expanded);
}
