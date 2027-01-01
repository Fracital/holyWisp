/*
 * src/common/asm/sha256_shani_x64.S - compact SHA-NI SHA-256 multi-block compression kernel.
 *
 * SysV x86-64 ABI:
 *   void hw_sha256_blocks_shani_asm(uint32_t h[8], const uint8_t *data, size_t blocks);
 *     %rdi = h[8] (also start of hw_sha256_ctx)
 *     %rsi = data pointer
 *     %rdx = number of 64-byte blocks
 *
 * Caller must verify SSE4.1 + SHA-NI via CPUID before calling.
 * Uses legacy SSE encoding only (no VEX/EVEX state touched).
 */
#if defined(__x86_64__) && defined(__ELF__)

.text
.p2align 4
.globl hw_sha256_blocks_shani_asm
.type hw_sha256_blocks_shani_asm, @function
hw_sha256_blocks_shani_asm:
	testq	%rdx, %rdx
	jz	.Lsha_done

	movdqu	0(%rdi), %xmm7		/* [a, b, c, d] */
	movdqu	16(%rdi), %xmm2		/* [e, f, g, h] */
	pshufd	$0xb1, %xmm7, %xmm7	/* [b, a, d, c] */
	pshufd	$0x1b, %xmm2, %xmm2	/* [h, g, f, e] */
	movdqa	%xmm7, %xmm1
	palignr	$8, %xmm2, %xmm1	/* state0 = [f, e, b, a] */
	pblendw	$0xf0, %xmm7, %xmm2	/* state1 = [h, g, d, c] */

	movdqa	.Lsha_bswap(%rip), %xmm8
	leaq	.Lsha_k(%rip), %rax

.p2align 4
.Lsha_loop:
	movdqa	%xmm1, %xmm9		/* abef_save */
	movdqa	%xmm2, %xmm10		/* cdgh_save */

	movdqu	0(%rsi), %xmm3		/* msg0 */
	movdqu	16(%rsi), %xmm4		/* msg1 */
	movdqu	32(%rsi), %xmm5		/* msg2 */
	movdqu	48(%rsi), %xmm6		/* msg3 */
	addq	$64, %rsi
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6

	/* Rounds 0..3 */
	movdqa	%xmm3, %xmm0
	paddd	0(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 4..7 */
	movdqa	%xmm4, %xmm0
	paddd	16(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 8..11 */
	movdqa	%xmm5, %xmm0
	paddd	32(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 12..15 */
	movdqa	%xmm6, %xmm0
	paddd	48(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 16..63: 3x unrolled 16-round blocks (skips dead msg1/msg2 in rounds 52..63) */
	.irp rbase, 64, 128
	/* r + 0..3 (msg0) */
	movdqa	%xmm3, %xmm0
	paddd	(\rbase+0)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* r + 4..7 (msg1) */
	movdqa	%xmm4, %xmm0
	paddd	(\rbase+16)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* r + 8..11 (msg2) */
	movdqa	%xmm5, %xmm0
	paddd	(\rbase+32)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* r + 12..15 (msg3) */
	movdqa	%xmm6, %xmm0
	paddd	(\rbase+48)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1
	.endr

	/* Rounds 48..63: final 16 rounds (only compute schedule still needed for 52..63) */
	movdqa	%xmm3, %xmm0
	paddd	192(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	208(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	224(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	240(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	paddd	%xmm9, %xmm1
	paddd	%xmm10, %xmm2
	decq	%rdx
	jnz	.Lsha_loop

	pshufd	$0x1b, %xmm1, %xmm7	/* [a, b, e, f] */
	pshufd	$0xb1, %xmm2, %xmm2	/* [g, h, c, d] */
	movdqa	%xmm7, %xmm1
	pblendw	$0xf0, %xmm2, %xmm1	/* [a, b, c, d] */
	palignr	$8, %xmm7, %xmm2	/* [e, f, g, h] */
	movdqu	%xmm1, 0(%rdi)
	movdqu	%xmm2, 16(%rdi)

.Lsha_done:
	ret
.size hw_sha256_blocks_shani_asm, .-hw_sha256_blocks_shani_asm

.section .rodata
.p2align 4
.Lsha_bswap:
	.byte 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12

.p2align 6
.Lsha_k:
	.long 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5
	.long 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
	.long 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3
	.long 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
	.long 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc
	.long 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
	.long 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7
	.long 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
	.long 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13
	.long 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
	.long 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3
	.long 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
	.long 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5
	.long 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
	.long 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208
	.long 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
