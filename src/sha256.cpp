// SPDX-License-Identifier: Apache-2.0
#include "folio/sha256.hpp"

#include <cstring>

namespace folio {

namespace {

constexpr uint32_t kRoundK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

}  // namespace

Sha256::Sha256() {
    state_[0] = 0x6a09e667;
    state_[1] = 0xbb67ae85;
    state_[2] = 0x3c6ef372;
    state_[3] = 0xa54ff53a;
    state_[4] = 0x510e527f;
    state_[5] = 0x9b05688c;
    state_[6] = 0x1f83d9ab;
    state_[7] = 0x5be0cd19;
}

void Sha256::transform(const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t(block[i * 4]) << 24) |
               (uint32_t(block[i * 4 + 1]) << 16) |
               (uint32_t(block[i * 4 + 2]) << 8) |
               uint32_t(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kRoundK[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
    state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
}

void Sha256::update(const uint8_t* data, size_t len) {
    bit_len_ += uint64_t(len) * 8;
    size_t i = 0;
    if (buffer_len_ > 0) {
        size_t take = std::min(len, 64 - buffer_len_);
        std::memcpy(buffer_ + buffer_len_, data, take);
        buffer_len_ += take;
        i += take;
        if (buffer_len_ == 64) {
            transform(buffer_);
            buffer_len_ = 0;
        }
    }
    while (i + 64 <= len) {
        transform(data + i);
        i += 64;
    }
    if (i < len) {
        buffer_len_ = len - i;
        std::memcpy(buffer_, data + i, buffer_len_);
    }
}

void Sha256::update(std::string_view sv) {
    update(reinterpret_cast<const uint8_t*>(sv.data()), sv.size());
}

std::array<uint8_t, 32> Sha256::finalize() {
    uint8_t pad[64];
    std::memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;

    size_t pad_len = (buffer_len_ < 56) ? (56 - buffer_len_) : (120 - buffer_len_);
    uint64_t total_bits = bit_len_;
    update(pad, pad_len);

    uint8_t len_bytes[8];
    for (int i = 0; i < 8; ++i) {
        len_bytes[i] = static_cast<uint8_t>((total_bits >> (56 - i * 8)) & 0xff);
    }
    update(len_bytes, 8);

    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((state_[i] >> 24) & 0xff);
        out[i * 4 + 1] = static_cast<uint8_t>((state_[i] >> 16) & 0xff);
        out[i * 4 + 2] = static_cast<uint8_t>((state_[i] >> 8) & 0xff);
        out[i * 4 + 3] = static_cast<uint8_t>(state_[i] & 0xff);
    }
    return out;
}

std::array<uint8_t, 32> Sha256::hash(const uint8_t* data, size_t len) {
    Sha256 ctx;
    ctx.update(data, len);
    return ctx.finalize();
}

std::string Sha256::to_hex(const std::array<uint8_t, 32>& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64, '0');
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0xf];
        out[i * 2 + 1] = kHex[digest[i] & 0xf];
    }
    return out;
}

std::string Sha256::hex(const uint8_t* data, size_t len) {
    return to_hex(hash(data, len));
}

std::string Sha256::hex(std::string_view sv) {
    return hex(reinterpret_cast<const uint8_t*>(sv.data()), sv.size());
}

std::string Sha256::hex(const std::vector<uint8_t>& bytes) {
    return hex(bytes.data(), bytes.size());
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = uint32_t(data[i]) << 16;
        if (i + 1 < len) v |= uint32_t(data[i + 1]) << 8;
        if (i + 2 < len) v |= uint32_t(data[i + 2]);
        out.push_back(kB64[(v >> 18) & 0x3f]);
        out.push_back(kB64[(v >> 12) & 0x3f]);
        out.push_back((i + 1 < len) ? kB64[(v >> 6) & 0x3f] : '=');
        out.push_back((i + 2 < len) ? kB64[v & 0x3f] : '=');
    }
    return out;
}

std::vector<uint8_t> base64_decode(std::string_view input, bool* ok) {
    static constexpr auto make_table = []() {
        std::array<int8_t, 256> t{};
        for (auto& x : t) x = -1;
        for (int i = 'A'; i <= 'Z'; ++i) t[i] = int8_t(i - 'A');
        for (int i = 'a'; i <= 'z'; ++i) t[i] = int8_t(26 + i - 'a');
        for (int i = '0'; i <= '9'; ++i) t[i] = int8_t(52 + i - '0');
        t[int('+')] = 62;
        t[int('/')] = 63;
        return t;
    };
    static constexpr auto kTable = make_table();

    std::vector<uint8_t> out;
    uint32_t buf = 0;
    int bits = 0;
    for (char c : input) {
        if (c == '=') break;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        int8_t val = kTable[static_cast<uint8_t>(c)];
        if (val < 0) {
            if (ok) *ok = false;
            return {};
        }
        buf = (buf << 6) | uint32_t(val);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buf >> bits) & 0xff));
        }
    }
    if (ok) *ok = true;
    return out;
}

}  // namespace folio
