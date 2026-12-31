// SPDX-License-Identifier: Apache-2.0
#include "folio/ttf_subset.hpp"

#include "stb_truetype.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>

namespace folio {

namespace {

uint16_t rd16(const uint8_t* p) {
    return (uint16_t(p[0]) << 8) | uint16_t(p[1]);
}
int16_t rds16(const uint8_t* p) {
    return static_cast<int16_t>(rd16(p));
}
uint32_t rd32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
void wr16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
}
void wr32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
}
void put16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xff);
    p[1] = static_cast<uint8_t>(v & 0xff);
}
void put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xff);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xff);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xff);
    p[3] = static_cast<uint8_t>(v & 0xff);
}

struct TableSlice {
    uint32_t offset = 0;
    uint32_t length = 0;
};

uint32_t calc_table_checksum(const uint8_t* data, size_t len) {
    uint32_t sum = 0;
    size_t i = 0;
    while (i + 4 <= len) {
        sum += rd32(data + i);
        i += 4;
    }
    if (i < len) {
        uint32_t last = 0;
        for (size_t k = 0; i + k < len; ++k) {
            last |= uint32_t(data[i + k]) << (24 - 8 * k);
        }
        sum += last;
    }
    return sum;
}

// Parse glyph offset & length from original loca table
bool get_glyph_span(const uint8_t* loca, size_t loca_len, int loca_fmt,
                    uint32_t gid, uint32_t num_glyphs, uint32_t glyf_len,
                    uint32_t& out_off, uint32_t& out_len) {
    if (gid >= num_glyphs) return false;
    uint32_t o0 = 0, o1 = 0;
    if (loca_fmt == 0) {
        if ((gid + 2) * 2 > loca_len) return false;
        o0 = uint32_t(rd16(loca + gid * 2)) * 2u;
        o1 = uint32_t(rd16(loca + (gid + 1) * 2)) * 2u;
    } else {
        if ((gid + 2) * 4 > loca_len) return false;
        o0 = rd32(loca + gid * 4);
        o1 = rd32(loca + (gid + 1) * 4);
    }
    if (o1 < o0 || o1 > glyf_len) return false;
    out_off = o0;
    out_len = o1 - o0;
    return true;
}

// Recursively collect composite glyph component GIDs
void collect_composite_gids(const uint8_t* glyf, uint32_t glyf_len,
                            const uint8_t* loca, size_t loca_len, int loca_fmt,
                            uint32_t num_glyphs, uint32_t gid,
                            std::set<uint32_t>& kept_gids) {
    uint32_t off = 0, len = 0;
    if (!get_glyph_span(loca, loca_len, loca_fmt, gid, num_glyphs, glyf_len, off, len)) return;
    if (len < 10) return;
    int16_t num_contours = rds16(glyf + off);
    if (num_contours >= 0) return;  // simple glyph

    size_t pos = off + 10;
    const size_t end = off + len;
    while (pos + 4 <= end) {
        uint16_t flags = rd16(glyf + pos);
        uint16_t comp_gid = rd16(glyf + pos + 2);
        pos += 4;
        if (kept_gids.insert(comp_gid).second) {
            collect_composite_gids(glyf, glyf_len, loca, loca_len, loca_fmt, num_glyphs, comp_gid, kept_gids);
        }
        pos += (flags & 0x0001u) ? 4 : 2;       // ARG_1_AND_2_ARE_WORDS
        if (flags & 0x0008u) pos += 2;          // WE_HAVE_A_SCALE
        else if (flags & 0x0040u) pos += 4;     // WE_HAVE_AN_X_AND_Y_SCALE
        else if (flags & 0x0080u) pos += 8;     // WE_HAVE_A_TWO_BY_TWO
        if (!(flags & 0x0020u)) break;          // MORE_COMPONENTS
    }
}

// Remap composite glyph component GIDs in a copied glyph buffer
void remap_composite_gids(std::vector<uint8_t>& gdata, const std::map<uint32_t, uint16_t>& old_to_new) {
    if (gdata.size() < 10) return;
    if (rds16(gdata.data()) >= 0) return;
    size_t pos = 10;
    while (pos + 4 <= gdata.size()) {
        uint16_t flags = rd16(gdata.data() + pos);
        uint16_t old_gid = rd16(gdata.data() + pos + 2);
        auto it = old_to_new.find(old_gid);
        put16(gdata.data() + pos + 2, it != old_to_new.end() ? it->second : 0);
        pos += 4;
        pos += (flags & 0x0001u) ? 4 : 2;
        if (flags & 0x0008u) pos += 2;
        else if (flags & 0x0040u) pos += 4;
        else if (flags & 0x0080u) pos += 8;
        if (!(flags & 0x0020u)) break;
    }
}

