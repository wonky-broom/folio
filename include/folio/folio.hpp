#pragma once

#include "folio/crypto.hpp"
#include "folio/forms.hpp"
#include "folio/fpg.hpp"
#include "folio/json.hpp"
#include "folio/sha256.hpp"
#include "folio/types.hpp"
#include "folio/zip.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

struct OverlayAnnotation {
    std::string id;
    std::string author;
    std::string created;
    std::string kind;  // highlight | note | ink
    int page = 1;
    std::array<double, 4> bbox{0, 0, 0, 0};
    std::string text;
};

class Document {
public:
    Manifest manifest;
    SemanticNode semantic;
    SpatialIndex index;
    std::optional<FormSchema> forms;
    std::vector<FpgPage> pages;                                    // 1:1 with manifest.pages
    std::map<std::string, std::vector<uint8_t>> assets;            // "assets/sha256/<hex>.<ext>" -> bytes
    std::map<std::string, std::vector<uint8_t>> data_files;        // "data/<name>" -> bytes
    std::map<std::string, std::vector<uint8_t>> attachments;       // "attachments/<id>.folio" -> child .folio bytes
    std::map<std::string, std::string> signatures;                 // "signatures/<name>" -> raw JSON
    std::map<std::string, std::string> overlays;                   // "overlays/<name>" -> raw JSON
    std::string integrity_sha256;                                  // SHA-256 of canonical integrity.json

    // Load & strictly parse a .folio archive
    static Result<Document> load_bytes(const uint8_t* data, size_t len, const ZipLimits& limits = {});
    static Result<Document> load_file(const std::string& path, const ZipLimits& limits = {});

    // Add a content-addressed asset under assets/sha256/<sha256>.<ext> and return its archive path
    std::string add_asset(const std::string& ext, std::vector<uint8_t> bytes);

    // Destructively redact a semantic node across pages/*.fpg, semantic.json, and index.json
    // (Spec Section 10.2). Clears existing signatures so the document must be re-signed.
    Status redact_node(const std::string& node_id);

    // Build canonical integrity.json and serialize to ISO/IEC 21320-1 .folio ZIP
    Result<std::vector<uint8_t>> save_bytes();
    Status save_file(const std::string& path);

    // Sign the canonical integrity.json using any pluggable Signer (e.g. Ed25519Signer).
    // Supports multi-party signing: calling sign() multiple times appends detached signatures
    // without invalidating earlier signatures.
    Status sign(const Signer& signer,
                const std::string& signer_name,
                const std::string& created_iso,
                const std::string& sig_id = "");

    // Verify all detached signatures in signatures/*.sig.json against raw integrity.json bytes.
    static ValidationReport verify_archive_signatures(const ZipArchive& zip,
                                                      const Verifier* custom_verifier = nullptr);

    // Run full Folio v1.0 conformance, integrity, signature, parity, and anti-hidden-text validation
    ValidationReport validate() const;

    // Extract clean UTF-8 plain text or Markdown directly from semantic.json
    std::string extract_text() const;
    std::string extract_markdown() const;

    // Raw archive inspection helpers
    static ValidationReport validate_file(const std::string& path, const ZipLimits& limits = {});
    static ValidationReport validate_bytes(const uint8_t* data, size_t len, const ZipLimits& limits = {});

    // Helper: create a valid, self-contained demo Folio document
    static Document create_demo();
};

}  // namespace folio
