/*
 * holywisp/ed25519_verify.h implementation (RFC 8032 verify-only).
 *
 * Uses radix-2^64 (4x64-bit limbs mod 2^256 - 38) with x86-64 BMI2+ADX dispatch to
 * hw_fe25519_mul_bmi2 / hw_fe25519_sqr_bmi2 (from src/common/asm/x25519_x64.S),
 * joint wNAF-5 (base point B, precomputed odd multiples) + wNAF-5 (dynamic -A),
 * extended twisted Edwards doubling (4M+4S), and cached duif/extended additions.
 * Falls back cleanly to portable C11 radix-2^16 when BMI2+ADX is absent.
 */
#include "holywisp/ed25519_verify.h"

#include "holywisp/sha512.h"

#include <string.h>

// Base point order L in little-endian bytes.
static const uint8_t ED_L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                 0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

// Field prime p = 2^255 - 19 in little-endian bytes.
static const uint8_t ED_P[32] = {0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};

// Returns 1 if a < b (32-byte little-endian unsigned integers), 0 otherwise.
static int le32_lt(const uint8_t a[32], const uint8_t b[32]) {
	for (int i = 31; i >= 0; i--) {
		if (a[i] < b[i]) return 1;
		if (a[i] > b[i]) return 0;
	}
	return 0;
}

#if !defined(__SIZEOF_INT128__)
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
#endif

/* Fast Barrett reduction of 64-byte LE integer mod L (proven exact for all 512-bit inputs). */
#if defined(__SIZEOF_INT128__)
__extension__ typedef unsigned __int128 ed_sc_u128;

static void scalar_reduce(uint8_t r[64]) {
	static const uint64_t MU[4] = {0x7ed9ce5a30a2c131ULL, 0xb2106215d086329aULL, 0xfffffffffffffffeULL,
	                               0xffffffffffffffffULL};
	static const uint64_t LL[4] = {0x5812631a5cf5d3edULL, 0x14def9dea2f79cd6ULL, 0ULL, 0x1000000000000000ULL};
	uint64_t h[8];
	memcpy(h, r, 64);

	/* p = u * MU (4x4 -> 8 limbs), where u = h >> 256. */
	uint64_t p[8] = {0};
	for (int i = 0; i < 4; i++) {
		ed_sc_u128 carry = 0;
		for (int j = 0; j < 4; j++) {
			ed_sc_u128 cur = (ed_sc_u128)h[4 + i] * MU[j] + p[i + j] + carry;
			p[i + j] = (uint64_t)cur;
			carry = cur >> 64;
		}
		p[i + 4] = (uint64_t)carry;
	}

	/* q = p >> 252 (5 limbs: q[0..4]). */
	uint64_t q[5];
	q[0] = (p[3] >> 60) | (p[4] << 4);
	q[1] = (p[4] >> 60) | (p[5] << 4);
	q[2] = (p[5] >> 60) | (p[6] << 4);
	q[3] = (p[6] >> 60) | (p[7] << 4);
	q[4] = p[7] >> 60;

	/* ql = q * L mod 2^320 (5 limbs). */
	uint64_t ql[5] = {0};
	for (int i = 0; i < 5; i++) {
		ed_sc_u128 carry = 0;
		for (int j = 0; j < 4 && i + j < 5; j++) {
			ed_sc_u128 cur = (ed_sc_u128)q[i] * LL[j] + ql[i + j] + carry;
			ql[i + j] = (uint64_t)cur;
			carry = cur >> 64;
		}
		if (i + 4 < 5) ql[i + 4] = (uint64_t)carry;
	}

	/* res = h[0..4] - ql[0..4] in [0, 33*L). */
	uint64_t res[5];
	uint64_t bw = 0;
	for (int i = 0; i < 5; i++) {
		ed_sc_u128 d = (ed_sc_u128)h[i] - ql[i] - bw;
		res[i] = (uint64_t)d;
		bw = (uint64_t)(d >> 127);
	}

	/* q2 = res >> 252 in [0, 33]. */
	uint64_t q2 = (res[3] >> 60) | (res[4] << 4);
	uint64_t q2l[4] = {0};
	ed_sc_u128 c = 0;
	for (int j = 0; j < 4; j++) {
		ed_sc_u128 cur = (ed_sc_u128)q2 * LL[j] + c;
		q2l[j] = (uint64_t)cur;
		c = cur >> 64;
	}
	uint64_t out[4];
	bw = 0;
	for (int i = 0; i < 4; i++) {
		ed_sc_u128 d = (ed_sc_u128)res[i] - q2l[i] - bw;
		out[i] = (uint64_t)d;
		bw = (uint64_t)(d >> 127);
	}
	uint64_t borrow = (uint64_t)((ed_sc_u128)res[4] - c - bw) >> 63;
	if (borrow) {
		ed_sc_u128 s = 0;
		for (int i = 0; i < 4; i++) {
			s = (ed_sc_u128)out[i] + LL[i] + (s >> 64);
			out[i] = (uint64_t)s;
		}
	}
	memcpy(r, out, 32);
	memset(r + 32, 0, 32);
}
#else
static void scalar_reduce(uint8_t r[64]) {
	int64_t x[64];
	for (int i = 0; i < 64; i++) {
		x[i] = (int64_t)r[i];
	}
	memset(r, 0, 64);
	scalar_mod_l(r, x);
}
#endif

/* ==========================================================================
 * Fast x86-64 BMI2+ADX path: 4x64-bit limbs mod 2^256 - 38 (= 2p) + wNAF-5
 * Self-contained inside ed25519_verify.c (zero dependency on hw_crypto_asym
 * so libholywisp.a stays link-clean for every standalone consumer and test).
 * ========================================================================== */
#if defined(__x86_64__) && defined(__linux__) && !defined(HW_ECC_NO_ASM)
#include <cpuid.h>
#include <stdatomic.h>

