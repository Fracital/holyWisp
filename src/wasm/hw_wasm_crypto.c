/*
 * hw_wasm_crypto.c - freestanding SIMD128 crypto & TLS 1.3 record-layer helpers for
 * holywisp-client.wasm:
 *   - 4-way i32x4 SIMD128 RFC 8439 ChaCha20 (256 B/iter, byte-shuffle rotl16/rotl8, 4x4 transpose)
 *   - Constant-time RFC 8439 Poly1305 & ChaCha20-Poly1305 AEAD
 *   - Constant-time SIMD128 8-block bitsliced AES-128 & Karatsuba GHASH (AES-128-GCM)
 *   - SIMD128 SHA-256, HMAC-SHA256, HKDF-Extract, TLS 1.3 HKDF-Expand-Label
 *   - TLS 1.3 record-layer seal/open helpers for both ChaCha20-Poly1305 and AES-128-GCM
 *
 * Matches UltravioletDeluxe chacha20_simd.wat ABI. Zero host imports.
 */
#include "hw_wasm_mem.h"

#include <wasm_simd128.h>

// ===========================================================================
// 1. ChaCha20 (4-way i32x4 SIMD128, 256 bytes/iter)
// ===========================================================================

static inline v128_t chacha_rotl16(v128_t x) {
	return wasm_i8x16_shuffle(x, x, 2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
}

static inline v128_t chacha_rotl8(v128_t x) {
	return wasm_i8x16_shuffle(x, x, 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14);
}

static inline v128_t chacha_rotl12(v128_t x) {
	return wasm_v128_or(wasm_i32x4_shl(x, 12), wasm_u32x4_shr(x, 20));
}

static inline v128_t chacha_rotl7(v128_t x) {
	return wasm_v128_or(wasm_i32x4_shl(x, 7), wasm_u32x4_shr(x, 25));
}

#define QR_V128(a, b, c, d)                \
	do {                                   \
		(a) = wasm_i32x4_add((a), (b));    \
		(d) = chacha_rotl16(wasm_v128_xor((d), (a))); \
		(c) = wasm_i32x4_add((c), (d));    \
		(b) = chacha_rotl12(wasm_v128_xor((b), (c))); \
		(a) = wasm_i32x4_add((a), (b));    \
		(d) = chacha_rotl8(wasm_v128_xor((d), (a)));  \
		(c) = wasm_i32x4_add((c), (d));    \
		(b) = chacha_rotl7(wasm_v128_xor((b), (c)));  \
	} while (0)

#define QR_SCALAR(a, b, c, d)                 \
	do {                                      \
		(a) += (b);                           \
		(d) = hw_wasm_rotl32((d) ^ (a), 16);  \
		(c) += (d);                           \
		(b) = hw_wasm_rotl32((b) ^ (c), 12);  \
		(a) += (b);                           \
		(d) = hw_wasm_rotl32((d) ^ (a), 8);   \
		(c) += (d);                           \
		(b) = hw_wasm_rotl32((b) ^ (c), 7);   \
	} while (0)

static inline void chacha_transpose_xor4(v128_t r0, v128_t r1, v128_t r2, v128_t r3, const uint8_t *in, uint8_t *out,
                                         uint32_t col_off) {
	v128_t t0 = wasm_i32x4_shuffle(r0, r1, 0, 4, 1, 5);
	v128_t t1 = wasm_i32x4_shuffle(r0, r1, 2, 6, 3, 7);
	v128_t t2 = wasm_i32x4_shuffle(r2, r3, 0, 4, 1, 5);
	v128_t t3 = wasm_i32x4_shuffle(r2, r3, 2, 6, 3, 7);

	v128_t b0 = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
	v128_t b1 = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
	v128_t b2 = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
	v128_t b3 = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);

	wasm_v128_store(out + col_off + 0, wasm_v128_xor(wasm_v128_load(in + col_off + 0), b0));
	wasm_v128_store(out + col_off + 64, wasm_v128_xor(wasm_v128_load(in + col_off + 64), b1));
	wasm_v128_store(out + col_off + 128, wasm_v128_xor(wasm_v128_load(in + col_off + 128), b2));
	wasm_v128_store(out + col_off + 192, wasm_v128_xor(wasm_v128_load(in + col_off + 192), b3));
}

static void chacha20_core_block(const uint32_t s[16], uint8_t out[64]) {
	uint32_t x0 = s[0], x1 = s[1], x2 = s[2], x3 = s[3];
	uint32_t x4 = s[4], x5 = s[5], x6 = s[6], x7 = s[7];
	uint32_t x8 = s[8], x9 = s[9], x10 = s[10], x11 = s[11];
	uint32_t x12 = s[12], x13 = s[13], x14 = s[14], x15 = s[15];
	for (int i = 0; i < 10; i++) {
		QR_SCALAR(x0, x4, x8, x12);
		QR_SCALAR(x1, x5, x9, x13);
		QR_SCALAR(x2, x6, x10, x14);
		QR_SCALAR(x3, x7, x11, x15);
		QR_SCALAR(x0, x5, x10, x15);
		QR_SCALAR(x1, x6, x11, x12);
		QR_SCALAR(x2, x7, x8, x13);
		QR_SCALAR(x3, x4, x9, x14);
	}
	hw_wasm_put_le32(out + 0, x0 + s[0]);
	hw_wasm_put_le32(out + 4, x1 + s[1]);
	hw_wasm_put_le32(out + 8, x2 + s[2]);
	hw_wasm_put_le32(out + 12, x3 + s[3]);
	hw_wasm_put_le32(out + 16, x4 + s[4]);
	hw_wasm_put_le32(out + 20, x5 + s[5]);
	hw_wasm_put_le32(out + 24, x6 + s[6]);
	hw_wasm_put_le32(out + 28, x7 + s[7]);
	hw_wasm_put_le32(out + 32, x8 + s[8]);
	hw_wasm_put_le32(out + 36, x9 + s[9]);
	hw_wasm_put_le32(out + 40, x10 + s[10]);
	hw_wasm_put_le32(out + 44, x11 + s[11]);
	hw_wasm_put_le32(out + 48, x12 + s[12]);
	hw_wasm_put_le32(out + 52, x13 + s[13]);
	hw_wasm_put_le32(out + 56, x14 + s[14]);
	hw_wasm_put_le32(out + 60, x15 + s[15]);
}

static void chacha20_init_state(uint32_t s[16], const uint8_t key[32], uint32_t counter, const uint8_t nonce[12]) {
	s[0] = 0x61707865u;
	s[1] = 0x3320646eu;
	s[2] = 0x79622d32u;
	s[3] = 0x6b206574u;
	for (int i = 0; i < 8; i++) s[4 + i] = hw_wasm_le32(key + i * 4);
	s[12] = counter;
	s[13] = hw_wasm_le32(nonce);
	s[14] = hw_wasm_le32(nonce + 4);
	s[15] = hw_wasm_le32(nonce + 8);
}

static int chacha20_xor_raw(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t *in,
                            uint32_t len, uint8_t *out) {
	if (len == 0) return 0;
	if (((len - 1u) >> 6) > (0xffffffffu - counter)) return -1;
	if (out != in && out < in + len && in < out + len) {
		__builtin_memmove(out, in, len);
		in = out;
	}
	uint32_t s[16];
	chacha20_init_state(s, key, counter, nonce);
	v128_t c_inc = wasm_i32x4_make(0, 1, 2, 3);
	uint32_t pos = 0;
	while (len - pos >= 256u) {
		v128_t vx0 = wasm_i32x4_splat((int32_t)s[0]);
		v128_t vx1 = wasm_i32x4_splat((int32_t)s[1]);
		v128_t vx2 = wasm_i32x4_splat((int32_t)s[2]);
		v128_t vx3 = wasm_i32x4_splat((int32_t)s[3]);
		v128_t vx4 = wasm_i32x4_splat((int32_t)s[4]);
		v128_t vx5 = wasm_i32x4_splat((int32_t)s[5]);
		v128_t vx6 = wasm_i32x4_splat((int32_t)s[6]);
		v128_t vx7 = wasm_i32x4_splat((int32_t)s[7]);
		v128_t vx8 = wasm_i32x4_splat((int32_t)s[8]);
		v128_t vx9 = wasm_i32x4_splat((int32_t)s[9]);
		v128_t vx10 = wasm_i32x4_splat((int32_t)s[10]);
		v128_t vx11 = wasm_i32x4_splat((int32_t)s[11]);
		v128_t vc12 = wasm_i32x4_add(wasm_i32x4_splat((int32_t)s[12]), c_inc);
		v128_t vx12 = vc12;
		v128_t vx13 = wasm_i32x4_splat((int32_t)s[13]);
		v128_t vx14 = wasm_i32x4_splat((int32_t)s[14]);
		v128_t vx15 = wasm_i32x4_splat((int32_t)s[15]);
		for (int i = 0; i < 10; i++) {
			QR_V128(vx0, vx4, vx8, vx12);
			QR_V128(vx1, vx5, vx9, vx13);
			QR_V128(vx2, vx6, vx10, vx14);
			QR_V128(vx3, vx7, vx11, vx15);
			QR_V128(vx0, vx5, vx10, vx15);
			QR_V128(vx1, vx6, vx11, vx12);
			QR_V128(vx2, vx7, vx8, vx13);
			QR_V128(vx3, vx4, vx9, vx14);
		}
		vx0 = wasm_i32x4_add(vx0, wasm_i32x4_splat((int32_t)s[0]));
		vx1 = wasm_i32x4_add(vx1, wasm_i32x4_splat((int32_t)s[1]));
		vx2 = wasm_i32x4_add(vx2, wasm_i32x4_splat((int32_t)s[2]));
		vx3 = wasm_i32x4_add(vx3, wasm_i32x4_splat((int32_t)s[3]));
		chacha_transpose_xor4(vx0, vx1, vx2, vx3, in + pos, out + pos, 0);
		vx4 = wasm_i32x4_add(vx4, wasm_i32x4_splat((int32_t)s[4]));
		vx5 = wasm_i32x4_add(vx5, wasm_i32x4_splat((int32_t)s[5]));
		vx6 = wasm_i32x4_add(vx6, wasm_i32x4_splat((int32_t)s[6]));
		vx7 = wasm_i32x4_add(vx7, wasm_i32x4_splat((int32_t)s[7]));
		chacha_transpose_xor4(vx4, vx5, vx6, vx7, in + pos, out + pos, 16);
		vx8 = wasm_i32x4_add(vx8, wasm_i32x4_splat((int32_t)s[8]));
		vx9 = wasm_i32x4_add(vx9, wasm_i32x4_splat((int32_t)s[9]));
		vx10 = wasm_i32x4_add(vx10, wasm_i32x4_splat((int32_t)s[10]));
		vx11 = wasm_i32x4_add(vx11, wasm_i32x4_splat((int32_t)s[11]));
		chacha_transpose_xor4(vx8, vx9, vx10, vx11, in + pos, out + pos, 32);
		vx12 = wasm_i32x4_add(vx12, vc12);
		vx13 = wasm_i32x4_add(vx13, wasm_i32x4_splat((int32_t)s[13]));
		vx14 = wasm_i32x4_add(vx14, wasm_i32x4_splat((int32_t)s[14]));
		vx15 = wasm_i32x4_add(vx15, wasm_i32x4_splat((int32_t)s[15]));
		chacha_transpose_xor4(vx12, vx13, vx14, vx15, in + pos, out + pos, 48);
		s[12] += 4u;
		pos += 256u;
	}
	uint8_t ks[64];
	while (pos < len) {
		chacha20_core_block(s, ks);
		uint32_t n = len - pos;
		if (n > 64u) n = 64u;
		uint32_t i = 0;
		for (; i + 16u <= n; i += 16u) {
			wasm_v128_store(out + pos + i, wasm_v128_xor(wasm_v128_load(in + pos + i), wasm_v128_load(ks + i)));
		}
		for (; i < n; i++) out[pos + i] = (uint8_t)(in[pos + i] ^ ks[i]);
		s[12]++;
		pos += n;
	}
	return 0;
}

HW_WASM_EXPORT("chacha20_block")
int32_t chacha20_block(uint32_t key_ptr, uint32_t counter, uint32_t nonce_ptr, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_ensure_range(out_ptr, 64u)) {
		return -1;
	}
	uint32_t s[16];
	chacha20_init_state(s, (const uint8_t *)(uintptr_t)key_ptr, counter, (const uint8_t *)(uintptr_t)nonce_ptr);
	chacha20_core_block(s, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("chacha20_xor")
int32_t chacha20_xor(uint32_t key_ptr, uint32_t counter, uint32_t nonce_ptr, uint32_t in_ptr, uint32_t in_len,
                     uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(in_ptr, in_len) ||
	    !hw_wasm_ensure_range(out_ptr, in_len)) {
		return -1;
	}
	return chacha20_xor_raw((const uint8_t *)(uintptr_t)key_ptr, counter, (const uint8_t *)(uintptr_t)nonce_ptr,
	                        (const uint8_t *)(uintptr_t)in_ptr, in_len, (uint8_t *)(uintptr_t)out_ptr);
}

// ===========================================================================
// 2. Poly1305 (RFC 8439, constant-time radix 2^26) & ChaCha20-Poly1305 AEAD
// ===========================================================================

typedef struct {
	uint32_t r[5];
	uint32_t h[5];
	uint32_t pad[4];
	uint8_t buf[16];
	size_t left;
} poly1305_ctx;

static void poly1305_init(poly1305_ctx *st, const uint8_t key[32]) {
	uint32_t r0 = hw_wasm_le32(key) & 0x3ffffffu;
	uint32_t r1 = (hw_wasm_le32(key + 3) >> 2) & 0x3ffff03u;
	uint32_t r2 = (hw_wasm_le32(key + 6) >> 4) & 0x3ffc0ffu;
	uint32_t r3 = (hw_wasm_le32(key + 9) >> 6) & 0x3f03fffu;
	uint32_t r4 = (hw_wasm_le32(key + 12) >> 8) & 0x00fffffu;
	st->r[0] = r0;
	st->r[1] = r1;
	st->r[2] = r2;
	st->r[3] = r3;
	st->r[4] = r4;
	st->h[0] = st->h[1] = st->h[2] = st->h[3] = st->h[4] = 0;
	for (int i = 0; i < 4; i++) st->pad[i] = hw_wasm_le32(key + 16 + i * 4);
	st->left = 0;
}

static void poly1305_block(poly1305_ctx *st, const uint8_t m[16], int final) {
	uint32_t hibit = final ? 0u : (1u << 24);
	uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
	uint32_t s1 = r1 * 5u, s2 = r2 * 5u, s3 = r3 * 5u, s4 = r4 * 5u;
	uint32_t h0 = st->h[0] + (hw_wasm_le32(m) & 0x3ffffffu);
	uint32_t h1 = st->h[1] + ((hw_wasm_le32(m + 3) >> 2) & 0x3ffffffu);
	uint32_t h2 = st->h[2] + ((hw_wasm_le32(m + 6) >> 4) & 0x3ffffffu);
	uint32_t h3 = st->h[3] + ((hw_wasm_le32(m + 9) >> 6) & 0x3ffffffu);
	uint32_t h4 = st->h[4] + (hw_wasm_le32(m + 12) >> 8) + hibit;
	uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
	uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
	uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
	uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
	uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
	uint32_t c;
	c = (uint32_t)(d0 >> 26);
	h0 = (uint32_t)d0 & 0x3ffffffu;
	d1 += c;
	c = (uint32_t)(d1 >> 26);
	h1 = (uint32_t)d1 & 0x3ffffffu;
	d2 += c;
	c = (uint32_t)(d2 >> 26);
	h2 = (uint32_t)d2 & 0x3ffffffu;
	d3 += c;
	c = (uint32_t)(d3 >> 26);
	h3 = (uint32_t)d3 & 0x3ffffffu;
	d4 += c;
	c = (uint32_t)(d4 >> 26);
	h4 = (uint32_t)d4 & 0x3ffffffu;
	h0 += c * 5u;
	c = h0 >> 26;
	h0 &= 0x3ffffffu;
	h1 += c;
	st->h[0] = h0;
	st->h[1] = h1;
	st->h[2] = h2;
	st->h[3] = h3;
	st->h[4] = h4;
}

static void poly1305_fe_mul(uint32_t out[5], const uint32_t a[5], const uint32_t b[5]) {
	uint32_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4];
	uint32_t s1 = b1 * 5u, s2 = b2 * 5u, s3 = b3 * 5u, s4 = b4 * 5u;
	uint64_t d0 = (uint64_t)a[0] * b0 + (uint64_t)a[1] * s4 + (uint64_t)a[2] * s3 + (uint64_t)a[3] * s2 +
	              (uint64_t)a[4] * s1;
	uint64_t d1 = (uint64_t)a[0] * b1 + (uint64_t)a[1] * b0 + (uint64_t)a[2] * s4 + (uint64_t)a[3] * s3 +
	              (uint64_t)a[4] * s2;
	uint64_t d2 = (uint64_t)a[0] * b2 + (uint64_t)a[1] * b1 + (uint64_t)a[2] * b0 + (uint64_t)a[3] * s4 +
	              (uint64_t)a[4] * s3;
	uint64_t d3 = (uint64_t)a[0] * b3 + (uint64_t)a[1] * b2 + (uint64_t)a[2] * b1 + (uint64_t)a[3] * b0 +
	              (uint64_t)a[4] * s4;
	uint64_t d4 = (uint64_t)a[0] * b4 + (uint64_t)a[1] * b3 + (uint64_t)a[2] * b2 + (uint64_t)a[3] * b1 +
	              (uint64_t)a[4] * b0;
	uint32_t c;
	c = (uint32_t)(d0 >> 26);
	out[0] = (uint32_t)d0 & 0x3ffffffu;
	d1 += c;
	c = (uint32_t)(d1 >> 26);
	out[1] = (uint32_t)d1 & 0x3ffffffu;
	d2 += c;
	c = (uint32_t)(d2 >> 26);
	out[2] = (uint32_t)d2 & 0x3ffffffu;
	d3 += c;
	c = (uint32_t)(d3 >> 26);
	out[3] = (uint32_t)d3 & 0x3ffffffu;
	d4 += c;
	c = (uint32_t)(d4 >> 26);
	out[4] = (uint32_t)d4 & 0x3ffffffu;
	out[0] += c * 5u;
	c = out[0] >> 26;
	out[0] &= 0x3ffffffu;
	out[1] += c;
	c = out[1] >> 26;
	out[1] &= 0x3ffffffu;
	out[2] += c;
}

typedef struct {
	v128_t R[5]; // lanes: [r4, r3, r2, r1]
	v128_t S[4]; // lanes: [5*r4, 5*r3, 5*r2, 5*r1] for limbs 1..4
} poly1305_x4_keys;

static inline void poly1305_x4_prep(const uint32_t r[5], poly1305_x4_keys *k) {
	uint32_t r2[5], r3[5], r4[5];
	poly1305_fe_mul(r2, r, r);
	poly1305_fe_mul(r3, r2, r);
	poly1305_fe_mul(r4, r2, r2);
	for (int i = 0; i < 5; i++) {
		k->R[i] = wasm_i32x4_make((int32_t)r4[i], (int32_t)r3[i], (int32_t)r2[i], (int32_t)r[i]);
	}
	for (int i = 1; i < 5; i++) {
		k->S[i - 1] = wasm_i32x4_make((int32_t)(r4[i] * 5u), (int32_t)(r3[i] * 5u), (int32_t)(r2[i] * 5u),
		                              (int32_t)(r[i] * 5u));
	}
}

static inline uint64_t poly1305_hsum_u64x2(v128_t v) {
	return (uint64_t)wasm_i64x2_extract_lane(v, 0) + (uint64_t)wasm_i64x2_extract_lane(v, 1);
}

static inline v128_t poly1305_dot2(v128_t a, v128_t b, v128_t acc) {
	acc = wasm_i64x2_add(acc, wasm_u64x2_extmul_low_u32x4(a, b));
	return wasm_i64x2_add(acc, wasm_u64x2_extmul_high_u32x4(a, b));
}

// Absorbs 4 consecutive 16-byte blocks (c0..c3) in parallel using r^4, r^3, r^2, r^1.
static __attribute__((noinline)) void poly1305_x4_absorb(uint32_t h[5], const poly1305_x4_keys *k, v128_t c0, v128_t c1,
                                                         v128_t c2, v128_t c3) {
	v128_t t0 = wasm_i32x4_shuffle(c0, c1, 0, 4, 1, 5);
	v128_t t1 = wasm_i32x4_shuffle(c0, c1, 2, 6, 3, 7);
	v128_t t2 = wasm_i32x4_shuffle(c2, c3, 0, 4, 1, 5);
	v128_t t3 = wasm_i32x4_shuffle(c2, c3, 2, 6, 3, 7);
	v128_t W0 = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
	v128_t W1 = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
	v128_t W2 = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
	v128_t W3 = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);

	v128_t mask26 = wasm_i32x4_splat(0x3ffffff);
	v128_t hibit = wasm_i32x4_splat(1 << 24);
	v128_t L0 = wasm_v128_and(W0, mask26);
	v128_t L1 = wasm_v128_and(wasm_v128_or(wasm_u32x4_shr(W0, 26), wasm_i32x4_shl(W1, 6)), mask26);
	v128_t L2 = wasm_v128_and(wasm_v128_or(wasm_u32x4_shr(W1, 20), wasm_i32x4_shl(W2, 12)), mask26);
	v128_t L3 = wasm_v128_and(wasm_v128_or(wasm_u32x4_shr(W2, 14), wasm_i32x4_shl(W3, 18)), mask26);
	v128_t L4 = wasm_v128_or(wasm_u32x4_shr(W3, 8), hibit);

	L0 = wasm_i32x4_replace_lane(L0, 0, wasm_i32x4_extract_lane(L0, 0) + (int32_t)h[0]);
	L1 = wasm_i32x4_replace_lane(L1, 0, wasm_i32x4_extract_lane(L1, 0) + (int32_t)h[1]);
	L2 = wasm_i32x4_replace_lane(L2, 0, wasm_i32x4_extract_lane(L2, 0) + (int32_t)h[2]);
	L3 = wasm_i32x4_replace_lane(L3, 0, wasm_i32x4_extract_lane(L3, 0) + (int32_t)h[3]);
	L4 = wasm_i32x4_replace_lane(L4, 0, wasm_i32x4_extract_lane(L4, 0) + (int32_t)h[4]);

	v128_t z = wasm_i64x2_splat(0);
	v128_t vd0 = poly1305_dot2(L4, k->S[0],
	                           poly1305_dot2(L3, k->S[1],
	                                         poly1305_dot2(L2, k->S[2],
	                                                       poly1305_dot2(L1, k->S[3], poly1305_dot2(L0, k->R[0], z)))));
	v128_t vd1 = poly1305_dot2(L4, k->S[1],
	                           poly1305_dot2(L3, k->S[2],
	                                         poly1305_dot2(L2, k->S[3],
	                                                       poly1305_dot2(L1, k->R[0], poly1305_dot2(L0, k->R[1], z)))));
	v128_t vd2 = poly1305_dot2(L4, k->S[2],
	                           poly1305_dot2(L3, k->S[3],
	                                         poly1305_dot2(L2, k->R[0],
	                                                       poly1305_dot2(L1, k->R[1], poly1305_dot2(L0, k->R[2], z)))));
	v128_t vd3 = poly1305_dot2(L4, k->S[3],
	                           poly1305_dot2(L3, k->R[0],
	                                         poly1305_dot2(L2, k->R[1],
	                                                       poly1305_dot2(L1, k->R[2], poly1305_dot2(L0, k->R[3], z)))));
	v128_t vd4 = poly1305_dot2(L4, k->R[0],
	                           poly1305_dot2(L3, k->R[1],
	                                         poly1305_dot2(L2, k->R[2],
	                                                       poly1305_dot2(L1, k->R[3], poly1305_dot2(L0, k->R[4], z)))));

	uint64_t d0 = poly1305_hsum_u64x2(vd0);
	uint64_t d1 = poly1305_hsum_u64x2(vd1);
	uint64_t d2 = poly1305_hsum_u64x2(vd2);
	uint64_t d3 = poly1305_hsum_u64x2(vd3);
	uint64_t d4 = poly1305_hsum_u64x2(vd4);

	uint32_t c;
	c = (uint32_t)(d0 >> 26);
	h[0] = (uint32_t)d0 & 0x3ffffffu;
	d1 += c;
	c = (uint32_t)(d1 >> 26);
	h[1] = (uint32_t)d1 & 0x3ffffffu;
	d2 += c;
	c = (uint32_t)(d2 >> 26);
	h[2] = (uint32_t)d2 & 0x3ffffffu;
	d3 += c;
	c = (uint32_t)(d3 >> 26);
	h[3] = (uint32_t)d3 & 0x3ffffffu;
	d4 += c;
	c = (uint32_t)(d4 >> 26);
	h[4] = (uint32_t)d4 & 0x3ffffffu;
	h[0] += c * 5u;
	c = h[0] >> 26;
	h[0] &= 0x3ffffffu;
	h[1] += c;
	c = h[1] >> 26;
	h[1] &= 0x3ffffffu;
	h[2] += c;
}

