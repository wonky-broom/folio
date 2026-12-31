// SPDX-License-Identifier: Apache-2.0
#include "folio/render.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>

namespace folio {

namespace {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

struct Mat2D {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

    Vec2 apply(double x, double y) const {
        return {a * x + c * y + e, b * x + d * y + f};
    }

    Mat2D mul(const Mat2D& o) const {
        return {
            a * o.a + c * o.b,
            b * o.a + d * o.b,
            a * o.c + c * o.d,
            b * o.c + d * o.d,
            a * o.e + c * o.f + e,
            b * o.e + d * o.f + f
        };
    }

    double scale_y() const { return std::hypot(c, d); }
    double scale_avg() const { return 0.5 * (std::hypot(a, b) + std::hypot(c, d)); }
};

struct ColorRGBA {
    double r = 0, g = 0, b = 0, a = 1;
};

struct ClipRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::shared_ptr<std::vector<uint8_t>> mask;  // optional 1B/px polygon clip mask
    int mask_w = 0, mask_h = 0;
};

struct RenderState {
    Mat2D mtx;
    ColorRGBA fill{0, 0, 0, 1};
    ColorRGBA stroke{0, 0, 0, 1};
    double alpha = 1.0;
    double lw_mm = 0.35;
    std::string cap = "butt";
    std::string join = "miter";
    std::vector<double> dash_mm;
    std::string font_id;
    double font_size_mm = 3.8;
    ClipRect clip;
};

// Premultiplied sRGB Porter-Duff source-over compositing onto opaque white canvas
inline void blend_pixel(ImageBuffer& img, int x, int y, const ClipRect& clip,
                        double sr, double sg, double sb, double sa) {
    if (x < clip.x0 || x >= clip.x1 || y < clip.y0 || y >= clip.y1) return;
    if (clip.mask && (*clip.mask)[size_t(y) * size_t(clip.mask_w) + size_t(x)] == 0) return;
    if (sa <= 0.0) return;
    sa = std::clamp(sa, 0.0, 1.0);
    size_t idx = (size_t(y) * size_t(img.width) + size_t(x)) * 4;
    double dr = img.rgba[idx + 0] / 255.0;
    double dg = img.rgba[idx + 1] / 255.0;
    double db = img.rgba[idx + 2] / 255.0;
    double inv = 1.0 - sa;
    double or_ = sr * sa + dr * inv;
    double og_ = sg * sa + dg * inv;
    double ob_ = sb * sa + db * inv;
    img.rgba[idx + 0] = static_cast<uint8_t>(std::clamp(std::lround(or_ * 255.0), 0l, 255l));
    img.rgba[idx + 1] = static_cast<uint8_t>(std::clamp(std::lround(og_ * 255.0), 0l, 255l));
    img.rgba[idx + 2] = static_cast<uint8_t>(std::clamp(std::lround(ob_ * 255.0), 0l, 255l));
    img.rgba[idx + 3] = 255;
}

struct Subpath {
    std::vector<Vec2> pts;
    bool closed = false;
};

// Decode next UTF-8 codepoint
bool next_utf8(std::string_view s, size_t& pos, uint32_t& cp) {
    if (pos >= s.size()) return false;
    unsigned char c = static_cast<unsigned char>(s[pos++]);
    if (c < 0x80) {
        cp = c;
    } else if ((c & 0xE0) == 0xC0 && pos < s.size()) {
        cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[pos++]) & 0x3F);
    } else if ((c & 0xF0) == 0xE0 && pos + 1 < s.size()) {
        cp = ((c & 0x0F) << 12) |
             ((static_cast<unsigned char>(s[pos]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[pos + 1]) & 0x3F);
        pos += 2;
    } else if ((c & 0xF8) == 0xF0 && pos + 2 < s.size()) {
        cp = ((c & 0x07) << 18) |
             ((static_cast<unsigned char>(s[pos]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[pos + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[pos + 2]) & 0x3F);
        pos += 3;
    } else {
        cp = 0xFFFD;
    }
    return true;
}

// 4x vertical supersampled scanline polygon filler (non-zero or even-odd)
void fill_subpaths(ImageBuffer& img,
                   const std::vector<Subpath>& subpaths,
                   const ClipRect& clip,
                   const ColorRGBA& col,
                   double global_alpha,
                   bool even_odd) {
    double a = col.a * global_alpha;
    if (a <= 0.0 || subpaths.empty()) return;

    struct Edge {
        double x0, y0, x1, y1;
        int dir;
    };
    std::vector<Edge> edges;
    double min_y = 1e9, max_y = -1e9;
    for (const auto& sp : subpaths) {
        if (sp.pts.size() < 2) continue;
        size_t n = sp.pts.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2& p0 = sp.pts[i];
            const Vec2& p1 = sp.pts[(i + 1) % n];
            if (std::fabs(p0.y - p1.y) < 1e-6) continue;
            if (p0.y < p1.y) {
                edges.push_back({p0.x, p0.y, p1.x, p1.y, +1});
                min_y = std::min(min_y, p0.y);
                max_y = std::max(max_y, p1.y);
            } else {
                edges.push_back({p1.x, p1.y, p0.x, p0.y, -1});
                min_y = std::min(min_y, p1.y);
                max_y = std::max(max_y, p0.y);
            }
        }
    }
    if (edges.empty()) return;

    int y_start = std::max(clip.y0, int(std::floor(min_y)));
    int y_end = std::min(clip.y1 - 1, int(std::ceil(max_y)));
    constexpr int kSub = 4;
    std::vector<std::pair<double, int>> xs;

    for (int y = y_start; y <= y_end; ++y) {
        std::vector<float> cov(size_t(img.width), 0.0f);
        int row_min_x = img.width, row_max_x = -1;
        for (int s = 0; s < kSub; ++s) {
            double sy = double(y) + (double(s) + 0.5) / double(kSub);
            xs.clear();
            for (const auto& e : edges) {
                if (sy >= e.y0 && sy < e.y1) {
                    double t = (sy - e.y0) / (e.y1 - e.y0);
                    xs.push_back({e.x0 + t * (e.x1 - e.x0), e.dir});
                }
            }
            if (xs.empty()) continue;
            std::sort(xs.begin(), xs.end(), [](const auto& a1, const auto& a2) { return a1.first < a2.first; });

            int winding = 0;
            bool inside = false;
            double span_start = 0.0;
            for (const auto& [x, dir] : xs) {
                bool was_inside = inside;
                winding += dir;
                inside = even_odd ? ((winding & 1) != 0) : (winding != 0);
                if (!was_inside && inside) {
                    span_start = x;
                } else if (was_inside && !inside) {
                    int ix0 = std::max(clip.x0, int(std::floor(span_start)));
                    int ix1 = std::min(clip.x1 - 1, int(std::floor(x)));
                    if (ix0 <= ix1) {
                        row_min_x = std::min(row_min_x, ix0);
                        row_max_x = std::max(row_max_x, ix1);
                        for (int ix = ix0; ix <= ix1; ++ix) {
                            double c0 = std::max(double(ix), span_start);
                            double c1 = std::min(double(ix + 1), x);
                            if (c1 > c0) cov[size_t(ix)] += float((c1 - c0) / double(kSub));
                        }
                    }
                }
            }
        }
        for (int x = row_min_x; x <= row_max_x; ++x) {
            if (cov[size_t(x)] > 0.0f) {
                blend_pixel(img, x, y, clip, col.r, col.g, col.b, a * double(cov[size_t(x)]));
            }
        }
    }
}

void stroke_segment(ImageBuffer& img,
                    Vec2 p0, Vec2 p1,
                    double width_px,
                    const std::string& cap,
                    const ClipRect& clip,
                    const ColorRGBA& col,
                    double global_alpha) {
    double dx = p1.x - p0.x;
    double dy = p1.y - p0.y;
    double len = std::hypot(dx, dy);
    if (len < 1e-6) return;
    double half = std::max(0.5, width_px * 0.5);
    double ux = dx / len, uy = dy / len;
    double nx = -uy * half, ny = ux * half;
    Vec2 a = p0, b = p1;
    if (cap == "square") {
        a.x -= ux * half; a.y -= uy * half;
        b.x += ux * half; b.y += uy * half;
    }
    Subpath quad;
    quad.closed = true;
    quad.pts = {
        {a.x + nx, a.y + ny},
        {b.x + nx, b.y + ny},
        {b.x - nx, b.y - ny},
        {a.x - nx, a.y - ny}
    };
    fill_subpaths(img, {quad}, clip, col, global_alpha, false);
    if (cap == "round" && half >= 1.0) {
        auto draw_cap = [&](Vec2 c) {
            Subpath circ;
            circ.closed = true;
            for (int k = 0; k < 12; ++k) {
                double ang = (2.0 * 3.14159265358979323846 * k) / 12.0;
                circ.pts.push_back({c.x + std::cos(ang) * half, c.y + std::sin(ang) * half});
            }
            fill_subpaths(img, {circ}, clip, col, global_alpha, false);
        };
        draw_cap(p0);
        draw_cap(p1);
    }
}

void stroke_dashed_segment(ImageBuffer& img,
                           Vec2 p0, Vec2 p1,
                           double width_px,
                           const std::string& cap,
                           const std::vector<double>& dash_px,
                           const ClipRect& clip,
                           const ColorRGBA& col,
                           double global_alpha) {
    if (dash_px.empty()) {
        stroke_segment(img, p0, p1, width_px, cap, clip, col, global_alpha);
        return;
    }
    double dx = p1.x - p0.x, dy = p1.y - p0.y;
    double total = std::hypot(dx, dy);
    if (total < 1e-6) return;
    double ux = dx / total, uy = dy / total;
    double dist = 0.0;
    size_t idx = 0;
    bool draw = true;
    while (dist < total) {
        double seg = std::max(0.5, dash_px[idx % dash_px.size()]);
        double next = std::min(total, dist + seg);
        if (draw) {
            stroke_segment(img,
                           {p0.x + ux * dist, p0.y + uy * dist},
                           {p0.x + ux * next, p0.y + uy * next},
                           width_px, cap, clip, col, global_alpha);
        }
        dist = next;
        draw = !draw;
        ++idx;
    }
}

void draw_image_bilinear(ImageBuffer& img,
                         const uint8_t* src, int sw, int sh,
                         double dx, double dy, double dw, double dh,
                         const ClipRect& clip, double global_alpha) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    int x0 = std::max(clip.x0, int(std::floor(dx)));
    int y0 = std::max(clip.y0, int(std::floor(dy)));
    int x1 = std::min(clip.x1 - 1, int(std::ceil(dx + dw)));
    int y1 = std::min(clip.y1 - 1, int(std::ceil(dy + dh)));

    for (int y = y0; y <= y1; ++y) {
        double v = (double(y) + 0.5 - dy) / dh * double(sh - 1);
        int sy0 = std::clamp(int(std::floor(v)), 0, sh - 1);
        int sy1 = std::clamp(sy0 + 1, 0, sh - 1);
        double fy = v - double(sy0);
        for (int x = x0; x <= x1; ++x) {
            double u = (double(x) + 0.5 - dx) / dw * double(sw - 1);
            int sx0 = std::clamp(int(std::floor(u)), 0, sw - 1);
            int sx1 = std::clamp(sx0 + 1, 0, sw - 1);
            double fx = u - double(sx0);

            auto sample = [&](int sx, int sy, int ch) {
                return double(src[(size_t(sy) * size_t(sw) + size_t(sx)) * 4 + size_t(ch)]) / 255.0;
            };
            auto interp = [&](int ch) {
                double a0 = sample(sx0, sy0, ch) * (1 - fx) + sample(sx1, sy0, ch) * fx;
                double a1 = sample(sx0, sy1, ch) * (1 - fx) + sample(sx1, sy1, ch) * fx;
                return a0 * (1 - fy) + a1 * fy;
            };
            blend_pixel(img, x, y, clip, interp(0), interp(1), interp(2), interp(3) * global_alpha);
        }
    }
}

