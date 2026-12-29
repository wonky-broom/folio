// SPDX-License-Identifier: Apache-2.0
#include "folio/folio_c.h"
#include "folio/folio.hpp"
#include "folio/markdown.hpp"
#include "folio/math.hpp"

#include "stb_truetype.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

struct FolioBuilder {
    folio::Document doc;
};

namespace {

std::string now_utc_iso() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

void set_err(char* buf, size_t cap, const std::string& msg) {
    if (buf && cap > 0) std::snprintf(buf, cap, "%s", msg.c_str());
}

bool valid_page(FolioBuilder* b, int page_idx) {
    return b && page_idx >= 0 && size_t(page_idx) < b->doc.pages.size();
}

}  // namespace

extern "C" {

int folio_export_markdown_file(const char* markdown_utf8,
                               const char* title,
                               const char* author,
                               const char* out_path,
                               char* err_buf,
                               size_t err_cap) {
    if (!markdown_utf8 || !out_path || out_path[0] == '\0') {
        set_err(err_buf, err_cap, "Invalid markdown or output path");
        return 0;
    }
    folio::MarkdownOptions opts;
    if (title && title[0] != '\0') opts.title = title;
    if (author && author[0] != '\0') opts.author = author;
    opts.created = now_utc_iso();

    auto doc = folio::compile_markdown(markdown_utf8, opts);
    auto st = doc.save_file(out_path);
    if (!st) {
        set_err(err_buf, err_cap, st.error().code + ": " + st.error().message);
        return 0;
    }
    return 1;
}

int folio_validate_file_c(const char* path, char* err_buf, size_t err_cap) {
    if (!path || path[0] == '\0') {
        set_err(err_buf, err_cap, "Empty path");
        return 0;
    }
    auto rep = folio::Document::validate_file(path);
    if (rep.valid()) return 1;
    if (!rep.issues.empty()) {
        set_err(err_buf, err_cap, rep.issues[0].code + ": " + rep.issues[0].message);
    } else {
        set_err(err_buf, err_cap, "Validation failed");
    }
    return 0;
}

FolioBuilder* folio_builder_new(const char* title,
                                const char* author,
                                const char* lang,
                                const char* generator) {
    auto* b = new FolioBuilder();
    std::string t = (title && title[0]) ? title : "Untitled Document";
    b->doc.manifest.id = "urn:folio:sha256:" + folio::Sha256::hex(t + now_utc_iso()).substr(0, 16);
    b->doc.manifest.title = t;
    b->doc.manifest.authors = {(author && author[0]) ? author : "System 1"};
    b->doc.manifest.lang = (lang && lang[0]) ? lang : "en";
    b->doc.manifest.created = now_utc_iso();
    b->doc.manifest.origin = "native";
    b->doc.manifest.generator = (generator && generator[0]) ? generator : "libfolio 1.0";
    b->doc.manifest.color_space = "srgb";
    b->doc.semantic.id = "root";
    b->doc.semantic.type = "doc";
    return b;
}

void folio_builder_free(FolioBuilder* b) {
    delete b;
}

void folio_builder_add_font_bytes(FolioBuilder* b,
                                  const char* font_id,
                                  const char* family,
                                  const char* style,
                                  int weight,
                                  const void* ttf_bytes,
                                  size_t ttf_len) {
    if (!b || !font_id || !ttf_bytes || ttf_len == 0) return;
    const auto* ptr = static_cast<const uint8_t*>(ttf_bytes);
    std::vector<uint8_t> bytes(ptr, ptr + ttf_len);
    std::string ext = (ttf_len >= 4 && std::memcmp(ptr, "OTTO", 4) == 0) ? "otf" : "ttf";
    std::string asset = b->doc.add_asset(ext, std::move(bytes));
    b->doc.manifest.fonts[font_id] = folio::FontDescriptor{
        asset,
        (family && family[0]) ? family : "Sans",
        (style && style[0]) ? style : "normal",
        weight > 0 ? weight : 400
    };
}

int folio_builder_add_image_file(FolioBuilder* b,
                                 const char* file_path,
                                 char* out_asset_path,
                                 size_t out_cap) {
    if (!b || !file_path || !file_path[0]) return 0;
    std::ifstream ifs(file_path, std::ios::binary | std::ios::ate);
    if (!ifs) return 0;
    auto sz = ifs.tellg();
    if (sz < 8) return 0;
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) return 0;

    std::string ext;
    static constexpr uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(bytes.data(), kPng, 8) == 0) {
        ext = "png";
    } else if (bytes[0] == 0xFF && bytes[1] == 0xD8) {
        ext = "jpg";
    } else {
        return 0;
    }
    std::string asset = b->doc.add_asset(ext, std::move(bytes));
    if (out_asset_path && out_cap > 0) {
        std::snprintf(out_asset_path, out_cap, "%s", asset.c_str());
    }
    return 1;
}

