# Scope of the Folio Document Standard

This `Scope.md` file defines the **Scope** for the Folio Working Group under Section 9.13 of the [Community Specification License 1.0](./SPEC-LICENSE.md).

## In Scope
The Scope of the Folio Document Standard (`SPEC.md` and `schemas/`) covers the specification of:
1. **Container format:** The strict ISO/IEC 21320-1 archival ZIP profile for `.folio` documents (`application/vnd.folio+zip`).
2. **Metadata & structure:** The canonical RFC 8785 JSON schemas for `manifest.json`, `semantic.json`, `index.json`, `forms.json`, `overlays/*.json`, `integrity.json`, and `signatures/*.sig.json`.
3. **Visual page streams:** The `.fpg` fixed-layout page display list grammar, graphics state, compositing model, typography (`text`/`glyphs`), and semantic-visual parity rules.
4. **Embedded assets:** The content-addressed asset allowlist (`assets/sha256/`) for OpenType/TrueType fonts, PNG, JPEG, lossless `.cmyk` rasters, and ICC profiles.
5. **Cryptographic integrity, signing & confidentiality:** Catch-all SHA-256 integrity manifests, detached Ed25519 and WebAuthn ES256 signatures, bound visual signature appearances, and the `.folio.enc` authenticated encryption envelope (`application/vnd.folio-encrypted`).

## Out of Scope
The following are explicitly **out of scope** and not covered by Necessary Claims under the Community Specification License:
- Authoring applications, GUI editors, word processors, or document-management servers.
- Font rasterization algorithms, OpenType shaping engines, or image codec implementations (PNG/JPEG/DEFLATE/ICC CMS).
- Underlying cryptographic primitive implementations (SHA-256, Ed25519, ECDSA P-256, Argon2id, XChaCha20-Poly1305) or WebAuthn authenticator hardware.
- Printer firmware, OS print spoolers, or network transport protocols.
