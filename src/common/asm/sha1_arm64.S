/*
 * src/common/asm/sha1_arm64.S - ARMv8 Crypto (SHA1) SHA-1 multi-block compression kernel.
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: sha1c, sha1p, sha1m, sha1h, sha1su0, sha1su1.
 *
 * Optimizations:
 *   - Ping-pongs `e` between s3 and s17 (eliminates 20 redundant fmov/block on critical path).
 *   - Pipelines `m[i+1] + k[i+1]` into v16/v18 ahead of sha1c/sha1p/sha1m.
 *   - Keeps h[4] in GPR w4 across the loop; pipelines next-block ldp+rev32 into dead message
 *     registers during rounds 64..79 when blocks > 1 (never reads past end of buffer).
 *
 * C declaration:
 *   void hw_sha1_blocks_arm64_asm(uint32_t h[5], const uint8_t *data, size_t blocks);
 *     x0 = h[5]
 *     x1 = data pointer
 *     x2 = number of 64-byte blocks
 *
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

/*
 * Execute 4 rounds using pre-computed wk_cur, while computing wk_nxt = mN + kv_nxt
 * and rotating e from e_in to e_out without fmov.
 */
.macro SHA1_STEP_P op, e_in, e_out, wk_cur, wk_nxt, mN, kv_nxt, mA, mB, mC, mD, do_sched, do_add
	sha1h	\e_out, s2
.if \do_add
	add	\wk_nxt\().4s, \mN\().4s, \kv_nxt\().4s
.endif
	\op	q2, \e_in, \wk_cur\().4s
.if \do_sched
	sha1su0	\mA\().4s, \mB\().4s, \mC\().4s
	sha1su1	\mA\().4s, \mD\().4s
.endif
.endm

FUNC_START SYM(hw_sha1_blocks_arm64_asm), 4
	cbz	x2, LSYM(sha1_done)

	ldr	q0, [x0]		/* h[0..3] */
	ldr	w4, [x0, #16]		/* h[4] */
	LOAD_ADDR x3, LSYM(sha1_k)
	ldp	q20, q21, [x3, #0]	/* k0, k1 */
	ldp	q22, q23, [x3, #32]	/* k2, k3 */

	ldp	q4, q5, [x1]
	ldp	q6, q7, [x1, #32]
	add	x1, x1, #64
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b

	.p2align 4
LSYM(sha1_loop):
	mov	v2.16b, v0.16b		/* abcd = h[0..3] */
	fmov	s3, w4			/* e = h[4] */
	add	v16.4s, v4.4s, v20.4s	/* pre-add step 0 */

	/* Rounds 0..19 */
	SHA1_STEP_P sha1c, s3,  s17, v16, v18, v5, v20, v4, v5, v6, v7, 1, 1
	SHA1_STEP_P sha1c, s17, s3,  v18, v16, v6, v20, v5, v6, v7, v4, 1, 1
	SHA1_STEP_P sha1c, s3,  s17, v16, v18, v7, v20, v6, v7, v4, v5, 1, 1
	SHA1_STEP_P sha1c, s17, s3,  v18, v16, v4, v20, v7, v4, v5, v6, 1, 1
	SHA1_STEP_P sha1c, s3,  s17, v16, v18, v5, v21, v4, v5, v6, v7, 1, 1

	/* Rounds 20..39 */
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v6, v21, v5, v6, v7, v4, 1, 1
	SHA1_STEP_P sha1p, s3,  s17, v16, v18, v7, v21, v6, v7, v4, v5, 1, 1
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v4, v21, v7, v4, v5, v6, 1, 1
	SHA1_STEP_P sha1p, s3,  s17, v16, v18, v5, v21, v4, v5, v6, v7, 1, 1
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v6, v22, v5, v6, v7, v4, 1, 1

	/* Rounds 40..59 */
	SHA1_STEP_P sha1m, s3,  s17, v16, v18, v7, v22, v6, v7, v4, v5, 1, 1
	SHA1_STEP_P sha1m, s17, s3,  v18, v16, v4, v22, v7, v4, v5, v6, 1, 1
	SHA1_STEP_P sha1m, s3,  s17, v16, v18, v5, v22, v4, v5, v6, v7, 1, 1
	SHA1_STEP_P sha1m, s17, s3,  v18, v16, v6, v22, v5, v6, v7, v4, 1, 1
	SHA1_STEP_P sha1m, s3,  s17, v16, v18, v7, v23, v6, v7, v4, v5, 1, 1

	/* Rounds 60..63 */
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v4, v23, v7, v4, v5, v6, 1, 1

	subs	x2, x2, #1
	b.eq	LSYM(sha1_last_tail)

	/* Rounds 64..79 with overlapped next-block loads into dead v4..v7 */
	sha1h	s17, s2
	ldr	q4, [x1, #0]
	add	v18.4s, v5.4s, v23.4s
	sha1p	q2, s3, v16.4s
	rev32	v4.16b, v4.16b

	sha1h	s3, s2
	ldr	q5, [x1, #16]
	add	v16.4s, v6.4s, v23.4s
	sha1p	q2, s17, v18.4s
	rev32	v5.16b, v5.16b

	sha1h	s17, s2
	ldr	q6, [x1, #32]
	add	v18.4s, v7.4s, v23.4s
	sha1p	q2, s3, v16.4s
	rev32	v6.16b, v6.16b

	sha1h	s3, s2
	ldr	q7, [x1, #48]
	add	x1, x1, #64
	sha1p	q2, s17, v18.4s
	rev32	v7.16b, v7.16b

	add	v0.4s, v0.4s, v2.4s
	fmov	w5, s3
	add	w4, w4, w5
	b	LSYM(sha1_loop)

LSYM(sha1_last_tail):
	SHA1_STEP_P sha1p, s3,  s17, v16, v18, v5, v23, v4, v5, v6, v7, 0, 1
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v6, v23, v5, v6, v7, v4, 0, 1
	SHA1_STEP_P sha1p, s3,  s17, v16, v18, v7, v23, v6, v7, v4, v5, 0, 1
	SHA1_STEP_P sha1p, s17, s3,  v18, v16, v7, v23, v7, v4, v5, v6, 0, 0

	add	v0.4s, v0.4s, v2.4s
	fmov	w5, s3
	add	w4, w4, w5

	str	q0, [x0]
	str	w4, [x0, #16]

LSYM(sha1_done):
	ret
FUNC_END SYM(hw_sha1_blocks_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(sha1_k):
	.word 0x5A827999, 0x5A827999, 0x5A827999, 0x5A827999
	.word 0x6ED9EBA1, 0x6ED9EBA1, 0x6ED9EBA1, 0x6ED9EBA1
	.word 0x8F1BBCDC, 0x8F1BBCDC, 0x8F1BBCDC, 0x8F1BBCDC
	.word 0xCA62C1D6, 0xCA62C1D6, 0xCA62C1D6, 0xCA62C1D6

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