static _Atomic int g_ed_bmi2_adx = -1;
static _Atomic int g_ed_avx512_ifma = -1;

static int ed_has_bmi2_adx(void) {
	int v = atomic_load_explicit(&g_ed_bmi2_adx, memory_order_relaxed);
	if (v >= 0) return v;
	unsigned a = 0, b = 0, c = 0, d = 0;
	int ok = 0;
	if (__get_cpuid_count(7, 0, &a, &b, &c, &d)) {
		ok = ((b & bit_BMI2) != 0) && ((b & bit_ADX) != 0);
	}
	atomic_store_explicit(&g_ed_bmi2_adx, ok, memory_order_relaxed);
	return ok;
}

static int ed_has_avx512_ifma(void) {
	int v = atomic_load_explicit(&g_ed_avx512_ifma, memory_order_relaxed);
	if (v >= 0) return v;
	int ok = 0;
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (__get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 27))) {
		uint32_t xlo = 0, xhi = 0;
		__asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
		if ((xlo & 0xe6u) == 0xe6u && __get_cpuid_count(7, 0, &a, &b, &c, &d)) {
			const unsigned need = (1u << 16) | (1u << 17) | (1u << 21) | (1u << 31);
			ok = (b & need) == need;
		}
	}
	atomic_store_explicit(&g_ed_avx512_ifma, ok, memory_order_relaxed);
	return ok;
}

extern int hw_ed25519_verify_ifma_core(const uint8_t sig[64], const uint8_t pub[32], const int8_t ws[257],
                                       const int8_t wh[257], int top);

/* Compute wNAF with window width w (w in 2..8) using 64-bit word scanning. */
static inline void compute_wnaf_w(int8_t out[257], const uint8_t s[32], unsigned w) {
	uint64_t words[5];
	memcpy(words, s, 32);
	words[4] = 0;
	memset(out, 0, 257);

	const int half = 1 << (w - 1);
	const int full = 1 << w;
	const uint64_t mask = (uint64_t)(full - 1);
	unsigned i = 0;
	while (i < 256) {
		unsigned wi = i >> 6;
		unsigned bi = i & 63;
		uint64_t cur = words[wi] >> bi;
		if (cur == 0) {
			i = (wi + 1) << 6;
			continue;
		}
		if ((cur & 1ULL) == 0) {
			i += (unsigned)__builtin_ctzll(cur);
			continue;
		}
		uint64_t hi = (bi > 64u - w && wi < 4u) ? (words[wi + 1] << (64u - bi)) : 0;
		int val = (int)((cur | hi) & mask);
		if (val >= half) {
			val -= full;
			unsigned p = i + w;
			if (p <= 256) {
				unsigned pw = p >> 6;
				uint64_t inc = 1ULL << (p & 63);
				while (pw <= 4) {
					uint64_t old = words[pw];
					words[pw] = old + inc;
					if (words[pw] >= old) break;
					inc = 1;
					pw++;
				}
			}
		}
		out[i] = (int8_t)val;
		i += w;
	}
	if (words[4] & 1ULL) out[256] = 1;
}

/* Compute wNAF with window width w=8 (digits in {0, +/-1, +/-3, ..., +/-127}). */
static void compute_wnaf8(int8_t out[257], const uint8_t s[32]) {
	compute_wnaf_w(out, s, 8);
}

typedef uint64_t fe4[4];

static const fe4 FE4_0 = {0, 0, 0, 0};
static const fe4 FE4_1 = {1, 0, 0, 0};
static const fe4 FE4_D = {0x75eb4dca135978a3ULL, 0x00700a4d4141d8abULL, 0x8cc740797779e898ULL, 0x52036cee2b6ffe73ULL};
static const fe4 FE4_D2 = {0xebd69b9426b2f159ULL, 0x00e0149a8283b156ULL, 0x198e80f2eef3d130ULL, 0x2406d9dc56dffce7ULL};
static const fe4 FE4_SQRT_M1 = {0xc4ee1b274a0ea0b0ULL, 0x2f431806ad2fe478ULL, 0x2b4d00993dfbd7a7ULL,
                                0x2b8324804fc1df0bULL};

typedef struct {
	fe4 x, y, z, t;
} pt4_ext;

typedef struct {
	fe4 ypx, ymx, d2xy;
} pt4_duif;

