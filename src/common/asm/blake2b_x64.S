/*
 * src/common/asm/blake2b_x64.S - AVX-512VL and AVX2 BLAKE2b compression kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_blake2b_blocks_avx512_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *   void hw_blake2b_blocks_avx2_asm(uint64_t h[8], uint64_t t[2], const uint8_t *data, size_t blocks, int last);
 *   void hw_blake2b_avx512_asm(const uint8_t *data, size_t len, uint8_t *out, size_t outlen);
 *   void hw_blake2b_avx2_asm(const uint8_t *data, size_t len, uint8_t *out, size_t outlen);
 *
 * Contract for *_blocks_*_asm:
 *   - If last == 0: for each block in [0..blocks), adds 128 to t[0..1] (128-bit) and compresses with f0 = 0.
 *   - If last != 0: compresses `blocks` (caller passes 1) using t[0..1] as-is with f0 = ~0ULL.
 *
 * Contract for hw_blake2b_*_asm (single-shot):
 *   - Caller guarantees 1 <= outlen <= 64.
 *   - Never reads past data + len or writes past out + outlen.
 *   - Fuses IV init, branchless bulk loop, zero-copy len%128==0 and len%128==64 final block,
 *     and vector output store in a single leaf call (one vzeroupper).
 *
 * Schedule optimization (row1-in-place + hoisted mx/my + vpshufd ror32):
 *   Measured on Zen 4: vpaddq/vpxorq/vpshufd/vpternlogq = 1c, vprorq/vpshufb = 2c,
 *   vpermq = 4c, vshufi64x2 = 3c. Keeping row1 in place across column<->diagonal
 *   transitions hides all three row permutations behind row1's critical path.
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* ==========================================================================
 * Helpers for full (128B) and half (64B, m[8..15]==0) message gathers.
 * ========================================================================== */

.macro B2B_LOAD_PAIR64 i0, i1, xdst, half
.if \half && \i0 >= 8 && \i1 >= 8
	vpxor		\xdst, \xdst, \xdst
.elseif \half && \i1 >= 8
	vmovq		(\i0 * 8)(%rdx), \xdst
.elseif \half && \i0 >= 8
	vpxor		\xdst, \xdst, \xdst
	vpinsrq		$1, (\i1 * 8)(%rdx), \xdst, \xdst
.else
	vmovq		(\i0 * 8)(%rdx), \xdst
	vpinsrq		$1, (\i1 * 8)(%rdx), \xdst, \xdst
.endif
.endm

.macro B2B_256_GATHER reg, tmp, i0, i1, i2, i3, half=0
	B2B_LOAD_PAIR64 \i0, \i1, %xmm14, \half
.if \half && \i2 >= 8 && \i3 >= 8
	vmovdqa		%ymm14, \reg
.else
	B2B_LOAD_PAIR64 \i2, \i3, \tmp, \half
	vinserti128	$1, \tmp, %ymm14, \reg
.endif
.endm

/* ==========================================================================
 * AVX-512VL macros (pure 256-bit YMM, native vprorq, vpternlogq feed-fwd)
 * ========================================================================== */

.macro B2B_512_STEP_OVL p0, p2, p3, n0, n1, n2, n3, n4, n5, n6, n7, half=0
	vpaddq		%ymm1, %ymm0, %ymm0		/* c1: row0 += row1 */
	B2B_LOAD_PAIR64 \n0, \n2, %xmm14, \half
	vpxorq		%ymm0, %ymm3, %ymm3		/* c2: row3 ^= row0 */
	vpshufd		$0xb1, %ymm3, %ymm3		/* c3: ror32(row3) (1c) */
	vpaddq		%ymm9, %ymm0, %ymm0		/* off-path: row0 += cur_y */
	vpaddq		%ymm3, %ymm2, %ymm2		/* c4: row2 += row3 */
.if \half && \n4 >= 8 && \n6 >= 8
	vmovdqa64	%ymm14, %ymm8			/* next_mx (high 128b zero) */
.else
	B2B_LOAD_PAIR64 \n4, \n6, %xmm15, \half
	vinserti128	$1, %xmm15, %ymm14, %ymm8	/* next_mx ready */
.endif
	vpxorq		%ymm2, %ymm1, %ymm1		/* c5: row1 ^= row2 */
	B2B_LOAD_PAIR64 \n1, \n3, %xmm14, \half
	vprorq		$24, %ymm1, %ymm1		/* c7: ror24(row1) */
	vpaddq		%ymm1, %ymm0, %ymm0		/* c8: row0 += row1 */
