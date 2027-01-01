/*
 * src/common/asm/sha1_arm64.S - ARMv8 Crypto (SHA1) SHA-1 multi-block compression kernel.
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: sha1c, sha1p, sha1m, sha1h, sha1su0, sha1su1.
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

.macro SHA1_STEP op, kv, mA, mB, mC, mD, do_sched
	add	v16.4s, \mA\().4s, \kv\().4s
	sha1h	s17, s2
	\op	q2, s3, v16.4s
	fmov	s3, s17
.if \do_sched
	sha1su0	\mA\().4s, \mB\().4s, \mC\().4s
	sha1su1	\mA\().4s, \mD\().4s
.endif
.endm

FUNC_START SYM(hw_sha1_blocks_arm64_asm), 4
	cbz	x2, LSYM(sha1_done)

	ldr	q0, [x0]		/* h[0..3] */
	ldr	s1, [x0, #16]		/* h[4] */
	LOAD_ADDR x3, LSYM(sha1_k)
	ldp	q20, q21, [x3, #0]	/* k0, k1 */
	ldp	q22, q23, [x3, #32]	/* k2, k3 */

	.p2align 4
LSYM(sha1_loop):
	mov	v2.16b, v0.16b		/* abcd = h[0..3] */
	fmov	s3, s1			/* e = h[4] */

	ldp	q4, q5, [x1]
	ldp	q6, q7, [x1, #32]
	add	x1, x1, #64
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b

	/* Rounds 0..19 */
	SHA1_STEP sha1c, v20, v4, v5, v6, v7, 1
	SHA1_STEP sha1c, v20, v5, v6, v7, v4, 1
	SHA1_STEP sha1c, v20, v6, v7, v4, v5, 1
	SHA1_STEP sha1c, v20, v7, v4, v5, v6, 1
	SHA1_STEP sha1c, v20, v4, v5, v6, v7, 1

	/* Rounds 20..39 */
	SHA1_STEP sha1p, v21, v5, v6, v7, v4, 1
	SHA1_STEP sha1p, v21, v6, v7, v4, v5, 1
	SHA1_STEP sha1p, v21, v7, v4, v5, v6, 1
	SHA1_STEP sha1p, v21, v4, v5, v6, v7, 1
	SHA1_STEP sha1p, v21, v5, v6, v7, v4, 1

	/* Rounds 40..59 */
	SHA1_STEP sha1m, v22, v6, v7, v4, v5, 1
	SHA1_STEP sha1m, v22, v7, v4, v5, v6, 1
	SHA1_STEP sha1m, v22, v4, v5, v6, v7, 1
	SHA1_STEP sha1m, v22, v5, v6, v7, v4, 1
	SHA1_STEP sha1m, v22, v6, v7, v4, v5, 1

	/* Rounds 60..79 */
	SHA1_STEP sha1p, v23, v7, v4, v5, v6, 1
	SHA1_STEP sha1p, v23, v4, v5, v6, v7, 0
	SHA1_STEP sha1p, v23, v5, v6, v7, v4, 0
	SHA1_STEP sha1p, v23, v6, v7, v4, v5, 0
	SHA1_STEP sha1p, v23, v7, v4, v5, v6, 0

	add	v0.4s, v0.4s, v2.4s
	fmov	w4, s1
	fmov	w5, s3
	add	w4, w4, w5
	fmov	s1, w4

	subs	x2, x2, #1
	b.ne	LSYM(sha1_loop)

	str	q0, [x0]
	str	s1, [x0, #16]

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
