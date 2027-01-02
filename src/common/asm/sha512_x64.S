/*
 * src/common/asm/sha512_x64.S - Hybrid AVX-512VL/AVX2 + BMI2 SHA-512 compression kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_sha512_blocks_avx512_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *   void hw_sha512_blocks_avx2_asm(uint64_t h[8], const uint8_t *data, size_t blocks);
 *
 * Design:
 *   On Zen 4, EVEX vprorq has 2-cycle latency whereas GPR BMI2 rorx has 1-cycle latency and
 *   4/cycle throughput across the integer ALU pipes, completely separate from the FP/SIMD pipes.
 *   We run the 4-wide YMM message schedule (W[i..i+3] + K[i..i+3]) on the SIMD unit in parallel
 *   with pipelined BMI2 rorx scalar rounds on the integer ALU unit, feeding WK through a 256-byte
 *   (4 cache-line) L1D stack ring buffer instead of a 640-byte linear buffer.
 *   Both kernels preserve .note.GNU-stack PROGBITS and exit with vzeroupper.
 *
 * Caller must verify CPU features via CPUID/XGETBV before calling:
 *   - avx512: AVX-512F + AVX-512VL + AVX-512BW (and BMI2 on x86-64 AVX-512 parts)
 *   - avx2:   AVX2 + BMI2
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* ==========================================================================
 * Shared BMI2 rorx round macro (classic OpenSSL BMI2 pattern).
 *
 * Invariants on entry:
 *   %rax = b ^ c
 *   %rsp = WK ring buffer (256 bytes = 32 qwords, 16-byte aligned)
 * Clobbers: %rax, %r10, %r11, %r14, %r15.
 * Updates: d <- e_new, h <- a_new, %rax <- a ^ b.
 * ========================================================================== */
.macro SHA512_RORX_ROUND a, b, c, d, e, f, g, h, wkoff
	addq	\wkoff(%rsp), \h			/* h = h + wk */
	movq	\f, %r11
	xorq	\g, %r11			/* f ^ g */
	andq	\e, %r11			/* e & (f^g) */
	xorq	\g, %r11			/* Ch(e,f,g) */
	addq	%r11, \h			/* h + wk + Ch */
	rorx	$14, \e, %r14
	rorx	$18, \e, %r15
	rorx	$41, \e, %r11
	xorq	%r15, %r14
	xorq	%r11, %r14			/* s1(e) */
	addq	%r14, \h			/* T1 */
	addq	\h, \d				/* e_new = d + T1 */
	movq	\a, %r10
	xorq	\b, %r10			/* a ^ b (also next round's b^c) */
	andq	%r10, %rax			/* (a^b) & (b^c) */
	xorq	\b, %rax			/* Maj(a,b,c) */
	addq	%rax, \h			/* T1 + Maj */
	movq	%r10, %rax			/* next round: b^c = a^b */
	rorx	$28, \a, %r14
	rorx	$34, \a, %r15
	rorx	$39, \a, %r11
	xorq	%r15, %r14
	xorq	%r11, %r14			/* s0(a) */
	addq	%r14, \h			/* a_new = T1 + Maj + s0 */
.endm

/* Run 4 consecutive rounds at ring offsets (base+0 .. base+24) & 255. */
.macro SHA512_RORX_4R a, b, c, d, e, f, g, h, base
	SHA512_RORX_ROUND \a, \b, \c, \d, \e, \f, \g, \h, ((\base + 0) & 255)
	SHA512_RORX_ROUND \h, \a, \b, \c, \d, \e, \f, \g, ((\base + 8) & 255)
	SHA512_RORX_ROUND \g, \h, \a, \b, \c, \d, \e, \f, ((\base + 16) & 255)
	SHA512_RORX_ROUND \f, \g, \h, \a, \b, \c, \d, \e, ((\base + 24) & 255)
.endm

/* ==========================================================================
 * AVX-512VL hybrid kernel: YMM-EVEX 4-wide message schedule (valignq, vprorq,
 * vpternlogq) interleaved inside the BMI2 rorx integer rounds.
 *
 * Schedule for W[k..k+3] runs during rounds (k-16)..(k-13), so every WK word
 * is written to the 256-byte ring buffer 16 rounds (~80-95 cycles) before use.
 * ========================================================================== */

