#include "dashboard_agenda_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include "dashboard_h5_agenda_label.hpp"
#include "dashboard_clock_pixels.hpp"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#else
#define ESP_LOGE(tag, format, ...) ((void)0)
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dashboard_agenda_renderer {
namespace {
constexpr uint32_t REV_AGENDA = 0x41474509U;
constexpr uint32_t FIELD_TITLE = 0x41475449U;
constexpr uint32_t FIELD_COUNT = 0x4147434EU;
constexpr uint32_t FIELD_COUNT_LABEL = 0x4147434CU;
constexpr uint32_t FIELD_RULE = 0x41475255U;
constexpr uint32_t FIELD_ROW_BASE = 0x41475200U;
constexpr uint32_t FIELD_CHECK_BASE = 0x41474300U;
constexpr uint32_t FIELD_LATE_BASE = 0x41474C00U;
constexpr uint32_t FIELD_TIME_BASE = 0x41475400U;
constexpr char TAG[] = "dashboard-agenda";

int measure(const dashboard_fonts::FontView &font, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal, sink, nullptr);
}

bool ascii_letter(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool ascii_digit(unsigned char c) { return c >= '0' && c <= '9'; }
int digit_pair_adjustment(unsigned char previous, unsigned char current) {
    if (!ascii_digit(previous) || !ascii_digit(current)) return 0;
    constexpr uint8_t left[10] = {1,1,1,0,0,0,0,0,0,0};
    constexpr uint8_t right[10] = {0,1,0,0,0,0,0,0,0,0};
    return 1 - int(right[previous - '0']) - int(left[current - '0']);
}
bool ascii_sentence_punctuation(unsigned char c) {
    return c == ',' || c == '.' || c == ':' || c == ';' || c == '!' || c == '?';
}
bool ascii_word(unsigned char c) { return ascii_letter(c) || ascii_digit(c); }
int tracked_text_width(const dashboard_fonts::FontView &font, const char *text,
                       int punctuation_tracking = 0) {
    int width=measure(font,text);
    if(!text)return width;
    const auto *p=reinterpret_cast<const unsigned char *>(text);
    while(p[0]&&p[1]) {
        if(ascii_letter(p[0])&&ascii_letter(p[1]))++width;
        width+=digit_pair_adjustment(p[0],p[1]);
        if(punctuation_tracking>0 &&
           ((ascii_sentence_punctuation(p[0])&&ascii_word(p[1])) ||
            (ascii_word(p[0])&&ascii_sentence_punctuation(p[1])))) width+=punctuation_tracking;
        ++p;
    }
    return width;
}

void discard_pixel(void *, int16_t, int16_t, uint8_t) {}

bool draw_centered_message(dashboard_canvas::Canvas &canvas,
                           const dashboard_field_index::Component &component,
                           const dashboard_fonts::FontView &font, const char *text,
                           int top, int bottom, bool english) {
    dashboard_fonts::Bounds ink{};
    dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal,
                               discard_pixel, nullptr, &ink);
    const int punctuation_tracking = english ? 2 : 0;
    const int text_width = tracked_text_width(font, text, punctuation_tracking);
    if (!ink.valid || text_width <= 0 || text_width > int(component.pixels.w) - 24 || top >= bottom) return false;
    const int x = (int(component.pixels.w) - text_width) / 2;
    const int center_y = (top + bottom) / 2;
    const int ink_top_from_baseline = int(ink.y) - int(font.nominal);
    const int baseline = center_y - ink_top_from_baseline - int(ink.h) / 2;
    return dashboard_canvas::draw_text(canvas, component, FIELD_ROW_BASE, REV_AGENDA,
        font, nullptr, text, static_cast<int16_t>(x), static_cast<int16_t>(baseline),
        false, false, 1, true, false, false, false, static_cast<int8_t>(punctuation_tracking));
}

bool draw_clock_count(dashboard_canvas::Canvas &canvas,
                      const dashboard_field_index::Component &component,
                      const char *text,int right,int baseline) {
    if(!canvas.u8g2_ready||!canvas.gray2||canvas.gray2_bytes!=dashboard_raster::gray2_bytes)return false;
    const size_t length=std::strlen(text);
    if(!length)return false;
    int width=0;
    for(const char *p=text;*p;++p)width+=int(dashboard_clock_pixels::glyph_width(*p));
    width+=int(length-1);
    const int start=right-width;
    int left=int(component.pixels.w),top=int(component.pixels.h),ink_right=0,ink_bottom=0;
    int cursor=start;
    for(const char *p=text;*p;++p) {
        const uint8_t *rows=dashboard_clock_pixels::glyph(*p);
        if(!rows)return false;
        const unsigned glyph_width=dashboard_clock_pixels::glyph_width(*p);
        for(int y=0;y<12;++y)for(unsigned x=0;x<glyph_width;++x) {
            if(!(rows[y]&(0x80U>>x)))continue;
            const int local_x=cursor+x,local_y=baseline-12+y;
            if(local_x<0||local_y<0||local_x>=component.pixels.w||local_y>=component.pixels.h)continue;
            const uint16_t px=uint16_t(component.pixels.x+local_x),py=uint16_t(component.pixels.y+local_y);
            if(!dashboard_raster::fill_gray2(canvas.gray2,canvas.gray2_bytes,px,py,1,1,0))return false;
            u8g2_DrawPixel(&canvas.u8g2,px,py);
            left=std::min(left,local_x);top=std::min(top,local_y);
            ink_right=std::max(ink_right,local_x+1);ink_bottom=std::max(ink_bottom,local_y+1);
        }
        cursor+=int(glyph_width)+1;
    }
    if(ink_right<=left||ink_bottom<=top)return false;
    return dashboard_canvas::add_field_region(canvas,component,FIELD_COUNT,REV_AGENDA,
        {uint16_t(left),uint16_t(top),uint16_t(ink_right-left),uint16_t(ink_bottom-top)});
}

bool valid_time(const char *text) {
    return text && std::strlen(text)==5 && text[2]==':' &&
        ascii_digit(static_cast<unsigned char>(text[0])) && ascii_digit(static_cast<unsigned char>(text[1])) &&
        ascii_digit(static_cast<unsigned char>(text[3])) && ascii_digit(static_cast<unsigned char>(text[4]));
}

bool draw_clock_time(dashboard_canvas::Canvas &canvas,
                     const dashboard_field_index::Component &component,
                     uint32_t field_id,const char *text,int right,int baseline) {
    if(!valid_time(text)||!canvas.u8g2_ready||!canvas.gray2||
       canvas.gray2_bytes!=dashboard_raster::gray2_bytes)return false;
    constexpr int pair_width=17,gap=1,colon_width=4,height=12;
    constexpr int total_width=pair_width+gap+colon_width+gap+pair_width;
    const int start=right-total_width,top=baseline-height;
    const int colon_x=start+pair_width+gap+1;
    const int second_x=start+pair_width+gap+colon_width+gap;
    int left=int(component.pixels.w),ink_top=int(component.pixels.h),ink_right=0,ink_bottom=0;
    const auto put=[&](int x,int y)->bool {
        if(x<0||y<0||x>=component.pixels.w||y>=component.pixels.h)return false;
        const uint16_t sx=uint16_t(component.pixels.x+x),sy=uint16_t(component.pixels.y+y);
        if(!dashboard_raster::fill_gray2(canvas.gray2,canvas.gray2_bytes,sx,sy,1,1,0))return false;
        u8g2_DrawPixel(&canvas.u8g2,sx,sy);
        left=std::min(left,x);ink_top=std::min(ink_top,y);
        ink_right=std::max(ink_right,x+1);ink_bottom=std::max(ink_bottom,y+1);
        return true;
    };
    const auto pair=[&](int x,const char *digits)->bool {
        for(int n=0;n<2;++n) {
            const uint8_t *rows=dashboard_clock_pixels::glyph(digits[n]);
            if(!rows)return false;
            const int glyph_x=x+n*9;
            for(int y=0;y<height;++y)for(int dx=0;dx<8;++dx)
                if((rows[y]&(0x80U>>dx))&&!put(glyph_x+dx,top+y))return false;
        }
        return true;
    };
    if(!pair(start,text)||!pair(second_x,text+3))return false;
    if(!put(colon_x,top+3)||!put(colon_x,top+4)||
       !put(colon_x,top+8)||!put(colon_x,top+9)||ink_right<=left||ink_bottom<=ink_top)return false;
    return dashboard_canvas::add_field_region(canvas,component,field_id,REV_AGENDA,
        {uint16_t(left),uint16_t(ink_top),uint16_t(ink_right-left),uint16_t(ink_bottom-ink_top)});
}

bool draw_line(dashboard_canvas::Canvas &canvas,
               const dashboard_field_index::Component &component,
               uint32_t field_id, int x1, int y1, int x2, int y2) {
    if (x1 != x2 && y1 != y2) return false;
    const int width = x1 == x2 ? 1 : x2 - x1 + 1;
    const int height = y1 == y2 ? 1 : y2 - y1 + 1;
    if (x1 < 0 || y1 < 0 || x2 < x1 || y2 < y1 ||
        x2 >= component.pixels.w || y2 >= component.pixels.h) return false;
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            static_cast<uint16_t>(component.pixels.x + x1),
            static_cast<uint16_t>(component.pixels.y + y1),
            static_cast<uint16_t>(width), static_cast<uint16_t>(height), 0)) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_AGENDA,
        {static_cast<uint16_t>(x1), static_cast<uint16_t>(y1),
         static_cast<uint16_t>(width), static_cast<uint16_t>(height)});
}