.if \half && \n5 >= 8 && \n7 >= 8
	vmovdqa64	%ymm14, %ymm9			/* next_my (high 128b zero) */
.else
	B2B_LOAD_PAIR64 \n5, \n7, %xmm15, \half
	vinserti128	$1, %xmm15, %ymm14, %ymm9	/* next_my ready */
.endif
	vpxorq		%ymm0, %ymm3, %ymm3		/* c9: row3 ^= row0 */
	vpermq		\p0, %ymm0, %ymm0		/* off-path: c8->c12 rotate row0 */
	vprorq		$16, %ymm3, %ymm3		/* c11: ror16(row3) */
	vpaddq		%ymm3, %ymm2, %ymm2		/* c12: row2 += row3 */
	vshufi64x2	$0x01, %ymm3, %ymm3, %ymm3	/* off-path: 3c swap lanes (vs 4c vpermq $0x4e) */
	vpxorq		%ymm2, %ymm1, %ymm1		/* c13: row1 ^= row2 */
	vpaddq		%ymm8, %ymm0, %ymm0		/* off-path: c12->c13 row0 += next_mx */
	vpermq		\p2, %ymm2, %ymm2		/* off-path: c12->c16 rotate row2 */
	vprorq		$63, %ymm1, %ymm1		/* c15: ror63(row1) */
.endm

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
	vshufi64x2	$0x01, %ymm3, %ymm3, %ymm3
	vpxorq		%ymm2, %ymm1, %ymm1
	vpermq		$0x93, %ymm2, %ymm2
	vprorq		$63, %ymm1, %ymm1
.endm

.macro B2B_512_COL_STEP n0, n1, n2, n3, n4, n5, n6, n7, half=0
	B2B_512_STEP_OVL $0x93, $0x39, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7, \half
.endm

.macro B2B_512_DIAG_STEP n0, n1, n2, n3, n4, n5, n6, n7, half=0
	B2B_512_STEP_OVL $0x39, $0x93, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7, \half
.endm

.macro B2B_512_COMPRESS_BODY half=0
	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6, \half
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7, \half
	vmovdqa64	%ymm6, %ymm0
	vmovdqa64	%ymm7, %ymm1
	vmovdqa64	%ymm4, %ymm2
	vpaddq		%ymm8, %ymm0, %ymm0
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti64x2	$1, %xmm13, %ymm12, %ymm12
	vpxorq		%ymm12, %ymm5, %ymm3

	B2B_512_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13, \half
	B2B_512_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6, \half
	B2B_512_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7, \half
	B2B_512_DIAG_STEP 11,  8, 12,  0,  5,  2, 15, 13, \half
	B2B_512_COL_STEP   9,  4, 10, 14,  3,  6,  7,  1, \half
	B2B_512_DIAG_STEP  7,  9,  3,  1, 13, 12, 11, 14, \half
	B2B_512_COL_STEP  15,  8,  2,  6,  5, 10,  4,  0, \half
	B2B_512_DIAG_STEP  9,  0,  5,  7,  2,  4, 10, 15, \half
	B2B_512_COL_STEP   3, 13, 14,  1, 11, 12,  6,  8, \half
	B2B_512_DIAG_STEP  2, 12,  6, 10,  0, 11,  8,  3, \half
	B2B_512_COL_STEP   1,  9,  4, 13,  7,  5, 15, 14, \half
	B2B_512_DIAG_STEP 12,  5,  1, 15, 14, 13,  4, 10, \half
	B2B_512_COL_STEP   8, 11,  0,  7,  6,  3,  9,  2, \half
	B2B_512_DIAG_STEP 13, 11,  7, 14, 12,  1,  3,  9, \half
	B2B_512_COL_STEP   2, 10,  5,  0, 15,  4,  8,  6, \half
	B2B_512_DIAG_STEP  6, 15, 14,  9, 11,  3,  0,  8, \half
	B2B_512_COL_STEP  10,  5, 12,  2, 13,  7,  1,  4, \half
	B2B_512_DIAG_STEP 10,  2,  8,  4,  7,  6,  1,  5, \half
	B2B_512_COL_STEP  13,  0, 15, 11,  9, 14,  3, 12, \half
	B2B_512_DIAG_STEP  0,  1,  2,  3,  4,  5,  6,  7, \half
	B2B_512_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13, \half
	B2B_512_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6, \half
	B2B_512_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7, \half
	B2B_512_G_LAST

	vpternlogq	$0x96, %ymm2, %ymm0, %ymm6	/* h[0..3] ^= row0 ^ row2 */
	vpternlogq	$0x96, %ymm3, %ymm1, %ymm7	/* h[4..7] ^= row1 ^ row3 */
