// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/types.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

uint32_t crc32(const uint8_t* data, size_t len);

// Pure C++20 RFC 1951 raw DEFLATE / INFLATE
Result<std::vector<uint8_t>> deflate_raw(const uint8_t* data, size_t len);
Result<std::vector<uint8_t>> inflate_raw(const uint8_t* data,
                                         size_t len,
                                         size_t max_output_bytes = 256ull * 1024 * 1024);

struct ZipEntry {
    std::string name;
    uint16_t method = 0;  // 0 = STORE, 8 = DEFLATE
    std::vector<uint8_t> data;
};

struct ZipLimits {
    size_t max_entry_uncompressed = 256ull * 1024 * 1024;  // 256 MiB
    size_t max_total_uncompressed = 512ull * 1024 * 1024;  // 512 MiB
    size_t max_compression_ratio = 100;                    // 100:1 bomb guard (for entries >= 64 KiB)
    bool allow_directory_entries = false;                  // False for strict .folio; true for .odt/.docx import
};

// Strict ISO/IEC 21320-1 (DCF) Archival ZIP Archive
class ZipArchive {
public:
    static Result<ZipArchive> read_bytes(const uint8_t* data,
                                         size_t len,
                                         const ZipLimits& limits = {});
    static Result<ZipArchive> read_file(const std::string& path,
                                        const ZipLimits& limits = {});

    void set_entry(const std::string& name, std::vector<uint8_t> data, bool compress = true);
    void set_entry(const std::string& name, std::string_view text, bool compress = true);
    bool has_entry(const std::string& name) const;
    const ZipEntry* get_entry(const std::string& name) const;
    const std::map<std::string, ZipEntry>& entries() const { return entries_; }
    const std::vector<std::string>& original_order() const { return original_order_; }

    // Writes canonical ISO/IEC 21320-1 ZIP:
    // - "mimetype" first, uncompressed (STORE)
    // - all remaining entries sorted lexicographically by UTF-8 path
    Result<std::vector<uint8_t>> write_bytes() const;
    Status write_file(const std::string& path) const;

    static bool is_valid_entry_path(std::string_view path);

private:
    std::map<std::string, ZipEntry> entries_;
    std::vector<std::string> original_order_;
};

}  // namespace folio
