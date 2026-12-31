# Folio vs. PDF — Reproducible Agent Extraction Benchmark

Run locally on any Linux/macOS machine with `poppler-utils` (`pdftotext`) installed:

```bash
make all
python3 benchmarks/run_benchmark.py
```

## Measured Results (50 runs, `docs/samples/invoice.folio` vs. its exported vector PDF)

| Metric | Folio (`folio md`) | PDF (`pdftotext`) | PDF (`pdftotext -layout`) |
| --- | --- | --- | --- |
| **File size** | **25.9 KB** | 27.2 KB | 27.2 KB |
| **Median extraction latency** | **3.80 ms** | 9.57 ms | 9.54 ms |
| **Estimated LLM tokens** | **~312 tokens** | ~294 tokens (broken tables) | ~413 tokens (+32% whitespace bloat) |
| **Preserved Markdown table rows** | **11 / 11 (100%)** | 0 / 11 (flattened cells) | 0 / 11 (ASCII spacing) |
| **Semantic headings & JSON DOM** | **100% deterministic** | None | None |
| **SHA-256 + Ed25519 verification** | **3.41 ms (built-in)** | Not supported | Not supported |

### Why this matters for AI agents
With PDF, `pdftotext` destroys table boundaries (flattening every cell onto a separate line), forcing developers to either burn **32%+ extra tokens** on `-layout` whitespace heuristics or pay for slow, non-deterministic OCR / vision-model calls. With `.folio`, the exact structured Markdown and `semantic.json` DOM are read deterministically in **3.8 ms** with **0 OCR** and **0 hallucinated columns**.
