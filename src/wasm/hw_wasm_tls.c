/*
 * hw_wasm_tls.c - freestanding X25519 (RFC 7748), TLS 1.3 (RFC 8446), and TLS 1.2 (RFC 5246)
 * client state machine matching UltravioletDeluxe's hw_tls_* ABI with zero host imports.
 *
 * Call hw_tls_seed(seed, len) once before hw_tls_new() to seed the ChaCha20 CSPRNG.
 * Supports:
 *   - TLS 1.3: 0x1303 (ChaCha20-Poly1305-SHA256), 0x1301 (AES-128-GCM-SHA256), 0x1302 (AES-256-GCM-SHA384)
 *   - TLS 1.2: 0xc02f, 0xc030, 0xc02b, 0xc02c, 0xcca8 (ECDHE-X25519), 0x009d, 0x009c (RSA PKCS#1 v1.5)
 * Always requires hw_tls_set_pin() (fail-closed SHA-256 leaf certificate pinning).
 */
#include "hw_wasm_inflate.h"
#include "hw_wasm_mem.h"
#include "hw_wasm_sig.h"
#include "hw_wasm_x509.h"
#include "hw_wasm_zstd.h"

// ===========================================================================
// 1. X25519 (RFC 7748, constant-time 10x26/25-bit limbs, zero imports)
// ===========================================================================

#define FE_LIMBS 10
#define MASK26   0x3ffffffu
#define MASK25   0x1ffffffu

typedef uint32_t fe[FE_LIMBS];

static const unsigned FE_OFF[FE_LIMBS] = {0, 26, 51, 77, 102, 128, 153, 179, 204, 230};
static const uint32_t FE_2P[FE_LIMBS] = {
    2u * (MASK26 - 18u), 2u * MASK25, 2u * MASK26, 2u * MASK25, 2u * MASK26,
    2u * MASK25,         2u * MASK26, 2u * MASK25, 2u * MASK26, 2u * MASK25,
};

static inline uint32_t limb_mask(unsigned i) {
	return (i & 1u) ? MASK25 : MASK26;
}

static void fe_load(fe h, const uint8_t s[32]) {
	for (unsigned i = 0; i < FE_LIMBS; i++) {
		const uint8_t *p = s + FE_OFF[i] / 8u;
		uint32_t w = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
		h[i] = (w >> (FE_OFF[i] & 7u)) & limb_mask(i);
	}
}

static void fe_carry(fe h, uint64_t t[FE_LIMBS]) {
	uint64_t c;
	for (unsigned i = 0; i < FE_LIMBS - 1; i++) {
		c = t[i] >> (26u - (i & 1u));
		t[i] &= limb_mask(i);
		t[i + 1] += c;
	}
	c = t[9] >> 25;
	t[9] &= MASK25;
	t[0] += 19u * c;
	c = t[0] >> 26;
	t[0] &= MASK26;
	t[1] += c;
	for (unsigned i = 0; i < FE_LIMBS; i++) h[i] = (uint32_t)t[i];
}

static void fe_copy(fe h, const fe f) {
	__builtin_memcpy(h, f, sizeof(fe));
}

static void fe_set(fe h, uint32_t v) {
	__builtin_memset(h, 0, sizeof(fe));
	h[0] = v;
}

static void fe_add(fe h, const fe f, const fe g) {
	for (unsigned i = 0; i < FE_LIMBS; i++) h[i] = f[i] + g[i];
}

static void fe_sub(fe h, const fe f, const fe g) {
	for (unsigned i = 0; i < FE_LIMBS; i++) h[i] = f[i] + FE_2P[i] - g[i];
}

static void fe_mul(fe h, const fe f, const fe g) {
	uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4], f5 = f[5], f6 = f[6], f7 = f[7], f8 = f[8], f9 = f[9];
	uint64_t g0 = g[0], g1 = g[1], g2 = g[2], g3 = g[3], g4 = g[4], g5 = g[5], g6 = g[6], g7 = g[7], g8 = g[8], g9 = g[9];
	uint64_t g1_19 = 19u * g1, g2_19 = 19u * g2, g3_19 = 19u * g3, g4_19 = 19u * g4, g5_19 = 19u * g5;
	uint64_t g6_19 = 19u * g6, g7_19 = 19u * g7, g8_19 = 19u * g8, g9_19 = 19u * g9;
	uint64_t f1_2 = f1 << 1, f3_2 = f3 << 1, f5_2 = f5 << 1, f7_2 = f7 << 1, f9_2 = f9 << 1;
	uint64_t t[FE_LIMBS];
	t[0] = f0 * g0 + f1_2 * g9_19 + f2 * g8_19 + f3_2 * g7_19 + f4 * g6_19 + f5_2 * g5_19 + f6 * g4_19 + f7_2 * g3_19 +
	       f8 * g2_19 + f9_2 * g1_19;
	t[1] = f0 * g1 + f1 * g0 + f2 * g9_19 + f3 * g8_19 + f4 * g7_19 + f5 * g6_19 + f6 * g5_19 + f7 * g4_19 +
	       f8 * g3_19 + f9 * g2_19;
	t[2] = f0 * g2 + f1_2 * g1 + f2 * g0 + f3_2 * g9_19 + f4 * g8_19 + f5_2 * g7_19 + f6 * g6_19 + f7_2 * g5_19 +
	       f8 * g4_19 + f9_2 * g3_19;
	t[3] = f0 * g3 + f1 * g2 + f2 * g1 + f3 * g0 + f4 * g9_19 + f5 * g8_19 + f6 * g7_19 + f7 * g6_19 + f8 * g5_19 +
	       f9 * g4_19;
	t[4] = f0 * g4 + f1_2 * g3 + f2 * g2 + f3_2 * g1 + f4 * g0 + f5_2 * g9_19 + f6 * g8_19 + f7_2 * g7_19 +
	       f8 * g6_19 + f9_2 * g5_19;
	t[5] = f0 * g5 + f1 * g4 + f2 * g3 + f3 * g2 + f4 * g1 + f5 * g0 + f6 * g9_19 + f7 * g8_19 + f8 * g7_19 +
	       f9 * g6_19;
	t[6] = f0 * g6 + f1_2 * g5 + f2 * g4 + f3_2 * g3 + f4 * g2 + f5_2 * g1 + f6 * g0 + f7_2 * g9_19 + f8 * g8_19 +
	       f9_2 * g7_19;
	t[7] = f0 * g7 + f1 * g6 + f2 * g5 + f3 * g4 + f4 * g3 + f5 * g2 + f6 * g1 + f7 * g0 + f8 * g9_19 + f9 * g8_19;
	t[8] = f0 * g8 + f1_2 * g7 + f2 * g6 + f3_2 * g5 + f4 * g4 + f5_2 * g3 + f6 * g2 + f7_2 * g1 + f8 * g0 +
	       f9_2 * g9_19;
	t[9] = f0 * g9 + f1 * g8 + f2 * g7 + f3 * g6 + f4 * g5 + f5 * g4 + f6 * g3 + f7 * g2 + f8 * g1 + f9 * g0;
	fe_carry(h, t);
}

static void fe_sq(fe h, const fe f) {
	uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4], f5 = f[5], f6 = f[6], f7 = f[7], f8 = f[8], f9 = f[9];
	uint64_t f0_2 = f0 << 1, f1_2 = f1 << 1, f2_2 = f2 << 1, f3_2 = f3 << 1;
	uint64_t f4_2 = f4 << 1, f5_2 = f5 << 1, f7_2 = f7 << 1;
	uint64_t f6_19 = 19u * f6, f8_19 = 19u * f8;
	uint64_t f5_38 = 38u * f5, f6_38 = f6_19 << 1, f7_38 = 38u * f7, f8_38 = f8_19 << 1, f9_38 = 38u * f9;
	uint64_t t[FE_LIMBS];
	t[0] = f0 * f0 + f1_2 * f9_38 + f2 * f8_38 + f3_2 * f7_38 + f4 * f6_38 + f5 * f5_38;
	t[1] = f0_2 * f1 + f2 * f9_38 + f3 * f8_38 + f4 * f7_38 + f5 * f6_38;
	t[2] = f0_2 * f2 + f1_2 * f1 + f3_2 * f9_38 + f4 * f8_38 + f5_2 * f7_38 + f6 * f6_19;
	t[3] = f0_2 * f3 + f1_2 * f2 + f4 * f9_38 + f5 * f8_38 + f6 * f7_38;
	t[4] = f0_2 * f4 + f1_2 * f3_2 + f2 * f2 + f5_2 * f9_38 + f6 * f8_38 + f7 * f7_38;
	t[5] = f0_2 * f5 + f1_2 * f4 + f2_2 * f3 + f6 * f9_38 + f7 * f8_38;
	t[6] = f0_2 * f6 + f1_2 * f5_2 + f2_2 * f4 + f3_2 * f3 + f7_2 * f9_38 + f8 * f8_19;
	t[7] = f0_2 * f7 + f1_2 * f6 + f2_2 * f5 + f3_2 * f4 + f8 * f9_38;
	t[8] = f0_2 * f8 + f1_2 * f7_2 + f2_2 * f6 + f3_2 * f5_2 + f4 * f4 + f9 * f9_38;
	t[9] = f0_2 * f9 + f1_2 * f8 + f2_2 * f7 + f3_2 * f6 + f4_2 * f5;
	fe_carry(h, t);
}

static void fe_sq_n(fe h, const fe f, int n) {
	fe_sq(h, f);
	while (--n > 0) fe_sq(h, h);
}

static void fe_mul_small(fe h, const fe f, uint32_t c) {
	uint64_t t[FE_LIMBS];
	for (unsigned i = 0; i < FE_LIMBS; i++) t[i] = (uint64_t)f[i] * c;
	fe_carry(h, t);
}

static void fe_store(uint8_t s[32], const fe f) {
	fe h;
	fe_copy(h, f);
	uint32_t q = (h[0] + 19u) >> 26;
	for (unsigned i = 1; i < FE_LIMBS; i++) q = (h[i] + q) >> (26u - (i & 1u));
	h[0] += 19u * q;
	for (unsigned i = 0; i < FE_LIMBS - 1; i++) {
		h[i + 1] += h[i] >> (26u - (i & 1u));
		h[i] &= limb_mask(i);
	}
	h[9] &= MASK25;
	uint64_t acc = 0;
	unsigned bits = 0, o = 0;
	for (unsigned i = 0; i < FE_LIMBS; i++) {
		acc |= (uint64_t)h[i] << bits;
		bits += 26u - (i & 1u);
		while (bits >= 8u) {
			s[o++] = (uint8_t)acc;
			acc >>= 8;
			bits -= 8u;
		}
	}
	s[o] = (uint8_t)acc;
}

static void fe_cswap(fe f, fe g, uint32_t swap) {
	uint32_t mask = 0u - swap;
	for (unsigned i = 0; i < FE_LIMBS; i++) {
		uint32_t x = mask & (f[i] ^ g[i]);
		f[i] ^= x;
		g[i] ^= x;
	}
}

static void fe_invert(fe out, const fe z) {
	fe z2, z9, z11, a, b, c;
	fe_sq(z2, z);
	fe_sq_n(a, z2, 2);
	fe_mul(z9, a, z);
	fe_mul(z11, z9, z2);
	fe_sq(a, z11);
	fe_mul(a, a, z9);
	fe_sq_n(b, a, 5);
	fe_mul(b, b, a);
	fe_sq_n(c, b, 10);
	fe_mul(c, c, b);
	fe_sq_n(a, c, 20);
	fe_mul(a, a, c);
	fe_sq_n(a, a, 10);
	fe_mul(a, a, b);
	fe_sq_n(b, a, 50);
	fe_mul(b, b, a);
	fe_sq_n(c, b, 100);
	fe_mul(c, c, b);
	fe_sq_n(c, c, 50);
	fe_mul(c, c, a);
	fe_sq_n(c, c, 5);
	fe_mul(out, c, z11);
}

static int x25519_raw(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
	uint8_t k[32];
	__builtin_memcpy(k, scalar, 32);
	k[0] &= 248u;
	k[31] &= 127u;
	k[31] |= 64u;
	fe x1, x2, z2, x3, z3, a, aa, b, bb, e, c, d, da, cb, t;
	fe_load(x1, point);
	fe_set(x2, 1);
	fe_set(z2, 0);
	fe_copy(x3, x1);
	fe_set(z3, 1);
	uint32_t swap = 0;
	for (int i = 254; i >= 0; i--) {
		uint32_t bit = (uint32_t)(k[i >> 3] >> (i & 7)) & 1u;
		swap ^= bit;
		fe_cswap(x2, x3, swap);
		fe_cswap(z2, z3, swap);
		swap = bit;
		fe_add(a, x2, z2);
		fe_sq(aa, a);
		fe_sub(b, x2, z2);
		fe_sq(bb, b);
		fe_sub(e, aa, bb);
		fe_add(c, x3, z3);
		fe_sub(d, x3, z3);
		fe_mul(da, d, a);
		fe_mul(cb, c, b);
		fe_add(t, da, cb);
		fe_sq(x3, t);
		fe_sub(t, da, cb);
		fe_sq(t, t);
		fe_mul(z3, x1, t);
		fe_mul(x2, aa, bb);
		fe_mul_small(t, e, 121665u);
		fe_add(t, aa, t);
		fe_mul(z2, e, t);
	}
	fe_cswap(x2, x3, swap);
	fe_cswap(z2, z3, swap);
	fe_invert(z2, z2);
	fe_mul(x2, x2, z2);
	fe_store(out, x2);
	hw_wasm_wipe(k, sizeof(k));
	uint8_t acc = 0;
	for (int i = 0; i < 32; i++) acc |= out[i];
	return acc ? 0 : -1;
}

HW_WASM_EXPORT("x25519_scalarmult")
int32_t x25519_scalarmult(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t point_ptr) {
	if (!hw_wasm_in_bounds(scalar_ptr, 32u) || !hw_wasm_in_bounds(point_ptr, 32u) ||
	    !hw_wasm_ensure_range(out_ptr, 32u)) {
		return -1;
	}
	return x25519_raw((uint8_t *)(uintptr_t)out_ptr, (const uint8_t *)(uintptr_t)scalar_ptr,
	                  (const uint8_t *)(uintptr_t)point_ptr);
}

// ===========================================================================
// 2. ChaCha20 CSPRNG (caller-seeded via hw_tls_seed; zero imports)
// ===========================================================================

static uint8_t g_rng_key[32];
static uint32_t g_rng_ctr = 0;
static int g_rng_seeded = 0;

static void rng_bytes(uint8_t *out, uint32_t len) {
	uint8_t nonce[12] = {0};
	hw_wasm_put_le32(nonce, g_rng_ctr++);
	hw_wasm_zero(out, len);
	(void)hw_wasm_chacha20_raw(g_rng_key, 1u, nonce, out, len, out);
	// Mix one block back into the key for forward secrecy across calls.
	if (g_rng_ctr == 0) g_rng_ctr = 1;
	uint8_t rekey[32] = {0};
	(void)hw_wasm_chacha20_raw(g_rng_key, 0u, nonce, rekey, 32u, rekey);
	__builtin_memcpy(g_rng_key, rekey, 32);
	hw_wasm_wipe(rekey, sizeof(rekey));
}

