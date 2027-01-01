/*
 * src/common/asm/blake2b_arm64.S - NEON BLAKE2b multi-block compression kernel (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses baseline ARMv8-A Advanced SIMD (NEON) instructions only.
 *
 * C declaration:
 *   void hw_blake2b_blocks_arm64_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *     x0 = h[8], x1 = t[2], x2 = data, x3 = blocks, w4 = last
 *
 * Contract:
 *   - If last == 0: for each block in [0..blocks), adds 128 to t[0..1] (128-bit) and compresses with f0 = 0.
 *   - If last != 0: compresses `blocks` (caller passes 1) using t[0..1] as-is with f0 = ~0ULL.
 *
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* State rows:
 *   r0 = (v0, v1) = [v[0], v[1]], [v[2], v[3]]
 *   r1 = (v2, v3) = [v[4], v[5]], [v[6], v[7]]
 *   r2 = (v4, v5) = [v[8], v[9]], [v[10], v[11]]
 *   r3 = (v6, v7) = [v[12], v[13]], [v[14], v[15]]
 *
 * Persistent constants:
 *   v16 = IV[0..1], v17 = IV[2..3], v18 = IV[4..5], v19 = IV[6..7]
 *   v20 = h[0..1],  v21 = h[2..3],  v22 = h[4..5],  v23 = h[6..7]
 *   v24 = r24 tbl mask, v25 = r16 tbl mask
 * Scratch: v26, v27, v28, v29, v30, v31
 */

.macro B2B_G_NEON ml_x, mh_x, ml_y, mh_y
	add	v0.2d, v0.2d, v2.2d
	add	v1.2d, v1.2d, v3.2d
	add	v0.2d, v0.2d, \ml_x\().2d
	add	v1.2d, v1.2d, \mh_x\().2d
	eor	v6.16b, v6.16b, v0.16b
	eor	v7.16b, v7.16b, v1.16b
	rev64	v6.4s, v6.4s			/* rotr 32 */
	rev64	v7.4s, v7.4s
	add	v4.2d, v4.2d, v6.2d
	add	v5.2d, v5.2d, v7.2d
	eor	v2.16b, v2.16b, v4.16b
	eor	v3.16b, v3.16b, v5.16b
	tbl	v2.16b, {v2.16b}, v24.16b	/* rotr 24 */
	tbl	v3.16b, {v3.16b}, v24.16b
	add	v0.2d, v0.2d, v2.2d
	add	v1.2d, v1.2d, v3.2d
	add	v0.2d, v0.2d, \ml_y\().2d
	add	v1.2d, v1.2d, \mh_y\().2d
	eor	v6.16b, v6.16b, v0.16b
	eor	v7.16b, v7.16b, v1.16b
	tbl	v6.16b, {v6.16b}, v25.16b	/* rotr 16 */
	tbl	v7.16b, {v7.16b}, v25.16b
	add	v4.2d, v4.2d, v6.2d
	add	v5.2d, v5.2d, v7.2d
	eor	v2.16b, v2.16b, v4.16b
	eor	v3.16b, v3.16b, v5.16b
	shl	v30.2d, v2.2d, #1		/* rotr 63 == rotl 1 */
	shl	v31.2d, v3.2d, #1
	usra	v30.2d, v2.2d, #63
	usra	v31.2d, v3.2d, #63
	mov	v2.16b, v30.16b
	mov	v3.16b, v31.16b
.endm

/* Diagonalize rows: r1 <<< 1, r2 <<< 2, r3 <<< 3 */
.macro B2B_DIAG_NEON
	ext	v30.16b, v2.16b, v3.16b, #8	/* [5, 6] */
	ext	v3.16b,  v3.16b, v2.16b, #8	/* [7, 4] */
	mov	v2.16b,  v30.16b
	mov	v30.16b, v4.16b			/* swap v4 <-> v5: [10, 11], [8, 9] */
	mov	v4.16b,  v5.16b
	mov	v5.16b,  v30.16b
	ext	v30.16b, v7.16b, v6.16b, #8	/* [15, 12] */
	ext	v7.16b,  v6.16b, v7.16b, #8	/* [13, 14] */
	mov	v6.16b,  v30.16b
.endm

/* Undiagonalize rows: r1 >>> 1, r2 >>> 2, r3 >>> 3 */
.macro B2B_UNDIAG_NEON
	ext	v30.16b, v3.16b, v2.16b, #8	/* [4, 5] */
	ext	v3.16b,  v2.16b, v3.16b, #8	/* [6, 7] */
	mov	v2.16b,  v30.16b
	mov	v30.16b, v4.16b
	mov	v4.16b,  v5.16b
	mov	v5.16b,  v30.16b
	ext	v30.16b, v6.16b, v7.16b, #8	/* [12, 13] */
	ext	v7.16b,  v7.16b, v6.16b, #8	/* [14, 15] */
	mov	v6.16b,  v30.16b
