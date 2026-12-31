// SPDX-License-Identifier: Apache-2.0
// Generates 4 visually rich Folio v1.0 showcase samples directly via libfolio:
//   1. expense_report_dataset.folio  (Landscape A4 297x210mm, vector bar chart, embedded data/expenses_q4.csv)
//   2. print_test_page.folio         (A4 210x297mm, color swatches, 6pt-36pt font ladder, hairline & crop marks)
//   3. print_shop_brochure_dl.folio  (DL 99x210mm 2-page print brochure with embedded PNG graphic & colors)
//   4. promo_flyer_a5.folio          (A5 148x210mm promotional flyer with full-bleed banner, PNG art & callouts)

#include "folio/folio.hpp"
#include "folio/render.hpp"
#include "stb_truetype.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace folio;

static std::vector<uint8_t> read_bytes(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

static void add_std_fonts(Document& doc) {
    auto f_reg = doc.add_asset("ttf", read_bytes("/usr/share/fonts/truetype/lato/Lato-Regular.ttf"));
    auto f_bld = doc.add_asset("ttf", read_bytes("/usr/share/fonts/truetype/lato/Lato-Bold.ttf"));
    auto f_itl = doc.add_asset("ttf", read_bytes("/usr/share/fonts/truetype/lato/Lato-Italic.ttf"));
    auto f_mon = doc.add_asset("ttf", read_bytes("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{f_reg, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{f_bld, "Lato", "normal", 700};
    doc.manifest.fonts["f_italic"] = FontDescriptor{f_itl, "Lato", "italic", 400};
    doc.manifest.fonts["f_mono"] = FontDescriptor{f_mon, "DejaVu Sans Mono", "normal", 400};
}

static void fill_rect(FpgPage& pg, double x, double y, double w, double h,
                      double r, double g, double b, double a = 1.0) {
    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, a}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
}

static void stroke_rect(FpgPage& pg, double x, double y, double w, double h,
                        double lw, double r, double g, double b) {
    pg.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {r, g, b, 1.0}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {lw}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});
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

struct NodeAdder {
    Document& doc;
    int next_id = 1;
    std::string add_text(FpgPage& pg, int page_num, const std::string& type, const std::string& text,
                         const std::string& fid, double size_mm, double x, double y,
                         double r, double g, double b, double box_w = 120.0,
                         std::optional<std::string> data_ref = std::nullopt) {
        std::string nid = "n" + std::to_string(next_id++);
        SemanticNode sn;
        sn.id = nid;
        sn.type = type;
        sn.text = text;
        if (data_ref) sn.data_ref = *data_ref;
        doc.semantic.children.push_back(std::move(sn));
        pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, nid, "", {}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, fid, "", {size_mm}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
        pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", text, {x, y}, {}});
        doc.index.nodes[nid].push_back(NodeSpan{page_num, x, std::max(0.0, y - size_mm), box_w, size_mm * 1.35});
        return nid;
    }
};

static void save_and_export(Document& doc, const std::string& slug, const std::string& out_dir) {
    std::string fpath = out_dir + "/" + slug + ".folio";
    std::string ppath = out_dir + "/" + slug + ".pdf";
    auto st = doc.save_file(fpath);
    if (!st) {
        std::cerr << "FAIL save " << slug << ": " << st.error().message << "\n";
        std::exit(1);
    }
    auto loaded = Document::load_file(fpath);
    if (!loaded) {
        std::cerr << "FAIL load " << slug << ": " << loaded.error().message << "\n";
        std::exit(1);
    }
    auto rep = loaded.value().validate();
    if (!rep.valid()) {
        std::cerr << "INVALID " << slug << ":\n";
        for (const auto& iss : rep.issues) std::cerr << "  [" << iss.code << "] " << iss.message << "\n";
        std::exit(1);
    }
    auto pst = export_pdf(loaded.value(), ppath);
    if (!pst) {
        std::cerr << "FAIL pdf " << slug << ": " << pst.error().message << "\n";
        std::exit(1);
    }
    std::cout << "VALID & EXPORTED " << slug << " (" << loaded.value().pages.size() << " page(s))\n";
}

// 1. Landscape Expense Report with Vector Bar Chart + Embedded data/expenses_q4.csv
static void build_expense_report(const std::string& out_dir) {
    Document doc;
    doc.manifest.id = "urn:folio:sample:expense-report-q4-2026";
    doc.manifest.title = "Q4 FY2026 Department Expense Report & Embedded CSV Dataset";
    doc.manifest.authors = {"Finance & Analytics Pipeline"};
    doc.manifest.created = "2026-12-31T00:00:00Z";
    doc.manifest.generator = "libfolio 1.0";
    add_std_fonts(doc);
    doc.semantic = SemanticNode{"root", "doc", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}};

    // Embed raw CSV dataset inside the signed/hashed archive!
    std::string csv =
        "Department,Oct_AUD,Nov_AUD,Dec_AUD,Q4_Total_AUD,Budget_AUD,Variance_Pct\n"
        "Field Operations,18420.50,19150.00,21340.75,58911.25,60000.00,-1.8\n"
        "Fleet & Fuel,7890.00,8210.40,9105.20,25205.60,24000.00,+5.0\n"
        "Safety & PPE,4120.00,3890.00,4510.00,12520.00,14000.00,-10.6\n"
        "Cloud & Software,5400.00,5400.00,5650.00,16450.00,16500.00,-0.3\n"
        "Training & Certs,2850.00,3100.00,2400.00,8350.00,9000.00,-7.2\n"
        "Marketing & Print,3200.00,4600.00,5120.00,12920.00,12500.00,+3.4\n";
    doc.data_files["data/expenses_q4.csv"] = std::vector<uint8_t>(csv.begin(), csv.end());

    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 297.0, 210.0, 0.0, std::nullopt});
    FpgPage pg;
    NodeAdder na{doc};

    // Header banner
    fill_rect(pg, 0, 0, 297, 26, 0.07, 0.14, 0.28);
    na.add_text(pg, 1, "h1", "Q4 FY2026 Department Expense Report (Landscape + Embedded CSV)", "f_bold", 6.2, 16, 13, 1, 1, 1, 220);
    na.add_text(pg, 1, "p", "Embedded dataset: data/expenses_q4.csv (SHA-256 verified inside archive — zero OCR or scraping needed)", "f_body", 3.2, 16, 20.5, 0.78, 0.86, 0.98, 250, "data/expenses_q4.csv");

    // Left half: Vector Bar Chart
    fill_rect(pg, 16, 33, 128, 122, 0.98, 0.99, 1.0);
    stroke_rect(pg, 16, 33, 128, 122, 0.25, 0.82, 0.86, 0.91);
    na.add_text(pg, 1, "h2", "Q4 Spend by Department (AUD)", "f_bold", 4.3, 21, 41, 0.07, 0.14, 0.28, 110);

    struct Bar { const char* lbl; double val; double r, g, b; const char* val_str; };
    Bar bars[6] = {
        {"Field Ops", 58911.25, 0.10, 0.29, 0.66, "$58.9k"},
        {"Fleet & Fuel", 25205.60, 0.07, 0.52, 0.48, "$25.2k"},
        {"Cloud & SW", 16450.00, 0.38, 0.26, 0.75, "$16.5k"},
        {"Marketing", 12920.00, 0.85, 0.47, 0.04, "$12.9k"},
        {"Safety & PPE", 12520.00, 0.12, 0.60, 0.36, "$12.5k"},
        {"Training", 8350.00, 0.74, 0.18, 0.36, "$8.4k"},
    };
    double chart_x0 = 48.0, chart_w = 78.0, max_v = 60000.0;
    for (int g = 0; g <= 3; ++g) {
        double gx = chart_x0 + chart_w * (double(g) / 3.0);
        draw_line(pg, gx, 48, gx, 144, 0.15, 0.88, 0.90, 0.93);
    }
    for (int i = 0; i < 6; ++i) {
        double by = 52.0 + i * 15.0;
        double bw = chart_w * (bars[i].val / max_v);
        na.add_text(pg, 1, "p", bars[i].lbl, "f_bold", 3.1, 21, by + 5.2, 0.15, 0.20, 0.28, 25);
        fill_rect(pg, chart_x0, by, bw, 8.2, bars[i].r, bars[i].g, bars[i].b);
        na.add_text(pg, 1, "p", bars[i].val_str, "f_mono", 2.8, chart_x0 + bw + 2.0, by + 5.2, 0.12, 0.16, 0.22, 18);
    }

    // Right half: Structured Financial Table linked to data/expenses_q4.csv
    na.add_text(pg, 1, "h2", "Audited Summary Table (data_ref: data/expenses_q4.csv)", "f_bold", 4.3, 152, 41, 0.07, 0.14, 0.28, 130, "data/expenses_q4.csv");
    const char* hdrs[5] = {"Department", "Q4 Actual", "Budget", "Var %", "Status"};
    double col_x[5] = {152, 194, 222, 248, 265};
    double col_w[5] = {42, 28, 26, 17, 16};
    fill_rect(pg, 152, 45, 129, 8, 0.10, 0.29, 0.66);

    SemanticNode tbl;
    tbl.id = "n" + std::to_string(na.next_id++);
    tbl.type = "table";
    tbl.data_ref = "data/expenses_q4.csv";

    auto emit_row = [&](int ri, const char* vals[5], bool is_hdr, bool is_tot) {
        double ry = 45.0 + ri * 9.5;
        if (!is_hdr) {
            if (is_tot) fill_rect(pg, 152, ry, 129, 9.5, 0.90, 0.94, 0.99);
            else if (ri % 2 == 0) fill_rect(pg, 152, ry, 129, 9.5, 0.97, 0.98, 0.99);
            draw_line(pg, 152, ry + 9.5, 281, ry + 9.5, 0.18, 0.84, 0.87, 0.91);
        }
        SemanticNode tr;
        tr.id = "n" + std::to_string(na.next_id++);
        tr.type = "tr";
        for (int c = 0; c < 5; ++c) {
            std::string cid = "n" + std::to_string(na.next_id++);
            SemanticNode cell;
            cell.id = cid;
            cell.type = is_hdr ? "th" : "td";
            cell.text = vals[c];
            tr.children.push_back(std::move(cell));
            pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Font, 0, (is_hdr || is_tot || c == 0) ? "f_bold" : "f_body", "", {3.0}, {}});
            if (is_hdr) pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1, 1, 1, 1}, {}});
            else if (c == 3 && vals[c][0] == '+') pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.72, 0.12, 0.12, 1}, {}});
            else if (c == 3 && vals[c][0] == '-') pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.07, 0.45, 0.25, 1}, {}});
            else pg.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.13, 0.18, 1}, {}});
            pg.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", vals[c], {col_x[c] + 1.5, ry + 6.0}, {}});
            doc.index.nodes[cid].push_back(NodeSpan{1, col_x[c], ry, col_w[c], 9.5});
        }
        tbl.children.push_back(std::move(tr));
    };

    emit_row(0, hdrs, true, false);
    const char* rows[7][5] = {
        {"Field Operations", "$58,911.25", "$60,000", "-1.8%", "Under"},
        {"Fleet & Fuel", "$25,205.60", "$24,000", "+5.0%", "Over"},
        {"Safety & PPE", "$12,520.00", "$14,000", "-10.6%", "Under"},
        {"Cloud & Software", "$16,450.00", "$16,500", "-0.3%", "On Track"},
        {"Training & Certs", "$8,350.00", "$9,000", "-7.2%", "Under"},
        {"Marketing & Print", "$12,920.00", "$12,500", "+3.4%", "Watch"},
        {"TOTAL Q4 FY26", "$134,356.85", "$136,000", "-1.2%", "Under"},
    };
    for (int i = 0; i < 7; ++i) emit_row(i + 1, rows[i], false, i == 6);
    doc.semantic.children.push_back(std::move(tbl));

    // Bottom KPI strip
    fill_rect(pg, 16, 163, 265, 28, 0.94, 0.97, 0.95);
    stroke_rect(pg, 16, 163, 265, 28, 0.25, 0.12, 0.55, 0.34);
    na.add_text(pg, 1, "h3", "Why Embedded Datasets Beat PDF Scraping", "f_bold", 3.8, 22, 172, 0.07, 0.42, 0.24, 150);
    na.add_text(pg, 1, "p", "This .folio embeds the exact raw CSV (data/expenses_q4.csv) hashed alongside the chart and table — agents read exact floats with zero OCR.", "f_body", 3.1, 22, 180, 0.14, 0.20, 0.26, 250);
    na.add_text(pg, 1, "p", "Extract dataset: unzip -p expense_report_dataset.folio data/expenses_q4.csv", "f_mono", 2.8, 22, 186.5, 0.10, 0.29, 0.66, 200);

    doc.pages.push_back(std::move(pg));
    save_and_export(doc, "expense_report_dataset", out_dir);
}

