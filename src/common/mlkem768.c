/*
 * src/common/mlkem768.c - Native FIPS 203 ML-KEM-768 with zero external dependencies.
 *
 * Implements FIPS 202 (SHA3-256, SHA3-512, SHAKE128, SHAKE256) and FIPS 203 ML-KEM-768
 * (Algorithms 5-21) in constant time with zero heap allocations.
 *
 * Runtime dispatch:
 *   x86-64 ELF: AVX2 NTT, InvNTT, BaseMul-Acc, Reduce, ToMont, ToBytes, and 4-way
 *               Keccak-f[1600] (src/common/asm/mlkem768_x64.S).
 *   AArch64:    NEON NTT and InvNTT (src/common/asm/mlkem768_arm64.S).
 *   Fallback:   portable constant-time C11.
 */
#include "holywisp/mlkem768.h"

#include "holywisp/aead.h"
#include "holywisp/sys.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)
#include <cpuid.h>
#define HW_MLKEM_X64_AVX2 1
extern void hw_mlkem768_ntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_invntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_basemul_acc_avx2_asm(int16_t r[256], const int16_t *a, const int16_t *b,
                                             const int16_t zetas[128]);
extern void hw_mlkem768_poly_reduce_avx2_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tomont_avx2_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tobytes_avx2_asm(uint8_t r[384], const int16_t a[256]);
extern void hw_keccak_f1600_x4_avx2_asm(uint64_t state[25 * 4]);
extern void hw_mlkem768_ntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_invntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_basemul_acc_avx512_asm(int16_t r[256], const int16_t *a, const int16_t *b,
                                               const int16_t zetas[128]);
extern void hw_mlkem768_poly_reduce_avx512_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tomont_avx512_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tobytes_avx512_asm(uint8_t r[384], const int16_t a[256]);
extern void hw_mlkem768_poly_compress4_avx512_asm(uint8_t r[128], const int16_t a[256]);
extern void hw_mlkem768_polyvec_compress10_avx512_asm(uint8_t r[960], const int16_t *a);
extern void hw_keccak_f1600_x4_avx512_asm(uint64_t state[25 * 4]);
extern void hw_keccak_f1600_x8_avx512_asm(uint64_t state[25 * 8]);
extern void hw_mlkem768_poly_tobytes_avx512_vbmi_asm(uint8_t r[384], const int16_t a[256]);
extern int hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm(int16_t r[256], const uint8_t a[384], int check_mod);
extern void hw_mlkem768_polyvec_compress10_avx512_vbmi_asm(uint8_t r[960], const int16_t *a);
extern void hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm(int16_t *r, const uint8_t a[960]);
extern void hw_mlkem768_poly_decompress4_avx512_asm(int16_t r[256], const uint8_t a[128]);
extern void hw_mlkem768_poly_tomsg_avx512_asm(uint8_t msg[32], const int16_t a[256]);
extern void hw_mlkem768_cbd_eta2_avx512_asm(int16_t r[256], const uint8_t buf[128]);
extern unsigned hw_mlkem768_reject_sample_avx512_vbmi2_asm(int16_t dst[256], unsigned ctr, const uint8_t *buf,
                                                           size_t len);
#elif defined(__aarch64__) && !defined(HW_NO_ASM)
#define HW_MLKEM_ARM64_NEON 1
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/auxv.h>
#ifndef AT_HWCAP
#define AT_HWCAP 16
#endif
#ifndef HWCAP_ASIMD
#define HWCAP_ASIMD (1UL << 1)
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif
extern void hw_mlkem768_ntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_invntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
extern void hw_mlkem768_basemul_acc_arm64_asm(int16_t r[256], const int16_t *a, const int16_t *b,
                                              const int16_t zetas[128]);
extern void hw_mlkem768_poly_reduce_arm64_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tomont_arm64_asm(int16_t r[256]);
extern void hw_mlkem768_poly_csubq_arm64_asm(int16_t r[256]);
extern void hw_mlkem768_poly_tomsg_arm64_asm(uint8_t msg[32], const int16_t a[256]);
extern void hw_mlkem768_poly_compress4_arm64_asm(uint8_t r[128], const int16_t a[256]);
extern void hw_mlkem768_poly_decompress4_arm64_asm(int16_t r[256], const uint8_t a[128]);
extern int hw_keccak_f1600_arm64_has_sha3(void);
extern void hw_keccak_f1600_arm64_asm(uint64_t state[25]);
extern void hw_keccak_f1600_x2_arm64_asm(uint64_t state[50]);
extern void hw_keccak_f1600_scalar_arm64_asm(uint64_t state[25]);
#endif

static _Atomic int g_mlkem_avx2 = -1;
#if defined(HW_MLKEM_X64_AVX2)
static _Atomic int g_mlkem_avx512 = -1;
static _Atomic int g_mlkem_avx512_vbmi = -1;
static _Atomic int g_mlkem_avx512_vbmi2 = -1;
#endif
#if defined(HW_MLKEM_ARM64_NEON)
static _Atomic int g_mlkem_neon = -1;
#endif
static _Atomic int g_mlkem_force_portable = 0;

static int detect_mlkem_avx2(void) {
#if defined(HW_MLKEM_X64_AVX2)
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (!__get_cpuid(1, &a, &b, &c, &d)) return 0;
	if (!(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo = 0, hi = 0;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	if ((lo & 0x06) != 0x06) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	return (b & bit_AVX2) ? 1 : 0;
#else
	return 0;
#endif
}

#if defined(HW_MLKEM_X64_AVX2)
static int detect_mlkem_avx512(void) {
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (!__get_cpuid(1, &a, &b, &c, &d)) return 0;
	if (!(c & bit_OSXSAVE) || !(c & bit_AVX)) return 0;
	unsigned lo = 0, hi = 0;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	/* Require SSE (0x02), AVX (0x04), opmask (0x20), ZMM_Hi256 (0x40), Hi16_ZMM (0x80). */
	if ((lo & 0xe6) != 0xe6) return 0;
	if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
	const unsigned need = bit_AVX512F | bit_AVX512BW | bit_AVX512VL;
	return ((b & need) == need) ? 1 : 0;
}

static int mlkem768_avx512_active(void) {
	if (atomic_load_explicit(&g_mlkem_force_portable, memory_order_relaxed)) return 0;
	int v = atomic_load_explicit(&g_mlkem_avx512, memory_order_relaxed);
	if (v < 0) {
		v = detect_mlkem_avx512();
		atomic_store_explicit(&g_mlkem_avx512, v, memory_order_relaxed);
	}
	return v;
}

static int mlkem768_avx512_vbmi_active(void) {
	if (!mlkem768_avx512_active()) return 0;
	int v = atomic_load_explicit(&g_mlkem_avx512_vbmi, memory_order_relaxed);
	if (v < 0) {
		unsigned a = 0, b = 0, c = 0, d = 0;
		v = (__get_cpuid_count(7, 0, &a, &b, &c, &d) && (c & bit_AVX512VBMI)) ? 1 : 0;
		atomic_store_explicit(&g_mlkem_avx512_vbmi, v, memory_order_relaxed);
	}
	return v;
}

static int mlkem768_avx512_vbmi2_active(void) {
	if (!mlkem768_avx512_vbmi_active()) return 0;
	int v = atomic_load_explicit(&g_mlkem_avx512_vbmi2, memory_order_relaxed);
	if (v < 0) {
		unsigned a = 0, b = 0, c = 0, d = 0;
		v = (__get_cpuid_count(7, 0, &a, &b, &c, &d) && (c & bit_AVX512VBMI2)) ? 1 : 0;
		atomic_store_explicit(&g_mlkem_avx512_vbmi2, v, memory_order_relaxed);
	}
	return v;
}
#endif

#if defined(HW_MLKEM_ARM64_NEON)
static int detect_mlkem_neon(void) {
#if defined(__linux__) || defined(__ANDROID__)
	return (getauxval(AT_HWCAP) & HWCAP_ASIMD) ? 1 : 0;
#elif defined(__APPLE__)
	int val = 0;
	size_t len = sizeof val;
	if (sysctlbyname("hw.optional.AdvSIMD", &val, &len, NULL, 0) == 0) return val ? 1 : 0;
	return 1; /* Apple Silicon guarantees ASIMD */
#else
	return 0;
#endif
}

static int mlkem768_neon_active(void) {
	if (atomic_load_explicit(&g_mlkem_force_portable, memory_order_relaxed)) return 0;
	int v = atomic_load_explicit(&g_mlkem_neon, memory_order_relaxed);
	if (v < 0) {
		v = detect_mlkem_neon();
		atomic_store_explicit(&g_mlkem_neon, v, memory_order_relaxed);
	}
	return v;
}

static int mlkem768_sha3_active(void) {
	if (atomic_load_explicit(&g_mlkem_force_portable, memory_order_relaxed)) return 0;
	return hw_keccak_f1600_arm64_has_sha3();
}
#endif

int hw_mlkem768_avx2_active(void) {
	if (atomic_load_explicit(&g_mlkem_force_portable, memory_order_relaxed)) return 0;
	int v = atomic_load_explicit(&g_mlkem_avx2, memory_order_relaxed);
	if (v < 0) {
		v = detect_mlkem_avx2();
		atomic_store_explicit(&g_mlkem_avx2, v, memory_order_relaxed);
	}
	return v;
}

int hw_mlkem768_force_portable(int force) {
	return atomic_exchange_explicit(&g_mlkem_force_portable, force ? 1 : 0, memory_order_relaxed);
}

static void mlkem_wipe(void *p, size_t n) {
#if defined(__GNUC__) || defined(__clang__)
	memset(p, 0, n);
	__asm__ volatile("" : : "r"(p) : "memory");
#else
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
#endif
}

// ---- FIPS 202 Keccak-f[1600] (SHA3-256, SHA3-512, SHAKE128, SHAKE256) -----------------------

static inline uint64_t rotl64(uint64_t x, unsigned n) {
	return (x << n) | (x >> (64u - n));
}

static inline uint64_t load_le64(const uint8_t *p) {
#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__)
	uint64_t v;
	memcpy(&v, p, sizeof v);
	return v;
#else
	return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
	       ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) | ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
#endif
}

static inline void store_le64(uint8_t *p, uint64_t v) {
#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__)
	memcpy(p, &v, sizeof v);
#else
	for (unsigned i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8u * i));
#endif
}

static const uint64_t KECCAK_RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
    0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL,
};