.endm

/* ==========================================================================
 * hw_blake2b_blocks_avx512_asm(h, t, data, blocks, last)
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */
	.p2align 5
	.globl hw_blake2b_blocks_avx512_asm
	.type hw_blake2b_blocks_avx512_asm, @function
hw_blake2b_blocks_avx512_asm:
	testq		%rcx, %rcx
	jz		.Lb2b_512_done

	vmovdqa64	.Lb2b_iv0(%rip), %ymm4
	vmovdqa64	.Lb2b_iv1(%rip), %ymm5
	vmovdqu64	0(%rdi), %ymm6
	vmovdqu64	32(%rdi), %ymm7

	movq		0(%rsi), %r9
	movq		8(%rsi), %r10
	xorl		%r11d, %r11d
	testl		%r8d, %r8d
	jnz		.Lb2b_512_last_blk

	.p2align 5
.Lb2b_512_loop:
	addq		$128, %r9
	adcq		$0, %r10
	B2B_512_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_512_loop

	vmovdqu64	%ymm6, 0(%rdi)
	vmovdqu64	%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
.Lb2b_512_done:
	ret

.Lb2b_512_last_blk:
	decq		%r11
	.p2align 5
.Lb2b_512_last_loop:
	B2B_512_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_512_last_loop

	vmovdqu64	%ymm6, 0(%rdi)
	vmovdqu64	%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
	ret
	.size hw_blake2b_blocks_avx512_asm, .-hw_blake2b_blocks_avx512_asm

/* ==========================================================================
 * Single-shot hw_blake2b_avx512_asm(data, len, out, outlen)
 *   %rdi = data, %rsi = len, %rdx = out, %rcx = outlen (1..64)
 * ========================================================================== */
	.p2align 5
	.globl hw_blake2b_avx512_asm
	.type hw_blake2b_avx512_asm, @function
hw_blake2b_avx512_asm:
	/* Rearrange to leaf register map:
	 *   %rdi = out, %r8 = outlen, %rdx = data cursor, %rax = remaining len (0..128),
	 *   %rcx = bulk blocks, %r9/%r10 = t[0]/t[1], %r11 = f0 */
	movq		%rcx, %r8
	movq		%rsi, %rax
	movq		%rdi, %rcx
	movq		%rdx, %rdi
	movq		%rcx, %rdx

	vmovdqa64	.Lb2b_iv0(%rip), %ymm4
	vmovdqa64	.Lb2b_iv1(%rip), %ymm5
	movl		%r8d, %r9d
	orl		$0x01010000, %r9d
	vmovq		%r9, %xmm12
	vpxorq		%ymm12, %ymm4, %ymm6		/* h[0..3] */
	vmovdqa64	%ymm5, %ymm7			/* h[4..7] */

	xorl		%r9d, %r9d
	xorl		%r10d, %r10d
	xorl		%r11d, %r11d

	cmpq		$128, %rax
	jbe		.Lb2b_s512_final

	leaq		-1(%rax), %rcx
	shrq		$7, %rcx			/* bulk blocks = (len - 1) / 128 */
	movq		%rcx, %r11
	shlq		$7, %r11
	subq		%r11, %rax			/* remaining in 1..128 */
	xorl		%r11d, %r11d

	.p2align 5
.Lb2b_s512_bulk:
	addq		$128, %r9
	adcq		$0, %r10
	B2B_512_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_s512_bulk

.Lb2b_s512_final:
	addq		%rax, %r9
	adcq		$0, %r10
	decq		%r11				/* f0 = ~0ULL */

	cmpq		$128, %rax
	jne		.Lb2b_s512_not128
	B2B_512_COMPRESS_BODY 0
	jmp		.Lb2b_s512_store

.Lb2b_s512_not128:
	cmpq		$64, %rax
	jne		.Lb2b_s512_pad_tail
	B2B_512_COMPRESS_BODY 1
	jmp		.Lb2b_s512_store

.Lb2b_s512_pad_tail:
	subq		$136, %rsp
	vpxorq		%ymm12, %ymm12, %ymm12
	vmovdqu64	%ymm12, 0(%rsp)
	vmovdqu64	%ymm12, 32(%rsp)
	cmpq		$64, %rax
	jb		.Lb2b_s512_copy
	vmovdqu64	%ymm12, 64(%rsp)
	vmovdqu64	%ymm12, 96(%rsp)

