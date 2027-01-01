/*
 * src/common/asm/sha256_arm64.S - ARMv8 Crypto (SHA2) SHA-256 multi-block compression kernel.
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: sha256h, sha256h2, sha256su0, sha256su1.
 *
 * C declaration:
 *   void hw_sha256_blocks_arm64_asm(uint32_t h[8], const uint8_t *data, size_t blocks);
 *     x0 = h[8] (also start of hw_sha256_ctx)
 *     x1 = data pointer
 *     x2 = number of 64-byte blocks
 *
 * Runtime feature detection:
 *   Linux:  getauxval(AT_HWCAP) & HWCAP_SHA2
 *   macOS:  sysctlbyname("hw.optional.arm.FEAT_SHA256", &v, &n, NULL, 0) (v == 1)
 *
 * Only caller-saved registers are used (v0..v7, v16..v21); no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

/* Perform 4 SHA-256 rounds using message vector m and round-constant vector k.
 * Optionally updates m using (m_next, m_plus2, m_plus3) via sha256su0/sha256su1. */
.macro SHA256_STEP4 m, k, m1, m2, m3, do_sched
	add	v16.4s, \m\().4s, \k\().4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
.if \do_sched
	sha256su0 \m\().4s, \m1\().4s
	sha256su1 \m\().4s, \m2\().4s, \m3\().4s
.endif
.endm

/* --------------------------------------------------------------------------
 * void hw_sha256_blocks_arm64_asm(uint32_t h[8], const uint8_t *data, size_t blocks)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_sha256_blocks_arm64_asm), 4
	cbz	x2, LSYM(sha_done)

	ldp	q0, q1, [x0]		/* v0 = state0 (h[0..3]), v1 = state1 (h[4..7]) */
	LOAD_ADDR x3, LSYM(sha256_k)

	.p2align 4
LSYM(sha_block_loop):
	mov	v2.16b, v0.16b		/* abcd = state0 */
	mov	v3.16b, v1.16b		/* efgh = state1 */

	ldp	q4, q5, [x1]		/* m0, m1 */
	ldp	q6, q7, [x1, #32]	/* m2, m3 */
	add	x1, x1, #64
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b

	/* Rounds 0..15 */
	ldp	q18, q19, [x3, #0]
	ldp	q20, q21, [x3, #32]
	SHA256_STEP4 v4, v18, v5, v6, v7, 1
	SHA256_STEP4 v5, v19, v6, v7, v4, 1
	SHA256_STEP4 v6, v20, v7, v4, v5, 1
	SHA256_STEP4 v7, v21, v4, v5, v6, 1

	/* Rounds 16..31 */
	ldp	q18, q19, [x3, #64]
	ldp	q20, q21, [x3, #96]
	SHA256_STEP4 v4, v18, v5, v6, v7, 1
	SHA256_STEP4 v5, v19, v6, v7, v4, 1
	SHA256_STEP4 v6, v20, v7, v4, v5, 1
	SHA256_STEP4 v7, v21, v4, v5, v6, 1

	/* Rounds 32..47 */
	ldp	q18, q19, [x3, #128]
	ldp	q20, q21, [x3, #160]
	SHA256_STEP4 v4, v18, v5, v6, v7, 1
	SHA256_STEP4 v5, v19, v6, v7, v4, 1
	SHA256_STEP4 v6, v20, v7, v4, v5, 1
	SHA256_STEP4 v7, v21, v4, v5, v6, 1

	/* Rounds 48..63 (no message schedule update needed) */
	ldp	q18, q19, [x3, #192]
	ldp	q20, q21, [x3, #224]
	SHA256_STEP4 v4, v18, v5, v6, v7, 0
	SHA256_STEP4 v5, v19, v6, v7, v4, 0
	SHA256_STEP4 v6, v20, v7, v4, v5, 0
	SHA256_STEP4 v7, v21, v4, v5, v6, 0

	add	v0.4s, v0.4s, v2.4s
	add	v1.4s, v1.4s, v3.4s

	subs	x2, x2, #1
	b.ne	LSYM(sha_block_loop)

	stp	q0, q1, [x0]

LSYM(sha_done):
	ret
FUNC_END SYM(hw_sha256_blocks_arm64_asm)

RODATA_SECTION
	.p2align 4
LSYM(sha256_k):
	.word 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5
	.word 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
	.word 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3
	.word 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
	.word 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc
	.word 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
	.word 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7
	.word 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
	.word 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13
	.word 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
	.word 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3
	.word 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
	.word 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5
	.word 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
	.word 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208
	.word 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
