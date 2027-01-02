/*
 * src/common/asm/aes256_gcm_arm64.S - ARMv8 Crypto (AES + PMULL) AES-256-GCM kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses strictly ARMv8.0-A Cryptography Extension instructions: aese, aesmc, pmull, pmull2
 * (zero ARMv8.2+ instructions like sha3/eor3/xar so older cores like Kryo 280 never SIGILL).
 *
 * Optimizations:
 *   - All 15 AES-256 round keys pinned in v0..v14 (zero stack copy/reload inside loops).
 *   - Zero-ins 2-block Karatsuba (CLMUL256_SET2_NI / CLMUL256_ACC2_NI): exploits
 *     x2.d[0] == x2.d[1] == x2_lo^x2_hi to run pmull2 directly against packed {h1_x, h2_x},
 *     removing 4 ins + 4 RAW stalls per 128B.
 *   - Pinned poly = {0xc200000000000000, 0} and zero vector in GCM256_REDUCE_FAST (ext-based
 *     middle-term merge, zero ins instructions inside hot loops).
 *   - 16-block (256B) delayed-reduction GHASH loop in gcm256_ghash_buf and gcm256_ghash_open_all:
 *     derives H'^9..H'^16 = REDUCE(H'^k * H'^8) once on a transient stack frame, halving
 *     reduction frequency (only 1 reduce per 256B).
 *   - 4-block (64B), 3-block (48B), and 2-block (32B) Karatsuba GHASH tails + 4-block / 2-block
 *     parallel AES-256-CTR tails + branchless-loop TBZ partial tail copy (eliminates the
 *     48..112B, 192B, and 1369B cliffs).
 *   - Fast small-packet seal (len <= 112B): encrypts J0 mask (ctr=1) and payload blocks (ctr=2..k)
 *     in a single parallel 2/4/8-block AES-256 batch, eliminating a full serial AES-256 latency.
 *   - SIMD vector counters (v17, v18, v19) and overlapped input loads in gcm256_ctr_from.
 *   - Saves/restores q8..q15 per AAPCS64; zero x18/w18 usage.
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
 *   g->htable   == 240  (288 bytes; H'^1..H'^8 reflected 16B powers at offset 272,
 *                        packed swapped Karatsuba halves {H'_x} at offset 400)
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

/* Parallel AES-256 encrypt of 2 independent blocks using rk in v0..v14. */
.macro AES256_ROUND2 r0, r1, rk
	aese	\r0\().16b, \rk\().16b
	aesmc	\r0\().16b, \r0\().16b
	aese	\r1\().16b, \rk\().16b
	aesmc	\r1\().16b, \r1\().16b
.endm

.macro AES256_ENC2 r0, r1
	AES256_ROUND2 \r0, \r1, v0
	AES256_ROUND2 \r0, \r1, v1
	AES256_ROUND2 \r0, \r1, v2
	AES256_ROUND2 \r0, \r1, v3
	AES256_ROUND2 \r0, \r1, v4
	AES256_ROUND2 \r0, \r1, v5
	AES256_ROUND2 \r0, \r1, v6
	AES256_ROUND2 \r0, \r1, v7
	AES256_ROUND2 \r0, \r1, v8
	AES256_ROUND2 \r0, \r1, v9
	AES256_ROUND2 \r0, \r1, v10
	AES256_ROUND2 \r0, \r1, v11
	AES256_ROUND2 \r0, \r1, v12
	aese	\r0\().16b, v13.16b
	aese	\r1\().16b, v13.16b
	eor	\r0\().16b, \r0\().16b, v14.16b
	eor	\r1\().16b, \r1\().16b, v14.16b
.endm

/* Parallel AES-256 encrypt of 4 independent blocks using rk in v0..v14. */
.macro AES256_ROUND4 r0, r1, r2, r3, rk
	aese	\r0\().16b, \rk\().16b
	aesmc	\r0\().16b, \r0\().16b
	aese	\r1\().16b, \rk\().16b
	aesmc	\r1\().16b, \r1\().16b
	aese	\r2\().16b, \rk\().16b
	aesmc	\r2\().16b, \r2\().16b
	aese	\r3\().16b, \rk\().16b
	aesmc	\r3\().16b, \r3\().16b
.endm

.macro AES256_ENC4 r0, r1, r2, r3
	AES256_ROUND4 \r0, \r1, \r2, \r3, v0
	AES256_ROUND4 \r0, \r1, \r2, \r3, v1
	AES256_ROUND4 \r0, \r1, \r2, \r3, v2
	AES256_ROUND4 \r0, \r1, \r2, \r3, v3
	AES256_ROUND4 \r0, \r1, \r2, \r3, v4
	AES256_ROUND4 \r0, \r1, \r2, \r3, v5
	AES256_ROUND4 \r0, \r1, \r2, \r3, v6
	AES256_ROUND4 \r0, \r1, \r2, \r3, v7
	AES256_ROUND4 \r0, \r1, \r2, \r3, v8
	AES256_ROUND4 \r0, \r1, \r2, \r3, v9
	AES256_ROUND4 \r0, \r1, \r2, \r3, v10
	AES256_ROUND4 \r0, \r1, \r2, \r3, v11
	AES256_ROUND4 \r0, \r1, \r2, \r3, v12
	aese	\r0\().16b, v13.16b
	aese	\r1\().16b, v13.16b
	aese	\r2\().16b, v13.16b
	aese	\r3\().16b, v13.16b
	eor	\r0\().16b, \r0\().16b, v14.16b
	eor	\r1\().16b, \r1\().16b, v14.16b
	eor	\r2\().16b, \r2\().16b, v14.16b
	eor	\r3\().16b, \r3\().16b, v14.16b
