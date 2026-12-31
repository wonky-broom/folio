# Folio vs. PDF — Multi-Scenario Agent Benchmark

Reproducible benchmark across **11 real-world document types** (invoices, landscape financial exports, 2-column legal contracts, forms, technical specs, medical discharge summaries, academic papers, and resumes).

```bash
make all
python3 benchmarks/generate_samples.py
python3 benchmarks/run_benchmark.py
```

## Headline Results (25 runs per document)

- **Average extraction speedup:** **1.91× faster** than `pdftotext` (`folio md` vs. Poppler).
- **Structured table preservation:** **117 / 117 Markdown table rows (100%)** preserved in Folio vs. **0** in `pdftotext`.
- **Token efficiency:** **16.2% fewer tokens** than `pdftotext -layout` (no whitespace padding bloat).
- **Built-in cryptographic verification:** Full SHA-256 + Ed25519 + semantic-visual parity check in ~3–7 ms.

## Full 11-Scenario Results

| Document | Category | `.folio` | `.pdf` | `folio md` | `pdftotext` | `folio validate` | Folio Tokens | `pdftotext -layout` Tokens | Table Rows (Folio vs PDF) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| [Commercial Tax Invoice (Signed)](../docs/samples/invoice.folio) | Business | 25.3 KB | 26.6 KB | **3.84 ms** | 9.49 ms | 3.39 ms | 312 | 413 | **11** vs 0 |
| [9-Column Procurement Invoice](../docs/samples/invoice_landscape.folio) | Business | 26.2 KB | 26.0 KB | **5.86 ms** | 10.27 ms | 5.14 ms | 336 | 484 | **9** vs 0 |
| [FY26 Consolidated P&L Export](../docs/samples/financial_export.folio) | Business | 27.2 KB | 27.2 KB | **6.51 ms** | 10.47 ms | 5.45 ms | 371 | 567 | **11** vs 0 |
| [Master Services Agreement](../docs/samples/service_contract.folio) | Legal & Forms | 25.5 KB | 26.1 KB | **4.16 ms** | 10.23 ms | 3.59 ms | 614 | 748 | **9** vs 0 |
| [Client Safety & Onboarding Form](../docs/samples/intake_form.folio) | Legal & Forms | 27.4 KB | 29.5 KB | **4.15 ms** | 9.57 ms | 3.33 ms | 354 | 453 | **15** vs 0 |
| [Quarterly Compliance Audit Report](../docs/samples/report.folio) | Operations | 25.5 KB | 27.6 KB | **3.84 ms** | 9.55 ms | 3.19 ms | 340 | 416 | **6** vs 0 |
| [IoT Gateway Technical Spec](../docs/samples/technical_spec.folio) | Engineering | 29.9 KB | 32.2 KB | **4.38 ms** | 9.78 ms | 3.62 ms | 384 | 545 | **14** vs 0 |
| [LLM Document Research Paper](../docs/samples/academic_paper.folio) | Engineering | 25.7 KB | 27.5 KB | **3.82 ms** | 9.82 ms | 3.19 ms | 438 | 524 | **6** vs 0 |
| [Patient Discharge Summary](../docs/samples/medical_summary.folio) | Individuals | 24.2 KB | 25.6 KB | **3.79 ms** | 9.65 ms | 3.14 ms | 377 | 561 | **13** vs 0 |
| [Systems Engineer Resume / CV](../docs/samples/resume_cv.folio) | Individuals | 21.3 KB | 22.3 KB | **3.36 ms** | 9.79 ms | 2.90 ms | 382 | 444 | **6** vs 0 |
| [Folio v1.0 Full Specification](../docs/samples/spec.folio) | Engineering | 114.1 KB | 115.4 KB | **24.39 ms** | 31.68 ms | 19.28 ms | 7798 | 8819 | **17** vs 0 |
