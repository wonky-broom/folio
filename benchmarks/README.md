# Folio vs. PDF — Multi-Scenario Agent Benchmark

Reproducible benchmark across **11 real-world document types** (invoices, landscape financial exports, 2-column legal contracts, forms, technical specs, medical discharge summaries, academic papers, and resumes).

```bash
make all
python3 benchmarks/generate_samples.py
python3 benchmarks/run_benchmark.py
```

## Headline Results (25 runs per document)

- **Average extraction speedup:** **1.76× faster** than `pdftotext` (`folio md` vs. Poppler).
- **Structured table preservation:** **131 / 131 Markdown table rows (100%)** preserved in Folio vs. **0** in `pdftotext`.
- **Token efficiency:** **19.4% fewer tokens** than `pdftotext -layout` (no whitespace padding bloat).
- **Built-in cryptographic verification:** Full SHA-256 + Ed25519 + semantic-visual parity check in ~3–7 ms.

## Full 11-Scenario Results

| Document | Category | `.folio` | `.pdf` | `folio md` | `pdftotext` | `folio validate` | Folio Tokens | `pdftotext -layout` Tokens | Table Rows (Folio vs PDF) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| [arXiv 2-Col Research Paper (LaTeX Math)](../docs/samples/arxiv_research_paper.folio) | Engineering & STEM | 46.1 KB | 50.2 KB | **7.40 ms** | 11.85 ms | 5.63 ms | 728 | 1199 | **0** vs 0 |
| [CAD Site Floorplan (#layer + 1:100)](../docs/samples/floorplan_layers.folio) | Engineering & STEM | 23.6 KB | 26.3 KB | **4.45 ms** | 10.30 ms | 3.58 ms | 120 | 434 | **0** vs 0 |
| [IoT Gateway Technical Spec](../docs/samples/technical_spec.folio) | Engineering & STEM | 29.9 KB | 32.2 KB | **5.48 ms** | 11.16 ms | 4.56 ms | 384 | 545 | **14** vs 0 |
| [Folio v1.0 Full Specification](../docs/samples/spec.folio) | Engineering & STEM | 114.1 KB | 115.4 KB | **29.10 ms** | 36.24 ms | 22.64 ms | 7798 | 8819 | **17** vs 0 |
| [Commercial Tax Invoice (Signed)](../docs/samples/invoice.folio) | Business & Finance | 22.4 KB | 22.7 KB | **4.75 ms** | 11.20 ms | 4.25 ms | 313 | 413 | **11** vs 0 |
| [9-Column Procurement Invoice](../docs/samples/invoice_landscape.folio) | Business & Finance | 25.7 KB | 25.5 KB | **7.54 ms** | 11.67 ms | 6.48 ms | 336 | 484 | **9** vs 0 |
| [FY26 Consolidated P&L Export](../docs/samples/financial_export.folio) | Business & Finance | 27.2 KB | 27.2 KB | **8.27 ms** | 11.65 ms | 6.77 ms | 371 | 567 | **11** vs 0 |
| [Q4 Expense Report + CSV + Chart](../docs/samples/expense_report_dataset.folio) | Business & Finance | 28.6 KB | 30.5 KB | **5.32 ms** | 10.81 ms | 4.26 ms | 286 | 562 | **9** vs 0 |
| [Signed Company Operations Memo](../docs/samples/company_memo.folio) | Business & Finance | 23.2 KB | 24.8 KB | **4.43 ms** | 10.65 ms | 3.96 ms | 316 | 360 | **5** vs 0 |
| [3-Party Witnessed Compliance Binder](../docs/samples/witnessed_binder_pack.folio) | Legal, Forms & Security | 78.9 KB | 34.3 KB | **6.00 ms** | 10.47 ms | 5.99 ms | 324 | 326 | **0** vs 0 |
| [Master Services Agreement](../docs/samples/service_contract.folio) | Legal, Forms & Security | 25.5 KB | 26.0 KB | **5.09 ms** | 11.61 ms | 4.35 ms | 613 | 748 | **9** vs 0 |
| [Interactive Order Form (Ready to Fill & Sign)](../docs/samples/calculated_order_form.folio) | Legal, Forms & Security | 67.6 KB | 69.7 KB | **10.21 ms** | 7.92 ms | 5.99 ms | 186 | 210 | **0** vs 0 |
| [Completed & Signed Order Form (Bound Ink)](../docs/samples/calculated_order_form_completed.folio) | Legal, Forms & Security | 22.8 KB | 24.6 KB | **2.90 ms** | 7.70 ms | 2.77 ms | 175 | 216 | **0** vs 0 |
| [Client Safety & Onboarding Form](../docs/samples/intake_form.folio) | Legal, Forms & Security | 27.3 KB | 29.4 KB | **3.45 ms** | 7.53 ms | 2.83 ms | 352 | 451 | **15** vs 0 |
| [Surgically Redacted Incident Report](../docs/samples/redacted_incident_report.folio) | Legal, Forms & Security | 22.3 KB | 24.7 KB | **2.74 ms** | 7.13 ms | 2.31 ms | 209 | 256 | **6** vs 0 |
| [Print, Color & Font Test Sheet](../docs/samples/print_test_page.folio) | Print & Design | 31.1 KB | 35.2 KB | **3.52 ms** | 7.37 ms | 2.84 ms | 222 | 240 | **0** vs 0 |
| [DL Print Brochure (Double-Sided)](../docs/samples/print_shop_brochure_dl.folio) | Print & Design | 31.0 KB | 43.7 KB | **3.02 ms** | 7.39 ms | 2.53 ms | 208 | 206 | **0** vs 0 |
| [A5 Promotional Print Flyer](../docs/samples/promo_flyer_a5.folio) | Print & Design | 30.2 KB | 39.4 KB | **2.87 ms** | 7.06 ms | 2.37 ms | 121 | 132 | **0** vs 0 |
| [Pretty Markdown Guide (No HTML)](../docs/samples/markdown_guide.folio) | Markdown & Personal | 25.4 KB | 27.7 KB | **3.15 ms** | 7.33 ms | 2.64 ms | 337 | 397 | **6** vs 0 |
| [Patient Discharge Summary](../docs/samples/medical_summary.folio) | Markdown & Personal | 24.3 KB | 25.8 KB | **3.16 ms** | 7.37 ms | 2.65 ms | 376 | 560 | **13** vs 0 |
| [Systems Engineer Resume / CV](../docs/samples/resume_cv.folio) | Markdown & Personal | 21.6 KB | 22.7 KB | **2.86 ms** | 7.27 ms | 2.34 ms | 380 | 442 | **6** vs 0 |
