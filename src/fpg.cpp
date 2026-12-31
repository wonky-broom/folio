// SPDX-License-Identifier: Apache-2.0
#include "folio/fpg.hpp"
#include "folio/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace folio {

namespace {

bool parse_double(std::string_view tok, double& out) {
    if (tok.empty()) return false;
    std::string s(tok);
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(out);
}

std::string fmt_num(double v) {
    if (std::fabs(v) < 1e-9) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

bool is_valid_artifact_role(std::string_view role) {
    return role == "header" || role == "footer" || role == "pagenum" ||
           role == "bg" || role == "rule" || role == "watermark";
}

// Tokenize a line respecting a trailing JSON-escaped quoted string "..."
Result<std::vector<std::string>> tokenize_fpg_line(std::string_view line) {
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        if (i >= line.size()) break;
        if (line[i] == '"') {
            // Find matching closing quote (handling escapes)
            size_t start = i++;
            bool closed = false;
            while (i < line.size()) {
                if (line[i] == '\\') {
                    i += 2;
                    continue;
                }
                if (line[i] == '"') {
                    ++i;
                    closed = true;
                    break;
                }
                ++i;
            }
            if (!closed) {
                return Result<std::vector<std::string>>::failure("FPG_STRING", "Unterminated quoted string");
            }
            auto parsed = JsonValue::parse(line.substr(start, i - start));
            if (!parsed || !parsed.value().is_string()) {
                return Result<std::vector<std::string>>::failure("FPG_STRING", "Invalid escaped string literal");
            }
            tokens.push_back(parsed.value().as_string());
        } else {
            size_t start = i;
            while (i < line.size() && line[i] != ' ') ++i;
            tokens.emplace_back(line.substr(start, i - start));
        }
    }
    return Result<std::vector<std::string>>::success(std::move(tokens));
}

}  // namespace

