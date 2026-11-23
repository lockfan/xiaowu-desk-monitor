#include "dashboard_canvas.hpp"

#include "dashboard_raster.hpp"
#include <algorithm>
#include <cstring>

namespace dashboard_canvas {
namespace {
bool frame_valid(const Canvas &canvas) {
    return canvas.gray2 && canvas.gray2_bytes == dashboard_raster::gray2_bytes &&
           canvas.fields && canvas.field_capacity != 0 &&
           canvas.protected_rects && canvas.protected_capacity != 0;
}

display_diff::Field *find_or_add(Canvas &canvas,
                                 const dashboard_field_index::Component &component,
                                 uint32_t field_id, uint32_t render_revision) {
    if (!frame_valid(canvas) || !component.instance_key || !field_id ||
        component.pixels.empty()) return nullptr;
    for (size_t i = 0; i < canvas.field_count; ++i) {
        auto &field = canvas.fields[i];
        if (field.instance_id == component.instance_key && field.field_id == field_id) {
            if (field.layout_revision != component.layout_revision ||
                field.component.column != component.grid.column ||
                field.component.row != component.grid.row ||
                field.component.columns != component.grid.columns ||
                field.component.rows != component.grid.rows) return nullptr;
            field.render_revision = render_revision;
            return &field;
        }
    }
    if (canvas.field_count >= canvas.field_capacity) return nullptr;
    auto &field = canvas.fields[canvas.field_count++];
    field = {};
    field.instance_id = component.instance_key;
    field.field_id = field_id;
    field.layout_revision = component.layout_revision;
    field.component = component.grid;
    field.render_revision = render_revision;
    return &field;
}

bool valid_local(const dashboard_field_index::Component &component,
                 display_diff::Rect local) {
    if (local.empty()) return false;
    const auto mapped = dashboard_field_index::screen_region(component, local);
    return display_diff::valid(mapped);
}

struct DrawContext { Canvas *canvas; bool invert; };
struct FitContext { DrawContext draw; int origin; int numerator; int denominator; };
uint32_t effective_revision(uint32_t revision, const dashboard_fonts::FontView &primary,
                            const dashboard_fonts::FontView *fallback) {
    uint32_t value = 2166136261U;
    const uint32_t inputs[] = {revision, primary.fingerprint,
        fallback ? fallback->fingerprint : 0U, primary.nominal,
        primary.bpp, fallback ? fallback->nominal : 0U,
        fallback ? fallback->bpp : 0U};
    for (uint32_t input : inputs) {
        for (unsigned byte = 0; byte < 4; ++byte) {
            value = (value ^ uint8_t(input >> (byte * 8U))) * 16777619U;
        }
    }
    return value ? value : 1U;
}
uint32_t decode_codepoint(const uint8_t *s, size_t remaining, size_t &length);
void discard_pixel(void *, int16_t, int16_t, uint8_t) {}
void put_pixel(void *opaque, int16_t x, int16_t y, uint8_t level) {
    auto *context = static_cast<DrawContext *>(opaque);
    if (x < 0 || y < 0 || size_t(x) >= dashboard_raster::width ||
        size_t(y) >= dashboard_raster::height || level > 3) return;
    const size_t pixel = size_t(y) * dashboard_raster::width + size_t(x);
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    const uint8_t mask = uint8_t(3U << shift);
    const uint8_t output = context->invert ? uint8_t(3U - level) : level;
    if (context->invert && output != 0) {
        // A light glyph over an existing black U8g2 box must also clear the
        // monochrome overlay, otherwise compositing paints over the glyph.
        u8g2_SetDrawColor(&context->canvas->u8g2, 0);
        u8g2_DrawPixel(&context->canvas->u8g2, static_cast<u8g2_uint_t>(x),
                       static_cast<u8g2_uint_t>(y));
        u8g2_SetDrawColor(&context->canvas->u8g2, 1);
    }
    if (output == 0) {
        u8g2_DrawPixel(&context->canvas->u8g2, static_cast<u8g2_uint_t>(x),
                       static_cast<u8g2_uint_t>(y));
    } else {
        auto *frame = context->canvas->gray2;
        frame[pixel >> 2] = uint8_t((frame[pixel >> 2] & ~mask) | (output << shift));
    }
}
void put_fitted_pixel(void *opaque, int16_t x, int16_t y, uint8_t level) {
    auto *fit = static_cast<FitContext *>(opaque);
    const int mapped = fit->origin + (int(x) - fit->origin) * fit->numerator / fit->denominator;
    if (mapped < 0 || mapped >= int(dashboard_raster::width) || y < 0 || y >= int(dashboard_raster::height)) return;
    const size_t pixel = size_t(y) * dashboard_raster::width + unsigned(mapped);
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    const uint8_t existing = uint8_t((fit->draw.canvas->gray2[pixel >> 2] >> shift) & 3U);
    const uint8_t desired = fit->draw.invert ? uint8_t(3U - level) : level;
    const uint8_t merged = fit->draw.invert ? std::max(existing, desired) : std::min(existing, desired);
    if (merged != existing) put_pixel(&fit->draw, static_cast<int16_t>(mapped), y,
                                     fit->draw.invert ? uint8_t(3U - merged) : merged);
}
int floor_ratio(int value, int numerator, int denominator) {
    const int scaled = value * numerator;
    return scaled >= 0 ? scaled / denominator : -((-scaled + denominator - 1) / denominator);
}
int ceil_ratio(int value,int numerator,int denominator) {
    return -floor_ratio(-value,numerator,denominator);
}
struct ScaledNumberContext { DrawContext draw; int origin_x, baseline, pen, size, nominal, width, max_width; };
void put_scaled_number_pixel(void *opaque, int16_t x, int16_t y, uint8_t level) {
    auto *context = static_cast<ScaledNumberContext *>(opaque);
    const int relative = context->pen + floor_ratio(x, context->size, context->nominal);
    const int px = context->origin_x + floor_ratio(relative, context->max_width, context->width);
    const int py = context->baseline + floor_ratio(y, context->size, context->nominal);
    if (px < 0 || py < 0 || px >= int(dashboard_raster::width) || py >= int(dashboard_raster::height)) return;
    const size_t pixel = size_t(py) * dashboard_raster::width + unsigned(px);
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    const uint8_t existing = uint8_t((context->draw.canvas->gray2[pixel >> 2] >> shift) & 3U);
    const uint8_t desired = context->draw.invert ? uint8_t(3U - level) : level;
    const uint8_t merged = context->draw.invert ? std::max(existing, desired) : std::min(existing, desired);
    if (merged != existing) put_pixel(&context->draw, static_cast<int16_t>(px), static_cast<int16_t>(py),
                                     context->draw.invert ? uint8_t(3U - merged) : merged);
}
void merge_bounds(dashboard_fonts::Bounds &target, const dashboard_fonts::Bounds &part);
int compact_latin_advance(uint32_t cp, const dashboard_fonts::GlyphView &glyph) {
    if (cp == ' ') return 4;
    return std::max(1, int(glyph.left) + int(glyph.width) + 1);
}
bool compact_run(const dashboard_fonts::FontView &font, const dashboard_fonts::FontView *fallback,
                 const char *text, int16_t origin, int16_t baseline,
                 dashboard_fonts::PixelSink sink, void *context,
                 dashboard_fonts::Bounds &bounds) {
    bounds = {};
    const auto *bytes = reinterpret_cast<const uint8_t *>(text);
    const size_t total = std::strlen(text);
    size_t offset = 0;
    int cursor = origin;
    int previous_ascii_right = INT_MIN;
    bool previous_ascii = false;
    while (offset < total) {
        size_t used = 0;
        const uint32_t cp = decode_codepoint(bytes + offset, total - offset, used);
        if (!used || cursor < INT16_MIN || cursor > INT16_MAX) return false;
        char codepoint[5]{};
        std::memcpy(codepoint, bytes + offset, used);
        dashboard_fonts::GlyphView glyph{};
        const dashboard_fonts::FontView *face = &font;
        if (!dashboard_fonts::glyph(font, cp, glyph)) {
            if (!fallback || !dashboard_fonts::glyph(*fallback, cp, glyph)) return false;
            face = fallback;
        }
        int glyph_origin = cursor;
        if (cp < 128 && previous_ascii && glyph.width) {
            glyph_origin = std::max(glyph_origin, previous_ascii_right + 2 - int(glyph.left));
        }
        dashboard_fonts::Bounds part{};
        const int16_t next = dashboard_fonts::draw_utf8(*face, nullptr, codepoint,
            int16_t(glyph_origin), baseline, sink, context, &part);
        if (next < glyph_origin) return false;
        merge_bounds(bounds, part);
        if (cp < 128) {
            if (glyph.width) previous_ascii_right = glyph_origin + int(glyph.left) + int(glyph.width) - 1;
            previous_ascii = glyph.width != 0 || cp == ' ';
            cursor = glyph_origin + compact_latin_advance(cp, glyph);
        } else {
            previous_ascii_right = INT_MIN;
            previous_ascii = false;
            cursor = next;
        }
        offset += used;
    }
    return true;
}
int compact_measure(const dashboard_fonts::FontView &font, const char *text) {
    const auto *bytes = reinterpret_cast<const uint8_t *>(text);
    const size_t total = std::strlen(text);
    size_t offset = 0;
    int cursor = 0, previous_ascii_right = INT_MIN, max_right = 0;
    bool previous_ascii = false;
    while (offset < total) {
        size_t used = 0;
        const uint32_t cp = decode_codepoint(bytes + offset, total - offset, used);
        dashboard_fonts::GlyphView glyph{};
        if (!used || !dashboard_fonts::glyph(font, cp, glyph)) return -1;
        if (cp < 128) {
            if (previous_ascii && glyph.width) cursor = std::max(cursor, previous_ascii_right + 2 - int(glyph.left));
            if (glyph.width) {
                previous_ascii_right = cursor + int(glyph.left) + int(glyph.width) - 1;
                max_right = std::max(max_right, previous_ascii_right + 1);
            }
            previous_ascii = glyph.width != 0 || cp == ' ';
            cursor += compact_latin_advance(cp, glyph);
        } else {
            previous_ascii_right = INT_MIN;
            previous_ascii = false;
            cursor += glyph.advance;
            max_right = std::max(max_right, cursor);
        }
        offset += used;
    }
    return std::max(cursor, max_right);
}
uint32_t decode_codepoint(const uint8_t *s, size_t remaining, size_t &length) {
    const uint8_t a=s[0];
    if(a<0x80){length=1;return a;}
    if(remaining>=2&&a>=0xc2&&a<=0xdf&&(s[1]&0xc0)==0x80){length=2;return ((a&0x1fU)<<6)|(s[1]&0x3fU);}
    if(remaining>=3&&a>=0xe0&&a<=0xef&&(s[1]&0xc0)==0x80&&(s[2]&0xc0)==0x80){
        const uint32_t cp=((a&0x0fU)<<12)|((s[1]&0x3fU)<<6)|(s[2]&0x3fU);
        if(cp>=0x800&&!(cp>=0xd800&&cp<=0xdfff)){length=3;return cp;}
    }
    if(remaining>=4&&a>=0xf0&&a<=0xf4&&(s[1]&0xc0)==0x80&&(s[2]&0xc0)==0x80&&(s[3]&0xc0)==0x80){
        const uint32_t cp=((a&7U)<<18)|((s[1]&0x3fU)<<12)|((s[2]&0x3fU)<<6)|(s[3]&0x3fU);
        if(cp>=0x10000&&cp<=0x10ffff){length=4;return cp;}
    }
    length=1;return 0xfffd;
}
bool ascii_letter(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
}
bool ascii_digit(uint32_t cp) { return cp >= '0' && cp <= '9'; }
int clfn16_digit_pair_adjustment(uint32_t previous, uint32_t current) {
    if (!ascii_digit(previous) || !ascii_digit(current)) return 0;
    constexpr uint8_t left[10] = {1,1,1,0,0,0,0,0,0,0};
    constexpr uint8_t right[10] = {0,1,0,0,0,0,0,0,0,0};
    return 1 - int(right[previous - '0']) - int(left[current - '0']);
}
bool ascii_word(uint32_t cp) {
    return ascii_letter(cp) || ascii_digit(cp);
}
bool ascii_sentence_punctuation(uint32_t cp) {
    return cp == ',' || cp == '.' || cp == ':' || cp == ';' || cp == '!' || cp == '?';
}
void merge_bounds(dashboard_fonts::Bounds &target, const dashboard_fonts::Bounds &part) {
    if (!part.valid) return;
    if (!target.valid) { target = part; return; }
    const int left = std::min<int>(target.x, part.x), top = std::min<int>(target.y, part.y);
    const int right = std::max<int>(int(target.x) + target.w, int(part.x) + part.w);
    const int bottom = std::max<int>(int(target.y) + target.h, int(part.y) + part.h);
    target = {int16_t(left), int16_t(top), uint16_t(right - left), uint16_t(bottom - top), true};
}
bool tracked_run(const dashboard_fonts::FontView &font,
                 const dashboard_fonts::FontView *fallback, const char *text,
                 int16_t origin, int16_t baseline, int8_t tracking,
                 dashboard_fonts::PixelSink sink, void *context,
                 dashboard_fonts::Bounds &bounds,
                 bool clfn16_digit_tracking = false, int8_t punctuation_tracking = 0) {
    bounds = {};
    const auto *bytes = reinterpret_cast<const uint8_t *>(text);
    const size_t total = std::strlen(text);
    size_t offset = 0;
    int cursor = origin;
    while (offset < total) {
        size_t used = 0;
        const uint32_t cp = decode_codepoint(bytes + offset, total - offset, used);
        if (!used || cursor < INT16_MIN || cursor > INT16_MAX) return false;
        char codepoint[5]{};
        std::memcpy(codepoint, bytes + offset, used);
        dashboard_fonts::Bounds part{};
        const int16_t next = dashboard_fonts::draw_utf8(font, fallback, codepoint,
            int16_t(cursor), baseline, discard_pixel, nullptr, &part);
        if (next < cursor) return false;
            part = {};
            const int16_t rendered_next = dashboard_fonts::draw_utf8(font, fallback, codepoint,
                int16_t(cursor), baseline, sink, context, &part);
            if (rendered_next != next) return false;
            merge_bounds(bounds, part);
        offset += used;
        const bool current_letter = used == 1 && ascii_letter(cp);
        const bool next_letter = offset < total && bytes[offset] < 0x80 && ascii_letter(bytes[offset]);
        size_t next_used = 0;
        const uint32_t next_cp = offset < total ? decode_codepoint(bytes + offset, total - offset, next_used) : 0;
        const int digit_adjustment = clfn16_digit_tracking ? clfn16_digit_pair_adjustment(cp, next_cp) : 0;
        const int punctuation_adjustment = punctuation_tracking > 0 &&
            ((ascii_sentence_punctuation(cp) && ascii_word(next_cp)) ||
             (ascii_word(cp) && ascii_sentence_punctuation(next_cp))) ? punctuation_tracking : 0;
        cursor = int(next) + ((current_letter && next_letter) ? tracking : 0) +
            digit_adjustment + punctuation_adjustment;
    }
    return true;
}
bool glyph_black(const dashboard_fonts::GlyphView &glyph, unsigned x, unsigned y) {
    const size_t row = (size_t(glyph.width) + 7U) / 8U;
    return (glyph.bitmap[size_t(y) * row + x / 8] & (0x80U >> (x % 8))) != 0;
}
int overlap_length(int a0,int a1,int b0,int b1) {
    return std::max(0,std::min(a1,b1)-std::max(a0,b0));
}
} // namespace

bool begin_frame(Canvas &canvas) {
    canvas.field_count = 0;
    canvas.protected_count = 0;
    canvas.u8g2_ready = msp_raster_init(&canvas.u8g2, canvas.u8g2_tiles,
                                        canvas.u8g2_tile_bytes);
    return canvas.u8g2_ready;
}

bool protect_region(Canvas &canvas, display_diff::Rect screen_region) {
    if (!frame_valid(canvas)) return false;
    const auto aligned = display_diff::aligned_protected_rect(screen_region);
    if (!display_diff::valid(aligned)) return false;
    // Merge only when the rectangle union is itself rectangular. A bounding
    // box around a partial-overlap L shape protects unrelated pixels and can
    // silently suppress ordinary minute-diff fields between gray fields.
    for (size_t i = 0; i < canvas.protected_count; ++i) {
        auto &existing = canvas.protected_rects[i];
        const unsigned left = existing.x < aligned.x ? existing.x : aligned.x;
        const unsigned top = existing.y < aligned.y ? existing.y : aligned.y;
        const unsigned right = (unsigned(existing.x) + existing.w) > (unsigned(aligned.x) + aligned.w)
            ? unsigned(existing.x) + existing.w : unsigned(aligned.x) + aligned.w;
        const unsigned bottom = (unsigned(existing.y) + existing.h) > (unsigned(aligned.y) + aligned.h)
            ? unsigned(existing.y) + existing.h : unsigned(aligned.y) + aligned.h;
        // Merge only rectangles that overlap in both axes; their union remains
        // a safe protected superset, never a refreshable gap.
        const bool overlap = unsigned(existing.x) < unsigned(aligned.x) + aligned.w &&
            unsigned(aligned.x) < unsigned(existing.x) + existing.w &&
            unsigned(existing.y) < unsigned(aligned.y) + aligned.h &&
            unsigned(aligned.y) < unsigned(existing.y) + existing.h;
        if (overlap) {
            const size_t intersection_w = std::min<unsigned>(unsigned(existing.x) + existing.w,
                unsigned(aligned.x) + aligned.w) - std::max<unsigned>(existing.x, aligned.x);
            const size_t intersection_h = std::min<unsigned>(unsigned(existing.y) + existing.h,
                unsigned(aligned.y) + aligned.h) - std::max<unsigned>(existing.y, aligned.y);
            const size_t union_area = size_t(existing.w) * existing.h +
                size_t(aligned.w) * aligned.h - intersection_w * intersection_h;
            const size_t bounds_area = size_t(right - left) * (bottom - top);
            if (union_area == bounds_area) {
                existing = {uint16_t(left), uint16_t(top), uint16_t(right - left), uint16_t(bottom - top)};
                return true;
            }
        }
    }
    if (canvas.protected_count >= canvas.protected_capacity ||
        canvas.protected_count >= display_diff::max_protected_rects) return false;
    canvas.protected_rects[canvas.protected_count++] = aligned;
    return true;
}

bool add_field_region(Canvas &canvas, const dashboard_field_index::Component &component,
                      uint32_t field_id, uint32_t render_revision,
                      display_diff::Rect local_region) {
    if (!valid_local(component, local_region)) return false;
    auto *field = find_or_add(canvas, component, field_id, render_revision);
    if (!field) return false;
    for (size_t i = 0; i < field->region_count; ++i) {
        const auto &r = field->regions[i];
        if (r.x == local_region.x && r.y == local_region.y &&
            r.w == local_region.w && r.h == local_region.h) return true;
    }
    if (field->region_count >= display_diff::max_regions_per_field) return false;
    field->regions[field->region_count++] = local_region;
    return true;
}

bool draw_text(Canvas &canvas, const dashboard_field_index::Component &component,
               uint32_t field_id, uint32_t render_revision,
               const dashboard_fonts::FontView &primary,
               const dashboard_fonts::FontView *fallback,
               const char *text, int16_t local_x, int16_t local_baseline,
               bool protect_from_mono, bool invert_ink, int8_t letter_tracking,
               bool clfn16_digit_tracking, bool use_remote_advance, bool /* local_glyphs_only */,
               bool dynamic_value, int8_t punctuation_tracking) {
    if(canvas.dynamic_only && protect_from_mono && !dynamic_value) return true;
    if (!frame_valid(canvas) || !text || local_x < 0 || local_baseline < 0 ||
        !component.instance_key || component.pixels.empty()) return false;
    const unsigned origin_x = component.pixels.x;
    const unsigned origin_y = component.pixels.y;
    const unsigned abs_x = origin_x + unsigned(local_x);
    const unsigned abs_baseline = origin_y + unsigned(local_baseline);
    const unsigned cell_right = origin_x + component.pixels.w;
    const unsigned cell_bottom = origin_y + component.pixels.h;
    if (abs_x >= cell_right || abs_baseline > cell_bottom || abs_x >= dashboard_raster::width ||
        abs_baseline > dashboard_raster::height || cell_right > dashboard_raster::width ||
        cell_bottom > dashboard_raster::height) return false;

    const uint32_t measured_revision = effective_revision(render_revision ^
        (use_remote_advance ? 0x52414456U : 0U) ^
        (uint32_t(uint8_t(punctuation_tracking)) << 16), primary, fallback);

    if (!*text) return find_or_add(canvas, component, field_id, measured_revision) != nullptr;

    // Measure first: a value that does not fit its current card layout must be
    // rejected before any pixels are written into the shared target frame.
    dashboard_fonts::Bounds ink{};
    if (letter_tracking || clfn16_digit_tracking || punctuation_tracking) {
        if (!tracked_run(primary, fallback, text, static_cast<int16_t>(abs_x),
                static_cast<int16_t>(abs_baseline), letter_tracking, discard_pixel, nullptr, ink,
                clfn16_digit_tracking, punctuation_tracking)) return false;
    } else if (use_remote_advance) {
        if (!compact_run(primary, fallback, text, static_cast<int16_t>(abs_x),
                static_cast<int16_t>(abs_baseline), discard_pixel, nullptr, ink)) return false;
    } else {
        dashboard_fonts::draw_utf8(primary, fallback, text, static_cast<int16_t>(abs_x),
                                   static_cast<int16_t>(abs_baseline), discard_pixel, nullptr, &ink);
    }
    if (!ink.valid || ink.x < 0 || ink.y < 0 || unsigned(ink.x) < origin_x || unsigned(ink.y) < origin_y ||
        unsigned(ink.x) + ink.w > cell_right || unsigned(ink.y) + ink.h > cell_bottom) return false;
    auto *field = find_or_add(canvas, component, field_id, measured_revision);
    if (!field) return false;
    if (!canvas.u8g2_ready) return false;
    DrawContext context{&canvas, invert_ink};
    if (letter_tracking || clfn16_digit_tracking || punctuation_tracking) {
        if (!tracked_run(primary, fallback, text, int16_t(abs_x),
                int16_t(abs_baseline), letter_tracking, put_pixel, &context, ink,
                clfn16_digit_tracking, punctuation_tracking)) return false;
    } else if (use_remote_advance) {
        if (!compact_run(primary, fallback, text, static_cast<int16_t>(abs_x),
                static_cast<int16_t>(abs_baseline), put_pixel, &context, ink)) return false;
    } else {
        dashboard_fonts::draw_utf8(primary, fallback, text, static_cast<int16_t>(abs_x),
                                   static_cast<int16_t>(abs_baseline), put_pixel, &context, &ink);
    }
    const unsigned left = unsigned(ink.x), top = unsigned(ink.y);
    const display_diff::Rect local{uint16_t(left - origin_x), uint16_t(top - origin_y), ink.w, ink.h};
    if (!add_field_region(canvas, component, field_id, measured_revision, local)) return false;
    if (protect_from_mono && !dynamic_value) {
        const auto physical = dashboard_field_index::screen_region(component, local);
        if (!display_diff::valid(physical) || !protect_region(canvas, physical)) return false;
    }
    return true;
}

int measure_text(const Canvas &, const dashboard_fonts::FontView &font,
                 const char *text, bool use_remote_advance) {
    if (!text) return -1;
    const auto local_measure = [&]() {
        return compact_measure(font, text);
    };
    if (!use_remote_advance) {
        return dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal,
            discard_pixel, nullptr);
    }
    return local_measure();
}

