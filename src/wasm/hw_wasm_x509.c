/*
 * hw_wasm_x509.c - freestanding ASN.1/DER X.509v3 parser and WebPKI chain validator.
 *
 * Pure ISO C11 (zero libc imports, zero heap allocation, zero platform #ifs).
 */
#include "hw_wasm_x509.h"

#include "hw_wasm_roots.h"

#define HW_X509_MAX_CHAIN 10u

// ===========================================================================
// Small freestanding helpers
// ===========================================================================

static void x509_zero(void *p, size_t n) {
	uint8_t *d = (uint8_t *)p;
	for (size_t i = 0; i < n; i++) d[i] = 0;
}

static int x509_eq(const uint8_t *a, const uint8_t *b, size_t n) {
	uint32_t diff = 0;
	for (size_t i = 0; i < n; i++) diff |= (uint32_t)(a[i] ^ b[i]);
	return diff == 0;
}

static int x509_oid_eq(const uint8_t *oid, size_t oid_len, const uint8_t *expected, size_t exp_len) {
	return oid_len == exp_len && x509_eq(oid, expected, exp_len);
}

static uint8_t x509_tolower(uint8_t c) {
	return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

static int x509_ascii_ieq(const uint8_t *a, const uint8_t *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (x509_tolower(a[i]) != x509_tolower(b[i])) return 0;
	}
	return 1;
}

// ===========================================================================
// Strict ASN.1 DER reader
// ===========================================================================

typedef struct der_tlv {
	uint8_t tag;
	const uint8_t *raw;
	size_t raw_len;
	const uint8_t *val;
	size_t val_len;
} der_tlv;

static int der_read(const uint8_t *buf, size_t len, size_t *pos, der_tlv *out) {
	if (*pos >= len) return -1;
	size_t start = *pos;
	uint8_t tag = buf[(*pos)++];
	// Reject high-tag-number form (unused in X.509 certificates).
	if ((tag & 0x1fu) == 0x1fu) return -1;
	if (*pos >= len) return -1;
	uint8_t lb = buf[(*pos)++];
	size_t vlen = 0;
	if (lb < 0x80u) {
		vlen = lb;
	} else {
		size_t n = (size_t)(lb & 0x7fu);
		// Reject indefinite length (0x80) and > 4 byte lengths.
		if (n == 0 || n > 4u || *pos + n > len) return -1;
		// Require minimal big-endian length encoding (no leading 0x00).
		if (buf[*pos] == 0x00u) return -1;
		for (size_t i = 0; i < n; i++) vlen = (vlen << 8) | (size_t)buf[(*pos)++];
		if (vlen < 0x80u) return -1;
	}
	if (vlen > len - *pos) return -1;
	out->tag = tag;
	out->raw = buf + start;
	out->val = buf + *pos;
	out->val_len = vlen;
	*pos += vlen;
	out->raw_len = *pos - start;
	return 0;
}

static int der_read_exact(const uint8_t *buf, size_t len, uint8_t expected_tag, der_tlv *out) {
	size_t pos = 0;
	if (der_read(buf, len, &pos, out) != 0) return -1;
	if (out->tag != expected_tag || pos != len) return -1;
	return 0;
}

static int der_parse_uint(const der_tlv *t, uint32_t *out) {
	if (t->tag != 0x02u || t->val_len == 0) return -1;
	if (t->val[0] & 0x80u) return -1; // negative
	if (t->val_len > 1u && t->val[0] == 0x00u && (t->val[1] & 0x80u) == 0) return -1;
	const uint8_t *p = t->val;
	size_t n = t->val_len;
	if (p[0] == 0x00u) {
		p++;
		n--;
	}
	if (n > 4u) return -1;
	uint32_t v = 0;
	for (size_t i = 0; i < n; i++) v = (v << 8) | (uint32_t)p[i];
	*out = v;
	return 0;
}

static int der_parse_bool(const der_tlv *t, int *out) {
	if (t->tag != 0x01u || t->val_len != 1u) return -1;
	if (t->val[0] == 0x00u) {
		*out = 0;
		return 0;
	}
	if (t->val[0] == 0xffu) {
		*out = 1;
		return 0;
	}
	return -1; // non-DER BOOLEAN
}

// ===========================================================================
// Known OIDs
// ===========================================================================

