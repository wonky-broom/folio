#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
Folio Studio — Native GTK 4 Desktop Reader, Markup Studio, and Security Suite
for Folio v1.0 (.folio and .folio.enc) archival documents.
Powered by libfolio_viewer.so (C++20 libfolio).
"""

import ctypes
import datetime
import json
import math
import os
import sys
import tempfile
from pathlib import Path

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gio, GLib, GObject, Gtk, Pango

try:
    from PIL import Image, ImageDraw, ImageChops, ImageFont
    HAS_PIL = True
except ImportError:
    HAS_PIL = False


APP_ID = "org.folio.Reader"
BASE_DPI = 96.0


def now_utc_iso() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def format_measure_label(x1: float, y1: float, x2: float, y2: float, scale_denom: float | None) -> str:
    dist_mm = math.hypot(x2 - x1, y2 - y1)
    if scale_denom and scale_denom > 1.001:
        real_mm = dist_mm * scale_denom
        if real_mm >= 1000.0:
            return f"{real_mm / 1000.0:.2f} m (1:{scale_denom:.0f})"
        return f"{real_mm:.1f} mm (1:{scale_denom:.0f})"
    return f"{dist_mm:.1f} mm"


def callout_anchor(m: dict) -> tuple[float, float]:
    x1, y1, x2, y2 = m["rect"]
    rx0, ry0 = min(x1, x2), min(y1, y2)
    rx1, ry1 = max(x1, x2), max(y1, y2)
    ax, ay = m.get("arrow", [rx0 - 12.0, ry0 + 6.0])
    cx = max(rx0, min(ax, rx1))
    cy = max(ry0, min(ay, ry1))
    if ax < rx0:
        cx = rx0
    elif ax > rx1:
        cx = rx1
    elif ay < ry0:
        cy = ry0
    else:
        cy = ry1
    return cx, cy


def _load_pil_font(size_px: int):
    for p in (
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/lato/Lato-Regular.ttf",
    ):
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, max(9, int(size_px)))
            except Exception:
                pass
    return ImageFont.load_default()


_TOOL_SVGS = {
    "select": (
        '<path d="M5.5 3.5 L18.5 11.2 L12.4 12.8 L10.2 19 Z" '
        'fill="#f1f5f9" stroke="#334155" stroke-width="1.5" stroke-linejoin="round"/>'
    ),
    "textbox": (
        '<rect x="3" y="4" width="18" height="16" rx="2.5" fill="#ea580c" stroke="#c2410c" stroke-width="1.2"/>'
        '<path d="M7.5 8.5 H16.5 M12 8.5 V16.5" stroke="#ffffff" stroke-width="2" stroke-linecap="round"/>'
    ),
    "callout": (
        '<path d="M20.5 14.5 a2 2 0 0 1-2 2 H9 L4.5 20 V5.5 a2 2 0 0 1 2-2 H18.5 a2 2 0 0 1 2 2 Z" '
        'fill="#fb923c" stroke="#c2410c" stroke-width="1.3" stroke-linejoin="round"/>'
        '<path d="M8 8.5 H17 M8 12 H14.5" stroke="#ffffff" stroke-width="1.6" stroke-linecap="round"/>'
    ),
    "highlight": (
        '<rect x="3" y="17.5" width="18" height="3.5" rx="1" fill="#facc15"/>'
        '<path d="M14.8 4.2 L19.2 8.6 L11.5 16.3 L7.1 16.3 L7.1 11.9 Z" '
        'fill="#fef08a" stroke="#334155" stroke-width="1.4" stroke-linejoin="round"/>'
        '<path d="M12.8 6.2 L17.2 10.6" stroke="#16a34a" stroke-width="1.8"/>'
    ),
    "box": (
        '<rect x="3.5" y="5" width="17" height="14" rx="2" '
        'fill="#dbeafe" stroke="#2563eb" stroke-width="1.6"/>'
    ),
    "arrow": (
        '<path d="M6 18 L17.5 6.5" stroke="#dc2626" stroke-width="2" stroke-linecap="round"/>'
        '<path d="M10.5 6.5 H17.5 V13.5" fill="none" stroke="#dc2626" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>'
    ),
    "pen": (
        '<path d="M4 20 H19.5" stroke="#94a3b8" stroke-width="1.4" stroke-linecap="round"/>'
        '<path d="M15.8 4.2 a2.1 2.1 0 0 1 3 3 L9.5 16.5 L5.5 17.5 L6.5 13.5 Z" '
        'fill="#dbeafe" stroke="#2563eb" stroke-width="1.4" stroke-linejoin="round"/>'
        '<path d="M13.5 6.5 L16.5 9.5" stroke="#2563eb" stroke-width="1.3"/>'
    ),
    "measure": (
        '<path d="M19.8 14.5 a2 2 0 0 1 0 2.8 L17.3 19.8 a2 2 0 0 1-2.8 0 L4.2 9.5 a2 2 0 0 1 0-2.8 L6.7 4.2 a2 2 0 0 1 2.8 0 Z" '
        'fill="#fef3c7" stroke="#b45309" stroke-width="1.4" stroke-linejoin="round"/>'
        '<path d="M13.5 12.2 L15.5 10.2 M10.8 9.5 L12.8 7.5 M8.1 6.8 L10.1 4.8" stroke="#b45309" stroke-width="1.4" stroke-linecap="round"/>'
    ),
    "calibrate": (
        '<circle cx="12" cy="12" r="6.5" fill="#e0f2fe" stroke="#0284c7" stroke-width="1.5"/>'
        '<circle cx="12" cy="12" r="2" fill="#0284c7"/>'
        '<path d="M12 2.5 V6 M12 18 V21.5 M2.5 12 H6 M18 12 H21.5" stroke="#0284c7" stroke-width="1.5" stroke-linecap="round"/>'
    ),
    "redact": (
        '<rect x="3" y="6.5" width="18" height="11" rx="2" fill="#1e293b" stroke="#dc2626" stroke-width="1.4"/>'
        '<path d="M7 12 H17" stroke="#f8fafc" stroke-width="1.8" stroke-linecap="round"/>'
    ),
    "sigbox": (
        '<rect x="2.5" y="5" width="19" height="14" rx="2" fill="#fef9c3" stroke="#2563eb" stroke-width="1.5"/>'
        '<path d="M5.5 14.5 C7.5 9.5, 9.5 15.5, 11.5 11.5 C13 9, 14 14.5, 18.5 13.5" fill="none" stroke="#1d4ed8" stroke-width="1.5" stroke-linecap="round"/>'
        '<path d="M5.5 16.8 H18.5" stroke="#93c5fd" stroke-width="1.1" stroke-linecap="round"/>'
    ),
    "lock": (
        '<path d="M8 11 V7.5 a4 4 0 0 1 8 0 V11" fill="none" stroke="#475569" stroke-width="1.6" stroke-linecap="round"/>'
        '<rect x="5" y="10.5" width="14" height="10" rx="2" fill="#fde68a" stroke="#b45309" stroke-width="1.4"/>'
        '<circle cx="12" cy="15.5" r="1.4" fill="#b45309"/>'
    ),
    "delete": (
        '<path d="M4.5 6.5 H19.5 M9 6.5 V4.5 H15 V6.5" stroke="#dc2626" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>'
        '<path d="M6.5 6.5 L7.5 19.5 a1.5 1.5 0 0 0 1.5 1.5 H15 a1.5 1.5 0 0 0 1.5-1.5 L17.5 6.5 Z" '
        'fill="#fee2e2" stroke="#dc2626" stroke-width="1.4" stroke-linejoin="round"/>'
    ),
    "save": (
        '<path d="M18.5 20.5 H5.5 a1.5 1.5 0 0 1-1.5-1.5 V5 a1.5 1.5 0 0 1 1.5-1.5 H16 L20 7.5 V19 a1.5 1.5 0 0 1-1.5 1.5 Z" '
        'fill="#dbeafe" stroke="#2563eb" stroke-width="1.4" stroke-linejoin="round"/>'
        '<rect x="7.5" y="3.5" width="7.5" height="5" fill="#ffffff" stroke="#2563eb" stroke-width="1.2"/>'
        '<rect x="7" y="13" width="10" height="7.5" fill="#ffffff" stroke="#2563eb" stroke-width="1.2"/>'
    ),
    "flatten": (
        '<path d="M12 3.5 L20.5 8 L12 12.5 L3.5 8 Z" fill="#dbeafe" stroke="#2563eb" stroke-width="1.4" stroke-linejoin="round"/>'
        '<path d="M3.5 12.5 L12 17 L20.5 12.5 M3.5 16.5 L12 21 L20.5 16.5" fill="none" stroke="#475569" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>'
    ),
    "sign": (
        '<path d="M12 21 s7.5-3.6 7.5-9.5 V5.5 L12 2.8 L4.5 5.5 V11.5 C4.5 17.4 12 21 12 21 Z" '
        'fill="#dcfce7" stroke="#16a34a" stroke-width="1.5" stroke-linejoin="round"/>'
        '<path d="M8.5 11.8 L11 14.3 L15.8 9.2" fill="none" stroke="#15803d" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>'
    ),
}


def make_tool_icon(kind: str, size: int = 18) -> Gtk.Image:
    """Render a crisp duotone vector SVG icon (LibreOffice/Colibre-inspired)."""
    body = _TOOL_SVGS.get(kind, '<circle cx="12" cy="12" r="8" fill="#e2e8f0" stroke="#334155" stroke-width="1.5"/>')
    svg = (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{size * 2}" height="{size * 2}" '
        f'viewBox="0 0 24 24">{body}</svg>'
    ).encode("utf-8")
    try:
        gi.require_version("GdkPixbuf", "2.0")
        from gi.repository import GdkPixbuf
        loader = GdkPixbuf.PixbufLoader.new_with_type("svg")
        loader.set_size(size * 2, size * 2)
        loader.write(svg)
        loader.close()
        pb = loader.get_pixbuf()
        tex = Gdk.Texture.new_for_pixbuf(pb)
        img = Gtk.Image.new_from_paintable(tex)
        img.set_pixel_size(size)
        return img
    except Exception:
        return Gtk.Image.new_from_icon_name("applications-graphics-symbolic")


class FolioEngine:
    """ctypes wrapper around gui/libfolio_viewer.so."""

    def __init__(self, lib_path: Path):
        self._lib = ctypes.CDLL(str(lib_path))

        self._lib.folio_viewer_create.restype = ctypes.c_void_p
        self._lib.folio_viewer_destroy.argtypes = [ctypes.c_void_p]

        self._lib.folio_viewer_open.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
        self._lib.folio_viewer_open.restype = ctypes.c_char_p

        self._lib.folio_viewer_render_page.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_double, ctypes.c_char_p
        ]
        self._lib.folio_viewer_render_page.restype = ctypes.c_int

        self._lib.folio_viewer_rgba_ptr.argtypes = [ctypes.c_void_p]
        self._lib.folio_viewer_rgba_ptr.restype = ctypes.POINTER(ctypes.c_ubyte)
        self._lib.folio_viewer_rgba_width.argtypes = [ctypes.c_void_p]
        self._lib.folio_viewer_rgba_width.restype = ctypes.c_int
        self._lib.folio_viewer_rgba_height.argtypes = [ctypes.c_void_p]
        self._lib.folio_viewer_rgba_height.restype = ctypes.c_int

        self._lib.folio_viewer_export_png.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_double, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_export_png.restype = ctypes.c_int

        self._lib.folio_viewer_export_pwg.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_char_p]
        self._lib.folio_viewer_export_pwg.restype = ctypes.c_int

        self._lib.folio_viewer_export_pdf.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
        self._lib.folio_viewer_export_pdf.restype = ctypes.c_int

        self._lib.folio_viewer_extract_attachment.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_extract_attachment.restype = ctypes.c_int

        self._lib.folio_viewer_save_revision.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_save_revision.restype = ctypes.c_char_p

        self._lib.folio_viewer_flatten_markups.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_flatten_markups.restype = ctypes.c_char_p

        self._lib.folio_viewer_redact_text.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_redact_text.restype = ctypes.c_char_p

        self._lib.folio_viewer_keygen.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        self._lib.folio_viewer_keygen.restype = ctypes.c_int

        self._lib.folio_viewer_sign.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p,
            ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p,
        ]
        self._lib.folio_viewer_sign.restype = ctypes.c_char_p

        self._lib.folio_viewer_encrypt_file.argtypes = [
            ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_encrypt_file.restype = ctypes.c_int

        self._lib.folio_viewer_attach_folio.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_attach_folio.restype = ctypes.c_char_p

        self._lib.folio_viewer_merge_folio.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_merge_folio.restype = ctypes.c_char_p

        self._lib.folio_viewer_set_page_scale.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_double
        ]
        self._lib.folio_viewer_set_page_scale.restype = ctypes.c_int

        self._lib.folio_viewer_reorder_page.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_int
        ]
        self._lib.folio_viewer_reorder_page.restype = ctypes.c_int

        self._lib.folio_viewer_import_odt.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_import_odt.restype = ctypes.c_char_p

        self._lib.folio_viewer_eval_forms.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        self._lib.folio_viewer_eval_forms.restype = ctypes.c_char_p

        self._lib.folio_viewer_flatten_forms.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_flatten_forms.restype = ctypes.c_char_p

        self._lib.folio_viewer_sign_field.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p,
            ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_sign_field.restype = ctypes.c_char_p

        self._lib.folio_viewer_add_sig_box.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_double, ctypes.c_double,
            ctypes.c_double, ctypes.c_double, ctypes.c_char_p, ctypes.c_char_p
        ]
        self._lib.folio_viewer_add_sig_box.restype = ctypes.c_char_p

        self._lib.folio_viewer_last_error.argtypes = [ctypes.c_void_p]
        self._lib.folio_viewer_last_error.restype = ctypes.c_char_p

        self._handle = self._lib.folio_viewer_create()

    def close(self):
        if self._handle:
            self._lib.folio_viewer_destroy(self._handle)
            self._handle = None

    def open_file(self, path: str, passphrase: str = "") -> dict:
        raw = self._lib.folio_viewer_open(
            self._handle,
            path.encode("utf-8"),
            passphrase.encode("utf-8") if passphrase else b"",
        )
        return json.loads(raw.decode("utf-8"))

    def render_page(self, page_idx: int, dpi: float, hidden_layers: set[str]):
        csv = ",".join(sorted(hidden_layers)).encode("utf-8")
        ok = self._lib.folio_viewer_render_page(self._handle, int(page_idx), float(dpi), csv)
        if not ok:
            return None, 0, 0
        w = self._lib.folio_viewer_rgba_width(self._handle)
        h = self._lib.folio_viewer_rgba_height(self._handle)
        ptr = self._lib.folio_viewer_rgba_ptr(self._handle)
        if not ptr or w <= 0 or h <= 0:
            return None, 0, 0
        return ctypes.string_at(ptr, w * h * 4), w, h

    def export_png(self, page_idx: int, dpi: float, hidden_layers: set[str], out_path: str) -> bool:
        csv = ",".join(sorted(hidden_layers)).encode("utf-8")
        return bool(self._lib.folio_viewer_export_png(
            self._handle, int(page_idx), float(dpi), csv, out_path.encode("utf-8")
        ))

    def export_pwg(self, dpi: int, out_path: str) -> bool:
        return bool(self._lib.folio_viewer_export_pwg(self._handle, int(dpi), out_path.encode("utf-8")))

    def export_pdf(self, hidden_layers: set[str], out_path: str) -> bool:
        csv = ",".join(sorted(hidden_layers)).encode("utf-8")
        return bool(self._lib.folio_viewer_export_pdf(self._handle, csv, out_path.encode("utf-8")))

    def extract_attachment(self, att_path: str, out_path: str) -> bool:
        return bool(self._lib.folio_viewer_extract_attachment(
            self._handle, att_path.encode("utf-8"), out_path.encode("utf-8")
        ))

    def save_revision(self, markups: list[dict], out_path: str) -> dict:
        raw = self._lib.folio_viewer_save_revision(
            self._handle, json.dumps(markups).encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def flatten_markups(self, markups: list[dict], out_path: str) -> dict:
        raw = self._lib.folio_viewer_flatten_markups(
            self._handle, json.dumps(markups).encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def redact_text(self, needle: str, out_path: str) -> dict:
        raw = self._lib.folio_viewer_redact_text(
            self._handle, needle.encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def keygen(self, secret_path: str, public_path: str) -> bool:
        return bool(self._lib.folio_viewer_keygen(
            secret_path.encode("utf-8"), public_path.encode("utf-8")
        ))

    def sign(self, secret_key_path: str, signer: str, flatten: bool, markups: list[dict], out_path: str) -> dict:
        raw = self._lib.folio_viewer_sign(
            self._handle,
            secret_key_path.encode("utf-8"),
            signer.encode("utf-8"),
            1 if flatten else 0,
            json.dumps(markups).encode("utf-8"),
            out_path.encode("utf-8"),
        )
        return json.loads(raw.decode("utf-8"))

    def encrypt_file(self, in_path: str, out_path: str, passphrase: str) -> bool:
        return bool(self._lib.folio_viewer_encrypt_file(
            in_path.encode("utf-8"), out_path.encode("utf-8"), passphrase.encode("utf-8")
        ))

    def attach_folio(self, child_path: str, out_path: str) -> dict:
        raw = self._lib.folio_viewer_attach_folio(
            self._handle, child_path.encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def merge_folio(self, child_path: str, out_path: str) -> dict:
        raw = self._lib.folio_viewer_merge_folio(
            self._handle, child_path.encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def set_page_scale(self, page_idx: int, scale_denom: float) -> bool:
        return bool(self._lib.folio_viewer_set_page_scale(self._handle, int(page_idx), float(scale_denom)))

    def reorder_page(self, from_idx: int, to_idx: int) -> bool:
        return bool(self._lib.folio_viewer_reorder_page(self._handle, int(from_idx), int(to_idx)))

    def import_odt(self, odt_path: str, out_path: str) -> dict:
        raw = self._lib.folio_viewer_import_odt(
            self._handle, odt_path.encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def eval_forms(self, values: dict[str, str]) -> dict:
        raw = self._lib.folio_viewer_eval_forms(
            self._handle, json.dumps(values).encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def flatten_forms(self, values: dict[str, str], out_path: str) -> dict:
        raw = self._lib.folio_viewer_flatten_forms(
            self._handle, json.dumps(values).encode("utf-8"), out_path.encode("utf-8")
        )
        return json.loads(raw.decode("utf-8"))

    def sign_field(self, sk_path: str, signer: str, field_id: str, ink: list, out_path: str) -> dict:
        raw = self._lib.folio_viewer_sign_field(
            self._handle,
            sk_path.encode("utf-8"),
            signer.encode("utf-8"),
            field_id.encode("utf-8"),
            json.dumps(ink).encode("utf-8"),
            out_path.encode("utf-8"),
        )
        return json.loads(raw.decode("utf-8"))

    def add_sig_box(self, page_1idx: int, x: float, y: float, w: float, h: float,
                    field_id: str, out_path: str = "") -> dict:
        raw = self._lib.folio_viewer_add_sig_box(
            self._handle,
            int(page_1idx),
            float(x), float(y), float(w), float(h),
            field_id.encode("utf-8"),
            out_path.encode("utf-8") if out_path else b"",
        )
        return json.loads(raw.decode("utf-8"))

    def last_error(self) -> str:
        raw = self._lib.folio_viewer_last_error(self._handle)
        return raw.decode("utf-8", errors="replace") if raw else ""


CSS = b"""
.folio-canvas-bg {
    background-color: #2b2e33;
}
.folio-page-frame {
    background-color: #ffffff;
    box-shadow: 0 6px 24px rgba(0, 0, 0, 0.45);
    border-radius: 2px;
}
.folio-thumb-frame {
    background-color: #ffffff;
    box-shadow: 0 2px 6px rgba(0, 0, 0, 0.28);
    border-radius: 2px;
    border: 1px solid alpha(currentColor, 0.18);
}
.folio-sidebar {
    border-right: 1px solid alpha(currentColor, 0.12);
}
button.folio-badge-valid {
    background-image: none;
    background-color: #1e7e34;
    color: #ffffff;
    border-radius: 10px;
    padding: 3px 12px;
    min-height: 24px;
    font-weight: bold;
    font-size: 12px;
    border: none;
    box-shadow: none;
}
button.folio-badge-valid:hover {
    background-image: none;
    background-color: #25963e;
}
button.folio-badge-invalid {
    background-image: none;
    background-color: #c62828;
    color: #ffffff;
    border-radius: 10px;
    padding: 3px 12px;
    min-height: 24px;
    font-weight: bold;
    font-size: 12px;
    border: none;
    box-shadow: none;
}
button.folio-badge-invalid:hover {
    background-image: none;
    background-color: #d93636;
}
.folio-badge-enc {
    background-color: #4a5568;
    color: #ffffff;
    border-radius: 10px;
    padding: 2px 8px;
    font-size: 12px;
}
.folio-section-title {
    font-weight: bold;
    font-size: 11px;
    letter-spacing: 0.06em;
    opacity: 0.65;
    margin-top: 8px;
    margin-bottom: 4px;
}
.folio-mono {
    font-family: monospace;
    font-size: 12px;
}
.folio-toolbar {
    border-bottom: 1px solid alpha(currentColor, 0.12);
    padding: 4px 8px;
}
.folio-studiobar {
    border-bottom: 1px solid alpha(currentColor, 0.12);
    padding: 4px 8px;
    background-color: alpha(currentColor, 0.03);
}
.folio-icon-btn {
    padding: 4px 7px;
    min-height: 28px;
    min-width: 30px;
}
.folio-status-bar {
    border-top: 1px solid alpha(currentColor, 0.12);
    padding: 3px 10px;
    font-size: 12px;
    opacity: 0.78;
}
"""


class FolioReaderWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application, lib_path: Path):
        super().__init__(application=app, title="Folio Studio")
        self.set_icon_name("folio-reader")
        self.set_default_size(1260, 860)

        self.engine = FolioEngine(lib_path)
        self.doc_info: dict | None = None
        self.current_path: str | None = None
        self.current_page: int = 0
        self.zoom: float = 1.0
        self.hidden_layers: set[str] = set()
        self.search_query: str = ""
        self.search_matches: list[dict] = []
        self.search_idx: int = -1
        self._updating_page_spin = False
        self._programmatic_scroll = False

        # Folio Studio live markups & interactive continuous-page state
        self.markups: list[dict] = []
        self.form_values: dict[str, str] = {}
        self.form_computed: dict[str, float] = {}
        self.form_errors: list[dict] = []
        self.selected_markup: int = -1
        self.editing_markup: int = -1
        self.show_overlays: bool = True
        self.snap_enabled: bool = True
        self.active_color: list[float] = [0.82, 0.14, 0.14]  # Red default
        self.doc_dirty: bool = False
        self.active_tool: str = "select"
        self._snap_indicator_mm: tuple[float, float] | None = None

        # Continuous scroll page widgets & caches
        self.page_pictures: list[Gtk.Picture] = []
        self._page_cache: dict[int, tuple[tuple, bytes, int, int]] = {}  # page_idx -> (key, rgba, w, h)
        self._thumb_pictures: list[Gtk.Picture] = []
        self._render_queue_gen: int = 0
        self._px_per_mm: float = BASE_DPI / 25.4

        # Drag state (per-page)
        self._drag_page: int = -1
        self._drag_start_mm: tuple[float, float] | None = None
        self._drag_cur_mm: tuple[float, float] | None = None
        self._drag_pen_pts: list[list[float]] = []
        self._drag_move_idx: int = -1
        self._drag_edit_mode: int = 0  # 0=none, 1=end/resize, 2=start/callout-tip, 3=move body
        self._drag_move_orig: dict | None = None
        self._drag_moved_px: bool = False

        self._build_ui()
        self._setup_dnd()
        self._setup_shortcuts()
        self.connect("close-request", self._on_close_request)

    def _on_close_request(self, _win):
        self._render_queue_gen += 1
        self.engine.close()
        return False

    def _build_ui(self):
        header = Gtk.HeaderBar()
        self.set_titlebar(header)

        self.open_btn = Gtk.Button(label="Open")
        self.open_btn.set_icon_name("document-open-symbolic")
        self.open_btn.set_tooltip_text("Open .folio or .folio.enc file (Ctrl+O)")
        self.open_btn.connect("clicked", lambda _b: self._prompt_open_file())
        header.pack_start(self.open_btn)

        self.sidebar_toggle = Gtk.ToggleButton()
        self.sidebar_toggle.set_icon_name("sidebar-show-symbolic")
        self.sidebar_toggle.set_tooltip_text("Toggle Pages & Thumbnails Sidebar")
        self.sidebar_toggle.set_active(True)
        self.sidebar_toggle.connect("toggled", self._on_toggle_sidebar)
        header.pack_start(self.sidebar_toggle)

        self.mode_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL)
        self.mode_box.add_css_class("linked")
        self.btn_mode_pages = Gtk.ToggleButton(label="Page Studio")
        self.btn_mode_text = Gtk.ToggleButton(label="Semantic Text")
        self.btn_mode_inspector = Gtk.ToggleButton(label="Inspector")
        self.btn_mode_text.set_group(self.btn_mode_pages)
        self.btn_mode_inspector.set_group(self.btn_mode_pages)
        self.btn_mode_pages.set_active(True)
        self.btn_mode_pages.connect("toggled", lambda b: b.get_active() and self._set_view_mode("pages"))
        self.btn_mode_text.connect("toggled", lambda b: b.get_active() and self._set_view_mode("text"))
        self.btn_mode_inspector.connect("toggled", lambda b: b.get_active() and self._set_view_mode("inspector"))
        self.mode_box.append(self.btn_mode_pages)
        self.mode_box.append(self.btn_mode_text)
        self.mode_box.append(self.btn_mode_inspector)
        header.set_title_widget(self.mode_box)

        self.search_toggle = Gtk.ToggleButton()
        self.search_toggle.set_icon_name("system-search-symbolic")
        self.search_toggle.set_tooltip_text("Search document (Ctrl+F)")
        self.search_toggle.connect("toggled", self._on_search_toggled)
        header.pack_end(self.search_toggle)

        actions_menu = Gio.Menu()
        sec_edit = Gio.Menu()
        sec_edit.append("Import .odt Document…", "win.import-odt")
        sec_edit.append("Save Revision (Ctrl+S)", "win.save-rev")
        sec_edit.append("Save As…", "win.save-as")
        sec_edit.append("Add .folio (Attach or Merge)…", "win.add-folio")
        sec_edit.append("Flatten Markups…", "win.flatten")
        sec_edit.append("Redact Text (Search)…", "win.redact-text")
        actions_menu.append_section("Document", sec_edit)

        sec_sec = Gio.Menu()
        sec_sec.append("Sign Document (Ed25519)…", "win.sign")
        sec_sec.append("Flatten & Sign (Ed25519)…", "win.flatten-sign")
        sec_sec.append("Encrypt (.folio.enc)…", "win.encrypt")
        actions_menu.append_section("Security & Trust", sec_sec)

        sec_exp = Gio.Menu()
        sec_exp.append("Print (Ctrl+P)…", "win.print")
        sec_exp.append("Export Current Page as PNG…", "win.export-png")
        sec_exp.append("Export PDF Copy (.pdf)…", "win.export-pdf")
        sec_exp.append("Export Print Raster (.pwg)…", "win.export-pwg")
        sec_exp.append("Export Markdown (.md)…", "win.export-md")
        sec_exp.append("Export Plain Text (.txt)…", "win.export-txt")
        actions_menu.append_section("Print & Export", sec_exp)

        self.export_btn = Gtk.MenuButton()
        self.export_btn.set_icon_name("open-menu-symbolic")
        self.export_btn.set_tooltip_text("Document, Security, Print & Export")
        self.export_btn.set_menu_model(actions_menu)
        self.export_btn.set_sensitive(False)
        header.pack_end(self.export_btn)

        self._register_actions()

        root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.set_child(root)

        # Search bar
        self.search_bar = Gtk.SearchBar()
        search_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        self.search_entry = Gtk.SearchEntry()
        self.search_entry.set_hexpand(True)
        self.search_entry.set_placeholder_text("Search text in document…")
        self.search_entry.connect("search-changed", self._on_search_changed)
        self.search_entry.connect("activate", lambda _e: self._jump_search(1))
        self.search_count_lbl = Gtk.Label(label="")
        self.search_count_lbl.add_css_class("dim-label")
        btn_prev_match = Gtk.Button.new_from_icon_name("go-up-symbolic")
        btn_prev_match.connect("clicked", lambda _b: self._jump_search(-1))
        btn_next_match = Gtk.Button.new_from_icon_name("go-down-symbolic")
        btn_next_match.connect("clicked", lambda _b: self._jump_search(1))
        search_box.append(self.search_entry)
        search_box.append(self.search_count_lbl)
        search_box.append(btn_prev_match)
        search_box.append(btn_next_match)
        self.search_bar.set_child(search_box)
        self.search_bar.connect_entry(self.search_entry)
        root.append(self.search_bar)

        # Navigation & zoom toolbar
        self.toolbar = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        self.toolbar.add_css_class("folio-toolbar")
        self.toolbar.set_visible(False)

        nav_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        nav_box.add_css_class("linked")
        self.btn_prev = Gtk.Button.new_from_icon_name("go-previous-symbolic")
        self.btn_prev.set_tooltip_text("Previous Page")
        self.btn_prev.connect("clicked", lambda _b: self.go_to_page(self.current_page - 1))
        self.btn_next = Gtk.Button.new_from_icon_name("go-next-symbolic")
        self.btn_next.set_tooltip_text("Next Page")
        self.btn_next.connect("clicked", lambda _b: self.go_to_page(self.current_page + 1))
        nav_box.append(self.btn_prev)
        nav_box.append(self.btn_next)
        self.toolbar.append(nav_box)

        self.page_spin = Gtk.SpinButton.new_with_range(1, 1, 1)
        self.page_spin.set_width_chars(4)
        self.page_spin.connect("value-changed", self._on_page_spin_changed)
        self.page_total_lbl = Gtk.Label(label="/ 0")
        self.toolbar.append(self.page_spin)
        self.toolbar.append(self.page_total_lbl)

        self.toolbar.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))

        zoom_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        zoom_box.add_css_class("linked")
        btn_zout = Gtk.Button.new_from_icon_name("zoom-out-symbolic")
        btn_zout.set_tooltip_text("Zoom Out (Ctrl+-)")
        btn_zout.connect("clicked", lambda _b: self.adjust_zoom(-0.2))
        self.btn_zreset = Gtk.Button(label="100%")
        self.btn_zreset.set_tooltip_text("Reset Zoom to 100% (Ctrl+0)")
        self.btn_zreset.connect("clicked", lambda _b: self.set_zoom(1.0))
        btn_zin = Gtk.Button.new_from_icon_name("zoom-in-symbolic")
        btn_zin.set_tooltip_text("Zoom In (Ctrl++)")
        btn_zin.connect("clicked", lambda _b: self.adjust_zoom(0.2))
        zoom_box.append(btn_zout)
        zoom_box.append(self.btn_zreset)
        zoom_box.append(btn_zin)
        self.toolbar.append(zoom_box)

        btn_fit_w = Gtk.Button(label="Fit Width")
        btn_fit_w.connect("clicked", lambda _b: self.fit_to_width())
        btn_fit_p = Gtk.Button(label="Fit Page")
        btn_fit_p.connect("clicked", lambda _b: self.fit_to_page())
        self.toolbar.append(btn_fit_w)
        self.toolbar.append(btn_fit_p)

        spacer = Gtk.Box()
        spacer.set_hexpand(True)
        self.toolbar.append(spacer)

        self.enc_badge = Gtk.Label(label="Encrypted")
        self.enc_badge.add_css_class("folio-badge-enc")
        self.enc_badge.set_visible(False)
        self.toolbar.append(self.enc_badge)

        self.trust_badge = Gtk.Button(label="")
        self.trust_badge.set_tooltip_text("Click to view validation & signature details in Inspector")
        self.trust_badge.connect("clicked", lambda _b: self.btn_mode_inspector.set_active(True))
        self.toolbar.append(self.trust_badge)
        root.append(self.toolbar)

        # Studio Markup Toolbar (crisp icons + tooltips!)
        self.studiobar = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        self.studiobar.add_css_class("folio-studiobar")
        self.studiobar.set_visible(False)

        tools_linked = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        self._tool_buttons: dict[str, Gtk.ToggleButton] = {}
        first_tb = None
        for tid, tip in [
            ("select", "Select / Move / Resize / Click selected note to type (Esc)"),
            ("textbox", "Text Note — drag box and type inline"),
            ("callout", "Callout — drag box with movable pointer arrow"),
            ("highlight", "Highlight — translucent yellow marker"),
            ("box", "Rectangle — draw a box"),
            ("arrow", "Arrow — draw a pointer arrow"),
            ("pen", "Pen — freehand drawing"),
            ("measure", "Measure — measure distance in mm / scaled meters"),
            ("calibrate", "Calibrate Scale — set engineering scale (1:N)"),
            ("redact", "Redact — stage destructive SPEC 10.2 redaction box"),
            ("sigbox", "Signature Box — drag to place an Ed25519 signature box"),
        ]:
            tb = Gtk.ToggleButton()
            tb.set_child(make_tool_icon(tid, 18))
            tb.add_css_class("flat")
            tb.add_css_class("folio-icon-btn")
            tb.set_tooltip_text(tip)
            if first_tb is None:
                first_tb = tb
                tb.set_active(True)
            else:
                tb.set_group(first_tb)
            tb.connect("toggled", self._on_tool_toggled, tid)
            tools_linked.append(tb)
            self._tool_buttons[tid] = tb
        self.studiobar.append(tools_linked)

        self.studiobar.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))

        # Pen / Markup Color Swatches
        color_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=3)
        self._color_buttons: list[Gtk.ToggleButton] = []
        first_cb = None
        for cname, hex_c, rgb_f in [
            ("Red", "#d22424", [0.82, 0.14, 0.14]),
            ("Blue", "#1d4ed8", [0.11, 0.31, 0.85]),
            ("Green", "#15803d", [0.08, 0.50, 0.24]),
            ("Orange", "#ea580c", [0.92, 0.35, 0.05]),
            ("Purple", "#7e22ce", [0.49, 0.13, 0.81]),
            ("Black", "#111827", [0.07, 0.09, 0.15]),
        ]:
            cb = Gtk.ToggleButton()
            cb.add_css_class("flat")
            cb.set_tooltip_text(f"Markup / Pen color: {cname}")
            dot_svg = (
                f'<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 16 16">'
                f'<circle cx="8" cy="8" r="5.5" fill="{hex_c}" stroke="#ffffff" stroke-width="1.2"/>'
                f'<circle cx="8" cy="8" r="6.2" fill="none" stroke="#94a3b8" stroke-width="0.9"/></svg>'
            ).encode("utf-8")
            try:
                gi.require_version("GdkPixbuf", "2.0")
                from gi.repository import GdkPixbuf
                ldr = GdkPixbuf.PixbufLoader.new_with_type("svg")
                ldr.set_size(28, 28)
                ldr.write(dot_svg)
                ldr.close()
                img = Gtk.Image.new_from_paintable(Gdk.Texture.new_for_pixbuf(ldr.get_pixbuf()))
                img.set_pixel_size(14)
                cb.set_child(img)
            except Exception:
                cb.set_label("●")
            if first_cb is None:
                first_cb = cb
                cb.set_active(True)
            else:
                cb.set_group(first_cb)
            cb.connect("toggled", self._on_color_toggled, rgb_f, cname)
            color_box.append(cb)
            self._color_buttons.append(cb)
        self.studiobar.append(color_box)

        self.studiobar.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))

        self.chk_snap = Gtk.CheckButton(label="Snap")
        self.chk_snap.set_active(True)
        self.chk_snap.set_tooltip_text("Snap Measure & Calibrate to vector corners, endpoints, and H/V axes")
        self.chk_snap.connect("toggled", lambda c: setattr(self, "snap_enabled", c.get_active()))
        self.studiobar.append(self.chk_snap)

        self.chk_overlays = Gtk.CheckButton(label="Overlays")
        self.chk_overlays.set_active(True)
        self.chk_overlays.set_tooltip_text("Show or hide live markup overlays")
        self.chk_overlays.connect("toggled", self._on_overlays_toggled)
        self.studiobar.append(self.chk_overlays)

        self.btn_lock_mk = Gtk.Button()
        self.btn_lock_mk.set_child(make_tool_icon("lock", 18))
        self.btn_lock_mk.add_css_class("flat")
        self.btn_lock_mk.add_css_class("folio-icon-btn")
        self.btn_lock_mk.set_tooltip_text("Lock / Unlock selected markup")
        self.btn_lock_mk.set_sensitive(False)
        self.btn_lock_mk.connect("clicked", lambda _b: self._toggle_lock_selected_markup())
        self.studiobar.append(self.btn_lock_mk)

        self.btn_del_mk = Gtk.Button()
        self.btn_del_mk.set_child(make_tool_icon("delete", 18))
        self.btn_del_mk.add_css_class("flat")
        self.btn_del_mk.add_css_class("folio-icon-btn")
        self.btn_del_mk.set_tooltip_text("Delete selected markup (Del)")
        self.btn_del_mk.set_sensitive(False)
        self.btn_del_mk.connect("clicked", lambda _b: self._delete_selected_markup())
        self.studiobar.append(self.btn_del_mk)

        sp_st = Gtk.Box()
        sp_st.set_hexpand(True)
        self.studiobar.append(sp_st)

        self.btn_save_rev = Gtk.Button()
        b_save_box = Gtk.Box(spacing=5)
        b_save_box.append(make_tool_icon("save", 18))
        b_save_box.append(Gtk.Label(label="Save"))
        self.btn_save_rev.set_child(b_save_box)
        self.btn_save_rev.add_css_class("flat")
        self.btn_save_rev.set_tooltip_text("Save overlays & apply staged redactions (Ctrl+S)")
        self.btn_save_rev.connect("clicked", lambda _b: self._on_save_revision(save_as=False))
        self.studiobar.append(self.btn_save_rev)

        self.btn_flatten = Gtk.Button()
        b_flat_box = Gtk.Box(spacing=5)
        b_flat_box.append(make_tool_icon("flatten", 18))
        b_flat_box.append(Gtk.Label(label="Flatten"))
        self.btn_flatten.set_child(b_flat_box)
        self.btn_flatten.add_css_class("flat")
        self.btn_flatten.set_tooltip_text("Burn overlays permanently into #layer annotations")
        self.btn_flatten.connect("clicked", lambda _b: self._on_flatten_markups())
        self.studiobar.append(self.btn_flatten)

        self.btn_sign = Gtk.Button()
        b_sign_box = Gtk.Box(spacing=5)
        b_sign_box.append(make_tool_icon("sign", 18))
        b_sign_box.append(Gtk.Label(label="Sign"))
        self.btn_sign.set_child(b_sign_box)
        self.btn_sign.add_css_class("flat")
        self.btn_sign.set_tooltip_text("Sign document with Ed25519")
        self.btn_sign.connect("clicked", lambda _b: self._on_sign_dialog(flatten=False))
        self.studiobar.append(self.btn_sign)

        root.append(self.studiobar)

        # Interactive Zero-JS Form Bar (shown only when document has forms/schema.json)
        self.form_bar = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        self.form_bar.set_margin_start(12)
        self.form_bar.set_margin_end(12)
        self.form_bar.set_margin_top(4)
        self.form_bar.set_margin_bottom(4)
        self.form_bar_lbl = Gtk.Label(
            label="Interactive Zero-JS Form — click any highlighted field to edit, or click a signature box to sign in-box"
        )
        self.form_bar_lbl.set_xalign(0)
        self.form_bar_lbl.set_hexpand(True)
        self.form_bar.append(self.form_bar_lbl)
        self.btn_flatten_form = Gtk.Button(label="Flatten Form Values")
        self.btn_flatten_form.add_css_class("suggested-action")
        self.btn_flatten_form.set_tooltip_text("Bake filled form values permanently into the page & semantic.json")
        self.btn_flatten_form.connect("clicked", lambda _b: self._on_flatten_forms())
        self.form_bar.append(self.btn_flatten_form)
        self.form_bar.set_visible(False)
        root.append(self.form_bar)

        # Main Stack
        self.root_stack = Gtk.Stack()
        self.root_stack.set_vexpand(True)
        self.root_stack.set_hexpand(True)
        root.append(self.root_stack)

        # 1. Welcome screen
        welcome = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        welcome.set_halign(Gtk.Align.CENTER)
        welcome.set_valign(Gtk.Align.CENTER)
        icon = Gtk.Image.new_from_icon_name("folio-reader")
        icon.set_pixel_size(84)
        welcome.append(icon)
        title = Gtk.Label()
        title.set_markup("<span size='xx-large' weight='bold'>Folio Studio</span>")
        welcome.append(title)
        sub = Gtk.Label(label="Drop a .folio or .folio.enc file here to view, mark up, redact, sign, or print.")
        sub.add_css_class("dim-label")
        welcome.append(sub)
        open_big = Gtk.Button(label="Open Folio File…")
        open_big.add_css_class("suggested-action")
        open_big.add_css_class("pill")
        open_big.set_halign(Gtk.Align.CENTER)
        open_big.connect("clicked", lambda _b: self._prompt_open_file())
        welcome.append(open_big)
        self.root_stack.add_named(welcome, "welcome")

        # 2. Document workspace
        self.paned = Gtk.Paned(orientation=Gtk.Orientation.HORIZONTAL)
        self.paned.set_position(210)
        self.paned.set_shrink_start_child(False)
        self.paned.set_shrink_end_child(False)

        # Sidebar (Visual Page Thumbnails + Add .folio + Markups + Layers + Binder)
        self.sidebar_scroll = Gtk.ScrolledWindow()
        self.sidebar_scroll.add_css_class("folio-sidebar")
        self.sidebar_scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        self.sidebar_scroll.set_size_request(195, -1)

        sidebar_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        sidebar_box.set_margin_top(10)
        sidebar_box.set_margin_bottom(12)
        sidebar_box.set_margin_start(10)
        sidebar_box.set_margin_end(10)

        # Pages header + Add .folio button
        pg_hdr_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
        lbl_pages = Gtk.Label(label="PAGES", xalign=0)
        lbl_pages.add_css_class("folio-section-title")
        lbl_pages.set_hexpand(True)
        btn_add_folio = Gtk.Button(label="+ .folio")
        btn_add_folio.set_tooltip_text("Add another .folio (Attach as Binder preserving signatures, or Merge pages)")
        btn_add_folio.add_css_class("flat")
        btn_add_folio.connect("clicked", lambda _b: self._on_add_folio())
        pg_hdr_row.append(lbl_pages)
        pg_hdr_row.append(btn_add_folio)
        sidebar_box.append(pg_hdr_row)

        hint_dnd = Gtk.Label(label="Drag thumbnails to reorder", xalign=0)
        hint_dnd.add_css_class("dim-label")
        hint_dnd.set_markup("<span size='small'>Drag thumbnails to reorder</span>")
        sidebar_box.append(hint_dnd)

        self.pages_list = Gtk.ListBox()
        self.pages_list.set_selection_mode(Gtk.SelectionMode.SINGLE)
        self.pages_list.add_css_class("navigation-sidebar")
        self.pages_list.connect("row-selected", self._on_sidebar_page_selected)
        sidebar_box.append(self.pages_list)

        # Allow dropping a .folio file directly onto the sidebar to attach or merge!
        side_drop = Gtk.DropTarget.new(Gio.File, Gdk.DragAction.COPY)
        side_drop.connect("drop", self._on_sidebar_drop_file)
        self.sidebar_scroll.add_controller(side_drop)

        self.markups_header = Gtk.Label(label="MARKUPS", xalign=0)
        self.markups_header.add_css_class("folio-section-title")
        self.markups_header.set_visible(False)
        sidebar_box.append(self.markups_header)

        self.markups_list = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.markups_list.set_visible(False)
        sidebar_box.append(self.markups_list)

        self.layers_header = Gtk.Label(label="LAYERS", xalign=0)
        self.layers_header.add_css_class("folio-section-title")
        self.layers_header.set_visible(False)
        sidebar_box.append(self.layers_header)

        self.layers_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.layers_box.set_visible(False)
        sidebar_box.append(self.layers_box)

        self.att_header = Gtk.Label(label="BINDER ATTACHMENTS", xalign=0)
        self.att_header.add_css_class("folio-section-title")
        self.att_header.set_visible(False)
        sidebar_box.append(self.att_header)

        self.att_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.att_box.set_visible(False)
        sidebar_box.append(self.att_box)

        self.sidebar_scroll.set_child(sidebar_box)
        self.paned.set_start_child(self.sidebar_scroll)

        # Content stack: Continuous Pages | Semantic Text | Inspector
        self.content_stack = Gtk.Stack()
        self.content_stack.set_hexpand(True)
        self.content_stack.set_vexpand(True)

        # Continuous Vertical Scroll Page Canvas
        self.canvas_scroll = Gtk.ScrolledWindow()
        self.canvas_scroll.add_css_class("folio-canvas-bg")
        self.canvas_scroll.set_hexpand(True)
        self.canvas_scroll.set_vexpand(True)
        self.canvas_scroll.get_vadjustment().connect("value-changed", self._on_vscroll_changed)

        scroll_ctrl = Gtk.EventControllerScroll.new(Gtk.EventControllerScrollFlags.VERTICAL)
        scroll_ctrl.connect("scroll", self._on_canvas_scroll)
        self.canvas_scroll.add_controller(scroll_ctrl)

        self.pages_canvas_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=20)
        self.pages_canvas_box.set_halign(Gtk.Align.CENTER)
        self.pages_canvas_box.set_valign(Gtk.Align.START)
        self.pages_canvas_box.set_margin_top(20)
        self.pages_canvas_box.set_margin_bottom(32)
        self.pages_canvas_box.set_margin_start(20)
        self.pages_canvas_box.set_margin_end(20)
        self.canvas_scroll.set_child(self.pages_canvas_box)
        self.content_stack.add_named(self.canvas_scroll, "pages")

        # Semantic Text view
        text_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        text_bar = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        text_bar.set_margin_top(6)
        text_bar.set_margin_start(12)
        text_bar.set_margin_end(12)
        self.chk_markdown = Gtk.CheckButton(label="Show Markdown syntax")
        self.chk_markdown.set_active(True)
        self.chk_markdown.connect("toggled", lambda _c: self._refresh_text_view())
        btn_copy_all = Gtk.Button(label="Copy All")
        btn_copy_all.connect("clicked", self._on_copy_all_text)
        text_bar.append(self.chk_markdown)
        sp2 = Gtk.Box()
        sp2.set_hexpand(True)
        text_bar.append(sp2)
        text_bar.append(btn_copy_all)
        text_box.append(text_bar)

        text_scroll = Gtk.ScrolledWindow()
        text_scroll.set_vexpand(True)
        self.text_view = Gtk.TextView()
        self.text_view.set_editable(False)
        self.text_view.set_wrap_mode(Gtk.WrapMode.WORD_CHAR)
        self.text_view.set_left_margin(24)
        self.text_view.set_right_margin(24)
        self.text_view.set_top_margin(16)
        self.text_view.set_bottom_margin(24)
        text_scroll.set_child(self.text_view)
        text_box.append(text_scroll)
        self.content_stack.add_named(text_box, "text")

        # Inspector view
        insp_scroll = Gtk.ScrolledWindow()
        insp_scroll.set_vexpand(True)
        self.inspector_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        self.inspector_box.set_margin_top(18)
        self.inspector_box.set_margin_bottom(24)
        self.inspector_box.set_margin_start(24)
        self.inspector_box.set_margin_end(24)
        insp_scroll.set_child(self.inspector_box)
        self.content_stack.add_named(insp_scroll, "inspector")

        self.paned.set_end_child(self.content_stack)
        self.root_stack.add_named(self.paned, "document")
        self.root_stack.set_visible_child_name("welcome")

        self.status_label = Gtk.Label(label="Ready", xalign=0)
        self.status_label.add_css_class("folio-status-bar")
        root.append(self.status_label)

    def _register_actions(self):
        for name, cb in [
            ("import-odt", lambda *_: self._on_import_odt()),
            ("save-rev", lambda *_: self._on_save_revision(save_as=False)),
            ("save-as", lambda *_: self._on_save_revision(save_as=True)),
            ("add-folio", lambda *_: self._on_add_folio()),
            ("flatten", lambda *_: self._on_flatten_markups()),
            ("redact-text", lambda *_: self._on_redact_text_dialog()),
            ("sign", lambda *_: self._on_sign_dialog(flatten=False)),
            ("flatten-sign", lambda *_: self._on_sign_dialog(flatten=True)),
            ("encrypt", lambda *_: self._on_encrypt_dialog()),
            ("print", lambda *_: self._on_print()),
            ("export-png", self._on_export_png),
            ("export-pdf", lambda *_: self._on_export_pdf()),
            ("export-pwg", lambda *_: self._on_export_pwg()),
            ("export-md", lambda *_: self._on_export_text(markdown=True)),
            ("export-txt", lambda *_: self._on_export_text(markdown=False)),
        ]:
            act = Gio.SimpleAction.new(name, None)
            act.connect("activate", cb)
            self.add_action(act)

    def _set_status(self, msg: str):
        self.status_label.set_text(msg)

    def _mark_dirty(self, dirty: bool = True):
        self.doc_dirty = dirty
        if self.doc_info:
            title = self.doc_info.get("title") or os.path.basename(self.current_path or "")
            star = " *" if self.doc_dirty else ""
            self.set_title(f"{title}{star} — Folio Studio")
        if dirty:
            self.btn_save_rev.add_css_class("suggested-action")
        else:
            self.btn_save_rev.remove_css_class("suggested-action")

    def _setup_dnd(self):
        drop = Gtk.DropTarget.new(Gio.File, Gdk.DragAction.COPY)
        drop.connect("drop", self._on_drop_file)
        self.add_controller(drop)

    def _on_drop_file(self, _target, value, _x, _y):
        if isinstance(value, Gio.File) and value.get_path():
            path = value.get_path()
            if path.lower().endswith(".odt"):
                self._import_odt_path(path)
            else:
                self.open_document(path)
            return True
        return False

    def _on_import_odt(self):
        dlg = Gtk.FileChooserNative.new(
            "Import OpenDocument Text (.odt)", self, Gtk.FileChooserAction.OPEN, "Import", "Cancel"
        )
        flt = Gtk.FileFilter()
        flt.set_name("OpenDocument Text (*.odt)")
        flt.add_pattern("*.odt")
        dlg.add_filter(flt)

        def on_resp(d, resp):
            if resp == Gtk.ResponseType.ACCEPT and d.get_file() and d.get_file().get_path():
                self._import_odt_path(d.get_file().get_path())
            d.destroy()

        dlg.connect("response", on_resp)
        self._active_dialog = dlg
        dlg.show()

    def _import_odt_path(self, odt_path: str):
        out_path = str(Path(odt_path).with_suffix(".folio"))
        res = self.engine.import_odt(odt_path, out_path)
        if not res.get("ok"):
            self._show_message("ODT Import Failed", res.get("error", "Unknown error"), error=True)
            return
        self._apply_doc_info(res, out_path, keep_page=False)
        self._set_status(f"Imported {os.path.basename(odt_path)} -> {os.path.basename(out_path)}")
        GLib.idle_add(self._auto_fit_on_open)

    def _on_sidebar_drop_file(self, _target, value, _x, _y):
        if not self.doc_info:
            return self._on_drop_file(_target, value, _x, _y)
        if isinstance(value, Gio.File) and value.get_path():
            path = value.get_path()
            if path.lower().endswith(".folio"):
                self._prompt_attach_or_merge(path)
                return True
        return False

    def _setup_shortcuts(self):
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.set_propagation_phase(Gtk.PropagationPhase.CAPTURE)
        key_ctrl.connect("key-pressed", self._on_key_pressed)
        self.add_controller(key_ctrl)

    def _on_key_pressed(self, _ctrl, keyval, _keycode, state):
        ctrl = bool(state & Gdk.ModifierType.CONTROL_MASK)

        # Direct inline typing inside TextBox / Callout
        if 0 <= self.editing_markup < len(self.markups):
            m = self.markups[self.editing_markup]
            pg_idx = m.get("page", 1) - 1
            if keyval in (Gdk.KEY_Escape, Gdk.KEY_Return, Gdk.KEY_KP_Enter):
                self.editing_markup = -1
                self._composite_page(pg_idx)
                self._refresh_markups_sidebar()
                self._set_status("Finished editing note")
                return True
            if keyval == Gdk.KEY_BackSpace:
                if m.get("text"):
                    m["text"] = m["text"][:-1]
                    self._mark_dirty(True)
                    self._composite_page(pg_idx)
                return True
            if not ctrl:
                uni = Gdk.keyval_to_unicode(keyval)
                if uni >= 32:
                    m["text"] = m.get("text", "") + chr(uni)
                    self._mark_dirty(True)
                    self._composite_page(pg_idx)
                    return True
            return False

        if ctrl and keyval in (Gdk.KEY_o, Gdk.KEY_O):
            self._prompt_open_file()
            return True
        if ctrl and keyval in (Gdk.KEY_s, Gdk.KEY_S) and self.doc_info:
            self._on_save_revision(save_as=False)
            return True
        if ctrl and keyval in (Gdk.KEY_p, Gdk.KEY_P) and self.doc_info:
            self._on_print()
            return True
        if ctrl and keyval in (Gdk.KEY_f, Gdk.KEY_F):
            self.search_toggle.set_active(not self.search_toggle.get_active())
            return True
        if ctrl and keyval in (Gdk.KEY_plus, Gdk.KEY_equal, Gdk.KEY_KP_Add):
            self.adjust_zoom(0.2)
            return True
        if ctrl and keyval in (Gdk.KEY_minus, Gdk.KEY_KP_Subtract):
            self.adjust_zoom(-0.2)
            return True
        if ctrl and keyval in (Gdk.KEY_0, Gdk.KEY_KP_0):
            self.set_zoom(1.0)
            return True
        if keyval == Gdk.KEY_Escape:
            if self.search_bar.get_search_mode():
                self.search_toggle.set_active(False)
                return True
            if self.active_tool != "select":
                self._tool_buttons["select"].set_active(True)
                return True
            if self.selected_markup >= 0:
                pg = self.markups[self.selected_markup].get("page", 1) - 1
                self.selected_markup = -1
                self._update_markup_buttons()
                self._composite_page(pg)
                return True

        focus = self.get_focus()
        in_entry = isinstance(focus, (Gtk.Entry, Gtk.SearchEntry, Gtk.Text, Gtk.SpinButton))
        if self.doc_info and not in_entry and self.content_stack.get_visible_child_name() == "pages":
            if keyval in (Gdk.KEY_Delete, Gdk.KEY_BackSpace) and self.selected_markup >= 0:
                self._delete_selected_markup()
                return True
        return False

    def _on_toggle_sidebar(self, btn):
        self.sidebar_scroll.set_visible(btn.get_active())

    def _set_view_mode(self, mode: str):
        self.content_stack.set_visible_child_name(mode)
        if self.doc_info:
            self.studiobar.set_visible(mode == "pages")

    def _on_tool_toggled(self, btn, tool_id: str):
        if btn.get_active():
            self.active_tool = tool_id
            prev_ed = self.editing_markup
            self.editing_markup = -1
            if tool_id != "select":
                prev_sel = self.selected_markup
                self.selected_markup = -1
                self._update_markup_buttons()
                if 0 <= prev_sel < len(self.markups):
                    self._composite_page(self.markups[prev_sel].get("page", 1) - 1)
            elif 0 <= prev_ed < len(self.markups):
                self._composite_page(self.markups[prev_ed].get("page", 1) - 1)
            cursor = Gdk.Cursor.new_from_name("default" if tool_id == "select" else "crosshair")
            for pic in self.page_pictures:
                pic.set_cursor(cursor)
            self._set_status(f"Tool: {tool_id.capitalize()}")

    def _update_markup_buttons(self):
        has_sel = 0 <= self.selected_markup < len(self.markups)
        if has_sel:
            locked = bool(self.markups[self.selected_markup].get("locked", False))
            self.btn_lock_mk.set_sensitive(True)
            self.btn_lock_mk.set_tooltip_text("Unlock selected markup" if locked else "Soft-lock selected markup")
            self.btn_del_mk.set_sensitive(not locked)
        else:
            self.btn_lock_mk.set_sensitive(False)
            self.btn_del_mk.set_sensitive(False)

    def _toggle_lock_selected_markup(self):
        if 0 <= self.selected_markup < len(self.markups):
            m = self.markups[self.selected_markup]
            m["locked"] = not bool(m.get("locked", False))
            if m["locked"] and self.editing_markup == self.selected_markup:
                self.editing_markup = -1
            self._mark_dirty(True)
            self._update_markup_buttons()
            self._refresh_markups_sidebar()
            self._composite_page(m.get("page", 1) - 1)

    def _on_color_toggled(self, btn, rgb_f: list[float], cname: str):
        if btn.get_active():
            self.active_color = list(rgb_f)
            if 0 <= self.selected_markup < len(self.markups):
                m = self.markups[self.selected_markup]
                if not m.get("locked", False) and m.get("kind") not in ("highlight", "redact"):
                    m["color"] = list(rgb_f)
                    self._mark_dirty(True)
                    self._composite_page(m.get("page", 1) - 1)
            self._set_status(f"Color: {cname}")

    def _on_overlays_toggled(self, chk):
        self.show_overlays = chk.get_active()
        for i in range(len(self.page_pictures)):
            if i in self._page_cache:
                self._composite_page(i)

    def _on_search_toggled(self, btn):
        active = btn.get_active()
        self.search_bar.set_search_mode(active)
        if active:
            self.search_entry.grab_focus()
        else:
            self.search_query = ""
            self.search_matches = []
            self.search_idx = -1
            self.search_count_lbl.set_text("")
            if self.doc_info:
                for i in list(self._page_cache.keys()):
                    self._composite_page(i)

    # ---------- File Open, Passphrase & State Hydration ----------

    def _prompt_open_file(self):
        dialog = Gtk.FileChooserNative.new(
            "Open Folio Document", self, Gtk.FileChooserAction.OPEN, "Open", "Cancel"
        )
        flt = Gtk.FileFilter()
        flt.set_name("Folio & ODT Documents (*.folio, *.folio.enc, *.enc, *.odt)")
        flt.add_pattern("*.folio")
        flt.add_pattern("*.folio.enc")
        flt.add_pattern("*.enc")
        flt.add_pattern("*.odt")
        dialog.add_filter(flt)
        flt_all = Gtk.FileFilter()
        flt_all.set_name("All Files")
        flt_all.add_pattern("*")
        dialog.add_filter(flt_all)

        def on_resp(dlg, resp):
            if resp == Gtk.ResponseType.ACCEPT:
                gf = dlg.get_file()
                if gf and gf.get_path():
                    self.open_document(gf.get_path())
            dlg.destroy()

        dialog.connect("response", on_resp)
        self._active_dialog = dialog
        dialog.show()

    def _prompt_passphrase(self, path: str, error_msg: str | None = None):
        dlg = Gtk.Window(
            title="Decrypt Folio Archive", transient_for=self, modal=True, resizable=False
        )
        dlg.set_default_size(400, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        box.set_margin_top(18)
        box.set_margin_bottom(18)
        box.set_margin_start(20)
        box.set_margin_end(20)
        dlg.set_child(box)

        box.append(Gtk.Label(label=f"Enter passphrase to unlock {os.path.basename(path)}:", xalign=0, wrap=True))
        if error_msg:
            err = Gtk.Label(xalign=0, wrap=True)
            err.set_markup(f"<span foreground='#e53935'>{GLib.markup_escape_text(error_msg)}</span>")
            box.append(err)

        entry = Gtk.PasswordEntry()
        entry.set_show_peek_icon(True)
        entry.set_hexpand(True)
        box.append(entry)

        btn_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        btn_row.set_halign(Gtk.Align.END)
        btn_cancel = Gtk.Button(label="Cancel")
        btn_unlock = Gtk.Button(label="Unlock")
        btn_unlock.add_css_class("suggested-action")
        btn_row.append(btn_cancel)
        btn_row.append(btn_unlock)
        box.append(btn_row)

        def submit(*_args):
            pw = entry.get_text()
            dlg.close()
            self.open_document(path, passphrase=pw)

        btn_cancel.connect("clicked", lambda _b: dlg.close())
        btn_unlock.connect("clicked", submit)
        entry.connect("activate", submit)

        kc = Gtk.EventControllerKey()
        kc.connect("key-pressed", lambda _c, kv, _k, _s: (dlg.close(), True)[1] if kv == Gdk.KEY_Escape else False)
        dlg.add_controller(kc)
        self._passphrase_win = dlg
        dlg.present()
        entry.grab_focus()

    def _show_message(self, title: str, message: str, error: bool = False):
        dlg = Gtk.MessageDialog(
            transient_for=self,
            modal=True,
            message_type=Gtk.MessageType.ERROR if error else Gtk.MessageType.INFO,
            buttons=Gtk.ButtonsType.OK,
            text=title,
            secondary_text=message,
        )
        dlg.connect("response", lambda d, _r: d.destroy())
        dlg.present()

    def _apply_doc_info(self, info: dict, path: str, keep_page: bool = False):
        self.doc_info = info
        self.current_path = path
        n_pages = len(info.get("pages", []))
        self.current_page = max(0, min(self.current_page, max(0, n_pages - 1))) if keep_page else 0
        self.hidden_layers.clear()
        self.markups = list(info.get("markups", []))
        self.form_values = {}
        self.form_computed = {}
        self.form_errors = []
        has_forms = bool(info.get("forms"))
        self.form_bar.set_visible(has_forms)
        if has_forms:
            # Auto-seed initial field values from overlapping semantic nodes so formulas work on the first edit
            nodes = info.get("nodes", [])
            for fld in info.get("forms", []):
                fid = fld.get("id", "")
                ftype = fld.get("type", "text")
                if ftype == "signature_box" or fld.get("formula"):
                    continue
                bx, by, bw, bh = fld.get("bbox", [0, 0, 0, 0])
                pg = fld.get("page", 1)
                matched = []
                for nd in nodes:
                    if nd.get("page") != pg:
                        continue
                    nx, ny, nw, nh = nd.get("x", 0.0), nd.get("y", 0.0), nd.get("w", 0.0), nd.get("h", 0.0)
                    cx, cy = nx + nw * 0.5, ny + nh * 0.5
                    if (bx - 1.5 <= cx <= bx + bw + 1.5) and (by - 1.5 <= cy <= by + bh + 1.5):
                        t = (nd.get("text") or "").strip()
                        if t:
                            matched.append(t)
                if matched:
                    raw = " ".join(matched).strip()
                    if ftype == "checkbox":
                        self.form_values[fid] = "true" if raw.upper() in ("X", "✓", "TRUE", "YES", "1") else "false"
                    elif ftype == "number":
                        cleaned = raw.replace("$", "").replace(",", "").strip()
                        self.form_values[fid] = cleaned
                    else:
                        self.form_values[fid] = raw
                elif ftype == "checkbox":
                    self.form_values[fid] = "false"

            ev = self.engine.eval_forms(self.form_values)
            if ev.get("ok"):
                self.form_computed = ev.get("computed", {})
                self.form_errors = ev.get("errors", [])

            editable_cnt = sum(1 for f in info.get("forms", []) if f.get("type") != "signature_box")
            is_signed = bool(info.get("signatures"))
            self.btn_flatten_form.set_visible(editable_cnt > 0 and not is_signed)
            if is_signed:
                self.form_bar_lbl.set_label(
                    "Signed document — form fields are locked read-only (unsigned signature boxes remain signable)."
                )
            elif self.form_errors:
                self.form_bar_lbl.set_label(
                    f"Form: {len(self.form_errors)} notice(s) — {self.form_errors[0].get('message', '')}"
                )
            else:
                self.form_bar_lbl.set_label(
                    f"Interactive Zero-JS Form ({len(info.get('forms', []))} fields) — click any field to edit or signature box to draw & sign"
                )
        self.selected_markup = -1
        self.editing_markup = -1
        self._update_markup_buttons()
        self._page_cache.clear()
        self._mark_dirty(False)

        self.toolbar.set_visible(True)
        self.studiobar.set_visible(self.content_stack.get_visible_child_name() == "pages")
        self.export_btn.set_sensitive(True)
        self.root_stack.set_visible_child_name("document")

        self.enc_badge.set_visible(bool(info.get("encrypted")))
        sigs = info.get("signatures", [])
        sig_note = f" • {len(sigs)} sig" + ("s" if len(sigs) != 1 else "") if sigs else ""
        self.trust_badge.remove_css_class("folio-badge-valid")
        self.trust_badge.remove_css_class("folio-badge-invalid")
        if info.get("valid"):
            self.trust_badge.set_label(f"Valid Folio v{info.get('folio', '1.0')}{sig_note}")
            self.trust_badge.add_css_class("folio-badge-valid")
        else:
            n_err = sum(1 for i in info.get("issues", []) if i.get("severity") == "error")
            self.trust_badge.set_label(f"Invalid ({n_err} error{'s' if n_err != 1 else ''})")
            self.trust_badge.add_css_class("folio-badge-invalid")

        self._updating_page_spin = True
        self.page_spin.set_range(1, max(1, n_pages))
        self.page_spin.set_value(self.current_page + 1)
        self._updating_page_spin = False
        self.page_total_lbl.set_text(f"/ {n_pages}")

        self._rebuild_continuous_pages()
        self._populate_sidebar()
        self._refresh_text_view()
        self._populate_inspector()
        self._schedule_progressive_renders()
        if keep_page and self.current_page > 0:
            GLib.idle_add(lambda: (self.go_to_page(self.current_page), False)[1])

    def open_document(self, path: str, passphrase: str = ""):
        if path.lower().endswith(".odt"):
            self._import_odt_path(path)
            return
        info = self.engine.open_file(path, passphrase)
        if not info.get("ok"):
            if info.get("needs_passphrase"):
                err = info.get("error") if passphrase else None
                self._prompt_passphrase(path, error_msg=err)
                return
            self._show_message("Failed to open Folio file", info.get("error", "Unknown error"), error=True)
            return

        self.search_query = ""
        self.search_matches = []
        self.search_idx = -1
        self.search_entry.set_text("")
        self.search_count_lbl.set_text("")
        self._apply_doc_info(info, path, keep_page=False)
        self._set_status(f"Opened {os.path.basename(path)} ({len(info.get('pages', []))} page(s))")
        GLib.idle_add(self._auto_fit_on_open)

    def _auto_fit_on_open(self):
        if self.doc_info and self.canvas_scroll.get_width() > 200:
            self.fit_to_width()
        return False

    def _on_canvas_scroll(self, ctrl, _dx, dy):
        state = ctrl.get_current_event_state()
        if state & Gdk.ModifierType.CONTROL_MASK:
            self.adjust_zoom(-0.15 if dy > 0 else 0.15)
            return True
        return False

    # ---------- Continuous Page Stack & Progressive Rendering ----------

    def _clear_box(self, box):
        child = box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            box.remove(child)
            child = nxt

    def _rebuild_continuous_pages(self):
        self._clear_box(self.pages_canvas_box)
        self.page_pictures = []
        self._px_per_mm = (BASE_DPI * self.zoom) / 25.4
        cursor = Gdk.Cursor.new_from_name("default" if self.active_tool == "select" else "crosshair")

        for idx, p in enumerate(self.doc_info.get("pages", [])):
            w_px = max(100, int(round(p.get("width_mm", 210.0) * self._px_per_mm)))
            h_px = max(100, int(round(p.get("height_mm", 297.0) * self._px_per_mm)))
            pic = Gtk.Picture()
            pic.set_can_shrink(False)
            pic.set_halign(Gtk.Align.CENTER)
            pic.set_size_request(w_px, h_px)
            pic.add_css_class("folio-page-frame")
            pic.set_cursor(cursor)

            click_g = Gtk.GestureClick()
            click_g.set_button(1)
            click_g.connect("pressed", self._on_page_click, idx)
            pic.add_controller(click_g)

            drag_g = Gtk.GestureDrag()
            drag_g.set_button(1)
            drag_g.connect("drag-begin", self._on_drag_begin, idx)
            drag_g.connect("drag-update", self._on_drag_update, idx)
            drag_g.connect("drag-end", self._on_drag_end, idx)
            pic.add_controller(drag_g)

            motion_c = Gtk.EventControllerMotion()
            motion_c.connect("motion", self._on_page_motion, idx)
            pic.add_controller(motion_c)

            self.pages_canvas_box.append(pic)
            self.page_pictures.append(pic)

    def _schedule_progressive_renders(self):
        self._render_queue_gen += 1
        gen = self._render_queue_gen
        n = len(self.page_pictures)
        if n == 0:
            return
        # Prioritize current page first, then remaining pages, then thumbnails
        order = [self.current_page] + [i for i in range(n) if i != self.current_page]
        page_iter = iter(order)
        thumb_iter = iter(range(n))

        def step():
            if gen != self._render_queue_gen or not self.doc_info:
                return False
            try:
                pidx = next(page_iter)
                self._ensure_page_rendered(pidx)
                return True
            except StopIteration:
                pass
            try:
                tidx = next(thumb_iter)
                self._render_thumbnail(tidx)
                return True
            except StopIteration:
                return False

        GLib.idle_add(step)

    def _ensure_page_rendered(self, page_idx: int):
        if not self.doc_info or not (0 <= page_idx < len(self.page_pictures)):
            return
        dpi = BASE_DPI * self.zoom
        self._px_per_mm = dpi / 25.4
        key = (page_idx, round(dpi, 2), tuple(sorted(self.hidden_layers)))
        cached = self._page_cache.get(page_idx)
        if not cached or cached[0] != key:
            buf, w, h = self.engine.render_page(page_idx, dpi, self.hidden_layers)
            if buf is None:
                return
            self._page_cache[page_idx] = (key, buf, w, h)
        self._composite_page(page_idx)

    def _render_thumbnail(self, page_idx: int):
        if not self.doc_info or not (0 <= page_idx < len(self._thumb_pictures)):
            return
        p = self.doc_info["pages"][page_idx]
        w_in = max(1.0, p.get("width_mm", 210.0) / 25.4)
        thumb_dpi = max(10.0, min(26.0, 128.0 / w_in))
        buf, w, h = self.engine.render_page(page_idx, thumb_dpi, self.hidden_layers)
        if buf is None:
            return
        gbytes = GLib.Bytes.new(buf)
        tex = Gdk.MemoryTexture.new(w, h, Gdk.MemoryFormat.R8G8B8A8, gbytes, w * 4)
        tp = self._thumb_pictures[page_idx]
        tp.set_paintable(tex)
        tp.set_size_request(w, h)

    def _on_vscroll_changed(self, vadj):
        if self._programmatic_scroll or not self.page_pictures:
            return
        val = vadj.get_value() + vadj.get_page_size() * 0.25
        y_acc = 20.0
        found = 0
        for idx, pic in enumerate(self.page_pictures):
            h = pic.get_height() or pic.get_size_request()[1]
            if val < y_acc + h + 20:
                found = idx
                break
            y_acc += h + 20
            found = idx
        if found != self.current_page:
            self.current_page = found
            self._updating_page_spin = True
            self.page_spin.set_value(found + 1)
            self._updating_page_spin = False
            n = len(self.page_pictures)
            self.btn_prev.set_sensitive(found > 0)
            self.btn_next.set_sensitive(found < n - 1)
            row = self.pages_list.get_row_at_index(found)
            if row is not None and self.pages_list.get_selected_row() != row:
                self._programmatic_scroll = True
                self.pages_list.select_row(row)
                self._programmatic_scroll = False

    def _on_page_spin_changed(self, spin):
        if self._updating_page_spin or not self.doc_info:
            return
        self.go_to_page(spin.get_value_as_int() - 1)

    def go_to_page(self, page_idx: int):
        if not self.doc_info or not self.page_pictures:
            return
        n_pages = len(self.page_pictures)
        page_idx = max(0, min(page_idx, n_pages - 1))
        self.current_page = page_idx

        self._updating_page_spin = True
        self.page_spin.set_value(page_idx + 1)
        self._updating_page_spin = False
        self.btn_prev.set_sensitive(page_idx > 0)
        self.btn_next.set_sensitive(page_idx < n_pages - 1)

        row = self.pages_list.get_row_at_index(page_idx)
        if row is not None and self.pages_list.get_selected_row() != row:
            self._programmatic_scroll = True
            self.pages_list.select_row(row)
            self._programmatic_scroll = False

        self._ensure_page_rendered(page_idx)

        # Scroll continuous canvas to target page
        y_target = 0.0
        for i in range(page_idx):
            h = self.page_pictures[i].get_height() or self.page_pictures[i].get_size_request()[1]
            y_target += h + 20.0
        vadj = self.canvas_scroll.get_vadjustment()
        if vadj:
            self._programmatic_scroll = True
            vadj.set_value(y_target)
            GLib.idle_add(lambda: (setattr(self, "_programmatic_scroll", False), False)[1])

    def set_zoom(self, zoom: float):
        self.zoom = max(0.3, min(4.0, round(zoom, 2)))
        self.btn_zreset.set_label(f"{int(round(self.zoom * 100))}%")
        if self.doc_info:
            self._page_cache.clear()
            self._px_per_mm = (BASE_DPI * self.zoom) / 25.4
            for idx, p in enumerate(self.doc_info.get("pages", [])):
                w_px = max(100, int(round(p.get("width_mm", 210.0) * self._px_per_mm)))
                h_px = max(100, int(round(p.get("height_mm", 297.0) * self._px_per_mm)))
                if idx < len(self.page_pictures):
                    self.page_pictures[idx].set_size_request(w_px, h_px)
            self._schedule_progressive_renders()

    def adjust_zoom(self, delta: float):
        self.set_zoom(self.zoom + delta)

    def fit_to_width(self):
        if not self.doc_info:
            return
        pages = self.doc_info.get("pages", [])
        if not pages:
            return
        w_mm = pages[self.current_page].get("width_mm", 210.0)
        avail_w = max(200, self.canvas_scroll.get_width() - 64)
        base_px = (w_mm / 25.4) * BASE_DPI
        if base_px > 0:
            self.set_zoom(avail_w / base_px)

    def fit_to_page(self):
        if not self.doc_info:
            return
        pages = self.doc_info.get("pages", [])
        if not pages:
            return
        p = pages[self.current_page]
        avail_w = max(200, self.canvas_scroll.get_width() - 64)
        avail_h = max(200, self.canvas_scroll.get_height() - 64)
        base_w = (p.get("width_mm", 210.0) / 25.4) * BASE_DPI
        base_h = (p.get("height_mm", 297.0) / 25.4) * BASE_DPI
        if base_w > 0 and base_h > 0:
            self.set_zoom(min(avail_w / base_w, avail_h / base_h))

    # ---------- Sidebar: Visual Thumbnails with Drag-and-Drop Reorder ----------

    def _populate_sidebar(self):
        while True:
            row = self.pages_list.get_row_at_index(0)
            if row is None:
                break
            self.pages_list.remove(row)
        self._thumb_pictures = []

        for idx, p in enumerate(self.doc_info.get("pages", [])):
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            box.set_halign(Gtk.Align.CENTER)
            box.set_margin_top(6)
            box.set_margin_bottom(6)

            w_mm = p.get("width_mm", 210.0)
            h_mm = p.get("height_mm", 297.0)
            tw = 128
            th = max(60, int(round(tw * (h_mm / max(1.0, w_mm)))))

            tpic = Gtk.Picture()
            tpic.set_can_shrink(False)
            tpic.set_size_request(tw, th)
            tpic.add_css_class("folio-thumb-frame")
            box.append(tpic)
            self._thumb_pictures.append(tpic)

            sc = f" (1:{int(p['scale'])})" if p.get("scale") else ""
            cap = Gtk.Label(label=f"Page {idx + 1}{sc}")
            cap.set_markup(f"<span size='small' weight='bold'>Page {idx + 1}{GLib.markup_escape_text(sc)}</span>")
            box.append(cap)

            row = Gtk.ListBoxRow()
            row.set_child(box)

            # Drag-and-drop source (page index string)
            drag_src = Gtk.DragSource()
            drag_src.set_actions(Gdk.DragAction.MOVE)
            drag_src.connect("prepare", lambda _s, _x, _y, i=idx: Gdk.ContentProvider.new_for_value(f"folio-page:{i}"))
            row.add_controller(drag_src)

            # Drag-and-drop target (reorder page!)
            drop_tgt = Gtk.DropTarget.new(GObject.TYPE_STRING, Gdk.DragAction.MOVE)
            drop_tgt.connect("drop", self._on_thumb_drop, idx)
            row.add_controller(drop_tgt)

            self.pages_list.append(row)

        self._refresh_markups_sidebar()

        # Layers
        self._clear_box(self.layers_box)
        layers = self.doc_info.get("layers", [])
        self.layers_header.set_visible(bool(layers))
        self.layers_box.set_visible(bool(layers))
        for layer in layers:
            chk = Gtk.CheckButton(label=layer)
            chk.set_active(layer not in self.hidden_layers)
            chk.connect("toggled", self._on_layer_toggled, layer)
            self.layers_box.append(chk)

        # Binder Attachments
        self._clear_box(self.att_box)
        atts = self.doc_info.get("attachments", [])
        self.att_header.set_visible(bool(atts))
        self.att_box.set_visible(bool(atts))
        for att in atts:
            ap = att["path"] if isinstance(att, dict) else att
            badge = f" ({att.get('sig_count', 0)} sig)" if isinstance(att, dict) and att.get("sig_count") else ""
            btn = Gtk.Button(label=os.path.basename(ap) + badge)
            btn.set_tooltip_text(f"Open embedded binder attachment: {ap}")
            btn.connect("clicked", self._on_open_attachment, ap)
            self.att_box.append(btn)

    def _on_thumb_drop(self, _target, value, _x, _y, to_idx: int):
        if isinstance(value, str) and value.startswith("folio-page:"):
            from_idx = int(value.split(":", 1)[1])
            if from_idx != to_idx:
                self._reorder_page(from_idx, to_idx)
                return True
        return False

    def _reorder_page(self, from_idx: int, to_idx: int):
        if not self.doc_info or not self.engine.reorder_page(from_idx, to_idx):
            return
        pages = self.doc_info["pages"]
        pages.insert(to_idx, pages.pop(from_idx))
        for m in self.markups:
            idx0 = m.get("page", 1) - 1
            if idx0 == from_idx:
                m["page"] = to_idx + 1
            elif from_idx < to_idx and from_idx < idx0 <= to_idx:
                m["page"] = idx0
            elif from_idx > to_idx and to_idx <= idx0 < from_idx:
                m["page"] = idx0 + 2
        self.current_page = to_idx
        self._page_cache.clear()
        self._mark_dirty(True)
        self._rebuild_continuous_pages()
        self._populate_sidebar()
        self._schedule_progressive_renders()
        GLib.idle_add(lambda: (self.go_to_page(to_idx), False)[1])
        self._set_status(f"Moved page {from_idx + 1} to position {to_idx + 1} (click Save to write)")

    def _refresh_markups_sidebar(self):
        self._clear_box(self.markups_list)
        has_m = bool(self.markups)
        self.markups_header.set_visible(has_m)
        self.markups_list.set_visible(has_m)
        for idx, m in enumerate(self.markups):
            kind = m.get("kind", "textbox").capitalize()
            pg = m.get("page", 1)
            snippet = (m.get("text") or "").strip().replace("\n", " ")
            if len(snippet) > 18:
                snippet = snippet[:17] + "…"
            lbl_txt = f"P{pg} {kind}" + (f": {snippet}" if snippet else "")
            if m.get("locked"):
                lbl_txt = "🔒 " + lbl_txt
            btn = Gtk.Button(label=lbl_txt)
            btn.set_has_frame(idx == self.selected_markup)
            btn.connect("clicked", self._on_select_markup_from_list, idx)
            self.markups_list.append(btn)

    def _on_select_markup_from_list(self, _btn, idx: int):
        if 0 <= idx < len(self.markups):
            prev_pg = self.markups[self.selected_markup].get("page", 1) - 1 if 0 <= self.selected_markup < len(self.markups) else -1
            self.selected_markup = idx
            self.editing_markup = -1
            self._update_markup_buttons()
            target_pg = self.markups[idx].get("page", 1) - 1
            if prev_pg >= 0 and prev_pg != target_pg:
                self._composite_page(prev_pg)
            self.go_to_page(target_pg)
            self._composite_page(target_pg)
            self._refresh_markups_sidebar()

    def _on_sidebar_page_selected(self, _listbox, row):
        if self._programmatic_scroll or row is None:
            return
        idx = row.get_index()
        if idx != self.current_page:
            self.go_to_page(idx)

    def _on_layer_toggled(self, chk, layer_name: str):
        if chk.get_active():
            self.hidden_layers.discard(layer_name)
        else:
            self.hidden_layers.add(layer_name)
        self._page_cache.clear()
        self._schedule_progressive_renders()

    def _on_open_attachment(self, _btn, att_path: str):
        tmp_dir = tempfile.mkdtemp(prefix="folio_att_")
        out_path = os.path.join(tmp_dir, os.path.basename(att_path))
        if not self.engine.extract_attachment(att_path, out_path):
            self._show_message("Attachment Error", self.engine.last_error(), error=True)
            return
        app = self.get_application()
        if app:
            win = FolioReaderWindow(app, app.lib_path)
            win.present()
            win.open_document(out_path)

    # ---------- Markup Drawing & Compositing ----------

    def _draw_arrowhead(self, draw, x1, y1, x2, y2, color, width=2):
        draw.line([(x1, y1), (x2, y2)], fill=color, width=width)
        ang = math.atan2(y2 - y1, x2 - x1)
        ah = 11.0
        p1 = (x2 - ah * math.cos(ang - 0.45), y2 - ah * math.sin(ang - 0.45))
        p2 = (x2 - ah * math.cos(ang + 0.45), y2 - ah * math.sin(ang + 0.45))
        draw.polygon([(x2, y2), p1, p2], fill=color)

    def _draw_grip(self, draw, cx: float, cy: float):
        draw.rectangle([cx - 4, cy - 4, cx + 4, cy + 4], fill=(255, 255, 255, 255), outline=(29, 78, 216, 255), width=2)

    def _draw_markup_pil(self, img: "Image.Image", overlay: "Image.Image", m: dict, selected: bool, editing: bool = False):
        ppm = self._px_per_mm
        draw = ImageDraw.Draw(overlay)
        x1, y1, x2, y2 = [v * ppm for v in m["rect"]]
        rx0, ry0 = min(x1, x2), min(y1, y2)
        rx1, ry1 = max(x1, x2), max(y1, y2)
        rw, rh = max(6.0, rx1 - rx0), max(6.0, ry1 - ry0)
        kind = m.get("kind", "textbox")

        if kind == "highlight":
            ix0, iy0 = max(0, int(rx0)), max(0, int(ry0))
            ix1, iy1 = min(img.width, int(rx1)), min(img.height, int(ry1))
            if ix1 > ix0 and iy1 > iy0:
                crop = img.crop((ix0, iy0, ix1, iy1))
                tint = Image.new("RGBA", crop.size, (255, 244, 120, 255))
                img.paste(ImageChops.multiply(crop, tint), (ix0, iy0))
            if selected:
                draw.rectangle([rx0, ry0, rx1, ry1], outline=(29, 78, 216, 255), width=2)
                self._draw_grip(draw, rx1, ry1)
            return

        if kind == "redact":
            draw.rectangle([rx0, ry0, rx1, ry1], fill=(0, 0, 0, 255),
                           outline=(29, 78, 216, 255) if selected else (220, 38, 38, 255), width=2)
            if rw >= 48 and rh >= 16:
                fnt = _load_pil_font(max(10, int(3.0 * ppm)))
                draw.text((rx0 + 6, ry0 + 2), "REDACT", fill=(255, 255, 255, 255), font=fnt)
            if selected:
                self._draw_grip(draw, rx1, ry1)
            return

        raw_col = m.get("color")
        if raw_col and len(raw_col) == 3:
            base_rgb = (int(raw_col[0] * 255), int(raw_col[1] * 255), int(raw_col[2] * 255), 255)
        else:
            base_rgb = (23, 77, 184, 255) if kind == "measure" else (210, 36, 36, 255)

        col = (29, 78, 216, 255) if (selected or editing) else base_rgb
        if kind == "box":
            draw.rectangle([rx0, ry0, rx1, ry1], outline=col, width=2)
            if selected:
                self._draw_grip(draw, rx1, ry1)
        elif kind in ("textbox", "callout"):
            bw, bh = max(rw, 28), max(rh, 20)
            draw.rectangle([rx0, ry0, rx0 + bw, ry0 + bh],
                           fill=(255, 252, 232, 245), outline=col, width=2)
            if kind == "callout":
                acx, acy = callout_anchor(m)
                ax, ay = m.get("arrow", [m["rect"][0] - 12.0, m["rect"][1] + 6.0])
                self._draw_arrowhead(draw, acx * ppm, acy * ppm, ax * ppm, ay * ppm, col, width=2)
                if selected:
                    self._draw_grip(draw, ax * ppm, ay * ppm)
            raw_txt = m.get("text") or ""
            display_txt = raw_txt + ("|" if editing else "")
            fnt = _load_pil_font(max(10, int(3.2 * ppm)))
            if not display_txt:
                draw.text((rx0 + 5, ry0 + 4), "Type note…", fill=(140, 145, 155, 255), font=fnt)
            else:
                words = display_txt.split(" ")
                lines, cur = [], ""
                max_w = max(24, int(bw - 10))
                for w in words:
                    cand = (cur + " " + w) if cur else w
                    if cur and draw.textlength(cand, font=fnt) > max_w:
                        lines.append(cur)
                        cur = w
                    else:
                        cur = cand
                if cur:
                    lines.append(cur)
                ty = ry0 + 4
                lh = max(12, int(3.8 * ppm))
                for ln in lines:
                    if ty + lh > ry0 + bh + 2:
                        break
                    draw.text((rx0 + 5, ty), ln, fill=(24, 24, 30, 255), font=fnt)
                    ty += lh
            if selected:
                self._draw_grip(draw, rx0 + bw, ry0 + bh)
        elif kind == "arrow":
            self._draw_arrowhead(draw, x1, y1, x2, y2, col, width=2)
            if selected:
                self._draw_grip(draw, x1, y1)
                self._draw_grip(draw, x2, y2)
        elif kind == "measure":
            mcol = (29, 78, 216, 255) if selected else base_rgb
            draw.line([(x1, y1), (x2, y2)], fill=mcol, width=2)
            draw.ellipse([x1 - 3, y1 - 3, x1 + 3, y1 + 3], fill=mcol)
            draw.ellipse([x2 - 3, y2 - 3, x2 + 3, y2 + 3], fill=mcol)
            lbl = m.get("text") or ""
            if lbl:
                fnt = _load_pil_font(max(10, int(2.9 * ppm)))
                mx, my = (x1 + x2) * 0.5, (y1 + y2) * 0.5
                tw = draw.textlength(lbl, font=fnt)
                draw.rectangle([mx + 3, my - 16, mx + tw + 11, my], fill=(255, 255, 255, 235), outline=mcol)
                draw.text((mx + 7, my - 15), lbl, fill=mcol, font=fnt)
            if selected:
                self._draw_grip(draw, x1, y1)
                self._draw_grip(draw, x2, y2)
        elif kind == "pen":
            pts = m.get("pts", [])
            if len(pts) >= 2:
                px_pts = [(p[0] * ppm, p[1] * ppm) for p in pts]
                draw.line(px_pts, fill=col, width=max(2, int(0.55 * ppm)), joint="curve")
            if selected:
                draw.rectangle([rx0 - 2, ry0 - 2, rx1 + 2, ry1 + 2], outline=(29, 78, 216, 180), width=1)

    def _composite_page(self, page_idx: int):
        if page_idx not in self._page_cache or not (0 <= page_idx < len(self.page_pictures)):
            return
        _key, buf, w, h = self._page_cache[page_idx]
        page_1idx = page_idx + 1
        has_drag = self._drag_page == page_idx and self._drag_start_mm is not None and self.active_tool != "select"
        has_forms_on_page = bool(self.doc_info) and any(
            f.get("page") == page_1idx for f in self.doc_info.get("forms", [])
        )
        need_pil = HAS_PIL and (
            any(m.get("page") == page_1idx for m in self.search_matches)
            or (self.show_overlays and any(m.get("page") == page_1idx for m in self.markups))
            or has_forms_on_page
            or has_drag
        )
        if need_pil:
            img = Image.frombytes("RGBA", (w, h), buf)
            overlay = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            draw = ImageDraw.Draw(overlay)
            ppm = self._px_per_mm

            # Interactive Zero-JS Form Fields & Verified Bound Signature Ink
            if has_forms_on_page:
                is_signed = bool(self.doc_info.get("signatures"))
                sigs_by_field = {}
                for sg in self.doc_info.get("signatures", []):
                    if sg.get("field_id") and sg.get("ink"):
                        sigs_by_field[sg["field_id"]] = sg
                for fld in self.doc_info.get("forms", []):
                    if fld.get("page") != page_1idx:
                        continue
                    fid = fld.get("id", "")
                    ftype = fld.get("type", "text")
                    if is_signed and ftype != "signature_box":
                        continue
                    bx, by, bw, bh = fld.get("bbox", [0, 0, 0, 0])
                    x0, y0 = int(bx * ppm), int(by * ppm)
                    x1, y1 = int((bx + bw) * ppm), int((by + bh) * ppm)
                    if ftype == "signature_box":
                        bound = sigs_by_field.get(fid)
                        if bound:
                            draw.rectangle([x0, y0, x1, y1], fill=(240, 253, 244, 255), outline=(21, 128, 61, 255), width=2)
                            for stroke in bound.get("ink", []):
                                if len(stroke) >= 2:
                                    pts = [(x0 + p[0] * (x1 - x0), y0 + p[1] * (y1 - y0)) for p in stroke]
                                    draw.line(pts, fill=(18, 38, 118, 255), width=max(2, int(0.55 * ppm)), joint="curve")
                            fnt = _load_pil_font(max(9, int(2.3 * ppm)))
                            draw.text((x0 + 4, max(y0 + 2, y1 - int(3.4 * ppm))), f"Signed: {bound.get('signer', '')[:34]}", fill=(21, 128, 61, 235), font=fnt)
                        else:
                            draw.rectangle([x0, y0, x1, y1], fill=(254, 249, 195, 110), outline=(37, 99, 235, 220), width=2)
                            fnt = _load_pil_font(max(10, int(2.8 * ppm)))
                            draw.text((x0 + 6, y0 + 5), "Click to Draw & Sign (Ed25519)", fill=(29, 78, 216, 235), font=fnt)
                    elif fld.get("formula"):
                        if fid in self.form_computed:
                            draw.rectangle([x0, y0, x1, y1], fill=(236, 253, 245, 255), outline=(16, 185, 129, 255), width=2)
                            fnt = _load_pil_font(max(10, int(bh * 0.45 * ppm)))
                            draw.text((x0 + 5, y0 + max(2, int(bh * 0.22 * ppm))), f"{self.form_computed[fid]:,.2f}", fill=(6, 95, 70, 255), font=fnt)
                        else:
                            draw.rectangle([x0, y0, x1, y1], fill=(16, 185, 129, 25), outline=(16, 185, 129, 140), width=1)
                    elif ftype == "checkbox":
                        if fid in self.form_values:
                            draw.rectangle([x0, y0, x1, y1], fill=(255, 255, 255, 255), outline=(37, 99, 235, 255), width=2)
                            if self.form_values[fid] == "true":
                                draw.line([(x0 + 3, y0 + 3), (x1 - 3, y1 - 3)], fill=(29, 78, 216, 255), width=2)
                                draw.line([(x0 + 3, y1 - 3), (x1 - 3, y0 + 3)], fill=(29, 78, 216, 255), width=2)
                        else:
                            draw.rectangle([x0, y0, x1, y1], fill=(37, 99, 235, 25), outline=(37, 99, 235, 160), width=1)
                    else:
                        if fid in self.form_values:
                            draw.rectangle([x0, y0, x1, y1], fill=(255, 255, 255, 255), outline=(37, 99, 235, 255), width=2)
                            fnt = _load_pil_font(max(10, int(bh * 0.45 * ppm)))
                            draw.text((x0 + 5, y0 + max(2, int(bh * 0.22 * ppm))), self.form_values[fid], fill=(15, 23, 42, 255), font=fnt)
                        else:
                            draw.rectangle([x0, y0, x1, y1], fill=(37, 99, 235, 28), outline=(37, 99, 235, 160), width=1)

            for idx, m in enumerate(self.search_matches):
                if m.get("page") != page_1idx:
                    continue
                x0, y0 = int(m["x"] * ppm), int(m["y"] * ppm)
                x1, y1 = int((m["x"] + m["w"]) * ppm), int((m["y"] + m["h"]) * ppm)
                is_cur = idx == self.search_idx
                fill = (255, 152, 0, 115) if is_cur else (255, 235, 59, 95)
                outline = (230, 81, 0, 220) if is_cur else (245, 180, 0, 180)
                draw.rectangle([x0 - 2, y0 - 2, x1 + 2, y1 + 2], fill=fill, outline=outline, width=2)

            if self.show_overlays:
                for idx, m in enumerate(self.markups):
                    if m.get("page") == page_1idx:
                        self._draw_markup_pil(
                            img, overlay, m,
                            selected=(idx == self.selected_markup),
                            editing=(idx == self.editing_markup),
                        )

            if has_drag and self._drag_cur_mm:
                sx, sy = self._drag_start_mm
                cx, cy = self._drag_cur_mm
                if self.active_tool == "sigbox":
                    x0, y0 = int(min(sx, cx) * ppm), int(min(sy, cy) * ppm)
                    x1, y1 = int(max(sx, cx) * ppm), int(max(sy, cy) * ppm)
                    draw.rectangle([x0, y0, x1, y1], fill=(254, 249, 195, 130), outline=(37, 99, 235, 240), width=2)
                    fnt = _load_pil_font(max(10, int(2.8 * ppm)))
                    draw.text((x0 + 6, y0 + 5), "New Signature Box", fill=(29, 78, 216, 240), font=fnt)
                else:
                    preview = {
                        "kind": "measure" if self.active_tool == "calibrate" else self.active_tool,
                        "page": page_1idx,
                        "rect": [sx, sy, cx, cy],
                        "arrow": [min(sx, cx) - 12.0, min(sy, cy) + 6.0],
                        "pts": self._drag_pen_pts,
                        "color": list(self.active_color),
                        "text": format_measure_label(sx, sy, cx, cy, self._page_scale(page_idx))
                        if self.active_tool in ("measure", "calibrate")
                        else "",
                    }
                    self._draw_markup_pil(img, overlay, preview, selected=True)
                    if self._snap_indicator_mm is not None:
                        snx, sny = self._snap_indicator_mm[0] * ppm, self._snap_indicator_mm[1] * ppm
                        draw.rectangle([snx - 5, sny - 5, snx + 5, sny + 5], outline=(16, 185, 129, 255), width=2)
                        draw.ellipse([snx - 2, sny - 2, snx + 2, sny + 2], fill=(16, 185, 129, 255))

            img = Image.alpha_composite(img, overlay)
            buf = img.tobytes()

        gbytes = GLib.Bytes.new(buf)
        texture = Gdk.MemoryTexture.new(w, h, Gdk.MemoryFormat.R8G8B8A8, gbytes, w * 4)
        pic = self.page_pictures[page_idx]
        pic.set_paintable(texture)
        pic.set_size_request(w, h)

    # ---------- Interactive Per-Page Gestures (Fixed Inline Editing!) ----------

    def _page_scale(self, page_idx: int) -> float | None:
        if not self.doc_info:
            return None
        pages = self.doc_info.get("pages", [])
        return pages[page_idx].get("scale") if 0 <= page_idx < len(pages) else None

    def _snap_point_mm(self, page_idx: int, x_mm: float, y_mm: float,
                       ref_mm: tuple[float, float] | None = None) -> tuple[float, float, bool]:
        """Snap to nearest .fpg vector vertex/corner (within 3.5 mm) or horizontal/vertical axis."""
        if not self.snap_enabled or not self.doc_info:
            return x_mm, y_mm, False
        pages = self.doc_info.get("pages", [])
        if 0 <= page_idx < len(pages):
            best_d = 3.5
            best_pt = None
            for pt in pages[page_idx].get("snap_points", []):
                d = math.hypot(pt[0] - x_mm, pt[1] - y_mm)
                if d < best_d:
                    best_d = d
                    best_pt = (pt[0], pt[1])
            if best_pt is not None:
                return best_pt[0], best_pt[1], True
        if ref_mm is not None:
            dx, dy = x_mm - ref_mm[0], y_mm - ref_mm[1]
            dist = math.hypot(dx, dy)
            if dist > 2.0:
                ang = abs(math.degrees(math.atan2(dy, dx)))
                if ang < 3.5 or abs(ang - 180.0) < 3.5:
                    return x_mm, ref_mm[1], True
                if abs(ang - 90.0) < 3.5:
                    return ref_mm[0], y_mm, True
        return x_mm, y_mm, False

    def _px_to_mm(self, px: float, py: float) -> tuple[float, float]:
        ppm = max(0.1, self._px_per_mm)
        return px / ppm, py / ppm

    def _hit_test_markup(self, page_idx: int, mx_mm: float, my_mm: float) -> int:
        page_1idx = page_idx + 1
        for idx in range(len(self.markups) - 1, -1, -1):
            m = self.markups[idx]
            if m.get("page") != page_1idx:
                continue
            x1, y1, x2, y2 = m["rect"]
            if min(x1, x2) - 3.0 <= mx_mm <= max(x1, x2) + 3.0 and min(y1, y2) - 3.0 <= my_mm <= max(y1, y2) + 3.0:
                return idx
        return -1

    def _hit_test_grip(self, page_idx: int, idx: int, mx_mm: float, my_mm: float) -> int:
        if not (0 <= idx < len(self.markups)):
            return 0
        m = self.markups[idx]
        if m.get("page") != page_idx + 1 or m.get("locked", False):
            return 0
        tol = 5.0
        kind = m.get("kind", "textbox")
        x1, y1, x2, y2 = m["rect"]
        if kind == "callout":
            ax, ay = m.get("arrow", [x1 - 12.0, y1 + 6.0])
            if math.hypot(mx_mm - ax, my_mm - ay) <= tol:
                return 2
            if math.hypot(mx_mm - max(x1, x2), my_mm - max(y1, y2)) <= tol:
                return 1
            return 0
        if kind in ("arrow", "measure"):
            if math.hypot(mx_mm - x2, my_mm - y2) <= tol:
                return 1
            if math.hypot(mx_mm - x1, my_mm - y1) <= tol:
                return 2
            return 0
        if kind in ("textbox", "box", "highlight", "redact"):
            if math.hypot(mx_mm - max(x1, x2), my_mm - max(y1, y2)) <= tol:
                return 1
        return 0

    def _hit_test_form_field(self, page_idx: int, mx_mm: float, my_mm: float) -> dict | None:
        if not self.doc_info:
            return None
        page_1idx = page_idx + 1
        for fld in self.doc_info.get("forms", []):
            if fld.get("page") != page_1idx:
                continue
            bx, by, bw, bh = fld.get("bbox", [0, 0, 0, 0])
            if bx - 1.0 <= mx_mm <= bx + bw + 1.0 and by - 1.0 <= my_mm <= by + bh + 1.0:
                return fld
        return None

    def _hit_test_link(self, page_idx: int, mx_mm: float, my_mm: float) -> dict | None:
        if not self.doc_info:
            return None
        page_1idx = page_idx + 1
        for lnk in self.doc_info.get("links", []):
            if lnk.get("page") != page_1idx:
                continue
            x0 = lnk.get("x", 0.0)
            y0 = lnk.get("y", 0.0)
            w = lnk.get("w", 0.0)
            h = lnk.get("h", 0.0)
            if x0 - 1.0 <= mx_mm <= x0 + w + 1.0 and y0 - 1.0 <= my_mm <= y0 + h + 1.0:
                return lnk
        return None

    def _on_page_motion(self, _ctrl, x, y, page_idx: int):
        if not self.doc_info or not (0 <= page_idx < len(self.page_pictures)):
            return
        if self.active_tool != "select":
            return
        mx, my = self._px_to_mm(x, y)
        fld = self._hit_test_form_field(page_idx, mx, my)
        pic = self.page_pictures[page_idx]
        if fld is not None:
            is_signed = bool(self.doc_info.get("signatures"))
            if fld.get("type") == "signature_box":
                bound = next((sg for sg in self.doc_info.get("signatures", []) if sg.get("field_id") == fld.get("id")), None)
                if bound:
                    pic.set_cursor(Gdk.Cursor.new_from_name("default"))
                    self._set_status(f"Signature box '{fld.get('id')}' is cryptographically signed by {bound.get('signer', '')}")
                else:
                    pic.set_cursor(Gdk.Cursor.new_from_name("pointer"))
                    self._set_status(f"Click to draw & cryptographically sign inside '{fld.get('id')}'")
            elif is_signed:
                pic.set_cursor(Gdk.Cursor.new_from_name("default"))
                self._set_status(f"Field '{fld.get('id')}' is locked (document is signed)")
            elif fld.get("formula"):
                pic.set_cursor(Gdk.Cursor.new_from_name("default"))
                self._set_status(f"Calculated field '{fld.get('id')}' = {fld.get('formula')} (auto-updated)")
            else:
                pic.set_cursor(Gdk.Cursor.new_from_name("pointer"))
                self._set_status(f"Click to edit form field '{fld.get('id')}' ({fld.get('type')})")
            return
        lnk = self._hit_test_link(page_idx, mx, my)
        if lnk is not None:
            pic.set_cursor(Gdk.Cursor.new_from_name("pointer"))
            tp = lnk.get("target_page")
            if tp:
                self._set_status(f"Click to jump to Page {tp}")
            else:
                self._set_status(f"Click to open {lnk.get('href', '')}")
        else:
            pic.set_cursor(Gdk.Cursor.new_from_name("default"))

    def _activate_link(self, lnk: dict):
        href = lnk.get("href", "")
        tp = lnk.get("target_page")
        if href.startswith("#") and tp:
            pidx = max(0, min(len(self.page_pictures) - 1, int(tp) - 1))
            self._ensure_page_rendered(pidx)
            y_target = 0.0
            for i in range(pidx):
                h = self.page_pictures[i].get_height() or self.page_pictures[i].get_size_request()[1]
                y_target += h + 20.0
            ty_mm = float(lnk.get("target_y", 0.0))
            y_target += max(0.0, (ty_mm - 12.0) * self._px_per_mm)
            vadj = self.canvas_scroll.get_vadjustment()
            if vadj:
                self._programmatic_scroll = True
                vadj.set_value(y_target)
                GLib.idle_add(lambda: (setattr(self, "_programmatic_scroll", False), False)[1])
            self.current_page = pidx
            self._set_status(f"Jumped to Page {tp}")
        elif href.startswith(("https://", "http://", "mailto:")):
            try:
                Gio.AppInfo.launch_default_for_uri(href, None)
                self._set_status(f"Opened {href}")
            except Exception as exc:
                self._set_status(f"Could not open link: {exc}")

    def _on_page_click(self, _gesture, n_press, x, y, page_idx: int):
        if not self.doc_info or self.active_tool != "select":
            return
        mx, my = self._px_to_mm(x, y)
        # If clicking a grip on the currently selected markup, keep it selected
        if self._hit_test_grip(page_idx, self.selected_markup, mx, my) > 0:
            return

        prev_sel = self.selected_markup
        prev_pg = self.markups[prev_sel].get("page", 1) - 1 if 0 <= prev_sel < len(self.markups) else -1
        hit = self._hit_test_markup(page_idx, mx, my)

        if hit >= 0 and self.markups[hit].get("kind") in ("textbox", "callout") and not self.markups[hit].get("locked", False):
            # Double-click OR clicking an already-selected note enters inline typing cleanly!
            if n_press >= 2 or hit == prev_sel:
                self.selected_markup = hit
                self.editing_markup = hit
                self._update_markup_buttons()
                self._set_status("Typing directly inside note — press Enter or Esc when done")
            else:
                self.selected_markup = hit
                self.editing_markup = -1
                self._update_markup_buttons()
                self._set_status("Selected note — click again to type, or drag blue grips to resize / aim arrow")
        else:
            self.selected_markup = hit
            self.editing_markup = -1
            self._update_markup_buttons()
            if hit < 0:
                fld = self._hit_test_form_field(page_idx, mx, my)
                if fld is not None:
                    self._activate_form_field(fld, page_idx)
                    return
                lnk = self._hit_test_link(page_idx, mx, my)
                if lnk is not None:
                    self._activate_link(lnk)
                    return

        if prev_pg >= 0 and prev_pg != page_idx:
            self._composite_page(prev_pg)
        self._composite_page(page_idx)
        self._refresh_markups_sidebar()

    def _on_drag_begin(self, _gesture, start_x, start_y, page_idx: int):
        if not self.doc_info:
            return
        self._drag_page = page_idx
        self._drag_moved_px = False
        mx, my = self._px_to_mm(start_x, start_y)
        if self.active_tool == "select":
            grip = self._hit_test_grip(page_idx, self.selected_markup, mx, my)
            if grip > 0:
                self._drag_move_idx = self.selected_markup
                self._drag_edit_mode = grip
                self._drag_move_orig = json.loads(json.dumps(self.markups[self.selected_markup]))
                self._drag_start_mm = (mx, my)
                return
            hit = self._hit_test_markup(page_idx, mx, my)
            if hit >= 0 and not self.markups[hit].get("locked", False):
                self._drag_move_idx = hit
                self._drag_edit_mode = 3
                self._drag_move_orig = json.loads(json.dumps(self.markups[hit]))
                self._drag_start_mm = (mx, my)
            else:
                self._drag_move_idx = -1
                self._drag_edit_mode = 0
                self._drag_start_mm = None
            return

        self.editing_markup = -1
        if self.active_tool in ("measure", "calibrate"):
            mx, my, snapped = self._snap_point_mm(page_idx, mx, my)
            self._snap_indicator_mm = (mx, my) if snapped else None
        else:
            self._snap_indicator_mm = None
        self._drag_start_mm = (mx, my)
        self._drag_cur_mm = (mx, my)
        self._drag_pen_pts = [[mx, my]] if self.active_tool == "pen" else []

    def _on_drag_update(self, _gesture, offset_x, offset_y, page_idx: int):
        if not self.doc_info or self._drag_start_mm is None or self._drag_page != page_idx:
            return
        if not self._drag_moved_px and math.hypot(offset_x, offset_y) < 4.0:
            return
        self._drag_moved_px = True
        dx_mm, dy_mm = offset_x / max(0.1, self._px_per_mm), offset_y / max(0.1, self._px_per_mm)

        if self.active_tool == "select":
            if self._drag_move_idx >= 0 and self._drag_move_orig is not None:
                # Only exit inline editing once user actually drags!
                self.editing_markup = -1
                self.selected_markup = self._drag_move_idx
                m = self.markups[self._drag_move_idx]
                kind = m.get("kind", "textbox")
                ox1, oy1, ox2, oy2 = self._drag_move_orig["rect"]
                if self._drag_edit_mode == 3:
                    m["rect"] = [ox1 + dx_mm, oy1 + dy_mm, ox2 + dx_mm, oy2 + dy_mm]
                    if "arrow" in self._drag_move_orig:
                        oax, oay = self._drag_move_orig["arrow"]
                        m["arrow"] = [oax + dx_mm, oay + dy_mm]
                    if "pts" in self._drag_move_orig and self._drag_move_orig["pts"]:
                        m["pts"] = [[p[0] + dx_mm, p[1] + dy_mm] for p in self._drag_move_orig["pts"]]
                elif self._drag_edit_mode == 1:
                    if kind in ("arrow", "measure"):
                        m["rect"] = [ox1, oy1, ox2 + dx_mm, oy2 + dy_mm]
                        if kind == "measure":
                            m["text"] = format_measure_label(ox1, oy1, ox2 + dx_mm, oy2 + dy_mm, self._page_scale(page_idx))
                    else:
                        rx0, ry0 = min(ox1, ox2), min(oy1, oy2)
                        rx1, ry1 = max(ox1, ox2), max(oy1, oy2)
                        m["rect"] = [rx0, ry0, max(rx0 + 8.0, rx1 + dx_mm), max(ry0 + 6.0, ry1 + dy_mm)]
                elif self._drag_edit_mode == 2:
                    if kind == "callout":
                        oax, oay = self._drag_move_orig.get("arrow", [ox1 - 12.0, oy1 + 6.0])
                        m["arrow"] = [oax + dx_mm, oay + dy_mm]
                    elif kind in ("arrow", "measure"):
                        m["rect"] = [ox1 + dx_mm, oy1 + dy_mm, ox2, oy2]
                        if kind == "measure":
                            m["text"] = format_measure_label(ox1 + dx_mm, oy1 + dy_mm, ox2, oy2, self._page_scale(page_idx))
                self._mark_dirty(True)
                self._composite_page(page_idx)
            return

        sx, sy = self._drag_start_mm
        cx, cy = sx + dx_mm, sy + dy_mm
        if self.active_tool in ("measure", "calibrate"):
            cx, cy, snapped = self._snap_point_mm(page_idx, cx, cy, ref_mm=(sx, sy))
            self._snap_indicator_mm = (cx, cy) if snapped else None
        else:
            self._snap_indicator_mm = None
        self._drag_cur_mm = (cx, cy)
        if self.active_tool == "pen":
            if not self._drag_pen_pts or math.hypot(cx - self._drag_pen_pts[-1][0], cy - self._drag_pen_pts[-1][1]) >= 0.8:
                self._drag_pen_pts.append([cx, cy])
        self._composite_page(page_idx)

    def _on_drag_end(self, _gesture, offset_x, offset_y, page_idx: int):
        if not self.doc_info or self._drag_start_mm is None or self._drag_page != page_idx:
            return
        if self.active_tool == "select":
            moved = self._drag_moved_px
            self._drag_start_mm = None
            self._drag_move_idx = -1
            self._drag_edit_mode = 0
            self._drag_move_orig = None
            self._drag_page = -1
            if moved:
                self._refresh_markups_sidebar()
            return

        sx, sy = self._drag_start_mm
        cx = sx + offset_x / max(0.1, self._px_per_mm)
        cy = sy + offset_y / max(0.1, self._px_per_mm)
        if self.active_tool in ("measure", "calibrate"):
            cx, cy, _ = self._snap_point_mm(page_idx, cx, cy, ref_mm=(sx, sy))
        pen_pts = list(self._drag_pen_pts)
        self._drag_start_mm = None
        self._drag_cur_mm = None
        self._snap_indicator_mm = None
        self._drag_pen_pts = []
        self._drag_page = -1

        if self.active_tool == "calibrate":
            paper_mm = math.hypot(cx - sx, cy - sy)
            if paper_mm >= 1.0:
                self._prompt_calibrate_scale(page_idx, paper_mm)
            self._composite_page(page_idx)
            return

        if self.active_tool == "sigbox":
            rx0, ry0 = min(sx, cx), min(sy, cy)
            rw, rh = abs(cx - sx), abs(cy - sy)
            if rw < 10.0 and rh < 6.0:
                rw, rh = 68.0, 24.0
            else:
                rw, rh = max(20.0, rw), max(12.0, rh)
            self._prompt_add_sig_box(page_idx, rx0, ry0, rw, rh)
            self._composite_page(page_idx)
            return

        if math.hypot(cx - sx, cy - sy) < 1.5 and self.active_tool not in ("textbox", "callout"):
            self._composite_page(page_idx)
            return

        if self.active_tool in ("textbox", "callout") and abs(cx - sx) < 10.0 and abs(cy - sy) < 6.0:
            cx, cy = sx + 48.0, sy + 16.0

        rect = [sx, sy, cx, cy]
        if self.active_tool == "pen" and pen_pts:
            xs = [p[0] for p in pen_pts]
            ys = [p[1] for p in pen_pts]
            rect = [min(xs), min(ys), max(xs), max(ys)]

        item = {
            "id": f"overlays/m-{len(self.markups) + 1:03d}.json",
            "kind": self.active_tool,
            "page": page_idx + 1,
            "rect": rect,
            "color": list(self.active_color),
            "author": os.environ.get("USER", "Folio User"),
            "created": now_utc_iso(),
            "locked": False,
            "text": "",
        }
        if self.active_tool == "callout":
            item["arrow"] = [min(sx, cx) - 14.0, min(sy, cy) + 6.0]
        if self.active_tool == "pen":
            item["pts"] = pen_pts
        if self.active_tool == "measure":
            item["text"] = format_measure_label(sx, sy, cx, cy, self._page_scale(page_idx))

        self.markups.append(item)
        new_idx = len(self.markups) - 1
        self._mark_dirty(True)

        if self.active_tool in ("textbox", "callout"):
            self._tool_buttons["select"].set_active(True)
            self.selected_markup = new_idx
            self.editing_markup = new_idx
            self._update_markup_buttons()
            self._set_status("Type your note directly — press Enter or Esc when done (drag blue grips to resize or aim arrow)")
        else:
            self.selected_markup = new_idx
            self._update_markup_buttons()
            if self.active_tool == "redact":
                self._set_status("Staged redaction box — click Save or Flatten to purge text & pixels permanently.")

        self._composite_page(page_idx)
        self._refresh_markups_sidebar()

    def _delete_selected_markup(self):
        if 0 <= self.selected_markup < len(self.markups):
            m = self.markups[self.selected_markup]
            if m.get("locked", False):
                self._show_message("Locked Markup", "This markup is soft-locked and cannot be deleted.")
                return
            pg = m.get("page", 1) - 1
            self.markups.pop(self.selected_markup)
            self.selected_markup = -1
            self.editing_markup = -1
            self._update_markup_buttons()
            self._mark_dirty(True)
            self._composite_page(pg)
            self._refresh_markups_sidebar()

    def _prompt_calibrate_scale(self, page_idx: int, paper_mm: float):
        dlg = Gtk.Window(title="Calibrate Engineering Scale", transient_for=self, modal=True, resizable=False)
        dlg.set_default_size(380, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(16)
        box.set_margin_bottom(16)
        box.set_margin_start(18)
        box.set_margin_end(18)
        dlg.set_child(box)

        box.append(Gtk.Label(label=f"Measured line on page {page_idx + 1}: {paper_mm:.2f} mm", xalign=0))
        box.append(Gtk.Label(label="Real-world length:", xalign=0))

        hrow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        entry = Gtk.Entry()
        entry.set_text("1000")
        entry.set_hexpand(True)
        unit = Gtk.DropDown.new_from_strings(["mm", "cm", "m"])
        hrow.append(entry)
        hrow.append(unit)
        box.append(hrow)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_ok = Gtk.Button(label="Set Scale")
        b_ok.add_css_class("suggested-action")
        brow.append(b_c)
        brow.append(b_ok)
        box.append(brow)

        def apply_cal(*_a):
            try:
                val = float(entry.get_text().strip())
                mult = [1.0, 10.0, 1000.0][unit.get_selected()]
                scale = (val * mult) / paper_mm
                if scale > 1.001:
                    self.engine.set_page_scale(page_idx, scale)
                    self.doc_info["pages"][page_idx]["scale"] = scale
                    self._mark_dirty(True)
                    self._populate_sidebar()
                    self._schedule_progressive_renders()
                    self._set_status(f"Page {page_idx + 1} scale calibrated to 1:{scale:.0f}")
            except ValueError:
                pass
            dlg.close()

        b_c.connect("clicked", lambda _b: dlg.close())
        b_ok.connect("clicked", apply_cal)
        entry.connect("activate", apply_cal)
        dlg.present()
        entry.grab_focus()

    def _prompt_add_sig_box(self, page_idx: int, x: float, y: float, w: float, h: float):
        if self.doc_info and self.doc_info.get("signatures"):
            self._tool_buttons["select"].set_active(True)
            self._show_message(
                "Document Already Signed",
                "Cannot add new signature boxes to a signed document — all signature boxes must be placed before signing.",
                error=True,
            )
            return

        # Pre-check overlap against existing signature boxes on the same page
        for f in (self.doc_info or {}).get("forms", []):
            if f.get("type") == "signature_box" and f.get("page") == page_idx + 1:
                bx, by, bw, bh = f.get("bbox", [0, 0, 0, 0])
                if x < bx + bw and x + w > bx and y < by + bh and y + h > by:
                    self._show_message(
                        "Overlapping Signature Box",
                        f"This box overlaps existing signature box '{f.get('id')}'. Please draw it in a clear area.",
                        error=True,
                    )
                    return

        existing_ids = {f.get("id", "") for f in (self.doc_info or {}).get("forms", [])}
        n = 1
        while f"sig_{n}" in existing_ids:
            n += 1
        default_id = f"sig_{n}"

        dlg = Gtk.Window(title="Add Cryptographic Signature Box", transient_for=self, modal=True, resizable=False)
        dlg.set_default_size(400, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(16)
        box.set_margin_bottom(16)
        box.set_margin_start(18)
        box.set_margin_end(18)
        dlg.set_child(box)

        box.append(Gtk.Label(
            label=f"Place Ed25519 signature box on page {page_idx + 1} ({w:.0f} × {h:.0f} mm).\nField ID (e.g. client_sig, witness_sig, director_sig):",
            xalign=0, wrap=True,
        ))
        entry = Gtk.Entry()
        entry.set_text(default_id)
        box.append(entry)

        if self.doc_info and self.doc_info.get("signatures"):
            warn = Gtk.Label(
                label="Note: Adding a new signature box modifies forms/schema.json and clears existing signatures.",
                xalign=0, wrap=True,
            )
            warn.add_css_class("dim-label")
            box.append(warn)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_ok = Gtk.Button(label="Place Signature Box")
        b_ok.add_css_class("suggested-action")
        brow.append(b_c)
        brow.append(b_ok)
        box.append(brow)

        def apply_sig_box(*_a):
            fid = entry.get_text().strip().replace(" ", "_")
            if not fid:
                return
            dlg.close()
            out_path = self.current_path if (self.current_path and self.current_path.endswith(".folio")) else ""
            res = self.engine.add_sig_box(page_idx + 1, x, y, w, h, fid, out_path)
            if not res.get("ok"):
                self._show_message("Add Signature Box Failed", res.get("error", "Unknown error"), error=True)
                return
            self._tool_buttons["select"].set_active(True)
            self._apply_doc_info(res, self.current_path or "", keep_page=True)
            if not out_path:
                self._mark_dirty(True)
            self._set_status(f"Added signature box '{fid}' on Page {page_idx + 1} — click it to draw & sign with Ed25519")

        b_c.connect("clicked", lambda _b: dlg.close())
        b_ok.connect("clicked", apply_sig_box)
        entry.connect("activate", apply_sig_box)
        dlg.present()
        entry.grab_focus()
        entry.select_region(0, -1)

    # ---------- Add .folio (Binder Attachment vs Merge Pages) ----------

    def _on_add_folio(self):
        if not self.doc_info:
            return
        dlg = Gtk.FileChooserNative.new(
            "Select .folio File to Add", self, Gtk.FileChooserAction.OPEN, "Select", "Cancel"
        )
        flt = Gtk.FileFilter()
        flt.set_name("Folio Documents (*.folio)")
        flt.add_pattern("*.folio")
        dlg.add_filter(flt)

        def on_resp(d, resp):
            if resp == Gtk.ResponseType.ACCEPT and d.get_file() and d.get_file().get_path():
                self._prompt_attach_or_merge(d.get_file().get_path())
            d.destroy()

        dlg.connect("response", on_resp)
        self._active_dialog = dlg
        dlg.show()

    def _prompt_attach_or_merge(self, child_path: str):
        dlg = Gtk.Window(title="Add Folio Document", transient_for=self, modal=True, resizable=False)
        dlg.set_default_size(460, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        box.set_margin_top(18)
        box.set_margin_bottom(18)
        box.set_margin_start(20)
        box.set_margin_end(20)
        dlg.set_child(box)

        name = os.path.basename(child_path)
        hdr = Gtk.Label(xalign=0, wrap=True)
        hdr.set_markup(f"<b>How would you like to add {GLib.markup_escape_text(name)}?</b>")
        box.append(hdr)

        desc = Gtk.Label(
            label=(
                "• Attach as Binder Child (SPEC Binder mode): bundles the child .folio untouched "
                "inside attachments/ so its Ed25519 signatures remain intact.\n\n"
                "• Merge Pages: appends all pages directly into this document so you can scroll "
                "and reorder them together (clears existing signatures because integrity.json changes)."
            ),
            xalign=0, wrap=True,
        )
        box.append(desc)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_cancel = Gtk.Button(label="Cancel")
        b_merge = Gtk.Button(label="Merge Pages (Breaks Sigs)")
        b_attach = Gtk.Button(label="Attach as Binder (Keeps Sigs)")
        b_attach.add_css_class("suggested-action")
        brow.append(b_cancel)
        brow.append(b_merge)
        brow.append(b_attach)
        box.append(brow)

        stem = Path(self.current_path or "document.folio").stem

        def do_attach(_b):
            dlg.close()
            def run_att(out_path: str):
                res = self.engine.attach_folio(child_path, out_path)
                if not res.get("ok"):
                    self._show_message("Attach Failed", res.get("error", "Unknown error"), error=True)
                    return
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Attached {name} in Binder mode -> {os.path.basename(out_path)}")
            self._choose_save_folio("Save Binder Document", f"{stem}-binder.folio", run_att)

        def do_merge(_b):
            dlg.close()
            def run_merge(out_path: str):
                res = self.engine.merge_folio(child_path, out_path)
                if not res.get("ok"):
                    self._show_message("Merge Failed", res.get("error", "Unknown error"), error=True)
                    return
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Merged pages from {name} -> {os.path.basename(out_path)} ({len(res.get('pages', []))} pages)")
            self._choose_save_folio("Save Merged Document", f"{stem}-merged.folio", run_merge)

        b_cancel.connect("clicked", lambda _b: dlg.close())
        b_attach.connect("clicked", do_attach)
        b_merge.connect("clicked", do_merge)
        dlg.present()

    # ---------- Studio Document & Security Workflows ----------

    def _choose_save_folio(self, title: str, default_name: str, callback):
        dlg = Gtk.FileChooserNative.new(title, self, Gtk.FileChooserAction.SAVE, "Save", "Cancel")
        dlg.set_current_name(default_name)

        def on_resp(d, resp):
            if resp == Gtk.ResponseType.ACCEPT and d.get_file() and d.get_file().get_path():
                callback(d.get_file().get_path())
            d.destroy()

        dlg.connect("response", on_resp)
        self._active_dialog = dlg
        dlg.show()

    def _on_save_revision(self, save_as: bool = False):
        if not self.doc_info:
            return
        if not save_as and self.doc_info.get("signatures") and not self.doc_dirty:
            self._set_status("Already saved & signed — Ed25519 signatures intact")
            return
        if not save_as and self.current_path and self.current_path.endswith(".folio"):
            self._do_save_revision(self.current_path)
            return
        stem = Path(self.current_path or "document.folio").stem
        if stem.endswith(".folio"):
            stem = stem[:-6]
        self._choose_save_folio("Save Revision (.folio)", f"{stem}.folio", self._do_save_revision)

    def _do_save_revision(self, out_path: str):
        res = self.engine.save_revision(self.markups, out_path)
        if not res.get("ok"):
            self._show_message("Save Failed", res.get("error", "Unknown error"), error=True)
            return
        hits = res.get("hits", 0)
        self._apply_doc_info(res, out_path, keep_page=True)
        extra = f" ({hits} chars destructively redacted)" if hits else ""
        self._set_status(f"Saved revision to {os.path.basename(out_path)}{extra}")

    def _on_flatten_markups(self):
        if not self.doc_info:
            return
        stem = Path(self.current_path or "document.folio").stem
        self._choose_save_folio("Flatten Markups (.folio)", f"{stem}-flattened.folio", self._do_flatten)

    def _do_flatten(self, out_path: str):
        res = self.engine.flatten_markups(self.markups, out_path)
        if not res.get("ok"):
            self._show_message("Flatten Failed", res.get("error", "Unknown error"), error=True)
            return
        self._apply_doc_info(res, out_path, keep_page=True)
        self._set_status(f"Flattened markups into #layer annotations -> {os.path.basename(out_path)}")

    def _on_redact_text_dialog(self):
        if not self.doc_info:
            return
        dlg = Gtk.Window(title="Surgical Text Redaction (SPEC 10.2)", transient_for=self, modal=True, resizable=False)
        dlg.set_default_size(420, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(16)
        box.set_margin_bottom(16)
        box.set_margin_start(18)
        box.set_margin_end(18)
        dlg.set_child(box)

        box.append(Gtk.Label(
            label="Permanently purge all occurrences of this phrase from visual pages and semantic text:",
            xalign=0, wrap=True,
        ))
        entry = Gtk.Entry()
        entry.set_placeholder_text("Text to redact…")
        box.append(entry)

        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        row.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_ok = Gtk.Button(label="Redact & Save As…")
        b_ok.add_css_class("destructive-action")
        row.append(b_c)
        row.append(b_ok)
        box.append(row)

        def go(*_a):
            needle = entry.get_text().strip()
            dlg.close()
            if not needle:
                return
            stem = Path(self.current_path or "document.folio").stem
            def do_it(out_path: str):
                res = self.engine.redact_text(needle, out_path)
                if not res.get("ok"):
                    self._show_message("Redaction Failed", res.get("error", "Unknown error"), error=True)
                    return
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Redacted {res.get('hits', 0)} occurrence(s) -> {os.path.basename(out_path)}")
            self._choose_save_folio("Save Redacted Document", f"{stem}-redacted.folio", do_it)

        b_c.connect("clicked", lambda _b: dlg.close())
        b_ok.connect("clicked", go)
        entry.connect("activate", go)
        dlg.present()
        entry.grab_focus()

    def _on_sign_dialog(self, flatten: bool):
        if not self.doc_info:
            return
        dlg = Gtk.Window(
            title="Flatten & Sign (Ed25519)" if flatten else "Sign Document (Ed25519)",
            transient_for=self, modal=True, resizable=False,
        )
        dlg.set_default_size(460, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(16)
        box.set_margin_bottom(16)
        box.set_margin_start(18)
        box.set_margin_end(18)
        dlg.set_child(box)

        box.append(Gtk.Label(label="Signer Identity (e.g. Jane Doe <jane@example.com>):", xalign=0))
        signer_entry = Gtk.Entry()
        signer_entry.set_text(os.environ.get("USER", "Folio Signer"))
        box.append(signer_entry)

        box.append(Gtk.Label(label="Ed25519 Secret Key File:", xalign=0))
        krow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        key_entry = Gtk.Entry()
        key_entry.set_hexpand(True)
        default_sk = str(Path.home() / ".folio_ed25519.sk")
        default_pk = str(Path.home() / ".folio_ed25519.pk")
        if not os.path.exists(default_sk):
            self.engine.keygen(default_sk, default_pk)
        key_entry.set_text(default_sk)
        b_gen = Gtk.Button(label="New Key")

        def gen_key(_b):
            if self.engine.keygen(default_sk, default_pk):
                key_entry.set_text(default_sk)
                self._set_status(f"Generated Ed25519 keypair: {default_sk}")
            else:
                self._show_message("Keygen Failed", "Could not generate Ed25519 keypair.", error=True)

        b_gen.connect("clicked", gen_key)
        krow.append(key_entry)
        krow.append(b_gen)
        box.append(krow)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_as = Gtk.Button(label="Sign & Save As…")
        b_ok = Gtk.Button(label="Sign Now")
        b_ok.add_css_class("suggested-action")
        brow.append(b_c)
        brow.append(b_as)
        brow.append(b_ok)
        box.append(brow)

        def go(save_as: bool):
            sk = key_entry.get_text().strip()
            signer = signer_entry.get_text().strip()
            dlg.close()
            if not sk or not signer:
                return
            def do_sign(out_path: str):
                res = self.engine.sign(sk, signer, flatten, self.markups, out_path)
                if not res.get("ok"):
                    self._show_message("Signing Failed", res.get("error", "Unknown error"), error=True)
                    return
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Signed with Ed25519 -> {os.path.basename(out_path)}")
            if not save_as and self.current_path and self.current_path.endswith(".folio"):
                do_sign(self.current_path)
            else:
                stem = Path(self.current_path or "document.folio").stem
                self._choose_save_folio("Save Signed Document", f"{stem}-signed.folio", do_sign)

        b_c.connect("clicked", lambda _b: dlg.close())
        b_as.connect("clicked", lambda _b: go(True))
        b_ok.connect("clicked", lambda _b: go(False))
        signer_entry.connect("activate", lambda _e: go(False))
        dlg.present()
        signer_entry.grab_focus()

    def _on_encrypt_dialog(self):
        if not self.doc_info or not self.current_path:
            return
        dlg = Gtk.Window(title="Encrypt Folio (.folio.enc)", transient_for=self, modal=True, resizable=False)
        dlg.set_default_size(400, -1)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(16)
        box.set_margin_bottom(16)
        box.set_margin_start(18)
        box.set_margin_end(18)
        dlg.set_child(box)

        box.append(Gtk.Label(label="Passphrase (Argon2id + XChaCha20-Poly1305):", xalign=0))
        pe = Gtk.PasswordEntry()
        pe.set_show_peek_icon(True)
        box.append(pe)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_ok = Gtk.Button(label="Encrypt & Save As…")
        b_ok.add_css_class("suggested-action")
        brow.append(b_c)
        brow.append(b_ok)
        box.append(brow)

        def go(*_a):
            pw = pe.get_text()
            dlg.close()
            if not pw:
                return
            base = os.path.basename(self.current_path)
            def_name = base if base.endswith(".enc") else base + ".enc"
            def do_enc(out_path: str):
                if self.engine.encrypt_file(self.current_path, out_path, pw):
                    self._set_status(f"Encrypted -> {os.path.basename(out_path)}")
                else:
                    self._show_message("Encryption Failed", "Could not encrypt file.", error=True)
            self._choose_save_folio("Save Encrypted Folio", def_name, do_enc)

        b_c.connect("clicked", lambda _b: dlg.close())
        b_ok.connect("clicked", go)
        pe.connect("activate", go)
        dlg.present()
        pe.grab_focus()

    # ---------- Print & Export ----------

    def _on_print(self):
        if not self.doc_info:
            return
        n_pages = len(self.doc_info.get("pages", []))
        if n_pages == 0:
            return
        op = Gtk.PrintOperation()
        op.set_n_pages(n_pages)
        op.set_use_full_page(True)

        def draw_page(_op, context, page_nr):
            buf, w, h = self.engine.render_page(page_nr, 200.0, self.hidden_layers)
            if not buf:
                return
            import cairo
            img = Image.frombytes("RGBA", (w, h), buf)
            b, g, r, a = img.split()
            bgra = Image.merge("RGBA", (b, g, r, a)).tobytes()
            surf = cairo.ImageSurface.create_for_data(bytearray(bgra), cairo.FORMAT_ARGB32, w, h)
            cr = context.get_cairo_context()
            sc = min(context.get_width() / w, context.get_height() / h)
            cr.save()
            cr.scale(sc, sc)
            cr.set_source_surface(surf, 0, 0)
            cr.paint()
            cr.restore()

        op.connect("draw-page", draw_page)
        op.run(Gtk.PrintOperationAction.PRINT_DIALOG, self)

    def _on_export_png(self, *_args):
        if not self.doc_info:
            return
        stem = Path(self.current_path or "folio").stem
        def do_png(out_path: str):
            ok = self.engine.export_png(self.current_page, 200.0, self.hidden_layers, out_path)
            if ok:
                self._set_status(f"Exported PNG -> {os.path.basename(out_path)}")
            else:
                self._show_message("Export Failed", self.engine.last_error(), error=True)
        self._choose_save_folio("Export Current Page as PNG", f"{stem}-page-{self.current_page + 1:04d}.png", do_png)

    # ---------- Interactive Zero-JS Form Filling & In-Box Ink Signing ----------
    def _recalc_forms(self, page_idx: int):
        res = self.engine.eval_forms(self.form_values)
        if res.get("ok"):
            self.form_computed = res.get("computed", {})
            self.form_errors = res.get("errors", [])
            if self.form_errors:
                self.form_bar_lbl.set_label(
                    f"Form: {len(self.form_errors)} validation notice(s) — {self.form_errors[0].get('message', '')}"
                )
            else:
                self.form_bar_lbl.set_label(
                    "Form valid — all zero-JS calculated formulas up to date. Click Flatten Form Values to bake in."
                )
        for p in range(len(self.page_pictures)):
            if p in self._page_cache:
                self._composite_page(p)

    def _activate_form_field(self, fld: dict, page_idx: int):
        fid = fld.get("id", "")
        ftype = fld.get("type", "text")
        is_signed = bool(self.doc_info and self.doc_info.get("signatures"))
        if ftype == "signature_box":
            bound = next((sg for sg in self.doc_info.get("signatures", []) if sg.get("field_id") == fid), None)
            if bound:
                self._set_status(f"Signature box '{fid}' is already signed by {bound.get('signer', '')}")
                return
            self._open_signature_pad_dialog(fid)
            return
        if is_signed:
            self._set_status(f"Field '{fid}' is locked read-only because this document is signed")
            return
        if fld.get("formula"):
            self._set_status(f"'{fid}' is auto-calculated by formula: {fld.get('formula')}")
            return
        if ftype == "checkbox":
            cur = self.form_values.get(fid, "false")
            self.form_values[fid] = "false" if cur == "true" else "true"
            self._recalc_forms(page_idx)
            self._set_status(f"Toggled '{fid}' -> {self.form_values[fid]}")
            return

        dlg = Gtk.Window(title=f"Edit Field: {fid}", transient_for=self, modal=True)
        dlg.set_default_size(360, 140)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(14)
        box.set_margin_bottom(14)
        box.set_margin_start(16)
        box.set_margin_end(16)
        dlg.set_child(box)

        lbl = Gtk.Label(label=f"Enter value for {fid} ({ftype}):", xalign=0)
        box.append(lbl)

        opts = fld.get("options", [])
        if ftype == "choice" and opts:
            widget = Gtk.DropDown.new_from_strings(opts)
            if self.form_values.get(fid) in opts:
                widget.set_selected(opts.index(self.form_values[fid]))
        else:
            widget = Gtk.Entry()
            widget.set_text(self.form_values.get(fid, ""))
            widget.set_activates_default(True)
        box.append(widget)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_c = Gtk.Button(label="Cancel")
        b_ok = Gtk.Button(label="Apply")
        b_ok.add_css_class("suggested-action")
        brow.append(b_c)
        brow.append(b_ok)
        box.append(brow)
        dlg.set_default_widget(b_ok)

        def on_apply(_b=None):
            if ftype == "choice" and opts:
                sel = widget.get_selected()
                val = opts[sel] if 0 <= sel < len(opts) else ""
            else:
                val = widget.get_text().strip()
            self.form_values[fid] = val
            dlg.close()
            self._recalc_forms(page_idx)
            self._set_status(f"Updated '{fid}' = {val}")

        b_c.connect("clicked", lambda _b: dlg.close())
        b_ok.connect("clicked", on_apply)
        if not (ftype == "choice" and opts):
            widget.connect("activate", on_apply)
        dlg.present()
        widget.grab_focus()
        if not (ftype == "choice" and opts):
            widget.select_region(0, -1)

    def _open_signature_pad_dialog(self, field_id: str):
        dlg = Gtk.Window(title=f"Sign in Box: {field_id} (Ed25519)", transient_for=self, modal=True)
        dlg.set_default_size(480, 360)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.set_margin_top(14)
        box.set_margin_bottom(14)
        box.set_margin_start(16)
        box.set_margin_end(16)
        dlg.set_child(box)

        box.append(Gtk.Label(label="Draw your signature below (cryptographically bound inside this box):", xalign=0))

        strokes: list[list[list[float]]] = []
        cur_stroke: list[list[float]] = []

        PAD_W, PAD_H = 440, 150
        pad = Gtk.Picture()
        pad.set_can_shrink(False)
        pad.set_size_request(PAD_W, PAD_H)
        pad.set_halign(Gtk.Align.CENTER)
        pad.add_css_class("card")
        pad.set_cursor(Gdk.Cursor.new_from_name("crosshair"))

        def render_pad():
            if HAS_PIL:
                img = Image.new("RGBA", (PAD_W, PAD_H), (255, 255, 248, 255))
                draw = ImageDraw.Draw(img)
                draw.rectangle([0, 0, PAD_W - 1, PAD_H - 1], outline=(180, 192, 210, 255), width=2)
                # Subtle baseline guide
                gy = int(PAD_H * 0.76)
                draw.line([(20, gy), (PAD_W - 20, gy)], fill=(215, 222, 232, 255), width=1)
                if not strokes and not cur_stroke:
                    fnt = _load_pil_font(13)
                    draw.text((22, gy - 22), "Sign here with mouse or stylus…", fill=(160, 170, 185, 255), font=fnt)
                for s in strokes + ([cur_stroke] if len(cur_stroke) >= 2 else []):
                    if len(s) < 2:
                        continue
                    pts = [(pt[0] * PAD_W, pt[1] * PAD_H) for pt in s]
                    draw.line(pts, fill=(18, 38, 118, 255), width=3, joint="curve")
                gbytes = GLib.Bytes.new(img.tobytes())
                tex = Gdk.MemoryTexture.new(PAD_W, PAD_H, Gdk.MemoryFormat.R8G8B8A8, gbytes, PAD_W * 4)
                pad.set_paintable(tex)

        render_pad()

        drag = Gtk.GestureDrag()
        drag.set_button(1)
        start_xy = [0.0, 0.0]

        def on_b(_g, sx, sy):
            w = max(1, pad.get_width() or PAD_W)
            h = max(1, pad.get_height() or PAD_H)
            start_xy[0], start_xy[1] = sx, sy
            cur_stroke.clear()
            cur_stroke.append([max(0.0, min(1.0, sx / w)), max(0.0, min(1.0, sy / h))])
            render_pad()

        def on_u(_g, ox, oy):
            w = max(1, pad.get_width() or PAD_W)
            h = max(1, pad.get_height() or PAD_H)
            x = max(0.0, min(1.0, (start_xy[0] + ox) / w))
            y = max(0.0, min(1.0, (start_xy[1] + oy) / h))
            cur_stroke.append([x, y])
            render_pad()

        def on_e(_g, _ox, _oy):
            if len(cur_stroke) >= 2:
                strokes.append(list(cur_stroke))
            cur_stroke.clear()
            render_pad()

        drag.connect("drag-begin", on_b)
        drag.connect("drag-update", on_u)
        drag.connect("drag-end", on_e)
        pad.add_controller(drag)
        box.append(pad)

        e_signer = Gtk.Entry()
        e_signer.set_placeholder_text("Signer Name <email@example.com>")
        e_signer.set_text(os.environ.get("USER", "Signer"))
        box.append(e_signer)

        krow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        e_key = Gtk.Entry()
        e_key.set_hexpand(True)
        e_key.set_text(str(Path.home() / ".folio_ed25519.sk"))
        b_gen = Gtk.Button(label="New Key")
        def on_gen(_b):
            sk = e_key.get_text().strip() or str(Path.home() / ".folio_ed25519.sk")
            pk = sk[:-3] + ".pk" if sk.endswith(".sk") else sk + ".pk"
            if self.engine.keygen(sk, pk):
                self._set_status(f"Generated Ed25519 keypair -> {sk}")
        b_gen.connect("clicked", on_gen)
        krow.append(e_key)
        krow.append(b_gen)
        box.append(krow)

        brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        brow.set_halign(Gtk.Align.END)
        b_clr = Gtk.Button(label="Clear")
        b_c = Gtk.Button(label="Cancel")
        b_as = Gtk.Button(label="Sign & Save As…")
        b_sign = Gtk.Button(label="Sign in Box")
        b_sign.add_css_class("suggested-action")
        brow.append(b_clr)
        brow.append(b_c)
        brow.append(b_as)
        brow.append(b_sign)
        box.append(brow)

        b_clr.connect("clicked", lambda _b: (strokes.clear(), cur_stroke.clear(), render_pad()))
        b_c.connect("clicked", lambda _b: dlg.close())

        def execute_sign(out_path: str, sk: str, signer: str):
            is_signed = bool(self.doc_info and self.doc_info.get("signatures"))
            has_editable = bool(self.doc_info) and any(
                f.get("type") != "signature_box" for f in self.doc_info.get("forms", [])
            )
            if not is_signed and has_editable:
                fres = self.engine.flatten_forms(self.form_values, out_path)
                if not fres.get("ok"):
                    self._show_message("Flatten Before Sign Failed", fres.get("error", "Unknown error"), error=True)
                    return
            res = self.engine.sign_field(sk, signer, field_id, strokes, out_path)
            if res.get("ok"):
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Signed inside '{field_id}' with Ed25519 + bound ink -> {os.path.basename(out_path)}")
            else:
                self._show_message("Sign Field Failed", res.get("error", "Unknown error"), error=True)

        def do_sign(save_as: bool):
            if not strokes:
                self._show_message("Draw Signature", "Please draw your signature in the pad first.", error=True)
                return
            is_signed = bool(self.doc_info and self.doc_info.get("signatures"))
            has_editable = bool(self.doc_info) and any(
                f.get("type") != "signature_box" for f in self.doc_info.get("forms", [])
            )
            if not is_signed and has_editable and self.form_errors:
                self._show_message(
                    "Incomplete Form",
                    f"Please fix form validation before signing: {self.form_errors[0].get('message', '')}",
                    error=True,
                )
                return
            sk = e_key.get_text().strip()
            signer = e_signer.get_text().strip() or "Signer"
            if not os.path.isfile(sk):
                pk = sk[:-3] + ".pk" if sk.endswith(".sk") else sk + ".pk"
                self.engine.keygen(sk, pk)
            dlg.close()
            if not save_as and self.current_path and self.current_path.endswith(".folio"):
                execute_sign(self.current_path, sk, signer)
            else:
                stem = Path(self.current_path or "signed.folio").stem
                self._choose_save_folio("Save Signed Document", f"{stem}-signed.folio", lambda p: execute_sign(p, sk, signer))

        b_as.connect("clicked", lambda _b: do_sign(True))
        b_sign.connect("clicked", lambda _b: do_sign(False))
        dlg.present()

    def _on_flatten_forms(self):
        if not self.doc_info or not self.doc_info.get("forms"):
            return
        stem = Path(self.current_path or "form").stem
        def do_flat(out_path: str):
            res = self.engine.flatten_forms(self.form_values, out_path)
            if res.get("ok"):
                self._apply_doc_info(res, out_path, keep_page=True)
                self._set_status(f"Flattened form values -> {os.path.basename(out_path)}")
            else:
                self._show_message("Flatten Failed", res.get("error", "Unknown error"), error=True)
        self._choose_save_folio("Save Flattened Form", f"{stem}-filled.folio", do_flat)

    def _on_export_pdf(self):
        if not self.doc_info:
            return
        stem = Path(self.current_path or "folio").stem
        def do_pdf(out_path: str):
            if self.engine.export_pdf(self.hidden_layers, out_path):
                n = len(self.doc_info.get("pages", []))
                self._set_status(f"Exported {n}-page vector PDF -> {os.path.basename(out_path)}")
            else:
                self._show_message("Export Failed", self.engine.last_error(), error=True)
        self._choose_save_folio("Export Vector PDF", f"{stem}.pdf", do_pdf)

    def _on_export_pwg(self):
        if not self.doc_info:
            return
        stem = Path(self.current_path or "folio").stem
        def do_pwg(out_path: str):
            if self.engine.export_pwg(300, out_path):
                self._set_status(f"Exported 300 DPI PWG Raster -> {os.path.basename(out_path)}")
            else:
                self._show_message("Export Failed", self.engine.last_error(), error=True)
        self._choose_save_folio("Export PWG 5102.4 Print Raster", f"{stem}.pwg", do_pwg)

    def _on_export_text(self, markdown: bool):
        if not self.doc_info:
            return
        ext = "md" if markdown else "txt"
        stem = Path(self.current_path or "folio").stem
        def do_txt(out_path: str):
            content = self.doc_info.get("markdown", "") if markdown else self.doc_info.get("text", "")
            try:
                Path(out_path).write_text(content, encoding="utf-8")
                self._set_status(f"Exported -> {os.path.basename(out_path)}")
            except OSError as exc:
                self._show_message("Export Failed", str(exc), error=True)
        self._choose_save_folio(f"Export {'Markdown' if markdown else 'Plain Text'}", f"{stem}.{ext}", do_txt)

    # ---------- Search ----------

    def _on_search_changed(self, entry):
        q = entry.get_text().strip().lower()
        self.search_query = q
        self.search_matches = []
        self.search_idx = -1
        if not q or not self.doc_info:
            self.search_count_lbl.set_text("")
            for i in list(self._page_cache.keys()):
                self._composite_page(i)
            return

        for node in self.doc_info.get("nodes", []):
            if q in (node.get("text") or "").lower():
                self.search_matches.append(node)

        for i in list(self._page_cache.keys()):
            self._composite_page(i)

        if self.search_matches:
            self.search_idx = 0
            self.search_count_lbl.set_text(f"1 / {len(self.search_matches)}")
            self.go_to_page(self.search_matches[0]["page"] - 1)
        else:
            self.search_count_lbl.set_text("0 matches")

    def _jump_search(self, step: int):
        if not self.search_matches:
            return
        prev_pg = self.search_matches[self.search_idx]["page"] - 1
        self.search_idx = (self.search_idx + step) % len(self.search_matches)
        self.search_count_lbl.set_text(f"{self.search_idx + 1} / {len(self.search_matches)}")
        new_pg = self.search_matches[self.search_idx]["page"] - 1
        self._composite_page(prev_pg)
        self.go_to_page(new_pg)
        self._composite_page(new_pg)

    # ---------- Semantic Text & Inspector ----------

    def _refresh_text_view(self):
        if not self.doc_info:
            return
        content = (
            self.doc_info.get("markdown", "")
            if self.chk_markdown.get_active()
            else self.doc_info.get("text", "")
        )
        self.text_view.get_buffer().set_text(content)

    def _on_copy_all_text(self, _btn):
        buf = self.text_view.get_buffer()
        start, end = buf.get_bounds()
        self.get_clipboard().set(buf.get_text(start, end, True))

    def _add_kv_grid(self, parent: Gtk.Box, heading: str, rows: list[tuple[str, str]]):
        h = Gtk.Label(xalign=0)
        h.set_markup(f"<span size='large' weight='bold'>{GLib.markup_escape_text(heading)}</span>")
        h.set_margin_top(6)
        parent.append(h)
        grid = Gtk.Grid(column_spacing=16, row_spacing=6)
        for r_idx, (k, v) in enumerate(rows):
            kl = Gtk.Label(label=k, xalign=0)
            kl.add_css_class("dim-label")
            vl = Gtk.Label(label=v, xalign=0)
            vl.set_selectable(True)
            vl.set_wrap(True)
            vl.set_wrap_mode(Pango.WrapMode.WORD_CHAR)
            if k in ("Integrity SHA-256", "Document ID"):
                vl.add_css_class("folio-mono")
            grid.attach(kl, 0, r_idx, 1, 1)
            grid.attach(vl, 1, r_idx, 1, 1)
        parent.append(grid)

    def _populate_inspector(self):
        self._clear_box(self.inspector_box)
        d = self.doc_info
        if not d:
            return
        meta_rows = [
            ("File", self.current_path or "—"),
            ("Title", d.get("title") or "—"),
            ("Authors", ", ".join(d.get("authors", [])) or "—"),
            ("Document ID", d.get("id") or "—"),
            ("Folio Version", f"v{d.get('folio', '1.0')}"),
            ("Created", d.get("created") or "—"),
            ("Origin", d.get("origin") or "—"),
            ("Generator", d.get("generator") or "—"),
            ("Color Space", d.get("color_space") or "—"),
            ("Font Embedding", f"{d.get('font_embedding', 'subset')} ({d.get('fonts_count', 0)} font(s))"),
            ("Pages", str(d.get("page_count", 0))),
            ("Encrypted", "Yes (.folio.enc Argon2id + XChaCha20-Poly1305)" if d.get("encrypted") else "No"),
            ("Integrity SHA-256", d.get("integrity_sha256") or "—"),
        ]
        self._add_kv_grid(self.inspector_box, "Document Metadata", meta_rows)

        issues = d.get("issues", [])
        val_rows = [("Status", "VALID — Conforms to Folio v1.0" if d.get("valid") else "INVALID")]
        if not issues:
            val_rows.append(("Issues", "None (0 errors, 0 warnings)"))
        else:
            for iss in issues:
                val_rows.append((f"[{iss.get('severity', 'error').upper()}] {iss.get('code', '')}", iss.get("message", "")))
        self._add_kv_grid(self.inspector_box, "Validation & Integrity", val_rows)

        sigs = d.get("signatures", [])
        sig_rows = [
            (s.get("file", "signature"), f"{s.get('signer', '')} [{s.get('alg', '')}, {s.get('created', '')}]")
            for s in sigs
        ] or [("Signatures", "None (unsigned document)")]
        self._add_kv_grid(self.inspector_box, "Cryptographic Signatures", sig_rows)

        atts = [a["path"] if isinstance(a, dict) else a for a in d.get("attachments", [])]
        self._add_kv_grid(self.inspector_box, "Archive Contents", [
            ("Layers", ", ".join(d.get("layers", [])) or "None"),
            ("Live Markups", f"{len(self.markups)} overlay(s)"),
            ("Attachments", ", ".join(atts) or "None"),
        ])


class FolioReaderApp(Gtk.Application):
    def __init__(self, lib_path: Path):
        super().__init__(
            application_id=APP_ID,
            flags=Gio.ApplicationFlags.HANDLES_OPEN | Gio.ApplicationFlags.NON_UNIQUE,
        )
        self.lib_path = lib_path
        self._css_loaded = False

    def _load_css(self):
        if self._css_loaded:
            return
        provider = Gtk.CssProvider()
        provider.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(), provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
        )
        self._css_loaded = True

    def do_activate(self):
        self._load_css()
        win = FolioReaderWindow(self, self.lib_path)
        win.present()

    def do_open(self, files, _n_files, _hint):
        self._load_css()
        for gf in files:
            win = FolioReaderWindow(self, self.lib_path)
            win.present()
            if gf.get_path():
                win.open_document(gf.get_path())


def find_shared_lib() -> Path:
    here = Path(__file__).resolve().parent
    for c in (here / "libfolio_viewer.so", here.parent / "gui" / "libfolio_viewer.so"):
        if c.exists():
            return c
    raise FileNotFoundError("Could not find libfolio_viewer.so.")


def main():
    app = FolioReaderApp(find_shared_lib())
    return app.run(sys.argv)


if __name__ == "__main__":
    sys.exit(main())
