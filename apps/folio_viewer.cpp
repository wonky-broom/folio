#define _POSIX_C_SOURCE 200809L

extern "C" {
#include "sys1.h"
}

#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/render.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

enum ViewMode {
    VIEW_PAGE = 0,
    VIEW_READER = 1,
    VIEW_INSPECT = 2,
};

enum MenuAction {
    ACT_OPEN = 1,
    ACT_MODE_PAGE = 2,
    ACT_MODE_READER = 3,
    ACT_MODE_INSPECT = 4,
    ACT_COPY_TEXT = 5,
    ACT_COPY_MD = 6,
    ACT_SIGN = 7,
    ACT_ENCRYPT = 8,
    ACT_EXPORT_PNG = 9,
    ACT_EXPORT_PWG = 10,
    ACT_EDIT_TEXTEDIT = 11,
    ACT_ZOOM_IN = 12,
    ACT_ZOOM_OUT = 13,
    ACT_ZOOM_FIT = 14,
    ACT_PREV_PAGE = 15,
    ACT_NEXT_PAGE = 16,
};

struct RenderedCache {
    int page_idx = -1;
    int dpi = 0;
    uint64_t layer_gen = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgb24;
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

struct AttachmentInfo {
    std::string path;
    size_t bytes = 0;
    bool valid = false;
    size_t sig_count = 0;
};

struct ViewerState {
    Sys1App app{};
    Sys1UI ui{};

    std::string current_path;
    bool is_encrypted_source = false;
    bool has_doc = false;
    folio::Document doc;
    folio::ValidationReport val_report;
    std::string load_error;

    ViewMode mode = VIEW_PAGE;
    int cur_page = 0;       // 0-indexed
    int zoom_pct = 100;     // 0 = Fit width, else 50..200
    int scroll_y = 0;
    int reader_scroll_y = 0;
    int inspect_scroll_y = 0;

    std::vector<std::string> layers;
    std::set<std::string> hidden_layers;
    uint64_t layer_gen = 1;

    std::vector<folio::SignatureRecord> parsed_sigs;
    std::vector<AttachmentInfo> att_infos;

