#pragma once
#include "display_diff.hpp"
#include <cstring>

// IO methods return bool. Window ends are inclusive, with X aligned to bytes.
// Do not copy the vendor demo's extra end-coordinate decrement.
template<class IO>
bool write_uc8179_window(IO &io, display_diff::Rect r, bool set_interval = true) {
    if (!display_diff::valid(r)) return false;
    const uint16_t end_x = r.x + r.w - 1, end_y = r.y + r.h - 1;
    // Match the vendor partial sequence: select partial VCOM/data interval,
    // enter partial mode, set inclusive coordinates, then stream plane data.
    if (set_interval && (!io.command(0x50) || !io.data(0xA8) || !io.data(0x07))) return false;
    return
        io.command(0x91) && io.command(0x90) &&
        io.data(r.x >> 8) && io.data(r.x & 255) &&
        io.data(end_x >> 8) && io.data(end_x & 255) &&
        io.data(r.y >> 8) && io.data(r.y & 255) &&
        io.data(end_y >> 8) && io.data(end_y & 255) && io.data(0x01);
}

template<class IO>
bool write_uc8179_mono_plane(IO &io, uint8_t command, const uint8_t *frame,
                             display_diff::Rect r, bool white_clear = false) {
    if (!display_diff::valid(r) || !io.command(command)) return false;
    alignas(4) uint8_t scratch[64];
    for (unsigned y = r.y; y < unsigned(r.y) + r.h; ++y) {
        unsigned offset = y * 100 + r.x / 8;
        unsigned remaining = r.w / 8;
        while (remaining) {
            const unsigned count = remaining > 64 ? 64 : remaining;
            if (white_clear) {
                memset(scratch, 0x00, count); // MONO1 RAM convention: 0 is white.
                if (!io.bytes(scratch, count)) return false;
            } else if (!io.bytes(frame + offset, count)) return false;
            offset += count; remaining -= count;
        }
    }
    return true;
}

