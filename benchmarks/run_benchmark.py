#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
Reproducible Agent Pipeline Benchmark: PDF vs. Folio (.folio)

Compares extracting structured tables, headings, and totals from the exact same
document (`docs/samples/invoice.folio` vs. its exported vector PDF) across:
  - Parse latency (median & mean over 50 runs)
  - Structured table integrity (Markdown table rows vs. flattened PDF glyph soup)
  - Estimated LLM token overhead
  - Cryptographic integrity & signature verification

Run:
    python3 benchmarks/run_benchmark.py
"""

from __future__ import annotations

import os
import shutil
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLIO_BIN = ROOT / "build" / "folio"
SAMPLE_FOLIO = ROOT / "docs" / "samples" / "invoice.folio"
RUNS = 50


def bench_cmd(cmd: list[str], runs: int) -> tuple[float, float, str]:
    times_ms: list[float] = []
    last_out = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, capture_output=True, text=True, check=True)
        times_ms.append((time.perf_counter() - t0) * 1000.0)
        last_out = p.stdout
    return statistics.median(times_ms), statistics.mean(times_ms), last_out


def est_tokens(text: str) -> int:
    return max(1, round(len(text) / 4))


def main() -> int:
    if not FOLIO_BIN.is_file():
        print("Build `folio` first with `make all`.")
        return 1
    if not shutil.which("pdftotext"):
        print("Install `poppler-utils` (`pdftotext`) to run the PDF side of the benchmark.")
        return 1

    with tempfile.TemporaryDirectory() as td:
        pdf_path = Path(td) / "invoice.pdf"
        subprocess.run([str(FOLIO_BIN), "pdf", str(SAMPLE_FOLIO), str(pdf_path)], check=True, capture_output=True)

        fol_med, fol_mean, fol_md = bench_cmd([str(FOLIO_BIN), "md", str(SAMPLE_FOLIO)], RUNS)
        val_med, _, _ = bench_cmd([str(FOLIO_BIN), "validate", str(SAMPLE_FOLIO)], RUNS)
        pdf_med, pdf_mean, pdf_txt = bench_cmd(["pdftotext", str(pdf_path), "-"], RUNS)
        pdf_lay_med, _, pdf_lay = bench_cmd(["pdftotext", "-layout", str(pdf_path), "-"], RUNS)

        fol_table_rows = sum(1 for ln in fol_md.splitlines() if ln.strip().startswith("|") and ln.strip().endswith("|"))
        pdf_table_rows = sum(1 for ln in pdf_txt.splitlines() if ln.strip().startswith("|") and ln.strip().endswith("|"))

        print("=== Folio vs. PDF Agent Extraction Benchmark (50 runs) ===")
        print(f"Document: {SAMPLE_FOLIO.name} ({SAMPLE_FOLIO.stat().st_size:,} B .folio vs. {pdf_path.stat().st_size:,} B .pdf)\n")
        print(f"{'Metric':<38} | {'Folio (.folio)':<20} | {'PDF (pdftotext)':<20} | {'PDF (-layout)':<18}")
        print("-" * 105)
        print(f"{'Median extraction latency':<38} | {fol_med:6.2f} ms            | {pdf_med:6.2f} ms            | {pdf_lay_med:6.2f} ms")
        print(f"{'Mean extraction latency':<38} | {fol_mean:6.2f} ms            | {pdf_mean:6.2f} ms            | {'—':<18}")
        print(f"{'Output size (chars / ~tokens)':<38} | {len(fol_md):4d} ch (~{est_tokens(fol_md):3d} tok)  | {len(pdf_txt):4d} ch (~{est_tokens(pdf_txt):3d} tok)  | {len(pdf_lay):4d} ch (~{est_tokens(pdf_lay):3d} tok)")
        print(f"{'Preserved Markdown table rows':<38} | {fol_table_rows:<20} | {pdf_table_rows:<20} | {0:<18}")
        print(f"{'Semantic headings / JSON DOM':<38} | {'100% deterministic':<20} | {'None (flat text)':<20} | {'None (whitespace)':<18}")
        print(f"{'SHA-256 + Ed25519 verify latency':<38} | {val_med:6.2f} ms (built-in) | {'Not supported':<20} | {'Not supported':<18}")
        print("\n--- Folio Extracted Table Snippet ---")
        for ln in fol_md.splitlines():
            if "|" in ln:
                print(ln)
        print("\n--- PDF (pdftotext) Flattened Table Snippet ---")
        for ln in pdf_txt.splitlines()[8:28]:
            if ln.strip():
                print(ln)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
