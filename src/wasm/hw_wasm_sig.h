/*
 * hw_wasm_sig.h - freestanding signature verification and SHA-256/384/512 for holywisp-client.wasm.
 *
 * Supports:
 *   - ECDSA P-256 & P-384 (SHA-256 / SHA-384 / SHA-512)
 *   - RSA-PSS (SHA-256 / SHA-384 / SHA-512, arbitrary saltLen, up to 4096-bit)
 *   - RSA-PKCS1-v1_5 (SHA-256 / SHA-384 / SHA-512, up to 4096-bit)
 *   - Ed25519 (RFC 8032 strict canonical verification)
 */
#ifndef HW_WASM_SIG_H
#define HW_WASM_SIG_H

#include <stddef.h>
#include <stdint.h>

enum {
	HW_SIG_KEY_RSA = 1,
	HW_SIG_KEY_EC_P256 = 2,
	HW_SIG_KEY_EC_P384 = 3,
	HW_SIG_KEY_EC_P521 = 4,
	HW_SIG_KEY_ED25519 = 5,
};

enum {
	HW_SIG_HASH_SHA256 = 1,
	HW_SIG_HASH_SHA384 = 2,
	HW_SIG_HASH_SHA512 = 3,
};

enum {
	HW_SIG_ALG_RSA_PKCS1 = 1,
	HW_SIG_ALG_RSA_PSS = 2,
	HW_SIG_ALG_ECDSA = 3,
	HW_SIG_ALG_ED25519 = 4,
};

enum {
	HW_SIG_OK = 0,
	HW_SIG_ERR_INVALID = -1,
	HW_SIG_ERR_BAD_SIG = -2,
	HW_SIG_ERR_UNSUPPORTED = -3,
	HW_SIG_ERR_KEY_SIZE = -4,
};

// TLS 1.3 / TLS 1.2 SignatureScheme values (RFC 8446 4.2.3).
enum {
	HW_SIG_SCHEME_RSA_PKCS1_SHA256 = 0x0401,
	HW_SIG_SCHEME_ECDSA_P256_SHA256 = 0x0403,
	HW_SIG_SCHEME_RSA_PKCS1_SHA384 = 0x0501,
	HW_SIG_SCHEME_ECDSA_P384_SHA384 = 0x0503,
	HW_SIG_SCHEME_RSA_PKCS1_SHA512 = 0x0601,
	HW_SIG_SCHEME_RSA_PSS_RSAE_SHA256 = 0x0804,
	HW_SIG_SCHEME_RSA_PSS_RSAE_SHA384 = 0x0805,
	HW_SIG_SCHEME_RSA_PSS_RSAE_SHA512 = 0x0806,
	HW_SIG_SCHEME_ED25519 = 0x0807,
	HW_SIG_SCHEME_RSA_PSS_PSS_SHA256 = 0x0809,
	HW_SIG_SCHEME_RSA_PSS_PSS_SHA384 = 0x080a,
	HW_SIG_SCHEME_RSA_PSS_PSS_SHA512 = 0x080b,
};

typedef struct hw_sig_pubkey {
	uint8_t key_type;   // HW_SIG_KEY_*
	uint8_t pss_only;   // 1 if SPKI OID is id-RSASSA-PSS
	const uint8_t *key; // RSA: big-endian n; EC: uncompressed point; Ed25519: 32-byte key
	size_t key_len;
	const uint8_t *e;   // RSA: big-endian public exponent (NULL for non-RSA)
	size_t e_len;
} hw_sig_pubkey;

typedef struct hw_sig_x509_alg {
	uint8_t kind;     // HW_SIG_ALG_*
	uint8_t hash_alg; // HW_SIG_HASH_* (0 for Ed25519)
	uint16_t salt_len; // RSA-PSS salt length in bytes (0xFFFF => match hash_len)
} hw_sig_x509_alg;

// Freestanding SHA-256 / SHA-384 / SHA-512 helpers (shared with hw_wasm_x509.c).
void hw_sig_sha256(const uint8_t *in, size_t len, uint8_t out[32]);
void hw_sig_sha384(const uint8_t *in, size_t len, uint8_t out[48]);
void hw_sig_sha512(const uint8_t *in, size_t len, uint8_t out[64]);
int hw_sig_hash(int hash_alg, const uint8_t *in, size_t len, uint8_t out[64], size_t *out_len);
size_t hw_sig_hash_len(int hash_alg);

// Low-level verification over a raw message (hashes internally according to alg/scheme).
int hw_sig_verify_x509(const hw_sig_x509_alg *alg, const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len,
                       const uint8_t *sig, size_t sig_len);

// Verifies a signature over a raw message using a TLS SignatureScheme (supports TLS 1.2 + 1.3 schemes).
int hw_sig_verify_scheme(uint16_t sig_scheme, const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len,
                         const uint8_t *sig, size_t sig_len);

// Verifies a TLS 1.3 server CertificateVerify signature over transcript_hash (RFC 8446 4.4.3).
// Rejects rsa_pkcs1_* schemes per RFC 8446 4.2.3.
int hw_sig_verify_tls13_cv(uint16_t sig_scheme, const hw_sig_pubkey *pk, const uint8_t *transcript_hash,
                           size_t hash_len, const uint8_t *sig, size_t sig_len);

// Verifies a TLS 1.3 CertificateVerify signature with explicit context string (server or client).
int hw_sig_verify_tls13_cv_ctx(uint16_t sig_scheme, const hw_sig_pubkey *pk, const char *context_str,
                               const uint8_t *transcript_hash, size_t hash_len, const uint8_t *sig, size_t sig_len);

// Direct digest-level helpers (useful for unit tests and TLS 1.2 ServerKeyExchange).
int hw_sig_rsa_modexp(const hw_sig_pubkey *pk, const uint8_t *sig, size_t sig_len, uint8_t *em_out,
                      size_t *mod_bits_out);
int hw_sig_verify_ecdsa_digest(uint8_t key_type, const hw_sig_pubkey *pk, const uint8_t *digest, size_t digest_len,
                               const uint8_t *der_sig, size_t der_sig_len);
int hw_sig_verify_rsa_pkcs1_digest(const hw_sig_pubkey *pk, int hash_alg, const uint8_t *digest, size_t digest_len,
                                   const uint8_t *sig, size_t sig_len);
int hw_sig_verify_rsa_pss_digest(const hw_sig_pubkey *pk, int hash_alg, size_t salt_len, const uint8_t *digest,
                                 size_t digest_len, const uint8_t *sig, size_t sig_len);
int hw_sig_verify_ed25519(const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len, const uint8_t *sig,
                          size_t sig_len);

#endif
