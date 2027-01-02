/*
 * src/common/asm/x25519_arm64.S - constant-time X25519 (RFC 7748) for AArch64.
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A 64x64->128 multiply instructions (mul, umulh, adds, adcs, csel)
 * in 4x64-bit redundant radix-2^64 representation mod 2^256 - 38 (= 2p).
 *
 * Optimizations:
 *   - Fully inlined Montgomery ladder (zero bl/ret calls inside the 255-iteration loop).
 *   - Combined single-mask cswap(x2, x3) + cswap(z2, z3) in the ladder.
 *   - Constant 38 and 121666 pinned in registers across the ladder.
 *   - Batched mul/umulh in FE25519_MUL_AB_REGS (avoids back-to-back mul/umulh stalls).
 *   - Register-resident fe_sqr_n loop (eliminates 500 ldp/stp + 250 bl/ret during inversion).
 *   - Reduced stack round-trips in the ladder:
 *       * Eliminated dead X_CB store before DA+CB / DA-CB.
 *       * Register-direct final cswap(x2, x3) + cswap(z2, z3) (no bl/ret).
 *       * Batched mul/umulh in mul121666.
 *
 * C declarations:
 *   void hw_fe25519_mul_arm64(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]);
 *   void hw_fe25519_sqr_arm64(uint64_t r[4], const uint64_t a[4]);
 *   void hw_fe25519_mul121666_arm64(uint64_t r[4], const uint64_t a[4]);
 *   void hw_fe25519_cswap_arm64(uint64_t a[4], uint64_t b[4], uint64_t swap);
 *   int  hw_x25519_arm64(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
 *
 * Constant-time guarantee: zero secret-dependent branches and zero secret-dependent
 * memory indexing. Stack workspace is wiped before returning. x18 is never touched.
 *
 * Runtime feature detection:
 *   None required beyond ARMv8-A baseline (mul, umulh, adds, adcs, csel are mandatory).
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* Fold 512-bit accumulator (r0..r3 = low, r4..r7 = high) modulo 2^256 - 38 into r0..r3.
 * c38 must already hold 38. Clobbers r4..r7, t0..t3. */
.macro FE25519_REDUCE_38 r0, r1, r2, r3, r4, r5, r6, r7, t0, t1, t2, t3, c38
	mul	\t0, \r4, \c38
	umulh	\r4, \r4, \c38
	mul	\t1, \r5, \c38
	umulh	\r5, \r5, \c38
	mul	\t2, \r6, \c38
	umulh	\r6, \r6, \c38
	mul	\t3, \r7, \c38
	umulh	\r7, \r7, \c38

	adds	\r0, \r0, \t0
	adcs	\r1, \r1, \t1
	adcs	\r2, \r2, \t2
	adcs	\r3, \r3, \t3
	adc	\t0, xzr, xzr		/* carry in {0, 1} */

	adds	\r1, \r1, \r4
	adcs	\r2, \r2, \r5
	adcs	\r3, \r3, \r6
	adc	\t0, \t0, \r7		/* total carry in [0, 38] */

	mul	\t0, \t0, \c38		/* in [0, 1444] */
	adds	\r0, \r0, \t0
	adcs	\r1, \r1, xzr
	adcs	\r2, \r2, xzr
	adcs	\r3, \r3, xzr
	csel	\t0, \c38, xzr, hs	/* r0 < 1444 on carry, so no carry into r1 */
	add	\r0, \r0, \t0
.endm

/* 4x4 field multiply mod 2^256 - 38 with batched mul/umulh rows.
 * Inputs: a0..a3 in x3..x6, b ptr in \bptr, c38 in \c38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x24. */
