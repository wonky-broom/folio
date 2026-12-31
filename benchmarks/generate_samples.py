#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
Generate 10 diverse, 100% synthetic public sample documents in `docs/samples/`
as both validated `.folio` archives and native vector `.pdf` exports.

Covers Individuals, Businesses, Legal/Forms, Engineering, and AI Agents:
  1. invoice            - Ed25519-signed commercial tax invoice (portrait)
  2. invoice_landscape  - 9-column enterprise procurement invoice (landscape 297x210mm via ODT)
  3. service_contract   - Multi-page service agreement with 2-column T&Cs (via ODT, signed)
  4. intake_form        - Structured client intake & safety compliance form
  5. compliance_report  - Multi-facility audit & compliance report
  6. technical_spec     - Protocol & API engineering specification
  7. financial_export   - 12-month / quarterly P&L financial statement (landscape 297x210mm via ODT)
  8. medical_summary    - Patient discharge & medication schedule summary
  9. academic_paper     - Research paper with benchmark tables & experiment log
 10. resume_cv          - Structured personal resume / CV for ATS & recruiting agents
"""

from __future__ import annotations

import json
import subprocess
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLIO_BIN = ROOT / "build" / "folio"
OUT_DIR = ROOT / "docs" / "samples"


def run(cmd: list[str]) -> None:
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"Command failed ({p.returncode}): {' '.join(cmd)}\n{p.stdout}\n{p.stderr}")


def build_minimal_odt(odt_path: Path, title: str, styles_xml: str, content_xml: str) -> None:
    meta_xml = f"""<?xml version="1.0" encoding="UTF-8"?>
<office:document-meta xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:dc="http://purl.org/dc/elements/1.1/">
  <office:meta><dc:title>{title}</dc:title><dc:creator>Folio Sample Generator</dc:creator></office:meta>
</office:document-meta>"""
    with zipfile.ZipFile(odt_path, "w") as z:
        z.writestr("mimetype", "application/vnd.oasis.opendocument.text", compress_type=zipfile.ZIP_STORED)
        z.writestr("styles.xml", styles_xml.encode("utf-8"), compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("content.xml", content_xml.encode("utf-8"), compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("meta.xml", meta_xml.encode("utf-8"), compress_type=zipfile.ZIP_DEFLATED)


LANDSCAPE_STYLES_XML = """<?xml version="1.0" encoding="UTF-8"?>
<office:document-styles xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
  xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0">
  <office:automatic-styles>
    <style:page-layout style:name="MpmLand">
      <style:page-layout-properties fo:page-width="297mm" fo:page-height="210mm"
        style:print-orientation="landscape"
        fo:margin-left="16mm" fo:margin-right="16mm" fo:margin-top="16mm" fo:margin-bottom="16mm"/>
    </style:page-layout>
  </office:automatic-styles>
  <office:master-styles>
    <style:master-page style:name="Landscape" style:page-layout-name="MpmLand">
      <style:footer><text:p>Folio v1.0 Public Landscape Sample — Page <text:page-number/></text:p></style:footer>
    </style:master-page>
  </office:master-styles>
</office:document-styles>"""

CONTRACT_STYLES_XML = """<?xml version="1.0" encoding="UTF-8"?>
<office:document-styles xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
  xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0">
  <office:automatic-styles>
    <style:page-layout style:name="MpmPort">
      <style:page-layout-properties fo:page-width="210mm" fo:page-height="297mm"
        style:print-orientation="portrait"
        fo:margin-left="18mm" fo:margin-right="18mm" fo:margin-top="18mm" fo:margin-bottom="18mm"/>
    </style:page-layout>
  </office:automatic-styles>
  <office:master-styles>
    <style:master-page style:name="Standard" style:page-layout-name="MpmPort">
      <style:footer><text:p>Master Services Agreement (Sample) — Page <text:page-number/></text:p></style:footer>
    </style:master-page>
  </office:master-styles>
