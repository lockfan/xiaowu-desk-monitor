#pragma once
#include <cstddef>
#include <cstdint>
#include <array>

namespace display_diff {
constexpr size_t width = 800, height = 480, bytes = width * height / 8;
struct Rect {
    uint16_t x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w == 0 || h == 0; }
};
// Stable semantic identity and geometry belong to the render index; the final
// window is derived from pixels, so font size, bearings and moves cannot leave
// stale pixels behind. Layout revision prevents reuse across different layouts.
constexpr size_t max_regions_per_field = 4;
struct ComponentPosition {
    uint8_t column = 0, row = 0, columns = 1, rows = 1;
};
struct Field {
    uint64_t instance_id;
    uint32_t field_id, layout_revision;
    ComponentPosition component;
    std::array<Rect, max_regions_per_field> regions{};
    size_t region_count = 0;
    // Font pack, face, size, weight and raster metrics are versioned
    // independently of the 3x6 component layout.
    uint32_t render_revision = 0;
};
constexpr size_t max_windows = 8;
constexpr size_t max_protected_rects = 64;
struct Windows {
    std::array<Rect, max_windows> rects{};
    size_t count = 0;
    bool safe = true;
};
inline bool valid(Rect r);
inline Rect aligned_protected_rect(Rect raw) {
    if (raw.empty() || unsigned(raw.x) + raw.w > width ||
        unsigned(raw.y) + raw.h > height) return {};
    const unsigned left = unsigned(raw.x) & ~7U;
    const unsigned right = (unsigned(raw.x) + raw.w + 7U) & ~7U;
    if (right > width || right <= left) return {};
    return {uint16_t(left), raw.y, uint16_t(right - left), raw.h};
}
// MONO1 field refreshes must never clear the protected static layer or a
// divider gradient. Protected rectangles are in physical screen coordinates.
// Any collision is split into disjoint, byte-aligned windows; callers must
// reject the update if the bounded window list cannot represent the result.
inline bool append_unprotected(Rect candidate, const Rect *protected_rects,
                               size_t protected_count, Windows &out) {
    if (!valid(candidate) || protected_count > max_protected_rects ||
        (protected_count && !protected_rects)) return false;
    std::array<Rect, max_windows> pending{};
    size_t pending_count = 1;
    pending[0] = candidate;
    for (size_t p = 0; p < protected_count; ++p) {
        const Rect block = protected_rects[p];
        if (!valid(block)) return false;
        std::array<Rect, max_windows> next{};
        size_t next_count = 0;
        for (size_t i = 0; i < pending_count; ++i) {
            const Rect a = pending[i];
            const unsigned ax1 = a.x, ay1 = a.y, ax2 = ax1 + a.w, ay2 = ay1 + a.h;
            const unsigned bx1 = block.x, by1 = block.y, bx2 = bx1 + block.w, by2 = by1 + block.h;
            const unsigned ix1 = ax1 > bx1 ? ax1 : bx1, iy1 = ay1 > by1 ? ay1 : by1;
            const unsigned ix2 = ax2 < bx2 ? ax2 : bx2, iy2 = ay2 < by2 ? ay2 : by2;
            if (ix1 >= ix2 || iy1 >= iy2) {
                if (next_count == max_windows) return false;
                next[next_count++] = a;
                continue;
            }
            // Top and bottom retain full width. Left and right occupy only
            // the intersection's vertical band, so the pieces never overlap.
            const Rect pieces[4] = {
                {a.x, a.y, a.w, uint16_t(iy1 - ay1)},
                {a.x, uint16_t(iy2), a.w, uint16_t(ay2 - iy2)},
                {a.x, uint16_t(iy1), uint16_t(ix1 - ax1), uint16_t(iy2 - iy1)},
                {uint16_t(ix2), uint16_t(iy1), uint16_t(ax2 - ix2), uint16_t(iy2 - iy1)}
            };
            for (Rect piece : pieces) {
                if (piece.empty()) continue;
                // UC8179 accepts byte-aligned X only. Do not expand a split
                // edge back into the protected span; fail closed instead.
                if ((piece.x & 7U) || (piece.w & 7U)) return false;
                if (next_count == max_windows) return false;
                next[next_count++] = piece;
            }
        }
        pending = next;
        pending_count = next_count;
        if (!pending_count) break;
    }
    if (out.count + pending_count > max_windows) return false;
    for (size_t i = 0; i < pending_count; ++i) out.rects[out.count++] = pending[i];
    return true;
}
inline Rect field_change(const uint8_t *old_frame, const uint8_t *new_frame,
                         Rect indexed_bounds) {
    if (!old_frame || !new_frame || indexed_bounds.empty() || indexed_bounds.x%8 || indexed_bounds.w%8 ||
        unsigned(indexed_bounds.x)+indexed_bounds.w>width ||
        unsigned(indexed_bounds.y)+indexed_bounds.h>height) return {};
    bool changed=false;
    for(unsigned y=indexed_bounds.y;y<unsigned(indexed_bounds.y)+indexed_bounds.h;++y)
        for(unsigned x=indexed_bounds.x;x<unsigned(indexed_bounds.x)+indexed_bounds.w;++x) {
            const size_t offset=y*(width/8)+x/8;
            const uint8_t mask=uint8_t(0x80U>>(x&7));
            changed |= ((old_frame[offset]^new_frame[offset])&mask) != 0;
        }
    // The indexed region is the minimal white-clear/redraw unit for this
    // visual field. Pixel differences decide whether it needs refreshing;
    // shrinking the white pass to changed glyph strokes would leave the
    // rest of a rewritten value (for example the unchanged '%' in "40%" or
    // old antialiasing) outside the field transaction.
    return changed ? indexed_bounds : Rect{};
}
inline Rect screen_region(const Field &field, Rect local) {
    constexpr unsigned grid_columns=3, grid_rows=6;
    const auto &p=field.component;
    if(!p.columns||!p.rows||unsigned(p.column)+p.columns>grid_columns||unsigned(p.row)+p.rows>grid_rows||local.empty())return {};
    const unsigned component_left=(unsigned(p.column)*width+grid_columns/2)/grid_columns;
    const unsigned component_right=(unsigned(p.column+p.columns)*width+grid_columns/2)/grid_columns;
    const unsigned component_top=unsigned(p.row)*height/grid_rows;
    const unsigned component_bottom=unsigned(p.row+p.rows)*height/grid_rows;
    if(unsigned(local.x)+local.w>component_right-component_left||unsigned(local.y)+local.h>component_bottom-component_top)return {};
    const unsigned raw_left=component_left+local.x, raw_right=raw_left+local.w;
    const unsigned left=raw_left&~7U, right=(raw_right+7U)&~7U;
    // The controller aligns X to bytes. A field at a 3-column grid boundary
    // can therefore cover up to seven pixels in the neighboring cell. Keep
    // the indexed ink strictly inside its component, then allow this physical
    // byte envelope; the field diff redraws those pixels from the complete
    // target frame and still rejects intersections with protected gray art.
    if(right>width||left>=right)return {};
    return {uint16_t(left),uint16_t(component_top+local.y),uint16_t(right-left),local.h};
}
inline Windows field_windows(const uint8_t *old_frame,const uint8_t *new_frame,
                             const Field *old_fields,size_t old_count,
                             const Field *new_fields,size_t new_count,
                             const Rect *protected_rects=nullptr,size_t protected_count=0) {
    Windows out{};
    if ((old_count && !old_fields) || (new_count && !new_fields) ||
        ((old_count || new_count) && (!old_frame || !new_frame)) ||
        protected_count > max_protected_rects || (protected_count && !protected_rects)) {
        out.safe=false;
        return out;
    }
    bool overflow=false;
    auto append=[&](Rect r) {
        if (overflow) return;
        const Rect window=field_change(old_frame,new_frame,r);
        if(window.empty())return;
        bool duplicate=false;
        for(size_t k=0;k<out.count;++k)
            if(out.rects[k].x==window.x&&out.rects[k].y==window.y&&out.rects[k].w==window.w&&out.rects[k].h==window.h)duplicate=true;
        if(!duplicate && !append_unprotected(window,protected_rects,protected_count,out)) overflow=true;
    };
    // Pair stable data fields across frames. If a component stays in the same
    // grid cells, union old/new regions even when layout/font revision changes;
    // this covers reflow and changed glyph metrics. A component move keeps old
    // and new regions separate so the gap between them is never cleared.
    for(size_t i=0;i<old_count;++i) {
        const Field &old_field=old_fields[i];
        size_t match=new_count;
        for(size_t j=0;j<new_count;++j)
            if(old_field.instance_id==new_fields[j].instance_id&&old_field.field_id==new_fields[j].field_id) { match=j; break; }
        const size_t old_regions=old_field.region_count<max_regions_per_field?old_field.region_count:max_regions_per_field;
        const auto same_component=[](ComponentPosition a,ComponentPosition b) {
            return a.column==b.column&&a.row==b.row&&a.columns==b.columns&&a.rows==b.rows;
        };
        if(match==new_count || !same_component(old_field.component,new_fields[match].component)) {
            for(size_t k=0;k<old_regions;++k)append(screen_region(old_field,old_field.regions[k]));
            continue;
        }
        const Field &new_field=new_fields[match];
        const size_t new_regions=new_field.region_count<max_regions_per_field?new_field.region_count:max_regions_per_field;
        const size_t regions=old_regions>new_regions?old_regions:new_regions;
        for(size_t k=0;k<regions;++k) {
            if(k>=old_regions) { append(screen_region(new_field,new_field.regions[k])); continue; }
            if(k>=new_regions) { append(screen_region(old_field,old_field.regions[k])); continue; }
            const Rect a=screen_region(old_field,old_field.regions[k]), b=screen_region(new_field,new_field.regions[k]);
            if(a.empty()) { append(b); continue; }
            if(b.empty()) { append(a); continue; }
            const unsigned left=a.x<b.x?a.x:b.x, top=a.y<b.y?a.y:b.y;
            const unsigned right=(unsigned(a.x)+a.w)>(unsigned(b.x)+b.w)?unsigned(a.x)+a.w:unsigned(b.x)+b.w;
            const unsigned bottom=(unsigned(a.y)+a.h)>(unsigned(b.y)+b.h)?unsigned(a.y)+a.h:unsigned(b.y)+b.h;
            append({uint16_t(left),uint16_t(top),uint16_t(right-left),uint16_t(bottom-top)});
        }
    }
    for(size_t j=0;j<new_count;++j) {
        bool matched=false;
        for(size_t i=0;i<old_count;++i)
            if(old_fields[i].instance_id==new_fields[j].instance_id&&old_fields[i].field_id==new_fields[j].field_id&&
               old_fields[i].component.column==new_fields[j].component.column&&old_fields[i].component.row==new_fields[j].component.row&&
               old_fields[i].component.columns==new_fields[j].component.columns&&old_fields[i].component.rows==new_fields[j].component.rows) { matched=true; break; }
        if(matched)continue;
        const size_t regions=new_fields[j].region_count<max_regions_per_field?new_fields[j].region_count:max_regions_per_field;
        for(size_t k=0;k<regions;++k)append(screen_region(new_fields[j],new_fields[j].regions[k]));
    }
    if(overflow) { out.safe=false; out.count=0; }
    return out;
}
struct FieldCursor { size_t old_index = 0, new_index = 0; };