.Lb2b_s512_copy:
	testq		%rax, %rax
	jz		.Lb2b_s512_run_half
	cmpq		$64, %rax
	jb		.Lb2b_s512_copy_lt64
	vmovdqu64	0(%rdx), %ymm0
	vmovdqu64	32(%rdx), %ymm1
	vmovdqu64	-64(%rdx, %rax), %ymm2
	vmovdqu64	-32(%rdx, %rax), %ymm3
	vmovdqu64	%ymm0, 0(%rsp)
	vmovdqu64	%ymm1, 32(%rsp)
	vmovdqu64	%ymm2, -64(%rsp, %rax)
	vmovdqu64	%ymm3, -32(%rsp, %rax)
	movq		%rsp, %rdx
	B2B_512_COMPRESS_BODY 0
	addq		$136, %rsp
	jmp		.Lb2b_s512_store

.Lb2b_s512_copy_lt64:
	cmpq		$32, %rax
	jb		.Lb2b_s512_copy_lt32
	vmovdqu64	0(%rdx), %ymm0
	vmovdqu64	-32(%rdx, %rax), %ymm1
	vmovdqu64	%ymm0, 0(%rsp)
	vmovdqu64	%ymm1, -32(%rsp, %rax)
	jmp		.Lb2b_s512_run_half
.Lb2b_s512_copy_lt32:
	cmpq		$16, %rax
	jb		.Lb2b_s512_copy_lt16
	vmovdqu		0(%rdx), %xmm0
	vmovdqu		-16(%rdx, %rax), %xmm1
	vmovdqu		%xmm0, 0(%rsp)
	vmovdqu		%xmm1, -16(%rsp, %rax)
	jmp		.Lb2b_s512_run_half
.Lb2b_s512_copy_lt16:
	cmpq		$8, %rax
	jb		.Lb2b_s512_copy_lt8
	movq		0(%rdx), %rcx
	movq		-8(%rdx, %rax), %rsi
	movq		%rcx, 0(%rsp)
	movq		%rsi, -8(%rsp, %rax)
	jmp		.Lb2b_s512_run_half
.Lb2b_s512_copy_lt8:
	cmpq		$4, %rax
	jb		.Lb2b_s512_copy_lt4
	movl		0(%rdx), %ecx
	movl		-4(%rdx, %rax), %esi
	movl		%ecx, 0(%rsp)
	movl		%esi, -4(%rsp, %rax)
	jmp		.Lb2b_s512_run_half
.Lb2b_s512_copy_lt4:
	cmpq		$2, %rax
	jb		.Lb2b_s512_copy_1
	movzwl		0(%rdx), %ecx
	movzwl		-2(%rdx, %rax), %esi
	movw		%cx, 0(%rsp)
	movw		%si, -2(%rsp, %rax)
	jmp		.Lb2b_s512_run_half
.Lb2b_s512_copy_1:
	movzbl		0(%rdx), %ecx
	movb		%cl, 0(%rsp)

.Lb2b_s512_run_half:
	movq		%rsp, %rdx
	B2B_512_COMPRESS_BODY 1
	addq		$136, %rsp

.Lb2b_s512_store:
	cmpq		$64, %r8
	jne		.Lb2b_s512_store_var
	vmovdqu64	%ymm6, 0(%rdi)
	vmovdqu64	%ymm7, 32(%rdi)
	vzeroupper
	ret

.Lb2b_s512_store_var:
	cmpq		$32, %r8
	jne		.Lb2b_s512_store_n32
	vmovdqu64	%ymm6, 0(%rdi)
	vzeroupper
	ret
.Lb2b_s512_store_n32:
	cmpq		$16, %r8
	jne		.Lb2b_s512_store_arb
	vmovdqu		%xmm6, 0(%rdi)
	vzeroupper
	ret
.Lb2b_s512_store_arb:
	subq		$72, %rsp
	vmovdqu64	%ymm6, 0(%rsp)
	vmovdqu64	%ymm7, 32(%rsp)
	cmpq		$32, %r8
	jb		.Lb2b_s512_st_lt32
	vmovdqu64	0(%rsp), %ymm0
	vmovdqu64	-32(%rsp, %r8), %ymm1
	vmovdqu64	%ymm0, 0(%rdi)
	vmovdqu64	%ymm1, -32(%rdi, %r8)
	jmp		.Lb2b_s512_st_done
.Lb2b_s512_st_lt32:
	cmpq		$16, %r8
	jb		.Lb2b_s512_st_lt16
	vmovdqu		0(%rsp), %xmm0
	vmovdqu		-16(%rsp, %r8), %xmm1
	vmovdqu		%xmm0, 0(%rdi)
	vmovdqu		%xmm1, -16(%rdi, %r8)
	jmp		.Lb2b_s512_st_done
