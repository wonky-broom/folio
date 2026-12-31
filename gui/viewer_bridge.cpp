// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/odt.hpp"
#include "folio/render.hpp"
#include "folio_markups_core.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct ViewerSession {
    std::unique_ptr<folio::Document> doc;
    folio::ValidationReport report;
    folio::ImageBuffer last_img;
    bool encrypted = false;
    std::string last_json;
    std::string last_error;
};

std::string now_utc_iso() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

void collect_node_texts(const folio::SemanticNode& node, std::map<std::string, std::string>& out) {
    if (!node.id.empty()) {
        std::string combined;
        if (node.text && !node.text->empty()) {
            combined = *node.text;
        } else if (node.latex && !node.latex->empty()) {
            combined = *node.latex;
        } else if (node.alt && !node.alt->empty()) {
            combined = *node.alt;
        }
        if (!combined.empty()) {
            out[node.id] = std::move(combined);
        }
    }
    for (const auto& ch : node.children) {
        collect_node_texts(ch, out);
    }
}

bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out, std::string& err) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        err = "Failed to open file: " + path;
        return false;
    }
    ifs.seekg(0, std::ios::end);
    std::streamoff sz = ifs.tellg();
    if (sz < 0) {
        err = "Failed to determine file size: " + path;
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(out.data()), sz)) {
        err = "Failed to read file: " + path;
        return false;
    }
    return true;
}

bool is_folio_encrypted(const std::vector<uint8_t>& bytes) {
    return bytes.size() >= 8 && std::memcmp(bytes.data(), "FOLIOENC", 8) == 0;
}

