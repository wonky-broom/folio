// SPDX-License-Identifier: Apache-2.0
#include "folio/math.hpp"

#include "stb_truetype.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

namespace folio {

namespace {

enum class MathKind { Row, Text, Frac, Sqrt, Script, BigOp, Space };

struct MathNode {
    MathKind kind = MathKind::Row;
    std::string text;
    bool is_oint = false;
    double space_em = 0.0;
    std::vector<std::unique_ptr<MathNode>> children;
    std::unique_ptr<MathNode> num, den;       // Frac
    std::unique_ptr<MathNode> base, sub, sup; // Script / BigOp / Sqrt(base)

    // Computed layout box (mm)
    double w = 0, asc = 0, desc = 0;
};

std::string map_latex_symbol(std::string_view cmd) {
    static const std::map<std::string_view, const char*> kSyms = {
        {"alpha", "\xCE\xB1"}, {"beta", "\xCE\xB2"}, {"gamma", "\xCE\xB3"}, {"delta", "\xCE\xB4"},
        {"epsilon", "\xCE\xB5"}, {"zeta", "\xCE\xB6"}, {"eta", "\xCE\xB7"}, {"theta", "\xCE\xB8"},
        {"iota", "\xCE\xB9"}, {"kappa", "\xCE\xBA"}, {"lambda", "\xCE\xBB"}, {"mu", "\xCE\xBC"},
        {"nu", "\xCE\xBD"}, {"xi", "\xCE\xBE"}, {"pi", "\xCF\x80"}, {"rho", "\xCF\x81"},
        {"sigma", "\xCF\x83"}, {"tau", "\xCF\x84"}, {"phi", "\xCF\x86"}, {"chi", "\xCF\x87"},
        {"psi", "\xCF\x88"}, {"omega", "\xCF\x89"},
        {"Gamma", "\xCE\x93"}, {"Delta", "\xCE\x94"}, {"Theta", "\xCE\x98"}, {"Lambda", "\xCE\x9B"},
        {"Pi", "\xCE\xA0"}, {"Sigma", "\xCE\xA3"}, {"Phi", "\xCE\xA6"}, {"Psi", "\xCE\xA8"},
        {"Omega", "\xCE\xA9"},
        {"infty", "\xE2\x88\x9E"}, {"pm", "\xC2\xB1"}, {"mp", "\xE2\x88\x93"},
        {"times", "\xC3\x97"}, {"cdot", "\xC2\xB7"}, {"div", "\xC3\xB7"},
        {"leq", "\xE2\x89\xA4"}, {"le", "\xE2\x89\xA4"}, {"geq", "\xE2\x89\xA5"}, {"ge", "\xE2\x89\xA5"},
        {"neq", "\xE2\x89\xA0"}, {"ne", "\xE2\x89\xA0"}, {"approx", "\xE2\x89\x88"},
        {"equiv", "\xE2\x89\xA1"}, {"sim", "\xE2\x88\xBC"}, {"propto", "\xE2\x88\x9D"},
        {"partial", "\xE2\x88\x82"}, {"nabla", "\xE2\x88\x87"},
        {"to", "\xE2\x86\x92"}, {"rightarrow", "\xE2\x86\x92"}, {"leftarrow", "\xE2\x86\x90"},
        {"Rightarrow", "\xE2\x87\x92"}, {"leftrightarrow", "\xE2\x86\x94"},
        {"in", "\xE2\x88\x88"}, {"notin", "\xE2\x88\x89"}, {"subset", "\xE2\x8A\x82"},
        {"forall", "\xE2\x88\x80"}, {"exists", "\xE2\x88\x83"}, {"emptyset", "\xE2\x88\x85"},
        {"dots", "\xE2\x80\xA6"}, {"ldots", "\xE2\x80\xA6"}, {"cdots", "\xE2\x8B\xAF"}
    };
    auto it = kSyms.find(cmd);
    return it != kSyms.end() ? std::string(it->second) : std::string(cmd);
}

class LatexParser {
public:
    explicit LatexParser(std::string_view s) : s_(s) {}