// 2. Print & Typography Calibration Test Sheet (A4 210x297mm)
static void build_print_test_page(const std::string& out_dir) {
    Document doc;
    doc.manifest.id = "urn:folio:sample:print-test-page";
    doc.manifest.title = "Folio v1.0 Print, Color & Typography Calibration Test Page";
    doc.manifest.authors = {"Folio Pre-Press Suite"};
    doc.manifest.created = "2026-12-31T00:00:00Z";
    doc.manifest.generator = "libfolio 1.0";
    add_std_fonts(doc);
    doc.semantic = SemanticNode{"root", "doc", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}};

    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 210.0, 297.0, 0.0, std::nullopt});
    FpgPage pg;
    NodeAdder na{doc};

    // Corner crop / registration marks
    auto reg_mark = [&](double cx, double cy) {
        draw_line(pg, cx - 5, cy, cx + 5, cy, 0.2, 0.1, 0.1, 0.1);
        draw_line(pg, cx, cy - 5, cx, cy + 5, 0.2, 0.1, 0.1, 0.1);
        stroke_rect(pg, cx - 2.2, cy - 2.2, 4.4, 4.4, 0.2, 0.1, 0.1, 0.1);
    };
    reg_mark(10, 10); reg_mark(200, 10); reg_mark(10, 287); reg_mark(200, 287);

    // Header
    fill_rect(pg, 18, 16, 174, 22, 0.09, 0.11, 0.15);
    na.add_text(pg, 1, "h1", "FOLIO PRINT & TYPOGRAPHY TEST PAGE", "f_bold", 6.2, 24, 27, 1, 1, 1, 160);
    na.add_text(pg, 1, "p", "A4 (210 x 297 mm) | sRGB Color Swatches | 6pt-36pt Font Ladder | Vector Hairlines", "f_body", 3.1, 24, 33.5, 0.78, 0.84, 0.92, 160);

    // Color Swatches
    na.add_text(pg, 1, "h2", "1. Primary & Brand Color Swatches", "f_bold", 4.2, 18, 48, 0.1, 0.12, 0.16, 120);
    struct Swatch { const char* name; double r, g, b; };
    Swatch sw[8] = {
        {"Cyan", 0.0, 0.68, 0.93}, {"Magenta", 0.92, 0.0, 0.55}, {"Yellow", 1.0, 0.84, 0.0}, {"Black", 0.08, 0.09, 0.11},
        {"Royal", 0.10, 0.29, 0.66}, {"Emerald", 0.07, 0.54, 0.34}, {"Crimson", 0.80, 0.12, 0.18}, {"Violet", 0.48, 0.10, 0.54},
    };
    for (int i = 0; i < 8; ++i) {
        double sx = 18.0 + i * 22.0;
        fill_rect(pg, sx, 52, 19.5, 16, sw[i].r, sw[i].g, sw[i].b);
        stroke_rect(pg, sx, 52, 19.5, 16, 0.2, 0.75, 0.78, 0.82);
        na.add_text(pg, 1, "p", sw[i].name, "f_bold", 2.5, sx + 1.0, 72, 0.15, 0.18, 0.22, 19);
    }

    // Grayscale Ramp (10% to 100%)
    na.add_text(pg, 1, "h2", "2. Grayscale Density Ramp (10% - 100%)", "f_bold", 4.2, 18, 84, 0.1, 0.12, 0.16, 120);
    for (int i = 1; i <= 10; ++i) {
        double v = 1.0 - double(i) * 0.1;
        double gx = 18.0 + (i - 1) * 17.4;
        fill_rect(pg, gx, 88, 17.4, 11, v, v, v);
        stroke_rect(pg, gx, 88, 17.4, 11, 0.15, 0.7, 0.7, 0.7);
    }

    // Font Size & Color Ladder (6pt to 36pt)
    na.add_text(pg, 1, "h2", "3. Embedded TrueType Font Size & Color Ladder (6pt - 36pt)", "f_bold", 4.2, 18, 112, 0.1, 0.12, 0.16, 160);
    struct FontSample { const char* fid; double pt; double r, g, b; const char* txt; };
    FontSample fs[7] = {
        {"f_body", 6.0, 0.25, 0.28, 0.32, "6pt Lato Regular — Ultra-fine legal footnote & micro-label legibility test (0123456789)."},
        {"f_body", 9.0, 0.10, 0.12, 0.16, "9pt Lato Regular — Standard contract body copy, invoices, and dense multi-column tables."},
        {"f_italic", 11.0, 0.10, 0.29, 0.66, "11pt Lato Italic (Royal Blue) — Callouts, captions, and emphasized technical notes."},
        {"f_mono", 12.0, 0.07, 0.45, 0.25, "12pt DejaVu Sans Mono (Emerald) — SHA-256: 457d33f6... | folio validate"},
        {"f_bold", 16.0, 0.48, 0.10, 0.54, "16pt Lato Bold (Violet) — Section Headings"},
        {"f_bold", 24.0, 0.80, 0.12, 0.18, "24pt Lato Bold (Crimson) — Display Title"},
        {"f_bold", 34.0, 0.08, 0.10, 0.14, "34pt Poster Headline"},
    };
    double fy = 120.0;
    for (int i = 0; i < 7; ++i) {
        double sz_mm = fs[i].pt * (25.4 / 72.0);
        fy += sz_mm * 1.15;
        na.add_text(pg, 1, "p", fs[i].txt, fs[i].fid, sz_mm, 18, fy, fs[i].r, fs[i].g, fs[i].b, 174);
        fy += 3.2;
    }

    // Vector Line Weight Precision Test
    na.add_text(pg, 1, "h2", "4. Vector Line Weight Calibration (0.15 mm to 2.0 mm)", "f_bold", 4.2, 18, 224, 0.1, 0.12, 0.16, 160);
    double lws[6] = {0.15, 0.30, 0.50, 0.80, 1.25, 2.00};
    for (int i = 0; i < 6; ++i) {
        double ly = 232.0 + i * 7.5;
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "%.2f mm", lws[i]);
        na.add_text(pg, 1, "p", lbl, "f_mono", 2.8, 18, ly + 1.0, 0.2, 0.22, 0.26, 20);
        draw_line(pg, 42, ly, 192, ly, lws[i], 0.10, 0.29, 0.66);
    }

    doc.pages.push_back(std::move(pg));
    save_and_export(doc, "print_test_page", out_dir);
}

