#define _POSIX_C_SOURCE 200809L

extern "C" {
#include "sys1.h"
}

#include "folio/folio.hpp"
#include "folio/render.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace {

enum MenuAction {
    ACT_OPEN = 1,
    ACT_MODE_PAGE = 2,
    ACT_MODE_READER = 3,
    ACT_COPY_TEXT = 4,
    ACT_ZOOM_IN = 5,
    ACT_ZOOM_OUT = 6,
    ACT_ZOOM_FIT = 7,
    ACT_PREV_PAGE = 8,
    ACT_NEXT_PAGE = 9,
};

struct RenderedCache {
    int page_idx = -1;
    int dpi = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pal8;
};

struct ReaderLine {
    std::string text;
    const Sys1FontFace* font = nullptr;
    uint8_t color = SYS1_COL_BLACK;
    int indent_px = 0;
    int extra_after_px = 0;
    bool quote_bar = false;
    bool code_bg = false;
};

struct ViewerState {
    Sys1App app{};
    Sys1UI ui{};

    std::string current_path;
    bool has_doc = false;
    folio::Document doc;
    folio::ValidationReport val_report;
    std::string load_error;

    int cur_page = 0;       // 0-indexed
    bool reader_mode = false;
    int zoom_pct = 100;     // 0 = Fit width, else 50..200
    int scroll_y = 0;
    int reader_scroll_y = 0;

    RenderedCache cache;
    std::vector<ReaderLine> reader_lines;
    int reader_wrap_w = 0;
};

void build_reader_lines(ViewerState& st, int wrap_w);

void update_title(ViewerState& st) {
    if (!st.has_doc) {
        sys1_set_title(&st.app, "Folio Viewer");
        return;
    }
    std::string t = st.doc.manifest.title.empty() ? st.current_path : st.doc.manifest.title;
    std::string full = "Folio Viewer - " + t;
    sys1_set_title(&st.app, full.c_str());
}

void update_menu(ViewerState& st) {
    Sys1MenuItemSpec items[11]{};
    int n = 0;
    auto add = [&](const char* lbl, int32_t act, char sc, uint8_t chk, uint8_t sep, uint8_t en) {
        std::snprintf(items[n].label, sizeof(items[n].label), "%s", lbl);
        items[n].action_id = act;
        items[n].shortcut = sc;
        items[n].checked = chk;
        items[n].separator = sep;
        items[n].enabled = en;
        ++n;
    };
    add("Open...", ACT_OPEN, 'O', 0, 0, 1);
    add("", 0, 0, 0, 1, 1);
    add("Page View", ACT_MODE_PAGE, '1', st.reader_mode ? 0 : 1, 0, st.has_doc ? 1 : 0);
    add("Reader Mode (Semantic)", ACT_MODE_READER, '2', st.reader_mode ? 1 : 0, 0, st.has_doc ? 1 : 0);
    add("", 0, 0, 0, 1, 1);
    add("Copy Clean Text", ACT_COPY_TEXT, 'C', 0, 0, st.has_doc ? 1 : 0);
    add("", 0, 0, 0, 1, 1);
    add("Zoom Fit Width", ACT_ZOOM_FIT, '0', st.zoom_pct == 0 ? 1 : 0, 0, st.has_doc ? 1 : 0);
    add("Zoom In", ACT_ZOOM_IN, '=', 0, 0, st.has_doc ? 1 : 0);
    add("Zoom Out", ACT_ZOOM_OUT, '-', 0, 0, st.has_doc ? 1 : 0);
    sys1_set_menu(&st.app, "Folio", items, n);
}

bool open_folio_path(ViewerState& st, const std::string& path) {
    st.current_path = path;
    st.load_error.clear();
    st.cache = RenderedCache{};
    st.reader_lines.clear();
    st.reader_wrap_w = 0;
    st.cur_page = 0;
    st.scroll_y = 0;
    st.reader_scroll_y = 0;

    st.val_report = folio::Document::validate_file(path);
    auto res = folio::Document::load_file(path);
    if (!res) {
        st.has_doc = false;
        st.load_error = "[" + res.error().code + "] " + res.error().message;
        update_title(st);
        update_menu(st);
        return false;
    }
    st.doc = std::move(res.value());
    st.has_doc = true;
    update_title(st);
    update_menu(st);
    return true;
}

