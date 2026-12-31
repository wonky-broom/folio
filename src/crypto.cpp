// SPDX-License-Identifier: Apache-2.0
#include "folio/crypto.hpp"
#include "folio/json.hpp"
#include "folio/sha256.hpp"

#include "monocypher-ed25519.h"
#include "uECC.h"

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
    if (const auto* cc = j.value().get("cert_chain"); cc && cc->is_array()) {
        for (const auto& c : cc->as_array()) {
            if (c.is_string() && !c.as_string().empty()) r.cert_chain_b64.push_back(c.as_string());
        }
    }
    if (const auto* ts = j.value().get("timestamp_token"); ts && ts->is_string() && !ts->as_string().empty()) {
        r.timestamp_token_b64 = ts->as_string();
    }
    if (const auto* rv = j.value().get("revocation_data"); rv && rv->is_string() && !rv->as_string().empty()) {
        r.revocation_data_b64 = rv->as_string();
    }
    if (const auto* sc = j.value().get("scope"); sc && sc->is_object()) {
        if (const auto* pgs = sc->get("pages"); pgs && pgs->is_array()) {
            for (const auto& p : pgs->as_array()) {
                if (p.is_number() && p.as_int() >= 1) r.scope_pages.push_back(p.as_int());
            }
        }
    }
    if (const auto* fid = j.value().get("field_id"); fid && fid->is_string() && !fid->as_string().empty()) {
        r.field_id = fid->as_string();
    }
    if (const auto* asig = j.value().get("appearance_sig"); asig && asig->is_string() && !asig->as_string().empty()) {
        r.appearance_sig_b64 = asig->as_string();
    }
    if (const auto* ink_v = j.value().get("ink"); ink_v && ink_v->is_array()) {
        for (const auto& stroke_v : ink_v->as_array()) {
            if (!stroke_v.is_array()) continue;
            std::vector<std::array<double, 2>> stroke;
            for (const auto& pt_v : stroke_v.as_array()) {
                if (pt_v.is_array() && pt_v.as_array().size() == 2 &&
                    pt_v.as_array()[0].is_number() && pt_v.as_array()[1].is_number()) {
                    stroke.push_back({pt_v.as_array()[0].as_number(), pt_v.as_array()[1].as_number()});
                }
            }
            if (!stroke.empty()) r.ink.push_back(std::move(stroke));
        }
    }
    if (const auto* wof = j.value().get("witness_of"); wof && wof->is_array()) {
        for (const auto& h : wof->as_array()) {
            if (h.is_string() && !h.as_string().empty()) r.witness_of.push_back(h.as_string());
        }
    }
    if (const auto* ad = j.value().get("authenticator_data"); ad && ad->is_string() && !ad->as_string().empty()) {
        r.authenticator_data_b64 = ad->as_string();
    }
    if (const auto* cd = j.value().get("client_data_json"); cd && cd->is_string() && !cd->as_string().empty()) {
        r.client_data_json_b64 = cd->as_string();
    }
    if (const auto* ci = j.value().get("credential_id"); ci && ci->is_string() && !ci->as_string().empty()) {
        r.credential_id_b64 = ci->as_string();
    }
    return Result<SignatureRecord>::success(std::move(r));
}

std::string SignatureRecord::appearance_canonical_json() const {
    JsonValue::Object o;
    if (field_id && !field_id->empty()) o["field_id"] = *field_id;
    if (!ink.empty() || (field_id && !field_id->empty())) {
        JsonValue::Array ink_arr;
        for (const auto& stroke : ink) {
            JsonValue::Array s_arr;
            for (const auto& pt : stroke) {
                JsonValue::Array xy;
                xy.emplace_back(pt[0]);
                xy.emplace_back(pt[1]);
                s_arr.emplace_back(std::move(xy));
            }
            ink_arr.emplace_back(std::move(s_arr));
        }
        o["ink"] = std::move(ink_arr);
    }
    o["integrity_sha256"] = integrity_sha256;
    if (!witness_of.empty()) {
        JsonValue::Array w_arr;
        for (const auto& h : witness_of) w_arr.emplace_back(h);
        o["witness_of"] = std::move(w_arr);
    }
    return JsonValue(std::move(o)).dump_canonical();
}