static void keccak_f1600(uint64_t s[25]) {
#if defined(HW_MLKEM_ARM64_NEON)
	if (!atomic_load_explicit(&g_mlkem_force_portable, memory_order_relaxed)) {
		/* On S22 Cortex-A710 (and similar dual-issue NEON SHA3 cores), the scalar
		 * Keccak-f[1600] kernel is faster than 1-way FEAT_SHA3 (952 ns vs 1185 ns),
		 * while 2-way FEAT_SHA3 (592 ns/perm) is used for all batched SHAKE/SHA3 calls. */
		hw_keccak_f1600_scalar_arm64_asm(s);
		return;
	}
#endif
	uint64_t a00 = s[0], a01 = s[1], a02 = s[2], a03 = s[3], a04 = s[4];
	uint64_t a05 = s[5], a06 = s[6], a07 = s[7], a08 = s[8], a09 = s[9];
	uint64_t a10 = s[10], a11 = s[11], a12 = s[12], a13 = s[13], a14 = s[14];
	uint64_t a15 = s[15], a16 = s[16], a17 = s[17], a18 = s[18], a19 = s[19];
	uint64_t a20 = s[20], a21 = s[21], a22 = s[22], a23 = s[23], a24 = s[24];

	for (unsigned r = 0; r < 24; r += 2) {
		uint64_t c0, c1, c2, c3, c4, d0, d1, d2, d3, d4;
		uint64_t b0, b1, b2, b3, b4;

		/* Round r */
		c0 = a00 ^ a05 ^ a10 ^ a15 ^ a20;
		c1 = a01 ^ a06 ^ a11 ^ a16 ^ a21;
		c2 = a02 ^ a07 ^ a12 ^ a17 ^ a22;
		c3 = a03 ^ a08 ^ a13 ^ a18 ^ a23;
		c4 = a04 ^ a09 ^ a14 ^ a19 ^ a24;
		d0 = c4 ^ rotl64(c1, 1);
		d1 = c0 ^ rotl64(c2, 1);
		d2 = c1 ^ rotl64(c3, 1);
		d3 = c2 ^ rotl64(c4, 1);
		d4 = c3 ^ rotl64(c0, 1);

		a00 ^= d0; a06 ^= d1; a12 ^= d2; a18 ^= d3; a24 ^= d4;
		b0 = a00;
		b1 = rotl64(a06, 44);
		b2 = rotl64(a12, 43);
		b3 = rotl64(a18, 21);
		b4 = rotl64(a24, 14);
		uint64_t n00 = b0 ^ ((~b1) & b2) ^ KECCAK_RC[r];
		uint64_t n01 = b1 ^ ((~b2) & b3);
		uint64_t n02 = b2 ^ ((~b3) & b4);
		uint64_t n03 = b3 ^ ((~b4) & b0);
		uint64_t n04 = b4 ^ ((~b0) & b1);

		a03 ^= d3; a09 ^= d4; a10 ^= d0; a16 ^= d1; a22 ^= d2;
		b0 = rotl64(a03, 28);
		b1 = rotl64(a09, 20);
		b2 = rotl64(a10, 3);
		b3 = rotl64(a16, 45);
		b4 = rotl64(a22, 61);
		uint64_t n05 = b0 ^ ((~b1) & b2);
		uint64_t n06 = b1 ^ ((~b2) & b3);
		uint64_t n07 = b2 ^ ((~b3) & b4);
		uint64_t n08 = b3 ^ ((~b4) & b0);
		uint64_t n09 = b4 ^ ((~b0) & b1);

		a01 ^= d1; a07 ^= d2; a13 ^= d3; a19 ^= d4; a20 ^= d0;
		b0 = rotl64(a01, 1);
		b1 = rotl64(a07, 6);
		b2 = rotl64(a13, 25);
		b3 = rotl64(a19, 8);
		b4 = rotl64(a20, 18);
		uint64_t n10 = b0 ^ ((~b1) & b2);
		uint64_t n11 = b1 ^ ((~b2) & b3);
		uint64_t n12 = b2 ^ ((~b3) & b4);
		uint64_t n13 = b3 ^ ((~b4) & b0);
		uint64_t n14 = b4 ^ ((~b0) & b1);

		a04 ^= d4; a05 ^= d0; a11 ^= d1; a17 ^= d2; a23 ^= d3;
		b0 = rotl64(a04, 27);
		b1 = rotl64(a05, 36);
		b2 = rotl64(a11, 10);
		b3 = rotl64(a17, 15);
		b4 = rotl64(a23, 56);
		uint64_t n15 = b0 ^ ((~b1) & b2);
		uint64_t n16 = b1 ^ ((~b2) & b3);
		uint64_t n17 = b2 ^ ((~b3) & b4);
		uint64_t n18 = b3 ^ ((~b4) & b0);
		uint64_t n19 = b4 ^ ((~b0) & b1);

		a02 ^= d2; a08 ^= d3; a14 ^= d4; a15 ^= d0; a21 ^= d1;
		b0 = rotl64(a02, 62);
		b1 = rotl64(a08, 55);
		b2 = rotl64(a14, 39);
		b3 = rotl64(a15, 41);
		b4 = rotl64(a21, 2);
		uint64_t n20 = b0 ^ ((~b1) & b2);
		uint64_t n21 = b1 ^ ((~b2) & b3);
		uint64_t n22 = b2 ^ ((~b3) & b4);
		uint64_t n23 = b3 ^ ((~b4) & b0);
		uint64_t n24 = b4 ^ ((~b0) & b1);

		/* Round r + 1 */
		c0 = n00 ^ n05 ^ n10 ^ n15 ^ n20;
		c1 = n01 ^ n06 ^ n11 ^ n16 ^ n21;
		c2 = n02 ^ n07 ^ n12 ^ n17 ^ n22;
		c3 = n03 ^ n08 ^ n13 ^ n18 ^ n23;
		c4 = n04 ^ n09 ^ n14 ^ n19 ^ n24;
		d0 = c4 ^ rotl64(c1, 1);
		d1 = c0 ^ rotl64(c2, 1);
		d2 = c1 ^ rotl64(c3, 1);
		d3 = c2 ^ rotl64(c4, 1);
		d4 = c3 ^ rotl64(c0, 1);

		n00 ^= d0; n06 ^= d1; n12 ^= d2; n18 ^= d3; n24 ^= d4;
		b0 = n00;
		b1 = rotl64(n06, 44);
		b2 = rotl64(n12, 43);
		b3 = rotl64(n18, 21);
		b4 = rotl64(n24, 14);
		a00 = b0 ^ ((~b1) & b2) ^ KECCAK_RC[r + 1];
		a01 = b1 ^ ((~b2) & b3);
		a02 = b2 ^ ((~b3) & b4);
		a03 = b3 ^ ((~b4) & b0);
		a04 = b4 ^ ((~b0) & b1);

		n03 ^= d3; n09 ^= d4; n10 ^= d0; n16 ^= d1; n22 ^= d2;
		b0 = rotl64(n03, 28);
		b1 = rotl64(n09, 20);
		b2 = rotl64(n10, 3);
		b3 = rotl64(n16, 45);
		b4 = rotl64(n22, 61);
		a05 = b0 ^ ((~b1) & b2);
		a06 = b1 ^ ((~b2) & b3);
		a07 = b2 ^ ((~b3) & b4);
		a08 = b3 ^ ((~b4) & b0);
		a09 = b4 ^ ((~b0) & b1);

		n01 ^= d1; n07 ^= d2; n13 ^= d3; n19 ^= d4; n20 ^= d0;
		b0 = rotl64(n01, 1);
		b1 = rotl64(n07, 6);
		b2 = rotl64(n13, 25);
		b3 = rotl64(n19, 8);
		b4 = rotl64(n20, 18);
		a10 = b0 ^ ((~b1) & b2);
		a11 = b1 ^ ((~b2) & b3);
		a12 = b2 ^ ((~b3) & b4);
		a13 = b3 ^ ((~b4) & b0);
		a14 = b4 ^ ((~b0) & b1);

		n04 ^= d4; n05 ^= d0; n11 ^= d1; n17 ^= d2; n23 ^= d3;
		b0 = rotl64(n04, 27);
		b1 = rotl64(n05, 36);
		b2 = rotl64(n11, 10);
		b3 = rotl64(n17, 15);
		b4 = rotl64(n23, 56);
		a15 = b0 ^ ((~b1) & b2);
		a16 = b1 ^ ((~b2) & b3);
		a17 = b2 ^ ((~b3) & b4);
		a18 = b3 ^ ((~b4) & b0);
		a19 = b4 ^ ((~b0) & b1);

		n02 ^= d2; n08 ^= d3; n14 ^= d4; n15 ^= d0; n21 ^= d1;
		b0 = rotl64(n02, 62);
		b1 = rotl64(n08, 55);
		b2 = rotl64(n14, 39);
		b3 = rotl64(n15, 41);
		b4 = rotl64(n21, 2);
		a20 = b0 ^ ((~b1) & b2);
		a21 = b1 ^ ((~b2) & b3);
		a22 = b2 ^ ((~b3) & b4);
		a23 = b3 ^ ((~b4) & b0);
		a24 = b4 ^ ((~b0) & b1);
	}

	s[0] = a00; s[1] = a01; s[2] = a02; s[3] = a03; s[4] = a04;
	s[5] = a05; s[6] = a06; s[7] = a07; s[8] = a08; s[9] = a09;
	s[10] = a10; s[11] = a11; s[12] = a12; s[13] = a13; s[14] = a14;
	s[15] = a15; s[16] = a16; s[17] = a17; s[18] = a18; s[19] = a19;
	s[20] = a20; s[21] = a21; s[22] = a22; s[23] = a23; s[24] = a24;
}

typedef struct {
	uint64_t s[25];
	unsigned rate;
	unsigned pos;
} keccak_ctx;

static void keccak_init(keccak_ctx *c, unsigned rate) {
	memset(c->s, 0, sizeof c->s);
	c->rate = rate;
	c->pos = 0;
}

static void keccak_absorb(keccak_ctx *c, const uint8_t *in, size_t len) {
	unsigned r = c->rate;
	while (len > 0) {
		unsigned avail = r - c->pos;
		size_t take = len < avail ? len : avail;
		if (c->pos == 0 && take >= 8) {
			size_t words = take >> 3;
			for (size_t w = 0; w < words; w++) c->s[w] ^= load_le64(in + (w << 3));
			size_t done = words << 3;
			for (size_t i = done; i < take; i++) c->s[i >> 3] ^= (uint64_t)in[i] << (8u * (i & 7u));
		} else {
			for (size_t i = 0; i < take; i++) {
				unsigned p = c->pos + (unsigned)i;
				c->s[p >> 3] ^= (uint64_t)in[i] << (8u * (p & 7u));
			}
		}
		c->pos += (unsigned)take;
		in += take;
		len -= take;
		if (c->pos == r) {
			keccak_f1600(c->s);
			c->pos = 0;
		}
	}
}

static void keccak_finalize(keccak_ctx *c, uint8_t dom) {
	unsigned r = c->rate;
	unsigned p = c->pos;
	c->s[p >> 3] ^= (uint64_t)dom << (8u * (p & 7u));
	c->s[(r - 1) >> 3] ^= (uint64_t)0x80u << (8u * ((r - 1) & 7u));
	keccak_f1600(c->s);
	c->pos = 0;
}

static void keccak_squeeze(keccak_ctx *c, uint8_t *out, size_t len) {
	unsigned r = c->rate;
	while (len > 0) {
		if (c->pos == r) {
			keccak_f1600(c->s);
			c->pos = 0;
		}
		unsigned avail = r - c->pos;
		size_t take = len < avail ? len : avail;
		if (c->pos == 0 && take >= 8) {
			size_t words = take >> 3;
			for (size_t w = 0; w < words; w++) store_le64(out + (w << 3), c->s[w]);
			size_t done = words << 3;
			for (size_t i = done; i < take; i++) out[i] = (uint8_t)(c->s[i >> 3] >> (8u * (i & 7u)));
		} else {
			for (size_t i = 0; i < take; i++) {
				unsigned p = c->pos + (unsigned)i;
				out[i] = (uint8_t)(c->s[p >> 3] >> (8u * (p & 7u)));
			}
		}
		c->pos += (unsigned)take;
		out += take;
		len -= take;
	}
}

void hw_mlkem768_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]) {
	keccak_ctx c;
	keccak_init(&c, 136);
	keccak_absorb(&c, in, in_len);
	keccak_finalize(&c, 0x06);
	keccak_squeeze(&c, out, 32);
}

void hw_mlkem768_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]) {
	keccak_ctx c;
	keccak_init(&c, 72);
	keccak_absorb(&c, in, in_len);
	keccak_finalize(&c, 0x06);
	keccak_squeeze(&c, out, 64);
}

void hw_mlkem768_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
	keccak_ctx c;
	keccak_init(&c, 168);
	keccak_absorb(&c, in, in_len);
	keccak_finalize(&c, 0x1f);
	keccak_squeeze(&c, out, out_len);
}

void hw_mlkem768_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
	keccak_ctx c;
	keccak_init(&c, 136);
	keccak_absorb(&c, in, in_len);
	keccak_finalize(&c, 0x1f);
	keccak_squeeze(&c, out, out_len);
}

// ---- Ring Z_q[X] / (X^256 + 1) arithmetic (q = 3329, R = 2^16, qinv = -3327) ---------------

#define MLKEM_Q    3329
#define MLKEM_QINV (-3327)
#define MLKEM_K    3

// Bit-reversed powers of zeta = 17 in Montgomery form (17^brv7(i) * 2^16 mod 3329).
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
	int16_t coeffs[256];
} poly;

typedef struct {
	poly vec[MLKEM_K];
} polyvec;

static inline int16_t montgomery_reduce(int32_t a) {
	int16_t t = (int16_t)((int16_t)a * MLKEM_QINV);
	return (int16_t)((a - (int32_t)t * MLKEM_Q) >> 16);
}

static inline int16_t barrett_reduce(int16_t a) {
	const int32_t v = ((1 << 26) + MLKEM_Q / 2) / MLKEM_Q; // 20159
	int16_t t = (int16_t)((v * a + (1 << 25)) >> 26);
	return (int16_t)(a - t * MLKEM_Q);
}

static inline int16_t fqmul(int16_t a, int16_t b) {
	return montgomery_reduce((int32_t)a * b);
}

