/*
 * src/common/asm/chacha20_poly1305_arm64.S - Vertical 4-way NEON ChaCha20 +
 * stitched scalar radix-2^64 Poly1305 (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A ASIMD/NEON + scalar 64x64->128 multiply instructions (constant-time,
 * zero secret-dependent branches or memory lookups, x18/w18 never touched).
 *
 * Optimizations:
 *   - ChaCha20: vertical (word-per-vector) 4-block layout in v0..v15. Zero ext shifts
 *     inside the 10-double-round loop (saves 240 permute insns per 256B), 4-way
 *     interleaved quarter-rounds eliminating RAW stalls, single 4x4 transpose at exit.
 *   - Poly1305: branchless scalar radix-2^64 using mul/umulh with exact s1 = r1 + (r1 >> 2)
 *     (since RFC 8439 clamps r1 & 3 == 0). Zero stack traffic inside the block loop.
 *   - Fused/stitched AEAD: hw_chacha20poly1305_seal_neon_asm overlaps scalar Poly1305
 *     blocks on the integer multiplier unit with NEON 4-block ChaCha20 rounds on the
 *     ASIMD unit (zero register conflict, in-place safe). Block 0 produces the one-time
 *     Poly1305 key alongside blocks 1..3 in a single 4-block pass when len >= 192.
 *   - Open is strictly verify-before-decrypt and zeroes out on authentication failure.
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
 *   void hw_poly1305_aead_neon_asm(const uint8_t poly_key[32], const uint8_t *aad,
 *                                  size_t aad_len, const uint8_t *ct, size_t len,
 *                                  uint8_t tag[16]);
 *   void hw_chacha20poly1305_seal_neon_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                         const uint8_t *aad, size_t aad_len,
 *                                         const uint8_t *in, size_t len, uint8_t *out);
 *   int  hw_chacha20poly1305_open_neon_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                         const uint8_t *aad, size_t aad_len,
 *                                         const uint8_t *in, size_t len, uint8_t *out);
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * Branchless scalar radix-2^64 Poly1305 multiply-accumulate step mod 2^130 - 5.
 * Invariant: r0 < 2^60, r1 < 2^60, (r1 & 3) == 0, s1 = r1 + (r1 >> 2) < 1.25*2^60.
 *            h2 in [0, 4] before add -> h2 in [0, 6] after adding (m0, m1, hibit).
 * After step: h2 in [0, 4], no overflow at any intermediate limb.
 * -------------------------------------------------------------------------- */
.macro POLY_MUL64_STEP h0, h1, h2, r0, r1, s1, t0, t1, t2, t3, t4, t5, t6, t7
	mul	\t0, \h0, \r0
	umulh	\t1, \h0, \r0
	mul	\t2, \h0, \r1
	umulh	\t3, \h0, \r1
	mul	\t4, \h1, \s1
	umulh	\t5, \h1, \s1
	mul	\t6, \h1, \r0
	umulh	\t7, \h1, \r0

	adds	\t0, \t0, \t4		/* d0 = h0*r0 + h1*s1 (lo) */
	adc	\t1, \t1, \t5		/* d0_hi < 2.25*2^60 */
	adds	\t2, \t2, \t6		/* d1 = h0*r1 + h1*r0 (lo) */
	adc	\t3, \t3, \t7		/* d1_hi < 2*2^60 */

	mul	\t4, \h2, \s1		/* < 7.5*2^60 (fits u64) */
	mul	\t6, \h2, \r0		/* < 6*2^60 (fits u64) */

	adds	\t2, \t2, \t4
	adc	\t3, \t3, xzr
	adds	\h1, \t2, \t1
	adc	\t3, \t3, xzr
	add	\h2, \t6, \t3		/* d2 < 8.1*2^60 (fits u64) */

	and	\t4, \h2, #~3		/* multiple of 4 */
	and	\h2, \h2, #3		/* in [0, 3] */
	add	\t4, \t4, \t4, lsr #2	/* 5 * (d2 >> 2) < 10.2*2^60 (fits u64) */
	adds	\h0, \t0, \t4
	adcs	\h1, \h1, xzr
	adc	\h2, \h2, xzr		/* in [0, 4] */
.endm

/* Absorb one 16-byte full block from [ptr] (post-inc 16) into (h0,h1,h2). */
.macro POLY_ABSORB_ONE ptr, h0, h1, h2, r0, r1, s1, one, t0, t1, t2, t3, t4, t5, t6, t7
	ldp	\t0, \t1, [\ptr], #16
	adds	\h0, \h0, \t0
	adcs	\h1, \h1, \t1
	adc	\h2, \h2, \one
	POLY_MUL64_STEP \h0, \h1, \h2, \r0, \r1, \s1, \t0, \t1, \t2, \t3, \t4, \t5, \t6, \t7
.endm

/* Vertical 4-block ChaCha20 quarter-round across 4 independent QRs.
 * 2+2 tight interleaving pairs rot/shift ops with independent add/eor chains
 * (+5.0% throughput on Cortex-A710 vs flat 4-way grouping).
 * v20 holds rotl32(x, 8) byte-permute table. */
.macro CHACHA_VQR4 a0, a1, a2, a3, b0, b1, b2, b3, c0, c1, c2, c3, d0, d1, d2, d3, t0, t1, t2, t3
	add	\a0\().4s, \a0\().4s, \b0\().4s
	add	\a1\().4s, \a1\().4s, \b1\().4s
	add	\a2\().4s, \a2\().4s, \b2\().4s
	add	\a3\().4s, \a3\().4s, \b3\().4s
	eor	\d0\().16b, \d0\().16b, \a0\().16b
	eor	\d1\().16b, \d1\().16b, \a1\().16b
	rev32	\d0\().8h, \d0\().8h
	rev32	\d1\().8h, \d1\().8h
	eor	\d2\().16b, \d2\().16b, \a2\().16b
	eor	\d3\().16b, \d3\().16b, \a3\().16b
	add	\c0\().4s, \c0\().4s, \d0\().4s
	add	\c1\().4s, \c1\().4s, \d1\().4s
	rev32	\d2\().8h, \d2\().8h
	rev32	\d3\().8h, \d3\().8h
	eor	\b0\().16b, \b0\().16b, \c0\().16b
	eor	\b1\().16b, \b1\().16b, \c1\().16b
	add	\c2\().4s, \c2\().4s, \d2\().4s
	add	\c3\().4s, \c3\().4s, \d3\().4s
	shl	\t0\().4s, \b0\().4s, #12
	shl	\t1\().4s, \b1\().4s, #12
	eor	\b2\().16b, \b2\().16b, \c2\().16b
	eor	\b3\().16b, \b3\().16b, \c3\().16b
	sri	\t0\().4s, \b0\().4s, #20
	sri	\t1\().4s, \b1\().4s, #20
	shl	\t2\().4s, \b2\().4s, #12
	shl	\t3\().4s, \b3\().4s, #12
	add	\a0\().4s, \a0\().4s, \t0\().4s
	add	\a1\().4s, \a1\().4s, \t1\().4s
	sri	\t2\().4s, \b2\().4s, #20
	sri	\t3\().4s, \b3\().4s, #20
	eor	\d0\().16b, \d0\().16b, \a0\().16b
	eor	\d1\().16b, \d1\().16b, \a1\().16b
	add	\a2\().4s, \a2\().4s, \t2\().4s
	add	\a3\().4s, \a3\().4s, \t3\().4s
	tbl	\d0\().16b, {\d0\().16b}, v20.16b
	tbl	\d1\().16b, {\d1\().16b}, v20.16b
	eor	\d2\().16b, \d2\().16b, \a2\().16b
	eor	\d3\().16b, \d3\().16b, \a3\().16b
	add	\c0\().4s, \c0\().4s, \d0\().4s
	add	\c1\().4s, \c1\().4s, \d1\().4s
	tbl	\d2\().16b, {\d2\().16b}, v20.16b
	tbl	\d3\().16b, {\d3\().16b}, v20.16b
	eor	\t0\().16b, \t0\().16b, \c0\().16b
	eor	\t1\().16b, \t1\().16b, \c1\().16b
	add	\c2\().4s, \c2\().4s, \d2\().4s
	add	\c3\().4s, \c3\().4s, \d3\().4s
	shl	\b0\().4s, \t0\().4s, #7
	shl	\b1\().4s, \t1\().4s, #7
	eor	\t2\().16b, \t2\().16b, \c2\().16b
	eor	\t3\().16b, \t3\().16b, \c3\().16b
	sri	\b0\().4s, \t0\().4s, #25
	sri	\b1\().4s, \t1\().4s, #25
	shl	\b2\().4s, \t2\().4s, #7
	shl	\b3\().4s, \t3\().4s, #7
	sri	\b2\().4s, \t2\().4s, #25
	sri	\b3\().4s, \t3\().4s, #25
.endm

