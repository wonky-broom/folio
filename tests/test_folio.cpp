// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/markdown.hpp"
#include "folio/render.hpp"
#include "uECC.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

using namespace folio;

namespace {

int g_passed = 0;

void check(bool cond, const char* name) {
    if (!cond) {
        std::cerr << "FAIL: " << name << "\n";
        std::exit(1);
    }
    ++g_passed;
}

bool has_issue_code(const ValidationReport& rep, const std::string& code) {
    for (const auto& i : rep.issues) {
        if (i.code == code) return true;
    }
    return false;
}

void test_sha256_and_base64() {
    check(Sha256::hex("") ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 empty string");
    check(Sha256::hex("abc") ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256 abc");

    std::string msg = "Folio v1.0 Archival Standard!";
    std::string b64 = base64_encode(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
    bool ok = false;
    auto dec = base64_decode(b64, &ok);
    check(ok && std::string(dec.begin(), dec.end()) == msg, "base64 roundtrip");
}

void test_json_strict_and_jcs() {
    auto j = JsonValue::parse(R"({"b": 1, "a": [true, null, -0.0, "hi"]})");
    check(j.ok(), "json parse valid");
    check(j.value().dump_canonical() == R"({"a":[true,null,0,"hi"],"b":1})",
          "json JCS canonical ordering & -0 normalization");

    auto dup = JsonValue::parse(R"({"a":1,"a":2})");
    check(!dup.ok() && dup.error().code == "JSON_DUP_KEY", "json rejects duplicate keys");

    std::string deep(70, '[');
    deep += std::string(70, ']');
    auto too_deep = JsonValue::parse(deep);
    check(!too_deep.ok() && too_deep.error().code == "JSON_DEPTH", "json rejects depth > 64");
}

void test_deflate_and_zip() {
    std::string payload;
    for (int i = 0; i < 200; ++i) payload += "The Folio Standard 2026-2126! ";
    auto comp = deflate_raw(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    check(comp.ok() && comp.value().size() < payload.size() / 4, "deflate compresses repetitive data");

    auto decomp = inflate_raw(comp.value().data(), comp.value().size());
    check(decomp.ok(), "inflate succeeds");
    check(std::string(decomp.value().begin(), decomp.value().end()) == payload, "deflate/inflate exact roundtrip");

    check(!ZipArchive::is_valid_entry_path("../etc/passwd"), "zip rejects path traversal");
    check(!ZipArchive::is_valid_entry_path("/abs/path"), "zip rejects absolute path");
    check(!ZipArchive::is_valid_entry_path("a\\b"), "zip rejects backslashes");
    check(ZipArchive::is_valid_entry_path("pages/0001.fpg"), "zip accepts clean relative path");
}

void test_fpg_roundtrip() {
    const std::string src =
        "#folio-page 1.0\n"
        "#node n1\n"
        "save\n"
        "font f_body 4.2\n"
        "fill 0.1 0.1 0.1 1\n"
        "text 20 30 \"Hello, world!\"\n"
        "glyphs 20 40 42:2.5;43:2.1,0.5 \"Hi\"\n"
        "restore\n";
    auto p = FpgPage::parse(src);
    check(p.ok(), "fpg parse valid");
    auto p2 = FpgPage::parse(p.value().serialize());
    check(p2.ok() && p2.value().ops.size() == p.value().ops.size(), "fpg serialize/parse roundtrip");
}

void test_folio_roundtrip_and_tamper() {
    auto doc = Document::create_demo();
    auto bytes = doc.save_bytes();
    check(bytes.ok(), "demo save_bytes");
    check(bytes.value().size() < 65536, "font subsetting keeps demo .folio under 64 KB");

    auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
    check(rep.valid(), "demo passes full Folio v1.0 validation");

    auto loaded = Document::load_bytes(bytes.value().data(), bytes.value().size());
    check(loaded.ok(), "demo load_bytes");
    check(loaded.value().extract_text().find("Folio v1.0 Reference Document") != std::string::npos,
          "extract_text works");
    check(loaded.value().extract_markdown().find("# Folio v1.0 Reference Document") != std::string::npos,
          "extract_markdown works");

    // Bit-rot / tamper detection: flip 1 byte inside mimetype payload
    auto tampered = bytes.value();
    tampered[40] ^= 0x01;
    auto trep = Document::validate_bytes(tampered.data(), tampered.size());
    check(!trep.valid(), "bit-rot / tamper detected");
}

void test_security_parity_and_hidden_text() {
    // 1. Semantic-visual parity mismatch (e.g. $100 in semantic vs $10,000 visually)
    {
        auto doc = Document::create_demo();
        doc.semantic.children[1].text = "Total due: $100";
        auto rep = doc.validate();
        check(!rep.valid() && has_issue_code(rep, "PARITY_MISMATCH"), "catches semantic-visual parity spoofing");
    }

    // 2. Hidden prompt-injection: near-zero alpha
    {
        auto doc = Document::create_demo();
        doc.pages[0].ops.insert(doc.pages[0].ops.begin() + 6,
                                FpgOp{FpgOpKind::Alpha, 0, "", "", {0.01}, {}});
        auto rep = doc.validate();
        check(!rep.valid() && has_issue_code(rep, "HIDDEN_TEXT_ALPHA"), "catches invisible alpha prompt injection");
    }

    // 3. Hidden prompt-injection: microscopic font (< 0.7 mm)
    {
        auto doc = Document::create_demo();
        doc.pages[0].ops[5].nums[0] = 0.2;
        auto rep = doc.validate();
        check(!rep.valid() && has_issue_code(rep, "HIDDEN_TEXT_SIZE"), "catches microscopic font prompt injection");
    }

    // 4. Hidden prompt-injection: off-page coordinates
    {
        auto doc = Document::create_demo();
        doc.pages[0].ops[7].nums[0] = -50.0;
        auto rep = doc.validate();
        check(!rep.valid() && has_issue_code(rep, "HIDDEN_TEXT_BOUNDS"), "catches off-page hidden text");
    }

    // 5. CMYK without embedded ICC profile
    {
        auto doc = Document::create_demo();
        doc.manifest.color_space = "cmyk";
        auto rep = doc.validate();
        check(!rep.valid() && has_issue_code(rep, "MANIFEST_ICC"), "requires embedded ICC profile for CMYK");
    }

    // 6. Scanned-OCR document passes without invisible text hacks
    {
        auto doc = Document::create_demo();
        doc.manifest.origin = "scanned-ocr";
        doc.pages[0].ops = {
            FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}},
            FpgOp{FpgOpKind::Rect, 0, "", "", {0, 0, 210, 297}, {}},
            FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}}
        };
        auto rep = doc.validate();
        check(rep.valid(), "scanned-ocr document valid without invisible text opcodes");
    }
}

void test_ed25519_signing_and_multi_sign() {
    auto kp_a = Ed25519KeyPair::generate();
    auto kp_b = Ed25519KeyPair::generate();
    check(kp_a.ok() && kp_b.ok(), "ed25519 keygen via Monocypher");

    auto doc = Document::create_demo();
    Ed25519Signer signer_a(kp_a.value());
    Ed25519Signer signer_b(kp_b.value());

    check(doc.sign(signer_a, "Alice <alice@example.com>", "2026-12-28T12:00:00Z", "01-alice").ok(),
          "party A signs document");
    check(doc.sign(signer_b, "Bob <bob@example.com>", "2026-12-28T12:05:00Z", "02-bob").ok(),
          "party B counter-signs document");

    auto bytes = doc.save_bytes();
    check(bytes.ok(), "save multi-signed .folio");
    auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
    check(rep.valid(), "multi-signed .folio passes full cryptographic verification");

    // Mutate document after signing (keep old signatures) -> MUST fail SIGNATURE_TAMPER
    doc.semantic.children[0].text = "Altered Title";
    doc.pages[0].ops[7].text_arg = "Altered Title";
    auto tampered_bytes = doc.save_bytes();
    check(tampered_bytes.ok(), "save altered document with stale signatures");
    auto trep = Document::validate_bytes(tampered_bytes.value().data(), tampered_bytes.value().size());
    check(!trep.valid() && has_issue_code(trep, "SIGNATURE_TAMPER"),
          "editing signed document immediately invalidates signatures");

    // Catch-all signing rule: adding an overlay AFTER signing MUST invalidate the signature!
    auto doc2 = Document::create_demo();
    check(doc2.sign(signer_a, "Alice", "2026-12-28T12:00:00Z", "01-alice").ok(), "sign doc2");
    doc2.overlays["overlays/01-note.json"] = R"({"author":"Bob","text":"Post-sign markup"})";
    auto ov_bytes = doc2.save_bytes();
    check(ov_bytes.ok(), "save signed doc with post-signing overlay");
    auto ov_rep = Document::validate_bytes(ov_bytes.value().data(), ov_bytes.value().size());
    check(!ov_rep.valid() && has_issue_code(ov_rep, "SIGNATURE_TAMPER"),
          "catch-all signing: adding post-signing overlay invalidates signature");
}

void test_markdown_compiler() {
    std::string md =
        "# Service Proposal\n\n"
        "This document is compiled directly from Markdown into a Folio v1.0 archive.\n\n"
        "## Deliverables\n\n"
        "- Strict ISO/IEC 21320-1 container\n"
        "- Audited Ed25519 signatures via Monocypher\n"
        "- Mandatory semantic-visual parity\n\n"
        "> Digital paper that computers can actually read.\n\n"
        "| Item | Price |\n"
        "| --- | --- |\n"
        "| Audit | $1,200 |\n"
        "| Implementation | $3,500 |\n";

    auto doc = compile_markdown(md);
    auto bytes = doc.save_bytes();
    check(bytes.ok(), "markdown -> folio save_bytes");
    auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
    check(rep.valid(), "markdown-compiled .folio passes full v1.0 validation + parity");

    auto extracted = doc.extract_markdown();
    check(extracted.find("# Service Proposal") != std::string::npos, "markdown H1 roundtrip");
    check(extracted.find("| Audit | $1,200 |") != std::string::npos, "markdown table roundtrip");
}

void test_rasterizer_and_pwg() {
    auto doc = Document::create_demo();
    auto img = render_page(doc, 0, 96.0);
    check(img.ok(), "render_page succeeds at 96 DPI");
    check(img.value().width == 794 && img.value().height == 1123, "A4 at 96 DPI is 794x1123");

    // Verify opaque white paper canvas at corner (0,0)
    check(img.value().rgba[0] == 255 && img.value().rgba[1] == 255 &&
              img.value().rgba[2] == 255 && img.value().rgba[3] == 255,
          "page background is opaque white paper");

    // Verify actual non-white ink pixels were rendered from embedded TTF font
    size_t dark_pixels = 0;
    for (size_t i = 0; i < img.value().rgba.size(); i += 4) {
        if (img.value().rgba[i] < 200) ++dark_pixels;
    }
    check(dark_pixels > 500, "embedded TTF glyphs rendered real dark ink pixels");

    auto pwg = export_pwg_raster(doc, "/tmp/folio_test.pwg", 72);
    check(pwg.ok(), "export_pwg_raster succeeds");
    std::remove("/tmp/folio_test.pwg");
}

void test_encryption_envelope() {
    auto doc = Document::create_demo();
    auto plain = doc.save_bytes();
    check(plain.ok(), "save demo before encrypt");

    // Fast Argon2id params (1 MiB, 1 pass) for unit test speed
    auto enc = encrypt_folio_bytes(plain.value().data(), plain.value().size(), "correct-horse-battery", 1024, 1);
    check(enc.ok(), "encrypt_folio_bytes succeeds");

    auto dec = decrypt_folio_bytes(enc.value().data(), enc.value().size(), "correct-horse-battery");
    check(dec.ok() && dec.value() == plain.value(), "decrypt_folio_bytes exact roundtrip");

    auto wrong = decrypt_folio_bytes(enc.value().data(), enc.value().size(), "wrong-passphrase");
    check(!wrong.ok() && wrong.error().code == "ENC_AUTH", "wrong passphrase rejected");

    auto tampered = enc.value();
    tampered.back() ^= 0xFF;
    auto treq = decrypt_folio_bytes(tampered.data(), tampered.size(), "correct-horse-battery");
    check(!treq.ok() && treq.error().code == "ENC_AUTH", "tampered ciphertext rejected by Poly1305 MAC");
}

void test_forms_and_formulas() {
    FormSchema fs;
    fs.fields = {
        FormField{"qty", "number", 1, {20, 50, 30, 8}, true, 1.0, 1000.0, std::nullopt, {}, std::nullopt},
        FormField{"unit_price", "number", 1, {60, 50, 30, 8}, true, 0.0, std::nullopt, std::nullopt, {}, std::nullopt},
        FormField{"tax_rate", "number", 1, {100, 50, 20, 8}, false, 0.0, 1.0, std::nullopt, {}, std::nullopt},
        FormField{"total", "number", 1, {130, 50, 40, 8}, false, std::nullopt, std::nullopt, std::nullopt, {},
                  "ROUND(qty * unit_price * (1 + tax_rate), 2)"},
        FormField{"discount", "number", 1, {130, 62, 40, 8}, false, std::nullopt, std::nullopt, std::nullopt, {},
                  "IF(total >= 100, ROUND(total * 0.1, 2), 0)"}
    };

    std::map<std::string, double> computed;
    auto rep = validate_form_values(fs, {{"qty", "3"}, {"unit_price", "49.99"}, {"tax_rate", "0.10"}}, &computed);
    check(rep.valid(), "valid form values pass validation");
    check(std::fabs(computed["total"] - 164.97) < 1e-6, "formula ROUND(qty * unit_price * (1+tax), 2) == 164.97");
    check(std::fabs(computed["discount"] - 16.50) < 1e-6, "formula IF(total >= 100, ...) == 16.50");

    // Round-trip forms.json inside a real .folio archive
    auto doc = Document::create_demo();
    doc.forms = fs;
    auto bytes = doc.save_bytes();
    check(bytes.ok(), "save .folio with forms.json");
    auto loaded = Document::load_bytes(bytes.value().data(), bytes.value().size());
    check(loaded.ok() && loaded.value().forms.has_value() && loaded.value().forms->fields.size() == 5,
          "forms.json roundtrips inside .folio archive");
}

void test_nfc_and_binary_asset_guards() {
    // NFC parity: semantic has precomposed 'é' (\xC3\xA9), visual has decomposed 'e' + U+0301 (\x65\xCC\x81)
    auto doc = Document::create_demo();
    doc.semantic.children[1].text = "Caf\xC3\xA9";
    doc.pages[0].ops[11].text_arg = "Cafe\xCC\x81";
    check(doc.validate().valid(), "Unicode NFC normalization passes cross-OS parity check");

    // Reject OpenType font containing forbidden 'SVG ' table
    std::vector<uint8_t> svg_font(32, 0);
    svg_font[0] = 'O'; svg_font[1] = 'T'; svg_font[2] = 'T'; svg_font[3] = 'O';
    svg_font[5] = 1;  // numTables = 1
    svg_font[12] = 'S'; svg_font[13] = 'V'; svg_font[14] = 'G'; svg_font[15] = ' ';
    auto doc2 = Document::create_demo();
    doc2.add_asset("otf", svg_font);
    auto r2 = doc2.validate();
    check(!r2.valid() && has_issue_code(r2, "ASSET_FONT_SVG"), "rejects OpenType font with embedded SVG table");

    // Math node: valid with latex + visual glyphs (exempt from literal string parity, enforces visibility)
    auto doc3 = Document::create_demo();
    SemanticNode eq;
    eq.id = "eq1";
    eq.type = "math";
    eq.latex = "\\int_0^{\\infty} e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}";
    eq.display = true;
    eq.alt = "Gaussian integral";
    doc3.semantic.children.push_back(eq);
    doc3.index.nodes["eq1"] = {NodeSpan{1, 20.0, 60.0, 80.0, 12.0}};
    doc3.pages[0].ops.push_back(FpgOp{FpgOpKind::Node, 0, "eq1", "", {}, {}});
    doc3.pages[0].ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {4.0}, {}});
    doc3.pages[0].ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.1, 0.1, 0.1, 1.0}, {}});
    doc3.pages[0].ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "∫ e^-x^2 dx = √π / 2", {20.0, 68.0}, {}});
    auto mbytes = doc3.save_bytes();
    check(mbytes.ok() && Document::validate_bytes(mbytes.value().data(), mbytes.value().size()).valid(),
          "math node validates with canonical latex + visual glyphs");
    check(doc3.extract_markdown().find("\\int_0^{\\infty}") != std::string::npos,
          "extract_markdown preserves exact LaTeX for math nodes");

    // Optional SignatureRecord cert_chain & RFC 3161 timestamp_token roundtrip
    SignatureRecord sr;
    sr.alg = "ed25519";
    sr.created = "2026-12-29T00:00:00Z";
    sr.integrity_sha256 = "abcd";
    sr.public_key_b64 = "AAAA";
    sr.signature_b64 = "BBBB";
    sr.signer = "Legal Signer";
    sr.cert_chain_b64 = {"MIIB...", "MIIC..."};
    sr.timestamp_token_b64 = "MIID...";
    sr.revocation_data_b64 = "MIIE...";
    sr.scope_pages = {1, 2};
    auto sr2 = SignatureRecord::parse_json(sr.to_canonical_json());
    check(sr2.ok() && sr2.value().cert_chain_b64.size() == 2 &&
              sr2.value().timestamp_token_b64 == "MIID..." &&
              sr2.value().revocation_data_b64 == "MIIE..." &&
              sr2.value().scope_pages == std::vector<int>({1, 2}),
          "SignatureRecord preserves optional cert_chain, RFC 3161 timestamp, LTV revocation_data & page scope");

    // Commercial print lossless .cmyk raster asset validation & rendering
    auto doc4 = Document::create_demo();
    doc4.manifest.color_space = "cmyk";
    doc4.manifest.icc_profile = doc4.add_asset("icc", {'I', 'C', 'C', '4', 0, 0, 0, 0});
    std::vector<uint8_t> cmyk(16 + 2 * 2 * 4, 0);
    cmyk[0] = 'C'; cmyk[1] = 'M'; cmyk[2] = 'Y'; cmyk[3] = 'K';
    cmyk[4] = 2; cmyk[8] = 2; cmyk[12] = 8;  // 2x2 8-bit CMYK
    cmyk[16] = 255;  // pure cyan pixel
    std::string cmyk_path = doc4.add_asset("cmyk", cmyk);
    doc4.pages[0].ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    doc4.pages[0].ops.push_back(FpgOp{FpgOpKind::Image, 0, cmyk_path, "", {10, 10, 10, 10}, {}});
    auto cbytes = doc4.save_bytes();
    check(cbytes.ok() && Document::validate_bytes(cbytes.value().data(), cbytes.value().size()).valid(),
          "lossless .cmyk raster asset validates in CMYK document");
    auto cimg = render_page(doc4, 0, 72.0);
    check(cimg.ok(), "lossless .cmyk raster asset renders cleanly");

    // Forward-compatibility: 1.x minor revision accepted, 2.0 major revision rejected
    auto doc_v12 = Document::create_demo();
    doc_v12.manifest.folio = "1.2";
    check(doc_v12.validate().valid(), "forward-compat: accepts additive 1.2 minor revision");
    doc_v12.manifest.folio = "2.0";
    check(!doc_v12.validate().valid() && has_issue_code(doc_v12.validate(), "MANIFEST_VERSION"),
          "forward-compat: rejects breaking 2.0 major revision");

    // Layers (#layer), CAD page scale, lifecycle status/revision, and Binder attachments
    auto child_doc = Document::create_demo();
    auto child_kp = Ed25519KeyPair::generate();
    check(child_kp.ok(), "generate child binder keypair");
    Ed25519Signer child_signer(child_kp.value());
    check(child_doc.sign(child_signer, "Child Signer", "2026-12-29T00:00:00Z", "01-child").ok(),
          "sign child binder document");
    auto child_bytes = child_doc.save_bytes();
    check(child_bytes.ok(), "save signed child binder document");

    auto doc_cad = Document::create_demo();
    doc_cad.manifest.status = "approved";
    doc_cad.manifest.revision = "Rev C";
    doc_cad.manifest.attachments = {"attachments/sub.folio"};
    doc_cad.attachments["attachments/sub.folio"] = child_bytes.value();
    doc_cad.manifest.pages[0].scale = 50.0;
    doc_cad.pages[0].ops.insert(doc_cad.pages[0].ops.begin(),
                                FpgOp{FpgOpKind::Layer, 0, "structural", "", {}, {}});
    // Add an electrical layer rectangle to test layer visibility filtering
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::Layer, 0, "electrical", "", {}, {}});
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1.0, 0.0, 0.0, 1.0}, {}});
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {5.0, 5.0, 20.0, 20.0}, {}});
    doc_cad.pages[0].ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});

    auto cad_bytes = doc_cad.save_bytes();
    check(cad_bytes.ok(), "CAD/lifecycle binder document saves cleanly");
    check(Document::validate_bytes(cad_bytes.value().data(), cad_bytes.value().size()).valid(),
          "Binder document + signed child .folio passes full recursive validation");
    auto cad_loaded = Document::load_bytes(cad_bytes.value().data(), cad_bytes.value().size());
    check(cad_loaded.ok() && cad_loaded.value().manifest.status == "approved" &&
              cad_loaded.value().manifest.revision == "Rev C" &&
              cad_loaded.value().manifest.pages[0].scale == 50.0 &&
              cad_loaded.value().manifest.attachments.size() == 1 &&
              cad_loaded.value().attachments.count("attachments/sub.folio") == 1 &&
              cad_loaded.value().pages[0].ops[0].kind == FpgOpKind::Layer &&
              cad_loaded.value().pages[0].ops[0].str_arg == "structural",
          "round-trips #layer, page scale, lifecycle status/revision, and binder attachments");

    // Missing binder attachment is rejected
    auto bad_binder = doc_cad;
    bad_binder.attachments.clear();
    check(has_issue_code(bad_binder.validate(), "ATTACHMENT_MISSING"),
          "validator rejects missing declared binder attachment");

    // Layer visibility filtering in render_page()
    auto img_all = render_page(doc_cad, 0, 72.0);
    auto img_no_elec = render_page(doc_cad, 0, 72.0, {"electrical"});
    check(img_all.ok() && img_no_elec.ok() && img_all.value().rgba != img_no_elec.value().rgba,
          "render_page() respects hidden_layers filter for #layer directives");

    // Destructive redaction helpers: surgical redact_text & redact_rect preserve surrounding text & parity
    auto doc_red = Document::create_demo();
    doc_red.data_files["data/source.md"] = {'s', 'e', 'c', 'r', 'e', 't'};
    size_t red_hits = 0;
    check(doc_red.redact_text("verified", true, &red_hits).ok() && red_hits == 1,
          "redact_text() finds and surgically redacts target phrase");
    check(doc_red.extract_text().find("verified") == std::string::npos &&
              doc_red.extract_text().find("semantic node") != std::string::npos &&
              doc_red.data_files.count("data/source.md") == 0,
          "redact_text() removes only target phrase, preserves rest of sentence, and purges data/source.md");
    auto red_bytes = doc_red.save_bytes();
    check(red_bytes.ok() && Document::validate_bytes(red_bytes.value().data(), red_bytes.value().size()).valid(),
          "surgically redacted document passes full v1.0 parity & conformance validation");

    auto doc_rect = Document::create_demo();
    size_t chars_cut = 0;
    // Heading "Folio v1.0 Reference Document" sits at x=20, y=30, size=7mm; redact only first ~18mm ("Folio")
    check(doc_rect.redact_rect(1, 19.0, 22.0, 38.0, 32.0, &chars_cut).ok() && chars_cut > 0,
          "redact_rect() surgically cuts characters intersecting box");
    check(doc_rect.extract_text().find("Reference Document") != std::string::npos &&
              doc_rect.extract_text().find("Folio") == std::string::npos,
          "redact_rect() preserves untouched words in the same heading");
    auto rr_bytes = doc_rect.save_bytes();
    check(rr_bytes.ok() && Document::validate_bytes(rr_bytes.value().data(), rr_bytes.value().size()).valid(),
          "redact_rect() output passes full v1.0 parity & conformance validation");
}

