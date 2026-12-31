// SPDX-License-Identifier: Apache-2.0
#include "folio/odt.hpp"
#include "folio/zip.hpp"

#include "stb_image.h"
#include "stb_truetype.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

namespace {

// ============================================================================
// 1. Zero-Dependency Minimal XML DOM Parser (for ODF content.xml / styles.xml / meta.xml)
// ============================================================================
struct XmlNode {
    bool is_text = false;
    std::string tag;  // local name without namespace prefix (e.g. "p", "h", "table")
    std::string text;
    std::map<std::string, std::string> attrs;  // local attr name -> decoded value
    std::vector<XmlNode> children;

    std::string attr(const std::string& k, const std::string& def = "") const {
        auto it = attrs.find(k);
        return (it != attrs.end()) ? it->second : def;
    }

    bool has_attr(const std::string& k) const {
        return attrs.find(k) != attrs.end();
    }

    const XmlNode* find_first(std::string_view local_tag) const {
        for (const auto& ch : children) {
            if (!ch.is_text && ch.tag == local_tag) return &ch;
        }
        for (const auto& ch : children) {
            if (!ch.is_text) {
                if (const auto* r = ch.find_first(local_tag)) return r;
            }
        }
        return nullptr;
    }

    const XmlNode* find_direct(std::string_view local_tag) const {
        for (const auto& ch : children) {
            if (!ch.is_text && ch.tag == local_tag) return &ch;
        }
        return nullptr;
    }
};

std::string local_name(std::string_view qname) {
    size_t colon = qname.rfind(':');
    return std::string(colon == std::string_view::npos ? qname : qname.substr(colon + 1));
}

void append_utf8_cp(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

std::string decode_xml_entities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '&') {
            size_t semi = s.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                std::string_view ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") out.push_back('&');
                else if (ent == "lt") out.push_back('<');
                else if (ent == "gt") out.push_back('>');
                else if (ent == "quot") out.push_back('"');
                else if (ent == "apos") out.push_back('\'');
                else if (ent.size() >= 2 && ent[0] == '#') {
                    uint32_t cp = 0;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        cp = static_cast<uint32_t>(std::strtoul(std::string(ent.substr(2)).c_str(), nullptr, 16));
                    } else {
                        cp = static_cast<uint32_t>(std::strtoul(std::string(ent.substr(1)).c_str(), nullptr, 10));
                    }
                    if (cp > 0) append_utf8_cp(out, cp);
                } else {
                    out.append(s.substr(i, semi - i + 1));
                }
                i = semi + 1;
                continue;
            }
        }
        out.push_back(s[i++]);
    }
    return out;
}

class XmlParser {
public:
    explicit XmlParser(std::string_view src) : s_(src) {}

    Result<XmlNode> parse() {
        XmlNode root;
        root.tag = "__root__";
        parse_children(root, 0);
        if (!err_.empty()) return Result<XmlNode>::failure("ODT_XML", err_);
        return Result<XmlNode>::success(std::move(root));
    }

private:
    std::string_view s_;
    size_t pos_ = 0;
    std::string err_;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    std::string_view read_name() {
        size_t st = pos_;
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c <= ' ' || c == '>' || c == '/' || c == '=' || c == '?' || c == '!') break;
            ++pos_;
        }
        return s_.substr(st, pos_ - st);
    }

    void parse_children(XmlNode& parent, int depth) {
        if (depth > 128) {
            err_ = "XML nesting depth exceeded";
            return;
        }
        while (pos_ < s_.size() && err_.empty()) {
            size_t lt = s_.find('<', pos_);
            if (lt == std::string_view::npos) {
                if (pos_ < s_.size()) {
                    XmlNode tn;
                    tn.is_text = true;
                    tn.text = decode_xml_entities(s_.substr(pos_));
                    parent.children.push_back(std::move(tn));
                }
                pos_ = s_.size();
                return;
            }
            if (lt > pos_) {
                XmlNode tn;
                tn.is_text = true;
                tn.text = decode_xml_entities(s_.substr(pos_, lt - pos_));
                parent.children.push_back(std::move(tn));
            }
            pos_ = lt;

            if (s_.substr(pos_, 4) == "<!--") {
                size_t end = s_.find("-->", pos_ + 4);
                pos_ = (end == std::string_view::npos) ? s_.size() : (end + 3);
                continue;
            }
            if (s_.substr(pos_, 9) == "<![CDATA[") {
                size_t end = s_.find("]]>", pos_ + 9);
                if (end == std::string_view::npos) { pos_ = s_.size(); return; }
                XmlNode tn;
                tn.is_text = true;
                tn.text = std::string(s_.substr(pos_ + 9, end - (pos_ + 9)));
                parent.children.push_back(std::move(tn));
                pos_ = end + 3;
                continue;
            }
            if (pos_ + 1 < s_.size() && (s_[pos_ + 1] == '?' || s_[pos_ + 1] == '!')) {
                size_t gt = s_.find('>', pos_ + 2);
                pos_ = (gt == std::string_view::npos) ? s_.size() : (gt + 1);
                continue;
            }
            if (pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
                size_t gt = s_.find('>', pos_ + 2);
                pos_ = (gt == std::string_view::npos) ? s_.size() : (gt + 1);
                return;
            }

            ++pos_;
            std::string_view qname = read_name();
            if (qname.empty()) {
                err_ = "Empty XML tag name";
                return;
            }
            XmlNode elem;
            elem.tag = local_name(qname);

            bool self_close = false;
            while (pos_ < s_.size()) {
                skip_ws();
                if (pos_ >= s_.size()) break;
                if (s_[pos_] == '>') {
                    ++pos_;
                    break;
                }
                if (s_[pos_] == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '>') {
                    self_close = true;
                    pos_ += 2;
                    break;
                }
                std::string_view aname = read_name();
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] == '=') {
                    ++pos_;
                    skip_ws();
                    if (pos_ < s_.size() && (s_[pos_] == '"' || s_[pos_] == '\'')) {
                        char q = s_[pos_++];
                        size_t vst = pos_;
                        size_t vend = s_.find(q, pos_);
                        if (vend == std::string_view::npos) {
                            err_ = "Unterminated XML attribute";
                            return;
                        }
                        elem.attrs[local_name(aname)] = decode_xml_entities(s_.substr(vst, vend - vst));
                        pos_ = vend + 1;
                    }
                } else if (aname.empty()) {
                    ++pos_;
                }
            }
            if (!self_close) {
                parse_children(elem, depth + 1);
            }
            parent.children.push_back(std::move(elem));
        }
    }
};

// ============================================================================
// 2. ODF Units, Colors, Borders & Style Inheritance
// ============================================================================
std::optional<double> parse_length_mm(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return std::nullopt;
    std::string unit(end);
    while (!unit.empty() && unit.front() == ' ') unit.erase(unit.begin());
    while (!unit.empty() && unit.back() == ' ') unit.pop_back();
    if (unit == "mm") return v;
    if (unit == "cm") return v * 10.0;
    if (unit == "in") return v * 25.4;
    if (unit == "pt") return v * (25.4 / 72.0);
    if (unit == "pc") return v * (25.4 / 6.0);
    if (unit == "px") return v * (25.4 / 96.0);
    return std::nullopt;
}

std::optional<std::array<double, 3>> parse_hex_color(const std::string& s) {
    if (s.size() != 7 || s[0] != '#') return std::nullopt;
    auto hex2 = [&](size_t off) -> int {
        char buf[3] = {s[off], s[off + 1], 0};
        char* end = nullptr;
        long v = std::strtol(buf, &end, 16);
        return (end == buf + 2) ? int(v) : -1;
    };
    int r = hex2(1), g = hex2(3), b = hex2(5);
    if (r < 0 || g < 0 || b < 0) return std::nullopt;
    return std::array<double, 3>{r / 255.0, g / 255.0, b / 255.0};
}

struct BorderEdge {
    bool visible = false;
    double width_mm = 0.25;
    std::array<double, 3> color{0.15, 0.15, 0.18};
};

std::optional<BorderEdge> parse_border(const std::string& s) {
    if (s.empty()) return std::nullopt;
    if (s == "none") return BorderEdge{false, 0.0, {0, 0, 0}};
    BorderEdge b;
    b.visible = true;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) {
        if (tok == "none") {
            b.visible = false;
            return b;
        }
        if (auto w = parse_length_mm(tok)) {
            b.width_mm = std::clamp(*w, 0.12, 2.0);
        } else if (auto c = parse_hex_color(tok)) {
            b.color = *c;
        }
    }
    return b;
}

struct OdfStyle {
    std::string parent;
    std::optional<std::string> master_page_name;
    std::optional<bool> bold;
    std::optional<bool> italic;
    std::optional<double> font_size_mm;
    std::optional<std::array<double, 3>> color;
    std::optional<std::array<double, 3>> bg_color;
    std::optional<std::string> align;  // left | center | right | justify
    std::optional<double> margin_top_mm;
    std::optional<double> margin_bottom_mm;
    std::optional<double> margin_left_mm;
    std::optional<double> col_width_mm;
    std::optional<double> table_width_mm;
    std::optional<double> min_row_height_mm;
    std::optional<double> padding_mm;
    std::optional<BorderEdge> border_top;
    std::optional<BorderEdge> border_bottom;
    std::optional<BorderEdge> border_left;
    std::optional<BorderEdge> border_right;
    std::optional<std::string> wrap;
    std::optional<std::string> horiz_pos;
    std::optional<int> column_count;
    std::optional<double> column_gap_mm;
    bool break_before_page = false;
    bool mono = false;
};

struct ResolvedStyle {
    std::string master_page_name;
    bool bold = false;
    bool italic = false;
    bool mono = false;
    double font_size_mm = 3.88;  // ~11pt default
    std::array<double, 3> color{0.08, 0.09, 0.11};
    std::optional<std::array<double, 3>> bg_color;
    std::string align = "left";
    double margin_top_mm = 0.0;
    double margin_bottom_mm = 2.0;
    double margin_left_mm = 0.0;
    double col_width_mm = 0.0;
    double table_width_mm = 0.0;
    double min_row_height_mm = 0.0;
    double padding_mm = 1.2;
    BorderEdge border_top;
    BorderEdge border_bottom;
    BorderEdge border_left;
    BorderEdge border_right;
    std::string wrap = "none";
    std::string horiz_pos;
    int column_count = 1;
    double column_gap_mm = 8.0;
    bool break_before_page = false;
};

struct PageGeom {
    double w_mm = 210.0;
    double h_mm = 297.0;
    double margin_l_mm = 20.0;
    double margin_r_mm = 20.0;
    double margin_t_mm = 20.0;
    double margin_b_mm = 20.0;
};

