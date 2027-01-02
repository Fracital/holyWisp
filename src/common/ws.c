/*
 * holywisp/ws.h implementation.
 */
#include "holywisp/ws.h"

#include "holywisp/base64.h"
#include "holywisp/hw.h"
#include "holywisp/sha1.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---------------------------------------------------------------------------------- framing

static inline uint16_t ws_rd16_be(const uint8_t *p) {
	uint16_t v;
	memcpy(&v, p, sizeof(v));
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
	v = __builtin_bswap16(v);
#endif
	return v;
}

static inline uint64_t ws_rd64_be(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}

int hw_ws_parse_header(const uint8_t *data, size_t len, hw_ws_frame *f) {
	if (HW_UNLIKELY(len < 2)) return HW_ERR_AGAIN;
	uint8_t b0 = data[0];
	uint8_t b1 = data[1];
	// Fast path for FIN=1, RSV=0, opcode=BINARY (both masked client frames and unmasked server frames).
	if (HW_LIKELY(b0 == 0x82)) {
		uint8_t code = b1 & 0x7F;
		uint8_t masked = b1 >> 7;
		size_t mlen = (size_t)masked * 4u;
		f->fin = 1;
		f->rsv = 0;
		f->opcode = HW_WS_BINARY;
		f->masked = masked;
		if (code <= 125) {
			size_t hlen = 2 + mlen;
			if (HW_UNLIKELY(len < hlen)) return HW_ERR_AGAIN;
			f->payload_len = code;
			if (masked) memcpy(f->mask, data + 2, 4);
			f->header_len = hlen;
			return (int)hlen;
		}
		if (HW_LIKELY(code == 126)) {
			size_t hlen = 4 + mlen;
			if (HW_UNLIKELY(len < hlen)) return HW_ERR_AGAIN;
			uint64_t plen = ws_rd16_be(data + 2);
			if (HW_UNLIKELY(plen < 126)) return HW_ERR_PROTOCOL;
			f->payload_len = plen;
			if (masked) memcpy(f->mask, data + 4, 4);
			f->header_len = hlen;
			return (int)hlen;
		}
		size_t hlen = 10 + mlen;
		if (HW_UNLIKELY(len < hlen)) return HW_ERR_AGAIN;
		uint64_t plen = ws_rd64_be(data + 2);
		// Single unsigned range check rejects both non-minimal (< 65536) and MSB-set (>= 2^63).
		if (HW_UNLIKELY(plen - 65536u > UINT64_C(0x7FFFFFFFFFFFFFFF) - 65536u)) return HW_ERR_PROTOCOL;
		f->payload_len = plen;
		if (masked) memcpy(f->mask, data + 10, 4);
		f->header_len = hlen;
		return (int)hlen;
	}
	f->fin = b0 >> 7;
	f->rsv = (b0 >> 4) & 0x7;
	f->opcode = b0 & 0x0F;
	f->masked = b1 >> 7;
	uint8_t code = b1 & 0x7F;
	size_t hlen = 2 + (size_t)f->masked * 4u;
	if (code == 126) hlen += 2;
	if (code == 127) hlen += 8;
	if (HW_UNLIKELY(len < hlen)) return HW_ERR_AGAIN;

	if (HW_UNLIKELY(f->rsv != 0)) return HW_ERR_PROTOCOL; // no extensions negotiated
	if (code <= 125) {
		f->payload_len = code;
	} else if (code == 126) {
		uint64_t plen = ws_rd16_be(data + 2);
		if (HW_UNLIKELY(plen < 126)) return HW_ERR_PROTOCOL; // not minimally encoded
		f->payload_len = plen;
	} else {
		uint64_t plen = ws_rd64_be(data + 2);
		if (HW_UNLIKELY(plen - 65536u > UINT64_C(0x7FFFFFFFFFFFFFFF) - 65536u)) return HW_ERR_PROTOCOL;
		f->payload_len = plen;
	}
	// Valid RFC 6455 opcodes: 0..2 (data) and 8..10 (control).
	if (HW_UNLIKELY(!((0x0707u >> f->opcode) & 1u))) return HW_ERR_PROTOCOL;
	if (HW_UNLIKELY(f->opcode >= 0x8 && (!f->fin || f->payload_len > 125))) return HW_ERR_PROTOCOL;
	if (f->masked) memcpy(f->mask, data + hlen - 4, 4);
	f->header_len = hlen;
	return (int)hlen;
}

// Build a 32-bit mask key already rotated by (offset & 3), eliminating the scalar alignment prologue.
static inline uint32_t mask_rot32(const uint8_t mask[4], size_t offset) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	uint32_t m32;
	memcpy(&m32, mask, 4);
	unsigned sh = (unsigned)(offset & 3u) * 8u;
	if (sh) m32 = (m32 >> sh) | (m32 << (32u - sh));
	return m32;
#else
	size_t r = offset & 3u;
	uint8_t b[4] = {mask[r], mask[(r + 1u) & 3u], mask[(r + 2u) & 3u], mask[(r + 3u) & 3u]};
	uint32_t m32;
	memcpy(&m32, b, 4);
	return m32;
#endif
}