// Emit one bounded page so the sole display owner can update a large scene
// without an unbounded window array. The caller advances its confirmed frame
// after each successful page, then calls again with this cursor.
inline Windows field_windows_page(const uint8_t *old_frame, const uint8_t *new_frame,
                                  const Field *old_fields, size_t old_count,
                                  const Field *new_fields, size_t new_count,
                                  FieldCursor &cursor,
                                  const Rect *protected_rects = nullptr,
                                  size_t protected_count = 0) {
    Windows out{};
    if ((old_count && !old_fields) || (new_count && !new_fields) ||
        ((old_count || new_count) && (!old_frame || !new_frame)) ||
        protected_count > max_protected_rects || (protected_count && !protected_rects) ||
        cursor.old_index > old_count || cursor.new_index > new_count) {
        out.safe = false;
        return out;
    }
    const auto same_component = [](ComponentPosition a, ComponentPosition b) {
        return a.column == b.column && a.row == b.row &&
               a.columns == b.columns && a.rows == b.rows;
    };
    const auto append_rect = [&](Windows &batch, Rect candidate) -> bool {
        const Rect changed_rect = field_change(old_frame, new_frame, candidate);
        return changed_rect.empty() || append_unprotected(changed_rect, protected_rects, protected_count, batch);
    };
    const auto include_rect = [](Rect &bounds, Rect candidate) {
        if (candidate.empty()) return;
        if (bounds.empty()) { bounds = candidate; return; }
        const unsigned left = bounds.x < candidate.x ? bounds.x : candidate.x;
        const unsigned top = bounds.y < candidate.y ? bounds.y : candidate.y;
        const unsigned right = unsigned(bounds.x) + bounds.w > unsigned(candidate.x) + candidate.w
            ? unsigned(bounds.x) + bounds.w : unsigned(candidate.x) + candidate.w;
        const unsigned bottom = unsigned(bounds.y) + bounds.h > unsigned(candidate.y) + candidate.h
            ? unsigned(bounds.y) + bounds.h : unsigned(candidate.y) + candidate.h;
        bounds = {uint16_t(left), uint16_t(top), uint16_t(right - left), uint16_t(bottom - top)};
    };
    const auto append_complete_regions = [&](Windows &batch, Rect bounds,
                                            const std::array<Rect,max_regions_per_field> &regions) {
        if(bounds.empty())return true;
        Windows whole{};
        if(append_unprotected(bounds,protected_rects,protected_count,whole) && whole.count==1 &&
           whole.rects[0].x==bounds.x && whole.rects[0].y==bounds.y &&
           whole.rects[0].w==bounds.w && whole.rects[0].h==bounds.h)
            return append_rect(batch,bounds);
        // A label elsewhere inside the outer box must not cut the percentage
        // into horizontal strips. Start from complete text/bar regions instead.
        for(Rect region:regions)if(!region.empty() &&
            !append_unprotected(region,protected_rects,protected_count,batch))return false;
        for(size_t i=0;i<batch.count;++i)for(size_t j=i+1;j<batch.count;) {
            Rect joined=batch.rects[i];include_rect(joined,batch.rects[j]);
            Windows safe_union{};
            if(append_unprotected(joined,protected_rects,protected_count,safe_union) &&
               safe_union.count==1 && safe_union.rects[0].x==joined.x &&
               safe_union.rects[0].y==joined.y && safe_union.rects[0].w==joined.w &&
               safe_union.rects[0].h==joined.h) {
                batch.rects[i]=joined;
                for(size_t k=j+1;k<batch.count;++k)batch.rects[k-1]=batch.rects[k];
                --batch.count;
            } else ++j;
        }
        return true;
    };
    while (cursor.old_index < old_count) {
        const Field &old_field = old_fields[cursor.old_index];
        size_t match = new_count;
        for (size_t j = 0; j < new_count; ++j)
            if (old_field.instance_id == new_fields[j].instance_id &&
                old_field.field_id == new_fields[j].field_id) { match = j; break; }
        const bool in_place = match < new_count && same_component(old_field.component, new_fields[match].component);
        const Field *next = in_place ? &new_fields[match] : nullptr;
        const size_t old_regions = old_field.region_count < max_regions_per_field ? old_field.region_count : max_regions_per_field;
        const size_t new_regions = next ? (next->region_count < max_regions_per_field ? next->region_count : max_regions_per_field) : 0;
        const size_t regions = old_regions > new_regions ? old_regions : new_regions;
        Windows one{};
        Rect changed_bounds{};
        std::array<Rect,max_regions_per_field> complete_regions{};
        for (size_t k = 0; k < regions; ++k) {
            Rect target{};
            if (k >= old_regions) target = screen_region(*next, next->regions[k]);
            else if (k >= new_regions) target = screen_region(old_field, old_field.regions[k]);
            else {
                const Rect a = screen_region(old_field, old_field.regions[k]);
                const Rect b = screen_region(*next, next->regions[k]);
                if (a.empty()) target = b;
                else if (b.empty()) target = a;
                else {
                    const unsigned left = a.x < b.x ? a.x : b.x;
                    const unsigned top = a.y < b.y ? a.y : b.y;
                    const unsigned right = unsigned(a.x) + a.w > unsigned(b.x) + b.w ? unsigned(a.x) + a.w : unsigned(b.x) + b.w;
                    const unsigned bottom = unsigned(a.y) + a.h > unsigned(b.y) + b.h ? unsigned(a.y) + a.h : unsigned(b.y) + b.h;
                    target = {uint16_t(left), uint16_t(top), uint16_t(right - left), uint16_t(bottom - top)};
                }
            }
            if (!target.empty()) {
                complete_regions[k]=field_change(old_frame,new_frame,target);
                include_rect(changed_bounds,complete_regions[k]);
            }
        }
        // One semantic field may paint disjoint regions (for example a
        // percentage and its progress bar). If both changed, refresh their
        // smallest enclosing rectangle in one clear/redraw waveform. The
        // complete target frame restores unchanged pixels inside that box;
        // append_unprotected still splits it around protected gray/ink/divider
        // regions or fails closed when byte alignment cannot be preserved.
        if (!append_complete_regions(one,changed_bounds,complete_regions)) { out.safe = false; return out; }
        if (out.count + one.count > max_windows) return out;
        for (size_t i = 0; i < one.count; ++i) out.rects[out.count++] = one.rects[i];
        ++cursor.old_index;
    }
    while (cursor.new_index < new_count) {
        const Field &field = new_fields[cursor.new_index];
        bool matched_in_place = false;
        for (size_t i = 0; i < old_count; ++i)
            if (old_fields[i].instance_id == field.instance_id &&
                old_fields[i].field_id == field.field_id &&
                same_component(old_fields[i].component, field.component)) {
                matched_in_place = true;
                break;
            }
        Windows one{};
        if (!matched_in_place) {
            const size_t regions = field.region_count < max_regions_per_field ? field.region_count : max_regions_per_field;
            Rect changed_bounds{};
            std::array<Rect,max_regions_per_field> complete_regions{};
            for (size_t k = 0; k < regions; ++k) {
                const Rect target = screen_region(field, field.regions[k]);
                if (!target.empty()) {
                    complete_regions[k]=field_change(old_frame,new_frame,target);
                    include_rect(changed_bounds,complete_regions[k]);
                }
            }
            if (!append_complete_regions(one,changed_bounds,complete_regions)) { out.safe = false; return out; }
        }
        if (out.count + one.count > max_windows) return out;
        for (size_t i = 0; i < one.count; ++i) out.rects[out.count++] = one.rects[i];
        ++cursor.new_index;
    }
    return out;
}