class StyleSheet {
public:
    std::map<std::string, OdfStyle> styles;
    std::map<std::string, PageGeom> page_layouts;
    ResolvedStyle default_para;
    double page_w_mm = 210.0;
    double page_h_mm = 297.0;
    double margin_l_mm = 20.0;
    double margin_r_mm = 20.0;
    double margin_t_mm = 20.0;
    double margin_b_mm = 20.0;

    void parse_style_children(const XmlNode& ch, OdfStyle& st) {
        for (const auto& p : ch.children) {
            if (p.is_text) continue;
            if (p.tag == "text-properties") {
                std::string fw = p.attr("font-weight");
                if (fw == "bold" || fw == "700" || fw == "600" || fw == "800" || fw == "900") st.bold = true;
                else if (fw == "normal" || fw == "400" || fw == "300") st.bold = false;
                std::string fs = p.attr("font-style");
                if (fs == "italic" || fs == "oblique") st.italic = true;
                else if (fs == "normal") st.italic = false;
                if (auto sz = parse_length_mm(p.attr("font-size")); sz && *sz >= 1.5 && *sz <= 36.0) {
                    st.font_size_mm = *sz;
                }
                if (auto c = parse_hex_color(p.attr("color"))) st.color = *c;
                std::string fn = p.attr("font-name");
                if (fn.find("Mono") != std::string::npos || fn.find("Courier") != std::string::npos) {
                    st.mono = true;
                }
            } else if (p.tag == "paragraph-properties") {
                if (auto bg = parse_hex_color(p.attr("background-color"))) st.bg_color = *bg;
                std::string al = p.attr("text-align");
                if (al == "center" || al == "end" || al == "right" || al == "left" || al == "start") {
                    st.align = (al == "end") ? "right" : ((al == "start") ? "left" : al);
                }
                if (auto mt = parse_length_mm(p.attr("margin-top")); mt && *mt >= 0.0 && *mt < 60.0) st.margin_top_mm = *mt;
                if (auto mb = parse_length_mm(p.attr("margin-bottom")); mb && *mb >= 0.0 && *mb < 60.0) st.margin_bottom_mm = *mb;
                if (auto ml = parse_length_mm(p.attr("margin-left")); ml && *ml >= 0.0 && *ml < 100.0) st.margin_left_mm = *ml;
                if (p.attr("break-before") == "page") st.break_before_page = true;
            } else if (p.tag == "table-properties") {
                if (p.attr("break-before") == "page") st.break_before_page = true;
                if (auto w = parse_length_mm(p.attr("width")); w && *w > 5.0) st.table_width_mm = *w;
            } else if (p.tag == "table-column-properties") {
                if (auto w = parse_length_mm(p.attr("column-width")); w && *w > 1.0) st.col_width_mm = *w;
            } else if (p.tag == "table-row-properties") {
                if (auto h = parse_length_mm(p.attr("min-row-height")); h && *h > 0.0) st.min_row_height_mm = *h;
                if (auto h = parse_length_mm(p.attr("row-height")); h && *h > 0.0) st.min_row_height_mm = *h;
            } else if (p.tag == "table-cell-properties") {
                if (auto bg = parse_hex_color(p.attr("background-color"))) st.bg_color = *bg;
                if (auto pad = parse_length_mm(p.attr("padding")); pad && *pad >= 0.0 && *pad < 20.0) st.padding_mm = *pad;
                if (auto b = parse_border(p.attr("border"))) {
                    st.border_top = st.border_bottom = st.border_left = st.border_right = *b;
                }
                if (auto b = parse_border(p.attr("border-top"))) st.border_top = *b;
                if (auto b = parse_border(p.attr("border-bottom"))) st.border_bottom = *b;
                if (auto b = parse_border(p.attr("border-left"))) st.border_left = *b;
                if (auto b = parse_border(p.attr("border-right"))) st.border_right = *b;
            } else if (p.tag == "graphic-properties") {
                if (auto bg = parse_hex_color(p.attr("background-color"))) st.bg_color = *bg;
                if (p.has_attr("wrap")) st.wrap = p.attr("wrap");
                if (p.has_attr("horizontal-pos")) st.horiz_pos = p.attr("horizontal-pos");
                if (auto b = parse_border(p.attr("border"))) {
                    st.border_top = st.border_bottom = st.border_left = st.border_right = *b;
                }
            } else if (p.tag == "section-properties") {
                if (const auto* cols = p.find_direct("columns")) {
                    int cc = std::atoi(cols->attr("column-count", "1").c_str());
                    if (cc >= 1 && cc <= 6) st.column_count = cc;
                    if (auto cg = parse_length_mm(cols->attr("column-gap")); cg && *cg >= 2.0 && *cg <= 40.0) {
                        st.column_gap_mm = *cg;
                    }
                }
            }
        }
    }

    void collect_from(const XmlNode& root) {
        for (const auto& ch : root.children) {
            if (ch.is_text) continue;
            if (ch.tag == "page-layout") {
                std::string pname = ch.attr("name");
                PageGeom g;
                if (const auto* plp = ch.find_direct("page-layout-properties")) {
                    if (auto v = parse_length_mm(plp->attr("page-width")); v && *v > 50.0 && *v <= 5000.0) g.w_mm = *v;
                    if (auto v = parse_length_mm(plp->attr("page-height")); v && *v > 50.0 && *v <= 5000.0) g.h_mm = *v;
                    if (auto v = parse_length_mm(plp->attr("margin-left")); v && *v >= 5.0 && *v < 80.0) g.margin_l_mm = *v;
                    if (auto v = parse_length_mm(plp->attr("margin-right")); v && *v >= 5.0 && *v < 80.0) g.margin_r_mm = *v;
                    if (auto v = parse_length_mm(plp->attr("margin-top")); v && *v >= 5.0 && *v < 80.0) g.margin_t_mm = *v;
                    if (auto v = parse_length_mm(plp->attr("margin-bottom")); v && *v >= 5.0 && *v < 80.0) g.margin_b_mm = *v;
                }
                if (!pname.empty()) {
                    if (page_layouts.empty()) {
                        page_w_mm = g.w_mm;
                        page_h_mm = g.h_mm;
                        margin_l_mm = g.margin_l_mm;
                        margin_r_mm = g.margin_r_mm;
                        margin_t_mm = g.margin_t_mm;
                        margin_b_mm = g.margin_b_mm;
                    }
                    page_layouts[pname] = g;
                }
                continue;
            } else if (ch.tag == "default-style" && ch.attr("family") == "paragraph") {
                OdfStyle ds;
                parse_style_children(ch, ds);
                if (ds.font_size_mm) default_para.font_size_mm = *ds.font_size_mm;
                if (ds.color) default_para.color = *ds.color;
                if (ds.bold) default_para.bold = *ds.bold;
                if (ds.italic) default_para.italic = *ds.italic;
            } else if (ch.tag == "style") {
                std::string name = ch.attr("name");
                if (!name.empty()) {
                    OdfStyle st;
                    st.parent = ch.attr("parent-style-name");
                    std::string mp = ch.attr("master-page-name");
                    if (!mp.empty()) st.master_page_name = mp;
                    parse_style_children(ch, st);
                    styles[name] = std::move(st);
                }
            }
            collect_from(ch);
        }
    }

    ResolvedStyle resolve(const std::string& name, const ResolvedStyle& base) const {
        if (name.empty()) return base;
        std::vector<const OdfStyle*> chain;
        std::string cur = name;
        for (int depth = 0; depth < 16 && !cur.empty(); ++depth) {
            auto it = styles.find(cur);
            if (it == styles.end()) break;
            chain.push_back(&it->second);
            cur = it->second.parent;
        }
        ResolvedStyle out = base;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            const OdfStyle* s = *it;
            if (s->master_page_name) out.master_page_name = *s->master_page_name;
            if (s->bold) out.bold = *s->bold;
            if (s->italic) out.italic = *s->italic;
            if (s->mono) out.mono = true;
            if (s->font_size_mm) out.font_size_mm = *s->font_size_mm;
            if (s->color) out.color = *s->color;
            if (s->bg_color) out.bg_color = *s->bg_color;
            if (s->align) out.align = *s->align;
            if (s->margin_top_mm) out.margin_top_mm = *s->margin_top_mm;
            if (s->margin_bottom_mm) out.margin_bottom_mm = *s->margin_bottom_mm;
            if (s->margin_left_mm) out.margin_left_mm = *s->margin_left_mm;
            if (s->col_width_mm) out.col_width_mm = *s->col_width_mm;
            if (s->table_width_mm) out.table_width_mm = *s->table_width_mm;
            if (s->min_row_height_mm) out.min_row_height_mm = *s->min_row_height_mm;
            if (s->padding_mm) out.padding_mm = *s->padding_mm;
            if (s->border_top) out.border_top = *s->border_top;
            if (s->border_bottom) out.border_bottom = *s->border_bottom;
            if (s->border_left) out.border_left = *s->border_left;
            if (s->border_right) out.border_right = *s->border_right;
            if (s->wrap) out.wrap = *s->wrap;
            if (s->horiz_pos) out.horiz_pos = *s->horiz_pos;
            if (s->column_count) out.column_count = *s->column_count;
            if (s->column_gap_mm) out.column_gap_mm = *s->column_gap_mm;
            if (s->break_before_page) out.break_before_page = true;
        }
        return out;
    }

    ResolvedStyle resolve(const std::string& name) const {
        return resolve(name, default_para);
    }
};

// ============================================================================
// 3. Font Metrics, Glyph Sanitization & Layout Engine
// ============================================================================
struct FontMetrics {
    std::map<std::string, stbtt_fontinfo> fonts;
    std::map<std::string, double> scales;

    void add(const std::string& id, const std::vector<uint8_t>& bytes) {
        if (bytes.size() < 16) return;
        stbtt_fontinfo fi{};
        if (!stbtt_InitFont(&fi, bytes.data(), 0)) return;
        fonts[id] = fi;
        scales[id] = double(stbtt_ScaleForMappingEmToPixels(&fi, 1.0f));
    }

    std::string sanitize_for_font(const std::string& fid, std::string_view utf8) const {
        auto it = fonts.find(fid);
        const stbtt_fontinfo* fi = (it != fonts.end()) ? &it->second : nullptr;
        std::string out;
        out.reserve(utf8.size());
        size_t i = 0;
        while (i < utf8.size()) {
            uint32_t cp = 0;
            size_t adv_b = 1;
            unsigned char c = static_cast<unsigned char>(utf8[i]);
            if (c < 0x80) { cp = c; adv_b = 1; }
            else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
                cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F); adv_b = 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
                cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
                     (static_cast<unsigned char>(utf8[i + 2]) & 0x3F); adv_b = 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
                cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
                     ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
                     (static_cast<unsigned char>(utf8[i + 3]) & 0x3F); adv_b = 4;
            } else { cp = ' '; adv_b = 1; }
            i += adv_b;

