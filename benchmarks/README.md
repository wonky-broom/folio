# Folio vs. PDF — Multi-Scenario Agent Benchmark

Reproducible benchmark across **11 real-world document types** (invoices, landscape financial exports, 2-column legal contracts, forms, technical specs, medical discharge summaries, academic papers, and resumes).

```bash
make all
python3 benchmarks/generate_samples.py
python3 benchmarks/run_benchmark.py
```

## Headline Results (25 runs per document)

- **Average extraction speedup:** **1.84× faster** than `pdftotext` (`folio md` vs. Poppler).
- **Structured table preservation:** **131 / 131 Markdown table rows (100%)** preserved in Folio vs. **0** in `pdftotext`.
- **Token efficiency:** **19.4% fewer tokens** than `pdftotext -layout` (no whitespace padding bloat).
- **Built-in cryptographic verification:** Full SHA-256 + Ed25519 + semantic-visual parity check in ~3–7 ms.

## Full 11-Scenario Results

| Document | Category | `.folio` | `.pdf` | `folio md` | `pdftotext` | `folio validate` | Folio Tokens | `pdftotext -layout` Tokens | Table Rows (Folio vs PDF) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| [arXiv 2-Col Research Paper (LaTeX Math)](../docs/samples/arxiv_research_paper.folio) | Engineering & STEM | 46.5 KB | 50.6 KB | **7.30 ms** | 12.03 ms | 5.58 ms | 739 | 1207 | **0** vs 0 |
| [CAD Site Floorplan (#layer + 1:100)](../docs/samples/floorplan_layers.folio) | Engineering & STEM | 23.6 KB | 26.3 KB | **4.34 ms** | 10.30 ms | 3.59 ms | 120 | 434 | **0** vs 0 |
| [IoT Gateway Technical Spec](../docs/samples/technical_spec.folio) | Engineering & STEM | 29.9 KB | 32.2 KB | **5.54 ms** | 11.10 ms | 4.61 ms | 384 | 545 | **14** vs 0 |
| [Folio v1.0 Full Specification](../docs/samples/spec.folio) | Engineering & STEM | 114.1 KB | 115.4 KB | **30.35 ms** | 36.55 ms | 23.06 ms | 7798 | 8819 | **17** vs 0 |
| [Commercial Tax Invoice (Signed)](../docs/samples/invoice.folio) | Business & Finance | 25.3 KB | 26.6 KB | **5.01 ms** | 11.40 ms | 4.76 ms | 312 | 413 | **11** vs 0 |
| [9-Column Procurement Invoice](../docs/samples/invoice_landscape.folio) | Business & Finance | 26.2 KB | 26.0 KB | **7.87 ms** | 11.90 ms | 6.60 ms | 336 | 484 | **9** vs 0 |
| [FY26 Consolidated P&L Export](../docs/samples/financial_export.folio) | Business & Finance | 27.2 KB | 27.2 KB | **8.30 ms** | 10.39 ms | 6.98 ms | 371 | 567 | **11** vs 0 |
| [Q4 Expense Report + CSV + Chart](../docs/samples/expense_report_dataset.folio) | Business & Finance | 28.6 KB | 30.5 KB | **3.75 ms** | 7.70 ms | 3.00 ms | 286 | 562 | **9** vs 0 |
| [Signed Company Operations Memo](../docs/samples/company_memo.folio) | Business & Finance | 23.2 KB | 24.8 KB | **2.95 ms** | 7.41 ms | 2.61 ms | 316 | 360 | **5** vs 0 |
| [3-Party Witnessed Compliance Binder](../docs/samples/witnessed_binder_pack.folio) | Legal, Forms & Security | 82.1 KB | 34.7 KB | **3.97 ms** | 7.32 ms | 4.04 ms | 324 | 327 | **0** vs 0 |
| [Master Services Agreement](../docs/samples/service_contract.folio) | Legal, Forms & Security | 25.5 KB | 26.1 KB | **3.51 ms** | 8.12 ms | 3.04 ms | 614 | 748 | **9** vs 0 |
| [Interactive Order Form (Ready to Fill & Sign)](../docs/samples/calculated_order_form.folio) | Legal, Forms & Security | 21.2 KB | 23.3 KB | **2.72 ms** | 7.13 ms | 2.28 ms | 186 | 210 | **0** vs 0 |
| [Completed & Signed Order Form (Bound Ink)](../docs/samples/calculated_order_form_completed.folio) | Legal, Forms & Security | 22.8 KB | 24.6 KB | **2.79 ms** | 7.23 ms | 2.67 ms | 175 | 216 | **0** vs 0 |
| [Client Safety & Onboarding Form](../docs/samples/intake_form.folio) | Legal, Forms & Security | 27.4 KB | 29.5 KB | **3.38 ms** | 7.62 ms | 2.81 ms | 354 | 453 | **15** vs 0 |
| [Surgically Redacted Incident Report](../docs/samples/redacted_incident_report.folio) | Legal, Forms & Security | 22.3 KB | 24.7 KB | **2.86 ms** | 7.18 ms | 2.29 ms | 209 | 256 | **6** vs 0 |
| [Print, Color & Font Test Sheet](../docs/samples/print_test_page.folio) | Print & Design | 31.1 KB | 35.2 KB | **3.65 ms** | 7.64 ms | 2.93 ms | 222 | 240 | **0** vs 0 |
| [DL Print Brochure (Double-Sided)](../docs/samples/print_shop_brochure_dl.folio) | Print & Design | 31.1 KB | 43.9 KB | **3.31 ms** | 7.90 ms | 2.85 ms | 208 | 206 | **0** vs 0 |
| [A5 Promotional Print Flyer](../docs/samples/promo_flyer_a5.folio) | Print & Design | 30.2 KB | 39.4 KB | **2.86 ms** | 7.11 ms | 2.41 ms | 121 | 132 | **0** vs 0 |
| [Pretty Markdown Guide (No HTML)](../docs/samples/markdown_guide.folio) | Markdown & Personal | 25.4 KB | 27.7 KB | **3.12 ms** | 7.47 ms | 2.61 ms | 337 | 397 | **6** vs 0 |
| [Patient Discharge Summary](../docs/samples/medical_summary.folio) | Markdown & Personal | 24.2 KB | 25.6 KB | **3.14 ms** | 7.57 ms | 2.68 ms | 377 | 561 | **13** vs 0 |
| [Systems Engineer Resume / CV](../docs/samples/resume_cv.folio) | Markdown & Personal | 21.3 KB | 22.3 KB | **2.83 ms** | 7.42 ms | 2.35 ms | 382 | 444 | **6** vs 0 |
