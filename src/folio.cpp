// SPDX-License-Identifier: Apache-2.0
#include "folio/folio.hpp"
#include "folio/ttf_subset.hpp"

#include "stb_truetype.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <sstream>

namespace folio {

namespace {

bool is_allowed_node_type(std::string_view t) {
    static const std::set<std::string_view> kTypes = {
        "doc", "section", "blockquote", "footnote",
        "h1", "h2", "h3", "h4", "h5", "h6", "p", "code", "span", "link",
        "list", "item", "table", "tr", "th", "td", "figure", "caption", "math"
    };
    return kTypes.count(t) > 0;
}

bool is_supported_major_version(std::string_view v) {
    if (v.size() < 3 || v[0] != '1' || v[1] != '.') return false;
    for (size_t i = 2; i < v.size(); ++i) {
        if (v[i] < '0' || v[i] > '9') return false;
    }
    return true;
}

bool is_allowed_asset_ext(std::string_view ext) {
    return ext == "otf" || ext == "ttf" || ext == "png" || ext == "jpg" || ext == "icc" || ext == "cmyk";
}

// Deep binary header validation for Spec Section 9 (Assets & Media Allowlist)
void validate_asset_binary(const std::string& path,
                           std::string_view ext,
                           const std::vector<uint8_t>& bytes,
                           const std::string& color_space,
                           ValidationReport& report) {
    if (ext == "cmyk") {
        if (color_space != "cmyk") {
            report.add_error("ASSET_CMYK_CS", ".cmyk raster asset requires manifest.color_space == 'cmyk': " + path);
            return;
        }
        if (bytes.size() < 16 || std::memcmp(bytes.data(), "CMYK", 4) != 0) {
            report.add_error("ASSET_CMYK", "Invalid .cmyk header magic: " + path);
            return;
        }
        uint32_t w = uint32_t(bytes[4]) | (uint32_t(bytes[5]) << 8) | (uint32_t(bytes[6]) << 16) | (uint32_t(bytes[7]) << 24);
        uint32_t h = uint32_t(bytes[8]) | (uint32_t(bytes[9]) << 8) | (uint32_t(bytes[10]) << 16) | (uint32_t(bytes[11]) << 24);
        uint8_t bpc = bytes[12];
        if (w == 0 || h == 0 || (bpc != 8 && bpc != 16)) {
            report.add_error("ASSET_CMYK", "Invalid .cmyk dimensions or bits_per_channel: " + path);
            return;
        }
        uint64_t expected = 16ull + uint64_t(w) * uint64_t(h) * 4ull * uint64_t(bpc / 8);
        if (bytes.size() != expected) {
            report.add_error("ASSET_CMYK", "Truncated or mismatched .cmyk pixel buffer size: " + path);
        }
        return;
    }
    if (ext == "png") {
        static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (bytes.size() < 8 || std::memcmp(bytes.data(), kPngSig, 8) != 0) {
            report.add_error("ASSET_PNG", "Invalid PNG magic header: " + path);
        }
    } else if (ext == "jpg") {
        if (bytes.size() < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8) {
            report.add_error("ASSET_JPG", "Invalid JPEG SOI header: " + path);
            return;
        }
        // Scan JPEG markers to reject arithmetic coding (0xC9-0xCB, 0xCD-0xCF) and CMYK (4 components)
        size_t i = 2;
        while (i + 3 < bytes.size()) {
            if (bytes[i] != 0xFF) break;
            while (i < bytes.size() && bytes[i] == 0xFF) ++i;
            if (i >= bytes.size()) break;
            uint8_t marker = bytes[i++];
            if (marker == 0xD9 || marker == 0xDA) break;  // EOI or SOS
            if (marker >= 0xD0 && marker <= 0xD7) continue;
            if (i + 2 > bytes.size()) break;
            uint16_t seg_len = (uint16_t(bytes[i]) << 8) | bytes[i + 1];
            if (seg_len < 2 || i + seg_len > bytes.size()) break;
            if ((marker >= 0xC9 && marker <= 0xCB) || (marker >= 0xCD && marker <= 0xCF)) {
                report.add_error("ASSET_JPG_ARITH", "Arithmetic-coded JPEG is forbidden: " + path);
            }
            if ((marker == 0xC0 || marker == 0xC2) && seg_len >= 8) {
                uint8_t num_comp = bytes[i + 7];
                if (num_comp != 1 && num_comp != 3) {
                    report.add_error("ASSET_JPG_CMYK", "Only 1- or 3-component RGB/Grayscale JPEG allowed: " + path);
                }
            }
            i += seg_len;
        }
    } else if (ext == "otf" || ext == "ttf") {
        // Check OpenType/TrueType sfnt table directory for forbidden 'SVG ' table
        if (bytes.size() >= 12) {
            uint16_t num_tables = (uint16_t(bytes[4]) << 8) | bytes[5];
            for (uint16_t t = 0; t < num_tables; ++t) {
                size_t off = 12 + size_t(t) * 16;
                if (off + 4 > bytes.size()) break;
                if (std::memcmp(bytes.data() + off, "SVG ", 4) == 0) {
                    report.add_error("ASSET_FONT_SVG", "Embedded SVG table in OpenType font is forbidden: " + path);
                    break;
                }
            }
        }
    }
}

JsonValue manifest_to_json(const Manifest& m) {
    JsonValue::Object o;
    o["folio"] = m.folio;
    o["id"] = m.id;
    o["title"] = m.title;
    {
        JsonValue::Array arr;
        for (const auto& a : m.authors) arr.emplace_back(a);
        o["authors"] = std::move(arr);
    }
    o["lang"] = m.lang;
    o["created"] = m.created;
    o["origin"] = m.origin;
    o["generator"] = m.generator;
    o["color_space"] = m.color_space;
    if (m.icc_profile) o["icc_profile"] = *m.icc_profile;
    if (m.description) o["description"] = *m.description;
    if (!m.subject.empty()) {
        JsonValue::Array arr;
        for (const auto& s : m.subject) arr.emplace_back(s);
        o["subject"] = std::move(arr);
    }
    if (m.rights) o["rights"] = *m.rights;
    if (m.status) o["status"] = *m.status;
    if (m.revision) o["revision"] = *m.revision;
    if (m.supersedes) o["supersedes"] = *m.supersedes;
    if (m.font_embedding) o["font_embedding"] = *m.font_embedding;
    if (!m.attachments.empty()) {
        JsonValue::Array arr;
        for (const auto& a : m.attachments) arr.emplace_back(a);
        o["attachments"] = std::move(arr);
    }

    JsonValue::Object fonts_obj;
    for (const auto& [fid, fd] : m.fonts) {
        JsonValue::Object fo;
        fo["asset"] = fd.asset;
        fo["family"] = fd.family;
        fo["style"] = fd.style;
        fo["weight"] = fd.weight;
        fonts_obj[fid] = std::move(fo);
    }
    o["fonts"] = std::move(fonts_obj);

    JsonValue::Array pages_arr;
    for (const auto& p : m.pages) {
        JsonValue::Object po;
        po["path"] = p.path;
        po["width"] = p.width;
        po["height"] = p.height;
        po["bleed"] = p.bleed;
        if (p.scale) po["scale"] = *p.scale;
        if (p.trim) {
            JsonValue::Array ta;
            for (double v : *p.trim) ta.emplace_back(v);
            po["trim"] = std::move(ta);
        }
        pages_arr.emplace_back(std::move(po));
    }
    o["pages"] = std::move(pages_arr);
    return JsonValue(std::move(o));
}

Result<Manifest> manifest_from_json(const JsonValue& j) {
    if (!j.is_object()) return Result<Manifest>::failure("MANIFEST_TYPE", "manifest.json must be an object");
    Manifest m;
    auto req_str = [&](const char* k, std::string& dst) -> bool {
        const auto* v = j.get(k);
        if (!v || !v->is_string() || v->as_string().empty()) return false;
        dst = v->as_string();
        return true;
    };
    if (!req_str("folio", m.folio)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.folio");
    if (!req_str("id", m.id)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.id");
    if (!req_str("title", m.title)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.title");
    if (!req_str("lang", m.lang)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.lang");
    if (!req_str("created", m.created)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.created");
    if (!req_str("origin", m.origin)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.origin");
    if (!req_str("generator", m.generator)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.generator");
    if (!req_str("color_space", m.color_space)) return Result<Manifest>::failure("MANIFEST_FIELD", "Missing manifest.color_space");

    if (const auto* v = j.get("authors"); v && v->is_array()) {
        for (const auto& a : v->as_array()) {
            if (a.is_string()) m.authors.push_back(a.as_string());
        }
    }
    if (const auto* v = j.get("icc_profile"); v && v->is_string()) m.icc_profile = v->as_string();
    if (const auto* v = j.get("description"); v && v->is_string()) m.description = v->as_string();
    if (const auto* v = j.get("rights"); v && v->is_string()) m.rights = v->as_string();
    if (const auto* v = j.get("status"); v && v->is_string()) m.status = v->as_string();
    if (const auto* v = j.get("revision"); v && v->is_string()) m.revision = v->as_string();
    if (const auto* v = j.get("supersedes"); v && v->is_string()) m.supersedes = v->as_string();
    if (const auto* v = j.get("font_embedding"); v && v->is_string()) m.font_embedding = v->as_string();
    if (const auto* v = j.get("attachments"); v && v->is_array()) {
        for (const auto& a : v->as_array()) {
            if (a.is_string()) m.attachments.push_back(a.as_string());
        }
    }
    if (const auto* v = j.get("subject"); v && v->is_array()) {
        for (const auto& s : v->as_array()) {
            if (s.is_string()) m.subject.push_back(s.as_string());
        }
    }

    if (const auto* f = j.get("fonts"); f && f->is_object()) {
        for (const auto& [fid, fv] : f->as_object()) {
            if (!fv.is_object()) continue;
            FontDescriptor fd;
            if (const auto* a = fv.get("asset"); a && a->is_string()) fd.asset = a->as_string();
            if (const auto* fm = fv.get("family"); fm && fm->is_string()) fd.family = fm->as_string();
            if (const auto* st = fv.get("style"); st && st->is_string()) fd.style = st->as_string();
            if (const auto* w = fv.get("weight"); w && w->is_number()) fd.weight = w->as_int();
            m.fonts[fid] = std::move(fd);
        }
    }

    const auto* pages = j.get("pages");
    if (!pages || !pages->is_array() || pages->as_array().empty()) {
        return Result<Manifest>::failure("MANIFEST_PAGES", "manifest.pages must be a non-empty array");
    }
    for (const auto& pj : pages->as_array()) {
        if (!pj.is_object()) return Result<Manifest>::failure("MANIFEST_PAGES", "Page entry must be an object");
        PageDescriptor pd;
        if (const auto* p = pj.get("path"); p && p->is_string()) pd.path = p->as_string();
        if (const auto* w = pj.get("width"); w && w->is_number()) pd.width = w->as_number();
        if (const auto* h = pj.get("height"); h && h->is_number()) pd.height = h->as_number();
        if (const auto* b = pj.get("bleed"); b && b->is_number()) pd.bleed = b->as_number();
        if (const auto* sc = pj.get("scale"); sc && sc->is_number()) pd.scale = sc->as_number();
        if (const auto* tr = pj.get("trim"); tr && tr->is_array() && tr->as_array().size() == 4) {
            std::array<double, 4> tarr{};
            bool ok_t = true;
            for (size_t k = 0; k < 4; ++k) {
                if (!tr->as_array()[k].is_number()) { ok_t = false; break; }
                tarr[k] = tr->as_array()[k].as_number();
            }
            if (ok_t) pd.trim = tarr;
        }
        m.pages.push_back(std::move(pd));
    }
    return Result<Manifest>::success(std::move(m));
}

JsonValue semantic_to_json(const SemanticNode& n) {
    JsonValue::Object o;
    o["id"] = n.id;
    o["type"] = n.type;
    if (n.text) o["text"] = *n.text;
    if (n.alt) o["alt"] = *n.alt;
    if (n.latex) o["latex"] = *n.latex;
    if (n.display) o["display"] = *n.display;
    if (n.href) o["href"] = *n.href;
    if (n.data_ref) o["data_ref"] = *n.data_ref;
    if (n.lang) o["lang"] = *n.lang;
    if (n.dir) o["dir"] = *n.dir;
    if (n.ordered) o["ordered"] = *n.ordered;
    if (n.colspan) o["colspan"] = *n.colspan;
    if (n.rowspan) o["rowspan"] = *n.rowspan;
    if (!n.children.empty()) {
        JsonValue::Array arr;
        for (const auto& c : n.children) arr.push_back(semantic_to_json(c));
        o["children"] = std::move(arr);
    }
    return JsonValue(std::move(o));
}

Result<SemanticNode> semantic_from_json(const JsonValue& j) {
    if (!j.is_object()) return Result<SemanticNode>::failure("SEMANTIC_TYPE", "Semantic node must be an object");
    SemanticNode n;
    const auto* id = j.get("id");
    const auto* type = j.get("type");
    if (!id || !id->is_string() || id->as_string().empty()) {
        return Result<SemanticNode>::failure("SEMANTIC_ID", "Semantic node missing id");
    }
    if (!type || !type->is_string() || type->as_string().empty()) {
        return Result<SemanticNode>::failure("SEMANTIC_TYPE", "Semantic node missing type");
    }
    n.id = id->as_string();
    n.type = type->as_string();
    if (const auto* v = j.get("text"); v && v->is_string()) n.text = v->as_string();
    if (const auto* v = j.get("alt"); v && v->is_string()) n.alt = v->as_string();
    if (const auto* v = j.get("latex"); v && v->is_string()) n.latex = v->as_string();
    if (const auto* v = j.get("display"); v && v->is_bool()) n.display = v->as_bool();
    if (const auto* v = j.get("href"); v && v->is_string()) n.href = v->as_string();
    if (const auto* v = j.get("data_ref"); v && v->is_string()) n.data_ref = v->as_string();
    if (const auto* v = j.get("lang"); v && v->is_string()) n.lang = v->as_string();
    if (const auto* v = j.get("dir"); v && v->is_string()) n.dir = v->as_string();
    if (const auto* v = j.get("ordered"); v && v->is_bool()) n.ordered = v->as_bool();
    if (const auto* v = j.get("colspan"); v && v->is_number()) n.colspan = v->as_int();
    if (const auto* v = j.get("rowspan"); v && v->is_number()) n.rowspan = v->as_int();
    if (const auto* c = j.get("children"); c && c->is_array()) {
        for (const auto& cj : c->as_array()) {
            auto child = semantic_from_json(cj);
            if (!child) return child;
            n.children.push_back(std::move(child.value()));
        }
    }
    return Result<SemanticNode>::success(std::move(n));
}

JsonValue index_to_json(const SpatialIndex& idx) {
    JsonValue::Object o;
    o["folio"] = idx.folio;
    JsonValue::Object nodes_obj;
    for (const auto& [nid, spans] : idx.nodes) {
        JsonValue::Array arr;
        for (const auto& sp : spans) {
            JsonValue::Object so;
            so["page"] = sp.page;
            JsonValue::Array bb;
            bb.emplace_back(sp.x);
            bb.emplace_back(sp.y);
            bb.emplace_back(sp.w);
            bb.emplace_back(sp.h);
            so["bbox"] = std::move(bb);
            arr.emplace_back(std::move(so));
        }
        nodes_obj[nid] = std::move(arr);
    }
    o["nodes"] = std::move(nodes_obj);
    return JsonValue(std::move(o));
}

Result<SpatialIndex> index_from_json(const JsonValue& j) {
    if (!j.is_object()) return Result<SpatialIndex>::failure("INDEX_TYPE", "index.json must be an object");
    SpatialIndex idx;
    if (const auto* v = j.get("folio"); v && v->is_string()) idx.folio = v->as_string();
    const auto* nodes = j.get("nodes");
    if (!nodes || !nodes->is_object()) {
        return Result<SpatialIndex>::failure("INDEX_NODES", "index.json missing 'nodes' object");
    }
    for (const auto& [nid, arr] : nodes->as_object()) {
        if (!arr.is_array()) return Result<SpatialIndex>::failure("INDEX_NODE", "Node spans must be array");
        std::vector<NodeSpan> spans;
        for (const auto& sj : arr.as_array()) {
            if (!sj.is_object()) return Result<SpatialIndex>::failure("INDEX_SPAN", "Span must be object");
            NodeSpan sp;
            const auto* p = sj.get("page");
            const auto* bb = sj.get("bbox");
            if (!p || !p->is_number() || !bb || !bb->is_array() || bb->as_array().size() != 4) {
                return Result<SpatialIndex>::failure("INDEX_SPAN", "Span requires page and 4-element bbox");
            }
            sp.page = p->as_int();
            sp.x = bb->as_array()[0].as_number();
            sp.y = bb->as_array()[1].as_number();
            sp.w = bb->as_array()[2].as_number();
            sp.h = bb->as_array()[3].as_number();
            spans.push_back(sp);
        }
        idx.nodes[nid] = std::move(spans);
    }
    return Result<SpatialIndex>::success(std::move(idx));
}

void collect_semantic_nodes(const SemanticNode& n,
                            std::map<std::string, const SemanticNode*>& out,
                            ValidationReport& report) {
    if (!is_allowed_node_type(n.type)) {
        report.add_error("SEMANTIC_TYPE", "Unknown semantic node type '" + n.type + "' on node " + n.id);
    }
    if (out.count(n.id) > 0) {
        report.add_error("SEMANTIC_DUP_ID", "Duplicate semantic node id: " + n.id);
    } else {
        out[n.id] = &n;
    }
    if (n.type == "figure" && (!n.alt || n.alt->empty()) && (!n.text || n.text->empty())) {
        report.add_error("SEMANTIC_ALT", "Figure node '" + n.id + "' requires descriptive 'alt' attribute");
    }
    if (n.type == "math" && (!n.latex || n.latex->empty())) {
        report.add_error("SEMANTIC_LATEX", "Math node '" + n.id + "' requires non-empty 'latex' attribute");
    }
    if (n.text && !n.children.empty()) {
        report.add_error("SEMANTIC_MIXED", "Node '" + n.id + "' MUST NOT contain both 'text' and 'children'");
    }
    if (n.dir && *n.dir != "ltr" && *n.dir != "rtl" && *n.dir != "auto") {
        report.add_error("SEMANTIC_DIR", "Invalid 'dir' on node '" + n.id + "' (must be ltr, rtl, or auto)");
    }
    for (const auto& c : n.children) collect_semantic_nodes(c, out, report);
}

void extract_text_impl(const SemanticNode& n, std::string& out) {
    if (n.type == "math" && n.latex && !n.latex->empty()) {
        if (!out.empty()) out.push_back('\n');
        out += *n.latex;
    } else if (n.text && !n.text->empty()) {
        if (!out.empty()) out.push_back('\n');
        out += *n.text;
    }
    for (const auto& c : n.children) extract_text_impl(c, out);
}

void extract_md_impl(const SemanticNode& n, std::string& out) {
    if (n.type == "h1" && n.text) { out += "# " + *n.text + "\n\n"; return; }
    if (n.type == "h2" && n.text) { out += "## " + *n.text + "\n\n"; return; }
    if (n.type == "h3" && n.text) { out += "### " + *n.text + "\n\n"; return; }
    if (n.type == "h4" && n.text) { out += "#### " + *n.text + "\n\n"; return; }
    if (n.type == "p" && n.text) { out += *n.text + "\n\n"; return; }
    if (n.type == "code" && n.text) { out += "```\n" + *n.text + "\n```\n\n"; return; }
    if (n.type == "blockquote" && n.text) { out += "> " + *n.text + "\n\n"; return; }
    if (n.type == "item" && n.text) { out += "- " + *n.text + "\n"; return; }
    if (n.type == "figure" && n.alt) { out += "![Figure: " + *n.alt + "]\n\n"; return; }
    if (n.type == "math" && n.latex) {
        if (n.display.value_or(true)) out += "$$\n" + *n.latex + "\n$$\n\n";
        else out += "$" + *n.latex + "$\n\n";
        return;
    }
    if (n.type == "table") {
        bool header_done = false;
        for (const auto& row : n.children) {
            if (row.type != "tr") continue;
            out += "|";
            for (const auto& cell : row.children) {
                out += " " + (cell.text ? *cell.text : "") + " |";
            }
            out += "\n";
            if (!header_done && !row.children.empty()) {
                out += "|";
                for (size_t i = 0; i < row.children.size(); ++i) out += " --- |";
                out += "\n";
                header_done = true;
            }
        }
        out += "\n";
        return;
    }
    for (const auto& c : n.children) extract_md_impl(c, out);
    if (n.type == "list") out += "\n";
}

// Catch-all signing: every file in the archive (including overlays/ and attachments/)
// is hashed inside integrity.json except integrity.json itself and detached signatures/.
bool is_excluded_from_integrity(std::string_view name) {
    return name == "integrity.json" || name.starts_with("signatures/");
}

void collect_utf8_codepoints(std::string_view s, std::set<uint32_t>& out) {
    size_t pos = 0;
    while (pos < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[pos++]);
        uint32_t cp = 0;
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
        } else continue;
        out.insert(cp);
    }
}

void add_editable_latin_codepoints(std::set<uint32_t>& cps) {
    for (uint32_t cp = 0x20; cp <= 0x7E; ++cp) cps.insert(cp);   // Printable ASCII
    for (uint32_t cp = 0xA0; cp <= 0xFF; ++cp) cps.insert(cp);   // Latin-1 Supplement (currency, accents, signs)
    static constexpr uint32_t kExtra[] = {
        0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D,  // en/em dash, smart quotes
        0x2022, 0x2026, 0x20AC, 0x2122                   // bullet, ellipsis, Euro, TM
    };
    for (uint32_t cp : kExtra) cps.insert(cp);
}

void subset_embedded_fonts(Document& doc) {
    if (!doc.signatures.empty()) return;  // Never mutate assets on already-signed documents

    if (doc.font_embed_mode == FontEmbedMode::Full) {
        doc.manifest.font_embedding = "full";
        return;  // Keep every registered font asset completely intact
    }

    const bool has_editable_forms = doc.forms && std::any_of(
        doc.forms->fields.begin(), doc.forms->fields.end(),
        [](const FormField& f) { return f.type != "signature_box"; });
    const bool editable = (doc.font_embed_mode == FontEmbedMode::Editable) || has_editable_forms;
    doc.manifest.font_embedding = editable ? "editable" : "subset";

    // Map each font asset path -> union of codepoints used by all font_ids sharing that asset
    std::map<std::string, std::set<uint32_t>> asset_cps;
    std::set<std::string> asset_uses_raw_gids;
    std::set<std::string> used_font_ids;

    if (editable) {
        // Keep all registered font weights/styles available for future edits & form filling
        for (const auto& [fid, fd] : doc.manifest.fonts) {
            used_font_ids.insert(fid);
            add_editable_latin_codepoints(asset_cps[fd.asset]);
        }
    }

    for (const auto& pg : doc.pages) {
        std::string cur_font;
        for (const auto& op : pg.ops) {
            if (op.kind == FpgOpKind::Font) {
                cur_font = op.str_arg;
                used_font_ids.insert(cur_font);
            } else if (op.kind == FpgOpKind::Text && !cur_font.empty()) {
                auto fit = doc.manifest.fonts.find(cur_font);
                if (fit != doc.manifest.fonts.end()) {
                    collect_utf8_codepoints(op.text_arg, asset_cps[fit->second.asset]);
                }
            } else if (op.kind == FpgOpKind::Glyphs && !cur_font.empty()) {
                auto fit = doc.manifest.fonts.find(cur_font);
                if (fit != doc.manifest.fonts.end()) {
                    asset_uses_raw_gids.insert(fit->second.asset);
                }
            }
        }
    }

    // Track old font assets so we can prune unused ones cleanly
    std::set<std::string> old_font_assets;
    for (const auto& [fid, fd] : doc.manifest.fonts) {
        old_font_assets.insert(fd.asset);
    }

    // Subset each used TrueType font asset
    std::map<std::string, std::string> old_to_new_asset;
    for (const auto& [old_path, cps] : asset_cps) {
        if (asset_uses_raw_gids.count(old_path) > 0) continue;
        auto ait = doc.assets.find(old_path);
        if (ait == doc.assets.end() || ait->second.size() < 4096) continue;
        auto sub = subset_truetype_font(ait->second, cps);
        if (!sub.empty() && sub.size() < ait->second.size()) {
            std::string new_path = doc.add_asset("ttf", std::move(sub));
            old_to_new_asset[old_path] = new_path;
        }
    }

    // Remap manifest.fonts to subsetted assets and drop unused font entries
    for (auto it = doc.manifest.fonts.begin(); it != doc.manifest.fonts.end();) {
        if (used_font_ids.count(it->first) == 0) {
            it = doc.manifest.fonts.erase(it);
        } else {
            auto rep = old_to_new_asset.find(it->second.asset);
            if (rep != old_to_new_asset.end()) it->second.asset = rep->second;
            ++it;
        }
    }

    // Remove replaced or unused font assets from doc.assets
    std::set<std::string> active_font_assets;
    for (const auto& [fid, fd] : doc.manifest.fonts) active_font_assets.insert(fd.asset);
    for (const auto& old_p : old_font_assets) {
        if (active_font_assets.count(old_p) == 0) doc.assets.erase(old_p);
    }
}

}  // namespace

std::string Document::add_asset(const std::string& ext, std::vector<uint8_t> bytes) {
    std::string h = Sha256::hex(bytes);
    std::string path = "assets/sha256/" + h + "." + ext;
    assets[path] = std::move(bytes);
    return path;
}

Result<Document> Document::load_bytes(const uint8_t* data, size_t len, const ZipLimits& limits) {
    auto zip_res = ZipArchive::read_bytes(data, len, limits);
    if (!zip_res) return Result<Document>::failure(zip_res.error().code, zip_res.error().message);
    const auto& zip = zip_res.value();

    // Verify mimetype is present and exact
    const auto* mt = zip.get_entry("mimetype");
    if (!mt || mt->method != 0) {
        return Result<Document>::failure("FOLIO_MIMETYPE", "Missing or compressed 'mimetype' entry");
    }
    std::string mt_str(mt->data.begin(), mt->data.end());
    if (mt_str != kMimeType) {
        return Result<Document>::failure("FOLIO_MIMETYPE", "Invalid mimetype: " + mt_str);
    }

    auto read_json = [&](const std::string& name) -> Result<JsonValue> {
        const auto* e = zip.get_entry(name);
        if (!e) return Result<JsonValue>::failure("FOLIO_MISSING", "Missing required entry: " + name);
        std::string_view sv(reinterpret_cast<const char*>(e->data.data()), e->data.size());
        return JsonValue::parse(sv);
    };

    auto mj = read_json("manifest.json");
    if (!mj) return Result<Document>::failure(mj.error().code, mj.error().message);
    auto m_res = manifest_from_json(mj.value());
    if (!m_res) return Result<Document>::failure(m_res.error().code, m_res.error().message);

    auto sj = read_json("semantic.json");
    if (!sj) return Result<Document>::failure(sj.error().code, sj.error().message);
    auto s_res = semantic_from_json(sj.value());
    if (!s_res) return Result<Document>::failure(s_res.error().code, s_res.error().message);

    auto ij = read_json("index.json");
    if (!ij) return Result<Document>::failure(ij.error().code, ij.error().message);
    auto i_res = index_from_json(ij.value());
    if (!i_res) return Result<Document>::failure(i_res.error().code, i_res.error().message);

    Document doc;
    doc.manifest = std::move(m_res.value());
    doc.semantic = std::move(s_res.value());
    doc.index = std::move(i_res.value());
    if (doc.manifest.font_embedding) {
        if (*doc.manifest.font_embedding == "full") doc.font_embed_mode = FontEmbedMode::Full;
        else if (*doc.manifest.font_embedding == "editable") doc.font_embed_mode = FontEmbedMode::Editable;
        else doc.font_embed_mode = FontEmbedMode::Subset;
    }

    if (zip.has_entry("forms.json")) {
        auto fj = read_json("forms.json");
        if (!fj) return Result<Document>::failure(fj.error().code, fj.error().message);
        auto f_res = FormSchema::from_json(fj.value());
        if (!f_res) return Result<Document>::failure(f_res.error().code, f_res.error().message);
        doc.forms = std::move(f_res.value());
    }

    for (const auto& pd : doc.manifest.pages) {
        const auto* pe = zip.get_entry(pd.path);
        if (!pe) {
            return Result<Document>::failure("FOLIO_PAGE", "Missing page stream: " + pd.path);
        }
        std::string_view psv(reinterpret_cast<const char*>(pe->data.data()), pe->data.size());
        auto fp = FpgPage::parse(psv);
        if (!fp) return Result<Document>::failure(fp.error().code, fp.error().message);
        doc.pages.push_back(std::move(fp.value()));
    }

    for (const auto& [name, entry] : zip.entries()) {
        if (name.starts_with("assets/sha256/")) {
            doc.assets[name] = entry.data;
        } else if (name.starts_with("data/")) {
            doc.data_files[name] = entry.data;
        } else if (name.starts_with("attachments/")) {
            doc.attachments[name] = entry.data;
        } else if (name.starts_with("signatures/")) {
            doc.signatures[name] = std::string(entry.data.begin(), entry.data.end());
        } else if (name.starts_with("overlays/")) {
            doc.overlays[name] = std::string(entry.data.begin(), entry.data.end());
        } else if (name == "integrity.json") {
            doc.integrity_sha256 = Sha256::hex(entry.data);
        }
    }

    return Result<Document>::success(std::move(doc));
}

Result<Document> Document::load_file(const std::string& path, const ZipLimits& limits) {
    auto zip_res = ZipArchive::read_file(path, limits);
    if (!zip_res) return Result<Document>::failure(zip_res.error().code, zip_res.error().message);
    // Re-read raw bytes for uniform path (avoid double work by delegating to file read)
    auto bytes = zip_res.value().write_bytes();
    // Wait: we must validate the exact original archive bytes, not re-written ones!
    // Read file bytes directly:
    std::vector<uint8_t> raw;
    {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return Result<Document>::failure("IO_READ", "Failed to open file: " + path);
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            raw.resize(static_cast<size_t>(sz));
            if (std::fread(raw.data(), 1, raw.size(), f) != raw.size()) {
                std::fclose(f);
                return Result<Document>::failure("IO_READ", "Failed to read file: " + path);
            }
        }
        std::fclose(f);
    }
    return load_bytes(raw.data(), raw.size(), limits);
}

Result<std::vector<uint8_t>> Document::save_bytes() {
    if (pages.size() != manifest.pages.size()) {
        return Result<std::vector<uint8_t>>::failure(
            "FOLIO_SAVE", "pages.size() does not match manifest.pages.size()");
    }
    subset_embedded_fonts(*this);
    ZipArchive zip;
    zip.set_entry("mimetype", std::string_view(kMimeType), false);
    zip.set_entry("manifest.json", manifest_to_json(manifest).dump_canonical(), true);
    zip.set_entry("semantic.json", semantic_to_json(semantic).dump_canonical(), true);
    zip.set_entry("index.json", index_to_json(index).dump_canonical(), true);
    if (forms) {
        zip.set_entry("forms.json", forms->to_json().dump_canonical(), true);
    }

    for (size_t i = 0; i < pages.size(); ++i) {
        zip.set_entry(manifest.pages[i].path, pages[i].serialize(), true);
    }
    for (const auto& [path, bytes] : assets) {
        bool compress = !(path.ends_with(".png") || path.ends_with(".jpg"));
        zip.set_entry(path, bytes, compress);
    }
    for (const auto& [path, bytes] : data_files) {
        zip.set_entry(path, bytes, true);
    }
    for (const auto& [path, bytes] : attachments) {
        zip.set_entry(path, bytes, false);  // Child .folio is already a ZIP archive
    }
    for (const auto& [path, ov] : overlays) {
        zip.set_entry(path, ov, true);
    }

    // Build canonical integrity.json over ALL files (catch-all, including overlays/)
    JsonValue::Object files_map;
    for (const auto& [name, entry] : zip.entries()) {
        if (is_excluded_from_integrity(name)) continue;
        files_map[name] = Sha256::hex(entry.data);
    }
    JsonValue::Object integ;
    integ["folio"] = kFolioVersion;
    integ["alg"] = "sha256";
    integ["files"] = std::move(files_map);
    std::string integ_str = JsonValue(std::move(integ)).dump_canonical();
    integrity_sha256 = Sha256::hex(integ_str);
    zip.set_entry("integrity.json", integ_str, true);

    for (const auto& [path, sig] : signatures) zip.set_entry(path, sig, true);

    return zip.write_bytes();
}

Status Document::sign(const Signer& signer,
                      const std::string& signer_name,
                      const std::string& created_iso,
                      const std::string& sig_id) {
    // Serialize base document first to compute canonical integrity.json bytes
    auto bytes = save_bytes();
    if (!bytes) return Status::failure(bytes.error().code, bytes.error().message);
    auto zip_res = ZipArchive::read_bytes(bytes.value().data(), bytes.value().size());
    if (!zip_res) return Status::failure(zip_res.error().code, zip_res.error().message);
    const auto* integ = zip_res.value().get_entry("integrity.json");
    if (!integ) return Status::failure("INTEGRITY_MISSING", "Failed to build integrity.json");

    auto sig_bytes = signer.sign(integ->data.data(), integ->data.size());
    if (!sig_bytes) return Status::failure(sig_bytes.error().code, sig_bytes.error().message);

    SignatureRecord rec;
    rec.alg = signer.algorithm();
    rec.created = created_iso;
    rec.integrity_sha256 = Sha256::hex(integ->data);
    rec.public_key_b64 = signer.public_key_base64();
    rec.signature_b64 = base64_encode(sig_bytes.value().data(), sig_bytes.value().size());
    rec.signer = signer_name;

    std::string id = sig_id;
    if (id.empty()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02zu-sig", signatures.size() + 1);
        id = buf;
    }
    signatures["signatures/" + id + ".sig.json"] = rec.to_canonical_json();
    return Status::success();
}

Status Document::sign_field(const Signer& signer,
                            const std::string& signer_name,
                            const std::string& created_iso,
                            const std::string& field_id,
                            const std::vector<std::vector<std::array<double, 2>>>& ink,
                            const std::string& sig_id,
                            const std::vector<std::string>& witness_sig_files) {
    if (field_id.empty()) {
        return Status::failure("SIG_FIELD_INVALID", "field_id must not be empty");
    }
    bool found_box = false;
    if (forms) {
        for (const auto& f : forms->fields) {
            if (f.id == field_id && f.type == "signature_box") {
                found_box = true;
                break;
            }
        }
    }
    if (!found_box) {
        return Status::failure("SIG_FIELD_INVALID",
                               "field_id '" + field_id + "' does not reference a signature_box in forms.json");
    }
    if (ink.size() > SignatureRecord::kMaxInkStrokes) {
        return Status::failure("SIG_INK_BOUNDS", "Ink stroke count exceeds limit (64)");
    }
    size_t total_pts = 0;
    for (const auto& st : ink) {
        total_pts += st.size();
        for (const auto& pt : st) {
            if (!std::isfinite(pt[0]) || !std::isfinite(pt[1]) ||
                pt[0] < 0.0 || pt[0] > 1.0 || pt[1] < 0.0 || pt[1] > 1.0) {
                return Status::failure("SIG_INK_BOUNDS", "Ink coordinates must be normalized in [0.0, 1.0]");
            }
        }
    }
    if (total_pts > SignatureRecord::kMaxInkPoints) {
        return Status::failure("SIG_INK_BOUNDS", "Ink total point count exceeds limit (4096)");
    }
    for (const auto& [name, raw] : signatures) {
        auto existing = SignatureRecord::parse_json(raw);
        if (existing && existing.value().field_id && *existing.value().field_id == field_id) {
            return Status::failure("SIG_FIELD_DUPLICATE", "field_id '" + field_id + "' is already signed");
        }
    }

    // Resolve witness_sig_files -> SHA-256 digests of attested signatures/*.sig.json
    std::vector<std::string> witness_hashes;
    for (const auto& wf : witness_sig_files) {
        auto it = signatures.find(wf);
        if (it == signatures.end()) {
            return Status::failure("SIG_WITNESS_MISSING", "Attested signature file not found: " + wf);
        }
        witness_hashes.push_back(Sha256::hex(it->second));
    }

    auto saved = save_bytes();
    if (!saved) return Status::failure(saved.error().code, saved.error().message);
    auto zip_res = ZipArchive::read_bytes(saved.value().data(), saved.value().size());
    if (!zip_res) return Status::failure(zip_res.error().code, zip_res.error().message);
    const auto* integ = zip_res.value().get_entry("integrity.json");
    if (!integ) return Status::failure("INTEGRITY_MISSING", "Missing integrity.json");

    auto sig_bytes = signer.sign(integ->data.data(), integ->data.size());
    if (!sig_bytes) return Status::failure(sig_bytes.error().code, sig_bytes.error().message);

    SignatureRecord rec;
    rec.alg = signer.algorithm();
    rec.created = created_iso;
    rec.integrity_sha256 = Sha256::hex(integ->data);
    rec.public_key_b64 = signer.public_key_base64();
    rec.signature_b64 = base64_encode(sig_bytes.value().data(), sig_bytes.value().size());
    rec.signer = signer_name;
    rec.field_id = field_id;
    rec.ink = ink;
    rec.witness_of = std::move(witness_hashes);

    std::string app_jcs = rec.appearance_canonical_json();
    auto app_sig = signer.sign(reinterpret_cast<const uint8_t*>(app_jcs.data()), app_jcs.size());
    if (!app_sig) return Status::failure(app_sig.error().code, app_sig.error().message);
    rec.appearance_sig_b64 = base64_encode(app_sig.value().data(), app_sig.value().size());

    std::string id = sig_id;
    if (id.empty()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02zu-sig", signatures.size() + 1);
        id = buf;
    }
    signatures["signatures/" + id + ".sig.json"] = rec.to_canonical_json();
    return Status::success();
}

ValidationReport Document::verify_archive_signatures(const ZipArchive& zip,
                                                     const Verifier* custom_verifier) {
    ValidationReport report;
    const auto* integ = zip.get_entry("integrity.json");
    if (!integ) {
        report.add_error("INTEGRITY_MISSING", "Cannot verify signatures without integrity.json");
        return report;
    }
    std::string actual_integ_hash = Sha256::hex(integ->data);
    Ed25519Verifier default_verifier;
    const Verifier* v = custom_verifier ? custom_verifier : &default_verifier;

    // Parse optional forms.json to validate bound signature_box field_id claims
    std::set<std::string> valid_sig_boxes;
    if (const auto* fentry = zip.get_entry("forms.json")) {
        std::string_view fsv(reinterpret_cast<const char*>(fentry->data.data()), fentry->data.size());
        auto fj = JsonValue::parse(fsv);
        if (fj) {
            auto fs = FormSchema::from_json(fj.value());
            if (fs) {
                for (const auto& f : fs.value().fields) {
                    if (f.type == "signature_box") valid_sig_boxes.insert(f.id);
                }
            }
        }
    }
    std::set<std::string> claimed_fields;
    std::map<std::string, std::string> entry_sig_hashes;
    std::set<std::string> verified_sig_hashes;
    std::vector<std::pair<std::string, SignatureRecord>> pending_witnesses;

    for (const auto& [name, entry] : zip.entries()) {
        if (!name.starts_with("signatures/")) continue;
        if (!name.ends_with(".sig.json")) {
            report.add_error("SIG_UNKNOWN_FILE",
                             "Unexpected non-.sig.json entry inside signatures/: " + name);
            continue;
        }
        entry_sig_hashes[name] = Sha256::hex(entry.data);
    }

    for (const auto& [name, entry] : zip.entries()) {
        if (!name.starts_with("signatures/") || !name.ends_with(".sig.json")) continue;
        std::string_view sv(reinterpret_cast<const char*>(entry.data.data()), entry.data.size());
        auto rec_res = SignatureRecord::parse_json(sv);
        if (!rec_res) {
            report.add_error(rec_res.error().code, name + ": " + rec_res.error().message);
            continue;
        }
        const auto& rec = rec_res.value();
        if (rec.integrity_sha256 != actual_integ_hash) {
            report.add_error("SIGNATURE_TAMPER",
                             name + ": integrity_sha256 mismatch (document altered after signing)");
            continue;
        }
        bool is_webauthn = (rec.alg == "webauthn-es256");
        std::vector<uint8_t> pk;
        if (is_webauthn) {
            std::string werr;
            if (!verify_webauthn_es256(rec, integ->data, &werr)) {
                report.add_error("SIGNATURE_INVALID",
                                 name + ": WebAuthn ES256 verification FAILED for " + rec.signer + " (" + werr + ")");
                continue;
            }
        } else {
            if (!v->supports(rec.alg)) {
                report.add_warning("SIGNATURE_ALG", name + ": unsupported signature algorithm '" + rec.alg + "'");
                continue;
            }
            bool pk_ok = false, sig_ok = false;
            pk = base64_decode(rec.public_key_b64, &pk_ok);
            auto sig = base64_decode(rec.signature_b64, &sig_ok);
            if (!pk_ok || !sig_ok ||
                !v->verify(rec.alg, pk, sig, integ->data.data(), integ->data.size())) {
                report.add_error("SIGNATURE_INVALID",
                                 name + ": cryptographic signature verification FAILED for " + rec.signer);
                continue;
            }
        }

        // Validate optional bound visual signature appearance & witness_of attestation (Spec Section 11.2)
        bool has_field_or_ink = rec.field_id.has_value() || !rec.ink.empty();
        bool has_extended = has_field_or_ink || !rec.witness_of.empty() || rec.appearance_sig_b64.has_value();
        bool ext_ok = true;
        if (has_extended) {
            if (has_field_or_ink) {
                if (!rec.field_id || rec.field_id->empty() || valid_sig_boxes.count(*rec.field_id) == 0) {
                    report.add_error("SIG_FIELD_INVALID",
                                     name + ": field_id must reference a signature_box in forms.json");
                    ext_ok = false;
                } else if (!claimed_fields.insert(*rec.field_id).second) {
                    report.add_error("SIG_FIELD_DUPLICATE",
                                     name + ": duplicate signature claiming signature_box '" + *rec.field_id + "'");
                    ext_ok = false;
                }
                if (ext_ok && rec.ink.size() > SignatureRecord::kMaxInkStrokes) {
                    report.add_error("SIG_INK_BOUNDS", name + ": ink stroke count exceeds limit (64)");
                    ext_ok = false;
                }
                if (ext_ok && !is_webauthn) {
                    size_t total_pts = 0;
                    bool bounds_ok = true;
                    for (const auto& st : rec.ink) {
                        total_pts += st.size();
                        for (const auto& pt : st) {
                            if (!std::isfinite(pt[0]) || !std::isfinite(pt[1]) ||
                                pt[0] < 0.0 || pt[0] > 1.0 || pt[1] < 0.0 || pt[1] > 1.0) {
                                bounds_ok = false;
                                break;
                            }
                        }
                        if (!bounds_ok) break;
                    }
                    if (!bounds_ok || total_pts > SignatureRecord::kMaxInkPoints) {
                        report.add_error("SIG_INK_BOUNDS",
                                         name + ": ink coordinates must be in [0.0, 1.0] and <= 4096 points");
                        ext_ok = false;
                    }
                }
            }
            if (ext_ok && !is_webauthn) {
                bool asig_ok = false;
                auto asig = rec.appearance_sig_b64 ? base64_decode(*rec.appearance_sig_b64, &asig_ok)
                                                   : std::vector<uint8_t>{};
                std::string app_jcs = rec.appearance_canonical_json();
                if (!asig_ok ||
                    !v->verify(rec.alg, pk, asig,
                               reinterpret_cast<const uint8_t*>(app_jcs.data()), app_jcs.size())) {
                    report.add_error("SIG_APPEARANCE_INVALID",
                                     name + ": appearance_sig verification FAILED (visual ink or witness_of tampered)");
                    ext_ok = false;
                }
            }
        }
        if (ext_ok) {
            verified_sig_hashes.insert(entry_sig_hashes[name]);
            if (!rec.witness_of.empty()) {
                pending_witnesses.emplace_back(name, rec);
            }
        }
    }

    // Verify all witness_of hashes reference other verified signatures in this archive
    for (const auto& [name, rec] : pending_witnesses) {
        const std::string& self_hash = entry_sig_hashes[name];
        for (const auto& target_hash : rec.witness_of) {
            if (target_hash == self_hash) {
                report.add_error("SIG_WITNESS_SELF", name + ": witness_of must not reference itself");
            } else if (verified_sig_hashes.count(target_hash) == 0) {
                report.add_error("SIG_WITNESS_MISSING",
                                 name + ": witness_of target signature hash not found or invalid: " + target_hash);
            }
        }
    }
    return report;
}

Status Document::save_file(const std::string& path) {
    auto bytes = save_bytes();
    if (!bytes) return Status::failure(bytes.error().code, bytes.error().message);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return Status::failure("IO_WRITE", "Failed to open output file: " + path);
    if (!bytes.value().empty() &&
        std::fwrite(bytes.value().data(), 1, bytes.value().size(), f) != bytes.value().size()) {
        std::fclose(f);
        return Status::failure("IO_WRITE", "Failed to write file: " + path);
    }
    std::fclose(f);
    return Status::success();
}

ValidationReport Document::validate() const {
    ValidationReport report;

    if (!is_supported_major_version(manifest.folio)) {
        report.add_error("MANIFEST_VERSION", "Unsupported folio major version: " + manifest.folio);
    }
    if (manifest.origin != "native" && manifest.origin != "scanned-ocr" && manifest.origin != "generated") {
        report.add_error("MANIFEST_ORIGIN", "Invalid manifest.origin: " + manifest.origin);
    }
    if (manifest.color_space != "srgb" && manifest.color_space != "display-p3" && manifest.color_space != "cmyk") {
        report.add_error("MANIFEST_COLOR", "Invalid manifest.color_space: " + manifest.color_space);
    }
    if (manifest.color_space == "cmyk" && (!manifest.icc_profile || assets.find(*manifest.icc_profile) == assets.end())) {
        report.add_error("MANIFEST_ICC", "color_space 'cmyk' requires an embedded icc_profile asset");
    }
    if (manifest.pages.size() != pages.size()) {
        report.add_error("PAGE_COUNT", "Manifest page count does not match loaded pages");
    }
    for (size_t i = 0; i < manifest.pages.size(); ++i) {
        const auto& pd = manifest.pages[i];
        if (pd.width <= 0.0 || pd.width > kMaxPageDimensionMm ||
            pd.height <= 0.0 || pd.height > kMaxPageDimensionMm) {
            report.add_error("PAGE_DIM", "Page " + std::to_string(i + 1) + " dimensions out of bounds (0..5000 mm)");
        }
    }

    // Semantic tree validation
    if (semantic.type != "doc") {
        report.add_error("SEMANTIC_ROOT", "Root semantic node must have type 'doc'");
    }
    std::map<std::string, const SemanticNode*> node_map;
    collect_semantic_nodes(semantic, node_map, report);

    // Spatial index validation
    for (const auto& [nid, spans] : index.nodes) {
        if (node_map.find(nid) == node_map.end()) {
            report.add_error("INDEX_ORPHAN", "index.json references unknown node_id: " + nid);
        }
        for (const auto& sp : spans) {
            if (sp.page < 1 || sp.page > int(manifest.pages.size())) {
                report.add_error("INDEX_PAGE", "index.json page out of range for node: " + nid);
            }
        }
    }

    // Asset hash & allowlist validation
    for (const auto& [path, bytes] : assets) {
        std::string prefix = "assets/sha256/";
        if (!path.starts_with(prefix)) {
            report.add_error("ASSET_PATH", "Asset outside assets/sha256/: " + path);
            continue;
        }
        std::string rest = path.substr(prefix.size());
        size_t dot = rest.rfind('.');
        if (dot == std::string::npos || dot != 64) {
            report.add_error("ASSET_NAME", "Asset filename must be <64-hex>.<ext>: " + path);
            continue;
        }
        std::string expected_hex = rest.substr(0, dot);
        std::string ext = rest.substr(dot + 1);
        if (!is_allowed_asset_ext(ext)) {
            report.add_error("ASSET_EXT", "Forbidden asset format: ." + ext);
        }
        std::string actual_hex = Sha256::hex(bytes);
        if (actual_hex != expected_hex) {
            report.add_error("ASSET_HASH", "SHA-256 mismatch for asset: " + path);
        }
        validate_asset_binary(path, ext, bytes, manifest.color_space, report);
    }

    // Audit every .fpg page and accumulate visible text per node
    std::map<std::string, std::string> visual_node_texts;
    for (size_t i = 0; i < pages.size() && i < manifest.pages.size(); ++i) {
        auto audit = audit_fpg_page(pages[i], int(i + 1), manifest.pages[i].width, manifest.pages[i].height, manifest);
        for (auto& iss : audit.issues) report.issues.push_back(std::move(iss));
        for (const auto& nid : audit.drawn_nodes) {
            if (node_map.find(nid) == node_map.end()) {
                report.add_error("FPG_NODE", "Page " + std::to_string(i + 1) + " references unknown #node " + nid);
            } else if (index.nodes.find(nid) == index.nodes.end()) {
                report.add_error("INDEX_MISSING", "Rendered #node '" + nid + "' on page " +
                                                  std::to_string(i + 1) + " is missing from index.json");
            }
        }
        for (const auto& [nid, txt] : audit.node_texts) {
            visual_node_texts[nid] += txt;
        }
    }

    // Semantic-Visual Parity Check (mandatory for native & generated documents; math uses latex as ground truth)
    if (manifest.origin != "scanned-ocr") {
        for (const auto& [nid, nptr] : node_map) {
            if (nptr->type == "math") continue;
            if (!nptr->text || nptr->text->empty()) continue;
            std::string sem_norm = normalize_whitespace(*nptr->text);
            auto it = visual_node_texts.find(nid);
            std::string vis_norm = (it == visual_node_texts.end()) ? "" : normalize_whitespace(it->second);
            if (sem_norm != vis_norm) {
                report.add_error("PARITY_MISMATCH",
                                 "Semantic-visual text mismatch on #node " + nid +
                                 ": semantic=\"" + sem_norm + "\" vs visual=\"" + vis_norm + "\"");
            }
        }
    }

    // Binder / Portfolio mode: validate declared attachments/*.folio
    for (const auto& att_path : manifest.attachments) {
        if (!att_path.starts_with("attachments/") || !att_path.ends_with(".folio")) {
            report.add_error("ATTACHMENT_PATH", "Attachment must be attachments/<id>.folio: " + att_path);
            continue;
        }
        auto ait = attachments.find(att_path);
        if (ait == attachments.end()) {
            report.add_error("ATTACHMENT_MISSING", "Manifest references missing attachment: " + att_path);
            continue;
        }
        auto child_rep = Document::validate_bytes(ait->second.data(), ait->second.size());
        if (!child_rep.valid()) {
            report.add_error("ATTACHMENT_INVALID", "Embedded child .folio failed validation: " + att_path);
        }
    }

    return report;
}

namespace {
bool redact_semantic_node(SemanticNode& n, const std::string& target_id) {
    if (n.id == target_id) {
        n.text.reset();
        n.latex.reset();
        if (n.type == "figure") n.alt = "[REDACTED]";
        return true;
    }
    for (auto& c : n.children) {
        if (redact_semantic_node(c, target_id)) return true;
    }
    return false;
}
}  // namespace

Status Document::redact_node(const std::string& node_id) {
    if (!redact_semantic_node(semantic, node_id)) {
        return Status::failure("REDACT_NODE", "Semantic node not found: " + node_id);
    }
    index.nodes.erase(node_id);
    for (auto& pg : pages) {
        std::vector<FpgOp> kept;
        kept.reserve(pg.ops.size());
        std::string cur_node;
        bool in_target = false;
        for (const auto& op : pg.ops) {
            if (op.kind == FpgOpKind::Node) {
                cur_node = op.str_arg;
                in_target = (cur_node == node_id);
                if (!in_target) kept.push_back(op);
                continue;
            }
            if (op.kind == FpgOpKind::Artifact) {
                cur_node.clear();
                in_target = false;
                kept.push_back(op);
                continue;
            }
            if (in_target && (op.kind == FpgOpKind::Text || op.kind == FpgOpKind::Glyphs ||
                              op.kind == FpgOpKind::Image || op.kind == FpgOpKind::DoFill ||
                              op.kind == FpgOpKind::DoFillEo || op.kind == FpgOpKind::DoStroke)) {
                continue;  // Destructively purge visual marks of redacted node
            }
            kept.push_back(op);
        }
        pg.ops = std::move(kept);
    }
    data_files.erase("data/source.md");  // Never leak redacted text via embedded source
    signatures.clear();  // Redaction produces a new unsigned revision
    return Status::success();
}

namespace {

struct CharBox {
    size_t b0 = 0;
    size_t b1 = 0;
    double x0 = 0.0;
    double x1 = 0.0;
};

std::vector<CharBox> measure_text_chars_mm(const Document& doc,
                                           const std::string& font_id,
                                           double size_mm,
                                           double start_x,
                                           const std::string& utf8) {
    std::vector<CharBox> out;
    stbtt_fontinfo fi{};
    bool has_font = false;
    float scale = 0.0f;
    auto fit = doc.manifest.fonts.find(font_id);
    if (fit != doc.manifest.fonts.end()) {
        auto ait = doc.assets.find(fit->second.asset);
        if (ait != doc.assets.end() && ait->second.size() >= 16 &&
            stbtt_InitFont(&fi, ait->second.data(), 0)) {
            has_font = true;
            scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(size_mm));
        }
    }

    double pen = start_x;
    size_t pos = 0;
    int prev_gid = 0;
    while (pos < utf8.size()) {
        size_t b0 = pos;
        unsigned char c = static_cast<unsigned char>(utf8[pos++]);
        uint32_t cp = 0;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0 && pos < utf8.size())
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[pos++]) & 0x3F);
        else if ((c & 0xF0) == 0xE0 && pos + 1 < utf8.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(utf8[pos]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[pos + 1]) & 0x3F);
            pos += 2;
        } else if ((c & 0xF8) == 0xF0 && pos + 2 < utf8.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(utf8[pos]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(utf8[pos + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[pos + 2]) & 0x3F);
            pos += 3;
        } else cp = 0xFFFD;
        size_t b1 = pos;

        double adv_mm = size_mm * 0.50;
        if (has_font) {
            int gid = stbtt_FindGlyphIndex(&fi, int(cp));
            if (prev_gid != 0) pen += double(stbtt_GetGlyphKernAdvance(&fi, prev_gid, gid)) * double(scale);
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&fi, gid, &adv, &lsb);
            adv_mm = double(adv) * double(scale);
            prev_gid = gid;
        }
        out.push_back(CharBox{b0, b1, pen, pen + adv_mm});
        pen += adv_mm;
    }
    return out;
}

void update_semantic_text_from_map(SemanticNode& n,
                                   const std::set<std::string>& touched,
                                   const std::map<std::string, std::string>& vis_map) {
    if (touched.count(n.id) > 0 && n.type != "math") {
        auto it = vis_map.find(n.id);
        if (it == vis_map.end() || it->second.empty()) {
            n.text.reset();
        } else {
            n.text = it->second;
        }
    }
    for (auto& c : n.children) update_semantic_text_from_map(c, touched, vis_map);
}

void resync_touched_semantic_nodes(Document& doc, const std::set<std::string>& touched) {
    if (touched.empty()) return;
    std::map<std::string, std::string> vis_map;
    for (size_t i = 0; i < doc.pages.size() && i < doc.manifest.pages.size(); ++i) {
        auto audit = audit_fpg_page(doc.pages[i], int(i + 1),
                                    doc.manifest.pages[i].width, doc.manifest.pages[i].height, doc.manifest);
        for (const auto& [nid, txt] : audit.node_texts) {
            if (touched.count(nid) == 0) continue;
            vis_map[nid] += txt;
        }
    }
    update_semantic_text_from_map(doc.semantic, touched, vis_map);
    for (const auto& nid : touched) {
        if (vis_map.find(nid) == vis_map.end() || vis_map[nid].empty()) {
            doc.index.nodes.erase(nid);
        }
    }
}

void append_black_bar(std::vector<FpgOp>& ops, double x, double y, double w, double h) {
    if (w <= 0.0 || h <= 0.0) return;
    ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.0, 0.0, 0.0, 1.0}, {}});
    ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {x, y, w, h}, {}});
    ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
}