static void poly_ntt_c(int16_t r[256]) {
	unsigned k = 1;
	for (unsigned len = 128; len >= 2; len >>= 1) {
		for (unsigned start = 0; start < 256; start += 2 * len) {
			int16_t zeta = MLKEM_ZETAS[k++];
			for (unsigned j = start; j < start + len; j++) {
				int16_t t = fqmul(zeta, r[j + len]);
				r[j + len] = (int16_t)(r[j] - t);
				r[j] = (int16_t)(r[j] + t);
			}
		}
	}
}

static void poly_invntt_c(int16_t r[256]) {
	const int16_t f = 1441; // mont^2 / 128 mod 3329
	unsigned k = 127;
	for (unsigned len = 2; len <= 128; len <<= 1) {
		for (unsigned start = 0; start < 256; start += 2 * len) {
			int16_t zeta = MLKEM_ZETAS[k--];
			for (unsigned j = start; j < start + len; j++) {
				int16_t t = r[j];
				r[j] = barrett_reduce((int16_t)(t + r[j + len]));
				r[j + len] = fqmul(zeta, (int16_t)(r[j + len] - t));
			}
		}
	}
	for (unsigned j = 0; j < 256; j++) r[j] = fqmul(r[j], f);
}

static void poly_ntt(poly *r) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_ntt_avx512_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_ntt_avx2_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_ntt_arm64_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
#endif
	poly_ntt_c(r->coeffs);
}

static void poly_invntt_tomont(poly *r) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_invntt_avx512_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_invntt_avx2_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_invntt_arm64_asm(r->coeffs, MLKEM_ZETAS);
		return;
	}
#endif
	poly_invntt_c(r->coeffs);
}

static void basemul(int16_t r[2], const int16_t a[2], const int16_t b[2], int16_t zeta) {
	r[0] = (int16_t)(fqmul(fqmul(a[1], b[1]), zeta) + fqmul(a[0], b[0]));
	r[1] = (int16_t)(fqmul(a[0], b[1]) + fqmul(a[1], b[0]));
}

static void poly_basemul_mont(poly *r, const poly *a, const poly *b) {
	for (unsigned i = 0; i < 64; i++) {
		basemul(&r->coeffs[4 * i], &a->coeffs[4 * i], &b->coeffs[4 * i], MLKEM_ZETAS[64 + i]);
		basemul(&r->coeffs[4 * i + 2], &a->coeffs[4 * i + 2], &b->coeffs[4 * i + 2], (int16_t)(-MLKEM_ZETAS[64 + i]));
	}
}

static void poly_tomont(poly *r) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_tomont_avx512_asm(r->coeffs);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_poly_tomont_avx2_asm(r->coeffs);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_tomont_arm64_asm(r->coeffs);
		return;
	}
#endif
	const int16_t f = 1353; // 2^32 mod 3329
	for (unsigned i = 0; i < 256; i++) r->coeffs[i] = fqmul(r->coeffs[i], f);
}

static void poly_reduce(poly *r) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_reduce_avx512_asm(r->coeffs);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_poly_reduce_avx2_asm(r->coeffs);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_reduce_arm64_asm(r->coeffs);
		return;
	}
#endif
	for (unsigned i = 0; i < 256; i++) r->coeffs[i] = barrett_reduce(r->coeffs[i]);
}

static void poly_add(poly *r, const poly *a, const poly *b) {
	for (unsigned i = 0; i < 256; i++) r->coeffs[i] = (int16_t)(a->coeffs[i] + b->coeffs[i]);
}

static void poly_sub(poly *r, const poly *a, const poly *b) {
	for (unsigned i = 0; i < 256; i++) r->coeffs[i] = (int16_t)(a->coeffs[i] - b->coeffs[i]);
}

static inline int16_t caddq(int16_t a) {
	a = (int16_t)(a + ((a >> 15) & MLKEM_Q));
	return a;
}

static void poly_csubq(poly *r) {
#if defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_csubq_arm64_asm(r->coeffs);
		return;
	}
#endif
	for (unsigned i = 0; i < 256; i++) {
		int16_t a = barrett_reduce(r->coeffs[i]);
		r->coeffs[i] = caddq(a);
		// Ensure [0, q-1] even if barrett returned q.
		a = (int16_t)(r->coeffs[i] - MLKEM_Q);
		r->coeffs[i] = (int16_t)(a + ((a >> 15) & MLKEM_Q));
	}
}

// ---- Sampling (FIPS 203 Algorithms 7 & 8) --------------------------------------------------

static unsigned reject_sample_buf(poly *a, unsigned ctr, const uint8_t *buf, size_t len) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_vbmi2_active()) {
		return hw_mlkem768_reject_sample_avx512_vbmi2_asm(a->coeffs, ctr, buf, len);
	}
#endif
	for (size_t pos = 0; pos + 3 <= len && ctr < 256; pos += 3) {
		uint16_t d1 = (uint16_t)(((uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8)) & 0x0fffu);
		uint16_t d2 = (uint16_t)(((uint16_t)buf[pos + 1] >> 4) | ((uint16_t)buf[pos + 2] << 4));
		if (d1 < MLKEM_Q) a->coeffs[ctr++] = (int16_t)d1;
		if (d2 < MLKEM_Q && ctr < 256) a->coeffs[ctr++] = (int16_t)d2;
	}
	return ctr;
}

static void cbd_eta2_from_buf(poly *r, const uint8_t buf[128]) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_cbd_eta2_avx512_asm(r->coeffs, buf);
		return;
	}
#endif
	for (unsigned i = 0; i < 32; i++) {
		uint32_t t = (uint32_t)buf[4 * i] | ((uint32_t)buf[4 * i + 1] << 8) | ((uint32_t)buf[4 * i + 2] << 16) |
		             ((uint32_t)buf[4 * i + 3] << 24);
		uint32_t d = t & 0x55555555u;
		d += (t >> 1) & 0x55555555u;
		for (unsigned j = 0; j < 8; j++) {
			int16_t a = (int16_t)((d >> (4 * j)) & 0x3u);
			int16_t b = (int16_t)((d >> (4 * j + 2)) & 0x3u);
			r->coeffs[8 * i + j] = (int16_t)(a - b);
		}
	}
}

static void sample_ntt(poly *a, const uint8_t rho[32], uint8_t j, uint8_t i) {
	uint8_t ext[34];
	memcpy(ext, rho, 32);
	ext[32] = j;
	ext[33] = i;
	keccak_ctx c;
	keccak_init(&c, 168);
	keccak_absorb(&c, ext, sizeof ext);
	keccak_finalize(&c, 0x1f);

	unsigned ctr = 0;
	uint8_t buf[168];
	while (ctr < 256) {
		keccak_squeeze(&c, buf, sizeof buf);
		ctr = reject_sample_buf(a, ctr, buf, sizeof buf);
	}
}

static void poly_cbd_eta2(poly *r, const uint8_t seed[32], uint8_t nonce) {
	uint8_t ext[33], buf[128];
	memcpy(ext, seed, 32);
	ext[32] = nonce;
	hw_mlkem768_shake256(ext, sizeof ext, buf, sizeof buf);
	cbd_eta2_from_buf(r, buf);
	mlkem_wipe(ext, sizeof ext);
	mlkem_wipe(buf, sizeof buf);
}

#if defined(HW_MLKEM_X64_AVX2)
static inline void x4_absorb_seed_shake128(uint64_t s[25 * 4], unsigned lane, const uint8_t rho[32], uint8_t j,
                                           uint8_t i) {
	for (unsigned w = 0; w < 4; w++) s[w * 4 + lane] = load_le64(rho + 8u * w);
	uint64_t tail = (uint64_t)j | ((uint64_t)i << 8) | ((uint64_t)0x1fu << 16);
	s[4 * 4 + lane] = tail;
	s[20 * 4 + lane] = (uint64_t)0x80u << 56;
}

static inline void x4_absorb_seed_shake256(uint64_t s[25 * 4], unsigned lane, const uint8_t seed[32], uint8_t nonce) {
	for (unsigned w = 0; w < 4; w++) s[w * 4 + lane] = load_le64(seed + 8u * w);
	uint64_t tail = (uint64_t)nonce | ((uint64_t)0x1fu << 8);
	s[4 * 4 + lane] = tail;
	s[16 * 4 + lane] = (uint64_t)0x80u << 56;
}

static inline void x4_extract_168(const uint64_t s[25 * 4], unsigned lane, uint8_t out[168]) {
	for (unsigned w = 0; w < 21; w++) store_le64(out + 8u * w, s[w * 4 + lane]);
}

static inline void x4_extract_128(const uint64_t s[25 * 4], unsigned lane, uint8_t out[128]) {
	for (unsigned w = 0; w < 16; w++) store_le64(out + 8u * w, s[w * 4 + lane]);
}

static inline void x4_extract_32(const uint64_t s[25 * 4], unsigned lane, uint8_t out[32]) {
	for (unsigned w = 0; w < 4; w++) store_le64(out + 8u * w, s[w * 4 + lane]);
}

static unsigned x4_finish_ntt_lane(poly *dst, unsigned ctr, const uint64_t s[25 * 4], unsigned lane) {
	if (ctr >= 256) return ctr;
	keccak_ctx kc;
	for (unsigned k = 0; k < 25; k++) kc.s[k] = s[k * 4 + lane];
	kc.rate = 168;
	kc.pos = 168;
	uint8_t extra[168];
	while (ctr < 256) {
		keccak_squeeze(&kc, extra, sizeof extra);
		ctr = reject_sample_buf(dst, ctr, extra, sizeof extra);
	}
	return ctr;
}

static void x4_sample_ntt_4(poly *p[4], const uint8_t rho[32], const uint8_t js[4], const uint8_t is[4]) {
	_Alignas(32) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);
	for (unsigned l = 0; l < 4; l++) x4_absorb_seed_shake128(s, l, rho, js[l], is[l]);

	unsigned ctr[4] = {0, 0, 0, 0};
	uint8_t buf[168];
	int use_512 = mlkem768_avx512_active();
	for (unsigned blk = 0; blk < 3; blk++) {
		if (use_512) hw_keccak_f1600_x4_avx512_asm(s);
		else hw_keccak_f1600_x4_avx2_asm(s);
		for (unsigned l = 0; l < 4; l++) {
			if (ctr[l] < 256) {
				x4_extract_168(s, l, buf);
				ctr[l] = reject_sample_buf(p[l], ctr[l], buf, sizeof buf);
			}
		}
	}
	for (unsigned l = 0; l < 4; l++) x4_finish_ntt_lane(p[l], ctr[l], s, l);
}

static inline void x8_absorb_seed_shake128(uint64_t s[25 * 8], unsigned lane, const uint8_t rho[32], uint8_t j,
                                           uint8_t i) {
	for (unsigned w = 0; w < 4; w++) s[w * 8 + lane] = load_le64(rho + 8u * w);
	uint64_t tail = (uint64_t)j | ((uint64_t)i << 8) | ((uint64_t)0x1fu << 16);
	s[4 * 8 + lane] = tail;
	s[20 * 8 + lane] = (uint64_t)0x80u << 56;
}

static inline void x8_absorb_seed_shake256(uint64_t s[25 * 8], unsigned lane, const uint8_t seed[32], uint8_t nonce) {
	for (unsigned w = 0; w < 4; w++) s[w * 8 + lane] = load_le64(seed + 8u * w);
	uint64_t tail = (uint64_t)nonce | ((uint64_t)0x1fu << 8);
	s[4 * 8 + lane] = tail;
	s[16 * 8 + lane] = (uint64_t)0x80u << 56;
}

static inline void x8_extract_168(const uint64_t s[25 * 8], unsigned lane, uint8_t out[168]) {
	for (unsigned w = 0; w < 21; w++) store_le64(out + 8u * w, s[w * 8 + lane]);
}

static inline void x8_extract_128(const uint64_t s[25 * 8], unsigned lane, uint8_t out[128]) {
	for (unsigned w = 0; w < 16; w++) store_le64(out + 8u * w, s[w * 8 + lane]);
}

static unsigned x8_finish_ntt_lane(poly *dst, unsigned ctr, const uint64_t s[25 * 8], unsigned lane) {
	if (ctr >= 256) return ctr;
	keccak_ctx kc;
	for (unsigned k = 0; k < 25; k++) kc.s[k] = s[k * 8 + lane];
	kc.rate = 168;
	kc.pos = 168;
	uint8_t extra[168];
	while (ctr < 256) {
		keccak_squeeze(&kc, extra, sizeof extra);
		ctr = reject_sample_buf(dst, ctr, extra, sizeof extra);
	}
	return ctr;
}

/* Pure 4-way AVX-512 Keccak helpers (on Zen 4, x4_avx512 is 830 cyc vs scalar C 1001 cyc
 * and half the latency of x8_avx512 at 1607 cyc). */
