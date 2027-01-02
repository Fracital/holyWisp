/*
 * src/common/asm/p256_arm64.S - constant-time NIST P-256 Montgomery arithmetic (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Numbers are 4 x uint64_t limbs in little-endian radix 2^64.
 * Every function is constant-time: zero secret-dependent branches or memory indexing.
 * Uses base ARMv8-A instructions (mul, umulh, adds, adcs, subs, sbcs, csel, csetm).
 *
 * Key optimizations:
 *   - hw_p256_mont_mul_p_arm64: fully unrolled CIOS using the P-256 prime identity
 *     p + 1 = 2^256 - 2^224 + 2^192 + 2^96 (multiply-free Montgomery reduction: 16 mul/umulh
 *     pairs instead of 28). Batched mul/umulh per step with clean NZCV flag chains and
 *     compact modulus construction (zero loop overhead, minimal callee-save traffic).
 *   - hw_p256_mont_sqr_p_arm64: dedicated 10-mul symmetric squaring + fused 4-step
 *     multiply-free P-256 Montgomery reduction (eliminates 4 serial adc+adds carry merges).
 *   - hw_p256_mont_mul_arm64: fully unrolled 4x CIOS (zero loop/index overhead).
 *   - hw_p256_mont_add/sub/neg_arm64: hoisted modulus loads overlapping flag chains,
 *     parallel csel conditional-add in mont_sub, and interleaved zero-check in mont_neg.
 *
 * C declarations:
 *   void hw_p256_mont_mul_arm64(uint64_t r[4], const uint64_t a[4],
 *                               const uint64_t b[4], const uint64_t m[4],
 *                               uint64_t m0inv);
 *   void hw_p256_mont_mul_p_arm64(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]);
 *   void hw_p256_mont_sqr_p_arm64(uint64_t r[4], const uint64_t a[4]);
 *   void hw_p256_mont_add_arm64(uint64_t r[4], const uint64_t a[4],
 *                               const uint64_t b[4], const uint64_t m[4]);
 *   void hw_p256_mont_sub_arm64(uint64_t r[4], const uint64_t a[4],
 *                               const uint64_t b[4], const uint64_t m[4]);
 *   void hw_p256_mont_neg_arm64(uint64_t r[4], const uint64_t a[4], const uint64_t m[4]);
 *   void hw_p256_cswap_arm64(uint64_t a[4], uint64_t b[4], uint64_t swap);
 *
 * Runtime feature detection:
 *   None required beyond ARMv8-A baseline. x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* One unrolled CIOS iteration for generic modulus m:
 *   t = (t + a * bi + ((t[0] * m0inv) mod 2^64) * m) >> 64
 * Inputs:  a0..a3, m0..m3, bi, m0inv, t0..t4
 * Output:  (t0..t4) updated in place (rotated down by 1 limb).
 * Scratch: p0..p3, h0..h3, c (9 regs). */
.macro P256_CIOS_GEN_STEP a0, a1, a2, a3, m0, m1, m2, m3, bi, m0inv, t0, t1, t2, t3, t4, p0, p1, p2, p3, h0, h1, h2, h3, c
	mul	\p0, \a0, \bi
	mul	\p1, \a1, \bi
	mul	\p2, \a2, \bi
	mul	\p3, \a3, \bi
	umulh	\h0, \a0, \bi
	umulh	\h1, \a1, \bi
	umulh	\h2, \a2, \bi
	umulh	\h3, \a3, \bi

	adds	\t0, \t0, \p0
	adcs	\t1, \t1, \p1
	adcs	\t2, \t2, \p2
	adcs	\t3, \t3, \p3
	adc	\t4, \t4, xzr

	mul	\bi, \t0, \m0inv		/* q */

	adds	\t1, \t1, \h0
	adcs	\t2, \t2, \h1
	adcs	\t3, \t3, \h2
	adcs	\t4, \t4, \h3
	adc	\c, xzr, xzr

	mul	\p0, \bi, \m0
	mul	\p1, \bi, \m1
	mul	\p2, \bi, \m2
	mul	\p3, \bi, \m3
	umulh	\h0, \bi, \m0
	umulh	\h1, \bi, \m1
	umulh	\h2, \bi, \m2
	umulh	\h3, \bi, \m3

	adds	xzr, \t0, \p0
	adcs	\t0, \t1, \p1
	adcs	\t1, \t2, \p2
	adcs	\t2, \t3, \p3
	adcs	\t3, \t4, xzr
	adc	\t4, \c, xzr

	adds	\t0, \t0, \h0
	adcs	\t1, \t1, \h1
	adcs	\t2, \t2, \h2
	adcs	\t3, \t3, \h3
	adc	\t4, \t4, xzr