std::string build_open_json(const ViewerSession& s, bool encrypted, size_t extra_hits = 0) {
    const auto& d = *s.doc;
    folio::JsonValue::Object o;
    o["ok"] = true;
    o["valid"] = s.report.valid();
    o["encrypted"] = encrypted;
    if (extra_hits > 0) o["hits"] = int(extra_hits);
    o["title"] = d.manifest.title;
    o["id"] = d.manifest.id;
    o["folio"] = d.manifest.folio;
    o["lang"] = d.manifest.lang;
    o["created"] = d.manifest.created;
    o["origin"] = d.manifest.origin;
    o["generator"] = d.manifest.generator;
    o["color_space"] = d.manifest.color_space;
    if (d.manifest.description) o["description"] = *d.manifest.description;
    if (d.manifest.rights) o["rights"] = *d.manifest.rights;
    if (d.manifest.status) o["status"] = *d.manifest.status;
    if (d.manifest.revision) o["revision"] = *d.manifest.revision;
    if (d.manifest.supersedes) o["supersedes"] = *d.manifest.supersedes;
    o["font_embedding"] = d.manifest.font_embedding ? *d.manifest.font_embedding : std::string("subset");
    o["integrity_sha256"] = d.integrity_sha256;
    o["assets_count"] = int(d.assets.size());
    o["fonts_count"] = int(d.manifest.fonts.size());
    o["page_count"] = int(d.pages.size());
    o["text"] = d.extract_text();
    o["markdown"] = d.extract_markdown();

    folio::JsonValue::Array authors;
    for (const auto& a : d.manifest.authors) authors.emplace_back(a);
    o["authors"] = std::move(authors);

    folio::JsonValue::Array pages;
    for (size_t pi = 0; pi < d.manifest.pages.size(); ++pi) {
        const auto& p = d.manifest.pages[pi];
        folio::JsonValue::Object po;
        po["path"] = p.path;
        po["width_mm"] = p.width;
        po["height_mm"] = p.height;
        if (p.scale) po["scale"] = *p.scale;

        // Extract deduplicated CAD snap vertices (endpoints & rect corners) from .fpg ops
        folio::JsonValue::Array snaps;
        if (pi < d.pages.size()) {
            std::set<std::pair<int, int>> seen;
            auto add_pt = [&](double x, double y) {
                if (x < 0.0 || y < 0.0 || x > p.width || y > p.height) return;
                int kx = int(std::lround(x * 10.0));
                int ky = int(std::lround(y * 10.0));
                if (seen.insert({kx, ky}).second && snaps.size() < 4000) {
                    folio::JsonValue::Array pt;
                    pt.emplace_back(std::round(x * 100.0) / 100.0);
                    pt.emplace_back(std::round(y * 100.0) / 100.0);
                    snaps.emplace_back(std::move(pt));
                }
            };
            for (const auto& op : d.pages[pi].ops) {
                if ((op.kind == folio::FpgOpKind::MoveTo || op.kind == folio::FpgOpKind::LineTo) && op.nums.size() >= 2) {
                    add_pt(op.nums[0], op.nums[1]);
                } else if (op.kind == folio::FpgOpKind::Rect && op.nums.size() >= 4) {
                    double rx = op.nums[0], ry = op.nums[1], rw = op.nums[2], rh = op.nums[3];
                    add_pt(rx, ry);
                    add_pt(rx + rw, ry);
                    add_pt(rx, ry + rh);
                    add_pt(rx + rw, ry + rh);
                } else if (op.kind == folio::FpgOpKind::CurveTo && op.nums.size() >= 6) {
                    add_pt(op.nums[4], op.nums[5]);
                }
            }
        }
        po["snap_points"] = std::move(snaps);
        pages.emplace_back(std::move(po));
    }
    o["pages"] = std::move(pages);

    // Collect clickable hyperlinks (external https/mailto + internal #node_id jumps)
    folio::JsonValue::Array links;
    auto collect_links = [&](const folio::SemanticNode& n, auto& self_ref) -> void {
        if (n.href && !n.href->empty()) {
            auto it = d.index.nodes.find(n.id);
            if (it != d.index.nodes.end()) {
                int target_page = 0;
                double target_y = 0.0;
                if (n.href->size() > 1 && (*n.href)[0] == '#') {
                    std::string tid = n.href->substr(1);
                    auto tit = d.index.nodes.find(tid);
                    if (tit != d.index.nodes.end() && !tit->second.empty()) {
                        target_page = tit->second.front().page;
                        target_y = tit->second.front().y;
                    }
                }
                for (const auto& sp : it->second) {
                    folio::JsonValue::Object lo;
                    lo["page"] = sp.page;
                    lo["x"] = sp.x;
                    lo["y"] = sp.y;
                    lo["w"] = sp.w;
                    lo["h"] = sp.h;
                    lo["href"] = *n.href;
                    if (target_page > 0) {
                        lo["target_page"] = target_page;
                        lo["target_y"] = target_y;
                    }
                    links.emplace_back(std::move(lo));
                }
            }
        }
        for (const auto& ch : n.children) self_ref(ch, self_ref);
    };
    collect_links(d.semantic, collect_links);
    o["links"] = std::move(links);

    std::set<std::string> layers;
    for (const auto& pg : d.pages) {
        for (const auto& op : pg.ops) {
            if (op.kind == folio::FpgOpKind::Layer && !op.str_arg.empty()) {
                layers.insert(op.str_arg);
            }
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
        so["file"] = name;
        so["signer"] = sr.value().signer;
        so["alg"] = sr.value().alg;
        so["created"] = sr.value().created;
        so["has_timestamp"] = sr.value().timestamp_token_b64.has_value();
        so["cert_chain_count"] = int(sr.value().cert_chain_b64.size());
        if (!sr.value().scope_pages.empty()) {
            folio::JsonValue::Array sp;
            for (int p : sr.value().scope_pages) sp.emplace_back(p);
            so["scope_pages"] = std::move(sp);
        } else {
            so["scope"] = std::string("document");
        }
        if (sr.value().field_id) so["field_id"] = *sr.value().field_id;
        if (!sr.value().witness_of.empty()) {
            folio::JsonValue::Array wo;
            for (const auto& h : sr.value().witness_of) wo.emplace_back(h);
            so["witness_of"] = std::move(wo);
        }
        // Only expose visual ink when archive validation passed (SPEC §11: never render unverified ink)
        if (s.report.valid() && !sr.value().ink.empty()) {
            folio::JsonValue::Array strokes;
            for (const auto& stroke : sr.value().ink) {
                folio::JsonValue::Array pts;
                for (const auto& pt : stroke) {
                    folio::JsonValue::Array xy;
                    xy.emplace_back(pt[0]);
                    xy.emplace_back(pt[1]);
                    pts.emplace_back(std::move(xy));
                }
                strokes.emplace_back(std::move(pts));
            }
            so["ink"] = std::move(strokes);
        }
        sigs.emplace_back(std::move(so));
    }
    o["signatures"] = std::move(sigs);

    folio::JsonValue::Array form_fields;
    if (d.forms) {
        for (const auto& f : d.forms->fields) {
            folio::JsonValue::Object fo;
            fo["id"] = f.id;
            fo["type"] = f.type;
            fo["page"] = f.page;
            folio::JsonValue::Array bb;
            for (double v : f.bbox) bb.emplace_back(v);
            fo["bbox"] = std::move(bb);
            fo["required"] = f.required;
            if (f.min_val) fo["min_val"] = *f.min_val;
            if (f.max_val) fo["max_val"] = *f.max_val;
            if (f.max_length) fo["max_length"] = *f.max_length;
            if (f.formula) fo["formula"] = *f.formula;
            if (!f.options.empty()) {
                folio::JsonValue::Array opts;
                for (const auto& opv : f.options) opts.emplace_back(opv);
                fo["options"] = std::move(opts);
            }
            form_fields.emplace_back(std::move(fo));
        }
    }
    o["forms"] = std::move(form_fields);

    folio::JsonValue::Array atts;
    for (const auto& [ap, abytes] : d.attachments) {
        folio::JsonValue::Object ao;
        ao["path"] = ap;
        ao["bytes"] = int(abytes.size());
        ao["valid"] = folio::Document::validate_bytes(abytes.data(), abytes.size()).valid();
        auto child = folio::Document::load_bytes(abytes.data(), abytes.size());
        ao["sig_count"] = child ? int(child.value().signatures.size()) : 0;
        atts.emplace_back(std::move(ao));
    }
    o["attachments"] = std::move(atts);

    folio::JsonValue::Array ovs;
    for (const auto& [op, _] : d.overlays) ovs.emplace_back(op);
    o["overlays"] = std::move(ovs);

    // Parsed live markups from overlays/*.json
    auto markups = folio_studio::load_markups_from_doc(d);
    folio::JsonValue::Array mk_arr;
    for (const auto& m : markups) {
        mk_arr.emplace_back(folio_studio::markup_to_json(m));
    }
    o["markups"] = std::move(mk_arr);

    folio::JsonValue::Array data_files;
    for (const auto& [dp, _] : d.data_files) data_files.emplace_back(dp);
    o["data_files"] = std::move(data_files);

    folio::JsonValue::Array iss_arr;
    for (const auto& iss : s.report.issues) {
        folio::JsonValue::Object io;
        io["code"] = iss.code;
        io["message"] = iss.message;
        io["severity"] = (iss.severity == folio::ValidationIssue::Severity::Error)
                             ? std::string("error")
                             : std::string("warning");
        iss_arr.emplace_back(std::move(io));
    }
    o["issues"] = std::move(iss_arr);

    std::map<std::string, std::string> node_texts;
    collect_node_texts(d.semantic, node_texts);
    folio::JsonValue::Array nodes_arr;
    for (const auto& [nid, spans] : d.index.nodes) {
        auto it = node_texts.find(nid);
        std::string txt = (it != node_texts.end()) ? it->second : "";
        for (const auto& sp : spans) {
            folio::JsonValue::Object no;
            no["id"] = nid;
            no["page"] = sp.page;
            no["x"] = sp.x;
            no["y"] = sp.y;
            no["w"] = sp.w;
            no["h"] = sp.h;
            no["text"] = txt;
            nodes_arr.emplace_back(std::move(no));
        }
    }
    o["nodes"] = std::move(nodes_arr);

    return folio::JsonValue(std::move(o)).dump_canonical();
}

const char* return_error(ViewerSession* s, const std::string& msg) {
    folio::JsonValue::Object o;
    o["ok"] = false;
    o["error"] = msg;
    s->last_error = msg;
    s->last_json = folio::JsonValue(std::move(o)).dump_canonical();
    return s->last_json.c_str();
}

const char* save_and_refresh(ViewerSession* s, const std::string& out_path, size_t extra_hits = 0) {
    auto st = s->doc->save_file(out_path);
    if (!st) return return_error(s, st.error().code + ": " + st.error().message);
    s->report = folio::Document::validate_file(out_path);
    s->encrypted = false;
    s->last_json = build_open_json(*s, false, extra_hits);
    return s->last_json.c_str();
}

}  // namespace

