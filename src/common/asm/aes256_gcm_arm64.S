/*
 * src/common/asm/aes256_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-256-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2.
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
 *
 * Platform invariant:
 *   Only caller-saved vector registers (v0..v7, v16..v31) are used; x18 is never touched.
 *   Stack pointer sp stays 16-byte aligned at all times.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

.equ GCM256_RK_OFF,     0
.equ GCM256_POWERS_OFF, 272	/* offsetof(hw_aes256gcm, htable) + 4 * sizeof(uint64_t) */

/* Stack frame layout (16-byte aligned, total 400 bytes):
 *   [sp +   0.. 63]  saved x19..x26
 *   [sp +  64.. 79]  saved x29, x30
 *   [sp +  80.. 95]  tag / J0 mask scratch (16B)
 *   [sp +  96..111]  lengths / tail block scratch (16B)
 *   [sp + 112..127]  keystream tail scratch (16B)
 *   [sp + 128..367]  byte-swapped 15 x 16B AES-256 round keys (240B)
 */
.equ STK_X29,  64
.equ STK_TAG,  80
.equ STK_TMP,  96
.equ STK_KS,   112
.equ STK_RK,   128
.equ STK_SIZE, 368

/* Load and byte-swap all 15 AES-256 round keys from [rk_ptr] to [sp + STK_RK].
 * Clobbers: v0..v7, x11. */
