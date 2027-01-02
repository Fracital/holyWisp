/*
 * holywisp/sha1.h implementation (FIPS 180-1). Dispatches to SHA-NI assembly on x86-64 ELF
 * and ARMv8 Crypto (SHA1) assembly on AArch64 when available, with a C11 scalar fallback.
 */
#include "holywisp/sha1.h"

#include <stdatomic.h>
#include <string.h>

#if !(defined(__aarch64__) && defined(__ARM_FEATURE_CRYPTO) && defined(HW_NO_ASM))
static uint32_t rol(uint32_t v, int bits) {
	return (v << bits) | (v >> (32 - bits));
}

static void sha1_block_scalar(uint32_t h[5], const uint8_t block[64]) {
	uint32_t w[80];
	for (int i = 0; i < 16; i++) {
		w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 |
		       (uint32_t)block[i * 4 + 3];
	}
	for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20) {
			f = (b & c) | (~b & d);
			k = 0x5A827999;
		} else if (i < 40) {
			f = b ^ c ^ d;
			k = 0x6ED9EBA1;
		} else if (i < 60) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8F1BBCDC;
		} else {
			f = b ^ c ^ d;
			k = 0xCA62C1D6;
		}
		uint32_t t = rol(a, 5) + f + e + k + w[i];
		e = d;
		d = c;
		c = rol(b, 30);
		b = a;
		a = t;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}
#endif

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>

static int cpu_has_sha1_ni(void) {
	unsigned a, b, c, d;
	if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_SSSE3) || !(c & bit_SSE4_1)) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	return (b & bit_SHA) != 0;
}

static _Atomic int g_sha1_ni = -1;

static int use_sha1_ni(void) {
	int v = atomic_load_explicit(&g_sha1_ni, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_sha1_ni();
		atomic_store_explicit(&g_sha1_ni, v, memory_order_relaxed);
	}
	return v;
}

#if defined(__ELF__) && !defined(HW_NO_ASM)
extern void hw_sha1_blocks_shani_asm(uint32_t h[5], const uint8_t *p, size_t blocks);
extern void hw_sha1_shani_asm(const uint8_t *data, size_t len, uint8_t out[HW_SHA1_LEN]);

