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

            // Comments
            if (s_.substr(pos_, 4) == "<!--") {
                size_t end = s_.find("-->", pos_ + 4);
                pos_ = (end == std::string_view::npos) ? s_.size() : (end + 3);
                continue;
            }
            // CDATA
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
            // Processing instruction or DOCTYPE
            if (pos_ + 1 < s_.size() && (s_[pos_ + 1] == '?' || s_[pos_ + 1] == '!')) {
                size_t gt = s_.find('>', pos_ + 2);
                pos_ = (gt == std::string_view::npos) ? s_.size() : (gt + 1);
                continue;
            }
            // Closing tag
            if (pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
                size_t gt = s_.find('>', pos_ + 2);
                pos_ = (gt == std::string_view::npos) ? s_.size() : (gt + 1);
                return;
            }

            // Opening tag
            ++pos_;  // skip '<'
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
// 2. ODF Units, Colors & Style Inheritance
// ============================================================================
std::optional<double> parse_length_mm(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return std::nullopt;
    std::string unit(end);
    while (!unit.empty() && unit.front() == ' ') unit.erase(unit.begin());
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

struct OdfStyle {
    std::string parent;
    std::optional<bool> bold;
    std::optional<bool> italic;
    std::optional<double> font_size_mm;
    std::optional<std::array<double, 3>> color;
    std::optional<std::array<double, 3>> bg_color;
    std::optional<std::string> align;  // left | center | right | justify
    bool break_before_page = false;
    bool mono = false;
};

struct ResolvedStyle {
    bool bold = false;
    bool italic = false;
    bool mono = false;
    double font_size_mm = 3.7;
    std::array<double, 3> color{0.10, 0.11, 0.14};
    std::optional<std::array<double, 3>> bg_color;
    std::string align = "left";
    bool break_before_page = false;
};

class StyleSheet {
public:
    std::map<std::string, OdfStyle> styles;
    double page_w_mm = 210.0;
    double page_h_mm = 297.0;
    double margin_l_mm = 20.0;
    double margin_r_mm = 20.0;
    double margin_t_mm = 20.0;
    double margin_b_mm = 20.0;

    void collect_from(const XmlNode& root) {
        for (const auto& ch : root.children) {
            if (ch.is_text) continue;
            if (ch.tag == "page-layout-properties") {
                if (auto v = parse_length_mm(ch.attr("page-width")); v && *v > 50.0 && *v <= 5000.0) page_w_mm = *v;
                if (auto v = parse_length_mm(ch.attr("page-height")); v && *v > 50.0 && *v <= 5000.0) page_h_mm = *v;
                if (auto v = parse_length_mm(ch.attr("margin-left")); v && *v >= 5.0 && *v < 80.0) margin_l_mm = *v;
                if (auto v = parse_length_mm(ch.attr("margin-right")); v && *v >= 5.0 && *v < 80.0) margin_r_mm = *v;
                if (auto v = parse_length_mm(ch.attr("margin-top")); v && *v >= 5.0 && *v < 80.0) margin_t_mm = *v;
                if (auto v = parse_length_mm(ch.attr("margin-bottom")); v && *v >= 5.0 && *v < 80.0) margin_b_mm = *v;
            } else if (ch.tag == "style") {
                std::string name = ch.attr("name");
                if (!name.empty()) {
                    OdfStyle st;
                    st.parent = ch.attr("parent-style-name");
                    for (const auto& p : ch.children) {
                        if (p.is_text) continue;
                        if (p.tag == "text-properties") {
                            std::string fw = p.attr("font-weight");
                            if (fw == "bold" || fw == "700" || fw == "600" || fw == "800") st.bold = true;
                            else if (fw == "normal" || fw == "400") st.bold = false;
                            std::string fs = p.attr("font-style");
                            if (fs == "italic" || fs == "oblique") st.italic = true;
                            else if (fs == "normal") st.italic = false;
                            if (auto sz = parse_length_mm(p.attr("font-size")); sz && *sz >= 1.5 && *sz <= 24.0) {
                                st.font_size_mm = *sz;
                            }
                            if (auto c = parse_hex_color(p.attr("color"))) st.color = *c;
                            std::string fn = p.attr("font-name");
                            if (fn.find("Mono") != std::string::npos || fn.find("Courier") != std::string::npos) {
                                st.mono = true;
                            }
                        } else if (p.tag == "paragraph-properties" || p.tag == "table-cell-properties") {
                            if (auto bg = parse_hex_color(p.attr("background-color"))) st.bg_color = *bg;
                            std::string al = p.attr("text-align");
                            if (al == "center" || al == "end" || al == "right" || al == "left" || al == "start") {
                                st.align = (al == "end") ? "right" : ((al == "start") ? "left" : al);
                            }
                            if (p.attr("break-before") == "page") st.break_before_page = true;
                        }
                    }
                    styles[name] = std::move(st);
                }
            }
            collect_from(ch);
        }
    }

    ResolvedStyle resolve(const std::string& name, const ResolvedStyle& base = ResolvedStyle{}) const {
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
            if (s->bold) out.bold = *s->bold;
            if (s->italic) out.italic = *s->italic;
            if (s->mono) out.mono = true;
            if (s->font_size_mm) out.font_size_mm = *s->font_size_mm;
            if (s->color) out.color = *s->color;
            if (s->bg_color) out.bg_color = *s->bg_color;
            if (s->align) out.align = *s->align;
            if (s->break_before_page) out.break_before_page = true;
        }
        return out;
    }
};