    RenderedCache cache;
    std::vector<ReaderLine> reader_lines;
    int reader_wrap_w = 0;
};

void build_reader_lines(ViewerState& st, int wrap_w);

std::string now_utc_iso() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

bool ends_with_ci(const std::string& s, const char* suf) {
    size_t slen = std::strlen(suf);
    if (s.size() < slen) return false;
    for (size_t i = 0; i < slen; ++i) {
        char a = s[s.size() - slen + i];
        char b = suf[i];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = char(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string replace_ext(const std::string& path, const char* new_ext) {
    size_t sl = path.rfind('/');
    std::string base = (sl == std::string::npos) ? path : path.substr(sl + 1);
    size_t dot = base.rfind('.');
    std::string stem = (dot == std::string::npos || dot == 0) ? base : base.substr(0, dot);
    return stem + new_ext;
}

std::string dir_of(const std::string& path) {
    size_t sl = path.rfind('/');
    return (sl == std::string::npos) ? std::string() : path.substr(0, sl);
}

void populate_doc_metadata(ViewerState& st) {
    st.layers.clear();
    st.hidden_layers.clear();
    ++st.layer_gen;
    st.parsed_sigs.clear();
    st.att_infos.clear();

    std::set<std::string> layer_set;
    for (const auto& pg : st.doc.pages) {
        for (const auto& op : pg.ops) {
            if (op.kind == folio::FpgOpKind::Layer && !op.str_arg.empty()) {
                layer_set.insert(op.str_arg);
            }
        }
    }
    for (const auto& l : layer_set) st.layers.push_back(l);

    for (const auto& [spath, sjson] : st.doc.signatures) {
        auto rec = folio::SignatureRecord::parse_json(sjson);
        if (rec) st.parsed_sigs.push_back(std::move(rec.value()));
    }

    for (const auto& [apath, abytes] : st.doc.attachments) {
        AttachmentInfo ai;
        ai.path = apath;
        ai.bytes = abytes.size();
        auto rep = folio::Document::validate_bytes(abytes.data(), abytes.size());
        ai.valid = rep.valid();
        auto child = folio::Document::load_bytes(abytes.data(), abytes.size());
        if (child) ai.sig_count = child.value().signatures.size();
        st.att_infos.push_back(std::move(ai));
    }
}

void update_title(ViewerState& st) {
    if (!st.has_doc) {
        sys1_set_title(&st.app, "Folio Viewer");
        return;
    }
    std::string t = st.doc.manifest.title.empty() ? st.current_path : st.doc.manifest.title;
    std::string full = "Folio Viewer - " + t;
    if (st.is_encrypted_source) full += " [Encrypted]";
    sys1_set_title(&st.app, full.c_str());
}

void update_menu(ViewerState& st) {
    Sys1MenuItemSpec items[18]{};
    int n = 0;
    auto add = [&](const char* lbl, int32_t act, char sc, uint8_t chk, uint8_t sep, uint8_t en) {
        if (n >= 18) return;
        std::snprintf(items[n].label, sizeof(items[n].label), "%s", lbl);
        items[n].action_id = act;
        items[n].shortcut = sc;
        items[n].checked = chk;
        items[n].separator = sep;
        items[n].enabled = en;
        ++n;
    };
    uint8_t has = st.has_doc ? 1 : 0;
    add("Open (.folio / .enc)...", ACT_OPEN, 'O', 0, 0, 1);
    add("", 0, 0, 0, 1, 1);
    add("Page View", ACT_MODE_PAGE, '1', st.mode == VIEW_PAGE ? 1 : 0, 0, has);
    add("Reader Mode (Semantic)", ACT_MODE_READER, '2', st.mode == VIEW_READER ? 1 : 0, 0, has);
    add("Inspector & Security", ACT_MODE_INSPECT, '3', st.mode == VIEW_INSPECT ? 1 : 0, 0, has);
    add("", 0, 0, 0, 1, 1);
    add("Sign Document (Ed25519)...", ACT_SIGN, 0, 0, 0, has);
    add("Encrypt (.folio.enc)...", ACT_ENCRYPT, 0, 0, 0, (has && !st.is_encrypted_source) ? 1 : 0);
    add("Export Page PNG...", ACT_EXPORT_PNG, 0, 0, 0, has);
    add("Export Print Raster (.pwg)...", ACT_EXPORT_PWG, 0, 0, 0, has);
    add("Edit Draft in TextEdit", ACT_EDIT_TEXTEDIT, 0, 0, 0, (has && !st.is_encrypted_source) ? 1 : 0);
    add("", 0, 0, 0, 1, 1);
    add("Copy Clean Text", ACT_COPY_TEXT, 'C', 0, 0, has);
    add("Copy Markdown", ACT_COPY_MD, 'M', 0, 0, has);
    add("", 0, 0, 0, 1, 1);
    add("Zoom Fit Width", ACT_ZOOM_FIT, '0', st.zoom_pct == 0 ? 1 : 0, 0, has);
    add("Zoom In", ACT_ZOOM_IN, '=', 0, 0, has);
    add("Zoom Out", ACT_ZOOM_OUT, '-', 0, 0, has);
    sys1_set_menu(&st.app, "Folio", items, n);
}

bool open_folio_path(ViewerState& st, const std::string& path) {
    st.current_path = path;
    st.is_encrypted_source = false;
    st.load_error.clear();
    st.cache = RenderedCache{};
    st.reader_lines.clear();
    st.reader_wrap_w = 0;
    st.cur_page = 0;
    st.scroll_y = 0;
    st.reader_scroll_y = 0;
    st.inspect_scroll_y = 0;

    if (ends_with_ci(path, ".enc")) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            st.has_doc = false;
            st.load_error = "[IO_READ] Cannot open encrypted file: " + path;
            update_title(st);
            update_menu(st);
            return false;
        }
        std::vector<uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                                 std::istreambuf_iterator<char>());
        char pass[256]{};
        if (!sys1_dialog_prompt(&st.app, "Decrypt Folio Archive",
                                "Enter passphrase for .folio.enc:", "", pass, sizeof(pass))) {
            return false;
        }
        sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
        auto dec = folio::decrypt_folio_bytes(raw.data(), raw.size(), pass);
        std::memset(pass, 0, sizeof(pass));
        sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
        if (!dec) {
            st.has_doc = false;
            st.load_error = "[" + dec.error().code + "] " + dec.error().message;
            update_title(st);
            update_menu(st);
            return false;
        }
        st.val_report = folio::Document::validate_bytes(dec.value().data(), dec.value().size());
        auto res = folio::Document::load_bytes(dec.value().data(), dec.value().size());
        if (!res) {
            st.has_doc = false;
            st.load_error = "[" + res.error().code + "] " + res.error().message;
            update_title(st);
            update_menu(st);
            return false;
        }
        st.doc = std::move(res.value());
        st.is_encrypted_source = true;
        st.has_doc = true;
        populate_doc_metadata(st);
        update_title(st);
        update_menu(st);
        return true;
    }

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
    populate_doc_metadata(st);
    update_title(st);
    update_menu(st);
    return true;
}

int compute_render_dpi(const ViewerState& st) {
    if (!st.has_doc || st.cur_page >= int(st.doc.manifest.pages.size())) return 96;
    if (st.zoom_pct == 0) {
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
    if (st.cache.page_idx == st.cur_page && st.cache.dpi == dpi &&
        st.cache.layer_gen == st.layer_gen && !st.cache.rgb24.empty()) {
        return;
    }

    sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
    auto img_res = folio::render_page(st.doc, size_t(st.cur_page), double(dpi), st.hidden_layers);
    sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
    if (!img_res) return;

    const auto& img = img_res.value();
    st.cache.page_idx = st.cur_page;
    st.cache.dpi = dpi;
    st.cache.layer_gen = st.layer_gen;
    st.cache.width = img.width;
    st.cache.height = img.height;
    st.cache.rgb24.resize(size_t(img.width) * size_t(img.height) * 3);
    for (size_t i = 0, j = 0; i < img.rgba.size(); i += 4, j += 3) {
        st.cache.rgb24[j + 0] = img.rgba[i + 0];
        st.cache.rgb24[j + 1] = img.rgba[i + 1];
        st.cache.rgb24[j + 2] = img.rgba[i + 2];
    }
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
    if (n.type == "math" && n.latex) {
        bool disp = n.display.value_or(true);
        std::string expr = disp ? ("$$ " + *n.latex + " $$") : ("$ " + *n.latex + " $");
        wrap_push(out, expr, f_mono, SYS1_COL_BLUE, wrap_w, disp ? 14 : 6, 8, false, true);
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
            out.push_back(ReaderLine{line, f_mono,
                                     static_cast<uint8_t>(is_hdr ? SYS1_COL_BLUE : SYS1_COL_BLACK),
                                     4, 2, false, is_hdr});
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
    opts.exts_csv = ".folio,.enc";
    char chosen[512]{};
    if (sys1_dialog_open(&st.app, &opts, chosen, sizeof(chosen))) {
        open_folio_path(st, chosen);
    }
}

void do_sign_document(ViewerState& st) {
    if (!st.has_doc) return;
    const std::string key_path = ".System/folio_key.ed25519";
    auto kp_res = folio::Ed25519KeyPair::load_secret_key_file(key_path);
    if (!kp_res) {
        kp_res = folio::Ed25519KeyPair::generate();
        if (!kp_res) {
            sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, "Failed to generate Ed25519 keypair.");
            return;
        }
        kp_res.value().save_secret_key_file(key_path);
    }

    char signer_name[160]{};
    if (!sys1_dialog_prompt(&st.app, "Sign Folio Document (Ed25519)",
                            "Signer name (e.g. Rob <rob@zamp.com.au>):",
                            "System 1 User", signer_name, sizeof(signer_name))) {
        return;
    }
    if (signer_name[0] == '\0') return;

    Sys1FileDialogOpts opts{};
    opts.title = "Save Signed Folio As";
    std::string init_dir = dir_of(st.current_path);
    std::string def_name = replace_ext(st.current_path, "-signed.folio");
    opts.initial_dir = init_dir.empty() ? nullptr : init_dir.c_str();
    opts.default_name = def_name.c_str();
    opts.exts_csv = ".folio";
    char out_path[512]{};
    if (!sys1_dialog_save(&st.app, &opts, out_path, sizeof(out_path))) return;

    folio::Document copy = st.doc;
    folio::Ed25519Signer signer(kp_res.value());
    auto s_res = copy.sign(signer, signer_name, now_utc_iso());
    if (!s_res) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, s_res.error().message.c_str());
        return;
    }
    auto w_res = copy.save_file(out_path);
    if (!w_res) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, w_res.error().message.c_str());
        return;
    }
    sys1_notify_fs_changed(&st.app);
    sys1_notify(&st.app, SYS1_NOTIFY_SUCCESS, "Signed Folio document with Ed25519");
    open_folio_path(st, out_path);
}

