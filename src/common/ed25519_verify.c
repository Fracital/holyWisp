/*
 * holywisp/ed25519_verify.h implementation (RFC 8032 verify-only).
 *
 * Field arithmetic uses 16 signed 64-bit limbs in radix 2^16 (pure C11, no __int128).
 */
#include "holywisp/ed25519_verify.h"

#include "holywisp/sha512.h"

#include <string.h>

typedef int64_t fe[16];

static const fe GF0 = {0};
static const fe GF1 = {1};
static const fe FE_D = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                        0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
static const fe FE_D2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                         0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
static const fe FE_X = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                        0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
static const fe FE_Y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                        0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
static const fe FE_I = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                        0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};

// Base point order L in little-endian bytes.
static const uint8_t ED_L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                 0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

// Field prime p = 2^255 - 19 in little-endian bytes.
static const uint8_t ED_P[32] = {0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};

static void fe_copy(fe o, const fe a) {
	for (int i = 0; i < 16; i++) {
		o[i] = a[i];
	}
}

static void fe_cswap(fe p, fe q, int64_t b) {
	int64_t c = ~(b - 1);
	for (int i = 0; i < 16; i++) {
		int64_t t = c & (p[i] ^ q[i]);
		p[i] ^= t;
		q[i] ^= t;
	}
}

static void fe_car25519(fe o) {
	for (int i = 0; i < 16; i++) {
		o[i] += (1LL << 16);
		int64_t c = o[i] >> 16;
		o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
		o[i] -= c * (1LL << 16);
	}
}

static void fe_add(fe o, const fe a, const fe b) {
	for (int i = 0; i < 16; i++) {
		o[i] = a[i] + b[i];
	}
}

static void fe_sub(fe o, const fe a, const fe b) {
	for (int i = 0; i < 16; i++) {
		o[i] = a[i] - b[i];
	}
}

static void fe_mul(fe o, const fe a, const fe b) {
	int64_t t[31] = {0};
	for (int i = 0; i < 16; i++) {
		for (int j = 0; j < 16; j++) {
			t[i + j] += a[i] * b[j];
		}
	}
	for (int i = 0; i < 15; i++) {
		t[i] += 38 * t[i + 16];
	}
	for (int i = 0; i < 16; i++) {
		o[i] = t[i];
	}
	fe_car25519(o);
	fe_car25519(o);
}

static void fe_sq(fe o, const fe a) {
	fe_mul(o, a, a);
}

static void fe_inv(fe o, const fe i) {
	fe c;
	fe_copy(c, i);
	for (int a = 253; a >= 0; a--) {
		fe_sq(c, c);
		if (a != 2 && a != 4) fe_mul(c, c, i);
	}
	fe_copy(o, c);
}

static void fe_pow2523(fe o, const fe i) {
	fe c;
	fe_copy(c, i);
	for (int a = 250; a >= 0; a--) {
		fe_sq(c, c);
		if (a != 1) fe_mul(c, c, i);
	}
	fe_copy(o, c);
}

static void fe_pack(uint8_t o[32], const fe n) {
	fe m, t;
	fe_copy(t, n);
	fe_car25519(t);
	fe_car25519(t);
	fe_car25519(t);
	for (int j = 0; j < 2; j++) {
		m[0] = t[0] - 0xffed;
		for (int i = 1; i < 15; i++) {
			m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
			m[i - 1] &= 0xffff;
		}
		m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
		int64_t b = (m[15] >> 16) & 1;
		m[14] &= 0xffff;
		fe_cswap(t, m, 1 - b);
	}
	for (int i = 0; i < 16; i++) {
		o[2 * i] = (uint8_t)(t[i] & 0xff);
		o[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
	}
}

static void fe_unpack(fe o, const uint8_t n[32]) {
	for (int i = 0; i < 16; i++) {
		o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
	}
	o[15] &= 0x7fff;
}

static int fe_neq(const fe a, const fe b) {
	uint8_t c[32], d[32];
	fe_pack(c, a);
	fe_pack(d, b);
	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) {
		diff |= c[i] ^ d[i];
	}
	return diff != 0;
}

static uint8_t fe_par(const fe a) {
	uint8_t d[32];
	fe_pack(d, a);
	return d[0] & 1;
}

// Returns 1 if a < b (32-byte little-endian unsigned integers), 0 otherwise.
static int le32_lt(const uint8_t a[32], const uint8_t b[32]) {
	for (int i = 31; i >= 0; i--) {
		if (a[i] < b[i]) return 1;
		if (a[i] > b[i]) return 0;
	}
	return 0;
}

static void pt_add(fe p[4], fe q[4]) {
	fe a, b, c, d, t, e, f, g, h;
	fe_sub(a, p[1], p[0]);
	fe_sub(t, q[1], q[0]);
	fe_mul(a, a, t);
	fe_add(b, p[0], p[1]);
	fe_add(t, q[0], q[1]);
	fe_mul(b, b, t);
	fe_mul(c, p[3], q[3]);
	fe_mul(c, c, FE_D2);
	fe_mul(d, p[2], q[2]);
	fe_add(d, d, d);
	fe_sub(e, b, a);
	fe_sub(f, d, c);
	fe_add(g, d, c);
	fe_add(h, b, a);
	fe_mul(p[0], e, f);
	fe_mul(p[1], h, g);
	fe_mul(p[2], g, f);
	fe_mul(p[3], e, h);
}