</office:document-styles>"""


def make_landscape_table_odt(odt_path: Path, title: str, subtitle: str, col_widths_mm: list[float],
                             headers: list[str], rows: list[list[str]], footer_note: str) -> None:
    col_styles = []
    col_elems = []
    for i, w in enumerate(col_widths_mm):
        cn = f"T.C{i}"
        col_styles.append(
            f'<style:style style:name="{cn}" style:family="table-column">'
            f'<style:table-column-properties style:column-width="{w:.1f}mm"/></style:style>'
        )
        col_elems.append(f'<table:table-column table:style-name="{cn}"/>')

    def cell_xml(txt: str, style_name: str, p_style: str) -> str:
        esc = txt.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
        return f'<table:table-cell table:style-name="{style_name}"><text:p text:style-name="{p_style}">{esc}</text:p></table:table-cell>'

    hdr_row = "<table:table-row>" + "".join(cell_xml(h, "T.Hdr", "PHdr") for h in headers) + "</table:table-row>"
    body_rows = []
    for ri, r in enumerate(rows):
        cs = "T.Total" if (ri == len(rows) - 1 and ("TOTAL" in r[0].upper() or "NET" in r[0].upper())) else ("T.Alt" if ri % 2 == 1 else "T.Cell")
        ps = "PTot" if cs == "T.Total" else "PCell"
        body_rows.append("<table:table-row>" + "".join(cell_xml(v, cs, ps) for v in r) + "</table:table-row>")

    esc_title = title.replace("&", "&amp;")
    esc_sub = subtitle.replace("&", "&amp;")
    esc_note = footer_note.replace("&", "&amp;")

    content_xml = f"""<?xml version="1.0" encoding="UTF-8"?>
<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
  xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
  xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0">
  <office:automatic-styles>
    <style:style style:name="PTitle" style:family="paragraph" style:master-page-name="Landscape">
      <style:paragraph-properties fo:margin-bottom="2mm"/>
      <style:text-properties fo:font-size="16pt" fo:font-weight="bold" fo:color="#102a43"/>
    </style:style>
    <style:style style:name="PSub" style:family="paragraph">
      <style:paragraph-properties fo:margin-bottom="5mm"/>
      <style:text-properties fo:font-size="9.5pt" fo:color="#486581"/>
    </style:style>
    <style:style style:name="PHdr" style:family="paragraph">
      <style:text-properties fo:font-size="8.5pt" fo:font-weight="bold" fo:color="#ffffff"/>
    </style:style>
    <style:style style:name="PCell" style:family="paragraph">
      <style:text-properties fo:font-size="8.5pt" fo:color="#102a43"/>
    </style:style>
    <style:style style:name="PTot" style:family="paragraph">
      <style:text-properties fo:font-size="9pt" fo:font-weight="bold" fo:color="#102a43"/>
    </style:style>
    <style:style style:name="PNote" style:family="paragraph">
      <style:paragraph-properties fo:margin-top="5mm"/>
      <style:text-properties fo:font-size="8.5pt" fo:color="#486581"/>
    </style:style>
    <style:style style:name="T.Hdr" style:family="table-cell">
      <style:table-cell-properties fo:background-color="#1849a9" fo:padding="1.8mm" fo:border="0.25mm solid #10347c"/>
    </style:style>
    <style:style style:name="T.Cell" style:family="table-cell">
      <style:table-cell-properties fo:padding="1.6mm" fo:border="0.2mm solid #cbd5e1"/>
    </style:style>
    <style:style style:name="T.Alt" style:family="table-cell">
      <style:table-cell-properties fo:background-color="#f8fafc" fo:padding="1.6mm" fo:border="0.2mm solid #cbd5e1"/>
    </style:style>
    <style:style style:name="T.Total" style:family="table-cell">
      <style:table-cell-properties fo:background-color="#e0ecff" fo:padding="1.8mm" fo:border="0.3mm solid #1849a9"/>
    </style:style>
    {''.join(col_styles)}
  </office:automatic-styles>
  <office:body><office:text>
    <text:h text:style-name="PTitle" text:outline-level="1">{esc_title}</text:h>
    <text:p text:style-name="PSub">{esc_sub}</text:p>
    <table:table table:name="MainTable">
      {''.join(col_elems)}
      {hdr_row}
      {''.join(body_rows)}
    </table:table>
    <text:p text:style-name="PNote">{esc_note}</text:p>
  </office:text></office:body>