void emit_surviving_text_runs(std::vector<FpgOp>& dst,
                              const FpgOp& orig_op,
                              const std::vector<CharBox>& boxes,
                              const std::vector<bool>& kill) {
    size_t i = 0;
    while (i < boxes.size()) {
        while (i < boxes.size() && kill[i]) ++i;
        if (i >= boxes.size()) break;
        size_t j = i;
        while (j < boxes.size() && !kill[j]) ++j;
        // Trim leading/trailing ASCII spaces from surviving split fragments
        size_t s = i, e = j;
        while (s < e && boxes[s].b1 - boxes[s].b0 == 1 && orig_op.text_arg[boxes[s].b0] == ' ') ++s;
        while (e > s && boxes[e - 1].b1 - boxes[e - 1].b0 == 1 && orig_op.text_arg[boxes[e - 1].b0] == ' ') --e;
        if (s < e) {
            FpgOp kept_op = orig_op;
            kept_op.nums[0] = boxes[s].x0;
            kept_op.text_arg = orig_op.text_arg.substr(boxes[s].b0, boxes[e - 1].b1 - boxes[s].b0);
            dst.push_back(std::move(kept_op));
        }
        i = j;
    }
}

}  // namespace

Status Document::redact_rect(int page_1idx,
                             double x0_mm, double y0_mm,
                             double x1_mm, double y1_mm,
                             size_t* out_chars_redacted) {
    if (out_chars_redacted) *out_chars_redacted = 0;
    if (page_1idx < 1 || size_t(page_1idx) > pages.size()) {
        return Status::failure("REDACT_PAGE", "Page out of range for redaction");
    }
    double rx0 = std::min(x0_mm, x1_mm), ry0 = std::min(y0_mm, y1_mm);
    double rx1 = std::max(x0_mm, x1_mm), ry1 = std::max(y0_mm, y1_mm);

    auto& pg = pages[size_t(page_1idx - 1)];
    std::vector<FpgOp> new_ops;
    new_ops.reserve(pg.ops.size() + 16);
    std::set<std::string> touched_nodes;
    std::string cur_node;
    std::string cur_font;
    double cur_size = 3.5;
    size_t killed_chars = 0;

    for (const auto& op : pg.ops) {
        if (op.kind == FpgOpKind::Node) {
            cur_node = op.str_arg;
            new_ops.push_back(op);
            continue;
        }
        if (op.kind == FpgOpKind::Artifact) {
            cur_node.clear();
            new_ops.push_back(op);
            continue;
        }
        if (op.kind == FpgOpKind::Font) {
            cur_font = op.str_arg;
            cur_size = op.nums[0];
            new_ops.push_back(op);
            continue;
        }
        if (op.kind == FpgOpKind::Text && !op.text_arg.empty()) {
            double ty0 = op.nums[1] - cur_size * 0.85;
            double ty1 = op.nums[1] + cur_size * 0.22;
            if (ty1 > ry0 && ty0 < ry1) {
                auto boxes = measure_text_chars_mm(*this, cur_font, cur_size, op.nums[0], op.text_arg);
                std::vector<bool> kill(boxes.size(), false);
                bool any_hit = false;
                for (size_t i = 0; i < boxes.size(); ++i) {
                    if (boxes[i].x1 > rx0 && boxes[i].x0 < rx1) {
                        kill[i] = true;
                        any_hit = true;
                        ++killed_chars;
                    }
                }
                if (any_hit) {
                    if (!cur_node.empty()) touched_nodes.insert(cur_node);
                    emit_surviving_text_runs(new_ops, op, boxes, kill);
                    continue;
                }
            }
        }
        new_ops.push_back(op);
    }

    append_black_bar(new_ops, rx0, ry0, rx1 - rx0, ry1 - ry0);
    pg.ops = std::move(new_ops);
    resync_touched_semantic_nodes(*this, touched_nodes);
    data_files.erase("data/source.md");  // Mandatory SPEC 10.2: never leak redacted text via embedded source
    signatures.clear();
    if (out_chars_redacted) *out_chars_redacted = killed_chars;
    return Status::success();
}