void write_be32(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>((v >> 24) & 0xff);
    dst[1] = static_cast<uint8_t>((v >> 16) & 0xff);
    dst[2] = static_cast<uint8_t>((v >> 8) & 0xff);
    dst[3] = static_cast<uint8_t>(v & 0xff);
}

// PackBits RGB scanline encoder for PWG 5102.4 Raster (24-bit RGB pixels, 3 bytes/pixel)
void packbits_pwg_rgb_line(const uint8_t* rgba_row, int width, std::vector<uint8_t>& out) {
    int x = 0;
    while (x < width) {
        // Check for run of identical RGB pixels
        int run = 1;
        while (x + run < width && run < 128) {
            const uint8_t* p0 = rgba_row + size_t(x) * 4;
            const uint8_t* p1 = rgba_row + size_t(x + run) * 4;
            if (p0[0] == p1[0] && p0[1] == p1[1] && p0[2] == p1[2]) {
                ++run;
            } else {
                break;
            }
        }
        if (run >= 2) {
            out.push_back(static_cast<uint8_t>(run - 1));  // 0..127 -> repeat (n+1) times
            const uint8_t* p = rgba_row + size_t(x) * 4;
            out.push_back(p[0]);
            out.push_back(p[1]);
            out.push_back(p[2]);
            x += run;
        } else {
            int start = x;
            int lit = 1;
            ++x;
            while (x < width && lit < 128) {
                if (x + 1 < width) {
                    const uint8_t* p0 = rgba_row + size_t(x) * 4;
                    const uint8_t* p1 = rgba_row + size_t(x + 1) * 4;
                    if (p0[0] == p1[0] && p0[1] == p1[1] && p0[2] == p1[2]) break;
                }
                ++lit;
                ++x;
            }
            out.push_back(static_cast<uint8_t>(257 - lit));  // 256..129 -> (257-n) literal pixels
            for (int k = 0; k < lit; ++k) {
                const uint8_t* p = rgba_row + size_t(start + k) * 4;
                out.push_back(p[0]);
                out.push_back(p[1]);
                out.push_back(p[2]);
            }
        }
    }
}

}  // namespace

