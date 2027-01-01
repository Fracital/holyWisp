/*
 * src/common/asm/p256_arm64.S - constant-time NIST P-256 Montgomery arithmetic (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Numbers are 4 x uint64_t limbs in little-endian radix 2^64.
 * Every function is constant-time: zero secret-dependent branches or memory indexing.
 * Uses base ARMv8-A instructions (mul, umulh, adds, adcs, subs, sbcs, csel, csetm).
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

/* --------------------------------------------------------------------------
 * void hw_p256_mont_mul_arm64(uint64_t r[4], const uint64_t a[4],
 *                             const uint64_t b[4], const uint64_t m[4],
 *                             uint64_t m0inv)
 *   x0 = r, x1 = a, x2 = b, x3 = m, x4 = m0inv (-m^-1 mod 2^64)
 *   CIOS Montgomery multiplication: r = a * b * R^-1 mod m, R = 2^256.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_mul_arm64), 4
	stp	x19, x20, [sp, #-80]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]

	/* Load a[0..3] -> x5..x8, m[0..3] -> x9..x12 */
	ldp	x5, x6, [x1, #0]
	ldp	x7, x8, [x1, #16]
	ldp	x9, x10, [x3, #0]
	ldp	x11, x12, [x3, #16]

	/* Accumulator t[0..4] in x19..x23 */
	mov	x19, #0
	mov	x20, #0
	mov	x21, #0
	mov	x22, #0
	mov	x23, #0

	mov	w28, #0			/* i = 0..3 */
	.p2align 4
LSYM(p256_mm_loop):
	ldr	x13, [x2, w28, uxtw #3]	/* b[i] (public loop index) */

	/* t += a[0..3] * b[i] */
	mul	x14, x5, x13
	umulh	x24, x5, x13
	mul	x15, x6, x13
	umulh	x25, x6, x13
	mul	x16, x7, x13
	umulh	x26, x7, x13
	mul	x17, x8, x13
	umulh	x27, x8, x13

	adds	x19, x19, x14
	adcs	x20, x20, x15
	adcs	x21, x21, x16
	adcs	x22, x22, x17
	adc	x23, x23, xzr		/* t4 <= 2 */

	adds	x20, x20, x24
	adcs	x21, x21, x25
	adcs	x22, x22, x26
	adcs	x23, x23, x27
	adc	x13, xzr, xzr		/* t5 in {0, 1} */

	/* q = t[0] * m0inv; t = (t + q * m) >> 64 */
	mul	x14, x19, x4		/* q */
	mul	x15, x14, x9
	umulh	x24, x14, x9
	mul	x16, x14, x10
	umulh	x25, x14, x10
	mul	x17, x14, x11
	umulh	x26, x14, x11
	umulh	x27, x14, x12
	mul	x14, x14, x12

	/* Shifted add: t0 + lo0 sets carry (low word is 0 by definition of m0inv) */
	adds	xzr, x19, x15
	adcs	x19, x20, x16
	adcs	x20, x21, x17
	adcs	x21, x22, x14
	adcs	x22, x23, xzr
	adc	x23, x13, xzr

	adds	x19, x19, x24
	adcs	x20, x20, x25
	adcs	x21, x21, x26
	adcs	x22, x22, x27
	adc	x23, x23, xzr

	add	w28, w28, #1
	cmp	w28, #4
	b.ne	LSYM(p256_mm_loop)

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
 *   Specialized CIOS Montgomery multiplication mod P-256 prime p:
 *     p = { 0xffffffffffffffff, 0x00000000ffffffff, 0, 0xffffffff00000001 }
 *     m0inv = 1 (so q = t0 and p[2] == 0 skips 2 multiplies per iteration).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_mul_p_arm64), 4
	stp	x19, x20, [sp, #-80]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]

	ldp	x5, x6, [x1, #0]
	ldp	x7, x8, [x1, #16]

	/* P-256 prime limbs (p2 = 0) */
	mov	x9, #-1			/* 0xffffffffffffffff */
	movz	x10, #0xffff
	movk	x10, #0xffff, lsl #16	/* 0x00000000ffffffff */
	movz	x12, #0x0001
	movk	x12, #0xffff, lsl #32
	movk	x12, #0xffff, lsl #48	/* 0xffffffff00000001 */

	mov	x19, #0
	mov	x20, #0
	mov	x21, #0
	mov	x22, #0
	mov	x23, #0

	mov	w28, #0
	.p2align 4
LSYM(p256_mmp_loop):
	ldr	x13, [x2, w28, uxtw #3]

	mul	x14, x5, x13
	umulh	x24, x5, x13
	mul	x15, x6, x13
	umulh	x25, x6, x13
	mul	x16, x7, x13
	umulh	x26, x7, x13
	mul	x17, x8, x13
	umulh	x27, x8, x13

	adds	x19, x19, x14
	adcs	x20, x20, x15
	adcs	x21, x21, x16
	adcs	x22, x22, x17
	adc	x23, x23, xzr

	adds	x20, x20, x24
	adcs	x21, x21, x25
	adcs	x22, x22, x26
	adcs	x23, x23, x27
	adc	x13, xzr, xzr		/* t5 */

	/* q = t[0] (m0inv = 1); p[2] == 0 */
	mul	x15, x19, x9
	umulh	x24, x19, x9
	mul	x16, x19, x10
	umulh	x25, x19, x10
	mul	x14, x19, x12
	umulh	x27, x19, x12

	adds	xzr, x19, x15
	adcs	x19, x20, x16
	adcs	x20, x21, xzr		/* p[2] == 0 */
	adcs	x21, x22, x14
	adcs	x22, x23, xzr
	adc	x23, x13, xzr

	adds	x19, x19, x24
	adcs	x20, x20, x25
	adcs	x21, x21, xzr		/* p[2] == 0 */
	adcs	x22, x22, x27
	adc	x23, x23, xzr

	add	w28, w28, #1
	cmp	w28, #4
	b.ne	LSYM(p256_mmp_loop)

	/* Constant-time conditional subtract p */
	subs	x14, x19, x9
	sbcs	x15, x20, x10
	sbcs	x16, x21, xzr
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
FUNC_END SYM(hw_p256_mont_mul_p_arm64)

/* --------------------------------------------------------------------------
 * void hw_p256_mont_sqr_p_arm64(uint64_t r[4], const uint64_t a[4])
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_p256_mont_sqr_p_arm64), 4
	mov	x2, x1
	b	SYM(hw_p256_mont_mul_p_arm64)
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
	adds	x4, x4, x8
	adcs	x5, x5, x9
	adcs	x6, x6, x10
	adcs	x7, x7, x11
	adc	x12, xzr, xzr

	ldp	x8, x9, [x3, #0]
	ldp	x10, x11, [x3, #16]
	subs	x13, x4, x8
	sbcs	x14, x5, x9
	sbcs	x15, x6, x10
	sbcs	x16, x7, x11
	sbcs	xzr, x12, xzr
	csel	x4, x13, x4, hs
	csel	x5, x14, x5, hs
	csel	x6, x15, x6, hs
	csel	x7, x16, x7, hs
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
	subs	x4, x4, x8
	sbcs	x5, x5, x9
	sbcs	x6, x6, x10
	sbcs	x7, x7, x11
	csetm	x12, lo			/* all-1s if borrow (a < b), else 0 */

	ldp	x8, x9, [x3, #0]
	ldp	x10, x11, [x3, #16]
	and	x8, x8, x12
	and	x9, x9, x12
	and	x10, x10, x12
	and	x11, x11, x12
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
	orr	x8, x4, x5
	orr	x9, x6, x7
	orr	x8, x8, x9		/* 0 iff a == 0 */

	ldp	x9, x10, [x2, #0]
	ldp	x11, x12, [x2, #16]
	subs	x9, x9, x4
	sbcs	x10, x10, x5
	sbcs	x11, x11, x6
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
	eor	x8, x4, x6
	eor	x9, x5, x7
	and	x8, x8, x3
	and	x9, x9, x3
	eor	x4, x4, x8
	eor	x5, x5, x9
	eor	x6, x6, x8
	eor	x7, x7, x9
	stp	x4, x5, [x0, #0]
	stp	x6, x7, [x1, #0]

	ldp	x4, x5, [x0, #16]
	ldp	x6, x7, [x1, #16]
	eor	x8, x4, x6
	eor	x9, x5, x7
	and	x8, x8, x3
	and	x9, x9, x3
	eor	x4, x4, x8
	eor	x5, x5, x9
	eor	x6, x6, x8
	eor	x7, x7, x9
	stp	x4, x5, [x0, #16]
	stp	x6, x7, [x1, #16]
	ret
FUNC_END SYM(hw_p256_cswap_arm64)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
