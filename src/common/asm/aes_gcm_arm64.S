/*
 * src/common/asm/aes_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-128-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2.
 *
 * Optimizations:
 *   - Stitched 8-block AES-128-CTR + GHASH loop in hw_gcm_arm64_seal_asm: keeps all 11
 *     round keys pinned in v0..v10, J0 in v11, GHASH state Y in v12, Karatsuba accumulators
 *     in v13..v15, and interleaves aese/aesmc fused pairs with pmull/pmull2 of the previous
 *     8 ciphertext blocks (in-place safe when in == out).
 *   - Gueron 2-PMULL polynomial reduction (0xc200000000000000) with pre-shifted H'^1..H'^8
 *     at offset 208 and pre-XORed Karatsuba halves (lo^hi) at offset 336 (eliminates the
 *     31-instruction shift/mask reduction and per-block h ext/eor).
 *   - Parallel counter increment in PREP_CTR8 (breaks the serial w16 dependency chain).
 *   - Saves/restores q8..q15 properly per AAPCS64; zero x18/w18 usage.
 *   - Open remains strictly verify-before-decrypt and zeroes out on tag mismatch.
 *
 * C declarations (matching hw_aes128 / hw_aes128gcm in include/holywisp/aead.h):
 *   void hw_aes128_encrypt_arm64_asm(const hw_aes128 *k, const uint8_t in[16], uint8_t out[16]);
 *   void hw_ghash_arm64_asm(uint8_t y[16], const uint64_t htable_powers[16],
 *                           const uint8_t *p, size_t len);
 *   void hw_gcm_arm64_seal_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                              const uint8_t *aad, size_t aad_len,
 *                              const uint8_t *in, size_t len, uint8_t *out);
 *   int  hw_gcm_arm64_open_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                              const uint8_t *aad, size_t aad_len,
 *                              const uint8_t *in, size_t len, uint8_t *out);
 *
 * Struct offsets in hw_aes128gcm:
 *   g->aes.rk                == 0   (176 bytes, 11 x 16B big-endian words; rev32 on load)
 *   g->htable[GCM_HW_POWERS] == 208 (128 bytes, H^1..H^8 reflected GHASH elements)
 *
 * Runtime feature detection:
 *   Linux:  getauxval(AT_HWCAP) & (HWCAP_AES | HWCAP_PMULL) == (HWCAP_AES | HWCAP_PMULL).
 *   macOS:  sysctlbyname("hw.optional.arm.FEAT_AES") == 1 && FEAT_PMULL == 1.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

.equ GCM_RK_OFF,     0
.equ GCM_POWERS_OFF, 208

/* Stack frame layout for seal/open (16-byte aligned, total 272 bytes):
 *   [sp +   0.. 63]  saved x19..x26
 *   [sp +  64.. 79]  saved x29, x30
 *   [sp +  80.. 95]  tag / J0 mask scratch (16B)
 *   [sp +  96..111]  lengths / tail block scratch (16B)
 *   [sp + 112..127]  extra 16B scratch (keystream tail)
 *   [sp + 128..255]  saved q8..q15 (128B)
 */
.equ STK_X29,  64
.equ STK_TAG,  80
.equ STK_TMP,  96
.equ STK_KS,   112
.equ STK_VEC,  128
.equ STK_SIZE, 256