HW_WASM_EXPORT("hw_tls_seed")
int32_t hw_tls_seed(uint32_t seed_ptr, uint32_t seed_len) {
	if (seed_len == 0 || !hw_wasm_in_bounds(seed_ptr, seed_len)) return -1;
	uint8_t hash[32];
	if (g_rng_seeded) {
		hw_wasm_hmac_sha256_raw(g_rng_key, 32u, (const uint8_t *)(uintptr_t)seed_ptr, seed_len, hash);
	} else {
		hw_wasm_sha256_raw((const uint8_t *)(uintptr_t)seed_ptr, seed_len, hash);
	}
	__builtin_memcpy(g_rng_key, hash, 32);
	hw_wasm_wipe(hash, sizeof(hash));
	g_rng_ctr++;
	g_rng_seeded = 1;
	return 0;
}

HW_WASM_EXPORT("hw_dealloc")
void hw_dealloc(uint32_t ptr, uint32_t len) {
	(void)ptr;
	(void)len;
}

// ===========================================================================
// 3. Minimal X.509 DER SPKI RSA (n, e) Extractor & RSA Montgomery ModExp
// ===========================================================================

#define RSA_MAX_BYTES 512u
#define RSA_MAX_LIMBS (RSA_MAX_BYTES / 4u)

static int der_read_tlv(const uint8_t *buf, uint32_t len, uint32_t *pos, uint8_t *out_tag, const uint8_t **out_val,
                        uint32_t *out_len) {
	if (*pos + 2u > len) return -1;
	uint8_t tag = buf[(*pos)++];
	uint8_t lb = buf[(*pos)++];
	uint32_t vlen = 0;
	if ((lb & 0x80u) == 0u) {
		vlen = lb;
	} else {
		uint32_t nbytes = lb & 0x7fu;
		if (nbytes == 0u || nbytes > 3u || *pos + nbytes > len) return -1;
		for (uint32_t i = 0; i < nbytes; i++) vlen = (vlen << 8) | buf[(*pos)++];
	}
	if (vlen > len - *pos) return -1;
	*out_tag = tag;
	*out_val = buf + *pos;
	*out_len = vlen;
	*pos += vlen;
	return 0;
}

static int x509_extract_rsa_pub(const uint8_t *der, uint32_t der_len, uint8_t n_out[RSA_MAX_BYTES], uint32_t *n_len_out,
                                uint8_t e_out[RSA_MAX_BYTES], uint32_t *e_len_out) {
	static const uint8_t rsa_oid[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
	uint32_t p0 = 0, clen = 0;
	uint8_t tag = 0;
	const uint8_t *val = NULL;
	if (der_read_tlv(der, der_len, &p0, &tag, &val, &clen) != 0 || tag != 0x30u) return -1;
	// TBSCertificate
	uint32_t ptbs = 0, tbs_len = 0;
	const uint8_t *tbs = NULL;
	if (der_read_tlv(val, clen, &ptbs, &tag, &tbs, &tbs_len) != 0 || tag != 0x30u) return -1;
	// Walk TBS fields: optional [0] version, serial, sig, issuer, validity, subject, SPKI
	uint32_t pos = 0, flen = 0;
	const uint8_t *fval = NULL;
	if (der_read_tlv(tbs, tbs_len, &pos, &tag, &fval, &flen) != 0) return -1;
	if (tag == 0xa0u) {
		if (der_read_tlv(tbs, tbs_len, &pos, &tag, &fval, &flen) != 0) return -1;
	}
	if (tag != 0x02u) return -1; // serialNumber
	for (int i = 0; i < 4; i++) { // signature, issuer, validity, subject
		if (der_read_tlv(tbs, tbs_len, &pos, &tag, &fval, &flen) != 0 || tag != 0x30u) return -1;
	}
	// subjectPublicKeyInfo
	if (der_read_tlv(tbs, tbs_len, &pos, &tag, &fval, &flen) != 0 || tag != 0x30u) return -1;
	uint32_t sp = 0, alen = 0, bklen = 0;
	const uint8_t *aval = NULL, *bkval = NULL;
	if (der_read_tlv(fval, flen, &sp, &tag, &aval, &alen) != 0 || tag != 0x30u) return -1;
	if (alen < sizeof(rsa_oid) || !hw_wasm_ct_equal(aval, rsa_oid, sizeof(rsa_oid))) return -1;
	if (der_read_tlv(fval, flen, &sp, &tag, &bkval, &bklen) != 0 || tag != 0x03u || bklen < 10u || bkval[0] != 0x00u) {
		return -1;
	}
	// RSAPublicKey SEQUENCE { modulus INTEGER, publicExponent INTEGER }
	uint32_t rp = 0, rklen = 0;
	const uint8_t *rkval = NULL;
	if (der_read_tlv(bkval + 1u, bklen - 1u, &rp, &tag, &rkval, &rklen) != 0 || tag != 0x30u) return -1;
	uint32_t kp = 0, nlen = 0, elen = 0;
	const uint8_t *nval = NULL, *eval = NULL;
	if (der_read_tlv(rkval, rklen, &kp, &tag, &nval, &nlen) != 0 || tag != 0x02u) return -1;
	if (der_read_tlv(rkval, rklen, &kp, &tag, &eval, &elen) != 0 || tag != 0x02u) return -1;
	while (nlen > 0 && nval[0] == 0x00u) {
		nval++;
		nlen--;
	}
	while (elen > 0 && eval[0] == 0x00u) {
		eval++;
		elen--;
	}
	if (nlen < 64u || nlen > RSA_MAX_BYTES || (nval[nlen - 1u] & 1u) == 0u) return -1;
	if (elen == 0u || elen > RSA_MAX_BYTES) return -1;
	__builtin_memcpy(n_out, nval, nlen);
	*n_len_out = nlen;
	__builtin_memcpy(e_out, eval, elen);
	*e_len_out = elen;
	return 0;
}

static void bn_from_be(uint32_t *out, uint32_t limbs, const uint8_t *be, uint32_t len) {
	for (uint32_t i = 0; i < limbs; i++) out[i] = 0;
	for (uint32_t i = 0; i < len; i++) {
		uint32_t b = be[len - 1u - i];
		out[i >> 2] |= b << ((i & 3u) << 3);
	}
}

static void bn_to_be(const uint32_t *in, uint8_t *be, uint32_t len) {
	for (uint32_t i = 0; i < len; i++) {
		be[len - 1u - i] = (uint8_t)(in[i >> 2] >> ((i & 3u) << 3));
	}
}

static int bn_gte(const uint32_t *a, const uint32_t *b, uint32_t limbs) {
	for (uint32_t i = limbs; i > 0; i--) {
		if (a[i - 1u] != b[i - 1u]) return a[i - 1u] > b[i - 1u];
	}
	return 1;
}

static void bn_sub(uint32_t *a, const uint32_t *b, uint32_t limbs) {
	uint64_t borrow = 0;
	for (uint32_t i = 0; i < limbs; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
		a[i] = (uint32_t)d;
		borrow = (d >> 63) & 1ull;
	}
}

// CIOS Montgomery multiplication: r = a * b * R^{-1} mod n (R = 2^(32*limbs)).
static void bn_mont_mul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *n, uint32_t n0inv,
                        uint32_t limbs, uint32_t *t) {
	for (uint32_t i = 0; i <= limbs + 1u; i++) t[i] = 0;
	for (uint32_t i = 0; i < limbs; i++) {
		uint64_t c = 0;
		uint64_t ai = a[i];
		for (uint32_t j = 0; j < limbs; j++) {
			uint64_t u = (uint64_t)t[j] + ai * b[j] + c;
			t[j] = (uint32_t)u;
			c = u >> 32;
		}
		uint64_t s = (uint64_t)t[limbs] + c;
		t[limbs] = (uint32_t)s;
		t[limbs + 1u] = (uint32_t)(s >> 32);

		uint32_t m = t[0] * n0inv;
		uint64_t u0 = (uint64_t)t[0] + (uint64_t)m * n[0];
		c = u0 >> 32;
		for (uint32_t j = 1; j < limbs; j++) {
			uint64_t u = (uint64_t)t[j] + (uint64_t)m * n[j] + c;
			t[j - 1u] = (uint32_t)u;
			c = u >> 32;
		}
		s = (uint64_t)t[limbs] + c;
		t[limbs - 1u] = (uint32_t)s;
		t[limbs] = t[limbs + 1u] + (uint32_t)(s >> 32);
	}
	uint32_t borrow = 0;
	if (t[limbs] || bn_gte(t, n, limbs)) {
		uint64_t br = 0;
		for (uint32_t i = 0; i < limbs; i++) {
			uint64_t d = (uint64_t)t[i] - (uint64_t)n[i] - br;
			r[i] = (uint32_t)d;
			br = (d >> 63) & 1ull;
		}
		borrow = (uint32_t)br;
	}
	if (!t[limbs] && !bn_gte(t, n, limbs)) {
		for (uint32_t i = 0; i < limbs; i++) r[i] = t[i];
	}
	(void)borrow;
}

typedef struct {
	uint32_t n[RSA_MAX_LIMBS];
	uint32_t r2[RSA_MAX_LIMBS];
	uint32_t base[RSA_MAX_LIMBS];
	uint32_t acc[RSA_MAX_LIMBS];
	uint32_t tmp[RSA_MAX_LIMBS];
	uint32_t t[RSA_MAX_LIMBS + 2u];
} rsa_scratch;

static int rsa_modexp_be(rsa_scratch *sc, const uint8_t *msg, uint32_t nlen, const uint8_t *n_be, const uint8_t *e_be,
                         uint32_t elen, uint8_t *out) {
	if (nlen < 64u || nlen > RSA_MAX_BYTES || (n_be[nlen - 1u] & 1u) == 0u || elen == 0u) return -1;
	uint32_t limbs = (nlen + 3u) >> 2;
	bn_from_be(sc->n, limbs, n_be, nlen);
	bn_from_be(sc->tmp, limbs, msg, nlen);
	if (bn_gte(sc->tmp, sc->n, limbs)) return -1;
	uint32_t inv = 1u;
	for (int i = 0; i < 5; i++) inv *= 2u - sc->n[0] * inv;
	uint32_t n0inv = 0u - inv;
	// r2 = 2^(64*limbs) mod n
	for (uint32_t i = 0; i < limbs; i++) sc->r2[i] = 0;
	sc->r2[0] = 1u;
	uint32_t total_bits = limbs * 64u;
	for (uint32_t b = 0; b < total_bits; b++) {
		uint32_t carry = 0;
		for (uint32_t i = 0; i < limbs; i++) {
			uint32_t nc = sc->r2[i] >> 31;
			sc->r2[i] = (sc->r2[i] << 1) | carry;
			carry = nc;
		}
		if (carry || bn_gte(sc->r2, sc->n, limbs)) bn_sub(sc->r2, sc->n, limbs);
	}
	bn_mont_mul(sc->base, sc->tmp, sc->r2, sc->n, n0inv, limbs, sc->t);
	for (uint32_t i = 0; i < limbs; i++) sc->tmp[i] = 0;
	sc->tmp[0] = 1u;
	bn_mont_mul(sc->acc, sc->tmp, sc->r2, sc->n, n0inv, limbs, sc->t);
	int started = 0;
	for (uint32_t byte_i = 0; byte_i < elen; byte_i++) {
		uint8_t eb = e_be[byte_i];
		for (int bit = 7; bit >= 0; bit--) {
			if (started) {
				bn_mont_mul(sc->tmp, sc->acc, sc->acc, sc->n, n0inv, limbs, sc->t);
				__builtin_memcpy(sc->acc, sc->tmp, limbs * sizeof(uint32_t));
			}
			if ((eb >> bit) & 1u) {
				if (!started) {
					__builtin_memcpy(sc->acc, sc->base, limbs * sizeof(uint32_t));
					started = 1;
				} else {
					bn_mont_mul(sc->tmp, sc->acc, sc->base, sc->n, n0inv, limbs, sc->t);
					__builtin_memcpy(sc->acc, sc->tmp, limbs * sizeof(uint32_t));
				}
			}
		}
	}
	for (uint32_t i = 0; i < limbs; i++) sc->tmp[i] = 0;
	sc->tmp[0] = 1u;
	bn_mont_mul(sc->base, sc->acc, sc->tmp, sc->n, n0inv, limbs, sc->t);
	bn_to_be(sc->base, out, nlen);
	hw_wasm_wipe(sc->base, limbs * sizeof(uint32_t));
	hw_wasm_wipe(sc->acc, limbs * sizeof(uint32_t));
	hw_wasm_wipe(sc->tmp, limbs * sizeof(uint32_t));
	return 0;
}

// ===========================================================================
// 4. Freestanding TLS 1.3 (0x1303/0x1301/0x1302) & TLS 1.2 (0x0303) Client
// ===========================================================================

#define TLS_MAX_SESSIONS 8
#define TLS_RX_CAP       65536u
#define TLS_TX_CAP       65536u
#define TLS_APP_CAP      65536u
#define TLS_TH_CAP       24576u
#define TLS_HS_CAP       20480u
#define TLS_CERT_BUF_CAP 16384u
#define TLS_CERT_MAX_CNT 8u
#define TLS_MAX_TICKETS  4u
#define TLS_TICKET_MAX   1024u

#define TLS_GRP_X25519        0x001du
#define TLS_GRP_SECP256R1     0x0017u
#define TLS_GRP_SECP384R1     0x0018u
#define TLS_GRP_X25519MLKEM   0x11ecu

enum {
	TS_WAIT_SH = 1,
	TS_WAIT_EE = 2,
	TS_WAIT_CERT_OR_CR = 3,
	TS_WAIT_CV = 4,
	TS_WAIT_FIN = 5,
	TS_ESTABLISHED = 6,
	TS_EOF = 7,
	TS_ERR = 8,
	TS12_WAIT_CERT = 9,
	TS12_WAIT_SKE = 10,
	TS12_WAIT_SHD = 11,
	TS12_WAIT_CCS = 12,
	TS12_WAIT_FIN = 13
};

typedef struct {
	int used;
	char host[256];
	uint32_t host_len;
	uint16_t cipher;
	int has_pin;
	uint8_t pin_sha256[32];
	int has_spki_pin;
	uint8_t spki_pin_sha256[32];
	uint8_t psk[48];
	uint32_t psk_len;
	uint32_t age_add;
	uint32_t lifetime;
	uint64_t issued_ms;
	uint8_t ticket[TLS_TICKET_MAX];
	uint32_t ticket_len;
} hw_tls_ticket;

