// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/markdown.hpp"
#include "folio/odt.hpp"
#include "folio/render.hpp"

#include <ctime>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

namespace {

void print_usage() {
    std::cout
        << "folio — Reference CLI for the Folio v1.0 Archival Document Standard\n\n"
        << "Usage:\n"
        << "  folio demo <out.folio>                           Create a valid v1.0 demo .folio file\n"
        << "  folio build [--fonts=subset|editable|full] <in.md> <out.folio> [author]\n"
        << "                                                   Compile Markdown into a multi-page .folio\n"
        << "  folio import <in.odt> <out.folio> [author]       Convert OpenDocument (.odt) into a valid .folio\n"
        << "  folio validate [--json] <file.folio>             Validate ZIP, integrity, signatures, parity & visibility\n"
        << "  folio inspect [--json] <file.folio>              Display manifest metadata, pages, layers, signatures & SHA-256\n"
        << "  folio text <file.folio>                          Extract clean UTF-8 plain text from semantic.json\n"
        << "  folio md <file.folio>                            Extract clean Markdown from semantic.json\n"
        << "  folio keygen <secret.key> <public.key>           Generate an audited Ed25519 signing keypair\n"
        << "  folio sign <in.folio> <secret.key> <signer> <out.folio>  Attach an Ed25519 signature\n"
        << "  folio render <file.folio> <out_prefix> [dpi]     Rasterize pages to <out_prefix>-0001.png (default 150 DPI)\n"
        << "  folio pdf <file.folio> <out.pdf>                 Export native vector PDF (searchable text & clickable links)\n"
        << "  folio raster <file.folio> <out.pwg> [dpi]        Export PWG 5102.4 Raster for IPP printing (default 300 DPI)\n"
        << "  folio encrypt <in.folio> <out.folio.enc> <pass>  Wrap .folio in Argon2id + XChaCha20-Poly1305 envelope\n"
        << "  folio decrypt <in.folio.enc> <out.folio> <pass>  Decrypt a .folio.enc envelope\n"
        << "  folio redact-text <in.folio> <text> <out.folio>  Surgically redact all occurrences of <text> (SPEC 10.2)\n";
}

std::string now_utc_iso() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }

    std::string cmd = argv[1];

    if (cmd == "demo") {
        auto doc = folio::Document::create_demo();
        auto st = doc.save_file(argv[2]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Created " << argv[2] << "\n"
                  << "  integrity sha256: " << doc.integrity_sha256 << "\n";
        return 0;
    }

    if (cmd == "build" && argc >= 4) {
        folio::FontEmbedMode font_mode = folio::FontEmbedMode::Subset;
        std::vector<std::string> pos;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--fonts=subset") font_mode = folio::FontEmbedMode::Subset;
            else if (a == "--fonts=editable") font_mode = folio::FontEmbedMode::Editable;
            else if (a == "--fonts=full") font_mode = folio::FontEmbedMode::Full;
            else pos.push_back(a);
        }
        if (pos.size() < 2) { print_usage(); return 1; }
        std::ifstream ifs(pos[0], std::ios::binary);
        if (!ifs) {
            std::cerr << "Error: failed to open " << pos[0] << "\n";
            return 1;
        }
        std::ostringstream ss;
        ss << ifs.rdbuf();
        folio::MarkdownOptions opts;
        opts.created = now_utc_iso();
        if (pos.size() >= 3) opts.author = pos[2];
        auto doc = folio::compile_markdown(ss.str(), opts);
        doc.font_embed_mode = font_mode;
        auto st = doc.save_file(pos[1]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Built " << pos[1] << " (" << doc.pages.size() << " page(s), "
                  << doc.index.nodes.size() << " indexed node(s), fonts="
                  << (doc.manifest.font_embedding ? *doc.manifest.font_embedding : "subset") << ")\n"
                  << "  integrity sha256: " << doc.integrity_sha256 << "\n";
        return 0;
    }

    if (cmd == "import" && argc >= 4) {
        folio::OdtOptions opts;
        opts.created = now_utc_iso();
        if (argc >= 5) opts.author = argv[4];
        auto doc_res = folio::import_odt_file(argv[2], opts);
        if (!doc_res) {
            std::cerr << "Error [" << doc_res.error().code << "]: " << doc_res.error().message << "\n";
            return 1;
        }
        auto st = doc_res.value().save_file(argv[3]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Imported " << argv[2] << " -> " << argv[3]
                  << " (" << doc_res.value().pages.size() << " page(s), "
                  << doc_res.value().index.nodes.size() << " indexed node(s))\n"
                  << "  integrity sha256: " << doc_res.value().integrity_sha256 << "\n";
        return 0;
    }

    if (cmd == "keygen" && argc >= 4) {
        auto kp = folio::Ed25519KeyPair::generate();
        if (!kp) {
            std::cerr << "Error [" << kp.error().code << "]: " << kp.error().message << "\n";
            return 1;
        }
        auto s1 = kp.value().save_secret_key_file(argv[2]);
        auto s2 = kp.value().save_public_key_file(argv[3]);
        if (!s1 || !s2) {
            std::cerr << "Error saving keypair files\n";
            return 1;
        }
        std::cout << "Generated Ed25519 keypair:\n"
                  << "  secret: " << argv[2] << "\n"
                  << "  public: " << argv[3] << " (" << kp.value().public_key_base64() << ")\n";
        return 0;
    }

    if (cmd == "sign" && argc >= 6) {
        auto doc_res = folio::Document::load_file(argv[2]);
        if (!doc_res) {
            std::cerr << "Error [" << doc_res.error().code << "]: " << doc_res.error().message << "\n";
            return 1;
        }
        auto kp_res = folio::Ed25519KeyPair::load_secret_key_file(argv[3]);
        if (!kp_res) {
            std::cerr << "Error [" << kp_res.error().code << "]: " << kp_res.error().message << "\n";
            return 1;
        }
        folio::Ed25519Signer signer(kp_res.value());
        auto st = doc_res.value().sign(signer, argv[4], now_utc_iso());
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        auto sv = doc_res.value().save_file(argv[5]);
        if (!sv) {
            std::cerr << "Error [" << sv.error().code << "]: " << sv.error().message << "\n";
            return 1;
        }
        std::cout << "Signed " << argv[5] << " (" << doc_res.value().signatures.size()
                  << " signature(s), integrity sha256: " << doc_res.value().integrity_sha256 << ")\n";
        return 0;
    }

    if (cmd == "validate") {
        bool as_json = false;
        std::string target;
        for (int i = 2; i < argc; ++i) {
            if (std::string(argv[i]) == "--json") as_json = true;
            else if (target.empty()) target = argv[i];
        }
        if (target.empty()) { print_usage(); return 1; }
        auto rep = folio::Document::validate_file(target);
        if (as_json) {
            folio::JsonValue::Object o;
            o["file"] = target;
            o["valid"] = rep.valid();
            folio::JsonValue::Array arr;
            for (const auto& iss : rep.issues) {
                folio::JsonValue::Object io;
                io["code"] = iss.code;
                io["message"] = iss.message;
                io["severity"] = (iss.severity == folio::ValidationIssue::Severity::Error)
                                     ? std::string("error")
                                     : std::string("warning");
                arr.emplace_back(std::move(io));
            }
            o["issues"] = std::move(arr);
            std::cout << folio::JsonValue(std::move(o)).dump_canonical() << "\n";
            return rep.valid() ? 0 : 2;
        }
        if (rep.valid()) {
            std::cout << "VALID: " << target << " conforms to Folio v1.0\n";
            return 0;
        }
        std::cerr << "INVALID: " << target << " (" << rep.issues.size() << " issue(s))\n";
        for (const auto& iss : rep.issues) {
            std::cerr << "  [" << (iss.severity == folio::ValidationIssue::Severity::Error ? "ERROR" : "WARN")
                      << " " << iss.code << "] " << iss.message << "\n";
        }
        return 2;
    }

    if (cmd == "inspect") {
        bool as_json = false;
        std::string target;
        for (int i = 2; i < argc; ++i) {
            if (std::string(argv[i]) == "--json") as_json = true;
            else if (target.empty()) target = argv[i];
        }
        if (target.empty()) { print_usage(); return 1; }
        auto res = folio::Document::load_file(target);
        if (!res) {
            if (as_json) {
                folio::JsonValue::Object eo;
                eo["error"] = res.error().code;
                eo["message"] = res.error().message;
                std::cout << folio::JsonValue(std::move(eo)).dump_canonical() << "\n";
            } else {
                std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            }
            return 1;
        }
        const auto& d = res.value();
        std::set<std::string> layers;
        for (const auto& pg : d.pages) {
            for (const auto& op : pg.ops) {
                if (op.kind == folio::FpgOpKind::Layer && !op.str_arg.empty()) layers.insert(op.str_arg);
            }
        }
        if (as_json) {
            folio::JsonValue::Object o;
            o["file"] = target;
            o["title"] = d.manifest.title;
            o["id"] = d.manifest.id;
            o["folio"] = d.manifest.folio;
            o["origin"] = d.manifest.origin;
            o["generator"] = d.manifest.generator;
            o["color_space"] = d.manifest.color_space;
            if (d.manifest.status) o["status"] = *d.manifest.status;
            if (d.manifest.revision) o["revision"] = *d.manifest.revision;
            if (d.manifest.supersedes) o["supersedes"] = *d.manifest.supersedes;
            o["integrity_sha256"] = d.integrity_sha256;
            o["assets_count"] = int(d.assets.size());
            o["nodes_count"] = int(d.index.nodes.size());
            o["form_fields_count"] = int(d.forms ? d.forms->fields.size() : 0);

            folio::JsonValue::Array pg_arr;
            for (const auto& p : d.manifest.pages) {
                folio::JsonValue::Object po;
                po["path"] = p.path;
                po["width_mm"] = p.width;
                po["height_mm"] = p.height;
                if (p.scale) po["scale"] = *p.scale;
                pg_arr.emplace_back(std::move(po));
            }
            o["pages"] = std::move(pg_arr);

            folio::JsonValue::Array lyr_arr;
            for (const auto& l : layers) lyr_arr.emplace_back(l);
            o["layers"] = std::move(lyr_arr);

            folio::JsonValue::Array data_arr;
            for (const auto& [dp, _] : d.data_files) data_arr.emplace_back(dp);
            o["data_files"] = std::move(data_arr);

            folio::JsonValue::Array ov_arr;
            for (const auto& [op, _] : d.overlays) ov_arr.emplace_back(op);
            o["overlays"] = std::move(ov_arr);

            folio::JsonValue::Array att_arr;
            for (const auto& [ap, _] : d.attachments) att_arr.emplace_back(ap);
            o["attachments"] = std::move(att_arr);

            folio::JsonValue::Array sig_arr;
            for (const auto& [name, sig_json] : d.signatures) {
                auto sr = folio::SignatureRecord::parse_json(sig_json);
                if (!sr) continue;
                folio::JsonValue::Object so;
                so["file"] = name;
                so["signer"] = sr.value().signer;
                so["alg"] = sr.value().alg;
                so["created"] = sr.value().created;
                so["cert_chain_count"] = int(sr.value().cert_chain_b64.size());
                so["has_timestamp"] = sr.value().timestamp_token_b64.has_value();
                so["has_revocation_data"] = sr.value().revocation_data_b64.has_value();
                if (!sr.value().scope_pages.empty()) {
                    folio::JsonValue::Array sp;
                    for (int p : sr.value().scope_pages) sp.emplace_back(p);
                    so["scope_pages"] = std::move(sp);
                } else {
                    so["scope"] = std::string("document");
                }
                sig_arr.emplace_back(std::move(so));
            }
            o["font_embedding"] = d.manifest.font_embedding ? *d.manifest.font_embedding : std::string("subset");
            o["signatures"] = std::move(sig_arr);
            std::cout << folio::JsonValue(std::move(o)).dump_canonical() << "\n";
            return 0;
        }
        std::cout << "Title:       " << d.manifest.title << "\n"
                  << "ID:          " << d.manifest.id << "\n"
                  << "Folio:       v" << d.manifest.folio << "\n"
                  << "Origin:      " << d.manifest.origin << "\n"
                  << "Generator:   " << d.manifest.generator << "\n"
                  << "Color Space: " << d.manifest.color_space << "\n"
                  << "Fonts:       " << d.manifest.fonts.size() << " ("
                  << (d.manifest.font_embedding ? *d.manifest.font_embedding : "subset") << ")\n"
                  << "Pages:       " << d.manifest.pages.size() << "\n"
                  << "Assets:      " << d.assets.size() << "\n"
                  << "Nodes:       " << d.index.nodes.size() << " indexed\n"
                  << "Signatures:  " << d.signatures.size() << "\n"
                  << "Overlays:    " << d.overlays.size() << "\n"
                  << "Attachments: " << d.attachments.size() << "\n"
                  << "Integrity:   sha256:" << d.integrity_sha256 << "\n";
        for (const auto& [name, sig_json] : d.signatures) {
            auto sr = folio::SignatureRecord::parse_json(sig_json);
            if (sr) {
                std::cout << "  - " << name << ": " << sr.value().signer
                          << " [" << sr.value().alg << ", " << sr.value().created << "]\n";
            }
        }
        return 0;
    }

    if (cmd == "render" && argc >= 4) {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        double dpi = (argc >= 5) ? std::stod(argv[4]) : 150.0;
        const auto& doc = res.value();
        for (size_t i = 0; i < doc.pages.size(); ++i) {
            auto img = folio::render_page(doc, i, dpi);
            if (!img) {
                std::cerr << "Error [" << img.error().code << "]: " << img.error().message << "\n";
                return 1;
            }
            char num[32];
            std::snprintf(num, sizeof(num), "-%04zu.png", i + 1);
            std::string out_path = std::string(argv[3]) + num;
            auto st = img.value().save_png(out_path);
            if (!st) {
                std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
                return 1;
            }
            std::cout << "Rendered " << out_path << " (" << img.value().width << "x" << img.value().height << ")\n";
        }
        return 0;
    }

    if (cmd == "pdf" && argc >= 4) {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        auto st = folio::export_pdf(res.value(), argv[3]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Exported vector PDF " << argv[3] << " (" << res.value().pages.size() << " page(s))\n";
        return 0;
    }

    if (cmd == "raster" && argc >= 4) {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        int dpi = (argc >= 5) ? std::stoi(argv[4]) : 300;
        auto st = folio::export_pwg_raster(res.value(), argv[3], dpi);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Exported PWG Raster " << argv[3] << " (" << res.value().pages.size()
                  << " page(s) at " << dpi << " DPI)\n";
        return 0;
    }

    if (cmd == "encrypt" && argc >= 5) {
        auto st = folio::encrypt_folio_file(argv[2], argv[3], argv[4]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Encrypted " << argv[2] << " -> " << argv[3] << " (Argon2id + XChaCha20-Poly1305)\n";
        return 0;
    }

    if (cmd == "decrypt" && argc >= 5) {
        auto st = folio::decrypt_folio_file(argv[2], argv[3], argv[4]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Decrypted " << argv[2] << " -> " << argv[3] << "\n";
        return 0;
    }

    if (cmd == "redact-text" && argc >= 5) {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        size_t hits = 0;
        auto st = res.value().redact_text(argv[3], true, &hits);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        auto sv = res.value().save_file(argv[4]);
        if (!sv) {
            std::cerr << "Error [" << sv.error().code << "]: " << sv.error().message << "\n";
            return 1;
        }
        std::cout << "Redacted " << hits << " occurrence(s) of \"" << argv[3] << "\" -> " << argv[4] << "\n";
        return 0;
    }

    if (cmd == "text" || cmd == "md") {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        std::cout << (cmd == "text" ? res.value().extract_text() : res.value().extract_markdown()) << "\n";
        return 0;
    }

    print_usage();
    return 1;
}