/* Load all 11 AES-128 round keys from [ptr] into v0..v10 with rev32. */
.macro LOAD_RK11 ptr
	ldp	q0, q1, [\ptr, #0]
	ldp	q2, q3, [\ptr, #32]
	ldp	q4, q5, [\ptr, #64]
	ldp	q6, q7, [\ptr, #96]
	ldp	q8, q9, [\ptr, #128]
	ldr	q10, [\ptr, #160]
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
.endm

/* Single AES-128 block encrypt in register reg using rk in v0..v10. */
.macro AES_ENC1 reg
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
	eor	\reg\().16b, \reg\().16b, v10.16b
.endm

/* One fused AES round across 8 independent blocks in v21..v28. */
.macro AES_ROUND8 rk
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
.macro BSWAP16 dst, src
	ext	\dst\().16b, \src\().16b, \src\().16b, #8
	rev64	\dst\().16b, \dst\().16b
.endm

/* Initialize Karatsuba accumulators (lo, mid, hi) with x * h using precomputed hx (lo^hi in d[0]). */
.macro CLMUL_SET_PX lo, mid, hi, x, h, hx, t1
	pmull	\lo\().1q, \x\().1d, \h\().1d
	pmull2	\hi\().1q, \x\().2d, \h\().2d
	ext	\t1\().16b, \x\().16b, \x\().16b, #8
	eor	\x\().16b, \x\().16b, \t1\().16b
	pmull	\mid\().1q, \x\().1d, \hx\().1d
.endm

/* Karatsuba accumulate x * h using precomputed hx (lo^hi in d[0]). */
.macro CLMUL_ACC_PX lo, mid, hi, x, h, hx, t1, t2
	pmull	\t1\().1q, \x\().1d, \h\().1d
	pmull2	\t2\().1q, \x\().2d, \h\().2d
	eor	\lo\().16b, \lo\().16b, \t1\().16b
	eor	\hi\().16b, \hi\().16b, \t2\().16b
	ext	\t1\().16b, \x\().16b, \x\().16b, #8
	eor	\x\().16b, \x\().16b, \t1\().16b
	pmull	\t1\().1q, \x\().1d, \hx\().1d
	eor	\mid\().16b, \mid\().16b, \t1\().16b
.endm

/* 2-block interleaved Karatsuba accumulate using precomputed hx12 = {h1_lo^h1_hi, h2_lo^h2_hi}.
 * Clobbers x1, x2, t1, t2, t3, t4. */
.macro CLMUL_ACC2_PX lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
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

/* Gueron 2-PMULL reduction mod (x^128 + x^127 + x^126 + x^121 + 1) using x7 = 0xc200000000000000.
 * Zero shifts, zero zero-register! Requires H' = (H << 1) mod P_c2. */
.macro GCM_REDUCE dst, lo, mid, hi, poly, t1, t2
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

/* Internal helper: multiply v12 by H'^1 (at [x10]) into v12.
 * Requires x7 = 0xc200000000000000. Clobbers: v13..v19. Preserves v0..v11. */
	.text
	.p2align 4
LSYM(gcm_mul_h1):
	mov	v16.16b, v12.16b
	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]		/* H'^1_x (swapped pair order) */
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	ret

/* Internal helper: absorb x12 bytes at [x11] into GHASH state v12 using H'^1..H'^8 at [x10]
 * and swapped-pair Karatsuba halves at [x10, #128..#184].
 * Uses 2-block interleaved Karatsuba + 2-PMULL reduction (zero shifts, zero zero-reg).
 * Uses sp + STK_TMP for partial tail block (< 16 bytes).
 * Requires x7 = 0xc200000000000000. Preserves x7, x10, x19..x26, v0..v11. */
	.p2align 4
LSYM(gcm_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

	cmp	x12, #128
	b.lo	LSYM(gh_loop16_check)

	.p2align 4
LSYM(gh_loop128):
	/* Blocks 0 & 1 (H'^8, H'^7) */
	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #96]		/* q19=H'^7, q17=H'^8 */
	ldr	q24, [x10, #176]		/* q24={H'^8_x, H'^7_x} */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	pmull	v13.1q, v16.1d, v17.1d
	pmull	v20.1q, v18.1d, v19.1d
	pmull2	v15.1q, v16.2d, v17.2d
	pmull2	v21.1q, v18.2d, v19.2d
	ext	v22.16b, v16.16b, v16.16b, #8
	ext	v23.16b, v18.16b, v18.16b, #8
	eor	v13.16b, v13.16b, v20.16b
	eor	v15.16b, v15.16b, v21.16b
	eor	v16.16b, v16.16b, v22.16b
	eor	v18.16b, v18.16b, v23.16b
	ins	v16.d[1], v18.d[0]
	pmull	v14.1q, v16.1d, v24.1d
	pmull2	v20.1q, v16.2d, v24.2d
	eor	v14.16b, v14.16b, v20.16b

	/* Blocks 2 & 3 (H'^6, H'^5) */
	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x10, #64]		/* q19=H'^5, q17=H'^6 */
	ldr	q24, [x10, #160]		/* q24={H'^6_x, H'^5_x} */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	/* Blocks 4 & 5 (H'^4, H'^3) */
	ldp	q16, q18, [x11, #64]
	ldp	q19, q17, [x10, #32]		/* q19=H'^3, q17=H'^4 */
	ldr	q24, [x10, #144]		/* q24={H'^4_x, H'^3_x} */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	/* Blocks 6 & 7 (H'^2, H'^1) */
	ldp	q16, q18, [x11, #96]
	ldp	q19, q17, [x10, #0]		/* q19=H'^1, q17=H'^2 */
	ldr	q24, [x10, #128]		/* q24={H'^2_x, H'^1_x} */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh_loop128)

LSYM(gh_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gh_tail)

	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]
	.p2align 4
LSYM(gh_loop16):
	ldr	q16, [x11], #16
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v18, v20
	sub	x12, x12, #16
	cmp	x12, #16
	b.hs	LSYM(gh_loop16)

LSYM(gh_tail):
	cbz	x12, LSYM(gh_done)
	stp	xzr, xzr, [x13]
	mov	x14, #0
LSYM(gh_copy):
	ldrb	w15, [x11, x14]
	strb	w15, [x13, x14]
	add	x14, x14, #1
	cmp	x14, x12
	b.lo	LSYM(gh_copy)

	ldr	q16, [x13]
	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18

LSYM(gh_done):
	ldp	x29, x30, [sp], #16
	ret

/* Dedicated open-path GHASH helper: pins H'^1..H'^8 in v0..v7 and {H'_x} pairs in v8..v11
 * (zero H-table loads inside the 128B loop, zero ext on hx, and processes blocks 1..7 in
 * parallel before folding v12 into block 0!).
 * Caller must have already saved q8..q15 and set x7=0xc200000000000000, x10=hp, v12=Y.
 * Processes (x11, x12) = (aad, aad_len) followed by (x23, x24) = (ct, ct_len),
 * then appends length block and multiplies by H'^1.
 * Leaves final reflected GHASH in v12. */
	.p2align 4
LSYM(gcm_ghash_open_all):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)
	ldp	q0, q1, [x10, #0]		/* H'^1, H'^2 */
	ldp	q2, q3, [x10, #32]		/* H'^3, H'^4 */
	ldp	q4, q5, [x10, #64]		/* H'^5, H'^6 */
	ldp	q6, q7, [x10, #96]		/* H'^7, H'^8 */
	ldp	q8, q9, [x10, #128]		/* {H'^2_x, H'^1_x}, {H'^4_x, H'^3_x} */
	ldp	q10, q11, [x10, #160]		/* {H'^6_x, H'^5_x}, {H'^8_x, H'^7_x} */

	/* Pass 1: AAD (x21, x22) */
	mov	x11, x21
	mov	x12, x22
	mov	w9, #0
LSYM(gho_pass_start):
	cmp	x12, #128
	b.lo	LSYM(gho_loop16_check)

	.p2align 4
LSYM(gho_loop128):
	/* Blocks 2..7 first so they do NOT wait on v12 from previous iteration's GCM_REDUCE! */
	ldp	q16, q18, [x11, #32]		/* blk2, blk3 */
	ldp	q24, q25, [x11, #64]		/* blk4, blk5 */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	pmull	v13.1q, v16.1d, v5.1d		/* blk2 * H'^6 */
	pmull	v20.1q, v18.1d, v4.1d		/* blk3 * H'^5 */
	pmull2	v15.1q, v16.2d, v5.2d
	pmull2	v21.1q, v18.2d, v4.2d
	ext	v22.16b, v16.16b, v16.16b, #8
	ext	v23.16b, v18.16b, v18.16b, #8
	eor	v13.16b, v13.16b, v20.16b
	eor	v15.16b, v15.16b, v21.16b
	eor	v16.16b, v16.16b, v22.16b
	eor	v18.16b, v18.16b, v23.16b
	ins	v16.d[1], v18.d[0]
	pmull	v14.1q, v16.1d, v10.1d
	pmull2	v20.1q, v16.2d, v10.2d
	eor	v14.16b, v14.16b, v20.16b

	BSWAP16 v24, v24
	BSWAP16 v25, v25
	CLMUL_ACC2_PX v13, v14, v15, v24, v3, v25, v2, v9, v20, v21, v22, v23

	ldp	q16, q18, [x11, #96]		/* blk6, blk7 */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v1, v18, v0, v8, v20, v21, v22, v23

	/* Now blocks 0 & 1 (H'^8, H'^7) — fold v12 into blk0 */
	ldp	q16, q18, [x11, #0]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_PX v13, v14, v15, v16, v7, v18, v6, v11, v20, v21, v22, v23

	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gho_loop128)

LSYM(gho_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gho_tail)

	.p2align 4
LSYM(gho_loop16):
	ldr	q16, [x11], #16
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8	/* H'^1_x in d[0] */
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	sub	x12, x12, #16
	cmp	x12, #16
	b.hs	LSYM(gho_loop16)

LSYM(gho_tail):
	cbz	x12, LSYM(gho_pass_done)
	stp	xzr, xzr, [x13]
	mov	x14, #0
LSYM(gho_copy):
	ldrb	w15, [x11, x14]
	strb	w15, [x13, x14]
	add	x14, x14, #1
	cmp	x14, x12
	b.lo	LSYM(gho_copy)
	ldr	q16, [x13]
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18

LSYM(gho_pass_done):
	cbnz	w9, LSYM(gho_len_block)
	mov	w9, #1
	mov	x11, x23
	mov	x12, x24
	b	LSYM(gho_pass_start)

LSYM(gho_len_block):
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [x13]
	ldr	q16, [x13]
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	BSWAP16 v12, v12
	ldp	x29, x30, [sp], #16
	ret

/* Prepare 8 counter blocks in v21..v28 from base J0 in v11 and counter w16.
 * Breaks the serial w16 dependency chain using caller-saved w1..w6, w8, w9 (preserves x7!). */
.macro PREP_CTR8
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v23.16b, v11.16b
	mov	v24.16b, v11.16b
	mov	v25.16b, v11.16b
	mov	v26.16b, v11.16b
	mov	v27.16b, v11.16b
	mov	v28.16b, v11.16b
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
.macro XOR_STORE8 src, dst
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

/* Internal helper: AES-128-CTR from counter w16 with nonce base v11.
 * Reads x14 bytes from [x13], writes to [x15].
 * Uses SIMD vector counter (v13={c..c+3}, v14={c+4..c+7}, v15={8,8,8,8}) for the
 * 128B loop (eliminates 8 GPR->SIMD stalls per 128B) and overlaps plaintext loads
 * with the final AES round. Uses sp + STK_KS for partial tail block.
 * Preserves x7, x10, x19..x26, v0..v12. */
	.p2align 4
LSYM(gcm_ctr_from):
	cmp	x14, #128
	b.lo	LSYM(ctr_loop16_check)

	/* Initialize SIMD counter vectors v13=[c,c+1,c+2,c+3], v14=[c+4..c+7], v15=[8,8,8,8] */
	add	w1, w16, #1
	add	w2, w16, #2
	add	w3, w16, #3
	ins	v13.s[0], w16
	ins	v13.s[1], w1
	ins	v13.s[2], w2
	ins	v13.s[3], w3
	movi	v15.4s, #4
	add	v14.4s, v13.4s, v15.4s
	movi	v15.4s, #8

	.p2align 4
LSYM(ctr_loop128):
	rev32	v16.16b, v13.16b
	rev32	v17.16b, v14.16b
	add	v13.4s, v13.4s, v15.4s
	add	v14.4s, v14.4s, v15.4s
	add	w16, w16, #8
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v23.16b, v11.16b
	mov	v24.16b, v11.16b
	mov	v25.16b, v11.16b
	mov	v26.16b, v11.16b
	mov	v27.16b, v11.16b
	mov	v28.16b, v11.16b
	ins	v21.s[3], v16.s[0]
	ins	v22.s[3], v16.s[1]
	ins	v23.s[3], v16.s[2]
	ins	v24.s[3], v16.s[3]
	ins	v25.s[3], v17.s[0]
	ins	v26.s[3], v17.s[1]
	ins	v27.s[3], v17.s[2]
	ins	v28.s[3], v17.s[3]
	AES_ROUND8 v0
	AES_ROUND8 v1
	AES_ROUND8 v2
	AES_ROUND8 v3
	AES_ROUND8 v4
	AES_ROUND8 v5
	AES_ROUND8 v6
	AES_ROUND8 v7
	AES_ROUND8 v8
	/* Overlap input loads with final AES round (v16..v19, v29..v30 free!) */
	ldp	q16, q17, [x13, #0]
	aese	v21.16b, v9.16b
	aese	v22.16b, v9.16b
	ldp	q18, q19, [x13, #32]
	aese	v23.16b, v9.16b
	aese	v24.16b, v9.16b
	ldp	q20, q29, [x13, #64]
	aese	v25.16b, v9.16b
	aese	v26.16b, v9.16b
	ldp	q30, q31, [x13, #96]
	aese	v27.16b, v9.16b
	aese	v28.16b, v9.16b
	eor	v21.16b, v21.16b, v10.16b
	eor	v22.16b, v22.16b, v10.16b
	eor	v23.16b, v23.16b, v10.16b
	eor	v24.16b, v24.16b, v10.16b
	eor	v25.16b, v25.16b, v10.16b
	eor	v26.16b, v26.16b, v10.16b
	eor	v27.16b, v27.16b, v10.16b
	eor	v28.16b, v28.16b, v10.16b
	eor	v21.16b, v21.16b, v16.16b
	eor	v22.16b, v22.16b, v17.16b
	eor	v23.16b, v23.16b, v18.16b
	eor	v24.16b, v24.16b, v19.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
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
	b.hs	LSYM(ctr_loop128)

LSYM(ctr_loop16_check):
	cmp	x14, #16
	b.lo	LSYM(ctr_tail)

	.p2align 4
LSYM(ctr_loop16):
	mov	v21.16b, v11.16b
	rev	w17, w16
	mov	v21.s[3], w17
	add	w16, w16, #1
	AES_ENC1 v21
	ldr	q29, [x13], #16
	eor	v21.16b, v21.16b, v29.16b
	str	q21, [x15], #16
	sub	x14, x14, #16
	cmp	x14, #16
	b.hs	LSYM(ctr_loop16)

LSYM(ctr_tail):
	cbz	x14, LSYM(ctr_done)
	mov	v21.16b, v11.16b
	rev	w17, w16
	mov	v21.s[3], w17
	AES_ENC1 v21
	add	x11, sp, #STK_KS
	str	q21, [x11]
	mov	x12, #0
LSYM(ctr_tail_loop):
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
	add	x12, x12, #1
	cmp	x12, x14
	b.lo	LSYM(ctr_tail_loop)
	stp	xzr, xzr, [x11]

LSYM(ctr_done):
	ret

/* --------------------------------------------------------------------------
 * void hw_aes128_encrypt_arm64_asm(const hw_aes128 *k, const uint8_t in[16], uint8_t out[16])
 *   x0 = k, x1 = in, x2 = out
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_aes128_encrypt_arm64_asm), 4
	stp	q8, q9, [sp, #-48]!
	str	q10, [sp, #32]
	LOAD_RK11 x0
	ldr	q21, [x1]
	AES_ENC1 v21
	str	q21, [x2]
	ldr	q10, [sp, #32]
	ldp	q8, q9, [sp], #48
	ret
FUNC_END SYM(hw_aes128_encrypt_arm64_asm)

/* --------------------------------------------------------------------------
 * void hw_ghash_arm64_asm(uint8_t y[16], const uint64_t htable_powers[16],
 *                         const uint8_t *p, size_t len)
 *   x0 = y (in/out reflected 16B state), x1 = hp[8], x2 = p, x3 = len
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_ghash_arm64_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x29, x30, [sp, #STK_X29]
	stp	q12, q13, [sp, #(STK_VEC + 64)]
	stp	q14, q15, [sp, #(STK_VEC + 96)]
	ldr	q12, [x0]
	movz	x7, #0xc200, lsl #48
	mov	x10, x1
	mov	x11, x2
	mov	x12, x3
	bl	LSYM(gcm_ghash_buf)
	str	q12, [x0]
	ldp	q14, q15, [sp, #(STK_VEC + 96)]
	ldp	q12, q13, [sp, #(STK_VEC + 64)]
	ldp	x29, x30, [sp, #STK_X29]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_ghash_arm64_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm_arm64_seal_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                            const uint8_t *aad, size_t aad_len,
 *                            const uint8_t *in, size_t len, uint8_t *out)
 *   x0 = g, x1 = nonce, x2 = aad, x3 = aad_len, x4 = in, x5 = len, x6 = out
 *   Uses stitched 8-block AES-128-CTR + GHASH for chunks >= 128B.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm_arm64_seal_asm), 4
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

	mov	x19, x0			/* g */
	mov	x20, x1			/* nonce */
	mov	x21, x2			/* aad */
	mov	x22, x3			/* aad_len */
	mov	x23, x4			/* in */
	mov	x24, x5			/* len */
	mov	x25, x6			/* out */

	LOAD_RK11 x19
	add	x10, x19, #GCM_POWERS_OFF
	movz	x7, #0xc200, lsl #48

	/* Build J0 base = nonce[0..11] || 0 in v11 */
	ldr	d11, [x20]
	ldr	w11, [x20, #8]
	mov	v11.s[2], w11
	mov	v11.s[3], wzr

	/* Hash AAD first so stitched CTR+GHASH feeds straight into v12 */
	movi	v12.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm_ghash_buf)

	mov	x13, x23		/* cur in */
	mov	x14, x24		/* remaining len */
	mov	x15, x25		/* cur out */
	mov	w16, #2			/* CTR counter */

	cmp	x14, #128
	b.lo	LSYM(seal_tail_ctr)

	/* Prologue: encrypt first 8 blocks (128B) into [x15], advancing pointers */
	PREP_CTR8
	AES_ROUND8 v0
	AES_ROUND8 v1
	AES_ROUND8 v2
	AES_ROUND8 v3
	AES_ROUND8 v4
	AES_ROUND8 v5
	AES_ROUND8 v6
	AES_ROUND8 v7
	AES_ROUND8 v8
	aese	v21.16b, v9.16b
	aese	v22.16b, v9.16b
	aese	v23.16b, v9.16b
	aese	v24.16b, v9.16b
	aese	v25.16b, v9.16b
	aese	v26.16b, v9.16b
	aese	v27.16b, v9.16b
	aese	v28.16b, v9.16b
	eor	v21.16b, v21.16b, v10.16b
	eor	v22.16b, v22.16b, v10.16b
	eor	v23.16b, v23.16b, v10.16b
	eor	v24.16b, v24.16b, v10.16b
	eor	v25.16b, v25.16b, v10.16b
	eor	v26.16b, v26.16b, v10.16b
	eor	v27.16b, v27.16b, v10.16b
	eor	v28.16b, v28.16b, v10.16b
	XOR_STORE8 x13, x15
	mov	x11, x15		/* prev ciphertext ptr for GHASH */
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.lo	LSYM(seal_finish_last128)

	/* Main stitched loop: encrypt current 128B (v21..v28) while smoothly interleaving
	 * 1 GHASH block per AES round (matches aes256's 1.73 ops/cycle balance, zero ins/ext on hx!). */
	.p2align 4
LSYM(seal_stitch_loop):
	PREP_CTR8

	AES_ROUND8 v0
	ldr	q16, [x11, #0]
	ldr	q17, [x10, #112]		/* H'^8 */
	ldr	d19, [x10, #176]		/* H'^8_x (swapped pair order) */
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b

	AES_ROUND8 v1
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18

	ldp	q16, q29, [x11, #16]		/* blk1, blk2 */
	ldr	q17, [x10, #96]			/* H'^7 */
	ldr	d19, [x10, #184]		/* H'^7_x */
	BSWAP16 v16, v16
	AES_ROUND8 v2
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q17, [x10, #80]			/* H'^6 */
	ldr	d19, [x10, #160]		/* H'^6_x */
	BSWAP16 v29, v29
	AES_ROUND8 v3
	CLMUL_ACC_PX v13, v14, v15, v29, v17, v19, v18, v20

	ldp	q16, q29, [x11, #48]		/* blk3, blk4 */
	ldr	q17, [x10, #64]			/* H'^5 */
	ldr	d19, [x10, #168]		/* H'^5_x */
	BSWAP16 v16, v16
	AES_ROUND8 v4
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q17, [x10, #48]			/* H'^4 */
	ldr	d19, [x10, #144]		/* H'^4_x */
	BSWAP16 v29, v29
	AES_ROUND8 v5
	CLMUL_ACC_PX v13, v14, v15, v29, v17, v19, v18, v20

	ldp	q16, q29, [x11, #80]		/* blk5, blk6 */
	ldr	q17, [x10, #32]			/* H'^3 */
	ldr	d19, [x10, #152]		/* H'^3_x */
	BSWAP16 v16, v16
	AES_ROUND8 v6
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q17, [x10, #16]			/* H'^2 */
	ldr	d19, [x10, #128]		/* H'^2_x */
	BSWAP16 v29, v29
	AES_ROUND8 v7
	CLMUL_ACC_PX v13, v14, v15, v29, v17, v19, v18, v20

	ldr	q16, [x11, #112]		/* blk7 */
	ldr	q17, [x10, #0]			/* H'^1 */
	ldr	d19, [x10, #136]		/* H'^1_x */
	BSWAP16 v16, v16
	AES_ROUND8 v8
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	/* Keep GCM_REDUCE + final round + overlapped loads/stores tightly scheduled */
	aese	v21.16b, v9.16b
	aese	v22.16b, v9.16b
	aese	v23.16b, v9.16b
	aese	v24.16b, v9.16b
	aese	v25.16b, v9.16b
	aese	v26.16b, v9.16b
	aese	v27.16b, v9.16b
	aese	v28.16b, v9.16b
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18

	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v10.16b
	eor	v22.16b, v22.16b, v10.16b
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	ldp	q29, q30, [x13, #32]
	eor	v23.16b, v23.16b, v10.16b
	eor	v24.16b, v24.16b, v10.16b
	eor	v23.16b, v23.16b, v29.16b
	eor	v24.16b, v24.16b, v30.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	ldp	q29, q30, [x13, #64]
	eor	v25.16b, v25.16b, v10.16b
	eor	v26.16b, v26.16b, v10.16b
	eor	v25.16b, v25.16b, v29.16b
	eor	v26.16b, v26.16b, v30.16b
	ldp	q29, q30, [x13, #96]
	eor	v27.16b, v27.16b, v10.16b
	eor	v28.16b, v28.16b, v10.16b
	eor	v27.16b, v27.16b, v29.16b
	eor	v28.16b, v28.16b, v30.16b
	stp	q25, q26, [x15, #64]
	stp	q27, q28, [x15, #96]
	mov	x11, x15
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.hs	LSYM(seal_stitch_loop)

LSYM(seal_finish_last128):
	/* GHASH the final stitched 128B ciphertext block at [x11] */
	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #96]
	ldr	q24, [x10, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	pmull	v13.1q, v16.1d, v17.1d
	pmull	v20.1q, v18.1d, v19.1d
	pmull2	v15.1q, v16.2d, v17.2d
	pmull2	v21.1q, v18.2d, v19.2d
	ext	v22.16b, v16.16b, v16.16b, #8
	ext	v23.16b, v18.16b, v18.16b, #8
	eor	v13.16b, v13.16b, v20.16b
	eor	v15.16b, v15.16b, v21.16b
	eor	v16.16b, v16.16b, v22.16b
	eor	v18.16b, v18.16b, v23.16b
	ins	v16.d[1], v18.d[0]
	pmull	v14.1q, v16.1d, v24.1d
	pmull2	v20.1q, v16.2d, v24.2d
	eor	v14.16b, v14.16b, v20.16b
	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x10, #64]
	ldr	q24, [x10, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	ldp	q16, q18, [x11, #64]
	ldp	q19, q17, [x10, #32]
	ldr	q24, [x10, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	ldp	q16, q18, [x11, #96]
	ldp	q19, q17, [x10, #0]
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_PX v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18

LSYM(seal_tail_ctr):
	cbz	x14, LSYM(seal_tag)
	mov	x26, x15		/* start of remaining ciphertext */
	mov	x23, x14		/* remaining length */
	bl	LSYM(gcm_ctr_from)
	mov	x11, x26
	mov	x12, x23
	bl	LSYM(gcm_ghash_buf)

LSYM(seal_tag):
	lsl	x11, x24, #3		/* len * 8 */
	lsl	x12, x22, #3		/* aad_len * 8 */
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q16, [sp, #STK_TMP]
	eor	v12.16b, v12.16b, v16.16b
	bl	LSYM(gcm_mul_h1)
	BSWAP16 v12, v12

	/* Mask with E(rk, nonce || 1) and write tag to out + len */
	mov	v21.16b, v11.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES_ENC1 v21
	eor	v12.16b, v12.16b, v21.16b
	str	q12, [x25, x24]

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
FUNC_END SYM(hw_gcm_arm64_seal_asm)

/* --------------------------------------------------------------------------
 * int hw_gcm_arm64_open_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                           const uint8_t *aad, size_t aad_len,
 *                           const uint8_t *in, size_t len, uint8_t *out)
 *   x0 = g, x1 = nonce, x2 = aad, x3 = aad_len, x4 = in, x5 = len, x6 = out
 *   Returns 0 on valid tag, -1 on mismatch (with out[0..len-1] zeroed).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm_arm64_open_asm), 4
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

	mov	x19, x0			/* g */
	mov	x20, x1			/* nonce */
	mov	x21, x2			/* aad */
	mov	x22, x3			/* aad_len */
	mov	x23, x4			/* in */
	mov	x24, x5			/* len */
	mov	x25, x6			/* out */

	add	x10, x19, #GCM_POWERS_OFF
	movz	x7, #0xc200, lsl #48

	/* Compute expected tag BEFORE loading AES round keys so v0..v11 pin H'^1..H'^8 + {H'_x}! */
	movi	v12.16b, #0
	bl	LSYM(gcm_ghash_open_all)

	/* Load AES-128 round keys now (also avoids loading on invalid tags after tag compare!) */
	LOAD_RK11 x19

	/* Build J0 base = nonce[0..11] || 0 in v11 */
	ldr	d11, [x20]
	ldr	w11, [x20, #8]
	mov	v11.s[2], w11
	mov	v11.s[3], wzr

	mov	v21.16b, v11.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES_ENC1 v21
	eor	v12.16b, v12.16b, v21.16b
	str	q12, [sp, #STK_TAG]

	/* Constant-time 16-byte tag compare against in + len */
	add	x11, x23, x24
	ldp	x12, x13, [sp, #STK_TAG]
	ldp	x14, x15, [x11]
	eor	x12, x12, x14
	eor	x13, x13, x15
	orr	x12, x12, x13
	cbnz	x12, LSYM(gcm_open_fail)

	/* Valid tag: decrypt ciphertext into out */
	mov	x13, x23
	mov	x14, x24
	mov	x15, x25
	mov	w16, #2
	bl	LSYM(gcm_ctr_from)
	mov	w0, #0
	b	LSYM(gcm_open_ret)

LSYM(gcm_open_fail):
	/* Zero output buffer on authentication failure */
	cbz	x24, LSYM(gcm_open_ret_err)
	mov	x11, x25
	mov	x12, x24
LSYM(gcm_zero16):
	cmp	x12, #16
	b.lo	LSYM(gcm_zero1)
	stp	xzr, xzr, [x11], #16
	sub	x12, x12, #16
	b	LSYM(gcm_zero16)
LSYM(gcm_zero1):
	cbz	x12, LSYM(gcm_open_ret_err)
	strb	wzr, [x11], #1
	sub	x12, x12, #1
	b	LSYM(gcm_zero1)

LSYM(gcm_open_ret_err):
	mov	w0, #-1

LSYM(gcm_open_ret):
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
FUNC_END SYM(hw_gcm_arm64_open_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