static void sha3_256_ek_avx512(uint8_t out[32], const uint8_t ek[HW_MLKEM768_EK_LEN]) {
	_Alignas(64) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);
	for (unsigned blk = 0; blk < 8; blk++) {
		const uint8_t *p = ek + 136u * blk;
		for (unsigned w = 0; w < 17; w++) s[w * 4 + 0] ^= load_le64(p + 8u * w);
		hw_keccak_f1600_x4_avx512_asm(s);
	}
	const uint8_t *tail = ek + 1088;
	for (unsigned w = 0; w < 12; w++) s[w * 4 + 0] ^= load_le64(tail + 8u * w);
	s[12 * 4 + 0] ^= 0x06ULL;
	s[16 * 4 + 0] ^= (uint64_t)0x80u << 56;
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_32(s, 0, out);
	mlkem_wipe(s, sizeof s);
}

static void sha3_512_1blk_avx512(uint8_t out[64], const uint8_t *in, size_t len) {
	_Alignas(64) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);
	size_t full = len >> 3;
	for (size_t w = 0; w < full; w++) s[w * 4 + 0] = load_le64(in + 8u * w);
	for (size_t i = full << 3; i < len; i++) s[(i >> 3) * 4 + 0] ^= (uint64_t)in[i] << (8u * (i & 7u));
	s[(len >> 3) * 4 + 0] ^= (uint64_t)0x06u << (8u * (len & 7u));
	s[8 * 4 + 0] ^= (uint64_t)0x80u << 56;
	hw_keccak_f1600_x4_avx512_asm(s);
	for (unsigned w = 0; w < 8; w++) store_le64(out + 8u * w, s[w * 4 + 0]);
	mlkem_wipe(s, sizeof s);
}

static inline void x4_absorb_ek_blk(uint64_t s[25 * 4], unsigned lane, const uint8_t ek[HW_MLKEM768_EK_LEN],
                                    unsigned blk) {
	if (blk < 8) {
		const uint8_t *p = ek + 136u * blk;
		for (unsigned w = 0; w < 17; w++) s[w * 4 + lane] ^= load_le64(p + 8u * w);
	} else {
		const uint8_t *tail = ek + 1088;
		for (unsigned w = 0; w < 12; w++) s[w * 4 + lane] ^= load_le64(tail + 8u * w);
		s[12 * 4 + lane] ^= 0x06ULL;
		s[16 * 4 + lane] ^= (uint64_t)0x80u << 56;
	}
}

static inline void x4_absorb_j_blk(uint64_t s[25 * 4], unsigned lane, const uint8_t z[32],
                                   const uint8_t ct[HW_MLKEM768_CT_LEN], unsigned blk) {
	if (blk < 8) {
		for (unsigned w = 0; w < 17; w++) {
			uint64_t jw;
			if (blk == 0 && w < 4) jw = load_le64(z + 8u * w);
			else jw = load_le64(ct + (size_t)blk * 136u + (size_t)w * 8u - 32u);
			s[w * 4 + lane] ^= jw;
		}
	} else {
		const uint8_t *c_tail = ct + 1056;
		for (unsigned w = 0; w < 4; w++) s[w * 4 + lane] ^= load_le64(c_tail + 8u * w);
		s[4 * 4 + lane] ^= 0x1fULL;
		s[16 * 4 + lane] ^= (uint64_t)0x80u << 56;
	}
}

static inline void x4_zero_lane(uint64_t s[25 * 4], unsigned lane) {
	for (unsigned k = 0; k < 25; k++) s[k * 4 + lane] = 0;
}

static inline void x4_finish_ntt_lane_avx512(poly *dst, unsigned ctr, const uint64_t s[25 * 4], unsigned lane) {
	if (ctr >= 256) return;
	keccak_ctx kc;
	for (unsigned k = 0; k < 25; k++) kc.s[k] = s[k * 4 + lane];
	kc.rate = 168;
	kc.pos = 168;
	uint8_t extra[168];
	while (ctr < 256) {
		keccak_squeeze(&kc, extra, sizeof extra);
		ctr = reject_sample_buf(dst, ctr, extra, sizeof extra);
	}
}