// Branchless / loop-free 0..15 byte tail cascade (safe for both dst == src and dst != src).
static inline void mask_tail15(uint8_t *dst, const uint8_t *src, size_t rem, uint32_t m32) {
	size_t i = 0;
	if (rem & 8u) {
		uint64_t m64 = (uint64_t)m32 | ((uint64_t)m32 << 32);
		uint64_t v;
		memcpy(&v, src + i, 8);
		v ^= m64;
		memcpy(dst + i, &v, 8);
		i += 8;
	}
	if (rem & 4u) {
		uint32_t v;
		memcpy(&v, src + i, 4);
		v ^= m32;
		memcpy(dst + i, &v, 4);
		i += 4;
	}
	if (rem & 2u) {
		uint16_t v;
		memcpy(&v, src + i, 2);
		v ^= (uint16_t)m32;
		memcpy(dst + i, &v, 2);
		i += 2;
		m32 >>= 16;
	}
	if (rem & 1u) dst[i] = src[i] ^ (uint8_t)m32;
}

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>

#if defined(__linux__) && !defined(HW_NO_ASM)
extern void hw_ws_mask_avx512bw_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
extern void hw_ws_mask_avx512_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
extern void hw_ws_mask_avx2_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
#else
__attribute__((target("avx2"))) static size_t mask_v32_avx2_run(uint8_t *dst, const uint8_t *src, size_t len,
                                                                uint32_t m32) {
	__m256i key = _mm256_set1_epi32((int)m32);
	size_t i = 0;
	for (; len - i >= 128; i += 128) {
		__m256i v0 = _mm256_loadu_si256((const __m256i *)(src + i));
		__m256i v1 = _mm256_loadu_si256((const __m256i *)(src + i + 32));
		__m256i v2 = _mm256_loadu_si256((const __m256i *)(src + i + 64));
		__m256i v3 = _mm256_loadu_si256((const __m256i *)(src + i + 96));
		_mm256_storeu_si256((__m256i *)(dst + i), _mm256_xor_si256(v0, key));
		_mm256_storeu_si256((__m256i *)(dst + i + 32), _mm256_xor_si256(v1, key));
		_mm256_storeu_si256((__m256i *)(dst + i + 64), _mm256_xor_si256(v2, key));
		_mm256_storeu_si256((__m256i *)(dst + i + 96), _mm256_xor_si256(v3, key));
	}
	for (; len - i >= 32; i += 32) {
		__m256i v = _mm256_loadu_si256((const __m256i *)(src + i));
		_mm256_storeu_si256((__m256i *)(dst + i), _mm256_xor_si256(v, key));
	}
	return i;
}

__attribute__((target(HW_EVEX512 "avx512f"))) static size_t mask_v64_avx512_run(uint8_t *dst, const uint8_t *src,
                                                                                size_t len, uint32_t m32) {
	__m512i key = _mm512_set1_epi32((int)m32);
	size_t i = 0;
	for (; len - i >= 256; i += 256) {
		__m512i v0 = _mm512_loadu_si512((const void *)(src + i));
		__m512i v1 = _mm512_loadu_si512((const void *)(src + i + 64));
		__m512i v2 = _mm512_loadu_si512((const void *)(src + i + 128));
		__m512i v3 = _mm512_loadu_si512((const void *)(src + i + 192));
		_mm512_storeu_si512((void *)(dst + i), _mm512_xor_si512(v0, key));
		_mm512_storeu_si512((void *)(dst + i + 64), _mm512_xor_si512(v1, key));
		_mm512_storeu_si512((void *)(dst + i + 128), _mm512_xor_si512(v2, key));
		_mm512_storeu_si512((void *)(dst + i + 192), _mm512_xor_si512(v3, key));
	}
	for (; len - i >= 64; i += 64) {
		__m512i v = _mm512_loadu_si512((const void *)(src + i));
		_mm512_storeu_si512((void *)(dst + i), _mm512_xor_si512(v, key));
	}
	if (len - i >= 32) {
		__m256i k256 = _mm512_castsi512_si256(key);
		__m256i v = _mm256_loadu_si256((const __m256i *)(src + i));
		_mm256_storeu_si256((__m256i *)(dst + i), _mm256_xor_si256(v, k256));
		i += 32;
	}
	return i;
}
#endif

// 0 = baseline (SSE2), 1 = AVX2, 2 = AVX-512F, 3 = AVX-512F+BW. Checked once via CPUID + XGETBV (XCR0).
static int cpu_mask_level(void) {
	unsigned a, b, c, d;
	if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	if ((lo & 6) != 6) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	// AVX-512 requires XCR0 bits for opmask (5), ZMM_Hi256 (6), Hi16_ZMM (7) = 0xE0 alongside SSE/AVX (0x06).
	if ((lo & 0xe6) == 0xe6 && (b & bit_AVX512F)) return (b & bit_AVX512BW) ? 3 : 2;
	return (b & bit_AVX2) ? 1 : 0;
}

static _Atomic int g_mask_level = -1;

static int mask_level(void) {
	int lvl = atomic_load_explicit(&g_mask_level, memory_order_relaxed);
	if (lvl < 0) {
		lvl = cpu_mask_level();
		atomic_store_explicit(&g_mask_level, lvl, memory_order_relaxed);
	}
	return lvl;
}

