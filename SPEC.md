# The Folio Document Standard (`.folio`) — v1.0-rc2 Specification

**Status:** Release Candidate 2 (`1.0-rc2`)  
**Original Author / Editor:** Robert Zamperoni  
**Specification License:** Community Specification License 1.0 (see [`SPEC-LICENSE.md`](./SPEC-LICENSE.md), [`Scope.md`](./Scope.md), [`Governance.md`](./Governance.md), and [`Notices.md`](./Notices.md))  
**Media Types:** `application/vnd.folio+zip` (`.folio`), `application/vnd.folio-encrypted` (`.folio.enc`)  
**Conformance Keywords:** The key words `MUST`, `MUST NOT`, `REQUIRED`, `SHALL`, `SHALL NOT`, `SHOULD`, `SHOULD NOT`, `RECOMMENDED`, `MAY`, `OPTIONAL`, and `FORBIDDEN` in this document are to be interpreted as described in BCP 14 (RFC 2119 and RFC 8174) when, and only when, they appear in all capitals.  
**Machine-Readable Schemas & Fixtures:** See [`schemas/`](./schemas/) and [`tests/fixtures/`](./tests/fixtures/).

---

## 1. Design Philosophy (The Five Laws)

1. **Dual-Layer by Mandate:** Every visual mark on a page is bound either to a semantic node (`#node <id>`) in `semantic.json` or explicitly declared decorative (`#artifact <role>`).
2. **Zero Executable Code:** No scripting (no JavaScript), no macros, no external network fetches, no shell/launch actions. Opening a `.folio` file MUST be as safe as decoding a PNG.
3. **Archival by Default:** All fonts, images, and color profiles are embedded and content-addressed. Self-containment is not an optional profile—it is the base format.
4. **Strict Parsing Only:** Every feature has one canonical encoding. Conformant readers MUST reject malformed archives, invalid JSON, unknown opcodes, or broken hashes rather than attempting permissive error recovery.
5. **100-Year Inspectability:** Even without Folio software, any standard ZIP utility and UTF-8 text editor can recover the complete structured text, raw assets, and human-readable page layout.

---

## 2. Container: Strict Archival ZIP Profile (ISO/IEC 21320-1)

A `.folio` file MUST be a valid ZIP archive conforming to **ISO/IEC 21320-1 (Document Container File — DCF)** with the following strict archival rules:

- **Entry #1 (`mimetype`):**
  - MUST be the first entry in the archive.
  - MUST be stored uncompressed (`STORE`, method `0`) with no extra fields.
  - MUST contain the exact 25 ASCII bytes: `application/vnd.folio+zip` (no trailing newline).
- **Paths & Structure:**
  - All entry names MUST be valid UTF-8, relative, normalized, and use forward slashes (`/`).
  - Entry names MUST NOT start with `/`, contain `..` segments, contain backslashes, or collide/duplicate.
  - Symbolic links, empty directory-only entries, ZIP encryption, data descriptors with ambiguous lengths, and multi-disk/split archives are FORBIDDEN.
- **Compression:**
  - Only `STORE` (0) and `DEFLATE` (8) are permitted.
  - Pre-compressed binary assets (`.png`, `.jpg`) SHOULD use `STORE`.
- **Canonical Ordering:**
  - All entries after `mimetype` MUST be sorted in ascending lexicographical UTF-8 byte order in the Central Directory.

### Standard Archive Layout

```text
document.folio
├── mimetype                     # "application/vnd.folio+zip" (uncompressed)
├── manifest.json                # Document metadata, provenance, page sizes, font registry
├── semantic.json                # Mandatory structured UTF-8 document tree
├── index.json                   # Mandatory spatial index (node_id -> page & bounding boxes)
├── pages/
│   ├── 0001.fpg                 # Frozen visual display list for page 1 (1-indexed, zero-padded)
│   ├── 0002.fpg                 # Frozen visual display list for page 2
│   └── ...
├── assets/
│   └── sha256/
│       ├── <64-hex>.otf         # Embedded OpenType font
│       ├── <64-hex>.ttf         # Embedded TrueType font
│       ├── <64-hex>.png         # Embedded PNG image
│       ├── <64-hex>.jpg         # Embedded JPEG image
│       ├── <64-hex>.cmyk        # Optional lossless CMYK print raster (cmyk color_space only)
│       └── <64-hex>.icc         # Optional ICC v2/v4 color profile
├── data/                        # Optional machine-readable datasets (JSON/CSV)
│   └── <name>.json
├── attachments/                 # Optional embedded child .folio files (Binder / Portfolio mode)
│   └── <id>.folio
├── forms.json                   # Optional declarative form schema
├── overlays/                    # Optional layered markups/annotations (hashed in integrity.json)
│   └── <id>.json
├── integrity.json               # Canonical SHA-256 manifest of all files except itself & signatures/*
└── signatures/                  # Optional detached cryptographic signatures
    └── <id>.sig.json
```

---

## 3. Coordinate System & Units

- **Origin:** Top-left `(0, 0)` of the page media box. `+X` extends right; `+Y` extends downward.
- **Units:** Pure SI **millimeters (`mm`)** for all page dimensions, coordinates, line widths, and font sizes (`1 inch = 25.4 mm` exact; `1 pt = 25.4 / 72 mm ≈ 0.3528 mm`).
  - A4: `210.0 × 297.0 mm`
  - US Letter: `215.9 × 279.4 mm`
- **Numeric Precision:** Finite IEEE-754 decimal numbers (no `NaN`, `Infinity`, or hex floats). Writers SHOULD format coordinates to at most 4 decimal places (`0.0001 mm` = 100 nanometers).

---

## 4. `manifest.json`

MUST be UTF-8 JSON serialized according to RFC 8785 (JSON Canonicalization Scheme, JCS). Writers MUST also serialize `semantic.json`, `index.json`, `forms.json`, `overlays/*.json`, `integrity.json`, and `signatures/*.sig.json` using RFC 8785 JCS so archives are byte-reproducible.

```json
{
  "authors": ["Jane Doe"],
  "color_space": "srgb",
  "created": "2026-12-28T11:00:00Z",
  "folio": "1.0",
  "fonts": {
    "f_body": {
      "asset": "assets/sha256/9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08.otf",
      "family": "Inter",
      "style": "normal",
      "weight": 400
    }
  },
  "generator": "folio-cli 1.0",
  "id": "urn:uuid:3b241101-e2bb-4255-8caf-4136c566a962",
  "lang": "en-AU",
  "origin": "native",
  "pages": [
    {
      "bleed": 0,
      "height": 297.0,
      "path": "pages/0001.fpg",
      "width": 210.0
    }
  ],
  "title": "Q4 Service Agreement"
}
```

