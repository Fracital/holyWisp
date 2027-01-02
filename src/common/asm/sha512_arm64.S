/*
 * src/common/asm/sha512_arm64.S - AArch64 SHA-512 multi-block compression kernels.
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Exports two entry points selected at runtime in sha512.c:
 *   1. hw_sha512_blocks_arm64_sha512_asm (ARMv8.2-A FEAT_SHA512: sha512h/h2/su0/su1)
 *      Gated by getauxval(AT_HWCAP) & HWCAP_SHA512 (Linux) or
 *      hw.optional.armv8_2_sha512 / FEAT_SHA512 (macOS).
 *   2. hw_sha512_blocks_arm64_asm (baseline ARMv8-A barrel-shifter + NEON rev64)
 *      Used on older ARM64 CPUs without FEAT_SHA512 (e.g. Snapdragon 835 / MSM8998).
 *
 * C declarations:
 *   void hw_sha512_blocks_arm64_sha512_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *   void hw_sha512_blocks_arm64_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *     x0 = h[8]
 *     x1 = data pointer
 *     x2 = number of 128-byte blocks
 *
 * Register x18/w18 is never touched (reserved on Darwin). Stack stays 16-byte aligned.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8.2-a+sha3

/*
 * Two SHA-512 rounds using ARMv8.2-A FEAT_SHA512 instructions.
 * Verified on S22 (Cortex-X2) silicon:
 *   SHA512SU0 Vd.2D, Vn.2D:         d[0] = d[0] + sig0(d[1]), d[1] = d[1] + sig0(n[0])
 *   SHA512SU1 Vd.2D, Vn.2D, Vm.2D:  d[0] = d[0] + sig1(n[0]) + m[0], d[1] = d[1] + sig1(n[1]) + m[1]
 *   SHA512H   Qd, Qn, Vm.2D:        t0 = Ch(y[1],x[0],x[1])+S1(y[1])+w[1]; tmp=t0+y[0];
 *                                   t1 = Ch(tmp,y[1],x[0])+S1(tmp)+w[0];   d = [t1, t0]
 *   SHA512H2  Qd, Qn, Vm.2D:        a0 = Maj(y[0],y[1],x[0])+S0(y[0])+w[1];
 *                                   a1 = Maj(a0,y[0],y[1])+S0(a0)+w[0];    d = [a1, a0]
 *
 * State layout (lane0 = [63:0], lane1 = [127:64]):
 *   ab = [a, b], cd = [c, d], ef = [e, f], gh = [g, h]
 * 5-register rotation (ab, cd, ef, gh, tmp) eliminates all 40 state-copy movs per block:
 *   new_ab lands in gh, new_ef lands in tmp, next step receives (gh, ab, tmp, ef, cd).
 * Pair-ahead wk calculation (add + ext) hides message+K prep behind previous sha512h/h2.
 */
.macro SHA512_HW_PAIR5 vab, qab, vcd, qcd, vef, qef, vhg, qhg, vtmp, qtmp, m, wk_cur, m1, m4, m5, m7, do_sched, m_nxt, k_nxt, wk_nxt
	ext	v18.16b, \vef\().16b, \vhg\().16b, #8	/* x = [f, g] */
	ext	v19.16b, \vcd\().16b, \vef\().16b, #8	/* y = [d, e] */
	add	\vhg\().2d, \vhg\().2d, \wk_cur\().2d	/* w = [g+W[t+1]+K[t+1], h+W[t]+K[t]] */
.if \do_sched
	sha512su0 \m\().2d, \m1\().2d
.endif
	sha512h	\qhg, q18, v19.2d			/* qhg = [t1_1, t1_0] */
.if \do_sched
	ext	v17.16b, \m4\().16b, \m5\().16b, #8
.endif
	add	\vtmp\().2d, \vhg\().2d, \vcd\().2d	/* new ef = [c+t1_1, d+t1_0] */
	sha512h2 \qhg, \qcd, \vab\().2d		/* qhg = [a_new1, a_new0] */