static inline void mask_run(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32) {
	size_t i = 0;
	if (len >= 64) {
		int lvl = mask_level();
#if defined(__linux__) && !defined(HW_NO_ASM)
		if (lvl >= 3) {
			hw_ws_mask_avx512bw_asm(dst, src, len, m32);
			return;
		}
		if (lvl >= 2) {
			hw_ws_mask_avx512_asm(dst, src, len, m32);
			return;
		}
		if (lvl >= 1) {
			hw_ws_mask_avx2_asm(dst, src, len, m32);
			return;
		}
#else
		if (lvl >= 2) {
			i = mask_v64_avx512_run(dst, src, len, m32);
		} else if (lvl >= 1 && len >= 128) {
			i = mask_v32_avx2_run(dst, src, len, m32);
		}
#endif
	}
	// Baseline SSE2 handles <64 B directly (zero CPUID/vzeroupper overhead on RTT/churn/wisp-js)
	// and cleans up 16-byte chunks after AVX2/AVX-512 fallback.
	if (len - i >= 16) {
		__m128i key = _mm_set1_epi32((int)m32);
		for (; len - i >= 64; i += 64) {
			__m128i v0 = _mm_loadu_si128((const __m128i *)(src + i));
			__m128i v1 = _mm_loadu_si128((const __m128i *)(src + i + 16));
			__m128i v2 = _mm_loadu_si128((const __m128i *)(src + i + 32));
			__m128i v3 = _mm_loadu_si128((const __m128i *)(src + i + 48));
			_mm_storeu_si128((__m128i *)(dst + i), _mm_xor_si128(v0, key));
			_mm_storeu_si128((__m128i *)(dst + i + 16), _mm_xor_si128(v1, key));
			_mm_storeu_si128((__m128i *)(dst + i + 32), _mm_xor_si128(v2, key));
			_mm_storeu_si128((__m128i *)(dst + i + 48), _mm_xor_si128(v3, key));
		}
		for (; len - i >= 16; i += 16) {
			__m128i v = _mm_loadu_si128((const __m128i *)(src + i));
			_mm_storeu_si128((__m128i *)(dst + i), _mm_xor_si128(v, key));
		}
	}
	if (i < len) mask_tail15(dst + i, src + i, len - i, m32);
}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#include <arm_neon.h>
#if defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_ASIMD
#define HWCAP_ASIMD (1UL << 1)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

extern void hw_ws_mask_neon_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);

static int cpu_has_arm_asimd(void) {
#if defined(__linux__)
	return (getauxval(AT_HWCAP) & HWCAP_ASIMD) != 0;
#elif defined(__APPLE__)
	int v = 0;
	size_t n = sizeof(v);
	if (sysctlbyname("hw.optional.arm.FEAT_AdvSIMD", &v, &n, NULL, 0) == 0 && v == 1) return 1;
	v = 0;
	n = sizeof(v);
	return sysctlbyname("hw.optional.neon", &v, &n, NULL, 0) == 0 && v == 1;
#else
	return 1;
#endif
}

static _Atomic int g_arm_asimd = -1;

static int use_arm_asimd(void) {
	int v = atomic_load_explicit(&g_arm_asimd, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_arm_asimd();
		atomic_store_explicit(&g_arm_asimd, v, memory_order_relaxed);
	}
	return v;
}

static inline void mask_run(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32) {
	if (use_arm_asimd()) {
		hw_ws_mask_neon_asm(dst, src, len, m32);
		return;
	}
	size_t i = 0;
	uint64_t m64 = (uint64_t)m32 | ((uint64_t)m32 << 32);
	for (; len - i >= 16; i += 16) {
		uint64_t v0, v1;
		memcpy(&v0, src + i, 8);
		memcpy(&v1, src + i + 8, 8);
		v0 ^= m64;
		v1 ^= m64;
		memcpy(dst + i, &v0, 8);
		memcpy(dst + i + 8, &v1, 8);
	}
	if (i < len) mask_tail15(dst + i, src + i, len - i, m32);
}
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>

// ARM32 (ARMv7/v8) NEON: 64 bytes/iter unrolled across 4 128-bit Q registers.
static inline void mask_run(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32) {
	size_t i = 0;
	if (len >= 16) {
		uint8x16_t key = vreinterpretq_u8_u32(vdupq_n_u32(m32));
		for (; len - i >= 64; i += 64) {
			uint8x16_t v0 = vld1q_u8(src + i);
			uint8x16_t v1 = vld1q_u8(src + i + 16);
			uint8x16_t v2 = vld1q_u8(src + i + 32);
			uint8x16_t v3 = vld1q_u8(src + i + 48);
			vst1q_u8(dst + i, veorq_u8(v0, key));
			vst1q_u8(dst + i + 16, veorq_u8(v1, key));
			vst1q_u8(dst + i + 32, veorq_u8(v2, key));
			vst1q_u8(dst + i + 48, veorq_u8(v3, key));
		}
		for (; len - i >= 16; i += 16) {
			vst1q_u8(dst + i, veorq_u8(vld1q_u8(src + i), key));
		}
	}
	if (i < len) mask_tail15(dst + i, src + i, len - i, m32);
}
#else
static inline void mask_run(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32) {
	size_t i = 0;
	uint64_t m64 = (uint64_t)m32 | ((uint64_t)m32 << 32);
	for (; len - i >= 16; i += 16) {
		uint64_t v0, v1;
		memcpy(&v0, src + i, 8);
		memcpy(&v1, src + i + 8, 8);
		v0 ^= m64;
		v1 ^= m64;
		memcpy(dst + i, &v0, 8);
		memcpy(dst + i + 8, &v1, 8);
	}
	if (i < len) mask_tail15(dst + i, src + i, len - i, m32);
}
#endif

void hw_ws_mask(uint8_t *data, size_t len, const uint8_t mask[4], size_t offset) {
	if (len == 0) return;
	mask_run(data, data, len, mask_rot32(mask, offset));
}

void hw_ws_mask_copy(uint8_t *dst, const uint8_t *src, size_t len, const uint8_t mask[4], size_t offset) {
	if (len == 0) return;
	mask_run(dst, src, len, mask_rot32(mask, offset));
}