std::string SignatureRecord::to_canonical_json() const {
    JsonValue::Object o;
    o["alg"] = alg;
    if (appearance_sig_b64 && !appearance_sig_b64->empty()) {
        o["appearance_sig"] = *appearance_sig_b64;
    }
    if (authenticator_data_b64 && !authenticator_data_b64->empty()) {
        o["authenticator_data"] = *authenticator_data_b64;
    }
    if (client_data_json_b64 && !client_data_json_b64->empty()) {
        o["client_data_json"] = *client_data_json_b64;
    }
    if (credential_id_b64 && !credential_id_b64->empty()) {
        o["credential_id"] = *credential_id_b64;
    }
    if (!cert_chain_b64.empty()) {
        JsonValue::Array arr;
        for (const auto& c : cert_chain_b64) arr.emplace_back(c);
        o["cert_chain"] = std::move(arr);
    }
    o["created"] = created;
    if (field_id && !field_id->empty()) {
        o["field_id"] = *field_id;
    }
    if (!ink.empty()) {
        JsonValue::Array ink_arr;
        for (const auto& stroke : ink) {
            JsonValue::Array s_arr;
            for (const auto& pt : stroke) {
                JsonValue::Array xy;
                xy.emplace_back(pt[0]);
                xy.emplace_back(pt[1]);
                s_arr.emplace_back(std::move(xy));
            }
            ink_arr.emplace_back(std::move(s_arr));
        }
        o["ink"] = std::move(ink_arr);
    }
    o["integrity_sha256"] = integrity_sha256;
    o["public_key"] = public_key_b64;
    if (revocation_data_b64 && !revocation_data_b64->empty()) {
        o["revocation_data"] = *revocation_data_b64;
    }
    if (!scope_pages.empty()) {
        JsonValue::Object sc;
        JsonValue::Array arr;
        for (int p : scope_pages) arr.emplace_back(p);
        sc["pages"] = std::move(arr);
        o["scope"] = std::move(sc);
    } else {
        o["scope"] = std::string("document");
    }
    o["signature"] = signature_b64;
    o["signer"] = signer;
    if (timestamp_token_b64 && !timestamp_token_b64->empty()) {
        o["timestamp_token"] = *timestamp_token_b64;
    }
    if (!witness_of.empty()) {
        JsonValue::Array w_arr;
        for (const auto& h : witness_of) w_arr.emplace_back(h);
        o["witness_of"] = std::move(w_arr);
    }
    return JsonValue(std::move(o)).dump_canonical();
}

namespace {

std::vector<uint8_t> base64url_decode(std::string_view in, bool* ok) {
    std::string std_b64;
    std_b64.reserve(in.size() + 4);
    for (char c : in) {
        if (c == '-') std_b64.push_back('+');
        else if (c == '_') std_b64.push_back('/');
        else std_b64.push_back(c);
    }
    while (std_b64.size() % 4 != 0) std_b64.push_back('=');
    return base64_decode(std_b64, ok);
}

bool parse_der_ecdsa_sig_64(const std::vector<uint8_t>& der, uint8_t out64[64]) {
    // Strict ASN.1 DER SEQUENCE { INTEGER r, INTEGER s }
    if (der.size() < 8 || der[0] != 0x30) return false;
    size_t pos = 1;
    size_t seq_len = der[pos++];
    if (seq_len & 0x80u) return false;
    if (pos + seq_len != der.size()) return false;

    auto read_int32 = [&](uint8_t dst[32]) -> bool {
        if (pos + 2 > der.size() || der[pos++] != 0x02) return false;
        size_t len = der[pos++];
        if (len == 0 || pos + len > der.size()) return false;
        const uint8_t* p = der.data() + pos;
        pos += len;
        if (len > 1 && p[0] == 0x00) { ++p; --len; }
        if (len == 0 || len > 32) return false;
        std::memset(dst, 0, 32);
        std::memcpy(dst + (32 - len), p, len);
        return true;
    };
    return read_int32(out64) && read_int32(out64 + 32) && pos == der.size();
}

}  // namespace

