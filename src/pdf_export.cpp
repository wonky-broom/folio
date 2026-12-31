// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/render.hpp"
#include "folio/zip.hpp"

#include "stb_image.h"
#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

namespace {

constexpr double kMmToPt = 72.0 / 25.4;

uint32_t adler32(const uint8_t* data, size_t len) {
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

std::vector<uint8_t> zlib_compress(const uint8_t* data, size_t len) {
    auto def = deflate_raw(data, len);
    if (!def) return {};
    const auto& raw = def.value();
    std::vector<uint8_t> out;
    out.reserve(raw.size() + 6);
    out.push_back(0x78);
    out.push_back(0x9C);
    out.insert(out.end(), raw.begin(), raw.end());
    uint32_t a = adler32(data, len);
    out.push_back(uint8_t((a >> 24) & 0xFF));
    out.push_back(uint8_t((a >> 16) & 0xFF));
    out.push_back(uint8_t((a >> 8) & 0xFF));
    out.push_back(uint8_t(a & 0xFF));
    return out;
}

std::string fmt_num(double v) {
    if (!std::isfinite(v) || std::fabs(v) < 1e-6) return "0";
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    char* end = buf + std::strlen(buf);
    while (end > buf && *(end - 1) == '0') --end;
    if (end > buf && *(end - 1) == '.') --end;
    *end = '\0';
    if (std::strcmp(buf, "-0") == 0) return "0";
    return std::string(buf);
}

std::string pdf_escape_str(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('(');
    for (unsigned char c : s) {
        if (c == '(' || c == ')' || c == '\\') {
            out.push_back('\\');
            out.push_back(char(c));
        } else if (c >= 32 && c < 127) {
            out.push_back(char(c));
        } else {
            char oct[8];
            std::snprintf(oct, sizeof(oct), "\\%03o", unsigned(c));
            out += oct;
        }
    }
    out.push_back(')');
    return out;
}

std::string hex4(uint16_t v) {
    char buf[5];
    std::snprintf(buf, sizeof(buf), "%04X", unsigned(v));
    return std::string(buf);
}

std::vector<uint32_t> utf8_to_codepoints(std::string_view utf8) {
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = 0;
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F); i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[i + 2]) & 0x3F); i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[i + 3]) & 0x3F); i += 4;
        } else { cp = '?'; i += 1; }
        cps.push_back(cp);
    }
    return cps;
}

class PdfWriter {
public:
    int alloc_obj() {
        objects_.emplace_back();
        return int(objects_.size());  // 1-indexed
    }

    void set_obj(int id, std::string body) {
        if (id >= 1 && size_t(id) <= objects_.size()) {
            objects_[size_t(id - 1)] = std::move(body);
        }
    }

    void set_stream_obj(int id, const std::string& dict_entries, const uint8_t* data, size_t len, bool compress = true) {
        std::vector<uint8_t> z;
        const uint8_t* payload = data;
        size_t plen = len;
        bool is_flate = false;
        if (compress && len > 0) {
            z = zlib_compress(data, len);
            if (!z.empty() && z.size() < len) {
                payload = z.data();
                plen = z.size();
                is_flate = true;
            }
        }
        std::ostringstream oss;
        oss << "<< " << dict_entries;
        if (is_flate) oss << " /Filter /FlateDecode";
        oss << " /Length " << plen << " >>\nstream\n";
        std::string s = oss.str();
        s.append(reinterpret_cast<const char*>(payload), plen);
        s += "\nendstream";
        set_obj(id, std::move(s));
    }

    Status write_file(const std::string& path, int root_id, int info_id) const {
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) return Status::failure("IO_WRITE", "Failed to open PDF for writing: " + path);

        std::string hdr = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
        ofs.write(hdr.data(), std::streamsize(hdr.size()));

        std::vector<size_t> offsets(objects_.size() + 1, 0);
        for (size_t i = 0; i < objects_.size(); ++i) {
            offsets[i + 1] = size_t(ofs.tellp());
            std::string pre = std::to_string(i + 1) + " 0 obj\n";
            ofs.write(pre.data(), std::streamsize(pre.size()));
            ofs.write(objects_[i].data(), std::streamsize(objects_[i].size()));
            ofs.write("\nendobj\n", 8);
        }