Status Document::redact_text(const std::string& needle,
                             bool case_insensitive,
                             size_t* out_hits) {
    if (out_hits) *out_hits = 0;
    if (needle.empty()) return Status::failure("REDACT_TEXT", "Redaction search term must not be empty");

    auto norm_str = [&](const std::string& s) {
        if (!case_insensitive) return s;
        std::string r = s;
        for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return r;
    };
    std::string ndl = norm_str(needle);
    std::set<std::string> touched_nodes;
    size_t total_hits = 0;

    for (size_t p = 0; p < pages.size(); ++p) {
        auto& pg = pages[p];
        std::vector<FpgOp> new_ops;
        new_ops.reserve(pg.ops.size() + 16);
        std::vector<std::array<double, 4>> bars;
        std::string cur_node, cur_font;
        double cur_size = 3.5;

        for (const auto& op : pg.ops) {
            if (op.kind == FpgOpKind::Node) { cur_node = op.str_arg; new_ops.push_back(op); continue; }
            if (op.kind == FpgOpKind::Artifact) { cur_node.clear(); new_ops.push_back(op); continue; }
            if (op.kind == FpgOpKind::Font) { cur_font = op.str_arg; cur_size = op.nums[0]; new_ops.push_back(op); continue; }
            if (op.kind == FpgOpKind::Text && !op.text_arg.empty()) {
                std::string hay = norm_str(op.text_arg);
                size_t found = hay.find(ndl);
                if (found != std::string::npos) {
                    auto boxes = measure_text_chars_mm(*this, cur_font, cur_size, op.nums[0], op.text_arg);
                    std::vector<bool> kill(boxes.size(), false);
                    size_t pos = found;
                    while (pos != std::string::npos) {
                        size_t mend = pos + ndl.size();
                        double bx0 = 1e9, bx1 = -1e9;
                        for (size_t i = 0; i < boxes.size(); ++i) {
                            if (boxes[i].b1 > pos && boxes[i].b0 < mend) {
                                kill[i] = true;
                                bx0 = std::min(bx0, boxes[i].x0);
                                bx1 = std::max(bx1, boxes[i].x1);
                            }
                        }
                        if (bx1 > bx0) {
                            bars.push_back({bx0 - 0.3, op.nums[1] - cur_size * 0.88,
                                            (bx1 - bx0) + 0.6, cur_size * 1.12});
                            ++total_hits;
                        }
                        pos = hay.find(ndl, mend);
                    }
                    if (!cur_node.empty()) touched_nodes.insert(cur_node);
                    emit_surviving_text_runs(new_ops, op, boxes, kill);
                    continue;
                }
            }
            new_ops.push_back(op);
        }
        for (const auto& b : bars) append_black_bar(new_ops, b[0], b[1], b[2], b[3]);
        pg.ops = std::move(new_ops);
    }

    resync_touched_semantic_nodes(*this, touched_nodes);
    data_files.erase("data/source.md");
    signatures.clear();
    if (out_hits) *out_hits = total_hits;
    return Status::success();
}