/* Keygen: 9 x4_avx512 perms total (A[0..3], A[4..7], A[8]+CBD[0..5]). Zero x8, zero scalar. */
static void gen_matrix_and_cbd_x4_avx512(polyvec a[MLKEM_K], const uint8_t rho[32], const uint8_t seed[32],
                                         poly *p0, poly *p1, poly *p2, poly *q0, poly *q1, poly *q2) {
	poly *b0[4] = {&a[0].vec[0], &a[0].vec[1], &a[0].vec[2], &a[1].vec[0]};
	poly *b1[4] = {&a[1].vec[1], &a[1].vec[2], &a[2].vec[0], &a[2].vec[1]};
	static const uint8_t j0[4] = {0, 1, 2, 0}, i0[4] = {0, 0, 0, 1};
	static const uint8_t j1[4] = {1, 2, 0, 1}, i1[4] = {1, 1, 2, 2};
	x4_sample_ntt_4(b0, rho, j0, i0);
	x4_sample_ntt_4(b1, rho, j1, i1);

	_Alignas(64) uint64_t s[25 * 4];
	uint8_t buf168[168], buf128[128];
	memset(s, 0, sizeof s);
	x4_absorb_seed_shake128(s, 0, rho, 2, 2);
	x4_absorb_seed_shake256(s, 1, seed, 0);
	x4_absorb_seed_shake256(s, 2, seed, 1);
	x4_absorb_seed_shake256(s, 3, seed, 2);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_168(s, 0, buf168);
	unsigned ctr8 = reject_sample_buf(&a[2].vec[2], 0, buf168, sizeof buf168);
	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(p0, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(p1, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(p2, buf128);

	x4_zero_lane(s, 1); x4_zero_lane(s, 2); x4_zero_lane(s, 3);
	x4_absorb_seed_shake256(s, 1, seed, 3);
	x4_absorb_seed_shake256(s, 2, seed, 4);
	x4_absorb_seed_shake256(s, 3, seed, 5);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_168(s, 0, buf168);
	ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(q0, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(q1, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(q2, buf128);

	if (ctr8 < 256) {
		hw_keccak_f1600_x4_avx512_asm(s);
		x4_extract_168(s, 0, buf168);
		ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
		x4_finish_ntt_lane_avx512(&a[2].vec[2], ctr8, s, 0);
	}
	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
}

/* Encaps: overlap H(ek) (9 blocks, lane 0) with ALL 9 A^T[0..8] (lanes 1..3) in 9 x4 perms. */
static void encaps_h_and_matrix_avx512(uint8_t h_ek[32], polyvec at[MLKEM_K], const uint8_t ek[HW_MLKEM768_EK_LEN]) {
	const uint8_t *rho = ek + 1152;
	poly *ap[9] = {&at[0].vec[0], &at[0].vec[1], &at[0].vec[2], &at[1].vec[0], &at[1].vec[1],
	               &at[1].vec[2], &at[2].vec[0], &at[2].vec[1], &at[2].vec[2]};
	static const uint8_t jt[9] = {0, 0, 0, 1, 1, 1, 2, 2, 2};
	static const uint8_t it[9] = {0, 1, 2, 0, 1, 2, 0, 1, 2};

	_Alignas(64) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);
	uint8_t buf168[168];

	for (unsigned g = 0; g < 3; g++) {
		unsigned ctr[3] = {0, 0, 0};
		for (unsigned l = 0; l < 3; l++) {
			x4_zero_lane(s, l + 1);
			x4_absorb_seed_shake128(s, l + 1, rho, jt[3 * g + l], it[3 * g + l]);
		}
		for (unsigned blk = 0; blk < 3; blk++) {
			x4_absorb_ek_blk(s, 0, ek, 3 * g + blk);
			hw_keccak_f1600_x4_avx512_asm(s);
			for (unsigned l = 0; l < 3; l++) {
				if (ctr[l] < 256) {
					x4_extract_168(s, l + 1, buf168);
					ctr[l] = reject_sample_buf(ap[3 * g + l], ctr[l], buf168, sizeof buf168);
				}
			}
		}
		for (unsigned l = 0; l < 3; l++) x4_finish_ntt_lane_avx512(ap[3 * g + l], ctr[l], s, l + 1);
	}
	x4_extract_32(s, 0, h_ek);
	mlkem_wipe(s, sizeof s);
}

static void cbd7_x4_avx512(const uint8_t seed[32], poly *y0, poly *y1, poly *y2, poly *e0, poly *e1, poly *e2,
                           poly *ep2) {
	_Alignas(64) uint64_t s[25 * 4];
	uint8_t buf128[128];
	memset(s, 0, sizeof s);
	for (unsigned l = 0; l < 4; l++) x4_absorb_seed_shake256(s, l, seed, (uint8_t)l);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_128(s, 0, buf128); cbd_eta2_from_buf(y0, buf128);
	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(y1, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(y2, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(e0, buf128);

	memset(s, 0, sizeof s);
	x4_absorb_seed_shake256(s, 0, seed, 4);
	x4_absorb_seed_shake256(s, 1, seed, 5);
	x4_absorb_seed_shake256(s, 2, seed, 6);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_128(s, 0, buf128); cbd_eta2_from_buf(e1, buf128);
	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(e2, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(ep2, buf128);
	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
}

/* Decaps step 1: overlap H(ek) (lane 0) + J(z||ct) (lane 1) + A^T[0..5] (lanes 2..3) in 9 x4 perms. */
static void decaps_h_j_a05_avx512(uint8_t h_chk[32], uint8_t kbar[32], polyvec at[MLKEM_K],
                                   const uint8_t ek[HW_MLKEM768_EK_LEN], const uint8_t z[32],
                                   const uint8_t ct[HW_MLKEM768_CT_LEN]) {
	const uint8_t *rho = ek + 1152;
	poly *ap[6] = {&at[0].vec[0], &at[0].vec[1], &at[0].vec[2], &at[1].vec[0], &at[1].vec[1], &at[1].vec[2]};
	static const uint8_t jt[6] = {0, 0, 0, 1, 1, 1};
	static const uint8_t it[6] = {0, 1, 2, 0, 1, 2};

	_Alignas(64) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);
	uint8_t buf168[168];

	for (unsigned g = 0; g < 3; g++) {
		unsigned ctr[2] = {0, 0};
		x4_zero_lane(s, 2);
		x4_zero_lane(s, 3);
		x4_absorb_seed_shake128(s, 2, rho, jt[2 * g + 0], it[2 * g + 0]);
		x4_absorb_seed_shake128(s, 3, rho, jt[2 * g + 1], it[2 * g + 1]);
		for (unsigned blk = 0; blk < 3; blk++) {
			x4_absorb_ek_blk(s, 0, ek, 3 * g + blk);
			x4_absorb_j_blk(s, 1, z, ct, 3 * g + blk);
			hw_keccak_f1600_x4_avx512_asm(s);
			for (unsigned l = 0; l < 2; l++) {
				if (ctr[l] < 256) {
					x4_extract_168(s, l + 2, buf168);
					ctr[l] = reject_sample_buf(ap[2 * g + l], ctr[l], buf168, sizeof buf168);
				}
			}
		}
		for (unsigned l = 0; l < 2; l++) x4_finish_ntt_lane_avx512(ap[2 * g + l], ctr[l], s, l + 2);
	}
	x4_extract_32(s, 0, h_chk);
	x4_extract_32(s, 1, kbar);
	mlkem_wipe(s, sizeof s);
}

/* Decaps step 2: SHA3-512(buf[64]) + A^T[6..8] (3 blks) + CBD[0..6] in 5 x4_avx512 perms! */
static void decaps_a68_g_cbd_avx512(uint8_t kr[64], const uint8_t g_in[64], polyvec at[MLKEM_K],
                                    const uint8_t rho[32], poly *y0, poly *y1, poly *y2, poly *e0, poly *e1,
                                    poly *e2, poly *ep2) {
	_Alignas(64) uint64_t s[25 * 4];
	uint8_t buf168[168], buf128[128];
	unsigned ctr[3] = {0, 0, 0};

	/* Call 0: A^T[6..8] blk 0 + SHA3-512(g_in[64]) */
	memset(s, 0, sizeof s);
	x4_absorb_seed_shake128(s, 0, rho, 2, 0);
	x4_absorb_seed_shake128(s, 1, rho, 2, 1);
	x4_absorb_seed_shake128(s, 2, rho, 2, 2);
	for (unsigned w = 0; w < 8; w++) s[w * 4 + 3] = load_le64(g_in + 8u * w);
	s[8 * 4 + 3] = 0x06ULL | ((uint64_t)0x80u << 56);
	hw_keccak_f1600_x4_avx512_asm(s);
	for (unsigned l = 0; l < 3; l++) {
		x4_extract_168(s, l, buf168);
		ctr[l] = reject_sample_buf(&at[2].vec[l], ctr[l], buf168, sizeof buf168);
	}
	for (unsigned w = 0; w < 8; w++) store_le64(kr + 8u * w, s[w * 4 + 3]);
	const uint8_t *coins = kr + 32;

	/* Call 1: A^T[6..8] blk 1 + CBD[0] */
	x4_zero_lane(s, 3);
	x4_absorb_seed_shake256(s, 3, coins, 0);
	hw_keccak_f1600_x4_avx512_asm(s);
	for (unsigned l = 0; l < 3; l++) {
		x4_extract_168(s, l, buf168);
		ctr[l] = reject_sample_buf(&at[2].vec[l], ctr[l], buf168, sizeof buf168);
	}
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(y0, buf128);

	/* Call 2: A^T[6..8] blk 2 + CBD[1] */
	x4_zero_lane(s, 3);
	x4_absorb_seed_shake256(s, 3, coins, 1);
	hw_keccak_f1600_x4_avx512_asm(s);
	for (unsigned l = 0; l < 3; l++) {
		x4_extract_168(s, l, buf168);
		ctr[l] = reject_sample_buf(&at[2].vec[l], ctr[l], buf168, sizeof buf168);
		x4_finish_ntt_lane_avx512(&at[2].vec[l], ctr[l], s, l);
	}
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(y1, buf128);

	/* Call 3: CBD[2..5] */
	memset(s, 0, sizeof s);
	x4_absorb_seed_shake256(s, 0, coins, 2);
	x4_absorb_seed_shake256(s, 1, coins, 3);
	x4_absorb_seed_shake256(s, 2, coins, 4);
	x4_absorb_seed_shake256(s, 3, coins, 5);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_128(s, 0, buf128); cbd_eta2_from_buf(y2, buf128);
	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(e0, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(e1, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(e2, buf128);

	/* Call 4: CBD[6] */
	memset(s, 0, sizeof s);
	x4_absorb_seed_shake256(s, 0, coins, 6);
	hw_keccak_f1600_x4_avx512_asm(s);
	x4_extract_128(s, 0, buf128); cbd_eta2_from_buf(ep2, buf128);

	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
}

/* Batch 9 matrix A SHAKE128 calls + 6 or 7 CBD SHAKE256 calls using 8-way AVX-512 Keccak.
 * Only 4 x8 permutations for all 8+1 matrix A blocks and all 6 or 7 CBD polynomials. */
static void gen_matrix_and_cbd_x8_avx512(polyvec a[MLKEM_K], const uint8_t rho[32], int transposed,
                                         const uint8_t seed[32], poly *p0, poly *p1, poly *p2, poly *q0, poly *q1,
                                         poly *q2, poly *e2) {
	poly *b[8] = {&a[0].vec[0], &a[0].vec[1], &a[0].vec[2], &a[1].vec[0],
	              &a[1].vec[1], &a[1].vec[2], &a[2].vec[0], &a[2].vec[1]};
	uint8_t js[8], is[8];
	if (transposed) {
		js[0] = 0; is[0] = 0; js[1] = 0; is[1] = 1; js[2] = 0; is[2] = 2; js[3] = 1; is[3] = 0;
		js[4] = 1; is[4] = 1; js[5] = 1; is[5] = 2; js[6] = 2; is[6] = 0; js[7] = 2; is[7] = 1;
	} else {
		js[0] = 0; is[0] = 0; js[1] = 1; is[1] = 0; js[2] = 2; is[2] = 0; js[3] = 0; is[3] = 1;
		js[4] = 1; is[4] = 1; js[5] = 2; is[5] = 1; js[6] = 0; is[6] = 2; js[7] = 1; is[7] = 2;
	}

	_Alignas(64) uint64_t s[25 * 8];
	memset(s, 0, sizeof s);
	for (unsigned l = 0; l < 8; l++) x8_absorb_seed_shake128(s, l, rho, js[l], is[l]);

	unsigned ctr[8] = {0};
	uint8_t buf168[168];
	for (unsigned blk = 0; blk < 3; blk++) {
		hw_keccak_f1600_x8_avx512_asm(s);
		for (unsigned l = 0; l < 8; l++) {
			if (ctr[l] < 256) {
				x8_extract_168(s, l, buf168);
				ctr[l] = reject_sample_buf(b[l], ctr[l], buf168, sizeof buf168);
			}
		}
	}
	for (unsigned l = 0; l < 8; l++) x8_finish_ntt_lane(b[l], ctr[l], s, l);

	/* Pack A[2,2] (lane 0) + all 6 or 7 CBD calls (lanes 1..7) into one 8-way perm. */
	memset(s, 0, sizeof s);
	x8_absorb_seed_shake128(s, 0, rho, 2, 2);
	x8_absorb_seed_shake256(s, 1, seed, 0);
	x8_absorb_seed_shake256(s, 2, seed, 1);
	x8_absorb_seed_shake256(s, 3, seed, 2);
	x8_absorb_seed_shake256(s, 4, seed, 3);
	x8_absorb_seed_shake256(s, 5, seed, 4);
	x8_absorb_seed_shake256(s, 6, seed, 5);
	if (e2 != NULL) x8_absorb_seed_shake256(s, 7, seed, 6);
	hw_keccak_f1600_x8_avx512_asm(s);

	uint8_t buf128[128];
	x8_extract_128(s, 1, buf128); cbd_eta2_from_buf(p0, buf128);
	x8_extract_128(s, 2, buf128); cbd_eta2_from_buf(p1, buf128);
	x8_extract_128(s, 3, buf128); cbd_eta2_from_buf(p2, buf128);
	x8_extract_128(s, 4, buf128); cbd_eta2_from_buf(q0, buf128);
	x8_extract_128(s, 5, buf128); cbd_eta2_from_buf(q1, buf128);
	x8_extract_128(s, 6, buf128); cbd_eta2_from_buf(q2, buf128);
	if (e2 != NULL) {
		x8_extract_128(s, 7, buf128);
		cbd_eta2_from_buf(e2, buf128);
	}

	/* Finish A[2,2] (already squeezed block 0 above). */
	uint64_t a8_state[25];
	for (unsigned k = 0; k < 25; k++) a8_state[k] = s[k * 8 + 0];
	keccak_ctx kc;
	memcpy(kc.s, a8_state, sizeof a8_state);
	kc.rate = 168;
	kc.pos = 0;
	unsigned ctr8 = 0;
	x8_extract_168(s, 0, buf168);
	ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
	kc.pos = 168;
	while (ctr8 < 256) {
		keccak_squeeze(&kc, buf168, sizeof buf168);
		ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
	}

	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
	mlkem_wipe(a8_state, sizeof a8_state);
}

/* Batch 9 matrix A SHAKE128 calls + 6 or 7 CBD SHAKE256 calls using 4-way AVX2 Keccak.
 * When e2 is NULL (keygen), runs 8 x4 perms + 1 scalar perm.
 * When e2 is non-NULL (encrypt), runs 9 x4 perms. */
static void gen_matrix_and_cbd_x4(polyvec a[MLKEM_K], const uint8_t rho[32], int transposed, const uint8_t seed[32],
                                  poly *p0, poly *p1, poly *p2, poly *q0, poly *q1, poly *q2, poly *e2) {
	poly *b0[4] = {&a[0].vec[0], &a[0].vec[1], &a[0].vec[2], &a[1].vec[0]};
	poly *b1[4] = {&a[1].vec[1], &a[1].vec[2], &a[2].vec[0], &a[2].vec[1]};
	uint8_t j0[4], i0[4], j1[4], i1[4], j8, i8;
	if (transposed) {
		j0[0] = 0; i0[0] = 0; j0[1] = 0; i0[1] = 1; j0[2] = 0; i0[2] = 2; j0[3] = 1; i0[3] = 0;
		j1[0] = 1; i1[0] = 1; j1[1] = 1; i1[1] = 2; j1[2] = 2; i1[2] = 0; j1[3] = 2; i1[3] = 1;
		j8 = 2; i8 = 2;
	} else {
		j0[0] = 0; i0[0] = 0; j0[1] = 1; i0[1] = 0; j0[2] = 2; i0[2] = 0; j0[3] = 0; i0[3] = 1;
		j1[0] = 1; i1[0] = 1; j1[1] = 2; i1[1] = 1; j1[2] = 0; i1[2] = 2; j1[3] = 1; i1[3] = 2;
		j8 = 2; i8 = 2;
	}

	x4_sample_ntt_4(b0, rho, j0, i0);
	x4_sample_ntt_4(b1, rho, j1, i1);

	/* Interleave A[2,2] blocks with CBD calls (nonce 0..2, then 3..5, then optional 6). */
	_Alignas(32) uint64_t s[25 * 4];
	uint8_t buf168[168], buf128[128];
	uint64_t a8_state[25];
	unsigned ctr8 = 0;

	memset(s, 0, sizeof s);
	x4_absorb_seed_shake128(s, 0, rho, j8, i8);
	x4_absorb_seed_shake256(s, 1, seed, 0);
	x4_absorb_seed_shake256(s, 2, seed, 1);
	x4_absorb_seed_shake256(s, 3, seed, 2);
	hw_keccak_f1600_x4_avx2_asm(s);

	x4_extract_168(s, 0, buf168);
	ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
	for (unsigned k = 0; k < 25; k++) a8_state[k] = s[k * 4 + 0];

	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(p0, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(p1, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(p2, buf128);

	memset(s, 0, sizeof s);
	for (unsigned k = 0; k < 25; k++) s[k * 4 + 0] = a8_state[k];
	x4_absorb_seed_shake256(s, 1, seed, 3);
	x4_absorb_seed_shake256(s, 2, seed, 4);
	x4_absorb_seed_shake256(s, 3, seed, 5);
	hw_keccak_f1600_x4_avx2_asm(s);

	x4_extract_168(s, 0, buf168);
	ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
	for (unsigned k = 0; k < 25; k++) a8_state[k] = s[k * 4 + 0];

	x4_extract_128(s, 1, buf128); cbd_eta2_from_buf(q0, buf128);
	x4_extract_128(s, 2, buf128); cbd_eta2_from_buf(q1, buf128);
	x4_extract_128(s, 3, buf128); cbd_eta2_from_buf(q2, buf128);

	if (e2 != NULL) {
		memset(s, 0, sizeof s);
		for (unsigned k = 0; k < 25; k++) s[k * 4 + 0] = a8_state[k];
		x4_absorb_seed_shake256(s, 1, seed, 6);
		hw_keccak_f1600_x4_avx2_asm(s);

		x4_extract_168(s, 0, buf168);
		ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
		x4_finish_ntt_lane(&a[2].vec[2], ctr8, s, 0);

		x4_extract_128(s, 1, buf128);
		cbd_eta2_from_buf(e2, buf128);
	} else {
		keccak_ctx kc;
		memcpy(kc.s, a8_state, sizeof a8_state);
		kc.rate = 168;
		kc.pos = 168;
		while (ctr8 < 256) {
			keccak_squeeze(&kc, buf168, sizeof buf168);
			ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
		}
	}

	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
	mlkem_wipe(a8_state, sizeof a8_state);
}

/* Compute h_chk = SHA3-256(ek[1184]) and kbar = SHAKE256(z[32] || ct[1088], 32) in parallel.
 * Both inputs are 9 rate-136 blocks: 8 full blocks + 1 padded tail block. */
static void decaps_h_and_j_x2_avx2(uint8_t h_chk[32], uint8_t kbar[32], const uint8_t ek[HW_MLKEM768_EK_LEN],
                                   const uint8_t z[32], const uint8_t ct[HW_MLKEM768_CT_LEN]) {
	_Alignas(32) uint64_t s[25 * 4];
	memset(s, 0, sizeof s);

	int use_512 = mlkem768_avx512_active();
	/* 8 full 136-byte blocks (1088 bytes) */
	for (unsigned blk = 0; blk < 8; blk++) {
		const uint8_t *e_ptr = ek + 136u * blk;
		for (unsigned w = 0; w < 17; w++) {
			s[w * 4 + 0] ^= load_le64(e_ptr + 8u * w);
			uint64_t jw;
			if (blk == 0 && w < 4) {
				jw = load_le64(z + 8u * w);
			} else {
				size_t off = (size_t)blk * 136u + (size_t)w * 8u - 32u;
				jw = load_le64(ct + off);
			}
			s[w * 4 + 1] ^= jw;
		}
		if (use_512) hw_keccak_f1600_x4_avx512_asm(s);
		else hw_keccak_f1600_x4_avx2_asm(s);
	}

	/* Block 8 (final): ek has 96 bytes left (1184 - 1088), jbuf has 32 bytes left (1120 - 1088). */
	const uint8_t *e_tail = ek + 1088;
	for (unsigned w = 0; w < 12; w++) s[w * 4 + 0] ^= load_le64(e_tail + 8u * w);
	s[12 * 4 + 0] ^= 0x06ULL;
	s[16 * 4 + 0] ^= (uint64_t)0x80u << 56;

	const uint8_t *c_tail = ct + 1056;
	for (unsigned w = 0; w < 4; w++) s[w * 4 + 1] ^= load_le64(c_tail + 8u * w);
	s[4 * 4 + 1] ^= 0x1fULL;
	s[16 * 4 + 1] ^= (uint64_t)0x80u << 56;

	if (use_512) hw_keccak_f1600_x4_avx512_asm(s);
	else hw_keccak_f1600_x4_avx2_asm(s);

	x4_extract_32(s, 0, h_chk);
	x4_extract_32(s, 1, kbar);
	mlkem_wipe(s, sizeof s);
}
#elif defined(HW_MLKEM_ARM64_NEON)
static inline void x2_absorb_seed_shake128(uint64_t s[25 * 2], unsigned lane, const uint8_t rho[32], uint8_t j,
                                           uint8_t i) {
	for (unsigned w = 0; w < 4; w++) s[w * 2 + lane] = load_le64(rho + 8u * w);
	s[4 * 2 + lane] = (uint64_t)j | ((uint64_t)i << 8) | ((uint64_t)0x1fu << 16);
	s[20 * 2 + lane] = (uint64_t)0x80u << 56;
}

static inline void x2_absorb_seed_shake256(uint64_t s[25 * 2], unsigned lane, const uint8_t seed[32], uint8_t nonce) {
	for (unsigned w = 0; w < 4; w++) s[w * 2 + lane] = load_le64(seed + 8u * w);
	s[4 * 2 + lane] = (uint64_t)nonce | ((uint64_t)0x1fu << 8);
	s[16 * 2 + lane] = (uint64_t)0x80u << 56;
}

static inline void x2_extract_168(const uint64_t s[25 * 2], unsigned lane, uint8_t out[168]) {
	for (unsigned w = 0; w < 21; w++) store_le64(out + 8u * w, s[w * 2 + lane]);
}

static inline void x2_extract_128(const uint64_t s[25 * 2], unsigned lane, uint8_t out[128]) {
	for (unsigned w = 0; w < 16; w++) store_le64(out + 8u * w, s[w * 2 + lane]);
}

static inline void x2_extract_32(const uint64_t s[25 * 2], unsigned lane, uint8_t out[32]) {
	for (unsigned w = 0; w < 4; w++) store_le64(out + 8u * w, s[w * 2 + lane]);
}

static void x2_finish_ntt_lane(poly *dst, unsigned ctr, const uint64_t s[25 * 2], unsigned lane) {
	if (ctr >= 256) return;
	keccak_ctx kc;
	for (unsigned k = 0; k < 25; k++) kc.s[k] = s[k * 2 + lane];
	kc.rate = 168;
	kc.pos = 168;
	uint8_t extra[168];
	while (ctr < 256) {
		keccak_squeeze(&kc, extra, sizeof extra);
		ctr = reject_sample_buf(dst, ctr, extra, sizeof extra);
	}
}

static void x2_sample_ntt_2(poly *p0, poly *p1, const uint8_t rho[32], uint8_t j0, uint8_t i0, uint8_t j1, uint8_t i1) {
	_Alignas(16) uint64_t s[25 * 2];
	memset(s, 0, sizeof s);
	x2_absorb_seed_shake128(s, 0, rho, j0, i0);
	x2_absorb_seed_shake128(s, 1, rho, j1, i1);

	unsigned ctr0 = 0, ctr1 = 0;
	uint8_t buf[168];
	for (unsigned blk = 0; blk < 3; blk++) {
		if (ctr0 >= 256 && ctr1 >= 256) break;
		if (ctr0 >= 256 || ctr1 >= 256) {
			/* Only one lane left: finish it with 1-way scalar instead of a 2-way perm. */
			if (ctr0 < 256) x2_finish_ntt_lane(p0, ctr0, s, 0);
			if (ctr1 < 256) x2_finish_ntt_lane(p1, ctr1, s, 1);
			return;
		}
		hw_keccak_f1600_x2_arm64_asm(s);
		x2_extract_168(s, 0, buf);
		ctr0 = reject_sample_buf(p0, ctr0, buf, sizeof buf);
		x2_extract_168(s, 1, buf);
		ctr1 = reject_sample_buf(p1, ctr1, buf, sizeof buf);
	}
	x2_finish_ntt_lane(p0, ctr0, s, 0);
	x2_finish_ntt_lane(p1, ctr1, s, 1);
}

/* Batch 9 matrix A SHAKE128 calls + 6 or 7 CBD SHAKE256 calls using 2-way FEAT_SHA3 Keccak. */
static void gen_matrix_and_cbd_x2_arm64(polyvec a[MLKEM_K], const uint8_t rho[32], int transposed,
                                        const uint8_t seed[32], poly *p0, poly *p1, poly *p2, poly *q0, poly *q1,
                                        poly *q2, poly *e2) {
	poly *b[8] = {&a[0].vec[0], &a[0].vec[1], &a[0].vec[2], &a[1].vec[0],
	              &a[1].vec[1], &a[1].vec[2], &a[2].vec[0], &a[2].vec[1]};
	uint8_t js[8], is[8];
	if (transposed) {
		js[0] = 0; is[0] = 0; js[1] = 0; is[1] = 1; js[2] = 0; is[2] = 2; js[3] = 1; is[3] = 0;
		js[4] = 1; is[4] = 1; js[5] = 1; is[5] = 2; js[6] = 2; is[6] = 0; js[7] = 2; is[7] = 1;
	} else {
		js[0] = 0; is[0] = 0; js[1] = 1; is[1] = 0; js[2] = 2; is[2] = 0; js[3] = 0; is[3] = 1;
		js[4] = 1; is[4] = 1; js[5] = 2; is[5] = 1; js[6] = 0; is[6] = 2; js[7] = 1; is[7] = 2;
	}

	for (unsigned k = 0; k < 4; k++) {
		x2_sample_ntt_2(b[2 * k], b[2 * k + 1], rho, js[2 * k], is[2 * k], js[2 * k + 1], is[2 * k + 1]);
	}

	/* Interleave A[2,2] (lane 0) with CBD nonces 0, 1, 2 (lane 1). */
	_Alignas(16) uint64_t s[25 * 2];
	uint64_t a8_state[25];
	uint8_t buf168[168], buf128[128];
	poly *cbd012[3] = {p0, p1, p2};
	unsigned ctr8 = 0;

	memset(a8_state, 0, sizeof a8_state);
	a8_state[0] = load_le64(rho + 0);
	a8_state[1] = load_le64(rho + 8);
	a8_state[2] = load_le64(rho + 16);
	a8_state[3] = load_le64(rho + 24);
	a8_state[4] = (uint64_t)2 | ((uint64_t)2 << 8) | ((uint64_t)0x1fu << 16);
	a8_state[20] = (uint64_t)0x80u << 56;

	for (unsigned blk = 0; blk < 3; blk++) {
		memset(s, 0, sizeof s);
		for (unsigned k = 0; k < 25; k++) s[k * 2 + 0] = a8_state[k];
		x2_absorb_seed_shake256(s, 1, seed, (uint8_t)blk);
		hw_keccak_f1600_x2_arm64_asm(s);

		if (ctr8 < 256) {
			x2_extract_168(s, 0, buf168);
			ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
			for (unsigned k = 0; k < 25; k++) a8_state[k] = s[k * 2 + 0];
		}
		x2_extract_128(s, 1, buf128);
		cbd_eta2_from_buf(cbd012[blk], buf128);
	}

	/* Pair CBD nonces (3, 4). */
	memset(s, 0, sizeof s);
	x2_absorb_seed_shake256(s, 0, seed, 3);
	x2_absorb_seed_shake256(s, 1, seed, 4);
	hw_keccak_f1600_x2_arm64_asm(s);
	x2_extract_128(s, 0, buf128);
	cbd_eta2_from_buf(q0, buf128);
	x2_extract_128(s, 1, buf128);
	cbd_eta2_from_buf(q1, buf128);

	if (e2 != NULL) {
		/* Pair CBD nonces (5, 6). */
		memset(s, 0, sizeof s);
		x2_absorb_seed_shake256(s, 0, seed, 5);
		x2_absorb_seed_shake256(s, 1, seed, 6);
		hw_keccak_f1600_x2_arm64_asm(s);
		x2_extract_128(s, 0, buf128);
		cbd_eta2_from_buf(q2, buf128);
		x2_extract_128(s, 1, buf128);
		cbd_eta2_from_buf(e2, buf128);
	} else {
		poly_cbd_eta2(q2, seed, 5);
	}

	if (ctr8 < 256) {
		keccak_ctx kc;
		memcpy(kc.s, a8_state, sizeof a8_state);
		kc.rate = 168;
		kc.pos = 168;
		while (ctr8 < 256) {
			keccak_squeeze(&kc, buf168, sizeof buf168);
			ctr8 = reject_sample_buf(&a[2].vec[2], ctr8, buf168, sizeof buf168);
		}
	}

	mlkem_wipe(s, sizeof s);
	mlkem_wipe(buf128, sizeof buf128);
	mlkem_wipe(a8_state, sizeof a8_state);
}

/* Compute h_chk = SHA3-256(ek[1184]) and kbar = SHAKE256(z[32] || ct[1088], 32) in parallel. */
static void decaps_h_and_j_x2_arm64(uint8_t h_chk[32], uint8_t kbar[32], const uint8_t ek[HW_MLKEM768_EK_LEN],
                                    const uint8_t z[32], const uint8_t ct[HW_MLKEM768_CT_LEN]) {
	_Alignas(16) uint64_t s[25 * 2];
	memset(s, 0, sizeof s);

	for (unsigned blk = 0; blk < 8; blk++) {
		const uint8_t *e_ptr = ek + 136u * blk;
		for (unsigned w = 0; w < 17; w++) {
			s[w * 2 + 0] ^= load_le64(e_ptr + 8u * w);
			uint64_t jw;
			if (blk == 0 && w < 4) {
				jw = load_le64(z + 8u * w);
			} else {
				size_t off = (size_t)blk * 136u + (size_t)w * 8u - 32u;
				jw = load_le64(ct + off);
			}
			s[w * 2 + 1] ^= jw;
		}
		hw_keccak_f1600_x2_arm64_asm(s);
	}

	const uint8_t *e_tail = ek + 1088;
	for (unsigned w = 0; w < 12; w++) s[w * 2 + 0] ^= load_le64(e_tail + 8u * w);
	s[12 * 2 + 0] ^= 0x06ULL;
	s[16 * 2 + 0] ^= (uint64_t)0x80u << 56;

	const uint8_t *c_tail = ct + 1056;
	for (unsigned w = 0; w < 4; w++) s[w * 2 + 1] ^= load_le64(c_tail + 8u * w);
	s[4 * 2 + 1] ^= 0x1fULL;
	s[16 * 2 + 1] ^= (uint64_t)0x80u << 56;

	hw_keccak_f1600_x2_arm64_asm(s);

	x2_extract_32(s, 0, h_chk);
	x2_extract_32(s, 1, kbar);
	mlkem_wipe(s, sizeof s);
}
#endif

// ---- Serialization and Compression (FIPS 203 Algorithms 4-6) -------------------------------

static void poly_tobytes(uint8_t r[384], const poly *a) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_vbmi_active()) {
		hw_mlkem768_poly_tobytes_avx512_vbmi_asm(r, a->coeffs);
		return;
	}
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_tobytes_avx512_asm(r, a->coeffs);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_poly_tobytes_avx2_asm(r, a->coeffs);
		return;
	}
#endif
	poly t = *a;
	poly_csubq(&t);
	for (unsigned i = 0; i < 128; i++) {
		uint16_t t0 = (uint16_t)t.coeffs[2 * i];
		uint16_t t1 = (uint16_t)t.coeffs[2 * i + 1];
		r[3 * i + 0] = (uint8_t)(t0);
		r[3 * i + 1] = (uint8_t)((t0 >> 8) | (t1 << 4));
		r[3 * i + 2] = (uint8_t)(t1 >> 4);
	}
}

// Returns 0 if every decoded coefficient is < q (FIPS 203 section 7.2 modulus check), else -1.
static int poly_frombytes_check(poly *r, const uint8_t a[384], int check_mod) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_vbmi_active()) {
		return hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm(r->coeffs, a, check_mod);
	}
#endif
	int bad = 0;
	for (unsigned i = 0; i < 128; i++) {
		uint16_t t0 = (uint16_t)(((uint16_t)a[3 * i + 0] | ((uint16_t)a[3 * i + 1] << 8)) & 0x0fffu);
		uint16_t t1 = (uint16_t)(((uint16_t)a[3 * i + 1] >> 4) | ((uint16_t)a[3 * i + 2] << 4));
		if (check_mod && (t0 >= MLKEM_Q || t1 >= MLKEM_Q)) bad = -1;
		r->coeffs[2 * i + 0] = (int16_t)t0;
		r->coeffs[2 * i + 1] = (int16_t)t1;
	}
	return bad;
}

static void poly_frommsg(poly *r, const uint8_t msg[32]) {
	for (unsigned i = 0; i < 32; i++) {
		for (unsigned j = 0; j < 8; j++) {
			int16_t mask = (int16_t)(-((int16_t)((msg[i] >> j) & 1)));
			r->coeffs[8 * i + j] = (int16_t)(mask & ((MLKEM_Q + 1) / 2));
		}
	}
}

static void poly_tomsg(uint8_t msg[32], const poly *a) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_tomsg_avx512_asm(msg, a->coeffs);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_tomsg_arm64_asm(msg, a->coeffs);
		return;
	}
#endif
	poly t = *a;
	poly_csubq(&t);
	for (unsigned i = 0; i < 32; i++) {
		msg[i] = 0;
		for (unsigned j = 0; j < 8; j++) {
			// round(2 * x / q) mod 2 = floor((2*x + q/2) / q) & 1 (exact across all x in [0, q-1])
			uint32_t x = (uint32_t)t.coeffs[8 * i + j];
			uint32_t bit = (uint32_t)((((uint64_t)(x << 1) + MLKEM_Q / 2) * 80636ULL) >> 28) & 1u;
			msg[i] |= (uint8_t)(bit << j);
		}
	}
}

static void poly_compress4(uint8_t r[128], const poly *a) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_compress4_avx512_asm(r, a->coeffs);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_compress4_arm64_asm(r, a->coeffs);
		return;
	}
#endif
	poly t = *a;
	poly_csubq(&t);
	uint8_t tmp[8];
	for (unsigned i = 0; i < 32; i++) {
		for (unsigned j = 0; j < 8; j++) {
			uint32_t x = (uint32_t)t.coeffs[8 * i + j];
			tmp[j] = (uint8_t)((((uint64_t)(x << 4) + MLKEM_Q / 2) * 80636ULL >> 28) & 0x0fu);
		}
		r[4 * i + 0] = (uint8_t)(tmp[0] | (tmp[1] << 4));
		r[4 * i + 1] = (uint8_t)(tmp[2] | (tmp[3] << 4));
		r[4 * i + 2] = (uint8_t)(tmp[4] | (tmp[5] << 4));
		r[4 * i + 3] = (uint8_t)(tmp[6] | (tmp[7] << 4));
	}
}

