/*
 * hw_wasm_x509.h - freestanding ASN.1/DER X.509v3 parser and WebPKI chain validator.
 *
 * Enforces:
 *   - Strict DER structure & v3 extension checks (rejects unknown critical extensions)
 *   - BasicConstraints (cA, pathLenConstraint)
 *   - KeyUsage (keyCertSign for CAs; digitalSignature checked via TLS CertificateVerify / caller policy)
 *   - ExtendedKeyUsage (id-kp-serverAuth required when EKU present)
 *   - SubjectAltName (DNS exact + single-label wildcard + IPv4/IPv6; rejects CN-only fallback)
 *   - NameConstraints (permittedSubtrees / excludedSubtrees for DNS and IPv4/IPv6)
 *   - Validity window (notBefore <= now_ms <= notAfter; rejects now_ms == 0 when unpinned)
 *   - Issuer/Subject chaining & cryptographic signature verification via hw_wasm_sig.c
 *   - Built-in CA trust store lookup via hw_wasm_roots.c
 *   - Raw SPKI extraction & SHA-256 SPKI pin helper
 */
#ifndef HW_WASM_X509_H
#define HW_WASM_X509_H

#include "hw_wasm_sig.h"

#include <stddef.h>
#include <stdint.h>

enum {
	HW_X509_OK = 0,
	HW_X509_ERR_PARSE = -1,
	HW_X509_ERR_TIME_UNSET = -2,
	HW_X509_ERR_EXPIRED = -3,
	HW_X509_ERR_NOT_YET_VALID = -4,
	HW_X509_ERR_HOSTNAME = -5,
	HW_X509_ERR_NO_SAN = -6,
	HW_X509_ERR_BAD_SIG = -7,
	HW_X509_ERR_UNTRUSTED = -8,
	HW_X509_ERR_NOT_CA = -9,
	HW_X509_ERR_PATHLEN = -10,
	HW_X509_ERR_NAME_CONSTRAINT = -11,
	HW_X509_ERR_KEY_USAGE = -12,
	HW_X509_ERR_EKU = -13,
	HW_X509_ERR_CRITICAL_EXT = -14,
	HW_X509_ERR_UNSUPPORTED = -15,
	HW_X509_ERR_CHAIN_DEPTH = -16,
	HW_X509_ERR_PIN_MISMATCH = -17,
};

enum {
	HW_X509_KU_DIGITAL_SIGNATURE = 1u << 0,
	HW_X509_KU_KEY_ENCIPHERMENT = 1u << 2,
	HW_X509_KU_KEY_CERT_SIGN = 1u << 5,
	HW_X509_KU_CRL_SIGN = 1u << 6,
};

typedef struct hw_x509_cert {
	const uint8_t *der;
	size_t der_len;
	const uint8_t *tbs;
	size_t tbs_len;
	uint8_t version; // 0 = v1, 1 = v2, 2 = v3
	hw_sig_x509_alg sig_alg;
	const uint8_t *sig_val;
	size_t sig_val_len;

	const uint8_t *issuer_der;
	size_t issuer_der_len;
	uint8_t issuer_sha256[32];

	const uint8_t *subject_der;
	size_t subject_der_len;
	uint8_t subject_sha256[32];

	uint64_t not_before_ms;
	uint64_t not_after_ms;

	const uint8_t *spki_der;
	size_t spki_der_len;
	hw_sig_pubkey pubkey;

	// Extensions
	int has_basic_constraints;
	int is_ca;
	int has_pathlen;
	uint32_t pathlen;

	int has_key_usage;
	uint32_t key_usage;

	int has_eku;
	int eku_server_auth;

	int has_san;
	const uint8_t *san_val;
	size_t san_val_len;

	int has_name_constraints;
	const uint8_t *nc_permitted;
	size_t nc_permitted_len;
	const uint8_t *nc_excluded;
	size_t nc_excluded_len;
} hw_x509_cert;

// Parses a single DER-encoded X.509 certificate into out (zero heap allocations).
int hw_x509_parse(const uint8_t *der, size_t der_len, hw_x509_cert *out);

// Extracts raw SubjectPublicKeyInfo TLV bytes from a DER certificate.
int hw_x509_extract_spki(const uint8_t *der, size_t der_len, const uint8_t **spki_out, size_t *spki_len_out);

// Computes SHA-256(SubjectPublicKeyInfo) for SPKI pinning (hw_tls_set_spki_pin).
int hw_x509_spki_sha256(const uint8_t *der, size_t der_len, uint8_t out32[32]);

// Matches host (DNS name, IPv4 literal, or IPv6 literal) against a parsed leaf cert's SAN.
// Rejects CN-only fallback per WebPKI / RFC 6125.
int hw_x509_check_hostname(const hw_x509_cert *leaf, const char *host, size_t host_len);

// Validates a DER certificate chain [leaf, intermediate_1, ..., optional_root] against the
// built-in WebPKI CA trust store (hw_wasm_roots.c), checking time, SAN, BasicConstraints,
// pathLenConstraint, KeyUsage, EKU, NameConstraints, and all signatures.
// Rejects with HW_X509_ERR_TIME_UNSET if now_ms == 0.
int hw_x509_verify_chain(const uint8_t *const *certs, const size_t *cert_lens, size_t num_certs,
                         const char *host, size_t host_len, uint64_t now_ms, hw_sig_pubkey *leaf_pk_out);

// Same as hw_x509_verify_chain, but validates against a caller-supplied list of trust anchors
// (DER certificates) instead of hw_wasm_roots.c. Useful for tests and custom enterprise roots.
int hw_x509_verify_chain_with_roots(const uint8_t *const *certs, const size_t *cert_lens, size_t num_certs,
                                    const uint8_t *const *roots, const size_t *root_lens, size_t num_roots,
                                    const char *host, size_t host_len, uint64_t now_ms, hw_sig_pubkey *leaf_pk_out);

// Returns a short static ASCII error message for a HW_X509_* code.
const char *hw_x509_strerror(int err);

#endif