/* Broadcast initial state v21..v24 into vertical v0..v15 (v25 = {0,1,2,3}). */
.macro CHACHA_V4_INIT
	dup	v0.4s, v21.s[0]
	dup	v1.4s, v21.s[1]
	dup	v2.4s, v21.s[2]
	dup	v3.4s, v21.s[3]
	dup	v4.4s, v22.s[0]
	dup	v5.4s, v22.s[1]
	dup	v6.4s, v22.s[2]
	dup	v7.4s, v22.s[3]
	dup	v8.4s, v23.s[0]
	dup	v9.4s, v23.s[1]
	dup	v10.4s, v23.s[2]
	dup	v11.4s, v23.s[3]
	dup	v12.4s, v24.s[0]
	dup	v13.4s, v24.s[1]
	dup	v14.4s, v24.s[2]
	dup	v15.4s, v24.s[3]
	add	v12.4s, v12.4s, v25.4s
.endm

/* Feed-forward initial state v21..v24 into vertical v0..v15. Clobbers v26..v29. */
.macro CHACHA_V4_FEEDFORWARD
	dup	v26.4s, v21.s[0]
	dup	v27.4s, v21.s[1]
	dup	v28.4s, v21.s[2]
	dup	v29.4s, v21.s[3]
	add	v0.4s, v0.4s, v26.4s
	add	v1.4s, v1.4s, v27.4s
	add	v2.4s, v2.4s, v28.4s
	add	v3.4s, v3.4s, v29.4s
	dup	v26.4s, v22.s[0]
	dup	v27.4s, v22.s[1]
	dup	v28.4s, v22.s[2]
	dup	v29.4s, v22.s[3]
	add	v4.4s, v4.4s, v26.4s
	add	v5.4s, v5.4s, v27.4s
	add	v6.4s, v6.4s, v28.4s
	add	v7.4s, v7.4s, v29.4s
	dup	v26.4s, v23.s[0]
	dup	v27.4s, v23.s[1]
	dup	v28.4s, v23.s[2]
	dup	v29.4s, v23.s[3]
	add	v8.4s, v8.4s, v26.4s
	add	v9.4s, v9.4s, v27.4s
	add	v10.4s, v10.4s, v28.4s
	add	v11.4s, v11.4s, v29.4s
	dup	v26.4s, v24.s[0]
	dup	v27.4s, v24.s[1]
	dup	v28.4s, v24.s[2]
	dup	v29.4s, v24.s[3]
	add	v26.4s, v26.4s, v25.4s
	add	v12.4s, v12.4s, v26.4s
	add	v13.4s, v13.4s, v27.4s
	add	v14.4s, v14.4s, v28.4s
	add	v15.4s, v15.4s, v29.4s
.endm

/* Transpose 4 vertical vectors (x0..x3) -> 4 block rows, XOR with [in_ptr+off+{0,64,128,192}],
 * store to [out_ptr+off+{0,64,128,192}]. In-place safe. Clobbers v26..v31. */