void folio_builder_add_data(FolioBuilder* b,
                            const char* data_path,
                            const void* bytes,
                            size_t len) {
    if (!b || !data_path || !bytes || len == 0) return;
    const auto* ptr = static_cast<const uint8_t*>(bytes);
    b->doc.data_files[data_path] = std::vector<uint8_t>(ptr, ptr + len);
}

void folio_builder_set_lifecycle(FolioBuilder* b,
                                 const char* status,
                                 const char* revision,
                                 const char* supersedes) {
    if (!b) return;
    if (status && status[0]) b->doc.manifest.status = status;
    if (revision && revision[0]) b->doc.manifest.revision = revision;
    if (supersedes && supersedes[0]) b->doc.manifest.supersedes = supersedes;
}

void folio_builder_set_font_embed_mode(FolioBuilder* b, int mode) {
    if (!b) return;
    if (mode == FOLIO_FONT_EMBED_EDITABLE) b->doc.font_embed_mode = folio::FontEmbedMode::Editable;
    else if (mode == FOLIO_FONT_EMBED_FULL) b->doc.font_embed_mode = folio::FontEmbedMode::Full;
    else b->doc.font_embed_mode = folio::FontEmbedMode::Subset;
}

int folio_extract_source_or_markdown(const char* folio_path,
                                     char** out_utf8,
                                     size_t* out_len,
                                     int* out_from_source,
                                     char* err_buf,
                                     size_t err_cap) {
    if (out_utf8) *out_utf8 = nullptr;
    if (out_len) *out_len = 0;
    if (out_from_source) *out_from_source = 0;
    if (!folio_path || !folio_path[0] || !out_utf8) {
        set_err(err_buf, err_cap, "Invalid arguments");
        return 0;
    }
    auto res = folio::Document::load_file(folio_path);
    if (!res) {
        set_err(err_buf, err_cap, "[" + res.error().code + "] " + res.error().message);
        return 0;
    }
    const auto& doc = res.value();
    std::string text;
    auto it = doc.data_files.find("data/source.md");
    if (it != doc.data_files.end() && !it->second.empty()) {
        text.assign(reinterpret_cast<const char*>(it->second.data()), it->second.size());
        if (out_from_source) *out_from_source = 1;
    } else {
        text = doc.extract_markdown();
        if (out_from_source) *out_from_source = 0;
    }
    char* buf = static_cast<char*>(std::malloc(text.size() + 1));
    if (!buf) {
        set_err(err_buf, err_cap, "Out of memory");
        return 0;
    }
    if (!text.empty()) std::memcpy(buf, text.data(), text.size());
    buf[text.size()] = '\0';
    *out_utf8 = buf;
    if (out_len) *out_len = text.size();
    return 1;
}

int folio_builder_add_page(FolioBuilder* b, double width_mm, double height_mm) {
    if (!b) return -1;
    int idx = static_cast<int>(b->doc.pages.size());
    char pbuf[32];
    std::snprintf(pbuf, sizeof(pbuf), "pages/%04d.fpg", idx + 1);
    b->doc.manifest.pages.push_back(folio::PageDescriptor{pbuf, width_mm, height_mm, 0.0, std::nullopt});
    b->doc.pages.emplace_back();
    return idx;
}

