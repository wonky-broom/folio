// SPDX-License-Identifier: Apache-2.0
#include "folio/zip.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace folio {

namespace {

// ---------------------------------------------------------------------------
// CRC-32 (IEEE 802.3)
// ---------------------------------------------------------------------------
constexpr auto make_crc32_table() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int j = 0; j < 8; ++j) {
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        t[i] = c;
    }
    return t;
}
constexpr auto kCrc32Table = make_crc32_table();

// ---------------------------------------------------------------------------
// RFC 1951 INFLATE (complete: stored + fixed Huffman + dynamic Huffman)
// ---------------------------------------------------------------------------
struct BitReader {
    const uint8_t* data;
    size_t len;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_count = 0;

    bool read_bits(int n, uint32_t& out) {
        while (bit_count < n) {
            if (byte_pos >= len) return false;
            bit_buf |= uint32_t(data[byte_pos++]) << bit_count;
            bit_count += 8;
        }
        out = bit_buf & ((1u << n) - 1u);
        bit_buf >>= n;
        bit_count -= n;
        return true;
    }

    void align_byte() {
        int drop = bit_count & 7;
        bit_buf >>= drop;
        bit_count -= drop;
    }

    bool read_bytes(uint8_t* dst, size_t n) {
        align_byte();
        size_t i = 0;
        while (bit_count >= 8 && i < n) {
            dst[i++] = static_cast<uint8_t>(bit_buf & 0xff);
            bit_buf >>= 8;
            bit_count -= 8;
        }
        if (byte_pos + (n - i) > len) return false;
        if (n > i) {
            std::memcpy(dst + i, data + byte_pos, n - i);
            byte_pos += (n - i);
        }
        return true;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<uint16_t> symbols;

    bool build(const uint8_t* lengths, int num_syms) {
        count.fill(0);
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] > kMaxBits) return false;
            count[lengths[i]]++;
        }
        if (count[0] == num_syms) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        int total = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            offs[len] = total;
            total += count[len];
        }
        symbols.assign(size_t(total), 0);
        for (int sym = 0; sym < num_syms; ++sym) {
            if (lengths[sym] != 0) {
                symbols[size_t(offs[lengths[sym]]++)] = static_cast<uint16_t>(sym);
            }
        }
        return true;
    }

    bool decode(BitReader& br, uint16_t& sym) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!br.read_bits(1, bit)) return false;
            code |= int(bit);
            int c = count[len];
            if (code - c < first) {
                sym = symbols[size_t(index + (code - first))];
                return true;
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return false;
    }
};

constexpr uint16_t kLenBase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
constexpr uint8_t kLenExtra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
constexpr uint16_t kDistBase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
constexpr uint8_t kDistExtra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

// ---------------------------------------------------------------------------
// RFC 1951 DEFLATE (LZ77 hash-chain + Fixed Huffman, with stored fallback)
// ---------------------------------------------------------------------------
struct BitWriter {
    std::vector<uint8_t> out;
    uint32_t bit_buf = 0;
    int bit_count = 0;

    void write_bits(uint32_t val, int n) {
        bit_buf |= (val << bit_count);
        bit_count += n;
        while (bit_count >= 8) {
            out.push_back(static_cast<uint8_t>(bit_buf & 0xff));
            bit_buf >>= 8;
            bit_count -= 8;
        }
    }

    void write_bits_msb(uint32_t val, int n) {
        uint32_t rev = 0;
        for (int i = 0; i < n; ++i) {
            rev = (rev << 1) | ((val >> i) & 1u);
        }
        write_bits(rev, n);
    }

    void flush() {
        if (bit_count > 0) {
            out.push_back(static_cast<uint8_t>(bit_buf & 0xff));
            bit_buf = 0;
            bit_count = 0;
        }
    }
};

