/*
 * src/common/asm/ws_unmask_x64.S - AVX-512F and AVX2 WebSocket mask/unmask kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_ws_mask_avx512bw_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
 *   void hw_ws_mask_avx512_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
 *   void hw_ws_mask_avx2_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
 *
 * m32 is already rotated to match offset & 3. dst and src are either identical (in-place)
 * or non-overlapping. Only caller-saved registers are clobbered; no stack frame is used.
 */
#if defined(__x86_64__) && defined(__linux__) && !defined(HW_NO_ASM)

	.text

/* --------------------------------------------------------------------------
 * void hw_ws_mask_avx512bw_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32)
 *   %rdi = dst, %rsi = src, %rdx = len, %ecx = m32
 * AVX-512F+BW kernel: 64B/lane unrolled 256B loop + single masked vmovdqu8 tail
 * for 1..63 remaining bytes (zero overread/overwrite, safe for in-place and copy).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.global hw_ws_mask_avx512bw_asm
	.type hw_ws_mask_avx512bw_asm, @function
hw_ws_mask_avx512bw_asm:
	testq	%rdx, %rdx
	jz	.L512bw_ret_plain

	cmpq	$64, %rdx
	jb	.L512bw_small

	cmpq	$128, %rdx
	jbe	.L512bw_64_128

	vpbroadcastd %ecx, %zmm0
	testb	$63, %dil
	jz	.L512bw_aligned

	cmpq	$1024, %rdx
	jb	.L512bw_unaligned

	/* Peel unaligned dst (>= 1024 B) to a 64-byte boundary. */
	testb	$1, %dil
	jz	.L512bw_p2
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	incq	%rsi
	incq	%rdi
	decq	%rdx
	rorl	$8, %ecx

.L512bw_p2:
	testb	$2, %dil
	jz	.L512bw_p4
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	subq	$2, %rdx
	rorl	$16, %ecx

.L512bw_p4:
	vpbroadcastd %ecx, %zmm0
	testb	$4, %dil
	jz	.L512bw_p8
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
	subq	$4, %rdx

.L512bw_p8:
	testb	$8, %dil
	jz	.L512bw_p16
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
	subq	$8, %rdx

.L512bw_p16:
	testb	$16, %dil
	jz	.L512bw_p32
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqa	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
	subq	$16, %rdx

.L512bw_p32:
	testb	$32, %dil
	jz	.L512bw_aligned
	vmovdqu	(%rsi), %ymm1
	vpxor	%ymm0, %ymm1, %ymm1
	vmovdqa	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
	subq	$32, %rdx

.L512bw_aligned:
	/* For very large out-of-place buffers (> L3 = 32 MiB on Zen 4), streaming stores
	 * avoid DRAM RFO write-allocate. Smaller buffers stay hot in L2/L3 (2.5x faster). */
	cmpq	$33554432, %rdx
	jb	.L512bw_aligned_t
	cmpq	%rsi, %rdi
	je	.L512bw_aligned_t
	/* Avoid NT if src and dst might overlap within [dst, dst+len). */
	movq	%rdi, %rax
	subq	%rsi, %rax
	cmpq	%rdx, %rax
	jb	.L512bw_aligned_t
	movq	%rsi, %rax
	subq	%rdi, %rax
	cmpq	%rdx, %rax
	jb	.L512bw_aligned_t

	.p2align 5
.L512bw_loop256_nt:
	vpxorq	(%rsi), %zmm0, %zmm1
	vpxorq	64(%rsi), %zmm0, %zmm2
	vpxorq	128(%rsi), %zmm0, %zmm3
	vpxorq	192(%rsi), %zmm0, %zmm4
	vmovntdq %zmm1, (%rdi)
	vmovntdq %zmm2, 64(%rdi)
	vmovntdq %zmm3, 128(%rdi)
	vmovntdq %zmm4, 192(%rdi)
	addq	$256, %rsi
	addq	$256, %rdi
	subq	$256, %rdx
	cmpq	$256, %rdx
	jae	.L512bw_loop256_nt
	sfence
	jmp	.L512bw_aligned64

.L512bw_aligned_t:
	cmpq	$256, %rdx
	jb	.L512bw_aligned64

	.p2align 5
.L512bw_loop256:
	vpxorq	(%rsi), %zmm0, %zmm1
	vpxorq	64(%rsi), %zmm0, %zmm2
	vpxorq	128(%rsi), %zmm0, %zmm3
	vpxorq	192(%rsi), %zmm0, %zmm4
	vmovdqa64 %zmm1, (%rdi)
	vmovdqa64 %zmm2, 64(%rdi)
	vmovdqa64 %zmm3, 128(%rdi)
	vmovdqa64 %zmm4, 192(%rdi)
	addq	$256, %rsi
	addq	$256, %rdi
	subq	$256, %rdx
	cmpq	$256, %rdx
	jae	.L512bw_loop256

