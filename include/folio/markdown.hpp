// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/folio.hpp"

#include <string>
#include <string_view>

namespace folio {

struct MarkdownOptions {
    std::string title;
    std::string author = "Unknown";
    std::string lang = "en";
    std::string created = "2026-12-28T00:00:00Z";
    double page_width_mm = 210.0;   // A4
    double page_height_mm = 297.0;  // A4
    double margin_mm = 20.0;
};

// Compiles UTF-8 Markdown into a complete, multi-page, parity-verified Folio v1.0 Document.
Document compile_markdown(std::string_view markdown, const MarkdownOptions& opts = {});

}  // namespace folio
