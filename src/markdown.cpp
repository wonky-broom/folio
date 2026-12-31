// SPDX-License-Identifier: Apache-2.0
#include "folio/markdown.hpp"

#include "stb_truetype.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <sstream>

namespace folio {

namespace {

std::string trim(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r')) ++b;
    size_t e = sv.size();
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r')) --e;
    return std::string(sv.substr(b, e - b));
}

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) {
            lines.emplace_back(text.substr(pos));
            break;
        }
        std::string_view ln = text.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        lines.emplace_back(ln);
        pos = nl + 1;
    }
    return lines;
}

bool is_horizontal_rule(std::string_view t) {
    if (t.size() < 3) return false;
    char ch = t[0];
    if (ch != '-' && ch != '*' && ch != '_') return false;
    size_t count = 0;
    for (char c : t) {
        if (c == ch) ++count;
        else if (c != ' ') return false;
    }
    return count >= 3;
}

// Match ordered list item: "1. text" or "12) text"
bool parse_ordered_item(std::string_view t, std::string& marker_out, std::string& text_out) {
    size_t i = 0;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) ++i;
    if (i == 0 || i + 1 >= t.size()) return false;
    if ((t[i] != '.' && t[i] != ')') || t[i + 1] != ' ') return false;
    marker_out = std::string(t.substr(0, i + 1));
    text_out = trim(t.substr(i + 2));
    return true;
}

struct InlineRun {
    std::string text;
    std::string font_id;  // f_body | f_bold | f_italic | f_mono
    bool is_code = false;
    bool is_link = false;
};

// Parse inline Markdown: **bold**, *italic*, `code`, [label](url)
std::vector<InlineRun> parse_inline(std::string_view src, const std::string& base_font) {
    std::vector<InlineRun> runs;
    auto push = [&](std::string s, const std::string& fid, bool is_code = false, bool is_link = false) {
        if (s.empty()) return;
        if (!runs.empty() && runs.back().font_id == fid &&
            runs.back().is_code == is_code && runs.back().is_link == is_link) {
            runs.back().text += s;
        } else {
            runs.push_back(InlineRun{std::move(s), fid, is_code, is_link});
        }
    };

    size_t i = 0;
    while (i < src.size()) {
        // Inline code: `...`
        if (src[i] == '`') {
            size_t end = src.find('`', i + 1);
            if (end != std::string_view::npos && end > i + 1) {
                push(std::string(src.substr(i + 1, end - i - 1)), "f_mono", true, false);
                i = end + 1;
                continue;
            }
        }
        // Bold: **...**
        if (i + 1 < src.size() && src[i] == '*' && src[i + 1] == '*') {
            size_t end = src.find("**", i + 2);
            if (end != std::string_view::npos && end > i + 2) {
                push(std::string(src.substr(i + 2, end - i - 2)), "f_bold", false, false);
                i = end + 2;
                continue;
            }
        }
        // Italic: *...*
        if (src[i] == '*') {
            size_t end = src.find('*', i + 1);
            if (end != std::string_view::npos && end > i + 1) {
                push(std::string(src.substr(i + 1, end - i - 1)), "f_italic", false, false);
                i = end + 1;
                continue;
            }
        }
        // Link: [label](url)
        if (src[i] == '[') {
            size_t rb = src.find(']', i + 1);
            if (rb != std::string_view::npos && rb + 1 < src.size() && src[rb + 1] == '(') {
                size_t rp = src.find(')', rb + 2);
                if (rp != std::string_view::npos) {
                    push(std::string(src.substr(i + 1, rb - i - 1)), base_font, false, true);
                    i = rp + 1;
                    continue;
                }
            }
        }
        push(std::string(1, src[i]), base_font, false, false);
        ++i;
    }
    return runs;
}

std::string strip_inline_text(const std::vector<InlineRun>& runs) {
    std::string out;
    for (const auto& r : runs) out += r.text;
    return out;
}

bool next_utf8_cp(std::string_view s, size_t& pos, uint32_t& cp) {
    if (pos >= s.size()) return false;
    unsigned char c = static_cast<unsigned char>(s[pos++]);
    if (c < 0x80) cp = c;
    else if ((c & 0xE0) == 0xC0 && pos < s.size())
        cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[pos++]) & 0x3F);
    else if ((c & 0xF0) == 0xE0 && pos + 1 < s.size()) {
        cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[pos]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[pos + 1]) & 0x3F);
        pos += 2;
    } else if ((c & 0xF8) == 0xF0 && pos + 2 < s.size()) {
        cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[pos]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[pos + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[pos + 2]) & 0x3F);
        pos += 3;
    } else cp = 0xFFFD;
    return true;
}

