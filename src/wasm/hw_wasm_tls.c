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
#include "hw_wasm_mem.h"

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
	uint32_t gr[2 * FE_LIMBS - 1];
	uint32_t f2[FE_LIMBS];
	for (unsigned j = 0; j < FE_LIMBS; j++) {
		gr[FE_LIMBS - 1u - j] = g[j];
		if (j) gr[2u * FE_LIMBS - 1u - j] = 19u * g[j];
		f2[j] = f[j] << (j & 1u);
	}
	uint64_t t[FE_LIMBS];
	for (unsigned k = 0; k < FE_LIMBS; k++) {
		const uint32_t *ff = (k & 1u) ? f : f2;
		const uint32_t *gk = gr + FE_LIMBS - 1u - k;
		uint64_t sum = 0;
		for (unsigned i = 0; i < FE_LIMBS; i++) sum += (uint64_t)ff[i] * gk[i];
		t[k] = sum;
	}
	fe_carry(h, t);
}

static void fe_sq(fe h, const fe f) {
	fe_mul(h, f, f);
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
#define TLS_RX_CAP       20480u
#define TLS_TX_CAP       20480u
#define TLS_APP_CAP      20480u
#define TLS_TH_CAP       24576u
#define TLS_HS_CAP       20480u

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
	int state;
	int alpn; // 0=none, 1=http/1.1, 2=h2
	int is_tls12;
	int tls12_ems;
	uint16_t cipher;
	int has_pin;
	uint8_t pin_sha256[32];
	uint8_t priv[32];
	uint8_t client_pub[32];
	uint8_t client_random[32];
	uint8_t server_random[32];
	uint8_t pms[48];
	uint32_t pms_len;
	uint8_t hs_secret[48];
	uint8_t master_secret[48];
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
	uint32_t rx_len, tx_off, tx_len, app_off, app_len, hs_len, th_len;
	uint8_t rx[TLS_RX_CAP];
	uint8_t tx[TLS_TX_CAP];
	uint8_t app[TLS_APP_CAP];
	uint8_t hs[TLS_HS_CAP];
	uint8_t th[TLS_TH_CAP];
	uint8_t pt_tmp[HW_WASM_MAX_TLS_REC];
	uint8_t err_len;
	char err[96];
} hw_tls_sess;

static hw_tls_sess *g_tls[TLS_MAX_SESSIONS];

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

// Zero g_tls on reset() because wasm_reset rewinds the bump heap that holds allocated sessions.
void hw_wasm_tls_reset_pool(void) {
	for (uint32_t i = 0; i < TLS_MAX_SESSIONS; i++) {
		if (g_tls[i]) {
			hw_wasm_wipe(g_tls[i]->priv, sizeof(g_tls[i]->priv));
			hw_wasm_wipe(g_tls[i]->pms, sizeof(g_tls[i]->pms));
			hw_wasm_wipe(g_tls[i]->rd_key, sizeof(g_tls[i]->rd_key));
			hw_wasm_wipe(g_tls[i]->wr_key, sizeof(g_tls[i]->wr_key));
			g_tls[i] = NULL;
		}
	}
}

static void tls_set_err(hw_tls_sess *s, const char *msg) {
	size_t n = 0;
	while (msg[n] && n < sizeof(s->err) - 1u) {
		s->err[n] = msg[n];
		n++;
	}
	s->err[n] = '\0';
	s->err_len = (uint8_t)n;
	s->state = TS_ERR;
}

static hw_tls_sess *tls_get(uint32_t id) {
	if (id == 0 || id > TLS_MAX_SESSIONS) return NULL;
	hw_tls_sess *s = g_tls[id - 1u];
	return (s && s->used) ? s : NULL;
}

