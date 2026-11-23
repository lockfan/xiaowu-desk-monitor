#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MSP_RASTER_WIDTH = 800, MSP_RASTER_HEIGHT = 480,
       MSP_RASTER_BYTES = 48000 };

/* Caller owns context and both buffers. Single caller; no allocation or I/O.
 * U8g2 native tile storage: eight vertical pixels/byte, LSB at top.
 * No font scaling API is provided. Font data remains caller-owned. */
bool msp_raster_init(u8g2_t *context, uint8_t *tiles, size_t bytes);
/* Convert to row-major MSB-first, 1=black. Source/destination must not overlap.
 * Returns false without writing on invalid arguments. */
bool msp_raster_export(const u8g2_t *context, uint8_t *output, size_t bytes);
/* Composite U8g2 black pixels over an existing GRAY2 frame. */
bool msp_raster_composite_gray2(const u8g2_t *context, uint8_t *gray2, size_t bytes);

#ifdef __cplusplus
}
#endif
