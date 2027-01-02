/*
 * hw_wasm_sig.c - freestanding signature verification (ECDSA P-256/P-384, RSA-PSS, RSA-PKCS1, Ed25519)
 * and SHA-256/384/512 for holywisp-client.wasm.
 *
 * Pure ISO C11 (zero libc imports, zero __int128, zero platform #ifs).
 */
#include "hw_wasm_sig.h"
#include "hw_wasm_mem.h"

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

// ===========================================================================
// Small freestanding helpers
// ===========================================================================

static void sig_zero(void *p, size_t n) {
	if (n) __builtin_memset(p, 0, n);
}

static void sig_copy(void *dst, const void *src, size_t n) {
	if (n && dst != src) __builtin_memmove(dst, src, n);
}

static int sig_ct_eq(const uint8_t *a, const uint8_t *b, size_t n) {
	uint32_t diff = 0;
	for (size_t i = 0; i < n; i++) diff |= (uint32_t)(a[i] ^ b[i]);
	return diff == 0;
}

static inline void sig_put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline void sig_put_be64(uint8_t *p, uint64_t v) {
	sig_put_be32(p, (uint32_t)(v >> 32));
	sig_put_be32(p + 4, (uint32_t)v);
}

static inline uint32_t sig_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void sig_put_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static size_t sig_cstr_len(const char *s) {
	size_t n = 0;
	while (s[n] != '\0') n++;
	return n;
}

// ===========================================================================
// SHA-256 (FIPS 180-4) - reuses hw_wasm_crypto.c SIMD128 kernel
// ===========================================================================

typedef struct sha256_ctx {
	uint32_t h[8];
	uint64_t total;
	uint8_t buf[64];
	size_t buf_len;
} sha256_ctx;

static void sha256_init(sha256_ctx *ctx) {
	ctx->h[0] = 0x6a09e667u;
	ctx->h[1] = 0xbb67ae85u;
	ctx->h[2] = 0x3c6ef372u;
	ctx->h[3] = 0xa54ff53au;
	ctx->h[4] = 0x510e527fu;
	ctx->h[5] = 0x9b05688cu;
	ctx->h[6] = 0x1f83d9abu;
	ctx->h[7] = 0x5be0cd19u;
	ctx->total = 0;
	ctx->buf_len = 0;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t *in, size_t len) {
	ctx->total += (uint64_t)len;
	while (len > 0) {
		size_t take = 64 - ctx->buf_len;
		if (take > len) take = len;
		sig_copy(ctx->buf + ctx->buf_len, in, take);
		ctx->buf_len += take;
		in += take;
		len -= take;
		if (ctx->buf_len == 64) {
			hw_wasm_sha256_compress(ctx->h, ctx->buf);
			ctx->buf_len = 0;
		}
	}
}

static void sha256_final(sha256_ctx *ctx, uint8_t out[32]) {
	uint64_t bits = ctx->total * 8u;
	uint8_t pad = 0x80;
	sha256_update(ctx, &pad, 1);
	uint8_t z = 0;
	while (ctx->buf_len != 56) sha256_update(ctx, &z, 1);
	uint8_t len_be[8];
	sig_put_be64(len_be, bits);
	sha256_update(ctx, len_be, 8);
	for (size_t i = 0; i < 8; i++) sig_put_be32(out + i * 4, ctx->h[i]);
}

void hw_sig_sha256(const uint8_t *in, size_t len, uint8_t out[32]) {
	sha256_ctx ctx;
	sha256_init(&ctx);
	if (len > 0) sha256_update(&ctx, in, len);
	sha256_final(&ctx, out);
}

// ===========================================================================
// SHA-384 / SHA-512 (FIPS 180-4) - reuses hw_wasm_crypto.c kernel
// ===========================================================================

typedef struct sha512_ctx {
	uint64_t h[8];
	uint64_t total_lo;
	uint64_t total_hi;
	uint8_t buf[128];
	size_t buf_len;
	int is_384;
} sha512_ctx;

static void sha512_init(sha512_ctx *ctx, int is_384) {
	ctx->is_384 = is_384;
	if (is_384) {
		ctx->h[0] = 0xcbbb9d5dc1059ed8ULL;
		ctx->h[1] = 0x629a292a367cd507ULL;
		ctx->h[2] = 0x9159015a3070dd17ULL;
		ctx->h[3] = 0x152fecd8f70e5939ULL;
		ctx->h[4] = 0x67332667ffc00b31ULL;
		ctx->h[5] = 0x8eb44a8768581511ULL;
		ctx->h[6] = 0xdb0c2e0d64f98fa7ULL;
		ctx->h[7] = 0x47b5481dbefa4fa4ULL;
	} else {
		ctx->h[0] = 0x6a09e667f3bcc908ULL;
		ctx->h[1] = 0xbb67ae8584caa73bULL;
		ctx->h[2] = 0x3c6ef372fe94f82bULL;
		ctx->h[3] = 0xa54ff53a5f1d36f1ULL;
		ctx->h[4] = 0x510e527fade682d1ULL;
		ctx->h[5] = 0x9b05688c2b3e6c1fULL;
		ctx->h[6] = 0x1f83d9abfb41bd6bULL;
		ctx->h[7] = 0x5be0cd19137e2179ULL;
	}
	ctx->total_lo = 0;
	ctx->total_hi = 0;
	ctx->buf_len = 0;
}

static void sha512_update(sha512_ctx *ctx, const uint8_t *in, size_t len) {
	uint64_t add = (uint64_t)len;
	uint64_t nlo = ctx->total_lo + add;
	if (nlo < ctx->total_lo) ctx->total_hi++;
	ctx->total_lo = nlo;
	while (len > 0) {
		size_t take = 128 - ctx->buf_len;
		if (take > len) take = len;
		sig_copy(ctx->buf + ctx->buf_len, in, take);
		ctx->buf_len += take;
		in += take;
		len -= take;
		if (ctx->buf_len == 128) {
			hw_wasm_sha512_compress(ctx->h, ctx->buf);
			ctx->buf_len = 0;
		}
	}
}

static void sha512_final(sha512_ctx *ctx, uint8_t *out) {
	uint64_t bits_hi = (ctx->total_hi << 3) | (ctx->total_lo >> 61);
	uint64_t bits_lo = ctx->total_lo << 3;
	uint8_t pad = 0x80;
	sha512_update(ctx, &pad, 1);
	uint8_t z = 0;
	while (ctx->buf_len != 112) sha512_update(ctx, &z, 1);
	uint8_t len_be[16];
	sig_put_be64(len_be, bits_hi);
	sig_put_be64(len_be + 8, bits_lo);
	sha512_update(ctx, len_be, 16);
	size_t words = ctx->is_384 ? 6u : 8u;
	for (size_t i = 0; i < words; i++) sig_put_be64(out + i * 8, ctx->h[i]);
}

void hw_sig_sha384(const uint8_t *in, size_t len, uint8_t out[48]) {
	sha512_ctx ctx;
	sha512_init(&ctx, 1);
	if (len > 0) sha512_update(&ctx, in, len);
	sha512_final(&ctx, out);
}

void hw_sig_sha512(const uint8_t *in, size_t len, uint8_t out[64]) {
	sha512_ctx ctx;
	sha512_init(&ctx, 0);
	if (len > 0) sha512_update(&ctx, in, len);
	sha512_final(&ctx, out);
}

size_t hw_sig_hash_len(int hash_alg) {
	switch (hash_alg) {
	case HW_SIG_HASH_SHA256:
		return 32;
	case HW_SIG_HASH_SHA384:
		return 48;
	case HW_SIG_HASH_SHA512:
		return 64;
	default:
		return 0;
	}
}

int hw_sig_hash(int hash_alg, const uint8_t *in, size_t len, uint8_t out[64], size_t *out_len) {
	switch (hash_alg) {
	case HW_SIG_HASH_SHA256:
		hw_sig_sha256(in, len, out);
		if (out_len) *out_len = 32;
		return HW_SIG_OK;
	case HW_SIG_HASH_SHA384:
		hw_sig_sha384(in, len, out);
		if (out_len) *out_len = 48;
		return HW_SIG_OK;
	case HW_SIG_HASH_SHA512:
		hw_sig_sha512(in, len, out);
		if (out_len) *out_len = 64;
		return HW_SIG_OK;
	default:
		return HW_SIG_ERR_UNSUPPORTED;
	}
}

// Unified streaming hash wrapper for MGF1 / RSA-PSS / TLS 1.3 CertificateVerify.
typedef struct hash_ctx {
	int alg;
	sha256_ctx s256;
	sha512_ctx s512;
} hash_ctx;

static int hash_init(hash_ctx *c, int alg) {
	c->alg = alg;
	if (alg == HW_SIG_HASH_SHA256) {
		sha256_init(&c->s256);
		return 0;
	}
	if (alg == HW_SIG_HASH_SHA384) {
		sha512_init(&c->s512, 1);
		return 0;
	}
	if (alg == HW_SIG_HASH_SHA512) {
		sha512_init(&c->s512, 0);
		return 0;
	}
	return -1;
}

static void hash_update(hash_ctx *c, const uint8_t *in, size_t len) {
	if (len == 0) return;
	if (c->alg == HW_SIG_HASH_SHA256)
		sha256_update(&c->s256, in, len);
	else
		sha512_update(&c->s512, in, len);
}

static void hash_final(hash_ctx *c, uint8_t out[64]) {
	if (c->alg == HW_SIG_HASH_SHA256)
		sha256_final(&c->s256, out);
	else
		sha512_final(&c->s512, out);
}

// ===========================================================================
// Generic fixed-width little-endian uint32_t bignum & Montgomery engine
// ===========================================================================

#define BN_MAX_LIMBS 128u // 4096 bits

static void bn_zero(uint32_t *r, size_t nl) {
	for (size_t i = 0; i < nl; i++) r[i] = 0;
}

static void bn_copy(uint32_t *dst, const uint32_t *src, size_t nl) {
	for (size_t i = 0; i < nl; i++) dst[i] = src[i];
}

static int bn_is_zero(const uint32_t *a, size_t nl) {
	uint32_t acc = 0;
	for (size_t i = 0; i < nl; i++) acc |= a[i];
	return acc == 0;
}

static int bn_ct_eq(const uint32_t *a, const uint32_t *b, size_t nl) {
	uint32_t diff = 0;
	for (size_t i = 0; i < nl; i++) diff |= (a[i] ^ b[i]);
	return diff == 0;
}

// Constant-time comparison: returns 1 if a < b, 0 if a >= b.
static uint32_t bn_lt(const uint32_t *a, const uint32_t *b, size_t nl) {
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t diff = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
		borrow = (diff >> 63) & 1u;
	}
	return (uint32_t)borrow;
}

static void bn_from_be(uint32_t *r, size_t nl, const uint8_t *be, size_t len) {
	bn_zero(r, nl);
	for (size_t i = 0; i < len; i++) {
		size_t byte_pos = len - 1u - i;
		size_t limb = i / 4u;
		if (limb < nl) r[limb] |= (uint32_t)be[byte_pos] << ((i % 4u) * 8u);
	}
}

static void bn_to_be(uint8_t *be, size_t len, const uint32_t *a, size_t nl) {
	for (size_t i = 0; i < len; i++) {
		size_t byte_pos = len - 1u - i;
		size_t limb = i / 4u;
		be[byte_pos] = (limb < nl) ? (uint8_t)(a[limb] >> ((i % 4u) * 8u)) : 0;
	}
}

static uint32_t bn_n0inv(uint32_t n0) {
	// Newton-Raphson inversion mod 2^32 for odd n0, returning -n0^(-1) mod 2^32.
	uint32_t x = n0;
	for (int i = 0; i < 4; i++) x *= 2u - n0 * x;
	return 0u - x;
}