void do_encrypt_document(ViewerState& st) {
    if (!st.has_doc || st.is_encrypted_source) return;
    char pass[256]{};
    if (!sys1_dialog_prompt(&st.app, "Encrypt Folio (.folio.enc)",
                            "Enter encryption passphrase (Argon2id + XChaCha20-Poly1305):",
                            "", pass, sizeof(pass))) {
        return;
    }
    if (pass[0] == '\0') return;

    Sys1FileDialogOpts opts{};
    opts.title = "Save Encrypted Folio As";
    std::string init_dir = dir_of(st.current_path);
    std::string def_name = replace_ext(st.current_path, ".folio.enc");
    opts.initial_dir = init_dir.empty() ? nullptr : init_dir.c_str();
    opts.default_name = def_name.c_str();
    opts.exts_csv = ".enc";
    char out_path[512]{};
    if (!sys1_dialog_save(&st.app, &opts, out_path, sizeof(out_path))) {
        std::memset(pass, 0, sizeof(pass));
        return;
    }
    sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
    auto enc = folio::encrypt_folio_file(st.current_path, out_path, pass);
    std::memset(pass, 0, sizeof(pass));
    sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
    if (!enc) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, enc.error().message.c_str());
        return;
    }
    sys1_notify_fs_changed(&st.app);
    sys1_notify(&st.app, SYS1_NOTIFY_SUCCESS, "Saved encrypted .folio.enc archive");
}