ValidationReport Document::validate_bytes(const uint8_t* data, size_t len, const ZipLimits& limits) {
    ValidationReport report;
    auto zip_res = ZipArchive::read_bytes(data, len, limits);
    if (!zip_res) {
        report.add_error(zip_res.error().code, zip_res.error().message);
        return report;
    }
    const auto& zip = zip_res.value();

    // ISO/IEC 21320-1 strict order check: mimetype must be entry #1
    if (zip.original_order().empty() || zip.original_order()[0] != "mimetype") {
        report.add_error("ZIP_ORDER", "Entry #1 in archive MUST be 'mimetype'");
    }
    for (size_t i = 2; i < zip.original_order().size(); ++i) {
        if (zip.original_order()[i - 1] > zip.original_order()[i]) {
            report.add_error("ZIP_ORDER", "Entries after 'mimetype' MUST be sorted lexicographically");
            break;
        }
    }

    // Enforce strict Folio v1.0 archive path allowlist (no arbitrary binaries or unknown entries)
    for (const auto& [name, entry] : zip.entries()) {
        bool allowed =
            (name == "mimetype" || name == "manifest.json" || name == "semantic.json" ||
             name == "index.json" || name == "integrity.json" || name == "forms.json" ||
             (name.starts_with("pages/") && name.ends_with(".fpg")) ||
             name.starts_with("assets/sha256/") ||
             (name.starts_with("attachments/") && name.ends_with(".folio")) ||
             (name.starts_with("overlays/") && name.ends_with(".json")) ||
             name.starts_with("signatures/"));
        if (!allowed && name.starts_with("data/")) {
            bool ext_ok = name.ends_with(".json") || name.ends_with(".csv") ||
                          name.ends_with(".md") || name.ends_with(".txt") ||
                          name.ends_with(".tsv") || name.ends_with(".xml");
            if (!ext_ok) {
                report.add_error("DATA_DISALLOWED_EXT",
                                 "Disallowed extension in data/ (expected UTF-8 text dataset): " + name);
                continue;
            }
            bool has_nul = std::find(entry.data.begin(), entry.data.end(), uint8_t(0)) != entry.data.end();
            if (has_nul) {
                report.add_error("DATA_BINARY", "Binary NUL bytes forbidden in data/ file: " + name);
                continue;
            }
            allowed = true;
        }
        if (!allowed) {
            report.add_error("ARCHIVE_UNKNOWN_ENTRY",
                             "Disallowed or unknown entry in Folio archive: " + name);
        }
    }

    // Verify integrity.json matches every base file
    const auto* integ_entry = zip.get_entry("integrity.json");
    if (!integ_entry) {
        report.add_error("INTEGRITY_MISSING", "Missing required integrity.json");
    } else {
        std::string_view isv(reinterpret_cast<const char*>(integ_entry->data.data()), integ_entry->data.size());
        auto ij = JsonValue::parse(isv);
        if (!ij || !ij.value().is_object()) {
            report.add_error("INTEGRITY_JSON", "Malformed integrity.json");
        } else {
            const auto* files = ij.value().get("files");
            if (!files || !files->is_object()) {
                report.add_error("INTEGRITY_FILES", "integrity.json missing 'files' map");
            } else {
                const auto& fmap = files->as_object();
                for (const auto& [name, entry] : zip.entries()) {
                    if (is_excluded_from_integrity(name)) continue;
                    auto it = fmap.find(name);
                    if (it == fmap.end() || !it->second.is_string()) {
                        report.add_error("INTEGRITY_UNHASHED", "Base file missing from integrity.json: " + name);
                        continue;
                    }
                    std::string actual = Sha256::hex(entry.data);
                    if (actual != it->second.as_string()) {
                        report.add_error("INTEGRITY_TAMPER", "SHA-256 tamper detected in: " + name);
                    }
                }
                for (const auto& [name, _] : fmap) {
                    if (!zip.has_entry(name)) {
                        report.add_error("INTEGRITY_DELETED", "File listed in integrity.json is missing: " + name);
                    }
                }
            }
        }
    }

    // Verify all detached cryptographic signatures if present
    auto sig_rep = verify_archive_signatures(zip);
    for (auto& iss : sig_rep.issues) report.issues.push_back(std::move(iss));

    auto doc_res = load_bytes(data, len, limits);
    if (!doc_res) {
        report.add_error(doc_res.error().code, doc_res.error().message);
        return report;
    }
    auto doc_rep = doc_res.value().validate();
    for (auto& iss : doc_rep.issues) report.issues.push_back(std::move(iss));
    return report;
}