/* Precomputed (1, 3, 5, 7, 9, 11, 13, 15) * B in duif form (y+x, y-x, 2*d*x*y). */
static const pt4_duif B_ODDS[8] = {
    {{0x2fbc93c6f58c3b85ULL, 0xcf932dc6fb8c0e19ULL, 0x270b4898643d42c2ULL, 0x07cf9d3a33d4ba65ULL},
     {0x9d103905d740913eULL, 0xfd399f05d140beb3ULL, 0xa5c18434688f8a09ULL, 0x44fd2f9298f81267ULL},
     {0xabc91205877aaa68ULL, 0x26d9e823ccaac49eULL, 0x5a1b7dcbdd43598cULL, 0x6f117b689f0c65a8ULL}},
    {{0xaf25b0a84cee9730ULL, 0x025a8430e8864b8aULL, 0xc11b50029f016732ULL, 0x7a164e1b9a80f8f4ULL},
     {0x56611fe8a4fcd265ULL, 0x3bd353fde5c1ba7dULL, 0x8131f31a214bd6bdULL, 0x2ab91587555bda62ULL},
     {0x14ae933f0dd0d889ULL, 0x589423221c35da62ULL, 0xd170e5458cf2db4cULL, 0x5a2826af12b9b4c6ULL}},
    {{0xa212bc4408a5bb33ULL, 0x8d5048c3c75eed02ULL, 0xdd1beb0c5abfec44ULL, 0x2945ccf146e206ebULL},
     {0x7f9182c3a447d6baULL, 0xd50014d14b2729b7ULL, 0xe33cf11cb864a087ULL, 0x154a7e73eb1b55f3ULL},
     {0xbcbbdbf1812a8285ULL, 0x270e0807d0bdd1fcULL, 0xb41b670b1bbda72dULL, 0x43aabe696b3bb69aULL}},
    {{0x6b1a5cd0944ea3bfULL, 0x7470353ab39dc0d2ULL, 0x71b2528228542e49ULL, 0x461bea69283c927eULL},
     {0xba6f2c9aaa3221b1ULL, 0x6ca021533bba23a7ULL, 0x9dea764f92192c3aULL, 0x1d6edd5d2e5317e0ULL},
     {0xf1836dc801b8b3a2ULL, 0xb3035f47053ea49aULL, 0x529c41ba5877adf3ULL, 0x7a9fbb1c6a0f90a7ULL}},
    {{0x9b2e678aa6a8632fULL, 0xa6509e6f51bc46c5ULL, 0xceb233c9c686f5b5ULL, 0x34b9ed338add7f59ULL},
     {0xf36e217e039d8064ULL, 0x98a081b6f520419bULL, 0x96cbc608e75eb044ULL, 0x49c05a51fadc9c8fULL},
     {0x06b4e8bf9045af1bULL, 0xe2ff83e8a719d22fULL, 0xaaf6fc2993d4cf16ULL, 0x73c172021b008b06ULL}},
    {{0x2fbf00848a802adeULL, 0xe5d9fecf02302e27ULL, 0x113e847117703406ULL, 0x4275aae2546d8fafULL},
     {0x315f5b0249864348ULL, 0x3ed6b36977088381ULL, 0xa3a075556a8deb95ULL, 0x18ab598029d5c77fULL},
     {0xd82b2cc5fd6089e9ULL, 0x031eb4a13282e4a4ULL, 0x44311199b51a8622ULL, 0x3dc65522b53df948ULL}},
    {{0xbf70c222a2007f6dULL, 0xbf84b39ab5bcdedbULL, 0x537a0e12fb07ba07ULL, 0x234fd7eec346f241ULL},
     {0x506f013b327fbf93ULL, 0xaefcebc99b776f6bULL, 0x9d12b232aaad5968ULL, 0x0267882d176024a7ULL},
     {0x5360a119732ea378ULL, 0x2437e6b1df8dd471ULL, 0xa2ef37f891a7e533ULL, 0x497ba6fdaa097863ULL}},
    {{0x24cecc0313cfeaa0ULL, 0x8648c28d189c246dULL, 0x2dbdbdfac1f2d4d0ULL, 0x61e22917f12de72bULL},
     {0x040bcd86468ccf0bULL, 0xd3829ba42a9910d6ULL, 0x7508300807b25192ULL, 0x43b5cd4218d05ebfULL},
     {0x5d9a762f9bd0b516ULL, 0xeb38af4e373fdeeeULL, 0x032e5a7d93d64270ULL, 0x511d61210ae4d842ULL}},
};

__extension__ typedef unsigned __int128 ed_u128;

static inline void fe4_copy(fe4 r, const fe4 a) {
	memcpy(r, a, sizeof(fe4));
}

/* Addition mod 2^256 - 38 */
static inline void fe4_add(fe4 r, const fe4 a, const fe4 b) {
	ed_u128 s = (ed_u128)a[0] + b[0];
	uint64_t r0 = (uint64_t)s;
	s = (s >> 64) + a[1] + b[1];
	uint64_t r1 = (uint64_t)s;
	s = (s >> 64) + a[2] + b[2];
	uint64_t r2 = (uint64_t)s;
	s = (s >> 64) + a[3] + b[3];
	uint64_t r3 = (uint64_t)s;
	uint64_t c = (uint64_t)(s >> 64);
	s = (ed_u128)r0 + c * 38u;
	r0 = (uint64_t)s;
	s = (s >> 64) + r1;
	r1 = (uint64_t)s;
	s = (s >> 64) + r2;
	r2 = (uint64_t)s;
	s = (s >> 64) + r3;
	r3 = (uint64_t)s;
	r0 += (uint64_t)(s >> 64) * 38u;
	r[0] = r0;
	r[1] = r1;
	r[2] = r2;
	r[3] = r3;
}

/* Subtraction mod 2^256 - 38 */
static inline void fe4_sub(fe4 r, const fe4 a, const fe4 b) {
	ed_u128 d = (ed_u128)a[0] - b[0];
	uint64_t r0 = (uint64_t)d;
	uint64_t bw = (uint64_t)(d >> 127);
	d = (ed_u128)a[1] - b[1] - bw;
	uint64_t r1 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)a[2] - b[2] - bw;
	uint64_t r2 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)a[3] - b[3] - bw;
	uint64_t r3 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)r0 - bw * 38u;
	r0 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)r1 - bw;
	r1 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)r2 - bw;
	r2 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	d = (ed_u128)r3 - bw;
	r3 = (uint64_t)d;
	bw = (uint64_t)(d >> 127);
	r0 -= bw * 38u;
	r[0] = r0;
	r[1] = r1;
	r[2] = r2;
	r[3] = r3;
}

static inline void fe4_neg(fe4 r, const fe4 a) {
	fe4_sub(r, FE4_0, a);
}