Status ImageBuffer::save_png(const std::string& path) const {
    if (width <= 0 || height <= 0 || rgba.size() != size_t(width) * size_t(height) * 4) {
        return Status::failure("PNG_INVALID", "Invalid ImageBuffer dimensions");
    }
    int ok = stbi_write_png(path.c_str(), width, height, 4, rgba.data(), width * 4);
    if (!ok) return Status::failure("PNG_WRITE", "Failed to write PNG: " + path);
    return Status::success();
}

Result<ImageBuffer> render_page(const Document& doc,
                                size_t page_index,
                                double dpi,
                                const std::set<std::string>& hidden_layers) {
    if (page_index >= doc.pages.size() || page_index >= doc.manifest.pages.size()) {
        return Result<ImageBuffer>::failure("RENDER_PAGE", "Page index out of range");
    }
    if (dpi <= 0.0 || dpi > 2400.0) {
        return Result<ImageBuffer>::failure("RENDER_DPI", "DPI must be in (0, 2400]");
    }

    const auto& pd = doc.manifest.pages[page_index];
    const auto& page = doc.pages[page_index];
    const double px_per_mm = dpi / 25.4;

    ImageBuffer img;
    img.width = std::max(1, int(std::lround(pd.width * px_per_mm)));
    img.height = std::max(1, int(std::lround(pd.height * px_per_mm)));
    // Spec Section 7.3: opaque white paper canvas (255, 255, 255, 255)
    img.rgba.assign(size_t(img.width) * size_t(img.height) * 4, 255);

    // Load embedded TrueType/OpenType fonts into stb_truetype cache
    struct LoadedFont {
        stbtt_fontinfo info{};
        bool valid = false;
    };
    std::map<std::string, LoadedFont> font_cache;
    for (const auto& [fid, fd] : doc.manifest.fonts) {
        auto ait = doc.assets.find(fd.asset);
        if (ait == doc.assets.end() || ait->second.size() < 16) continue;
        LoadedFont lf;
        if (stbtt_InitFont(&lf.info, ait->second.data(), 0)) {
            lf.valid = true;
            font_cache[fid] = lf;
        }
    }

    RenderState st;
    st.mtx = Mat2D{px_per_mm, 0, 0, px_per_mm, 0, 0};
    st.clip = ClipRect{0, 0, img.width, img.height};
    std::vector<RenderState> stack;
    std::vector<Subpath> path;

    auto draw_glyph_at = [&](const stbtt_fontinfo& fi, int gid, float scale,
                             double gx, double gy, const ColorRGBA& col, double ga) {
        int w = 0, h = 0, xoff = 0, yoff = 0;
        unsigned char* bmp = stbtt_GetGlyphBitmapSubpixel(
            &fi, scale, scale, 0.0f, 0.0f, gid, &w, &h, &xoff, &yoff);
        if (!bmp) return;
        int bx = int(std::lround(gx)) + xoff;
        int by = int(std::lround(gy)) + yoff;
        for (int py = 0; py < h; ++py) {
            for (int px = 0; px < w; ++px) {
                double cov = double(bmp[py * w + px]) / 255.0;
                if (cov > 0.0) {
                    blend_pixel(img, bx + px, by + py, st.clip, col.r, col.g, col.b, col.a * ga * cov);
                }
            }
        }
        stbtt_FreeBitmap(bmp, nullptr);
    };

    std::string cur_layer = "default";
    auto layer_visible = [&]() -> bool {
        return hidden_layers.empty() || hidden_layers.count(cur_layer) == 0;
    };

    for (const auto& op : page.ops) {
        switch (op.kind) {
            case FpgOpKind::Layer:
                cur_layer = op.str_arg.empty() ? "default" : op.str_arg;
                break;
            case FpgOpKind::Save:
                if (int(stack.size()) < kMaxGraphicsDepth) stack.push_back(st);
                break;
            case FpgOpKind::Restore:
                if (!stack.empty()) {
                    st = stack.back();
                    stack.pop_back();
                }
                break;
            case FpgOpKind::Mtx:
                st.mtx = st.mtx.mul(Mat2D{op.nums[0], op.nums[1], op.nums[2], op.nums[3], op.nums[4], op.nums[5]});
                break;
            case FpgOpKind::Alpha:
                st.alpha = op.nums[0];
                break;
            case FpgOpKind::Fill:
                st.fill = ColorRGBA{op.nums[0], op.nums[1], op.nums[2], op.nums[3]};
                break;
            case FpgOpKind::Stroke:
                st.stroke = ColorRGBA{op.nums[0], op.nums[1], op.nums[2], op.nums[3]};
                break;
            case FpgOpKind::CmykFill: {
                double c = op.nums[0], m = op.nums[1], y = op.nums[2], k = op.nums[3];
                st.fill = ColorRGBA{(1 - c) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k), op.nums[4]};
                break;
            }
            case FpgOpKind::CmykStroke: {
                double c = op.nums[0], m = op.nums[1], y = op.nums[2], k = op.nums[3];
                st.stroke = ColorRGBA{(1 - c) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k), op.nums[4]};
                break;
            }
            case FpgOpKind::LineWidth:
                st.lw_mm = op.nums[0];
                break;
            case FpgOpKind::LineCap:
                st.cap = op.str_arg;
                break;
            case FpgOpKind::LineJoin:
                st.join = op.str_arg;
                break;
            case FpgOpKind::Dash:
                st.dash_mm = op.nums;
                break;
            case FpgOpKind::BeginPath:
                path.clear();
                break;
            case FpgOpKind::MoveTo:
                path.push_back(Subpath{{st.mtx.apply(op.nums[0], op.nums[1])}, false});
                break;
            case FpgOpKind::LineTo:
                if (path.empty()) path.push_back(Subpath{{st.mtx.apply(op.nums[0], op.nums[1])}, false});
                else path.back().pts.push_back(st.mtx.apply(op.nums[0], op.nums[1]));
                break;
            case FpgOpKind::CurveTo: {
                if (path.empty() || path.back().pts.empty()) break;
                Vec2 p0 = path.back().pts.back();
                Vec2 p1 = st.mtx.apply(op.nums[0], op.nums[1]);
                Vec2 p2 = st.mtx.apply(op.nums[2], op.nums[3]);
                Vec2 p3 = st.mtx.apply(op.nums[4], op.nums[5]);
                constexpr int kSteps = 16;
                for (int s = 1; s <= kSteps; ++s) {
                    double t = double(s) / double(kSteps);
                    double u = 1.0 - t;
                    double x = u*u*u*p0.x + 3*u*u*t*p1.x + 3*u*t*t*p2.x + t*t*t*p3.x;
                    double y = u*u*u*p0.y + 3*u*u*t*p1.y + 3*u*t*t*p2.y + t*t*t*p3.y;
                    path.back().pts.push_back({x, y});
                }
                break;
            }
            case FpgOpKind::ClosePath:
                if (!path.empty()) path.back().closed = true;
                break;
            case FpgOpKind::Rect: {
                double x = op.nums[0], y = op.nums[1], w = op.nums[2], h = op.nums[3];
                Subpath r;
                r.closed = true;
                r.pts = {
                    st.mtx.apply(x, y),
                    st.mtx.apply(x + w, y),
                    st.mtx.apply(x + w, y + h),
                    st.mtx.apply(x, y + h)
                };
                path.push_back(std::move(r));
                break;
            }
            case FpgOpKind::DoFill:
                if (layer_visible()) fill_subpaths(img, path, st.clip, st.fill, st.alpha, false);
                path.clear();
                break;
            case FpgOpKind::DoFillEo:
                if (layer_visible()) fill_subpaths(img, path, st.clip, st.fill, st.alpha, true);
                path.clear();
                break;
            case FpgOpKind::DoStroke: {
                if (!layer_visible()) { path.clear(); break; }
                double sc = st.mtx.scale_avg();
                double lw_px = st.lw_mm * sc;
                std::vector<double> dash_px;
                for (double d : st.dash_mm) dash_px.push_back(d * sc);
                auto draw_join = [&](Vec2 p_prev, Vec2 p_cur, Vec2 p_next) {
                    double half = std::max(0.5, lw_px * 0.5);
                    double d1x = p_cur.x - p_prev.x, d1y = p_cur.y - p_prev.y;
                    double d2x = p_next.x - p_cur.x, d2y = p_next.y - p_cur.y;
                    double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
                    if (l1 < 1e-6 || l2 < 1e-6) return;
                    double u1x = d1x / l1, u1y = d1y / l1;
                    double u2x = d2x / l2, u2y = d2y / l2;
                    double cross = u1x * u2y - u1y * u2x;
                    if (std::fabs(cross) < 1e-5) return;
                    if (st.join == "round") {
                        Subpath circ; circ.closed = true;
                        for (int k = 0; k < 12; ++k) {
                            double ang = (2.0 * 3.14159265358979323846 * k) / 12.0;
                            circ.pts.push_back({p_cur.x + std::cos(ang) * half, p_cur.y + std::sin(ang) * half});
                        }
                        fill_subpaths(img, {circ}, st.clip, st.stroke, st.alpha, false);
                        return;
                    }
                    double sgn = (cross > 0.0) ? -1.0 : 1.0;
                    Vec2 n1{sgn * (-u1y) * half, sgn * u1x * half};
                    Vec2 n2{sgn * (-u2y) * half, sgn * u2x * half};
                    Vec2 c1{p_cur.x + n1.x, p_cur.y + n1.y};
                    Vec2 c2{p_cur.x + n2.x, p_cur.y + n2.y};
                    Subpath poly; poly.closed = true;
                    if (st.join == "miter") {
                        double denom = u1x * u2y - u1y * u2x;
                        double t = ((c2.x - c1.x) * u2y - (c2.y - c1.y) * u2x) / denom;
                        Vec2 tip{c1.x + t * u1x, c1.y + t * u1y};
                        double miter_len = std::hypot(tip.x - p_cur.x, tip.y - p_cur.y);
                        if (miter_len <= 10.0 * lw_px * 0.5) {
                            poly.pts = {p_cur, c1, tip, c2};
                        } else {
                            poly.pts = {p_cur, c1, c2};
                        }
                    } else {
                        poly.pts = {p_cur, c1, c2};
                    }
                    fill_subpaths(img, {poly}, st.clip, st.stroke, st.alpha, false);
                };
                for (const auto& sp : path) {
                    for (size_t i = 1; i < sp.pts.size(); ++i) {
                        stroke_dashed_segment(img, sp.pts[i - 1], sp.pts[i], lw_px, st.cap, dash_px, st.clip, st.stroke, st.alpha);
                        if (i + 1 < sp.pts.size() && dash_px.empty()) {
                            draw_join(sp.pts[i - 1], sp.pts[i], sp.pts[i + 1]);
                        }
                    }
                    if (sp.closed && sp.pts.size() >= 2) {
                        stroke_dashed_segment(img, sp.pts.back(), sp.pts.front(), lw_px, st.cap, dash_px, st.clip, st.stroke, st.alpha);
                        if (sp.pts.size() >= 3 && dash_px.empty()) {
                            draw_join(sp.pts[sp.pts.size() - 2], sp.pts.back(), sp.pts.front());
                            draw_join(sp.pts.back(), sp.pts.front(), sp.pts[1]);
                        }
                    }
                }
                path.clear();
                break;
            }
            case FpgOpKind::Clip: {
                if (!path.empty()) {
                    double min_x = 1e9, min_y = 1e9, max_x = -1e9, max_y = -1e9;
                    bool axis_rect_only = (path.size() == 1 && path[0].closed && path[0].pts.size() == 4);
                    for (const auto& sp : path) {
                        for (const auto& pt : sp.pts) {
                            min_x = std::min(min_x, pt.x);
                            min_y = std::min(min_y, pt.y);
                            max_x = std::max(max_x, pt.x);
                            max_y = std::max(max_y, pt.y);
                        }
                    }
                    if (axis_rect_only) {
                        for (const auto& pt : path[0].pts) {
                            bool on_x = (std::fabs(pt.x - min_x) < 1e-4 || std::fabs(pt.x - max_x) < 1e-4);
                            bool on_y = (std::fabs(pt.y - min_y) < 1e-4 || std::fabs(pt.y - max_y) < 1e-4);
                            if (!on_x || !on_y) { axis_rect_only = false; break; }
                        }
                    }
                    st.clip.x0 = std::max(st.clip.x0, int(std::floor(min_x)));
                    st.clip.y0 = std::max(st.clip.y0, int(std::floor(min_y)));
                    st.clip.x1 = std::min(st.clip.x1, int(std::ceil(max_x)));
                    st.clip.y1 = std::min(st.clip.y1, int(std::ceil(max_y)));
                    if (!axis_rect_only && st.clip.x0 < st.clip.x1 && st.clip.y0 < st.clip.y1) {
                        auto new_mask = std::make_shared<std::vector<uint8_t>>(size_t(img.width) * size_t(img.height), 0);
                        struct CEdge { double x0, y0, x1, y1; int dir; };
                        std::vector<CEdge> edges;
                        for (const auto& sp : path) {
                            if (sp.pts.size() < 2) continue;
                            for (size_t i = 0; i < sp.pts.size(); ++i) {
                                Vec2 a = sp.pts[i];
                                Vec2 b = sp.pts[(i + 1) % sp.pts.size()];
                                if (std::fabs(a.y - b.y) < 1e-9) continue;
                                if (a.y < b.y) edges.push_back({a.x, a.y, b.x, b.y, 1});
                                else edges.push_back({b.x, b.y, a.x, a.y, -1});
                            }
                        }
                        std::vector<std::pair<double, int>> xs;
                        for (int y = st.clip.y0; y < st.clip.y1; ++y) {
                            double sy = double(y) + 0.5;
                            xs.clear();
                            for (const auto& e : edges) {
                                if (sy >= e.y0 && sy < e.y1) {
                                    double t = (sy - e.y0) / (e.y1 - e.y0);
                                    xs.push_back({e.x0 + t * (e.x1 - e.x0), e.dir});
                                }
                            }
                            std::sort(xs.begin(), xs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                            int wind = 0;
                            for (size_t k = 0; k + 1 < xs.size(); ++k) {
                                wind += xs[k].second;
                                if (wind != 0) {
                                    int px0 = std::max(st.clip.x0, int(std::floor(xs[k].first)));
                                    int px1 = std::min(st.clip.x1, int(std::ceil(xs[k + 1].first)));
                                    for (int x = px0; x < px1; ++x) {
                                        size_t off = size_t(y) * size_t(img.width) + size_t(x);
                                        if (!st.clip.mask || (*st.clip.mask)[off] != 0) {
                                            (*new_mask)[off] = 1;
                                        }
                                    }
                                }
                            }
                        }
                        st.clip.mask = std::move(new_mask);
                        st.clip.mask_w = img.width;
                        st.clip.mask_h = img.height;
                    }
                }
                path.clear();
                break;
            }
            case FpgOpKind::Font:
                st.font_id = op.str_arg;
                st.font_size_mm = op.nums[0];
                break;
            case FpgOpKind::Text: {
                if (!layer_visible()) break;
                auto fit = font_cache.find(st.font_id);
                if (fit == font_cache.end() || !fit->second.valid) break;
                const auto& fi = fit->second.info;
                double font_px = st.font_size_mm * st.mtx.scale_y();
                float scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(font_px));
                Vec2 pen = st.mtx.apply(op.nums[0], op.nums[1]);
                size_t pos = 0;
                uint32_t cp = 0;
                int prev_gid = 0;
                while (next_utf8(op.text_arg, pos, cp)) {
                    int gid = stbtt_FindGlyphIndex(&fi, int(cp));
                    if (prev_gid != 0) {
                        pen.x += double(stbtt_GetGlyphKernAdvance(&fi, prev_gid, gid)) * double(scale);
                    }
                    draw_glyph_at(fi, gid, scale, pen.x, pen.y, st.fill, st.alpha);
                    int adv = 0, lsb = 0;
                    stbtt_GetGlyphHMetrics(&fi, gid, &adv, &lsb);
                    pen.x += double(adv) * double(scale);
                    prev_gid = gid;
                }
                break;
            }
            case FpgOpKind::Glyphs: {
                if (!layer_visible()) break;
                auto fit = font_cache.find(st.font_id);
                if (fit == font_cache.end() || !fit->second.valid) break;
                const auto& fi = fit->second.info;
                double font_px = st.font_size_mm * st.mtx.scale_y();
                float scale = stbtt_ScaleForMappingEmToPixels(&fi, static_cast<float>(font_px));
                Vec2 pen = st.mtx.apply(op.nums[0], op.nums[1]);
                for (const auto& ga : op.glyphs) {
                    double gx = pen.x + (ga.has_offset ? ga.ox * st.mtx.scale_avg() : 0.0);
                    double gy = pen.y + (ga.has_offset ? ga.oy * st.mtx.scale_avg() : 0.0);
                    draw_glyph_at(fi, int(ga.gid), scale, gx, gy, st.fill, st.alpha);
                    pen.x += ga.dx * st.mtx.scale_avg();
                    if (ga.has_dy) pen.y += ga.dy * st.mtx.scale_avg();
                }
                break;
            }
            case FpgOpKind::Image: {
                if (!layer_visible()) break;
                auto ait = doc.assets.find(op.str_arg);
                if (ait == doc.assets.end()) break;
                Vec2 p0 = st.mtx.apply(op.nums[0], op.nums[1]);
                Vec2 p1 = st.mtx.apply(op.nums[0] + op.nums[2], op.nums[1] + op.nums[3]);
                if (op.str_arg.ends_with(".cmyk") && ait->second.size() >= 16 &&
                    std::memcmp(ait->second.data(), "CMYK", 4) == 0) {
                    const uint8_t* b = ait->second.data();
                    uint32_t iw = uint32_t(b[4]) | (uint32_t(b[5]) << 8) | (uint32_t(b[6]) << 16) | (uint32_t(b[7]) << 24);
                    uint32_t ih = uint32_t(b[8]) | (uint32_t(b[9]) << 8) | (uint32_t(b[10]) << 16) | (uint32_t(b[11]) << 24);
                    uint8_t bpc = b[12];
                    size_t stride = (bpc == 16) ? 8 : 4;
                    if (iw > 0 && ih > 0 && (bpc == 8 || bpc == 16) &&
                        ait->second.size() == 16 + size_t(iw) * size_t(ih) * stride) {
                        std::vector<uint8_t> rgba(size_t(iw) * size_t(ih) * 4);
                        for (size_t px = 0; px < size_t(iw) * size_t(ih); ++px) {
                            const uint8_t* src = b + 16 + px * stride;
                            double c = (bpc == 16 ? double((uint16_t(src[0]) << 8) | src[1]) / 65535.0 : src[0] / 255.0);
                            double m = (bpc == 16 ? double((uint16_t(src[2]) << 8) | src[3]) / 65535.0 : src[1] / 255.0);
                            double y = (bpc == 16 ? double((uint16_t(src[4]) << 8) | src[5]) / 65535.0 : src[2] / 255.0);
                            double k = (bpc == 16 ? double((uint16_t(src[6]) << 8) | src[7]) / 65535.0 : src[3] / 255.0);
                            rgba[px * 4 + 0] = static_cast<uint8_t>(std::lround((1.0 - c) * (1.0 - k) * 255.0));
                            rgba[px * 4 + 1] = static_cast<uint8_t>(std::lround((1.0 - m) * (1.0 - k) * 255.0));
                            rgba[px * 4 + 2] = static_cast<uint8_t>(std::lround((1.0 - y) * (1.0 - k) * 255.0));
                            rgba[px * 4 + 3] = 255;
                        }
                        draw_image_bilinear(img, rgba.data(), int(iw), int(ih),
                                            p0.x, p0.y, p1.x - p0.x, p1.y - p0.y, st.clip, st.alpha);
                    }
                    break;
                }
                int iw = 0, ih = 0, comp = 0;
                unsigned char* pixels = stbi_load_from_memory(
                    ait->second.data(), int(ait->second.size()), &iw, &ih, &comp, 4);
                if (!pixels) break;
                draw_image_bilinear(img, pixels, iw, ih, p0.x, p0.y, p1.x - p0.x, p1.y - p0.y, st.clip, st.alpha);
                stbi_image_free(pixels);
                break;
            }
            default:
                break;
        }
    }

    // Render cryptographically verified bound signature ink strictly clipped to forms.json signature_box
    if (doc.forms && !doc.signatures.empty()) {
        Ed25519Verifier verifier;
        int page_1idx = int(page_index) + 1;
        for (const auto& [sname, sjson] : doc.signatures) {
            auto sr = SignatureRecord::parse_json(sjson);
            if (!sr) continue;
            const auto& rec = sr.value();
            if (!rec.field_id || rec.ink.empty() || !rec.appearance_sig_b64) continue;
            const FormField* box = nullptr;
            for (const auto& f : doc.forms->fields) {
                if (f.id == *rec.field_id && f.type == "signature_box" && f.page == page_1idx) {
                    box = &f;
                    break;
                }
            }
            if (!box) continue;
            bool pk_ok = false, asig_ok = false;
            auto pk = base64_decode(rec.public_key_b64, &pk_ok);
            auto asig = base64_decode(*rec.appearance_sig_b64, &asig_ok);
            std::string app_jcs = rec.appearance_canonical_json();
            if (!pk_ok || !asig_ok ||
                !verifier.verify(rec.alg, pk, asig,
                                 reinterpret_cast<const uint8_t*>(app_jcs.data()), app_jcs.size())) {
                continue;  // Never render unverified ink
            }
            ClipRect sig_clip{
                std::max(0, int(std::floor(box->bbox[0] * px_per_mm))),
                std::max(0, int(std::floor(box->bbox[1] * px_per_mm))),
                std::min(img.width, int(std::ceil((box->bbox[0] + box->bbox[2]) * px_per_mm))),
                std::min(img.height, int(std::ceil((box->bbox[1] + box->bbox[3]) * px_per_mm)))
            };
            double lw_px = std::max(1.2, 0.45 * px_per_mm);
            for (const auto& stroke : rec.ink) {
                if (stroke.size() < 2) continue;
                std::vector<Subpath> sp_list(1);
                for (const auto& pt : stroke) {
                    if (pt[0] < 0.0 || pt[0] > 1.0 || pt[1] < 0.0 || pt[1] > 1.0) continue;
                    double x_px = (box->bbox[0] + pt[0] * box->bbox[2]) * px_per_mm;
                    double y_px = (box->bbox[1] + pt[1] * box->bbox[3]) * px_per_mm;
                    sp_list[0].pts.push_back(Vec2{x_px, y_px});
                }
                for (size_t si = 1; si < sp_list[0].pts.size(); ++si) {
                    stroke_segment(img, sp_list[0].pts[si - 1], sp_list[0].pts[si], lw_px, "round",
                                   sig_clip, ColorRGBA{0.07, 0.16, 0.42, 1.0}, 1.0);
                }
            }
        }
    }

    return Result<ImageBuffer>::success(std::move(img));
}

