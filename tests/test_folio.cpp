#include "folio/folio.hpp"

#include <cassert>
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

}  // namespace

int main() {
    test_sha256_and_base64();
    test_json_strict_and_jcs();
    test_deflate_and_zip();
    test_fpg_roundtrip();
    test_folio_roundtrip_and_tamper();
    test_security_parity_and_hidden_text();

    std::cout << "All " << g_passed << " Folio v1.0 conformance checks PASSED!\n";
    return 0;
}