static int tls_tx_append(hw_tls_sess *s, const uint8_t *p, uint32_t n) {
	if (s->tx_off == s->tx_len) s->tx_off = s->tx_len = 0;
	if (n > TLS_TX_CAP - (s->tx_len - s->tx_off)) {
		tls_set_err(s, "tx queue full");
		return -1;
	}
	if (s->tx_off && n > TLS_TX_CAP - s->tx_len) {
		__builtin_memmove(s->tx, s->tx + s->tx_off, s->tx_len - s->tx_off);
		s->tx_len -= s->tx_off;
		s->tx_off = 0;
	}
	__builtin_memcpy(s->tx + s->tx_len, p, n);
	s->tx_len += n;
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
		uint8_t hdr[5] = {ctype, 0x03, 0x03, (uint8_t)(len >> 8), (uint8_t)len};
		if (tls_tx_append(s, hdr, 5u) != 0) return -1;
		return tls_tx_append(s, pt, len);
	}
	if (len > 16384u) return -1;
	if (s->tx_off == s->tx_len) s->tx_off = s->tx_len = 0;
	uint32_t need = 5u + len + 24u;
	if (need > TLS_TX_CAP - (s->tx_len - s->tx_off)) {
		tls_set_err(s, "tx queue full");
		return -1;
	}
	if (s->tx_off && need > TLS_TX_CAP - s->tx_len) {
		__builtin_memmove(s->tx, s->tx + s->tx_off, s->tx_len - s->tx_off);
		s->tx_len -= s->tx_off;
		s->tx_off = 0;
	}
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