        size_t xref_off = size_t(ofs.tellp());
        std::ostringstream x;
        x << "xref\n0 " << (objects_.size() + 1) << "\n";
        x << "0000000000 65535 f \n";
        for (size_t i = 1; i <= objects_.size(); ++i) {
            char line[32];
            std::snprintf(line, sizeof(line), "%010zu 00000 n \n", offsets[i]);
            x << line;
        }
        x << "trailer\n<< /Size " << (objects_.size() + 1)
          << " /Root " << root_id << " 0 R";
        if (info_id > 0) x << " /Info " << info_id << " 0 R";
        x << " >>\nstartxref\n" << xref_off << "\n%%EOF\n";
        std::string tail = x.str();
        ofs.write(tail.data(), std::streamsize(tail.size()));
        if (!ofs) return Status::failure("IO_WRITE", "Failed writing PDF file: " + path);
        return Status::success();
    }

private:
    std::vector<std::string> objects_;
};

struct PdfFontState {
    std::string pdf_name;  // e.g. "F1"
    std::string family;
    const std::vector<uint8_t>* ttf_bytes = nullptr;
    stbtt_fontinfo fi{};
    bool valid_ttf = false;
    double scale_1000 = 1.0;  // 1000 / unitsPerEm
    int ascent_1000 = 800;
    int descent_1000 = -200;
    int bbox[4] = {0, -200, 1000, 800};

    int type0_obj = 0;
    std::map<uint16_t, int> gid_widths;        // gid -> width in 1000-unit em space
    std::map<uint16_t, uint32_t> gid_unicode;  // gid -> Unicode codepoint for ToUnicode
};

struct PdfImageState {
    std::string pdf_name;  // e.g. "Im1"
    int img_obj = 0;
    int smask_obj = 0;
    int w = 0, h = 0;
};

std::string build_tounicode_cmap(const std::map<uint16_t, uint32_t>& gid_unicode) {
    std::ostringstream c;
    c << "/CIDInit /ProcSet findresource begin\n"
      << "12 dict begin\n"
      << "begincmap\n"
      << "/CIDSystemInfo << /Registry (Folio) /Ordering (UCS) /Supplement 0 >> def\n"
      << "/CMapName /Folio-Identity-UTF16 def\n"
      << "/CMapType 2 def\n"
      << "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";

    std::vector<std::pair<uint16_t, uint32_t>> entries(gid_unicode.begin(), gid_unicode.end());
    size_t idx = 0;
    while (idx < entries.size()) {
        size_t chunk = std::min<size_t>(100, entries.size() - idx);
        c << chunk << " beginbfchar\n";
        for (size_t k = 0; k < chunk; ++k) {
            uint16_t gid = entries[idx + k].first;
            uint32_t cp = entries[idx + k].second;
            c << "<" << hex4(gid) << "> <";
            if (cp <= 0xFFFF) {
                c << hex4(uint16_t(cp));
            } else {
                uint32_t u = cp - 0x10000;
                uint16_t hi = uint16_t(0xD800 + (u >> 10));
                uint16_t lo = uint16_t(0xDC00 + (u & 0x3FF));
                c << hex4(hi) << hex4(lo);
            }
            c << ">\n";
        }
        c << "endbfchar\n";
        idx += chunk;
    }

    c << "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
    return c.str();
}

}  // namespace

