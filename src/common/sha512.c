/*
 * holywisp/sha512.h implementation (FIPS 180-4).
 */
#include "holywisp/sha512.h"

#include <string.h>

static const uint64_t SHA512_K[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

static inline uint64_t ror64(uint64_t x, unsigned n) {
	return (x >> n) | (x << (64U - n));
}

static inline uint64_t load_be64(const uint8_t *p) {
	return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
	       ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

static inline void store_be64(uint8_t *p, uint64_t v) {
	p[0] = (uint8_t)(v >> 56);
	p[1] = (uint8_t)(v >> 48);
	p[2] = (uint8_t)(v >> 40);
	p[3] = (uint8_t)(v >> 32);
	p[4] = (uint8_t)(v >> 24);
	p[5] = (uint8_t)(v >> 16);
	p[6] = (uint8_t)(v >> 8);
	p[7] = (uint8_t)v;
}

static void sha512_compress(hw_sha512_ctx *c, const uint8_t block[HW_SHA512_BLOCK]) {
	uint64_t w[80];
	for (size_t i = 0; i < 16; i++) {
		w[i] = load_be64(block + i * 8);
	}
	for (size_t i = 16; i < 80; i++) {
		uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
		uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint64_t a = c->h[0];
	uint64_t b = c->h[1];
	uint64_t cc = c->h[2];
	uint64_t d = c->h[3];
	uint64_t e = c->h[4];
	uint64_t f = c->h[5];
	uint64_t g = c->h[6];
	uint64_t h = c->h[7];

	for (size_t i = 0; i < 80; i++) {
		uint64_t s1 = ror64(e, 14) ^ ror64(e, 18) ^ ror64(e, 41);
		uint64_t ch = (e & f) ^ ((~e) & g);
		uint64_t t1 = h + s1 + ch + SHA512_K[i] + w[i];
		uint64_t s0 = ror64(a, 28) ^ ror64(a, 34) ^ ror64(a, 39);
		uint64_t maj = (a & b) ^ (a & cc) ^ (b & cc);
		uint64_t t2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = cc;
		cc = b;
		b = a;
		a = t1 + t2;
	}

	c->h[0] += a;
	c->h[1] += b;
	c->h[2] += cc;
	c->h[3] += d;
	c->h[4] += e;
	c->h[5] += f;
	c->h[6] += g;
	c->h[7] += h;
}

void hw_sha512_init(hw_sha512_ctx *c) {
	c->h[0] = 0x6a09e667f3bcc908ULL;
	c->h[1] = 0xbb67ae8584caa73bULL;
	c->h[2] = 0x3c6ef372fe94f82bULL;
	c->h[3] = 0xa54ff53a5f1d36f1ULL;
	c->h[4] = 0x510e527fade682d1ULL;
	c->h[5] = 0x9b05688c2b3e6c1fULL;
	c->h[6] = 0x1f83d9abfb41bd6bULL;
	c->h[7] = 0x5be0cd19137e2179ULL;
	c->len_lo = 0;
	c->len_hi = 0;
	c->n = 0;
}

void hw_sha512_update(hw_sha512_ctx *c, const void *data, size_t len) {
	const uint8_t *p = (const uint8_t *)data;
	uint64_t add = (uint64_t)len;
	c->len_lo += add;
	if (c->len_lo < add) c->len_hi++;

	if (c->n > 0) {
		size_t take = HW_SHA512_BLOCK - c->n;
		if (len < take) {
			memcpy(c->buf + c->n, p, len);
			c->n += len;
			return;
		}
		memcpy(c->buf + c->n, p, take);
		sha512_compress(c, c->buf);
		p += take;
		len -= take;
		c->n = 0;
	}

	while (len >= HW_SHA512_BLOCK) {
		sha512_compress(c, p);
		p += HW_SHA512_BLOCK;
		len -= HW_SHA512_BLOCK;
	}

	if (len > 0) {
		memcpy(c->buf, p, len);
		c->n = len;
	}
}

void hw_sha512_final(hw_sha512_ctx *c, uint8_t out[HW_SHA512_LEN]) {
	uint64_t bits_lo = c->len_lo << 3;
	uint64_t bits_hi = (c->len_hi << 3) | (c->len_lo >> 61);

	c->buf[c->n++] = 0x80;
	if (c->n > 112) {
		memset(c->buf + c->n, 0, HW_SHA512_BLOCK - c->n);
		sha512_compress(c, c->buf);
		c->n = 0;
	}
	memset(c->buf + c->n, 0, 112 - c->n);
	store_be64(c->buf + 112, bits_hi);
	store_be64(c->buf + 120, bits_lo);
	sha512_compress(c, c->buf);

	for (size_t i = 0; i < 8; i++) {
		store_be64(out + i * 8, c->h[i]);
	}
}

void hw_sha512(const void *data, size_t len, uint8_t out[HW_SHA512_LEN]) {
	hw_sha512_ctx c;
	hw_sha512_init(&c);
	if (len > 0) hw_sha512_update(&c, data, len);
	hw_sha512_final(&c, out);
}
