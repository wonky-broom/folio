// SPDX-License-Identifier: Apache-2.0
// Generates 2 international-script Folio v1.0-rc2 exemplar documents for docs/samples/:
//   1. international_scripts_dossier.folio  (Latin Ext/Vietnamese, Greek, Cyrillic, Arabic RTL glyphs+@ox,oy, Hebrew RTL)
//   2. arabic_rtl_agreement.folio           (Bilingual Arabic RTL + English LTR commercial agreement)

#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/render.hpp"
#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace folio;

static std::vector<uint8_t> read_bytes(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

static std::vector<uint32_t> utf8_to_cp(const std::string& s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3F);
            i += 4;
        } else {
            ++i;
            continue;
        }
        out.push_back(cp);
    }
    return out;
}

// Arabic Presentation Forms-B table: {isolated, final, initial, medial} (0 = none)
struct ArForm {
    uint32_t iso, fin, ini, med;
};

static const std::map<uint32_t, ArForm>& ar_forms() {
    static const std::map<uint32_t, ArForm> k = {
        {0x0621, {0xFE80, 0, 0, 0}},              // HAMZA
        {0x0622, {0xFE81, 0xFE82, 0, 0}},         // ALEF MADDA
        {0x0623, {0xFE83, 0xFE84, 0, 0}},         // ALEF HAMZA ABOVE
        {0x0624, {0xFE85, 0xFE86, 0, 0}},         // WAW HAMZA
        {0x0625, {0xFE87, 0xFE88, 0, 0}},         // ALEF HAMZA BELOW
        {0x0626, {0xFE89, 0xFE8A, 0xFE8B, 0xFE8C}}, // YEH HAMZA
        {0x0627, {0xFE8D, 0xFE8E, 0, 0}},         // ALEF
        {0x0628, {0xFE8F, 0xFE90, 0xFE91, 0xFE92}}, // BEH
        {0x0629, {0xFE93, 0xFE94, 0, 0}},         // TEH MARBUTA
        {0x062A, {0xFE95, 0xFE96, 0xFE97, 0xFE98}}, // TEH
        {0x062B, {0xFE99, 0xFE9A, 0xFE9B, 0xFE9C}}, // THEH
        {0x062C, {0xFE9D, 0xFE9E, 0xFE9F, 0xFEA0}}, // JEEM
        {0x062D, {0xFEA1, 0xFEA2, 0xFEA3, 0xFEA4}}, // HAH
        {0x062E, {0xFEA5, 0xFEA6, 0xFEA7, 0xFEA8}}, // KHAH
        {0x062F, {0xFEA9, 0xFEAA, 0, 0}},         // DAL
        {0x0630, {0xFEAB, 0xFEAC, 0, 0}},         // THAL
        {0x0631, {0xFEAD, 0xFEAE, 0, 0}},         // REH
        {0x0632, {0xFEAF, 0xFEB0, 0, 0}},         // ZAIN
        {0x0633, {0xFEB1, 0xFEB2, 0xFEB3, 0xFEB4}}, // SEEN
        {0x0634, {0xFEB5, 0xFEB6, 0xFEB7, 0xFEB8}}, // SHEEN
        {0x0635, {0xFEB9, 0xFEBA, 0xFEBB, 0xFEBC}}, // SAD
        {0x0636, {0xFEBD, 0xFEBE, 0xFEBF, 0xFEC0}}, // DAD
        {0x0637, {0xFEC1, 0xFEC2, 0xFEC3, 0xFEC4}}, // TAH
        {0x0638, {0xFEC5, 0xFEC6, 0xFEC7, 0xFEC8}}, // ZAH
        {0x0639, {0xFEC9, 0xFECA, 0xFECB, 0xFECC}}, // AIN
        {0x063A, {0xFECD, 0xFECE, 0xFECF, 0xFED0}}, // GHAIN
        {0x0640, {0x0640, 0x0640, 0x0640, 0x0640}}, // TATWEEL
        {0x0641, {0xFED1, 0xFED2, 0xFED3, 0xFED4}}, // FEH
        {0x0642, {0xFED5, 0xFED6, 0xFED7, 0xFED8}}, // QAF
        {0x0643, {0xFED9, 0xFEDA, 0xFEDB, 0xFEDC}}, // KAF
        {0x0644, {0xFEDD, 0xFEDE, 0xFEDF, 0xFEE0}}, // LAM
        {0x0645, {0xFEE1, 0xFEE2, 0xFEE3, 0xFEE4}}, // MEEM
        {0x0646, {0xFEE5, 0xFEE6, 0xFEE7, 0xFEE8}}, // NOON
        {0x0647, {0xFEE9, 0xFEEA, 0xFEEB, 0xFEEC}}, // HEH
        {0x0648, {0xFEED, 0xFEEE, 0, 0}},         // WAW
        {0x0649, {0xFEEF, 0xFEF0, 0, 0}},         // ALEF MAKSURA
        {0x064A, {0xFEF1, 0xFEF2, 0xFEF3, 0xFEF4}}, // YEH
    };
    return k;
}