Status export_pdf(const Document& doc,
                  const std::string& out_path,
                  const std::set<std::string>& hidden_layers) {
    if (doc.pages.empty()) {
        return Status::failure("PDF_EMPTY", "Document has no pages to export");
    }

    PdfWriter pdf;
    int catalog_id = pdf.alloc_obj();
    int pages_id = pdf.alloc_obj();
    int info_id = pdf.alloc_obj();

    // 1. Initialize fonts from manifest
    std::map<std::string, PdfFontState> fonts;
    int next_font_num = 1;
    for (const auto& [fid, fd] : doc.manifest.fonts) {
        PdfFontState fs;
        fs.pdf_name = "F" + std::to_string(next_font_num++);
        fs.family = fd.family.empty() ? "FolioFont" : fd.family;
        auto ait = doc.assets.find(fd.asset);
        if (ait != doc.assets.end() && ait->second.size() >= 16) {
            fs.ttf_bytes = &ait->second;
            if (stbtt_InitFont(&fs.fi, ait->second.data(), 0)) {
                fs.valid_ttf = true;
                fs.scale_1000 = double(stbtt_ScaleForMappingEmToPixels(&fs.fi, 1000.0f));
                int asc = 0, desc = 0, lg = 0;
                stbtt_GetFontVMetrics(&fs.fi, &asc, &desc, &lg);
                fs.ascent_1000 = int(std::lround(asc * fs.scale_1000));
                fs.descent_1000 = int(std::lround(desc * fs.scale_1000));
                int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                stbtt_GetFontBoundingBox(&fs.fi, &x0, &y0, &x1, &y1);
                fs.bbox[0] = int(std::lround(x0 * fs.scale_1000));
                fs.bbox[1] = int(std::lround(y0 * fs.scale_1000));
                fs.bbox[2] = int(std::lround(x1 * fs.scale_1000));
                fs.bbox[3] = int(std::lround(y1 * fs.scale_1000));
            }
        }
        fs.type0_obj = pdf.alloc_obj();
        fonts[fid] = std::move(fs);
    }

    // 2. Helper to embed images on demand (deduplicated by asset_path)
    std::map<std::string, PdfImageState> images;
    int next_img_num = 1;
    auto get_or_embed_image = [&](const std::string& asset_path) -> const PdfImageState* {
        if (auto it = images.find(asset_path); it != images.end()) return &it->second;
        auto ait = doc.assets.find(asset_path);
        if (ait == doc.assets.end() || ait->second.size() < 16) return nullptr;
        const auto& bytes = ait->second;

        PdfImageState im;
        im.pdf_name = "Im" + std::to_string(next_img_num++);

        bool is_jpeg = (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8);
        if (is_jpeg) {
            int w = 0, h = 0, comp = 0;
            if (!stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &comp) || w <= 0 || h <= 0) {
                return nullptr;
            }
            im.w = w;
            im.h = h;
            im.img_obj = pdf.alloc_obj();
            std::ostringstream d;
            d << "/Type /XObject /Subtype /Image /Width " << w << " /Height " << h
              << " /ColorSpace " << (comp == 1 ? "/DeviceGray" : "/DeviceRGB")
              << " /BitsPerComponent 8 /Filter /DCTDecode";
            pdf.set_stream_obj(im.img_obj, d.str(), bytes.data(), bytes.size(), false);
        } else {
            int w = 0, h = 0, comp = 0;
            uint8_t* rgba = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &comp, 4);
            if (!rgba || w <= 0 || h <= 0) {
                if (rgba) stbi_image_free(rgba);
                return nullptr;
            }
            im.w = w;
            im.h = h;
            size_t npix = size_t(w) * size_t(h);
            std::vector<uint8_t> rgb(npix * 3);
            std::vector<uint8_t> alpha(npix);
            bool has_alpha = false;
            for (size_t i = 0; i < npix; ++i) {
                rgb[i * 3 + 0] = rgba[i * 4 + 0];
                rgb[i * 3 + 1] = rgba[i * 4 + 1];
                rgb[i * 3 + 2] = rgba[i * 4 + 2];
                uint8_t a = rgba[i * 4 + 3];
                alpha[i] = a;
                if (a < 255) has_alpha = true;
            }
            stbi_image_free(rgba);

            if (has_alpha) {
                im.smask_obj = pdf.alloc_obj();
                std::ostringstream sd;
                sd << "/Type /XObject /Subtype /Image /Width " << w << " /Height " << h
                   << " /ColorSpace /DeviceGray /BitsPerComponent 8";
                pdf.set_stream_obj(im.smask_obj, sd.str(), alpha.data(), alpha.size(), true);
            }
            im.img_obj = pdf.alloc_obj();
            std::ostringstream d;
            d << "/Type /XObject /Subtype /Image /Width " << w << " /Height " << h
              << " /ColorSpace /DeviceRGB /BitsPerComponent 8";
            if (im.smask_obj > 0) d << " /SMask " << im.smask_obj << " 0 R";
            pdf.set_stream_obj(im.img_obj, d.str(), rgb.data(), rgb.size(), true);
        }

        auto [ins, _] = images.emplace(asset_path, std::move(im));
        return &ins->second;
    };

    // 3. ExtGState cache for alpha transparency (quantized 0..100)
    std::map<int, std::pair<std::string, int>> alpha_states;  // pct -> (name, obj_id)
    auto get_alpha_gs = [&](double a) -> std::string {
        int pct = std::clamp(int(std::lround(a * 100.0)), 0, 100);
        if (auto it = alpha_states.find(pct); it != alpha_states.end()) return it->second.first;
        int oid = pdf.alloc_obj();
        std::string gname = "GS" + std::to_string(pct);
        double av = pct / 100.0;
        std::ostringstream gs;
        gs << "<< /Type /ExtGState /ca " << fmt_num(av) << " /CA " << fmt_num(av) << " >>";
        pdf.set_obj(oid, gs.str());
        alpha_states[pct] = {gname, oid};
        return gname;
    };

    // 4. Pre-allocate page object IDs so internal #node_id link destinations can reference any page!
    size_t num_pages = doc.pages.size();
    std::vector<int> page_obj_ids(num_pages);
    for (size_t pi = 0; pi < num_pages; ++pi) {
        page_obj_ids[pi] = pdf.alloc_obj();
    }

    // 5. Pre-collect link annotations per 1-indexed page
    struct LinkAnnotSpec {
        double x_mm, y_mm, w_mm, h_mm;
        std::string href;
        int target_page_0idx = -1;
        double target_y_mm = 0.0;
    };
    std::map<int, std::vector<LinkAnnotSpec>> page_links;
    auto collect_links = [&](const SemanticNode& n, auto& self_ref) -> void {
        if (n.href && !n.href->empty()) {
            auto it = doc.index.nodes.find(n.id);
            if (it != doc.index.nodes.end()) {
                int tpage = -1;
                double ty = 0.0;
                if (n.href->size() > 1 && (*n.href)[0] == '#') {
                    std::string tid = n.href->substr(1);
                    if (auto tit = doc.index.nodes.find(tid); tit != doc.index.nodes.end() && !tit->second.empty()) {
                        tpage = tit->second.front().page - 1;
                        ty = tit->second.front().y;
                    }
                }
                for (const auto& sp : it->second) {
                    page_links[sp.page].push_back(LinkAnnotSpec{sp.x, sp.y, sp.w, sp.h, *n.href, tpage, ty});
                }
            }
        }
        for (const auto& ch : n.children) self_ref(ch, self_ref);
    };
    collect_links(doc.semantic, collect_links);

    // 6. Emit each page's vector content stream & page dictionary
    for (size_t pi = 0; pi < num_pages; ++pi) {
        double pw_mm = (pi < doc.manifest.pages.size()) ? doc.manifest.pages[pi].width : 210.0;
        double ph_mm = (pi < doc.manifest.pages.size()) ? doc.manifest.pages[pi].height : 297.0;
        double pw_pt = pw_mm * kMmToPt;
        double ph_pt = ph_mm * kMmToPt;

        auto to_x = [&](double xm) { return xm * kMmToPt; };
        auto to_y = [&](double ym) { return (ph_mm - ym) * kMmToPt; };

        std::ostringstream cs;
        std::set<std::string> page_fonts_used;
        std::set<std::string> page_imgs_used;
        std::set<int> page_gs_used;

        struct State {
            std::string font_id;
            double font_size_mm = 3.5;
            double fill_a = 1.0;
            double stroke_a = 1.0;
            double global_a = 1.0;
            int last_gs_pct = 100;
            std::string layer;
        };
        State st;
        std::vector<State> stack;

        auto apply_alpha = [&](double a) {
            int pct = std::clamp(int(std::lround(a * 100.0)), 0, 100);
            if (pct != st.last_gs_pct) {
                std::string gn = get_alpha_gs(a);
                cs << "/" << gn << " gs\n";
                page_gs_used.insert(pct);
                st.last_gs_pct = pct;
            }
        };

        for (const auto& op : doc.pages[pi].ops) {
            if (op.kind == FpgOpKind::Layer) {
                st.layer = op.str_arg;
                continue;
            }
            if (op.kind == FpgOpKind::Save) {
                stack.push_back(st);
                cs << "q\n";
                continue;
            }
            if (op.kind == FpgOpKind::Restore) {
                if (!stack.empty()) {
                    st = stack.back();
                    stack.pop_back();
                }
                cs << "Q\n";
                continue;
            }
            if (!st.layer.empty() && hidden_layers.count(st.layer)) {
                continue;
            }

            switch (op.kind) {
                case FpgOpKind::Mtx:
                    if (op.nums.size() >= 6) {
                        // Convert top-down mm affine to bottom-up pt affine
                        double a = op.nums[0], b = -op.nums[1], c = -op.nums[2], d = op.nums[3];
                        double e = op.nums[4] * kMmToPt, f = -op.nums[5] * kMmToPt;
                        cs << fmt_num(a) << " " << fmt_num(b) << " " << fmt_num(c) << " "
                           << fmt_num(d) << " " << fmt_num(e) << " " << fmt_num(f) << " cm\n";
                    }
                    break;
                case FpgOpKind::Alpha:
                    if (!op.nums.empty()) {
                        st.global_a = std::clamp(op.nums[0], 0.0, 1.0);
                        apply_alpha(st.global_a * st.fill_a);
                    }
                    break;
                case FpgOpKind::Fill:
                    if (op.nums.size() >= 3) {
                        st.fill_a = (op.nums.size() >= 4) ? std::clamp(op.nums[3], 0.0, 1.0) : 1.0;
                        apply_alpha(st.global_a * st.fill_a);
                        cs << fmt_num(op.nums[0]) << " " << fmt_num(op.nums[1]) << " " << fmt_num(op.nums[2]) << " rg\n";
                    }
                    break;
                case FpgOpKind::Stroke:
                    if (op.nums.size() >= 3) {
                        st.stroke_a = (op.nums.size() >= 4) ? std::clamp(op.nums[3], 0.0, 1.0) : 1.0;
                        apply_alpha(st.global_a * st.stroke_a);
                        cs << fmt_num(op.nums[0]) << " " << fmt_num(op.nums[1]) << " " << fmt_num(op.nums[2]) << " RG\n";
                    }
                    break;
                case FpgOpKind::CmykFill:
                    if (op.nums.size() >= 4) {
                        cs << fmt_num(op.nums[0]) << " " << fmt_num(op.nums[1]) << " "
                           << fmt_num(op.nums[2]) << " " << fmt_num(op.nums[3]) << " k\n";
                    }
                    break;
                case FpgOpKind::CmykStroke:
                    if (op.nums.size() >= 4) {
                        cs << fmt_num(op.nums[0]) << " " << fmt_num(op.nums[1]) << " "
                           << fmt_num(op.nums[2]) << " " << fmt_num(op.nums[3]) << " K\n";
                    }
                    break;
                case FpgOpKind::LineWidth:
                    if (!op.nums.empty()) cs << fmt_num(op.nums[0] * kMmToPt) << " w\n";
                    break;
                case FpgOpKind::LineCap:
                    if (op.str_arg == "round") cs << "1 J\n";
                    else if (op.str_arg == "square") cs << "2 J\n";
                    else cs << "0 J\n";
                    break;
                case FpgOpKind::LineJoin:
                    if (op.str_arg == "round") cs << "1 j\n";
                    else if (op.str_arg == "bevel") cs << "2 j\n";
                    else cs << "0 j\n";
                    break;
                case FpgOpKind::Dash:
                    cs << "[";
                    for (size_t di = 0; di < op.nums.size(); ++di) {
                        if (di > 0) cs << " ";
                        cs << fmt_num(op.nums[di] * kMmToPt);
                    }
                    cs << "] 0 d\n";
                    break;
                case FpgOpKind::BeginPath:
                    break;
                case FpgOpKind::MoveTo:
                    if (op.nums.size() >= 2) cs << fmt_num(to_x(op.nums[0])) << " " << fmt_num(to_y(op.nums[1])) << " m\n";
                    break;
                case FpgOpKind::LineTo:
                    if (op.nums.size() >= 2) cs << fmt_num(to_x(op.nums[0])) << " " << fmt_num(to_y(op.nums[1])) << " l\n";
                    break;
                case FpgOpKind::CurveTo:
                    if (op.nums.size() >= 6) {
                        cs << fmt_num(to_x(op.nums[0])) << " " << fmt_num(to_y(op.nums[1])) << " "
                           << fmt_num(to_x(op.nums[2])) << " " << fmt_num(to_y(op.nums[3])) << " "
                           << fmt_num(to_x(op.nums[4])) << " " << fmt_num(to_y(op.nums[5])) << " c\n";
                    }
                    break;
                case FpgOpKind::ClosePath:
                    cs << "h\n";
                    break;
                case FpgOpKind::Rect:
                    if (op.nums.size() >= 4) {
                        double rx = op.nums[0], ry = op.nums[1], rw = op.nums[2], rh = op.nums[3];
                        cs << fmt_num(to_x(rx)) << " " << fmt_num(to_y(ry + rh)) << " "
                           << fmt_num(rw * kMmToPt) << " " << fmt_num(rh * kMmToPt) << " re\n";
                    }
                    break;
                case FpgOpKind::DoFill:
                    apply_alpha(st.global_a * st.fill_a);
                    cs << "f\n";
                    break;
                case FpgOpKind::DoFillEo:
                    apply_alpha(st.global_a * st.fill_a);
                    cs << "f*\n";
                    break;
                case FpgOpKind::DoStroke:
                    apply_alpha(st.global_a * st.stroke_a);
                    cs << "S\n";
                    break;
                case FpgOpKind::Clip:
                    cs << "W n\n";
                    break;
                case FpgOpKind::Font:
                    st.font_id = op.str_arg;
                    if (!op.nums.empty()) st.font_size_mm = op.nums[0];
                    break;
                case FpgOpKind::Text:
                    if (op.nums.size() >= 2 && !op.text_arg.empty()) {
                        auto fit = fonts.find(st.font_id);
                        if (fit != fonts.end() && fit->second.valid_ttf) {
                            auto& f = fit->second;
                            page_fonts_used.insert(st.font_id);
                            apply_alpha(st.global_a * st.fill_a);
                            auto cps = utf8_to_codepoints(op.text_arg);
                            std::string hex_gids;
                            hex_gids.reserve(cps.size() * 4);
                            for (uint32_t cp : cps) {
                                int g = stbtt_FindGlyphIndex(&f.fi, int(cp));
                                uint16_t gid = uint16_t(std::clamp(g, 0, 65535));
                                if (f.gid_widths.find(gid) == f.gid_widths.end()) {
                                    int adv = 0, lsb = 0;
                                    stbtt_GetGlyphHMetrics(&f.fi, gid, &adv, &lsb);
                                    f.gid_widths[gid] = int(std::lround(double(adv) * f.scale_1000));
                                }
                                if (f.gid_unicode.find(gid) == f.gid_unicode.end()) {
                                    f.gid_unicode[gid] = cp;
                                }
                                hex_gids += hex4(gid);
                            }
                            cs << "BT /" << f.pdf_name << " " << fmt_num(st.font_size_mm * kMmToPt) << " Tf "
                               << "1 0 0 1 " << fmt_num(to_x(op.nums[0])) << " " << fmt_num(to_y(op.nums[1])) << " Tm "
                               << "<" << hex_gids << "> Tj ET\n";
                        }
                    }
                    break;
                case FpgOpKind::Glyphs:
                    if (op.nums.size() >= 2 && !op.glyphs.empty()) {
                        auto fit = fonts.find(st.font_id);
                        if (fit != fonts.end() && fit->second.valid_ttf) {
                            auto& f = fit->second;
                            page_fonts_used.insert(st.font_id);
                            apply_alpha(st.global_a * st.fill_a);
                            double pen_x = op.nums[0], pen_y = op.nums[1];
                            cs << "BT /" << f.pdf_name << " " << fmt_num(st.font_size_mm * kMmToPt) << " Tf\n";
                            for (const auto& g : op.glyphs) {
                                uint16_t gid = uint16_t(std::clamp<uint32_t>(g.gid, 0, 65535));
                                if (f.gid_widths.find(gid) == f.gid_widths.end()) {
                                    int adv = 0, lsb = 0;
                                    stbtt_GetGlyphHMetrics(&f.fi, gid, &adv, &lsb);
                                    f.gid_widths[gid] = int(std::lround(double(adv) * f.scale_1000));
                                }
                                cs << "1 0 0 1 " << fmt_num(to_x(pen_x)) << " " << fmt_num(to_y(pen_y)) << " Tm <"
                                   << hex4(gid) << "> Tj\n";
                                pen_x += g.dx;
                                if (g.has_dy) pen_y += g.dy;
                            }
                            cs << "ET\n";
                        }
                    }
                    break;
                case FpgOpKind::Image:
                    if (op.nums.size() >= 4) {
                        const PdfImageState* im = get_or_embed_image(op.str_arg);
                        if (im) {
                            page_imgs_used.insert(op.str_arg);
                            double ix = op.nums[0], iy = op.nums[1], iw = op.nums[2], ih = op.nums[3];
                            cs << "q " << fmt_num(iw * kMmToPt) << " 0 0 " << fmt_num(ih * kMmToPt) << " "
                               << fmt_num(to_x(ix)) << " " << fmt_num(to_y(iy + ih)) << " cm /"
                               << im->pdf_name << " Do Q\n";
                        }
                    }
                    break;
                default:
                    break;
            }
        }

        // Render verified bound signature ink inside declared signature_box fields (SPEC §11.2)
        if (doc.forms && !doc.signatures.empty()) {
            for (const auto& [sname, sjson] : doc.signatures) {
                (void)sname;
                auto sr = SignatureRecord::parse_json(sjson);
                if (!sr || !sr.value().field_id || sr.value().ink.empty()) continue;
                for (const auto& fld : doc.forms->fields) {
                    if (fld.type == "signature_box" && fld.id == *sr.value().field_id && fld.page == int(pi + 1)) {
                        double bx = fld.bbox[0], by = fld.bbox[1], bw = fld.bbox[2], bh = fld.bbox[3];
                        cs << "q 0.08 0.14 0.42 RG " << fmt_num(0.45 * kMmToPt) << " w 1 J 1 j\n";
                        for (const auto& stroke : sr.value().ink) {
                            if (stroke.size() < 2) continue;
                            for (size_t k = 0; k < stroke.size(); ++k) {
                                double sx = bx + std::clamp(stroke[k][0], 0.0, 1.0) * bw;
                                double sy = by + std::clamp(stroke[k][1], 0.0, 1.0) * bh;
                                cs << fmt_num(to_x(sx)) << " " << fmt_num(to_y(sy)) << (k == 0 ? " m\n" : " l\n");
                            }
                            cs << "S\n";
                        }
                        cs << "Q\n";
                    }
                }
            }
        }

        std::string content_str = cs.str();
        int content_obj = pdf.alloc_obj();
        pdf.set_stream_obj(content_obj, "", reinterpret_cast<const uint8_t*>(content_str.data()),
                           content_str.size(), true);

        // Emit clickable link annotations for this page
        std::vector<int> annot_ids;
        if (auto lit = page_links.find(int(pi + 1)); lit != page_links.end()) {
            for (const auto& lnk : lit->second) {
                int aid = pdf.alloc_obj();
                double x1 = to_x(lnk.x_mm);
                double y1 = to_y(lnk.y_mm + lnk.h_mm);
                double x2 = to_x(lnk.x_mm + lnk.w_mm);
                double y2 = to_y(lnk.y_mm);
                std::ostringstream ao;
                ao << "<< /Type /Annot /Subtype /Link /Border [0 0 0] /Rect ["
                   << fmt_num(x1) << " " << fmt_num(y1) << " " << fmt_num(x2) << " " << fmt_num(y2) << "]";
                if (lnk.target_page_0idx >= 0 && size_t(lnk.target_page_0idx) < num_pages) {
                    double tph_mm = (size_t(lnk.target_page_0idx) < doc.manifest.pages.size())
                                        ? doc.manifest.pages[size_t(lnk.target_page_0idx)].height
                                        : 297.0;
                    double ty_pt = (tph_mm - std::max(0.0, lnk.target_y_mm - 6.0)) * kMmToPt;
                    ao << " /Dest [" << page_obj_ids[size_t(lnk.target_page_0idx)]
                       << " 0 R /XYZ null " << fmt_num(ty_pt) << " null]";
                } else {
                    ao << " /A << /S /URI /URI " << pdf_escape_str(lnk.href) << " >>";
                }
                ao << " >>";
                pdf.set_obj(aid, ao.str());
                annot_ids.push_back(aid);
            }
        }

        // Page dictionary
        std::ostringstream po;
        po << "<< /Type /Page /Parent " << pages_id << " 0 R "
           << "/MediaBox [0 0 " << fmt_num(pw_pt) << " " << fmt_num(ph_pt) << "] "
           << "/Contents " << content_obj << " 0 R "
           << "/Resources << ";
        if (!page_fonts_used.empty()) {
            po << "/Font << ";
            for (const auto& fid : page_fonts_used) {
                const auto& f = fonts.at(fid);
                po << "/" << f.pdf_name << " " << f.type0_obj << " 0 R ";
            }
            po << ">> ";
        }
        if (!page_imgs_used.empty()) {
            po << "/XObject << ";
            for (const auto& ap : page_imgs_used) {
                const auto& im = images.at(ap);
                po << "/" << im.pdf_name << " " << im.img_obj << " 0 R ";
            }
            po << ">> ";
        }
        if (!page_gs_used.empty()) {
            po << "/ExtGState << ";
            for (int pct : page_gs_used) {
                const auto& [gn, oid] = alpha_states.at(pct);
                po << "/" << gn << " " << oid << " 0 R ";
            }
            po << ">> ";
        }
        po << ">>";
        if (!annot_ids.empty()) {
            po << " /Annots [";
            for (int aid : annot_ids) po << aid << " 0 R ";
            po << "]";
        }
        po << " >>";
        pdf.set_obj(page_obj_ids[pi], po.str());
    }

    // 7. Finalize all embedded Type0/CIDFontType2 TrueType fonts (with widths + ToUnicode CMap)
    for (const auto& [fid, f] : fonts) {
        if (!f.valid_ttf || !f.ttf_bytes) {
            pdf.set_obj(f.type0_obj, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
            continue;
        }
        int fontfile_obj = pdf.alloc_obj();
        pdf.set_stream_obj(fontfile_obj, "/Length1 " + std::to_string(f.ttf_bytes->size()),
                           f.ttf_bytes->data(), f.ttf_bytes->size(), true);

        std::string safe_name;
        for (char ch : f.family) {
            if (std::isalnum(static_cast<unsigned char>(ch))) safe_name.push_back(ch);
        }
        if (safe_name.empty()) safe_name = "FolioFont";
        std::string ps_name = "FOLIO+" + safe_name + "_" + f.pdf_name;

        int desc_obj = pdf.alloc_obj();
        std::ostringstream fd;
        fd << "<< /Type /FontDescriptor /FontName /" << ps_name
           << " /Flags 4 /FontBBox [" << f.bbox[0] << " " << f.bbox[1] << " " << f.bbox[2] << " " << f.bbox[3] << "]"
           << " /ItalicAngle 0 /Ascent " << f.ascent_1000 << " /Descent " << f.descent_1000
           << " /CapHeight " << f.ascent_1000 << " /StemV 80 /FontFile2 " << fontfile_obj << " 0 R >>";
        pdf.set_obj(desc_obj, fd.str());

        int cid_obj = pdf.alloc_obj();
        std::ostringstream cid;
        cid << "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" << ps_name
            << " /CIDSystemInfo << /Registry (Folio) /Ordering (Identity) /Supplement 0 >>"
            << " /FontDescriptor " << desc_obj << " 0 R /CIDToGIDMap /Identity /DW 500";
        if (!f.gid_widths.empty()) {
            cid << " /W [";
            for (const auto& [gid, w] : f.gid_widths) {
                cid << gid << " [" << w << "] ";
            }
            cid << "]";
        }
        cid << " >>";
        pdf.set_obj(cid_obj, cid.str());

        int tounicode_obj = pdf.alloc_obj();
        std::string cmap = build_tounicode_cmap(f.gid_unicode);
        pdf.set_stream_obj(tounicode_obj, "", reinterpret_cast<const uint8_t*>(cmap.data()), cmap.size(), true);

        std::ostringstream t0;
        t0 << "<< /Type /Font /Subtype /Type0 /BaseFont /" << ps_name
           << " /Encoding /Identity-H /DescendantFonts [" << cid_obj << " 0 R]"
           << " /ToUnicode " << tounicode_obj << " 0 R >>";
        pdf.set_obj(f.type0_obj, t0.str());
    }

    // 8. Pages tree, Catalog, and Info dictionary
    std::ostringstream kids;
    kids << "<< /Type /Pages /Count " << num_pages << " /Kids [";
    for (int pid : page_obj_ids) kids << pid << " 0 R ";
    kids << "] >>";
    pdf.set_obj(pages_id, kids.str());

    pdf.set_obj(catalog_id, "<< /Type /Catalog /Pages " + std::to_string(pages_id) + " 0 R >>");

    std::ostringstream info;
    info << "<< /Title " << pdf_escape_str(doc.manifest.title);
    if (!doc.manifest.authors.empty()) info << " /Author " << pdf_escape_str(doc.manifest.authors.front());
    info << " /Creator " << pdf_escape_str("libfolio 1.0")
         << " /Producer " << pdf_escape_str("Folio Vector PDF Exporter") << " >>";
    pdf.set_obj(info_id, info.str());

    return pdf.write_file(out_path, catalog_id, info_id);
}

}  // namespace folio