static void pt_cswap(fe p[4], fe q[4], int64_t b) {
	for (int i = 0; i < 4; i++) {
		fe_cswap(p[i], q[i], b);
	}
}

static void pt_scalarmult(fe p[4], fe q[4], const uint8_t s[32]) {
	fe_copy(p[0], GF0);
	fe_copy(p[1], GF1);
	fe_copy(p[2], GF1);
	fe_copy(p[3], GF0);
	for (int i = 255; i >= 0; i--) {
		int64_t b = (s[i / 8] >> (i & 7)) & 1;
		pt_cswap(p, q, b);
		pt_add(q, p);
		pt_add(p, p);
		pt_cswap(p, q, b);
	}
}

static void pt_scalarbase(fe p[4], const uint8_t s[32]) {
	fe q[4];
	fe_copy(q[0], FE_X);
	fe_copy(q[1], FE_Y);
	fe_copy(q[2], GF1);
	fe_mul(q[3], FE_X, FE_Y);
	pt_scalarmult(p, q, s);
}

static void pt_pack(uint8_t r[32], fe p[4]) {
	fe tx, ty, zi;
	fe_inv(zi, p[2]);
	fe_mul(tx, p[0], zi);
	fe_mul(ty, p[1], zi);
	fe_pack(r, ty);
	r[31] ^= (uint8_t)(fe_par(tx) << 7);
}

// Decode a compressed Edwards point and negate X. Rejects non-canonical y >= p and off-curve points.
static int pt_unpackneg(fe r[4], const uint8_t p[32]) {
	uint8_t y_bytes[32];
	memcpy(y_bytes, p, 32);
	y_bytes[31] &= 0x7f;
	if (!le32_lt(y_bytes, ED_P)) return -1;

	fe t, chk, num, den, den2, den4, den6;
	fe_copy(r[2], GF1);
	fe_unpack(r[1], p);
	fe_sq(num, r[1]);
	fe_mul(den, num, FE_D);
	fe_sub(num, num, r[2]);
	fe_add(den, r[2], den);

	fe_sq(den2, den);
	fe_sq(den4, den2);
	fe_mul(den6, den4, den2);
	fe_mul(t, den6, num);
	fe_mul(t, t, den);

	fe_pow2523(t, t);
	fe_mul(t, t, num);
	fe_mul(t, t, den);
	fe_mul(t, t, den);
	fe_mul(r[0], t, den);

	fe_sq(chk, r[0]);
	fe_mul(chk, chk, den);
	if (fe_neq(chk, num)) fe_mul(r[0], r[0], FE_I);

	fe_sq(chk, r[0]);
	fe_mul(chk, chk, den);
	if (fe_neq(chk, num)) return -1;

	if (fe_par(r[0]) == (p[31] >> 7)) fe_sub(r[0], GF0, r[0]);

	fe_mul(r[3], r[0], r[1]);
	return 0;
}

static void scalar_mod_l(uint8_t r[32], int64_t x[64]) {
	for (int i = 63; i >= 32; i--) {
		int64_t carry = 0;
		int j;
		for (j = i - 32; j < i - 12; j++) {
			x[j] += carry - 16 * x[i] * (int64_t)ED_L[j - (i - 32)];
			carry = (x[j] + 128) >> 8;
			x[j] -= carry * (1LL << 8);
		}
		x[j] += carry;
		x[i] = 0;
	}
	int64_t carry = 0;
	for (int j = 0; j < 32; j++) {
		x[j] += carry - (x[31] >> 4) * (int64_t)ED_L[j];
		carry = x[j] >> 8;
		x[j] &= 255;
	}
	for (int j = 0; j < 32; j++) {
		x[j] -= carry * (int64_t)ED_L[j];
	}
	for (int i = 0; i < 32; i++) {
		x[i + 1] += x[i] >> 8;
		r[i] = (uint8_t)(x[i] & 255);
	}
}

static void scalar_reduce(uint8_t r[64]) {
	int64_t x[64];
	for (int i = 0; i < 64; i++) {
		x[i] = (int64_t)r[i];
	}
	memset(r, 0, 64);
	scalar_mod_l(r, x);
}

int hw_ed25519_verify(const uint8_t sig[HW_ED25519_SIG_LEN], const uint8_t *msg, size_t msg_len,
                      const uint8_t pub[HW_ED25519_PUB_LEN]) {
	if (!sig || !pub) return -1;
	if (msg_len > 0 && !msg) return -1;

	// Reject non-canonical S >= L (RFC 8032 section 5.1.7).
	if (!le32_lt(sig + 32, ED_L)) return -1;

	// Validate public key point (and store -A).
	fe q[4];
	if (pt_unpackneg(q, pub) != 0) return -1;

	// h = SHA-512(R || A || M) mod L.
	uint8_t h[HW_SHA512_LEN];
	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	hw_sha512_update(&ctx, sig, 32);
	hw_sha512_update(&ctx, pub, 32);
	if (msg_len > 0) hw_sha512_update(&ctx, msg, msg_len);
	hw_sha512_final(&ctx, h);
	scalar_reduce(h);

	// Check [S]B + [h](-A) == R.
	fe p[4];
	pt_scalarmult(p, q, h);
	pt_scalarbase(q, sig + 32);
	pt_add(p, q);

	uint8_t t[32];
	pt_pack(t, p);

	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) {
		diff |= t[i] ^ sig[i];
	}
	return diff == 0 ? 0 : -1;
}
