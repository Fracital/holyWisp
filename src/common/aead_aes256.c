/*
 * src/common/aead_aes256.c - AES-256 and AES-256-GCM (FIPS 197, NIST SP 800-38D).
 *
 * Runtime dispatch on x86-64 ELF:
 *   level 2: VAES-512 + VPCLMULQDQ + AVX-512F/VL/BW (src/common/asm/aes256_gcm_vaes_x64.S)
 *   level 1: AES-NI + PCLMULQDQ + SSE4.1 + SSSE3 (src/common/asm/aes256_gcm_vaes_x64.S)
 *   level 0: portable constant-time bitsliced AES-256 + hole-multiplied GHASH (no tables)
 */
#include "holywisp/aead.h"
#include "holywisp/hw.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
#include <cpuid.h>
#define HW_AES256_X64_ASM 1

_Static_assert(offsetof(hw_aes256gcm, htable) + 4 * sizeof(uint64_t) == 272, "OFF256_H1 mismatch");
_Static_assert(offsetof(hw_aes256gcm, rk_sw) == 528, "OFF256_RK_SW mismatch");
_Static_assert(offsetof(hw_aes256gcm, hp_rev) == 768, "OFF256_HP_REV mismatch");
_Static_assert(offsetof(hw_aes256gcm, hx_rev) == 1024, "OFF256_HX_REV mismatch");
_Static_assert(sizeof(hw_aead_piece) == 24, "hw_aead_piece size mismatch");
_Static_assert(offsetof(hw_aead_piece, at) == 0, "hw_aead_piece.at mismatch");
_Static_assert(offsetof(hw_aead_piece, len) == 8, "hw_aead_piece.len mismatch");
_Static_assert(offsetof(hw_aead_piece, src) == 16, "hw_aead_piece.src mismatch");

extern void hw_aes256_encrypt_aesni_asm(const uint8_t rk_sw[15 * 16], const uint8_t in[16], uint8_t out[16]);
extern void hw_gcm256_aesni_init_asm(hw_aes256gcm *g);
extern void hw_gcm256_aesni_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                                     const uint8_t *in, size_t len, uint8_t *out);
extern int hw_gcm256_aesni_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                                    const uint8_t *in, size_t len, uint8_t *out);
extern void hw_gcm256_aesni_seal_pieces_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad,
                                            size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces,
                                            size_t npieces);

extern void hw_gcm256_vaes512_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad,
                                       size_t aad_len, const uint8_t *in, size_t len, uint8_t *out);
extern int hw_gcm256_vaes512_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad,
                                      size_t aad_len, const uint8_t *in, size_t len, uint8_t *out);
extern void hw_gcm256_vaes512_seal_pieces_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad,
                                              size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces,
                                              size_t npieces);
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#define HW_AES256_ARM64_ASM 1
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/auxv.h>
#ifndef AT_HWCAP
#define AT_HWCAP 16
#endif
#ifndef HWCAP_AES
#define HWCAP_AES (1UL << 3)
#endif
#ifndef HWCAP_PMULL
#define HWCAP_PMULL (1UL << 4)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif

_Static_assert(offsetof(hw_aes256gcm, aes.rk) == 0, "aes256_gcm_arm64.S expects aes.rk at offset 0");
_Static_assert(offsetof(hw_aes256gcm, htable) + 4 * sizeof(uint64_t) == 272,
               "aes256_gcm_arm64.S expects H^1..H^8 at offset 272");

extern void hw_aes256_encrypt_arm64_asm(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16]);
extern void hw_gcm256_arm64_init_asm(hw_aes256gcm *g);
extern void hw_gcm256_arm64_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                                     const uint8_t *in, size_t len, uint8_t *out);
extern int hw_gcm256_arm64_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                                    const uint8_t *in, size_t len, uint8_t *out);
#endif

#if defined(HW_AES256_X64_ASM)
static void *(*const volatile WIPE_FN256)(void *, int, size_t) = memset;
static void wipe256(void *p, size_t n) {
	WIPE_FN256(p, 0, n);
}
#endif

static inline uint32_t load_be32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline uint64_t load_be64(const uint8_t *p) {
	return ((uint64_t)load_be32(p) << 32) | (uint64_t)load_be32(p + 4);
}

static inline void store_be64(uint8_t *p, uint64_t v) {
	store_be32(p, (uint32_t)(v >> 32));
	store_be32(p + 4, (uint32_t)v);
}