.endm

/* Parallel AES-256 encrypt of 5 independent blocks using rk in v0..v14. */
.macro AES256_ROUND5 r0, r1, r2, r3, r4, rk
	aese	\r0\().16b, \rk\().16b
	aesmc	\r0\().16b, \r0\().16b
	aese	\r1\().16b, \rk\().16b
	aesmc	\r1\().16b, \r1\().16b
	aese	\r2\().16b, \rk\().16b
	aesmc	\r2\().16b, \r2\().16b
	aese	\r3\().16b, \rk\().16b
	aesmc	\r3\().16b, \r3\().16b
	aese	\r4\().16b, \rk\().16b
	aesmc	\r4\().16b, \r4\().16b
.endm

.macro AES256_ENC5 r0, r1, r2, r3, r4
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v0
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v1
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v2
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v3
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v4
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v5
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v6
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v7
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v8
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v9
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v10
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v11
	AES256_ROUND5 \r0, \r1, \r2, \r3, \r4, v12
	aese	\r0\().16b, v13.16b
	aese	\r1\().16b, v13.16b
	aese	\r2\().16b, v13.16b
	aese	\r3\().16b, v13.16b
	aese	\r4\().16b, v13.16b
	eor	\r0\().16b, \r0\().16b, v14.16b
	eor	\r1\().16b, \r1\().16b, v14.16b
	eor	\r2\().16b, \r2\().16b, v14.16b
	eor	\r3\().16b, \r3\().16b, v14.16b
	eor	\r4\().16b, \r4\().16b, v14.16b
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

/* Karatsuba accumulate x * h using precomputed hx (lo^hi in d[0]). */
.macro CLMUL256_ACC_PX lo, mid, hi, x, h, hx, t1, t2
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
 * x2.d[1] directly without ins. Clobbers x1, x2, t1, t2, t3, t4. */
.macro CLMUL256_SET2_NI lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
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
.macro CLMUL256_ACC2_NI lo, mid, hi, x1, h1, x2, h2, hx12, t1, t2, t3, t4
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
.macro GCM256_REDUCE_FAST dst, lo, mid, hi, poly, zero, t1, t2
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

/* Gueron 2-PMULL reduction using x7 = 0xc200000000000000 (for single-shot init/tag paths). */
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

/* Copy 1..15 bytes from [src] to zeroed 16B buffer [dst] without byte-loop overhead.
 * Preserves len. Clobbers x14, x15, w14, w15, src, dst. */
.macro COPY_TAIL16_256 dst, src, len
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
 * Assumes src [hp] has H'^1..H'^8 at +0..+127 and x7=0xc200000000000000.
 * Pins v30=zero, v31=poly. Preserves v0..v16, x7, x10, x11, x12, x13, x19..x26.
 * Uses only v17..v29 and x14, x15. */