void folio_builder_add_node(FolioBuilder* b,
                            const char* id,
                            const char* type,
                            const char* text,
                            const char* alt) {
    if (!b || !id || !type) return;
    folio::SemanticNode n;
    n.id = id;
    n.type = type;
    if (text && text[0]) n.text = text;
    if (alt && alt[0]) n.alt = alt;
    b->doc.semantic.children.push_back(std::move(n));
}

void folio_builder_add_math_node(FolioBuilder* b,
                                 const char* id,
                                 const char* latex,
                                 int display,
                                 const char* alt) {
    if (!b || !id || !latex || !latex[0]) return;
    folio::SemanticNode n;
    n.id = id;
    n.type = "math";
    n.latex = latex;
    n.display = (display != 0);
    if (alt && alt[0]) n.alt = alt;
    b->doc.semantic.children.push_back(std::move(n));
}

double folio_page_math(FolioBuilder* b, int page_idx,
                       const char* node_id, const char* font_id,
                       double size_mm, double x, double baseline_y,
                       double r, double g, double bl, double a,
                       const char* latex, int display) {
    if (!valid_page(b, page_idx) || !font_id || !latex || !latex[0]) return 0.0;
    auto m = folio::render_latex_math(b->doc, size_t(page_idx),
                                      node_id ? node_id : "",
                                      font_id, size_mm, x, baseline_y,
                                      r, g, bl, a, latex, display != 0);
    return m.width_mm;
}

double folio_measure_text_mm(FolioBuilder* b, const char* font_id,
                             double size_mm, const char* utf8_text) {
    if (!b || !font_id || !utf8_text || !utf8_text[0]) return 0.0;
    std::string_view sv(utf8_text);
    auto fit = b->doc.manifest.fonts.find(font_id);
    if (fit == b->doc.manifest.fonts.end()) return double(sv.size()) * size_mm * 0.45;
    auto ait = b->doc.assets.find(fit->second.asset);
    if (ait == b->doc.assets.end() || ait->second.size() < 16) return double(sv.size()) * size_mm * 0.45;
    stbtt_fontinfo fi{};
    if (!stbtt_InitFont(&fi, ait->second.data(), 0)) return double(sv.size()) * size_mm * 0.45;
    float scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(size_mm));
    double w = 0.0;
    size_t pos = 0;
    int prev_gid = 0;
    while (pos < sv.size()) {
        unsigned char c = static_cast<unsigned char>(sv[pos++]);
        uint32_t cp = 0;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0 && pos < sv.size())
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(sv[pos++]) & 0x3F);
        else if ((c & 0xF0) == 0xE0 && pos + 1 < sv.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(sv[pos]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(sv[pos + 1]) & 0x3F);
            pos += 2;
        } else if ((c & 0xF8) == 0xF0 && pos + 2 < sv.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(sv[pos]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(sv[pos + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(sv[pos + 2]) & 0x3F);
            pos += 3;
        } else cp = 0xFFFD;
        int gid = stbtt_FindGlyphIndex(&fi, int(cp));
        if (prev_gid != 0) w += double(stbtt_GetGlyphKernAdvance(&fi, prev_gid, gid)) * double(scale);
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&fi, gid, &adv, &lsb);
        w += double(adv) * double(scale);
        prev_gid = gid;
    }
    return w;
}

void folio_builder_add_index(FolioBuilder* b,
                             const char* node_id,
                             int page_1idx,
                             double x_mm, double y_mm, double w_mm, double h_mm) {
    if (!b || !node_id) return;
    b->doc.index.nodes[node_id].push_back(folio::NodeSpan{page_1idx, x_mm, y_mm, w_mm, h_mm});
}

void folio_page_artifact(FolioBuilder* b, int page_idx, const char* role) {
    if (!valid_page(b, page_idx) || !role) return;
    b->doc.pages[size_t(page_idx)].ops.push_back(folio::FpgOp{folio::FpgOpKind::Artifact, 0, role, "", {}, {}});
}

