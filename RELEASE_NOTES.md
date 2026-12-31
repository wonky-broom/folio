# Folio v1.0.1 Release Notes

This release ships the **Folio v1.0** zero-dependency C++20 reference library (`libfolio`) & CLI, native `.odt` import, native vector PDF export, clickable hyperlinks, a 5-second split-screen browser demo (`docs/reader.html`), golden conformance fixtures (`tests/fixtures/`), a zero-dependency MCP server (`mcp/folio_mcp.py`), a reproducible PDF vs. Folio agent benchmark (`benchmarks/`), official `.folio` / `.folio.enc` icons, and the installable **Folio Reader** desktop package for Linux (`.deb`).

---

## Downloads

### Frontend — Folio Reader Desktop Package (Linux `.deb`)
- **File:** `folio-reader_1.0.1_amd64.deb` (835 KB)
- **SHA-256:** `5f78c85f0624dae9aa3ffd66d3b38202972c6777353f90e56d68c4d6b7915436`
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