// Shared SOS Montgomery reduction: reduces t[0..2*nl-1] -> r[0..nl-1] mod m.
static void bn_mont_red(uint32_t *r, uint32_t *t, const uint32_t *m, uint32_t n0inv, size_t nl) {
	uint32_t top = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t mi = (uint64_t)(t[i] * n0inv);
		uint64_t carry = ((uint64_t)t[i] + mi * (uint64_t)m[0]) >> 32;
		size_t j = 1u;
		for (; j + 3u < nl; j += 4u) {
			uint64_t u = (uint64_t)t[i + j] + mi * (uint64_t)m[j] + carry;
			t[i + j] = (uint32_t)u;
			carry = u >> 32;
			u = (uint64_t)t[i + j + 1u] + mi * (uint64_t)m[j + 1u] + carry;
			t[i + j + 1u] = (uint32_t)u;
			carry = u >> 32;
			u = (uint64_t)t[i + j + 2u] + mi * (uint64_t)m[j + 2u] + carry;
			t[i + j + 2u] = (uint32_t)u;
			carry = u >> 32;
			u = (uint64_t)t[i + j + 3u] + mi * (uint64_t)m[j + 3u] + carry;
			t[i + j + 3u] = (uint32_t)u;
			carry = u >> 32;
		}
		for (; j < nl; j++) {
			uint64_t u = (uint64_t)t[i + j] + mi * (uint64_t)m[j] + carry;
			t[i + j] = (uint32_t)u;
			carry = u >> 32;
		}
		for (size_t k = i + nl; carry != 0 && k < 2u * nl; k++) {
			uint64_t u = (uint64_t)t[k] + carry;
			t[k] = (uint32_t)u;
			carry = u >> 32;
		}
		top += (uint32_t)carry;
	}
	uint32_t diff[BN_MAX_LIMBS];
	uint64_t borrow = 0;
	for (size_t j = 0; j < nl; j++) {
		uint64_t d = (uint64_t)t[nl + j] - (uint64_t)m[j] - borrow;
		diff[j] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(top | (borrow ^ 1u));
	for (size_t j = 0; j < nl; j++) r[j] = (diff[j] & mask) | (t[nl + j] & ~mask);
}

// SOS Montgomery multiplication: r = a * b * R^(-1) mod m, where R = 2^(32*nl), m odd.
static void bn_mont_mul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, uint32_t n0inv,
                        size_t nl) {
	uint32_t t[2u * BN_MAX_LIMBS + 2u];
	for (size_t i = 0; i < 2u * nl + 2u; i++) t[i] = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t carry = 0, bi = b[i];
		size_t j = 0;
		for (; j + 3u < nl; j += 4u) {
			uint64_t v = (uint64_t)t[i + j] + (uint64_t)a[j] * bi + carry;
			t[i + j] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 1u] + (uint64_t)a[j + 1u] * bi + carry;
			t[i + j + 1u] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 2u] + (uint64_t)a[j + 2u] * bi + carry;
			t[i + j + 2u] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 3u] + (uint64_t)a[j + 3u] * bi + carry;
			t[i + j + 3u] = (uint32_t)v;
			carry = v >> 32;
		}
		for (; j < nl; j++) {
			uint64_t v = (uint64_t)t[i + j] + (uint64_t)a[j] * bi + carry;
			t[i + j] = (uint32_t)v;
			carry = v >> 32;
		}
		t[i + nl] = (uint32_t)carry;
	}
	bn_mont_red(r, t, m, n0inv, nl);
}

static void bn_dbl_mod(uint32_t *r, const uint32_t *a, const uint32_t *m, size_t nl) {
	uint32_t diff[BN_MAX_LIMBS];
	uint32_t c = 0;
	for (size_t i = 0; i < nl; i++) {
		uint32_t w = a[i];
		r[i] = (w << 1) | c;
		c = w >> 31;
	}
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t d = (uint64_t)r[i] - (uint64_t)m[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(c | (borrow ^ 1u));
	for (size_t i = 0; i < nl; i++) r[i] = (diff[i] & mask) | (r[i] & ~mask);
}

// SOS Montgomery squaring exploiting symmetry: ~25% fewer multiplies than bn_mont_mul.
static void bn_mont_sq(uint32_t *r, const uint32_t *a, const uint32_t *m, uint32_t n0inv, size_t nl) {
	uint32_t t[2u * BN_MAX_LIMBS + 2u];
	for (size_t i = 0; i < 2u * nl + 2u; i++) t[i] = 0;
	for (size_t i = 0; i + 1u < nl; i++) {
		uint64_t ai = a[i], carry = 0;
		size_t j = i + 1u;
		for (; j + 3u < nl; j += 4u) {
			uint64_t v = (uint64_t)t[i + j] + ai * (uint64_t)a[j] + carry;
			t[i + j] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 1u] + ai * (uint64_t)a[j + 1u] + carry;
			t[i + j + 1u] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 2u] + ai * (uint64_t)a[j + 2u] + carry;
			t[i + j + 2u] = (uint32_t)v;
			carry = v >> 32;
			v = (uint64_t)t[i + j + 3u] + ai * (uint64_t)a[j + 3u] + carry;
			t[i + j + 3u] = (uint32_t)v;
			carry = v >> 32;
		}
		for (; j < nl; j++) {
			uint64_t v = (uint64_t)t[i + j] + ai * (uint64_t)a[j] + carry;
			t[i + j] = (uint32_t)v;
			carry = v >> 32;
		}
		t[i + nl] = (uint32_t)carry;
	}
	uint32_t dbl_c = 0;
	for (size_t i = 0; i < 2u * nl; i++) {
		uint32_t w = t[i];
		t[i] = (w << 1) | dbl_c;
		dbl_c = w >> 31;
	}
	uint64_t carry = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t ai = a[i];
		uint64_t u = (uint64_t)t[2u * i] + ai * ai + carry;
		t[2u * i] = (uint32_t)u;
		carry = u >> 32;
		u = (uint64_t)t[2u * i + 1u] + carry;
		t[2u * i + 1u] = (uint32_t)u;
		carry = u >> 32;
	}
	bn_mont_red(r, t, m, n0inv, nl);
}

static void bn_mont_pow_bytes(uint32_t *out, const uint32_t *base_m, const uint32_t *one_m, const uint8_t *exp_be,
                              size_t exp_len, const uint32_t *m, uint32_t n0inv, size_t nl) {
	uint32_t acc[BN_MAX_LIMBS];
	bn_copy(acc, one_m, nl);
	int started = 0;
	for (size_t i = 0; i < exp_len; i++) {
		uint8_t byte = exp_be[i];
		for (int bit = 7; bit >= 0; bit--) {
			if (started) bn_mont_sq(acc, acc, m, n0inv, nl);
			if ((byte >> bit) & 1u) {
				if (!started) {
					bn_copy(acc, base_m, nl);
					started = 1;
				} else {
					bn_mont_mul(acc, acc, base_m, m, n0inv, nl);
				}
			}
		}
	}
	bn_copy(out, acc, nl);
}

// Computes R^2 mod m where R = 2^(32*nl), m odd.
static void bn_compute_r2(uint32_t *r2, uint32_t *one_m, const uint32_t *m, uint32_t n0inv, size_t nl) {
	if (m[nl - 1u] & 0x80000000u) {
		// m has top bit set, so m < R < 2m => R mod m = R - m = (0 - m) mod R.
		uint64_t borrow = 0;
		for (size_t i = 0; i < nl; i++) {
			uint64_t d = 0u - (uint64_t)m[i] - borrow;
			one_m[i] = (uint32_t)d;
			borrow = (d >> 63) & 1u;
		}
		// Power-of-two modulus bit lengths (1024/2048/4096): double 64 times then square log2(bits/64) times.
		// Cuts R^2 from 12-13 mont ops down to 4-6 squarings.
		if (nl >= 2u && (nl & (nl - 1u)) == 0u) {
			uint32_t t[BN_MAX_LIMBS];
			bn_copy(t, one_m, nl);
			for (int k = 0; k < 64; k++) bn_dbl_mod(t, t, m, nl);
			size_t steps = nl / 2u; // total exponent = 64 * steps = 32 * nl
			while (steps > 1u) {
				bn_mont_sq(t, t, m, n0inv, nl);
				steps >>= 1;
			}
			bn_copy(r2, t, nl);
			return;
		}
		// General odd modulus: raise to 32*nl in Montgomery domain.
		uint32_t two_m[BN_MAX_LIMBS];
		bn_dbl_mod(two_m, one_m, m, nl);
		uint32_t exp_val = (uint32_t)(32u * nl);
		uint8_t exp_be[4];
		sig_put_be32(exp_be, exp_val);
		bn_mont_pow_bytes(r2, two_m, one_m, exp_be, 4, m, n0inv, nl);
	} else {
		bn_zero(one_m, nl);
		one_m[0] = 1u;
		for (size_t k = 0; k < 32u * nl; k++) bn_dbl_mod(one_m, one_m, m, nl);
		bn_copy(r2, one_m, nl);
		for (size_t k = 0; k < 32u * nl; k++) bn_dbl_mod(r2, r2, m, nl);
	}
}

// ===========================================================================
// ECDSA P-256 (8 limbs) & P-384 (12 limbs)
// ===========================================================================

#define EC_MAX_LIMBS 12u

typedef struct ec_curve {
	size_t nl;
	size_t bytes;
	uint32_t p[EC_MAX_LIMBS];
	uint32_t n[EC_MAX_LIMBS];
	uint32_t b[EC_MAX_LIMBS];
	uint32_t gx[EC_MAX_LIMBS];
	uint32_t gy[EC_MAX_LIMBS];
	uint32_t r2_p[EC_MAX_LIMBS];
	uint32_t r2_n[EC_MAX_LIMBS];
	uint32_t one_p[EC_MAX_LIMBS];
	uint32_t n0inv_n;
} ec_curve;

static const ec_curve ec_p256 = {
    .nl = 8u,
    .bytes = 32u,
    .p = {0xffffffffu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0xffffffffu},
    .n = {0xfc632551u, 0xf3b9cac2u, 0xa7179e84u, 0xbce6faadu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0xffffffffu},
    .b = {0x27d2604bu, 0x3bce3c3eu, 0xcc53b0f6u, 0x651d06b0u, 0x769886bcu, 0xb3ebbd55u, 0xaa3a93e7u, 0x5ac635d8u},
    .gx = {0xd898c296u, 0xf4a13945u, 0x2deb33a0u, 0x77037d81u, 0x63a440f2u, 0xf8bce6e5u, 0xe12c4247u, 0x6b17d1f2u},
    .gy = {0x37bf51f5u, 0xcbb64068u, 0x6b315eceu, 0x2bce3357u, 0x7c0f9e16u, 0x8ee7eb4au, 0xfe1a7f9bu, 0x4fe342e2u},
    .r2_p = {0x00000003u, 0x00000000u, 0xffffffffu, 0xfffffffbu, 0xfffffffeu, 0xffffffffu, 0xfffffffdu, 0x00000004u},
    .r2_n = {0xbe79eea2u, 0x83244c95u, 0x49bd6fa6u, 0x4699799cu, 0x2b6bec59u, 0x2845b239u, 0xf3d95620u, 0x66e12d94u},
    .one_p = {0x00000001u, 0x00000000u, 0x00000000u, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xfffffffeu, 0x00000000u},
    .n0inv_n = 0xee00bc4fu,
};

static const ec_curve ec_p384 = {
    .nl = 12u,
    .bytes = 48u,
    .p = {0xffffffffu, 0x00000000u, 0x00000000u, 0xffffffffu, 0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
          0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    .n = {0xccc52973u, 0xecec196au, 0x48b0a77au, 0x581a0db2u, 0xf4372ddfu, 0xc7634d81u, 0xffffffffu, 0xffffffffu,
          0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    .b = {0xd3ec2aefu, 0x2a85c8edu, 0x8a2ed19du, 0xc656398du, 0x5013875au, 0x0314088fu, 0xfe814112u, 0x181d9c6eu,
          0xe3f82d19u, 0x988e056bu, 0xe23ee7e4u, 0xb3312fa7u},
    .gx = {0x72760ab7u, 0x3a545e38u, 0xbf55296cu, 0x5502f25du, 0x82542a38u, 0x59f741e0u, 0x8ba79b98u, 0x6e1d3b62u,
           0xf320ad74u, 0x8eb1c71eu, 0xbe8b0537u, 0xaa87ca22u},
    .gy = {0x90ea0e5fu, 0x7a431d7cu, 0x1d7e819du, 0x0a60b1ceu, 0xb5f0b8c0u, 0xe9da3113u, 0x289a147cu, 0xf8f41dbdu,
           0x9292dc29u, 0x5d9e98bfu, 0x96262c6fu, 0x3617de4au},
    .r2_p = {0x00000001u, 0xfffffffeu, 0x00000000u, 0x00000002u, 0x00000000u, 0xfffffffeu, 0x00000000u, 0x00000002u,
             0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u},
    .r2_n = {0x19b409a9u, 0x2d319b24u, 0xdf1aa419u, 0xff3d81e5u, 0xfcb82947u, 0xbc3e483au, 0x4aab1cc5u, 0xd40d4917u,
             0x28266895u, 0x3fb05b7au, 0x2b39bf21u, 0x0c84ee01u},
    .one_p = {0x00000001u, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u,
              0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u},
    .n0inv_n = 0xe88fdc45u,
};

typedef struct ec_jac {
	uint32_t x[EC_MAX_LIMBS];
	uint32_t y[EC_MAX_LIMBS];
	uint32_t z[EC_MAX_LIMBS];
} ec_jac;

typedef struct ec_aff {
	uint32_t x[EC_MAX_LIMBS];
	uint32_t y[EC_MAX_LIMBS];
} ec_aff;

static void ec_add_mod(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, size_t nl) {
	uint32_t sum[EC_MAX_LIMBS], diff[EC_MAX_LIMBS];
	uint64_t carry = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t v = (uint64_t)a[i] + (uint64_t)b[i] + carry;
		sum[i] = (uint32_t)v;
		carry = v >> 32;
	}
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t d = (uint64_t)sum[i] - (uint64_t)m[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(carry | (borrow ^ 1u));
	for (size_t i = 0; i < nl; i++) r[i] = (diff[i] & mask) | (sum[i] & ~mask);
}

static void ec_sub_mod(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, size_t nl) {
	uint32_t diff[EC_MAX_LIMBS];
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)borrow;
	uint64_t carry = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t v = (uint64_t)diff[i] + (uint64_t)(m[i] & mask) + carry;
		r[i] = (uint32_t)v;
		carry = v >> 32;
	}
}

