/*
 * src/common/asm/x25519_arm64.S - constant-time X25519 (RFC 7748) for AArch64.
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A 64x64->128 multiply instructions (mul, umulh, adds, adcs, csel)
 * in 4x64-bit redundant radix-2^64 representation mod 2^256 - 38 (= 2p).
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
 * Clobbers r4..r7, t0..t3, c38. */
.macro FE25519_REDUCE_38 r0, r1, r2, r3, r4, r5, r6, r7, t0, t1, t2, t3, c38
	mov	\c38, #38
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

/* --------------------------------------------------------------------------
 * Internal: fe25519_mul_core
 * Inputs: x0 = out[4], x1 = a[4], x2 = b[4] (may alias freely)
 * Preserves x0, x19..x28. Clobbers x3..x17, x19..x25 (caller saves x19..x25).
 * -------------------------------------------------------------------------- */
	.text
	.p2align 4
LSYM(fe_mul_core):
	ldp	x3, x4, [x1, #0]	/* a0, a1 */
	ldp	x5, x6, [x1, #16]	/* a2, a3 */

	/* j = 0: a * b[0] -> x7..x11 */
	ldr	x15, [x2, #0]
	mul	x7, x3, x15
	umulh	x19, x3, x15
	mul	x8, x4, x15
	umulh	x20, x4, x15
	mul	x9, x5, x15
	umulh	x21, x5, x15
	mul	x10, x6, x15
	umulh	x22, x6, x15
	adds	x8, x8, x19
	adcs	x9, x9, x20
	adcs	x10, x10, x21
	adc	x11, x22, xzr

	/* j = 1: a * b[1] -> x8..x12 */
	ldr	x15, [x2, #8]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x20, x4, x15
	mul	x23, x5, x15
	umulh	x21, x5, x15
	mul	x24, x6, x15
	umulh	x22, x6, x15
	adds	x8, x8, x16
	adcs	x9, x9, x17
	adcs	x10, x10, x23
	adcs	x11, x11, x24
	adc	x12, xzr, xzr
	adds	x9, x9, x19
	adcs	x10, x10, x20
	adcs	x11, x11, x21
	adc	x12, x12, x22

	/* j = 2: a * b[2] -> x9..x13 */
	ldr	x15, [x2, #16]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x20, x4, x15
	mul	x23, x5, x15
	umulh	x21, x5, x15
	mul	x24, x6, x15
	umulh	x22, x6, x15
	adds	x9, x9, x16
	adcs	x10, x10, x17
	adcs	x11, x11, x23
	adcs	x12, x12, x24
	adc	x13, xzr, xzr
	adds	x10, x10, x19
	adcs	x11, x11, x20
	adcs	x12, x12, x21
	adc	x13, x13, x22

	/* j = 3: a * b[3] -> x10..x14 */
	ldr	x15, [x2, #24]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x20, x4, x15
	mul	x23, x5, x15
	umulh	x21, x5, x15
	mul	x24, x6, x15
	umulh	x22, x6, x15
	adds	x10, x10, x16
	adcs	x11, x11, x17
	adcs	x12, x12, x23
	adcs	x13, x13, x24
	adc	x14, xzr, xzr
	adds	x11, x11, x19
	adcs	x12, x12, x20
	adcs	x13, x13, x21
	adc	x14, x14, x22

	FE25519_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* --------------------------------------------------------------------------
 * Internal: fe25519_sqr_core (10-mul symmetric squaring)
 * Inputs: x0 = out[4], x1 = a[4]
 * -------------------------------------------------------------------------- */
	.p2align 4
LSYM(fe_sqr_core):
	ldp	x3, x4, [x1, #0]	/* a0, a1 */
	ldp	x5, x6, [x1, #16]	/* a2, a3 */

	/* Cross products: a0*a1, a0*a2, a0*a3 */
	mul	x8, x3, x4
	umulh	x19, x3, x4
	mul	x9, x3, x5
	umulh	x20, x3, x5
	mul	x10, x3, x6
	umulh	x21, x3, x6
	adds	x9, x9, x19
	adcs	x10, x10, x20
	adc	x11, x21, xzr

	/* Add a1*a2, a1*a3 */
	mul	x16, x4, x5
	umulh	x19, x4, x5
	mul	x17, x4, x6
	umulh	x20, x4, x6
	adds	x10, x10, x16
	adcs	x11, x11, x17
	adc	x12, xzr, xzr
	adds	x11, x11, x19
	adc	x12, x12, x20

	/* Add a2*a3 */
	mul	x16, x5, x6
	umulh	x19, x5, x6
	adds	x12, x12, x16
	adc	x13, x19, xzr

	/* Double cross-product sum (x8..x13) -> (x8..x14) */
	adds	x8, x8, x8
	adcs	x9, x9, x9
	adcs	x10, x10, x10
	adcs	x11, x11, x11
	adcs	x12, x12, x12
	adcs	x13, x13, x13
	adc	x14, xzr, xzr

	/* Add diagonals a0^2, a1^2, a2^2, a3^2 */
	mul	x7, x3, x3
	umulh	x19, x3, x3
	mul	x16, x4, x4
	umulh	x20, x4, x4
	mul	x17, x5, x5
	umulh	x21, x5, x5
	mul	x23, x6, x6
	umulh	x22, x6, x6

	adds	x8, x8, x19
	adcs	x9, x9, x16
	adcs	x10, x10, x20
	adcs	x11, x11, x17
	adcs	x12, x12, x21
	adcs	x13, x13, x23
	adc	x14, x14, x22

	FE25519_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* Internal: r = a + b mod 2^256 - 38 (x0=r, x1=a, x2=b). Clobbers x3..x11. */
	.p2align 4
LSYM(fe_add_core):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ldp	x7, x8, [x2, #0]
	ldp	x9, x10, [x2, #16]
	adds	x3, x3, x7
	adcs	x4, x4, x8
	adcs	x5, x5, x9
	adcs	x6, x6, x10
	mov	x11, #38
	csel	x7, x11, xzr, hs
	adds	x3, x3, x7
	adcs	x4, x4, xzr
	adcs	x5, x5, xzr
	adcs	x6, x6, xzr
	csel	x7, x11, xzr, hs
	add	x3, x3, x7
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* Internal: r = a - b mod 2^256 - 38 (x0=r, x1=a, x2=b). Clobbers x3..x11. */
	.p2align 4
LSYM(fe_sub_core):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ldp	x7, x8, [x2, #0]
	ldp	x9, x10, [x2, #16]
	subs	x3, x3, x7
	sbcs	x4, x4, x8
	sbcs	x5, x5, x9
	sbcs	x6, x6, x10
	mov	x11, #38
	csel	x7, x11, xzr, lo	/* borrow -> subtract 38 mod 2^256 */
	subs	x3, x3, x7
	sbcs	x4, x4, xzr
	sbcs	x5, x5, xzr
	sbcs	x6, x6, xzr
	csel	x7, x11, xzr, lo
	sub	x3, x3, x7
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* Internal: r = a * 121666 mod 2^256 - 38 (x0=r, x1=a). Clobbers x2..x11. */
	.p2align 4
LSYM(fe_mul121666_core):
	movz	x2, #0xdb42
	movk	x2, #0x0001, lsl #16	/* 121666 */
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	mul	x7, x3, x2
	umulh	x3, x3, x2
	mul	x8, x4, x2
	umulh	x4, x4, x2
	mul	x9, x5, x2
	umulh	x5, x5, x2
	mul	x10, x6, x2
	umulh	x6, x6, x2
	adds	x8, x8, x3
	adcs	x9, x9, x4
	adcs	x10, x10, x5
	adc	x6, x6, xzr		/* carry in [0, 121665] */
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

/* --------------------------------------------------------------------------
 * Exported field operations
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_fe25519_mul_arm64), 4
	stp	x19, x20, [sp, #-64]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x29, x30, [sp, #48]
	bl	LSYM(fe_mul_core)
	ldp	x29, x30, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #64
	ret
FUNC_END SYM(hw_fe25519_mul_arm64)

FUNC_START SYM(hw_fe25519_sqr_arm64), 4
	stp	x19, x20, [sp, #-64]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x29, x30, [sp, #48]
	bl	LSYM(fe_sqr_core)
	ldp	x29, x30, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #64
	ret
FUNC_END SYM(hw_fe25519_sqr_arm64)

FUNC_START SYM(hw_fe25519_mul121666_arm64), 4
	b	LSYM(fe_mul121666_core)
FUNC_END SYM(hw_fe25519_mul121666_arm64)

FUNC_START SYM(hw_fe25519_cswap_arm64), 4
	cmp	x2, #0
	csetm	x3, ne			/* mask = all-1s if swap != 0, else 0 */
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
FUNC_END SYM(hw_fe25519_cswap_arm64)

/* Internal: square r = a^(2^n) (x0=r, x1=a, w26=n). Preserves x26. */
	.p2align 4
LSYM(fe_sqr_n):
	stp	x29, x30, [sp, #-16]!
	bl	LSYM(fe_sqr_core)
	subs	w26, w26, #1
	b.eq	LSYM(fe_sqr_n_done)
LSYM(fe_sqr_n_loop):
	mov	x1, x0
	bl	LSYM(fe_sqr_core)
	subs	w26, w26, #1
	b.ne	LSYM(fe_sqr_n_loop)
LSYM(fe_sqr_n_done):
	ldp	x29, x30, [sp], #16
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
.equ X_C,    352
.equ X_D,    384
.equ X_DA,   416
.equ X_CB,   448
.equ X_T,    480
.equ X_WSZ,  512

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

	.p2align 4
LSYM(x_ladder):
	lsr	w3, w25, #3
	ldrb	w4, [x28, x3]		/* k[i >> 3] (public index) */
	and	w5, w25, #7
	lsr	w4, w4, w5
	and	x4, x4, #1		/* kt */
	eor	x2, x26, x4		/* swap ^= kt */
	mov	x26, x4

	/* cswap(x2, x3, swap) and cswap(z2, z3, swap) */
	mov	x24, x2			/* preserve swap across first cswap */
	add	x0, x28, #X_X2
	add	x1, x28, #X_X3
	bl	SYM(hw_fe25519_cswap_arm64)
	mov	x2, x24
	add	x0, x28, #X_Z2
	add	x1, x28, #X_Z3
	bl	SYM(hw_fe25519_cswap_arm64)

	/* A = x2 + z2, B = x2 - z2 */
	add	x0, x28, #X_A
	add	x1, x28, #X_X2
	add	x2, x28, #X_Z2
	bl	LSYM(fe_add_core)
	add	x0, x28, #X_B
	add	x1, x28, #X_X2
	add	x2, x28, #X_Z2
	bl	LSYM(fe_sub_core)

	/* AA = A^2, BB = B^2 */
	add	x0, x28, #X_AA
	add	x1, x28, #X_A
	bl	LSYM(fe_sqr_core)
	add	x0, x28, #X_BB
	add	x1, x28, #X_B
	bl	LSYM(fe_sqr_core)

	/* E = AA - BB */
	add	x0, x28, #X_E
	add	x1, x28, #X_AA
	add	x2, x28, #X_BB
	bl	LSYM(fe_sub_core)

	/* C = x3 + z3, D = x3 - z3 */
	add	x0, x28, #X_C
	add	x1, x28, #X_X3
	add	x2, x28, #X_Z3
	bl	LSYM(fe_add_core)
	add	x0, x28, #X_D
	add	x1, x28, #X_X3
	add	x2, x28, #X_Z3
	bl	LSYM(fe_sub_core)

	/* DA = D * A, CB = C * B */
	add	x0, x28, #X_DA
	add	x1, x28, #X_D
	add	x2, x28, #X_A
	bl	LSYM(fe_mul_core)
	add	x0, x28, #X_CB
	add	x1, x28, #X_C
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	/* x3 = (DA + CB)^2 */
	add	x0, x28, #X_T
	add	x1, x28, #X_DA
	add	x2, x28, #X_CB
	bl	LSYM(fe_add_core)
	add	x0, x28, #X_X3
	add	x1, x28, #X_T
	bl	LSYM(fe_sqr_core)

	/* z3 = x1 * (DA - CB)^2 */
	add	x0, x28, #X_T
	add	x1, x28, #X_DA
	add	x2, x28, #X_CB
	bl	LSYM(fe_sub_core)
	add	x0, x28, #X_T
	add	x1, x28, #X_T
	bl	LSYM(fe_sqr_core)
	add	x0, x28, #X_Z3
	add	x1, x28, #X_X1
	add	x2, x28, #X_T
	bl	LSYM(fe_mul_core)

	/* x2 = AA * BB */
	add	x0, x28, #X_X2
	add	x1, x28, #X_AA
	add	x2, x28, #X_BB
	bl	LSYM(fe_mul_core)

	/* z2 = E * (BB + 121666 * E)  [== E * (AA + 121665 * E), since E = AA - BB] */
	add	x0, x28, #X_T
	add	x1, x28, #X_E
	bl	LSYM(fe_mul121666_core)
	add	x0, x28, #X_T
	add	x1, x28, #X_BB
	add	x2, x28, #X_T
	bl	LSYM(fe_add_core)
	add	x0, x28, #X_Z2
	add	x1, x28, #X_E
	add	x2, x28, #X_T
	bl	LSYM(fe_mul_core)

	subs	w25, w25, #1
	b.ge	LSYM(x_ladder)

	/* Final cswap(x2, x3, swap) and cswap(z2, z3, swap) */
	mov	x2, x26
	add	x0, x28, #X_X2
	add	x1, x28, #X_X3
	bl	SYM(hw_fe25519_cswap_arm64)
	mov	x2, x26
	add	x0, x28, #X_Z2
	add	x1, x28, #X_Z3
	bl	SYM(hw_fe25519_cswap_arm64)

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
	add	x0, x28, #X_C		/* c = z^11 */
	add	x1, x28, #X_B
	add	x2, x28, #X_A
	bl	LSYM(fe_mul_core)
	add	x0, x28, #X_AA		/* t = z^22 */
	add	x1, x28, #X_C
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
	add	x0, x28, #X_D		/* d = z^(2^20 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = d^(2^20) */
	add	x1, x28, #X_D
	mov	w26, #20
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_AA		/* t = z^(2^40 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_D
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = t^(2^10) */
	add	x1, x28, #X_AA
	mov	w26, #10
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_D		/* d = z^(2^50 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_B
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_AA		/* t = d^(2^50) */
	add	x1, x28, #X_D
	mov	w26, #50
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_CB		/* cb = z^(2^100 - 1) */
	add	x1, x28, #X_AA
	add	x2, x28, #X_D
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
	add	x2, x28, #X_D
	bl	LSYM(fe_mul_core)

	add	x0, x28, #X_CB		/* cb = cb^(2^5) = z^(2^255 - 32) */
	add	x1, x28, #X_CB
	mov	w26, #5
	bl	LSYM(fe_sqr_n)
	add	x0, x28, #X_Z2		/* z2 = z^(2^255 - 21) */
	add	x1, x28, #X_CB
	add	x2, x28, #X_C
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
	/* Constant-time select via bit 63 sign mask (zero branches on secret) */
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
	csetm	w26, eq			/* -1 if zero, 0 if non-zero */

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
