#include "dashboard_h5_pixel_font.hpp"
#include "dashboard_h5_pixel_font_meta.hpp"
#include <cstring>
#include "u8g2.h"

namespace dashboard_h5_pixel_font {
namespace {
uint16_t u16(const uint8_t *p) { return uint16_t(p[0]) | uint16_t(p[1] << 8); }
uint32_t u32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
bool native_unpack(const uint8_t *input, size_t compressed, uint8_t *output, size_t expanded) {
    size_t in=0,at=0;
    while(in<compressed && at<expanded) {
        const uint8_t flags=input[in++];
        for(unsigned bit=0;bit<8 && at<expanded;++bit) {
            if(flags&(1U<<bit)) { if(in>=compressed)return false;output[at++]=input[in++]; }
            else {
                if(in+2>compressed)return false;
                const uint16_t token=u16(input+in);in+=2;
                const size_t distance=(token>>4)+1;size_t length=(token&15U)+3;
                if((token&15U)==15U) {if(in>=compressed)return false;length+=input[in++];}
                if(distance>at || length>expanded-at)return false;
                for(size_t n=0;n<length;++n){output[at]=output[at-distance];++at;}
            }
        }
    }
    return at==expanded && in==compressed;
}

bool lookup(const dashboard_fonts::FontView &font, uint32_t cp, dashboard_fonts::GlyphView &out) {
    auto &s=*static_cast<State *>(font.custom_context);
    const uint32_t key=cp>>9;
    if(s.cached_page!=key) {
        uint32_t low=0,high=s.pages;
        while(low<high){const uint32_t mid=low+(high-low)/2;const uint32_t v=u32(s.data+16+size_t(mid)*12);if(v<key)low=mid+1;else high=mid;}
        if(low>=s.pages)return false;
        const uint8_t *entry=s.data+16+size_t(low)*12;
        if(u32(entry)!=key)return false;
        const size_t base=16+size_t(s.pages)*12,offset=u32(entry+4),compressed=u16(entry+8),expanded=u16(entry+10);
        if(base>s.bytes || offset>s.bytes-base || compressed>s.bytes-base-offset || expanded>s.scratch_bytes)return false;
        if(!native_unpack(s.data+base+offset,compressed,s.scratch,expanded))return false;
        s.cached_page=key;s.cached_length=static_cast<uint16_t>(expanded);
    }
    // Each 512-codepoint page is remapped to U+0100..U+02FF. This includes
    // supplementary-plane source codepoints without truncating UTF-8.
    const uint16_t mapped=uint16_t(256U+(cp&511U));
    const char encoded[]={char(0xC0U|(mapped>>6)),char(0x80U|(mapped&63U)),0};
    static const u8x8_display_info_t geometry=[](){u8x8_display_info_t info{};info.tile_width=4;info.tile_height=4;info.pixel_width=32;info.pixel_height=32;return info;}();
    uint8_t tiles[128]{};u8g2_t probe{};
    u8x8_SetupDefaults(&probe.u8x8);probe.u8x8.display_info=&geometry;
    u8g2_SetupBuffer(&probe,tiles,4,u8g2_ll_hvline_vertical_top_lsb,U8G2_R0);
    u8g2_SetFontMode(&probe,1);u8g2_SetDrawColor(&probe,1);
    u8g2_SetFont(&probe,s.scratch);u8g2_SetFontPosBaseline(&probe);
    if(!u8g2_IsGlyph(&probe,mapped))return false;
    const auto advance=u8g2_DrawUTF8(&probe,0,16,encoded);
    int left=32,right=-1,top=32,bottom=-1;
    for(int y=0;y<32;++y)for(int x=0;x<32;++x)if((tiles[(y/8)*32+x]>>(y&7))&1U){
        if(x<left)left=x;
        if(x>right)right=x;
        if(y<top)top=y;
        if(y>bottom)bottom=y;
    }
    std::memset(s.glyph_bitmap,0,sizeof(s.glyph_bitmap));
    out.advance=static_cast<int16_t>(advance);out.bpp=1;out.bitmap=s.glyph_bitmap;
    if(right<left || bottom<top){out.width=0;out.height=0;out.left=0;out.top=0;return true;}
    out.width=uint16_t(right-left+1);out.height=uint16_t(bottom-top+1);out.left=int16_t(left);out.top=int16_t(top-16);
    const size_t stride=(out.width+7U)/8U;
    if(stride*out.height>sizeof(s.glyph_bitmap))return false;
    for(unsigned y=0;y<out.height;++y)for(unsigned x=0;x<out.width;++x)
        if((tiles[((top+int(y))/8)*32+left+int(x)]>>((top+int(y))&7))&1U)
            s.glyph_bitmap[y*stride+x/8]|=uint8_t(0x80U>>(x&7));
    return true;
}
} // namespace

bool unpack(const uint8_t *input, size_t compressed, uint8_t *output, size_t expanded) {
    if (!input || !output) return false;
    size_t in = 0, at = 0;
    while (in < compressed && at < expanded) {
        const uint8_t flags = input[in++];
        for (unsigned bit = 0; bit < 8 && at < expanded; ++bit) {
            if (flags & (1U << bit)) {
                if (in >= compressed) return false;
                output[at++] = input[in++];
            } else {
                if (in + 2 > compressed) return false;
                const uint16_t token = u16(input + in); in += 2;
                const size_t distance = (token >> 5) + 1, length = (token & 31) + 3;
                if (distance > at || length > expanded - at) return false;
                for (size_t n = 0; n < length; ++n) { output[at] = output[at - distance]; ++at; }
            }
        }
    }
    return at == expanded && in == compressed;
}

bool open(State &state, dashboard_fonts::FontView &font, const uint8_t *data, size_t bytes,
          uint8_t *scratch, size_t scratch_bytes) {
    state = {}; font = {};
    if (!data || bytes < 16 || std::memcmp(data, "UF12", 4) || !scratch) return false;
    const uint32_t count = u32(data + 4), glyphs = u32(data + 8), max_page = u32(data + 12);
    if (!count || !glyphs || count > (bytes - 16) / 12 || !max_page || max_page > scratch_bytes) return false;
    uint32_t previous = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = data + 16 + i * 12; const uint32_t key = u32(entry);
        const size_t base = 16 + size_t(count) * 12, offset = u32(entry + 4);
        const size_t compressed = u16(entry + 8), expanded = u16(entry + 10);
        if ((i && key <= previous) || !compressed || !expanded || expanded > max_page ||
            base > bytes || offset > bytes - base || compressed > bytes - base - offset) return false;
        previous = key;
    }
    state.data = data; state.bytes = bytes; state.scratch = scratch; state.scratch_bytes = scratch_bytes;
    state.pages = count; state.cached_page = 0xffffffffU;
    font.nominal = 12; font.bpp = 1; font.glyph_count = glyphs;
    // Generated from every source glyph's metrics and bitmap; a changed H5
    // font must invalidate field revisions even if the packed size is equal.
    font.fingerprint = h5_pixel_font_glyph_fingerprint;
    font.custom_lookup = lookup; font.custom_context = &state;
    return true;
}
} // namespace dashboard_h5_pixel_font