static void poly_decompress4(poly *r, const uint8_t a[128]) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_poly_decompress4_avx512_asm(r->coeffs, a);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_poly_decompress4_arm64_asm(r->coeffs, a);
		return;
	}
#endif
	for (unsigned i = 0; i < 128; i++) {
		r->coeffs[2 * i + 0] = (int16_t)((((uint32_t)(a[i] & 0x0fu) * MLKEM_Q) + 8u) >> 4);
		r->coeffs[2 * i + 1] = (int16_t)((((uint32_t)(a[i] >> 4) * MLKEM_Q) + 8u) >> 4);
	}
}

static void polyvec_compress10(uint8_t r[960], const polyvec *a) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_vbmi_active()) {
		hw_mlkem768_polyvec_compress10_avx512_vbmi_asm(r, a->vec[0].coeffs);
		return;
	}
	if (mlkem768_avx512_active()) {
		hw_mlkem768_polyvec_compress10_avx512_asm(r, a->vec[0].coeffs);
		return;
	}
#endif
	uint16_t t[4];
	unsigned out = 0;
	for (unsigned i = 0; i < MLKEM_K; i++) {
		poly p = a->vec[i];
		poly_csubq(&p);
		for (unsigned j = 0; j < 64; j++) {
			for (unsigned k = 0; k < 4; k++) {
				uint64_t x = (uint64_t)p.coeffs[4 * j + k];
				// FIPS 203 Compress_10(x) = round(1024 * x / q) mod 1024.
				// Exact constant-time division across all x in [0, q-1]: ceil(2^32 / q) = 1290168.
				t[k] = (uint16_t)(((((x << 10) + MLKEM_Q / 2) * 1290168ULL) >> 32) & 0x3ffu);
			}
			r[out + 0] = (uint8_t)(t[0]);
			r[out + 1] = (uint8_t)((t[0] >> 8) | (t[1] << 2));
			r[out + 2] = (uint8_t)((t[1] >> 6) | (t[2] << 4));
			r[out + 3] = (uint8_t)((t[2] >> 4) | (t[3] << 6));
			r[out + 4] = (uint8_t)(t[3] >> 2);
			out += 5;
		}
	}
}