bool draw_text_fit(Canvas &canvas, const dashboard_field_index::Component &component,
                   uint32_t field_id, uint32_t render_revision,
                   const dashboard_fonts::FontView &font, const char *text,
                   int16_t local_x, int16_t local_baseline, uint16_t max_width,
                   bool protect_from_mono, bool invert_ink) {
    if(canvas.dynamic_only && protect_from_mono) return true;
    if (!text || !max_width || local_x < 0 || local_baseline < 0 ||
        unsigned(local_x) + max_width > component.pixels.w || !frame_valid(canvas)) return false;
    const int advance = dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal, discard_pixel, nullptr);
    if (advance <= int(max_width)) return draw_text(canvas, component, field_id, render_revision,
        font, nullptr, text, local_x, local_baseline, protect_from_mono, invert_ink);
    const int origin = component.pixels.x + local_x;
    const int baseline = component.pixels.y + local_baseline;
    dashboard_fonts::Bounds ink{};
    dashboard_fonts::draw_utf8(font, nullptr, text, static_cast<int16_t>(origin),
        static_cast<int16_t>(baseline), discard_pixel, nullptr, &ink);
    if (!ink.valid || ink.x < origin || ink.y < component.pixels.y ||
        unsigned(ink.y) + ink.h > unsigned(component.pixels.y) + component.pixels.h) return false;
    const unsigned mapped_left = unsigned(local_x) + unsigned(ink.x - origin) * max_width / unsigned(advance);
    const unsigned mapped_right = unsigned(local_x) +
        (unsigned(ink.x - origin + ink.w) * max_width + unsigned(advance) - 1U) / unsigned(advance);
    if (mapped_right <= mapped_left || mapped_right > component.pixels.w) return false;
    const uint32_t revision = effective_revision(render_revision ^ (uint32_t(max_width) << 16), font, nullptr);
    if (!find_or_add(canvas, component, field_id, revision) || !canvas.u8g2_ready) return false;
    FitContext context{{&canvas, invert_ink}, origin, max_width, advance};
        dashboard_fonts::draw_utf8(font, nullptr, text, static_cast<int16_t>(origin),
            static_cast<int16_t>(baseline), put_fitted_pixel, &context, nullptr);
    const display_diff::Rect region{uint16_t(mapped_left), uint16_t(ink.y - component.pixels.y),
        uint16_t(mapped_right - mapped_left), ink.h};
    if (!add_field_region(canvas, component, field_id, revision, region)) return false;
    return !protect_from_mono || protect_region(canvas, dashboard_field_index::screen_region(component, region));
}