bool verify_webauthn_es256(const SignatureRecord& rec,
                           const std::vector<uint8_t>& integrity_bytes,
                           std::string* err_out) {
    auto fail = [&](const std::string& msg) {
        if (err_out) *err_out = msg;
        return false;
    };
    if (rec.alg != "webauthn-es256") return fail("Not webauthn-es256");
    if (!rec.authenticator_data_b64 || !rec.client_data_json_b64) {
        return fail("Missing authenticator_data or client_data_json");
    }

    // 1. Canonical 91-byte DER SPKI for NIST P-256 (0x04 || X || Y)
    static constexpr uint8_t kP256SpkiPrefix[26] = {
        0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
        0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00
    };
    bool pk_ok = false, sig_ok = false, ad_ok = false, cd_ok = false;
    auto spki = base64_decode(rec.public_key_b64, &pk_ok);
    if (!pk_ok || spki.size() != 91 || std::memcmp(spki.data(), kP256SpkiPrefix, 26) != 0 || spki[26] != 0x04) {
        return fail("public_key must be canonical 91-byte DER SPKI for NIST P-256");
    }
    const uint8_t* pub_xy64 = spki.data() + 27;

    // 2. ASN.1 DER ECDSA signature -> 64-byte raw (r || s)
    auto der_sig = base64_decode(rec.signature_b64, &sig_ok);
    uint8_t raw_sig64[64]{};
    if (!sig_ok || !parse_der_ecdsa_sig_64(der_sig, raw_sig64)) {
        return fail("Malformed ASN.1 DER ECDSA signature");
    }

    // 3. WebAuthn authenticatorData (>= 37 bytes, UP flag 0x01 MUST be set)
    auto auth_data = base64_decode(*rec.authenticator_data_b64, &ad_ok);
    if (!ad_ok || auth_data.size() < 37 || (auth_data[32] & 0x01u) == 0) {
        return fail("Invalid authenticator_data or UP flag unset");
    }

    // 4. WebAuthn clientDataJSON: type == "webauthn.get" & challenge matches expected 32B digest
    auto cd_bytes = base64_decode(*rec.client_data_json_b64, &cd_ok);
    if (!cd_ok || cd_bytes.empty()) return fail("Invalid client_data_json base64");
    auto cd_json = JsonValue::parse(std::string_view(reinterpret_cast<const char*>(cd_bytes.data()), cd_bytes.size()));
    if (!cd_json || !cd_json.value().is_object()) return fail("Malformed clientDataJSON");
    const auto* cd_type = cd_json.value().get("type");
    const auto* cd_chal = cd_json.value().get("challenge");
    if (!cd_type || !cd_type->is_string() || cd_type->as_string() != "webauthn.get" ||
        !cd_chal || !cd_chal->is_string()) {
        return fail("clientDataJSON missing type='webauthn.get' or challenge");
    }
    bool chal_ok = false;
    auto chal_bytes = base64url_decode(cd_chal->as_string(), &chal_ok);
    if (!chal_ok || chal_bytes.size() != 32) return fail("Invalid WebAuthn challenge length");

    bool has_ext = rec.field_id.has_value() || !rec.ink.empty() || !rec.witness_of.empty();
    std::array<uint8_t, 32> expected_chal{};
    if (has_ext) {
        std::string app_jcs = rec.appearance_canonical_json();
        expected_chal = Sha256::hash(reinterpret_cast<const uint8_t*>(app_jcs.data()), app_jcs.size());
    } else {
        expected_chal = Sha256::hash(integrity_bytes.data(), integrity_bytes.size());
    }
    if (std::memcmp(chal_bytes.data(), expected_chal.data(), 32) != 0) {
        return fail("WebAuthn challenge does not match expected document/appearance digest");
    }

    // 5. Verify ECDSA P-256 over SHA-256(authenticator_data || SHA-256(client_data_json))
    auto cd_hash = Sha256::hash(cd_bytes.data(), cd_bytes.size());
    Sha256 h;
    h.update(auth_data.data(), auth_data.size());
    h.update(cd_hash.data(), cd_hash.size());
    auto msg_digest = h.finalize();

    if (uECC_verify(pub_xy64, msg_digest.data(), 32, raw_sig64, uECC_secp256r1()) != 1) {
        return fail("ECDSA P-256 signature verification failed");
    }
    return true;
}

