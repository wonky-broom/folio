# Folio (`.folio`)

**An ageless, dual-layer, AI-ready, tamper-evident archival document standard — and its zero-dependency C++20 reference library (`libfolio`).**

### Why Folio Was Made

Folio started out of practical frustration: while building a PDF writer for my business, I kept fighting decades of legacy PDF quirks — and noticed that AI agents didn't play nicely with regular PDFs either (broken text extraction, mangled tables, and hidden-text headaches). Rather than keep patching around a 1993 format, I decided to take the good parts of PDF (exact, self-contained visual fidelity and printability), overhaul everything underneath, and create a new document format that is **agent-native, portable, and modernised**.

Folio is a clean-room replacement for PDF built for 100-year longevity, zero executable attack surface, pixel-identical printing, native CAD/engineering layers, and effortless human & AI-agent readability.

---

## Why Folio?

| Capability | PDF | Folio (`.folio`) |
|---|---|---|
| **Container** | Binary xref tables + incremental updates (shadow-attack surface) | Strict ISO/IEC 21320-1 ZIP (`mimetype` first, canonical UTF-8 sorted entries) |
| **Executable Code** | JavaScript, AcroForm scripts, launch actions | **Zero executable code** — opening a `.folio` is as safe as decoding a PNG |
| **Text & AI Readiness** | Shattered glyph streams, hidden-text prompt injection | Mandatory `semantic.json` + `index.json` (exact `mm` bboxes) + Unicode NFC parity & anti-hidden-text rules |
| **Math** | Positioned curves / uneditable glyphs | Native `"math"` nodes with canonical LaTeX source + vector/glyph typesetting |
| **Signing & Integrity** | Byte-range incremental updates (post-sign spoofing) | Catch-all SHA-256 `integrity.json` + detached Ed25519 (optional X.509, RFC 3161, LTV OCSP/CRL, page scope) |
| **Multi-Doc Stitching** | Re-writing pages breaks signatures | **Binder mode** (`attachments/*.folio`) bundles independently signed documents untouched |
| **Engineering / CAD** | Complex OCG trees | Simple `#layer <name>` directives + numeric page `scale` (e.g. `1:50`) + pure SI `mm` units |
| **Engine Size** | 300k–1.5M+ LOC | **~4,500 LOC** pure C++20, zero external dependencies |

---

## Specification

Read the complete v1.0-rc2 specification in **[SPEC.md](./SPEC.md)** (licensed under the **Community Specification License 1.0** — see [`SPEC-LICENSE.md`](./SPEC-LICENSE.md), [`Scope.md`](./Scope.md), [`Governance.md`](./Governance.md), and [`Notices.md`](./Notices.md), plus machine-readable JSON Schemas in [`schemas/`](./schemas/)).

Highlights of Folio v1.0:
- **Dual-Layer by Mandate:** Every visual mark in `pages/*.fpg` is bound to `#node <id>` in `semantic.json` or explicitly declared `#artifact <role>`.
- **Catch-All Signing:** `integrity.json` hashes every file in the archive (including `overlays/*` and `attachments/*`), excluding only itself and `signatures/*`.
- **3-Tier Markup & Mandatory Destructive Redaction:** Live overlays, soft-locked (`"locked": true`) overlays, destructive flatten, and mandatory pixel/text purging on redaction.
- **Commercial & Driverless Printing:** Pure SI `mm` top-left coordinates, em-height TrueType/OpenType subsetting, lossless `.cmyk` + ICC v2/v4 print rasters, and PWG 5102.4 (`RaS2`) driverless print output.
- **Forward-Compatible (`1.x`):** Additive minor revisions are accepted by v1.0 readers; breaking changes require a major version bump (`2.0`).

---

## Building `libfolio` & `folio` CLI

Zero external dependencies — requires only a C++20 compiler (`g++` or `clang++`) and `make`:

```bash
make all test
```

Outputs:
- `build/libfolio.a` — Complete Folio v1.0 static library (C++20 + C11 ABI in [`include/folio/folio_c.h`](./include/folio/folio_c.h)):
  - FIPS 180-4 SHA-256 & Base64
  - Strict RFC 8259 JSON parser (max depth 64) + RFC 8785 JCS canonicalizer
  - Pure RFC 1951 DEFLATE/INFLATE + strict ISO/IEC 21320-1 ZIP (bomb/traversal/symlink guards)
  - `.fpg` v1.0 parser, serializer, `#layer` support, and Unicode NFC parity / visibility auditor
  - Pluggable `Signer`/`Verifier` with vendored Cure53-audited **Monocypher 4.0.2** (RFC 8032 Ed25519 + Argon2id/XChaCha20-Poly1305 `.folio.enc`) and **micro-ecc** (offline W3C WebAuthn / Passkey `webauthn-es256` P-256 verification)
  - Composite-safe TrueType font subsetter (`glyf`/`loca`)
  - Pure C++20 LaTeX math typesetter (`\frac`, `\sqrt`, `\int`, `\oint`, `\sum`, `\prod`, scripts, Greek/math symbols)
  - Declarative `forms.json` + pure non-Turing-complete formula evaluator
  - 2D software rasterizer (em-height scaling, `#layer` visibility filtering, PNG & PWG 5102.4 `RaS2` export, `.cmyk` decoding)