.macro SHA512_EVEX_4R_INTERLEAVED a, b, c, d, e, f, g, h, rbase, w0, w1, w2, w3, w0x, outoff
	/* Round 0 + s0(W[i-15..i-12]) + W[i-16] + W[i-7] */
	valignq		$1, \w0, \w1, %ymm8
	valignq		$1, \w2, \w3, %ymm9
	SHA512_RORX_ROUND \a, \b, \c, \d, \e, \f, \g, \h, ((\rbase + 0) & 255)
	vprorq		$1, %ymm8, %ymm10
	vprorq		$8, %ymm8, %ymm11
	vpsrlq		$7, %ymm8, %ymm8
	vpternlogq	$0x96, %ymm10, %ymm11, %ymm8	/* s0 */
	vpaddq		%ymm9, \w0, \w0
	vpaddq		%ymm8, \w0, \w0

	/* Round 1 + s1(W[i-2], W[i-1]) -> [W[i], W[i+1]] */
	vextracti64x2	$1, \w3, %xmm10
	SHA512_RORX_ROUND \h, \a, \b, \c, \d, \e, \f, \g, ((\rbase + 8) & 255)
	vprorq		$19, %xmm10, %xmm11
	vprorq		$61, %xmm10, %xmm12
	vpsrlq		$6, %xmm10, %xmm10
	vpternlogq	$0x96, %xmm11, %xmm12, %xmm10
	vextracti64x2	$1, \w0, %xmm9
	vpaddq		\w0x, %xmm10, %xmm10		/* [W[i], W[i+1]] */

	/* Round 2 + s1(W[i], W[i+1]) -> [W[i+2], W[i+3]] */
	SHA512_RORX_ROUND \g, \h, \a, \b, \c, \d, \e, \f, ((\rbase + 16) & 255)
	vprorq		$19, %xmm10, %xmm11
	vprorq		$61, %xmm10, %xmm12
	vpsrlq		$6, %xmm10, %xmm8
	vpternlogq	$0x96, %xmm11, %xmm12, %xmm8
	vpaddq		%xmm9, %xmm8, %xmm8		/* [W[i+2], W[i+3]] */
	vinserti64x2	$1, %xmm8, %ymm10, \w0

	/* Round 3 + add K and store WK[outoff..outoff+31] into ring slot */
	vpaddq		(.Ls512_k + \outoff)(%rip), \w0, %ymm8
	SHA512_RORX_ROUND \f, \g, \h, \a, \b, \c, \d, \e, ((\rbase + 24) & 255)
	vmovdqu64	%ymm8, (\outoff & 255)(%rsp)
.endm

	.p2align 5
	.globl hw_sha512_blocks_avx512_asm
	.type hw_sha512_blocks_avx512_asm, @function
hw_sha512_blocks_avx512_asm:
	testq	%rdx, %rdx
	jz	.Ls512_512_done

	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$280, %rsp
	movq	%rdi, 256(%rsp)
	movq	%rsi, 264(%rsp)
	movq	%rdx, 272(%rsp)

	vmovdqa64	.Ls512_bswap(%rip), %ymm15

	/* Load initial state h[0..7] once into GPRs across multi-block loops */
	movq	0(%rdi), %rcx			/* a */
	movq	8(%rdi), %rdx			/* b */
	movq	16(%rdi), %rsi			/* c */
	movq	24(%rdi), %rdi			/* d */
	movq	256(%rsp), %rbx
	movq	32(%rbx), %r8			/* e */
	movq	40(%rbx), %r9			/* f */
	movq	48(%rbx), %r12			/* g */
	movq	56(%rbx), %r13			/* h */

	.p2align 5