static bool is_ar_diacritic(uint32_t cp) {
    return (cp >= 0x064B && cp <= 0x0655) || cp == 0x0670;
}

static bool joins_left(uint32_t cp) {
    auto it = ar_forms().find(cp);
    return it != ar_forms().end() && it->second.ini != 0;
}

static bool joins_right(uint32_t cp) {
    auto it = ar_forms().find(cp);
    return it != ar_forms().end() && it->second.fin != 0;
}

struct FontHelper {
    std::vector<uint8_t> bytes;
    stbtt_fontinfo info{};

    bool load(const std::string& path) {
        bytes = read_bytes(path);
        return !bytes.empty() && stbtt_InitFont(&info, bytes.data(), 0) != 0;
    }

    double advance_mm(uint32_t gid, double size_mm) const {
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&info, int(gid), &adv, &lsb);
        float sc = stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(size_mm));
        return double(adv) * double(sc);
    }

    double measure_ltr(const std::string& utf8, double size_mm) const {
        double w = 0.0;
        for (uint32_t cp : utf8_to_cp(utf8)) {
            int gid = stbtt_FindGlyphIndex(&info, int(cp));
            w += advance_mm(static_cast<uint32_t>(gid), size_mm);
        }
        return w;
    }

    // Shape RTL Arabic/Hebrew into visual left-to-right GlyphAdvance list (with @ox,oy for diacritics)
    std::pair<std::vector<GlyphAdvance>, double> shape_rtl(const std::string& utf8, double size_mm) const {
        auto cps = utf8_to_cp(utf8);
        struct ShapedItem {
            uint32_t cp;
            std::vector<uint32_t> marks;
        };
        std::vector<ShapedItem> logical;
        // Collect base chars + attached combining marks
        for (size_t i = 0; i < cps.size(); ++i) {
            if (is_ar_diacritic(cps[i])) {
                if (!logical.empty()) logical.back().marks.push_back(cps[i]);
                continue;
            }
            logical.push_back({cps[i], {}});
        }

        // Apply Arabic contextual joining + Lam-Alef ligatures in logical order
        std::vector<ShapedItem> shaped;
        for (size_t i = 0; i < logical.size(); ++i) {
            uint32_t c = logical[i].cp;
            bool prev_j = (i > 0 && joins_left(logical[i - 1].cp));
            // Lam + Alef ligature check
            if (c == 0x0644 && i + 1 < logical.size()) {
                uint32_t nx = logical[i + 1].cp;
                uint32_t lig = 0;
                if (nx == 0x0622) lig = prev_j ? 0xFEF6 : 0xFEF5;
                else if (nx == 0x0623) lig = prev_j ? 0xFEF8 : 0xFEF7;
                else if (nx == 0x0625) lig = prev_j ? 0xFEFA : 0xFEF9;
                else if (nx == 0x0627) lig = prev_j ? 0xFEFC : 0xFEFB;
                if (lig != 0) {
                    ShapedItem si{lig, logical[i].marks};
                    for (uint32_t m : logical[i + 1].marks) si.marks.push_back(m);
                    shaped.push_back(std::move(si));
                    ++i;
                    continue;
                }
            }
            auto it = ar_forms().find(c);
            if (it != ar_forms().end()) {
                bool next_j = (i + 1 < logical.size() && joins_right(logical[i + 1].cp));
                uint32_t fcp = it->second.iso;
                if (prev_j && next_j && it->second.med) fcp = it->second.med;
                else if (prev_j && it->second.fin) fcp = it->second.fin;
                else if (next_j && it->second.ini) fcp = it->second.ini;
                shaped.push_back({fcp, logical[i].marks});
            } else {
                shaped.push_back(logical[i]);
            }
        }

        // Reverse into visual left-to-right order (preserving any embedded ASCII/digits LTR runs)
        std::reverse(shaped.begin(), shaped.end());
        size_t i = 0;
        while (i < shaped.size()) {
            auto is_ltr_char = [](uint32_t cp) {
                return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '.' || cp == '-';
            };
            if (is_ltr_char(shaped[i].cp)) {
                size_t j = i + 1;
                while (j < shaped.size() && is_ltr_char(shaped[j].cp)) ++j;
                std::reverse(shaped.begin() + static_cast<ptrdiff_t>(i), shaped.begin() + static_cast<ptrdiff_t>(j));
                i = j;
            } else {
                ++i;
            }
        }

        std::vector<GlyphAdvance> out;
        double total_w = 0.0;
        for (const auto& item : shaped) {
            uint32_t gid = static_cast<uint32_t>(stbtt_FindGlyphIndex(&info, int(item.cp)));
            double adv = advance_mm(gid, size_mm);
            // Emit combining marks with @ox,oy pre-draw offsets and 0 advance before moving pen
            for (uint32_t m : item.marks) {
                uint32_t mgid = static_cast<uint32_t>(stbtt_FindGlyphIndex(&info, int(m)));
                GlyphAdvance mga;
                mga.gid = mgid;
                mga.dx = 0.0;
                mga.has_offset = true;
                mga.ox = adv * 0.35;
                mga.oy = (m == 0x0650) ? (size_mm * 0.12) : (-size_mm * 0.18);
                out.push_back(mga);
            }
            GlyphAdvance ga;
            ga.gid = gid;
            ga.dx = adv;
            out.push_back(ga);
            total_w += adv;
        }
        return {out, total_w};
    }
};

