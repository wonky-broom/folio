// SPDX-License-Identifier: Apache-2.0
// Generates 2 CJK Folio v1.0-rc2 exemplar documents for docs/samples/:
//   1. japanese_vertical_notice.folio  (Japanese ja-JP: horizontal + vertical tategaki glyphs with dy, Option A parity)
//   2. chinese_technical_brief.folio   (Simplified zh-Hans + Traditional zh-Hant technical brief, Option A parity)

#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/render.hpp"
#include "folio/ttf_subset.hpp"
#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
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
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F); i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3F); i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3F); i += 4;
        } else { ++i; continue; }
        out.push_back(cp);
    }
    return out;
}

struct FontMetrics {
    std::vector<uint8_t> bytes;
    stbtt_fontinfo info{};

    bool init(std::vector<uint8_t> data) {
        bytes = std::move(data);
        return !bytes.empty() && stbtt_InitFont(&info, bytes.data(), 0) != 0;
    }

    double measure_mm(const std::string& utf8, double size_mm) const {
        float sc = stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(size_mm));
        double w = 0.0;
        for (uint32_t cp : utf8_to_cp(utf8)) {
            int gid = stbtt_FindGlyphIndex(&info, int(cp));
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&info, gid, &adv, &lsb);
            w += double(adv) * double(sc);
        }
        return w;
    }

    std::vector<GlyphAdvance> vertical_glyphs(const std::string& utf8, double step_y) const {
        std::vector<GlyphAdvance> out;
        for (uint32_t cp : utf8_to_cp(utf8)) {
            int gid = stbtt_FindGlyphIndex(&info, int(cp));
            GlyphAdvance ga;
            ga.gid = static_cast<uint32_t>(gid);
            ga.dx = 0.0;
            ga.dy = step_y;
            ga.has_dy = true;
            out.push_back(ga);
        }
        return out;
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

static void collect_cps(const std::vector<std::string>& strings, std::set<uint32_t>& out) {
    for (uint32_t c = 0x20; c <= 0x7E; ++c) out.insert(c);
    for (const auto& s : strings) {
        for (uint32_t cp : utf8_to_cp(s)) out.insert(cp);
    }
}

struct CjkBuilder {
    Document& doc;
    FontMetrics& fm;
    int next_id = 1;
    std::string nid() { return "n" + std::to_string(next_id++); }

    void add_text(FpgPage& pg, const std::string& type, const std::string& text,
                  double sz, double x, double y, double r, double g, double b,
                  const std::string& lang) {
        std::string id = nid();
        SemanticNode sn;
        sn.id = id;
        sn.type = type;
        sn.text = text;
        sn.lang = lang;
        sn.dir = "ltr";
        doc.semantic.children.push_back(sn);
        double w = fm.measure_mm(text, sz);
        doc.index.nodes[id].push_back(NodeSpan{1, x, y - sz, std::max(4.0, w), sz * 1.35});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", text, {x, y}, {}});
    }

    // Multi-line CJK paragraph: NO trailing spaces needed (Option A direct concatenation!)
    void add_cjk_para(FpgPage& pg, const std::vector<std::string>& lines,
                      double sz, double x, double y, double dy,
                      double r, double g, double b, const std::string& lang) {
        std::string id = nid();
        std::string full;
        double max_w = 4.0;
        for (const auto& ln : lines) {
            full += ln;
            max_w = std::max(max_w, fm.measure_mm(ln, sz));
        }
        SemanticNode sn;
        sn.id = id;
        sn.type = "p";
        sn.text = full;
        sn.lang = lang;
        sn.dir = "ltr";
        doc.semantic.children.push_back(sn);
        doc.index.nodes[id].push_back(NodeSpan{1, x, y - sz, max_w, dy * double(lines.size()) + sz * 0.4});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        for (size_t i = 0; i < lines.size(); ++i) {
            pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", lines[i], {x, y + double(i) * dy}, {}});
        }
    }

    // Vertical Japanese (tategaki) columns from right to left using glyphs dy
    void add_vertical_tategaki(FpgPage& pg, const std::vector<std::string>& cols,
                               double sz, double start_right_x, double top_y,
                               double col_step_x, double char_step_y,
                               double r, double g, double b, const std::string& lang) {
        std::string id = nid();
        std::string full;
        size_t max_chars = 0;
        for (const auto& col : cols) {
            full += col;
            max_chars = std::max(max_chars, utf8_to_cp(col).size());
        }
        SemanticNode sn;
        sn.id = id;
        sn.type = "blockquote";
        sn.text = full;
        sn.lang = lang;
        sn.dir = "ltr";
        doc.semantic.children.push_back(sn);

        double left_x = start_right_x - double(cols.size() - 1) * col_step_x;
        doc.index.nodes[id].push_back(NodeSpan{1, left_x, top_y - sz,
                                               double(cols.size()) * col_step_x + sz,
                                               double(max_chars) * char_step_y + sz});
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, id, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {sz}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        for (size_t ci = 0; ci < cols.size(); ++ci) {
            double cx = start_right_x - double(ci) * col_step_x;
            auto g = fm.vertical_glyphs(cols[ci], char_step_y);
            pg.ops.push_back(FpgOp{FpgOpKind::Glyphs, 0, "", cols[ci], {cx, top_y}, std::move(g)});
        }
    }
};

static void save_sign_and_export(Document& doc, const std::string& base_path) {
    auto kp = Ed25519KeyPair::generate();
    Ed25519Signer signer(kp.value());
    auto s = doc.sign(signer, "Folio Working Group <spec@folio-standard.org>", "01-sig", "2026-12-31T09:50:00Z");
    if (!s) { std::cerr << "Sign failed: " << s.error().message << "\n"; std::exit(1); }
    std::string folio_path = base_path + ".folio";
    std::string pdf_path = base_path + ".pdf";
    auto sv = doc.save_file(folio_path);
    if (!sv) { std::cerr << "Save failed: " << sv.error().message << "\n"; std::exit(1); }
    auto loaded = Document::load_file(folio_path);
    auto rep = loaded.value().validate();
    if (!rep.valid()) {
        std::cerr << "Validation failed for " << folio_path << ":\n";
        for (const auto& iss : rep.issues) std::cerr << "  [" << iss.code << "] " << iss.message << "\n";
        std::exit(1);
    }
    auto pdf = export_pdf(loaded.value(), pdf_path);
    if (!pdf) { std::cerr << "PDF export failed: " << pdf.error().message << "\n"; std::exit(1); }
    std::cout << "Generated & validated: " << folio_path << " + " << pdf_path << "\n";
}

int main() {
    auto raw_jp = read_bytes("build/fonts/NotoSansJP.ttf");
    auto raw_sc = read_bytes("build/fonts/NotoSansSC.ttf");
    if (raw_jp.empty() || raw_sc.empty()) {
        std::cerr << "Missing build/fonts/NotoSansJP.ttf or NotoSansSC.ttf\n";
        return 1;
    }

    // =========================================================================
    // 1. Japanese Horizontal & Vertical (Tategaki) Exemplar (ja-JP)
    // =========================================================================
    {
        std::vector<std::string> jp_h1 = {"Folio v1.0-rc2 日本語アーカイブ文書サンプル"};
        std::vector<std::string> jp_sub = {"横書き・縦書き（glyphs dy）・Option A 厳密テキスト一致・Ed25519 電子署名"};
        std::vector<std::string> jp_s1 = {"1. 横書き段落（改行時に不要な半角スペースを挿入しない Option A 整合性）"};
        std::vector<std::string> jp_p1 = {
            "フォリオ（Folio）は、百年の長期保存と機械可読性を両立するために設計された次世代の",
            "国際アーカイブ文書規格です。全ての描画命令は意味構造（semantic.json）と厳密に結び",
            "付いており、日本語の複数行段落でも改行位置に余分な空白文字が混入しません。"
        };
        std::vector<std::string> jp_s2 = {"2. 縦書き組版サンプル（glyphs 垂直送り dy による右から左への段組）"};
        std::vector<std::string> jp_tate = {
            "百年の時を超えて読める文書規格。",
            "全ての文字は埋め込みフォントで描画され、",
            "改ざん検知と電子署名により真正性を保証。",
            "人間にも人工知能にも明快な二重構造。"
        };
        std::vector<std::string> jp_memo = {
            "【縦書き組版メモ】",
            "右側の縦書き本文は、各文字に",
            "glyphs の垂直送り（dy=4.6mm）",
            "を指定して描画しています。",
            "semantic.json には論理順序の",
            "UTF-8 文字列がそのまま格納され、",
            "検索・コピー・AI 抽出が正確です。"
        };
        std::vector<std::string> jp_s3 = {"3. 日本語文書における v1.0-rc2 適合性一覧"};
        struct Row { std::string c0, c1, c2; };
        std::vector<Row> jp_rows = {
            {"項目", "仕様・方式", "検証結果"},
            {"フォント埋め込み", "Noto Sans JP サブセット（TrueType 輪郭）", "適合（SHA-256 検証済）"},
            {"横書きテキスト整合性", "Option A 直接連結＋Unicode NFC 正規化", "適合（余分な空白ゼロ）"},
            {"縦書き組版（縦組）", "glyphs コマンド（gid:0,dy 垂直送り）", "適合（論理順序 UTF-8）"},
            {"暗号学的完全性", "integrity.json（SHA-256）＋Ed25519 署名", "適合（改ざん検知有効）"}
        };
        std::string jp_footer = "Folio Document Standard v1.0-rc2 — 日本語適合性サンプル（1ページ目）";

        std::vector<std::string> all_str;
        all_str.insert(all_str.end(), jp_h1.begin(), jp_h1.end());
        all_str.insert(all_str.end(), jp_sub.begin(), jp_sub.end());
        all_str.insert(all_str.end(), jp_s1.begin(), jp_s1.end());
        all_str.insert(all_str.end(), jp_p1.begin(), jp_p1.end());
        all_str.insert(all_str.end(), jp_s2.begin(), jp_s2.end());
        all_str.insert(all_str.end(), jp_tate.begin(), jp_tate.end());
        all_str.insert(all_str.end(), jp_memo.begin(), jp_memo.end());
        all_str.insert(all_str.end(), jp_s3.begin(), jp_s3.end());
        for (const auto& r : jp_rows) { all_str.push_back(r.c0); all_str.push_back(r.c1); all_str.push_back(r.c2); }
        all_str.push_back(jp_footer);

        std::set<uint32_t> cps;
        collect_cps(all_str, cps);
        auto sub_jp = subset_truetype_font(raw_jp, cps);
        if (sub_jp.empty()) sub_jp = raw_jp;

        FontMetrics fm;
        if (!fm.init(sub_jp)) { std::cerr << "Failed to init subsetted JP font\n"; return 1; }

        Document doc;
        doc.manifest.folio = kFolioVersion;
        doc.manifest.id = "urn:folio:sample:ja-jp-vertical";
        doc.manifest.title = "Folio v1.0-rc2 日本語アーカイブ文書サンプル (Japanese Horizontal & Vertical)";
        doc.manifest.authors = {"Folio Working Group"};
        doc.manifest.lang = "ja-JP";
        doc.manifest.created = "2026-12-31T09:50:00Z";
        doc.manifest.origin = "native";
        doc.manifest.generator = "libfolio 1.0-rc2";
        doc.manifest.color_space = "srgb";
        doc.manifest.font_embedding = "subset";
        doc.manifest.status = "approved";
        doc.manifest.revision = "1.0-rc2";
        doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 210.0, 297.0, 0.0, std::nullopt});
        auto a_jp = doc.add_asset("ttf", fm.bytes);
        doc.manifest.fonts["f_cjk"] = FontDescriptor{a_jp, "Noto Sans JP", "normal", 400};
        doc.semantic.id = "doc_root";
        doc.semantic.type = "doc";
        doc.semantic.dir = "ltr";
        doc.pages.emplace_back();

        auto& pg = doc.pages[0];
        CjkBuilder b{doc, fm};

        // Indigo / Crimson Japanese Header Banner
        fill_rect(pg, 0, 0, 210, 34, 0.11, 0.15, 0.28);
        fill_rect(pg, 0, 34, 210, 1.8, 0.76, 0.20, 0.24);
        b.add_text(pg, "h1", jp_h1[0], 5.6, 16, 16, 1, 1, 1, "ja-JP");
        b.add_text(pg, "p", jp_sub[0], 3.1, 16, 25, 0.84, 0.88, 0.96, "ja-JP");

        double y = 46;
        b.add_text(pg, "h2", jp_s1[0], 3.8, 16, y, 0.11, 0.15, 0.28, "ja-JP");
        y += 3.5;
        draw_line(pg, 16, y, 194, y, 0.35, 0.76, 0.20, 0.24);
        y += 8;
        b.add_cjk_para(pg, jp_p1, 3.6, 16, y, 6.2, 0.14, 0.16, 0.20, "ja-JP");

        y += 26;
        b.add_text(pg, "h2", jp_s2[0], 3.8, 16, y, 0.11, 0.15, 0.28, "ja-JP");
        y += 3.5;
        draw_line(pg, 16, y, 194, y, 0.35, 0.76, 0.20, 0.24);
        y += 6;

        // Warm Washi Paper Box for Vertical Tategaki
        fill_rect(pg, 16, y, 178, 102, 0.98, 0.97, 0.94);
        draw_line(pg, 16, y, 194, y, 0.25, 0.84, 0.80, 0.74);
        draw_line(pg, 16, y + 102, 194, y + 102, 0.25, 0.84, 0.80, 0.74);
        // Subtle vertical column guide lines
        for (int ci = 0; ci < 4; ++ci) {
            double gx = 162.0 - ci * 14.0 + 7.0;
            draw_line(pg, gx, y + 5, gx, y + 97, 0.15, 0.88, 0.85, 0.80);
        }
        b.add_vertical_tategaki(pg, jp_tate, 4.1, 162.0, y + 11.0, 14.0, 4.6, 0.12, 0.12, 0.14, "ja-JP");

        // Explanatory caption on the left side of the Washi box
        b.add_cjk_para(pg, jp_memo, 3.2, 22, y + 20, 6.4, 0.32, 0.30, 0.28, "ja-JP");

        y += 113;
        b.add_text(pg, "h2", jp_s3[0], 3.8, 16, y, 0.11, 0.15, 0.28, "ja-JP");
        y += 3.5;
        draw_line(pg, 16, y, 194, y, 0.35, 0.76, 0.20, 0.24);
        y += 5;

        SemanticNode tbl;
        tbl.id = b.nid();
        tbl.type = "table";
        double col_x[3] = {16, 62, 136};
        double col_w[3] = {46, 74, 58};
        for (size_t ri = 0; ri < jp_rows.size(); ++ri) {
            bool hdr = (ri == 0);
            double rh = 8.2;
            if (hdr) fill_rect(pg, 16, y, 178, rh, 0.11, 0.15, 0.28);
            else if (ri % 2 == 1) fill_rect(pg, 16, y, 178, rh, 0.96, 0.97, 0.99);
            SemanticNode tr; tr.id = b.nid(); tr.type = "tr";
            std::string vals[3] = {jp_rows[ri].c0, jp_rows[ri].c1, jp_rows[ri].c2};
            for (int ci = 0; ci < 3; ++ci) {
                std::string cid = b.nid();
                SemanticNode cell; cell.id = cid; cell.type = hdr ? "th" : "td"; cell.text = vals[ci]; cell.lang = "ja-JP";
                tr.children.push_back(cell);
                doc.index.nodes[cid].push_back(NodeSpan{1, col_x[ci], y, col_w[ci], rh});
                pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {3.0}, {}});
                if (hdr) pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1, 1, 1, 1}, {}});
                else pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.14, 0.16, 0.20, 1}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", vals[ci], {col_x[ci] + 2.0, y + 5.6}, {}});
            }
            tbl.children.push_back(std::move(tr));
            draw_line(pg, 16, y + rh, 194, y + rh, 0.15, 0.82, 0.85, 0.90);
            y += rh;
        }
        doc.semantic.children.push_back(std::move(tbl));

        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {2.7}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.48, 0.54, 1}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", jp_footer, {16, 286}, {}});

        save_sign_and_export(doc, "docs/samples/japanese_vertical_notice");
    }

    // =========================================================================
    // 2. Chinese Technical Brief (Simplified zh-Hans + Traditional zh-Hant)
    // =========================================================================
    {
        std::vector<std::string> zh_h1 = {"Folio v1.0-rc2 国际档案文档标准技术简报"};
        std::vector<std::string> zh_sub = {"双层语义结构 · 零可执行代码 · Option A 中文无空格一致校验 · Ed25519 数字签名"};
        std::vector<std::string> zh_s1 = {"一、核心架构概述（简体中文 · zh-Hans）"};
        std::vector<std::string> zh_p1 = {
            "Folio 是一种面向百年长期归档与人工智能原生解析的现代固定版式文档标准。文档基于严格的",
            "ISO/IEC 21320-1 ZIP 归档容器，强制将每一条视觉绘制指令与语义树（semantic.json）绑定，",
            "并在 v1.0-rc2 中采用 Option A 显式空格规则，彻底消除了中文多行折行校验中误插空格的问题。"
        };
        std::vector<std::string> zh_s2 = {"二、Folio v1.0-rc2 与传统 PDF 技术特性对比"};
        struct Row4 { std::string c0, c1, c2; };
        std::vector<Row4> zh_rows = {
            {"技术维度", "Folio (.folio) v1.0-rc2", "传统 PDF"},
            {"容器与编码", "严格排序 ZIP + 规范 JSON (RFC 8785)", "二进制交叉引用表 + 增量更新"},
            {"安全攻击面", "零脚本、零外链、严格白名单解析", "支持 JavaScript、宏与外部动作"},
            {"中文文本提取", "强制语义树 + 精确毫米级索引，零乱码", "字形流碎片化，表格结构易丢失"},
            {"密码学签名", "全量 SHA-256 清单 + Ed25519 / Passkey", "字节范围签名，易受覆盖层欺骗"},
            {"字体归档", "内嵌内容寻址 TrueType 子集（Noto Sans SC）", "常见字体缺失或替换导致走版"}
        };
        std::vector<std::string> zh_s3 = {"三、繁體中文摘要（Traditional Chinese · zh-Hant）"};
        std::vector<std::string> zh_p_trad = {
            "本技術簡報同時展示簡體中文（zh-Hans）與繁體中文（zh-Hant）在同一份歸檔文件中的無損共存。",
            "所有嵌入字形均透過 TrueType 子集化自動精簡，確保跨平台列印與離線驗證完全一致，無須任何外部網路連線。"
        };
        std::string zh_footer = "Folio Document Standard v1.0-rc2 — 中文国际标准示例文档（第 1 页）";

        std::vector<std::string> all_str;
        all_str.insert(all_str.end(), zh_h1.begin(), zh_h1.end());
        all_str.insert(all_str.end(), zh_sub.begin(), zh_sub.end());
        all_str.insert(all_str.end(), zh_s1.begin(), zh_s1.end());
        all_str.insert(all_str.end(), zh_p1.begin(), zh_p1.end());
        all_str.insert(all_str.end(), zh_s2.begin(), zh_s2.end());
        for (const auto& r : zh_rows) { all_str.push_back(r.c0); all_str.push_back(r.c1); all_str.push_back(r.c2); }
        all_str.insert(all_str.end(), zh_s3.begin(), zh_s3.end());
        all_str.insert(all_str.end(), zh_p_trad.begin(), zh_p_trad.end());
        all_str.push_back(zh_footer);

        std::set<uint32_t> cps;
        collect_cps(all_str, cps);
        auto sub_sc = subset_truetype_font(raw_sc, cps);
        if (sub_sc.empty()) sub_sc = raw_sc;

        FontMetrics fm;
        if (!fm.init(sub_sc)) { std::cerr << "Failed to init subsetted SC font\n"; return 1; }

        Document doc;
        doc.manifest.folio = kFolioVersion;
        doc.manifest.id = "urn:folio:sample:zh-hans-brief";
        doc.manifest.title = "Folio v1.0-rc2 国际档案文档标准技术简报 (Chinese Technical Brief)";
        doc.manifest.authors = {"Folio Working Group"};
        doc.manifest.lang = "zh-Hans";
        doc.manifest.created = "2026-12-31T09:50:00Z";
        doc.manifest.origin = "native";
        doc.manifest.generator = "libfolio 1.0-rc2";
        doc.manifest.color_space = "srgb";
        doc.manifest.font_embedding = "subset";
        doc.manifest.status = "approved";
        doc.manifest.revision = "1.0-rc2";
        doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 210.0, 297.0, 0.0, std::nullopt});
        auto a_sc = doc.add_asset("ttf", fm.bytes);
        doc.manifest.fonts["f_cjk"] = FontDescriptor{a_sc, "Noto Sans SC", "normal", 400};
        doc.semantic.id = "doc_root";
        doc.semantic.type = "doc";
        doc.semantic.dir = "ltr";
        doc.pages.emplace_back();

        auto& pg = doc.pages[0];
        CjkBuilder b{doc, fm};

        // Deep Red / Gold Header Banner
        fill_rect(pg, 0, 0, 210, 34, 0.48, 0.10, 0.12);
        fill_rect(pg, 0, 34, 210, 1.8, 0.85, 0.66, 0.24);
        b.add_text(pg, "h1", zh_h1[0], 5.8, 16, 16, 1, 1, 1, "zh-Hans");
        b.add_text(pg, "p", zh_sub[0], 3.1, 16, 25, 0.96, 0.88, 0.84, "zh-Hans");

        double y = 48;
        b.add_text(pg, "h2", zh_s1[0], 4.1, 16, y, 0.48, 0.10, 0.12, "zh-Hans");
        y += 3.5;
        draw_line(pg, 16, y, 194, y, 0.35, 0.85, 0.66, 0.24);
        y += 9;
        b.add_cjk_para(pg, zh_p1, 3.6, 16, y, 6.6, 0.14, 0.16, 0.20, "zh-Hans");

        y += 29;
        b.add_text(pg, "h2", zh_s2[0], 4.1, 16, y, 0.48, 0.10, 0.12, "zh-Hans");
        y += 3.5;
        draw_line(pg, 16, y, 194, y, 0.35, 0.85, 0.66, 0.24);
        y += 6;

        SemanticNode tbl;
        tbl.id = b.nid();
        tbl.type = "table";
        double col_x[3] = {16, 52, 128};
        double col_w[3] = {36, 76, 66};
        for (size_t ri = 0; ri < zh_rows.size(); ++ri) {
            bool hdr = (ri == 0);
            double rh = 9.0;
            if (hdr) fill_rect(pg, 16, y, 178, rh, 0.48, 0.10, 0.12);
            else if (ri % 2 == 1) fill_rect(pg, 16, y, 178, rh, 0.99, 0.97, 0.96);
            SemanticNode tr; tr.id = b.nid(); tr.type = "tr";
            std::string vals[3] = {zh_rows[ri].c0, zh_rows[ri].c1, zh_rows[ri].c2};
            for (int ci = 0; ci < 3; ++ci) {
                std::string cid = b.nid();
                SemanticNode cell; cell.id = cid; cell.type = hdr ? "th" : "td"; cell.text = vals[ci]; cell.lang = "zh-Hans";
                tr.children.push_back(cell);
                doc.index.nodes[cid].push_back(NodeSpan{1, col_x[ci], y, col_w[ci], rh});
                pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {3.1}, {}});
                if (hdr) pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1, 1, 1, 1}, {}});
                else pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.14, 0.16, 0.20, 1}, {}});
                pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", vals[ci], {col_x[ci] + 2.0, y + 6.0}, {}});
            }
            tbl.children.push_back(std::move(tr));
            draw_line(pg, 16, y + rh, 194, y + rh, 0.15, 0.88, 0.84, 0.82);
            y += rh;
        }
        doc.semantic.children.push_back(std::move(tbl));

        y += 14;
        fill_rect(pg, 16, y - 4, 178, 34, 0.98, 0.96, 0.92);
        draw_line(pg, 16, y - 4, 194, y - 4, 0.5, 0.85, 0.66, 0.24);
        b.add_text(pg, "h2", zh_s3[0], 3.8, 20, y + 4, 0.48, 0.10, 0.12, "zh-Hant");
        b.add_cjk_para(pg, zh_p_trad, 3.4, 20, y + 13, 6.4, 0.18, 0.18, 0.20, "zh-Hant");

        pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "footer", "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_cjk", "", {2.7}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.48, 0.54, 1}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", zh_footer, {16, 286}, {}});

        save_sign_and_export(doc, "docs/samples/chinese_technical_brief");
    }

    return 0;
}
