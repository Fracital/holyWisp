/*
 * src/common/asm/aes256_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-256-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2.
 *
 * Optimizations:
 *   - All 15 AES-256 round keys pinned in v0..v14 (zero stack copy/reload inside loops).
 *   - Stitched 8-block AES-256-CTR + GHASH loop in hw_gcm256_arm64_seal_asm: keeps J0 in v15,
 *     GHASH state Y in v16, Karatsuba accumulators in v17..v19, and interleaves aese/aesmc
 *     fused pairs with 2-block interleaved pmull/pmull2 of the previous 8 ciphertext blocks
 *     (in-place safe).
 *   - Gueron 2-PMULL polynomial reduction (0xc200000000000000) with pre-shifted H'^1..H'^8
 *     at offset 272 and pre-XORed Karatsuba halves (lo^hi) at offset 400 (eliminates the
 *     31-instruction shift/mask reduction and per-block h ext/eor).
 *   - Parallel counter increment in PREP_CTR8_256 (breaks the serial w16 dependency chain).
 *   - Saves/restores q8..q15 properly per AAPCS64; zero x18/w18 usage.
 *   - Open remains strictly verify-before-decrypt and zeroes out on tag mismatch.
 *
 * C declarations (matching hw_aes256 / hw_aes256gcm in include/holywisp/aead.h):
 *   void hw_aes256_encrypt_arm64_asm(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16]);
 *   void hw_gcm256_arm64_init_asm(hw_aes256gcm *g);
 *   void hw_gcm256_arm64_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                 const uint8_t *aad, size_t aad_len,
 *                                 const uint8_t *in, size_t len, uint8_t *out);
 *   int  hw_gcm256_arm64_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                 const uint8_t *aad, size_t aad_len,
 *                                 const uint8_t *in, size_t len, uint8_t *out);
 *
 * Struct offsets in hw_aes256gcm:
 *   g->aes.rk   ==   0  (240 bytes, 15 x 16B big-endian words; rev32 on load)
 *   g->htable   == 240  (288 bytes; H^1..H^8 reflected 16B powers stored at htable[4..19] = offset 272)
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

.equ GCM256_RK_OFF,     0
.equ GCM256_POWERS_OFF, 272	/* offsetof(hw_aes256gcm, htable) + 4 * sizeof(uint64_t) */

/* Stack frame layout for seal/open (16-byte aligned, total 256 bytes):
 *   [sp +   0.. 63]  saved x19..x26
 *   [sp +  64.. 79]  saved x29, x30
 *   [sp +  80.. 95]  tag / J0 mask scratch (16B)
 *   [sp +  96..111]  lengths / tail block scratch (16B)
 *   [sp + 112..127]  keystream tail scratch (16B)
 *   [sp + 128..255]  saved q8..q15 (128B)
 */
.equ STK_X29,  64
.equ STK_TAG,  80
.equ STK_TMP,  96
.equ STK_KS,   112
.equ STK_VEC,  128
.equ STK_SIZE, 256

