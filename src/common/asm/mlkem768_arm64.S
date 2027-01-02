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

.arch armv8-a

/* Load shared arithmetic constants into v27..v31.
 *   v31.8h = 3329  (q)
 *   v30.8h = -3327 (qinv)
 *   v29.8h = 20159 (barrett v)
 *   v28.4s = 1 << 25
 *   v27.8h = 1441  (invntt scale f)
 */
.macro LOAD_MLKEM_CONSTS
	movz	w16, #3329
	dup	v31.8h, w16
	movn	w16, #3326			/* ~3326 = -3327 */
	dup	v30.8h, w16
	movz	w16, #20159
	dup	v29.8h, w16
	movz	w16, #0x0200, lsl #16		/* 1 << 25 */
	dup	v28.4s, w16
	movz	w16, #1441
	dup	v27.8h, w16
.endm

/* Exact Montgomery multiply: out.8h = fqmul(a.8h, b.8h).
 * Equivalent to C montgomery_reduce((int32_t)a * b). Clobbers t0, t1, t2. */
.macro FQMUL_NEON out, a, b, t0, t1, t2
	smull	\t0\().4s, \a\().4h, \b\().4h
	smull2	\t1\().4s, \a\().8h, \b\().8h
	mul	\t2\().8h, \a\().8h, \b\().8h
	mul	\t2\().8h, \t2\().8h, v30.8h
	smlsl	\t0\().4s, \t2\().4h, v31.4h
	smlsl2	\t1\().4s, \t2\().8h, v31.8h
	uzp2	\out\().8h, \t0\().8h, \t1\().8h
.endm

/* Exact Barrett reduce: a.8h = barrett_reduce(a.8h). Clobbers t0, t1. */
.macro BARRETT_NEON a, t0, t1
	smull	\t0\().4s, \a\().4h, v29.4h
	smull2	\t1\().4s, \a\().8h, v29.8h
	add	\t0\().4s, \t0\().4s, v28.4s
	add	\t1\().4s, \t1\().4s, v28.4s
	sshr	\t0\().4s, \t0\().4s, #26
	sshr	\t1\().4s, \t1\().4s, #26
	uzp1	\t0\().8h, \t0\().8h, \t1\().8h
	mls	\a\().8h, \t0\().8h, v31.8h
.endm

/* Cooley-Tukey butterfly: (a, b) <- (a + fqmul(b, z), a - fqmul(b, z)). */
.macro CT_BFLY_NEON a, b, z, t0, t1, t2, t3
	FQMUL_NEON \t3, \b, \z, \t0, \t1, \t2
	sub	\b\().8h, \a\().8h, \t3\().8h
	add	\a\().8h, \a\().8h, \t3\().8h
.endm

/* Gentleman-Sande butterfly: (a, b) <- (barrett(a + b), fqmul(b - a, z)). */
.macro GS_BFLY_NEON a, b, z, t0, t1, t2, t3
	sub	\t3\().8h, \b\().8h, \a\().8h
	add	\a\().8h, \a\().8h, \b\().8h
	BARRETT_NEON \a, \t0, \t1
	FQMUL_NEON \b, \t3, \z, \t0, \t1, \t2
.endm

/*
 * void hw_mlkem768_ntt_arm64_asm(int16_t r[256], const int16_t zetas[128]);
 *   x0 = r, x1 = zetas
 */