.endm

/* Load 4 message words m[i0], m[i1], m[i2], m[i3] from [x2] into (reg_lo, reg_hi) */
.macro B2B_LOAD4 reg_lo, reg_hi, i0, i1, i2, i3
	add	x11, x2, #(\i0 * 8)
	ld1	{\reg_lo\().d}[0], [x11]
	add	x11, x2, #(\i1 * 8)
	ld1	{\reg_lo\().d}[1], [x11]
	add	x11, x2, #(\i2 * 8)
	ld1	{\reg_hi\().d}[0], [x11]
	add	x11, x2, #(\i3 * 8)
	ld1	{\reg_hi\().d}[1], [x11]
.endm

.macro B2B_ROUND_NEON s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11, s12, s13, s14, s15
	B2B_LOAD4 v26, v27, \s0, \s2, \s4, \s6
	B2B_LOAD4 v28, v29, \s1, \s3, \s5, \s7
	B2B_G_NEON v26, v27, v28, v29
	B2B_DIAG_NEON
	B2B_LOAD4 v26, v27, \s8, \s10, \s12, \s14
	B2B_LOAD4 v28, v29, \s9, \s11, \s13, \s15
	B2B_G_NEON v26, v27, v28, v29
	B2B_UNDIAG_NEON
.endm

FUNC_START SYM(hw_blake2b_blocks_arm64_asm), 4
	cbz	x3, LSYM(b2b_done)

	LOAD_ADDR x5, LSYM(b2b_consts)
	ldp	q16, q17, [x5, #0]		/* IV[0..3] */
	ldp	q18, q19, [x5, #32]		/* IV[4..7] */
	ldp	q24, q25, [x5, #64]		/* r24, r16 masks */

	ldp	q20, q21, [x0, #0]		/* h[0..3] */
	ldp	q22, q23, [x0, #32]		/* h[4..7] */

	ldp	x6, x7, [x1]			/* t[0], t[1] */
	cmp	w4, #0
	csetm	x8, ne				/* f0 = last ? ~0ULL : 0 */

	.p2align 4
LSYM(b2b_loop):
	cbnz	w4, LSYM(b2b_t_ready)
	adds	x6, x6, #128
	adc	x7, x7, xzr
LSYM(b2b_t_ready):
	mov	v0.16b, v20.16b
	mov	v1.16b, v21.16b
	mov	v2.16b, v22.16b
	mov	v3.16b, v23.16b
	mov	v4.16b, v16.16b
	mov	v5.16b, v17.16b
	fmov	d6, x6
	mov	v6.d[1], x7
	fmov	d7, x8
	mov	v7.d[1], xzr
	eor	v6.16b, v18.16b, v6.16b
	eor	v7.16b, v19.16b, v7.16b

	B2B_ROUND_NEON  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
	B2B_ROUND_NEON 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3
	B2B_ROUND_NEON 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4
	B2B_ROUND_NEON  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8
	B2B_ROUND_NEON  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13
	B2B_ROUND_NEON  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9
	B2B_ROUND_NEON 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11
	B2B_ROUND_NEON 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10
	B2B_ROUND_NEON  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5
	B2B_ROUND_NEON 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0
	B2B_ROUND_NEON  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
	B2B_ROUND_NEON 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3

	add	x2, x2, #128
	eor	v0.16b, v0.16b, v4.16b
	eor	v1.16b, v1.16b, v5.16b
	eor	v2.16b, v2.16b, v6.16b
	eor	v3.16b, v3.16b, v7.16b
	eor	v20.16b, v20.16b, v0.16b
	eor	v21.16b, v21.16b, v1.16b
	eor	v22.16b, v22.16b, v2.16b
	eor	v23.16b, v23.16b, v3.16b

	subs	x3, x3, #1
	b.ne	LSYM(b2b_loop)

	stp	q20, q21, [x0, #0]
	stp	q22, q23, [x0, #32]
	stp	x6, x7, [x1]

LSYM(b2b_done):
	ret
FUNC_END SYM(hw_blake2b_blocks_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(b2b_consts):
	.quad 0x6A09E667F3BCC908, 0xBB67AE8584CAA73B
	.quad 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1
	.quad 0x510E527FADE682D1, 0x9B05688C2B3E6C1F
	.quad 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179
	/* r24 byte shuffle mask */
	.byte 3, 4, 5, 6, 7, 0, 1, 2, 11, 12, 13, 14, 15, 8, 9, 10
	/* r16 byte shuffle mask */
	.byte 2, 3, 4, 5, 6, 7, 0, 1, 10, 11, 12, 13, 14, 15, 8, 9

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
