/*
 * src/common/asm/chacha20_poly1305_arm64.S - NEON 4-way ChaCha20 + Poly1305 kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A ASIMD/NEON instructions only (constant-time, no secret branches or lookups).
 *
 * C declarations:
 *   void hw_chacha20_4blocks_neon_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out);
 *   void hw_chacha20_xor_neon_asm(const uint8_t key[32], uint32_t counter,
 *                                 const uint8_t nonce[12], const uint8_t *in,
 *                                 uint8_t *out, size_t len);
 *   void hw_poly1305_blocks_neon_asm(uint64_t h[5], const uint64_t r[5],
 *                                    const uint8_t *msg, size_t len);
 *   void hw_poly1305_neon_asm(const uint8_t key[32], const uint8_t *msg,
 *                             size_t len, uint8_t tag[16]);
 *
 * Runtime feature detection:
 *   Linux:  getauxval(AT_HWCAP) & HWCAP_ASIMD (mandatory on ARMv8-A AArch64).
 *   macOS:  Always available on Apple Silicon (sysctlbyname("hw.optional.neon")).
 *
 * Only caller-saved vector registers (v0..v7, v16..v31) are used; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* ChaCha20 4-way quarter-round on vector lanes (a, b, c, d).
 * v28 holds the byte-permute table for rotl32(x, 8); v27 is scratch. */
.macro CHACHA_QR4 a, b, c, d
	add	\a\().4s, \a\().4s, \b\().4s
	eor	\d\().16b, \d\().16b, \a\().16b
	rev32	\d\().8h, \d\().8h		/* rotl 16 */

	add	\c\().4s, \c\().4s, \d\().4s
	eor	\b\().16b, \b\().16b, \c\().16b
	shl	v27.4s, \b\().4s, #12		/* rotl 12 */
	sri	v27.4s, \b\().4s, #20
	mov	\b\().16b, v27.16b

	add	\a\().4s, \a\().4s, \b\().4s
	eor	\d\().16b, \d\().16b, \a\().16b
	tbl	\d\().16b, {\d\().16b}, v28.16b	/* rotl 8 */

	add	\c\().4s, \c\().4s, \d\().4s
	eor	\b\().16b, \b\().16b, \c\().16b
	shl	v27.4s, \b\().4s, #7		/* rotl 7 */
	sri	v27.4s, \b\().4s, #25
	mov	\b\().16b, v27.16b
.endm

/* Transpose 4x4 u32 matrix (a, b, c, d), XOR with in[+0,+64,+128,+192]+off, store to out.
 * Clobbers v24..v27, v29..v31. */