static void ec_cond_sub(uint32_t *r, const uint32_t *a, const uint32_t *m, size_t nl) {
	uint32_t diff[EC_MAX_LIMBS];
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)m[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(borrow ^ 1u);
	for (size_t i = 0; i < nl; i++) r[i] = (diff[i] & mask) | (a[i] & ~mask);
}

// Word-indexed signed wNAF encoder using __builtin_ctz (window w = 4 or 5).
static size_t sig_to_wnaf(int8_t *out, const uint32_t *k, size_t nl, int w) {
	uint32_t s[EC_MAX_LIMBS + 1u];
	for (size_t i = 0; i < nl; i++) s[i] = k[i];
	s[nl] = 0;
	uint32_t mask = (1u << w) - 1u;
	uint32_t half = 1u << (w - 1);
	uint32_t two_half = half << 1;
	size_t max_bits = nl * 32u + 1u;
	size_t len = 0;
	while (len < max_bits) {
		size_t wi = len >> 5;
		unsigned bi = (unsigned)(len & 31u);
		uint32_t cur = s[wi] >> bi;
		if (bi != 0 && wi < nl) cur |= s[wi + 1u] << (32u - bi);
		if ((cur & 1u) == 0u) {
			if (cur == 0u) {
				uint32_t any = 0;
				for (size_t i = wi + 1u; i <= nl; i++) any |= s[i];
				if (any == 0u) break;
				size_t skip = 32u - bi;
				while (skip-- > 0 && len < max_bits) out[len++] = 0;
				continue;
			}
			unsigned tz = (unsigned)__builtin_ctz(cur);
			while (tz-- > 0 && len < max_bits) out[len++] = 0;
			continue;
		}
		uint32_t d = cur & mask;
		if (d >= half) {
			int sd = (int)d - (int)two_half;
			out[len++] = (int8_t)sd;
			uint64_t carry = (uint64_t)((uint32_t)(-sd)) << bi;
			for (size_t i = wi; i <= nl && carry != 0; i++) {
				uint64_t v = (uint64_t)s[i] + (carry & 0xffffffffu);
				s[i] = (uint32_t)v;
				carry = (carry >> 32) + (v >> 32);
			}
		} else {
			out[len++] = (int8_t)d;
			uint64_t borrow = (uint64_t)d << bi;
			for (size_t i = wi; i <= nl && borrow != 0; i++) {
				uint64_t v = (uint64_t)s[i] - (borrow & 0xffffffffu);
				s[i] = (uint32_t)v;
				borrow = (borrow >> 32) + ((v >> 63) & 1u);
			}
		}
		for (int z = 1; z < w && len < max_bits; z++) out[len++] = 0;
	}
	while (len > 0 && out[len - 1] == 0) len--;
	return len;
}

// Fast unrolled P-256 CIOS Montgomery multiply: p = {-1,-1,-1,0,0,0,1,-1}, n0inv = 1.
// All accumulators stay in scalar locals (zero linear-memory stack frame).
static void ec_p256_mul(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	uint64_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4], b5 = b[5], b6 = b[6], b7 = b[7];
	uint64_t t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, t5 = 0, t6 = 0, t7 = 0, t8 = 0, t9 = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t ai = a[i], c, u;
		u = t0 + ai * b0;     t0 = (uint32_t)u; c = u >> 32;
		u = t1 + ai * b1 + c; t1 = (uint32_t)u; c = u >> 32;
		u = t2 + ai * b2 + c; t2 = (uint32_t)u; c = u >> 32;
		u = t3 + ai * b3 + c; t3 = (uint32_t)u; c = u >> 32;
		u = t4 + ai * b4 + c; t4 = (uint32_t)u; c = u >> 32;
		u = t5 + ai * b5 + c; t5 = (uint32_t)u; c = u >> 32;
		u = t6 + ai * b6 + c; t6 = (uint32_t)u; c = u >> 32;
		u = t7 + ai * b7 + c; t7 = (uint32_t)u; c = u >> 32;
		u = t8 + c;           t8 = (uint32_t)u; t9 = u >> 32;

		uint64_t m = t0;
		uint64_t mp = (m << 32) - m;
		t0 = t1;
		t1 = t2;
		u = t3 + m;       t2 = (uint32_t)u; c = u >> 32;
		u = t4 + c;       t3 = (uint32_t)u; c = u >> 32;
		u = t5 + c;       t4 = (uint32_t)u; c = u >> 32;
		u = t6 + m + c;   t5 = (uint32_t)u; c = u >> 32;
		u = t7 + mp + c;  t6 = (uint32_t)u; c = u >> 32;
		u = t8 + c;       t7 = (uint32_t)u;
		t8 = t9 + (u >> 32);
	}
	uint64_t borrow = 0, d;
	d = t0 - 0xffffffffull;          uint32_t d0 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t1 - 0xffffffffull - borrow; uint32_t d1 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t2 - 0xffffffffull - borrow; uint32_t d2 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t3 - borrow;                 uint32_t d3 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t4 - borrow;                 uint32_t d4 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t5 - borrow;                 uint32_t d5 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t6 - 1ull - borrow;          uint32_t d6 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t7 - 0xffffffffull - borrow; uint32_t d7 = (uint32_t)d; borrow = (d >> 63) & 1u;
	if (t8 | (borrow ^ 1u)) {
		r[0] = d0; r[1] = d1; r[2] = d2; r[3] = d3;
		r[4] = d4; r[5] = d5; r[6] = d6; r[7] = d7;
	} else {
		r[0] = (uint32_t)t0; r[1] = (uint32_t)t1; r[2] = (uint32_t)t2; r[3] = (uint32_t)t3;
		r[4] = (uint32_t)t4; r[5] = (uint32_t)t5; r[6] = (uint32_t)t6; r[7] = (uint32_t)t7;
	}
}

static void ec_mont_mul_generic(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, uint32_t n0inv,
                                size_t nl) {
	uint32_t t[2u * EC_MAX_LIMBS + 2u];
	for (size_t i = 0; i < 2u * nl + 2u; i++) t[i] = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t carry = 0, bi = b[i];
		for (size_t j = 0; j < nl; j += 4u) {
			uint64_t v = (uint64_t)t[i + j] + (uint64_t)a[j] * bi + carry;
			t[i + j] = (uint32_t)v; carry = v >> 32;
			v = (uint64_t)t[i + j + 1u] + (uint64_t)a[j + 1u] * bi + carry;
			t[i + j + 1u] = (uint32_t)v; carry = v >> 32;
			v = (uint64_t)t[i + j + 2u] + (uint64_t)a[j + 2u] * bi + carry;
			t[i + j + 2u] = (uint32_t)v; carry = v >> 32;
			v = (uint64_t)t[i + j + 3u] + (uint64_t)a[j + 3u] * bi + carry;
			t[i + j + 3u] = (uint32_t)v; carry = v >> 32;
		}
		t[i + nl] = (uint32_t)carry;
	}
	bn_mont_red(r, t, m, n0inv, nl);
}

// Fast unrolled P-384 CIOS Montgomery multiply: p = {-1,0,0,-1,-2,-1,...,-1}, n0inv = 1, zero muls in reduction.
// All accumulators stay in scalar locals (zero linear-memory stack frame).
static void ec_p384_mul(uint32_t r[12], const uint32_t a[12], const uint32_t b[12]) {
	uint64_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4], b5 = b[5];
	uint64_t b6 = b[6], b7 = b[7], b8 = b[8], b9 = b[9], b10 = b[10], b11 = b[11];
	uint64_t t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, t5 = 0;
	uint64_t t6 = 0, t7 = 0, t8 = 0, t9 = 0, t10 = 0, t11 = 0, t12 = 0, t13 = 0;
	for (size_t i = 0; i < 12u; i++) {
		uint64_t ai = a[i], c, u;
		u = t0 + ai * b0;       t0 = (uint32_t)u;   c = u >> 32;
		u = t1 + ai * b1 + c;   t1 = (uint32_t)u;   c = u >> 32;
		u = t2 + ai * b2 + c;   t2 = (uint32_t)u;   c = u >> 32;
		u = t3 + ai * b3 + c;   t3 = (uint32_t)u;   c = u >> 32;
		u = t4 + ai * b4 + c;   t4 = (uint32_t)u;   c = u >> 32;
		u = t5 + ai * b5 + c;   t5 = (uint32_t)u;   c = u >> 32;
		u = t6 + ai * b6 + c;   t6 = (uint32_t)u;   c = u >> 32;
		u = t7 + ai * b7 + c;   t7 = (uint32_t)u;   c = u >> 32;
		u = t8 + ai * b8 + c;   t8 = (uint32_t)u;   c = u >> 32;
		u = t9 + ai * b9 + c;   t9 = (uint32_t)u;   c = u >> 32;
		u = t10 + ai * b10 + c; t10 = (uint32_t)u;  c = u >> 32;
		u = t11 + ai * b11 + c; t11 = (uint32_t)u;  c = u >> 32;
		u = t12 + c;            t12 = (uint32_t)u;  t13 = u >> 32;

		uint64_t m = t0;
		uint64_t mp = (m << 32) - m;
		uint64_t mp2 = mp - m;
		u = t1 + m;         t0 = (uint32_t)u;  c = u >> 32;
		u = t2 + c;         t1 = (uint32_t)u;  c = u >> 32;
		u = t3 + mp + c;    t2 = (uint32_t)u;  c = u >> 32;
		u = t4 + mp2 + c;   t3 = (uint32_t)u;  c = u >> 32;
		u = t5 + mp + c;    t4 = (uint32_t)u;  c = u >> 32;
		u = t6 + mp + c;    t5 = (uint32_t)u;  c = u >> 32;
		u = t7 + mp + c;    t6 = (uint32_t)u;  c = u >> 32;
		u = t8 + mp + c;    t7 = (uint32_t)u;  c = u >> 32;
		u = t9 + mp + c;    t8 = (uint32_t)u;  c = u >> 32;
		u = t10 + mp + c;   t9 = (uint32_t)u;  c = u >> 32;
		u = t11 + mp + c;   t10 = (uint32_t)u; c = u >> 32;
		u = t12 + c;        t11 = (uint32_t)u;
		t12 = t13 + (u >> 32);
	}
	uint64_t borrow = 0, d;
	d = t0 - 0xffffffffull;           uint32_t d0 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t1 - borrow;                  uint32_t d1 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t2 - borrow;                  uint32_t d2 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t3 - 0xffffffffull - borrow;  uint32_t d3 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t4 - 0xfffffffeull - borrow;  uint32_t d4 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t5 - 0xffffffffull - borrow;  uint32_t d5 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t6 - 0xffffffffull - borrow;  uint32_t d6 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t7 - 0xffffffffull - borrow;  uint32_t d7 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t8 - 0xffffffffull - borrow;  uint32_t d8 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t9 - 0xffffffffull - borrow;  uint32_t d9 = (uint32_t)d;  borrow = (d >> 63) & 1u;
	d = t10 - 0xffffffffull - borrow; uint32_t d10 = (uint32_t)d; borrow = (d >> 63) & 1u;
	d = t11 - 0xffffffffull - borrow; uint32_t d11 = (uint32_t)d; borrow = (d >> 63) & 1u;
	if (t12 | (borrow ^ 1u)) {
		r[0] = d0; r[1] = d1; r[2] = d2; r[3] = d3; r[4] = d4; r[5] = d5;
		r[6] = d6; r[7] = d7; r[8] = d8; r[9] = d9; r[10] = d10; r[11] = d11;
	} else {
		r[0] = (uint32_t)t0; r[1] = (uint32_t)t1; r[2] = (uint32_t)t2; r[3] = (uint32_t)t3;
		r[4] = (uint32_t)t4; r[5] = (uint32_t)t5; r[6] = (uint32_t)t6; r[7] = (uint32_t)t7;
		r[8] = (uint32_t)t8; r[9] = (uint32_t)t9; r[10] = (uint32_t)t10; r[11] = (uint32_t)t11;
	}
}

