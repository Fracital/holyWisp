/*
 * src/common/asm/mlkem768_arm64.S - constant-time AArch64 NEON NTT and inverse NTT
 * kernels for FIPS 203 ML-KEM-768 (q = 3329, qinv = -3327 mod 2^16).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses baseline ARMv8-A NEON (ASIMD) instructions only.
 *
 * C declarations:
 *   void hw_mlkem768_ntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
 *   void hw_mlkem768_invntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
 *
 * Platform invariant:
 *   x18/w18 is never touched (reserved on Darwin). Stack pointer stays 16-byte aligned.
 *   Only caller-saved vector registers (v0..v7, v16..v31) are used; v8..v15 are untouched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8.2-a+sha3

/* Load shared arithmetic constants into v27..v31.
 *   v31.8h = 3329  (q)
 *   v30.8h = -3327 (qinv)
 *   v29.8h = 20159 (barrett v)
 *   v28.8h = 1441  (invntt scale f)
 *   v27.8h = 1441 * (-3327) mod 2^16 (invntt scale f_twisted)
 */
.macro LOAD_MLKEM_CONSTS
	movz	w16, #3329
	dup	v31.8h, w16
	movn	w16, #3326			/* ~3326 = -3327 */
	dup	v30.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	movz	w16, #1441
	dup	v28.8h, w16
	mul	v27.8h, v28.8h, v30.8h
.endm

/* Minimal constants for forward NTT (q and qinv only). */
.macro LOAD_MLKEM_NTT_CONSTS
	movz	w16, #3329
	dup	v31.8h, w16
	movn	w16, #3326			/* ~3326 = -3327 */
	dup	v30.8h, w16
.endm

/* Exact Montgomery multiply using 16-bit sqdmulh: out.8h = fqmul(a.8h, b.8h).
 * Requires bt.8h = b.8h * (-3327) mod 2^16 (precomputed once per zeta/scalar).
 * Bit-identical to C montgomery_reduce((int32_t)a * b) when |b| < 32768. */
.macro FQMUL_NEON out, a, b, bt, t0, t1
	sqdmulh	\t0\().8h, \a\().8h, \b\().8h
	mul	\t1\().8h, \a\().8h, \bt\().8h
	sqdmulh	\t1\().8h, \t1\().8h, v31.8h
	shsub	\out\().8h, \t0\().8h, \t1\().8h
.endm

/* 2-way interleaved Montgomery multiply for dual-pipe ASIMD ILP. */
.macro FQMUL2_NEON o0, a0, b0, bt0, o1, a1, b1, bt1, t0, t1, t2, t3
	sqdmulh	\t0\().8h, \a0\().8h, \b0\().8h
	sqdmulh	\t2\().8h, \a1\().8h, \b1\().8h
	mul	\t1\().8h, \a0\().8h, \bt0\().8h
	mul	\t3\().8h, \a1\().8h, \bt1\().8h
	sqdmulh	\t1\().8h, \t1\().8h, v31.8h
	sqdmulh	\t3\().8h, \t3\().8h, v31.8h
	shsub	\o0\().8h, \t0\().8h, \t1\().8h
	shsub	\o1\().8h, \t2\().8h, \t3\().8h
.endm

/* Exact Barrett reduce: a.8h = barrett_reduce(a.8h).
 * Output is strictly in [-1664, 1664], bit-identical across all 65536 int16_t values. */
.macro BARRETT_NEON a, t0
	sqdmulh	\t0\().8h, \a\().8h, v29.8h
	srshr	\t0\().8h, \t0\().8h, #11
	mls	\a\().8h, \t0\().8h, v31.8h
.endm

/* 2-way interleaved Barrett reduce. */
.macro BARRETT2_NEON a0, a1, t0, t1
	sqdmulh	\t0\().8h, \a0\().8h, v29.8h
	sqdmulh	\t1\().8h, \a1\().8h, v29.8h
	srshr	\t0\().8h, \t0\().8h, #11
	srshr	\t1\().8h, \t1\().8h, #11
	mls	\a0\().8h, \t0\().8h, v31.8h
	mls	\a1\().8h, \t1\().8h, v31.8h
.endm

/* Cooley-Tukey butterfly: (a, b) <- (a + fqmul(b, z), a - fqmul(b, z)). */
.macro CT_BFLY_NEON a, b, z, zt, t0, t1, t2
	FQMUL_NEON \t2, \b, \z, \zt, \t0, \t1
	sub	\b\().8h, \a\().8h, \t2\().8h
	add	\a\().8h, \a\().8h, \t2\().8h
.endm

/* 2-way interleaved Cooley-Tukey butterflies. */
.macro CT_BFLY2_NEON a0, b0, z0, zt0, a1, b1, z1, zt1, t0, t1, t2, t3, o0, o1
	FQMUL2_NEON \o0, \b0, \z0, \zt0, \o1, \b1, \z1, \zt1, \t0, \t1, \t2, \t3
	sub	\b0\().8h, \a0\().8h, \o0\().8h
	add	\a0\().8h, \a0\().8h, \o0\().8h
	sub	\b1\().8h, \a1\().8h, \o1\().8h
	add	\a1\().8h, \a1\().8h, \o1\().8h
.endm

/* Gentleman-Sande butterfly: (a, b) <- (barrett(a + b), fqmul(b - a, z)). */
.macro GS_BFLY_NEON a, b, z, zt, t0, t1, t2
	sub	\t2\().8h, \b\().8h, \a\().8h
	add	\a\().8h, \a\().8h, \b\().8h
	BARRETT_NEON \a, \t0
	FQMUL_NEON \b, \t2, \z, \zt, \t0, \t1
.endm

/* 2-way interleaved Gentleman-Sande butterflies. */
.macro GS_BFLY2_NEON a0, b0, z0, zt0, a1, b1, z1, zt1, t0, t1, t2, t3, d0, d1
	sub	\d0\().8h, \b0\().8h, \a0\().8h
	sub	\d1\().8h, \b1\().8h, \a1\().8h
	add	\a0\().8h, \a0\().8h, \b0\().8h
	add	\a1\().8h, \a1\().8h, \b1\().8h
	sqdmulh	\t0\().8h, \a0\().8h, v29.8h
	sqdmulh	\t1\().8h, \a1\().8h, v29.8h
	sqdmulh	\t2\().8h, \d0\().8h, \z0\().8h
	sqdmulh	\t3\().8h, \d1\().8h, \z1\().8h
	srshr	\t0\().8h, \t0\().8h, #11
	srshr	\t1\().8h, \t1\().8h, #11
	mls	\a0\().8h, \t0\().8h, v31.8h
	mls	\a1\().8h, \t1\().8h, v31.8h
	mul	\t0\().8h, \d0\().8h, \zt0\().8h
	mul	\t1\().8h, \d1\().8h, \zt1\().8h
	sqdmulh	\t0\().8h, \t0\().8h, v31.8h
	sqdmulh	\t1\().8h, \t1\().8h, v31.8h
	shsub	\b0\().8h, \t2\().8h, \t0\().8h
	shsub	\b1\().8h, \t3\().8h, \t1\().8h
.endm

/*
 * void hw_mlkem768_ntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
 *   x0 = r, x1 = zetas
 */
FUNC_START SYM(hw_mlkem768_ntt_arm64_asm), 4
	LOAD_MLKEM_NTT_CONSTS

	/* Layer 1: len = 128, k = 1 (interleaved 2x per iter, 8 iters) */
	add	x3, x1, #2
	ld1r	{v4.8h}, [x3]
	mul	v5.8h, v4.8h, v30.8h
	mov	x2, #0