// Hash OIDs
static const uint8_t oid_sha256[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
static const uint8_t oid_sha384[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02};
static const uint8_t oid_sha512[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03};

// Public key OIDs
static const uint8_t oid_rsa_enc[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
static const uint8_t oid_rsassa_pss[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};
static const uint8_t oid_ec_pub[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
static const uint8_t oid_secp256r1[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
static const uint8_t oid_secp384r1[] = {0x2b, 0x81, 0x04, 0x00, 0x22};
static const uint8_t oid_secp521r1[] = {0x2b, 0x81, 0x04, 0x00, 0x23};
static const uint8_t oid_ed25519[] = {0x2b, 0x65, 0x70};

// Signature algorithm OIDs
static const uint8_t oid_sha256_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};
static const uint8_t oid_sha384_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0c};
static const uint8_t oid_sha512_rsa[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d};
static const uint8_t oid_ecdsa_sha256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
static const uint8_t oid_ecdsa_sha384[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x03};
static const uint8_t oid_ecdsa_sha512[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x04};
static const uint8_t oid_mgf1[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x08};

// Extension OIDs (id-ce = 2.5.29.*)
static const uint8_t oid_ext_key_usage[] = {0x55, 0x1d, 0x0f};        // 2.5.29.15
static const uint8_t oid_ext_san[] = {0x55, 0x1d, 0x11};              // 2.5.29.17
static const uint8_t oid_ext_basic_constr[] = {0x55, 0x1d, 0x13};     // 2.5.29.19
static const uint8_t oid_ext_name_constr[] = {0x55, 0x1d, 0x1e};      // 2.5.29.30
static const uint8_t oid_ext_cert_policies[] = {0x55, 0x1d, 0x20};    // 2.5.29.32 (non-blocking if critical? still skip/policy)
static const uint8_t oid_ext_eku[] = {0x55, 0x1d, 0x25};              // 2.5.29.37
static const uint8_t oid_ext_ski[] = {0x55, 0x1d, 0x0e};              // 2.5.29.14
static const uint8_t oid_ext_aki[] = {0x55, 0x1d, 0x23};              // 2.5.29.35

// EKU OIDs
static const uint8_t oid_kp_server_auth[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};
static const uint8_t oid_any_eku[] = {0x55, 0x1d, 0x25, 0x00};

// ===========================================================================
// AlgorithmIdentifier parsing
// ===========================================================================

static int parse_hash_alg_id(const der_tlv *seq, uint8_t *out_hash) {
	if (seq->tag != 0x30u) return -1;
	size_t pos = 0;
	der_tlv oid;
	if (der_read(seq->val, seq->val_len, &pos, &oid) != 0 || oid.tag != 0x06u) return -1;
	if (x509_oid_eq(oid.val, oid.val_len, oid_sha256, sizeof(oid_sha256)))
		*out_hash = HW_SIG_HASH_SHA256;
	else if (x509_oid_eq(oid.val, oid.val_len, oid_sha384, sizeof(oid_sha384)))
		*out_hash = HW_SIG_HASH_SHA384;
	else if (x509_oid_eq(oid.val, oid.val_len, oid_sha512, sizeof(oid_sha512)))
		*out_hash = HW_SIG_HASH_SHA512;
	else
		return -1;
	// Optional NULL parameter.
	if (pos < seq->val_len) {
		der_tlv par;
		if (der_read(seq->val, seq->val_len, &pos, &par) != 0 || par.tag != 0x05u || par.val_len != 0) return -1;
		if (pos != seq->val_len) return -1;
	}
	return 0;
}

static int parse_pss_params(const der_tlv *seq, hw_sig_x509_alg *out) {
	// RFC 4055 RSASSA-PSS-params defaults: SHA-1, MGF1-SHA-1, saltLength=20, trailerField=1.
	// We only accept SHA-256 / SHA-384 / SHA-512 with matching MGF1 hash and trailerField 1.
	if (seq->tag != 0x30u) return -1;
	uint8_t hash_alg = 0;
	uint8_t mgf_hash = 0;
	uint32_t salt_len = 20u;
	uint32_t trailer = 1u;

	size_t pos = 0;
	while (pos < seq->val_len) {
		der_tlv ctx;
		if (der_read(seq->val, seq->val_len, &pos, &ctx) != 0) return -1;
		if (ctx.tag == 0xa0u) {
			der_tlv hseq;
			if (der_read_exact(ctx.val, ctx.val_len, 0x30u, &hseq) != 0) return -1;
			if (parse_hash_alg_id(&hseq, &hash_alg) != 0) return -1;
		} else if (ctx.tag == 0xa1u) {
			der_tlv mseq, moid, mhseq;
			if (der_read_exact(ctx.val, ctx.val_len, 0x30u, &mseq) != 0) return -1;
			size_t mp = 0;
			if (der_read(mseq.val, mseq.val_len, &mp, &moid) != 0 || moid.tag != 0x06u) return -1;
			if (!x509_oid_eq(moid.val, moid.val_len, oid_mgf1, sizeof(oid_mgf1))) return -1;
			if (der_read(mseq.val, mseq.val_len, &mp, &mhseq) != 0 || mp != mseq.val_len) return -1;
			if (parse_hash_alg_id(&mhseq, &mgf_hash) != 0) return -1;
		} else if (ctx.tag == 0xa2u) {
			der_tlv sint;
			if (der_read_exact(ctx.val, ctx.val_len, 0x02u, &sint) != 0) return -1;
			if (der_parse_uint(&sint, &salt_len) != 0 || salt_len > 512u) return -1;
		} else if (ctx.tag == 0xa3u) {
			der_tlv tint;
			if (der_read_exact(ctx.val, ctx.val_len, 0x02u, &tint) != 0) return -1;
			if (der_parse_uint(&tint, &trailer) != 0) return -1;
		} else {
			return -1;
		}
	}
	if (hash_alg == 0 || mgf_hash != hash_alg || trailer != 1u) return -1;
	out->kind = HW_SIG_ALG_RSA_PSS;
	out->hash_alg = hash_alg;
	out->salt_len = (uint16_t)salt_len;
	return 0;
}

static int parse_sig_alg(const der_tlv *seq, hw_sig_x509_alg *out) {
	x509_zero(out, sizeof(*out));
	if (seq->tag != 0x30u) return HW_X509_ERR_PARSE;
	size_t pos = 0;
	der_tlv oid;
	if (der_read(seq->val, seq->val_len, &pos, &oid) != 0 || oid.tag != 0x06u) return HW_X509_ERR_PARSE;

	if (x509_oid_eq(oid.val, oid.val_len, oid_sha256_rsa, sizeof(oid_sha256_rsa))) {
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA256;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_sha384_rsa, sizeof(oid_sha384_rsa))) {
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA384;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_sha512_rsa, sizeof(oid_sha512_rsa))) {
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA512;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_ecdsa_sha256, sizeof(oid_ecdsa_sha256))) {
		out->kind = HW_SIG_ALG_ECDSA;
		out->hash_alg = HW_SIG_HASH_SHA256;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_ecdsa_sha384, sizeof(oid_ecdsa_sha384))) {
		out->kind = HW_SIG_ALG_ECDSA;
		out->hash_alg = HW_SIG_HASH_SHA384;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_ecdsa_sha512, sizeof(oid_ecdsa_sha512))) {
		out->kind = HW_SIG_ALG_ECDSA;
		out->hash_alg = HW_SIG_HASH_SHA512;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_ed25519, sizeof(oid_ed25519))) {
		if (pos != seq->val_len) return HW_X509_ERR_PARSE;
		out->kind = HW_SIG_ALG_ED25519;
		return HW_X509_OK;
	} else if (x509_oid_eq(oid.val, oid.val_len, oid_rsassa_pss, sizeof(oid_rsassa_pss))) {
		der_tlv params;
		if (der_read(seq->val, seq->val_len, &pos, &params) != 0 || pos != seq->val_len) return HW_X509_ERR_PARSE;
		if (parse_pss_params(&params, out) != 0) return HW_X509_ERR_UNSUPPORTED;
		return HW_X509_OK;
	} else {
		return HW_X509_ERR_UNSUPPORTED;
	}

	if (pos < seq->val_len) {
		der_tlv par;
		if (der_read(seq->val, seq->val_len, &pos, &par) != 0 || pos != seq->val_len) return HW_X509_ERR_PARSE;
		if (out->kind == HW_SIG_ALG_RSA_PKCS1 && (par.tag != 0x05u || par.val_len != 0)) return HW_X509_ERR_PARSE;
		if (out->kind == HW_SIG_ALG_ECDSA) return HW_X509_ERR_PARSE; // RFC 5758: params must be absent
	}
	return HW_X509_OK;
}