void do_export_png(ViewerState& st) {
    if (!st.has_doc) return;
    Sys1FileDialogOpts opts{};
    opts.title = "Export Current Page as PNG (150 DPI)";
    std::string init_dir = dir_of(st.current_path);
    char def_name[160];
    std::snprintf(def_name, sizeof(def_name), "%s-p%d.png",
                  replace_ext(st.current_path, "").c_str(), st.cur_page + 1);
    opts.initial_dir = init_dir.empty() ? nullptr : init_dir.c_str();
    opts.default_name = def_name;
    opts.exts_csv = ".png";
    char out_path[512]{};
    if (!sys1_dialog_save(&st.app, &opts, out_path, sizeof(out_path))) return;

    sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
    auto img = folio::render_page(st.doc, size_t(st.cur_page), 150.0, st.hidden_layers);
    sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
    if (!img) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, img.error().message.c_str());
        return;
    }
    auto sav = img.value().save_png(out_path);
    if (!sav) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, sav.error().message.c_str());
        return;
    }
    sys1_notify_fs_changed(&st.app);
    sys1_notify(&st.app, SYS1_NOTIFY_SUCCESS, "Exported page PNG (150 DPI)");
}

void do_export_pwg(ViewerState& st) {
    if (!st.has_doc) return;
    Sys1FileDialogOpts opts{};
    opts.title = "Export Driverless Print Raster (.pwg 300 DPI)";
    std::string init_dir = dir_of(st.current_path);
    std::string def_name = replace_ext(st.current_path, ".pwg");
    opts.initial_dir = init_dir.empty() ? nullptr : init_dir.c_str();
    opts.default_name = def_name.c_str();
    opts.exts_csv = ".pwg";
    char out_path[512]{};
    if (!sys1_dialog_save(&st.app, &opts, out_path, sizeof(out_path))) return;

    sys1_set_cursor(&st.app, SYS1_CURSOR_WATCH);
    auto res = folio::export_pwg_raster(st.doc, out_path, 300);
    sys1_set_cursor(&st.app, SYS1_CURSOR_ARROW);
    if (!res) {
        sys1_dialog_alert(&st.app, SYS1_ALERT_STOP, res.error().message.c_str());
        return;
    }
    sys1_notify_fs_changed(&st.app);
    sys1_notify(&st.app, SYS1_NOTIFY_SUCCESS, "Exported PWG 5102.4 print raster (300 DPI)");
}