extern "C" {

void* folio_viewer_create() {
    return new ViewerSession();
}

void folio_viewer_destroy(void* handle) {
    delete static_cast<ViewerSession*>(handle);
}

const char* folio_viewer_open(void* handle, const char* path, const char* passphrase) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s) return R"({"ok":false,"error":"Null handle"})";
    *s = ViewerSession{};

    if (!path || !path[0]) return return_error(s, "Empty path");

    std::vector<uint8_t> raw;
    std::string io_err;
    if (!read_file_bytes(path, raw, io_err)) return return_error(s, io_err);

    bool encrypted = false;
    std::vector<uint8_t> doc_bytes;
    if (is_folio_encrypted(raw)) {
        encrypted = true;
        if (!passphrase || !passphrase[0]) {
            folio::JsonValue::Object o;
            o["ok"] = false;
            o["needs_passphrase"] = true;
            o["error"] = "Encrypted .folio.enc archive requires a passphrase.";
            s->last_json = folio::JsonValue(std::move(o)).dump_canonical();
            return s->last_json.c_str();
        }
        auto dec = folio::decrypt_folio_bytes(raw.data(), raw.size(), passphrase);
        if (!dec) {
            folio::JsonValue::Object o;
            o["ok"] = false;
            o["needs_passphrase"] = true;
            o["error"] = dec.error().code + ": " + dec.error().message;
            s->last_json = folio::JsonValue(std::move(o)).dump_canonical();
            return s->last_json.c_str();
        }
        doc_bytes = std::move(dec.value());
    } else {
        doc_bytes = std::move(raw);
    }

    s->report = folio::Document::validate_bytes(doc_bytes.data(), doc_bytes.size());
    auto res = folio::Document::load_bytes(doc_bytes.data(), doc_bytes.size());
    if (!res) return return_error(s, res.error().code + ": " + res.error().message);

    s->doc = std::make_unique<folio::Document>(std::move(res.value()));
    s->encrypted = encrypted;
    s->last_json = build_open_json(*s, encrypted);
    return s->last_json.c_str();
}