static void fill_rect(FpgPage& pg, double x, double y, double w, double h,
                      double r, double g, double b, double a = 1.0) {
    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, a}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
}

static void draw_line(FpgPage& pg, double x1, double y1, double x2, double y2,
                      double lw, double r, double g, double b) {
    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {r, g, b, 1.0}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {lw}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {x1, y1}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {x2, y2}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
}

struct Builder {
    Document& doc;
    FontHelper& f_reg;
    FontHelper& f_bld;
    int next_id = 1;

    std::string nid() { return "n" + std::to_string(next_id++); }

    void add_ltr(FpgPage& pg, const std::string& type, const std::string& text,
                 const std::string& fid, double sz, double x, double y,
                 double r, double g, double b, const std::string& lang = "en-AU",
                 const std::string& dir = "ltr") {
        std::string id = nid();
        SemanticNode sn;
        sn.id = id;
        sn.type = type;
        sn.text = text;
        if (!lang.empty()) sn.lang = lang;
        if (!dir.empty()) sn.dir = dir;
        doc.semantic.children.push_back(sn);
        double w = (fid == "f_bold" ? f_bld : f_reg).measure_ltr(text, sz);
        doc.index.nodes[id].push_back(NodeSpan{1, x, y - sz, std::max(4.0, w), sz * 1.35});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", text, {x, y}, {}});
    }

