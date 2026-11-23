#pragma once
#include "dashboard_layout_schema.hpp"
#include "display_diff.hpp"
#include <array>
#include <algorithm>

// Pixel port of H5 dashboard-export.ts divider segmentation. No allocation.
namespace dashboard_dividers {
struct Segment { unsigned x1, y1, x2, y2; };
struct Plan { std::array<Segment, 48> segments{}; size_t count=0; bool valid=true; };
inline unsigned edge(unsigned index, unsigned extent, unsigned cells) {
    return (index*extent+cells/2)/cells;
}
inline Plan build(const dashboard_layout::Snapshot &layout) {
    Plan out{};
    if(!dashboard_layout::valid_snapshot(layout)) { out.valid=false; return out; }
    int owners[6][3]; for(auto &row:owners) for(auto &cell:row) cell=-1;
    for(size_t i=0;i<layout.count;++i) {
        const auto &item=layout.items[i]; if(!item.enabled) continue;
        for(unsigned y=item.row-1;y<item.row-1+item.rows;++y)
            for(unsigned x=item.column-1;x<item.column-1+item.columns;++x) owners[y][x]=int(i);
    }
    const auto append=[&](Segment s) {
        if(out.count==out.segments.size()) { out.valid=false; return; }
        out.segments[out.count++]=s;
    };
    constexpr unsigned inset=12; // H5 round(min(800/3,480/6)*0.15).
    for(unsigned column=1;column<3;++column) {
        unsigned row=0;
        while(row<6) {
            const auto boundary=[&](unsigned r) { return owners[r][column-1]!=owners[r][column] &&
                (owners[r][column-1]>=0 || owners[r][column]>=0); };
            if(!boundary(row)) { ++row; continue; }
            const unsigned begin=row; while(row<6 && boundary(row)) ++row;
            const unsigned top=edge(begin,480,6), bottom=edge(row,480,6);
            if(bottom-top>inset*2) append({edge(column,800,3),top+inset,edge(column,800,3),bottom-inset});
        }
    }
    const size_t vertical_count=out.count;
    for(unsigned row=1;row<6;++row) {
        unsigned column=0;
        while(column<3) {
            const auto boundary=[&](unsigned c) { return owners[row-1][c]!=owners[row][c] &&
                (owners[row-1][c]>=0 || owners[row][c]>=0); };
            if(!boundary(column)) { ++column; continue; }
            const unsigned begin=column; while(column<3 && boundary(column)) ++column;
            const unsigned left=edge(begin,800,3),right=edge(column,800,3),y=edge(row,480,6);
            if(right-left<=inset*2) continue;
            unsigned cursor=left+inset;
            for(size_t i=0;i<vertical_count;++i) {
                const auto &v=out.segments[i];
                if(v.x1<=left || v.x1>=right || v.y1>=y || v.y2<=y) continue;
                if(v.x1-inset>cursor) append({cursor,y,v.x1-inset,y});
                cursor=std::max(cursor,v.x1+inset);
            }
            if(right-inset>cursor) append({cursor,y,right-inset,y});
        }
    }
    return out;
}
// Match the browser's linear gradient sampled at pixel centres and rounded
// to four luminance levels. Only the first/last six pixels fade.
inline uint8_t level(unsigned position,unsigned length) {
    const unsigned distance2=std::min(2*position+1,2*(length-position)-1);
    const unsigned fade2=std::min(12U,length/2);
    return distance2>=fade2 ? 0 : uint8_t((3*(fade2-distance2)+fade2/2)/fade2);
}
}