FUNC_START SYM(hw_mlkem768_ntt_arm64_asm), 4
	LOAD_MLKEM_CONSTS

	/* Layer 1: len = 128, k = 1 */
	ldrh	w9, [x1, #2]
	dup	v4.8h, w9
	mov	x2, #0
LSYM(ntt_l1):
	add	x3, x0, x2
	ldr	q0, [x3]
	ldr	q1, [x3, #256]
	CT_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x3]
	str	q1, [x3, #256]
	add	x2, x2, #16
	cmp	x2, #256
	b.lo	LSYM(ntt_l1)

	/* Layer 2: len = 64, k = 2, 3 */
	ldrh	w9, [x1, #4]
	dup	v4.8h, w9
	ldrh	w10, [x1, #6]
	dup	v5.8h, w10
	mov	x2, #0
LSYM(ntt_l2):
	add	x3, x0, x2
	ldr	q0, [x3]
	ldr	q1, [x3, #128]
	CT_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x3]
	str	q1, [x3, #128]

	ldr	q0, [x3, #256]
	ldr	q1, [x3, #384]
	CT_BFLY_NEON v0, v1, v5, v16, v17, v18, v19
	str	q0, [x3, #256]
	str	q1, [x3, #384]
	add	x2, x2, #16
	cmp	x2, #128
	b.lo	LSYM(ntt_l2)

	/* Layer 3: len = 32, k = 4..7 */
	add	x3, x1, #8			/* &zetas[4] */
	mov	x2, #0
LSYM(ntt_l3):
	ldrh	w9, [x3], #2
	dup	v4.8h, w9
	add	x4, x0, x2
	mov	x5, #0
LSYM(ntt_l3_in):
	add	x6, x4, x5
	ldr	q0, [x6]
	ldr	q1, [x6, #64]
	CT_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x6]
	str	q1, [x6, #64]
	add	x5, x5, #16
	cmp	x5, #64
	b.lo	LSYM(ntt_l3_in)
	add	x2, x2, #128
	cmp	x2, #512
	b.lo	LSYM(ntt_l3)

	/* Layer 4: len = 16, k = 8..15 */
	add	x3, x1, #16			/* &zetas[8] */
	mov	x2, #0
LSYM(ntt_l4):
	ldrh	w9, [x3], #2
	dup	v4.8h, w9
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #32]
	CT_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	CT_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #32]
	add	x2, x2, #64
	cmp	x2, #512
	b.lo	LSYM(ntt_l4)

	/* Layers 5, 6, 7 (len = 8, 4, 2) in-register per 16-coeff chunk (v0, v1) */
	add	x3, x1, #32			/* &zetas[16] for len=8 */
	add	x4, x1, #64			/* &zetas[32] for len=4 */
	add	x5, x1, #128			/* &zetas[64] for len=2 */
	mov	x2, #0
LSYM(ntt_l567):
	add	x6, x0, x2
	ldp	q0, q1, [x6]

	/* len = 8 */
	ldrh	w9, [x3], #2
	dup	v4.8h, w9
	CT_BFLY_NEON v0, v1, v4, v16, v17, v18, v19

	/* len = 4: v2=[g0,g2], v3=[g1,g3] */
	ldrh	w9, [x4], #2
	ldrh	w10, [x4], #2
	dup	v4.8h, w9
	dup	v5.8h, w10
	ins	v4.d[1], v5.d[0]
	zip1	v2.2d, v0.2d, v1.2d
	zip2	v3.2d, v0.2d, v1.2d
	CT_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	zip1	v0.2d, v2.2d, v3.2d
	zip2	v1.2d, v2.2d, v3.2d

	/* len = 2: v2=[p0,p2,p4,p6], v3=[p1,p3,p5,p7] */
	ldrh	w9, [x5], #2
	ldrh	w10, [x5], #2
	ldrh	w11, [x5], #2
	ldrh	w12, [x5], #2
	dup	v4.8h, w9
	ins	v4.h[2], w10
	ins	v4.h[3], w10
	ins	v4.h[4], w11
	ins	v4.h[5], w11
	ins	v4.h[6], w12
	ins	v4.h[7], w12
	uzp1	v2.4s, v0.4s, v1.4s
	uzp2	v3.4s, v0.4s, v1.4s
	CT_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	zip1	v0.4s, v2.4s, v3.4s
	zip2	v1.4s, v2.4s, v3.4s

	stp	q0, q1, [x6]
	add	x2, x2, #32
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

	/* Layers 7, 6, 5 (len = 2, 4, 8) in-register per 16-coeff chunk */
	add	x5, x1, #254			/* &zetas[127] for len=2 */
	add	x4, x1, #126			/* &zetas[63] for len=4 */
	add	x3, x1, #62			/* &zetas[31] for len=8 */
	mov	x2, #0
LSYM(inv_l765):
	add	x6, x0, x2
	ldp	q0, q1, [x6]

	/* len = 2 */
	ldrh	w9, [x5], #-2
	ldrh	w10, [x5], #-2
	ldrh	w11, [x5], #-2
	ldrh	w12, [x5], #-2
	dup	v4.8h, w9
	ins	v4.h[2], w10
	ins	v4.h[3], w10
	ins	v4.h[4], w11
	ins	v4.h[5], w11
	ins	v4.h[6], w12
	ins	v4.h[7], w12
	uzp1	v2.4s, v0.4s, v1.4s
	uzp2	v3.4s, v0.4s, v1.4s
	GS_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	zip1	v0.4s, v2.4s, v3.4s
	zip2	v1.4s, v2.4s, v3.4s

	/* len = 4 */
	ldrh	w9, [x4], #-2
	ldrh	w10, [x4], #-2
	dup	v4.8h, w9
	dup	v5.8h, w10
	ins	v4.d[1], v5.d[0]
	zip1	v2.2d, v0.2d, v1.2d
	zip2	v3.2d, v0.2d, v1.2d
	GS_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	zip1	v0.2d, v2.2d, v3.2d
	zip2	v1.2d, v2.2d, v3.2d

	/* len = 8 */
	ldrh	w9, [x3], #-2
	dup	v4.8h, w9
	GS_BFLY_NEON v0, v1, v4, v16, v17, v18, v19

	stp	q0, q1, [x6]
	add	x2, x2, #32
	cmp	x2, #512
	b.lo	LSYM(inv_l765)

	/* Layer 4: len = 16, k = 15..8 */
	add	x3, x1, #30			/* &zetas[15] */
	mov	x2, #0
LSYM(inv_l4):
	ldrh	w9, [x3], #-2
	dup	v4.8h, w9
	add	x4, x0, x2
	ldp	q0, q2, [x4]
	ldp	q1, q3, [x4, #32]
	GS_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	GS_BFLY_NEON v2, v3, v4, v16, v17, v18, v19
	stp	q0, q2, [x4]
	stp	q1, q3, [x4, #32]
	add	x2, x2, #64
	cmp	x2, #512
	b.lo	LSYM(inv_l4)

	/* Layer 3: len = 32, k = 7..4 */
	add	x3, x1, #14			/* &zetas[7] */
	mov	x2, #0
LSYM(inv_l3):
	ldrh	w9, [x3], #-2
	dup	v4.8h, w9
	add	x4, x0, x2
	mov	x5, #0
LSYM(inv_l3_in):
	add	x6, x4, x5
	ldr	q0, [x6]
	ldr	q1, [x6, #64]
	GS_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x6]
	str	q1, [x6, #64]
	add	x5, x5, #16
	cmp	x5, #64
	b.lo	LSYM(inv_l3_in)
	add	x2, x2, #128
	cmp	x2, #512
	b.lo	LSYM(inv_l3)

	/* Layer 2: len = 64, k = 3, 2 */
	ldrh	w9, [x1, #6]
	dup	v4.8h, w9
	ldrh	w10, [x1, #4]
	dup	v5.8h, w10
	mov	x2, #0
LSYM(inv_l2):
	add	x3, x0, x2
	ldr	q0, [x3]
	ldr	q1, [x3, #128]
	GS_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x3]
	str	q1, [x3, #128]

	ldr	q0, [x3, #256]
	ldr	q1, [x3, #384]
	GS_BFLY_NEON v0, v1, v5, v16, v17, v18, v19
	str	q0, [x3, #256]
	str	q1, [x3, #384]
	add	x2, x2, #16
	cmp	x2, #128
	b.lo	LSYM(inv_l2)

	/* Layer 1: len = 128, k = 1 */
	ldrh	w9, [x1, #2]
	dup	v4.8h, w9
	mov	x2, #0
LSYM(inv_l1):
	add	x3, x0, x2
	ldr	q0, [x3]
	ldr	q1, [x3, #256]
	GS_BFLY_NEON v0, v1, v4, v16, v17, v18, v19
	str	q0, [x3]
	str	q1, [x3, #256]
	add	x2, x2, #16
	cmp	x2, #256
	b.lo	LSYM(inv_l1)

	/* Scale all 256 coefficients by f = 1441 (mont^2 / 128 mod 3329) */
	mov	x2, #0
LSYM(inv_scale):
	add	x3, x0, x2
	ldp	q0, q1, [x3]
	FQMUL_NEON v0, v0, v27, v16, v17, v18
	FQMUL_NEON v1, v1, v27, v16, v17, v18
	stp	q0, q1, [x3]
	add	x2, x2, #32
	cmp	x2, #512
	b.lo	LSYM(inv_scale)

	ret
FUNC_END SYM(hw_mlkem768_invntt_arm64_asm)

GNU_STACK_NOTE

#endif