typedef struct {
	int used;
	int state;
	int alpn; // 0=none, 1=http/1.1, 2=h2
	uint32_t alpn_flags;
	int alps_negotiated;
	int is_tls12;
	int tls12_ems;
	int hrr_seen;
	int psk_offered;
	int psk_accepted;
	int is_resumed;
	uint16_t cipher;
	uint16_t group;
	uint16_t psk_cipher;
	int psk_has_pin;
	uint8_t psk_pin_sha256[32];
	int psk_has_spki_pin;
	uint8_t psk_spki_pin_sha256[32];
	uint8_t psk_val[48];
	uint32_t psk_val_len;
	int has_pin;
	uint8_t pin_sha256[32];
	int has_spki_pin;
	uint8_t spki_pin_sha256[32];
	char host[256];
	uint32_t host_len;
	uint8_t sid[32];
	uint8_t grease_r[8];
	uint8_t perm_r[16];
	uint8_t priv[32];
	uint8_t client_pub[32];
	uint8_t p256_priv[32];
	uint8_t p256_pub[65];
	int has_p256;
	uint8_t p384_priv[48];
	uint8_t p384_pub[97];
	int has_p384;
	uint8_t mlkem_ek[1184];
	uint8_t mlkem_dk[2400];
	int has_mlkem;
	uint8_t client_random[32];
	uint8_t server_random[32];
	uint8_t pms[48];
	uint32_t pms_len;
	uint8_t early_secret[48];
	uint8_t hs_secret[48];
	uint8_t master_secret[48];
	uint8_t resumption_secret[48];
	uint8_t s_hs_secret[48];
	uint8_t c_hs_secret[48];
	uint8_t s_app_secret[48];
	uint8_t c_app_secret[48];
	uint8_t rd_key[32];
	uint8_t rd_iv[12];
	uint64_t rd_seq;
	uint8_t wr_key[32];
	uint8_t wr_iv[12];
	uint64_t wr_seq;
	int rd_encrypted;
	int wr_encrypted;
	uint32_t rsa_n_len;
	uint32_t rsa_e_len;
	uint8_t rsa_n[RSA_MAX_BYTES];
	uint8_t rsa_e[RSA_MAX_BYTES];
	rsa_scratch rsa_sc;
	uint8_t cert_buf[TLS_CERT_BUF_CAP];
	uint32_t cert_offs[TLS_CERT_MAX_CNT];
	uint32_t cert_lens[TLS_CERT_MAX_CNT];
	uint32_t cert_count;
	hw_sig_pubkey leaf_pk;
	int has_leaf_pk;
	uint32_t rx_off, rx_len, tx_off, tx_len, app_off, app_len, hs_len, th_len;
	uint8_t rx[TLS_RX_CAP];
	uint8_t tx[TLS_TX_CAP];
	uint8_t app[TLS_APP_CAP];
	uint8_t hs[TLS_HS_CAP];
	uint8_t th[TLS_TH_CAP];
	uint8_t pt_tmp[HW_WASM_MAX_TLS_REC];
	uint8_t err_len;
	uint8_t cr_seen;
	uint8_t ccs_count;
	uint8_t has_resumption_secret;
	char err[96];
} hw_tls_sess;

static hw_tls_sess *g_tls[TLS_MAX_SESSIONS];
static hw_tls_ticket g_tickets[TLS_MAX_TICKETS];
static uint64_t g_now_ms = 0;

static const uint8_t HRR_RANDOM[32] = {
    0xcfu, 0x21u, 0xadu, 0x74u, 0xe5u, 0x9au, 0x61u, 0x11u, 0xbeu, 0x1du, 0x8cu, 0x02u, 0x1eu, 0x65u, 0xb8u, 0x91u,
    0xc2u, 0xa2u, 0x11u, 0x16u, 0x7au, 0xbbu, 0x8cu, 0x5eu, 0x07u, 0x9eu, 0x09u, 0xe2u, 0xc8u, 0xa8u, 0x33u, 0x9cu,
};

static inline int tls_is_sha384(uint16_t c) {
	return c == 0x1302u || c == 0x009du || c == 0xc030u || c == 0xc02cu;
}

static inline int tls12_is_rsa_kx(uint16_t c) {
	return c == 0x009cu || c == 0x009du;
}

static inline int tls12_is_supported(uint16_t c) {
	return c == 0x009du || c == 0x009cu || c == 0xc02fu || c == 0xc030u || c == 0xc02bu || c == 0xc02cu || c == 0xcca8u;
}

static inline size_t tls_hash_len(uint16_t c) {
	return tls_is_sha384(c) ? 48u : 32u;
}

static void tls_hash_raw(uint16_t cipher, const uint8_t *in, uint32_t len, uint8_t out[48]) {
	if (tls_is_sha384(cipher)) {
		hw_wasm_sha384_raw(in, len, out);
	} else {
		hw_wasm_sha256_raw(in, len, out);
	}
}

static void tls_hmac_raw(uint16_t cipher, const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen,
                         uint8_t out[48]) {
	if (tls_is_sha384(cipher)) {
		hw_wasm_hmac_sha384_raw(key, klen, msg, mlen, out);
	} else {
		hw_wasm_hmac_sha256_raw(key, klen, msg, mlen, out);
	}
}

static int tls13_hkdf_expand(uint16_t cipher, const uint8_t secret[48], const char *label, size_t llen,
                             const uint8_t *ctx, size_t clen, uint8_t *out, size_t olen) {
	if (tls_is_sha384(cipher)) {
		return hw_wasm_hkdf_expand_label_sha384_raw(secret, label, llen, ctx, clen, out, olen);
	}
	return hw_wasm_hkdf_expand_label_raw(secret, label, llen, ctx, clen, out, olen);
}

static void tls_wipe_secrets(hw_tls_sess *s) {
	_Static_assert(__builtin_offsetof(hw_tls_sess, c_app_secret) + sizeof(s->c_app_secret) -
	                       __builtin_offsetof(hw_tls_sess, early_secret) ==
	                   8u * sizeof(s->early_secret),
	               "TLS 1.3 secret fields must stay contiguous");
	hw_wasm_wipe(s->priv, sizeof(s->priv));
	hw_wasm_wipe(s->p256_priv, sizeof(s->p256_priv));
	hw_wasm_wipe(s->p384_priv, sizeof(s->p384_priv));
	hw_wasm_wipe(s->mlkem_dk, sizeof(s->mlkem_dk));
	hw_wasm_wipe(s->psk_val, sizeof(s->psk_val));
	hw_wasm_wipe(s->pms, sizeof(s->pms));
	hw_wasm_wipe(s->early_secret, 8u * sizeof(s->early_secret));
	hw_wasm_wipe(s->rd_key, sizeof(s->rd_key));
	hw_wasm_wipe(s->wr_key, sizeof(s->wr_key));
}

// Zero g_tls on reset() because wasm_reset rewinds the bump heap that holds allocated sessions.
void hw_wasm_tls_reset_pool(void) {
	hw_wasm_inflate_reset_pool();
	hw_wasm_zstd_reset_pool();
	for (uint32_t i = 0; i < TLS_MAX_SESSIONS; i++) {
		if (g_tls[i]) {
			tls_wipe_secrets(g_tls[i]);
			g_tls[i] = NULL;
		}
	}
	hw_wasm_wipe(g_tickets, sizeof(g_tickets));
}

static hw_tls_ticket *tls_find_ticket(const char *host, uint32_t host_len) {
	if (host_len == 0) return NULL;
	for (uint32_t i = 0; i < TLS_MAX_TICKETS; i++) {
		hw_tls_ticket *t = &g_tickets[i];
		if (!t->used || t->host_len != host_len) continue;
		if (!hw_wasm_ct_equal((const uint8_t *)t->host, (const uint8_t *)host, host_len)) continue;
		if (g_now_ms > 0 && t->issued_ms > 0) {
			uint64_t age_ms = (g_now_ms >= t->issued_ms) ? (g_now_ms - t->issued_ms) : 0;
			if (age_ms > (uint64_t)t->lifetime * 1000ull) {
				hw_wasm_wipe(t, sizeof(*t));
				continue;
			}
		}
		return t;
	}
	return NULL;
}

static int tls_ensure_group_key(hw_tls_sess *s, uint16_t group) {
	static const uint8_t x25519_base[32] = {9};
	if (group == TLS_GRP_X25519) {
		return 0; // always generated before first ClientHello
	}
	if (group == TLS_GRP_SECP256R1) {
		if (!s->has_p256) {
			for (int tries = 0; tries < 8; tries++) {
				rng_bytes(s->p256_priv, 32u);
				if (hw_wasm_p256_public_raw(s->p256_priv, s->p256_pub) == 0) {
					s->has_p256 = 1;
					return 0;
				}
			}
			return -1;
		}
		return 0;
	}
	if (group == TLS_GRP_SECP384R1) {
		if (!s->has_p384) {
			for (int tries = 0; tries < 8; tries++) {
				rng_bytes(s->p384_priv, 48u);
				if (hw_wasm_p384_public_raw(s->p384_priv, s->p384_pub) == 0) {
					s->has_p384 = 1;
					return 0;
				}
			}
			return -1;
		}
		return 0;
	}
	if (group == TLS_GRP_X25519MLKEM) {
		if (!s->has_mlkem) {
			uint8_t d[32], z[32];
			rng_bytes(d, 32u);
			rng_bytes(z, 32u);
			hw_wasm_mlkem768_keygen_raw(d, z, s->mlkem_ek, s->mlkem_dk);
			hw_wasm_wipe(d, sizeof(d));
			hw_wasm_wipe(z, sizeof(z));
			// Make sure X25519 share exists too.
			if (s->priv[0] == 0 && s->priv[1] == 0 && s->priv[31] == 0) {
				rng_bytes(s->priv, 32u);
				if (x25519_raw(s->client_pub, s->priv, x25519_base) != 0) return -1;
			}
			s->has_mlkem = 1;
		}
		return 0;
	}
	return -1;
}

__attribute__((noinline)) static int tls_set_err(hw_tls_sess *s, const char *msg) {
	size_t n = 0;
	while (msg[n] && n < sizeof(s->err) - 1u) {
		s->err[n] = msg[n];
		n++;
	}
	s->err[n] = '\0';
	s->err_len = (uint8_t)n;
	s->state = TS_ERR;
	return -1;
}

__attribute__((noinline)) static int tls_set_alert_err(hw_tls_sess *s, uint8_t desc) {
	static const char hex[] = "0123456789abcdef";
	char abuf[20] = "server alert 0x00";
	abuf[15] = hex[desc >> 4];
	abuf[16] = hex[desc & 0xfu];
	return tls_set_err(s, abuf);
}

static int tls_send_record(hw_tls_sess *s, uint8_t ctype, const uint8_t *pt, uint32_t len);

__attribute__((noinline)) static int tls_fail_alert(hw_tls_sess *s, uint8_t desc, const char *msg) {
	if (s->state != TS_EOF && s->state != TS_ERR) {
		uint8_t alert[2] = {2u, desc};
		(void)tls_send_record(s, 0x15u, alert, 2u);
	}
	return tls_set_err(s, msg);
}

static hw_tls_sess *tls_get(uint32_t id) {
	if (id == 0 || id > TLS_MAX_SESSIONS) return NULL;
	hw_tls_sess *s = g_tls[id - 1u];
	return (s && s->used) ? s : NULL;
}

static int tls_app_reserve(hw_tls_sess *s, uint32_t need) {
	if (s->app_off == s->app_len) s->app_off = s->app_len = 0;
	if (need > TLS_APP_CAP - (s->app_len - s->app_off)) return -1;
	if (s->app_off && need > TLS_APP_CAP - s->app_len) {
		__builtin_memmove(s->app, s->app + s->app_off, s->app_len - s->app_off);
		s->app_len -= s->app_off;
		s->app_off = 0;
	}
	return 0;
}

static int tls_tx_reserve(hw_tls_sess *s, uint32_t need) {
	if (s->tx_off == s->tx_len) s->tx_off = s->tx_len = 0;
	if (need > TLS_TX_CAP - (s->tx_len - s->tx_off)) {
		tls_set_err(s, "tx queue full");
		return -1;
	}
	if (s->tx_off && need > TLS_TX_CAP - s->tx_len) {
		__builtin_memmove(s->tx, s->tx + s->tx_off, s->tx_len - s->tx_off);
		s->tx_len -= s->tx_off;
		s->tx_off = 0;
	}
	return 0;
}

static int tls_th_append(hw_tls_sess *s, const uint8_t *p, uint32_t n) {
	if (n > TLS_TH_CAP - s->th_len) {
		tls_set_err(s, "transcript overflow");
		return -1;
	}
	__builtin_memcpy(s->th + s->th_len, p, n);
	s->th_len += n;
	return 0;
}

static void tls_derive_traffic(uint16_t cipher, const uint8_t secret[48], uint8_t key[32], uint8_t iv[12]) {
	uint32_t klen = (cipher == 0x1301u) ? 16u : 32u;
	hw_wasm_zero(key, 32);
	(void)tls13_hkdf_expand(cipher, secret, "key", 3u, NULL, 0u, key, klen);
	(void)tls13_hkdf_expand(cipher, secret, "iv", 2u, NULL, 0u, iv, 12u);
}

static int tls_send_record(hw_tls_sess *s, uint8_t ctype, const uint8_t *pt, uint32_t len) {
	if (!s->wr_encrypted) {
		if (len > TLS_TX_CAP - 5u || tls_tx_reserve(s, 5u + len) != 0) {
			if (s->state != TS_ERR) tls_set_err(s, "tx queue full");
			return -1;
		}
		uint8_t *dst = s->tx + s->tx_len;
		dst[0] = ctype;
		dst[1] = 0x03;
		dst[2] = 0x03;
		dst[3] = (uint8_t)(len >> 8);
		dst[4] = (uint8_t)len;
		if (len) __builtin_memcpy(dst + 5u, pt, len);
		s->tx_len += 5u + len;
		return 0;
	}
	if (len > 16384u) return -1;
	uint32_t need = 5u + len + 24u;
	if (tls_tx_reserve(s, need) != 0) return -1;
	int32_t r = s->is_tls12
	                ? hw_wasm_tls12_seal_raw(s->cipher, s->wr_key, s->wr_iv, s->wr_seq++, ctype, pt, len,
	                                         s->tx + s->tx_len)
	                : hw_wasm_tls13_seal_raw(s->cipher, s->wr_key, s->wr_iv, s->wr_seq++, ctype, pt, len,
	                                         s->tx + s->tx_len);
	if (r < 0) {
		tls_set_err(s, "seal failed");
		return -1;
	}
	s->tx_len += (uint32_t)r;
	return 0;
}

// RFC 8701 GREASE helper: produces 0x?A?A where ? matches high/low nibbles from byte r.
static inline uint16_t grease_val(uint8_t r) {
	uint16_t hi = (uint16_t)((r & 0xf0u) | 0x0au);
	return (uint16_t)((hi << 8) | hi);
}

static inline void ext_put_u16(uint8_t *p, uint32_t *off, uint16_t v) {
	p[(*off)++] = (uint8_t)(v >> 8);
	p[(*off)++] = (uint8_t)v;
}

static inline void ext_put_hdr(uint8_t *p, uint32_t *off, uint16_t type, uint16_t len) {
	ext_put_u16(p, off, type);
	ext_put_u16(p, off, len);
}

