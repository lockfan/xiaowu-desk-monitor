#pragma once

#include "dashboard_field_index.hpp"
#include "dashboard_fonts.hpp"
#include "raster.h"


namespace dashboard_canvas {
struct Canvas {
    uint8_t *gray2 = nullptr;
    size_t gray2_bytes = 0;
    display_diff::Field *fields = nullptr;
    size_t field_capacity = 0;
    size_t field_count = 0;
    display_diff::Rect *protected_rects = nullptr;
    size_t protected_capacity = 0;
    size_t protected_count = 0;
    uint8_t *u8g2_tiles = nullptr;
    size_t u8g2_tile_bytes = 0;
    // Row-major U8g2 ink exported for the MONO1 target.
    uint8_t *mono_overlay = nullptr;
    size_t mono_overlay_bytes = 0;
    u8g2_t u8g2{};
    bool u8g2_ready = false;
    const uint8_t *h5_pixel_font = nullptr;
    size_t h5_pixel_font_bytes = 0;
    bool dynamic_only = false;
    // Local weather uses the native monochrome glyph layout.
    bool local_mono_fallback = false;
    const uint8_t *previous_mono = nullptr;
    const display_diff::Field *previous_fields = nullptr;
    size_t previous_field_count = 0;
};

// Starts a fresh target-frame field index. The caller keeps the previous
// committed index separately until the display transaction succeeds.
bool begin_frame(Canvas &canvas);

// Draws using the actual embedded glyph masks. The returned index rectangle is
// the measured ink bound relative to the component; render_revision identifies
// the selected font pack/face/size/weight and its raster metrics.
bool draw_text(Canvas &canvas, const dashboard_field_index::Component &component,
               uint32_t field_id, uint32_t render_revision,
               const dashboard_fonts::FontView &primary,
               const dashboard_fonts::FontView *fallback,
               const char *text, int16_t local_x, int16_t local_baseline,
               bool protect_from_mono = false, bool invert_ink = false,
               int8_t letter_tracking = 0, bool clfn16_digit_tracking = false,
               bool use_remote_advance = false, bool local_glyphs_only = false,
               bool dynamic_value = false, int8_t punctuation_tracking = 0);
int measure_text(const Canvas &canvas, const dashboard_fonts::FontView &font,
                 const char *text, bool use_remote_advance);

// Preserve the nominal glyph height while fitting oversized text horizontally.
bool draw_text_fit(Canvas &canvas, const dashboard_field_index::Component &component,
                   uint32_t field_id, uint32_t render_revision,
                   const dashboard_fonts::FontView &font, const char *text,
                   int16_t local_x, int16_t local_baseline, uint16_t max_width,
                   bool protect_from_mono = false, bool invert_ink = false);

// Scales a bounded ASCII number glyph pack to the requested native height.
bool draw_scaled_number(Canvas &canvas, const dashboard_field_index::Component &component,
                        uint32_t field_id, uint32_t render_revision,
                        const dashboard_fonts::FontView &font, const char *text,
                        int16_t local_x, int16_t local_baseline, uint8_t target_size,
                        int8_t ink_gap_thirds, uint16_t max_width,
                        bool protect_from_mono = false, bool invert_ink = false,
                        bool use_visible_ink_bounds = false);

// Measures the visible width after scaling and spacing glyphs by their ink edges.
int scaled_number_ink_width(const dashboard_fonts::FontView &font, const char *text,
                            uint8_t target_size, int8_t ink_gap_thirds,
                            bool use_visible_ink_bounds = false);

// Scales a bounded UTF-8 glyph run while retaining its measured ink bounds.
bool draw_scaled_text(Canvas &canvas, const dashboard_field_index::Component &component,
                      uint32_t field_id, uint32_t render_revision,
                      const dashboard_fonts::FontView &font, const char *text,
                      int16_t local_x, int16_t local_baseline, uint8_t target_size,
                      bool protect_from_mono = false,
                      bool narrow_english_apostrophe = false);

// Shapes can share a semantic field with text (for example print percent and
// progress bar) while retaining separate, minimum white-clear regions.
bool fill_rect(Canvas &canvas, const dashboard_field_index::Component &component,
               uint32_t field_id, uint32_t render_revision,
               display_diff::Rect local, uint8_t gray_level,
               bool protect_from_mono = false);

// Used for protected divider gradients and initial-layer geometry. Not added
// to the dynamic field index; callers register its screen-space bounds as a
// protected rectangle.
bool gradient_rect(Canvas &canvas, display_diff::Rect screen_rect,
                   uint8_t first_level, uint8_t last_level, bool horizontal);

bool add_field_region(Canvas &canvas, const dashboard_field_index::Component &component,
                      uint32_t field_id, uint32_t render_revision,
                      display_diff::Rect local_region);

// Registers a physical screen rectangle that MONO1 updates may never clear.
// X is rounded out to the panel's byte boundary; overflow fails closed.
bool protect_region(Canvas &canvas, display_diff::Rect screen_region);
} // namespace dashboard_canvas
