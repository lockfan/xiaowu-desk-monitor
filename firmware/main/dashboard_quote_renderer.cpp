#include "dashboard_quote_renderer.hpp"
#include "daily_quote_catalog.hpp"
#include "dashboard_quote_catalog_layout.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include "dashboard_h5_quote_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>

namespace dashboard_quote_renderer {
#ifdef MSP_DASHBOARD_TEST
static LayoutTrace test_layout{};
const LayoutTrace &last_test_layout() { return test_layout; }
#endif
namespace {
constexpr uint32_t FIELD_BODY = 0x51554F54U; // QUOT
constexpr uint32_t FIELD_AUTHOR = 0x41555448U; // AUTH
static_assert(sizeof(dashboard_quote_layout::plans) /
              sizeof(dashboard_quote_layout::plans[0]) == DAILY_QUOTE_CATALOG_COUNT * 2);
constexpr uint32_t RENDER_REVISION = 2;
constexpr size_t max_text_bytes = sizeof(QuoteView::text);
constexpr size_t max_line_bytes = 193;

void no_pixels(void *, int16_t, int16_t, uint8_t) {}

size_t codepoint_bytes(const unsigned char *p) {
    if (!p[0]) return 0;
    if (p[0] < 0x80) return 1;
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) return 2;
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) return 3;
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) return 4;
    return 1;
}

int measure(const dashboard_fonts::FontView &font,
            const dashboard_fonts::FontView *fallback, const char *text) {
    const int16_t end = dashboard_fonts::draw_utf8(font, fallback, text, 0, font.nominal,
                                                    no_pixels, nullptr, nullptr);
    return end;
}

bool append_bytes(char *dest, size_t capacity, const char *src, size_t bytes) {
    const size_t used = std::strlen(dest);
    if (used + bytes >= capacity) return false;
    std::memcpy(dest + used, src, bytes);
    dest[used + bytes] = '\0';
    return true;
}

bool normalize_english_apostrophes(const char *input, char *output, size_t capacity, bool catalog_line) {
    if (!input || !output || capacity == 0) return false;
    const size_t input_bytes = std::strlen(input);
    size_t read = 0, written = 0;
    while (read < input_bytes) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(input + read);
        const size_t remaining = input_bytes - read;
        const auto ascii_letter = [](unsigned char c) { return (c | 0x20U) >= 'a' && (c | 0x20U) <= 'z'; };
        bool contraction = false;
        if (catalog_line && read && remaining >= 4 && ascii_letter(input[read - 1]) &&
            bytes[0] == 0xE2 && bytes[1] == 0x80 && bytes[2] == 0x98) {
            const char *suffix = input + read + 3;
            const size_t letters = std::strspn(suffix, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
            contraction = (letters == 1 && std::strchr("stdm", suffix[0])) ||
                (letters == 2 && (!std::strncmp(suffix,"re",2) || !std::strncmp(suffix,"ve",2) || !std::strncmp(suffix,"ll",2)));
        }
        if (remaining >= 3 && bytes[0] == 0xE2 && bytes[1] == 0x80 && (bytes[2] == 0x99 || contraction)) {
            if (written + 3 >= capacity) return false;
            output[written++] = static_cast<char>(0xE2);
            output[written++] = static_cast<char>(0x80);
            output[written++] = static_cast<char>(0x99);
            read += 3;
        } else if (remaining >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBC && bytes[2] == 0x87) {
            if (written + 3 >= capacity) return false;
            output[written++] = static_cast<char>(0xE2);
            output[written++] = static_cast<char>(0x80);
            output[written++] = static_cast<char>(0x99);
            read += 3;
        } else if (bytes[0] == '\'') {
            if (written + 3 >= capacity) return false;
            output[written++] = static_cast<char>(0xE2);
            output[written++] = static_cast<char>(0x80);
            output[written++] = static_cast<char>(0x99);
            ++read;
        } else {
            if (written + 1 >= capacity) return false;
            output[written++] = input[read++];
        }
    }
    output[written] = '\0';
    return true;
}