static inline uint64_t load_le64(const uint8_t *p) {
	return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
	       ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) | ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static inline void store_le64(uint8_t *p, uint64_t v) {
	for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

// ---- Runtime CPU detection -----------------------------------------------------------------

static _Atomic int g_aes256_hw_level = -1; // -1 unprobed, 0 portable, 1 AES-NI, 2 VAES-512
static _Atomic int g_aes256_force = -1;    // -1 auto, 0/1/2 forced

static int detect_aes256_level(void) {
#if defined(HW_AES256_X64_ASM)
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (!__get_cpuid(1, &a, &b, &c, &d)) return 0;
	if (!(c & bit_AES) || !(c & bit_PCLMUL) || !(c & bit_SSE4_1) || !(c & bit_SSSE3)) return 0;
	if ((c & bit_OSXSAVE) && (c & bit_AVX)) {
		unsigned lo = 0, hi = 0;
		__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
		if ((lo & 0xe6) == 0xe6 && __get_cpuid_count(7, 0, &a, &b, &c, &d)) {
			if ((b & bit_AVX512F) && (b & bit_AVX512VL) && (b & bit_AVX512BW) && (c & bit_VAES) && (c & bit_VPCLMULQDQ)) {
				return 2;
			}
		}
	}
	return 1;
#elif defined(HW_AES256_ARM64_ASM)
#if defined(__linux__) || defined(__ANDROID__)
	unsigned long hwcap = getauxval(AT_HWCAP);
	return (hwcap & (HWCAP_AES | HWCAP_PMULL)) == (HWCAP_AES | HWCAP_PMULL) ? 1 : 0;
#elif defined(__APPLE__)
	int has_aes = 0, has_pmull = 0;
	size_t sz = sizeof(has_aes);
	if (sysctlbyname("hw.optional.arm.FEAT_AES", &has_aes, &sz, NULL, 0) != 0) return 0;
	sz = sizeof(has_pmull);
	if (sysctlbyname("hw.optional.arm.FEAT_PMULL", &has_pmull, &sz, NULL, 0) != 0) return 0;
	return (has_aes == 1 && has_pmull == 1) ? 1 : 0;
#else
	return 0;
#endif
#else
	return 0;
#endif
}

static int aes256_cpu_level(void) {
	int v = atomic_load_explicit(&g_aes256_hw_level, memory_order_relaxed);
	if (v < 0) {
		v = detect_aes256_level();
		atomic_store_explicit(&g_aes256_hw_level, v, memory_order_relaxed);
	}
	return v;
}

static int aes256_active_level(void) {
	int cpu = aes256_cpu_level();
	int forced = atomic_load_explicit(&g_aes256_force, memory_order_relaxed);
	if (forced >= 0 && forced <= cpu) return forced;
	return cpu;
}

int hw_aes256gcm_hw(void) {
	return aes256_active_level() > 0 ? 1 : 0;
}

int hw_aes256gcm_force_level(int level) {
	int prev = atomic_load_explicit(&g_aes256_force, memory_order_relaxed);
	if (level < -1) level = -1;
	if (level > 2) level = 2;
	atomic_store_explicit(&g_aes256_force, level, memory_order_relaxed);
	return prev;
}

// ---- Portable constant-time bitsliced AES-256 (Boyar-Peralta S-box, zero tables) -----------

static void aes256_sbox_bs(uint64_t q[8]) {
	uint64_t u0 = q[7], u1 = q[6], u2 = q[5], u3 = q[4], u4 = q[3], u5 = q[2], u6 = q[1], u7 = q[0];

	uint64_t t1 = u0 ^ u3, t2 = u0 ^ u5, t3 = u0 ^ u6, t4 = u3 ^ u5, t5 = u4 ^ u6;
	uint64_t t6 = t1 ^ t5, t7 = u1 ^ u2, t8 = u7 ^ t6, t9 = u7 ^ t7, t10 = t6 ^ t7;
	uint64_t t11 = u1 ^ u5, t12 = u2 ^ u5, t13 = t3 ^ t4, t14 = t6 ^ t11, t15 = t5 ^ t11;
	uint64_t t16 = t5 ^ t12, t17 = t9 ^ t16, t18 = u3 ^ u7, t19 = t7 ^ t18, t20 = t1 ^ t19;
	uint64_t t21 = u6 ^ u7, t22 = t7 ^ t21, t23 = t2 ^ t22, t24 = t2 ^ t10, t25 = t20 ^ t17;
	uint64_t t26 = t3 ^ t16, t27 = t1 ^ t12;

	uint64_t m1 = t13 & t6, m2 = t23 & t8, m3 = t14 ^ m1, m4 = t19 & u7, m5 = m4 ^ m1;
	uint64_t m6 = t3 & t16, m7 = t22 & t9, m8 = t26 ^ m6, m9 = t20 & t17, m10 = m9 ^ m6;
	uint64_t m11 = t1 & t15, m12 = t4 & t27, m13 = m12 ^ m11, m14 = t2 & t10, m15 = m14 ^ m11;
	uint64_t m16 = m3 ^ m2, m17 = m5 ^ t24, m18 = m8 ^ m7, m19 = m10 ^ m15, m20 = m16 ^ m13;
	uint64_t m21 = m17 ^ m15, m22 = m18 ^ m13, m23 = m19 ^ t25, m24 = m22 ^ m23, m25 = m22 & m20;
	uint64_t m26 = m21 ^ m25, m27 = m20 ^ m21, m28 = m23 ^ m25, m29 = m28 & m27, m30 = m26 & m24;
	uint64_t m31 = m20 & m23, m32 = m27 & m31, m33 = m27 ^ m25, m34 = m21 & m22, m35 = m24 & m34;
	uint64_t m36 = m24 ^ m25, m37 = m21 ^ m29, m38 = m32 ^ m33, m39 = m23 ^ m30, m40 = m35 ^ m36;
	uint64_t m41 = m38 ^ m40, m42 = m37 ^ m39, m43 = m37 ^ m38, m44 = m39 ^ m40, m45 = m42 ^ m41;
	uint64_t m46 = m44 & t6, m47 = m40 & t8, m48 = m39 & u7, m49 = m43 & t16, m50 = m38 & t9;
	uint64_t m51 = m37 & t17, m52 = m42 & t15, m53 = m45 & t27, m54 = m41 & t10, m55 = m44 & t13;
	uint64_t m56 = m40 & t23, m57 = m39 & t19, m58 = m43 & t3, m59 = m38 & t22, m60 = m37 & t20;
	uint64_t m61 = m42 & t1, m62 = m45 & t4, m63 = m41 & t2;

	uint64_t l0 = m61 ^ m62, l1 = m50 ^ m56, l2 = m46 ^ m48, l3 = m47 ^ m55, l4 = m54 ^ m58;
	uint64_t l5 = m49 ^ m61, l6 = m62 ^ l5, l7 = m46 ^ l3, l8 = m51 ^ m59, l9 = m52 ^ m53;
	uint64_t l10 = m53 ^ l4, l11 = m60 ^ l2, l12 = m48 ^ m51, l13 = m50 ^ l0, l14 = m52 ^ m61;
	uint64_t l15 = m55 ^ l1, l16 = m56 ^ l0, l17 = m57 ^ l1, l18 = m58 ^ l8, l19 = m63 ^ l4;
	uint64_t l20 = l0 ^ l1, l21 = l1 ^ l7, l22 = l3 ^ l12, l23 = l18 ^ l2, l24 = l15 ^ l9;
	uint64_t l25 = l6 ^ l10, l26 = l7 ^ l9, l27 = l8 ^ l10, l28 = l11 ^ l14, l29 = l11 ^ l17;

	q[7] = l6 ^ l24;
	q[6] = ~(l16 ^ l26);
	q[5] = ~(l19 ^ l28);
	q[4] = l6 ^ l21;
	q[3] = l20 ^ l22;
	q[2] = l25 ^ l29;
	q[1] = ~(l13 ^ l27);
	q[0] = ~(l6 ^ l23);
}

static void aes256_shift_rows(uint64_t q[8]) {
	for (int i = 0; i < 8; i++) {
		uint64_t x = q[i];
		q[i] = (x & 0x1111111111111111ULL) | ((x >> 4) & 0x0222022202220222ULL) |
		       ((x << 12) & 0x2000200020002000ULL) | ((x >> 8) & 0x0044004400440044ULL) |
		       ((x << 8) & 0x4400440044004400ULL) | ((x >> 12) & 0x0008000800080008ULL) |
		       ((x << 4) & 0x8880888088808880ULL);
	}
}

static inline uint64_t aes256_rot1(uint64_t x) {
	return ((x >> 1) & 0x7777777777777777ULL) | ((x << 3) & 0x8888888888888888ULL);
}

static inline uint64_t aes256_rot2(uint64_t x) {
	return ((x >> 2) & 0x3333333333333333ULL) | ((x << 2) & 0xccccccccccccccccULL);
}

static void aes256_mix_columns(uint64_t q[8]) {
	uint64_t t[8], s[8];
	for (int i = 0; i < 8; i++) {
		uint64_t r1 = aes256_rot1(q[i]);
		t[i] = q[i] ^ r1;
		s[i] = r1 ^ aes256_rot2(t[i]);
	}
	q[0] = s[0] ^ t[7];
	q[1] = s[1] ^ t[0] ^ t[7];
	q[2] = s[2] ^ t[1];
	q[3] = s[3] ^ t[2] ^ t[7];
	q[4] = s[4] ^ t[3] ^ t[7];
	q[5] = s[5] ^ t[4];
	q[6] = s[6] ^ t[5];
	q[7] = s[7] ^ t[6];
}

static uint64_t transpose8_256(uint64_t x) {
	uint64_t t = (x ^ (x >> 7)) & 0x00aa00aa00aa00aaULL;
	x ^= t ^ (t << 7);
	t = (x ^ (x >> 14)) & 0x0000cccc0000ccccULL;
	x ^= t ^ (t << 14);
	t = (x ^ (x >> 28)) & 0x00000000f0f0f0f0ULL;
	return x ^ t ^ (t << 28);
}

static void aes256_load_bs(uint64_t q[8], const uint8_t in[16], int b) {
	uint64_t lo = transpose8_256(load_le64(in));
	uint64_t hi = transpose8_256(load_le64(in + 8));
	for (int i = 0; i < 8; i++) {
		uint64_t unit = ((lo >> (8 * i)) & 0xff) | (((hi >> (8 * i)) & 0xff) << 8);
		q[i] |= unit << (16 * b);
	}
}

static void aes256_store_bs(const uint64_t q[8], uint8_t out[16], int b) {
	uint64_t lo = 0, hi = 0;
	for (int i = 0; i < 8; i++) {
		uint64_t unit = (q[i] >> (16 * b)) & 0xffff;
		lo |= (unit & 0xff) << (8 * i);
		hi |= (unit >> 8) << (8 * i);
	}
	store_le64(out, transpose8_256(lo));
	store_le64(out + 8, transpose8_256(hi));
}

static uint32_t aes256_sub_word(uint32_t w) {
	uint64_t q[8] = {0};
	uint8_t b[4];
	store_be32(b, w);
	for (int j = 0; j < 4; j++) {
		for (int i = 0; i < 8; i++) q[i] |= (uint64_t)((b[j] >> i) & 1) << j;
	}
	aes256_sbox_bs(q);
	uint8_t out[4] = {0};
	for (int j = 0; j < 4; j++) {
		for (int i = 0; i < 8; i++) out[j] |= (uint8_t)(((q[i] >> j) & 1) << i);
	}
	return load_be32(out);
}

static void aes256_bs_encrypt_4(const hw_aes256 *k, const uint8_t in[64], uint8_t out[64]) {
	uint64_t q[8] = {0};
	for (int b = 0; b < 4; b++) aes256_load_bs(q, in + 16 * b, b);
	for (int r = 0; r < 15; r++) {
		uint8_t kb[16];
		uint64_t rk_bs[8] = {0};
		for (int j = 0; j < 4; j++) store_be32(kb + 4 * j, k->rk[4 * r + j]);
		aes256_load_bs(rk_bs, kb, 0);
		for (int i = 0; i < 8; i++) q[i] ^= rk_bs[i] * 0x0001000100010001ULL;
		if (r < 14) {
			aes256_sbox_bs(q);
			aes256_shift_rows(q);
			if (r < 13) aes256_mix_columns(q);
		}
	}
	for (int b = 0; b < 4; b++) aes256_store_bs(q, out + 16 * b, b);
}

// ---- AES-256 Key Schedule & Block Encryption -----------------------------------------------

void hw_aes256_init(hw_aes256 *k, const uint8_t key[32]) {
	static const uint8_t rcon[8] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80};
	for (int i = 0; i < 8; i++) k->rk[i] = load_be32(key + 4 * i);
	for (int i = 8; i < 60; i++) {
		uint32_t t = k->rk[i - 1];
		if (i % 8 == 0) {
			t = aes256_sub_word((t << 8) | (t >> 24)) ^ ((uint32_t)rcon[i / 8 - 1] << 24);
		} else if (i % 8 == 4) {
			t = aes256_sub_word(t);
		}
		k->rk[i] = k->rk[i - 8] ^ t;
	}
}