- `build/folio` — Reference CLI tool
- `build/test_folio` — Full v1.0 conformance & security test suite (**130 checks**)

---

## CLI Usage

```bash
# Compile Markdown to a self-contained, font-subsetted .folio
./build/folio build SPEC.md spec.folio "Folio Working Group"

# Validate structure, SHA-256 integrity, signatures, parity & hidden-text rules
./build/folio validate spec.folio
./build/folio validate --json spec.folio

# Inspect metadata, lifecycle, layers, attachments & signatures (human or JSON)
./build/folio inspect spec.folio
./build/folio inspect --json spec.folio

# Extract clean semantic text or Markdown (ideal for terminals & AI agents)
./build/folio text spec.folio
./build/folio md spec.folio

# Sign with audited Ed25519 & optionally encrypt (.folio.enc)
./build/folio keygen author.sk author.pk
./build/folio sign spec.folio author.sk "Jane Doe <jane@example.com>" spec-signed.folio
./build/folio encrypt spec-signed.folio spec-signed.folio.enc "my-secret-passphrase"
./build/folio decrypt spec-signed.folio.enc spec-out.folio "my-secret-passphrase"

# Render pages to PNG (150 DPI) or PWG 5102.4 print raster (300 DPI)
./build/folio render spec-out.folio out/page 150
./build/folio raster spec-out.folio out/print.pwg 300
```

---

## Repository Layout

```text
folio/
├── SPEC.md                 # Folio v1.0-rc1 Specification (CSL 1.0)
├── SPEC-LICENSE.md         # Community Specification License 1.0 (for SPEC.md)
├── LICENSE                 # Apache License 2.0 (for libfolio, CLI, tests & web viewer)
├── NOTICE                  # Attribution & third-party license notices
├── Makefile                # Zero-dependency C++20 build & test runner
├── include/folio/          # Public C++20 headers + C API (folio_c.h)
├── src/                    # libfolio implementation + reference CLI (cli.cpp)
├── tests/                  # 78-check conformance & security test suite
├── web/                    # Offline browser viewer (index.html + folio_wasm.cpp)
└── third_party/            # Vendored Monocypher 4.0.2 & stb single-header libs
```

### Offline Browser Viewer (`web/`)
Open `web/index.html` directly in any modern browser to drag-and-drop `.folio` files with zero server or network requests (verifies SHA-256 `integrity.json` via WebCrypto, renders Semantic Reader & Inspector modes). To enable pixel-exact `<canvas>` page rendering and Ed25519 verification via WebAssembly, compile with Emscripten:
```bash
make wasm
```

---

## License

Folio separates its specification license from its reference-implementation license:

- **Specification ([`SPEC.md`](./SPEC.md)):** Licensed under the **[Community Specification License 1.0](./SPEC-LICENSE.md)** (`CSL 1.0`), providing a royalty-free copyright and mutual patent license for all implementations.
- **Reference Library, CLI, Tests & Web Viewer (`libfolio`, `folio`, `web/`):** Licensed under the **[Apache License, Version 2.0](./LICENSE)** (`Apache-2.0`). See [`NOTICE`](./NOTICE) for attribution and vendored third-party components (Monocypher 4.0.2 under 2-clause BSD / CC0 1.0; micro-ecc under 2-clause BSD; stb under MIT / Unlicense).

---

## Live Demo, Agent Tools & Conformance Kit

- **5-Second Split-Screen Web Demo:** [Open live demo on GitHub Pages](https://wonky-broom.github.io/folio/reader.html?sample=invoice) — view a rendered `.folio` page side-by-side with its live `semantic.json`, clean Markdown, and `index.json`.
- **Zero-Dependency MCP Server:** [`mcp/folio_mcp.py`](./mcp/README.md) — drop Folio read/validate/build/import/PDF-export tools into Claude Desktop, Cursor, or any MCP agent in 2 minutes.
- **Reproducible PDF vs. Folio Benchmark:** [`benchmarks/run_benchmark.py`](./benchmarks/README.md) — 2.5× faster extraction than `pdftotext` (`3.8 ms` vs `9.6 ms`), 100% preserved Markdown tables (`11/11` rows vs `0/11`), and built-in Ed25519 + SHA-256 verification.
- **Golden Conformance Fixtures:** [`tests/fixtures/`](./tests/fixtures/README.md) — canonical valid and intentionally malformed `.folio` / `.folio.enc` files for Rust, Go, TypeScript, and Python implementers.

## FAQ

- **Why not Tagged PDF / PDF/A?** Tagged structure in PDF is optional and routinely broken in the wild, while parsers must still defend against 30+ years of legacy codecs, incremental-update shadow attacks, and embedded JS. Folio makes dual-layer semantic-visual parity mandatory and verifiable in ~4,500 LOC.
- **Why not HTML or EPUB?** HTML/EPUB are reflowable web apps whose pagination changes across engines and require a browser to render. Folio is a fixed-layout archival document format with embedded fonts and zero executable code.
- **Why not Typst or LaTeX?** Typst and LaTeX are authoring languages that compile *to* PDF. Folio is the archival target format (and exports native vector PDFs via `folio pdf` whenever a recipient needs a legacy PDF).
- **Can I give feedback on the spec?** Yes — open an Issue or PR against [`SPEC.md`](./SPEC.md). The format is currently `v1.0-rc2` and welcomes real-world implementer feedback.
