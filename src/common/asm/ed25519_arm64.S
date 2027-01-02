/*
 * src/common/asm/ed25519_arm64.S - AArch64 Ed25519 (RFC 8032) verification kernels.
 *
 * Uses baseline ARMv8-A 64x64->128 multiply instructions (mul, umulh, adds, adcs, csel)
 * in 4x64-bit redundant radix-2^64 representation mod 2^256 - 38 (= 2p).
 *
 * Optimizations:
 *   - Grouped mul/umulh scheduling + ldp loads in 4x4 mul, 10-mul sqr, and reduce-38.
 *   - Zero bl/ret inside hot point arithmetic (inlined add/sub/mul/sqr/dbl/madd/add_cached).
 *   - Lazy-T projective p2<->p3 ladder (dbl_p2 3M+4S, madd_duif_p2 6M, add_cached_p2 7M)
 *     with negation-free Edwards doubling (H=A+B, E=H-(X+Y)^2, G=A-B, F=C+G).
 *   - Branchless csel negation on signed wNAF additions (eliminates 50% mispredicts).
 *   - wNAF-8 fixed-base B table (64 duif points = 6 KiB) + wNAF-5 dynamic -A table
 *     precomputed with cached 2*(-A).
 *   - 2-way interleaved ed_pow2523_x2 + uv3 formula for parallel unpacking of -A and +R.
 *   - Zero final field inversion (projective check acc.x == x_R*acc.z && acc.y == y_R*acc.z).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Zero x18/w18 usage (reserved on Darwin). Stack stays 16-byte aligned at all times.
 *
 * C declaration:
 *   int hw_ed25519_verify_core_arm64(const uint8_t sig[64], const uint8_t pub[32],
 *                                    const int8_t ws[257], const int8_t wh[257], int top);
 */
#if defined(__aarch64__) && !defined(HW_ECC_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* Fold 512-bit accumulator (r0..r3 = low, r4..r7 = high) mod 2^256 - 38 into r0..r3.
 * c38 must hold 38. Clobbers r4..r7, t0..t3. */
.macro ED_REDUCE_38 r0, r1, r2, r3, r4, r5, r6, r7, t0, t1, t2, t3, c38
	mul	\t0, \r4, \c38
	mul	\t1, \r5, \c38
	mul	\t2, \r6, \c38
	mul	\t3, \r7, \c38
	umulh	\r4, \r4, \c38
	umulh	\r5, \r5, \c38
	umulh	\r6, \r6, \c38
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

/* 4x4 multiply mod 2^256 - 38 with grouped mul/umulh + ldp loads.
 * Inputs: x3..x6 = a[0..3] (PRESERVED), bptr = base reg for b[0..3] (not x3..x17,x19,x21..x25), c38 = 38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x25. */
