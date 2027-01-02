/*
 * src/common/asm/sha256_arm64.S - ARMv8 Crypto (SHA2) pipelined SHA-256 multi-block kernel.
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses ARMv8-A Cryptography Extension instructions: sha256h, sha256h2, sha256su0, sha256su1.
 * Pipelines message schedule updates (sha256su0/sha256su1) ahead of the sha256h/sha256h2
 * chain and avoids preloading unused K constants on 1-block calls.
 *
 * C declaration:
 *   void hw_sha256_blocks_arm64_asm(uint32_t h[8], const uint8_t *data, size_t blocks);
 *     x0 = h[8] (also start of hw_sha256_ctx)
 *     x1 = data pointer
 *     x2 = number of 64-byte blocks
 *
 * Only caller-saved registers are used (v0..v7, v16..v31); no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a+crypto

/* --------------------------------------------------------------------------
 * void hw_sha256_blocks_arm64_asm(uint32_t h[8], const uint8_t *data, size_t blocks)
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_sha256_blocks_arm64_asm), 4
	cbz	x2, LSYM(sha_done)

	ldp	q0, q1, [x0]		/* v0 = state0 (h[0..3]), v1 = state1 (h[4..7]) */
	LOAD_ADDR x3, LSYM(sha256_k)
	ldp	q18, q19, [x3, #0]
	ldp	q20, q21, [x3, #32]
	ldp	q4, q5, [x1, #0]
	ldp	q6, q7, [x1, #32]
	add	x1, x1, #64
	subs	x2, x2, #1
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b
	b.eq	LSYM(sha_single_block)

	/* Multi-block fast path: save q8..q10 once to pin all 64 K constants
	 * (K[0..55] in v18..v31, K[56..63] in v8..v9) and double-buffer w+K in v16/v10. */
	stp	q8, q9, [sp, #-48]!
	str	q10, [sp, #32]
	ldp	q22, q23, [x3, #64]
	ldp	q24, q25, [x3, #96]
	ldp	q26, q27, [x3, #128]
	ldp	q28, q29, [x3, #160]
	ldp	q30, q31, [x3, #192]
	ldp	q8, q9, [x3, #224]

	.p2align 4
LSYM(sha_block_loop):
	mov	v2.16b, v0.16b
	mov	v3.16b, v1.16b
	add	v16.4s, v4.4s, v18.4s

	/* Rounds 0..15 with lookahead w+K (alternating v16/v10) */
	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v19.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su0 v4.4s, v5.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v20.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v21.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v22.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	/* Rounds 16..31 */
	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v23.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v24.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v25.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v26.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	/* Rounds 32..47 */
	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v27.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v28.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v29.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v30.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	/* Rounds 48..63 — zero K reloads (K[56..63] pinned in v8..v9); load next block early */
	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v31.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s

	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v8.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	ldp	q4, q5, [x1, #0]
	rev32	v4.16b, v4.16b
	rev32	v5.16b, v5.16b

	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v9.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	ldp	q6, q7, [x1, #32]
	add	x1, x1, #64
	rev32	v6.16b, v6.16b
	rev32	v7.16b, v7.16b

	mov	v17.16b, v2.16b
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s

	add	v0.4s, v0.4s, v2.4s
	add	v1.4s, v1.4s, v3.4s

	subs	x2, x2, #1
	b.ne	LSYM(sha_block_loop)

	/* Last block (all 64 K constants already pinned in v18..v31, v8..v9) */
	mov	v2.16b, v0.16b
	mov	v3.16b, v1.16b
	add	v16.4s, v4.4s, v18.4s
	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v19.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v20.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v21.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v22.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v23.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v24.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v25.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v26.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v27.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v28.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v29.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v4.4s, v30.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s

	mov	v17.16b, v2.16b
	add	v10.4s, v5.4s, v31.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	mov	v17.16b, v2.16b
	add	v16.4s, v6.4s, v8.4s
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s
	mov	v17.16b, v2.16b
	add	v10.4s, v7.4s, v9.4s
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v10.4s
	sha256h2 q3, q17, v10.4s

	add	v0.4s, v0.4s, v2.4s
	add	v1.4s, v1.4s, v3.4s
	stp	q0, q1, [x0]
	ldr	q10, [sp, #32]
	ldp	q8, q9, [sp], #48
	ret

LSYM(sha_single_block):
	ldp	q22, q23, [x3, #64]
	ldp	q24, q25, [x3, #96]
	ldp	q26, q27, [x3, #128]
	ldp	q28, q29, [x3, #160]
	ldp	q30, q31, [x3, #192]
	mov	v2.16b, v0.16b
	mov	v3.16b, v1.16b

LSYM(sha_last_body):
	/* Rounds 0..15 */
	add	v16.4s, v4.4s, v18.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v5.4s, v19.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v6.4s, v20.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v7.4s, v21.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s

	/* Rounds 16..31 */
	add	v16.4s, v4.4s, v22.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v5.4s, v23.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v6.4s, v24.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v7.4s, v25.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s

	/* Rounds 32..47 */
	add	v16.4s, v4.4s, v26.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v5.4s, v27.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	sha256su0 v4.4s, v5.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v6.4s, v28.4s
	sha256su1 v4.4s, v6.4s, v7.4s
	sha256su0 v5.4s, v6.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v7.4s, v29.4s
	sha256su1 v5.4s, v7.4s, v4.4s
	sha256su0 v6.4s, v7.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s

	/* Rounds 48..63 */
	add	v16.4s, v4.4s, v30.4s
	sha256su1 v6.4s, v4.4s, v5.4s
	sha256su0 v7.4s, v4.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v5.4s, v31.4s
	sha256su1 v7.4s, v5.4s, v6.4s
	ldp	q30, q31, [x3, #224]
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v6.4s, v30.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s
	add	v16.4s, v7.4s, v31.4s
	mov	v17.16b, v2.16b
	sha256h	q2, q3, v16.4s
	sha256h2 q3, q17, v16.4s

	add	v0.4s, v0.4s, v2.4s
	add	v1.4s, v1.4s, v3.4s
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
