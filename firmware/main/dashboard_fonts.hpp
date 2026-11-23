#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dashboard_fonts {
constexpr size_t max_fonts = 30;

struct FontView;
struct GlyphView;
using GlyphLookup = bool (*)(const FontView &, uint32_t, GlyphView &);

struct FontView {
    char name[16]{};
    const uint8_t *pack = nullptr;
    const uint8_t *ink_bounds = nullptr;
    size_t pack_bytes = 0;
    uint32_t fingerprint = 0;
    uint32_t glyph_count = 0;
    uint32_t records_offset = 0;
    uint32_t payload_offset = 0;
    uint8_t bpp = 0;
    uint8_t nominal = 0;
    GlyphLookup custom_lookup = nullptr;
    void *custom_context = nullptr;
};

struct Catalog {
    std::array<FontView, max_fonts> fonts{};
    size_t count = 0;
};

struct GlyphView {
    const uint8_t *bitmap = nullptr;
    const uint8_t *ink_bounds = nullptr;
    uint16_t width = 0, height = 0;
    int16_t left = 0, top = 0, advance = 0;
    uint8_t bpp = 0;
};

struct Bounds {
    int16_t x = 0, y = 0;
    uint16_t w = 0, h = 0;
    bool valid = false;
};

using PixelSink = void (*)(void *context, int16_t x, int16_t y, uint8_t gray_level);

bool open(const uint8_t *bundle, size_t bytes, Catalog &out);
bool open_pack(const uint8_t *pack, size_t bytes, FontView &out);
const FontView *find(const Catalog &catalog, const char *name);
bool glyph(const FontView &font, uint32_t codepoint, GlyphView &out);
int16_t draw_utf8(const FontView &primary, const FontView *fallback,
                  const char *text, int16_t x, int16_t baseline,
                  PixelSink sink, void *context, Bounds *ink_bounds = nullptr);
} // namespace dashboard_fonts