static void poly1305_update_fast(poly1305_ctx *st, const poly1305_x4_keys *pk, const uint8_t *m, size_t len) {
	if (st->left) {
		size_t want = 16u - st->left;
		if (want > len) want = len;
		__builtin_memcpy(st->buf + st->left, m, want);
		st->left += want;
		m += want;
		len -= want;
		if (st->left == 16u) {
			poly1305_block(st, st->buf, 0);
			st->left = 0;
		}
	}
	if (len >= 64u) {
		while (len >= 64u) {
			poly1305_x4_absorb(st->h, pk, wasm_v128_load(m), wasm_v128_load(m + 16), wasm_v128_load(m + 32),
			                   wasm_v128_load(m + 48));
			m += 64;
			len -= 64;
		}
	}
	while (len >= 16u) {
		poly1305_block(st, m, 0);
		m += 16;
		len -= 16;
	}
	if (len) {
		__builtin_memcpy(st->buf, m, len);
		st->left = len;
	}
}

static void poly1305_update(poly1305_ctx *st, const uint8_t *m, size_t len) {
	if (st->left) {
		size_t want = 16u - st->left;
		if (want > len) want = len;
		__builtin_memcpy(st->buf + st->left, m, want);
		st->left += want;
		m += want;
		len -= want;
		if (st->left == 16u) {
			poly1305_block(st, st->buf, 0);
			st->left = 0;
		}
	}
	if (len >= 256u) {
		poly1305_x4_keys pk;
		poly1305_x4_prep(st->r, &pk);
		while (len >= 64u) {
			poly1305_x4_absorb(st->h, &pk, wasm_v128_load(m), wasm_v128_load(m + 16), wasm_v128_load(m + 32),
			                   wasm_v128_load(m + 48));
			m += 64;
			len -= 64;
		}
	}
	while (len >= 16u) {
		poly1305_block(st, m, 0);
		m += 16;
		len -= 16;
	}
	if (len) {
		__builtin_memcpy(st->buf, m, len);
		st->left = len;
	}
}

static void poly1305_pad16(poly1305_ctx *st, size_t len) {
	static const uint8_t zero[16] = {0};
	size_t rem = len & 15u;
	if (rem) poly1305_update(st, zero, 16u - rem);
}

static void poly1305_finish(poly1305_ctx *st, uint8_t tag[16]) {
	if (st->left) {
		st->buf[st->left++] = 1;
		while (st->left < 16u) st->buf[st->left++] = 0;
		poly1305_block(st, st->buf, 1);
	}
	uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
	uint32_t c = h1 >> 26;
	h1 &= 0x3ffffffu;
	h2 += c;
	c = h2 >> 26;
	h2 &= 0x3ffffffu;
	h3 += c;
	c = h3 >> 26;
	h3 &= 0x3ffffffu;
	h4 += c;
	c = h4 >> 26;
	h4 &= 0x3ffffffu;
	h0 += c * 5u;
	c = h0 >> 26;
	h0 &= 0x3ffffffu;
	h1 += c;

	uint32_t g0 = h0 + 5u;
	c = g0 >> 26;
	g0 &= 0x3ffffffu;
	uint32_t g1 = h1 + c;
	c = g1 >> 26;
	g1 &= 0x3ffffffu;
	uint32_t g2 = h2 + c;
	c = g2 >> 26;
	g2 &= 0x3ffffffu;
	uint32_t g3 = h3 + c;
	c = g3 >> 26;
	g3 &= 0x3ffffffu;
	uint32_t g4 = h4 + c - (1u << 26);

	uint32_t mask = (g4 >> 31) - 1u;
	g0 &= mask;
	g1 &= mask;
	g2 &= mask;
	g3 &= mask;
	g4 &= mask;
	mask = ~mask;
	h0 = (h0 & mask) | g0;
	h1 = (h1 & mask) | g1;
	h2 = (h2 & mask) | g2;
	h3 = (h3 & mask) | g3;
	h4 = (h4 & mask) | g4;

	h0 = h0 | (h1 << 26);
	h1 = (h1 >> 6) | (h2 << 20);
	h2 = (h2 >> 12) | (h3 << 14);
	h3 = (h3 >> 18) | (h4 << 8);

	uint64_t f;
	f = (uint64_t)h0 + st->pad[0];
	h0 = (uint32_t)f;
	f = (uint64_t)h1 + st->pad[1] + (f >> 32);
	h1 = (uint32_t)f;
	f = (uint64_t)h2 + st->pad[2] + (f >> 32);
	h2 = (uint32_t)f;
	f = (uint64_t)h3 + st->pad[3] + (f >> 32);
	h3 = (uint32_t)f;
	hw_wasm_put_le32(tag, h0);
	hw_wasm_put_le32(tag + 4, h1);
	hw_wasm_put_le32(tag + 8, h2);
	hw_wasm_put_le32(tag + 12, h3);
}

static inline int hw_ranges_overlap(const uint8_t *a, uint32_t alen, const uint8_t *b, uint32_t blen) {
	if (alen == 0u || blen == 0u) return 0;
	uintptr_t a0 = (uintptr_t)a, b0 = (uintptr_t)b;
	return a0 < b0 + blen && b0 < a0 + alen;
}

// Single-pass fused 4-block SIMD128 ChaCha20 + 4-way SIMD128 Poly1305.
// Caller ensures `out` is either disjoint from `in` or exact in-place (`out == in`),
// and does not overlap `key`, `nonce`, or `aad` (for `open`, `expected_tag` is copied first).
static int chacha20_poly1305_fused(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, uint32_t aad_len,
                                   const uint8_t *in, uint32_t len, uint8_t *out, int is_open, uint8_t tag_out[16]) {
	if (len > 0 && (((len - 1u) >> 6) > (0xffffffffu - 1u))) return -1;
	uint32_t s[16];
	uint8_t otk[64];
	chacha20_init_state(s, key, 0u, nonce);
	chacha20_core_block(s, otk);
	poly1305_ctx st;
	poly1305_init(&st, otk);
	poly1305_x4_keys pk;
	poly1305_x4_prep(st.r, &pk);
	poly1305_update_fast(&st, &pk, aad, aad_len);
	poly1305_pad16(&st, aad_len);

	s[12] = 1u;
	v128_t c_inc = wasm_i32x4_make(0, 1, 2, 3);
	v128_t s0 = wasm_i32x4_splat((int32_t)s[0]);
	v128_t s1 = wasm_i32x4_splat((int32_t)s[1]);
	v128_t s2 = wasm_i32x4_splat((int32_t)s[2]);
	v128_t s3 = wasm_i32x4_splat((int32_t)s[3]);
	v128_t s4 = wasm_i32x4_splat((int32_t)s[4]);
	v128_t s5 = wasm_i32x4_splat((int32_t)s[5]);
	v128_t s6 = wasm_i32x4_splat((int32_t)s[6]);
	v128_t s7 = wasm_i32x4_splat((int32_t)s[7]);
	v128_t s8 = wasm_i32x4_splat((int32_t)s[8]);
	v128_t s9 = wasm_i32x4_splat((int32_t)s[9]);
	v128_t s10 = wasm_i32x4_splat((int32_t)s[10]);
	v128_t s11 = wasm_i32x4_splat((int32_t)s[11]);
	v128_t s13 = wasm_i32x4_splat((int32_t)s[13]);
	v128_t s14 = wasm_i32x4_splat((int32_t)s[14]);
	v128_t s15 = wasm_i32x4_splat((int32_t)s[15]);

	uint32_t pos = 0;
	while (len - pos >= 256u) {
		v128_t vx0 = s0, vx1 = s1, vx2 = s2, vx3 = s3;
		v128_t vx4 = s4, vx5 = s5, vx6 = s6, vx7 = s7;
		v128_t vx8 = s8, vx9 = s9, vx10 = s10, vx11 = s11;
		v128_t vc12 = wasm_i32x4_add(wasm_i32x4_splat((int32_t)s[12]), c_inc);
		v128_t vx12 = vc12;
		v128_t vx13 = s13, vx14 = s14, vx15 = s15;
		for (int i = 0; i < 10; i++) {
			QR_V128(vx0, vx4, vx8, vx12);
			QR_V128(vx1, vx5, vx9, vx13);
			QR_V128(vx2, vx6, vx10, vx14);
			QR_V128(vx3, vx7, vx11, vx15);
			QR_V128(vx0, vx5, vx10, vx15);
			QR_V128(vx1, vx6, vx11, vx12);
			QR_V128(vx2, vx7, vx8, vx13);
			QR_V128(vx3, vx4, vx9, vx14);
		}
		if (is_open) {
			// Authenticate the ciphertext blocks in registers BEFORE storing plaintext.
			for (int j = 0; j < 4; j++) {
				const uint8_t *cp = in + pos + (uint32_t)j * 64u;
				poly1305_x4_absorb(st.h, &pk, wasm_v128_load(cp + 0), wasm_v128_load(cp + 16), wasm_v128_load(cp + 32),
				                   wasm_v128_load(cp + 48));
			}

			vx0 = wasm_i32x4_add(vx0, s0);
			vx1 = wasm_i32x4_add(vx1, s1);
			vx2 = wasm_i32x4_add(vx2, s2);
			vx3 = wasm_i32x4_add(vx3, s3);
			chacha_transpose_xor4(vx0, vx1, vx2, vx3, in + pos, out + pos, 0);
			vx4 = wasm_i32x4_add(vx4, s4);
			vx5 = wasm_i32x4_add(vx5, s5);
			vx6 = wasm_i32x4_add(vx6, s6);
			vx7 = wasm_i32x4_add(vx7, s7);
			chacha_transpose_xor4(vx4, vx5, vx6, vx7, in + pos, out + pos, 16);
			vx8 = wasm_i32x4_add(vx8, s8);
			vx9 = wasm_i32x4_add(vx9, s9);
			vx10 = wasm_i32x4_add(vx10, s10);
			vx11 = wasm_i32x4_add(vx11, s11);
			chacha_transpose_xor4(vx8, vx9, vx10, vx11, in + pos, out + pos, 32);
			vx12 = wasm_i32x4_add(vx12, vc12);
			vx13 = wasm_i32x4_add(vx13, s13);
			vx14 = wasm_i32x4_add(vx14, s14);
			vx15 = wasm_i32x4_add(vx15, s15);
			chacha_transpose_xor4(vx12, vx13, vx14, vx15, in + pos, out + pos, 48);
		} else {
			vx0 = wasm_i32x4_add(vx0, s0);
			vx1 = wasm_i32x4_add(vx1, s1);
			vx2 = wasm_i32x4_add(vx2, s2);
			vx3 = wasm_i32x4_add(vx3, s3);
			chacha_transpose_xor4(vx0, vx1, vx2, vx3, in + pos, out + pos, 0);
			vx4 = wasm_i32x4_add(vx4, s4);
			vx5 = wasm_i32x4_add(vx5, s5);
			vx6 = wasm_i32x4_add(vx6, s6);
			vx7 = wasm_i32x4_add(vx7, s7);
			chacha_transpose_xor4(vx4, vx5, vx6, vx7, in + pos, out + pos, 16);
			vx8 = wasm_i32x4_add(vx8, s8);
			vx9 = wasm_i32x4_add(vx9, s9);
			vx10 = wasm_i32x4_add(vx10, s10);
			vx11 = wasm_i32x4_add(vx11, s11);
			chacha_transpose_xor4(vx8, vx9, vx10, vx11, in + pos, out + pos, 32);
			vx12 = wasm_i32x4_add(vx12, vc12);
			vx13 = wasm_i32x4_add(vx13, s13);
			vx14 = wasm_i32x4_add(vx14, s14);
			vx15 = wasm_i32x4_add(vx15, s15);
			chacha_transpose_xor4(vx12, vx13, vx14, vx15, in + pos, out + pos, 48);

			// Feed freshly written ciphertext (L1-hot) directly into 4-way SIMD128 Poly1305.
			for (int j = 0; j < 4; j++) {
				const uint8_t *cp = out + pos + (uint32_t)j * 64u;
				poly1305_x4_absorb(st.h, &pk, wasm_v128_load(cp + 0), wasm_v128_load(cp + 16), wasm_v128_load(cp + 32),
				                   wasm_v128_load(cp + 48));
			}
		}
		s[12] += 4u;
		pos += 256u;
	}
	uint8_t ks[64];
	while (pos < len) {
		chacha20_core_block(s, ks);
		uint32_t n = len - pos;
		if (n > 64u) n = 64u;
		if (is_open) poly1305_update_fast(&st, &pk, in + pos, n);
		uint32_t i = 0;
		for (; i + 16u <= n; i += 16u) {
			wasm_v128_store(out + pos + i, wasm_v128_xor(wasm_v128_load(in + pos + i), wasm_v128_load(ks + i)));
		}
		for (; i < n; i++) out[pos + i] = (uint8_t)(in[pos + i] ^ ks[i]);
		if (!is_open) poly1305_update_fast(&st, &pk, out + pos, n);
		s[12]++;
		pos += n;
	}
	poly1305_pad16(&st, len);
	uint8_t lens[16];
	hw_wasm_put_le32(lens, aad_len);
	hw_wasm_put_le32(lens + 4, 0);
	hw_wasm_put_le32(lens + 8, len);
	hw_wasm_put_le32(lens + 12, 0);
	poly1305_update_fast(&st, &pk, lens, 16);
	poly1305_finish(&st, tag_out);
	return 0;
}

static void chacha20_poly1305_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, uint32_t aad_len,
                                  const uint8_t *ct, uint32_t ct_len, uint8_t tag[16]) {
	uint32_t s[16];
	uint8_t otk[64];
	chacha20_init_state(s, key, 0, nonce);
	chacha20_core_block(s, otk);
	poly1305_ctx st;
	poly1305_init(&st, otk);
	poly1305_update(&st, aad, aad_len);
	poly1305_pad16(&st, aad_len);
	poly1305_update(&st, ct, ct_len);
	poly1305_pad16(&st, ct_len);
	uint8_t lens[16];
	hw_wasm_put_le32(lens, aad_len);
	hw_wasm_put_le32(lens + 4, 0);
	hw_wasm_put_le32(lens + 8, ct_len);
	hw_wasm_put_le32(lens + 12, 0);
	poly1305_update(&st, lens, 16);
	poly1305_finish(&st, tag);
}

HW_WASM_EXPORT("poly1305_mac")
int32_t poly1305_mac(uint32_t key_ptr, uint32_t msg_ptr, uint32_t msg_len, uint32_t tag_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(msg_ptr, msg_len) ||
	    !hw_wasm_ensure_range(tag_out_ptr, 16u)) {
		return -1;
	}
	poly1305_ctx st;
	poly1305_init(&st, (const uint8_t *)(uintptr_t)key_ptr);
	poly1305_update(&st, (const uint8_t *)(uintptr_t)msg_ptr, msg_len);
	poly1305_finish(&st, (uint8_t *)(uintptr_t)tag_out_ptr);
	return 0;
}

HW_WASM_EXPORT("chacha20_poly1305_seal")
int32_t chacha20_poly1305_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len,
                               uint32_t pt_ptr, uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(pt_ptr, pt_len) || !hw_wasm_ensure_range(ct_out_ptr, pt_len) ||
	    !hw_wasm_ensure_range(tag_out_ptr, 16u)) {
		return -1;
	}
	uint8_t key_buf[32], nonce_buf[12], tag_buf[16];
	__builtin_memcpy(key_buf, (const uint8_t *)(uintptr_t)key_ptr, 32u);
	__builtin_memcpy(nonce_buf, (const uint8_t *)(uintptr_t)nonce_ptr, 12u);
	const uint8_t *aad = (const uint8_t *)(uintptr_t)aad_ptr;
	const uint8_t *pt = (const uint8_t *)(uintptr_t)pt_ptr;
	uint8_t *ct = (uint8_t *)(uintptr_t)ct_out_ptr;
	if ((ct == pt || !hw_ranges_overlap(ct, pt_len, pt, pt_len)) && !hw_ranges_overlap(ct, pt_len, aad, aad_len)) {
		if (chacha20_poly1305_fused(key_buf, nonce_buf, aad, aad_len, pt, pt_len, ct, 0, tag_buf) != 0) return -1;
		__builtin_memcpy((uint8_t *)(uintptr_t)tag_out_ptr, tag_buf, 16u);
		return 0;
	}
	if (hw_ranges_overlap(ct, pt_len, aad, aad_len)) {
		uint32_t s[16];
		uint8_t otk[64];
		chacha20_init_state(s, key_buf, 0u, nonce_buf);
		chacha20_core_block(s, otk);
		poly1305_ctx st;
		poly1305_init(&st, otk);
		poly1305_update(&st, aad, aad_len);
		poly1305_pad16(&st, aad_len);
		if (chacha20_xor_raw(key_buf, 1u, nonce_buf, pt, pt_len, ct) != 0) return -1;
		poly1305_update(&st, ct, pt_len);
		poly1305_pad16(&st, pt_len);
		uint8_t lens[16];
		hw_wasm_put_le32(lens, aad_len);
		hw_wasm_put_le32(lens + 4, 0);
		hw_wasm_put_le32(lens + 8, pt_len);
		hw_wasm_put_le32(lens + 12, 0);
		poly1305_update(&st, lens, 16);
		poly1305_finish(&st, tag_buf);
		__builtin_memcpy((uint8_t *)(uintptr_t)tag_out_ptr, tag_buf, 16u);
		return 0;
	}
	if (chacha20_xor_raw(key_buf, 1u, nonce_buf, pt, pt_len, ct) != 0) return -1;
	chacha20_poly1305_tag(key_buf, nonce_buf, aad, aad_len, ct, pt_len, tag_buf);
	__builtin_memcpy((uint8_t *)(uintptr_t)tag_out_ptr, tag_buf, 16u);
	return 0;
}

HW_WASM_EXPORT("chacha20_poly1305_open")
int32_t chacha20_poly1305_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len,
                               uint32_t ct_ptr, uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(ct_ptr, ct_len) || !hw_wasm_in_bounds(tag_ptr, 16u) ||
	    !hw_wasm_ensure_range(pt_out_ptr, ct_len)) {
		return -1;
	}
	uint8_t key_buf[32], nonce_buf[12], tag_buf[16], calc[16];
	__builtin_memcpy(key_buf, (const uint8_t *)(uintptr_t)key_ptr, 32u);
	__builtin_memcpy(nonce_buf, (const uint8_t *)(uintptr_t)nonce_ptr, 12u);
	__builtin_memcpy(tag_buf, (const uint8_t *)(uintptr_t)tag_ptr, 16u);
	const uint8_t *aad = (const uint8_t *)(uintptr_t)aad_ptr;
	const uint8_t *ct = (const uint8_t *)(uintptr_t)ct_ptr;
	uint8_t *pt = (uint8_t *)(uintptr_t)pt_out_ptr;
	if ((pt == ct || !hw_ranges_overlap(pt, ct_len, ct, ct_len)) && !hw_ranges_overlap(pt, ct_len, aad, aad_len)) {
		if (chacha20_poly1305_fused(key_buf, nonce_buf, aad, aad_len, ct, ct_len, pt, 1, calc) != 0) {
			hw_wasm_zero(pt, ct_len);
			return -1;
		}
		if (!hw_wasm_ct_equal(calc, tag_buf, 16u)) {
			hw_wasm_zero(pt, ct_len);
			return -1;
		}
		return 0;
	}
	chacha20_poly1305_tag(key_buf, nonce_buf, aad, aad_len, ct, ct_len, calc);
	if (!hw_wasm_ct_equal(calc, tag_buf, 16u)) {
		hw_wasm_zero(pt, ct_len);
		return -1;
	}
	return chacha20_xor_raw(key_buf, 1u, nonce_buf, ct, ct_len, pt);
}

// ===========================================================================
// 3. Constant-Time SIMD128 8-Block Bitsliced AES-128/256 & extmul GHASH
// ===========================================================================

// BearSSL/Canright-layout 8-block bitsliced AES S-box (Boyar-Peralta 2012, no final 0x63 affine).
// Reordered top linear layer cuts live registers and V8 XMM spills; 0x63 is folded into brk[r>=1].
static inline void aes_bs8_sbox_noaff(v128_t q[8]) {
	v128_t x0 = q[7], x1 = q[6], x2 = q[5], x3 = q[4];
	v128_t x4 = q[3], x5 = q[2], x6 = q[1], x7 = q[0];
	v128_t t0 = wasm_v128_xor(x1, x2);
	v128_t y1 = wasm_v128_xor(t0, x7);
	v128_t y13 = wasm_v128_xor(x0, x6);
	v128_t y14 = wasm_v128_xor(x3, x5);
	v128_t y12 = wasm_v128_xor(y13, y14);
	v128_t t1 = wasm_v128_xor(x4, y12);
	v128_t y15 = wasm_v128_xor(t1, x5);
	v128_t y20 = wasm_v128_xor(t1, x1);
	v128_t y9 = wasm_v128_xor(x0, x3);
	v128_t y11 = wasm_v128_xor(y20, y9);
	v128_t y16 = wasm_v128_xor(t0, y11);
	v128_t y8 = wasm_v128_xor(x0, x5);
	v128_t y10 = wasm_v128_xor(y15, t0);
	v128_t y17 = wasm_v128_xor(y10, y11);
	v128_t t12 = wasm_v128_and(y9, y11);
	v128_t t14 = wasm_v128_xor(wasm_v128_and(y14, y17), t12);
	v128_t t16 = wasm_v128_xor(wasm_v128_and(y8, y10), t12);
	v128_t t2 = wasm_v128_and(y12, y15);
	v128_t t7 = wasm_v128_and(y13, y16);
	v128_t y5 = wasm_v128_xor(y1, x6);
	v128_t y6 = wasm_v128_xor(y15, x7);
	v128_t y3 = wasm_v128_xor(y5, y8);
	v128_t y4 = wasm_v128_xor(y1, x3);
	v128_t y2 = wasm_v128_xor(y1, x0);
	v128_t y7 = wasm_v128_xor(x7, y11);
	v128_t t21 = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_and(y3, y6), t2), t14), y20);
	v128_t t22 = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_and(y4, x7), t2), t16), wasm_v128_xor(y10, y8));
	v128_t t23 = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_and(y5, y1), t7), t14), wasm_v128_xor(y13, y16));
	v128_t t24 = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_and(y2, y7), t7), t16), wasm_v128_xor(x0, y16));
	v128_t t25 = wasm_v128_xor(t21, t22);
	v128_t t26 = wasm_v128_and(t21, t23);
	v128_t t27 = wasm_v128_xor(t24, t26);
	v128_t t29 = wasm_v128_xor(wasm_v128_and(t25, t27), t22);
	v128_t t33 = wasm_v128_xor(wasm_v128_and(wasm_v128_xor(t22, t26), wasm_v128_xor(t23, t24)), t24);
	v128_t t36 = wasm_v128_and(t24, wasm_v128_xor(t27, t33));
	v128_t t37 = wasm_v128_xor(t36, wasm_v128_xor(t23, t33));
	v128_t t40 = wasm_v128_xor(t25, wasm_v128_and(t29, wasm_v128_xor(t27, t36)));
	v128_t t41 = wasm_v128_xor(t40, t37);
	v128_t t42 = wasm_v128_xor(t29, t33);
	v128_t t43 = wasm_v128_xor(t29, t40);
	v128_t t44 = wasm_v128_xor(t33, t37);
	v128_t t45 = wasm_v128_xor(t42, t41);
	v128_t z0 = wasm_v128_and(t44, y15);
	v128_t z1 = wasm_v128_and(t37, y6);
	v128_t z2 = wasm_v128_and(t33, x7);
	v128_t z3 = wasm_v128_and(t43, y16);
	v128_t z4 = wasm_v128_and(t40, y1);
	v128_t z5 = wasm_v128_and(t29, y7);
	v128_t z6 = wasm_v128_and(t42, y11);
	v128_t z7 = wasm_v128_and(t45, y17);
	v128_t z8 = wasm_v128_and(t41, y10);
	v128_t z9 = wasm_v128_and(t44, y12);
	v128_t z10 = wasm_v128_and(t37, y3);
	v128_t z11 = wasm_v128_and(t33, y4);
	v128_t z12 = wasm_v128_and(t43, y13);
	v128_t z13 = wasm_v128_and(t40, y5);
	v128_t z14 = wasm_v128_and(t29, y2);
	v128_t z15 = wasm_v128_and(t42, y9);
	v128_t z16 = wasm_v128_and(t45, y14);
	v128_t z17 = wasm_v128_and(t41, y8);
	v128_t t46 = wasm_v128_xor(z15, z16);
	v128_t t47 = wasm_v128_xor(z10, z11);
	v128_t t48 = wasm_v128_xor(z5, z13);
	v128_t t49 = wasm_v128_xor(z9, z10);
	v128_t t50 = wasm_v128_xor(z2, z12);
	v128_t t51 = wasm_v128_xor(z2, z5);
	v128_t t52 = wasm_v128_xor(z7, z8);
	v128_t t53 = wasm_v128_xor(z0, z3);
	v128_t t54 = wasm_v128_xor(z6, z7);
	v128_t t55 = wasm_v128_xor(z16, z17);
	v128_t t56 = wasm_v128_xor(z12, t48);
	v128_t t57 = wasm_v128_xor(t50, t53);
	v128_t t58 = wasm_v128_xor(z4, t46);
	v128_t t59 = wasm_v128_xor(z3, t54);
	v128_t t60 = wasm_v128_xor(t46, t57);
	v128_t t61 = wasm_v128_xor(z14, t57);
	v128_t t62 = wasm_v128_xor(t52, t58);
	v128_t t63 = wasm_v128_xor(t49, t58);
	v128_t t64 = wasm_v128_xor(z4, t59);
	v128_t t65 = wasm_v128_xor(t61, t62);
	v128_t t66 = wasm_v128_xor(z1, t63);
	v128_t t67 = wasm_v128_xor(t64, t65);
	q[7] = wasm_v128_xor(t59, t63);
	q[4] = wasm_v128_xor(t53, t66);
	q[6] = wasm_v128_xor(t64, q[4]);
	q[5] = wasm_v128_xor(t55, t67);
	q[3] = wasm_v128_xor(t51, t66);
	q[2] = wasm_v128_xor(t47, t65);
	q[1] = wasm_v128_xor(t56, t62);
	q[0] = wasm_v128_xor(t48, t60);
}

