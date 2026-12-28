# Folio (`.folio`)

**An ageless, dual-layer, tamper-evident archival document standard.**

Folio is a clean-room replacement for PDF designed for 100-year longevity, zero executable attack surface, pixel-identical printing, and effortless machine/human readability.

## Key Properties
- **Dual-Layer by Mandate:** Every visual mark on a page is bound to a structured UTF-8 semantic tree (`semantic.json`) or explicitly marked decorative (`#artifact`).
- **Strict Archival ZIP Container:** Inspectable with any standard ZIP tool and text editor a century from now (`STORE` / `DEFLATE`, canonical sorted entries, `mimetype` first).
- **Terse, Readable Visual Pages (`.fpg`):** Line-oriented UTF-8 2D vector display lists (~22 opcodes) with top-left SI millimeter (`mm`) coordinates.
- **Zero Executable Code:** No JavaScript, no macros, no external network fetches, no launch actions.
- **Tamper-Evident & AI-Safe:** Canonical SHA-256 `integrity.json`, detached Ed25519/post-quantum-ready signatures, mandatory provenance (`origin`/`generator`), mandatory spatial node index (`index.json`), and semantic-visual parity + visibility rules that block hidden prompt-injection text.
- **Tiny Implementation Footprint:** A complete C11 parser, validator, signer, and 2D rasterizer fits in ~3,000–4,500 LOC (compared to 300k–1.5M+ LOC for PDF engines).

## Specification
Read the full v1.0 draft specification in [SPEC.md](./SPEC.md).

## Building `libfolio` (Zero External Dependencies, Pure C++20)
```bash
make all test
```
This builds:
- `build/libfolio.a` — Static C++20 library (SHA-256, RFC 8259/8785 JCS JSON, RFC 1951 DEFLATE/INFLATE, ISO/IEC 21320-1 strict ZIP, `.fpg` v1.0 parser/serializer/auditor, pluggable `Signer`/`Verifier` with vendored Cure53-audited **Monocypher 4.0.2** RFC 8032 Ed25519, Markdown → `.folio` compiler, 2D software rasterizer with real embedded TrueType/PNG/JPEG rendering + PWG 5102.4 print rasterizer, and Folio v1.0 validator)
- `build/folio` — Reference CLI (`demo`, `build`, `keygen`, `sign`, `validate`, `inspect`, `text`, `md`, `render`, `raster`)
- `build/test_folio` — Conformance & security test suite

### CLI Examples
```bash
./build/folio build SPEC.md spec.folio "Folio Working Group"
./build/folio keygen author.sk author.pk
./build/folio sign spec.folio author.sk "Jane Doe <jane@example.com>" spec-signed.folio
./build/folio validate spec-signed.folio
./build/folio render spec-signed.folio out/page 150
./build/folio raster spec-signed.folio out/print.pwg 300
```

## License
To be decided (open specification).