void handle_action(ViewerState& st, int32_t act) {
    switch (act) {
        case ACT_OPEN:
            do_open_dialog(st);
            break;
        case ACT_MODE_PAGE:
            st.mode = VIEW_PAGE;
            update_menu(st);
            break;
        case ACT_MODE_READER:
            st.mode = VIEW_READER;
            update_menu(st);
            break;
        case ACT_MODE_INSPECT:
            st.mode = VIEW_INSPECT;
            update_menu(st);
            break;
        case ACT_COPY_TEXT:
            if (st.has_doc) {
                std::string txt = st.doc.extract_text();
                sys1_clipboard_set(&st.app, txt.c_str());
                sys1_notify(&st.app, SYS1_NOTIFY_INFO, "Copied clean semantic text to clipboard");
            }
            break;
        case ACT_COPY_MD:
            if (st.has_doc) {
                std::string md = st.doc.extract_markdown();
                sys1_clipboard_set(&st.app, md.c_str());
                sys1_notify(&st.app, SYS1_NOTIFY_INFO, "Copied semantic Markdown to clipboard");
            }
            break;
        case ACT_SIGN:
            do_sign_document(st);
            break;
        case ACT_ENCRYPT:
            do_encrypt_document(st);
            break;
        case ACT_EXPORT_PNG:
            do_export_png(st);
            break;
        case ACT_EXPORT_PWG:
            do_export_pwg(st);
            break;
        case ACT_EDIT_TEXTEDIT:
            if (st.has_doc && !st.is_encrypted_source && !st.current_path.empty()) {
                sys1_open_with_app(&st.app, "TextEdit", st.current_path.c_str());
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

void draw_inspect_view(ViewerState& st, int W, int VIEW_Y, int VIEW_H) {
    const Sys1FontFace* f_h2 = sys1_font_find("SansBold", 15);
    const Sys1FontFace* f_bold = sys1_font_find("SansBold", 12);
    const Sys1FontFace* f_ui = sys1_font_find("Sans", 12);
    const Sys1FontFace* f_mono = sys1_font_find("Mono", 11);

    const int sb_w = 16;
    const int pad_x = 24;
    int sheet_w = std::min(740, std::max(280, W - sb_w - 32));
    int sheet_x = std::max(12, (W - sb_w - sheet_w) / 2);

    sys1_fill_rect_c(&st.app, sheet_x, VIEW_Y, sheet_w, VIEW_H, SYS1_COL_WHITE);
    sys1_vline_c(&st.app, sheet_x, VIEW_Y, VIEW_H, SYS1_COL_DARK_GRAY);
    sys1_vline_c(&st.app, sheet_x + sheet_w - 1, VIEW_Y, VIEW_H, SYS1_COL_DARK_GRAY);

    int x0 = sheet_x + pad_x;
    int inner_w = sheet_w - pad_x * 2;
    int y = VIEW_Y + 18 - st.inspect_scroll_y;
    int start_y = y;

    auto section = [&](const char* title) {
        if (y + 24 >= VIEW_Y && y < VIEW_Y + VIEW_H) {
            sys1_font_draw_c(&st.app, f_h2, x0, y, title, SYS1_COL_BLUE);
            sys1_hline_c(&st.app, x0, y + 19, inner_w, SYS1_COL_LIGHT_GRAY);
        }
        y += 26;
    };
    auto kv = [&](const char* k, const std::string& v, uint8_t col = SYS1_COL_BLACK) {
        if (y + 18 >= VIEW_Y && y < VIEW_Y + VIEW_H) {
            sys1_font_draw_c(&st.app, f_bold, x0, y, k, SYS1_COL_SLATE);
            sys1_font_draw_c(&st.app, f_ui, x0 + 130, y, v.c_str(), col);
        }
        y += 18;
    };

    // 1. Provenance & Lifecycle
    section("Provenance & Lifecycle");
    kv("Title:", st.doc.manifest.title);
    kv("Folio Version:", st.doc.manifest.folio + "  |  Origin: " + st.doc.manifest.origin +
                              "  |  Color: " + st.doc.manifest.color_space);
    kv("Generator:", st.doc.manifest.generator);
    if (st.doc.manifest.status || st.doc.manifest.revision) {
        std::string lc = (st.doc.manifest.status ? *st.doc.manifest.status : "-") +
                         "  /  " + (st.doc.manifest.revision ? *st.doc.manifest.revision : "-");
        kv("Lifecycle:", lc, SYS1_COL_BLUE);
    }
    if (st.doc.manifest.supersedes) {
        kv("Supersedes:", "sha256:" + st.doc.manifest.supersedes->substr(0, 24) + "...");
    }
    {
        const auto& pd = st.doc.manifest.pages[size_t(st.cur_page)];
        char pbuf[128];
        if (pd.scale) {
            std::snprintf(pbuf, sizeof(pbuf), "%zu page(s)  |  Current: %.1f×%.1f mm  |  Scale 1:%.0f",
                          st.doc.pages.size(), pd.width, pd.height, *pd.scale);
        } else {
            std::snprintf(pbuf, sizeof(pbuf), "%zu page(s)  |  Current: %.1f×%.1f mm",
                          st.doc.pages.size(), pd.width, pd.height);
        }
        kv("Pages:", pbuf);
    }
    y += 10;

    // 2. Integrity & Validation
    section("Integrity & Validation");
    kv("Status:", st.val_report.valid() ? "VALID (Folio v1.0 Conformance Passed)"
                                        : "INVALID (See issues below)",
       st.val_report.valid() ? SYS1_COL_GREEN : SYS1_COL_RED);
    kv("Integrity Hash:", st.doc.integrity_sha256.empty() ? "(none)" : st.doc.integrity_sha256, SYS1_COL_SLATE);
    for (const auto& iss : st.val_report.issues) {
        std::string line = "[" + iss.code + "] " + iss.message;
        if (y + 18 >= VIEW_Y && y < VIEW_Y + VIEW_H) {
            bool is_err = (iss.severity == folio::ValidationIssue::Severity::Error);
            sys1_font_draw_c(&st.app, f_mono, x0 + 8, y, line.c_str(),
                             is_err ? SYS1_COL_RED : SYS1_COL_AMBER);
        }
        y += 16;
    }
    y += 10;

    // 3. Cryptographic Signatures
    section("Cryptographic Signatures");
    if (st.parsed_sigs.empty()) {
        kv("Signatures:", "Unsigned document (use Folio -> Sign Document to sign with Ed25519)",
           SYS1_COL_DARK_GRAY);
    } else {
        for (size_t i = 0; i < st.parsed_sigs.size(); ++i) {
            const auto& s = st.parsed_sigs[i];
            std::string sc = "document";
            if (!s.scope_pages.empty()) {
                sc = "pages [";
                for (size_t j = 0; j < s.scope_pages.size(); ++j) {
                    if (j > 0) sc += ",";
                    sc += std::to_string(s.scope_pages[j]);
                }
                sc += "]";
            }
            std::string extras;
            if (!s.cert_chain_b64.empty()) extras += "  X.509(" + std::to_string(s.cert_chain_b64.size()) + ")";
            if (s.timestamp_token_b64) extras += "  RFC3161";
            if (s.revocation_data_b64) extras += "  LTV-OCSP/CRL";
            kv(("Signer #" + std::to_string(i + 1) + ":").c_str(),
               s.signer + " (" + s.alg + ", " + s.created + ")", SYS1_COL_GREEN);
            kv("  Scope / LTV:", sc + (extras.empty() ? "  (raw Ed25519)" : extras), SYS1_COL_SLATE);
        }
    }
    y += 10;

    // 4. Interactive CAD / Content Layers (#layer)
    section("Content Layers (#layer)");
    if (st.layers.empty()) {
        kv("Layers:", "default (no named #layer directives in this document)", SYS1_COL_DARK_GRAY);
    } else {
        for (const auto& lname : st.layers) {
            bool visible = (st.hidden_layers.count(lname) == 0);
            if (y + 22 >= VIEW_Y && y < VIEW_Y + VIEW_H) {
                if (sys1_ui_checkbox(&st.ui, x0 + 6, y, lname.c_str(), &visible)) {
                    if (visible) st.hidden_layers.erase(lname);
                    else st.hidden_layers.insert(lname);
                    ++st.layer_gen;
                }
            }
            y += 22;
        }
    }
    y += 10;

    // 5. Binder Attachments
    section("Binder Attachments (attachments/*.folio)");
    if (st.att_infos.empty()) {
        kv("Attachments:", "None", SYS1_COL_DARK_GRAY);
    } else {
        for (const auto& ai : st.att_infos) {
            char abuf[160];
            std::snprintf(abuf, sizeof(abuf), "%s  (%zu bytes, %zu sigs) — %s",
                          ai.path.c_str(), ai.bytes, ai.sig_count,
                          ai.valid ? "VALID" : "INVALID");
            kv("Child Folio:", abuf, ai.valid ? SYS1_COL_GREEN : SYS1_COL_RED);
        }
    }
    y += 10;

    // 6. Embedded Data, Overlays & Forms
    section("Embedded Data, Overlays & Forms");
    char misc[160];
    std::snprintf(misc, sizeof(misc), "%zu data file(s)  |  %zu overlay(s)  |  %zu form field(s)  |  %zu asset(s)",
                  st.doc.data_files.size(), st.doc.overlays.size(),
                  st.doc.forms ? st.doc.forms->fields.size() : size_t(0),
                  st.doc.assets.size());
    kv("Contents:", misc);
    for (const auto& [dp, db] : st.doc.data_files) {
        kv("  data:", dp + " (" + std::to_string(db.size()) + " bytes)", SYS1_COL_SLATE);
    }
    for (const auto& [op, ob] : st.doc.overlays) {
        kv("  overlay:", op + " (" + std::to_string(ob.size()) + " bytes)", SYS1_COL_SLATE);
    }

    int total_h = (y - start_y) + 36;
    int max_scroll = std::max(0, total_h - VIEW_H);
    st.inspect_scroll_y = std::clamp(st.inspect_scroll_y, 0, max_scroll);
    sys1_reset_clip(&st.app);
    if (max_scroll > 0) {
        sys1_ui_scrollbar_v(&st.ui, 103, W - sb_w, VIEW_Y, VIEW_H, &st.inspect_scroll_y, max_scroll, VIEW_H);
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
    if (sys1_ui_button(&st.ui, tx, 6, 52, 24, "Open", false)) handle_action(st, ACT_OPEN);
    tx += 58;

    if (st.has_doc) {
        if (sys1_ui_button(&st.ui, tx, 6, 24, 24, "<", false)) handle_action(st, ACT_PREV_PAGE);
        tx += 27;
        char pg_buf[32];
        std::snprintf(pg_buf, sizeof(pg_buf), "%d/%zu", st.cur_page + 1, st.doc.pages.size());
        sys1_font_draw_centered_c(&st.app, f_ui, Sys1Rect{tx, 6, 44, 24}, pg_buf, SYS1_COL_BLACK);
        tx += 46;
        if (sys1_ui_button(&st.ui, tx, 6, 24, 24, ">", false)) handle_action(st, ACT_NEXT_PAGE);
        tx += 30;

        // Mode tabs: Page | Reader | Inspect
        if (sys1_ui_tab(&st.ui, tx, 6, 48, 24, "Page", st.mode == VIEW_PAGE)) handle_action(st, ACT_MODE_PAGE);
        tx += 50;
        if (sys1_ui_tab(&st.ui, tx, 6, 58, 24, "Reader", st.mode == VIEW_READER)) handle_action(st, ACT_MODE_READER);
        tx += 60;
        if (sys1_ui_tab(&st.ui, tx, 6, 62, 24, "Inspect", st.mode == VIEW_INSPECT)) handle_action(st, ACT_MODE_INSPECT);
        tx += 68;

        if (st.mode == VIEW_PAGE) {
            if (sys1_ui_button(&st.ui, tx, 6, 22, 24, "-", false)) handle_action(st, ACT_ZOOM_OUT);
            tx += 25;
            if (sys1_ui_button(&st.ui, tx, 6, 32, 24, "Fit", false)) handle_action(st, ACT_ZOOM_FIT);
            tx += 35;
            if (sys1_ui_button(&st.ui, tx, 6, 22, 24, "+", false)) handle_action(st, ACT_ZOOM_IN);
            tx += 28;
        }

        // Right-aligned clickable Security & Integrity Badge (jumps to Inspect)
        bool ok = st.val_report.valid();
        char badge[48];
        if (!ok) {
            std::snprintf(badge, sizeof(badge), "✗ Invalid (%zu)", st.val_report.issues.size());
        } else if (!st.doc.signatures.empty()) {
            std::snprintf(badge, sizeof(badge), "✓ Signed (%zu)", st.doc.signatures.size());
        } else {
            std::snprintf(badge, sizeof(badge), "✓ Valid v1.0");
        }
        int bw = sys1_font_measure(f_bold, badge) + 20;
        int bx = W - bw - 12;
        if (bx > tx + 4) {
            sys1_fill_round_rect_c(&st.app, bx, 7, bw, 22, 4, ok ? SYS1_COL_TINT_GREEN : SYS1_COL_TINT_RED);
            sys1_frame_rect_c(&st.app, bx, 7, bw, 22, ok ? SYS1_COL_GREEN : SYS1_COL_RED, 1);
            sys1_font_draw_centered_c(&st.app, f_bold, Sys1Rect{bx, 7, bw, 22}, badge,
                                      ok ? SYS1_COL_GREEN : SYS1_COL_RED);
            if (st.ui.mouse_pressed &&
                st.ui.mouse_x >= bx && st.ui.mouse_x < bx + bw &&
                st.ui.mouse_y >= 7 && st.ui.mouse_y < 29) {
                handle_action(st, ACT_MODE_INSPECT);
            }
        }
    }

    // --- Main Viewport ---
    sys1_set_clip(&st.app, Sys1Rect{0, VIEW_Y, W, VIEW_H});

    if (!st.has_doc) {
        const char* msg = st.load_error.empty()
                              ? "Drop a .folio or .folio.enc file here or click Open to view."
                              : st.load_error.c_str();
        sys1_font_draw_centered_c(&st.app, f_bold, Sys1Rect{20, VIEW_Y, W - 40, VIEW_H},
                                  msg, st.load_error.empty() ? SYS1_COL_DARK_GRAY : SYS1_COL_RED);
    } else if (st.mode == VIEW_PAGE) {
        ensure_page_rendered(st);
        const int sb_w = 16;
        int content_w = W - sb_w;
        int total_h = st.cache.height + 32;
        int max_scroll = std::max(0, total_h - VIEW_H);
        st.scroll_y = std::clamp(st.scroll_y, 0, max_scroll);

        int px = std::max(12, (content_w - st.cache.width) / 2);
        int py = VIEW_Y + 16 - st.scroll_y;

        sys1_fill_rect_c(&st.app, px + 3, py + 3, st.cache.width, st.cache.height, SYS1_COL_DARK_GRAY);
        sys1_fill_rect_c(&st.app, px, py, st.cache.width, st.cache.height, SYS1_COL_WHITE);
        if (!st.cache.rgb24.empty()) {
            sys1_blit_rgb24(&st.app, px, py, st.cache.width, st.cache.height,
                            st.cache.rgb24.data(), st.cache.width * 3);
        }
        sys1_frame_rect_c(&st.app, px - 1, py - 1, st.cache.width + 2, st.cache.height + 2, SYS1_COL_BLACK, 1);

        sys1_reset_clip(&st.app);
        if (max_scroll > 0) {
            sys1_ui_scrollbar_v(&st.ui, 101, W - sb_w, VIEW_Y, VIEW_H, &st.scroll_y, max_scroll, VIEW_H);
        }
    } else if (st.mode == VIEW_READER) {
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
    } else {
        draw_inspect_view(st, W, VIEW_Y, VIEW_H);
    }

    // --- Status Bar ---
    sys1_reset_clip(&st.app);
    int sb_y = H - SB_H;
    sys1_fill_rect_c(&st.app, 0, sb_y, W, SB_H, SYS1_COL_WHITE);
    sys1_hline_c(&st.app, 0, sb_y, W, SYS1_COL_BLACK);
    if (st.has_doc) {
        const auto& pd = st.doc.manifest.pages[size_t(st.cur_page)];
        const char* mode_lbl = (st.mode == VIEW_PAGE) ? "Page View"
                             : (st.mode == VIEW_READER) ? "Reader (Semantic)"
                             : "Inspector";
        std::string extra;
        if (st.doc.manifest.status) extra += "  |  " + *st.doc.manifest.status;
        if (st.doc.manifest.revision) extra += " " + *st.doc.manifest.revision;
        if (pd.scale) {
            char scb[32];
            std::snprintf(scb, sizeof(scb), "  |  1:%.0f", *pd.scale);
            extra += scb;
        }
        if (!st.hidden_layers.empty()) {
            extra += "  |  " + std::to_string(st.hidden_layers.size()) + " layer(s) hidden";
        }
        char status[320];
        std::snprintf(status, sizeof(status),
                      " %s  |  %.0f×%.0f mm%s  |  %zu nodes  |  sha256:%.12s...",
                      mode_lbl, pd.width, pd.height, extra.c_str(),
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
                        if (st.mode == VIEW_READER) st.reader_scroll_y -= ev.arg1 * 48;
                        else if (st.mode == VIEW_INSPECT) st.inspect_scroll_y -= ev.arg1 * 48;
                        else st.scroll_y -= ev.arg1 * 64;
                        break;
                    case SYS1_EV_KEY_DOWN:
                        if (ev.arg1 == SYS1_KEY_LEFT || ev.arg1 == SYS1_KEY_PAGEUP) {
                            handle_action(st, ACT_PREV_PAGE);
                        } else if (ev.arg1 == SYS1_KEY_RIGHT || ev.arg1 == SYS1_KEY_PAGEDOWN) {
                            handle_action(st, ACT_NEXT_PAGE);
                        } else if (ev.arg1 == SYS1_KEY_UP) {
                            if (st.mode == VIEW_READER) st.reader_scroll_y -= 36;
                            else if (st.mode == VIEW_INSPECT) st.inspect_scroll_y -= 36;
                            else st.scroll_y -= 48;
                        } else if (ev.arg1 == SYS1_KEY_DOWN) {
                            if (st.mode == VIEW_READER) st.reader_scroll_y += 36;
                            else if (st.mode == VIEW_INSPECT) st.inspect_scroll_y += 36;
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
