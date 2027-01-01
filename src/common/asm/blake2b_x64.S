/*
 * src/common/asm/blake2b_x64.S - AVX-512VL and AVX2 BLAKE2b multi-block compression kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_blake2b_blocks_avx512_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *   void hw_blake2b_blocks_avx2_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *
 * Contract:
 *   - If last == 0: for each block in [0..blocks), adds 128 to t[0..1] (128-bit) and compresses with f0 = 0.
 *   - If last != 0: compresses `blocks` (caller passes 1) using t[0..1] as-is with f0 = ~0ULL.
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* ==========================================================================
 * AVX-512VL kernel: pure 256-bit YMM AVX-512VL native vprorq + scalar-pair
 * gather overlapped ahead of G (zero 512-bit ZMM transitions, zero vpermi2q
 * double-pump latency on Zen 4).
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */

.macro B2B_256_GATHER reg, tmp, i0, i1, i2, i3
	vmovq		(\i0 * 8)(%rdx), %xmm14
	vpinsrq		$1, (\i1 * 8)(%rdx), %xmm14, %xmm14
	vmovq		(\i2 * 8)(%rdx), \tmp
	vpinsrq		$1, (\i3 * 8)(%rdx), \tmp, \tmp
	vinserti128	$1, \tmp, %ymm14, \reg
.endm