// 3. DL Print Brochure (99 x 210 mm, 2-Page Double-Sided with Embedded PNG Art)
static void build_dl_brochure(const std::string& out_dir, const std::string& png_path) {
    Document doc;
    doc.manifest.id = "urn:folio:sample:brochure-dl-99x210";
    doc.manifest.title = "EcoShield Commercial Protection — DL Print Brochure (99x210 mm)";
    doc.manifest.authors = {"Marketing & Print Studio"};
    doc.manifest.created = "2026-12-31T00:00:00Z";
    doc.manifest.generator = "libfolio 1.0";
    add_std_fonts(doc);
    std::string art = doc.add_asset("png", read_bytes(png_path));
    doc.semantic = SemanticNode{"root", "doc", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}};

    NodeAdder na{doc};

    // Page 1: Front DL Cover (99 x 210 mm)
    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 99.0, 210.0, 0.0, std::nullopt});
    FpgPage p1;
    fill_rect(p1, 0, 0, 99, 76, 0.06, 0.34, 0.28);
    fill_rect(p1, 0, 76, 99, 4, 0.92, 0.68, 0.10);
    na.add_text(p1, 1, "p", "DL BROCHURE · 99 x 210 MM", "f_mono", 2.6, 10, 14, 0.72, 0.95, 0.88, 80);
    na.add_text(p1, 1, "h1", "EcoShield", "f_bold", 10.5, 10, 32, 1, 1, 1, 80);
    na.add_text(p1, 1, "h2", "Smart Commercial Care", "f_bold", 5.2, 10, 42, 0.98, 0.86, 0.42, 80);
    na.add_text(p1, 1, "p", "Low-impact, audited facility protection", "f_body", 3.2, 10, 54, 0.90, 0.97, 0.95, 80);
    na.add_text(p1, 1, "p", "for offices, clinics & hospitality.", "f_body", 3.2, 10, 59.5, 0.90, 0.97, 0.95, 80);

    // Embedded PNG emblem
    std::string fig_id = "n" + std::to_string(na.next_id++);
    SemanticNode fig; fig.id = fig_id; fig.type = "figure"; fig.alt = "EcoShield geometric brand emblem";
    doc.semantic.children.push_back(std::move(fig));
    p1.ops.push_back(FpgOp{FpgOpKind::Node, 0, fig_id, "", {}, {}});
    p1.ops.push_back(FpgOp{FpgOpKind::Image, 0, art, "", {24.5, 88, 50, 50}, {}});
    doc.index.nodes[fig_id].push_back(NodeSpan{1, 24.5, 88, 50, 50});

    fill_rect(p1, 10, 146, 79, 42, 0.95, 0.97, 0.96);
    stroke_rect(p1, 10, 146, 79, 42, 0.3, 0.06, 0.34, 0.28);
    na.add_text(p1, 1, "h3", "Why Businesses Switch", "f_bold", 4.0, 15, 155, 0.06, 0.34, 0.28, 70);
    na.add_text(p1, 1, "item", "• Digital compliance logs on every visit", "f_body", 3.1, 15, 163, 0.14, 0.18, 0.22, 70);
    na.add_text(p1, 1, "item", "• Zero disruption after-hours service", "f_body", 3.1, 15, 170, 0.14, 0.18, 0.22, 70);
    na.add_text(p1, 1, "item", "• Fixed annual pricing with 100% guarantee", "f_body", 3.1, 15, 177, 0.14, 0.18, 0.22, 70);
    na.add_text(p1, 1, "p", "www.ecoshield.example  |  0000 000 000", "f_bold", 3.0, 15, 198, 0.06, 0.34, 0.28, 75);
    doc.pages.push_back(std::move(p1));

    // Page 2: Back DL Panel (99 x 210 mm)
    doc.manifest.pages.push_back(PageDescriptor{"pages/0002.fpg", 99.0, 210.0, 0.0, std::nullopt});
    FpgPage p2;
    fill_rect(p2, 0, 0, 99, 24, 0.09, 0.14, 0.22);
    na.add_text(p2, 2, "h2", "Service Plans & Pricing", "f_bold", 5.0, 10, 15, 1, 1, 1, 80);

    auto plan_card = [&](double y, const char* title, const char* price, const char* d1, const char* d2,
                         double r, double g, double b) {
        fill_rect(p2, 10, y, 79, 36, 0.98, 0.99, 1.0);
        fill_rect(p2, 10, y, 3.2, 36, r, g, b);
        stroke_rect(p2, 10, y, 79, 36, 0.2, 0.82, 0.85, 0.90);
        na.add_text(p2, 2, "h3", title, "f_bold", 4.0, 17, y + 8.5, r, g, b, 68);
        na.add_text(p2, 2, "p", price, "f_bold", 4.6, 17, y + 16.5, 0.09, 0.11, 0.15, 68);
        na.add_text(p2, 2, "p", d1, "f_body", 2.9, 17, y + 23.5, 0.22, 0.26, 0.32, 68);
        na.add_text(p2, 2, "p", d2, "f_body", 2.9, 17, y + 29.5, 0.22, 0.26, 0.32, 68);
    };
    plan_card(32, "Essential Office", "$189 / quarter", "Bi-annual preventative audit", "Signed digital compliance cert", 0.10, 0.29, 0.66);
    plan_card(74, "Allied Health & Clinic", "$320 / quarter", "Low-exposure child-safe protocol", "Quarterly monitoring + SDS pack", 0.06, 0.45, 0.34);
    plan_card(116, "Hospitality & Food", "$490 / quarter", "Monthly HACCP inspection logs", "24/7 priority response included", 0.56, 0.12, 0.48);

    fill_rect(p2, 10, 162, 79, 34, 0.06, 0.34, 0.28);
    na.add_text(p2, 2, "h3", "Book a Free Site Audit", "f_bold", 4.2, 16, 172, 1, 1, 1, 68);
    na.add_text(p2, 2, "p", "Email: hello@ecoshield.example", "f_body", 3.1, 16, 180, 0.85, 0.96, 0.92, 68);
    na.add_text(p2, 2, "p", "Print Spec: DL 99x210mm · Ready for Press", "f_mono", 2.4, 16, 188, 0.98, 0.86, 0.42, 68);

    doc.pages.push_back(std::move(p2));
    save_and_export(doc, "print_shop_brochure_dl", out_dir);
}