// Self-inverse 8x8 bit-matrix transpose across 8 v128_t registers (byte-plane packing).
// Uses u16x8 shifts with byte-safe masks so V8 emits single psrlw/psllw instructions on x86-64.
#define BS_SWAP(a, b, sh, mask)                                             \
	do {                                                                    \
		v128_t t_ = wasm_v128_and(wasm_v128_xor(wasm_u16x8_shr((a), (sh)), (b)), (mask)); \
		(b) = wasm_v128_xor((b), t_);                                       \
		(a) = wasm_v128_xor((a), wasm_i16x8_shl(t_, (sh)));                 \
	} while (0)

static inline void aes_bs8_transpose(v128_t r[8]) {
	const v128_t m1 = wasm_i16x8_splat(0x5555);
	const v128_t m2 = wasm_i16x8_splat(0x3333);
	const v128_t m4 = wasm_i16x8_splat(0x0f0f);
	BS_SWAP(r[0], r[1], 1, m1);
	BS_SWAP(r[2], r[3], 1, m1);
	BS_SWAP(r[4], r[5], 1, m1);
	BS_SWAP(r[6], r[7], 1, m1);
	BS_SWAP(r[0], r[2], 2, m2);
	BS_SWAP(r[1], r[3], 2, m2);
	BS_SWAP(r[4], r[6], 2, m2);
	BS_SWAP(r[5], r[7], 2, m2);
	BS_SWAP(r[0], r[4], 4, m4);
	BS_SWAP(r[1], r[5], 4, m4);
	BS_SWAP(r[2], r[6], 4, m4);
	BS_SWAP(r[3], r[7], 4, m4);
}

// Row-major AES byte layout: lanes 0..3 hold rows 0..3 (bytes 0..3 in each lane = cols 0..3).
// Self-inverse 4x4 byte transpose converts between standard column-major and row-major.
// MixColumns row rotations then compile to immediate pshufd instead of pshufb.
static inline v128_t aes_col_row_bs8(v128_t v) {
	return wasm_i8x16_shuffle(v, v, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
}

static inline v128_t aes_sr_row_bs8(v128_t v) {
	return wasm_i8x16_shuffle(v, v, 0, 1, 2, 3, 5, 6, 7, 4, 10, 11, 8, 9, 15, 12, 13, 14);
}

// Combined ShiftRows (row-major) + row->col transpose folded into the final round at zero extra cost.
static inline v128_t aes_sr_row_to_col_bs8(v128_t v) {
	return wasm_i8x16_shuffle(v, v, 0, 5, 10, 15, 1, 6, 11, 12, 2, 7, 8, 13, 3, 4, 9, 14);
}

static inline void aes_bs8_sr_mc_addkey_row(v128_t q[8], const v128_t rk[8]) {
	v128_t s0 = aes_sr_row_bs8(q[0]), s1 = aes_sr_row_bs8(q[1]);
	v128_t s2 = aes_sr_row_bs8(q[2]), s3 = aes_sr_row_bs8(q[3]);
	v128_t s4 = aes_sr_row_bs8(q[4]), s5 = aes_sr_row_bs8(q[5]);
	v128_t s6 = aes_sr_row_bs8(q[6]), s7 = aes_sr_row_bs8(q[7]);
	v128_t r0 = wasm_v128_xor(s0, wasm_i32x4_shuffle(s0, s0, 1, 2, 3, 0));
	v128_t r1 = wasm_v128_xor(s1, wasm_i32x4_shuffle(s1, s1, 1, 2, 3, 0));
	v128_t r2 = wasm_v128_xor(s2, wasm_i32x4_shuffle(s2, s2, 1, 2, 3, 0));
	v128_t r3 = wasm_v128_xor(s3, wasm_i32x4_shuffle(s3, s3, 1, 2, 3, 0));
	v128_t r4 = wasm_v128_xor(s4, wasm_i32x4_shuffle(s4, s4, 1, 2, 3, 0));
	v128_t r5 = wasm_v128_xor(s5, wasm_i32x4_shuffle(s5, s5, 1, 2, 3, 0));
	v128_t r6 = wasm_v128_xor(s6, wasm_i32x4_shuffle(s6, s6, 1, 2, 3, 0));
	v128_t r7 = wasm_v128_xor(s7, wasm_i32x4_shuffle(s7, s7, 1, 2, 3, 0));
	q[0] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s0, r0), wasm_i32x4_shuffle(r0, r0, 2, 3, 0, 1)), r7), rk[0]);
	q[1] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s1, r1), wasm_i32x4_shuffle(r1, r1, 2, 3, 0, 1)), r0), r7), rk[1]);
	q[2] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s2, r2), wasm_i32x4_shuffle(r2, r2, 2, 3, 0, 1)), r1), rk[2]);
	q[3] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s3, r3), wasm_i32x4_shuffle(r3, r3, 2, 3, 0, 1)), r2), r7), rk[3]);
	q[4] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s4, r4), wasm_i32x4_shuffle(r4, r4, 2, 3, 0, 1)), r3), r7), rk[4]);
	q[5] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s5, r5), wasm_i32x4_shuffle(r5, r5, 2, 3, 0, 1)), r4), rk[5]);
	q[6] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s6, r6), wasm_i32x4_shuffle(r6, r6, 2, 3, 0, 1)), r5), rk[6]);
	q[7] = wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(wasm_v128_xor(s7, r7), wasm_i32x4_shuffle(r7, r7, 2, 3, 0, 1)), r6), rk[7]);
}

// Rounds 1..rounds on already-transposed row-major state using 2-pass S-box + MC.
// Keeping this helper noinline prevents clang from flattening it into aes_ctr_xor and spilling XMMs in V8.

typedef struct {
	v128_t brk[15][8];
	int rounds;
} aes_bs_key;

static void aes_pack_brk(const uint32_t *w, aes_bs_key *out) {
	const v128_t aff = wasm_i8x16_splat(0x63);
	for (int r = 0; r <= out->rounds; r++) {
		v128_t kv = wasm_i32x4_make((int32_t)w[4 * r], (int32_t)w[4 * r + 1], (int32_t)w[4 * r + 2],
		                            (int32_t)w[4 * r + 3]);
		// Rounds 0..rounds-1 are stored row-major; final round stays col-major to match aes_sr_row_to_col_bs8.
		if (r < out->rounds) kv = aes_col_row_bs8(kv);
		if (r >= 1) kv = wasm_v128_xor(kv, aff);
		for (int k = 0; k < 8; k++) {
			out->brk[r][k] = wasm_i8x16_shr(wasm_i8x16_shl(kv, 7 - k), 7);
		}
	}
}

static uint32_t aes_sub_word(uint32_t w) {
	v128_t q[8];
	v128_t v = wasm_i32x4_splat((int32_t)w);
	for (int k = 0; k < 8; k++) q[k] = wasm_i8x16_shr(wasm_i8x16_shl(v, 7 - k), 7);
	aes_bs8_sbox_noaff(q);
	uint32_t res = 0;
	for (int k = 0; k < 8; k++) {
		uint32_t plane = (uint32_t)wasm_i32x4_extract_lane(q[k], 0);
		res |= (plane & 0x01010101u) << k;
	}
	return res ^ 0x63636363u;
}

static void aes128_expand_key(const uint8_t key[16], aes_bs_key *out) {
	static const uint8_t rcon[10] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};
	uint32_t w[44];
	for (int i = 0; i < 4; i++) w[i] = hw_wasm_le32(key + i * 4);
	for (int i = 4; i < 44; i++) {
		uint32_t t = w[i - 1];
		if ((i & 3) == 0) t = aes_sub_word((t >> 8) | (t << 24)) ^ (uint32_t)rcon[i / 4 - 1];
		w[i] = w[i - 4] ^ t;
	}
	out->rounds = 10;
	aes_pack_brk(w, out);
	hw_wasm_wipe(w, sizeof(w));
}

static void aes256_expand_key(const uint8_t key[32], aes_bs_key *out) {
	static const uint8_t rcon[7] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40};
	uint32_t w[60];
	for (int i = 0; i < 8; i++) w[i] = hw_wasm_le32(key + i * 4);
	for (int i = 8; i < 60; i++) {
		uint32_t t = w[i - 1];
		if ((i & 7) == 0) {
			t = aes_sub_word((t >> 8) | (t << 24)) ^ (uint32_t)rcon[i / 8 - 1];
		} else if ((i & 7) == 4) {
			t = aes_sub_word(t);
		}
		w[i] = w[i - 8] ^ t;
	}
	out->rounds = 14;
	aes_pack_brk(w, out);
	hw_wasm_wipe(w, sizeof(w));
}

static __attribute__((noinline)) void aes_bs8_rounds_row(const aes_bs_key *ks, v128_t b[8]) {
	for (int r = 1; r < ks->rounds; r++) {
		aes_bs8_sbox_noaff(b);
		aes_bs8_sr_mc_addkey_row(b, ks->brk[r]);
	}
	aes_bs8_sbox_noaff(b);
	for (int k = 0; k < 8; k++) b[k] = wasm_v128_xor(aes_sr_row_to_col_bs8(b[k]), ks->brk[ks->rounds][k]);
	aes_bs8_transpose(b);
}

// Dedicated tight 128-byte fast loop (parameterized rounds, zero head/tail register pressure).
// Loads base[0..7] directly from memory inside each iteration so 8 XMM regs are not pinned across the S-box.
static __attribute__((noinline)) void aes_ctr_loop(const v128_t brk[15][8], int rounds, const v128_t base[8],
                                                   uint32_t ctr, const uint8_t *in, uint8_t *out, uint32_t nbatches) {
	const v128_t zero = wasm_i8x16_splat(0);
	while (nbatches--) {
		v128_t b[8];
		b[0] = base[0];
		b[1] = base[1];
		b[2] = base[2];
		b[3] = wasm_v128_xor(base[3], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 3) & 1u))));
		b[4] = wasm_v128_xor(base[4], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 4) & 1u))));
		b[5] = wasm_v128_xor(base[5], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 5) & 1u))));
		b[6] = wasm_v128_xor(base[6], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 6) & 1u))));
		b[7] = wasm_v128_xor(base[7], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 7) & 1u))));
		for (int r = 1; r < rounds; r++) {
			aes_bs8_sbox_noaff(b);
			aes_bs8_sr_mc_addkey_row(b, brk[r]);
		}
		aes_bs8_sbox_noaff(b);
		for (int k = 0; k < 8; k++) b[k] = wasm_v128_xor(aes_sr_row_to_col_bs8(b[k]), brk[rounds][k]);
		aes_bs8_transpose(b);
		wasm_v128_store(out, wasm_v128_xor(wasm_v128_load(in), b[0]));
		wasm_v128_store(out + 16, wasm_v128_xor(wasm_v128_load(in + 16), b[1]));
		wasm_v128_store(out + 32, wasm_v128_xor(wasm_v128_load(in + 32), b[2]));
		wasm_v128_store(out + 48, wasm_v128_xor(wasm_v128_load(in + 48), b[3]));
		wasm_v128_store(out + 64, wasm_v128_xor(wasm_v128_load(in + 64), b[4]));
		wasm_v128_store(out + 80, wasm_v128_xor(wasm_v128_load(in + 80), b[5]));
		wasm_v128_store(out + 96, wasm_v128_xor(wasm_v128_load(in + 96), b[6]));
		wasm_v128_store(out + 112, wasm_v128_xor(wasm_v128_load(in + 112), b[7]));
		ctr += 8u;
		in += 128u;
		out += 128u;
	}
}

static inline void aes_bs8_encrypt_core(const aes_bs_key *ks, v128_t b[8]) {
	aes_bs8_transpose(b);
	for (int k = 0; k < 8; k++) b[k] = wasm_v128_xor(b[k], ks->brk[0][k]);
	aes_bs8_rounds_row(ks, b);
}

static void aes_encrypt_one(const aes_bs_key *ks, const uint8_t in[16], uint8_t out[16]) {
	v128_t b[8];
	v128_t v = aes_col_row_bs8(wasm_v128_load(in));
	for (int i = 0; i < 8; i++) b[i] = v;
	aes_bs8_encrypt_core(ks, b);
	wasm_v128_store(out, b[0]);
}

static inline void aes_encrypt_two(const aes_bs_key *ks, const uint8_t in0[16], uint8_t out0[16],
                                   const uint8_t in1[16], uint8_t out1[16]) {
	v128_t b[8];
	v128_t v0 = aes_col_row_bs8(wasm_v128_load(in0));
	v128_t v1 = aes_col_row_bs8(wasm_v128_load(in1));
	b[0] = v0;
	b[1] = v1;
	for (int i = 2; i < 8; i++) b[i] = v0;
	aes_bs8_encrypt_core(ks, b);
	wasm_v128_store(out0, b[0]);
	wasm_v128_store(out1, b[1]);
}

static inline v128_t aes_ctr_make_block_row(v128_t j0_row_base, uint32_t ctr) {
	// In row-major layout, counter bytes 12..15 sit at indices 3, 7, 11, 15.
	v128_t v = wasm_i8x16_replace_lane(j0_row_base, 3, (int8_t)(ctr >> 24));
	v = wasm_i8x16_replace_lane(v, 7, (int8_t)(ctr >> 16));
	v = wasm_i8x16_replace_lane(v, 11, (int8_t)(ctr >> 8));
	return wasm_i8x16_replace_lane(v, 15, (int8_t)ctr);
}

// Pre-transposes constant nonce + ctr[31..8] + low 3-bit ramp (0xaa, 0xcc, 0xf0) into row-major base[0..7]
// with brk[0] already XORed, eliminating entry transpose inside the 128-byte hot loop.
static inline void aes_ctr_prep_base(const aes_bs_key *ks, v128_t j0_row_zero, uint32_t ctr_hi, v128_t base[8]) {
	v128_t j = aes_ctr_make_block_row(j0_row_zero, ctr_hi);
	for (int i = 0; i < 8; i++) base[i] = j;
	aes_bs8_transpose(base);
	for (int k = 0; k < 8; k++) base[k] = wasm_v128_xor(base[k], ks->brk[0][k]);
	const v128_t zero = wasm_i8x16_splat(0);
	base[0] = wasm_v128_xor(base[0], wasm_i8x16_replace_lane(zero, 15, (int8_t)0xaa));
	base[1] = wasm_v128_xor(base[1], wasm_i8x16_replace_lane(zero, 15, (int8_t)0xcc));
	base[2] = wasm_v128_xor(base[2], wasm_i8x16_replace_lane(zero, 15, (int8_t)0xf0));
}

static inline void aes_ctr_xor_batch_aligned(const aes_bs_key *ks, const v128_t base[8], uint32_t ctr, v128_t b[8]) {
	const v128_t zero = wasm_i8x16_splat(0);
	b[0] = base[0];
	b[1] = base[1];
	b[2] = base[2];
	b[3] = wasm_v128_xor(base[3], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 3) & 1u))));
	b[4] = wasm_v128_xor(base[4], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 4) & 1u))));
	b[5] = wasm_v128_xor(base[5], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 5) & 1u))));
	b[6] = wasm_v128_xor(base[6], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 6) & 1u))));
	b[7] = wasm_v128_xor(base[7], wasm_i8x16_replace_lane(zero, 15, (int8_t)-((int)((ctr >> 7) & 1u))));
	aes_bs8_rounds_row(ks, b);
}

static void aes_ctr_xor(const aes_bs_key *ks, const uint8_t j0[16], uint32_t start_ctr, const uint8_t *in, uint32_t len,
                        uint8_t *out) {
	if (len == 0) return;
	if (out != in && out < in + len && in < out + len) {
		__builtin_memmove(out, in, len);
		in = out;
	}
	v128_t j0_row_zero = aes_col_row_bs8(wasm_v128_load(j0));
	j0_row_zero = wasm_i8x16_replace_lane(j0_row_zero, 3, 0);
	j0_row_zero = wasm_i8x16_replace_lane(j0_row_zero, 7, 0);
	j0_row_zero = wasm_i8x16_replace_lane(j0_row_zero, 11, 0);
	j0_row_zero = wasm_i8x16_replace_lane(j0_row_zero, 15, 0);
	uint32_t pos = 0;
	uint32_t ctr = start_ctr;

	// If counter is not 8-aligned (e.g. GCM starts at 2), process the head blocks to align ctr to 8.
	if ((ctr & 7u) != 0u) {
		v128_t b[8];
		for (int i = 0; i < 8; i++) b[i] = aes_ctr_make_block_row(j0_row_zero, ctr + (uint32_t)i);
		aes_bs8_encrypt_core(ks, b);
		uint32_t head = 8u - (ctr & 7u);
		uint32_t idx = 0;
		while (idx < head && pos < len) {
			uint32_t take = len - pos;
			if (take >= 16u) {
				wasm_v128_store(out + pos, wasm_v128_xor(wasm_v128_load(in + pos), b[idx++]));
				pos += 16u;
				ctr++;
			} else {
				uint8_t kb[16];
				wasm_v128_store(kb, b[idx]);
				for (uint32_t i = 0; i < take; i++) out[pos + i] = (uint8_t)(in[pos + i] ^ kb[i]);
				return;
			}
		}
		if (pos >= len) return;
	}

	v128_t base[8];
	aes_ctr_prep_base(ks, j0_row_zero, ctr & ~0xffu, base);
	while (len - pos >= 128u) {
		uint32_t avail_batches = (len - pos) >> 7;
		uint32_t until_carry = (256u - (ctr & 0xffu)) >> 3;
		uint32_t nbatches = avail_batches < until_carry ? avail_batches : until_carry;
		aes_ctr_loop(ks->brk, ks->rounds, base, ctr, in + pos, out + pos, nbatches);
		ctr += nbatches << 3;
		pos += nbatches << 7;
		if ((ctr & 0xffu) == 0u && pos < len) aes_ctr_prep_base(ks, j0_row_zero, ctr, base);
	}
	if (pos < len) {
		v128_t b[8];
		aes_ctr_xor_batch_aligned(ks, base, ctr, b);
		int idx = 0;
		while (pos < len) {
			uint32_t take = len - pos;
			if (take >= 16u) {
				wasm_v128_store(out + pos, wasm_v128_xor(wasm_v128_load(in + pos), b[idx++]));
				pos += 16u;
			} else {
				uint8_t kb[16];
				wasm_v128_store(kb, b[idx]);
				for (uint32_t i = 0; i < take; i++) out[pos + i] = (uint8_t)(in[pos + i] ^ kb[i]);
				pos += take;
			}
		}
	}
}

// Constant-time GF(2^128) GHASH using BearSSL-style 64-bit hole multiply (i64.mul -> imulq).
// Zero lookup tables and zero secret-dependent branches or memory accesses.
static inline uint64_t ghash_bmul64_lo(uint64_t x, uint64_t y) {
	const uint64_t m0 = 0x1111111111111111ull;
	const uint64_t m1 = 0x2222222222222222ull;
	const uint64_t m2 = 0x4444444444444444ull;
	const uint64_t m3 = 0x8888888888888888ull;
	uint64_t x0 = x & m0, x1 = x & m1, x2 = x & m2, x3 = x & m3;
	uint64_t y0 = y & m0, y1 = y & m1, y2 = y & m2, y3 = y & m3;
	uint64_t z0 = (x0 * y0) ^ (x1 * y3) ^ (x2 * y2) ^ (x3 * y1);
	uint64_t z1 = (x0 * y1) ^ (x1 * y0) ^ (x2 * y3) ^ (x3 * y2);
	uint64_t z2 = (x0 * y2) ^ (x1 * y1) ^ (x2 * y0) ^ (x3 * y3);
	uint64_t z3 = (x0 * y3) ^ (x1 * y2) ^ (x2 * y1) ^ (x3 * y0);
	return (z0 & m0) | (z1 & m1) | (z2 & m2) | (z3 & m3);
}

static inline uint64_t ghash_rev64(uint64_t x) {
	x = ((x & 0x5555555555555555ull) << 1) | ((x >> 1) & 0x5555555555555555ull);
	x = ((x & 0x3333333333333333ull) << 2) | ((x >> 2) & 0x3333333333333333ull);
	x = ((x & 0x0f0f0f0f0f0f0f0full) << 4) | ((x >> 4) & 0x0f0f0f0f0f0f0f0full);
	return __builtin_bswap64(x);
}

typedef struct {
	uint64_t h0, h1, h2;
	uint64_t r0, r1, r2;
} ghash_key;

static void ghash_key_init(ghash_key *k, const uint8_t h[16]) {
	k->h0 = hw_wasm_be64(h);
	k->h1 = hw_wasm_be64(h + 8);
	k->h2 = k->h0 ^ k->h1;
	k->r0 = ghash_rev64(k->h0);
	k->r1 = ghash_rev64(k->h1);
	k->r2 = k->r0 ^ k->r1;
}

static inline void ghash_mul_step(uint64_t *yh, uint64_t *yl, const ghash_key *k) {
	uint64_t a = *yh, b = *yl;
	uint64_t ra = ghash_rev64(a), rb = ghash_rev64(b);
	uint64_t l0 = ghash_bmul64_lo(b, k->h1);
	uint64_t k0 = ghash_bmul64_lo(a, k->h0);
	uint64_t m0 = ghash_bmul64_lo(a ^ b, k->h2) ^ l0 ^ k0;
	uint64_t l1 = ghash_rev64(ghash_bmul64_lo(rb, k->r1)) >> 1;
	uint64_t k1 = ghash_rev64(ghash_bmul64_lo(ra, k->r0)) >> 1;
	uint64_t m1 = (ghash_rev64(ghash_bmul64_lo(ra ^ rb, k->r2)) >> 1) ^ l1 ^ k1;
	uint64_t z3 = k1, z2 = k0 ^ m1, z1 = l1 ^ m0, z0 = l0;
	z3 = (z3 << 1) | (z2 >> 63);
	z2 = (z2 << 1) | (z1 >> 63);
	z1 = (z1 << 1) | (z0 >> 63);
	z0 <<= 1;
	uint64_t s = (z0 << 63) ^ (z0 << 62) ^ (z0 << 57);
	*yh = z3 ^ z1 ^ (z1 >> 1) ^ (z1 >> 2) ^ (z1 >> 7) ^ s ^ (s >> 1) ^ (s >> 2) ^ (s >> 7);
	*yl = z2 ^ z0 ^ ((z0 >> 1) | (z1 << 63)) ^ ((z0 >> 2) | (z1 << 62)) ^ ((z0 >> 7) | (z1 << 57));
}

static void ghash_update(uint64_t *yh, uint64_t *yl, const ghash_key *k, const uint8_t *p, uint32_t len) {
	while (len >= 16u) {
		*yh ^= hw_wasm_be64(p);
		*yl ^= hw_wasm_be64(p + 8);
		ghash_mul_step(yh, yl, k);
		p += 16;
		len -= 16;
	}
	if (len) {
		uint8_t b[16] = {0};
		__builtin_memcpy(b, p, len);
		*yh ^= hw_wasm_be64(b);
		*yl ^= hw_wasm_be64(b + 8);
		ghash_mul_step(yh, yl, k);
	}
}

// Parallel SIMD128 Shoup-8 GHASH (1x / 4x / 16x blocks) with inline reduction.
// Table lives in .bss (64 KiB max) to stay clear of the 24 KiB shadow stack and add 0 B to the .wasm binary.
// Wiped immediately after each tag computation so no powers of H persist in linear memory.
static v128_t g_ghash_s8v[16][256];

static void ghash_s8v_init(const uint8_t h[16], int count) {
	uint64_t h0 = hw_wasm_be64(h), h1 = hw_wasm_be64(h + 8), h2 = h0 ^ h1;
	uint64_t r0 = ghash_rev64(h0), r1 = ghash_rev64(h1), r2 = r0 ^ r1;
	uint64_t ph = h0, pl = h1;
	for (int p = 0; p < count; p++) {
		v128_t *t = g_ghash_s8v[p];
		t[0] = wasm_i64x2_splat(0);
		t[128] = wasm_i64x2_make((int64_t)pl, (int64_t)ph);
		uint64_t xh = ph, xl = pl;
		for (int bit = 64; bit >= 1; bit >>= 1) {
			uint64_t c = 0ull - (xl & 1ull);
			xl = (xl >> 1) | (xh << 63);
			xh = (xh >> 1) ^ (c & 0xe100000000000000ull);
			t[bit] = wasm_i64x2_make((int64_t)xl, (int64_t)xh);
		}
		for (int b = 2; b < 256; b <<= 1) {
			v128_t vb = t[b];
			for (int j = 1; j < b; j++) t[b + j] = wasm_v128_xor(vb, t[j]);
		}
		if (p + 1 < count) {
			uint64_t a = ph, b = pl;
			uint64_t ra = ghash_rev64(a), rb = ghash_rev64(b);
			uint64_t l0 = ghash_bmul64_lo(b, h1);
			uint64_t k0 = ghash_bmul64_lo(a, h0);
			uint64_t m0 = ghash_bmul64_lo(a ^ b, h2) ^ l0 ^ k0;
			uint64_t l1 = ghash_rev64(ghash_bmul64_lo(rb, r1)) >> 1;
			uint64_t k1 = ghash_rev64(ghash_bmul64_lo(ra, r0)) >> 1;
			uint64_t m1 = (ghash_rev64(ghash_bmul64_lo(ra ^ rb, r2)) >> 1) ^ l1 ^ k1;
			uint64_t z3 = k1, z2 = k0 ^ m1, z1 = l1 ^ m0, z0 = l0;
			z3 = (z3 << 1) | (z2 >> 63);
			z2 = (z2 << 1) | (z1 >> 63);
			z1 = (z1 << 1) | (z0 >> 63);
			z0 <<= 1;
			uint64_t s = (z0 << 63) ^ (z0 << 62) ^ (z0 << 57);
			ph = z3 ^ z1 ^ (z1 >> 1) ^ (z1 >> 2) ^ (z1 >> 7) ^ s ^ (s >> 1) ^ (s >> 2) ^ (s >> 7);
			pl = z2 ^ z0 ^ ((z0 >> 1) | (z1 << 63)) ^ ((z0 >> 2) | (z1 << 62)) ^ ((z0 >> 7) | (z1 << 57));
		}
	}
}