// A changed field's bounding box can cut through another (unchanged) glyph.
// Expand to complete indexed regions, then merge intersecting windows before
// any waveform. Never expand across protected gray pixels. No new buffers.
inline void consolidate_field_windows(Windows &page, const Field *old_fields, size_t old_count,
                                      const Field *new_fields, size_t new_count,
                                      const Rect *protected_rects, size_t protected_count) {
    const auto intersects=[](Rect a,Rect b) {
        return !a.empty() && !b.empty() && a.x<unsigned(b.x)+b.w && b.x<unsigned(a.x)+a.w &&
               a.y<unsigned(b.y)+b.h && b.y<unsigned(a.y)+a.h;
    };
    const auto unite=[](Rect a,Rect b) {
        const unsigned x=a.x<b.x?a.x:b.x,y=a.y<b.y?a.y:b.y;
        const unsigned right=unsigned(a.x)+a.w>unsigned(b.x)+b.w?unsigned(a.x)+a.w:unsigned(b.x)+b.w;
        const unsigned bottom=unsigned(a.y)+a.h>unsigned(b.y)+b.h?unsigned(a.y)+a.h:unsigned(b.y)+b.h;
        return Rect{uint16_t(x),uint16_t(y),uint16_t(right-x),uint16_t(bottom-y)};
    };
    const auto safe=[&](Rect r) {
        if(!valid(r))return false;
        for(size_t p=0;p<protected_count;++p)if(intersects(r,protected_rects[p]))return false;
        return true;
    };
    bool changed=true;
    while(changed) {
        changed=false;
        for(size_t i=0;i<page.count;++i) {
            for(unsigned list=0;list<2;++list) {
                const Field *fields=list?new_fields:old_fields;
                const size_t count=list?new_count:old_count;
                for(size_t f=0;f<count;++f)for(size_t k=0;k<fields[f].region_count && k<max_regions_per_field;++k) {
                    const Rect region=screen_region(fields[f],fields[f].regions[k]);
                    if(!intersects(page.rects[i],region))continue;
                    const Rect joined=unite(page.rects[i],region);
                    if(safe(joined) && (joined.w!=page.rects[i].w || joined.h!=page.rects[i].h)) {
                        page.rects[i]=joined;changed=true;
                    }
                }
            }
            for(size_t j=i+1;j<page.count;) {
                const Rect joined=unite(page.rects[i],page.rects[j]);
                if(intersects(page.rects[i],page.rects[j]) && safe(joined)) {
                    page.rects[i]=joined;
                    for(size_t k=j+1;k<page.count;++k)page.rects[k-1]=page.rects[k];
                    --page.count;changed=true;
                } else ++j;
            }
        }
    }
}

inline Rect changed(const uint8_t *old_frame, const uint8_t *new_frame) {
    unsigned left = width, top = height, right = 0, bottom = 0;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned b = 0; b < width / 8; ++b) {
            const uint8_t delta = old_frame[y * (width / 8) + b] ^ new_frame[y * (width / 8) + b];
            if (!delta) continue;
            for (unsigned bit = 0; bit < 8; ++bit) if (delta & (0x80U >> bit)) {
                const unsigned x = b * 8 + bit;
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
            }
        }
    }
    if (left == width) return {};
    left &= ~7U; right |= 7U;
    return {static_cast<uint16_t>(left), static_cast<uint16_t>(top),
            static_cast<uint16_t>(right - left + 1), static_cast<uint16_t>(bottom - top + 1)};
}
inline bool valid(Rect r) {
    return !r.empty() && (r.x % 8) == 0 && (r.w % 8) == 0 &&
        unsigned(r.x) + r.w <= width && unsigned(r.y) + r.h <= height;
}
}