bool draw_checkbox(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component &component,
                   uint32_t field_id, int x, int y, bool checked) {
    constexpr int size=13,stroke=2;
    if (!canvas.gray2 || canvas.gray2_bytes != dashboard_raster::gray2_bytes ||
        x < 0 || y < 0 || x + size > component.pixels.w || y + size > component.pixels.h) return false;
    auto *frame = canvas.gray2;
    for (int py = 0; py < size; ++py) for (int px = 0; px < size; ++px) {
        const bool border = px < stroke || px >= size-stroke || py < stroke || py >= size-stroke;
        const bool tick = checked && ((px >= 2 && px <= 5 && py == 6 + (px - 2)) ||
            (px >= 5 && px <= 9 && py == 9 - (px - 5)));
        if (!border && !tick) continue;
        const unsigned sx = unsigned(component.pixels.x + x + px);
        const unsigned sy = unsigned(component.pixels.y + y + py);
        const size_t pixel = size_t(sy) * dashboard_raster::width + sx;
        const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
        frame[pixel >> 2] &= uint8_t(~(3U << shift));
    }
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_AGENDA,
        {static_cast<uint16_t>(x), static_cast<uint16_t>(y), size, size});
}

bool truncate_to_width(const dashboard_fonts::FontView &font, const char *source,
                       int maximum, char *output, size_t output_size,
                       int punctuation_tracking = 0) {
    if (!output || !output_size || maximum < 0) return false;
    output[0] = '\0';
    if (!source) return true;
    const auto *bytes = reinterpret_cast<const uint8_t *>(source);
    size_t length = std::strlen(source), cursor = 0, written = 0;
    while (cursor < length) {
        const size_t start = cursor;
        const uint8_t lead = bytes[cursor++];
        size_t continuation = lead < 0x80 ? 0 : (lead >= 0xC2 && lead <= 0xDF ? 1 :
            lead >= 0xE0 && lead <= 0xEF ? 2 : lead >= 0xF0 && lead <= 0xF4 ? 3 : 0);
        if (continuation > length - cursor) continuation = 0;
        cursor += continuation;
        if (written + (cursor - start) >= output_size) break;
        std::memcpy(output + written, source + start, cursor - start);
        written += cursor - start;
        output[written] = '\0';
        if (tracked_text_width(font, output, punctuation_tracking) > maximum) {
            output[written = written - (cursor - start)] = '\0';
            break;
        }
    }
    if (cursor < length && output_size - written > 4) {
        const char ellipsis[] = "…";
        if (tracked_text_width(font, ellipsis, punctuation_tracking) <= maximum) {
            if (written + sizeof(ellipsis) <= output_size) std::memcpy(output + written, ellipsis, sizeof(ellipsis));
            while (written && tracked_text_width(font, output, punctuation_tracking) > maximum) {
                size_t cut = written - 1;
                while (cut && (static_cast<uint8_t>(output[cut]) & 0xC0U) == 0x80U) --cut;
                written = cut;
                output[cut] = '\0';
                if (cut + sizeof(ellipsis) <= output_size) std::memcpy(output + cut, ellipsis, sizeof(ellipsis));
            }
        }
    }
    return true;
}