ValidationReport Document::validate_file(const std::string& path, const ZipLimits& limits) {
    ValidationReport report;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        report.add_error("IO_READ", "Failed to open file: " + path);
        return report;
    }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> raw;
    if (sz > 0) {
        raw.resize(static_cast<size_t>(sz));
        if (std::fread(raw.data(), 1, raw.size(), f) != raw.size()) {
            std::fclose(f);
            report.add_error("IO_READ", "Failed to read file: " + path);
            return report;
        }
    }
    std::fclose(f);
    return validate_bytes(raw.data(), raw.size(), limits);
}

std::string Document::extract_text() const {
    std::string out;
    extract_text_impl(semantic, out);
    return out;
}

std::string Document::extract_markdown() const {
    std::string out;
    extract_md_impl(semantic, out);
    return out;
}

Document Document::create_demo() {
    Document doc;
    doc.manifest.id = "urn:uuid:folio-demo-0001";
    doc.manifest.title = "Folio v1.0 Reference Document";
    doc.manifest.authors = {"System 1"};
    doc.manifest.lang = "en-AU";
    doc.manifest.created = "2026-12-28T12:00:00Z";
    doc.manifest.origin = "native";
    doc.manifest.generator = "libfolio 1.0";
    doc.manifest.color_space = "srgb";
    doc.manifest.description = "A self-contained, AI-safe, archival Folio v1.0 demonstration document.";
    doc.manifest.rights = "CC0-1.0";

    // Embed real TrueType fonts when present on the host, falling back to minimal placeholder
    auto load_or_fallback = [](const char* path) -> std::vector<uint8_t> {
        FILE* f = std::fopen(path, "rb");
        if (!f) return {'O', 'T', 'T', 'O', 0, 1, 0, 0};
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
        if (!buf.empty() && std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
        std::fclose(f);
        return buf.empty() ? std::vector<uint8_t>{'O', 'T', 'T', 'O', 0, 1, 0, 0} : buf;
    };
    std::string body_asset = doc.add_asset("ttf", load_or_fallback("/usr/share/fonts/truetype/lato/Lato-Regular.ttf"));
    std::string bold_asset = doc.add_asset("ttf", load_or_fallback("/usr/share/fonts/truetype/lato/Lato-Bold.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{body_asset, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{bold_asset, "Lato", "normal", 700};
    doc.manifest.pages.push_back(PageDescriptor{"pages/0001.fpg", 210.0, 297.0, 0.0});

    doc.semantic.id = "root";
    doc.semantic.type = "doc";
    {
        SemanticNode n1; n1.id = "n1"; n1.type = "h1"; n1.text = "Folio v1.0 Reference Document";
        SemanticNode n2; n2.id = "n2"; n2.type = "p"; n2.text = "This archival document binds every visible glyph to a verified semantic node.";
        doc.semantic.children = {std::move(n1), std::move(n2)};
    }

    doc.index.nodes["n1"] = {NodeSpan{1, 20.0, 22.0, 170.0, 10.0}};
    doc.index.nodes["n2"] = {NodeSpan{1, 20.0, 40.0, 170.0, 8.0}};

    FpgPage p1;
    p1.ops = {
        FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}},
        FpgOp{FpgOpKind::Font, 0, "f_body", "", {3.0}, {}},
        FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.45, 0.45, 1.0}, {}},
        FpgOp{FpgOpKind::Text, 0, "", "Folio v1.0 — Archival Standard", {20.0, 12.0}, {}},
        FpgOp{FpgOpKind::Node, 0, "n1", "", {}, {}},
        FpgOp{FpgOpKind::Font, 0, "f_bold", "", {7.0}, {}},
        FpgOp{FpgOpKind::Fill, 0, "", "", {0.08, 0.08, 0.08, 1.0}, {}},
        FpgOp{FpgOpKind::Text, 0, "", "Folio v1.0 Reference Document", {20.0, 30.0}, {}},
        FpgOp{FpgOpKind::Node, 0, "n2", "", {}, {}},
        FpgOp{FpgOpKind::Font, 0, "f_body", "", {3.88}, {}},
        FpgOp{FpgOpKind::Fill, 0, "", "", {0.15, 0.15, 0.15, 1.0}, {}},
        FpgOp{FpgOpKind::Text, 0, "", "This archival document binds every visible glyph to a verified semantic node.", {20.0, 46.0}, {}}
    };
    doc.pages.push_back(std::move(p1));
    return doc;
}

}  // namespace folio