static int parse_spki(const der_tlv *spki, hw_sig_pubkey *out) {
	x509_zero(out, sizeof(*out));
	if (spki->tag != 0x30u) return HW_X509_ERR_PARSE;
	size_t pos = 0;
	der_tlv alg, bits;
	if (der_read(spki->val, spki->val_len, &pos, &alg) != 0 || alg.tag != 0x30u) return HW_X509_ERR_PARSE;
	if (der_read(spki->val, spki->val_len, &pos, &bits) != 0 || bits.tag != 0x03u || pos != spki->val_len) {
		return HW_X509_ERR_PARSE;
	}
	if (bits.val_len < 1u || bits.val[0] != 0x00u) return HW_X509_ERR_PARSE;
	const uint8_t *kb = bits.val + 1u;
	size_t kl = bits.val_len - 1u;

	size_t ap = 0;
	der_tlv oid;
	if (der_read(alg.val, alg.val_len, &ap, &oid) != 0 || oid.tag != 0x06u) return HW_X509_ERR_PARSE;

	int is_rsa = x509_oid_eq(oid.val, oid.val_len, oid_rsa_enc, sizeof(oid_rsa_enc));
	int is_pss = x509_oid_eq(oid.val, oid.val_len, oid_rsassa_pss, sizeof(oid_rsassa_pss));
	if (is_rsa || is_pss) {
		der_tlv rsa_seq, n_int, e_int;
		if (der_read_exact(kb, kl, 0x30u, &rsa_seq) != 0) return HW_X509_ERR_PARSE;
		size_t rp = 0;
		if (der_read(rsa_seq.val, rsa_seq.val_len, &rp, &n_int) != 0 || n_int.tag != 0x02u) return HW_X509_ERR_PARSE;
		if (der_read(rsa_seq.val, rsa_seq.val_len, &rp, &e_int) != 0 || e_int.tag != 0x02u || rp != rsa_seq.val_len) {
			return HW_X509_ERR_PARSE;
		}
		if (n_int.val_len == 0 || (n_int.val[0] & 0x80u)) return HW_X509_ERR_PARSE;
		if (e_int.val_len == 0 || (e_int.val[0] & 0x80u)) return HW_X509_ERR_PARSE;
		const uint8_t *nb = n_int.val;
		size_t nl = n_int.val_len;
		if (nb[0] == 0x00u) {
			nb++;
			nl--;
		}
		const uint8_t *eb = e_int.val;
		size_t el = e_int.val_len;
		if (eb[0] == 0x00u) {
			eb++;
			el--;
		}
		if (nl < 128u || nl > 512u || el == 0) return HW_X509_ERR_UNSUPPORTED;
		out->key_type = HW_SIG_KEY_RSA;
		out->pss_only = (uint8_t)(is_pss ? 1u : 0u);
		out->key = nb;
		out->key_len = nl;
		out->e = eb;
		out->e_len = el;
		return HW_X509_OK;
	}

	if (x509_oid_eq(oid.val, oid.val_len, oid_ec_pub, sizeof(oid_ec_pub))) {
		der_tlv curve;
		if (der_read(alg.val, alg.val_len, &ap, &curve) != 0 || curve.tag != 0x06u || ap != alg.val_len) {
			return HW_X509_ERR_PARSE;
		}
		if (x509_oid_eq(curve.val, curve.val_len, oid_secp256r1, sizeof(oid_secp256r1))) {
			out->key_type = HW_SIG_KEY_EC_P256;
		} else if (x509_oid_eq(curve.val, curve.val_len, oid_secp384r1, sizeof(oid_secp384r1))) {
			out->key_type = HW_SIG_KEY_EC_P384;
		} else if (x509_oid_eq(curve.val, curve.val_len, oid_secp521r1, sizeof(oid_secp521r1))) {
			out->key_type = HW_SIG_KEY_EC_P521;
		} else {
			return HW_X509_ERR_UNSUPPORTED;
		}
		out->key = kb;
		out->key_len = kl;
		return HW_X509_OK;
	}

	if (x509_oid_eq(oid.val, oid.val_len, oid_ed25519, sizeof(oid_ed25519))) {
		if (ap != alg.val_len || kl != 32u) return HW_X509_ERR_PARSE;
		out->key_type = HW_SIG_KEY_ED25519;
		out->key = kb;
		out->key_len = 32u;
		return HW_X509_OK;
	}

	return HW_X509_ERR_UNSUPPORTED;
}

// ===========================================================================
// Time parsing (UTCTime & GeneralizedTime -> Unix epoch milliseconds)
// ===========================================================================

static int parse_digits(const uint8_t *p, size_t n, uint32_t *out) {
	uint32_t v = 0;
	for (size_t i = 0; i < n; i++) {
		if (p[i] < '0' || p[i] > '9') return -1;
		v = v * 10u + (uint32_t)(p[i] - '0');
	}
	*out = v;
	return 0;
}

static int is_leap_year(uint32_t y) {
	return ((y % 4u == 0) && (y % 100u != 0)) || (y % 400u == 0);
}

static uint64_t days_from_civil(uint32_t y, uint32_t m, uint32_t d) {
	// Howard Hinnant's algorithm, exact for y >= 1970.
	int64_t yy = (int64_t)y - (m <= 2u ? 1 : 0);
	int64_t era = yy / 400;
	uint64_t yoe = (uint64_t)(yy - era * 400);
	uint64_t mm = (uint64_t)m;
	uint64_t doy = (153u * (mm > 2u ? mm - 3u : mm + 9u) + 2u) / 5u + (uint64_t)d - 1u;
	uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
	int64_t days = era * 146097 + (int64_t)doe - 719468;
	return days < 0 ? 0 : (uint64_t)days;
}

static int parse_asn1_time(const der_tlv *t, uint64_t *out_ms) {
	uint32_t year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
	const uint8_t *p = t->val;
	if (t->tag == 0x17u) {
		// UTCTime: YYMMDDHHMMSSZ (RFC 5280 4.1.2.5.1)
		if (t->val_len != 13u || p[12] != 'Z') return -1;
		uint32_t yy = 0;
		if (parse_digits(p, 2, &yy) != 0 || parse_digits(p + 2, 2, &mon) != 0 || parse_digits(p + 4, 2, &day) != 0 ||
		    parse_digits(p + 6, 2, &hour) != 0 || parse_digits(p + 8, 2, &min) != 0 ||
		    parse_digits(p + 10, 2, &sec) != 0) {
			return -1;
		}
		year = (yy >= 50u) ? (1900u + yy) : (2000u + yy);
	} else if (t->tag == 0x18u) {
		// GeneralizedTime: YYYYMMDDHHMMSSZ
		if (t->val_len != 15u || p[14] != 'Z') return -1;
		if (parse_digits(p, 4, &year) != 0 || parse_digits(p + 4, 2, &mon) != 0 || parse_digits(p + 6, 2, &day) != 0 ||
		    parse_digits(p + 8, 2, &hour) != 0 || parse_digits(p + 10, 2, &min) != 0 ||
		    parse_digits(p + 12, 2, &sec) != 0) {
			return -1;
		}
	} else {
		return -1;
	}
	if (mon < 1u || mon > 12u || hour > 23u || min > 59u || sec > 59u) return -1;
	static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	uint32_t max_day = mdays[mon - 1u] + (uint32_t)(mon == 2u && is_leap_year(year) ? 1u : 0u);
	if (day < 1u || day > max_day) return -1;
	if (year < 1970u) {
		*out_ms = 0;
		return 0;
	}
	uint64_t secs = days_from_civil(year, mon, day) * 86400ULL + (uint64_t)hour * 3600ULL + (uint64_t)min * 60ULL +
	                (uint64_t)sec;
	*out_ms = secs * 1000ULL;
	return 0;
}

// ===========================================================================
// Extensions parsing
// ===========================================================================