.macro FE25519_MUL_AB_REGS bptr, c38
	/* j = 0: a * b[0] -> x7..x11 */
	ldr	x15, [\bptr, #0]
	mul	x7, x3, x15
	mul	x8, x4, x15
	mul	x9, x5, x15
	mul	x10, x6, x15
	umulh	x19, x3, x15
	umulh	x21, x4, x15
	umulh	x22, x5, x15
	umulh	x23, x6, x15
	adds	x8, x8, x19
	adcs	x9, x9, x21
	adcs	x10, x10, x22
	adc	x11, x23, xzr

	/* j = 1: a * b[1] -> x8..x12 */
	ldr	x15, [\bptr, #8]
	mul	x16, x3, x15
	mul	x17, x4, x15
	mul	x24, x5, x15
	mul	x12, x6, x15
	umulh	x19, x3, x15
	umulh	x21, x4, x15
	umulh	x22, x5, x15
	umulh	x23, x6, x15
	adds	x8, x8, x16
	adcs	x9, x9, x17
	adcs	x10, x10, x24
	adcs	x11, x11, x12
	adc	x12, xzr, xzr
	adds	x9, x9, x19
	adcs	x10, x10, x21
	adcs	x11, x11, x22
	adc	x12, x12, x23

	/* j = 2: a * b[2] -> x9..x13 */
	ldr	x15, [\bptr, #16]
	mul	x16, x3, x15
	mul	x17, x4, x15
	mul	x24, x5, x15
	mul	x13, x6, x15
	umulh	x19, x3, x15
	umulh	x21, x4, x15
	umulh	x22, x5, x15
	umulh	x23, x6, x15
	adds	x9, x9, x16
	adcs	x10, x10, x17
	adcs	x11, x11, x24
	adcs	x12, x12, x13
	adc	x13, xzr, xzr
	adds	x10, x10, x19
	adcs	x11, x11, x21
	adcs	x12, x12, x22
	adc	x13, x13, x23

	/* j = 3: a * b[3] -> x10..x14 */
	ldr	x15, [\bptr, #24]
	mul	x16, x3, x15
	mul	x17, x4, x15
	mul	x24, x5, x15
	mul	x14, x6, x15
	umulh	x19, x3, x15
	umulh	x21, x4, x15
	umulh	x22, x5, x15
	umulh	x23, x6, x15
	adds	x10, x10, x16
	adcs	x11, x11, x17
	adcs	x12, x12, x24
	adcs	x13, x13, x14
	adc	x14, xzr, xzr
	adds	x11, x11, x19
	adcs	x12, x12, x21
	adcs	x13, x13, x22
	adc	x14, x14, x23

	FE25519_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* 4x4 field multiply mod 2^256 - 38 with preloaded b0..b3 in registers.
 * Inputs: a0..a3 in x3..x6, b0..b3 in \b0..\b3, c38 in \c38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x24. */
.macro FE25519_MUL_RR b0, b1, b2, b3, c38
	/* j = 0: a * b0 -> x7..x11 */
	mul	x7, x3, \b0
	mul	x8, x4, \b0
	mul	x9, x5, \b0
	mul	x10, x6, \b0
	umulh	x19, x3, \b0
	umulh	x21, x4, \b0
	umulh	x22, x5, \b0
	umulh	x23, x6, \b0
	adds	x8, x8, x19
	adcs	x9, x9, x21
	adcs	x10, x10, x22
	adc	x11, x23, xzr

	/* j = 1: a * b1 -> x8..x12 */
	mul	x16, x3, \b1
	mul	x17, x4, \b1
	mul	x24, x5, \b1
	mul	x12, x6, \b1
	umulh	x19, x3, \b1
	umulh	x21, x4, \b1
	umulh	x22, x5, \b1
	umulh	x23, x6, \b1
	adds	x8, x8, x16
	adcs	x9, x9, x17
	adcs	x10, x10, x24
	adcs	x11, x11, x12
	adc	x12, xzr, xzr
	adds	x9, x9, x19
	adcs	x10, x10, x21
	adcs	x11, x11, x22
	adc	x12, x12, x23

	/* j = 2: a * b2 -> x9..x13 */
	mul	x16, x3, \b2
	mul	x17, x4, \b2
	mul	x24, x5, \b2
	mul	x13, x6, \b2
	umulh	x19, x3, \b2
	umulh	x21, x4, \b2
	umulh	x22, x5, \b2
	umulh	x23, x6, \b2
	adds	x9, x9, x16
	adcs	x10, x10, x17
	adcs	x11, x11, x24
	adcs	x12, x12, x13
	adc	x13, xzr, xzr
	adds	x10, x10, x19
	adcs	x11, x11, x21
	adcs	x12, x12, x22
	adc	x13, x13, x23

	/* j = 3: a * b3 -> x10..x14 */
	mul	x16, x3, \b3
	mul	x17, x4, \b3
	mul	x24, x5, \b3
	mul	x14, x6, \b3
	umulh	x19, x3, \b3
	umulh	x21, x4, \b3
	umulh	x22, x5, \b3
	umulh	x23, x6, \b3
	adds	x10, x10, x16
	adcs	x11, x11, x17
	adcs	x12, x12, x24
	adcs	x13, x13, x14
	adc	x14, xzr, xzr
	adds	x11, x11, x19
	adcs	x12, x12, x21
	adcs	x13, x13, x22
	adc	x14, x14, x23

	FE25519_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* Symmetric 10-mul squaring mod 2^256 - 38.
 * Inputs: a0..a3 in x3..x6, c38 in \c38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x23. */
.macro FE25519_SQR_REGS c38
	mul	x8, x3, x4		/* w1: lo(a0*a1) */
	mul	x9, x3, x5		/* w2: lo(a0*a2) */
	mul	x10, x3, x6		/* w3: lo(a0*a3) */
	mul	x14, x4, x5		/* w3: lo(a1*a2) */
	mul	x23, x4, x6		/* w4: lo(a1*a3) */
	mul	x12, x5, x6		/* w5: lo(a2*a3) */
	umulh	x19, x3, x4		/* w2: hi(a0*a1) */
	umulh	x21, x3, x5		/* w3: hi(a0*a2) */
	umulh	x22, x3, x6		/* w4: hi(a0*a3) */
	umulh	x16, x4, x5		/* w4: hi(a1*a2) */
	umulh	x17, x4, x6		/* w5: hi(a1*a3) */
	umulh	x15, x5, x6		/* w6: hi(a2*a3) */

	adds	x9, x9, x19		/* w2 */
	adcs	x10, x10, x21		/* w3 */
	adc	x11, x22, xzr		/* w4 */

	adds	x10, x10, x14		/* w3 */
	adcs	x11, x11, x23		/* w4 */
	adcs	x12, x12, x17		/* w5 */
	adc	x13, x15, xzr		/* w6 */

	adds	x11, x11, x16		/* w4 */
	adcs	x12, x12, xzr		/* w5 */
	adc	x13, x13, xzr		/* w6 */

	adds	x8, x8, x8
	adcs	x9, x9, x9
	adcs	x10, x10, x10
	adcs	x11, x11, x11
	adcs	x12, x12, x12
	adcs	x13, x13, x13
	adc	x14, xzr, xzr

	mul	x7, x3, x3
	mul	x16, x4, x4
	mul	x17, x5, x5
	mul	x15, x6, x6
	umulh	x19, x3, x3
	umulh	x21, x4, x4
	umulh	x22, x5, x5
	umulh	x23, x6, x6

	adds	x8, x8, x19
	adcs	x9, x9, x16
	adcs	x10, x10, x21
	adcs	x11, x11, x17
	adcs	x12, x12, x22
	adcs	x13, x13, x15
	adc	x14, x14, x23

	FE25519_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* r = a + b mod 2^256 - 38 in registers. */
.macro FE25519_ADD_RR r0, r1, r2, r3, a0, a1, a2, a3, b0, b1, b2, b3, c38, tmp
	adds	\r0, \a0, \b0
	adcs	\r1, \a1, \b1
	adcs	\r2, \a2, \b2
	adcs	\r3, \a3, \b3
	csel	\tmp, \c38, xzr, hs
	adds	\r0, \r0, \tmp
	adcs	\r1, \r1, xzr
	adcs	\r2, \r2, xzr
	adcs	\r3, \r3, xzr
	csel	\tmp, \c38, xzr, hs
	add	\r0, \r0, \tmp
.endm

/* r = a - b mod 2^256 - 38 in registers. */
.macro FE25519_SUB_RR r0, r1, r2, r3, a0, a1, a2, a3, b0, b1, b2, b3, c38, tmp
	subs	\r0, \a0, \b0
	sbcs	\r1, \a1, \b1
	sbcs	\r2, \a2, \b2
	sbcs	\r3, \a3, \b3
	csel	\tmp, \c38, xzr, lo
	subs	\r0, \r0, \tmp
	sbcs	\r1, \r1, xzr
	sbcs	\r2, \r2, xzr
	sbcs	\r3, \r3, xzr
	csel	\tmp, \c38, xzr, lo
	sub	\r0, \r0, \tmp
.endm

/* --------------------------------------------------------------------------
 * Internal: fe25519_mul_core
 * Inputs: x0 = out[4], x1 = a[4], x2 = b[4] (may alias freely)
 * Expects x20 = 38. Clobbers x3..x17, x19, x21..x24.
 * -------------------------------------------------------------------------- */
	.text
	.p2align 4
LSYM(fe_mul_core):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* --------------------------------------------------------------------------
 * Internal: fe25519_sqr_core (10-mul symmetric squaring)
 * Inputs: x0 = out[4], x1 = a[4]. Expects x20 = 38.
 * -------------------------------------------------------------------------- */
	.p2align 4
LSYM(fe_sqr_core):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	FE25519_SQR_REGS x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* --------------------------------------------------------------------------
 * Exported field operations
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_fe25519_mul_arm64), 4
	stp	x19, x20, [sp, #-48]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	mov	x20, #38
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #48
	ret
FUNC_END SYM(hw_fe25519_mul_arm64)

FUNC_START SYM(hw_fe25519_sqr_arm64), 4
	stp	x19, x20, [sp, #-48]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	mov	x20, #38
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	FE25519_SQR_REGS x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #48
	ret
FUNC_END SYM(hw_fe25519_sqr_arm64)

FUNC_START SYM(hw_fe25519_mul121666_arm64), 4
	movz	x2, #0xdb42
	movk	x2, #0x0001, lsl #16	/* 121666 */
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	mul	x7, x3, x2
	mul	x8, x4, x2
	mul	x9, x5, x2
	mul	x10, x6, x2
	umulh	x3, x3, x2
	umulh	x4, x4, x2
	umulh	x5, x5, x2
	umulh	x6, x6, x2
	adds	x8, x8, x3
	adcs	x9, x9, x4
	adcs	x10, x10, x5
	adc	x6, x6, xzr
	mov	x11, #38
	mul	x6, x6, x11
	adds	x7, x7, x6
	adcs	x8, x8, xzr
	adcs	x9, x9, xzr
	adcs	x10, x10, xzr
	csel	x6, x11, xzr, hs
	add	x7, x7, x6
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret
FUNC_END SYM(hw_fe25519_mul121666_arm64)

FUNC_START SYM(hw_fe25519_cswap_arm64), 4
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
FUNC_END SYM(hw_fe25519_cswap_arm64)

/* Internal: register-resident square r = a^(2^n) (x0=r, x1=a, w26=n, x20=38).
 * Keeps limbs in x3..x6 across iterations: zero stack loads/stores or bl/ret inside loop. */
	.p2align 4
LSYM(fe_sqr_n):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	.p2align 4
LSYM(fe_sqr_n_loop):
	FE25519_SQR_REGS x20
	subs	w26, w26, #1
	b.eq	LSYM(fe_sqr_n_done)
	mov	x3, x7
	mov	x4, x8
	mov	x5, x9
	mov	x6, x10
	b	LSYM(fe_sqr_n_loop)
LSYM(fe_sqr_n_done):
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* --------------------------------------------------------------------------
 * int hw_x25519_arm64(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
 *   x0 = out, x1 = scalar, x2 = point
 *   Returns 0 on success, -1 if result is all zeros (RFC 7748 low-order point check).
 * -------------------------------------------------------------------------- */
.equ X_K,    0
.equ X_X1,   32
.equ X_X2,   64
.equ X_Z2,   96
.equ X_X3,   128
.equ X_Z3,   160
.equ X_A,    192
.equ X_AA,   224
.equ X_B,    256
.equ X_BB,   288
.equ X_E,    320
.equ X_DA,   352
.equ X_CB,   384
.equ X_T,    416
.equ X_WSZ,  448

FUNC_START SYM(hw_x25519_arm64), 4
	stp	x19, x20, [sp, #-96]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	stp	x29, x30, [sp, #80]
	sub	sp, sp, #X_WSZ

	mov	x27, x0			/* saved out */
	mov	x28, sp			/* workspace base */
	mov	x20, #38		/* constant 38 pinned across entire call */

	/* Copy and clamp scalar k per RFC 7748 */
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	and	x3, x3, #~7
	and	x6, x6, #0x7fffffffffffffff
	orr	x6, x6, #0x4000000000000000
	stp	x3, x4, [x28, #X_K]
	stp	x5, x6, [x28, #(X_K + 16)]

	/* Load point u into x1 and x3, masking bit 255 */
	ldp	x3, x4, [x2, #0]
	ldp	x5, x6, [x2, #16]
	and	x6, x6, #0x7fffffffffffffff
	stp	x3, x4, [x28, #X_X1]
	stp	x5, x6, [x28, #(X_X1 + 16)]
	stp	x3, x4, [x28, #X_X3]
	stp	x5, x6, [x28, #(X_X3 + 16)]

	/* x2 = 1, z2 = 0, z3 = 1 */
	mov	x3, #1
	stp	x3, xzr, [x28, #X_X2]
	stp	xzr, xzr, [x28, #(X_X2 + 16)]
	stp	xzr, xzr, [x28, #X_Z2]
	stp	xzr, xzr, [x28, #(X_Z2 + 16)]
	stp	x3, xzr, [x28, #X_Z3]
	stp	xzr, xzr, [x28, #(X_Z3 + 16)]

	mov	w25, #254		/* bit index i = 254..0 (public) */
	mov	x26, #0			/* previous swap bit */
	movz	x1, #0xdb42
	movk	x1, #0x0001, lsl #16	/* 121666 pinned in x1 across ladder */

	.p2align 4
LSYM(x_ladder):
	lsr	w3, w25, #3
	ldrb	w4, [x28, x3]		/* k[i >> 3] (public index) */
	and	w5, w25, #7
	lsr	w4, w4, w5
	and	x4, x4, #1		/* kt */
	eor	x19, x26, x4		/* swap ^= kt */
	mov	x26, x4
	cmp	x19, #0
	csetm	x19, ne			/* mask = all-1s if swap else 0 */

	/* Combined cswap(x2, x3) and keep new x2 in x3..x6 */
	ldp	x3, x4, [x28, #X_X2]
	ldp	x5, x6, [x28, #(X_X2 + 16)]
	ldp	x7, x8, [x28, #X_X3]
	ldp	x9, x10, [x28, #(X_X3 + 16)]
	eor	x11, x3, x7
	eor	x12, x4, x8
	eor	x13, x5, x9
	eor	x14, x6, x10
	and	x11, x11, x19
	and	x12, x12, x19
	and	x13, x13, x19
	and	x14, x14, x19
	eor	x3, x3, x11
	eor	x4, x4, x12
	eor	x5, x5, x13
	eor	x6, x6, x14
	eor	x7, x7, x11
	eor	x8, x8, x12
	eor	x9, x9, x13
	eor	x10, x10, x14
	stp	x7, x8, [x28, #X_X3]
	stp	x9, x10, [x28, #(X_X3 + 16)]

	/* Combined cswap(z2, z3) reusing x19 mask; keep new z2 in x11..x14 */
	ldp	x11, x12, [x28, #X_Z2]
	ldp	x13, x14, [x28, #(X_Z2 + 16)]
	ldp	x7, x8, [x28, #X_Z3]
	ldp	x9, x10, [x28, #(X_Z3 + 16)]
	eor	x15, x11, x7
	eor	x16, x12, x8
	eor	x17, x13, x9
	eor	x21, x14, x10
	and	x15, x15, x19
	and	x16, x16, x19
	and	x17, x17, x19
	and	x21, x21, x19
	eor	x11, x11, x15
	eor	x12, x12, x16
	eor	x13, x13, x17
	eor	x14, x14, x21
	eor	x7, x7, x15
	eor	x8, x8, x16
	eor	x9, x9, x17
	eor	x10, x10, x21
	stp	x7, x8, [x28, #X_Z3]
	stp	x9, x10, [x28, #(X_Z3 + 16)]

	/* x3..x6 = x2, x11..x14 = z2. Compute A = x2 + z2, B = x2 - z2 (zero reloads!) */
	FE25519_ADD_RR x15, x16, x17, x19, x3, x4, x5, x6, x11, x12, x13, x14, x20, x21
	FE25519_SUB_RR x21, x22, x23, x24, x3, x4, x5, x6, x11, x12, x13, x14, x20, x7
	stp	x15, x16, [x28, #X_A]
	stp	x17, x19, [x28, #(X_A + 16)]
	stp	x21, x22, [x28, #X_B]
	stp	x23, x24, [x28, #(X_B + 16)]

	/* AA = A^2 directly from x15..x19 (no reload!) */
	mov	x3, x15
	mov	x4, x16
	mov	x5, x17
	mov	x6, x19
	FE25519_SQR_REGS x20
	stp	x7, x8, [x28, #X_AA]
	stp	x9, x10, [x28, #(X_AA + 16)]

	/* BB = B^2 (reload B) */
	ldp	x3, x4, [x28, #X_B]
	ldp	x5, x6, [x28, #(X_B + 16)]
	FE25519_SQR_REGS x20
	stp	x7, x8, [x28, #X_BB]
	stp	x9, x10, [x28, #(X_BB + 16)]

	/* E = AA - BB (BB already in x7..x10) */
	ldp	x3, x4, [x28, #X_AA]
	ldp	x5, x6, [x28, #(X_AA + 16)]
	FE25519_SUB_RR x11, x12, x13, x14, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	stp	x11, x12, [x28, #X_E]
	stp	x13, x14, [x28, #(X_E + 16)]

	/* x2 = AA * BB (AA already in x3..x6, BB at [x28 + X_BB]) */
	add	x2, x28, #X_BB
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x28, #X_X2]
	stp	x9, x10, [x28, #(X_X2 + 16)]

	/* C = x3 + z3, D = x3 - z3 -> DA = D * A, CB = C * B */
	ldp	x3, x4, [x28, #X_X3]
	ldp	x5, x6, [x28, #(X_X3 + 16)]
	ldp	x11, x12, [x28, #X_Z3]
	ldp	x13, x14, [x28, #(X_Z3 + 16)]
	FE25519_ADD_RR x15, x16, x17, x19, x3, x4, x5, x6, x11, x12, x13, x14, x20, x21
	FE25519_SUB_RR x3, x4, x5, x6, x3, x4, x5, x6, x11, x12, x13, x14, x20, x21
	stp	x15, x16, [x28, #X_X3]
	stp	x17, x19, [x28, #(X_X3 + 16)]

	/* DA = D * A (D already in x3..x6) */
	add	x2, x28, #X_A
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x28, #X_DA]
	stp	x9, x10, [x28, #(X_DA + 16)]

	/* CB = C * B */
	ldp	x3, x4, [x28, #X_X3]
	ldp	x5, x6, [x28, #(X_X3 + 16)]
	add	x2, x28, #X_B
	FE25519_MUL_AB_REGS x2, x20

	/* Load DA -> x11..x14 (CB already in x7..x10! Eliminates X_CB store/reload) */
	ldp	x11, x12, [x28, #X_DA]
	ldp	x13, x14, [x28, #(X_DA + 16)]
	/* T1 = DA + CB -> x3..x6; T2 = DA - CB -> save in X_T */
	FE25519_ADD_RR x3, x4, x5, x6, x11, x12, x13, x14, x7, x8, x9, x10, x20, x15
	FE25519_SUB_RR x15, x16, x17, x19, x11, x12, x13, x14, x7, x8, x9, x10, x20, x21
	stp	x15, x16, [x28, #X_T]
	stp	x17, x19, [x28, #(X_T + 16)]

	/* x3 = (DA + CB)^2 */
	FE25519_SQR_REGS x20
	stp	x7, x8, [x28, #X_X3]
	stp	x9, x10, [x28, #(X_X3 + 16)]

	/* z3 = x1 * (DA - CB)^2 */
	ldp	x3, x4, [x28, #X_T]
	ldp	x5, x6, [x28, #(X_T + 16)]
	FE25519_SQR_REGS x20
	mov	x3, x7
	mov	x4, x8
	mov	x5, x9
	mov	x6, x10
	add	x2, x28, #X_X1
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x28, #X_Z3]
	stp	x9, x10, [x28, #(X_Z3 + 16)]

	/* z2 = E * (BB + 121666 * E) */
	ldp	x3, x4, [x28, #X_E]
	ldp	x5, x6, [x28, #(X_E + 16)]
	mul	x7, x3, x1
	mul	x8, x4, x1
	mul	x9, x5, x1
	mul	x10, x6, x1
	umulh	x11, x3, x1
	umulh	x12, x4, x1
	umulh	x13, x5, x1
	umulh	x14, x6, x1
	adds	x8, x8, x11
	adcs	x9, x9, x12
	adcs	x10, x10, x13
	adc	x14, x14, xzr
	mul	x14, x14, x20
	adds	x7, x7, x14
	adcs	x8, x8, xzr
	adcs	x9, x9, xzr
	adcs	x10, x10, xzr
	csel	x14, x20, xzr, hs
	add	x7, x7, x14

	ldp	x11, x12, [x28, #X_BB]
	ldp	x13, x14, [x28, #(X_BB + 16)]
	FE25519_ADD_RR x7, x8, x9, x10, x11, x12, x13, x14, x7, x8, x9, x10, x20, x15
	stp	x7, x8, [x28, #X_T]
	stp	x9, x10, [x28, #(X_T + 16)]
	/* E is still in x3..x6! */
	add	x2, x28, #X_T
	FE25519_MUL_AB_REGS x2, x20
	stp	x7, x8, [x28, #X_Z2]
	stp	x9, x10, [x28, #(X_Z2 + 16)]

	subs	w25, w25, #1
	b.ge	LSYM(x_ladder)

	/* Inline final cswap(x2, x3, swap) and cswap(z2, z3, swap) reusing one mask */
	cmp	x26, #0
	csetm	x19, ne
	ldp	x3, x4, [x28, #X_X2]
	ldp	x5, x6, [x28, #(X_X2 + 16)]
	ldp	x7, x8, [x28, #X_X3]
	ldp	x9, x10, [x28, #(X_X3 + 16)]
	eor	x11, x3, x7
	eor	x12, x4, x8
	eor	x13, x5, x9
	eor	x14, x6, x10
	and	x11, x11, x19
	and	x12, x12, x19
	and	x13, x13, x19
	and	x14, x14, x19
	eor	x3, x3, x11
	eor	x4, x4, x12
	eor	x5, x5, x13
	eor	x6, x6, x14
	stp	x3, x4, [x28, #X_X2]
	stp	x5, x6, [x28, #(X_X2 + 16)]

	ldp	x3, x4, [x28, #X_Z2]
	ldp	x5, x6, [x28, #(X_Z2 + 16)]
	ldp	x7, x8, [x28, #X_Z3]
	ldp	x9, x10, [x28, #(X_Z3 + 16)]
	eor	x11, x3, x7
	eor	x12, x4, x8
	eor	x13, x5, x9
	eor	x14, x6, x10
	and	x11, x11, x19
	and	x12, x12, x19
	and	x13, x13, x19
	and	x14, x14, x19
	eor	x3, x3, x11
	eor	x4, x4, x12
	eor	x5, x5, x13
	eor	x6, x6, x14
	stp	x3, x4, [x28, #X_Z2]
	stp	x5, x6, [x28, #(X_Z2 + 16)]

	/* Inversion: z2^(2^255 - 21) via standard addition chain (RFC 7748) */
	add	x0, x28, #X_A		/* a = z^2 */
	add	x1, x28, #X_Z2
	bl	LSYM(fe_sqr_core)
	add	x0, x28, #X_B		/* b = z^8 */
	add	x1, x28, #X_A
	mov	w26, #2
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_B		/* b = z^9 */
	add	x1, x28, #X_B
	add	x2, x28, #X_Z2
	bl	LSYM(fe_mul_core)
	add	x0, x28, #X_T		/* c = z^11 (using X_T as C slot) */
	add	x1, x28, #X_B
	add	x2, x28, #X_A
	bl	LSYM(fe_mul_core)
	add	x0, x28, #X_AA		/* t = z^22 */
	add	x1, x28, #X_T
	bl	LSYM(fe_sqr_core)
	add	x0, x28, #X_B		/* b = z^(2^5 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = b^(2^5) */
	add	x1, x28, #X_B
	mov	w26, #5
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_B		/* b = z^(2^10 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = b^(2^10) */
	add	x1, x28, #X_B
	mov	w26, #10
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_DA		/* d = z^(2^20 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = d^(2^20) */
	add	x1, x28, #X_DA
	mov	w26, #20
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_AA		/* t = z^(2^40 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_DA
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = t^(2^10) */
	add	x1, x28, #X_AA
	mov	w26, #10
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_DA		/* d = z^(2^50 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = d^(2^50) */
	add	x1, x28, #X_DA
	mov	w26, #50
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_CB		/* cb = z^(2^100 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_DA
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = cb^(2^100) */
	add	x1, x28, #X_CB
	mov	w26, #100
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_CB		/* cb = z^(2^200 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_CB
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_CB		/* cb = cb^(2^50) */
	add	x1, x28, #X_CB
	mov	w26, #50
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_CB		/* cb = z^(2^250 - 1) */
	add	x1, x28, #X_CB
	add	x2, x28, #X_DA
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_CB		/* cb = cb^(2^5) = z^(2^255 - 32) */
	add	x1, x28, #X_CB
	mov	w26, #5
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_Z2		/* z2 = z^(2^255 - 21) */
	add	x1, x28, #X_CB
	add	x2, x28, #X_T
	bl	LSYM(fe_mul_core)

	/* x2 = x2 * z2 */
	add	x0, x28, #X_X2
	add	x1, x28, #X_X2
	add	x2, x28, #X_Z2
	bl	LSYM(fe_mul_core)

	/* Canonical reduction mod p = 2^255 - 19 */
	ldp	x3, x4, [x28, #X_X2]
	ldp	x5, x6, [x28, #(X_X2 + 16)]
	lsr	x7, x6, #63
	and	x6, x6, #0x7fffffffffffffff
	mov	x8, #19
	mul	x7, x7, x8
	adds	x3, x3, x7
	adcs	x4, x4, xzr
	adcs	x5, x5, xzr
	adcs	x6, x6, xzr

	adds	x9, x3, #19
	adcs	x10, x4, xzr
	adcs	x11, x5, xzr
	adcs	x12, x6, xzr
	asr	x13, x12, #63		/* all-1s if r >= p, else 0 */
	and	x12, x12, #0x7fffffffffffffff
	cmp	x13, #0
	csel	x3, x9, x3, ne
	csel	x4, x10, x4, ne
	csel	x5, x11, x5, ne
	csel	x6, x12, x6, ne

	stp	x3, x4, [x27, #0]
	stp	x5, x6, [x27, #16]

	/* Return 0 if non-zero, -1 if all-zero */
	orr	x3, x3, x4
	orr	x5, x5, x6
	orr	x3, x3, x5
	cmp	x3, #0
	csetm	w26, eq

	/* Wipe stack workspace */
	mov	x3, x28
	mov	x4, #(X_WSZ / 16)
LSYM(x_wipe):
	stp	xzr, xzr, [x3], #16
	subs	x4, x4, #1
	b.ne	LSYM(x_wipe)

	mov	w0, w26
	add	sp, sp, #X_WSZ
	ldp	x29, x30, [sp, #80]
	ldp	x27, x28, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #96
	ret
FUNC_END SYM(hw_x25519_arm64)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
