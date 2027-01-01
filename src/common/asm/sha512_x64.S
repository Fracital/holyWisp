/*
 * src/common/asm/sha512_x64.S - AVX-512VL and AVX2+BMI2 SHA-512 compression kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_sha512_blocks_avx512_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *   void hw_sha512_blocks_avx2_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *
 * Caller must verify CPU features via CPUID/XGETBV before calling:
 *   - avx512: AVX-512F + AVX-512VL + AVX-512BW (vprorq + vpternlogq + valignq + vpshufb)
 *   - avx2:   AVX2 + BMI2 (YMM 4-wide message schedule + rorx scalar rounds)
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* ==========================================================================
 * AVX-512VL kernel: XMM-EVEX compression rounds with pre-pipelined
 * YMM-EVEX 4-wide message schedule (zero GPR<->XMM crossings, zero spills).
 *
 * Schedule computes W[i+4..i+7] + K[i+4..i+7] into a double-buffered pair of
 * XMM register quads so the 4 rounds execute on the current WK while the
 * next 4 WK words run on the 256-bit ALU in parallel.
 * ========================================================================== */

/* One round with s1(e)/Ch(e,f,g) and s0(a)/Maj(a,b,c) fully interleaved.
 * Pre-adds d + h + wk early so e_new retires 1 cycle ahead of a_new. */
.macro SHA512_EVEX_ROUND a, b, c, d, e, f, g, h, wk
	vpaddq		\wk, \h, %xmm17			/* h + wk */
	vprorq		$14, \e, %xmm16
	vprorq		$18, \e, %xmm18
	vprorq		$41, \e, %xmm28
	vmovdqa64	\e, %xmm19
	vpternlogq	$0xca, \g, \f, %xmm19		/* Ch(e, f, g) */
	vprorq		$28, \a, %xmm26
	vprorq		$34, \a, %xmm27
	vprorq		$39, \a, %xmm29
	vpaddq		\d, %xmm17, %xmm30		/* d + h + wk */
	vpternlogq	$0x96, %xmm18, %xmm28, %xmm16	/* s1(e) */
	vpaddq		%xmm19, %xmm17, %xmm17		/* h + wk + Ch */
	vpaddq		%xmm19, %xmm30, %xmm30		/* d + h + wk + Ch */
	vmovdqa64	\a, \h
	vpternlogq	$0xe8, \c, \b, \h		/* Maj(a, b, c) */
	vpternlogq	$0x96, %xmm27, %xmm29, %xmm26	/* s0(a) */
	vpaddq		%xmm16, %xmm17, %xmm17		/* T1 */
	vpaddq		%xmm16, %xmm30, \d		/* e_new = d + T1 */
	vpaddq		%xmm26, \h, \h			/* s0 + Maj */
	vpaddq		%xmm17, \h, \h			/* a_new = T1 + s0 + Maj */
.endm

/* Advance W window by 4 words: w0 = W[i-16..i-13] -> W[i..i+3]. */
.macro SHA512_EVEX_SCHED w0, w1, w2, w3
	valignq		$1, \w0, \w1, %ymm13		/* W[i-15..i-12] */
	valignq		$1, \w2, \w3, %ymm14		/* W[i-7..i-4] */
	vprorq		$1, %ymm13, %ymm15
	vprorq		$8, %ymm13, %ymm16
	vpsrlq		$7, %ymm13, %ymm13
	vpternlogq	$0x96, %ymm15, %ymm16, %ymm13	/* s0(W[i-15..i-12]) */
	vpaddq		%ymm14, \w0, \w0
	vpaddq		%ymm13, \w0, \w0

	vextracti64x2	$1, \w3, %xmm15			/* [W[i-2], W[i-1]] */
	vprorq		$19, %xmm15, %xmm16
	vprorq		$61, %xmm15, %xmm17
	vpsrlq		$6, %xmm15, %xmm15
	vpternlogq	$0x96, %xmm16, %xmm17, %xmm15	/* s1(W[i-2], W[i-1]) */
	vmovdqa64	\w0, %ymm14
	vpaddq		%xmm14, %xmm15, %xmm15		/* [W[i], W[i+1]] */

	vprorq		$19, %xmm15, %xmm16
	vprorq		$61, %xmm15, %xmm17
	vpsrlq		$6, %xmm15, %xmm18
	vpternlogq	$0x96, %xmm16, %xmm17, %xmm18	/* s1(W[i], W[i+1]) */
	vextracti64x2	$1, %ymm14, %xmm19
	vpaddq		%xmm19, %xmm18, %xmm18		/* [W[i+2], W[i+3]] */
	vinserti64x2	$1, %xmm18, %ymm15, \w0		/* W[i..i+3] */