Status export_pwg_raster(const Document& doc, const std::string& out_path, int dpi) {
    if (dpi <= 0 || dpi > 2400) {
        return Status::failure("PWG_DPI", "Invalid PWG Raster DPI");
    }
    std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to open PWG output: " + out_path);

    // PWG 5102.4 sync word "RaS2"
    ofs.write("RaS2", 4);

    for (size_t i = 0; i < doc.pages.size(); ++i) {
        auto img_res = render_page(doc, i, double(dpi));
        if (!img_res) return Status::failure(img_res.error().code, img_res.error().message);
        const auto& img = img_res.value();

        // 1796-byte PWG 5102.4 Page Header (big-endian)
        std::array<uint8_t, 1796> hdr{};
        std::memcpy(hdr.data(), "PwgRaster", 9);
        write_be32(hdr.data() + 276, static_cast<uint32_t>(dpi));           // HWResolution X
        write_be32(hdr.data() + 280, static_cast<uint32_t>(dpi));           // HWResolution Y
        write_be32(hdr.data() + 372, static_cast<uint32_t>(img.width));     // cupsWidth
        write_be32(hdr.data() + 376, static_cast<uint32_t>(img.height));    // cupsHeight
        write_be32(hdr.data() + 384, 8);                                    // cupsBitsPerColor = 8
        write_be32(hdr.data() + 388, 24);                                   // cupsBitsPerPixel = 24 (RGB)
        write_be32(hdr.data() + 392, static_cast<uint32_t>(img.width * 3)); // cupsBytesPerLine
        write_be32(hdr.data() + 396, 0);                                    // cupsColorOrder = chunky (0)
        write_be32(hdr.data() + 400, 19);                                   // cupsColorSpace = sRGB (19)
        write_be32(hdr.data() + 420, 3);                                    // cupsNumColors = 3
        ofs.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));

        std::vector<uint8_t> line_buf;
        line_buf.reserve(size_t(img.width) * 4);
        for (int y = 0; y < img.height; ++y) {
            line_buf.clear();
            line_buf.push_back(0);  // line repeat count = 0 (1 line)
            packbits_pwg_rgb_line(img.rgba.data() + size_t(y) * size_t(img.width) * 4, img.width, line_buf);
            ofs.write(reinterpret_cast<const char*>(line_buf.data()),
                      static_cast<std::streamsize>(line_buf.size()));
        }
    }

    return ofs ? Status::success() : Status::failure("IO_WRITE", "Failed writing PWG Raster file");
}

}  // namespace folio