            if (cp == 0x00A0) {
                out.push_back(' ');
                continue;
            }
            if ((cp == 0x13C2 || cp == 0x13C3) && fi && stbtt_FindGlyphIndex(fi, int(cp)) == 0) {
                // Stylized Cherokee 'Ꮓ' used as Latin 'Z' when font lacks Cherokee block
                out.push_back('Z');
                continue;
            }
            append_utf8_cp(out, cp);
        }
        return out;
    }

    double measure_mm(const std::string& fid, double size_mm, std::string_view utf8) const {
        auto it = fonts.find(fid);
        if (it == fonts.end()) return double(utf8.size()) * size_mm * 0.52;
        const auto& fi = it->second;
        double sc = scales.at(fid) * size_mm;
        double w = 0.0;
        size_t i = 0;
        while (i < utf8.size()) {
            uint32_t cp = 0;
            unsigned char c = static_cast<unsigned char>(utf8[i]);
            if (c < 0x80) { cp = c; i += 1; }
            else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
                cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F); i += 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
                cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
                     (static_cast<unsigned char>(utf8[i + 2]) & 0x3F); i += 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
                cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
                     ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
                     (static_cast<unsigned char>(utf8[i + 3]) & 0x3F); i += 4;
            } else { cp = '?'; i += 1; }
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&fi, int(cp), &adv, &lsb);
            w += double(adv) * sc;
        }
        return w;
    }
};

struct InlineRun {
    std::string text;
    std::string font_id = "f_body";
    double size_mm = 3.88;
    std::array<double, 3> color{0.08, 0.09, 0.11};
    bool is_line_break = false;
    bool is_tab = false;
};

struct HeaderLogo {
    std::string asset_path;
    double w_mm = 28.0;
    double h_mm = 10.0;
};

struct HeaderSpec {
    bool present = false;
    std::optional<HeaderLogo> logo;
    std::string left_text;
    bool left_bold = true;
};

struct PageFooterSpec {
    bool present = false;
    std::string left_text;
    bool has_page_number = false;
};

struct MasterPageSpec {
    std::string name;
    std::string layout_name;
    std::string next_style_name;
    HeaderSpec header_first;
    HeaderSpec header;
    PageFooterSpec footer_first;
    PageFooterSpec footer;
};

struct PageFrameSpec {
    const XmlNode* node = nullptr;
    int anchor_page = 1;
    double x_mm = 20.0;
    double y_mm = 20.0;
    double w_mm = 160.0;
    double min_h_mm = 0.0;
    bool wrap_none = true;
};

struct ExclusionBand {
    double y0 = 0.0;
    double y1 = 0.0;
};

