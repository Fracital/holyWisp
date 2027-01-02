/*
 * src/common/asm/aes_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-128-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses strictly ARMv8.0-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2
 * (zero ARMv8.2+ instructions like sha3/eor3/xar so older cores like Kryo 280 never SIGILL).
 *
 * Optimizations:
 *   - Zero-ins 2-block Karatsuba (CLMUL_ACC2_NI): exploits x2.d[0] == x2.d[1] == x2_lo^x2_hi
 *     to run pmull2 directly against packed {h1_x, h2_x}, removing 4 ins + 4 RAW stalls / 128B.
 *   - Pinned poly = {0xc200000000000000, 0} and zero vector in GCM_REDUCE_FAST (ext-based
 *     middle-term merge, zero ins instructions inside the hot loop).
 *   - 16-block (256B) delayed-reduction GHASH loop for len >= 512B in gcm_ghash_open_all and
 *     gcm_ghash_buf: derives H'^9..H'^16 = REDUCE(H'^k * H'^8) once on a transient stack frame,
 *     halving GCM_REDUCE frequency (only 1 reduce per 256B).
 *   - 4-block (64B) and 2-block (32B) Karatsuba GHASH tails (single reduce per 64B/32B) and
 *     4-block / 2-block parallel AES-128-CTR tails, eliminating the 48..96B, 192B and 1369B cliffs.
 *   - Fast small-packet seal (len <= 112B): encrypts J0 mask (ctr=1) and payload blocks (ctr=2..k)
 *     in a single parallel 2/4/8-block AES batch, saving an entire serial AES_ENC1 latency.
 *   - Stitched 8-block AES-128-CTR + GHASH loop in hw_gcm_arm64_seal_asm: uses SIMD counter
 *     vectors (eliminates 8 GPR->SIMD stalls/128B), overlaps plaintext loads with final AES
 *     round, and keeps all 11 round keys pinned in v0..v10.
 *   - Saves/restores q8..q15 per AAPCS64; zero x18/w18 usage.
 *   - Open remains strictly verify-before-decrypt and zeroes out on tag mismatch.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

.equ GCM_RK_OFF,     0
.equ GCM_POWERS_OFF, 208

/* Stack frame layout for seal/open (16-byte aligned, total 256 bytes):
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

/* Parallel AES-128 encrypt of 2 or 4 independent blocks using rk in v0..v10. */
.macro AES_ROUND2 r0, r1, rk
	aese	\r0\().16b, \rk\().16b
	aesmc	\r0\().16b, \r0\().16b
	aese	\r1\().16b, \rk\().16b
	aesmc	\r1\().16b, \r1\().16b
.endm

.macro AES_ENC2 r0, r1
	AES_ROUND2 \r0, \r1, v0
	AES_ROUND2 \r0, \r1, v1
	AES_ROUND2 \r0, \r1, v2
	AES_ROUND2 \r0, \r1, v3
	AES_ROUND2 \r0, \r1, v4
	AES_ROUND2 \r0, \r1, v5
	AES_ROUND2 \r0, \r1, v6
	AES_ROUND2 \r0, \r1, v7
	AES_ROUND2 \r0, \r1, v8
	aese	\r0\().16b, v9.16b
	aese	\r1\().16b, v9.16b
	eor	\r0\().16b, \r0\().16b, v10.16b
	eor	\r1\().16b, \r1\().16b, v10.16b
.endm

.macro AES_ROUND4 r0, r1, r2, r3, rk
	aese	\r0\().16b, \rk\().16b
	aesmc	\r0\().16b, \r0\().16b
	aese	\r1\().16b, \rk\().16b
	aesmc	\r1\().16b, \r1\().16b
	aese	\r2\().16b, \rk\().16b
	aesmc	\r2\().16b, \r2\().16b
	aese	\r3\().16b, \rk\().16b
	aesmc	\r3\().16b, \r3\().16b
.endm

.macro AES_ENC4 r0, r1, r2, r3
	AES_ROUND4 \r0, \r1, \r2, \r3, v0
	AES_ROUND4 \r0, \r1, \r2, \r3, v1
	AES_ROUND4 \r0, \r1, \r2, \r3, v2
	AES_ROUND4 \r0, \r1, \r2, \r3, v3
	AES_ROUND4 \r0, \r1, \r2, \r3, v4
	AES_ROUND4 \r0, \r1, \r2, \r3, v5
	AES_ROUND4 \r0, \r1, \r2, \r3, v6
	AES_ROUND4 \r0, \r1, \r2, \r3, v7
	AES_ROUND4 \r0, \r1, \r2, \r3, v8
	aese	\r0\().16b, v9.16b
	aese	\r1\().16b, v9.16b
	aese	\r2\().16b, v9.16b
	aese	\r3\().16b, v9.16b
	eor	\r0\().16b, \r0\().16b, v10.16b
	eor	\r1\().16b, \r1\().16b, v10.16b
	eor	\r2\().16b, \r2\().16b, v10.16b
	eor	\r3\().16b, \r3\().16b, v10.16b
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

/* Zero-ins 2-block interleaved Karatsuba set into (lo, mid, hi) using packed hx12 = {h1_x, h2_x}.
 * After eor x2, x2, ext(x2, #8), both x2.d[0] and x2.d[1] equal x2_lo^x2_hi, so pmull2 reads
 * x2.d[1] directly without ins! Clobbers x1, x2, t1, t2, t3, t4. */