bool quote_english_metrics(const char *text, int size, double &ascent, double &descent, double *width = nullptr) {
    if (size < 7 || size > 36) return false;
    ascent = descent = 0;
    if (width) *width = 0;
    const auto *p = reinterpret_cast<const unsigned char *>(text);
    while (*p) {
        const size_t bytes = codepoint_bytes(p); uint32_t cp = p[0];
        if (bytes == 2) cp = ((p[0]&31U)<<6) | (p[1]&63U);
        else if (bytes == 3) cp = ((p[0]&15U)<<12) | ((p[1]&63U)<<6) | (p[2]&63U);
        else if (bytes == 4) cp = ((p[0]&7U)<<18) | ((p[1]&63U)<<12) | ((p[2]&63U)<<6) | (p[3]&63U);
        if (cp == 0x2019U || cp == 0xFF07U) cp = '\'';
        const auto *begin = dashboard_h5_quote_metrics::codepoints;
        const auto *end = begin + dashboard_h5_quote_metrics::count;
        const auto *found = std::lower_bound(begin,end,cp);
        if (found == end || *found != cp) return false;
        const size_t index = (size_t(size - 7) * dashboard_h5_quote_metrics::count + size_t(found - begin)) * 4;
        ascent = std::max(ascent, double(dashboard_h5_quote_metrics::values[index]));
        descent = std::max(descent, double(dashboard_h5_quote_metrics::values[index + 1]));
        if (width) *width += double(dashboard_h5_quote_metrics::values[index + 2] |
                                   (unsigned(dashboard_h5_quote_metrics::values[index + 3]) << 8)) / 256;
        p += bytes;
    }
    if (!ascent) ascent = size * .79;
    if (!descent) descent = size * .22;
    return true;
}

double quote_line_width(const dashboard_fonts::FontView &font, const char *text, int size) {
    double ascent=0,descent=0,width=0;
    if (quote_english_metrics(text,size,ascent,descent,&width)) return width;
    return double(measure(font,nullptr,text))*size/font.nominal;
}

bool fits_h5_line_height(const dashboard_fonts::FontView &font, const char *first_line,
                         const char *last_line, size_t count, int size, int height, bool english) {
    if (!count) return false;
    dashboard_fonts::Bounds first{}, last{};
    dashboard_fonts::draw_utf8(font, nullptr, first_line, 0, 0, no_pixels, nullptr, &first);
    dashboard_fonts::draw_utf8(font, nullptr, last_line, 0, 0, no_pixels, nullptr, &last);
    if (!first.valid || !last.valid) return false;
    double ascent = std::ceil(-double(first.y) * size / font.nominal);
    double descent = std::ceil(std::max(0.0, double(last.y + last.h) * size / font.nominal));
    if (english) {
        double first_ascent=0, first_descent=0, last_ascent=0, last_descent=0;
        if (quote_english_metrics(first_line,size,first_ascent,first_descent) &&
            quote_english_metrics(last_line,size,last_ascent,last_descent)) {
            ascent=first_ascent;descent=last_descent;
        }
    }
    return ascent + double(size) * 1.08 * (count - 1) + descent <= height;
}

bool word_in(const char *word, const char *const *list, size_t count) {
    for (size_t i=0; i<count; ++i) if (!std::strcmp(word,list[i])) return true;
    return false;
}