static inline void ghash_s8v_wipe(int count) {
	v128_t z = wasm_i8x16_splat(0);
	v128_t *p = &g_ghash_s8v[0][0];
	size_t n = (size_t)count * 256u;
	for (size_t i = 0; i < n; i++) *(volatile v128_t *)(p + i) = z;
}

static inline v128_t ghash_bswap128(v128_t v) {
	return wasm_i8x16_shuffle(v, v, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
}

// Exact 2-fold 128-bit reduction of the 16 shifted-out bytes in z_lo into z_hi.
// Keeps the 16-byte Shoup-8 inner loop completely free of extract/replace reduction stalls.
static inline v128_t ghash_red128_deferred(v128_t z_hi, v128_t z_lo) {
	uint64_t a = (uint64_t)wasm_i64x2_extract_lane(z_lo, 0);
	uint64_t b = (uint64_t)wasm_i64x2_extract_lane(z_lo, 1);
	uint64_t lo_a = (a << 63) ^ (a << 62) ^ (a << 57);
	uint64_t hi_a = a ^ (a >> 1) ^ (a >> 2) ^ (a >> 7);
	b ^= lo_a;
	uint64_t lo_b = (b << 63) ^ (b << 62) ^ (b << 57);
	uint64_t hi_b = b ^ (b >> 1) ^ (b >> 2) ^ (b >> 7);
	return wasm_v128_xor(z_hi, wasm_i64x2_make((int64_t)(hi_a ^ lo_b), (int64_t)hi_b));
}

static inline v128_t ghash_s8v_block1(v128_t y, const uint8_t b[16], v128_t zero) {
	uint8_t b0[16];
	wasm_v128_store(b0, wasm_v128_xor(wasm_v128_load(b), ghash_bswap128(y)));
	v128_t z_hi = zero, z_lo = zero;
	for (int k = 15; k >= 0; k--) {
		z_lo = wasm_i8x16_shuffle(z_lo, z_hi, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
		z_hi = wasm_i8x16_shuffle(z_hi, zero, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
		z_hi = wasm_v128_xor(z_hi, g_ghash_s8v[0][b0[k]]);
	}
	return ghash_red128_deferred(z_hi, z_lo);
}

static void ghash_s8v_update(v128_t *y_ptr, int ntables, const uint8_t *p, uint32_t len) {
	v128_t y = *y_ptr;
	const v128_t zero = wasm_i8x16_splat(0);
	if (ntables >= 16) {
		while (len >= 256u) {
			uint8_t b0[16];
			wasm_v128_store(b0, wasm_v128_xor(wasm_v128_load(p), ghash_bswap128(y)));
			v128_t z_hi = zero, z_lo = zero;
			for (int k = 15; k >= 0; k--) {
				z_lo = wasm_i8x16_shuffle(z_lo, z_hi, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				z_hi = wasm_i8x16_shuffle(z_hi, zero, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				v128_t a = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[15][b0[k]], g_ghash_s8v[14][p[16 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[13][p[32 + k]], g_ghash_s8v[12][p[48 + k]]));
				v128_t b = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[11][p[64 + k]], g_ghash_s8v[10][p[80 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[9][p[96 + k]], g_ghash_s8v[8][p[112 + k]]));
				v128_t c = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[7][p[128 + k]], g_ghash_s8v[6][p[144 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[5][p[160 + k]], g_ghash_s8v[4][p[176 + k]]));
				v128_t d = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[3][p[192 + k]], g_ghash_s8v[2][p[208 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[1][p[224 + k]], g_ghash_s8v[0][p[240 + k]]));
				z_hi = wasm_v128_xor(z_hi, wasm_v128_xor(wasm_v128_xor(a, b), wasm_v128_xor(c, d)));
			}
			y = ghash_red128_deferred(z_hi, z_lo);
			p += 256u;
			len -= 256u;
		}
	}
	if (ntables >= 8) {
		while (len >= 128u) {
			uint8_t b0[16];
			wasm_v128_store(b0, wasm_v128_xor(wasm_v128_load(p), ghash_bswap128(y)));
			v128_t z_hi = zero, z_lo = zero;
			for (int k = 15; k >= 0; k--) {
				z_lo = wasm_i8x16_shuffle(z_lo, z_hi, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				z_hi = wasm_i8x16_shuffle(z_hi, zero, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				v128_t a = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[7][b0[k]], g_ghash_s8v[6][p[16 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[5][p[32 + k]], g_ghash_s8v[4][p[48 + k]]));
				v128_t b = wasm_v128_xor(wasm_v128_xor(g_ghash_s8v[3][p[64 + k]], g_ghash_s8v[2][p[80 + k]]),
				                         wasm_v128_xor(g_ghash_s8v[1][p[96 + k]], g_ghash_s8v[0][p[112 + k]]));
				z_hi = wasm_v128_xor(z_hi, wasm_v128_xor(a, b));
			}
			y = ghash_red128_deferred(z_hi, z_lo);
			p += 128u;
			len -= 128u;
		}
	}
	if (ntables >= 4) {
		while (len >= 64u) {
			uint8_t b0[16];
			wasm_v128_store(b0, wasm_v128_xor(wasm_v128_load(p), ghash_bswap128(y)));
			v128_t z_hi = zero, z_lo = zero;
			for (int k = 15; k >= 0; k--) {
				z_lo = wasm_i8x16_shuffle(z_lo, z_hi, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				z_hi = wasm_i8x16_shuffle(z_hi, zero, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
				v128_t t0 = wasm_v128_xor(g_ghash_s8v[3][b0[k]], g_ghash_s8v[2][p[16 + k]]);
				v128_t t1 = wasm_v128_xor(g_ghash_s8v[1][p[32 + k]], g_ghash_s8v[0][p[48 + k]]);
				z_hi = wasm_v128_xor(z_hi, wasm_v128_xor(t0, t1));
			}
			y = ghash_red128_deferred(z_hi, z_lo);
			p += 64u;
			len -= 64u;
		}
	}
	while (len >= 16u) {
		y = ghash_s8v_block1(y, p, zero);
		p += 16u;
		len -= 16u;
	}
	if (len) {
		uint8_t b[16];
		for (uint32_t i = 0; i < 16u; i++) b[i] = 0;
		for (uint32_t i = 0; i < len; i++) b[i] = p[i];
		y = ghash_s8v_block1(y, b, zero);
	}
	*y_ptr = y;
}

static void aesgcm_tag(const aes_bs_key *ks, const uint8_t j0[16], const uint8_t *aad, uint32_t aad_len,
                       const uint8_t *ct, uint32_t ct_len, uint8_t tag[16]) {
	uint8_t zero[16] = {0}, h[16], sblk[16];
	aes_encrypt_two(ks, zero, h, j0, sblk);
	uint64_t total = (uint64_t)aad_len + (uint64_t)ct_len;
	if (total >= 128u) {
		int ntables = (total >= 4096u) ? 16 : ((total >= 1024u) ? 8 : 1);
		ghash_s8v_init(h, ntables);
		v128_t y = wasm_i8x16_splat(0);
		if (aad_len) ghash_s8v_update(&y, ntables, aad, aad_len);
		if (ct_len) ghash_s8v_update(&y, ntables, ct, ct_len);
		uint8_t lblk[16];
		hw_wasm_put_be64(lblk, (uint64_t)aad_len * 8u);
		hw_wasm_put_be64(lblk + 8, (uint64_t)ct_len * 8u);
		y = ghash_s8v_block1(y, lblk, wasm_i8x16_splat(0));
		ghash_s8v_wipe(ntables);
		v128_t out = wasm_v128_xor(ghash_bswap128(y), wasm_v128_load(sblk));
		wasm_v128_store(tag, out);
	} else {
		uint64_t yh = 0, yl = 0;
		ghash_key gk;
		ghash_key_init(&gk, h);
		ghash_update(&yh, &yl, &gk, aad, aad_len);
		ghash_update(&yh, &yl, &gk, ct, ct_len);
		yh ^= (uint64_t)aad_len * 8u;
		yl ^= (uint64_t)ct_len * 8u;
		ghash_mul_step(&yh, &yl, &gk);
		hw_wasm_put_be64(tag, yh ^ hw_wasm_be64(sblk));
		hw_wasm_put_be64(tag + 8, yl ^ hw_wasm_be64(sblk + 8));
	}
}

HW_WASM_EXPORT("aes128_encrypt_block")
int32_t aes128_encrypt_block(uint32_t key_ptr, uint32_t in_ptr, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 16u) || !hw_wasm_in_bounds(in_ptr, 16u) || !hw_wasm_ensure_range(out_ptr, 16u)) {
		return -1;
	}
	aes_bs_key ks;
	aes128_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	aes_encrypt_one(&ks, (const uint8_t *)(uintptr_t)in_ptr, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("aes256_encrypt_block")
int32_t aes256_encrypt_block(uint32_t key_ptr, uint32_t in_ptr, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(in_ptr, 16u) || !hw_wasm_ensure_range(out_ptr, 16u)) {
		return -1;
	}
	aes_bs_key ks;
	aes256_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	aes_encrypt_one(&ks, (const uint8_t *)(uintptr_t)in_ptr, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

static int32_t aesgcm_seal_ks(const aes_bs_key *ks, const uint8_t nonce[12], const uint8_t *aad, uint32_t aad_len,
                              const uint8_t *pt, uint32_t pt_len, uint8_t *ct, uint8_t tag[16]) {
	uint8_t j0[16];
	__builtin_memcpy(j0, nonce, 12);
	hw_wasm_put_be32(j0 + 12, 1u);
	aes_ctr_xor(ks, j0, 2u, pt, pt_len, ct);
	aesgcm_tag(ks, j0, aad, aad_len, ct, pt_len, tag);
	return 0;
}

static int32_t aesgcm_open_ks(const aes_bs_key *ks, const uint8_t nonce[12], const uint8_t *aad, uint32_t aad_len,
                              const uint8_t *ct, uint32_t ct_len, const uint8_t tag[16], uint8_t *pt) {
	uint8_t j0[16], calc[16];
	__builtin_memcpy(j0, nonce, 12);
	hw_wasm_put_be32(j0 + 12, 1u);
	aesgcm_tag(ks, j0, aad, aad_len, ct, ct_len, calc);
	if (!hw_wasm_ct_equal(calc, tag, 16u)) {
		hw_wasm_zero(pt, ct_len);
		return -1;
	}
	aes_ctr_xor(ks, j0, 2u, ct, ct_len, pt);
	return 0;
}

HW_WASM_EXPORT("aes128gcm_seal")
int32_t aes128gcm_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t pt_ptr,
                       uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 16u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(pt_ptr, pt_len) || !hw_wasm_ensure_range(ct_out_ptr, pt_len) ||
	    !hw_wasm_ensure_range(tag_out_ptr, 16u)) {
		return -1;
	}
	aes_bs_key ks;
	aes128_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return aesgcm_seal_ks(&ks, (const uint8_t *)(uintptr_t)nonce_ptr, (const uint8_t *)(uintptr_t)aad_ptr, aad_len,
	                      (const uint8_t *)(uintptr_t)pt_ptr, pt_len, (uint8_t *)(uintptr_t)ct_out_ptr,
	                      (uint8_t *)(uintptr_t)tag_out_ptr);
}

HW_WASM_EXPORT("aes128gcm_open")
int32_t aes128gcm_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t ct_ptr,
                       uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 16u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(ct_ptr, ct_len) || !hw_wasm_in_bounds(tag_ptr, 16u) ||
	    !hw_wasm_ensure_range(pt_out_ptr, ct_len)) {
		return -1;
	}
	aes_bs_key ks;
	aes128_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return aesgcm_open_ks(&ks, (const uint8_t *)(uintptr_t)nonce_ptr, (const uint8_t *)(uintptr_t)aad_ptr, aad_len,
	                      (const uint8_t *)(uintptr_t)ct_ptr, ct_len, (const uint8_t *)(uintptr_t)tag_ptr,
	                      (uint8_t *)(uintptr_t)pt_out_ptr);
}

HW_WASM_EXPORT("aes256gcm_seal")
int32_t aes256gcm_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t pt_ptr,
                       uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(pt_ptr, pt_len) || !hw_wasm_ensure_range(ct_out_ptr, pt_len) ||
	    !hw_wasm_ensure_range(tag_out_ptr, 16u)) {
		return -1;
	}
	aes_bs_key ks;
	aes256_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return aesgcm_seal_ks(&ks, (const uint8_t *)(uintptr_t)nonce_ptr, (const uint8_t *)(uintptr_t)aad_ptr, aad_len,
	                      (const uint8_t *)(uintptr_t)pt_ptr, pt_len, (uint8_t *)(uintptr_t)ct_out_ptr,
	                      (uint8_t *)(uintptr_t)tag_out_ptr);
}

HW_WASM_EXPORT("aes256gcm_open")
int32_t aes256gcm_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t ct_ptr,
                       uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(nonce_ptr, 12u) || !hw_wasm_in_bounds(aad_ptr, aad_len) ||
	    !hw_wasm_in_bounds(ct_ptr, ct_len) || !hw_wasm_in_bounds(tag_ptr, 16u) ||
	    !hw_wasm_ensure_range(pt_out_ptr, ct_len)) {
		return -1;
	}
	aes_bs_key ks;
	aes256_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return aesgcm_open_ks(&ks, (const uint8_t *)(uintptr_t)nonce_ptr, (const uint8_t *)(uintptr_t)aad_ptr, aad_len,
	                      (const uint8_t *)(uintptr_t)ct_ptr, ct_len, (const uint8_t *)(uintptr_t)tag_ptr,
	                      (uint8_t *)(uintptr_t)pt_out_ptr);
}

// ===========================================================================
// 4. SHA-256 (SIMD128 message schedule), HMAC-SHA256, TLS 1.3 HKDF
// ===========================================================================

static _Alignas(16) const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

typedef struct {
	uint32_t h[8];
	uint64_t total;
	uint8_t buf[64];
	size_t used;
} sha256_ctx;

#define SHA256_RND_OPT(a, b, c, d, e, f, g, h, wi)                                           \
	do {                                                                                     \
		uint32_t s1_ = hw_wasm_rotr32((e), 6) ^ hw_wasm_rotr32((e), 11) ^ hw_wasm_rotr32((e), 25); \
		uint32_t ch_ = (g) ^ ((e) & ((f) ^ (g)));                                            \
		uint32_t t1_ = (h) + s1_ + ch_ + (wi);                                               \
		uint32_t s0_ = hw_wasm_rotr32((a), 2) ^ hw_wasm_rotr32((a), 13) ^ hw_wasm_rotr32((a), 22); \
		uint32_t mj_ = ((a) & ((b) | (c))) | ((b) & (c));                                    \
		(d) += t1_;                                                                          \
		(h) = t1_ + s0_ + mj_;                                                               \
	} while (0)

#define SHA256_RND4(wk, a, b, c, d, e, f, g, h)            \
	do {                                                   \
		uint32_t t_[4];                                    \
		wasm_v128_store(t_, (wk));                         \
		SHA256_RND_OPT(a, b, c, d, e, f, g, h, t_[0]);     \
		SHA256_RND_OPT(h, a, b, c, d, e, f, g, t_[1]);     \
		SHA256_RND_OPT(g, h, a, b, c, d, e, f, t_[2]);     \
		SHA256_RND_OPT(f, g, h, a, b, c, d, e, t_[3]);     \
		uint32_t ta_ = (a), tb_ = (b), tc_ = (c), td_ = (d); \
		uint32_t te_ = (e), tf_ = (f), tg_ = (g), th_ = (h); \
		(a) = te_; (b) = tf_; (c) = tg_; (d) = th_;        \
		(e) = ta_; (f) = tb_; (g) = tc_; (h) = td_;        \
	} while (0)

static inline v128_t sha256_bswap32_v4(v128_t x) {
	return wasm_i8x16_shuffle(x, x, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

static inline v128_t sha256_rotr32_v4(v128_t x, int r) {
	return wasm_v128_or(wasm_u32x4_shr(x, r), wasm_i32x4_shl(x, 32 - r));
}

static inline v128_t sha256_sched4_v4(v128_t w0, v128_t w1, v128_t w2, v128_t w3) {
	v128_t t1 = wasm_i32x4_shuffle(w0, w1, 1, 2, 3, 4);
	v128_t s0 = wasm_v128_xor(wasm_v128_xor(sha256_rotr32_v4(t1, 7), sha256_rotr32_v4(t1, 18)),
	                          wasm_u32x4_shr(t1, 3));
	v128_t t2 = wasm_i32x4_shuffle(w2, w3, 1, 2, 3, 4);
	v128_t sum = wasm_i32x4_add(wasm_i32x4_add(w0, s0), t2);
	v128_t d0 = wasm_i32x4_shuffle(w3, w3, 2, 3, 0, 0);
	v128_t s1_lo = wasm_v128_xor(wasm_v128_xor(sha256_rotr32_v4(d0, 17), sha256_rotr32_v4(d0, 19)),
	                             wasm_u32x4_shr(d0, 10));
	v128_t lo = wasm_i32x4_add(sum, s1_lo);
	v128_t d1 = wasm_i32x4_shuffle(lo, lo, 0, 0, 0, 1);
	v128_t s1_hi = wasm_v128_xor(wasm_v128_xor(sha256_rotr32_v4(d1, 17), sha256_rotr32_v4(d1, 19)),
	                             wasm_u32x4_shr(d1, 10));
	v128_t hi = wasm_i32x4_add(sum, s1_hi);
	return wasm_i32x4_shuffle(lo, hi, 0, 1, 6, 7);
}

static void sha256_compress(uint32_t h[8], const uint8_t block[64]) {
	v128_t w[4];
	w[0] = sha256_bswap32_v4(wasm_v128_load(block));
	w[1] = sha256_bswap32_v4(wasm_v128_load(block + 16));
	w[2] = sha256_bswap32_v4(wasm_v128_load(block + 32));
	w[3] = sha256_bswap32_v4(wasm_v128_load(block + 48));
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
	for (int i = 0; i < 48; i += 4) {
		int idx = (i >> 2) & 3;
		v128_t wk = wasm_i32x4_add(w[idx], wasm_v128_load(SHA256_K + i));
		w[idx] = sha256_sched4_v4(w[idx], w[(idx + 1) & 3], w[(idx + 2) & 3], w[(idx + 3) & 3]);
		SHA256_RND4(wk, a, b, c, d, e, f, g, hh);
	}
	for (int i = 48; i < 64; i += 4) {
		int idx = (i >> 2) & 3;
		v128_t wk = wasm_i32x4_add(w[idx], wasm_v128_load(SHA256_K + i));
		SHA256_RND4(wk, a, b, c, d, e, f, g, hh);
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

static void sha256_init(sha256_ctx *s) {
	s->h[0] = 0x6a09e667u;
	s->h[1] = 0xbb67ae85u;
	s->h[2] = 0x3c6ef372u;
	s->h[3] = 0xa54ff53au;
	s->h[4] = 0x510e527fu;
	s->h[5] = 0x9b05688cu;
	s->h[6] = 0x1f83d9abu;
	s->h[7] = 0x5be0cd19u;
	s->total = 0;
	s->used = 0;
}

static void sha256_update(sha256_ctx *s, const uint8_t *data, size_t len) {
	s->total += len;
	if (s->used) {
		size_t take = 64u - s->used;
		if (take > len) take = len;
		__builtin_memcpy(s->buf + s->used, data, take);
		s->used += take;
		data += take;
		len -= take;
		if (s->used == 64u) {
			sha256_compress(s->h, s->buf);
			s->used = 0;
		}
	}
	while (len >= 64u) {
		sha256_compress(s->h, data);
		data += 64;
		len -= 64;
	}
	if (len) {
		__builtin_memcpy(s->buf, data, len);
		s->used = len;
	}
}

static void sha256_final(sha256_ctx *s, uint8_t out[32]) {
	uint64_t bits = s->total * 8u;
	s->buf[s->used++] = 0x80;
	if (s->used > 56u) {
		while (s->used < 64u) s->buf[s->used++] = 0;
		sha256_compress(s->h, s->buf);
		s->used = 0;
	}
	while (s->used < 56u) s->buf[s->used++] = 0;
	hw_wasm_put_be64(s->buf + 56, bits);
	sha256_compress(s->h, s->buf);
	for (int i = 0; i < 8; i++) hw_wasm_put_be32(out + i * 4, s->h[i]);
}

static void hmac_sha256_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]) {
	uint8_t kblk[64] = {0}, ipad[64], opad[64], inner[32];
	if (key_len > 64u) {
		sha256_ctx ks;
		sha256_init(&ks);
		sha256_update(&ks, key, key_len);
		sha256_final(&ks, kblk);
	} else if (key_len) {
		__builtin_memcpy(kblk, key, key_len);
	}
	for (int i = 0; i < 64; i++) {
		ipad[i] = (uint8_t)(kblk[i] ^ 0x36u);
		opad[i] = (uint8_t)(kblk[i] ^ 0x5cu);
	}
	sha256_ctx s;
	sha256_init(&s);
	sha256_update(&s, ipad, 64);
	sha256_update(&s, msg, msg_len);
	sha256_final(&s, inner);
	sha256_init(&s);
	sha256_update(&s, opad, 64);
	sha256_update(&s, inner, 32);
	sha256_final(&s, out);
}

HW_WASM_EXPORT("sha256_hash")
int32_t sha256_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, 32u)) return -1;
	sha256_ctx s;
	sha256_init(&s);
	sha256_update(&s, (const uint8_t *)(uintptr_t)in_ptr, in_len);
	sha256_final(&s, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("hmac_sha256")
int32_t hmac_sha256(uint32_t key_ptr, uint32_t key_len, uint32_t msg_ptr, uint32_t msg_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, key_len) || !hw_wasm_in_bounds(msg_ptr, msg_len) ||
	    !hw_wasm_ensure_range(out_ptr, 32u)) {
		return -1;
	}
	hmac_sha256_raw((const uint8_t *)(uintptr_t)key_ptr, key_len, (const uint8_t *)(uintptr_t)msg_ptr, msg_len,
	                (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("hkdf_extract_sha256")
int32_t hkdf_extract_sha256(uint32_t salt_ptr, uint32_t salt_len, uint32_t ikm_ptr, uint32_t ikm_len,
                            uint32_t prk_out_ptr) {
	if (!hw_wasm_in_bounds(salt_ptr, salt_len) || !hw_wasm_in_bounds(ikm_ptr, ikm_len) ||
	    !hw_wasm_ensure_range(prk_out_ptr, 32u)) {
		return -1;
	}
	static const uint8_t zero_salt[32] = {0};
	const uint8_t *salt = salt_len ? (const uint8_t *)(uintptr_t)salt_ptr : zero_salt;
	size_t slen = salt_len ? salt_len : 32u;
	hmac_sha256_raw(salt, slen, (const uint8_t *)(uintptr_t)ikm_ptr, ikm_len, (uint8_t *)(uintptr_t)prk_out_ptr);
	return 0;
}

HW_WASM_EXPORT("hkdf_expand_label_sha256")
int32_t hkdf_expand_label_sha256(uint32_t secret_ptr, uint32_t label_ptr, uint32_t label_len, uint32_t ctx_ptr,
                                 uint32_t ctx_len, uint32_t out_ptr, uint32_t out_len) {
	if (label_len > 249u || ctx_len > 255u || out_len > 255u) return -1;
	if (!hw_wasm_in_bounds(secret_ptr, 32u) || !hw_wasm_in_bounds(label_ptr, label_len) ||
	    !hw_wasm_in_bounds(ctx_ptr, ctx_len) || !hw_wasm_ensure_range(out_ptr, out_len)) {
		return -1;
	}
	// RFC 8446 7.1: HkdfLabel = length(u16 BE) || ("tls13 " + label) || context
	uint8_t info[32 + 2 + 1 + 6 + 249 + 1 + 255 + 1];
	uint32_t pos = 0;
	info[pos++] = (uint8_t)(out_len >> 8);
	info[pos++] = (uint8_t)out_len;
	info[pos++] = (uint8_t)(6u + label_len);
	__builtin_memcpy(info + pos, "tls13 ", 6);
	pos += 6;
	if (label_len) {
		__builtin_memcpy(info + pos, (const uint8_t *)(uintptr_t)label_ptr, label_len);
		pos += label_len;
	}
	info[pos++] = (uint8_t)ctx_len;
	if (ctx_len) {
		__builtin_memcpy(info + pos, (const uint8_t *)(uintptr_t)ctx_ptr, ctx_len);
		pos += ctx_len;
	}
	uint8_t prev[32];
	uint32_t done = 0;
	uint8_t ctr = 1;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	while (done < out_len) {
		uint8_t msg[32 + sizeof(info)];
		size_t mlen = 0;
		if (ctr > 1) {
			__builtin_memcpy(msg, prev, 32);
			mlen = 32;
		}
		__builtin_memcpy(msg + mlen, info, pos);
		mlen += pos;
		msg[mlen++] = ctr++;
		hmac_sha256_raw((const uint8_t *)(uintptr_t)secret_ptr, 32u, msg, mlen, prev);
		uint32_t take = out_len - done;
		if (take > 32u) take = 32u;
		__builtin_memcpy(out + done, prev, take);
		done += take;
	}
	return 0;
}

// ===========================================================================
// 4B. SHA-384 (FIPS 180-4), HMAC-SHA384, TLS 1.3 HKDF-SHA384 & TLS 1.2 PRF
// ===========================================================================

static const uint64_t SHA512_K[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};

static inline uint64_t hw_wasm_rotr64(uint64_t x, int r) {
	return (x >> r) | (x << (64 - r));
}

#define SHA512_SIG0(x) (hw_wasm_rotr64((x), 1) ^ hw_wasm_rotr64((x), 8) ^ ((x) >> 7))
#define SHA512_SIG1(x) (hw_wasm_rotr64((x), 19) ^ hw_wasm_rotr64((x), 61) ^ ((x) >> 6))
#define SHA512_BSIG0(x) (hw_wasm_rotr64((x), 28) ^ hw_wasm_rotr64((x), 34) ^ hw_wasm_rotr64((x), 39))
#define SHA512_BSIG1(x) (hw_wasm_rotr64((x), 14) ^ hw_wasm_rotr64((x), 18) ^ hw_wasm_rotr64((x), 41))

typedef struct {
	uint64_t h[8];
	uint64_t total;
	uint8_t buf[128];
	size_t used;
} sha384_ctx;

static void sha512_compress(uint64_t h[8], const uint8_t block[128]) {
	uint64_t w[16];
	for (int i = 0; i < 16; i++) w[i] = hw_wasm_be64(block + i * 8);
	uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
	for (int i = 0; i < 80; i++) {
		uint64_t wi;
		if (i < 16) {
			wi = w[i];
		} else {
			int idx = i & 15;
			wi = w[idx] + SHA512_SIG0(w[(i + 1) & 15]) + w[(i + 9) & 15] + SHA512_SIG1(w[(i + 14) & 15]);
			w[idx] = wi;
		}
		uint64_t t1 = hh + SHA512_BSIG1(e) + ((e & f) ^ ((~e) & g)) + SHA512_K[i] + wi;
		uint64_t t2 = SHA512_BSIG0(a) + ((a & b) ^ (a & c) ^ (b & c));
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

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static void sha384_init(sha384_ctx *s) {
	s->h[0] = 0xcbbb9d5dc1059ed8ull;
	s->h[1] = 0x629a292a367cd507ull;
	s->h[2] = 0x9159015a3070dd17ull;
	s->h[3] = 0x152fecd8f70e5939ull;
	s->h[4] = 0x67332667ffc00b31ull;
	s->h[5] = 0x8eb44a8768581511ull;
	s->h[6] = 0xdb0c2e0d64f98fa7ull;
	s->h[7] = 0x47b5481dbefa4fa4ull;
	s->total = 0;
	s->used = 0;
}

static void sha384_update(sha384_ctx *s, const uint8_t *data, size_t len) {
	s->total += len;
	if (s->used) {
		size_t take = 128u - s->used;
		if (take > len) take = len;
		__builtin_memcpy(s->buf + s->used, data, take);
		s->used += take;
		data += take;
		len -= take;
		if (s->used == 128u) {
			sha512_compress(s->h, s->buf);
			s->used = 0;
		}
	}
	while (len >= 128u) {
		sha512_compress(s->h, data);
		data += 128;
		len -= 128;
	}
	if (len) {
		__builtin_memcpy(s->buf, data, len);
		s->used = len;
	}
}

static void sha384_final(sha384_ctx *s, uint8_t out[48]) {
	uint64_t bits_lo = s->total << 3;
	uint64_t bits_hi = s->total >> 61;
	s->buf[s->used++] = 0x80;
	if (s->used > 112u) {
		while (s->used < 128u) s->buf[s->used++] = 0;
		sha512_compress(s->h, s->buf);
		s->used = 0;
	}
	while (s->used < 112u) s->buf[s->used++] = 0;
	hw_wasm_put_be64(s->buf + 112, bits_hi);
	hw_wasm_put_be64(s->buf + 120, bits_lo);
	sha512_compress(s->h, s->buf);
	for (int i = 0; i < 6; i++) hw_wasm_put_be64(out + i * 8, s->h[i]);
}

static void hmac_sha384_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[48]) {
	uint8_t kblk[128] = {0}, ipad[128], opad[128], inner[48];
	if (key_len > 128u) {
		sha384_ctx ks;
		sha384_init(&ks);
		sha384_update(&ks, key, key_len);
		sha384_final(&ks, kblk);
	} else if (key_len) {
		__builtin_memcpy(kblk, key, key_len);
	}
	for (int i = 0; i < 128; i++) {
		ipad[i] = (uint8_t)(kblk[i] ^ 0x36u);
		opad[i] = (uint8_t)(kblk[i] ^ 0x5cu);
	}
	sha384_ctx s;
	sha384_init(&s);
	sha384_update(&s, ipad, 128);
	sha384_update(&s, msg, msg_len);
	sha384_final(&s, inner);
	sha384_init(&s);
	sha384_update(&s, opad, 128);
	sha384_update(&s, inner, 48);
	sha384_final(&s, out);
	hw_wasm_wipe(kblk, sizeof(kblk));
	hw_wasm_wipe(inner, sizeof(inner));
}

HW_WASM_EXPORT("sha384_hash")
int32_t sha384_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, 48u)) return -1;
	sha384_ctx s;
	sha384_init(&s);
	sha384_update(&s, (const uint8_t *)(uintptr_t)in_ptr, in_len);
	sha384_final(&s, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("hmac_sha384")
int32_t hmac_sha384(uint32_t key_ptr, uint32_t key_len, uint32_t msg_ptr, uint32_t msg_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(key_ptr, key_len) || !hw_wasm_in_bounds(msg_ptr, msg_len) ||
	    !hw_wasm_ensure_range(out_ptr, 48u)) {
		return -1;
	}
	hmac_sha384_raw((const uint8_t *)(uintptr_t)key_ptr, key_len, (const uint8_t *)(uintptr_t)msg_ptr, msg_len,
	                (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("hkdf_extract_sha384")
int32_t hkdf_extract_sha384(uint32_t salt_ptr, uint32_t salt_len, uint32_t ikm_ptr, uint32_t ikm_len,
                            uint32_t prk_out_ptr) {
	if (!hw_wasm_in_bounds(salt_ptr, salt_len) || !hw_wasm_in_bounds(ikm_ptr, ikm_len) ||
	    !hw_wasm_ensure_range(prk_out_ptr, 48u)) {
		return -1;
	}
	static const uint8_t zero_salt[48] = {0};
	const uint8_t *salt = salt_len ? (const uint8_t *)(uintptr_t)salt_ptr : zero_salt;
	size_t slen = salt_len ? salt_len : 48u;
	hmac_sha384_raw(salt, slen, (const uint8_t *)(uintptr_t)ikm_ptr, ikm_len, (uint8_t *)(uintptr_t)prk_out_ptr);
	return 0;
}

int hw_wasm_hkdf_expand_label_sha384_raw(const uint8_t secret[48], const char *label, size_t label_len,
                                         const uint8_t *ctx, size_t ctx_len, uint8_t *out, size_t out_len) {
	if (label_len > 249u || ctx_len > 255u || out_len > 255u) return -1;
	uint8_t info[2 + 1 + 6 + 249 + 1 + 255];
	uint32_t pos = 0;
	info[pos++] = (uint8_t)(out_len >> 8);
	info[pos++] = (uint8_t)out_len;
	info[pos++] = (uint8_t)(6u + label_len);
	__builtin_memcpy(info + pos, "tls13 ", 6);
	pos += 6;
	if (label_len) {
		__builtin_memcpy(info + pos, label, label_len);
		pos += (uint32_t)label_len;
	}
	info[pos++] = (uint8_t)ctx_len;
	if (ctx_len) {
		__builtin_memcpy(info + pos, ctx, ctx_len);
		pos += (uint32_t)ctx_len;
	}
	uint8_t prev[48];
	size_t done = 0;
	uint8_t ctr = 1;
	while (done < out_len) {
		uint8_t msg[48 + sizeof(info) + 1];
		size_t mlen = 0;
		if (ctr > 1) {
			__builtin_memcpy(msg, prev, 48);
			mlen = 48;
		}
		__builtin_memcpy(msg + mlen, info, pos);
		mlen += pos;
		msg[mlen++] = ctr++;
		hmac_sha384_raw(secret, 48u, msg, mlen, prev);
		size_t take = out_len - done;
		if (take > 48u) take = 48u;
		__builtin_memcpy(out + done, prev, take);
		done += take;
	}
	hw_wasm_wipe(prev, sizeof(prev));
	return 0;
}

HW_WASM_EXPORT("hkdf_expand_label_sha384")
int32_t hkdf_expand_label_sha384(uint32_t secret_ptr, uint32_t label_ptr, uint32_t label_len, uint32_t ctx_ptr,
                                 uint32_t ctx_len, uint32_t out_ptr, uint32_t out_len) {
	if (label_len > 249u || ctx_len > 255u || out_len > 255u) return -1;
	if (!hw_wasm_in_bounds(secret_ptr, 48u) || !hw_wasm_in_bounds(label_ptr, label_len) ||
	    !hw_wasm_in_bounds(ctx_ptr, ctx_len) || !hw_wasm_ensure_range(out_ptr, out_len)) {
		return -1;
	}
	return hw_wasm_hkdf_expand_label_sha384_raw((const uint8_t *)(uintptr_t)secret_ptr,
	                                            (const char *)(uintptr_t)label_ptr, label_len,
	                                            (const uint8_t *)(uintptr_t)ctx_ptr, ctx_len,
	                                            (uint8_t *)(uintptr_t)out_ptr, out_len);
}

void hw_wasm_tls12_prf_raw(int use_sha384, const uint8_t *secret, size_t secret_len, const char *label,
                           size_t label_len, const uint8_t *seed, size_t seed_len, uint8_t *out, size_t out_len) {
	uint8_t full_seed[160];
	if (label_len + seed_len > sizeof(full_seed)) return;
	if (label_len) __builtin_memcpy(full_seed, label, label_len);
	if (seed_len) __builtin_memcpy(full_seed + label_len, seed, seed_len);
	size_t fslen = label_len + seed_len;
	uint8_t a[48], tmp[48], buf[48 + sizeof(full_seed)];
	size_t hlen = use_sha384 ? 48u : 32u;
	if (use_sha384) {
		hmac_sha384_raw(secret, secret_len, full_seed, fslen, a);
	} else {
		hmac_sha256_raw(secret, secret_len, full_seed, fslen, a);
	}
	size_t done = 0;
	while (done < out_len) {
		__builtin_memcpy(buf, a, hlen);
		__builtin_memcpy(buf + hlen, full_seed, fslen);
		if (use_sha384) {
			hmac_sha384_raw(secret, secret_len, buf, hlen + fslen, tmp);
		} else {
			hmac_sha256_raw(secret, secret_len, buf, hlen + fslen, tmp);
		}
		size_t take = out_len - done;
		if (take > hlen) take = hlen;
		__builtin_memcpy(out + done, tmp, take);
		done += take;
		if (done < out_len) {
			if (use_sha384) {
				hmac_sha384_raw(secret, secret_len, a, hlen, tmp);
			} else {
				hmac_sha256_raw(secret, secret_len, a, hlen, tmp);
			}
			__builtin_memcpy(a, tmp, hlen);
		}
	}
	hw_wasm_wipe(a, sizeof(a));
	hw_wasm_wipe(tmp, sizeof(tmp));
}

// ===========================================================================
// 5. TLS 1.3 & TLS 1.2 Record-Layer Helpers
// ===========================================================================

static void make_tls13_nonce(const uint8_t iv[12], uint32_t seq_lo, uint32_t seq_hi, uint8_t out[12]) {
	__builtin_memcpy(out, iv, 12);
	out[4] ^= (uint8_t)(seq_hi >> 24);
	out[5] ^= (uint8_t)(seq_hi >> 16);
	out[6] ^= (uint8_t)(seq_hi >> 8);
	out[7] ^= (uint8_t)seq_hi;
	out[8] ^= (uint8_t)(seq_lo >> 24);
	out[9] ^= (uint8_t)(seq_lo >> 16);
	out[10] ^= (uint8_t)(seq_lo >> 8);
	out[11] ^= (uint8_t)seq_lo;
}

static int32_t strip_tls13_inner(uint8_t *pt, uint32_t len, uint32_t out_ct_ptr, uint32_t consumed, uint32_t suite) {
	if (len == 0) return -2;
	uint32_t i = len;
	while (i > 0 && pt[i - 1u] == 0) i--;
	if (i == 0) {
		hw_wasm_zero(pt, len);
		return -2;
	}
	uint8_t ctype = pt[i - 1u];
	uint32_t actual = i - 1u;
	if (out_ct_ptr && hw_wasm_ensure_range(out_ct_ptr, 1u)) {
		*(uint8_t *)(uintptr_t)out_ct_ptr = ctype;
	}
	uint32_t *res = (uint32_t *)(uintptr_t)HW_WASM_RES_TLS_H2;
	res[0] = ctype;
	res[1] = actual;
	res[2] = consumed;
	res[3] = suite;
	return (int32_t)actual;
}

#ifdef __clang__
#pragma clang attribute pop
#endif

HW_WASM_EXPORT("tls13_make_nonce")
int32_t tls13_make_nonce(uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi, uint32_t nonce_out_ptr) {
	if (!hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_ensure_range(nonce_out_ptr, 12u)) return -1;
	make_tls13_nonce((const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, (uint8_t *)(uintptr_t)nonce_out_ptr);
	return 0;
}

HW_WASM_EXPORT("tls13_chacha20_seal_record")
int32_t tls13_chacha20_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                   uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr) {
	if (pt_len > 16384u) return -1;
	uint32_t inner_len = pt_len + 1u;
	uint32_t rec_payload = inner_len + 16u;
	uint32_t total = 5u + rec_payload;
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(pt_ptr, pt_len) ||
	    !hw_wasm_ensure_range(out_ptr, total)) {
		return -1;
	}
	uint8_t nonce[12];
	make_tls13_nonce((const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, nonce);
	const uint8_t *key = (const uint8_t *)(uintptr_t)key_ptr;
	const uint8_t *pt = (const uint8_t *)(uintptr_t)pt_ptr;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	// Encrypt full blocks and the stack-buffered tail before writing the 5-byte header so any
	// overlap between [out, out+total) and [pt, pt+pt_len) (including out == pt) is preserved,
	// while keeping pt == out + 5 and disjoint buffers single-pass and zero-copy.
	uint32_t full = pt_len & ~63u;
	uint32_t tail_len = pt_len - full;
	uint8_t tail[64];
	if (tail_len) __builtin_memcpy(tail, pt + full, tail_len);
	tail[tail_len] = (uint8_t)content_type;
	if (full && chacha20_xor_raw(key, 1u, nonce, pt, full, out + 5) != 0) return -1;
	if (chacha20_xor_raw(key, 1u + (full >> 6), nonce, tail, tail_len + 1u, out + 5u + full) != 0) return -1;
	out[0] = 0x17;
	out[1] = 0x03;
	out[2] = 0x03;
	out[3] = (uint8_t)(rec_payload >> 8);
	out[4] = (uint8_t)rec_payload;
	chacha20_poly1305_tag(key, nonce, out, 5u, out + 5, inner_len, out + 5u + inner_len);
	return (int32_t)total;
}

HW_WASM_EXPORT("tls13_chacha20_open_record")
int32_t tls13_chacha20_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                   uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr) {
	if (rec_len < 5u) return -1;
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(rec_ptr, rec_len)) {
		return -2;
	}
	const uint8_t *rec = (const uint8_t *)(uintptr_t)rec_ptr;
	uint32_t plen = ((uint32_t)rec[3] << 8) | (uint32_t)rec[4];
	if (rec[0] != 0x17 || rec[1] != 0x03 || rec[2] != 0x03 || plen < 17u || plen > HW_WASM_MAX_TLS_REC) return -2;
	if (rec_len < 5u + plen) return -1;
	uint32_t inner_len = plen - 16u;
	if (!hw_wasm_ensure_range(pt_out_ptr, inner_len)) return -2;
	uint8_t nonce[12], calc[16];
	make_tls13_nonce((const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, nonce);
	const uint8_t *key = (const uint8_t *)(uintptr_t)key_ptr;
	uint8_t *pt = (uint8_t *)(uintptr_t)pt_out_ptr;
	chacha20_poly1305_tag(key, nonce, rec, 5u, rec + 5, inner_len, calc);
	if (!hw_wasm_ct_equal(calc, rec + 5u + inner_len, 16u)) {
		hw_wasm_zero(pt, inner_len);
		return -2;
	}
	if (chacha20_xor_raw(key, 1u, nonce, rec + 5, inner_len, pt) != 0) return -2;
	return strip_tls13_inner(pt, inner_len, out_ct_ptr, 5u + plen, 0x1303u);
}

static int32_t tls13_aesgcm_seal_ks(const aes_bs_key *ks, const uint8_t iv[12], uint32_t seq_lo, uint32_t seq_hi,
                                    uint8_t content_type, const uint8_t *pt, uint32_t pt_len, uint8_t *out) {
	uint32_t inner_len = pt_len + 1u;
	uint32_t rec_payload = inner_len + 16u;
	uint32_t total = 5u + rec_payload;
	uint8_t nonce[12], j0[16];
	make_tls13_nonce(iv, seq_lo, seq_hi, nonce);
	__builtin_memcpy(j0, nonce, 12);
	hw_wasm_put_be32(j0 + 12, 1u);
	uint32_t full = pt_len & ~15u;
	uint32_t tail_len = pt_len - full;
	uint8_t tail[16];
	if (tail_len) __builtin_memcpy(tail, pt + full, tail_len);
	tail[tail_len] = content_type;
	if (full) aes_ctr_xor(ks, j0, 2u, pt, full, out + 5);
	aes_ctr_xor(ks, j0, 2u + (full >> 4), tail, tail_len + 1u, out + 5u + full);
	out[0] = 0x17;
	out[1] = 0x03;
	out[2] = 0x03;
	out[3] = (uint8_t)(rec_payload >> 8);
	out[4] = (uint8_t)rec_payload;
	aesgcm_tag(ks, j0, out, 5u, out + 5, inner_len, out + 5u + inner_len);
	return (int32_t)total;
}

static int32_t tls13_aesgcm_open_ks(const aes_bs_key *ks, const uint8_t iv[12], uint32_t seq_lo, uint32_t seq_hi,
                                    const uint8_t *rec, uint32_t plen, uint8_t *pt) {
	uint32_t inner_len = plen - 16u;
	uint8_t nonce[12], j0[16], calc[16];
	make_tls13_nonce(iv, seq_lo, seq_hi, nonce);
	__builtin_memcpy(j0, nonce, 12);
	hw_wasm_put_be32(j0 + 12, 1u);
	aesgcm_tag(ks, j0, rec, 5u, rec + 5, inner_len, calc);
	if (!hw_wasm_ct_equal(calc, rec + 5u + inner_len, 16u)) {
		hw_wasm_zero(pt, inner_len);
		return -2;
	}
	aes_ctr_xor(ks, j0, 2u, rec + 5, inner_len, pt);
	return (int32_t)inner_len;
}

HW_WASM_EXPORT("tls13_aes128gcm_seal_record")
int32_t tls13_aes128gcm_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr) {
	if (pt_len > 16384u) return -1;
	uint32_t total = 5u + pt_len + 17u;
	if (!hw_wasm_in_bounds(key_ptr, 16u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(pt_ptr, pt_len) ||
	    !hw_wasm_ensure_range(out_ptr, total)) {
		return -1;
	}
	aes_bs_key ks;
	aes128_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return tls13_aesgcm_seal_ks(&ks, (const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, (uint8_t)content_type,
	                            (const uint8_t *)(uintptr_t)pt_ptr, pt_len, (uint8_t *)(uintptr_t)out_ptr);
}

HW_WASM_EXPORT("tls13_aes128gcm_open_record")
int32_t tls13_aes128gcm_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr) {
	if (rec_len < 5u) return -1;
	if (!hw_wasm_in_bounds(key_ptr, 16u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(rec_ptr, rec_len)) {
		return -2;
	}
	const uint8_t *rec = (const uint8_t *)(uintptr_t)rec_ptr;
	uint32_t plen = ((uint32_t)rec[3] << 8) | (uint32_t)rec[4];
	if (rec[0] != 0x17 || rec[1] != 0x03 || rec[2] != 0x03 || plen < 17u || plen > HW_WASM_MAX_TLS_REC) return -2;
	if (rec_len < 5u + plen) return -1;
	uint32_t inner_len = plen - 16u;
	if (!hw_wasm_ensure_range(pt_out_ptr, inner_len)) return -2;
	aes_bs_key ks;
	aes128_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	uint8_t *pt = (uint8_t *)(uintptr_t)pt_out_ptr;
	if (tls13_aesgcm_open_ks(&ks, (const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, rec, plen, pt) < 0) return -2;
	return strip_tls13_inner(pt, inner_len, out_ct_ptr, 5u + plen, 0x1301u);
}

HW_WASM_EXPORT("tls13_aes256gcm_seal_record")
int32_t tls13_aes256gcm_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr) {
	if (pt_len > 16384u) return -1;
	uint32_t total = 5u + pt_len + 17u;
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(pt_ptr, pt_len) ||
	    !hw_wasm_ensure_range(out_ptr, total)) {
		return -1;
	}
	aes_bs_key ks;
	aes256_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	return tls13_aesgcm_seal_ks(&ks, (const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, (uint8_t)content_type,
	                            (const uint8_t *)(uintptr_t)pt_ptr, pt_len, (uint8_t *)(uintptr_t)out_ptr);
}

HW_WASM_EXPORT("tls13_aes256gcm_open_record")
int32_t tls13_aes256gcm_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr) {
	if (rec_len < 5u) return -1;
	if (!hw_wasm_in_bounds(key_ptr, 32u) || !hw_wasm_in_bounds(iv_ptr, 12u) || !hw_wasm_in_bounds(rec_ptr, rec_len)) {
		return -2;
	}
	const uint8_t *rec = (const uint8_t *)(uintptr_t)rec_ptr;
	uint32_t plen = ((uint32_t)rec[3] << 8) | (uint32_t)rec[4];
	if (rec[0] != 0x17 || rec[1] != 0x03 || rec[2] != 0x03 || plen < 17u || plen > HW_WASM_MAX_TLS_REC) return -2;
	if (rec_len < 5u + plen) return -1;
	uint32_t inner_len = plen - 16u;
	if (!hw_wasm_ensure_range(pt_out_ptr, inner_len)) return -2;
	aes_bs_key ks;
	aes256_expand_key((const uint8_t *)(uintptr_t)key_ptr, &ks);
	uint8_t *pt = (uint8_t *)(uintptr_t)pt_out_ptr;
	if (tls13_aesgcm_open_ks(&ks, (const uint8_t *)(uintptr_t)iv_ptr, seq_lo, seq_hi, rec, plen, pt) < 0) return -2;
	return strip_tls13_inner(pt, inner_len, out_ct_ptr, 5u + plen, 0x1302u);
}

// ===========================================================================
// 6. Internal Raw Helpers Shared With hw_wasm_tls.c
// ===========================================================================

void hw_wasm_wipe(void *p, size_t n) {
	uint8_t *b = (uint8_t *)p;
	while (n >= 8u && (((uintptr_t)b & 7u) == 0u)) {
		*(volatile uint64_t *)b = 0;
		b += 8u;
		n -= 8u;
	}
	volatile uint8_t *v = (volatile uint8_t *)b;
	while (n--) *v++ = 0;
}

int hw_wasm_chacha20_raw(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t *in,
                         uint32_t len, uint8_t *out) {
	return chacha20_xor_raw(key, counter, nonce, in, len, out);
}

void hw_wasm_sha256_raw(const uint8_t *in, uint32_t len, uint8_t out[32]) {
	sha256_ctx s;
	sha256_init(&s);
	sha256_update(&s, in, len);
	sha256_final(&s, out);
}

void hw_wasm_hmac_sha256_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]) {
	hmac_sha256_raw(key, key_len, msg, msg_len, out);
}

void hw_wasm_sha384_raw(const uint8_t *in, uint32_t len, uint8_t out[48]) {
	sha384_ctx s;
	sha384_init(&s);
	sha384_update(&s, in, len);
	sha384_final(&s, out);
}

void hw_wasm_hmac_sha384_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[48]) {
	hmac_sha384_raw(key, key_len, msg, msg_len, out);
}

int hw_wasm_hkdf_expand_label_raw(const uint8_t secret[32], const char *label, size_t label_len, const uint8_t *ctx,
                                  size_t ctx_len, uint8_t *out, size_t out_len) {
	if (label_len > 249u || ctx_len > 255u || out_len > 255u) return -1;
	uint8_t info[2 + 1 + 6 + 249 + 1 + 255];
	uint32_t pos = 0;
	info[pos++] = (uint8_t)(out_len >> 8);
	info[pos++] = (uint8_t)out_len;
	info[pos++] = (uint8_t)(6u + label_len);
	__builtin_memcpy(info + pos, "tls13 ", 6);
	pos += 6;
	if (label_len) {
		__builtin_memcpy(info + pos, label, label_len);
		pos += (uint32_t)label_len;
	}
	info[pos++] = (uint8_t)ctx_len;
	if (ctx_len) {
		__builtin_memcpy(info + pos, ctx, ctx_len);
		pos += (uint32_t)ctx_len;
	}
	uint8_t prev[32];
	size_t done = 0;
	uint8_t ctr = 1;
	while (done < out_len) {
		uint8_t msg[32 + sizeof(info) + 1];
		size_t mlen = 0;
		if (ctr > 1) {
			__builtin_memcpy(msg, prev, 32);
			mlen = 32;
		}
		__builtin_memcpy(msg + mlen, info, pos);
		mlen += pos;
		msg[mlen++] = ctr++;
		hmac_sha256_raw(secret, 32u, msg, mlen, prev);
		size_t take = out_len - done;
		if (take > 32u) take = 32u;
		__builtin_memcpy(out + done, prev, take);
		done += take;
	}
	hw_wasm_wipe(prev, sizeof(prev));
	return 0;
}

int32_t hw_wasm_tls13_seal_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq, uint8_t ctype,
                               const uint8_t *pt, uint32_t pt_len, uint8_t *out) {
	if (pt_len > 16384u) return -1;
	uint32_t inner_len = pt_len + 1u;
	uint32_t rec_payload = inner_len + 16u;
	uint32_t total = 5u + rec_payload;
	uint8_t nonce[12];
	make_tls13_nonce(iv, (uint32_t)seq, (uint32_t)(seq >> 32), nonce);
	if (cipher == 0x1303u) {
		uint32_t full = pt_len & ~63u;
		uint32_t tail_len = pt_len - full;
		uint8_t tail[64];
		if (tail_len) __builtin_memcpy(tail, pt + full, tail_len);
		tail[tail_len] = ctype;
		if (full && chacha20_xor_raw(key, 1u, nonce, pt, full, out + 5) != 0) return -1;
		if (chacha20_xor_raw(key, 1u + (full >> 6), nonce, tail, tail_len + 1u, out + 5u + full) != 0) return -1;
		out[0] = 0x17;
		out[1] = 0x03;
		out[2] = 0x03;
		out[3] = (uint8_t)(rec_payload >> 8);
		out[4] = (uint8_t)rec_payload;
		chacha20_poly1305_tag(key, nonce, out, 5u, out + 5, inner_len, out + 5u + inner_len);
		return (int32_t)total;
	}
	if (cipher == 0x1301u || cipher == 0x1302u) {
		aes_bs_key ks;
		if (cipher == 0x1301u) {
			aes128_expand_key(key, &ks);
		} else {
			aes256_expand_key(key, &ks);
		}
		return tls13_aesgcm_seal_ks(&ks, iv, (uint32_t)seq, (uint32_t)(seq >> 32), ctype, pt, pt_len, out);
	}
	return -1;
}

int32_t hw_wasm_tls13_open_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq,
                               const uint8_t *rec, uint32_t rec_len, uint8_t *pt_out, uint8_t *out_ct,
                               uint32_t *out_consumed) {
	if (rec_len < 5u) return -1;
	uint32_t plen = ((uint32_t)rec[3] << 8) | (uint32_t)rec[4];
	if (rec[0] != 0x17 || rec[1] != 0x03 || rec[2] != 0x03 || plen < 17u || plen > HW_WASM_MAX_TLS_REC) return -2;
	if (rec_len < 5u + plen) return -1;
	uint32_t inner_len = plen - 16u;
	uint8_t nonce[12], calc[16];
	make_tls13_nonce(iv, (uint32_t)seq, (uint32_t)(seq >> 32), nonce);
	if (cipher == 0x1303u) {
		chacha20_poly1305_tag(key, nonce, rec, 5u, rec + 5, inner_len, calc);
		if (!hw_wasm_ct_equal(calc, rec + 5u + inner_len, 16u)) {
			hw_wasm_zero(pt_out, inner_len);
			return -2;
		}
		if (chacha20_xor_raw(key, 1u, nonce, rec + 5, inner_len, pt_out) != 0) return -2;
	} else if (cipher == 0x1301u || cipher == 0x1302u) {
		aes_bs_key ks;
		if (cipher == 0x1301u) {
			aes128_expand_key(key, &ks);
		} else {
			aes256_expand_key(key, &ks);
		}
		if (tls13_aesgcm_open_ks(&ks, iv, (uint32_t)seq, (uint32_t)(seq >> 32), rec, plen, pt_out) < 0) return -2;
	} else {
		return -2;
	}
	uint32_t i = inner_len;
	while (i > 0 && pt_out[i - 1u] == 0) i--;
	if (i == 0) {
		hw_wasm_zero(pt_out, inner_len);
		return -2;
	}
	if (out_ct) *out_ct = pt_out[i - 1u];
	if (out_consumed) *out_consumed = 5u + plen;
	return (int32_t)(i - 1u);
}