static inline void fe4_mul(fe4 r, const fe4 a, const fe4 b) {
	uint64_t r0, r1, r2, r3, h0, h1, h2, h3;
	__asm__ volatile(
	    "movq	0(%[b]), %%rdx\n\t"
	    "mulxq	0(%[a]), %[r0], %[r1]\n\t"
	    "mulxq	8(%[a]), %%rax, %[r2]\n\t"
	    "addq	%%rax, %[r1]\n\t"
	    "mulxq	16(%[a]), %%rax, %[r3]\n\t"
	    "adcq	%%rax, %[r2]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h0]\n\t"
	    "adcq	%%rax, %[r3]\n\t"
	    "adcq	$0, %[h0]\n\t"

	    "movq	8(%[b]), %%rdx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	0(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r1]\n\t"
	    "adoxq	%%r15, %[r2]\n\t"
	    "mulxq	8(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r2]\n\t"
	    "adoxq	%%r15, %[r3]\n\t"
	    "mulxq	16(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "adoxq	%%r15, %[h0]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h1]\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h1]\n\t"
	    "adcxq	%%rax, %[h1]\n\t"

	    "movq	16(%[b]), %%rdx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	0(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r2]\n\t"
	    "adoxq	%%r15, %[r3]\n\t"
	    "mulxq	8(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "adoxq	%%r15, %[h0]\n\t"
	    "mulxq	16(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "adoxq	%%r15, %[h1]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h2]\n\t"
	    "adcxq	%%rax, %[h1]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h2]\n\t"
	    "adcxq	%%rax, %[h2]\n\t"

	    "movq	24(%[b]), %%rdx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	0(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "adoxq	%%r15, %[h0]\n\t"
	    "mulxq	8(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "adoxq	%%r15, %[h1]\n\t"
	    "mulxq	16(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[h1]\n\t"
	    "adoxq	%%r15, %[h2]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h3]\n\t"
	    "adcxq	%%rax, %[h2]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h3]\n\t"
	    "adcxq	%%rax, %[h3]\n\t"

	    "movl	$38, %%edx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	%[h0], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r0]\n\t"
	    "adoxq	%%r15, %[r1]\n\t"
	    "mulxq	%[h1], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r1]\n\t"
	    "adoxq	%%r15, %[r2]\n\t"
	    "mulxq	%[h2], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r2]\n\t"
	    "adoxq	%%r15, %[r3]\n\t"
	    "mulxq	%[h3], %%rax, %[h0]\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h0]\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "imulq	$38, %[h0], %[h0]\n\t"
	    "addq	%[h0], %[r0]\n\t"
	    "adcq	$0, %[r1]\n\t"
	    "adcq	$0, %[r2]\n\t"
	    "adcq	$0, %[r3]\n\t"
	    "cmovcq	%%rdx, %%rax\n\t"
	    "addq	%%rax, %[r0]\n\t"
	    : [r0] "=&r"(r0), [r1] "=&r"(r1), [r2] "=&r"(r2), [r3] "=&r"(r3), [h0] "=&r"(h0), [h1] "=&r"(h1),
	      [h2] "=&r"(h2), [h3] "=&r"(h3)
	    : [a] "r"(a), [b] "r"(b)
	    : "rax", "rdx", "r15", "cc", "memory");
	r[0] = r0;
	r[1] = r1;
	r[2] = r2;
	r[3] = r3;
}

static inline void fe4_sqr(fe4 r, const fe4 a) {
	uint64_t r0, r1, r2, r3, h0, h1, h2, h3;
	__asm__ volatile(
	    /* Off-diagonal: a0*a1, a0*a2, a0*a3 */
	    "movq	0(%[a]), %%rdx\n\t"
	    "mulxq	8(%[a]), %[r1], %[r2]\n\t"
	    "mulxq	16(%[a]), %%rax, %[r3]\n\t"
	    "addq	%%rax, %[r2]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h0]\n\t"
	    "adcq	%%rax, %[r3]\n\t"
	    "adcq	$0, %[h0]\n\t"

	    /* a1*a2, a1*a3 */
	    "movq	8(%[a]), %%rdx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	16(%[a]), %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "adoxq	%%r15, %[h0]\n\t"
	    "mulxq	24(%[a]), %%rax, %[h1]\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h1]\n\t"
	    "adcxq	%%rax, %[h1]\n\t"

	    /* a2*a3 */
	    "movq	16(%[a]), %%rdx\n\t"
	    "mulxq	24(%[a]), %%rax, %[h2]\n\t"
	    "addq	%%rax, %[h1]\n\t"
	    "adcq	$0, %[h2]\n\t"

	    /* Double off-diagonals -> r1..h3 */
	    "xorq	%[h3], %[h3]\n\t"
	    "addq	%[r1], %[r1]\n\t"
	    "adcq	%[r2], %[r2]\n\t"
	    "adcq	%[r3], %[r3]\n\t"
	    "adcq	%[h0], %[h0]\n\t"
	    "adcq	%[h1], %[h1]\n\t"
	    "adcq	%[h2], %[h2]\n\t"
	    "adcq	$0, %[h3]\n\t"

	    /* Add diagonal squares: a0^2, a1^2, a2^2, a3^2 */
	    "movq	0(%[a]), %%rdx\n\t"
	    "mulxq	%%rdx, %[r0], %%rax\n\t"
	    "addq	%%rax, %[r1]\n\t"
	    "movq	8(%[a]), %%rdx\n\t"
	    "mulxq	%%rdx, %%rax, %%r15\n\t"
	    "adcq	%%rax, %[r2]\n\t"
	    "adcq	%%r15, %[r3]\n\t"
	    "movq	16(%[a]), %%rdx\n\t"
	    "mulxq	%%rdx, %%rax, %%r15\n\t"
	    "adcq	%%rax, %[h0]\n\t"
	    "adcq	%%r15, %[h1]\n\t"
	    "movq	24(%[a]), %%rdx\n\t"
	    "mulxq	%%rdx, %%rax, %%r15\n\t"
	    "adcq	%%rax, %[h2]\n\t"
	    "adcq	%%r15, %[h3]\n\t"

	    /* Reduce mod 2^256 - 38 */
	    "movl	$38, %%edx\n\t"
	    "xorl	%%eax, %%eax\n\t"
	    "mulxq	%[h0], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r0]\n\t"
	    "adoxq	%%r15, %[r1]\n\t"
	    "mulxq	%[h1], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r1]\n\t"
	    "adoxq	%%r15, %[r2]\n\t"
	    "mulxq	%[h2], %%rax, %%r15\n\t"
	    "adcxq	%%rax, %[r2]\n\t"
	    "adoxq	%%r15, %[r3]\n\t"
	    "mulxq	%[h3], %%rax, %[h0]\n\t"
	    "adcxq	%%rax, %[r3]\n\t"
	    "movl	$0, %%eax\n\t"
	    "adoxq	%%rax, %[h0]\n\t"
	    "adcxq	%%rax, %[h0]\n\t"
	    "imulq	$38, %[h0], %[h0]\n\t"
	    "addq	%[h0], %[r0]\n\t"
	    "adcq	$0, %[r1]\n\t"
	    "adcq	$0, %[r2]\n\t"
	    "adcq	$0, %[r3]\n\t"
	    "cmovcq	%%rdx, %%rax\n\t"
	    "addq	%%rax, %[r0]\n\t"
	    : [r0] "=&r"(r0), [r1] "=&r"(r1), [r2] "=&r"(r2), [r3] "=&r"(r3), [h0] "=&r"(h0), [h1] "=&r"(h1),
	      [h2] "=&r"(h2), [h3] "=&r"(h3)
	    : [a] "r"(a)
	    : "rax", "rdx", "r15", "cc", "memory");
	r[0] = r0;
	r[1] = r1;
	r[2] = r2;
	r[3] = r3;
}