.macro CLMUL_SET2_NI lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
	pmull	\lo\().1q, \x1\().1d, \h1\().1d
	pmull	\t1\().1q, \x2\().1d, \h2\().1d
	pmull2	\hi\().1q, \x1\().2d, \h1\().2d
	pmull2	\t2\().1q, \x2\().2d, \h2\().2d
	ext	\t3\().16b, \x1\().16b, \x1\().16b, #8
	ext	\t4\().16b, \x2\().16b, \x2\().16b, #8
	eor	\lo\().16b, \lo\().16b, \t1\().16b
	eor	\hi\().16b, \hi\().16b, \t2\().16b
	eor	\x1\().16b, \x1\().16b, \t3\().16b
	eor	\x2\().16b, \x2\().16b, \t4\().16b
	pmull	\mid\().1q, \x1\().1d, \hx12\().1d
	pmull2	\t1\().1q, \x2\().2d, \hx12\().2d
	eor	\mid\().16b, \mid\().16b, \t1\().16b
.endm

/* Zero-ins 2-block interleaved Karatsuba accumulate into (lo, mid, hi). */
.macro CLMUL_ACC2_NI lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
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
	pmull	\t1\().1q, \x1\().1d, \hx12\().1d
	pmull2	\t3\().1q, \x2\().2d, \hx12\().2d
	eor	\mid\().16b, \mid\().16b, \t1\().16b
	eor	\mid\().16b, \mid\().16b, \t3\().16b
.endm

/* Gueron 2-PMULL reduction using pinned poly = {0xc200000000000000, 0} and zero = {0, 0}.
 * Zero GPR->SIMD ins instructions! */
.macro GCM_REDUCE_FAST dst, lo, mid, hi, poly, zero, t1, t2
	eor	\mid\().16b, \mid\().16b, \lo\().16b
	eor	\mid\().16b, \mid\().16b, \hi\().16b
	ext	\t1\().16b, \zero\().16b, \mid\().16b, #8
	ext	\t2\().16b, \mid\().16b, \zero\().16b, #8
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

/* Gueron 2-PMULL reduction using x7 = 0xc200000000000000 (no pinned poly/zero regs). */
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

/* Copy 1..15 bytes from [src] to zeroed 16B buffer [dst] without byte-loop overhead.
 * Clobbers x14, x15, w14, w15. */
.macro COPY_TAIL16 dst, src, len
	stp	xzr, xzr, [\dst]
	tbz	\len, #3, 81f
	ldr	x14, [\src]
	str	x14, [\dst]
	add	\src, \src, #8
	add	\dst, \dst, #8
81:
	tbz	\len, #2, 82f
	ldr	w14, [\src]
	str	w14, [\dst]
	add	\src, \src, #4
	add	\dst, \dst, #4
82:
	tbz	\len, #1, 83f
	ldrh	w14, [\src]
	strh	w14, [\dst]
	add	\src, \src, #2
	add	\dst, \dst, #2
83:
	tbz	\len, #0, 84f
	ldrb	w14, [\src]
	strb	w14, [\dst]
84:
.endm

/* Derive H'^9..H'^16 = REDUCE(H'^k * H'^8) and packed {H'^(2j+2)_x, H'^(2j+1)_x} into [dst] (192B).
 * Assumes src [x10] has H'^1..H'^8 at +0..+127 and x7=0xc200000000000000.
 * Pins v31 = poly, v30 = zero. Clobbers v13..v25, x14, x15. */