LSYM(ntt_l1):
	add	x3, x0, x2
	ldp	q0, q2, [x3]
	ldp	q1, q3, [x3, #256]
	CT_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x3]
	stp	q1, q3, [x3, #256]
	add	x2, x2, #32
	cmp	x2, #256
	b.lo	LSYM(ntt_l1)

	/* Layer 2: len = 64, k = 2, 3 (ldp 2x unrolled, 4 iters total!) */
	add	x3, x1, #4
	ld1r	{v4.8h}, [x3], #2
	ld1r	{v5.8h}, [x3]
	mul	v6.8h, v4.8h, v30.8h
	mul	v7.8h, v5.8h, v30.8h
	mov	x2, #0
LSYM(ntt_l2):
	add	x3, x0, x2
	ldp	q0, q2, [x3]
	ldp	q1, q3, [x3, #128]
	ldp	q22, q24, [x3, #256]
	ldp	q23, q25, [x3, #384]
	CT_BFLY2_NEON v0, v1, v4, v6, v2, v3, v4, v6, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x3]
	stp	q1, q3, [x3, #128]
	CT_BFLY2_NEON v22, v23, v5, v7, v24, v25, v5, v7, v16, v17, v18, v19, v20, v21
	stp	q22, q24, [x3, #256]
	stp	q23, q25, [x3, #384]
	add	x2, x2, #32
	cmp	x2, #128
	b.lo	LSYM(ntt_l2)

	/* Layer 3: len = 32, k = 4..7 (interleaved 4 vectors per zeta) */
	add	x3, x1, #8			/* &zetas[4] */
	mov	x2, #0
LSYM(ntt_l3):
	ld1r	{v4.8h}, [x3], #2
	mul	v5.8h, v4.8h, v30.8h
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #64]
	ldp	q22, q24, [x4, #32]
	ldp	q23, q25, [x4, #96]
	CT_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #64]
	CT_BFLY2_NEON v22, v23, v4, v5, v24, v25, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q22, q24, [x4, #32]
	stp	q23, q25, [x4, #96]
	add	x2, x2, #128
	cmp	x2, #512
	b.lo	LSYM(ntt_l3)

	/* Layer 4: len = 16, k = 8..15 */
	add	x3, x1, #16			/* &zetas[8] */
	mov	x2, #0
LSYM(ntt_l4):
	ld1r	{v4.8h}, [x3], #2
	mul	v5.8h, v4.8h, v30.8h
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #32]
	CT_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #32]
	add	x2, x2, #64
	cmp	x2, #512
	b.lo	LSYM(ntt_l4)

	/* Layers 5, 6, 7 (len = 8, 4, 2) in-register, 2 chunks (32 coeffs) per iter */
	add	x3, x1, #32			/* &zetas[16] for len=8 */
	add	x4, x1, #64			/* &zetas[32] for len=4 */
	add	x5, x1, #128			/* &zetas[64] for len=2 */
	mov	x2, #0
LSYM(ntt_l567):
	add	x6, x0, x2
	ldp	q0, q1, [x6]
	ldp	q22, q23, [x6, #32]

	/* len = 8: 2 chunks interleaved */
	ld1r	{v4.8h}, [x3], #2
	ld1r	{v24.8h}, [x3], #2
	mul	v6.8h, v4.8h, v30.8h
	mul	v25.8h, v24.8h, v30.8h
	CT_BFLY2_NEON v0, v1, v4, v6, v22, v23, v24, v25, v16, v17, v18, v19, v20, v21

	/* len = 4: 2 chunks interleaved */
	ldr	s5, [x4], #4
	ldr	s26, [x4], #4
	zip1	v5.4h, v5.4h, v5.4h
	zip1	v26.4h, v26.4h, v26.4h
	zip1	v5.8h, v5.8h, v5.8h
	zip1	v26.8h, v26.8h, v26.8h
	mul	v6.8h, v5.8h, v30.8h
	mul	v27.8h, v26.8h, v30.8h
	zip1	v2.2d, v0.2d, v1.2d
	zip2	v3.2d, v0.2d, v1.2d
	zip1	v24.2d, v22.2d, v23.2d
	zip2	v25.2d, v22.2d, v23.2d
	CT_BFLY2_NEON v2, v3, v5, v6, v24, v25, v26, v27, v16, v17, v18, v19, v20, v21
	zip1	v0.2d, v2.2d, v3.2d
	zip2	v1.2d, v2.2d, v3.2d
	zip1	v22.2d, v24.2d, v25.2d
	zip2	v23.2d, v24.2d, v25.2d

	/* len = 2: 2 chunks interleaved */
	ldr	d7, [x5], #8
	ldr	d28, [x5], #8
	zip1	v7.8h, v7.8h, v7.8h
	zip1	v28.8h, v28.8h, v28.8h
	mul	v6.8h, v7.8h, v30.8h
	mul	v29.8h, v28.8h, v30.8h
	uzp1	v2.4s, v0.4s, v1.4s
	uzp2	v3.4s, v0.4s, v1.4s
	uzp1	v24.4s, v22.4s, v23.4s
	uzp2	v25.4s, v22.4s, v23.4s
	CT_BFLY2_NEON v2, v3, v7, v6, v24, v25, v28, v29, v16, v17, v18, v19, v20, v21
	zip1	v0.4s, v2.4s, v3.4s
	zip2	v1.4s, v2.4s, v3.4s
	zip1	v22.4s, v24.4s, v25.4s
	zip2	v23.4s, v24.4s, v25.4s

	stp	q0, q1, [x6]
	stp	q22, q23, [x6, #32]
	add	x2, x2, #64
	cmp	x2, #512
	b.lo	LSYM(ntt_l567)

	ret
FUNC_END SYM(hw_mlkem768_ntt_arm64_asm)

/*
 * void hw_mlkem768_invntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
 *   x0 = r, x1 = zetas
 */
FUNC_START SYM(hw_mlkem768_invntt_arm64_asm), 4
	LOAD_MLKEM_CONSTS

	/* Layers 7, 6, 5 (len = 2, 4, 8) in-register per 16-coeff chunk (zero GPR->SIMD ins!) */
	add	x5, x1, #248			/* &zetas[124] for len=2 (steps -8) */
	add	x4, x1, #124			/* &zetas[62] for len=4 (steps -4) */
	add	x3, x1, #62			/* &zetas[31] for len=8 (steps -2) */
	mov	x8, #-2
	mov	x2, #0
LSYM(inv_l765):
	add	x6, x0, x2
	ldp	q0, q1, [x6]
	ldr	d4, [x5], #-8			/* len=2: [z[i], z[i+1], z[i+2], z[i+3]] */
	ldr	s5, [x4], #-4			/* len=4 (overlapped!) */
	ld1r	{v7.8h}, [x3], x8		/* len=8 (overlapped!) */
	rev64	v4.4h, v4.4h			/* [z[i+3], z[i+2], z[i+1], z[i]] */
	rev32	v5.4h, v5.4h
	zip1	v4.8h, v4.8h, v4.8h
	zip1	v5.4h, v5.4h, v5.4h
	mul	v6.8h, v4.8h, v30.8h
	uzp1	v2.4s, v0.4s, v1.4s
	uzp2	v3.4s, v0.4s, v1.4s
	GS_BFLY_NEON v2, v3, v4, v6, v16, v17, v18
	zip1	v0.4s, v2.4s, v3.4s
	zip2	v1.4s, v2.4s, v3.4s

	/* len = 4 */
	zip1	v5.8h, v5.8h, v5.8h
	mul	v6.8h, v5.8h, v30.8h
	zip1	v2.2d, v0.2d, v1.2d
	zip2	v3.2d, v0.2d, v1.2d
	GS_BFLY_NEON v2, v3, v5, v6, v16, v17, v18
	zip1	v0.2d, v2.2d, v3.2d
	zip2	v1.2d, v2.2d, v3.2d

	/* len = 8 */
	mul	v6.8h, v7.8h, v30.8h
	GS_BFLY_NEON v0, v1, v7, v6, v16, v17, v18

	stp	q0, q1, [x6]
	add	x2, x2, #32
	cmp	x2, #512
	b.lo	LSYM(inv_l765)

	/* Layer 4: len = 16, k = 15..8 */
	add	x3, x1, #30			/* &zetas[15] */
	mov	x2, #0
LSYM(inv_l4):
	ld1r	{v4.8h}, [x3], x8
	mul	v5.8h, v4.8h, v30.8h
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #32]
	GS_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #32]
	add	x2, x2, #64
	cmp	x2, #512
	b.lo	LSYM(inv_l4)

	/* Layer 3: len = 32, k = 7..4 (interleaved 4 vectors per zeta) */
	add	x3, x1, #14			/* &zetas[7] */
	mov	x2, #0
LSYM(inv_l3):
	ld1r	{v4.8h}, [x3], x8
	mul	v5.8h, v4.8h, v30.8h
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #64]
	ldp	q22, q24, [x4, #32]
	ldp	q23, q25, [x4, #96]
	GS_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #64]
	GS_BFLY2_NEON v22, v23, v4, v5, v24, v25, v4, v5, v16, v17, v18, v19, v20, v21
	stp	q22, q24, [x4, #32]
	stp	q23, q25, [x4, #96]
	add	x2, x2, #128
	cmp	x2, #512
	b.lo	LSYM(inv_l3)

	/* Layer 2: len = 64, k = 3, 2 (ldp 2x unrolled, 4 iters total!) */
	add	x3, x1, #6
	ld1r	{v4.8h}, [x3], x8
	ld1r	{v5.8h}, [x3]
	mul	v6.8h, v4.8h, v30.8h
	mul	v7.8h, v5.8h, v30.8h
	mov	x2, #0
LSYM(inv_l2):
	add	x3, x0, x2
	ldp	q0, q2, [x3]
	ldp	q1, q3, [x3, #128]
	ldp	q22, q24, [x3, #256]
	ldp	q23, q25, [x3, #384]
	GS_BFLY2_NEON v0, v1, v4, v6, v2, v3, v4, v6, v16, v17, v18, v19, v20, v21
	stp	q0, q2, [x3]
	stp	q1, q3, [x3, #128]
	GS_BFLY2_NEON v22, v23, v5, v7, v24, v25, v5, v7, v16, v17, v18, v19, v20, v21
	stp	q22, q24, [x3, #256]
	stp	q23, q25, [x3, #384]
	add	x2, x2, #32
	cmp	x2, #128
	b.lo	LSYM(inv_l2)

	/* Layer 1: len = 128, k = 1 FUSED with final scale by f = 1441!
	 * Precompute zf = fqmul(z[1], f) and zf_t = zf * qinv so b gets ONE fqmul instead of two. */
	add	x3, x1, #2
	ld1r	{v4.8h}, [x3]
	FQMUL_NEON v4, v4, v28, v27, v16, v17
	mul	v5.8h, v4.8h, v30.8h
	mov	x2, #0
LSYM(inv_l1):
	add	x3, x0, x2
	ldp	q0, q2, [x3]
	ldp	q1, q3, [x3, #256]
	GS_BFLY2_NEON v0, v1, v4, v5, v2, v3, v4, v5, v16, v17, v18, v19, v20, v21
	FQMUL2_NEON v0, v0, v28, v27, v2, v2, v28, v27, v16, v17, v18, v19
	stp	q0, q2, [x3]
	stp	q1, q3, [x3, #256]
	add	x2, x2, #32
	cmp	x2, #256
	b.lo	LSYM(inv_l1)

	ret
FUNC_END SYM(hw_mlkem768_invntt_arm64_asm)

/*
 * void hw_mlkem768_poly_reduce_arm64_asm(int16_t r[256]);
 *   x0 = r  (4-vector unrolled, 8 iters)
 */
FUNC_START SYM(hw_mlkem768_poly_reduce_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	mov	x2, #8
LSYM(pred_loop):
	ldp	q0, q1, [x0]
	ldp	q2, q3, [x0, #32]
	BARRETT2_NEON v0, v1, v16, v17
	BARRETT2_NEON v2, v3, v18, v19
	stp	q0, q1, [x0]
	stp	q2, q3, [x0, #32]
	add	x0, x0, #64
	subs	x2, x2, #1
	b.ne	LSYM(pred_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_reduce_arm64_asm)

/*
 * void hw_mlkem768_poly_tomont_arm64_asm(int16_t r[256]);
 *   x0 = r  (multiplies each coeff by f = 1353 = 2^32 mod 3329; 4-vector unrolled)
 */
FUNC_START SYM(hw_mlkem768_poly_tomont_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movn	w16, #3326
	dup	v30.8h, w16
	movz	w16, #1353
	dup	v28.8h, w16
	mul	v27.8h, v28.8h, v30.8h
	mov	x2, #8
LSYM(ptom_loop):
	ldp	q0, q1, [x0]
	ldp	q2, q3, [x0, #32]
	FQMUL2_NEON v0, v0, v28, v27, v1, v1, v28, v27, v16, v17, v18, v19
	FQMUL2_NEON v2, v2, v28, v27, v3, v3, v28, v27, v20, v21, v22, v23
	stp	q0, q1, [x0]
	stp	q2, q3, [x0, #32]
	add	x0, x0, #64
	subs	x2, x2, #1
	b.ne	LSYM(ptom_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_tomont_arm64_asm)

/*
 * void hw_mlkem768_basemul_acc_arm64_asm(int16_t r[256], const int16_t *a,
 *                                        const int16_t *b, const int16_t zetas[128]);
 *   x0 = r, x1 = a (3*256 int16), x2 = b (3*256 int16), x3 = zetas
 *   Computes r = barrett(sum_{k=0..2} basemul(a[k], b[k], zetas)) with interleaved FQMUL2
 *   and delayed zeta multiplication (saves 2 FQMULs per iteration).
 */
FUNC_START SYM(hw_mlkem768_basemul_acc_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movn	w16, #3326			/* ~3326 = -3327 */
	dup	v30.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	add	x4, x3, #128			/* &zetas[64] */
	mov	x5, #0				/* byte offset within poly: 0..512 step 32 */
LSYM(bm_loop):
	/* Load 4 zetas (z0, z1, z2, z3) -> vz = [z0, -z0, z1, -z1, z2, -z2, z3, -z3] */
	ldr	d4, [x4], #8
	neg	v5.4h, v4.4h
	zip1	v4.8h, v4.8h, v5.8h
	mul	v5.8h, v4.8h, v30.8h		/* zt */

	/* k = 0 (sets accumulators directly; no zeroing!) */
	add	x6, x1, x5
	add	x7, x2, x5
	ldp	q0, q1, [x6]
	ldp	q2, q3, [x7]
	uzp1	v6.8h, v0.8h, v1.8h		/* ae */
	uzp2	v7.8h, v0.8h, v1.8h		/* ao */
	uzp1	v16.8h, v2.8h, v3.8h		/* be */
	uzp2	v17.8h, v2.8h, v3.8h		/* bo */
	mul	v18.8h, v16.8h, v30.8h		/* be_t */
	mul	v19.8h, v17.8h, v30.8h		/* bo_t */
	FQMUL2_NEON v24, v6, v16, v18, v26, v7, v17, v19, v20, v21, v22, v23
	FQMUL2_NEON v25, v6, v17, v19, v27, v7, v16, v18, v20, v21, v22, v23
	ldp	q0, q1, [x6, #512]		/* prefetch k = 1 */
	ldp	q2, q3, [x7, #512]
	add	v25.8h, v25.8h, v27.8h

	/* k = 1 (+512 bytes) */
	uzp1	v6.8h, v0.8h, v1.8h
	uzp2	v7.8h, v0.8h, v1.8h
	uzp1	v16.8h, v2.8h, v3.8h
	uzp2	v17.8h, v2.8h, v3.8h
	mul	v18.8h, v16.8h, v30.8h
	mul	v19.8h, v17.8h, v30.8h
	FQMUL2_NEON v27, v6, v16, v18, v28, v7, v17, v19, v20, v21, v22, v23
	add	v24.8h, v24.8h, v27.8h
	add	v26.8h, v26.8h, v28.8h
	FQMUL2_NEON v27, v6, v17, v19, v28, v7, v16, v18, v20, v21, v22, v23
	add	x6, x6, #1024
	add	x7, x7, #1024
	ldp	q0, q1, [x6]			/* prefetch k = 2 */
	ldp	q2, q3, [x7]
	add	v25.8h, v25.8h, v27.8h
	add	v25.8h, v25.8h, v28.8h

	/* k = 2 (+1024 bytes) */
	uzp1	v6.8h, v0.8h, v1.8h
	uzp2	v7.8h, v0.8h, v1.8h
	uzp1	v16.8h, v2.8h, v3.8h
	uzp2	v17.8h, v2.8h, v3.8h
	mul	v18.8h, v16.8h, v30.8h
	mul	v19.8h, v17.8h, v30.8h
	FQMUL2_NEON v27, v6, v16, v18, v28, v7, v17, v19, v20, v21, v22, v23
	add	v24.8h, v24.8h, v27.8h
	add	v26.8h, v26.8h, v28.8h
	FQMUL2_NEON v27, v6, v17, v19, v28, v7, v16, v18, v20, v21, v22, v23
	/* Delayed zeta multiply on sum(ao*bo) ONCE! */
	FQMUL_NEON v26, v26, v4, v5, v20, v21
	add	v25.8h, v25.8h, v27.8h
	add	v24.8h, v24.8h, v26.8h
	add	v25.8h, v25.8h, v28.8h

	BARRETT2_NEON v24, v25, v16, v17
	zip1	v0.8h, v24.8h, v25.8h
	zip2	v1.8h, v24.8h, v25.8h
	stp	q0, q1, [x0], #32

	add	x5, x5, #32
	cmp	x5, #512
	b.lo	LSYM(bm_loop)
	ret
FUNC_END SYM(hw_mlkem768_basemul_acc_arm64_asm)

/* Canonicalize a vector of 8 int16 coeffs into [0, q-1].
 * Since BARRETT_NEON output is strictly in [-1664, 1664] for all int16_t inputs,
 * only negative values need +q (the >= q check is mathematically unreachable).
 * Expects v31.8h = 3329, v29.8h = 20159. Clobbers t0. */
.macro CSUBQ_NEON v, t0
	BARRETT_NEON \v, \t0
	sshr	\t0\().8h, \v\().8h, #15
	and	\t0\().16b, \t0\().16b, v31.16b
	add	\v\().8h, \v\().8h, \t0\().8h
.endm

/*
 * void hw_mlkem768_poly_csubq_arm64_asm(int16_t r[256]);
 *   x0 = r  (4-vector interleaved, no unreachable >= q check)
 */
FUNC_START SYM(hw_mlkem768_poly_csubq_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	mov	x2, #8
LSYM(csubq_loop):
	ldp	q0, q1, [x0]
	ldp	q2, q3, [x0, #32]
	BARRETT2_NEON v0, v1, v16, v17
	BARRETT2_NEON v2, v3, v18, v19
	sshr	v16.8h, v0.8h, #15
	sshr	v17.8h, v1.8h, #15
	sshr	v18.8h, v2.8h, #15
	sshr	v19.8h, v3.8h, #15
	and	v16.16b, v16.16b, v31.16b
	and	v17.16b, v17.16b, v31.16b
	and	v18.16b, v18.16b, v31.16b
	and	v19.16b, v19.16b, v31.16b
	add	v0.8h, v0.8h, v16.8h
	add	v1.8h, v1.8h, v17.8h
	add	v2.8h, v2.8h, v18.8h
	add	v3.8h, v3.8h, v19.8h
	stp	q0, q1, [x0]
	stp	q2, q3, [x0, #32]
	add	x0, x0, #64
	subs	x2, x2, #1
	b.ne	LSYM(csubq_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_csubq_arm64_asm)

/*
 * void hw_mlkem768_poly_tomsg_arm64_asm(uint8_t msg[32], const int16_t a[256]);
 *   x0 = msg, x1 = a
 *   After BARRETT_NEON, x is in [-1664, 1664]. Bit is 1 iff |x| > 832
 *   (exact across all 65536 int16_t values). Processes 32 coeffs (4 bytes) per iter.
 */
FUNC_START SYM(hw_mlkem768_poly_tomsg_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	movz	w16, #832
	dup	v28.8h, w16
	/* v26.8h = [1, 2, 4, 8, 16, 32, 64, 128] */
	movz	w16, #0x0001
	mov	v26.h[0], w16
	movz	w16, #0x0002
	mov	v26.h[1], w16
	movz	w16, #0x0004
	mov	v26.h[2], w16
	movz	w16, #0x0008
	mov	v26.h[3], w16
	movz	w16, #0x0010
	mov	v26.h[4], w16
	movz	w16, #0x0020
	mov	v26.h[5], w16
	movz	w16, #0x0040
	mov	v26.h[6], w16
	movz	w16, #0x0080
	mov	v26.h[7], w16

	mov	x2, #8
LSYM(tomsg_loop):
	ldp	q0, q1, [x1]
	ldp	q2, q3, [x1, #32]
	add	x1, x1, #64
	BARRETT2_NEON v0, v1, v16, v17
	BARRETT2_NEON v2, v3, v18, v19
	abs	v0.8h, v0.8h
	abs	v1.8h, v1.8h
	abs	v2.8h, v2.8h
	abs	v3.8h, v3.8h
	cmhi	v0.8h, v0.8h, v28.8h
	cmhi	v1.8h, v1.8h, v28.8h
	cmhi	v2.8h, v2.8h, v28.8h
	cmhi	v3.8h, v3.8h, v28.8h
	and	v0.16b, v0.16b, v26.16b
	and	v1.16b, v1.16b, v26.16b
	and	v2.16b, v2.16b, v26.16b
	and	v3.16b, v3.16b, v26.16b
	addp	v0.8h, v0.8h, v1.8h
	addp	v2.8h, v2.8h, v3.8h
	addp	v0.8h, v0.8h, v2.8h
	addp	v0.8h, v0.8h, v0.8h
	xtn	v0.8b, v0.8h
	str	s0, [x0], #4
	subs	x2, x2, #1
	b.ne	LSYM(tomsg_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_tomsg_arm64_asm)

/*
 * void hw_mlkem768_poly_compress4_arm64_asm(uint8_t r[128], const int16_t a[256]);
 *   x0 = r, x1 = a
 *   Exact FIPS 203 Compress_4 across all 65536 int16_t values:
 *     bn = barrett_reduce(a) in [-1664, 1664]
 *     q  = ((sqdmulh(bn, 5040) srshr #5) & 0x0f)
 *   Processes 32 coeffs (16 output bytes) per iteration (8 iters total).
 */
FUNC_START SYM(hw_mlkem768_poly_compress4_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	movz	w16, #5040
	dup	v28.8h, w16
	movi	v26.16b, #0x0f

	mov	x2, #8
LSYM(c4_loop):
	ldp	q0, q1, [x1]
	ldp	q2, q3, [x1, #32]
	add	x1, x1, #64
	BARRETT2_NEON v0, v1, v16, v17
	BARRETT2_NEON v2, v3, v18, v19
	sqdmulh	v0.8h, v0.8h, v28.8h
	sqdmulh	v1.8h, v1.8h, v28.8h
	sqdmulh	v2.8h, v2.8h, v28.8h
	sqdmulh	v3.8h, v3.8h, v28.8h
	srshr	v0.8h, v0.8h, #5
	srshr	v1.8h, v1.8h, #5
	srshr	v2.8h, v2.8h, #5
	srshr	v3.8h, v3.8h, #5
	xtn	v0.8b, v0.8h
	xtn2	v0.16b, v1.8h
	xtn	v2.8b, v2.8h
	xtn2	v2.16b, v3.8h
	and	v0.16b, v0.16b, v26.16b
	and	v2.16b, v2.16b, v26.16b
	uzp1	v4.16b, v0.16b, v2.16b
	uzp2	v5.16b, v0.16b, v2.16b
	shl	v5.16b, v5.16b, #4
	orr	v4.16b, v4.16b, v5.16b
	str	q4, [x0], #16
	subs	x2, x2, #1
	b.ne	LSYM(c4_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_compress4_arm64_asm)

/*
 * void hw_mlkem768_poly_decompress4_arm64_asm(int16_t r[256], const uint8_t a[128]);
 *   x0 = r, x1 = a  (2x unrolled, 32 coeffs per iter, 8 iters)
 *   Computes ((u * 3329 + 8) >> 4) using unsigned 16-bit math (max 49943 <= 65535).
 */
FUNC_START SYM(hw_mlkem768_poly_decompress4_arm64_asm), 4
	movz	w16, #3329
	dup	v31.8h, w16
	movi	v29.8h, #8
	movi	v28.16b, #0x0f

	mov	x2, #8
LSYM(d4_loop):
	ldr	q0, [x1], #16
	ushr	v1.16b, v0.16b, #4
	and	v0.16b, v0.16b, v28.16b
	zip1	v2.16b, v0.16b, v1.16b
	zip2	v3.16b, v0.16b, v1.16b
	uxtl	v4.8h, v2.8b
	uxtl2	v5.8h, v2.16b
	uxtl	v6.8h, v3.8b
	uxtl2	v7.8h, v3.16b
	mul	v4.8h, v4.8h, v31.8h
	mul	v5.8h, v5.8h, v31.8h
	mul	v6.8h, v6.8h, v31.8h
	mul	v7.8h, v7.8h, v31.8h
	add	v4.8h, v4.8h, v29.8h
	add	v5.8h, v5.8h, v29.8h
	add	v6.8h, v6.8h, v29.8h
	add	v7.8h, v7.8h, v29.8h
	ushr	v4.8h, v4.8h, #4
	ushr	v5.8h, v5.8h, #4
	ushr	v6.8h, v6.8h, #4
	ushr	v7.8h, v7.8h, #4
	stp	q4, q5, [x0]
	stp	q6, q7, [x0, #32]
	add	x0, x0, #64
	subs	x2, x2, #1
	b.ne	LSYM(d4_loop)
	ret
FUNC_END SYM(hw_mlkem768_poly_decompress4_arm64_asm)

/*
 * ============================================================================
 * FIPS 202 Keccak-f[1600] with ARMv8.2-A FEAT_SHA3 (eor3/rax1/xar/bcax)
 * and self-contained runtime dispatch (Linux getauxval / macOS sysctlbyname).
 *
 * Kept self-contained in mlkem768_arm64.S so mlkem768.c needs no edits.
 *
 * C declarations:
 *   int  hw_keccak_f1600_arm64_has_sha3(void);
 *   void hw_keccak_f1600_arm64_asm(uint64_t state[25]);
 *   void hw_keccak_f1600_sha3_arm64_asm(uint64_t state[25]);
 *   void hw_keccak_f1600_x2_arm64_asm(uint64_t state[50]);     // 2 interleaved states
 *   void hw_keccak_f1600_scalar_arm64_asm(uint64_t state[25]);
 *
 * Invariants:
 *   - x18/w18 is never touched (reserved on Darwin).
 *   - Stack stays 16-byte aligned at all times.
 *   - Callee-saved v8..v15 (q8..q15) are saved and restored in SHA3 kernels.
 * ============================================================================
 */

/* Cached SHA3 capability: 0 = unknown, 1 = absent, 2 = present. */
#if defined(__APPLE__)
.data
#else
.bss
#endif
	.p2align 2
LSYM(keccak_sha3_cap):
	.long 0

/* Helper: returns 1 if CPU supports FEAT_SHA3, 0 otherwise. */
FUNC_START SYM(hw_keccak_f1600_arm64_has_sha3), 4
	LOAD_ADDR x9, LSYM(keccak_sha3_cap)
	ldar	w0, [x9]
	cbnz	w0, LSYM(kcap_done)

	stp	x29, x30, [sp, #-32]!
	mov	x29, sp
#if defined(__APPLE__)
	/* sysctlbyname("hw.optional.armv8_2_sha3", &val, &len, NULL, 0) */
	str	wzr, [sp, #16]
	mov	x10, #4
	str	x10, [sp, #24]
	LOAD_ADDR x0, LSYM(sysctl_sha3_name)
	add	x1, sp, #16
	add	x2, sp, #24
	mov	x3, #0
	mov	x4, #0
	bl	SYM(sysctlbyname)
	cbnz	w0, LSYM(kcap_mac_feat)
	ldr	w10, [sp, #16]
	cbnz	w10, LSYM(kcap_yes)
LSYM(kcap_mac_feat):
	str	wzr, [sp, #16]
	mov	x10, #4
	str	x10, [sp, #24]
	LOAD_ADDR x0, LSYM(sysctl_feat_sha3_name)
	add	x1, sp, #16
	add	x2, sp, #24
	mov	x3, #0
	mov	x4, #0
	bl	SYM(sysctlbyname)
	cbnz	w0, LSYM(kcap_no)
	ldr	w10, [sp, #16]
	cbnz	w10, LSYM(kcap_yes)
LSYM(kcap_no):
	mov	w0, #1
	b	LSYM(kcap_store)
LSYM(kcap_yes):
	mov	w0, #2
#elif defined(__linux__) || defined(__ANDROID__)
	/* getauxval(AT_HWCAP=16) & HWCAP_SHA3(1<<17) */
	mov	x0, #16
	bl	SYM(getauxval)
	tst	x0, #(1 << 17)
	mov	w10, #1
	mov	w11, #2
	csel	w0, w11, w10, ne
#else
	mov	w0, #1
#endif
LSYM(kcap_store):
	LOAD_ADDR x9, LSYM(keccak_sha3_cap)
	stlr	w0, [x9]
	ldp	x29, x30, [sp], #32
LSYM(kcap_done):
	sub	w0, w0, #1
	ret
FUNC_END SYM(hw_keccak_f1600_arm64_has_sha3)

/* Runtime-dispatched entry point: tail-calls SHA3 kernel or scalar fallback. */
FUNC_START SYM(hw_keccak_f1600_arm64_asm), 4
	LOAD_ADDR x9, LSYM(keccak_sha3_cap)
	ldar	w10, [x9]
	cmp	w10, #2
	b.eq	SYM(hw_keccak_f1600_sha3_arm64_asm)
	cmp	w10, #1
	b.eq	SYM(hw_keccak_f1600_scalar_arm64_asm)

	stp	x19, x30, [sp, #-16]!
	mov	x19, x0
	bl	SYM(hw_keccak_f1600_arm64_has_sha3)
	mov	w10, w0
	mov	x0, x19
	ldp	x19, x30, [sp], #16
	cbnz	w10, SYM(hw_keccak_f1600_sha3_arm64_asm)
	b	SYM(hw_keccak_f1600_scalar_arm64_asm)
FUNC_END SYM(hw_keccak_f1600_arm64_asm)

/* 1-way ARMv8.2-A FEAT_SHA3 Keccak-f[1600] (zero spills, zero moves, 24 unrolled rounds). */
FUNC_START SYM(hw_keccak_f1600_sha3_arm64_asm), 4
	stp	d8,  d9,  [sp, #-64]!
	stp	d10, d11, [sp, #16]
	stp	d12, d13, [sp, #32]
	stp	d14, d15, [sp, #48]

	LOAD_ADDR x1, LSYM(keccak_rc)
	ldr	d0, [x0, #0]
	ldr	d1, [x0, #8]
	ldr	d2, [x0, #16]
	ldr	d3, [x0, #24]
	ldr	d4, [x0, #32]
	ldr	d5, [x0, #40]
	ldr	d6, [x0, #48]
	ldr	d7, [x0, #56]
	ldr	d8, [x0, #64]
	ldr	d9, [x0, #72]
	ldr	d10, [x0, #80]
	ldr	d11, [x0, #88]
	ldr	d12, [x0, #96]
	ldr	d13, [x0, #104]
	ldr	d14, [x0, #112]
	ldr	d15, [x0, #120]
	ldr	d16, [x0, #128]
	ldr	d17, [x0, #136]
	ldr	d18, [x0, #144]
	ldr	d19, [x0, #152]
	ldr	d20, [x0, #160]
	ldr	d21, [x0, #168]
	ldr	d22, [x0, #176]
	ldr	d23, [x0, #184]
	ldr	d24, [x0, #192]
	/* Round 0 */
	eor3	v25.16b, v0.16b, v5.16b, v10.16b
	eor3	v26.16b, v1.16b, v6.16b, v11.16b
	eor3	v27.16b, v2.16b, v7.16b, v12.16b
	eor3	v28.16b, v3.16b, v8.16b, v13.16b
	eor3	v29.16b, v4.16b, v9.16b, v14.16b
	eor3	v25.16b, v25.16b, v15.16b, v20.16b
	eor3	v26.16b, v26.16b, v16.16b, v21.16b
	eor3	v27.16b, v27.16b, v17.16b, v22.16b
	eor3	v28.16b, v28.16b, v18.16b, v23.16b
	eor3	v29.16b, v29.16b, v19.16b, v24.16b
	rax1	v30.2d, v29.2d, v26.2d
	rax1	v31.2d, v25.2d, v27.2d
	rax1	v25.2d, v28.2d, v25.2d
	rax1	v28.2d, v26.2d, v28.2d
	rax1	v26.2d, v27.2d, v29.2d
	eor	v0.16b, v0.16b, v30.16b
	xar	v1.2d, v1.2d, v31.2d, #63
	xar	v2.2d, v2.2d, v28.2d, #2
	xar	v3.2d, v3.2d, v26.2d, #36
	xar	v4.2d, v4.2d, v25.2d, #37
	xar	v5.2d, v5.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v7.2d, v7.2d, v28.2d, #58
	xar	v8.2d, v8.2d, v26.2d, #9
	xar	v9.2d, v9.2d, v25.2d, #44
	xar	v10.2d, v10.2d, v30.2d, #61
	xar	v11.2d, v11.2d, v31.2d, #54
	xar	v12.2d, v12.2d, v28.2d, #21
	xar	v13.2d, v13.2d, v26.2d, #39
	xar	v14.2d, v14.2d, v25.2d, #25
	xar	v15.2d, v15.2d, v30.2d, #23
	xar	v16.2d, v16.2d, v31.2d, #19
	xar	v17.2d, v17.2d, v28.2d, #49
	xar	v18.2d, v18.2d, v26.2d, #43
	xar	v19.2d, v19.2d, v25.2d, #56
	xar	v20.2d, v20.2d, v30.2d, #46
	xar	v21.2d, v21.2d, v31.2d, #62
	xar	v22.2d, v22.2d, v28.2d, #3
	xar	v23.2d, v23.2d, v26.2d, #8
	xar	v24.2d, v24.2d, v25.2d, #50
	bcax	v25.16b, v0.16b, v12.16b, v6.16b
	bcax	v26.16b, v6.16b, v18.16b, v12.16b
	bcax	v27.16b, v12.16b, v24.16b, v18.16b
	bcax	v28.16b, v18.16b, v0.16b, v24.16b
	bcax	v29.16b, v24.16b, v6.16b, v0.16b
	bcax	v0.16b, v3.16b, v10.16b, v9.16b
	bcax	v6.16b, v9.16b, v16.16b, v10.16b
	bcax	v12.16b, v10.16b, v22.16b, v16.16b
	bcax	v18.16b, v16.16b, v3.16b, v22.16b
	bcax	v24.16b, v22.16b, v9.16b, v3.16b
	bcax	v3.16b, v1.16b, v13.16b, v7.16b
	bcax	v9.16b, v7.16b, v19.16b, v13.16b
	bcax	v10.16b, v13.16b, v20.16b, v19.16b
	bcax	v16.16b, v19.16b, v1.16b, v20.16b
	bcax	v22.16b, v20.16b, v7.16b, v1.16b
	bcax	v1.16b, v4.16b, v11.16b, v5.16b
	bcax	v7.16b, v5.16b, v17.16b, v11.16b
	bcax	v13.16b, v11.16b, v23.16b, v17.16b
	bcax	v19.16b, v17.16b, v4.16b, v23.16b
	bcax	v20.16b, v23.16b, v5.16b, v4.16b
	bcax	v4.16b, v2.16b, v14.16b, v8.16b
	bcax	v5.16b, v8.16b, v15.16b, v14.16b
	bcax	v11.16b, v14.16b, v21.16b, v15.16b
	bcax	v17.16b, v15.16b, v2.16b, v21.16b
	bcax	v23.16b, v21.16b, v8.16b, v2.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v25.16b, v25.16b, v30.16b
	/* Round 1 */
	eor3	v2.16b, v25.16b, v0.16b, v3.16b
	eor3	v8.16b, v26.16b, v6.16b, v9.16b
	eor3	v14.16b, v27.16b, v12.16b, v10.16b
	eor3	v15.16b, v28.16b, v18.16b, v16.16b
	eor3	v21.16b, v29.16b, v24.16b, v22.16b
	eor3	v2.16b, v2.16b, v1.16b, v4.16b
	eor3	v8.16b, v8.16b, v7.16b, v5.16b
	eor3	v14.16b, v14.16b, v13.16b, v11.16b
	eor3	v15.16b, v15.16b, v19.16b, v17.16b
	eor3	v21.16b, v21.16b, v20.16b, v23.16b
	rax1	v30.2d, v21.2d, v8.2d
	rax1	v31.2d, v2.2d, v14.2d
	rax1	v2.2d, v15.2d, v2.2d
	rax1	v15.2d, v8.2d, v15.2d
	rax1	v8.2d, v14.2d, v21.2d
	eor	v25.16b, v25.16b, v30.16b
	xar	v26.2d, v26.2d, v31.2d, #63
	xar	v27.2d, v27.2d, v15.2d, #2
	xar	v28.2d, v28.2d, v8.2d, #36
	xar	v29.2d, v29.2d, v2.2d, #37
	xar	v0.2d, v0.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v12.2d, v12.2d, v15.2d, #58
	xar	v18.2d, v18.2d, v8.2d, #9
	xar	v24.2d, v24.2d, v2.2d, #44
	xar	v3.2d, v3.2d, v30.2d, #61
	xar	v9.2d, v9.2d, v31.2d, #54
	xar	v10.2d, v10.2d, v15.2d, #21
	xar	v16.2d, v16.2d, v8.2d, #39
	xar	v22.2d, v22.2d, v2.2d, #25
	xar	v1.2d, v1.2d, v30.2d, #23
	xar	v7.2d, v7.2d, v31.2d, #19
	xar	v13.2d, v13.2d, v15.2d, #49
	xar	v19.2d, v19.2d, v8.2d, #43
	xar	v20.2d, v20.2d, v2.2d, #56
	xar	v4.2d, v4.2d, v30.2d, #46
	xar	v5.2d, v5.2d, v31.2d, #62
	xar	v11.2d, v11.2d, v15.2d, #3
	xar	v17.2d, v17.2d, v8.2d, #8
	xar	v23.2d, v23.2d, v2.2d, #50
	bcax	v2.16b, v25.16b, v10.16b, v6.16b
	bcax	v8.16b, v6.16b, v19.16b, v10.16b
	bcax	v14.16b, v10.16b, v23.16b, v19.16b
	bcax	v15.16b, v19.16b, v25.16b, v23.16b
	bcax	v21.16b, v23.16b, v6.16b, v25.16b
	bcax	v25.16b, v28.16b, v3.16b, v24.16b
	bcax	v6.16b, v24.16b, v7.16b, v3.16b
	bcax	v10.16b, v3.16b, v11.16b, v7.16b
	bcax	v19.16b, v7.16b, v28.16b, v11.16b
	bcax	v23.16b, v11.16b, v24.16b, v28.16b
	bcax	v28.16b, v26.16b, v16.16b, v12.16b
	bcax	v24.16b, v12.16b, v20.16b, v16.16b
	bcax	v3.16b, v16.16b, v4.16b, v20.16b
	bcax	v7.16b, v20.16b, v26.16b, v4.16b
	bcax	v11.16b, v4.16b, v12.16b, v26.16b
	bcax	v26.16b, v29.16b, v9.16b, v0.16b
	bcax	v12.16b, v0.16b, v13.16b, v9.16b
	bcax	v16.16b, v9.16b, v17.16b, v13.16b
	bcax	v20.16b, v13.16b, v29.16b, v17.16b
	bcax	v4.16b, v17.16b, v0.16b, v29.16b
	bcax	v29.16b, v27.16b, v22.16b, v18.16b
	bcax	v0.16b, v18.16b, v1.16b, v22.16b
	bcax	v9.16b, v22.16b, v5.16b, v1.16b
	bcax	v13.16b, v1.16b, v27.16b, v5.16b
	bcax	v17.16b, v5.16b, v18.16b, v27.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v2.16b, v2.16b, v30.16b
	/* Round 2 */
	eor3	v27.16b, v2.16b, v25.16b, v28.16b
	eor3	v18.16b, v8.16b, v6.16b, v24.16b
	eor3	v22.16b, v14.16b, v10.16b, v3.16b
	eor3	v1.16b, v15.16b, v19.16b, v7.16b
	eor3	v5.16b, v21.16b, v23.16b, v11.16b
	eor3	v27.16b, v27.16b, v26.16b, v29.16b
	eor3	v18.16b, v18.16b, v12.16b, v0.16b
	eor3	v22.16b, v22.16b, v16.16b, v9.16b
	eor3	v1.16b, v1.16b, v20.16b, v13.16b
	eor3	v5.16b, v5.16b, v4.16b, v17.16b
	rax1	v30.2d, v5.2d, v18.2d
	rax1	v31.2d, v27.2d, v22.2d
	rax1	v27.2d, v1.2d, v27.2d
	rax1	v1.2d, v18.2d, v1.2d
	rax1	v18.2d, v22.2d, v5.2d
	eor	v2.16b, v2.16b, v30.16b
	xar	v8.2d, v8.2d, v31.2d, #63
	xar	v14.2d, v14.2d, v1.2d, #2
	xar	v15.2d, v15.2d, v18.2d, #36
	xar	v21.2d, v21.2d, v27.2d, #37
	xar	v25.2d, v25.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v10.2d, v10.2d, v1.2d, #58
	xar	v19.2d, v19.2d, v18.2d, #9
	xar	v23.2d, v23.2d, v27.2d, #44
	xar	v28.2d, v28.2d, v30.2d, #61
	xar	v24.2d, v24.2d, v31.2d, #54
	xar	v3.2d, v3.2d, v1.2d, #21
	xar	v7.2d, v7.2d, v18.2d, #39
	xar	v11.2d, v11.2d, v27.2d, #25
	xar	v26.2d, v26.2d, v30.2d, #23
	xar	v12.2d, v12.2d, v31.2d, #19
	xar	v16.2d, v16.2d, v1.2d, #49
	xar	v20.2d, v20.2d, v18.2d, #43
	xar	v4.2d, v4.2d, v27.2d, #56
	xar	v29.2d, v29.2d, v30.2d, #46
	xar	v0.2d, v0.2d, v31.2d, #62
	xar	v9.2d, v9.2d, v1.2d, #3
	xar	v13.2d, v13.2d, v18.2d, #8
	xar	v17.2d, v17.2d, v27.2d, #50
	bcax	v27.16b, v2.16b, v3.16b, v6.16b
	bcax	v18.16b, v6.16b, v20.16b, v3.16b
	bcax	v22.16b, v3.16b, v17.16b, v20.16b
	bcax	v1.16b, v20.16b, v2.16b, v17.16b
	bcax	v5.16b, v17.16b, v6.16b, v2.16b
	bcax	v2.16b, v15.16b, v28.16b, v23.16b
	bcax	v6.16b, v23.16b, v12.16b, v28.16b
	bcax	v3.16b, v28.16b, v9.16b, v12.16b
	bcax	v20.16b, v12.16b, v15.16b, v9.16b
	bcax	v17.16b, v9.16b, v23.16b, v15.16b
	bcax	v15.16b, v8.16b, v7.16b, v10.16b
	bcax	v23.16b, v10.16b, v4.16b, v7.16b
	bcax	v28.16b, v7.16b, v29.16b, v4.16b
	bcax	v12.16b, v4.16b, v8.16b, v29.16b
	bcax	v9.16b, v29.16b, v10.16b, v8.16b
	bcax	v8.16b, v21.16b, v24.16b, v25.16b
	bcax	v10.16b, v25.16b, v16.16b, v24.16b
	bcax	v7.16b, v24.16b, v13.16b, v16.16b
	bcax	v4.16b, v16.16b, v21.16b, v13.16b
	bcax	v29.16b, v13.16b, v25.16b, v21.16b
	bcax	v21.16b, v14.16b, v11.16b, v19.16b
	bcax	v25.16b, v19.16b, v26.16b, v11.16b
	bcax	v24.16b, v11.16b, v0.16b, v26.16b
	bcax	v16.16b, v26.16b, v14.16b, v0.16b
	bcax	v13.16b, v0.16b, v19.16b, v14.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v27.16b, v27.16b, v30.16b
	/* Round 3 */
	eor3	v14.16b, v27.16b, v2.16b, v15.16b
	eor3	v19.16b, v18.16b, v6.16b, v23.16b
	eor3	v11.16b, v22.16b, v3.16b, v28.16b
	eor3	v26.16b, v1.16b, v20.16b, v12.16b
	eor3	v0.16b, v5.16b, v17.16b, v9.16b
	eor3	v14.16b, v14.16b, v8.16b, v21.16b
	eor3	v19.16b, v19.16b, v10.16b, v25.16b
	eor3	v11.16b, v11.16b, v7.16b, v24.16b
	eor3	v26.16b, v26.16b, v4.16b, v16.16b
	eor3	v0.16b, v0.16b, v29.16b, v13.16b
	rax1	v30.2d, v0.2d, v19.2d
	rax1	v31.2d, v14.2d, v11.2d
	rax1	v14.2d, v26.2d, v14.2d
	rax1	v26.2d, v19.2d, v26.2d
	rax1	v19.2d, v11.2d, v0.2d
	eor	v27.16b, v27.16b, v30.16b
	xar	v18.2d, v18.2d, v31.2d, #63
	xar	v22.2d, v22.2d, v26.2d, #2
	xar	v1.2d, v1.2d, v19.2d, #36
	xar	v5.2d, v5.2d, v14.2d, #37
	xar	v2.2d, v2.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v3.2d, v3.2d, v26.2d, #58
	xar	v20.2d, v20.2d, v19.2d, #9
	xar	v17.2d, v17.2d, v14.2d, #44
	xar	v15.2d, v15.2d, v30.2d, #61
	xar	v23.2d, v23.2d, v31.2d, #54
	xar	v28.2d, v28.2d, v26.2d, #21
	xar	v12.2d, v12.2d, v19.2d, #39
	xar	v9.2d, v9.2d, v14.2d, #25
	xar	v8.2d, v8.2d, v30.2d, #23
	xar	v10.2d, v10.2d, v31.2d, #19
	xar	v7.2d, v7.2d, v26.2d, #49
	xar	v4.2d, v4.2d, v19.2d, #43
	xar	v29.2d, v29.2d, v14.2d, #56
	xar	v21.2d, v21.2d, v30.2d, #46
	xar	v25.2d, v25.2d, v31.2d, #62
	xar	v24.2d, v24.2d, v26.2d, #3
	xar	v16.2d, v16.2d, v19.2d, #8
	xar	v13.2d, v13.2d, v14.2d, #50
	bcax	v14.16b, v27.16b, v28.16b, v6.16b
	bcax	v19.16b, v6.16b, v4.16b, v28.16b
	bcax	v11.16b, v28.16b, v13.16b, v4.16b
	bcax	v26.16b, v4.16b, v27.16b, v13.16b
	bcax	v0.16b, v13.16b, v6.16b, v27.16b
	bcax	v27.16b, v1.16b, v15.16b, v17.16b
	bcax	v6.16b, v17.16b, v10.16b, v15.16b
	bcax	v28.16b, v15.16b, v24.16b, v10.16b
	bcax	v4.16b, v10.16b, v1.16b, v24.16b
	bcax	v13.16b, v24.16b, v17.16b, v1.16b
	bcax	v1.16b, v18.16b, v12.16b, v3.16b
	bcax	v17.16b, v3.16b, v29.16b, v12.16b
	bcax	v15.16b, v12.16b, v21.16b, v29.16b
	bcax	v10.16b, v29.16b, v18.16b, v21.16b
	bcax	v24.16b, v21.16b, v3.16b, v18.16b
	bcax	v18.16b, v5.16b, v23.16b, v2.16b
	bcax	v3.16b, v2.16b, v7.16b, v23.16b
	bcax	v12.16b, v23.16b, v16.16b, v7.16b
	bcax	v29.16b, v7.16b, v5.16b, v16.16b
	bcax	v21.16b, v16.16b, v2.16b, v5.16b
	bcax	v5.16b, v22.16b, v9.16b, v20.16b
	bcax	v2.16b, v20.16b, v8.16b, v9.16b
	bcax	v23.16b, v9.16b, v25.16b, v8.16b
	bcax	v7.16b, v8.16b, v22.16b, v25.16b
	bcax	v16.16b, v25.16b, v20.16b, v22.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v14.16b, v14.16b, v30.16b
	/* Round 4 */
	eor3	v22.16b, v14.16b, v27.16b, v1.16b
	eor3	v20.16b, v19.16b, v6.16b, v17.16b
	eor3	v9.16b, v11.16b, v28.16b, v15.16b
	eor3	v8.16b, v26.16b, v4.16b, v10.16b
	eor3	v25.16b, v0.16b, v13.16b, v24.16b
	eor3	v22.16b, v22.16b, v18.16b, v5.16b
	eor3	v20.16b, v20.16b, v3.16b, v2.16b
	eor3	v9.16b, v9.16b, v12.16b, v23.16b
	eor3	v8.16b, v8.16b, v29.16b, v7.16b
	eor3	v25.16b, v25.16b, v21.16b, v16.16b
	rax1	v30.2d, v25.2d, v20.2d
	rax1	v31.2d, v22.2d, v9.2d
	rax1	v22.2d, v8.2d, v22.2d
	rax1	v8.2d, v20.2d, v8.2d
	rax1	v20.2d, v9.2d, v25.2d
	eor	v14.16b, v14.16b, v30.16b
	xar	v19.2d, v19.2d, v31.2d, #63
	xar	v11.2d, v11.2d, v8.2d, #2
	xar	v26.2d, v26.2d, v20.2d, #36
	xar	v0.2d, v0.2d, v22.2d, #37
	xar	v27.2d, v27.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v28.2d, v28.2d, v8.2d, #58
	xar	v4.2d, v4.2d, v20.2d, #9
	xar	v13.2d, v13.2d, v22.2d, #44
	xar	v1.2d, v1.2d, v30.2d, #61
	xar	v17.2d, v17.2d, v31.2d, #54
	xar	v15.2d, v15.2d, v8.2d, #21
	xar	v10.2d, v10.2d, v20.2d, #39
	xar	v24.2d, v24.2d, v22.2d, #25
	xar	v18.2d, v18.2d, v30.2d, #23
	xar	v3.2d, v3.2d, v31.2d, #19
	xar	v12.2d, v12.2d, v8.2d, #49
	xar	v29.2d, v29.2d, v20.2d, #43
	xar	v21.2d, v21.2d, v22.2d, #56
	xar	v5.2d, v5.2d, v30.2d, #46
	xar	v2.2d, v2.2d, v31.2d, #62
	xar	v23.2d, v23.2d, v8.2d, #3
	xar	v7.2d, v7.2d, v20.2d, #8
	xar	v16.2d, v16.2d, v22.2d, #50
	bcax	v22.16b, v14.16b, v15.16b, v6.16b
	bcax	v20.16b, v6.16b, v29.16b, v15.16b
	bcax	v9.16b, v15.16b, v16.16b, v29.16b
	bcax	v8.16b, v29.16b, v14.16b, v16.16b
	bcax	v25.16b, v16.16b, v6.16b, v14.16b
	bcax	v14.16b, v26.16b, v1.16b, v13.16b
	bcax	v6.16b, v13.16b, v3.16b, v1.16b
	bcax	v15.16b, v1.16b, v23.16b, v3.16b
	bcax	v29.16b, v3.16b, v26.16b, v23.16b
	bcax	v16.16b, v23.16b, v13.16b, v26.16b
	bcax	v26.16b, v19.16b, v10.16b, v28.16b
	bcax	v13.16b, v28.16b, v21.16b, v10.16b
	bcax	v1.16b, v10.16b, v5.16b, v21.16b
	bcax	v3.16b, v21.16b, v19.16b, v5.16b
	bcax	v23.16b, v5.16b, v28.16b, v19.16b
	bcax	v19.16b, v0.16b, v17.16b, v27.16b
	bcax	v28.16b, v27.16b, v12.16b, v17.16b
	bcax	v10.16b, v17.16b, v7.16b, v12.16b
	bcax	v21.16b, v12.16b, v0.16b, v7.16b
	bcax	v5.16b, v7.16b, v27.16b, v0.16b
	bcax	v0.16b, v11.16b, v24.16b, v4.16b
	bcax	v27.16b, v4.16b, v18.16b, v24.16b
	bcax	v17.16b, v24.16b, v2.16b, v18.16b
	bcax	v12.16b, v18.16b, v11.16b, v2.16b
	bcax	v7.16b, v2.16b, v4.16b, v11.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v22.16b, v22.16b, v30.16b
	/* Round 5 */
	eor3	v11.16b, v22.16b, v14.16b, v26.16b
	eor3	v4.16b, v20.16b, v6.16b, v13.16b
	eor3	v24.16b, v9.16b, v15.16b, v1.16b
	eor3	v18.16b, v8.16b, v29.16b, v3.16b
	eor3	v2.16b, v25.16b, v16.16b, v23.16b
	eor3	v11.16b, v11.16b, v19.16b, v0.16b
	eor3	v4.16b, v4.16b, v28.16b, v27.16b
	eor3	v24.16b, v24.16b, v10.16b, v17.16b
	eor3	v18.16b, v18.16b, v21.16b, v12.16b
	eor3	v2.16b, v2.16b, v5.16b, v7.16b
	rax1	v30.2d, v2.2d, v4.2d
	rax1	v31.2d, v11.2d, v24.2d
	rax1	v11.2d, v18.2d, v11.2d
	rax1	v18.2d, v4.2d, v18.2d
	rax1	v4.2d, v24.2d, v2.2d
	eor	v22.16b, v22.16b, v30.16b
	xar	v20.2d, v20.2d, v31.2d, #63
	xar	v9.2d, v9.2d, v18.2d, #2
	xar	v8.2d, v8.2d, v4.2d, #36
	xar	v25.2d, v25.2d, v11.2d, #37
	xar	v14.2d, v14.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v15.2d, v15.2d, v18.2d, #58
	xar	v29.2d, v29.2d, v4.2d, #9
	xar	v16.2d, v16.2d, v11.2d, #44
	xar	v26.2d, v26.2d, v30.2d, #61
	xar	v13.2d, v13.2d, v31.2d, #54
	xar	v1.2d, v1.2d, v18.2d, #21
	xar	v3.2d, v3.2d, v4.2d, #39
	xar	v23.2d, v23.2d, v11.2d, #25
	xar	v19.2d, v19.2d, v30.2d, #23
	xar	v28.2d, v28.2d, v31.2d, #19
	xar	v10.2d, v10.2d, v18.2d, #49
	xar	v21.2d, v21.2d, v4.2d, #43
	xar	v5.2d, v5.2d, v11.2d, #56
	xar	v0.2d, v0.2d, v30.2d, #46
	xar	v27.2d, v27.2d, v31.2d, #62
	xar	v17.2d, v17.2d, v18.2d, #3
	xar	v12.2d, v12.2d, v4.2d, #8
	xar	v7.2d, v7.2d, v11.2d, #50
	bcax	v11.16b, v22.16b, v1.16b, v6.16b
	bcax	v4.16b, v6.16b, v21.16b, v1.16b
	bcax	v24.16b, v1.16b, v7.16b, v21.16b
	bcax	v18.16b, v21.16b, v22.16b, v7.16b
	bcax	v2.16b, v7.16b, v6.16b, v22.16b
	bcax	v22.16b, v8.16b, v26.16b, v16.16b
	bcax	v6.16b, v16.16b, v28.16b, v26.16b
	bcax	v1.16b, v26.16b, v17.16b, v28.16b
	bcax	v21.16b, v28.16b, v8.16b, v17.16b
	bcax	v7.16b, v17.16b, v16.16b, v8.16b
	bcax	v8.16b, v20.16b, v3.16b, v15.16b
	bcax	v16.16b, v15.16b, v5.16b, v3.16b
	bcax	v26.16b, v3.16b, v0.16b, v5.16b
	bcax	v28.16b, v5.16b, v20.16b, v0.16b
	bcax	v17.16b, v0.16b, v15.16b, v20.16b
	bcax	v20.16b, v25.16b, v13.16b, v14.16b
	bcax	v15.16b, v14.16b, v10.16b, v13.16b
	bcax	v3.16b, v13.16b, v12.16b, v10.16b
	bcax	v5.16b, v10.16b, v25.16b, v12.16b
	bcax	v0.16b, v12.16b, v14.16b, v25.16b
	bcax	v25.16b, v9.16b, v23.16b, v29.16b
	bcax	v14.16b, v29.16b, v19.16b, v23.16b
	bcax	v13.16b, v23.16b, v27.16b, v19.16b
	bcax	v10.16b, v19.16b, v9.16b, v27.16b
	bcax	v12.16b, v27.16b, v29.16b, v9.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v11.16b, v11.16b, v30.16b
	/* Round 6 */
	eor3	v9.16b, v11.16b, v22.16b, v8.16b
	eor3	v29.16b, v4.16b, v6.16b, v16.16b
	eor3	v23.16b, v24.16b, v1.16b, v26.16b
	eor3	v19.16b, v18.16b, v21.16b, v28.16b
	eor3	v27.16b, v2.16b, v7.16b, v17.16b
	eor3	v9.16b, v9.16b, v20.16b, v25.16b
	eor3	v29.16b, v29.16b, v15.16b, v14.16b
	eor3	v23.16b, v23.16b, v3.16b, v13.16b
	eor3	v19.16b, v19.16b, v5.16b, v10.16b
	eor3	v27.16b, v27.16b, v0.16b, v12.16b
	rax1	v30.2d, v27.2d, v29.2d
	rax1	v31.2d, v9.2d, v23.2d
	rax1	v9.2d, v19.2d, v9.2d
	rax1	v19.2d, v29.2d, v19.2d
	rax1	v29.2d, v23.2d, v27.2d
	eor	v11.16b, v11.16b, v30.16b
	xar	v4.2d, v4.2d, v31.2d, #63
	xar	v24.2d, v24.2d, v19.2d, #2
	xar	v18.2d, v18.2d, v29.2d, #36
	xar	v2.2d, v2.2d, v9.2d, #37
	xar	v22.2d, v22.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v1.2d, v1.2d, v19.2d, #58
	xar	v21.2d, v21.2d, v29.2d, #9
	xar	v7.2d, v7.2d, v9.2d, #44
	xar	v8.2d, v8.2d, v30.2d, #61
	xar	v16.2d, v16.2d, v31.2d, #54
	xar	v26.2d, v26.2d, v19.2d, #21
	xar	v28.2d, v28.2d, v29.2d, #39
	xar	v17.2d, v17.2d, v9.2d, #25
	xar	v20.2d, v20.2d, v30.2d, #23
	xar	v15.2d, v15.2d, v31.2d, #19
	xar	v3.2d, v3.2d, v19.2d, #49
	xar	v5.2d, v5.2d, v29.2d, #43
	xar	v0.2d, v0.2d, v9.2d, #56
	xar	v25.2d, v25.2d, v30.2d, #46
	xar	v14.2d, v14.2d, v31.2d, #62
	xar	v13.2d, v13.2d, v19.2d, #3
	xar	v10.2d, v10.2d, v29.2d, #8
	xar	v12.2d, v12.2d, v9.2d, #50
	bcax	v9.16b, v11.16b, v26.16b, v6.16b
	bcax	v29.16b, v6.16b, v5.16b, v26.16b
	bcax	v23.16b, v26.16b, v12.16b, v5.16b
	bcax	v19.16b, v5.16b, v11.16b, v12.16b
	bcax	v27.16b, v12.16b, v6.16b, v11.16b
	bcax	v11.16b, v18.16b, v8.16b, v7.16b
	bcax	v6.16b, v7.16b, v15.16b, v8.16b
	bcax	v26.16b, v8.16b, v13.16b, v15.16b
	bcax	v5.16b, v15.16b, v18.16b, v13.16b
	bcax	v12.16b, v13.16b, v7.16b, v18.16b
	bcax	v18.16b, v4.16b, v28.16b, v1.16b
	bcax	v7.16b, v1.16b, v0.16b, v28.16b
	bcax	v8.16b, v28.16b, v25.16b, v0.16b
	bcax	v15.16b, v0.16b, v4.16b, v25.16b
	bcax	v13.16b, v25.16b, v1.16b, v4.16b
	bcax	v4.16b, v2.16b, v16.16b, v22.16b
	bcax	v1.16b, v22.16b, v3.16b, v16.16b
	bcax	v28.16b, v16.16b, v10.16b, v3.16b
	bcax	v0.16b, v3.16b, v2.16b, v10.16b
	bcax	v25.16b, v10.16b, v22.16b, v2.16b
	bcax	v2.16b, v24.16b, v17.16b, v21.16b
	bcax	v22.16b, v21.16b, v20.16b, v17.16b
	bcax	v16.16b, v17.16b, v14.16b, v20.16b
	bcax	v3.16b, v20.16b, v24.16b, v14.16b
	bcax	v10.16b, v14.16b, v21.16b, v24.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v9.16b, v9.16b, v30.16b
	/* Round 7 */
	eor3	v24.16b, v9.16b, v11.16b, v18.16b
	eor3	v21.16b, v29.16b, v6.16b, v7.16b
	eor3	v17.16b, v23.16b, v26.16b, v8.16b
	eor3	v20.16b, v19.16b, v5.16b, v15.16b
	eor3	v14.16b, v27.16b, v12.16b, v13.16b
	eor3	v24.16b, v24.16b, v4.16b, v2.16b
	eor3	v21.16b, v21.16b, v1.16b, v22.16b
	eor3	v17.16b, v17.16b, v28.16b, v16.16b
	eor3	v20.16b, v20.16b, v0.16b, v3.16b
	eor3	v14.16b, v14.16b, v25.16b, v10.16b
	rax1	v30.2d, v14.2d, v21.2d
	rax1	v31.2d, v24.2d, v17.2d
	rax1	v24.2d, v20.2d, v24.2d
	rax1	v20.2d, v21.2d, v20.2d
	rax1	v21.2d, v17.2d, v14.2d
	eor	v9.16b, v9.16b, v30.16b
	xar	v29.2d, v29.2d, v31.2d, #63
	xar	v23.2d, v23.2d, v20.2d, #2
	xar	v19.2d, v19.2d, v21.2d, #36
	xar	v27.2d, v27.2d, v24.2d, #37
	xar	v11.2d, v11.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v26.2d, v26.2d, v20.2d, #58
	xar	v5.2d, v5.2d, v21.2d, #9
	xar	v12.2d, v12.2d, v24.2d, #44
	xar	v18.2d, v18.2d, v30.2d, #61
	xar	v7.2d, v7.2d, v31.2d, #54
	xar	v8.2d, v8.2d, v20.2d, #21
	xar	v15.2d, v15.2d, v21.2d, #39
	xar	v13.2d, v13.2d, v24.2d, #25
	xar	v4.2d, v4.2d, v30.2d, #23
	xar	v1.2d, v1.2d, v31.2d, #19
	xar	v28.2d, v28.2d, v20.2d, #49
	xar	v0.2d, v0.2d, v21.2d, #43
	xar	v25.2d, v25.2d, v24.2d, #56
	xar	v2.2d, v2.2d, v30.2d, #46
	xar	v22.2d, v22.2d, v31.2d, #62
	xar	v16.2d, v16.2d, v20.2d, #3
	xar	v3.2d, v3.2d, v21.2d, #8
	xar	v10.2d, v10.2d, v24.2d, #50
	bcax	v24.16b, v9.16b, v8.16b, v6.16b
	bcax	v21.16b, v6.16b, v0.16b, v8.16b
	bcax	v17.16b, v8.16b, v10.16b, v0.16b
	bcax	v20.16b, v0.16b, v9.16b, v10.16b
	bcax	v14.16b, v10.16b, v6.16b, v9.16b
	bcax	v9.16b, v19.16b, v18.16b, v12.16b
	bcax	v6.16b, v12.16b, v1.16b, v18.16b
	bcax	v8.16b, v18.16b, v16.16b, v1.16b
	bcax	v0.16b, v1.16b, v19.16b, v16.16b
	bcax	v10.16b, v16.16b, v12.16b, v19.16b
	bcax	v19.16b, v29.16b, v15.16b, v26.16b
	bcax	v12.16b, v26.16b, v25.16b, v15.16b
	bcax	v18.16b, v15.16b, v2.16b, v25.16b
	bcax	v1.16b, v25.16b, v29.16b, v2.16b
	bcax	v16.16b, v2.16b, v26.16b, v29.16b
	bcax	v29.16b, v27.16b, v7.16b, v11.16b
	bcax	v26.16b, v11.16b, v28.16b, v7.16b
	bcax	v15.16b, v7.16b, v3.16b, v28.16b
	bcax	v25.16b, v28.16b, v27.16b, v3.16b
	bcax	v2.16b, v3.16b, v11.16b, v27.16b
	bcax	v27.16b, v23.16b, v13.16b, v5.16b
	bcax	v11.16b, v5.16b, v4.16b, v13.16b
	bcax	v7.16b, v13.16b, v22.16b, v4.16b
	bcax	v28.16b, v4.16b, v23.16b, v22.16b
	bcax	v3.16b, v22.16b, v5.16b, v23.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v24.16b, v24.16b, v30.16b
	/* Round 8 */
	eor3	v23.16b, v24.16b, v9.16b, v19.16b
	eor3	v5.16b, v21.16b, v6.16b, v12.16b
	eor3	v13.16b, v17.16b, v8.16b, v18.16b
	eor3	v4.16b, v20.16b, v0.16b, v1.16b
	eor3	v22.16b, v14.16b, v10.16b, v16.16b
	eor3	v23.16b, v23.16b, v29.16b, v27.16b
	eor3	v5.16b, v5.16b, v26.16b, v11.16b
	eor3	v13.16b, v13.16b, v15.16b, v7.16b
	eor3	v4.16b, v4.16b, v25.16b, v28.16b
	eor3	v22.16b, v22.16b, v2.16b, v3.16b
	rax1	v30.2d, v22.2d, v5.2d
	rax1	v31.2d, v23.2d, v13.2d
	rax1	v23.2d, v4.2d, v23.2d
	rax1	v4.2d, v5.2d, v4.2d
	rax1	v5.2d, v13.2d, v22.2d
	eor	v24.16b, v24.16b, v30.16b
	xar	v21.2d, v21.2d, v31.2d, #63
	xar	v17.2d, v17.2d, v4.2d, #2
	xar	v20.2d, v20.2d, v5.2d, #36
	xar	v14.2d, v14.2d, v23.2d, #37
	xar	v9.2d, v9.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v8.2d, v8.2d, v4.2d, #58
	xar	v0.2d, v0.2d, v5.2d, #9
	xar	v10.2d, v10.2d, v23.2d, #44
	xar	v19.2d, v19.2d, v30.2d, #61
	xar	v12.2d, v12.2d, v31.2d, #54
	xar	v18.2d, v18.2d, v4.2d, #21
	xar	v1.2d, v1.2d, v5.2d, #39
	xar	v16.2d, v16.2d, v23.2d, #25
	xar	v29.2d, v29.2d, v30.2d, #23
	xar	v26.2d, v26.2d, v31.2d, #19
	xar	v15.2d, v15.2d, v4.2d, #49
	xar	v25.2d, v25.2d, v5.2d, #43
	xar	v2.2d, v2.2d, v23.2d, #56
	xar	v27.2d, v27.2d, v30.2d, #46
	xar	v11.2d, v11.2d, v31.2d, #62
	xar	v7.2d, v7.2d, v4.2d, #3
	xar	v28.2d, v28.2d, v5.2d, #8
	xar	v3.2d, v3.2d, v23.2d, #50
	bcax	v23.16b, v24.16b, v18.16b, v6.16b
	bcax	v5.16b, v6.16b, v25.16b, v18.16b
	bcax	v13.16b, v18.16b, v3.16b, v25.16b
	bcax	v4.16b, v25.16b, v24.16b, v3.16b
	bcax	v22.16b, v3.16b, v6.16b, v24.16b
	bcax	v24.16b, v20.16b, v19.16b, v10.16b
	bcax	v6.16b, v10.16b, v26.16b, v19.16b
	bcax	v18.16b, v19.16b, v7.16b, v26.16b
	bcax	v25.16b, v26.16b, v20.16b, v7.16b
	bcax	v3.16b, v7.16b, v10.16b, v20.16b
	bcax	v20.16b, v21.16b, v1.16b, v8.16b
	bcax	v10.16b, v8.16b, v2.16b, v1.16b
	bcax	v19.16b, v1.16b, v27.16b, v2.16b
	bcax	v26.16b, v2.16b, v21.16b, v27.16b
	bcax	v7.16b, v27.16b, v8.16b, v21.16b
	bcax	v21.16b, v14.16b, v12.16b, v9.16b
	bcax	v8.16b, v9.16b, v15.16b, v12.16b
	bcax	v1.16b, v12.16b, v28.16b, v15.16b
	bcax	v2.16b, v15.16b, v14.16b, v28.16b
	bcax	v27.16b, v28.16b, v9.16b, v14.16b
	bcax	v14.16b, v17.16b, v16.16b, v0.16b
	bcax	v9.16b, v0.16b, v29.16b, v16.16b
	bcax	v12.16b, v16.16b, v11.16b, v29.16b
	bcax	v15.16b, v29.16b, v17.16b, v11.16b
	bcax	v28.16b, v11.16b, v0.16b, v17.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v23.16b, v23.16b, v30.16b
	/* Round 9 */
	eor3	v17.16b, v23.16b, v24.16b, v20.16b
	eor3	v0.16b, v5.16b, v6.16b, v10.16b
	eor3	v16.16b, v13.16b, v18.16b, v19.16b
	eor3	v29.16b, v4.16b, v25.16b, v26.16b
	eor3	v11.16b, v22.16b, v3.16b, v7.16b
	eor3	v17.16b, v17.16b, v21.16b, v14.16b
	eor3	v0.16b, v0.16b, v8.16b, v9.16b
	eor3	v16.16b, v16.16b, v1.16b, v12.16b
	eor3	v29.16b, v29.16b, v2.16b, v15.16b
	eor3	v11.16b, v11.16b, v27.16b, v28.16b
	rax1	v30.2d, v11.2d, v0.2d
	rax1	v31.2d, v17.2d, v16.2d
	rax1	v17.2d, v29.2d, v17.2d
	rax1	v29.2d, v0.2d, v29.2d
	rax1	v0.2d, v16.2d, v11.2d
	eor	v23.16b, v23.16b, v30.16b
	xar	v5.2d, v5.2d, v31.2d, #63
	xar	v13.2d, v13.2d, v29.2d, #2
	xar	v4.2d, v4.2d, v0.2d, #36
	xar	v22.2d, v22.2d, v17.2d, #37
	xar	v24.2d, v24.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v18.2d, v18.2d, v29.2d, #58
	xar	v25.2d, v25.2d, v0.2d, #9
	xar	v3.2d, v3.2d, v17.2d, #44
	xar	v20.2d, v20.2d, v30.2d, #61
	xar	v10.2d, v10.2d, v31.2d, #54
	xar	v19.2d, v19.2d, v29.2d, #21
	xar	v26.2d, v26.2d, v0.2d, #39
	xar	v7.2d, v7.2d, v17.2d, #25
	xar	v21.2d, v21.2d, v30.2d, #23
	xar	v8.2d, v8.2d, v31.2d, #19
	xar	v1.2d, v1.2d, v29.2d, #49
	xar	v2.2d, v2.2d, v0.2d, #43
	xar	v27.2d, v27.2d, v17.2d, #56
	xar	v14.2d, v14.2d, v30.2d, #46
	xar	v9.2d, v9.2d, v31.2d, #62
	xar	v12.2d, v12.2d, v29.2d, #3
	xar	v15.2d, v15.2d, v0.2d, #8
	xar	v28.2d, v28.2d, v17.2d, #50
	bcax	v17.16b, v23.16b, v19.16b, v6.16b
	bcax	v0.16b, v6.16b, v2.16b, v19.16b
	bcax	v16.16b, v19.16b, v28.16b, v2.16b
	bcax	v29.16b, v2.16b, v23.16b, v28.16b
	bcax	v11.16b, v28.16b, v6.16b, v23.16b
	bcax	v23.16b, v4.16b, v20.16b, v3.16b
	bcax	v6.16b, v3.16b, v8.16b, v20.16b
	bcax	v19.16b, v20.16b, v12.16b, v8.16b
	bcax	v2.16b, v8.16b, v4.16b, v12.16b
	bcax	v28.16b, v12.16b, v3.16b, v4.16b
	bcax	v4.16b, v5.16b, v26.16b, v18.16b
	bcax	v3.16b, v18.16b, v27.16b, v26.16b
	bcax	v20.16b, v26.16b, v14.16b, v27.16b
	bcax	v8.16b, v27.16b, v5.16b, v14.16b
	bcax	v12.16b, v14.16b, v18.16b, v5.16b
	bcax	v5.16b, v22.16b, v10.16b, v24.16b
	bcax	v18.16b, v24.16b, v1.16b, v10.16b
	bcax	v26.16b, v10.16b, v15.16b, v1.16b
	bcax	v27.16b, v1.16b, v22.16b, v15.16b
	bcax	v14.16b, v15.16b, v24.16b, v22.16b
	bcax	v22.16b, v13.16b, v7.16b, v25.16b
	bcax	v24.16b, v25.16b, v21.16b, v7.16b
	bcax	v10.16b, v7.16b, v9.16b, v21.16b
	bcax	v1.16b, v21.16b, v13.16b, v9.16b
	bcax	v15.16b, v9.16b, v25.16b, v13.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v17.16b, v17.16b, v30.16b
	/* Round 10 */
	eor3	v13.16b, v17.16b, v23.16b, v4.16b
	eor3	v25.16b, v0.16b, v6.16b, v3.16b
	eor3	v7.16b, v16.16b, v19.16b, v20.16b
	eor3	v21.16b, v29.16b, v2.16b, v8.16b
	eor3	v9.16b, v11.16b, v28.16b, v12.16b
	eor3	v13.16b, v13.16b, v5.16b, v22.16b
	eor3	v25.16b, v25.16b, v18.16b, v24.16b
	eor3	v7.16b, v7.16b, v26.16b, v10.16b
	eor3	v21.16b, v21.16b, v27.16b, v1.16b
	eor3	v9.16b, v9.16b, v14.16b, v15.16b
	rax1	v30.2d, v9.2d, v25.2d
	rax1	v31.2d, v13.2d, v7.2d
	rax1	v13.2d, v21.2d, v13.2d
	rax1	v21.2d, v25.2d, v21.2d
	rax1	v25.2d, v7.2d, v9.2d
	eor	v17.16b, v17.16b, v30.16b
	xar	v0.2d, v0.2d, v31.2d, #63
	xar	v16.2d, v16.2d, v21.2d, #2
	xar	v29.2d, v29.2d, v25.2d, #36
	xar	v11.2d, v11.2d, v13.2d, #37
	xar	v23.2d, v23.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v19.2d, v19.2d, v21.2d, #58
	xar	v2.2d, v2.2d, v25.2d, #9
	xar	v28.2d, v28.2d, v13.2d, #44
	xar	v4.2d, v4.2d, v30.2d, #61
	xar	v3.2d, v3.2d, v31.2d, #54
	xar	v20.2d, v20.2d, v21.2d, #21
	xar	v8.2d, v8.2d, v25.2d, #39
	xar	v12.2d, v12.2d, v13.2d, #25
	xar	v5.2d, v5.2d, v30.2d, #23
	xar	v18.2d, v18.2d, v31.2d, #19
	xar	v26.2d, v26.2d, v21.2d, #49
	xar	v27.2d, v27.2d, v25.2d, #43
	xar	v14.2d, v14.2d, v13.2d, #56
	xar	v22.2d, v22.2d, v30.2d, #46
	xar	v24.2d, v24.2d, v31.2d, #62
	xar	v10.2d, v10.2d, v21.2d, #3
	xar	v1.2d, v1.2d, v25.2d, #8
	xar	v15.2d, v15.2d, v13.2d, #50
	bcax	v13.16b, v17.16b, v20.16b, v6.16b
	bcax	v25.16b, v6.16b, v27.16b, v20.16b
	bcax	v7.16b, v20.16b, v15.16b, v27.16b
	bcax	v21.16b, v27.16b, v17.16b, v15.16b
	bcax	v9.16b, v15.16b, v6.16b, v17.16b
	bcax	v17.16b, v29.16b, v4.16b, v28.16b
	bcax	v6.16b, v28.16b, v18.16b, v4.16b
	bcax	v20.16b, v4.16b, v10.16b, v18.16b
	bcax	v27.16b, v18.16b, v29.16b, v10.16b
	bcax	v15.16b, v10.16b, v28.16b, v29.16b
	bcax	v29.16b, v0.16b, v8.16b, v19.16b
	bcax	v28.16b, v19.16b, v14.16b, v8.16b
	bcax	v4.16b, v8.16b, v22.16b, v14.16b
	bcax	v18.16b, v14.16b, v0.16b, v22.16b
	bcax	v10.16b, v22.16b, v19.16b, v0.16b
	bcax	v0.16b, v11.16b, v3.16b, v23.16b
	bcax	v19.16b, v23.16b, v26.16b, v3.16b
	bcax	v8.16b, v3.16b, v1.16b, v26.16b
	bcax	v14.16b, v26.16b, v11.16b, v1.16b
	bcax	v22.16b, v1.16b, v23.16b, v11.16b
	bcax	v11.16b, v16.16b, v12.16b, v2.16b
	bcax	v23.16b, v2.16b, v5.16b, v12.16b
	bcax	v3.16b, v12.16b, v24.16b, v5.16b
	bcax	v26.16b, v5.16b, v16.16b, v24.16b
	bcax	v1.16b, v24.16b, v2.16b, v16.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v13.16b, v13.16b, v30.16b
	/* Round 11 */
	eor3	v16.16b, v13.16b, v17.16b, v29.16b
	eor3	v2.16b, v25.16b, v6.16b, v28.16b
	eor3	v12.16b, v7.16b, v20.16b, v4.16b
	eor3	v5.16b, v21.16b, v27.16b, v18.16b
	eor3	v24.16b, v9.16b, v15.16b, v10.16b
	eor3	v16.16b, v16.16b, v0.16b, v11.16b
	eor3	v2.16b, v2.16b, v19.16b, v23.16b
	eor3	v12.16b, v12.16b, v8.16b, v3.16b
	eor3	v5.16b, v5.16b, v14.16b, v26.16b
	eor3	v24.16b, v24.16b, v22.16b, v1.16b
	rax1	v30.2d, v24.2d, v2.2d
	rax1	v31.2d, v16.2d, v12.2d
	rax1	v16.2d, v5.2d, v16.2d
	rax1	v5.2d, v2.2d, v5.2d
	rax1	v2.2d, v12.2d, v24.2d
	eor	v13.16b, v13.16b, v30.16b
	xar	v25.2d, v25.2d, v31.2d, #63
	xar	v7.2d, v7.2d, v5.2d, #2
	xar	v21.2d, v21.2d, v2.2d, #36
	xar	v9.2d, v9.2d, v16.2d, #37
	xar	v17.2d, v17.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v20.2d, v20.2d, v5.2d, #58
	xar	v27.2d, v27.2d, v2.2d, #9
	xar	v15.2d, v15.2d, v16.2d, #44
	xar	v29.2d, v29.2d, v30.2d, #61
	xar	v28.2d, v28.2d, v31.2d, #54
	xar	v4.2d, v4.2d, v5.2d, #21
	xar	v18.2d, v18.2d, v2.2d, #39
	xar	v10.2d, v10.2d, v16.2d, #25
	xar	v0.2d, v0.2d, v30.2d, #23
	xar	v19.2d, v19.2d, v31.2d, #19
	xar	v8.2d, v8.2d, v5.2d, #49
	xar	v14.2d, v14.2d, v2.2d, #43
	xar	v22.2d, v22.2d, v16.2d, #56
	xar	v11.2d, v11.2d, v30.2d, #46
	xar	v23.2d, v23.2d, v31.2d, #62
	xar	v3.2d, v3.2d, v5.2d, #3
	xar	v26.2d, v26.2d, v2.2d, #8
	xar	v1.2d, v1.2d, v16.2d, #50
	bcax	v16.16b, v13.16b, v4.16b, v6.16b
	bcax	v2.16b, v6.16b, v14.16b, v4.16b
	bcax	v12.16b, v4.16b, v1.16b, v14.16b
	bcax	v5.16b, v14.16b, v13.16b, v1.16b
	bcax	v24.16b, v1.16b, v6.16b, v13.16b
	bcax	v13.16b, v21.16b, v29.16b, v15.16b
	bcax	v6.16b, v15.16b, v19.16b, v29.16b
	bcax	v4.16b, v29.16b, v3.16b, v19.16b
	bcax	v14.16b, v19.16b, v21.16b, v3.16b
	bcax	v1.16b, v3.16b, v15.16b, v21.16b
	bcax	v21.16b, v25.16b, v18.16b, v20.16b
	bcax	v15.16b, v20.16b, v22.16b, v18.16b
	bcax	v29.16b, v18.16b, v11.16b, v22.16b
	bcax	v19.16b, v22.16b, v25.16b, v11.16b
	bcax	v3.16b, v11.16b, v20.16b, v25.16b
	bcax	v25.16b, v9.16b, v28.16b, v17.16b
	bcax	v20.16b, v17.16b, v8.16b, v28.16b
	bcax	v18.16b, v28.16b, v26.16b, v8.16b
	bcax	v22.16b, v8.16b, v9.16b, v26.16b
	bcax	v11.16b, v26.16b, v17.16b, v9.16b
	bcax	v9.16b, v7.16b, v10.16b, v27.16b
	bcax	v17.16b, v27.16b, v0.16b, v10.16b
	bcax	v28.16b, v10.16b, v23.16b, v0.16b
	bcax	v8.16b, v0.16b, v7.16b, v23.16b
	bcax	v26.16b, v23.16b, v27.16b, v7.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v16.16b, v16.16b, v30.16b
	/* Round 12 */
	eor3	v7.16b, v16.16b, v13.16b, v21.16b
	eor3	v27.16b, v2.16b, v6.16b, v15.16b
	eor3	v10.16b, v12.16b, v4.16b, v29.16b
	eor3	v0.16b, v5.16b, v14.16b, v19.16b
	eor3	v23.16b, v24.16b, v1.16b, v3.16b
	eor3	v7.16b, v7.16b, v25.16b, v9.16b
	eor3	v27.16b, v27.16b, v20.16b, v17.16b
	eor3	v10.16b, v10.16b, v18.16b, v28.16b
	eor3	v0.16b, v0.16b, v22.16b, v8.16b
	eor3	v23.16b, v23.16b, v11.16b, v26.16b
	rax1	v30.2d, v23.2d, v27.2d
	rax1	v31.2d, v7.2d, v10.2d
	rax1	v7.2d, v0.2d, v7.2d
	rax1	v0.2d, v27.2d, v0.2d
	rax1	v27.2d, v10.2d, v23.2d
	eor	v16.16b, v16.16b, v30.16b
	xar	v2.2d, v2.2d, v31.2d, #63
	xar	v12.2d, v12.2d, v0.2d, #2
	xar	v5.2d, v5.2d, v27.2d, #36
	xar	v24.2d, v24.2d, v7.2d, #37
	xar	v13.2d, v13.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v4.2d, v4.2d, v0.2d, #58
	xar	v14.2d, v14.2d, v27.2d, #9
	xar	v1.2d, v1.2d, v7.2d, #44
	xar	v21.2d, v21.2d, v30.2d, #61
	xar	v15.2d, v15.2d, v31.2d, #54
	xar	v29.2d, v29.2d, v0.2d, #21
	xar	v19.2d, v19.2d, v27.2d, #39
	xar	v3.2d, v3.2d, v7.2d, #25
	xar	v25.2d, v25.2d, v30.2d, #23
	xar	v20.2d, v20.2d, v31.2d, #19
	xar	v18.2d, v18.2d, v0.2d, #49
	xar	v22.2d, v22.2d, v27.2d, #43
	xar	v11.2d, v11.2d, v7.2d, #56
	xar	v9.2d, v9.2d, v30.2d, #46
	xar	v17.2d, v17.2d, v31.2d, #62
	xar	v28.2d, v28.2d, v0.2d, #3
	xar	v8.2d, v8.2d, v27.2d, #8
	xar	v26.2d, v26.2d, v7.2d, #50
	bcax	v7.16b, v16.16b, v29.16b, v6.16b
	bcax	v27.16b, v6.16b, v22.16b, v29.16b
	bcax	v10.16b, v29.16b, v26.16b, v22.16b
	bcax	v0.16b, v22.16b, v16.16b, v26.16b
	bcax	v23.16b, v26.16b, v6.16b, v16.16b
	bcax	v16.16b, v5.16b, v21.16b, v1.16b
	bcax	v6.16b, v1.16b, v20.16b, v21.16b
	bcax	v29.16b, v21.16b, v28.16b, v20.16b
	bcax	v22.16b, v20.16b, v5.16b, v28.16b
	bcax	v26.16b, v28.16b, v1.16b, v5.16b
	bcax	v5.16b, v2.16b, v19.16b, v4.16b
	bcax	v1.16b, v4.16b, v11.16b, v19.16b
	bcax	v21.16b, v19.16b, v9.16b, v11.16b
	bcax	v20.16b, v11.16b, v2.16b, v9.16b
	bcax	v28.16b, v9.16b, v4.16b, v2.16b
	bcax	v2.16b, v24.16b, v15.16b, v13.16b
	bcax	v4.16b, v13.16b, v18.16b, v15.16b
	bcax	v19.16b, v15.16b, v8.16b, v18.16b
	bcax	v11.16b, v18.16b, v24.16b, v8.16b
	bcax	v9.16b, v8.16b, v13.16b, v24.16b
	bcax	v24.16b, v12.16b, v3.16b, v14.16b
	bcax	v13.16b, v14.16b, v25.16b, v3.16b
	bcax	v15.16b, v3.16b, v17.16b, v25.16b
	bcax	v18.16b, v25.16b, v12.16b, v17.16b
	bcax	v8.16b, v17.16b, v14.16b, v12.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v7.16b, v7.16b, v30.16b
	/* Round 13 */
	eor3	v12.16b, v7.16b, v16.16b, v5.16b
	eor3	v14.16b, v27.16b, v6.16b, v1.16b
	eor3	v3.16b, v10.16b, v29.16b, v21.16b
	eor3	v25.16b, v0.16b, v22.16b, v20.16b
	eor3	v17.16b, v23.16b, v26.16b, v28.16b
	eor3	v12.16b, v12.16b, v2.16b, v24.16b
	eor3	v14.16b, v14.16b, v4.16b, v13.16b
	eor3	v3.16b, v3.16b, v19.16b, v15.16b
	eor3	v25.16b, v25.16b, v11.16b, v18.16b
	eor3	v17.16b, v17.16b, v9.16b, v8.16b
	rax1	v30.2d, v17.2d, v14.2d
	rax1	v31.2d, v12.2d, v3.2d
	rax1	v12.2d, v25.2d, v12.2d
	rax1	v25.2d, v14.2d, v25.2d
	rax1	v14.2d, v3.2d, v17.2d
	eor	v7.16b, v7.16b, v30.16b
	xar	v27.2d, v27.2d, v31.2d, #63
	xar	v10.2d, v10.2d, v25.2d, #2
	xar	v0.2d, v0.2d, v14.2d, #36
	xar	v23.2d, v23.2d, v12.2d, #37
	xar	v16.2d, v16.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v29.2d, v29.2d, v25.2d, #58
	xar	v22.2d, v22.2d, v14.2d, #9
	xar	v26.2d, v26.2d, v12.2d, #44
	xar	v5.2d, v5.2d, v30.2d, #61
	xar	v1.2d, v1.2d, v31.2d, #54
	xar	v21.2d, v21.2d, v25.2d, #21
	xar	v20.2d, v20.2d, v14.2d, #39
	xar	v28.2d, v28.2d, v12.2d, #25
	xar	v2.2d, v2.2d, v30.2d, #23
	xar	v4.2d, v4.2d, v31.2d, #19
	xar	v19.2d, v19.2d, v25.2d, #49
	xar	v11.2d, v11.2d, v14.2d, #43
	xar	v9.2d, v9.2d, v12.2d, #56
	xar	v24.2d, v24.2d, v30.2d, #46
	xar	v13.2d, v13.2d, v31.2d, #62
	xar	v15.2d, v15.2d, v25.2d, #3
	xar	v18.2d, v18.2d, v14.2d, #8
	xar	v8.2d, v8.2d, v12.2d, #50
	bcax	v12.16b, v7.16b, v21.16b, v6.16b
	bcax	v14.16b, v6.16b, v11.16b, v21.16b
	bcax	v3.16b, v21.16b, v8.16b, v11.16b
	bcax	v25.16b, v11.16b, v7.16b, v8.16b
	bcax	v17.16b, v8.16b, v6.16b, v7.16b
	bcax	v7.16b, v0.16b, v5.16b, v26.16b
	bcax	v6.16b, v26.16b, v4.16b, v5.16b
	bcax	v21.16b, v5.16b, v15.16b, v4.16b
	bcax	v11.16b, v4.16b, v0.16b, v15.16b
	bcax	v8.16b, v15.16b, v26.16b, v0.16b
	bcax	v0.16b, v27.16b, v20.16b, v29.16b
	bcax	v26.16b, v29.16b, v9.16b, v20.16b
	bcax	v5.16b, v20.16b, v24.16b, v9.16b
	bcax	v4.16b, v9.16b, v27.16b, v24.16b
	bcax	v15.16b, v24.16b, v29.16b, v27.16b
	bcax	v27.16b, v23.16b, v1.16b, v16.16b
	bcax	v29.16b, v16.16b, v19.16b, v1.16b
	bcax	v20.16b, v1.16b, v18.16b, v19.16b
	bcax	v9.16b, v19.16b, v23.16b, v18.16b
	bcax	v24.16b, v18.16b, v16.16b, v23.16b
	bcax	v23.16b, v10.16b, v28.16b, v22.16b
	bcax	v16.16b, v22.16b, v2.16b, v28.16b
	bcax	v1.16b, v28.16b, v13.16b, v2.16b
	bcax	v19.16b, v2.16b, v10.16b, v13.16b
	bcax	v18.16b, v13.16b, v22.16b, v10.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v12.16b, v12.16b, v30.16b
	/* Round 14 */
	eor3	v10.16b, v12.16b, v7.16b, v0.16b
	eor3	v22.16b, v14.16b, v6.16b, v26.16b
	eor3	v28.16b, v3.16b, v21.16b, v5.16b
	eor3	v2.16b, v25.16b, v11.16b, v4.16b
	eor3	v13.16b, v17.16b, v8.16b, v15.16b
	eor3	v10.16b, v10.16b, v27.16b, v23.16b
	eor3	v22.16b, v22.16b, v29.16b, v16.16b
	eor3	v28.16b, v28.16b, v20.16b, v1.16b
	eor3	v2.16b, v2.16b, v9.16b, v19.16b
	eor3	v13.16b, v13.16b, v24.16b, v18.16b
	rax1	v30.2d, v13.2d, v22.2d
	rax1	v31.2d, v10.2d, v28.2d
	rax1	v10.2d, v2.2d, v10.2d
	rax1	v2.2d, v22.2d, v2.2d
	rax1	v22.2d, v28.2d, v13.2d
	eor	v12.16b, v12.16b, v30.16b
	xar	v14.2d, v14.2d, v31.2d, #63
	xar	v3.2d, v3.2d, v2.2d, #2
	xar	v25.2d, v25.2d, v22.2d, #36
	xar	v17.2d, v17.2d, v10.2d, #37
	xar	v7.2d, v7.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v21.2d, v21.2d, v2.2d, #58
	xar	v11.2d, v11.2d, v22.2d, #9
	xar	v8.2d, v8.2d, v10.2d, #44
	xar	v0.2d, v0.2d, v30.2d, #61
	xar	v26.2d, v26.2d, v31.2d, #54
	xar	v5.2d, v5.2d, v2.2d, #21
	xar	v4.2d, v4.2d, v22.2d, #39
	xar	v15.2d, v15.2d, v10.2d, #25
	xar	v27.2d, v27.2d, v30.2d, #23
	xar	v29.2d, v29.2d, v31.2d, #19
	xar	v20.2d, v20.2d, v2.2d, #49
	xar	v9.2d, v9.2d, v22.2d, #43
	xar	v24.2d, v24.2d, v10.2d, #56
	xar	v23.2d, v23.2d, v30.2d, #46
	xar	v16.2d, v16.2d, v31.2d, #62
	xar	v1.2d, v1.2d, v2.2d, #3
	xar	v19.2d, v19.2d, v22.2d, #8
	xar	v18.2d, v18.2d, v10.2d, #50
	bcax	v10.16b, v12.16b, v5.16b, v6.16b
	bcax	v22.16b, v6.16b, v9.16b, v5.16b
	bcax	v28.16b, v5.16b, v18.16b, v9.16b
	bcax	v2.16b, v9.16b, v12.16b, v18.16b
	bcax	v13.16b, v18.16b, v6.16b, v12.16b
	bcax	v12.16b, v25.16b, v0.16b, v8.16b
	bcax	v6.16b, v8.16b, v29.16b, v0.16b
	bcax	v5.16b, v0.16b, v1.16b, v29.16b
	bcax	v9.16b, v29.16b, v25.16b, v1.16b
	bcax	v18.16b, v1.16b, v8.16b, v25.16b
	bcax	v25.16b, v14.16b, v4.16b, v21.16b
	bcax	v8.16b, v21.16b, v24.16b, v4.16b
	bcax	v0.16b, v4.16b, v23.16b, v24.16b
	bcax	v29.16b, v24.16b, v14.16b, v23.16b
	bcax	v1.16b, v23.16b, v21.16b, v14.16b
	bcax	v14.16b, v17.16b, v26.16b, v7.16b
	bcax	v21.16b, v7.16b, v20.16b, v26.16b
	bcax	v4.16b, v26.16b, v19.16b, v20.16b
	bcax	v24.16b, v20.16b, v17.16b, v19.16b
	bcax	v23.16b, v19.16b, v7.16b, v17.16b
	bcax	v17.16b, v3.16b, v15.16b, v11.16b
	bcax	v7.16b, v11.16b, v27.16b, v15.16b
	bcax	v26.16b, v15.16b, v16.16b, v27.16b
	bcax	v20.16b, v27.16b, v3.16b, v16.16b
	bcax	v19.16b, v16.16b, v11.16b, v3.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v10.16b, v10.16b, v30.16b
	/* Round 15 */
	eor3	v3.16b, v10.16b, v12.16b, v25.16b
	eor3	v11.16b, v22.16b, v6.16b, v8.16b
	eor3	v15.16b, v28.16b, v5.16b, v0.16b
	eor3	v27.16b, v2.16b, v9.16b, v29.16b
	eor3	v16.16b, v13.16b, v18.16b, v1.16b
	eor3	v3.16b, v3.16b, v14.16b, v17.16b
	eor3	v11.16b, v11.16b, v21.16b, v7.16b
	eor3	v15.16b, v15.16b, v4.16b, v26.16b
	eor3	v27.16b, v27.16b, v24.16b, v20.16b
	eor3	v16.16b, v16.16b, v23.16b, v19.16b
	rax1	v30.2d, v16.2d, v11.2d
	rax1	v31.2d, v3.2d, v15.2d
	rax1	v3.2d, v27.2d, v3.2d
	rax1	v27.2d, v11.2d, v27.2d
	rax1	v11.2d, v15.2d, v16.2d
	eor	v10.16b, v10.16b, v30.16b
	xar	v22.2d, v22.2d, v31.2d, #63
	xar	v28.2d, v28.2d, v27.2d, #2
	xar	v2.2d, v2.2d, v11.2d, #36
	xar	v13.2d, v13.2d, v3.2d, #37
	xar	v12.2d, v12.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v5.2d, v5.2d, v27.2d, #58
	xar	v9.2d, v9.2d, v11.2d, #9
	xar	v18.2d, v18.2d, v3.2d, #44
	xar	v25.2d, v25.2d, v30.2d, #61
	xar	v8.2d, v8.2d, v31.2d, #54
	xar	v0.2d, v0.2d, v27.2d, #21
	xar	v29.2d, v29.2d, v11.2d, #39
	xar	v1.2d, v1.2d, v3.2d, #25
	xar	v14.2d, v14.2d, v30.2d, #23
	xar	v21.2d, v21.2d, v31.2d, #19
	xar	v4.2d, v4.2d, v27.2d, #49
	xar	v24.2d, v24.2d, v11.2d, #43
	xar	v23.2d, v23.2d, v3.2d, #56
	xar	v17.2d, v17.2d, v30.2d, #46
	xar	v7.2d, v7.2d, v31.2d, #62
	xar	v26.2d, v26.2d, v27.2d, #3
	xar	v20.2d, v20.2d, v11.2d, #8
	xar	v19.2d, v19.2d, v3.2d, #50
	bcax	v3.16b, v10.16b, v0.16b, v6.16b
	bcax	v11.16b, v6.16b, v24.16b, v0.16b
	bcax	v15.16b, v0.16b, v19.16b, v24.16b
	bcax	v27.16b, v24.16b, v10.16b, v19.16b
	bcax	v16.16b, v19.16b, v6.16b, v10.16b
	bcax	v10.16b, v2.16b, v25.16b, v18.16b
	bcax	v6.16b, v18.16b, v21.16b, v25.16b
	bcax	v0.16b, v25.16b, v26.16b, v21.16b
	bcax	v24.16b, v21.16b, v2.16b, v26.16b
	bcax	v19.16b, v26.16b, v18.16b, v2.16b
	bcax	v2.16b, v22.16b, v29.16b, v5.16b
	bcax	v18.16b, v5.16b, v23.16b, v29.16b
	bcax	v25.16b, v29.16b, v17.16b, v23.16b
	bcax	v21.16b, v23.16b, v22.16b, v17.16b
	bcax	v26.16b, v17.16b, v5.16b, v22.16b
	bcax	v22.16b, v13.16b, v8.16b, v12.16b
	bcax	v5.16b, v12.16b, v4.16b, v8.16b
	bcax	v29.16b, v8.16b, v20.16b, v4.16b
	bcax	v23.16b, v4.16b, v13.16b, v20.16b
	bcax	v17.16b, v20.16b, v12.16b, v13.16b
	bcax	v13.16b, v28.16b, v1.16b, v9.16b
	bcax	v12.16b, v9.16b, v14.16b, v1.16b
	bcax	v8.16b, v1.16b, v7.16b, v14.16b
	bcax	v4.16b, v14.16b, v28.16b, v7.16b
	bcax	v20.16b, v7.16b, v9.16b, v28.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v3.16b, v3.16b, v30.16b
	/* Round 16 */
	eor3	v28.16b, v3.16b, v10.16b, v2.16b
	eor3	v9.16b, v11.16b, v6.16b, v18.16b
	eor3	v1.16b, v15.16b, v0.16b, v25.16b
	eor3	v14.16b, v27.16b, v24.16b, v21.16b
	eor3	v7.16b, v16.16b, v19.16b, v26.16b
	eor3	v28.16b, v28.16b, v22.16b, v13.16b
	eor3	v9.16b, v9.16b, v5.16b, v12.16b
	eor3	v1.16b, v1.16b, v29.16b, v8.16b
	eor3	v14.16b, v14.16b, v23.16b, v4.16b
	eor3	v7.16b, v7.16b, v17.16b, v20.16b
	rax1	v30.2d, v7.2d, v9.2d
	rax1	v31.2d, v28.2d, v1.2d
	rax1	v28.2d, v14.2d, v28.2d
	rax1	v14.2d, v9.2d, v14.2d
	rax1	v9.2d, v1.2d, v7.2d
	eor	v3.16b, v3.16b, v30.16b
	xar	v11.2d, v11.2d, v31.2d, #63
	xar	v15.2d, v15.2d, v14.2d, #2
	xar	v27.2d, v27.2d, v9.2d, #36
	xar	v16.2d, v16.2d, v28.2d, #37
	xar	v10.2d, v10.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v0.2d, v0.2d, v14.2d, #58
	xar	v24.2d, v24.2d, v9.2d, #9
	xar	v19.2d, v19.2d, v28.2d, #44
	xar	v2.2d, v2.2d, v30.2d, #61
	xar	v18.2d, v18.2d, v31.2d, #54
	xar	v25.2d, v25.2d, v14.2d, #21
	xar	v21.2d, v21.2d, v9.2d, #39
	xar	v26.2d, v26.2d, v28.2d, #25
	xar	v22.2d, v22.2d, v30.2d, #23
	xar	v5.2d, v5.2d, v31.2d, #19
	xar	v29.2d, v29.2d, v14.2d, #49
	xar	v23.2d, v23.2d, v9.2d, #43
	xar	v17.2d, v17.2d, v28.2d, #56
	xar	v13.2d, v13.2d, v30.2d, #46
	xar	v12.2d, v12.2d, v31.2d, #62
	xar	v8.2d, v8.2d, v14.2d, #3
	xar	v4.2d, v4.2d, v9.2d, #8
	xar	v20.2d, v20.2d, v28.2d, #50
	bcax	v28.16b, v3.16b, v25.16b, v6.16b
	bcax	v9.16b, v6.16b, v23.16b, v25.16b
	bcax	v1.16b, v25.16b, v20.16b, v23.16b
	bcax	v14.16b, v23.16b, v3.16b, v20.16b
	bcax	v7.16b, v20.16b, v6.16b, v3.16b
	bcax	v3.16b, v27.16b, v2.16b, v19.16b
	bcax	v6.16b, v19.16b, v5.16b, v2.16b
	bcax	v25.16b, v2.16b, v8.16b, v5.16b
	bcax	v23.16b, v5.16b, v27.16b, v8.16b
	bcax	v20.16b, v8.16b, v19.16b, v27.16b
	bcax	v27.16b, v11.16b, v21.16b, v0.16b
	bcax	v19.16b, v0.16b, v17.16b, v21.16b
	bcax	v2.16b, v21.16b, v13.16b, v17.16b
	bcax	v5.16b, v17.16b, v11.16b, v13.16b
	bcax	v8.16b, v13.16b, v0.16b, v11.16b
	bcax	v11.16b, v16.16b, v18.16b, v10.16b
	bcax	v0.16b, v10.16b, v29.16b, v18.16b
	bcax	v21.16b, v18.16b, v4.16b, v29.16b
	bcax	v17.16b, v29.16b, v16.16b, v4.16b
	bcax	v13.16b, v4.16b, v10.16b, v16.16b
	bcax	v16.16b, v15.16b, v26.16b, v24.16b
	bcax	v10.16b, v24.16b, v22.16b, v26.16b
	bcax	v18.16b, v26.16b, v12.16b, v22.16b
	bcax	v29.16b, v22.16b, v15.16b, v12.16b
	bcax	v4.16b, v12.16b, v24.16b, v15.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v28.16b, v28.16b, v30.16b
	/* Round 17 */
	eor3	v15.16b, v28.16b, v3.16b, v27.16b
	eor3	v24.16b, v9.16b, v6.16b, v19.16b
	eor3	v26.16b, v1.16b, v25.16b, v2.16b
	eor3	v22.16b, v14.16b, v23.16b, v5.16b
	eor3	v12.16b, v7.16b, v20.16b, v8.16b
	eor3	v15.16b, v15.16b, v11.16b, v16.16b
	eor3	v24.16b, v24.16b, v0.16b, v10.16b
	eor3	v26.16b, v26.16b, v21.16b, v18.16b
	eor3	v22.16b, v22.16b, v17.16b, v29.16b
	eor3	v12.16b, v12.16b, v13.16b, v4.16b
	rax1	v30.2d, v12.2d, v24.2d
	rax1	v31.2d, v15.2d, v26.2d
	rax1	v15.2d, v22.2d, v15.2d
	rax1	v22.2d, v24.2d, v22.2d
	rax1	v24.2d, v26.2d, v12.2d
	eor	v28.16b, v28.16b, v30.16b
	xar	v9.2d, v9.2d, v31.2d, #63
	xar	v1.2d, v1.2d, v22.2d, #2
	xar	v14.2d, v14.2d, v24.2d, #36
	xar	v7.2d, v7.2d, v15.2d, #37
	xar	v3.2d, v3.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v25.2d, v25.2d, v22.2d, #58
	xar	v23.2d, v23.2d, v24.2d, #9
	xar	v20.2d, v20.2d, v15.2d, #44
	xar	v27.2d, v27.2d, v30.2d, #61
	xar	v19.2d, v19.2d, v31.2d, #54
	xar	v2.2d, v2.2d, v22.2d, #21
	xar	v5.2d, v5.2d, v24.2d, #39
	xar	v8.2d, v8.2d, v15.2d, #25
	xar	v11.2d, v11.2d, v30.2d, #23
	xar	v0.2d, v0.2d, v31.2d, #19
	xar	v21.2d, v21.2d, v22.2d, #49
	xar	v17.2d, v17.2d, v24.2d, #43
	xar	v13.2d, v13.2d, v15.2d, #56
	xar	v16.2d, v16.2d, v30.2d, #46
	xar	v10.2d, v10.2d, v31.2d, #62
	xar	v18.2d, v18.2d, v22.2d, #3
	xar	v29.2d, v29.2d, v24.2d, #8
	xar	v4.2d, v4.2d, v15.2d, #50
	bcax	v15.16b, v28.16b, v2.16b, v6.16b
	bcax	v24.16b, v6.16b, v17.16b, v2.16b
	bcax	v26.16b, v2.16b, v4.16b, v17.16b
	bcax	v22.16b, v17.16b, v28.16b, v4.16b
	bcax	v12.16b, v4.16b, v6.16b, v28.16b
	bcax	v28.16b, v14.16b, v27.16b, v20.16b
	bcax	v6.16b, v20.16b, v0.16b, v27.16b
	bcax	v2.16b, v27.16b, v18.16b, v0.16b
	bcax	v17.16b, v0.16b, v14.16b, v18.16b
	bcax	v4.16b, v18.16b, v20.16b, v14.16b
	bcax	v14.16b, v9.16b, v5.16b, v25.16b
	bcax	v20.16b, v25.16b, v13.16b, v5.16b
	bcax	v27.16b, v5.16b, v16.16b, v13.16b
	bcax	v0.16b, v13.16b, v9.16b, v16.16b
	bcax	v18.16b, v16.16b, v25.16b, v9.16b
	bcax	v9.16b, v7.16b, v19.16b, v3.16b
	bcax	v25.16b, v3.16b, v21.16b, v19.16b
	bcax	v5.16b, v19.16b, v29.16b, v21.16b
	bcax	v13.16b, v21.16b, v7.16b, v29.16b
	bcax	v16.16b, v29.16b, v3.16b, v7.16b
	bcax	v7.16b, v1.16b, v8.16b, v23.16b
	bcax	v3.16b, v23.16b, v11.16b, v8.16b
	bcax	v19.16b, v8.16b, v10.16b, v11.16b
	bcax	v21.16b, v11.16b, v1.16b, v10.16b
	bcax	v29.16b, v10.16b, v23.16b, v1.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v15.16b, v15.16b, v30.16b
	/* Round 18 */
	eor3	v1.16b, v15.16b, v28.16b, v14.16b
	eor3	v23.16b, v24.16b, v6.16b, v20.16b
	eor3	v8.16b, v26.16b, v2.16b, v27.16b
	eor3	v11.16b, v22.16b, v17.16b, v0.16b
	eor3	v10.16b, v12.16b, v4.16b, v18.16b
	eor3	v1.16b, v1.16b, v9.16b, v7.16b
	eor3	v23.16b, v23.16b, v25.16b, v3.16b
	eor3	v8.16b, v8.16b, v5.16b, v19.16b
	eor3	v11.16b, v11.16b, v13.16b, v21.16b
	eor3	v10.16b, v10.16b, v16.16b, v29.16b
	rax1	v30.2d, v10.2d, v23.2d
	rax1	v31.2d, v1.2d, v8.2d
	rax1	v1.2d, v11.2d, v1.2d
	rax1	v11.2d, v23.2d, v11.2d
	rax1	v23.2d, v8.2d, v10.2d
	eor	v15.16b, v15.16b, v30.16b
	xar	v24.2d, v24.2d, v31.2d, #63
	xar	v26.2d, v26.2d, v11.2d, #2
	xar	v22.2d, v22.2d, v23.2d, #36
	xar	v12.2d, v12.2d, v1.2d, #37
	xar	v28.2d, v28.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v2.2d, v2.2d, v11.2d, #58
	xar	v17.2d, v17.2d, v23.2d, #9
	xar	v4.2d, v4.2d, v1.2d, #44
	xar	v14.2d, v14.2d, v30.2d, #61
	xar	v20.2d, v20.2d, v31.2d, #54
	xar	v27.2d, v27.2d, v11.2d, #21
	xar	v0.2d, v0.2d, v23.2d, #39
	xar	v18.2d, v18.2d, v1.2d, #25
	xar	v9.2d, v9.2d, v30.2d, #23
	xar	v25.2d, v25.2d, v31.2d, #19
	xar	v5.2d, v5.2d, v11.2d, #49
	xar	v13.2d, v13.2d, v23.2d, #43
	xar	v16.2d, v16.2d, v1.2d, #56
	xar	v7.2d, v7.2d, v30.2d, #46
	xar	v3.2d, v3.2d, v31.2d, #62
	xar	v19.2d, v19.2d, v11.2d, #3
	xar	v21.2d, v21.2d, v23.2d, #8
	xar	v29.2d, v29.2d, v1.2d, #50
	bcax	v1.16b, v15.16b, v27.16b, v6.16b
	bcax	v23.16b, v6.16b, v13.16b, v27.16b
	bcax	v8.16b, v27.16b, v29.16b, v13.16b
	bcax	v11.16b, v13.16b, v15.16b, v29.16b
	bcax	v10.16b, v29.16b, v6.16b, v15.16b
	bcax	v15.16b, v22.16b, v14.16b, v4.16b
	bcax	v6.16b, v4.16b, v25.16b, v14.16b
	bcax	v27.16b, v14.16b, v19.16b, v25.16b
	bcax	v13.16b, v25.16b, v22.16b, v19.16b
	bcax	v29.16b, v19.16b, v4.16b, v22.16b
	bcax	v22.16b, v24.16b, v0.16b, v2.16b
	bcax	v4.16b, v2.16b, v16.16b, v0.16b
	bcax	v14.16b, v0.16b, v7.16b, v16.16b
	bcax	v25.16b, v16.16b, v24.16b, v7.16b
	bcax	v19.16b, v7.16b, v2.16b, v24.16b
	bcax	v24.16b, v12.16b, v20.16b, v28.16b
	bcax	v2.16b, v28.16b, v5.16b, v20.16b
	bcax	v0.16b, v20.16b, v21.16b, v5.16b
	bcax	v16.16b, v5.16b, v12.16b, v21.16b
	bcax	v7.16b, v21.16b, v28.16b, v12.16b
	bcax	v12.16b, v26.16b, v18.16b, v17.16b
	bcax	v28.16b, v17.16b, v9.16b, v18.16b
	bcax	v20.16b, v18.16b, v3.16b, v9.16b
	bcax	v5.16b, v9.16b, v26.16b, v3.16b
	bcax	v21.16b, v3.16b, v17.16b, v26.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v1.16b, v1.16b, v30.16b
	/* Round 19 */
	eor3	v26.16b, v1.16b, v15.16b, v22.16b
	eor3	v17.16b, v23.16b, v6.16b, v4.16b
	eor3	v18.16b, v8.16b, v27.16b, v14.16b
	eor3	v9.16b, v11.16b, v13.16b, v25.16b
	eor3	v3.16b, v10.16b, v29.16b, v19.16b
	eor3	v26.16b, v26.16b, v24.16b, v12.16b
	eor3	v17.16b, v17.16b, v2.16b, v28.16b
	eor3	v18.16b, v18.16b, v0.16b, v20.16b
	eor3	v9.16b, v9.16b, v16.16b, v5.16b
	eor3	v3.16b, v3.16b, v7.16b, v21.16b
	rax1	v30.2d, v3.2d, v17.2d
	rax1	v31.2d, v26.2d, v18.2d
	rax1	v26.2d, v9.2d, v26.2d
	rax1	v9.2d, v17.2d, v9.2d
	rax1	v17.2d, v18.2d, v3.2d
	eor	v1.16b, v1.16b, v30.16b
	xar	v23.2d, v23.2d, v31.2d, #63
	xar	v8.2d, v8.2d, v9.2d, #2
	xar	v11.2d, v11.2d, v17.2d, #36
	xar	v10.2d, v10.2d, v26.2d, #37
	xar	v15.2d, v15.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v27.2d, v27.2d, v9.2d, #58
	xar	v13.2d, v13.2d, v17.2d, #9
	xar	v29.2d, v29.2d, v26.2d, #44
	xar	v22.2d, v22.2d, v30.2d, #61
	xar	v4.2d, v4.2d, v31.2d, #54
	xar	v14.2d, v14.2d, v9.2d, #21
	xar	v25.2d, v25.2d, v17.2d, #39
	xar	v19.2d, v19.2d, v26.2d, #25
	xar	v24.2d, v24.2d, v30.2d, #23
	xar	v2.2d, v2.2d, v31.2d, #19
	xar	v0.2d, v0.2d, v9.2d, #49
	xar	v16.2d, v16.2d, v17.2d, #43
	xar	v7.2d, v7.2d, v26.2d, #56
	xar	v12.2d, v12.2d, v30.2d, #46
	xar	v28.2d, v28.2d, v31.2d, #62
	xar	v20.2d, v20.2d, v9.2d, #3
	xar	v5.2d, v5.2d, v17.2d, #8
	xar	v21.2d, v21.2d, v26.2d, #50
	bcax	v26.16b, v1.16b, v14.16b, v6.16b
	bcax	v17.16b, v6.16b, v16.16b, v14.16b
	bcax	v18.16b, v14.16b, v21.16b, v16.16b
	bcax	v9.16b, v16.16b, v1.16b, v21.16b
	bcax	v3.16b, v21.16b, v6.16b, v1.16b
	bcax	v1.16b, v11.16b, v22.16b, v29.16b
	bcax	v6.16b, v29.16b, v2.16b, v22.16b
	bcax	v14.16b, v22.16b, v20.16b, v2.16b
	bcax	v16.16b, v2.16b, v11.16b, v20.16b
	bcax	v21.16b, v20.16b, v29.16b, v11.16b
	bcax	v11.16b, v23.16b, v25.16b, v27.16b
	bcax	v29.16b, v27.16b, v7.16b, v25.16b
	bcax	v22.16b, v25.16b, v12.16b, v7.16b
	bcax	v2.16b, v7.16b, v23.16b, v12.16b
	bcax	v20.16b, v12.16b, v27.16b, v23.16b
	bcax	v23.16b, v10.16b, v4.16b, v15.16b
	bcax	v27.16b, v15.16b, v0.16b, v4.16b
	bcax	v25.16b, v4.16b, v5.16b, v0.16b
	bcax	v7.16b, v0.16b, v10.16b, v5.16b
	bcax	v12.16b, v5.16b, v15.16b, v10.16b
	bcax	v10.16b, v8.16b, v19.16b, v13.16b
	bcax	v15.16b, v13.16b, v24.16b, v19.16b
	bcax	v4.16b, v19.16b, v28.16b, v24.16b
	bcax	v0.16b, v24.16b, v8.16b, v28.16b
	bcax	v5.16b, v28.16b, v13.16b, v8.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v26.16b, v26.16b, v30.16b
	/* Round 20 */
	eor3	v8.16b, v26.16b, v1.16b, v11.16b
	eor3	v13.16b, v17.16b, v6.16b, v29.16b
	eor3	v19.16b, v18.16b, v14.16b, v22.16b
	eor3	v24.16b, v9.16b, v16.16b, v2.16b
	eor3	v28.16b, v3.16b, v21.16b, v20.16b
	eor3	v8.16b, v8.16b, v23.16b, v10.16b
	eor3	v13.16b, v13.16b, v27.16b, v15.16b
	eor3	v19.16b, v19.16b, v25.16b, v4.16b
	eor3	v24.16b, v24.16b, v7.16b, v0.16b
	eor3	v28.16b, v28.16b, v12.16b, v5.16b
	rax1	v30.2d, v28.2d, v13.2d
	rax1	v31.2d, v8.2d, v19.2d
	rax1	v8.2d, v24.2d, v8.2d
	rax1	v24.2d, v13.2d, v24.2d
	rax1	v13.2d, v19.2d, v28.2d
	eor	v26.16b, v26.16b, v30.16b
	xar	v17.2d, v17.2d, v31.2d, #63
	xar	v18.2d, v18.2d, v24.2d, #2
	xar	v9.2d, v9.2d, v13.2d, #36
	xar	v3.2d, v3.2d, v8.2d, #37
	xar	v1.2d, v1.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v14.2d, v14.2d, v24.2d, #58
	xar	v16.2d, v16.2d, v13.2d, #9
	xar	v21.2d, v21.2d, v8.2d, #44
	xar	v11.2d, v11.2d, v30.2d, #61
	xar	v29.2d, v29.2d, v31.2d, #54
	xar	v22.2d, v22.2d, v24.2d, #21
	xar	v2.2d, v2.2d, v13.2d, #39
	xar	v20.2d, v20.2d, v8.2d, #25
	xar	v23.2d, v23.2d, v30.2d, #23
	xar	v27.2d, v27.2d, v31.2d, #19
	xar	v25.2d, v25.2d, v24.2d, #49
	xar	v7.2d, v7.2d, v13.2d, #43
	xar	v12.2d, v12.2d, v8.2d, #56
	xar	v10.2d, v10.2d, v30.2d, #46
	xar	v15.2d, v15.2d, v31.2d, #62
	xar	v4.2d, v4.2d, v24.2d, #3
	xar	v0.2d, v0.2d, v13.2d, #8
	xar	v5.2d, v5.2d, v8.2d, #50
	bcax	v8.16b, v26.16b, v22.16b, v6.16b
	bcax	v13.16b, v6.16b, v7.16b, v22.16b
	bcax	v19.16b, v22.16b, v5.16b, v7.16b
	bcax	v24.16b, v7.16b, v26.16b, v5.16b
	bcax	v28.16b, v5.16b, v6.16b, v26.16b
	bcax	v26.16b, v9.16b, v11.16b, v21.16b
	bcax	v6.16b, v21.16b, v27.16b, v11.16b
	bcax	v22.16b, v11.16b, v4.16b, v27.16b
	bcax	v7.16b, v27.16b, v9.16b, v4.16b
	bcax	v5.16b, v4.16b, v21.16b, v9.16b
	bcax	v9.16b, v17.16b, v2.16b, v14.16b
	bcax	v21.16b, v14.16b, v12.16b, v2.16b
	bcax	v11.16b, v2.16b, v10.16b, v12.16b
	bcax	v27.16b, v12.16b, v17.16b, v10.16b
	bcax	v4.16b, v10.16b, v14.16b, v17.16b
	bcax	v17.16b, v3.16b, v29.16b, v1.16b
	bcax	v14.16b, v1.16b, v25.16b, v29.16b
	bcax	v2.16b, v29.16b, v0.16b, v25.16b
	bcax	v12.16b, v25.16b, v3.16b, v0.16b
	bcax	v10.16b, v0.16b, v1.16b, v3.16b
	bcax	v3.16b, v18.16b, v20.16b, v16.16b
	bcax	v1.16b, v16.16b, v23.16b, v20.16b
	bcax	v29.16b, v20.16b, v15.16b, v23.16b
	bcax	v25.16b, v23.16b, v18.16b, v15.16b
	bcax	v0.16b, v15.16b, v16.16b, v18.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v8.16b, v8.16b, v30.16b
	/* Round 21 */
	eor3	v18.16b, v8.16b, v26.16b, v9.16b
	eor3	v16.16b, v13.16b, v6.16b, v21.16b
	eor3	v20.16b, v19.16b, v22.16b, v11.16b
	eor3	v23.16b, v24.16b, v7.16b, v27.16b
	eor3	v15.16b, v28.16b, v5.16b, v4.16b
	eor3	v18.16b, v18.16b, v17.16b, v3.16b
	eor3	v16.16b, v16.16b, v14.16b, v1.16b
	eor3	v20.16b, v20.16b, v2.16b, v29.16b
	eor3	v23.16b, v23.16b, v12.16b, v25.16b
	eor3	v15.16b, v15.16b, v10.16b, v0.16b
	rax1	v30.2d, v15.2d, v16.2d
	rax1	v31.2d, v18.2d, v20.2d
	rax1	v18.2d, v23.2d, v18.2d
	rax1	v23.2d, v16.2d, v23.2d
	rax1	v16.2d, v20.2d, v15.2d
	eor	v8.16b, v8.16b, v30.16b
	xar	v13.2d, v13.2d, v31.2d, #63
	xar	v19.2d, v19.2d, v23.2d, #2
	xar	v24.2d, v24.2d, v16.2d, #36
	xar	v28.2d, v28.2d, v18.2d, #37
	xar	v26.2d, v26.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v22.2d, v22.2d, v23.2d, #58
	xar	v7.2d, v7.2d, v16.2d, #9
	xar	v5.2d, v5.2d, v18.2d, #44
	xar	v9.2d, v9.2d, v30.2d, #61
	xar	v21.2d, v21.2d, v31.2d, #54
	xar	v11.2d, v11.2d, v23.2d, #21
	xar	v27.2d, v27.2d, v16.2d, #39
	xar	v4.2d, v4.2d, v18.2d, #25
	xar	v17.2d, v17.2d, v30.2d, #23
	xar	v14.2d, v14.2d, v31.2d, #19
	xar	v2.2d, v2.2d, v23.2d, #49
	xar	v12.2d, v12.2d, v16.2d, #43
	xar	v10.2d, v10.2d, v18.2d, #56
	xar	v3.2d, v3.2d, v30.2d, #46
	xar	v1.2d, v1.2d, v31.2d, #62
	xar	v29.2d, v29.2d, v23.2d, #3
	xar	v25.2d, v25.2d, v16.2d, #8
	xar	v0.2d, v0.2d, v18.2d, #50
	bcax	v18.16b, v8.16b, v11.16b, v6.16b
	bcax	v16.16b, v6.16b, v12.16b, v11.16b
	bcax	v20.16b, v11.16b, v0.16b, v12.16b
	bcax	v23.16b, v12.16b, v8.16b, v0.16b
	bcax	v15.16b, v0.16b, v6.16b, v8.16b
	bcax	v8.16b, v24.16b, v9.16b, v5.16b
	bcax	v6.16b, v5.16b, v14.16b, v9.16b
	bcax	v11.16b, v9.16b, v29.16b, v14.16b
	bcax	v12.16b, v14.16b, v24.16b, v29.16b
	bcax	v0.16b, v29.16b, v5.16b, v24.16b
	bcax	v24.16b, v13.16b, v27.16b, v22.16b
	bcax	v5.16b, v22.16b, v10.16b, v27.16b
	bcax	v9.16b, v27.16b, v3.16b, v10.16b
	bcax	v14.16b, v10.16b, v13.16b, v3.16b
	bcax	v29.16b, v3.16b, v22.16b, v13.16b
	bcax	v13.16b, v28.16b, v21.16b, v26.16b
	bcax	v22.16b, v26.16b, v2.16b, v21.16b
	bcax	v27.16b, v21.16b, v25.16b, v2.16b
	bcax	v10.16b, v2.16b, v28.16b, v25.16b
	bcax	v3.16b, v25.16b, v26.16b, v28.16b
	bcax	v28.16b, v19.16b, v4.16b, v7.16b
	bcax	v26.16b, v7.16b, v17.16b, v4.16b
	bcax	v21.16b, v4.16b, v1.16b, v17.16b
	bcax	v2.16b, v17.16b, v19.16b, v1.16b
	bcax	v25.16b, v1.16b, v7.16b, v19.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v18.16b, v18.16b, v30.16b
	/* Round 22 */
	eor3	v19.16b, v18.16b, v8.16b, v24.16b
	eor3	v7.16b, v16.16b, v6.16b, v5.16b
	eor3	v4.16b, v20.16b, v11.16b, v9.16b
	eor3	v17.16b, v23.16b, v12.16b, v14.16b
	eor3	v1.16b, v15.16b, v0.16b, v29.16b
	eor3	v19.16b, v19.16b, v13.16b, v28.16b
	eor3	v7.16b, v7.16b, v22.16b, v26.16b
	eor3	v4.16b, v4.16b, v27.16b, v21.16b
	eor3	v17.16b, v17.16b, v10.16b, v2.16b
	eor3	v1.16b, v1.16b, v3.16b, v25.16b
	rax1	v30.2d, v1.2d, v7.2d
	rax1	v31.2d, v19.2d, v4.2d
	rax1	v19.2d, v17.2d, v19.2d
	rax1	v17.2d, v7.2d, v17.2d
	rax1	v7.2d, v4.2d, v1.2d
	eor	v18.16b, v18.16b, v30.16b
	xar	v16.2d, v16.2d, v31.2d, #63
	xar	v20.2d, v20.2d, v17.2d, #2
	xar	v23.2d, v23.2d, v7.2d, #36
	xar	v15.2d, v15.2d, v19.2d, #37
	xar	v8.2d, v8.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v11.2d, v11.2d, v17.2d, #58
	xar	v12.2d, v12.2d, v7.2d, #9
	xar	v0.2d, v0.2d, v19.2d, #44
	xar	v24.2d, v24.2d, v30.2d, #61
	xar	v5.2d, v5.2d, v31.2d, #54
	xar	v9.2d, v9.2d, v17.2d, #21
	xar	v14.2d, v14.2d, v7.2d, #39
	xar	v29.2d, v29.2d, v19.2d, #25
	xar	v13.2d, v13.2d, v30.2d, #23
	xar	v22.2d, v22.2d, v31.2d, #19
	xar	v27.2d, v27.2d, v17.2d, #49
	xar	v10.2d, v10.2d, v7.2d, #43
	xar	v3.2d, v3.2d, v19.2d, #56
	xar	v28.2d, v28.2d, v30.2d, #46
	xar	v26.2d, v26.2d, v31.2d, #62
	xar	v21.2d, v21.2d, v17.2d, #3
	xar	v2.2d, v2.2d, v7.2d, #8
	xar	v25.2d, v25.2d, v19.2d, #50
	bcax	v19.16b, v18.16b, v9.16b, v6.16b
	bcax	v7.16b, v6.16b, v10.16b, v9.16b
	bcax	v4.16b, v9.16b, v25.16b, v10.16b
	bcax	v17.16b, v10.16b, v18.16b, v25.16b
	bcax	v1.16b, v25.16b, v6.16b, v18.16b
	bcax	v18.16b, v23.16b, v24.16b, v0.16b
	bcax	v6.16b, v0.16b, v22.16b, v24.16b
	bcax	v9.16b, v24.16b, v21.16b, v22.16b
	bcax	v10.16b, v22.16b, v23.16b, v21.16b
	bcax	v25.16b, v21.16b, v0.16b, v23.16b
	bcax	v23.16b, v16.16b, v14.16b, v11.16b
	bcax	v0.16b, v11.16b, v3.16b, v14.16b
	bcax	v24.16b, v14.16b, v28.16b, v3.16b
	bcax	v22.16b, v3.16b, v16.16b, v28.16b
	bcax	v21.16b, v28.16b, v11.16b, v16.16b
	bcax	v16.16b, v15.16b, v5.16b, v8.16b
	bcax	v11.16b, v8.16b, v27.16b, v5.16b
	bcax	v14.16b, v5.16b, v2.16b, v27.16b
	bcax	v3.16b, v27.16b, v15.16b, v2.16b
	bcax	v28.16b, v2.16b, v8.16b, v15.16b
	bcax	v15.16b, v20.16b, v29.16b, v12.16b
	bcax	v8.16b, v12.16b, v13.16b, v29.16b
	bcax	v5.16b, v29.16b, v26.16b, v13.16b
	bcax	v27.16b, v13.16b, v20.16b, v26.16b
	bcax	v2.16b, v26.16b, v12.16b, v20.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v19.16b, v19.16b, v30.16b
	/* Round 23 */
	eor3	v20.16b, v19.16b, v18.16b, v23.16b
	eor3	v12.16b, v7.16b, v6.16b, v0.16b
	eor3	v29.16b, v4.16b, v9.16b, v24.16b
	eor3	v13.16b, v17.16b, v10.16b, v22.16b
	eor3	v26.16b, v1.16b, v25.16b, v21.16b
	eor3	v20.16b, v20.16b, v16.16b, v15.16b
	eor3	v12.16b, v12.16b, v11.16b, v8.16b
	eor3	v29.16b, v29.16b, v14.16b, v5.16b
	eor3	v13.16b, v13.16b, v3.16b, v27.16b
	eor3	v26.16b, v26.16b, v28.16b, v2.16b
	rax1	v30.2d, v26.2d, v12.2d
	rax1	v31.2d, v20.2d, v29.2d
	rax1	v20.2d, v13.2d, v20.2d
	rax1	v13.2d, v12.2d, v13.2d
	rax1	v12.2d, v29.2d, v26.2d
	eor	v19.16b, v19.16b, v30.16b
	xar	v7.2d, v7.2d, v31.2d, #63
	xar	v4.2d, v4.2d, v13.2d, #2
	xar	v17.2d, v17.2d, v12.2d, #36
	xar	v1.2d, v1.2d, v20.2d, #37
	xar	v18.2d, v18.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v9.2d, v9.2d, v13.2d, #58
	xar	v10.2d, v10.2d, v12.2d, #9
	xar	v25.2d, v25.2d, v20.2d, #44
	xar	v23.2d, v23.2d, v30.2d, #61
	xar	v0.2d, v0.2d, v31.2d, #54
	xar	v24.2d, v24.2d, v13.2d, #21
	xar	v22.2d, v22.2d, v12.2d, #39
	xar	v21.2d, v21.2d, v20.2d, #25
	xar	v16.2d, v16.2d, v30.2d, #23
	xar	v11.2d, v11.2d, v31.2d, #19
	xar	v14.2d, v14.2d, v13.2d, #49
	xar	v3.2d, v3.2d, v12.2d, #43
	xar	v28.2d, v28.2d, v20.2d, #56
	xar	v15.2d, v15.2d, v30.2d, #46
	xar	v8.2d, v8.2d, v31.2d, #62
	xar	v5.2d, v5.2d, v13.2d, #3
	xar	v27.2d, v27.2d, v12.2d, #8
	xar	v2.2d, v2.2d, v20.2d, #50
	bcax	v20.16b, v19.16b, v24.16b, v6.16b
	bcax	v12.16b, v6.16b, v3.16b, v24.16b
	bcax	v29.16b, v24.16b, v2.16b, v3.16b
	bcax	v13.16b, v3.16b, v19.16b, v2.16b
	bcax	v26.16b, v2.16b, v6.16b, v19.16b
	bcax	v19.16b, v17.16b, v23.16b, v25.16b
	bcax	v6.16b, v25.16b, v11.16b, v23.16b
	bcax	v24.16b, v23.16b, v5.16b, v11.16b
	bcax	v3.16b, v11.16b, v17.16b, v5.16b
	bcax	v2.16b, v5.16b, v25.16b, v17.16b
	bcax	v17.16b, v7.16b, v22.16b, v9.16b
	bcax	v25.16b, v9.16b, v28.16b, v22.16b
	bcax	v23.16b, v22.16b, v15.16b, v28.16b
	bcax	v11.16b, v28.16b, v7.16b, v15.16b
	bcax	v5.16b, v15.16b, v9.16b, v7.16b
	bcax	v7.16b, v1.16b, v0.16b, v18.16b
	bcax	v9.16b, v18.16b, v14.16b, v0.16b
	bcax	v22.16b, v0.16b, v27.16b, v14.16b
	bcax	v28.16b, v14.16b, v1.16b, v27.16b
	bcax	v15.16b, v27.16b, v18.16b, v1.16b
	bcax	v1.16b, v4.16b, v21.16b, v10.16b
	bcax	v18.16b, v10.16b, v16.16b, v21.16b
	bcax	v0.16b, v21.16b, v8.16b, v16.16b
	bcax	v14.16b, v16.16b, v4.16b, v8.16b
	bcax	v27.16b, v8.16b, v10.16b, v4.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v20.16b, v20.16b, v30.16b
	str	d20, [x0, #0]
	str	d12, [x0, #8]
	str	d29, [x0, #16]
	str	d13, [x0, #24]
	str	d26, [x0, #32]
	str	d19, [x0, #40]
	str	d6, [x0, #48]
	str	d24, [x0, #56]
	str	d3, [x0, #64]
	str	d2, [x0, #72]
	str	d17, [x0, #80]
	str	d25, [x0, #88]
	str	d23, [x0, #96]
	str	d11, [x0, #104]
	str	d5, [x0, #112]
	str	d7, [x0, #120]
	str	d9, [x0, #128]
	str	d22, [x0, #136]
	str	d28, [x0, #144]
	str	d15, [x0, #152]
	str	d1, [x0, #160]
	str	d18, [x0, #168]
	str	d0, [x0, #176]
	str	d14, [x0, #184]
	str	d27, [x0, #192]

	ldp	d14, d15, [sp, #48]
	ldp	d12, d13, [sp, #32]
	ldp	d10, d11, [sp, #16]
	ldp	d8,  d9,  [sp], #64
	ret
FUNC_END SYM(hw_keccak_f1600_sha3_arm64_asm)

/* 2-way interleaved ARMv8.2-A FEAT_SHA3 Keccak-f[1600].
 * Input: state[50] laid out as 25 pairs (s0[i], s1[i]) at offset 16*i.
 * Falls back to calling scalar twice if FEAT_SHA3 is absent. */
FUNC_START SYM(hw_keccak_f1600_x2_arm64_asm), 4
	LOAD_ADDR x9, LSYM(keccak_sha3_cap)
	ldar	w10, [x9]
	cmp	w10, #2
	b.eq	LSYM(kx2_sha3)
	cmp	w10, #1
	b.eq	LSYM(kx2_fallback)
	stp	x19, x30, [sp, #-16]!
	mov	x19, x0
	bl	SYM(hw_keccak_f1600_arm64_has_sha3)
	mov	w10, w0
	mov	x0, x19
	ldp	x19, x30, [sp], #16
	cbnz	w10, LSYM(kx2_sha3)

LSYM(kx2_fallback):
	/* Deinterleave onto stack, run scalar twice, reinterleave. */
	stp	x19, x30, [sp, #-16]!
	sub	sp, sp, #416			/* 2 * 200B rounded to 16B */
	mov	x19, x0
	mov	x1, #0
LSYM(kx2_deint):
	add	x4, x19, x1, lsl #4
	ldp	x2, x3, [x4]
	add	x4, sp, x1, lsl #3
	str	x2, [x4]
	str	x3, [x4, #208]
	add	x1, x1, #1
	cmp	x1, #25
	b.lo	LSYM(kx2_deint)
	mov	x0, sp
	bl	SYM(hw_keccak_f1600_scalar_arm64_asm)
	add	x0, sp, #208
	bl	SYM(hw_keccak_f1600_scalar_arm64_asm)
	mov	x1, #0
LSYM(kx2_reint):
	add	x4, sp, x1, lsl #3
	ldr	x2, [x4]
	ldr	x3, [x4, #208]
	add	x4, x19, x1, lsl #4
	stp	x2, x3, [x4]
	add	x1, x1, #1
	cmp	x1, #25
	b.lo	LSYM(kx2_reint)
	add	sp, sp, #416
	ldp	x19, x30, [sp], #16
	ret

LSYM(kx2_sha3):
	stp	q8,  q9,  [sp, #-128]!
	stp	q10, q11, [sp, #32]
	stp	q12, q13, [sp, #64]
	stp	q14, q15, [sp, #96]

	LOAD_ADDR x1, LSYM(keccak_rc)
	ldr	q0, [x0, #0]
	ldr	q1, [x0, #16]
	ldr	q2, [x0, #32]
	ldr	q3, [x0, #48]
	ldr	q4, [x0, #64]
	ldr	q5, [x0, #80]
	ldr	q6, [x0, #96]
	ldr	q7, [x0, #112]
	ldr	q8, [x0, #128]
	ldr	q9, [x0, #144]
	ldr	q10, [x0, #160]
	ldr	q11, [x0, #176]
	ldr	q12, [x0, #192]
	ldr	q13, [x0, #208]
	ldr	q14, [x0, #224]
	ldr	q15, [x0, #240]
	ldr	q16, [x0, #256]
	ldr	q17, [x0, #272]
	ldr	q18, [x0, #288]
	ldr	q19, [x0, #304]
	ldr	q20, [x0, #320]
	ldr	q21, [x0, #336]
	ldr	q22, [x0, #352]
	ldr	q23, [x0, #368]
	ldr	q24, [x0, #384]
	/* Round 0 */
	eor3	v25.16b, v0.16b, v5.16b, v10.16b
	eor3	v26.16b, v1.16b, v6.16b, v11.16b
	eor3	v27.16b, v2.16b, v7.16b, v12.16b
	eor3	v28.16b, v3.16b, v8.16b, v13.16b
	eor3	v29.16b, v4.16b, v9.16b, v14.16b
	eor3	v25.16b, v25.16b, v15.16b, v20.16b
	eor3	v26.16b, v26.16b, v16.16b, v21.16b
	eor3	v27.16b, v27.16b, v17.16b, v22.16b
	eor3	v28.16b, v28.16b, v18.16b, v23.16b
	eor3	v29.16b, v29.16b, v19.16b, v24.16b
	rax1	v30.2d, v29.2d, v26.2d
	rax1	v31.2d, v25.2d, v27.2d
	rax1	v25.2d, v28.2d, v25.2d
	rax1	v28.2d, v26.2d, v28.2d
	rax1	v26.2d, v27.2d, v29.2d
	eor	v0.16b, v0.16b, v30.16b
	xar	v1.2d, v1.2d, v31.2d, #63
	xar	v2.2d, v2.2d, v28.2d, #2
	xar	v3.2d, v3.2d, v26.2d, #36
	xar	v4.2d, v4.2d, v25.2d, #37
	xar	v5.2d, v5.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v7.2d, v7.2d, v28.2d, #58
	xar	v8.2d, v8.2d, v26.2d, #9
	xar	v9.2d, v9.2d, v25.2d, #44
	xar	v10.2d, v10.2d, v30.2d, #61
	xar	v11.2d, v11.2d, v31.2d, #54
	xar	v12.2d, v12.2d, v28.2d, #21
	xar	v13.2d, v13.2d, v26.2d, #39
	xar	v14.2d, v14.2d, v25.2d, #25
	xar	v15.2d, v15.2d, v30.2d, #23
	xar	v16.2d, v16.2d, v31.2d, #19
	xar	v17.2d, v17.2d, v28.2d, #49
	xar	v18.2d, v18.2d, v26.2d, #43
	xar	v19.2d, v19.2d, v25.2d, #56
	xar	v20.2d, v20.2d, v30.2d, #46
	xar	v21.2d, v21.2d, v31.2d, #62
	xar	v22.2d, v22.2d, v28.2d, #3
	xar	v23.2d, v23.2d, v26.2d, #8
	xar	v24.2d, v24.2d, v25.2d, #50
	bcax	v25.16b, v0.16b, v12.16b, v6.16b
	bcax	v26.16b, v6.16b, v18.16b, v12.16b
	bcax	v27.16b, v12.16b, v24.16b, v18.16b
	bcax	v28.16b, v18.16b, v0.16b, v24.16b
	bcax	v29.16b, v24.16b, v6.16b, v0.16b
	bcax	v0.16b, v3.16b, v10.16b, v9.16b
	bcax	v6.16b, v9.16b, v16.16b, v10.16b
	bcax	v12.16b, v10.16b, v22.16b, v16.16b
	bcax	v18.16b, v16.16b, v3.16b, v22.16b
	bcax	v24.16b, v22.16b, v9.16b, v3.16b
	bcax	v3.16b, v1.16b, v13.16b, v7.16b
	bcax	v9.16b, v7.16b, v19.16b, v13.16b
	bcax	v10.16b, v13.16b, v20.16b, v19.16b
	bcax	v16.16b, v19.16b, v1.16b, v20.16b
	bcax	v22.16b, v20.16b, v7.16b, v1.16b
	bcax	v1.16b, v4.16b, v11.16b, v5.16b
	bcax	v7.16b, v5.16b, v17.16b, v11.16b
	bcax	v13.16b, v11.16b, v23.16b, v17.16b
	bcax	v19.16b, v17.16b, v4.16b, v23.16b
	bcax	v20.16b, v23.16b, v5.16b, v4.16b
	bcax	v4.16b, v2.16b, v14.16b, v8.16b
	bcax	v5.16b, v8.16b, v15.16b, v14.16b
	bcax	v11.16b, v14.16b, v21.16b, v15.16b
	bcax	v17.16b, v15.16b, v2.16b, v21.16b
	bcax	v23.16b, v21.16b, v8.16b, v2.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v25.16b, v25.16b, v30.16b
	/* Round 1 */
	eor3	v2.16b, v25.16b, v0.16b, v3.16b
	eor3	v8.16b, v26.16b, v6.16b, v9.16b
	eor3	v14.16b, v27.16b, v12.16b, v10.16b
	eor3	v15.16b, v28.16b, v18.16b, v16.16b
	eor3	v21.16b, v29.16b, v24.16b, v22.16b
	eor3	v2.16b, v2.16b, v1.16b, v4.16b
	eor3	v8.16b, v8.16b, v7.16b, v5.16b
	eor3	v14.16b, v14.16b, v13.16b, v11.16b
	eor3	v15.16b, v15.16b, v19.16b, v17.16b
	eor3	v21.16b, v21.16b, v20.16b, v23.16b
	rax1	v30.2d, v21.2d, v8.2d
	rax1	v31.2d, v2.2d, v14.2d
	rax1	v2.2d, v15.2d, v2.2d
	rax1	v15.2d, v8.2d, v15.2d
	rax1	v8.2d, v14.2d, v21.2d
	eor	v25.16b, v25.16b, v30.16b
	xar	v26.2d, v26.2d, v31.2d, #63
	xar	v27.2d, v27.2d, v15.2d, #2
	xar	v28.2d, v28.2d, v8.2d, #36
	xar	v29.2d, v29.2d, v2.2d, #37
	xar	v0.2d, v0.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v12.2d, v12.2d, v15.2d, #58
	xar	v18.2d, v18.2d, v8.2d, #9
	xar	v24.2d, v24.2d, v2.2d, #44
	xar	v3.2d, v3.2d, v30.2d, #61
	xar	v9.2d, v9.2d, v31.2d, #54
	xar	v10.2d, v10.2d, v15.2d, #21
	xar	v16.2d, v16.2d, v8.2d, #39
	xar	v22.2d, v22.2d, v2.2d, #25
	xar	v1.2d, v1.2d, v30.2d, #23
	xar	v7.2d, v7.2d, v31.2d, #19
	xar	v13.2d, v13.2d, v15.2d, #49
	xar	v19.2d, v19.2d, v8.2d, #43
	xar	v20.2d, v20.2d, v2.2d, #56
	xar	v4.2d, v4.2d, v30.2d, #46
	xar	v5.2d, v5.2d, v31.2d, #62
	xar	v11.2d, v11.2d, v15.2d, #3
	xar	v17.2d, v17.2d, v8.2d, #8
	xar	v23.2d, v23.2d, v2.2d, #50
	bcax	v2.16b, v25.16b, v10.16b, v6.16b
	bcax	v8.16b, v6.16b, v19.16b, v10.16b
	bcax	v14.16b, v10.16b, v23.16b, v19.16b
	bcax	v15.16b, v19.16b, v25.16b, v23.16b
	bcax	v21.16b, v23.16b, v6.16b, v25.16b
	bcax	v25.16b, v28.16b, v3.16b, v24.16b
	bcax	v6.16b, v24.16b, v7.16b, v3.16b
	bcax	v10.16b, v3.16b, v11.16b, v7.16b
	bcax	v19.16b, v7.16b, v28.16b, v11.16b
	bcax	v23.16b, v11.16b, v24.16b, v28.16b
	bcax	v28.16b, v26.16b, v16.16b, v12.16b
	bcax	v24.16b, v12.16b, v20.16b, v16.16b
	bcax	v3.16b, v16.16b, v4.16b, v20.16b
	bcax	v7.16b, v20.16b, v26.16b, v4.16b
	bcax	v11.16b, v4.16b, v12.16b, v26.16b
	bcax	v26.16b, v29.16b, v9.16b, v0.16b
	bcax	v12.16b, v0.16b, v13.16b, v9.16b
	bcax	v16.16b, v9.16b, v17.16b, v13.16b
	bcax	v20.16b, v13.16b, v29.16b, v17.16b
	bcax	v4.16b, v17.16b, v0.16b, v29.16b
	bcax	v29.16b, v27.16b, v22.16b, v18.16b
	bcax	v0.16b, v18.16b, v1.16b, v22.16b
	bcax	v9.16b, v22.16b, v5.16b, v1.16b
	bcax	v13.16b, v1.16b, v27.16b, v5.16b
	bcax	v17.16b, v5.16b, v18.16b, v27.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v2.16b, v2.16b, v30.16b
	/* Round 2 */
	eor3	v27.16b, v2.16b, v25.16b, v28.16b
	eor3	v18.16b, v8.16b, v6.16b, v24.16b
	eor3	v22.16b, v14.16b, v10.16b, v3.16b
	eor3	v1.16b, v15.16b, v19.16b, v7.16b
	eor3	v5.16b, v21.16b, v23.16b, v11.16b
	eor3	v27.16b, v27.16b, v26.16b, v29.16b
	eor3	v18.16b, v18.16b, v12.16b, v0.16b
	eor3	v22.16b, v22.16b, v16.16b, v9.16b
	eor3	v1.16b, v1.16b, v20.16b, v13.16b
	eor3	v5.16b, v5.16b, v4.16b, v17.16b
	rax1	v30.2d, v5.2d, v18.2d
	rax1	v31.2d, v27.2d, v22.2d
	rax1	v27.2d, v1.2d, v27.2d
	rax1	v1.2d, v18.2d, v1.2d
	rax1	v18.2d, v22.2d, v5.2d
	eor	v2.16b, v2.16b, v30.16b
	xar	v8.2d, v8.2d, v31.2d, #63
	xar	v14.2d, v14.2d, v1.2d, #2
	xar	v15.2d, v15.2d, v18.2d, #36
	xar	v21.2d, v21.2d, v27.2d, #37
	xar	v25.2d, v25.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v10.2d, v10.2d, v1.2d, #58
	xar	v19.2d, v19.2d, v18.2d, #9
	xar	v23.2d, v23.2d, v27.2d, #44
	xar	v28.2d, v28.2d, v30.2d, #61
	xar	v24.2d, v24.2d, v31.2d, #54
	xar	v3.2d, v3.2d, v1.2d, #21
	xar	v7.2d, v7.2d, v18.2d, #39
	xar	v11.2d, v11.2d, v27.2d, #25
	xar	v26.2d, v26.2d, v30.2d, #23
	xar	v12.2d, v12.2d, v31.2d, #19
	xar	v16.2d, v16.2d, v1.2d, #49
	xar	v20.2d, v20.2d, v18.2d, #43
	xar	v4.2d, v4.2d, v27.2d, #56
	xar	v29.2d, v29.2d, v30.2d, #46
	xar	v0.2d, v0.2d, v31.2d, #62
	xar	v9.2d, v9.2d, v1.2d, #3
	xar	v13.2d, v13.2d, v18.2d, #8
	xar	v17.2d, v17.2d, v27.2d, #50
	bcax	v27.16b, v2.16b, v3.16b, v6.16b
	bcax	v18.16b, v6.16b, v20.16b, v3.16b
	bcax	v22.16b, v3.16b, v17.16b, v20.16b
	bcax	v1.16b, v20.16b, v2.16b, v17.16b
	bcax	v5.16b, v17.16b, v6.16b, v2.16b
	bcax	v2.16b, v15.16b, v28.16b, v23.16b
	bcax	v6.16b, v23.16b, v12.16b, v28.16b
	bcax	v3.16b, v28.16b, v9.16b, v12.16b
	bcax	v20.16b, v12.16b, v15.16b, v9.16b
	bcax	v17.16b, v9.16b, v23.16b, v15.16b
	bcax	v15.16b, v8.16b, v7.16b, v10.16b
	bcax	v23.16b, v10.16b, v4.16b, v7.16b
	bcax	v28.16b, v7.16b, v29.16b, v4.16b
	bcax	v12.16b, v4.16b, v8.16b, v29.16b
	bcax	v9.16b, v29.16b, v10.16b, v8.16b
	bcax	v8.16b, v21.16b, v24.16b, v25.16b
	bcax	v10.16b, v25.16b, v16.16b, v24.16b
	bcax	v7.16b, v24.16b, v13.16b, v16.16b
	bcax	v4.16b, v16.16b, v21.16b, v13.16b
	bcax	v29.16b, v13.16b, v25.16b, v21.16b
	bcax	v21.16b, v14.16b, v11.16b, v19.16b
	bcax	v25.16b, v19.16b, v26.16b, v11.16b
	bcax	v24.16b, v11.16b, v0.16b, v26.16b
	bcax	v16.16b, v26.16b, v14.16b, v0.16b
	bcax	v13.16b, v0.16b, v19.16b, v14.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v27.16b, v27.16b, v30.16b
	/* Round 3 */
	eor3	v14.16b, v27.16b, v2.16b, v15.16b
	eor3	v19.16b, v18.16b, v6.16b, v23.16b
	eor3	v11.16b, v22.16b, v3.16b, v28.16b
	eor3	v26.16b, v1.16b, v20.16b, v12.16b
	eor3	v0.16b, v5.16b, v17.16b, v9.16b
	eor3	v14.16b, v14.16b, v8.16b, v21.16b
	eor3	v19.16b, v19.16b, v10.16b, v25.16b
	eor3	v11.16b, v11.16b, v7.16b, v24.16b
	eor3	v26.16b, v26.16b, v4.16b, v16.16b
	eor3	v0.16b, v0.16b, v29.16b, v13.16b
	rax1	v30.2d, v0.2d, v19.2d
	rax1	v31.2d, v14.2d, v11.2d
	rax1	v14.2d, v26.2d, v14.2d
	rax1	v26.2d, v19.2d, v26.2d
	rax1	v19.2d, v11.2d, v0.2d
	eor	v27.16b, v27.16b, v30.16b
	xar	v18.2d, v18.2d, v31.2d, #63
	xar	v22.2d, v22.2d, v26.2d, #2
	xar	v1.2d, v1.2d, v19.2d, #36
	xar	v5.2d, v5.2d, v14.2d, #37
	xar	v2.2d, v2.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v3.2d, v3.2d, v26.2d, #58
	xar	v20.2d, v20.2d, v19.2d, #9
	xar	v17.2d, v17.2d, v14.2d, #44
	xar	v15.2d, v15.2d, v30.2d, #61
	xar	v23.2d, v23.2d, v31.2d, #54
	xar	v28.2d, v28.2d, v26.2d, #21
	xar	v12.2d, v12.2d, v19.2d, #39
	xar	v9.2d, v9.2d, v14.2d, #25
	xar	v8.2d, v8.2d, v30.2d, #23
	xar	v10.2d, v10.2d, v31.2d, #19
	xar	v7.2d, v7.2d, v26.2d, #49
	xar	v4.2d, v4.2d, v19.2d, #43
	xar	v29.2d, v29.2d, v14.2d, #56
	xar	v21.2d, v21.2d, v30.2d, #46
	xar	v25.2d, v25.2d, v31.2d, #62
	xar	v24.2d, v24.2d, v26.2d, #3
	xar	v16.2d, v16.2d, v19.2d, #8
	xar	v13.2d, v13.2d, v14.2d, #50
	bcax	v14.16b, v27.16b, v28.16b, v6.16b
	bcax	v19.16b, v6.16b, v4.16b, v28.16b
	bcax	v11.16b, v28.16b, v13.16b, v4.16b
	bcax	v26.16b, v4.16b, v27.16b, v13.16b
	bcax	v0.16b, v13.16b, v6.16b, v27.16b
	bcax	v27.16b, v1.16b, v15.16b, v17.16b
	bcax	v6.16b, v17.16b, v10.16b, v15.16b
	bcax	v28.16b, v15.16b, v24.16b, v10.16b
	bcax	v4.16b, v10.16b, v1.16b, v24.16b
	bcax	v13.16b, v24.16b, v17.16b, v1.16b
	bcax	v1.16b, v18.16b, v12.16b, v3.16b
	bcax	v17.16b, v3.16b, v29.16b, v12.16b
	bcax	v15.16b, v12.16b, v21.16b, v29.16b
	bcax	v10.16b, v29.16b, v18.16b, v21.16b
	bcax	v24.16b, v21.16b, v3.16b, v18.16b
	bcax	v18.16b, v5.16b, v23.16b, v2.16b
	bcax	v3.16b, v2.16b, v7.16b, v23.16b
	bcax	v12.16b, v23.16b, v16.16b, v7.16b
	bcax	v29.16b, v7.16b, v5.16b, v16.16b
	bcax	v21.16b, v16.16b, v2.16b, v5.16b
	bcax	v5.16b, v22.16b, v9.16b, v20.16b
	bcax	v2.16b, v20.16b, v8.16b, v9.16b
	bcax	v23.16b, v9.16b, v25.16b, v8.16b
	bcax	v7.16b, v8.16b, v22.16b, v25.16b
	bcax	v16.16b, v25.16b, v20.16b, v22.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v14.16b, v14.16b, v30.16b
	/* Round 4 */
	eor3	v22.16b, v14.16b, v27.16b, v1.16b
	eor3	v20.16b, v19.16b, v6.16b, v17.16b
	eor3	v9.16b, v11.16b, v28.16b, v15.16b
	eor3	v8.16b, v26.16b, v4.16b, v10.16b
	eor3	v25.16b, v0.16b, v13.16b, v24.16b
	eor3	v22.16b, v22.16b, v18.16b, v5.16b
	eor3	v20.16b, v20.16b, v3.16b, v2.16b
	eor3	v9.16b, v9.16b, v12.16b, v23.16b
	eor3	v8.16b, v8.16b, v29.16b, v7.16b
	eor3	v25.16b, v25.16b, v21.16b, v16.16b
	rax1	v30.2d, v25.2d, v20.2d
	rax1	v31.2d, v22.2d, v9.2d
	rax1	v22.2d, v8.2d, v22.2d
	rax1	v8.2d, v20.2d, v8.2d
	rax1	v20.2d, v9.2d, v25.2d
	eor	v14.16b, v14.16b, v30.16b
	xar	v19.2d, v19.2d, v31.2d, #63
	xar	v11.2d, v11.2d, v8.2d, #2
	xar	v26.2d, v26.2d, v20.2d, #36
	xar	v0.2d, v0.2d, v22.2d, #37
	xar	v27.2d, v27.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v28.2d, v28.2d, v8.2d, #58
	xar	v4.2d, v4.2d, v20.2d, #9
	xar	v13.2d, v13.2d, v22.2d, #44
	xar	v1.2d, v1.2d, v30.2d, #61
	xar	v17.2d, v17.2d, v31.2d, #54
	xar	v15.2d, v15.2d, v8.2d, #21
	xar	v10.2d, v10.2d, v20.2d, #39
	xar	v24.2d, v24.2d, v22.2d, #25
	xar	v18.2d, v18.2d, v30.2d, #23
	xar	v3.2d, v3.2d, v31.2d, #19
	xar	v12.2d, v12.2d, v8.2d, #49
	xar	v29.2d, v29.2d, v20.2d, #43
	xar	v21.2d, v21.2d, v22.2d, #56
	xar	v5.2d, v5.2d, v30.2d, #46
	xar	v2.2d, v2.2d, v31.2d, #62
	xar	v23.2d, v23.2d, v8.2d, #3
	xar	v7.2d, v7.2d, v20.2d, #8
	xar	v16.2d, v16.2d, v22.2d, #50
	bcax	v22.16b, v14.16b, v15.16b, v6.16b
	bcax	v20.16b, v6.16b, v29.16b, v15.16b
	bcax	v9.16b, v15.16b, v16.16b, v29.16b
	bcax	v8.16b, v29.16b, v14.16b, v16.16b
	bcax	v25.16b, v16.16b, v6.16b, v14.16b
	bcax	v14.16b, v26.16b, v1.16b, v13.16b
	bcax	v6.16b, v13.16b, v3.16b, v1.16b
	bcax	v15.16b, v1.16b, v23.16b, v3.16b
	bcax	v29.16b, v3.16b, v26.16b, v23.16b
	bcax	v16.16b, v23.16b, v13.16b, v26.16b
	bcax	v26.16b, v19.16b, v10.16b, v28.16b
	bcax	v13.16b, v28.16b, v21.16b, v10.16b
	bcax	v1.16b, v10.16b, v5.16b, v21.16b
	bcax	v3.16b, v21.16b, v19.16b, v5.16b
	bcax	v23.16b, v5.16b, v28.16b, v19.16b
	bcax	v19.16b, v0.16b, v17.16b, v27.16b
	bcax	v28.16b, v27.16b, v12.16b, v17.16b
	bcax	v10.16b, v17.16b, v7.16b, v12.16b
	bcax	v21.16b, v12.16b, v0.16b, v7.16b
	bcax	v5.16b, v7.16b, v27.16b, v0.16b
	bcax	v0.16b, v11.16b, v24.16b, v4.16b
	bcax	v27.16b, v4.16b, v18.16b, v24.16b
	bcax	v17.16b, v24.16b, v2.16b, v18.16b
	bcax	v12.16b, v18.16b, v11.16b, v2.16b
	bcax	v7.16b, v2.16b, v4.16b, v11.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v22.16b, v22.16b, v30.16b
	/* Round 5 */
	eor3	v11.16b, v22.16b, v14.16b, v26.16b
	eor3	v4.16b, v20.16b, v6.16b, v13.16b
	eor3	v24.16b, v9.16b, v15.16b, v1.16b
	eor3	v18.16b, v8.16b, v29.16b, v3.16b
	eor3	v2.16b, v25.16b, v16.16b, v23.16b
	eor3	v11.16b, v11.16b, v19.16b, v0.16b
	eor3	v4.16b, v4.16b, v28.16b, v27.16b
	eor3	v24.16b, v24.16b, v10.16b, v17.16b
	eor3	v18.16b, v18.16b, v21.16b, v12.16b
	eor3	v2.16b, v2.16b, v5.16b, v7.16b
	rax1	v30.2d, v2.2d, v4.2d
	rax1	v31.2d, v11.2d, v24.2d
	rax1	v11.2d, v18.2d, v11.2d
	rax1	v18.2d, v4.2d, v18.2d
	rax1	v4.2d, v24.2d, v2.2d
	eor	v22.16b, v22.16b, v30.16b
	xar	v20.2d, v20.2d, v31.2d, #63
	xar	v9.2d, v9.2d, v18.2d, #2
	xar	v8.2d, v8.2d, v4.2d, #36
	xar	v25.2d, v25.2d, v11.2d, #37
	xar	v14.2d, v14.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v15.2d, v15.2d, v18.2d, #58
	xar	v29.2d, v29.2d, v4.2d, #9
	xar	v16.2d, v16.2d, v11.2d, #44
	xar	v26.2d, v26.2d, v30.2d, #61
	xar	v13.2d, v13.2d, v31.2d, #54
	xar	v1.2d, v1.2d, v18.2d, #21
	xar	v3.2d, v3.2d, v4.2d, #39
	xar	v23.2d, v23.2d, v11.2d, #25
	xar	v19.2d, v19.2d, v30.2d, #23
	xar	v28.2d, v28.2d, v31.2d, #19
	xar	v10.2d, v10.2d, v18.2d, #49
	xar	v21.2d, v21.2d, v4.2d, #43
	xar	v5.2d, v5.2d, v11.2d, #56
	xar	v0.2d, v0.2d, v30.2d, #46
	xar	v27.2d, v27.2d, v31.2d, #62
	xar	v17.2d, v17.2d, v18.2d, #3
	xar	v12.2d, v12.2d, v4.2d, #8
	xar	v7.2d, v7.2d, v11.2d, #50
	bcax	v11.16b, v22.16b, v1.16b, v6.16b
	bcax	v4.16b, v6.16b, v21.16b, v1.16b
	bcax	v24.16b, v1.16b, v7.16b, v21.16b
	bcax	v18.16b, v21.16b, v22.16b, v7.16b
	bcax	v2.16b, v7.16b, v6.16b, v22.16b
	bcax	v22.16b, v8.16b, v26.16b, v16.16b
	bcax	v6.16b, v16.16b, v28.16b, v26.16b
	bcax	v1.16b, v26.16b, v17.16b, v28.16b
	bcax	v21.16b, v28.16b, v8.16b, v17.16b
	bcax	v7.16b, v17.16b, v16.16b, v8.16b
	bcax	v8.16b, v20.16b, v3.16b, v15.16b
	bcax	v16.16b, v15.16b, v5.16b, v3.16b
	bcax	v26.16b, v3.16b, v0.16b, v5.16b
	bcax	v28.16b, v5.16b, v20.16b, v0.16b
	bcax	v17.16b, v0.16b, v15.16b, v20.16b
	bcax	v20.16b, v25.16b, v13.16b, v14.16b
	bcax	v15.16b, v14.16b, v10.16b, v13.16b
	bcax	v3.16b, v13.16b, v12.16b, v10.16b
	bcax	v5.16b, v10.16b, v25.16b, v12.16b
	bcax	v0.16b, v12.16b, v14.16b, v25.16b
	bcax	v25.16b, v9.16b, v23.16b, v29.16b
	bcax	v14.16b, v29.16b, v19.16b, v23.16b
	bcax	v13.16b, v23.16b, v27.16b, v19.16b
	bcax	v10.16b, v19.16b, v9.16b, v27.16b
	bcax	v12.16b, v27.16b, v29.16b, v9.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v11.16b, v11.16b, v30.16b
	/* Round 6 */
	eor3	v9.16b, v11.16b, v22.16b, v8.16b
	eor3	v29.16b, v4.16b, v6.16b, v16.16b
	eor3	v23.16b, v24.16b, v1.16b, v26.16b
	eor3	v19.16b, v18.16b, v21.16b, v28.16b
	eor3	v27.16b, v2.16b, v7.16b, v17.16b
	eor3	v9.16b, v9.16b, v20.16b, v25.16b
	eor3	v29.16b, v29.16b, v15.16b, v14.16b
	eor3	v23.16b, v23.16b, v3.16b, v13.16b
	eor3	v19.16b, v19.16b, v5.16b, v10.16b
	eor3	v27.16b, v27.16b, v0.16b, v12.16b
	rax1	v30.2d, v27.2d, v29.2d
	rax1	v31.2d, v9.2d, v23.2d
	rax1	v9.2d, v19.2d, v9.2d
	rax1	v19.2d, v29.2d, v19.2d
	rax1	v29.2d, v23.2d, v27.2d
	eor	v11.16b, v11.16b, v30.16b
	xar	v4.2d, v4.2d, v31.2d, #63
	xar	v24.2d, v24.2d, v19.2d, #2
	xar	v18.2d, v18.2d, v29.2d, #36
	xar	v2.2d, v2.2d, v9.2d, #37
	xar	v22.2d, v22.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v1.2d, v1.2d, v19.2d, #58
	xar	v21.2d, v21.2d, v29.2d, #9
	xar	v7.2d, v7.2d, v9.2d, #44
	xar	v8.2d, v8.2d, v30.2d, #61
	xar	v16.2d, v16.2d, v31.2d, #54
	xar	v26.2d, v26.2d, v19.2d, #21
	xar	v28.2d, v28.2d, v29.2d, #39
	xar	v17.2d, v17.2d, v9.2d, #25
	xar	v20.2d, v20.2d, v30.2d, #23
	xar	v15.2d, v15.2d, v31.2d, #19
	xar	v3.2d, v3.2d, v19.2d, #49
	xar	v5.2d, v5.2d, v29.2d, #43
	xar	v0.2d, v0.2d, v9.2d, #56
	xar	v25.2d, v25.2d, v30.2d, #46
	xar	v14.2d, v14.2d, v31.2d, #62
	xar	v13.2d, v13.2d, v19.2d, #3
	xar	v10.2d, v10.2d, v29.2d, #8
	xar	v12.2d, v12.2d, v9.2d, #50
	bcax	v9.16b, v11.16b, v26.16b, v6.16b
	bcax	v29.16b, v6.16b, v5.16b, v26.16b
	bcax	v23.16b, v26.16b, v12.16b, v5.16b
	bcax	v19.16b, v5.16b, v11.16b, v12.16b
	bcax	v27.16b, v12.16b, v6.16b, v11.16b
	bcax	v11.16b, v18.16b, v8.16b, v7.16b
	bcax	v6.16b, v7.16b, v15.16b, v8.16b
	bcax	v26.16b, v8.16b, v13.16b, v15.16b
	bcax	v5.16b, v15.16b, v18.16b, v13.16b
	bcax	v12.16b, v13.16b, v7.16b, v18.16b
	bcax	v18.16b, v4.16b, v28.16b, v1.16b
	bcax	v7.16b, v1.16b, v0.16b, v28.16b
	bcax	v8.16b, v28.16b, v25.16b, v0.16b
	bcax	v15.16b, v0.16b, v4.16b, v25.16b
	bcax	v13.16b, v25.16b, v1.16b, v4.16b
	bcax	v4.16b, v2.16b, v16.16b, v22.16b
	bcax	v1.16b, v22.16b, v3.16b, v16.16b
	bcax	v28.16b, v16.16b, v10.16b, v3.16b
	bcax	v0.16b, v3.16b, v2.16b, v10.16b
	bcax	v25.16b, v10.16b, v22.16b, v2.16b
	bcax	v2.16b, v24.16b, v17.16b, v21.16b
	bcax	v22.16b, v21.16b, v20.16b, v17.16b
	bcax	v16.16b, v17.16b, v14.16b, v20.16b
	bcax	v3.16b, v20.16b, v24.16b, v14.16b
	bcax	v10.16b, v14.16b, v21.16b, v24.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v9.16b, v9.16b, v30.16b
	/* Round 7 */
	eor3	v24.16b, v9.16b, v11.16b, v18.16b
	eor3	v21.16b, v29.16b, v6.16b, v7.16b
	eor3	v17.16b, v23.16b, v26.16b, v8.16b
	eor3	v20.16b, v19.16b, v5.16b, v15.16b
	eor3	v14.16b, v27.16b, v12.16b, v13.16b
	eor3	v24.16b, v24.16b, v4.16b, v2.16b
	eor3	v21.16b, v21.16b, v1.16b, v22.16b
	eor3	v17.16b, v17.16b, v28.16b, v16.16b
	eor3	v20.16b, v20.16b, v0.16b, v3.16b
	eor3	v14.16b, v14.16b, v25.16b, v10.16b
	rax1	v30.2d, v14.2d, v21.2d
	rax1	v31.2d, v24.2d, v17.2d
	rax1	v24.2d, v20.2d, v24.2d
	rax1	v20.2d, v21.2d, v20.2d
	rax1	v21.2d, v17.2d, v14.2d
	eor	v9.16b, v9.16b, v30.16b
	xar	v29.2d, v29.2d, v31.2d, #63
	xar	v23.2d, v23.2d, v20.2d, #2
	xar	v19.2d, v19.2d, v21.2d, #36
	xar	v27.2d, v27.2d, v24.2d, #37
	xar	v11.2d, v11.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v26.2d, v26.2d, v20.2d, #58
	xar	v5.2d, v5.2d, v21.2d, #9
	xar	v12.2d, v12.2d, v24.2d, #44
	xar	v18.2d, v18.2d, v30.2d, #61
	xar	v7.2d, v7.2d, v31.2d, #54
	xar	v8.2d, v8.2d, v20.2d, #21
	xar	v15.2d, v15.2d, v21.2d, #39
	xar	v13.2d, v13.2d, v24.2d, #25
	xar	v4.2d, v4.2d, v30.2d, #23
	xar	v1.2d, v1.2d, v31.2d, #19
	xar	v28.2d, v28.2d, v20.2d, #49
	xar	v0.2d, v0.2d, v21.2d, #43
	xar	v25.2d, v25.2d, v24.2d, #56
	xar	v2.2d, v2.2d, v30.2d, #46
	xar	v22.2d, v22.2d, v31.2d, #62
	xar	v16.2d, v16.2d, v20.2d, #3
	xar	v3.2d, v3.2d, v21.2d, #8
	xar	v10.2d, v10.2d, v24.2d, #50
	bcax	v24.16b, v9.16b, v8.16b, v6.16b
	bcax	v21.16b, v6.16b, v0.16b, v8.16b
	bcax	v17.16b, v8.16b, v10.16b, v0.16b
	bcax	v20.16b, v0.16b, v9.16b, v10.16b
	bcax	v14.16b, v10.16b, v6.16b, v9.16b
	bcax	v9.16b, v19.16b, v18.16b, v12.16b
	bcax	v6.16b, v12.16b, v1.16b, v18.16b
	bcax	v8.16b, v18.16b, v16.16b, v1.16b
	bcax	v0.16b, v1.16b, v19.16b, v16.16b
	bcax	v10.16b, v16.16b, v12.16b, v19.16b
	bcax	v19.16b, v29.16b, v15.16b, v26.16b
	bcax	v12.16b, v26.16b, v25.16b, v15.16b
	bcax	v18.16b, v15.16b, v2.16b, v25.16b
	bcax	v1.16b, v25.16b, v29.16b, v2.16b
	bcax	v16.16b, v2.16b, v26.16b, v29.16b
	bcax	v29.16b, v27.16b, v7.16b, v11.16b
	bcax	v26.16b, v11.16b, v28.16b, v7.16b
	bcax	v15.16b, v7.16b, v3.16b, v28.16b
	bcax	v25.16b, v28.16b, v27.16b, v3.16b
	bcax	v2.16b, v3.16b, v11.16b, v27.16b
	bcax	v27.16b, v23.16b, v13.16b, v5.16b
	bcax	v11.16b, v5.16b, v4.16b, v13.16b
	bcax	v7.16b, v13.16b, v22.16b, v4.16b
	bcax	v28.16b, v4.16b, v23.16b, v22.16b
	bcax	v3.16b, v22.16b, v5.16b, v23.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v24.16b, v24.16b, v30.16b
	/* Round 8 */
	eor3	v23.16b, v24.16b, v9.16b, v19.16b
	eor3	v5.16b, v21.16b, v6.16b, v12.16b
	eor3	v13.16b, v17.16b, v8.16b, v18.16b
	eor3	v4.16b, v20.16b, v0.16b, v1.16b
	eor3	v22.16b, v14.16b, v10.16b, v16.16b
	eor3	v23.16b, v23.16b, v29.16b, v27.16b
	eor3	v5.16b, v5.16b, v26.16b, v11.16b
	eor3	v13.16b, v13.16b, v15.16b, v7.16b
	eor3	v4.16b, v4.16b, v25.16b, v28.16b
	eor3	v22.16b, v22.16b, v2.16b, v3.16b
	rax1	v30.2d, v22.2d, v5.2d
	rax1	v31.2d, v23.2d, v13.2d
	rax1	v23.2d, v4.2d, v23.2d
	rax1	v4.2d, v5.2d, v4.2d
	rax1	v5.2d, v13.2d, v22.2d
	eor	v24.16b, v24.16b, v30.16b
	xar	v21.2d, v21.2d, v31.2d, #63
	xar	v17.2d, v17.2d, v4.2d, #2
	xar	v20.2d, v20.2d, v5.2d, #36
	xar	v14.2d, v14.2d, v23.2d, #37
	xar	v9.2d, v9.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v8.2d, v8.2d, v4.2d, #58
	xar	v0.2d, v0.2d, v5.2d, #9
	xar	v10.2d, v10.2d, v23.2d, #44
	xar	v19.2d, v19.2d, v30.2d, #61
	xar	v12.2d, v12.2d, v31.2d, #54
	xar	v18.2d, v18.2d, v4.2d, #21
	xar	v1.2d, v1.2d, v5.2d, #39
	xar	v16.2d, v16.2d, v23.2d, #25
	xar	v29.2d, v29.2d, v30.2d, #23
	xar	v26.2d, v26.2d, v31.2d, #19
	xar	v15.2d, v15.2d, v4.2d, #49
	xar	v25.2d, v25.2d, v5.2d, #43
	xar	v2.2d, v2.2d, v23.2d, #56
	xar	v27.2d, v27.2d, v30.2d, #46
	xar	v11.2d, v11.2d, v31.2d, #62
	xar	v7.2d, v7.2d, v4.2d, #3
	xar	v28.2d, v28.2d, v5.2d, #8
	xar	v3.2d, v3.2d, v23.2d, #50
	bcax	v23.16b, v24.16b, v18.16b, v6.16b
	bcax	v5.16b, v6.16b, v25.16b, v18.16b
	bcax	v13.16b, v18.16b, v3.16b, v25.16b
	bcax	v4.16b, v25.16b, v24.16b, v3.16b
	bcax	v22.16b, v3.16b, v6.16b, v24.16b
	bcax	v24.16b, v20.16b, v19.16b, v10.16b
	bcax	v6.16b, v10.16b, v26.16b, v19.16b
	bcax	v18.16b, v19.16b, v7.16b, v26.16b
	bcax	v25.16b, v26.16b, v20.16b, v7.16b
	bcax	v3.16b, v7.16b, v10.16b, v20.16b
	bcax	v20.16b, v21.16b, v1.16b, v8.16b
	bcax	v10.16b, v8.16b, v2.16b, v1.16b
	bcax	v19.16b, v1.16b, v27.16b, v2.16b
	bcax	v26.16b, v2.16b, v21.16b, v27.16b
	bcax	v7.16b, v27.16b, v8.16b, v21.16b
	bcax	v21.16b, v14.16b, v12.16b, v9.16b
	bcax	v8.16b, v9.16b, v15.16b, v12.16b
	bcax	v1.16b, v12.16b, v28.16b, v15.16b
	bcax	v2.16b, v15.16b, v14.16b, v28.16b
	bcax	v27.16b, v28.16b, v9.16b, v14.16b
	bcax	v14.16b, v17.16b, v16.16b, v0.16b
	bcax	v9.16b, v0.16b, v29.16b, v16.16b
	bcax	v12.16b, v16.16b, v11.16b, v29.16b
	bcax	v15.16b, v29.16b, v17.16b, v11.16b
	bcax	v28.16b, v11.16b, v0.16b, v17.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v23.16b, v23.16b, v30.16b
	/* Round 9 */
	eor3	v17.16b, v23.16b, v24.16b, v20.16b
	eor3	v0.16b, v5.16b, v6.16b, v10.16b
	eor3	v16.16b, v13.16b, v18.16b, v19.16b
	eor3	v29.16b, v4.16b, v25.16b, v26.16b
	eor3	v11.16b, v22.16b, v3.16b, v7.16b
	eor3	v17.16b, v17.16b, v21.16b, v14.16b
	eor3	v0.16b, v0.16b, v8.16b, v9.16b
	eor3	v16.16b, v16.16b, v1.16b, v12.16b
	eor3	v29.16b, v29.16b, v2.16b, v15.16b
	eor3	v11.16b, v11.16b, v27.16b, v28.16b
	rax1	v30.2d, v11.2d, v0.2d
	rax1	v31.2d, v17.2d, v16.2d
	rax1	v17.2d, v29.2d, v17.2d
	rax1	v29.2d, v0.2d, v29.2d
	rax1	v0.2d, v16.2d, v11.2d
	eor	v23.16b, v23.16b, v30.16b
	xar	v5.2d, v5.2d, v31.2d, #63
	xar	v13.2d, v13.2d, v29.2d, #2
	xar	v4.2d, v4.2d, v0.2d, #36
	xar	v22.2d, v22.2d, v17.2d, #37
	xar	v24.2d, v24.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v18.2d, v18.2d, v29.2d, #58
	xar	v25.2d, v25.2d, v0.2d, #9
	xar	v3.2d, v3.2d, v17.2d, #44
	xar	v20.2d, v20.2d, v30.2d, #61
	xar	v10.2d, v10.2d, v31.2d, #54
	xar	v19.2d, v19.2d, v29.2d, #21
	xar	v26.2d, v26.2d, v0.2d, #39
	xar	v7.2d, v7.2d, v17.2d, #25
	xar	v21.2d, v21.2d, v30.2d, #23
	xar	v8.2d, v8.2d, v31.2d, #19
	xar	v1.2d, v1.2d, v29.2d, #49
	xar	v2.2d, v2.2d, v0.2d, #43
	xar	v27.2d, v27.2d, v17.2d, #56
	xar	v14.2d, v14.2d, v30.2d, #46
	xar	v9.2d, v9.2d, v31.2d, #62
	xar	v12.2d, v12.2d, v29.2d, #3
	xar	v15.2d, v15.2d, v0.2d, #8
	xar	v28.2d, v28.2d, v17.2d, #50
	bcax	v17.16b, v23.16b, v19.16b, v6.16b
	bcax	v0.16b, v6.16b, v2.16b, v19.16b
	bcax	v16.16b, v19.16b, v28.16b, v2.16b
	bcax	v29.16b, v2.16b, v23.16b, v28.16b
	bcax	v11.16b, v28.16b, v6.16b, v23.16b
	bcax	v23.16b, v4.16b, v20.16b, v3.16b
	bcax	v6.16b, v3.16b, v8.16b, v20.16b
	bcax	v19.16b, v20.16b, v12.16b, v8.16b
	bcax	v2.16b, v8.16b, v4.16b, v12.16b
	bcax	v28.16b, v12.16b, v3.16b, v4.16b
	bcax	v4.16b, v5.16b, v26.16b, v18.16b
	bcax	v3.16b, v18.16b, v27.16b, v26.16b
	bcax	v20.16b, v26.16b, v14.16b, v27.16b
	bcax	v8.16b, v27.16b, v5.16b, v14.16b
	bcax	v12.16b, v14.16b, v18.16b, v5.16b
	bcax	v5.16b, v22.16b, v10.16b, v24.16b
	bcax	v18.16b, v24.16b, v1.16b, v10.16b
	bcax	v26.16b, v10.16b, v15.16b, v1.16b
	bcax	v27.16b, v1.16b, v22.16b, v15.16b
	bcax	v14.16b, v15.16b, v24.16b, v22.16b
	bcax	v22.16b, v13.16b, v7.16b, v25.16b
	bcax	v24.16b, v25.16b, v21.16b, v7.16b
	bcax	v10.16b, v7.16b, v9.16b, v21.16b
	bcax	v1.16b, v21.16b, v13.16b, v9.16b
	bcax	v15.16b, v9.16b, v25.16b, v13.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v17.16b, v17.16b, v30.16b
	/* Round 10 */
	eor3	v13.16b, v17.16b, v23.16b, v4.16b
	eor3	v25.16b, v0.16b, v6.16b, v3.16b
	eor3	v7.16b, v16.16b, v19.16b, v20.16b
	eor3	v21.16b, v29.16b, v2.16b, v8.16b
	eor3	v9.16b, v11.16b, v28.16b, v12.16b
	eor3	v13.16b, v13.16b, v5.16b, v22.16b
	eor3	v25.16b, v25.16b, v18.16b, v24.16b
	eor3	v7.16b, v7.16b, v26.16b, v10.16b
	eor3	v21.16b, v21.16b, v27.16b, v1.16b
	eor3	v9.16b, v9.16b, v14.16b, v15.16b
	rax1	v30.2d, v9.2d, v25.2d
	rax1	v31.2d, v13.2d, v7.2d
	rax1	v13.2d, v21.2d, v13.2d
	rax1	v21.2d, v25.2d, v21.2d
	rax1	v25.2d, v7.2d, v9.2d
	eor	v17.16b, v17.16b, v30.16b
	xar	v0.2d, v0.2d, v31.2d, #63
	xar	v16.2d, v16.2d, v21.2d, #2
	xar	v29.2d, v29.2d, v25.2d, #36
	xar	v11.2d, v11.2d, v13.2d, #37
	xar	v23.2d, v23.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v19.2d, v19.2d, v21.2d, #58
	xar	v2.2d, v2.2d, v25.2d, #9
	xar	v28.2d, v28.2d, v13.2d, #44
	xar	v4.2d, v4.2d, v30.2d, #61
	xar	v3.2d, v3.2d, v31.2d, #54
	xar	v20.2d, v20.2d, v21.2d, #21
	xar	v8.2d, v8.2d, v25.2d, #39
	xar	v12.2d, v12.2d, v13.2d, #25
	xar	v5.2d, v5.2d, v30.2d, #23
	xar	v18.2d, v18.2d, v31.2d, #19
	xar	v26.2d, v26.2d, v21.2d, #49
	xar	v27.2d, v27.2d, v25.2d, #43
	xar	v14.2d, v14.2d, v13.2d, #56
	xar	v22.2d, v22.2d, v30.2d, #46
	xar	v24.2d, v24.2d, v31.2d, #62
	xar	v10.2d, v10.2d, v21.2d, #3
	xar	v1.2d, v1.2d, v25.2d, #8
	xar	v15.2d, v15.2d, v13.2d, #50
	bcax	v13.16b, v17.16b, v20.16b, v6.16b
	bcax	v25.16b, v6.16b, v27.16b, v20.16b
	bcax	v7.16b, v20.16b, v15.16b, v27.16b
	bcax	v21.16b, v27.16b, v17.16b, v15.16b
	bcax	v9.16b, v15.16b, v6.16b, v17.16b
	bcax	v17.16b, v29.16b, v4.16b, v28.16b
	bcax	v6.16b, v28.16b, v18.16b, v4.16b
	bcax	v20.16b, v4.16b, v10.16b, v18.16b
	bcax	v27.16b, v18.16b, v29.16b, v10.16b
	bcax	v15.16b, v10.16b, v28.16b, v29.16b
	bcax	v29.16b, v0.16b, v8.16b, v19.16b
	bcax	v28.16b, v19.16b, v14.16b, v8.16b
	bcax	v4.16b, v8.16b, v22.16b, v14.16b
	bcax	v18.16b, v14.16b, v0.16b, v22.16b
	bcax	v10.16b, v22.16b, v19.16b, v0.16b
	bcax	v0.16b, v11.16b, v3.16b, v23.16b
	bcax	v19.16b, v23.16b, v26.16b, v3.16b
	bcax	v8.16b, v3.16b, v1.16b, v26.16b
	bcax	v14.16b, v26.16b, v11.16b, v1.16b
	bcax	v22.16b, v1.16b, v23.16b, v11.16b
	bcax	v11.16b, v16.16b, v12.16b, v2.16b
	bcax	v23.16b, v2.16b, v5.16b, v12.16b
	bcax	v3.16b, v12.16b, v24.16b, v5.16b
	bcax	v26.16b, v5.16b, v16.16b, v24.16b
	bcax	v1.16b, v24.16b, v2.16b, v16.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v13.16b, v13.16b, v30.16b
	/* Round 11 */
	eor3	v16.16b, v13.16b, v17.16b, v29.16b
	eor3	v2.16b, v25.16b, v6.16b, v28.16b
	eor3	v12.16b, v7.16b, v20.16b, v4.16b
	eor3	v5.16b, v21.16b, v27.16b, v18.16b
	eor3	v24.16b, v9.16b, v15.16b, v10.16b
	eor3	v16.16b, v16.16b, v0.16b, v11.16b
	eor3	v2.16b, v2.16b, v19.16b, v23.16b
	eor3	v12.16b, v12.16b, v8.16b, v3.16b
	eor3	v5.16b, v5.16b, v14.16b, v26.16b
	eor3	v24.16b, v24.16b, v22.16b, v1.16b
	rax1	v30.2d, v24.2d, v2.2d
	rax1	v31.2d, v16.2d, v12.2d
	rax1	v16.2d, v5.2d, v16.2d
	rax1	v5.2d, v2.2d, v5.2d
	rax1	v2.2d, v12.2d, v24.2d
	eor	v13.16b, v13.16b, v30.16b
	xar	v25.2d, v25.2d, v31.2d, #63
	xar	v7.2d, v7.2d, v5.2d, #2
	xar	v21.2d, v21.2d, v2.2d, #36
	xar	v9.2d, v9.2d, v16.2d, #37
	xar	v17.2d, v17.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v20.2d, v20.2d, v5.2d, #58
	xar	v27.2d, v27.2d, v2.2d, #9
	xar	v15.2d, v15.2d, v16.2d, #44
	xar	v29.2d, v29.2d, v30.2d, #61
	xar	v28.2d, v28.2d, v31.2d, #54
	xar	v4.2d, v4.2d, v5.2d, #21
	xar	v18.2d, v18.2d, v2.2d, #39
	xar	v10.2d, v10.2d, v16.2d, #25
	xar	v0.2d, v0.2d, v30.2d, #23
	xar	v19.2d, v19.2d, v31.2d, #19
	xar	v8.2d, v8.2d, v5.2d, #49
	xar	v14.2d, v14.2d, v2.2d, #43
	xar	v22.2d, v22.2d, v16.2d, #56
	xar	v11.2d, v11.2d, v30.2d, #46
	xar	v23.2d, v23.2d, v31.2d, #62
	xar	v3.2d, v3.2d, v5.2d, #3
	xar	v26.2d, v26.2d, v2.2d, #8
	xar	v1.2d, v1.2d, v16.2d, #50
	bcax	v16.16b, v13.16b, v4.16b, v6.16b
	bcax	v2.16b, v6.16b, v14.16b, v4.16b
	bcax	v12.16b, v4.16b, v1.16b, v14.16b
	bcax	v5.16b, v14.16b, v13.16b, v1.16b
	bcax	v24.16b, v1.16b, v6.16b, v13.16b
	bcax	v13.16b, v21.16b, v29.16b, v15.16b
	bcax	v6.16b, v15.16b, v19.16b, v29.16b
	bcax	v4.16b, v29.16b, v3.16b, v19.16b
	bcax	v14.16b, v19.16b, v21.16b, v3.16b
	bcax	v1.16b, v3.16b, v15.16b, v21.16b
	bcax	v21.16b, v25.16b, v18.16b, v20.16b
	bcax	v15.16b, v20.16b, v22.16b, v18.16b
	bcax	v29.16b, v18.16b, v11.16b, v22.16b
	bcax	v19.16b, v22.16b, v25.16b, v11.16b
	bcax	v3.16b, v11.16b, v20.16b, v25.16b
	bcax	v25.16b, v9.16b, v28.16b, v17.16b
	bcax	v20.16b, v17.16b, v8.16b, v28.16b
	bcax	v18.16b, v28.16b, v26.16b, v8.16b
	bcax	v22.16b, v8.16b, v9.16b, v26.16b
	bcax	v11.16b, v26.16b, v17.16b, v9.16b
	bcax	v9.16b, v7.16b, v10.16b, v27.16b
	bcax	v17.16b, v27.16b, v0.16b, v10.16b
	bcax	v28.16b, v10.16b, v23.16b, v0.16b
	bcax	v8.16b, v0.16b, v7.16b, v23.16b
	bcax	v26.16b, v23.16b, v27.16b, v7.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v16.16b, v16.16b, v30.16b
	/* Round 12 */
	eor3	v7.16b, v16.16b, v13.16b, v21.16b
	eor3	v27.16b, v2.16b, v6.16b, v15.16b
	eor3	v10.16b, v12.16b, v4.16b, v29.16b
	eor3	v0.16b, v5.16b, v14.16b, v19.16b
	eor3	v23.16b, v24.16b, v1.16b, v3.16b
	eor3	v7.16b, v7.16b, v25.16b, v9.16b
	eor3	v27.16b, v27.16b, v20.16b, v17.16b
	eor3	v10.16b, v10.16b, v18.16b, v28.16b
	eor3	v0.16b, v0.16b, v22.16b, v8.16b
	eor3	v23.16b, v23.16b, v11.16b, v26.16b
	rax1	v30.2d, v23.2d, v27.2d
	rax1	v31.2d, v7.2d, v10.2d
	rax1	v7.2d, v0.2d, v7.2d
	rax1	v0.2d, v27.2d, v0.2d
	rax1	v27.2d, v10.2d, v23.2d
	eor	v16.16b, v16.16b, v30.16b
	xar	v2.2d, v2.2d, v31.2d, #63
	xar	v12.2d, v12.2d, v0.2d, #2
	xar	v5.2d, v5.2d, v27.2d, #36
	xar	v24.2d, v24.2d, v7.2d, #37
	xar	v13.2d, v13.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v4.2d, v4.2d, v0.2d, #58
	xar	v14.2d, v14.2d, v27.2d, #9
	xar	v1.2d, v1.2d, v7.2d, #44
	xar	v21.2d, v21.2d, v30.2d, #61
	xar	v15.2d, v15.2d, v31.2d, #54
	xar	v29.2d, v29.2d, v0.2d, #21
	xar	v19.2d, v19.2d, v27.2d, #39
	xar	v3.2d, v3.2d, v7.2d, #25
	xar	v25.2d, v25.2d, v30.2d, #23
	xar	v20.2d, v20.2d, v31.2d, #19
	xar	v18.2d, v18.2d, v0.2d, #49
	xar	v22.2d, v22.2d, v27.2d, #43
	xar	v11.2d, v11.2d, v7.2d, #56
	xar	v9.2d, v9.2d, v30.2d, #46
	xar	v17.2d, v17.2d, v31.2d, #62
	xar	v28.2d, v28.2d, v0.2d, #3
	xar	v8.2d, v8.2d, v27.2d, #8
	xar	v26.2d, v26.2d, v7.2d, #50
	bcax	v7.16b, v16.16b, v29.16b, v6.16b
	bcax	v27.16b, v6.16b, v22.16b, v29.16b
	bcax	v10.16b, v29.16b, v26.16b, v22.16b
	bcax	v0.16b, v22.16b, v16.16b, v26.16b
	bcax	v23.16b, v26.16b, v6.16b, v16.16b
	bcax	v16.16b, v5.16b, v21.16b, v1.16b
	bcax	v6.16b, v1.16b, v20.16b, v21.16b
	bcax	v29.16b, v21.16b, v28.16b, v20.16b
	bcax	v22.16b, v20.16b, v5.16b, v28.16b
	bcax	v26.16b, v28.16b, v1.16b, v5.16b
	bcax	v5.16b, v2.16b, v19.16b, v4.16b
	bcax	v1.16b, v4.16b, v11.16b, v19.16b
	bcax	v21.16b, v19.16b, v9.16b, v11.16b
	bcax	v20.16b, v11.16b, v2.16b, v9.16b
	bcax	v28.16b, v9.16b, v4.16b, v2.16b
	bcax	v2.16b, v24.16b, v15.16b, v13.16b
	bcax	v4.16b, v13.16b, v18.16b, v15.16b
	bcax	v19.16b, v15.16b, v8.16b, v18.16b
	bcax	v11.16b, v18.16b, v24.16b, v8.16b
	bcax	v9.16b, v8.16b, v13.16b, v24.16b
	bcax	v24.16b, v12.16b, v3.16b, v14.16b
	bcax	v13.16b, v14.16b, v25.16b, v3.16b
	bcax	v15.16b, v3.16b, v17.16b, v25.16b
	bcax	v18.16b, v25.16b, v12.16b, v17.16b
	bcax	v8.16b, v17.16b, v14.16b, v12.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v7.16b, v7.16b, v30.16b
	/* Round 13 */
	eor3	v12.16b, v7.16b, v16.16b, v5.16b
	eor3	v14.16b, v27.16b, v6.16b, v1.16b
	eor3	v3.16b, v10.16b, v29.16b, v21.16b
	eor3	v25.16b, v0.16b, v22.16b, v20.16b
	eor3	v17.16b, v23.16b, v26.16b, v28.16b
	eor3	v12.16b, v12.16b, v2.16b, v24.16b
	eor3	v14.16b, v14.16b, v4.16b, v13.16b
	eor3	v3.16b, v3.16b, v19.16b, v15.16b
	eor3	v25.16b, v25.16b, v11.16b, v18.16b
	eor3	v17.16b, v17.16b, v9.16b, v8.16b
	rax1	v30.2d, v17.2d, v14.2d
	rax1	v31.2d, v12.2d, v3.2d
	rax1	v12.2d, v25.2d, v12.2d
	rax1	v25.2d, v14.2d, v25.2d
	rax1	v14.2d, v3.2d, v17.2d
	eor	v7.16b, v7.16b, v30.16b
	xar	v27.2d, v27.2d, v31.2d, #63
	xar	v10.2d, v10.2d, v25.2d, #2
	xar	v0.2d, v0.2d, v14.2d, #36
	xar	v23.2d, v23.2d, v12.2d, #37
	xar	v16.2d, v16.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v29.2d, v29.2d, v25.2d, #58
	xar	v22.2d, v22.2d, v14.2d, #9
	xar	v26.2d, v26.2d, v12.2d, #44
	xar	v5.2d, v5.2d, v30.2d, #61
	xar	v1.2d, v1.2d, v31.2d, #54
	xar	v21.2d, v21.2d, v25.2d, #21
	xar	v20.2d, v20.2d, v14.2d, #39
	xar	v28.2d, v28.2d, v12.2d, #25
	xar	v2.2d, v2.2d, v30.2d, #23
	xar	v4.2d, v4.2d, v31.2d, #19
	xar	v19.2d, v19.2d, v25.2d, #49
	xar	v11.2d, v11.2d, v14.2d, #43
	xar	v9.2d, v9.2d, v12.2d, #56
	xar	v24.2d, v24.2d, v30.2d, #46
	xar	v13.2d, v13.2d, v31.2d, #62
	xar	v15.2d, v15.2d, v25.2d, #3
	xar	v18.2d, v18.2d, v14.2d, #8
	xar	v8.2d, v8.2d, v12.2d, #50
	bcax	v12.16b, v7.16b, v21.16b, v6.16b
	bcax	v14.16b, v6.16b, v11.16b, v21.16b
	bcax	v3.16b, v21.16b, v8.16b, v11.16b
	bcax	v25.16b, v11.16b, v7.16b, v8.16b
	bcax	v17.16b, v8.16b, v6.16b, v7.16b
	bcax	v7.16b, v0.16b, v5.16b, v26.16b
	bcax	v6.16b, v26.16b, v4.16b, v5.16b
	bcax	v21.16b, v5.16b, v15.16b, v4.16b
	bcax	v11.16b, v4.16b, v0.16b, v15.16b
	bcax	v8.16b, v15.16b, v26.16b, v0.16b
	bcax	v0.16b, v27.16b, v20.16b, v29.16b
	bcax	v26.16b, v29.16b, v9.16b, v20.16b
	bcax	v5.16b, v20.16b, v24.16b, v9.16b
	bcax	v4.16b, v9.16b, v27.16b, v24.16b
	bcax	v15.16b, v24.16b, v29.16b, v27.16b
	bcax	v27.16b, v23.16b, v1.16b, v16.16b
	bcax	v29.16b, v16.16b, v19.16b, v1.16b
	bcax	v20.16b, v1.16b, v18.16b, v19.16b
	bcax	v9.16b, v19.16b, v23.16b, v18.16b
	bcax	v24.16b, v18.16b, v16.16b, v23.16b
	bcax	v23.16b, v10.16b, v28.16b, v22.16b
	bcax	v16.16b, v22.16b, v2.16b, v28.16b
	bcax	v1.16b, v28.16b, v13.16b, v2.16b
	bcax	v19.16b, v2.16b, v10.16b, v13.16b
	bcax	v18.16b, v13.16b, v22.16b, v10.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v12.16b, v12.16b, v30.16b
	/* Round 14 */
	eor3	v10.16b, v12.16b, v7.16b, v0.16b
	eor3	v22.16b, v14.16b, v6.16b, v26.16b
	eor3	v28.16b, v3.16b, v21.16b, v5.16b
	eor3	v2.16b, v25.16b, v11.16b, v4.16b
	eor3	v13.16b, v17.16b, v8.16b, v15.16b
	eor3	v10.16b, v10.16b, v27.16b, v23.16b
	eor3	v22.16b, v22.16b, v29.16b, v16.16b
	eor3	v28.16b, v28.16b, v20.16b, v1.16b
	eor3	v2.16b, v2.16b, v9.16b, v19.16b
	eor3	v13.16b, v13.16b, v24.16b, v18.16b
	rax1	v30.2d, v13.2d, v22.2d
	rax1	v31.2d, v10.2d, v28.2d
	rax1	v10.2d, v2.2d, v10.2d
	rax1	v2.2d, v22.2d, v2.2d
	rax1	v22.2d, v28.2d, v13.2d
	eor	v12.16b, v12.16b, v30.16b
	xar	v14.2d, v14.2d, v31.2d, #63
	xar	v3.2d, v3.2d, v2.2d, #2
	xar	v25.2d, v25.2d, v22.2d, #36
	xar	v17.2d, v17.2d, v10.2d, #37
	xar	v7.2d, v7.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v21.2d, v21.2d, v2.2d, #58
	xar	v11.2d, v11.2d, v22.2d, #9
	xar	v8.2d, v8.2d, v10.2d, #44
	xar	v0.2d, v0.2d, v30.2d, #61
	xar	v26.2d, v26.2d, v31.2d, #54
	xar	v5.2d, v5.2d, v2.2d, #21
	xar	v4.2d, v4.2d, v22.2d, #39
	xar	v15.2d, v15.2d, v10.2d, #25
	xar	v27.2d, v27.2d, v30.2d, #23
	xar	v29.2d, v29.2d, v31.2d, #19
	xar	v20.2d, v20.2d, v2.2d, #49
	xar	v9.2d, v9.2d, v22.2d, #43
	xar	v24.2d, v24.2d, v10.2d, #56
	xar	v23.2d, v23.2d, v30.2d, #46
	xar	v16.2d, v16.2d, v31.2d, #62
	xar	v1.2d, v1.2d, v2.2d, #3
	xar	v19.2d, v19.2d, v22.2d, #8
	xar	v18.2d, v18.2d, v10.2d, #50
	bcax	v10.16b, v12.16b, v5.16b, v6.16b
	bcax	v22.16b, v6.16b, v9.16b, v5.16b
	bcax	v28.16b, v5.16b, v18.16b, v9.16b
	bcax	v2.16b, v9.16b, v12.16b, v18.16b
	bcax	v13.16b, v18.16b, v6.16b, v12.16b
	bcax	v12.16b, v25.16b, v0.16b, v8.16b
	bcax	v6.16b, v8.16b, v29.16b, v0.16b
	bcax	v5.16b, v0.16b, v1.16b, v29.16b
	bcax	v9.16b, v29.16b, v25.16b, v1.16b
	bcax	v18.16b, v1.16b, v8.16b, v25.16b
	bcax	v25.16b, v14.16b, v4.16b, v21.16b
	bcax	v8.16b, v21.16b, v24.16b, v4.16b
	bcax	v0.16b, v4.16b, v23.16b, v24.16b
	bcax	v29.16b, v24.16b, v14.16b, v23.16b
	bcax	v1.16b, v23.16b, v21.16b, v14.16b
	bcax	v14.16b, v17.16b, v26.16b, v7.16b
	bcax	v21.16b, v7.16b, v20.16b, v26.16b
	bcax	v4.16b, v26.16b, v19.16b, v20.16b
	bcax	v24.16b, v20.16b, v17.16b, v19.16b
	bcax	v23.16b, v19.16b, v7.16b, v17.16b
	bcax	v17.16b, v3.16b, v15.16b, v11.16b
	bcax	v7.16b, v11.16b, v27.16b, v15.16b
	bcax	v26.16b, v15.16b, v16.16b, v27.16b
	bcax	v20.16b, v27.16b, v3.16b, v16.16b
	bcax	v19.16b, v16.16b, v11.16b, v3.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v10.16b, v10.16b, v30.16b
	/* Round 15 */
	eor3	v3.16b, v10.16b, v12.16b, v25.16b
	eor3	v11.16b, v22.16b, v6.16b, v8.16b
	eor3	v15.16b, v28.16b, v5.16b, v0.16b
	eor3	v27.16b, v2.16b, v9.16b, v29.16b
	eor3	v16.16b, v13.16b, v18.16b, v1.16b
	eor3	v3.16b, v3.16b, v14.16b, v17.16b
	eor3	v11.16b, v11.16b, v21.16b, v7.16b
	eor3	v15.16b, v15.16b, v4.16b, v26.16b
	eor3	v27.16b, v27.16b, v24.16b, v20.16b
	eor3	v16.16b, v16.16b, v23.16b, v19.16b
	rax1	v30.2d, v16.2d, v11.2d
	rax1	v31.2d, v3.2d, v15.2d
	rax1	v3.2d, v27.2d, v3.2d
	rax1	v27.2d, v11.2d, v27.2d
	rax1	v11.2d, v15.2d, v16.2d
	eor	v10.16b, v10.16b, v30.16b
	xar	v22.2d, v22.2d, v31.2d, #63
	xar	v28.2d, v28.2d, v27.2d, #2
	xar	v2.2d, v2.2d, v11.2d, #36
	xar	v13.2d, v13.2d, v3.2d, #37
	xar	v12.2d, v12.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v5.2d, v5.2d, v27.2d, #58
	xar	v9.2d, v9.2d, v11.2d, #9
	xar	v18.2d, v18.2d, v3.2d, #44
	xar	v25.2d, v25.2d, v30.2d, #61
	xar	v8.2d, v8.2d, v31.2d, #54
	xar	v0.2d, v0.2d, v27.2d, #21
	xar	v29.2d, v29.2d, v11.2d, #39
	xar	v1.2d, v1.2d, v3.2d, #25
	xar	v14.2d, v14.2d, v30.2d, #23
	xar	v21.2d, v21.2d, v31.2d, #19
	xar	v4.2d, v4.2d, v27.2d, #49
	xar	v24.2d, v24.2d, v11.2d, #43
	xar	v23.2d, v23.2d, v3.2d, #56
	xar	v17.2d, v17.2d, v30.2d, #46
	xar	v7.2d, v7.2d, v31.2d, #62
	xar	v26.2d, v26.2d, v27.2d, #3
	xar	v20.2d, v20.2d, v11.2d, #8
	xar	v19.2d, v19.2d, v3.2d, #50
	bcax	v3.16b, v10.16b, v0.16b, v6.16b
	bcax	v11.16b, v6.16b, v24.16b, v0.16b
	bcax	v15.16b, v0.16b, v19.16b, v24.16b
	bcax	v27.16b, v24.16b, v10.16b, v19.16b
	bcax	v16.16b, v19.16b, v6.16b, v10.16b
	bcax	v10.16b, v2.16b, v25.16b, v18.16b
	bcax	v6.16b, v18.16b, v21.16b, v25.16b
	bcax	v0.16b, v25.16b, v26.16b, v21.16b
	bcax	v24.16b, v21.16b, v2.16b, v26.16b
	bcax	v19.16b, v26.16b, v18.16b, v2.16b
	bcax	v2.16b, v22.16b, v29.16b, v5.16b
	bcax	v18.16b, v5.16b, v23.16b, v29.16b
	bcax	v25.16b, v29.16b, v17.16b, v23.16b
	bcax	v21.16b, v23.16b, v22.16b, v17.16b
	bcax	v26.16b, v17.16b, v5.16b, v22.16b
	bcax	v22.16b, v13.16b, v8.16b, v12.16b
	bcax	v5.16b, v12.16b, v4.16b, v8.16b
	bcax	v29.16b, v8.16b, v20.16b, v4.16b
	bcax	v23.16b, v4.16b, v13.16b, v20.16b
	bcax	v17.16b, v20.16b, v12.16b, v13.16b
	bcax	v13.16b, v28.16b, v1.16b, v9.16b
	bcax	v12.16b, v9.16b, v14.16b, v1.16b
	bcax	v8.16b, v1.16b, v7.16b, v14.16b
	bcax	v4.16b, v14.16b, v28.16b, v7.16b
	bcax	v20.16b, v7.16b, v9.16b, v28.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v3.16b, v3.16b, v30.16b
	/* Round 16 */
	eor3	v28.16b, v3.16b, v10.16b, v2.16b
	eor3	v9.16b, v11.16b, v6.16b, v18.16b
	eor3	v1.16b, v15.16b, v0.16b, v25.16b
	eor3	v14.16b, v27.16b, v24.16b, v21.16b
	eor3	v7.16b, v16.16b, v19.16b, v26.16b
	eor3	v28.16b, v28.16b, v22.16b, v13.16b
	eor3	v9.16b, v9.16b, v5.16b, v12.16b
	eor3	v1.16b, v1.16b, v29.16b, v8.16b
	eor3	v14.16b, v14.16b, v23.16b, v4.16b
	eor3	v7.16b, v7.16b, v17.16b, v20.16b
	rax1	v30.2d, v7.2d, v9.2d
	rax1	v31.2d, v28.2d, v1.2d
	rax1	v28.2d, v14.2d, v28.2d
	rax1	v14.2d, v9.2d, v14.2d
	rax1	v9.2d, v1.2d, v7.2d
	eor	v3.16b, v3.16b, v30.16b
	xar	v11.2d, v11.2d, v31.2d, #63
	xar	v15.2d, v15.2d, v14.2d, #2
	xar	v27.2d, v27.2d, v9.2d, #36
	xar	v16.2d, v16.2d, v28.2d, #37
	xar	v10.2d, v10.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v0.2d, v0.2d, v14.2d, #58
	xar	v24.2d, v24.2d, v9.2d, #9
	xar	v19.2d, v19.2d, v28.2d, #44
	xar	v2.2d, v2.2d, v30.2d, #61
	xar	v18.2d, v18.2d, v31.2d, #54
	xar	v25.2d, v25.2d, v14.2d, #21
	xar	v21.2d, v21.2d, v9.2d, #39
	xar	v26.2d, v26.2d, v28.2d, #25
	xar	v22.2d, v22.2d, v30.2d, #23
	xar	v5.2d, v5.2d, v31.2d, #19
	xar	v29.2d, v29.2d, v14.2d, #49
	xar	v23.2d, v23.2d, v9.2d, #43
	xar	v17.2d, v17.2d, v28.2d, #56
	xar	v13.2d, v13.2d, v30.2d, #46
	xar	v12.2d, v12.2d, v31.2d, #62
	xar	v8.2d, v8.2d, v14.2d, #3
	xar	v4.2d, v4.2d, v9.2d, #8
	xar	v20.2d, v20.2d, v28.2d, #50
	bcax	v28.16b, v3.16b, v25.16b, v6.16b
	bcax	v9.16b, v6.16b, v23.16b, v25.16b
	bcax	v1.16b, v25.16b, v20.16b, v23.16b
	bcax	v14.16b, v23.16b, v3.16b, v20.16b
	bcax	v7.16b, v20.16b, v6.16b, v3.16b
	bcax	v3.16b, v27.16b, v2.16b, v19.16b
	bcax	v6.16b, v19.16b, v5.16b, v2.16b
	bcax	v25.16b, v2.16b, v8.16b, v5.16b
	bcax	v23.16b, v5.16b, v27.16b, v8.16b
	bcax	v20.16b, v8.16b, v19.16b, v27.16b
	bcax	v27.16b, v11.16b, v21.16b, v0.16b
	bcax	v19.16b, v0.16b, v17.16b, v21.16b
	bcax	v2.16b, v21.16b, v13.16b, v17.16b
	bcax	v5.16b, v17.16b, v11.16b, v13.16b
	bcax	v8.16b, v13.16b, v0.16b, v11.16b
	bcax	v11.16b, v16.16b, v18.16b, v10.16b
	bcax	v0.16b, v10.16b, v29.16b, v18.16b
	bcax	v21.16b, v18.16b, v4.16b, v29.16b
	bcax	v17.16b, v29.16b, v16.16b, v4.16b
	bcax	v13.16b, v4.16b, v10.16b, v16.16b
	bcax	v16.16b, v15.16b, v26.16b, v24.16b
	bcax	v10.16b, v24.16b, v22.16b, v26.16b
	bcax	v18.16b, v26.16b, v12.16b, v22.16b
	bcax	v29.16b, v22.16b, v15.16b, v12.16b
	bcax	v4.16b, v12.16b, v24.16b, v15.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v28.16b, v28.16b, v30.16b
	/* Round 17 */
	eor3	v15.16b, v28.16b, v3.16b, v27.16b
	eor3	v24.16b, v9.16b, v6.16b, v19.16b
	eor3	v26.16b, v1.16b, v25.16b, v2.16b
	eor3	v22.16b, v14.16b, v23.16b, v5.16b
	eor3	v12.16b, v7.16b, v20.16b, v8.16b
	eor3	v15.16b, v15.16b, v11.16b, v16.16b
	eor3	v24.16b, v24.16b, v0.16b, v10.16b
	eor3	v26.16b, v26.16b, v21.16b, v18.16b
	eor3	v22.16b, v22.16b, v17.16b, v29.16b
	eor3	v12.16b, v12.16b, v13.16b, v4.16b
	rax1	v30.2d, v12.2d, v24.2d
	rax1	v31.2d, v15.2d, v26.2d
	rax1	v15.2d, v22.2d, v15.2d
	rax1	v22.2d, v24.2d, v22.2d
	rax1	v24.2d, v26.2d, v12.2d
	eor	v28.16b, v28.16b, v30.16b
	xar	v9.2d, v9.2d, v31.2d, #63
	xar	v1.2d, v1.2d, v22.2d, #2
	xar	v14.2d, v14.2d, v24.2d, #36
	xar	v7.2d, v7.2d, v15.2d, #37
	xar	v3.2d, v3.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v25.2d, v25.2d, v22.2d, #58
	xar	v23.2d, v23.2d, v24.2d, #9
	xar	v20.2d, v20.2d, v15.2d, #44
	xar	v27.2d, v27.2d, v30.2d, #61
	xar	v19.2d, v19.2d, v31.2d, #54
	xar	v2.2d, v2.2d, v22.2d, #21
	xar	v5.2d, v5.2d, v24.2d, #39
	xar	v8.2d, v8.2d, v15.2d, #25
	xar	v11.2d, v11.2d, v30.2d, #23
	xar	v0.2d, v0.2d, v31.2d, #19
	xar	v21.2d, v21.2d, v22.2d, #49
	xar	v17.2d, v17.2d, v24.2d, #43
	xar	v13.2d, v13.2d, v15.2d, #56
	xar	v16.2d, v16.2d, v30.2d, #46
	xar	v10.2d, v10.2d, v31.2d, #62
	xar	v18.2d, v18.2d, v22.2d, #3
	xar	v29.2d, v29.2d, v24.2d, #8
	xar	v4.2d, v4.2d, v15.2d, #50
	bcax	v15.16b, v28.16b, v2.16b, v6.16b
	bcax	v24.16b, v6.16b, v17.16b, v2.16b
	bcax	v26.16b, v2.16b, v4.16b, v17.16b
	bcax	v22.16b, v17.16b, v28.16b, v4.16b
	bcax	v12.16b, v4.16b, v6.16b, v28.16b
	bcax	v28.16b, v14.16b, v27.16b, v20.16b
	bcax	v6.16b, v20.16b, v0.16b, v27.16b
	bcax	v2.16b, v27.16b, v18.16b, v0.16b
	bcax	v17.16b, v0.16b, v14.16b, v18.16b
	bcax	v4.16b, v18.16b, v20.16b, v14.16b
	bcax	v14.16b, v9.16b, v5.16b, v25.16b
	bcax	v20.16b, v25.16b, v13.16b, v5.16b
	bcax	v27.16b, v5.16b, v16.16b, v13.16b
	bcax	v0.16b, v13.16b, v9.16b, v16.16b
	bcax	v18.16b, v16.16b, v25.16b, v9.16b
	bcax	v9.16b, v7.16b, v19.16b, v3.16b
	bcax	v25.16b, v3.16b, v21.16b, v19.16b
	bcax	v5.16b, v19.16b, v29.16b, v21.16b
	bcax	v13.16b, v21.16b, v7.16b, v29.16b
	bcax	v16.16b, v29.16b, v3.16b, v7.16b
	bcax	v7.16b, v1.16b, v8.16b, v23.16b
	bcax	v3.16b, v23.16b, v11.16b, v8.16b
	bcax	v19.16b, v8.16b, v10.16b, v11.16b
	bcax	v21.16b, v11.16b, v1.16b, v10.16b
	bcax	v29.16b, v10.16b, v23.16b, v1.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v15.16b, v15.16b, v30.16b
	/* Round 18 */
	eor3	v1.16b, v15.16b, v28.16b, v14.16b
	eor3	v23.16b, v24.16b, v6.16b, v20.16b
	eor3	v8.16b, v26.16b, v2.16b, v27.16b
	eor3	v11.16b, v22.16b, v17.16b, v0.16b
	eor3	v10.16b, v12.16b, v4.16b, v18.16b
	eor3	v1.16b, v1.16b, v9.16b, v7.16b
	eor3	v23.16b, v23.16b, v25.16b, v3.16b
	eor3	v8.16b, v8.16b, v5.16b, v19.16b
	eor3	v11.16b, v11.16b, v13.16b, v21.16b
	eor3	v10.16b, v10.16b, v16.16b, v29.16b
	rax1	v30.2d, v10.2d, v23.2d
	rax1	v31.2d, v1.2d, v8.2d
	rax1	v1.2d, v11.2d, v1.2d
	rax1	v11.2d, v23.2d, v11.2d
	rax1	v23.2d, v8.2d, v10.2d
	eor	v15.16b, v15.16b, v30.16b
	xar	v24.2d, v24.2d, v31.2d, #63
	xar	v26.2d, v26.2d, v11.2d, #2
	xar	v22.2d, v22.2d, v23.2d, #36
	xar	v12.2d, v12.2d, v1.2d, #37
	xar	v28.2d, v28.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v2.2d, v2.2d, v11.2d, #58
	xar	v17.2d, v17.2d, v23.2d, #9
	xar	v4.2d, v4.2d, v1.2d, #44
	xar	v14.2d, v14.2d, v30.2d, #61
	xar	v20.2d, v20.2d, v31.2d, #54
	xar	v27.2d, v27.2d, v11.2d, #21
	xar	v0.2d, v0.2d, v23.2d, #39
	xar	v18.2d, v18.2d, v1.2d, #25
	xar	v9.2d, v9.2d, v30.2d, #23
	xar	v25.2d, v25.2d, v31.2d, #19
	xar	v5.2d, v5.2d, v11.2d, #49
	xar	v13.2d, v13.2d, v23.2d, #43
	xar	v16.2d, v16.2d, v1.2d, #56
	xar	v7.2d, v7.2d, v30.2d, #46
	xar	v3.2d, v3.2d, v31.2d, #62
	xar	v19.2d, v19.2d, v11.2d, #3
	xar	v21.2d, v21.2d, v23.2d, #8
	xar	v29.2d, v29.2d, v1.2d, #50
	bcax	v1.16b, v15.16b, v27.16b, v6.16b
	bcax	v23.16b, v6.16b, v13.16b, v27.16b
	bcax	v8.16b, v27.16b, v29.16b, v13.16b
	bcax	v11.16b, v13.16b, v15.16b, v29.16b
	bcax	v10.16b, v29.16b, v6.16b, v15.16b
	bcax	v15.16b, v22.16b, v14.16b, v4.16b
	bcax	v6.16b, v4.16b, v25.16b, v14.16b
	bcax	v27.16b, v14.16b, v19.16b, v25.16b
	bcax	v13.16b, v25.16b, v22.16b, v19.16b
	bcax	v29.16b, v19.16b, v4.16b, v22.16b
	bcax	v22.16b, v24.16b, v0.16b, v2.16b
	bcax	v4.16b, v2.16b, v16.16b, v0.16b
	bcax	v14.16b, v0.16b, v7.16b, v16.16b
	bcax	v25.16b, v16.16b, v24.16b, v7.16b
	bcax	v19.16b, v7.16b, v2.16b, v24.16b
	bcax	v24.16b, v12.16b, v20.16b, v28.16b
	bcax	v2.16b, v28.16b, v5.16b, v20.16b
	bcax	v0.16b, v20.16b, v21.16b, v5.16b
	bcax	v16.16b, v5.16b, v12.16b, v21.16b
	bcax	v7.16b, v21.16b, v28.16b, v12.16b
	bcax	v12.16b, v26.16b, v18.16b, v17.16b
	bcax	v28.16b, v17.16b, v9.16b, v18.16b
	bcax	v20.16b, v18.16b, v3.16b, v9.16b
	bcax	v5.16b, v9.16b, v26.16b, v3.16b
	bcax	v21.16b, v3.16b, v17.16b, v26.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v1.16b, v1.16b, v30.16b
	/* Round 19 */
	eor3	v26.16b, v1.16b, v15.16b, v22.16b
	eor3	v17.16b, v23.16b, v6.16b, v4.16b
	eor3	v18.16b, v8.16b, v27.16b, v14.16b
	eor3	v9.16b, v11.16b, v13.16b, v25.16b
	eor3	v3.16b, v10.16b, v29.16b, v19.16b
	eor3	v26.16b, v26.16b, v24.16b, v12.16b
	eor3	v17.16b, v17.16b, v2.16b, v28.16b
	eor3	v18.16b, v18.16b, v0.16b, v20.16b
	eor3	v9.16b, v9.16b, v16.16b, v5.16b
	eor3	v3.16b, v3.16b, v7.16b, v21.16b
	rax1	v30.2d, v3.2d, v17.2d
	rax1	v31.2d, v26.2d, v18.2d
	rax1	v26.2d, v9.2d, v26.2d
	rax1	v9.2d, v17.2d, v9.2d
	rax1	v17.2d, v18.2d, v3.2d
	eor	v1.16b, v1.16b, v30.16b
	xar	v23.2d, v23.2d, v31.2d, #63
	xar	v8.2d, v8.2d, v9.2d, #2
	xar	v11.2d, v11.2d, v17.2d, #36
	xar	v10.2d, v10.2d, v26.2d, #37
	xar	v15.2d, v15.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v27.2d, v27.2d, v9.2d, #58
	xar	v13.2d, v13.2d, v17.2d, #9
	xar	v29.2d, v29.2d, v26.2d, #44
	xar	v22.2d, v22.2d, v30.2d, #61
	xar	v4.2d, v4.2d, v31.2d, #54
	xar	v14.2d, v14.2d, v9.2d, #21
	xar	v25.2d, v25.2d, v17.2d, #39
	xar	v19.2d, v19.2d, v26.2d, #25
	xar	v24.2d, v24.2d, v30.2d, #23
	xar	v2.2d, v2.2d, v31.2d, #19
	xar	v0.2d, v0.2d, v9.2d, #49
	xar	v16.2d, v16.2d, v17.2d, #43
	xar	v7.2d, v7.2d, v26.2d, #56
	xar	v12.2d, v12.2d, v30.2d, #46
	xar	v28.2d, v28.2d, v31.2d, #62
	xar	v20.2d, v20.2d, v9.2d, #3
	xar	v5.2d, v5.2d, v17.2d, #8
	xar	v21.2d, v21.2d, v26.2d, #50
	bcax	v26.16b, v1.16b, v14.16b, v6.16b
	bcax	v17.16b, v6.16b, v16.16b, v14.16b
	bcax	v18.16b, v14.16b, v21.16b, v16.16b
	bcax	v9.16b, v16.16b, v1.16b, v21.16b
	bcax	v3.16b, v21.16b, v6.16b, v1.16b
	bcax	v1.16b, v11.16b, v22.16b, v29.16b
	bcax	v6.16b, v29.16b, v2.16b, v22.16b
	bcax	v14.16b, v22.16b, v20.16b, v2.16b
	bcax	v16.16b, v2.16b, v11.16b, v20.16b
	bcax	v21.16b, v20.16b, v29.16b, v11.16b
	bcax	v11.16b, v23.16b, v25.16b, v27.16b
	bcax	v29.16b, v27.16b, v7.16b, v25.16b
	bcax	v22.16b, v25.16b, v12.16b, v7.16b
	bcax	v2.16b, v7.16b, v23.16b, v12.16b
	bcax	v20.16b, v12.16b, v27.16b, v23.16b
	bcax	v23.16b, v10.16b, v4.16b, v15.16b
	bcax	v27.16b, v15.16b, v0.16b, v4.16b
	bcax	v25.16b, v4.16b, v5.16b, v0.16b
	bcax	v7.16b, v0.16b, v10.16b, v5.16b
	bcax	v12.16b, v5.16b, v15.16b, v10.16b
	bcax	v10.16b, v8.16b, v19.16b, v13.16b
	bcax	v15.16b, v13.16b, v24.16b, v19.16b
	bcax	v4.16b, v19.16b, v28.16b, v24.16b
	bcax	v0.16b, v24.16b, v8.16b, v28.16b
	bcax	v5.16b, v28.16b, v13.16b, v8.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v26.16b, v26.16b, v30.16b
	/* Round 20 */
	eor3	v8.16b, v26.16b, v1.16b, v11.16b
	eor3	v13.16b, v17.16b, v6.16b, v29.16b
	eor3	v19.16b, v18.16b, v14.16b, v22.16b
	eor3	v24.16b, v9.16b, v16.16b, v2.16b
	eor3	v28.16b, v3.16b, v21.16b, v20.16b
	eor3	v8.16b, v8.16b, v23.16b, v10.16b
	eor3	v13.16b, v13.16b, v27.16b, v15.16b
	eor3	v19.16b, v19.16b, v25.16b, v4.16b
	eor3	v24.16b, v24.16b, v7.16b, v0.16b
	eor3	v28.16b, v28.16b, v12.16b, v5.16b
	rax1	v30.2d, v28.2d, v13.2d
	rax1	v31.2d, v8.2d, v19.2d
	rax1	v8.2d, v24.2d, v8.2d
	rax1	v24.2d, v13.2d, v24.2d
	rax1	v13.2d, v19.2d, v28.2d
	eor	v26.16b, v26.16b, v30.16b
	xar	v17.2d, v17.2d, v31.2d, #63
	xar	v18.2d, v18.2d, v24.2d, #2
	xar	v9.2d, v9.2d, v13.2d, #36
	xar	v3.2d, v3.2d, v8.2d, #37
	xar	v1.2d, v1.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v14.2d, v14.2d, v24.2d, #58
	xar	v16.2d, v16.2d, v13.2d, #9
	xar	v21.2d, v21.2d, v8.2d, #44
	xar	v11.2d, v11.2d, v30.2d, #61
	xar	v29.2d, v29.2d, v31.2d, #54
	xar	v22.2d, v22.2d, v24.2d, #21
	xar	v2.2d, v2.2d, v13.2d, #39
	xar	v20.2d, v20.2d, v8.2d, #25
	xar	v23.2d, v23.2d, v30.2d, #23
	xar	v27.2d, v27.2d, v31.2d, #19
	xar	v25.2d, v25.2d, v24.2d, #49
	xar	v7.2d, v7.2d, v13.2d, #43
	xar	v12.2d, v12.2d, v8.2d, #56
	xar	v10.2d, v10.2d, v30.2d, #46
	xar	v15.2d, v15.2d, v31.2d, #62
	xar	v4.2d, v4.2d, v24.2d, #3
	xar	v0.2d, v0.2d, v13.2d, #8
	xar	v5.2d, v5.2d, v8.2d, #50
	bcax	v8.16b, v26.16b, v22.16b, v6.16b
	bcax	v13.16b, v6.16b, v7.16b, v22.16b
	bcax	v19.16b, v22.16b, v5.16b, v7.16b
	bcax	v24.16b, v7.16b, v26.16b, v5.16b
	bcax	v28.16b, v5.16b, v6.16b, v26.16b
	bcax	v26.16b, v9.16b, v11.16b, v21.16b
	bcax	v6.16b, v21.16b, v27.16b, v11.16b
	bcax	v22.16b, v11.16b, v4.16b, v27.16b
	bcax	v7.16b, v27.16b, v9.16b, v4.16b
	bcax	v5.16b, v4.16b, v21.16b, v9.16b
	bcax	v9.16b, v17.16b, v2.16b, v14.16b
	bcax	v21.16b, v14.16b, v12.16b, v2.16b
	bcax	v11.16b, v2.16b, v10.16b, v12.16b
	bcax	v27.16b, v12.16b, v17.16b, v10.16b
	bcax	v4.16b, v10.16b, v14.16b, v17.16b
	bcax	v17.16b, v3.16b, v29.16b, v1.16b
	bcax	v14.16b, v1.16b, v25.16b, v29.16b
	bcax	v2.16b, v29.16b, v0.16b, v25.16b
	bcax	v12.16b, v25.16b, v3.16b, v0.16b
	bcax	v10.16b, v0.16b, v1.16b, v3.16b
	bcax	v3.16b, v18.16b, v20.16b, v16.16b
	bcax	v1.16b, v16.16b, v23.16b, v20.16b
	bcax	v29.16b, v20.16b, v15.16b, v23.16b
	bcax	v25.16b, v23.16b, v18.16b, v15.16b
	bcax	v0.16b, v15.16b, v16.16b, v18.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v8.16b, v8.16b, v30.16b
	/* Round 21 */
	eor3	v18.16b, v8.16b, v26.16b, v9.16b
	eor3	v16.16b, v13.16b, v6.16b, v21.16b
	eor3	v20.16b, v19.16b, v22.16b, v11.16b
	eor3	v23.16b, v24.16b, v7.16b, v27.16b
	eor3	v15.16b, v28.16b, v5.16b, v4.16b
	eor3	v18.16b, v18.16b, v17.16b, v3.16b
	eor3	v16.16b, v16.16b, v14.16b, v1.16b
	eor3	v20.16b, v20.16b, v2.16b, v29.16b
	eor3	v23.16b, v23.16b, v12.16b, v25.16b
	eor3	v15.16b, v15.16b, v10.16b, v0.16b
	rax1	v30.2d, v15.2d, v16.2d
	rax1	v31.2d, v18.2d, v20.2d
	rax1	v18.2d, v23.2d, v18.2d
	rax1	v23.2d, v16.2d, v23.2d
	rax1	v16.2d, v20.2d, v15.2d
	eor	v8.16b, v8.16b, v30.16b
	xar	v13.2d, v13.2d, v31.2d, #63
	xar	v19.2d, v19.2d, v23.2d, #2
	xar	v24.2d, v24.2d, v16.2d, #36
	xar	v28.2d, v28.2d, v18.2d, #37
	xar	v26.2d, v26.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v22.2d, v22.2d, v23.2d, #58
	xar	v7.2d, v7.2d, v16.2d, #9
	xar	v5.2d, v5.2d, v18.2d, #44
	xar	v9.2d, v9.2d, v30.2d, #61
	xar	v21.2d, v21.2d, v31.2d, #54
	xar	v11.2d, v11.2d, v23.2d, #21
	xar	v27.2d, v27.2d, v16.2d, #39
	xar	v4.2d, v4.2d, v18.2d, #25
	xar	v17.2d, v17.2d, v30.2d, #23
	xar	v14.2d, v14.2d, v31.2d, #19
	xar	v2.2d, v2.2d, v23.2d, #49
	xar	v12.2d, v12.2d, v16.2d, #43
	xar	v10.2d, v10.2d, v18.2d, #56
	xar	v3.2d, v3.2d, v30.2d, #46
	xar	v1.2d, v1.2d, v31.2d, #62
	xar	v29.2d, v29.2d, v23.2d, #3
	xar	v25.2d, v25.2d, v16.2d, #8
	xar	v0.2d, v0.2d, v18.2d, #50
	bcax	v18.16b, v8.16b, v11.16b, v6.16b
	bcax	v16.16b, v6.16b, v12.16b, v11.16b
	bcax	v20.16b, v11.16b, v0.16b, v12.16b
	bcax	v23.16b, v12.16b, v8.16b, v0.16b
	bcax	v15.16b, v0.16b, v6.16b, v8.16b
	bcax	v8.16b, v24.16b, v9.16b, v5.16b
	bcax	v6.16b, v5.16b, v14.16b, v9.16b
	bcax	v11.16b, v9.16b, v29.16b, v14.16b
	bcax	v12.16b, v14.16b, v24.16b, v29.16b
	bcax	v0.16b, v29.16b, v5.16b, v24.16b
	bcax	v24.16b, v13.16b, v27.16b, v22.16b
	bcax	v5.16b, v22.16b, v10.16b, v27.16b
	bcax	v9.16b, v27.16b, v3.16b, v10.16b
	bcax	v14.16b, v10.16b, v13.16b, v3.16b
	bcax	v29.16b, v3.16b, v22.16b, v13.16b
	bcax	v13.16b, v28.16b, v21.16b, v26.16b
	bcax	v22.16b, v26.16b, v2.16b, v21.16b
	bcax	v27.16b, v21.16b, v25.16b, v2.16b
	bcax	v10.16b, v2.16b, v28.16b, v25.16b
	bcax	v3.16b, v25.16b, v26.16b, v28.16b
	bcax	v28.16b, v19.16b, v4.16b, v7.16b
	bcax	v26.16b, v7.16b, v17.16b, v4.16b
	bcax	v21.16b, v4.16b, v1.16b, v17.16b
	bcax	v2.16b, v17.16b, v19.16b, v1.16b
	bcax	v25.16b, v1.16b, v7.16b, v19.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v18.16b, v18.16b, v30.16b
	/* Round 22 */
	eor3	v19.16b, v18.16b, v8.16b, v24.16b
	eor3	v7.16b, v16.16b, v6.16b, v5.16b
	eor3	v4.16b, v20.16b, v11.16b, v9.16b
	eor3	v17.16b, v23.16b, v12.16b, v14.16b
	eor3	v1.16b, v15.16b, v0.16b, v29.16b
	eor3	v19.16b, v19.16b, v13.16b, v28.16b
	eor3	v7.16b, v7.16b, v22.16b, v26.16b
	eor3	v4.16b, v4.16b, v27.16b, v21.16b
	eor3	v17.16b, v17.16b, v10.16b, v2.16b
	eor3	v1.16b, v1.16b, v3.16b, v25.16b
	rax1	v30.2d, v1.2d, v7.2d
	rax1	v31.2d, v19.2d, v4.2d
	rax1	v19.2d, v17.2d, v19.2d
	rax1	v17.2d, v7.2d, v17.2d
	rax1	v7.2d, v4.2d, v1.2d
	eor	v18.16b, v18.16b, v30.16b
	xar	v16.2d, v16.2d, v31.2d, #63
	xar	v20.2d, v20.2d, v17.2d, #2
	xar	v23.2d, v23.2d, v7.2d, #36
	xar	v15.2d, v15.2d, v19.2d, #37
	xar	v8.2d, v8.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v11.2d, v11.2d, v17.2d, #58
	xar	v12.2d, v12.2d, v7.2d, #9
	xar	v0.2d, v0.2d, v19.2d, #44
	xar	v24.2d, v24.2d, v30.2d, #61
	xar	v5.2d, v5.2d, v31.2d, #54
	xar	v9.2d, v9.2d, v17.2d, #21
	xar	v14.2d, v14.2d, v7.2d, #39
	xar	v29.2d, v29.2d, v19.2d, #25
	xar	v13.2d, v13.2d, v30.2d, #23
	xar	v22.2d, v22.2d, v31.2d, #19
	xar	v27.2d, v27.2d, v17.2d, #49
	xar	v10.2d, v10.2d, v7.2d, #43
	xar	v3.2d, v3.2d, v19.2d, #56
	xar	v28.2d, v28.2d, v30.2d, #46
	xar	v26.2d, v26.2d, v31.2d, #62
	xar	v21.2d, v21.2d, v17.2d, #3
	xar	v2.2d, v2.2d, v7.2d, #8
	xar	v25.2d, v25.2d, v19.2d, #50
	bcax	v19.16b, v18.16b, v9.16b, v6.16b
	bcax	v7.16b, v6.16b, v10.16b, v9.16b
	bcax	v4.16b, v9.16b, v25.16b, v10.16b
	bcax	v17.16b, v10.16b, v18.16b, v25.16b
	bcax	v1.16b, v25.16b, v6.16b, v18.16b
	bcax	v18.16b, v23.16b, v24.16b, v0.16b
	bcax	v6.16b, v0.16b, v22.16b, v24.16b
	bcax	v9.16b, v24.16b, v21.16b, v22.16b
	bcax	v10.16b, v22.16b, v23.16b, v21.16b
	bcax	v25.16b, v21.16b, v0.16b, v23.16b
	bcax	v23.16b, v16.16b, v14.16b, v11.16b
	bcax	v0.16b, v11.16b, v3.16b, v14.16b
	bcax	v24.16b, v14.16b, v28.16b, v3.16b
	bcax	v22.16b, v3.16b, v16.16b, v28.16b
	bcax	v21.16b, v28.16b, v11.16b, v16.16b
	bcax	v16.16b, v15.16b, v5.16b, v8.16b
	bcax	v11.16b, v8.16b, v27.16b, v5.16b
	bcax	v14.16b, v5.16b, v2.16b, v27.16b
	bcax	v3.16b, v27.16b, v15.16b, v2.16b
	bcax	v28.16b, v2.16b, v8.16b, v15.16b
	bcax	v15.16b, v20.16b, v29.16b, v12.16b
	bcax	v8.16b, v12.16b, v13.16b, v29.16b
	bcax	v5.16b, v29.16b, v26.16b, v13.16b
	bcax	v27.16b, v13.16b, v20.16b, v26.16b
	bcax	v2.16b, v26.16b, v12.16b, v20.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v19.16b, v19.16b, v30.16b
	/* Round 23 */
	eor3	v20.16b, v19.16b, v18.16b, v23.16b
	eor3	v12.16b, v7.16b, v6.16b, v0.16b
	eor3	v29.16b, v4.16b, v9.16b, v24.16b
	eor3	v13.16b, v17.16b, v10.16b, v22.16b
	eor3	v26.16b, v1.16b, v25.16b, v21.16b
	eor3	v20.16b, v20.16b, v16.16b, v15.16b
	eor3	v12.16b, v12.16b, v11.16b, v8.16b
	eor3	v29.16b, v29.16b, v14.16b, v5.16b
	eor3	v13.16b, v13.16b, v3.16b, v27.16b
	eor3	v26.16b, v26.16b, v28.16b, v2.16b
	rax1	v30.2d, v26.2d, v12.2d
	rax1	v31.2d, v20.2d, v29.2d
	rax1	v20.2d, v13.2d, v20.2d
	rax1	v13.2d, v12.2d, v13.2d
	rax1	v12.2d, v29.2d, v26.2d
	eor	v19.16b, v19.16b, v30.16b
	xar	v7.2d, v7.2d, v31.2d, #63
	xar	v4.2d, v4.2d, v13.2d, #2
	xar	v17.2d, v17.2d, v12.2d, #36
	xar	v1.2d, v1.2d, v20.2d, #37
	xar	v18.2d, v18.2d, v30.2d, #28
	xar	v6.2d, v6.2d, v31.2d, #20
	xar	v9.2d, v9.2d, v13.2d, #58
	xar	v10.2d, v10.2d, v12.2d, #9
	xar	v25.2d, v25.2d, v20.2d, #44
	xar	v23.2d, v23.2d, v30.2d, #61
	xar	v0.2d, v0.2d, v31.2d, #54
	xar	v24.2d, v24.2d, v13.2d, #21
	xar	v22.2d, v22.2d, v12.2d, #39
	xar	v21.2d, v21.2d, v20.2d, #25
	xar	v16.2d, v16.2d, v30.2d, #23
	xar	v11.2d, v11.2d, v31.2d, #19
	xar	v14.2d, v14.2d, v13.2d, #49
	xar	v3.2d, v3.2d, v12.2d, #43
	xar	v28.2d, v28.2d, v20.2d, #56
	xar	v15.2d, v15.2d, v30.2d, #46
	xar	v8.2d, v8.2d, v31.2d, #62
	xar	v5.2d, v5.2d, v13.2d, #3
	xar	v27.2d, v27.2d, v12.2d, #8
	xar	v2.2d, v2.2d, v20.2d, #50
	bcax	v20.16b, v19.16b, v24.16b, v6.16b
	bcax	v12.16b, v6.16b, v3.16b, v24.16b
	bcax	v29.16b, v24.16b, v2.16b, v3.16b
	bcax	v13.16b, v3.16b, v19.16b, v2.16b
	bcax	v26.16b, v2.16b, v6.16b, v19.16b
	bcax	v19.16b, v17.16b, v23.16b, v25.16b
	bcax	v6.16b, v25.16b, v11.16b, v23.16b
	bcax	v24.16b, v23.16b, v5.16b, v11.16b
	bcax	v3.16b, v11.16b, v17.16b, v5.16b
	bcax	v2.16b, v5.16b, v25.16b, v17.16b
	bcax	v17.16b, v7.16b, v22.16b, v9.16b
	bcax	v25.16b, v9.16b, v28.16b, v22.16b
	bcax	v23.16b, v22.16b, v15.16b, v28.16b
	bcax	v11.16b, v28.16b, v7.16b, v15.16b
	bcax	v5.16b, v15.16b, v9.16b, v7.16b
	bcax	v7.16b, v1.16b, v0.16b, v18.16b
	bcax	v9.16b, v18.16b, v14.16b, v0.16b
	bcax	v22.16b, v0.16b, v27.16b, v14.16b
	bcax	v28.16b, v14.16b, v1.16b, v27.16b
	bcax	v15.16b, v27.16b, v18.16b, v1.16b
	bcax	v1.16b, v4.16b, v21.16b, v10.16b
	bcax	v18.16b, v10.16b, v16.16b, v21.16b
	bcax	v0.16b, v21.16b, v8.16b, v16.16b
	bcax	v14.16b, v16.16b, v4.16b, v8.16b
	bcax	v27.16b, v8.16b, v10.16b, v4.16b
	ld1r	{v30.2d}, [x1], #8
	eor	v20.16b, v20.16b, v30.16b
	str	q20, [x0, #0]
	str	q12, [x0, #16]
	str	q29, [x0, #32]
	str	q13, [x0, #48]
	str	q26, [x0, #64]
	str	q19, [x0, #80]
	str	q6, [x0, #96]
	str	q24, [x0, #112]
	str	q3, [x0, #128]
	str	q2, [x0, #144]
	str	q17, [x0, #160]
	str	q25, [x0, #176]
	str	q23, [x0, #192]
	str	q11, [x0, #208]
	str	q5, [x0, #224]
	str	q7, [x0, #240]
	str	q9, [x0, #256]
	str	q22, [x0, #272]
	str	q28, [x0, #288]
	str	q15, [x0, #304]
	str	q1, [x0, #320]
	str	q18, [x0, #336]
	str	q0, [x0, #352]
	str	q14, [x0, #368]
	str	q27, [x0, #384]

	ldp	q14, q15, [sp, #96]
	ldp	q12, q13, [sp, #64]
	ldp	q10, q11, [sp, #32]
	ldp	q8,  q9,  [sp], #128
	ret
FUNC_END SYM(hw_keccak_f1600_x2_arm64_asm)

/* Baseline ARMv8-A scalar Keccak-f[1600] fallback (no FEAT_SHA3 required). */
FUNC_START SYM(hw_keccak_f1600_scalar_arm64_asm), 4
	stp	x19, x20, [sp, #-80]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	sub	sp, sp, #208			/* B[25] scratch (16-byte aligned) */

	LOAD_ADDR x1, LSYM(keccak_rc)
	mov	x2, #24

	.p2align 4
LSYM(ksc_round):
	/* Theta parity C[0..4] in x3..x7 */
	ldp	x3, x4, [x0, #0]
	ldp	x5, x6, [x0, #16]
	ldr	x7, [x0, #32]

	ldp	x8, x9, [x0, #40]
	eor	x3, x3, x8
	eor	x4, x4, x9
	ldp	x8, x9, [x0, #56]
	eor	x5, x5, x8
	eor	x6, x6, x9
	ldr	x8, [x0, #72]
	eor	x7, x7, x8

	ldp	x8, x9, [x0, #80]
	eor	x3, x3, x8
	eor	x4, x4, x9
	ldp	x8, x9, [x0, #96]
	eor	x5, x5, x8
	eor	x6, x6, x9
	ldr	x8, [x0, #112]
	eor	x7, x7, x8

	ldp	x8, x9, [x0, #120]
	eor	x3, x3, x8
	eor	x4, x4, x9
	ldp	x8, x9, [x0, #136]
	eor	x5, x5, x8
	eor	x6, x6, x9
	ldr	x8, [x0, #152]
	eor	x7, x7, x8

	ldp	x8, x9, [x0, #160]
	eor	x3, x3, x8
	eor	x4, x4, x9
	ldp	x8, x9, [x0, #176]
	eor	x5, x5, x8
	eor	x6, x6, x9
	ldr	x8, [x0, #192]
	eor	x7, x7, x8

	/* D[0..4] in x10..x14 using fused ror #63 (rotl 1) */
	eor	x10, x7, x4, ror #63
	eor	x11, x3, x5, ror #63
	eor	x12, x4, x6, ror #63
	eor	x13, x5, x7, ror #63
	eor	x14, x6, x3, ror #63

	/* Apply Theta + Rho + Pi into B[0..24] on stack */
.macro KSC_TRP src_idx, dreg, dst_idx, ror_imm
	ldr	x8, [x0, #(\src_idx * 8)]
	eor	x8, x8, \dreg
.if \ror_imm
	ror	x8, x8, #\ror_imm
.endif
	str	x8, [sp, #(\dst_idx * 8)]
.endm
	/* Row 0 */
	KSC_TRP  0, x10,  0,  0
	KSC_TRP  6, x11,  1, 20
	KSC_TRP 12, x12,  2, 21
	KSC_TRP 18, x13,  3, 43
	KSC_TRP 24, x14,  4, 50
	/* Row 1 */
	KSC_TRP  3, x13,  5, 36
	KSC_TRP  9, x14,  6, 44
	KSC_TRP 10, x10,  7, 61
	KSC_TRP 16, x11,  8, 19
	KSC_TRP 22, x12,  9,  3
	/* Row 2 */
	KSC_TRP  1, x11, 10, 63
	KSC_TRP  7, x12, 11, 58
	KSC_TRP 13, x13, 12, 39
	KSC_TRP 19, x14, 13, 56
	KSC_TRP 20, x10, 14, 46
	/* Row 3 */
	KSC_TRP  4, x14, 15, 37
	KSC_TRP  5, x10, 16, 28
	KSC_TRP 11, x11, 17, 54
	KSC_TRP 17, x12, 18, 49
	KSC_TRP 23, x13, 19,  8
	/* Row 4 */
	KSC_TRP  2, x12, 20,  2
	KSC_TRP  8, x13, 21,  9
	KSC_TRP 14, x14, 22, 25
	KSC_TRP 15, x10, 23, 23
	KSC_TRP 21, x11, 24, 62

	/* Chi + Iota back into state[0..24] using bic */
.macro KSC_CHI base, add_rc
	ldp	x3, x4, [sp, #((\base + 0) * 8)]
	ldp	x5, x6, [sp, #((\base + 2) * 8)]
	ldr	x7, [sp, #((\base + 4) * 8)]
	bic	x8,  x5, x4
	bic	x9,  x6, x5
	bic	x10, x7, x6
	bic	x11, x3, x7
	bic	x12, x4, x3
	eor	x8,  x3, x8
	eor	x9,  x4, x9
	eor	x10, x5, x10
	eor	x11, x6, x11
	eor	x12, x7, x12
.if \add_rc
	ldr	x13, [x1], #8
	eor	x8, x8, x13
.endif
	stp	x8,  x9,  [x0, #((\base + 0) * 8)]
	stp	x10, x11, [x0, #((\base + 2) * 8)]
	str	x12,      [x0, #((\base + 4) * 8)]
.endm
	KSC_CHI  0, 1
	KSC_CHI  5, 0
	KSC_CHI 10, 0
	KSC_CHI 15, 0
	KSC_CHI 20, 0

	subs	x2, x2, #1
	b.ne	LSYM(ksc_round)

	add	sp, sp, #208
	ldp	x27, x28, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #80
	ret
FUNC_END SYM(hw_keccak_f1600_scalar_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(keccak_rc):
	.quad 0x0000000000000001, 0x0000000000008082, 0x800000000000808a, 0x8000000080008000
	.quad 0x000000000000808b, 0x0000000080000001, 0x8000000080008081, 0x8000000000008009
	.quad 0x000000000000008a, 0x0000000000000088, 0x0000000080008009, 0x000000008000000a
	.quad 0x000000008000808b, 0x800000000000008b, 0x8000000000008089, 0x8000000000008003
	.quad 0x8000000000008002, 0x8000000000000080, 0x000000000000800a, 0x800000008000000a
	.quad 0x8000000080008081, 0x8000000000008080, 0x0000000080000001, 0x8000000080008008

#if defined(__APPLE__)
LSYM(sysctl_sha3_name):
	.asciz "hw.optional.armv8_2_sha3"
LSYM(sysctl_feat_sha3_name):
	.asciz "hw.optional.arm.FEAT_SHA3"
#endif

GNU_STACK_NOTE

#endif