bool render_one(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                const AgendaView &view, const dashboard_fonts::Catalog &fonts,
                bool protected_only) {
    const auto *title16 = dashboard_fonts::find(fonts, "noto16b");
    const auto *body16 = dashboard_fonts::find(fonts, "clfn16-bold");
    dashboard_fonts::FontView label_font{};
    if (!dashboard_fonts::open_pack(dashboard_h5_agenda_label::pack, sizeof(dashboard_h5_agenda_label::pack), label_font)) return false;
    if (label_font.glyph_count != sizeof(dashboard_h5_agenda_label::ink_bounds) / 4U) return false;
    label_font.ink_bounds = dashboard_h5_agenda_label::ink_bounds;
    const auto *label13 = &label_font;
    if (!title16 || !body16 || !label13 || component.pixels.w < 220 ||
        component.pixels.h < 80 || view.item_count > 5) {
        ESP_LOGE(TAG,"render precondition id=%s w=%u h=%u rows=%u fonts=%u items=%u",
            view.id,unsigned(component.pixels.w),unsigned(component.pixels.h),unsigned(component.grid.rows),
            title16!=nullptr,unsigned(view.item_count));
        return false;
    }
    const int width = component.pixels.w;
    dashboard_h5_pixel_font::State pixel_state{};
    dashboard_fonts::FontView pixel_font{};
    if (!dashboard_h5_pixel_font::open(pixel_state, pixel_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;
    const double scale = std::min(width / 800.0, component.pixels.h / 480.0);
    const double pad_x = (width - 800 * scale) / 2;
    const double pad_y = (component.pixels.h - 480 * scale) / 2;
    // H5 agenda wraps its entire card in matrix(.92 0 0 .92 32 31).
    const auto px = [&](double x) { return int(std::lround(pad_x + (32 + 0.92 * x) * scale)); };
    const auto py = [&](double y) { return int(std::lround(pad_y + (31 + 0.92 * y) * scale)); };
    const char *title = view.english ? "Today's Tasks" : "今日待办";
    const int title_width=measure(*title16,title);
    if (title_width > width - 24) {
        ESP_LOGE(TAG,"title overflow id=%s width=%d card=%u",view.id,title_width,unsigned(width)); return false;
    }
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_TITLE, REV_AGENDA,
            *title16, nullptr, title, static_cast<int16_t>(px(36) - 5), static_cast<int16_t>(py(58)), true)) {
        ESP_LOGE(TAG,"title draw failed id=%s language=%s x=12 baseline=20 width=%u height=%u",
            view.id,view.english?"en":"zh",unsigned(width),unsigned(component.pixels.h)); return false;
    }
    const char *label = view.english ? "done" : "已完成";
    const int label_right = px(view.english ? 764 : 650);
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_COUNT_LABEL, REV_AGENDA,
            *label13, nullptr, label, static_cast<int16_t>(label_right - measure(*label13, label)),
            static_cast<int16_t>(py(55)), true)) return false;
    if (protected_only) return true;

    char count[24]{};
    if (!view.valid) std::strcpy(count, "-");
    else std::snprintf(count, sizeof(count), "%u/%u",
        unsigned(view.completed_count), unsigned(view.total_count));
    const int count_right = px(view.english ? 650 : 764);
    if (!draw_clock_count(canvas,component,count,count_right,py(55)+2) ||
        !draw_line(canvas, component, FIELD_RULE, px(36), py(84), px(764) - 1, py(84))) return false;

    constexpr double safe_bottom=(480.0-12.0*3.0-31.0)/0.92;
    const bool all_done = view.valid && view.total_count > 0 &&
        view.completed_count == view.total_count && view.pending_count == 0;
    const bool free_day = view.valid && view.total_count == 0 &&
        view.completed_count == 0 && view.pending_count == 0;
    if (all_done || free_day) {
        const char *message = all_done
            ? (view.english ? "All done. Great work today." : "都搞定啦，辛苦了")
            : (view.english ? "A free day is a gift too." : "没有安排的一天，也很珍贵");
        return draw_centered_message(canvas, component, *body16, message,
            py(84) + 6, py(safe_bottom) - 6, view.english);
    }

    constexpr double pixel_unit=3.0/0.92;
    constexpr double safe_left=(12.0*3.0-32.0)/0.92;
    constexpr double safe_right=(800.0-12.0*3.0-32.0)/0.92;
    constexpr double checkbox_size=13.0*pixel_unit;
    constexpr double task_x=safe_left+checkbox_size+2.0*pixel_unit;
    constexpr double first_baseline=143.0,row_step=94.0;
    constexpr double body_top=first_baseline-18.0-checkbox_size/2.0;
    constexpr double body_bottom=first_baseline+3.0*row_step;
    constexpr double divider_bottom=86.0;
    const double body_offset=((safe_bottom-body_bottom)-(body_top-divider_bottom))/2.0+20.0;
    const bool overflow=view.valid&&(view.pending_count>4||view.item_count>4);
    const size_t rows=view.valid?std::min<size_t>(view.item_count,overflow?3:4):0;
    const int punctuation_tracking=view.english?2:0;
    const int safe_left_px=px(safe_left),safe_right_px=px(safe_right),
        task_x_px=px(task_x)+(view.english?2:0);
    const int checkbox_width=std::max(1,int(std::lround(13.0*3.0*scale)));
    for (size_t i = 0; i < rows; ++i) {
        const auto &item = view.items[i];
        const double source_baseline=first_baseline+double(i)*row_step+body_offset;
        const int top=py(source_baseline-18.0-checkbox_size/2.0)-1;
        const int baseline=py(source_baseline);
        const uint32_t check_id = FIELD_CHECK_BASE + uint32_t(i);
        if (!draw_checkbox(canvas, component, check_id, safe_left_px, top, item.completed)) return false;

        const bool has_time=valid_time(item.time);
        const double time_width_vb=has_time?40.0*pixel_unit:0.0;
        const double time_x_vb=has_time?safe_right-time_width_vb:safe_right;
        const double badge_width_vb=item.overdue?96.0:0.0;
        const double badge_x_vb=item.overdue
            ?(has_time?time_x_vb-pixel_unit-badge_width_vb:safe_right-badge_width_vb):0.0;
        const int badge_x=item.overdue?px(badge_x_vb):0;
        const int badge_width=item.overdue?std::max(1,int(std::lround(badge_width_vb*0.92*scale))):0;
        // Match H5: reserve the rightmost visible element first (time, then
        // overdue badge). The title ends before that reservation with a 2px gap.
        const int title_right=item.overdue?px(badge_x_vb-2.0*pixel_unit)
            :has_time?px(time_x_vb-2.0*pixel_unit):safe_right_px;
        const int title_width=std::max(0,title_right-task_x_px);
        const char *badge=item.overdue?(view.english?"Late":"逾期"):"";
        if (item.overdue) {
            const uint32_t late_id = FIELD_LATE_BASE + uint32_t(i);
            const int late_y=py(source_baseline-40.0)-2;
            const int late_height=std::max(1,int(std::lround(48.0*0.92*scale)));
            if (badge_x < safe_left_px+checkbox_width || badge_width<=0 || late_y+late_height>component.pixels.h ||
                !dashboard_canvas::fill_rect(canvas, component, late_id, REV_AGENDA,
                    {static_cast<uint16_t>(badge_x), static_cast<uint16_t>(late_y),
                     static_cast<uint16_t>(badge_width), static_cast<uint16_t>(late_height)}, 0) ||
                !dashboard_canvas::draw_text(canvas, component, late_id, REV_AGENDA,
                    pixel_font, nullptr, badge,
                    static_cast<int16_t>(badge_x+(badge_width-measure(pixel_font,badge))/2),
                    static_cast<int16_t>(py(source_baseline-5.0)-2),false,true)) return false;
        }
        // draw_clock_time takes the right edge; time_x is its left edge.
        if (has_time&&!draw_clock_time(canvas,component,FIELD_TIME_BASE+uint32_t(i),item.time,safe_right_px,baseline))return false;
        char clipped[64]{};
        if (title_width<=0 || !truncate_to_width(*body16,item.title,title_width,
                clipped, sizeof(clipped),punctuation_tracking) ||
            !dashboard_canvas::draw_text(canvas, component, FIELD_ROW_BASE + uint32_t(i), REV_AGENDA,
                *body16,nullptr,clipped,static_cast<int16_t>(task_x_px),static_cast<int16_t>(baseline),
                false,false,1,true,false,false,false,static_cast<int8_t>(punctuation_tracking))) return false;
        if (item.high_priority && !dashboard_canvas::draw_text(canvas, component, check_id, REV_AGENDA,
                pixel_font,nullptr,"!",static_cast<int16_t>(safe_left_px+checkbox_width/2-measure(pixel_font,"!")/2),
                static_cast<int16_t>(py(source_baseline-7.0)-1))) return false;
    }
    if (overflow) {
        char more[24]{};
        std::snprintf(more, sizeof(more), view.english ? "+%u more" : "+%u 项",
            unsigned(std::max<uint16_t>(view.pending_count,view.item_count)-static_cast<uint16_t>(rows)));
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_ROW_BASE + 4, REV_AGENDA,
                *body16,nullptr,more,static_cast<int16_t>(task_x_px),
                static_cast<int16_t>(py(first_baseline+3.0*row_step+body_offset)),false,false,1,true)) return false;
    }
    return true;
}
} // namespace

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components, size_t component_count,
                   const AgendaView *agenda, size_t agenda_count,
                   const dashboard_fonts::Catalog &fonts, bool protected_gray_only) {
    if ((component_count && !components) || (agenda_count && !agenda)) return false;
    size_t active = 0;
    for (size_t i = 0; i < component_count; ++i)
        active += std::strcmp(components[i].kind, "agenda_today") == 0;
    if (active != agenda_count) {
        ESP_LOGE(TAG,"instance count mismatch layout=%u snapshots=%u",unsigned(active),unsigned(agenda_count));
        return false;
    }
    const bool singleton_snapshot=active==1 && agenda_count==1;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "agenda_today") != 0) continue;
        const AgendaView *match = singleton_snapshot ? &agenda[0] : nullptr;
        if (!singleton_snapshot) {
            for (size_t a = 0; a < agenda_count; ++a)
                if (dashboard_layout::stable_instance_key(agenda[a].id) == components[i].instance_key) {
                    if (match) {
                        ESP_LOGE(TAG,"duplicate view kind=%s stable_key=%llu view_id=%s",components[i].kind,
                            static_cast<unsigned long long>(components[i].instance_key),agenda[a].id);
                        return false;
                    }
                    match = &agenda[a];
                }
        }
        if (!match) {
            ESP_LOGE(TAG,"missing view kind=%s stable_key=%llu snapshot_count=%u",components[i].kind,
                static_cast<unsigned long long>(components[i].instance_key),unsigned(agenda_count));
            return false;
        }
        if (!render_one(canvas, components[i], *match, fonts, protected_gray_only)) return false;
    }
    return active <= dashboard_layout::max_instances;
}
} // namespace dashboard_agenda_renderer