</office:document-content>"""
    build_minimal_odt(odt_path, title, LANDSCAPE_STYLES_XML, content_xml)


def make_two_col_contract_odt(odt_path: Path) -> None:
    content_xml = """<?xml version="1.0" encoding="UTF-8"?>
<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
  xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
  xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0">
  <office:automatic-styles>
    <style:style style:name="PTitle" style:family="paragraph">
      <style:paragraph-properties fo:margin-bottom="3mm"/>
      <style:text-properties fo:font-size="18pt" fo:font-weight="bold" fo:color="#111827"/>
    </style:style>
    <style:style style:name="PH2" style:family="paragraph">
      <style:paragraph-properties fo:margin-top="4mm" fo:margin-bottom="1.5mm"/>
      <style:text-properties fo:font-size="11pt" fo:font-weight="bold" fo:color="#1849a9"/>
    </style:style>
    <style:style style:name="PBody" style:family="paragraph">
      <style:paragraph-properties fo:margin-bottom="2mm"/>
      <style:text-properties fo:font-size="9pt" fo:color="#1f2937"/>
    </style:style>
    <style:style style:name="PHdr" style:family="paragraph">
      <style:text-properties fo:font-size="9pt" fo:font-weight="bold" fo:color="#ffffff"/>
    </style:style>
    <style:style style:name="PCell" style:family="paragraph">
      <style:text-properties fo:font-size="9pt" fo:color="#111827"/>
    </style:style>
    <style:style style:name="Sect2Col" style:family="section">
      <style:section-properties><style:columns fo:column-count="2" fo:column-gap="8mm"/></style:section-properties>
    </style:style>
    <style:style style:name="S.A" style:family="table-column"><style:table-column-properties style:column-width="58mm"/></style:style>
    <style:style style:name="S.B" style:family="table-column"><style:table-column-properties style:column-width="116mm"/></style:style>
    <style:style style:name="S.Hdr" style:family="table-cell"><style:table-cell-properties fo:background-color="#111827" fo:padding="1.8mm" fo:border="0.25mm solid #111827"/></style:style>
    <style:style style:name="S.Cell" style:family="table-cell"><style:table-cell-properties fo:padding="1.8mm" fo:border="0.2mm solid #cbd5e1"/></style:style>
    <style:style style:name="Sig.Col" style:family="table-column"><style:table-column-properties style:column-width="87mm"/></style:style>
    <style:style style:name="Sig.Row" style:family="table-row"><style:table-row-properties style:min-row-height="18mm"/></style:style>
  </office:automatic-styles>
  <office:body><office:text>
    <text:h text:style-name="PTitle" text:outline-level="1">Master Services Agreement — MSA-2026-104</text:h>
    <text:p text:style-name="PBody">Between Horizon Cloud Operations Pty Ltd (Provider) and Pacific Freight Holdings Ltd (Client). Effective 2026-12-31.</text:p>
    <table:table table:name="ScheduleTable">
      <table:table-column table:style-name="S.A"/><table:table-column table:style-name="S.B"/>
      <table:table-row>
        <table:table-cell table:style-name="S.Hdr"><text:p text:style-name="PHdr">Schedule Item</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Hdr"><text:p text:style-name="PHdr">Contractual Value</text:p></table:table-cell>
      </table:table-row>
      <table:table-row>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Service Scope</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">24/7 Infrastructure Monitoring, Incident Response &amp; Quarterly Security Audits</text:p></table:table-cell>
      </table:table-row>
      <table:table-row>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Monthly Retainer</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">AUD $8,400.00 (ex GST), invoiced on the 1st of each month, Net 14 Days</text:p></table:table-cell>
      </table:table-row>
      <table:table-row>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Liability Cap</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">12 months of Fees paid under this Agreement (Clause 5.2)</text:p></table:table-cell>
      </table:table-row>
      <table:table-row>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Termination Notice</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">30 calendar days written notice by either party</text:p></table:table-cell>
      </table:table-row>
    </table:table>
    <text:h text:style-name="PH2" text:outline-level="2">General Terms and Conditions (Two-Column Layout)</text:h>
    <text:section text:style-name="Sect2Col" text:name="TermsSection">
      <text:h text:style-name="PH2" text:outline-level="3">1. Scope &amp; Service Levels</text:h>
      <text:p text:style-name="PBody">1.1 The Provider shall perform the Services with due care, skill, and diligence in accordance with industry standards and the response targets specified in the Schedule.</text:p>
      <text:p text:style-name="PBody">1.2 Priority-1 outages shall receive an initial engineering acknowledgement within 15 minutes and continuous remediation updates every 30 minutes until resolved.</text:p>
      <text:h text:style-name="PH2" text:outline-level="3">2. Fees, Taxes &amp; Invoicing</text:h>
      <text:p text:style-name="PBody">2.1 Client shall pay all undisputed invoices within 14 calendar days of issue via electronic funds transfer. All amounts exclude GST unless expressly stated otherwise.</text:p>
      <text:p text:style-name="PBody">2.2 Overdue balances exceeding 30 days may accrue simple interest at 1.5% per month until settled in full.</text:p>
      <text:h text:style-name="PH2" text:outline-level="3">3. Confidentiality &amp; Data Security</text:h>
      <text:p text:style-name="PBody">3.1 Each party must keep all Confidential Information strictly private and use it solely to perform obligations under this Agreement.</text:p>
      <text:p text:style-name="PBody">3.2 Neither party shall train external machine-learning models on the other party's proprietary datasets without prior written consent.</text:p>
      <text:h text:style-name="PH2" text:outline-level="3">4. Intellectual Property</text:h>
      <text:p text:style-name="PBody">4.1 Pre-existing tools, scripts, and libraries remain the sole property of the originating party. Deliverables created specifically for Client vest in Client upon full payment.</text:p>
      <text:h text:style-name="PH2" text:outline-level="3">5. Limitation of Liability</text:h>
      <text:p text:style-name="PBody">5.1 Neither party is liable for indirect, incidental, or consequential loss, including lost profits or goodwill.</text:p>
      <text:p text:style-name="PBody">5.2 Aggregate liability arising out of this Agreement is capped at the total Fees paid by Client in the preceding 12 months.</text:p>
      <text:h text:style-name="PH2" text:outline-level="3">6. Governing Law &amp; Execution</text:h>
      <text:p text:style-name="PBody">6.1 This Agreement is governed by the laws of Queensland, Australia. Cryptographic Ed25519 signatures attached to this Folio archive constitute valid execution.</text:p>
    </text:section>
    <text:h text:style-name="PH2" text:outline-level="2">Execution Block</text:h>
    <table:table table:name="SigTable">
      <table:table-column table:style-name="Sig.Col"/><table:table-column table:style-name="Sig.Col"/>
      <table:table-row>
        <table:table-cell table:style-name="S.Hdr"><text:p text:style-name="PHdr">Signed for Provider</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Hdr"><text:p text:style-name="PHdr">Signed for Client</text:p></table:table-cell>
      </table:table-row>
      <table:table-row table:style-name="Sig.Row">
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Name: Alex Mercer (Director)</text:p><text:p text:style-name="PCell">Date: 2026-12-31</text:p></table:table-cell>
        <table:table-cell table:style-name="S.Cell"><text:p text:style-name="PCell">Name: Jordan Lee (VP Operations)</text:p><text:p text:style-name="PCell">Date: 2026-12-31</text:p></table:table-cell>
      </table:table-row>
    </table:table>
  </office:text></office:body>
