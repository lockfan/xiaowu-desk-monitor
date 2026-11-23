set(U8G2_CORE u8g2_setup.c u8g2_buffer.c u8g2_hvline.c u8g2_ll_hvline.c
    u8g2_line.c u8g2_box.c u8g2_font.c u8g2_circle.c u8g2_bitmap.c
    u8x8_8x8.c u8x8_setup.c u8x8_display.c u8x8_string.c
    u8g2_intersection.c u8g2_kerning.c u8x8_cad.c u8x8_capture.c
    u8x8_gpio.c u8x8_byte.c u8x8_u8toa.c u8x8_u16toa.c)
list(TRANSFORM U8G2_CORE PREPEND "vendor/")
idf_component_register(SRCS "raster.c" "demo_font.c" ${U8G2_CORE}
    INCLUDE_DIRS "." "vendor")