.macro B2B_512_G_OVERLAP mx, my, n0, n1, n2, n3, n4, n5, n6, n7
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\mx, %ymm0, %ymm0
	vmovq		(\n0 * 8)(%rdx), %xmm14
	vpxorq		%ymm0, %ymm3, %ymm3
	vpinsrq		$1, (\n2 * 8)(%rdx), %xmm14, %xmm14
	vprorq		$32, %ymm3, %ymm3
	vmovq		(\n4 * 8)(%rdx), %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2
	vpinsrq		$1, (\n6 * 8)(%rdx), %xmm15, %xmm15
	vpxorq		%ymm2, %ymm1, %ymm1
	vinserti128	$1, %xmm15, %ymm14, \mx
	vprorq		$24, %ymm1, %ymm1
	vmovq		(\n1 * 8)(%rdx), %xmm14
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\my, %ymm0, %ymm0
	vpinsrq		$1, (\n3 * 8)(%rdx), %xmm14, %xmm14
	vpxorq		%ymm0, %ymm3, %ymm3
	vmovq		(\n5 * 8)(%rdx), %xmm15
	vprorq		$16, %ymm3, %ymm3
	vpinsrq		$1, (\n7 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2
	vinserti128	$1, %xmm15, %ymm14, \my
	vpxorq		%ymm2, %ymm1, %ymm1
	vprorq		$63, %ymm1, %ymm1
.endm

.macro B2B_512_G_LAST mx, my
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\mx, %ymm0, %ymm0
	vpxorq		%ymm0, %ymm3, %ymm3
	vprorq		$32, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxorq		%ymm2, %ymm1, %ymm1
	vprorq		$24, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\my, %ymm0, %ymm0
	vpxorq		%ymm0, %ymm3, %ymm3
	vprorq		$16, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxorq		%ymm2, %ymm1, %ymm1
	vprorq		$63, %ymm1, %ymm1
.endm

/* Half-step helper: current (mx,my) in ymm8/ymm9. */
.macro B2B_512_COL_STEP cur_x, cur_y, n0, n1, n2, n3, n4, n5, n6, n7
	B2B_512_G_OVERLAP \cur_x, \cur_y, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
	vpermq		$0x39, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x93, %ymm3, %ymm3
.endm

.macro B2B_512_DIAG_STEP cur_x, cur_y, n0, n1, n2, n3, n4, n5, n6, n7
	B2B_512_G_OVERLAP \cur_x, \cur_y, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
	vpermq		$0x93, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x39, %ymm3, %ymm3
.endm

	.p2align 5
	.globl hw_blake2b_blocks_avx512_asm
	.type hw_blake2b_blocks_avx512_asm, @function
hw_blake2b_blocks_avx512_asm:
	testq	%rcx, %rcx
	jz	.Lb2b_512_done

	vmovdqa64	.Lb2b_iv0(%rip), %ymm4
	vmovdqa64	.Lb2b_iv1(%rip), %ymm5
	vmovdqu64	0(%rdi), %ymm6			/* h[0..3] */
	vmovdqu64	32(%rdi), %ymm7			/* h[4..7] */

	movq		0(%rsi), %r9
	movq		8(%rsi), %r10
	xorl		%r11d, %r11d
	testl		%r8d, %r8d
	jz		.Lb2b_512_loop
	decq		%r11

	.p2align 5
.Lb2b_512_loop:
	testl		%r8d, %r8d
	jnz		.Lb2b_512_t_ready
	addq		$128, %r9
	adcq		$0, %r10
.Lb2b_512_t_ready:
	vmovdqa64	%ymm6, %ymm0
	vmovdqa64	%ymm7, %ymm1
	vmovdqa64	%ymm4, %ymm2
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti64x2	$1, %xmm13, %ymm12, %ymm12
	vpxorq		%ymm12, %ymm5, %ymm3

	/* Preload round 0 col: 0,1,2,3,4,5,6,7 */
	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7

	/* Each step executes current G in ymm8/ymm9 while overwriting ymm8/ymm9 with NEXT half-round */
	/* r0 col -> r0 diag (8..15) */
	B2B_512_COL_STEP  %ymm8, %ymm9,  8,  9, 10, 11, 12, 13, 14, 15
	/* r0 diag -> r1 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 14, 10,  4,  8,  9, 15, 13,  6
	/* r1 col -> r1 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9,  1, 12,  0,  2, 11,  7,  5,  3
	/* r1 diag -> r2 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 11,  8, 12,  0,  5,  2, 15, 13
	/* r2 col -> r2 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9, 10, 14,  3,  6,  7,  1,  9,  4
	/* r2 diag -> r3 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9,  7,  9,  3,  1, 13, 12, 11, 14
	/* r3 col -> r3 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9,  2,  6,  5, 10,  4,  0, 15,  8
	/* r3 diag -> r4 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9,  9,  0,  5,  7,  2,  4, 10, 15
	/* r4 col -> r4 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9, 14,  1, 11, 12,  6,  8,  3, 13
	/* r4 diag -> r5 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9,  2, 12,  6, 10,  0, 11,  8,  3
	/* r5 col -> r5 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9,  4, 13,  7,  5, 15, 14,  1,  9
	/* r5 diag -> r6 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 12,  5,  1, 15, 14, 13,  4, 10
	/* r6 col -> r6 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9,  0,  7,  6,  3,  9,  2,  8, 11
	/* r6 diag -> r7 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 13, 11,  7, 14, 12,  1,  3,  9
	/* r7 col -> r7 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9,  5,  0, 15,  4,  8,  6,  2, 10
	/* r7 diag -> r8 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9,  6, 15, 14,  9, 11,  3,  0,  8
	/* r8 col -> r8 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9, 12,  2, 13,  7,  1,  4, 10,  5
	/* r8 diag -> r9 col */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 10,  2,  8,  4,  7,  6,  1,  5
	/* r9 col -> r9 diag */
	B2B_512_COL_STEP  %ymm8, %ymm9, 15, 11,  9, 14,  3, 12, 13,  0
	/* r9 diag -> r10 col (== r0 col) */
	B2B_512_DIAG_STEP %ymm8, %ymm9,  0,  1,  2,  3,  4,  5,  6,  7
	/* r10 col -> r10 diag (== r0 diag) */
	B2B_512_COL_STEP  %ymm8, %ymm9,  8,  9, 10, 11, 12, 13, 14, 15
	/* r10 diag -> r11 col (== r1 col) */
	B2B_512_DIAG_STEP %ymm8, %ymm9, 14, 10,  4,  8,  9, 15, 13,  6
	/* r11 col -> r11 diag (== r1 diag) */
	B2B_512_COL_STEP  %ymm8, %ymm9,  1, 12,  0,  2, 11,  7,  5,  3
	/* r11 diag (final) */
	B2B_512_G_LAST    %ymm8, %ymm9
	vpermq		$0x93, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x39, %ymm3, %ymm3

	addq		$128, %rdx
	vpxorq		%ymm2, %ymm0, %ymm0
	vpxorq		%ymm0, %ymm6, %ymm6
	vpxorq		%ymm3, %ymm1, %ymm1
	vpxorq		%ymm1, %ymm7, %ymm7

	decq		%rcx
	jnz		.Lb2b_512_loop

	vmovdqu64	%ymm6, 0(%rdi)
	vmovdqu64	%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
.Lb2b_512_done:
	ret
	.size hw_blake2b_blocks_avx512_asm, .-hw_blake2b_blocks_avx512_asm

/* ==========================================================================
 * AVX2 kernel: overlapped scalar-pair gather + vpshufb r24/r16
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */

.macro B2B_256_G_OVERLAP mx, my, n0, n1, n2, n3, n4, n5, n6, n7
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\mx, %ymm0, %ymm0
	vmovq		(\n0 * 8)(%rdx), %xmm14
	vpxor		%ymm0, %ymm3, %ymm3
	vpinsrq		$1, (\n2 * 8)(%rdx), %xmm14, %xmm14
	vpshufd		$0xb1, %ymm3, %ymm3		/* ror 32 */
	vmovq		(\n4 * 8)(%rdx), %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2
	vpinsrq		$1, (\n6 * 8)(%rdx), %xmm15, %xmm15
	vpxor		%ymm2, %ymm1, %ymm1
	vinserti128	$1, %xmm15, %ymm14, \mx
	vpshufb		%ymm10, %ymm1, %ymm1		/* ror 24 */
	vmovq		(\n1 * 8)(%rdx), %xmm14
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\my, %ymm0, %ymm0
	vpinsrq		$1, (\n3 * 8)(%rdx), %xmm14, %xmm14
	vpxor		%ymm0, %ymm3, %ymm3
	vmovq		(\n5 * 8)(%rdx), %xmm15
	vpshufb		%ymm11, %ymm3, %ymm3		/* ror 16 */
	vpinsrq		$1, (\n7 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2
	vinserti128	$1, %xmm15, %ymm14, \my
	vpxor		%ymm2, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm1, %ymm12
	vpsrlq		$63, %ymm1, %ymm1
	vpor		%ymm12, %ymm1, %ymm1		/* ror 63 */
.endm

.macro B2B_256_G_LAST mx, my
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\mx, %ymm0, %ymm0
	vpxor		%ymm0, %ymm3, %ymm3
	vpshufd		$0xb1, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxor		%ymm2, %ymm1, %ymm1
	vpshufb		%ymm10, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm0, %ymm0
	vpaddq		\my, %ymm0, %ymm0
	vpxor		%ymm0, %ymm3, %ymm3
	vpshufb		%ymm11, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxor		%ymm2, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm1, %ymm12
	vpsrlq		$63, %ymm1, %ymm1
	vpor		%ymm12, %ymm1, %ymm1
.endm

.macro B2B_256_COL_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_256_G_OVERLAP %ymm8, %ymm9, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
	vpermq		$0x39, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x93, %ymm3, %ymm3
.endm

.macro B2B_256_DIAG_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_256_G_OVERLAP %ymm8, %ymm9, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
	vpermq		$0x93, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x39, %ymm3, %ymm3
.endm

	.p2align 5
	.globl hw_blake2b_blocks_avx2_asm
	.type hw_blake2b_blocks_avx2_asm, @function
hw_blake2b_blocks_avx2_asm:
	testq	%rcx, %rcx
	jz	.Lb2b_256_done

	vmovdqa	.Lb2b_iv0(%rip), %ymm4
	vmovdqa	.Lb2b_iv1(%rip), %ymm5
	vmovdqa	.Lb2b_r24(%rip), %ymm10
	vmovdqa	.Lb2b_r16(%rip), %ymm11
	vmovdqu	0(%rdi), %ymm6
	vmovdqu	32(%rdi), %ymm7

	movq	0(%rsi), %r9
	movq	8(%rsi), %r10
	xorl	%r11d, %r11d
	testl	%r8d, %r8d
	jz	.Lb2b_256_loop
	decq	%r11

	.p2align 5
.Lb2b_256_loop:
	testl	%r8d, %r8d
	jnz	.Lb2b_256_t_ready
	addq	$128, %r9
	adcq	$0, %r10
.Lb2b_256_t_ready:
	vmovdqa		%ymm6, %ymm0
	vmovdqa		%ymm7, %ymm1
	vmovdqa		%ymm4, %ymm2
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti128	$1, %xmm13, %ymm12, %ymm12
	vpxor		%ymm12, %ymm5, %ymm3

	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7

	B2B_256_COL_STEP   8,  9, 10, 11, 12, 13, 14, 15
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_256_COL_STEP   1, 12,  0,  2, 11,  7,  5,  3
	B2B_256_DIAG_STEP 11,  8, 12,  0,  5,  2, 15, 13
	B2B_256_COL_STEP  10, 14,  3,  6,  7,  1,  9,  4
	B2B_256_DIAG_STEP  7,  9,  3,  1, 13, 12, 11, 14
	B2B_256_COL_STEP   2,  6,  5, 10,  4,  0, 15,  8
	B2B_256_DIAG_STEP  9,  0,  5,  7,  2,  4, 10, 15
	B2B_256_COL_STEP  14,  1, 11, 12,  6,  8,  3, 13
	B2B_256_DIAG_STEP  2, 12,  6, 10,  0, 11,  8,  3
	B2B_256_COL_STEP   4, 13,  7,  5, 15, 14,  1,  9
	B2B_256_DIAG_STEP 12,  5,  1, 15, 14, 13,  4, 10
	B2B_256_COL_STEP   0,  7,  6,  3,  9,  2,  8, 11
	B2B_256_DIAG_STEP 13, 11,  7, 14, 12,  1,  3,  9
	B2B_256_COL_STEP   5,  0, 15,  4,  8,  6,  2, 10
	B2B_256_DIAG_STEP  6, 15, 14,  9, 11,  3,  0,  8
	B2B_256_COL_STEP  12,  2, 13,  7,  1,  4, 10,  5
	B2B_256_DIAG_STEP 10,  2,  8,  4,  7,  6,  1,  5
	B2B_256_COL_STEP  15, 11,  9, 14,  3, 12, 13,  0
	B2B_256_DIAG_STEP  0,  1,  2,  3,  4,  5,  6,  7
	B2B_256_COL_STEP   8,  9, 10, 11, 12, 13, 14, 15
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_256_COL_STEP   1, 12,  0,  2, 11,  7,  5,  3
	B2B_256_G_LAST    %ymm8, %ymm9
	vpermq		$0x93, %ymm1, %ymm1
	vpermq		$0x4e, %ymm2, %ymm2
	vpermq		$0x39, %ymm3, %ymm3

	addq		$128, %rdx
	vpxor		%ymm2, %ymm0, %ymm0
	vpxor		%ymm0, %ymm6, %ymm6
	vpxor		%ymm3, %ymm1, %ymm1
	vpxor		%ymm1, %ymm7, %ymm7

	decq		%rcx
	jnz		.Lb2b_256_loop

	vmovdqu		%ymm6, 0(%rdi)
	vmovdqu		%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
.Lb2b_256_done:
	ret
	.size hw_blake2b_blocks_avx2_asm, .-hw_blake2b_blocks_avx2_asm

	.section .rodata
	.p2align 5
.Lb2b_iv0:
	.quad 0x6A09E667F3BCC908, 0xBB67AE8584CAA73B, 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1
.Lb2b_iv1:
	.quad 0x510E527FADE682D1, 0x9B05688C2B3E6C1F, 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179

	.p2align 5
.Lb2b_r24:
	.byte 3, 4, 5, 6, 7, 0, 1, 2, 11, 12, 13, 14, 15, 8, 9, 10
	.byte 3, 4, 5, 6, 7, 0, 1, 2, 11, 12, 13, 14, 15, 8, 9, 10
.Lb2b_r16:
	.byte 2, 3, 4, 5, 6, 7, 0, 1, 10, 11, 12, 13, 14, 15, 8, 9
	.byte 2, 3, 4, 5, 6, 7, 0, 1, 10, 11, 12, 13, 14, 15, 8, 9

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */

#if defined(__ELF__)
	.section .note.GNU-stack,"",@progbits
#endif