// Chrome-shaped TLS 1.3 + TLS 1.2 ClientHello (RFC 8446 + RFC 5246 + RFC 8701 GREASE).
static int tls_send_client_hello(hw_tls_sess *s, const uint8_t *host, uint32_t host_len, uint32_t alpn_flags) {
	static const uint8_t base[32] = {9};
	uint8_t sid[32], grease_r[5];
	rng_bytes(s->priv, 32u);
	rng_bytes(s->client_random, 32u);
	rng_bytes(sid, 32u);
	rng_bytes(grease_r, sizeof(grease_r));
	if (x25519_raw(s->client_pub, s->priv, base) != 0) {
		tls_set_err(s, "x25519 keygen failed");
		return -1;
	}
	uint16_t g_cs = grease_val(grease_r[0]);
	uint16_t g_grp = grease_val(grease_r[1]);
	uint16_t g_ext1 = grease_val(grease_r[2]);
	uint16_t g_ext2 = grease_val((uint8_t)(grease_r[2] ^ 0x40u)); // distinct from g_ext1 per RFC 8701
	uint16_t g_ver = grease_val(grease_r[3]);
	uint8_t ext[768];
	uint32_t ext_len = 0;

	// 1. GREASE extension 1 (empty)
	ext_put_hdr(ext, &ext_len, g_ext1, 0u);
	// 2. SNI (0x0000)
	if (host_len > 0 && host_len <= 253u) {
		ext_put_hdr(ext, &ext_len, 0x0000u, (uint16_t)(host_len + 5u));
		ext_put_u16(ext, &ext_len, (uint16_t)(host_len + 3u));
		ext[ext_len++] = 0x00;
		ext_put_u16(ext, &ext_len, (uint16_t)host_len);
		__builtin_memcpy(ext + ext_len, host, host_len);
		ext_len += host_len;
	}
	// 3. extended_master_secret (0x0017) & 4. renegotiation_info (0xff01)
	ext_put_hdr(ext, &ext_len, 0x0017u, 0u);
	static const uint8_t ext_ri[] = {0xff, 0x01, 0x00, 0x01, 0x00};
	__builtin_memcpy(ext + ext_len, ext_ri, sizeof(ext_ri));
	ext_len += sizeof(ext_ri);
	// 5. supported_groups (0x000a): GREASE, x25519, secp256r1 (so OpenSSL accepts P-256 ECDSA certs in TLS 1.2)
	ext_put_hdr(ext, &ext_len, 0x000au, 8u);
	ext_put_u16(ext, &ext_len, 6u);
	ext_put_u16(ext, &ext_len, g_grp);
	ext_put_u16(ext, &ext_len, 0x001du);
	ext_put_u16(ext, &ext_len, 0x0017u);
	// 6. ec_point_formats (0x000b) & 7. session_ticket (0x0023)
	static const uint8_t ext_ecpf[] = {0x00, 0x0b, 0x00, 0x02, 0x01, 0x00};
	__builtin_memcpy(ext + ext_len, ext_ecpf, sizeof(ext_ecpf));
	ext_len += sizeof(ext_ecpf);
	ext_put_hdr(ext, &ext_len, 0x0023u, 0u);
	// 8. ALPN (0x0010): bit0=h2, bit1=http/1.1
	uint32_t alpn_list_len = ((alpn_flags & 1u) ? 3u : 0u) + ((alpn_flags & 2u) ? 9u : 0u);
	if (alpn_list_len > 0) {
		ext_put_hdr(ext, &ext_len, 0x0010u, (uint16_t)(alpn_list_len + 2u));
		ext_put_u16(ext, &ext_len, (uint16_t)alpn_list_len);
		if (alpn_flags & 1u) {
			ext[ext_len++] = 2u;
			ext[ext_len++] = 'h';
			ext[ext_len++] = '2';
		}
		if (alpn_flags & 2u) {
			static const uint8_t h1[] = {8u, 'h', 't', 't', 'p', '/', '1', '.', '1'};
			__builtin_memcpy(ext + ext_len, h1, sizeof(h1));
			ext_len += sizeof(h1);
		}
	}
	// 9. status_request (0x0005, OCSP)
	static const uint8_t ext_ocsp[] = {0x00, 0x05, 0x00, 0x05, 0x01, 0x00, 0x00, 0x00, 0x00};
	__builtin_memcpy(ext + ext_len, ext_ocsp, sizeof(ext_ocsp));
	ext_len += sizeof(ext_ocsp);
	// 10. signature_algorithms (0x000d)
	static const uint8_t ext_sa[] = {0x00, 0x0d, 0x00, 0x12, 0x00, 0x10, 0x04, 0x03, 0x08, 0x04, 0x04,
	                                 0x01, 0x05, 0x03, 0x08, 0x05, 0x05, 0x01, 0x08, 0x06, 0x06, 0x01};
	__builtin_memcpy(ext + ext_len, ext_sa, sizeof(ext_sa));
	ext_len += sizeof(ext_sa);
	// 11. signed_certificate_timestamp (0x0012)
	ext_put_hdr(ext, &ext_len, 0x0012u, 0u);
	// 12. key_share (0x0033): GREASE (1 B dummy) + x25519 (32 B real share)
	ext_put_hdr(ext, &ext_len, 0x0033u, 43u);
	ext_put_u16(ext, &ext_len, 41u);
	ext_put_u16(ext, &ext_len, g_grp);
	ext_put_u16(ext, &ext_len, 1u);
	ext[ext_len++] = 0x00;
	ext_put_u16(ext, &ext_len, 0x001du);
	ext_put_u16(ext, &ext_len, 32u);
	__builtin_memcpy(ext + ext_len, s->client_pub, 32u);
	ext_len += 32u;
	// 13. psk_key_exchange_modes (0x002d): psk_dhe_ke (1)
	static const uint8_t ext_psk[] = {0x00, 0x2d, 0x00, 0x02, 0x01, 0x01};
	__builtin_memcpy(ext + ext_len, ext_psk, sizeof(ext_psk));
	ext_len += sizeof(ext_psk);
	// 14. supported_versions (0x002b): GREASE, TLS 1.3 (0x0304), TLS 1.2 (0x0303)
	ext_put_hdr(ext, &ext_len, 0x002bu, 7u);
	ext[ext_len++] = 6u;
	ext_put_u16(ext, &ext_len, g_ver);
	ext_put_u16(ext, &ext_len, 0x0304u);
	ext_put_u16(ext, &ext_len, 0x0303u);
	// 15. GREASE extension 2 (1-byte payload)
	ext_put_hdr(ext, &ext_len, g_ext2, 1u);
	ext[ext_len++] = 0x00;

	// Cipher suites: GREASE, TLS 1.3 (0x1303, 0x1301, 0x1302), TLS 1.2 (ECDHE + RSA GCM/ChaCha)
	static const uint16_t suites[] = {
	    0x1303u, 0x1301u, 0x1302u,
	    0xc02bu, 0xc02fu, 0xc02cu, 0xc030u, 0xcca8u, 0x009cu, 0x009du,
	};
	uint32_t cs_len = (uint32_t)(2u + sizeof(suites));
	uint8_t msg[1024];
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
	msg[pos++] = 32u; // legacy_session_id (middlebox compatibility)
	__builtin_memcpy(msg + pos, sid, 32u);
	pos += 32u;
	ext_put_u16(msg, &pos, (uint16_t)cs_len);
	ext_put_u16(msg, &pos, g_cs);
	for (size_t i = 0; i < sizeof(suites) / sizeof(suites[0]); i++) ext_put_u16(msg, &pos, suites[i]);
	msg[pos++] = 0x01;
	msg[pos++] = 0x00;
	ext_put_u16(msg, &pos, (uint16_t)ext_len);
	__builtin_memcpy(msg + pos, ext, ext_len);
	pos += ext_len;
	if (tls_th_append(s, msg, pos) != 0) return -1;
	return tls_send_record(s, 0x16u, msg, pos);
}

