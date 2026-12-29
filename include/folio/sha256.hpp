// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

class Sha256 {
public:
    Sha256();
    void update(const uint8_t* data, size_t len);
    void update(std::string_view sv);
    std::array<uint8_t, 32> finalize();

    static std::array<uint8_t, 32> hash(const uint8_t* data, size_t len);
    static std::string hex(const uint8_t* data, size_t len);
    static std::string hex(std::string_view sv);
    static std::string hex(const std::vector<uint8_t>& bytes);
    static std::string to_hex(const std::array<uint8_t, 32>& digest);

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bit_len_ = 0;
    uint8_t buffer_[64];
    size_t buffer_len_ = 0;
};

std::string base64_encode(const uint8_t* data, size_t len);
std::vector<uint8_t> base64_decode(std::string_view input, bool* ok = nullptr);

}  // namespace folio