void test_font_embed_modes() {
    auto doc_sub = Document::create_demo();
    doc_sub.font_embed_mode = FontEmbedMode::Subset;
    auto b_sub = doc_sub.save_bytes();
    check(b_sub.ok(), "FontEmbedMode::Subset saves cleanly");

    auto doc_ed = Document::create_demo();
    doc_ed.font_embed_mode = FontEmbedMode::Editable;
    auto b_ed = doc_ed.save_bytes();
    check(b_ed.ok(), "FontEmbedMode::Editable saves cleanly");

    auto doc_full = Document::create_demo();
    size_t orig_body_sz = doc_full.assets.at(doc_full.manifest.fonts.at("f_body").asset).size();
    doc_full.font_embed_mode = FontEmbedMode::Full;
    auto b_full = doc_full.save_bytes();
    check(b_full.ok(), "FontEmbedMode::Full saves cleanly");

    check(b_sub.value().size() < b_ed.value().size() && b_ed.value().size() < b_full.value().size(),
          "FontEmbedMode archive sizes strictly increase: Subset < Editable < Full");

    auto loaded_ed = Document::load_bytes(b_ed.value().data(), b_ed.value().size());
    check(loaded_ed.ok() && loaded_ed.value().font_embed_mode == FontEmbedMode::Editable &&
              loaded_ed.value().manifest.font_embedding == std::optional<std::string>("editable"),
          "FontEmbedMode::Editable round-trips manifest.font_embedding");

    auto loaded_full = Document::load_bytes(b_full.value().data(), b_full.value().size());
    check(loaded_full.ok() && loaded_full.value().font_embed_mode == FontEmbedMode::Full &&
              loaded_full.value().assets.at(loaded_full.value().manifest.fonts.at("f_body").asset).size() == orig_body_sz,
          "FontEmbedMode::Full preserves complete untouched TrueType font bytes");

    check(Document::validate_bytes(b_ed.value().data(), b_ed.value().size()).valid() &&
              Document::validate_bytes(b_full.value().data(), b_full.value().size()).valid(),
          "Editable and Full font-embedded archives pass v1.0 conformance validation");
}

