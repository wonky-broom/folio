# Folio vs. PDF — Multi-Scenario Agent Benchmark

Reproducible benchmark across **11 real-world document types** (invoices, landscape financial exports, 2-column legal contracts, forms, technical specs, medical discharge summaries, academic papers, and resumes).

```bash
make all
python3 benchmarks/generate_samples.py
python3 benchmarks/run_benchmark.py
```

## Headline Results (25 runs per document)

- **Average extraction speedup:** **2.06× faster** than `pdftotext` (`folio md` vs. Poppler).
- **Structured table preservation:** **137 / 137 Markdown table rows (100%)** preserved in Folio vs. **0** in `pdftotext`.
- **Token efficiency:** **16.9% fewer tokens** than `pdftotext -layout` (no whitespace padding bloat).
- **Built-in cryptographic verification:** Full SHA-256 + Ed25519 + semantic-visual parity check in ~3–7 ms.

## Full 11-Scenario Results

| Document | Category | `.folio` | `.pdf` | `folio md` | `pdftotext` | `folio validate` | Folio Tokens | `pdftotext -layout` Tokens | Table Rows (Folio vs PDF) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| [Commercial Tax Invoice (Signed)](../docs/samples/invoice.folio) | Business | 25.3 KB | 26.6 KB | **3.74 ms** | 9.45 ms | 3.38 ms | 312 | 413 | **11** vs 0 |
| [9-Column Procurement Invoice](../docs/samples/invoice_landscape.folio) | Business | 26.2 KB | 26.0 KB | **6.00 ms** | 10.33 ms | 5.16 ms | 336 | 484 | **9** vs 0 |
| [FY26 Consolidated P&L Export](../docs/samples/financial_export.folio) | Business | 27.2 KB | 27.2 KB | **6.71 ms** | 10.53 ms | 5.51 ms | 371 | 567 | **11** vs 0 |
| [Q4 Expense Report + CSV + Chart](../docs/samples/expense_report_dataset.folio) | Business | 28.6 KB | 30.5 KB | **4.26 ms** | 9.61 ms | 3.46 ms | 286 | 562 | **9** vs 0 |
| [Signed Company Operations Memo](../docs/samples/company_memo.folio) | Business | 23.2 KB | 24.8 KB | **3.44 ms** | 9.30 ms | 3.14 ms | 316 | 360 | **5** vs 0 |
| [Master Services Agreement](../docs/samples/service_contract.folio) | Legal & Forms | 25.5 KB | 26.1 KB | **4.16 ms** | 10.22 ms | 3.56 ms | 614 | 748 | **9** vs 0 |
| [Client Safety & Onboarding Form](../docs/samples/intake_form.folio) | Legal & Forms | 27.4 KB | 29.5 KB | **4.03 ms** | 9.64 ms | 3.37 ms | 354 | 453 | **15** vs 0 |
| [Quarterly Compliance Audit Report](../docs/samples/report.folio) | Operations | 25.5 KB | 27.6 KB | **3.84 ms** | 9.55 ms | 3.17 ms | 340 | 416 | **6** vs 0 |
| [Print, Color & Font Test Sheet](../docs/samples/print_test_page.folio) | Print & Design | 31.1 KB | 35.2 KB | **4.13 ms** | 9.34 ms | 3.39 ms | 222 | 240 | **0** vs 0 |
| [DL Print Brochure (Double-Sided)](../docs/samples/print_shop_brochure_dl.folio) | Print & Design | 31.1 KB | 43.9 KB | **3.66 ms** | 9.39 ms | 3.08 ms | 208 | 206 | **0** vs 0 |
| [A5 Promotional Print Flyer](../docs/samples/promo_flyer_a5.folio) | Print & Design | 30.2 KB | 39.4 KB | **3.45 ms** | 8.93 ms | 2.96 ms | 121 | 132 | **0** vs 0 |
| [Pretty Markdown Guide (No HTML)](../docs/samples/markdown_guide.folio) | Markdown & Docs | 25.4 KB | 27.7 KB | **3.73 ms** | 10.22 ms | 3.00 ms | 337 | 397 | **6** vs 0 |
| [IoT Gateway Technical Spec](../docs/samples/technical_spec.folio) | Engineering | 29.9 KB | 32.2 KB | **4.37 ms** | 10.08 ms | 3.67 ms | 384 | 545 | **14** vs 0 |
| [LLM Document Research Paper](../docs/samples/academic_paper.folio) | Engineering | 25.7 KB | 27.5 KB | **3.77 ms** | 9.78 ms | 3.19 ms | 438 | 524 | **6** vs 0 |
| [Patient Discharge Summary](../docs/samples/medical_summary.folio) | Individuals | 24.2 KB | 25.6 KB | **3.83 ms** | 10.07 ms | 3.18 ms | 377 | 561 | **13** vs 0 |
| [Systems Engineer Resume / CV](../docs/samples/resume_cv.folio) | Individuals | 21.3 KB | 22.3 KB | **3.70 ms** | 9.63 ms | 2.95 ms | 382 | 444 | **6** vs 0 |
| [Folio v1.0 Full Specification](../docs/samples/spec.folio) | Engineering | 114.1 KB | 115.4 KB | **24.00 ms** | 31.07 ms | 19.43 ms | 7798 | 8819 | **17** vs 0 |