int folio_viewer_render_page(void* handle, int page_idx, double dpi, const char* hidden_csv) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || page_idx < 0 || size_t(page_idx) >= s->doc->pages.size()) return 0;
    std::set<std::string> hidden;
    if (hidden_csv && hidden_csv[0]) {
        std::istringstream iss(hidden_csv);
        std::string item;
        while (std::getline(iss, item, ',')) {
            if (!item.empty()) hidden.insert(item);
        }
    }
    auto img = folio::render_page(*s->doc, size_t(page_idx), dpi, hidden);
    if (!img) {
        s->last_error = img.error().code + ": " + img.error().message;
        return 0;
    }
    s->last_img = std::move(img.value());
    return 1;
}

const uint8_t* folio_viewer_rgba_ptr(void* handle) {
    auto* s = static_cast<ViewerSession*>(handle);
    return (s && !s->last_img.rgba.empty()) ? s->last_img.rgba.data() : nullptr;
}

int folio_viewer_rgba_width(void* handle) {
    auto* s = static_cast<ViewerSession*>(handle);
    return s ? s->last_img.width : 0;
}

int folio_viewer_rgba_height(void* handle) {
    auto* s = static_cast<ViewerSession*>(handle);
    return s ? s->last_img.height : 0;
}

int folio_viewer_export_png(void* handle, int page_idx, double dpi, const char* hidden_csv, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !out_path || page_idx < 0 || size_t(page_idx) >= s->doc->pages.size()) return 0;
    std::set<std::string> hidden;
    if (hidden_csv && hidden_csv[0]) {
        std::istringstream iss(hidden_csv);
        std::string item;
        while (std::getline(iss, item, ',')) {
            if (!item.empty()) hidden.insert(item);
        }
    }
    auto img = folio::render_page(*s->doc, size_t(page_idx), dpi, hidden);
    if (!img) {
        s->last_error = img.error().code + ": " + img.error().message;
        return 0;
    }
    auto st = img.value().save_png(out_path);
    if (!st) {
        s->last_error = st.error().code + ": " + st.error().message;
        return 0;
    }
    return 1;
}

int folio_viewer_export_pwg(void* handle, int dpi, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !out_path) return 0;
    auto st = folio::export_pwg_raster(*s->doc, out_path, dpi);
    if (!st) {
        s->last_error = st.error().code + ": " + st.error().message;
        return 0;
    }
    return 1;
}

int folio_viewer_export_pdf(void* handle, const char* hidden_layers_csv, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !out_path) return 0;
    std::set<std::string> hidden;
    if (hidden_layers_csv && hidden_layers_csv[0]) {
        std::istringstream iss(hidden_layers_csv);
        std::string item;
        while (std::getline(iss, item, ',')) {
            if (!item.empty()) hidden.insert(item);
        }
    }
    auto st = folio::export_pdf(*s->doc, out_path, hidden);
    if (!st) {
        s->last_error = st.error().code + ": " + st.error().message;
        return 0;
    }
    return 1;
}

int folio_viewer_extract_attachment(void* handle, const char* att_path, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !att_path || !out_path) return 0;
    auto it = s->doc->attachments.find(att_path);
    if (it == s->doc->attachments.end()) {
        s->last_error = "Attachment not found";
        return 0;
    }
    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        s->last_error = "Failed to open output file";
        return 0;
    }
    ofs.write(reinterpret_cast<const char*>(it->second.data()), static_cast<std::streamsize>(it->second.size()));
    return ofs.good() ? 1 : 0;
}

const char* folio_viewer_save_revision(void* handle, const char* markups_json, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !out_path) return R"({"ok":false,"error":"Invalid arguments"})";
    auto old_overlays = s->doc->overlays;
    auto items = folio_studio::parse_markups_json_array(markups_json ? markups_json : "");
    size_t redacted = folio_studio::apply_staged_redactions(*s->doc, items);
    folio_studio::save_markups_to_doc(*s->doc, items);
    // Only clear prior signatures if the document was actually mutated (redactions or overlay changes).
    // Pressing Save / Save As on an unmodified signed document preserves all Ed25519 signatures!
    if (redacted > 0 || s->doc->overlays != old_overlays) {
        s->doc->signatures.clear();
    }
    return save_and_refresh(s, out_path, redacted);
}