static void fe4_canon(uint8_t out[32], const fe4 a) {
	uint64_t r0 = a[0], r1 = a[1], r2 = a[2], r3 = a[3];
	uint64_t b = r3 >> 63;
	r3 &= 0x7fffffffffffffffULL;
	ed_u128 s = (ed_u128)r0 + b * 19u;
	r0 = (uint64_t)s;
	s = (s >> 64) + r1;
	r1 = (uint64_t)s;
	s = (s >> 64) + r2;
	r2 = (uint64_t)s;
	s = (s >> 64) + r3;
	r3 = (uint64_t)s;

	/* Subtract p if r >= p by testing (r + 19) >= 2^255 */
	s = (ed_u128)r0 + 19u;
	uint64_t t0 = (uint64_t)s;
	s = (s >> 64) + r1;
	uint64_t t1 = (uint64_t)s;
	s = (s >> 64) + r2;
	uint64_t t2 = (uint64_t)s;
	s = (s >> 64) + r3;
	uint64_t t3 = (uint64_t)s;
	if (t3 >> 63) {
		r0 = t0;
		r1 = t1;
		r2 = t2;
		r3 = t3 & 0x7fffffffffffffffULL;
	}
	memcpy(out + 0, &r0, 8);
	memcpy(out + 8, &r1, 8);
	memcpy(out + 16, &r2, 8);
	memcpy(out + 24, &r3, 8);
}

static int fe4_neq(const fe4 a, const fe4 b) {
	uint8_t ca[32], cb[32];
	fe4_canon(ca, a);
	fe4_canon(cb, b);
	return memcmp(ca, cb, 32) != 0;
}

static uint8_t fe4_par(const fe4 a) {
	uint8_t c[32];
	fe4_canon(c, a);
	return c[0] & 1u;
}

static void fe4_sqn(fe4 r, const fe4 a, int n) {
	fe4_sqr(r, a);
	for (int i = 1; i < n; i++) fe4_sqr(r, r);
}

/* Addition-chain inversion a^(p-2) mod p (254S + 11M). */
static void fe4_inv(fe4 r, const fe4 z) {
	fe4 z2, z9, z11, z2_5_0, z2_10_0, z2_20_0, z2_50_0, z2_100_0, t;
	fe4_sqr(z2, z);
	fe4_sqn(t, z2, 2);
	fe4_mul(z9, t, z);
	fe4_mul(z11, z9, z2);
	fe4_sqr(t, z11);
	fe4_mul(z2_5_0, t, z9);
	fe4_sqn(t, z2_5_0, 5);
	fe4_mul(z2_10_0, t, z2_5_0);
	fe4_sqn(t, z2_10_0, 10);
	fe4_mul(z2_20_0, t, z2_10_0);
	fe4_sqn(t, z2_20_0, 20);
	fe4_mul(t, t, z2_20_0);
	fe4_sqn(t, t, 10);
	fe4_mul(z2_50_0, t, z2_10_0);
	fe4_sqn(t, z2_50_0, 50);
	fe4_mul(z2_100_0, t, z2_50_0);
	fe4_sqn(t, z2_100_0, 100);
	fe4_mul(t, t, z2_100_0);
	fe4_sqn(t, t, 50);
	fe4_mul(t, t, z2_50_0);
	fe4_sqn(t, t, 5);
	fe4_mul(r, t, z11);
}

/* Addition-chain a^((p-5)/8) mod p (251S + 10M). */
static void fe4_pow2523(fe4 r, const fe4 z) {
	fe4 z2, z9, z11, z2_5_0, z2_10_0, z2_20_0, z2_50_0, z2_100_0, t;
	fe4_sqr(z2, z);
	fe4_sqn(t, z2, 2);
	fe4_mul(z9, t, z);
	fe4_mul(z11, z9, z2);
	fe4_sqr(t, z11);
	fe4_mul(z2_5_0, t, z9);
	fe4_sqn(t, z2_5_0, 5);
	fe4_mul(z2_10_0, t, z2_5_0);
	fe4_sqn(t, z2_10_0, 10);
	fe4_mul(z2_20_0, t, z2_10_0);
	fe4_sqn(t, z2_20_0, 20);
	fe4_mul(t, t, z2_20_0);
	fe4_sqn(t, t, 10);
	fe4_mul(z2_50_0, t, z2_10_0);
	fe4_sqn(t, z2_50_0, 50);
	fe4_mul(z2_100_0, t, z2_50_0);
	fe4_sqn(t, z2_100_0, 100);
	fe4_mul(t, t, z2_100_0);
	fe4_sqn(t, t, 50);
	fe4_mul(t, t, z2_50_0);
	fe4_sqn(t, t, 2);
	fe4_mul(r, t, z);
}

