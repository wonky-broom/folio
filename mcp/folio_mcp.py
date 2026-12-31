#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
Minimal Zero-Dependency MCP (Model Context Protocol) Server for Folio (.folio).

Exposes `folio` CLI capabilities over JSON-RPC 2.0 stdio so AI agents (Claude Desktop,
Cursor, Windsurf, local agent frameworks) can read, validate, create, import, and
export .folio documents with zero OCR and 100% deterministic extraction.

Usage:
    python3 mcp/folio_mcp.py

Environment:
    FOLIO_BIN   Optional path to the `folio` binary (defaults to `folio` on PATH
                or `../build/folio` relative to this script).
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

SERVER_INFO = {
    "name": "folio-mcp",
    "version": "1.0.1",
}

TOOLS = [
    {
        "name": "folio_read",
        "description": (
            "Read a .folio document deterministically with zero OCR. Returns clean "
            "Markdown (default) or raw semantic text, plus manifest metadata and "
            "cryptographic integrity status."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Absolute path to the .folio file."},
                "format": {
                    "type": "string",
                    "enum": ["markdown", "text", "inspect"],
                    "default": "markdown",
                    "description": "Extraction mode: markdown (default), plain text, or JSON metadata inspect.",
                },
            },
            "required": ["path"],
        },
    },
    {
        "name": "folio_validate",
        "description": (
            "Cryptographically validate a .folio archive (ISO ZIP structure, SHA-256 "
            "integrity.json, semantic-visual text parity, strict allowlist, and Ed25519 signatures)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Absolute path to the .folio file."},
            },
            "required": ["path"],
        },
    },
    {
        "name": "folio_build_markdown",
        "description": "Compile a Markdown string into a validated, dual-layer archival .folio document.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "markdown": {"type": "string", "description": "Markdown source content."},
                "out_path": {"type": "string", "description": "Output .folio file path."},
                "author": {"type": "string", "default": "AI Agent", "description": "Document author name."},
            },
            "required": ["markdown", "out_path"],
        },
    },
    {
        "name": "folio_import_odt",
        "description": "Convert a LibreOffice / OpenDocument (.odt) file into a validated .folio document.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "odt_path": {"type": "string", "description": "Input .odt file path."},
                "out_path": {"type": "string", "description": "Output .folio file path."},
                "author": {"type": "string", "description": "Optional author override."},
            },
            "required": ["odt_path", "out_path"],
        },
    },
    {
        "name": "folio_export_pdf",
        "description": "Export a .folio document to a native vector PDF (searchable UTF-8 text & clickable links).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "folio_path": {"type": "string", "description": "Input .folio file path."},
                "out_pdf_path": {"type": "string", "description": "Output .pdf file path."},
            },
            "required": ["folio_path", "out_pdf_path"],
        },
    },
]


def find_folio_bin() -> str:
    env_bin = os.environ.get("FOLIO_BIN")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    local_bin = Path(__file__).resolve().parent.parent / "build" / "folio"
    if local_bin.is_file():
        return str(local_bin)
    found = shutil.which("folio")
    if found:
        return found
    raise FileNotFoundError(
        "Could not locate `folio` binary. Build with `make all` or set FOLIO_BIN."
    )


def run_folio(args: list[str]) -> tuple[int, str, str]:
    exe = find_folio_bin()
    proc = subprocess.run([exe, *args], capture_output=True, text=True, check=False)
    return proc.returncode, proc.stdout, proc.stderr


def call_tool(name: str, arguments: dict[str, Any]) -> dict[str, Any]:
    try:
        if name == "folio_read":
            path = str(arguments["path"])
            fmt = str(arguments.get("format", "markdown"))
            if fmt == "inspect":
                rc, out, err = run_folio(["inspect", "--json", path])
            elif fmt == "text":
                rc, out, err = run_folio(["text", path])
            else:
                rc, out, err = run_folio(["md", path])
            if rc != 0:
                return {"isError": True, "content": [{"type": "text", "text": err.strip() or out.strip()}]}
            return {"content": [{"type": "text", "text": out}]}

        if name == "folio_validate":
            path = str(arguments["path"])
            rc, out, err = run_folio(["validate", "--json", path])
            text = out.strip() or err.strip()
            return {"isError": rc != 0, "content": [{"type": "text", "text": text}]}

        if name == "folio_build_markdown":
            md = str(arguments["markdown"])
            out_path = str(arguments["out_path"])
            author = str(arguments.get("author", "AI Agent"))
            with tempfile.NamedTemporaryFile("w", suffix=".md", delete=False, encoding="utf-8") as tf:
                tf.write(md)
                tmp_md = tf.name
            try:
                rc, out, err = run_folio(["build", tmp_md, out_path, author])
            finally:
                try:
                    os.unlink(tmp_md)
                except OSError:
                    pass
            if rc != 0:
                return {"isError": True, "content": [{"type": "text", "text": err.strip() or out.strip()}]}
            return {"content": [{"type": "text", "text": out.strip() or f"Built {out_path}"}]}

        if name == "folio_import_odt":
            args = ["import", str(arguments["odt_path"]), str(arguments["out_path"])]
            if arguments.get("author"):
                args.append(str(arguments["author"]))
            rc, out, err = run_folio(args)
            if rc != 0:
                return {"isError": True, "content": [{"type": "text", "text": err.strip() or out.strip()}]}
            return {"content": [{"type": "text", "text": out.strip() or f"Imported {arguments['out_path']}"}]}

        if name == "folio_export_pdf":
            rc, out, err = run_folio(["pdf", str(arguments["folio_path"]), str(arguments["out_pdf_path"])])
            if rc != 0:
                return {"isError": True, "content": [{"type": "text", "text": err.strip() or out.strip()}]}
            return {"content": [{"type": "text", "text": out.strip() or f"Exported {arguments['out_pdf_path']}"}]}

        return {"isError": True, "content": [{"type": "text", "text": f"Unknown tool: {name}"}]}
    except Exception as exc:
        return {"isError": True, "content": [{"type": "text", "text": f"Tool error: {exc}"}]}


def handle_message(msg: dict[str, Any]) -> dict[str, Any] | None:
    method = msg.get("method")
    req_id = msg.get("id")
    params = msg.get("params") or {}

    if method == "notifications/initialized":
        return None
    if method == "initialize":
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "protocolVersion": "2024-11-05",
                "capabilities": {"tools": {}},
                "serverInfo": SERVER_INFO,
            },
        }
    if method == "tools/list":
        return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}
    if method == "tools/call":
        res = call_tool(str(params.get("name", "")), params.get("arguments") or {})
        return {"jsonrpc": "2.0", "id": req_id, "result": res}
    if req_id is not None:
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        }
    return None


def main() -> int:
    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue
        resp = handle_message(msg)
        if resp is not None:
            sys.stdout.write(json.dumps(resp) + "\n")
            sys.stdout.flush()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