void test_markdown_wrap_and_code_bounds() {
    std::string md =
        "# Wrap & Bounds Regression\n\n"
        "- A bullet item with several words leading up to an inline code token near the right margin "
        "such as (`manifest.supersedes`) followed by more text and (`0.0..1.0`).\n\n"
        "```\n"
        "├── integrity.json               # Catch-all SHA-256 manifest of all files except itself & signatures/\n"
        "└── super_long_unspaced_identifier_without_any_whitespace_0123456789_abcdefghijklmnopqrstuvwxyz_end\n"
        "```\n\n"
        "| Offset | Size | Field | Description |\n"
        "|---|---|---|---|\n"
        "| 9 | 4 | argon2_kib | Little-endian uint32 Argon2id memory cost in KiB (readers MUST enforce safe bounds 8..1048576, writers SHOULD use >= 65536) |\n";
    auto doc = compile_markdown(md);
    auto bytes = doc.save_bytes();
    check(bytes.ok(), "Markdown wrap & code bounds doc saves cleanly");
    auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
    check(rep.valid(), "Markdown wrap & code bounds doc passes full v1.0 validation with 0 errors");
}

void test_bound_visual_signatures() {
    auto doc = Document::create_demo();
    FormSchema fs;
    FormField fa;
    fa.id = "sig_party_a";
    fa.type = "signature_box";
    fa.page = 1;
    fa.bbox = {20.0, 180.0, 60.0, 20.0};
    fa.required = true;
    FormField fb = fa;
    fb.id = "sig_party_b";
    fb.bbox = {110.0, 180.0, 60.0, 20.0};
    FormField fw = fa;
    fw.id = "sig_witness";
    fw.bbox = {20.0, 210.0, 60.0, 20.0};
    fs.fields.push_back(fa);
    fs.fields.push_back(fb);
    fs.fields.push_back(fw);
    doc.forms = fs;

    auto kp_a = Ed25519KeyPair::generate();
    auto kp_b = Ed25519KeyPair::generate();
    auto kp_w = Ed25519KeyPair::generate();
    check(kp_a.ok() && kp_b.ok() && kp_w.ok(), "Generated Ed25519 keypairs for bound visual & witness signing");

    Ed25519Signer signer_a(kp_a.value());
    Ed25519Signer signer_b(kp_b.value());
    Ed25519Signer signer_w(kp_w.value());
    std::vector<std::vector<std::array<double, 2>>> ink_a = {
        {{0.10, 0.70}, {0.35, 0.25}, {0.60, 0.75}, {0.88, 0.40}}
    };
    std::vector<std::vector<std::array<double, 2>>> ink_b = {
        {{0.12, 0.65}, {0.50, 0.30}, {0.85, 0.65}}
    };
    std::vector<std::vector<std::array<double, 2>>> ink_w = {
        {{0.15, 0.50}, {0.50, 0.80}, {0.85, 0.25}}
    };

    check(doc.sign_field(signer_a, "Party A <a@example.com>", "2026-12-29T12:00:00Z", "sig_party_a", ink_a, "party-a").ok(),
          "Party A signs & binds visual ink to sig_party_a");
    check(doc.sign_field(signer_b, "Party B <b@example.com>", "2026-12-29T12:05:00Z", "sig_party_b", ink_b, "party-b").ok(),
          "Party B sequentially signs & binds visual ink to sig_party_b without breaking Party A");
    check(doc.sign_field(signer_w, "Witness <w@example.com>", "2026-12-29T12:10:00Z", "sig_witness", ink_w, "witness",
                         {"signatures/party-a.sig.json", "signatures/party-b.sig.json"}).ok(),
          "Witness signs sig_witness attesting to both party-a and party-b signatures");

    auto saved = doc.save_bytes();
    check(saved.ok() && Document::validate_bytes(saved.value().data(), saved.value().size()).valid(),
          "Multi-party bound visual + witness_of attestation archive passes full v1.0 validation");

    // Stripping a witnessed signature must trigger SIG_WITNESS_MISSING
    auto stripped = doc;
    stripped.signatures.erase("signatures/party-a.sig.json");
    auto s_bytes = stripped.save_bytes();
    auto s_rep = Document::validate_bytes(s_bytes.value().data(), s_bytes.value().size());
    bool caught_wm = false;
    for (const auto& iss : s_rep.issues) {
        if (iss.code == "SIG_WITNESS_MISSING") caught_wm = true;
    }
    check(!s_rep.valid() && caught_wm, "Removing an attested signature triggers SIG_WITNESS_MISSING");

    // Smuggling a rogue non-.sig.json file inside signatures/ must trigger SIG_UNKNOWN_FILE
    auto rogue_zip = ZipArchive::read_bytes(saved.value().data(), saved.value().size());
    check(rogue_zip.ok(), "Parsed signed archive for rogue signatures/ smuggling test");
    if (rogue_zip.ok()) {
        std::string payload = "smuggled";
        rogue_zip.value().set_entry("signatures/rogue.txt",
                                    std::vector<uint8_t>(payload.begin(), payload.end()), false);
        auto rz_bytes = rogue_zip.value().write_bytes();
        auto rz_rep = Document::validate_bytes(rz_bytes.value().data(), rz_bytes.value().size());
        bool caught_rogue = false;
        for (const auto& iss : rz_rep.issues) {
            if (iss.code == "SIG_UNKNOWN_FILE") caught_rogue = true;
        }
        check(!rz_rep.valid() && caught_rogue, "Smuggled signatures/rogue.txt triggers SIG_UNKNOWN_FILE");
    }

    // Strict archive path allowlist: reject unknown root .bin and binary data/payload.bin
    {
        auto d2 = Document::create_demo();
        d2.data_files["data/payload.bin"] = {0x7f, 'E', 'L', 'F', 0x00, 0x01};
        auto b2 = d2.save_bytes();
        auto rep2 = Document::validate_bytes(b2.value().data(), b2.value().size());
        bool caught_data = false;
        for (const auto& iss : rep2.issues) {
            if (iss.code == "DATA_DISALLOWED_EXT") caught_data = true;
        }
        check(!rep2.valid() && caught_data, "Disallowed data/payload.bin triggers DATA_DISALLOWED_EXT");

        auto d3 = Document::create_demo();
        auto b3 = d3.save_bytes();
        auto z3 = ZipArchive::read_bytes(b3.value().data(), b3.value().size());
        if (z3.ok()) {
            z3.value().set_entry("evil.bin", {0x4d, 0x5a, 0x90, 0x00}, false);
            auto zb = z3.value().write_bytes();
            auto rep3 = Document::validate_bytes(zb.value().data(), zb.value().size());
            bool caught_unk = false;
            for (const auto& iss : rep3.issues) {
                if (iss.code == "ARCHIVE_UNKNOWN_ENTRY") caught_unk = true;
            }
            check(!rep3.valid() && caught_unk, "Unknown root entry evil.bin triggers ARCHIVE_UNKNOWN_ENTRY");
        }
    }

    // Duplicate field_id claim must be rejected
    check(!doc.sign_field(signer_b, "Party B", "2026-12-29T12:06:00Z", "sig_party_a", ink_b, "dup").ok(),
          "Duplicate claim on already-signed signature_box is rejected");

    // Out-of-bounds ink (> 1.0) must be rejected
    std::vector<std::vector<std::array<double, 2>>> bad_ink = {{{0.1, 0.5}, {1.25, 0.5}}};
    check(!doc.sign_field(signer_a, "Party A", "2026-12-29T12:06:00Z", "sig_party_a", bad_ink, "oob").ok(),
          "Out-of-bounds ink coordinate (> 1.0) is rejected");

    // Tampering with ink inside signatures/party-a.sig.json must fail SIG_APPEARANCE_INVALID
    auto tampered = doc;
    std::string& raw_sig = tampered.signatures["signatures/party-a.sig.json"];
    size_t pos = raw_sig.find("0.88");
    check(pos != std::string::npos, "Located ink coordinate in serialized signature JSON");
    if (pos != std::string::npos) raw_sig.replace(pos, 4, "0.99");
    auto t_bytes = tampered.save_bytes();
    auto t_rep = Document::validate_bytes(t_bytes.value().data(), t_bytes.value().size());
    bool caught_app = false;
    for (const auto& iss : t_rep.issues) {
        if (iss.code == "SIG_APPEARANCE_INVALID") caught_app = true;
    }
    check(!t_rep.valid() && caught_app, "Tampering with signature ink triggers SIG_APPEARANCE_INVALID");

    // Rendered page must draw dark blue ink pixels inside sig_party_a bbox
    auto img = render_page(doc, 0, 96.0);
    check(img.ok(), "render_page() succeeds on document with bound visual signatures");
    int dark_px = 0;
    double ppm = 96.0 / 25.4;
    int x0 = int(20.0 * ppm), y0 = int(180.0 * ppm), x1 = int(80.0 * ppm), y1 = int(200.0 * ppm);
    for (int y = y0; y < y1 && y < img.value().height; ++y) {
        for (int x = x0; x < x1 && x < img.value().width; ++x) {
            size_t o = (size_t(y) * size_t(img.value().width) + size_t(x)) * 4;
            if (img.value().rgba[o] < 100 && img.value().rgba[o + 2] > 60) ++dark_px;
        }
    }
    check(dark_px > 20, "render_page() draws verified visual signature ink strictly inside signature_box");
}