</office:document-content>"""
    build_minimal_odt(odt_path, "Master Services Agreement — MSA-2026-104", CONTRACT_STYLES_XML, content_xml)


MD_SAMPLES: dict[str, tuple[str, str]] = {
    "intake_form": (
        "Operations Compliance Team",
        """# Client Onboarding & Site Safety Intake Form

**Form ID:** `FRM-OPS-2026-09`  
**Status:** Ready for Review & Signing

## 1. Organization & Contact Details

| Field | Value |
| --- | --- |
| Legal Entity Name | Bayside Cold Chain Logistics Pty Ltd |
| Tax / Business ID | ABN 88 210 449 312 |
| Primary Site Contact | Morgan Taylor — Site Safety Officer |
| Direct Phone | +61 7 5550 1842 |
| Billing Email | ap@baysidelogistics.example |
| Site Address | 14 Portside Drive, Townsville QLD 4810 |

## 2. Site Hazard & Access Checklist

| Requirement | Response | Notes |
| --- | --- | --- |
| Induction required before entry? | `[X] Yes  [ ] No` | Online 10-min portal valid 12 months |
| High-visibility PPE mandatory? | `[X] Yes  [ ] No` | Steel-cap boots + Class D/N vest |
| Active forklift traffic zones? | `[X] Yes  [ ] No` | Escort required in Loading Bay 3 |
| Restricted allergen / food zones? | `[X] Yes  [ ] No` | Cold Room A & B require non-toxic baits |
| After-hours access permitted? | `[ ] Yes  [X] No` | Operating window: 06:00 – 17:00 Mon–Fri |