### Required Fields
- `folio`: SemVer `"MAJOR.MINOR"` string (`"1.0"`). Readers MUST accept any `"1.x"` minor revision (ignoring unknown optional JSON keys and unknown optional top-level files) and MUST reject unsupported major versions (e.g., `"2.0"`).
- `id`: Globally unique document identifier (e.g., `urn:uuid:...`).
- `title`: UTF-8 string.
- `lang`: BCP 47 language tag (RFC 5646, e.g., `"en-AU"`, `"ar-EG"`, `"ja-JP"`).
- `created`: RFC 3339 / ISO 8601 UTC timestamp (`YYYY-MM-DDTHH:MM:SSZ`).
- `origin`: Mandatory provenance classification — one of `"native"` (born-digital), `"scanned-ocr"` (digitized paper with OCR text), or `"generated"` (machine/AI-synthesized).
- `generator`: Mandatory string identifying the producing tool and version (e.g., `"folio-cli 1.0"`).
- `color_space`: One of `"srgb"`, `"display-p3"`, or `"cmyk"`.
  - `"srgb"` (IEC 61966-2-1, D65) and `"display-p3"` (D65, P3 primaries, sRGB transfer function) are defined mathematically by the interpreter—no ICC file is required.
  - `"cmyk"` MUST include `"icc_profile"` pointing to an embedded `.icc` asset in `assets/sha256/`.
- `fonts`: Map of short font IDs (`[a-zA-Z0-9_-]+`) to embedded asset descriptors. Each descriptor MUST include `"asset"` (path under `assets/sha256/` ending in `.ttf` or `.otf`) and MAY include `"family"` (UTF-8 string), `"style"` (`"normal"`, `"italic"`, or `"oblique"`), and `"weight"` (integer `100..900`).
- `pages`: Non-empty ordered array of explicit page descriptors. Each entry MUST include:
  - `path`: Normalized relative archive path under `pages/` ending in `.fpg` (e.g., `pages/0001.fpg`; 4-digit zero-padded numbering is RECOMMENDED, expanding to 5+ digits if a document exceeds 9,999 pages).
  - `width`, `height`: Full page media box dimensions in `mm` with origin `(0, 0)` at top-left. Named paper sizes (e.g. `"A4"`) are FORBIDDEN.
  - Optional `bleed`: Non-negative number in `mm` indicating bleed allowance inside the media box perimeter.
  - Optional `trim`: `[x, y, width, height]` in `mm` defining the final trimmed page box inset within `[0, 0, width, height]`.
  - Optional `scale`: Positive numeric denominator (e.g. `50` for `1:50` architectural/CAD drawings).

### Optional Metadata (ISO 15836 / Dublin Core Alignment & Lifecycle)
`manifest.json` aligns directly with Dublin Core (`id` → `identifier`, `title` → `title`, `authors` → `creator`, `lang` → `language`, `created` → `date`) and MAY also include:
- `authors`: Array of UTF-8 author/creator strings.
- `description`: UTF-8 summary string.
- `subject`: Array of UTF-8 topic/keyword strings.
- `rights`: UTF-8 copyright or license statement (e.g., `"CC-BY-4.0"`).
- `status`: Optional document lifecycle stage — one of `"draft"`, `"review"`, `"approved"`, or `"superseded"`.
- `revision`: Optional human-readable revision label (e.g., `"Rev C"`, `"1.2"`).
- `supersedes`: Optional lowercase 64-hex SHA-256 digest of a prior version's `integrity.json` to form a verifiable revision chain.
- `font_embedding`: Optional hint describing how embedded fonts were prepared — one of `"subset"` (archival minimal glyph set), `"editable"` (document glyphs + common editable range), or `"full"` (complete untouched font).
- `attachments`: Optional ordered array of relative paths (`attachments/<id>.folio`) for **Binder / Portfolio mode**, allowing multiple independently signed `.folio` documents to be bundled together untouched without invalidating their internal signatures.

---

## 5. `semantic.json`

A single root node (`"type": "doc"`) representing the complete logical structure and reading order of the document. Viewers use this tree for copy-paste, search, screen readers, reflow/reader mode, and programmatic extraction.

```json
{
  "children": [
    { "id": "n1", "text": "Q4 Service Agreement", "type": "h1" },
    {
      "children": [
        { "id": "n2a", "text": "See ", "type": "span" },
        { "href": "https://example.com/terms", "id": "n2b", "text": "Standard Terms", "type": "link" },
        { "id": "n2c", "text": " for full details.", "type": "span" }
      ],
      "id": "n2",
      "type": "p"
    }
  ],
  "dir": "ltr",
  "id": "doc_root",
  "type": "doc"
}
```

### Allowed Node Types
| Category | Types |
|---|---|
| **Document / Grouping** | `doc`, `section`, `blockquote`, `footnote` |
| **Headings & Text** | `h1`, `h2`, `h3`, `h4`, `h5`, `h6`, `p`, `code`, `span`, `link` |
| **Lists** | `list` (`"ordered": true\|false`), `item` |
| **Tables** | `table`, `tr`, `th`, `td` (optional `colspan`, `rowspan`) |
| **Figures & Media** | `figure`, `caption`, `math` |

### Node Properties
- `id` (required): Unique string across the document (`[a-zA-Z0-9_-]+`).
- `type` (required): One of the allowed node types above.
- `text` (optional): Exact UTF-8 text content of a leaf node.
- `children` (optional): Ordered array of child nodes.
- **No Mixed `text` + `children`:** A single node MUST NOT contain both `text` and `children`. Mixed inline content (such as a paragraph containing a `link` or styled run) MUST represent each inline text segment as a `span` child node (as shown in `n2` above).
- `dir` (optional): Base writing direction for reflow, accessibility, and bidirectional scripts — one of `"ltr"`, `"rtl"`, or `"auto"` (defaults to `"ltr"` on `doc` and inherits from parent).
- `alt` (required on `figure` if no descriptive text; optional spoken description on `math`): Accessible text description.
- `latex` (required on `math`): Canonical LaTeX math source (e.g., `"\\int_0^{\\infty} e^{-x^2}\\,dx"`).
- `display` (optional on `math`): `true` for display/block equation, `false` for inline math.
- `href` (required on `link`): Target URI (`https://`, `mailto:`, or internal `#<node_id>`). Readers MUST NEVER auto-fetch external URIs.
- `data_ref` (optional): Path to a machine-readable dataset under `data/` (e.g., `data/invoice.json` or `data/chart.csv`).
- `lang` (optional): BCP 47 language override for multilingual spans.

