/*
 * holywisp/blake2b.h implementation, after RFC 7693. Dispatches to AVX-512VL / AVX2 assembly on
 * x86-64 ELF and NEON assembly on AArch64, with a C11 scalar fallback.
 */
#include "holywisp/blake2b.h"

#include "holywisp/hw.h"

#include <stdatomic.h>
#include <string.h>

static const uint64_t BLAKE2B_IV[8] = {
    0x6A09E667F3BCC908ULL, 0xBB67AE8584CAA73BULL, 0x3C6EF372FE94F82BULL, 0xA54FF53A5F1D36F1ULL,
    0x510E527FADE682D1ULL, 0x9B05688C2B3E6C1FULL, 0x1F83D9ABFB41BD6BULL, 0x5BE0CD19137E2179ULL,
};

static const uint8_t BLAKE2B_SIGMA[12][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4}, {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13}, {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11}, {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5}, {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
};

typedef struct {
	uint64_t h[8];
	uint64_t t[2];
	uint8_t b[128];
} blake2b_ctx;

static uint64_t rotr64(uint64_t x, unsigned n) {
	return (x >> n) | (x << (64 - n));
}

static uint64_t load64(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}

#define B2B_G(a, b, c, d, x, y)         \
	do {                                \
		v[a] = v[a] + v[b] + (x);       \
		v[d] = rotr64(v[d] ^ v[a], 32); \
		v[c] = v[c] + v[d];             \
		v[b] = rotr64(v[b] ^ v[c], 24); \
		v[a] = v[a] + v[b] + (y);       \
		v[d] = rotr64(v[d] ^ v[a], 16); \
		v[c] = v[c] + v[d];             \
		v[b] = rotr64(v[b] ^ v[c], 63); \
	} while (0)

static void blake2b_compress_scalar(blake2b_ctx *ctx, const uint8_t block[128], int last) {
	uint64_t v[16], m[16];
	for (int i = 0; i < 8; i++) {
		v[i] = ctx->h[i];
		v[i + 8] = BLAKE2B_IV[i];
	}
	v[12] ^= ctx->t[0];
	v[13] ^= ctx->t[1];
	if (last) v[14] = ~v[14];
	for (int i = 0; i < 16; i++) m[i] = load64(block + 8 * i);
	for (int i = 0; i < 12; i++) {
		const uint8_t *s = BLAKE2B_SIGMA[i];
		B2B_G(0, 4, 8, 12, m[s[0]], m[s[1]]);
		B2B_G(1, 5, 9, 13, m[s[2]], m[s[3]]);
		B2B_G(2, 6, 10, 14, m[s[4]], m[s[5]]);
		B2B_G(3, 7, 11, 15, m[s[6]], m[s[7]]);
		B2B_G(0, 5, 10, 15, m[s[8]], m[s[9]]);
		B2B_G(1, 6, 11, 12, m[s[10]], m[s[11]]);
		B2B_G(2, 7, 8, 13, m[s[12]], m[s[13]]);
		B2B_G(3, 4, 9, 14, m[s[14]], m[s[15]]);
	}
	for (int i = 0; i < 8; i++) ctx->h[i] ^= v[i] ^ v[i + 8];
}

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>

static int cpu_has_b2b_avx512vl(void) {
	unsigned a, b, c, d;
	if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	if ((lo & 0xe6) != 0xe6) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	return (b & bit_AVX2) && (b & bit_AVX512F) && (b & bit_AVX512VL);
}

static int cpu_has_b2b_avx2(void) {
	unsigned a, b, c, d;
	if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	if ((lo & 6) != 6) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	return (b & bit_AVX2) != 0;
}

static _Atomic int g_b2b_simd = -1; // 0=scalar, 1=avx2, 2=avx512vl

static int b2b_simd_level(void) {
	int v = atomic_load_explicit(&g_b2b_simd, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_b2b_avx512vl() ? 2 : cpu_has_b2b_avx2() ? 1 : 0;
		atomic_store_explicit(&g_b2b_simd, v, memory_order_relaxed);
	}
	return v;
}