// Chrome 131+-shaped TLS 1.3 + TLS 1.2 ClientHello (RFC 8446, RFC 8701 GREASE, X25519MLKEM768,
// compress_certificate, ALPS, extension permutation, padding, and PSK resumption).
static int tls_build_client_hello(hw_tls_sess *s, uint16_t ks_group, int include_both_hybrid, int is_hrr_retry) {
	static const uint8_t base[32] = {9};
	if (!is_hrr_retry) {
		rng_bytes(s->priv, 32u);
		rng_bytes(s->client_random, 32u);
		rng_bytes(s->sid, 32u);
		rng_bytes(s->grease_r, sizeof(s->grease_r));
		rng_bytes(s->perm_r, sizeof(s->perm_r));
		if (x25519_raw(s->client_pub, s->priv, base) != 0) {
			tls_set_err(s, "x25519 keygen failed");
			return -1;
		}
		if (include_both_hybrid) {
			if (tls_ensure_group_key(s, TLS_GRP_X25519MLKEM) != 0) {
				tls_set_err(s, "mlkem768 keygen failed");
				return -1;
			}
		}
	} else {
		if (tls_ensure_group_key(s, ks_group) != 0) {
			tls_set_err(s, "HRR keygen failed");
			return -1;
		}
	}
	uint16_t g_cs = grease_val(s->grease_r[0]);
	uint16_t g_grp = grease_val(s->grease_r[1]);
	uint16_t g_ext1 = grease_val(s->grease_r[2]);
	uint16_t g_ext2 = grease_val((uint8_t)(s->grease_r[2] ^ 0x40u));
	uint16_t g_ver = grease_val(s->grease_r[3]);
	// On HRR retry, keep the exact same extension order (RFC 8446 4.1.2).

	// Build individual non-fixed extensions packed inside s->pt_tmp (unused during ClientHello build)
	// so they can be permuted (Chrome 110+ / 131+) with zero static .bss footprint.
	uint8_t *pool = s->pt_tmp;
	uint32_t pool_len = 0;
	uint16_t ext_types[16];
	uint16_t ext_offs[16];
	uint16_t ext_lens[16];
	uint32_t next = 0;

	// Helper: reserve extension slot in pool
	// 0. SNI (0x0000)
	if (s->host_len > 0 && s->host_len <= 253u) {
		uint8_t *d = pool + pool_len;
		uint32_t o = 0;
		ext_put_u16(d, &o, (uint16_t)(s->host_len + 3u));
		d[o++] = 0x00;
		ext_put_u16(d, &o, (uint16_t)s->host_len);
		__builtin_memcpy(d + o, s->host, s->host_len);
		o += s->host_len;
		ext_types[next] = 0x0000u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)o;
		pool_len += o;
	}
	// 1. extended_master_secret (0x0017)
	{
		ext_types[next] = 0x0017u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 0u;
	}
	// 2. renegotiation_info (0xff01)
	{
		pool[pool_len] = 0x00u;
		ext_types[next] = 0xff01u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 1u;
		pool_len += 1u;
	}
	// 3. supported_groups (0x000a): GREASE, X25519MLKEM768, x25519, secp256r1, secp384r1
	{
		uint8_t *d = pool + pool_len;
		uint32_t o = 0;
		ext_put_u16(d, &o, 10u);
		ext_put_u16(d, &o, g_grp);
		ext_put_u16(d, &o, TLS_GRP_X25519MLKEM);
		ext_put_u16(d, &o, TLS_GRP_X25519);
		ext_put_u16(d, &o, TLS_GRP_SECP256R1);
		ext_put_u16(d, &o, TLS_GRP_SECP384R1);
		ext_types[next] = 0x000au;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)o;
		pool_len += o;
	}
	// 4. ec_point_formats (0x000b)
	{
		uint8_t *d = pool + pool_len;
		d[0] = 1u;
		d[1] = 0u;
		ext_types[next] = 0x000bu;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 2u;
		pool_len += 2u;
	}
	// 5. session_ticket (0x0023)
	{
		ext_types[next] = 0x0023u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 0u;
	}
	// 6. ALPN (0x0010)
	uint32_t alpn_list_len = ((s->alpn_flags & 1u) ? 3u : 0u) + ((s->alpn_flags & 2u) ? 9u : 0u);
	if (alpn_list_len > 0) {
		uint8_t *d = pool + pool_len;
		uint32_t o = 0;
		ext_put_u16(d, &o, (uint16_t)alpn_list_len);
		if (s->alpn_flags & 1u) {
			d[o++] = 2u;
			d[o++] = 'h';
			d[o++] = '2';
		}
		if (s->alpn_flags & 2u) {
			static const uint8_t h1[] = {8u, 'h', 't', 't', 'p', '/', '1', '.', '1'};
			__builtin_memcpy(d + o, h1, sizeof(h1));
			o += sizeof(h1);
		}
		ext_types[next] = 0x0010u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)o;
		pool_len += o;
	}
	// 7. status_request (0x0005, OCSP)
	{
		static const uint8_t d[] = {0x01, 0x00, 0x00, 0x00, 0x00};
		__builtin_memcpy(pool + pool_len, d, sizeof(d));
		ext_types[next] = 0x0005u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)sizeof(d);
		pool_len += (uint32_t)sizeof(d);
	}
	// 8. signature_algorithms (0x000d)
	{
		static const uint8_t d[] = {0x00, 0x12, 0x04, 0x03, 0x08, 0x04, 0x04, 0x01, 0x05, 0x03,
		                            0x08, 0x05, 0x05, 0x01, 0x08, 0x06, 0x06, 0x01, 0x08, 0x07};
		__builtin_memcpy(pool + pool_len, d, sizeof(d));
		ext_types[next] = 0x000du;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)sizeof(d);
		pool_len += (uint32_t)sizeof(d);
	}
	// 9. signed_certificate_timestamp (0x0012)
	{
		ext_types[next] = 0x0012u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 0u;
	}
	// 10. key_share (0x0033): omit GREASE entry on HRR retry so CH2 strictly matches the server's chosen group.
	{
		uint8_t *d = pool + pool_len;
		uint32_t o = 2u; // placeholder for client_shares length
		if (!is_hrr_retry) {
			ext_put_u16(d, &o, g_grp);
			ext_put_u16(d, &o, 1u);
			d[o++] = 0x00u;
		}
		if (!is_hrr_retry && include_both_hybrid && s->has_mlkem) {
			// Chrome 131+ sends X25519MLKEM768 (1216 B = ek(1184) || x25519_pub(32)) + X25519 (32 B).
			ext_put_u16(d, &o, TLS_GRP_X25519MLKEM);
			ext_put_u16(d, &o, 1216u);
			__builtin_memcpy(d + o, s->mlkem_ek, 1184u);
			o += 1184u;
			__builtin_memcpy(d + o, s->client_pub, 32u);
			o += 32u;
			ext_put_u16(d, &o, TLS_GRP_X25519);
			ext_put_u16(d, &o, 32u);
			__builtin_memcpy(d + o, s->client_pub, 32u);
			o += 32u;
		} else if (ks_group == TLS_GRP_X25519MLKEM && s->has_mlkem) {
			ext_put_u16(d, &o, TLS_GRP_X25519MLKEM);
			ext_put_u16(d, &o, 1216u);
			__builtin_memcpy(d + o, s->mlkem_ek, 1184u);
			o += 1184u;
			__builtin_memcpy(d + o, s->client_pub, 32u);
			o += 32u;
		} else if (ks_group == TLS_GRP_SECP256R1 && s->has_p256) {
			ext_put_u16(d, &o, TLS_GRP_SECP256R1);
			ext_put_u16(d, &o, 65u);
			__builtin_memcpy(d + o, s->p256_pub, 65u);
			o += 65u;
		} else if (ks_group == TLS_GRP_SECP384R1 && s->has_p384) {
			ext_put_u16(d, &o, TLS_GRP_SECP384R1);
			ext_put_u16(d, &o, 97u);
			__builtin_memcpy(d + o, s->p384_pub, 97u);
			o += 97u;
		} else {
			ext_put_u16(d, &o, TLS_GRP_X25519);
			ext_put_u16(d, &o, 32u);
			__builtin_memcpy(d + o, s->client_pub, 32u);
			o += 32u;
		}
		uint32_t list_len = o - 2u;
		d[0] = (uint8_t)(list_len >> 8);
		d[1] = (uint8_t)list_len;
		ext_types[next] = 0x0033u;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)o;
		pool_len += o;
	}
	// 11. psk_key_exchange_modes (0x002d): psk_dhe_ke (1)
	{
		uint8_t *d = pool + pool_len;
		d[0] = 1u;
		d[1] = 1u;
		ext_types[next] = 0x002du;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = 2u;
		pool_len += 2u;
	}
	// 12. supported_versions (0x002b): GREASE, TLS 1.3 (0x0304), TLS 1.2 (0x0303)
	{
		uint8_t *d = pool + pool_len;
		d[0] = 6u;
		uint32_t o = 1u;
		ext_put_u16(d, &o, g_ver);
		ext_put_u16(d, &o, 0x0304u);
		ext_put_u16(d, &o, 0x0303u);
		ext_types[next] = 0x002bu;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)o;
		pool_len += o;
	}
	// 13. compress_certificate (0x001b, RFC 8879): brotli (0x0002), zlib (0x0001)
	{
		static const uint8_t d[] = {0x04, 0x00, 0x02, 0x00, 0x01};
		__builtin_memcpy(pool + pool_len, d, sizeof(d));
		ext_types[next] = 0x001bu;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)sizeof(d);
		pool_len += (uint32_t)sizeof(d);
	}
	// 14. ALPS (0x44cd, new Chrome 131+ codepoint) when ALPN includes h2
	if (s->alpn_flags & 1u) {
		static const uint8_t d[] = {0x00, 0x03, 0x02, 'h', '2'};
		__builtin_memcpy(pool + pool_len, d, sizeof(d));
		ext_types[next] = 0x44cdu;
		ext_offs[next] = (uint16_t)pool_len;
		ext_lens[next++] = (uint16_t)sizeof(d);
		pool_len += (uint32_t)sizeof(d);
	}

	// Fisher-Yates permutation using perm_r (matching Chrome's extension shuffling; GREASE stays first & last,
	// pre_shared_key (0x0029) MUST stay last per RFC 8446 section 4.2.11).
	uint32_t order[16];
	for (uint32_t i = 0; i < next; i++) order[i] = i;
	for (uint32_t i = next; i > 1u; i--) {
		uint32_t j = (uint32_t)s->perm_r[(i - 1u) & 15u] % i;
		uint32_t tmp = order[i - 1u];
		order[i - 1u] = order[j];
		order[j] = tmp;
	}

	uint8_t *ext = s->pt_tmp + 2048u;
	const uint32_t ext_cap = 2560u;
	uint32_t ext_len = 0;
	// In RFC 8446 section 4.6.1, NewSessionTicket arrives post-handshake on the same connection.
	// Leading GREASE extension
	ext_put_hdr(ext, &ext_len, g_ext1, 0u);
	for (uint32_t i = 0; i < next; i++) {
		uint32_t idx = order[i];
		uint16_t elen = ext_lens[idx];
		ext_put_hdr(ext, &ext_len, ext_types[idx], elen);
		if (elen) {
			__builtin_memcpy(ext + ext_len, pool + ext_offs[idx], elen);
			ext_len += elen;
		}
	}
	// Trailing GREASE extension (1 byte)
	ext_put_hdr(ext, &ext_len, g_ext2, 1u);
	ext[ext_len++] = 0x00u;

	// Check for a cached TLS 1.3 NewSessionTicket matching this host (PSK resumption).
	hw_tls_ticket *tk = (!is_hrr_retry) ? tls_find_ticket(s->host, s->host_len) : NULL;
	uint32_t psk_binder_pos = 0;
	uint32_t psk_hlen = 0;
	if (tk && tk->ticket_len > 0 && tk->ticket_len <= TLS_TICKET_MAX) {
		psk_hlen = (uint32_t)tls_hash_len(tk->cipher);
		uint32_t id_entry_len = 2u + tk->ticket_len + 4u;
		uint32_t binder_entry_len = 1u + psk_hlen;
		uint32_t psk_ext_len = 2u + id_entry_len + 2u + binder_entry_len;
		if (ext_len + 4u + psk_ext_len <= ext_cap) {
			uint32_t obf_age = tk->age_add;
			if (g_now_ms > 0 && tk->issued_ms > 0 && g_now_ms >= tk->issued_ms) {
				obf_age = (uint32_t)((g_now_ms - tk->issued_ms) + (uint64_t)tk->age_add);
			}
			ext_put_hdr(ext, &ext_len, 0x0029u, (uint16_t)psk_ext_len);
			ext_put_u16(ext, &ext_len, (uint16_t)id_entry_len);
			ext_put_u16(ext, &ext_len, (uint16_t)tk->ticket_len);
			__builtin_memcpy(ext + ext_len, tk->ticket, tk->ticket_len);
			ext_len += tk->ticket_len;
			hw_wasm_put_be32(ext + ext_len, obf_age);
			ext_len += 4u;
			ext_put_u16(ext, &ext_len, (uint16_t)binder_entry_len);
			ext[ext_len++] = (uint8_t)psk_hlen;
			psk_binder_pos = ext_len; // offset within ext
			hw_wasm_zero(ext + ext_len, psk_hlen);
			ext_len += psk_hlen;
			s->psk_offered = 1;
			s->psk_cipher = tk->cipher;
			s->psk_has_pin = tk->has_pin;
			__builtin_memcpy(s->psk_pin_sha256, tk->pin_sha256, 32u);
			s->psk_has_spki_pin = tk->has_spki_pin;
			__builtin_memcpy(s->psk_spki_pin_sha256, tk->spki_pin_sha256, 32u);
			s->psk_val_len = tk->psk_len;
			__builtin_memcpy(s->psk_val, tk->psk, tk->psk_len);
		}
	} else if (!is_hrr_retry) {
		// Include padding (0x0015) before end so ClientHello is Chrome-sized (no PSK in this message).
		// Keep total ClientHello >= 512 bytes when padding is needed (X25519MLKEM768 is already ~1750 B).
		if (ext_len + 4u + 16u <= ext_cap) {
			ext_put_hdr(ext, &ext_len, 0x0015u, 16u);
			hw_wasm_zero(ext + ext_len, 16u);
			ext_len += 16u;
		}
	}

	// Cipher suites: GREASE, TLS 1.3 (0x1303, 0x1301, 0x1302), TLS 1.2 (ECDHE + RSA GCM/ChaCha)
	static const uint16_t suites[] = {
	    0x1303u, 0x1301u, 0x1302u,
	    0xc02bu, 0xc02fu, 0xc02cu, 0xc030u, 0xcca8u, 0x009cu, 0x009du,
	};
	uint32_t cs_len = (uint32_t)(2u + sizeof(suites));
	uint8_t *msg = s->pt_tmp + 4608u;
	uint32_t body = 2u + 32u + 1u + 32u + 2u + cs_len + 2u + 2u + ext_len;
	uint32_t pos = 0;
	msg[pos++] = 0x01; // ClientHello
	msg[pos++] = (uint8_t)(body >> 16);
	msg[pos++] = (uint8_t)(body >> 8);
	msg[pos++] = (uint8_t)body;
	msg[pos++] = 0x03;
	msg[pos++] = 0x03;
	__builtin_memcpy(msg + pos, s->client_random, 32u);
	pos += 32u;
	msg[pos++] = 32u;
	__builtin_memcpy(msg + pos, s->sid, 32u);
	pos += 32u;
	ext_put_u16(msg, &pos, (uint16_t)cs_len);
	ext_put_u16(msg, &pos, g_cs);
	for (size_t i = 0; i < sizeof(suites) / sizeof(suites[0]); i++) ext_put_u16(msg, &pos, suites[i]);
	msg[pos++] = 0x01;
	msg[pos++] = 0x00;
	ext_put_u16(msg, &pos, (uint16_t)ext_len);
	uint32_t ext_start = pos;
	__builtin_memcpy(msg + pos, ext, ext_len);
	pos += ext_len;

	// Fill RFC 8446 section 4.2.11.2 PSK binder if offering a ticket.
	if (s->psk_offered && psk_binder_pos > 0) {
		uint32_t trunc_len = ext_start + psk_binder_pos - 3u; // exclude binders length(2) + binder_len(1) + binder
		uint8_t zero48[48] = {0}, binder_key[48], fin_key[48], th_hash[48], empty_hash[48];
		tls_hmac_raw(s->psk_cipher, zero48, psk_hlen, s->psk_val, s->psk_val_len, s->early_secret);
		tls_hash_raw(s->psk_cipher, zero48, 0u, empty_hash);
		(void)tls13_hkdf_expand(s->psk_cipher, s->early_secret, "res binder", 10u, empty_hash, psk_hlen, binder_key,
		                        psk_hlen);
		(void)tls13_hkdf_expand(s->psk_cipher, binder_key, "finished", 8u, NULL, 0u, fin_key, psk_hlen);
		if (s->th_len + trunc_len <= TLS_TH_CAP) {
			uint8_t tmp_th_hash[48];
			// Hash existing transcript (if HRR) + truncated ClientHello.
			if (s->th_len == 0) {
				tls_hash_raw(s->psk_cipher, msg, trunc_len, tmp_th_hash);
			} else {
				__builtin_memcpy(s->th + s->th_len, msg, trunc_len);
				tls_hash_raw(s->psk_cipher, s->th, s->th_len + trunc_len, tmp_th_hash);
			}
			__builtin_memcpy(th_hash, tmp_th_hash, psk_hlen);
		} else {
			tls_hash_raw(s->psk_cipher, msg, trunc_len, th_hash);
		}
		tls_hmac_raw(s->psk_cipher, fin_key, psk_hlen, th_hash, psk_hlen, msg + ext_start + psk_binder_pos);
		hw_wasm_wipe(binder_key, sizeof(binder_key));
		hw_wasm_wipe(fin_key, sizeof(fin_key));
	}

	if (tls_th_append(s, msg, pos) != 0) return -1;
	return tls_send_record(s, 0x16u, msg, pos);
}