static void sha1_blocks_shani(uint32_t h[5], const uint8_t *p, size_t blocks) {
	hw_sha1_blocks_shani_asm(h, p, blocks);
}
#else
__attribute__((target("sha,sse4.1"))) static void sha1_blocks_shani(uint32_t h[5], const uint8_t *p, size_t blocks) {
	const __m128i shuf = _mm_set_epi64x(0x0001020304050607LL, 0x08090a0b0c0d0e0fLL);
	__m128i abcd = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)h), 0x1b);
	__m128i e0 = _mm_set_epi32((int)h[4], 0, 0, 0);

	while (blocks--) {
		__m128i abcd_save = abcd;
		__m128i e0_save = e0;

		__m128i msg0 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 0)), shuf);
		__m128i msg1 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 16)), shuf);
		__m128i msg2 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 32)), shuf);
		__m128i msg3 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 48)), shuf);
		p += 64;

		e0 = _mm_add_epi32(e0, msg0);
		__m128i e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 0);

		e1 = _mm_sha1nexte_epu32(e1, msg1);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
		msg0 = _mm_sha1msg1_epu32(msg0, msg1);

		e0 = _mm_sha1nexte_epu32(e0, msg2);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 0);
		msg1 = _mm_sha1msg1_epu32(msg1, msg2);
		msg0 = _mm_xor_si128(msg0, msg2);

		e1 = _mm_sha1nexte_epu32(e1, msg3);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
		msg2 = _mm_sha1msg1_epu32(msg2, msg3);
		msg1 = _mm_xor_si128(msg1, msg3);
		msg0 = _mm_sha1msg2_epu32(msg0, msg3);

		e0 = _mm_sha1nexte_epu32(e0, msg0);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 0);
		msg3 = _mm_sha1msg1_epu32(msg3, msg0);
		msg2 = _mm_xor_si128(msg2, msg0);
		msg1 = _mm_sha1msg2_epu32(msg1, msg0);

		e1 = _mm_sha1nexte_epu32(e1, msg1);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
		msg0 = _mm_sha1msg1_epu32(msg0, msg1);
		msg3 = _mm_xor_si128(msg3, msg1);
		msg2 = _mm_sha1msg2_epu32(msg2, msg1);

		e0 = _mm_sha1nexte_epu32(e0, msg2);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 1);
		msg1 = _mm_sha1msg1_epu32(msg1, msg2);
		msg0 = _mm_xor_si128(msg0, msg2);
		msg3 = _mm_sha1msg2_epu32(msg3, msg2);

		e1 = _mm_sha1nexte_epu32(e1, msg3);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
		msg2 = _mm_sha1msg1_epu32(msg2, msg3);
		msg1 = _mm_xor_si128(msg1, msg3);
		msg0 = _mm_sha1msg2_epu32(msg0, msg3);

		e0 = _mm_sha1nexte_epu32(e0, msg0);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 1);
		msg3 = _mm_sha1msg1_epu32(msg3, msg0);
		msg2 = _mm_xor_si128(msg2, msg0);
		msg1 = _mm_sha1msg2_epu32(msg1, msg0);

		e1 = _mm_sha1nexte_epu32(e1, msg1);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
		msg0 = _mm_sha1msg1_epu32(msg0, msg1);
		msg3 = _mm_xor_si128(msg3, msg1);
		msg2 = _mm_sha1msg2_epu32(msg2, msg1);

		e0 = _mm_sha1nexte_epu32(e0, msg2);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 2);
		msg1 = _mm_sha1msg1_epu32(msg1, msg2);
		msg0 = _mm_xor_si128(msg0, msg2);
		msg3 = _mm_sha1msg2_epu32(msg3, msg2);

		e1 = _mm_sha1nexte_epu32(e1, msg3);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
		msg2 = _mm_sha1msg1_epu32(msg2, msg3);
		msg1 = _mm_xor_si128(msg1, msg3);
		msg0 = _mm_sha1msg2_epu32(msg0, msg3);

		e0 = _mm_sha1nexte_epu32(e0, msg0);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 2);
		msg3 = _mm_sha1msg1_epu32(msg3, msg0);
		msg2 = _mm_xor_si128(msg2, msg0);
		msg1 = _mm_sha1msg2_epu32(msg1, msg0);

		e1 = _mm_sha1nexte_epu32(e1, msg1);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
		msg0 = _mm_sha1msg1_epu32(msg0, msg1);
		msg3 = _mm_xor_si128(msg3, msg1);
		msg2 = _mm_sha1msg2_epu32(msg2, msg1);

		e0 = _mm_sha1nexte_epu32(e0, msg2);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 2);
		msg1 = _mm_sha1msg1_epu32(msg1, msg2);
		msg0 = _mm_xor_si128(msg0, msg2);
		msg3 = _mm_sha1msg2_epu32(msg3, msg2);

		e1 = _mm_sha1nexte_epu32(e1, msg3);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);
		msg2 = _mm_sha1msg1_epu32(msg2, msg3);
		msg1 = _mm_xor_si128(msg1, msg3);
		msg0 = _mm_sha1msg2_epu32(msg0, msg3);

		e0 = _mm_sha1nexte_epu32(e0, msg0);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 3);
		msg3 = _mm_sha1msg1_epu32(msg3, msg0);
		msg2 = _mm_xor_si128(msg2, msg0);
		msg1 = _mm_sha1msg2_epu32(msg1, msg0);

		e1 = _mm_sha1nexte_epu32(e1, msg1);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);
		msg3 = _mm_xor_si128(msg3, msg1);
		msg2 = _mm_sha1msg2_epu32(msg2, msg1);

		e0 = _mm_sha1nexte_epu32(e0, msg2);
		e1 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e0, 3);
		msg3 = _mm_sha1msg2_epu32(msg3, msg2);

		e1 = _mm_sha1nexte_epu32(e1, msg3);
		e0 = abcd;
		abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);

		e0 = _mm_sha1nexte_epu32(e0, e0_save);
		abcd = _mm_add_epi32(abcd, abcd_save);
	}
	_mm_storeu_si128((__m128i *)h, _mm_shuffle_epi32(abcd, 0x1b));
	h[4] = (uint32_t)_mm_extract_epi32(e0, 3);
}
#endif

static void sha1_blocks(uint32_t h[5], const uint8_t *p, size_t blocks) {
	if (use_sha1_ni()) {
		sha1_blocks_shani(h, p, blocks);
		return;
	}
	while (blocks--) {
		sha1_block_scalar(h, p);
		p += 64;
	}
}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#if defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_SHA1
#define HWCAP_SHA1 (1UL << 5)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

extern void hw_sha1_blocks_arm64_asm(uint32_t h[5], const uint8_t *p, size_t blocks);

static int cpu_has_arm_sha1(void) {
#if defined(__linux__)
	return (getauxval(AT_HWCAP) & HWCAP_SHA1) != 0;
#elif defined(__APPLE__)
	int v = 0;
	size_t n = sizeof(v);
	return sysctlbyname("hw.optional.arm.FEAT_SHA1", &v, &n, NULL, 0) == 0 && v == 1;
#elif defined(__ARM_FEATURE_CRYPTO)
	return 1;
#else
	return 0;
#endif
}

static _Atomic int g_arm_sha1 = -1;

static int use_arm_sha1(void) {
	int v = atomic_load_explicit(&g_arm_sha1, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_arm_sha1();
		atomic_store_explicit(&g_arm_sha1, v, memory_order_relaxed);
	}
	return v;
}

static void sha1_blocks(uint32_t h[5], const uint8_t *p, size_t blocks) {
	if (use_arm_sha1()) {
		hw_sha1_blocks_arm64_asm(h, p, blocks);
		return;
	}
	while (blocks--) {
		sha1_block_scalar(h, p);
		p += 64;
	}
}
#elif defined(__aarch64__) && defined(__ARM_FEATURE_CRYPTO)
#include <arm_neon.h>