static int tls_check_leaf_pin(hw_tls_sess *s, const uint8_t *cert, uint32_t cert_len) {
	// Fail closed (#3591): reject any unpinned peer certificate until full X.509 chain and
	// signature verification are implemented.
	if (!s->has_pin) {
		tls_set_err(s, "cert pin required (unpinned X.509 verification unsupported)");
		return -1;
	}
	uint8_t digest[32];
	hw_wasm_sha256_raw(cert, cert_len, digest);
	if (!hw_wasm_ct_equal(digest, s->pin_sha256, 32u)) {
		tls_set_err(s, "cert pin mismatch");
		return -1;
	}
	return 0;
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
	int got_v13 = 0, got_v12 = 0, got_ks = 0;
	uint8_t peer_pub[32];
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
			} else if (et == 0x0033u && el == 36u && b[pos] == 0x00 && b[pos + 1u] == 0x1d && b[pos + 2u] == 0x00 &&
			           b[pos + 3u] == 0x20) {
				__builtin_memcpy(peer_pub, b + pos + 4u, 32u);
				got_ks = 1;
			} else if (et == 0x0017u && el == 0u) {
				s->tls12_ems = 1;
			} else if (et == 0x0010u && el >= 4u) {
				uint32_t plen = b[pos + 2u];
				if (plen == 2u && el >= 5u && b[pos + 3u] == 'h' && b[pos + 4u] == '2') {
					s->alpn = 2;
				} else if (plen == 8u && el >= 11u) {
					s->alpn = 1;
				}
			}
			pos += el;
		}
	}
	if (got_v13) {
		if (cipher != 0x1303u && cipher != 0x1301u && cipher != 0x1302u) {
			tls_set_err(s, "unsupported cipher");
			return -1;
		}
		if (!got_ks) {
			tls_set_err(s, "SH missing x25519 share");
			return -1;
		}
		uint8_t shared[32], zero48[48] = {0}, early[48], derived[48], empty_hash[48], th_hash[48];
		size_t hlen = tls_hash_len(cipher);
		if (x25519_raw(shared, s->priv, peer_pub) != 0) {
			tls_set_err(s, "bad x25519 peer share");
			return -1;
		}
		hw_wasm_wipe(s->priv, 32u);
		tls_hmac_raw(cipher, zero48, hlen, zero48, hlen, early);
		tls_hash_raw(cipher, zero48, 0u, empty_hash);
		(void)tls13_hkdf_expand(cipher, early, "derived", 7u, empty_hash, hlen, derived, hlen);
		tls_hmac_raw(cipher, derived, hlen, shared, 32u, s->hs_secret);
		hw_wasm_wipe(shared, 32u);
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
	if (body_len < 2u) return -1;
	const uint8_t *b = msg + 4;
	uint32_t ext_len = ((uint32_t)b[0] << 8) | b[1];
	if (2u + ext_len > body_len) {
		tls_set_err(s, "bad EE len");
		return -1;
	}
	uint32_t pos = 2u, end = 2u + ext_len;
	while (pos + 4u <= end) {
		uint16_t et = (uint16_t)(((uint16_t)b[pos] << 8) | b[pos + 1u]);
		uint32_t el = ((uint32_t)b[pos + 2u] << 8) | b[pos + 3u];
		pos += 4u;
		if (pos + el > end) {
			tls_set_err(s, "bad EE ext");
			return -1;
		}
		if (et == 0x0010u && el >= 4u) {
			uint32_t plen = b[pos + 2u];
			if (plen == 2u && el >= 5u && b[pos + 3u] == 'h' && b[pos + 4u] == '2') {
				s->alpn = 2;
			} else if (plen == 8u && el >= 11u) {
				s->alpn = 1;
			}
		}
		pos += el;
	}
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = TS_WAIT_CERT_OR_CR;
	return 0;
}

