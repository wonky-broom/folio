// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/folio.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace folio {

struct ImageBuffer {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;  // width * height * 4, premultiplied/straight sRGB RGBA8

    Status save_png(const std::string& path) const;
};

// Rasterize a single 0-indexed page of a Folio Document to an RGBA8 framebuffer at the given DPI.
// Uses opaque white paper canvas, premultiplied sRGB source-over compositing,
// unhinted OpenType/TrueType outline text, 2D vector paths, and embedded PNG/JPEG images.
// Optional hidden_layers omits drawing operations belonging to those #layer names.
Result<ImageBuffer> render_page(const Document& doc,
                                size_t page_index,
                                double dpi = 150.0,
                                const std::set<std::string>& hidden_layers = {});

// Export all pages of a Folio Document as a PWG 5102.4 Raster stream ("RaS2")
// ready for driverless IPP Everywhere / AirPrint / CUPS printing.
Status export_pwg_raster(const Document& doc, const std::string& out_path, int dpi = 300);

// Export all pages of a Folio Document as a native vector PDF 1.4 file with
// embedded TrueType fonts (Identity-H + ToUnicode for full UTF-8 copy/search),
// vector paths, PNG/JPEG images with alpha masks, mixed portrait/landscape pages,
// and clickable internal (#node_id) & external (https/mailto) hyperlinks.
Status export_pdf(const Document& doc,
                  const std::string& out_path,
                  const std::set<std::string>& hidden_layers = {});

}  // namespace folio