static int tls12_is_aes256(uint16_t cipher) {
	return cipher == 0x009du || cipher == 0xc030u || cipher == 0xc02cu;
}

int32_t hw_wasm_tls12_seal_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq, uint8_t ctype,
                               const uint8_t *pt, uint32_t pt_len, uint8_t *out) {
	if (pt_len > 16384u) return -1;
	uint8_t aad[13];
	hw_wasm_put_be64(aad, seq);
	aad[8] = ctype;
	aad[9] = 0x03;
	aad[10] = 0x03;
	aad[11] = (uint8_t)(pt_len >> 8);
	aad[12] = (uint8_t)pt_len;
	if (cipher == 0xcca8u) {
		uint8_t nonce[12];
		make_tls13_nonce(iv, (uint32_t)seq, (uint32_t)(seq >> 32), nonce);
		uint32_t rec_len = pt_len + 16u;
		out[0] = ctype;
		out[1] = 0x03;
		out[2] = 0x03;
		out[3] = (uint8_t)(rec_len >> 8);
		out[4] = (uint8_t)rec_len;
		if (chacha20_xor_raw(key, 1u, nonce, pt, pt_len, out + 5u) != 0) return -1;
		chacha20_poly1305_tag(key, nonce, aad, 13u, out + 5u, pt_len, out + 5u + pt_len);
		return (int32_t)(5u + rec_len);
	}
	uint8_t nonce[12];
	__builtin_memcpy(nonce, iv, 4u);
	hw_wasm_put_be64(nonce + 4u, seq);
	uint32_t rec_len = 8u + pt_len + 16u;
	out[0] = ctype;
	out[1] = 0x03;
	out[2] = 0x03;
	out[3] = (uint8_t)(rec_len >> 8);
	out[4] = (uint8_t)rec_len;
	__builtin_memcpy(out + 5u, nonce + 4u, 8u);
	aes_bs_key ks;
	if (tls12_is_aes256(cipher)) {
		aes256_expand_key(key, &ks);
	} else {
		aes128_expand_key(key, &ks);
	}
	(void)aesgcm_seal_ks(&ks, nonce, aad, 13u, pt, pt_len, out + 13u, out + 13u + pt_len);
	return (int32_t)(5u + rec_len);
}

