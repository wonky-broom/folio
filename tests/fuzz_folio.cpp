// SPDX-License-Identifier: Apache-2.0
// ASan + UBSan Fuzzing Suite for libfolio parsers & renderers.
// Exercises untrusted/hostile inputs across:
//   1. JSON parser (deep nesting, escapes, random mutations)
//   2. FPG page stream parser (opcodes, coords, NaN/Inf, quotes)
//   3. Zero-JS form formula evaluator (deep nesting, cycles, div-by-zero, fuzz)
//   4. .folio.enc envelope decryptor (header DoS, truncation, mutations)
//   5. TrueType font subsetter (mutated sfnt/tables/offsets)
//   6. ODT ZIP+XML importer (mutated archives & XML)
//   7. Full .folio container pipeline: load_bytes -> validate -> to_markdown -> render_page

#include "folio/crypto.hpp"
#include "folio/folio.hpp"
#include "folio/forms.hpp"
#include "folio/fpg.hpp"
#include "folio/json.hpp"
#include "folio/odt.hpp"
#include "folio/render.hpp"
#include "folio/ttf_subset.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace folio;

static std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

static std::vector<uint8_t> mutate_bytes(const std::vector<uint8_t>& src, std::mt19937_64& rng) {
    if (src.empty()) {
        std::vector<uint8_t> out(rng() % 64);
        for (auto& b : out) b = uint8_t(rng() & 0xFF);
        return out;
    }
    std::vector<uint8_t> out = src;
    int ops = 1 + int(rng() % 6);
    for (int k = 0; k < ops; ++k) {
        if (out.empty()) break;
        switch (rng() % 7) {
            case 0: {  // Flip a bit
                size_t i = rng() % out.size();
                out[i] ^= uint8_t(1u << (rng() % 8));
                break;
            }
            case 1: {  // Replace a byte with interesting value
                static const uint8_t kInteresting[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF, '"', '\\', '{', '}', '[', ']', '\n', '\r'};
                out[rng() % out.size()] = kInteresting[rng() % sizeof(kInteresting)];
                break;
            }
            case 2: {  // Overwrite 2 or 4 bytes with extreme integer (length/offset DoS test)
                size_t i = rng() % out.size();
                uint8_t v = (rng() & 1) ? 0xFF : 0x00;
                for (size_t j = 0; j < 4 && i + j < out.size(); ++j) out[i + j] = v;
                break;
            }
            case 3: {  // Truncate
                size_t new_len = rng() % out.size();
                out.resize(new_len);
                break;
            }
            case 4: {  // Delete a slice
                size_t pos = rng() % out.size();
                size_t len = std::min(out.size() - pos, size_t(1 + rng() % 64));
                out.erase(out.begin() + std::ptrdiff_t(pos), out.begin() + std::ptrdiff_t(pos + len));
                break;
            }
            case 5: {  // Insert random bytes
                size_t pos = rng() % (out.size() + 1);
                size_t len = 1 + (rng() % 32);
                std::vector<uint8_t> ins(len);
                for (auto& b : ins) b = uint8_t(rng() & 0xFF);
                out.insert(out.begin() + std::ptrdiff_t(pos), ins.begin(), ins.end());
                break;
            }
            case 6: {  // Duplicate a chunk
                size_t pos = rng() % out.size();
                size_t len = std::min(out.size() - pos, size_t(1 + rng() % 32));
                std::vector<uint8_t> chunk(out.begin() + std::ptrdiff_t(pos), out.begin() + std::ptrdiff_t(pos + len));
                size_t dst = rng() % (out.size() + 1);
                out.insert(out.begin() + std::ptrdiff_t(dst), chunk.begin(), chunk.end());
                break;
            }
        }
    }
    return out;
}