    void add_rtl_glyphs(FpgPage& pg, const std::string& type, const std::string& logical_utf8,
                        const std::string& fid, double sz, double right_x, double y,
                        double r, double g, double b, const std::string& lang) {
        std::string id = nid();
        SemanticNode sn;
        sn.id = id;
        sn.type = type;
        sn.text = logical_utf8;
        sn.lang = lang;
        sn.dir = "rtl";
        doc.semantic.children.push_back(sn);
        auto [glyphs, w] = (fid == "f_bold" ? f_bld : f_reg).shape_rtl(logical_utf8, sz);
        double start_x = std::max(14.0, right_x - w);
        doc.index.nodes[id].push_back(NodeSpan{1, start_x, y - sz, std::max(4.0, w), sz * 1.35});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Glyphs, 0, "", logical_utf8, {start_x, y}, std::move(glyphs)});
    }

    void add_ltr_2line(FpgPage& pg, const std::string& type, const std::string& l1, const std::string& l2,
                       const std::string& fid, double sz, double x, double y, double dy,
                       double r, double g, double b, const std::string& lang = "en-AU") {
        std::string id = nid();
        SemanticNode sn;
        sn.id = id;
        sn.type = type;
        sn.text = l1 + " " + l2;
        sn.lang = lang;
        sn.dir = "ltr";
        doc.semantic.children.push_back(sn);
        double w = std::max((fid == "f_bold" ? f_bld : f_reg).measure_ltr(l1, sz),
                            (fid == "f_bold" ? f_bld : f_reg).measure_ltr(l2, sz));
        doc.index.nodes[id].push_back(NodeSpan{1, x, y - sz, std::max(4.0, w), dy + sz * 1.35});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", l1 + " ", {x, y}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", l2, {x, y + dy}, {}});
    }

    void add_rtl_2line(FpgPage& pg, const std::string& type, const std::string& l1, const std::string& l2,
                       const std::string& fid, double sz, double right_x, double y, double dy,
                       double r, double g, double b, const std::string& lang = "ar-SA") {
        std::string id = nid();
        SemanticNode sn;
        sn.id = id;
        sn.type = type;
        sn.text = l1 + " " + l2;
        sn.lang = lang;
        sn.dir = "rtl";
        doc.semantic.children.push_back(sn);
        auto [g1, w1] = (fid == "f_bold" ? f_bld : f_reg).shape_rtl(l1, sz);
        auto [g2, w2] = (fid == "f_bold" ? f_bld : f_reg).shape_rtl(l2, sz);
        double sx1 = std::max(110.0, right_x - w1);
        double sx2 = std::max(110.0, right_x - w2);
        double minx = std::min(sx1, sx2);
        doc.index.nodes[id].push_back(NodeSpan{1, minx, y - sz, std::max(4.0, right_x - minx), dy + sz * 1.35});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Glyphs, 0, "", l1 + " ", {sx1, y}, std::move(g1)});
        pg.ops.push_back(FpgOp{FpgOpKind::Glyphs, 0, "", l2, {sx2, y + dy}, std::move(g2)});
    }
};

static void setup_doc(Document& doc, FontHelper& f_reg, FontHelper& f_bld,
                      const std::string& title, const std::string& lang) {
    doc.manifest.folio = kFolioVersion;
    doc.manifest.id = "urn:folio:sample:" + lang;
    doc.manifest.title = title;
    doc.manifest.authors = {"Folio Working Group"};
    doc.manifest.lang = lang;
    doc.manifest.created = "2026-12-31T09:00:00Z";
    doc.manifest.origin = "native";
    doc.manifest.generator = "libfolio 1.0-rc2";
    doc.manifest.color_space = "srgb";
    doc.manifest.font_embedding = "full";
    doc.manifest.status = "approved";
    doc.manifest.revision = "1.0-rc2";
    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 210.0, 297.0, 0.0, std::nullopt});

    auto a_reg = doc.add_asset("ttf", f_reg.bytes);
    auto a_bld = doc.add_asset("ttf", f_bld.bytes);
    doc.manifest.fonts["f_body"] = FontDescriptor{a_reg, "DejaVu Sans", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{a_bld, "DejaVu Sans", "normal", 700};

    doc.semantic.id = "doc_root";
    doc.semantic.type = "doc";
    doc.semantic.dir = "ltr";
    doc.pages.emplace_back();
}