size_t hw_ws_header_len(uint64_t payload_len, int masked) {
	size_t n = 2;
	if (payload_len > 65535) {
		n += 8;
	} else if (payload_len > 125) {
		n += 2;
	}
	return n + (masked ? 4 : 0);
}

size_t hw_ws_write_header(uint8_t out[HW_WS_MAX_HEADER], int fin, uint8_t opcode, uint64_t payload_len,
                          const uint8_t *mask) {
	out[0] = (uint8_t)((fin ? 0x80 : 0) | (opcode & 0x0F));
	uint8_t mbit = mask ? 0x80 : 0;
	size_t n;
	if (payload_len <= 125) {
		out[1] = (uint8_t)(mbit | (uint8_t)payload_len);
		if (!mask) return 2;
		n = 2;
	} else if (payload_len <= 65535) {
		out[1] = (uint8_t)(mbit | 126);
		uint16_t be16 = __builtin_bswap16((uint16_t)payload_len);
		memcpy(out + 2, &be16, 2);
		if (!mask) return 4;
		n = 4;
	} else {
		out[1] = (uint8_t)(mbit | 127);
		uint64_t be = __builtin_bswap64(payload_len);
		memcpy(out + 2, &be, 8);
		if (!mask) return 10;
		n = 10;
	}
	memcpy(out + n, mask, 4);
	return n + 4;
}

void hw_ws_accept_key(const char *key, char out[HW_WS_ACCEPT_LEN + 1]) {
	char cat[128];
	const size_t glen = sizeof(HW_WS_GUID) - 1;
	size_t klen = strlen(key);
	if (klen > sizeof(cat) - glen) klen = sizeof(cat) - glen;
	memcpy(cat, key, klen);
	memcpy(cat + klen, HW_WS_GUID, glen);
	uint8_t digest[HW_SHA1_LEN];
	hw_sha1(cat, klen + glen, digest);
	hw_base64_encode(digest, sizeof(digest), out, HW_WS_ACCEPT_LEN + 1);
}

// ---------------------------------------------------------------------------------- HTTP

#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
extern size_t hw_http_head_end_avx512bw_asm(const uint8_t *data, size_t len, size_t start);
extern size_t hw_http_find_crlf_clean_avx512bw_asm(const uint8_t *p, size_t n);
extern int hw_http_check_rline_avx512bw_asm(const uint8_t *p, size_t n);
extern int hw_http_check_token_avx512bw_asm(const uint8_t *p, size_t n);
extern size_t hw_http_head_end_avx2_asm(const uint8_t *data, size_t len, size_t start);
#endif
#if defined(__aarch64__) && !defined(HW_NO_ASM)
extern size_t hw_http_head_end_neon_asm(const uint8_t *data, size_t len, size_t start);
extern size_t hw_http_find_crlf_clean_neon_asm(const uint8_t *p, size_t n);
extern int hw_http_check_rline_neon_asm(const uint8_t *p, size_t n);
extern int hw_http_check_token_neon_asm(const uint8_t *p, size_t n);
#endif

size_t hw_http_head_end(const uint8_t *data, size_t len, size_t from) {
	// The terminator may straddle what was looked at before: its last byte is the first new one.
	size_t i = from > 3 ? from : 3;
	if (i >= len) return 0;
#if defined(__x86_64__)
#if defined(__ELF__) && !defined(HW_NO_ASM)
	if (len - i >= 32) {
		int lvl = mask_level();
		if (lvl >= 3) return hw_http_head_end_avx512bw_asm(data, len, i);
		if (lvl >= 1) return hw_http_head_end_avx2_asm(data, len, i);
	}
#endif
	if (len >= 19 && i + 16 <= len) {
		const __m128i nl = _mm_set1_epi8('\n');
		for (; i + 16 <= len; i += 16) {
			__m128i v0 = _mm_loadu_si128((const __m128i *)(data + i));
			__m128i v2 = _mm_loadu_si128((const __m128i *)(data + i - 2));
			unsigned mask = (unsigned)_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(v0, nl), _mm_cmpeq_epi8(v2, nl)));
			while (mask) {
				unsigned bit = (unsigned)__builtin_ctz(mask);
				size_t p = i + bit;
				if (data[p - 3] == '\r' && data[p - 1] == '\r') return p + 1;
				mask &= mask - 1u;
			}
		}
	}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
	if (len - i >= 32 && use_arm_asimd()) return hw_http_head_end_neon_asm(data, len, i);
	if (len >= 19 && i + 16 <= len && use_arm_asimd()) {
		const uint8x16_t nl = vdupq_n_u8('\n');
		for (; i + 16 <= len; i += 16) {
			uint8x16_t hits = vandq_u8(vceqq_u8(vld1q_u8(data + i), nl), vceqq_u8(vld1q_u8(data + i - 2), nl));
			if (vmaxvq_u8(hits) != 0) {
				for (size_t k = 0; k < 16; k++) {
					size_t p = i + k;
					if (data[p - 3] == '\r' && data[p - 2] == '\n' && data[p - 1] == '\r' && data[p] == '\n') {
						return p + 1;
					}
				}
			}
		}
	}
#endif
	for (; i < len; i++) {
		if (data[i - 3] == '\r' && data[i - 2] == '\n' && data[i - 1] == '\r' && data[i] == '\n') return i + 1;
	}
	return 0;
}