// Build a clean Format 4 (BMP) + Format 12 (full Unicode) cmap table
std::vector<uint8_t> build_cmap(const std::map<uint32_t, uint16_t>& cp_to_new_gid) {
    // Build Format 12 groups (contiguous cp & contiguous gid)
    struct Group12 { uint32_t start, end, start_gid; };
    std::vector<Group12> g12;
    for (const auto& [cp, gid] : cp_to_new_gid) {
        if (!g12.empty() && cp == g12.back().end + 1 &&
            gid == g12.back().start_gid + (g12.back().end - g12.back().start) + 1) {
            g12.back().end = cp;
        } else {
            g12.push_back({cp, cp, gid});
        }
    }

    // Build Format 4 segments (BMP only, <= 0xFFFE)
    struct Seg4 { uint16_t start, end; int16_t delta; };
    std::vector<Seg4> s4;
    for (const auto& g : g12) {
        if (g.start > 0xFFFE) break;
        uint16_t s = static_cast<uint16_t>(g.start);
        uint16_t e = static_cast<uint16_t>(std::min<uint32_t>(g.end, 0xFFFE));
        int16_t d = static_cast<int16_t>(int32_t(g.start_gid) - int32_t(s));
        s4.push_back({s, e, d});
    }
    s4.push_back({0xFFFF, 0xFFFF, 1});  // required sentinel

    // Format 4 subtable
    std::vector<uint8_t> fmt4;
    uint16_t seg_count = static_cast<uint16_t>(s4.size());
    uint16_t seg_count_x2 = static_cast<uint16_t>(seg_count * 2);
    uint16_t search_range = 2;
    uint16_t entry_sel = 0;
    while (search_range * 2 <= seg_count_x2) {
        search_range *= 2;
        ++entry_sel;
    }
    uint16_t range_shift = static_cast<uint16_t>(seg_count_x2 - search_range);
    uint16_t fmt4_len = static_cast<uint16_t>(16 + seg_count * 8);
    wr16(fmt4, 4);
    wr16(fmt4, fmt4_len);
    wr16(fmt4, 0);
    wr16(fmt4, seg_count_x2);
    wr16(fmt4, search_range);
    wr16(fmt4, entry_sel);
    wr16(fmt4, range_shift);
    for (const auto& s : s4) wr16(fmt4, s.end);
    wr16(fmt4, 0);  // reservedPad
    for (const auto& s : s4) wr16(fmt4, s.start);
    for (const auto& s : s4) wr16(fmt4, static_cast<uint16_t>(s.delta));
    for (size_t i = 0; i < s4.size(); ++i) wr16(fmt4, 0);  // idRangeOffset = 0

    // Format 12 subtable
    std::vector<uint8_t> fmt12;
    uint32_t fmt12_len = static_cast<uint32_t>(16 + g12.size() * 12);
    wr16(fmt12, 12);
    wr16(fmt12, 0);
    wr32(fmt12, fmt12_len);
    wr32(fmt12, 0);
    wr32(fmt12, static_cast<uint32_t>(g12.size()));
    for (const auto& g : g12) {
        wr32(fmt12, g.start);
        wr32(fmt12, g.end);
        wr32(fmt12, g.start_gid);
    }

    // Assemble cmap header with 2 encoding records: (3,1 -> fmt4) and (3,10 -> fmt12)
    std::vector<uint8_t> cmap;
    wr16(cmap, 0);  // version
    wr16(cmap, 2);  // numTables
    uint32_t off4 = 4 + 2 * 8;
    uint32_t off12 = off4 + static_cast<uint32_t>(fmt4.size());
    wr16(cmap, 3); wr16(cmap, 1);  wr32(cmap, off4);
    wr16(cmap, 3); wr16(cmap, 10); wr32(cmap, off12);
    cmap.insert(cmap.end(), fmt4.begin(), fmt4.end());
    cmap.insert(cmap.end(), fmt12.begin(), fmt12.end());
    return cmap;
}

}  // namespace