## 3. Preferred Communication & Invoicing

- **Preferred Channel:** `[X] Email`   `[ ] SMS`   `[X] Phone`
- **Purchase Order Required:** `[X] Yes — PO Prefix: BCC-2026-`
- **Emergency Contact:** Control Room (+61 7 5550 1999, 24/7)

## 4. Declaration

I confirm the site safety disclosures above are accurate and authorize scheduled inspections under the attached Master Services Agreement.
""",
    ),
    "technical_spec": (
        "Systems Architecture Group",
        """# Telemetry Ingestion Gateway — Technical Specification v2.4

**Document ID:** `ENG-SPEC-204`  
**Target Service:** `edge-ingest-gw` (Rust / C++20)  
**Classification:** Engineering Reference

## 1. Architecture Overview

The Telemetry Ingestion Gateway terminates authenticated MQTT and HTTP/2 streams from field IoT sensors, validates binary frames against strict size limits, and writes partitioned Parquet batches to object storage with zero data loss.

## 2. Binary Wire Frame Layout

| Byte Offset | Field | Type | Constraints |
| --- | --- | --- | --- |
| `0..3` | `magic` | `char[4]` | Fixed ASCII `"TLG2"` |
| `4` | `version` | `uint8` | Must equal `0x02` |
| `5` | `flags` | `uint8` | Bit 0: Zstd compressed; Bit 1: Ed25519 signed |
| `6..7` | `payload_len` | `uint16_le` | Maximum `16384` bytes |
| `8..15` | `timestamp_us` | `uint64_le` | Monotonic UTC microseconds |
| `16..N` | `payload` | `bytes` | Canonical CBOR sensor readings |
| `N+1..N+64` | `signature` | `bytes[64]` | Optional Ed25519 detached signature |

## 3. Latency & Throughput SLOs

| Percentile | Ingest Validation | End-to-End Commit | Error Budget (30d) |
| --- | --- | --- | --- |
| p50 | 0.8 ms | 14 ms | 99.95% |
| p95 | 2.1 ms | 38 ms | 99.95% |
| p99 | 4.9 ms | 85 ms | 99.95% |

## 4. Reference Validation Pseudocode

```cpp
bool validate_frame(std::span<const uint8_t> buf) {
    if (buf.size() < 16 || std::memcmp(buf.data(), "TLG2", 4) != 0) return false;
    uint16_t len = uint16_t(buf[6]) | (uint16_t(buf[7]) << 8);
    if (len > 16384 || buf.size() < size_t(16 + len)) return false;
    return true;
}
```
""",
    ),
    "medical_summary": (
        "Northside Day Clinic (Synthetic Sample)",
        """# Patient Discharge & Medication Summary (Synthetic Demo)

**Notice:** This is a 100% fictional sample record created to demonstrate deterministic personal health document archival.

## 1. Patient & Visit Summary