int32_t hw_wasm_tls12_open_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq,
                               const uint8_t *rec, uint32_t rec_len, uint8_t *pt_out, uint8_t *out_ct,
                               uint32_t *out_consumed) {
	if (rec_len < 5u) return -1;
	uint8_t rtype = rec[0];
	if (rec[1] != 0x03 || rec[2] != 0x03) return -2;
	if (rtype != 0x15 && rtype != 0x16 && rtype != 0x17) return -2;
	uint32_t plen = ((uint32_t)rec[3] << 8) | (uint32_t)rec[4];
	if (plen > HW_WASM_MAX_TLS_REC) return -2;
	if (rec_len < 5u + plen) return -1;
	if (cipher == 0xcca8u) {
		if (plen < 16u) return -2;
		uint32_t ct_len = plen - 16u;
		uint8_t aad[13], nonce[12], calc[16];
		hw_wasm_put_be64(aad, seq);
		aad[8] = rtype;
		aad[9] = 0x03;
		aad[10] = 0x03;
		aad[11] = (uint8_t)(ct_len >> 8);
		aad[12] = (uint8_t)ct_len;
		make_tls13_nonce(iv, (uint32_t)seq, (uint32_t)(seq >> 32), nonce);
		chacha20_poly1305_tag(key, nonce, aad, 13u, rec + 5u, ct_len, calc);
		if (!hw_wasm_ct_equal(calc, rec + 5u + ct_len, 16u)) {
			hw_wasm_zero(pt_out, ct_len);
			return -2;
		}
		if (chacha20_xor_raw(key, 1u, nonce, rec + 5u, ct_len, pt_out) != 0) return -2;
		if (out_ct) *out_ct = rtype;
		if (out_consumed) *out_consumed = 5u + plen;
		return (int32_t)ct_len;
	}
	if (plen < 24u) return -2;
	uint32_t ct_len = plen - 24u;
	uint8_t aad[13], nonce[12];
	hw_wasm_put_be64(aad, seq);
	aad[8] = rtype;
	aad[9] = 0x03;
	aad[10] = 0x03;
	aad[11] = (uint8_t)(ct_len >> 8);
	aad[12] = (uint8_t)ct_len;
	__builtin_memcpy(nonce, iv, 4u);
	__builtin_memcpy(nonce + 4u, rec + 5u, 8u);
	aes_bs_key ks;
	if (tls12_is_aes256(cipher)) {
		aes256_expand_key(key, &ks);
	} else {
		aes128_expand_key(key, &ks);
	}
	if (aesgcm_open_ks(&ks, nonce, aad, 13u, rec + 13u, ct_len, rec + 13u + ct_len, pt_out) != 0) return -2;
	if (out_ct) *out_ct = rtype;
	if (out_consumed) *out_consumed = 5u + plen;
	return (int32_t)ct_len;
}

// ===========================================================================
// 7. Keccak-f[1600], SHA3-256, SHA3-512, SHAKE128, SHAKE256 (FIPS 202)
// ===========================================================================

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static inline uint64_t rotl64(uint64_t x, unsigned n) {
	return (x << n) | (x >> (64u - n));
}

static __attribute__((minsize, noinline)) void keccak_f1600(uint64_t st[25]) {
	static const uint64_t rc[24] = {
	    0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull,
	    0x000000000000808bull, 0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull,
	    0x000000000000008aull, 0x0000000000000088ull, 0x0000000080008009ull, 0x000000008000000aull,
	    0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull, 0x8000000000008003ull,
	    0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
	    0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull,
	};
	uint64_t a00 = st[0], a01 = st[1], a02 = st[2], a03 = st[3], a04 = st[4];
	uint64_t a05 = st[5], a06 = st[6], a07 = st[7], a08 = st[8], a09 = st[9];
	uint64_t a10 = st[10], a11 = st[11], a12 = st[12], a13 = st[13], a14 = st[14];
	uint64_t a15 = st[15], a16 = st[16], a17 = st[17], a18 = st[18], a19 = st[19];
	uint64_t a20 = st[20], a21 = st[21], a22 = st[22], a23 = st[23], a24 = st[24];
	for (int round = 0; round < 24; round++) {
		uint64_t c0 = a00 ^ a05 ^ a10 ^ a15 ^ a20;
		uint64_t c1 = a01 ^ a06 ^ a11 ^ a16 ^ a21;
		uint64_t c2 = a02 ^ a07 ^ a12 ^ a17 ^ a22;
		uint64_t c3 = a03 ^ a08 ^ a13 ^ a18 ^ a23;
		uint64_t c4 = a04 ^ a09 ^ a14 ^ a19 ^ a24;
		uint64_t d0 = c4 ^ rotl64(c1, 1u);
		uint64_t d1 = c0 ^ rotl64(c2, 1u);
		uint64_t d2 = c1 ^ rotl64(c3, 1u);
		uint64_t d3 = c2 ^ rotl64(c4, 1u);
		uint64_t d4 = c3 ^ rotl64(c0, 1u);
		a00 ^= d0; a05 ^= d0; a10 ^= d0; a15 ^= d0; a20 ^= d0;
		a01 ^= d1; a06 ^= d1; a11 ^= d1; a16 ^= d1; a21 ^= d1;
		a02 ^= d2; a07 ^= d2; a12 ^= d2; a17 ^= d2; a22 ^= d2;
		a03 ^= d3; a08 ^= d3; a13 ^= d3; a18 ^= d3; a23 ^= d3;
		a04 ^= d4; a09 ^= d4; a14 ^= d4; a19 ^= d4; a24 ^= d4;

		uint64_t b00 = a00;
		uint64_t b10 = rotl64(a01, 1u);
		uint64_t b07 = rotl64(a10, 3u);
		uint64_t b11 = rotl64(a07, 6u);
		uint64_t b17 = rotl64(a11, 10u);
		uint64_t b18 = rotl64(a17, 15u);
		uint64_t b03 = rotl64(a18, 21u);
		uint64_t b05 = rotl64(a03, 28u);
		uint64_t b16 = rotl64(a05, 36u);
		uint64_t b08 = rotl64(a16, 45u);
		uint64_t b21 = rotl64(a08, 55u);
		uint64_t b24 = rotl64(a21, 2u);
		uint64_t b04 = rotl64(a24, 14u);
		uint64_t b15 = rotl64(a04, 27u);
		uint64_t b23 = rotl64(a15, 41u);
		uint64_t b19 = rotl64(a23, 56u);
		uint64_t b13 = rotl64(a19, 8u);
		uint64_t b12 = rotl64(a13, 25u);
		uint64_t b02 = rotl64(a12, 43u);
		uint64_t b20 = rotl64(a02, 62u);
		uint64_t b14 = rotl64(a20, 18u);
		uint64_t b22 = rotl64(a14, 39u);
		uint64_t b09 = rotl64(a22, 61u);
		uint64_t b06 = rotl64(a09, 20u);
		uint64_t b01 = rotl64(a06, 44u);

		a00 = b00 ^ ((~b01) & b02) ^ rc[round];
		a01 = b01 ^ ((~b02) & b03);
		a02 = b02 ^ ((~b03) & b04);
		a03 = b03 ^ ((~b04) & b00);
		a04 = b04 ^ ((~b00) & b01);
		a05 = b05 ^ ((~b06) & b07);
		a06 = b06 ^ ((~b07) & b08);
		a07 = b07 ^ ((~b08) & b09);
		a08 = b08 ^ ((~b09) & b05);
		a09 = b09 ^ ((~b05) & b06);
		a10 = b10 ^ ((~b11) & b12);
		a11 = b11 ^ ((~b12) & b13);
		a12 = b12 ^ ((~b13) & b14);
		a13 = b13 ^ ((~b14) & b10);
		a14 = b14 ^ ((~b10) & b11);
		a15 = b15 ^ ((~b16) & b17);
		a16 = b16 ^ ((~b17) & b18);
		a17 = b17 ^ ((~b18) & b19);
		a18 = b18 ^ ((~b19) & b15);
		a19 = b19 ^ ((~b15) & b16);
		a20 = b20 ^ ((~b21) & b22);
		a21 = b21 ^ ((~b22) & b23);
		a22 = b22 ^ ((~b23) & b24);
		a23 = b23 ^ ((~b24) & b20);
		a24 = b24 ^ ((~b20) & b21);
	}
	st[0] = a00; st[1] = a01; st[2] = a02; st[3] = a03; st[4] = a04;
	st[5] = a05; st[6] = a06; st[7] = a07; st[8] = a08; st[9] = a09;
	st[10] = a10; st[11] = a11; st[12] = a12; st[13] = a13; st[14] = a14;
	st[15] = a15; st[16] = a16; st[17] = a17; st[18] = a18; st[19] = a19;
	st[20] = a20; st[21] = a21; st[22] = a22; st[23] = a23; st[24] = a24;
}

typedef struct {
	uint64_t st[25];
	uint32_t rate;
	uint32_t pos;
} keccak_ctx;

static void keccak_init(keccak_ctx *c, uint32_t rate) {
	hw_wasm_zero(c, sizeof(*c));
	c->rate = rate;
}

static void keccak_absorb(keccak_ctx *c, const uint8_t *in, size_t len) {
	uint8_t *b = (uint8_t *)c->st;
	for (size_t i = 0; i < len; i++) {
		b[c->pos++] ^= in[i];
		if (c->pos == c->rate) {
			keccak_f1600(c->st);
			c->pos = 0;
		}
	}
}

static void keccak_finalize(keccak_ctx *c, uint8_t ds) {
	uint8_t *b = (uint8_t *)c->st;
	b[c->pos] ^= ds;
	b[c->rate - 1u] ^= 0x80u;
	keccak_f1600(c->st);
	c->pos = 0;
}

static void keccak_squeeze(keccak_ctx *c, uint8_t *out, size_t len) {
	uint8_t *b = (uint8_t *)c->st;
	for (size_t i = 0; i < len; i++) {
		if (c->pos == c->rate) {
			keccak_f1600(c->st);
			c->pos = 0;
		}
		out[i] = b[c->pos++];
	}
}

static void keccak_oneshot(uint32_t rate, uint8_t ds, const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
	keccak_ctx c;
	keccak_init(&c, rate);
	keccak_absorb(&c, in, in_len);
	keccak_finalize(&c, ds);
	keccak_squeeze(&c, out, out_len);
	hw_wasm_wipe(&c, sizeof(c));
}

void hw_wasm_sha3_256_raw(const uint8_t *in, size_t in_len, uint8_t out[32]) {
	keccak_oneshot(136u, 0x06u, in, in_len, out, 32u);
}

void hw_wasm_sha3_512_raw(const uint8_t *in, size_t in_len, uint8_t out[64]) {
	keccak_oneshot(72u, 0x06u, in, in_len, out, 64u);
}

void hw_wasm_shake128_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
	keccak_oneshot(168u, 0x1fu, in, in_len, out, out_len);
}

void hw_wasm_shake256_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
	keccak_oneshot(136u, 0x1fu, in, in_len, out, out_len);
}

HW_WASM_EXPORT("sha3_256_hash")
int32_t sha3_256_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, 32u)) return -1;
	hw_wasm_sha3_256_raw((const uint8_t *)(uintptr_t)in_ptr, in_len, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("sha3_512_hash")
int32_t sha3_512_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, 64u)) return -1;
	hw_wasm_sha3_512_raw((const uint8_t *)(uintptr_t)in_ptr, in_len, (uint8_t *)(uintptr_t)out_ptr);
	return 0;
}

HW_WASM_EXPORT("shake128_xof")
int32_t shake128_xof(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr, uint32_t out_len) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, out_len)) return -1;
	hw_wasm_shake128_raw((const uint8_t *)(uintptr_t)in_ptr, in_len, (uint8_t *)(uintptr_t)out_ptr, out_len);
	return 0;
}

HW_WASM_EXPORT("shake256_xof")
int32_t shake256_xof(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr, uint32_t out_len) {
	if (!hw_wasm_in_bounds(in_ptr, in_len) || !hw_wasm_ensure_range(out_ptr, out_len)) return -1;
	hw_wasm_shake256_raw((const uint8_t *)(uintptr_t)in_ptr, in_len, (uint8_t *)(uintptr_t)out_ptr, out_len);
	return 0;
}

// ===========================================================================
// 8. FIPS 203 ML-KEM-768 (k=3, n=256, q=3329, eta1=eta2=2, du=10, dv=4)
// ===========================================================================

#define MLKEM_Q    3329
#define MLKEM_QINV (-3327)
#define MLKEM_K    3

static const int16_t MLKEM_ZETAS[128] = {
    -1044, -758,  -359,  -1517, 1493,  1422,  287,   202,   -171,  622,   1577,  182,   962,   -1202, -1474, 1468,
    573,   -1325, 264,   383,   -829,  1458,  -1602, -130,  -681,  1017,  732,   608,   -1542, 411,   -205,  -1571,
    1223,  652,   -552,  1015,  -1293, 1491,  -282,  -1544, 516,   -8,    -320,  -666,  -1618, -1162, 126,   1469,
    -853,  -90,   -271,  830,   107,   -1421, -247,  -951,  -398,  961,   -1508, -725,  448,   -1065, 677,   -1275,
    -1103, 430,   555,   843,   -1251, 871,   1550,  105,   422,   587,   177,   -235,  -291,  -460,  1574,  1653,
    -246,  778,   1159,  -147,  -777,  1483,  -602,  1119,  -1590, 644,   -872,  349,   418,   329,   -156,  -75,
    817,   1097,  603,   610,   1322,  -1285, -1465, 384,   -1215, -136,  1218,  -1335, -874,  220,   -1187, -1659,
    -1185, -1530, -1278, 794,   -1510, -854,  -870,  478,   -108,  -308,  996,   991,   958,   -1460, 1522,  1628,
};

typedef struct {
	int16_t c[256];
} mlkem_poly;

static inline int16_t mlkem_mont_red(int32_t a) {
	int16_t t = (int16_t)((int16_t)a * MLKEM_QINV);
	return (int16_t)((a - (int32_t)t * MLKEM_Q) >> 16);
}

static inline int16_t mlkem_barrett_red(int16_t a) {
	const int32_t v = ((1 << 26) + MLKEM_Q / 2) / MLKEM_Q;
	int16_t t = (int16_t)((v * a + (1 << 25)) >> 26);
	return (int16_t)(a - t * MLKEM_Q);
}

static inline int16_t mlkem_fqmul(int16_t a, int16_t b) {
	return mlkem_mont_red((int32_t)a * b);
}

static inline int16_t mlkem_csubq(int16_t a) {
	a = (int16_t)(a - MLKEM_Q);
	a = (int16_t)(a + ((a >> 15) & MLKEM_Q));
	return a;
}

static void mlkem_poly_reduce(mlkem_poly *r) {
	for (int i = 0; i < 256; i++) r->c[i] = mlkem_barrett_red(r->c[i]);
}

static void mlkem_poly_add(mlkem_poly *r, const mlkem_poly *a, const mlkem_poly *b) {
	for (int i = 0; i < 256; i++) r->c[i] = (int16_t)(a->c[i] + b->c[i]);
}

static void mlkem_poly_sub(mlkem_poly *r, const mlkem_poly *a, const mlkem_poly *b) {
	for (int i = 0; i < 256; i++) r->c[i] = (int16_t)(a->c[i] - b->c[i]);
}

static inline v128_t mlkem_i16x8_mulhi(v128_t a, v128_t b) {
	v128_t lo = wasm_i32x4_extmul_low_i16x8(a, b);
	v128_t hi = wasm_i32x4_extmul_high_i16x8(a, b);
	return wasm_i16x8_shuffle(lo, hi, 1, 3, 5, 7, 9, 11, 13, 15);
}

static inline v128_t mlkem_fqmul_v8(v128_t a, v128_t b) {
	const v128_t qv = wasm_i16x8_splat(MLKEM_Q);
	const v128_t qinv = wasm_i16x8_splat(MLKEM_QINV);
	v128_t lo = wasm_i16x8_mul(a, b);
	v128_t hi = mlkem_i16x8_mulhi(a, b);
	v128_t t = wasm_i16x8_mul(lo, qinv);
	return wasm_i16x8_sub(hi, mlkem_i16x8_mulhi(t, qv));
}

static inline v128_t mlkem_barrett_v8(v128_t a) {
	const v128_t v = wasm_i16x8_splat(((1 << 26) + MLKEM_Q / 2) / MLKEM_Q);
	const v128_t qv = wasm_i16x8_splat(MLKEM_Q);
	const v128_t half = wasm_i32x4_splat(1 << 25);
	v128_t lo = wasm_i32x4_shr(wasm_i32x4_add(wasm_i32x4_extmul_low_i16x8(a, v), half), 26);
	v128_t hi = wasm_i32x4_shr(wasm_i32x4_add(wasm_i32x4_extmul_high_i16x8(a, v), half), 26);
	return wasm_i16x8_sub(a, wasm_i16x8_mul(wasm_i16x8_narrow_i32x4(lo, hi), qv));
}