namespace {
bool layout_scaled_number(const dashboard_fonts::FontView &font, const char *text,
                          uint8_t target_size, int8_t ink_gap_thirds,
                          bool use_visible_ink_bounds,
                          dashboard_fonts::GlyphView *glyphs, int *pens,
                          size_t &count, int &width, int &top, int &bottom) {
    if (!text || !target_size || !font.nominal) return false;
    count = std::strlen(text);
    if (!count || count > 15) return false;
    int previous_right = 0;
    top = INT32_MAX;
    bottom = INT32_MIN;
    for (size_t i = 0; i < count; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c >= 128 || !dashboard_fonts::glyph(font, c, glyphs[i])) return false;
        const auto &g = glyphs[i];
        int visible_left = 0, visible_right = g.width;
        if (use_visible_ink_bounds) {
            visible_left = int(g.width); visible_right = -1;
            for (unsigned y = 0; y < g.height; ++y) for (unsigned x = 0; x < g.width; ++x) {
                if (!glyph_black(g, x, y)) continue;
                visible_left = std::min(visible_left, int(x));
                visible_right = std::max(visible_right, int(x) + 1);
            }
            if (visible_right <= visible_left) return false;
        }
        const int ink_left = floor_ratio(int(g.left) + visible_left, target_size, font.nominal);
        const int ink_right = ceil_ratio(int(g.left) + visible_right, target_size, font.nominal);
        const int gap = i == 0 ? 0 :
            (int(i) * ink_gap_thirds + 1) / 3 - (int(i - 1) * ink_gap_thirds + 1) / 3;
        pens[i] = i == 0 ? -ink_left : previous_right + gap - ink_left;
        previous_right = pens[i] + ink_right;
        top = std::min(top, floor_ratio(g.top, target_size, font.nominal));
        bottom = std::max(bottom, ceil_ratio(int(g.top) + g.height, target_size, font.nominal));
    }
    width = previous_right;
    return width > 0 && bottom > top;
}
} // namespace