// Find "\r\n\r\n"; returns the length through it or 0.
static size_t find_head_end(const uint8_t *data, size_t len) {
	return hw_http_head_end(data, len, 0);
}

static void copy_trimmed(char *dst, size_t cap, const char *src, size_t n) {
	while (n > 0 && isspace((unsigned char)src[0])) {
		src++;
		n--;
	}
	while (n > 0 && isspace((unsigned char)src[n - 1])) n--;
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

// ASCII case-insensitive equality for TCHAR-validated header names against lowercase literals
// holding only 'a'..'z' and '-' (CR is rejected by TCHAR_TBL, so | 0x20 is exact).
static inline int eq_ci_hdr(const char *s, const char *lower_lit, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (((unsigned char)s[i] | 0x20u) != (unsigned char)lower_lit[i]) return 0;
	}
	return 1;
}

static inline int ascii_eq_ci_n(const char *s, const char *lower_lit, size_t n) {
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32u);
		if (c != (unsigned char)lower_lit[i]) return 0;
	}
	return 1;
}

// Comma-separated token list contains `want` (lowercase ASCII literal, case-insensitive)?
static int token_list_has(const char *list, size_t list_len, const char *want, size_t wl) {
	if (list_len == wl) return ascii_eq_ci_n(list, want, wl);
	const char *p = list;
	const char *end = list + list_len;
	while (p < end) {
		while (p < end && (*p == ' ' || *p == ',' || *p == '\t')) p++;
		const char *start = p;
		while (p < end && *p != ',') p++;
		size_t n = (size_t)(p - start);
		while (n > 0 && isspace((unsigned char)start[n - 1])) n--;
		if (n == wl && ascii_eq_ci_n(start, want, wl)) return 1;
	}
	return 0;
}

// The first token of a comma-separated header, verbatim. A subprotocol must be echoed exactly as
// the client sent it (browsers compare byte for byte), so no case folding here.
static void first_token(char *dst, size_t cap, const char *list) {
	while (*list == ' ' || *list == '\t') list++;
	size_t n = 0;
	while (list[n] && list[n] != ',' && !isspace((unsigned char)list[n]) && n + 1 < cap) {
		dst[n] = list[n];
		n++;
	}
	dst[n] = '\0';
}

// A header name or method is a token (RFC 9110): letters, digits and these marks, nothing else.
static const uint8_t TCHAR_TBL[256] = {
    ['!'] = 1, ['#'] = 1, ['$'] = 1, ['%'] = 1, ['&'] = 1, ['\''] = 1, ['*'] = 1, ['+'] = 1, ['-'] = 1, ['.'] = 1,
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1,  ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1,  ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1,  ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,  ['^'] = 1, ['_'] = 1, ['`'] = 1, ['a'] = 1,
    ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1,  ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1,
    ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1,  ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1,
    ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1, ['|'] = 1,  ['~'] = 1,
};

static inline int is_token_char(unsigned char c) {
	return TCHAR_TBL[c];
}

// Compact overlapping copy for non-overlapping short strings (0..32B) to avoid PLT memcpy calls
// while keeping hw_http_parse_request_head I-cache footprint small.
static inline void ws_copy_short(char *dst, const char *src, size_t n) {
	if (n >= 16) {
		uint8_t a[16], b[16];
		memcpy(a, src, 16);
		memcpy(b, src + n - 16, 16);
		memcpy(dst, a, 16);
		memcpy(dst + n - 16, b, 16);
	} else if (n >= 8) {
		uint64_t a, b;
		memcpy(&a, src, 8);
		memcpy(&b, src + n - 8, 8);
		memcpy(dst, &a, 8);
		memcpy(dst + n - 8, &b, 8);
	} else if (n >= 4) {
		uint32_t a, b;
		memcpy(&a, src, 4);
		memcpy(&b, src + n - 4, 4);
		memcpy(dst, &a, 4);
		memcpy(dst + n - 4, &b, 4);
	} else if (n >= 1) {
		dst[0] = src[0];
		dst[n - 1] = src[n - 1];
		dst[n >> 1] = src[n >> 1];
	}
}

static inline void ws_copy_str(char *dst, const char *src, size_t n) {
	if (HW_LIKELY(n <= 32)) {
		ws_copy_short(dst, src, n);
	} else {
		memcpy(dst, src, n);
	}
	dst[n] = '\0';
}