.endm

/* Split wk_ymm + K[koff] into 4 low-qword XMM regs (xmm20..xmm23). */
.macro SHA512_EVEX_PREP_WK wk_ymm, koff
	vpaddq		\koff(%rax), \wk_ymm, %ymm20
	vextracti64x2	$1, %ymm20, %xmm22
	vpsrldq		$8, %xmm20, %xmm21
	vpsrldq		$8, %xmm22, %xmm23
.endm

/* Run 4 rounds on xmm20..xmm23 while interleaving the NEXT 4-word schedule.
 * Splits SCHED across rounds 0..2? Simpler: run SCHED before extracting next WK. */
.macro SHA512_EVEX_4ROUNDS_RUN a, b, c, d, e, f, g, h
	SHA512_EVEX_ROUND \a, \b, \c, \d, \e, \f, \g, \h, %xmm20
	SHA512_EVEX_ROUND \h, \a, \b, \c, \d, \e, \f, \g, %xmm21
	SHA512_EVEX_ROUND \g, \h, \a, \b, \c, \d, \e, \f, %xmm22
	SHA512_EVEX_ROUND \f, \g, \h, \a, \b, \c, \d, \e, %xmm23
.endm

/* Run 4 rounds using xmm20..xmm23, and compute next W window (w0 <- next) INSIDE rounds 0..3! */
.macro SHA512_EVEX_4R_PIPELINED a, b, c, d, e, f, g, h, w0, w1, w2, w3, next_koff
	/* Round 0 + first half of schedule (s0) */
	valignq		$1, \w0, \w1, %ymm13
	valignq		$1, \w2, \w3, %ymm14
	SHA512_EVEX_ROUND \a, \b, \c, \d, \e, \f, \g, \h, %xmm20
	vprorq		$1, %ymm13, %ymm15
	vprorq		$8, %ymm13, %ymm30
	vpsrlq		$7, %ymm13, %ymm13
	vpternlogq	$0x96, %ymm15, %ymm30, %ymm13
	vpaddq		%ymm14, \w0, \w0
	vpaddq		%ymm13, \w0, \w0

	/* Round 1 + s1(w-2, w-1) */
	vextracti64x2	$1, \w3, %xmm15
	SHA512_EVEX_ROUND \h, \a, \b, \c, \d, \e, \f, \g, %xmm21
	vprorq		$19, %xmm15, %xmm30
	vprorq		$61, %xmm15, %xmm31
	vpsrlq		$6, %xmm15, %xmm15
	vpternlogq	$0x96, %xmm30, %xmm31, %xmm15
	vmovdqa64	\w0, %ymm14
	vpaddq		%xmm14, %xmm15, %xmm15

	/* Round 2 + s1(w0, w1) */
	SHA512_EVEX_ROUND \g, \h, \a, \b, \c, \d, \e, \f, %xmm22
	vprorq		$19, %xmm15, %xmm30
	vprorq		$61, %xmm15, %xmm31
	vpsrlq		$6, %xmm15, %xmm13
	vpternlogq	$0x96, %xmm30, %xmm31, %xmm13
	vextracti64x2	$1, %ymm14, %xmm14
	vpaddq		%xmm14, %xmm13, %xmm13
	vinserti64x2	$1, %xmm13, %ymm15, \w0

	/* Round 3 + prepare next WK (w0 + K[next_koff]) */
	vpaddq		\next_koff(%rax), \w0, %ymm14
	SHA512_EVEX_ROUND \f, \g, \h, \a, \b, \c, \d, \e, %xmm23
	vmovdqa64	%xmm14, %xmm20
	vextracti64x2	$1, %ymm14, %xmm22
	vpsrldq		$8, %xmm20, %xmm21
	vpsrldq		$8, %xmm22, %xmm23
.endm

	.p2align 5
	.globl hw_sha512_blocks_avx512_asm
	.type hw_sha512_blocks_avx512_asm, @function
hw_sha512_blocks_avx512_asm:
	testq	%rdx, %rdx
	jz	.Ls512_512_done

	vmovdqa64	.Ls512_bswap(%rip), %ymm12
	leaq		.Ls512_k(%rip), %rax

	vmovdqu64	0(%rdi), %ymm24			/* h[0..3] */
	vmovdqu64	32(%rdi), %ymm25		/* h[4..7] */

	.p2align 5