void hw_aes256_encrypt(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16]) {
#if defined(HW_AES256_X64_ASM)
	if (aes256_active_level() > 0) {
		uint8_t rk_sw[15 * 16];
		for (int i = 0; i < 60; i++) store_be32(rk_sw + 4 * i, k->rk[i]);
		hw_aes256_encrypt_aesni_asm(rk_sw, in, out);
		wipe256(rk_sw, sizeof rk_sw);
		return;
	}
#elif defined(HW_AES256_ARM64_ASM)
	if (aes256_active_level() > 0) {
		hw_aes256_encrypt_arm64_asm(k, in, out);
		return;
	}
#endif
	uint8_t blk_in[64] = {0}, blk_out[64];
	memcpy(blk_in, in, 16);
	aes256_bs_encrypt_4(k, blk_in, blk_out);
	memcpy(out, blk_out, 16);
}

// ---- Portable constant-time GHASH (NIST SP 800-38D) --------------------------------------

static void ghash_mul_portable(const uint64_t x[2], const uint64_t h[2], uint64_t out[2]) {
	// Constant-time MSB-first schoolbook multiplication in GF(2^128) with GCM
	// polynomial x^128 + x^7 + x^2 + x + 1 (reflected R = 0xe100000000000000 << 64).
	uint64_t z0 = 0, z1 = 0;
	uint64_t v0 = h[0], v1 = h[1];
	for (int i = 0; i < 128; i++) {
		uint64_t word = (i < 64) ? x[0] : x[1];
		uint64_t bit = (word >> (63 - (i & 63))) & 1ULL;
		uint64_t mask = 0ULL - bit;
		z0 ^= v0 & mask;
		z1 ^= v1 & mask;

		uint64_t lsb = v1 & 1ULL;
		uint64_t rmask = 0ULL - lsb;
		v1 = (v1 >> 1) | (v0 << 63);
		v0 = (v0 >> 1) ^ (0xe100000000000000ULL & rmask);
	}
	out[0] = z0;
	out[1] = z1;
}

