/*
 * hw_wasm_sig.c - freestanding signature verification (ECDSA P-256/P-384, RSA-PSS, RSA-PKCS1, Ed25519)
 * and SHA-256/384/512 for holywisp-client.wasm.
 *
 * Pure ISO C11 (zero libc imports, zero __int128, zero platform #ifs).
 */
#include "hw_wasm_sig.h"

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

// ===========================================================================
// Small freestanding helpers
// ===========================================================================

static void sig_zero(void *p, size_t n) {
	uint8_t *d = (uint8_t *)p;
	for (size_t i = 0; i < n; i++) d[i] = 0;
}

static void sig_copy(void *dst, const void *src, size_t n) {
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static int sig_ct_eq(const uint8_t *a, const uint8_t *b, size_t n) {
	uint32_t diff = 0;
	for (size_t i = 0; i < n; i++) diff |= (uint32_t)(a[i] ^ b[i]);
	return diff == 0;
}

static inline uint32_t sig_be32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void sig_put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline uint64_t sig_be64(const uint8_t *p) {
	return ((uint64_t)sig_be32(p) << 32) | (uint64_t)sig_be32(p + 4);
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

static inline uint32_t sig_rotr32(uint32_t x, int r) {
	return (x >> r) | (x << (32 - r));
}

static inline uint64_t sig_rotr64(uint64_t x, int r) {
	return (x >> r) | (x << (64 - r));
}

static size_t sig_cstr_len(const char *s) {
	size_t n = 0;
	while (s[n] != '\0') n++;
	return n;
}

// ===========================================================================
// SHA-256 (FIPS 180-4)
// ===========================================================================

static const uint32_t sig_k256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

typedef struct sha256_ctx {
	uint32_t h[8];
	uint64_t total;
	uint8_t buf[64];
	size_t buf_len;
} sha256_ctx;

#if defined(__wasm_simd128__)
static inline v128_t sig_rotr32_v4(v128_t x, int r) {
	return wasm_v128_or(wasm_u32x4_shr(x, r), wasm_i32x4_shl(x, 32 - r));
}

static inline v128_t sig_sched4_v4(v128_t w0, v128_t w1, v128_t w2, v128_t w3) {
	v128_t t1 = wasm_i32x4_shuffle(w0, w1, 1, 2, 3, 4);
	v128_t s0 = wasm_v128_xor(wasm_v128_xor(sig_rotr32_v4(t1, 7), sig_rotr32_v4(t1, 18)), wasm_u32x4_shr(t1, 3));
	v128_t t2 = wasm_i32x4_shuffle(w2, w3, 1, 2, 3, 4);
	v128_t sum = wasm_i32x4_add(wasm_i32x4_add(w0, s0), t2);
	v128_t d0 = wasm_i32x4_shuffle(w3, w3, 2, 3, 0, 0);
	v128_t s1_lo = wasm_v128_xor(wasm_v128_xor(sig_rotr32_v4(d0, 17), sig_rotr32_v4(d0, 19)), wasm_u32x4_shr(d0, 10));
	v128_t lo = wasm_i32x4_add(sum, s1_lo);
	v128_t d1 = wasm_i32x4_shuffle(lo, lo, 0, 0, 0, 1);
	v128_t s1_hi = wasm_v128_xor(wasm_v128_xor(sig_rotr32_v4(d1, 17), sig_rotr32_v4(d1, 19)), wasm_u32x4_shr(d1, 10));
	v128_t hi = wasm_i32x4_add(sum, s1_hi);
	return wasm_i32x4_shuffle(lo, hi, 0, 1, 6, 7);
}

static void sha256_compress(uint32_t h[8], const uint8_t block[64]) {
	v128_t w[16];
	for (size_t i = 0; i < 4; i++) {
		v128_t x = wasm_v128_load(block + i * 16);
		w[i] = wasm_i8x16_shuffle(x, x, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
	}
	for (size_t i = 4; i < 16; i++) {
		w[i] = sig_sched4_v4(w[i - 4], w[i - 3], w[i - 2], w[i - 1]);
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
	uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
	for (size_t i = 0; i < 16; i++) {
		uint32_t wt[4];
		wasm_v128_store(wt, wasm_i32x4_add(w[i], wasm_v128_load(sig_k256 + i * 4)));
		for (size_t j = 0; j < 4; j++) {
			uint32_t s1 = sig_rotr32(e, 6) ^ sig_rotr32(e, 11) ^ sig_rotr32(e, 25);
			uint32_t ch = g ^ (e & (f ^ g));
			uint32_t t1 = hh + s1 + ch + wt[j];
			uint32_t s0 = sig_rotr32(a, 2) ^ sig_rotr32(a, 13) ^ sig_rotr32(a, 22);
			uint32_t maj = (a & (b | c)) | (b & c);
			uint32_t t2 = s0 + maj;
			hh = g;
			g = f;
			f = e;
			e = d + t1;
			d = c;
			c = b;
			b = a;
			a = t1 + t2;
		}
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
	h[5] += f;
	h[6] += g;
	h[7] += hh;
}
#else
static void sha256_compress(uint32_t h[8], const uint8_t block[64]) {
	uint32_t w[64];
	for (size_t i = 0; i < 16; i++) w[i] = sig_be32(block + i * 4);
	for (size_t i = 16; i < 64; i++) {
		uint32_t s0 = sig_rotr32(w[i - 15], 7) ^ sig_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = sig_rotr32(w[i - 2], 17) ^ sig_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
	uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
	for (size_t i = 0; i < 64; i++) {
		uint32_t s1 = sig_rotr32(e, 6) ^ sig_rotr32(e, 11) ^ sig_rotr32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = hh + s1 + ch + sig_k256[i] + w[i];
		uint32_t s0 = sig_rotr32(a, 2) ^ sig_rotr32(a, 13) ^ sig_rotr32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = s0 + maj;
		hh = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
	h[5] += f;
	h[6] += g;
	h[7] += hh;
}
#endif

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
			sha256_compress(ctx->h, ctx->buf);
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
// SHA-384 / SHA-512 (FIPS 180-4)
// ===========================================================================

static const uint64_t sig_k512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

typedef struct sha512_ctx {
	uint64_t h[8];
	uint64_t total_lo;
	uint64_t total_hi;
	uint8_t buf[128];
	size_t buf_len;
	int is_384;
} sha512_ctx;

static void sha512_compress(uint64_t h[8], const uint8_t block[128]) {
	uint64_t w[80];
	for (size_t i = 0; i < 16; i++) w[i] = sig_be64(block + i * 8);
	for (size_t i = 16; i < 80; i++) {
		uint64_t s0 = sig_rotr64(w[i - 15], 1) ^ sig_rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
		uint64_t s1 = sig_rotr64(w[i - 2], 19) ^ sig_rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint64_t a = h[0], b = h[1], c = h[2], d = h[3];
	uint64_t e = h[4], f = h[5], g = h[6], hh = h[7];
	for (size_t i = 0; i < 80; i++) {
		uint64_t s1 = sig_rotr64(e, 14) ^ sig_rotr64(e, 18) ^ sig_rotr64(e, 41);
		uint64_t ch = (e & f) ^ ((~e) & g);
		uint64_t t1 = hh + s1 + ch + sig_k512[i] + w[i];
		uint64_t s0 = sig_rotr64(a, 28) ^ sig_rotr64(a, 34) ^ sig_rotr64(a, 39);
		uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint64_t t2 = s0 + maj;
		hh = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
	h[5] += f;
	h[6] += g;
	h[7] += hh;
}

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
			sha512_compress(ctx->h, ctx->buf);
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

static void bn_add_mod(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, size_t nl) {
	uint32_t sum[BN_MAX_LIMBS];
	uint32_t diff[BN_MAX_LIMBS];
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
	uint32_t sel = (uint32_t)(carry | (borrow ^ 1u));
	uint32_t mask = 0u - sel;
	for (size_t i = 0; i < nl; i++) r[i] = (diff[i] & mask) | (sum[i] & ~mask);
}

static void bn_sub_mod(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, size_t nl) {
	uint32_t diff[BN_MAX_LIMBS];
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

static void bn_cond_sub(uint32_t *r, const uint32_t *a, const uint32_t *m, size_t nl) {
	uint32_t diff[BN_MAX_LIMBS];
	uint64_t borrow = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)m[i] - borrow;
		diff[i] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t mask = 0u - (uint32_t)(borrow ^ 1u);
	for (size_t i = 0; i < nl; i++) r[i] = (diff[i] & mask) | (a[i] & ~mask);
}

static uint32_t bn_n0inv(uint32_t n0) {
	// Newton-Raphson inversion mod 2^32 for odd n0, returning -n0^(-1) mod 2^32.
	uint32_t x = n0;
	for (int i = 0; i < 4; i++) x *= 2u - n0 * x;
	return 0u - x;
}

// CIOS Montgomery multiplication: r = a * b * R^(-1) mod m, where R = 2^(32*nl), m odd.
static void bn_mont_mul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, uint32_t n0inv,
                        size_t nl) {
	uint32_t t[BN_MAX_LIMBS + 2u];
	for (size_t i = 0; i < nl + 2u; i++) t[i] = 0;
	for (size_t i = 0; i < nl; i++) {
		uint64_t carry = 0;
		uint64_t bi = b[i];
		for (size_t j = 0; j < nl; j++) {
			uint64_t v = (uint64_t)t[j] + (uint64_t)a[j] * bi + carry;
			t[j] = (uint32_t)v;
			carry = v >> 32;
		}
		uint64_t v = (uint64_t)t[nl] + carry;
		t[nl] = (uint32_t)v;
		t[nl + 1u] = (uint32_t)(v >> 32);

		uint32_t mi = t[0] * n0inv;
		carry = ((uint64_t)t[0] + (uint64_t)mi * m[0]) >> 32;
		for (size_t j = 1; j < nl; j++) {
			uint64_t u = (uint64_t)t[j] + (uint64_t)mi * m[j] + carry;
			t[j - 1u] = (uint32_t)u;
			carry = u >> 32;
		}
		uint64_t u = (uint64_t)t[nl] + carry;
		t[nl - 1u] = (uint32_t)u;
		t[nl] = t[nl + 1u] + (uint32_t)(u >> 32);
	}
	uint32_t diff[BN_MAX_LIMBS];
	uint64_t borrow = 0;
	for (size_t j = 0; j < nl; j++) {
		uint64_t d = (uint64_t)t[j] - (uint64_t)m[j] - borrow;
		diff[j] = (uint32_t)d;
		borrow = (d >> 63) & 1u;
	}
	uint32_t sel = (uint32_t)(t[nl] | (borrow ^ 1u));
	uint32_t mask = 0u - sel;
	for (size_t j = 0; j < nl; j++) r[j] = (diff[j] & mask) | (t[j] & ~mask);
}

static void bn_mont_sq(uint32_t *r, const uint32_t *a, const uint32_t *m, uint32_t n0inv, size_t nl) {
	bn_mont_mul(r, a, a, m, n0inv, nl);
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
		// to_mont(2) = 2 * R mod m.
		uint32_t two_m[BN_MAX_LIMBS];
		bn_add_mod(two_m, one_m, one_m, m, nl);
		// Raise to 32*nl in Montgomery domain: to_mont(2^(32*nl)) = R^2 mod m.
		uint32_t exp_val = (uint32_t)(32u * nl);
		uint8_t exp_be[4];
		sig_put_be32(exp_be, exp_val);
		bn_mont_pow_bytes(r2, two_m, one_m, exp_be, 4, m, n0inv, nl);
	} else {
		bn_zero(one_m, nl);
		one_m[0] = 1u;
		for (size_t k = 0; k < 32u * nl; k++) bn_add_mod(one_m, one_m, one_m, m, nl);
		bn_copy(r2, one_m, nl);
		for (size_t k = 0; k < 32u * nl; k++) bn_add_mod(r2, r2, r2, m, nl);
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
	uint32_t one_n[EC_MAX_LIMBS];
	uint32_t p_minus_2[EC_MAX_LIMBS];
	uint32_t n_minus_2[EC_MAX_LIMBS];
	uint32_t n0inv_p;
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
    .one_n = {0x039cdaafu, 0x0c46353du, 0x58e8617bu, 0x43190552u, 0x00000000u, 0x00000000u, 0xffffffffu, 0x00000000u},
    .p_minus_2 = {0xfffffffdu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0xffffffffu},
    .n_minus_2 = {0xfc63254fu, 0xf3b9cac2u, 0xa7179e84u, 0xbce6faadu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0xffffffffu},
    .n0inv_p = 0x00000001u,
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
    .one_n = {0x333ad68du, 0x1313e695u, 0xb74f5885u, 0xa7e5f24du, 0x0bc8d220u, 0x389cb27eu, 0x00000000u, 0x00000000u,
              0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u},
    .p_minus_2 = {0xfffffffdu, 0x00000000u, 0x00000000u, 0xffffffffu, 0xfffffffeu, 0xffffffffu, 0xffffffffu,
                  0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    .n_minus_2 = {0xccc52971u, 0xecec196au, 0x48b0a77au, 0x581a0db2u, 0xf4372ddfu, 0xc7634d81u, 0xffffffffu,
                  0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    .n0inv_p = 0x00000001u,
    .n0inv_n = 0xe88fdc45u,
};

typedef struct ec_jac {
	uint32_t x[EC_MAX_LIMBS];
	uint32_t y[EC_MAX_LIMBS];
	uint32_t z[EC_MAX_LIMBS];
} ec_jac;

static void ec_fp_inv(const ec_curve *c, uint32_t *out, const uint32_t *a_m, int use_n) {
	const uint32_t *m = use_n ? c->n : c->p;
	const uint32_t *one = use_n ? c->one_n : c->one_p;
	const uint32_t *exp = use_n ? c->n_minus_2 : c->p_minus_2;
	uint32_t n0inv = use_n ? c->n0inv_n : c->n0inv_p;
	uint8_t exp_be[48];
	bn_to_be(exp_be, c->bytes, exp, c->nl);
	bn_mont_pow_bytes(out, a_m, one, exp_be, c->bytes, m, n0inv, c->nl);
}

// Jacobian doubling for a = -3 (mod p).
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

	bn_mont_sq(delta, p->z, c->p, c->n0inv_p, nl);
	bn_mont_sq(gamma, p->y, c->p, c->n0inv_p, nl);
	bn_mont_mul(beta, p->x, gamma, c->p, c->n0inv_p, nl);

	bn_sub_mod(t1, p->x, delta, c->p, nl);
	bn_add_mod(t2, p->x, delta, c->p, nl);
	bn_mont_mul(alpha, t1, t2, c->p, c->n0inv_p, nl);
	bn_add_mod(t1, alpha, alpha, c->p, nl);
	bn_add_mod(alpha, t1, alpha, c->p, nl); // alpha = 3*(X - Z^2)*(X + Z^2)

	bn_add_mod(t1, beta, beta, c->p, nl);
	bn_add_mod(beta4, t1, t1, c->p, nl);
	bn_add_mod(beta8, beta4, beta4, c->p, nl);

	bn_mont_sq(x3, alpha, c->p, c->n0inv_p, nl);
	bn_sub_mod(x3, x3, beta8, c->p, nl);

	bn_add_mod(t1, p->y, p->z, c->p, nl);
	bn_mont_sq(z3, t1, c->p, c->n0inv_p, nl);
	bn_sub_mod(z3, z3, gamma, c->p, nl);
	bn_sub_mod(z3, z3, delta, c->p, nl);

	bn_sub_mod(t1, beta4, x3, c->p, nl);
	bn_mont_mul(y3, alpha, t1, c->p, c->n0inv_p, nl);
	bn_mont_sq(gamma2, gamma, c->p, c->n0inv_p, nl);
	bn_add_mod(t2, gamma2, gamma2, c->p, nl);
	bn_add_mod(t2, t2, t2, c->p, nl);
	bn_add_mod(t2, t2, t2, c->p, nl);
	bn_sub_mod(y3, y3, t2, c->p, nl);

	bn_copy(r->x, x3, nl);
	bn_copy(r->y, y3, nl);
	bn_copy(r->z, z3, nl);
}

static void ec_add(const ec_curve *c, ec_jac *r, const ec_jac *p, const ec_jac *q) {
	size_t nl = c->nl;
	if (bn_is_zero(p->z, nl)) {
		*r = *q;
		return;
	}
	if (bn_is_zero(q->z, nl)) {
		*r = *p;
		return;
	}
	uint32_t z1z1[EC_MAX_LIMBS], z2z2[EC_MAX_LIMBS];
	uint32_t u1[EC_MAX_LIMBS], u2[EC_MAX_LIMBS];
	uint32_t s1[EC_MAX_LIMBS], s2[EC_MAX_LIMBS];
	uint32_t h[EC_MAX_LIMBS], rr[EC_MAX_LIMBS], t[EC_MAX_LIMBS];

	bn_mont_sq(z1z1, p->z, c->p, c->n0inv_p, nl);
	bn_mont_sq(z2z2, q->z, c->p, c->n0inv_p, nl);
	bn_mont_mul(u1, p->x, z2z2, c->p, c->n0inv_p, nl);
	bn_mont_mul(u2, q->x, z1z1, c->p, c->n0inv_p, nl);

	bn_mont_mul(t, q->z, z2z2, c->p, c->n0inv_p, nl);
	bn_mont_mul(s1, p->y, t, c->p, c->n0inv_p, nl);
	bn_mont_mul(t, p->z, z1z1, c->p, c->n0inv_p, nl);
	bn_mont_mul(s2, q->y, t, c->p, c->n0inv_p, nl);

	bn_sub_mod(h, u2, u1, c->p, nl);
	bn_sub_mod(rr, s2, s1, c->p, nl);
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
	uint32_t hh[EC_MAX_LIMBS], hhh[EC_MAX_LIMBS], v[EC_MAX_LIMBS];
	uint32_t x3[EC_MAX_LIMBS], y3[EC_MAX_LIMBS], z3[EC_MAX_LIMBS];

	bn_mont_sq(hh, h, c->p, c->n0inv_p, nl);
	bn_mont_mul(hhh, h, hh, c->p, c->n0inv_p, nl);
	bn_mont_mul(v, u1, hh, c->p, c->n0inv_p, nl);

	bn_mont_sq(x3, rr, c->p, c->n0inv_p, nl);
	bn_sub_mod(x3, x3, hhh, c->p, nl);
	bn_add_mod(t, v, v, c->p, nl);
	bn_sub_mod(x3, x3, t, c->p, nl);

	bn_sub_mod(t, v, x3, c->p, nl);
	bn_mont_mul(y3, rr, t, c->p, c->n0inv_p, nl);
	bn_mont_mul(t, s1, hhh, c->p, c->n0inv_p, nl);
	bn_sub_mod(y3, y3, t, c->p, nl);

	bn_mont_mul(t, p->z, q->z, c->p, c->n0inv_p, nl);
	bn_mont_mul(z3, t, h, c->p, c->n0inv_p, nl);

	bn_copy(r->x, x3, nl);
	bn_copy(r->y, y3, nl);
	bn_copy(r->z, z3, nl);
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
	bn_mont_mul(qx_m, qx, c->r2_p, c->p, c->n0inv_p, nl);
	bn_mont_mul(qy_m, qy, c->r2_p, c->p, c->n0inv_p, nl);
	bn_mont_mul(b_m, c->b, c->r2_p, c->p, c->n0inv_p, nl);
	bn_mont_sq(lhs, qy_m, c->p, c->n0inv_p, nl);
	bn_mont_sq(t, qx_m, c->p, c->n0inv_p, nl);
	bn_mont_mul(rhs, t, qx_m, c->p, c->n0inv_p, nl);
	bn_add_mod(t, qx_m, qx_m, c->p, nl);
	bn_add_mod(t, t, qx_m, c->p, nl);
	bn_sub_mod(rhs, rhs, t, c->p, nl);
	bn_add_mod(rhs, rhs, b_m, c->p, nl);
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
	bn_cond_sub(z, z, c->n, nl);

	// w = s^(-1) mod n; u1 = z*w mod n; u2 = r*w mod n.
	uint32_t s_m[EC_MAX_LIMBS], z_m[EC_MAX_LIMBS], r_m[EC_MAX_LIMBS], w_m[EC_MAX_LIMBS];
	uint32_t u1_m[EC_MAX_LIMBS], u2_m[EC_MAX_LIMBS], u1[EC_MAX_LIMBS], u2[EC_MAX_LIMBS];
	uint32_t one[EC_MAX_LIMBS];
	bn_zero(one, nl);
	one[0] = 1u;

	bn_mont_mul(s_m, s, c->r2_n, c->n, c->n0inv_n, nl);
	bn_mont_mul(z_m, z, c->r2_n, c->n, c->n0inv_n, nl);
	bn_mont_mul(r_m, r, c->r2_n, c->n, c->n0inv_n, nl);
	ec_fp_inv(c, w_m, s_m, 1);
	bn_mont_mul(u1_m, z_m, w_m, c->n, c->n0inv_n, nl);
	bn_mont_mul(u2_m, r_m, w_m, c->n, c->n0inv_n, nl);
	bn_mont_mul(u1, u1_m, one, c->n, c->n0inv_n, nl);
	bn_mont_mul(u2, u2_m, one, c->n, c->n0inv_n, nl);

	// Compute acc = u1*G + u2*Q using Shamir's trick.
	ec_jac g, q, gpq, acc;
	bn_mont_mul(g.x, c->gx, c->r2_p, c->p, c->n0inv_p, nl);
	bn_mont_mul(g.y, c->gy, c->r2_p, c->p, c->n0inv_p, nl);
	bn_copy(g.z, c->one_p, nl);
	bn_copy(q.x, qx_m, nl);
	bn_copy(q.y, qy_m, nl);
	bn_copy(q.z, c->one_p, nl);
	ec_add(c, &gpq, &g, &q);

	bn_zero(acc.x, nl);
	bn_zero(acc.y, nl);
	bn_zero(acc.z, nl);
	for (int i = (int)(c->bytes * 8u) - 1; i >= 0; i--) {
		ec_double(c, &acc, &acc);
		uint32_t b1 = (u1[(size_t)i / 32u] >> ((size_t)i % 32u)) & 1u;
		uint32_t b2 = (u2[(size_t)i / 32u] >> ((size_t)i % 32u)) & 1u;
		if (b1 && b2) {
			ec_add(c, &acc, &acc, &gpq);
		} else if (b1) {
			ec_add(c, &acc, &acc, &g);
		} else if (b2) {
			ec_add(c, &acc, &acc, &q);
		}
	}
	if (bn_is_zero(acc.z, nl)) return HW_SIG_ERR_BAD_SIG;

	// Convert affine x = X / Z^2 mod p, then reduce mod n and compare with r.
	uint32_t z2[EC_MAX_LIMBS], z2_inv[EC_MAX_LIMBS], x_m[EC_MAX_LIMBS], x[EC_MAX_LIMBS];
	bn_mont_sq(z2, acc.z, c->p, c->n0inv_p, nl);
	ec_fp_inv(c, z2_inv, z2, 0);
	bn_mont_mul(x_m, acc.x, z2_inv, c->p, c->n0inv_p, nl);
	bn_mont_mul(x, x_m, one, c->p, c->n0inv_p, nl);
	bn_cond_sub(x, x, c->n, nl);

	return bn_ct_eq(x, r, nl) ? HW_SIG_OK : HW_SIG_ERR_BAD_SIG;
}

// ===========================================================================
// RSA (PKCS#1 v1.5 and PSS, up to 4096-bit)
// ===========================================================================

static int rsa_modexp(const hw_sig_pubkey *pk, const uint8_t *sig, size_t sig_len, uint8_t *em_out, size_t *mod_bits_out) {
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
	uint32_t one[BN_MAX_LIMBS];
	bn_zero(one, nl);
	one[0] = 1u;

	bn_compute_r2(r2, one_m, n, n0inv, nl);
	bn_mont_mul(s_m, s, r2, n, n0inv, nl);
	bn_mont_pow_bytes(out_m, s_m, one_m, e_bytes, e_len, n, n0inv, nl);
	bn_mont_mul(out, out_m, one, n, n0inv, nl);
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
	int rc = rsa_modexp(pk, sig, sig_len, em, &mod_bits);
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
	int rc = rsa_modexp(pk, sig, sig_len, em_raw, &mod_bits);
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
static const uint32_t ed_p_minus_2[8] = {0xffffffebu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                                         0xffffffffu, 0xffffffffu, 0xffffffffu, 0x7fffffffu};
static const uint32_t ed_p_minus_5_div_8[8] = {0xfffffffdu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                                               0xffffffffu, 0xffffffffu, 0xffffffffu, 0x0fffffffu};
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

static void ed_fe_add(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	bn_add_mod(r, a, b, ed_p, 8u);
}

static void ed_fe_sub(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	bn_sub_mod(r, a, b, ed_p, 8u);
}

static void ed_fe_neg(uint32_t r[8], const uint32_t a[8]) {
	uint32_t z[8] = {0};
	bn_sub_mod(r, z, a, ed_p, 8u);
}

static void ed_fe_mul(uint32_t r[8], const uint32_t a[8], const uint32_t b[8]) {
	uint32_t prod[16] = {0};
	for (size_t i = 0; i < 8; i++) {
		uint64_t carry = 0;
		uint64_t ai = a[i];
		for (size_t j = 0; j < 8; j++) {
			uint64_t v = (uint64_t)prod[i + j] + ai * (uint64_t)b[j] + carry;
			prod[i + j] = (uint32_t)v;
			carry = v >> 32;
		}
		prod[i + 8] = (uint32_t)carry;
	}
	// Fold upper 256 bits via 2^256 ≡ 38 (mod 2^255 - 19).
	uint32_t t[8];
	uint64_t carry = 0;
	for (size_t i = 0; i < 8; i++) {
		uint64_t v = (uint64_t)prod[i] + (uint64_t)prod[i + 8] * 38u + carry;
		t[i] = (uint32_t)v;
		carry = v >> 32;
	}
	uint64_t extra = carry * 38u;
	for (size_t i = 0; i < 8; i++) {
		uint64_t v = (uint64_t)t[i] + extra;
		t[i] = (uint32_t)v;
		extra = v >> 32;
	}
	extra *= 38u;
	for (size_t i = 0; i < 8; i++) {
		uint64_t v = (uint64_t)t[i] + extra;
		t[i] = (uint32_t)v;
		extra = v >> 32;
	}
	bn_cond_sub(t, t, ed_p, 8u);
	bn_cond_sub(r, t, ed_p, 8u);
}

static void ed_fe_sq(uint32_t r[8], const uint32_t a[8]) {
	ed_fe_mul(r, a, a);
}

static void ed_fe_pow(uint32_t r[8], const uint32_t a[8], const uint32_t exp[8]) {
	uint32_t acc[8] = {1u, 0, 0, 0, 0, 0, 0, 0};
	for (int i = 255; i >= 0; i--) {
		ed_fe_sq(acc, acc);
		if ((exp[(size_t)i / 32u] >> ((size_t)i % 32u)) & 1u) ed_fe_mul(acc, acc, a);
	}
	bn_copy(r, acc, 8u);
}

static void ed_fe_inv(uint32_t r[8], const uint32_t a[8]) {
	ed_fe_pow(r, a, ed_p_minus_2);
}

static void ed_fe_to_bytes(uint8_t out[32], const uint32_t a[8]) {
	uint32_t t[8];
	bn_copy(t, a, 8u);
	bn_cond_sub(t, t, ed_p, 8u);
	for (size_t i = 0; i < 8; i++) sig_put_le32(out + i * 4, t[i]);
}

typedef struct ed_pt {
	uint32_t x[8];
	uint32_t y[8];
	uint32_t z[8];
	uint32_t t[8];
} ed_pt;

static void ed_pt_zero(ed_pt *p) {
	bn_zero(p->x, 8u);
	bn_zero(p->y, 8u);
	p->y[0] = 1u;
	bn_zero(p->z, 8u);
	p->z[0] = 1u;
	bn_zero(p->t, 8u);
}

// Unified extended twisted Edwards addition (a = -1, works for doubling too).
static void ed_pt_add(ed_pt *r, const ed_pt *p, const ed_pt *q) {
	uint32_t a[8], b[8], c[8], d[8], e[8], f[8], g[8], h[8], tmp[8];
	ed_fe_sub(tmp, p->y, p->x);
	ed_fe_sub(a, q->y, q->x);
	ed_fe_mul(a, tmp, a); // A = (Y1 - X1)*(Y2 - X2)

	ed_fe_add(tmp, p->y, p->x);
	ed_fe_add(b, q->y, q->x);
	ed_fe_mul(b, tmp, b); // B = (Y1 + X1)*(Y2 + X2)

	ed_fe_mul(tmp, p->t, q->t);
	ed_fe_mul(c, tmp, ed_d);
	ed_fe_add(c, c, c); // C = 2*d*T1*T2

	ed_fe_mul(d, p->z, q->z);
	ed_fe_add(d, d, d); // D = 2*Z1*Z2

	ed_fe_sub(e, b, a);
	ed_fe_sub(f, d, c);
	ed_fe_add(g, d, c);
	ed_fe_add(h, b, a);

	ed_fe_mul(r->x, e, f);
	ed_fe_mul(r->y, g, h);
	ed_fe_mul(r->t, e, h);
	ed_fe_mul(r->z, f, g);
}

static int ed_pt_decode(ed_pt *out, const uint8_t enc[32]) {
	uint32_t y[8];
	for (size_t i = 0; i < 8; i++) y[i] = sig_le32(enc + i * 4);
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
	ed_fe_pow(x, uv7, ed_p_minus_5_div_8);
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

static void ed_pt_encode(uint8_t out[32], const ed_pt *p) {
	uint32_t zi[8], x[8], y[8];
	ed_fe_inv(zi, p->z);
	ed_fe_mul(x, p->x, zi);
	ed_fe_mul(y, p->y, zi);
	ed_fe_to_bytes(out, y);
	out[31] |= (uint8_t)((x[0] & 1u) << 7);
}

static void ed_scalar_mul(ed_pt *r, const uint32_t s[8], const ed_pt *p) {
	ed_pt acc;
	ed_pt_zero(&acc);
	for (int i = 255; i >= 0; i--) {
		ed_pt_add(&acc, &acc, &acc);
		if ((s[(size_t)i / 32u] >> ((size_t)i % 32u)) & 1u) ed_pt_add(&acc, &acc, p);
	}
	*r = acc;
}

// Exact schoolbook 512-bit mod L reduction (L = 2^252 + ...).
static void ed_reduce_scalar(uint32_t out[8], const uint8_t h[64]) {
	uint32_t t[16];
	for (size_t i = 0; i < 16; i++) t[i] = sig_le32(h + i * 4);
	// Subtract shifted copies of L from bit 259 down to 0.
	for (int shift = 259; shift >= 0; shift--) {
		size_t wshift = (size_t)shift / 32u;
		unsigned bshift = (unsigned)shift % 32u;
		uint32_t sL[16] = {0};
		for (size_t i = 0; i < 8; i++) {
			uint32_t lo = ed_L[i] << bshift;
			sL[i + wshift] |= lo;
			if (bshift != 0 && i + wshift + 1u < 16u) sL[i + wshift + 1u] |= ed_L[i] >> (32u - bshift);
		}
		// Only skip when shifted L exceeds 512 bits (shift 259 has top bit 252+259=511).
		uint32_t diff[16];
		uint64_t borrow = 0;
		for (size_t i = 0; i < 16; i++) {
			uint64_t d = (uint64_t)t[i] - (uint64_t)sL[i] - borrow;
			diff[i] = (uint32_t)d;
			borrow = (d >> 63) & 1u;
		}
		uint32_t mask = 0u - (uint32_t)(borrow ^ 1u);
		for (size_t i = 0; i < 16; i++) t[i] = (diff[i] & mask) | (t[i] & ~mask);
	}
	bn_copy(out, t, 8u);
}

int hw_sig_verify_ed25519(const hw_sig_pubkey *pk, const uint8_t *msg, size_t msg_len, const uint8_t *sig,
                          size_t sig_len) {
	if (!pk || !pk->key || !sig || (msg_len > 0 && !msg)) return HW_SIG_ERR_INVALID;
	if (pk->key_type != HW_SIG_KEY_ED25519 || pk->key_len != 32u) return HW_SIG_ERR_INVALID;
	if (sig_len != 64u) return HW_SIG_ERR_BAD_SIG;

	uint32_t s[8];
	for (size_t i = 0; i < 8; i++) s[i] = sig_le32(sig + 32u + i * 4);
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

	ed_pt sB, kA, rhs;
	ed_scalar_mul(&sB, s, &B);
	ed_scalar_mul(&kA, k, &A);
	ed_pt_add(&rhs, &R, &kA);

	uint8_t enc_lhs[32], enc_rhs[32];
	ed_pt_encode(enc_lhs, &sB);
	ed_pt_encode(enc_rhs, &rhs);
	return sig_ct_eq(enc_lhs, enc_rhs, 32u) ? HW_SIG_OK : HW_SIG_ERR_BAD_SIG;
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