.Ls512_512_loop:
	/* Unpack state into xmm0..xmm7 */
	vmovdqa64	%xmm24, %xmm0			/* a = h[0] */
	vextracti64x2	$1, %ymm24, %xmm2		/* c = h[2] */
	vmovdqa64	%xmm25, %xmm4			/* e = h[4] */
	vextracti64x2	$1, %ymm25, %xmm6		/* g = h[6] */
	vpsrldq		$8, %xmm0, %xmm1		/* b = h[1] */
	vpsrldq		$8, %xmm2, %xmm3		/* d = h[3] */
	vpsrldq		$8, %xmm4, %xmm5		/* f = h[5] */
	vpsrldq		$8, %xmm6, %xmm7		/* h = h[7] */

	/* Load & byte-swap 128-byte block into ymm8..ymm11 */
	vmovdqu64	0(%rsi), %ymm8
	vmovdqu64	32(%rsi), %ymm9
	vmovdqu64	64(%rsi), %ymm10
	vmovdqu64	96(%rsi), %ymm11
	addq		$128, %rsi
	vpshufb		%ymm12, %ymm8, %ymm8
	vpshufb		%ymm12, %ymm9, %ymm9
	vpshufb		%ymm12, %ymm10, %ymm10
	vpshufb		%ymm12, %ymm11, %ymm11

	/* Rounds 0..15 (no schedule needed yet) */
	SHA512_EVEX_PREP_WK %ymm8, 0
	SHA512_EVEX_4ROUNDS_RUN %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7
	SHA512_EVEX_PREP_WK %ymm9, 32
	SHA512_EVEX_4ROUNDS_RUN %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3
	SHA512_EVEX_PREP_WK %ymm10, 64
	SHA512_EVEX_4ROUNDS_RUN %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7
	SHA512_EVEX_PREP_WK %ymm11, 96
	/* Overlap W[16..19] schedule with rounds 12..15! */
	SHA512_EVEX_4R_PIPELINED %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8, %ymm9, %ymm10, %ymm11, 128

	/* Rounds 16..63: 3 x 16-round fully pipelined blocks */
	.irp rbase, 128, 256, 384
	SHA512_EVEX_4R_PIPELINED %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7, %ymm9,  %ymm10, %ymm11, %ymm8,  (\rbase + 32)
	SHA512_EVEX_4R_PIPELINED %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3, %ymm10, %ymm11, %ymm8,  %ymm9,  (\rbase + 64)
	SHA512_EVEX_4R_PIPELINED %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7, %ymm11, %ymm8,  %ymm9,  %ymm10, (\rbase + 96)
	SHA512_EVEX_4R_PIPELINED %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8,  %ymm9,  %ymm10, %ymm11, (\rbase + 128)
	.endr

	/* Rounds 64..79: stop scheduling after W[76..79] is prepared */
	SHA512_EVEX_4R_PIPELINED %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7, %ymm9,  %ymm10, %ymm11, %ymm8,  544
	SHA512_EVEX_4R_PIPELINED %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3, %ymm10, %ymm11, %ymm8,  %ymm9,  576
	SHA512_EVEX_4R_PIPELINED %xmm0, %xmm1, %xmm2, %xmm3, %xmm4, %xmm5, %xmm6, %xmm7, %ymm11, %ymm8,  %ymm9,  %ymm10, 608
	SHA512_EVEX_4ROUNDS_RUN  %xmm4, %xmm5, %xmm6, %xmm7, %xmm0, %xmm1, %xmm2, %xmm3

	/* Repack [a,b,c,d] and [e,f,g,h] and accumulate into h[0..7] */
	vpunpcklqdq	%xmm1, %xmm0, %xmm0
	vpunpcklqdq	%xmm3, %xmm2, %xmm2
	vpunpcklqdq	%xmm5, %xmm4, %xmm4
	vpunpcklqdq	%xmm7, %xmm6, %xmm6
	vinserti64x2	$1, %xmm2, %ymm0, %ymm0
	vinserti64x2	$1, %xmm6, %ymm4, %ymm4
	vpaddq		%ymm0, %ymm24, %ymm24
	vpaddq		%ymm4, %ymm25, %ymm25

	decq		%rdx
	jnz		.Ls512_512_loop

	vmovdqu64	%ymm24, 0(%rdi)
	vmovdqu64	%ymm25, 32(%rdi)
	vzeroupper