.macro ED_MUL_AB_REGS bptr, c38
	ldp	x15, x25, [\bptr, #0]
	/* j = 0 */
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

	/* j = 1 */
	mul	x16, x3, x25
	mul	x17, x4, x25
	mul	x24, x5, x25
	mul	x12, x6, x25
	umulh	x19, x3, x25
	umulh	x21, x4, x25
	umulh	x22, x5, x25
	umulh	x23, x6, x25
	ldp	x15, x25, [\bptr, #16]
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

	/* j = 3 */
	mul	x16, x3, x25
	mul	x17, x4, x25
	mul	x24, x5, x25
	mul	x14, x6, x25
	umulh	x19, x3, x25
	umulh	x21, x4, x25
	umulh	x22, x5, x25
	umulh	x23, x6, x25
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

/* Symmetric 10-mul squaring mod 2^256 - 38 with grouped mul/umulh.
 * Inputs: x3..x6 = a[0..3] (PRESERVED), c38 = 38.
 * Output: x7..x10. Clobbers x11..x17, x19, x21..x23. */
.macro ED_SQR_REGS c38
	mul	x8, x3, x4
	mul	x9, x3, x5
	mul	x10, x3, x6
	mul	x14, x4, x5
	mul	x23, x4, x6
	mul	x12, x5, x6
	umulh	x19, x3, x4
	umulh	x21, x3, x5
	umulh	x22, x3, x6
	umulh	x16, x4, x5
	umulh	x17, x4, x6
	umulh	x15, x5, x6

	adds	x9, x9, x19
	adcs	x10, x10, x21
	adc	x11, x22, xzr

	adds	x10, x10, x14
	adcs	x11, x11, x23
	adcs	x12, x12, x17
	adc	x13, x15, xzr

	adds	x11, x11, x16
	adcs	x12, x12, xzr
	adc	x13, x13, xzr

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

	ED_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, \c38
.endm

/* Inline Edwards point doubling on p = x26, using 224B scratch at \scr (sp).
 * Formula (no neg, a=-1):
 *   A=X^2, B=Y^2, C=2*Z^2, H=A+B, G=A-B, E=H-(X+Y)^2, F=C+G
 *   X3=E*F, Y3=G*H, Z3=G*F, (if do_t: T3=E*H)
 * Preserves x20, x26, x27, x28. Avoids STLF round-trip on (X+Y)^2 and C. */
.macro ED_PT_DBL_INLINE do_t, p, scr
	/* A = X^2 -> scr+0 */
	ldp	x3, x4, [\p, #0]
	ldp	x5, x6, [\p, #16]
	ED_SQR_REGS x20
	stp	x7, x8, [\scr, #0]
	stp	x9, x10, [\scr, #16]

	/* B = Y^2 -> scr+32 */
	ldp	x3, x4, [\p, #32]
	ldp	x5, x6, [\p, #48]
	ED_SQR_REGS x20
	stp	x7, x8, [\scr, #32]
	stp	x9, x10, [\scr, #48]

	/* C = 2*Z^2 -> scr+96 */
	ldp	x3, x4, [\p, #64]
	ldp	x5, x6, [\p, #80]
	ED_SQR_REGS x20
	ED_ADD_RR x7, x8, x9, x10, x7, x8, x9, x10, x7, x8, x9, x10, x20, x11
	stp	x7, x8, [\scr, #96]
	stp	x9, x10, [\scr, #112]

	/* (X+Y)^2 kept live in x7..x10! */
	ldp	x3, x4, [\p, #0]
	ldp	x5, x6, [\p, #16]
	ldp	x7, x8, [\p, #32]
	ldp	x9, x10, [\p, #48]
	ED_ADD_RR x3, x4, x5, x6, x3, x4, x5, x6, x7, x8, x9, x10, x20, x11
	ED_SQR_REGS x20

	/* H = A + B -> scr+128, G = A - B -> scr+160, E = H - (X+Y)^2 -> scr+192, F = C + G -> scr+224 */
	ldp	x3, x4, [\scr, #0]
	ldp	x5, x6, [\scr, #16]
	ldp	x11, x12, [\scr, #32]
	ldp	x13, x14, [\scr, #48]
	ED_ADD_RR x15, x16, x17, x19, x3, x4, x5, x6, x11, x12, x13, x14, x20, x21
	stp	x15, x16, [\scr, #128]
	stp	x17, x19, [\scr, #144]

	ED_SUB_RR x21, x22, x23, x24, x3, x4, x5, x6, x11, x12, x13, x14, x20, x25
	stp	x21, x22, [\scr, #160]
	stp	x23, x24, [\scr, #176]

	ED_SUB_RR x15, x16, x17, x19, x15, x16, x17, x19, x7, x8, x9, x10, x20, x25
	stp	x15, x16, [\scr, #192]
	stp	x17, x19, [\scr, #208]

	ldp	x7, x8, [\scr, #96]
	ldp	x9, x10, [\scr, #112]
	ED_ADD_RR x7, x8, x9, x10, x7, x8, x9, x10, x21, x22, x23, x24, x20, x25
	stp	x7, x8, [\scr, #224]
	stp	x9, x10, [\scr, #240]

	/* X3 = E*F, (T3 = E*H) with E pinned in x3..x6 */
	ldp	x3, x4, [\scr, #192]
	ldp	x5, x6, [\scr, #208]
	add	x2, \scr, #224
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #0]
	stp	x9, x10, [\p, #16]
.if \do_t
	add	x2, \scr, #128
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #96]
	stp	x9, x10, [\p, #112]
.endif

	/* Z3 = G*F, Y3 = G*H with G pinned in x3..x6 */
	ldp	x3, x4, [\scr, #160]
	ldp	x5, x6, [\scr, #176]
	add	x2, \scr, #224
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #64]
	stp	x9, x10, [\p, #80]
	add	x2, \scr, #128
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #32]
	stp	x9, x10, [\p, #48]
.endm

/* Common finish for madd_duif and add_cached:
 * Expects scr+0=a, scr+32=b, scr+64=c, and d ALREADY in x7..x10! Writes out to \p.
 * Uses scr+128..255 (e, f, g, h). */
.macro ED_ADD_FINISH do_t, p, scr
	/* f = d - c -> scr+192, g = d + c -> scr+224 (d already in x7..x10!) */
	ldp	x3, x4, [\scr, #64]		/* c */
	ldp	x5, x6, [\scr, #80]
	ED_SUB_RR x11, x12, x13, x14, x7, x8, x9, x10, x3, x4, x5, x6, x20, x15
	stp	x11, x12, [\scr, #192]		/* f = d - c */
	stp	x13, x14, [\scr, #208]
	ED_ADD_RR x11, x12, x13, x14, x7, x8, x9, x10, x3, x4, x5, x6, x20, x15
	stp	x11, x12, [\scr, #224]		/* g = d + c */
	stp	x13, x14, [\scr, #240]

	/* e = b - a -> scr+128, h = b + a -> scr+160 */
	ldp	x3, x4, [\scr, #0]		/* a */
	ldp	x5, x6, [\scr, #16]
	ldp	x7, x8, [\scr, #32]		/* b */
	ldp	x9, x10, [\scr, #48]
	ED_SUB_RR x11, x12, x13, x14, x7, x8, x9, x10, x3, x4, x5, x6, x20, x15
	stp	x11, x12, [\scr, #128]		/* e = b - a */
	stp	x13, x14, [\scr, #144]
	ED_ADD_RR x11, x12, x13, x14, x7, x8, x9, x10, x3, x4, x5, x6, x20, x15
	stp	x11, x12, [\scr, #160]		/* h = b + a */
	stp	x13, x14, [\scr, #176]

	/* X = e*f, (T = e*h) with e in x3..x6 */
	ldp	x3, x4, [\scr, #128]
	ldp	x5, x6, [\scr, #144]
	add	x2, \scr, #192
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #0]
	stp	x9, x10, [\p, #16]
.if \do_t
	add	x2, \scr, #160
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #96]
	stp	x9, x10, [\p, #112]
.endif

	/* Z = g*f, Y = g*h with g in x3..x6 */
	ldp	x3, x4, [\scr, #224]
	ldp	x5, x6, [\scr, #240]
	add	x2, \scr, #192
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #64]
	stp	x9, x10, [\p, #80]
	add	x2, \scr, #160
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\p, #32]
	stp	x9, x10, [\p, #48]
.endm

/* Inline mixed duif add/sub (branchless neg): p(x26) +/- q(x1), neg=w0.
 * Uses 256B scratch at \scr (sp). Preserves x20, x26, x27, x28. */
.macro ED_MADD_DUIF_INLINE do_t, p, q, negw, scr
	/* a = (py - px) * (neg ? q.ypx : q.ymx) */
	ldp	x3, x4, [\p, #32]
	ldp	x5, x6, [\p, #48]
	ldp	x7, x8, [\p, #0]
	ldp	x9, x10, [\p, #16]
	ED_SUB_RR x11, x12, x13, x14, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	ED_ADD_RR x3, x4, x5, x6, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	stp	x3, x4, [\scr, #256]		/* save t2 = py + px */
	stp	x5, x6, [\scr, #272]
	mov	x3, x11
	mov	x4, x12
	mov	x5, x13
	mov	x6, x14
	add	x11, \q, #32
	cmp	\negw, #0
	csel	x2, \q, x11, ne
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\scr, #0]		/* a */
	stp	x9, x10, [\scr, #16]

	/* b = (py + px) * (neg ? q.ymx : q.ypx) */
	ldp	x3, x4, [\scr, #256]
	ldp	x5, x6, [\scr, #272]
	add	x11, \q, #32
	cmp	\negw, #0
	csel	x2, x11, \q, ne
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\scr, #32]		/* b */
	stp	x9, x10, [\scr, #48]

	/* c = (neg ? -1 : 1) * pt * q.d2xy */
	ldp	x3, x4, [\p, #96]
	ldp	x5, x6, [\p, #112]
	add	x2, \q, #64
	ED_MUL_AB_REGS x2, x20
	ED_SUB_RR x11, x12, x13, x14, xzr, xzr, xzr, xzr, x7, x8, x9, x10, x20, x15
	cmp	\negw, #0
	csel	x7, x11, x7, ne
	csel	x8, x12, x8, ne
	csel	x9, x13, x9, ne
	csel	x10, x14, x10, ne
	stp	x7, x8, [\scr, #64]		/* c */
	stp	x9, x10, [\scr, #80]

	/* d = 2 * pz kept live in x7..x10 for ED_ADD_FINISH! */
	ldp	x3, x4, [\p, #64]
	ldp	x5, x6, [\p, #80]
	ED_ADD_RR x7, x8, x9, x10, x3, x4, x5, x6, x3, x4, x5, x6, x20, x15

	ED_ADD_FINISH \do_t, \p, \scr
.endm

/* Inline cached add/sub (branchless neg): r(outp) = p(inp) +/- q(x1), neg=negw.
 * Uses 288B scratch at \scr (sp). Note: outp may equal inp. */
.macro ED_ADD_CACHED_INLINE do_t, outp, inp, q, negw, scr
	/* a = (py - px) * (neg ? q.ypx : q.ymx) */
	ldp	x3, x4, [\inp, #32]
	ldp	x5, x6, [\inp, #48]
	ldp	x7, x8, [\inp, #0]
	ldp	x9, x10, [\inp, #16]
	ED_SUB_RR x11, x12, x13, x14, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	ED_ADD_RR x3, x4, x5, x6, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	stp	x3, x4, [\scr, #256]		/* t2 */
	stp	x5, x6, [\scr, #272]
	mov	x3, x11
	mov	x4, x12
	mov	x5, x13
	mov	x6, x14
	add	x11, \q, #32
	cmp	\negw, #0
	csel	x2, \q, x11, ne
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\scr, #0]		/* a */
	stp	x9, x10, [\scr, #16]

	/* b = (py + px) * (neg ? q.ymx : q.ypx) */
	ldp	x3, x4, [\scr, #256]
	ldp	x5, x6, [\scr, #272]
	add	x11, \q, #32
	cmp	\negw, #0
	csel	x2, x11, \q, ne
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [\scr, #32]		/* b */
	stp	x9, x10, [\scr, #48]

	/* c = (neg ? -1 : 1) * pt * q.d2t */
	ldp	x3, x4, [\inp, #96]
	ldp	x5, x6, [\inp, #112]
	add	x2, \q, #96
	ED_MUL_AB_REGS x2, x20
	ED_SUB_RR x11, x12, x13, x14, xzr, xzr, xzr, xzr, x7, x8, x9, x10, x20, x15
	cmp	\negw, #0
	csel	x7, x11, x7, ne
	csel	x8, x12, x8, ne
	csel	x9, x13, x9, ne
	csel	x10, x14, x10, ne
	stp	x7, x8, [\scr, #64]		/* c */
	stp	x9, x10, [\scr, #80]

	/* d = pz * q.z2 kept live in x7..x10 for ED_ADD_FINISH! */
	ldp	x3, x4, [\inp, #64]
	ldp	x5, x6, [\inp, #80]
	add	x2, \q, #64
	ED_MUL_AB_REGS x2, x20

	ED_ADD_FINISH \do_t, \outp, \scr
.endm

/* Helper field routines for unpack/precomp/final check. Expect x20 = 38. */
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

.p2align 4
LSYM(ed_neg):
	ldp	x7, x8, [x1, #0]
	ldp	x9, x10, [x1, #16]
	ED_SUB_RR x3, x4, x5, x6, xzr, xzr, xzr, xzr, x7, x8, x9, x10, x20, x11
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	ret

/* 2-way register-resident repeated squaring:
 *   out0(x0) = in0(x1)^(2^w4),  out1(x2) = in1(x3)^(2^w4)   (w4 >= 1).
 * Keeps lane A in x3..x6 and lane B in x24..x27 across the entire loop:
 * zero ldp/stp inside the loop eliminates Cortex-X2 store-forwarding stalls!
 * Expects x20 = 38. */
.p2align 4
LSYM(ed_sqn_x2):
	stp	x24, x25, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	stp	x0, x2, [sp, #32]		/* save out0, out1 */
	mov	w0, w4				/* count */

	ldp	x24, x25, [x3, #0]		/* B = in1 */
	ldp	x26, x27, [x3, #16]
	ldp	x3, x4, [x1, #0]		/* A = in0 */
	ldp	x5, x6, [x1, #16]

LSYM(sqn_x2_loop):
	/* SQR A (x3..x6 -> x3..x6, preserves x24..x27 and w0) */
	ED_SQR_REGS x20
	mov	x3, x7
	mov	x4, x8
	mov	x5, x9
	mov	x6, x10

	/* SQR B (x24..x27 -> x24..x27, preserves x3..x6 and w0) */
	mul	x8, x24, x25
	mul	x9, x24, x26
	mul	x10, x24, x27
	mul	x14, x25, x26
	mul	x23, x25, x27
	mul	x12, x26, x27
	umulh	x19, x24, x25
	umulh	x21, x24, x26
	umulh	x22, x24, x27
	umulh	x16, x25, x26
	umulh	x17, x25, x27
	umulh	x15, x26, x27
	adds	x9, x9, x19
	adcs	x10, x10, x21
	adc	x11, x22, xzr
	adds	x10, x10, x14
	adcs	x11, x11, x23
	adcs	x12, x12, x17
	adc	x13, x15, xzr
	adds	x11, x11, x16
	adcs	x12, x12, xzr
	adc	x13, x13, xzr
	adds	x8, x8, x8
	adcs	x9, x9, x9
	adcs	x10, x10, x10
	adcs	x11, x11, x11
	adcs	x12, x12, x12
	adcs	x13, x13, x13
	adc	x14, xzr, xzr
	mul	x7, x24, x24
	mul	x16, x25, x25
	mul	x17, x26, x26
	mul	x15, x27, x27
	umulh	x19, x24, x24
	umulh	x21, x25, x25
	umulh	x22, x26, x26
	umulh	x23, x27, x27
	adds	x8, x8, x19
	adcs	x9, x9, x16
	adcs	x10, x10, x21
	adcs	x11, x11, x17
	adcs	x12, x12, x22
	adcs	x13, x13, x15
	adc	x14, x14, x23
	ED_REDUCE_38 x7, x8, x9, x10, x11, x12, x13, x14, x15, x16, x17, x19, x20
	mov	x24, x7
	mov	x25, x8
	mov	x26, x9
	mov	x27, x10

	subs	w0, w0, #1
	b.ne	LSYM(sqn_x2_loop)

	ldp	x0, x2, [sp, #32]		/* restore out0, out1 */
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	stp	x24, x25, [x2, #0]
	stp	x26, x27, [x2, #16]
	ldp	x26, x27, [sp, #16]
	ldp	x24, x25, [sp], #48
	ret

/* 2-way parallel mul helper:
 *   x0=o0, x1=a0, x2=b0, x3=o1, x4=a1, x5=b1. Expects x20=38. */
.p2align 4
LSYM(ed_mul_x2):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	mov	x26, x3
	mov	x27, x4
	mov	x28, x5
	bl	LSYM(ed_mul)
	mov	x0, x26
	mov	x1, x27
	mov	x2, x28
	bl	LSYM(ed_mul)
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* 2-way interleaved pow2523:
 *   out0(x0) = z0(x1)^((p-5)/8),  out1(x2) = z1(x3)^((p-5)/8).
 * Expects x20 = 38. */
.p2align 4
LSYM(ed_pow2523_x2):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #544		/* lane0: 0..255, lane1: 256..511, saved: 512..543 */
	mov	x26, x0			/* out0 */
	mov	x27, x1			/* z0 */
	mov	x28, x2			/* out1 */
	str	x3, [sp, #512]		/* z1 (ED_MUL_AB_REGS clobbers x25) */

	/* Per-lane offsets: z2=0, z9=32, z11=64, z2_5=96, z2_10=128, z2_20=160, z2_50=192, t=224 */
	/* z2 = z^2 */
	add	x0, sp, #0
	mov	x1, x27
	add	x2, sp, #256
	ldr	x3, [sp, #512]
	mov	w4, #1
	bl	LSYM(ed_sqn_x2)
	/* t = z2^(2^2) */
	add	x0, sp, #224
	add	x1, sp, #0
	add	x2, sp, #480
	add	x3, sp, #256
	mov	w4, #2
	bl	LSYM(ed_sqn_x2)
	/* z9 = t * z */
	add	x0, sp, #32
	add	x1, sp, #224
	mov	x2, x27
	add	x3, sp, #288
	add	x4, sp, #480
	ldr	x5, [sp, #512]
	bl	LSYM(ed_mul_x2)
	/* z11 = z9 * z2 */
	add	x0, sp, #64
	add	x1, sp, #32
	add	x2, sp, #0
	add	x3, sp, #320
	add	x4, sp, #288
	add	x5, sp, #256
	bl	LSYM(ed_mul_x2)
	/* t = z11^2 */
	add	x0, sp, #224
	add	x1, sp, #64
	add	x2, sp, #480
	add	x3, sp, #320
	mov	w4, #1
	bl	LSYM(ed_sqn_x2)
	/* z2_5 = t * z9 */
	add	x0, sp, #96
	add	x1, sp, #224
	add	x2, sp, #32
	add	x3, sp, #352
	add	x4, sp, #480
	add	x5, sp, #288
	bl	LSYM(ed_mul_x2)
	/* t = z2_5^(2^5) */
	add	x0, sp, #224
	add	x1, sp, #96
	add	x2, sp, #480
	add	x3, sp, #352
	mov	w4, #5
	bl	LSYM(ed_sqn_x2)
	/* z2_10 = t * z2_5 */
	add	x0, sp, #128
	add	x1, sp, #224
	add	x2, sp, #96
	add	x3, sp, #384
	add	x4, sp, #480
	add	x5, sp, #352
	bl	LSYM(ed_mul_x2)
	/* t = z2_10^(2^10) */
	add	x0, sp, #224
	add	x1, sp, #128
	add	x2, sp, #480
	add	x3, sp, #384
	mov	w4, #10
	bl	LSYM(ed_sqn_x2)
	/* z2_20 = t * z2_10 */
	add	x0, sp, #160
	add	x1, sp, #224
	add	x2, sp, #128
	add	x3, sp, #416
	add	x4, sp, #480
	add	x5, sp, #384
	bl	LSYM(ed_mul_x2)
	/* t = z2_20^(2^20) */
	add	x0, sp, #224
	add	x1, sp, #160
	add	x2, sp, #480
	add	x3, sp, #416
	mov	w4, #20
	bl	LSYM(ed_sqn_x2)
	/* t = t * z2_20 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #160
	add	x3, sp, #480
	add	x4, sp, #480
	add	x5, sp, #416
	bl	LSYM(ed_mul_x2)
	/* t = t^(2^10) */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #480
	add	x3, sp, #480
	mov	w4, #10
	bl	LSYM(ed_sqn_x2)
	/* z2_50 = t * z2_10 */
	add	x0, sp, #192
	add	x1, sp, #224
	add	x2, sp, #128
	add	x3, sp, #448
	add	x4, sp, #480
	add	x5, sp, #384
	bl	LSYM(ed_mul_x2)
	/* t = z2_50^(2^50) */
	add	x0, sp, #224
	add	x1, sp, #192
	add	x2, sp, #480
	add	x3, sp, #448
	mov	w4, #50
	bl	LSYM(ed_sqn_x2)
	/* z2_100 (reuse 160) = t * z2_50 */
	add	x0, sp, #160
	add	x1, sp, #224
	add	x2, sp, #192
	add	x3, sp, #416
	add	x4, sp, #480
	add	x5, sp, #448
	bl	LSYM(ed_mul_x2)
	/* t = z2_100^(2^100) */
	add	x0, sp, #224
	add	x1, sp, #160
	add	x2, sp, #480
	add	x3, sp, #416
	mov	w4, #100
	bl	LSYM(ed_sqn_x2)
	/* t = t * z2_100 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #160
	add	x3, sp, #480
	add	x4, sp, #480
	add	x5, sp, #416
	bl	LSYM(ed_mul_x2)
	/* t = t^(2^50) */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #480
	add	x3, sp, #480
	mov	w4, #50
	bl	LSYM(ed_sqn_x2)
	/* t = t * z2_50 */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #192
	add	x3, sp, #480
	add	x4, sp, #480
	add	x5, sp, #448
	bl	LSYM(ed_mul_x2)
	/* t = t^(2^2) */
	add	x0, sp, #224
	add	x1, sp, #224
	add	x2, sp, #480
	add	x3, sp, #480
	mov	w4, #2
	bl	LSYM(ed_sqn_x2)
	/* out = t * z */
	mov	x0, x26
	add	x1, sp, #224
	mov	x2, x27
	mov	x3, x28
	add	x4, sp, #480
	ldr	x5, [sp, #512]
	bl	LSYM(ed_mul_x2)

	add	sp, sp, #544
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* Canonicalize fe4 at x1 mod p = 2^255 - 19 into x0 (32B LE). Clobbers x3..x12. */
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

/* Prepare unpack using uv3 formula (saves 2M/pt vs den6):
 *   x0 = r (pt4_ext), x1 = encoded 32B point, x2 = scratch (192B: num=0, den=32, uv3=64, uv7=96, t=128)
 * Writes r->y, r->z=1, num, den, uv3, uv7. Returns sign bit in w0. */
.p2align 4
LSYM(ed_unpack_prep):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #64		/* v2=0, v4=32 */
	mov	x26, x0
	mov	x27, x2
	ldrb	w28, [x1, #31]
	lsr	w28, w28, #7

	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	and	x6, x6, #0x7fffffffffffffff
	stp	x3, x4, [x26, #32]
	stp	x5, x6, [x26, #48]
	mov	x3, #1
	stp	x3, xzr, [x26, #64]
	stp	xzr, xzr, [x26, #80]

	/* num = y^2 */
	add	x0, x27, #0
	add	x1, x26, #32
	bl	LSYM(ed_sqr)
	/* den = num * d + 1 */
	add	x0, x27, #32
	add	x1, x27, #0
	LOAD_ADDR x2, LSYM(ed_const_d)
	bl	LSYM(ed_mul)
	add	x0, x27, #32
	add	x1, x27, #32
	add	x2, x26, #64
	bl	LSYM(ed_add)
	/* num = num - 1 */
	add	x0, x27, #0
	add	x1, x27, #0
	add	x2, x26, #64
	bl	LSYM(ed_sub)

	/* v2 = den^2, v3 = v2 * den -> uv3 temporarily, v4 = v2^2 */
	add	x0, sp, #0
	add	x1, x27, #32
	bl	LSYM(ed_sqr)
	add	x0, x27, #64
	add	x1, sp, #0
	add	x2, x27, #32
	bl	LSYM(ed_mul)
	add	x0, sp, #32
	add	x1, sp, #0
	bl	LSYM(ed_sqr)

	/* uv3 = num * v3, uv7 = uv3 * v4 */
	add	x0, x27, #64
	add	x1, x27, #0
	add	x2, x27, #64
	bl	LSYM(ed_mul)
	add	x0, x27, #96
	add	x1, x27, #64
	add	x2, sp, #32
	bl	LSYM(ed_mul)

	mov	w0, w28
	add	sp, sp, #64
	ldr	x28, [sp, #32]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #48
	ret

/* Finish unpack after pow2523_x2:
 *   x0 = r, x1 = scratch (num=0, den=32, uv3=64, uv7=96, t=128), w2 = sign, w3 = neg (1 for -A, 0 for +R).
 * Returns 0 on success, -1 on invalid point / non-canonical -0 R. */
.p2align 4
LSYM(ed_unpack_finish):
	stp	x29, x30, [sp, #-48]!
	stp	x26, x27, [sp, #16]
	str	x28, [sp, #32]
	sub	sp, sp, #48		/* chk=0..31, neg=32 */
	mov	x26, x0
	mov	x27, x1
	mov	w28, w2
	str	w3, [sp, #32]

	/* r->x = t * uv3 */
	mov	x0, x26
	add	x1, x27, #128
	add	x2, x27, #64
	bl	LSYM(ed_mul)

	/* chk = x^2 * den; if chk != num, x *= sqrt(-1) */
	mov	x0, sp
	mov	x1, x26
	bl	LSYM(ed_sqr)
	mov	x0, sp
	mov	x1, sp
	add	x2, x27, #32
	bl	LSYM(ed_mul)
	mov	x0, sp
	add	x1, x27, #0
	bl	LSYM(ed_neq)
	cbz	w0, LSYM(uf_check2)

	mov	x0, x26
	mov	x1, x26
	LOAD_ADDR x2, LSYM(ed_const_sqrt_m1)
	bl	LSYM(ed_mul)

	mov	x0, sp
	mov	x1, x26
	bl	LSYM(ed_sqr)
	mov	x0, sp
	mov	x1, sp
	add	x2, x27, #32
	bl	LSYM(ed_mul)
	mov	x0, sp
	add	x1, x27, #0
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(uf_fail)

LSYM(uf_check2):
	mov	x0, sp
	mov	x1, x26
	bl	LSYM(ed_canon)
	ldr	w5, [sp, #32]		/* neg (1 for -A, 0 for +R) */
	cbz	w28, LSYM(uf_sign_ok)
	ldp	x3, x4, [sp, #0]
	ldp	x5, x6, [sp, #16]
	orr	x3, x3, x4
	orr	x5, x5, x6
	orr	x3, x3, x5
	cbnz	x3, LSYM(uf_sign_ok)
	/* Reject non-canonical -0 R (neg == 0) to match portable C. */
	ldr	w5, [sp, #32]
	cbz	w5, LSYM(uf_fail)
LSYM(uf_sign_ok):
	ldr	w5, [sp, #32]
	ldrb	w3, [sp, #0]
	and	w3, w3, #1
	eor	w4, w3, w28
	cbz	w5, LSYM(uf_pos)
	cbnz	w4, LSYM(uf_done_sign)
	b	LSYM(uf_neg)
LSYM(uf_pos):
	cbz	w4, LSYM(uf_done_sign)
LSYM(uf_neg):
	mov	x0, x26
	mov	x1, x26
	bl	LSYM(ed_neg)
LSYM(uf_done_sign):
	add	x0, x26, #96
	mov	x1, x26
	add	x2, x26, #32
	bl	LSYM(ed_mul)
	mov	w0, #0
	b	LSYM(uf_ret)
LSYM(uf_fail):
	mov	w0, #-1
LSYM(uf_ret):
	add	sp, sp, #48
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
	ldp	x3, x4, [x27, #32]
	ldp	x5, x6, [x27, #48]
	ldp	x7, x8, [x27, #0]
	ldp	x9, x10, [x27, #16]
	ED_ADD_RR x11, x12, x13, x14, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	stp	x11, x12, [x26, #0]
	stp	x13, x14, [x26, #16]
	ED_SUB_RR x11, x12, x13, x14, x3, x4, x5, x6, x7, x8, x9, x10, x20, x15
	stp	x11, x12, [x26, #32]
	stp	x13, x14, [x26, #48]
	ldp	x3, x4, [x27, #64]
	ldp	x5, x6, [x27, #80]
	ED_ADD_RR x3, x4, x5, x6, x3, x4, x5, x6, x3, x4, x5, x6, x20, x15
	stp	x3, x4, [x26, #64]
	stp	x5, x6, [x26, #80]
	ldp	x3, x4, [x27, #96]
	ldp	x5, x6, [x27, #112]
	LOAD_ADDR x2, LSYM(ed_const_d2)
	ED_MUL_AB_REGS x2, x20
	stp	x7, x8, [x26, #96]
	stp	x9, x10, [x26, #112]
	ldp	x26, x27, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

/*
 * int hw_ed25519_verify_core_arm64(const uint8_t sig[64], const uint8_t pub[32],
 *                                  const int8_t ws[257], const int8_t wh[257], int top);
 *
 *   x0 = sig, x1 = pub, x2 = ws (wNAF-8), x3 = wh (wNAF-5), w4 = top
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
	 *   0..319:     point-op scratch (320B)
	 *   320..447:   neg_a (pt4_ext, 128B)
	 *   448..575:   r_ref (pt4_ext, 128B)
	 *   576..703:   acc   (pt4_ext, 128B)
	 *   704..831:   a2_cached (pt4_cached, 128B)
	 *   832..959:   cur   (pt4_ext, 128B)
	 *   960..1983:  a_odds[8] (8 * 128 = 1024B)
	 *   1984..2143: unpack_A scratch (num, den, uv3, uv7, t = 160B)
	 *   2144..2303: unpack_R scratch (num, den, uv3, uv7, t = 160B)
	 *   2304..2351: saved args (sig, pub, ws, wh, top, sign_a, sign_r)
	 * Total = 2352B (divisible by 16).
	 */
	sub	sp, sp, #2352
	add	x9, sp, #2304
	stp	x0, x1, [x9, #0]
	stp	x2, x3, [x9, #16]
	str	w4, [x9, #32]
	mov	x20, #38

	/* 1. Parallel unpack of -A (pub) and +R (sig) via 2-way interleaved pow2523_x2. */
	add	x0, sp, #320		/* neg_a */
	/* x1 already = pub */
	add	x2, sp, #1984		/* unpack_A */
	bl	LSYM(ed_unpack_prep)
	str	w0, [sp, #2340]		/* sign_a */

	add	x0, sp, #448		/* r_ref */
	ldr	x1, [sp, #2304]		/* sig */
	add	x2, sp, #2144		/* unpack_R */
	bl	LSYM(ed_unpack_prep)
	str	w0, [sp, #2344]		/* sign_r */

	add	x0, sp, #2112		/* unpack_A.t (1984+128) */
	add	x1, sp, #2080		/* unpack_A.uv7 (1984+96) */
	add	x2, sp, #2272		/* unpack_R.t (2144+128) */
	add	x3, sp, #2240		/* unpack_R.uv7 (2144+96) */
	bl	LSYM(ed_pow2523_x2)

	add	x0, sp, #320		/* neg_a */
	add	x1, sp, #1984
	ldr	w2, [sp, #2340]
	mov	w3, #1			/* negate for -A */
	bl	LSYM(ed_unpack_finish)
	cbnz	w0, LSYM(v_fail)

	add	x0, sp, #448		/* r_ref */
	add	x1, sp, #2144
	ldr	w2, [sp, #2344]
	mov	w3, #0			/* +R */
	bl	LSYM(ed_unpack_finish)
	cbnz	w0, LSYM(v_fail)

	/* 2. Precompute a_odds[0..7] = (1, 3, 5, ..., 15) * (-A) using cached 2*(-A). */
	add	x1, sp, #320		/* neg_a */
	add	x2, sp, #832		/* cur */
	add	x3, sp, #576		/* temp a2 in acc */
	mov	x4, #8
LSYM(v_copy_a):
	ldp	x5, x6, [x1], #16
	stp	x5, x6, [x2], #16
	stp	x5, x6, [x3], #16
	subs	x4, x4, #1
	b.ne	LSYM(v_copy_a)

	add	x26, sp, #576		/* a2 in acc */
	ED_PT_DBL_INLINE 1, x26, sp

	add	x0, sp, #704		/* a2_cached */
	add	x1, sp, #576
	bl	LSYM(ed_to_cached)

	add	x0, sp, #960		/* a_odds[0] */
	add	x1, sp, #832		/* cur */
	bl	LSYM(ed_to_cached)

	mov	x28, #1
	add	x26, sp, #832		/* cur */
	add	x27, sp, #704		/* a2_cached */
LSYM(v_precomp_loop):
	mov	w0, #0			/* positive add */
	ED_ADD_CACHED_INLINE 1, x26, x26, x27, w0, sp

	add	x0, sp, #960
	add	x0, x0, x28, lsl #7
	mov	x1, x26
	bl	LSYM(ed_to_cached)

	add	x28, x28, #1
	cmp	x28, #8
	b.lo	LSYM(v_precomp_loop)

	/* 3. Initialize acc = identity (0, 1, 1, 0). */
	add	x26, sp, #576
	mov	x1, x26
	mov	x4, #8
LSYM(v_zero_acc):
	stp	xzr, xzr, [x1], #16
	subs	x4, x4, #1
	b.ne	LSYM(v_zero_acc)
	mov	x2, #1
	str	x2, [x26, #32]		/* y = 1 */
	str	x2, [x26, #64]		/* z = 1 */

	/* 4. Joint wNAF-8 (B) + wNAF-5 (-A) lazy-T projective ladder. */
	ldr	w28, [sp, #2336]	/* top */
	cmp	w28, #0
	b.lt	LSYM(v_check)

	mov	w27, w28		/* i = top */
	b	LSYM(v_first)		/* skip doubling on first iteration */

	.p2align 4
LSYM(v_loop):
	/* Peek ws[i] and wh[i] */
	ldr	x1, [sp, #2320]		/* ws */
	ldr	x2, [sp, #2328]		/* wh */
	sxtw	x3, w27
	ldrsb	w4, [x1, x3]
	ldrsb	w5, [x2, x3]
	orr	w6, w4, w5
	cbnz	w6, LSYM(v_dbl_p3)

	/* Both digits zero (~74% of steps): dbl_p2 (3M+4S, skips T=E*H!) */
	ED_PT_DBL_INLINE 0, x26, sp
	subs	w27, w27, #1
	b.ge	LSYM(v_loop)
	b	LSYM(v_check)

LSYM(v_dbl_p3):
	ED_PT_DBL_INLINE 1, x26, sp

LSYM(v_first):
	ldr	x1, [sp, #2320]		/* ws */
	ldr	x2, [sp, #2328]		/* wh */
	sxtw	x3, w27
	ldrsb	w4, [x1, x3]
	ldrsb	w5, [x2, x3]
	cbz	w4, LSYM(v_do_h)

	/* Compute duif pointer for ws[i] in x1, neg flag in w0 */
	cmp	w4, #0
	cset	w0, lt
	cneg	w4, w4, lt
	sub	w4, w4, #1
	lsr	w4, w4, #1		/* idx in [0..63] */
	LOAD_ADDR x1, LSYM(ed_b_odds)
	add	x1, x1, x4, lsl #5
	add	x1, x1, x4, lsl #6	/* + idx * 96 */

	cbnz	w5, LSYM(v_ws_p3)
	/* wh[i] == 0: skip T (6M)! */
	ED_MADD_DUIF_INLINE 0, x26, x1, w0, sp
	b	LSYM(v_next)

LSYM(v_ws_p3):
	/* wh[i] != 0: keep T (7M) */
	ED_MADD_DUIF_INLINE 1, x26, x1, w0, sp
	ldr	x2, [sp, #2328]
	sxtw	x3, w27
	ldrsb	w5, [x2, x3]

LSYM(v_do_h):
	cbz	w5, LSYM(v_next)
	cmp	w5, #0
	cset	w0, lt
	cneg	w5, w5, lt
	sub	w5, w5, #1
	lsr	w5, w5, #1		/* idx in [0..7] */
	add	x1, sp, #960
	add	x1, x1, x5, lsl #7	/* &a_odds[idx] */
	/* Always skip T after wh[i] (7M)! */
	ED_ADD_CACHED_INLINE 0, x26, x26, x1, w0, sp

LSYM(v_next):
	subs	w27, w27, #1
	b.ge	LSYM(v_loop)

LSYM(v_check):
	/* 5. Zero-inversion projective check:
	 *    acc.x == r_ref.x * acc.z  AND  acc.y == r_ref.y * acc.z  (mod p) */
	mov	x0, sp			/* t = r_ref.x * acc.z */
	add	x1, sp, #448
	add	x2, sp, #640
	bl	LSYM(ed_mul)
	add	x0, sp, #576		/* acc.x */
	mov	x1, sp
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(v_fail)

	mov	x0, sp			/* t = r_ref.y * acc.z */
	add	x1, sp, #480
	add	x2, sp, #640
	bl	LSYM(ed_mul)
	add	x0, sp, #608		/* acc.y */
	mov	x1, sp
	bl	LSYM(ed_neq)
	cbnz	w0, LSYM(v_fail)

	mov	w0, #0
	b	LSYM(v_ret)

LSYM(v_fail):
	mov	w0, #-1
LSYM(v_ret):
	add	sp, sp, #2352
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
	/* 1*B */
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
	/* 17*B */
	.quad 0x92c676ef950e9d81, 0xa54620cdc0d7044f, 0xaa9b36646f8f1248, 0x6d325924ddb855e3
	.quad 0x081386484420de87, 0x8a1cf016b592edb4, 0x39fa4e2729942d25, 0x71a7fe6fe2482810
	.quad 0x6c7182b8a5c8c854, 0x33fd1479fe5f2a03, 0x72cf591883778d0c, 0x4746c4b6559eeaa9
	/* 19*B */
	.quad 0xd3777b3c6dc69a2b, 0xdefab2276f89f617, 0x45651cf7b53a16b5, 0x5c9a51de34fe9fb7
	.quad 0x348546c864741147, 0x7d35aedd0efcc849, 0xff939a760672a332, 0x219663497db5e6d6
	.quad 0xf510f1cf79f10e67, 0xffdddaa1e658515b, 0x09c3a71710142277, 0x4804503c608223bb
	/* 21*B */
	.quad 0xc4249ed02ca37fc7, 0xa059a0e3a615acab, 0x88a96ed7c96e0e23, 0x553398a51650696d
	.quad 0x3b6821d23a36d175, 0xbbb40aa7e99b9e32, 0x5d9e5ce420838a47, 0x771e098858de4c5e
	.quad 0x9a12f5d278451edf, 0x3ada5d7985899ccb, 0x477f4a2d9fa59508, 0x5a5ed1d68ff5a611
	/* 23*B */
	.quad 0x1195122afe150e83, 0xcf209a257e4b35d8, 0x7387f8291e711e20, 0x44acb897d8bf92f0
	.quad 0xbae5e0c558527359, 0x392e5c19cadb9d7e, 0x28653c1eda1cabe9, 0x019b60135fefdc44
	.quad 0x1e6068145e134b83, 0xc4f5e64f24304c16, 0x506e88a8fc1a3ed7, 0x150c49fde6ad2f92
	/* 25*B */
	.quad 0x8e7bf29509471138, 0x5d6fef394f75a651, 0x10af79c425a708ad, 0x6b2b5a075bb99922
	.quad 0xb849863c9cdca868, 0xc83f44dbb8714ad0, 0xfe3ee3560c36168d, 0x78a6d7791e05fbc1
	.quad 0x58bf704b47a0b976, 0xa601b355741748d5, 0xaa2b1fb1d542f590, 0x725c7ffc4ad55d00
	/* 27*B */
	.quad 0xe4426715d1cf99b2, 0x7352d51102a20d34, 0x23d1157b8b12109f, 0x794cc9277cb1f3a3
	.quad 0x91802bf71cd098c0, 0xfe416ca4ed5e6366, 0xdf585d714902994c, 0x4cd54625f855fae7
	.quad 0x4af6c426c2ac5053, 0xbc9aedad32f67258, 0x2ad032f10a311021, 0x7008357b6fcc8e85
	/* 29*B */
	.quad 0x0b88672738773f01, 0xb8ccc8fa95fbccfb, 0x8d2dd5a3b9ad29b6, 0x06ef7e9851ad0f6a
	.quad 0xd01b9fbb82584a34, 0x47ab6463d2b4792b, 0xb631639c48536202, 0x13a92a3669d6d428
	.quad 0xca93771cc0577de5, 0x7540e41e5035dc5c, 0x24680f01d802e071, 0x3c296ddf8a2af86a
	/* 31*B */
	.quad 0xaead15f9d914a713, 0xa92f7bf98c8ff912, 0xaff823179f53d730, 0x7a99d393490c77ba
	.quad 0xfceb4d2ebb1f2541, 0xb89510c740adb91f, 0xfc71a37dd0a1ad05, 0x0a892c700747717b
	.quad 0x8f52ed2436bda3e8, 0x77a8c84157e80794, 0xa5a96563262f9ce0, 0x286762d28302f7d2
	/* 33*B */
	.quad 0x4e7836093ce35b25, 0x82e1181db26baa97, 0x0cc192d3cbc7b83f, 0x32f1da046a9d9d3a
	.quad 0x7c558e2bce2ef5bd, 0xe4986cb46747bc63, 0x154a179f3bbb89b8, 0x7686f2a3d6f1767a
	.quad 0xaa8d12a66d597c6a, 0x8f11930304d3852b, 0x3f91dc73c209b022, 0x561305f8a9ad28a6
	/* 35*B */
	.quad 0x100c978dec92aed1, 0xca43d5434d6d73e5, 0x83131b22d847ba48, 0x00aaec53e35d4d2c
	.quad 0x6722cc28e7b0c0d5, 0x709de9bbdb075c53, 0xcaf68da7d7010a61, 0x030a1aef2c57cc6c
	.quad 0x7bb1f773003ad2aa, 0x0b3f29802b216608, 0x7821dc86520ed23e, 0x20be9c1c24065480
	/* 37*B */
	.quad 0xe15387d8249673a6, 0x5943bc2df546e493, 0x1c7f9a81c36f63b5, 0x750ab3361f0ac1de
	.quad 0x20e0e44ae2025e60, 0xb03b3b2fcbdcb938, 0x105d639cf95a0d1c, 0x69764c545067e311
	.quad 0x1e8a3283a2f81037, 0x6f2eda23bd7fcbf1, 0xb72fd15bac2e2563, 0x54f96b3fb7075040
	/* 39*B */
	.quad 0x0fadf20429669279, 0x3adda2047d7d724a, 0x6f3d94828c5760f1, 0x3d7fe9c52bb7539e
	.quad 0x177dafc616b11ecd, 0x89764b9cfa576479, 0xb7a8a110e6ece785, 0x78e6839fbe85dbf0
	.quad 0x70332df737b8856b, 0x75d05d43041a178a, 0x320ff74aa0e59e22, 0x70f268f350088242
	/* 41*B */
	.quad 0x66864583b1805f47, 0xf535c5d160dd7c19, 0xe9874eb71e4cb006, 0x7c0d345cfad889d9
	.quad 0x2324112070dcf355, 0x380cc97ee7fce117, 0xb31ddeed3552b698, 0x404e56c039b8c4b9
	.quad 0x591f1f4b8c78338a, 0xa0366ab167e0b5e1, 0x5cbc4152b45f3d44, 0x20d754762aaec777
	/* 43*B */
	.quad 0x5e8fc36fc73bb758, 0xace543a5363cbb9a, 0xa9934a7d903bc922, 0x2b8f1e46f3ceec62
	.quad 0x9d74feb135b9f543, 0x84b37df1de8c956c, 0xe9322b0757138ba9, 0x38b8ada8790b4ce1
	.quad 0xb5c04a9cdf51f95d, 0x2b3952aecb1fdeac, 0x1d106d8b328b66da, 0x049aeb32ceba1953
	/* 45*B */
	.quad 0xaa507d0b75fc7931, 0x0fef924b7a6725d3, 0x1d82542b396b3930, 0x795ee17530f674fc
	.quad 0xd7767d3c63dcfe7e, 0x209c594897856e40, 0xb6676861e14f7c13, 0x51c665e0c8d625fc
	.quad 0x254a5b0a52ecbd81, 0x5d411f6ee034afe7, 0xe6a24d0dcaee4a31, 0x6cd19bf49dc54477
	/* 47*B */
	.quad 0x1ffe612165afc386, 0x082a2a88b8d51b10, 0x76f6627e20990baa, 0x5e01b3a7429e43e7
	.quad 0x7e87619052179ca3, 0x571d0a060b2c9f85, 0x80a2baa88499711e, 0x7520f3db40b2e638
	.quad 0x3db50be3d39357a1, 0x967b6cdd599e94a5, 0x1a309a64df311e6e, 0x71092c9ccef3c986
	/* 49*B */
	.quad 0x856bd8ac74051dcf, 0x03f6a40855b7aa1e, 0x3a4ae7cbc9743ceb, 0x4173a5bb7137abde
	.quad 0x53d8523f0364918c, 0xa2b404f43fab6b1c, 0x080b4a9e6681e5a4, 0x0ea15b03d0257ba7
	.quad 0x17c56e31f0f9218a, 0x5a696e2b1afc4708, 0xf7931668f4b2f176, 0x5fc565614a4e3a67
	/* 51*B */
	.quad 0x4892e1e67790988e, 0x01d5950f1c5cd722, 0xe3b0819ae5923eed, 0x3214c7409d46651b
	.quad 0x136e570dc46d7ae5, 0x0fd0aacc54f8dc8f, 0x59549f03310dad86, 0x62711c414c454aa1
	.quad 0x1329827406651770, 0x3ba4a0668a279436, 0xd9b6b8ec185d223c, 0x5bea94073ecb833c
	/* 53*B */
	.quad 0xb470ce63f343d2f8, 0x0067ba8f0543e8f1, 0x35da51a1a2117b6f, 0x4ad0785944f1bd2f
	.quad 0x641dbf0912c89be4, 0xacf38b317d6e579c, 0xabfe9e02f697b065, 0x3aacd5c148f61eec
	.quad 0x858e3b34c3318301, 0xdc99c04707316826, 0x34085b2ed39da88c, 0x3aff0cb1d902853d
	/* 55*B */
	.quad 0x9226430bf4c53505, 0x68e49c13261f2283, 0x09ef33788fd327c6, 0x2ccf9f732bd99e7f
	.quad 0x87c5c7eb3a20405e, 0x8ee311efedad56c9, 0x29252e48ad29d5f9, 0x110e7e86f4cd251d
	.quad 0x57c0d89ed603f5e4, 0x12888628f0b0200c, 0x53172709a02e3bb7, 0x05c557e0b9693a37
	/* 57*B */
	.quad 0xf776bbb089c20eb0, 0x61f85bf6fa0fd85c, 0xb6b93f4e634421fb, 0x289fef0841861205
	.quad 0xd8f9ce311fc97e6f, 0x7a3f263011f9fdae, 0xe15b7ea08bed25dd, 0x6e154c178fe9875a
	.quad 0xcf616336fed69abf, 0x9b16e4e78335c94f, 0x13789765753a7fe7, 0x6afbf642a95ca319
	/* 59*B */
	.quad 0x5de55070f913a8cc, 0x7d1d167b2b0cf561, 0xda2956b690ead489, 0x12c093cedb801ed9
	.quad 0x7da8de0c62f5d2c1, 0x98fc3da4b00e7b9a, 0x7deb6ada0dad70e0, 0x0db4b851b95038c4
	.quad 0xfc147f9308b8190f, 0x06969da0a11ae310, 0xcee75572dac7d7fd, 0x33aa8799c6635ce6
	/* 61*B */
	.quad 0x8348f588fc156cb1, 0x6da2ba9b1a0a6d27, 0xe2262d5c87ca5ab6, 0x212cd0c1c8d589a6
	.quad 0xaf0ff51ebd085cf2, 0x78f51a8967d33f1f, 0x6ec2bfe15060033c, 0x233c6f29e8e21a86
	.quad 0xd2f4d5107f18c781, 0x122ecdf2527e9d28, 0xa70a862a3d3d3341, 0x1db7778911914ce3
	/* 63*B */
	.quad 0xb3394769dd701ab6, 0xe2b8ded419cf8da5, 0x15df4161fd2ac852, 0x7ae2ca8a017d24be
	.quad 0xddf352397c6bc26f, 0x7a97e2cc53d50113, 0x7c74f43abf79a330, 0x31ad97ad26e2adfc
	.quad 0xb7e817ed0920b962, 0x1e8518cc3f19da9d, 0xe491c14f25560a64, 0x1ed1fc53a6622c83
	/* 65*B */
	.quad 0x8bfe42a61c092d2d, 0x73504898c9bf388e, 0x3e19167bbf3712fb, 0x503d664a57aa24ad
	.quad 0xf4b9e98e4d89f26e, 0xb382df288570b7e7, 0x23db7e6d0485c45c, 0x5b12b36f28bc0aa3
	.quad 0xca1b395b90a91537, 0xb9ba83f7cf37e5f2, 0x192a023e0c8e8bfa, 0x36906685e9a1f8e3
	/* 67*B */
	.quad 0x544cbe3c4fd8781d, 0x2fcf1dd2138b57e4, 0xeb27ee64be5b3d39, 0x355dccf04805c3a5
	.quad 0x6b190dd8b8699e48, 0xa4700cfa31d75c7c, 0x56011dc0abd8215b, 0x5b1112708474b19e
	.quad 0xcbbd984dcb3c75db, 0x1fb65ee757f6567f, 0xb138b588b6598196, 0x584587b225ae4f65
	/* 69*B */
	.quad 0x4855c10f66a67ed6, 0x84eb616ccb9197c4, 0x8b4fffd380b2218b, 0x05e27ba4b982ac54
	.quad 0x3393a363f12f57a6, 0x5435d15b33bc2bee, 0xdb481808a9805bb7, 0x3d8918fb87d11eef
	.quad 0x3f06a67d1e5a864d, 0xe5aeadb0de2a1086, 0x6b61108eeb682acf, 0x7f8f3424d64a55da
	/* 71*B */
	.quad 0x7b1a4807b24886af, 0x9548ed1ec442fde2, 0xaf5231a47a45654f, 0x7e755cba0310f265
	.quad 0x0ed6293624794ed1, 0xee1bf0c768f0f68b, 0xaafdfe16ce23bcc3, 0x0caa7059c32356c4
	.quad 0x9afc4f52761a3023, 0xa64e1a882696f668, 0xe246f40cfde45959, 0x4536c2aee70b3230
	/* 73*B */
	.quad 0x8ce3eff321ccb9c3, 0x9a38bf74652157b8, 0xdc605fed0f63168b, 0x6a15d0f5ca4497b3
	.quad 0xe019a302599db7fa, 0x6eb4e737f02fc226, 0xfe1bf852fe71018d, 0x7bbdf8041ba47471
	.quad 0x8e0de1f109bfa8d5, 0xdc24eaf9e221c4f0, 0xfb2f399a36978858, 0x55c206d4035cdb7a
	/* 75*B */
	.quad 0x0a27faad90de7625, 0x8227d19e1431c8e3, 0x0f99db5c214a59cb, 0x5cd6b3922ee71c25
	.quad 0x71538159b8443d37, 0x02b3db6ad6cf64f9, 0x599c14c00d1e9efc, 0x278fc8bcd74e9eb8
	.quad 0xf03ca994d633ebc7, 0xe111126e7a37a7be, 0x53f4309ee0cd142b, 0x468615291ab88428
	/* 77*B */
	.quad 0x2c403851d54ceb6f, 0xed2229eacdfd6b67, 0xf4ad215318e2792b, 0x5523e2f353889485
	.quad 0x71a1099c54a5efd2, 0xf5c506a0f0579f97, 0xdc18b38f13d4fbcf, 0x636db66a5894edd3
	.quad 0x9afa536e7bd0d4de, 0x0f6125ab65a3f1e2, 0x88f5a27cb3c84c35, 0x5288cf65559b0f98
	/* 79*B */
	.quad 0x0f92b629f0d9881c, 0xfcb1fb13e5570e71, 0x5fee4f89484bbafb, 0x12c70c85f45241d2
	.quad 0xb295c8c50a97289b, 0x58feabbaea812a3f, 0x6dd6f2c60f768929, 0x63f01b555a964614
	.quad 0x6a45bda5e538767f, 0x60299307d30960cc, 0x3c939f69d4d53351, 0x437165416ab62955
	/* 81*B */
	.quad 0xe1d5b1fbddfdad86, 0xad81bfbae4b6778d, 0x6b7819199980dd1f, 0x46fe985f1b9721b7
	.quad 0x61300a2836e64b9a, 0x5036a4d0f4953a71, 0x8465234f47f36475, 0x3ea46dc72c2dd23c
	.quad 0x9ff5018588e2dfa7, 0x6739f401fd075eea, 0x6a0e5e97d89c74e5, 0x088b0ca7df43294e
	/* 83*B */
	.quad 0x10670e54fefe6cc0, 0x0ebb9d53a8e51d94, 0xfa9f0e23f535a3df, 0x3c755700af5ee893
	.quad 0x264445337c54aa9d, 0x76d08ebe7e436fcd, 0xed8fa1d695119b58, 0x7d5b0546110e1379
	.quad 0x789f3a96d7c70596, 0xaaf8fe7b0afb01f3, 0x64164668d421c0d7, 0x1ae5c564b3a77aad
	/* 85*B */
	.quad 0xda09ad4c0302594b, 0x13fbe6d47c6a5b84, 0x4500e7c00885e2a4, 0x201a641198d92663
	.quad 0xfd88e6863e708d5b, 0x49e5adc4c8a5b2a5, 0x0f307ce81e745d90, 0x5d9cf1e818af1786
	.quad 0x5bda1d3be2a1592b, 0x2bdbaaaa62b8c41f, 0x5579493cdc424c4b, 0x3aa0a0c361fe0b26
	/* 87*B */
	.quad 0x941c5fe508dff693, 0xc7d012ab660f838d, 0x4726e9dd5c77a544, 0x3e6190f708b20340
	.quad 0x067c6e21e149ef2e, 0x8ce0c10250067169, 0xb0aa755c9e78b330, 0x6ee309f230d1a129
	.quad 0x3948ae32ac67b877, 0x7a22228f547ec209, 0x617424f7b0e849ad, 0x64cde98364f1d74b
	/* 89*B */
	.quad 0x42feb982b66c4ffa, 0xb8b41b10c61f05c8, 0x2d22795787953b0f, 0x19767cc144203007
	.quad 0x270fd6e4071f6450, 0x7d38f68fbe1f51f7, 0x84f2fda400294fb3, 0x2c41a80e5b453831
	.quad 0x05be0fe08e9dc54b, 0x72eeef35978e184d, 0xaf0cb14fdaca4ec4, 0x393bc7b77c81c3e8
	/* 91*B */
	.quad 0xb13b67a868cd8c15, 0x568513fa38cd6ec9, 0x7becb9f64905d2b4, 0x6ebb5599ac3d3696
	.quad 0xe9bb8645b73f4755, 0x9f5cb50d883b9b0a, 0xf7b9153bc5c0c17a, 0x7c0cebbd0ca4ee63
	.quad 0x429cc5da306059bd, 0x266debe5677e65fa, 0x306604d0cfac969b, 0x7cead1176a994c8c
	/* 93*B */
	.quad 0x621b1e08c64de622, 0x472b3b3d7b8c9150, 0xdd36b61c27b01208, 0x7b816374fe4d0adc
	.quad 0x36fe4cdb68564783, 0x13328741d66c12c3, 0x7fcb93e1232ee3d3, 0x32e73d7c414d7551
	.quad 0x52971bc104113fcc, 0x5c3c7d0f88ca7358, 0x8f279c75d65fa414, 0x6f56ae3ce96f0163
	/* 95*B */
	.quad 0x477aa3e186f6b4b9, 0x81665fa0f3257935, 0x4573db8e664d36bf, 0x2bcbc96fc92ab0e9
	.quad 0x5d3896ed8c1e9273, 0xdf936b434616d65d, 0x9b8d37a2d4f2f726, 0x6ff27a9feafb3d17
	.quad 0x6c09f73e611f6329, 0xf033b146a881ce41, 0x50e00475a46e2c35, 0x72b5a5b6de2848cd
	/* 97*B */
	.quad 0x3c712c4628a337c3, 0x9a1c97a3633fa307, 0x6ba4031885243977, 0x3485a7aa6fde7d08
	.quad 0xf1369774ed68e720, 0xf8dd09994bef14ab, 0xfc516b395d91401d, 0x61aa1160d97b7167
	.quad 0x25348a7b7f55128e, 0x374bcb75d5862d97, 0xb373ecf168e0884c, 0x2c6ce0503ee8d142
	/* 99*B */
	.quad 0x894f17e676469b1a, 0x340cece1e021e31e, 0x0ee0a9b803128a43, 0x0f8c2b53783393a7
	.quad 0x8d82dfb19c632889, 0x5e96ccdc292a44f2, 0xe4eee56c9af6921a, 0x0e77ad1d926497a9
	.quad 0x2f1a301df2db5c75, 0xdd40e090a80d19de, 0x78e002eeb89dad4f, 0x4cc1e54c7258ddf5
	/* 101*B */
	.quad 0xb89be1d86b3ae19c, 0x031ea7947980bd38, 0x8645c39ffe3413f9, 0x7294f2237a32de77
	.quad 0xf3fcc0667543638e, 0xf4261f78644e48fb, 0xf5c9aea740a9bb66, 0x62ef3fdce75142e4
	.quad 0x6e588017f77d3efd, 0x9ed1dd9e3869f243, 0xbda9ce374f0265de, 0x1928c87d156662a4
	/* 103*B */
	.quad 0x4a3847d566087229, 0x2da9a2cab59758c6, 0x5755a86075ce291b, 0x4ae0ec1d4499fa94
	.quad 0x1b0c955ab57e2130, 0x6feb7fbd9644f5f5, 0x420474ed08bd2c99, 0x77db41774458f630
	.quad 0x83d6cb9ba2be7da7, 0x866b1d980ce07dd5, 0xaebfa49793d0bfc4, 0x17f1b3461da3170e
	/* 105*B */
	.quad 0x09a16b3d036c2886, 0xbac75d4ee3e4e79a, 0xabc758e794417b00, 0x78a82c43f443d24d
	.quad 0x8e4c199b3403ce52, 0x2ca3611a7b6710e5, 0xd1762d7b4576a735, 0x3d9b99a13ada9626
	.quad 0x056b8112702675c4, 0xefd139eb4469474e, 0x4539a75af7c4ac7f, 0x0b49208bd81bb390
	/* 107*B */
	.quad 0x03fd50fb0a0d0782, 0xeac8ed716e98eed6, 0xc16393986f009808, 0x3e40a64da2d51448
	.quad 0x35badcb32d287241, 0x7b3d1775c49584c1, 0x87ac12fcf368d80e, 0x157ee7b2e1f28521
	.quad 0x97f5a52e9dca709f, 0x2522d09bc73ffcbd, 0x1f5baef6f12e3f95, 0x5a277115c55fbeb4
	/* 109*B */
	.quad 0x7b40d921e5854c55, 0x273c7b386fde31b2, 0xe3636e504e122e6e, 0x0f4e191892dd3d73
	.quad 0xab123015328300cc, 0xc87ec77fd587a7c2, 0x4f382d7d586db8f0, 0x4689b02ab17dfeee
	.quad 0xc3bd1c12ec4132ed, 0xe1f46058d922b5bd, 0x86f493945f708794, 0x3b2432ebc9edd627
	/* 111*B */
	.quad 0x1700899781c7d8ef, 0xa42b5a086f398c28, 0xb4222b623836c62f, 0x361fd1330328d0c1
	.quad 0xbbbeccc2b78c2e59, 0x0dd9373831c17c95, 0x8dff3409edc0963d, 0x6c55c1f2ab2dbbb9
	.quad 0xd22b0c8165159986, 0xb897391177c50f44, 0xb1596816d4fa0444, 0x3cd845a927b2c486
	/* 113*B */
	.quad 0x12f506d72c1951df, 0xfbea3365e8f82ff5, 0x556ab0a2481b8e75, 0x45f998ac7247f2ad
	.quad 0x1d1715addf6fd3b0, 0x40722a7e78d75eb7, 0x0f566b56d20e46dc, 0x36121e8a0da91ad1
	.quad 0xa40b0728c55d3ecd, 0xd6e1434c46695337, 0xff46c2d572544cce, 0x23b086cf066d531b
	/* 115*B */
	.quad 0x8d666080b4bdd58f, 0xbd7ca4098634ba31, 0x44fe4535012cbc39, 0x16c5fa19014f1615
	.quad 0xc36b5118ea05195e, 0xb1d4514237c16905, 0xea3385092cd28f32, 0x01ebb5388c6e8a74
	.quad 0x0f45416ee772f53b, 0xc98ff8c5cb9ce895, 0xaffd29c356960710, 0x4864ef1818473050
	/* 117*B */
	.quad 0xcd0da83a0bd0b830, 0x864eeb9bb91c3428, 0xe66f3e9b04153ef4, 0x26c03aed7f6bc250
	.quad 0xf817c33297639ab3, 0x3447c7ab2068d38e, 0x5cc04b883b623c0f, 0x2a7adc0c34dbaf6c
	.quad 0x961e7a2f581c7dce, 0x3a9e89604829a96d, 0x90d94a7bb989a43c, 0x78b5169959e1d754
	/* 119*B */
	.quad 0xf95cc85a5769cc40, 0xe6fe953a574dd32b, 0x1dcb8a165586a836, 0x457ec0224bcd21b4
	.quad 0x10f98254df5d180d, 0x75061507fce9d465, 0x27572a35488e711f, 0x02314bc90371e709
	.quad 0x79e8aefe8f26908a, 0x16bbb31dfb553ad3, 0xbb8b7936ea84cefa, 0x79572c534fcf0a49
	/* 121*B */
	.quad 0x343b4300e0749597, 0x5f372623906404c4, 0x1493f6ab9688c9a4, 0x7890c0b6e7f19a1c
	.quad 0x239db23ca35b2d6f, 0xbb0a0dbab92cc1b9, 0x043337880d96ea04, 0x70ddf8d98b60ef3f
	.quad 0xf49140b7fdd75dc4, 0xa3b303985af8169b, 0x2b58e231ecb48485, 0x45769691e89a70aa
	/* 123*B */
	.quad 0x390e3ddc5ba643ad, 0x885cfed9e9b91b6b, 0x8bae741056679d90, 0x2ec0f706b05c7c78
	.quad 0x54e3e305345b2ddb, 0x47a9cc35ec02eb9b, 0x02235defdd55e17d, 0x10b74232f01c1d82
	.quad 0xfc3a1694608f59d8, 0x894dee1fbe3d0c7c, 0x9050b66e2a4e1470, 0x5d6fa9d25a3f46a7
	/* 125*B */
	.quad 0xac2c5afeb2a3a6dd, 0xa66ced079df00e65, 0x064ccbf6189f9cad, 0x574fa41887c9e71c
	.quad 0x46df4185e46e6cbb, 0x2a69cc012f223e52, 0x797ff5f7f57d2646, 0x645e704f775f697a
	.quad 0xc92d29dade891efa, 0x0f3a73ed122ee7d8, 0xf2355982294e1511, 0x7420e574dcaab932
	/* 127*B */
	.quad 0xf83e6e3f94234b1c, 0xc87b61e69b421c10, 0x454b33b093c454a5, 0x2ba60fa9c3cdc075
	.quad 0xf766a138a034513c, 0x0fe6202f46f9d39d, 0x28ae39018d46e4a6, 0x44ef4632b581b3d3
	.quad 0xa3d6491c21d364c9, 0x45da3bac65224a25, 0x56f511d9c0071c97, 0x7054899c44b5f3cf

GNU_STACK_NOTE

#endif