bool h5_english_break_allowed(const char *first, const char *second, double &semantic, bool check_next = true, bool allow_coordinated_start = false) {
    static constexpr const char *function_words[] = {"a","an","the","of","to","from","in","on","at","for","and","or","but","nor","so","yet","with","by","as","than","that","which","who","whom","whose","because","if","when","while","although","though","unless","until","into","upon","over","under","after","before"};
    static constexpr const char *auxiliary[] = {"is","are","was","were","be","been","being","has","have","had","will","would","can","could","should","must","may","might"};
    static constexpr const char *conjunctions[] = {"and","or","but","yet","so","for","nor"};
    auto extract_last = [](const char *s, char out[32]) {
        size_t end=std::strlen(s); while(end && (s[end-1]==' ' || std::strchr(".!?;:,\"') ]",s[end-1]))) --end;
        size_t start=end; while(start && s[start-1]!=' ') --start;
        size_t n=std::min<size_t>(end-start,31); for(size_t i=0;i<n;++i) out[i]=char(std::tolower(static_cast<unsigned char>(s[start+i])));out[n]=0;
    };
    auto extract_first = [](const char *s, char out[32]) {
        while (*s && (*s==' ' || std::strchr("\"'([{",*s))) ++s;
        size_t n=0; while(s[n] && s[n]!=' ' && n<31) { out[n]=char(std::tolower(static_cast<unsigned char>(s[n]))); ++n; } out[n]=0;
    };
    char previous[32]{},next[32]{},last[32]{};
    extract_last(first,previous);extract_first(second,next);extract_last(second,last);
    size_t length=std::strlen(first); while(length && first[length-1]==' ') --length;
    const char tail=length?first[length-1]:0;
    const bool clause_break=tail==';' || tail==':' ||
        (tail==',' && word_in(next,conjunctions,std::size(conjunctions)));
    bool coordinated_start = false;
    if (allow_coordinated_start && word_in(next, conjunctions, std::size(conjunctions))) {
        const char *continuation = std::strchr(second, ' ');
        char word[32]{};
        if (continuation) extract_first(continuation, word);
        coordinated_start = word[0] && !word_in(word, function_words, std::size(function_words));
    }
    if (word_in(previous,function_words,std::size(function_words)) || word_in(previous,auxiliary,std::size(auxiliary)) ||
        (check_next && !clause_break && !coordinated_start && word_in(next,function_words,std::size(function_words))) || word_in(last,function_words,std::size(function_words))) return false;
    semantic=std::strchr(".!?",tail)?0.0:std::strchr(",;:",tail)?0.1:
        (word_in(previous,conjunctions,std::size(conjunctions)) || word_in(next,conjunctions,std::size(conjunctions)))?0.2:0.3;
    return true;
}

bool balance_h5_english(const dashboard_fonts::FontView &font, const char *text, int size,
                        int max_width, int max_height, char lines[5][max_line_bytes], bool allow_coordinated_start = false) {
    uint16_t starts[160]{}; size_t words=0;
    for (size_t i=0;text[i];) {
        while(text[i]==' ') ++i;
        if(!text[i]) break;
        if(words>=std::size(starts)) return false;
        starts[words++]=static_cast<uint16_t>(i); while(text[i]&&text[i]!=' ') ++i;
    }
    if(words<6) return false;
    double best=1e9; size_t best_split=0;
    for(size_t split=3;split<words;++split) {
        const size_t tail_words=words-split;
        if(tail_words<3 || tail_words<(split*4+9)/10) continue;
        size_t first_end=starts[split];while(first_end>starts[0] && text[first_end-1]==' ') --first_end;
        size_t tail_end=std::strlen(text);while(tail_end>starts[split] && text[tail_end-1]==' ') --tail_end;
        const size_t first_len=first_end-starts[0], tail_len=tail_end-starts[split];
        if(first_len>=max_line_bytes || tail_len>=max_line_bytes || tail_len<8) continue;
        char *first=lines[0], *second=lines[1];
        std::memcpy(first,text+starts[0],first_len); first[first_len]=0;
        std::memcpy(second,text+starts[split],tail_len); second[tail_len]=0;
        double semantic=0;
        if(!h5_english_break_allowed(first,second,semantic,true,allow_coordinated_start)) continue;
        const double first_width=quote_line_width(font,first,size);
        const double tail_width=quote_line_width(font,second,size);
        if(first_width>max_width || tail_width>max_width || tail_width<max_width*.5 ||
            !fits_h5_line_height(font,first,second,2,size,max_height,true)) continue;
        const double ratio=tail_width/max_width, diff=(first_width-tail_width)/max_width;
        const double score=2*std::pow(std::max(0.0,.55-ratio),2)+1.2*diff*diff+semantic;
        if(score<best){best=score;best_split=split;}
    }
    if(best==1e9) return false;
    size_t first_end=starts[best_split];while(first_end>starts[0] && text[first_end-1]==' ') --first_end;
    size_t tail_end=std::strlen(text);while(tail_end>starts[best_split] && text[tail_end-1]==' ') --tail_end;
    const size_t first_len=first_end-starts[0], tail_len=tail_end-starts[best_split];
    std::memcpy(lines[0],text+starts[0],first_len);lines[0][first_len]=0;
    std::memcpy(lines[1],text+starts[best_split],tail_len);lines[1][tail_len]=0;
    return true;
}

