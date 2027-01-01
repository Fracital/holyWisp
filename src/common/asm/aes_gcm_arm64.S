/*
 * src/common/asm/aes_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-128-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2.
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
 *   g->aes.rk              == 0   (176 bytes, 11 x 16B big-endian words; rev32 on load)
 *   g->htable[GCM_HW_POWERS] == 208 (128 bytes, H^1..H^8 reflected GHASH elements)
 *
 * Runtime feature detection:
 *   Linux:  unsigned long hwcap = getauxval(AT_HWCAP);
 *           Require (hwcap & (HWCAP_AES | HWCAP_PMULL)) == (HWCAP_AES | HWCAP_PMULL).
 *   macOS:  sysctlbyname("hw.optional.arm.FEAT_AES", ...) == 1 &&
 *           sysctlbyname("hw.optional.arm.FEAT_PMULL", ...) == 1.
 *
 * Only caller-saved vector registers (v0..v7, v16..v31) are used; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

.equ GCM_RK_OFF,     0
.equ GCM_POWERS_OFF, 208

/* Stack frame layout for seal/open (16-byte aligned, total 160 bytes):
 *   [sp +   0.. 95]  saved x19..x28
 *   [sp +  96..111]  saved x29, x30
 *   [sp + 112..127]  tag / J0 mask scratch (16B)
 *   [sp + 128..143]  lengths / tail block scratch (16B)
 *   [sp + 144..159]  extra 16B scratch (keystream tail)
 */
.equ STK_X29,  80
.equ STK_TAG,  96
.equ STK_TMP,  112
.equ STK_KS,   128
.equ STK_SIZE, 144

/* Load all 11 AES-128 round keys from [ptr] into v0..v7, v16..v18 with rev32.
 * Clobbers: v0..v7, v16..v18. */