int scaled_number_ink_width(const dashboard_fonts::FontView &font, const char *text,
                            uint8_t target_size, int8_t ink_gap_thirds,
                            bool use_visible_ink_bounds) {
    dashboard_fonts::GlyphView glyphs[15]{};
    int pens[15]{}, width = 0, top = 0, bottom = 0;
    size_t count = 0;
    return layout_scaled_number(font, text, target_size, ink_gap_thirds, use_visible_ink_bounds, glyphs, pens,
                                count, width, top, bottom) ? width : 0;
}

bool draw_scaled_number(Canvas &canvas, const dashboard_field_index::Component &component,
                        uint32_t field_id, uint32_t render_revision,
                        const dashboard_fonts::FontView &font, const char *text,
                        int16_t local_x, int16_t local_baseline, uint8_t target_size,
                        int8_t ink_gap_thirds, uint16_t max_width,
                        bool protect_from_mono, bool invert_ink,
                        bool use_visible_ink_bounds) {
    if(canvas.dynamic_only && protect_from_mono) return true;
    if (!frame_valid(canvas) || !text || !target_size || !font.nominal || local_x < 0 || local_baseline < 0 ||
        !max_width || unsigned(local_x) + max_width > component.pixels.w || !canvas.u8g2_ready) return false;
    const size_t count = std::strlen(text);
    if (!count) return find_or_add(canvas, component, field_id, effective_revision(render_revision, font, nullptr)) != nullptr;
    if (count > 15) return false;
    dashboard_fonts::GlyphView glyphs[15]{}; int pens[15]{}; int width = 0;
    int top = 0, bottom = 0;
    size_t glyph_count = 0;
    if (!layout_scaled_number(font, text, target_size, ink_gap_thirds, use_visible_ink_bounds, glyphs, pens,
            glyph_count, width, top, bottom)) return false;
    if (top + local_baseline < 0 ||
        bottom + local_baseline > component.pixels.h) return false;
    const int fitted_width=std::min<int>(max_width,width);
    const int scale_width=width;
    const int region_left=local_x;
    const int region_right=local_x+(width*fitted_width+scale_width-1)/scale_width;
    if (region_left < 0 || region_right > component.pixels.w || region_right <= region_left) return false;
    const uint32_t revision=effective_revision(render_revision ^ (uint32_t(target_size)<<16) ^ max_width,font,nullptr);
    if (!find_or_add(canvas,component,field_id,revision)) return false;
    ScaledNumberContext context{{&canvas,invert_ink}, int(component.pixels.x)+local_x,
        int(component.pixels.y)+local_baseline, 0, target_size, font.nominal, scale_width, fitted_width};
    for (size_t i=0;i<glyph_count;++i) {
        context.pen=pens[i]; const char character[2]={text[i],0};
        dashboard_fonts::draw_utf8(font,nullptr,character,0,0,put_scaled_number_pixel,&context);
    }
    const display_diff::Rect region{uint16_t(region_left),uint16_t(local_baseline+top),
        uint16_t(region_right-region_left),uint16_t(bottom-top)};
    if (!add_field_region(canvas,component,field_id,revision,region)) return false;
    return !protect_from_mono || protect_region(canvas,dashboard_field_index::screen_region(component,region));
}

