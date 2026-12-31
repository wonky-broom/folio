# Folio v1.0 Golden Conformance Fixtures

This directory contains canonical test fixtures for anyone implementing a Folio v1.0 reader, writer, or validator (in Rust, Go, TypeScript, Python, Swift, C++, etc.).

## Valid Fixtures (`valid/`)
Conformant readers **MUST** accept and validate every file below with 0 errors:

| File | Coverage |
| --- | --- |
| `01_minimal.folio` | Minimal valid Folio v1.0 archive (`mimetype`, `manifest.json`, `semantic.json`, `index.json`, `pages/0001.fpg`, `integrity.json`, embedded subset font). |
| `02_tables_and_code.folio` | Multi-section document with proportional tables, lists, and fenced code blocks. |
| `03_signed_ed25519.folio` | Valid Ed25519-signed commercial invoice (`signatures/*.sig.json` over `integrity.json`). |
| `04_encrypted_passphrase.folio.enc` | Encrypted `.folio.enc` Binary Envelope v1 (Argon2id + XChaCha20-Poly1305). Passphrase: `folio-test`. |

## Invalid Fixtures (`invalid/`)
Conformant strict validators **MUST** reject every file below:

| File | Expected Failure |
| --- | --- |
| `01_tampered_integrity.folio` | `semantic.json` modified after sealing — SHA-256 mismatch against `integrity.json`. |
| `02_parity_mismatch.folio` | Visual text in `pages/0001.fpg` altered (with recomputed SHA-256) so rendered text disagrees with `semantic.json`. |
| `03_unknown_archive_entry.folio` | Disallowed `payload.exe` smuggled into the ZIP archive (violates strict archive allowlist). |
| `04_broken_signature.folio` | Corrupted Ed25519 signature bytes in `signatures/*.sig.json`. |
| `05_missing_manifest.folio` | Required `manifest.json` missing from archive. |