// 4. A5 Promotional Flyer (148 x 210 mm with Full-Bleed Header, PNG Art & Colored Callouts)
static void build_a5_flyer(const std::string& out_dir, const std::string& png_path) {
    Document doc;
    doc.manifest.id = "urn:folio:sample:promo-flyer-a5";
    doc.manifest.title = "Spring Community Workshop — A5 Print Flyer (148x210 mm)";
    doc.manifest.authors = {"Events & Print Design"};
    doc.manifest.created = "2026-12-31T00:00:00Z";
    doc.manifest.generator = "libfolio 1.0";
    add_std_fonts(doc);
    std::string art = doc.add_asset("png", read_bytes(png_path));
    doc.semantic = SemanticNode{"root", "doc", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}};

    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 148.0, 210.0, 0.0, std::nullopt});
    FpgPage pg;
    NodeAdder na{doc};

    // Full-bleed vibrant header
    fill_rect(pg, 0, 0, 148, 66, 0.36, 0.09, 0.48);
    fill_rect(pg, 0, 66, 148, 4.5, 0.96, 0.62, 0.04);
    na.add_text(pg, 1, "p", "A5 PRINT FLYER · 148 x 210 MM", "f_mono", 2.8, 12, 13, 0.95, 0.82, 1.0, 90);
    na.add_text(pg, 1, "h1", "OPEN DOCUMENT", "f_bold", 9.5, 12, 29, 1, 1, 1, 125);
    na.add_text(pg, 1, "h1", "WORKSHOP 2026", "f_bold", 9.5, 12, 41, 0.99, 0.82, 0.25, 125);
    na.add_text(pg, 1, "p", "Build faster, safer AI document pipelines — live hands-on session", "f_body", 3.5, 12, 54, 0.95, 0.90, 0.98, 125);

    // Embedded PNG hero artwork
    std::string fig_id = "n" + std::to_string(na.next_id++);
    SemanticNode fig; fig.id = fig_id; fig.type = "figure"; fig.alt = "Vibrant geometric workshop banner graphic";
    doc.semantic.children.push_back(std::move(fig));
    pg.ops.push_back(FpgOp{FpgOpKind::Node, 0, fig_id, "", {}, {}});
    pg.ops.push_back(FpgOp{FpgOpKind::Image, 0, art, "", {12, 77, 124, 34}, {}});
    doc.index.nodes[fig_id].push_back(NodeSpan{1, 12, 77, 124, 34});

    // 3 Vibrant Feature Callout Boxes
    auto box = [&](double x, double y, double w, const char* head, const char* b1, const char* b2,
                   double r, double g, double b) {
        fill_rect(pg, x, y, w, 34, 0.98, 0.98, 0.99);
        fill_rect(pg, x, y, w, 7.5, r, g, b);
        stroke_rect(pg, x, y, w, 34, 0.25, r, g, b);
        na.add_text(pg, 1, "h3", head, "f_bold", 3.1, x + 2.5, y + 5.2, 1, 1, 1, w - 4);
        na.add_text(pg, 1, "p", b1, "f_body", 2.8, x + 2.5, y + 15.0, 0.14, 0.16, 0.20, w - 4);
        na.add_text(pg, 1, "p", b2, "f_body", 2.8, x + 2.5, y + 22.0, 0.14, 0.16, 0.20, w - 4);
    };
    box(12, 118, 39, "Zero OCR", "Extract tables", "in 3.8 ms flat", 0.10, 0.29, 0.66);
    box(54.5, 118, 39, "Print Exact", "DL, A5, A4 &", "Landscape ready", 0.07, 0.50, 0.34);
    box(97, 118, 39, "Signed Safe", "Ed25519 +", "SHA-256 built-in", 0.80, 0.20, 0.26);

    // Event details & CTA footer
    fill_rect(pg, 12, 159, 124, 38, 0.09, 0.12, 0.18);
    na.add_text(pg, 1, "h2", "Saturday 18 January 2027 · 09:30 AM", "f_bold", 4.3, 18, 170, 0.99, 0.82, 0.25, 112);
    na.add_text(pg, 1, "p", "Innovation Hub, Level 3, Townsville QLD · Free Entry (RSVP Required)", "f_body", 3.1, 18, 178, 0.92, 0.95, 0.98, 112);
    na.add_text(pg, 1, "p", "Register: https://wonky-broom.github.io/folio/", "f_mono", 3.0, 18, 188, 0.56, 0.82, 1.0, 112);

    doc.pages.push_back(std::move(pg));
    save_and_export(doc, "promo_flyer_a5", out_dir);
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "Usage: gen_rich_samples <out_dir> <dl_art.png> <a5_art.png>\n";
        return 1;
    }
    std::string out_dir = argv[1];
    build_expense_report(out_dir);
    build_print_test_page(out_dir);
    build_dl_brochure(out_dir, argv[2]);
    build_a5_flyer(out_dir, argv[3]);
    return 0;
}