std::string format_page_path(int page_num) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "pages/%04d.fpg", page_num);
    return std::string(buf);
}

struct FontMetricsCache {
    struct Entry {
        stbtt_fontinfo info{};
        bool valid = false;
    };
    std::map<std::string, Entry> fonts;

    void init(const Document& doc) {
        for (const auto& [fid, fd] : doc.manifest.fonts) {
            auto it = doc.assets.find(fd.asset);
            if (it == doc.assets.end() || it->second.size() < 16) continue;
            Entry e;
            if (stbtt_InitFont(&e.info, it->second.data(), 0)) {
                e.valid = true;
                fonts[fid] = e;
            }
        }
    }

    double measure_mm(const std::string& fid, double size_mm, std::string_view text) const {
        auto it = fonts.find(fid);
        if (it == fonts.end() || !it->second.valid) {
            return double(text.size()) * size_mm * 0.50;
        }
        const auto& fi = it->second.info;
        float scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(size_mm));
        double w = 0.0;
        size_t pos = 0;
        uint32_t cp = 0;
        int prev_gid = 0;
        while (next_utf8_cp(text, pos, cp)) {
            int gid = stbtt_FindGlyphIndex(&fi, int(cp));
            if (prev_gid != 0) {
                w += double(stbtt_GetGlyphKernAdvance(&fi, prev_gid, gid)) * double(scale);
            }
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&fi, gid, &adv, &lsb);
            w += double(adv) * double(scale);
            prev_gid = gid;
        }
        return w;
    }
};

struct LayoutEngine {
    Document& doc;
    MarkdownOptions opts;
    FontMetricsCache metrics;
    int cur_page = 0;
    double cur_y = 0.0;
    double content_w = 0.0;

    LayoutEngine(Document& d, const MarkdownOptions& o) : doc(d), opts(o) {
        content_w = o.page_width_mm - 2.0 * o.margin_mm;
        metrics.init(d);
        new_page();
    }

    void new_page() {
        ++cur_page;
        doc.manifest.pages.push_back(PageDescriptor{
            format_page_path(cur_page), opts.page_width_mm, opts.page_height_mm, 0.0
        });
        FpgPage p;
        p.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.8}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.45, 0.45, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", doc.manifest.title, {opts.margin_mm, 12.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {0.82, 0.82, 0.82, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {0.2}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {opts.margin_mm, 14.5}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {opts.page_width_mm - opts.margin_mm, 14.5}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});

