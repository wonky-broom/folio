// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/render.hpp"

#include <cstring>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FOLIO_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define FOLIO_EXPORT
#endif

namespace {
struct WasmSession {
    std::unique_ptr<folio::Document> doc;
    folio::ValidationReport report;
    folio::ImageBuffer last_img;
    std::string last_json;
};
WasmSession g_sess;
}  // namespace

extern "C" {

FOLIO_EXPORT const char* folio_wasm_open(const uint8_t* data, int len) {
    g_sess = WasmSession{};
    if (!data || len <= 0) {
        g_sess.last_json = R"({"ok":false,"error":"Empty buffer"})";
        return g_sess.last_json.c_str();
    }
    g_sess.report = folio::Document::validate_bytes(data, size_t(len));
    auto res = folio::Document::load_bytes(data, size_t(len));
    if (!res) {
        folio::JsonValue::Object o;
        o["ok"] = false;
        o["error"] = res.error().code + ": " + res.error().message;
        g_sess.last_json = folio::JsonValue(std::move(o)).dump_canonical();
        return g_sess.last_json.c_str();
    }
    g_sess.doc = std::make_unique<folio::Document>(std::move(res.value()));
    const auto& d = *g_sess.doc;

    folio::JsonValue::Object o;
    o["ok"] = true;
    o["valid"] = g_sess.report.valid();
    o["title"] = d.manifest.title;
    o["folio"] = d.manifest.folio;
    o["origin"] = d.manifest.origin;
    o["generator"] = d.manifest.generator;
    o["color_space"] = d.manifest.color_space;
    if (d.manifest.status) o["status"] = *d.manifest.status;
    if (d.manifest.revision) o["revision"] = *d.manifest.revision;
    o["integrity_sha256"] = d.integrity_sha256;
    o["page_count"] = int(d.pages.size());
    o["markdown"] = d.extract_markdown();

    std::set<std::string> layers;
    for (const auto& pg : d.pages) {
        for (const auto& op : pg.ops) {
            if (op.kind == folio::FpgOpKind::Layer && !op.str_arg.empty()) layers.insert(op.str_arg);
        }
    }
    folio::JsonValue::Array lyr;
    for (const auto& l : layers) lyr.emplace_back(l);
    o["layers"] = std::move(lyr);

    folio::JsonValue::Array sigs;
    for (const auto& [name, sj] : d.signatures) {
        auto sr = folio::SignatureRecord::parse_json(sj);
        if (!sr) continue;
        folio::JsonValue::Object so;
        so["signer"] = sr.value().signer;
        so["alg"] = sr.value().alg;
        so["created"] = sr.value().created;
        sigs.emplace_back(std::move(so));
    }
    o["signatures"] = std::move(sigs);

    folio::JsonValue::Array iss_arr;
    for (const auto& iss : g_sess.report.issues) {
        folio::JsonValue::Object io;
        io["code"] = iss.code;
        io["message"] = iss.message;
        iss_arr.emplace_back(std::move(io));
    }
    o["issues"] = std::move(iss_arr);

    g_sess.last_json = folio::JsonValue(std::move(o)).dump_canonical();
    return g_sess.last_json.c_str();
}

FOLIO_EXPORT int folio_wasm_render_page(int page_idx, double dpi, const char* hidden_csv) {
    if (!g_sess.doc || page_idx < 0 || size_t(page_idx) >= g_sess.doc->pages.size()) return 0;
    std::set<std::string> hidden;
    if (hidden_csv && hidden_csv[0]) {
        std::istringstream iss(hidden_csv);
        std::string item;
        while (std::getline(iss, item, ',')) {
            if (!item.empty()) hidden.insert(item);
        }
    }
    auto img = folio::render_page(*g_sess.doc, size_t(page_idx), dpi, hidden);
    if (!img) return 0;
    g_sess.last_img = std::move(img.value());
    return 1;
}

FOLIO_EXPORT const uint8_t* folio_wasm_rgba_ptr() { return g_sess.last_img.rgba.data(); }
FOLIO_EXPORT int folio_wasm_rgba_width() { return g_sess.last_img.width; }
FOLIO_EXPORT int folio_wasm_rgba_height() { return g_sess.last_img.height; }
FOLIO_EXPORT void folio_wasm_close() { g_sess = WasmSession{}; }

}  // extern "C"
