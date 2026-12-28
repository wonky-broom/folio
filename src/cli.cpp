#include "folio/folio.hpp"

#include <iostream>
#include <string>

namespace {

void print_usage() {
    std::cout
        << "folio — Reference CLI for the Folio v1.0 Archival Document Standard\n\n"
        << "Usage:\n"
        << "  folio demo <out.folio>       Create a valid v1.0 demonstration .folio file\n"
        << "  folio validate <file.folio>  Run strict ISO/IEC 21320-1, integrity, parity & visibility checks\n"
        << "  folio inspect <file.folio>   Display manifest metadata, provenance, pages & SHA-256\n"
        << "  folio text <file.folio>      Extract clean UTF-8 plain text from semantic.json\n"
        << "  folio md <file.folio>        Extract clean Markdown from semantic.json\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }

    std::string cmd = argv[1];
    std::string path = argv[2];

    if (cmd == "demo") {
        auto doc = folio::Document::create_demo();
        auto st = doc.save_file(path);
        if (!st) {
            std::cerr << "Error [" << st.error().code << "]: " << st.error().message << "\n";
            return 1;
        }
        std::cout << "Created " << path << "\n"
                  << "  integrity sha256: " << doc.integrity_sha256 << "\n";
        return 0;
    }

    if (cmd == "validate") {
        auto rep = folio::Document::validate_file(path);
        if (rep.valid()) {
            std::cout << "VALID: " << path << " conforms to Folio v1.0\n";
            return 0;
        }
        std::cerr << "INVALID: " << path << " (" << rep.issues.size() << " issue(s))\n";
        for (const auto& iss : rep.issues) {
            std::cerr << "  [" << (iss.severity == folio::ValidationIssue::Severity::Error ? "ERROR" : "WARN")
                      << " " << iss.code << "] " << iss.message << "\n";
        }
        return 2;
    }

    if (cmd == "inspect") {
        auto res = folio::Document::load_file(path);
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
        return 0;
    }

    if (cmd == "text" || cmd == "md") {
        auto res = folio::Document::load_file(path);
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