namespace {

// Compose common NFD Latin base + combining diacritic pairs into Unicode NFC
// (e.g. 'e' + U+0301 -> U+00E9 'é') for cross-platform parity comparison.
std::string compose_nfc_common(std::string_view s) {
    struct Pair { char base; uint16_t comb; uint16_t nfc; };
    static constexpr Pair kMap[] = {
        {'A', 0x0300, 0x00C0}, {'A', 0x0301, 0x00C1}, {'A', 0x0302, 0x00C2}, {'A', 0x0303, 0x00C3}, {'A', 0x0308, 0x00C4},
        {'C', 0x0327, 0x00C7}, {'E', 0x0300, 0x00C8}, {'E', 0x0301, 0x00C9}, {'E', 0x0302, 0x00CA}, {'E', 0x0308, 0x00CB},
        {'I', 0x0300, 0x00CC}, {'I', 0x0301, 0x00CD}, {'I', 0x0302, 0x00CE}, {'I', 0x0308, 0x00CF}, {'N', 0x0303, 0x00D1},
        {'O', 0x0300, 0x00D2}, {'O', 0x0301, 0x00D3}, {'O', 0x0302, 0x00D4}, {'O', 0x0303, 0x00D5}, {'O', 0x0308, 0x00D6},
        {'U', 0x0300, 0x00D9}, {'U', 0x0301, 0x00DA}, {'U', 0x0302, 0x00DB}, {'U', 0x0308, 0x00DC},
        {'a', 0x0300, 0x00E0}, {'a', 0x0301, 0x00E1}, {'a', 0x0302, 0x00E2}, {'a', 0x0303, 0x00E3}, {'a', 0x0308, 0x00E4},
        {'c', 0x0327, 0x00E7}, {'e', 0x0300, 0x00E8}, {'e', 0x0301, 0x00E9}, {'e', 0x0302, 0x00EA}, {'e', 0x0308, 0x00EB},
        {'i', 0x0300, 0x00EC}, {'i', 0x0301, 0x00ED}, {'i', 0x0302, 0x00EE}, {'i', 0x0308, 0x00EF}, {'n', 0x0303, 0x00F1},
        {'o', 0x0300, 0x00F2}, {'o', 0x0301, 0x00F3}, {'o', 0x0302, 0x00F4}, {'o', 0x0303, 0x00F5}, {'o', 0x0308, 0x00F6},
        {'u', 0x0300, 0x00F9}, {'u', 0x0301, 0x00FA}, {'u', 0x0302, 0x00FB}, {'u', 0x0308, 0x00FC}, {'y', 0x0308, 0x00FF}
    };
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (i + 2 < s.size() && static_cast<unsigned char>(s[i]) < 0x80 &&
            (static_cast<unsigned char>(s[i + 1]) == 0xCC || static_cast<unsigned char>(s[i + 1]) == 0xCD)) {
            uint16_t comb = uint16_t(((static_cast<unsigned char>(s[i + 1]) & 0x1F) << 6) |
                                     (static_cast<unsigned char>(s[i + 2]) & 0x3F));
            bool matched = false;
            for (const auto& m : kMap) {
                if (m.base == s[i] && m.comb == comb) {
                    out.push_back(static_cast<char>(0xC0 | ((m.nfc >> 6) & 0x1F)));
                    out.push_back(static_cast<char>(0x80 | (m.nfc & 0x3F)));
                    i += 3;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
        }
        out.push_back(s[i++]);
    }
    return out;
}

}  // namespace

std::string normalize_whitespace(std::string_view s) {
    std::string nfc = compose_nfc_common(s);
    std::string out;
    bool in_ws = false;
    for (unsigned char c : nfc) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!out.empty()) in_ws = true;
        } else {
            if (in_ws) {
                out.push_back(' ');
                in_ws = false;
            }
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

Result<FpgPage> FpgPage::parse(std::string_view src) {
    FpgPage page;
    size_t pos = 0;
    int line_no = 0;
    bool saw_header = false;

    while (pos <= src.size()) {
        size_t nl = src.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? src.substr(pos) : src.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        ++line_no;

        if (!saw_header) {
            if (line != "#folio-page 1.0") {
                return Result<FpgPage>::failure("FPG_HEADER", "Line 1 must be '#folio-page 1.0'");
            }
            saw_header = true;
            if (nl == std::string_view::npos) break;
            pos = nl + 1;
            continue;
        }

        if (line.empty() || line.starts_with("//")) {
            if (nl == std::string_view::npos) break;
            pos = nl + 1;
            continue;
        }

        auto toks_res = tokenize_fpg_line(line);
        if (!toks_res) {
            return Result<FpgPage>::failure(
                toks_res.error().code,
                "Line " + std::to_string(line_no) + ": " + toks_res.error().message);
        }
        const auto& t = toks_res.value();
        if (t.empty()) {
            if (nl == std::string_view::npos) break;
            pos = nl + 1;
            continue;
        }

        const std::string& cmd = t[0];
        FpgOp op;
        op.line_number = line_no;

        auto need_nums = [&](size_t count, size_t start_idx = 1) -> bool {
            if (t.size() != start_idx + count) return false;
            op.nums.resize(count);
            for (size_t k = 0; k < count; ++k) {
                if (!parse_double(t[start_idx + k], op.nums[k])) return false;
            }
            return true;
        };

        auto fail = [&](std::string msg) {
            return Result<FpgPage>::failure("FPG_SYNTAX", "Line " + std::to_string(line_no) + ": " + msg);
        };

        if (cmd == "#node") {
            if (t.size() != 2) return fail("#node requires 1 argument");
            op.kind = FpgOpKind::Node;
            op.str_arg = t[1];
        } else if (cmd == "#artifact") {
            if (t.size() != 2 || !is_valid_artifact_role(t[1])) return fail("Invalid #artifact role");
            op.kind = FpgOpKind::Artifact;
            op.str_arg = t[1];
        } else if (cmd == "#layer") {
            if (t.size() != 2 || t[1].empty()) return fail("#layer requires 1 layer name");
            op.kind = FpgOpKind::Layer;
            op.str_arg = t[1];
        } else if (cmd == "save") {
            if (t.size() != 1) return fail("save takes no arguments");
            op.kind = FpgOpKind::Save;
        } else if (cmd == "restore") {
            if (t.size() != 1) return fail("restore takes no arguments");
            op.kind = FpgOpKind::Restore;
        } else if (cmd == "mtx") {
            if (!need_nums(6)) return fail("mtx requires 6 numeric arguments");
            op.kind = FpgOpKind::Mtx;
        } else if (cmd == "alpha") {
            if (!need_nums(1) || op.nums[0] < 0.0 || op.nums[0] > 1.0) return fail("alpha requires value in [0,1]");
            op.kind = FpgOpKind::Alpha;
        } else if (cmd == "fill") {
            if (!need_nums(4)) return fail("fill requires 4 numeric arguments");
            op.kind = FpgOpKind::Fill;
        } else if (cmd == "stroke") {
            if (!need_nums(4)) return fail("stroke requires 4 numeric arguments");
            op.kind = FpgOpKind::Stroke;
        } else if (cmd == "cmyk_fill") {
            if (!need_nums(5)) return fail("cmyk_fill requires 5 numeric arguments");
            op.kind = FpgOpKind::CmykFill;
        } else if (cmd == "cmyk_stroke") {
            if (!need_nums(5)) return fail("cmyk_stroke requires 5 numeric arguments");
            op.kind = FpgOpKind::CmykStroke;
        } else if (cmd == "lw") {
            if (!need_nums(1) || op.nums[0] < 0.0) return fail("lw requires non-negative width");
            op.kind = FpgOpKind::LineWidth;
        } else if (cmd == "cap") {
            if (t.size() != 2 || (t[1] != "butt" && t[1] != "round" && t[1] != "square")) {
                return fail("cap must be butt|round|square");
            }
            op.kind = FpgOpKind::LineCap;
            op.str_arg = t[1];
        } else if (cmd == "join") {
            if (t.size() != 2 || (t[1] != "miter" && t[1] != "round" && t[1] != "bevel")) {
                return fail("join must be miter|round|bevel");
            }
            op.kind = FpgOpKind::LineJoin;
            op.str_arg = t[1];
        } else if (cmd == "dash") {
            op.kind = FpgOpKind::Dash;
            for (size_t k = 1; k < t.size(); ++k) {
                double v = 0;
                if (!parse_double(t[k], v) || v < 0.0) return fail("Invalid dash value");
                op.nums.push_back(v);
            }
        } else if (cmd == "begin") {
            if (t.size() != 1) return fail("begin takes no arguments");
            op.kind = FpgOpKind::BeginPath;
        } else if (cmd == "M") {
            if (!need_nums(2)) return fail("M requires 2 coordinates");
            op.kind = FpgOpKind::MoveTo;
        } else if (cmd == "L") {
            if (!need_nums(2)) return fail("L requires 2 coordinates");
            op.kind = FpgOpKind::LineTo;
        } else if (cmd == "C") {
            if (!need_nums(6)) return fail("C requires 6 coordinates");
            op.kind = FpgOpKind::CurveTo;
        } else if (cmd == "Z") {
            if (t.size() != 1) return fail("Z takes no arguments");
            op.kind = FpgOpKind::ClosePath;
        } else if (cmd == "rect") {
            if (!need_nums(4)) return fail("rect requires x y w h");
            op.kind = FpgOpKind::Rect;
        } else if (cmd == "do_fill") {
            if (t.size() != 1) return fail("do_fill takes no arguments");
            op.kind = FpgOpKind::DoFill;
        } else if (cmd == "do_fill_eo") {
            if (t.size() != 1) return fail("do_fill_eo takes no arguments");
            op.kind = FpgOpKind::DoFillEo;
        } else if (cmd == "do_stroke") {
            if (t.size() != 1) return fail("do_stroke takes no arguments");
            op.kind = FpgOpKind::DoStroke;
        } else if (cmd == "clip") {
            if (t.size() != 1) return fail("clip takes no arguments");
            op.kind = FpgOpKind::Clip;
        } else if (cmd == "font") {
            double sz = 0;
            if (t.size() != 3 || !parse_double(t[2], sz) || sz <= 0.0) {
                return fail("font requires <font_id> <size_mm>");
            }
            op.kind = FpgOpKind::Font;
            op.str_arg = t[1];
            op.nums = {sz};
        } else if (cmd == "text") {
            double x = 0, y = 0;
            if (t.size() != 4 || !parse_double(t[1], x) || !parse_double(t[2], y)) {
                return fail("text requires <x> <y> \"<utf8>\"");
            }
            op.kind = FpgOpKind::Text;
            op.nums = {x, y};
            op.text_arg = t[3];
        } else if (cmd == "glyphs") {
            double x = 0, y = 0;
            if (t.size() != 5 || !parse_double(t[1], x) || !parse_double(t[2], y)) {
                return fail("glyphs requires <x> <y> <gid:dx[,dy],...> \"<utf8>\"");
            }
            op.kind = FpgOpKind::Glyphs;
            op.nums = {x, y};
            op.text_arg = t[4];
            // Parse gid:dx[,dy] list separated by ';' or ','
            std::string_view spec = t[3];
            size_t p = 0;
            while (p < spec.size()) {
                size_t sep = spec.find(';', p);
                if (sep == std::string_view::npos) sep = spec.size();
                std::string_view item = spec.substr(p, sep - p);
                size_t colon = item.find(':');
                if (colon == std::string_view::npos) return fail("Invalid glyph spec (missing ':')");
                GlyphAdvance ga;
                char* endp = nullptr;
                std::string gid_s(item.substr(0, colon));
                unsigned long gid_v = std::strtoul(gid_s.c_str(), &endp, 10);
                if (endp != gid_s.c_str() + gid_s.size()) return fail("Invalid glyph ID");
                ga.gid = static_cast<uint32_t>(gid_v);
                std::string_view adv = item.substr(colon + 1);
                std::string_view off;
                size_t at = adv.find('@');
                if (at != std::string_view::npos) {
                    off = adv.substr(at + 1);
                    adv = adv.substr(0, at);
                    size_t ocomma = off.find(',');
                    if (ocomma == std::string_view::npos ||
                        !parse_double(off.substr(0, ocomma), ga.ox) ||
                        !parse_double(off.substr(ocomma + 1), ga.oy)) {
                        return fail("Invalid glyph @ox,oy offset");
                    }
                    ga.has_offset = true;
                }
                size_t comma = adv.find(',');
                if (comma == std::string_view::npos) {
                    if (!parse_double(adv, ga.dx)) return fail("Invalid glyph dx");
                } else {
                    if (!parse_double(adv.substr(0, comma), ga.dx) ||
                        !parse_double(adv.substr(comma + 1), ga.dy)) {
                        return fail("Invalid glyph dx,dy");
                    }
                    ga.has_dy = true;
                }
                op.glyphs.push_back(ga);
                p = sep + 1;
            }
        } else if (cmd == "img") {
            if (t.size() != 6 || !need_nums(4, 2)) {
                return fail("img requires <asset_path> <x> <y> <w> <h>");
            }
            op.kind = FpgOpKind::Image;
            op.str_arg = t[1];
        } else {
            return fail("Unknown opcode: " + cmd);
        }

        page.ops.push_back(std::move(op));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }

    if (!saw_header) {
        return Result<FpgPage>::failure("FPG_HEADER", "Empty page stream (missing #folio-page 1.0)");
    }
    return Result<FpgPage>::success(std::move(page));
}

std::string FpgPage::serialize() const {
    std::string out = "#folio-page 1.0\n";
    for (const auto& op : ops) {
        switch (op.kind) {
            case FpgOpKind::Node: out += "\n#node " + op.str_arg + "\n"; break;
            case FpgOpKind::Artifact: out += "\n#artifact " + op.str_arg + "\n"; break;
            case FpgOpKind::Layer: out += "#layer " + op.str_arg + "\n"; break;
            case FpgOpKind::Save: out += "save\n"; break;
            case FpgOpKind::Restore: out += "restore\n"; break;
            case FpgOpKind::Mtx:
                out += "mtx " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + " " +
                       fmt_num(op.nums[4]) + " " + fmt_num(op.nums[5]) + "\n";
                break;
            case FpgOpKind::Alpha: out += "alpha " + fmt_num(op.nums[0]) + "\n"; break;
            case FpgOpKind::Fill:
                out += "fill " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + "\n";
                break;
            case FpgOpKind::Stroke:
                out += "stroke " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + "\n";
                break;
            case FpgOpKind::CmykFill:
                out += "cmyk_fill " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + " " + fmt_num(op.nums[4]) + "\n";
                break;
            case FpgOpKind::CmykStroke:
                out += "cmyk_stroke " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + " " + fmt_num(op.nums[4]) + "\n";
                break;
            case FpgOpKind::LineWidth: out += "lw " + fmt_num(op.nums[0]) + "\n"; break;
            case FpgOpKind::LineCap: out += "cap " + op.str_arg + "\n"; break;
            case FpgOpKind::LineJoin: out += "join " + op.str_arg + "\n"; break;
            case FpgOpKind::Dash:
                out += "dash";
                for (double v : op.nums) out += " " + fmt_num(v);
                out += "\n";
                break;
            case FpgOpKind::BeginPath: out += "begin\n"; break;
            case FpgOpKind::MoveTo: out += "M " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + "\n"; break;
            case FpgOpKind::LineTo: out += "L " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + "\n"; break;
            case FpgOpKind::CurveTo:
                out += "C " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + " " +
                       fmt_num(op.nums[4]) + " " + fmt_num(op.nums[5]) + "\n";
                break;
            case FpgOpKind::ClosePath: out += "Z\n"; break;
            case FpgOpKind::Rect:
                out += "rect " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + "\n";
                break;
            case FpgOpKind::DoFill: out += "do_fill\n"; break;
            case FpgOpKind::DoFillEo: out += "do_fill_eo\n"; break;
            case FpgOpKind::DoStroke: out += "do_stroke\n"; break;
            case FpgOpKind::Clip: out += "clip\n"; break;
            case FpgOpKind::Font: out += "font " + op.str_arg + " " + fmt_num(op.nums[0]) + "\n"; break;
            case FpgOpKind::Text:
                out += "text " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       json_escape_string(op.text_arg) + "\n";
                break;
            case FpgOpKind::Glyphs: {
                out += "glyphs " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " ";
                for (size_t i = 0; i < op.glyphs.size(); ++i) {
                    if (i > 0) out += ";";
                    out += std::to_string(op.glyphs[i].gid) + ":" + fmt_num(op.glyphs[i].dx);
                    if (op.glyphs[i].has_dy) out += "," + fmt_num(op.glyphs[i].dy);
                    if (op.glyphs[i].has_offset) {
                        out += "@" + fmt_num(op.glyphs[i].ox) + "," + fmt_num(op.glyphs[i].oy);
                    }
                }
                out += " " + json_escape_string(op.text_arg) + "\n";
                break;
            }
            case FpgOpKind::Image:
                out += "img " + op.str_arg + " " + fmt_num(op.nums[0]) + " " + fmt_num(op.nums[1]) + " " +
                       fmt_num(op.nums[2]) + " " + fmt_num(op.nums[3]) + "\n";
                break;
        }
    }
    return out;
}

FpgAuditResult audit_fpg_page(const FpgPage& page,
                              int page_number,
                              double page_width_mm,
                              double page_height_mm,
                              const Manifest& manifest) {
    struct GState {
        double alpha = 1.0;
        double fill_a = 1.0;
        double font_size_mm = 0.0;
        std::string font_id;
        double scale_y = 1.0;
    };

    FpgAuditResult res;
    std::map<std::string, double> last_text_y;
    std::vector<GState> stack;
    GState st;
    std::string active_node;
    bool in_artifact = false;

    auto loc = [&](const FpgOp& op) {
        return "page " + std::to_string(page_number) + " line " + std::to_string(op.line_number);
    };

    for (const auto& op : page.ops) {
        switch (op.kind) {
            case FpgOpKind::Node:
                active_node = op.str_arg;
                in_artifact = false;
                break;
            case FpgOpKind::Artifact:
                active_node.clear();
                in_artifact = true;
                break;
            case FpgOpKind::Save:
                if (int(stack.size()) >= kMaxGraphicsDepth) {
                    res.issues.push_back({ValidationIssue::Severity::Error, "FPG_STACK",
                                          "Graphics stack exceeds max depth 64 at " + loc(op)});
                } else {
                    stack.push_back(st);
                }
                break;
            case FpgOpKind::Restore:
                if (stack.empty()) {
                    res.issues.push_back({ValidationIssue::Severity::Error, "FPG_STACK",
                                          "Unmatched restore at " + loc(op)});
                } else {
                    st = stack.back();
                    stack.pop_back();
                }
                break;
            case FpgOpKind::Mtx:
                st.scale_y *= std::hypot(op.nums[2], op.nums[3]);
                break;
            case FpgOpKind::Alpha:
                st.alpha = op.nums[0];
                break;
            case FpgOpKind::Fill:
                st.fill_a = op.nums[3];
                break;
            case FpgOpKind::CmykFill:
                st.fill_a = op.nums[4];
                break;
            case FpgOpKind::Font:
                st.font_id = op.str_arg;
                st.font_size_mm = op.nums[0];
                if (manifest.fonts.find(op.str_arg) == manifest.fonts.end()) {
                    res.issues.push_back({ValidationIssue::Severity::Error, "FPG_FONT",
                                          "Unknown font_id '" + op.str_arg + "' at " + loc(op)});
                }
                break;
            case FpgOpKind::DoFill:
            case FpgOpKind::DoFillEo:
            case FpgOpKind::DoStroke:
            case FpgOpKind::Image:
                if (active_node.empty() && !in_artifact) {
                    res.issues.push_back({ValidationIssue::Severity::Error, "FPG_UNBOUND",
                                          "Drawing operation outside #node or #artifact at " + loc(op)});
                }
                break;
            case FpgOpKind::Text:
            case FpgOpKind::Glyphs: {
                if (active_node.empty() && !in_artifact) {
                    res.issues.push_back({ValidationIssue::Severity::Error, "FPG_UNBOUND",
                                          "Text operation outside #node or #artifact at " + loc(op)});
                }
                if (!active_node.empty()) {
                    double eff_alpha = st.alpha * st.fill_a;
                    double eff_font = st.font_size_mm * st.scale_y;
                    double x = op.nums[0], y = op.nums[1];
                    if (eff_alpha < kMinVisibleAlpha) {
                        res.issues.push_back({ValidationIssue::Severity::Error, "HIDDEN_TEXT_ALPHA",
                                              "Hidden-text violation (alpha=" + fmt_num(eff_alpha) +
                                              " < 0.05) on #node " + active_node + " at " + loc(op)});
                    }
                    if (eff_font < kMinVisibleFontMm) {
                        res.issues.push_back({ValidationIssue::Severity::Error, "HIDDEN_TEXT_SIZE",
                                              "Hidden-text violation (font size=" + fmt_num(eff_font) +
                                              "mm < 0.7mm) on #node " + active_node + " at " + loc(op)});
                    }
                    if (x < 0.0 || x > page_width_mm || y < 0.0 || y > page_height_mm) {
                        res.issues.push_back({ValidationIssue::Severity::Error, "HIDDEN_TEXT_BOUNDS",
                                              "Hidden-text violation (origin outside page bounds) on #node " +
                                              active_node + " at " + loc(op)});
                    }
                    // Direct stream-order concatenation (v1.0-rc2 Option A: explicit spaces, zero heuristics)
                    res.node_texts[active_node] += op.text_arg;
                    (void)last_text_y;
                }
                break;
            }
            default:
                break;
        }
    }

    if (!stack.empty()) {
        res.issues.push_back({ValidationIssue::Severity::Error, "FPG_STACK",
                              "Unbalanced save/restore stack at end of page " + std::to_string(page_number)});
    }
    return res;
}

}  // namespace folio