.L512bw_aligned64:
	cmpq	$64, %rdx
	jb	.L512bw_tail
	.p2align 4
.L512bw_loop64a:
	vpxorq	(%rsi), %zmm0, %zmm1
	vmovdqa64 %zmm1, (%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	subq	$64, %rdx
	cmpq	$64, %rdx
	jae	.L512bw_loop64a
	jmp	.L512bw_tail

.L512bw_unaligned:
	cmpq	$256, %rdx
	jb	.L512bw_loop64u
	.p2align 5
.L512bw_loop256u:
	vpxorq	(%rsi), %zmm0, %zmm1
	vpxorq	64(%rsi), %zmm0, %zmm2
	vpxorq	128(%rsi), %zmm0, %zmm3
	vpxorq	192(%rsi), %zmm0, %zmm4
	vmovdqu64 %zmm1, (%rdi)
	vmovdqu64 %zmm2, 64(%rdi)
	vmovdqu64 %zmm3, 128(%rdi)
	vmovdqu64 %zmm4, 192(%rdi)
	addq	$256, %rsi
	addq	$256, %rdi
	subq	$256, %rdx
	cmpq	$256, %rdx
	jae	.L512bw_loop256u
	cmpq	$64, %rdx
	jb	.L512bw_tail
	.p2align 4
.L512bw_loop64u:
	vpxorq	(%rsi), %zmm0, %zmm1
	vmovdqu64 %zmm1, (%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	subq	$64, %rdx
	cmpq	$64, %rdx
	jae	.L512bw_loop64u

.L512bw_tail:
	testq	%rdx, %rdx
	jz	.L512bw_done
	/* Use unmasked load/XOR/store tail to avoid masked vmovdqu8 STLF stalls. */
	testb	$32, %dl
	jz	.L512bw_t16
	vmovdqu	(%rsi), %ymm1
	vpxor	%ymm0, %ymm1, %ymm1
	vmovdqu	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
.L512bw_t16:
	testb	$16, %dl
	jz	.L512bw_t8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
.L512bw_t8:
	testb	$8, %dl
	jz	.L512bw_t4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
.L512bw_t4:
	testb	$4, %dl
	jz	.L512bw_t2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
.L512bw_t2:
	testb	$2, %dl
	jz	.L512bw_t1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx
.L512bw_t1:
	testb	$1, %dl
	jz	.L512bw_done
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)

.L512bw_done:
	vzeroupper
.L512bw_ret_plain:
	ret

	.p2align 4
.L512bw_64_128:
	cmpq	%rsi, %rdi
	je	.L512bw_64_128_inp
	/* Out-of-place 64..128B: overlapping 2-ZMM (zero STLF stall, 1.3ns on Zen 4). */
	vpbroadcastd %ecx, %zmm0
	movl	%ecx, %r8d
	movl	%edx, %ecx
	andl	$3, %ecx
	shll	$3, %ecx
	rorl	%cl, %r8d
	vpbroadcastd %r8d, %zmm3
	vmovdqu64 (%rsi), %zmm1
	vmovdqu64 -64(%rsi, %rdx), %zmm2
	vpxorq	%zmm0, %zmm1, %zmm1
	vpxorq	%zmm3, %zmm2, %zmm2
	vmovdqu64 %zmm1, (%rdi)
	vmovdqu64 %zmm2, -64(%rdi, %rdx)
	vzeroupper
	ret

.L512bw_64_128_inp:
	/* In-place 64..128B: non-overlapping stores avoid partial STLF stalls. */
	vpbroadcastd %ecx, %zmm0
	vmovdqu64 (%rsi), %zmm1
	vpxorq	%zmm0, %zmm1, %zmm1
	vmovdqu64 %zmm1, (%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	subq	$64, %rdx
	jz	.L512bw_done
	cmpq	$64, %rdx
	jne	.L512bw_tail
	vmovdqu64 (%rsi), %zmm1
	vpxorq	%zmm0, %zmm1, %zmm1
	vmovdqu64 %zmm1, (%rdi)
	vzeroupper
	ret

	.p2align 4
.L512bw_small:
	/* len < 64: out-of-place uses single masked vmovdqu8 (1.05 ns unloaded, zero STLF stall);
	 * in-place uses non-overlapping XMM/scalar ladder to avoid masked-store STLF stall. */
	cmpq	%rsi, %rdi
	je	.L512bw_small_inp
	vpbroadcastd %ecx, %zmm0
	movl	$64, %ecx
	subl	%edx, %ecx
	movq	$-1, %rax
	shrq	%cl, %rax
	kmovq	%rax, %k1
	vmovdqu8 (%rsi), %zmm1{%k1}{z}
	vpxorq	%zmm0, %zmm1, %zmm1
	vmovdqu8 %zmm1, (%rdi){%k1}
	vzeroupper
	ret

.L512bw_small_inp:
	vmovd	%ecx, %xmm0
	vpshufd	$0, %xmm0, %xmm0
	testb	$32, %dl
	jz	.L512bw_si16
	vmovdqu	(%rsi), %xmm1
	vmovdqu	16(%rsi), %xmm2
	vpxor	%xmm0, %xmm1, %xmm1
	vpxor	%xmm0, %xmm2, %xmm2
	vmovdqu	%xmm1, (%rdi)
	vmovdqu	%xmm2, 16(%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
.L512bw_si16:
	testb	$16, %dl
	jz	.L512bw_si8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
.L512bw_si8:
	testb	$8, %dl
	jz	.L512bw_si4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
.L512bw_si4:
	testb	$4, %dl
	jz	.L512bw_si2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
.L512bw_si2:
	testb	$2, %dl
	jz	.L512bw_si1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx
.L512bw_si1:
	testb	$1, %dl
	jz	.L512bw_ret_plain
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	ret
	.size hw_ws_mask_avx512bw_asm, .-hw_ws_mask_avx512bw_asm

/* --------------------------------------------------------------------------
 * void hw_ws_mask_avx512_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32)
 *   %rdi = dst, %rsi = src, %rdx = len, %ecx = m32
 * Uses only AVX-512F (+ AVX/SSE2 for narrow peels and tails).
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_ws_mask_avx512_asm
	.type hw_ws_mask_avx512_asm, @function
hw_ws_mask_avx512_asm:
	testq	%rdx, %rdx
	jz	.L512_ret_plain

	cmpq	$64, %rdx
	jb	.L512_small

	vpbroadcastd %ecx, %zmm0
	testb	$63, %dil
	jz	.L512_aligned

	cmpq	$1024, %rdx
	jb	.L512_unaligned

	/* Peel unaligned dst (>= 1024 B) to a 64-byte boundary so hot-loop stores are aligned
	 * (and loads too for the in-place unmask path). Rotate m32 on 1- and 2-byte peels. */
	testb	$1, %dil
	jz	.L512_p2
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	incq	%rsi
	incq	%rdi
	decq	%rdx
	rorl	$8, %ecx

.L512_p2:
	testb	$2, %dil
	jz	.L512_p4
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	subq	$2, %rdx
	rorl	$16, %ecx

.L512_p4:
	vpbroadcastd %ecx, %zmm0
	testb	$4, %dil
	jz	.L512_p8
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
	subq	$4, %rdx

.L512_p8:
	testb	$8, %dil
	jz	.L512_p16
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
	subq	$8, %rdx

.L512_p16:
	testb	$16, %dil
	jz	.L512_p32
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqa	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
	subq	$16, %rdx

.L512_p32:
	testb	$32, %dil
	jz	.L512_aligned
	vmovdqu	(%rsi), %ymm1
	vpxor	%ymm0, %ymm1, %ymm1
	vmovdqa	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
	subq	$32, %rdx

.L512_aligned:
	cmpq	$256, %rdx
	jb	.L512_aligned64

	.p2align 4
.L512_loop256:
	vpxorq	(%rsi), %zmm0, %zmm1
	vpxorq	64(%rsi), %zmm0, %zmm2
	vpxorq	128(%rsi), %zmm0, %zmm3
	vpxorq	192(%rsi), %zmm0, %zmm4
	vmovdqa64 %zmm1, (%rdi)
	vmovdqa64 %zmm2, 64(%rdi)
	vmovdqa64 %zmm3, 128(%rdi)
	vmovdqa64 %zmm4, 192(%rdi)
	addq	$256, %rsi
	addq	$256, %rdi
	subq	$256, %rdx
	cmpq	$256, %rdx
	jae	.L512_loop256

.L512_aligned64:
	cmpq	$64, %rdx
	jb	.L512_tail63
	.p2align 4
.L512_loop64a:
	vpxorq	(%rsi), %zmm0, %zmm1
	vmovdqa64 %zmm1, (%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	subq	$64, %rdx
	cmpq	$64, %rdx
	jae	.L512_loop64a
	jmp	.L512_tail63

.L512_unaligned:
	cmpq	$256, %rdx
	jb	.L512_loop64u
	.p2align 4
.L512_loop256u:
	vpxorq	(%rsi), %zmm0, %zmm1
	vpxorq	64(%rsi), %zmm0, %zmm2
	vpxorq	128(%rsi), %zmm0, %zmm3
	vpxorq	192(%rsi), %zmm0, %zmm4
	vmovdqu64 %zmm1, (%rdi)
	vmovdqu64 %zmm2, 64(%rdi)
	vmovdqu64 %zmm3, 128(%rdi)
	vmovdqu64 %zmm4, 192(%rdi)
	addq	$256, %rsi
	addq	$256, %rdi
	subq	$256, %rdx
	cmpq	$256, %rdx
	jae	.L512_loop256u
	cmpq	$64, %rdx
	jb	.L512_tail63
	.p2align 4
.L512_loop64u:
	vpxorq	(%rsi), %zmm0, %zmm1
	vmovdqu64 %zmm1, (%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	subq	$64, %rdx
	cmpq	$64, %rdx
	jae	.L512_loop64u

.L512_tail63:
	/* %rdx < 64; handle 32/16/8/4/2/1 non-overlapping chunks. */
	testb	$32, %dl
	jz	.L512_t16
	vmovdqu	(%rsi), %ymm1
	vpxor	%ymm0, %ymm1, %ymm1
	vmovdqu	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi

.L512_t16:
	testb	$16, %dl
	jz	.L512_t8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi

.L512_t8:
	testb	$8, %dl
	jz	.L512_t4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi

.L512_t4:
	testb	$4, %dl
	jz	.L512_t2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi

.L512_t2:
	testb	$2, %dl
	jz	.L512_t1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx

.L512_t1:
	testb	$1, %dl
	jz	.L512_done
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)

.L512_done:
	vzeroupper
.L512_ret_plain:
	ret

.L512_small:
	/* len < 64: stay on 128-bit XMM/scalar so vzeroupper is avoided on short frames. */
	vmovd	%ecx, %xmm0
	vpshufd	$0, %xmm0, %xmm0
	testb	$32, %dl
	jz	.L512_s16
	vmovdqu	(%rsi), %xmm1
	vmovdqu	16(%rsi), %xmm2
	vpxor	%xmm0, %xmm1, %xmm1
	vpxor	%xmm0, %xmm2, %xmm2
	vmovdqu	%xmm1, (%rdi)
	vmovdqu	%xmm2, 16(%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
.L512_s16:
	testb	$16, %dl
	jz	.L512_s8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
.L512_s8:
	testb	$8, %dl
	jz	.L512_s4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
.L512_s4:
	testb	$4, %dl
	jz	.L512_s2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
.L512_s2:
	testb	$2, %dl
	jz	.L512_s1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx
.L512_s1:
	testb	$1, %dl
	jz	.L512_ret_plain
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	ret
	.size hw_ws_mask_avx512_asm, .-hw_ws_mask_avx512_asm

/* --------------------------------------------------------------------------
 * void hw_ws_mask_avx2_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32)
 *   %rdi = dst, %rsi = src, %rdx = len, %ecx = m32
 * Uses only AVX2 (+ AVX/SSE2 for narrow peels and tails).
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_ws_mask_avx2_asm
	.type hw_ws_mask_avx2_asm, @function
hw_ws_mask_avx2_asm:
	testq	%rdx, %rdx
	jz	.L256_ret_plain

	cmpq	$64, %rdx
	jb	.L256_small

	vmovd	%ecx, %xmm0
	vpbroadcastd %xmm0, %ymm0
	testb	$31, %dil
	jz	.L256_aligned

	cmpq	$512, %rdx
	jb	.L256_unaligned

	/* Peel unaligned dst (>= 512 B) to a 32-byte boundary for aligned YMM stores. */
	testb	$1, %dil
	jz	.L256_p2
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	incq	%rsi
	incq	%rdi
	decq	%rdx
	rorl	$8, %ecx

.L256_p2:
	testb	$2, %dil
	jz	.L256_p4
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	subq	$2, %rdx
	rorl	$16, %ecx

.L256_p4:
	vmovd	%ecx, %xmm0
	vpbroadcastd %xmm0, %ymm0
	testb	$4, %dil
	jz	.L256_p8
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
	subq	$4, %rdx

.L256_p8:
	testb	$8, %dil
	jz	.L256_p16
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
	subq	$8, %rdx

.L256_p16:
	testb	$16, %dil
	jz	.L256_aligned
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqa	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
	subq	$16, %rdx

.L256_aligned:
	cmpq	$128, %rdx
	jb	.L256_aligned32

	.p2align 4
.L256_loop128:
	vpxor	(%rsi), %ymm0, %ymm1
	vpxor	32(%rsi), %ymm0, %ymm2
	vpxor	64(%rsi), %ymm0, %ymm3
	vpxor	96(%rsi), %ymm0, %ymm4
	vmovdqa	%ymm1, (%rdi)
	vmovdqa	%ymm2, 32(%rdi)
	vmovdqa	%ymm3, 64(%rdi)
	vmovdqa	%ymm4, 96(%rdi)
	addq	$128, %rsi
	addq	$128, %rdi
	subq	$128, %rdx
	cmpq	$128, %rdx
	jae	.L256_loop128

.L256_aligned32:
	cmpq	$32, %rdx
	jb	.L256_tail31
	.p2align 4
.L256_loop32a:
	vpxor	(%rsi), %ymm0, %ymm1
	vmovdqa	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
	subq	$32, %rdx
	cmpq	$32, %rdx
	jae	.L256_loop32a
	jmp	.L256_tail31

.L256_unaligned:
	cmpq	$128, %rdx
	jb	.L256_loop32u
	.p2align 4
.L256_loop128u:
	vpxor	(%rsi), %ymm0, %ymm1
	vpxor	32(%rsi), %ymm0, %ymm2
	vpxor	64(%rsi), %ymm0, %ymm3
	vpxor	96(%rsi), %ymm0, %ymm4
	vmovdqu	%ymm1, (%rdi)
	vmovdqu	%ymm2, 32(%rdi)
	vmovdqu	%ymm3, 64(%rdi)
	vmovdqu	%ymm4, 96(%rdi)
	addq	$128, %rsi
	addq	$128, %rdi
	subq	$128, %rdx
	cmpq	$128, %rdx
	jae	.L256_loop128u
	cmpq	$32, %rdx
	jb	.L256_tail31
	.p2align 4
.L256_loop32u:
	vpxor	(%rsi), %ymm0, %ymm1
	vmovdqu	%ymm1, (%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
	subq	$32, %rdx
	cmpq	$32, %rdx
	jae	.L256_loop32u

.L256_tail31:
	testb	$16, %dl
	jz	.L256_t8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi

.L256_t8:
	testb	$8, %dl
	jz	.L256_t4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi

.L256_t4:
	testb	$4, %dl
	jz	.L256_t2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi

.L256_t2:
	testb	$2, %dl
	jz	.L256_t1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx

.L256_t1:
	testb	$1, %dl
	jz	.L256_done
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)

.L256_done:
	vzeroupper
.L256_ret_plain:
	ret

.L256_small:
	vmovd	%ecx, %xmm0
	vpshufd	$0, %xmm0, %xmm0
	testb	$32, %dl
	jz	.L256_s16
	vmovdqu	(%rsi), %xmm1
	vmovdqu	16(%rsi), %xmm2
	vpxor	%xmm0, %xmm1, %xmm1
	vpxor	%xmm0, %xmm2, %xmm2
	vmovdqu	%xmm1, (%rdi)
	vmovdqu	%xmm2, 16(%rdi)
	addq	$32, %rsi
	addq	$32, %rdi
.L256_s16:
	testb	$16, %dl
	jz	.L256_s8
	vmovdqu	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovdqu	%xmm1, (%rdi)
	addq	$16, %rsi
	addq	$16, %rdi
.L256_s8:
	testb	$8, %dl
	jz	.L256_s4
	vmovq	(%rsi), %xmm1
	vpxor	%xmm0, %xmm1, %xmm1
	vmovq	%xmm1, (%rdi)
	addq	$8, %rsi
	addq	$8, %rdi
.L256_s4:
	testb	$4, %dl
	jz	.L256_s2
	movl	(%rsi), %eax
	xorl	%ecx, %eax
	movl	%eax, (%rdi)
	addq	$4, %rsi
	addq	$4, %rdi
.L256_s2:
	testb	$2, %dl
	jz	.L256_s1
	movzwl	(%rsi), %eax
	xorl	%ecx, %eax
	movw	%ax, (%rdi)
	addq	$2, %rsi
	addq	$2, %rdi
	shrl	$16, %ecx
.L256_s1:
	testb	$1, %dl
	jz	.L256_ret_plain
	movzbl	(%rsi), %eax
	xorl	%ecx, %eax
	movb	%al, (%rdi)
	ret
	.size hw_ws_mask_avx2_asm, .-hw_ws_mask_avx2_asm

#endif /* __x86_64__ && __linux__ && !HW_NO_ASM */

.section .note.GNU-stack,"",@progbits