void test_rc2_i18n_and_schema_rules() {
    // 1. glyphs with optional @ox,oy pre-draw offsets round-trip
    std::string fpg_src =
        "#folio-page 1.0\n"
        "#node n1\n"
        "font f_body 4\n"
        "glyphs 20 40 42:2.5@-0.2,0.4;43:2.1,0.5@0,0.1 \"Hi\"\n";
    auto parsed = FpgPage::parse(fpg_src);
    check(parsed.ok(), "FpgPage::parse accepts glyphs with @ox,oy offsets");
    if (parsed.ok()) {
        const auto& g = parsed.value().ops.back().glyphs;
        check(g.size() == 2 && g[0].has_offset && std::fabs(g[0].ox - (-0.2)) < 1e-6 &&
                  std::fabs(g[0].oy - 0.4) < 1e-6,
              "GlyphAdvance parses @ox,oy offsets accurately");
        auto rt = FpgPage::parse(parsed.value().serialize());
        check(rt.ok() && rt.value().serialize() == parsed.value().serialize(),
              "glyphs @ox,oy round-trips canonically");
    }

    // 2. Option A CJK multi-line parity (no spurious space inserted across y changes)
    {
        auto doc = Document::create_demo();
        doc.semantic.dir = "ltr";
        doc.semantic.children.clear();
        SemanticNode cjk;
        cjk.id = "n_cjk";
        cjk.type = "p";
        cjk.text = "世界你好";
        cjk.lang = "ja-JP";
        doc.semantic.children.push_back(cjk);
        doc.index.nodes.clear();
        doc.index.nodes["n_cjk"] = {NodeSpan{1, 20.0, 20.0, 40.0, 15.0}};
        doc.pages[0].ops.clear();
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Node, 0, "n_cjk", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {4.0}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0, 0, 0, 1}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "世界", {20.0, 24.0}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "你好", {20.0, 30.0}, {}});
        auto bytes = doc.save_bytes();
        check(bytes.ok(), "CJK multi-line document saves cleanly");
        auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
        check(rep.valid(), "Option A parity passes CJK multi-line text without spurious space");
    }

    // 3. semantic.json dir attribute & mixed text+children rejection
    {
        auto doc = Document::create_demo();
        doc.semantic.dir = "rtl";
        auto bytes = doc.save_bytes();
        auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
        check(rep.valid(), "semantic.json accepts dir='rtl'");

        doc.semantic.dir = "sideways";
        auto bad_dir = doc.save_bytes();
        auto rep_dir = Document::validate_bytes(bad_dir.value().data(), bad_dir.value().size());
        bool has_dir_err = false;
        for (const auto& iss : rep_dir.issues) {
            if (iss.code == "SEMANTIC_DIR") has_dir_err = true;
        }
        check(!rep_dir.valid() && has_dir_err, "Invalid semantic dir triggers SEMANTIC_DIR");

        doc.semantic.dir = "ltr";
        doc.semantic.text = "mixed text on doc root with children";
        auto mixed = doc.save_bytes();
        auto rep_mix = Document::validate_bytes(mixed.value().data(), mixed.value().size());
        bool has_mix_err = false;
        for (const auto& iss : rep_mix.issues) {
            if (iss.code == "SEMANTIC_MIXED") has_mix_err = true;
        }
        check(!rep_mix.valid() && has_mix_err, "Mixed text + children triggers SEMANTIC_MIXED");
    }
}