// Single-pass scan for CRLF at end of a header value, rejecting '\0', bare '\n', and bare '\r'.
// Peels the first 16 bytes (most HTTP header values end in <16B), then unrolls 32B/iter with SSE2
// (no vzeroupper cost).
#if defined(__x86_64__)
static inline const char *find_value_cr_sse2(const char *s, const char *end, __m128i cr, __m128i nl, __m128i z) {
	if (end - s >= 16) {
		__m128i v = _mm_loadu_si128((const __m128i *)s);
		__m128i hit = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, cr), _mm_cmpeq_epi8(v, nl)), _mm_cmpeq_epi8(v, z));
		unsigned mask = (unsigned)_mm_movemask_epi8(hit);
		if (mask) {
			s += (unsigned)__builtin_ctz(mask);
			if (HW_UNLIKELY(*s != '\r' || s + 1 >= end || s[1] != '\n')) return NULL;
			return s;
		}
		s += 16;
		while (end - s >= 32) {
			__m128i v0 = _mm_loadu_si128((const __m128i *)s);
			__m128i v1 = _mm_loadu_si128((const __m128i *)(s + 16));
			__m128i h0 =
			    _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v0, cr), _mm_cmpeq_epi8(v0, nl)), _mm_cmpeq_epi8(v0, z));
			__m128i h1 =
			    _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v1, cr), _mm_cmpeq_epi8(v1, nl)), _mm_cmpeq_epi8(v1, z));
			if (_mm_movemask_epi8(_mm_or_si128(h0, h1))) {
				unsigned m0 = (unsigned)_mm_movemask_epi8(h0);
				if (m0) {
					s += (unsigned)__builtin_ctz(m0);
				} else {
					s += 16 + (unsigned)__builtin_ctz((unsigned)_mm_movemask_epi8(h1));
				}
				if (HW_UNLIKELY(*s != '\r' || s + 1 >= end || s[1] != '\n')) return NULL;
				return s;
			}
			s += 32;
		}
		if (end - s >= 16) {
			v = _mm_loadu_si128((const __m128i *)s);
			hit = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, cr), _mm_cmpeq_epi8(v, nl)), _mm_cmpeq_epi8(v, z));
			mask = (unsigned)_mm_movemask_epi8(hit);
			if (mask) {
				s += (unsigned)__builtin_ctz(mask);
				if (HW_UNLIKELY(*s != '\r' || s + 1 >= end || s[1] != '\n')) return NULL;
				return s;
			}
			s += 16;
		}
	}
	for (; s < end; s++) {
		unsigned char c = (unsigned char)*s;
		if (c <= '\r') {
			if (c == '\r') {
				if (HW_UNLIKELY(s + 1 >= end || s[1] != '\n')) return NULL;
				return s;
			}
			if (HW_UNLIKELY(c == '\0' || c == '\n')) return NULL;
		}
	}
	return NULL;
}
#else
static inline const char *find_value_cr_scalar(const char *s, const char *end) {
	for (; s < end; s++) {
		unsigned char c = (unsigned char)*s;
		if (c <= '\r') {
			if (c == '\r') {
				if (HW_UNLIKELY(s + 1 >= end || s[1] != '\n')) return NULL;
				return s;
			}
			if (HW_UNLIKELY(c == '\0' || c == '\n')) return NULL;
		}
	}
	return NULL;
}
#endif

static inline void parse_connection_hdr(const char *val, size_t val_len, int *connection, uint8_t *conn_close,
                                        uint8_t *conn_keepalive) {
	if (val_len == 7 && ascii_eq_ci_n(val, "upgrade", 7)) {
		*connection = 1;
		return;
	}
	if (val_len == 5 && ascii_eq_ci_n(val, "close", 5)) {
		*conn_close = 1;
		return;
	}
	if (val_len == 10 && ascii_eq_ci_n(val, "keep-alive", 10)) {
		*conn_keepalive = 1;
		return;
	}
	const char *p = val;
	const char *end = val + val_len;
	while (p < end) {
		while (p < end && (*p == ' ' || *p == ',' || *p == '\t')) p++;
		const char *start = p;
		while (p < end && *p != ',') p++;
		size_t n = (size_t)(p - start);
		while (n > 0 && isspace((unsigned char)start[n - 1])) n--;
		if (n == 7 && ascii_eq_ci_n(start, "upgrade", 7)) {
			*connection = 1;
		} else if (n == 5 && ascii_eq_ci_n(start, "close", 5)) {
			*conn_close = 1;
		} else if (n == 10 && ascii_eq_ci_n(start, "keep-alive", 10)) {
			*conn_keepalive = 1;
		}
	}
}

static inline const char *scan_tchar(const char *p, const char *end) {
	while (end - p >= 4 && (TCHAR_TBL[(unsigned char)p[0]] & TCHAR_TBL[(unsigned char)p[1]] &
	                        TCHAR_TBL[(unsigned char)p[2]] & TCHAR_TBL[(unsigned char)p[3]])) {
		p += 4;
	}
	while (p < end && TCHAR_TBL[(unsigned char)*p]) p++;
	return p;
}