.Lb2b_s512_st_lt16:
	cmpq		$8, %r8
	jb		.Lb2b_s512_st_lt8
	movq		0(%rsp), %rcx
	movq		-8(%rsp, %r8), %r9
	movq		%rcx, 0(%rdi)
	movq		%r9, -8(%rdi, %r8)
	jmp		.Lb2b_s512_st_done
.Lb2b_s512_st_lt8:
	cmpq		$4, %r8
	jb		.Lb2b_s512_st_lt4
	movl		0(%rsp), %ecx
	movl		-4(%rsp, %r8), %r9d
	movl		%ecx, 0(%rdi)
	movl		%r9d, -4(%rdi, %r8)
	jmp		.Lb2b_s512_st_done
.Lb2b_s512_st_lt4:
	cmpq		$2, %r8
	jb		.Lb2b_s512_st_1
	movzwl		0(%rsp), %ecx
	movzwl		-2(%rsp, %r8), %r9d
	movw		%cx, 0(%rdi)
	movw		%r9w, -2(%rdi, %r8)
	jmp		.Lb2b_s512_st_done
.Lb2b_s512_st_1:
	movzbl		0(%rsp), %ecx
	movb		%cl, 0(%rdi)
.Lb2b_s512_st_done:
	addq		$72, %rsp
	vzeroupper
	ret
	.size hw_blake2b_avx512_asm, .-hw_blake2b_avx512_asm

/* ==========================================================================
 * AVX2 kernel: row1-in-place, hoisted mx/my, vpshufd/vpshufb, overlapped gather.
 * ========================================================================== */

.macro B2B_256_STEP_OVL p0, p2, p3, n0, n1, n2, n3, n4, n5, n6, n7, half=0
	vpaddq		%ymm1, %ymm0, %ymm0
	B2B_LOAD_PAIR64 \n0, \n2, %xmm14, \half
	vpxor		%ymm0, %ymm3, %ymm3
	vpshufd		$0xb1, %ymm3, %ymm3		/* ror 32 */
	vpaddq		%ymm9, %ymm0, %ymm0		/* off-path: row0 += cur_y */
	vpaddq		%ymm3, %ymm2, %ymm2
.if \half && \n4 >= 8 && \n6 >= 8
	vmovdqa		%ymm14, %ymm8
.else
	B2B_LOAD_PAIR64 \n4, \n6, %xmm15, \half
	vinserti128	$1, %xmm15, %ymm14, %ymm8
.endif
	vpxor		%ymm2, %ymm1, %ymm1
	B2B_LOAD_PAIR64 \n1, \n3, %xmm14, \half
	vpshufb		%ymm10, %ymm1, %ymm1		/* ror 24 */
	vpaddq		%ymm1, %ymm0, %ymm0
.if \half && \n5 >= 8 && \n7 >= 8
	vmovdqa		%ymm14, %ymm9
.else
	B2B_LOAD_PAIR64 \n5, \n7, %xmm15, \half
	vinserti128	$1, %xmm15, %ymm14, %ymm9
.endif
	vpxor		%ymm0, %ymm3, %ymm3
	vpermq		\p0, %ymm0, %ymm0
	vpshufb		%ymm11, %ymm3, %ymm3		/* ror 16 */
	vpaddq		%ymm3, %ymm2, %ymm2
	vperm2i128	$0x01, %ymm3, %ymm3, %ymm3	/* 3c swap lanes (vs 4c vpermq $0x4e) */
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
	vperm2i128	$0x01, %ymm3, %ymm3, %ymm3
	vpxor		%ymm2, %ymm1, %ymm1
	vpermq		$0x93, %ymm2, %ymm2
	vpaddq		%ymm1, %ymm1, %ymm12
	vpsrlq		$63, %ymm1, %ymm1
	vpor		%ymm12, %ymm1, %ymm1
.endm

.macro B2B_256_COL_STEP n0, n1, n2, n3, n4, n5, n6, n7, half=0
	B2B_256_STEP_OVL $0x93, $0x39, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7, \half
.endm

.macro B2B_256_DIAG_STEP n0, n1, n2, n3, n4, n5, n6, n7, half=0
	B2B_256_STEP_OVL $0x39, $0x93, $0x4e, \n0, \n1, \n2, \n3, \n4, \n5, \n6, \n7, \half
.endm