int compute_render_dpi(const ViewerState& st) {
    if (!st.has_doc || st.cur_page >= int(st.doc.manifest.pages.size())) return 96;
    if (st.zoom_pct == 0) {
        // Fit width inside viewport minus margins & scrollbar
        int avail_w = std::max(240, st.app.width - 56);
        double page_w_in = st.doc.manifest.pages[size_t(st.cur_page)].width / 25.4;
        int fit_dpi = int(std::floor(double(avail_w) / std::max(1.0, page_w_in)));
        return std::clamp(fit_dpi, 48, 200);
    }
    return std::clamp((96 * st.zoom_pct) / 100, 48, 220);
}

void ensure_page_rendered(ViewerState& st) {
    if (!st.has_doc || st.cur_page < 0 || st.cur_page >= int(st.doc.pages.size())) return;
    int dpi = compute_render_dpi(st);
    if (st.cache.page_idx == st.cur_page && st.cache.dpi == dpi && !st.cache.pal8.empty()) return;

    sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
    auto img_res = folio::render_page(st.doc, size_t(st.cur_page), double(dpi));
    sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
    if (!img_res) return;

    const auto& img = img_res.value();
    std::vector<uint8_t> rgb(size_t(img.width) * size_t(img.height) * 3);
    for (size_t i = 0, j = 0; i < img.rgba.size(); i += 4, j += 3) {
        rgb[j + 0] = img.rgba[i + 0];
        rgb[j + 1] = img.rgba[i + 1];
        rgb[j + 2] = img.rgba[i + 2];
    }

    st.cache.page_idx = st.cur_page;
    st.cache.dpi = dpi;
    st.cache.width = img.width;
    st.cache.height = img.height;
    st.cache.pal8.assign(size_t(img.width) * size_t(img.height), SYS1_COL_WHITE);
    sys1_dither_rgb_to_pal8(rgb.data(), img.width * 3, img.width, img.height, st.cache.pal8.data());
}

void wrap_push(std::vector<ReaderLine>& out,
               const std::string& text,
               const Sys1FontFace* font,
               uint8_t col,
               int wrap_w,
               int indent_px,
               int after_px,
               bool quote_bar = false,
               bool code_bg = false) {
    int avail = std::max(120, wrap_w - indent_px);
    std::istringstream iss(text);
    std::string word, cur;
    size_t start_idx = out.size();
    while (iss >> word) {
        std::string cand = cur.empty() ? word : (cur + " " + word);
        if (!cur.empty() && sys1_font_measure(font, cand.c_str()) > avail) {
            out.push_back(ReaderLine{cur, font, col, indent_px, 0, quote_bar, code_bg});
            cur = word;
        } else {
            cur = std::move(cand);
        }
    }
    if (!cur.empty() || out.size() == start_idx) {
        out.push_back(ReaderLine{cur, font, col, indent_px, after_px, quote_bar, code_bg});
    } else {
        out.back().extra_after_px = after_px;
    }
}