static void pt4_dbl(pt4_ext *p) {
	fe4 a, b, c, d, e, f, g, h, t;
	fe4_sqr(a, p->x);
	fe4_sqr(b, p->y);
	fe4_sqr(c, p->z);
	fe4_add(c, c, c);
	fe4_neg(d, a);
	fe4_add(t, p->x, p->y);
	fe4_sqr(e, t);
	fe4_sub(e, e, a);
	fe4_sub(e, e, b);
	fe4_add(g, d, b);
	fe4_sub(f, g, c);
	fe4_sub(h, d, b);
	fe4_mul(p->x, e, f);
	fe4_mul(p->y, g, h);
	fe4_mul(p->t, e, h);
	fe4_mul(p->z, f, g);
}

/* Extended + extended addition (8M). */
static void pt4_add_ext(pt4_ext *r, const pt4_ext *p, const pt4_ext *q) {
	fe4 a, b, c, d, e, f, g, h, t1, t2;
	fe4_sub(t1, p->y, p->x);
	fe4_sub(t2, q->y, q->x);
	fe4_mul(a, t1, t2);
	fe4_add(t1, p->y, p->x);
	fe4_add(t2, q->y, q->x);
	fe4_mul(b, t1, t2);
	fe4_mul(t1, p->t, q->t);
	fe4_mul(c, t1, FE4_D2);
	fe4_mul(d, p->z, q->z);
	fe4_add(d, d, d);
	fe4_sub(e, b, a);
	fe4_sub(f, d, c);
	fe4_add(g, d, c);
	fe4_add(h, b, a);
	fe4_mul(r->x, e, f);
	fe4_mul(r->y, g, h);
	fe4_mul(r->z, f, g);
	fe4_mul(r->t, e, h);
}

/* Extended + affine-duif mixed addition/subtraction (7M, zero Z2 multiply). */
static void pt4_madd_duif(pt4_ext *p, const pt4_duif *q, int neg) {
	fe4 a, b, c, d, e, f, g, h, t1, t2;
	fe4_sub(t1, p->y, p->x);
	fe4_add(t2, p->y, p->x);
	if (neg) {
		fe4_mul(a, t1, q->ypx);
		fe4_mul(b, t2, q->ymx);
		fe4_mul(c, p->t, q->d2xy);
		fe4_neg(c, c);
	} else {
		fe4_mul(a, t1, q->ymx);
		fe4_mul(b, t2, q->ypx);
		fe4_mul(c, p->t, q->d2xy);
	}
	fe4_add(d, p->z, p->z);
	fe4_sub(e, b, a);
	fe4_sub(f, d, c);
	fe4_add(g, d, c);
	fe4_add(h, b, a);
	fe4_mul(p->x, e, f);
	fe4_mul(p->y, g, h);
	fe4_mul(p->z, f, g);
	fe4_mul(p->t, e, h);
}

/* Cached projective odd-multiple addition/subtraction (8M, Z2 != 1). */
typedef struct {
	fe4 ypx, ymx, z2, d2t;
} pt4_cached;

static void pt4_to_cached(pt4_cached *c, const pt4_ext *p) {
	fe4_add(c->ypx, p->y, p->x);
	fe4_sub(c->ymx, p->y, p->x);
	fe4_add(c->z2, p->z, p->z);
	fe4_mul(c->d2t, p->t, FE4_D2);
}

static void pt4_add_cached(pt4_ext *p, const pt4_cached *q, int neg) {
	fe4 a, b, c, d, e, f, g, h, t1, t2;
	fe4_sub(t1, p->y, p->x);
	fe4_add(t2, p->y, p->x);
	if (neg) {
		fe4_mul(a, t1, q->ypx);
		fe4_mul(b, t2, q->ymx);
		fe4_mul(c, p->t, q->d2t);
		fe4_neg(c, c);
	} else {
		fe4_mul(a, t1, q->ymx);
		fe4_mul(b, t2, q->ypx);
		fe4_mul(c, p->t, q->d2t);
	}
	fe4_mul(d, p->z, q->z2);
	fe4_sub(e, b, a);
	fe4_sub(f, d, c);
	fe4_add(g, d, c);
	fe4_add(h, b, a);
	fe4_mul(p->x, e, f);
	fe4_mul(p->y, g, h);
	fe4_mul(p->z, f, g);
	fe4_mul(p->t, e, h);
}

static int pt4_unpackneg(pt4_ext *r, const uint8_t p[32]) {
	uint8_t y_bytes[32];
	memcpy(y_bytes, p, 32);
	y_bytes[31] &= 0x7fu;
	if (!le32_lt(y_bytes, ED_P)) return -1;

	memcpy(r->y, y_bytes, 32);
	fe4_copy(r->z, FE4_1);

	fe4 num, den, den2, den4, den6, t, chk;
	fe4_sqr(num, r->y);
	fe4_mul(den, num, FE4_D);
	fe4_sub(num, num, r->z);
	fe4_add(den, r->z, den);

	fe4_sqr(den2, den);
	fe4_sqr(den4, den2);
	fe4_mul(den6, den4, den2);
	fe4_mul(t, den6, num);
	fe4_mul(t, t, den);

	fe4_pow2523(t, t);
	fe4_mul(t, t, num);
	fe4_mul(t, t, den);
	fe4_mul(t, t, den);
	fe4_mul(r->x, t, den);

	fe4_sqr(chk, r->x);
	fe4_mul(chk, chk, den);
	if (fe4_neq(chk, num)) fe4_mul(r->x, r->x, FE4_SQRT_M1);

	fe4_sqr(chk, r->x);
	fe4_mul(chk, chk, den);
	if (fe4_neq(chk, num)) return -1;

	if (fe4_par(r->x) == (p[31] >> 7)) fe4_neg(r->x, r->x);

	fe4_mul(r->t, r->x, r->y);
	return 0;
}