static void polyvec_decompress10(polyvec *r, const uint8_t a[960]) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_vbmi_active()) {
		hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm(r->vec[0].coeffs, a);
		return;
	}
#endif
	unsigned in = 0;
	for (unsigned i = 0; i < MLKEM_K; i++) {
		for (unsigned j = 0; j < 64; j++) {
			uint16_t t0 = (uint16_t)(((uint16_t)a[in + 0] | ((uint16_t)a[in + 1] << 8)) & 0x3ffu);
			uint16_t t1 = (uint16_t)((((uint16_t)a[in + 1] >> 2) | ((uint16_t)a[in + 2] << 6)) & 0x3ffu);
			uint16_t t2 = (uint16_t)((((uint16_t)a[in + 2] >> 4) | ((uint16_t)a[in + 3] << 4)) & 0x3ffu);
			uint16_t t3 = (uint16_t)((((uint16_t)a[in + 3] >> 6) | ((uint16_t)a[in + 4] << 2)) & 0x3ffu);
			r->vec[i].coeffs[4 * j + 0] = (int16_t)((((uint32_t)t0 * MLKEM_Q) + 512u) >> 10);
			r->vec[i].coeffs[4 * j + 1] = (int16_t)((((uint32_t)t1 * MLKEM_Q) + 512u) >> 10);
			r->vec[i].coeffs[4 * j + 2] = (int16_t)((((uint32_t)t2 * MLKEM_Q) + 512u) >> 10);
			r->vec[i].coeffs[4 * j + 3] = (int16_t)((((uint32_t)t3 * MLKEM_Q) + 512u) >> 10);
			in += 5;
		}
	}
}

static void polyvec_ntt(polyvec *r) {
	for (unsigned i = 0; i < MLKEM_K; i++) poly_ntt(&r->vec[i]);
}

static void polyvec_basemul_acc(poly *r, const polyvec *a, const polyvec *b) {
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		hw_mlkem768_basemul_acc_avx512_asm(r->coeffs, a->vec[0].coeffs, b->vec[0].coeffs, MLKEM_ZETAS);
		return;
	}
	if (hw_mlkem768_avx2_active()) {
		hw_mlkem768_basemul_acc_avx2_asm(r->coeffs, a->vec[0].coeffs, b->vec[0].coeffs, MLKEM_ZETAS);
		return;
	}
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_neon_active()) {
		hw_mlkem768_basemul_acc_arm64_asm(r->coeffs, a->vec[0].coeffs, b->vec[0].coeffs, MLKEM_ZETAS);
		return;
	}
#endif
	poly t;
	poly_basemul_mont(r, &a->vec[0], &b->vec[0]);
	for (unsigned i = 1; i < MLKEM_K; i++) {
		poly_basemul_mont(&t, &a->vec[i], &b->vec[i]);
		poly_add(r, r, &t);
	}
	poly_reduce(r);
}

static void gen_matrix(polyvec a[MLKEM_K], const uint8_t rho[32], int transposed) {
	for (unsigned i = 0; i < MLKEM_K; i++) {
		for (unsigned j = 0; j < MLKEM_K; j++) {
			if (transposed) sample_ntt(&a[i].vec[j], rho, (uint8_t)i, (uint8_t)j);
			else sample_ntt(&a[i].vec[j], rho, (uint8_t)j, (uint8_t)i);
		}
	}
}

// ---- K-PKE (FIPS 203 Algorithms 13, 14, 15) ------------------------------------------------

static void kpke_keygen(uint8_t ek[HW_MLKEM768_EK_LEN], uint8_t dkpke[1152], const uint8_t d[32]) {
	uint8_t in[33], buf[64];
	memcpy(in, d, 32);
	in[32] = MLKEM_K;
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) sha3_512_1blk_avx512(buf, in, sizeof in);
	else
#endif
	hw_mlkem768_sha3_512(in, sizeof in, buf);
	const uint8_t *rho = buf;
	const uint8_t *sigma = buf + 32;

	polyvec a[MLKEM_K], s, e, t;
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		gen_matrix_and_cbd_x4_avx512(a, rho, sigma, &s.vec[0], &s.vec[1], &s.vec[2], &e.vec[0], &e.vec[1],
		                             &e.vec[2]);
	} else if (hw_mlkem768_avx2_active()) {
		gen_matrix_and_cbd_x4(a, rho, 0, sigma, &s.vec[0], &s.vec[1], &s.vec[2], &e.vec[0], &e.vec[1], &e.vec[2],
		                      NULL);
	} else
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_sha3_active()) {
		gen_matrix_and_cbd_x2_arm64(a, rho, 0, sigma, &s.vec[0], &s.vec[1], &s.vec[2], &e.vec[0], &e.vec[1],
		                            &e.vec[2], NULL);
	} else
#endif
	{
		gen_matrix(a, rho, 0);
		uint8_t nonce = 0;
		for (unsigned i = 0; i < MLKEM_K; i++) poly_cbd_eta2(&s.vec[i], sigma, nonce++);
		for (unsigned i = 0; i < MLKEM_K; i++) poly_cbd_eta2(&e.vec[i], sigma, nonce++);
	}

	polyvec_ntt(&s);
	polyvec_ntt(&e);

	for (unsigned i = 0; i < MLKEM_K; i++) {
		polyvec_basemul_acc(&t.vec[i], &a[i], &s);
		poly_tomont(&t.vec[i]);
		poly_add(&t.vec[i], &t.vec[i], &e.vec[i]);
		/* poly_tobytes begins with barrett_reduce/CSUBQ, so skip redundant poly_reduce here. */
	}

	for (unsigned i = 0; i < MLKEM_K; i++) poly_tobytes(ek + 384 * i, &t.vec[i]);
	memcpy(ek + 1152, rho, 32);
	for (unsigned i = 0; i < MLKEM_K; i++) poly_tobytes(dkpke + 384 * i, &s.vec[i]);

	mlkem_wipe(in, sizeof in);
	mlkem_wipe(buf, sizeof buf);
	mlkem_wipe(&s, sizeof s);
	mlkem_wipe(&e, sizeof e);
}

static void kpke_encrypt_with_at_t(uint8_t ct[HW_MLKEM768_CT_LEN], const polyvec *t, const uint8_t m[32],
                                   const polyvec at[MLKEM_K], polyvec *y, polyvec *e1, poly *e2) {
	polyvec u;
	poly mu, v;

	polyvec_ntt(y);
	for (unsigned i = 0; i < MLKEM_K; i++) {
		polyvec_basemul_acc(&u.vec[i], &at[i], y);
		poly_invntt_tomont(&u.vec[i]);
		poly_add(&u.vec[i], &u.vec[i], &e1->vec[i]);
		/* polyvec_compress10 begins with barrett_reduce/CSUBQ. */
	}

	polyvec_basemul_acc(&v, t, y);
	poly_invntt_tomont(&v);
	poly_frommsg(&mu, m);
	poly_add(&v, &v, e2);
	poly_add(&v, &v, &mu);
	/* poly_compress4 begins with barrett_reduce/CSUBQ. */

	polyvec_compress10(ct, &u);
	poly_compress4(ct + 960, &v);

	mlkem_wipe(y, sizeof *y);
	mlkem_wipe(e1, sizeof *e1);
	mlkem_wipe(e2, sizeof *e2);
	mlkem_wipe(&mu, sizeof mu);
}