.macro B2B_256_COMPRESS_BODY half=0
	B2B_256_GATHER %ymm8, %xmm15,  0,  2,  4,  6, \half
	B2B_256_GATHER %ymm9, %xmm15,  1,  3,  5,  7, \half
	vmovdqa		%ymm6, %ymm0
	vmovdqa		%ymm7, %ymm1
	vmovdqa		%ymm4, %ymm2
	vpaddq		%ymm8, %ymm0, %ymm0
	vmovq		%r9, %xmm12
	vpinsrq		$1, %r10, %xmm12, %xmm12
	vmovq		%r11, %xmm13
	vinserti128	$1, %xmm13, %ymm12, %ymm12
	vpxor		%ymm12, %ymm5, %ymm3

	B2B_256_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13, \half
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6, \half
	B2B_256_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7, \half
	B2B_256_DIAG_STEP 11,  8, 12,  0,  5,  2, 15, 13, \half
	B2B_256_COL_STEP   9,  4, 10, 14,  3,  6,  7,  1, \half
	B2B_256_DIAG_STEP  7,  9,  3,  1, 13, 12, 11, 14, \half
	B2B_256_COL_STEP  15,  8,  2,  6,  5, 10,  4,  0, \half
	B2B_256_DIAG_STEP  9,  0,  5,  7,  2,  4, 10, 15, \half
	B2B_256_COL_STEP   3, 13, 14,  1, 11, 12,  6,  8, \half
	B2B_256_DIAG_STEP  2, 12,  6, 10,  0, 11,  8,  3, \half
	B2B_256_COL_STEP   1,  9,  4, 13,  7,  5, 15, 14, \half
	B2B_256_DIAG_STEP 12,  5,  1, 15, 14, 13,  4, 10, \half
	B2B_256_COL_STEP   8, 11,  0,  7,  6,  3,  9,  2, \half
	B2B_256_DIAG_STEP 13, 11,  7, 14, 12,  1,  3,  9, \half
	B2B_256_COL_STEP   2, 10,  5,  0, 15,  4,  8,  6, \half
	B2B_256_DIAG_STEP  6, 15, 14,  9, 11,  3,  0,  8, \half
	B2B_256_COL_STEP  10,  5, 12,  2, 13,  7,  1,  4, \half
	B2B_256_DIAG_STEP 10,  2,  8,  4,  7,  6,  1,  5, \half
	B2B_256_COL_STEP  13,  0, 15, 11,  9, 14,  3, 12, \half
	B2B_256_DIAG_STEP  0,  1,  2,  3,  4,  5,  6,  7, \half
	B2B_256_COL_STEP  14, 15,  8,  9, 10, 11, 12, 13, \half
	B2B_256_DIAG_STEP 14, 10,  4,  8,  9, 15, 13,  6, \half
	B2B_256_COL_STEP   5,  3,  1, 12,  0,  2, 11,  7, \half
	B2B_256_G_LAST

	vpxor		%ymm2, %ymm0, %ymm0
	vpxor		%ymm0, %ymm6, %ymm6
	vpxor		%ymm3, %ymm1, %ymm1
	vpxor		%ymm1, %ymm7, %ymm7
.endm

/* ==========================================================================
 * hw_blake2b_blocks_avx2_asm(h, t, data, blocks, last)
 *   %rdi = h[8], %rsi = t[2], %rdx = data, %rcx = blocks, %r8d = last
 * ========================================================================== */
	.p2align 5
	.globl hw_blake2b_blocks_avx2_asm
	.type hw_blake2b_blocks_avx2_asm, @function
hw_blake2b_blocks_avx2_asm:
	testq		%rcx, %rcx
	jz		.Lb2b_256_done

	vmovdqa		.Lb2b_iv0(%rip), %ymm4
	vmovdqa		.Lb2b_iv1(%rip), %ymm5
	vmovdqa		.Lb2b_r24(%rip), %ymm10
	vmovdqa		.Lb2b_r16(%rip), %ymm11
	vmovdqu		0(%rdi), %ymm6
	vmovdqu		32(%rdi), %ymm7

	movq		0(%rsi), %r9
	movq		8(%rsi), %r10
	xorl		%r11d, %r11d
	testl		%r8d, %r8d
	jnz		.Lb2b_256_last_blk

	.p2align 5
.Lb2b_256_loop:
	addq		$128, %r9
	adcq		$0, %r10
	B2B_256_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_256_loop

	vmovdqu		%ymm6, 0(%rdi)
	vmovdqu		%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
.Lb2b_256_done:
	ret

.Lb2b_256_last_blk:
	decq		%r11
	.p2align 5