/* Compute wNAF with window width w=5 (digits in {0, +/-1, +/-3, ..., +/-15}). */
static void compute_wnaf5(int8_t out[257], const uint8_t s[32]) {
	compute_wnaf_w(out, s, 5);
}

static int ed25519_verify_bmi2(const uint8_t sig[HW_ED25519_SIG_LEN], const uint8_t *msg, size_t msg_len,
                               const uint8_t pub[HW_ED25519_PUB_LEN]) {
	if (!le32_lt(sig + 32, ED_L)) return -1;

	pt4_ext neg_a;
	if (pt4_unpackneg(&neg_a, pub) != 0) return -1;

	uint8_t h[HW_SHA512_LEN];
	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	hw_sha512_update(&ctx, sig, 32);
	hw_sha512_update(&ctx, pub, 32);
	if (msg_len > 0) hw_sha512_update(&ctx, msg, msg_len);
	hw_sha512_final(&ctx, h);
	scalar_reduce(h);

	/* Precompute odd multiples (1, 3, 5, 7, 9, 11, 13, 15) * (-A) in cached form. */
	pt4_cached a_odds[8];
	pt4_ext a2, cur;
	cur = neg_a;
	a2 = neg_a;
	pt4_dbl(&a2);
	pt4_to_cached(&a_odds[0], &cur);
	for (int k = 1; k < 8; k++) {
		pt4_ext nxt;
		pt4_add_ext(&nxt, &cur, &a2);
		cur = nxt;
		pt4_to_cached(&a_odds[k], &cur);
	}

	int8_t ws[257], wh[257];
	compute_wnaf5(ws, sig + 32);
	compute_wnaf5(wh, h);

	int top = 256;
	while (top >= 0 && ws[top] == 0 && wh[top] == 0) top--;

	pt4_ext r;
	fe4_copy(r.x, FE4_0);
	fe4_copy(r.y, FE4_1);
	fe4_copy(r.z, FE4_1);
	fe4_copy(r.t, FE4_0);

	for (int i = top; i >= 0; i--) {
		if (i < top) pt4_dbl(&r);
		if (ws[i] != 0) {
			int d = ws[i];
			int neg = d < 0;
			int idx = ((neg ? -d : d) - 1) >> 1;
			pt4_madd_duif(&r, &B_ODDS[idx], neg);
		}
		if (wh[i] != 0) {
			int d = wh[i];
			int neg = d < 0;
			int idx = ((neg ? -d : d) - 1) >> 1;
			pt4_add_cached(&r, &a_odds[idx], neg);
		}
	}

	fe4 zi, tx, ty;
	fe4_inv(zi, r.z);
	fe4_mul(tx, r.x, zi);
	fe4_mul(ty, r.y, zi);
	uint8_t out[32];
	fe4_canon(out, ty);
	out[31] ^= (uint8_t)(fe4_par(tx) << 7);

	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) diff |= out[i] ^ sig[i];
	return diff == 0 ? 0 : -1;
}
#elif defined(__aarch64__) && !defined(HW_ECC_NO_ASM)
extern int hw_ed25519_verify_core_arm64(const uint8_t sig[64], const uint8_t pub[32], const int8_t ws[257],
                                        const int8_t wh[257], int top);

static void compute_wnaf5_arm64(int8_t out[257], const uint8_t s[32]) {
	uint8_t bits[257];
	memset(bits, 0, sizeof(bits));
	for (int i = 0; i < 256; i++) bits[i] = (uint8_t)((s[i >> 3] >> (i & 7)) & 1);
	memset(out, 0, 257);
	for (int i = 0; i < 256;) {
		if (bits[i] == 0) {
			i++;
			continue;
		}
		int val = 0;
		for (int j = 0; j < 5 && (i + j) <= 256; j++) val |= (int)bits[i + j] << j;
		if (val >= 16) {
			val -= 32;
			int p = i + 5;
			while (p <= 256 && bits[p] == 1) {
				bits[p] = 0;
				p++;
			}
			if (p <= 256) bits[p] = 1;
		}
		out[i] = (int8_t)val;
		i += 5;
	}
	if (bits[256]) out[256] = 1;
}
#endif

/* ==========================================================================
 * Portable C11 fallback: 16 signed 64-bit limbs in radix 2^16 (no __int128)
 * ========================================================================== */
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