static void kpke_encrypt_with_at(uint8_t ct[HW_MLKEM768_CT_LEN], const uint8_t ek[HW_MLKEM768_EK_LEN],
                                 const uint8_t m[32], const polyvec at[MLKEM_K], polyvec *y, polyvec *e1, poly *e2) {
	polyvec t;
	for (unsigned i = 0; i < MLKEM_K; i++) (void)poly_frombytes_check(&t.vec[i], ek + 384 * i, 0);
	kpke_encrypt_with_at_t(ct, &t, m, at, y, e1, e2);
}

static void kpke_encrypt(uint8_t ct[HW_MLKEM768_CT_LEN], const uint8_t ek[HW_MLKEM768_EK_LEN], const uint8_t m[32],
                         const uint8_t coins[32]) {
	polyvec at[MLKEM_K], t, y, e1, u;
	poly e2, mu, v;
	for (unsigned i = 0; i < MLKEM_K; i++) (void)poly_frombytes_check(&t.vec[i], ek + 384 * i, 0);
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		gen_matrix_and_cbd_x8_avx512(at, ek + 1152, 1, coins, &y.vec[0], &y.vec[1], &y.vec[2], &e1.vec[0],
		                             &e1.vec[1], &e1.vec[2], &e2);
	} else if (hw_mlkem768_avx2_active()) {
		gen_matrix_and_cbd_x4(at, ek + 1152, 1, coins, &y.vec[0], &y.vec[1], &y.vec[2], &e1.vec[0], &e1.vec[1],
		                      &e1.vec[2], &e2);
	} else
#elif defined(HW_MLKEM_ARM64_NEON)
	if (mlkem768_sha3_active()) {
		gen_matrix_and_cbd_x2_arm64(at, ek + 1152, 1, coins, &y.vec[0], &y.vec[1], &y.vec[2], &e1.vec[0],
		                            &e1.vec[1], &e1.vec[2], &e2);
	} else
#endif
	{
		gen_matrix(at, ek + 1152, 1);
		uint8_t nonce = 0;
		for (unsigned i = 0; i < MLKEM_K; i++) poly_cbd_eta2(&y.vec[i], coins, nonce++);
		for (unsigned i = 0; i < MLKEM_K; i++) poly_cbd_eta2(&e1.vec[i], coins, nonce++);
		poly_cbd_eta2(&e2, coins, nonce);
	}

	polyvec_ntt(&y);
	for (unsigned i = 0; i < MLKEM_K; i++) {
		polyvec_basemul_acc(&u.vec[i], &at[i], &y);
		poly_invntt_tomont(&u.vec[i]);
		poly_add(&u.vec[i], &u.vec[i], &e1.vec[i]);
		/* polyvec_compress10 begins with barrett_reduce/CSUBQ. */
	}

	polyvec_basemul_acc(&v, &t, &y);
	poly_invntt_tomont(&v);
	poly_frommsg(&mu, m);
	poly_add(&v, &v, &e2);
	poly_add(&v, &v, &mu);
	/* poly_compress4 begins with barrett_reduce/CSUBQ. */

	polyvec_compress10(ct, &u);
	poly_compress4(ct + 960, &v);

	mlkem_wipe(&y, sizeof y);
	mlkem_wipe(&e1, sizeof e1);
	mlkem_wipe(&e2, sizeof e2);
	mlkem_wipe(&mu, sizeof mu);
}

static void kpke_decrypt(uint8_t m[32], const uint8_t dkpke[1152], const uint8_t ct[HW_MLKEM768_CT_LEN]) {
	polyvec s, u;
	poly v, mp;
	polyvec_decompress10(&u, ct);
	poly_decompress4(&v, ct + 960);
	for (unsigned i = 0; i < MLKEM_K; i++) (void)poly_frombytes_check(&s.vec[i], dkpke + 384 * i, 0);

	polyvec_ntt(&u);
	polyvec_basemul_acc(&mp, &s, &u);
	poly_invntt_tomont(&mp);
	poly_sub(&mp, &v, &mp);
	/* poly_tomsg begins with barrett_reduce/CSUBQ. */
	poly_tomsg(m, &mp);

	mlkem_wipe(&s, sizeof s);
	mlkem_wipe(&mp, sizeof mp);
}

// ---- Public ML-KEM-768 API (FIPS 203 Algorithms 16-21) -------------------------------------

void hw_mlkem768_keygen_derand(uint8_t ek[HW_MLKEM768_EK_LEN], uint8_t dk[HW_MLKEM768_DK_LEN],
                               const uint8_t d[HW_MLKEM768_SEED_LEN], const uint8_t z[HW_MLKEM768_SEED_LEN]) {
	kpke_keygen(ek, dk, d);
	memcpy(dk + 1152, ek, HW_MLKEM768_EK_LEN);
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) sha3_256_ek_avx512(dk + 2336, ek);
	else
#endif
	hw_mlkem768_sha3_256(ek, HW_MLKEM768_EK_LEN, dk + 2336);
	memcpy(dk + 2368, z, 32);
}

int hw_mlkem768_keygen(uint8_t ek[HW_MLKEM768_EK_LEN], uint8_t dk[HW_MLKEM768_DK_LEN]) {
	uint8_t d[32], z[32];
	if (hw_sys_random(d, sizeof d) != 0 || hw_sys_random(z, sizeof z) != 0) {
		mlkem_wipe(d, sizeof d);
		mlkem_wipe(z, sizeof z);
		return -1;
	}
	hw_mlkem768_keygen_derand(ek, dk, d, z);
	mlkem_wipe(d, sizeof d);
	mlkem_wipe(z, sizeof z);
	return 0;
}

int hw_mlkem768_encaps_derand(uint8_t ct[HW_MLKEM768_CT_LEN], uint8_t ss[HW_MLKEM768_SS_LEN],
                              const uint8_t ek[HW_MLKEM768_EK_LEN], const uint8_t m[HW_MLKEM768_COINS_LEN]) {
	// FIPS 203 section 7.2 encapsulation key modulus check.
	polyvec t_chk;
	for (unsigned i = 0; i < MLKEM_K; i++) {
		if (poly_frombytes_check(&t_chk.vec[i], ek + 384 * i, 1) != 0) return -1;
	}

	uint8_t buf[64], kr[64];
	memcpy(buf, m, 32);
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		polyvec at[MLKEM_K], y, e1;
		poly e2;
		encaps_h_and_matrix_avx512(buf + 32, at, ek);
		sha3_512_1blk_avx512(kr, buf, sizeof buf);
		cbd7_x4_avx512(kr + 32, &y.vec[0], &y.vec[1], &y.vec[2], &e1.vec[0], &e1.vec[1], &e1.vec[2], &e2);
		kpke_encrypt_with_at_t(ct, &t_chk, m, at, &y, &e1, &e2);
		memcpy(ss, kr, 32);
		mlkem_wipe(buf, sizeof buf);
		mlkem_wipe(kr, sizeof kr);
		return 0;
	}
#endif
	hw_mlkem768_sha3_256(ek, HW_MLKEM768_EK_LEN, buf + 32);
	hw_mlkem768_sha3_512(buf, sizeof buf, kr);

	kpke_encrypt(ct, ek, m, kr + 32);
	memcpy(ss, kr, 32);

	mlkem_wipe(buf, sizeof buf);
	mlkem_wipe(kr, sizeof kr);
	return 0;
}

int hw_mlkem768_encaps(uint8_t ct[HW_MLKEM768_CT_LEN], uint8_t ss[HW_MLKEM768_SS_LEN],
                       const uint8_t ek[HW_MLKEM768_EK_LEN]) {
	uint8_t m[32];
	if (hw_sys_random(m, sizeof m) != 0) return -1;
	int rc = hw_mlkem768_encaps_derand(ct, ss, ek, m);
	mlkem_wipe(m, sizeof m);
	return rc;
}

int hw_mlkem768_decaps(uint8_t ss[HW_MLKEM768_SS_LEN], const uint8_t ct[HW_MLKEM768_CT_LEN],
                       const uint8_t dk[HW_MLKEM768_DK_LEN]) {
	const uint8_t *ek = dk + 1152;
	const uint8_t *h_ek = dk + 2336;
	const uint8_t *z = dk + 2368;

	// FIPS 203 section 7.3 hash check on decapsulation key.
	uint8_t h_chk[32], kbar[32];
#if defined(HW_MLKEM_X64_AVX2)
	if (mlkem768_avx512_active()) {
		polyvec at[MLKEM_K], y, e1;
		poly e2;
		decaps_h_j_a05_avx512(h_chk, kbar, at, ek, z, ct);
		if (!hw_ct_equal(h_chk, h_ek, 32)) {
			mlkem_wipe(kbar, sizeof kbar);
			return -1;
		}
		uint8_t buf[64], kr[64], ct2[HW_MLKEM768_CT_LEN];
		kpke_decrypt(buf, dk, ct);
		memcpy(buf + 32, h_ek, 32);
		decaps_a68_g_cbd_avx512(kr, buf, at, ek + 1152, &y.vec[0], &y.vec[1], &y.vec[2], &e1.vec[0], &e1.vec[1],
		                        &e1.vec[2], &e2);
		kpke_encrypt_with_at(ct2, ek, buf, at, &y, &e1, &e2);
		int fail = !hw_ct_equal(ct, ct2, HW_MLKEM768_CT_LEN);
		uint8_t mask = (uint8_t)(0u - (unsigned)fail);
		for (size_t i = 0; i < 32; i++) {
			ss[i] = (uint8_t)((kr[i] & ~mask) | (kbar[i] & mask));
		}
		mlkem_wipe(buf, sizeof buf);
		mlkem_wipe(kr, sizeof kr);
		mlkem_wipe(kbar, sizeof kbar);
		mlkem_wipe(ct2, sizeof ct2);
		return 0;
	}
	int did_j = 0;
	if (hw_mlkem768_avx2_active()) {
		decaps_h_and_j_x2_avx2(h_chk, kbar, ek, z, ct);
		did_j = 1;
	} else
#elif defined(HW_MLKEM_ARM64_NEON)
	int did_j = 0;
	if (mlkem768_sha3_active()) {
		decaps_h_and_j_x2_arm64(h_chk, kbar, ek, z, ct);
		did_j = 1;
	} else
#endif
	{
		hw_mlkem768_sha3_256(ek, HW_MLKEM768_EK_LEN, h_chk);
	}
	if (!hw_ct_equal(h_chk, h_ek, 32)) {
#if defined(HW_MLKEM_X64_AVX2) || defined(HW_MLKEM_ARM64_NEON)
		if (did_j) mlkem_wipe(kbar, sizeof kbar);
#endif
		return -1;
	}

	uint8_t buf[64], kr[64], ct2[HW_MLKEM768_CT_LEN];
	kpke_decrypt(buf, dk, ct);
	memcpy(buf + 32, h_ek, 32);
	hw_mlkem768_sha3_512(buf, sizeof buf, kr);

	kpke_encrypt(ct2, ek, buf, kr + 32);
	int fail = !hw_ct_equal(ct, ct2, HW_MLKEM768_CT_LEN);

#if defined(HW_MLKEM_X64_AVX2) || defined(HW_MLKEM_ARM64_NEON)
	if (!did_j)
#endif
	{
		uint8_t jbuf[32 + HW_MLKEM768_CT_LEN];
		memcpy(jbuf, z, 32);
		memcpy(jbuf + 32, ct, HW_MLKEM768_CT_LEN);
		hw_mlkem768_shake256(jbuf, sizeof jbuf, kbar, sizeof kbar);
		mlkem_wipe(jbuf, sizeof jbuf);
	}

	// Constant-time select: ss = fail ? kbar : kr[0..31].
	uint8_t mask = (uint8_t)(0u - (unsigned)fail);
	for (size_t i = 0; i < 32; i++) {
		ss[i] = (uint8_t)((kr[i] & ~mask) | (kbar[i] & mask));
	}

	mlkem_wipe(buf, sizeof buf);
	mlkem_wipe(kr, sizeof kr);
	mlkem_wipe(kbar, sizeof kbar);
	mlkem_wipe(ct2, sizeof ct2);
	return 0;
}