.Ls512_512_done:
	ret
	.size hw_sha512_blocks_avx512_asm, .-hw_sha512_blocks_avx512_asm

/* ==========================================================================
 * AVX2 + BMI2 kernel: 4-wide YMM message schedule into stack WK[80] +
 * 8-way unrolled BMI2 rorx scalar compression rounds.
 * ========================================================================== */

.macro SHA512_AVX2_LOAD_SCHED w0, w1, w2, w3, outoff
	vperm2i128	$0x21, \w1, \w0, %ymm8
	vpalignr	$8, \w0, %ymm8, %ymm8
	vperm2i128	$0x21, \w3, \w2, %ymm9
	vpalignr	$8, \w2, %ymm9, %ymm9

	vpsrlq		$1, %ymm8, %ymm10
	vpsllq		$63, %ymm8, %ymm11
	vpor		%ymm11, %ymm10, %ymm10
	vpsrlq		$8, %ymm8, %ymm11
	vpsllq		$56, %ymm8, %ymm12
	vpor		%ymm12, %ymm11, %ymm11
	vpxor		%ymm11, %ymm10, %ymm10
	vpsrlq		$7, %ymm8, %ymm8
	vpxor		%ymm8, %ymm10, %ymm10

	vpaddq		%ymm9, \w0, \w0
	vpaddq		%ymm10, \w0, \w0

	vextracti128	$1, \w3, %xmm8
	vpsrlq		$19, %xmm8, %xmm10
	vpsllq		$45, %xmm8, %xmm11
	vpor		%xmm11, %xmm10, %xmm10
	vpsrlq		$61, %xmm8, %xmm11
	vpsllq		$3, %xmm8, %xmm12
	vpor		%xmm12, %xmm11, %xmm11
	vpxor		%xmm11, %xmm10, %xmm10
	vpsrlq		$6, %xmm8, %xmm8
	vpxor		%xmm8, %xmm10, %xmm10

	vextracti128	$0, \w0, %xmm9
	vpaddq		%xmm10, %xmm9, %xmm9

	vpsrlq		$19, %xmm9, %xmm10
	vpsllq		$45, %xmm9, %xmm11
	vpor		%xmm11, %xmm10, %xmm10
	vpsrlq		$61, %xmm9, %xmm11
	vpsllq		$3, %xmm9, %xmm12
	vpor		%xmm12, %xmm11, %xmm11
	vpxor		%xmm11, %xmm10, %xmm10
	vpsrlq		$6, %xmm9, %xmm8
	vpxor		%xmm8, %xmm10, %xmm10

	vextracti128	$1, \w0, %xmm11
	vpaddq		%xmm10, %xmm11, %xmm11
	vinserti128	$1, %xmm11, %ymm9, \w0

	vpaddq		\outoff(%rax), \w0, %ymm8
	vmovdqu		%ymm8, \outoff(%rsp)
.endm

.macro SHA512_RORX_ROUND a, b, c, d, e, f, g, h, wkoff
	addq		\wkoff(%rsp), \h		/* h += wk */
	movq		\f, %r10
	xorq		\g, %r10
	rorx		$14, \e, %r14
	rorx		$18, \e, %r15
	andq		\e, %r10
	xorq		\g, %r10			/* r10 = Ch(e, f, g) */
	addq		%r10, \h			/* h += Ch */
	rorx		$41, \e, %r11
	xorq		%r15, %r14
	xorq		%r11, %r14			/* r14 = s1(e) */
	rorx		$28, \a, %r10
	rorx		$34, \a, %r11
	addq		%r14, \h			/* h = T1 */
	addq		\h, \d				/* e_new = d + T1 */
	xorq		%r11, %r10
	rorx		$39, \a, %r11
	xorq		%r11, %r10			/* r10 = s0(a) */
	addq		%r10, \h			/* h = T1 + s0 */
	movq		\a, %r10
	orq		\b, %r10
	andq		\c, %r10
	movq		\a, %r11
	andq		\b, %r11
	orq		%r11, %r10			/* r10 = Maj(a, b, c) */
	addq		%r10, \h			/* a_new = T1 + s0 + Maj */
.endm

	.p2align 5
	.globl hw_sha512_blocks_avx2_asm
	.type hw_sha512_blocks_avx2_asm, @function
