#include "dashboard_fonts.hpp"

#include <algorithm>
#include <cstring>

namespace dashboard_fonts {
namespace {
constexpr size_t bundle_header_bytes = 16;
constexpr size_t bundle_entry_bytes = 64;
constexpr size_t mspf_header_bytes = 12;
constexpr size_t mspf_record_bytes = 20;

uint16_t le16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t le32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint32_t fingerprint(const uint8_t *data, size_t bytes) {
    uint32_t value = 2166136261U;
    for (size_t i = 0; i < bytes; ++i) value = (value ^ data[i]) * 16777619U;
    return value ? value : 1U;
}
int16_t sle16(const uint8_t *p) { return static_cast<int16_t>(le16(p)); }
bool range_ok(size_t offset, size_t length, size_t total) {
    return offset <= total && length <= total - offset;
}
size_t row_bytes(uint16_t width) {
    return (size_t(width) + 7U) / 8U;
}

bool validate_pack(FontView &font) {
    const uint8_t *p = font.pack;
    const size_t n = font.pack_bytes;
    if (!p || n < mspf_header_bytes || std::memcmp(p, "MSPF", 4) != 0 || p[4] != 1 ||
        p[5] != font.bpp || p[6] != font.nominal || p[7] != 0 || le32(p + 8) != font.glyph_count ||
        font.bpp != 1 || font.nominal == 0 || font.glyph_count == 0) return false;
    if (font.glyph_count > (n - mspf_header_bytes) / mspf_record_bytes) return false;
    const size_t records_size = size_t(font.glyph_count) * mspf_record_bytes;
    if (!range_ok(mspf_header_bytes, records_size, n)) return false;
    font.records_offset = mspf_header_bytes;
    font.payload_offset = mspf_header_bytes + records_size;
    uint32_t previous_codepoint = 0;
    for (uint32_t i = 0; i < font.glyph_count; ++i) {
        const uint8_t *record = p + font.records_offset + size_t(i) * mspf_record_bytes;
        const uint32_t codepoint = le32(record);
        const uint32_t bitmap_offset = le32(record + 4);
        const uint16_t width = le16(record + 8), height = le16(record + 10);
        // N64's Source Sans glyphs exceed 64 pixels in em coordinates even
        // though their visible ink is 64px high; keep the documented screen
        // bound at 128 for bearings and accents.
        if ((i && codepoint <= previous_codepoint) || width > 128 || height > 128) return false;
        previous_codepoint = codepoint;
        const size_t payload_size = row_bytes(width) * height;
        const size_t payload_bytes = n - font.payload_offset;
        if (bitmap_offset > payload_bytes || payload_size > payload_bytes - bitmap_offset) return false;
    }
    return true;
}

uint32_t decode_one(const uint8_t *s, size_t remaining, size_t &length) {
    const uint8_t a = s[0];
    if (a < 0x80) { length = 1; return a; }
    if (remaining >= 2 && a >= 0xC2 && a <= 0xDF && (s[1] & 0xC0) == 0x80) {
        length = 2; return ((a & 0x1F) << 6) | (s[1] & 0x3F);
    }
    if (remaining >= 3 && a >= 0xE0 && a <= 0xEF && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        const uint32_t cp = ((a & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) { length = 3; return cp; }
    }
    if (remaining >= 4 && a >= 0xF0 && a <= 0xF4 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        const uint32_t cp = ((a & 7) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) { length = 4; return cp; }
    }
    length = 1;
    return 0xFFFD;
}

bool black_at(const GlyphView &g, unsigned x, unsigned y) {
    return (g.bitmap[size_t(y) * row_bytes(g.width) + x / 8] & (0x80U >> (x % 8))) != 0;
}

void extend_bounds(Bounds &bounds, int x, int y) {
    if (!bounds.valid) {
        bounds = {int16_t(x), int16_t(y), 1, 1, true};
        return;
    }
    const int left = bounds.x < x ? bounds.x : x;
    const int top = bounds.y < y ? bounds.y : y;
    const int right = int(bounds.x) + bounds.w - 1 > x ? int(bounds.x) + bounds.w - 1 : x;
    const int bottom = int(bounds.y) + bounds.h - 1 > y ? int(bounds.y) + bounds.h - 1 : y;
    bounds = {int16_t(left), int16_t(top), uint16_t(right - left + 1), uint16_t(bottom - top + 1), true};
}
} // namespace

bool open(const uint8_t *bundle, size_t bytes, Catalog &out) {
    out = {};
    if (!bundle || bytes < bundle_header_bytes || std::memcmp(bundle, "MSDB", 4) != 0 || le16(bundle + 4) != 2)
        return false;
    const uint16_t count = le16(bundle + 6);
    const uint32_t directory_bytes = le32(bundle + 8), total_bytes = le32(bundle + 12);
    if (!count || count > max_fonts || directory_bytes != size_t(count) * bundle_entry_bytes ||
        total_bytes != bytes || !range_ok(bundle_header_bytes, directory_bytes, total_bytes)) return false;
    size_t bounds_offset = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *entry = bundle + bundle_header_bytes + i * bundle_entry_bytes;
        auto &font = out.fonts[i];
        std::memcpy(font.name, entry, sizeof(font.name));
        if (!std::memchr(font.name, 0, sizeof(font.name))) return false;
        const uint32_t offset = le32(entry + 16), length = le32(entry + 20), glyphs = le32(entry + 24);
        const uint32_t packed_profile = le32(entry + 28);
        const uint8_t nominal = uint8_t(packed_profile & 0xFF), bpp = uint8_t(packed_profile >> 8);
        if (!*font.name || !range_ok(offset, length, total_bytes) || offset < bundle_header_bytes + directory_bytes ||
            !glyphs || bpp != 1 || !nominal) return false;
        for (size_t previous = 0; previous < i; ++previous)
            if (std::strcmp(out.fonts[previous].name, font.name) == 0) return false;
        bounds_offset = std::max(bounds_offset, size_t(offset) + size_t(length));
        font.pack = bundle + offset;
        font.pack_bytes = length;
        font.glyph_count = glyphs;
        font.nominal = nominal;
        font.bpp = bpp;
        if (!validate_pack(font)) return false;
        font.fingerprint = fingerprint(font.pack, font.pack_bytes);
        for (size_t previous = 0; previous < i; ++previous) {
            const auto &other = out.fonts[previous];
            const size_t begin = offset, end = begin + length;
            const size_t other_begin = size_t(other.pack - bundle), other_end = other_begin + other.pack_bytes;
            if (begin < other_end && other_begin < end) return false;
        }
    }
    // Version 2 stores four glyph-local ink bounds bytes per glyph, in directory order.
    // Bounds preserve layout metrics independently of the one-bit display mask.
    bounds_offset = (bounds_offset + 3U) & ~size_t(3);
    for (size_t i = 0; i < count; ++i) {
        auto &font = out.fonts[i];
        const size_t bounds_bytes = size_t(font.glyph_count) * 4U;
        if (!range_ok(bounds_offset, bounds_bytes, bytes)) return false;
        font.ink_bounds = bundle + bounds_offset;
        for (size_t j = 0; j < font.glyph_count; ++j) {
            const uint8_t *record = font.pack + font.records_offset + j * mspf_record_bytes;
            const uint8_t *box = font.ink_bounds + j * 4U;
            if ((box[2] == 0) != (box[3] == 0) ||
                unsigned(box[0]) + box[2] > le16(record + 8) ||
                unsigned(box[1]) + box[3] > le16(record + 10)) return false;
        }
        bounds_offset += bounds_bytes;
    }
    out.count = count;
    return true;
}

bool open_pack(const uint8_t *pack, size_t bytes, FontView &out) {
    out = {};
    if (!pack || bytes < mspf_header_bytes) return false;
    out.pack = pack;
    out.pack_bytes = bytes;
    out.bpp = pack[5];
    out.nominal = pack[6];
    out.glyph_count = le32(pack + 8);
    if (!validate_pack(out)) { out = {}; return false; }
    out.fingerprint = fingerprint(pack, bytes);
    return true;
}

const FontView *find(const Catalog &catalog, const char *name) {
    if (!name) return nullptr;
    for (size_t i = 0; i < catalog.count; ++i)
        if (std::strcmp(catalog.fonts[i].name, name) == 0) return &catalog.fonts[i];
    return nullptr;
}

bool glyph(const FontView &font, uint32_t codepoint, GlyphView &out) {
    out = {};
    if (font.custom_lookup) return font.custom_lookup(font, codepoint, out);
    uint32_t low = 0, high = font.glyph_count;
    while (low < high) {
        const uint32_t mid = low + (high - low) / 2;
        const uint8_t *record = font.pack + font.records_offset + size_t(mid) * mspf_record_bytes;
        const uint32_t cp = le32(record);
        if (cp < codepoint) low = mid + 1;
        else high = mid;
    }
    if (low >= font.glyph_count) return false;
    const uint8_t *record = font.pack + font.records_offset + size_t(low) * mspf_record_bytes;
    if (le32(record) != codepoint) return false;
    const uint32_t bitmap_offset = le32(record + 4);
    out.bitmap = font.pack + font.payload_offset + bitmap_offset;
    out.width = le16(record + 8); out.height = le16(record + 10);
    out.left = sle16(record + 12); out.top = sle16(record + 14); out.advance = sle16(record + 16);
    out.bpp = font.bpp;
    if (font.ink_bounds) out.ink_bounds = font.ink_bounds + size_t(low) * 4U;
    return out.advance >= 0;
}

int16_t draw_utf8(const FontView &primary, const FontView *fallback,
                  const char *text, int16_t x, int16_t baseline,
                  PixelSink sink, void *context, Bounds *ink_bounds) {
    if (ink_bounds) *ink_bounds = {};
    if (!text || !sink) return x;
    Bounds bounds{};
    int cursor = x;
    const auto draw_glyph = [&](const GlyphView &g, int origin_x) {
        const int left = origin_x + g.left, top = baseline + g.top;
        if (g.ink_bounds && g.ink_bounds[2]) {
            const int x0 = left + g.ink_bounds[0], y0 = top + g.ink_bounds[1];
            extend_bounds(bounds, x0, y0);
            extend_bounds(bounds, x0 + g.ink_bounds[2] - 1, y0 + g.ink_bounds[3] - 1);
        }
        for (unsigned y = 0; y < g.height; ++y) for (unsigned x = 0; x < g.width; ++x) {
            if (!black_at(g, x, y)) continue;
            const int px = left + int(x), py = top + int(y);
            sink(context, int16_t(px), int16_t(py), 0);
            if (!g.ink_bounds) extend_bounds(bounds, px, py);
        }
    };
    const auto *s = reinterpret_cast<const uint8_t *>(text);
    const size_t text_bytes = std::strlen(text);
    size_t offset = 0;
    while (offset < text_bytes) {
        size_t consumed = 0;
        const uint32_t cp = decode_one(s + offset, text_bytes - offset, consumed);
        GlyphView g{};
        if (glyph(primary, cp, g)) {
            draw_glyph(g, cursor); cursor += g.advance;
        } else if (fallback && glyph(*fallback, cp, g)) {
            draw_glyph(g, cursor); cursor += g.advance;
        } else {
            // Explicit terminal tofu: fixed native-size square outline. It is
            // deterministic and never borrows an unrelated raster font.
            const int size = primary.nominal;
            for (int q = 0; q < size; ++q) {
                const int top = baseline - size;
                const int bottom = baseline - 1;
                const int side_y = baseline - size + q;
                sink(context, int16_t(cursor + q), int16_t(top), 0);
                sink(context, int16_t(cursor + q), int16_t(bottom), 0);
                sink(context, int16_t(cursor), int16_t(side_y), 0);
                sink(context, int16_t(cursor + size - 1), int16_t(side_y), 0);
                extend_bounds(bounds, cursor + q, top);
                extend_bounds(bounds, cursor + q, bottom);
                extend_bounds(bounds, cursor, side_y);
                extend_bounds(bounds, cursor + size - 1, side_y);
            }
            cursor += size;
        }
        offset += consumed;
    }
    if (ink_bounds) *ink_bounds = bounds;
    return int16_t(cursor);
}
} // namespace dashboard_fonts