---

## 6. `index.json` (Mandatory Spatial Node Index)

Every `.folio` archive MUST include `index.json` (canonical JSON, RFC 8785) mapping each rendered semantic `node_id` to its exact 1-indexed page number(s) and axis-aligned bounding box `[x, y, width, height]` in millimeters (`mm`).

```json
{
  "folio": "1.0",
  "nodes": {
    "n1": [{ "bbox": [25.0, 26.0, 74.2, 8.5], "page": 1 }],
    "n2": [
      { "bbox": [25.0, 265.0, 160.0, 12.0], "page": 1 },
      { "bbox": [25.0, 25.0, 160.0, 10.0], "page": 2 }
    ]
  }
}
```

- Nodes spanning multiple pages or columns list an ordered array of `{ "bbox", "page" }` spans.
- Every `#node <id>` with drawing operations in any `pages/*.fpg` stream MUST appear in `index.json`.
- Allows viewers, search engines, and AI/RAG pipelines to resolve exact page numbers and highlight coordinates in $O(1)$ without parsing `.fpg` graphics streams.
- Validators MUST verify that every `node_id` in `index.json` exists in `semantic.json` and that page numbers are within `1..len(manifest.pages)`.

---

## 7. Visual Page Streams (`pages/*.fpg`)

Each page file is a UTF-8 text stream using strictly LF (`\n`, `0x0A`) line endings (CR `\r` is FORBIDDEN) containing one command per line.
- Blank lines and lines starting with `//` are ignored.
- Line 1 MUST be the header: `#folio-page 1.0`.
- Tokens on a line are separated by a single ASCII space (`0x20`), with no leading or trailing spaces, except quoted strings (`"..."`), which use JSON string escaping (`\"`, `\\`, `\n`, `\t`, `\uXXXX`).
- No macros, no variables, no control flow, no inline binary blobs. See Section 16 for the formal ABNF grammar.

### 7.1 Semantic Binding & Layer Directives
Every drawing operation (`do_fill`, `do_fill_eo`, `do_stroke`, `text`, `glyphs`, `img`) MUST occur inside an active binding:
- `#node <id>` — Binds subsequent drawing commands to node `<id>` in `semantic.json`.
- `#artifact <role>` — Marks subsequent drawing commands as decorative/non-semantic. Allowed roles: `header`, `footer`, `pagenum`, `bg`, `rule`, `watermark`.
- `#layer <name>` — Optional named content layer (e.g., `structural`, `electrical`, `annotations`). Subsequent drawing commands belong to layer `<name>` until the next `#layer` directive (default layer: `"default"`). Viewers MAY toggle visibility of named layers for engineering/CAD workflows.

### 7.2 Graphics State, Defaults & Transform
At the start of every page, the graphics state MUST initialize to:

| State Property | Initial Value |
|---|---|
| `mtx` (current transform) | Identity `[1, 0, 0, 1, 0, 0]` |
| `clip` (clipping region) | Full page media box `[0, 0, width, height]` |
| `fill` / `stroke` color | Opaque black (`0 0 0 1` in RGB; `0 0 0 1 1` in CMYK) |
| `alpha` | `1.0` |
| `lw` (line width) | `0.35` mm |
| `cap` / `join` / miter limit | `butt` / `miter` / `10.0` (ratio of miter length to line width) |
| `dash` | Solid (empty pattern) |
| `font` | Unset (calling `text` or `glyphs` before `font` is an error) |

- `save` — Push current graphics state (transform matrix, clip path, colors, line style, font, alpha). Max stack depth: 64.
- `restore` — Pop graphics state. Stack MUST be balanced at end of page.
- `mtx <a> <b> <c> <d> <e> <f>` — Post-multiply the current 2D affine transform matrix `M_cur` by `M_arg` (`M_new = M_cur · M_arg`), where a point `(x, y)` transforms as:
  - `x' = a·x + c·y + e`
  - `y' = b·x + d·y + f`
  - The effective vertical scale factor used for legibility checks is `hypot(c, d)`.
- `alpha <a:0..1>` — Set global opacity multiplier.

### 7.3 Color, Compositing & Stroke Style
- **Default Page Canvas:** Every page initializes to opaque white (`1.0 1.0 1.0 1.0` in RGB, or `0 0 0 0 1` in CMYK), representing physical paper. Viewers MUST NOT make the page canvas transparent.
- **Working Color Space & Compositing Model:**
  - When `manifest.color_space` is `"srgb"` or `"display-p3"`, `fill` and `stroke` values are encoded in that declared RGB working space. All overlapping fills, strokes, glyphs, and images MUST be composited in the working space using **premultiplied Porter-Duff `source-over`** blending so renderers match pixel-for-pixel (viewers on narrower-gamut screens convert Display P3 to sRGB only at final output).
  - `cmyk_fill` and `cmyk_stroke` are permitted ONLY when `manifest.color_space` is `"cmyk"`. Print renderers MUST convert via the embedded `.icc` profile; lightweight screen previewers without a CMS MAY fall back to `r=(1-c)(1-k)`, `g=(1-m)(1-k)`, `b=(1-y)(1-k)`.
- `fill <r> <g> <b> <a>` — Set working-space RGB fill color (`0.0` to `1.0`).
- `stroke <r> <g> <b> <a>` — Set working-space RGB stroke color (`0.0` to `1.0`).
- `cmyk_fill <c> <m> <y> <k> <a>` — Set ICC-managed CMYK fill color (`0.0` to `1.0`).
- `cmyk_stroke <c> <m> <y> <k> <a>` — Set ICC-managed CMYK stroke color (`0.0` to `1.0`).
- `lw <width>` — Set stroke line width in `mm` (must be `>= 0`; default `0.35`).
- `cap <butt|round|square>` — Set line cap (default `butt`).
- `join <miter|round|bevel>` — Set line join (default `miter`, miter limit `10.0`).
- `dash <on> <off> ...` — Set dash pattern in `mm` (`dash` with no args resets to solid). All values MUST be `>= 0` with sum `> 0`; an odd-length list is repeated once to form an even-length on/off cycle (matching PDF/SVG).