static int tls_send_client_hello(hw_tls_sess *s, const uint8_t *host, uint32_t host_len, uint32_t alpn_flags) {
	if (host_len > sizeof(s->host) - 1u) {
		tls_set_err(s, "host too long");
		return -1;
	}
	if (host_len) __builtin_memcpy(s->host, host, host_len);
	s->host[host_len] = '\0';
	s->host_len = host_len;
	s->alpn_flags = alpn_flags;
	return tls_build_client_hello(s, TLS_GRP_X25519MLKEM, 1, 0);
}

static int tls_verify_cert_chain(hw_tls_sess *s, const uint8_t *const *certs, const size_t *lens, size_t count) {
	if (count == 0 || lens[0] == 0) {
		tls_set_err(s, "empty certificate chain");
		return -1;
	}
	// If leaf cert SHA-256 pin is set, enforce it.
	if (s->has_pin) {
		uint8_t digest[32];
		hw_wasm_sha256_raw(certs[0], (uint32_t)lens[0], digest);
		if (!hw_wasm_ct_equal(digest, s->pin_sha256, 32u)) {
			tls_set_err(s, "cert pin mismatch");
			return -1;
		}
	}
	// If SPKI SHA-256 pin is set, enforce it.
	if (s->has_spki_pin) {
		uint8_t spki_dig[32];
		if (hw_x509_spki_sha256(certs[0], lens[0], spki_dig) != HW_X509_OK ||
		    !hw_wasm_ct_equal(spki_dig, s->spki_pin_sha256, 32u)) {
			tls_set_err(s, "spki pin mismatch");
			return -1;
		}
	}
	// Always parse leaf SPKI so TLS 1.3 CertificateVerify can be checked.
	hw_x509_cert leaf;
	if (hw_x509_parse(certs[0], lens[0], &leaf) == HW_X509_OK) {
		s->leaf_pk = leaf.pubkey;
		s->has_leaf_pk = 1;
	}
	// When neither leaf pin nor SPKI pin is set, require full WebPKI chain validation (fail closed!).
	if (!s->has_pin && !s->has_spki_pin) {
		if (g_now_ms == 0) {
			tls_set_err(s, "current time unset (call hw_tls_set_now_ms)");
			return -1;
		}
		hw_sig_pubkey pk;
		int rc = hw_x509_verify_chain(certs, lens, count, s->host, s->host_len, g_now_ms, &pk);
		if (rc != HW_X509_OK) {
			tls_set_err(s, hw_x509_strerror(rc));
			return -1;
		}
		s->leaf_pk = pk;
		s->has_leaf_pk = 1;
	}
	return 0;
}

static int tls_save_and_verify_cert_list(hw_tls_sess *s, const uint8_t *list, uint32_t list_len, int has_ext) {
	const uint8_t *ptrs[TLS_CERT_MAX_CNT];
	size_t lens[TLS_CERT_MAX_CNT];
	uint32_t count = 0, pos = 0, buf_used = 0;
	while (pos < list_len) {
		if (pos + 3u > list_len) {
			tls_set_err(s, "truncated cert entry");
			return -1;
		}
		uint32_t clen = ((uint32_t)list[pos] << 16) | ((uint32_t)list[pos + 1u] << 8) | list[pos + 2u];
		pos += 3u;
		if (clen == 0 || pos + clen > list_len) {
			tls_set_err(s, "bad cert entry len");
			return -1;
		}
		if (count < TLS_CERT_MAX_CNT && clen <= TLS_CERT_BUF_CAP - buf_used) {
			// Skip exact duplicate certs (some origins such as fid.agkn.com send [leaf, leaf, inter, root]).
			int dup = 0;
			for (uint32_t j = 0; j < count; j++) {
				if (lens[j] == clen && hw_wasm_ct_equal(ptrs[j], list + pos, clen)) {
					dup = 1;
					break;
				}
			}
			if (!dup) {
				__builtin_memcpy(s->cert_buf + buf_used, list + pos, clen);
				s->cert_offs[count] = buf_used;
				s->cert_lens[count] = clen;
				ptrs[count] = s->cert_buf + buf_used;
				lens[count] = clen;
				buf_used += clen;
				count++;
			}
		}
		pos += clen;
		if (has_ext) {
			if (pos + 2u > list_len) {
				tls_set_err(s, "bad cert ext len");
				return -1;
			}
			uint32_t elen = ((uint32_t)list[pos] << 8) | list[pos + 1u];
			pos += 2u;
			if (pos + elen > list_len) {
				tls_set_err(s, "truncated cert ext");
				return -1;
			}
			pos += elen;
		}
	}
	s->cert_count = count;
	return tls_verify_cert_chain(s, ptrs, lens, count);
}

static void tls_parse_alpn_ext(hw_tls_sess *s, const uint8_t *p, uint32_t el) {
	if (el < 4u) return;
	uint32_t plen = p[2u];
	if (plen == 2u && el >= 5u && p[3u] == 'h' && p[4u] == '2') {
		s->alpn = 2;
	} else if (plen == 8u && el >= 11u) {
		s->alpn = 1;
	}
}

static int tls_handle_sh(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len < 38u) {
		tls_set_err(s, "short ServerHello");
		return -1;
	}
	const uint8_t *b = msg + 4;
	uint16_t legacy_ver = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
	__builtin_memcpy(s->server_random, b + 2u, 32u);
	uint32_t pos = 34u;
	uint32_t sid_len = b[pos++];
	if (pos + sid_len + 3u > body_len) {
		tls_set_err(s, "bad ServerHello sid");
		return -1;
	}
	pos += sid_len;
	uint16_t cipher = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
	uint8_t comp = b[pos + 2u];
	pos += 3u;
	if (comp != 0u) {
		tls_set_err(s, "bad compression");
		return -1;
	}
	int got_v13 = 0, got_v12 = 0, got_ks = 0, got_hrr_group = 0, got_psk = 0;
	uint16_t ks_group = 0, hrr_group = 0, psk_idx = 0;
	uint32_t peer_pub_len = 0;
	const uint8_t *peer_pub = NULL;
	if (pos + 2u <= body_len) {
		uint32_t ext_len = ((uint32_t)b[pos] << 8) | b[pos + 1u];
		pos += 2u;
		if (pos + ext_len > body_len) {
			tls_set_err(s, "truncated SH extensions");
			return -1;
		}
		uint32_t end = pos + ext_len;
		while (pos + 4u <= end) {
			uint16_t et = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
			uint32_t el = ((uint32_t)b[pos + 2u] << 8) | b[pos + 3u];
			pos += 4u;
			if (pos + el > end) {
				tls_set_err(s, "bad SH ext len");
				return -1;
			}
			if (et == 0x002bu && el == 2u) {
				uint16_t sv = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
				if (sv == 0x0304u) got_v13 = 1;
				if (sv == 0x0303u) got_v12 = 1;
			} else if (et == 0x0033u && el == 2u) {
				hrr_group = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
				got_hrr_group = 1;
			} else if (et == 0x0033u && el >= 4u) {
				uint16_t g = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
				uint32_t kl = ((uint32_t)b[pos + 2u] << 8) | b[pos + 3u];
				if (4u + kl == el) {
					ks_group = g;
					peer_pub = b + pos + 4u;
					peer_pub_len = kl;
					got_ks = 1;
				}
			} else if (et == 0x0029u && el == 2u) {
				psk_idx = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
				got_psk = 1;
			} else if (et == 0x0017u && el == 0u) {
				s->tls12_ems = 1;
			} else if (et == 0x0010u) {
				tls_parse_alpn_ext(s, b + pos, el);
			}
			pos += el;
		}
	}
	if (pos != body_len) {
		return tls_fail_alert(s, 50u, "bad SH trailing bytes");
	}
	// RFC 8446 section 4.1.4: HelloRetryRequest detection.
	if (got_v13 && hw_wasm_ct_equal(s->server_random, HRR_RANDOM, 32u)) {
		if (legacy_ver != 0x0303u) {
			return tls_fail_alert(s, 70u, "bad TLS1.3 legacy_version");
		}
		if (s->hrr_seen) {
			tls_set_err(s, "multiple HRRs");
			return -1;
		}
		if (cipher != 0x1303u && cipher != 0x1301u && cipher != 0x1302u) {
			tls_set_err(s, "unsupported HRR cipher");
			return -1;
		}
		if (!got_hrr_group && !got_ks) {
			tls_set_err(s, "HRR missing group");
			return -1;
		}
		uint16_t target_grp = got_hrr_group ? hrr_group : TLS_GRP_X25519;
		if (target_grp != TLS_GRP_X25519 && target_grp != TLS_GRP_SECP256R1 && target_grp != TLS_GRP_SECP384R1 &&
		    target_grp != TLS_GRP_X25519MLKEM) {
			tls_set_err(s, "unsupported HRR group");
			return -1;
		}
		s->hrr_seen = 1;
		s->cipher = cipher;
		// Replace transcript with synthetic message_hash(254) || 0x0000HL || Hash(CH1) || HRR.
		size_t hlen = tls_hash_len(cipher);
		uint8_t ch1_hash[48];
		tls_hash_raw(cipher, s->th, s->th_len, ch1_hash);
		s->th_len = 0;
		uint8_t mh[4] = {0xfeu, 0x00u, 0x00u, (uint8_t)hlen};
		if (tls_th_append(s, mh, 4u) != 0) return -1;
		if (tls_th_append(s, ch1_hash, (uint32_t)hlen) != 0) return -1;
		if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
		s->psk_offered = 0;
		// Send RFC 8446 middlebox-compatibility CCS before CH2.
		static const uint8_t ccs[1] = {0x01u};
		if (tls_send_record(s, 0x14u, ccs, 1u) != 0) return -1;
		return tls_build_client_hello(s, target_grp, 0, 1);
	}
	if (got_v13) {
		if (legacy_ver != 0x0303u) {
			return tls_fail_alert(s, 70u, "bad TLS1.3 legacy_version");
		}
		if (cipher != 0x1303u && cipher != 0x1301u && cipher != 0x1302u) {
			tls_set_err(s, "unsupported cipher");
			return -1;
		}
		if (s->hrr_seen && cipher != s->cipher) {
			return tls_fail_alert(s, 47u, "HRR cipher mismatch");
		}
		if (!got_ks) {
			tls_set_err(s, "SH missing key_share");
			return -1;
		}
		uint8_t shared[64], zero48[48] = {0}, derived[48], empty_hash[48], th_hash[48];
		size_t shared_len = 0;
		size_t hlen = tls_hash_len(cipher);
		if (ks_group == TLS_GRP_X25519 && peer_pub_len == 32u) {
			if (x25519_raw(shared, s->priv, peer_pub) != 0) {
				tls_set_err(s, "bad x25519 peer share");
				return -1;
			}
			shared_len = 32u;
		} else if (ks_group == TLS_GRP_SECP256R1 && s->has_p256 && peer_pub_len == 65u) {
			if (hw_wasm_p256_ecdh_raw(s->p256_priv, peer_pub, shared) != 0) {
				tls_set_err(s, "bad p256 peer share");
				return -1;
			}
			shared_len = 32u;
		} else if (ks_group == TLS_GRP_SECP384R1 && s->has_p384 && peer_pub_len == 97u) {
			if (hw_wasm_p384_ecdh_raw(s->p384_priv, peer_pub, shared) != 0) {
				tls_set_err(s, "bad p384 peer share");
				return -1;
			}
			shared_len = 48u;
		} else if (ks_group == TLS_GRP_X25519MLKEM && s->has_mlkem && peer_pub_len == 1120u) {
			// Server share is mlkem_ct(1088) || x25519_pub(32); shared secret is mlkem_ss(32) || x25519_ss(32).
			hw_wasm_mlkem768_decaps_raw(s->mlkem_dk, peer_pub, shared);
			if (x25519_raw(shared + 32u, s->priv, peer_pub + 1088u) != 0) {
				hw_wasm_wipe(shared, sizeof(shared));
				tls_set_err(s, "bad x25519mlkem peer share");
				return -1;
			}
			shared_len = 64u;
		} else {
			tls_set_err(s, "unsupported SH key_share group");
			return -1;
		}
		s->group = ks_group;
		hw_wasm_wipe(s->priv, sizeof(s->priv));
		hw_wasm_wipe(s->p256_priv, sizeof(s->p256_priv));
		hw_wasm_wipe(s->p384_priv, sizeof(s->p384_priv));
		hw_wasm_wipe(s->mlkem_dk, sizeof(s->mlkem_dk));

		if (got_psk && psk_idx == 0u && s->psk_offered && s->psk_cipher == cipher) {
			// Enforce original trust policy (cert pin, SPKI pin, and now_ms != 0 when unpinned) before resuming.
			if (s->has_pin != s->psk_has_pin ||
			    (s->has_pin && !hw_wasm_ct_equal(s->pin_sha256, s->psk_pin_sha256, 32u))) {
				hw_wasm_wipe(shared, sizeof(shared));
				hw_wasm_wipe(s->psk_val, sizeof(s->psk_val));
				tls_set_err(s, "cert pin mismatch");
				return -1;
			}
			if (s->has_spki_pin != s->psk_has_spki_pin ||
			    (s->has_spki_pin && !hw_wasm_ct_equal(s->spki_pin_sha256, s->psk_spki_pin_sha256, 32u))) {
				hw_wasm_wipe(shared, sizeof(shared));
				hw_wasm_wipe(s->psk_val, sizeof(s->psk_val));
				tls_set_err(s, "spki pin mismatch");
				return -1;
			}
			if (!s->has_pin && !s->has_spki_pin && g_now_ms == 0) {
				hw_wasm_wipe(shared, sizeof(shared));
				hw_wasm_wipe(s->psk_val, sizeof(s->psk_val));
				tls_set_err(s, "current time unset (call hw_tls_set_now_ms)");
				return -1;
			}
			s->psk_accepted = 1;
			s->is_resumed = 1;
			tls_hmac_raw(cipher, zero48, hlen, s->psk_val, s->psk_val_len, s->early_secret);
		} else {
			tls_hmac_raw(cipher, zero48, hlen, zero48, hlen, s->early_secret);
		}
		hw_wasm_wipe(s->psk_val, sizeof(s->psk_val));
		tls_hash_raw(cipher, zero48, 0u, empty_hash);
		(void)tls13_hkdf_expand(cipher, s->early_secret, "derived", 7u, empty_hash, hlen, derived, hlen);
		tls_hmac_raw(cipher, derived, hlen, shared, shared_len, s->hs_secret);
		hw_wasm_wipe(shared, sizeof(shared));
		if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
		tls_hash_raw(cipher, s->th, s->th_len, th_hash);
		(void)tls13_hkdf_expand(cipher, s->hs_secret, "c hs traffic", 12u, th_hash, hlen, s->c_hs_secret, hlen);
		(void)tls13_hkdf_expand(cipher, s->hs_secret, "s hs traffic", 12u, th_hash, hlen, s->s_hs_secret, hlen);
		s->cipher = cipher;
		s->is_tls12 = 0;
		tls_derive_traffic(cipher, s->s_hs_secret, s->rd_key, s->rd_iv);
		s->rd_seq = 0;
		s->rd_encrypted = 1;
		s->state = TS_WAIT_EE;
		return 0;
	}
	// TLS 1.2 (0x0303) fallback
	if (s->hrr_seen) {
		return tls_fail_alert(s, 10u, "unexpected TLS1.2 after HRR");
	}
	if (legacy_ver != 0x0303u || !tls12_is_supported(cipher) || (got_v12 && got_v13)) {
		tls_set_err(s, "unsupported version or cipher");
		return -1;
	}
	s->cipher = cipher;
	s->is_tls12 = 1;
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = TS12_WAIT_CERT;
	return 0;
}