bool balance_h5_english_three(const dashboard_fonts::FontView &font, const char *text, int size,
                              int max_width, int max_height, char lines[5][max_line_bytes]) {
    uint16_t starts[160]{}; size_t words=0;
    for(size_t i=0;text[i];) {
        while(text[i]==' ') ++i;
        if(!text[i]) break;
        if(words>=std::size(starts)) return false;
        starts[words++]=uint16_t(i);while(text[i]&&text[i]!=' ') ++i;
    }
    if(words<9) return false;
    const auto segment = [&](size_t a,size_t b,char out[max_line_bytes]) {
        const size_t begin=starts[a]; size_t end=b<words?starts[b]:std::strlen(text);
        while(end>begin&&text[end-1]==' ') --end;
        if(end-begin>=max_line_bytes) return false;
        std::memcpy(out,text+begin,end-begin);out[end-begin]=0;return true;
    };
    double best=1e9;size_t best_a=0,best_b=0;
    for(size_t a=3;a+6<=words;++a) {
        if(!segment(0,a,lines[0])) continue;
        const double w0=quote_line_width(font,lines[0],size);
        if(w0>max_width) break;
        for(size_t b=a+3;b+3<=words;++b) {
            const size_t middle=b-a,tail=words-b;
            if(middle<std::max<size_t>(3,(a*4+9)/10) || tail<std::max<size_t>(3,(middle*4+9)/10)) continue;
            if(!segment(a,b,lines[1]) || !segment(b,words,lines[2])) continue;
            size_t tail_chars=0;for(const char *q=lines[2];*q;++q) if(*q!=' ' && (uint8_t(*q)&0xc0U)!=0x80U) ++tail_chars;
            if(tail_chars<8) continue;
            const double w1=quote_line_width(font,lines[1],size);
            const double w2=quote_line_width(font,lines[2],size);
            if(w1>max_width) break;
            if(w2>max_width || w1<max_width*.45 || w2<max_width*.5 ||
                !fits_h5_line_height(font,lines[0],lines[2],3,size,max_height,true)) continue;
            double semantic0=0,semantic1=0;
            if(!h5_english_break_allowed(lines[0],lines[1],semantic0) ||
               !h5_english_break_allowed(lines[1],lines[2],semantic1,false)) continue;
            const double ratio0=w0/max_width,ratio1=w1/max_width,tail_ratio=w2/max_width;
            const double score=1.2*std::pow(ratio0-.7,2)+semantic0+
                1.2*std::pow(ratio1-.7,2)+semantic1+2*std::pow(std::max(0.0,.55-tail_ratio),2)+.025;
            if(score<best){best=score;best_a=a;best_b=b;}
        }
    }
    return best!=1e9 && segment(0,best_a,lines[0]) && segment(best_a,best_b,lines[1]) && segment(best_b,words,lines[2]);
}