void walk_semantic_reader(const folio::SemanticNode& n, std::vector<ReaderLine>& out, int wrap_w) {
    const Sys1FontFace* f_h1 = sys1_font_find("SansBold", 20);
    const Sys1FontFace* f_h2 = sys1_font_find("SansBold", 16);
    const Sys1FontFace* f_h3 = sys1_font_find("SansBold", 14);
    const Sys1FontFace* f_body = sys1_font_find("Sans", 13);
    const Sys1FontFace* f_mono = sys1_font_find("Mono", 12);

    if (n.type == "h1" && n.text) {
        wrap_push(out, *n.text, f_h1, SYS1_COL_BLACK, wrap_w, 0, 10);
        return;
    }
    if (n.type == "h2" && n.text) {
        wrap_push(out, *n.text, f_h2, SYS1_COL_BLUE, wrap_w, 0, 8);
        return;
    }
    if ((n.type == "h3" || n.type == "h4" || n.type == "h5" || n.type == "h6") && n.text) {
        wrap_push(out, *n.text, f_h3, SYS1_COL_SLATE, wrap_w, 0, 6);
        return;
    }
    if (n.type == "p" && n.text) {
        wrap_push(out, *n.text, f_body, SYS1_COL_BLACK, wrap_w, 0, 8);
        return;
    }
    if (n.type == "blockquote" && n.text) {
        wrap_push(out, *n.text, f_body, SYS1_COL_SLATE, wrap_w, 16, 8, true, false);
        return;
    }
    if (n.type == "code" && n.text) {
        std::istringstream iss(*n.text);
        std::string line;
        size_t s0 = out.size();
        while (std::getline(iss, line)) {
            out.push_back(ReaderLine{line, f_mono, SYS1_COL_SLATE, 10, 0, false, true});
        }
        if (out.size() > s0) out.back().extra_after_px = 8;
        return;
    }
    if (n.type == "item" && n.text) {
        wrap_push(out, "• " + *n.text, f_body, SYS1_COL_BLACK, wrap_w, 12, 4);
        return;
    }
    if (n.type == "figure" && n.alt) {
        wrap_push(out, "[Figure: " + *n.alt + "]", f_body, SYS1_COL_DARK_GRAY, wrap_w, 8, 8);
        return;
    }
    if (n.type == "table") {
        for (const auto& row : n.children) {
            if (row.type != "tr") continue;
            std::string line = "|";
            bool is_hdr = false;
            for (const auto& cell : row.children) {
                if (cell.type == "th") is_hdr = true;
                line += " " + (cell.text ? *cell.text : "") + " |";
            }
            out.push_back(ReaderLine{line, f_mono, static_cast<uint8_t>(is_hdr ? SYS1_COL_BLUE : SYS1_COL_BLACK), 4, 2, false, is_hdr});
        }
        if (!out.empty()) out.back().extra_after_px = 8;
        return;
    }
    for (const auto& c : n.children) walk_semantic_reader(c, out, wrap_w);
}

void build_reader_lines(ViewerState& st, int wrap_w) {
    if (!st.has_doc || st.reader_wrap_w == wrap_w) return;
    st.reader_lines.clear();
    st.reader_wrap_w = wrap_w;
    walk_semantic_reader(st.doc.semantic, st.reader_lines, wrap_w);
}

void do_open_dialog(ViewerState& st) {
    Sys1FileDialogOpts opts{};
    opts.title = "Open Folio Document";
    opts.exts_csv = ".folio";
    char chosen[512]{};
    if (sys1_dialog_open(&st.app, &opts, chosen, sizeof(chosen))) {
        open_folio_path(st, chosen);
    }
}

void handle_action(ViewerState& st, int32_t act) {
    switch (act) {
        case ACT_OPEN:
            do_open_dialog(st);
            break;
        case ACT_MODE_PAGE:
            st.reader_mode = false;
            update_menu(st);
            break;
        case ACT_MODE_READER:
            st.reader_mode = true;
            update_menu(st);
            break;
        case ACT_COPY_TEXT:
            if (st.has_doc) {
                std::string txt = st.doc.extract_text();
                sys1_clipboard_set(&st.app, txt.c_str());
                sys1_alert(&st.app, "Copied clean semantic text to clipboard.");
            }
            break;
        case ACT_ZOOM_FIT:
            st.zoom_pct = 0;
            update_menu(st);
            break;
        case ACT_ZOOM_IN:
            st.zoom_pct = (st.zoom_pct == 0) ? 125 : std::min(200, st.zoom_pct + 25);
            update_menu(st);
            break;
        case ACT_ZOOM_OUT:
            st.zoom_pct = (st.zoom_pct == 0) ? 75 : std::max(50, st.zoom_pct - 25);
            update_menu(st);
            break;
        case ACT_PREV_PAGE:
            if (st.has_doc && st.cur_page > 0) {
                --st.cur_page;
                st.scroll_y = 0;
            }
            break;
        case ACT_NEXT_PAGE:
            if (st.has_doc && st.cur_page + 1 < int(st.doc.pages.size())) {
                ++st.cur_page;
                st.scroll_y = 0;
            }
            break;
        default:
            break;
    }
}