static int tls_handle_ee(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len < 2u) {
		return tls_fail_alert(s, 50u, "bad EE len");
	}
	const uint8_t *b = msg + 4;
	uint32_t ext_len = ((uint32_t)b[0] << 8) | b[1];
	if (2u + ext_len != body_len) {
		return tls_fail_alert(s, 50u, "bad EE len");
	}
	uint32_t pos = 2u, end = 2u + ext_len;
	s->alps_negotiated = 0;
	while (pos + 4u <= end) {
		uint16_t et = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
		uint32_t el = ((uint32_t)b[pos + 2u] << 8) | b[pos + 3u];
		pos += 4u;
		if (pos + el > end) {
			tls_set_err(s, "bad EE ext");
			return -1;
		}
		if (et == 0x0010u) {
			tls_parse_alpn_ext(s, b + pos, el);
		} else if (et == 0x44cdu) {
			s->alps_negotiated = 1;
		}
		pos += el;
	}
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	if (s->is_resumed) {
		// PSK resumption skips Certificate and CertificateVerify; go straight to Finished.
		s->state = TS_WAIT_FIN;
	} else {
		s->state = TS_WAIT_CERT_OR_CR;
	}
	return 0;
}

static int tls_handle_nst(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	// RFC 8446 section 4.6.1: NewSessionTicket
	const uint8_t *b = msg + 4;
	if (body_len < 13u) return tls_fail_alert(s, 50u, "bad NewSessionTicket");
	uint32_t lifetime = hw_wasm_be32(b);
	uint32_t age_add = hw_wasm_be32(b + 4u);
	uint32_t nonce_len = b[8u];
	uint32_t pos = 9u + nonce_len;
	if (pos + 2u > body_len) return tls_fail_alert(s, 50u, "bad NewSessionTicket");
	uint32_t tlen = ((uint32_t)b[pos] << 8) | b[pos + 1u];
	pos += 2u;
	if (tlen == 0u || pos + tlen + 2u > body_len) return tls_fail_alert(s, 50u, "bad NewSessionTicket");
	uint32_t ext_len = ((uint32_t)b[pos + tlen] << 8) | b[pos + tlen + 1u];
	if (pos + tlen + 2u + ext_len != body_len) return tls_fail_alert(s, 50u, "bad NewSessionTicket");
	if (lifetime == 0u || s->host_len == 0u || tlen > TLS_TICKET_MAX || !s->has_resumption_secret) return 0;
	if (lifetime > 604800u) lifetime = 604800u;
	const uint8_t *tbytes = b + pos;
	// Pick a slot (replace existing ticket for same host or slot 0 round-robin).
	hw_tls_ticket *dst = &g_tickets[0];
	for (uint32_t i = 0; i < TLS_MAX_TICKETS; i++) {
		if (!g_tickets[i].used ||
		    (g_tickets[i].host_len == s->host_len &&
		     hw_wasm_ct_equal((const uint8_t *)g_tickets[i].host, (const uint8_t *)s->host, s->host_len))) {
			dst = &g_tickets[i];
			break;
		}
	}
	size_t hlen = tls_hash_len(s->cipher);
	hw_wasm_zero(dst, sizeof(*dst));
	dst->used = 1;
	__builtin_memcpy(dst->host, s->host, s->host_len);
	dst->host_len = s->host_len;
	dst->cipher = s->cipher;
	dst->has_pin = s->has_pin;
	__builtin_memcpy(dst->pin_sha256, s->pin_sha256, 32u);
	dst->has_spki_pin = s->has_spki_pin;
	__builtin_memcpy(dst->spki_pin_sha256, s->spki_pin_sha256, 32u);
	dst->lifetime = lifetime;
	dst->age_add = age_add;
	dst->issued_ms = g_now_ms;
	__builtin_memcpy(dst->ticket, tbytes, tlen);
	dst->ticket_len = tlen;
	dst->psk_len = (uint32_t)hlen;
	(void)tls13_hkdf_expand(s->cipher, s->resumption_secret, "resumption", 10u, b + 9u, nonce_len, dst->psk, hlen);
	return 0;
}

static int tls_ratchet_secret(uint16_t cipher, uint8_t secret[48], uint8_t key[32], uint8_t iv[12], uint64_t *seq) {
	size_t hlen = tls_hash_len(cipher);
	uint8_t next[48];
	if (tls13_hkdf_expand(cipher, secret, "traffic upd", 11u, NULL, 0u, next, hlen) != 0) return -1;
	__builtin_memcpy(secret, next, hlen);
	hw_wasm_wipe(next, sizeof(next));
	tls_derive_traffic(cipher, secret, key, iv);
	*seq = 0;
	return 0;
}

static int tls_handle_key_update(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len != 1u || s->is_tls12 || s->state != TS_ESTABLISHED) {
		return tls_fail_alert(s, 10u, "bad KeyUpdate");
	}
	uint8_t req = msg[4u];
	if (req != 0u && req != 1u) {
		return tls_fail_alert(s, 47u, "bad KeyUpdate request");
	}
	if (tls_ratchet_secret(s->cipher, s->s_app_secret, s->rd_key, s->rd_iv, &s->rd_seq) != 0) {
		tls_set_err(s, "KeyUpdate rd ratchet failed");
		return -1;
	}
	if (req == 1u) {
		uint8_t reply[5] = {0x18u, 0x00u, 0x00u, 0x01u, 0x00u};
		if (tls_send_record(s, 0x16u, reply, 5u) != 0) return -1;
		if (tls_ratchet_secret(s->cipher, s->c_app_secret, s->wr_key, s->wr_iv, &s->wr_seq) != 0) {
			tls_set_err(s, "KeyUpdate wr ratchet failed");
			return -1;
		}
	}
	return 0;
}

static int tls_handle_cert_body_ex(hw_tls_sess *s, const uint8_t *b, uint32_t body_len, const uint8_t *raw_msg,
                                   uint32_t raw_len) {
	if (body_len < 4u) {
		tls_set_err(s, "short Certificate");
		return -1;
	}
	uint32_t ctx_len = b[0];
	uint32_t pos = 1u + ctx_len;
	if (pos + 3u > body_len) {
		tls_set_err(s, "bad Certificate ctx");
		return -1;
	}
	uint32_t list_len = ((uint32_t)b[pos] << 16) | ((uint32_t)b[pos + 1u] << 8) | b[pos + 2u];
	pos += 3u;
	if (list_len < 3u || pos + list_len != body_len) {
		return tls_fail_alert(s, 50u, "bad Certificate list");
	}
	if (tls_save_and_verify_cert_list(s, b + pos, list_len, 1) != 0) return -1;
	if (raw_msg && tls_th_append(s, raw_msg, raw_len) != 0) return -1;
	s->state = TS_WAIT_CV;
	return 0;
}

static int tls_handle_cert(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	return tls_handle_cert_body_ex(s, msg + 4, body_len, msg, 4u + body_len);
}

static int tls_handle_comp_cert(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	// RFC 8879 section 4: alg(u16) || uncompressed_length(u24) || compressed_certificate_message(u24 len + data)
	if (body_len < 8u) {
		tls_set_err(s, "short CompressedCertificate");
		return -1;
	}
	const uint8_t *b = msg + 4;
	uint16_t alg = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
	uint32_t uncomp_len = ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 8) | b[4];
	uint32_t comp_len = ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8) | b[7];
	if (8u + comp_len != body_len || comp_len == 0u) {
		tls_set_err(s, "bad CompressedCertificate len");
		return -1;
	}
	if (uncomp_len == 0u || uncomp_len > HW_INFLATE_MAX_OUT || uncomp_len > TLS_APP_CAP) {
		tls_set_err(s, "CompressedCertificate oversize");
		return -1;
	}
	// s->app is empty and unused during TS_WAIT_CERT_OR_CR; reuse it instead of a 64 KiB static .bss buffer.
	uint32_t got = 0;
	int rc = hw_cert_decompress(alg, b + 8u, comp_len, uncomp_len, s->app, TLS_APP_CAP, &got);
	if (rc != HW_INFLATE_OK || got != uncomp_len) {
		tls_set_err(s, rc == HW_INFLATE_ERR_ALG ? "unsupported cert compression" : "CompressedCertificate inflate failed");
		return -1;
	}
	// Verify decompressed Certificate body, but update transcript with the RAW 0x19 message (RFC 8879 section 4).
	return tls_handle_cert_body_ex(s, s->app, uncomp_len, msg, 4u + body_len);
}

static int tls_handle_cv(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len < 4u) {
		tls_set_err(s, "short CertificateVerify");
		return -1;
	}
	const uint8_t *b = msg + 4u;
	uint16_t scheme = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
	uint32_t sig_len = ((uint32_t)b[2] << 8) | b[3];
	if (4u + sig_len != body_len) {
		tls_set_err(s, "bad CertificateVerify len");
		return -1;
	}
	if (!s->has_leaf_pk) {
		tls_set_err(s, "missing leaf public key");
		return -1;
	}
	uint8_t th_hash[48];
	size_t hlen = tls_hash_len(s->cipher);
	tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	int rc = hw_sig_verify_tls13_cv(scheme, &s->leaf_pk, th_hash, hlen, b + 4u, sig_len);
	if (rc != HW_SIG_OK) {
		tls_set_err(s, "CertificateVerify failed");
		return -1;
	}
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = TS_WAIT_FIN;
	return 0;
}

static int tls12_handle_cert(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	const uint8_t *b = msg + 4;
	if (body_len < 6u) {
		tls_set_err(s, "short TLS1.2 Certificate");
		return -1;
	}
	uint32_t list_len = ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];
	if (list_len < 3u || 3u + list_len > body_len) {
		tls_set_err(s, "bad TLS1.2 Certificate list");
		return -1;
	}
	if (tls_save_and_verify_cert_list(s, b + 3u, list_len, 0) != 0) return -1;
	if (tls12_is_rsa_kx(s->cipher)) {
		if (s->cert_count == 0 ||
		    x509_extract_rsa_pub(s->cert_buf + s->cert_offs[0], s->cert_lens[0], s->rsa_n, &s->rsa_n_len, s->rsa_e,
		                         &s->rsa_e_len) != 0) {
			tls_set_err(s, "RSA SPKI parse failed");
			return -1;
		}
	}
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = tls12_is_rsa_kx(s->cipher) ? TS12_WAIT_SHD : TS12_WAIT_SKE;
	return 0;
}

static int tls12_handle_ske(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	const uint8_t *b = msg + 4;
	if (body_len < 4u || b[0] != 0x03u) {
		tls_set_err(s, "unsupported TLS1.2 SKE curve");
		return -1;
	}
	uint16_t curve = (uint16_t)(((uint16_t)b[1] << 8) | b[2]);
	uint32_t pub_len = b[3];
	uint32_t params_len = 4u + pub_len;
	if ((curve == TLS_GRP_X25519 && pub_len != 32u) || (curve == TLS_GRP_SECP256R1 && pub_len != 65u) ||
	    (curve == TLS_GRP_SECP384R1 && pub_len != 97u) ||
	    (curve != TLS_GRP_X25519 && curve != TLS_GRP_SECP256R1 && curve != TLS_GRP_SECP384R1) ||
	    params_len > body_len) {
		tls_set_err(s, "unsupported TLS1.2 SKE curve");
		return -1;
	}
	// Verify server signature over client_random || server_random || ServerECDHParams (RFC 5246 7.4.3).
	if (body_len >= params_len + 4u) {
		uint16_t scheme = (uint16_t)(((uint16_t)b[params_len] << 8) | b[params_len + 1u]);
		uint32_t sig_len = ((uint32_t)b[params_len + 2u] << 8) | b[params_len + 3u];
		if (params_len + 4u + sig_len != body_len) {
			tls_set_err(s, "bad TLS1.2 SKE sig len");
			return -1;
		}
		if (!s->has_leaf_pk) {
			tls_set_err(s, "missing leaf public key");
			return -1;
		}
		uint8_t sbuf[64u + 101u];
		__builtin_memcpy(sbuf, s->client_random, 32u);
		__builtin_memcpy(sbuf + 32u, s->server_random, 32u);
		__builtin_memcpy(sbuf + 64u, b, params_len);
		if (hw_sig_verify_scheme(scheme, &s->leaf_pk, sbuf, 64u + params_len, b + params_len + 4u, sig_len) !=
		    HW_SIG_OK) {
			tls_set_err(s, "TLS1.2 SKE signature failed");
			return -1;
		}
	} else {
		tls_set_err(s, "missing TLS1.2 SKE signature");
		return -1;
	}
	if (curve == TLS_GRP_X25519) {
		if (x25519_raw(s->pms, s->priv, b + 4u) != 0) {
			tls_set_err(s, "bad TLS1.2 x25519 share");
			return -1;
		}
		s->pms_len = 32u;
		hw_wasm_wipe(s->priv, 32u);
	} else if (curve == TLS_GRP_SECP256R1) {
		if (tls_ensure_group_key(s, TLS_GRP_SECP256R1) != 0 ||
		    hw_wasm_p256_ecdh_raw(s->p256_priv, b + 4u, s->pms) != 0) {
			tls_set_err(s, "bad TLS1.2 p256 share");
			return -1;
		}
		s->pms_len = 32u;
		hw_wasm_wipe(s->p256_priv, sizeof(s->p256_priv));
	} else {
		if (tls_ensure_group_key(s, TLS_GRP_SECP384R1) != 0 ||
		    hw_wasm_p384_ecdh_raw(s->p384_priv, b + 4u, s->pms) != 0) {
			tls_set_err(s, "bad TLS1.2 p384 share");
			return -1;
		}
		s->pms_len = 48u;
		hw_wasm_wipe(s->p384_priv, sizeof(s->p384_priv));
	}
	s->group = curve;
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = TS12_WAIT_SHD;
	return 0;
}