void write_fixed_litlen(BitWriter& bw, uint16_t sym) {
    if (sym <= 143) {
        bw.write_bits_msb(0x30u + sym, 8);
    } else if (sym <= 255) {
        bw.write_bits_msb(0x190u + (sym - 144u), 9);
    } else if (sym <= 279) {
        bw.write_bits_msb(sym - 256u, 7);
    } else {
        bw.write_bits_msb(0xC0u + (sym - 280u), 8);
    }
}

void write_fixed_dist(BitWriter& bw, uint16_t dist) {
    int code = 0;
    for (int i = 29; i >= 0; --i) {
        if (dist >= kDistBase[i]) {
            code = i;
            break;
        }
    }
    bw.write_bits_msb(uint32_t(code), 5);
    if (kDistExtra[code] > 0) {
        bw.write_bits(uint32_t(dist - kDistBase[code]), kDistExtra[code]);
    }
}

void write_fixed_len(BitWriter& bw, uint16_t match_len) {
    int code = 0;
    for (int i = 28; i >= 0; --i) {
        if (match_len >= kLenBase[i]) {
            code = i;
            break;
        }
    }
    write_fixed_litlen(bw, static_cast<uint16_t>(257 + code));
    if (kLenExtra[code] > 0) {
        bw.write_bits(uint32_t(match_len - kLenBase[code]), kLenExtra[code]);
    }
}

std::vector<uint8_t> deflate_stored(const uint8_t* data, size_t len) {
    std::vector<uint8_t> out;
    size_t pos = 0;
    do {
        size_t chunk = std::min<size_t>(65535, len - pos);
        uint8_t final_flag = (pos + chunk >= len) ? 1 : 0;
        out.push_back(final_flag);  // BFINAL | BTYPE=00
        uint16_t clen = static_cast<uint16_t>(chunk);
        uint16_t nlen = static_cast<uint16_t>(~clen);
        out.push_back(static_cast<uint8_t>(clen & 0xff));
        out.push_back(static_cast<uint8_t>(clen >> 8));
        out.push_back(static_cast<uint8_t>(nlen & 0xff));
        out.push_back(static_cast<uint8_t>(nlen >> 8));
        if (chunk > 0) {
            out.insert(out.end(), data + pos, data + pos + chunk);
        }
        pos += chunk;
    } while (pos < len);
    return out;
}

uint16_t read_u16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t read_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

void write_u16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
}

void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
}

}  // namespace

uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = kCrc32Table[(c ^ data[i]) & 0xff] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