| Field | Detail |
| --- | --- |
| Patient Name | Samira Patel (DOB: 1984-05-19) |
| Episode ID | `ENC-2026-88412` |
| Admission / Discharge | 2026-12-28 to 2026-12-29 |
| Attending Clinician | Dr. Chris Evans (General Medicine) |
| Primary Diagnosis | Uncomplicated community-acquired pneumonia (resolving) |
| Known Allergies | **Penicillin (rash / urticaria)** — avoid beta-lactams |

## 2. Discharge Medication Schedule

| Medication | Dose | Frequency | Duration | Special Instructions |
| --- | --- | --- | --- | --- |
| Doxycycline | 100 mg | Twice daily (08:00, 20:00) | 7 days | Take with food and full glass of water; avoid lying down for 30 min |
| Paracetamol | 1000 mg | Every 6 hours as needed | Max 4 g / 24h | For fever or chest discomfort |
| Salbutamol Inhaler | 200 mcg (2 puffs) | Every 4–6 hours PRN | As needed | Use with spacer if wheeze occurs |

## 3. Red-Flag Symptoms (Return to Emergency Immediately)

- Worsening shortness of breath at rest or oxygen saturation below 94%
- Persistent fever above 38.5 C after 48 hours of antibiotics
- Sharp chest pain, confusion, or inability to keep fluids down

## 4. Follow-Up Plan

- Book GP review within **5 days** (`2027-01-03`) for repeat chest auscultation.
- Repeat chest X-ray in **6 weeks** to confirm complete radiological resolution.
""",
    ),
    "academic_paper": (
        "Open Document Systems Lab",
        """# Deterministic Dual-Layer Document Containers for Tool-Using Language Models

**Authors:** A. Rivera, K. Chen, R. Zamperoni  
**Date:** December 2026  
**Keywords:** archival formats, deterministic parsing, LLM document pipelines, Ed25519

## Abstract

We evaluate the failure modes of legacy fixed-layout document formats (principally PDF) when consumed by autonomous LLM agents. Across multi-column tables and structured financial statements, heuristic text extractors discard cell boundaries and inflate token usage by 25–40%, while vision-based OCR pipelines introduce latency and numeric hallucinations. We benchmark a dual-layer container (`Folio v1.0`) that couples a vector page stream with a cryptographically verified semantic JSON tree.

## 1. Experimental Matrix

| Pipeline | Input Format | Median Latency | Table Cell Accuracy | Hallucination Rate | External Deps |
| --- | --- | --- | --- | --- | --- |
| `folio md` | `.folio` | 3.8 ms | 100.0% | 0.0% | None (C++20) |
| `pdftotext` | `.pdf` | 9.6 ms | 0.0% (flattened) | N/A | Poppler |
| `pdftotext -layout` | `.pdf` | 9.5 ms | 62.4% (heuristic) | 4.1% | Poppler |
| Vision LLM (7B) | `.pdf` (PNG) | 1,840 ms | 94.8% | 1.9% | GPU + VLM |

## 2. Cryptographic Integrity Binding

Every `.folio` archive binds all assets, fonts, vector pages, and `semantic.json` into a canonical SHA-256 manifest (`integrity.json`). Validators verify both cryptographic integrity and **semantic-visual parity**, preventing prompt-injection attacks hidden in invisible white-on-white text layers.

## 3. Conclusion

Separating human rendering from machine semantics inside a single content-addressed container eliminates OCR from agentic workflows while preserving 100% vector print fidelity and one-click PDF export for legacy recipients.
""",
    ),
    "resume_cv": (
        "Taylor Brooks",
        """# Taylor Brooks — Principal Systems Engineer

**Location:** Brisbane, Australia (Remote / Hybrid)  
**Email:** taylor.brooks@example.com  
**Portfolio:** https://github.com/example/taylor-brooks

## Summary

Systems and infrastructure engineer with 11 years of experience building low-latency C++20/Rust storage engines, cryptographic document pipelines, and reliable developer tooling.

## Core Technical Skills

