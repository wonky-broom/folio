# Folio v1.0-rc2 / `libfolio` v1.0.2 Release Notes

This release brings **`libfolio` into 100% alignment with the Folio v1.0-rc2 Specification** ([`SPEC.md`](./SPEC.md)), eliminates all spec-vs-library strictness gaps, adds full international script support (Unicode UAX #15 NFC, pre-shaped RTL `glyphs @ox,oy`, CJK horizontal & vertical *tategaki* exemplars), and adds **zero-dependency offline Passkey (`webauthn-es256`) verification** via vendored `micro-ecc`.

## Highlights — Spec & Reference Library Alignment (`v1.0-rc2`)

### Tier 1: Strict Validator & Manifest Alignment
- **Strict LF-only `.fpg` parsing (`FPG_CRLF`):** `FpgPage::parse()` now strictly rejects CR (`\r` / CRLF) line endings per SPEC §7 and Law 4 (Strict Parsing Only).
- **CMYK opcode color-space enforcement (`FPG_CMYK_CS`):** `cmyk_fill` and `cmyk_stroke` are strictly rejected unless `manifest.color_space == "cmyk"`, and active fill opacity is tracked uniformly across RGB and CMYK.
- **Complete spatial index enforcement (`INDEX_MISSING`):** Every `#node <id>` with drawing operations in `pages/*.fpg` is verified to exist in `index.json` (SPEC §6).
- **Manifest schema alignment:** Added `manifest.pages[].trim` (`[x, y, width, height]` mm) parsing/serialization in `libfolio`, and documented optional `manifest.font_embedding` (`subset` | `editable` | `full`) in `SPEC.md` and `schemas/manifest.schema.json`.
- **Semantic discipline:** Added optional `dir` (`ltr` | `rtl` | `auto`) validation (`SEMANTIC_DIR`) and forbade mixed `text` + `children` on the same node (`SEMANTIC_MIXED`).

### Tier 2: Full Zero-Dependency Feature Completeness
- **Full Unicode UAX #15 NFC normalization:** Replaced the ~40-pair Latin table with a compact generated Unicode canonical combining + composition table (`src/unicode_nfc_table.hpp`, 922 CCC entries, 941 composition pairs + algorithmic Hangul Jamo) covering Vietnamese, Greek, Cyrillic, Hebrew, Arabic, and Korean NFD → NFC parity.
- **Vector stroke `join` & arbitrary polygon `clip`:** Software rasterizer (`src/render.cpp`) now renders `miter` (with `miter_limit = 10.0` bevel fallback), `round`, and `bevel` stroke joins and arbitrary non-zero winding polygon/curve clip masks.
- **Linear-time `forms.json` `pattern` validation (RFC 9485 I-Regexp):** Added a guaranteed $O(N \cdot M)$ Thompson NFA matcher in `src/forms.cpp` (zero ReDoS risk).

### Tier 3: Offline Passkey (`webauthn-es256`) Verification
- **Vendored `micro-ecc` (BSD-2-Clause, pure portable C11):** Added `third_party/micro-ecc/` (NIST P-256 `secp256r1` verification only, zero external dependencies, compatible with x86_64, ARM64, no-AVX2 CPUs, and WASM).
- **Full offline WebAuthn verification (`verify_webauthn_es256`):** Validates canonical 91-byte DER SPKI P-256 keys, ASN.1 DER ECDSA signatures, `authenticatorData` (`>= 37` bytes, `UP` flag set), and `clientDataJSON` (`type == "webauthn.get"`, base64url challenge matching `SHA-256(integrity.json)` or `SHA-256(JCS(appearance))`).

### Standards Governance, Schemas & International Exemplars
- Added CSL 1.0 companion files (`Scope.md`, `Governance.md`, `Notices.md`), Draft 2020-12 JSON Schemas (`schemas/*.schema.json`), ABNF grammars, Security & IANA Considerations (`application/vnd.folio+zip`, `application/vnd.folio-encrypted`), and byte-level `tests/fixtures/crypto_vectors.json`.
- Added 4 international exemplar documents in `docs/samples/`: multilingual dossier (Latin Ext/Vietnamese, Greek, Cyrillic, Arabic RTL, Hebrew RTL), bilingual Arabic/English agreement, Japanese horizontal + vertical (*tategaki*) notice, and Simplified/Traditional Chinese technical brief.
- Expanded conformance suite to **130 passing checks** (`make all test`).

---

# Folio v1.0.1 Release Notes

This release ships the **Folio v1.0** zero-dependency C++20 reference library (`libfolio`) & CLI, native `.odt` import, native vector PDF export, clickable hyperlinks, a 5-second split-screen browser demo (`docs/reader.html`), golden conformance fixtures (`tests/fixtures/`), a zero-dependency MCP server (`mcp/folio_mcp.py`), a reproducible PDF vs. Folio agent benchmark (`benchmarks/`), official `.folio` / `.folio.enc` icons, and the installable **Folio Reader** desktop package for Linux (`.deb`).

---

## Downloads

### Frontend — Folio Reader Desktop Package (Linux `.deb`)
- **File:** `folio-reader_1.0.1_amd64.deb` (835 KB)
- **SHA-256:** `ef3735ef48488c9c548995ce00b45cdd42cb656d47d5a85bdcb0124c4d23bac2`
- **Platform:** Built on **Ubuntu 24.04 LTS (`amd64` / x86_64)**; compatible with **Ubuntu 24.04+**, **Linux Mint 22+**, **Pop!_OS 24.04+**, and **Debian 13+** (`x86_64`).
- **Includes:**
  - **Folio Reader** native GTK 4 desktop GUI (`/usr/bin/folio-reader`)
  - **`folio` CLI** (`/usr/bin/folio`)
  - Official `.folio` (unlocked) and `.folio.enc` (locked) file-type icons (SVG + 48/128/256px PNG)
  - Automatic MIME registration (`application/vnd.folio+zip`, `application/vnd.folio.encrypted`) and desktop app menu entry so double-clicking `.folio` / `.folio.enc` files opens Folio Reader directly.

**Install on Ubuntu / Debian:**
- Double-click `folio-reader_1.0.1_amd64.deb` to install via Ubuntu App Center, **or** run:
  ```bash
  sudo apt install ./folio-reader_1.0.1_amd64.deb
  ```

*(On Windows or macOS, use the zero-server offline browser viewer in `web/index.html`.)*

### Backend — `libfolio` C++20 Library & CLI (Source)
- Download the source archive from this release or clone `https://github.com/wonky-broom/folio` and run `make all test`.
- Zero external dependencies — requires only a C++20 compiler (`g++` or `clang++`) and `make`.

---

## Highlights & Changes in v1.0.1

### Native Linux Desktop App — Folio Studio (`folio-reader`)
- Pixel-exact page rendering via `libfolio`'s software rasterizer with auto fit-width, zoom (`Ctrl++`/`Ctrl+-`/`Ctrl+0`/Ctrl+scroll), page reordering, and drag-and-drop file opening.
- **Full Live Markup Studio (`overlays/*.json`):** Select/move/edit, TextBox, Callout (with pointer arrow), multiply-blended Highlight, Box, Arrow, freehand Pen, Measure (mm / scaled engineering meters), Scale Calibration (`1:N`), and soft-lock support.
- **Destructive Redaction (SPEC 10.2):** Stage `[REDACT]` boxes on-page or run surgical **Redact Text (Search)** — permanently purges underlying text and pixels on Save Revision or Flatten.
- **Interactive Zero-JS Forms & In-Box Signing (SPEC §11):** Click directly on `text`, `number`, `date`, `checkbox`, and calculated formula fields to fill forms with live C++ pure-formula evaluation, flatten values into permanent pages while preserving `signature_box` regions, and click any `signature_box` to draw vector ink bound via Ed25519 (`sign_field`) — rendered both on-screen and as crisp blue vector strokes in exported PDFs.
- **Signing, Encryption & Binder:** Generate Ed25519 keys and sign/flatten-and-sign directly from the GUI, seal archives to `.folio.enc` (Argon2id + XChaCha20-Poly1305) with native passphrase unlock, and attach child `.folio` files in Binder mode.
- **Print & Export:** Native GTK 4 Print (`Ctrl+P`), **native zero-dependency C++20 vector PDF export** (`folio pdf` / **Export PDF Copy** — embedded TrueType fonts with selectable UTF-8 text, transparent PNG masks, mixed portrait/landscape pages, and clickable internal/external links), PWG 5102.4 print raster (`.pwg`), PNG, Markdown, and plain text.
- **Native `.odt` Import:** Import OpenDocument Text (`.odt`) files directly from **File → Import `.odt` Document…**, the Open dialog, or drag-and-drop — converts headers/footers, logos, tables, lists, inline formatting, and embedded images into a validated `.folio` archive using `libfolio`'s built-in zero-dependency C++20 converter (`folio import`).
- **Search, Layers & Inspector:** Spatial-index search (`Ctrl+F`) with page highlights, interactive `#layer` toggles, Semantic Text view, and clickable validation/signature Inspector.

### Official Document Icons (`icons/`)
- Added canonical unlocked (`.folio` with royal blue diamond) and locked (`.folio.enc` with gold padlock & crimson keyhole) icons in SVG 1.1, multi-size Windows `.ico` (16–256px), and 512×512 PNG formats.

### `libfolio` Markdown Compiler Fixes
- **Inline wrap clustering:** Fixed `HIDDEN_TEXT_BOUNDS` errors caused by trailing punctuation attached to inline code tokens (e.g., `` `manifest.supersedes`) ``) overflowing past the right page margin.
- **Code block line wrapping:** Long fenced code lines now wrap at whitespace boundaries inside the code box (with font-size fallback for oversized unspaced tokens) while preserving 100% semantic-visual text parity.
- **Proportional Markdown tables:** Columns now size proportionally to content with multi-line word-wrapped cells and subtle row dividers.
- **Conformance suite:** Expanded to **106 passing Folio v1.0 checks** (including cryptographically bound visual signature appearances, multi-signature witnessing, strict archive allowlist validation, and zero-dependency `.odt` import via `folio import`); `folio build SPEC.md spec.folio` passes `folio validate` with 0 errors.