static void ec_fp_mul(const ec_curve *c, uint32_t *r, const uint32_t *a, const uint32_t *b) {
	if (c->nl == 8u) {
		ec_p256_mul(r, a, b);
		return;
	}
	ec_p384_mul(r, a, b);
}

// Fast unrolled fixed-width 8-limb symmetric square (28 off-diag + 8 diag = 36 muls vs 64).
static inline void sym_sq8(uint32_t t[16], const uint32_t a[8]) {
	uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4], a5 = a[5], a6 = a[6], a7 = a[7];
	uint64_t u, c;
	// Off-diagonal upper triangle accumulated row by row (zero memory zero-init).
	t[0] = 0;
	u = a0 * a1; t[1] = (uint32_t)u; c = u >> 32;
	u = a0 * a2 + c; t[2] = (uint32_t)u; c = u >> 32;
	u = a0 * a3 + c; t[3] = (uint32_t)u; c = u >> 32;
	u = a0 * a4 + c; t[4] = (uint32_t)u; c = u >> 32;
	u = a0 * a5 + c; t[5] = (uint32_t)u; c = u >> 32;
	u = a0 * a6 + c; t[6] = (uint32_t)u; c = u >> 32;
	u = a0 * a7 + c; t[7] = (uint32_t)u; t[8] = (uint32_t)(u >> 32);

	u = (uint64_t)t[3] + a1 * a2; t[3] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[4] + a1 * a3 + c; t[4] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[5] + a1 * a4 + c; t[5] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[6] + a1 * a5 + c; t[6] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[7] + a1 * a6 + c; t[7] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[8] + a1 * a7 + c; t[8] = (uint32_t)u; t[9] = (uint32_t)(u >> 32);

	u = (uint64_t)t[5] + a2 * a3; t[5] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[6] + a2 * a4 + c; t[6] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[7] + a2 * a5 + c; t[7] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[8] + a2 * a6 + c; t[8] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[9] + a2 * a7 + c; t[9] = (uint32_t)u; t[10] = (uint32_t)(u >> 32);

	u = (uint64_t)t[7] + a3 * a4; t[7] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[8] + a3 * a5 + c; t[8] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[9] + a3 * a6 + c; t[9] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[10] + a3 * a7 + c; t[10] = (uint32_t)u; t[11] = (uint32_t)(u >> 32);

	u = (uint64_t)t[9] + a4 * a5; t[9] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[10] + a4 * a6 + c; t[10] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[11] + a4 * a7 + c; t[11] = (uint32_t)u; t[12] = (uint32_t)(u >> 32);

	u = (uint64_t)t[11] + a5 * a6; t[11] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[12] + a5 * a7 + c; t[12] = (uint32_t)u; t[13] = (uint32_t)(u >> 32);

	u = (uint64_t)t[13] + a6 * a7; t[13] = (uint32_t)u; t[14] = (uint32_t)(u >> 32);
	t[15] = 0;

	uint32_t dc = 0;
	for (size_t i = 1; i < 16u; i++) {
		uint32_t w = t[i];
		t[i] = (w << 1) | dc;
		dc = w >> 31;
	}
	u = a0 * a0; t[0] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[1] + c; t[1] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[2] + a1 * a1 + c; t[2] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[3] + c; t[3] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[4] + a2 * a2 + c; t[4] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[5] + c; t[5] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[6] + a3 * a3 + c; t[6] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[7] + c; t[7] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[8] + a4 * a4 + c; t[8] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[9] + c; t[9] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[10] + a5 * a5 + c; t[10] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[11] + c; t[11] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[12] + a6 * a6 + c; t[12] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[13] + c; t[13] = (uint32_t)u; c = u >> 32;
	u = (uint64_t)t[14] + a7 * a7 + c; t[14] = (uint32_t)u; c = u >> 32;
	t[15] += (uint32_t)c;
}

static void ec_fp_sq(const ec_curve *c, uint32_t *r, const uint32_t *a) {
	if (c->nl == 8u) {
		ec_p256_mul(r, a, a);
		return;
	}
	ec_p384_mul(r, a, a);
}

static void ec_rshift1(uint32_t *x, size_t nl) {
	for (size_t i = 0; i + 1u < nl; i++) x[i] = (x[i] >> 1) | (x[i + 1u] << 31);
	x[nl - 1u] >>= 1;
}

static void ec_half_mod(uint32_t *x, const uint32_t *m, size_t nl) {
	uint32_t carry = 0;
	if (x[0] & 1u) {
		uint64_t c = 0;
		for (size_t i = 0; i < nl; i++) {
			uint64_t v = (uint64_t)x[i] + (uint64_t)m[i] + c;
			x[i] = (uint32_t)v;
			c = v >> 32;
		}
		carry = (uint32_t)c;
	}
	for (size_t i = 0; i + 1u < nl; i++) x[i] = (x[i] >> 1) | (x[i + 1u] << 31);
	x[nl - 1u] = (x[nl - 1u] >> 1) | (carry << 31);
}

static int ec_is_one(const uint32_t *a, size_t nl) {
	if (a[0] != 1u) return 0;
	uint32_t acc = 0;
	for (size_t i = 1u; i < nl; i++) acc |= a[i];
	return acc == 0u;
}

// Public-input binary extended GCD (Stein's algorithm): out = a^(-1) mod m (m odd, 0 < a < m).
static int ec_inv_mod(uint32_t *out, const uint32_t *a, const uint32_t *m, size_t nl) {
	if (bn_is_zero(a, nl) || !bn_lt(a, m, nl)) return -1;
	uint32_t u[EC_MAX_LIMBS], v[EC_MAX_LIMBS], x1[EC_MAX_LIMBS], x2[EC_MAX_LIMBS];
	bn_copy(u, a, nl);
	bn_copy(v, m, nl);
	bn_zero(x1, nl);
	x1[0] = 1u;
	bn_zero(x2, nl);
	while (!ec_is_one(u, nl) && !ec_is_one(v, nl)) {
		if (bn_is_zero(u, nl) || bn_is_zero(v, nl)) return -1;
		while ((u[0] & 1u) == 0u) {
			ec_rshift1(u, nl);
			ec_half_mod(x1, m, nl);
		}
		while ((v[0] & 1u) == 0u) {
			ec_rshift1(v, nl);
			ec_half_mod(x2, m, nl);
		}
		if (!bn_lt(u, v, nl)) {
			uint64_t borrow = 0;
			for (size_t i = 0; i < nl; i++) {
				uint64_t d = (uint64_t)u[i] - (uint64_t)v[i] - borrow;
				u[i] = (uint32_t)d;
				borrow = (d >> 63) & 1u;
			}
			ec_sub_mod(x1, x1, x2, m, nl);
		} else {
			uint64_t borrow = 0;
			for (size_t i = 0; i < nl; i++) {
				uint64_t d = (uint64_t)v[i] - (uint64_t)u[i] - borrow;
				v[i] = (uint32_t)d;
				borrow = (d >> 63) & 1u;
			}
			ec_sub_mod(x2, x2, x1, m, nl);
		}
	}
	bn_copy(out, ec_is_one(u, nl) ? x1 : x2, nl);
	return 0;
}

static int ec_fp_inv_p(const ec_curve *c, uint32_t *out, const uint32_t *a_m) {
	uint32_t t[EC_MAX_LIMBS];
	if (ec_inv_mod(t, a_m, c->p, c->nl) != 0) return -1;
	ec_fp_mul(c, t, t, c->r2_p);
	ec_fp_mul(c, out, t, c->r2_p);
	return 0;
}

// Jacobian doubling for a = -3 (mod p): 3M + 4S.
static void ec_double(const ec_curve *c, ec_jac *r, const ec_jac *p) {
	size_t nl = c->nl;
	if (bn_is_zero(p->z, nl) || bn_is_zero(p->y, nl)) {
		bn_zero(r->x, nl);
		bn_zero(r->y, nl);
		bn_zero(r->z, nl);
		return;
	}
	uint32_t delta[EC_MAX_LIMBS], gamma[EC_MAX_LIMBS], beta[EC_MAX_LIMBS];
	uint32_t t1[EC_MAX_LIMBS], t2[EC_MAX_LIMBS], alpha[EC_MAX_LIMBS];
	uint32_t x3[EC_MAX_LIMBS], y3[EC_MAX_LIMBS], z3[EC_MAX_LIMBS];
	uint32_t beta4[EC_MAX_LIMBS], beta8[EC_MAX_LIMBS], gamma2[EC_MAX_LIMBS];

	ec_fp_sq(c, delta, p->z);
	ec_fp_sq(c, gamma, p->y);
	ec_fp_mul(c, beta, p->x, gamma);

	ec_sub_mod(t1, p->x, delta, c->p, nl);
	ec_add_mod(t2, p->x, delta, c->p, nl);
	ec_fp_mul(c, alpha, t1, t2);
	ec_add_mod(t1, alpha, alpha, c->p, nl);
	ec_add_mod(alpha, t1, alpha, c->p, nl); // alpha = 3*(X - Z^2)*(X + Z^2)

	ec_add_mod(t1, beta, beta, c->p, nl);
	ec_add_mod(beta4, t1, t1, c->p, nl);
	ec_add_mod(beta8, beta4, beta4, c->p, nl);

	ec_fp_sq(c, x3, alpha);
	ec_sub_mod(x3, x3, beta8, c->p, nl);

	ec_add_mod(t1, p->y, p->z, c->p, nl);
	ec_fp_sq(c, z3, t1);
	ec_sub_mod(z3, z3, gamma, c->p, nl);
	ec_sub_mod(z3, z3, delta, c->p, nl);

	ec_sub_mod(t1, beta4, x3, c->p, nl);
	ec_fp_mul(c, y3, alpha, t1);
	ec_fp_sq(c, gamma2, gamma);
	ec_add_mod(t2, gamma2, gamma2, c->p, nl);
	ec_add_mod(t2, t2, t2, c->p, nl);
	ec_add_mod(t2, t2, t2, c->p, nl);
	ec_sub_mod(y3, y3, t2, c->p, nl);

	bn_copy(r->x, x3, nl);
	bn_copy(r->y, y3, nl);
	bn_copy(r->z, z3, nl);
}

// Mixed Jacobian-affine addition: r = p + (qx, qy, 1) (8M + 3S, neg_y selects -q).
static void ec_add_mixed(const ec_curve *c, ec_jac *r, const ec_jac *p, const ec_aff *q, int neg_y) {
	size_t nl = c->nl;
	uint32_t qy[EC_MAX_LIMBS];
	if (neg_y) {
		uint32_t zero[EC_MAX_LIMBS] = {0};
		ec_sub_mod(qy, zero, q->y, c->p, nl);
	} else {
		bn_copy(qy, q->y, nl);
	}
	if (bn_is_zero(p->z, nl)) {
		bn_copy(r->x, q->x, nl);
		bn_copy(r->y, qy, nl);
		bn_copy(r->z, c->one_p, nl);
		return;
	}
	uint32_t z1z1[EC_MAX_LIMBS], u2[EC_MAX_LIMBS], s2[EC_MAX_LIMBS], h[EC_MAX_LIMBS];
	uint32_t rr[EC_MAX_LIMBS], hh[EC_MAX_LIMBS], i[EC_MAX_LIMBS], j[EC_MAX_LIMBS], v[EC_MAX_LIMBS];
	uint32_t x3[EC_MAX_LIMBS], y3[EC_MAX_LIMBS], z3[EC_MAX_LIMBS], t[EC_MAX_LIMBS];

	ec_fp_sq(c, z1z1, p->z);
	ec_fp_mul(c, u2, q->x, z1z1);
	ec_fp_mul(c, t, p->z, z1z1);
	ec_fp_mul(c, s2, qy, t);

	ec_sub_mod(h, u2, p->x, c->p, nl);
	ec_sub_mod(rr, s2, p->y, c->p, nl);
	if (bn_is_zero(h, nl)) {
		if (bn_is_zero(rr, nl)) {
			ec_double(c, r, p);
		} else {
			bn_zero(r->x, nl);
			bn_zero(r->y, nl);
			bn_zero(r->z, nl);
		}
		return;
	}
	ec_fp_sq(c, hh, h);
	ec_add_mod(t, hh, hh, c->p, nl);
	ec_add_mod(i, t, t, c->p, nl);
	ec_fp_mul(c, j, h, i);
	ec_add_mod(rr, rr, rr, c->p, nl);
	ec_fp_mul(c, v, p->x, i);

	ec_fp_sq(c, x3, rr);
	ec_sub_mod(x3, x3, j, c->p, nl);
	ec_add_mod(t, v, v, c->p, nl);
	ec_sub_mod(x3, x3, t, c->p, nl);

	ec_sub_mod(t, v, x3, c->p, nl);
	ec_fp_mul(c, y3, rr, t);
	ec_fp_mul(c, t, p->y, j);
	ec_add_mod(t, t, t, c->p, nl);
	ec_sub_mod(y3, y3, t, c->p, nl);

	ec_add_mod(t, p->z, h, c->p, nl);
	ec_fp_sq(c, z3, t);
	ec_sub_mod(z3, z3, z1z1, c->p, nl);
	ec_sub_mod(z3, z3, hh, c->p, nl);

	bn_copy(r->x, x3, nl);
	bn_copy(r->y, y3, nl);
	bn_copy(r->z, z3, nl);
}