std::string trim_str(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

std::string norm_heading_key(const std::string& s) {
    std::string norm = trim_str(normalize_whitespace(s));
    std::string out;
    out.reserve(norm.size());
    for (unsigned char c : norm) {
        out.push_back(char(std::tolower(c)));
    }
    return out;
}

std::string extract_external_href(const XmlNode& n) {
    if (!n.is_text && n.tag == "a") {
        std::string h = trim_str(n.attr("href"));
        if (h.rfind("https://", 0) == 0 || h.rfind("http://", 0) == 0 || h.rfind("mailto:", 0) == 0) {
            return h;
        }
    }
    for (const auto& ch : n.children) {
        if (!ch.is_text) {
            std::string h = extract_external_href(ch);
            if (!h.empty()) return h;
        }
    }
    return "";
}

std::string collect_plain_text(const XmlNode& n) {
    if (n.is_text) return n.text;
    if (n.tag == "s") {
        int c = std::max(1, std::atoi(n.attr("c", "1").c_str()));
        return std::string(size_t(std::min(c, 16)), ' ');
    }
    if (n.tag == "tab") return " ";
    if (n.tag == "line-break") return " ";
    if (n.tag == "page-number") return "";
    std::string out;
    for (const auto& ch : n.children) {
        if (!ch.is_text && (ch.tag == "frame" || ch.tag == "annotation")) continue;
        out += collect_plain_text(ch);
    }
    return out;
}

std::string pick_font_id(const ResolvedStyle& rs) {
    if (rs.mono) return "f_mono";
    if (rs.bold && rs.italic) return "f_bold_italic";
    if (rs.bold) return "f_bold";
    if (rs.italic) return "f_italic";
    return "f_body";
}

void collect_runs_rec(const XmlNode& n, const StyleSheet& ss, const ResolvedStyle& cur,
                      const FontMetrics& metrics, std::vector<InlineRun>& out) {
    if (n.is_text) {
        if (!n.text.empty()) {
            std::string fid = pick_font_id(cur);
            out.push_back(InlineRun{metrics.sanitize_for_font(fid, n.text), fid, cur.font_size_mm, cur.color, false});
        }
        return;
    }
    if (n.tag == "frame" || n.tag == "annotation" || n.tag == "bookmark-start" || n.tag == "bookmark-end") {
        return;
    }
    if (n.tag == "s") {
        int c = std::max(1, std::atoi(n.attr("c", "1").c_str()));
        out.push_back(InlineRun{std::string(size_t(std::min(c, 8)), ' '), pick_font_id(cur), cur.font_size_mm, cur.color, false});
        return;
    }
    if (n.tag == "tab") {
        out.push_back(InlineRun{"", pick_font_id(cur), cur.font_size_mm, cur.color, false, true});
        return;
    }
    if (n.tag == "line-break") {
        out.push_back(InlineRun{"", pick_font_id(cur), cur.font_size_mm, cur.color, true, false});
        return;
    }
    ResolvedStyle next = cur;
    std::string sn = n.attr("style-name");
    if (!sn.empty()) next = ss.resolve(sn, cur);
    if (n.tag == "a") next.color = {0.06, 0.28, 0.68};
    for (const auto& ch : n.children) {
        collect_runs_rec(ch, ss, next, metrics, out);
    }
}

std::string runs_to_plain(const std::vector<InlineRun>& runs) {
    std::string out;
    for (const auto& r : runs) {
        if (r.is_line_break || r.is_tab) out.push_back(' ');
        else out += r.text;
    }
    return trim_str(normalize_whitespace(out));
}

std::string now_utc_iso_odt() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

std::vector<uint8_t> load_sys_font(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return {'O', 'T', 'T', 'O', 0, 1, 0, 0};
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
    if (!buf.empty() && std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
    std::fclose(f);
    return buf.empty() ? std::vector<uint8_t>{'O', 'T', 'T', 'O', 0, 1, 0, 0} : buf;
}

struct WrappedTok {
    std::string text;
    std::string fid;
    double sz;
    std::array<double, 3> col;
    double w;
    bool lead_sp;
    double extra_lead_mm = 0.0;
};

struct WrappedLine {
    std::vector<WrappedTok> toks;
    double max_sz = 3.6;
    double line_h = 5.0;
};

std::vector<WrappedLine> wrap_runs(const std::vector<InlineRun>& runs, const FontMetrics& metrics, double max_w) {
    std::vector<WrappedLine> lines;
    auto push_empty_line = [&](double sz) {
        WrappedLine wl;
        wl.max_sz = sz;
        wl.line_h = sz * 1.38;
        lines.push_back(std::move(wl));
    };

    // Split runs into segments separated by explicit <text:line-break/>
    std::vector<std::vector<InlineRun>> segs;
    segs.emplace_back();
    for (const auto& r : runs) {
        if (r.is_line_break) {
            segs.emplace_back();
        } else {
            segs.back().push_back(r);
        }
    }

    for (const auto& seg : segs) {
        std::vector<WrappedTok> toks;
        bool pending_sp = false;
        double pending_tab = 0.0;
        double seg_max_sz = 3.4;
        for (const auto& r : seg) {
            if (r.is_tab) {
                pending_tab += 8.0;
                pending_sp = false;
                continue;
            }
            double sz = std::clamp(r.size_mm, 2.0, 32.0);
            if (sz > seg_max_sz) seg_max_sz = sz;
            size_t i = 0;
            while (i < r.text.size()) {
                while (i < r.text.size() && (r.text[i] == ' ' || r.text[i] == '\t' || r.text[i] == '\n' || r.text[i] == '\r')) {
                    pending_sp = true;
                    ++i;
                }
                if (i >= r.text.size()) break;
                size_t st = i;
                while (i < r.text.size() && r.text[i] != ' ' && r.text[i] != '\t' && r.text[i] != '\n' && r.text[i] != '\r') ++i;
                std::string w = r.text.substr(st, i - st);
                double wm = metrics.measure_mm(r.font_id, sz, w);
                toks.push_back(WrappedTok{std::move(w), r.font_id, sz, r.color, wm, pending_sp, pending_tab});
                pending_sp = false;
                pending_tab = 0.0;
            }
        }
        if (toks.empty()) continue;

        double sp_w = metrics.measure_mm("f_body", seg_max_sz, " ");
        push_empty_line(seg_max_sz);
        double lw = 0.0;
        for (size_t i = 0; i < toks.size(); ) {
            size_t j = i + 1;
            double cw = toks[i].w;
            while (j < toks.size() && !toks[j].lead_sp && toks[j].extra_lead_mm <= 0.0) { cw += toks[j].w; ++j; }
            double lead = (!lines.back().toks.empty())
                              ? (toks[i].extra_lead_mm > 0.0 ? toks[i].extra_lead_mm : (toks[i].lead_sp ? sp_w : 0.0))
                              : 0.0;
            if (!lines.back().toks.empty() && lw + lead + cw > max_w) {
                push_empty_line(seg_max_sz);
                lw = 0.0;
                lead = 0.0;
            }
            for (size_t k = i; k < j; ++k) {
                double tlead = (k == i) ? lead : 0.0;
                if (!lines.back().toks.empty() && lw + tlead + toks[k].w > max_w + 1.0) {
                    push_empty_line(seg_max_sz);
                    lw = 0.0;
                    tlead = 0.0;
                }
                if (toks[k].sz > lines.back().max_sz) {
                    lines.back().max_sz = toks[k].sz;
                    lines.back().line_h = toks[k].sz * 1.38;
                }
                lines.back().toks.push_back(toks[k]);
                lw += tlead + toks[k].w;
            }
            i = j;
        }
    }
    return lines;
}

struct OdtLayout {
    Document& doc;
    const StyleSheet& ss;
    const ZipArchive& odt_zip;
    FontMetrics metrics;

    std::map<std::string, MasterPageSpec> master_pages;
    std::string default_master_name;
    std::string cur_master_name;
    PageGeom cur_geom;
    bool page_has_body = false;

    std::map<int, std::vector<PageFrameSpec>> page_frames;
    std::map<int, std::vector<ExclusionBand>> page_exclusions;
    std::map<std::string, std::string> img_asset_cache;

    int cur_page = 0;
    double cur_y = 0.0;
    double content_w = 170.0;
    int next_id = 1;
    bool in_floating_frame = false;
    bool in_toc = false;

    struct PendingTocLink {
        size_t child_idx = 0;
        std::string key;
    };
    std::map<std::string, std::string> heading_ids;
    std::vector<PendingTocLink> pending_toc_links;

    void resolve_toc_links() {
        for (const auto& p : pending_toc_links) {
            if (p.child_idx >= doc.semantic.children.size()) continue;
            auto it = heading_ids.find(p.key);
            if (it != heading_ids.end()) {
                doc.semantic.children[p.child_idx].type = "link";
                doc.semantic.children[p.child_idx].href = "#" + it->second;
            } else {
                doc.semantic.children[p.child_idx].type = "p";
                doc.semantic.children[p.child_idx].href.reset();
            }
        }
    }

    // Multi-column section layout state
    int col_count = 1;
    int cur_col = 0;
    double col_gap_mm = 8.0;
    double col_top_y = 0.0;
    double col_max_y = 0.0;

    double active_col_w() const {
        if (col_count <= 1) return content_w;
        return std::max(30.0, (content_w - double(col_count - 1) * col_gap_mm) / double(col_count));
    }

    double active_col_x() const {
        if (col_count <= 1) return cur_geom.margin_l_mm;
        return cur_geom.margin_l_mm + double(cur_col) * (active_col_w() + col_gap_mm);
    }

    OdtLayout(Document& d, const StyleSheet& s, const ZipArchive& z) : doc(d), ss(s), odt_zip(z) {
        cur_geom = PageGeom{ss.page_w_mm, ss.page_h_mm, ss.margin_l_mm, ss.margin_r_mm, ss.margin_t_mm, ss.margin_b_mm};
        content_w = std::max(60.0, cur_geom.w_mm - cur_geom.margin_l_mm - cur_geom.margin_r_mm);
        for (const auto& [fid, fd] : doc.manifest.fonts) {
            auto it = doc.assets.find(fd.asset);
            if (it != doc.assets.end()) metrics.add(fid, it->second);
        }
    }

    std::string gen_id() { return "n" + std::to_string(next_id++); }

    std::string embed_odt_image(const std::string& href, int* out_w = nullptr, int* out_h = nullptr) {
        const auto* entry = odt_zip.get_entry(href);
        if (!entry || entry->data.size() < 16) return "";
        int iw = 0, ih = 0, comp = 0;
        if (stbi_info_from_memory(entry->data.data(), int(entry->data.size()), &iw, &ih, &comp)) {
            if (out_w) *out_w = iw;
            if (out_h) *out_h = ih;
        }
        auto it = img_asset_cache.find(href);
        if (it != img_asset_cache.end()) return it->second;

        std::string ext;
        if (entry->data.size() >= 8 && std::memcmp(entry->data.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
            ext = "png";
        } else if (entry->data.size() >= 3 && entry->data[0] == 0xFF && entry->data[1] == 0xD8) {
            ext = "jpg";
        } else {
            return "";
        }
        std::string ap = doc.add_asset(ext, entry->data);
        img_asset_cache[href] = ap;
        return ap;
    }

    void new_page(const std::string& override_master = "") {
        if (!override_master.empty()) {
            cur_master_name = override_master;
        } else if (cur_page == 0) {
            if (cur_master_name.empty()) cur_master_name = default_master_name;
        } else {
            auto it = master_pages.find(cur_master_name);
            if (it != master_pages.end() && !it->second.next_style_name.empty() &&
                master_pages.count(it->second.next_style_name)) {
                cur_master_name = it->second.next_style_name;
            }
        }

        const MasterPageSpec* mp = nullptr;
        if (auto it = master_pages.find(cur_master_name); it != master_pages.end()) {
            mp = &it->second;
        } else if (!default_master_name.empty() && master_pages.count(default_master_name)) {
            mp = &master_pages.at(default_master_name);
        }

        cur_geom = PageGeom{ss.page_w_mm, ss.page_h_mm, ss.margin_l_mm, ss.margin_r_mm, ss.margin_t_mm, ss.margin_b_mm};
        if (mp && !mp->layout_name.empty()) {
            if (auto lit = ss.page_layouts.find(mp->layout_name); lit != ss.page_layouts.end()) {
                cur_geom = lit->second;
            }
        }
        content_w = std::max(60.0, cur_geom.w_mm - cur_geom.margin_l_mm - cur_geom.margin_r_mm);

        ++cur_page;
        page_has_body = false;
        char pbuf[32];
        std::snprintf(pbuf, sizeof(pbuf), "pages/%04d.fpg", cur_page);
        doc.manifest.pages.push_back(PageDescriptor{pbuf, cur_geom.w_mm, cur_geom.h_mm, 0.0, std::nullopt});
        FpgPage pg;

        // First page vs subsequent page header (logo + optional left text)
        const HeaderSpec* hdr = nullptr;
        if (mp) {
            if (cur_page == 1 && mp->header_first.present) hdr = &mp->header_first;
            else if (mp->header.present) hdr = &mp->header;
        }
        double header_bot = cur_geom.margin_t_mm;
        if (hdr) {
            double ly = std::max(6.0, cur_geom.margin_t_mm * 0.55);
            if (!hdr->left_text.empty()) {
                pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, hdr->left_bold ? "f_bold" : "f_body", "", {3.8}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.08, 0.09, 0.11, 1.0}, {}});
                double ty = ly + (hdr->logo ? hdr->logo->h_mm * 0.65 : 4.0);
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", hdr->left_text, {cur_geom.margin_l_mm, ty}, {}});
            }
            if (hdr->logo && !hdr->logo->asset_path.empty()) {
                double lx = cur_geom.w_mm - cur_geom.margin_r_mm - hdr->logo->w_mm;
                pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Image, 0, hdr->logo->asset_path, "",
                                       {lx, ly, hdr->logo->w_mm, hdr->logo->h_mm}, {}});
                header_bot = std::max(header_bot, ly + hdr->logo->h_mm + 4.0);
            }
        }

        // First page vs subsequent page footer
        const PageFooterSpec* ftr = nullptr;
        if (mp) {
            if (cur_page == 1 && mp->footer_first.present) ftr = &mp->footer_first;
            else if (mp->footer.present) ftr = &mp->footer;
        }
        if (ftr && (!ftr->left_text.empty() || ftr->has_page_number)) {
            double fy = cur_geom.h_mm - std::max(8.0, cur_geom.margin_b_mm * 0.45);
            pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.7}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.32, 0.35, 0.40, 1.0}, {}});
            if (!ftr->left_text.empty()) {
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", ftr->left_text, {cur_geom.margin_l_mm, fy}, {}});
            }
            if (ftr->has_page_number) {
                std::string pnum = "Page " + std::to_string(cur_page);
                double pw = metrics.measure_mm("f_body", 2.7, pnum);
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", pnum, {cur_geom.w_mm - cur_geom.margin_r_mm - pw, fy}, {}});
            }
        }

        doc.pages.push_back(std::move(pg));
        cur_y = header_bot;

        // Render any page-anchored frames belonging to this page
        auto pfit = page_frames.find(cur_page);
        if (pfit != page_frames.end()) {
            double saved_y = cur_y;
            in_floating_frame = true;
            for (const auto& pf : pfit->second) {
                double end_y = render_page_frame(pf);
                if (pf.wrap_none) {
                    page_exclusions[cur_page].push_back(ExclusionBand{pf.y_mm, std::max(end_y, pf.y_mm + pf.min_h_mm)});
                }
            }
            in_floating_frame = false;
            cur_y = saved_y;
            // If a full-width page frame sits near the top of the page (e.g. letterhead block),
            // start body flow cleanly below it.
            if (auto ex_it = page_exclusions.find(cur_page); ex_it != page_exclusions.end()) {
                for (const auto& ex : ex_it->second) {
                    if (ex.y0 <= cur_y + 25.0 && ex.y1 + 4.0 < cur_geom.h_mm - cur_geom.margin_b_mm - 20.0) {
                        cur_y = std::max(cur_y, ex.y1 + 4.0);
                    }
                }
            }
        }
    }

    double render_page_frame(const PageFrameSpec& pf) {
        if (!pf.node) return pf.y_mm;
        double fx = std::clamp(pf.x_mm, 4.0, cur_geom.w_mm - 20.0);
        double fw = std::min(pf.w_mm, cur_geom.w_mm - fx - 4.0);
        double fy = std::clamp(pf.y_mm, 4.0, cur_geom.h_mm - 10.0);
        double y_cursor = fy;
        for (const auto& ch : pf.node->children) {
            if (ch.is_text) continue;
            if (ch.tag == "image") {
                std::string href = ch.attr("href");
                if (!href.empty()) {
                    y_cursor = draw_image_in_box(href, fw, pf.min_h_mm, pf.node->attr("name"), fx, y_cursor, fw, false);
                }
            } else if (ch.tag == "text-box") {
                for (const auto& tbch : ch.children) {
                    if (tbch.is_text) continue;
                    if (tbch.tag == "table") {
                        y_cursor = draw_table_in_box(tbch, fx, y_cursor, fw, false);
                    } else if (tbch.tag == "p" || tbch.tag == "h") {
                        y_cursor = draw_para_in_box(tbch, fx, y_cursor, fw, 0, false);
                    } else if (tbch.tag == "list") {
                        for (const auto& li : tbch.children) {
                            if (!li.is_text && (li.tag == "list-item" || li.tag == "list-header")) {
                                for (const auto& lp : li.children) {
                                    if (!lp.is_text && (lp.tag == "p" || lp.tag == "h")) {
                                        y_cursor = draw_para_in_box(lp, fx, y_cursor, fw, 1, false);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        return std::max(y_cursor, fy + pf.min_h_mm);
    }

    // Advance cur_y past any wrap-none page-anchored frames overlapping [cur_y, cur_y + h_mm]
    void ensure_space(double h_mm) {
        if (in_floating_frame) return;
        if (doc.pages.empty()) {
            new_page();
        }
        for (int guard = 0; guard < 8; ++guard) {
            double bot_limit = cur_geom.h_mm - cur_geom.margin_b_mm;
            auto it = page_exclusions.find(cur_page);
            bool pushed = false;
            if (it != page_exclusions.end()) {
                for (const auto& ex : it->second) {
                    // Check vertical overlap between [cur_y, cur_y + h_mm] and [ex.y0 - 1.5, ex.y1 + 2.0]
                    if (cur_y + h_mm > ex.y0 - 1.5 && cur_y < ex.y1 + 2.0) {
                        if (ex.y1 + 3.0 + h_mm <= bot_limit) {
                            cur_y = ex.y1 + 3.0;
                            pushed = true;
                            break;
                        } else {
                            new_page();
                            pushed = true;
                            break;
                        }
                    }
                }
            }
            if (pushed) continue;
            if (cur_y + h_mm > bot_limit) {
                if (col_count > 1 && cur_col + 1 < col_count) {
                    if (cur_y > col_max_y) col_max_y = cur_y;
                    ++cur_col;
                    cur_y = col_top_y;
                } else {
                    new_page();
                    cur_col = 0;
                    col_top_y = cur_y;
                    col_max_y = cur_y;
                }
                continue;
            }
            break;
        }
    }

    double draw_image_in_box(const std::string& href, double w_mm, double h_mm, const std::string& alt,
                             double box_x, double box_y, double box_w, bool allow_paginate,
                             const std::string& align = "center",
                             std::optional<double> abs_x = std::nullopt,
                             std::optional<double> abs_y = std::nullopt) {
        int iw = 0, ih = 0;
        std::string ap = embed_odt_image(href, &iw, &ih);
        if (ap.empty()) return box_y;
        if (w_mm <= 0.0 && iw > 0) w_mm = double(iw) * (25.4 / 96.0);
        if (h_mm <= 0.0 && ih > 0) h_mm = double(ih) * (25.4 / 96.0);
        if (w_mm <= 0.0) w_mm = 60.0;
        if (h_mm <= 0.0) h_mm = 40.0;

        double max_w = abs_x ? std::max(20.0, cur_geom.w_mm - *abs_x) : box_w;
        double max_h = std::max(40.0, cur_geom.h_mm - 12.0);
        if (!abs_y) max_h = std::max(40.0, cur_geom.h_mm - cur_geom.margin_t_mm - cur_geom.margin_b_mm - 12.0);
        if (w_mm > max_w) {
            double sc = max_w / w_mm;
            w_mm *= sc;
            h_mm *= sc;
        }
        if (h_mm > max_h) {
            double sc = max_h / h_mm;
            w_mm *= sc;
            h_mm *= sc;
        }
        double iy = abs_y ? std::max(0.0, *abs_y) : box_y;
        if (allow_paginate && !abs_y) {
            cur_y = box_y;
            ensure_space(h_mm + 4.0);
            iy = cur_y;
        }
        std::string nid = gen_id();
        SemanticNode fig;
        fig.id = nid;
        fig.type = "figure";
        fig.alt = alt.empty() ? "Embedded image" : alt;
        doc.semantic.children.push_back(std::move(fig));

        double ix = box_x;
        if (abs_x) {
            ix = std::clamp(*abs_x, 0.0, std::max(0.0, cur_geom.w_mm - w_mm));
        } else if (align == "center" && w_mm < box_w) {
            ix = box_x + (box_w - w_mm) * 0.5;
        } else if (align == "right" && w_mm < box_w) {
            ix = box_x + (box_w - w_mm);
        }
        auto& pg = doc.pages.back();
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, nid, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Image, 0, ap, "", {ix, iy, w_mm, h_mm}, {}});
        doc.index.nodes[nid].push_back(NodeSpan{cur_page, ix, iy, w_mm, h_mm});
        return std::max(box_y, iy + h_mm + 2.5);
    }

    // Render a <draw:frame> anchored inside a paragraph or nested inside another frame.
    double render_nested_frame(const XmlNode& frame, double parent_x, double parent_y, double parent_w,
                               const std::string& para_align, bool allow_paginate) {
        double fw = parse_length_mm(frame.attr("width")).value_or(0.0);
        double fh = parse_length_mm(frame.attr("height")).value_or(0.0);
        auto rx = parse_length_mm(frame.attr("x"));
        auto ry = parse_length_mm(frame.attr("y"));
        std::string alt = frame.attr("name");

        if (const auto* im = frame.find_direct("image")) {
            ResolvedStyle fst = ss.resolve(frame.attr("style-name"));
            std::string eff_align = para_align;
            if (fst.horiz_pos == "center") eff_align = "center";
            else if (fst.horiz_pos == "right") eff_align = "right";
            else if (fst.horiz_pos == "left" || fst.horiz_pos == "from-left") eff_align = "left";

            std::optional<double> abs_x, abs_y;
            if (frame.attr("anchor-type") == "frame") {
                abs_x = parent_x + rx.value_or(0.0);
                abs_y = parent_y + ry.value_or(0.0);
            } else if (frame.attr("anchor-type") == "paragraph" && ((rx && *rx < -2.0) || (ry && *ry < -2.0))) {
                // Full-bleed banner offset into page margins
                abs_x = std::max(0.0, parent_x + rx.value_or(0.0));
                abs_y = std::max(0.0, parent_y + ry.value_or(0.0));
            }
            return draw_image_in_box(im->attr("href"), fw, fh, alt, parent_x, parent_y, parent_w,
                                     allow_paginate, eff_align, abs_x, abs_y);
        }

        if (const auto* tb = frame.find_direct("text-box")) {
            double min_h = fh;
            if (auto mh = parse_length_mm(tb->attr("min-height"))) min_h = std::max(min_h, *mh);
            double box_w = (fw > 5.0) ? std::min(fw, cur_geom.w_mm - 8.0) : parent_w;
            double fx = parent_x;
            double fy = parent_y;
            if (frame.attr("anchor-type") == "frame") {
                fx = parent_x + rx.value_or(0.0);
                fy = parent_y + ry.value_or(0.0);
            } else {
                if (rx && *rx > 0.0) fx = std::min(parent_x + *rx, cur_geom.w_mm - box_w - 4.0);
                if (allow_paginate) {
                    cur_y = parent_y;
                    ensure_space(std::max(min_h, 12.0));
                    fy = cur_y;
                }
            }

            double y_cursor = fy;
            double max_y = fy + min_h;
            bool prev_float = in_floating_frame;
            in_floating_frame = true;
            for (const auto& ch : tb->children) {
                if (ch.is_text) continue;
                if (ch.tag == "frame") {
                    double ey = render_nested_frame(ch, fx, fy, box_w, "left", false);
                    if (ey > max_y) max_y = ey;
                } else if (ch.tag == "table") {
                    y_cursor = draw_table_in_box(ch, fx, y_cursor, box_w, false);
                } else if (ch.tag == "p" || ch.tag == "h") {
                    y_cursor = draw_para_in_box(ch, fx, y_cursor, box_w, 0, false);
                } else if (ch.tag == "list") {
                    for (const auto& li : ch.children) {
                        if (!li.is_text && (li.tag == "list-item" || li.tag == "list-header")) {
                            for (const auto& lp : li.children) {
                                if (!lp.is_text && (lp.tag == "p" || lp.tag == "h")) {
                                    y_cursor = draw_para_in_box(lp, fx, y_cursor, box_w, 1, false);
                                }
                            }
                        }
                    }
                }
            }
            in_floating_frame = prev_float;
            if (y_cursor > max_y) max_y = y_cursor;
            return max_y + (allow_paginate ? 2.5 : 0.0);
        }
        return parent_y;
    }

    double draw_wrapped_lines(const std::string& node_id, const std::vector<WrappedLine>& lines,
                              double box_x, double y, double box_w, const std::string& align,
                              bool allow_paginate, bool bullet = false, double bullet_x = 0.0) {
        if (lines.empty()) return y;
        double indent_off = allow_paginate ? (box_x - active_col_x()) : 0.0;
        if (allow_paginate) {
            cur_y = y;
            ensure_space(lines[0].line_h);
            y = cur_y;
            box_x = active_col_x() + indent_off;
        }
        if (bullet) {
            double bx = allow_paginate ? std::max(active_col_x(), box_x - 4.0) : bullet_x;
            auto& pg = doc.pages.back();
            pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.15, 0.15, 0.18, 1.0}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {lines[0].max_sz}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "•", {bx, y + lines[0].max_sz}, {}});
        }

        int sp_page = cur_page;
        int sp_col = cur_col;
        double sp_y0 = y, sp_y1 = y;
        double cur_box_x = box_x;
        auto flush = [&]() {
            if (!node_id.empty() && sp_y1 > sp_y0) {
                doc.index.nodes[node_id].push_back(NodeSpan{sp_page, cur_box_x, sp_y0, box_w, sp_y1 - sp_y0});
            }
        };

        for (const auto& wl : lines) {
            if (allow_paginate) {
                cur_y = y;
                ensure_space(wl.line_h);
                if (cur_page != sp_page || cur_col != sp_col) {
                    flush();
                    sp_page = cur_page;
                    sp_col = cur_col;
                    cur_box_x = active_col_x() + indent_off;
                    sp_y0 = cur_y;
                    sp_y1 = cur_y;
                }
                y = cur_y;
            }
            double sp_w = metrics.measure_mm("f_body", wl.max_sz, " ");
            double row_w = 0.0;
            for (size_t ti = 0; ti < wl.toks.size(); ++ti) {
                if (ti > 0) {
                    if (wl.toks[ti].extra_lead_mm > 0.0) row_w += wl.toks[ti].extra_lead_mm;
                    else if (wl.toks[ti].lead_sp) row_w += sp_w;
                }
                row_w += wl.toks[ti].w;
            }
            double pen_x = cur_box_x;
            if (align == "center" && row_w < box_w) pen_x += (box_w - row_w) * 0.5;
            else if (align == "right" && row_w < box_w) pen_x += (box_w - row_w);

            auto& pg = doc.pages.back();
            size_t ti = 0;
            while (ti < wl.toks.size()) {
                if (ti > 0 && wl.toks[ti].extra_lead_mm > 0.0) {
                    pen_x += std::max(0.0, wl.toks[ti].extra_lead_mm - sp_w);
                }
                std::string chunk = (ti > 0 && (wl.toks[ti].extra_lead_mm > 0.0 || wl.toks[ti].lead_sp))
                                        ? (" " + wl.toks[ti].text)
                                        : wl.toks[ti].text;
                size_t tj = ti + 1;
                while (tj < wl.toks.size() && wl.toks[tj].extra_lead_mm <= 0.0 &&
                       wl.toks[tj].fid == wl.toks[ti].fid &&
                       std::fabs(wl.toks[tj].sz - wl.toks[ti].sz) < 0.05 && wl.toks[tj].col == wl.toks[ti].col) {
                    if (wl.toks[tj].lead_sp) chunk.push_back(' ');
                    chunk += wl.toks[tj].text;
                    ++tj;
                }
                double cw = metrics.measure_mm(wl.toks[ti].fid, wl.toks[ti].sz, chunk);
                double fsz = wl.toks[ti].sz;
                double right_edge = std::min(cur_geom.w_mm - 2.0, cur_box_x + box_w + 1.5);
                if (pen_x + cw > right_edge && cw > 0.0) {
                    double avail = std::max(8.0, right_edge - pen_x);
                    fsz = std::max(kMinVisibleFontMm + 0.3, fsz * (avail / cw));
                    cw = metrics.measure_mm(wl.toks[ti].fid, fsz, chunk);
                }
                if (!node_id.empty()) {
                    pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
                }
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, wl.toks[ti].fid, "", {fsz}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {wl.toks[ti].col[0], wl.toks[ti].col[1], wl.toks[ti].col[2], 1.0}, {}});
                std::string emit_chunk = chunk;
                if (tj == wl.toks.size() && &wl != &lines.back() && !emit_chunk.empty() && emit_chunk.back() != ' ') {
                    emit_chunk.push_back(' ');
                }
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", emit_chunk, {pen_x, y + wl.max_sz}, {}});
                pen_x += cw;
                ti = tj;
            }
            y += wl.line_h;
            sp_y1 = y;
        }
        flush();
        if (allow_paginate && y > col_max_y) col_max_y = y;
        return y;
    }

    double draw_para_in_box(const XmlNode& ch, double box_x, double y, double box_w,
                            int list_depth, bool allow_paginate) {
        ResolvedStyle rs = ss.resolve(ch.attr("style-name"));
        if (allow_paginate && !rs.master_page_name.empty()) {
            if (cur_master_name != rs.master_page_name || page_has_body) {
                new_page(rs.master_page_name);
                cur_col = 0;
                col_top_y = cur_y;
                col_max_y = cur_y;
                box_x = active_col_x();
                box_w = active_col_w();
                y = cur_y;
            }
        } else if (allow_paginate && rs.break_before_page && !doc.pages.empty() && (page_has_body || y > cur_geom.margin_t_mm + 5.0)) {
            new_page();
            cur_col = 0;
            col_top_y = cur_y;
            col_max_y = cur_y;
            box_x = active_col_x();
            box_w = active_col_w();
            y = cur_y;
        }
        if (allow_paginate) page_has_body = true;
        bool had_frame = false;
        for (const auto& sub : ch.children) {
            if (!sub.is_text && sub.tag == "frame") {
                had_frame = true;
                y = render_nested_frame(sub, box_x, y, box_w, rs.align, allow_paginate);
            }
        }
        if (ch.tag == "h") {
            int lvl = std::clamp(std::atoi(ch.attr("outline-level", "1").c_str()), 1, 6);
            static constexpr double kHSizes[6] = {6.6, 5.2, 4.5, 4.1, 3.8, 3.6};
            if (!ss.styles.count(ch.attr("style-name")) || !ss.styles.at(ch.attr("style-name")).font_size_mm) {
                rs.font_size_mm = kHSizes[lvl - 1];
            }
            rs.bold = true;
        }
        std::vector<InlineRun> runs;
        collect_runs_rec(ch, ss, rs, metrics, runs);
        std::string plain = runs_to_plain(runs);
        if (plain.empty()) {
            return had_frame ? y : (y + std::max(2.5, rs.font_size_mm * 1.1));
        }
        std::string nid = gen_id();
        SemanticNode sn;
        sn.id = nid;
        if (ch.tag == "h") {
            int lvl = std::clamp(std::atoi(ch.attr("outline-level", "1").c_str()), 1, 6);
            sn.type = "h" + std::to_string(lvl);
            std::string hk = norm_heading_key(plain);
            if (!hk.empty() && heading_ids.find(hk) == heading_ids.end()) {
                heading_ids[hk] = nid;
            }
        } else {
            std::string ext_href = (!in_toc) ? extract_external_href(ch) : "";
            if (!ext_href.empty() && list_depth == 0) {
                sn.type = "link";
                sn.href = ext_href;
            } else {
                sn.type = (list_depth > 0) ? "item" : "p";
            }
        }
        sn.text = plain;
        size_t sn_idx = doc.semantic.children.size();
        doc.semantic.children.push_back(std::move(sn));

        double indent = (list_depth > 0) ? (5.5 * double(list_depth)) : std::min(rs.margin_left_mm, box_w * 0.4);
        double max_w = std::max(20.0, box_w - indent);

        // Publication-grade TOC entry: left-aligned title, subtle dotted leader (#artifact), right-aligned page number
        if (in_toc && allow_paginate && ch.tag == "p") {
            size_t tab_idx = runs.size();
            for (size_t ri = 0; ri < runs.size(); ++ri) {
                if (runs[ri].is_tab) { tab_idx = ri; break; }
            }
            if (tab_idx < runs.size()) {
                std::vector<InlineRun> left_runs(runs.begin(), runs.begin() + tab_idx);
                std::vector<InlineRun> right_runs(runs.begin() + tab_idx + 1, runs.end());
                std::string left_txt = runs_to_plain(left_runs);
                std::string right_txt = runs_to_plain(right_runs);
                if (!left_txt.empty() && !right_txt.empty()) {
                    pending_toc_links.push_back(PendingTocLink{sn_idx, norm_heading_key(left_txt)});
                    double fsz = std::clamp(rs.font_size_mm, 2.8, 5.0);
                    double line_h = fsz * 1.55;
                    cur_y = y;
                    ensure_space(line_h);
                    y = cur_y;
                    double lx = active_col_x() + indent;
                    double col_r = active_col_x() + box_w;
                    std::string fid = (indent < 1.0) ? "f_bold" : "f_body";
                    double num_w = metrics.measure_mm("f_body", fsz, right_txt);
                    double sp_w = metrics.measure_mm("f_body", fsz, " ");
                    double max_title_w = std::max(20.0, (col_r - lx) - num_w - 8.0);
                    double title_w = metrics.measure_mm(fid, fsz, left_txt);
                    double title_fsz = (title_w > max_title_w && title_w > 0.0)
                                           ? std::max(kMinVisibleFontMm + 0.3, fsz * (max_title_w / title_w))
                                           : fsz;
                    title_w = metrics.measure_mm(fid, title_fsz, left_txt);

                    auto& pg = doc.pages.back();
                    double base_y = y + fsz;
                    // Title (#node)
                    pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, nid, "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {title_fsz}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.12, 0.16, 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", left_txt, {lx, base_y}, {}});

                    // Subtle dotted leader (#artifact rule — excluded from semantic text parity)
                    double dot_x0 = lx + title_w + 2.5;
                    double dot_x1 = col_r - num_w - 2.5;
                    if (dot_x1 > dot_x0 + 3.0) {
                        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.62, 0.65, 0.70, 1.0}, {}});
                        for (double dx = dot_x0; dx < dot_x1; dx += 2.2) {
                            pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                            pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {dx, base_y - 0.55, 0.45, 0.45}, {}});
                            pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                        }
                    }

                    // Right-aligned page number (#node, leading space preserves semantic parity)
                    pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, nid, "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {fsz}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.22, 0.25, 0.30, 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", " " + right_txt, {col_r - num_w - sp_w, base_y}, {}});

                    doc.index.nodes[nid].push_back(NodeSpan{cur_page, lx, y, col_r - lx, line_h});
                    return y + line_h + 0.8;
                }
            }
        }

        auto lines = wrap_runs(runs, metrics, max_w);
        if (rs.margin_top_mm > 0.0 && y > cur_geom.margin_t_mm + 2.0) {
            y += std::min(rs.margin_top_mm, 8.0);
        }
        y = draw_wrapped_lines(nid, lines, box_x + indent, y, max_w, rs.align, allow_paginate,
                               list_depth > 0, box_x + std::max(0.0, indent - 4.0));
        double after = (ch.tag == "h") ? std::max(1.8, rs.margin_bottom_mm)
                                       : ((list_depth > 0) ? 1.1 : std::max(1.4, rs.margin_bottom_mm));
        return y + std::min(after, 8.0);
    }

    double draw_table_in_box(const XmlNode& tbl_node, double box_x, double y, double box_w, bool allow_paginate) {
        ResolvedStyle tbl_st = ss.resolve(tbl_node.attr("style-name"));
        if (allow_paginate && !tbl_st.master_page_name.empty()) {
            if (cur_master_name != tbl_st.master_page_name || page_has_body) {
                new_page(tbl_st.master_page_name);
                cur_col = 0;
                col_top_y = cur_y;
                col_max_y = cur_y;
                box_x = active_col_x();
                box_w = active_col_w();
                y = cur_y;
            }
        } else if (allow_paginate && tbl_st.break_before_page && !doc.pages.empty()) {
            bool has_page_content = page_has_body || (y > cur_geom.margin_t_mm + 2.0) || page_exclusions.count(cur_page) > 0;
            if (has_page_content) {
                new_page();
                box_x = active_col_x();
                box_w = active_col_w();
                y = cur_y;
            }
        }
        if (allow_paginate) page_has_body = true;

        // 1. Collect explicit column widths from <table:table-column>
        std::vector<double> explicit_col_w;
        for (const auto& ch : tbl_node.children) {
            if (!ch.is_text && ch.tag == "table-column") {
                int rep = std::clamp(std::atoi(ch.attr("number-columns-repeated", "1").c_str()), 1, 32);
                ResolvedStyle cs = ss.resolve(ch.attr("style-name"));
                for (int r = 0; r < rep; ++r) explicit_col_w.push_back(cs.col_width_mm);
            }
        }

        struct CellPara {
            std::vector<InlineRun> runs;
            std::string plain;
            std::string align = "left";
            double margin_bottom = 0.8;
            double empty_h = 0.0;
            int list_depth = 0;
        };
        struct CellData {
            std::vector<CellPara> paras;
            std::string full_text;
            std::string href;
            int colspan = 1;
            double pad = 1.2;
            std::optional<std::array<double, 3>> bg;
            BorderEdge b_top, b_bot, b_left, b_right;
        };
        struct RowData {
            std::vector<CellData> cells;
            double min_h_mm = 0.0;
        };

        std::vector<RowData> rows;
        size_t max_cols = explicit_col_w.size();

        auto collect_rows = [&](const XmlNode& container, auto& self_ref) -> void {
            for (const auto& ch : container.children) {
                if (ch.is_text) continue;
                if (ch.tag == "table-header-rows") {
                    self_ref(ch, self_ref);
                } else if (ch.tag == "table-row") {
                    RowData rd;
                    ResolvedStyle rs_row = ss.resolve(ch.attr("style-name"));
                    rd.min_h_mm = rs_row.min_row_height_mm;
                    size_t col_count = 0;
                    for (const auto& cell : ch.children) {
                        if (cell.is_text || cell.tag != "table-cell") continue;
                        CellData cd;
                        cd.colspan = std::clamp(std::atoi(cell.attr("number-columns-spanned", "1").c_str()), 1, 16);
                        ResolvedStyle cs = ss.resolve(cell.attr("style-name"));
                        cd.bg = cs.bg_color;
                        cd.pad = std::clamp(cs.padding_mm, 0.5, 4.0);
                        cd.b_top = cs.border_top;
                        cd.b_bot = cs.border_bottom;
                        cd.b_left = cs.border_left;
                        cd.b_right = cs.border_right;
                        cd.href = extract_external_href(cell);

                        auto collect_cell_blocks = [&](const XmlNode& container, int ldepth, auto& cself) -> void {
                            for (const auto& p : container.children) {
                                if (p.is_text) continue;
                                if (p.tag == "p" || p.tag == "h") {
                                    ResolvedStyle cell_base = cs;
                                    cell_base.margin_bottom_mm = 0.0;
                                    ResolvedStyle ps = ss.resolve(p.attr("style-name"), cell_base);
                                    CellPara cp;
                                    cp.align = ps.align;
                                    cp.margin_bottom = std::min(ps.margin_bottom_mm, 2.5);
                                    cp.list_depth = ldepth;
                                    collect_runs_rec(p, ss, ps, metrics, cp.runs);
                                    cp.plain = runs_to_plain(cp.runs);
                                    if (cp.plain.empty()) {
                                        cp.empty_h = std::max(2.0, ps.font_size_mm * 0.9);
                                    } else {
                                        if (!cd.full_text.empty()) cd.full_text += " ";
                                        cd.full_text += cp.plain;
                                    }
                                    cd.paras.push_back(std::move(cp));
                                } else if (p.tag == "list") {
                                    for (const auto& li : p.children) {
                                        if (!li.is_text && (li.tag == "list-item" || li.tag == "list-header")) {
                                            cself(li, ldepth + 1, cself);
                                        }
                                    }
                                }
                            }
                        };
                        collect_cell_blocks(cell, 0, collect_cell_blocks);
                        col_count += size_t(cd.colspan);
                        rd.cells.push_back(std::move(cd));
                    }
                    if (!rd.cells.empty()) {
                        if (col_count > max_cols) max_cols = col_count;
                        rows.push_back(std::move(rd));
                    }
                }
            }
        };
        collect_rows(tbl_node, collect_rows);
        if (rows.empty() || max_cols == 0) return y;

        // 2. Compute column widths (prefer explicit ODT widths, scale cleanly to box_w)
        std::vector<double> col_w(max_cols, box_w / double(max_cols));
        bool have_explicit = (explicit_col_w.size() >= max_cols);
        double sum_exp = 0.0;
        if (have_explicit) {
            for (size_t c = 0; c < max_cols; ++c) {
                if (explicit_col_w[c] <= 0.5) { have_explicit = false; break; }
                sum_exp += explicit_col_w[c];
            }
        }
        if (have_explicit && sum_exp > 1.0) {
            double sc = (sum_exp > box_w) ? (box_w / sum_exp) : 1.0;
            for (size_t c = 0; c < max_cols; ++c) col_w[c] = explicit_col_w[c] * sc;
        } else {
            // Fallback proportional widths from content
            std::vector<double> nat(max_cols, 14.0);
            for (const auto& rd : rows) {
                size_t ci = 0;
                for (const auto& cd : rd.cells) {
                    if (cd.colspan == 1 && ci < max_cols) {
                        double w = metrics.measure_mm("f_body", 3.5, cd.full_text) + 2.0 * cd.pad + 2.0;
                        if (w > nat[ci]) nat[ci] = w;
                    }
                    ci += size_t(cd.colspan);
                }
            }
            double tot = 0.0;
            for (double w : nat) tot += w;
            if (tot > 0.0) {
                for (size_t c = 0; c < max_cols; ++c) col_w[c] = std::max(12.0, box_w * (nat[c] / tot));
                double s2 = 0.0;
                for (double w : col_w) s2 += w;
                for (double& w : col_w) w *= (box_w / s2);
            }
        }

        SemanticNode tbl_sem;
        tbl_sem.id = gen_id();
        tbl_sem.type = "table";

        for (size_t ri = 0; ri < rows.size(); ++ri) {
            const auto& rd = rows[ri];
            SemanticNode tr;
            tr.id = gen_id();
            tr.type = "tr";

            // Pre-wrap every cell to determine exact row height
            struct PreCell {
                double x = 0.0, w = 0.0;
                std::vector<std::vector<WrappedLine>> para_lines;
                double content_h = 0.0;
            };
            std::vector<PreCell> pre(rd.cells.size());
            double max_row_h = rd.min_h_mm;
            double cx = box_x;
            size_t ci = 0;
            for (size_t idx = 0; idx < rd.cells.size(); ++idx) {
                const auto& cd = rd.cells[idx];
                double cw = 0.0;
                for (int sp = 0; sp < cd.colspan && (ci + size_t(sp)) < max_cols; ++sp) {
                    cw += col_w[ci + size_t(sp)];
                }
                if (cw <= 0.0) cw = 20.0;
                pre[idx].x = cx;
                pre[idx].w = cw;
                double inner_w = std::max(8.0, cw - 2.0 * cd.pad);
                double ch_mm = 0.0;
                for (size_t pi = 0; pi < cd.paras.size(); ++pi) {
                    const auto& cp = cd.paras[pi];
                    if (cp.plain.empty()) {
                        pre[idx].para_lines.emplace_back();
                        ch_mm += cp.empty_h;
                    } else {
                        double cindent = (cp.list_depth > 0) ? (4.5 * double(cp.list_depth)) : 0.0;
                        auto wls = wrap_runs(cp.runs, metrics, std::max(8.0, inner_w - cindent));
                        for (const auto& wl : wls) ch_mm += wl.line_h;
                        if (pi + 1 < cd.paras.size()) ch_mm += cp.margin_bottom;
                        pre[idx].para_lines.push_back(std::move(wls));
                    }
                }
                pre[idx].content_h = ch_mm;
                double total_h = ch_mm + 2.0 * cd.pad;
                if (total_h > max_row_h) max_row_h = total_h;
                cx += cw;
                ci += size_t(cd.colspan);
            }
            if (max_row_h < 2.0) max_row_h = 3.5;

            if (allow_paginate) {
                cur_y = y;
                ensure_space(max_row_h);
                y = cur_y;
            }
            double row_y = y;

            for (size_t idx = 0; idx < rd.cells.size(); ++idx) {
                const auto& cd = rd.cells[idx];
                const auto& pc = pre[idx];
                auto& pg = doc.pages.back();

                // Background fill ONLY if explicitly specified by ODT
                if (cd.bg) {
                    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {(*cd.bg)[0], (*cd.bg)[1], (*cd.bg)[2], 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {pc.x, row_y, pc.w, max_row_h}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                }

                // Borders ONLY if explicitly visible in ODT
                auto draw_edge = [&](const BorderEdge& b, double x1, double y1, double x2, double y2) {
                    if (!b.visible) return;
                    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {b.color[0], b.color[1], b.color[2], 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {b.width_mm}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {x1, y1}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x2, y2}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
                };
                draw_edge(cd.b_top, pc.x, row_y, pc.x + pc.w, row_y);
                draw_edge(cd.b_bot, pc.x, row_y + max_row_h, pc.x + pc.w, row_y + max_row_h);
                draw_edge(cd.b_left, pc.x, row_y, pc.x, row_y + max_row_h);
                draw_edge(cd.b_right, pc.x + pc.w, row_y, pc.x + pc.w, row_y + max_row_h);

                std::string cid = gen_id();
                SemanticNode cell_sem;
                cell_sem.id = cid;
                cell_sem.type = (ri == 0 && cd.bg) ? "th" : "td";
                cell_sem.text = cd.full_text;
                if (!cd.href.empty()) cell_sem.href = cd.href;
                tr.children.push_back(std::move(cell_sem));

                // Draw each paragraph inside the cell using its real runs & alignment
                double ty = row_y + cd.pad;
                double inner_w = std::max(8.0, pc.w - 2.0 * cd.pad);
                for (size_t pi = 0; pi < cd.paras.size(); ++pi) {
                    const auto& cp = cd.paras[pi];
                    if (cp.plain.empty()) {
                        if (cd.paras.size() > 1) ty += cp.empty_h;
                        continue;
                    }
                    // If dark background and default dark text, auto-contrast white
                    auto wls = pc.para_lines[pi];
                    if (cd.bg && ((*cd.bg)[0] + (*cd.bg)[1] + (*cd.bg)[2]) < 0.75) {
                        for (auto& wl : wls) {
                            for (auto& tk : wl.toks) {
                                if (tk.col[0] + tk.col[1] + tk.col[2] < 0.6) tk.col = {1.0, 1.0, 1.0};
                            }
                        }
                    }
                    double cindent = (cp.list_depth > 0) ? (4.5 * double(cp.list_depth)) : 0.0;
                    ty = draw_wrapped_lines(cid, wls, pc.x + cd.pad + cindent, ty,
                                            std::max(8.0, inner_w - cindent), cp.align, false,
                                            cp.list_depth > 0, pc.x + cd.pad + std::max(0.0, cindent - 3.2));
                    if (pi + 1 < cd.paras.size()) ty += cp.margin_bottom;
                }
                doc.index.nodes[cid].push_back(NodeSpan{cur_page, pc.x, row_y, pc.w, max_row_h});
            }

            y += max_row_h;
            tbl_sem.children.push_back(std::move(tr));
        }
        doc.semantic.children.push_back(std::move(tbl_sem));
        return y + (allow_paginate ? 2.5 : 1.0);
    }

    void process_inline_frame(const XmlNode& frame) {
        double fw = parse_length_mm(frame.attr("width")).value_or(0.0);
        double fh = parse_length_mm(frame.attr("height")).value_or(0.0);
        std::string alt = frame.attr("name");
        for (const auto& ch : frame.children) {
            if (ch.is_text) continue;
            if (ch.tag == "image") {
                std::string href = ch.attr("href");
                if (!href.empty()) cur_y = draw_image_in_box(href, fw, fh, alt, ss.margin_l_mm, cur_y, content_w, true);
            } else if (ch.tag == "text-box") {
                process_block_children(ch, 0);
            }
        }
    }

    void process_block_children(const XmlNode& container, int list_depth) {
        for (const auto& ch : container.children) {
            if (ch.is_text) continue;
            if (ch.tag == "h" || ch.tag == "p") {
                cur_y = draw_para_in_box(ch, active_col_x(), cur_y, active_col_w(), list_depth, true);
            } else if (ch.tag == "list") {
                for (const auto& li : ch.children) {
                    if (!li.is_text && (li.tag == "list-item" || li.tag == "list-header")) {
                        process_block_children(li, list_depth + 1);
                    }
                }
                if (list_depth == 0) cur_y += 1.5;
            } else if (ch.tag == "table") {
                cur_y = draw_table_in_box(ch, active_col_x(), cur_y, active_col_w(), true);
            } else if (ch.tag == "frame") {
                if (ch.attr("anchor-type") == "page") continue;  // handled per-page in new_page()
                process_inline_frame(ch);
            } else if (ch.tag == "section") {
                ResolvedStyle sec_st = ss.resolve(ch.attr("style-name"));
                if (sec_st.column_count > 1 && col_count == 1) {
                    int prev_cc = col_count, prev_col = cur_col;
                    double prev_gap = col_gap_mm, prev_top = col_top_y, prev_max = col_max_y;
                    if (cur_y > cur_geom.h_mm - cur_geom.margin_b_mm - 25.0) new_page();
                    col_count = sec_st.column_count;
                    col_gap_mm = sec_st.column_gap_mm;
                    cur_col = 0;
                    col_top_y = cur_y;
                    col_max_y = cur_y;
                    process_block_children(ch, list_depth);
                    cur_y = std::max(cur_y, col_max_y);
                    col_count = prev_cc;
                    cur_col = prev_col;
                    col_gap_mm = prev_gap;
                    col_top_y = prev_top;
                    col_max_y = prev_max;
                } else {
                    process_block_children(ch, list_depth);
                }
            } else if (ch.tag == "table-of-content" || ch.tag == "index-title") {
                process_block_children(ch, list_depth);
            } else if (ch.tag == "index-body") {
                bool prev_toc = in_toc;
                in_toc = true;
                process_block_children(ch, list_depth);
                in_toc = prev_toc;
            }
        }
    }
};

}  // namespace