static int parse_extensions(const der_tlv *ext_seq, hw_x509_cert *c) {
	if (ext_seq->tag != 0x30u) return HW_X509_ERR_PARSE;
	size_t pos = 0;
	while (pos < ext_seq->val_len) {
		der_tlv ext, oid, val;
		if (der_read(ext_seq->val, ext_seq->val_len, &pos, &ext) != 0 || ext.tag != 0x30u) return HW_X509_ERR_PARSE;
		size_t ep = 0;
		if (der_read(ext.val, ext.val_len, &ep, &oid) != 0 || oid.tag != 0x06u) return HW_X509_ERR_PARSE;
		int critical = 0;
		der_tlv next;
		if (der_read(ext.val, ext.val_len, &ep, &next) != 0) return HW_X509_ERR_PARSE;
		if (next.tag == 0x01u) {
			if (der_parse_bool(&next, &critical) != 0) return HW_X509_ERR_PARSE;
			if (der_read(ext.val, ext.val_len, &ep, &val) != 0) return HW_X509_ERR_PARSE;
		} else {
			val = next;
		}
		if (val.tag != 0x04u || ep != ext.val_len) return HW_X509_ERR_PARSE;

		if (x509_oid_eq(oid.val, oid.val_len, oid_ext_basic_constr, sizeof(oid_ext_basic_constr))) {
			if (c->has_basic_constraints) return HW_X509_ERR_PARSE;
			der_tlv bc;
			if (der_read_exact(val.val, val.val_len, 0x30u, &bc) != 0) return HW_X509_ERR_PARSE;
			c->has_basic_constraints = 1;
			size_t bp = 0;
			if (bp < bc.val_len) {
				der_tlv t;
				if (der_read(bc.val, bc.val_len, &bp, &t) != 0) return HW_X509_ERR_PARSE;
				if (t.tag == 0x01u) {
					if (der_parse_bool(&t, &c->is_ca) != 0) return HW_X509_ERR_PARSE;
					if (bp < bc.val_len) {
						if (der_read(bc.val, bc.val_len, &bp, &t) != 0) return HW_X509_ERR_PARSE;
						if (der_parse_uint(&t, &c->pathlen) != 0) return HW_X509_ERR_PARSE;
						c->has_pathlen = 1;
					}
				} else if (t.tag == 0x02u) {
					if (der_parse_uint(&t, &c->pathlen) != 0) return HW_X509_ERR_PARSE;
					c->has_pathlen = 1;
				} else {
					return HW_X509_ERR_PARSE;
				}
				if (bp != bc.val_len) return HW_X509_ERR_PARSE;
			}
		} else if (x509_oid_eq(oid.val, oid.val_len, oid_ext_key_usage, sizeof(oid_ext_key_usage))) {
			if (c->has_key_usage) return HW_X509_ERR_PARSE;
			der_tlv bs;
			if (der_read_exact(val.val, val.val_len, 0x03u, &bs) != 0 || bs.val_len < 2u || bs.val[0] > 7u) {
				return HW_X509_ERR_PARSE;
			}
			c->has_key_usage = 1;
			// RFC 5280 BIT STRING bits are MSB-first within each byte.
			uint32_t ku = 0;
			for (size_t i = 1; i < bs.val_len && i <= 2u; i++) {
				uint8_t b = bs.val[i];
				for (uint32_t bit = 0; bit < 8u; bit++) {
					if (b & (uint8_t)(0x80u >> bit)) ku |= 1u << ((uint32_t)(i - 1u) * 8u + bit);
				}
			}
			c->key_usage = ku;
		} else if (x509_oid_eq(oid.val, oid.val_len, oid_ext_eku, sizeof(oid_ext_eku))) {
			if (c->has_eku) return HW_X509_ERR_PARSE;
			der_tlv es;
			if (der_read_exact(val.val, val.val_len, 0x30u, &es) != 0) return HW_X509_ERR_PARSE;
			c->has_eku = 1;
			size_t kp = 0;
			while (kp < es.val_len) {
				der_tlv eoid;
				if (der_read(es.val, es.val_len, &kp, &eoid) != 0 || eoid.tag != 0x06u) return HW_X509_ERR_PARSE;
				if (x509_oid_eq(eoid.val, eoid.val_len, oid_kp_server_auth, sizeof(oid_kp_server_auth)) ||
				    x509_oid_eq(eoid.val, eoid.val_len, oid_any_eku, sizeof(oid_any_eku))) {
					c->eku_server_auth = 1;
				}
			}
		} else if (x509_oid_eq(oid.val, oid.val_len, oid_ext_san, sizeof(oid_ext_san))) {
			if (c->has_san) return HW_X509_ERR_PARSE;
			der_tlv sseq;
			if (der_read_exact(val.val, val.val_len, 0x30u, &sseq) != 0) return HW_X509_ERR_PARSE;
			c->has_san = 1;
			c->san_val = sseq.val;
			c->san_val_len = sseq.val_len;
		} else if (x509_oid_eq(oid.val, oid.val_len, oid_ext_name_constr, sizeof(oid_ext_name_constr))) {
			if (c->has_name_constraints) return HW_X509_ERR_PARSE;
			der_tlv nc;
			if (der_read_exact(val.val, val.val_len, 0x30u, &nc) != 0) return HW_X509_ERR_PARSE;
			c->has_name_constraints = 1;
			size_t np = 0;
			while (np < nc.val_len) {
				der_tlv sub;
				if (der_read(nc.val, nc.val_len, &np, &sub) != 0) return HW_X509_ERR_PARSE;
				if (sub.tag == 0xa0u) {
					c->nc_permitted = sub.val;
					c->nc_permitted_len = sub.val_len;
				} else if (sub.tag == 0xa1u) {
					c->nc_excluded = sub.val;
					c->nc_excluded_len = sub.val_len;
				} else {
					return HW_X509_ERR_PARSE;
				}
			}
		} else if (x509_oid_eq(oid.val, oid.val_len, oid_ext_cert_policies, sizeof(oid_ext_cert_policies)) ||
		           x509_oid_eq(oid.val, oid.val_len, oid_ext_ski, sizeof(oid_ext_ski)) ||
		           x509_oid_eq(oid.val, oid.val_len, oid_ext_aki, sizeof(oid_ext_aki))) {
			// Recognized extensions that do not constrain TLS serverAuth validation here.
		} else if (critical) {
			return HW_X509_ERR_CRITICAL_EXT;
		}
	}
	return HW_X509_OK;
}

// ===========================================================================
// Public certificate parser & SPKI helpers
// ===========================================================================