#if defined(__ELF__) && !defined(HW_NO_ASM)
extern void hw_blake2b_blocks_avx512_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
extern void hw_blake2b_blocks_avx2_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
extern void hw_blake2b_avx512_asm(const uint8_t *data, size_t len, uint8_t *out, size_t outlen);
extern void hw_blake2b_avx2_asm(const uint8_t *data, size_t len, uint8_t *out, size_t outlen);

static void blake2b_blocks(blake2b_ctx *ctx, const uint8_t *data, size_t blocks, int last) {
	int lvl = b2b_simd_level();
	if (lvl == 2) {
		hw_blake2b_blocks_avx512_asm(ctx->h, ctx->t, data, blocks, last);
		return;
	}
	if (lvl == 1) {
		hw_blake2b_blocks_avx2_asm(ctx->h, ctx->t, data, blocks, last);
		return;
	}
	while (blocks--) {
		if (!last) {
			ctx->t[0] += 128;
			if (ctx->t[0] < 128) ctx->t[1]++;
		}
		blake2b_compress_scalar(ctx, data, last);
		data += 128;
	}
}
#else
__attribute__((target(HW_EVEX512 "avx512f,avx512vl,avx2"))) static void blake2b_compress_avx512vl(
    blake2b_ctx *ctx, const uint8_t block[128], int last) {
	uint64_t m[16];
	memcpy(m, block, sizeof(m));
	__m256i row0 = _mm256_loadu_si256((const __m256i *)&ctx->h[0]);
	__m256i row1 = _mm256_loadu_si256((const __m256i *)&ctx->h[4]);
	__m256i row2 = _mm256_loadu_si256((const __m256i *)&BLAKE2B_IV[0]);
	__m256i row3 = _mm256_loadu_si256((const __m256i *)&BLAKE2B_IV[4]);
	__m256i r0_save = row0, r1_save = row1;
	row3 = _mm256_xor_si256(row3, _mm256_setr_epi64x((long long)ctx->t[0], (long long)ctx->t[1], last ? -1LL : 0LL, 0));

	for (int i = 0; i < 12; i++) {
		const uint8_t *s = BLAKE2B_SIGMA[i];
		__m256i mx = _mm256_setr_epi64x((long long)m[s[0]], (long long)m[s[2]], (long long)m[s[4]], (long long)m[s[6]]);
		__m256i my = _mm256_setr_epi64x((long long)m[s[1]], (long long)m[s[3]], (long long)m[s[5]], (long long)m[s[7]]);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), mx);
		row3 = _mm256_ror_epi64(_mm256_xor_si256(row3, row0), 32);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_ror_epi64(_mm256_xor_si256(row1, row2), 24);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), my);
		row3 = _mm256_ror_epi64(_mm256_xor_si256(row3, row0), 16);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_ror_epi64(_mm256_xor_si256(row1, row2), 63);

		row1 = _mm256_permute4x64_epi64(row1, 0x39);
		row2 = _mm256_permute4x64_epi64(row2, 0x4e);
		row3 = _mm256_permute4x64_epi64(row3, 0x93);

		mx = _mm256_setr_epi64x((long long)m[s[8]], (long long)m[s[10]], (long long)m[s[12]], (long long)m[s[14]]);
		my = _mm256_setr_epi64x((long long)m[s[9]], (long long)m[s[11]], (long long)m[s[13]], (long long)m[s[15]]);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), mx);
		row3 = _mm256_ror_epi64(_mm256_xor_si256(row3, row0), 32);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_ror_epi64(_mm256_xor_si256(row1, row2), 24);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), my);
		row3 = _mm256_ror_epi64(_mm256_xor_si256(row3, row0), 16);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_ror_epi64(_mm256_xor_si256(row1, row2), 63);

		row1 = _mm256_permute4x64_epi64(row1, 0x93);
		row2 = _mm256_permute4x64_epi64(row2, 0x4e);
		row3 = _mm256_permute4x64_epi64(row3, 0x39);
	}
	_mm256_storeu_si256((__m256i *)&ctx->h[0], _mm256_xor_si256(r0_save, _mm256_xor_si256(row0, row2)));
	_mm256_storeu_si256((__m256i *)&ctx->h[4], _mm256_xor_si256(r1_save, _mm256_xor_si256(row1, row3)));
}

