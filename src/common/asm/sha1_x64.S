/*
 * src/common/asm/sha1_x64.S - SHA-NI SHA-1 multi-block compression kernel (SysV x86-64).
 *
 * Exports:
 *   void hw_sha1_blocks_shani_asm(uint32_t h[5], const uint8_t *data, size_t blocks);
 *     %rdi = h[5]
 *     %rsi = data pointer
 *     %rdx = number of 64-byte blocks
 *
 * Caller must verify SSSE3 + SSE4.1 + SHA-NI via CPUID before calling.
 * Uses legacy SSE encoding only (no VEX/EVEX state touched).
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text
	.p2align 5
	.globl hw_sha1_blocks_shani_asm
	.type hw_sha1_blocks_shani_asm, @function
hw_sha1_blocks_shani_asm:
	testq	%rdx, %rdx
	jz	.Lsha1_done

	movdqu	0(%rdi), %xmm0		/* [a, b, c, d] */
	pxor	%xmm1, %xmm1
	pinsrd	$3, 16(%rdi), %xmm1	/* [0, 0, 0, e] */
	pshufd	$0x1b, %xmm0, %xmm0	/* [d, c, b, a] */
	movdqa	.Lsha1_bswap(%rip), %xmm7

	.p2align 5
.Lsha1_loop:
	movdqa	%xmm0, %xmm8		/* abcd_save */
	movdqa	%xmm1, %xmm9		/* e0_save */

	movdqu	0(%rsi), %xmm3
	movdqu	16(%rsi), %xmm4
	movdqu	32(%rsi), %xmm5
	movdqu	48(%rsi), %xmm6
	addq	$64, %rsi
	pshufb	%xmm7, %xmm3
	pshufb	%xmm7, %xmm4
	pshufb	%xmm7, %xmm5
	pshufb	%xmm7, %xmm6

	/* Rounds 0..3 */
	paddd	%xmm3, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $0, %xmm1, %xmm0

	/* Rounds 4..7 */
	sha1nexte %xmm4, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $0, %xmm2, %xmm0
	sha1msg1 %xmm4, %xmm3

	/* Rounds 8..11 */
	sha1nexte %xmm5, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $0, %xmm1, %xmm0
	sha1msg1 %xmm5, %xmm4
	pxor	%xmm5, %xmm3

	/* Rounds 12..15 */
	sha1nexte %xmm6, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $0, %xmm2, %xmm0
	sha1msg1 %xmm6, %xmm5
	pxor	%xmm6, %xmm4
	sha1msg2 %xmm6, %xmm3

	/* Rounds 16..19 */
	sha1nexte %xmm3, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $0, %xmm1, %xmm0
	sha1msg1 %xmm3, %xmm6
	pxor	%xmm3, %xmm5
	sha1msg2 %xmm3, %xmm4

	/* Rounds 20..23 */
	sha1nexte %xmm4, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $1, %xmm2, %xmm0
	sha1msg1 %xmm4, %xmm3
	pxor	%xmm4, %xmm6
	sha1msg2 %xmm4, %xmm5

	/* Rounds 24..27 */
	sha1nexte %xmm5, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $1, %xmm1, %xmm0
	sha1msg1 %xmm5, %xmm4
	pxor	%xmm5, %xmm3
	sha1msg2 %xmm5, %xmm6

	/* Rounds 28..31 */
	sha1nexte %xmm6, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $1, %xmm2, %xmm0
	sha1msg1 %xmm6, %xmm5
	pxor	%xmm6, %xmm4
	sha1msg2 %xmm6, %xmm3

	/* Rounds 32..35 */
	sha1nexte %xmm3, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $1, %xmm1, %xmm0
	sha1msg1 %xmm3, %xmm6
	pxor	%xmm3, %xmm5
	sha1msg2 %xmm3, %xmm4

	/* Rounds 36..39 */
	sha1nexte %xmm4, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $1, %xmm2, %xmm0
	sha1msg1 %xmm4, %xmm3
	pxor	%xmm4, %xmm6
	sha1msg2 %xmm4, %xmm5

	/* Rounds 40..43 */
	sha1nexte %xmm5, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $2, %xmm1, %xmm0
	sha1msg1 %xmm5, %xmm4
	pxor	%xmm5, %xmm3
	sha1msg2 %xmm5, %xmm6

	/* Rounds 44..47 */
	sha1nexte %xmm6, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $2, %xmm2, %xmm0
	sha1msg1 %xmm6, %xmm5
	pxor	%xmm6, %xmm4
	sha1msg2 %xmm6, %xmm3

	/* Rounds 48..51 */
	sha1nexte %xmm3, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $2, %xmm1, %xmm0
	sha1msg1 %xmm3, %xmm6
	pxor	%xmm3, %xmm5
	sha1msg2 %xmm3, %xmm4

	/* Rounds 52..55 */
	sha1nexte %xmm4, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $2, %xmm2, %xmm0
	sha1msg1 %xmm4, %xmm3
	pxor	%xmm4, %xmm6
	sha1msg2 %xmm4, %xmm5

	/* Rounds 56..59 */
	sha1nexte %xmm5, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $2, %xmm1, %xmm0
	sha1msg1 %xmm5, %xmm4
	pxor	%xmm5, %xmm3
	sha1msg2 %xmm5, %xmm6

	/* Rounds 60..63 */
	sha1nexte %xmm6, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $3, %xmm2, %xmm0
	sha1msg1 %xmm6, %xmm5
	pxor	%xmm6, %xmm4
	sha1msg2 %xmm6, %xmm3

	/* Rounds 64..67 */
	sha1nexte %xmm3, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $3, %xmm1, %xmm0
	sha1msg1 %xmm3, %xmm6
	pxor	%xmm3, %xmm5
	sha1msg2 %xmm3, %xmm4

	/* Rounds 68..71 */
	sha1nexte %xmm4, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $3, %xmm2, %xmm0
	pxor	%xmm4, %xmm6
	sha1msg2 %xmm4, %xmm5

	/* Rounds 72..75 */
	sha1nexte %xmm5, %xmm1
	movdqa	%xmm0, %xmm2
	sha1rnds4 $3, %xmm1, %xmm0
	sha1msg2 %xmm5, %xmm6

	/* Rounds 76..79 */
	sha1nexte %xmm6, %xmm2
	movdqa	%xmm0, %xmm1
	sha1rnds4 $3, %xmm2, %xmm0

	sha1nexte %xmm9, %xmm1
	paddd	%xmm8, %xmm0
	decq	%rdx
	jnz	.Lsha1_loop

	pshufd	$0x1b, %xmm0, %xmm0
	movdqu	%xmm0, 0(%rdi)
	pextrd	$3, %xmm1, 16(%rdi)

.Lsha1_done:
	ret
	.size hw_sha1_blocks_shani_asm, .-hw_sha1_blocks_shani_asm

	.section .rodata
	.p2align 4
.Lsha1_bswap:
	.byte 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */

#if defined(__ELF__)
	.section .note.GNU-stack,"",@progbits
#endif