Result<Document> import_odt_bytes(const uint8_t* data, size_t len, const OdtOptions& opts) {
    if (!data || len < 22) {
        return Result<Document>::failure("ODT_INPUT", "Empty or truncated ODT input");
    }
    ZipLimits lim;
    lim.allow_directory_entries = true;
    auto zip_res = ZipArchive::read_bytes(data, len, lim);
    if (!zip_res) {
        return Result<Document>::failure("ODT_ZIP", "Failed to open ODT ZIP: " + zip_res.error().message);
    }
    const auto& odt_zip = zip_res.value();
    const auto* content_entry = odt_zip.get_entry("content.xml");
    if (!content_entry) {
        return Result<Document>::failure("ODT_CONTENT", "Missing content.xml in ODT archive");
    }

    std::string_view csv(reinterpret_cast<const char*>(content_entry->data.data()), content_entry->data.size());
    auto content_xml = XmlParser(csv).parse();
    if (!content_xml) return Result<Document>::failure(content_xml.error().code, content_xml.error().message);

    StyleSheet ss;
    std::optional<XmlNode> styles_xml;
    if (const auto* se = odt_zip.get_entry("styles.xml")) {
        std::string_view ssv(reinterpret_cast<const char*>(se->data.data()), se->data.size());
        auto sx = XmlParser(ssv).parse();
        if (sx) {
            ss.collect_from(sx.value());
            styles_xml = std::move(sx.value());
        }
    }
    ss.collect_from(content_xml.value());

    std::string meta_title, meta_author;
    if (const auto* me = odt_zip.get_entry("meta.xml")) {
        std::string_view msv(reinterpret_cast<const char*>(me->data.data()), me->data.size());
        auto mx = XmlParser(msv).parse();
        if (mx) {
            if (const auto* t = mx.value().find_first("title")) meta_title = trim_str(collect_plain_text(*t));
            if (const auto* a = mx.value().find_first("creator")) meta_author = trim_str(collect_plain_text(*a));
            if (meta_author.empty()) {
                if (const auto* a2 = mx.value().find_first("initial-creator")) meta_author = trim_str(collect_plain_text(*a2));
            }
        }
    }

    Document doc;
    doc.manifest.id = "urn:folio:sha256:" + Sha256::hex(data, len).substr(0, 16);
    doc.manifest.title = !opts.title.empty() ? opts.title : (!meta_title.empty() ? meta_title : "Imported ODT Document");
    std::string auth = !opts.author.empty() ? opts.author : (!meta_author.empty() ? meta_author : "Folio ODT Importer");
    doc.manifest.authors = {auth};
    doc.manifest.lang = opts.lang;
    doc.manifest.created = opts.created.empty() ? now_utc_iso_odt() : opts.created;
    doc.manifest.origin = "native";
    doc.manifest.generator = "libfolio-odt 1.0";
    doc.manifest.color_space = "srgb";

    std::string body_asset = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/lato/Lato-Regular.ttf"));
    std::string bold_asset = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/lato/Lato-Bold.ttf"));
    std::string ital_asset = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/lato/Lato-Italic.ttf"));
    std::string bi_asset   = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/lato/Lato-BoldItalic.ttf"));
    std::string mono_asset = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{body_asset, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{bold_asset, "Lato", "normal", 700};
    doc.manifest.fonts["f_italic"] = FontDescriptor{ital_asset, "Lato", "italic", 400};
    doc.manifest.fonts["f_bold_italic"] = FontDescriptor{bi_asset, "Lato", "italic", 700};
    doc.manifest.fonts["f_mono"] = FontDescriptor{mono_asset, "DejaVu Sans Mono", "normal", 400};

    doc.semantic.id = "root";
    doc.semantic.type = "doc";

    OdtLayout layout(doc, ss, odt_zip);

    // Extract ALL master-pages (headers, logos, footers, page layouts, next-style-name) from styles.xml
    auto extract_header = [&](const XmlNode* hdr) -> HeaderSpec {
        HeaderSpec hs;
        if (!hdr) return hs;
        hs.present = true;
        if (const auto* fr = hdr->find_first("frame")) {
            if (const auto* im = fr->find_first("image")) {
                std::string ap = layout.embed_odt_image(im->attr("href"));
                if (!ap.empty()) {
                    double lw = parse_length_mm(fr->attr("width")).value_or(28.0);
                    double lh = parse_length_mm(fr->attr("height")).value_or(10.0);
                    hs.logo = HeaderLogo{ap, std::min(lw, 55.0), std::min(lh, 22.0)};
                }
            }
        }
        std::string ht = trim_str(normalize_whitespace(collect_plain_text(*hdr)));
        hs.left_text = layout.metrics.sanitize_for_font("f_bold", ht);
        return hs;
    };
    auto extract_footer = [&](const XmlNode* ftr) -> PageFooterSpec {
        PageFooterSpec spec;
        if (!ftr) return spec;
        spec.present = true;
        spec.has_page_number = (ftr->find_first("page-number") != nullptr);
        std::string ft = trim_str(normalize_whitespace(collect_plain_text(*ftr)));
        if (ft.size() >= 4 && ft.substr(ft.size() - 4) == "Page") {
            ft = trim_str(ft.substr(0, ft.size() - 4));
        }
        spec.left_text = layout.metrics.sanitize_for_font("f_body", ft);
        return spec;
    };

    if (styles_xml) {
        if (const auto* ms = styles_xml->find_first("master-styles")) {
            for (const auto& mp_node : ms->children) {
                if (mp_node.is_text || mp_node.tag != "master-page") continue;
                MasterPageSpec mp;
                mp.name = mp_node.attr("name");
                mp.layout_name = mp_node.attr("page-layout-name");
                mp.next_style_name = mp_node.attr("next-style-name");
                mp.header_first = extract_header(mp_node.find_direct("header-first"));
                mp.header = extract_header(mp_node.find_direct("header"));
                mp.footer_first = extract_footer(mp_node.find_direct("footer-first"));
                mp.footer = extract_footer(mp_node.find_direct("footer"));
                if (!mp.name.empty()) {
                    if (layout.default_master_name.empty()) layout.default_master_name = mp.name;
                    layout.master_pages[mp.name] = std::move(mp);
                }
            }
        }
    }

    // Pre-collect page-anchored frames from <office:text>, and detect initial master-page-name
    int max_anchored_page = 1;
    const XmlNode* body = content_xml.value().find_first("text");
    std::string initial_master;
    if (body) {
        for (const auto& ch : body->children) {
            if (ch.is_text) continue;
            if (initial_master.empty() && (ch.tag == "p" || ch.tag == "h" || ch.tag == "table")) {
                ResolvedStyle rs = ss.resolve(ch.attr("style-name"));
                if (!rs.master_page_name.empty()) initial_master = rs.master_page_name;
            }
            if (ch.tag == "frame" && ch.attr("anchor-type") == "page") {
                PageFrameSpec pf;
                pf.node = &ch;
                pf.anchor_page = std::max(1, std::atoi(ch.attr("anchor-page-number", "1").c_str()));
                pf.x_mm = parse_length_mm(ch.attr("x")).value_or(ss.margin_l_mm);
                pf.y_mm = parse_length_mm(ch.attr("y")).value_or(ss.margin_t_mm);
                pf.w_mm = parse_length_mm(ch.attr("width")).value_or(layout.content_w);
                pf.min_h_mm = parse_length_mm(ch.attr("height")).value_or(0.0);
                if (const auto* tb = ch.find_direct("text-box")) {
                    if (auto mh = parse_length_mm(tb->attr("min-height"))) {
                        pf.min_h_mm = std::max(pf.min_h_mm, *mh);
                    }
                }
                ResolvedStyle fst = ss.resolve(ch.attr("style-name"));
                pf.wrap_none = (fst.wrap == "none" || fst.wrap.empty() || pf.w_mm >= layout.content_w * 0.65);
                if (pf.anchor_page > max_anchored_page) max_anchored_page = pf.anchor_page;
                layout.page_frames[pf.anchor_page].push_back(pf);
            }
        }
    }

    layout.new_page(initial_master);
    if (body) {
        layout.process_block_children(*body, 0);
    }
    layout.resolve_toc_links();
    while (layout.cur_page < max_anchored_page) {
        layout.new_page();
    }

    return Result<Document>::success(std::move(doc));
}

Result<Document> import_odt_file(const std::string& path, const OdtOptions& opts) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return Result<Document>::failure("IO_READ", "Failed to open ODT file: " + path);
    }
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    OdtOptions eff = opts;
    if (eff.title.empty()) {
        size_t sl = path.rfind('/');
        std::string base = (sl == std::string::npos) ? path : path.substr(sl + 1);
        size_t dot = base.rfind('.');
        eff.title = (dot == std::string::npos || dot == 0) ? base : base.substr(0, dot);
    }
    return import_odt_bytes(raw.data(), raw.size(), eff);
}

}  // namespace folio