__attribute__((target("avx2"))) static void blake2b_compress_avx2(blake2b_ctx *ctx, const uint8_t block[128],
                                                                  int last) {
	const __m256i r24 = _mm256_setr_epi8(3, 4, 5, 6, 7, 0, 1, 2, 11, 12, 13, 14, 15, 8, 9, 10, 3, 4, 5, 6, 7, 0, 1, 2,
	                                     11, 12, 13, 14, 15, 8, 9, 10);
	const __m256i r16 = _mm256_setr_epi8(2, 3, 4, 5, 6, 7, 0, 1, 10, 11, 12, 13, 14, 15, 8, 9, 2, 3, 4, 5, 6, 7, 0, 1,
	                                     10, 11, 12, 13, 14, 15, 8, 9);
	uint64_t m[16];
	memcpy(m, block, sizeof(m));
	__m256i row0 = _mm256_loadu_si256((const __m256i *)&ctx->h[0]);
	__m256i row1 = _mm256_loadu_si256((const __m256i *)&ctx->h[4]);
	__m256i row2 = _mm256_loadu_si256((const __m256i *)&BLAKE2B_IV[0]);
	__m256i row3 = _mm256_loadu_si256((const __m256i *)&BLAKE2B_IV[4]);
	__m256i r0_save = row0, r1_save = row1;
	row3 = _mm256_xor_si256(row3, _mm256_setr_epi64x((long long)ctx->t[0], (long long)ctx->t[1], last ? -1LL : 0LL, 0));

	for (int i = 0; i < 12; i++) {
		const uint8_t *s = BLAKE2B_SIGMA[i];
		__m256i mx = _mm256_setr_epi64x((long long)m[s[0]], (long long)m[s[2]], (long long)m[s[4]], (long long)m[s[6]]);
		__m256i my = _mm256_setr_epi64x((long long)m[s[1]], (long long)m[s[3]], (long long)m[s[5]], (long long)m[s[7]]);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), mx);
		row3 = _mm256_shuffle_epi32(_mm256_xor_si256(row3, row0), 0xb1);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_shuffle_epi8(_mm256_xor_si256(row1, row2), r24);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), my);
		row3 = _mm256_shuffle_epi8(_mm256_xor_si256(row3, row0), r16);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_xor_si256(row1, row2);
		row1 = _mm256_or_si256(_mm256_add_epi64(row1, row1), _mm256_srli_epi64(row1, 63));

		row1 = _mm256_permute4x64_epi64(row1, 0x39);
		row2 = _mm256_permute4x64_epi64(row2, 0x4e);
		row3 = _mm256_permute4x64_epi64(row3, 0x93);

		mx = _mm256_setr_epi64x((long long)m[s[8]], (long long)m[s[10]], (long long)m[s[12]], (long long)m[s[14]]);
		my = _mm256_setr_epi64x((long long)m[s[9]], (long long)m[s[11]], (long long)m[s[13]], (long long)m[s[15]]);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), mx);
		row3 = _mm256_shuffle_epi32(_mm256_xor_si256(row3, row0), 0xb1);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_shuffle_epi8(_mm256_xor_si256(row1, row2), r24);
		row0 = _mm256_add_epi64(_mm256_add_epi64(row0, row1), my);
		row3 = _mm256_shuffle_epi8(_mm256_xor_si256(row3, row0), r16);
		row2 = _mm256_add_epi64(row2, row3);
		row1 = _mm256_xor_si256(row1, row2);
		row1 = _mm256_or_si256(_mm256_add_epi64(row1, row1), _mm256_srli_epi64(row1, 63));

		row1 = _mm256_permute4x64_epi64(row1, 0x93);
		row2 = _mm256_permute4x64_epi64(row2, 0x4e);
		row3 = _mm256_permute4x64_epi64(row3, 0x39);
	}
	_mm256_storeu_si256((__m256i *)&ctx->h[0], _mm256_xor_si256(r0_save, _mm256_xor_si256(row0, row2)));
	_mm256_storeu_si256((__m256i *)&ctx->h[4], _mm256_xor_si256(r1_save, _mm256_xor_si256(row1, row3)));
}