// Co-Z Meloni odd-multiple builder (DBLU + ZADDU): computes [P, 3P, ..., (2*cnt-1)P]
// with NO intermediate inversions, storing step H multipliers so one batch inversion suffices.
static int ec_coz_odd_build(const ec_curve *c, const ec_aff *p, ec_aff *tbl, uint32_t h_list[8][EC_MAX_LIMBS],
                            uint32_t z_out[EC_MAX_LIMBS], size_t cnt) {
	size_t nl = c->nl;
	if (bn_is_zero(p->y, nl)) return -1;
	uint32_t gamma[EC_MAX_LIMBS], beta[EC_MAX_LIMBS], alpha[EC_MAX_LIMBS];
	uint32_t t1[EC_MAX_LIMBS], t2[EC_MAX_LIMBS];
	uint32_t ax[EC_MAX_LIMBS], ay[EC_MAX_LIMBS], dx[EC_MAX_LIMBS], dy[EC_MAX_LIMBS];

	// DBLU on affine P = (px, py, 1) for a = -3: outputs A = P and D = 2P sharing Z = 2*py.
	ec_fp_sq(c, gamma, p->y);
	ec_fp_mul(c, beta, p->x, gamma);
	ec_sub_mod(t1, p->x, c->one_p, c->p, nl);
	ec_add_mod(t2, p->x, c->one_p, c->p, nl);
	ec_fp_mul(c, alpha, t1, t2);
	ec_add_mod(t1, alpha, alpha, c->p, nl);
	ec_add_mod(alpha, t1, alpha, c->p, nl);
	ec_add_mod(z_out, p->y, p->y, c->p, nl);

	ec_add_mod(t1, beta, beta, c->p, nl);
	ec_add_mod(ax, t1, t1, c->p, nl); // 4*beta
	ec_add_mod(t2, ax, ax, c->p, nl); // 8*beta
	ec_fp_sq(c, dx, alpha);
	ec_sub_mod(dx, dx, t2, c->p, nl);

	ec_fp_sq(c, t1, gamma);
	ec_add_mod(t1, t1, t1, c->p, nl);
	ec_add_mod(t1, t1, t1, c->p, nl);
	ec_add_mod(ay, t1, t1, c->p, nl); // 8*gamma^2

	ec_sub_mod(t1, ax, dx, c->p, nl);
	ec_fp_mul(c, dy, alpha, t1);
	ec_sub_mod(dy, dy, ay, c->p, nl);

	bn_copy(tbl[0].x, p->x, nl);
	bn_copy(tbl[0].y, p->y, nl);

	for (size_t i = 1; i < cnt; i++) {
		uint32_t h[EC_MAX_LIMBS], h2[EC_MAX_LIMBS], w1[EC_MAX_LIMBS], w2[EC_MAX_LIMBS];
		uint32_t rr[EC_MAX_LIMBS], h3[EC_MAX_LIMBS], nx[EC_MAX_LIMBS], ny[EC_MAX_LIMBS];
		ec_sub_mod(h, dx, ax, c->p, nl);
		if (bn_is_zero(h, nl)) return -1;
		bn_copy(h_list[i], h, nl);
		ec_fp_mul(c, z_out, z_out, h);
		ec_fp_sq(c, h2, h);
		ec_fp_mul(c, w1, ax, h2);
		ec_fp_mul(c, w2, dx, h2);
		ec_sub_mod(rr, dy, ay, c->p, nl);
		ec_sub_mod(h3, w2, w1, c->p, nl);
		ec_fp_sq(c, nx, rr);
		ec_sub_mod(nx, nx, w1, c->p, nl);
		ec_sub_mod(nx, nx, w2, c->p, nl);
		ec_sub_mod(t1, w1, nx, c->p, nl);
		ec_fp_mul(c, ny, rr, t1);
		ec_fp_mul(c, t2, ay, h3);
		ec_sub_mod(ny, ny, t2, c->p, nl);
		bn_copy(ax, nx, nl);
		bn_copy(ay, ny, nl);
		bn_copy(tbl[i].x, nx, nl);
		bn_copy(tbl[i].y, ny, nl);
		bn_copy(dx, w2, nl);
		ec_fp_mul(c, dy, dy, h3);
	}
	return 0;
}

static void ec_coz_rescale(const ec_curve *c, ec_aff *tbl, uint32_t h_list[8][EC_MAX_LIMBS],
                           const uint32_t zinv_in[EC_MAX_LIMBS], size_t cnt) {
	size_t nl = c->nl;
	uint32_t zinv[EC_MAX_LIMBS], z2[EC_MAX_LIMBS], z3[EC_MAX_LIMBS];
	bn_copy(zinv, zinv_in, nl);
	for (int i = (int)cnt - 1; i >= 1; i--) {
		ec_fp_sq(c, z2, zinv);
		ec_fp_mul(c, z3, z2, zinv);
		ec_fp_mul(c, tbl[i].x, tbl[i].x, z2);
		ec_fp_mul(c, tbl[i].y, tbl[i].y, z3);
		ec_fp_mul(c, zinv, zinv, h_list[i]);
	}
}

// Precompute odd multiples [1P, 3P, ..., (2*cnt-1)P] in affine coordinates (single inversion).
static int ec_build_odd_table_one(const ec_curve *c, const ec_aff *p, ec_aff *tbl, size_t cnt) {
	uint32_t hp[8][EC_MAX_LIMBS];
	uint32_t zp[EC_MAX_LIMBS], zinv[EC_MAX_LIMBS];
	if (ec_coz_odd_build(c, p, tbl, hp, zp, cnt) != 0) return -1;
	if (ec_fp_inv_p(c, zinv, zp) != 0) return -1;
	ec_coz_rescale(c, tbl, hp, zinv, cnt);
	return 0;
}

static ec_aff g_p256_odd_tbl[8];
static ec_aff g_p384_odd_tbl[8];
static uint8_t g_p256_tbl_ready = 0;
static uint8_t g_p384_tbl_ready = 0;

static const ec_aff *ec_get_gen_odd_table(const ec_curve *c) {
	if (c->nl == 8u) {
		if (!g_p256_tbl_ready) {
			ec_aff g_aff;
			ec_fp_mul(c, g_aff.x, c->gx, c->r2_p);
			ec_fp_mul(c, g_aff.y, c->gy, c->r2_p);
			if (ec_build_odd_table_one(c, &g_aff, g_p256_odd_tbl, 8) != 0) return NULL;
			g_p256_tbl_ready = 1;
		}
		return g_p256_odd_tbl;
	}
	if (!g_p384_tbl_ready) {
		ec_aff g_aff;
		ec_fp_mul(c, g_aff.x, c->gx, c->r2_p);
		ec_fp_mul(c, g_aff.y, c->gy, c->r2_p);
		if (ec_build_odd_table_one(c, &g_aff, g_p384_odd_tbl, 8) != 0) return NULL;
		g_p384_tbl_ready = 1;
	}
	return g_p384_odd_tbl;
}

// Strict ASN.1 DER decoder for Ecdsa-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER }.
static int ec_decode_der_sig(const uint8_t *der, size_t len, const uint8_t **r_out, size_t *r_len,
                             const uint8_t **s_out, size_t *s_len) {
	if (len < 8 || der[0] != 0x30) return -1;
	size_t pos = 1;
	size_t seq_len = 0;
	if (der[pos] < 0x80) {
		seq_len = der[pos++];
	} else if (der[pos] == 0x81) {
		if (len < 3) return -1;
		seq_len = der[pos + 1];
		if (seq_len < 0x80) return -1;
		pos += 2;
	} else {
		return -1;
	}
	if (pos + seq_len != len) return -1;

	const uint8_t *parts[2] = {NULL, NULL};
	size_t plens[2] = {0, 0};
	for (int i = 0; i < 2; i++) {
		if (pos + 2 > len || der[pos] != 0x02) return -1;
		pos++;
		size_t ilen = der[pos++];
		if (ilen >= 0x80 || ilen == 0 || pos + ilen > len) return -1;
		// Reject negative INTEGERs and non-minimal leading zero bytes.
		if (der[pos] & 0x80) return -1;
		if (ilen > 1 && der[pos] == 0x00 && (der[pos + 1] & 0x80) == 0) return -1;
		const uint8_t *val = der + pos;
		pos += ilen;
		if (val[0] == 0x00) {
			val++;
			ilen--;
		}
		if (ilen == 0) return -1;
		parts[i] = val;
		plens[i] = ilen;
	}
	if (pos != len) return -1;
	*r_out = parts[0];
	*r_len = plens[0];
	*s_out = parts[1];
	*s_len = plens[1];
	return 0;
}