static void ghash_update_portable(uint64_t y[2], const uint64_t h[2], const uint8_t *p, size_t len) {
	while (len >= 16) {
		y[0] ^= load_be64(p);
		y[1] ^= load_be64(p + 8);
		ghash_mul_portable(y, h, y);
		p += 16;
		len -= 16;
	}
	if (len > 0) {
		uint8_t b[16] = {0};
		memcpy(b, p, len);
		y[0] ^= load_be64(b);
		y[1] ^= load_be64(b + 8);
		ghash_mul_portable(y, h, y);
	}
}

static void ghash_final_portable(uint64_t y[2], const uint64_t h[2], size_t aad_len, size_t len, uint8_t out[16]) {
	y[0] ^= (uint64_t)aad_len * 8ULL;
	y[1] ^= (uint64_t)len * 8ULL;
	ghash_mul_portable(y, h, y);
	store_be64(out, y[0]);
	store_be64(out + 8, y[1]);
}

static void ctr_portable(const hw_aes256 *k, const uint8_t nonce[12], uint32_t ctr, const uint8_t *in, size_t len,
                         uint8_t *out) {
	uint8_t cblk[64], ks[64];
	while (len > 0) {
		size_t nblk = (len + 15) / 16;
		if (nblk > 4) nblk = 4;
		for (size_t b = 0; b < 4; b++) {
			memcpy(cblk + 16 * b, nonce, 12);
			store_be32(cblk + 16 * b + 12, ctr + (uint32_t)b);
		}
		aes256_bs_encrypt_4(k, cblk, ks);
		size_t take = len < nblk * 16 ? len : nblk * 16;
		for (size_t i = 0; i < take; i++) out[i] = in[i] ^ ks[i];
		in += take;
		out += take;
		len -= take;
		ctr += (uint32_t)nblk;
	}
}