int hw_http_parse_request_head(const uint8_t *data, size_t head, hw_http_request *req) {
	if (HW_UNLIKELY(head == 0 || head > HW_HTTP_MAX_REQUEST)) return HW_ERR_PROTOCOL;
	// Initialize only scalar/string-start fields instead of zeroing the ~271 KiB headers table.
	req->method[0] = '\0';
	req->path[0] = '\0';
	req->host[0] = '\0';
	req->ws_key[0] = '\0';
	req->ws_protocol[0] = '\0';
	req->is_websocket = 0;
	req->http_minor = 0;
	req->conn_close = 0;
	req->conn_keepalive = 0;
	req->header_count = 0;

	const char *p = (const char *)data;
	const char *end = p + head;

	// Single-pass request line: METHOD SP PATH SP HTTP/1.x CRLF.
	const char *q = scan_tchar(p, end);
	if (HW_UNLIKELY(q == p || q == end || *q != ' ')) return HW_ERR_PROTOCOL;
	size_t mlen = (size_t)(q - p);
	if (HW_UNLIKELY(mlen >= sizeof(req->method))) return HW_ERR_PROTOCOL;
	int is_get = (mlen == 3 && p[0] == 'G' && p[1] == 'E' && p[2] == 'T');
	ws_copy_short(req->method, p, mlen);
	req->method[mlen] = '\0';

	const char *path_start = q + 1;
	q = path_start;
	while (q < end) {
		unsigned char c = (unsigned char)*q;
		if (c <= 0x20 || c == 0x7f) {
			if (HW_LIKELY(c == ' ')) break;
			return HW_ERR_PROTOCOL;
		}
		q++;
	}
	if (HW_UNLIKELY(q == path_start || end - q < 11)) return HW_ERR_PROTOCOL;
	size_t plen = (size_t)(q - path_start);
	if (HW_UNLIKELY(plen >= sizeof(req->path))) return HW_ERR_PROTOCOL;
	const char *ver = q + 1;
	if (HW_UNLIKELY(memcmp(ver, "HTTP/1.", 7) != 0 || (ver[7] != '1' && ver[7] != '0') || ver[8] != '\r' ||
	                ver[9] != '\n')) {
		return HW_ERR_PROTOCOL;
	}
	req->http_minor = (uint8_t)(ver[7] - '0');
	ws_copy_str(req->path, path_start, plen);

	// Hoist SSE2 delimiter vectors once per request head (not per header line).
#if defined(__x86_64__)
	const __m128i v_cr = _mm_set1_epi8('\r');
	const __m128i v_nl = _mm_set1_epi8('\n');
	const __m128i v_zero = _mm_setzero_si128();
#endif

	// Every header goes into the table as it was sent, or the head is refused. What the table
	// drops, cuts or folds is what a client uses to hide the header its proxy wrote, or to pass
	// off one of its own: a proxy and this parser must never disagree on what a header says.
	int upgrade = 0, connection = 0, version13 = 0, host_count = 0, hcount = 0;
	p = ver + 10;
	while (p < end) {
		if (p + 2 <= end && p[0] == '\r' && p[1] == '\n') {
			if (HW_UNLIKELY(p + 2 != end)) return HW_ERR_PROTOCOL;
			break;
		}
		// Single-pass header name scan validates tchar, rejects obs-fold/empty names, and finds ':'.
		const char *name_start = p;
		p = scan_tchar(p, end);
		if (HW_UNLIKELY(p == name_start || p == end || *p != ':')) return HW_ERR_PROTOCOL;
		size_t name_len = (size_t)(p - name_start);
		if (HW_UNLIKELY(name_len >= sizeof(req->headers[0].name))) return HW_ERR_PROTOCOL;

		// Skip leading OWS, then scan value once for CRLF while rejecting '\0', bare '\n', bare '\r'.
		const char *val_start = p + 1;
		while (val_start < end && (*val_start == ' ' || *val_start == '\t')) val_start++;
#if defined(__x86_64__)
		const char *cr = find_value_cr_sse2(val_start, end, v_cr, v_nl, v_zero);
#else
		const char *cr = find_value_cr_scalar(val_start, end);
#endif
		if (HW_UNLIKELY(!cr)) return HW_ERR_PROTOCOL;

		const char *val_end = cr;
		while (val_end > val_start && (val_end[-1] == ' ' || val_end[-1] == '\t')) val_end--;
		size_t val_len = (size_t)(val_end - val_start);

		if (HW_UNLIKELY(hcount >= HW_HTTP_MAX_HEADERS)) return HW_ERR_PROTOCOL;
		hw_http_header *h = &req->headers[hcount++];
		ws_copy_str(h->name, name_start, name_len);
		h->cut = val_len >= sizeof(h->value);
		if (HW_UNLIKELY(h->cut)) val_len = sizeof(h->value) - 1;
		ws_copy_str(h->value, val_start, val_len);
		const char *val = h->value;

		switch (name_len) {
		case 4:
			if (eq_ci_hdr(name_start, "host", 4)) {
				if (HW_UNLIKELY(++host_count > 1)) return HW_ERR_PROTOCOL;
				if (HW_UNLIKELY(h->cut || val_len >= sizeof(req->host))) return HW_ERR_PROTOCOL;
				ws_copy_str(req->host, val, val_len);
			}
			break;
		case 7:
			if (eq_ci_hdr(name_start, "upgrade", 7)) upgrade = token_list_has(val, val_len, "websocket", 9);
			break;
		case 10:
			if (eq_ci_hdr(name_start, "connection", 10)) {
				parse_connection_hdr(val, val_len, &connection, &req->conn_close, &req->conn_keepalive);
			}
			break;
		case 17:
			if (eq_ci_hdr(name_start, "sec-websocket-key", 17)) {
				size_t klen = val_len < sizeof(req->ws_key) - 1 ? val_len : sizeof(req->ws_key) - 1;
				ws_copy_str(req->ws_key, val, klen);
			}
			break;
		case 21:
			if (eq_ci_hdr(name_start, "sec-websocket-version", 21)) {
				version13 = token_list_has(val, val_len, "13", 2);
			}
			break;
		case 22:
			if (eq_ci_hdr(name_start, "sec-websocket-protocol", 22)) {
				first_token(req->ws_protocol, sizeof(req->ws_protocol), val);
			}
			break;
		default:
			break;
		}
		p = cr + 2;
	}
	req->header_count = hcount;
	if (HW_UNLIKELY(req->http_minor >= 1 && host_count == 0)) return HW_ERR_PROTOCOL;
	req->is_websocket = upgrade && connection && version13 && req->ws_key[0] && is_get;
	return (int)head;
}

int hw_http_parse_request(const uint8_t *data, size_t len, hw_http_request *req) {
	size_t head = find_head_end(data, len);
	if (head == 0) return len >= HW_HTTP_MAX_REQUEST ? HW_ERR_PROTOCOL : HW_ERR_AGAIN;
	return hw_http_parse_request_head(data, head, req);
}