        p.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "pagenum", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.8}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.45, 0.45, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "Page " + std::to_string(cur_page),
                              {opts.page_width_mm - opts.margin_mm - 15.0, opts.page_height_mm - 10.0}, {}});

        doc.pages.push_back(std::move(p));
        cur_y = opts.margin_mm + 4.0;
    }

    void ensure_space(double needed_mm) {
        if (cur_y + needed_mm > opts.page_height_mm - opts.margin_mm) {
            new_page();
        }
    }

    void draw_rule() {
        ensure_space(5.0);
        auto& page = doc.pages.back();
        page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {0.78, 0.78, 0.82, 1.0}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {0.25}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {opts.margin_mm, cur_y + 1.5}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {opts.page_width_mm - opts.margin_mm, cur_y + 1.5}, {}});
        page.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
        cur_y += 4.5;
    }

    // Word-wrap and draw rich inline runs (bold, italic, inline code, links) with exact font metrics
    void draw_inline_runs(const std::string& node_id,
                          const std::vector<InlineRun>& runs,
                          double font_mm,
                          double indent_mm,
                          double r, double g, double b,
                          double space_after_mm,
                          bool draw_quote_bar = false) {
        struct WordTok {
            std::string text;
            std::string font_id;
            bool is_code;
            bool is_link;
            double width_mm;
            bool leading_space;
        };
        std::vector<WordTok> tokens;
        bool pending_space = false;
        for (const auto& run : runs) {
            double sz = run.is_code ? font_mm * 0.90 : font_mm;
            size_t i = 0;
            while (i < run.text.size()) {
                while (i < run.text.size() && run.text[i] == ' ') {
                    pending_space = true;
                    ++i;
                }
                if (i >= run.text.size()) break;
                size_t start = i;
                while (i < run.text.size() && run.text[i] != ' ') ++i;
                std::string w(run.text.substr(start, i - start));
                double wm = metrics.measure_mm(run.font_id, sz, w);
                tokens.push_back(WordTok{std::move(w), run.font_id, run.is_code, run.is_link, wm, pending_space});
                pending_space = false;
            }
        }
        if (tokens.empty()) return;

        // Group tokens into wrapped lines (keeping adjacent non-spaced tokens like `code`) together)
        double max_w = content_w - indent_mm;
        std::vector<std::vector<WordTok>> wrapped;
        wrapped.emplace_back();
        double line_w = 0.0;
        double sp_w = metrics.measure_mm("f_body", font_mm, " ");
        for (size_t i = 0; i < tokens.size(); ) {
            size_t j = i + 1;
            double cluster_w = tokens[i].width_mm;
            while (j < tokens.size() && !tokens[j].leading_space) {
                cluster_w += tokens[j].width_mm;
                ++j;
            }
            double lead_w = (!wrapped.back().empty() && tokens[i].leading_space) ? sp_w : 0.0;
            if (!wrapped.back().empty() && line_w + lead_w + cluster_w > max_w) {
                wrapped.emplace_back();
                line_w = 0.0;
                lead_w = 0.0;
            }
            for (size_t k = i; k < j; ++k) {
                double tk_lead = (k == i) ? lead_w : 0.0;
                if (!wrapped.back().empty() && line_w + tk_lead + tokens[k].width_mm > max_w) {
                    // Last-resort break if an oversized cluster would still overflow the right page edge
                    if (opts.margin_mm + indent_mm + line_w + tk_lead + tokens[k].width_mm >
                        opts.page_width_mm - 2.0) {
                        wrapped.emplace_back();
                        line_w = 0.0;
                        tk_lead = 0.0;
                    }
                }
                wrapped.back().push_back(tokens[k]);
                line_w += tk_lead + tokens[k].width_mm;
            }
            i = j;
        }

        double line_h = font_mm * 1.48;
        ensure_space(line_h);

        int span_page = cur_page;
        double span_y0 = cur_y;
        double span_y1 = cur_y;

        auto flush_span = [&]() {
            if (span_y1 > span_y0) {
                doc.index.nodes[node_id].push_back(NodeSpan{
                    span_page, opts.margin_mm + indent_mm, span_y0, max_w, span_y1 - span_y0
                });
            }
        };

        for (size_t li = 0; li < wrapped.size(); ++li) {
            if (cur_y + line_h > opts.page_height_mm - opts.margin_mm) {
                flush_span();
                new_page();
                span_page = cur_page;
                span_y0 = cur_y;
                span_y1 = cur_y;
            }
            auto& page = doc.pages.back();
            if (draw_quote_bar) {
                page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.72, 0.76, 0.86, 1.0}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "",
                                         {opts.margin_mm + 2.0, cur_y, 1.0, line_h}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
            }

            // Merge adjacent tokens on this line with identical style for clean minimal .fpg output
            double pen_x = opts.margin_mm + indent_mm;
            const auto& row = wrapped[li];
            size_t ti = 0;
            while (ti < row.size()) {
                std::string fid = row[ti].font_id;
                bool is_code = row[ti].is_code;
                bool is_link = row[ti].is_link;
                bool lead_sp = (ti > 0 && row[ti].leading_space);
                if (lead_sp && is_code) {
                    // Emit space before code pill so semantic-visual text parity is exact
                    page.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {font_mm}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", " ", {pen_x, cur_y + font_mm}, {}});
                    pen_x += sp_w;
                }

                std::string chunk = (lead_sp && !is_code) ? (" " + row[ti].text) : row[ti].text;
                size_t tj = ti + 1;
                while (tj < row.size() && row[tj].font_id == fid &&
                       row[tj].is_code == is_code && row[tj].is_link == is_link) {
                    if (row[tj].leading_space) chunk.push_back(' ');
                    chunk += row[tj].text;
                    ++tj;
                }
                double sz = is_code ? font_mm * 0.90 : font_mm;
                double chunk_w = metrics.measure_mm(fid, sz, chunk);

                if (is_code) {
                    page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.93, 0.94, 0.96, 1.0}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "",
                                             {pen_x - 0.6, cur_y + 0.4, chunk_w + 1.2, font_mm + 1.1}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                }

                page.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {sz}, {}});
                if (is_link) {
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.31, 0.72, 1.0}, {}});
                } else if (is_code) {
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.18, 0.22, 0.30, 1.0}, {}});
                } else {
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
                }
                std::string emit_chunk = chunk;
                if (tj == row.size() && li + 1 < wrapped.size() && !emit_chunk.empty() && emit_chunk.back() != ' ') {
                    emit_chunk.push_back(' ');
                }
                page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", emit_chunk, {pen_x, cur_y + font_mm}, {}});
                pen_x += chunk_w;
                ti = tj;
            }
            cur_y += line_h;
            span_y1 = cur_y;
        }
        flush_span();
        cur_y += space_after_mm;
    }

    void draw_code_block(const std::string& node_id, const std::string& code) {
        auto raw_lines = split_lines(code);
        double base_font_mm = 3.1;
        double max_code_w = content_w - 5.0;  // 2.5 mm left + 2.5 mm right padding

        // Wrap long code lines at whitespace boundaries so they stay inside the code box
        // while preserving exact normalized semantic-visual text parity.
        struct VisualCodeLine {
            std::string text;
            double font_mm;
        };
        std::vector<VisualCodeLine> vis_lines;
        for (const auto& ln : raw_lines) {
            if (ln.empty() || metrics.measure_mm("f_mono", base_font_mm, ln) <= max_code_w) {
                vis_lines.push_back({ln, base_font_mm});
                continue;
            }
            size_t pos = 0;
            while (pos < ln.size()) {
                std::string_view rem(ln.data() + pos, ln.size() - pos);
                if (metrics.measure_mm("f_mono", base_font_mm, rem) <= max_code_w) {
                    vis_lines.push_back({std::string(rem), base_font_mm});
                    break;
                }
                // Find the rightmost space in `rem` where the prefix fits within max_code_w
                size_t best_sp = std::string::npos;
                for (size_t k = 0; k < rem.size(); ++k) {
                    if (rem[k] == ' ' && k > 0) {
                        if (metrics.measure_mm("f_mono", base_font_mm, rem.substr(0, k)) <= max_code_w) {
                            best_sp = k;
                        } else {
                            break;
                        }
                    }
                }
                if (best_sp != std::string::npos) {
                    vis_lines.push_back({std::string(rem.substr(0, best_sp)), base_font_mm});
                    pos += best_sp;
                    while (pos < ln.size() && ln[pos] == ' ') ++pos;
                } else {
                    // Single unspaced token wider than max_code_w: take up to next space and scale font down
                    size_t next_sp = rem.find(' ');
                    std::string_view chunk = (next_sp == std::string::npos) ? rem : rem.substr(0, next_sp);
                    double w = metrics.measure_mm("f_mono", base_font_mm, chunk);
                    double scaled = (w > max_code_w && w > 0.0)
                                        ? std::max(kMinVisibleFontMm + 0.3, base_font_mm * (max_code_w / w))
                                        : base_font_mm;
                    vis_lines.push_back({std::string(chunk), scaled});
                    if (next_sp == std::string::npos) break;
                    pos += next_sp;
                    while (pos < ln.size() && ln[pos] == ' ') ++pos;
                }
            }
        }

        double line_h = base_font_mm * 1.42;
        ensure_space(line_h + 2.0);
        int span_page = cur_page;
        double span_y0 = cur_y;
        double span_y1 = cur_y;

        auto flush_span = [&]() {
            if (span_y1 > span_y0) {
                doc.index.nodes[node_id].push_back(NodeSpan{
                    span_page, opts.margin_mm, span_y0, content_w, span_y1 - span_y0
                });
            }
        };

        for (const auto& vln : vis_lines) {
            if (cur_y + line_h > opts.page_height_mm - opts.margin_mm) {
                flush_span();
                new_page();
                span_page = cur_page;
                span_y0 = cur_y;
                span_y1 = cur_y;
            }
            auto& page = doc.pages.back();
            page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.95, 0.96, 0.97, 1.0}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {opts.margin_mm, cur_y, content_w, line_h}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});

            if (!vln.text.empty()) {
                std::string emit_txt = vln.text;
                if (&vln != &vis_lines.back() && emit_txt.back() != ' ') {
                    emit_txt.push_back(' ');
                }
                page.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_mono", "", {vln.font_mm}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.14, 0.16, 0.22, 1.0}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", emit_txt, {opts.margin_mm + 2.5, cur_y + vln.font_mm}, {}});
            }
            cur_y += line_h;
            span_y1 = cur_y;
        }
        flush_span();
        cur_y += 3.0;
    }
};

}  // namespace