static int tls_handle_cert(hw_tls_sess *s, const uint8_t *msg, uint32_t body_len) {
	const uint8_t *b = msg + 4;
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
	if (list_len < 3u || pos + list_len > body_len) {
		tls_set_err(s, "bad Certificate list");
		return -1;
	}
	uint32_t cert_len = ((uint32_t)b[pos] << 16) | ((uint32_t)b[pos + 1u] << 8) | b[pos + 2u];
	pos += 3u;
	if (cert_len == 0 || pos + cert_len > body_len) {
		tls_set_err(s, "bad leaf cert");
		return -1;
	}
	if (tls_check_leaf_pin(s, b + pos, cert_len) != 0) return -1;
	if (tls_th_append(s, msg, 4u + body_len) != 0) return -1;
	s->state = TS_WAIT_CV;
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
	uint32_t cert_len = ((uint32_t)b[3] << 16) | ((uint32_t)b[4] << 8) | b[5];
	if (cert_len == 0u || 6u + cert_len > body_len) {
		tls_set_err(s, "bad TLS1.2 leaf cert");
		return -1;
	}
	if (tls_check_leaf_pin(s, b + 6u, cert_len) != 0) return -1;
	if (tls12_is_rsa_kx(s->cipher)) {
		if (x509_extract_rsa_pub(b + 6u, cert_len, s->rsa_n, &s->rsa_n_len, s->rsa_e, &s->rsa_e_len) != 0) {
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
	if (body_len < 36u || b[0] != 0x03u || b[1] != 0x00u || b[2] != 0x1du || b[3] != 32u) {
		tls_set_err(s, "unsupported TLS1.2 SKE curve");
		return -1;
	}
	if (x25519_raw(s->pms, s->priv, b + 4u) != 0) {
		tls_set_err(s, "bad TLS1.2 x25519 share");
		return -1;
	}
	s->pms_len = 32u;
	hw_wasm_wipe(s->priv, 32u);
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
		uint32_t body = 33u;
		cke[0] = 0x10u;
		cke[1] = 0x00u;
		cke[2] = 0x00u;
		cke[3] = (uint8_t)body;
		cke[4] = 32u;
		__builtin_memcpy(cke + 5u, s->client_pub, 32u);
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
	uint8_t c_fin_key[48], cfin[52];
	(void)tls13_hkdf_expand(s->cipher, s->c_hs_secret, "finished", 8u, NULL, 0u, c_fin_key, hlen);
	cfin[0] = 0x14;
	cfin[1] = 0x00;
	cfin[2] = 0x00;
	cfin[3] = (uint8_t)hlen;
	tls_hmac_raw(s->cipher, c_fin_key, hlen, th_hash, hlen, cfin + 4u);
	hw_wasm_wipe(c_fin_key, sizeof(c_fin_key));
	if (tls_send_record(s, 0x16u, cfin, (uint32_t)(4u + hlen)) != 0) return -1;
	tls_derive_traffic(s->cipher, s->s_app_secret, s->rd_key, s->rd_iv);
	tls_derive_traffic(s->cipher, s->c_app_secret, s->wr_key, s->wr_iv);
	s->rd_seq = 0;
	s->wr_seq = 0;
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
		if (s->hs_len - off < 4u + blen) break;
		int rc = 0;
		if (s->state == TS_WAIT_SH && ht == 0x02u) {
			rc = tls_handle_sh(s, msg, blen);
		} else if (s->state == TS_WAIT_EE && ht == 0x08u) {
			rc = tls_handle_ee(s, msg, blen);
		} else if (s->state == TS_WAIT_CERT_OR_CR && ht == 0x0du) {
			rc = tls_th_append(s, msg, 4u + blen);
		} else if (s->state == TS_WAIT_CERT_OR_CR && ht == 0x0bu) {
			rc = tls_handle_cert(s, msg, blen);
		} else if (s->state == TS_WAIT_CV && ht == 0x0fu) {
			rc = tls_th_append(s, msg, 4u + blen);
			if (rc == 0) s->state = TS_WAIT_FIN;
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
		} else if (s->state == TS_ESTABLISHED && ht == 0x04u) {
			rc = 0; // Ignore post-handshake NewSessionTicket
		} else {
			tls_set_err(s, "unexpected handshake msg");
			return -1;
		}
		if (rc != 0) return -1;
		off += 4u + blen;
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
	if (in_len > TLS_RX_CAP - s->rx_len) {
		tls_set_err(s, "rx overflow");
		return -1;
	}
	if (in_len) {
		__builtin_memcpy(s->rx + s->rx_len, (const uint8_t *)(uintptr_t)in_ptr, in_len);
		s->rx_len += in_len;
	}
	uint32_t off = 0;
	uint8_t *pt_buf = s->pt_tmp;
	while (s->rx_len - off >= 5u && s->state != TS_ERR && s->state != TS_EOF) {
		const uint8_t *rec = s->rx + off;
		uint8_t rtype = rec[0];
		uint32_t rlen = ((uint32_t)rec[3] << 8) | rec[4];
		if (s->rx_len - off < 5u + rlen) break;
		if (rtype == 0x14u) {
			if (s->is_tls12) {
				if (s->state != TS12_WAIT_CCS || rlen != 1u || rec[5] != 0x01u) {
					tls_set_err(s, "unexpected ChangeCipherSpec");
					return -1;
				}
				s->rd_encrypted = 1;
				s->rd_seq = 0;
				s->state = TS12_WAIT_FIN;
			}
			off += 5u + rlen;
			continue;
		}
		if (!s->rd_encrypted) {
			if (rtype == 0x16u) {
				if (tls_process_hs(s, rec + 5u, rlen) != 0) return -1;
			} else if (rtype == 0x15u) {
				tls_set_err(s, "server alert");
				return -1;
			} else {
				tls_set_err(s, "bad plaintext record");
				return -1;
			}
			off += 5u + rlen;
			continue;
		}
		uint8_t ctype = 0;
		uint32_t consumed = 0;
		int32_t plen = s->is_tls12
		                   ? hw_wasm_tls12_open_raw(s->cipher, s->rd_key, s->rd_iv, s->rd_seq++, rec, s->rx_len - off,
		                                            pt_buf, &ctype, &consumed)
		                   : hw_wasm_tls13_open_raw(s->cipher, s->rd_key, s->rd_iv, s->rd_seq++, rec, s->rx_len - off,
		                                            pt_buf, &ctype, &consumed);
		if (plen < 0) {
			tls_set_err(s, "record decrypt failed");
			hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
			return -1;
		}
		if (ctype == 0x16u) {
			if (tls_process_hs(s, pt_buf, (uint32_t)plen) != 0) {
				hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
				return -1;
			}
		} else if (ctype == 0x17u) {
			if (s->app_off == s->app_len) s->app_off = s->app_len = 0;
			if ((uint32_t)plen > TLS_APP_CAP - (s->app_len - s->app_off)) {
				tls_set_err(s, "app buffer full");
				hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
				return -1;
			}
			if (s->app_off && (uint32_t)plen > TLS_APP_CAP - s->app_len) {
				__builtin_memmove(s->app, s->app + s->app_off, s->app_len - s->app_off);
				s->app_len -= s->app_off;
				s->app_off = 0;
			}
			__builtin_memcpy(s->app + s->app_len, pt_buf, (uint32_t)plen);
			s->app_len += (uint32_t)plen;
		} else if (ctype == 0x15u) {
			if (plen >= 2 && pt_buf[1] == 0u) {
				s->state = TS_EOF;
			} else {
				tls_set_err(s, "fatal alert");
				hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
				return -1;
			}
		} else {
			tls_set_err(s, "bad inner content type");
			hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
			return -1;
		}
		off += consumed;
	}
	hw_wasm_wipe(pt_buf, sizeof(s->pt_tmp));
	if (off > 0) {
		s->rx_len -= off;
		if (s->rx_len) __builtin_memmove(s->rx, s->rx + off, s->rx_len);
	}
	return 0;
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
	hw_wasm_wipe(s->priv, sizeof(s->priv));
	hw_wasm_wipe(s->pms, sizeof(s->pms));
	hw_wasm_wipe(s->hs_secret, sizeof(s->hs_secret));
	hw_wasm_wipe(s->master_secret, sizeof(s->master_secret));
	hw_wasm_wipe(s->s_hs_secret, sizeof(s->s_hs_secret));
	hw_wasm_wipe(s->c_hs_secret, sizeof(s->c_hs_secret));
	hw_wasm_wipe(s->s_app_secret, sizeof(s->s_app_secret));
	hw_wasm_wipe(s->c_app_secret, sizeof(s->c_app_secret));
	hw_wasm_wipe(s->rd_key, sizeof(s->rd_key));
	hw_wasm_wipe(s->wr_key, sizeof(s->wr_key));
	hw_wasm_wipe(&s->rsa_sc, sizeof(s->rsa_sc));
	s->used = 0;
}