hw_sha512_blocks_avx2_asm:
	testq	%rdx, %rdx
	jz	.Ls512_256_ret

	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$680, %rsp
	movq	%rdi, 640(%rsp)
	movq	%rsi, 648(%rsp)
	movq	%rdx, 656(%rsp)

	vmovdqu	.Ls512_bswap(%rip), %ymm15
	leaq	.Ls512_k(%rip), %rax

	.p2align 5
.Ls512_256_loop:
	movq	648(%rsp), %rsi
	vmovdqu	0(%rsi), %ymm4
	vmovdqu	32(%rsi), %ymm5
	vmovdqu	64(%rsi), %ymm6
	vmovdqu	96(%rsi), %ymm7
	addq	$128, %rsi
	movq	%rsi, 648(%rsp)

	vpshufb	%ymm15, %ymm4, %ymm4
	vpshufb	%ymm15, %ymm5, %ymm5
	vpshufb	%ymm15, %ymm6, %ymm6
	vpshufb	%ymm15, %ymm7, %ymm7

	vpaddq	0(%rax), %ymm4, %ymm8
	vpaddq	32(%rax), %ymm5, %ymm9
	vpaddq	64(%rax), %ymm6, %ymm10
	vpaddq	96(%rax), %ymm7, %ymm11
	vmovdqu	%ymm8, 0(%rsp)
	vmovdqu	%ymm9, 32(%rsp)
	vmovdqu	%ymm10, 64(%rsp)
	vmovdqu	%ymm11, 96(%rsp)

	.irp rbase, 128, 256, 384, 512
	SHA512_AVX2_LOAD_SCHED %ymm4, %ymm5, %ymm6, %ymm7, (\rbase + 0)
	SHA512_AVX2_LOAD_SCHED %ymm5, %ymm6, %ymm7, %ymm4, (\rbase + 32)
	SHA512_AVX2_LOAD_SCHED %ymm6, %ymm7, %ymm4, %ymm5, (\rbase + 64)
	SHA512_AVX2_LOAD_SCHED %ymm7, %ymm4, %ymm5, %ymm6, (\rbase + 96)
	.endr

	movq	640(%rsp), %rbx
	movq	0(%rbx), %rcx
	movq	8(%rbx), %rdx
	movq	16(%rbx), %rsi
	movq	24(%rbx), %rdi
	movq	32(%rbx), %r8
	movq	40(%rbx), %r9
	movq	48(%rbx), %r12
	movq	56(%rbx), %r13

	xorl	%ebp, %ebp
.Ls512_256_rloop:
	SHA512_RORX_ROUND %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, 0
	SHA512_RORX_ROUND %r13, %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, 8
	SHA512_RORX_ROUND %r12, %r13, %rcx, %rdx, %rsi, %rdi, %r8, %r9, 16
	SHA512_RORX_ROUND %r9, %r12, %r13, %rcx, %rdx, %rsi, %rdi, %r8, 24
	SHA512_RORX_ROUND %r8, %r9, %r12, %r13, %rcx, %rdx, %rsi, %rdi, 32
	SHA512_RORX_ROUND %rdi, %r8, %r9, %r12, %r13, %rcx, %rdx, %rsi, 40
	SHA512_RORX_ROUND %rsi, %rdi, %r8, %r9, %r12, %r13, %rcx, %rdx, 48
	SHA512_RORX_ROUND %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, %rcx, 56
	addq	$64, %rsp
	incl	%ebp
	cmpl	$10, %ebp
	jb	.Ls512_256_rloop
	subq	$640, %rsp

	movq	640(%rsp), %rbx
	addq	%rcx, 0(%rbx)
	addq	%rdx, 8(%rbx)
	addq	%rsi, 16(%rbx)
	addq	%rdi, 24(%rbx)
	addq	%r8, 32(%rbx)
	addq	%r9, 40(%rbx)
	addq	%r12, 48(%rbx)
	addq	%r13, 56(%rbx)

	decq	656(%rsp)
	jnz	.Ls512_256_loop

	vzeroupper
	addq	$680, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
.Ls512_256_ret:
	ret
	.size hw_sha512_blocks_avx2_asm, .-hw_sha512_blocks_avx2_asm

	.section .rodata
	.p2align 5
.Ls512_bswap:
	.byte 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8
	.byte 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8

	.p2align 5
.Ls512_k:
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

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */

#if defined(__ELF__)
	.section .note.GNU-stack,"",@progbits
#endif