static void sha1_blocks(uint32_t h[5], const uint8_t *p, size_t blocks) {
	const uint32x4_t k0 = vdupq_n_u32(0x5A827999u);
	const uint32x4_t k1 = vdupq_n_u32(0x6ED9EBA1u);
	const uint32x4_t k2 = vdupq_n_u32(0x8F1BBCDCu);
	const uint32x4_t k3 = vdupq_n_u32(0xCA62C1D6u);
	uint32x4_t abcd = vld1q_u32(h);
	uint32_t e0 = h[4];

	while (blocks--) {
		uint32x4_t abcd_save = abcd;
		uint32_t e0_save = e0;
		uint32x4_t m0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 0)));
		uint32x4_t m1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16)));
		uint32x4_t m2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 32)));
		uint32x4_t m3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 48)));
		p += 64;
		uint32x4_t t;
		uint32_t e1;

#define ARM_SHA1_R(op, kv, mA, mB, mC, mD, update)                     \
	do {                                                               \
		t = vaddq_u32(mA, kv);                                         \
		e1 = vsha1h_u32(vgetq_lane_u32(abcd, 0));                      \
		abcd = op(abcd, e0, t);                                        \
		e0 = e1;                                                       \
		if (update) mA = vsha1su1q_u32(vsha1su0q_u32(mA, mB, mC), mD); \
	} while (0)
		ARM_SHA1_R(vsha1cq_u32, k0, m0, m1, m2, m3, 1);
		ARM_SHA1_R(vsha1cq_u32, k0, m1, m2, m3, m0, 1);
		ARM_SHA1_R(vsha1cq_u32, k0, m2, m3, m0, m1, 1);
		ARM_SHA1_R(vsha1cq_u32, k0, m3, m0, m1, m2, 1);
		ARM_SHA1_R(vsha1cq_u32, k0, m0, m1, m2, m3, 1);

		ARM_SHA1_R(vsha1pq_u32, k1, m1, m2, m3, m0, 1);
		ARM_SHA1_R(vsha1pq_u32, k1, m2, m3, m0, m1, 1);
		ARM_SHA1_R(vsha1pq_u32, k1, m3, m0, m1, m2, 1);
		ARM_SHA1_R(vsha1pq_u32, k1, m0, m1, m2, m3, 1);
		ARM_SHA1_R(vsha1pq_u32, k1, m1, m2, m3, m0, 1);

		ARM_SHA1_R(vsha1mq_u32, k2, m2, m3, m0, m1, 1);
		ARM_SHA1_R(vsha1mq_u32, k2, m3, m0, m1, m2, 1);
		ARM_SHA1_R(vsha1mq_u32, k2, m0, m1, m2, m3, 1);
		ARM_SHA1_R(vsha1mq_u32, k2, m1, m2, m3, m0, 1);
		ARM_SHA1_R(vsha1mq_u32, k2, m2, m3, m0, m1, 1);

		ARM_SHA1_R(vsha1pq_u32, k3, m3, m0, m1, m2, 1);
		ARM_SHA1_R(vsha1pq_u32, k3, m0, m1, m2, m3, 0);
		ARM_SHA1_R(vsha1pq_u32, k3, m1, m2, m3, m0, 0);
		ARM_SHA1_R(vsha1pq_u32, k3, m2, m3, m0, m1, 0);
		ARM_SHA1_R(vsha1pq_u32, k3, m3, m0, m1, m2, 0);
#undef ARM_SHA1_R
		abcd = vaddq_u32(abcd, abcd_save);
		e0 += e0_save;
	}
	vst1q_u32(h, abcd);
	h[4] = e0;
}
#else
static void sha1_blocks(uint32_t h[5], const uint8_t *p, size_t blocks) {
	while (blocks--) {
		sha1_block_scalar(h, p);
		p += 64;
	}
}
#endif

void hw_sha1(const void *data, size_t len, uint8_t out[HW_SHA1_LEN]) {
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
	if (use_sha1_ni()) {
		hw_sha1_shani_asm(data, len, out);
		return;
	}
#endif
	uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
	const uint8_t *p = data;
	size_t blocks = len / 64;
	if (blocks) {
		sha1_blocks(h, p, blocks);
		p += blocks * 64;
	}
	size_t remaining = len - blocks * 64;
	size_t tail_len = remaining + 1 <= 56 ? 64 : 128;
	uint8_t tail[128];
	if (remaining) memcpy(tail, p, remaining);
	tail[remaining] = 0x80;
	memset(tail + remaining + 1, 0, tail_len - remaining - 1 - 8);
	uint64_t bits_be = __builtin_bswap64((uint64_t)len * 8);
	memcpy(tail + tail_len - 8, &bits_be, 8);
	sha1_blocks(h, tail, tail_len / 64);
	for (int i = 0; i < 5; i++) {
		uint32_t be = __builtin_bswap32(h[i]);
		memcpy(out + i * 4, &be, 4);
	}
}