static void gcm256_tag_portable(const hw_aes256gcm *g, const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                                const uint8_t *ct, size_t len, uint8_t tag[16]) {
	uint64_t y[2] = {0, 0};
	uint64_t h[2] = {g->htable[0], g->htable[1]};
	ghash_update_portable(y, h, aad, aad_len);
	ghash_update_portable(y, h, ct, len);
	uint8_t s[16];
	ghash_final_portable(y, h, aad_len, len, s);
	uint8_t j0[64] = {0}, ej0[64];
	memcpy(j0, nonce, 12);
	store_be32(j0 + 12, 1);
	aes256_bs_encrypt_4(&g->aes, j0, ej0);
	for (int i = 0; i < 16; i++) tag[i] = s[i] ^ ej0[i];
}

// ---- Public AES-256-GCM API ----------------------------------------------------------------

void hw_aes256gcm_init(hw_aes256gcm *g, const uint8_t key[32]) {
	memset(g, 0, sizeof *g);
	hw_aes256_init(&g->aes, key);

	// Always fill portable H (big-endian u64 pair) so forcing level 0 always works.
	uint8_t zero[64] = {0}, hblk[64];
	aes256_bs_encrypt_4(&g->aes, zero, hblk);
	g->htable[0] = load_be64(hblk);
	g->htable[1] = load_be64(hblk + 8);

#if defined(HW_AES256_X64_ASM)
	for (int i = 0; i < 60; i++) store_be32(g->rk_sw + 4 * i, g->aes.rk[i]);
	if (aes256_cpu_level() > 0) {
		hw_gcm256_aesni_init_asm(g);
	}
#elif defined(HW_AES256_ARM64_ASM)
	if (aes256_cpu_level() > 0) {
		hw_gcm256_arm64_init_asm(g);
	}
#endif
}