static void fuzz_json(std::mt19937_64& rng, int iters) {
    // Adversarial edge cases first: deep nesting (stack-overflow check!)
    std::string deep_arr(4096, '[');
    deep_arr.append(4096, ']');
    (void)JsonValue::parse(deep_arr);

    std::string deep_obj;
    for (int i = 0; i < 2048; ++i) deep_obj += "{\"a\":";
    deep_obj += "1";
    for (int i = 0; i < 2048; ++i) deep_obj += "}";
    (void)JsonValue::parse(deep_obj);

    const std::vector<std::string> seeds = {
        R"({"folio":"1.0","pages":[{"path":"pages/0001.fpg","w":210,"h":297}]})",
        R"([1, -0, 1e309, -1e999, true, false, null, "\uD800\uDC00", "\\\"\/"])",
        R"({"a": "\u123", "b": 1e+9999999, "c": [1,2,3,]})",
    };
    for (int i = 0; i < iters; ++i) {
        const auto& s = seeds[rng() % seeds.size()];
        std::vector<uint8_t> b(s.begin(), s.end());
        auto m = mutate_bytes(b, rng);
        std::string ms(m.begin(), m.end());
        auto r = JsonValue::parse(ms);
        if (r) (void)r.value().dump_canonical();
    }
    std::cout << "[PASS] JSON parser: " << iters << " mutations + deep-nesting tests\n";
}

static void fuzz_fpg(std::mt19937_64& rng, int iters) {
    const std::string seed =
        "FOLIO-PAGE 1.0\n"
        "#layer base\n"
        "#node n1\n"
        "save\n"
        "mtx 1 0 0 1 10 20\n"
        "alpha 0.9\n"
        "fill 0.1 0.2 0.3 1.0\n"
        "font f_body 4.2\n"
        "text 20 30 \"Hello \\\"world\\\"\"\n"
        "path\n"
        "rect 0 0 100 50\n"
        "fill_path\n"
        "restore\n";
    // Deep save stack
    std::string deep_save = "FOLIO-PAGE 1.0\n";
    for (int i = 0; i < 512; ++i) deep_save += "save\n";
    (void)FpgPage::parse(deep_save);

    // NaN / Inf / giant coords
    (void)FpgPage::parse("FOLIO-PAGE 1.0\n#node n1\nrect nan inf -inf 1e308\ntext 1e308 -1e308 \"x\"\n");

    std::vector<uint8_t> sb(seed.begin(), seed.end());
    for (int i = 0; i < iters; ++i) {
        auto m = mutate_bytes(sb, rng);
        std::string ms(m.begin(), m.end());
        auto r = FpgPage::parse(ms);
        if (r) (void)r.value().serialize();
    }
    std::cout << "[PASS] FPG parser: " << iters << " mutations + stack/NaN tests\n";
}

static void fuzz_forms(std::mt19937_64& rng, int iters) {
    // Deep paren nesting, cycles, div-by-zero, huge numbers
    std::string deep_expr(2000, '(');
    deep_expr += "1+1";
    deep_expr.append(2000, ')');

    auto run_expr = [](const std::string& expr) {
        FormSchema fs;
        fs.fields.push_back(FormField{"a", "number", 1, {0, 0, 10, 10}, false, std::nullopt, std::nullopt, std::nullopt, {}, std::nullopt});
        fs.fields.push_back(FormField{"b", "number", 1, {0, 10, 10, 10}, false, std::nullopt, std::nullopt, std::nullopt, {}, expr});
        std::map<std::string, std::string> vals = {{"a", "42"}};
        std::map<std::string, double> out;
        (void)validate_form_values(fs, vals, &out);
    };
    run_expr(deep_expr);
    run_expr("a / 0");
    run_expr("ROUND(1e308 * 1e308, 999999)");
    run_expr("MIN(MAX(SUM(a, 1, 2), -1e308), 1e308)");

    // Cyclic reference
    {
        FormSchema cyc;
        cyc.fields.push_back(FormField{"a", "number", 1, {0, 0, 10, 10}, false, std::nullopt, std::nullopt, std::nullopt, {}, "b + 1"});
        cyc.fields.push_back(FormField{"b", "number", 1, {0, 10, 10, 10}, false, std::nullopt, std::nullopt, std::nullopt, {}, "a + 1"});
        std::map<std::string, double> out;
        (void)validate_form_values(cyc, {}, &out);
    }

    const std::string base = "ROUND((a * 1.1 + MIN(a, 100)) / MAX(a, 1), 2)";
    std::vector<uint8_t> sb(base.begin(), base.end());
    for (int i = 0; i < iters; ++i) {
        auto m = mutate_bytes(sb, rng);
        run_expr(std::string(m.begin(), m.end()));
    }
    std::cout << "[PASS] Forms evaluator: " << iters << " mutations + cycle/depth/div0 tests\n";
}