bool wrap_text(const dashboard_fonts::FontView &font,
               const dashboard_fonts::FontView *fallback,
               const char *text, int max_width, size_t max_lines,
               bool word_wrap, char lines[5][max_line_bytes], size_t &line_count,
               bool &truncated, bool &split_word) {
    line_count = 1;
    truncated = false;
    split_word = false;
    for (size_t i = 0; i < 5; ++i) lines[i][0] = '\0';
    const auto *cursor = reinterpret_cast<const unsigned char *>(text);
    while (*cursor) {
        if (word_wrap && *cursor == ' ') {
            // Whitespace is retained at the end of a line only when it fits;
            // leading spaces after a wrap are skipped.
            if (!lines[line_count - 1][0]) { ++cursor; continue; }
        }
        size_t token_bytes = codepoint_bytes(cursor);
        if (!token_bytes) break;
        if (word_wrap && *cursor != ' ') {
            size_t word_bytes = 0;
            while (cursor[word_bytes] && cursor[word_bytes] != ' ') {
                const size_t bytes = codepoint_bytes(cursor + word_bytes);
                if (!bytes || word_bytes + bytes >= max_text_bytes) break;
                word_bytes += bytes;
            }
            if (cursor[word_bytes] == ' ') ++word_bytes;
            token_bytes = word_bytes ? word_bytes : token_bytes;
            if (token_bytes >= max_line_bytes) token_bytes = codepoint_bytes(cursor);
        }
        char candidate[max_line_bytes]{};
        std::strncpy(candidate, lines[line_count - 1], sizeof(candidate) - 1);
        if (!append_bytes(candidate, sizeof(candidate), reinterpret_cast<const char *>(cursor), token_bytes)) {
            if (lines[line_count - 1][0] && line_count < max_lines) {
                ++line_count;
                continue;
            }
            truncated = true; break;
        }
        if (measure(font, fallback, candidate) <= max_width) {
            std::strncpy(lines[line_count - 1], candidate, max_line_bytes - 1);
            cursor += token_bytes;
            continue;
        }
        if (word_wrap && !lines[line_count - 1][0] && token_bytes > codepoint_bytes(cursor)) {
            // A single long English word may exceed the line width. Break it
            // only at codepoint boundaries, preserving normal word wrapping
            // for words that fit on a fresh line.
            size_t fitted_bytes = 0;
            char fitted[max_line_bytes]{};
            while (fitted_bytes < token_bytes) {
                const size_t next_bytes = codepoint_bytes(cursor + fitted_bytes);
                if (!next_bytes || fitted_bytes + next_bytes > token_bytes) break;
                if (!append_bytes(fitted, sizeof(fitted),
                                  reinterpret_cast<const char *>(cursor + fitted_bytes), next_bytes) ||
                    measure(font, fallback, fitted) > max_width) {
                    const size_t fitted_size = std::strlen(fitted);
                    // append_bytes may have appended the character that
                    // overflowed; roll back to the previous valid boundary.
                    if (fitted_size >= next_bytes) fitted[fitted_size - next_bytes] = '\0';
                    break;
                }
                fitted_bytes += next_bytes;
            }
            if (fitted_bytes) {
                split_word = true;
                std::strncpy(lines[line_count - 1], fitted, max_line_bytes - 1);
                cursor += fitted_bytes;
                continue;
            }
        }
        if (lines[line_count - 1][0] && line_count < max_lines) {
            ++line_count;
            lines[line_count - 1][0] = '\0';
            if (word_wrap && *cursor == ' ') { ++cursor; continue; }
            continue; // Retry the same codepoint/word on the new line.
        }
        // Preserve a visible truncation mark within the available width.
        truncated = true;
        char *last = lines[line_count - 1];
        while (*last && measure(font, fallback, last) + measure(font, fallback, "…") > max_width) {
            size_t length = std::strlen(last), start = length - 1;
            while (start && (static_cast<unsigned char>(last[start]) & 0xC0) == 0x80) --start;
            last[start] = '\0';
        }
        (void)append_bytes(last, max_line_bytes, "…", std::strlen("…"));
        return true;
    }
    return line_count > 0;
}

const dashboard_fonts::FontView *get_font(const dashboard_fonts::Catalog &fonts,
                                           const char *name) {
    return dashboard_fonts::find(fonts, name);
}