Result<std::vector<uint8_t>> inflate_raw(const uint8_t* data, size_t len, size_t max_output_bytes) {
    BitReader br{data, len};
    std::vector<uint8_t> out;

    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!br.read_bits(1, bfinal) || !br.read_bits(2, btype)) {
            return Result<std::vector<uint8_t>>::failure("INFLATE_EOF", "Truncated deflate block header");
        }
        if (btype == 0) {
            uint8_t hdr[4];
            if (!br.read_bytes(hdr, 4)) {
                return Result<std::vector<uint8_t>>::failure("INFLATE_STORED", "Truncated stored block");
            }
            uint16_t slen = read_u16(hdr);
            uint16_t nlen = read_u16(hdr + 2);
            if (uint16_t(slen ^ 0xFFFFu) != nlen) {
                return Result<std::vector<uint8_t>>::failure("INFLATE_STORED", "Corrupted stored block length");
            }
            if (out.size() + slen > max_output_bytes) {
                return Result<std::vector<uint8_t>>::failure("INFLATE_LIMIT", "Decompressed size exceeds limit");
            }
            size_t old_sz = out.size();
            out.resize(old_sz + slen);
            if (slen > 0 && !br.read_bytes(out.data() + old_sz, slen)) {
                return Result<std::vector<uint8_t>>::failure("INFLATE_STORED", "Truncated stored payload");
            }
        } else if (btype == 1 || btype == 2) {
            HuffTable litlen_tbl, dist_tbl;
            if (btype == 1) {
                uint8_t ll[288];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                uint8_t dl[32];
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                litlen_tbl.build(ll, 288);
                dist_tbl.build(dl, 32);
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.read_bits(5, hlit) || !br.read_bits(5, hdist) || !br.read_bits(4, hclen)) {
                    return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Truncated dynamic header");
                }
                hlit += 257;
                hdist += 1;
                hclen += 4;
                if (hlit > 286 || hdist > 30) {
                    return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid Huffman table sizes");
                }
                static constexpr int kOrder[19] = {
                    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
                };
                uint8_t cl_lens[19]{};
                for (uint32_t i = 0; i < hclen; ++i) {
                    uint32_t v = 0;
                    if (!br.read_bits(3, v)) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Truncated code lengths");
                    }
                    cl_lens[kOrder[i]] = static_cast<uint8_t>(v);
                }
                HuffTable cl_tbl;
                if (!cl_tbl.build(cl_lens, 19)) {
                    return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid code-length Huffman tree");
                }
                std::vector<uint8_t> lengths(hlit + hdist, 0);
                uint32_t idx = 0;
                while (idx < hlit + hdist) {
                    uint16_t sym = 0;
                    if (!cl_tbl.decode(br, sym)) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Failed decoding length symbol");
                    }
                    if (sym < 16) {
                        lengths[idx++] = static_cast<uint8_t>(sym);
                    } else {
                        uint32_t rep = 0;
                        uint8_t val = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.read_bits(2, rep)) {
                                return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid repeat code 16");
                            }
                            rep += 3;
                            val = lengths[idx - 1];
                        } else if (sym == 17) {
                            if (!br.read_bits(3, rep)) {
                                return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid repeat code 17");
                            }
                            rep += 3;
                        } else {
                            if (!br.read_bits(7, rep)) {
                                return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid repeat code 18");
                            }
                            rep += 11;
                        }
                        if (idx + rep > hlit + hdist) {
                            return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Repeat exceeds table size");
                        }
                        for (uint32_t r = 0; r < rep; ++r) lengths[idx++] = val;
                    }
                }
                if (!litlen_tbl.build(lengths.data(), int(hlit)) ||
                    !dist_tbl.build(lengths.data() + hlit, int(hdist))) {
                    return Result<std::vector<uint8_t>>::failure("INFLATE_DYN", "Invalid dynamic Huffman tables");
                }
            }

            while (true) {
                uint16_t sym = 0;
                if (!litlen_tbl.decode(br, sym)) {
                    return Result<std::vector<uint8_t>>::failure("INFLATE_SYM", "Invalid literal/length symbol");
                }
                if (sym < 256) {
                    if (out.size() + 1 > max_output_bytes) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_LIMIT", "Decompressed size exceeds limit");
                    }
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lc = sym - 257;
                    if (lc < 0 || lc >= 29) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_LEN", "Invalid length code");
                    }
                    uint32_t extra = 0;
                    if (kLenExtra[lc] > 0 && !br.read_bits(kLenExtra[lc], extra)) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_LEN", "Truncated length extra bits");
                    }
                    size_t mlen = kLenBase[lc] + extra;
                    uint16_t dsym = 0;
                    if (!dist_tbl.decode(br, dsym) || dsym >= 30) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_DIST", "Invalid distance symbol");
                    }
                    uint32_t dextra = 0;
                    if (kDistExtra[dsym] > 0 && !br.read_bits(kDistExtra[dsym], dextra)) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_DIST", "Truncated distance extra bits");
                    }
                    size_t dist = kDistBase[dsym] + dextra;
                    if (dist == 0 || dist > out.size()) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_DIST", "Distance exceeds output buffer");
                    }
                    if (out.size() + mlen > max_output_bytes) {
                        return Result<std::vector<uint8_t>>::failure("INFLATE_LIMIT", "Decompressed size exceeds limit");
                    }
                    for (size_t k = 0; k < mlen; ++k) {
                        uint8_t b = out[out.size() - dist];
                        out.push_back(b);
                    }
                }
            }
        } else {
            return Result<std::vector<uint8_t>>::failure("INFLATE_BTYPE", "Reserved deflate block type 3");
        }
    } while (!bfinal);

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> deflate_raw(const uint8_t* data, size_t len) {
    if (len == 0) {
        return Result<std::vector<uint8_t>>::success(deflate_stored(data, 0));
    }
    BitWriter bw;
    bw.write_bits(1, 1);  // BFINAL = 1
    bw.write_bits(1, 2);  // BTYPE = 01 (fixed Huffman)

    constexpr size_t kHashSize = 1 << 14;
    std::vector<int32_t> head(kHashSize, -1);
    std::vector<int32_t> prev(len, -1);

    auto hash3 = [&](size_t i) -> size_t {
        uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | uint32_t(data[i + 2]);
        return ((v * 2654435761u) >> (32 - 14)) & (kHashSize - 1);
    };

    size_t i = 0;
    while (i < len) {
        size_t best_len = 0;
        size_t best_dist = 0;
        if (i + 3 <= len) {
            size_t h = hash3(i);
            int32_t cur = head[h];
            prev[i] = cur;
            head[h] = static_cast<int32_t>(i);
            int chain = 0;
            while (cur >= 0 && chain < 32) {
                size_t dist = i - size_t(cur);
                if (dist > 32768) break;
                size_t max_l = std::min<size_t>(258, len - i);
                size_t ml = 0;
                while (ml < max_l && data[size_t(cur) + ml] == data[i + ml]) ++ml;
                if (ml >= 3 && ml > best_len) {
                    best_len = ml;
                    best_dist = dist;
                    if (best_len == 258) break;
                }
                cur = prev[size_t(cur)];
                ++chain;
            }
        }
        if (best_len >= 3) {
            write_fixed_len(bw, static_cast<uint16_t>(best_len));
            write_fixed_dist(bw, static_cast<uint16_t>(best_dist));
            for (size_t k = 1; k < best_len; ++k) {
                if (i + k + 3 <= len) {
                    size_t h = hash3(i + k);
                    prev[i + k] = head[h];
                    head[h] = static_cast<int32_t>(i + k);
                }
            }
            i += best_len;
        } else {
            write_fixed_litlen(bw, data[i]);
            ++i;
        }
    }
    write_fixed_litlen(bw, 256);  // End of block
    bw.flush();

    auto stored = deflate_stored(data, len);
    if (stored.size() < bw.out.size()) {
        return Result<std::vector<uint8_t>>::success(std::move(stored));
    }
    return Result<std::vector<uint8_t>>::success(std::move(bw.out));
}