void hw_aes256gcm_seal(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                       const uint8_t *in, size_t len, uint8_t *out) {
#if defined(HW_AES256_X64_ASM)
	int lvl = aes256_active_level();
	if (lvl == 2) {
		hw_gcm256_vaes512_seal_asm(g, nonce, aad, aad_len, in, len, out);
		return;
	}
	if (lvl == 1) {
		hw_gcm256_aesni_seal_asm(g, nonce, aad, aad_len, in, len, out);
		return;
	}
#elif defined(HW_AES256_ARM64_ASM)
	if (aes256_active_level() > 0) {
		hw_gcm256_arm64_seal_asm(g, nonce, aad, aad_len, in, len, out);
		return;
	}
#endif
	ctr_portable(&g->aes, nonce, 2, in, len, out);
	gcm256_tag_portable(g, nonce, aad, aad_len, out, len, out + len);
}

int hw_aes256gcm_open(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                      const uint8_t *in, size_t len, uint8_t *out) {
	if (len < HW_AEAD_TAG) return -1;
	size_t pt_len = len - HW_AEAD_TAG;
#if defined(HW_AES256_X64_ASM)
	int lvl = aes256_active_level();
	if (lvl == 2) {
		return hw_gcm256_vaes512_open_asm(g, nonce, aad, aad_len, in, pt_len, out);
	}
	if (lvl == 1) {
		return hw_gcm256_aesni_open_asm(g, nonce, aad, aad_len, in, pt_len, out);
	}
#elif defined(HW_AES256_ARM64_ASM)
	if (aes256_active_level() > 0) {
		return hw_gcm256_arm64_open_asm(g, nonce, aad, aad_len, in, pt_len, out);
	}
#endif
	uint8_t tag[16];
	gcm256_tag_portable(g, nonce, aad, aad_len, in, pt_len, tag);
	if (!hw_ct_equal(tag, in + pt_len, HW_AEAD_TAG)) {
		if (pt_len) memset(out, 0, pt_len);
		return -1;
	}
	ctr_portable(&g->aes, nonce, 2, in, pt_len, out);
	return 0;
}

void hw_aes256gcm_seal_pieces(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                              size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces, size_t npieces) {
#if defined(HW_AES256_X64_ASM)
	int lvl = aes256_active_level();
	if (lvl == 2) {
		hw_gcm256_vaes512_seal_pieces_asm(g, nonce, aad, aad_len, out, len, pieces, npieces);
		return;
	}
	if (lvl == 1) {
		hw_gcm256_aesni_seal_pieces_asm(g, nonce, aad, aad_len, out, len, pieces, npieces);
		return;
	}
#endif
	// Portable fallback: materialize plaintext into out then encrypt/tag in place.
	for (size_t i = 0; i < npieces; i++) {
		if (pieces[i].len > 0) memcpy(out + pieces[i].at, pieces[i].src, pieces[i].len);
	}
	hw_aes256gcm_seal(g, nonce, aad, aad_len, out, len, out);
}
