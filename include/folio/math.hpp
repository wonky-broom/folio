// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/folio.hpp"

#include <string>
#include <string_view>

namespace folio {

struct MathLayoutMetrics {
    double width_mm = 0.0;
    double ascent_mm = 0.0;
    double descent_mm = 0.0;
};

// Parse and typeset a LaTeX math expression (fractions, radicals, integrals, summations,
// superscripts, subscripts, Greek/math symbols) into .fpg drawing opcodes on `doc.pages[page_idx]`.
// Emits drawing commands bound to `#node <node_id>` (or active binding if node_id is empty).
MathLayoutMetrics render_latex_math(Document& doc,
                                    size_t page_idx,
                                    const std::string& node_id,
                                    const std::string& font_id,
                                    double size_mm,
                                    double x_mm,
                                    double baseline_y_mm,
                                    double r, double g, double b, double a,
                                    std::string_view latex,
                                    bool display_mode);

}  // namespace folio
