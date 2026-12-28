#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/markdown.hpp"

#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

void print_usage() {
    std::cout
        << "folio — Reference CLI for the Folio v1.0 Archival Document Standard\n\n"
        << "Usage:\n"
        << "  folio demo <out.folio>                           Create a valid v1.0 demo .folio file\n"
        << "  folio build <in.md> <out.folio> [author]         Compile Markdown into a multi-page .folio\n"
        << "  folio validate <file.folio>                      Validate ZIP, integrity, signatures, parity & visibility\n"
        << "  folio inspect <file.folio>                       Display manifest metadata, pages, signatures & SHA-256\n"
        << "  folio text <file.folio>                          Extract clean UTF-8 plain text from semantic.json\n"
        << "  folio md <file.folio>                            Extract clean Markdown from semantic.json\n"
        << "  folio keygen <secret.key> <public.key>           Generate an audited Ed25519 signing keypair\n"
        << "  folio sign <in.folio> <secret.key> <signer> <out.folio>  Attach an Ed25519 signature\n";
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
        std::ifstream ifs(argv[2], std::ios::binary);
        if (!ifs) {
            std::cerr << "Error: failed to open " << argv[2] << "\n";
            return 1;
        }
        std::ostringstream ss;
        ss << ifs.rdbuf();
        folio::MarkdownOptions opts;
        opts.created = now_utc_iso();
        if (argc >= 5) opts.author = argv[4];
        auto doc = folio::compile_markdown(ss.str(), opts);
        auto st = doc.save_file(argv[3]);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Built " << argv[3] << " (" << doc.pages.size() << " page(s), "
                  << doc.index.nodes.size() << " indexed node(s))\n"
                  << "  integrity sha256: " << doc.integrity_sha256 << "\n";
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
        auto rep = folio::Document::validate_file(argv[2]);
        if (rep.valid()) {
            std::cout << "VALID: " << argv[2] << " conforms to Folio v1.0\n";
            return 0;
        }
        std::cerr << "INVALID: " << argv[2] << " (" << rep.issues.size() << " issue(s))\n";
        for (const auto& iss : rep.issues) {
            std::cerr << "  [" << (iss.severity == folio::ValidationIssue::Severity::Error ? "ERROR" : "WARN")
                      << " " << iss.code << "] " << iss.message << "\n";
        }
        return 2;
    }

    if (cmd == "inspect") {
        auto res = folio::Document::load_file(argv[2]);
        if (!res) {
            std::cerr << "Error [" << res.error().code << "]: " << res.error().message << "\n";
            return 1;
        }
        const auto& d = res.value();
        std::cout << "Title:       " << d.manifest.title << "\n"
                  << "ID:          " << d.manifest.id << "\n"
                  << "Folio:       v" << d.manifest.folio << "\n"
                  << "Origin:      " << d.manifest.origin << "\n"
                  << "Generator:   " << d.manifest.generator << "\n"
                  << "Color Space: " << d.manifest.color_space << "\n"
                  << "Pages:       " << d.manifest.pages.size() << "\n"
                  << "Assets:      " << d.assets.size() << "\n"
                  << "Nodes:       " << d.index.nodes.size() << " indexed\n"
                  << "Signatures:  " << d.signatures.size() << "\n"
                  << "Overlays:    " << d.overlays.size() << "\n"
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