const char *hw_http_header_get(const hw_http_request *req, const char *name) {
	if (!name || !name[0]) return NULL;
	unsigned char c0 = (unsigned char)name[0] | 0x20u;
	for (int i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (((unsigned char)hn[0] | 0x20u) == c0 && strcasecmp(hn, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

int hw_http_header_all(const hw_http_request *req, const char *name, const char **values, int cap, int *cut) {
	int n = 0;
	*cut = 0;
	if (!name || !name[0]) return 0;
	unsigned char c0 = (unsigned char)name[0] | 0x20u;
	for (int i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (((unsigned char)hn[0] | 0x20u) != c0 || strcasecmp(hn, name) != 0) continue;
		if (req->headers[i].cut) *cut = 1;
		if (n < cap) values[n] = req->headers[i].value;
		n++;
	}
	return n;
}

// Whether s can be written into a request head as one word: not empty, and no space or control
// byte that would end the word or the line it is on.
static int is_head_word(const char *s) {
	if (!*s) return 0;
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c <= 0x20 || c == 0x7f) return 0;
	}
	return 1;
}

static char *ws_put_u16(char *dst, uint16_t v) {
	char tmp[5];
	int n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v = (uint16_t)(v / 10u);
	} while (v != 0);
	while (n > 0) *dst++ = tmp[--n];
	return dst;
}

size_t hw_http_write_upgrade(char *out, size_t cap, const char *host, uint16_t port, const char *path,
                             const char key[25], const char *protocol, const char *extra) {
	if (!is_head_word(host) || !is_head_word(path)) return 0;
	if (protocol && *protocol && !is_head_word(protocol)) return 0;
	static const char s_get[] = "GET ";
	static const char s_ver[] = " HTTP/1.1\r\nHost: ";
	static const char s_hdr[] = "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ";
	static const char s_wsver[] = "\r\nSec-WebSocket-Version: 13\r\n";
	static const char s_proto[] = "Sec-WebSocket-Protocol: ";
	char pbuf[6];
	char *pe = ws_put_u16(pbuf, port);
	size_t port_len = (size_t)(pe - pbuf);
	size_t path_len = strlen(path);
	size_t host_len = strlen(host);
	size_t key_len = strlen(key);
	size_t proto_len = (protocol && *protocol) ? strlen(protocol) : 0;
	size_t extra_len = extra ? strlen(extra) : 0;
	size_t proto_total = proto_len ? (sizeof(s_proto) - 1) + proto_len + 2u : 0u;
	size_t need = (sizeof(s_get) - 1) + path_len + (sizeof(s_ver) - 1) + host_len + 1u + port_len +
	              (sizeof(s_hdr) - 1) + key_len + (sizeof(s_wsver) - 1) + proto_total + extra_len + 2u;
	if (need >= cap) return 0;
	char *d = out;
	memcpy(d, s_get, sizeof(s_get) - 1);
	d += sizeof(s_get) - 1;
	memcpy(d, path, path_len);
	d += path_len;
	memcpy(d, s_ver, sizeof(s_ver) - 1);
	d += sizeof(s_ver) - 1;
	memcpy(d, host, host_len);
	d += host_len;
	*d++ = ':';
	memcpy(d, pbuf, port_len);
	d += port_len;
	memcpy(d, s_hdr, sizeof(s_hdr) - 1);
	d += sizeof(s_hdr) - 1;
	memcpy(d, key, key_len);
	d += key_len;
	memcpy(d, s_wsver, sizeof(s_wsver) - 1);
	d += sizeof(s_wsver) - 1;
	if (proto_len) {
		memcpy(d, s_proto, sizeof(s_proto) - 1);
		d += sizeof(s_proto) - 1;
		memcpy(d, protocol, proto_len);
		d += proto_len;
		*d++ = '\r';
		*d++ = '\n';
	}
	if (extra_len) {
		memcpy(d, extra, extra_len);
		d += extra_len;
	}
	*d++ = '\r';
	*d++ = '\n';
	*d = '\0';
	return (size_t)(d - out);
}

int hw_http_parse_upgrade_response(const uint8_t *data, size_t len, const char *expected_accept, char *protocol,
                                   size_t protocol_cap) {
	size_t head = find_head_end(data, len);
	if (head == 0) return len >= HW_HTTP_MAX_REQUEST ? HW_ERR_PROTOCOL : HW_ERR_AGAIN;
	const char *p = (const char *)data;
	const char *end = p + head;
	if (head < 12 || strncmp(p, "HTTP/1.1 101", 12) != 0) return HW_ERR_PROTOCOL;
	int accept_ok = 0;
	if (protocol_cap) protocol[0] = '\0';
	const char *eol = memchr(p, '\n', head);
	p = eol + 1;
	while (p < end) {
		eol = memchr(p, '\n', (size_t)(end - p));
		if (!eol) break;
		size_t line_len = (size_t)(eol - p);
		if (line_len > 0 && p[line_len - 1] == '\r') line_len--;
		if (line_len == 0) break;
		const char *colon = memchr(p, ':', line_len);
		if (colon) {
			size_t name_len = (size_t)(colon - p);
			char val[512];
			copy_trimmed(val, sizeof(val), colon + 1, line_len - name_len - 1);
			if (name_len == 20 && strncasecmp(p, "Sec-WebSocket-Accept", 20) == 0) {
				accept_ok = strcmp(val, expected_accept) == 0;
			} else if (name_len == 22 && strncasecmp(p, "Sec-WebSocket-Protocol", 22) == 0 && protocol_cap) {
				first_token(protocol, protocol_cap, val);
			}
		}
		p = eol + 1;
	}
	return accept_ok ? (int)head : HW_ERR_PROTOCOL;
}