const char* folio_viewer_flatten_markups(void* handle, const char* markups_json, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !out_path) return R"({"ok":false,"error":"Invalid arguments"})";
    auto items = folio_studio::parse_markups_json_array(markups_json ? markups_json : "");
    folio_studio::flatten_markups_into_fpg(*s->doc, items);
    s->doc->signatures.clear();
    return save_and_refresh(s, out_path);
}

const char* folio_viewer_redact_text(void* handle, const char* needle, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !needle || !needle[0] || !out_path) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    size_t hits = 0;
    auto st = s->doc->redact_text(needle, true, &hits);
    if (!st) return return_error(s, st.error().code + ": " + st.error().message);
    return save_and_refresh(s, out_path, hits);
}

int folio_viewer_keygen(const char* secret_path, const char* public_path) {
    if (!secret_path || !public_path) return 0;
    auto kp = folio::Ed25519KeyPair::generate();
    if (!kp) return 0;
    auto s1 = kp.value().save_secret_key_file(secret_path);
    auto s2 = kp.value().save_public_key_file(public_path);
    return (s1.ok() && s2.ok()) ? 1 : 0;
}

const char* folio_viewer_sign(void* handle,
                              const char* secret_key_path,
                              const char* signer_name,
                              int flatten,
                              const char* markups_json,
                              const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !secret_key_path || !signer_name || !out_path) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    if (flatten) {
        auto items = folio_studio::parse_markups_json_array(markups_json ? markups_json : "");
        folio_studio::flatten_markups_into_fpg(*s->doc, items);
        s->doc->signatures.clear();
    }
    auto kp = folio::Ed25519KeyPair::load_secret_key_file(secret_key_path);
    if (!kp) return return_error(s, kp.error().code + ": " + kp.error().message);
    folio::Ed25519Signer signer(kp.value());
    auto st = s->doc->sign(signer, signer_name, now_utc_iso());
    if (!st) return return_error(s, st.error().code + ": " + st.error().message);
    return save_and_refresh(s, out_path);
}

int folio_viewer_encrypt_file(const char* in_path, const char* out_path, const char* passphrase) {
    if (!in_path || !out_path || !passphrase || !passphrase[0]) return 0;
    auto st = folio::encrypt_folio_file(in_path, out_path, passphrase);
    return st.ok() ? 1 : 0;
}

const char* folio_viewer_attach_folio(void* handle, const char* child_path, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !child_path || !out_path) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    std::vector<uint8_t> child_bytes;
    std::string err;
    if (!read_file_bytes(child_path, child_bytes, err)) return return_error(s, err);
    auto vrep = folio::Document::validate_bytes(child_bytes.data(), child_bytes.size());
    if (!vrep.valid()) {
        return return_error(s, "Child attachment is not a valid Folio v1.0 document.");
    }
    std::string p(child_path);
    size_t sl = p.rfind('/');
    std::string base = (sl == std::string::npos) ? p : p.substr(sl + 1);
    if (base.size() < 6 || base.substr(base.size() - 6) != ".folio") base += ".folio";
    std::string att_key = "attachments/" + base;
    s->doc->attachments[att_key] = std::move(child_bytes);
    if (std::find(s->doc->manifest.attachments.begin(), s->doc->manifest.attachments.end(), att_key) ==
        s->doc->manifest.attachments.end()) {
        s->doc->manifest.attachments.push_back(att_key);
    }
    s->doc->signatures.clear();
    return save_and_refresh(s, out_path);
}