static int tls12_handle_shd(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len != 0u) {
		tls_set_err(s, "bad ServerHelloDone");
		return -1;
	}
	if (tls_th_append(s, msg, 4u) != 0) return -1;
	uint8_t cke[4u + 2u + RSA_MAX_BYTES];
	uint32_t cke_len = 0;
	if (tls12_is_rsa_kx(s->cipher)) {
		uint32_t k = s->rsa_n_len;
		if (k < 64u || k > RSA_MAX_BYTES) {
			tls_set_err(s, "invalid RSA modulus size");
			return -1;
		}
		// Generate 48-byte TLS 1.2 PreMasterSecret (0x03 0x03 || 46 random bytes).
		s->pms[0] = 0x03u;
		s->pms[1] = 0x03u;
		rng_bytes(s->pms + 2u, 46u);
		s->pms_len = 48u;
		// PKCS#1 v1.5 EME: 0x00 || 0x02 || PS (k-51 nonzero random bytes) || 0x00 || PMS(48)
		uint8_t em[RSA_MAX_BYTES];
		em[0] = 0x00u;
		em[1] = 0x02u;
		uint32_t ps_len = k - 51u;
		rng_bytes(em + 2u, ps_len);
		for (uint32_t i = 0; i < ps_len; i++) {
			while (em[2u + i] == 0u) rng_bytes(em + 2u + i, 1u);
		}
		em[2u + ps_len] = 0x00u;
		__builtin_memcpy(em + 3u + ps_len, s->pms, 48u);
		uint32_t body = 2u + k;
		cke[0] = 0x10u;
		cke[1] = (uint8_t)(body >> 16);
		cke[2] = (uint8_t)(body >> 8);
		cke[3] = (uint8_t)body;
		cke[4] = (uint8_t)(k >> 8);
		cke[5] = (uint8_t)k;
		int rc = rsa_modexp_be(&s->rsa_sc, em, k, s->rsa_n, s->rsa_e, s->rsa_e_len, cke + 6u);
		hw_wasm_wipe(em, k);
		if (rc != 0) {
			tls_set_err(s, "RSA modexp failed");
			return -1;
		}
		cke_len = 4u + body;
	} else {
		const uint8_t *pub = s->client_pub;
		uint32_t pub_len = 32u;
		if (s->group == TLS_GRP_SECP256R1) {
			pub = s->p256_pub;
			pub_len = 65u;
		} else if (s->group == TLS_GRP_SECP384R1) {
			pub = s->p384_pub;
			pub_len = 97u;
		}
		uint32_t body = 1u + pub_len;
		cke[0] = 0x10u;
		cke[1] = 0x00u;
		cke[2] = 0x00u;
		cke[3] = (uint8_t)body;
		cke[4] = (uint8_t)pub_len;
		__builtin_memcpy(cke + 5u, pub, pub_len);
		cke_len = 4u + body;
	}
	if (tls_th_append(s, cke, cke_len) != 0) return -1;
	if (tls_send_record(s, 0x16u, cke, cke_len) != 0) return -1;
	int use384 = tls_is_sha384(s->cipher);
	if (s->tls12_ems) {
		uint8_t th_hash[48];
		tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
		hw_wasm_tls12_prf_raw(use384, s->pms, s->pms_len, "extended master secret", 22u, th_hash,
		                      use384 ? 48u : 32u, s->master_secret, 48u);
	} else {
		uint8_t seed[64];
		__builtin_memcpy(seed, s->client_random, 32u);
		__builtin_memcpy(seed + 32u, s->server_random, 32u);
		hw_wasm_tls12_prf_raw(use384, s->pms, s->pms_len, "master secret", 13u, seed, 64u, s->master_secret, 48u);
	}
	hw_wasm_wipe(s->pms, sizeof(s->pms));
	hw_wasm_wipe(s->priv, sizeof(s->priv));
	uint8_t kseed[64], kb[88];
	__builtin_memcpy(kseed, s->server_random, 32u);
	__builtin_memcpy(kseed + 32u, s->client_random, 32u);
	uint32_t klen = (s->cipher == 0xc02fu || s->cipher == 0xc02bu || s->cipher == 0x009cu) ? 16u : 32u;
	uint32_t ivlen = (s->cipher == 0xcca8u) ? 12u : 4u;
	uint32_t kb_len = 2u * klen + 2u * ivlen;
	hw_wasm_tls12_prf_raw(use384, s->master_secret, 48u, "key expansion", 13u, kseed, 64u, kb, kb_len);
	hw_wasm_zero(s->wr_key, 32u);
	hw_wasm_zero(s->rd_key, 32u);
	hw_wasm_zero(s->wr_iv, 12u);
	hw_wasm_zero(s->rd_iv, 12u);
	__builtin_memcpy(s->wr_key, kb, klen);
	__builtin_memcpy(s->rd_key, kb + klen, klen);
	__builtin_memcpy(s->wr_iv, kb + 2u * klen, ivlen);
	__builtin_memcpy(s->rd_iv, kb + 2u * klen + ivlen, ivlen);
	hw_wasm_wipe(kb, sizeof(kb));
	// Send ChangeCipherSpec (plaintext record 0x14)
	static const uint8_t ccs[1] = {0x01u};
	if (tls_send_record(s, 0x14u, ccs, 1u) != 0) return -1;
	s->wr_encrypted = 1;
	s->wr_seq = 0;
	// Compute and send encrypted client Finished (12-byte verify_data)
	uint8_t th_hash[48], cfin[16];
	tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	cfin[0] = 0x14u;
	cfin[1] = 0x00u;
	cfin[2] = 0x00u;
	cfin[3] = 0x0cu;
	hw_wasm_tls12_prf_raw(use384, s->master_secret, 48u, "client finished", 15u, th_hash, use384 ? 48u : 32u,
	                      cfin + 4u, 12u);
	if (tls_th_append(s, cfin, sizeof(cfin)) != 0) return -1;
	if (tls_send_record(s, 0x16u, cfin, sizeof(cfin)) != 0) return -1;
	s->state = TS12_WAIT_CCS;
	return 0;
}

static int tls12_handle_finished(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	if (body_len != 12u) {
		tls_set_err(s, "bad TLS1.2 Finished len");
		return -1;
	}
	int use384 = tls_is_sha384(s->cipher);
	uint8_t th_hash[48], expected[12];
	tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	hw_wasm_tls12_prf_raw(use384, s->master_secret, 48u, "server finished", 15u, th_hash, use384 ? 48u : 32u, expected,
	                      12u);
	if (!hw_wasm_ct_equal(expected, msg + 4u, 12u)) {
		tls_set_err(s, "server Finished mismatch");
		return -1;
	}
	hw_wasm_wipe(s->master_secret, sizeof(s->master_secret));
	s->state = TS_ESTABLISHED;
	return 0;
}

static int tls_handle_finished(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	size_t hlen = tls_hash_len(s->cipher);
	if (body_len != hlen) {
		tls_set_err(s, "bad Finished len");
		return -1;
	}
	uint8_t s_fin_key[48], th_hash[48], expected[48];
	(void)tls13_hkdf_expand(s->cipher, s->s_hs_secret, "finished", 8u, NULL, 0u, s_fin_key, hlen);
	tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	tls_hmac_raw(s->cipher, s_fin_key, hlen, th_hash, hlen, expected);
	hw_wasm_wipe(s_fin_key, sizeof(s_fin_key));
	if (!hw_wasm_ct_equal(expected, msg + 4, hlen)) {
		tls_set_err(s, "server Finished mismatch");
		return -1;
	}
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	uint8_t zero48[48] = {0}, empty_hash[48], derived[48];
	tls_hash_raw(s->cipher, zero48, 0u, empty_hash);
	(void)tls13_hkdf_expand(s->cipher, s->hs_secret, "derived", 7u, empty_hash, hlen, derived, hlen);
	tls_hmac_raw(s->cipher, derived, hlen, zero48, hlen, s->master_secret);
	tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	(void)tls13_hkdf_expand(s->cipher, s->master_secret, "c ap traffic", 12u, th_hash, hlen, s->c_app_secret, hlen);
	(void)tls13_hkdf_expand(s->cipher, s->master_secret, "s ap traffic", 12u, th_hash, hlen, s->s_app_secret, hlen);
	tls_derive_traffic(s->cipher, s->c_hs_secret, s->wr_key, s->wr_iv);
	s->wr_seq = 0;
	s->wr_encrypted = 1;
	if (s->alps_negotiated) {
		// draft-vvv-tls-alps-01: send empty client EncryptedExtensions(ALPS 0x44cd)
		// before client Finished and include it in the Finished transcript hash.
		static const uint8_t c_ee[10] = {0x08, 0x00, 0x00, 0x06, 0x00, 0x04, 0x44, 0xcd, 0x00, 0x00};
		if (tls_send_record(s, 0x16u, c_ee, sizeof(c_ee)) != 0) return -1;
		if (tls_th_append(s, c_ee, sizeof(c_ee)) != 0) return -1;
		tls_hash_raw(s->cipher, s->th, s->th_len, th_hash);
	}
	uint8_t c_fin_key[48], cfin[52];
	(void)tls13_hkdf_expand(s->cipher, s->c_hs_secret, "finished", 8u, NULL, 0u, c_fin_key, hlen);
	cfin[0] = 0x14;
	cfin[1] = 0x00;
	cfin[2] = 0x00;
	cfin[3] = (uint8_t)hlen;
	tls_hmac_raw(s->cipher, c_fin_key, hlen, th_hash, hlen, cfin + 4u);
	hw_wasm_wipe(c_fin_key, sizeof(c_fin_key));
	if (tls_send_record(s, 0x16u, cfin, (uint32_t)(4u + hlen)) != 0) return -1;
	// Compute resumption_master_secret using transcript including client Finished (RFC 8446 section 7.1).
	if (tls_th_append(s, cfin, (uint32_t)(4u + hlen)) == 0) {
		uint8_t res_th[48];
		tls_hash_raw(s->cipher, s->th, s->th_len, res_th);
		(void)tls13_hkdf_expand(s->cipher, s->master_secret, "res master", 10u, res_th, hlen, s->resumption_secret,
		                        hlen);
		s->has_resumption_secret = 1u;
	}
	tls_derive_traffic(s->cipher, s->s_app_secret, s->rd_key, s->rd_iv);
	tls_derive_traffic(s->cipher, s->c_app_secret, s->wr_key, s->wr_iv);
	s->rd_seq = 0;
	s->wr_seq = 0;
	hw_wasm_wipe(s->early_secret, sizeof(s->early_secret));
	hw_wasm_wipe(s->hs_secret, sizeof(s->hs_secret));
	hw_wasm_wipe(s->c_hs_secret, sizeof(s->c_hs_secret));
	hw_wasm_wipe(s->s_hs_secret, sizeof(s->s_hs_secret));
	s->state = TS_ESTABLISHED;
	return 0;
}

static int tls_process_hs(hw_tls_sess *s, const uint8_t *data, uint32_t len) {
	if (len > TLS_HS_CAP - s->hs_len) {
		tls_set_err(s, "handshake buffer overflow");
		return -1;
	}
	__builtin_memcpy(s->hs + s->hs_len, data, len);
	s->hs_len += len;
	uint32_t off = 0;
	while (s->hs_len - off >= 4u) {
		const uint8_t *msg = s->hs + off;
		uint8_t ht = msg[0];
		uint32_t blen = ((uint32_t)msg[1] << 16) | ((uint32_t)msg[2] << 8) | msg[3];
		if (blen > TLS_HS_CAP - 4u) {
			return tls_fail_alert(s, 10u, "handshake msg too large");
		}
		if (s->hs_len - off < 4u + blen) break;
		int prev_state = s->state;
		int prev_hrr = s->hrr_seen;
		int rc = 0;
		if (s->state == TS_WAIT_SH && ht == 0x02u) {
			rc = tls_handle_sh(s, msg, blen);
		} else if (s->state == TS_WAIT_EE && ht == 0x08u) {
			rc = tls_handle_ee(s, msg, blen);
		} else if (s->state == TS_WAIT_CERT_OR_CR && ht == 0x0du && !s->cr_seen) {
			s->cr_seen = 1u;
			rc = tls_th_append(s, msg, 4u + blen);
		} else if (s->state == TS_WAIT_CERT_OR_CR && ht == 0x0bu) {
			rc = tls_handle_cert(s, msg, blen);
		} else if (s->state == TS_WAIT_CERT_OR_CR && ht == 0x19u) {
			rc = tls_handle_comp_cert(s, msg, blen);
		} else if (s->state == TS_WAIT_CV && ht == 0x0fu) {
			rc = tls_handle_cv(s, msg, blen);
		} else if (s->state == TS_WAIT_FIN && ht == 0x14u) {
			rc = tls_handle_finished(s, msg, blen);
		} else if (s->state == TS12_WAIT_CERT && ht == 0x0bu) {
			rc = tls12_handle_cert(s, msg, blen);
		} else if ((s->state == TS12_WAIT_SKE || s->state == TS12_WAIT_SHD) && ht == 0x16u) {
			rc = tls_th_append(s, msg, 4u + blen); // optional CertificateStatus (OCSP stapling)
		} else if (s->state == TS12_WAIT_SKE && ht == 0x0cu) {
			rc = tls12_handle_ske(s, msg, blen);
		} else if (s->state == TS12_WAIT_SHD && ht == 0x0eu) {
			rc = tls12_handle_shd(s, msg, blen);
		} else if (s->state == TS12_WAIT_CCS && ht == 0x04u) {
			rc = tls_th_append(s, msg, 4u + blen); // RFC 5077 TLS 1.2 NewSessionTicket
		} else if (s->state == TS12_WAIT_FIN && ht == 0x14u) {
			rc = tls12_handle_finished(s, msg, blen);
		} else if (s->state == TS_ESTABLISHED && !s->is_tls12 && ht == 0x04u) {
			rc = tls_handle_nst(s, msg, blen);
		} else if (s->state == TS_ESTABLISHED && !s->is_tls12 && ht == 0x18u) {
			rc = tls_handle_key_update(s, msg, blen);
		} else {
			return tls_fail_alert(s, 10u, "unexpected handshake msg");
		}
		if (rc != 0) return -1;
		off += 4u + blen;
		// RFC 8446 section 5.1: handshake messages must not span key-change boundaries.
		if (((prev_state == TS_WAIT_SH && (s->rd_encrypted || s->hrr_seen != prev_hrr)) ||
		     (prev_state == TS_WAIT_FIN && s->state == TS_ESTABLISHED) ||
		     (prev_state == TS_ESTABLISHED && ht == 0x18u)) &&
		    off != s->hs_len) {
			return tls_fail_alert(s, 10u, "handshake spans key change");
		}
	}
	if (off > 0) {
		s->hs_len -= off;
		if (s->hs_len) __builtin_memmove(s->hs, s->hs + off, s->hs_len);
	}
	return 0;
}