static void save_sign_and_export(Document& doc, const std::string& base_path) {
    auto kp = Ed25519KeyPair::generate();
    if (!kp) {
        std::cerr << "Keygen failed\n";
        std::exit(1);
    }
    Ed25519Signer signer(kp.value());
    auto s = doc.sign(signer, "Folio Working Group <spec@folio-standard.org>", "01-sig", "2026-12-31T09:00:00Z");
    if (!s) {
        std::cerr << "Sign failed: " << s.error().message << "\n";
        std::exit(1);
    }
    std::string folio_path = base_path + ".folio";
    std::string pdf_path = base_path + ".pdf";
    auto sv = doc.save_file(folio_path);
    if (!sv) {
        std::cerr << "Save failed: " << sv.error().message << "\n";
        std::exit(1);
    }
    auto loaded = Document::load_file(folio_path);
    if (!loaded) {
        std::cerr << "Reload failed: " << loaded.error().message << "\n";
        std::exit(1);
    }
    auto rep = loaded.value().validate();
    if (!rep.valid()) {
        std::cerr << "Validation failed for " << folio_path << ":\n";
        for (const auto& iss : rep.issues) {
            std::cerr << "  [" << iss.code << "] " << iss.message << "\n";
        }
        std::exit(1);
    }
    auto pdf = export_pdf(loaded.value(), pdf_path);
    if (!pdf) {
        std::cerr << "PDF export failed: " << pdf.error().message << "\n";
        std::exit(1);
    }
    std::cout << "Generated & validated: " << folio_path << " + " << pdf_path << "\n";
}