int hw_sig_verify_ecdsa_digest(uint8_t key_type, const hw_sig_pubkey *pk, const uint8_t *digest, size_t digest_len,
                               const uint8_t *der_sig, size_t der_sig_len) {
	if (!pk || !pk->key || !digest || !der_sig) return HW_SIG_ERR_INVALID;
	const ec_curve *c = NULL;
	if (key_type == HW_SIG_KEY_EC_P256)
		c = &ec_p256;
	else if (key_type == HW_SIG_KEY_EC_P384)
		c = &ec_p384;
	else
		return HW_SIG_ERR_UNSUPPORTED;

	if (pk->key_type != key_type) return HW_SIG_ERR_INVALID;
	if (pk->key_len != 1u + 2u * c->bytes || pk->key[0] != 0x04u) return HW_SIG_ERR_INVALID;

	size_t nl = c->nl;
	uint32_t qx[EC_MAX_LIMBS], qy[EC_MAX_LIMBS];
	bn_from_be(qx, nl, pk->key + 1u, c->bytes);
	bn_from_be(qy, nl, pk->key + 1u + c->bytes, c->bytes);
	if (!bn_lt(qx, c->p, nl) || !bn_lt(qy, c->p, nl)) return HW_SIG_ERR_INVALID;

	// Validate Q is on curve: y^2 == x^3 - 3x + b (mod p).
	uint32_t qx_m[EC_MAX_LIMBS], qy_m[EC_MAX_LIMBS], b_m[EC_MAX_LIMBS];
	uint32_t lhs[EC_MAX_LIMBS], rhs[EC_MAX_LIMBS], t[EC_MAX_LIMBS];
	ec_fp_mul(c, qx_m, qx, c->r2_p);
	ec_fp_mul(c, qy_m, qy, c->r2_p);
	ec_fp_mul(c, b_m, c->b, c->r2_p);
	ec_fp_sq(c, lhs, qy_m);
	ec_fp_sq(c, t, qx_m);
	ec_fp_mul(c, rhs, t, qx_m);
	ec_add_mod(t, qx_m, qx_m, c->p, nl);
	ec_add_mod(t, t, qx_m, c->p, nl);
	ec_sub_mod(rhs, rhs, t, c->p, nl);
	ec_add_mod(rhs, rhs, b_m, c->p, nl);
	if (!bn_ct_eq(lhs, rhs, nl)) return HW_SIG_ERR_INVALID;

	// Decode and range-check signature (r, s).
	const uint8_t *r_bytes = NULL, *s_bytes = NULL;
	size_t r_len = 0, s_len = 0;
	if (ec_decode_der_sig(der_sig, der_sig_len, &r_bytes, &r_len, &s_bytes, &s_len) != 0) return HW_SIG_ERR_BAD_SIG;
	if (r_len > c->bytes || s_len > c->bytes) return HW_SIG_ERR_BAD_SIG;

	uint32_t r[EC_MAX_LIMBS], s[EC_MAX_LIMBS], z[EC_MAX_LIMBS];
	bn_from_be(r, nl, r_bytes, r_len);
	bn_from_be(s, nl, s_bytes, s_len);
	if (bn_is_zero(r, nl) || bn_is_zero(s, nl) || !bn_lt(r, c->n, nl) || !bn_lt(s, c->n, nl)) {
		return HW_SIG_ERR_BAD_SIG;
	}

	// Leftmost bitlen(n) bits of digest (both P-256 and P-384 have byte-aligned orders).
	size_t z_len = digest_len < c->bytes ? digest_len : c->bytes;
	bn_from_be(z, nl, digest, z_len);
	ec_cond_sub(z, z, c->n, nl);

	// w = s^(-1) mod n; u1 = z*w mod n; u2 = r*w mod n.
	uint32_t w[EC_MAX_LIMBS], w_m[EC_MAX_LIMBS], u1[EC_MAX_LIMBS], u2[EC_MAX_LIMBS];
	if (ec_inv_mod(w, s, c->n, nl) != 0) return HW_SIG_ERR_BAD_SIG;
	ec_mont_mul_generic(w_m, w, c->r2_n, c->n, c->n0inv_n, nl);
	ec_mont_mul_generic(u1, z, w_m, c->n, c->n0inv_n, nl);
	ec_mont_mul_generic(u2, r, w_m, c->n, c->n0inv_n, nl);

	// Compute acc = u1*G + u2*Q using signed w=5 wNAF + mixed Jacobian-affine additions.
	// Generator odd-multiple table is computed once per curve and cached in .bss.
	const ec_aff *g_tbl = ec_get_gen_odd_table(c);
	if (!g_tbl) return HW_SIG_ERR_BAD_SIG;
	ec_aff q_aff, q_tbl[8];
	bn_copy(q_aff.x, qx_m, nl);
	bn_copy(q_aff.y, qy_m, nl);
	if (ec_build_odd_table_one(c, &q_aff, q_tbl, 8) != 0) {
		return HW_SIG_ERR_BAD_SIG;
	}

	int8_t naf1[386], naf2[386];
	size_t l1 = sig_to_wnaf(naf1, u1, nl, 5);
	size_t l2 = sig_to_wnaf(naf2, u2, nl, 5);
	size_t lmax = l1 > l2 ? l1 : l2;

	ec_jac acc;
	bn_zero(acc.x, nl);
	bn_zero(acc.y, nl);
	bn_zero(acc.z, nl);
	for (int i = (int)lmax - 1; i >= 0; i--) {
		ec_double(c, &acc, &acc);
		if ((size_t)i < l1 && naf1[i] != 0) {
			int d = naf1[i];
			size_t idx = (size_t)((d > 0 ? d : -d) >> 1);
			ec_add_mixed(c, &acc, &acc, &g_tbl[idx], d < 0);
		}
		if ((size_t)i < l2 && naf2[i] != 0) {
			int d = naf2[i];
			size_t idx = (size_t)((d > 0 ? d : -d) >> 1);
			ec_add_mixed(c, &acc, &acc, &q_tbl[idx], d < 0);
		}
	}
	if (bn_is_zero(acc.z, nl)) return HW_SIG_ERR_BAD_SIG;

	// Zero-inversion final check: X == r * Z^2 (mod p), or X == (r + n) * Z^2 (mod p) if r + n < p.
	uint32_t z2[EC_MAX_LIMBS], r_mp[EC_MAX_LIMBS], rz2[EC_MAX_LIMBS];
	ec_fp_sq(c, z2, acc.z);
	ec_fp_mul(c, r_mp, r, c->r2_p);
	ec_fp_mul(c, rz2, r_mp, z2);
	if (bn_ct_eq(acc.x, rz2, nl)) return HW_SIG_OK;
	// Check rare r + n < p case.
	uint32_t rpn[EC_MAX_LIMBS];
	uint64_t carry = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t v = (uint64_t)r[i] + (uint64_t)c->n[i] + carry;
		rpn[i] = (uint32_t)v;
		carry = v >> 32;
	}
	if (carry == 0 && bn_lt(rpn, c->p, nl)) {
		ec_fp_mul(c, r_mp, rpn, c->r2_p);
		ec_fp_mul(c, rz2, r_mp, z2);
		if (bn_ct_eq(acc.x, rz2, nl)) return HW_SIG_OK;
	}
	return HW_SIG_ERR_BAD_SIG;
}

// ===========================================================================
// RSA (PKCS#1 v1.5 and PSS, up to 4096-bit)
// ===========================================================================

int hw_sig_rsa_modexp(const hw_sig_pubkey *pk, const uint8_t *sig, size_t sig_len, uint8_t *em_out,
                      size_t *mod_bits_out) {
	if (!pk || !pk->key || !pk->e || pk->key_type != HW_SIG_KEY_RSA) return HW_SIG_ERR_INVALID;
	// Strip leading zeros on modulus if caller passed one.
	const uint8_t *n_bytes = pk->key;
	size_t n_len = pk->key_len;
	while (n_len > 0 && n_bytes[0] == 0) {
		n_bytes++;
		n_len--;
	}
	const uint8_t *e_bytes = pk->e;
	size_t e_len = pk->e_len;
	while (e_len > 0 && e_bytes[0] == 0) {
		e_bytes++;
		e_len--;
	}
	if (n_len < 128u || n_len > 512u) return HW_SIG_ERR_KEY_SIZE;
	if ((n_bytes[n_len - 1u] & 1u) == 0) return HW_SIG_ERR_INVALID;
	if (e_len == 0 || e_len > n_len || (e_bytes[e_len - 1u] & 1u) == 0) return HW_SIG_ERR_INVALID;
	if (e_len == 1 && e_bytes[0] < 3u) return HW_SIG_ERR_INVALID;
	if (sig_len != n_len) return HW_SIG_ERR_BAD_SIG;

	size_t nl = (n_len + 3u) / 4u;
	uint32_t n[BN_MAX_LIMBS], s[BN_MAX_LIMBS], e_bn[BN_MAX_LIMBS];
	bn_from_be(n, nl, n_bytes, n_len);
	bn_from_be(s, nl, sig, sig_len);
	bn_from_be(e_bn, nl, e_bytes, e_len);
	if (!bn_lt(s, n, nl) || !bn_lt(e_bn, n, nl)) return HW_SIG_ERR_BAD_SIG;

	uint32_t n0inv = bn_n0inv(n[0]);
	uint32_t one_m[BN_MAX_LIMBS], r2[BN_MAX_LIMBS], s_m[BN_MAX_LIMBS], out_m[BN_MAX_LIMBS], out[BN_MAX_LIMBS];
	uint32_t red_t[2u * BN_MAX_LIMBS];

	bn_compute_r2(r2, one_m, n, n0inv, nl);
	bn_mont_mul(s_m, s, r2, n, n0inv, nl);
	if (e_len == 3u && e_bytes[0] == 0x01u && e_bytes[1] == 0x00u && e_bytes[2] == 0x01u) {
		bn_copy(out_m, s_m, nl);
		for (int i = 0; i < 16; i++) bn_mont_sq(out_m, out_m, n, n0inv, nl);
		bn_mont_mul(out_m, out_m, s_m, n, n0inv, nl);
	} else {
		bn_mont_pow_bytes(out_m, s_m, one_m, e_bytes, e_len, n, n0inv, nl);
	}
	bn_copy(red_t, out_m, nl);
	bn_zero(red_t + nl, nl);
	bn_mont_red(out, red_t, n, n0inv, nl);
	bn_to_be(em_out, n_len, out, nl);

	if (mod_bits_out) {
		size_t top_bits = 0;
		uint8_t top = n_bytes[0];
		while (top != 0) {
			top_bits++;
			top >>= 1;
		}
		*mod_bits_out = (n_len - 1u) * 8u + top_bits;
	}
	return HW_SIG_OK;
}

static const uint8_t pkcs1_di_sha256[19] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                            0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
static const uint8_t pkcs1_di_sha384[19] = {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                            0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30};
static const uint8_t pkcs1_di_sha512[19] = {0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                            0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40};

int hw_sig_verify_rsa_pkcs1_digest(const hw_sig_pubkey *pk, int hash_alg, const uint8_t *digest, size_t digest_len,
                                   const uint8_t *sig, size_t sig_len) {
	if (!pk || !digest || !sig) return HW_SIG_ERR_INVALID;
	const uint8_t *di = NULL;
	size_t hlen = hw_sig_hash_len(hash_alg);
	if (hash_alg == HW_SIG_HASH_SHA256)
		di = pkcs1_di_sha256;
	else if (hash_alg == HW_SIG_HASH_SHA384)
		di = pkcs1_di_sha384;
	else if (hash_alg == HW_SIG_HASH_SHA512)
		di = pkcs1_di_sha512;
	else
		return HW_SIG_ERR_UNSUPPORTED;
	if (digest_len != hlen) return HW_SIG_ERR_INVALID;

	uint8_t em[512];
	uint8_t expected[512];
	size_t mod_bits = 0;
	int rc = hw_sig_rsa_modexp(pk, sig, sig_len, em, &mod_bits);
	if (rc != HW_SIG_OK) return rc;

	size_t k = sig_len;
	size_t t_len = 19u + hlen;
	if (k < t_len + 11u) return HW_SIG_ERR_BAD_SIG;

	// Reconstruct the exact expected EMSA-PKCS1-v1_5 block to avoid any BER parsing malleability.
	expected[0] = 0x00;
	expected[1] = 0x01;
	size_t ps_len = k - t_len - 3u;
	for (size_t i = 0; i < ps_len; i++) expected[2u + i] = 0xff;
	expected[2u + ps_len] = 0x00;
	sig_copy(expected + 3u + ps_len, di, 19u);
	sig_copy(expected + 3u + ps_len + 19u, digest, hlen);

	return sig_ct_eq(em, expected, k) ? HW_SIG_OK : HW_SIG_ERR_BAD_SIG;
}

static int mgf1(int hash_alg, const uint8_t *seed, size_t seed_len, uint8_t *out, size_t out_len) {
	size_t hlen = hw_sig_hash_len(hash_alg);
	if (hlen == 0) return -1;
	uint32_t counter = 0;
	size_t pos = 0;
	while (pos < out_len) {
		hash_ctx hc;
		if (hash_init(&hc, hash_alg) != 0) return -1;
		hash_update(&hc, seed, seed_len);
		uint8_t ctr[4];
		sig_put_be32(ctr, counter++);
		hash_update(&hc, ctr, 4);
		uint8_t digest[64];
		hash_final(&hc, digest);
		size_t take = out_len - pos;
		if (take > hlen) take = hlen;
		sig_copy(out + pos, digest, take);
		pos += take;
	}
	return 0;
}

int hw_sig_verify_rsa_pss_digest(const hw_sig_pubkey *pk, int hash_alg, size_t salt_len, const uint8_t *digest,
                                 size_t digest_len, const uint8_t *sig, size_t sig_len) {
	if (!pk || !digest || !sig) return HW_SIG_ERR_INVALID;
	size_t hlen = hw_sig_hash_len(hash_alg);
	if (hlen == 0) return HW_SIG_ERR_UNSUPPORTED;
	if (digest_len != hlen) return HW_SIG_ERR_INVALID;

	uint8_t em_raw[512];
	size_t mod_bits = 0;
	int rc = hw_sig_rsa_modexp(pk, sig, sig_len, em_raw, &mod_bits);
	if (rc != HW_SIG_OK) return rc;

	size_t em_bits = mod_bits - 1u;
	size_t em_len = (em_bits + 7u) / 8u;
	if (em_len > sig_len) return HW_SIG_ERR_BAD_SIG;
	const uint8_t *em = em_raw;
	if (em_len < sig_len) {
		// When modBits ≡ 1 (mod 8), emLen = k - 1 and the top byte of k-byte EM must be 0x00.
		if (em_raw[0] != 0x00) return HW_SIG_ERR_BAD_SIG;
		em = em_raw + 1u;
	}
	if (em_len < hlen + salt_len + 2u) return HW_SIG_ERR_BAD_SIG;
	if (em[em_len - 1u] != 0xbc) return HW_SIG_ERR_BAD_SIG;

	uint8_t top_unused_bits = (uint8_t)(8u * em_len - em_bits);
	uint8_t top_mask = (uint8_t)(0xffu >> top_unused_bits);
	if ((em[0] & (uint8_t)(~top_mask)) != 0) return HW_SIG_ERR_BAD_SIG;

	size_t db_len = em_len - hlen - 1u;
	const uint8_t *masked_db = em;
	const uint8_t *h = em + db_len;

	uint8_t db[512];
	if (mgf1(hash_alg, h, hlen, db, db_len) != 0) return HW_SIG_ERR_UNSUPPORTED;
	for (size_t i = 0; i < db_len; i++) db[i] ^= masked_db[i];
	db[0] &= top_mask;

	size_t zero_len = db_len - salt_len - 1u;
	uint8_t bad = 0;
	for (size_t i = 0; i < zero_len; i++) bad |= db[i];
	bad |= (uint8_t)(db[zero_len] ^ 0x01u);
	if (bad != 0) return HW_SIG_ERR_BAD_SIG;

	const uint8_t *salt = db + zero_len + 1u;
	uint8_t zeros[8] = {0};
	uint8_t h_prime[64];
	hash_ctx hc;
	if (hash_init(&hc, hash_alg) != 0) return HW_SIG_ERR_UNSUPPORTED;
	hash_update(&hc, zeros, 8);
	hash_update(&hc, digest, hlen);
	if (salt_len > 0) hash_update(&hc, salt, salt_len);
	hash_final(&hc, h_prime);

	return sig_ct_eq(h, h_prime, hlen) ? HW_SIG_OK : HW_SIG_ERR_BAD_SIG;
}