.Lb2b_256_last_loop:
	B2B_256_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_256_last_loop

	vmovdqu		%ymm6, 0(%rdi)
	vmovdqu		%ymm7, 32(%rdi)
	movq		%r9, 0(%rsi)
	movq		%r10, 8(%rsi)
	vzeroupper
	ret
	.size hw_blake2b_blocks_avx2_asm, .-hw_blake2b_blocks_avx2_asm

/* ==========================================================================
 * Single-shot hw_blake2b_avx2_asm(data, len, out, outlen)
 *   %rdi = data, %rsi = len, %rdx = out, %rcx = outlen (1..64)
 * ========================================================================== */
	.p2align 5
	.globl hw_blake2b_avx2_asm
	.type hw_blake2b_avx2_asm, @function
hw_blake2b_avx2_asm:
	movq		%rcx, %r8
	movq		%rsi, %rax
	movq		%rdi, %rcx
	movq		%rdx, %rdi
	movq		%rcx, %rdx

	vmovdqa		.Lb2b_iv0(%rip), %ymm4
	vmovdqa		.Lb2b_iv1(%rip), %ymm5
	vmovdqa		.Lb2b_r24(%rip), %ymm10
	vmovdqa		.Lb2b_r16(%rip), %ymm11
	movl		%r8d, %r9d
	orl		$0x01010000, %r9d
	vmovq		%r9, %xmm12
	vpxor		%ymm12, %ymm4, %ymm6
	vmovdqa		%ymm5, %ymm7

	xorl		%r9d, %r9d
	xorl		%r10d, %r10d
	xorl		%r11d, %r11d

	cmpq		$128, %rax
	jbe		.Lb2b_s256_final

	leaq		-1(%rax), %rcx
	shrq		$7, %rcx
	movq		%rcx, %r11
	shlq		$7, %r11
	subq		%r11, %rax
	xorl		%r11d, %r11d

	.p2align 5
.Lb2b_s256_bulk:
	addq		$128, %r9
	adcq		$0, %r10
	B2B_256_COMPRESS_BODY 0
	addq		$128, %rdx
	decq		%rcx
	jnz		.Lb2b_s256_bulk

.Lb2b_s256_final:
	addq		%rax, %r9
	adcq		$0, %r10
	decq		%r11

	cmpq		$128, %rax
	jne		.Lb2b_s256_not128
	B2B_256_COMPRESS_BODY 0
	jmp		.Lb2b_s256_store

.Lb2b_s256_not128:
	cmpq		$64, %rax
	jne		.Lb2b_s256_pad_tail
	B2B_256_COMPRESS_BODY 1
	jmp		.Lb2b_s256_store

.Lb2b_s256_pad_tail:
	subq		$136, %rsp
	vpxor		%ymm12, %ymm12, %ymm12
	vmovdqu		%ymm12, 0(%rsp)
	vmovdqu		%ymm12, 32(%rsp)
	cmpq		$64, %rax
	jb		.Lb2b_s256_copy
	vmovdqu		%ymm12, 64(%rsp)
	vmovdqu		%ymm12, 96(%rsp)

.Lb2b_s256_copy:
	testq		%rax, %rax
	jz		.Lb2b_s256_run_half
	cmpq		$64, %rax
	jb		.Lb2b_s256_copy_lt64
	vmovdqu		0(%rdx), %ymm0
	vmovdqu		32(%rdx), %ymm1
	vmovdqu		-64(%rdx, %rax), %ymm2
	vmovdqu		-32(%rdx, %rax), %ymm3
	vmovdqu		%ymm0, 0(%rsp)
	vmovdqu		%ymm1, 32(%rsp)
	vmovdqu		%ymm2, -64(%rsp, %rax)
	vmovdqu		%ymm3, -32(%rsp, %rax)
	movq		%rsp, %rdx
	B2B_256_COMPRESS_BODY 0
	addq		$136, %rsp
	jmp		.Lb2b_s256_store

.Lb2b_s256_copy_lt64:
	cmpq		$32, %rax
	jb		.Lb2b_s256_copy_lt32
	vmovdqu		0(%rdx), %ymm0
	vmovdqu		-32(%rdx, %rax), %ymm1
	vmovdqu		%ymm0, 0(%rsp)
	vmovdqu		%ymm1, -32(%rsp, %rax)
	jmp		.Lb2b_s256_run_half
.Lb2b_s256_copy_lt32:
	cmpq		$16, %rax
	jb		.Lb2b_s256_copy_lt16
	vmovdqu		0(%rdx), %xmm0
	vmovdqu		-16(%rdx, %rax), %xmm1
	vmovdqu		%xmm0, 0(%rsp)
	vmovdqu		%xmm1, -16(%rsp, %rax)
	jmp		.Lb2b_s256_run_half