.Ls512_512_loop:
	movq	264(%rsp), %rax
	vmovdqu64	0(%rax), %ymm4
	vmovdqu64	32(%rax), %ymm5
	vmovdqu64	64(%rax), %ymm6
	vmovdqu64	96(%rax), %ymm7
	addq		$128, %rax
	movq		%rax, 264(%rsp)

	vpshufb		%ymm15, %ymm4, %ymm4
	vpshufb		%ymm15, %ymm5, %ymm5
	vpshufb		%ymm15, %ymm6, %ymm6
	vpshufb		%ymm15, %ymm7, %ymm7

	vpaddq		(.Ls512_k + 0)(%rip), %ymm4, %ymm8
	vpaddq		(.Ls512_k + 32)(%rip), %ymm5, %ymm9
	vpaddq		(.Ls512_k + 64)(%rip), %ymm6, %ymm10
	vpaddq		(.Ls512_k + 96)(%rip), %ymm7, %ymm11
	vmovdqu64	%ymm8, 0(%rsp)
	vmovdqu64	%ymm9, 32(%rsp)
	vmovdqu64	%ymm10, 64(%rsp)
	vmovdqu64	%ymm11, 96(%rsp)

	/* Initialize round invariant: %rax = b ^ c */
	movq	%rdx, %rax
	xorq	%rsi, %rax

	/* Rounds 0..63 overlapped with schedule for W[16..79] (16 rounds ahead) */
	.irp rbase, 0, 128, 256, 384
	SHA512_EVEX_4R_INTERLEAVED %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, (\rbase + 0),  %ymm4, %ymm5, %ymm6, %ymm7, %xmm4, (\rbase + 128)
	SHA512_EVEX_4R_INTERLEAVED %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, (\rbase + 32), %ymm5, %ymm6, %ymm7, %ymm4, %xmm5, (\rbase + 160)
	SHA512_EVEX_4R_INTERLEAVED %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, (\rbase + 64), %ymm6, %ymm7, %ymm4, %ymm5, %xmm6, (\rbase + 192)
	SHA512_EVEX_4R_INTERLEAVED %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, (\rbase + 96), %ymm7, %ymm4, %ymm5, %ymm6, %xmm7, (\rbase + 224)
	.endr

	/* Rounds 64..79: consume final precomputed WK[64..79] */
	SHA512_RORX_4R %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, 512
	SHA512_RORX_4R %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, 544
	SHA512_RORX_4R %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, 576
	SHA512_RORX_4R %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, 608

	movq	256(%rsp), %rbx
	addq	0(%rbx), %rcx
	addq	8(%rbx), %rdx
	addq	16(%rbx), %rsi
	addq	24(%rbx), %rdi
	addq	32(%rbx), %r8
	addq	40(%rbx), %r9
	addq	48(%rbx), %r12
	addq	56(%rbx), %r13
	movq	%rcx, 0(%rbx)
	movq	%rdx, 8(%rbx)
	movq	%rsi, 16(%rbx)
	movq	%rdi, 24(%rbx)
	movq	%r8, 32(%rbx)
	movq	%r9, 40(%rbx)
	movq	%r12, 48(%rbx)
	movq	%r13, 56(%rbx)

	decq	272(%rsp)
	jnz	.Ls512_512_loop

	vzeroupper
	addq	$280, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
.Ls512_512_done:
	ret
	.size hw_sha512_blocks_avx512_asm, .-hw_sha512_blocks_avx512_asm

/* ==========================================================================
 * AVX2 + BMI2 hybrid kernel: 4-wide YMM message schedule interleaved inside
 * the same pipelined BMI2 rorx integer rounds.
 * ========================================================================== */

.macro SHA512_AVX2_4R_INTERLEAVED a, b, c, d, e, f, g, h, rbase, w0, w1, w2, w3, outoff
	/* Round 0 + s0(W[i-15..i-12]) + W[i-16] + W[i-7] */
	vperm2i128	$0x21, \w1, \w0, %ymm8
	vpalignr	$8, \w0, %ymm8, %ymm8
	vperm2i128	$0x21, \w3, \w2, %ymm9
	vpalignr	$8, \w2, %ymm9, %ymm9
	SHA512_RORX_ROUND \a, \b, \c, \d, \e, \f, \g, \h, ((\rbase + 0) & 255)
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

	/* Round 1 + s1(W[i-2], W[i-1]) -> [W[i], W[i+1]] */
	vextracti128	$1, \w3, %xmm8
	SHA512_RORX_ROUND \h, \a, \b, \c, \d, \e, \f, \g, ((\rbase + 8) & 255)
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

	/* Round 2 + s1(W[i], W[i+1]) -> [W[i+2], W[i+3]] */
	SHA512_RORX_ROUND \g, \h, \a, \b, \c, \d, \e, \f, ((\rbase + 16) & 255)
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

	/* Round 3 + add K and store WK[outoff..outoff+31] into ring slot */
	vpaddq		(.Ls512_k + \outoff)(%rip), \w0, %ymm8
	SHA512_RORX_ROUND \f, \g, \h, \a, \b, \c, \d, \e, ((\rbase + 24) & 255)
	vmovdqu		%ymm8, (\outoff & 255)(%rsp)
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
	subq	$280, %rsp
	movq	%rdi, 256(%rsp)
	movq	%rsi, 264(%rsp)
	movq	%rdx, 272(%rsp)

	vmovdqu	.Ls512_bswap(%rip), %ymm15

	movq	0(%rdi), %rcx
	movq	8(%rdi), %rdx
	movq	16(%rdi), %rsi
	movq	24(%rdi), %rdi
	movq	256(%rsp), %rbx
	movq	32(%rbx), %r8
	movq	40(%rbx), %r9
	movq	48(%rbx), %r12
	movq	56(%rbx), %r13

	.p2align 5
