#include "folio/crypto.hpp"
#include "folio/json.hpp"
#include "folio/sha256.hpp"

#include "monocypher-ed25519.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/random.h>

namespace folio {

namespace {

bool fill_random_bytes(uint8_t* dst, size_t len) {
    size_t filled = 0;
    while (filled < len) {
        ssize_t n = ::getrandom(dst + filled, len - filled, 0);
        if (n <= 0) {
            // Fallback to /dev/urandom
            std::ifstream ur("/dev/urandom", std::ios::binary);
            if (!ur) return false;
            ur.read(reinterpret_cast<char*>(dst + filled), static_cast<std::streamsize>(len - filled));
            return ur.gcount() == static_cast<std::streamsize>(len - filled);
        }
        filled += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

Ed25519KeyPair::~Ed25519KeyPair() {
    crypto_wipe(secret_key.data(), secret_key.size());
}

Result<Ed25519KeyPair> Ed25519KeyPair::generate() {
    std::array<uint8_t, 32> seed{};
    if (!fill_random_bytes(seed.data(), seed.size())) {
        return Result<Ed25519KeyPair>::failure("CRYPTO_RNG", "Failed to read OS CSPRNG");
    }
    return Result<Ed25519KeyPair>::success(from_seed(seed));
}

Ed25519KeyPair Ed25519KeyPair::from_seed(const std::array<uint8_t, 32>& seed) {
    Ed25519KeyPair kp;
    std::array<uint8_t, 32> seed_copy = seed;
    crypto_ed25519_key_pair(kp.secret_key.data(), kp.public_key.data(), seed_copy.data());
    crypto_wipe(seed_copy.data(), seed_copy.size());
    return kp;
}

std::string Ed25519KeyPair::public_key_base64() const {
    return base64_encode(public_key.data(), public_key.size());
}

std::string Ed25519KeyPair::secret_key_base64() const {
    return base64_encode(secret_key.data(), secret_key.size());
}

Status Ed25519KeyPair::save_secret_key_file(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to write secret key: " + path);
    ofs << secret_key_base64() << "\n";
    return ofs ? Status::success() : Status::failure("IO_WRITE", "Failed to flush secret key");
}

Status Ed25519KeyPair::save_public_key_file(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to write public key: " + path);
    ofs << public_key_base64() << "\n";
    return ofs ? Status::success() : Status::failure("IO_WRITE", "Failed to flush public key");
}

Result<Ed25519KeyPair> Ed25519KeyPair::load_secret_key_file(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return Result<Ed25519KeyPair>::failure("IO_READ", "Failed to open secret key: " + path);
    std::string line;
    std::getline(ifs, line);
    bool ok = false;
    auto bytes = base64_decode(line, &ok);
    if (!ok || (bytes.size() != 64 && bytes.size() != 32)) {
        return Result<Ed25519KeyPair>::failure("CRYPTO_KEY", "Invalid Ed25519 secret key format");
    }
    if (bytes.size() == 32) {
        std::array<uint8_t, 32> seed{};
        std::memcpy(seed.data(), bytes.data(), 32);
        crypto_wipe(bytes.data(), bytes.size());
        return Result<Ed25519KeyPair>::success(from_seed(seed));
    }
    Ed25519KeyPair kp;
    std::memcpy(kp.secret_key.data(), bytes.data(), 64);
    std::memcpy(kp.public_key.data(), bytes.data() + 32, 32);
    crypto_wipe(bytes.data(), bytes.size());
    return Result<Ed25519KeyPair>::success(std::move(kp));
}

Result<std::vector<uint8_t>> Ed25519Signer::sign(const uint8_t* msg, size_t len) const {
    std::vector<uint8_t> sig(64);
    crypto_ed25519_sign(sig.data(), kp_.secret_key.data(), msg, len);
    return Result<std::vector<uint8_t>>::success(std::move(sig));
}

bool Ed25519Verifier::verify(std::string_view alg,
                             const std::vector<uint8_t>& public_key,
                             const std::vector<uint8_t>& signature,
                             const uint8_t* msg,
                             size_t len) const {
    if (alg != "ed25519" || public_key.size() != 32 || signature.size() != 64) {
        return false;
    }
    return crypto_ed25519_check(signature.data(), public_key.data(), msg, len) == 0;
}

Result<SignatureRecord> SignatureRecord::parse_json(std::string_view json_text) {
    auto j = JsonValue::parse(json_text);
    if (!j || !j.value().is_object()) {
        return Result<SignatureRecord>::failure("SIG_JSON", "Malformed signature JSON");
    }
    SignatureRecord r;
    auto req = [&](const char* k, std::string& dst) -> bool {
        const auto* v = j.value().get(k);
        if (!v || !v->is_string() || v->as_string().empty()) return false;
        dst = v->as_string();
        return true;
    };
    if (!req("alg", r.alg) || !req("created", r.created) ||
        !req("integrity_sha256", r.integrity_sha256) ||
        !req("public_key", r.public_key_b64) ||
        !req("signature", r.signature_b64) ||
        !req("signer", r.signer)) {
        return Result<SignatureRecord>::failure("SIG_FIELD", "Missing required field in signature JSON");
    }
    return Result<SignatureRecord>::success(std::move(r));
}

std::string SignatureRecord::to_canonical_json() const {
    JsonValue::Object o;
    o["alg"] = alg;
    o["created"] = created;
    o["integrity_sha256"] = integrity_sha256;
    o["public_key"] = public_key_b64;
    o["signature"] = signature_b64;
    o["signer"] = signer;
    return JsonValue(std::move(o)).dump_canonical();
}

}  // namespace folio