.Lb2b_s256_copy_lt16:
	cmpq		$8, %rax
	jb		.Lb2b_s256_copy_lt8
	movq		0(%rdx), %rcx
	movq		-8(%rdx, %rax), %rsi
	movq		%rcx, 0(%rsp)
	movq		%rsi, -8(%rsp, %rax)
	jmp		.Lb2b_s256_run_half
.Lb2b_s256_copy_lt8:
	cmpq		$4, %rax
	jb		.Lb2b_s256_copy_lt4
	movl		0(%rdx), %ecx
	movl		-4(%rdx, %rax), %esi
	movl		%ecx, 0(%rsp)
	movl		%esi, -4(%rsp, %rax)
	jmp		.Lb2b_s256_run_half
.Lb2b_s256_copy_lt4:
	cmpq		$2, %rax
	jb		.Lb2b_s256_copy_1
	movzwl		0(%rdx), %ecx
	movzwl		-2(%rdx, %rax), %esi
	movw		%cx, 0(%rsp)
	movw		%si, -2(%rsp, %rax)
	jmp		.Lb2b_s256_run_half
.Lb2b_s256_copy_1:
	movzbl		0(%rdx), %ecx
	movb		%cl, 0(%rsp)

.Lb2b_s256_run_half:
	movq		%rsp, %rdx
	B2B_256_COMPRESS_BODY 1
	addq		$136, %rsp

.Lb2b_s256_store:
	cmpq		$64, %r8
	jne		.Lb2b_s256_store_var
	vmovdqu		%ymm6, 0(%rdi)
	vmovdqu		%ymm7, 32(%rdi)
	vzeroupper
	ret

.Lb2b_s256_store_var:
	cmpq		$32, %r8
	jne		.Lb2b_s256_store_n32
	vmovdqu		%ymm6, 0(%rdi)
	vzeroupper
	ret
.Lb2b_s256_store_n32:
	cmpq		$16, %r8
	jne		.Lb2b_s256_store_arb
	vmovdqu		%xmm6, 0(%rdi)
	vzeroupper
	ret
.Lb2b_s256_store_arb:
	subq		$72, %rsp
	vmovdqu		%ymm6, 0(%rsp)
	vmovdqu		%ymm7, 32(%rsp)
	cmpq		$32, %r8
	jb		.Lb2b_s256_st_lt32
	vmovdqu		0(%rsp), %ymm0
	vmovdqu		-32(%rsp, %r8), %ymm1
	vmovdqu		%ymm0, 0(%rdi)
	vmovdqu		%ymm1, -32(%rdi, %r8)
	jmp		.Lb2b_s256_st_done
.Lb2b_s256_st_lt32:
	cmpq		$16, %r8
	jb		.Lb2b_s256_st_lt16
	vmovdqu		0(%rsp), %xmm0
	vmovdqu		-16(%rsp, %r8), %xmm1
	vmovdqu		%xmm0, 0(%rdi)
	vmovdqu		%xmm1, -16(%rdi, %r8)
	jmp		.Lb2b_s256_st_done
.Lb2b_s256_st_lt16:
	cmpq		$8, %r8
	jb		.Lb2b_s256_st_lt8
	movq		0(%rsp), %rcx
	movq		-8(%rsp, %r8), %r9
	movq		%rcx, 0(%rdi)
	movq		%r9, -8(%rdi, %r8)
	jmp		.Lb2b_s256_st_done
.Lb2b_s256_st_lt8:
	cmpq		$4, %r8
	jb		.Lb2b_s256_st_lt4
	movl		0(%rsp), %ecx
	movl		-4(%rsp, %r8), %r9d
	movl		%ecx, 0(%rdi)
	movl		%r9d, -4(%rdi, %r8)
	jmp		.Lb2b_s256_st_done
.Lb2b_s256_st_lt4:
	cmpq		$2, %r8
	jb		.Lb2b_s256_st_1
	movzwl		0(%rsp), %ecx
	movzwl		-2(%rsp, %r8), %r9d
	movw		%cx, 0(%rdi)
	movw		%r9w, -2(%rdi, %r8)
	jmp		.Lb2b_s256_st_done
.Lb2b_s256_st_1:
	movzbl		0(%rsp), %ecx
	movb		%cl, 0(%rdi)
.Lb2b_s256_st_done:
	addq		$72, %rsp
	vzeroupper
	ret
	.size hw_blake2b_avx2_asm, .-hw_blake2b_avx2_asm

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