.endm

/* Multiply-free CIOS step for P-256 prime p = { -1, 0xffffffff, 0, 0xffffffff00000001 }:
 * Since m0inv = 1 and q = t0:
 *   q * (p + 1) / 2^64 = [ql, qh, t2, t3]
 * where ql = q << 32, qh = q >> 32, (borrow, t2) = q - ql, t3 = q - qh - borrow.
 * Verified exact for all 64-bit q: eliminates the trailing subs/sbcs/sbc chain.
 * Batched mul/umulh with clean NZCV flag chains.
 * Inputs:  a0..a3, bi, t0..t4
 * Output:  (t1, t2, t3, t4, t5) -> rotated into caller's accumulator order.
 * Scratch: p0..p3, h0..h3, t5. */
.macro P256_CIOS_P_STEP a0, a1, a2, a3, bi, t0, t1, t2, t3, t4, t5, p0, p1, p2, p3, h0, h1, h2, h3
	mul	\p0, \a0, \bi
	mul	\p1, \a1, \bi
	mul	\p2, \a2, \bi
	mul	\p3, \a3, \bi
	umulh	\h0, \a0, \bi
	umulh	\h1, \a1, \bi
	umulh	\h2, \a2, \bi
	umulh	\h3, \a3, \bi

	adds	\t0, \t0, \p0
	adcs	\t1, \t1, \p1
	adcs	\t2, \t2, \p2
	adcs	\t3, \t3, \p3
	adc	\t4, \t4, xzr

	/* Compute q*(p+1)/2^64 limbs while h0..h3 finish accumulating into t1..t5 */
	lsl	\p0, \t0, #32			/* ql = q << 32 */
	lsr	\p1, \t0, #32			/* qh = q >> 32 */
	subs	\p2, \t0, \p0			/* t2 = q - ql */
	sbc	\p3, \t0, \p1			/* t3 = q - qh - borrow */

	adds	\t1, \t1, \h0
	adcs	\t2, \t2, \h1
	adcs	\t3, \t3, \h2
	adcs	\t4, \t4, \h3
	adc	\t5, xzr, xzr

	adds	\t1, \t1, \p0
	adcs	\t2, \t2, \p1
	adcs	\t3, \t3, \p2
	adcs	\t4, \t4, \p3
	adc	\t5, \t5, xzr
.endm

/* Fused multiply-free reduction step for 512-bit SOS squaring mod P-256 prime p.
 * Adds q*(p+1)/2^64 (where q = r0) into (r1, r2, r3, r4), folding carry directly into r5
 * via adcs (eliminates separate adc cy + adds r5, r5, cy per step).
 * Scratch: ql, qh, qd, qt. */
.macro P256_REDUCE_P_LIMB_FAST r0, r1, r2, r3, r4, r5, ql, qh, qd, qt
	lsl	\ql, \r0, #32
	lsr	\qh, \r0, #32
	subs	\qd, \r0, \ql
	sbc	\qt, \r0, \qh

	adds	\r1, \r1, \ql
	adcs	\r2, \r2, \qh
	adcs	\r3, \r3, \qd
	adcs	\r4, \r4, \qt
	adcs	\r5, \r5, xzr
.endm