const char* folio_viewer_merge_folio(void* handle, const char* child_path, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !child_path || !out_path) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    auto child_res = folio::Document::load_file(child_path);
    if (!child_res) {
        return return_error(s, child_res.error().code + ": " + child_res.error().message);
    }
    auto& dst = *s->doc;
    auto& src = child_res.value();

    int page_offset = int(dst.pages.size());
    std::string prefix = "m" + std::to_string(page_offset) + "_";

    // Merge assets (content-addressed by SHA-256, so identical paths are identical bytes)
    for (const auto& [ap, bytes] : src.assets) {
        if (!dst.assets.count(ap)) dst.assets[ap] = bytes;
    }

    // Merge font registry with prefix to avoid font_id collisions
    std::map<std::string, std::string> font_remap;
    for (const auto& [fid, fdesc] : src.manifest.fonts) {
        std::string new_fid = dst.manifest.fonts.count(fid) ? (prefix + fid) : fid;
        font_remap[fid] = new_fid;
        dst.manifest.fonts[new_fid] = fdesc;
    }

    // Helper to prefix semantic node IDs recursively
    std::function<void(folio::SemanticNode&)> prefix_nodes = [&](folio::SemanticNode& n) {
        if (!n.id.empty()) n.id = prefix + n.id;
        for (auto& ch : n.children) prefix_nodes(ch);
    };
    for (auto& ch : src.semantic.children) {
        prefix_nodes(ch);
        dst.semantic.children.push_back(std::move(ch));
    }

    // Merge spatial index with prefixed node IDs and shifted page numbers
    for (const auto& [nid, spans] : src.index.nodes) {
        auto& out_spans = dst.index.nodes[prefix + nid];
        for (auto sp : spans) {
            sp.page += page_offset;
            out_spans.push_back(sp);
        }
    }

    // Append pages with remapped font IDs and #node IDs
    for (size_t i = 0; i < src.pages.size(); ++i) {
        auto pg = std::move(src.pages[i]);
        for (auto& op : pg.ops) {
            if (op.kind == folio::FpgOpKind::Font && font_remap.count(op.str_arg)) {
                op.str_arg = font_remap[op.str_arg];
            } else if (op.kind == folio::FpgOpKind::Node && !op.str_arg.empty()) {
                op.str_arg = prefix + op.str_arg;
            }
        }
        auto pd = src.manifest.pages[i];
        char pbuf[32];
        std::snprintf(pbuf, sizeof(pbuf), "pages/%04zu.fpg", dst.pages.size() + 1);
        pd.path = pbuf;
        dst.pages.push_back(std::move(pg));
        dst.manifest.pages.push_back(std::move(pd));
    }

    // Merging pages alters document content -> clear existing signatures & stale source.md
    dst.signatures.clear();
    dst.data_files.erase("data/source.md");
    return save_and_refresh(s, out_path);
}

int folio_viewer_set_page_scale(void* handle, int page_idx, double scale_denom) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || page_idx < 0 || size_t(page_idx) >= s->doc->manifest.pages.size()) return 0;
    if (scale_denom > 1.001) {
        s->doc->manifest.pages[size_t(page_idx)].scale = scale_denom;
    } else {
        s->doc->manifest.pages[size_t(page_idx)].scale.reset();
    }
    return 1;
}

int folio_viewer_reorder_page(void* handle, int from_idx, int to_idx) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc) return 0;
    int n = int(s->doc->pages.size());
    if (from_idx < 0 || from_idx >= n || to_idx < 0 || to_idx >= n || from_idx == to_idx) return 0;

    auto pg = std::move(s->doc->pages[size_t(from_idx)]);
    auto pd = std::move(s->doc->manifest.pages[size_t(from_idx)]);
    s->doc->pages.erase(s->doc->pages.begin() + from_idx);
    s->doc->manifest.pages.erase(s->doc->manifest.pages.begin() + from_idx);
    s->doc->pages.insert(s->doc->pages.begin() + to_idx, std::move(pg));
    s->doc->manifest.pages.insert(s->doc->manifest.pages.begin() + to_idx, std::move(pd));

    for (size_t i = 0; i < s->doc->manifest.pages.size(); ++i) {
        char pbuf[32];
        std::snprintf(pbuf, sizeof(pbuf), "pages/%04zu.fpg", i + 1);
        s->doc->manifest.pages[i].path = pbuf;
    }
    auto remap_p = [&](int p1) -> int {
        int idx0 = p1 - 1;
        if (idx0 == from_idx) return to_idx + 1;
        if (from_idx < to_idx && idx0 > from_idx && idx0 <= to_idx) return idx0;
        if (from_idx > to_idx && idx0 >= to_idx && idx0 < from_idx) return idx0 + 2;
        return p1;
    };
    for (auto& [nid, spans] : s->doc->index.nodes) {
        for (auto& sp : spans) sp.page = remap_p(sp.page);
    }
    return 1;
}

const char* folio_viewer_import_odt(void* handle, const char* odt_path, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !odt_path || !out_path) return R"({"ok":false,"error":"Invalid arguments"})";
    *s = ViewerSession{};
    auto res = folio::import_odt_file(odt_path);
    if (!res) return return_error(s, res.error().code + ": " + res.error().message);
    s->doc = std::make_unique<folio::Document>(std::move(res.value()));
    return save_and_refresh(s, out_path);
}

