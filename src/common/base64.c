/*
 * holywisp/base64.h implementation. Dispatches to AVX-512 VBMI / AVX2 assembly on x86-64 ELF
 * and NEON ld3/tbl/st4 (encode) + ld4/tbl+tbx/st3 (decode) assembly on AArch64, with a strict
 * RFC 4648 C11 fallback.
 */
#include "holywisp/base64.h"

#include <stdatomic.h>

static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static const uint8_t DEC_LUT[256] = {
    ['A'] = 0,  ['B'] = 1,  ['C'] = 2,  ['D'] = 3,  ['E'] = 4,  ['F'] = 5,  ['G'] = 6,  ['H'] = 7,  ['I'] = 8,
    ['J'] = 9,  ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15, ['Q'] = 16, ['R'] = 17,
    ['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23, ['Y'] = 24, ['Z'] = 25, ['a'] = 26,
    ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31, ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35,
    ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39, ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44,
    ['t'] = 45, ['u'] = 46, ['v'] = 47, ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53,
    ['2'] = 54, ['3'] = 55, ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62,
    ['/'] = 63,
};

static inline int dec_val(uint8_t ch) {
	uint8_t v = DEC_LUT[ch];
	if (v == 0 && ch != 'A') return -1;
	return (int)v;
}

#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
#include <cpuid.h>

extern size_t hw_base64_encode_avx512vbmi_asm(const uint8_t *in, size_t len, char *out);
extern size_t hw_base64_encode_avx512bw_asm(const uint8_t *in, size_t len, char *out);
extern size_t hw_base64_encode_avx2_asm(const uint8_t *in, size_t len, char *out);
extern size_t hw_base64_decode_avx512vbmi_asm(const char *in, size_t len, uint8_t *out);
extern size_t hw_base64_decode_avx512bw_asm(const char *in, size_t len, uint8_t *out);
extern size_t hw_base64_decode_avx2_asm(const char *in, size_t len, uint8_t *out);

static int detect_b64_level(void) {
	unsigned a, b, c, d;
	if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	if ((lo & 6) != 6) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	if ((lo & 0xe6) == 0xe6 && (b & bit_AVX512F) && (b & bit_AVX512VL) && (b & bit_AVX512BW)) {
		return (c & bit_AVX512VBMI) ? 3 : 2;
	}
	if (b & bit_AVX2) return 1;
	return 0;
}

static _Atomic int g_b64_level = -1;

static int b64_level(void) {
	int v = atomic_load_explicit(&g_b64_level, memory_order_relaxed);
	if (v < 0) {
		v = detect_b64_level();
		atomic_store_explicit(&g_b64_level, v, memory_order_relaxed);
	}
	return v;
}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#if defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_ASIMD
#define HWCAP_ASIMD (1UL << 1)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

extern size_t hw_base64_encode_neon_asm(const uint8_t *in, size_t len, char *out);
extern size_t hw_base64_decode_neon_asm(const char *in, size_t len, uint8_t *out);

static int cpu_has_b64_neon(void) {
#if defined(__linux__)
	return (getauxval(AT_HWCAP) & HWCAP_ASIMD) != 0;
#elif defined(__APPLE__)
	return 1;
#else
	return 0;
#endif
}

static _Atomic int g_b64_neon = -1;

static int use_b64_neon(void) {
	int v = atomic_load_explicit(&g_b64_neon, memory_order_relaxed);
	if (v < 0) {
		v = cpu_has_b64_neon();
		atomic_store_explicit(&g_b64_neon, v, memory_order_relaxed);
	}
	return v;
}
#endif

size_t hw_base64_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	size_t need = HW_BASE64_LEN(len);
	if (out_cap < need) return 0;
	size_t o = 0;
	size_t i = 0;
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
	if (len >= 28) {
		int lvl = b64_level();
		if (lvl >= 3 && len >= 48) {
			i = hw_base64_encode_avx512vbmi_asm(in, len, out);
			o = (i / 3) * 4;
		} else if (lvl == 2 && len >= 52) {
			i = hw_base64_encode_avx512bw_asm(in, len, out);
			o = (i / 3) * 4;
		} else if (lvl >= 1) {
			i = hw_base64_encode_avx2_asm(in, len, out);
			o = (i / 3) * 4;
		}
	}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
	if (len >= 48 && use_b64_neon()) {
		i = hw_base64_encode_neon_asm(in, len, out);
		o = (i / 3) * 4;
	}
#endif
	while (i + 3 <= len) {
		uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2];
		out[o++] = ALPHABET[(v >> 18) & 63];
		out[o++] = ALPHABET[(v >> 12) & 63];
		out[o++] = ALPHABET[(v >> 6) & 63];
		out[o++] = ALPHABET[v & 63];
		i += 3;
	}
	if (len - i == 1) {
		uint32_t v = (uint32_t)in[i] << 16;
		out[o++] = ALPHABET[(v >> 18) & 63];
		out[o++] = ALPHABET[(v >> 12) & 63];
		out[o++] = '=';
		out[o++] = '=';
	} else if (len - i == 2) {
		uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8;
		out[o++] = ALPHABET[(v >> 18) & 63];
		out[o++] = ALPHABET[(v >> 12) & 63];
		out[o++] = ALPHABET[(v >> 6) & 63];
		out[o++] = '=';
	}
	out[o] = '\0';
	return o;
}