/* Load and byte-swap all 15 AES-256 round keys from [ptr] into v0..v14. */
.macro LOAD_RK15 ptr
	ldp	q0, q1, [\ptr, #0]
	ldp	q2, q3, [\ptr, #32]
	ldp	q4, q5, [\ptr, #64]
	ldp	q6, q7, [\ptr, #96]
	ldp	q8, q9, [\ptr, #128]
	ldp	q10, q11, [\ptr, #160]
	ldp	q12, q13, [\ptr, #192]
	ldr	q14, [\ptr, #224]
	rev32	v0.16b, v0.16b
	rev32	v1.16b, v1.16b
	rev32	v2.16b, v2.16b
	rev32	v3.16b, v3.16b
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b
	rev32	v8.16b, v8.16b
	rev32	v9.16b, v9.16b
	rev32	v10.16b, v10.16b
	rev32	v11.16b, v11.16b
	rev32	v12.16b, v12.16b
	rev32	v13.16b, v13.16b
	rev32	v14.16b, v14.16b
.endm

/* Single AES-256 block encrypt in register reg using pinned rk in v0..v14. */
.macro AES256_ENC1 reg
	aese	\reg\().16b, v0.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v1.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v2.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v3.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v4.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v5.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v6.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v7.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v8.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v9.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v10.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v11.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v12.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v13.16b
	eor	\reg\().16b, \reg\().16b, v14.16b
.endm

/* One fused AES round across 8 independent blocks in v21..v28. */
.macro AES256_ROUND8 rk
	aese	v21.16b, \rk\().16b
	aesmc	v21.16b, v21.16b
	aese	v22.16b, \rk\().16b
	aesmc	v22.16b, v22.16b
	aese	v23.16b, \rk\().16b
	aesmc	v23.16b, v23.16b
	aese	v24.16b, \rk\().16b
	aesmc	v24.16b, v24.16b
	aese	v25.16b, \rk\().16b
	aesmc	v25.16b, v25.16b
	aese	v26.16b, \rk\().16b
	aesmc	v26.16b, v26.16b
	aese	v27.16b, \rk\().16b
	aesmc	v27.16b, v27.16b
	aese	v28.16b, \rk\().16b
	aesmc	v28.16b, v28.16b
.endm

/* Byte-reverse a 16-byte register (reflected GHASH conversion). */
.macro BSWAP16_256 dst, src
	ext	\dst\().16b, \src\().16b, \src\().16b, #8
	rev64	\dst\().16b, \dst\().16b
.endm

/* Initialize Karatsuba accumulators (lo, mid, hi) with x * h using precomputed hx (lo^hi in d[0]). */
.macro CLMUL256_SET_PX lo, mid, hi, x, h, hx, t1
	pmull	\lo\().1q, \x\().1d, \h\().1d
	pmull2	\hi\().1q, \x\().2d, \h\().2d
	ext	\t1\().16b, \x\().16b, \x\().16b, #8
	eor	\x\().16b, \x\().16b, \t1\().16b
	pmull	\mid\().1q, \x\().1d, \hx\().1d
.endm

/* 2-block interleaved Karatsuba accumulate using precomputed hx12 = {h1_lo^h1_hi, h2_lo^h2_hi}. */
.macro CLMUL256_ACC2_PX lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
	pmull	\t1\().1q, \x1\().1d, \h1\().1d
	pmull	\t3\().1q, \x2\().1d, \h2\().1d
	pmull2	\t2\().1q, \x1\().2d, \h1\().2d
	pmull2	\t4\().1q, \x2\().2d, \h2\().2d
	eor	\lo\().16b, \lo\().16b, \t1\().16b
	eor	\hi\().16b, \hi\().16b, \t2\().16b
	ext	\t1\().16b, \x1\().16b, \x1\().16b, #8
	ext	\t2\().16b, \x2\().16b, \x2\().16b, #8
	eor	\lo\().16b, \lo\().16b, \t3\().16b
	eor	\hi\().16b, \hi\().16b, \t4\().16b
	eor	\x1\().16b, \x1\().16b, \t1\().16b
	eor	\x2\().16b, \x2\().16b, \t2\().16b
	ins	\x1\().d[1], \x2\().d[0]
	pmull	\t1\().1q, \x1\().1d, \hx12\().1d
	pmull2	\t3\().1q, \x1\().2d, \hx12\().2d
	eor	\mid\().16b, \mid\().16b, \t1\().16b
	eor	\mid\().16b, \mid\().16b, \t3\().16b
.endm

/* Gueron 2-PMULL reduction mod (x^128 + x^127 + x^126 + x^121 + 1) using x7 = 0xc200000000000000. */
.macro GCM256_REDUCE dst, lo, mid, hi, poly, t1, t2
	eor	\mid\().16b, \mid\().16b, \lo\().16b
	eor	\mid\().16b, \mid\().16b, \hi\().16b
	ins	\poly\().d[0], x7
	ins	\t1\().d[0], xzr
	ins	\t1\().d[1], \mid\().d[0]
	ins	\t2\().d[0], \mid\().d[1]
	ins	\t2\().d[1], xzr
	eor	\lo\().16b, \lo\().16b, \t1\().16b
	eor	\hi\().16b, \hi\().16b, \t2\().16b
	pmull	\t1\().1q, \lo\().1d, \poly\().1d
	ext	\t2\().16b, \lo\().16b, \lo\().16b, #8
	eor	\lo\().16b, \t2\().16b, \t1\().16b
	pmull	\t1\().1q, \lo\().1d, \poly\().1d
	ext	\t2\().16b, \lo\().16b, \lo\().16b, #8
	eor	\dst\().16b, \hi\().16b, \t2\().16b
	eor	\dst\().16b, \dst\().16b, \t1\().16b
.endm

/* Prepare 8 counter blocks in v21..v28 from base J0 in v15 and counter w16 (parallel, preserves x7). */
.macro PREP_CTR8_256
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v23.16b, v15.16b
	mov	v24.16b, v15.16b
	mov	v25.16b, v15.16b
	mov	v26.16b, v15.16b
	mov	v27.16b, v15.16b
	mov	v28.16b, v15.16b
	add	w2, w16, #1
	add	w3, w16, #2
	add	w4, w16, #3
	add	w5, w16, #4
	add	w6, w16, #5
	add	w8, w16, #6
	add	w9, w16, #7
	rev	w1, w16
	rev	w2, w2
	rev	w3, w3
	rev	w4, w4
	rev	w5, w5
	rev	w6, w6
	rev	w8, w8
	rev	w9, w9
	add	w16, w16, #8
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	mov	v23.s[3], w3
	mov	v24.s[3], w4
	mov	v25.s[3], w5
	mov	v26.s[3], w6
	mov	v27.s[3], w8
	mov	v28.s[3], w9
.endm

/* XOR 8 keystream blocks v21..v28 with [src] and store to [dst]. Clobbers v29, v30. */
.macro XOR_STORE8_256 src, dst
	ldp	q29, q30, [\src, #0]
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	ldp	q29, q30, [\src, #32]
	eor	v23.16b, v23.16b, v29.16b
	eor	v24.16b, v24.16b, v30.16b
	stp	q21, q22, [\dst, #0]
	stp	q23, q24, [\dst, #32]
	ldp	q29, q30, [\src, #64]
	eor	v25.16b, v25.16b, v29.16b
	eor	v26.16b, v26.16b, v30.16b
	ldp	q29, q30, [\src, #96]
	eor	v27.16b, v27.16b, v29.16b
	eor	v28.16b, v28.16b, v30.16b
	stp	q25, q26, [\dst, #64]
	stp	q27, q28, [\dst, #96]
.endm

/* Internal helper: multiply v16 by H'^1 (at [x10]) into v16.
 * Requires x7 = 0xc200000000000000. Clobbers: v17..v23. Preserves v0..v15. */
	.text
	.p2align 4
LSYM(gcm256_mul_h1):
	mov	v20.16b, v16.16b
	ldr	q21, [x10, #0]
	ldr	d23, [x10, #136]		/* H'^1_x (swapped pair order) */
	CLMUL256_SET_PX v17, v18, v19, v20, v21, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22
	ret

/* Internal helper: absorb x12 bytes at [x11] into GHASH state v16 using H'^1..H'^8 at [x10]
 * and swapped-pair Karatsuba halves at [x10, #128..#184].
 * Requires x7 = 0xc200000000000000. Preserves x7, x10, x19..x26, v0..v15. */
	.p2align 4
LSYM(gcm256_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

	cmp	x12, #128
	b.lo	LSYM(gh256_loop16_check)

	.p2align 4
LSYM(gh256_loop128):
	ldp	q20, q22, [x11, #0]
	ldp	q23, q21, [x10, #96]		/* q23=H'^7, q21=H'^8 */
	ldr	q28, [x10, #176]		/* {H'^8_x, H'^7_x} */
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	eor	v20.16b, v20.16b, v16.16b
	pmull	v17.1q, v20.1d, v21.1d
	pmull	v24.1q, v22.1d, v23.1d
	pmull2	v19.1q, v20.2d, v21.2d
	pmull2	v25.1q, v22.2d, v23.2d
	ext	v26.16b, v20.16b, v20.16b, #8
	ext	v27.16b, v22.16b, v22.16b, #8
	eor	v17.16b, v17.16b, v24.16b
	eor	v19.16b, v19.16b, v25.16b
	eor	v20.16b, v20.16b, v26.16b
	eor	v22.16b, v22.16b, v27.16b
	ins	v20.d[1], v22.d[0]
	pmull	v18.1q, v20.1d, v28.1d
	pmull2	v24.1q, v20.2d, v28.2d
	eor	v18.16b, v18.16b, v24.16b

	ldp	q20, q22, [x11, #32]
	ldp	q23, q21, [x10, #64]		/* q23=H'^5, q21=H'^6 */
	ldr	q28, [x10, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27

	ldp	q20, q22, [x11, #64]
	ldp	q23, q21, [x10, #32]		/* q23=H'^3, q21=H'^4 */
	ldr	q28, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27

	ldp	q20, q22, [x11, #96]
	ldp	q23, q21, [x10, #0]		/* q23=H'^1, q21=H'^2 */
	ldr	q28, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27

	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh256_loop128)

LSYM(gh256_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gh256_tail)

	ldr	q21, [x10, #0]
	ldr	d23, [x10, #136]
	.p2align 4
LSYM(gh256_loop16):
	ldr	q20, [x11], #16
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET_PX v17, v18, v19, v20, v21, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v22, v24
	sub	x12, x12, #16
	cmp	x12, #16
	b.hs	LSYM(gh256_loop16)

LSYM(gh256_tail):
	cbz	x12, LSYM(gh256_done)
	stp	xzr, xzr, [x13]
	mov	x14, #0
LSYM(gh256_copy):
	ldrb	w15, [x11, x14]
	strb	w15, [x13, x14]
	add	x14, x14, #1
	cmp	x14, x12
	b.lo	LSYM(gh256_copy)

	ldr	q20, [x13]
	ldr	q21, [x10, #0]
	ldr	d23, [x10, #136]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET_PX v17, v18, v19, v20, v21, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22

LSYM(gh256_done):
	ldp	x29, x30, [sp], #16
	ret

/* Dedicated open-path GHASH helper: pins H'^1..H'^8 in v0..v7 and {H'_x} pairs in v8..v11.
 * Processes AAD (x21, x22), CT (x23, x24), length block, and final BSWAP16 into v16. */
	.p2align 4
LSYM(gcm256_ghash_open_all):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)
	ldp	q0, q1, [x10, #0]
	ldp	q2, q3, [x10, #32]
	ldp	q4, q5, [x10, #64]
	ldp	q6, q7, [x10, #96]
	ldp	q8, q9, [x10, #128]
	ldp	q10, q11, [x10, #160]

	mov	x11, x21
	mov	x12, x22
	mov	w9, #0
LSYM(gho256_pass_start):
	cmp	x12, #128
	b.lo	LSYM(gho256_loop16_check)

	.p2align 4
LSYM(gho256_loop128):
	ldp	q20, q22, [x11, #32]		/* blk2, blk3 */
	ldp	q28, q29, [x11, #64]		/* blk4, blk5 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	pmull	v17.1q, v20.1d, v5.1d
	pmull	v24.1q, v22.1d, v4.1d
	pmull2	v19.1q, v20.2d, v5.2d
	pmull2	v25.1q, v22.2d, v4.2d
	ext	v26.16b, v20.16b, v20.16b, #8
	ext	v27.16b, v22.16b, v22.16b, #8
	eor	v17.16b, v17.16b, v24.16b
	eor	v19.16b, v19.16b, v25.16b
	eor	v20.16b, v20.16b, v26.16b
	eor	v22.16b, v22.16b, v27.16b
	ins	v20.d[1], v22.d[0]
	pmull	v18.1q, v20.1d, v10.1d
	pmull2	v24.1q, v20.2d, v10.2d
	eor	v18.16b, v18.16b, v24.16b

	BSWAP16_256 v28, v28
	BSWAP16_256 v29, v29
	CLMUL256_ACC2_PX v17, v18, v19, v28, v3, v29, v2, v9, v24, v25, v26, v27

	ldp	q20, q22, [x11, #96]		/* blk6, blk7 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v1, v22, v0, v8, v24, v25, v26, v27

	ldp	q20, q22, [x11, #0]		/* blk0, blk1 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_PX v17, v18, v19, v20, v7, v22, v6, v11, v24, v25, v26, v27

	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gho256_loop128)

LSYM(gho256_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gho256_tail)

	.p2align 4
LSYM(gho256_loop16):
	ldr	q20, [x11], #16
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22
	sub	x12, x12, #16
	cmp	x12, #16
	b.hs	LSYM(gho256_loop16)

LSYM(gho256_tail):
	cbz	x12, LSYM(gho256_pass_done)
	stp	xzr, xzr, [x13]
	mov	x14, #0
LSYM(gho256_copy):
	ldrb	w15, [x11, x14]
	strb	w15, [x13, x14]
	add	x14, x14, #1
	cmp	x14, x12
	b.lo	LSYM(gho256_copy)
	ldr	q20, [x13]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22

LSYM(gho256_pass_done):
	cbnz	w9, LSYM(gho256_len_block)
	mov	w9, #1
	mov	x11, x23
	mov	x12, x24
	b	LSYM(gho256_pass_start)

LSYM(gho256_len_block):
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [x13]
	ldr	q20, [x13]
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22
	BSWAP16_256 v16, v16
	ldp	x29, x30, [sp], #16
	ret

/* Internal helper: AES-256-CTR from counter w16 with nonce base v15 and pinned rk in v0..v14.
 * Reads x14 bytes from [x13], writes to [x15].
 * Uses SIMD vector counters (v17, v18, v19) and overlaps input loads with round 13.
 * Preserves x7, x10, x19..x26, v0..v16. */
	.p2align 4
LSYM(gcm256_ctr_from):
	cmp	x14, #128
	b.lo	LSYM(ctr256_loop16_check)

	add	w1, w16, #1
	add	w2, w16, #2
	add	w3, w16, #3
	ins	v17.s[0], w16
	ins	v17.s[1], w1
	ins	v17.s[2], w2
	ins	v17.s[3], w3
	movi	v19.4s, #4
	add	v18.4s, v17.4s, v19.4s
	movi	v19.4s, #8

	.p2align 4
LSYM(ctr256_loop128):
	rev32	v20.16b, v17.16b
	rev32	v29.16b, v18.16b
	add	v17.4s, v17.4s, v19.4s
	add	v18.4s, v18.4s, v19.4s
	add	w16, w16, #8
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v23.16b, v15.16b
	mov	v24.16b, v15.16b
	mov	v25.16b, v15.16b
	mov	v26.16b, v15.16b
	mov	v27.16b, v15.16b
	mov	v28.16b, v15.16b
	ins	v21.s[3], v20.s[0]
	ins	v22.s[3], v20.s[1]
	ins	v23.s[3], v20.s[2]
	ins	v24.s[3], v20.s[3]
	ins	v25.s[3], v29.s[0]
	ins	v26.s[3], v29.s[1]
	ins	v27.s[3], v29.s[2]
	ins	v28.s[3], v29.s[3]
	AES256_ROUND8 v0
	AES256_ROUND8 v1
	AES256_ROUND8 v2
	AES256_ROUND8 v3
	AES256_ROUND8 v4
	AES256_ROUND8 v5
	AES256_ROUND8 v6
	AES256_ROUND8 v7
	AES256_ROUND8 v8
	AES256_ROUND8 v9
	AES256_ROUND8 v10
	AES256_ROUND8 v11
	AES256_ROUND8 v12
	/* Overlap input loads with round 13 (v20, v29, v30, v31 free!) */
	ldp	q20, q29, [x13, #0]
	aese	v21.16b, v13.16b
	aese	v22.16b, v13.16b
	ldp	q30, q31, [x13, #32]
	aese	v23.16b, v13.16b
	aese	v24.16b, v13.16b
	eor	v21.16b, v21.16b, v14.16b
	eor	v22.16b, v22.16b, v14.16b
	eor	v23.16b, v23.16b, v14.16b
	eor	v24.16b, v24.16b, v14.16b
	eor	v21.16b, v21.16b, v20.16b
	eor	v22.16b, v22.16b, v29.16b
	eor	v23.16b, v23.16b, v30.16b
	eor	v24.16b, v24.16b, v31.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	ldp	q20, q29, [x13, #64]
	aese	v25.16b, v13.16b
	aese	v26.16b, v13.16b
	ldp	q30, q31, [x13, #96]
	aese	v27.16b, v13.16b
	aese	v28.16b, v13.16b
	eor	v25.16b, v25.16b, v14.16b
	eor	v26.16b, v26.16b, v14.16b
	eor	v27.16b, v27.16b, v14.16b
	eor	v28.16b, v28.16b, v14.16b
	eor	v25.16b, v25.16b, v20.16b
	eor	v26.16b, v26.16b, v29.16b
	eor	v27.16b, v27.16b, v30.16b
	eor	v28.16b, v28.16b, v31.16b
	stp	q25, q26, [x15, #64]
	stp	q27, q28, [x15, #96]
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.hs	LSYM(ctr256_loop128)

LSYM(ctr256_loop16_check):
	cmp	x14, #16
	b.lo	LSYM(ctr256_tail)

	.p2align 4
LSYM(ctr256_loop16):
	mov	v21.16b, v15.16b
	rev	w17, w16
	mov	v21.s[3], w17
	add	w16, w16, #1
	AES256_ENC1 v21
	ldr	q29, [x13], #16
	eor	v21.16b, v21.16b, v29.16b
	str	q21, [x15], #16
	sub	x14, x14, #16
	cmp	x14, #16
	b.hs	LSYM(ctr256_loop16)

LSYM(ctr256_tail):
	cbz	x14, LSYM(ctr256_done)
	mov	v21.16b, v15.16b
	rev	w17, w16
	mov	v21.s[3], w17
	AES256_ENC1 v21
	add	x11, sp, #STK_KS
	str	q21, [x11]
	mov	x12, #0
LSYM(ctr256_tail_loop):
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
	add	x12, x12, #1
	cmp	x12, x14
	b.lo	LSYM(ctr256_tail_loop)
	stp	xzr, xzr, [x11]

LSYM(ctr256_done):
	ret

/* --------------------------------------------------------------------------
 * void hw_aes256_encrypt_arm64_asm(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16])
 *   x0 = k, x1 = in, x2 = out
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_aes256_encrypt_arm64_asm), 4
	sub	sp, sp, #112
	stp	q8, q9, [sp, #0]
	stp	q10, q11, [sp, #32]
	stp	q12, q13, [sp, #64]
	str	q14, [sp, #96]
	LOAD_RK15 x0
	ldr	q21, [x1]
	AES256_ENC1 v21
	str	q21, [x2]
	ldr	q14, [sp, #96]
	ldp	q12, q13, [sp, #64]
	ldp	q10, q11, [sp, #32]
	ldp	q8, q9, [sp, #0]
	add	sp, sp, #112
	ret
FUNC_END SYM(hw_aes256_encrypt_arm64_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm256_arm64_init_asm(hw_aes256gcm *g)
 *   x0 = g (populates reflected H^1..H^8 at g + GCM256_POWERS_OFF)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm256_arm64_init_asm), 4
	sub	sp, sp, #144
	stp	x19, x20, [sp, #0]
	stp	x29, x30, [sp, #16]
	stp	q8, q9, [sp, #32]
	stp	q10, q11, [sp, #64]
	stp	q12, q13, [sp, #96]
	str	q14, [sp, #128]
	mov	x19, x0
	LOAD_RK15 x19
	movi	v21.16b, #0
	AES256_ENC1 v21
	BSWAP16_256 v16, v21		/* H^1 reflected */
	/* Compute H'^1 = (H^1 << 1) mod (x^128 + x^127 + x^126 + x^121 + 1) */
	movz	x7, #0xc200, lsl #48
	mov	x11, v16.d[0]
	mov	x12, v16.d[1]
	asr	x13, x12, #63		/* mask: -1 if top bit set */
	lsr	x14, x11, #63
	lsl	x11, x11, #1
	lsl	x12, x12, #1
	orr	x12, x12, x14
	and	x14, x13, #1
	and	x13, x13, x7
	eor	x11, x11, x14
	eor	x12, x12, x13
	fmov	d16, x11
	ins	v16.d[1], x12
	add	x10, x19, #GCM256_POWERS_OFF
	str	q16, [x10, #0]
	eor	x14, x11, x12
	str	x14, [x10, #136]		/* swapped pair order: index 0 -> slot 1 */
	mov	x12, #16
	mov	x15, #1
LSYM(init256_loop):
	bl	LSYM(gcm256_mul_h1)
	str	q16, [x10, x12]
	mov	x11, v16.d[0]
	mov	x13, v16.d[1]
	eor	x14, x11, x13
	eor	x16, x15, #1
	add	x16, x10, x16, lsl #3
	str	x14, [x16, #128]
	add	x12, x12, #16
	add	x15, x15, #1
	cmp	x12, #128
	b.lo	LSYM(init256_loop)
	ldr	q14, [sp, #128]
	ldp	q12, q13, [sp, #96]
	ldp	q10, q11, [sp, #64]
	ldp	q8, q9, [sp, #32]
	ldp	x29, x30, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #144
	ret
FUNC_END SYM(hw_gcm256_arm64_init_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm256_arm64_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                               const uint8_t *aad, size_t aad_len,
 *                               const uint8_t *in, size_t len, uint8_t *out)
 *   Uses stitched 8-block AES-256-CTR + GHASH for chunks >= 128B (in-place safe).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm256_arm64_seal_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x29, x30, [sp, #STK_X29]
	stp	q8, q9, [sp, #(STK_VEC + 0)]
	stp	q10, q11, [sp, #(STK_VEC + 32)]
	stp	q12, q13, [sp, #(STK_VEC + 64)]
	stp	q14, q15, [sp, #(STK_VEC + 96)]

	mov	x19, x0
	mov	x20, x1
	mov	x21, x2
	mov	x22, x3
	mov	x23, x4
	mov	x24, x5
	mov	x25, x6

	LOAD_RK15 x19
	add	x10, x19, #GCM256_POWERS_OFF
	movz	x7, #0xc200, lsl #48

	/* Build J0 base = nonce[0..11] || 0 in v15 */
	ldr	d15, [x20]
	ldr	w11, [x20, #8]
	mov	v15.s[2], w11
	mov	v15.s[3], wzr

	/* Hash AAD first so stitched CTR+GHASH feeds straight into v16 */
	movi	v16.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm256_ghash_buf)

	mov	x13, x23		/* cur in */
	mov	x14, x24		/* remaining len */
	mov	x15, x25		/* cur out */
	mov	w16, #2			/* CTR counter */

	cmp	x14, #128
	b.lo	LSYM(seal256_tail_ctr)

	/* Prologue: encrypt first 8 blocks (128B) into [x15] */
	PREP_CTR8_256
	AES256_ROUND8 v0
	AES256_ROUND8 v1
	AES256_ROUND8 v2
	AES256_ROUND8 v3
	AES256_ROUND8 v4
	AES256_ROUND8 v5
	AES256_ROUND8 v6
	AES256_ROUND8 v7
	AES256_ROUND8 v8
	AES256_ROUND8 v9
	AES256_ROUND8 v10
	AES256_ROUND8 v11
	AES256_ROUND8 v12
	aese	v21.16b, v13.16b
	aese	v22.16b, v13.16b
	aese	v23.16b, v13.16b
	aese	v24.16b, v13.16b
	aese	v25.16b, v13.16b
	aese	v26.16b, v13.16b
	aese	v27.16b, v13.16b
	aese	v28.16b, v13.16b
	eor	v21.16b, v21.16b, v14.16b
	eor	v22.16b, v22.16b, v14.16b
	eor	v23.16b, v23.16b, v14.16b
	eor	v24.16b, v24.16b, v14.16b
	eor	v25.16b, v25.16b, v14.16b
	eor	v26.16b, v26.16b, v14.16b
	eor	v27.16b, v27.16b, v14.16b
	eor	v28.16b, v28.16b, v14.16b
	XOR_STORE8_256 x13, x15
	mov	x11, x15		/* prev ciphertext ptr for GHASH */
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.lo	LSYM(seal256_finish_last128)

	/* Main stitched loop: encrypt current 128B (v21..v28) while GHASHing prev 128B ([x11]).
	 * Pinned v0..v14 = rk[0..14], v15 = J0, v16 = Y, v17..v19 = (lo, mid, hi).
	 * Uses 2-block interleaved Karatsuba with pre-XORed halves and 2-PMULL reduction. */
	.p2align 4
LSYM(seal256_stitch_loop):
	PREP_CTR8_256

	AES256_ROUND8 v0
	ldr	q20, [x11, #0]
	ldr	q29, [x10, #112]		/* H'^8 */
	ldr	d31, [x10, #176]		/* H'^8_x (swapped pair order) */
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b

	AES256_ROUND8 v1
	CLMUL256_SET_PX v17, v18, v19, v20, v29, v31, v30

	AES256_ROUND8 v2
	ldp	q20, q29, [x11, #16]		/* blk1, blk2 */
	ldr	q31, [x10, #96]			/* H'^7 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v3
	ldr	d30, [x10, #184]		/* H'^7_x */
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v4
	ldr	q31, [x10, #80]			/* H'^6 */
	ldr	d30, [x10, #160]		/* H'^6_x */
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v5
	ldp	q20, q29, [x11, #48]		/* blk3, blk4 */
	ldr	q31, [x10, #64]			/* H'^5 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v6
	ldr	d30, [x10, #168]		/* H'^5_x */
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v7
	ldr	q31, [x10, #48]			/* H'^4 */
	ldr	d30, [x10, #144]		/* H'^4_x */
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v8
	ldp	q20, q29, [x11, #80]		/* blk5, blk6 */
	ldr	q31, [x10, #32]			/* H'^3 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v9
	ldr	d30, [x10, #152]		/* H'^3_x */
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v10
	ldr	q31, [x10, #16]			/* H'^2 */
	ldr	d30, [x10, #128]		/* H'^2_x */
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v11
	ldr	q20, [x11, #112]		/* blk7 */
	ldr	q31, [x10, #0]			/* H'^1 */
	BSWAP16_256 v20, v20

	AES256_ROUND8 v12
	ldr	d30, [x10, #136]		/* H'^1_x */
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	aese	v21.16b, v13.16b
	aese	v22.16b, v13.16b
	aese	v23.16b, v13.16b
	aese	v24.16b, v13.16b
	aese	v25.16b, v13.16b
	aese	v26.16b, v13.16b
	aese	v27.16b, v13.16b
	aese	v28.16b, v13.16b
	GCM256_REDUCE v16, v17, v18, v19, v20, v29, v30

	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v14.16b
	eor	v22.16b, v22.16b, v14.16b
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	ldp	q29, q30, [x13, #32]
	eor	v23.16b, v23.16b, v14.16b
	eor	v24.16b, v24.16b, v14.16b
	eor	v23.16b, v23.16b, v29.16b
	eor	v24.16b, v24.16b, v30.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	ldp	q29, q30, [x13, #64]
	eor	v25.16b, v25.16b, v14.16b
	eor	v26.16b, v26.16b, v14.16b
	eor	v25.16b, v25.16b, v29.16b
	eor	v26.16b, v26.16b, v30.16b
	ldp	q29, q30, [x13, #96]
	eor	v27.16b, v27.16b, v14.16b
	eor	v28.16b, v28.16b, v14.16b
	eor	v27.16b, v27.16b, v29.16b
	eor	v28.16b, v28.16b, v30.16b
	stp	q25, q26, [x15, #64]
	stp	q27, q28, [x15, #96]
	mov	x11, x15
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.hs	LSYM(seal256_stitch_loop)

LSYM(seal256_finish_last128):
	/* 2-block interleaved GHASH of the final stitched 128B ciphertext block at [x11] */
	ldp	q20, q22, [x11, #0]
	ldp	q23, q21, [x10, #96]
	ldr	q28, [x10, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	eor	v20.16b, v20.16b, v16.16b
	pmull	v17.1q, v20.1d, v21.1d
	pmull	v24.1q, v22.1d, v23.1d
	pmull2	v19.1q, v20.2d, v21.2d
	pmull2	v25.1q, v22.2d, v23.2d
	ext	v26.16b, v20.16b, v20.16b, #8
	ext	v27.16b, v22.16b, v22.16b, #8
	eor	v17.16b, v17.16b, v24.16b
	eor	v19.16b, v19.16b, v25.16b
	eor	v20.16b, v20.16b, v26.16b
	eor	v22.16b, v22.16b, v27.16b
	ins	v20.d[1], v22.d[0]
	pmull	v18.1q, v20.1d, v28.1d
	pmull2	v24.1q, v20.2d, v28.2d
	eor	v18.16b, v18.16b, v24.16b
	ldp	q20, q22, [x11, #32]
	ldp	q23, q21, [x10, #64]
	ldr	q28, [x10, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27
	ldp	q20, q22, [x11, #64]
	ldp	q23, q21, [x10, #32]
	ldr	q28, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27
	ldp	q20, q22, [x11, #96]
	ldp	q23, q21, [x10, #0]
	ldr	q28, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v22, v22
	CLMUL256_ACC2_PX v17, v18, v19, v20, v21, v22, v23, v28, v24, v25, v26, v27
	GCM256_REDUCE v16, v17, v18, v19, v20, v21, v22

LSYM(seal256_tail_ctr):
	cbz	x14, LSYM(seal256_tag)
	mov	x26, x15
	mov	x23, x14
	bl	LSYM(gcm256_ctr_from)
	mov	x11, x26
	mov	x12, x23
	bl	LSYM(gcm256_ghash_buf)

LSYM(seal256_tag):
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q20, [sp, #STK_TMP]
	eor	v16.16b, v16.16b, v20.16b
	bl	LSYM(gcm256_mul_h1)
	BSWAP16_256 v16, v16

	mov	v21.16b, v15.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	eor	v16.16b, v16.16b, v21.16b
	str	q16, [x25, x24]

	stp	xzr, xzr, [sp, #STK_TMP]
	ldp	q14, q15, [sp, #(STK_VEC + 96)]
	ldp	q12, q13, [sp, #(STK_VEC + 64)]
	ldp	q10, q11, [sp, #(STK_VEC + 32)]
	ldp	q8, q9, [sp, #(STK_VEC + 0)]
	ldp	x29, x30, [sp, #STK_X29]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_gcm256_arm64_seal_asm)

/* --------------------------------------------------------------------------
 * int hw_gcm256_arm64_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                              const uint8_t *aad, size_t aad_len,
 *                              const uint8_t *in, size_t len, uint8_t *out)
 * Note: len excludes the 16-byte tag. Returns 0 on valid tag, -1 on mismatch.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm256_arm64_open_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x29, x30, [sp, #STK_X29]
	stp	q8, q9, [sp, #(STK_VEC + 0)]
	stp	q10, q11, [sp, #(STK_VEC + 32)]
	stp	q12, q13, [sp, #(STK_VEC + 64)]
	stp	q14, q15, [sp, #(STK_VEC + 96)]

	mov	x19, x0
	mov	x20, x1
	mov	x21, x2
	mov	x22, x3
	mov	x23, x4
	mov	x24, x5
	mov	x25, x6

	add	x10, x19, #GCM256_POWERS_OFF
	movz	x7, #0xc200, lsl #48

	/* Compute expected tag BEFORE loading AES round keys so v0..v11 pin H'^1..H'^8 + {H'_x}! */
	movi	v16.16b, #0
	bl	LSYM(gcm256_ghash_open_all)

	LOAD_RK15 x19

	ldr	d15, [x20]
	ldr	w11, [x20, #8]
	mov	v15.s[2], w11
	mov	v15.s[3], wzr

	mov	v21.16b, v15.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	eor	v16.16b, v16.16b, v21.16b
	str	q16, [sp, #STK_TAG]

	add	x11, x23, x24
	ldp	x12, x13, [sp, #STK_TAG]
	ldp	x14, x15, [x11]
	eor	x12, x12, x14
	eor	x13, x13, x15
	orr	x12, x12, x13
	cbnz	x12, LSYM(gcm256_open_fail)

	mov	x13, x23
	mov	x14, x24
	mov	x15, x25
	mov	w16, #2
	bl	LSYM(gcm256_ctr_from)
	mov	w0, #0
	b	LSYM(gcm256_open_ret)

LSYM(gcm256_open_fail):
	cbz	x24, LSYM(gcm256_open_ret_err)
	mov	x11, x25
	mov	x12, x24
LSYM(gcm256_zero16):
	cmp	x12, #16
	b.lo	LSYM(gcm256_zero1)
	stp	xzr, xzr, [x11], #16
	sub	x12, x12, #16
	b	LSYM(gcm256_zero16)
LSYM(gcm256_zero1):
	cbz	x12, LSYM(gcm256_open_ret_err)
	strb	wzr, [x11], #1
	sub	x12, x12, #1
	b	LSYM(gcm256_zero1)

LSYM(gcm256_open_ret_err):
	mov	w0, #-1

LSYM(gcm256_open_ret):
	stp	xzr, xzr, [sp, #STK_TAG]
	stp	xzr, xzr, [sp, #STK_TMP]
	ldp	q14, q15, [sp, #(STK_VEC + 96)]
	ldp	q12, q13, [sp, #(STK_VEC + 64)]
	ldp	q10, q11, [sp, #(STK_VEC + 32)]
	ldp	q8, q9, [sp, #(STK_VEC + 0)]
	ldp	x29, x30, [sp, #STK_X29]
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_gcm256_arm64_open_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