bool draw_scaled_text(Canvas &canvas, const dashboard_field_index::Component &component,
                      uint32_t field_id, uint32_t render_revision,
                      const dashboard_fonts::FontView &font, const char *text,
                      int16_t local_x, int16_t local_baseline, uint8_t target_size,
                      bool protect_from_mono, bool narrow_english_apostrophe) {
    if(canvas.dynamic_only && protect_from_mono) return true;
    if (!frame_valid(canvas) || !canvas.u8g2_ready || !text || !target_size || !font.nominal ||
        local_x < 0 || local_baseline < 0 || std::strlen(text) > 320) return false;
    const uint32_t revision = effective_revision(render_revision ^ (uint32_t(target_size) << 16) ^ 0x52534d50U, font, nullptr);
    if (!*text) return find_or_add(canvas, component, field_id, revision) != nullptr;
    dashboard_fonts::Bounds ink{};
    dashboard_fonts::draw_utf8(font, nullptr, text, 0, 0, discard_pixel, nullptr, &ink);
    if (!ink.valid) {
        return false;
    }
    int left = local_x + floor_ratio(ink.x, target_size, font.nominal);
    int top = local_baseline + floor_ratio(ink.y, target_size, font.nominal);
    int right = local_x + ceil_ratio(int(ink.x) + ink.w, target_size, font.nominal);
    int bottom = local_baseline + ceil_ratio(int(ink.y) + ink.h, target_size, font.nominal);
    // Quote layout uses vector metrics. If the raster ink is slightly wider,
    // move the line only when its measured pixels still fit inside the card.
    const int overflow = right - int(component.pixels.w);
    if (overflow > 0 && overflow <= left && overflow <= local_x) {
        local_x -= overflow;
        left -= overflow;
        right -= overflow;
    }
    if (left < 0 || top < 0 || right > component.pixels.w || bottom > component.pixels.h ||
        right <= left || bottom <= top || !find_or_add(canvas, component, field_id, revision)) {
        return false;
    }
    // Validate the complete bounded string before writing any pixels. Quote
    // glyphs are part of the pinned Noto subset; missing coverage fails closed.
    const auto *bytes=reinterpret_cast<const uint8_t *>(text);
    const size_t byte_count=std::strlen(text);
    size_t offset=0;int pen=0;
    while(offset<byte_count){
        size_t consumed=0;const uint32_t cp=decode_codepoint(bytes+offset,byte_count-offset,consumed);
        dashboard_fonts::GlyphView glyph{};
        if(!consumed||!dashboard_fonts::glyph(font,cp,glyph)||glyph.bpp!=1){
            return false;
        }
        pen+=(narrow_english_apostrophe && (cp == 0x2019U || cp == 0xFF07U))
            ? std::min<int>(glyph.advance, std::max(1, (int(font.nominal) * 3 + 5) / 10))
            : glyph.advance;
        offset+=consumed;
    }
    DrawContext draw{&canvas,false};
    const int nominal=font.nominal;
    offset=0;pen=0;
    while(offset<byte_count){
        size_t consumed=0;const uint32_t cp=decode_codepoint(bytes+offset,byte_count-offset,consumed);
        dashboard_fonts::GlyphView glyph{};
        if(!consumed||!dashboard_fonts::glyph(font,cp,glyph))return false;
        const int glyph_y_offset = narrow_english_apostrophe && (cp == 0x2019U || cp == 0xFF07U) ? 2 : 0;
        const int glyph_left=pen+glyph.left;
        const int dest_left=floor_ratio(glyph_left,target_size,nominal);
        const int dest_right=ceil_ratio((glyph_left+int(glyph.width))*target_size,1,nominal);
        const int dest_top=floor_ratio(glyph.top,target_size,nominal);
        const int dest_bottom=ceil_ratio((int(glyph.top)+int(glyph.height))*target_size,1,nominal);
        const int shifted_top=local_baseline+dest_top+glyph_y_offset;
        const int shifted_bottom=local_baseline+dest_bottom+glyph_y_offset;
        if(shifted_top<0||shifted_bottom>component.pixels.h)return false;
        top=std::min(top,shifted_top);
        bottom=std::max(bottom,shifted_bottom);
        const int dest_width=dest_right-dest_left;
        if(dest_width<=0||dest_width>160)return false;
        uint16_t coverage[160]{};
        for(int dy=dest_top;dy<dest_bottom;++dy){
            std::memset(coverage,0,size_t(dest_width)*sizeof(coverage[0]));
            const int panel_y0=dy*nominal,panel_y1=(dy+1)*nominal;
            for(unsigned sy=0;sy<glyph.height;++sy){
                const int source_y=(int(glyph.top)+int(sy))*target_size;
                const int weight_y=overlap_length(source_y,source_y+target_size,panel_y0,panel_y1);
                if(!weight_y)continue;
                for(unsigned sx=0;sx<glyph.width;++sx){
                    if(!glyph_black(glyph,sx,sy))continue;
                    const int source_x=(glyph_left+int(sx))*target_size;
                    const int first_x=std::max(dest_left,floor_ratio(source_x,1,nominal));
                    const int last_x=std::min(dest_right,ceil_ratio(source_x+target_size,1,nominal));
                    for(int dx=first_x;dx<last_x;++dx){
                        const int weight_x=overlap_length(source_x,source_x+target_size,dx*nominal,(dx+1)*nominal);
                        if(weight_x)coverage[dx-dest_left]=uint16_t(coverage[dx-dest_left]+weight_x*weight_y);
                    }
                }
            }
            const int level_y=int(component.pixels.y)+local_baseline+dy+glyph_y_offset;
            for(int dx=dest_left;dx<dest_right;++dx){
                if (unsigned(coverage[dx - dest_left]) * 2U >= unsigned(nominal * nominal)) {
                    put_pixel(&draw, int16_t(int(component.pixels.x) + local_x + dx), int16_t(level_y), 0);
                }
            }
        }
        pen+=(narrow_english_apostrophe && (cp == 0x2019U || cp == 0xFF07U))
            ? std::min<int>(glyph.advance, std::max(1, (int(font.nominal) * 3 + 5) / 10))
            : glyph.advance;
        offset+=consumed;
    }
    const display_diff::Rect region{uint16_t(left), uint16_t(top), uint16_t(right-left), uint16_t(bottom-top)};
    if (!add_field_region(canvas, component, field_id, revision, region)) return false;
    return !protect_from_mono || protect_region(canvas, dashboard_field_index::screen_region(component, region));
}