bool ZipArchive::is_valid_entry_path(std::string_view path) {
    if (path.empty()) return false;
    if (path.front() == '/' || path.back() == '/') return false;
    if (path.find('\\') != std::string_view::npos) return false;
    if (path.find("//") != std::string_view::npos) return false;
    size_t pos = 0;
    while (pos < path.size()) {
        size_t slash = path.find('/', pos);
        std::string_view seg = (slash == std::string_view::npos)
                                   ? path.substr(pos)
                                   : path.substr(pos, slash - pos);
        if (seg.empty() || seg == "." || seg == "..") return false;
        if (slash == std::string_view::npos) break;
        pos = slash + 1;
    }
    return true;
}

void ZipArchive::set_entry(const std::string& name, std::vector<uint8_t> data, bool compress) {
    ZipEntry e;
    e.name = name;
    e.method = (name == "mimetype" || !compress) ? 0 : 8;
    e.data = std::move(data);
    entries_[name] = std::move(e);
}

void ZipArchive::set_entry(const std::string& name, std::string_view text, bool compress) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    set_entry(name, std::move(bytes), compress);
}

bool ZipArchive::has_entry(const std::string& name) const {
    return entries_.find(name) != entries_.end();
}

const ZipEntry* ZipArchive::get_entry(const std::string& name) const {
    auto it = entries_.find(name);
    return it == entries_.end() ? nullptr : &it->second;
}

