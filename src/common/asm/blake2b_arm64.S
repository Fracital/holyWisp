/*
 * src/common/asm/blake2b_arm64.S - Unrolled scalar 64-bit BLAKE2b compression kernel (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses baseline ARMv8-A integer instructions only (no NEON tbl/ext/ld1 overhead, 1-cycle
 * 64-bit ror for all four BLAKE2b rotations, 4-way interleaved column and diagonal steps).
 *
 * Critical-path optimization:
 *   - Adds message word m[i] to v[a] BEFORE adding v[b] (v[a] is ready half a step earlier
 *     while v[b] is just leaving the previous ror #63 / ror #24), cutting 1 cycle off both
 *     half-steps (48 cycles/block on the dependency chain).
 *   - Preloads any m[12..15] into x16/x17 ahead of use (every half-step uses at most 2
 *     indices >= 12), hiding L1 load latency completely behind preceding eor/ror ops.
 *
 * C declaration:
 *   void hw_blake2b_blocks_arm64_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *     x0 = h[8], x1 = t[2], x2 = data, x3 = blocks, w4 = last
 *
 * Register plan inside the round loop:
 *   x0..x15  = working state v[0..15]
 *   x16, x17 = scratch for preloading m[12..15] from [sp, #0..24]
 *   x19..x30 = message words m[0..11] (x18 is never touched)
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

.macro B2B_ADD_REG dst, idx, tmp
	.if \idx == 0
		add	\dst, \dst, x19
	.elseif \idx == 1
		add	\dst, \dst, x20
	.elseif \idx == 2
		add	\dst, \dst, x21
	.elseif \idx == 3
		add	\dst, \dst, x22
	.elseif \idx == 4
		add	\dst, \dst, x23
	.elseif \idx == 5
		add	\dst, \dst, x24
	.elseif \idx == 6
		add	\dst, \dst, x25
	.elseif \idx == 7
		add	\dst, \dst, x26
	.elseif \idx == 8
		add	\dst, \dst, x27
	.elseif \idx == 9
		add	\dst, \dst, x28
	.elseif \idx == 10
		add	\dst, \dst, x29
	.elseif \idx == 11
		add	\dst, \dst, x30
	.else
		add	\dst, \dst, \tmp
	.endif
.endm

/* Assign at most two indices >= 12 to x16 and x17 (guaranteed by BLAKE2b SIGMA). */
.macro B2B_PRE4 i0, i1, i2, i3
	.set _b2b_t, 0
	.if \i0 >= 12
		ldr	x16, [sp, #((\i0 - 12) * 8)]
		.set _b2b_t, 1
	.endif
	.if \i1 >= 12
		.if _b2b_t == 0
			ldr	x16, [sp, #((\i1 - 12) * 8)]
		.else
			ldr	x17, [sp, #((\i1 - 12) * 8)]
		.endif
		.set _b2b_t, _b2b_t + 1
	.endif
	.if \i2 >= 12
		.if _b2b_t == 0
			ldr	x16, [sp, #((\i2 - 12) * 8)]
		.else
			ldr	x17, [sp, #((\i2 - 12) * 8)]
		.endif
		.set _b2b_t, _b2b_t + 1
	.endif
	.if \i3 >= 12
		.if _b2b_t == 0
			ldr	x16, [sp, #((\i3 - 12) * 8)]
		.else
			ldr	x17, [sp, #((\i3 - 12) * 8)]
		.endif
	.endif
.endm

.macro B2B_ADD4 a0, i0, a1, i1, a2, i2, a3, i3
	.set _b2b_t, 0
	.if \i0 >= 12
		add	\a0, \a0, x16
		.set _b2b_t, 1
	.else
		B2B_ADD_REG \a0, \i0, x16
	.endif
	.if \i1 >= 12
		.if _b2b_t == 0
			add	\a1, \a1, x16
		.else
			add	\a1, \a1, x17
		.endif
		.set _b2b_t, _b2b_t + 1
	.else
		B2B_ADD_REG \a1, \i1, x16
	.endif
	.if \i2 >= 12
		.if _b2b_t == 0
			add	\a2, \a2, x16
		.else
			add	\a2, \a2, x17
		.endif
		.set _b2b_t, _b2b_t + 1
	.else
		B2B_ADD_REG \a2, \i2, x16
	.endif
	.if \i3 >= 12
		.if _b2b_t == 0
			add	\a3, \a3, x16
		.else
			add	\a3, \a3, x17
		.endif
	.else
		B2B_ADD_REG \a3, \i3, x16
	.endif
.endm

/* 4-way interleaved BLAKE2b half-round with add-m-before-b and preloaded m[12..15]. */
.macro B2B_HALF a0,b0,c0,d0, mx0,my0, a1,b1,c1,d1, mx1,my1, a2,b2,c2,d2, mx2,my2, a3,b3,c3,d3, mx3,my3
	B2B_PRE4 \mx0, \mx1, \mx2, \mx3
	B2B_ADD4 \a0, \mx0, \a1, \mx1, \a2, \mx2, \a3, \mx3
	add	\a0, \a0, \b0
	add	\a1, \a1, \b1
	add	\a2, \a2, \b2
	add	\a3, \a3, \b3
	eor	\d0, \d0, \a0
	eor	\d1, \d1, \a1
	eor	\d2, \d2, \a2
	eor	\d3, \d3, \a3
	ror	\d0, \d0, #32
	ror	\d1, \d1, #32
	ror	\d2, \d2, #32
	ror	\d3, \d3, #32

	B2B_PRE4 \my0, \my1, \my2, \my3
	add	\c0, \c0, \d0
	add	\c1, \c1, \d1
	add	\c2, \c2, \d2
	add	\c3, \c3, \d3
	B2B_ADD4 \a0, \my0, \a1, \my1, \a2, \my2, \a3, \my3
	eor	\b0, \b0, \c0
	eor	\b1, \b1, \c1
	eor	\b2, \b2, \c2
	eor	\b3, \b3, \c3
	ror	\b0, \b0, #24
	ror	\b1, \b1, #24
	ror	\b2, \b2, #24
	ror	\b3, \b3, #24

	add	\a0, \a0, \b0
	add	\a1, \a1, \b1
	add	\a2, \a2, \b2
	add	\a3, \a3, \b3
	eor	\d0, \d0, \a0
	eor	\d1, \d1, \a1
	eor	\d2, \d2, \a2
	eor	\d3, \d3, \a3
	ror	\d0, \d0, #16
	ror	\d1, \d1, #16
	ror	\d2, \d2, #16
	ror	\d3, \d3, #16

	add	\c0, \c0, \d0
	add	\c1, \c1, \d1
	add	\c2, \c2, \d2
	add	\c3, \c3, \d3
	eor	\b0, \b0, \c0
	eor	\b1, \b1, \c1
	eor	\b2, \b2, \c2
	eor	\b3, \b3, \c3
	ror	\b0, \b0, #63
	ror	\b1, \b1, #63
	ror	\b2, \b2, #63
	ror	\b3, \b3, #63
.endm

.macro B2B_ROUND s0,s1,s2,s3,s4,s5,s6,s7, s8,s9,s10,s11,s12,s13,s14,s15
	B2B_HALF x0,x4,x8,x12, \s0,\s1,  x1,x5,x9,x13, \s2,\s3,  x2,x6,x10,x14, \s4,\s5,  x3,x7,x11,x15, \s6,\s7
	B2B_HALF x0,x5,x10,x15, \s8,\s9, x1,x6,x11,x12, \s10,\s11, x2,x7,x8,x13, \s12,\s13, x3,x4,x9,x14, \s14,\s15
.endm

FUNC_START SYM(hw_blake2b_blocks_arm64_asm), 4
	cbz	x3, LSYM(b2b_done)

	sub	sp, sp, #256
	stp	x19, x20, [sp, #160]
	stp	x21, x22, [sp, #176]
	stp	x23, x24, [sp, #192]
	stp	x25, x26, [sp, #208]
	stp	x27, x28, [sp, #224]
	stp	x29, x30, [sp, #240]

	stp	x0, x1, [sp, #32]		/* h_ptr, t_ptr */
	stp	x2, x3, [sp, #48]		/* data, blocks */
	sxtw	x4, w4
	str	x4, [sp, #64]			/* last */

	ldp	x6, x7, [x1]			/* t[0], t[1] */
	cmp	w4, #0
	csetm	x8, ne				/* f0 = last ? ~0ULL : 0 */
	stp	x6, x7, [sp, #72]
	str	x8, [sp, #88]

	/* Copy h[0..7] to [sp + 96..159] */
	ldp	x9,  x10, [x0, #0]
	ldp	x11, x12, [x0, #16]
	ldp	x13, x14, [x0, #32]
	ldp	x15, x16, [x0, #48]
	stp	x9,  x10, [sp, #96]
	stp	x11, x12, [sp, #112]
	stp	x13, x14, [sp, #128]
	stp	x15, x16, [sp, #144]

	.p2align 4
LSYM(b2b_loop):
	ldr	x16, [sp, #64]			/* last */
	ldp	x12, x13, [sp, #72]		/* t0, t1 */
	cbnz	x16, LSYM(b2b_t_ready)
	adds	x12, x12, #128
	adc	x13, x13, xzr
	stp	x12, x13, [sp, #72]
LSYM(b2b_t_ready):
	ldr	x17, [sp, #48]			/* data */
	add	x16, x17, #128
	str	x16, [sp, #48]

	/* Load m[0..11] into x19..x30, m[12..15] to [sp, #0..24] */
	ldp	x19, x20, [x17, #0]
	ldp	x21, x22, [x17, #16]
	ldp	x23, x24, [x17, #32]
	ldp	x25, x26, [x17, #48]
	ldp	x27, x28, [x17, #64]
	ldp	x29, x30, [x17, #80]
	ldp	x14, x15, [x17, #96]
	stp	x14, x15, [sp, #0]
	ldp	x14, x15, [x17, #112]
	stp	x14, x15, [sp, #16]

	/* Initialize state v[0..7] = h[0..7], v[8..15] = IV[0..7] ^ {0,0,0,0,t0,t1,f0,0} */
	ldp	x0, x1, [sp, #96]
	ldp	x2, x3, [sp, #112]
	ldp	x4, x5, [sp, #128]
	ldp	x6, x7, [sp, #144]

	LOAD_ADDR x17, LSYM(b2b_iv)
	ldp	x8,  x9,  [x17, #0]
	ldp	x10, x11, [x17, #16]
	ldr	x16, [sp, #88]			/* f0 */
	ldp	x14, x15, [x17, #48]
	eor	x14, x14, x16
	ldp	x16, x17, [x17, #32]
	eor	x12, x16, x12
	eor	x13, x17, x13

	B2B_ROUND  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
	B2B_ROUND 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3
	B2B_ROUND 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4
	B2B_ROUND  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8
	B2B_ROUND  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13
	B2B_ROUND  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9
	B2B_ROUND 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11
	B2B_ROUND 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10
	B2B_ROUND  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5
	B2B_ROUND 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0
	B2B_ROUND  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
	B2B_ROUND 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3

	eor	x0, x0, x8
	eor	x1, x1, x9
	eor	x2, x2, x10
	eor	x3, x3, x11
	eor	x4, x4, x12
	eor	x5, x5, x13
	eor	x6, x6, x14
	eor	x7, x7, x15

	ldp	x16, x17, [sp, #96]
	eor	x0, x0, x16
	eor	x1, x1, x17
	stp	x0, x1, [sp, #96]
	ldp	x16, x17, [sp, #112]
	eor	x2, x2, x16
	eor	x3, x3, x17
	stp	x2, x3, [sp, #112]
	ldp	x16, x17, [sp, #128]
	eor	x4, x4, x16
	eor	x5, x5, x17
	stp	x4, x5, [sp, #128]
	ldp	x16, x17, [sp, #144]
	eor	x6, x6, x16
	eor	x7, x7, x17
	stp	x6, x7, [sp, #144]

	ldr	x16, [sp, #56]
	subs	x16, x16, #1
	str	x16, [sp, #56]
	b.ne	LSYM(b2b_loop)

	ldp	x0, x1, [sp, #32]
	ldp	x8,  x9,  [sp, #96]
	ldp	x10, x11, [sp, #112]
	ldp	x12, x13, [sp, #128]
	ldp	x14, x15, [sp, #144]
	stp	x8,  x9,  [x0, #0]
	stp	x10, x11, [x0, #16]
	stp	x12, x13, [x0, #32]
	stp	x14, x15, [x0, #48]
	ldp	x6, x7, [sp, #72]
	stp	x6, x7, [x1]

	ldp	x29, x30, [sp, #240]
	ldp	x27, x28, [sp, #224]
	ldp	x25, x26, [sp, #208]
	ldp	x23, x24, [sp, #192]
	ldp	x21, x22, [sp, #176]
	ldp	x19, x20, [sp, #160]
	add	sp, sp, #256
LSYM(b2b_done):
	ret
FUNC_END SYM(hw_blake2b_blocks_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(b2b_iv):
	.quad 0x6A09E667F3BCC908, 0xBB67AE8584CAA73B
	.quad 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1
	.quad 0x510E527FADE682D1, 0x9B05688C2B3E6C1F
	.quad 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
