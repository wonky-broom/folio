# Folio MCP Server (`folio_mcp.py`)

A zero-dependency Python 3 (stdlib-only) **Model Context Protocol (MCP)** server that gives any AI agent deterministic, zero-OCR access to `.folio` documents.

## Exposed Tools
- `folio_read` — Extract clean Markdown, plain text, or JSON metadata from a `.folio` file.
- `folio_validate` — Verify ZIP structure, SHA-256 `integrity.json`, semantic-visual parity, archive allowlist, and Ed25519 signatures.
- `folio_build_markdown` — Compile Markdown directly into a validated dual-layer `.folio` archive.
- `folio_import_odt` — Convert `.odt` documents into validated `.folio` archives.
- `folio_export_pdf` — Export `.folio` documents to native vector PDFs (searchable UTF-8 text & clickable links) for human/legacy delivery.

## Quick Setup (Claude Desktop / Cursor / Windsurf)

Add to your MCP config JSON (no `pip install` required):

```json
{
  "mcpServers": {
    "folio": {
      "command": "python3",
      "args": ["/path/to/folio/mcp/folio_mcp.py"]
    }
  }
}
```

*(Ensure `folio` is installed via the `.deb` package or built locally with `make all`, or set `FOLIO_BIN` in `env`.)*
