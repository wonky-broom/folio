// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/folio.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace folio_studio {

enum class MarkupKind {
    TextBox = 0,
    Callout = 1,
    Highlight = 2,
    Box = 3,
    Arrow = 4,
    Pen = 5,
    Measure = 6,
    Redact = 7,
};

struct MarkupItem {
    std::string id;
    MarkupKind kind = MarkupKind::TextBox;
    int page = 1;  // 1-indexed
    double x1 = 0.0, y1 = 0.0;  // mm (box top-left or line start)
    double x2 = 0.0, y2 = 0.0;  // mm (box bottom-right or line end)
    double ax = 0.0, ay = 0.0;  // mm (Callout pointer arrow tip)
    std::vector<std::array<double, 2>> pts;  // mm (Pen freehand polyline)
    std::string text;
    std::string author = "Folio User";
    std::string created;
    bool locked = false;
    bool has_color = false;
    std::array<double, 3> color{0.82, 0.14, 0.14};  // RGB 0..1
};

inline const char* kind_to_str(MarkupKind k) {
    switch (k) {
        case MarkupKind::TextBox:   return "textbox";
        case MarkupKind::Callout:   return "callout";
        case MarkupKind::Highlight: return "highlight";
        case MarkupKind::Box:       return "box";
        case MarkupKind::Arrow:     return "arrow";
        case MarkupKind::Pen:       return "pen";
        case MarkupKind::Measure:   return "measure";
        case MarkupKind::Redact:    return "redact";
        default:                    return "textbox";
    }
}

inline MarkupKind str_to_kind(const std::string& s) {
    if (s == "callout")   return MarkupKind::Callout;
    if (s == "highlight") return MarkupKind::Highlight;
    if (s == "box")       return MarkupKind::Box;
    if (s == "arrow")     return MarkupKind::Arrow;
    if (s == "pen")       return MarkupKind::Pen;
    if (s == "measure")   return MarkupKind::Measure;
    if (s == "redact")    return MarkupKind::Redact;
    return MarkupKind::TextBox;
}