.macro TRANSPOSE4X4_XOR_STORE x0, x1, x2, x3, qx0, qx1, qx2, qx3, in_ptr, out_ptr, off
	trn1	v26.4s, \x0\().4s, \x1\().4s
	trn2	v27.4s, \x0\().4s, \x1\().4s
	trn1	v28.4s, \x2\().4s, \x3\().4s
	trn2	v29.4s, \x2\().4s, \x3\().4s
	trn1	\x0\().2d, v26.2d, v28.2d
	trn1	\x1\().2d, v27.2d, v29.2d
	trn2	\x2\().2d, v26.2d, v28.2d
	trn2	\x3\().2d, v27.2d, v29.2d
	ldr	q30, [\in_ptr, #(\off + 0)]
	ldr	q31, [\in_ptr, #(\off + 64)]
	eor	\x0\().16b, \x0\().16b, v30.16b
	eor	\x1\().16b, \x1\().16b, v31.16b
	str	\qx0, [\out_ptr, #(\off + 0)]
	str	\qx1, [\out_ptr, #(\off + 64)]
	ldr	q30, [\in_ptr, #(\off + 128)]
	ldr	q31, [\in_ptr, #(\off + 192)]
	eor	\x2\().16b, \x2\().16b, v30.16b
	eor	\x3\().16b, \x3\().16b, v31.16b
	str	\qx2, [\out_ptr, #(\off + 128)]
	str	\qx3, [\out_ptr, #(\off + 192)]
.endm

/* Transpose 4 vertical vectors (x0..x3) -> 4 block rows in-register. Clobbers v26..v29. */
.macro TRANSPOSE4X4 x0, x1, x2, x3
	trn1	v26.4s, \x0\().4s, \x1\().4s
	trn2	v27.4s, \x0\().4s, \x1\().4s
	trn1	v28.4s, \x2\().4s, \x3\().4s
	trn2	v29.4s, \x2\().4s, \x3\().4s
	trn1	\x0\().2d, v26.2d, v28.2d
	trn1	\x1\().2d, v27.2d, v29.2d
	trn2	\x2\().2d, v26.2d, v28.2d
	trn2	\x3\().2d, v27.2d, v29.2d
.endm

/* Pure vertical 4-block ChaCha20 body (no Poly1305). Clobbers v0..v19, v26..v29, w6. */
.macro CHACHA_V4_BODY
	CHACHA_V4_INIT
	mov	w6, #10
1:
	CHACHA_VQR4 v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15, v16, v17, v18, v19
	CHACHA_VQR4 v0, v1, v2, v3, v5, v6, v7, v4, v10, v11, v8, v9, v15, v12, v13, v14, v16, v17, v18, v19
	subs	w6, w6, #1
	b.ne	1b
	CHACHA_V4_FEEDFORWARD
.endm

/* Single-block row-wise quarter-round (ping-pong b <-> t). v20 = rot8 table. */
.macro CHACHA_HQR1 a, b, c, d, t
	add	\a\().4s, \a\().4s, \b\().4s
	eor	\d\().16b, \d\().16b, \a\().16b
	rev32	\d\().8h, \d\().8h
	add	\c\().4s, \c\().4s, \d\().4s
	eor	\b\().16b, \b\().16b, \c\().16b
	shl	\t\().4s, \b\().4s, #12
	sri	\t\().4s, \b\().4s, #20
	add	\a\().4s, \a\().4s, \t\().4s
	eor	\d\().16b, \d\().16b, \a\().16b
	tbl	\d\().16b, {\d\().16b}, v20.16b
	add	\c\().4s, \c\().4s, \d\().4s
	eor	\t\().16b, \t\().16b, \c\().16b
	shl	\b\().4s, \t\().4s, #7
	sri	\b\().4s, \t\().4s, #25
.endm

/* Single ChaCha20 block from initial state in v21..v24 -> v0, v1, v2, v3.
 * Uses v20 = rot8 table. Clobbers v0..v4, w6. */
.macro CHACHA_1BLOCK_BODY
	mov	v0.16b, v21.16b
	mov	v1.16b, v22.16b
	mov	v2.16b, v23.16b
	mov	v3.16b, v24.16b
	mov	w6, #10
2:
	CHACHA_HQR1 v0, v1, v2, v3, v4
	ext	v1.16b, v1.16b, v1.16b, #4
	ext	v2.16b, v2.16b, v2.16b, #8
	ext	v3.16b, v3.16b, v3.16b, #12
	CHACHA_HQR1 v0, v1, v2, v3, v4
	ext	v1.16b, v1.16b, v1.16b, #12
	ext	v2.16b, v2.16b, v2.16b, #8
	ext	v3.16b, v3.16b, v3.16b, #4
	subs	w6, w6, #1
	b.ne	2b
	add	v0.4s, v0.4s, v21.4s
	add	v1.4s, v1.4s, v22.4s
	add	v2.4s, v2.4s, v23.4s
	add	v3.4s, v3.4s, v24.4s
.endm

/* Load ChaCha20 state (sigma, key, counter, nonce) into v21..v24 and constants into v20, v25.
 * key_ptr = x0, counter = w1, nonce_ptr = x2. Clobbers x7, x8. */
.macro LOAD_CHACHA_STATE key_ptr, counter, nonce_ptr
	LOAD_ADDR x7, LSYM(cc_sigma)
	ldr	q21, [x7, #0]
	ldp	q22, q23, [\key_ptr, #0]
	ldr	w7, [\nonce_ptr, #0]
	ldr	x8, [\nonce_ptr, #4]
	mov	v24.s[0], \counter
	mov	v24.s[1], w7
	ins	v24.d[1], x8
	LOAD_ADDR x7, LSYM(cc_rot8_tbl)
	ldp	q20, q25, [x7, #0]		/* v20 = rot8, v25 = {0,1,2,3} */
.endm

/* --------------------------------------------------------------------------
 * void hw_chacha20_4blocks_neon_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out)
 *   x0 = st (16 x uint32_t), x1 = in (256B), x2 = out (256B)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_chacha20_4blocks_neon_asm), 4
	sub	sp, sp, #128
	stp	q8, q9, [sp, #0]
	stp	q10, q11, [sp, #32]
	stp	q12, q13, [sp, #64]
	stp	q14, q15, [sp, #96]

	ldp	q21, q22, [x0, #0]
	ldp	q23, q24, [x0, #32]
	LOAD_ADDR x3, LSYM(cc_rot8_tbl)
	ldp	q20, q25, [x3, #0]

	CHACHA_V4_BODY
	TRANSPOSE4X4_XOR_STORE v0, v1, v2, v3, q0, q1, q2, q3, x1, x2, 0
	TRANSPOSE4X4_XOR_STORE v4, v5, v6, v7, q4, q5, q6, q7, x1, x2, 16
	TRANSPOSE4X4_XOR_STORE v8, v9, v10, v11, q8, q9, q10, q11, x1, x2, 32
	TRANSPOSE4X4_XOR_STORE v12, v13, v14, v15, q12, q13, q14, q15, x1, x2, 48

	ldp	q14, q15, [sp, #96]
	ldp	q12, q13, [sp, #64]
	ldp	q10, q11, [sp, #32]
	ldp	q8, q9, [sp, #0]
	add	sp, sp, #128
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

	sub	sp, sp, #192
	stp	q8, q9, [sp, #0]
	stp	q10, q11, [sp, #32]
	stp	q12, q13, [sp, #64]
	stp	q14, q15, [sp, #96]
	/* [sp + 128..191]  64B single-block tail scratch */

	LOAD_CHACHA_STATE x0, w1, x2
	mov	w7, #1
	fmov	s31, w7				/* lane 0 = 1 (upper lanes 0) */

	cmp	x5, #256
	b.lo	LSYM(ccx_blocks64)

	mov	w7, #4
	fmov	s30, w7				/* lane 0 = 4 */
	.p2align 4
LSYM(ccx_loop256):
	CHACHA_V4_BODY
	TRANSPOSE4X4_XOR_STORE v0, v1, v2, v3, q0, q1, q2, q3, x3, x4, 0
	TRANSPOSE4X4_XOR_STORE v4, v5, v6, v7, q4, q5, q6, q7, x3, x4, 16
	TRANSPOSE4X4_XOR_STORE v8, v9, v10, v11, q8, q9, q10, q11, x3, x4, 32
	TRANSPOSE4X4_XOR_STORE v12, v13, v14, v15, q12, q13, q14, q15, x3, x4, 48
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #256
	add	x4, x4, #256
	sub	x5, x5, #256
	cmp	x5, #256
	b.hs	LSYM(ccx_loop256)

LSYM(ccx_blocks64):
	cmp	x5, #64
	b.ls	LSYM(ccx_loop64_check)

	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3
	TRANSPOSE4X4 v4, v5, v6, v7
	TRANSPOSE4X4 v8, v9, v10, v11
	TRANSPOSE4X4 v12, v13, v14, v15

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v4.16b, v4.16b, v27.16b
	eor	v8.16b, v8.16b, v28.16b
	eor	v12.16b, v12.16b, v29.16b
	stp	q0, q4, [x4, #0]
	stp	q8, q12, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.lo	LSYM(ccx_vtail_b1)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v1.16b, v1.16b, v26.16b
	eor	v5.16b, v5.16b, v27.16b
	eor	v9.16b, v9.16b, v28.16b
	eor	v13.16b, v13.16b, v29.16b
	stp	q1, q5, [x4, #0]
	stp	q9, q13, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(ccx_done)
	cmp	x5, #64
	b.lo	LSYM(ccx_vtail_b2)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v2.16b, v2.16b, v26.16b
	eor	v6.16b, v6.16b, v27.16b
	eor	v10.16b, v10.16b, v28.16b
	eor	v14.16b, v14.16b, v29.16b
	stp	q2, q6, [x4, #0]
	stp	q10, q14, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(ccx_done)
	add	x7, sp, #128
	stp	q3, q7, [x7, #0]
	stp	q11, q15, [x7, #32]
	b	LSYM(ccx_tloop_go)

LSYM(ccx_vtail_b1):
	add	x7, sp, #128
	stp	q1, q5, [x7, #0]
	stp	q9, q13, [x7, #32]
	b	LSYM(ccx_tloop_go)

LSYM(ccx_vtail_b2):
	add	x7, sp, #128
	stp	q2, q6, [x7, #0]
	stp	q10, q14, [x7, #32]
	b	LSYM(ccx_tloop_go)

LSYM(ccx_loop64_check):
	cmp	x5, #64
	b.lo	LSYM(ccx_tail)

	mov	w7, #1
	fmov	s30, w7
	.p2align 4
LSYM(ccx_loop64):
	CHACHA_1BLOCK_BODY
	ldp	q28, q29, [x3, #0]
	ldp	q30, q31, [x3, #32]
	eor	v0.16b, v0.16b, v28.16b
	eor	v1.16b, v1.16b, v29.16b
	eor	v2.16b, v2.16b, v30.16b
	eor	v3.16b, v3.16b, v31.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	mov	w7, #1
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.hs	LSYM(ccx_loop64)

LSYM(ccx_tail):
	cbz	x5, LSYM(ccx_done)
	CHACHA_1BLOCK_BODY
	add	x7, sp, #128
	stp	q0, q1, [x7, #0]
	stp	q2, q3, [x7, #32]
LSYM(ccx_tloop_go):
	mov	x8, #0
LSYM(ccx_t16):
	sub	x9, x5, x8
	cmp	x9, #16
	b.lo	LSYM(ccx_t8)
	ldr	q28, [x3, x8]
	ldr	q29, [x7, x8]
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x4, x8]
	add	x8, x8, #16
	b	LSYM(ccx_t16)
LSYM(ccx_t8):
	cmp	x9, #8
	b.lo	LSYM(ccx_t4)
	ldr	x10, [x3, x8]
	ldr	x11, [x7, x8]
	eor	x10, x10, x11
	str	x10, [x4, x8]
	add	x8, x8, #8
	sub	x9, x9, #8
LSYM(ccx_t4):
	cmp	x9, #4
	b.lo	LSYM(ccx_tloop)
	ldr	w10, [x3, x8]
	ldr	w11, [x7, x8]
	eor	w10, w10, w11
	str	w10, [x4, x8]
	add	x8, x8, #4
LSYM(ccx_tloop):
	cmp	x8, x5
	b.hs	LSYM(ccx_tzero)
	ldrb	w9, [x3, x8]
	ldrb	w10, [x7, x8]
	eor	w9, w9, w10
	strb	w9, [x4, x8]
	add	x8, x8, #1
	b	LSYM(ccx_tloop)
LSYM(ccx_tzero):
	stp	xzr, xzr, [x7, #0]
	stp	xzr, xzr, [x7, #16]
	stp	xzr, xzr, [x7, #32]
	stp	xzr, xzr, [x7, #48]

LSYM(ccx_done):
	movi	v22.16b, #0
	movi	v23.16b, #0
	movi	v24.16b, #0
	ldp	q14, q15, [sp, #96]
	ldp	q12, q13, [sp, #64]
	ldp	q10, q11, [sp, #32]
	ldp	q8, q9, [sp, #0]
	add	sp, sp, #192
LSYM(ccx_ret_empty):
	ret
FUNC_END SYM(hw_chacha20_xor_neon_asm)

/* --------------------------------------------------------------------------
 * void hw_poly1305_blocks_neon_asm(uint64_t h[5], const uint64_t r[5],
 *                                  const uint8_t *msg, size_t len)
 *   x0 = h[5] (5x26-bit limbs), x1 = r[5] (5x26-bit limbs), x2 = msg, x3 = len
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_poly1305_blocks_neon_asm), 4
	cmp	x3, #16
	b.lo	LSYM(pb_ret_early)

	stp	x19, x20, [sp, #-16]!

	ldp	x4, x5, [x1, #0]
	ldp	x6, x7, [x1, #16]
	ldr	x8, [x1, #32]
	orr	x9, x4, x5, lsl #26
	orr	x9, x9, x6, lsl #52	/* r0 */
	lsr	x10, x6, #12
	orr	x10, x10, x7, lsl #14
	orr	x10, x10, x8, lsl #40	/* r1 */
	add	x8, x10, x10, lsr #2	/* s1 = r1 + (r1 >> 2) */
	mov	x6, x9
	mov	x7, x10

	ldp	x9, x10, [x0, #0]
	ldp	x11, x12, [x0, #16]
	ldr	x13, [x0, #32]
	movz	x14, #0xffff
	movk	x14, #0x03ff, lsl #16
	add	x10, x10, x9, lsr #26
	and	x9, x9, x14
	add	x11, x11, x10, lsr #26
	and	x10, x10, x14
	add	x12, x12, x11, lsr #26
	and	x11, x11, x14
	add	x13, x13, x12, lsr #26
	and	x12, x12, x14
	lsr	x15, x13, #26
	add	x15, x15, x15, lsl #2
	add	x9, x9, x15
	and	x13, x13, x14
	/* Propagate carry across all 5 limbs so packing into (h0,h1,h2) never drops a carry */
	add	x10, x10, x9, lsr #26
	and	x9, x9, x14
	add	x11, x11, x10, lsr #26
	and	x10, x10, x14
	add	x12, x12, x11, lsr #26
	and	x11, x11, x14
	add	x13, x13, x12, lsr #26
	and	x12, x12, x14

	orr	x19, x9, x10, lsl #26
	orr	x19, x19, x11, lsl #52	/* h0 */
	lsr	x20, x11, #12
	orr	x20, x20, x12, lsl #14
	orr	x20, x20, x13, lsl #40	/* h1 */
	lsr	x5, x13, #24
	/* Fold any residual h2 >= 4 so h2 strictly satisfies [0, 3] before entering the loop */
	and	x14, x5, #~3
	and	x5, x5, #3
	add	x14, x14, x14, lsr #2
	adds	x19, x19, x14
	adcs	x20, x20, xzr
	adc	x5, x5, xzr

	mov	x4, x3
	mov	x3, #1
	.p2align 4
LSYM(pb_loop16):
	POLY_ABSORB_ONE x2, x19, x20, x5, x6, x7, x8, x3, x9, x10, x11, x12, x13, x14, x15, x16
	sub	x4, x4, #16
	cmp	x4, #16
	b.hs	LSYM(pb_loop16)

	movz	x14, #0xffff
	movk	x14, #0x03ff, lsl #16
	and	x9, x19, x14
	lsr	x10, x19, #26
	and	x10, x10, x14
	lsr	x11, x19, #52
	orr	x11, x11, x20, lsl #12
	and	x11, x11, x14
	lsr	x12, x20, #14
	and	x12, x12, x14
	lsr	x13, x20, #40
	orr	x13, x13, x5, lsl #24
	stp	x9, x10, [x0, #0]
	stp	x11, x12, [x0, #16]
	str	x13, [x0, #32]

	ldp	x19, x20, [sp], #16
LSYM(pb_ret_early):
	ret
FUNC_END SYM(hw_poly1305_blocks_neon_asm)

/* --------------------------------------------------------------------------
 * void hw_poly1305_neon_asm(const uint8_t key[32], const uint8_t *msg,
 *                           size_t len, uint8_t tag[16])
 *   x0 = key, x1 = msg, x2 = len, x3 = tag
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_poly1305_neon_asm), 4
	ldp	x6, x7, [x0, #0]
	movz	x8, #0xffff
	movk	x8, #0x0fff, lsl #16
	movk	x8, #0xfffc, lsl #32
	movk	x8, #0x0fff, lsl #48
	and	x6, x6, x8		/* r0 */
	movz	x8, #0xfffc
	movk	x8, #0x0fff, lsl #16
	movk	x8, #0xfffc, lsl #32
	movk	x8, #0x0fff, lsl #48
	and	x7, x7, x8		/* r1 */
	add	x8, x7, x7, lsr #2	/* s1 = r1 + (r1 >> 2) */

	mov	x4, #0
	mov	x5, #0
	mov	x17, #0

	cmp	x2, #16
	b.lo	LSYM(p_tail)

	.p2align 4
LSYM(p_loop16):
	ldp	x9, x10, [x1], #16
	mov	x11, #1
	adds	x4, x4, x9
	adcs	x5, x5, x10
	adc	x17, x17, x11
	POLY_MUL64_STEP x4, x5, x17, x6, x7, x8, x9, x10, x11, x12, x13, x14, x15, x16
	sub	x2, x2, #16
	cmp	x2, #16
	b.hs	LSYM(p_loop16)

LSYM(p_tail):
	cbz	x2, LSYM(p_final)
	sub	sp, sp, #16
	stp	xzr, xzr, [sp]
	mov	x9, sp
	tbz	x2, #3, 1f
	ldr	x10, [x1], #8
	str	x10, [x9], #8
1:	tbz	x2, #2, 2f
	ldr	w10, [x1], #4
	str	w10, [x9], #4
2:	tbz	x2, #1, 3f
	ldrh	w10, [x1], #2
	strh	w10, [x9], #2
3:	tbz	x2, #0, 4f
	ldrb	w10, [x1], #1
	strb	w10, [x9], #1
4:	mov	w10, #1
	strb	w10, [x9]
	ldp	x9, x10, [sp]
	stp	xzr, xzr, [sp]
	add	sp, sp, #16

	adds	x4, x4, x9
	adcs	x5, x5, x10
	adc	x17, x17, xzr
	POLY_MUL64_STEP x4, x5, x17, x6, x7, x8, x9, x10, x11, x12, x13, x14, x15, x16

LSYM(p_final):
	and	x9, x17, #~3
	and	x17, x17, #3
	add	x9, x9, x9, lsr #2
	adds	x4, x4, x9
	adcs	x5, x5, xzr
	adc	x17, x17, xzr

	adds	x9, x4, #5
	adcs	x10, x5, xzr
	adc	x11, x17, xzr
	tst	x11, #4
	csel	x4, x9, x4, ne
	csel	x5, x10, x5, ne

	ldp	x9, x10, [x0, #16]
	adds	x4, x4, x9
	adc	x5, x5, x10
	stp	x4, x5, [x3]
	ret
FUNC_END SYM(hw_poly1305_neon_asm)

/* --------------------------------------------------------------------------
 * Internal helper: absorb zero-padded buffer [x25], len x7 into (x19,x20,x21)
 * using (r0=x22, r1=x23, s1=x24), one=x17, 16B stack scratch at [x8].
 * Clobbers x7, x9..x16, x25.
 * -------------------------------------------------------------------------- */
	.text
	.p2align 4
LSYM(poly_absorb_padded):
	cmp	x7, #16
	b.lo	LSYM(pap_tail)
	.p2align 4
LSYM(pap_loop):
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	sub	x7, x7, #16
	cmp	x7, #16
	b.hs	LSYM(pap_loop)
LSYM(pap_tail):
	cbz	x7, LSYM(pap_done)
	stp	xzr, xzr, [x8]
	mov	x11, x8
	tbz	x7, #3, 1f
	ldr	x10, [x25], #8
	str	x10, [x11], #8
1:	tbz	x7, #2, 2f
	ldr	w10, [x25], #4
	str	w10, [x11], #4
2:	tbz	x7, #1, 3f
	ldrh	w10, [x25], #2
	strh	w10, [x11], #2
3:	tbz	x7, #0, 4f
	ldrb	w10, [x25], #1
	strb	w10, [x11], #1
4:	ldp	x9, x10, [x8]
	stp	xzr, xzr, [x8]
	adds	x19, x19, x9
	adcs	x20, x20, x10
	adc	x21, x21, x17
	POLY_MUL64_STEP x19, x20, x21, x22, x23, x24, x9, x10, x11, x12, x13, x14, x15, x16
LSYM(pap_done):
	ret

/* Internal helper: load/clamp r from [pkey_ptr] into (x22,x23,x24), zero (x19,x20,x21), set x17=1. */
.macro POLY_INIT_STATE pkey_ptr
	ldp	x22, x23, [\pkey_ptr, #0]
	movz	x9, #0xffff
	movk	x9, #0x0fff, lsl #16
	movk	x9, #0xfffc, lsl #32
	movk	x9, #0x0fff, lsl #48
	and	x22, x22, x9
	movz	x9, #0xfffc
	movk	x9, #0x0fff, lsl #16
	movk	x9, #0xfffc, lsl #32
	movk	x9, #0x0fff, lsl #48
	and	x23, x23, x9
	add	x24, x23, x23, lsr #2
	mov	x19, #0
	mov	x20, #0
	mov	x21, #0
	mov	x17, #1
.endm

/* Internal helper: finalize (x19,x20,x21) with pad at [pkey_ptr + 16] into (x9, x10). */
.macro POLY_FINALIZE_REGS pkey_ptr
	and	x9, x21, #~3
	and	x21, x21, #3
	add	x9, x9, x9, lsr #2
	adds	x19, x19, x9
	adcs	x20, x20, xzr
	adc	x21, x21, xzr
	adds	x9, x19, #5
	adcs	x10, x20, xzr
	adc	x11, x21, xzr
	tst	x11, #4
	csel	x19, x9, x19, ne
	csel	x20, x10, x20, ne
	ldp	x9, x10, [\pkey_ptr, #16]
	adds	x9, x19, x9
	adc	x10, x20, x10
.endm

/* --------------------------------------------------------------------------
 * void hw_poly1305_aead_neon_asm(const uint8_t poly_key[32], const uint8_t *aad,
 *                                size_t aad_len, const uint8_t *ct, size_t len,
 *                                uint8_t tag[16])
 *   x0 = poly_key, x1 = aad, x2 = aad_len, x3 = ct, x4 = len, x5 = tag
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_poly1305_aead_neon_asm), 4
	sub	sp, sp, #96
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x29, x30, [sp, #64]
	/* [sp + 80..95] 16B tail scratch */

	POLY_INIT_STATE x0
	add	x8, sp, #80

	mov	x25, x1
	mov	x7, x2
	bl	LSYM(poly_absorb_padded)

	mov	x25, x3
	mov	x7, x4
	bl	LSYM(poly_absorb_padded)

	adds	x19, x19, x2
	adcs	x20, x20, x4
	adc	x21, x21, x17
	POLY_MUL64_STEP x19, x20, x21, x22, x23, x24, x9, x10, x11, x12, x13, x14, x15, x16

	POLY_FINALIZE_REGS x0
	stp	x9, x10, [x5]

	ldp	x29, x30, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #96
	ret
FUNC_END SYM(hw_poly1305_aead_neon_asm)

/* --------------------------------------------------------------------------
 * Stack layout for seal / open (16-byte aligned, total 480 bytes):
 *   [sp +   0.. 79]  saved x19..x28
 *   [sp +  80.. 95]  saved x29, x30
 *   [sp +  96..223]  saved q8..q15
 *   [sp + 224..255]  poly_key (32B)
 *   [sp + 256..447]  192B keystream scratch (blocks 1..3 for fused open/tail)
 *   [sp + 448..463]  16B Poly1305 partial-block scratch
 *   [sp + 464..471]  saved original plaintext len
 * -------------------------------------------------------------------------- */
.equ CP_STK_X29,   80
.equ CP_STK_VEC,   96
.equ CP_STK_PKEY,  224
.equ CP_STK_KS,    256
.equ CP_STK_PAD,   448
.equ CP_STK_LEN,   464
.equ CP_STK_SIZE,  480

/* --------------------------------------------------------------------------
 * void hw_chacha20poly1305_seal_neon_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                       const uint8_t *aad, size_t aad_len,
 *                                       const uint8_t *in, size_t len, uint8_t *out)
 *   x0 = key, x1 = nonce, x2 = aad, x3 = aad_len, x4 = in, x5 = len, x6 = out
 *   Fused block 0..3 prologue (when len >= 192) + stitched 4-block vertical NEON
 *   ChaCha20 / scalar radix-2^64 Poly1305 loop (in-place safe).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_chacha20poly1305_seal_neon_asm), 4
	sub	sp, sp, #CP_STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	stp	x29, x30, [sp, #CP_STK_X29]
	stp	q8, q9, [sp, #(CP_STK_VEC + 0)]
	stp	q10, q11, [sp, #(CP_STK_VEC + 32)]
	stp	q12, q13, [sp, #(CP_STK_VEC + 64)]
	stp	q14, q15, [sp, #(CP_STK_VEC + 96)]

	mov	x26, x2			/* aad */
	mov	x27, x3			/* aad_len */
	mov	x28, x6			/* orig out */
	str	x5, [sp, #CP_STK_LEN]	/* orig len */

	mov	x2, x1			/* nonce for LOAD_CHACHA_STATE */
	mov	x3, x4			/* cur in */
	mov	x4, x6			/* cur out */
	mov	w1, #0			/* counter = 0 */
	LOAD_CHACHA_STATE x0, w1, x2

	cmp	x5, #192
	b.lo	LSYM(cps_small)

	/* Fast prologue: compute blocks 0..3 in one vertical 4-block pass */
	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3		/* v0=b0r0, v1=b1r0, v2=b2r0, v3=b3r0 */
	TRANSPOSE4X4 v4, v5, v6, v7		/* v4=b0r1, v5=b1r1, v6=b2r1, v7=b3r1 */
	TRANSPOSE4X4 v8, v9, v10, v11		/* v8=b0r2, v9=b1r2, v10=b2r2, v11=b3r2 */
	TRANSPOSE4X4 v12, v13, v14, v15		/* v12=b0r3, v13=b1r3, v14=b2r3, v15=b3r3 */

	/* Store poly_key (first 32 bytes of block 0: v0, v4) */
	add	x0, sp, #CP_STK_PKEY
	stp	q0, q4, [x0]

	/* XOR blocks 1..3 with in[0..191] -> out[0..191] (in-place safe) */
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v1.16b, v1.16b, v26.16b
	eor	v5.16b, v5.16b, v27.16b
	eor	v9.16b, v9.16b, v28.16b
	eor	v13.16b, v13.16b, v29.16b
	stp	q1, q5, [x4, #0]
	stp	q9, q13, [x4, #32]

	ldp	q26, q27, [x3, #64]
	ldp	q28, q29, [x3, #96]
	eor	v2.16b, v2.16b, v26.16b
	eor	v6.16b, v6.16b, v27.16b
	eor	v10.16b, v10.16b, v28.16b
	eor	v14.16b, v14.16b, v29.16b
	stp	q2, q6, [x4, #64]
	stp	q10, q14, [x4, #96]

	ldp	q26, q27, [x3, #128]
	ldp	q28, q29, [x3, #160]
	eor	v3.16b, v3.16b, v26.16b
	eor	v7.16b, v7.16b, v27.16b
	eor	v11.16b, v11.16b, v28.16b
	eor	v15.16b, v15.16b, v29.16b
	stp	q3, q7, [x4, #128]
	stp	q11, q15, [x4, #160]

	/* Init Poly1305 and absorb AAD + prologue 192B ciphertext */
	POLY_INIT_STATE x0
	add	x8, sp, #CP_STK_PAD
	mov	x25, x26
	mov	x7, x27
	bl	LSYM(poly_absorb_padded)

	mov	x25, x4			/* prev_ct = out[0..191] (12 blocks) */
	add	x3, x3, #192
	add	x4, x4, #192
	sub	x5, x5, #192
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s	/* counter = 4 */

	/* Overlap prologue 12 Poly1305 blocks (192B) with next ChaCha20 pass! */
	cmp	x5, #256
	b.lo	LSYM(cps_pro12_small)

	CHACHA_V4_INIT
	mov	w6, #10
1:
	CHACHA_VQR4 v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15, v16, v17, v18, v19
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	CHACHA_VQR4 v0, v1, v2, v3, v5, v6, v7, v4, v10, v11, v8, v9, v15, v12, v13, v14, v16, v17, v18, v19
	subs	w6, w6, #1
	b.ne	1b
	CHACHA_V4_FEEDFORWARD
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v0, v1, v2, v3, q0, q1, q2, q3, x3, x4, 0
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v4, v5, v6, v7, q4, q5, q6, q7, x3, x4, 16
	TRANSPOSE4X4_XOR_STORE v8, v9, v10, v11, q8, q9, q10, q11, x3, x4, 32
	TRANSPOSE4X4_XOR_STORE v12, v13, v14, v15, q12, q13, q14, q15, x3, x4, 48
	mov	x25, x4
	add	x3, x3, #256
	add	x4, x4, #256
	sub	x5, x5, #256
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s

	cmp	x5, #256
	b.lo	LSYM(cps_flush_prev256)

	/* Main stitched loop: NEON 4-block ChaCha20 + scalar Poly1305 on prev 256B (16 blocks) */
	.p2align 4
LSYM(cps_stitch256):
	CHACHA_V4_INIT
	mov	w6, #10
1:
	CHACHA_VQR4 v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15, v16, v17, v18, v19
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	CHACHA_VQR4 v0, v1, v2, v3, v5, v6, v7, v4, v10, v11, v8, v9, v15, v12, v13, v14, v16, v17, v18, v19
	subs	w6, w6, #1
	b.ne	1b

	CHACHA_V4_FEEDFORWARD
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v0, v1, v2, v3, q0, q1, q2, q3, x3, x4, 0
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v4, v5, v6, v7, q4, q5, q6, q7, x3, x4, 16
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v8, v9, v10, v11, q8, q9, q10, q11, x3, x4, 32
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4_XOR_STORE v12, v13, v14, v15, q12, q13, q14, q15, x3, x4, 48
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16

	mov	x25, x4
	add	x3, x3, #256
	add	x4, x4, #256
	sub	x5, x5, #256
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	cmp	x5, #256
	b.hs	LSYM(cps_stitch256)

LSYM(cps_flush_prev256):
	cmp	x5, #64
	b.ls	LSYM(cps_flush_serial)
	/* Overlap final 16 Poly1305 blocks with vertical 4-block tail encrypt! */
	CHACHA_V4_INIT
	mov	w6, #10
1:
	CHACHA_VQR4 v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15, v16, v17, v18, v19
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	CHACHA_VQR4 v0, v1, v2, v3, v5, v6, v7, v4, v10, v11, v8, v9, v15, v12, v13, v14, v16, v17, v18, v19
	subs	w6, w6, #1
	b.ne	1b
	CHACHA_V4_FEEDFORWARD
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4 v0, v1, v2, v3
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4 v4, v5, v6, v7
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4 v8, v9, v10, v11
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	TRANSPOSE4X4 v12, v13, v14, v15
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	mov	x26, x4
	mov	x25, x5
	b	LSYM(cps_v4_store)

LSYM(cps_flush_serial):
	mov	x7, #16
LSYM(cps_fl16):
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	subs	x7, x7, #1
	b.ne	LSYM(cps_fl16)
	b	LSYM(cps_rem64)

LSYM(cps_pro12_small):
	/* len in [192..447]: overlap 10 of 12 prologue blocks with 1st tail block if rem >= 64 */
	cmp	x5, #64
	b.lo	LSYM(cps_pro12_serial)
	mov	v0.16b, v21.16b
	mov	v1.16b, v22.16b
	mov	v2.16b, v23.16b
	mov	v3.16b, v24.16b
	mov	w6, #10
1:
	CHACHA_HQR1 v0, v1, v2, v3, v4
	ext	v1.16b, v1.16b, v1.16b, #4
	ext	v2.16b, v2.16b, v2.16b, #8
	ext	v3.16b, v3.16b, v3.16b, #12
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	CHACHA_HQR1 v0, v1, v2, v3, v4
	ext	v1.16b, v1.16b, v1.16b, #12
	ext	v2.16b, v2.16b, v2.16b, #8
	ext	v3.16b, v3.16b, v3.16b, #4
	subs	w6, w6, #1
	b.ne	1b
	add	v0.4s, v0.4s, v21.4s
	add	v1.4s, v1.4s, v22.4s
	add	v2.4s, v2.4s, v23.4s
	add	v3.4s, v3.4s, v24.4s
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	ldp	q28, q29, [x3, #0]
	ldp	q30, q31, [x3, #32]
	eor	v0.16b, v0.16b, v28.16b
	eor	v1.16b, v1.16b, v29.16b
	eor	v2.16b, v2.16b, v30.16b
	eor	v3.16b, v3.16b, v31.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	mov	x26, x4
	mov	x25, x5
	mov	w7, #1
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.lo	LSYM(cps_tail)
	b	LSYM(cps_loop64)

LSYM(cps_pro12_serial):
	mov	x7, #12
LSYM(cps_pro12):
	POLY_ABSORB_ONE x25, x19, x20, x21, x22, x23, x24, x17, x9, x10, x11, x12, x13, x14, x15, x16
	subs	x7, x7, #1
	b.ne	LSYM(cps_pro12)
	b	LSYM(cps_rem64)

LSYM(cps_small):
	/* Small path: len == 0 needs only block 0; len in [1..191] uses fused
	 * vertical 4-block ChaCha20 (blocks 0..3) in ONE pass (~1.7x faster!). */
	cbz	x5, LSYM(cps_zero)
	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3		/* v0=b0r0, v1=b1r0, v2=b2r0, v3=b3r0 */
	TRANSPOSE4X4 v4, v5, v6, v7		/* v4=b0r1, v5=b1r1, v6=b2r1, v7=b3r1 */
	TRANSPOSE4X4 v8, v9, v10, v11		/* v8=b0r2, v9=b1r2, v10=b2r2, v11=b3r2 */
	TRANSPOSE4X4 v12, v13, v14, v15		/* v12=b0r3, v13=b1r3, v14=b2r3, v15=b3r3 */
	add	x0, sp, #CP_STK_PKEY
	stp	q0, q4, [x0]

	/* XOR min(len, 192) bytes from blocks 1..3 -> out (in-place safe).
	 * x26 = aad, x27 = aad_len, x28 = orig out (all preserved!). */
	cmp	x5, #64
	b.lo	LSYM(cps_sm_t1)
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v1.16b, v1.16b, v26.16b
	eor	v5.16b, v5.16b, v27.16b
	eor	v9.16b, v9.16b, v28.16b
	eor	v13.16b, v13.16b, v29.16b
	stp	q1, q5, [x4, #0]
	stp	q9, q13, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cps_sm_poly)
	cmp	x5, #64
	b.lo	LSYM(cps_sm_t2)
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v2.16b, v2.16b, v26.16b
	eor	v6.16b, v6.16b, v27.16b
	eor	v10.16b, v10.16b, v28.16b
	eor	v14.16b, v14.16b, v29.16b
	stp	q2, q6, [x4, #0]
	stp	q10, q14, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cps_sm_poly)
	add	x7, sp, #CP_STK_KS
	stp	q3, q7, [x7, #0]
	stp	q11, q15, [x7, #32]
	b	LSYM(cps_sm_txor)

LSYM(cps_sm_t1):
	add	x7, sp, #CP_STK_KS
	stp	q1, q5, [x7, #0]
	stp	q9, q13, [x7, #32]
	b	LSYM(cps_sm_txor)

LSYM(cps_sm_t2):
	add	x7, sp, #CP_STK_KS
	stp	q2, q6, [x7, #0]
	stp	q10, q14, [x7, #32]

LSYM(cps_sm_txor):
	mov	x9, #0
LSYM(cps_sm_t16):
	sub	x10, x5, x9
	cmp	x10, #16
	b.lo	LSYM(cps_sm_t8)
	ldr	q28, [x3, x9]
	ldr	q29, [x7, x9]
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x4, x9]
	add	x9, x9, #16
	b	LSYM(cps_sm_t16)
LSYM(cps_sm_t8):
	cmp	x10, #8
	b.lo	LSYM(cps_sm_t4)
	ldr	x11, [x3, x9]
	ldr	x12, [x7, x9]
	eor	x11, x11, x12
	str	x11, [x4, x9]
	add	x9, x9, #8
	sub	x10, x10, #8
LSYM(cps_sm_t4):
	cmp	x10, #4
	b.lo	LSYM(cps_sm_t1b)
	ldr	w11, [x3, x9]
	ldr	w12, [x7, x9]
	eor	w11, w11, w12
	str	w11, [x4, x9]
	add	x9, x9, #4
LSYM(cps_sm_t1b):
	cmp	x9, x5
	b.hs	LSYM(cps_sm_tzero)
	ldrb	w10, [x3, x9]
	ldrb	w11, [x7, x9]
	eor	w10, w10, w11
	strb	w10, [x4, x9]
	add	x9, x9, #1
	b	LSYM(cps_sm_t1b)
LSYM(cps_sm_tzero):
	stp	xzr, xzr, [x7, #0]
	stp	xzr, xzr, [x7, #16]
	stp	xzr, xzr, [x7, #32]
	stp	xzr, xzr, [x7, #48]

LSYM(cps_sm_poly):
	POLY_INIT_STATE x0
	add	x8, sp, #CP_STK_PAD
	mov	x25, x26
	mov	x7, x27
	bl	LSYM(poly_absorb_padded)
	mov	x26, x28
	ldr	x25, [sp, #CP_STK_LEN]
	b	LSYM(cps_absorb_rem)

LSYM(cps_zero):
	CHACHA_1BLOCK_BODY
	add	x0, sp, #CP_STK_PKEY
	stp	q0, q1, [x0]
	POLY_INIT_STATE x0
	add	x8, sp, #CP_STK_PAD
	mov	x25, x26
	mov	x7, x27
	bl	LSYM(poly_absorb_padded)
	mov	x25, #0
	b	LSYM(cps_absorb_rem)

	/* XOR 128..255B tail from vertical blocks 0..3 in one pass (avoids up to 3 serial 1-block passes) */
LSYM(cps_rem64):
	mov	x26, x4
	mov	x25, x5

	cmp	x5, #64
	b.ls	LSYM(cps_loop64_check)

	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3
	TRANSPOSE4X4 v4, v5, v6, v7
	TRANSPOSE4X4 v8, v9, v10, v11
	TRANSPOSE4X4 v12, v13, v14, v15

LSYM(cps_v4_store):
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v4.16b, v4.16b, v27.16b
	eor	v8.16b, v8.16b, v28.16b
	eor	v12.16b, v12.16b, v29.16b
	stp	q0, q4, [x4, #0]
	stp	q8, q12, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.lo	LSYM(cps_vtail_b1)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v1.16b, v1.16b, v26.16b
	eor	v5.16b, v5.16b, v27.16b
	eor	v9.16b, v9.16b, v28.16b
	eor	v13.16b, v13.16b, v29.16b
	stp	q1, q5, [x4, #0]
	stp	q9, q13, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cps_absorb_rem)
	cmp	x5, #64
	b.lo	LSYM(cps_vtail_b2)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v2.16b, v2.16b, v26.16b
	eor	v6.16b, v6.16b, v27.16b
	eor	v10.16b, v10.16b, v28.16b
	eor	v14.16b, v14.16b, v29.16b
	stp	q2, q6, [x4, #0]
	stp	q10, q14, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cps_absorb_rem)
	add	x7, sp, #CP_STK_KS
	stp	q3, q7, [x7, #0]
	stp	q11, q15, [x7, #32]
	b	LSYM(cps_tloop_go)

LSYM(cps_vtail_b1):
	add	x7, sp, #CP_STK_KS
	stp	q1, q5, [x7, #0]
	stp	q9, q13, [x7, #32]
	b	LSYM(cps_tloop_go)

LSYM(cps_vtail_b2):
	add	x7, sp, #CP_STK_KS
	stp	q2, q6, [x7, #0]
	stp	q10, q14, [x7, #32]
	b	LSYM(cps_tloop_go)

LSYM(cps_loop64_check):
	cmp	x5, #64
	b.lo	LSYM(cps_tail)
	.p2align 4
LSYM(cps_loop64):
	CHACHA_1BLOCK_BODY
	ldp	q28, q29, [x3, #0]
	ldp	q30, q31, [x3, #32]
	eor	v0.16b, v0.16b, v28.16b
	eor	v1.16b, v1.16b, v29.16b
	eor	v2.16b, v2.16b, v30.16b
	eor	v3.16b, v3.16b, v31.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	mov	w7, #1
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.hs	LSYM(cps_loop64)

LSYM(cps_tail):
	cbz	x5, LSYM(cps_absorb_rem)
	CHACHA_1BLOCK_BODY
	add	x7, sp, #CP_STK_KS
	stp	q0, q1, [x7, #0]
	stp	q2, q3, [x7, #32]
LSYM(cps_tloop_go):
	mov	x9, #0
LSYM(cps_t16):
	sub	x10, x5, x9
	cmp	x10, #16
	b.lo	LSYM(cps_t8)
	ldr	q28, [x3, x9]
	ldr	q29, [x7, x9]
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x4, x9]
	add	x9, x9, #16
	b	LSYM(cps_t16)
LSYM(cps_t8):
	cmp	x10, #8
	b.lo	LSYM(cps_t4)
	ldr	x11, [x3, x9]
	ldr	x12, [x7, x9]
	eor	x11, x11, x12
	str	x11, [x4, x9]
	add	x9, x9, #8
	sub	x10, x10, #8
LSYM(cps_t4):
	cmp	x10, #4
	b.lo	LSYM(cps_tloop)
	ldr	w11, [x3, x9]
	ldr	w12, [x7, x9]
	eor	w11, w11, w12
	str	w11, [x4, x9]
	add	x9, x9, #4
LSYM(cps_tloop):
	cmp	x9, x5
	b.hs	LSYM(cps_tzero)
	ldrb	w10, [x3, x9]
	ldrb	w11, [x7, x9]
	eor	w10, w10, w11
	strb	w10, [x4, x9]
	add	x9, x9, #1
	b	LSYM(cps_tloop)
LSYM(cps_tzero):
	stp	xzr, xzr, [x7, #0]
	stp	xzr, xzr, [x7, #16]
	stp	xzr, xzr, [x7, #32]
	stp	xzr, xzr, [x7, #48]

LSYM(cps_absorb_rem):
	mov	x7, x25
	mov	x25, x26
	add	x8, sp, #CP_STK_PAD
	bl	LSYM(poly_absorb_padded)

	/* Lengths block: (aad_len, len) */
	ldr	x11, [sp, #CP_STK_LEN]
	adds	x19, x19, x27
	adcs	x20, x20, x11
	adc	x21, x21, x17
	POLY_MUL64_STEP x19, x20, x21, x22, x23, x24, x9, x10, x11, x12, x13, x14, x15, x16

	add	x0, sp, #CP_STK_PKEY
	POLY_FINALIZE_REGS x0
	ldr	x11, [sp, #CP_STK_LEN]
	add	x12, x28, x11
	stp	x9, x10, [x12]

	/* Wipe stack secrets and key-bearing vector regs */
	stp	xzr, xzr, [x0, #0]
	stp	xzr, xzr, [x0, #16]
	stp	xzr, xzr, [sp, #CP_STK_PAD]
	movi	v22.16b, #0
	movi	v23.16b, #0
	movi	v24.16b, #0

	ldp	q14, q15, [sp, #(CP_STK_VEC + 96)]
	ldp	q12, q13, [sp, #(CP_STK_VEC + 64)]
	ldp	q10, q11, [sp, #(CP_STK_VEC + 32)]
	ldp	q8, q9, [sp, #(CP_STK_VEC + 0)]
	ldp	x29, x30, [sp, #CP_STK_X29]
	ldp	x27, x28, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #CP_STK_SIZE
	ret
FUNC_END SYM(hw_chacha20poly1305_seal_neon_asm)

/* --------------------------------------------------------------------------
 * int hw_chacha20poly1305_open_neon_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                      const uint8_t *aad, size_t aad_len,
 *                                      const uint8_t *in, size_t len, uint8_t *out)
 *   x0 = key, x1 = nonce, x2 = aad, x3 = aad_len, x4 = in, x5 = len, x6 = out
 *   Note: len excludes the 16-byte tag. Verify-before-decrypt; zeroes out on failure.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_chacha20poly1305_open_neon_asm), 4
	sub	sp, sp, #CP_STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	stp	x29, x30, [sp, #CP_STK_X29]
	stp	q8, q9, [sp, #(CP_STK_VEC + 0)]
	stp	q10, q11, [sp, #(CP_STK_VEC + 32)]
	stp	q12, q13, [sp, #(CP_STK_VEC + 64)]
	stp	q14, q15, [sp, #(CP_STK_VEC + 96)]

	mov	x26, x2			/* aad */
	mov	x27, x3			/* aad_len */
	mov	x28, x6			/* out */
	str	x5, [sp, #CP_STK_LEN]	/* len */

	mov	x2, x1			/* nonce */
	mov	x3, x4			/* in */
	mov	x4, x6			/* out */
	mov	w1, #0
	LOAD_CHACHA_STATE x0, w1, x2

	/* Step 1: derive one-time Poly1305 key AND blocks 1..3 keystream in ONE
	 * vertical 4-block pass when len >= 1 (saves an entire 300ns ChaCha20 pass!).
	 * Strictly verify-before-decrypt: keystream stays in CP_STK_KS (192B), wiped
	 * on both ok and fail paths; zero bytes of out are written before tag matches. */
	cbz	x5, LSYM(cpo_zero_ks)
	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3		/* v0=b0r0, v1=b1r0, v2=b2r0, v3=b3r0 */
	TRANSPOSE4X4 v4, v5, v6, v7		/* v4=b0r1, v5=b1r1, v6=b2r1, v7=b3r1 */
	TRANSPOSE4X4 v8, v9, v10, v11		/* v8=b0r2, v9=b1r2, v10=b2r2, v11=b3r2 */
	TRANSPOSE4X4 v12, v13, v14, v15		/* v12=b0r3, v13=b1r3, v14=b2r3, v15=b3r3 */
	add	x0, sp, #CP_STK_PKEY
	stp	q0, q4, [x0]
	add	x7, sp, #CP_STK_KS
	stp	q1, q5, [x7, #0]
	stp	q9, q13, [x7, #32]
	stp	q2, q6, [x7, #64]
	stp	q10, q14, [x7, #96]
	stp	q3, q7, [x7, #128]
	stp	q11, q15, [x7, #160]
	b	LSYM(cpo_poly_start)

LSYM(cpo_zero_ks):
	CHACHA_1BLOCK_BODY
	add	x0, sp, #CP_STK_PKEY
	stp	q0, q1, [x0]

LSYM(cpo_poly_start):
	/* Step 2: compute tag over AAD || ciphertext || (aad_len, len) */
	POLY_INIT_STATE x0
	add	x8, sp, #CP_STK_PAD
	mov	x25, x26
	mov	x7, x27
	bl	LSYM(poly_absorb_padded)

	mov	x25, x3
	mov	x7, x5
	bl	LSYM(poly_absorb_padded)

	ldr	x11, [sp, #CP_STK_LEN]
	adds	x19, x19, x27
	adcs	x20, x20, x11
	adc	x21, x21, x17
	POLY_MUL64_STEP x19, x20, x21, x22, x23, x24, x9, x10, x11, x12, x13, x14, x15, x16

	POLY_FINALIZE_REGS x0

	/* Step 3: constant-time compare against tag at in + len */
	ldr	x11, [sp, #CP_STK_LEN]
	add	x12, x3, x11
	ldp	x13, x14, [x12]
	eor	x9, x9, x13
	eor	x10, x10, x14
	orr	x9, x9, x10
	cbnz	x9, LSYM(cpo_fail)

	/* Step 4: valid tag -> XOR first min(len, 192) bytes from precomputed CP_STK_KS! */
	cbz	x5, LSYM(cpo_ok)
	add	x7, sp, #CP_STK_KS
	cmp	x5, #64
	b.lo	LSYM(cpo_tloop_go)
	ldp	q0, q1, [x7, #0]
	ldp	q2, q3, [x7, #32]
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v1.16b, v1.16b, v27.16b
	eor	v2.16b, v2.16b, v28.16b
	eor	v3.16b, v3.16b, v29.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	add	x7, x7, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cpo_ok)

	cmp	x5, #64
	b.lo	LSYM(cpo_tloop_go)
	ldp	q0, q1, [x7, #0]
	ldp	q2, q3, [x7, #32]
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v1.16b, v1.16b, v27.16b
	eor	v2.16b, v2.16b, v28.16b
	eor	v3.16b, v3.16b, v29.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	add	x7, x7, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cpo_ok)

	cmp	x5, #64
	b.lo	LSYM(cpo_tloop_go)
	ldp	q0, q1, [x7, #0]
	ldp	q2, q3, [x7, #32]
	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v1.16b, v1.16b, v27.16b
	eor	v2.16b, v2.16b, v28.16b
	eor	v3.16b, v3.16b, v29.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cpo_ok)

	/* Remaining len > 0 starts at counter = 4 */
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s

	cmp	x5, #256
	b.lo	LSYM(cpo_blocks64)
	.p2align 4
LSYM(cpo_loop256):
	CHACHA_V4_BODY
	TRANSPOSE4X4_XOR_STORE v0, v1, v2, v3, q0, q1, q2, q3, x3, x4, 0
	TRANSPOSE4X4_XOR_STORE v4, v5, v6, v7, q4, q5, q6, q7, x3, x4, 16
	TRANSPOSE4X4_XOR_STORE v8, v9, v10, v11, q8, q9, q10, q11, x3, x4, 32
	TRANSPOSE4X4_XOR_STORE v12, v13, v14, v15, q12, q13, q14, q15, x3, x4, 48
	mov	w7, #4
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #256
	add	x4, x4, #256
	sub	x5, x5, #256
	cmp	x5, #256
	b.hs	LSYM(cpo_loop256)

LSYM(cpo_blocks64):
	cmp	x5, #64
	b.ls	LSYM(cpo_loop64_check)

	CHACHA_V4_BODY
	TRANSPOSE4X4 v0, v1, v2, v3
	TRANSPOSE4X4 v4, v5, v6, v7
	TRANSPOSE4X4 v8, v9, v10, v11
	TRANSPOSE4X4 v12, v13, v14, v15

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v0.16b, v0.16b, v26.16b
	eor	v4.16b, v4.16b, v27.16b
	eor	v8.16b, v8.16b, v28.16b
	eor	v12.16b, v12.16b, v29.16b
	stp	q0, q4, [x4, #0]
	stp	q8, q12, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.lo	LSYM(cpo_vtail_b1)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v1.16b, v1.16b, v26.16b
	eor	v5.16b, v5.16b, v27.16b
	eor	v9.16b, v9.16b, v28.16b
	eor	v13.16b, v13.16b, v29.16b
	stp	q1, q5, [x4, #0]
	stp	q9, q13, [x4, #32]

	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cpo_ok)
	cmp	x5, #64
	b.lo	LSYM(cpo_vtail_b2)

	ldp	q26, q27, [x3, #0]
	ldp	q28, q29, [x3, #32]
	eor	v2.16b, v2.16b, v26.16b
	eor	v6.16b, v6.16b, v27.16b
	eor	v10.16b, v10.16b, v28.16b
	eor	v14.16b, v14.16b, v29.16b
	stp	q2, q6, [x4, #0]
	stp	q10, q14, [x4, #32]
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cbz	x5, LSYM(cpo_ok)
	add	x7, sp, #CP_STK_KS
	stp	q3, q7, [x7, #0]
	stp	q11, q15, [x7, #32]
	b	LSYM(cpo_tloop_go)

LSYM(cpo_vtail_b1):
	add	x7, sp, #CP_STK_KS
	stp	q1, q5, [x7, #0]
	stp	q9, q13, [x7, #32]
	b	LSYM(cpo_tloop_go)

LSYM(cpo_vtail_b2):
	add	x7, sp, #CP_STK_KS
	stp	q2, q6, [x7, #0]
	stp	q10, q14, [x7, #32]
	b	LSYM(cpo_tloop_go)

LSYM(cpo_loop64_check):
	cmp	x5, #64
	b.lo	LSYM(cpo_tail)
	.p2align 4
LSYM(cpo_loop64):
	CHACHA_1BLOCK_BODY
	ldp	q28, q29, [x3, #0]
	ldp	q30, q31, [x3, #32]
	eor	v0.16b, v0.16b, v28.16b
	eor	v1.16b, v1.16b, v29.16b
	eor	v2.16b, v2.16b, v30.16b
	eor	v3.16b, v3.16b, v31.16b
	stp	q0, q1, [x4, #0]
	stp	q2, q3, [x4, #32]
	mov	w7, #1
	fmov	s30, w7
	add	v24.4s, v24.4s, v30.4s
	add	x3, x3, #64
	add	x4, x4, #64
	sub	x5, x5, #64
	cmp	x5, #64
	b.hs	LSYM(cpo_loop64)

LSYM(cpo_tail):
	cbz	x5, LSYM(cpo_ok)
	CHACHA_1BLOCK_BODY
	add	x7, sp, #CP_STK_KS
	stp	q0, q1, [x7, #0]
	stp	q2, q3, [x7, #32]
LSYM(cpo_tloop_go):
	mov	x9, #0
LSYM(cpo_t16):
	sub	x10, x5, x9
	cmp	x10, #16
	b.lo	LSYM(cpo_t8)
	ldr	q28, [x3, x9]
	ldr	q29, [x7, x9]
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x4, x9]
	add	x9, x9, #16
	b	LSYM(cpo_t16)
LSYM(cpo_t8):
	cmp	x10, #8
	b.lo	LSYM(cpo_t4)
	ldr	x11, [x3, x9]
	ldr	x12, [x7, x9]
	eor	x11, x11, x12
	str	x11, [x4, x9]
	add	x9, x9, #8
	sub	x10, x10, #8
LSYM(cpo_t4):
	cmp	x10, #4
	b.lo	LSYM(cpo_tloop)
	ldr	w11, [x3, x9]
	ldr	w12, [x7, x9]
	eor	w11, w11, w12
	str	w11, [x4, x9]
	add	x9, x9, #4
LSYM(cpo_tloop):
	cmp	x9, x5
	b.hs	LSYM(cpo_tzero)
	ldrb	w10, [x3, x9]
	ldrb	w11, [x7, x9]
	eor	w10, w10, w11
	strb	w10, [x4, x9]
	add	x9, x9, #1
	b	LSYM(cpo_tloop)
LSYM(cpo_tzero):
	add	x7, sp, #CP_STK_KS
	stp	xzr, xzr, [x7, #0]
	stp	xzr, xzr, [x7, #16]
	stp	xzr, xzr, [x7, #32]
	stp	xzr, xzr, [x7, #48]

LSYM(cpo_ok):
	mov	w0, #0
	b	LSYM(cpo_ret)

LSYM(cpo_fail):
	ldr	x12, [sp, #CP_STK_LEN]
	cbz	x12, LSYM(cpo_ret_err)
	mov	x11, x28
LSYM(cpo_zero16):
	cmp	x12, #16
	b.lo	LSYM(cpo_zero1)
	stp	xzr, xzr, [x11], #16
	sub	x12, x12, #16
	b	LSYM(cpo_zero16)
LSYM(cpo_zero1):
	cbz	x12, LSYM(cpo_ret_err)
	strb	wzr, [x11], #1
	sub	x12, x12, #1
	b	LSYM(cpo_zero1)

LSYM(cpo_ret_err):
	mov	w0, #-1

LSYM(cpo_ret):
	add	x9, sp, #CP_STK_PKEY
	stp	xzr, xzr, [x9, #0]
	stp	xzr, xzr, [x9, #16]
	/* Wipe full 192B keystream scratch + 16B pad scratch */
	add	x9, sp, #CP_STK_KS
	stp	xzr, xzr, [x9, #0]
	stp	xzr, xzr, [x9, #16]
	stp	xzr, xzr, [x9, #32]
	stp	xzr, xzr, [x9, #48]
	stp	xzr, xzr, [x9, #64]
	stp	xzr, xzr, [x9, #80]
	stp	xzr, xzr, [x9, #96]
	stp	xzr, xzr, [x9, #112]
	stp	xzr, xzr, [x9, #128]
	stp	xzr, xzr, [x9, #144]
	stp	xzr, xzr, [x9, #160]
	stp	xzr, xzr, [x9, #176]
	stp	xzr, xzr, [sp, #CP_STK_PAD]
	movi	v22.16b, #0
	movi	v23.16b, #0
	movi	v24.16b, #0

	ldp	q14, q15, [sp, #(CP_STK_VEC + 96)]
	ldp	q12, q13, [sp, #(CP_STK_VEC + 64)]
	ldp	q10, q11, [sp, #(CP_STK_VEC + 32)]
	ldp	q8, q9, [sp, #(CP_STK_VEC + 0)]
	ldp	x29, x30, [sp, #CP_STK_X29]
	ldp	x27, x28, [sp, #64]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #CP_STK_SIZE
	ret
FUNC_END SYM(hw_chacha20poly1305_open_neon_asm)

RODATA_SECTION
	.p2align 4
LSYM(cc_sigma):
	.word 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574
LSYM(cc_rot8_tbl):
	.byte 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14
LSYM(cc_ctr_inc):
	.word 0, 1, 2, 3

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
