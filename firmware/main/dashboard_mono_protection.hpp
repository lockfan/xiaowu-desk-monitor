#pragma once
#include "display_diff.hpp"
#include <cstring>

namespace dashboard_mono_protection {
// Preserve the exact confirmed bytes of remote gray/core glyphs and dividers.
// Ordinary fields retain their native layout coordinates; no pixel shifting.
inline bool restore(uint8_t *target, const uint8_t *baseline,
                    const display_diff::Rect *rects, size_t count) {
    if(!target || !baseline || count>display_diff::max_protected_rects ||
       (count && !rects)) return false;
    for(size_t i=0;i<count;++i) if(!display_diff::valid(rects[i])) return false;
    for(size_t i=0;i<count;++i) {
        const auto r=rects[i];
        for(unsigned y=r.y;y<unsigned(r.y)+r.h;++y)
            std::memcpy(target+y*100+r.x/8,baseline+y*100+r.x/8,r.w/8);
    }
    return true;
}
}