static __attribute__((minsize, noinline)) void mlkem_ntt(mlkem_poly *r) {
	int k = 1;
	for (int len = 128; len >= 8; len >>= 1) {
		for (int start = 0; start < 256; start += 2 * len) {
			v128_t zv = wasm_i16x8_splat(MLKEM_ZETAS[k++]);
			for (int j = start; j < start + len; j += 8) {
				v128_t u = wasm_v128_load(r->c + j);
				v128_t v = wasm_v128_load(r->c + j + len);
				v128_t t = mlkem_fqmul_v8(zv, v);
				wasm_v128_store(r->c + j, wasm_i16x8_add(u, t));
				wasm_v128_store(r->c + j + len, wasm_i16x8_sub(u, t));
			}
		}
	}
	for (int start = 0; start < 256; start += 8) {
		v128_t zv = wasm_i16x8_splat(MLKEM_ZETAS[k++]);
		v128_t x = wasm_v128_load(r->c + start);
		v128_t hi = wasm_i64x2_shuffle(x, x, 1, 1);
		v128_t t = mlkem_fqmul_v8(zv, hi);
		wasm_v128_store(r->c + start, wasm_i64x2_shuffle(wasm_i16x8_add(x, t), wasm_i16x8_sub(x, t), 0, 2));
	}
	for (int start = 0; start < 256; start += 8) {
		int16_t z0 = MLKEM_ZETAS[k++], z1 = MLKEM_ZETAS[k++];
		v128_t zv = wasm_i16x8_make(z0, z0, z0, z0, z1, z1, z1, z1);
		v128_t x = wasm_v128_load(r->c + start);
		v128_t v = wasm_i32x4_shuffle(x, x, 1, 1, 3, 3);
		v128_t lo = wasm_i32x4_shuffle(x, x, 0, 0, 2, 2);
		v128_t t = mlkem_fqmul_v8(zv, v);
		v128_t out = wasm_i32x4_shuffle(wasm_i16x8_add(lo, t), wasm_i16x8_sub(lo, t), 0, 4, 2, 6);
		wasm_v128_store(r->c + start, mlkem_barrett_v8(out));
	}
}

static __attribute__((minsize, noinline)) void mlkem_invntt(mlkem_poly *r) {
	int k = 127;
	for (int start = 0; start < 256; start += 8) {
		int16_t z0 = MLKEM_ZETAS[k--], z1 = MLKEM_ZETAS[k--];
		v128_t zv = wasm_i16x8_make(z0, z0, z0, z0, z1, z1, z1, z1);
		v128_t x = wasm_v128_load(r->c + start);
		v128_t lo = wasm_i32x4_shuffle(x, x, 0, 0, 2, 2);
		v128_t hi = wasm_i32x4_shuffle(x, x, 1, 1, 3, 3);
		v128_t sum = mlkem_barrett_v8(wasm_i16x8_add(lo, hi));
		v128_t dif = mlkem_fqmul_v8(zv, wasm_i16x8_sub(hi, lo));
		wasm_v128_store(r->c + start, wasm_i32x4_shuffle(sum, dif, 0, 4, 2, 6));
	}
	for (int start = 0; start < 256; start += 8) {
		v128_t zv = wasm_i16x8_splat(MLKEM_ZETAS[k--]);
		v128_t x = wasm_v128_load(r->c + start);
		v128_t lo = wasm_i64x2_shuffle(x, x, 0, 0);
		v128_t hi = wasm_i64x2_shuffle(x, x, 1, 1);
		v128_t sum = mlkem_barrett_v8(wasm_i16x8_add(lo, hi));
		v128_t dif = mlkem_fqmul_v8(zv, wasm_i16x8_sub(hi, lo));
		wasm_v128_store(r->c + start, wasm_i64x2_shuffle(sum, dif, 0, 2));
	}
	for (int len = 8; len <= 128; len <<= 1) {
		for (int start = 0; start < 256; start += 2 * len) {
			v128_t zv = wasm_i16x8_splat(MLKEM_ZETAS[k--]);
			for (int j = start; j < start + len; j += 8) {
				v128_t t = wasm_v128_load(r->c + j);
				v128_t v = wasm_v128_load(r->c + j + len);
				wasm_v128_store(r->c + j, mlkem_barrett_v8(wasm_i16x8_add(t, v)));
				wasm_v128_store(r->c + j + len, mlkem_fqmul_v8(zv, wasm_i16x8_sub(v, t)));
			}
		}
	}
	const v128_t f = wasm_i16x8_splat(1441);
	for (int i = 0; i < 256; i += 8) {
		wasm_v128_store(r->c + i, mlkem_fqmul_v8(wasm_v128_load(r->c + i), f));
	}
}

static __attribute__((minsize, noinline)) void mlkem_basemul_acc(mlkem_poly *r, const mlkem_poly *a, const mlkem_poly *b,
                                                                 int acc) {
	for (int i = 0; i < 64; i++) {
		int idx = 4 * i;
		int16_t z = MLKEM_ZETAS[64 + i];
		int16_t a0 = a->c[idx], a1 = a->c[idx + 1], b0 = b->c[idx], b1 = b->c[idx + 1];
		int16_t r0 = (int16_t)(mlkem_fqmul(mlkem_fqmul(a1, b1), z) + mlkem_fqmul(a0, b0));
		int16_t r1 = (int16_t)(mlkem_fqmul(a0, b1) + mlkem_fqmul(a1, b0));
		int16_t a2 = a->c[idx + 2], a3 = a->c[idx + 3], b2 = b->c[idx + 2], b3 = b->c[idx + 3];
		int16_t r2 = (int16_t)(mlkem_fqmul(mlkem_fqmul(a3, b3), (int16_t)-z) + mlkem_fqmul(a2, b2));
		int16_t r3 = (int16_t)(mlkem_fqmul(a2, b3) + mlkem_fqmul(a3, b2));
		if (acc) {
			r->c[idx] = (int16_t)(r->c[idx] + r0);
			r->c[idx + 1] = (int16_t)(r->c[idx + 1] + r1);
			r->c[idx + 2] = (int16_t)(r->c[idx + 2] + r2);
			r->c[idx + 3] = (int16_t)(r->c[idx + 3] + r3);
		} else {
			r->c[idx] = r0;
			r->c[idx + 1] = r1;
			r->c[idx + 2] = r2;
			r->c[idx + 3] = r3;
		}
	}
}

static void mlkem_tomont(mlkem_poly *r) {
	for (int i = 0; i < 256; i++) r->c[i] = mlkem_mont_red((int32_t)r->c[i] * 1353);
}

static void mlkem_sample_ntt(mlkem_poly *a, const uint8_t rho[32], uint8_t i, uint8_t j) {
	uint8_t seed[34];
	__builtin_memcpy(seed, rho, 32u);
	seed[32] = i;
	seed[33] = j;
	keccak_ctx c;
	keccak_init(&c, 168u);
	keccak_absorb(&c, seed, 34u);
	keccak_finalize(&c, 0x1fu);
	uint8_t buf[168];
	int ctr = 0;
	while (ctr < 256) {
		keccak_squeeze(&c, buf, 168u);
		for (int pos = 0; pos < 168 && ctr < 256; pos += 3) {
			uint16_t d1 = (uint16_t)((uint16_t)buf[pos] | (((uint16_t)buf[pos + 1] & 0x0fu) << 8));
			uint16_t d2 = (uint16_t)(((uint16_t)buf[pos + 1] >> 4) | ((uint16_t)buf[pos + 2] << 4));
			if (d1 < MLKEM_Q) a->c[ctr++] = (int16_t)d1;
			if (ctr < 256 && d2 < MLKEM_Q) a->c[ctr++] = (int16_t)d2;
		}
	}
	hw_wasm_wipe(&c, sizeof(c));
}

static void mlkem_sample_cbd2(mlkem_poly *r, const uint8_t sigma[32], uint8_t nonce) {
	uint8_t seed[33], buf[128];
	__builtin_memcpy(seed, sigma, 32u);
	seed[32] = nonce;
	hw_wasm_shake256_raw(seed, 33u, buf, 128u);
	for (int i = 0; i < 32; i++) {
		uint32_t t = hw_wasm_le32(buf + 4 * i);
		uint32_t d = t & 0x55555555u;
		d += (t >> 1) & 0x55555555u;
		for (int j = 0; j < 8; j++) {
			int16_t a = (int16_t)((d >> (4 * j)) & 3u);
			int16_t b = (int16_t)((d >> (4 * j + 2)) & 3u);
			r->c[8 * i + j] = (int16_t)(a - b);
		}
	}
	hw_wasm_wipe(seed, sizeof(seed));
	hw_wasm_wipe(buf, sizeof(buf));
}

static uint16_t mlkem_to_canon(int16_t x) {
	x = mlkem_barrett_red(x);
	x = (int16_t)(x + ((x >> 15) & MLKEM_Q));
	x = mlkem_csubq(x);
	return (uint16_t)x;
}

static void mlkem_encode12(uint8_t out[384], const mlkem_poly *a) {
	for (int i = 0; i < 128; i++) {
		uint16_t t0 = mlkem_to_canon(a->c[2 * i]);
		uint16_t t1 = mlkem_to_canon(a->c[2 * i + 1]);
		out[3 * i] = (uint8_t)t0;
		out[3 * i + 1] = (uint8_t)((t0 >> 8) | (t1 << 4));
		out[3 * i + 2] = (uint8_t)(t1 >> 4);
	}
}

static void mlkem_decode12(mlkem_poly *r, const uint8_t in[384]) {
	for (int i = 0; i < 128; i++) {
		r->c[2 * i] = (int16_t)((uint16_t)in[3 * i] | (((uint16_t)in[3 * i + 1] & 0x0fu) << 8));
		r->c[2 * i + 1] = (int16_t)(((uint16_t)in[3 * i + 1] >> 4) | ((uint16_t)in[3 * i + 2] << 4));
	}
}

static uint32_t mlkem_compress(int16_t x, unsigned d) {
	uint32_t u = mlkem_to_canon(x);
	return (((u << d) + 1664u) / 3329u) & ((1u << d) - 1u);
}

static int16_t mlkem_decompress(uint32_t y, unsigned d) {
	return (int16_t)((y * 3329u + (1u << (d - 1u))) >> d);
}

static void mlkem_poly_compress_10(uint8_t out[320], const mlkem_poly *a) {
	for (int i = 0; i < 64; i++) {
		uint32_t t0 = mlkem_compress(a->c[4 * i], 10u);
		uint32_t t1 = mlkem_compress(a->c[4 * i + 1], 10u);
		uint32_t t2 = mlkem_compress(a->c[4 * i + 2], 10u);
		uint32_t t3 = mlkem_compress(a->c[4 * i + 3], 10u);
		out[5 * i] = (uint8_t)t0;
		out[5 * i + 1] = (uint8_t)((t0 >> 8) | (t1 << 2));
		out[5 * i + 2] = (uint8_t)((t1 >> 6) | (t2 << 4));
		out[5 * i + 3] = (uint8_t)((t2 >> 4) | (t3 << 6));
		out[5 * i + 4] = (uint8_t)(t3 >> 2);
	}
}

static void mlkem_poly_decompress_10(mlkem_poly *r, const uint8_t in[320]) {
	for (int i = 0; i < 64; i++) {
		uint32_t b0 = in[5 * i], b1 = in[5 * i + 1], b2 = in[5 * i + 2], b3 = in[5 * i + 3], b4 = in[5 * i + 4];
		r->c[4 * i] = mlkem_decompress((b0 | (b1 << 8)) & 0x3ffu, 10u);
		r->c[4 * i + 1] = mlkem_decompress(((b1 >> 2) | (b2 << 6)) & 0x3ffu, 10u);
		r->c[4 * i + 2] = mlkem_decompress(((b2 >> 4) | (b3 << 4)) & 0x3ffu, 10u);
		r->c[4 * i + 3] = mlkem_decompress(((b3 >> 6) | (b4 << 2)) & 0x3ffu, 10u);
	}
}

static void mlkem_poly_compress_4(uint8_t out[128], const mlkem_poly *a) {
	for (int i = 0; i < 128; i++) {
		uint32_t t0 = mlkem_compress(a->c[2 * i], 4u);
		uint32_t t1 = mlkem_compress(a->c[2 * i + 1], 4u);
		out[i] = (uint8_t)(t0 | (t1 << 4));
	}
}

static void mlkem_poly_decompress_4(mlkem_poly *r, const uint8_t in[128]) {
	for (int i = 0; i < 128; i++) {
		r->c[2 * i] = mlkem_decompress(in[i] & 0x0fu, 4u);
		r->c[2 * i + 1] = mlkem_decompress(in[i] >> 4, 4u);
	}
}

static void mlkem_poly_tomsg(uint8_t msg[32], const mlkem_poly *a) {
	hw_wasm_zero(msg, 32u);
	for (int i = 0; i < 256; i++) {
		uint32_t t = mlkem_compress(a->c[i], 1u);
		msg[i >> 3] |= (uint8_t)(t << (i & 7));
	}
}

static void mlkem_poly_frommsg(mlkem_poly *r, const uint8_t msg[32]) {
	for (int i = 0; i < 256; i++) {
		uint32_t bit = (uint32_t)((msg[i >> 3] >> (i & 7)) & 1u);
		r->c[i] = (int16_t)(bit * 1665u); // round(q/2) = 1665
	}
}

static __attribute__((minsize, noinline)) void mlkem_kpke_encrypt(const uint8_t ek[1184], const uint8_t m[32],
                                                                  const uint8_t coins[32], uint8_t ct[1088]) {
	static mlkem_poly t[MLKEM_K], y[MLKEM_K], u[MLKEM_K], a, e, v, mpoly;
	const uint8_t *rho = ek + 1152u;
	for (int i = 0; i < MLKEM_K; i++) {
		mlkem_decode12(&t[i], ek + 384 * i);
		mlkem_sample_cbd2(&y[i], coins, (uint8_t)i);
		mlkem_ntt(&y[i]);
	}
	for (int i = 0; i < MLKEM_K; i++) {
		for (int j = 0; j < MLKEM_K; j++) {
			mlkem_sample_ntt(&a, rho, (uint8_t)i, (uint8_t)j); // A^T[i][j] = SampleNTT(rho, i, j)
			mlkem_basemul_acc(&u[i], &a, &y[j], j > 0);
		}
		mlkem_invntt(&u[i]);
		mlkem_sample_cbd2(&e, coins, (uint8_t)(MLKEM_K + i));
		mlkem_poly_add(&u[i], &u[i], &e);
		mlkem_poly_reduce(&u[i]);
		mlkem_poly_compress_10(ct + 320 * i, &u[i]);
	}
	for (int j = 0; j < MLKEM_K; j++) {
		mlkem_basemul_acc(&v, &t[j], &y[j], j > 0);
	}
	mlkem_invntt(&v);
	mlkem_sample_cbd2(&e, coins, (uint8_t)(2 * MLKEM_K));
	mlkem_poly_frommsg(&mpoly, m);
	mlkem_poly_add(&v, &v, &e);
	mlkem_poly_add(&v, &v, &mpoly);
	mlkem_poly_reduce(&v);
	mlkem_poly_compress_4(ct + 960u, &v);
	hw_wasm_wipe(y, sizeof(y));
	hw_wasm_wipe(&e, sizeof(e));
	hw_wasm_wipe(&v, sizeof(v));
	hw_wasm_wipe(&mpoly, sizeof(mpoly));
}

void hw_wasm_mlkem768_keygen_raw(const uint8_t d[32], const uint8_t z[32], uint8_t ek[1184], uint8_t dk[2400]) {
	uint8_t dk_in[33], buf[64];
	__builtin_memcpy(dk_in, d, 32u);
	dk_in[32] = (uint8_t)MLKEM_K;
	hw_wasm_sha3_512_raw(dk_in, 33u, buf);
	const uint8_t *rho = buf;
	const uint8_t *sigma = buf + 32u;
	static mlkem_poly s[MLKEM_K], a, t, e;
	for (int i = 0; i < MLKEM_K; i++) {
		mlkem_sample_cbd2(&s[i], sigma, (uint8_t)i);
		mlkem_ntt(&s[i]);
		mlkem_encode12(dk + 384 * i, &s[i]);
	}
	for (int i = 0; i < MLKEM_K; i++) {
		for (int j = 0; j < MLKEM_K; j++) {
			mlkem_sample_ntt(&a, rho, (uint8_t)j, (uint8_t)i); // A[i][j] = SampleNTT(rho, j, i)
			mlkem_basemul_acc(&t, &a, &s[j], j > 0);
		}
		mlkem_tomont(&t);
		mlkem_sample_cbd2(&e, sigma, (uint8_t)(MLKEM_K + i));
		mlkem_ntt(&e);
		mlkem_poly_add(&t, &t, &e);
		mlkem_poly_reduce(&t);
		mlkem_encode12(ek + 384 * i, &t);
	}
	__builtin_memcpy(ek + 1152u, rho, 32u);
	__builtin_memcpy(dk + 1152u, ek, 1184u);
	hw_wasm_sha3_256_raw(ek, 1184u, dk + 2336u);
	__builtin_memcpy(dk + 2368u, z, 32u);
	hw_wasm_wipe(dk_in, sizeof(dk_in));
	hw_wasm_wipe(buf, sizeof(buf));
	hw_wasm_wipe(s, sizeof(s));
	hw_wasm_wipe(&e, sizeof(e));
}

void hw_wasm_mlkem768_decaps_raw(const uint8_t dk[2400], const uint8_t ct[1088], uint8_t ss[32]) {
	const uint8_t *dk_pke = dk;
	const uint8_t *ek = dk + 1152u;
	const uint8_t *h_ek = dk + 2336u;
	const uint8_t *z = dk + 2368u;
	static mlkem_poly s, u, acc, v;
	for (int i = 0; i < MLKEM_K; i++) {
		mlkem_decode12(&s, dk_pke + 384 * i);
		mlkem_poly_decompress_10(&u, ct + 320 * i);
		mlkem_ntt(&u);
		mlkem_basemul_acc(&acc, &s, &u, i > 0);
	}
	mlkem_invntt(&acc);
	mlkem_poly_decompress_4(&v, ct + 960u);
	mlkem_poly_sub(&v, &v, &acc);
	mlkem_poly_reduce(&v);
	static uint8_t ct2[1088], j_in[32 + 1088];
	uint8_t mh[64], kr[64], kbar[32];
	mlkem_poly_tomsg(mh, &v);
	__builtin_memcpy(mh + 32u, h_ek, 32u);
	hw_wasm_sha3_512_raw(mh, 64u, kr);
	__builtin_memcpy(j_in, z, 32u);
	__builtin_memcpy(j_in + 32u, ct, 1088u);
	hw_wasm_shake256_raw(j_in, sizeof(j_in), kbar, 32u);
	mlkem_kpke_encrypt(ek, mh, kr + 32u, ct2);
	uint8_t fail = (uint8_t)(hw_wasm_ct_equal(ct, ct2, 1088u) ? 0u : 0xffu);
	for (int i = 0; i < 32; i++) ss[i] = (uint8_t)((kr[i] & ~fail) | (kbar[i] & fail));
	hw_wasm_wipe(&s, sizeof(s));
	hw_wasm_wipe(&acc, sizeof(acc));
	hw_wasm_wipe(&v, sizeof(v));
	hw_wasm_wipe(mh, sizeof(mh));
	hw_wasm_wipe(kr, sizeof(kr));
	hw_wasm_wipe(kbar, sizeof(kbar));
}

HW_WASM_EXPORT("mlkem768_keygen")
int32_t mlkem768_keygen(uint32_t d_ptr, uint32_t z_ptr, uint32_t ek_out_ptr, uint32_t dk_out_ptr) {
	if (!hw_wasm_in_bounds(d_ptr, 32u) || !hw_wasm_in_bounds(z_ptr, 32u) || !hw_wasm_ensure_range(ek_out_ptr, 1184u) ||
	    !hw_wasm_ensure_range(dk_out_ptr, 2400u)) {
		return -1;
	}
	hw_wasm_mlkem768_keygen_raw((const uint8_t *)(uintptr_t)d_ptr, (const uint8_t *)(uintptr_t)z_ptr,
	                            (uint8_t *)(uintptr_t)ek_out_ptr, (uint8_t *)(uintptr_t)dk_out_ptr);
	return 0;
}

HW_WASM_EXPORT("mlkem768_decaps")
int32_t mlkem768_decaps(uint32_t dk_ptr, uint32_t ct_ptr, uint32_t ss_out_ptr) {
	if (!hw_wasm_in_bounds(dk_ptr, 2400u) || !hw_wasm_in_bounds(ct_ptr, 1088u) ||
	    !hw_wasm_ensure_range(ss_out_ptr, 32u)) {
		return -1;
	}
	hw_wasm_mlkem768_decaps_raw((const uint8_t *)(uintptr_t)dk_ptr, (const uint8_t *)(uintptr_t)ct_ptr,
	                            (uint8_t *)(uintptr_t)ss_out_ptr);
	return 0;
}

// ===========================================================================
// 9. NIST P-256 (secp256r1) & P-384 (secp384r1) ECDHE (RCB15 complete, a=-3)
// ===========================================================================

#define EC_MAX_LIMBS 12u

typedef struct {
	uint32_t limbs;
	uint32_t nbytes;
	uint32_t p[EC_MAX_LIMBS];
	uint32_t n[EC_MAX_LIMBS];
	uint32_t rr[EC_MAX_LIMBS];
	uint32_t one[EC_MAX_LIMBS];
	uint32_t b[EC_MAX_LIMBS];
	uint32_t b3[EC_MAX_LIMBS];
	uint32_t gx[EC_MAX_LIMBS];
	uint32_t gy[EC_MAX_LIMBS];
	uint32_t pm2[EC_MAX_LIMBS];
} ec_curve;

static const ec_curve EC_P256 = {
    8u,
    32u,
    {0xffffffffu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0xffffffffu},
    {0xfc632551u, 0xf3b9cac2u, 0xa7179e84u, 0xbce6faadu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0xffffffffu},
    {0x00000003u, 0x00000000u, 0xffffffffu, 0xfffffffbu, 0xfffffffeu, 0xffffffffu, 0xfffffffdu, 0x00000004u},
    {0x00000001u, 0x00000000u, 0x00000000u, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xfffffffeu, 0x00000000u},
    {0x29c4bddfu, 0xd89cdf62u, 0x78843090u, 0xacf005cdu, 0xf7212ed6u, 0xe5a220abu, 0x04874834u, 0xdc30061du},
    {0x7d4e399fu, 0x89d69e26u, 0x698c91b2u, 0x06d01166u, 0xe5638c84u, 0xb0e66203u, 0x0d95d89cu, 0x94901259u},
    {0x18a9143cu, 0x79e730d4u, 0x5fedb601u, 0x75ba95fcu, 0x77622510u, 0x79fb732bu, 0xa53755c6u, 0x18905f76u},
    {0xce95560au, 0xddf25357u, 0xba19e45cu, 0x8b4ab8e4u, 0xdd21f325u, 0xd2e88688u, 0x25885d85u, 0x8571ff18u},
    {0xfffffffdu, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0xffffffffu},
};