| Domain | Technologies | Experience |
| --- | --- | --- |
| Languages | C++20, Rust, Python, Go, SQL | 11 years |
| Systems & Security | Applied Cryptography (Ed25519, AEAD), Linux, WebAssembly | 8 years |
| AI & Agent Tooling | MCP Servers, Structured Extraction, Local LLM Pipelines | 3 years |
| Infrastructure | Debian/Ubuntu Packaging, CI/CD, Observability, PostgreSQL | 9 years |

## Experience

### Principal Systems Engineer — Southern Cross Data Systems (2022 – Present)
- Architected a zero-dependency C++20 archival storage engine processing 1.4M documents/day with deterministic SHA-256 verification.
- Reduced AI pipeline document-parsing costs by 91% by replacing OCR microservices with native structured semantic extraction.

### Senior Software Engineer — Coral Reef Telemetry (2018 – 2022)
- Designed binary edge ingestion protocols and automated compliance reporting for 4,200 marine and industrial sensors.
- Led migration from legacy monolithic services to verifiable, offline-first Linux desktop and CLI tooling.

## Education

- **B.Eng (Software Engineering, Honours)** — University of Queensland (2015)
""",
    ),
}


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as td:
        tdir = Path(td)
        sk = tdir / "demo.sk"
        pk = tdir / "demo.pk"
        run([str(FOLIO_BIN), "keygen", str(sk), str(pk)])

        # 1. Landscape 9-column Enterprise Procurement Invoice (via ODT)
        inv_land_odt = tdir / "invoice_landscape.odt"
        make_landscape_table_odt(
            inv_land_odt,
            "Enterprise Multi-Site Procurement Invoice — PO-2026-9941 (Landscape)",
            "Supplier: Vertex Industrial Supply Pty Ltd (ABN 44 901 223 118) | Client: Northern Rail Infrastructure | Issued: 2026-12-31 | Terms: Net 30 Days",
            [18, 22, 62, 24, 14, 24, 20, 24, 27],
            ["SKU", "Cost Ctr", "Line Item Description", "Site", "Qty", "Unit (AUD)", "Disc %", "GST (10%)", "Total (AUD)"],
            [
                ["VTX-104", "CC-410", "IP67 Industrial Pressure Transducer (0-10 bar)", "Depot North", "12", "$185.00", "5%", "$210.90", "$2,319.90"],
                ["VTX-209", "CC-410", "DIN-Rail 24V DC Redundant Power Supply 240W", "Depot North", "6", "$310.00", "0%", "$186.00", "$2,046.00"],
                ["VTX-318", "CC-520", "Armoured Fiber Patch Trunk (LC-LC, 50m)", "Signal Box 4", "8", "$245.00", "10%", "$176.40", "$1,940.40"],
                ["VTX-442", "CC-520", "Weatherproof Polycarbonate Enclosure 600x400", "Signal Box 4", "4", "$420.00", "0%", "$168.00", "$1,848.00"],
                ["VTX-515", "CC-605", "On-site Calibration & NATA Traceable Cert", "All Sites", "1", "$1,450.00", "0%", "$145.00", "$1,595.00"],
                ["VTX-601", "CC-605", "Express Heavy Freight & Tailgate Delivery", "Townsville", "1", "$340.00", "0%", "$34.00", "$374.00"],
                ["TOTAL", "", "6 Line Items — Payable to BSB 064-000 Acct 9876 5432", "", "32", "", "", "$920.30", "$10,123.30"],
            ],
            "Landscape A4 (297x210 mm) native ODT -> Folio conversion. All 9 columns remain intact in semantic.json and Markdown with zero OCR.",
        )
        inv_land_u = tdir / "invoice_landscape_u.folio"
        run([str(FOLIO_BIN), "import", str(inv_land_odt), str(inv_land_u), "Vertex Industrial Supply"])
        run([str(FOLIO_BIN), "sign", str(inv_land_u), str(sk), "Vertex Accounts <ar@vertex.example>", str(OUT_DIR / "invoice_landscape.folio")])

        # 2. Landscape 12-Month / Quarterly P&L Financial Export (via ODT)
        fin_odt = tdir / "financial_export.odt"
        make_landscape_table_odt(
            fin_odt,
            "FY2026 Consolidated P&L & Cashflow Summary (Landscape Financial Export)",
            "Entity: Southern Cross Operations Group (Synthetic Sample) | Currency: AUD ($000s) | Audited Management Pack",
            [62, 24, 24, 24, 24, 26, 26, 25, 30],
            ["Account Line ($000s)", "Q1 FY26", "Q2 FY26", "Q3 FY26", "Q4 FY26", "FY26 Total", "FY25 Prior", "YoY %", "Budget Var"],
            [
                ["Recurring Service Revenue", "$1,120.4", "$1,195.8", "$1,284.2", "$1,390.6", "$4,991.0", "$4,310.5", "+15.8%", "+$211.0"],
                ["Project & Installation Fees", "$340.0", "$412.5", "$388.0", "$465.0", "$1,605.5", "$1,490.0", "+7.8%", "+$55.5"],
                ["Total Operating Revenue", "$1,460.4", "$1,608.3", "$1,672.2", "$1,855.6", "$6,596.5", "$5,800.5", "+13.7%", "+$266.5"],
                ["Direct Materials & Consumables", "($312.0)", "($341.2)", "($355.8)", "($389.4)", "($1,398.4)", "($1,285.0)", "+8.8%", "($18.4)"],
                ["Field Technician Labour", "($495.0)", "($520.5)", "($538.0)", "($562.5)", "($2,116.0)", "($1,940.0)", "+9.1%", "+$24.0"],
                ["Gross Profit", "$653.4", "$746.6", "$778.4", "$903.7", "$3,082.1", "$2,575.5", "+19.7%", "+$272.1"],
                ["Operating Expenses (SG&A)", "($385.0)", "($392.0)", "($401.5)", "($418.0)", "($1,596.5)", "($1,512.0)", "+5.6%", "+$13.5"],
                ["EBITDA", "$268.4", "$354.6", "$376.9", "$485.7", "$1,485.6", "$1,063.5", "+39.7%", "+$285.6"],
                ["NET OPERATING CASHFLOW", "$241.0", "$328.4", "$359.2", "$462.8", "$1,391.4", "$982.0", "+41.7%", "+$251.4"],
            ],
            "Financial tables with negative parenthetical numbers are notoriously misread by PDF scrapers. Folio stores every cell deterministically in semantic.json.",
        )
        run([str(FOLIO_BIN), "import", str(fin_odt), str(OUT_DIR / "financial_export.folio"), "Finance Reporting Pipeline"])

        # 3. Two-Column Service Contract (via ODT, signed)
        ctr_odt = tdir / "service_contract.odt"
        make_two_col_contract_odt(ctr_odt)
        ctr_u = tdir / "service_contract_u.folio"
        run([str(FOLIO_BIN), "import", str(ctr_odt), str(ctr_u), "Horizon Cloud Operations"])
        run([str(FOLIO_BIN), "sign", str(ctr_u), str(sk), "Alex Mercer <legal@horizon.example>", str(OUT_DIR / "service_contract.folio")])

        # 4. Markdown-based diverse samples
        for slug, (author, md_text) in MD_SAMPLES.items():
            md_file = tdir / f"{slug}.md"
            md_file.write_text(md_text, encoding="utf-8")
            run([str(FOLIO_BIN), "build", str(md_file), str(OUT_DIR / f"{slug}.folio"), author])

        # 5. Validate ALL samples and export matching native vector PDFs
        all_slugs = [
            "invoice",
            "invoice_landscape",
            "service_contract",
            "intake_form",
            "report",
            "technical_spec",
            "financial_export",
            "medical_summary",
            "academic_paper",
            "resume_cv",
            "spec",
        ]
        for slug in all_slugs:
            fp = OUT_DIR / f"{slug}.folio"
            pp = OUT_DIR / f"{slug}.pdf"
            run([str(FOLIO_BIN), "validate", str(fp)])
            run([str(FOLIO_BIN), "pdf", str(fp), str(pp)])
            print(f"OK {slug:<18} .folio={fp.stat().st_size:>7,} B  .pdf={pp.stat().st_size:>7,} B")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
