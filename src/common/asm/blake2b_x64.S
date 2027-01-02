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
 *
 * Schedule optimization (row1-in-place + hoisted mx/my + vpshufd ror32):
 *   On Zen 4, vpermq is 4 cycles, vprorq/vpshufb are 2 cycles, vpshufd/vpaddq/vpxorq are 1 cycle.
 *   Keeping row1 in place across column<->diagonal transitions rotates row0, row2, row3 instead:
 *   - vpermq on row0 runs after step 9 (hidden behind row1's remaining ror16+add+xor+ror63).
 *   - vpermq on row3 runs after step 12 (hidden behind row1's add+xor+ror63).
 *   - vpermq on row2 runs after step 13 (finishes before next half-round's add row3, row2).
 *   - Hoisting vpaddq mx/my onto row0 hides both message additions behind row1.
 *   - Using vpshufd $0xb1 for ror32 saves 1 cycle per half-round over vprorq $32.
 *   - Feed-forward uses vpternlogq $0x96 (3-input XOR in 1 instruction).
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* ==========================================================================
 * AVX-512VL kernel: pure 256-bit YMM, row1-in-place, hoisted mx/my,
 * vpshufd ror32, native vprorq for ror24/16/63, overlapped scalar-pair gather.
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */

.macro B2B_256_GATHER reg, tmp, i0, i1, i2, i3
	vmovq		(\i0 * 8)(%rdx), %xmm14
	vpinsrq		$1, (\i1 * 8)(%rdx), %xmm14, %xmm14
	vmovq		(\i2 * 8)(%rdx), \tmp
	vpinsrq		$1, (\i3 * 8)(%rdx), \tmp, \tmp
	vinserti128	$1, \tmp, %ymm14, \reg
.endm

/* Precondition: ymm0 already has cur_x added! ymm8=free (reused for next_mx), ymm9=cur_y.
 * Postcondition: ymm0 has rotated row0 + next_mx ready, ymm9 has next_my ready,
 * ymm2/ymm3 rotated for the next half-round, ymm1 untouched in place. */
.macro B2B_512_STEP_OVL p0, p2, p3, n0, n1, n2, n3, n4, n5, n6, n7
	vpaddq		%ymm1, %ymm0, %ymm0		/* c1: row0 += row1 */
	vmovq		(\n0 * 8)(%rdx), %xmm14
	vpxorq		%ymm0, %ymm3, %ymm3		/* c2: row3 ^= row0 */
	vpinsrq		$1, (\n2 * 8)(%rdx), %xmm14, %xmm14
	vpshufd		$0xb1, %ymm3, %ymm3		/* c3: ror32(row3) (1c vs 2c vprorq) */
	vmovq		(\n4 * 8)(%rdx), %xmm15
	vpaddq		%ymm9, %ymm0, %ymm0		/* off-path: row0 += cur_y */
	vpinsrq		$1, (\n6 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2		/* c4: row2 += row3 */
	vinserti128	$1, %xmm15, %ymm14, %ymm8	/* next_mx ready */
	vpxorq		%ymm2, %ymm1, %ymm1		/* c5: row1 ^= row2 */
	vmovq		(\n1 * 8)(%rdx), %xmm14
	vprorq		$24, %ymm1, %ymm1		/* c7: ror24(row1) */
	vpinsrq		$1, (\n3 * 8)(%rdx), %xmm14, %xmm14
	vmovq		(\n5 * 8)(%rdx), %xmm15
	vpinsrq		$1, (\n7 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm1, %ymm0, %ymm0		/* c8: row0 += row1 */
	vinserti128	$1, %xmm15, %ymm14, %ymm9	/* next_my ready */
	vpxorq		%ymm0, %ymm3, %ymm3		/* c9: row3 ^= row0 */
	vpermq		\p0, %ymm0, %ymm0		/* off-path: c8->c12 rotate row0 */
	vprorq		$16, %ymm3, %ymm3		/* c11: ror16(row3) */
	vpaddq		%ymm3, %ymm2, %ymm2		/* c12: row2 += row3 */
	vpermq		\p3, %ymm3, %ymm3		/* off-path: c11->c15 rotate row3 */
	vpxorq		%ymm2, %ymm1, %ymm1		/* c13: row1 ^= row2 */
	vpaddq		%ymm8, %ymm0, %ymm0		/* off-path: c12->c13 row0 += next_mx */
	vpermq		\p2, %ymm2, %ymm2		/* off-path: c12->c16 rotate row2 */
	vprorq		$63, %ymm1, %ymm1		/* c15: ror63(row1) */
.endm

/* Final half-round (diagonal): ymm0 has cur_x added, ymm9 has cur_y. Un-rotates row0/2/3.
 * Uses vpternlogq $0x96 for feed-forward. */
.macro B2B_512_G_LAST
	vpaddq		%ymm1, %ymm0, %ymm0
	vpxorq		%ymm0, %ymm3, %ymm3
	vpshufd		$0xb1, %ymm3, %ymm3
	vpaddq		%ymm9, %ymm0, %ymm0
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxorq		%ymm2, %ymm1, %ymm1
	vprorq		$24, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm0, %ymm0
	vpxorq		%ymm0, %ymm3, %ymm3
	vpermq		$0x39, %ymm0, %ymm0
	vprorq		$16, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpermq		$0x4e, %ymm3, %ymm3
	vpxorq		%ymm2, %ymm1, %ymm1
	vpermq		$0x93, %ymm2, %ymm2
	vprorq		$63, %ymm1, %ymm1
.endm

/* Fast feed-forward using vpternlogq $0x96 (3-input XOR: h ^= row_even ^ row_odd in 1 uop!). */
.macro B2B_512_COL_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_512_STEP_OVL $0x93, $0x39, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
.endm

.macro B2B_512_DIAG_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_512_STEP_OVL $0x39, $0x93, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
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
	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7
	vmovdqa64	%ymm6, %ymm0
	vmovdqa64	%ymm7, %ymm1
	vmovdqa64	%ymm4, %ymm2
	vpaddq		%ymm8, %ymm0, %ymm0		/* preload row0 += r0_col_mx */
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti64x2	$1, %xmm13, %ymm12, %ymm12
	vpxorq		%ymm12, %ymm5, %ymm3

	/* Note: DIAG next-gather order is rotated (d3, d0, d1, d2) = (s14,s15, s8,s9, s10,s11, s12,s13)
	 * so row1 stays fixed in lanes [0,1,2,3]. */
	B2B_512_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13
	B2B_512_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_512_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7
	B2B_512_DIAG_STEP 11,  8, 12,  0,  5,  2, 15, 13
	B2B_512_COL_STEP   9,  4, 10, 14,  3,  6,  7,  1
	B2B_512_DIAG_STEP  7,  9,  3,  1, 13, 12, 11, 14
	B2B_512_COL_STEP  15,  8,  2,  6,  5, 10,  4,  0
	B2B_512_DIAG_STEP  9,  0,  5,  7,  2,  4, 10, 15
	B2B_512_COL_STEP   3, 13, 14,  1, 11, 12,  6,  8
	B2B_512_DIAG_STEP  2, 12,  6, 10,  0, 11,  8,  3
	B2B_512_COL_STEP   1,  9,  4, 13,  7,  5, 15, 14
	B2B_512_DIAG_STEP 12,  5,  1, 15, 14, 13,  4, 10
	B2B_512_COL_STEP   8, 11,  0,  7,  6,  3,  9,  2
	B2B_512_DIAG_STEP 13, 11,  7, 14, 12,  1,  3,  9
	B2B_512_COL_STEP   2, 10,  5,  0, 15,  4,  8,  6
	B2B_512_DIAG_STEP  6, 15, 14,  9, 11,  3,  0,  8
	B2B_512_COL_STEP  10,  5, 12,  2, 13,  7,  1,  4
	B2B_512_DIAG_STEP 10,  2,  8,  4,  7,  6,  1,  5
	B2B_512_COL_STEP  13,  0, 15, 11,  9, 14,  3, 12
	B2B_512_DIAG_STEP  0,  1,  2,  3,  4,  5,  6,  7
	B2B_512_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13
	B2B_512_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_512_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7
	B2B_512_G_LAST

	addq		$128, %rdx
	vpternlogq	$0x96, %ymm2, %ymm0, %ymm6	/* h[0..3] ^= row0 ^ row2 */
	vpternlogq	$0x96, %ymm3, %ymm1, %ymm7	/* h[4..7] ^= row1 ^ row3 */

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
 * AVX2 kernel: row1-in-place, hoisted mx/my, vpshufd/vpshufb, overlapped gather.
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */

.macro B2B_256_STEP_OVL p0, p2, p3, n0, n1, n2, n3, n4, n5, n6, n7
	vpaddq		%ymm1, %ymm0, %ymm0
	vmovq		(\n0 * 8)(%rdx), %xmm14
	vpxor		%ymm0, %ymm3, %ymm3
	vpinsrq		$1, (\n2 * 8)(%rdx), %xmm14, %xmm14
	vpshufd		$0xb1, %ymm3, %ymm3		/* ror 32 */
	vmovq		(\n4 * 8)(%rdx), %xmm15
	vpaddq		%ymm9, %ymm0, %ymm0		/* off-path: row0 += cur_y */
	vpinsrq		$1, (\n6 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm3, %ymm2, %ymm2
	vinserti128	$1, %xmm15, %ymm14, %ymm8
	vpxor		%ymm2, %ymm1, %ymm1
	vmovq		(\n1 * 8)(%rdx), %xmm14
	vpshufb		%ymm10, %ymm1, %ymm1		/* ror 24 */
	vpinsrq		$1, (\n3 * 8)(%rdx), %xmm14, %xmm14
	vmovq		(\n5 * 8)(%rdx), %xmm15
	vpinsrq		$1, (\n7 * 8)(%rdx), %xmm15, %xmm15
	vpaddq		%ymm1, %ymm0, %ymm0
	vinserti128	$1, %xmm15, %ymm14, %ymm9
	vpxor		%ymm0, %ymm3, %ymm3
	vpermq		\p0, %ymm0, %ymm0
	vpshufb		%ymm11, %ymm3, %ymm3		/* ror 16 */
	vpaddq		%ymm3, %ymm2, %ymm2
	vpermq		\p3, %ymm3, %ymm3
	vpxor		%ymm2, %ymm1, %ymm1
	vpaddq		%ymm8, %ymm0, %ymm0
	vpermq		\p2, %ymm2, %ymm2
	vpaddq		%ymm1, %ymm1, %ymm12
	vpsrlq		$63, %ymm1, %ymm1
	vpor		%ymm12, %ymm1, %ymm1		/* ror 63 */
.endm

.macro B2B_256_G_LAST
	vpaddq		%ymm1, %ymm0, %ymm0
	vpxor		%ymm0, %ymm3, %ymm3
	vpshufd		$0xb1, %ymm3, %ymm3
	vpaddq		%ymm9, %ymm0, %ymm0
	vpaddq		%ymm3, %ymm2, %ymm2
	vpxor		%ymm2, %ymm1, %ymm1
	vpshufb		%ymm10, %ymm1, %ymm1
	vpaddq		%ymm1, %ymm0, %ymm0
	vpxor		%ymm0, %ymm3, %ymm3
	vpermq		$0x39, %ymm0, %ymm0
	vpshufb		%ymm11, %ymm3, %ymm3
	vpaddq		%ymm3, %ymm2, %ymm2
	vpermq		$0x4e, %ymm3, %ymm3
	vpxor		%ymm2, %ymm1, %ymm1
	vpermq		$0x93, %ymm2, %ymm2
	vpaddq		%ymm1, %ymm1, %ymm12
	vpsrlq		$63, %ymm1, %ymm1
	vpor		%ymm12, %ymm1, %ymm1
.endm

.macro B2B_256_COL_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_256_STEP_OVL $0x93, $0x39, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
.endm

.macro B2B_256_DIAG_STEP n0, n1, n2, n3, n4, n5, n6, n7
	B2B_256_STEP_OVL $0x39, $0x93, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7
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
	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7
	vmovdqa		%ymm6, %ymm0
	vmovdqa		%ymm7, %ymm1
	vmovdqa		%ymm4, %ymm2
	vpaddq		%ymm8, %ymm0, %ymm0
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti128	$1, %xmm13, %ymm12, %ymm12
	vpxor		%ymm12, %ymm5, %ymm3

	B2B_256_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_256_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7
	B2B_256_DIAG_STEP 11,  8, 12,  0,  5,  2, 15, 13
	B2B_256_COL_STEP   9,  4, 10, 14,  3,  6,  7,  1
	B2B_256_DIAG_STEP  7,  9,  3,  1, 13, 12, 11, 14
	B2B_256_COL_STEP  15,  8,  2,  6,  5, 10,  4,  0
	B2B_256_DIAG_STEP  9,  0,  5,  7,  2,  4, 10, 15
	B2B_256_COL_STEP   3, 13, 14,  1, 11, 12,  6,  8
	B2B_256_DIAG_STEP  2, 12,  6, 10,  0, 11,  8,  3
	B2B_256_COL_STEP   1,  9,  4, 13,  7,  5, 15, 14
	B2B_256_DIAG_STEP 12,  5,  1, 15, 14, 13,  4, 10
	B2B_256_COL_STEP   8, 11,  0,  7,  6,  3,  9,  2
	B2B_256_DIAG_STEP 13, 11,  7, 14, 12,  1,  3,  9
	B2B_256_COL_STEP   2, 10,  5,  0, 15,  4,  8,  6
	B2B_256_DIAG_STEP  6, 15, 14,  9, 11,  3,  0,  8
	B2B_256_COL_STEP  10,  5, 12,  2, 13,  7,  1,  4
	B2B_256_DIAG_STEP 10,  2,  8,  4,  7,  6,  1,  5
	B2B_256_COL_STEP  13,  0, 15, 11,  9, 14,  3, 12
	B2B_256_DIAG_STEP  0,  1,  2,  3,  4,  5,  6,  7
	B2B_256_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6
	B2B_256_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7
	B2B_256_G_LAST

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