// Strictly bounds-checked TrueType cmap lookup (Format 12 full Unicode + Format 4 BMP).
// Never reads past buf.size(), preventing OOB reads on corrupted/hostile fonts.
static uint32_t cmap_lookup_safe(const std::vector<uint8_t>& buf, const TableSlice& cmap, uint32_t cp) {
    const size_t n = buf.size();
    const size_t base = cmap.offset;
    if (base + 4 > n || cmap.length < 4) return 0;
    uint16_t num_sub = rd16(buf.data() + base + 2);
    if (base + 4 + size_t(num_sub) * 8 > n) return 0;

    size_t fmt12_off = 0, fmt4_off = 0;
    for (uint16_t i = 0; i < num_sub; ++i) {
        size_t rec = base + 4 + size_t(i) * 8;
        uint16_t plat = rd16(buf.data() + rec);
        uint16_t enc  = rd16(buf.data() + rec + 2);
        uint32_t sub  = rd32(buf.data() + rec + 4);
        if (uint64_t(base) + sub + 2 > n) continue;
        size_t soff = base + sub;
        uint16_t fmt = rd16(buf.data() + soff);
        if ((plat == 3 && enc == 10) || (plat == 0 && (enc == 4 || enc == 6))) {
            if (fmt == 12 && !fmt12_off) fmt12_off = soff;
        }
        if ((plat == 3 && (enc == 1 || enc == 0)) || (plat == 0 && enc == 3)) {
            if (fmt == 4 && !fmt4_off) fmt4_off = soff;
        }
    }

    if (fmt12_off && fmt12_off + 16 <= n) {
        uint32_t ngroups = rd32(buf.data() + fmt12_off + 12);
        if (uint64_t(fmt12_off) + 16 + uint64_t(ngroups) * 12 <= n) {
            uint32_t lo = 0, hi = ngroups;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2;
                size_t g = fmt12_off + 16 + size_t(mid) * 12;
                uint32_t start_cp = rd32(buf.data() + g);
                uint32_t end_cp   = rd32(buf.data() + g + 4);
                uint32_t start_gi = rd32(buf.data() + g + 8);
                if (cp < start_cp) hi = mid;
                else if (cp > end_cp) lo = mid + 1;
                else return start_gi + (cp - start_cp);
            }
        }
    }

    if (fmt4_off && cp <= 0xFFFF && fmt4_off + 14 <= n) {
        uint16_t seg_count_x2 = rd16(buf.data() + fmt4_off + 6);
        if (seg_count_x2 < 2 || (seg_count_x2 & 1)) return 0;
        size_t seg_count = seg_count_x2 / 2;
        size_t end_off   = fmt4_off + 14;
        size_t start_off = end_off + seg_count_x2 + 2;
        size_t delta_off = start_off + seg_count_x2;
        size_t range_off = delta_off + seg_count_x2;
        if (range_off + seg_count_x2 > n) return 0;
        for (size_t i = 0; i < seg_count; ++i) {
            uint16_t ec = rd16(buf.data() + end_off + i * 2);
            if (cp > ec) continue;
            uint16_t sc = rd16(buf.data() + start_off + i * 2);
            if (cp < sc) return 0;
            uint16_t ro = rd16(buf.data() + range_off + i * 2);
            int16_t  dl = rds16(buf.data() + delta_off + i * 2);
            if (ro == 0) {
                return uint16_t(int32_t(cp) + dl);
            }
            size_t gid_pos = range_off + i * 2 + ro + size_t(cp - sc) * 2;
            if (gid_pos + 2 > n) return 0;
            uint16_t g = rd16(buf.data() + gid_pos);
            return g == 0 ? 0 : uint16_t(int32_t(g) + dl);
        }
    }
    return 0;
}