const char* folio_viewer_eval_forms(void* handle, const char* values_json) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !s->doc->forms) {
        return R"({"ok":false,"error":"Document has no forms schema"})";
    }
    std::map<std::string, std::string> text_vals;
    if (values_json && values_json[0]) {
        auto pj = folio::JsonValue::parse(values_json);
        if (pj && pj.value().is_object()) {
            for (const auto& [k, v] : pj.value().as_object()) {
                if (v.is_string()) text_vals[k] = v.as_string();
                else if (v.is_number()) text_vals[k] = std::to_string(v.as_number());
                else if (v.is_bool()) text_vals[k] = v.as_bool() ? "true" : "false";
            }
        }
    }
    std::map<std::string, double> computed;
    auto rep = folio::validate_form_values(*s->doc->forms, text_vals, &computed);

    folio::JsonValue::Object out;
    out["ok"] = true;
    out["valid"] = rep.valid();
    folio::JsonValue::Object comp_obj;
    for (const auto& [k, v] : computed) comp_obj[k] = v;
    out["computed"] = std::move(comp_obj);
    folio::JsonValue::Array errs;
    for (const auto& iss : rep.issues) {
        folio::JsonValue::Object eo;
        eo["code"] = iss.code;
        eo["message"] = iss.message;
        errs.emplace_back(std::move(eo));
    }
    out["errors"] = std::move(errs);
    s->last_json = folio::JsonValue(std::move(out)).dump_canonical();
    return s->last_json.c_str();
}

const char* folio_viewer_flatten_forms(void* handle, const char* values_json, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !s->doc->forms || !out_path) {
        return R"({"ok":false,"error":"No form schema or invalid output path"})";
    }
    std::map<std::string, std::string> text_vals;
    if (values_json && values_json[0]) {
        auto pj = folio::JsonValue::parse(values_json);
        if (pj && pj.value().is_object()) {
            for (const auto& [k, v] : pj.value().as_object()) {
                if (v.is_string()) text_vals[k] = v.as_string();
                else if (v.is_number()) text_vals[k] = std::to_string(v.as_number());
                else if (v.is_bool()) text_vals[k] = v.as_bool() ? "true" : "false";
            }
        }
    }
    std::map<std::string, double> computed;
    auto rep = folio::validate_form_values(*s->doc->forms, text_vals, &computed);
    (void)rep;

    auto& doc = *s->doc;
    std::string fid = doc.manifest.fonts.empty() ? "f_body" : doc.manifest.fonts.begin()->first;
    if (doc.manifest.fonts.count("f_mono")) fid = "f_mono";
    else if (doc.manifest.fonts.count("f_body")) fid = "f_body";

    // Embed a fresh full system font for flattened form values so pre-subsetted templates
    // never produce missing-glyph boxes (save_file() will cleanly subset it afterward).
    static const char* kFormFonts[] = {
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
    for (const char* fp : kFormFonts) {
        std::vector<uint8_t> fbytes;
        std::string ferr;
        if (read_file_bytes(fp, fbytes, ferr) && fbytes.size() > 4096) {
            std::string fasset = doc.add_asset("ttf", std::move(fbytes));
            doc.manifest.fonts["f_form_fill"] = folio::FontDescriptor{fasset, "FormFill", "normal", 400};
            fid = "f_form_fill";
            break;
        }
    }

    std::vector<folio::FormField> remaining_sig_boxes;
    int next_nid = 1;
    for (const auto& f : doc.forms->fields) {
        if (f.type == "signature_box") {
            remaining_sig_boxes.push_back(f);
            continue;
        }
        int pidx = f.page - 1;
        if (pidx < 0 || size_t(pidx) >= doc.pages.size()) continue;

        std::string display;
        if (f.formula && computed.count(f.id)) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.2f", computed[f.id]);
            display = buf;
        } else if (f.type == "checkbox") {
            auto it = text_vals.find(f.id);
            bool chk = (it != text_vals.end() && (it->second == "true" || it->second == "1" || it->second == "X"));
            display = chk ? "X" : "";
        } else if (auto it = text_vals.find(f.id); it != text_vals.end()) {
            display = it->second;
        }

        auto& pg = doc.pages[size_t(pidx)];
        double x = f.bbox[0], y = f.bbox[1], w = f.bbox[2], h = f.bbox[3];
        // Clean white cover inside the field box border
        pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Artifact, 0, "bg", "", {}, {}});
        pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {1.0, 1.0, 1.0, 1.0}, {}});
        pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
        pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {x + 0.4, y + 0.4, std::max(1.0, w - 0.8), std::max(1.0, h - 0.8)}, {}});
        pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});

        if (!display.empty()) {
            std::string nid = "form_" + f.id + "_" + std::to_string(next_nid++);
            while (doc.index.nodes.count(nid)) nid += "x";
            folio::SemanticNode sn;
            sn.id = nid;
            sn.type = "p";
            sn.text = display;
            doc.semantic.children.push_back(std::move(sn));
            double fsz = std::clamp(h * 0.45, 2.6, 4.2);
            double tx = (f.type == "checkbox") ? (x + w * 0.25) : (x + 2.0);
            double ty = y + h * 0.72;
            pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Node, 0, nid, "", {}, {}});
            pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Font, 0, fid, "", {fsz}, {}});
            pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {0.06, 0.10, 0.18, 1.0}, {}});
            pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Text, 0, "", display, {tx, ty}, {}});
            doc.index.nodes[nid].push_back(folio::NodeSpan{f.page, x, y, w, h});
        }
    }

    if (remaining_sig_boxes.empty()) {
        doc.forms.reset();
    } else {
        doc.forms->fields = std::move(remaining_sig_boxes);
    }
    doc.signatures.clear();
    doc.data_files.erase("data/source.md");
    return save_and_refresh(s, out_path);
}