.macro DERIVE_H9_16 dst, hp
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
	ldr	q24, [\hp, #112]		/* H'^8 */
	ext	v25.16b, v24.16b, v24.16b, #8
	eor	v25.16b, v25.16b, v24.16b	/* H'^8_x in d[0] */
	mov	x14, #0
90:
	add	x15, \hp, x14
	ldp	q16, q18, [x15]			/* H'^(k), H'^(k+1) */
	mov	v17.16b, v24.16b
	CLMUL_SET_PX v13, v14, v15, v16, v17, v25, v19
	GCM_REDUCE_FAST v20, v13, v14, v15, v31, v30, v19, v21
	mov	v17.16b, v24.16b
	CLMUL_SET_PX v13, v14, v15, v18, v17, v25, v19
	GCM_REDUCE_FAST v21, v13, v14, v15, v31, v30, v19, v22
	add	x15, \dst, x14
	stp	q20, q21, [x15]
	/* Compute packed swapped pair {H'^(k+9)_x, H'^(k+8)_x} */
	ext	v22.16b, v20.16b, v20.16b, #8
	ext	v23.16b, v21.16b, v21.16b, #8
	eor	v22.16b, v22.16b, v20.16b	/* H'^(k+8)_x */
	eor	v23.16b, v23.16b, v21.16b	/* H'^(k+9)_x */
	ins	v23.d[1], v22.d[0]		/* d[0]=H'^(k+9)_x, d[1]=H'^(k+8)_x */
	add	x15, \dst, x14, lsr #1
	str	q23, [x15, #128]
	add	x14, x14, #32
	cmp	x14, #128
	b.lo	90b
.endm

/* Internal helper: multiply v12 by H'^1 (at [x10]) into v12.
 * Requires x7 = 0xc200000000000000. Clobbers: v13..v19. Preserves v0..v11. */
	.text
	.p2align 4
LSYM(gcm_mul_h1):
	mov	v16.16b, v12.16b
	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18
	ret

/* Internal helper: absorb x12 bytes at [x11] into GHASH state v12 using H'^1..H'^8 at [x10].
 * Uses 16-block (256B) delayed reduction when len >= 512, zero-ins 8-block (128B),
 * 4-block (64B), 2-block (32B), 1-block (16B), and fast TBZ tail copy.
 * Caller provides 16B scratch at [sp + 16 + STK_TMP].
 * Requires x7 = 0xc200000000000000. Preserves x7, x10, x19..x26, v0..v11. */
	.p2align 4
LSYM(gcm_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7

	cmp	x12, #1280
	b.hs	LSYM(gh_512_setup)
	cmp	x12, #128
	b.lo	LSYM(gh_rem64_check)

	.p2align 4
LSYM(gh_loop128):
	/* Blocks 2..7 first (no wait on v12!), then 0..1 */
	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x10, #64]		/* q19=H'^5, q17=H'^6 */
	ldr	q24, [x10, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #64]
	ldp	q19, q17, [x10, #32]		/* q19=H'^3, q17=H'^4 */
	ldr	q24, [x10, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #96]
	ldp	q19, q17, [x10, #0]		/* q19=H'^1, q17=H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #96]		/* q19=H'^7, q17=H'^8 */
	ldr	q24, [x10, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh_loop128)
	b	LSYM(gh_rem64_check)

LSYM(gh_512_setup):
	sub	sp, sp, #256
	mov	x17, sp
	DERIVE_H9_16 x17, x10
	/* Note: v30=0, v31=poly still pinned! */
	.p2align 4
LSYM(gh_loop256):
	/* Bytes 128..255 with H'^8..H'^1 (blocks 10..15 first, then 8..9) */
	ldp	q16, q18, [x11, #160]
	ldp	q19, q17, [x10, #64]
	ldr	q24, [x10, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #192]
	ldp	q19, q17, [x10, #32]
	ldr	q24, [x10, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #224]
	ldp	q19, q17, [x10, #0]
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #128]
	ldp	q19, q17, [x10, #96]
	ldr	q24, [x10, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	/* Bytes 0..127 with H'^16..H'^9 from [x17] */
	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x17, #64]
	ldr	q24, [x17, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #64]
	ldp	q19, q17, [x17, #32]
	ldr	q24, [x17, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #96]
	ldp	q19, q17, [x17, #0]
	ldr	q24, [x17, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x17, #96]
	ldr	q24, [x17, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	add	x11, x11, #256
	sub	x12, x12, #256
	cmp	x12, #256
	b.hs	LSYM(gh_loop256)
	add	sp, sp, #256
	cmp	x12, #128
	b.hs	LSYM(gh_loop128)

LSYM(gh_rem64_check):
	cmp	x12, #64
	b.lo	LSYM(gh_rem48_check)
	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #32]		/* H'^3, H'^4 */
	ldr	q24, [x10, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x10, #0]		/* H'^1, H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	add	x11, x11, #64
	sub	x12, x12, #64

LSYM(gh_rem48_check):
	cmp	x12, #48
	b.lo	LSYM(gh_rem32_check)
	ldp	q16, q18, [x11, #16]		/* blk1 (H'^2), blk2 (H'^1) */
	ldp	q19, q17, [x10, #0]		/* q19=H'^1, q17=H'^2 */
	ldr	q24, [x10, #128]		/* {H'^2_x, H'^1_x} */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	ldr	q16, [x11, #0]			/* blk0 (H'^3) */
	ldr	q17, [x10, #32]			/* H'^3 */
	ldr	d19, [x10, #152]		/* H'^3_x (swapped order at +144+8) */
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	add	x11, x11, #48
	sub	x12, x12, #48
	b	LSYM(gh_tail)

LSYM(gh_rem32_check):
	cmp	x12, #32
	b.lo	LSYM(gh_rem16_check)
	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #0]		/* H'^1, H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	add	x11, x11, #32
	sub	x12, x12, #32

LSYM(gh_rem16_check):
	cmp	x12, #16
	b.lo	LSYM(gh_tail)
	ldr	q16, [x11], #16
	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	sub	x12, x12, #16

LSYM(gh_tail):
	cbz	x12, LSYM(gh_done)
	mov	x16, x13
	COPY_TAIL16 x16, x11, x12
	ldr	q16, [x13]
	ldr	q17, [x10, #0]
	ldr	d19, [x10, #136]
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18

LSYM(gh_done):
	ldp	x29, x30, [sp], #16
	ret

/* Dedicated open-path GHASH helper:
 *   - Pins H'^1..H'^8 in v0..v7 and packed {H'_x} pairs in v8..v11
 *   - Pins poly in v31 and zero in v30 (zero ins instructions in GCM_REDUCE_FAST!)
 *   - Uses 16-block (256B) delayed reduction when pass len >= 512 (derives H'^9..H'^16 once!)
 *   - Uses zero-ins 8-block (128B), 4-block (64B), 2-block (32B), 1-block (16B) & TBZ tail copy.
 *   - Hoists H'^1_x out of scalar tail path (zero redundant ext). */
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
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7

	/* If either aad_len >= 512 or ct_len >= 512, derive H'^9..H'^16 once! */
	mov	x17, #0
	cmp	x24, #1280
	b.hs	LSYM(gho_alloc_h16)
	cmp	x22, #1280
	b.lo	LSYM(gho_start_no16)
LSYM(gho_alloc_h16):
	sub	sp, sp, #256
	mov	x17, sp
	DERIVE_H9_16 x17, x10

LSYM(gho_start_no16):
	mov	x11, x21
	mov	x12, x22
	mov	w9, #0
LSYM(gho_pass_start):
	cbz	x17, LSYM(gho_check128)
	cmp	x12, #256
	b.lo	LSYM(gho_check128)

	.p2align 4
LSYM(gho_loop256):
	/* Bytes 128..255 with pinned H'^8..H'^1 */
	ldp	q16, q18, [x11, #160]
	ldp	q24, q25, [x11, #192]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v5, v18, v4, v10, v20, v21, v22, v23
	BSWAP16 v24, v24
	BSWAP16 v25, v25
	CLMUL_ACC2_NI v13, v14, v15, v24, v3, v25, v2, v9, v20, v21, v22, v23
	ldp	q16, q18, [x11, #224]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v1, v18, v0, v8, v20, v21, v22, v23
	ldp	q16, q18, [x11, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v7, v18, v6, v11, v20, v21, v22, v23

	/* Bytes 0..127 with H'^16..H'^9 from [x17] */
	ldp	q16, q18, [x11, #32]
	ldp	q26, q27, [x17, #64]
	ldr	q28, [x17, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v27, v18, v26, v28, v20, v21, v22, v23

	ldp	q16, q18, [x11, #64]
	ldp	q26, q27, [x17, #32]
	ldr	q28, [x17, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v27, v18, v26, v28, v20, v21, v22, v23

	ldp	q16, q18, [x11, #96]
	ldp	q26, q27, [x17, #0]
	ldr	q28, [x17, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v27, v18, v26, v28, v20, v21, v22, v23

	ldp	q16, q18, [x11, #0]
	ldp	q26, q27, [x17, #96]
	ldr	q28, [x17, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_NI v13, v14, v15, v16, v27, v18, v26, v28, v20, v21, v22, v23

	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v20, v21
	add	x11, x11, #256
	sub	x12, x12, #256
	cmp	x12, #256
	b.hs	LSYM(gho_loop256)

LSYM(gho_check128):
	cmp	x12, #128
	b.lo	LSYM(gho_rem64_check)

	.p2align 4
LSYM(gho_loop128):
	ldp	q16, q18, [x11, #32]
	ldp	q24, q25, [x11, #64]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v5, v18, v4, v10, v20, v21, v22, v23
	BSWAP16 v24, v24
	BSWAP16 v25, v25
	CLMUL_ACC2_NI v13, v14, v15, v24, v3, v25, v2, v9, v20, v21, v22, v23
	ldp	q16, q18, [x11, #96]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v1, v18, v0, v8, v20, v21, v22, v23
	ldp	q16, q18, [x11, #0]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_NI v13, v14, v15, v16, v7, v18, v6, v11, v20, v21, v22, v23

	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v20, v21
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gho_loop128)

LSYM(gho_rem64_check):
	cmp	x12, #64
	b.lo	LSYM(gho_rem48_check)
	ldp	q16, q18, [x11, #0]
	ldp	q24, q25, [x11, #32]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET2_NI v13, v14, v15, v16, v3, v18, v2, v9, v20, v21, v22, v23
	BSWAP16 v24, v24
	BSWAP16 v25, v25
	CLMUL_ACC2_NI v13, v14, v15, v24, v1, v25, v0, v8, v20, v21, v22, v23
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v20, v21
	add	x11, x11, #64
	sub	x12, x12, #64

LSYM(gho_rem48_check):
	cmp	x12, #48
	b.lo	LSYM(gho_rem32_check)
	ldp	q16, q18, [x11, #16]		/* blk1 (H'^2), blk2 (H'^1) */
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v1, v18, v0, v8, v20, v21, v22, v23
	ldr	q16, [x11, #0]			/* blk0 (H'^3) */
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v9.16b, v9.16b, #8	/* H'^3_x in d[0] (v9={H'^4_x, H'^3_x}) */
	CLMUL_ACC_PX v13, v14, v15, v16, v2, v19, v18, v20
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v20, v21
	add	x11, x11, #48
	sub	x12, x12, #48
	b	LSYM(gho_tail)

LSYM(gho_rem32_check):
	cmp	x12, #32
	b.lo	LSYM(gho_rem16_check)
	ldp	q16, q18, [x11, #0]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_SET2_NI v13, v14, v15, v16, v1, v18, v0, v8, v20, v21, v22, v23
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v20, v21
	add	x11, x11, #32
	sub	x12, x12, #32

LSYM(gho_rem16_check):
	cmp	x12, #16
	b.lo	LSYM(gho_tail)
	ldr	q16, [x11], #16
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	sub	x12, x12, #16

LSYM(gho_tail):
	cbz	x12, LSYM(gho_pass_done)
	mov	x16, x13
	COPY_TAIL16 x16, x11, x12
	ldr	q16, [x13]
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18

LSYM(gho_pass_done):
	cbnz	w9, LSYM(gho_len_block)
	mov	w9, #1
	mov	x11, x23
	mov	x12, x24
	b	LSYM(gho_pass_start)

LSYM(gho_len_block):
	cbz	x17, 1f
	add	sp, sp, #256
1:
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [x13]
	ldr	q16, [x13]
	eor	v16.16b, v16.16b, v12.16b
	ext	v19.16b, v8.16b, v8.16b, #8
	CLMUL_SET_PX v13, v14, v15, v16, v0, v19, v18
	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18
	BSWAP16 v12, v12
	ldp	x29, x30, [sp], #16
	ret

/* Prepare 8 counter blocks in v21..v28 from base J0 in v11 and SIMD counter vectors v29={c..c+3},
 * v30={c+4..c+7}, v31={8,8,8,8}. Preserves x7, v0..v12. */
.macro PREP_CTR8_SIMD
	rev32	v16.16b, v29.16b
	rev32	v17.16b, v30.16b
	add	v29.4s, v29.4s, v31.4s
	add	v30.4s, v30.4s, v31.4s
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
.endm

/* Init SIMD counter vectors v29={c..c+3}, v30={c+4..c+7}, v31={8,8,8,8} from w16. */
.macro INIT_CTR_SIMD
	add	w1, w16, #1
	add	w2, w16, #2
	add	w3, w16, #3
	ins	v29.s[0], w16
	ins	v29.s[1], w1
	ins	v29.s[2], w2
	ins	v29.s[3], w3
	movi	v31.4s, #4
	add	v30.4s, v29.4s, v31.4s
	movi	v31.4s, #8
.endm

/* Internal helper: AES-128-CTR from counter w16 with nonce base v11.
 * Reads x14 bytes from [x13], writes to [x15].
 * Uses 8-block (128B) SIMD counter loop, plus 4-block (64B), 2-block (32B), 1-block (16B)
 * parallel tails, and fast TBZ partial tail copy.
 * Preserves x7, x10, x19..x26, v0..v12. */
	.p2align 4
LSYM(gcm_ctr_from):
	cmp	x14, #128
	b.lo	LSYM(ctr_rem64_check)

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

LSYM(ctr_rem64_check):
	cmp	x14, #64
	b.lo	LSYM(ctr_rem32_check)
	add	w1, w16, #1
	add	w2, w16, #2
	add	w3, w16, #3
	rev	w4, w16
	rev	w1, w1
	rev	w2, w2
	rev	w3, w3
	add	w16, w16, #4
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v23.16b, v11.16b
	mov	v24.16b, v11.16b
	mov	v21.s[3], w4
	mov	v22.s[3], w1
	mov	v23.s[3], w2
	mov	v24.s[3], w3
	AES_ENC4 v21, v22, v23, v24
	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	ldp	q29, q30, [x13, #32]
	eor	v23.16b, v23.16b, v29.16b
	eor	v24.16b, v24.16b, v30.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	add	x13, x13, #64
	add	x15, x15, #64
	sub	x14, x14, #64

LSYM(ctr_rem32_check):
	cmp	x14, #32
	b.lo	LSYM(ctr_rem16_check)
	add	w1, w16, #1
	rev	w2, w16
	rev	w1, w1
	add	w16, w16, #2
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v21.s[3], w2
	mov	v22.s[3], w1
	AES_ENC2 v21, v22
	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	stp	q21, q22, [x15, #0]
	add	x13, x13, #32
	add	x15, x15, #32
	sub	x14, x14, #32

LSYM(ctr_rem16_check):
	cmp	x14, #16
	b.lo	LSYM(ctr_tail)
	mov	v21.16b, v11.16b
	rev	w17, w16
	mov	v21.s[3], w17
	add	w16, w16, #1
	AES_ENC1 v21
	ldr	q29, [x13], #16
	eor	v21.16b, v21.16b, v29.16b
	str	q21, [x15], #16
	sub	x14, x14, #16

LSYM(ctr_tail):
	cbz	x14, LSYM(ctr_done)
	mov	v21.16b, v11.16b
	rev	w17, w16
	mov	v21.s[3], w17
	AES_ENC1 v21
	add	x11, sp, #STK_KS
	str	q21, [x11]
	mov	x12, #0
LSYM(ctr_t8):
	tbz	x14, #3, LSYM(ctr_t4)
	ldr	x16, [x13, x12]
	ldr	x17, [x11, x12]
	eor	x16, x16, x17
	str	x16, [x15, x12]
	add	x12, x12, #8
LSYM(ctr_t4):
	tbz	x14, #2, LSYM(ctr_t2)
	ldr	w16, [x13, x12]
	ldr	w17, [x11, x12]
	eor	w16, w16, w17
	str	w16, [x15, x12]
	add	x12, x12, #4
LSYM(ctr_t2):
	tbz	x14, #1, LSYM(ctr_t1)
	ldrh	w16, [x13, x12]
	ldrh	w17, [x11, x12]
	eor	w16, w16, w17
	strh	w16, [x15, x12]
	add	x12, x12, #2
LSYM(ctr_t1):
	tbz	x14, #0, LSYM(ctr_tzero)
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
LSYM(ctr_tzero):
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
 *   - Small path (len <= 112B): encrypts J0 mask (ctr=1) + payload (ctr=2..k) in ONE
 *     parallel 2/4/8-block AES batch, then hashes CT with 2/4/8-block Karatsuba GHASH.
 *   - Bulk path (len >= 128B): stitched 8-block AES-128-CTR + GHASH with SIMD counters,
 *     overlapped plaintext loads, and zero-ins final 128B reduction.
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
	cbz	x12, LSYM(seal_aad_done)
	bl	LSYM(gcm_ghash_buf)
LSYM(seal_aad_done):

	mov	x13, x23		/* cur in */
	mov	x14, x24		/* remaining len */
	mov	x15, x25		/* cur out */
	mov	w16, #2			/* CTR counter */

	cmp	x14, #128
	b.hs	LSYM(seal_bulk_go)

	/* ---- Fast small-packet seal (len <= 127B) ----
	 * Encrypt J0 mask (ctr=1) AND payload blocks (ctr=2..k) in ONE parallel AES batch!
	 * Zero separate serial AES_ENC1 latency for J0. */
	cbz	x14, LSYM(seal_small_zero)
	cmp	x14, #16
	b.hi	LSYM(seal_small_gt16)

	/* len in [1..16]: 2 blocks total (v21=ctr1/J0, v22=ctr2) */
	mov	w1, #1
	mov	w2, #2
	rev	w1, w1
	rev	w2, w2
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	AES_ENC2 v21, v22
	str	q21, [sp, #STK_TAG]
	b.lo	LSYM(ss_t16)
	ldr	q29, [x13], #16
	eor	v22.16b, v22.16b, v29.16b
	str	q22, [x15], #16
	b	LSYM(seal_small_ghash_j0)

LSYM(seal_small_gt16):
	cmp	x14, #48
	b.hi	LSYM(seal_small_gt48)

	/* len in [1..48]: 4 blocks total (v21=ctr1/J0, v22=ctr2, v23=ctr3, v24=ctr4) */
	mov	w1, #1
	mov	w2, #2
	mov	w3, #3
	mov	w4, #4
	rev	w1, w1
	rev	w2, w2
	rev	w3, w3
	rev	w4, w4
	mov	v21.16b, v11.16b
	mov	v22.16b, v11.16b
	mov	v23.16b, v11.16b
	mov	v24.16b, v11.16b
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	mov	v23.s[3], w3
	mov	v24.s[3], w4
	AES_ENC4 v21, v22, v23, v24
	str	q21, [sp, #STK_TAG]		/* save J0 mask */
	cmp	x14, #16
	b.lo	LSYM(ss_t16)
	ldr	q29, [x13], #16
	eor	v22.16b, v22.16b, v29.16b
	str	q22, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss_t32)
	ldr	q29, [x13], #16
	eor	v23.16b, v23.16b, v29.16b
	str	q23, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss_t48)
	ldr	q29, [x13], #16
	eor	v24.16b, v24.16b, v29.16b
	str	q24, [x15], #16
	b	LSYM(seal_small_ghash_j0)

LSYM(ss_t16):
	mov	v24.16b, v22.16b
	b	LSYM(ss_t48)
LSYM(ss_t32):
	mov	v24.16b, v23.16b
LSYM(ss_t48):
	add	x11, sp, #STK_KS
	str	q24, [x11]
	mov	x12, #0
	tbz	x14, #3, 1f
	ldr	x16, [x13, x12]
	ldr	x17, [x11, x12]
	eor	x16, x16, x17
	str	x16, [x15, x12]
	add	x12, x12, #8
1:	tbz	x14, #2, 2f
	ldr	w16, [x13, x12]
	ldr	w17, [x11, x12]
	eor	w16, w16, w17
	str	w16, [x15, x12]
	add	x12, x12, #4
2:	tbz	x14, #1, 3f
	ldrh	w16, [x13, x12]
	ldrh	w17, [x11, x12]
	eor	w16, w16, w17
	strh	w16, [x15, x12]
	add	x12, x12, #2
3:	tbz	x14, #0, 4f
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
4:	stp	xzr, xzr, [x11]
	b	LSYM(seal_small_ghash_j0)

LSYM(seal_small_gt48):
	cmp	x14, #112
	b.hi	LSYM(seal_tail_ctr)		/* 113..127B: 8 blocks + J0, use gcm_ctr_from */
	/* len in [49..112]: 8 blocks total (v21=ctr1/J0, v22..v28=ctr2..ctr8) */
	mov	w16, #1
	INIT_CTR_SIMD
	PREP_CTR8_SIMD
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
	str	q21, [sp, #STK_TAG]		/* save J0 mask */

	/* Store first 3 blocks (48B), since len > 48 */
	ldp	q29, q30, [x13, #0]
	eor	v22.16b, v22.16b, v29.16b
	eor	v23.16b, v23.16b, v30.16b
	ldr	q29, [x13, #32]
	eor	v24.16b, v24.16b, v29.16b
	stp	q22, q23, [x15, #0]
	str	q24, [x15, #32]
	add	x13, x13, #48
	add	x15, x15, #48
	sub	x14, x14, #48

	cmp	x14, #16
	b.lo	LSYM(ss8_t1)
	ldr	q29, [x13], #16
	eor	v25.16b, v25.16b, v29.16b
	str	q25, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss8_t2)
	ldr	q29, [x13], #16
	eor	v26.16b, v26.16b, v29.16b
	str	q26, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss8_t3)
	ldr	q29, [x13], #16
	eor	v27.16b, v27.16b, v29.16b
	str	q27, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss8_t4)
	ldr	q29, [x13], #16
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x15], #16
	b	LSYM(seal_small_ghash_j0)

LSYM(ss8_t1):
	mov	v28.16b, v25.16b
	b	LSYM(ss8_t4)
LSYM(ss8_t2):
	mov	v28.16b, v26.16b
	b	LSYM(ss8_t4)
LSYM(ss8_t3):
	mov	v28.16b, v27.16b
LSYM(ss8_t4):
	add	x11, sp, #STK_KS
	str	q28, [x11]
	mov	x12, #0
	tbz	x14, #3, 1f
	ldr	x16, [x13, x12]
	ldr	x17, [x11, x12]
	eor	x16, x16, x17
	str	x16, [x15, x12]
	add	x12, x12, #8
1:	tbz	x14, #2, 2f
	ldr	w16, [x13, x12]
	ldr	w17, [x11, x12]
	eor	w16, w16, w17
	str	w16, [x15, x12]
	add	x12, x12, #4
2:	tbz	x14, #1, 3f
	ldrh	w16, [x13, x12]
	ldrh	w17, [x11, x12]
	eor	w16, w16, w17
	strh	w16, [x15, x12]
	add	x12, x12, #2
3:	tbz	x14, #0, 4f
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
4:	stp	xzr, xzr, [x11]

LSYM(seal_small_ghash_j0):
	mov	x11, x25
	mov	x12, x24
	bl	LSYM(gcm_ghash_buf)
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q16, [sp, #STK_TMP]
	eor	v12.16b, v12.16b, v16.16b
	bl	LSYM(gcm_mul_h1)
	BSWAP16 v12, v12
	ldr	q21, [sp, #STK_TAG]
	eor	v12.16b, v12.16b, v21.16b
	str	q12, [x25, x24]
	b	LSYM(seal_epilogue)

LSYM(seal_small_zero):
	b	LSYM(seal_tag)

LSYM(seal_bulk_go):
	/* For bulk (>= 2048B), non-stitched CTR8 + 16-block zero-ins GHASH beats 1-block
	 * stitched loop on Cortex-A710 (halves GCM_REDUCE and removes crypto-pipe contention). */
	cmp	x14, #2048
	b.lo	LSYM(seal_stitch_entry)
	bl	LSYM(gcm_ctr_from)
	mov	x11, x25
	mov	x12, x24
	bl	LSYM(gcm_ghash_buf)
	b	LSYM(seal_tag)

LSYM(seal_stitch_entry):
	/* Initialize SIMD counter vectors v29={2,3,4,5}, v30={6,7,8,9}, v31={8,8,8,8} */
	INIT_CTR_SIMD

	/* Prologue: encrypt first 8 blocks (128B) into [x15], advancing pointers */
	PREP_CTR8_SIMD
	AES_ROUND8 v0
	AES_ROUND8 v1
	AES_ROUND8 v2
	AES_ROUND8 v3
	AES_ROUND8 v4
	AES_ROUND8 v5
	AES_ROUND8 v6
	AES_ROUND8 v7
	AES_ROUND8 v8
	ldp	q16, q17, [x13, #0]
	aese	v21.16b, v9.16b
	aese	v22.16b, v9.16b
	ldp	q18, q19, [x13, #32]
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
	eor	v21.16b, v21.16b, v16.16b
	eor	v22.16b, v22.16b, v17.16b
	eor	v23.16b, v23.16b, v18.16b
	eor	v24.16b, v24.16b, v19.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	ldp	q16, q17, [x13, #64]
	ldp	q18, q19, [x13, #96]
	eor	v25.16b, v25.16b, v10.16b
	eor	v26.16b, v26.16b, v10.16b
	eor	v27.16b, v27.16b, v10.16b
	eor	v28.16b, v28.16b, v10.16b
	eor	v25.16b, v25.16b, v16.16b
	eor	v26.16b, v26.16b, v17.16b
	eor	v27.16b, v27.16b, v18.16b
	eor	v28.16b, v28.16b, v19.16b
	stp	q25, q26, [x15, #64]
	stp	q27, q28, [x15, #96]
	add	w16, w16, #8
	mov	x11, x15		/* prev ciphertext ptr for GHASH */
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.lo	LSYM(seal_finish_last128)

	/* Main stitched loop: SIMD counter setup (zero GPR->SIMD stalls!),
	 * smoothly interleaves 1 GHASH block per AES round, and overlaps
	 * plaintext loads with final AES round (preserving v29..v31!). */
	.p2align 4
LSYM(seal_stitch_loop):
	PREP_CTR8_SIMD

	AES_ROUND8 v0
	ldr	q16, [x11, #0]
	ldr	q17, [x10, #112]		/* H'^8 */
	ldr	d19, [x10, #176]		/* H'^8_x */
	BSWAP16 v16, v16
	eor	v16.16b, v16.16b, v12.16b

	AES_ROUND8 v1
	CLMUL_SET_PX v13, v14, v15, v16, v17, v19, v18

	ldr	q16, [x11, #16]			/* blk1 */
	ldr	q17, [x10, #96]			/* H'^7 */
	ldr	d19, [x10, #184]		/* H'^7_x */
	BSWAP16 v16, v16
	AES_ROUND8 v2
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #32]			/* blk2 */
	ldr	q17, [x10, #80]			/* H'^6 */
	ldr	d19, [x10, #160]		/* H'^6_x */
	BSWAP16 v16, v16
	AES_ROUND8 v3
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #48]			/* blk3 */
	ldr	q17, [x10, #64]			/* H'^5 */
	ldr	d19, [x10, #168]		/* H'^5_x */
	BSWAP16 v16, v16
	AES_ROUND8 v4
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #64]			/* blk4 */
	ldr	q17, [x10, #48]			/* H'^4 */
	ldr	d19, [x10, #144]		/* H'^4_x */
	BSWAP16 v16, v16
	AES_ROUND8 v5
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #80]			/* blk5 */
	ldr	q17, [x10, #32]			/* H'^3 */
	ldr	d19, [x10, #152]		/* H'^3_x */
	BSWAP16 v16, v16
	AES_ROUND8 v6
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #96]			/* blk6 */
	ldr	q17, [x10, #16]			/* H'^2 */
	ldr	d19, [x10, #128]		/* H'^2_x */
	BSWAP16 v16, v16
	AES_ROUND8 v7
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	ldr	q16, [x11, #112]		/* blk7 */
	ldr	q17, [x10, #0]			/* H'^1 */
	ldr	d19, [x10, #136]		/* H'^1_x */
	BSWAP16 v16, v16
	AES_ROUND8 v8
	CLMUL_ACC_PX v13, v14, v15, v16, v17, v19, v18, v20

	aese	v21.16b, v9.16b
	aese	v22.16b, v9.16b
	aese	v23.16b, v9.16b
	aese	v24.16b, v9.16b
	aese	v25.16b, v9.16b
	aese	v26.16b, v9.16b
	aese	v27.16b, v9.16b
	aese	v28.16b, v9.16b
	GCM_REDUCE v12, v13, v14, v15, v16, v17, v18

	ldp	q16, q17, [x13, #0]
	ldp	q18, q19, [x13, #32]
	eor	v21.16b, v21.16b, v10.16b
	eor	v22.16b, v22.16b, v10.16b
	eor	v23.16b, v23.16b, v10.16b
	eor	v24.16b, v24.16b, v10.16b
	eor	v21.16b, v21.16b, v16.16b
	eor	v22.16b, v22.16b, v17.16b
	eor	v23.16b, v23.16b, v18.16b
	eor	v24.16b, v24.16b, v19.16b
	stp	q21, q22, [x15, #0]
	stp	q23, q24, [x15, #32]
	ldp	q16, q17, [x13, #64]
	ldp	q18, q19, [x13, #96]
	eor	v25.16b, v25.16b, v10.16b
	eor	v26.16b, v26.16b, v10.16b
	eor	v27.16b, v27.16b, v10.16b
	eor	v28.16b, v28.16b, v10.16b
	eor	v25.16b, v25.16b, v16.16b
	eor	v26.16b, v26.16b, v17.16b
	eor	v27.16b, v27.16b, v18.16b
	eor	v28.16b, v28.16b, v19.16b
	stp	q25, q26, [x15, #64]
	stp	q27, q28, [x15, #96]
	add	w16, w16, #8
	mov	x11, x15
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.hs	LSYM(seal_stitch_loop)

LSYM(seal_finish_last128):
	/* GHASH the final stitched 128B ciphertext block at [x11] with zero-ins Karatsuba */
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7

	ldp	q16, q18, [x11, #32]
	ldp	q19, q17, [x10, #64]
	ldr	q24, [x10, #160]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_SET2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #64]
	ldp	q19, q17, [x10, #32]
	ldr	q24, [x10, #144]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #96]
	ldp	q19, q17, [x10, #0]
	ldr	q24, [x10, #128]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	ldp	q16, q18, [x11, #0]
	ldp	q19, q17, [x10, #96]
	ldr	q24, [x10, #176]
	BSWAP16 v16, v16
	BSWAP16 v18, v18
	eor	v16.16b, v16.16b, v12.16b
	CLMUL_ACC2_NI v13, v14, v15, v16, v17, v18, v19, v24, v20, v21, v22, v23

	GCM_REDUCE_FAST v12, v13, v14, v15, v31, v30, v17, v18

LSYM(seal_tail_ctr):
	cbz	x14, LSYM(seal_tag)
	mov	x26, x15		/* start of remaining ciphertext */
	mov	x23, x14		/* remaining length */
	bl	LSYM(gcm_ctr_from)
	mov	x11, x26
	mov	x12, x23
	bl	LSYM(gcm_ghash_buf)

LSYM(seal_tag):
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q16, [sp, #STK_TMP]
	eor	v12.16b, v12.16b, v16.16b
	bl	LSYM(gcm_mul_h1)
	BSWAP16 v12, v12

	mov	v21.16b, v11.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES_ENC1 v21
	eor	v12.16b, v12.16b, v21.16b
	str	q12, [x25, x24]

LSYM(seal_epilogue):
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

	/* Compute expected GHASH BEFORE loading AES round keys so v0..v11 pin H'^1..H'^8 + {H'_x}! */
	movi	v12.16b, #0
	bl	LSYM(gcm_ghash_open_all)

	LOAD_RK11 x19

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

	add	x11, x23, x24
	ldp	x12, x13, [sp, #STK_TAG]
	ldp	x14, x15, [x11]
	eor	x12, x12, x14
	eor	x13, x13, x15
	orr	x12, x12, x13
	cbnz	x12, LSYM(gcm_open_fail)

	mov	x13, x23
	mov	x14, x24
	mov	x15, x25
	mov	w16, #2
	bl	LSYM(gcm_ctr_from)
	mov	w0, #0
	b	LSYM(gcm_open_ret)

LSYM(gcm_open_fail):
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
