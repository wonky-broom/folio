// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <set>
#include <vector>

namespace folio {

// Subsets a TrueType (glyf/loca) font to only the glyphs required for `codepoints`
// (plus GID 0 .notdef and any recursively referenced composite glyph components).
// Returns empty vector if the input is not a glyf-based TrueType font (caller keeps original).
std::vector<uint8_t> subset_truetype_font(const std::vector<uint8_t>& ttf_bytes,
                                          const std::set<uint32_t>& codepoints);

}  // namespace folio
