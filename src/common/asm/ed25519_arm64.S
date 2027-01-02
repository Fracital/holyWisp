/*
 * src/common/asm/ed25519_arm64.S - AArch64 Ed25519 (RFC 8032) verification kernels.
 *
 * Uses baseline ARMv8-A 64x64->128 multiply instructions (mul, umulh, adds, adcs, csel)
 * in 4x64-bit redundant radix-2^64 representation mod 2^256 - 38 (= 2p).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Zero x18/w18 usage (reserved on Darwin). Stack stays 16-byte aligned at all times.
 *
 * C declarations:
 *   int hw_ed25519_verify_core_arm64(const uint8_t sig[64], const uint8_t pub[32],
 *                                    const int8_t ws[257], const int8_t wh[257], int top);
 *
 * Caller must already verify:
 *   - sig + 32 (scalar s) < L
 *   - y_A = pub with bit 255 cleared < p
 *   - y_R = sig with bit 255 cleared < p
 *   - ws is wNAF-5 of s, wh is wNAF-5 of h = SHA512(R||A||M) mod L
 *   - top is highest index >= 0 with ws[top] != 0 or wh[top] != 0 (or < 0 for identity)
 *
 * Zero final field inversion: checks X_P * Z_R == X_R * Z_P (or directly projective
 * Y_P == y_R * Z_P and X_P == x_R * Z_P using recovered R from sig[0..31]).
 * Actually verifies exact RFC 8032 equality:
 *   1. Unpack -A from pub (rejects invalid curve point).
 *   2. Unpack +R from sig (rejects invalid curve point).
 *   3. Joint wNAF-5 double-scalar mul: P = [s]B + [h](-A) = (X, Y, Z, T).
 *   4. Zero final inversion check:
 *        (X - x_R * Z) == 0 mod p   AND   (Y - y_R * Z) == 0 mod p
 *      Because Z != 0 (group law on Edwards curve with d non-square is complete),
 *      P = (X/Z, Y/Z) equals R = (x_R, y_R) iff X == x_R*Z and Y == y_R*Z mod p.
 *      This saves 254S + 11M (~10% of total verify time) while remaining exact for
 *      canonical encoding (caller already enforced y_R < p, and unpacking R enforces
 *      unique x_R in [0, p-1] matching sign bit sig[31]>>7).
 */
#if defined(__aarch64__) && !defined(HW_ECC_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* Fold 512-bit accumulator (r0..r3 = low, r4..r7 = high) mod 2^256 - 38 into r0..r3.
 * c38 must hold 38. Clobbers r4..r7, t0..t3. */
.macro ED_REDUCE_38 r0, r1, r2, r3, r4, r5, r6, r7, t0, t1, t2, t3, c38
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
	adc	\t0, xzr, xzr

	adds	\r1, \r1, \r4
	adcs	\r2, \r2, \r5
	adcs	\r3, \r3, \r6
	adc	\t0, \t0, \r7

	mul	\t0, \t0, \c38
	adds	\r0, \r0, \t0
	adcs	\r1, \r1, xzr
	adcs	\r2, \r2, xzr
	adcs	\r3, \r3, xzr
	csel	\t0, \c38, xzr, hs
	add	\r0, \r0, \t0
.endm

/* r = a + b mod 2^256 - 38. */
.macro ED_ADD_RR r0, r1, r2, r3, a0, a1, a2, a3, b0, b1, b2, b3, c38, tmp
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

/* r = a - b mod 2^256 - 38. */
.macro ED_SUB_RR r0, r1, r2, r3, a0, a1, a2, a3, b0, b1, b2, b3, c38, tmp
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

/* 4x4 multiply mod 2^256 - 38:
 * Inputs: x3..x6 = a[0..3], bptr = pointer to b[0..3], c38 = 38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x24. */