int hw_x509_parse(const uint8_t *der, size_t der_len, hw_x509_cert *out) {
	if (!der || der_len == 0 || !out) return HW_X509_ERR_PARSE;
	x509_zero(out, sizeof(*out));
	out->der = der;
	out->der_len = der_len;

	der_tlv cert;
	if (der_read_exact(der, der_len, 0x30u, &cert) != 0) return HW_X509_ERR_PARSE;

	size_t cp = 0;
	der_tlv tbs, outer_sig_alg, sig_bits;
	if (der_read(cert.val, cert.val_len, &cp, &tbs) != 0 || tbs.tag != 0x30u) return HW_X509_ERR_PARSE;
	if (der_read(cert.val, cert.val_len, &cp, &outer_sig_alg) != 0 || outer_sig_alg.tag != 0x30u) {
		return HW_X509_ERR_PARSE;
	}
	if (der_read(cert.val, cert.val_len, &cp, &sig_bits) != 0 || sig_bits.tag != 0x03u || cp != cert.val_len) {
		return HW_X509_ERR_PARSE;
	}
	if (sig_bits.val_len < 1u || sig_bits.val[0] != 0x00u) return HW_X509_ERR_PARSE;
	out->tbs = tbs.raw;
	out->tbs_len = tbs.raw_len;
	out->sig_val = sig_bits.val + 1u;
	out->sig_val_len = sig_bits.val_len - 1u;

	int rc = parse_sig_alg(&outer_sig_alg, &out->sig_alg);
	if (rc != HW_X509_OK) return rc;

	size_t tp = 0;
	der_tlv t;
	if (der_read(tbs.val, tbs.val_len, &tp, &t) != 0) return HW_X509_ERR_PARSE;
	if (t.tag == 0xa0u) {
		der_tlv vint;
		uint32_t ver = 0;
		if (der_read_exact(t.val, t.val_len, 0x02u, &vint) != 0 || der_parse_uint(&vint, &ver) != 0 || ver > 2u) {
			return HW_X509_ERR_PARSE;
		}
		out->version = (uint8_t)ver;
		if (der_read(tbs.val, tbs.val_len, &tp, &t) != 0) return HW_X509_ERR_PARSE;
	}
	// serialNumber
	if (t.tag != 0x02u || t.val_len == 0) return HW_X509_ERR_PARSE;
	// tbs signature AlgorithmIdentifier must match outer signatureAlgorithm byte-for-byte.
	der_tlv inner_sig_alg;
	if (der_read(tbs.val, tbs.val_len, &tp, &inner_sig_alg) != 0 || inner_sig_alg.tag != 0x30u) return HW_X509_ERR_PARSE;
	if (inner_sig_alg.raw_len != outer_sig_alg.raw_len ||
	    !x509_eq(inner_sig_alg.raw, outer_sig_alg.raw, outer_sig_alg.raw_len)) {
		return HW_X509_ERR_PARSE;
	}
	// issuer
	der_tlv issuer;
	if (der_read(tbs.val, tbs.val_len, &tp, &issuer) != 0 || issuer.tag != 0x30u) return HW_X509_ERR_PARSE;
	out->issuer_der = issuer.raw;
	out->issuer_der_len = issuer.raw_len;
	hw_sig_sha256(issuer.raw, issuer.raw_len, out->issuer_sha256);

	// validity
	der_tlv validity, nb, na;
	if (der_read(tbs.val, tbs.val_len, &tp, &validity) != 0 || validity.tag != 0x30u) return HW_X509_ERR_PARSE;
	size_t vp = 0;
	if (der_read(validity.val, validity.val_len, &vp, &nb) != 0 || parse_asn1_time(&nb, &out->not_before_ms) != 0) {
		return HW_X509_ERR_PARSE;
	}
	if (der_read(validity.val, validity.val_len, &vp, &na) != 0 || parse_asn1_time(&na, &out->not_after_ms) != 0 ||
	    vp != validity.val_len) {
		return HW_X509_ERR_PARSE;
	}
	if (out->not_after_ms < out->not_before_ms) return HW_X509_ERR_PARSE;

	// subject
	der_tlv subject;
	if (der_read(tbs.val, tbs.val_len, &tp, &subject) != 0 || subject.tag != 0x30u) return HW_X509_ERR_PARSE;
	out->subject_der = subject.raw;
	out->subject_der_len = subject.raw_len;
	hw_sig_sha256(subject.raw, subject.raw_len, out->subject_sha256);

	// subjectPublicKeyInfo
	der_tlv spki;
	if (der_read(tbs.val, tbs.val_len, &tp, &spki) != 0 || spki.tag != 0x30u) return HW_X509_ERR_PARSE;
	out->spki_der = spki.raw;
	out->spki_der_len = spki.raw_len;
	rc = parse_spki(&spki, &out->pubkey);
	if (rc != HW_X509_OK) return rc;

	// Optional issuerUniqueID [1], subjectUniqueID [2], extensions [3]
	while (tp < tbs.val_len) {
		der_tlv opt;
		if (der_read(tbs.val, tbs.val_len, &tp, &opt) != 0) return HW_X509_ERR_PARSE;
		if (opt.tag == 0x81u || opt.tag == 0x82u) {
			if (out->version == 0) return HW_X509_ERR_PARSE;
		} else if (opt.tag == 0xa3u) {
			if (out->version != 2u) return HW_X509_ERR_PARSE;
			der_tlv ext_seq;
			if (der_read_exact(opt.val, opt.val_len, 0x30u, &ext_seq) != 0) return HW_X509_ERR_PARSE;
			rc = parse_extensions(&ext_seq, out);
			if (rc != HW_X509_OK) return rc;
			if (tp != tbs.val_len) return HW_X509_ERR_PARSE;
		} else {
			return HW_X509_ERR_PARSE;
		}
	}
	return HW_X509_OK;
}

int hw_x509_extract_spki(const uint8_t *der, size_t der_len, const uint8_t **spki_out, size_t *spki_len_out) {
	hw_x509_cert c;
	int rc = hw_x509_parse(der, der_len, &c);
	if (rc != HW_X509_OK) return rc;
	if (spki_out) *spki_out = c.spki_der;
	if (spki_len_out) *spki_len_out = c.spki_der_len;
	return HW_X509_OK;
}

int hw_x509_spki_sha256(const uint8_t *der, size_t der_len, uint8_t out32[32]) {
	if (!out32) return HW_X509_ERR_PARSE;
	const uint8_t *spki = NULL;
	size_t spki_len = 0;
	int rc = hw_x509_extract_spki(der, der_len, &spki, &spki_len);
	if (rc != HW_X509_OK) return rc;
	hw_sig_sha256(spki, spki_len, out32);
	return HW_X509_OK;
}

// ===========================================================================
// Hostname / IP parsing & matching (DNS exact, single-label wildcard, IPv4/6)
// ===========================================================================