// ============================================================================
// 3. Font Metrics & Layout Engine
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
    double size_mm = 3.7;
    std::array<double, 3> color{0.10, 0.11, 0.14};
};

struct HeaderLogo {
    std::string asset_path;
    double w_mm = 28.0;
    double h_mm = 10.0;
};

std::string trim_str(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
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
    if (rs.bold) return "f_bold";
    if (rs.italic) return "f_italic";
    return "f_body";
}

void collect_runs_rec(const XmlNode& n, const StyleSheet& ss, const ResolvedStyle& cur,
                      std::vector<InlineRun>& out) {
    if (n.is_text) {
        if (!n.text.empty()) {
            out.push_back(InlineRun{n.text, pick_font_id(cur), cur.font_size_mm, cur.color});
        }
        return;
    }
    if (n.tag == "frame" || n.tag == "annotation" || n.tag == "bookmark-start" || n.tag == "bookmark-end") {
        return;
    }
    if (n.tag == "s") {
        int c = std::max(1, std::atoi(n.attr("c", "1").c_str()));
        out.push_back(InlineRun{std::string(size_t(std::min(c, 8)), ' '), pick_font_id(cur), cur.font_size_mm, cur.color});
        return;
    }
    if (n.tag == "tab" || n.tag == "line-break") {
        out.push_back(InlineRun{" ", pick_font_id(cur), cur.font_size_mm, cur.color});
        return;
    }
    ResolvedStyle next = cur;
    std::string sn = n.attr("style-name");
    if (!sn.empty()) next = ss.resolve(sn, cur);
    if (n.tag == "a") next.color = {0.10, 0.31, 0.72};
    for (const auto& ch : n.children) {
        collect_runs_rec(ch, ss, next, out);
    }
}

