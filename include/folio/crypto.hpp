// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/types.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

struct Ed25519KeyPair {
    std::array<uint8_t, 64> secret_key{};
    std::array<uint8_t, 32> public_key{};

    ~Ed25519KeyPair();
    Ed25519KeyPair() = default;
    Ed25519KeyPair(const Ed25519KeyPair&) = default;
    Ed25519KeyPair& operator=(const Ed25519KeyPair&) = default;

    static Result<Ed25519KeyPair> generate();
    static Ed25519KeyPair from_seed(const std::array<uint8_t, 32>& seed);

    std::string public_key_base64() const;
    std::string secret_key_base64() const;

    Status save_secret_key_file(const std::string& path) const;
    Status save_public_key_file(const std::string& path) const;
    static Result<Ed25519KeyPair> load_secret_key_file(const std::string& path);
};

// Pluggable cryptographic signing interface (supports Ed25519 default, or custom HSM/ML-DSA backends)
class Signer {
public:
    virtual ~Signer() = default;
    virtual std::string algorithm() const = 0;
    virtual std::string public_key_base64() const = 0;
    virtual Result<std::vector<uint8_t>> sign(const uint8_t* msg, size_t len) const = 0;
};

class Verifier {
public:
    virtual ~Verifier() = default;
    virtual bool supports(std::string_view alg) const = 0;
    virtual bool verify(std::string_view alg,
                        const std::vector<uint8_t>& public_key,
                        const std::vector<uint8_t>& signature,
                        const uint8_t* msg,
                        size_t len) const = 0;
};

// Default audited Monocypher RFC 8032 Ed25519 Signer & Verifier
class Ed25519Signer final : public Signer {
public:
    explicit Ed25519Signer(Ed25519KeyPair kp) : kp_(std::move(kp)) {}
    std::string algorithm() const override { return "ed25519"; }
    std::string public_key_base64() const override { return kp_.public_key_base64(); }
    Result<std::vector<uint8_t>> sign(const uint8_t* msg, size_t len) const override;

private:
    Ed25519KeyPair kp_;
};

class Ed25519Verifier final : public Verifier {
public:
    bool supports(std::string_view alg) const override { return alg == "ed25519"; }
    bool verify(std::string_view alg,
                const std::vector<uint8_t>& public_key,
                const std::vector<uint8_t>& signature,
                const uint8_t* msg,
                size_t len) const override;
};

struct SignatureRecord {
    std::string alg;
    std::string created;
    std::string integrity_sha256;
    std::string public_key_b64;
    std::string signature_b64;
    std::string signer;
    std::vector<std::string> cert_chain_b64;         // Optional DER X.509 certificate chain (base64)
    std::optional<std::string> timestamp_token_b64;  // Optional RFC 3161 Time-Stamp Token (base64)
    std::optional<std::string> revocation_data_b64;  // Optional OCSP/CRL LTV snapshot (base64)
    std::vector<int> scope_pages;                    // Empty = "document"; non-empty = {"pages": [...]}
    // Optional cryptographically bound visual signature appearance & countersign attestation
    std::optional<std::string> field_id;
    std::vector<std::vector<std::array<double, 2>>> ink;  // Normalized [0.0..1.0] polylines inside bbox
    std::vector<std::string> witness_of;                  // Hex SHA-256 digests of attested signatures/*.sig.json
    std::optional<std::string> appearance_sig_b64;        // Signs appearance_canonical_json()
    // Optional W3C WebAuthn / Passkey fields (alg == "webauthn-es256")
    std::optional<std::string> authenticator_data_b64;
    std::optional<std::string> client_data_json_b64;
    std::optional<std::string> credential_id_b64;

    static constexpr size_t kMaxInkStrokes = 64;
    static constexpr size_t kMaxInkPoints = 4096;

    static Result<SignatureRecord> parse_json(std::string_view json_text);
    std::string appearance_canonical_json() const;
    std::string to_canonical_json() const;
};

// Offline W3C WebAuthn / Passkey ECDSA P-256 verification (Spec Section 11.2, via micro-ecc)
bool verify_webauthn_es256(const SignatureRecord& rec,
                           const std::vector<uint8_t>& integrity_bytes,
                           std::string* err_out = nullptr);

// Optional Confidentiality Wrapper (.folio.enc — Spec Section 11.3)
// Argon2id KDF + XChaCha20-Poly1305 AEAD via audited Monocypher 4.0.2.
// Envelope format: "FOLIOENC"(8) | ver=1(1) | nb_blocks(4 LE) | nb_passes(4 LE) | salt(16) | nonce(24) | mac(16) | ciphertext
Result<std::vector<uint8_t>> encrypt_folio_bytes(const uint8_t* plain,
                                                 size_t len,
                                                 std::string_view passphrase,
                                                 uint32_t argon2_kib = 65536,
                                                 uint32_t argon2_passes = 3);
Result<std::vector<uint8_t>> decrypt_folio_bytes(const uint8_t* enc,
                                                 size_t len,
                                                 std::string_view passphrase);

Status encrypt_folio_file(const std::string& in_path,
                          const std::string& out_path,
                          std::string_view passphrase,
                          uint32_t argon2_kib = 65536,
                          uint32_t argon2_passes = 3);
Status decrypt_folio_file(const std::string& in_path,
                          const std::string& out_path,
                          std::string_view passphrase);

}  // namespace folio