void folio_page_node(FolioBuilder* b, int page_idx, const char* node_id) {
    if (!valid_page(b, page_idx) || !node_id) return;
    b->doc.pages[size_t(page_idx)].ops.push_back(folio::FpgOp{folio::FpgOpKind::Node, 0, node_id, "", {}, {}});
}

void folio_page_layer(FolioBuilder* b, int page_idx, const char* layer_name) {
    if (!valid_page(b, page_idx) || !layer_name || !layer_name[0]) return;
    b->doc.pages[size_t(page_idx)].ops.push_back(folio::FpgOp{folio::FpgOpKind::Layer, 0, layer_name, "", {}, {}});
}

void folio_page_set_scale(FolioBuilder* b, int page_idx, double scale) {
    if (!valid_page(b, page_idx) || scale <= 0.0) return;
    b->doc.manifest.pages[size_t(page_idx)].scale = scale;
}

void folio_page_fill_rect(FolioBuilder* b, int page_idx,
                          double x, double y, double w, double h,
                          double r, double g, double bl, double a) {
    if (!valid_page(b, page_idx)) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {r, g, bl, a}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});
}

void folio_page_stroke_rect(FolioBuilder* b, int page_idx,
                            double x, double y, double w, double h,
                            double lw, double r, double g, double bl, double a) {
    if (!valid_page(b, page_idx)) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {r, g, bl, a}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {lw}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
}

void folio_page_line(FolioBuilder* b, int page_idx,
                     double x1, double y1, double x2, double y2,
                     double lw, double r, double g, double bl, double a) {
    if (!valid_page(b, page_idx)) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {r, g, bl, a}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {lw}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {x1, y1}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {x2, y2}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
}

void folio_page_circle(FolioBuilder* b, int page_idx,
                       double cx, double cy, double radius,
                       int filled, double lw,
                       double r, double g, double bl, double a) {
    if (!valid_page(b, page_idx) || radius <= 0.0) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    constexpr double k = 0.5522847498;
    double kr = k * radius;
    if (filled) {
        ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {r, g, bl, a}, {}});
    } else {
        ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {r, g, bl, a}, {}});
        ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {lw}, {}});
    }
    ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {cx + radius, cy}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::CurveTo, 0, "", "", {cx + radius, cy + kr, cx + kr, cy + radius, cx, cy + radius}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::CurveTo, 0, "", "", {cx - kr, cy + radius, cx - radius, cy + kr, cx - radius, cy}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::CurveTo, 0, "", "", {cx - radius, cy - kr, cx - kr, cy - radius, cx, cy - radius}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::CurveTo, 0, "", "", {cx + kr, cy - radius, cx + radius, cy - kr, cx + radius, cy}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::ClosePath, 0, "", "", {}, {}});
    ops.push_back(folio::FpgOp{filled ? folio::FpgOpKind::DoFill : folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
}

void folio_page_text(FolioBuilder* b, int page_idx,
                     const char* font_id, double size_mm,
                     double x, double y,
                     double r, double g, double bl, double a,
                     const char* utf8_text) {
    if (!valid_page(b, page_idx) || !font_id || !utf8_text || !utf8_text[0]) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Font, 0, font_id, "", {size_mm}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {r, g, bl, a}, {}});
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Text, 0, "", utf8_text, {x, y}, {}});
}

void folio_page_image(FolioBuilder* b, int page_idx,
                      const char* asset_path,
                      double x, double y, double w, double h) {
    if (!valid_page(b, page_idx) || !asset_path || !asset_path[0]) return;
    auto& ops = b->doc.pages[size_t(page_idx)].ops;
    ops.push_back(folio::FpgOp{folio::FpgOpKind::Image, 0, asset_path, "", {x, y, w, h}, {}});
}

int folio_builder_save(FolioBuilder* b, const char* out_path, char* err_buf, size_t err_cap) {
    if (!b || !out_path || !out_path[0]) {
        set_err(err_buf, err_cap, "Invalid builder or output path");
        return 0;
    }
    auto st = b->doc.save_file(out_path);
    if (!st) {
        set_err(err_buf, err_cap, st.error().code + ": " + st.error().message);
        return 0;
    }
    return 1;
}

}  // extern "C"