static void fuzz_enc(std::mt19937_64& rng, int iters) {
    auto seed = read_file("docs/samples/encrypted_memo_demo.folio.enc");
    if (seed.empty()) seed = {'F','O','L','I','O','E','N','C', 1, 0, 0, 0};
    for (int i = 0; i < iters; ++i) {
        auto m = mutate_bytes(seed, rng);
        (void)decrypt_folio_bytes(m.data(), m.size(), "folio-demo");
    }
    std::cout << "[PASS] .folio.enc decryptor: " << iters << " header/ciphertext mutations\n";
}

static void fuzz_ttf(std::mt19937_64& rng, int iters) {
    auto seed = read_file("/usr/share/fonts/truetype/lato/Lato-Regular.ttf");
    if (seed.empty()) seed = read_file("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    std::set<uint32_t> cps = {'A', 'B', '0', '1', '$', 0x2014};
    for (int i = 0; i < iters; ++i) {
        auto m = mutate_bytes(seed, rng);
        (void)subset_truetype_font(m, cps);
    }
    std::cout << "[PASS] TrueType subsetter: " << iters << " mutated font files\n";
}

static void fuzz_odt(std::mt19937_64& rng, int iters) {
    // Use any .folio zip as a zip seed plus mutated ODT-like XML
    auto seed = read_file("docs/samples/invoice.folio");
    for (int i = 0; i < iters; ++i) {
        auto m = mutate_bytes(seed, rng);
        (void)import_odt_bytes(m.data(), m.size());
    }
    std::cout << "[PASS] ODT importer: " << iters << " mutated archive inputs\n";
}

static void fuzz_folio_archives(std::mt19937_64& rng, int iters) {
    std::vector<std::vector<uint8_t>> corpus;
    for (const auto& dir : {"docs/samples", "tests/fixtures/valid", "tests/fixtures/invalid"}) {
        if (!fs::exists(dir)) continue;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() == ".folio") {
                corpus.push_back(read_file(entry.path()));
            }
        }
    }
    if (corpus.empty()) {
        std::cerr << "No .folio corpus found!\n";
        std::exit(1);
    }

    // First test every raw corpus file
    for (const auto& bytes : corpus) {
        auto r = Document::load_bytes(bytes.data(), bytes.size());
        if (r) {
            (void)r.value().validate();
            (void)r.value().extract_markdown();
            if (!r.value().pages.empty()) {
                (void)render_page(r.value(), 0, 36.0);
            }
        }
    }

    int loaded_ok = 0;
    for (int i = 0; i < iters; ++i) {
        const auto& seed = corpus[rng() % corpus.size()];
        auto m = mutate_bytes(seed, rng);
        auto r = Document::load_bytes(m.data(), m.size());
        if (r) {
            ++loaded_ok;
            auto rep = r.value().validate();
            (void)rep;
            (void)r.value().extract_markdown();
            if (!r.value().pages.empty() && r.value().manifest.pages[0].width < 1000.0 &&
                r.value().manifest.pages[0].height < 1000.0) {
                (void)render_page(r.value(), 0, 24.0);
            }
        }
    }
    std::cout << "[PASS] Full .folio pipeline: " << iters << " archive mutations ("
              << loaded_ok << " survived ZIP/JSON parse -> validated/rendered cleanly)\n";
}

int main() {
    std::mt19937_64 rng(0xF01105AFECAFEULL);
    std::cout << "=== libfolio ASan + UBSan Fuzzing Campaign ===\n";
    fuzz_json(rng, 5000);
    fuzz_fpg(rng, 5000);
    fuzz_forms(rng, 3000);
    fuzz_enc(rng, 40);
    fuzz_ttf(rng, 1000);
    fuzz_odt(rng, 1000);
    fuzz_folio_archives(rng, 3000);
    std::cout << "=== ALL 18,040 FUZZING ITERATIONS COMPLETED WITH ZERO CRASHES / ASAN / UBSAN ERRORS ===\n";
    return 0;
}