static int parse_ipv4(const char *s, size_t len, uint8_t out[4]) {
	size_t pos = 0;
	for (int part = 0; part < 4; part++) {
		if (pos >= len) return 0;
		size_t start = pos;
		uint32_t v = 0;
		while (pos < len && s[pos] >= '0' && s[pos] <= '9') {
			v = v * 10u + (uint32_t)(s[pos] - '0');
			if (v > 255u) return 0;
			pos++;
		}
		if (pos == start) return 0;
		if (pos - start > 1u && s[start] == '0') return 0; // no leading zeros
		out[part] = (uint8_t)v;
		if (part < 3) {
			if (pos >= len || s[pos] != '.') return 0;
			pos++;
		}
	}
	return pos == len;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int parse_ipv6(const char *s, size_t len, uint8_t out[16]) {
	if (len >= 2u && s[0] == '[' && s[len - 1u] == ']') {
		s++;
		len -= 2u;
	}
	if (len == 0) return 0;
	uint16_t head[8] = {0}, tail[8] = {0};
	size_t nhead = 0, ntail = 0;
	int seen_dd = 0;
	size_t pos = 0;
	while (pos < len) {
		if (s[pos] == ':') {
			if (pos == 0) {
				if (len < 2u || s[1] != ':') return 0;
				seen_dd = 1;
				pos += 2u;
				continue;
			}
			if (pos + 1u < len && s[pos + 1u] == ':') {
				if (seen_dd) return 0;
				seen_dd = 1;
				pos += 2u;
				continue;
			}
			pos++;
			if (pos >= len) return 0;
		}
		// Check trailing IPv4-mapped segment.
		int has_dot = 0;
		for (size_t k = pos; k < len; k++) {
			if (s[k] == '.') {
				has_dot = 1;
				break;
			}
			if (s[k] == ':') break;
		}
		if (has_dot) {
			uint8_t v4[4];
			if (!parse_ipv4(s + pos, len - pos, v4)) return 0;
			uint16_t *dst = seen_dd ? tail : head;
			size_t *ndst = seen_dd ? &ntail : &nhead;
			if (nhead + ntail + 2u > 8u) return 0;
			dst[(*ndst)++] = (uint16_t)(((uint16_t)v4[0] << 8) | v4[1]);
			dst[(*ndst)++] = (uint16_t)(((uint16_t)v4[2] << 8) | v4[3]);
			pos = len;
			break;
		}
		size_t start = pos;
		uint32_t g = 0;
		while (pos < len && s[pos] != ':') {
			int hv = hex_val(s[pos]);
			if (hv < 0) return 0;
			g = (g << 4) | (uint32_t)hv;
			pos++;
			if (pos - start > 4u) return 0;
		}
		if (pos == start) return 0;
		if (nhead + ntail >= 8u) return 0;
		if (seen_dd)
			tail[ntail++] = (uint16_t)g;
		else
			head[nhead++] = (uint16_t)g;
	}
	if (!seen_dd && nhead != 8u) return 0;
	if (seen_dd && nhead + ntail >= 8u) return 0;
	uint16_t full[8] = {0};
	for (size_t i = 0; i < nhead; i++) full[i] = head[i];
	for (size_t i = 0; i < ntail; i++) full[8u - ntail + i] = tail[i];
	for (size_t i = 0; i < 8u; i++) {
		out[i * 2u] = (uint8_t)(full[i] >> 8);
		out[i * 2u + 1u] = (uint8_t)full[i];
	}
	return 1;
}

static size_t strip_trailing_dot(const uint8_t *s, size_t len) {
	if (len > 0 && s[len - 1u] == '.') return len - 1u;
	return len;
}

static int dns_match(const uint8_t *pattern, size_t plen, const uint8_t *host, size_t hlen) {
	plen = strip_trailing_dot(pattern, plen);
	hlen = strip_trailing_dot(host, hlen);
	if (plen == 0 || hlen == 0) return 0;
	// Reject embedded NUL or whitespace.
	for (size_t i = 0; i < plen; i++) {
		if (pattern[i] == 0 || pattern[i] <= 0x20u || pattern[i] >= 0x7fu) return 0;
	}
	// Exact match (case-insensitive ASCII).
	if (plen == hlen && x509_ascii_ieq(pattern, host, hlen)) return 1;

	// Single-label wildcard: pattern MUST be "*.<domain>" with at least 2 dots total (i.e. >= 2 labels in suffix).
	if (plen >= 4u && pattern[0] == '*' && pattern[1] == '.') {
		// Reject any other '*' in pattern.
		for (size_t i = 1; i < plen; i++) {
			if (pattern[i] == '*') return 0;
		}
		const uint8_t *suffix = pattern + 1u; // starts with '.'
		size_t slen = plen - 1u;
		// Suffix must contain at least one more '.' (so "*.com" is rejected).
		int dots = 0;
		for (size_t i = 1; i < slen; i++) {
			if (suffix[i] == '.') dots++;
		}
		if (dots < 1) return 0;
		if (hlen <= slen) return 0;
		size_t label_len = hlen - slen;
		// Wildcard matches strictly ONE non-empty label (no '.' inside label_len).
		for (size_t i = 0; i < label_len; i++) {
			if (host[i] == '.') return 0;
		}
		return x509_ascii_ieq(host + label_len, suffix, slen);
	}
	return 0;
}

int hw_x509_check_hostname(const hw_x509_cert *leaf, const char *host, size_t host_len) {
	if (!leaf || !host || host_len == 0) return HW_X509_ERR_HOSTNAME;
	if (!leaf->has_san) return HW_X509_ERR_NO_SAN;

	uint8_t ip4[4], ip6[16];
	int is_ip4 = parse_ipv4(host, host_len, ip4);
	int is_ip6 = !is_ip4 && parse_ipv6(host, host_len, ip6);

	size_t pos = 0;
	while (pos < leaf->san_val_len) {
		der_tlv gn;
		if (der_read(leaf->san_val, leaf->san_val_len, &pos, &gn) != 0) return HW_X509_ERR_PARSE;
		if (gn.tag == 0x82u && !is_ip4 && !is_ip6) {
			// dNSName
			if (dns_match(gn.val, gn.val_len, (const uint8_t *)host, host_len)) return HW_X509_OK;
		} else if (gn.tag == 0x87u) {
			// iPAddress
			if (is_ip4 && gn.val_len == 4u && x509_eq(gn.val, ip4, 4u)) return HW_X509_OK;
			if (is_ip6 && gn.val_len == 16u && x509_eq(gn.val, ip6, 16u)) return HW_X509_OK;
		}
	}
	return HW_X509_ERR_HOSTNAME;
}

// ===========================================================================
// NameConstraints (permittedSubtrees / excludedSubtrees for DNS & IP)
// ===========================================================================

static int nc_dns_match(const uint8_t *constraint, size_t clen, const uint8_t *name, size_t nlen) {
	clen = strip_trailing_dot(constraint, clen);
	nlen = strip_trailing_dot(name, nlen);
	if (clen == 0) return 1; // empty DNS constraint matches all DNS names (RFC 5280)
	if (nlen == 0) return 0;
	// If constraint starts with '.', match strict subdomains.
	if (constraint[0] == '.') {
		if (nlen <= clen) return 0;
		return x509_ascii_ieq(name + (nlen - clen), constraint, clen);
	}
	// Otherwise match exact host or any subdomain ending with ".<constraint>".
	if (nlen == clen && x509_ascii_ieq(name, constraint, clen)) return 1;
	if (nlen > clen && name[nlen - clen - 1u] == '.' && x509_ascii_ieq(name + (nlen - clen), constraint, clen)) {
		return 1;
	}
	return 0;
}

static int nc_ip_match(const uint8_t *constraint, size_t clen, const uint8_t *ip, size_t iplen) {
	if (clen != iplen * 2u) return 0;
	const uint8_t *net = constraint;
	const uint8_t *mask = constraint + iplen;
	for (size_t i = 0; i < iplen; i++) {
		if ((ip[i] & mask[i]) != (net[i] & mask[i])) return 0;
	}
	return 1;
}

static int check_name_against_subtree(const uint8_t *subtrees, size_t slen, uint8_t gn_tag, const uint8_t *name,
                                      size_t nlen, int is_excluded, int *saw_type, int *matched) {
	*saw_type = 0;
	*matched = 0;
	if (!subtrees || slen == 0) return 0;
	size_t pos = 0;
	while (pos < slen) {
		der_tlv gs, base;
		if (der_read(subtrees, slen, &pos, &gs) != 0 || gs.tag != 0x30u) return -1;
		size_t gp = 0;
		if (der_read(gs.val, gs.val_len, &gp, &base) != 0) return -1;
		if (base.tag == gn_tag) {
			*saw_type = 1;
			if (gn_tag == 0x82u) {
				int is_wild = (nlen >= 2u && name[0] == '*' && name[1] == '.');
				const uint8_t *chk = is_wild ? (name + 2u) : name;
				size_t chk_len = is_wild ? (nlen - 2u) : nlen;
				if (nc_dns_match(base.val, base.val_len, chk, chk_len)) {
					*matched = 1;
				} else if (is_excluded && is_wild && nc_dns_match(chk, chk_len, base.val, base.val_len)) {
					// RFC 5280: a wildcard SAN like *.example.com covers excluded subdomains such as secret.example.com.
					*matched = 1;
				} else if (is_excluded && is_wild && base.val_len > 0 && base.val[0] == '.') {
					// Excluded constraint ".example.com" also intersects "*.example.com" via any matching label.
					if (nc_dns_match(base.val + 1u, base.val_len - 1u, chk, chk_len)) *matched = 1;
				}
			} else if (gn_tag == 0x87u) {
				if (nc_ip_match(base.val, base.val_len, name, nlen)) *matched = 1;
			}
		}
	}
	return 0;
}

static int check_host_name_constraints(const hw_x509_cert *ca, const char *host, size_t host_len) {
	if (!ca->has_name_constraints || !host || host_len == 0) return HW_X509_OK;
	uint8_t ip4[4], ip6[16];
	uint8_t gn_tag = 0x82u;
	const uint8_t *name = (const uint8_t *)host;
	size_t nlen = host_len;
	if (parse_ipv4(host, host_len, ip4)) {
		gn_tag = 0x87u;
		name = ip4;
		nlen = 4u;
	} else if (parse_ipv6(host, host_len, ip6)) {
		gn_tag = 0x87u;
		name = ip6;
		nlen = 16u;
	}
	if (ca->nc_excluded && ca->nc_excluded_len > 0) {
		int saw = 0, matched = 0;
		if (check_name_against_subtree(ca->nc_excluded, ca->nc_excluded_len, gn_tag, name, nlen, 1, &saw, &matched) !=
		    0) {
			return HW_X509_ERR_PARSE;
		}
		if (matched) return HW_X509_ERR_NAME_CONSTRAINT;
	}
	if (ca->nc_permitted && ca->nc_permitted_len > 0) {
		int saw = 0, matched = 0;
		if (check_name_against_subtree(ca->nc_permitted, ca->nc_permitted_len, gn_tag, name, nlen, 0, &saw, &matched) !=
		    0) {
			return HW_X509_ERR_PARSE;
		}
		if (saw && !matched) return HW_X509_ERR_NAME_CONSTRAINT;
	}
	return HW_X509_OK;
}

static int check_leaf_name_constraints(const hw_x509_cert *ca, const hw_x509_cert *leaf, const char *host,
                                       size_t host_len) {
	if (!ca->has_name_constraints || !leaf->has_san) return HW_X509_OK;
	int hrc = check_host_name_constraints(ca, host, host_len);
	if (hrc != HW_X509_OK) return hrc;
	size_t pos = 0;
	while (pos < leaf->san_val_len) {
		der_tlv gn;
		if (der_read(leaf->san_val, leaf->san_val_len, &pos, &gn) != 0) return HW_X509_ERR_PARSE;
		if (gn.tag != 0x82u && gn.tag != 0x87u) continue;
		if (ca->nc_excluded && ca->nc_excluded_len > 0) {
			int saw = 0, matched = 0;
			if (check_name_against_subtree(ca->nc_excluded, ca->nc_excluded_len, gn.tag, gn.val, gn.val_len, 1, &saw,
			                               &matched) != 0) {
				return HW_X509_ERR_PARSE;
			}
			if (matched) return HW_X509_ERR_NAME_CONSTRAINT;
		}
		if (ca->nc_permitted && ca->nc_permitted_len > 0) {
			int saw = 0, matched = 0;
			if (check_name_against_subtree(ca->nc_permitted, ca->nc_permitted_len, gn.tag, gn.val, gn.val_len, 0, &saw,
			                               &matched) != 0) {
				return HW_X509_ERR_PARSE;
			}
			if (saw && !matched) return HW_X509_ERR_NAME_CONSTRAINT;
		}
	}
	return HW_X509_OK;
}

// ===========================================================================
// Chain verification (built-in roots or custom DER roots)
// ===========================================================================

static int check_time(const hw_x509_cert *c, uint64_t now_ms) {
	if (now_ms == 0) return HW_X509_ERR_TIME_UNSET;
	if (now_ms < c->not_before_ms) return HW_X509_ERR_NOT_YET_VALID;
	if (now_ms > c->not_after_ms) return HW_X509_ERR_EXPIRED;
	return HW_X509_OK;
}

static int verify_cert_sig_with_key(const hw_x509_cert *child, const hw_sig_pubkey *issuer_pk) {
	int rc = hw_sig_verify_x509(&child->sig_alg, issuer_pk, child->tbs, child->tbs_len, child->sig_val,
	                            child->sig_val_len);
	return (rc == HW_SIG_OK) ? HW_X509_OK : HW_X509_ERR_BAD_SIG;
}

static int check_issuer_constraints(const hw_x509_cert *ca, const hw_x509_cert *leaf, const char *host, size_t host_len,
                                    size_t intermediates_below) {
	if (!ca->has_basic_constraints || !ca->is_ca) return HW_X509_ERR_NOT_CA;
	if (ca->has_key_usage && !(ca->key_usage & HW_X509_KU_KEY_CERT_SIGN)) return HW_X509_ERR_KEY_USAGE;
	if (ca->has_pathlen && intermediates_below > (size_t)ca->pathlen) return HW_X509_ERR_PATHLEN;
	return check_leaf_name_constraints(ca, leaf, host, host_len);
}

static int verify_chain_impl(const uint8_t *const *certs, const size_t *cert_lens, size_t num_certs,
                             const uint8_t *const *custom_roots, const size_t *custom_root_lens, size_t num_roots,
                             int use_builtin_roots, const char *host, size_t host_len, uint64_t now_ms,
                             hw_sig_pubkey *leaf_pk_out) {
	if (now_ms == 0) return HW_X509_ERR_TIME_UNSET;
	if (!certs || !cert_lens || num_certs == 0) return HW_X509_ERR_PARSE;
	if (num_certs > HW_X509_MAX_CHAIN) return HW_X509_ERR_CHAIN_DEPTH;

	hw_x509_cert chain[HW_X509_MAX_CHAIN];
	for (size_t i = 0; i < num_certs; i++) {
		int rc = hw_x509_parse(certs[i], cert_lens[i], &chain[i]);
		if (rc != HW_X509_OK) return rc;
	}

	const hw_x509_cert *leaf = &chain[0];
	// 1. Leaf validity, hostname/SAN, EKU, KeyUsage.
	int rc = check_time(leaf, now_ms);
	if (rc != HW_X509_OK) return rc;
	if (leaf->has_eku && !leaf->eku_server_auth) return HW_X509_ERR_EKU;
	if (host && host_len > 0) {
		rc = hw_x509_check_hostname(leaf, host, host_len);
		if (rc != HW_X509_OK) return rc;
	} else {
		if (!leaf->has_san) return HW_X509_ERR_NO_SAN;
	}

	// 2. Verify each adjacent link leaf <- inter_1 <- ... <- top_sent.
	// Note: intermediates_below counts non-self-issued CA certs strictly between the issuer and leaf.
	for (size_t i = 0; i + 1u < num_certs; i++) {
		const hw_x509_cert *child = &chain[i];
		const hw_x509_cert *issuer = &chain[i + 1u];
		// Check issuer DN matches child's issuer DN exactly.
		if (child->issuer_der_len != issuer->subject_der_len ||
		    !x509_eq(child->issuer_der, issuer->subject_der, child->issuer_der_len)) {
			return HW_X509_ERR_UNTRUSTED;
		}
		rc = check_time(issuer, now_ms);
		if (rc != HW_X509_OK) return rc;
		// Self-issued intermediates do not count toward pathLenConstraint (RFC 5280 6.1.4(k)).
		size_t below = 0;
		for (size_t j = 1u; j < i + 1u; j++) {
			if (chain[j].issuer_der_len != chain[j].subject_der_len ||
			    !x509_eq(chain[j].issuer_der, chain[j].subject_der, chain[j].subject_der_len)) {
				below++;
			}
		}
		rc = check_issuer_constraints(issuer, leaf, host, host_len, below);
		if (rc != HW_X509_OK) return rc;
		rc = verify_cert_sig_with_key(child, &issuer->pubkey);
		if (rc != HW_X509_OK) return rc;
	}

	// 3. Anchor validation: try chaining ANY cert from the top downwards to a trusted root
	//    (handles servers that append a self-signed root or cross-signed intermediate).
	for (size_t idx = num_certs; idx > 0; idx--) {
		const hw_x509_cert *top = &chain[idx - 1u];
		// Count non-self-issued intermediates strictly between top and leaf (for root pathLenConstraint).
		size_t root_below = 0;
		for (size_t j = 1u; j < idx; j++) {
			if (chain[j].issuer_der_len != chain[j].subject_der_len ||
			    !x509_eq(chain[j].issuer_der, chain[j].subject_der, chain[j].subject_der_len)) {
				root_below++;
			}
		}
		if (use_builtin_roots) {
			// 3a. Direct match: top itself is a trusted root (subject + key match).
			int pos = hw_wasm_roots_find_subject(top->subject_sha256, 0);
			while (pos >= 0) {
				uint8_t ktype = 0;
				const uint8_t *k = NULL, *e = NULL;
				size_t klen = 0, elen = 0;
				if (hw_wasm_roots_get_key((size_t)pos, &ktype, &k, &klen, &e, &elen) == 0 &&
				    ktype == top->pubkey.key_type && klen == top->pubkey.key_len && x509_eq(k, top->pubkey.key, klen) &&
				    (ktype != HW_ROOT_KEY_RSA || (elen == top->pubkey.e_len && x509_eq(e, top->pubkey.e, elen)))) {
					if (leaf_pk_out) *leaf_pk_out = leaf->pubkey;
					return HW_X509_OK;
				}
				pos = hw_wasm_roots_find_subject(top->subject_sha256, pos + 1);
			}
			// 3b. Issuer match: top is signed by a trusted root.
			pos = hw_wasm_roots_find_subject(top->issuer_sha256, 0);
			while (pos >= 0) {
				hw_sig_pubkey root_pk;
				x509_zero(&root_pk, sizeof(root_pk));
				size_t klen = 0, elen = 0;
				if (hw_wasm_roots_get_key((size_t)pos, &root_pk.key_type, &root_pk.key, &klen, &root_pk.e, &elen) ==
				    0) {
					root_pk.key_len = klen;
					root_pk.e_len = elen;
					if (verify_cert_sig_with_key(top, &root_pk) == HW_X509_OK) {
						if (leaf_pk_out) *leaf_pk_out = leaf->pubkey;
						return HW_X509_OK;
					}
				}
				pos = hw_wasm_roots_find_subject(top->issuer_sha256, pos + 1);
			}
		} else if (custom_roots && custom_root_lens) {
			for (size_t r = 0; r < num_roots; r++) {
				hw_x509_cert root;
				if (hw_x509_parse(custom_roots[r], custom_root_lens[r], &root) != HW_X509_OK) continue;
				if (top->issuer_der_len != root.subject_der_len ||
				    !x509_eq(top->issuer_der, root.subject_der, root.subject_der_len)) {
					continue;
				}
				if (check_time(&root, now_ms) != HW_X509_OK) continue;
				if (!root.has_basic_constraints || !root.is_ca) continue;
				if (root.has_key_usage && !(root.key_usage & HW_X509_KU_KEY_CERT_SIGN)) continue;
				if (root.has_pathlen && root_below > (size_t)root.pathlen) return HW_X509_ERR_PATHLEN;
				if (check_leaf_name_constraints(&root, leaf, host, host_len) != HW_X509_OK) return HW_X509_ERR_NAME_CONSTRAINT;
				if (verify_cert_sig_with_key(top, &root.pubkey) == HW_X509_OK) {
					if (leaf_pk_out) *leaf_pk_out = leaf->pubkey;
					return HW_X509_OK;
				}
			}
		}
	}
	return HW_X509_ERR_UNTRUSTED;
}

int hw_x509_verify_chain(const uint8_t *const *certs, const size_t *cert_lens, size_t num_certs,
                         const char *host, size_t host_len, uint64_t now_ms, hw_sig_pubkey *leaf_pk_out) {
	return verify_chain_impl(certs, cert_lens, num_certs, NULL, NULL, 0, 1, host, host_len, now_ms, leaf_pk_out);
}

int hw_x509_verify_chain_with_roots(const uint8_t *const *certs, const size_t *cert_lens, size_t num_certs,
                                    const uint8_t *const *roots, const size_t *root_lens, size_t num_roots,
                                    const char *host, size_t host_len, uint64_t now_ms, hw_sig_pubkey *leaf_pk_out) {
	return verify_chain_impl(certs, cert_lens, num_certs, roots, root_lens, num_roots, 0, host, host_len, now_ms,
	                         leaf_pk_out);
}

const char *hw_x509_strerror(int err) {
	switch (err) {
	case HW_X509_OK:
		return "ok";
	case HW_X509_ERR_PARSE:
		return "x509 parse error";
	case HW_X509_ERR_TIME_UNSET:
		return "x509 time unset (now_ms == 0)";
	case HW_X509_ERR_EXPIRED:
		return "certificate expired";
	case HW_X509_ERR_NOT_YET_VALID:
		return "certificate not yet valid";
	case HW_X509_ERR_HOSTNAME:
		return "hostname mismatch";
	case HW_X509_ERR_NO_SAN:
		return "missing SAN extension";
	case HW_X509_ERR_BAD_SIG:
		return "bad certificate signature";
	case HW_X509_ERR_UNTRUSTED:
		return "untrusted root";
	case HW_X509_ERR_NOT_CA:
		return "issuer is not a CA";
	case HW_X509_ERR_PATHLEN:
		return "pathLenConstraint violated";
	case HW_X509_ERR_NAME_CONSTRAINT:
		return "nameConstraints violated";
	case HW_X509_ERR_KEY_USAGE:
		return "keyUsage rejected";
	case HW_X509_ERR_EKU:
		return "EKU missing serverAuth";
	case HW_X509_ERR_CRITICAL_EXT:
		return "unknown critical extension";
	case HW_X509_ERR_UNSUPPORTED:
		return "unsupported algorithm";
	case HW_X509_ERR_CHAIN_DEPTH:
		return "chain depth exceeded";
	case HW_X509_ERR_PIN_MISMATCH:
		return "SPKI pin mismatch";
	default:
		return "x509 error";
	}
}