bool fill_rect(Canvas &canvas, const dashboard_field_index::Component &component,
               uint32_t field_id, uint32_t render_revision,
               display_diff::Rect local, uint8_t gray_level,
               bool protect_from_mono) {
    if(canvas.dynamic_only && protect_from_mono) return true;
    if (!frame_valid(canvas) || gray_level > 3 || !valid_local(component, local)) return false;
    const unsigned x = unsigned(component.pixels.x) + local.x;
    const unsigned y = unsigned(component.pixels.y) + local.y;
    if (x + local.w > dashboard_raster::width || y + local.h > dashboard_raster::height) return false;
    if (gray_level == 0) {
        if (!canvas.u8g2_ready) return false;
        if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                static_cast<uint16_t>(x), static_cast<uint16_t>(y), local.w, local.h, 0)) return false;
        u8g2_DrawBox(&canvas.u8g2, static_cast<u8g2_uint_t>(x), static_cast<u8g2_uint_t>(y),
                     local.w, local.h);
    } else if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            static_cast<uint16_t>(x), static_cast<uint16_t>(y), local.w, local.h, gray_level)) return false;
    if (!add_field_region(canvas, component, field_id, render_revision, local)) return false;
    if (protect_from_mono) {
        const auto physical = dashboard_field_index::screen_region(component, local);
        if (!display_diff::valid(physical) || !protect_region(canvas, physical)) return false;
    }
    return true;
}

bool gradient_rect(Canvas &canvas, display_diff::Rect screen_rect,
                   uint8_t first_level, uint8_t last_level, bool horizontal) {
    if (!frame_valid(canvas) || screen_rect.empty() ||
        unsigned(screen_rect.x) + screen_rect.w > dashboard_raster::width ||
        unsigned(screen_rect.y) + screen_rect.h > dashboard_raster::height) return false;
    if (!dashboard_raster::gradient_gray2(canvas.gray2, canvas.gray2_bytes,
        screen_rect.x, screen_rect.y, screen_rect.w, screen_rect.h,
        first_level, last_level, horizontal)) return false;
    return protect_region(canvas, screen_rect);
}
} // namespace dashboard_canvas