HW_WASM_EXPORT("hw_tls_new")
uint32_t hw_tls_new(uint32_t host_ptr, uint32_t host_len, uint32_t alpn_flags, uint32_t ech_ptr, uint32_t ech_len) {
	(void)ech_ptr;
	(void)ech_len;
	if (!g_rng_seeded) return 0;
	if (host_len && !hw_wasm_in_bounds(host_ptr, host_len)) return 0;
	uint32_t slot = 0;
	for (uint32_t i = 0; i < TLS_MAX_SESSIONS; i++) {
		if (!g_tls[i] || !g_tls[i]->used) {
			slot = i + 1u;
			break;
		}
	}
	if (!slot) return 0;
	hw_tls_sess *s = g_tls[slot - 1u];
	if (!s) {
		s = (hw_tls_sess *)(uintptr_t)wasm_alloc((int32_t)sizeof(*s));
		g_tls[slot - 1u] = s;
	}
	hw_wasm_zero(s, sizeof(*s));
	s->used = 1;
	s->state = TS_WAIT_SH;
	if (tls_send_client_hello(s, (const uint8_t *)(uintptr_t)host_ptr, host_len, alpn_flags) != 0) {
		hw_tls_free(slot);
		return 0;
	}
	return slot;
}

HW_WASM_EXPORT("hw_tls_set_pin")
int32_t hw_tls_set_pin(uint32_t id, uint32_t pin32_ptr) {
	hw_tls_sess *s = tls_get(id);
	if (!s || !hw_wasm_in_bounds(pin32_ptr, 32u)) return -1;
	__builtin_memcpy(s->pin_sha256, (const uint8_t *)(uintptr_t)pin32_ptr, 32u);
	s->has_pin = 1;
	return 0;
}

HW_WASM_EXPORT("hw_tls_set_spki_pin")
int32_t hw_tls_set_spki_pin(uint32_t id, uint32_t pin32_ptr) {
	hw_tls_sess *s = tls_get(id);
	if (!s || !hw_wasm_in_bounds(pin32_ptr, 32u)) return -1;
	__builtin_memcpy(s->spki_pin_sha256, (const uint8_t *)(uintptr_t)pin32_ptr, 32u);
	s->has_spki_pin = 1;
	return 0;
}

HW_WASM_EXPORT("hw_tls_set_now_ms")
int32_t hw_tls_set_now_ms(double now_ms) {
	if (now_ms == 0.0) {
		g_now_ms = 0;
		return 0;
	}
	if (!(now_ms > 0.0) || now_ms > 9007199254740991.0) return -1;
	g_now_ms = (uint64_t)now_ms;
	return 0;
}

HW_WASM_EXPORT("hw_tls_is_resumed")
int32_t hw_tls_is_resumed(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	return s ? s->is_resumed : -1;
}

HW_WASM_EXPORT("hw_tls_key_update")
int32_t hw_tls_key_update(uint32_t id, uint32_t request_update) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->is_tls12 || s->state != TS_ESTABLISHED) return -1;
	uint8_t msg[5] = {0x18u, 0x00u, 0x00u, 0x01u, (uint8_t)(request_update ? 1u : 0u)};
	if (tls_send_record(s, 0x16u, msg, 5u) != 0) return -1;
	return tls_ratchet_secret(s->cipher, s->c_app_secret, s->wr_key, s->wr_iv, &s->wr_seq);
}

HW_WASM_EXPORT("hw_tls_cipher")
int32_t hw_tls_cipher(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	return s ? (int32_t)s->cipher : -1;
}

HW_WASM_EXPORT("hw_tls_group")
int32_t hw_tls_group(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	return s ? (int32_t)s->group : -1;
}

HW_WASM_EXPORT("hw_tls_last_error")
int32_t hw_tls_last_error(uint32_t id, uint32_t out_ptr, uint32_t out_cap) {
	hw_tls_sess *s = tls_get(id);
	if (!s || !hw_wasm_ensure_range(out_ptr, out_cap)) return 0;
	uint32_t n = s->err_len;
	if (n > out_cap) n = out_cap;
	if (n) __builtin_memcpy((uint8_t *)(uintptr_t)out_ptr, s->err, n);
	return (int32_t)n;
}

HW_WASM_EXPORT("hw_tls_pull_net")
int32_t hw_tls_pull_net(uint32_t id, uint32_t out_ptr, uint32_t out_cap) {
	hw_tls_sess *s = tls_get(id);
	if (!s) return -1;
	uint32_t avail = s->tx_len - s->tx_off;
	if (avail == 0 || out_cap == 0) return 0;
	if (!hw_wasm_ensure_range(out_ptr, avail < out_cap ? avail : out_cap)) return -1;
	uint32_t take = avail < out_cap ? avail : out_cap;
	__builtin_memcpy((uint8_t *)(uintptr_t)out_ptr, s->tx + s->tx_off, take);
	s->tx_off += take;
	if (s->tx_off == s->tx_len) s->tx_off = s->tx_len = 0;
	return (int32_t)take;
}

HW_WASM_EXPORT("hw_tls_feed_net")
int32_t hw_tls_feed_net(uint32_t id, uint32_t in_ptr, uint32_t in_len) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->state == TS_ERR) return -1;
	if (!hw_wasm_in_bounds(in_ptr, in_len)) return -1;
	if (s->state == TS_EOF) return 0;
	if (s->rx_off == s->rx_len) s->rx_off = s->rx_len = 0;
	if (in_len > TLS_RX_CAP - (s->rx_len - s->rx_off)) {
		tls_set_err(s, "rx overflow");
		return -1;
	}
	// Fast path: when no partial record is buffered, parse directly from in_ptr without copying into s->rx.
	const uint8_t *src;
	uint32_t src_len;
	int from_rx = 0;
	if (s->rx_len == 0u) {
		src = (const uint8_t *)(uintptr_t)in_ptr;
		src_len = in_len;
	} else {
		if (s->rx_off && in_len > TLS_RX_CAP - s->rx_len) {
			__builtin_memmove(s->rx, s->rx + s->rx_off, s->rx_len - s->rx_off);
			s->rx_len -= s->rx_off;
			s->rx_off = 0;
		}
		if (in_len) {
			__builtin_memcpy(s->rx + s->rx_len, (const uint8_t *)(uintptr_t)in_ptr, in_len);
			s->rx_len += in_len;
		}
		src = s->rx + s->rx_off;
		src_len = s->rx_len - s->rx_off;
		from_rx = 1;
	}
	uint32_t off = 0;
	uint32_t max_pt_wipe = 0;
	uint8_t *pt_buf = s->pt_tmp;
	while (src_len - off >= 5u && s->state != TS_ERR && s->state != TS_EOF) {
		const uint8_t *rec = src + off;
		uint8_t rtype = rec[0];
		uint32_t rlen = ((uint32_t)rec[3] << 8) | rec[4];
		if (rec[1] != 0x03u) {
			return tls_fail_alert(s, 70u, "bad record version");
		}
		if (src_len - off < 5u + rlen) break;
		if (rtype == 0x14u) {
			if (s->hs_len != 0u || rlen != 1u || rec[5] != 0x01u) {
				return tls_fail_alert(s, 10u, "unexpected ChangeCipherSpec");
			}
			if (s->is_tls12) {
				if (s->state != TS12_WAIT_CCS) {
					return tls_fail_alert(s, 10u, "unexpected ChangeCipherSpec");
				}
				s->rd_encrypted = 1;
				s->rd_seq = 0;
				s->state = TS12_WAIT_FIN;
			} else {
				if (s->state < TS_WAIT_SH || s->state > TS_WAIT_FIN || s->ccs_count >= 2u) {
					return tls_fail_alert(s, 10u, "unexpected ChangeCipherSpec");
				}
				s->ccs_count++;
			}
			off += 5u + rlen;
			continue;
		}
		if (!s->rd_encrypted) {
			if (rtype == 0x16u) {
				if (rlen == 0u) return tls_fail_alert(s, 10u, "empty handshake record");
				if (rlen > 16384u) return tls_fail_alert(s, 22u, "handshake record overflow");
				if (tls_process_hs(s, rec + 5u, rlen) != 0) return -1;
			} else if (rtype == 0x15u) {
				if (rlen != 2u) return tls_fail_alert(s, 10u, "bad alert len");
				return tls_set_alert_err(s, rec[6u]);
			} else {
				return tls_fail_alert(s, 10u, "bad plaintext record");
			}
			off += 5u + rlen;
			continue;
		}
		// Zero-copy direct decrypt into s->app when established so app records skip memcpy + 16 KiB pt_tmp wipe.
		uint8_t *dst = pt_buf;
		int direct_app = 0;
		uint32_t out_max = 0;
		if (s->state == TS_ESTABLISHED && s->hs_len == 0u && rtype == 0x17u && rlen <= HW_WASM_MAX_TLS_REC) {
			uint32_t min_hdr = s->is_tls12 ? ((s->cipher == 0xcca8u) ? 16u : 24u) : 17u;
			if (rlen >= min_hdr) {
				out_max = s->is_tls12 ? (rlen - min_hdr) : (rlen - 16u);
				if (tls_app_reserve(s, out_max) == 0 &&
				    ((rec + 5u + rlen <= s->app + s->app_len) || (rec >= s->app + TLS_APP_CAP))) {
					dst = s->app + s->app_len;
					direct_app = 1;
				}
			}
		}
		if (!direct_app) {
			uint32_t wipe_n = rlen <= sizeof(s->pt_tmp) ? rlen : (uint32_t)sizeof(s->pt_tmp);
			if (wipe_n > max_pt_wipe) max_pt_wipe = wipe_n;
		}
		uint8_t ctype = 0;
		uint32_t consumed = 0;
		int32_t plen = s->is_tls12
		                   ? hw_wasm_tls12_open_raw(s->cipher, s->rd_key, s->rd_iv, s->rd_seq++, rec, src_len - off,
		                                            dst, &ctype, &consumed)
		                   : hw_wasm_tls13_open_raw(s->cipher, s->rd_key, s->rd_iv, s->rd_seq++, rec, src_len - off,
		                                            dst, &ctype, &consumed);
		if (plen < 0) {
			if (direct_app && out_max) hw_wasm_wipe(dst, out_max);
			tls_fail_alert(s, 20u, "record decrypt failed");
			goto err_wipe;
		}
		if (ctype == 0x17u) {
			if (direct_app) {
				if (!s->is_tls12) dst[plen] = 0;
				s->app_len += (uint32_t)plen;
			} else {
				// RFC 8446 section 5.1 / RFC 5246: reject application data before handshake completes
				// (also keeps s->app empty for tls_handle_comp_cert during TS_WAIT_CERT_OR_CR).
				if (s->state != TS_ESTABLISHED || s->hs_len != 0u) {
					tls_fail_alert(s, 10u, "unexpected app data");
					goto err_wipe;
				}
				if (tls_app_reserve(s, (uint32_t)plen) != 0) {
					tls_set_err(s, "app buffer full");
					goto err_wipe;
				}
				__builtin_memcpy(s->app + s->app_len, dst, (uint32_t)plen);
				s->app_len += (uint32_t)plen;
			}
		} else {
			uint32_t wipe_dst = direct_app ? ((uint32_t)plen + (s->is_tls12 ? 0u : 1u)) : 0u;
			int rc = 0;
			if (ctype == 0x16u) {
				rc = (plen == 0) ? tls_fail_alert(s, 10u, "empty handshake record")
				                 : tls_process_hs(s, dst, (uint32_t)plen);
			} else if (ctype == 0x15u) {
				if (plen != 2) {
					rc = tls_fail_alert(s, 10u, "bad alert len");
				} else if (dst[1] == 0u) {
					s->state = TS_EOF;
				} else {
					rc = tls_set_alert_err(s, dst[1]);
				}
			} else {
				rc = tls_fail_alert(s, 10u, "bad inner content type");
			}
			if (wipe_dst) hw_wasm_wipe(dst, wipe_dst);
			if (rc != 0) goto err_wipe;
		}
		off += consumed;
	}
	if (max_pt_wipe) hw_wasm_wipe(pt_buf, max_pt_wipe);
	if (from_rx) {
		s->rx_off += off;
		if (s->rx_off == s->rx_len) s->rx_off = s->rx_len = 0;
	} else if (off < src_len) {
		uint32_t rem = src_len - off;
		__builtin_memcpy(s->rx, src + off, rem);
		s->rx_off = 0;
		s->rx_len = rem;
	}
	return 0;
err_wipe:
	if (max_pt_wipe) hw_wasm_wipe(pt_buf, max_pt_wipe);
	return -1;
}

HW_WASM_EXPORT("hw_tls_is_handshaking")
int32_t hw_tls_is_handshaking(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->state == TS_ERR) return -1;
	return ((s->state >= TS_WAIT_SH && s->state <= TS_WAIT_FIN) ||
	        (s->state >= TS12_WAIT_CERT && s->state <= TS12_WAIT_FIN))
	           ? 1
	           : 0;
}

HW_WASM_EXPORT("hw_tls_alpn")
int32_t hw_tls_alpn(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	return s ? s->alpn : 0;
}

HW_WASM_EXPORT("hw_tls_read_app")
int32_t hw_tls_read_app(uint32_t id, uint32_t out_ptr, uint32_t out_cap) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->state == TS_ERR) return -1;
	uint32_t avail = s->app_len - s->app_off;
	if (avail == 0) return s->state == TS_EOF ? -2 : 0;
	if (out_cap == 0) return 0;
	uint32_t take = avail < out_cap ? avail : out_cap;
	if (!hw_wasm_ensure_range(out_ptr, take)) return -1;
	__builtin_memcpy((uint8_t *)(uintptr_t)out_ptr, s->app + s->app_off, take);
	s->app_off += take;
	if (s->app_off == s->app_len) s->app_off = s->app_len = 0;
	return (int32_t)take;
}

HW_WASM_EXPORT("hw_tls_write_app")
int32_t hw_tls_write_app(uint32_t id, uint32_t in_ptr, uint32_t in_len) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->state != TS_ESTABLISHED) return -1;
	if (!hw_wasm_in_bounds(in_ptr, in_len)) return -1;
	const uint8_t *p = (const uint8_t *)(uintptr_t)in_ptr;
	uint32_t sent = 0;
	while (sent < in_len) {
		uint32_t chunk = in_len - sent;
		if (chunk > 16384u) chunk = 16384u;
		if (tls_send_record(s, 0x17u, p + sent, chunk) != 0) return -1;
		sent += chunk;
	}
	return (int32_t)sent;
}

HW_WASM_EXPORT("hw_tls_close")
void hw_tls_close(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	if (!s || s->state == TS_EOF || s->state == TS_ERR) return;
	if (s->wr_encrypted) {
		uint8_t alert[2] = {1u, 0u}; // warning, close_notify
		(void)tls_send_record(s, 0x15u, alert, 2u);
	}
	s->state = TS_EOF;
}

HW_WASM_EXPORT("hw_tls_free")
void hw_tls_free(uint32_t id) {
	hw_tls_sess *s = tls_get(id);
	if (!s) return;
	tls_wipe_secrets(s);
	hw_wasm_wipe(&s->rsa_sc, sizeof(s->rsa_sc));
	s->used = 0;
}