static void blake2b_blocks(blake2b_ctx *ctx, const uint8_t *data, size_t blocks, int last) {
	int lvl = b2b_simd_level();
	while (blocks--) {
		if (!last) {
			ctx->t[0] += 128;
			if (ctx->t[0] < 128) ctx->t[1]++;
		}
		if (lvl == 2) {
			blake2b_compress_avx512vl(ctx, data, last);
		} else if (lvl == 1) {
			blake2b_compress_avx2(ctx, data, last);
		} else {
			blake2b_compress_scalar(ctx, data, last);
		}
		data += 128;
	}
}
#endif
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#if defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_ASIMD
#define HWCAP_ASIMD (1UL << 1)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

extern void hw_blake2b_blocks_arm64_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);

static int cpu_has_b2b_neon(void) {
#if defined(__linux__)
	return (getauxval(AT_HWCAP) & HWCAP_ASIMD) != 0;
#elif defined(__APPLE__)
	return 1;
#else
	return 0;
#endif
}

static _Atomic int g_b2b_neon = -1;

static int use_b2b_neon(void) {
	int v = atomic_load_explicit(&g_b2b_neon, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_b2b_neon();
		atomic_store_explicit(&g_b2b_neon, v, memory_order_relaxed);
	}
	return v;
}

static void blake2b_blocks(blake2b_ctx *ctx, const uint8_t *data, size_t blocks, int last) {
	if (use_b2b_neon()) {
		hw_blake2b_blocks_arm64_asm(ctx->h, ctx->t, data, blocks, last);
		return;
	}
	while (blocks--) {
		if (!last) {
			ctx->t[0] += 128;
			if (ctx->t[0] < 128) ctx->t[1]++;
		}
		blake2b_compress_scalar(ctx, data, last);
		data += 128;
	}
}
#else
static void blake2b_blocks(blake2b_ctx *ctx, const uint8_t *data, size_t blocks, int last) {
	while (blocks--) {
		if (!last) {
			ctx->t[0] += 128;
			if (ctx->t[0] < 128) ctx->t[1]++;
		}
		blake2b_compress_scalar(ctx, data, last);
		data += 128;
	}
}
#endif

void hw_blake2b(const void *data, size_t len, uint8_t *out, size_t outlen) {
	if (outlen < 1) return;
	if (outlen > HW_BLAKE2B_MAX) outlen = HW_BLAKE2B_MAX;
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
	int lvl = b2b_simd_level();
	if (lvl == 2) {
		hw_blake2b_avx512_asm(data, len, out, outlen);
		return;
	}
	if (lvl == 1) {
		hw_blake2b_avx2_asm(data, len, out, outlen);
		return;
	}
#endif
	blake2b_ctx ctx;
	for (int i = 0; i < 8; i++) ctx.h[i] = BLAKE2B_IV[i];
	ctx.h[0] ^= 0x01010000ULL ^ (uint64_t)outlen; // parameter block: no key, fanout 1, depth 1
	ctx.t[0] = 0;
	ctx.t[1] = 0;
	const uint8_t *in = data;
	if (len > 128) {
		size_t blocks = (len - 1) / 128;
		blake2b_blocks(&ctx, in, blocks, 0);
		in += blocks * 128;
		len -= blocks * 128;
	}
	ctx.t[0] += len;
	if (ctx.t[0] < len) ctx.t[1]++;
	if (len) memcpy(ctx.b, in, len);
	if (len < 128) memset(ctx.b + len, 0, 128 - len);
	blake2b_blocks(&ctx, ctx.b, 1, 1);
	for (size_t i = 0; i < outlen; i++) out[i] = (uint8_t)(ctx.h[i >> 3] >> (8 * (i & 7)));
}