std::vector<uint8_t> subset_truetype_font(const std::vector<uint8_t>& ttf_bytes,
                                          const std::set<uint32_t>& codepoints) {
    if (ttf_bytes.size() < 64) return {};
    // Only subset TrueType outline fonts (sfntVersion 0x00010000 or 'true')
    uint32_t sfnt = rd32(ttf_bytes.data());
    if (sfnt != 0x00010000u && sfnt != 0x74727565u) return {};

    // Read SFNT table directory with strict bounds validation FIRST
    uint16_t num_tables = rd16(ttf_bytes.data() + 4);
    if (num_tables == 0 || 12 + size_t(num_tables) * 16 > ttf_bytes.size()) return {};
    std::map<std::string, TableSlice> dir;
    for (uint16_t i = 0; i < num_tables; ++i) {
        const uint8_t* rec = ttf_bytes.data() + 12 + size_t(i) * 16;
        std::string tag(reinterpret_cast<const char*>(rec), 4);
        uint32_t off = rd32(rec + 8);
        uint32_t len = rd32(rec + 12);
        if (uint64_t(off) + len <= ttf_bytes.size()) {
            dir[tag] = {off, len};
        }
    }

    auto has = [&](const char* tag) { return dir.find(tag) != dir.end(); };
    if (!has("cmap") || !has("head") || !has("hhea") || !has("maxp") || !has("hmtx") || !has("loca") || !has("glyf")) {
        return {};
    }

    const TableSlice t_cmap = dir["cmap"];
    const TableSlice t_head = dir["head"];
    const TableSlice t_hhea = dir["hhea"];
    const TableSlice t_maxp = dir["maxp"];
    const TableSlice t_hmtx = dir["hmtx"];
    const TableSlice t_loca = dir["loca"];
    const TableSlice t_glyf = dir["glyf"];
    if (t_head.length < 54 || t_hhea.length < 36 || t_maxp.length < 6) return {};

    int loca_fmt = rds16(ttf_bytes.data() + t_head.offset + 50);
    if (loca_fmt != 0 && loca_fmt != 1) return {};
    uint32_t orig_num_glyphs = rd16(ttf_bytes.data() + t_maxp.offset + 4);
    uint16_t orig_num_hmetrics = rd16(ttf_bytes.data() + t_hhea.offset + 34);
    if (orig_num_glyphs == 0 || orig_num_hmetrics == 0) return {};

    // 1. Collect all needed GIDs (always include GID 0 .notdef + space)
    std::set<uint32_t> kept_gids = {0};
    std::map<uint32_t, uint32_t> cp_to_old_gid;
    auto add_cp = [&](uint32_t cp) {
        uint32_t gid = cmap_lookup_safe(ttf_bytes, t_cmap, cp);
        if (gid > 0 && gid < orig_num_glyphs) {
            kept_gids.insert(gid);
            cp_to_old_gid[cp] = gid;
        }
    };
    add_cp(' ');
    for (uint32_t cp : codepoints) add_cp(cp);

    // Recursively pull in composite glyph component GIDs
    std::vector<uint32_t> initial_gids(kept_gids.begin(), kept_gids.end());
    for (uint32_t gid : initial_gids) {
        collect_composite_gids(ttf_bytes.data() + t_glyf.offset, t_glyf.length,
                               ttf_bytes.data() + t_loca.offset, t_loca.length, loca_fmt,
                               orig_num_glyphs, gid, kept_gids);
    }

    // If almost all glyphs are kept anyway, skip subsetting
    if (kept_gids.size() * 10 >= orig_num_glyphs * 9) return {};

    // 2. Assign compact new GIDs 0..K-1
    std::vector<uint32_t> new_to_old(kept_gids.begin(), kept_gids.end());
    std::map<uint32_t, uint16_t> old_to_new;
    for (size_t i = 0; i < new_to_old.size(); ++i) {
        old_to_new[new_to_old[i]] = static_cast<uint16_t>(i);
    }
    uint16_t new_num_glyphs = static_cast<uint16_t>(new_to_old.size());

    std::map<uint32_t, uint16_t> cp_to_new_gid;
    for (const auto& [cp, ogid] : cp_to_old_gid) {
        cp_to_new_gid[cp] = old_to_new[ogid];
    }

    // 3. Build new glyf, loca (32-bit format 1), and hmtx
    std::vector<uint8_t> new_glyf;
    std::vector<uint8_t> new_loca;
    std::vector<uint8_t> new_hmtx;
    new_loca.reserve(size_t(new_num_glyphs + 1) * 4);
    new_hmtx.reserve(size_t(new_num_glyphs) * 4);

    for (uint16_t ngid = 0; ngid < new_num_glyphs; ++ngid) {
        uint32_t ogid = new_to_old[ngid];
        wr32(new_loca, static_cast<uint32_t>(new_glyf.size()));

        uint32_t goff = 0, glen = 0;
        if (get_glyph_span(ttf_bytes.data() + t_loca.offset, t_loca.length, loca_fmt,
                           ogid, orig_num_glyphs, t_glyf.length, goff, glen) && glen > 0) {
            std::vector<uint8_t> gbuf(ttf_bytes.data() + t_glyf.offset + goff,
                                      ttf_bytes.data() + t_glyf.offset + goff + glen);
            remap_composite_gids(gbuf, old_to_new);
            new_glyf.insert(new_glyf.end(), gbuf.begin(), gbuf.end());
            while (new_glyf.size() & 3) new_glyf.push_back(0);
        }

        // Copy horizontal metrics (advanceWidth + lsb)
        uint16_t adv = 0;
        int16_t lsb = 0;
        if (ogid < orig_num_hmetrics && size_t(ogid) * 4 + 4 <= t_hmtx.length) {
            adv = rd16(ttf_bytes.data() + t_hmtx.offset + size_t(ogid) * 4);
            lsb = rds16(ttf_bytes.data() + t_hmtx.offset + size_t(ogid) * 4 + 2);
        } else if (orig_num_hmetrics > 0 && size_t(orig_num_hmetrics) * 4 <= t_hmtx.length) {
            adv = rd16(ttf_bytes.data() + t_hmtx.offset + size_t(orig_num_hmetrics - 1) * 4);
            size_t lsb_off = size_t(orig_num_hmetrics) * 4 + size_t(ogid - orig_num_hmetrics) * 2;
            if (lsb_off + 2 <= t_hmtx.length) lsb = rds16(ttf_bytes.data() + t_hmtx.offset + lsb_off);
        }
        wr16(new_hmtx, adv);
        wr16(new_hmtx, static_cast<uint16_t>(lsb));
    }
    wr32(new_loca, static_cast<uint32_t>(new_glyf.size()));
    if (new_glyf.empty()) new_glyf.resize(4, 0);

    // 4. Patch head, hhea, maxp, and build minimal post v3.0 + cmap
    std::vector<uint8_t> new_head(ttf_bytes.data() + t_head.offset, ttf_bytes.data() + t_head.offset + t_head.length);
    put32(new_head.data() + 8, 0);   // checkSumAdjustment = 0 during checksum pass
    put16(new_head.data() + 50, 1);  // indexToLocFormat = 1 (32-bit loca)

    std::vector<uint8_t> new_hhea(ttf_bytes.data() + t_hhea.offset, ttf_bytes.data() + t_hhea.offset + t_hhea.length);
    put16(new_hhea.data() + 34, new_num_glyphs);

    std::vector<uint8_t> new_maxp(ttf_bytes.data() + t_maxp.offset, ttf_bytes.data() + t_maxp.offset + t_maxp.length);
    put16(new_maxp.data() + 4, new_num_glyphs);

    std::vector<uint8_t> new_post(32, 0);
    put32(new_post.data(), 0x00030000u);  // post v3.0 (no glyph names -> tiny 32 bytes!)

    std::map<std::string, std::vector<uint8_t>> out_tables;
    out_tables["cmap"] = build_cmap(cp_to_new_gid);
    out_tables["glyf"] = std::move(new_glyf);
    out_tables["head"] = std::move(new_head);
    out_tables["hhea"] = std::move(new_hhea);
    out_tables["hmtx"] = std::move(new_hmtx);
    out_tables["loca"] = std::move(new_loca);
    out_tables["maxp"] = std::move(new_maxp);
    out_tables["post"] = std::move(new_post);
    if (has("OS/2")) {
        auto s = dir["OS/2"];
        out_tables["OS/2"].assign(ttf_bytes.data() + s.offset, ttf_bytes.data() + s.offset + s.length);
    }

    // 5. Assemble final SFNT binary with sorted table directory & valid checksums
    uint16_t nt = static_cast<uint16_t>(out_tables.size());
    uint16_t sr = 16, es = 0;
    while (sr * 2 <= nt * 16) { sr *= 2; ++es; }
    uint16_t rs = static_cast<uint16_t>(nt * 16 - sr);

    std::vector<uint8_t> out;
    wr32(out, 0x00010000u);
    wr16(out, nt);
    wr16(out, sr);
    wr16(out, es);
    wr16(out, rs);

    size_t dir_start = out.size();
    out.resize(dir_start + size_t(nt) * 16, 0);

    size_t head_offset = 0;
    size_t ti = 0;
    for (const auto& [tag, tdata] : out_tables) {
        while (out.size() & 3) out.push_back(0);
        uint32_t toff = static_cast<uint32_t>(out.size());
        uint32_t tlen = static_cast<uint32_t>(tdata.size());
        uint32_t csum = calc_table_checksum(tdata.data(), tdata.size());
        if (tag == "head") head_offset = toff;

        uint8_t* rec = out.data() + dir_start + ti * 16;
        std::memcpy(rec, tag.data(), 4);
        put32(rec + 4, csum);
        put32(rec + 8, toff);
        put32(rec + 12, tlen);

        out.insert(out.end(), tdata.begin(), tdata.end());
        ++ti;
    }
    while (out.size() & 3) out.push_back(0);

    // Compute whole-font head.checkSumAdjustment
    uint32_t whole_csum = calc_table_checksum(out.data(), out.size());
    put32(out.data() + head_offset + 8, 0xB1B0AFBAu - whole_csum);

    return out;
}

}  // namespace folio