Result<ZipArchive> ZipArchive::read_bytes(const uint8_t* data, size_t len, const ZipLimits& limits) {
    if (len < 22) {
        return Result<ZipArchive>::failure("ZIP_TRUNCATED", "File too small to be a ZIP archive");
    }
    // Locate EOCD signature 0x06054b50
    size_t min_pos = (len > 65557) ? (len - 65557) : 0;
    size_t eocd_pos = len;
    for (size_t p = len - 22;; --p) {
        if (read_u32(data + p) == 0x06054b50u) {
            uint16_t comment_len = read_u16(data + p + 20);
            if (p + 22 + comment_len == len) {
                eocd_pos = p;
                break;
            }
        }
        if (p == min_pos) break;
    }
    if (eocd_pos == len) {
        return Result<ZipArchive>::failure("ZIP_EOCD", "Could not locate ZIP End of Central Directory");
    }
    uint16_t disk_num = read_u16(data + eocd_pos + 4);
    uint16_t cd_disk = read_u16(data + eocd_pos + 6);
    if (disk_num != 0 || cd_disk != 0) {
        return Result<ZipArchive>::failure("ZIP_MULTIDISK", "Multi-disk ZIP archives are forbidden");
    }
    uint16_t entry_count = read_u16(data + eocd_pos + 10);
    uint32_t cd_size = read_u32(data + eocd_pos + 12);
    uint32_t cd_offset = read_u32(data + eocd_pos + 16);
    if (uint64_t(cd_offset) + cd_size > eocd_pos) {
        return Result<ZipArchive>::failure("ZIP_CD", "Central Directory exceeds archive bounds");
    }

    ZipArchive archive;
    size_t pos = cd_offset;
    size_t total_uncompressed = 0;

    for (uint16_t i = 0; i < entry_count; ++i) {
        if (pos + 46 > cd_offset + cd_size) {
            return Result<ZipArchive>::failure("ZIP_CD", "Truncated Central Directory entry");
        }
        if (read_u32(data + pos) != 0x02014b50u) {
            return Result<ZipArchive>::failure("ZIP_CD", "Invalid Central Directory signature");
        }
        uint16_t flags = read_u16(data + pos + 8);
        uint16_t method = read_u16(data + pos + 10);
        uint32_t expected_crc = read_u32(data + pos + 16);
        uint32_t comp_size = read_u32(data + pos + 20);
        uint32_t uncomp_size = read_u32(data + pos + 24);
        uint16_t name_len = read_u16(data + pos + 28);
        uint16_t extra_len = read_u16(data + pos + 30);
        uint16_t comment_len = read_u16(data + pos + 32);
        uint32_t ext_attr = read_u32(data + pos + 38);
        uint32_t lfh_offset = read_u32(data + pos + 42);

        if (flags & 0x0001u) {
            return Result<ZipArchive>::failure("ZIP_ENCRYPTED", "Encrypted ZIP entries are forbidden");
        }
        if (method != 0 && method != 8) {
            return Result<ZipArchive>::failure("ZIP_METHOD", "Only STORE (0) and DEFLATE (8) are permitted");
        }
        // Reject UNIX symlinks (0120000 in high 16 bits of external attributes)
        if (((ext_attr >> 16) & 0170000u) == 0120000u) {
            return Result<ZipArchive>::failure("ZIP_SYMLINK", "Symbolic links in ZIP are forbidden");
        }
        if (pos + 46 + name_len + extra_len + comment_len > cd_offset + cd_size) {
            return Result<ZipArchive>::failure("ZIP_CD", "Central Directory entry overflows bounds");
        }
        std::string name(reinterpret_cast<const char*>(data + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;

        if (limits.allow_directory_entries && !name.empty() && name.back() == '/' && uncomp_size == 0) {
            continue;
        }
        if (!is_valid_entry_path(name)) {
            return Result<ZipArchive>::failure("ZIP_PATH", "Invalid or unsafe entry path: " + name);
        }
        if (archive.has_entry(name)) {
            return Result<ZipArchive>::failure("ZIP_DUPLICATE", "Duplicate ZIP entry: " + name);
        }
        if (uncomp_size > limits.max_entry_uncompressed) {
            return Result<ZipArchive>::failure("ZIP_LIMIT", "Entry uncompressed size exceeds limit: " + name);
        }
        if (uncomp_size >= 65536 && comp_size > 0 &&
            (uncomp_size / comp_size) > limits.max_compression_ratio) {
            return Result<ZipArchive>::failure("ZIP_BOMB", "Compression ratio exceeds safety limit: " + name);
        }
        total_uncompressed += uncomp_size;
        if (total_uncompressed > limits.max_total_uncompressed) {
            return Result<ZipArchive>::failure("ZIP_LIMIT", "Total uncompressed size exceeds limit");
        }

        // Read Local File Header
        if (uint64_t(lfh_offset) + 30 > cd_offset) {
            return Result<ZipArchive>::failure("ZIP_LFH", "Local file header out of bounds");
        }
        if (read_u32(data + lfh_offset) != 0x04034b50u) {
            return Result<ZipArchive>::failure("ZIP_LFH", "Invalid local file header signature");
        }
        uint16_t lfh_name_len = read_u16(data + lfh_offset + 26);
        uint16_t lfh_extra_len = read_u16(data + lfh_offset + 28);
        uint64_t payload_off = uint64_t(lfh_offset) + 30 + lfh_name_len + lfh_extra_len;
        if (payload_off + comp_size > cd_offset) {
            return Result<ZipArchive>::failure("ZIP_PAYLOAD", "Entry payload exceeds archive bounds");
        }

        std::vector<uint8_t> payload;
        if (method == 0) {
            if (comp_size != uncomp_size) {
                return Result<ZipArchive>::failure("ZIP_STORE", "STORE entry size mismatch: " + name);
            }
            payload.assign(data + payload_off, data + payload_off + comp_size);
        } else {
            auto inf = inflate_raw(data + payload_off, comp_size, limits.max_entry_uncompressed);
            if (!inf) return Result<ZipArchive>::failure(inf.error().code, inf.error().message);
            payload = std::move(inf.value());
            if (payload.size() != uncomp_size) {
                return Result<ZipArchive>::failure("ZIP_SIZE", "Decompressed size mismatch for: " + name);
            }
        }

        if (crc32(payload.data(), payload.size()) != expected_crc) {
            return Result<ZipArchive>::failure("ZIP_CRC", "CRC-32 mismatch (bit-rot or corruption) in: " + name);
        }

        archive.original_order_.push_back(name);
        archive.entries_[name] = ZipEntry{name, method, std::move(payload)};
    }

    return Result<ZipArchive>::success(std::move(archive));
}

Result<ZipArchive> ZipArchive::read_file(const std::string& path, const ZipLimits& limits) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return Result<ZipArchive>::failure("IO_READ", "Failed to open file: " + path);
    }
    auto sz = ifs.tellg();
    if (sz < 0) return Result<ZipArchive>::failure("IO_READ", "Failed to determine file size");
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!buf.empty() && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return Result<ZipArchive>::failure("IO_READ", "Failed to read file: " + path);
    }
    return read_bytes(buf.data(), buf.size(), limits);
}