std::string runs_to_plain(const std::vector<InlineRun>& runs) {
    std::string out;
    for (const auto& r : runs) out += r.text;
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

struct OdtLayout {
    Document& doc;
    const StyleSheet& ss;
    const ZipArchive& odt_zip;
    FontMetrics metrics;
    std::optional<HeaderLogo> header_logo;
    std::string footer_left;
    std::map<std::string, std::string> img_asset_cache;  // odt href -> folio asset path

    int cur_page = 0;
    double cur_y = 0.0;
    double content_w = 170.0;
    int next_id = 1;

    OdtLayout(Document& d, const StyleSheet& s, const ZipArchive& z) : doc(d), ss(s), odt_zip(z) {
        content_w = std::max(60.0, ss.page_w_mm - ss.margin_l_mm - ss.margin_r_mm);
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

    void new_page() {
        ++cur_page;
        char pbuf[32];
        std::snprintf(pbuf, sizeof(pbuf), "pages/%04d.fpg", cur_page);
        doc.manifest.pages.push_back(PageDescriptor{pbuf, ss.page_w_mm, ss.page_h_mm, 0.0, std::nullopt});
        FpgPage pg;

        // Branded header logo (from ODT header-first / header)
        if (header_logo && !header_logo->asset_path.empty()) {
            double lx = ss.page_w_mm - ss.margin_r_mm - header_logo->w_mm;
            double ly = std::max(6.0, ss.margin_t_mm * 0.35);
            pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Image, 0, header_logo->asset_path, "",
                                   {lx, ly, header_logo->w_mm, header_logo->h_mm}, {}});
        }

        // Running footer (left title + right Page N)
        double fy = ss.page_h_mm - std::max(8.0, ss.margin_b_mm * 0.45);
        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.7}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.42, 0.45, 0.50, 1.0}, {}});
        if (!footer_left.empty()) {
            pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", footer_left, {ss.margin_l_mm, fy}, {}});
        }
        std::string pnum = "Page " + std::to_string(cur_page);
        double pw = metrics.measure_mm("f_body", 2.7, pnum);
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", pnum, {ss.page_w_mm - ss.margin_r_mm - pw, fy}, {}});

        doc.pages.push_back(std::move(pg));
        cur_y = std::max(ss.margin_t_mm, header_logo ? (std::max(6.0, ss.margin_t_mm * 0.35) + header_logo->h_mm + 5.0) : ss.margin_t_mm);
    }

    void ensure_space(double h_mm) {
        if (doc.pages.empty() || cur_y + h_mm > ss.page_h_mm - ss.margin_b_mm) {
            new_page();
        }
    }

    void draw_image_node(const std::string& href, double w_mm, double h_mm, const std::string& alt) {
        int iw = 0, ih = 0;
        std::string ap = embed_odt_image(href, &iw, &ih);
        if (ap.empty()) return;
        if (w_mm <= 0.0 && iw > 0) w_mm = double(iw) * (25.4 / 96.0);
        if (h_mm <= 0.0 && ih > 0) h_mm = double(ih) * (25.4 / 96.0);
        if (w_mm <= 0.0) w_mm = 60.0;
        if (h_mm <= 0.0) h_mm = 40.0;
        double max_h = std::max(40.0, ss.page_h_mm - ss.margin_t_mm - ss.margin_b_mm - 12.0);
        if (w_mm > content_w) {
            double sc = content_w / w_mm;
            w_mm *= sc;
            h_mm *= sc;
        }
        if (h_mm > max_h) {
            double sc = max_h / h_mm;
            w_mm *= sc;
            h_mm *= sc;
        }
        ensure_space(h_mm + 4.0);
        std::string nid = gen_id();
        SemanticNode fig;
        fig.id = nid;
        fig.type = "figure";
        fig.alt = alt.empty() ? "Embedded image" : alt;
        doc.semantic.children.push_back(std::move(fig));

        double ix = ss.margin_l_mm + (content_w - w_mm) * 0.5;
        auto& pg = doc.pages.back();
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, nid, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Image, 0, ap, "", {ix, cur_y, w_mm, h_mm}, {}});
        doc.index.nodes[nid].push_back(NodeSpan{cur_page, ix, cur_y, w_mm, h_mm});
        cur_y += h_mm + 4.0;
    }

    void draw_runs(const std::string& node_id, const std::vector<InlineRun>& runs,
                   double indent_mm, const std::string& align, double space_after_mm,
                   bool bullet = false) {
        struct Tok {
            std::string text;
            std::string fid;
            double sz;
            std::array<double, 3> col;
            double w;
            bool lead_sp;
        };
        std::vector<Tok> toks;
        bool pending_sp = false;
        double max_sz = 3.6;
        for (const auto& r : runs) {
            double sz = std::clamp(r.size_mm, 2.2, 12.0);
            if (sz > max_sz) max_sz = sz;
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
                toks.push_back(Tok{std::move(w), r.font_id, sz, r.color, wm, pending_sp});
                pending_sp = false;
            }
        }
        if (toks.empty()) return;

        double max_w = std::max(30.0, content_w - indent_mm);
        double sp_w = metrics.measure_mm("f_body", max_sz, " ");
        std::vector<std::vector<Tok>> lines;
        lines.emplace_back();
        double lw = 0.0;
        for (size_t i = 0; i < toks.size(); ) {
            size_t j = i + 1;
            double cw = toks[i].w;
            while (j < toks.size() && !toks[j].lead_sp) { cw += toks[j].w; ++j; }
            double lead = (!lines.back().empty() && toks[i].lead_sp) ? sp_w : 0.0;
            if (!lines.back().empty() && lw + lead + cw > max_w) {
                lines.emplace_back();
                lw = 0.0;
                lead = 0.0;
            }
            for (size_t k = i; k < j; ++k) {
                double tlead = (k == i) ? lead : 0.0;
                if (!lines.back().empty() &&
                    ss.margin_l_mm + indent_mm + lw + tlead + toks[k].w > ss.page_w_mm - 2.0) {
                    lines.emplace_back();
                    lw = 0.0;
                    tlead = 0.0;
                }
                lines.back().push_back(toks[k]);
                lw += tlead + toks[k].w;
            }
            i = j;
        }

        double line_h = max_sz * 1.44;
        ensure_space(line_h);

        if (bullet) {
            auto& pg = doc.pages.back();
            pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.15, 0.15, 0.18, 1.0}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {max_sz}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "•",
                                   {ss.margin_l_mm + std::max(0.0, indent_mm - 4.0), cur_y + max_sz}, {}});
        }

        int sp_page = cur_page;
        double sp_y0 = cur_y, sp_y1 = cur_y;
        auto flush = [&]() {
            if (sp_y1 > sp_y0) {
                doc.index.nodes[node_id].push_back(NodeSpan{sp_page, ss.margin_l_mm + indent_mm, sp_y0, max_w, sp_y1 - sp_y0});
            }
        };

        for (const auto& row : lines) {
            if (cur_y + line_h > ss.page_h_mm - ss.margin_b_mm) {
                flush();
                new_page();
                sp_page = cur_page;
                sp_y0 = cur_y;
                sp_y1 = cur_y;
            }
            // Measure total row width for center/right alignment
            double row_w = 0.0;
            for (size_t ti = 0; ti < row.size(); ++ti) {
                if (ti > 0 && row[ti].lead_sp) row_w += sp_w;
                row_w += row[ti].w;
            }
            double pen_x = ss.margin_l_mm + indent_mm;
            if (align == "center" && row_w < max_w) pen_x += (max_w - row_w) * 0.5;
            else if (align == "right" && row_w < max_w) pen_x += (max_w - row_w);

            auto& pg = doc.pages.back();
            size_t ti = 0;
            while (ti < row.size()) {
                std::string chunk = (ti > 0 && row[ti].lead_sp) ? (" " + row[ti].text) : row[ti].text;
                size_t tj = ti + 1;
                while (tj < row.size() && row[tj].fid == row[ti].fid &&
                       std::fabs(row[tj].sz - row[ti].sz) < 0.05 && row[tj].col == row[ti].col) {
                    if (row[tj].lead_sp) chunk.push_back(' ');
                    chunk += row[tj].text;
                    ++tj;
                }
                double cw = metrics.measure_mm(row[ti].fid, row[ti].sz, chunk);
                double fsz = row[ti].sz;
                if (pen_x + cw > ss.page_w_mm - 2.0 && cw > 0.0) {
                    double avail = std::max(10.0, ss.page_w_mm - 2.0 - pen_x);
                    fsz = std::max(kMinVisibleFontMm + 0.3, fsz * (avail / cw));
                    cw = metrics.measure_mm(row[ti].fid, fsz, chunk);
                }
                pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, row[ti].fid, "", {fsz}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {row[ti].col[0], row[ti].col[1], row[ti].col[2], 1.0}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", chunk, {pen_x, cur_y + max_sz}, {}});
                pen_x += cw;
                ti = tj;
            }
            cur_y += line_h;
            sp_y1 = cur_y;
        }
        flush();
        cur_y += space_after_mm;
    }

    void draw_table(const XmlNode& tbl_node) {
        struct CellData {
            std::string text;
            bool bold = false;
            std::optional<std::array<double, 3>> bg;
        };
        std::vector<std::vector<CellData>> rows;
        size_t max_cols = 0;

        auto collect_rows = [&](const XmlNode& container, auto& self_ref) -> void {
            for (const auto& ch : container.children) {
                if (ch.is_text) continue;
                if (ch.tag == "table-header-rows") {
                    self_ref(ch, self_ref);
                } else if (ch.tag == "table-row") {
                    std::vector<CellData> row;
                    for (const auto& cell : ch.children) {
                        if (cell.is_text || cell.tag != "table-cell") continue;
                        CellData cd;
                        ResolvedStyle cs = ss.resolve(cell.attr("style-name"));
                        cd.bg = cs.bg_color;
                        std::string combined;
                        for (const auto& p : cell.children) {
                            if (p.is_text) continue;
                            if (p.tag == "p" || p.tag == "h") {
                                ResolvedStyle ps = ss.resolve(p.attr("style-name"), cs);
                                if (ps.bold) cd.bold = true;
                                std::string pt = trim_str(normalize_whitespace(collect_plain_text(p)));
                                if (!pt.empty()) {
                                    if (!combined.empty()) combined += " ";
                                    combined += pt;
                                }
                            }
                        }
                        cd.text = combined;
                        row.push_back(std::move(cd));
                    }
                    if (!row.empty()) {
                        if (row.size() > max_cols) max_cols = row.size();
                        rows.push_back(std::move(row));
                    }
                }
            }
        };
        collect_rows(tbl_node, collect_rows);
        if (rows.empty() || max_cols == 0) return;

        double cfont = 3.2;
        double cline_h = cfont * 1.42;
        double pad_x = 1.6, pad_y = 1.4;

        std::vector<double> col_nat(max_cols, 14.0);
        for (const auto& r : rows) {
            for (size_t c = 0; c < r.size(); ++c) {
                const char* fid = r[c].bold ? "f_bold" : "f_body";
                double w = metrics.measure_mm(fid, cfont, r[c].text) + 2.0 * pad_x + 2.0;
                if (w > col_nat[c]) col_nat[c] = w;
            }
        }
        std::vector<double> col_w(max_cols, content_w / double(max_cols));
        double sum_nat = 0.0;
        for (double w : col_nat) sum_nat += w;
        if (sum_nat > 0.0) {
            double min_c = std::min(16.0, content_w / double(max_cols));
            for (size_t c = 0; c < max_cols; ++c) {
                col_w[c] = std::max(min_c, content_w * (col_nat[c] / sum_nat));
            }
            double tot = 0.0;
            for (double w : col_w) tot += w;
            for (double& w : col_w) w *= (content_w / tot);
        }

        auto wrap_cell = [&](const std::string& text, const char* fid, double max_w) {
            std::vector<std::string> out;
            std::istringstream iss(text);
            std::string w, cur;
            while (iss >> w) {
                std::string cand = cur.empty() ? w : (cur + " " + w);
                if (!cur.empty() && metrics.measure_mm(fid, cfont, cand) > max_w) {
                    out.push_back(std::move(cur));
                    cur = w;
                } else {
                    cur = std::move(cand);
                }
            }
            if (!cur.empty()) out.push_back(std::move(cur));
            return out;
        };

        SemanticNode tbl_sem;
        tbl_sem.id = gen_id();
        tbl_sem.type = "table";

        for (size_t ri = 0; ri < rows.size(); ++ri) {
            const auto& r = rows[ri];
            bool is_hdr = (ri == 0 && r[0].bold);
            SemanticNode tr;
            tr.id = gen_id();
            tr.type = "tr";

            std::vector<std::vector<std::string>> wcells(r.size());
            size_t max_lines = 1;
            for (size_t c = 0; c < r.size(); ++c) {
                const char* fid = (r[c].bold || is_hdr) ? "f_bold" : "f_body";
                wcells[c] = wrap_cell(r[c].text, fid, std::max(8.0, col_w[c] - 2.0 * pad_x));
                if (wcells[c].size() > max_lines) max_lines = wcells[c].size();
            }

            double row_h = double(max_lines) * cline_h + 2.0 * pad_y;
            ensure_space(row_h);
            double row_y = cur_y;
            double cx = ss.margin_l_mm;

            for (size_t c = 0; c < r.size(); ++c) {
                auto& pg = doc.pages.back();
                if (r[c].bg) {
                    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {(*r[c].bg)[0], (*r[c].bg)[1], (*r[c].bg)[2], 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {cx, row_y, col_w[c], row_h}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                } else if (is_hdr) {
                    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.93, 0.94, 0.96, 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {cx, row_y, col_w[c], row_h}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
                }

                std::string cid = gen_id();
                SemanticNode cell_sem;
                cell_sem.id = cid;
                cell_sem.type = is_hdr ? "th" : "td";
                cell_sem.text = r[c].text;
                tr.children.push_back(std::move(cell_sem));

                const char* fid = (r[c].bold || is_hdr) ? "f_bold" : "f_body";
                double ty = row_y + pad_y + cfont;
                double max_cw = std::max(8.0, col_w[c] - 2.0 * pad_x);
                for (const auto& ln : wcells[c]) {
                    double w = metrics.measure_mm(fid, cfont, ln);
                    double fsz = (w > max_cw && w > 0.0)
                                     ? std::max(kMinVisibleFontMm + 0.3, cfont * (max_cw / w))
                                     : cfont;
                    pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {fsz}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.11, 0.14, 1.0}, {}});
                    pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", ln, {cx + pad_x, ty}, {}});
                    ty += cline_h;
                }
                doc.index.nodes[cid].push_back(NodeSpan{cur_page, cx, row_y, col_w[c], row_h});
                cx += col_w[c];
            }

            // Subtle row divider
            auto& pg = doc.pages.back();
            pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {0.85, 0.87, 0.90, 1.0}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {0.2}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {ss.margin_l_mm, row_y + row_h}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {ss.margin_l_mm + content_w, row_y + row_h}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});

            cur_y += row_h;
            tbl_sem.children.push_back(std::move(tr));
        }
        doc.semantic.children.push_back(std::move(tbl_sem));
        cur_y += 3.0;
    }

    void process_frame(const XmlNode& frame) {
        double fw = parse_length_mm(frame.attr("width")).value_or(0.0);
        double fh = parse_length_mm(frame.attr("height")).value_or(0.0);
        std::string alt = frame.attr("name");
        for (const auto& ch : frame.children) {
            if (ch.is_text) continue;
            if (ch.tag == "image") {
                std::string href = ch.attr("href");
                if (!href.empty()) draw_image_node(href, fw, fh, alt);
            } else if (ch.tag == "text-box") {
                process_block_children(ch, 0);
            }
        }
    }

    void process_block_children(const XmlNode& container, int list_depth) {
        for (const auto& ch : container.children) {
            if (ch.is_text) continue;
            if (ch.tag == "h" || ch.tag == "p") {
                ResolvedStyle rs = ss.resolve(ch.attr("style-name"));
                if (rs.break_before_page && !doc.pages.empty() && cur_y > ss.margin_t_mm + 5.0) {
                    new_page();
                }
                // Draw any inline/anchored images inside this paragraph first
                for (const auto& sub : ch.children) {
                    if (!sub.is_text && sub.tag == "frame") process_frame(sub);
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
                collect_runs_rec(ch, ss, rs, runs);
                std::string plain = runs_to_plain(runs);
                if (plain.empty()) {
                    cur_y += 2.2;
                    continue;
                }
                std::string nid = gen_id();
                SemanticNode sn;
                sn.id = nid;
                if (ch.tag == "h") {
                    int lvl = std::clamp(std::atoi(ch.attr("outline-level", "1").c_str()), 1, 6);
                    sn.type = "h" + std::to_string(lvl);
                } else {
                    sn.type = (list_depth > 0) ? "item" : "p";
                }
                sn.text = plain;
                doc.semantic.children.push_back(std::move(sn));
                double indent = (list_depth > 0) ? (5.5 * double(list_depth)) : 0.0;
                double after = (ch.tag == "h") ? 2.6 : ((list_depth > 0) ? 1.3 : 2.2);
                draw_runs(nid, runs, indent, rs.align, after, list_depth > 0);
            } else if (ch.tag == "list") {
                for (const auto& li : ch.children) {
                    if (!li.is_text && (li.tag == "list-item" || li.tag == "list-header")) {
                        process_block_children(li, list_depth + 1);
                    }
                }
                if (list_depth == 0) cur_y += 1.5;
            } else if (ch.tag == "table") {
                draw_table(ch);
            } else if (ch.tag == "frame") {
                process_frame(ch);
            } else if (ch.tag == "section") {
                process_block_children(ch, list_depth);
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
    std::string mono_asset = doc.add_asset("ttf", load_sys_font("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{body_asset, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{bold_asset, "Lato", "normal", 700};
    doc.manifest.fonts["f_italic"] = FontDescriptor{ital_asset, "Lato", "italic", 400};
    doc.manifest.fonts["f_mono"] = FontDescriptor{mono_asset, "DejaVu Sans Mono", "normal", 400};

    doc.semantic.id = "root";
    doc.semantic.type = "doc";

    OdtLayout layout(doc, ss, odt_zip);

    // Extract branded header logo and footer text from styles.xml master-styles
    if (styles_xml) {
        if (const auto* ms = styles_xml->find_first("master-styles")) {
            const XmlNode* hdr = ms->find_first("header-first");
            if (!hdr) hdr = ms->find_first("header");
            if (hdr) {
                if (const auto* fr = hdr->find_first("frame")) {
                    if (const auto* im = fr->find_first("image")) {
                        std::string href = im->attr("href");
                        std::string ap = layout.embed_odt_image(href);
                        if (!ap.empty()) {
                            double lw = parse_length_mm(fr->attr("width")).value_or(28.0);
                            double lh = parse_length_mm(fr->attr("height")).value_or(10.0);
                            layout.header_logo = HeaderLogo{ap, std::min(lw, 55.0), std::min(lh, 22.0)};
                        }
                    }
                }
            }
            if (const auto* ftr = ms->find_first("footer")) {
                std::string ft = trim_str(normalize_whitespace(collect_plain_text(*ftr)));
                // Strip trailing "Page" label since we draw "Page N" on the right
                if (ft.size() >= 4 && ft.substr(ft.size() - 4) == "Page") {
                    ft = trim_str(ft.substr(0, ft.size() - 4));
                }
                layout.footer_left = ft;
            }
        }
    }

    layout.new_page();
    if (const auto* body = content_xml.value().find_first("text")) {
        layout.process_block_children(*body, 0);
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