int hw_base64_decode(const char *in, size_t len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!out_len) return -1;
	*out_len = 0;
	if (len == 0) return 0;
	if (!in || (len & 3u) != 0) return -1;

	size_t pad = 0;
	if (in[len - 1] == '=') {
		pad++;
		if (in[len - 2] == '=') pad++;
	}
	size_t want = (len / 4) * 3 - pad;
	if (out_cap < want || !out) return -1;

	/* Leave the final 4-byte quantum for strict RFC 4648 padding validation. */
	size_t bulk = len - 4;
	size_t i = 0;
	size_t o = 0;
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
	if (bulk >= 32) {
		int lvl = b64_level();
		if (lvl >= 3 && bulk >= 64) {
			i = hw_base64_decode_avx512vbmi_asm(in, bulk, out);
			o = (i / 4) * 3;
		} else if (lvl == 2 && bulk >= 64) {
			i = hw_base64_decode_avx512bw_asm(in, bulk, out);
			o = (i / 4) * 3;
		} else if (lvl >= 1) {
			i = hw_base64_decode_avx2_asm(in, bulk, out);
			o = (i / 4) * 3;
		}
	}
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
	if (bulk >= 64 && use_b64_neon()) {
		i = hw_base64_decode_neon_asm(in, bulk, out);
		o = (i / 4) * 3;
	}
#endif
	while (i < bulk) {
		int a = dec_val((uint8_t)in[i]);
		int b = dec_val((uint8_t)in[i + 1]);
		int c = dec_val((uint8_t)in[i + 2]);
		int d = dec_val((uint8_t)in[i + 3]);
		if ((a | b | c | d) < 0) return -1;
		uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
		out[o++] = (uint8_t)(v >> 16);
		out[o++] = (uint8_t)(v >> 8);
		out[o++] = (uint8_t)v;
		i += 4;
	}

	/* Final 4-byte quantum with strict RFC 4648 section 3.5 padding checks. */
	int a = dec_val((uint8_t)in[i]);
	int b = dec_val((uint8_t)in[i + 1]);
	if ((a | b) < 0) return -1;
	if (pad == 2) {
		if ((b & 0x0fu) != 0) return -1;
		uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12);
		out[o++] = (uint8_t)(v >> 16);
	} else if (pad == 1) {
		int c = dec_val((uint8_t)in[i + 2]);
		if (c < 0 || (c & 0x03u) != 0) return -1;
		uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6);
		out[o++] = (uint8_t)(v >> 16);
		out[o++] = (uint8_t)(v >> 8);
	} else {
		int c = dec_val((uint8_t)in[i + 2]);
		int d = dec_val((uint8_t)in[i + 3]);
		if ((c | d) < 0) return -1;
		uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
		out[o++] = (uint8_t)(v >> 16);
		out[o++] = (uint8_t)(v >> 8);
		out[o++] = (uint8_t)v;
	}

	*out_len = o;
	return 0;
}