.macro STORE_SW_RK256 rk_ptr
	add	x11, sp, #STK_RK
	ldp	q0, q1, [\rk_ptr, #0]
	ldp	q2, q3, [\rk_ptr, #32]
	ldp	q4, q5, [\rk_ptr, #64]
	ldp	q6, q7, [\rk_ptr, #96]
	rev32	v0.16b, v0.16b
	rev32	v1.16b, v1.16b
	rev32	v2.16b, v2.16b
	rev32	v3.16b, v3.16b
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b
	stp	q0, q1, [x11, #0]
	stp	q2, q3, [x11, #32]
	stp	q4, q5, [x11, #64]
	stp	q6, q7, [x11, #96]
	ldp	q0, q1, [\rk_ptr, #128]
	ldp	q2, q3, [\rk_ptr, #160]
	ldp	q4, q5, [\rk_ptr, #192]
	ldr	q6, [\rk_ptr, #224]
	rev32	v0.16b, v0.16b
	rev32	v1.16b, v1.16b
	rev32	v2.16b, v2.16b
	rev32	v3.16b, v3.16b
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	stp	q0, q1, [x11, #128]
	stp	q2, q3, [x11, #160]
	stp	q4, q5, [x11, #192]
	str	q6, [x11, #224]
.endm

/* Load first 8 round keys into v0..v7, rounds 8..14 into v16..v22 (wait: v21..v28 are AES blocks).
 * So keep rk[0..7] in v0..v7 and load rk[8..14] from [sp + STK_RK + 128..224] into v16..v17. */
.macro LOAD_RK256_BASE
	add	x11, sp, #STK_RK
	ldp	q0, q1, [x11, #0]
	ldp	q2, q3, [x11, #32]
	ldp	q4, q5, [x11, #64]
	ldp	q6, q7, [x11, #96]
.endm

/* Single AES-256 block encrypt in register reg; rk[0..7] in v0..v7, rk[8..14] at [x11 + 128..224].
 * Clobbers: v16, v17. */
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
	ldp	q16, q17, [x11, #128]
	aese	\reg\().16b, v16.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v17.16b
	aesmc	\reg\().16b, \reg\().16b
	ldp	q16, q17, [x11, #160]
	aese	\reg\().16b, v16.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v17.16b
	aesmc	\reg\().16b, \reg\().16b
	ldp	q16, q17, [x11, #192]
	aese	\reg\().16b, v16.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v17.16b
	ldr	q16, [x11, #224]
	eor	\reg\().16b, \reg\().16b, v16.16b
.endm

/* One AES round across 8 independent blocks in v21..v28. */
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

/* Karatsuba accumulate x * h into (lo=v21, mid=v22, hi=v23). Clobbers: x, h, v29, v30. */
.macro CLMUL256_ACC x, h
	pmull	v29.1q, \x\().1d, \h\().1d
	pmull2	v30.1q, \x\().2d, \h\().2d
	eor	v21.16b, v21.16b, v29.16b
	eor	v23.16b, v23.16b, v30.16b
	ext	v29.16b, \x\().16b, \x\().16b, #8
	ext	v30.16b, \h\().16b, \h\().16b, #8
	eor	\x\().16b, \x\().16b, v29.16b
	eor	\h\().16b, \h\().16b, v30.16b
	pmull	v29.1q, \x\().1d, \h\().1d
	eor	v22.16b, v22.16b, v29.16b
.endm

	.text
	.p2align 4
/* Reduce Karatsuba accumulators (v21=lo, v22=mid, v23=hi) mod GHASH poly into v20. */
LSYM(gcm256_reduce):
	eor	v22.16b, v22.16b, v21.16b
	eor	v22.16b, v22.16b, v23.16b
	movi	v24.16b, #0
	ext	v25.16b, v24.16b, v22.16b, #8
	ext	v26.16b, v22.16b, v24.16b, #8
	eor	v21.16b, v21.16b, v25.16b
	eor	v23.16b, v23.16b, v26.16b

	ushr	v25.4s, v21.4s, #31
	ushr	v26.4s, v23.4s, #31
	shl	v21.4s, v21.4s, #1
	shl	v23.4s, v23.4s, #1

	ext	v27.16b, v25.16b, v24.16b, #12
	ext	v28.16b, v24.16b, v26.16b, #12
	orr	v23.16b, v23.16b, v27.16b
	orr	v23.16b, v23.16b, v28.16b
	ext	v27.16b, v24.16b, v25.16b, #12
	orr	v21.16b, v21.16b, v27.16b

	shl	v25.4s, v21.4s, #31
	shl	v26.4s, v21.4s, #30
	shl	v27.4s, v21.4s, #25
	eor	v25.16b, v25.16b, v26.16b
	eor	v25.16b, v25.16b, v27.16b
	ext	v26.16b, v25.16b, v24.16b, #4
	ext	v27.16b, v24.16b, v25.16b, #4
	eor	v21.16b, v21.16b, v27.16b

	ushr	v25.4s, v21.4s, #1
	ushr	v27.4s, v21.4s, #2
	ushr	v28.4s, v21.4s, #7
	eor	v25.16b, v25.16b, v27.16b
	eor	v25.16b, v25.16b, v28.16b
	eor	v25.16b, v25.16b, v26.16b

	eor	v20.16b, v21.16b, v25.16b
	eor	v20.16b, v20.16b, v23.16b
	ret

	.p2align 4
/* Multiply v20 by H^1 (at [x10]) into v20. */
LSYM(gcm256_mul_h1):
	movi	v21.16b, #0
	movi	v22.16b, #0
	movi	v23.16b, #0
	mov	v24.16b, v20.16b
	ldr	q25, [x10, #0]
	CLMUL256_ACC v24, v25
	b	LSYM(gcm256_reduce)

	.p2align 4
/* Absorb x12 bytes at [x11] into GHASH state v20 using hp[0..7] at [x10].
 * Uses sp + STK_TMP for partial tail block (< 16 bytes). Preserves x10, x19..x26, v0..v7, v19. */
LSYM(gcm256_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

LSYM(gh256_loop128_check):
	cmp	x12, #128
	b.lo	LSYM(gh256_loop16_check)

	.p2align 4
LSYM(gh256_loop128):
	movi	v21.16b, #0
	movi	v22.16b, #0
	movi	v23.16b, #0

	ldr	q24, [x11, #0]
	BSWAP16_256 v24, v24
	eor	v24.16b, v24.16b, v20.16b
	ldr	q25, [x10, #112]	/* H^8 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #16]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #96]		/* H^7 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #32]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #80]		/* H^6 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #48]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #64]		/* H^5 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #64]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #48]		/* H^4 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #80]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #32]		/* H^3 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #96]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #16]		/* H^2 */
	CLMUL256_ACC v24, v25

	ldr	q24, [x11, #112]
	BSWAP16_256 v24, v24
	ldr	q25, [x10, #0]		/* H^1 */
	CLMUL256_ACC v24, v25

	bl	LSYM(gcm256_reduce)
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh256_loop128)

LSYM(gh256_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gh256_tail)

LSYM(gh256_loop16):
	ldr	q24, [x11], #16
	BSWAP16_256 v24, v24
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm256_mul_h1)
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

	ldr	q24, [x13]
	BSWAP16_256 v24, v24
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm256_mul_h1)

LSYM(gh256_done):
	ldp	x29, x30, [sp], #16
	ret

	.p2align 4
/* AES-256-CTR from counter w16 with nonce base v19; rk[0..7] in v0..v7, rk[8..14] at [x11 + 128..224].
 * Reads x14 bytes from [x13], writes to [x15]. Preserves x10, x11, x19..x26, v0..v7, v19, v20. */
LSYM(gcm256_ctr_from):
	add	x11, sp, #STK_RK
	cmp	x14, #128
	b.lo	LSYM(ctr256_loop16_check)

	.p2align 4
LSYM(ctr256_loop128):
	mov	v21.16b, v19.16b
	mov	v22.16b, v19.16b
	mov	v23.16b, v19.16b
	mov	v24.16b, v19.16b
	mov	v25.16b, v19.16b
	mov	v26.16b, v19.16b
	mov	v27.16b, v19.16b
	mov	v28.16b, v19.16b

	rev	w17, w16
	mov	v21.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v22.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v23.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v24.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v25.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v26.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v27.s[3], w17
	add	w16, w16, #1
	rev	w17, w16
	mov	v28.s[3], w17
	add	w16, w16, #1

	AES256_ROUND8 v0
	AES256_ROUND8 v1
	AES256_ROUND8 v2
	AES256_ROUND8 v3
	AES256_ROUND8 v4
	AES256_ROUND8 v5
	AES256_ROUND8 v6
	AES256_ROUND8 v7
	ldp	q16, q17, [x11, #128]
	AES256_ROUND8 v16
	AES256_ROUND8 v17
	ldp	q16, q17, [x11, #160]
	AES256_ROUND8 v16
	AES256_ROUND8 v17
	ldp	q16, q17, [x11, #192]
	AES256_ROUND8 v16

	aese	v21.16b, v17.16b
	aese	v22.16b, v17.16b
	aese	v23.16b, v17.16b
	aese	v24.16b, v17.16b
	aese	v25.16b, v17.16b
	aese	v26.16b, v17.16b
	aese	v27.16b, v17.16b
	aese	v28.16b, v17.16b

	ldr	q16, [x11, #224]
	eor	v21.16b, v21.16b, v16.16b
	eor	v22.16b, v22.16b, v16.16b
	eor	v23.16b, v23.16b, v16.16b
	eor	v24.16b, v24.16b, v16.16b
	eor	v25.16b, v25.16b, v16.16b
	eor	v26.16b, v26.16b, v16.16b
	eor	v27.16b, v27.16b, v16.16b
	eor	v28.16b, v28.16b, v16.16b

	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	ldp	q29, q30, [x13, #32]
	eor	v23.16b, v23.16b, v29.16b
	eor	v24.16b, v24.16b, v30.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]

	ldp	q29, q30, [x13, #64]
	eor	v25.16b, v25.16b, v29.16b
	eor	v26.16b, v26.16b, v30.16b
	ldp	q29, q30, [x13, #96]
	eor	v27.16b, v27.16b, v29.16b
	eor	v28.16b, v28.16b, v30.16b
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

LSYM(ctr256_loop16):
	mov	v21.16b, v19.16b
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
	mov	v21.16b, v19.16b
	rev	w17, w16
	mov	v21.s[3], w17
	AES256_ENC1 v21
	add	x12, sp, #STK_KS
	str	q21, [x12]
	mov	x16, #0
LSYM(ctr256_tail_loop):
	ldrb	w17, [x13, x16]
	ldrb	w9, [x12, x16]
	eor	w17, w17, w9
	strb	w17, [x15, x16]
	add	x16, x16, #1
	cmp	x16, x14
	b.lo	LSYM(ctr256_tail_loop)
	stp	xzr, xzr, [x12]

LSYM(ctr256_done):
	ret

/* --------------------------------------------------------------------------
 * void hw_aes256_encrypt_arm64_asm(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16])
 *   x0 = k, x1 = in, x2 = out
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_aes256_encrypt_arm64_asm), 4
	sub	sp, sp, #STK_SIZE
	STORE_SW_RK256 x0
	LOAD_RK256_BASE
	ldr	q21, [x1]
	AES256_ENC1 v21
	str	q21, [x2]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_aes256_encrypt_arm64_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm256_arm64_init_asm(hw_aes256gcm *g)
 *   x0 = g (populates reflected H^1..H^8 at g + GCM256_POWERS_OFF)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm256_arm64_init_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x29, x30, [sp, #STK_X29]
	mov	x19, x0
	STORE_SW_RK256 x19
	LOAD_RK256_BASE
	movi	v21.16b, #0
	AES256_ENC1 v21
	BSWAP16_256 v20, v21		/* H^1 reflected */
	add	x10, x19, #GCM256_POWERS_OFF
	str	q20, [x10, #0]
	mov	x12, #16
LSYM(init256_loop):
	bl	LSYM(gcm256_mul_h1)
	str	q20, [x10, x12]
	add	x12, x12, #16
	cmp	x12, #128
	b.lo	LSYM(init256_loop)
	ldp	x29, x30, [sp, #STK_X29]
	ldp	x19, x20, [sp, #0]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_gcm256_arm64_init_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm256_arm64_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                               const uint8_t *aad, size_t aad_len,
 *                               const uint8_t *in, size_t len, uint8_t *out)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm256_arm64_seal_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x29, x30, [sp, #STK_X29]

	mov	x19, x0
	mov	x20, x1
	mov	x21, x2
	mov	x22, x3
	mov	x23, x4
	mov	x24, x5
	mov	x25, x6

	STORE_SW_RK256 x19
	LOAD_RK256_BASE
	add	x10, x19, #GCM256_POWERS_OFF

	ldr	d19, [x20]
	ldr	w12, [x20, #8]
	mov	v19.s[2], w12
	mov	v19.s[3], wzr

	mov	x13, x23
	mov	x14, x24
	mov	x15, x25
	mov	w16, #2
	bl	LSYM(gcm256_ctr_from)

	movi	v20.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm256_ghash_buf)
	mov	x11, x25
	mov	x12, x24
	bl	LSYM(gcm256_ghash_buf)

	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q24, [sp, #STK_TMP]
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm256_mul_h1)
	BSWAP16_256 v20, v20

	add	x11, sp, #STK_RK
	mov	v21.16b, v19.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	eor	v20.16b, v20.16b, v21.16b
	str	q20, [x25, x24]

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

	mov	x19, x0
	mov	x20, x1
	mov	x21, x2
	mov	x22, x3
	mov	x23, x4
	mov	x24, x5
	mov	x25, x6

	STORE_SW_RK256 x19
	LOAD_RK256_BASE
	add	x10, x19, #GCM256_POWERS_OFF

	ldr	d19, [x20]
	ldr	w12, [x20, #8]
	mov	v19.s[2], w12
	mov	v19.s[3], wzr

	movi	v20.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm256_ghash_buf)
	mov	x11, x23
	mov	x12, x24
	bl	LSYM(gcm256_ghash_buf)

	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q24, [sp, #STK_TMP]
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm256_mul_h1)
	BSWAP16_256 v20, v20

	add	x11, sp, #STK_RK
	mov	v21.16b, v19.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	eor	v20.16b, v20.16b, v21.16b
	str	q20, [sp, #STK_TAG]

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