void draw_frame(ViewerState& st) {
    const int W = st.app.width;
    const int H = st.app.height;
    const int TB_H = 36;
    const int SB_H = 22;
    const int VIEW_Y = TB_H;
    const int VIEW_H = std::max(40, H - TB_H - SB_H);

    const Sys1FontFace* f_ui = sys1_font_find("Sans", 12);
    const Sys1FontFace* f_bold = sys1_font_find("SansBold", 12);
    const Sys1FontFace* f_sm = sys1_font_find("Sans", 11);

    sys1_clear_c(&st.app, SYS1_COL_LIGHT_GRAY);

    // --- Toolbar ---
    sys1_ui_toolbar_bg(&st.ui, TB_H);
    int tx = 8;
    if (sys1_ui_button(&st.ui, tx, 6, 54, 24, "Open", false)) handle_action(st, ACT_OPEN);
    tx += 60;

    if (st.has_doc) {
        if (sys1_ui_button(&st.ui, tx, 6, 26, 24, "<", false)) handle_action(st, ACT_PREV_PAGE);
        tx += 30;
        char pg_buf[32];
        std::snprintf(pg_buf, sizeof(pg_buf), "%d/%zu", st.cur_page + 1, st.doc.pages.size());
        sys1_font_draw_centered_c(&st.app, f_ui, Sys1Rect{tx, 6, 48, 24}, pg_buf, SYS1_COL_BLACK);
        tx += 50;
        if (sys1_ui_button(&st.ui, tx, 6, 26, 24, ">", false)) handle_action(st, ACT_NEXT_PAGE);
        tx += 34;

        // Mode toggle: Page | Reader
        if (sys1_ui_tab(&st.ui, tx, 6, 52, 24, "Page", !st.reader_mode)) handle_action(st, ACT_MODE_PAGE);
        tx += 54;
        if (sys1_ui_tab(&st.ui, tx, 6, 62, 24, "Reader", st.reader_mode)) handle_action(st, ACT_MODE_READER);
        tx += 70;

        if (!st.reader_mode) {
            if (sys1_ui_button(&st.ui, tx, 6, 24, 24, "-", false)) handle_action(st, ACT_ZOOM_OUT);
            tx += 28;
            if (sys1_ui_button(&st.ui, tx, 6, 36, 24, "Fit", false)) handle_action(st, ACT_ZOOM_FIT);
            tx += 40;
            if (sys1_ui_button(&st.ui, tx, 6, 24, 24, "+", false)) handle_action(st, ACT_ZOOM_IN);
            tx += 32;
        }

        if (tx + 54 < W - 120) {
            if (sys1_ui_button(&st.ui, tx, 6, 50, 24, "Copy", false)) handle_action(st, ACT_COPY_TEXT);
        }

        // Right-aligned live Security & Integrity Badge
        bool ok = st.val_report.valid();
        char badge[48];
        if (!ok) {
            std::snprintf(badge, sizeof(badge), "✗ Invalid (%zu)", st.val_report.issues.size());
        } else if (!st.doc.signatures.empty()) {
            std::snprintf(badge, sizeof(badge), "✓ Signed (%zu)", st.doc.signatures.size());
        } else {
            std::snprintf(badge, sizeof(badge), "✓ Valid v1.0");
        }
        int bw = sys1_font_measure(f_bold, badge) + 16;
        int bx = W - bw - 8;
        if (bx > tx + 4) {
            sys1_fill_round_rect_c(&st.app, bx, 7, bw, 22, 4, ok ? SYS1_COL_TINT_GREEN : SYS1_COL_TINT_RED);
            sys1_frame_rect_c(&st.app, bx, 7, bw, 22, ok ? SYS1_COL_GREEN : SYS1_COL_RED, 1);
            sys1_font_draw_centered_c(&st.app, f_bold, Sys1Rect{bx, 7, bw, 22}, badge,
                                      ok ? SYS1_COL_GREEN : SYS1_COL_RED);
        }
    }

    // --- Main Viewport ---
    sys1_set_clip(&st.app, Sys1Rect{0, VIEW_Y, W, VIEW_H});

    if (!st.has_doc) {
        const char* msg = st.load_error.empty()
                              ? "Drop a .folio file here or click Open to view."
                              : st.load_error.c_str();
        sys1_font_draw_centered_c(&st.app, f_bold, Sys1Rect{20, VIEW_Y, W - 40, VIEW_H},
                                  msg, st.load_error.empty() ? SYS1_COL_DARK_GRAY : SYS1_COL_RED);
    } else if (!st.reader_mode) {
        // Frozen Visual Page Mode
        ensure_page_rendered(st);
        const int sb_w = 16;
        int content_w = W - sb_w;
        int total_h = st.cache.height + 32;
        int max_scroll = std::max(0, total_h - VIEW_H);
        st.scroll_y = std::clamp(st.scroll_y, 0, max_scroll);

        int px = std::max(12, (content_w - st.cache.width) / 2);
        int py = VIEW_Y + 16 - st.scroll_y;

        // Classic paper drop shadow + border
        sys1_fill_rect_c(&st.app, px + 3, py + 3, st.cache.width, st.cache.height, SYS1_COL_DARK_GRAY);
        sys1_fill_rect_c(&st.app, px, py, st.cache.width, st.cache.height, SYS1_COL_WHITE);
        if (!st.cache.pal8.empty()) {
            sys1_blit_indexed(&st.app, px, py, st.cache.width, st.cache.height,
                              st.cache.pal8.data(), st.cache.width);
        }
        sys1_frame_rect_c(&st.app, px - 1, py - 1, st.cache.width + 2, st.cache.height + 2, SYS1_COL_BLACK, 1);

        sys1_reset_clip(&st.app);
        if (max_scroll > 0) {
            sys1_ui_scrollbar_v(&st.ui, 101, W - sb_w, VIEW_Y, VIEW_H, &st.scroll_y, max_scroll, VIEW_H);
        }
    } else {
        // Semantic Reader / Reflow Mode
        const int sb_w = 16;
        const int pad_x = 28;
        int sheet_w = std::min(720, std::max(240, W - sb_w - 32));
        int sheet_x = std::max(12, (W - sb_w - sheet_w) / 2);
        int wrap_w = std::max(160, sheet_w - pad_x * 2);
        build_reader_lines(st, wrap_w);

        int total_h = 32;
        for (const auto& ln : st.reader_lines) {
            total_h += (ln.font ? ln.font->line_height : 16) + 2 + ln.extra_after_px;
        }
        int max_scroll = std::max(0, total_h - VIEW_H);
        st.reader_scroll_y = std::clamp(st.reader_scroll_y, 0, max_scroll);

        sys1_fill_rect_c(&st.app, sheet_x, VIEW_Y, sheet_w, VIEW_H, SYS1_COL_WHITE);
        sys1_vline_c(&st.app, sheet_x, VIEW_Y, VIEW_H, SYS1_COL_DARK_GRAY);
        sys1_vline_c(&st.app, sheet_x + sheet_w - 1, VIEW_Y, VIEW_H, SYS1_COL_DARK_GRAY);

        int y = VIEW_Y + 18 - st.reader_scroll_y;
        for (const auto& ln : st.reader_lines) {
            int lh = (ln.font ? ln.font->line_height : 16) + 2;
            if (y + lh >= VIEW_Y && y < VIEW_Y + VIEW_H) {
                if (ln.code_bg) {
                    sys1_fill_rect_c(&st.app, sheet_x + pad_x - 4, y - 1, wrap_w + 8, lh + 1, SYS1_COL_LIGHT_GRAY);
                }
                if (ln.quote_bar) {
                    sys1_fill_rect_c(&st.app, sheet_x + pad_x + 4, y, 3, lh, SYS1_COL_BLUE);
                }
                sys1_font_draw_c(&st.app, ln.font, sheet_x + pad_x + ln.indent_px, y, ln.text.c_str(), ln.color);
            }
            y += lh + ln.extra_after_px;
        }

        sys1_reset_clip(&st.app);
        if (max_scroll > 0) {
            sys1_ui_scrollbar_v(&st.ui, 102, W - sb_w, VIEW_Y, VIEW_H, &st.reader_scroll_y, max_scroll, VIEW_H);
        }
    }

    // --- Status Bar ---
    sys1_reset_clip(&st.app);
    int sb_y = H - SB_H;
    sys1_fill_rect_c(&st.app, 0, sb_y, W, SB_H, SYS1_COL_WHITE);
    sys1_hline_c(&st.app, 0, sb_y, W, SYS1_COL_BLACK);
    if (st.has_doc) {
        const auto& pd = st.doc.manifest.pages[size_t(st.cur_page)];
        char status[256];
        std::snprintf(status, sizeof(status),
                      " %s  |  %.0f×%.0f mm  |  origin: %s  |  %zu nodes  |  sha256:%.12s...",
                      st.reader_mode ? "Reader (Semantic)" : "Page View",
                      pd.width, pd.height,
                      st.doc.manifest.origin.c_str(),
                      st.doc.index.nodes.size(),
                      st.doc.integrity_sha256.c_str());
        sys1_font_draw_c(&st.app, f_sm, 6, sb_y + 4, status, SYS1_COL_SLATE);
    } else {
        sys1_font_draw_c(&st.app, f_sm, 6, sb_y + 4, " Ready — Folio v1.0 Archival Viewer", SYS1_COL_DARK_GRAY);
    }
}

}  // namespace