.macro CHACHA_TRANSPOSE_XOR a, b, c, d, off
	trn1	v24.4s, \a\().4s, \b\().4s
	trn2	v25.4s, \a\().4s, \b\().4s
	trn1	v26.4s, \c\().4s, \d\().4s
	trn2	v27.4s, \c\().4s, \d\().4s

	trn1	v29.2d, v24.2d, v26.2d		/* block 0 */
	ldr	q30, [x1, #(\off)]
	eor	v29.16b, v29.16b, v30.16b
	str	q29, [x2, #(\off)]

	trn1	v29.2d, v25.2d, v27.2d		/* block 1 */
	ldr	q30, [x1, #(64 + \off)]
	eor	v29.16b, v29.16b, v30.16b
	str	q29, [x2, #(64 + \off)]

	trn2	v29.2d, v24.2d, v26.2d		/* block 2 */
	ldr	q30, [x1, #(128 + \off)]
	eor	v29.16b, v29.16b, v30.16b
	str	q29, [x2, #(128 + \off)]

	trn2	v29.2d, v25.2d, v27.2d		/* block 3 */
	ldr	q30, [x1, #(192 + \off)]
	eor	v29.16b, v29.16b, v30.16b
	str	q29, [x2, #(192 + \off)]
.endm

/* Broadcast state word st[idx] into vector reg and add to reg. */
.macro CHACHA_ADD_ST reg, idx
	ld1r	{v24.4s}, [x3]
	add	x3, x3, #4
	add	\reg\().4s, \reg\().4s, v24.4s
.endm

/* --------------------------------------------------------------------------
 * void hw_chacha20_4blocks_neon_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out)
 *   x0 = st (16 x uint32_t), x1 = in (256B), x2 = out (256B)
 *   Computes 4 consecutive blocks starting at st[12], XORs into out.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_chacha20_4blocks_neon_asm), 4
	LOAD_ADDR x3, LSYM(cc_rot8_tbl)
	ldr	q28, [x3]
	LOAD_ADDR x3, LSYM(cc_ctr_inc)
	ldr	q29, [x3]		/* {0, 1, 2, 3} */

	/* Load & broadcast st[0..15] into v0..v7, v16..v23 */
	mov	x3, x0
	ld1r	{v0.4s}, [x3], #4
	ld1r	{v1.4s}, [x3], #4
	ld1r	{v2.4s}, [x3], #4
	ld1r	{v3.4s}, [x3], #4
	ld1r	{v4.4s}, [x3], #4
	ld1r	{v5.4s}, [x3], #4
	ld1r	{v6.4s}, [x3], #4
	ld1r	{v7.4s}, [x3], #4
	ld1r	{v16.4s}, [x3], #4
	ld1r	{v17.4s}, [x3], #4
	ld1r	{v18.4s}, [x3], #4
	ld1r	{v19.4s}, [x3], #4
	ld1r	{v20.4s}, [x3], #4
	add	v20.4s, v20.4s, v29.4s	/* counter + {0, 1, 2, 3} */
	ld1r	{v21.4s}, [x3], #4
	ld1r	{v22.4s}, [x3], #4
	ld1r	{v23.4s}, [x3]

	mov	w4, #10
	.p2align 4
LSYM(cc_round_loop):
	/* Column rounds */
	CHACHA_QR4 v0, v4, v16, v20
	CHACHA_QR4 v1, v5, v17, v21
	CHACHA_QR4 v2, v6, v18, v22
	CHACHA_QR4 v3, v7, v19, v23
	/* Diagonal rounds */
	CHACHA_QR4 v0, v5, v18, v23
	CHACHA_QR4 v1, v6, v19, v20
	CHACHA_QR4 v2, v7, v16, v21
	CHACHA_QR4 v3, v4, v17, v22
	subs	w4, w4, #1
	b.ne	LSYM(cc_round_loop)

	/* Feed-forward: x[i] += st[i] (with counter + {0, 1, 2, 3}) */
	mov	x3, x0
	CHACHA_ADD_ST v0, 0
	CHACHA_ADD_ST v1, 1
	CHACHA_ADD_ST v2, 2
	CHACHA_ADD_ST v3, 3
	CHACHA_ADD_ST v4, 4
	CHACHA_ADD_ST v5, 5
	CHACHA_ADD_ST v6, 6
	CHACHA_ADD_ST v7, 7
	CHACHA_ADD_ST v16, 8
	CHACHA_ADD_ST v17, 9
	CHACHA_ADD_ST v18, 10
	CHACHA_ADD_ST v19, 11
	CHACHA_ADD_ST v20, 12
	add	v20.4s, v20.4s, v29.4s
	CHACHA_ADD_ST v21, 13
	CHACHA_ADD_ST v22, 14
	CHACHA_ADD_ST v23, 15

	/* 4x4 transpose each row of state and XOR into out */
	CHACHA_TRANSPOSE_XOR v0,  v1,  v2,  v3,  0
	CHACHA_TRANSPOSE_XOR v4,  v5,  v6,  v7,  16
	CHACHA_TRANSPOSE_XOR v16, v17, v18, v19, 32
	CHACHA_TRANSPOSE_XOR v20, v21, v22, v23, 48
	ret
FUNC_END SYM(hw_chacha20_4blocks_neon_asm)

/* --------------------------------------------------------------------------
 * void hw_chacha20_xor_neon_asm(const uint8_t key[32], uint32_t counter,
 *                               const uint8_t nonce[12], const uint8_t *in,
 *                               uint8_t *out, size_t len)
 *   x0 = key, w1 = counter, x2 = nonce, x3 = in, x4 = out, x5 = len
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_chacha20_xor_neon_asm), 4
	cbz	x5, LSYM(ccx_ret_empty)

	sub	sp, sp, #384
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x29, x30, [sp, #32]
	/* [sp +  48..111]  st[16] (64 bytes)
	 * [sp + 112..367]  zero/tail scratch (256 bytes) */

	mov	x19, x3			/* in */
	mov	x20, x4			/* out */
	mov	x21, x5			/* len */
	add	x22, sp, #48		/* st */

	/* Initialize RFC 8439 ChaCha20 state constants */
	LOAD_ADDR x6, LSYM(cc_sigma)
	ldr	q0, [x6]
	str	q0, [x22, #0]
	ldp	q0, q1, [x0]
	stp	q0, q1, [x22, #16]
	str	w1, [x22, #48]
	ldr	x6, [x2]
	ldr	w7, [x2, #8]
	str	x6, [x22, #52]
	str	w7, [x22, #60]

LSYM(ccx_loop256):
	cmp	x21, #256
	b.lo	LSYM(ccx_tail)
	mov	x0, x22
	mov	x1, x19
	mov	x2, x20
	bl	SYM(hw_chacha20_4blocks_neon_asm)
	ldr	w6, [x22, #48]
	add	w6, w6, #4
	str	w6, [x22, #48]
	add	x19, x19, #256
	add	x20, x20, #256
	sub	x21, x21, #256
	b	LSYM(ccx_loop256)

LSYM(ccx_tail):
	cbz	x21, LSYM(ccx_done)
	/* Zero 256-byte scratch, copy rem bytes in, run 4-block kernel, copy rem bytes out */
	add	x6, sp, #112
	mov	x7, #16
LSYM(ccx_zloop):
	stp	xzr, xzr, [x6], #16
	subs	x7, x7, #1
	b.ne	LSYM(ccx_zloop)

	add	x6, sp, #112
	mov	x7, #0
LSYM(ccx_cloop):
	ldrb	w8, [x19, x7]
	strb	w8, [x6, x7]
	add	x7, x7, #1
	cmp	x7, x21
	b.lo	LSYM(ccx_cloop)

	mov	x0, x22
	mov	x1, x6
	mov	x2, x6
	bl	SYM(hw_chacha20_4blocks_neon_asm)

	add	x6, sp, #112
	mov	x7, #0
LSYM(ccx_oloop):
	ldrb	w8, [x6, x7]
	strb	w8, [x20, x7]
	add	x7, x7, #1
	cmp	x7, x21
	b.lo	LSYM(ccx_oloop)

LSYM(ccx_done):
	/* Wipe state and scratch before returning */
	add	x6, sp, #48
	mov	x7, #20
LSYM(ccx_wipe):
	stp	xzr, xzr, [x6], #16
	subs	x7, x7, #1
	b.ne	LSYM(ccx_wipe)

	ldp	x29, x30, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #384
LSYM(ccx_ret_empty):
	ret
FUNC_END SYM(hw_chacha20_xor_neon_asm)

/* --------------------------------------------------------------------------
 * Internal scalar 26-bit limb Poly1305 multiply-accumulate:
 *   h = (h + block) * r mod (2^130 - 5)
 * Inputs:  x0 = h[5] (uint64_t), x1 = r[5] (uint64_t)
 * Clobbers: x2..x17
 * -------------------------------------------------------------------------- */
	.text
	.p2align 4
LSYM(poly_mul_scalar):
	ldp	x2, x3, [x0, #0]	/* h0, h1 */
	ldp	x4, x5, [x0, #16]	/* h2, h3 */
	ldr	x6, [x0, #32]		/* h4 */
	ldp	x7, x8, [x1, #0]	/* r0, r1 */
	ldp	x9, x10, [x1, #16]	/* r2, r3 */
	ldr	x11, [x1, #32]		/* r4 */

	/* s[i] = 5 * r[i] for i = 1..4 */
	add	x12, x8, x8, lsl #2	/* s1 */
	add	x13, x9, x9, lsl #2	/* s2 */
	add	x14, x10, x10, lsl #2	/* s3 */
	add	x15, x11, x11, lsl #2	/* s4 */

	/* d0 = h0*r0 + h1*s4 + h2*s3 + h3*s2 + h4*s1 */
	mul	x16, x2, x7
	madd	x16, x3, x15, x16
	madd	x16, x4, x14, x16
	madd	x16, x5, x13, x16
	madd	x16, x6, x12, x16
	str	x16, [sp, #-48]!

	/* d1 = h0*r1 + h1*r0 + h2*s4 + h3*s3 + h4*s2 */
	mul	x16, x2, x8
	madd	x16, x3, x7, x16
	madd	x16, x4, x15, x16
	madd	x16, x5, x14, x16
	madd	x16, x6, x13, x16
	str	x16, [sp, #8]

	/* d2 = h0*r2 + h1*r1 + h2*r0 + h3*s4 + h4*s3 */
	mul	x16, x2, x9
	madd	x16, x3, x8, x16
	madd	x16, x4, x7, x16
	madd	x16, x5, x15, x16
	madd	x16, x6, x14, x16
	str	x16, [sp, #16]

	/* d3 = h0*r3 + h1*r2 + h2*r1 + h3*r0 + h4*s4 */
	mul	x16, x2, x10
	madd	x16, x3, x9, x16
	madd	x16, x4, x8, x16
	madd	x16, x5, x7, x16
	madd	x16, x6, x15, x16
	str	x16, [sp, #24]

	/* d4 = h0*r4 + h1*r3 + h2*r2 + h3*r1 + h4*r0 */
	mul	x16, x2, x11
	madd	x16, x3, x10, x16
	madd	x16, x4, x9, x16
	madd	x16, x5, x8, x16
	madd	x16, x6, x7, x16

	ldp	x2, x3, [sp, #0]
	ldp	x4, x5, [sp, #16]
	add	sp, sp, #48

	/* Partial carry propagation mod 2^130 - 5 */
	movz	x17, #0xffff
	movk	x17, #0x03ff, lsl #16	/* 0x3ffffff */
	add	x3, x3, x2, lsr #26
	and	x2, x2, x17
	add	x4, x4, x3, lsr #26
	and	x3, x3, x17
	add	x5, x5, x4, lsr #26
	and	x4, x4, x17
	add	x16, x16, x5, lsr #26
	and	x5, x5, x17
	lsr	x7, x16, #26
	add	x7, x7, x7, lsl #2	/* * 5 */
	add	x2, x2, x7
	and	x16, x16, x17
	add	x3, x3, x2, lsr #26
	and	x2, x2, x17

	stp	x2, x3, [x0, #0]
	stp	x4, x5, [x0, #16]
	str	x16, [x0, #32]
	ret

/* Multiply two 26-bit limb vectors: dst[5] = a[5] * b[5] mod (2^130 - 5).
 * Inputs: x0 = dst, x1 = a, x2 = b. Clobbers x3..x17. */
	.p2align 4
LSYM(poly_mul_pair):
	sub	sp, sp, #80
	stp	x0, x2, [sp, #0]
	ldp	x3, x4, [x1, #0]
	ldp	x5, x6, [x1, #16]
	ldr	x7, [x1, #32]
	add	x1, sp, #16
	stp	x3, x4, [x1, #0]
	stp	x5, x6, [x1, #16]
	str	x7, [x1, #32]
	mov	x0, x1
	mov	x1, x2
	stp	x29, x30, [sp, #64]
	bl	LSYM(poly_mul_scalar)
	ldp	x29, x30, [sp, #64]
	ldr	x0, [sp, #0]
	ldp	x3, x4, [sp, #16]
	ldp	x5, x6, [sp, #32]
	ldr	x7, [sp, #48]
	stp	x3, x4, [x0, #0]
	stp	x5, x6, [x0, #16]
	str	x7, [x0, #32]
	add	sp, sp, #80
	ret

/* --------------------------------------------------------------------------
 * NEON 2-lane multiply helper macro for 4-way Poly1305:
 *   d_lo, d_hi = sum of 5 umull/umlal pairs over 2x2d register pairs.
 * -------------------------------------------------------------------------- */
.macro POLY_DOT5 d, a0, a1, a2, a3, a4, b0, b1, b2, b3, b4
	umull	\d\().2d, \a0\().2s, \b0\().2s
	umlal	\d\().2d, \a1\().2s, \b1\().2s
	umlal	\d\().2d, \a2\().2s, \b2\().2s
	umlal	\d\().2d, \a3\().2s, \b3\().2s
	umlal	\d\().2d, \a4\().2s, \b4\().2s
.endm

/* --------------------------------------------------------------------------
 * void hw_poly1305_blocks_neon_asm(uint64_t h[5], const uint64_t r[5],
 *                                  const uint8_t *msg, size_t len)
 *   x0 = h[5], x1 = r[5], x2 = msg, x3 = len
 *   Processes floor(len / 16) full 16-byte blocks using 4-way NEON (2x2d umull/umlal)
 *   for 64-byte chunks and scalar 26-bit limb arithmetic for remaining 16B blocks.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_poly1305_blocks_neon_asm), 4
	cmp	x3, #16
	b.lo	LSYM(pb_ret_early)

	/* Stack layout (320 bytes, 16-byte aligned):
	 *   [sp +   0.. 31]  saved x19..x22
	 *   [sp +  32.. 47]  saved x29, x30
	 *   [sp +  48.. 87]  r2[5] (40B)
	 *   [sp +  88..127]  r3[5] (40B)
	 *   [sp + 128..167]  r4[5] (40B)
	 *   [sp + 176..215]  k_last[5] lane storage (unused, loaded via vec)
	 *   [sp + 176..255]  scalar/vec scratch (80B)
	 */
	sub	sp, sp, #272
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x29, x30, [sp, #32]

	mov	x19, x0			/* h */
	mov	x20, x1			/* r */
	mov	x21, x2			/* msg */
	mov	x22, x3			/* len */

	cmp	x22, #64
	b.lo	LSYM(pb_loop16)

	/* Compute r^2, r^3, r^4 mod (2^130 - 5) */
	add	x0, sp, #48		/* r2 = r * r */
	mov	x1, x20
	mov	x2, x20
	bl	LSYM(poly_mul_pair)

	add	x0, sp, #88		/* r3 = r2 * r */
	add	x1, sp, #48
	mov	x2, x20
	bl	LSYM(poly_mul_pair)

	add	x0, sp, #128		/* r4 = r2 * r2 */
	add	x1, sp, #48
	add	x2, sp, #48
	bl	LSYM(poly_mul_pair)

	/* Initialize 4-way accumulator lanes (a_lo = blocks {0, 2}, a_hi = blocks {1, 3})
	 * Put h into lane 0 of a_lo, zero other lanes. */
	movi	v0.2d, #0		/* a0_lo */
	movi	v1.2d, #0		/* a1_lo */
	movi	v2.2d, #0		/* a2_lo */
	movi	v3.2d, #0		/* a3_lo */
	movi	v4.2d, #0		/* a4_lo */
	movi	v5.2d, #0		/* a0_hi */
	movi	v6.2d, #0		/* a1_hi */
	movi	v7.2d, #0		/* a2_hi */
	movi	v16.2d, #0		/* a3_hi */
	movi	v17.2d, #0		/* a4_hi */

	ldr	d0, [x19, #0]
	ldr	d1, [x19, #8]
	ldr	d2, [x19, #16]
	ldr	d3, [x19, #24]
	ldr	d4, [x19, #32]

	/* Build 26-bit mask and hibit constants */
	movz	x4, #0xffff
	movk	x4, #0x03ff, lsl #16
	dup	v30.2d, x4		/* POLY_MASK = 0x3ffffff */
	mov	x4, #(1 << 24)
	dup	v31.2d, x4		/* 1 << 24 */

	/* Precompute r4 broadcast into v18..v22 (for non-final 4-block iterations) */
	add	x4, sp, #128
	ldp	x5, x6, [x4, #0]
	ldp	x7, x8, [x4, #16]
	ldr	x9, [x4, #32]

	.p2align 4
LSYM(pb_loop64):
	/* Select multiplier pair for this iteration:
	 *   non-final: k_lo = (r4, r4), k_hi = (r4, r4)
	 *   final:     k_lo = (r4, r2), k_hi = (r3, r1)
	 * Matching poly_v4_run lane order [block 0, block 2] and [block 1, block 3]. */
	cmp	x22, #128
	b.lo	LSYM(pb_load_final_k)

	/* Store r4 for lanes {0, 2} and {1, 3} into stack temp [sp + 176..255] */
	dup	v23.2s, w5
	dup	v24.2s, w6
	dup	v25.2s, w7
	dup	v26.2s, w8
	dup	v27.2s, w9
	add	x10, sp, #176
	str	d23, [x10, #0]
	str	d24, [x10, #8]
	str	d25, [x10, #16]
	str	d26, [x10, #24]
	str	d27, [x10, #32]
	str	d23, [x10, #40]
	str	d24, [x10, #48]
	str	d25, [x10, #56]
	str	d26, [x10, #64]
	str	d27, [x10, #72]
	b	LSYM(pb_load_blocks)

LSYM(pb_load_final_k):
	add	x10, sp, #176
	/* k_lo = (r4, r2) */
	add	x11, sp, #128
	add	x12, sp, #48
	ldr	w13, [x11, #0]
	ldr	w14, [x12, #0]
	stp	w13, w14, [x10, #0]
	ldr	w13, [x11, #8]
	ldr	w14, [x12, #8]
	stp	w13, w14, [x10, #8]
	ldr	w13, [x11, #16]
	ldr	w14, [x12, #16]
	stp	w13, w14, [x10, #16]
	ldr	w13, [x11, #24]
	ldr	w14, [x12, #24]
	stp	w13, w14, [x10, #24]
	ldr	w13, [x11, #32]
	ldr	w14, [x12, #32]
	stp	w13, w14, [x10, #32]
	/* k_hi = (r3, r1) */
	add	x11, sp, #88
	mov	x12, x20
	ldr	w13, [x11, #0]
	ldr	w14, [x12, #0]
	stp	w13, w14, [x10, #40]
	ldr	w13, [x11, #8]
	ldr	w14, [x12, #8]
	stp	w13, w14, [x10, #48]
	ldr	w13, [x11, #16]
	ldr	w14, [x12, #16]
	stp	w13, w14, [x10, #56]
	ldr	w13, [x11, #24]
	ldr	w14, [x12, #24]
	stp	w13, w14, [x10, #64]
	ldr	w13, [x11, #32]
	ldr	w14, [x12, #32]
	stp	w13, w14, [x10, #72]

LSYM(pb_load_blocks):
	/* Load 4 x 16B blocks and deinterleave into lo/hi 64-bit halves:
	 *   blocks 0, 2 -> v18 (lo), v19 (hi)
	 *   blocks 1, 3 -> v20 (lo), v21 (hi) */
	ldp	q22, q23, [x21, #0]	/* block 0, block 1 */
	ldp	q24, q25, [x21, #32]	/* block 2, block 3 */
	add	x21, x21, #64

	trn1	v18.2d, v22.2d, v24.2d	/* lo: [b0.lo, b2.lo] */
	trn2	v19.2d, v22.2d, v24.2d	/* hi: [b0.hi, b2.hi] */
	trn1	v20.2d, v23.2d, v25.2d	/* lo: [b1.lo, b3.lo] */
	trn2	v21.2d, v23.2d, v25.2d	/* hi: [b1.hi, b3.hi] */

	/* Add 5 x 26-bit limbs for pair {b0, b2} into v0..v4 */
	and	v22.16b, v18.16b, v30.16b
	add	v0.2d, v0.2d, v22.2d
	ushr	v22.2d, v18.2d, #26
	and	v22.16b, v22.16b, v30.16b
	add	v1.2d, v1.2d, v22.2d
	ushr	v22.2d, v18.2d, #52
	shl	v23.2d, v19.2d, #12
	orr	v22.16b, v22.16b, v23.16b
	and	v22.16b, v22.16b, v30.16b
	add	v2.2d, v2.2d, v22.2d
	ushr	v22.2d, v19.2d, #14
	and	v22.16b, v22.16b, v30.16b
	add	v3.2d, v3.2d, v22.2d
	ushr	v22.2d, v19.2d, #40
	orr	v22.16b, v22.16b, v31.16b
	add	v4.2d, v4.2d, v22.2d

	/* Add 5 x 26-bit limbs for pair {b1, b3} into v5..v7, v16, v17 */
	and	v22.16b, v20.16b, v30.16b
	add	v5.2d, v5.2d, v22.2d
	ushr	v22.2d, v20.2d, #26
	and	v22.16b, v22.16b, v30.16b
	add	v6.2d, v6.2d, v22.2d
	ushr	v22.2d, v20.2d, #52
	shl	v23.2d, v21.2d, #12
	orr	v22.16b, v22.16b, v23.16b
	and	v22.16b, v22.16b, v30.16b
	add	v7.2d, v7.2d, v22.2d
	ushr	v22.2d, v21.2d, #14
	and	v22.16b, v22.16b, v30.16b
	add	v16.2d, v16.2d, v22.2d
	ushr	v22.2d, v21.2d, #40
	orr	v22.16b, v22.16b, v31.16b
	add	v17.2d, v17.2d, v22.2d

	/* ---- Multiply pair {b0, b2} by k_lo (at [sp + 176]) ---- */
	add	x10, sp, #176
	xtn	v18.2s, v0.2d
	xtn	v19.2s, v1.2d
	xtn	v20.2s, v2.2d
	xtn	v21.2s, v3.2d
	xtn	v22.2s, v4.2d
	ldr	d23, [x10, #0]		/* k0 */
	ldr	d24, [x10, #8]		/* k1 */
	ldr	d25, [x10, #16]		/* k2 */
	ldr	d26, [x10, #24]		/* k3 */
	ldr	d27, [x10, #32]		/* k4 */
	/* s1..s4 = 5 * k1..k4 in .2s (fits < 2^29) */
	shl	v28.2s, v24.2s, #2
	add	v28.2s, v28.2s, v24.2s	/* s1 */
	shl	v29.2s, v25.2s, #2
	add	v29.2s, v29.2s, v25.2s	/* s2 */
	shl	v0.2s, v26.2s, #2
	add	v0.2s, v0.2s, v26.2s	/* s3 */
	shl	v1.2s, v27.2s, #2
	add	v1.2s, v1.2s, v27.2s	/* s4 */

	POLY_DOT5 v2, v18, v19, v20, v21, v22, v23, v1, v0, v29, v28	/* d0 */
	POLY_DOT5 v3, v18, v19, v20, v21, v22, v24, v23, v1, v0, v29	/* d1 */
	POLY_DOT5 v4, v18, v19, v20, v21, v22, v25, v24, v23, v1, v0	/* d2 */
	POLY_DOT5 v0, v18, v19, v20, v21, v22, v26, v25, v24, v23, v1	/* d3 */
	POLY_DOT5 v1, v18, v19, v20, v21, v22, v27, v26, v25, v24, v23	/* d4 */

	/* Carry propagate {b0, b2} mod 2^130 - 5 */
	ushr	v18.2d, v2.2d, #26
	and	v2.16b, v2.16b, v30.16b
	add	v3.2d, v3.2d, v18.2d
	ushr	v18.2d, v3.2d, #26
	and	v3.16b, v3.16b, v30.16b
	add	v4.2d, v4.2d, v18.2d
	ushr	v18.2d, v4.2d, #26
	and	v4.16b, v4.16b, v30.16b
	add	v0.2d, v0.2d, v18.2d
	ushr	v18.2d, v0.2d, #26
	and	v0.16b, v0.16b, v30.16b
	add	v1.2d, v1.2d, v18.2d
	ushr	v18.2d, v1.2d, #26
	and	v1.16b, v1.16b, v30.16b
	shl	v19.2d, v18.2d, #2
	add	v18.2d, v18.2d, v19.2d	/* * 5 */
	add	v2.2d, v2.2d, v18.2d
	ushr	v18.2d, v2.2d, #26
	and	v2.16b, v2.16b, v30.16b
	add	v3.2d, v3.2d, v18.2d
	/* Move back to v0..v4 */
	mov	v18.16b, v0.16b
	mov	v19.16b, v1.16b
	mov	v0.16b, v2.16b
	mov	v1.16b, v3.16b
	mov	v2.16b, v4.16b
	mov	v3.16b, v18.16b
	mov	v4.16b, v19.16b

	/* ---- Multiply pair {b1, b3} by k_hi (at [sp + 216]) ---- */
	xtn	v18.2s, v5.2d
	xtn	v19.2s, v6.2d
	xtn	v20.2s, v7.2d
	xtn	v21.2s, v16.2d
	xtn	v22.2s, v17.2d
	ldr	d23, [x10, #40]		/* k0 */
	ldr	d24, [x10, #48]		/* k1 */
	ldr	d25, [x10, #56]		/* k2 */
	ldr	d26, [x10, #64]		/* k3 */
	ldr	d27, [x10, #72]		/* k4 */
	shl	v28.2s, v24.2s, #2
	add	v28.2s, v28.2s, v24.2s	/* s1 */
	shl	v29.2s, v25.2s, #2
	add	v29.2s, v29.2s, v25.2s	/* s2 */
	shl	v5.2s, v26.2s, #2
	add	v5.2s, v5.2s, v26.2s	/* s3 */
	shl	v6.2s, v27.2s, #2
	add	v6.2s, v6.2s, v27.2s	/* s4 */

	POLY_DOT5 v7,  v18, v19, v20, v21, v22, v23, v6, v5, v29, v28	/* d0 */
	POLY_DOT5 v16, v18, v19, v20, v21, v22, v24, v23, v6, v5, v29	/* d1 */
	POLY_DOT5 v17, v18, v19, v20, v21, v22, v25, v24, v23, v6, v5	/* d2 */
	POLY_DOT5 v5,  v18, v19, v20, v21, v22, v26, v25, v24, v23, v6	/* d3 */
	POLY_DOT5 v6,  v18, v19, v20, v21, v22, v27, v26, v25, v24, v23	/* d4 */

	/* Carry propagate {b1, b3} mod 2^130 - 5 */
	ushr	v18.2d, v7.2d, #26
	and	v7.16b, v7.16b, v30.16b
	add	v16.2d, v16.2d, v18.2d
	ushr	v18.2d, v16.2d, #26
	and	v16.16b, v16.16b, v30.16b
	add	v17.2d, v17.2d, v18.2d
	ushr	v18.2d, v17.2d, #26
	and	v17.16b, v17.16b, v30.16b
	add	v5.2d, v5.2d, v18.2d
	ushr	v18.2d, v5.2d, #26
	and	v5.16b, v5.16b, v30.16b
	add	v6.2d, v6.2d, v18.2d
	ushr	v18.2d, v6.2d, #26
	and	v6.16b, v6.16b, v30.16b
	shl	v19.2d, v18.2d, #2
	add	v18.2d, v18.2d, v19.2d	/* * 5 */
	add	v7.2d, v7.2d, v18.2d
	ushr	v18.2d, v7.2d, #26
	and	v7.16b, v7.16b, v30.16b
	add	v16.2d, v16.2d, v18.2d
	/* Move back to v5, v6, v7, v16, v17 */
	mov	v18.16b, v5.16b
	mov	v19.16b, v6.16b
	mov	v5.16b, v7.16b
	mov	v6.16b, v16.16b
	mov	v7.16b, v17.16b
	mov	v16.16b, v18.16b
	mov	v17.16b, v19.16b

	/* Reload r4 scalar limbs from stack for next iteration check */
	sub	x22, x22, #64
	cmp	x22, #64
	b.lo	LSYM(pb_reduce_lanes)
	add	x4, sp, #128
	ldp	x5, x6, [x4, #0]
	ldp	x7, x8, [x4, #16]
	ldr	x9, [x4, #32]
	b	LSYM(pb_loop64)

LSYM(pb_reduce_lanes):
	/* Sum all 4 lanes back into scalar h[0..4] */
	add	v0.2d, v0.2d, v5.2d
	add	v1.2d, v1.2d, v6.2d
	add	v2.2d, v2.2d, v7.2d
	add	v3.2d, v3.2d, v16.2d
	add	v4.2d, v4.2d, v17.2d

	addp	d0, v0.2d
	addp	d1, v1.2d
	addp	d2, v2.2d
	addp	d3, v3.2d
	addp	d4, v4.2d

	fmov	x4, d0
	fmov	x5, d1
	fmov	x6, d2
	fmov	x7, d3
	fmov	x8, d4

	movz	x9, #0xffff
	movk	x9, #0x03ff, lsl #16
	add	x5, x5, x4, lsr #26
	and	x4, x4, x9
	add	x6, x6, x5, lsr #26
	and	x5, x5, x9
	add	x7, x7, x6, lsr #26
	and	x6, x6, x9
	add	x8, x8, x7, lsr #26
	and	x7, x7, x9
	lsr	x10, x8, #26
	add	x10, x10, x10, lsl #2
	add	x4, x4, x10
	and	x8, x8, x9
	add	x5, x5, x4, lsr #26
	and	x4, x4, x9
	stp	x4, x5, [x19, #0]
	stp	x6, x7, [x19, #16]
	str	x8, [x19, #32]

LSYM(pb_loop16):
	cmp	x22, #16
	b.lo	LSYM(pb_done)

	ldp	x4, x5, [x21], #16
	movz	x9, #0xffff
	movk	x9, #0x03ff, lsl #16
	ldp	x6, x7, [x19, #0]
	ldp	x8, x10, [x19, #16]
	ldr	x11, [x19, #32]

	and	x12, x4, x9
	add	x6, x6, x12
	lsr	x12, x4, #26
	and	x12, x12, x9
	add	x7, x7, x12
	lsr	x12, x4, #52
	orr	x12, x12, x5, lsl #12
	and	x12, x12, x9
	add	x8, x8, x12
	lsr	x12, x5, #14
	and	x12, x12, x9
	add	x10, x10, x12
	lsr	x12, x5, #40
	orr	x12, x12, #(1 << 24)
	add	x11, x11, x12

	stp	x6, x7, [x19, #0]
	stp	x8, x10, [x19, #16]
	str	x11, [x19, #32]

	mov	x0, x19
	mov	x1, x20
	bl	LSYM(poly_mul_scalar)
	sub	x22, x22, #16
	b	LSYM(pb_loop16)

LSYM(pb_done):
	/* Wipe r2, r3, r4 and vector multiplier scratch on stack */
	add	x4, sp, #48
	mov	x5, #13
LSYM(pb_wipe):
	stp	xzr, xzr, [x4], #16
	subs	x5, x5, #1
	b.ne	LSYM(pb_wipe)

	ldp	x29, x30, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #272
LSYM(pb_ret_early):
	ret
FUNC_END SYM(hw_poly1305_blocks_neon_asm)

/* --------------------------------------------------------------------------
 * void hw_poly1305_neon_asm(const uint8_t key[32], const uint8_t *msg,
 *                           size_t len, uint8_t tag[16])
 *   x0 = key, x1 = msg, x2 = len, x3 = tag
 *   Full RFC 8439 Poly1305 authenticator using NEON 4-way block processing.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_poly1305_neon_asm), 4
	sub	sp, sp, #176
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x29, x30, [sp, #32]
	/* [sp +  48.. 87]  h[5] (40B)
	 * [sp +  88..127]  r[5] (40B)
	 * [sp + 128..143]  s (16B)
	 * [sp + 144..159]  tail block (16B) */

	mov	x19, x0			/* key */
	mov	x20, x1			/* msg */
	mov	x21, x2			/* len */
	mov	x22, x3			/* tag */

	/* Clamp r per RFC 8439 */
	ldp	x4, x5, [x19, #0]
	movz	x6, #0xffff
	movk	x6, #0x0fff, lsl #16
	movk	x6, #0xfffc, lsl #32
	movk	x6, #0x0fff, lsl #48
	and	x4, x4, x6
	movz	x6, #0xfffc
	movk	x6, #0x0fff, lsl #16
	movk	x6, #0xfffc, lsl #32
	movk	x6, #0x0fff, lsl #48
	and	x5, x5, x6

	/* Unpack r into 5 x 26-bit limbs */
	movz	x6, #0xffff
	movk	x6, #0x03ff, lsl #16
	add	x7, sp, #88
	and	x8, x4, x6
	lsr	x9, x4, #26
	and	x9, x9, x6
	lsr	x10, x4, #52
	orr	x10, x10, x5, lsl #12
	and	x10, x10, x6
	lsr	x11, x5, #14
	and	x11, x11, x6
	lsr	x12, x5, #40
	stp	x8, x9, [x7, #0]
	stp	x10, x11, [x7, #16]
	str	x12, [x7, #32]

	/* Zero h[5] */
	add	x8, sp, #48
	stp	xzr, xzr, [x8, #0]
	stp	xzr, xzr, [x8, #16]
	str	xzr, [x8, #32]

	/* Save pad key s = key[16..31] */
	ldp	x4, x5, [x19, #16]
	stp	x4, x5, [sp, #128]

	/* Process all full 16-byte blocks via NEON 4-way kernel */
	and	x4, x21, #~15
	cbz	x4, LSYM(p_tail)
	mov	x0, x8
	mov	x1, x7
	mov	x2, x20
	mov	x3, x4
	bl	SYM(hw_poly1305_blocks_neon_asm)

LSYM(p_tail):
	and	x4, x21, #15
	cbz	x4, LSYM(p_final)
	and	x5, x21, #~15
	add	x5, x20, x5		/* start of tail bytes */
	add	x6, sp, #144
	stp	xzr, xzr, [x6]
	mov	x7, #0
LSYM(p_tcopy):
	ldrb	w8, [x5, x7]
	strb	w8, [x6, x7]
	add	x7, x7, #1
	cmp	x7, x4
	b.lo	LSYM(p_tcopy)
	mov	w8, #1
	strb	w8, [x6, x4]		/* RFC 8439 sentinel 0x01 byte */

	ldp	x4, x5, [x6]
	movz	x9, #0xffff
	movk	x9, #0x03ff, lsl #16
	add	x0, sp, #48
	ldp	x6, x7, [x0, #0]
	ldp	x8, x10, [x0, #16]
	ldr	x11, [x0, #32]
	and	x12, x4, x9
	add	x6, x6, x12
	lsr	x12, x4, #26
	and	x12, x12, x9
	add	x7, x7, x12
	lsr	x12, x4, #52
	orr	x12, x12, x5, lsl #12
	and	x12, x12, x9
	add	x8, x8, x12
	lsr	x12, x5, #14
	and	x12, x12, x9
	add	x10, x10, x12
	lsr	x12, x5, #40
	add	x11, x11, x12
	stp	x6, x7, [x0, #0]
	stp	x8, x10, [x0, #16]
	str	x11, [x0, #32]
	add	x1, sp, #88
	bl	LSYM(poly_mul_scalar)

LSYM(p_final):
	/* Full carry propagation + constant-time conditional subtract p = 2^130 - 5 */
	add	x0, sp, #48
	ldp	x4, x5, [x0, #0]
	ldp	x6, x7, [x0, #16]
	ldr	x8, [x0, #32]
	movz	x9, #0xffff
	movk	x9, #0x03ff, lsl #16

	add	x5, x5, x4, lsr #26
	and	x4, x4, x9
	add	x6, x6, x5, lsr #26
	and	x5, x5, x9
	add	x7, x7, x6, lsr #26
	and	x6, x6, x9
	add	x8, x8, x7, lsr #26
	and	x7, x7, x9
	lsr	x10, x8, #26
	add	x10, x10, x10, lsl #2
	add	x4, x4, x10
	and	x8, x8, x9
	add	x5, x5, x4, lsr #26
	and	x4, x4, x9

	/* Compute g = h + 5 - 2^130 (bit 26 of g4 indicates h >= p) */
	add	x10, x4, #5
	lsr	x15, x10, #26
	and	x10, x10, x9
	add	x11, x5, x15
	lsr	x15, x11, #26
	and	x11, x11, x9
	add	x12, x6, x15
	lsr	x15, x12, #26
	and	x12, x12, x9
	add	x13, x7, x15
	lsr	x15, x13, #26
	and	x13, x13, x9
	add	x14, x8, x15
	tst	x14, #(1 << 26)
	csel	x4, x10, x4, ne
	csel	x5, x11, x5, ne
	csel	x6, x12, x6, ne
	csel	x7, x13, x7, ne
	and	x14, x14, x9
	csel	x8, x14, x8, ne

	/* Pack 5 x 26-bit limbs into 128-bit little-endian (lo=x10, hi=x11) */
	orr	x10, x4, x5, lsl #26
	orr	x10, x10, x6, lsl #52
	lsr	x11, x6, #12
	orr	x11, x11, x7, lsl #14
	orr	x11, x11, x8, lsl #40

	/* Add one-time pad s mod 2^128 and store tag */
	ldp	x4, x5, [sp, #128]
	adds	x10, x10, x4
	adc	x11, x11, x5
	stp	x10, x11, [x22]

	/* Wipe stack workspace */
	add	x4, sp, #48
	mov	x5, #7
LSYM(p_wipe):
	stp	xzr, xzr, [x4], #16
	subs	x5, x5, #1
	b.ne	LSYM(p_wipe)

	ldp	x29, x30, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #176
	ret
FUNC_END SYM(hw_poly1305_neon_asm)

RODATA_SECTION
	.p2align 4
LSYM(cc_sigma):
	.word 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574
LSYM(cc_ctr_inc):
	.word 0, 1, 2, 3
LSYM(cc_rot8_tbl):
	.byte 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
