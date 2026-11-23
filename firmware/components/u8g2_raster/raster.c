#include "raster.h"
#include <string.h>

static const u8x8_display_info_t geometry = {
    .tile_width = MSP_RASTER_WIDTH / 8,
    .tile_height = MSP_RASTER_HEIGHT / 8,
    .pixel_width = MSP_RASTER_WIDTH,
    .pixel_height = MSP_RASTER_HEIGHT,
};

bool msp_raster_init(u8g2_t *context, uint8_t *tiles, size_t bytes) {
    if (!context || !tiles || bytes != MSP_RASTER_BYTES) return false;
    memset(context, 0, sizeof(*context));
    u8x8_SetupDefaults(&context->u8x8);
    context->u8x8.display_info = &geometry;
    u8g2_SetupBuffer(context, tiles, MSP_RASTER_HEIGHT / 8,
                    u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
    memset(tiles, 0, bytes);
    u8g2_SetFontMode(context, 1);
    u8g2_SetDrawColor(context, 1);
    return true;
}

bool msp_raster_export(const u8g2_t *context, uint8_t *output, size_t bytes) {
    if (!context || !output || bytes != MSP_RASTER_BYTES ||
        context->u8x8.display_info != &geometry || !context->tile_buf_ptr ||
        context->tile_buf_height != MSP_RASTER_HEIGHT / 8) return false;
    const uint8_t *tiles = context->tile_buf_ptr;
    const uintptr_t source_address = (uintptr_t)tiles;
    const uintptr_t output_address = (uintptr_t)output;
    const uintptr_t distance = source_address > output_address ?
        source_address - output_address : output_address - source_address;
    if (distance < MSP_RASTER_BYTES) return false;
    memset(output, 0, bytes);
    for (size_t y = 0; y < MSP_RASTER_HEIGHT; ++y) {
        for (size_t x = 0; x < MSP_RASTER_WIDTH; ++x) {
            if ((tiles[(y / 8) * MSP_RASTER_WIDTH + x] >> (y & 7)) & 1U)
                output[y * (MSP_RASTER_WIDTH / 8) + x / 8] |= (uint8_t)(0x80U >> (x & 7));
        }
    }
    return true;
}

bool msp_raster_composite_gray2(const u8g2_t *context, uint8_t *gray2, size_t bytes) {
    if (!context || !gray2 || bytes != (MSP_RASTER_WIDTH * MSP_RASTER_HEIGHT / 4) ||
        context->u8x8.display_info != &geometry || !context->tile_buf_ptr ||
        context->tile_buf_height != MSP_RASTER_HEIGHT / 8) return false;
    const uint8_t *tiles = context->tile_buf_ptr;
    const uintptr_t tile_address = (uintptr_t)tiles;
    const uintptr_t gray_address = (uintptr_t)gray2;
    const uintptr_t distance = tile_address > gray_address ? tile_address - gray_address : gray_address - tile_address;
    if (distance < MSP_RASTER_BYTES) return false;
    for (size_t y = 0; y < MSP_RASTER_HEIGHT; ++y) {
        for (size_t x = 0; x < MSP_RASTER_WIDTH; ++x) {
            if (!((tiles[(y / 8) * MSP_RASTER_WIDTH + x] >> (y & 7)) & 1U)) continue;
            const size_t pixel = y * MSP_RASTER_WIDTH + x;
            const unsigned shift = 6U - (unsigned)(pixel & 3U) * 2U;
            gray2[pixel >> 2] &= (uint8_t)~(3U << shift); /* black = 00 */
        }
    }
    return true;
}