inline std::string format_measure_label(double x1, double y1, double x2, double y2,
                                        std::optional<double> scale_denom) {
    double dist_mm = std::hypot(x2 - x1, y2 - y1);
    char buf[96];
    if (scale_denom && *scale_denom > 1.001) {
        double real_mm = dist_mm * (*scale_denom);
        if (real_mm >= 1000.0) {
            std::snprintf(buf, sizeof(buf), "%.2f m (1:%.0f)", real_mm / 1000.0, *scale_denom);
        } else {
            std::snprintf(buf, sizeof(buf), "%.1f mm (1:%.0f)", real_mm, *scale_denom);
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f mm", dist_mm);
    }
    return std::string(buf);
}

inline folio::JsonValue markup_to_json(const MarkupItem& m) {
    folio::JsonValue::Object o;
    o["id"] = m.id;
    o["author"] = m.author;
    o["created"] = m.created;
    o["kind"] = std::string(kind_to_str(m.kind));
    o["locked"] = m.locked;
    o["page"] = m.page;
    folio::JsonValue::Array r;
    r.emplace_back(m.x1);
    r.emplace_back(m.y1);
    r.emplace_back(m.x2);
    r.emplace_back(m.y2);
    o["rect"] = std::move(r);
    if (m.kind == MarkupKind::Callout) {
        folio::JsonValue::Array a;
        a.emplace_back(m.ax);
        a.emplace_back(m.ay);
        o["arrow"] = std::move(a);
    }
    if (m.kind == MarkupKind::Pen && !m.pts.empty()) {
        folio::JsonValue::Array pa;
        for (const auto& p : m.pts) {
            folio::JsonValue::Array xy;
            xy.emplace_back(p[0]);
            xy.emplace_back(p[1]);
            pa.emplace_back(std::move(xy));
        }
        o["pts"] = std::move(pa);
    }
    o["text"] = m.text;
    if (m.has_color) {
        folio::JsonValue::Array ca;
        ca.emplace_back(m.color[0]);
        ca.emplace_back(m.color[1]);
        ca.emplace_back(m.color[2]);
        o["color"] = std::move(ca);
    }
    return folio::JsonValue(std::move(o));
}

inline MarkupItem markup_from_json_obj(const folio::JsonValue& obj, const std::string& fallback_id, int idx) {
    MarkupItem m;
    m.id = fallback_id;
    if (const auto* v = obj.get("id"); v && v->is_string() && !v->as_string().empty()) m.id = v->as_string();
    if (const auto* v = obj.get("kind"); v && v->is_string()) m.kind = str_to_kind(v->as_string());
    if (const auto* v = obj.get("page"); v && v->is_number()) m.page = std::max(1, v->as_int());
    if (const auto* v = obj.get("text"); v && v->is_string()) m.text = v->as_string();
    if (const auto* v = obj.get("author"); v && v->is_string()) m.author = v->as_string();
    if (const auto* v = obj.get("created"); v && v->is_string()) m.created = v->as_string();
    if (const auto* v = obj.get("locked"); v && v->is_bool()) m.locked = v->as_bool();
    if (const auto* v = obj.get("color"); v && v->is_array() && v->as_array().size() == 3) {
        m.has_color = true;
        m.color = {v->as_array()[0].as_number(), v->as_array()[1].as_number(), v->as_array()[2].as_number()};
    }
    if (const auto* v = obj.get("rect"); v && v->is_array() && v->as_array().size() == 4) {
        m.x1 = v->as_array()[0].as_number();
        m.y1 = v->as_array()[1].as_number();
        m.x2 = v->as_array()[2].as_number();
        m.y2 = v->as_array()[3].as_number();
    } else {
        m.x1 = 14.0;
        m.y1 = 10.0 + double(idx - 1) * 12.0;
        m.x2 = m.x1 + 52.0;
        m.y2 = m.y1 + 12.0;
    }
    if (const auto* v = obj.get("arrow"); v && v->is_array() && v->as_array().size() == 2) {
        m.ax = v->as_array()[0].as_number();
        m.ay = v->as_array()[1].as_number();
    } else {
        m.ax = m.x1 - 12.0;
        m.ay = m.y1 + 6.0;
    }
    if (const auto* v = obj.get("pts"); v && v->is_array()) {
        for (const auto& pt : v->as_array()) {
            if (pt.is_array() && pt.as_array().size() == 2) {
                m.pts.push_back({pt.as_array()[0].as_number(), pt.as_array()[1].as_number()});
            }
        }
    }
    return m;
}

inline std::vector<MarkupItem> parse_markups_json_array(const std::string& json_str) {
    std::vector<MarkupItem> out;
    if (json_str.empty()) return out;
    auto parsed = folio::JsonValue::parse(json_str);
    if (!parsed || !parsed.value().is_array()) return out;
    int idx = 1;
    for (const auto& item : parsed.value().as_array()) {
        if (!item.is_object()) continue;
        char idbuf[48];
        std::snprintf(idbuf, sizeof(idbuf), "overlays/m-%03d.json", idx);
        out.push_back(markup_from_json_obj(item, idbuf, idx));
        ++idx;
    }
    return out;
}

inline std::vector<MarkupItem> load_markups_from_doc(const folio::Document& doc) {
    std::vector<MarkupItem> out;
    int idx = 1;
    for (const auto& [path, raw] : doc.overlays) {
        auto j = folio::JsonValue::parse(raw);
        if (!j || !j.value().is_object()) continue;
        out.push_back(markup_from_json_obj(j.value(), path, idx));
        ++idx;
    }
    return out;
}

inline void save_markups_to_doc(folio::Document& doc, const std::vector<MarkupItem>& items) {
    doc.overlays.clear();
    size_t idx = 1;
    for (const auto& m : items) {
        if (m.kind == MarkupKind::Redact) continue;  // Staged redactions are applied destructively
        folio::JsonValue::Object o;
        o["author"] = m.author;
        o["created"] = m.created;
        o["kind"] = std::string(kind_to_str(m.kind));
        o["locked"] = m.locked;
        o["page"] = m.page;
        folio::JsonValue::Array r;
        r.emplace_back(m.x1); r.emplace_back(m.y1); r.emplace_back(m.x2); r.emplace_back(m.y2);
        o["rect"] = std::move(r);
        if (m.kind == MarkupKind::Callout) {
            folio::JsonValue::Array a;
            a.emplace_back(m.ax); a.emplace_back(m.ay);
            o["arrow"] = std::move(a);
        }
        if (m.kind == MarkupKind::Pen && !m.pts.empty()) {
            folio::JsonValue::Array pa;
            for (const auto& p : m.pts) {
                folio::JsonValue::Array xy;
                xy.emplace_back(p[0]); xy.emplace_back(p[1]);
                pa.emplace_back(std::move(xy));
            }
            o["pts"] = std::move(pa);
        }
        o["text"] = m.text;
        if (m.has_color) {
            folio::JsonValue::Array ca;
            ca.emplace_back(m.color[0]);
            ca.emplace_back(m.color[1]);
            ca.emplace_back(m.color[2]);
            o["color"] = std::move(ca);
        }
        char key[48];
        std::snprintf(key, sizeof(key), "overlays/m-%03zu.json", idx++);
        doc.overlays[key] = folio::JsonValue(std::move(o)).dump_canonical();
    }
}

// Batch-apply all staged MarkupKind::Redact boxes destructively (SPEC 10.2)
inline size_t apply_staged_redactions(folio::Document& doc, const std::vector<MarkupItem>& items) {
    size_t total_chars = 0;
    for (const auto& m : items) {
        if (m.kind != MarkupKind::Redact) continue;
        size_t c = 0;
        double x0 = std::min(m.x1, m.x2), y0 = std::min(m.y1, m.y2);
        double x1 = std::max(m.x1, m.x2), y1 = std::max(m.y1, m.y2);
        doc.redact_rect(m.page, x0, y0, x1, y1, &c);
        total_chars += c;
    }
    return total_chars;
}

inline void flatten_markups_into_fpg(folio::Document& doc, const std::vector<MarkupItem>& items) {
    apply_staged_redactions(doc, items);
    std::string body_font;
    if (doc.manifest.fonts.count("f_body")) body_font = "f_body";
    else if (!doc.manifest.fonts.empty()) body_font = doc.manifest.fonts.begin()->first;

    for (const auto& m : items) {
        if (m.kind == MarkupKind::Redact) continue;
        if (m.page < 1 || size_t(m.page) > doc.pages.size()) continue;
        auto& ops = doc.pages[size_t(m.page - 1)].ops;
        ops.push_back(folio::FpgOp{folio::FpgOpKind::Layer, 0, "annotations", "", {}, {}});
        ops.push_back(folio::FpgOp{folio::FpgOpKind::Artifact, 0, "bg", "", {}, {}});

        double rx = std::min(m.x1, m.x2), ry = std::min(m.y1, m.y2);
        double rw = std::fabs(m.x2 - m.x1), rh = std::fabs(m.y2 - m.y1);

        double cr = m.has_color ? m.color[0] : 0.82;
        double cg = m.has_color ? m.color[1] : 0.14;
        double cb = m.has_color ? m.color[2] : 0.14;

        if (m.kind == MarkupKind::Highlight) {
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {1.0, 0.93, 0.20, 0.36}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {rx, ry, std::max(1.0, rw), std::max(1.0, rh)}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});
        } else if (m.kind == MarkupKind::Box || m.kind == MarkupKind::TextBox || m.kind == MarkupKind::Callout) {
            double bw = std::max(8.0, rw), bh = std::max(6.0, rh);
            if (m.kind == MarkupKind::TextBox || m.kind == MarkupKind::Callout) {
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {1.0, 0.99, 0.92, 0.95}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {rx, ry, bw, bh}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});
            }
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {cr, cg, cb, 1.0}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {0.45}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Rect, 0, "", "", {rx, ry, std::max(4.0, rw), std::max(4.0, rh)}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
            if (m.kind == MarkupKind::Callout) {
                // Anchor to nearest edge of the box (never draw through the box center!)
                double ax_c = std::clamp(m.ax, rx, rx + bw);
                double ay_c = std::clamp(m.ay, ry, ry + bh);
                if (m.ax < rx) ax_c = rx;
                else if (m.ax > rx + bw) ax_c = rx + bw;
                else if (m.ay < ry) ay_c = ry;
                else ay_c = ry + bh;

                ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {ax_c, ay_c}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {m.ax, m.ay}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});

                // Crisp filled arrowhead at (m.ax, m.ay)
                double ang = std::atan2(m.ay - ay_c, m.ax - ax_c);
                double ah = 2.8;
                double p1x = m.ax - ah * std::cos(ang - 0.45);
                double p1y = m.ay - ah * std::sin(ang - 0.45);
                double p2x = m.ax - ah * std::cos(ang + 0.45);
                double p2y = m.ay - ah * std::sin(ang + 0.45);
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {cr, cg, cb, 1.0}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {m.ax, m.ay}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {p1x, p1y}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {p2x, p2y}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::ClosePath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});
            }
            if ((m.kind == MarkupKind::TextBox || m.kind == MarkupKind::Callout) &&
                !m.text.empty() && !body_font.empty()) {
                double sz = 3.2;
                double lh = 4.0;
                double max_chars = std::max(4.0, (bw - 4.0) / (sz * 0.52));
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Font, 0, body_font, "", {sz}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {0.10, 0.10, 0.12, 1.0}, {}});
                std::istringstream iss(m.text);
                std::string word, line;
                double ty = ry + 4.4;
                while (iss >> word) {
                    std::string cand = line.empty() ? word : (line + " " + word);
                    if (!line.empty() && double(cand.size()) > max_chars) {
                        if (ty <= ry + bh - 1.2) {
                            ops.push_back(folio::FpgOp{folio::FpgOpKind::Text, 0, "", line, {rx + 2.0, ty}, {}});
                        }
                        ty += lh;
                        line = word;
                    } else {
                        line = cand;
                    }
                }
                if (!line.empty() && ty <= ry + bh - 1.2) {
                    ops.push_back(folio::FpgOp{folio::FpgOpKind::Text, 0, "", line, {rx + 2.0, ty}, {}});
                }
            }
        } else if (m.kind == MarkupKind::Arrow || m.kind == MarkupKind::Measure) {
            bool meas = (m.kind == MarkupKind::Measure);
            double lr = meas ? (m.has_color ? cr : 0.09) : cr;
            double lg = meas ? (m.has_color ? cg : 0.30) : cg;
            double lb = meas ? (m.has_color ? cb : 0.72) : cb;
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {lr, lg, lb, 1.0}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {0.45}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {m.x1, m.y1}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {m.x2, m.y2}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
            if (!meas) {
                double ang = std::atan2(m.y2 - m.y1, m.x2 - m.x1);
                double ah = 2.8;
                double p1x = m.x2 - ah * std::cos(ang - 0.45);
                double p1y = m.y2 - ah * std::sin(ang - 0.45);
                double p2x = m.x2 - ah * std::cos(ang + 0.45);
                double p2y = m.y2 - ah * std::sin(ang + 0.45);
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {lr, lg, lb, 1.0}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {m.x2, m.y2}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {p1x, p1y}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {p2x, p2y}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::ClosePath, 0, "", "", {}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::DoFill, 0, "", "", {}, {}});
            }
            if (meas && !m.text.empty() && !body_font.empty()) {
                double mx = 0.5 * (m.x1 + m.x2), my = 0.5 * (m.y1 + m.y2);
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Font, 0, body_font, "", {2.8}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Fill, 0, "", "", {lr, lg, lb, 1.0}, {}});
                ops.push_back(folio::FpgOp{folio::FpgOpKind::Text, 0, "", m.text, {mx + 1.5, my - 1.5}, {}});
            }
        } else if (m.kind == MarkupKind::Pen && m.pts.size() >= 2) {
            ops.push_back(folio::FpgOp{folio::FpgOpKind::Stroke, 0, "", "", {cr, cg, cb, 1.0}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::LineWidth, 0, "", "", {0.55}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::BeginPath, 0, "", "", {}, {}});
            ops.push_back(folio::FpgOp{folio::FpgOpKind::MoveTo, 0, "", "", {m.pts[0][0], m.pts[0][1]}, {}});
            for (size_t i = 1; i < m.pts.size(); ++i) {
                ops.push_back(folio::FpgOp{folio::FpgOpKind::LineTo, 0, "", "", {m.pts[i][0], m.pts[i][1]}, {}});
            }
            ops.push_back(folio::FpgOp{folio::FpgOpKind::DoStroke, 0, "", "", {}, {}});
        }
    }
    doc.overlays.clear();
}

}  // namespace folio_studio
