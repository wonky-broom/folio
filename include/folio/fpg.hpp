// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/types.hpp"

#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

enum class FpgOpKind {
    Node,
    Artifact,
    Layer,
    Save,
    Restore,
    Mtx,
    Alpha,
    Fill,
    Stroke,
    CmykFill,
    CmykStroke,
    LineWidth,
    LineCap,
    LineJoin,
    Dash,
    BeginPath,
    MoveTo,
    LineTo,
    CurveTo,
    ClosePath,
    Rect,
    DoFill,
    DoFillEo,
    DoStroke,
    Clip,
    Font,
    Text,
    Glyphs,
    Image
};

struct GlyphAdvance {
    uint32_t gid = 0;
    double dx = 0.0;
    double dy = 0.0;
    bool has_dy = false;
    double ox = 0.0;
    double oy = 0.0;
    bool has_offset = false;
};

struct FpgOp {
    FpgOpKind kind = FpgOpKind::Node;
    int line_number = 0;
    std::string str_arg;                  // node id, artifact role, font_id, asset_path, cap/join
    std::string text_arg;                 // UTF-8 text for text/glyphs
    std::vector<double> nums;             // coordinates, colors, matrix, dash, size
    std::vector<GlyphAdvance> glyphs;     // for glyphs opcode
};

struct FpgPage {
    std::string version = kFolioVersion;
    std::vector<FpgOp> ops;

    static Result<FpgPage> parse(std::string_view src);
    std::string serialize() const;
};

struct FpgAuditResult {
    std::map<std::string, std::string> node_texts;  // node_id -> concatenated visible UTF-8 text
    std::set<std::string> drawn_nodes;              // node_ids with at least one drawing op
    std::vector<ValidationIssue> issues;
};

// Audits a parsed .fpg page for:
// - Balanced save/restore stack (max depth 64)
// - Active #node or #artifact binding before every draw op
// - Visibility & legibility rules (alpha >= 0.05, font >= 0.7 mm, inside page bounds)
// - Font & image asset reference checks
FpgAuditResult audit_fpg_page(const FpgPage& page,
                              int page_number,
                              double page_width_mm,
                              double page_height_mm,
                              const Manifest& manifest);

std::string normalize_whitespace(std::string_view s);

}  // namespace folio