.macro ED_MUL_AB_REGS bptr, c38
	/* j = 0 */
	ldr	x15, [\bptr, #0]
	mul	x7, x3, x15
	umulh	x19, x3, x15
	mul	x8, x4, x15
	umulh	x21, x4, x15
	mul	x9, x5, x15
	umulh	x22, x5, x15
	mul	x10, x6, x15
	umulh	x23, x6, x15
	adds	x8, x8, x19
	adcs	x9, x9, x21
	adcs	x10, x10, x22
	adc	x11, x23, xzr

	/* j = 1 */
	ldr	x15, [\bptr, #8]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x21, x4, x15
	mul	x24, x5, x15
	umulh	x22, x5, x15
	mul	x12, x6, x15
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

	/* j = 2 */
	ldr	x15, [\bptr, #16]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x21, x4, x15
	mul	x24, x5, x15
	umulh	x22, x5, x15
	mul	x13, x6, x15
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

	/* j = 3 */
	ldr	x15, [\bptr, #24]
	mul	x16, x3, x15
	umulh	x19, x3, x15
	mul	x17, x4, x15
	umulh	x21, x4, x15
	mul	x24, x5, x15
	umulh	x22, x5, x15
	mul	x14, x6, x15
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

	ED_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* Symmetric 10-mul squaring mod 2^256 - 38.
 * Inputs: x3..x6 = a[0..3], c38 = 38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x23. */
.macro ED_SQR_REGS c38
	mul	x8, x3, x4
	umulh	x19, x3, x4
	mul	x9, x3, x5
	umulh	x21, x3, x5
	mul	x10, x3, x6
	umulh	x22, x3, x6
	adds	x9, x9, x19
	adcs	x10, x10, x21
	adc	x11, x22, xzr

	mul	x16, x4, x5
	umulh	x19, x4, x5
	mul	x17, x4, x6
	umulh	x21, x4, x6
	adds	x10, x10, x16
	adcs	x11, x11, x17
	adc	x12, xzr, xzr
	adds	x11, x11, x19
	adc	x12, x12, x21

	mul	x16, x5, x6
	umulh	x19, x5, x6
	adds	x12, x12, x16
	adc	x13, x19, xzr

	adds	x8, x8, x8
	adcs	x9, x9, x9
	adcs	x10, x10, x10
	adcs	x11, x11, x11
	adcs	x12, x12, x12
	adcs	x13, x13, x13
	adc	x14, xzr, xzr

	mul	x7, x3, x3
	umulh	x19, x3, x3
	mul	x16, x4, x4
	umulh	x21, x4, x4
	mul	x17, x5, x5
	umulh	x22, x5, x5
	mul	x15, x6, x6
	umulh	x23, x6, x6

	adds	x8, x8, x19
	adcs	x9, x9, x16
	adcs	x10, x10, x21
	adcs	x11, x11, x17
	adcs	x12, x12, x22
	adcs	x13, x13, x15
	adc	x14, x14, x23

	ED_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* Internal helper macros for stack-based field ops. Expect x20 = 38. */
.text
.p2align 4
LSYM(ed_mul):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

.p2align 4
LSYM(ed_sqr):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ED_SQR_REGS x20
	stp	x7, x8, [x0, #0]
	stp	x9, x10, [x0, #16]
	ret

/* Register-resident repeated squaring: out = a^(2^w2).
 * Inputs: x0 = out, x1 = in, w2 = count >= 1. Expects x20 = 38. */
.p2align 4
LSYM(ed_sqn):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	mov	w25, w2
LSYM(ed_sqn_loop):
	ED_SQR_REGS x20
	subs	w25, w25, #1
	mov	x3, x7
	mov	x4, x8
	mov	x5, x9
	mov	x6, x10
	b.ne	LSYM(ed_sqn_loop)
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* out = a + b mod 2^256 - 38. Inputs: x0=out, x1=a, x2=b. Expects x20=38. */
.p2align 4
LSYM(ed_add):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ldp	x7, x8, [x2, #0]
	ldp	x9, x10, [x2, #16]
	ED_ADD_RR x3, x4, x5, x6, x3, x4, x5, x6, x7, x8, x9, x10, x20, x11
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* out = a - b mod 2^256 - 38. Inputs: x0=out, x1=a, x2=b. Expects x20=38. */
.p2align 4
LSYM(ed_sub):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ldp	x7, x8, [x2, #0]
	ldp	x9, x10, [x2, #16]
	ED_SUB_RR x3, x4, x5, x6, x3, x4, x5, x6, x7, x8, x9, x10, x20, x11
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* out = -a mod 2^256 - 38. Inputs: x0=out, x1=a. Expects x20=38. */
.p2align 4
LSYM(ed_neg):
	ldp	x7, x8, [x1, #0]
	ldp	x9, x10, [x1, #16]
	ED_SUB_RR x3, x4, x5, x6, xzr, xzr, xzr, xzr, x7, x8, x9, x10, x20, x11
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* Canonicalize fe4 at x1 mod p = 2^255 - 19 into x0 (32B LE).
 * Clobbers x3..x12. */
.p2align 4
LSYM(ed_canon):
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	lsr	x7, x6, #63
	and	x6, x6, #0x7fffffffffffffff
	mov	x8, #19
	mul	x7, x7, x8
	adds	x3, x3, x7
	adcs	x4, x4, xzr
	adcs	x5, x5, xzr
	adc	x6, x6, xzr

	/* Conditional subtract p: add 19 and check bit 63 of limb 3. */
	adds	x9, x3, x8
	adcs	x10, x4, xzr
	adcs	x11, x5, xzr
	adc	x12, x6, xzr
	tst	x12, #(1 << 63)
	and	x12, x12, #0x7fffffffffffffff
	csel	x3, x9, x3, ne
	csel	x4, x10, x4, ne
	csel	x5, x11, x5, ne
	csel	x6, x12, x6, ne

	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* Return 0 if fe4[x0] == fe4[x1] mod p, else 1. */
.p2align 4
LSYM(ed_neq):
	stp	x29, x30, [sp, #-96]!
	mov	x29, sp
	str	x26, [sp, #16]
	mov	x26, x1
	mov	x1, x0
	add	x0, sp, #32
	bl	LSYM(ed_canon)
	mov	x1, x26
	add	x0, sp, #64
	bl	LSYM(ed_canon)
	ldp	x3, x4, [sp, #32]
	ldp	x5, x6, [sp, #48]
	ldp	x7, x8, [sp, #64]
	ldp	x9, x10, [sp, #80]
	eor	x3, x3, x7
	eor	x4, x4, x8
	eor	x5, x5, x9
	eor	x6, x6, x10
	orr	x3, x3, x4
	orr	x5, x5, x6
	orr	x3, x3, x5
	cmp	x3, #0
	cset	w0, ne
	ldr	x26, [sp, #16]
	ldp	x29, x30, [sp], #96
	ret

/* pow2523: out = z^((p-5)/8) mod p.
 * Inputs: x0 = out, x1 = z. Expects x20 = 38. Uses 256B stack scratch. */
.p2align 4
LSYM(ed_pow2523):
	stp	x29, x30, [sp, #-32]!
	stp	x26, x27, [sp, #16]
	sub	sp, sp, #256
	mov	x26, x0			/* out */
	mov	x27, x1			/* z */

	/* Offsets: z2=0, z9=32, z11=64, z2_5=96, z2_10=128, z2_20=160, z2_50=192, t=224 */
	/* z2 = z^2 */
	add	x0, sp, #0
	mov	x1, x27
	bl	LSYM(ed_sqr)
	/* t = z2^(2^2) = z^8 */
	add	x0, sp, #224
	add	x1, sp, #0
	mov	w2, #2
	bl	LSYM(ed_sqn)
	/* z9 = t * z */
	add	x0, sp, #32
	add	x1, sp, #224
	mov	x2, x27
	bl	LSYM(ed_mul)
	/* z11 = z9 * z2 */
	add	x0, sp, #64
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_mul)
	/* t = z11^2 */
	add	x0, sp, #224
	add	x1, sp, #64
	bl	LSYM(ed_sqr)
	/* z2_5 = t * z9 */
	add	x0, sp, #96
	add	x1, sp, #224
	add	x2, sp, #32
	bl	LSYM(ed_mul)
	/* t = z2_5^(2^5) */
	add	x0, sp, #224
	add	x1, sp, #96
	mov	w2, #5
	bl	LSYM(ed_sqn)
	/* z2_10 = t * z2_5 */
	add	x0, sp, #128
	add	x1, sp, #224
	add	x2, sp, #96
	bl	LSYM(ed_mul)
	/* t = z2_10^(2^10) */
	add	x0, sp, #224
	add	x1, sp, #128
	mov	w2, #10
	bl	LSYM(ed_sqn)
	/* z2_20 = t * z2_10 */
	add	x0, sp, #160
	add	x1, sp, #224
	add	x2, sp, #128
	bl	LSYM(ed_mul)
	/* t = z2_20^(2^20) */
	add	x0, sp, #224
	add	x1, sp, #160
	mov	w2, #20
	bl	LSYM(ed_sqn)
	/* t = t * z2_20 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #160
	bl	LSYM(ed_mul)
	/* t = t^(2^10) */
	add	x0, sp, #224
	add	x1, sp, #224
	mov	w2, #10
	bl	LSYM(ed_sqn)
	/* z2_50 = t * z2_10 */
	add	x0, sp, #192
	add	x1, sp, #224
	add	x2, sp, #128
	bl	LSYM(ed_mul)
	/* t = z2_50^(2^50) */
	add	x0, sp, #224
	add	x1, sp, #192
	mov	w2, #50
	bl	LSYM(ed_sqn)
	/* z2_100 (reuse z2_20 slot at 160) = t * z2_50 */
	add	x0, sp, #160
	add	x1, sp, #224
	add	x2, sp, #192
	bl	LSYM(ed_mul)
	/* t = z2_100^(2^100) */
	add	x0, sp, #224
	add	x1, sp, #160
	mov	w2, #100
	bl	LSYM(ed_sqn)
	/* t = t * z2_100 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #160
	bl	LSYM(ed_mul)
	/* t = t^(2^50) */
	add	x0, sp, #224
	add	x1, sp, #224
	mov	w2, #50
	bl	LSYM(ed_sqn)
	/* t = t * z2_50 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #192
	bl	LSYM(ed_mul)
	/* t = t^(2^2) */
	add	x0, sp, #224
	add	x1, sp, #224
	mov	w2, #2
	bl	LSYM(ed_sqn)
	/* out = t * z */
	mov	x0, x26
	add	x1, sp, #224
	mov	x2, x27
	bl	LSYM(ed_mul)

	add	sp, sp, #256
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

/* Extended point layout (128 bytes): x=+0, y=+32, z=+64, t=+96.
 * Duif affine layout (96 bytes):     ypx=+0, ymx=+32, d2xy=+64.
 * Cached layout (128 bytes):         ypx=+0, ymx=+32, z2=+64, d2t=+96. */

/* Unpack compressed point p[32] at x1 into extended point r at x0.
 * If w2 != 0, negate x (for -A); if w2 == 0, keep +x (for +R).
 * Returns 0 on success, -1 on invalid point. Expects x20 = 38. */
.p2align 4
LSYM(ed_unpack_pt):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #256

	mov	x26, x0			/* r */
	ldrb	w27, [x1, #31]		/* sign byte */
	lsr	w27, w27, #7		/* sign bit (0 or 1) */
	mov	w28, w2			/* neg flag */

	/* r->y = y (bit 255 cleared), r->z = 1 */
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	and	x6, x6, #0x7fffffffffffffff
	stp	x3, x4, [x26, #32]
	stp	x5, x6, [x26, #48]
	mov	x3, #1
	stp	x3, xzr, [x26, #64]
	stp	xzr, xzr, [x26, #80]

	/* Stack scratch: num=0, den=32, den2=64, den4=96, den6=128, t=160, chk=192 */
	/* num = y^2 */
	add	x0, sp, #0
	add	x1, x26, #32
	bl	LSYM(ed_sqr)
	/* den = num * d + 1 */
	add	x0, sp, #32
	add	x1, sp, #0
	LOAD_ADDR x2, LSYM(ed_const_d)
	bl	LSYM(ed_mul)
	add	x0, sp, #32
	add	x1, sp, #32
	add	x2, x26, #64
	bl	LSYM(ed_add)
	/* num = num - 1 */
	add	x0, sp, #0
	add	x1, sp, #0
	add	x2, x26, #64
	bl	LSYM(ed_sub)

	/* den2 = den^2, den4 = den2^2, den6 = den4 * den2 */
	add	x0, sp, #64
	add	x1, sp, #32
	bl	LSYM(ed_sqr)
	add	x0, sp, #96
	add	x1, sp, #64
	bl	LSYM(ed_sqr)
	add	x0, sp, #128
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_mul)

	/* t = (den6 * num) * den */
	add	x0, sp, #160
	add	x1, sp, #128
	add	x2, sp, #0
	bl	LSYM(ed_mul)
	add	x0, sp, #160
	add	x1, sp, #160
	add	x2, sp, #32
	bl	LSYM(ed_mul)

	/* t = pow2523(t) */
	add	x0, sp, #160
	add	x1, sp, #160
	bl	LSYM(ed_pow2523)

	/* x = t * num * den^3 */
	add	x0, sp, #160
	add	x1, sp, #160
	add	x2, sp, #0
	bl	LSYM(ed_mul)
	add	x0, sp, #160
	add	x1, sp, #160
	add	x2, sp, #32
	bl	LSYM(ed_mul)
	add	x0, sp, #160
	add	x1, sp, #160
	add	x2, sp, #64
	bl	LSYM(ed_mul)
	ldp	x3, x4, [sp, #160]
	ldp	x5, x6, [sp, #176]
	stp	x3, x4, [x26, #0]
	stp	x5, x6, [x26, #16]

	/* chk = x^2 * den; if chk != num, x *= sqrt(-1) */
	add	x0, sp, #192
	mov	x1, x26
	bl	LSYM(ed_sqr)
	add	x0, sp, #192
	add	x1, sp, #192
	add	x2, sp, #32
	bl	LSYM(ed_mul)
	add	x0, sp, #192
	add	x1, sp, #0
	bl	LSYM(ed_neq)
	cbz	w0, LSYM(unp_check2)

	mov	x0, x26
	mov	x1, x26
	LOAD_ADDR x2, LSYM(ed_const_sqrt_m1)
	bl	LSYM(ed_mul)

	add	x0, sp, #192
	mov	x1, x26
	bl	LSYM(ed_sqr)
	add	x0, sp, #192
	add	x1, sp, #192
	add	x2, sp, #32
	bl	LSYM(ed_mul)
	add	x0, sp, #192
	add	x1, sp, #0
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(unp_fail)

LSYM(unp_check2):
	/* Canonicalize x into sp+192 to inspect parity bit and reject -0 (RFC 8032 section 5.1.3 step 4). */
	add	x0, sp, #192
	mov	x1, x26
	bl	LSYM(ed_canon)
	cbz	w27, LSYM(unp_sign_ok)
	ldp	x3, x4, [sp, #192]
	ldp	x5, x6, [sp, #208]
	orr	x3, x3, x4
	orr	x5, x5, x6
	orr	x3, x3, x5
	cbnz	x3, LSYM(unp_sign_ok)
	/* Match portable pt_unpackneg: reject non-canonical R (w28 == 0) when x == 0 && sign == 1.
	 * Rejecting pub (w28 != 0) as well would diverge from portable C on pub = (0, 1) with sign=1. */
	cbz	w28, LSYM(unp_fail)
LSYM(unp_sign_ok):
	ldrb	w3, [sp, #192]
	and	w3, w3, #1		/* x parity */
	/* If neg==0 (+R), negate if parity != sign.
	 * If neg!=0 (-A), negate if parity == sign. */
	eor	w4, w3, w27		/* 0 if parity == sign, 1 if != */
	cbz	w28, LSYM(unp_pos_check)
	cbnz	w4, LSYM(unp_done_sign)
	b	LSYM(unp_do_neg)
LSYM(unp_pos_check):
	cbz	w4, LSYM(unp_done_sign)
LSYM(unp_do_neg):
	mov	x0, x26
	mov	x1, x26
	bl	LSYM(ed_neg)
LSYM(unp_done_sign):
	/* r->t = r->x * r->y */
	add	x0, x26, #96
	mov	x1, x26
	add	x2, x26, #32
	bl	LSYM(ed_mul)

	mov	w0, #0
	b	LSYM(unp_ret)
LSYM(unp_fail):
	mov	w0, #-1
LSYM(unp_ret):
	add	sp, sp, #256
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* Double extended point p in-place (4M + 4S). x0 = p. Uses 288B stack scratch. */
.p2align 4
LSYM(ed_pt_dbl):
	stp	x29, x30, [sp, #-32]!
	str	x26, [sp, #16]
	sub	sp, sp, #288
	mov	x26, x0

	/* a=0, b=32, c=64, d=96, e=128, f=160, g=192, h=224, t=256 */
	add	x0, sp, #0
	mov	x1, x26
	bl	LSYM(ed_sqr)		/* a = x^2 */
	add	x0, sp, #32
	add	x1, x26, #32
	bl	LSYM(ed_sqr)		/* b = y^2 */
	add	x0, sp, #64
	add	x1, x26, #64
	bl	LSYM(ed_sqr)		/* c = z^2 */
	add	x0, sp, #64
	add	x1, sp, #64
	add	x2, sp, #64
	bl	LSYM(ed_add)		/* c = 2*z^2 */
	add	x0, sp, #96
	add	x1, sp, #0
	bl	LSYM(ed_neg)		/* d = -a */
	add	x0, sp, #256
	mov	x1, x26
	add	x2, x26, #32
	bl	LSYM(ed_add)		/* t = x + y */
	add	x0, sp, #128
	add	x1, sp, #256
	bl	LSYM(ed_sqr)		/* e = (x+y)^2 */
	add	x0, sp, #128
	add	x1, sp, #128
	add	x2, sp, #0
	bl	LSYM(ed_sub)		/* e -= a */
	add	x0, sp, #128
	add	x1, sp, #128
	add	x2, sp, #32
	bl	LSYM(ed_sub)		/* e -= b */
	add	x0, sp, #192
	add	x1, sp, #96
	add	x2, sp, #32
	bl	LSYM(ed_add)		/* g = d + b */
	add	x0, sp, #160
	add	x1, sp, #192
	add	x2, sp, #64
	bl	LSYM(ed_sub)		/* f = g - c */
	add	x0, sp, #224
	add	x1, sp, #96
	add	x2, sp, #32
	bl	LSYM(ed_sub)		/* h = d - b */

	mov	x0, x26
	add	x1, sp, #128
	add	x2, sp, #160
	bl	LSYM(ed_mul)		/* x = e*f */
	add	x0, x26, #32
	add	x1, sp, #192
	add	x2, sp, #224
	bl	LSYM(ed_mul)		/* y = g*h */
	add	x0, x26, #96
	add	x1, sp, #128
	add	x2, sp, #224
	bl	LSYM(ed_mul)		/* t = e*h */
	add	x0, x26, #64
	add	x1, sp, #160
	add	x2, sp, #192
	bl	LSYM(ed_mul)		/* z = f*g */

	add	sp, sp, #288
	ldr	x26, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

/* Extended + extended addition: r(x0) = p(x1) + q(x2). Uses 320B scratch. */
.p2align 4
LSYM(ed_pt_add_ext):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #320
	mov	x26, x0
	mov	x27, x1
	mov	x28, x2

	/* a=0, b=32, c=64, d=96, e=128, f=160, g=192, h=224, t1=256, t2=288 */
	add	x0, sp, #256
	add	x1, x27, #32
	mov	x2, x27
	bl	LSYM(ed_sub)		/* t1 = py - px */
	add	x0, sp, #288
	add	x1, x28, #32
	mov	x2, x28
	bl	LSYM(ed_sub)		/* t2 = qy - qx */
	add	x0, sp, #0
	add	x1, sp, #256
	add	x2, sp, #288
	bl	LSYM(ed_mul)		/* a = t1*t2 */

	add	x0, sp, #256
	add	x1, x27, #32
	mov	x2, x27
	bl	LSYM(ed_add)		/* t1 = py + px */
	add	x0, sp, #288
	add	x1, x28, #32
	mov	x2, x28
	bl	LSYM(ed_add)		/* t2 = qy + qx */
	add	x0, sp, #32
	add	x1, sp, #256
	add	x2, sp, #288
	bl	LSYM(ed_mul)		/* b = t1*t2 */

	add	x0, sp, #256
	add	x1, x27, #96
	add	x2, x28, #96
	bl	LSYM(ed_mul)		/* t1 = pt*qt */
	add	x0, sp, #64
	add	x1, sp, #256
	LOAD_ADDR x2, LSYM(ed_const_d2)
	bl	LSYM(ed_mul)		/* c = t1*d2 */

	add	x0, sp, #96
	add	x1, x27, #64
	add	x2, x28, #64
	bl	LSYM(ed_mul)		/* d = pz*qz */
	add	x0, sp, #96
	add	x1, sp, #96
	add	x2, sp, #96
	bl	LSYM(ed_add)		/* d = 2*d */

	add	x0, sp, #128
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_sub)		/* e = b - a */
	add	x0, sp, #160
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_sub)		/* f = d - c */
	add	x0, sp, #192
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_add)		/* g = d + c */
	add	x0, sp, #224
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_add)		/* h = b + a */

	mov	x0, x26
	add	x1, sp, #128
	add	x2, sp, #160
	bl	LSYM(ed_mul)
	add	x0, x26, #32
	add	x1, sp, #192
	add	x2, sp, #224
	bl	LSYM(ed_mul)
	add	x0, x26, #64
	add	x1, sp, #160
	add	x2, sp, #192
	bl	LSYM(ed_mul)
	add	x0, x26, #96
	add	x1, sp, #128
	add	x2, sp, #224
	bl	LSYM(ed_mul)

	add	sp, sp, #320
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* Convert extended p(x1) -> cached c(x0). */
.p2align 4
LSYM(ed_to_cached):
	stp	x29, x30, [sp, #-32]!
	stp	x26, x27, [sp, #16]
	mov	x26, x0
	mov	x27, x1
	mov	x0, x26
	add	x1, x27, #32
	mov	x2, x27
	bl	LSYM(ed_add)		/* ypx */
	add	x0, x26, #32
	add	x1, x27, #32
	mov	x2, x27
	bl	LSYM(ed_sub)		/* ymx */
	add	x0, x26, #64
	add	x1, x27, #64
	add	x2, x27, #64
	bl	LSYM(ed_add)		/* z2 */
	add	x0, x26, #96
	add	x1, x27, #96
	LOAD_ADDR x2, LSYM(ed_const_d2)
	bl	LSYM(ed_mul)		/* d2t */
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

/* Mixed addition/sub with affine duif: p(x0) +/- q(x1), neg=w2 (7M). */
.p2align 4
LSYM(ed_madd_duif):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #320
	mov	x26, x0
	mov	x27, x1
	mov	w28, w2

	add	x0, sp, #256
	add	x1, x26, #32
	mov	x2, x26
	bl	LSYM(ed_sub)		/* t1 = py - px */
	add	x0, sp, #288
	add	x1, x26, #32
	mov	x2, x26
	bl	LSYM(ed_add)		/* t2 = py + px */

	cbnz	w28, LSYM(md_neg)
	add	x0, sp, #0
	add	x1, sp, #256
	add	x2, x27, #32
	bl	LSYM(ed_mul)		/* a = t1 * q.ymx */
	add	x0, sp, #32
	add	x1, sp, #288
	mov	x2, x27
	bl	LSYM(ed_mul)		/* b = t2 * q.ypx */
	add	x0, sp, #64
	add	x1, x26, #96
	add	x2, x27, #64
	bl	LSYM(ed_mul)		/* c = pt * q.d2xy */
	b	LSYM(md_fin)
LSYM(md_neg):
	add	x0, sp, #0
	add	x1, sp, #256
	mov	x2, x27
	bl	LSYM(ed_mul)		/* a = t1 * q.ypx */
	add	x0, sp, #32
	add	x1, sp, #288
	add	x2, x27, #32
	bl	LSYM(ed_mul)		/* b = t2 * q.ymx */
	add	x0, sp, #64
	add	x1, x26, #96
	add	x2, x27, #64
	bl	LSYM(ed_mul)		/* c = pt * q.d2xy */
	add	x0, sp, #64
	add	x1, sp, #64
	bl	LSYM(ed_neg)		/* c = -c */
LSYM(md_fin):
	add	x0, sp, #96
	add	x1, x26, #64
	add	x2, x26, #64
	bl	LSYM(ed_add)		/* d = 2*pz */
	add	x0, sp, #128
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_sub)		/* e = b - a */
	add	x0, sp, #160
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_sub)		/* f = d - c */
	add	x0, sp, #192
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_add)		/* g = d + c */
	add	x0, sp, #224
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_add)		/* h = b + a */

	mov	x0, x26
	add	x1, sp, #128
	add	x2, sp, #160
	bl	LSYM(ed_mul)
	add	x0, x26, #32
	add	x1, sp, #192
	add	x2, sp, #224
	bl	LSYM(ed_mul)
	add	x0, x26, #64
	add	x1, sp, #160
	add	x2, sp, #192
	bl	LSYM(ed_mul)
	add	x0, x26, #96
	add	x1, sp, #128
	add	x2, sp, #224
	bl	LSYM(ed_mul)

	add	sp, sp, #320
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* Addition/sub with cached point: p(x0) +/- q(x1), neg=w2 (8M). */
.p2align 4
LSYM(ed_add_cached):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #320
	mov	x26, x0
	mov	x27, x1
	mov	w28, w2

	add	x0, sp, #256
	add	x1, x26, #32
	mov	x2, x26
	bl	LSYM(ed_sub)		/* t1 = py - px */
	add	x0, sp, #288
	add	x1, x26, #32
	mov	x2, x26
	bl	LSYM(ed_add)		/* t2 = py + px */

	cbnz	w28, LSYM(ac_neg)
	add	x0, sp, #0
	add	x1, sp, #256
	add	x2, x27, #32
	bl	LSYM(ed_mul)		/* a = t1 * q.ymx */
	add	x0, sp, #32
	add	x1, sp, #288
	mov	x2, x27
	bl	LSYM(ed_mul)		/* b = t2 * q.ypx */
	add	x0, sp, #64
	add	x1, x26, #96
	add	x2, x27, #96
	bl	LSYM(ed_mul)		/* c = pt * q.d2t */
	b	LSYM(ac_fin)
LSYM(ac_neg):
	add	x0, sp, #0
	add	x1, sp, #256
	mov	x2, x27
	bl	LSYM(ed_mul)		/* a = t1 * q.ypx */
	add	x0, sp, #32
	add	x1, sp, #288
	add	x2, x27, #32
	bl	LSYM(ed_mul)		/* b = t2 * q.ymx */
	add	x0, sp, #64
	add	x1, x26, #96
	add	x2, x27, #96
	bl	LSYM(ed_mul)		/* c = pt * q.d2t */
	add	x0, sp, #64
	add	x1, sp, #64
	bl	LSYM(ed_neg)		/* c = -c */
LSYM(ac_fin):
	add	x0, sp, #96
	add	x1, x26, #64
	add	x2, x27, #64
	bl	LSYM(ed_mul)		/* d = pz * q.z2 */
	add	x0, sp, #128
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_sub)		/* e = b - a */
	add	x0, sp, #160
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_sub)		/* f = d - c */
	add	x0, sp, #192
	add	x1, sp, #96
	add	x2, sp, #64
	bl	LSYM(ed_add)		/* g = d + c */
	add	x0, sp, #224
	add	x1, sp, #32
	add	x2, sp, #0
	bl	LSYM(ed_add)		/* h = b + a */

	mov	x0, x26
	add	x1, sp, #128
	add	x2, sp, #160
	bl	LSYM(ed_mul)
	add	x0, x26, #32
	add	x1, sp, #192
	add	x2, sp, #224
	bl	LSYM(ed_mul)
	add	x0, x26, #64
	add	x1, sp, #160
	add	x2, sp, #192
	bl	LSYM(ed_mul)
	add	x0, x26, #96
	add	x1, sp, #128
	add	x2, sp, #224
	bl	LSYM(ed_mul)

	add	sp, sp, #320
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/*
 * int hw_ed25519_verify_core_arm64(const uint8_t sig[64], const uint8_t pub[32],
 *                                  const int8_t ws[257], const int8_t wh[257], int top);
 *
 *   x0 = sig, x1 = pub, x2 = ws, x3 = wh, w4 = top
 *   Returns 0 if valid, -1 if invalid.
 */
FUNC_START SYM(hw_ed25519_verify_core_arm64), 4
	stp	x29, x30, [sp, #-96]!
	mov	x29, sp
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]

	/* Stack layout (16B aligned):
	 *   0..127:    neg_a (pt4_ext, 128B)
	 *   128..255:  r_ref (pt4_ext, 128B)
	 *   256..383:  acc   (pt4_ext, 128B)
	 *   384..511:  a2    (pt4_ext, 128B)
	 *   512..639:  cur   (pt4_ext, 128B)
	 *   640..1663: a_odds[8] (8 * 128 = 1024B)
	 *   1664..1727: saved args (sig, pub, ws, wh, top, pad)
	 *   1728..1791: final projective check scratch (2 * 32B)
	 * Total = 1792B (divisible by 16).
	 */
	sub	sp, sp, #1792
	add	x9, sp, #1664
	stp	x0, x1, [x9, #0]
	stp	x2, x3, [x9, #16]
	str	w4, [x9, #32]
	mov	x20, #38

	/* 1. Unpack -A from pub (x1). */
	mov	x0, sp			/* neg_a */
	mov	w2, #1			/* negate */
	bl	LSYM(ed_unpack_pt)
	cbnz	w0, LSYM(v_fail)

	/* 2. Unpack +R from sig (x0). */
	add	x0, sp, #128		/* r_ref */
	ldr	x1, [sp, #1664]		/* sig */
	mov	w2, #0			/* +R */
	bl	LSYM(ed_unpack_pt)
	cbnz	w0, LSYM(v_fail)

	/* 3. Precompute a_odds[0..7] = (1, 3, 5, ..., 15) * (-A) in cached form. */
	/* cur = neg_a, a2 = 2 * neg_a */
	mov	x1, sp
	add	x2, sp, #512		/* cur */
	add	x3, sp, #384		/* a2 */
	mov	x4, #8
LSYM(v_copy_a):
	ldp	x5, x6, [x1], #16
	stp	x5, x6, [x2], #16
	stp	x5, x6, [x3], #16
	subs	x4, x4, #1
	b.ne	LSYM(v_copy_a)

	add	x0, sp, #384		/* a2 */
	bl	LSYM(ed_pt_dbl)

	add	x0, sp, #640		/* a_odds[0] */
	add	x1, sp, #512		/* cur */
	bl	LSYM(ed_to_cached)

	mov	x28, #1
LSYM(v_precomp_loop):
	/* ed_pt_add_ext writes x0 while reading x1/x2, so write into neg_a (dead after copy) then copy to cur. */
	mov	x0, sp			/* temp = cur + a2 */
	add	x1, sp, #512
	add	x2, sp, #384
	bl	LSYM(ed_pt_add_ext)

	mov	x1, sp
	add	x2, sp, #512
	mov	x4, #8
LSYM(v_copy_cur):
	ldp	x5, x6, [x1], #16
	stp	x5, x6, [x2], #16
	subs	x4, x4, #1
	b.ne	LSYM(v_copy_cur)

	add	x0, sp, #640
	add	x0, x0, x28, lsl #7	/* &a_odds[k] */
	add	x1, sp, #512
	bl	LSYM(ed_to_cached)

	add	x28, x28, #1
	cmp	x28, #8
	b.lo	LSYM(v_precomp_loop)

	/* 4. Initialize accumulator acc = identity (0, 1, 1, 0). */
	add	x0, sp, #256
	mov	x1, x0
	mov	x4, #8
LSYM(v_zero_acc):
	stp	xzr, xzr, [x1], #16
	subs	x4, x4, #1
	b.ne	LSYM(v_zero_acc)
	mov	x2, #1
	str	x2, [x0, #32]		/* y = 1 */
	str	x2, [x0, #64]		/* z = 1 */

	/* 5. Joint wNAF-5 loop from i = top down to 0. */
	ldr	w28, [sp, #1696]	/* top */
	cmp	w28, #0
	b.lt	LSYM(v_check)

	mov	w27, w28		/* i = top */
LSYM(v_loop):
	cmp	w27, w28
	b.eq	LSYM(v_skip_dbl)
	add	x0, sp, #256
	bl	LSYM(ed_pt_dbl)
LSYM(v_skip_dbl):
	/* ws[i] */
	ldr	x1, [sp, #1680]
	sxtw	x2, w27
	ldrsb	w3, [x1, x2]
	cbz	w3, LSYM(v_do_h)
	cmp	w3, #0
	cset	w2, lt			/* neg = (d < 0) */
	cneg	w3, w3, lt		/* abs(d) */
	sub	w3, w3, #1
	lsr	w3, w3, #1		/* idx in [0..7] */
	mov	w4, #96
	umull	x3, w3, w4		/* idx * 96 */
	LOAD_ADDR x1, LSYM(ed_b_odds)
	add	x1, x1, x3
	add	x0, sp, #256
	bl	LSYM(ed_madd_duif)

LSYM(v_do_h):
	/* wh[i] */
	ldr	x1, [sp, #1688]
	sxtw	x2, w27
	ldrsb	w3, [x1, x2]
	cbz	w3, LSYM(v_next)
	cmp	w3, #0
	cset	w2, lt
	cneg	w3, w3, lt
	sub	w3, w3, #1
	lsr	w3, w3, #1		/* idx in [0..7] */
	add	x1, sp, #640
	add	x1, x1, x3, lsl #7	/* &a_odds[idx] */
	add	x0, sp, #256
	bl	LSYM(ed_add_cached)

LSYM(v_next):
	subs	w27, w27, #1
	b.ge	LSYM(v_loop)

LSYM(v_check):
	/* 6. Zero-inversion projective equality check:
	 *    acc.x == r_ref.x * acc.z  AND  acc.y == r_ref.y * acc.z  (mod p) */
	add	x0, sp, #1728		/* t = r_ref.x * acc.z */
	add	x1, sp, #128		/* r_ref.x */
	add	x2, sp, #320		/* acc.z */
	bl	LSYM(ed_mul)
	add	x0, sp, #256		/* acc.x */
	add	x1, sp, #1728
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(v_fail)

	add	x0, sp, #1728		/* t = r_ref.y * acc.z */
	add	x1, sp, #160		/* r_ref.y */
	add	x2, sp, #320		/* acc.z */
	bl	LSYM(ed_mul)
	add	x0, sp, #288		/* acc.y */
	add	x1, sp, #1728
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(v_fail)

	mov	w0, #0
	b	LSYM(v_ret)

LSYM(v_fail):
	mov	w0, #-1
LSYM(v_ret):
	add	sp, sp, #1792
	ldp	x27, x28, [sp, #80]
	ldp	x25, x26, [sp, #64]
	ldp	x23, x24, [sp, #48]
	ldp	x21, x22, [sp, #32]
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #96
	ret
FUNC_END SYM(hw_ed25519_verify_core_arm64)

RODATA_SECTION
	.p2align 4
LSYM(ed_const_d):
	.quad 0x75eb4dca135978a3, 0x00700a4d4141d8ab, 0x8cc740797779e898, 0x52036cee2b6ffe73
LSYM(ed_const_d2):
	.quad 0xebd69b9426b2f159, 0x00e0149a8283b156, 0x198e80f2eef3d130, 0x2406d9dc56dffce7
LSYM(ed_const_sqrt_m1):
	.quad 0xc4ee1b274a0ea0b0, 0x2f431806ad2fe478, 0x2b4d00993dfbd7a7, 0x2b8324804fc1df0b

	.p2align 4
LSYM(ed_b_odds):
	/* 1*B: ypx, ymx, d2xy */
	.quad 0x2fbc93c6f58c3b85, 0xcf932dc6fb8c0e19, 0x270b4898643d42c2, 0x07cf9d3a33d4ba65
	.quad 0x9d103905d740913e, 0xfd399f05d140beb3, 0xa5c18434688f8a09, 0x44fd2f9298f81267
	.quad 0xabc91205877aaa68, 0x26d9e823ccaac49e, 0x5a1b7dcbdd43598c, 0x6f117b689f0c65a8
	/* 3*B */
	.quad 0xaf25b0a84cee9730, 0x025a8430e8864b8a, 0xc11b50029f016732, 0x7a164e1b9a80f8f4
	.quad 0x56611fe8a4fcd265, 0x3bd353fde5c1ba7d, 0x8131f31a214bd6bd, 0x2ab91587555bda62
	.quad 0x14ae933f0dd0d889, 0x589423221c35da62, 0xd170e5458cf2db4c, 0x5a2826af12b9b4c6
	/* 5*B */
	.quad 0xa212bc4408a5bb33, 0x8d5048c3c75eed02, 0xdd1beb0c5abfec44, 0x2945ccf146e206eb
	.quad 0x7f9182c3a447d6ba, 0xd50014d14b2729b7, 0xe33cf11cb864a087, 0x154a7e73eb1b55f3
	.quad 0xbcbbdbf1812a8285, 0x270e0807d0bdd1fc, 0xb41b670b1bbda72d, 0x43aabe696b3bb69a
	/* 7*B */
	.quad 0x6b1a5cd0944ea3bf, 0x7470353ab39dc0d2, 0x71b2528228542e49, 0x461bea69283c927e
	.quad 0xba6f2c9aaa3221b1, 0x6ca021533bba23a7, 0x9dea764f92192c3a, 0x1d6edd5d2e5317e0
	.quad 0xf1836dc801b8b3a2, 0xb3035f47053ea49a, 0x529c41ba5877adf3, 0x7a9fbb1c6a0f90a7
	/* 9*B */
	.quad 0x9b2e678aa6a8632f, 0xa6509e6f51bc46c5, 0xceb233c9c686f5b5, 0x34b9ed338add7f59
	.quad 0xf36e217e039d8064, 0x98a081b6f520419b, 0x96cbc608e75eb044, 0x49c05a51fadc9c8f
	.quad 0x06b4e8bf9045af1b, 0xe2ff83e8a719d22f, 0xaaf6fc2993d4cf16, 0x73c172021b008b06
	/* 11*B */
	.quad 0x2fbf00848a802ade, 0xe5d9fecf02302e27, 0x113e847117703406, 0x4275aae2546d8faf
	.quad 0x315f5b0249864348, 0x3ed6b36977088381, 0xa3a075556a8deb95, 0x18ab598029d5c77f
	.quad 0xd82b2cc5fd6089e9, 0x031eb4a13282e4a4, 0x44311199b51a8622, 0x3dc65522b53df948
	/* 13*B */
	.quad 0xbf70c222a2007f6d, 0xbf84b39ab5bcdedb, 0x537a0e12fb07ba07, 0x234fd7eec346f241
	.quad 0x506f013b327fbf93, 0xaefcebc99b776f6b, 0x9d12b232aaad5968, 0x0267882d176024a7
	.quad 0x5360a119732ea378, 0x2437e6b1df8dd471, 0xa2ef37f891a7e533, 0x497ba6fdaa097863
	/* 15*B */
	.quad 0x24cecc0313cfeaa0, 0x8648c28d189c246d, 0x2dbdbdfac1f2d4d0, 0x61e22917f12de72b
	.quad 0x040bcd86468ccf0b, 0xd3829ba42a9910d6, 0x7508300807b25192, 0x43b5cd4218d05ebf
	.quad 0x5d9a762f9bd0b516, 0xeb38af4e373fdeee, 0x032e5a7d93d64270, 0x511d61210ae4d842

GNU_STACK_NOTE

#endif