void test_full_spec_alignment_tiers() {
    // Tier 1.1: Strict LF-only .fpg rejects CRLF
    {
        auto crlf = FpgPage::parse("#folio-page 1.0\r\n#artifact bg\r\n");
        check(!crlf.ok() && crlf.error().code == "FPG_CRLF", "FpgPage::parse rejects CRLF (FPG_CRLF)");
    }

    // Tier 1.2: cmyk_fill forbidden in srgb documents
    {
        auto doc = Document::create_demo();
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::CmykFill, 0, "", "", {0.1, 0.2, 0.3, 0.0, 1.0}, {}});
        auto bytes = doc.save_bytes();
        auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
        bool has_cmyk_err = false;
        for (const auto& iss : rep.issues) if (iss.code == "FPG_CMYK_CS") has_cmyk_err = true;
        check(!rep.valid() && has_cmyk_err, "cmyk_fill in srgb document triggers FPG_CMYK_CS");
    }

    // Tier 1.3: Drawn #node missing from index.json triggers INDEX_MISSING
    {
        auto doc = Document::create_demo();
        doc.index.nodes.erase("n1");
        auto bytes = doc.save_bytes();
        auto rep = Document::validate_bytes(bytes.value().data(), bytes.value().size());
        bool has_idx_err = false;
        for (const auto& iss : rep.issues) if (iss.code == "INDEX_MISSING") has_idx_err = true;
        check(!rep.valid() && has_idx_err, "Drawn #node missing from index.json triggers INDEX_MISSING");
    }

    // Tier 1.4: manifest.pages[].trim round-trips
    {
        auto doc = Document::create_demo();
        doc.manifest.pages[0].trim = std::array<double, 4>{3.0, 3.0, 204.0, 291.0};
        auto bytes = doc.save_bytes();
        auto loaded = Document::load_bytes(bytes.value().data(), bytes.value().size());
        check(loaded.ok() && loaded.value().manifest.pages[0].trim.has_value() &&
                  std::fabs((*loaded.value().manifest.pages[0].trim)[2] - 204.0) < 1e-6,
              "manifest.pages[].trim round-trips accurately");
    }

    // Tier 2.1: Full UAX #15 Unicode NFC (Vietnamese + Hangul Jamo)
    {
        std::string vn_nfd = "e\xCC\x82\xCC\xA3";
        std::string vn_nfc = "\xE1\xBB\x87";
        check(normalize_whitespace(vn_nfd) == normalize_whitespace(vn_nfc),
              "Full UAX #15 NFC composes multi-diacritic Vietnamese (e + ^ + . -> ệ)");
        std::string ko_nfd = "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB";
        std::string ko_nfc = "\xED\x95\x9C";
        check(normalize_whitespace(ko_nfd) == normalize_whitespace(ko_nfc),
              "Full UAX #15 NFC composes Hangul Jamo (ㅎ+ㅏ+ㄴ -> 한)");
    }

    // Tier 2.2: Arbitrary triangle polygon clip
    {
        auto doc = Document::create_demo();
        doc.pages[0].ops.clear();
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "bg", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {10, 10}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {50, 10}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {10, 50}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::ClosePath, 0, "", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Clip, 0, "", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {1, 0, 0, 1}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "", {10, 10, 40, 40}, {}});
        doc.pages[0].ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
        auto img = render_page(doc, 0, 72.0);
        check(img.ok(), "render_page succeeds with arbitrary triangle polygon clip");
        if (img.ok()) {
            double ppm = 72.0 / 25.4;
            int ix = int(15 * ppm), iy = int(15 * ppm);
            int ox = int(45 * ppm), oy = int(45 * ppm);
            size_t i_off = (size_t(iy) * size_t(img.value().width) + size_t(ix)) * 4;
            size_t o_off = (size_t(oy) * size_t(img.value().width) + size_t(ox)) * 4;
            check(img.value().rgba[i_off] > 200 && img.value().rgba[i_off + 1] < 50,
                  "Inside triangle clip is painted red");
            check(img.value().rgba[o_off] == 255 && img.value().rgba[o_off + 1] == 255 && img.value().rgba[o_off + 2] == 255,
                  "Outside triangle clip (inside bbox) remains white");
        }
    }

    // Tier 2.3: forms.json RFC 9485 I-Regexp pattern validation
    {
        FormSchema fs;
        FormField f;
        f.id = "abn";
        f.type = "text";
        f.page = 1;
        f.bbox = {10, 10, 40, 8};
        f.pattern = "[0-9]{2} [0-9]{3} [0-9]{3} [0-9]{3}";
        fs.fields.push_back(f);
        auto ok_rep = validate_form_values(fs, {{"abn", "12 345 678 901"}});
        check(ok_rep.valid(), "I-Regexp pattern accepts matching ABN");
        auto bad_rep = validate_form_values(fs, {{"abn", "12-345-678-901"}});
        check(!bad_rep.valid(), "I-Regexp pattern rejects non-matching value");
    }

    // Tier 3: Offline webauthn-es256 Passkey verification via micro-ecc (NIST P-256)
    {
        auto doc = Document::create_demo();
        auto raw_bytes = doc.save_bytes();
        auto zres = ZipArchive::read_bytes(raw_bytes.value().data(), raw_bytes.value().size());
        const auto* integ = zres.value().get_entry("integrity.json");
        auto integ_hash = Sha256::hash(integ->data.data(), integ->data.size());

        uint8_t pub64[64]{}, priv32[32]{};
        check(uECC_make_key(pub64, priv32, uECC_secp256r1()) == 1, "micro-ecc generates P-256 keypair");

        static constexpr uint8_t kP256SpkiPrefix[26] = {
            0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
            0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00
        };
        std::vector<uint8_t> spki(kP256SpkiPrefix, kP256SpkiPrefix + 26);
        spki.push_back(0x04);
        spki.insert(spki.end(), pub64, pub64 + 64);

        std::vector<uint8_t> auth_data(37, 0);
        auth_data[32] = 0x05;  // UP + UV
        std::string chal_std = base64_encode(integ_hash.data(), 32);
        std::string chal_url;
        for (char c : chal_std) {
            if (c == '+') chal_url.push_back('-');
            else if (c == '/') chal_url.push_back('_');
            else if (c != '=') chal_url.push_back(c);
        }
        std::string cd_json = "{\"challenge\":\"" + chal_url + "\",\"origin\":\"https://folio.example\",\"type\":\"webauthn.get\"}";
        auto cd_hash = Sha256::hash(reinterpret_cast<const uint8_t*>(cd_json.data()), cd_json.size());
        Sha256 mh;
        mh.update(auth_data.data(), auth_data.size());
        mh.update(cd_hash.data(), cd_hash.size());
        auto digest = mh.finalize();

        uint8_t raw_sig64[64]{};
        check(uECC_sign(priv32, digest.data(), 32, raw_sig64, uECC_secp256r1()) == 1, "micro-ecc signs WebAuthn digest");

        auto der_int = [](const uint8_t* p) {
            size_t i = 0;
            while (i < 31 && p[i] == 0) ++i;
            std::vector<uint8_t> v;
            v.push_back(0x02);
            bool pad = (p[i] & 0x80u) != 0;
            v.push_back(static_cast<uint8_t>((32 - i) + (pad ? 1 : 0)));
            if (pad) v.push_back(0x00);
            v.insert(v.end(), p + i, p + 32);
            return v;
        };
        auto r_der = der_int(raw_sig64);
        auto s_der = der_int(raw_sig64 + 32);
        std::vector<uint8_t> der_sig;
        der_sig.push_back(0x30);
        der_sig.push_back(static_cast<uint8_t>(r_der.size() + s_der.size()));
        der_sig.insert(der_sig.end(), r_der.begin(), r_der.end());
        der_sig.insert(der_sig.end(), s_der.begin(), s_der.end());

        SignatureRecord rec;
        rec.alg = "webauthn-es256";
        rec.created = "2026-12-31T10:00:00Z";
        rec.integrity_sha256 = Sha256::hex(integ->data);
        rec.public_key_b64 = base64_encode(spki.data(), spki.size());
        rec.signature_b64 = base64_encode(der_sig.data(), der_sig.size());
        rec.signer = "Passkey User <passkey@example.com>";
        rec.authenticator_data_b64 = base64_encode(auth_data.data(), auth_data.size());
        rec.client_data_json_b64 = base64_encode(reinterpret_cast<const uint8_t*>(cd_json.data()), cd_json.size());

        std::string werr;
        check(verify_webauthn_es256(rec, integ->data, &werr), "verify_webauthn_es256 accepts valid Passkey signature");

        doc.signatures["signatures/passkey.sig.json"] = rec.to_canonical_json();
        auto signed_bytes = doc.save_bytes();
        auto vrep = Document::validate_bytes(signed_bytes.value().data(), signed_bytes.value().size());
        check(vrep.valid(), "Document::validate_bytes verifies webauthn-es256 signature end-to-end");

        auth_data[32] = 0x00;
        rec.authenticator_data_b64 = base64_encode(auth_data.data(), auth_data.size());
        check(!verify_webauthn_es256(rec, integ->data, &werr), "verify_webauthn_es256 rejects unset UP flag");
    }
}

}  // namespace

int main() {
    test_sha256_and_base64();
    test_json_strict_and_jcs();
    test_deflate_and_zip();
    test_fpg_roundtrip();
    test_folio_roundtrip_and_tamper();
    test_security_parity_and_hidden_text();
    test_ed25519_signing_and_multi_sign();
    test_markdown_compiler();
    test_rasterizer_and_pwg();
    test_encryption_envelope();
    test_forms_and_formulas();
    test_nfc_and_binary_asset_guards();
    test_font_embed_modes();
    test_markdown_wrap_and_code_bounds();
    test_bound_visual_signatures();
    test_rc2_i18n_and_schema_rules();
    test_full_spec_alignment_tiers();

    std::cout << "All " << g_passed << " Folio v1.0 conformance checks PASSED!\n";
    return 0;
}