const char* folio_viewer_sign_field(void* handle, const char* sk_path, const char* signer_name,
                                    const char* field_id, const char* ink_json, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !sk_path || !signer_name || !field_id || !ink_json || !out_path) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    auto kp_res = folio::Ed25519KeyPair::load_secret_key_file(sk_path);
    if (!kp_res) return return_error(s, kp_res.error().code + ": " + kp_res.error().message);

    auto pj = folio::JsonValue::parse(ink_json);
    if (!pj || !pj.value().is_array()) return return_error(s, "Invalid ink strokes JSON");
    std::vector<std::vector<std::array<double, 2>>> ink;
    for (const auto& sv : pj.value().as_array()) {
        if (!sv.is_array()) continue;
        std::vector<std::array<double, 2>> stroke;
        for (const auto& pt : sv.as_array()) {
            if (pt.is_array() && pt.as_array().size() >= 2 && pt.as_array()[0].is_number() && pt.as_array()[1].is_number()) {
                stroke.push_back({std::clamp(pt.as_array()[0].as_number(), 0.0, 1.0),
                                  std::clamp(pt.as_array()[1].as_number(), 0.0, 1.0)});
            }
        }
        if (stroke.size() >= 2) ink.push_back(std::move(stroke));
    }
    if (ink.empty()) return return_error(s, "Please draw a signature before signing");

    folio::Ed25519Signer signer(kp_res.value());
    auto st = s->doc->sign_field(signer, signer_name, now_utc_iso(), field_id, ink);
    if (!st) return return_error(s, st.error().code + ": " + st.error().message);
    return save_and_refresh(s, out_path);
}

const char* folio_viewer_add_sig_box(void* handle, int page_1idx, double x, double y, double w, double h,
                                     const char* field_id, const char* out_path) {
    auto* s = static_cast<ViewerSession*>(handle);
    if (!s || !s->doc || !field_id || !field_id[0]) {
        return R"({"ok":false,"error":"Invalid arguments"})";
    }
    int pidx = page_1idx - 1;
    if (pidx < 0 || size_t(pidx) >= s->doc->pages.size()) {
        return return_error(s, "Invalid page index for signature box");
    }
    if (!s->doc->signatures.empty()) {
        return return_error(s, "Cannot add signature boxes to an already-signed document. Place all signature boxes before signing.");
    }
    if (!s->doc->forms) {
        s->doc->forms = folio::FormSchema{};
    }
    double bw = std::max(14.0, w);
    double bh = std::max(10.0, h);
    for (const auto& f : s->doc->forms->fields) {
        if (f.id == field_id) {
            return return_error(s, std::string("Form field ID already exists: ") + field_id);
        }
        if (f.type == "signature_box" && f.page == page_1idx) {
            bool overlaps = (x < f.bbox[0] + f.bbox[2] && x + bw > f.bbox[0] &&
                             y < f.bbox[1] + f.bbox[3] && y + bh > f.bbox[1]);
            if (overlaps) {
                return return_error(s, std::string("Signature box overlaps existing signature box '") + f.id + "'. Place it in a clear area.");
            }
        }
    }
    folio::FormField fld;
    fld.id = field_id;
    fld.type = "signature_box";
    fld.page = page_1idx;
    fld.bbox = {x, y, bw, bh};
    fld.required = false;
    s->doc->forms->fields.push_back(std::move(fld));

    // Draw a subtle clean border in the page artifact layer so the box is visible in all viewers & PDFs
    auto& pg = s->doc->pages[size_t(pidx)];
    pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {0.22, 0.38, 0.72, 1.0, 0.35}, {}});
    pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
    pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {x, y, bw, bh}, {}});
    pg.ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});

    s->doc->signatures.clear();
    if (out_path && out_path[0]) {
        return save_and_refresh(s, out_path);
    }
    s->last_json = build_open_json(*s, false);
    return s->last_json.c_str();
}

const char* folio_viewer_last_error(void* handle) {
    auto* s = static_cast<ViewerSession*>(handle);
    return s ? s->last_error.c_str() : "Null handle";
}

}  // extern "C"