### 7.4 Paths & Shapes
- `begin` — Start a new empty path.
- `M <x> <y>` — Begin a new subpath at `(x, y)` and set the current point.
- `L <x> <y>` — Append straight line segment to `(x, y)`. Calling `L`, `C`, or `Z` without an active current point is an error.
- `C <x1> <y1> <x2> <y2> <x> <y>` — Append cubic Bézier curve to `(x, y)`.
- `Z` — Close current subpath with a straight line back to its start point.
- `rect <x> <y> <w> <h>` — Append a closed clockwise axis-aligned rectangle subpath `(x,y) → (x+w,y) → (x+w,y+h) → (x,y+h) → Z`, leaving the current point at `(x, y)`.
- `do_fill` — Fill current path (non-zero winding rule) and clear path.
- `do_fill_eo` — Fill current path (even-odd rule) and clear path.
- `do_stroke` — Stroke current path and clear path.
- `clip` — Intersect current clip region with current path (non-zero winding rule) and clear path.

### 7.5 Typography
- `font <font_id> <size_mm>` — Select font from `manifest.json` at `size_mm` millimeters (em-height: `scale = size_mm / unitsPerEm`).
- `text <x> <y> "<utf8>"` — Render left-to-right horizontal UTF-8 text at baseline origin `(x, y)` using the font's `cmap` and `hmtx` horizontal advances.
- `glyphs <x> <y> <gid:dx[,dy][@ox,oy];...> "<utf8>"` — Render pre-shaped OpenType glyph IDs with semicolon-separated (`;`) entries starting at baseline pen `(x, y)`. For each entry:
  - `gid` is the OpenType glyph index (non-negative integer).
  - Optional `@ox,oy` specifies pre-draw placement offsets in `mm` applied to the glyph position `(pen.x + ox, pen.y + oy)` without moving the pen (default `0, 0`; required for complex GPOS mark-to-base / mark-to-mark shaping in Arabic, Devanagari, Hebrew, and math).
  - `dx` and optional `dy` are **per-glyph** pen advances in `mm` applied *after* drawing the glyph (`pen.x += dx`, `pen.y += dy`; `+dy` moves downward in page coordinates).
  - The trailing `"<utf8>"` string MUST be the exact **logical-order** Unicode text represented by those glyphs (even when glyphs are laid out right-to-left or vertically).

### 7.6 Raster Images
- `img <asset_path> <x> <y> <w> <h>` — Draw embedded `.png`, `.jpg`, or (when `manifest.color_space` is `"cmyk"`) `.cmyk` asset into rectangle `(x, y, w, h)`. Image rendering MUST obey the current transform `mtx`, global `alpha`, and active `clip` region.

---

## 8. Semantic-Visual Parity & Visibility Rules (Anti-Spoofing & Anti-Injection)

To prevent attacks where a malicious document presents one value visually (to a human) and a different value semantically (to a parser, screen reader, or AI agent), or hides prompt-injection text invisibly on the page:

1. **Text Parity (Mandatory for `origin: "native"` and `"generated"`):**
   - Text strings SHOULD be encoded in **Unicode NFC** (UAX #15).
   - Writers MUST include any intended inter-word spaces explicitly inside the `"<utf8>"` string of `text` and `glyphs` commands (for example, a trailing space at the end of a wrapped Latin line).
   - For every `#node <id>` with a `text` property in `semantic.json`, directly concatenating the UTF-8 strings from all `text` and `glyphs` commands bound to `#node <id>` across all pages in page and stream order—then normalizing both sides to **Unicode NFC**, collapsing runs of ASCII whitespace (`0x20`, `\t`, `\r`, `\n`) to single ASCII spaces, and trimming leading/trailing whitespace—MUST equal the normalized `text` of that node in `semantic.json`. (Because no line-break space heuristic is injected, this rule works uniformly across Latin, RTL, CJK, vertical, and rotated text.)
2. **Visibility & Legibility Rule (Mandatory):**
   - Every `text` or `glyphs` command bound to a `#node` MUST be visibly legible:
     - Effective opacity (`alpha * active_fill.a`) MUST be `>= 0.05`.
     - Effective rendered font size (`size_mm * hypot(c, d)`) MUST be `>= 0.7 mm` (~2 pt).
     - Its bounding box MUST intersect the page media box and active clip region.
   - Any `#node` text violating these rules triggers a mandatory **Hidden-Text Violation**; conformant validators MUST reject or flag the document, and AI/text extractors MUST quarantine violating nodes.
3. **Scanned-OCR Documents (`origin: "scanned-ocr"`):**
   - Scanned documents MUST NOT draw invisible OCR text opcodes over page scans. Instead, the scanned raster page is drawn via `img`, the recognized text lives cleanly in `semantic.json`, and word/paragraph highlight coordinates live in `index.json`.
4. **Visual-Only & Mathematical Nodes:**
   - Any `#node` drawn purely as vector paths or raster images (e.g., charts, diagrams) MUST be typed as `figure` with a descriptive `alt` attribute (and optional `data_ref`).
   - Nodes of type `math` MUST provide a non-empty `latex` attribute as their authoritative semantic representation; they are exempt from literal glyph-to-string parity (since spatially laid-out math glyphs do not match raw LaTeX), while remaining strictly subject to the **Visibility & Legibility Rule** above.
5. **AI-Agent Trust Boundary:**
   - Automated agents and extraction pipelines MUST treat unsigned documents, unverified `overlays/*.json` notes, and external `data/` payloads as untrusted user input, strictly separated from cryptographically verified `semantic.json` content.

---

## 9. Assets & Media Allowlist

All binary assets live under `assets/sha256/<64-lowercase-hex-sha256>.<ext>`.
- The filename hash MUST match the actual SHA-256 digest of the file bytes.
- Only these formats are permitted:
  - **Fonts:** Static OpenType (`.otf`) and TrueType (`.ttf`) outline fonts only. Fonts MUST contain a valid Unicode `cmap` table and SHOULD be subsetted to used glyphs. Embedded `SVG` font tables are FORBIDDEN.
  - **Images:** PNG (`.png`, 8-bit/16-bit SDR) and JPEG (`.jpg`, 8-bit RGB or Grayscale baseline/progressive only; EXIF orientation MUST be pre-baked and ignored by readers; arithmetic-coded and CMYK JPEGs are FORBIDDEN).
  - **Commercial Print CMYK Raster (`.cmyk`, optional when `color_space` is `"cmyk"`):** Lossless raw CMYK asset stored with ZIP `DEFLATE` compression: a 16-byte header (`"CMYK"` 4B ASCII magic, `uint32 width` LE, `uint32 height` LE, `uint8 bits_per_channel` (`8` or `16`), `uint8 reserved[3]` = `0`) followed by `width × height × 4 × (bits_per_channel / 8)` packed `C, M, Y, K` channel samples (big-endian when 16-bit), interpreted using the mandatory embedded `.icc` profile.
  - **Color:** ICC v2/v4 profiles (`.icc`), mandatory when `color_space` is `"cmyk"`.

---

## 10. Forms & Overlays (Optional, Separated)

### 10.1 `forms.json` (Declarative, Zero Scripting)
Interactive fields are declared in `forms.json` (canonical JSON, RFC 8785), bound to 1-indexed page coordinates:

```json
{
  "fields": [
    {
      "bbox": [25.0, 120.0, 40.0, 8.0],
      "id": "qty",
      "min": 1,
      "page": 1,
      "required": true,
      "type": "number"
    },
    {
      "bbox": [70.0, 120.0, 40.0, 8.0],
      "formula": "ROUND(qty * 49.5, 2)",
      "id": "total",
      "page": 1,
      "type": "number"
    }
  ],
  "folio": "1.0"
}
```

- **Field properties:** `id` (unique non-empty string, required), `type` (required: `text`, `number`, `date` in `YYYY-MM-DD`, `checkbox`, `choice`, or `signature_box`), `page` (1-indexed integer), `bbox` (`[x, y, width, height]` in `mm`).
- **Validation rules (optional):** `required` (boolean), `min` / `max` (number), `max_length` (integer), `pattern` (I-Regexp per RFC 9485, evaluated in linear time without backtracking), `options` (array of allowed strings for `choice`).
- **Calculated fields (`formula`, optional):** Pure, non-Turing-complete expression grammar (maximum nesting depth `32`, IEEE-754 double arithmetic; see Section 16 for ABNF):
  - Operators (lowest to highest precedence): comparisons (`<=`, `>=`, `==`, `!=`, `<`, `>`, returning `1.0` for true and `0.0` for false; `==`/`!=` use tolerance `1e-9`), additive (`+`, `-`), multiplicative (`*`, `/`), unary `-`, parentheses `(...)`.
  - Pure built-in functions:
    - `SUM(a, ...)` — returns `0.0` for zero arguments, otherwise the sum of all arguments.
    - `MIN(a, ...)` / `MAX(a, ...)` — require at least 1 argument.
    - `ROUND(x, n)` — rounds `x` to `round(n)` decimal places using half-away-from-zero (`std::round(x * 10^n) / 10^n`).
    - `IF(cond, a, b)` — returns `a` when `|cond| > 1e-12`, else `b`.
  - Field references: bare identifiers (`[a-zA-Z_][a-zA-Z0-9_]*`) resolving to numeric values of other fields (defaulting to `0.0` if unset). Division by zero, non-finite results (`NaN`/`Infinity`), and circular field dependencies MUST fail evaluation. No loops, no mutable variables, no DOM, no network.

### 10.2 `overlays/*.json` (Layered Markups, Permanence & Destructive Redaction)
Highlights, comments, ink notes, and review markups live in separate JSON files under `overlays/<id>.json`:

```json
{
  "author": "Jane Doe",
  "created": "2026-12-28T11:30:00Z",
  "folio": "1.0",
  "id": "review-1",
  "items": [
    {
      "bbox": [25.0, 42.0, 80.0, 5.5],
      "color": [1.0, 0.92, 0.23, 0.45],
      "page": 1,
      "text": "Verify clause 4.2",
      "type": "highlight"
    }
  ],
  "layer": "review",
  "locked": false
}
```

- Allowed `items[].type` values: `highlight`, `note`, `rect` (using `bbox: [x, y, w, h]` in `mm`), and `ink` (using `points: [[x, y], ...]` in `mm` and optional `lw` in `mm`). `color` is a working-space RGB `[r, g, b, a]` array (`0.0..1.0`).
- Folio defines three distinct permanence levels:
1. **Live Editable Overlay (`"locked": false` or omitted):** Stored in `overlays/<id>.json`; freely editable and toggleable in viewers.
2. **Soft-Locked Overlay (`"locked": true`):** Stored in `overlays/<id>.json` with a UI drag-lock hint preventing accidental edits; still toggleable and recoverable.
3. **Destructive Flatten (Unrecoverable):** Permanently burns visual marks into `pages/*.fpg` (or rasterizes them into page image assets) and removes the overlay file.

- **Catch-All Signing Rule:** Every file under `overlays/` IS hashed inside `integrity.json`. Adding, modifying, or deleting any overlay after signing invalidates existing signatures—preventing post-signing visual spoofing. To add review markups to a signed document, save a new revision (`manifest.supersedes`) or bundle the signed document untouched inside `attachments/`.
- **Mandatory Destructive Redaction Rule:** Drawing an opaque box in an overlay or `.fpg` stream on top of sensitive content is **NEVER** a valid redaction. Conformant redaction tools MUST:
  1. For raster/scanned pages: permanently overwrite the redacted pixel region in the decoded image, re-encode it to a new content-addressed asset, and **delete the original unredacted image** from `assets/sha256/`.
  2. For vector/text pages: remove the redacted characters/glyphs from `pages/*.fpg`, `semantic.json`, `index.json`, and any referencing `data/` files.
  3. Recompute `integrity.json` (and re-sign as a new revision if required).

---

## 11. Cryptographic Integrity, Signatures & Encryption

### 11.1 `integrity.json`
MUST contain the lowercase hex SHA-256 digest of the **uncompressed entry payload bytes** of every entry in the archive **except** `integrity.json` and `signatures/*` (including `mimetype`, `overlays/*`, and `attachments/*`), serialized in canonical JSON (RFC 8785):

```json
{
  "alg": "sha256",
  "files": {
    "assets/sha256/9f86d0...a1.otf": "9f86d0...a1",
    "index.json": "8a14c2...d4",
    "manifest.json": "e3b0c4...91",
    "mimetype": "a1b2c3...44",
    "pages/0001.fpg": "7f83b1...02",
    "semantic.json": "2c26b4...ff"
  },
  "folio": "1.0"
}
```

### 11.2 Detached Signatures (`signatures/<id>.sig.json`)
A signature binds cryptographically to `integrity.json` (never an ambiguous byte range):

```json
{
  "alg": "ed25519",
  "appearance_sig": "<optional-base64-sig-over-jcs-appearance>",
  "cert_chain": ["<optional-base64-der-x509-leaf>"],
  "created": "2026-12-28T11:05:00Z",
  "field_id": "<optional-signature_box-id-in-forms.json>",
  "ink": [[[0.08, 0.72], [0.22, 0.35], [0.45, 0.68]]],
  "integrity_sha256": "<hex-sha256-of-integrity.json>",
  "public_key": "<base64-pubkey>",
  "revocation_data": "<optional-base64-ocsp-or-crl>",
  "scope": "document",
  "signature": "<base64-signature>",
  "signer": "Jane Doe <jane@example.com>",
  "timestamp_token": "<optional-base64-rfc3161-tst>",
  "witness_of": ["<optional-hex-sha256-of-attested-sig-json>"]
}
```

- **Encoding & Common Verification Rules:**
  - All Base64 fields (`public_key`, `signature`, `appearance_sig`, `authenticator_data`, `client_data_json`, `credential_id`, `cert_chain[]`, `timestamp_token`, `revocation_data`) MUST use standard RFC 4648 Base64 with `=` padding and no embedded whitespace or line breaks.
  - For every signature record, verifiers MUST check that `integrity_sha256` equals the lowercase hex SHA-256 of the raw uncompressed bytes of `integrity.json`, AND verify `signature` according to `alg` below.
- **Mandatory Algorithm — `"ed25519"` (RFC 8032):**
  - `public_key` MUST decode to an exact **32-byte** raw Ed25519 public key.
  - `signature` MUST decode to an exact **64-byte** raw RFC 8032 Ed25519 signature over the exact raw uncompressed bytes of `integrity.json`.
  - When `field_id`, `ink`, or `witness_of` is present, `appearance_sig` MUST decode to an exact **64-byte** Ed25519 signature over the RFC 8785 JCS canonical JSON of `{"field_id": ..., "ink": ..., "integrity_sha256": ..., "witness_of": ...}` (omitting absent optional fields).
- **Optional Human Passkey Algorithm — `"webauthn-es256"` (W3C WebAuthn / FIDO2):**
  - Enables hardware-backed human signing (Face ID, Touch ID, Windows Hello, security keys) without raw key files:
  1. **`public_key`:** Standard Base64 of the canonical **DER-encoded SubjectPublicKeyInfo (SPKI)** for NIST P-256 (ECDSA `secp256r1`), matching the output of `navigator.credentials.create()` (`getPublicKey()`). Other encodings are FORBIDDEN.
  2. **`authenticator_data` & `client_data_json`:** Standard Base64 of the exact raw WebAuthn `authenticatorData` (`>= 37` bytes; `UP` user-present bit `0x01` MUST be set) and UTF-8 `clientDataJSON` bytes returned by `navigator.credentials.get()`. An optional `"credential_id"` (standard Base64) MAY be included for key lookup.
  3. **Single-Tap Challenge Binding:** The parsed `clientDataJSON` MUST have `"type": "webauthn.get"` and its base64url `"challenge"` MUST decode to the exact 32-byte digest of:
     - `SHA-256(integrity.json)` (matching `integrity_sha256`) when signing without `field_id`, `ink`, or `witness_of`; OR
     - `SHA-256(JCS({"field_id": ..., "ink": ..., "integrity_sha256": ..., "witness_of": ...}))` (omitting absent optional fields) when any of those fields are present (`appearance_sig` is omitted for `"webauthn-es256"`).
  4. **Verification:** `"signature"` MUST be the standard Base64 of the ASN.1 DER-encoded ECDSA P-256 / SHA-256 signature verified offline against `public_key` over `authenticator_data || SHA-256(client_data_json)`.
- **Bound Visual Signature Appearances & Signature Attestation (Multi-Party Signing):** To allow multiple parties to sequentially attach visual ink signatures or cryptographically attest to earlier signatures without modifying `pages/*.fpg` or invalidating earlier signatures, a signature record MAY include `"field_id"`, `"ink"`, and `"witness_of"` subject to four mandatory security rules:
  1. **Strict Field Binding:** If `"field_id"` or `"ink"` is present, `"field_id"` MUST reference an existing field in `forms.json` whose `"type"` is `"signature_box"`. At most **one** signature in `signatures/*.sig.json` MAY claim a given `field_id` (duplicate claims MUST be rejected).
  2. **Normalized Box Coordinates & Hard Clipping:** `"ink"` is an array of polyline strokes (`[[[x, y], ...], ...]`) where every `x` and `y` MUST be a finite number strictly in `[0.0, 1.0]` relative to the `signature_box`'s `bbox` (`x_mm = bbox[0] + x * bbox[2]`, `y_mm = bbox[1] + y * bbox[3]`). Readers MUST clip ink rendering strictly to `bbox` and MUST NOT allow text, images, transforms, or arbitrary `.fpg` opcodes in signature appearances.
  3. **Cryptographic Binding & Attestation (`witness_of`):** Every lowercase hex SHA-256 digest in `"witness_of"` MUST match the raw bytes of another valid `signatures/*.sig.json` entry in the same archive (self-references and missing/invalid targets MUST be rejected). Readers MUST NOT render unverified ink.
  4. **Resource Safety Caps:** At most **64 strokes** and **4,096 total points** per signature record.
- Algorithm-agile: `"ed25519"` is mandatory in v1.0; `"webauthn-es256"` is optional; post-quantum algorithms (e.g., `"ml-dsa-65"`) MAY be added via `"alg"` in future minor revisions.
- Optional legal identity & LTV (Long-Term Validation) fields: `"cert_chain"` (array of Base64 DER X.509 certificates per RFC 5280), `"timestamp_token"` (Base64 RFC 3161 Time-Stamp Token over `integrity_sha256`), and `"revocation_data"` (embedded RFC 6960 OCSP response or CRL snapshot for offline verification decades later).
- Optional `"scope"`: defaults to `"document"` (whole-archive `integrity.json`). Signers MAY declare `{"pages": [1, 2]}` to indicate page-specific sign-off; however, because `integrity.json` covers the whole archive, extracting or deleting pages from any signed `.folio` breaks the signature—to preserve signatures across multi-document packets, bundle signed `.folio` files intact inside `attachments/` (Binder mode).

### 11.3 Optional Confidentiality Wrapper (`.folio.enc` Binary Envelope v1)
Folio rejects honor-system DRM flags (such as "disable printing" or "disable copying"). When confidentiality is required, the entire `.folio` archive is wrapped in a single authenticated encryption envelope (`.folio.enc`, media type `application/vnd.folio-encrypted`):

| Offset | Size | Field | Description |
|---|---:|---|---|
| `0` | `8` | `magic` | Exact ASCII bytes `"FOLIOENC"` |
| `8` | `1` | `version` | Envelope format version (`0x01` for passphrase-based v1) |
| `9` | `4` | `argon2_kib` | Little-endian `uint32` Argon2id memory cost in KiB (readers MUST enforce safe bounds `8..1048576`, writers SHOULD use `>= 65536`) |
| `13` | `4` | `argon2_passes` | Little-endian `uint32` Argon2id iteration count (readers MUST enforce safe bounds `1..100`, writers SHOULD use `>= 3`) |
| `17` | `16` | `salt` | Random 128-bit Argon2id salt |
| `33` | `24` | `nonce` | Random 192-bit XChaCha20-Poly1305 nonce |
| `57` | `16` | `mac` | Poly1305 128-bit authentication tag |
| `73` | `N` | `ciphertext` | XChaCha20-encrypted `.folio` ZIP bytes |

- **Key Derivation (v1):** **Argon2id** (RFC 9106, version `0x13`) with `parallelism = 1`, `tag_len = 32` bytes, `memory = argon2_kib` KiB, `passes = argon2_passes`, `secret = empty`, `associated_data = empty`, using the UTF-8 passphrase and `salt`.
- **Authenticated Encryption (v1):** **XChaCha20-Poly1305** (`draft-irtf-cfrg-xchacha`) using the 32-byte derived key, 24-byte `nonce`, and the exact **57-byte header (`bytes[0..56]` inclusive)** as Associated Data (AAD). Readers MUST reject the envelope if authentication fails.
- **Public-Key Envelopes:** Recipient public-key wrapping (X25519 / ML-KEM) is reserved for envelope version `0x02`.

---

## 12. Printing & Rendering Model

Folio requires **zero printer firmware support**:
- Viewers render each `.fpg` page at screen DPI (e.g., 96–192 DPI) for display and at print DPI (300 or 600 DPI) for printing.
- Renderers SHOULD use **unhinted outline rasterization** for embedded OpenType/TrueType fonts to maximize cross-platform visual determinism.
- Print output is sent directly to modern driverless printers via **IPP Everywhere + PWG Raster** (PWG 5102.4) or via OS print spoolers (CUPS / Windows Print Spooler).

---

## 13. Conformance Profiles & Resource Safety Limits

### 13.1 Conformance Profiles
Implementations MAY claim conformance to one or more of the following profiles:
- **Folio Core Reader:** Enforces strict ZIP/JSON/integrity checks (Sections 2, 11.1, 13.2), parses `manifest.json`, `semantic.json`, and `index.json`, and supports text extraction or visual rendering of `pages/*.fpg`.
- **Folio Strict Validator:** Enforces all `MUST` / `MUST NOT` / `FORBIDDEN` rules in Sections 2–11, including SHA-256 asset verification, Ed25519 signature verification, `#node`/`#artifact` binding, Unicode NFC text parity, and hidden-text legibility checks.
- **Folio Writer:** Produces canonical JCS JSON, sorted ISO/IEC 21320-1 ZIP archives with uncompressed `mimetype` first, embedded content-addressed assets, valid `index.json`, and catch-all `integrity.json`.
- **Folio Print Renderer:** Implements unhinted outline rasterization, pure SI `mm` scaling, premultiplied working-space Porter-Duff `source-over` compositing, `#layer` filtering, and (when advertising CMYK support) ICC v2/v4 `.cmyk` conversion.

### 13.2 Resource Safety Limits
Conformant readers MUST enforce bounded resource usage to prevent decompression bombs and memory-exhaustion attacks:
- **JSON Nesting Depth:** Maximum `64` levels.
- **Graphics State Stack:** Maximum `64` nested `save`/`restore` frames.
- **Page Dimensions:** `width` and `height` MUST be `> 0.0 mm` and `<= 5000.0 mm` (5 meters).
- **Decompression Safety:** Readers MUST guard against ZIP/Deflate bombs (recommended default limits: `256 MiB` uncompressed per entry, `100:1` compression ratio, unless explicitly overridden by the user).
- **ZIP64:** Permitted only when the archive exceeds `4 GiB` or `65,535` entries.
- **Versioning & Forward Compatibility:** Minor revisions (`1.1`, `1.2`, ...) MUST be strictly additive (optional JSON fields, optional archive files, or new signature algorithms) so v1.0 readers can render and verify `1.x` documents without breaking. Breaking changes (such as new required visual `.fpg` opcodes) require a major version bump (`2.0`).
- **Bit-Rot Model:** Per-entry ZIP CRC-32 and `integrity.json` SHA-256 provide exact corruption detection with page-level blast-radius isolation. Forward error correction / bit-rot repair is intentionally left to the storage or archival layer (e.g., ZFS/Btrfs, replication, or external PAR2 sidecars).

---

## 14. Security & Privacy Considerations

Folio eliminates entire classes of legacy document vulnerabilities (embedded scripts, incremental-update shadow attacks, external network beacons, symlink/path traversal, and unverified visual overlays). Implementers and users should remain aware of the following residual considerations:

1. **Visual Contrast & Occlusion Attacks:** Section 8 blocks invisible alpha (`< 0.05`), microscopic text (`< 0.7 mm`), and off-page/clipped text. However, a malicious writer could still draw `#node` text in the same color as a background fill or paint a later opaque `#artifact` rectangle over `#node` text. High-security AI pipelines SHOULD treat untrusted/unsigned documents as untrusted input and MAY perform rendered-pixel contrast/occlusion auditing.
2. **Mathematical (`math`) Parity Exemption:** Because `math` nodes use `latex` as semantic ground truth without glyph-to-string parity, an untrusted document could embed misleading `latex` alongside different rendered glyphs. Treat `math` nodes from unsigned sources accordingly.
3. **Offline WebAuthn Verification:** Offline verifiers validating `webauthn-es256` verify cryptographic possession of the hardware-backed P-256 key and user presence (`UP`), but cannot independently validate the `origin` / `rpIdHash` policy unless the relying party is known to the verifier.
4. **Passphrase Entropy (`.folio.enc`):** Envelope v1 security depends on passphrase strength alongside Argon2id cost parameters. Writers SHOULD enforce strong passphrases and `argon2_kib >= 65536`, `argon2_passes >= 3`.
5. **Privacy & Metadata:** `manifest.json` (`authors`, `generator`, `created`) and `overlays/*.json` (`author`) may reveal authoring identity. Redaction and anonymization workflows MUST scrub metadata in addition to visual/semantic content.

---

## 15. IANA Considerations

This specification defines two vendor-tree media types for registration with IANA per RFC 6838:

| Field | Folio Archive | Encrypted Folio Envelope |
|---|---|---|
| **Type / Subtype** | `application/vnd.folio+zip` | `application/vnd.folio-encrypted` |
| **File Extension** | `.folio` | `.folio.enc` |
| **Magic Bytes** | ZIP header `50 4B 03 04` at offset `0` with uncompressed `mimetype` = `application/vnd.folio+zip` | ASCII `46 4F 4C 49 4F 45 4E 43` (`"FOLIOENC"`) at offset `0` |
| **Security** | Zero executable code; strict ZIP/JSON/SHA-256 validation required | Authenticated XChaCha20-Poly1305 ciphertext; decrypt only after tag verification |
| **Change Controller** | Folio Working Group | Folio Working Group |

---

## 16. Formal Grammars (ABNF — RFC 5234)

### 16.1 `.fpg` Page Stream Grammar

```abnf
fpg-file      = "#folio-page 1.0" LF *( line LF )
line          = "" / comment / directive / command
comment       = "//" *( %x20-7E / UTF8-nonascii )

directive     = ( "#node" SP id )
              / ( "#artifact" SP artifact-role )
              / ( "#layer" SP id )
artifact-role = "header" / "footer" / "pagenum" / "bg" / "rule" / "watermark"

command       = "save" / "restore" / "begin" / "Z"
              / "do_fill" / "do_fill_eo" / "do_stroke" / "clip"
              / ( "mtx" 6( SP num ) )
              / ( "alpha" SP num )
              / ( ( "fill" / "stroke" ) 4( SP num ) )
              / ( ( "cmyk_fill" / "cmyk_stroke" ) 5( SP num ) )
              / ( "lw" SP num )
              / ( "cap" SP ( "butt" / "round" / "square" ) )
              / ( "join" SP ( "miter" / "round" / "bevel" ) )
              / ( "dash" *( SP num ) )
              / ( ( "M" / "L" ) 2( SP num ) )
              / ( "C" 6( SP num ) )
              / ( "rect" 4( SP num ) )
              / ( "font" SP id SP num )
              / ( "text" SP num SP num SP json-string )
              / ( "glyphs" SP num SP num SP glyph-list SP json-string )
              / ( "img" SP asset-path 4( SP num ) )

glyph-list    = glyph-item *( ";" glyph-item )
glyph-item    = 1*DIGIT ":" num [ "," num ] [ "@" num "," num ]
id            = 1*( ALPHA / DIGIT / "_" / "-" )
num           = [ "-" ] 1*DIGIT [ "." 1*DIGIT ] [ ( "e" / "E" ) [ "+" / "-" ] 1*DIGIT ]
SP            = %x20
LF            = %x0A
```

### 16.2 `forms.json` Formula Expression Grammar

```abnf
expr          = comparison
comparison    = additive [ ws ( "<=" / ">=" / "==" / "!=" / "<" / ">" ) ws additive ]
additive      = mult *( ws ( "+" / "-" ) ws mult )
mult          = unary *( ws ( "*" / "/" ) ws unary )
unary         = [ "-" ws ] primary
primary       = number / func-call / field-ref / ( "(" ws expr ws ")" )
func-call     = func-name "(" ws [ expr *( ws "," ws expr ) ] ws ")"
func-name     = "SUM" / "MIN" / "MAX" / "ROUND" / "IF"
field-ref     = ( ALPHA / "_" ) *( ALPHA / DIGIT / "_" )
ws            = *( %x20 / %x09 )
```

---

## 17. References

### 17.1 Normative References
- **RFC 2119 / RFC 8174:** *Key words for use in RFCs to Indicate Requirement Levels*.
- **ISO/IEC 21320-1:** *Information technology — Document Container File (DCF) — Part 1: Core*.
- **RFC 1951:** *DEFLATE Compressed Data Format Specification version 1.3*.
- **ISO/IEC 21778 / RFC 8259:** *The JavaScript Object Notation (JSON) Data Interchange Format*.
- **RFC 8785:** *JSON Canonicalization Scheme (JCS)*.
- **RFC 4648:** *The Base16, Base32, and Base64 Data Encodings*.
- **RFC 5234:** *Augmented BNF for Syntax Specifications: ABNF*.
- **RFC 5646 (BCP 47):** *Tags for Identifying Languages*.
- **RFC 3339:** *Date and Time on the Internet: Timestamps* (ISO 8601 profile).
- **ISO/IEC 10646 & Unicode UAX #15:** *UTF-8 & Unicode Normalization Forms (NFC)*.
- **ISO/IEC 14496-22:** *OpenType Font Format*.
- **ISO/IEC 15948:** *Portable Network Graphics (PNG)*.
- **ISO/IEC 10918-1:** *JPEG Digital Compression and Coding of Continuous-tone Still Images*.
- **IEC 61966-2-1:** *Default RGB Colour Space — sRGB*.
- **ISO 15076-1:** *Image technology colour management — ICC.1 Profile Format*.
- **ISO/IEC 10118-3:** *Secure Hash Algorithm (SHA-256)*.
- **RFC 8032:** *Edwards-Curve Digital Signature Algorithm (EdDSA — Ed25519)*.
- **RFC 9106:** *Argon2 Memory-Hard Function for Password Hashing and Proof-of-Work Applications (Argon2id)*.
- **`draft-irtf-cfrg-xchacha`:** *XChaCha: eXtended-nonce ChaCha and AEAD_XChaCha20_Poly1305*.
- **W3C WebAuthn:** *Web Authentication: An API for accessing Public Key Credentials*.
- **RFC 9485:** *I-Regexp: An Interoperable Regular Expression Format*.

### 17.2 Informative References
- **ISO 15836:** *Information and documentation — The Dublin Core metadata element set*.
- **RFC 5280:** *Internet X.509 Public Key Infrastructure Certificate and Certificate Revocation List (CRL) Profile*.
- **RFC 3161:** *Internet X.509 Public Key Infrastructure Time-Stamp Protocol (TSP)*.
- **RFC 6960:** *X.509 Internet Public Key Infrastructure Online Certificate Status Protocol (OCSP)*.
- **RFC 6838:** *Media Type Specifications and Registration Procedures*.
- **PWG 5102.4:** *PWG Raster Format (`RaS2`)*.