Result<std::vector<uint8_t>> ZipArchive::write_bytes() const {
    // Build canonical entry order: "mimetype" first (if present), then lexicographical UTF-8
    std::vector<const ZipEntry*> ordered;
    ordered.reserve(entries_.size());
    auto mt = entries_.find("mimetype");
    if (mt != entries_.end()) ordered.push_back(&mt->second);
    for (const auto& [name, entry] : entries_) {
        if (name == "mimetype") continue;
        if (!is_valid_entry_path(name)) {
            return Result<std::vector<uint8_t>>::failure("ZIP_PATH", "Invalid entry path: " + name);
        }
        ordered.push_back(&entry);
    }

    std::vector<uint8_t> out;
    struct CdRec {
        std::string name;
        uint16_t method;
        uint32_t crc;
        uint32_t comp_size;
        uint32_t uncomp_size;
        uint32_t lfh_offset;
    };
    std::vector<CdRec> cds;
    cds.reserve(ordered.size());

    for (const ZipEntry* e : ordered) {
        uint32_t crc = crc32(e->data.data(), e->data.size());
        uint16_t method = (e->name == "mimetype") ? 0 : e->method;
        std::vector<uint8_t> compressed;
        const uint8_t* payload_ptr = e->data.data();
        size_t payload_len = e->data.size();

        if (method == 8) {
            auto def = deflate_raw(e->data.data(), e->data.size());
            if (!def) return Result<std::vector<uint8_t>>::failure(def.error().code, def.error().message);
            if (def.value().size() < e->data.size()) {
                compressed = std::move(def.value());
                payload_ptr = compressed.data();
                payload_len = compressed.size();
            } else {
                method = 0;  // store if incompressible
            }
        }

        uint32_t lfh_offset = static_cast<uint32_t>(out.size());
        write_u32(out, 0x04034b50u);  // Local file header signature
        write_u16(out, 20);           // Version needed (2.0)
        write_u16(out, 0x0800u);      // UTF-8 filename flag (bit 11)
        write_u16(out, method);
        write_u16(out, 0);            // Mod time (0 for deterministic archival output)
        write_u16(out, 0x0021u);      // Mod date (1980-01-01 deterministic)
        write_u32(out, crc);
        write_u32(out, static_cast<uint32_t>(payload_len));
        write_u32(out, static_cast<uint32_t>(e->data.size()));
        write_u16(out, static_cast<uint16_t>(e->name.size()));
        write_u16(out, 0);            // Extra length = 0
        out.insert(out.end(), e->name.begin(), e->name.end());
        out.insert(out.end(), payload_ptr, payload_ptr + payload_len);

        cds.push_back(CdRec{
            e->name, method, crc,
            static_cast<uint32_t>(payload_len),
            static_cast<uint32_t>(e->data.size()),
            lfh_offset
        });
    }

    uint32_t cd_offset = static_cast<uint32_t>(out.size());
    for (const auto& r : cds) {
        write_u32(out, 0x02014b50u);  // Central Directory signature
        write_u16(out, 20);           // Version made by
        write_u16(out, 20);           // Version needed
        write_u16(out, 0x0800u);      // UTF-8 flag
        write_u16(out, r.method);
        write_u16(out, 0);
        write_u16(out, 0x0021u);
        write_u32(out, r.crc);
        write_u32(out, r.comp_size);
        write_u32(out, r.uncomp_size);
        write_u16(out, static_cast<uint16_t>(r.name.size()));
        write_u16(out, 0);            // Extra
        write_u16(out, 0);            // Comment
        write_u16(out, 0);            // Disk number
        write_u16(out, 0);            // Internal attrs
        write_u32(out, 0);            // External attrs
        write_u32(out, r.lfh_offset);
        out.insert(out.end(), r.name.begin(), r.name.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_offset;

    write_u32(out, 0x06054b50u);  // EOCD signature
    write_u16(out, 0);
    write_u16(out, 0);
    write_u16(out, static_cast<uint16_t>(cds.size()));
    write_u16(out, static_cast<uint16_t>(cds.size()));
    write_u32(out, cd_size);
    write_u32(out, cd_offset);
    write_u16(out, 0);

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Status ZipArchive::write_file(const std::string& path) const {
    auto bytes = write_bytes();
    if (!bytes) return Status::failure(bytes.error().code, bytes.error().message);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to open output file: " + path);
    if (!bytes.value().empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.value().data()),
                  static_cast<std::streamsize>(bytes.value().size()));
    }
    if (!ofs) return Status::failure("IO_WRITE", "Failed to write file: " + path);
    return Status::success();
}

}  // namespace folio