.if \do_sched
	sha512su1 \m\().2d, \m7\().2d, v17.2d
.endif
.ifnb \m_nxt
	add	\wk_nxt\().2d, \m_nxt\().2d, \k_nxt\().2d
	ext	\wk_nxt\().16b, \wk_nxt\().16b, \wk_nxt\().16b, #8
.endif
.endm

/* Fully unrolled 80-round FEAT_SHA512 loop (40 pairs = lcm(8, 5), zero state copies). */
FUNC_START SYM(hw_sha512_blocks_arm64_sha512_asm), 4
	cbz	x2, LSYM(s512hw_ret)

	/* Only caller-saved v0..v7 and v16..v31 used (no stack frame, x18 untouched). */
	ldp	q0, q1, [x0]
	ldp	q2, q3, [x0, #32]
	LOAD_ADDR x3, LSYM(sha512_k)

	ldp	q4, q5, [x1, #0]
	ldp	q6, q7, [x1, #32]
	ldp	q16, q17, [x1, #64]
	ldp	q18, q19, [x1, #96]
	add	x1, x1, #128
	rev64	v4.16b, v4.16b			/* m0 = W[0..1] */
	rev64	v5.16b, v5.16b			/* m1 = W[2..3] */
	rev64	v6.16b, v6.16b			/* m2 = W[4..5] */
	rev64	v7.16b, v7.16b			/* m3 = W[6..7] */
	rev64	v28.16b, v16.16b		/* m4 = W[8..9] */
	rev64	v29.16b, v17.16b		/* m5 = W[10..11] */
	rev64	v30.16b, v18.16b		/* m6 = W[12..13] */
	rev64	v31.16b, v19.16b		/* m7 = W[14..15] */

	.p2align 4
LSYM(s512hw_loop):
	mov	v24.16b, v0.16b
	mov	v25.16b, v1.16b
	mov	v26.16b, v2.16b
	mov	v27.16b, v3.16b

	/* Prime wk0 in v16 and load K[0..3] */
	ldp	q22, q23, [x3, #0]
	add	v16.2d, v4.2d, v22.2d
	ext	v16.16b, v16.16b, v16.16b, #8

	/* --- Rounds 0..15 (K at 0..127) --- */
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v4,  v16, v5,  v28, v29, v31, 1, v5,  v23, v21
	ldp	q22, q23, [x3, #32]
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v5,  v21, v6,  v29, v30, v4,  1, v6,  v22, v16
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v6,  v16, v7,  v30, v31, v5,  1, v7,  v23, v21
	ldp	q22, q23, [x3, #64]
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v7,  v21, v28, v31, v4,  v6,  1, v28, v22, v16
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v28, v16, v29, v4,  v5,  v7,  1, v29, v23, v21
	ldp	q22, q23, [x3, #96]
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v29, v21, v30, v5,  v6,  v28, 1, v30, v22, v16
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v30, v16, v31, v6,  v7,  v29, 1, v31, v23, v21
	ldp	q22, q23, [x3, #128]
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v31, v21, v4,  v7,  v28, v30, 1, v4,  v22, v16

	/* --- Rounds 16..31 (K at 128..255) --- */
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v4,  v16, v5,  v28, v29, v31, 1, v5,  v23, v21
	ldp	q22, q23, [x3, #160]
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v5,  v21, v6,  v29, v30, v4,  1, v6,  v22, v16
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v6,  v16, v7,  v30, v31, v5,  1, v7,  v23, v21
	ldp	q22, q23, [x3, #192]
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v7,  v21, v28, v31, v4,  v6,  1, v28, v22, v16
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v28, v16, v29, v4,  v5,  v7,  1, v29, v23, v21
	ldp	q22, q23, [x3, #224]
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v29, v21, v30, v5,  v6,  v28, 1, v30, v22, v16
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v30, v16, v31, v6,  v7,  v29, 1, v31, v23, v21
	ldp	q22, q23, [x3, #256]
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v31, v21, v4,  v7,  v28, v30, 1, v4,  v22, v16

	/* --- Rounds 32..47 (K at 256..383) --- */
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v4,  v16, v5,  v28, v29, v31, 1, v5,  v23, v21
	ldp	q22, q23, [x3, #288]
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v5,  v21, v6,  v29, v30, v4,  1, v6,  v22, v16
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v6,  v16, v7,  v30, v31, v5,  1, v7,  v23, v21
	ldp	q22, q23, [x3, #320]
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v7,  v21, v28, v31, v4,  v6,  1, v28, v22, v16
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v28, v16, v29, v4,  v5,  v7,  1, v29, v23, v21
	ldp	q22, q23, [x3, #352]
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v29, v21, v30, v5,  v6,  v28, 1, v30, v22, v16
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v30, v16, v31, v6,  v7,  v29, 1, v31, v23, v21
	ldp	q22, q23, [x3, #384]
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v31, v21, v4,  v7,  v28, v30, 1, v4,  v22, v16

	/* --- Rounds 48..63 (K at 384..511) --- */
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v4,  v16, v5,  v28, v29, v31, 1, v5,  v23, v21
	ldp	q22, q23, [x3, #416]
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v5,  v21, v6,  v29, v30, v4,  1, v6,  v22, v16
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v6,  v16, v7,  v30, v31, v5,  1, v7,  v23, v21
	ldp	q22, q23, [x3, #448]
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v7,  v21, v28, v31, v4,  v6,  1, v28, v22, v16
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v28, v16, v29, v4,  v5,  v7,  1, v29, v23, v21
	ldp	q22, q23, [x3, #480]
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v29, v21, v30, v5,  v6,  v28, 1, v30, v22, v16
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v30, v16, v31, v6,  v7,  v29, 1, v31, v23, v21
	ldp	q22, q23, [x3, #512]
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v31, v21, v4,  v7,  v28, v30, 1, v4,  v22, v16

	/* --- Rounds 64..79 (K at 512..639, no schedule update; rotate back to v24..v27) --- */
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v4,  v16, v5,  v28, v29, v31, 0, v5,  v23, v21
	ldp	q22, q23, [x3, #544]
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v5,  v21, v6,  v29, v30, v4,  0, v6,  v22, v16
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v6,  v16, v7,  v30, v31, v5,  0, v7,  v23, v21
	ldp	q22, q23, [x3, #576]
	SHA512_HW_PAIR5 v24,q24, v25,q25, v26,q26, v27,q27, v20,q20, v7,  v21, v28, v31, v4,  v6,  0, v28, v22, v16
	SHA512_HW_PAIR5 v27,q27, v24,q24, v20,q20, v26,q26, v25,q25, v28, v16, v29, v4,  v5,  v7,  0, v29, v23, v21
	ldp	q22, q23, [x3, #608]
	SHA512_HW_PAIR5 v26,q26, v27,q27, v25,q25, v20,q20, v24,q24, v29, v21, v30, v5,  v6,  v28, 0, v30, v22, v16
	SHA512_HW_PAIR5 v20,q20, v26,q26, v24,q24, v25,q25, v27,q27, v30, v16, v31, v6,  v7,  v29, 0, v31, v23, v21
	SHA512_HW_PAIR5 v25,q25, v20,q20, v27,q27, v24,q24, v26,q26, v31, v21, v4,  v7,  v28, v30, 0

	add	v0.2d, v0.2d, v24.2d
	add	v1.2d, v1.2d, v25.2d
	add	v2.2d, v2.2d, v26.2d
	add	v3.2d, v3.2d, v27.2d

	subs	x2, x2, #1
	b.eq	LSYM(s512hw_done)

	/* Load next block */
	ldp	q4, q5, [x1, #0]
	ldp	q6, q7, [x1, #32]
	ldp	q16, q17, [x1, #64]
	ldp	q18, q19, [x1, #96]
	add	x1, x1, #128
	rev64	v4.16b, v4.16b
	rev64	v5.16b, v5.16b
	rev64	v6.16b, v6.16b
	rev64	v7.16b, v7.16b
	rev64	v28.16b, v16.16b
	rev64	v29.16b, v17.16b
	rev64	v30.16b, v18.16b
	rev64	v31.16b, v19.16b
	b	LSYM(s512hw_loop)

LSYM(s512hw_done):
	stp	q0, q1, [x0]
	stp	q2, q3, [x0, #32]

LSYM(s512hw_ret):
	ret
FUNC_END SYM(hw_sha512_blocks_arm64_sha512_asm)

/* One SHA-512 round using fused ARM64 barrel-shifter rotations.
 * Scratch: x15, x16, x17, x19, x20. K ptr: x21. W base: sp. */
.macro SHA512_A64_ROUND a, b, c, d, e, f, g, h, idx
	ldr	x15, [sp, #(\idx * 8)]		/* w = W[i] */
	ldr	x16, [x21, #(\idx * 8)]		/* k = K[i] */
	add	\h, \h, x15			/* h += w */
	add	\h, \h, x16			/* h += k */

	/* Sigma1(e) = ror(e,14) ^ ror(e,18) ^ ror(e,41) */
	ror	x15, \e, #14
	eor	x15, x15, \e, ror #18
	eor	x15, x15, \e, ror #41
	add	\h, \h, x15

	/* Ch(e, f, g) = ((f ^ g) & e) ^ g */
	eor	x16, \f, \g
	and	x16, x16, \e
	eor	x16, x16, \g
	add	\h, \h, x16			/* h = T1 */

	add	\d, \d, \h			/* e_new = d + T1 */

	/* Sigma0(a) = ror(a,28) ^ ror(a,34) ^ ror(a,39) */
	ror	x15, \a, #28
	eor	x15, x15, \a, ror #34
	eor	x15, x15, \a, ror #39
	add	\h, \h, x15

	/* Maj(a, b, c) = ((a | b) & c) | (a & b) */
	orr	x16, \a, \b
	and	x17, \a, \b
	and	x16, x16, \c
	orr	x16, x16, x17
	add	\h, \h, x16			/* a_new = T1 + Sigma0 + Maj */
.endm

/* Compute W[i] for i in [16..79] using W[i-16], W[i-15], W[i-7], W[i-2]. */
.macro SHA512_A64_SCHED_LOOP
	mov	x14, #16
LSYM(s512_sched):
	sub	x15, x14, #16
	ldr	x16, [sp, x15, lsl #3]		/* W[i-16] */
	sub	x15, x14, #15
	ldr	x17, [sp, x15, lsl #3]		/* W[i-15] */
	ror	x19, x17, #1
	eor	x19, x19, x17, ror #8
	eor	x19, x19, x17, lsr #7		/* s0 */
	add	x16, x16, x19

	sub	x15, x14, #7
	ldr	x17, [sp, x15, lsl #3]		/* W[i-7] */
	add	x16, x16, x17

	sub	x15, x14, #2
	ldr	x17, [sp, x15, lsl #3]		/* W[i-2] */
	ror	x19, x17, #19
	eor	x19, x19, x17, ror #61
	eor	x19, x19, x17, lsr #6		/* s1 */
	add	x16, x16, x19

	str	x16, [sp, x14, lsl #3]		/* W[i] */
	add	x14, x14, #1
	cmp	x14, #80
	b.lo	LSYM(s512_sched)
.endm

FUNC_START SYM(hw_sha512_blocks_arm64_asm), 4
	cbz	x2, LSYM(s512_ret)

	/* Save callee-saved regs (never touch x18) */
	stp	x19, x20, [sp, #-64]!
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	sub	sp, sp, #640			/* W[80] (16-byte aligned) */

	mov	x22, x0				/* h ptr */
	mov	x23, x1				/* data ptr */
	mov	x24, x2				/* blocks */
	LOAD_ADDR x21, LSYM(sha512_k)

	ldp	x3, x4, [x22, #0]		/* h[0], h[1] */
	ldp	x5, x6, [x22, #16]		/* h[2], h[3] */
	ldp	x7, x8, [x22, #32]		/* h[4], h[5] */
	ldp	x9, x10, [x22, #48]		/* h[6], h[7] */

	.p2align 4
LSYM(s512_loop):
	/* Load 128-byte block & big-endian swap 16 x uint64_t into W[0..15] */
	ldp	q0, q1, [x23, #0]
	ldp	q2, q3, [x23, #32]
	ldp	q4, q5, [x23, #64]
	ldp	q6, q7, [x23, #96]
	add	x23, x23, #128
	rev64	v0.16b, v0.16b
	rev64	v1.16b, v1.16b
	rev64	v2.16b, v2.16b
	rev64	v3.16b, v3.16b
	rev64	v4.16b, v4.16b
	rev64	v5.16b, v5.16b
	rev64	v6.16b, v6.16b
	rev64	v7.16b, v7.16b
	stp	q0, q1, [sp, #0]
	stp	q2, q3, [sp, #32]
	stp	q4, q5, [sp, #64]
	stp	q6, q7, [sp, #96]

	SHA512_A64_SCHED_LOOP

	/* Working state in x25=a, x26=b, x11=c, x12=d, x13=e, x14=f, x20=g, x0=h */
	mov	x25, x3
	mov	x26, x4
	mov	x11, x5
	mov	x12, x6
	mov	x13, x7
	mov	x14, x8
	mov	x20, x9
	mov	x0,  x10

	/* 80 rounds (10 groups of 8, zero state copies) */
	.irp rbase, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72
	SHA512_A64_ROUND x25, x26, x11, x12, x13, x14, x20, x0,  (\rbase + 0)
	SHA512_A64_ROUND x0,  x25, x26, x11, x12, x13, x14, x20, (\rbase + 1)
	SHA512_A64_ROUND x20, x0,  x25, x26, x11, x12, x13, x14, (\rbase + 2)
	SHA512_A64_ROUND x14, x20, x0,  x25, x26, x11, x12, x13, (\rbase + 3)
	SHA512_A64_ROUND x13, x14, x20, x0,  x25, x26, x11, x12, (\rbase + 4)
	SHA512_A64_ROUND x12, x13, x14, x20, x0,  x25, x26, x11, (\rbase + 5)
	SHA512_A64_ROUND x11, x12, x13, x14, x20, x0,  x25, x26, (\rbase + 6)
	SHA512_A64_ROUND x26, x11, x12, x13, x14, x20, x0,  x25, (\rbase + 7)
	.endr

	add	x3,  x3,  x25
	add	x4,  x4,  x26
	add	x5,  x5,  x11
	add	x6,  x6,  x12
	add	x7,  x7,  x13
	add	x8,  x8,  x14
	add	x9,  x9,  x20
	add	x10, x10, x0

	subs	x24, x24, #1
	b.ne	LSYM(s512_loop)

	stp	x3, x4, [x22, #0]
	stp	x5, x6, [x22, #16]
	stp	x7, x8, [x22, #32]
	stp	x9, x10, [x22, #48]

	add	sp, sp, #640
	ldp	x25, x26, [sp, #48]
	ldp	x23, x24, [sp, #32]
	ldp	x21, x22, [sp, #16]
	ldp	x19, x20, [sp], #64

LSYM(s512_ret):
	ret
FUNC_END SYM(hw_sha512_blocks_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(sha512_k):
	.quad 0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc
	.quad 0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118
	.quad 0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2
	.quad 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694
	.quad 0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65
	.quad 0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5
	.quad 0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4
	.quad 0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70
	.quad 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df
	.quad 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b
	.quad 0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30
	.quad 0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8
	.quad 0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8
	.quad 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3
	.quad 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec
	.quad 0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b
	.quad 0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178
	.quad 0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b
	.quad 0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c
	.quad 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