Document compile_markdown(std::string_view markdown, const MarkdownOptions& opts) {
    Document doc;
    auto lines = split_lines(markdown);

    std::string title = opts.title;
    if (title.empty()) {
        for (const auto& ln : lines) {
            if (ln.starts_with("# ")) {
                title = strip_inline_text(parse_inline(trim(ln.substr(2)), "f_bold"));
                break;
            }
        }
        if (title.empty()) title = "Untitled Folio Document";
    }

    doc.manifest.id = "urn:folio:sha256:" + Sha256::hex(markdown).substr(0, 16);
    doc.manifest.title = title;
    doc.manifest.authors = {opts.author};
    doc.manifest.lang = opts.lang;
    doc.manifest.created = opts.created;
    doc.manifest.origin = "native";
    doc.manifest.generator = "libfolio-markdown 1.0";
    doc.manifest.color_space = "srgb";

    auto load_font = [](const char* path) -> std::vector<uint8_t> {
        FILE* f = std::fopen(path, "rb");
        if (!f) return {'O', 'T', 'T', 'O', 0, 1, 0, 0};
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
        if (!buf.empty() && std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
        std::fclose(f);
        return buf.empty() ? std::vector<uint8_t>{'O', 'T', 'T', 'O', 0, 1, 0, 0} : buf;
    };
    std::string body_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/lato/Lato-Regular.ttf"));
    std::string bold_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/lato/Lato-Bold.ttf"));
    std::string ital_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/lato/Lato-Italic.ttf"));
    std::string mono_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{body_asset, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{bold_asset, "Lato", "normal", 700};
    doc.manifest.fonts["f_italic"] = FontDescriptor{ital_asset, "Lato", "italic", 400};
    doc.manifest.fonts["f_mono"] = FontDescriptor{mono_asset, "DejaVu Sans Mono", "normal", 400};

    doc.semantic.id = "root";
    doc.semantic.type = "doc";

    LayoutEngine layout(doc, opts);
    int next_id = 1;
    auto gen_id = [&]() { return "n" + std::to_string(next_id++); };

    size_t i = 0;
    while (i < lines.size()) {
        std::string t = trim(lines[i]);
        if (t.empty()) {
            ++i;
            continue;
        }

        // Horizontal rule (--- / *** / ___)
        if (is_horizontal_rule(t)) {
            layout.draw_rule();
            ++i;
            continue;
        }

        // Fenced code block
        if (t.starts_with("```")) {
            ++i;
            std::string code;
            while (i < lines.size() && !trim(lines[i]).starts_with("```")) {
                if (!code.empty()) code.push_back('\n');
                code += lines[i];
                ++i;
            }
            if (i < lines.size()) ++i;
            std::string nid = gen_id();
            SemanticNode node;
            node.id = nid;
            node.type = "code";
            node.text = code;
            doc.semantic.children.push_back(std::move(node));
            layout.draw_code_block(nid, code);
            continue;
        }

        // Headings (# .. ######)
        if (t[0] == '#') {
            size_t lvl = 0;
            while (lvl < t.size() && lvl < 6 && t[lvl] == '#') ++lvl;
            if (lvl < t.size() && t[lvl] == ' ') {
                auto runs = parse_inline(trim(t.substr(lvl + 1)), "f_bold");
                std::string plain = strip_inline_text(runs);
                std::string nid = gen_id();
                SemanticNode node;
                node.id = nid;
                node.type = "h" + std::to_string(lvl);
                node.text = plain;
                doc.semantic.children.push_back(std::move(node));
                double sizes[6] = {6.8, 5.4, 4.6, 4.1, 3.8, 3.6};
                layout.draw_inline_runs(nid, runs, sizes[lvl - 1], 0.0, 0.06, 0.06, 0.08, 3.0);
                ++i;
                continue;
            }
        }

        // Blockquote
        if (t.starts_with("> ")) {
            std::string qraw = trim(t.substr(2));
            ++i;
            while (i < lines.size() && trim(lines[i]).starts_with("> ")) {
                qraw += " " + trim(trim(lines[i]).substr(2));
                ++i;
            }
            auto runs = parse_inline(qraw, "f_italic");
            std::string nid = gen_id();
            SemanticNode node;
            node.id = nid;
            node.type = "blockquote";
            node.text = strip_inline_text(runs);
            doc.semantic.children.push_back(std::move(node));
            layout.draw_inline_runs(nid, runs, 3.7, 6.0, 0.24, 0.26, 0.32, 3.0, true);
            continue;
        }

        // Unordered list
        if (t.starts_with("- ") || t.starts_with("* ")) {
            SemanticNode list_node;
            list_node.id = gen_id();
            list_node.type = "list";
            list_node.ordered = false;
            while (i < lines.size()) {
                std::string lt = trim(lines[i]);
                if (!lt.starts_with("- ") && !lt.starts_with("* ")) break;
                auto runs = parse_inline(trim(lt.substr(2)), "f_body");
                std::string nid = gen_id();
                SemanticNode item;
                item.id = nid;
                item.type = "item";
                item.text = strip_inline_text(runs);
                list_node.children.push_back(std::move(item));

                layout.ensure_space(5.5);
                auto& page = doc.pages.back();
                page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.15, 0.15, 0.15, 1.0}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {3.8}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "•",
                                         {opts.margin_mm + 2.0, layout.cur_y + 3.8}, {}});
                layout.draw_inline_runs(nid, runs, 3.8, 6.0, 0.12, 0.12, 0.12, 1.4);
                ++i;
            }
            doc.semantic.children.push_back(std::move(list_node));
            layout.cur_y += 2.0;
            continue;
        }

        // Ordered list (1. 2. 3.)
        {
            std::string marker, item_raw;
            if (parse_ordered_item(t, marker, item_raw)) {
                SemanticNode list_node;
                list_node.id = gen_id();
                list_node.type = "list";
                list_node.ordered = true;
                while (i < lines.size()) {
                    std::string lt = trim(lines[i]);
                    if (!parse_ordered_item(lt, marker, item_raw)) break;
                    auto runs = parse_inline(item_raw, "f_body");
                    std::string nid = gen_id();
                    SemanticNode item;
                    item.id = nid;
                    item.type = "item";
                    item.text = strip_inline_text(runs);
                    list_node.children.push_back(std::move(item));

                    layout.ensure_space(5.5);
                    auto& page = doc.pages.back();
                    page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.20, 0.20, 0.24, 1.0}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_bold", "", {3.7}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", marker,
                                             {opts.margin_mm + 1.0, layout.cur_y + 3.8}, {}});
                    layout.draw_inline_runs(nid, runs, 3.8, 7.5, 0.12, 0.12, 0.12, 1.6);
                    ++i;
                }
                doc.semantic.children.push_back(std::move(list_node));
                layout.cur_y += 2.0;
                continue;
            }
        }

        // Markdown table
        if (t.front() == '|' && t.back() == '|') {
            SemanticNode tbl;
            tbl.id = gen_id();
            tbl.type = "table";

            // Collect all rows first so we can size columns proportionally and wrap cell text
            struct RawRow {
                bool is_header = false;
                std::vector<std::string> cells;
            };
            std::vector<RawRow> raw_rows;
            size_t max_cols = 0;
            bool first_row = true;
            while (i < lines.size()) {
                std::string rt = trim(lines[i]);
                if (rt.empty() || rt.front() != '|' || rt.back() != '|') break;
                bool is_sep = true;
                for (char c : rt) {
                    if (c != '|' && c != '-' && c != ':' && c != ' ') {
                        is_sep = false;
                        break;
                    }
                }
                if (is_sep) {
                    ++i;
                    continue;
                }
                RawRow rr;
                rr.is_header = first_row;
                size_t p = 1;
                while (p < rt.size()) {
                    size_t bar = rt.find('|', p);
                    if (bar == std::string::npos) break;
                    rr.cells.push_back(trim(rt.substr(p, bar - p)));
                    p = bar + 1;
                }
                if (rr.cells.size() > max_cols) max_cols = rr.cells.size();
                raw_rows.push_back(std::move(rr));
                first_row = false;
                ++i;
            }

            if (max_cols > 0) {
                double cell_font_mm = 3.2;
                double cell_line_h = cell_font_mm * 1.42;
                double cell_pad_x = 1.6;
                double cell_pad_y = 1.4;

                // Measure natural max width per column
                std::vector<double> col_nat(max_cols, 12.0);
                for (const auto& rr : raw_rows) {
                    const char* fid = rr.is_header ? "f_bold" : "f_body";
                    for (size_t c = 0; c < rr.cells.size(); ++c) {
                        std::string plain = strip_inline_text(parse_inline(rr.cells[c], fid));
                        double w = layout.metrics.measure_mm(fid, cell_font_mm, plain) + 2.0 * cell_pad_x + 2.0;
                        if (w > col_nat[c]) col_nat[c] = w;
                    }
                }

                // Allocate column widths proportionally to natural width (with min/max clamps)
                std::vector<double> col_w(max_cols, layout.content_w / double(max_cols));
                double sum_nat = 0.0;
                for (double w : col_nat) sum_nat += w;
                if (sum_nat <= layout.content_w) {
                    // All columns fit naturally: distribute leftover space proportionally
                    double extra = layout.content_w - sum_nat;
                    for (size_t c = 0; c < max_cols; ++c) {
                        col_w[c] = col_nat[c] + extra * (col_nat[c] / sum_nat);
                    }
                } else {
                    // Keep narrow columns at natural width and share remaining space among wide columns
                    double min_col = std::min(16.0, layout.content_w / double(max_cols));
                    std::vector<bool> fixed(max_cols, false);
                    double remaining_w = layout.content_w;
                    int unfixed = int(max_cols);
                    bool changed = true;
                    while (changed && unfixed > 0) {
                        changed = false;
                        double share = remaining_w / double(unfixed);
                        for (size_t c = 0; c < max_cols; ++c) {
                            if (!fixed[c] && col_nat[c] <= share) {
                                col_w[c] = std::max(min_col, col_nat[c]);
                                remaining_w -= col_w[c];
                                fixed[c] = true;
                                --unfixed;
                                changed = true;
                            }
                        }
                    }
                    if (unfixed > 0) {
                        double wide_sum = 0.0;
                        for (size_t c = 0; c < max_cols; ++c) {
                            if (!fixed[c]) wide_sum += col_nat[c];
                        }
                        for (size_t c = 0; c < max_cols; ++c) {
                            if (!fixed[c]) {
                                col_w[c] = std::max(min_col, remaining_w * (col_nat[c] / wide_sum));
                            }
                        }
                    }
                    // Normalize exact sum to content_w
                    double tot = 0.0;
                    for (double w : col_w) tot += w;
                    if (tot > 0.0) {
                        for (double& w : col_w) w *= (layout.content_w / tot);
                    }
                }

                // Helper to wrap cell text at whitespace boundaries (preserving semantic-visual parity)
                auto wrap_cell = [&](const std::string& text, const char* fid, double max_w) {
                    std::vector<std::string> out;
                    if (text.empty()) return out;
                    std::vector<std::string> words;
                    size_t pos = 0;
                    while (pos < text.size()) {
                        while (pos < text.size() && text[pos] == ' ') ++pos;
                        if (pos >= text.size()) break;
                        size_t st = pos;
                        while (pos < text.size() && text[pos] != ' ') ++pos;
                        words.push_back(text.substr(st, pos - st));
                    }
                    std::string cur;
                    for (const auto& w : words) {
                        std::string cand = cur.empty() ? w : (cur + " " + w);
                        if (!cur.empty() && layout.metrics.measure_mm(fid, cell_font_mm, cand) > max_w) {
                            out.push_back(std::move(cur));
                            cur = w;
                        } else {
                            cur = std::move(cand);
                        }
                    }
                    if (!cur.empty()) out.push_back(std::move(cur));
                    return out;
                };

                for (const auto& rr : raw_rows) {
                    SemanticNode tr;
                    tr.id = gen_id();
                    tr.type = "tr";
                    const char* fid = rr.is_header ? "f_bold" : "f_body";

                    std::vector<std::string> plains(rr.cells.size());
                    std::vector<std::vector<std::string>> wrapped_cells(rr.cells.size());
                    size_t max_lines = 1;
                    for (size_t c = 0; c < rr.cells.size(); ++c) {
                        plains[c] = strip_inline_text(parse_inline(rr.cells[c], fid));
                        wrapped_cells[c] = wrap_cell(plains[c], fid, std::max(8.0, col_w[c] - 2.0 * cell_pad_x));
                        if (wrapped_cells[c].size() > max_lines) max_lines = wrapped_cells[c].size();
                    }

                    double row_h = double(max_lines) * cell_line_h + 2.0 * cell_pad_y;
                    layout.ensure_space(row_h);
                    double row_y = layout.cur_y;

                    if (rr.is_header) {
                        auto& page = doc.pages.back();
                        page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.93, 0.94, 0.96, 1.0}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {opts.margin_mm, row_y, layout.content_w, row_h}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                    }

                    double cx = opts.margin_mm;
                    for (size_t c = 0; c < rr.cells.size(); ++c) {
                        std::string cid = gen_id();
                        SemanticNode cell;
                        cell.id = cid;
                        cell.type = rr.is_header ? "th" : "td";
                        cell.text = plains[c];
                        tr.children.push_back(std::move(cell));

                        auto& page = doc.pages.back();
                        double ty = row_y + cell_pad_y + cell_font_mm;
                        for (size_t lidx = 0; lidx < wrapped_cells[c].size(); ++lidx) {
                            const auto& ln = wrapped_cells[c][lidx];
                            double w = layout.metrics.measure_mm(fid, cell_font_mm, ln);
                            double max_cw = std::max(8.0, col_w[c] - 2.0 * cell_pad_x);
                            double fsz = (w > max_cw && w > 0.0)
                                             ? std::max(kMinVisibleFontMm + 0.3, cell_font_mm * (max_cw / w))
                                             : cell_font_mm;
                            std::string emit_ln = ln;
                            if (lidx + 1 < wrapped_cells[c].size() && !emit_ln.empty() && emit_ln.back() != ' ') {
                                emit_ln.push_back(' ');
                            }
                            page.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                            page.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {fsz}, {}});
                            page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.10, 0.12, 1.0}, {}});
                            page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", emit_ln, {cx + cell_pad_x, ty}, {}});
                            ty += cell_line_h;
                        }
                        doc.index.nodes[cid].push_back(NodeSpan{layout.cur_page, cx, row_y, col_w[c], row_h});
                        cx += col_w[c];
                    }

                    // Subtle row divider
                    {
                        auto& page = doc.pages.back();
                        page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {0.86, 0.87, 0.90, 1.0}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {0.2}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {opts.margin_mm, row_y + row_h}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {opts.margin_mm + layout.content_w, row_y + row_h}, {}});
                        page.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
                    }

                    layout.cur_y += row_h;
                    tbl.children.push_back(std::move(tr));
                }
            }
            doc.semantic.children.push_back(std::move(tbl));
            layout.cur_y += 2.5;
            continue;
        }

        // Paragraph (respecting Markdown trailing-two-spaces hard line breaks)
        std::string para_raw = t;
        bool hard_break = lines[i].size() >= 2 && lines[i].ends_with("  ");
        ++i;
        while (!hard_break && i < lines.size()) {
            std::string nt = trim(lines[i]);
            std::string tmp_m, tmp_t;
            if (nt.empty() || nt[0] == '#' || nt.starts_with("- ") || nt.starts_with("* ") ||
                nt.starts_with("> ") || nt.starts_with("```") || is_horizontal_rule(nt) ||
                parse_ordered_item(nt, tmp_m, tmp_t) || (nt.front() == '|' && nt.back() == '|')) {
                break;
            }
            para_raw += " " + nt;
            hard_break = lines[i].size() >= 2 && lines[i].ends_with("  ");
            ++i;
        }
        auto runs = parse_inline(para_raw, "f_body");
        std::string nid = gen_id();
        SemanticNode pnode;
        pnode.id = nid;
        pnode.type = "p";
        pnode.text = strip_inline_text(runs);
        doc.semantic.children.push_back(std::move(pnode));
        layout.draw_inline_runs(nid, runs, 3.8, 0.0, 0.12, 0.12, 0.12, hard_break ? 0.8 : 2.8);
    }

    return doc;
}

}  // namespace folio