int main() {
    FontHelper f_reg, f_bld;
    if (!f_reg.load("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf") ||
        !f_bld.load("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf")) {
        std::cerr << "Failed to load DejaVuSans fonts\n";
        return 1;
    }

    // =========================================================================
    // 1. International Scripts & Multilingual Compliance Dossier
    // =========================================================================
    {
        Document doc;
        setup_doc(doc, f_reg, f_bld, "International Scripts & Multilingual Conformance Dossier", "en-AU");
        auto& pg = doc.pages[0];
        Builder b{doc, f_reg, f_bld};

        // Header Banner
        fill_rect(pg, 0, 0, 210, 34, 0.07, 0.12, 0.22);
        fill_rect(pg, 0, 34, 210, 1.5, 0.16, 0.50, 0.85);
        b.add_ltr(pg, "h1", "International Scripts & Multilingual Dossier", "f_bold", 6.2, 16, 16, 1, 1, 1);
        b.add_ltr(pg, "p", "Folio v1.0-rc2  |  Unicode NFC Parity, BCP 47 lang/dir, Pre-Shaped RTL glyphs + @ox,oy",
                  "f_body", 3.2, 16, 25, 0.78, 0.86, 0.96);

        double y = 45;
        b.add_ltr(pg, "h2", "1. Live Embedded Script Samples (DejaVu Sans Subset)", "f_bold", 4.3, 16, y, 0.07, 0.12, 0.22);
        y += 4;
        draw_line(pg, 16, y, 194, y, 0.35, 0.16, 0.50, 0.85);
        y += 7;

        // Card 1: European Latin Extended + Vietnamese
        fill_rect(pg, 16, y - 4, 178, 22, 0.96, 0.97, 0.99);
        b.add_ltr(pg, "h3", "Latin Extended & Vietnamese (BCP 47: vi-VN / fr-FR / de-DE / cs-CZ, dir: ltr)",
                  "f_bold", 3.1, 20, y + 1, 0.14, 0.36, 0.68);
        b.add_ltr(pg, "p", "Français: Événement · Deutsch: Größe & Überprüfung · Čeština: Příliš žluťoučký kůň",
                  "f_body", 3.3, 20, y + 7.5, 0.12, 0.14, 0.18, "fr-FR");
        b.add_ltr(pg, "p", "Tiếng Việt (NFC): Tiêu chuẩn tài liệu lưu trữ quốc tế với chữ ký số Ed25519.",
                  "f_body", 3.3, 20, y + 13.5, 0.12, 0.14, 0.18, "vi-VN");
        y += 26;

        // Card 2: Greek
        fill_rect(pg, 16, y - 4, 178, 16, 0.96, 0.97, 0.99);
        b.add_ltr(pg, "h3", "Greek (BCP 47: el-GR, dir: ltr)", "f_bold", 3.1, 20, y + 1, 0.14, 0.36, 0.68);
        b.add_ltr(pg, "p", "Πρότυπο Αρχειακών Εγγράφων Folio — Διπλή Στρώση & Κρυπτογραφική Ακεραιότητα.",
                  "f_body", 3.4, 20, y + 8, 0.12, 0.14, 0.18, "el-GR");
        y += 20;

        // Card 3: Cyrillic
        fill_rect(pg, 16, y - 4, 178, 16, 0.96, 0.97, 0.99);
        b.add_ltr(pg, "h3", "Cyrillic (BCP 47: uk-UA, dir: ltr)", "f_bold", 3.1, 20, y + 1, 0.14, 0.36, 0.68);
        b.add_ltr(pg, "p", "Міжнародний стандарт архівних документів Folio — Перевірка SHA-256 та Ed25519.",
                  "f_body", 3.4, 20, y + 8, 0.12, 0.14, 0.18, "uk-UA");
        y += 20;

        // Card 4: Arabic RTL (pre-shaped glyphs + @ox,oy diacritics + logical-order UTF-8)
        fill_rect(pg, 16, y - 4, 178, 22, 0.95, 0.98, 0.96);
        b.add_ltr(pg, "h3", "Arabic RTL (BCP 47: ar-SA, dir: rtl, opcode: glyphs with @ox,oy diacritics)",
                  "f_bold", 3.1, 20, y + 1, 0.08, 0.45, 0.28);
        b.add_rtl_glyphs(pg, "p", "مِعْيَارُ المُسْتَنَدَاتِ الأَرْشِيفِيَّةِ فُولْيُو — التَّحَقُّقُ التَّشْفِيرِيُّ وَالتَّكَافُؤُ النَّصِّيُّ",
                         "f_bold", 4.0, 190, y + 8.5, 0.08, 0.12, 0.10, "ar-SA");
        b.add_rtl_glyphs(pg, "p", "يتم تخزين النص العربي بترتيبه المنطقي في semantic.json مع رسم الحروف المتصلة عبر glyphs.",
                         "f_body", 3.4, 190, y + 14.5, 0.16, 0.22, 0.18, "ar-SA");
        y += 26;

        // Card 5: Hebrew RTL (pre-shaped visual RTL glyphs + logical-order UTF-8)
        fill_rect(pg, 16, y - 4, 178, 17, 0.95, 0.98, 0.96);
        b.add_ltr(pg, "h3", "Hebrew RTL (BCP 47: he-IL, dir: rtl, opcode: glyphs)",
                  "f_bold", 3.1, 20, y + 1, 0.08, 0.45, 0.28);
        b.add_rtl_glyphs(pg, "p", "תקן מסמכי ארכיון פוליו — שכבה כפולה וחתימה קריפטוגרפית מאומתת.",
                         "f_body", 3.7, 190, y + 9, 0.08, 0.12, 0.10, "he-IL");
        y += 23;

        // Section 2: Conformance Matrix Table
        b.add_ltr(pg, "h2", "2. v1.0-rc2 Internationalization Conformance Matrix", "f_bold", 4.3, 16, y, 0.07, 0.12, 0.22);
        y += 4;
        draw_line(pg, 16, y, 194, y, 0.35, 0.16, 0.50, 0.85);
        y += 5;

        SemanticNode tbl;
        tbl.id = b.nid();
        tbl.type = "table";
        struct RowData { std::string c0, c1, c2, c3, c4; };
        std::vector<RowData> rows = {
            {"Script", "BCP 47", "dir", ".fpg Opcode", "v1.0-rc2 Guarantee"},
            {"Latin / Vietnamese", "vi-VN", "ltr", "text", "Unicode NFC (UAX #15) exact parity"},
            {"Greek & Cyrillic", "el-GR / uk-UA", "ltr", "text", "Embedded outline subset + UTF-8"},
            {"Arabic (Shaped)", "ar-SA", "rtl", "glyphs @ox,oy", "Connected GIDs + mark offsets + logical UTF-8"},
            {"Hebrew", "he-IL", "rtl", "glyphs", "Visual RTL GIDs + logical UTF-8"},
            {"CJK / Vertical", "ja-JP / zh-Hans", "ltr", "glyphs", "Option A parity (no spurious line-break space)"}
        };
        double col_x[5] = {16, 52, 79, 93, 122};
        double col_w[5] = {36, 27, 14, 29, 72};
        for (size_t ri = 0; ri < rows.size(); ++ri) {
            bool hdr = (ri == 0);
            double rh = hdr ? 8.0 : 7.5;
            if (hdr) fill_rect(pg, 16, y, 178, rh, 0.12, 0.20, 0.34);
            else if (ri % 2 == 1) fill_rect(pg, 16, y, 178, rh, 0.96, 0.97, 0.99);

            SemanticNode tr;
            tr.id = b.nid();
            tr.type = "tr";
            std::string vals[5] = {rows[ri].c0, rows[ri].c1, rows[ri].c2, rows[ri].c3, rows[ri].c4};
            for (int ci = 0; ci < 5; ++ci) {
                std::string cid = b.nid();
                SemanticNode cell;
                cell.id = cid;
                cell.type = hdr ? "th" : "td";
                cell.text = vals[ci];
                tr.children.push_back(cell);
                doc.index.nodes[cid].push_back(NodeSpan{1, col_x[ci], y, col_w[ci], rh});
                pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, hdr ? "f_bold" : "f_body", "", {2.85}, {}});
                if (hdr) pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1, 1, 1, 1}, {}});
                else pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.14, 0.16, 0.20, 1}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", vals[ci], {col_x[ci] + 1.5, y + 5.2}, {}});
            }
            tbl.children.push_back(std::move(tr));
            draw_line(pg, 16, y + rh, 194, y + rh, 0.15, 0.82, 0.85, 0.90);
            y += rh;
        }
        doc.semantic.children.push_back(std::move(tbl));

        y += 8;
        b.add_ltr_2line(pg, "p",
                        "Verification: Every script block above is bound to a verified semantic node with explicit BCP 47",
                        "language and writing direction metadata, subsetted font outlines, SHA-256 integrity, and Ed25519 signature.",
                        "f_body", 2.9, 16, y, 4.6, 0.30, 0.34, 0.40);

        // Footer artifact
        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.6}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.48, 0.54, 1}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "Folio Document Standard v1.0-rc2 — International Conformance Exemplar (Page 1)", {16, 286}, {}});

        save_sign_and_export(doc, "docs/samples/international_scripts_dossier");
    }

    // =========================================================================
    // 2. Bilingual Arabic RTL / English LTR International Services Agreement
    // =========================================================================
    {
        Document doc;
        setup_doc(doc, f_reg, f_bld, "Bilingual Arabic / English International Services Agreement", "ar-SA");
        auto& pg = doc.pages[0];
        Builder b{doc, f_reg, f_bld};

        // Top Header Banner (Split English Left / Arabic Right)
        fill_rect(pg, 0, 0, 210, 38, 0.08, 0.24, 0.20);
        fill_rect(pg, 0, 38, 210, 1.8, 0.78, 0.62, 0.22);
        b.add_ltr(pg, "h1", "INTERNATIONAL SERVICES AGREEMENT", "f_bold", 4.6, 15, 16, 1, 1, 1, "en-AU", "ltr");
        b.add_ltr(pg, "p", "Ref: INT-2026-088  |  Dual-Layer Bilingual Folio v1.0-rc2", "f_body", 2.9, 15, 24, 0.80, 0.90, 0.86, "en-AU", "ltr");
        b.add_rtl_glyphs(pg, "h1", "اتفاقية الخدمات الدولية", "f_bold", 5.8, 195, 17, 1, 1, 1, "ar-SA");
        b.add_rtl_glyphs(pg, "p", "المرجع: INT-2026-088 — وثيقة ثنائية اللغة موقعة رقميا", "f_body", 3.1, 195, 26, 0.85, 0.94, 0.90, "ar-SA");

        // Column headers
        double y = 48;
        fill_rect(pg, 14, y - 4, 88, 8.5, 0.93, 0.96, 0.95);
        fill_rect(pg, 108, y - 4, 88, 8.5, 0.93, 0.96, 0.95);
        b.add_ltr(pg, "h2", "ENGLISH TEXT (LTR · en-AU)", "f_bold", 3.2, 17, y + 1.5, 0.08, 0.24, 0.20, "en-AU", "ltr");
        b.add_rtl_glyphs(pg, "h2", "النص العربي — من اليمين إلى اليسار", "f_bold", 3.4, 193, y + 1.5, 0.08, 0.24, 0.20, "ar-SA");
        draw_line(pg, 105, y - 4, 105, 232, 0.25, 0.80, 0.84, 0.82);

        y += 12;
        struct Clause {
            std::string en_h, en_1, en_2;
            std::string ar_h, ar_1, ar_2;
        };
        std::vector<Clause> clauses = {
            {
                "1. Scope of Archival Delivery",
                "The Provider shall deliver all final technical",
                "reports as self-contained Folio v1.0 archives.",
                "1. نطاق التسليم الأرشيفي",
                "يلتزم المزود بتسليم جميع التقارير النهائية",
                "كملفات فوليو متكاملة ومكتفية ذاتيا."
            },
            {
                "2. Semantic & Visual Parity",
                "Both English and Arabic clauses share one",
                "verified semantic.json tree with dir metadata.",
                "2. التكافؤ النصي والبصري",
                "تتشارك البنود العربية والإنجليزية في شجرة",
                "دلالية واحدة مع تحديد اتجاه القراءة."
            },
            {
                "3. Cryptographic Integrity",
                "Every archive is sealed with SHA-256 and",
                "signed offline using RFC 8032 Ed25519 keys.",
                "3. السلامة التشفيرية والتوقيع",
                "تُختم كل وثيقة ببصمة SHA-256 وتوقيع",
                "رقمي موثق وفق معيار Ed25519."
            },
            {
                "4. Governing Language",
                "Both language columns carry equal evidentiary",
                "weight when signatures verify with zero errors.",
                "4. اللغة المعتمدة للإثبات",
                "تتمتع النسختان العربية والإنجليزية بحجية",
                "متساوية عند التحقق الكامل من التوقيع."
            }
        };

        for (const auto& cl : clauses) {
            b.add_ltr(pg, "h3", cl.en_h, "f_bold", 3.4, 15, y, 0.08, 0.24, 0.20, "en-AU", "ltr");
            b.add_rtl_glyphs(pg, "h3", cl.ar_h, "f_bold", 3.7, 195, y, 0.08, 0.24, 0.20, "ar-SA");
            y += 6.5;
            b.add_ltr_2line(pg, "p", cl.en_1, cl.en_2, "f_body", 3.0, 15, y, 5.5, 0.16, 0.18, 0.20, "en-AU");
            b.add_rtl_2line(pg, "p", cl.ar_1, cl.ar_2, "f_body", 3.25, 195, y, 5.5, 0.16, 0.18, 0.20, "ar-SA");
            y += 14.5;
            draw_line(pg, 15, y - 3, 100, y - 3, 0.15, 0.88, 0.90, 0.89);
            draw_line(pg, 110, y - 3, 195, y - 3, 0.15, 0.88, 0.90, 0.89);
            y += 4;
        }

        // Signature / Verification Summary Box
        y = 240;
        fill_rect(pg, 14, y, 182, 30, 0.95, 0.98, 0.96);
        draw_line(pg, 14, y, 196, y, 0.5, 0.08, 0.45, 0.28);
        b.add_ltr(pg, "p", "CRYPTOGRAPHIC ATTESTATION: Signed with Ed25519 over canonical integrity.json.",
                  "f_bold", 3.0, 18, y + 9, 0.08, 0.36, 0.22, "en-AU", "ltr");
        b.add_rtl_glyphs(pg, "p", "تصديق تشفيري: موقعة رقميا بمفتاح Ed25519 مع ضمان سلامة كافة الملفات.",
                         "f_bold", 3.3, 192, y + 18, 0.08, 0.36, 0.22, "ar-SA");
        b.add_ltr(pg, "p", "Zero executable code · Self-contained DejaVu Sans outlines · Strict ISO/IEC 21320-1 ZIP",
                  "f_body", 2.7, 18, y + 25.5, 0.32, 0.38, 0.35, "en-AU", "ltr");

        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.6}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.48, 0.52, 1}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "Bilingual RTL/LTR Exemplar — Folio v1.0-rc2 (Page 1)", {15, 286}, {}});

        save_sign_and_export(doc, "docs/samples/arabic_rtl_agreement");
    }

    return 0;
}