    std::unique_ptr<MathNode> parse() {
        return parse_row(false);
    }

private:
    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    std::unique_ptr<MathNode> parse_row(bool stop_at_brace) {
        auto row = std::make_unique<MathNode>();
        row->kind = MathKind::Row;
        while (pos_ < s_.size()) {
            skip_ws();
            if (pos_ >= s_.size()) break;
            if (stop_at_brace && s_[pos_] == '}') {
                ++pos_;
                break;
            }
            auto atom = parse_scripted();
            if (atom) row->children.push_back(std::move(atom));
        }
        return row;
    }

    std::unique_ptr<MathNode> parse_group_or_atom() {
        skip_ws();
        if (pos_ >= s_.size()) return std::make_unique<MathNode>();
        if (s_[pos_] == '{') {
            ++pos_;
            return parse_row(true);
        }
        return parse_atom();
    }

    std::unique_ptr<MathNode> parse_scripted() {
        auto base = parse_atom();
        if (!base) return nullptr;
        std::unique_ptr<MathNode> sub, sup;
        while (true) {
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '_') {
                ++pos_;
                sub = parse_group_or_atom();
            } else if (pos_ < s_.size() && s_[pos_] == '^') {
                ++pos_;
                sup = parse_group_or_atom();
            } else {
                break;
            }
        }
        if (base->kind == MathKind::BigOp) {
            base->sub = std::move(sub);
            base->sup = std::move(sup);
            return base;
        }
        if (sub || sup) {
            auto sc = std::make_unique<MathNode>();
            sc->kind = MathKind::Script;
            sc->base = std::move(base);
            sc->sub = std::move(sub);
            sc->sup = std::move(sup);
            return sc;
        }
        return base;
    }