.Ls512_256_loop:
	movq	264(%rsp), %rax
	vmovdqu	0(%rax), %ymm4
	vmovdqu	32(%rax), %ymm5
	vmovdqu	64(%rax), %ymm6
	vmovdqu	96(%rax), %ymm7
	addq	$128, %rax
	movq	%rax, 264(%rsp)

	vpshufb	%ymm15, %ymm4, %ymm4
	vpshufb	%ymm15, %ymm5, %ymm5
	vpshufb	%ymm15, %ymm6, %ymm6
	vpshufb	%ymm15, %ymm7, %ymm7

	vpaddq	(.Ls512_k + 0)(%rip), %ymm4, %ymm8
	vpaddq	(.Ls512_k + 32)(%rip), %ymm5, %ymm9
	vpaddq	(.Ls512_k + 64)(%rip), %ymm6, %ymm10
	vpaddq	(.Ls512_k + 96)(%rip), %ymm7, %ymm11
	vmovdqu	%ymm8, 0(%rsp)
	vmovdqu	%ymm9, 32(%rsp)
	vmovdqu	%ymm10, 64(%rsp)
	vmovdqu	%ymm11, 96(%rsp)

	movq	%rdx, %rax
	xorq	%rsi, %rax

	.irp rbase, 0, 128, 256, 384
	SHA512_AVX2_4R_INTERLEAVED %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, (\rbase + 0),  %ymm4, %ymm5, %ymm6, %ymm7, (\rbase + 128)
	SHA512_AVX2_4R_INTERLEAVED %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, (\rbase + 32), %ymm5, %ymm6, %ymm7, %ymm4, (\rbase + 160)
	SHA512_AVX2_4R_INTERLEAVED %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, (\rbase + 64), %ymm6, %ymm7, %ymm4, %ymm5, (\rbase + 192)
	SHA512_AVX2_4R_INTERLEAVED %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, (\rbase + 96), %ymm7, %ymm4, %ymm5, %ymm6, (\rbase + 224)
	.endr

	SHA512_RORX_4R %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, 512
	SHA512_RORX_4R %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, 544
	SHA512_RORX_4R %rcx, %rdx, %rsi, %rdi, %r8, %r9, %r12, %r13, 576
	SHA512_RORX_4R %r8,  %r9,  %r12, %r13, %rcx, %rdx, %rsi, %rdi, 608

	movq	256(%rsp), %rbx
	addq	0(%rbx), %rcx
	addq	8(%rbx), %rdx
	addq	16(%rbx), %rsi
	addq	24(%rbx), %rdi
	addq	32(%rbx), %r8
	addq	40(%rbx), %r9
	addq	48(%rbx), %r12
	addq	56(%rbx), %r13
	movq	%rcx, 0(%rbx)
	movq	%rdx, 8(%rbx)
	movq	%rsi, 16(%rbx)
	movq	%rdi, 24(%rbx)
	movq	%r8, 32(%rbx)
	movq	%r9, 40(%rbx)
	movq	%r12, 48(%rbx)
	movq	%r13, 56(%rbx)

	decq	272(%rsp)
	jnz	.Ls512_256_loop

	vzeroupper
	addq	$280, %rsp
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