.macro LOAD_RK ptr
	ldp	q0, q1, [\ptr, #0]
	ldp	q2, q3, [\ptr, #32]
	ldp	q4, q5, [\ptr, #64]
	ldp	q6, q7, [\ptr, #96]
	ldp	q16, q17, [\ptr, #128]
	ldr	q18, [\ptr, #160]
	rev32	v0.16b, v0.16b
	rev32	v1.16b, v1.16b
	rev32	v2.16b, v2.16b
	rev32	v3.16b, v3.16b
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b
	rev32	v16.16b, v16.16b
	rev32	v17.16b, v17.16b
	rev32	v18.16b, v18.16b
.endm

/* Single AES-128 block encrypt in register reg using rk in v0..v7, v16..v18. */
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
	aese	\reg\().16b, v16.16b
	aesmc	\reg\().16b, \reg\().16b
	aese	\reg\().16b, v17.16b
	eor	\reg\().16b, \reg\().16b, v18.16b
.endm

/* One AES round across 8 independent blocks in v21..v28. */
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

/* Byte-reverse a 16-byte register (matches neon_bswap in src/common/aead.c). */
.macro BSWAP16 dst, src
	ext	\dst\().16b, \src\().16b, \src\().16b, #8
	rev64	\dst\().16b, \dst\().16b
.endm

/* Karatsuba accumulate x * h into (lo=v21, mid=v22, hi=v23).
 * Clobbers: x, h, v29, v30. */
.macro CLMUL_ACC x, h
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

/* Internal helper: reduce Karatsuba accumulators (v21=lo, v22=mid, v23=hi) mod GHASH poly
 * into v20. Exact match to arm_clmul_reduce in src/common/aead.c.
 * Clobbers: v21..v28. */
	.text
	.p2align 4
LSYM(gcm_reduce):
	eor	v22.16b, v22.16b, v21.16b
	eor	v22.16b, v22.16b, v23.16b
	movi	v24.16b, #0		/* z = 0 */
	ext	v25.16b, v24.16b, v22.16b, #8
	ext	v26.16b, v22.16b, v24.16b, #8
	eor	v21.16b, v21.16b, v25.16b	/* lo */
	eor	v23.16b, v23.16b, v26.16b	/* hi */

	ushr	v25.4s, v21.4s, #31	/* lo_c */
	ushr	v26.4s, v23.4s, #31	/* hi_c */
	shl	v21.4s, v21.4s, #1	/* lo << 1 */
	shl	v23.4s, v23.4s, #1	/* hi << 1 */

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
	eor	v25.16b, v25.16b, v27.16b	/* f */
	ext	v26.16b, v25.16b, v24.16b, #4	/* f_hi */
	ext	v27.16b, v24.16b, v25.16b, #4
	eor	v21.16b, v21.16b, v27.16b	/* lo ^= ext(z, f, 4) */

	ushr	v25.4s, v21.4s, #1
	ushr	v27.4s, v21.4s, #2
	ushr	v28.4s, v21.4s, #7
	eor	v25.16b, v25.16b, v27.16b
	eor	v25.16b, v25.16b, v28.16b
	eor	v25.16b, v25.16b, v26.16b	/* g */

	eor	v20.16b, v21.16b, v25.16b
	eor	v20.16b, v20.16b, v23.16b
	ret

/* Internal helper: multiply v20 by H^1 (at [x10]) into v20.
 * Clobbers: v21..v30. */
	.p2align 4
LSYM(gcm_mul_h1):
	movi	v21.16b, #0
	movi	v22.16b, #0
	movi	v23.16b, #0
	mov	v24.16b, v20.16b
	ldr	q25, [x10, #0]
	CLMUL_ACC v24, v25
	b	LSYM(gcm_reduce)

/* Internal helper: absorb x12 bytes at [x11] into GHASH state v20 using hp[0..7] at [x10].
 * Uses sp + STK_TMP for partial tail block (< 16 bytes).
 * Preserves x10, x19..x28, v0..v7, v16..v19. Clobbers x11, x12, x13, x14, v21..v30. */
	.p2align 4
LSYM(gcm_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

LSYM(gh_loop128_check):
	cmp	x12, #128
	b.lo	LSYM(gh_loop16_check)

	.p2align 4
LSYM(gh_loop128):
	movi	v21.16b, #0
	movi	v22.16b, #0
	movi	v23.16b, #0

	ldr	q24, [x11, #0]
	BSWAP16 v24, v24
	eor	v24.16b, v24.16b, v20.16b
	ldr	q25, [x10, #112]	/* H^8 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #16]
	BSWAP16 v24, v24
	ldr	q25, [x10, #96]		/* H^7 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #32]
	BSWAP16 v24, v24
	ldr	q25, [x10, #80]		/* H^6 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #48]
	BSWAP16 v24, v24
	ldr	q25, [x10, #64]		/* H^5 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #64]
	BSWAP16 v24, v24
	ldr	q25, [x10, #48]		/* H^4 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #80]
	BSWAP16 v24, v24
	ldr	q25, [x10, #32]		/* H^3 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #96]
	BSWAP16 v24, v24
	ldr	q25, [x10, #16]		/* H^2 */
	CLMUL_ACC v24, v25

	ldr	q24, [x11, #112]
	BSWAP16 v24, v24
	ldr	q25, [x10, #0]		/* H^1 */
	CLMUL_ACC v24, v25

	bl	LSYM(gcm_reduce)
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh_loop128)

LSYM(gh_loop16_check):
	cmp	x12, #16
	b.lo	LSYM(gh_tail)

LSYM(gh_loop16):
	ldr	q24, [x11], #16
	BSWAP16 v24, v24
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm_mul_h1)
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

	ldr	q24, [x13]
	BSWAP16 v24, v24
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm_mul_h1)

LSYM(gh_done):
	ldp	x29, x30, [sp], #16
	ret

/* Internal helper: AES-128-CTR from counter w16 with nonce base v19.
 * Reads x14 bytes from [x13], writes to [x15].
 * Uses sp + STK_KS for partial tail block.
 * Preserves x10, x19..x28, v0..v7, v16..v20. Clobbers x11..x17, v21..v31. */
	.p2align 4
LSYM(gcm_ctr_from):
	cmp	x14, #128
	b.lo	LSYM(ctr_loop16_check)

	.p2align 4
LSYM(ctr_loop128):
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

	AES_ROUND8 v0
	AES_ROUND8 v1
	AES_ROUND8 v2
	AES_ROUND8 v3
	AES_ROUND8 v4
	AES_ROUND8 v5
	AES_ROUND8 v6
	AES_ROUND8 v7
	AES_ROUND8 v16

	aese	v21.16b, v17.16b
	aese	v22.16b, v17.16b
	aese	v23.16b, v17.16b
	aese	v24.16b, v17.16b
	aese	v25.16b, v17.16b
	aese	v26.16b, v17.16b
	aese	v27.16b, v17.16b
	aese	v28.16b, v17.16b

	eor	v21.16b, v21.16b, v18.16b
	eor	v22.16b, v22.16b, v18.16b
	eor	v23.16b, v23.16b, v18.16b
	eor	v24.16b, v24.16b, v18.16b
	eor	v25.16b, v25.16b, v18.16b
	eor	v26.16b, v26.16b, v18.16b
	eor	v27.16b, v27.16b, v18.16b
	eor	v28.16b, v28.16b, v18.16b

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
	b.hs	LSYM(ctr_loop128)

LSYM(ctr_loop16_check):
	cmp	x14, #16
	b.lo	LSYM(ctr_tail)

LSYM(ctr_loop16):
	mov	v21.16b, v19.16b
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
	mov	v21.16b, v19.16b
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
	LOAD_RK x0
	ldr	q21, [x1]
	AES_ENC1 v21
	str	q21, [x2]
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
	ldr	q20, [x0]
	mov	x10, x1
	mov	x11, x2
	mov	x12, x3
	bl	LSYM(gcm_ghash_buf)
	str	q20, [x0]
	ldp	x29, x30, [sp, #STK_X29]
	add	sp, sp, #STK_SIZE
	ret
FUNC_END SYM(hw_ghash_arm64_asm)

/* --------------------------------------------------------------------------
 * void hw_gcm_arm64_seal_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                            const uint8_t *aad, size_t aad_len,
 *                            const uint8_t *in, size_t len, uint8_t *out)
 *   x0 = g, x1 = nonce, x2 = aad, x3 = aad_len, x4 = in, x5 = len, x6 = out
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_gcm_arm64_seal_asm), 4
	sub	sp, sp, #STK_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x29, x30, [sp, #STK_X29]

	mov	x19, x0			/* g */
	mov	x20, x1			/* nonce */
	mov	x21, x2			/* aad */
	mov	x22, x3			/* aad_len */
	mov	x23, x4			/* in */
	mov	x24, x5			/* len */
	mov	x25, x6			/* out */

	LOAD_RK x19
	add	x10, x19, #GCM_POWERS_OFF

	/* Build J0 base = nonce[0..11] || 0 in v19 */
	ldr	d19, [x20]
	ldr	w11, [x20, #8]
	mov	v19.s[2], w11
	mov	v19.s[3], wzr

	/* CTR encrypt starting at counter = 2 */
	mov	x13, x23
	mov	x14, x24
	mov	x15, x25
	mov	w16, #2
	bl	LSYM(gcm_ctr_from)

	/* Compute GHASH(aad, out[0..len-1], [len*8, aad_len*8]) */
	movi	v20.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm_ghash_buf)
	mov	x11, x25
	mov	x12, x24
	bl	LSYM(gcm_ghash_buf)

	lsl	x11, x24, #3		/* len * 8 */
	lsl	x12, x22, #3		/* aad_len * 8 */
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q24, [sp, #STK_TMP]
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm_mul_h1)
	BSWAP16 v20, v20

	/* Mask with E(rk, nonce || 1) and write tag to out + len */
	mov	v21.16b, v19.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES_ENC1 v21
	eor	v20.16b, v20.16b, v21.16b
	str	q20, [x25, x24]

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

	mov	x19, x0			/* g */
	mov	x20, x1			/* nonce */
	mov	x21, x2			/* aad */
	mov	x22, x3			/* aad_len */
	mov	x23, x4			/* in */
	mov	x24, x5			/* len */
	mov	x25, x6			/* out */

	LOAD_RK x19
	add	x10, x19, #GCM_POWERS_OFF

	/* Build J0 base = nonce[0..11] || 0 in v19 */
	ldr	d19, [x20]
	ldr	w11, [x20, #8]
	mov	v19.s[2], w11
	mov	v19.s[3], wzr

	/* Compute expected tag before decrypting */
	movi	v20.16b, #0
	mov	x11, x21
	mov	x12, x22
	bl	LSYM(gcm_ghash_buf)
	mov	x11, x23
	mov	x12, x24
	bl	LSYM(gcm_ghash_buf)

	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q24, [sp, #STK_TMP]
	eor	v20.16b, v20.16b, v24.16b
	bl	LSYM(gcm_mul_h1)
	BSWAP16 v20, v20

	mov	v21.16b, v19.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES_ENC1 v21
	eor	v20.16b, v20.16b, v21.16b
	str	q20, [sp, #STK_TAG]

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