static const ec_curve EC_P384 = {
    12u,
    48u,
    {0xffffffffu, 0x00000000u, 0x00000000u, 0xffffffffu, 0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
     0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    {0xccc52973u, 0xecec196au, 0x48b0a77au, 0x581a0db2u, 0xf4372ddfu, 0xc7634d81u, 0xffffffffu, 0xffffffffu,
     0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
    {0x00000001u, 0xfffffffeu, 0x00000000u, 0x00000002u, 0x00000000u, 0xfffffffeu, 0x00000000u, 0x00000002u,
     0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u},
    {0x00000001u, 0xffffffffu, 0xffffffffu, 0x00000000u, 0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u,
     0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u},
    {0x9d412dccu, 0x08118871u, 0x7a4c32ecu, 0xf729add8u, 0x1920022eu, 0x77f2209bu, 0x94938ae2u, 0xe3374beeu,
     0x1f022094u, 0xb62b21f4u, 0x604fbff9u, 0xcd08114bu},
    {0xd7c38966u, 0x18349952u, 0x6ee498c4u, 0xe57d098bu, 0x4b60068eu, 0x67d661d1u, 0xbdbaa0a7u, 0xa9a5e3cbu,
     0x5d0661beu, 0x228165dcu, 0x20ef3fedu, 0x671833e2u},
    {0x49c0b528u, 0x3dd07566u, 0xa0d6ce38u, 0x20e378e2u, 0x541b4d6eu, 0x879c3afcu, 0x59a30effu, 0x64548684u,
     0x614ede2bu, 0x812ff723u, 0x299e1513u, 0x4d3aadc2u},
    {0x4b03a4feu, 0x23043dadu, 0x7bb4a9acu, 0xa1bfa8bfu, 0x2e83b050u, 0x8bade756u, 0x68f4ffd9u, 0xc6c35219u,
     0x3969a840u, 0xdd800226u, 0x5a15c5e9u, 0x2b78abc2u},
    {0xfffffffdu, 0x00000000u, 0x00000000u, 0xffffffffu, 0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
     0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
};

static int ec_is_zero(const uint32_t *a, uint32_t L) {
	uint32_t acc = 0;
	for (uint32_t i = 0; i < L; i++) acc |= a[i];
	return acc == 0;
}

static int ec_gte(const uint32_t *a, const uint32_t *b, uint32_t L) {
	for (uint32_t i = L; i > 0; i--) {
		if (a[i - 1u] != b[i - 1u]) return a[i - 1u] > b[i - 1u];
	}
	return 1;
}

static void ec_from_be(uint32_t *out, uint32_t L, const uint8_t *be, uint32_t len) {
	hw_wasm_zero(out, L * sizeof(uint32_t));
	for (uint32_t i = 0; i < len; i++) {
		out[i >> 2] |= (uint32_t)be[len - 1u - i] << ((i & 3u) << 3);
	}
}

static void ec_to_be(const uint32_t *in, uint8_t *be, uint32_t len) {
	for (uint32_t i = 0; i < len; i++) {
		be[len - 1u - i] = (uint8_t)(in[i >> 2] >> ((i & 3u) << 3));
	}
}

static void ec_cselect(uint32_t *r, const uint32_t *a, const uint32_t *b, uint32_t cond, uint32_t L) {
	uint32_t mask = 0u - (cond & 1u);
	for (uint32_t i = 0; i < L; i++) r[i] = (a[i] & ~mask) | (b[i] & mask);
}

static __attribute__((minsize, noinline)) void ec_fadd(uint32_t *r, const uint32_t *a, const uint32_t *b,
                                                       const ec_curve *cv) {
	uint32_t L = cv->limbs, tmp[EC_MAX_LIMBS];
	uint64_t carry = 0;
	for (uint32_t i = 0; i < L; i++) {
		uint64_t s = (uint64_t)a[i] + b[i] + carry;
		r[i] = (uint32_t)s;
		carry = s >> 32;
	}
	uint64_t br = 0;
	for (uint32_t i = 0; i < L; i++) {
		uint64_t d = (uint64_t)r[i] - cv->p[i] - br;
		tmp[i] = (uint32_t)d;
		br = (d >> 63) & 1ull;
	}
	uint32_t take = (uint32_t)(carry | (1ull - br));
	ec_cselect(r, r, tmp, take, L);
}

static __attribute__((minsize, noinline)) void ec_fsub(uint32_t *r, const uint32_t *a, const uint32_t *b,
                                                       const ec_curve *cv) {
	uint32_t L = cv->limbs, tmp[EC_MAX_LIMBS];
	uint64_t br = 0;
	for (uint32_t i = 0; i < L; i++) {
		uint64_t d = (uint64_t)a[i] - b[i] - br;
		r[i] = (uint32_t)d;
		br = (d >> 63) & 1ull;
	}
	uint64_t carry = 0;
	for (uint32_t i = 0; i < L; i++) {
		uint64_t s = (uint64_t)r[i] + cv->p[i] + carry;
		tmp[i] = (uint32_t)s;
		carry = s >> 32;
	}
	ec_cselect(r, r, tmp, (uint32_t)br, L);
}

// CIOS Montgomery multiplication mod p (both P-256 and P-384 have n0inv = 1 since p[0] = 0xffffffff).
static __attribute__((noinline)) void ec_fmul(uint32_t *r, const uint32_t *a, const uint32_t *b, const ec_curve *cv) {
	if (cv->limbs == 8u) {
		uint32_t t[10] = {0};
		for (uint32_t i = 0; i < 8u; i++) {
			uint64_t ai = a[i];
			uint64_t c = 0;
			uint64_t u;
			u = (uint64_t)t[0] + ai * b[0]; t[0] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[1] + ai * b[1] + c; t[1] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[2] + ai * b[2] + c; t[2] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[3] + ai * b[3] + c; t[3] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[4] + ai * b[4] + c; t[4] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[5] + ai * b[5] + c; t[5] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[6] + ai * b[6] + c; t[6] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[7] + ai * b[7] + c; t[7] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[8] + c; t[8] = (uint32_t)u; t[9] = (uint32_t)(u >> 32);

			// P-256 reduction: p = {-1, -1, -1, 0, 0, 0, 1, -1}, zero multiplications.
			uint64_t m = t[0];
			uint64_t mp = (m << 32) - m;
			c = (m + mp) >> 32;
			u = (uint64_t)t[1] + mp + c; t[0] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[2] + mp + c; t[1] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[3] + c;      t[2] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[4] + c;      t[3] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[5] + c;      t[4] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[6] + m + c;  t[5] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[7] + mp + c; t[6] = (uint32_t)u; c = u >> 32;
			u = (uint64_t)t[8] + c;      t[7] = (uint32_t)u;
			t[8] = t[9] + (uint32_t)(u >> 32);
		}
		uint32_t sub[8];
		uint64_t br = 0;
		for (uint32_t i = 0; i < 8u; i++) {
			uint64_t d = (uint64_t)t[i] - cv->p[i] - br;
			sub[i] = (uint32_t)d;
			br = (d >> 63) & 1ull;
		}
		ec_cselect(r, t, sub, (uint32_t)(t[8] | (1ull - br)), 8u);
		return;
	}
	// P-384 CIOS Montgomery multiply: p = {-1,0,0,-1,-2,-1,-1,-1,-1,-1,-1,-1}, n0inv = 1, zero muls in reduction.
	uint32_t t[14] = {0}, sub[12];
	for (uint32_t i = 0; i < 12u; i++) {
		uint64_t ai = a[i], c, u;
		u = (uint64_t)t[0] + ai * b[0];      t[0] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[1] + ai * b[1] + c;  t[1] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[2] + ai * b[2] + c;  t[2] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[3] + ai * b[3] + c;  t[3] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[4] + ai * b[4] + c;  t[4] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[5] + ai * b[5] + c;  t[5] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[6] + ai * b[6] + c;  t[6] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[7] + ai * b[7] + c;  t[7] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[8] + ai * b[8] + c;  t[8] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[9] + ai * b[9] + c;  t[9] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[10] + ai * b[10] + c; t[10] = (uint32_t)u; c = u >> 32;
		u = (uint64_t)t[11] + ai * b[11] + c; t[11] = (uint32_t)u; c = u >> 32;
		u = (uint64_t)t[12] + c; t[12] = (uint32_t)u; t[13] = (uint32_t)(u >> 32);

		uint64_t m = t[0];
		uint64_t mp = (m << 32) - m;
		uint64_t mp2 = mp - m;
		c = (m + mp) >> 32;
		u = (uint64_t)t[1] + c;        t[0] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[2] + c;        t[1] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[3] + mp + c;   t[2] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[4] + mp2 + c;  t[3] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[5] + mp + c;   t[4] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[6] + mp + c;   t[5] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[7] + mp + c;   t[6] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[8] + mp + c;   t[7] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[9] + mp + c;   t[8] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[10] + mp + c;  t[9] = (uint32_t)u;  c = u >> 32;
		u = (uint64_t)t[11] + mp + c;  t[10] = (uint32_t)u; c = u >> 32;
		u = (uint64_t)t[12] + c;       t[11] = (uint32_t)u;
		t[12] = t[13] + (uint32_t)(u >> 32);
	}
	uint64_t br = 0;
	for (uint32_t i = 0; i < 12u; i++) {
		uint64_t d = (uint64_t)t[i] - cv->p[i] - br;
		sub[i] = (uint32_t)d;
		br = (d >> 63) & 1ull;
	}
	ec_cselect(r, t, sub, (uint32_t)(t[12] | (1ull - br)), 12u);
}

static void ec_fsqn(uint32_t *r, const uint32_t *a, int n, const ec_curve *cv) {
	ec_fmul(r, a, a, cv);
	for (int i = 1; i < n; i++) ec_fmul(r, r, r, cv);
}

static void ec_finv(uint32_t *r, const uint32_t *a, const ec_curve *cv) {
	uint32_t L = cv->limbs;
	if (L == 8u) {
		// Constant-time addition chain for P-256 p - 2: 255S + 14M (vs 255S + 255M).
		uint32_t x2[8], x3[8], x6[8], x12[8], x15[8], x30[8], x32[8], t[8];
		ec_fmul(t, a, a, cv);
		ec_fmul(x2, t, a, cv);
		ec_fmul(t, x2, x2, cv);
		ec_fmul(x3, t, a, cv);
		ec_fsqn(t, x3, 3, cv);
		ec_fmul(x6, t, x3, cv);
		ec_fsqn(t, x6, 6, cv);
		ec_fmul(x12, t, x6, cv);
		ec_fsqn(t, x12, 3, cv);
		ec_fmul(x15, t, x3, cv);
		ec_fsqn(t, x15, 15, cv);
		ec_fmul(x30, t, x15, cv);
		ec_fsqn(t, x30, 2, cv);
		ec_fmul(x32, t, x2, cv);
		ec_fsqn(t, x32, 32, cv);
		ec_fmul(t, t, a, cv);
		ec_fsqn(t, t, 128, cv);
		ec_fmul(t, t, x32, cv);
		ec_fsqn(t, t, 32, cv);
		ec_fmul(t, t, x32, cv);
		ec_fsqn(t, t, 30, cv);
		ec_fmul(t, t, x30, cv);
		ec_fsqn(t, t, 2, cv);
		ec_fmul(r, t, a, cv);
		return;
	}
	// Constant-time 4-bit fixed window for P-384 p - 2: 380S + ~100M (vs 384S + 384M).
	uint32_t tbl[16][EC_MAX_LIMBS], acc[EC_MAX_LIMBS], sel[EC_MAX_LIMBS];
	__builtin_memcpy(tbl[0], cv->one, L * sizeof(uint32_t));
	__builtin_memcpy(tbl[1], a, L * sizeof(uint32_t));
	for (uint32_t k = 2; k < 16u; k++) ec_fmul(tbl[k], tbl[k - 1u], a, cv);
	__builtin_memcpy(acc, cv->one, L * sizeof(uint32_t));
	for (uint32_t i = L; i > 0; i--) {
		uint32_t w = cv->pm2[i - 1u];
		for (int s = 28; s >= 0; s -= 4) {
			ec_fsqn(acc, acc, 4, cv);
			uint32_t nib = (w >> s) & 0x0fu;
			__builtin_memcpy(sel, tbl[0], L * sizeof(uint32_t));
			for (uint32_t k = 1u; k < 16u; k++) {
				uint32_t eq = (uint32_t)(((nib ^ k) == 0u));
				ec_cselect(sel, sel, tbl[k], eq, L);
			}
			ec_fmul(acc, acc, sel, cv);
		}
	}
	__builtin_memcpy(r, acc, L * sizeof(uint32_t));
}

typedef struct {
	uint32_t x[EC_MAX_LIMBS];
	uint32_t y[EC_MAX_LIMBS];
	uint32_t z[EC_MAX_LIMBS];
} ec_pt;

// Renes-Costello-Batina (2015) Algorithm 4: complete projective addition for a = -3 curves.
static __attribute__((minsize, noinline)) void ec_add_rcb(ec_pt *r, const ec_pt *p, const ec_pt *q,
                                                          const ec_curve *cv) {
	uint32_t L = cv->limbs;
	uint32_t t0[EC_MAX_LIMBS], t1[EC_MAX_LIMBS], t2[EC_MAX_LIMBS], t3[EC_MAX_LIMBS], t4[EC_MAX_LIMBS], t5[EC_MAX_LIMBS];
	uint32_t x3[EC_MAX_LIMBS], y3[EC_MAX_LIMBS], z3[EC_MAX_LIMBS];
	ec_fmul(t0, p->x, q->x, cv);
	ec_fmul(t1, p->y, q->y, cv);
	ec_fmul(t2, p->z, q->z, cv);
	ec_fadd(t3, p->x, p->y, cv);
	ec_fadd(t4, q->x, q->y, cv);
	ec_fmul(t3, t3, t4, cv);
	ec_fadd(t4, t0, t1, cv);
	ec_fsub(t3, t3, t4, cv);
	ec_fadd(t4, p->y, p->z, cv);
	ec_fadd(t5, q->y, q->z, cv);
	ec_fmul(t4, t4, t5, cv);
	ec_fadd(t5, t1, t2, cv);
	ec_fsub(t4, t4, t5, cv);
	ec_fadd(x3, p->x, p->z, cv);
	ec_fadd(y3, q->x, q->z, cv);
	ec_fmul(x3, x3, y3, cv);
	ec_fadd(y3, t0, t2, cv);
	ec_fsub(y3, x3, y3, cv);
	ec_fmul(z3, cv->b, t2, cv);
	ec_fsub(x3, y3, z3, cv);
	ec_fadd(z3, x3, x3, cv);
	ec_fadd(x3, x3, z3, cv);
	ec_fsub(z3, t1, x3, cv);
	ec_fadd(x3, t1, x3, cv);
	ec_fmul(y3, cv->b, y3, cv);
	ec_fadd(t1, t2, t2, cv);
	ec_fadd(t2, t1, t2, cv);
	ec_fsub(y3, y3, t2, cv);
	ec_fsub(y3, y3, t0, cv);
	ec_fadd(t1, y3, y3, cv);
	ec_fadd(y3, t1, y3, cv);
	ec_fadd(t1, t0, t0, cv);
	ec_fadd(t0, t1, t0, cv);
	ec_fsub(t0, t0, t2, cv);
	ec_fmul(t1, t4, y3, cv);
	ec_fmul(t2, t0, y3, cv);
	ec_fmul(y3, x3, z3, cv);
	ec_fadd(y3, y3, t2, cv);
	ec_fmul(x3, t3, x3, cv);
	ec_fsub(x3, x3, t1, cv);
	ec_fmul(z3, t4, z3, cv);
	ec_fmul(t1, t3, t0, cv);
	ec_fadd(z3, z3, t1, cv);
	__builtin_memcpy(r->x, x3, L * sizeof(uint32_t));
	__builtin_memcpy(r->y, y3, L * sizeof(uint32_t));
	__builtin_memcpy(r->z, z3, L * sizeof(uint32_t));
}

// Renes-Costello-Batina (2015) Algorithm 6: complete projective doubling for a = -3 curves (4M + 3S + 2bM).
static __attribute__((minsize, noinline)) void ec_dbl_rcb(ec_pt *r, const ec_pt *p, const ec_curve *cv) {
	uint32_t L = cv->limbs;
	uint32_t t0[EC_MAX_LIMBS], t1[EC_MAX_LIMBS], t2[EC_MAX_LIMBS], t3[EC_MAX_LIMBS];
	uint32_t x3[EC_MAX_LIMBS], y3[EC_MAX_LIMBS], z3[EC_MAX_LIMBS];
	ec_fmul(t0, p->x, p->x, cv);
	ec_fmul(t1, p->y, p->y, cv);
	ec_fmul(t2, p->z, p->z, cv);
	ec_fmul(t3, p->x, p->y, cv);
	ec_fadd(t3, t3, t3, cv);
	ec_fmul(z3, p->x, p->z, cv);
	ec_fadd(z3, z3, z3, cv);
	ec_fmul(y3, cv->b, t2, cv);
	ec_fsub(y3, y3, z3, cv);
	ec_fadd(x3, y3, y3, cv);
	ec_fadd(y3, x3, y3, cv);
	ec_fsub(x3, t1, y3, cv);
	ec_fadd(y3, t1, y3, cv);
	ec_fmul(y3, x3, y3, cv);
	ec_fmul(x3, x3, t3, cv);
	ec_fadd(t3, t2, t2, cv);
	ec_fadd(t2, t2, t3, cv);
	ec_fmul(z3, cv->b, z3, cv);
	ec_fsub(z3, z3, t2, cv);
	ec_fsub(z3, z3, t0, cv);
	ec_fadd(t3, z3, z3, cv);
	ec_fadd(z3, t3, z3, cv);
	ec_fadd(t3, t0, t0, cv);
	ec_fadd(t0, t3, t0, cv);
	ec_fsub(t0, t0, t2, cv);
	ec_fmul(t0, t0, z3, cv);
	ec_fadd(y3, y3, t0, cv);
	ec_fmul(t0, p->y, p->z, cv);
	ec_fadd(t0, t0, t0, cv);
	ec_fmul(z3, t0, z3, cv);
	ec_fsub(x3, x3, z3, cv);
	ec_fmul(z3, t0, t1, cv);
	ec_fadd(z3, z3, z3, cv);
	ec_fadd(z3, z3, z3, cv);
	__builtin_memcpy(r->x, x3, L * sizeof(uint32_t));
	__builtin_memcpy(r->y, y3, L * sizeof(uint32_t));
	__builtin_memcpy(r->z, z3, L * sizeof(uint32_t));
}

static void ec_pt_cselect(ec_pt *r, const ec_pt *a, const ec_pt *b, uint32_t cond, uint32_t L) {
	ec_cselect(r->x, a->x, b->x, cond, L);
	ec_cselect(r->y, a->y, b->y, cond, L);
	ec_cselect(r->z, a->z, b->z, cond, L);
}

static void ec_fneg_ct(uint32_t *r, const uint32_t *a, uint32_t cond, const ec_curve *cv) {
	uint32_t L = cv->limbs, zero[EC_MAX_LIMBS] = {0}, neg[EC_MAX_LIMBS];
	ec_fsub(neg, zero, a, cv);
	ec_cselect(r, a, neg, cond, L);
}

// Constant-time signed 4-bit Booth fixed-window scalar multiplication (table of 8 points 1P..8P).
static int ec_scalar_mul(const ec_curve *cv, const uint32_t *d, const uint32_t *px, const uint32_t *py, uint32_t *ox,
                         uint32_t *oy) {
	uint32_t L = cv->limbs;
	if (ec_is_zero(d, L) || ec_gte(d, cv->n, L)) return -1;

	ec_pt tbl[8], acc, sel, sum;
	__builtin_memcpy(tbl[0].x, px, L * sizeof(uint32_t));
	__builtin_memcpy(tbl[0].y, py, L * sizeof(uint32_t));
	__builtin_memcpy(tbl[0].z, cv->one, L * sizeof(uint32_t));
	ec_dbl_rcb(&tbl[1], &tbl[0], cv);
	ec_add_rcb(&tbl[2], &tbl[1], &tbl[0], cv);
	ec_dbl_rcb(&tbl[3], &tbl[1], cv);
	ec_add_rcb(&tbl[4], &tbl[3], &tbl[0], cv);
	ec_dbl_rcb(&tbl[5], &tbl[2], cv);
	ec_add_rcb(&tbl[6], &tbl[5], &tbl[0], cv);
	ec_dbl_rcb(&tbl[7], &tbl[3], cv);

	// Recode L*32-bit scalar into 8*L + 1 signed 4-bit digits in [-8, 8] (constant-time).
	int8_t digs[97];
	uint32_t nw = L * 8u;
	uint32_t carry = 0;
	for (uint32_t k = 0; k < nw; k++) {
		uint32_t nib = (d[k >> 3] >> ((k & 7u) << 2)) & 0x0fu;
		uint32_t u = nib + carry;
		uint32_t neg = (u >= 8u) ? 1u : 0u;
		digs[k] = (int8_t)((int32_t)u - (int32_t)(neg << 4));
		carry = neg;
	}
	digs[nw] = (int8_t)carry;

	hw_wasm_zero(&acc, sizeof(acc));
	__builtin_memcpy(acc.y, cv->one, L * sizeof(uint32_t));
	ec_pt_cselect(&acc, &acc, &tbl[0], carry, L);

	for (int k = (int)nw - 1; k >= 0; k--) {
		ec_dbl_rcb(&acc, &acc, cv);
		ec_dbl_rcb(&acc, &acc, cv);
		ec_dbl_rcb(&acc, &acc, cv);
		ec_dbl_rcb(&acc, &acc, cv);
		int32_t dv = (int32_t)digs[k];
		uint32_t sign = (uint32_t)(dv >> 31) & 1u;
		uint32_t mag = (uint32_t)(dv < 0 ? -dv : dv);
		hw_wasm_zero(&sel, sizeof(sel));
		__builtin_memcpy(sel.y, cv->one, L * sizeof(uint32_t));
		for (uint32_t j = 0; j < 8u; j++) {
			uint32_t eq = (uint32_t)(((mag ^ (j + 1u)) == 0u));
			ec_pt_cselect(&sel, &sel, &tbl[j], eq, L);
		}
		ec_fneg_ct(sel.y, sel.y, sign, cv);
		ec_add_rcb(&sum, &acc, &sel, cv);
		ec_pt_cselect(&acc, &acc, &sum, (uint32_t)(mag != 0u), L);
	}
	if (ec_is_zero(acc.z, L)) return -1;
	uint32_t zinv[EC_MAX_LIMBS], rx[EC_MAX_LIMBS], ry[EC_MAX_LIMBS];
	ec_finv(zinv, acc.z, cv);
	ec_fmul(rx, acc.x, zinv, cv);
	ec_fmul(ry, acc.y, zinv, cv);
	uint32_t one_raw[EC_MAX_LIMBS] = {1u};
	ec_fmul(ox, rx, one_raw, cv);
	if (oy) ec_fmul(oy, ry, one_raw, cv);
	hw_wasm_wipe(tbl, sizeof(tbl));
	hw_wasm_wipe(&acc, sizeof(acc));
	hw_wasm_wipe(&sel, sizeof(sel));
	hw_wasm_wipe(&sum, sizeof(sum));
	return 0;
}

static int ec_public_raw(const ec_curve *cv, const uint8_t *d_be, uint8_t *pub) {
	uint32_t L = cv->limbs, nb = cv->nbytes;
	uint32_t d[EC_MAX_LIMBS], ox[EC_MAX_LIMBS], oy[EC_MAX_LIMBS];
	ec_from_be(d, L, d_be, nb);
	int rc = ec_scalar_mul(cv, d, cv->gx, cv->gy, ox, oy);
	hw_wasm_wipe(d, sizeof(d));
	if (rc != 0) return -1;
	pub[0] = 0x04u;
	ec_to_be(ox, pub + 1u, nb);
	ec_to_be(oy, pub + 1u + nb, nb);
	return 0;
}

static int ec_ecdh_raw(const ec_curve *cv, const uint8_t *d_be, const uint8_t *peer, uint8_t *out_x) {
	uint32_t L = cv->limbs, nb = cv->nbytes;
	if (peer[0] != 0x04u) return -1;
	uint32_t d[EC_MAX_LIMBS], px[EC_MAX_LIMBS], py[EC_MAX_LIMBS];
	uint32_t mx[EC_MAX_LIMBS], my[EC_MAX_LIMBS], lhs[EC_MAX_LIMBS], rhs[EC_MAX_LIMBS], t[EC_MAX_LIMBS];
	ec_from_be(d, L, d_be, nb);
	ec_from_be(px, L, peer + 1u, nb);
	ec_from_be(py, L, peer + 1u + nb, nb);
	if (ec_gte(px, cv->p, L) || ec_gte(py, cv->p, L)) return -1;
	ec_fmul(mx, px, cv->rr, cv);
	ec_fmul(my, py, cv->rr, cv);
	// Validate y^2 == x^3 - 3x + b (mod p)
	ec_fmul(lhs, my, my, cv);
	ec_fmul(rhs, mx, mx, cv);
	ec_fmul(rhs, rhs, mx, cv);
	ec_fadd(t, mx, mx, cv);
	ec_fadd(t, t, mx, cv);
	ec_fsub(rhs, rhs, t, cv);
	ec_fadd(rhs, rhs, cv->b, cv);
	if (!hw_wasm_ct_equal((const uint8_t *)lhs, (const uint8_t *)rhs, L * sizeof(uint32_t))) return -1;
	uint32_t ox[EC_MAX_LIMBS];
	int rc = ec_scalar_mul(cv, d, mx, my, ox, NULL);
	hw_wasm_wipe(d, sizeof(d));
	if (rc != 0) return -1;
	ec_to_be(ox, out_x, nb);
	hw_wasm_wipe(ox, sizeof(ox));
	return 0;
}

int hw_wasm_p256_public_raw(const uint8_t d[32], uint8_t pub[65]) {
	return ec_public_raw(&EC_P256, d, pub);
}

int hw_wasm_p256_ecdh_raw(const uint8_t d[32], const uint8_t peer[65], uint8_t out_x[32]) {
	return ec_ecdh_raw(&EC_P256, d, peer, out_x);
}

int hw_wasm_p384_public_raw(const uint8_t d[48], uint8_t pub[97]) {
	return ec_public_raw(&EC_P384, d, pub);
}

int hw_wasm_p384_ecdh_raw(const uint8_t d[48], const uint8_t peer[97], uint8_t out_x[48]) {
	return ec_ecdh_raw(&EC_P384, d, peer, out_x);
}

HW_WASM_EXPORT("p256_ecdh")
int32_t p256_ecdh(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t peer_ptr, uint32_t peer_len) {
	if (!hw_wasm_in_bounds(scalar_ptr, 32u)) return -1;
	if (peer_len == 0u) {
		if (!hw_wasm_ensure_range(out_ptr, 65u)) return -1;
		return hw_wasm_p256_public_raw((const uint8_t *)(uintptr_t)scalar_ptr, (uint8_t *)(uintptr_t)out_ptr);
	}
	if (peer_len != 65u || !hw_wasm_in_bounds(peer_ptr, 65u) || !hw_wasm_ensure_range(out_ptr, 32u)) return -1;
	return hw_wasm_p256_ecdh_raw((const uint8_t *)(uintptr_t)scalar_ptr, (const uint8_t *)(uintptr_t)peer_ptr,
	                             (uint8_t *)(uintptr_t)out_ptr);
}

HW_WASM_EXPORT("p384_ecdh")
int32_t p384_ecdh(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t peer_ptr, uint32_t peer_len) {
	if (!hw_wasm_in_bounds(scalar_ptr, 48u)) return -1;
	if (peer_len == 0u) {
		if (!hw_wasm_ensure_range(out_ptr, 97u)) return -1;
		return hw_wasm_p384_public_raw((const uint8_t *)(uintptr_t)scalar_ptr, (uint8_t *)(uintptr_t)out_ptr);
	}
	if (peer_len != 97u || !hw_wasm_in_bounds(peer_ptr, 97u) || !hw_wasm_ensure_range(out_ptr, 48u)) return -1;
	return hw_wasm_p384_ecdh_raw((const uint8_t *)(uintptr_t)scalar_ptr, (const uint8_t *)(uintptr_t)peer_ptr,
	                             (uint8_t *)(uintptr_t)out_ptr);
}

#ifdef __clang__
#pragma clang attribute pop
#endif