    std::unique_ptr<MathNode> parse_atom() {
        skip_ws();
        if (pos_ >= s_.size()) return nullptr;
        char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            return parse_row(true);
        }
        if (c == '}') {
            ++pos_;
            return nullptr;
        }
        if (c == '\\') {
            ++pos_;
            if (pos_ >= s_.size()) return nullptr;
            char nc = s_[pos_];
            if (nc == ',' || nc == ';' || nc == ':' || nc == ' ') {
                ++pos_;
                auto sp = std::make_unique<MathNode>();
                sp->kind = MathKind::Space;
                sp->space_em = (nc == ',') ? 0.20 : 0.35;
                return sp;
            }
            if (!std::isalpha(static_cast<unsigned char>(nc))) {
                ++pos_;
                auto tn = std::make_unique<MathNode>();
                tn->kind = MathKind::Text;
                tn->text.assign(1, nc);
                return tn;
            }
            size_t start = pos_;
            while (pos_ < s_.size() && std::isalpha(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            std::string_view cmd = s_.substr(start, pos_ - start);

            if (cmd == "frac") {
                auto fn = std::make_unique<MathNode>();
                fn->kind = MathKind::Frac;
                fn->num = parse_group_or_atom();
                fn->den = parse_group_or_atom();
                return fn;
            }
            if (cmd == "sqrt") {
                auto sn = std::make_unique<MathNode>();
                sn->kind = MathKind::Sqrt;
                sn->base = parse_group_or_atom();
                return sn;
            }
            if (cmd == "int" || cmd == "oint" || cmd == "sum" || cmd == "prod") {
                auto bo = std::make_unique<MathNode>();
                bo->kind = MathKind::BigOp;
                if (cmd == "int") bo->text = "\xE2\x88\xAB";        // ∫
                else if (cmd == "oint") { bo->text = "\xE2\x88\xAB"; bo->is_oint = true; }  // ∫ + vector contour loop
                else if (cmd == "sum") bo->text = "\xE2\x88\x91";   // ∑
                else bo->text = "\xE2\x88\x8F";                     // ∏
                return bo;
            }
            if (cmd == "quad" || cmd == "qquad") {
                auto sp = std::make_unique<MathNode>();
                sp->kind = MathKind::Space;
                sp->space_em = (cmd == "qquad") ? 2.0 : 1.0;
                return sp;
            }
            if (cmd == "left" || cmd == "right") {
                return parse_atom();
            }
            auto tn = std::make_unique<MathNode>();
            tn->kind = MathKind::Text;
            tn->text = map_latex_symbol(cmd);
            return tn;
        }

        // Plain character or operator
        ++pos_;
        auto tn = std::make_unique<MathNode>();
        tn->kind = MathKind::Text;
        if (c == '-') {
            tn->text = "\xE2\x88\x92";  // Unicode minus −
        } else if (c == '=' || c == '+') {
            tn->text = std::string(" ") + c + " ";
        } else {
            tn->text.assign(1, c);
        }
        return tn;
    }

    std::string_view s_;
    size_t pos_ = 0;
};

bool next_utf8(std::string_view s, size_t& pos, uint32_t& cp) {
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

struct MathMeasurer {
    stbtt_fontinfo fi{};
    bool valid = false;

    void init(const Document& doc, const std::string& font_id) {
        auto fit = doc.manifest.fonts.find(font_id);
        if (fit == doc.manifest.fonts.end()) return;
        auto ait = doc.assets.find(fit->second.asset);
        if (ait == doc.assets.end() || ait->second.size() < 16) return;
        if (stbtt_InitFont(&fi, ait->second.data(), 0)) valid = true;
    }

    double measure(std::string_view text, double size_mm) const {
        if (!valid) return double(text.size()) * size_mm * 0.55;
        float scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(size_mm));
        double w = 0.0;
        size_t pos = 0;
        uint32_t cp = 0;
        while (next_utf8(text, pos, cp)) {
            int gid = stbtt_FindGlyphIndex(&fi, int(cp));
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&fi, gid, &adv, &lsb);
            w += double(adv) * double(scale);
        }
        return w;
    }
};

void measure_node(MathNode* n, double size_mm, bool display, const MathMeasurer& m) {
    if (!n) return;
    switch (n->kind) {
        case MathKind::Space:
            n->w = n->space_em * size_mm;
            n->asc = size_mm * 0.75;
            n->desc = size_mm * 0.25;
            break;
        case MathKind::Text:
            n->w = m.measure(n->text, size_mm);
            n->asc = size_mm * 0.78;
            n->desc = size_mm * 0.24;
            break;
        case MathKind::Row: {
            n->w = 0;
            n->asc = size_mm * 0.75;
            n->desc = size_mm * 0.22;
            for (auto& c : n->children) {
                measure_node(c.get(), size_mm, display, m);
                n->w += c->w;
                n->asc = std::max(n->asc, c->asc);
                n->desc = std::max(n->desc, c->desc);
            }
            break;
        }
        case MathKind::Frac: {
            double sub_sz = std::max(0.8, size_mm * (display ? 0.78 : 0.72));
            measure_node(n->num.get(), sub_sz, false, m);
            measure_node(n->den.get(), sub_sz, false, m);
            double axis = size_mm * 0.28;
            double gap = size_mm * 0.14;
            n->w = std::max(n->num->w, n->den->w) + size_mm * 0.35;
            n->asc = axis + gap + n->num->asc + n->num->desc;
            n->desc = std::max(size_mm * 0.25, gap + n->den->asc + n->den->desc - axis);
            break;
        }
        case MathKind::Sqrt: {
            measure_node(n->base.get(), size_mm, display, m);
            double hook_w = size_mm * 0.62;
            double pad_top = size_mm * 0.22;
            n->w = hook_w + n->base->w + size_mm * 0.15;
            n->asc = n->base->asc + pad_top;
            n->desc = n->base->desc;
            break;
        }
        case MathKind::Script: {
            measure_node(n->base.get(), size_mm, display, m);
            double sc_sz = std::max(0.8, size_mm * 0.66);
            double sw = 0.0;
            n->asc = n->base->asc;
            n->desc = n->base->desc;
            if (n->sup) {
                measure_node(n->sup.get(), sc_sz, false, m);
                sw = std::max(sw, n->sup->w);
                n->asc = std::max(n->asc, size_mm * 0.44 + n->sup->asc);
            }
            if (n->sub) {
                measure_node(n->sub.get(), sc_sz, false, m);
                sw = std::max(sw, n->sub->w);
                n->desc = std::max(n->desc, size_mm * 0.26 + n->sub->desc);
            }
            n->w = n->base->w + sw + size_mm * 0.06;
            break;
        }
        case MathKind::BigOp: {
            double op_sz = size_mm * (display ? 1.65 : 1.25);
            double op_w = m.measure(n->text, op_sz);
            double lim_sz = std::max(0.8, size_mm * 0.65);
            double lim_w = 0.0;
            n->asc = op_sz * 0.62;
            n->desc = op_sz * 0.38;
            if (n->sup) {
                measure_node(n->sup.get(), lim_sz, false, m);
                lim_w = std::max(lim_w, n->sup->w);
                n->asc = std::max(n->asc, op_sz * 0.50 + n->sup->asc);
            }
            if (n->sub) {
                measure_node(n->sub.get(), lim_sz, false, m);
                lim_w = std::max(lim_w, n->sub->w);
                n->desc = std::max(n->desc, op_sz * 0.34 + n->sub->desc);
            }
            n->w = op_w + lim_w + size_mm * 0.22;
            break;
        }
    }
}

void emit_node(std::vector<FpgOp>& ops,
               const MathNode* n,
               const std::string& font_id,
               double size_mm,
               bool display,
               double x,
               double baseline_y,
               double r, double g, double b, double a,
               const MathMeasurer& m) {
    if (!n) return;
    switch (n->kind) {
        case MathKind::Space:
            break;
        case MathKind::Text:
            if (!n->text.empty()) {
                ops.push_back(FpgOp{FpgOpKind::Font, 0, font_id, "", {size_mm}, {}});
                ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, a}, {}});
                ops.push_back(FpgOp{FpgOpKind::Text, 0, "", n->text, {x, baseline_y}, {}});
            }
            break;
        case MathKind::Row: {
            double cx = x;
            for (const auto& c : n->children) {
                emit_node(ops, c.get(), font_id, size_mm, display, cx, baseline_y, r, g, b, a, m);
                cx += c->w;
            }
            break;
        }
        case MathKind::Frac: {
            double sub_sz = std::max(0.8, size_mm * (display ? 0.78 : 0.72));
            double axis_y = baseline_y - size_mm * 0.28;
            double gap = size_mm * 0.14;
            double pad = size_mm * 0.175;
            double bar_w = n->w - size_mm * 0.12;
            // Fraction bar
            ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {r, g, b, a}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {std::max(0.18, size_mm * 0.055)}, {}});
            ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {x + 0.06 * size_mm, axis_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x + 0.06 * size_mm + bar_w, axis_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
            // Numerator centered above bar
            double nx = x + (n->w - n->num->w) * 0.5;
            double ny = axis_y - gap - n->num->desc;
            emit_node(ops, n->num.get(), font_id, sub_sz, false, nx, ny, r, g, b, a, m);
            // Denominator centered below bar
            double dx = x + (n->w - n->den->w) * 0.5;
            double dy = axis_y + gap + n->den->asc;
            emit_node(ops, n->den.get(), font_id, sub_sz, false, dx, dy, r, g, b, a, m);
            (void)pad;
            break;
        }
        case MathKind::Sqrt: {
            double hook_w = size_mm * 0.62;
            double top_y = baseline_y - n->asc + size_mm * 0.06;
            double bot_y = baseline_y + n->base->desc * 0.6;
            double mid_y = baseline_y - n->base->asc * 0.35;
            ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {r, g, b, a}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {std::max(0.18, size_mm * 0.055)}, {}});
            ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {x + hook_w * 0.05, mid_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x + hook_w * 0.25, mid_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x + hook_w * 0.48, bot_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x + hook_w * 0.88, top_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x + n->w - size_mm * 0.05, top_y}, {}});
            ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
            emit_node(ops, n->base.get(), font_id, size_mm, display, x + hook_w, baseline_y, r, g, b, a, m);
            break;
        }
        case MathKind::Script: {
            emit_node(ops, n->base.get(), font_id, size_mm, display, x, baseline_y, r, g, b, a, m);
            double sc_sz = std::max(0.8, size_mm * 0.66);
            double sx = x + n->base->w + size_mm * 0.04;
            if (n->sup) {
                emit_node(ops, n->sup.get(), font_id, sc_sz, false, sx, baseline_y - size_mm * 0.44, r, g, b, a, m);
            }
            if (n->sub) {
                emit_node(ops, n->sub.get(), font_id, sc_sz, false, sx, baseline_y + size_mm * 0.26, r, g, b, a, m);
            }
            break;
        }
        case MathKind::BigOp: {
            double op_sz = size_mm * (display ? 1.65 : 1.25);
            double op_w = m.measure(n->text, op_sz);
            double op_y = baseline_y + op_sz * 0.16;
            ops.push_back(FpgOp{FpgOpKind::Font, 0, font_id, "", {op_sz}, {}});
            ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, a}, {}});
            ops.push_back(FpgOp{FpgOpKind::Text, 0, "", n->text, {x, op_y}, {}});
            if (n->is_oint) {
                // Draw clean vector contour circle centered on the integral stem
                double cx = x + op_w * 0.48;
                double cy = baseline_y - op_sz * 0.16;
                double rad = op_sz * 0.22;
                double kr = 0.5522847498 * rad;
                ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {r, g, b, a}, {}});
                ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {std::max(0.18, size_mm * 0.05)}, {}});
                ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {cx + rad, cy}, {}});
                ops.push_back(FpgOp{FpgOpKind::CurveTo, 0, "", "", {cx + rad, cy + kr, cx + kr, cy + rad, cx, cy + rad}, {}});
                ops.push_back(FpgOp{FpgOpKind::CurveTo, 0, "", "", {cx - kr, cy + rad, cx - rad, cy + kr, cx - rad, cy}, {}});
                ops.push_back(FpgOp{FpgOpKind::CurveTo, 0, "", "", {cx - rad, cy - kr, cx - kr, cy - rad, cx, cy - rad}, {}});
                ops.push_back(FpgOp{FpgOpKind::CurveTo, 0, "", "", {cx + kr, cy - rad, cx + rad, cy - kr, cx + rad, cy}, {}});
                ops.push_back(FpgOp{FpgOpKind::ClosePath, 0, "", "", {}, {}});
                ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
            }
            double lim_sz = std::max(0.8, size_mm * 0.65);
            double lx = x + op_w + size_mm * 0.06;
            if (n->sup) {
                emit_node(ops, n->sup.get(), font_id, lim_sz, false, lx, baseline_y - op_sz * 0.44, r, g, b, a, m);
            }
            if (n->sub) {
                emit_node(ops, n->sub.get(), font_id, lim_sz, false, lx, baseline_y + op_sz * 0.30, r, g, b, a, m);
            }
            break;
        }
    }
}

}  // namespace

MathLayoutMetrics render_latex_math(Document& doc,
                                    size_t page_idx,
                                    const std::string& node_id,
                                    const std::string& font_id,
                                    double size_mm,
                                    double x_mm,
                                    double baseline_y_mm,
                                    double r, double g, double b, double a,
                                    std::string_view latex,
                                    bool display_mode) {
    MathLayoutMetrics out{};
    if (page_idx >= doc.pages.size()) return out;

    LatexParser parser(latex);
    auto root = parser.parse();
    if (!root) return out;

    MathMeasurer measurer;
    measurer.init(doc, font_id);
    measure_node(root.get(), size_mm, display_mode, measurer);

    auto& ops = doc.pages[page_idx].ops;
    if (!node_id.empty()) {
        ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
    }
    emit_node(ops, root.get(), font_id, size_mm, display_mode, x_mm, baseline_y_mm, r, g, b, a, measurer);

    out.width_mm = root->w;
    out.ascent_mm = root->asc;
    out.descent_mm = root->desc;
    return out;
}

}  // namespace folio