// ===========================================================================
// Ed25519 (RFC 8032 strict canonical verification, 8-limb uint32_t GF(2^255-19))
// ===========================================================================

static const uint32_t ed_p[8] = {0xffffffedu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                                 0xffffffffu, 0xffffffffu, 0xffffffffu, 0x7fffffffu};
// d = -121665 / 121666 mod p (little-endian 32-bit limbs)
static const uint32_t ed_d[8] = {0x135978a3u, 0x75eb4dcau, 0x4141d8abu, 0x00700a4du,
                                 0x7779e898u, 0x8cc74079u, 0x2b6ffe73u, 0x52036ceeu};
// sqrt(-1) = 2^((p-1)/4) mod p
static const uint32_t ed_sqrtm1[8] = {0x4a0ea0b0u, 0xc4ee1b27u, 0xad2fe478u, 0x2f431806u,
                                      0x3dfbd7a7u, 0x2b4d0099u, 0x4fc1df0bu, 0x2b832480u};
// Basepoint B = (Bx, By)
static const uint32_t ed_bx[8] = {0x8f25d51au, 0xc9562d60u, 0x9525a7b2u, 0x692cc760u,
                                  0xfdd6dc5cu, 0xc0a4e231u, 0xcd6e53feu, 0x216936d3u};
static const uint32_t ed_by[8] = {0x66666658u, 0x66666666u, 0x66666666u, 0x66666666u,
                                  0x66666666u, 0x66666666u, 0x66666666u, 0x66666666u};
// Group order L
static const uint32_t ed_L[8] = {0x5cf5d3edu, 0x5812631au, 0xa2f79cd6u, 0x14def9deu,
                                 0x00000000u, 0x00000000u, 0x00000000u, 0x10000000u};

static void ed_cond_sub_p(uint32_t r[8], const uint32_t a[8]) {
	uint32_t diff[8];
	uint64_t borrow = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)ed_p[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(borrow ^ 1u);
	for (size_t i = 0; i < 8u; i++) r[i] = (diff[i] & mask) | (a[i] & ~mask);
}

static void ed_fe_add(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	uint32_t sum[8], diff[8];
	uint64_t carry = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t v = (uint64_t)a[i] + (uint64_t)b[i] + carry;
		sum[i] = (uint32_t)v;
		carry = v >> 32;
	}
	uint64_t borrow = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t d = (uint64_t)sum[i] - (uint64_t)ed_p[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(carry | (borrow ^ 1u));
	for (size_t i = 0; i < 8u; i++) r[i] = (diff[i] & mask) | (sum[i] & ~mask);
}

static void ed_fe_sub(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	uint32_t diff[8];
	uint64_t borrow = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)borrow;
	uint64_t carry = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t v = (uint64_t)diff[i] + (uint64_t)(ed_p[i] & mask) + carry;
		r[i] = (uint32_t)v;
		carry = v >> 32;
	}
}

static void ed_fe_neg(uint32_t r[8], const uint32_t a[8]) {
	uint32_t z[8] = {0};
	ed_fe_sub(r, z, a);
}

static void ed_fe_reduce512(uint32_t r[8], const uint32_t prod[16]) {
	// Fold upper 256 bits via 2^256 ≡ 38 (mod 2^255 - 19).
	uint32_t t[8];
	uint64_t carry = 0;
	for (size_t i = 0; i < 8u; i++) {
		uint64_t v = (uint64_t)prod[i] + (uint64_t)prod[i + 8u] * 38u + carry;
		t[i] = (uint32_t)v;
		carry = v >> 32;
	}
	uint64_t extra = carry * 38u + (uint64_t)(t[7] >> 31) * 19u;
	t[7] &= 0x7fffffffu;
	for (size_t i = 0; i < 8u && extra != 0; i++) {
		uint64_t v = (uint64_t)t[i] + extra;
		t[i] = (uint32_t)v;
		extra = v >> 32;
	}
	if (extra != 0) {
		extra *= 38u;
		for (size_t i = 0; i < 8u && extra != 0; i++) {
			uint64_t v = (uint64_t)t[i] + extra;
			t[i] = (uint32_t)v;
			extra = v >> 32;
		}
	}
	ed_cond_sub_p(r, t);
}

static void ed_fe_mul(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	uint32_t prod[16] = {0};
	for (size_t i = 0; i < 8u; i++) {
		uint64_t ai = a[i], c, v;
		v = (uint64_t)prod[i + 0u] + ai * b[0]; prod[i + 0u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 1u] + ai * b[1] + c; prod[i + 1u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 2u] + ai * b[2] + c; prod[i + 2u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 3u] + ai * b[3] + c; prod[i + 3u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 4u] + ai * b[4] + c; prod[i + 4u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 5u] + ai * b[5] + c; prod[i + 5u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 6u] + ai * b[6] + c; prod[i + 6u] = (uint32_t)v; c = v >> 32;
		v = (uint64_t)prod[i + 7u] + ai * b[7] + c; prod[i + 7u] = (uint32_t)v; c = v >> 32;
		prod[i + 8u] = (uint32_t)c;
	}
	ed_fe_reduce512(r, prod);
}

static void ed_fe_sq(uint32_t r[8], const uint32_t a[8]) {
	uint32_t prod[16];
	sym_sq8(prod, a);
	ed_fe_reduce512(r, prod);
}

static void ed_fe_sqn(uint32_t r[8], const uint32_t a[8], int n) {
	ed_fe_sq(r, a);
	for (int i = 1; i < n; i++) ed_fe_sq(r, r);
}

// Compute a^((p-5)/8) = a^(2^252 - 3) using a 251S + 11M Fermat addition chain.
static void ed_fe_pow2523(uint32_t r[8], const uint32_t a[8]) {
	uint32_t t0[8], t1[8], t2[8], t3[8];
	ed_fe_sq(t0, a);            // 2^1
	ed_fe_sqn(t1, t0, 2);       // 2^3
	ed_fe_mul(t1, a, t1);       // 2^3 + 1
	ed_fe_mul(t0, t0, t1);      // 2^3 + 2^1 + 1 = 11
	ed_fe_sq(t0, t0);           // 22
	ed_fe_mul(t0, t1, t0);      // 2^5 - 1
	ed_fe_sqn(t1, t0, 5);
	ed_fe_mul(t0, t1, t0);      // 2^10 - 1
	ed_fe_sqn(t1, t0, 10);
	ed_fe_mul(t1, t1, t0);      // 2^20 - 1
	ed_fe_sqn(t2, t1, 20);
	ed_fe_mul(t1, t2, t1);      // 2^40 - 1
	ed_fe_sqn(t1, t1, 10);
	ed_fe_mul(t0, t1, t0);      // 2^50 - 1
	ed_fe_sqn(t1, t0, 50);
	ed_fe_mul(t1, t1, t0);      // 2^100 - 1
	ed_fe_sqn(t2, t1, 100);
	ed_fe_mul(t1, t2, t1);      // 2^200 - 1
	ed_fe_sqn(t1, t1, 50);
	ed_fe_mul(t0, t1, t0);      // 2^250 - 1
	ed_fe_sqn(t3, t0, 2);
	ed_fe_mul(r, t3, a);        // 2^252 - 3
}

static void ed_fe_to_bytes(uint8_t out[32], const uint32_t a[8]) {
	uint32_t t[8];
	ed_cond_sub_p(t, a);
	for (size_t i = 0; i < 8u; i++) sig_put_le32(out + i * 4u, t[i]);
}

typedef struct ed_pt {
	uint32_t x[8];
	uint32_t y[8];
	uint32_t z[8];
	uint32_t t[8];
} ed_pt;

// Cached extended twisted Edwards point for fast addition: (Y+X, Y-X, Z, 2*d*T).
typedef struct ed_cached {
	uint32_t ypx[8];
	uint32_t ymx[8];
	uint32_t z[8];
	uint32_t t2d[8];
} ed_cached;

static void ed_pt_zero(ed_pt *p) {
	bn_zero(p->x, 8u);
	bn_zero(p->y, 8u);
	p->y[0] = 1u;
	bn_zero(p->z, 8u);
	p->z[0] = 1u;
	bn_zero(p->t, 8u);
}

static void ed_pt_to_cached(ed_cached *out, const ed_pt *p) {
	uint32_t d2[8];
	ed_fe_add(out->ypx, p->y, p->x);
	ed_fe_sub(out->ymx, p->y, p->x);
	bn_copy(out->z, p->z, 8u);
	ed_fe_mul(d2, p->t, ed_d);
	ed_fe_add(out->t2d, d2, d2);
}

// Dedicated negation-free extended point doubling (4S + 2M when need_t=0, 4S + 3M when need_t=1).
static void ed_pt_dbl(ed_pt *r, const ed_pt *p, int need_t) {
	uint32_t a[8], b[8], c[8], e[8], f[8], g[8], h[8];
	ed_fe_sq(a, p->x);         // A = X1^2
	ed_fe_sq(b, p->y);         // B = Y1^2
	ed_fe_sq(c, p->z);
	ed_fe_add(c, c, c);        // C = 2*Z1^2
	ed_fe_add(e, p->x, p->y);
	ed_fe_sq(e, e);
	ed_fe_sub(e, e, a);
	ed_fe_sub(e, e, b);        // E = (X1+Y1)^2 - A - B
	ed_fe_sub(g, b, a);        // G = B - A
	ed_fe_sub(f, c, g);        // F = C - G (negated vs standard, cancels across X/Y/Z/T)
	ed_fe_add(h, a, b);        // H = A + B (negated vs standard, cancels across X/Y/Z/T)
	ed_fe_mul(r->x, e, f);
	ed_fe_mul(r->y, g, h);
	ed_fe_mul(r->z, f, g);
	if (need_t) ed_fe_mul(r->t, e, h);
}

// Extended + cached addition (7M when need_t=0, 8M when need_t=1; neg=1 subtracts q).
static void ed_pt_add_cached(ed_pt *r, const ed_pt *p, const ed_cached *q, int neg, int need_t) {
	uint32_t a[8], b[8], c[8], d[8], e[8], f[8], g[8], h[8], tmp[8];
	ed_fe_sub(tmp, p->y, p->x);
	ed_fe_mul(a, tmp, neg ? q->ypx : q->ymx);
	ed_fe_add(tmp, p->y, p->x);
	ed_fe_mul(b, tmp, neg ? q->ymx : q->ypx);
	ed_fe_mul(c, p->t, q->t2d);
	if (neg) ed_fe_neg(c, c);
	ed_fe_mul(d, p->z, q->z);
	ed_fe_add(d, d, d);
	ed_fe_sub(e, b, a);
	ed_fe_sub(f, d, c);
	ed_fe_add(g, d, c);
	ed_fe_add(h, b, a);
	ed_fe_mul(r->x, e, f);
	ed_fe_mul(r->y, g, h);
	ed_fe_mul(r->z, f, g);
	if (need_t) ed_fe_mul(r->t, e, h);
}

static int ed_pt_decode(ed_pt *out, const uint8_t enc[32]) {
	uint32_t y[8];
	for (size_t i = 0; i < 8u; i++) y[i] = sig_le32(enc + i * 4u);
	uint32_t sign = (y[7] >> 31) & 1u;
	y[7] &= 0x7fffffffu;
	if (!bn_lt(y, ed_p, 8u)) return -1;

	uint32_t y2[8], u[8], v[8], v3[8], v7[8], uv7[8], x[8], chk[8];
	uint32_t one[8] = {1u, 0, 0, 0, 0, 0, 0, 0};
	ed_fe_sq(y2, y);
	ed_fe_sub(u, y2, one);   // u = y^2 - 1
	ed_fe_mul(v, ed_d, y2);
	ed_fe_add(v, v, one);    // v = d*y^2 + 1

	ed_fe_sq(v3, v);
	ed_fe_mul(v3, v3, v);    // v^3
	ed_fe_sq(v7, v3);
	ed_fe_mul(v7, v7, v);    // v^7
	ed_fe_mul(uv7, u, v7);   // u*v^7
	ed_fe_pow2523(x, uv7);
	ed_fe_mul(x, x, u);
	ed_fe_mul(x, x, v3); // x = u*v^3*(u*v^7)^((p-5)/8)

	uint32_t x2[8];
	ed_fe_sq(x2, x);
	ed_fe_mul(chk, v, x2);
	if (!bn_ct_eq(chk, u, 8u)) {
		uint32_t neg_u[8];
		ed_fe_neg(neg_u, u);
		if (!bn_ct_eq(chk, neg_u, 8u)) return -1;
		ed_fe_mul(x, x, ed_sqrtm1);
	}
	if (bn_is_zero(x, 8u) && sign != 0) return -1;
	if ((x[0] & 1u) != sign) ed_fe_neg(x, x);

	bn_copy(out->x, x, 8u);
	bn_copy(out->y, y, 8u);
	bn_zero(out->z, 8u);
	out->z[0] = 1u;
	ed_fe_mul(out->t, x, y);
	return 0;
}