/* --------------------------------------------------------------------------
 * void hw_p256_mont_mul_arm64(uint64_t r[4], const uint64_t a[4],
 *                             const uint64_t b[4], const uint64_t m[4],
 *                             uint64_t m0inv)
 *   x0 = r, x1 = a, x2 = b, x3 = m, x4 = m0inv (-m^-1 mod 2^64)
 *   Fully unrolled 4x CIOS Montgomery multiplication: r = a * b * R^-1 mod m.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_mul_arm64), 4
	stp	x19, x20, [sp, #-80]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]

	ldp	x5, x6, [x1, #0]		/* a0, a1 */
	ldp	x7, x8, [x1, #16]		/* a2, a3 */
	ldp	x9, x10, [x3, #0]		/* m0, m1 */
	ldp	x11, x12, [x3, #16]		/* m2, m3 */

	/* i = 0 (accumulator starts at 0) */
	ldr	x13, [x2, #0]
	mul	x19, x5, x13
	mul	x20, x6, x13
	mul	x21, x7, x13
	mul	x22, x8, x13
	umulh	x24, x5, x13
	umulh	x25, x6, x13
	umulh	x26, x7, x13
	umulh	x27, x8, x13

	adds	x20, x20, x24
	adcs	x21, x21, x25
	adcs	x22, x22, x26
	adc	x23, x27, xzr

	mul	x13, x19, x4			/* q0 */
	mul	x14, x13, x9
	mul	x15, x13, x10
	mul	x16, x13, x11
	mul	x17, x13, x12
	umulh	x24, x13, x9
	umulh	x25, x13, x10
	umulh	x26, x13, x11
	umulh	x27, x13, x12

	adds	xzr, x19, x14
	adcs	x19, x20, x15
	adcs	x20, x21, x16
	adcs	x21, x22, x17
	adc	x22, x23, xzr

	adds	x19, x19, x24
	adcs	x20, x20, x25
	adcs	x21, x21, x26
	adcs	x22, x22, x27
	adc	x23, xzr, xzr

	/* i = 1 */
	ldr	x13, [x2, #8]
	P256_CIOS_GEN_STEP x5, x6, x7, x8, x9, x10, x11, x12, x13, x4, x19, x20, x21, x22, x23, x14, x15, x16, x17, x24, x25, x26, x27, x28

	/* i = 2 */
	ldr	x13, [x2, #16]
	P256_CIOS_GEN_STEP x5, x6, x7, x8, x9, x10, x11, x12, x13, x4, x19, x20, x21, x22, x23, x14, x15, x16, x17, x24, x25, x26, x27, x28

	/* i = 3 */
	ldr	x13, [x2, #24]
	P256_CIOS_GEN_STEP x5, x6, x7, x8, x9, x10, x11, x12, x13, x4, x19, x20, x21, x22, x23, x14, x15, x16, x17, x24, x25, x26, x27, x28

	/* Constant-time conditional subtract m: if t >= m (C=1 / hs) */
	subs	x14, x19, x9
	sbcs	x15, x20, x10
	sbcs	x16, x21, x11
	sbcs	x17, x22, x12
	sbcs	xzr, x23, xzr
	csel	x19, x14, x19, hs
	csel	x20, x15, x20, hs
	csel	x21, x16, x21, hs
	csel	x22, x17, x22, hs

	stp	x19, x20, [x0, #0]
	stp	x21, x22, [x0, #16]

	ldp	x27, x28, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #80
	ret
FUNC_END SYM(hw_p256_mont_mul_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_mul_p_arm64(uint64_t r[4], const uint64_t a[4], const uint64_t b[4])
 *   x0 = r, x1 = a, x2 = b
 *   Unrolled CIOS mod P-256 prime p using multiply-free reduction.
 *   Only 16 mul + 16 umulh total (vs 28+28 generic).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_mul_p_arm64), 4
	stp	x19, x20, [sp, #-64]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]

	ldp	x5, x6, [x1, #0]		/* a0, a1 */
	ldp	x7, x8, [x1, #16]		/* a2, a3 */
	ldp	x1, x3, [x2, #0]		/* b0, b1 */
	ldp	x4, x2, [x2, #16]		/* b2, b3 */

	/* i = 0 (accumulator starts at 0) */
	mul	x9, x5, x1
	mul	x10, x6, x1
	mul	x11, x7, x1
	mul	x12, x8, x1
	umulh	x23, x5, x1
	umulh	x24, x6, x1
	umulh	x25, x7, x1
	umulh	x26, x8, x1

	lsl	x15, x9, #32			/* ql0 */
	lsr	x16, x9, #32			/* qh0 */
	subs	x17, x9, x15			/* t2 = q0 - ql0 */
	sbc	x1, x9, x16			/* t3 = q0 - qh0 - borrow */

	adds	x10, x10, x23
	adcs	x11, x11, x24
	adcs	x12, x12, x25
	adc	x13, x26, xzr

	adds	x10, x10, x15
	adcs	x11, x11, x16
	adcs	x12, x12, x17
	adcs	x13, x13, x1
	adc	x14, xzr, xzr
	/* Live t = (x10, x11, x12, x13, x14) */

	/* i = 1 -> live t = (x11, x12, x13, x14, x9) */
	P256_CIOS_P_STEP x5, x6, x7, x8, x3, x10, x11, x12, x13, x14, x9, x15, x16, x17, x1, x23, x24, x25, x26

	/* i = 2 -> live t = (x12, x13, x14, x9, x10) */
	P256_CIOS_P_STEP x5, x6, x7, x8, x4, x11, x12, x13, x14, x9, x10, x15, x16, x17, x3, x23, x24, x25, x26

	/* i = 3 -> live t = (x13, x14, x9, x10, x11) */
	P256_CIOS_P_STEP x5, x6, x7, x8, x2, x12, x13, x14, x9, x10, x11, x15, x16, x17, x4, x23, x24, x25, x26

	/* Constant-time conditional subtract p = { -1, 0xffffffff, 0, 0xffffffff00000001 } */
	mov	x5, #-1
	mov	w6, #-1				/* 0x00000000ffffffff */
	lsl	x8, x6, #32
	orr	x8, x8, #1			/* 0xffffffff00000001 */

	subs	x15, x13, x5
	sbcs	x16, x14, x6
	sbcs	x17, x9, xzr
	sbcs	x1, x10, x8
	sbcs	xzr, x11, xzr
	csel	x13, x15, x13, hs
	csel	x14, x16, x14, hs
	csel	x9, x17, x9, hs
	csel	x10, x1, x10, hs

	stp	x13, x14, [x0, #0]
	stp	x9, x10, [x0, #16]

	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #64
	ret
FUNC_END SYM(hw_p256_mont_mul_p_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_sqr_p_arm64(uint64_t r[4], const uint64_t a[4])
 *   x0 = r, x1 = a
 *   Dedicated 10-mul symmetric squaring + fused 4-step multiply-free P-256 reduction.
 *   Only 10 mul + 10 umulh total (vs 28+28 generic).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_sqr_p_arm64), 4
	stp	x19, x20, [sp, #-48]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]

	ldp	x2, x3, [x1, #0]		/* a0, a1 */
	ldp	x4, x5, [x1, #16]		/* a2, a3 */

	/* Cross products: issue all 6 muls then all 6 umulhs for max pipe overlap
	 * w1: lo(a0*a1) = x7
	 * w2: lo(a0*a2) = x8  + hi(a0*a1) = x14
	 * w3: lo(a0*a3) = x9  + hi(a0*a2) = x15 + lo(a1*a2) = x10
	 * w4: hi(a0*a3) = x16 + lo(a1*a3) = x11 + hi(a1*a2) = x17
	 * w5: hi(a1*a3) = x19 + lo(a2*a3) = x12
	 * w6: hi(a2*a3) = x20 */
	mul	x7, x2, x3
	mul	x8, x2, x4
	mul	x9, x2, x5
	mul	x10, x3, x4
	mul	x11, x3, x5
	mul	x12, x4, x5
	umulh	x14, x2, x3
	umulh	x15, x2, x4
	umulh	x16, x2, x5
	umulh	x17, x3, x4
	umulh	x19, x3, x5
	umulh	x20, x4, x5

	adds	x8, x8, x14		/* w2 */
	adcs	x9, x9, x15		/* w3 */
	adc	x21, x16, xzr		/* w4: hi(a0*a3) + c */

	adds	x9, x9, x10		/* w3: + lo(a1*a2) */
	adcs	x10, x21, x11		/* w4: + lo(a1*a3) */
	adcs	x11, x12, x19		/* w5: lo(a2*a3) + hi(a1*a3) */
	adc	x12, x20, xzr		/* w6: hi(a2*a3) + c */

	adds	x10, x10, x17		/* w4: + hi(a1*a2) */
	adcs	x11, x11, xzr		/* w5 */
	adc	x12, x12, xzr		/* w6 */

	/* Double cross-product sum (x7..x12) -> (x7..x13) */
	adds	x7, x7, x7
	adcs	x8, x8, x8
	adcs	x9, x9, x9
	adcs	x10, x10, x10
	adcs	x11, x11, x11
	adcs	x12, x12, x12
	adc	x13, xzr, xzr

	/* Add diagonals a0^2, a1^2, a2^2, a3^2 -> 512-bit product in x6..x13 */
	mul	x6, x2, x2
	mul	x15, x3, x3
	mul	x17, x4, x4
	mul	x20, x5, x5
	umulh	x14, x2, x2
	umulh	x16, x3, x3
	umulh	x19, x4, x4
	umulh	x21, x5, x5

	adds	x7, x7, x14
	adcs	x8, x8, x15
	adcs	x9, x9, x16
	adcs	x10, x10, x17
	adcs	x11, x11, x19
	adcs	x12, x12, x20
	adc	x13, x13, x21

	/* Fused 4-step multiply-free Montgomery reduction mod p (result in x10..x14) */
	P256_REDUCE_P_LIMB_FAST x6, x7, x8, x9, x10, x11, x19, x20, x21, x23
	adcs	x12, x12, xzr
	adcs	x13, x13, xzr
	adc	x14, xzr, xzr

	P256_REDUCE_P_LIMB_FAST x7, x8, x9, x10, x11, x12, x19, x20, x21, x23
	adcs	x13, x13, xzr
	adc	x14, x14, xzr

	P256_REDUCE_P_LIMB_FAST x8, x9, x10, x11, x12, x13, x19, x20, x21, x23
	adc	x14, x14, xzr

	P256_REDUCE_P_LIMB_FAST x9, x10, x11, x12, x13, x14, x19, x20, x21, x23

	/* Constant-time conditional subtract p */
	mov	x2, #-1
	mov	w3, #-1				/* 0x00000000ffffffff */
	lsl	x5, x3, #32
	orr	x5, x5, #1			/* 0xffffffff00000001 */

	subs	x15, x10, x2
	sbcs	x16, x11, x3
	sbcs	x17, x12, xzr
	sbcs	x19, x13, x5
	sbcs	xzr, x14, xzr
	csel	x10, x15, x10, hs
	csel	x11, x16, x11, hs
	csel	x12, x17, x12, hs
	csel	x13, x19, x13, hs

	stp	x10, x11, [x0, #0]
	stp	x12, x13, [x0, #16]

	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #48
	ret
FUNC_END SYM(hw_p256_mont_sqr_p_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_add_arm64(uint64_t r[4], const uint64_t a[4],
 *                             const uint64_t b[4], const uint64_t m[4])
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_add_arm64), 4
	ldp	x4, x5, [x1, #0]
	ldp	x6, x7, [x1, #16]
	ldp	x8, x9, [x2, #0]
	ldp	x10, x11, [x2, #16]
	ldp	x13, x14, [x3, #0]		/* hoisted modulus loads */
	ldp	x15, x16, [x3, #16]
	adds	x4, x4, x8
	adcs	x5, x5, x9
	adcs	x6, x6, x10
	adcs	x7, x7, x11
	adc	x12, xzr, xzr

	subs	x8, x4, x13
	sbcs	x9, x5, x14
	sbcs	x10, x6, x15
	sbcs	x11, x7, x16
	sbcs	xzr, x12, xzr
	csel	x4, x8, x4, hs
	csel	x5, x9, x5, hs
	csel	x6, x10, x6, hs
	csel	x7, x11, x7, hs
	stp	x4, x5, [x0, #0]
	stp	x6, x7, [x0, #16]
	ret
FUNC_END SYM(hw_p256_mont_add_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_sub_arm64(uint64_t r[4], const uint64_t a[4],
 *                             const uint64_t b[4], const uint64_t m[4])
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_sub_arm64), 4
	ldp	x4, x5, [x1, #0]
	ldp	x6, x7, [x1, #16]
	ldp	x8, x9, [x2, #0]
	ldp	x10, x11, [x2, #16]
	ldp	x13, x14, [x3, #0]		/* hoisted modulus loads */
	ldp	x15, x16, [x3, #16]
	subs	x4, x4, x8
	sbcs	x5, x5, x9
	sbcs	x6, x6, x10
	sbcs	x7, x7, x11
	csel	x8, x13, xzr, lo		/* parallel select: m if borrow (a < b), else 0 */
	csel	x9, x14, xzr, lo
	csel	x10, x15, xzr, lo
	csel	x11, x16, xzr, lo
	adds	x4, x4, x8
	adcs	x5, x5, x9
	adcs	x6, x6, x10
	adc	x7, x7, x11
	stp	x4, x5, [x0, #0]
	stp	x6, x7, [x0, #16]
	ret
FUNC_END SYM(hw_p256_mont_sub_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_neg_arm64(uint64_t r[4], const uint64_t a[4], const uint64_t m[4])
 *   r = (a == 0) ? 0 : (m - a)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_neg_arm64), 4
	ldp	x4, x5, [x1, #0]
	ldp	x6, x7, [x1, #16]
	ldp	x9, x10, [x2, #0]
	ldp	x11, x12, [x2, #16]
	subs	x9, x9, x4
	orr	x8, x4, x5			/* orr does not touch NZCV */
	sbcs	x10, x10, x5
	orr	x13, x6, x7
	sbcs	x11, x11, x6
	orr	x8, x8, x13			/* 0 iff a == 0 */
	sbc	x12, x12, x7

	cmp	x8, #0
	csel	x9, xzr, x9, eq
	csel	x10, xzr, x10, eq
	csel	x11, xzr, x11, eq
	csel	x12, xzr, x12, eq
	stp	x9, x10, [x0, #0]
	stp	x11, x12, [x0, #16]
	ret
FUNC_END SYM(hw_p256_mont_neg_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_cswap_arm64(uint64_t a[4], uint64_t b[4], uint64_t swap)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_cswap_arm64), 4
	cmp	x2, #0
	csetm	x3, ne
	ldp	x4, x5, [x0, #0]
	ldp	x6, x7, [x1, #0]
	ldp	x10, x11, [x0, #16]
	ldp	x12, x13, [x1, #16]
	eor	x8, x4, x6
	eor	x9, x5, x7
	eor	x14, x10, x12
	eor	x15, x11, x13
	and	x8, x8, x3
	and	x9, x9, x3
	and	x14, x14, x3
	and	x15, x15, x3
	eor	x4, x4, x8
	eor	x5, x5, x9
	eor	x6, x6, x8
	eor	x7, x7, x9
	eor	x10, x10, x14
	eor	x11, x11, x15
	eor	x12, x12, x14
	eor	x13, x13, x15
	stp	x4, x5, [x0, #0]
	stp	x6, x7, [x1, #0]
	stp	x10, x11, [x0, #16]
	stp	x12, x13, [x1, #16]
	ret
FUNC_END SYM(hw_p256_cswap_arm64)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