int main(int argc, char** argv) {
    ViewerState st;
    if (!sys1_init(&st.app)) return 1;
    sys1_ui_init(&st.ui, &st.app);
    update_title(st);
    update_menu(st);

    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        open_folio_path(st, argv[1]);
    }

    bool dirty = true;
    while (st.app.running) {
        Sys1HostMsg ev{};
        int got = sys1_poll_event(&st.app, &ev, dirty ? 0 : 100);
        if (got < 0) break;

        if (got > 0 || dirty) {
            sys1_ui_begin_frame(&st.ui);
            while (got > 0) {
                sys1_ui_feed_event(&st.ui, &ev);
                switch (ev.type) {
                    case SYS1_EV_CLOSE:
                        st.app.running = false;
                        break;
                    case SYS1_EV_RESIZE:
                        if (st.zoom_pct == 0) st.cache = RenderedCache{};
                        break;
                    case SYS1_EV_DROP_FILE:
                        if (ev.text[0] != '\0') open_folio_path(st, ev.text);
                        break;
                    case SYS1_EV_MENU:
                        handle_action(st, ev.arg1);
                        break;
                    case SYS1_EV_MOUSE_WHEEL:
                        if (st.reader_mode) st.reader_scroll_y -= ev.arg1 * 48;
                        else st.scroll_y -= ev.arg1 * 64;
                        break;
                    case SYS1_EV_KEY_DOWN:
                        if (ev.arg1 == SYS1_KEY_LEFT || ev.arg1 == SYS1_KEY_PAGEUP) {
                            handle_action(st, ACT_PREV_PAGE);
                        } else if (ev.arg1 == SYS1_KEY_RIGHT || ev.arg1 == SYS1_KEY_PAGEDOWN) {
                            handle_action(st, ACT_NEXT_PAGE);
                        } else if (ev.arg1 == SYS1_KEY_UP) {
                            if (st.reader_mode) st.reader_scroll_y -= 36;
                            else st.scroll_y -= 48;
                        } else if (ev.arg1 == SYS1_KEY_DOWN) {
                            if (st.reader_mode) st.reader_scroll_y += 36;
                            else st.scroll_y += 48;
                        }
                        break;
                    default:
                        break;
                }
                got = sys1_poll_event(&st.app, &ev, 0);
            }
            if (st.app.running) {
                draw_frame(st);
                sys1_ui_end_frame(&st.ui);
                sys1_present(&st.app);
            }
            dirty = false;
        }
    }

    sys1_shutdown(&st.app);
    return 0;
}