.macro DERIVE256_H9_16 dst, hp
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
	ldr	q24, [\hp, #112]		/* H'^8 */
	ext	v25.16b, v24.16b, v24.16b, #8
	eor	v25.16b, v25.16b, v24.16b	/* H'^8_x in d[0] */
	mov	x14, #0
90:
	add	x15, \hp, x14
	ldp	q20, q21, [x15]			/* H'^(k), H'^(k+1) */
	CLMUL256_SET_PX v17, v18, v19, v20, v24, v25, v23
	GCM256_REDUCE_FAST v26, v17, v18, v19, v31, v30, v23, v22
	CLMUL256_SET_PX v17, v18, v19, v21, v24, v25, v23
	GCM256_REDUCE_FAST v27, v17, v18, v19, v31, v30, v23, v22
	add	x15, \dst, x14
	stp	q26, q27, [x15]
	/* Compute packed swapped pair {H'^(k+9)_x, H'^(k+8)_x} */
	ext	v28.16b, v26.16b, v26.16b, #8
	ext	v29.16b, v27.16b, v27.16b, #8
	eor	v28.16b, v28.16b, v26.16b	/* H'^(k+8)_x */
	eor	v29.16b, v29.16b, v27.16b	/* H'^(k+9)_x */
	ins	v29.d[1], v28.d[0]		/* d[0]=H'^(k+9)_x, d[1]=H'^(k+8)_x */
	add	x15, \dst, x14, lsr #1
	str	q29, [x15, #128]
	add	x14, x14, #32
	cmp	x14, #128
	b.lo	90b
.endm

/* Internal helper: multiply v16 by H'^1 (at [x10]) into v16 using pinned v30=0, v31=poly.
 * Clobbers: v17..v23. Preserves v0..v15, v30, v31. */
	.text
	.p2align 4
LSYM(gcm256_mul_h1_fast):
	mov	v20.16b, v16.16b
	ldr	q21, [x10, #0]
	ldr	d23, [x10, #136]		/* H'^1_x (swapped pair order) */
	CLMUL256_SET_PX v17, v18, v19, v20, v21, v23, v22
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	ret

/* Internal helper: absorb x12 bytes at [x11] into GHASH state v16 using H'^1..H'^8 at [x10].
 * Uses 16-block (256B) delayed reduction when len >= 1536, zero-ins 8-block (128B),
 * 4-block (64B), 3-block (48B), 2-block (32B), 1-block (16B), and TBZ tail copy.
 * Requires x7 = 0xc200000000000000. Preserves x7, x10, x19..x26, v0..v15, v30, v31. */
	.p2align 4
LSYM(gcm256_ghash_buf):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)

	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7

	cmp	x12, #1536
	b.hs	LSYM(gh256_1024_setup)
	cmp	x12, #128
	b.lo	LSYM(gh256_rem64_check)

	.p2align 4
LSYM(gh256_loop128):
	/* Blocks 2..7 first (no wait on v16), then 0..1 */
	ldp	q20, q21, [x11, #32]
	ldp	q22, q23, [x10, #64]		/* q22=H'^5, q23=H'^6 */
	ldr	q24, [x10, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #64]
	ldp	q22, q23, [x10, #32]		/* q22=H'^3, q23=H'^4 */
	ldr	q24, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #96]
	ldp	q22, q23, [x10, #0]		/* q22=H'^1, q23=H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #0]
	ldp	q22, q23, [x10, #96]		/* q22=H'^7, q23=H'^8 */
	ldr	q24, [x10, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gh256_loop128)
	b	LSYM(gh256_rem64_check)

LSYM(gh256_1024_setup):
	sub	sp, sp, #256
	mov	x17, sp
	DERIVE256_H9_16 x17, x10
	.p2align 4
LSYM(gh256_loop256):
	/* Bytes 128..255 with H'^8..H'^1 */
	ldp	q20, q21, [x11, #160]
	ldp	q22, q23, [x10, #64]
	ldr	q24, [x10, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #192]
	ldp	q22, q23, [x10, #32]
	ldr	q24, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #224]
	ldp	q22, q23, [x10, #0]
	ldr	q24, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #128]
	ldp	q22, q23, [x10, #96]
	ldr	q24, [x10, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	/* Bytes 0..127 with H'^16..H'^9 from [x17] */
	ldp	q20, q21, [x11, #32]
	ldp	q22, q23, [x17, #64]
	ldr	q24, [x17, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #64]
	ldp	q22, q23, [x17, #32]
	ldr	q24, [x17, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #96]
	ldp	q22, q23, [x17, #0]
	ldr	q24, [x17, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	ldp	q20, q21, [x11, #0]
	ldp	q22, q23, [x17, #96]
	ldr	q24, [x17, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28

	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	add	x11, x11, #256
	sub	x12, x12, #256
	cmp	x12, #256
	b.hs	LSYM(gh256_loop256)
	add	sp, sp, #256
	cmp	x12, #128
	b.hs	LSYM(gh256_loop128)

LSYM(gh256_rem64_check):
	cmp	x12, #64
	b.lo	LSYM(gh256_rem48_check)
	ldp	q20, q21, [x11, #0]
	ldp	q22, q23, [x10, #32]		/* H'^3, H'^4 */
	ldr	q24, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	ldp	q20, q21, [x11, #32]
	ldp	q22, q23, [x10, #0]		/* H'^1, H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	add	x11, x11, #64
	sub	x12, x12, #64

LSYM(gh256_rem48_check):
	cmp	x12, #48
	b.lo	LSYM(gh256_rem32_check)
	ldp	q20, q21, [x11, #16]		/* blk1 (H'^2), blk2 (H'^1) */
	ldp	q22, q23, [x10, #0]		/* q22=H'^1, q23=H'^2 */
	ldr	q24, [x10, #128]		/* {H'^2_x, H'^1_x} */
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	ldr	q20, [x11, #0]			/* blk0 (H'^3) */
	ldr	q23, [x10, #32]			/* H'^3 */
	ldr	d22, [x10, #152]		/* H'^3_x (swapped order at +144+8) */
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC_PX v17, v18, v19, v20, v23, v22, v25, v26
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	add	x11, x11, #48
	sub	x12, x12, #48
	b	LSYM(gh256_tail)

LSYM(gh256_rem32_check):
	cmp	x12, #32
	b.lo	LSYM(gh256_rem16_check)
	ldp	q20, q21, [x11, #0]
	ldp	q22, q23, [x10, #0]		/* H'^1, H'^2 */
	ldr	q24, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	add	x11, x11, #32
	sub	x12, x12, #32

LSYM(gh256_rem16_check):
	cmp	x12, #16
	b.lo	LSYM(gh256_tail)
	ldr	q20, [x11], #16
	ldr	q23, [x10, #0]
	ldr	d22, [x10, #136]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET_PX v17, v18, v19, v20, v23, v22, v25
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	sub	x12, x12, #16

LSYM(gh256_tail):
	cbz	x12, LSYM(gh256_done)
	mov	x16, x13
	COPY_TAIL16_256 x16, x11, x12
	ldr	q20, [x13]
	ldr	q23, [x10, #0]
	ldr	d22, [x10, #136]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET_PX v17, v18, v19, v20, v23, v22, v25
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21

LSYM(gh256_done):
	ldp	x29, x30, [sp], #16
	ret

/* Fused seal helper: hashes ct (x25, x24) + length block (x24<<3, x22<<3) + BSWAP16
 * into v16 with a SINGLE v30=0/v31=poly setup and zero extra gcm256_mul_h1 call.
 * Uses only v17..v31. Preserves v0..v15, x7, x10, x19..x26. */
	.p2align 4
LSYM(gcm256_ghash_ct_len):
	stp	x29, x30, [sp, #-16]!
	add	x13, sp, #(16 + STK_TMP)
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
	mov	x11, x25
	mov	x12, x24
	cbz	x12, LSYM(ghctl_len)
	bl	LSYM(gh256_entry_pinned)
LSYM(ghctl_len):
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [x13]
	ldr	q20, [x13]
	eor	v16.16b, v16.16b, v20.16b
	ldr	q21, [x10, #0]
	ldr	d23, [x10, #136]
	CLMUL256_SET_PX v17, v18, v19, v16, v21, v23, v22
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21
	BSWAP16_256 v16, v16
	ldp	x29, x30, [sp], #16
	ret

	.p2align 4
LSYM(gh256_entry_pinned):
	stp	x29, x30, [sp, #-16]!
	cmp	x12, #1536
	b.hs	LSYM(gh256_1024_setup)
	cmp	x12, #128
	b.hs	LSYM(gh256_loop128)
	b	LSYM(gh256_rem64_check)

/* Dedicated open-path GHASH helper:
 *   - Pins H'^1..H'^8 in v0..v7 and packed {H'_x} pairs in v8..v11
 *   - Pins zero in v30 and poly in v31 (zero ins instructions in GCM256_REDUCE_FAST)
 *   - Uses 16-block (256B) delayed reduction when ct_len or aad_len >= 1536
 *   - Uses zero-ins 8/4/3/2/1-block Karatsuba GHASH and TBZ tail copy.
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
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7

	mov	x17, #0
	cmp	x24, #1536
	b.hs	LSYM(gho256_alloc_h16)
	cmp	x22, #1536
	b.lo	LSYM(gho256_start_no16)
LSYM(gho256_alloc_h16):
	sub	sp, sp, #256
	mov	x17, sp
	DERIVE256_H9_16 x17, x10

LSYM(gho256_start_no16):
	mov	x11, x21
	mov	x12, x22
	mov	w9, #0
	cbz	x12, LSYM(gho256_pass_done)
LSYM(gho256_pass_start):
	cbz	x17, LSYM(gho256_check128)
	cmp	x12, #256
	b.lo	LSYM(gho256_check128)

	.p2align 4
LSYM(gho256_loop256):
	/* Bytes 128..255 with pinned H'^8..H'^1 */
	ldp	q20, q21, [x11, #160]
	ldp	q12, q13, [x11, #192]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v5, v21, v4, v10, v22, v23, v24, v25
	BSWAP16_256 v12, v12
	BSWAP16_256 v13, v13
	CLMUL256_ACC2_NI v17, v18, v19, v12, v3, v13, v2, v9, v22, v23, v24, v25
	ldp	q20, q21, [x11, #224]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v1, v21, v0, v8, v22, v23, v24, v25
	ldp	q20, q21, [x11, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v7, v21, v6, v11, v22, v23, v24, v25

	/* Bytes 0..127 with H'^16..H'^9 from [x17] */
	ldp	q20, q21, [x11, #32]
	ldp	q26, q27, [x17, #64]
	ldr	q28, [x17, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v27, v21, v26, v28, v22, v23, v24, v25

	ldp	q20, q21, [x11, #64]
	ldp	q26, q27, [x17, #32]
	ldr	q28, [x17, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v27, v21, v26, v28, v22, v23, v24, v25

	ldp	q20, q21, [x11, #96]
	ldp	q26, q27, [x17, #0]
	ldr	q28, [x17, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v27, v21, v26, v28, v22, v23, v24, v25

	ldp	q20, q21, [x11, #0]
	ldp	q26, q27, [x17, #96]
	ldr	q28, [x17, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_NI v17, v18, v19, v20, v27, v21, v26, v28, v22, v23, v24, v25

	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	add	x11, x11, #256
	sub	x12, x12, #256
	cmp	x12, #256
	b.hs	LSYM(gho256_loop256)

LSYM(gho256_check128):
	cmp	x12, #128
	b.lo	LSYM(gho256_rem64_check)

	.p2align 4
LSYM(gho256_loop128):
	ldp	q20, q21, [x11, #32]		/* blk2, blk3 */
	ldp	q12, q13, [x11, #64]		/* blk4, blk5 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v5, v21, v4, v10, v22, v23, v24, v25
	BSWAP16_256 v12, v12
	BSWAP16_256 v13, v13
	CLMUL256_ACC2_NI v17, v18, v19, v12, v3, v13, v2, v9, v22, v23, v24, v25
	ldp	q20, q21, [x11, #96]		/* blk6, blk7 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v1, v21, v0, v8, v22, v23, v24, v25
	ldp	q20, q21, [x11, #0]		/* blk0, blk1 */
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_NI v17, v18, v19, v20, v7, v21, v6, v11, v22, v23, v24, v25

	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	add	x11, x11, #128
	sub	x12, x12, #128
	cmp	x12, #128
	b.hs	LSYM(gho256_loop128)

LSYM(gho256_rem64_check):
	cmp	x12, #64
	b.lo	LSYM(gho256_rem48_check)
	ldp	q20, q21, [x11, #0]
	ldp	q12, q13, [x11, #32]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET2_NI v17, v18, v19, v20, v3, v21, v2, v9, v22, v23, v24, v25
	BSWAP16_256 v12, v12
	BSWAP16_256 v13, v13
	CLMUL256_ACC2_NI v17, v18, v19, v12, v1, v13, v0, v8, v22, v23, v24, v25
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	add	x11, x11, #64
	sub	x12, x12, #64

LSYM(gho256_rem48_check):
	cmp	x12, #48
	b.lo	LSYM(gho256_rem32_check)
	ldp	q20, q21, [x11, #16]		/* blk1 (H'^2), blk2 (H'^1) */
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v1, v21, v0, v8, v22, v23, v24, v25
	ldr	q20, [x11, #0]			/* blk0 (H'^3) */
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v9.16b, v9.16b, #8	/* H'^3_x */
	CLMUL256_ACC_PX v17, v18, v19, v20, v2, v23, v24, v25
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	add	x11, x11, #48
	sub	x12, x12, #48
	b	LSYM(gho256_tail)

LSYM(gho256_rem32_check):
	cmp	x12, #32
	b.lo	LSYM(gho256_rem16_check)
	ldp	q20, q21, [x11, #0]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_SET2_NI v17, v18, v19, v20, v1, v21, v0, v8, v22, v23, v24, v25
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	add	x11, x11, #32
	sub	x12, x12, #32

LSYM(gho256_rem16_check):
	cmp	x12, #16
	b.lo	LSYM(gho256_tail)
	ldr	q20, [x11], #16
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	sub	x12, x12, #16

LSYM(gho256_tail):
	cbz	x12, LSYM(gho256_pass_done)
	mov	x16, x13
	COPY_TAIL16_256 x16, x11, x12
	ldr	q20, [x13]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23

LSYM(gho256_pass_done):
	cbnz	w9, LSYM(gho256_len_block)
	mov	w9, #1
	mov	x11, x23
	mov	x12, x24
	cbnz	x12, LSYM(gho256_pass_start)

LSYM(gho256_len_block):
	cbz	x17, 1f
	add	sp, sp, #256
1:
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [x13]
	ldr	q20, [x13]
	eor	v20.16b, v20.16b, v16.16b
	ext	v23.16b, v8.16b, v8.16b, #8
	CLMUL256_SET_PX v17, v18, v19, v20, v0, v23, v22
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v22, v23
	BSWAP16_256 v16, v16
	ldp	x29, x30, [sp], #16
	ret

/* Init SIMD counter vectors v17={c..c+3}, v18={c+4..c+7}, v19={8,8,8,8} from w16. */
.macro INIT_CTR256_SIMD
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
.endm

/* Prepare 8 counter blocks in v21..v28 from base J0 in v15 and SIMD counter vectors v17..v19. */
.macro PREP_CTR256_8_SIMD
	rev32	v20.16b, v17.16b
	rev32	v29.16b, v18.16b
	add	v17.4s, v17.4s, v19.4s
	add	v18.4s, v18.4s, v19.4s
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
.endm

/* Internal helper: AES-256-CTR from counter w16 with nonce base v15 and pinned rk in v0..v14.
 * Reads x14 bytes from [x13], writes to [x15].
 * Uses 8-block (128B) SIMD counter loop with overlapped input loads, plus 4-block (64B),
 * 2-block (32B), 1-block (16B) parallel tails, and TBZ partial tail copy.
 * Preserves x7, x10, x19..x26, v0..v16. */
	.p2align 4
LSYM(gcm256_ctr_from):
	cmp	x14, #128
	b.lo	LSYM(ctr256_rem64_check)

	INIT_CTR256_SIMD

	.p2align 4
LSYM(ctr256_loop128):
	PREP_CTR256_8_SIMD
	add	w16, w16, #8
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
	/* Overlap input loads with round 13 (v20, v29, v30, v31 free) */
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

LSYM(ctr256_rem64_check):
	cmp	x14, #64
	b.lo	LSYM(ctr256_rem32_check)
	add	w1, w16, #1
	add	w2, w16, #2
	add	w3, w16, #3
	rev	w4, w16
	rev	w1, w1
	rev	w2, w2
	rev	w3, w3
	add	w16, w16, #4
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v23.16b, v15.16b
	mov	v24.16b, v15.16b
	mov	v21.s[3], w4
	mov	v22.s[3], w1
	mov	v23.s[3], w2
	mov	v24.s[3], w3
	AES256_ENC4 v21, v22, v23, v24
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

LSYM(ctr256_rem32_check):
	cmp	x14, #32
	b.lo	LSYM(ctr256_rem16_check)
	add	w1, w16, #1
	rev	w2, w16
	rev	w1, w1
	add	w16, w16, #2
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v21.s[3], w2
	mov	v22.s[3], w1
	AES256_ENC2 v21, v22
	ldp	q29, q30, [x13, #0]
	eor	v21.16b, v21.16b, v29.16b
	eor	v22.16b, v22.16b, v30.16b
	stp	q21, q22, [x15, #0]
	add	x13, x13, #32
	add	x15, x15, #32
	sub	x14, x14, #32

LSYM(ctr256_rem16_check):
	cmp	x14, #16
	b.lo	LSYM(ctr256_tail)
	mov	v21.16b, v15.16b
	rev	w17, w16
	mov	v21.s[3], w17
	add	w16, w16, #1
	AES256_ENC1 v21
	ldr	q29, [x13], #16
	eor	v21.16b, v21.16b, v29.16b
	str	q21, [x15], #16
	sub	x14, x14, #16

LSYM(ctr256_tail):
	cbz	x14, LSYM(ctr256_done)
	mov	v21.16b, v15.16b
	rev	w17, w16
	mov	v21.s[3], w17
	AES256_ENC1 v21
	add	x11, sp, #STK_KS
	str	q21, [x11]
	mov	x12, #0
LSYM(ctr256_t8):
	tbz	x14, #3, LSYM(ctr256_t4)
	ldr	x16, [x13, x12]
	ldr	x17, [x11, x12]
	eor	x16, x16, x17
	str	x16, [x15, x12]
	add	x12, x12, #8
LSYM(ctr256_t4):
	tbz	x14, #2, LSYM(ctr256_t2)
	ldr	w16, [x13, x12]
	ldr	w17, [x11, x12]
	eor	w16, w16, w17
	str	w16, [x15, x12]
	add	x12, x12, #4
LSYM(ctr256_t2):
	tbz	x14, #1, LSYM(ctr256_t1)
	ldrh	w16, [x13, x12]
	ldrh	w17, [x11, x12]
	eor	w16, w16, w17
	strh	w16, [x15, x12]
	add	x12, x12, #2
LSYM(ctr256_t1):
	tbz	x14, #0, LSYM(ctr256_tzero)
	ldrb	w16, [x13, x12]
	ldrb	w17, [x11, x12]
	eor	w16, w16, w17
	strb	w16, [x15, x12]
LSYM(ctr256_tzero):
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
 *   x0 = g (populates reflected H'^1..H'^8 at g + GCM256_POWERS_OFF)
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
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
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
	bl	LSYM(gcm256_mul_h1_fast)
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
 *   - Small path (len <= 112B): encrypts J0 mask (ctr=1) + payload (ctr=2..k) in ONE
 *     parallel 2/4/8-block AES-256 batch, then hashes CT with zero-ins Karatsuba GHASH.
 *   - Bulk path (len >= 113B): 8-block SIMD-counter AES-256-CTR + 16-block zero-ins GHASH
 *     (eliminates crypto-pipe contention and halves reduction count).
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

	mov	x13, x23		/* cur in */
	mov	x14, x24		/* remaining len */
	mov	x15, x25		/* cur out */
	mov	w16, #2			/* CTR counter */

	cmp	x14, #1536
	b.hs	LSYM(seal256_bulk)

	/* Hash AAD first for small (< 113B) and stitched (128..1535B) paths */
	movi	v16.16b, #0
	mov	x11, x21
	mov	x12, x22
	cbz	x12, LSYM(seal256_aad_done)
	bl	LSYM(gcm256_ghash_buf)
LSYM(seal256_aad_done):

	mov	x13, x23		/* cur in */
	mov	x14, x24		/* remaining len */
	mov	x15, x25		/* cur out */
	mov	w16, #2			/* CTR counter */

	cmp	x14, #128
	b.hs	LSYM(seal256_stitch_entry)
	cmp	x14, #112
	b.hi	LSYM(seal256_tail_ctr)

	/* ---- Fast small-packet seal (len <= 112B) ----
	 * Encrypt J0 mask (ctr=1) AND payload blocks (ctr=2..k) in ONE parallel AES-256 batch! */
	cbz	x14, LSYM(seal256_tag)
	cmp	x14, #16
	b.hi	LSYM(seal256_small_gt16)

	/* len in [1..16]: 2 blocks total (v21=ctr1/J0, v22=ctr2) */
	mov	w1, #1
	mov	w2, #2
	rev	w1, w1
	rev	w2, w2
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	AES256_ENC2 v21, v22
	str	q21, [sp, #STK_TAG]
	b.lo	LSYM(ss256_t16)
	ldr	q29, [x13], #16
	eor	v22.16b, v22.16b, v29.16b
	str	q22, [x15], #16
	b	LSYM(seal256_small_ghash_j0)

LSYM(seal256_small_gt16):
	cmp	x14, #48
	b.hi	LSYM(seal256_small_gt48)

	/* len in [17..48]: 4 blocks total (v21=ctr1/J0, v22..v24=ctr2..4) */
	mov	w1, #1
	mov	w2, #2
	mov	w3, #3
	mov	w4, #4
	rev	w1, w1
	rev	w2, w2
	rev	w3, w3
	rev	w4, w4
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v23.16b, v15.16b
	mov	v24.16b, v15.16b
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	mov	v23.s[3], w3
	mov	v24.s[3], w4
	AES256_ENC4 v21, v22, v23, v24
	str	q21, [sp, #STK_TAG]
	ldr	q29, [x13], #16
	eor	v22.16b, v22.16b, v29.16b
	str	q22, [x15], #16
	sub	x14, x14, #16
	cmp	x14, #16
	b.lo	LSYM(ss256_t32)
	ldr	q29, [x13], #16
	eor	v23.16b, v23.16b, v29.16b
	str	q23, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal256_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss256_t48)
	ldr	q29, [x13], #16
	eor	v24.16b, v24.16b, v29.16b
	str	q24, [x15], #16
	b	LSYM(seal256_small_ghash_j0)

LSYM(ss256_t16):
	mov	v24.16b, v22.16b
	b	LSYM(ss256_t48)
LSYM(ss256_t32):
	mov	v24.16b, v23.16b
LSYM(ss256_t48):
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
	b	LSYM(seal256_small_ghash_j0)

LSYM(seal256_small_gt48):
	cmp	x14, #64
	b.hi	LSYM(seal256_small_gt64)

	/* len in [49..64]: 5 blocks total (v21=ctr1/J0, v22..v25=ctr2..5) */
	mov	w1, #1
	mov	w2, #2
	mov	w3, #3
	mov	w4, #4
	mov	w5, #5
	rev	w1, w1
	rev	w2, w2
	rev	w3, w3
	rev	w4, w4
	rev	w5, w5
	mov	v21.16b, v15.16b
	mov	v22.16b, v15.16b
	mov	v23.16b, v15.16b
	mov	v24.16b, v15.16b
	mov	v25.16b, v15.16b
	mov	v21.s[3], w1
	mov	v22.s[3], w2
	mov	v23.s[3], w3
	mov	v24.s[3], w4
	mov	v25.s[3], w5
	AES256_ENC5 v21, v22, v23, v24, v25
	str	q21, [sp, #STK_TAG]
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
	b.lo	LSYM(ss256_8_t1)
	ldr	q29, [x13], #16
	eor	v25.16b, v25.16b, v29.16b
	str	q25, [x15], #16
	b	LSYM(seal256_small_ghash_j0)

LSYM(seal256_small_gt64):
	/* len in [65..112]: 8 blocks total (v21=ctr1/J0, v22..v28=ctr2..8) */
	mov	w16, #1
	INIT_CTR256_SIMD
	PREP_CTR256_8_SIMD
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
	str	q21, [sp, #STK_TAG]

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
	b.lo	LSYM(ss256_8_t1)
	ldr	q29, [x13], #16
	eor	v25.16b, v25.16b, v29.16b
	str	q25, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal256_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss256_8_t2)
	ldr	q29, [x13], #16
	eor	v26.16b, v26.16b, v29.16b
	str	q26, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal256_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss256_8_t3)
	ldr	q29, [x13], #16
	eor	v27.16b, v27.16b, v29.16b
	str	q27, [x15], #16
	sub	x14, x14, #16
	cbz	x14, LSYM(seal256_small_ghash_j0)
	cmp	x14, #16
	b.lo	LSYM(ss256_8_t4)
	ldr	q29, [x13], #16
	eor	v28.16b, v28.16b, v29.16b
	str	q28, [x15], #16
	b	LSYM(seal256_small_ghash_j0)

LSYM(ss256_8_t1):
	mov	v28.16b, v25.16b
	b	LSYM(ss256_8_t4)
LSYM(ss256_8_t2):
	mov	v28.16b, v26.16b
	b	LSYM(ss256_8_t4)
LSYM(ss256_8_t3):
	mov	v28.16b, v27.16b
LSYM(ss256_8_t4):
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

LSYM(seal256_small_ghash_j0):
	bl	LSYM(gcm256_ghash_ct_len)
	ldr	q21, [sp, #STK_TAG]
	eor	v16.16b, v16.16b, v21.16b
	str	q16, [x25, x24]
	b	LSYM(seal256_epilogue)

LSYM(seal256_stitch_entry):
	/* Stitched 8-block AES-256-CTR + GHASH for 128..1535B (hides out write-to-read drain). */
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
	mov	x11, x15
	add	x13, x13, #128
	add	x15, x15, #128
	sub	x14, x14, #128
	cmp	x14, #128
	b.lo	LSYM(seal256_finish_last128)

	.p2align 4
LSYM(seal256_stitch_loop):
	PREP_CTR8_256

	AES256_ROUND8 v0
	ldr	q20, [x11, #0]
	ldr	q29, [x10, #112]
	ldr	d31, [x10, #176]
	BSWAP16_256 v20, v20
	eor	v20.16b, v20.16b, v16.16b

	AES256_ROUND8 v1
	CLMUL256_SET_PX v17, v18, v19, v20, v29, v31, v30

	AES256_ROUND8 v2
	ldp	q20, q29, [x11, #16]
	ldr	q31, [x10, #96]
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v3
	ldr	d30, [x10, #184]
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v4
	ldr	q31, [x10, #80]
	ldr	d30, [x10, #160]
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v5
	ldp	q20, q29, [x11, #48]
	ldr	q31, [x10, #64]
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v6
	ldr	d30, [x10, #168]
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v7
	ldr	q31, [x10, #48]
	ldr	d30, [x10, #144]
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v8
	ldp	q20, q29, [x11, #80]
	ldr	q31, [x10, #32]
	BSWAP16_256 v20, v20
	BSWAP16_256 v29, v29

	AES256_ROUND8 v9
	ldr	d30, [x10, #152]
	pmull	v16.1q, v20.1d, v31.1d
	pmull2	v31.1q, v20.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v20.16b, v20.16b, #8
	eor	v20.16b, v20.16b, v16.16b
	pmull	v16.1q, v20.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v10
	ldr	q31, [x10, #16]
	ldr	d30, [x10, #128]
	pmull	v16.1q, v29.1d, v31.1d
	pmull2	v31.1q, v29.2d, v31.2d
	eor	v17.16b, v17.16b, v16.16b
	eor	v19.16b, v19.16b, v31.16b
	ext	v16.16b, v29.16b, v29.16b, #8
	eor	v29.16b, v29.16b, v16.16b
	pmull	v16.1q, v29.1d, v30.1d
	eor	v18.16b, v18.16b, v16.16b

	AES256_ROUND8 v11
	ldr	q20, [x11, #112]
	ldr	q31, [x10, #0]
	BSWAP16_256 v20, v20

	AES256_ROUND8 v12
	ldr	d30, [x10, #136]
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
	/* Zero-ins Karatsuba GHASH of final stitched 128B ciphertext block at [x11] */
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
	ldp	q20, q21, [x11, #32]
	ldp	q22, q23, [x10, #64]
	ldr	q24, [x10, #160]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_SET2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	ldp	q20, q21, [x11, #64]
	ldp	q22, q23, [x10, #32]
	ldr	q24, [x10, #144]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	ldp	q20, q21, [x11, #96]
	ldp	q22, q23, [x10, #0]
	ldr	q24, [x10, #128]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	ldp	q20, q21, [x11, #0]
	ldp	q22, q23, [x10, #96]
	ldr	q24, [x10, #176]
	BSWAP16_256 v20, v20
	BSWAP16_256 v21, v21
	eor	v20.16b, v20.16b, v16.16b
	CLMUL256_ACC2_NI v17, v18, v19, v20, v23, v21, v22, v24, v25, v26, v27, v28
	GCM256_REDUCE_FAST v16, v17, v18, v19, v31, v30, v20, v21

LSYM(seal256_tail_ctr):
	cbz	x14, LSYM(seal256_tag)
	mov	x26, x15
	mov	x23, x14
	bl	LSYM(gcm256_ctr_from)
	mov	x11, x26
	mov	x12, x23
	bl	LSYM(gcm256_ghash_buf)

LSYM(seal256_tag):
	movi	v30.16b, #0
	movi	v31.16b, #0
	ins	v31.d[0], x7
	lsl	x11, x24, #3
	lsl	x12, x22, #3
	stp	x11, x12, [sp, #STK_TMP]
	ldr	q20, [sp, #STK_TMP]
	eor	v16.16b, v16.16b, v20.16b
	bl	LSYM(gcm256_mul_h1_fast)
	BSWAP16_256 v16, v16
	mov	v21.16b, v15.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	eor	v16.16b, v16.16b, v21.16b
	str	q16, [x25, x24]
	b	LSYM(seal256_epilogue)

LSYM(seal256_bulk):
	/* Non-stitched bulk (>= 1536B): CTR + J0 mask while rk pinned in v0..v14,
	 * then 16-block zero-ins GHASH with H'^1..H'^8 + {H'_x} pinned in v0..v11! */
	bl	LSYM(gcm256_ctr_from)
	mov	v21.16b, v15.16b
	mov	w17, #1
	rev	w17, w17
	mov	v21.s[3], w17
	AES256_ENC1 v21
	str	q21, [sp, #STK_TAG]
	mov	x23, x25
	movi	v16.16b, #0
	bl	LSYM(gcm256_ghash_open_all)
	ldr	q21, [sp, #STK_TAG]
	eor	v16.16b, v16.16b, v21.16b
	str	q16, [x25, x24]

LSYM(seal256_epilogue):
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