uint32_t render_revision(const dashboard_fonts::FontView &font,
                         const dashboard_fonts::FontView *fallback) {
    uint32_t value = 2166136261U;
    const auto feed = [&value](const char *s) {
        while (*s) { value ^= static_cast<uint8_t>(*s++); value *= 16777619U; }
    };
    feed(font.name);
    if (fallback) feed(fallback->name);
    value ^= uint32_t(font.nominal) << 16 | uint32_t(font.bpp) << 8;
    return value ? value : RENDER_REVISION;
}
} // namespace

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const QuoteView &quote,
            const dashboard_fonts::Catalog &fonts,
            bool protected_only) {
#ifdef MSP_DASHBOARD_TEST
    test_layout = {};
#endif
    const auto *serif32 = get_font(fonts, "han-serif32");
    const char *text = quote.valid && quote.synchronized ? quote.text : "";
    const char *author = quote.valid && quote.synchronized ? quote.author : "";
    if (!serif32) return false;

    const unsigned width = component.pixels.w;
    const unsigned height = component.pixels.h;
    if (width < 40 || height < 44) return false;
    char lines[5][max_line_bytes]{};
    size_t line_count = 0;
    bool truncated = false;
    const bool english = quote.english;
    const bool has_text = text[0] != '\0';

    const auto *body_font = serif32;
    const int body_width = int(width) - 30;
    const int body_height = int(height) - 23;
    int body_size = 0;
    bool centered = false;
    const auto *entry = daily_quote_catalog_at(quote.catalog_index);
    const bool use_catalog_plan = has_text && width == 533 && height == 80 && entry &&
        std::strcmp(text, english ? entry->en : entry->zh) == 0;
    const dashboard_quote_layout::Plan *plan = use_catalog_plan
        ? &dashboard_quote_layout::plans[quote.catalog_index * 2U + unsigned(english)] : nullptr;
    if (plan) {
        body_size = plan->size;
        line_count = plan->count;
        size_t start = 0;
        for (size_t i = 0; i < line_count; ++i) {
            const size_t end = dashboard_quote_layout::positions[plan->offset + i * 2];
            while (start < end && text[start] == ' ') ++start;
            if (end <= start || end - start >= sizeof(lines[i])) return false;
            std::memcpy(lines[i], text + start, end - start);
            start = end;
        }
    } else if (has_text) {
        const int native_width = measure(*body_font, nullptr, text);
        unsigned units = 0, words = 0; bool in_word = false;
        for (const auto *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
            if ((*p & 0xC0U) != 0x80U) ++units;
            if (*p == ' ') in_word = false;
            else if (!in_word) { ++words; in_word = true; }
        }
        const int short_size = english ? (words <= 3 ? 20 : words <= 5 && units <= 30 ? 18 : 0)
                                       : (units <= 8 ? 36 : 0);
        for (int size = short_size ? short_size : 36; size >= (short_size ? 18 : 22); --size) {
            if (std::strlen(text) < max_line_bytes && native_width * size <= body_width * body_font->nominal && size <= body_height) {
                body_size = size; centered = true; line_count = 1;
                std::strncpy(lines[0], text, max_line_bytes - 1); break;
            }
        }
        if (!body_size) {
            for (int size = 27; size >= 7; --size) {
                if (english) {
                    char balanced_lines[5][max_line_bytes]{};
                    if (balance_h5_english(*body_font, text, size, body_width, body_height, balanced_lines)) {
                        (void)balance_h5_english(*body_font, text, size, body_width, body_height, balanced_lines, true);
                        std::memcpy(lines, balanced_lines, sizeof(lines));
                        line_count = 2;
                        body_size = size;
                        break;
                    }
                }
                const size_t max_lines = std::min<size_t>(5, size_t(std::max(1, (body_height * 100 - size * 100) / (size * 108) + 1)));
                bool split_word = false;
                if (!wrap_text(*body_font, nullptr, text, body_width * body_font->nominal / size,
                               max_lines, english, lines, line_count, truncated, split_word)) return false;
                if (!truncated && fits_h5_line_height(*body_font, lines[0], lines[line_count-1], line_count, size, body_height, english)) {
                    if (english && !split_word && line_count == 2 && !balance_h5_english(*body_font, text, size, body_width, body_height, lines)) continue;
                    if (english && !split_word && line_count == 3 && !balance_h5_english_three(*body_font, text, size, body_width, body_height, lines)) continue;
                    body_size = size; break;
                }
            }
        }
        if (!body_size) return false;
    }
#ifdef MSP_DASHBOARD_TEST
    if (has_text) {
        test_layout.size=body_size;test_layout.count=unsigned(line_count);
        for(size_t i=0;i<line_count;++i) std::strncpy(test_layout.lines[i],lines[i],sizeof(test_layout.lines[i])-1);
    }
#endif
    const uint32_t revision = render_revision(*body_font, nullptr);
    if (!has_text) {
        // Register an empty field so the diff engine removes a previous quote
        // while retaining a stable field identity in this component instance.
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_BODY, revision,
                                         *body_font, nullptr, "", 12, 12, true)) return false;
    } else {
        dashboard_fonts::Bounds ink{};
        dashboard_fonts::draw_utf8(*body_font, nullptr, lines[0], 0, 0, no_pixels, nullptr, &ink);
        if (!ink.valid) return false;
        double ascent = std::ceil(-double(ink.y) * body_size / body_font->nominal);
        dashboard_fonts::Bounds last_ink{};
        dashboard_fonts::draw_utf8(*body_font, nullptr, lines[line_count-1], 0, 0, no_pixels, nullptr, &last_ink);
        double descent = last_ink.valid ? std::ceil(std::max(0.0, double(last_ink.y + last_ink.h) * body_size / body_font->nominal)) : 0;
        if (english) {
            double first_ascent=0,first_descent=0,last_ascent=0,last_descent=0;
            if (quote_english_metrics(lines[0],body_size,first_ascent,first_descent) &&
                quote_english_metrics(lines[line_count-1],body_size,last_ascent,last_descent)) {
                ascent=first_ascent;descent=last_descent;
            }
        }
        const double line_height = body_size * 1.08;
        const double total_height = ascent + line_height * (line_count - 1) + descent;
        const bool vertically_centered = centered || (english && line_count > 1);
        const double first_baseline = 9 + ascent + (vertically_centered ? std::max(0.0, (body_height - total_height) / 2) : 0);
        const int body_lift = english && line_count == 2 ? 3 : 0;
        for (size_t i = 0; i < line_count; ++i) {
            const uint16_t placement = plan ? dashboard_quote_layout::positions[plan->offset + i * 2 + 1] : 0;
            const int baseline = plan ? placement & 127 : int(std::lround(first_baseline + line_height * i)) - body_lift;
#ifdef MSP_DASHBOARD_TEST
            test_layout.baselines[i]=baseline;
#endif
            const int line_width = english ? int(std::ceil(quote_line_width(*body_font,lines[i],body_size))) :
                (measure(*body_font, nullptr, lines[i]) * body_size + body_font->nominal - 1) / body_font->nominal;
            int x = plan ? placement >> 7 : centered ? std::max(15, (int(width) - line_width) / 2) : 15;
            char normalized_line[max_line_bytes]{};
            const char *rendered_line = lines[i];
            if (english) {
                if (!normalize_english_apostrophes(lines[i], normalized_line, sizeof(normalized_line), plan != nullptr)) return false;
                rendered_line = normalized_line;
                // Match the scaled draw bounds after apostrophe normalization.
                if (!plan) {
                    dashboard_fonts::Bounds line_ink{};
                    dashboard_fonts::draw_utf8(*body_font, nullptr, rendered_line, 0, 0, no_pixels, nullptr, &line_ink);
                    if (line_ink.valid) {
                        const int ink_right = int(std::ceil(double(line_ink.x + line_ink.w) * body_size / body_font->nominal));
                        const int ink_left = int(std::floor(double(line_ink.x) * body_size / body_font->nominal));
                        const int latest_x = int(width) - ink_right;
                        if (x > latest_x && latest_x >= std::max(0, -ink_left)) x = latest_x;
                    }
                }
            }
            if (!dashboard_canvas::draw_scaled_text(canvas, component, FIELD_BODY + (i >= 4 ? 1U : 0U),
                    revision, *body_font, rendered_line, static_cast<int16_t>(x), static_cast<int16_t>(baseline),
                    static_cast<uint8_t>(body_size), true, english)) return false;
        }
    }

    // The author stamp is independently diffable and stays out of the fixed body layer.
    if (protected_only) return true;

    dashboard_h5_pixel_font::State author_state{};
    dashboard_fonts::FontView author_font{};
    if (!dashboard_h5_pixel_font::open(author_state, author_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;

    // The signature is a compact black stamp, kept inside the card's right and
    // bottom safety padding. It is native Ark12 rather than stretched glyphs.
    char short_author[sizeof(quote.author)]{};
    if (plan && english && dashboard_quote_layout::use_short_author(quote.catalog_index) &&
        std::strcmp(author, entry->author_en) == 0) {
        if (const char *suffix = std::strstr(author, " (")) {
            std::memcpy(short_author, author, static_cast<size_t>(suffix - author));
            author = short_author;
        }
    }

    const int seal_baseline = static_cast<int>(height) - 4;
    const int seal_height = 16;
    const int author_width = measure(author_font, nullptr, author);
    const int seal_width = author[0] ? author_width + 8 : 0;
    const int right = static_cast<int>(width) - 15;
    const int seal_x = right - seal_width;
    const int seal_y = static_cast<int>(height) - 18;
    dashboard_fonts::Bounds author_ink{};
    dashboard_fonts::draw_utf8(author_font, nullptr, author, 0, 0, no_pixels, nullptr, &author_ink);
    const int text_baseline = author_ink.valid
        ? seal_y + seal_height / 2 - (2 * int(author_ink.y) + int(author_ink.h)) / 2
        : seal_baseline - 1;
    if (author[0]) {
        if (seal_x < 18 || seal_y < 0 || right > static_cast<int>(width) - 8) return false;
        if (!dashboard_canvas::fill_rect(canvas, component, FIELD_AUTHOR, RENDER_REVISION,
                {static_cast<uint16_t>(seal_x), static_cast<uint16_t>(seal_y),
                 static_cast<uint16_t>(seal_width), static_cast<uint16_t>(seal_height)}, 0) ||
            !dashboard_canvas::draw_text(canvas, component, FIELD_AUTHOR, RENDER_REVISION,
                author_font, nullptr, author, static_cast<int16_t>(seal_x + 4),
                static_cast<int16_t>(text_baseline), false, true)) return false;
        // Short signature dash to the left of the inverse stamp.
        constexpr int dash_width = 14;
        constexpr int dash_height = 1;
        const int dash_y = seal_y + (seal_height - dash_height) / 2;
        if (!dashboard_canvas::fill_rect(canvas, component, FIELD_AUTHOR, RENDER_REVISION,
                {static_cast<uint16_t>(seal_x - 18), static_cast<uint16_t>(dash_y), dash_width, dash_height}, 0)) return false;
    } else if (!dashboard_canvas::draw_text(canvas, component, FIELD_AUTHOR, RENDER_REVISION,
                    author_font, nullptr, "", static_cast<int16_t>(right),
                    static_cast<int16_t>(seal_baseline), false)) return false;
    return true;
}

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const QuoteView *quotes,
                   size_t quote_count, const dashboard_fonts::Catalog &fonts,
                   bool protected_only) {
    if ((component_count && !components) || (quote_count && !quotes)) return false;
    size_t active_quotes = 0;
    for (size_t i = 0; i < component_count; ++i)
        active_quotes += std::strcmp(components[i].kind, "daily_quote") == 0 ? 1U : 0U;
    if (active_quotes > 1) return false;
    size_t rendered = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "daily_quote") != 0) continue;
        const QuoteView *match = nullptr;
        for (size_t q = 0; q < quote_count; ++q) {
            if (dashboard_layout::stable_instance_key(quotes[q].id) == components[i].instance_key) {
                if (match) return false;
                match = &quotes[q];
            }
        }
        if (!match || !render(canvas, components[i], *match, fonts, protected_only)) return false;
        ++rendered;
    }
    return rendered == active_quotes; // Current quote component storage is a singleton.
}
} // namespace dashboard_quote_renderer