static void fe_copy(fe o, const fe a) {
	for (int i = 0; i < 16; i++) o[i] = a[i];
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
	for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void fe_sub(fe o, const fe a, const fe b) {
	for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void fe_mul(fe o, const fe a, const fe b) {
	int64_t t[31] = {0};
	for (int i = 0; i < 16; i++) {
		for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
	}
	for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
	for (int i = 0; i < 16; i++) o[i] = t[i];
	fe_car25519(o);
	fe_car25519(o);
}

static void fe_sq(fe o, const fe a) {
	int64_t t[31] = {0};
	for (int i = 0; i < 16; i++) {
		int64_t ai = a[i];
		t[i + i] += ai * ai;
		int64_t ai2 = ai + ai;
		for (int j = i + 1; j < 16; j++) t[i + j] += ai2 * a[j];
	}
	for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
	for (int i = 0; i < 16; i++) o[i] = t[i];
	fe_car25519(o);
	fe_car25519(o);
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
	for (int i = 0; i < 16; i++) o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
	o[15] &= 0x7fff;
}

static int fe_neq(const fe a, const fe b) {
	uint8_t c[32], d[32];
	fe_pack(c, a);
	fe_pack(d, b);
	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) diff |= c[i] ^ d[i];
	return diff != 0;
}

static uint8_t fe_par(const fe a) {
	uint8_t d[32];
	fe_pack(d, a);
	return d[0] & 1;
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

static void pt_dbl(fe p[4]) {
	fe a, b, c, d, e, f, g, h, t;
	fe_sq(a, p[0]);
	fe_sq(b, p[1]);
	fe_sq(c, p[2]);
	fe_add(c, c, c);
	fe_sub(d, GF0, a);
	fe_add(t, p[0], p[1]);
	fe_sq(e, t);
	fe_sub(e, e, a);
	fe_sub(e, e, b);
	fe_add(g, d, b);
	fe_sub(f, g, c);
	fe_sub(h, d, b);
	fe_mul(p[0], e, f);
	fe_mul(p[1], g, h);
	fe_mul(p[3], e, h);
	fe_mul(p[2], f, g);
}

static void pt_double_scalarmult(fe r[4], const uint8_t s1[32], const uint8_t s2[32], fe q[4]) {
	fe b[4], bq[4];
	fe_copy(b[0], FE_X);
	fe_copy(b[1], FE_Y);
	fe_copy(b[2], GF1);
	fe_mul(b[3], FE_X, FE_Y);

	for (int i = 0; i < 4; i++) fe_copy(bq[i], b[i]);
	pt_add(bq, q);

	fe_copy(r[0], GF0);
	fe_copy(r[1], GF1);
	fe_copy(r[2], GF1);
	fe_copy(r[3], GF0);

	int started = 0;
	for (int i = 255; i >= 0; i--) {
		int bit1 = (s1[i >> 3] >> (i & 7)) & 1;
		int bit2 = (s2[i >> 3] >> (i & 7)) & 1;
		int idx = bit1 | (bit2 << 1);
		if (started) {
			pt_dbl(r);
		} else if (idx == 0) {
			continue;
		} else {
			started = 1;
			if (idx == 1) {
				for (int j = 0; j < 4; j++) fe_copy(r[j], b[j]);
			} else if (idx == 2) {
				for (int j = 0; j < 4; j++) fe_copy(r[j], q[j]);
			} else {
				for (int j = 0; j < 4; j++) fe_copy(r[j], bq[j]);
			}
			continue;
		}
		if (idx == 1) {
			pt_add(r, b);
		} else if (idx == 2) {
			pt_add(r, q);
		} else if (idx == 3) {
			pt_add(r, bq);
		}
	}
}

static void pt_pack(uint8_t r[32], fe p[4]) {
	fe tx, ty, zi;
	fe_inv(zi, p[2]);
	fe_mul(tx, p[0], zi);
	fe_mul(ty, p[1], zi);
	fe_pack(r, ty);
	r[31] ^= (uint8_t)(fe_par(tx) << 7);
}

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

int hw_ed25519_verify(const uint8_t sig[HW_ED25519_SIG_LEN], const uint8_t *msg, size_t msg_len,
                      const uint8_t pub[HW_ED25519_PUB_LEN]) {
	if (!sig || !pub) return -1;
	if (msg_len > 0 && !msg) return -1;

#if defined(__x86_64__) && defined(__linux__) && !defined(HW_ECC_NO_ASM)
	if (ed_has_avx512_ifma()) {
		if (!le32_lt(sig + 32, ED_L)) return -1;
		uint8_t ya[32], yr[32];
		memcpy(ya, pub, 32);
		ya[31] &= 0x7fu;
		memcpy(yr, sig, 32);
		yr[31] &= 0x7fu;
		if (!le32_lt(ya, ED_P) || !le32_lt(yr, ED_P)) return -1;

		uint8_t h[HW_SHA512_LEN];
		hw_sha512_ctx ctx;
		hw_sha512_init(&ctx);
		hw_sha512_update(&ctx, sig, 32);
		hw_sha512_update(&ctx, pub, 32);
		if (msg_len > 0) hw_sha512_update(&ctx, msg, msg_len);
		hw_sha512_final(&ctx, h);
		scalar_reduce(h);

		int8_t ws[257], wh[257];
		compute_wnaf8(ws, sig + 32);
		compute_wnaf5(wh, h);
		int top = 256;
		while (top >= 0 && ws[top] == 0 && wh[top] == 0) top--;
		return hw_ed25519_verify_ifma_core(sig, pub, ws, wh, top);
	}
	if (ed_has_bmi2_adx()) return ed25519_verify_bmi2(sig, msg, msg_len, pub);
#elif defined(__aarch64__) && !defined(HW_ECC_NO_ASM)
	{
		if (!le32_lt(sig + 32, ED_L)) return -1;
		uint8_t ya[32], yr[32];
		memcpy(ya, pub, 32);
		ya[31] &= 0x7fu;
		memcpy(yr, sig, 32);
		yr[31] &= 0x7fu;
		if (!le32_lt(ya, ED_P) || !le32_lt(yr, ED_P)) return -1;

		uint8_t h[HW_SHA512_LEN];
		hw_sha512_ctx ctx;
		hw_sha512_init(&ctx);
		hw_sha512_update(&ctx, sig, 32);
		hw_sha512_update(&ctx, pub, 32);
		if (msg_len > 0) hw_sha512_update(&ctx, msg, msg_len);
		hw_sha512_final(&ctx, h);
		scalar_reduce(h);

		int8_t ws[257], wh[257];
		compute_wnaf5_arm64(ws, sig + 32);
		compute_wnaf5_arm64(wh, h);
		int top = 256;
		while (top >= 0 && ws[top] == 0 && wh[top] == 0) top--;
		return hw_ed25519_verify_core_arm64(sig, pub, ws, wh, top);
	}
#endif

	if (!le32_lt(sig + 32, ED_L)) return -1;

	fe q[4];
	if (pt_unpackneg(q, pub) != 0) return -1;

	uint8_t h[HW_SHA512_LEN];
	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	hw_sha512_update(&ctx, sig, 32);
	hw_sha512_update(&ctx, pub, 32);
	if (msg_len > 0) hw_sha512_update(&ctx, msg, msg_len);
	hw_sha512_final(&ctx, h);
	scalar_reduce(h);

	fe p[4];
	pt_double_scalarmult(p, sig + 32, h, q);

	uint8_t t[32];
	pt_pack(t, p);

	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) diff |= t[i] ^ sig[i];
	return diff == 0 ? 0 : -1;
}