namespace {

constexpr size_t kEncHeaderLen = 8 + 1 + 4 + 4 + 16 + 24;  // 57 bytes AAD
constexpr size_t kEncMacLen = 16;

void write_le32(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xff);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xff);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xff);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xff);
}

uint32_t read_le32(const uint8_t* src) {
    return uint32_t(src[0]) | (uint32_t(src[1]) << 8) |
           (uint32_t(src[2]) << 16) | (uint32_t(src[3]) << 24);
}

}  // namespace

Result<std::vector<uint8_t>> encrypt_folio_bytes(const uint8_t* plain,
                                                 size_t len,
                                                 std::string_view passphrase,
                                                 uint32_t argon2_kib,
                                                 uint32_t argon2_passes) {
    if (passphrase.empty()) {
        return Result<std::vector<uint8_t>>::failure("ENC_PASS", "Passphrase must not be empty");
    }
    if (argon2_kib < 64) argon2_kib = 64;
    if (argon2_passes < 1) argon2_passes = 1;

    uint8_t salt[16]{};
    uint8_t nonce[24]{};
    if (!fill_random_bytes(salt, sizeof(salt)) || !fill_random_bytes(nonce, sizeof(nonce))) {
        return Result<std::vector<uint8_t>>::failure("CRYPTO_RNG", "Failed to generate salt/nonce");
    }

    uint8_t key[32]{};
    std::vector<uint8_t> work_area(size_t(argon2_kib) * 1024);
    crypto_argon2_config cfg{CRYPTO_ARGON2_ID, argon2_kib, argon2_passes, 1};
    crypto_argon2_inputs inp{
        reinterpret_cast<const uint8_t*>(passphrase.data()), salt,
        static_cast<uint32_t>(passphrase.size()), sizeof(salt)
    };
    crypto_argon2(key, sizeof(key), work_area.data(), cfg, inp, crypto_argon2_no_extras);
    crypto_wipe(work_area.data(), work_area.size());

    std::vector<uint8_t> out(kEncHeaderLen + kEncMacLen + len);
    std::memcpy(out.data(), "FOLIOENC", 8);
    out[8] = 1;
    write_le32(out.data() + 9, argon2_kib);
    write_le32(out.data() + 13, argon2_passes);
    std::memcpy(out.data() + 17, salt, 16);
    std::memcpy(out.data() + 33, nonce, 24);

    crypto_aead_lock(out.data() + kEncHeaderLen + kEncMacLen,
                     out.data() + kEncHeaderLen,
                     key, nonce,
                     out.data(), kEncHeaderLen,
                     plain, len);
    crypto_wipe(key, sizeof(key));
    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> decrypt_folio_bytes(const uint8_t* enc,
                                                 size_t len,
                                                 std::string_view passphrase) {
    if (len < kEncHeaderLen + kEncMacLen || std::memcmp(enc, "FOLIOENC", 8) != 0) {
        return Result<std::vector<uint8_t>>::failure("ENC_HEADER", "Not a valid .folio.enc envelope");
    }
    if (enc[8] != 1) {
        return Result<std::vector<uint8_t>>::failure("ENC_VERSION", "Unsupported .folio.enc version");
    }
    uint32_t nb_blocks = read_le32(enc + 9);
    uint32_t nb_passes = read_le32(enc + 13);
    if (nb_blocks < 8 || nb_blocks > 1048576 || nb_passes < 1 || nb_passes > 100) {
        return Result<std::vector<uint8_t>>::failure("ENC_PARAMS", "Argon2id parameters out of safe bounds");
    }
    const uint8_t* salt = enc + 17;
    const uint8_t* nonce = enc + 33;
    const uint8_t* mac = enc + kEncHeaderLen;
    const uint8_t* ct = enc + kEncHeaderLen + kEncMacLen;
    size_t ct_len = len - (kEncHeaderLen + kEncMacLen);

    uint8_t key[32]{};
    std::vector<uint8_t> work_area(size_t(nb_blocks) * 1024);
    crypto_argon2_config cfg{CRYPTO_ARGON2_ID, nb_blocks, nb_passes, 1};
    crypto_argon2_inputs inp{
        reinterpret_cast<const uint8_t*>(passphrase.data()), salt,
        static_cast<uint32_t>(passphrase.size()), 16
    };
    crypto_argon2(key, sizeof(key), work_area.data(), cfg, inp, crypto_argon2_no_extras);
    crypto_wipe(work_area.data(), work_area.size());

    std::vector<uint8_t> plain(ct_len);
    int rc = crypto_aead_unlock(plain.data(), mac, key, nonce, enc, kEncHeaderLen, ct, ct_len);
    crypto_wipe(key, sizeof(key));
    if (rc != 0) {
        crypto_wipe(plain.data(), plain.size());
        return Result<std::vector<uint8_t>>::failure("ENC_AUTH", "Decryption failed (wrong passphrase or tampered ciphertext)");
    }
    return Result<std::vector<uint8_t>>::success(std::move(plain));
}

Status encrypt_folio_file(const std::string& in_path,
                          const std::string& out_path,
                          std::string_view passphrase,
                          uint32_t argon2_kib,
                          uint32_t argon2_passes) {
    std::ifstream ifs(in_path, std::ios::binary | std::ios::ate);
    if (!ifs) return Status::failure("IO_READ", "Failed to open: " + in_path);
    auto sz = ifs.tellg();
    std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
    ifs.seekg(0);
    if (!buf.empty() && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return Status::failure("IO_READ", "Failed to read: " + in_path);
    }
    auto enc = encrypt_folio_bytes(buf.data(), buf.size(), passphrase, argon2_kib, argon2_passes);
    if (!enc) return Status::failure(enc.error().code, enc.error().message);
    std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to open: " + out_path);
    ofs.write(reinterpret_cast<const char*>(enc.value().data()), static_cast<std::streamsize>(enc.value().size()));
    return ofs ? Status::success() : Status::failure("IO_WRITE", "Failed to write: " + out_path);
}

Status decrypt_folio_file(const std::string& in_path,
                          const std::string& out_path,
                          std::string_view passphrase) {
    std::ifstream ifs(in_path, std::ios::binary | std::ios::ate);
    if (!ifs) return Status::failure("IO_READ", "Failed to open: " + in_path);
    auto sz = ifs.tellg();
    std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
    ifs.seekg(0);
    if (!buf.empty() && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return Status::failure("IO_READ", "Failed to read: " + in_path);
    }
    auto dec = decrypt_folio_bytes(buf.data(), buf.size(), passphrase);
    if (!dec) return Status::failure(dec.error().code, dec.error().message);
    std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Status::failure("IO_WRITE", "Failed to open: " + out_path);
    ofs.write(reinterpret_cast<const char*>(dec.value().data()), static_cast<std::streamsize>(dec.value().size()));
    return ofs ? Status::success() : Status::failure("IO_WRITE", "Failed to write: " + out_path);
}

}  // namespace folio