static void ed_build_odd_cached(ed_cached tbl[8], const ed_pt *base) {
	ed_pt p2, acc;
	ed_cached p2c;
	ed_pt_to_cached(&tbl[0], base);
	ed_pt_dbl(&p2, base, 1);
	ed_pt_to_cached(&p2c, &p2);
	acc = *base;
	for (size_t i = 1; i < 8u; i++) {
		ed_pt_add_cached(&acc, &acc, &p2c, 0, 1);
		ed_pt_to_cached(&tbl[i], &acc);
	}
}

// Fast RFC 8032 mod L reduction (TweetNaCl byte-wise modL, overflow-free pure ISO C11).
static void ed_reduce_scalar(uint32_t out[8], const uint8_t h[64]) {
	static const uint8_t L_bytes[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
	                                    0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	                                    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};
	int64_t x[64];
	for (size_t i = 0; i < 64u; i++) x[i] = (int64_t)h[i];
	for (int i = 63; i >= 32; i--) {
		int64_t carry = 0;
		int64_t xi = x[i];
		for (int j = i - 32; j < i - 12; j++) {
			x[j] += carry - 16 * xi * (int64_t)L_bytes[j - (i - 32)];
			int64_t t = x[j] + 128;
			carry = (int64_t)(((uint64_t)(t + (1LL << 40))) >> 8) - (1LL << 32);
			x[j] -= carry * 256;
		}
		x[i - 12] += carry;
		x[i] = 0;
	}
	int64_t carry = 0;
	for (int j = 0; j < 32; j++) {
		x[j] += carry - ((int64_t)(((uint64_t)(x[31] + (1LL << 40))) >> 4) - (1LL << 36)) * (int64_t)L_bytes[j];
		carry = (int64_t)(((uint64_t)(x[j] + (1LL << 40))) >> 8) - (1LL << 32);
		x[j] &= 255;
	}
	for (int j = 0; j < 32; j++) x[j] -= carry * (int64_t)L_bytes[j];
	uint8_t r[32];
	for (int i = 0; i < 32; i++) {
		x[i + (i < 31 ? 1 : 0)] += (i < 31) ? ((int64_t)(((uint64_t)(x[i] + (1LL << 40))) >> 8) - (1LL << 32)) : 0;
		r[i] = (uint8_t)(x[i] & 255);
	}
	for (size_t i = 0; i < 8u; i++) out[i] = sig_le32(r + i * 4u);
}

int hw_sig_verify_ed25519(const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len, const uint8_t *sig,
                          size_t sig_len) {
	if (!pk || !pk->key || !sig || (msg_len > 0 && !msg)) return HW_SIG_ERR_INVALID;
	if (pk->key_type != HW_SIG_KEY_ED25519 || pk->key_len != 32u) return HW_SIG_ERR_INVALID;
	if (sig_len != 64u) return HW_SIG_ERR_BAD_SIG;

	uint32_t s[8];
	for (size_t i = 0; i < 8u; i++) s[i] = sig_le32(sig + 32u + i * 4u);
	// Reject non-canonical s >= L (RFC 8032 5.1.7).
	if (!bn_lt(s, ed_L, 8u)) return HW_SIG_ERR_BAD_SIG;

	ed_pt A, R;
	if (ed_pt_decode(&A, pk->key) != 0) return HW_SIG_ERR_INVALID;
	if (ed_pt_decode(&R, sig) != 0) return HW_SIG_ERR_BAD_SIG;

	// k = SHA-512(R || A || msg) mod L.
	sha512_ctx ctx;
	sha512_init(&ctx, 0);
	sha512_update(&ctx, sig, 32u);
	sha512_update(&ctx, pk->key, 32u);
	if (msg_len > 0) sha512_update(&ctx, msg, msg_len);
	uint8_t h[64];
	sha512_final(&ctx, h);
	uint32_t k[8];
	ed_reduce_scalar(k, h);

	ed_pt B;
	bn_copy(B.x, ed_bx, 8u);
	bn_copy(B.y, ed_by, 8u);
	bn_zero(B.z, 8u);
	B.z[0] = 1u;
	ed_fe_mul(B.t, ed_bx, ed_by);

	// Double-scalar mul T = s*B - k*A using signed w=5 wNAF + lazy T (zero final inversion).
	ed_cached b_tbl[8], a_tbl[8];
	ed_build_odd_cached(b_tbl, &B);
	ed_build_odd_cached(a_tbl, &A);

	int8_t naf_s[258], naf_k[258];
	size_t ls = sig_to_wnaf(naf_s, s, 8u, 5);
	size_t lk = sig_to_wnaf(naf_k, k, 8u, 5);
	size_t lmax = ls > lk ? ls : lk;

	ed_pt T;
	ed_pt_zero(&T);
	for (int i = (int)lmax - 1; i >= 0; i--) {
		int ds = ((size_t)i < ls) ? naf_s[i] : 0;
		int dk = ((size_t)i < lk) ? naf_k[i] : 0;
		ed_pt_dbl(&T, &T, ds != 0 || dk != 0);
		if (ds != 0) {
			size_t idx = (size_t)((ds > 0 ? ds : -ds) >> 1);
			ed_pt_add_cached(&T, &T, &b_tbl[idx], ds < 0, dk != 0);
		}
		if (dk != 0) {
			size_t idx = (size_t)((dk > 0 ? dk : -dk) >> 1);
			// Subtract k*A, so flip sign. Next step is dbl (ignores T), so need_t = 0.
			ed_pt_add_cached(&T, &T, &a_tbl[idx], dk > 0, 0);
		}
	}

	// Projective equality check T == R (R has Z = 1): Tx == Rx*Tz && Ty == Ry*Tz && Tz != 0.
	if (bn_is_zero(T.z, 8u)) return HW_SIG_ERR_BAD_SIG;
	uint32_t rxz[8], ryz[8];
	uint8_t b_tx[32], b_rxz[32], b_ty[32], b_ryz[32];
	ed_fe_mul(rxz, R.x, T.z);
	ed_fe_mul(ryz, R.y, T.z);
	ed_fe_to_bytes(b_tx, T.x);
	ed_fe_to_bytes(b_rxz, rxz);
	ed_fe_to_bytes(b_ty, T.y);
	ed_fe_to_bytes(b_ryz, ryz);
	return (sig_ct_eq(b_tx, b_rxz, 32u) && sig_ct_eq(b_ty, b_ryz, 32u)) ? HW_SIG_OK : HW_SIG_ERR_BAD_SIG;
}

// ===========================================================================
// High-level dispatch (X.509, TLS SignatureScheme, TLS 1.3 CertificateVerify)
// ===========================================================================

int hw_sig_verify_x509(const hw_sig_x509_alg *alg, const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len,
                       const uint8_t *sig, size_t sig_len) {
	if (!alg || !pk || !sig || (msg_len > 0 && !msg)) return HW_SIG_ERR_INVALID;
	if (alg->kind == HW_SIG_ALG_ED25519) {
		return hw_sig_verify_ed25519(pk, msg, msg_len, sig, sig_len);
	}
	uint8_t digest[64];
	size_t dlen = 0;
	int rc = hw_sig_hash(alg->hash_alg, msg, msg_len, digest, &dlen);
	if (rc != HW_SIG_OK) return rc;

	switch (alg->kind) {
	case HW_SIG_ALG_ECDSA:
		return hw_sig_verify_ecdsa_digest(pk->key_type, pk, digest, dlen, sig, sig_len);
	case HW_SIG_ALG_RSA_PKCS1:
		return hw_sig_verify_rsa_pkcs1_digest(pk, alg->hash_alg, digest, dlen, sig, sig_len);
	case HW_SIG_ALG_RSA_PSS: {
		size_t slen = (alg->salt_len == 0xffffu) ? dlen : (size_t)alg->salt_len;
		return hw_sig_verify_rsa_pss_digest(pk, alg->hash_alg, slen, digest, dlen, sig, sig_len);
	}
	default:
		return HW_SIG_ERR_UNSUPPORTED;
	}
}

static int scheme_to_alg(uint16_t sig_scheme, int tls13_only, const hw_sig_pubkey *pk, hw_sig_x509_alg *out) {
	sig_zero(out, sizeof(*out));
	switch (sig_scheme) {
	case HW_SIG_SCHEME_ECDSA_P256_SHA256:
		if (pk->key_type != HW_SIG_KEY_EC_P256) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_ECDSA;
		out->hash_alg = HW_SIG_HASH_SHA256;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_ECDSA_P384_SHA384:
		if (pk->key_type != HW_SIG_KEY_EC_P384) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_ECDSA;
		out->hash_alg = HW_SIG_HASH_SHA384;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_RSAE_SHA256:
		if (pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA256;
		out->salt_len = 32;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_RSAE_SHA384:
		if (pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA384;
		out->salt_len = 48;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_RSAE_SHA512:
		if (pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA512;
		out->salt_len = 64;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_PSS_SHA256:
		if (pk->key_type != HW_SIG_KEY_RSA || !pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA256;
		out->salt_len = 32;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_PSS_SHA384:
		if (pk->key_type != HW_SIG_KEY_RSA || !pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA384;
		out->salt_len = 48;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PSS_PSS_SHA512:
		if (pk->key_type != HW_SIG_KEY_RSA || !pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PSS;
		out->hash_alg = HW_SIG_HASH_SHA512;
		out->salt_len = 64;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_ED25519:
		if (pk->key_type != HW_SIG_KEY_ED25519) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_ED25519;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PKCS1_SHA256:
		if (tls13_only || pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA256;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PKCS1_SHA384:
		if (tls13_only || pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA384;
		return HW_SIG_OK;
	case HW_SIG_SCHEME_RSA_PKCS1_SHA512:
		if (tls13_only || pk->key_type != HW_SIG_KEY_RSA || pk->pss_only) return HW_SIG_ERR_INVALID;
		out->kind = HW_SIG_ALG_RSA_PKCS1;
		out->hash_alg = HW_SIG_HASH_SHA512;
		return HW_SIG_OK;
	default:
		return HW_SIG_ERR_UNSUPPORTED;
	}
}

int hw_sig_verify_scheme(uint16_t sig_scheme, const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len,
                         const uint8_t *sig, size_t sig_len) {
	if (!pk || !sig || (msg_len > 0 && !msg)) return HW_SIG_ERR_INVALID;
	hw_sig_x509_alg alg;
	int rc = scheme_to_alg(sig_scheme, 0, pk, &alg);
	if (rc != HW_SIG_OK) return rc;
	return hw_sig_verify_x509(&alg, pk, msg, msg_len, sig, sig_len);
}

int hw_sig_verify_tls13_cv_ctx(uint16_t sig_scheme, const hw_sig_pubkey *pk, const char *context_str,
                               const uint8_t *transcript_hash, size_t hash_len, const uint8_t *sig, size_t sig_len) {
	if (!pk || !context_str || !transcript_hash || !sig) return HW_SIG_ERR_INVALID;
	if (hash_len == 0 || hash_len > 64u) return HW_SIG_ERR_INVALID;
	hw_sig_x509_alg alg;
	int rc = scheme_to_alg(sig_scheme, 1, pk, &alg);
	if (rc != HW_SIG_OK) return rc;

	size_t ctx_len = sig_cstr_len(context_str);
	if (ctx_len > 128u) return HW_SIG_ERR_INVALID;
	uint8_t msg[64u + 128u + 1u + 64u];
	for (size_t i = 0; i < 64u; i++) msg[i] = 0x20u;
	sig_copy(msg + 64u, context_str, ctx_len);
	msg[64u + ctx_len] = 0x00u;
	sig_copy(msg + 64u + ctx_len + 1u, transcript_hash, hash_len);
	size_t msg_len = 64u + ctx_len + 1u + hash_len;

	return hw_sig_verify_x509(&alg, pk, msg, msg_len, sig, sig_len);
}

int hw_sig_verify_tls13_cv(uint16_t sig_scheme, const hw_sig_pubkey *pk, const uint8_t *transcript_hash,
                           size_t hash_len, const uint8_t *sig, size_t sig_len) {
	return hw_sig_verify_tls13_cv_ctx(sig_scheme, pk, "TLS 1.3, server CertificateVerify", transcript_hash, hash_len,
	                                  sig, sig_len);
}
