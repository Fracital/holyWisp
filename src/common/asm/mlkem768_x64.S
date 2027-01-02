/*
 * src/common/asm/mlkem768_x64.S - constant-time AVX2 NTT, inverse NTT, and base-case
 * polynomial multiplication kernels for FIPS 203 ML-KEM-768 (q = 3329, qinv = -3327 mod 2^16).
 *
 * SysV x86-64 ABI:
 *   void hw_mlkem768_ntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
 *   void hw_mlkem768_invntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
 *   void hw_mlkem768_basemul_acc_avx2_asm(int16_t r[256], const int16_t a[3*256],
 *                                         const int16_t b[3*256], const int16_t zetas[128]);
 *   void hw_mlkem768_poly_reduce_avx2_asm(int16_t r[256]);
 *   void hw_mlkem768_poly_tomont_avx2_asm(int16_t r[256]);
 *   void hw_mlkem768_poly_tobytes_avx2_asm(uint8_t r[384], const int16_t a[256]);
 *   void hw_keccak_f1600_x4_avx2_asm(uint64_t state[25 * 4]);
 *
 * Exact algebraic equivalence to the portable C11 reference in src/common/mlkem768.c:
 *   fqmul(a, b) = montgomery_reduce((int32_t)a * b)
 *               = ((int32_t)a * b - (int32_t)(int16_t)((int32_t)a * b * (-3327)) * 3329) >> 16
 *   In 16-bit SIMD lanes:
 *     t = vpmullw(a * b_lo, qinv)     (= low 16 bits of (a*b)*qinv)
 *     u = vpmulhw(t, q)               (= high 16 bits of t*q)
 *     h = vpmulhw(a, b)               (= high 16 bits of a*b)
 *     fqmul(a, b) = vpsubw(h, u)
 */
#if defined(__x86_64__) && defined(__ELF__)

.text

/* Helper macro: ymm_out = fqmul(ymm_a, ymm_zeta). Clobbers ymm_t, ymm_u.
 * Assumes ymm_q = broadcast(3329), ymm_qinv = broadcast(-3327). */
.macro FQMUL_AVX2 out, a, b, t, u
	vpmullw		\b, \a, \t		/* lo16(a * b) */
	vpmulhw		\b, \a, \out		/* hi16(a * b) */
	vpmullw		%ymm14, \t, \t		/* t = lo16(lo16(a*b) * qinv) */
	vpmulhw		%ymm15, \t, \u		/* u = hi16(t * q) */
	vpsubw		\u, \out, \out		/* hi16(a*b) - hi16(t*q) */
.endm

/* Cooley-Tukey butterfly: (a, b) <- (a + fqmul(b, z), a - fqmul(b, z)) */
.macro CT_BFLY a, b, z, t, u, v
	FQMUL_AVX2	\t, \b, \z, \u, \v
	vpsubw		\t, \a, \b
	vpaddw		\t, \a, \a
.endm

/* Gentleman-Sande butterfly: (a, b) <- (barrett_reduce(a + b), fqmul(b - a, z)) */
.macro GS_BFLY a, b, z, t, u, v
	vpsubw		\a, \b, \v		/* b - a */
	vpaddw		\b, \a, \a		/* a + b */
	/* barrett_reduce(a): t = (vpmulhw(a, 20159) + (1 << 9)) >> 10; a -= t * q */
	vpmulhw		%ymm13, \a, \t
	vpaddw		%ymm12, \t, \t
	vpsraw		$10, \t, \t
	vpmullw		%ymm15, \t, \t
	vpsubw		\t, \a, \a
	FQMUL_AVX2	\b, \v, \z, \t, \u
.endm

/*
 * void hw_mlkem768_ntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
 *   %rdi = r (256 x int16_t = 512 B)
 *   %rsi = zetas (128 x int16_t, Montgomery form * R mod q)
 */
.p2align 4
.globl hw_mlkem768_ntt_avx2_asm
.type hw_mlkem768_ntt_avx2_asm, @function
hw_mlkem768_ntt_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_qinv(%rip), %ymm14

	/* Layer 1: len = 128, k = 1 */
	vpbroadcastw	2(%rsi), %ymm12
	xorl		%ecx, %ecx
.Lntt_l1:
	vmovdqu		(%rdi, %rcx), %ymm0
	vmovdqu		256(%rdi, %rcx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm12, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rcx)
	vmovdqu		%ymm1, 256(%rdi, %rcx)
	addq		$32, %rcx
	cmpq		$256, %rcx
	jb		.Lntt_l1

	/* Layer 2: len = 64, k = 2, 3 */
	vpbroadcastw	4(%rsi), %ymm12
	vpbroadcastw	6(%rsi), %ymm13
	xorl		%ecx, %ecx
.Lntt_l2:
	vmovdqu		(%rdi, %rcx), %ymm0
	vmovdqu		128(%rdi, %rcx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm12, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rcx)
	vmovdqu		%ymm1, 128(%rdi, %rcx)

	vmovdqu		256(%rdi, %rcx), %ymm0
	vmovdqu		384(%rdi, %rcx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm13, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, 256(%rdi, %rcx)
	vmovdqu		%ymm1, 384(%rdi, %rcx)
	addq		$32, %rcx
	cmpq		$128, %rcx
	jb		.Lntt_l2

	/* Layer 3: len = 32, k = 4..7 */
	movl		$4, %eax
	xorl		%edx, %edx
.Lntt_l3:
	vpbroadcastw	(%rsi, %rax, 2), %ymm12
	incl		%eax
	vmovdqu		(%rdi, %rdx), %ymm0
	vmovdqu		64(%rdi, %rdx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm12, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rdx)
	vmovdqu		%ymm1, 64(%rdi, %rdx)
	vmovdqu		32(%rdi, %rdx), %ymm0
	vmovdqu		96(%rdi, %rdx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm12, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, 32(%rdi, %rdx)
	vmovdqu		%ymm1, 96(%rdi, %rdx)
	addq		$128, %rdx
	cmpq		$512, %rdx
	jb		.Lntt_l3

	/* Layer 4: len = 16, k = 8..15 (one ymm per half!) */
	movl		$8, %eax
	xorl		%edx, %edx
.Lntt_l4:
	vpbroadcastw	(%rsi, %rax, 2), %ymm12
	incl		%eax
	vmovdqu		(%rdi, %rdx), %ymm0
	vmovdqu		32(%rdi, %rdx), %ymm1
	CT_BFLY		%ymm0, %ymm1, %ymm12, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rdx)
	vmovdqu		%ymm1, 32(%rdi, %rdx)
	addq		$64, %rdx
	cmpq		$512, %rdx
	jb		.Lntt_l4

	/* Layers 5, 6, 7 (len = 8, 4, 2) executed in-register on 16-coeff chunks (1 ymm = 16 int16)! */
	movl		$16, %eax			/* k for len=8 */
	movl		$32, %ecx			/* k for len=4 */
	movl		$64, %r8d			/* k for len=2 */
	xorl		%edx, %edx
.Lntt_l567:
	vmovdqu		(%rdi, %rdx), %ymm0		/* 16 int16 coefficients */

	/* len = 8: swap low/high 128-bit lanes (2 groups of 8 coeffs) */
	vpbroadcastw	(%rsi, %rax, 2), %ymm12
	incl		%eax
	vperm2i128	$0x00, %ymm0, %ymm0, %ymm1	/* [lo, lo] */
	vperm2i128	$0x11, %ymm0, %ymm0, %ymm2	/* [hi, hi] */
	FQMUL_AVX2	%ymm3, %ymm2, %ymm12, %ymm4, %ymm5
	vpaddw		%ymm3, %ymm1, %ymm6		/* [lo + t, lo + t] */
	vpsubw		%ymm3, %ymm1, %ymm7		/* [lo - t, lo - t] */
	vperm2i128	$0x20, %ymm7, %ymm6, %ymm0	/* [lo + t, lo - t] */

	/* len = 4: 4 groups of 4 coeffs (8B halves inside each 16B lane) */
	movzwl		(%rsi, %rcx, 2), %r9d
	movzwl		2(%rsi, %rcx, 2), %r10d
	addl		$2, %ecx
	vmovd		%r9d, %xmm12
	vpbroadcastw	%xmm12, %xmm12
	vmovd		%r10d, %xmm13
	vpbroadcastw	%xmm13, %xmm13
	vinserti128	$1, %xmm13, %ymm12, %ymm12	/* [z0 x8, z1 x8] */
	vpshufd		$0x44, %ymm0, %ymm1		/* [a0,a0] per 128b lane */
	vpshufd		$0xee, %ymm0, %ymm2		/* [a1,a1] per 128b lane */
	FQMUL_AVX2	%ymm3, %ymm2, %ymm12, %ymm4, %ymm5
	vpaddw		%ymm3, %ymm1, %ymm6
	vpsubw		%ymm3, %ymm1, %ymm7
	vpblendd	$0x33, %ymm6, %ymm7, %ymm0	/* [lo0, lo1, hi0, hi1] wait: blend 64-bit! */
	/* 0x33 = bits 0,1,4,5 (low 64b of each 128b lane from ymm6, high 64b from ymm7) */

	/* len = 2: 8 groups of 2 coeffs (4B halves inside each 8B lane) */
	movzwl		(%rsi, %r8, 2), %r9d
	movzwl		2(%rsi, %r8, 2), %r10d
	movzwl		4(%rsi, %r8, 2), %r11d
	movd		%r9d, %xmm12
	vpbroadcastw	%xmm12, %xmm12			/* z0 x8 */
	vmovd		%r10d, %xmm13
	vpbroadcastw	%xmm13, %xmm13			/* z1 x8 */
	vpblendd	$0x0c, %xmm13, %xmm12, %xmm12	/* [z0 x4, z1 x4] */
	movd		%r11d, %xmm13
	vpbroadcastw	%xmm13, %xmm13			/* z2 x8 */
	movzwl		6(%rsi, %r8, 2), %r9d
	vmovd		%r9d, %xmm1
	vpbroadcastw	%xmm1, %xmm1			/* z3 x8 */
	vpblendd	$0x0c, %xmm1, %xmm13, %xmm13	/* [z2 x4, z3 x4] */
	vinserti128	$1, %xmm13, %ymm12, %ymm12	/* [z0 x4, z1 x4, z2 x4, z3 x4] */
	addl		$4, %r8d

	vpshufd		$0xa0, %ymm0, %ymm1		/* [g0,g0,g2,g2] per 128b lane */
	vpshufd		$0xf5, %ymm0, %ymm2		/* [g1,g1,g3,g3] per 128b lane */
	FQMUL_AVX2	%ymm3, %ymm2, %ymm12, %ymm4, %ymm5
	vpaddw		%ymm3, %ymm1, %ymm6
	vpsubw		%ymm3, %ymm1, %ymm7
	vpblendd	$0x55, %ymm6, %ymm7, %ymm0	/* 0x55 = even dwords from ymm6, odd from ymm7 */

	vmovdqu		%ymm0, (%rdi, %rdx)
	addq		$32, %rdx
	cmpq		$512, %rdx
	jb		.Lntt_l567

	vzeroupper
	ret
.size hw_mlkem768_ntt_avx2_asm, .-hw_mlkem768_ntt_avx2_asm

/*
 * void hw_mlkem768_invntt_avx2_asm(int16_t r[256], const int16_t zetas[128]);
 *   %rdi = r (256 x int16_t = 512 B)
 *   %rsi = zetas (128 x int16_t)
 */
.p2align 4
.globl hw_mlkem768_invntt_avx2_asm
.type hw_mlkem768_invntt_avx2_asm, @function
hw_mlkem768_invntt_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_qinv(%rip), %ymm14
	vpbroadcastw	.Lmlkem_barrett(%rip), %ymm13
	vpbroadcastw	.Lmlkem_512(%rip), %ymm12

	/* Layers 7, 6, 5 (len = 2, 4, 8) in-register per 16-coeff chunk.
	 * Uses k counting down from 127 (len=2: 127..64, len=4: 63..32, len=8: 31..16). */
	movl		$127, %r8d			/* k for len=2 */
	movl		$63, %ecx			/* k for len=4 */
	movl		$31, %eax			/* k for len=8 */
	xorl		%edx, %edx
.Linv_l765:
	vmovdqu		(%rdi, %rdx), %ymm0

	/* len = 2: k = r8, r8-1, r8-2, r8-3 (each repeated across 4 int16 = 2 dwords) */
	movzwl		(%rsi, %r8, 2), %r9d
	movzwl		-2(%rsi, %r8, 2), %r10d
	movzwl		-4(%rsi, %r8, 2), %r11d
	vmovd		%r9d, %xmm8
	vpbroadcastw	%xmm8, %xmm8
	vmovd		%r10d, %xmm9
	vpbroadcastw	%xmm9, %xmm9
	vpblendd	$0x0c, %xmm9, %xmm8, %xmm8
	vmovd		%r11d, %xmm9
	vpbroadcastw	%xmm9, %xmm9
	movzwl		-6(%rsi, %r8, 2), %r9d
	vmovd		%r9d, %xmm10
	vpbroadcastw	%xmm10, %xmm10
	vpblendd	$0x0c, %xmm10, %xmm9, %xmm9
	vinserti128	$1, %xmm9, %ymm8, %ymm8
	subl		$4, %r8d

	vpshufd		$0xa0, %ymm0, %ymm1		/* [g0,g0,g2,g2] */
	vpshufd		$0xf5, %ymm0, %ymm2		/* [g1,g1,g3,g3] */
	vpaddw		%ymm2, %ymm1, %ymm3		/* g0 + g1 */
	vpmulhw		%ymm13, %ymm3, %ymm4
	vpaddw		%ymm12, %ymm4, %ymm4
	vpsraw		$10, %ymm4, %ymm4
	vpmullw		%ymm15, %ymm4, %ymm4
	vpsubw		%ymm4, %ymm3, %ymm3		/* barrett(g0 + g1) */
	vpsubw		%ymm1, %ymm2, %ymm4		/* g1 - g0 */
	FQMUL_AVX2	%ymm5, %ymm4, %ymm8, %ymm6, %ymm7
	vpblendd	$0x55, %ymm3, %ymm5, %ymm0

	/* len = 4: k = ecx, ecx-1 */
	movzwl		(%rsi, %rcx, 2), %r9d
	movzwl		-2(%rsi, %rcx, 2), %r10d
	subl		$2, %ecx
	vmovd		%r9d, %xmm8
	vpbroadcastw	%xmm8, %xmm8
	vmovd		%r10d, %xmm9
	vpbroadcastw	%xmm9, %xmm9
	vinserti128	$1, %xmm9, %ymm8, %ymm8
	vpshufd		$0x44, %ymm0, %ymm1
	vpshufd		$0xee, %ymm0, %ymm2
	vpaddw		%ymm2, %ymm1, %ymm3
	vpmulhw		%ymm13, %ymm3, %ymm4
	vpaddw		%ymm12, %ymm4, %ymm4
	vpsraw		$10, %ymm4, %ymm4
	vpmullw		%ymm15, %ymm4, %ymm4
	vpsubw		%ymm4, %ymm3, %ymm3
	vpsubw		%ymm1, %ymm2, %ymm4
	FQMUL_AVX2	%ymm5, %ymm4, %ymm8, %ymm6, %ymm7
	vpblendd	$0x33, %ymm3, %ymm5, %ymm0

	/* len = 8: k = eax */
	vpbroadcastw	(%rsi, %rax, 2), %ymm8
	decl		%eax
	vperm2i128	$0x00, %ymm0, %ymm0, %ymm1
	vperm2i128	$0x11, %ymm0, %ymm0, %ymm2
	vpaddw		%ymm2, %ymm1, %ymm3
	vpmulhw		%ymm13, %ymm3, %ymm4
	vpaddw		%ymm12, %ymm4, %ymm4
	vpsraw		$10, %ymm4, %ymm4
	vpmullw		%ymm15, %ymm4, %ymm4
	vpsubw		%ymm4, %ymm3, %ymm3
	vpsubw		%ymm1, %ymm2, %ymm4
	FQMUL_AVX2	%ymm5, %ymm4, %ymm8, %ymm6, %ymm7
	vperm2i128	$0x20, %ymm5, %ymm3, %ymm0

	vmovdqu		%ymm0, (%rdi, %rdx)
	addq		$32, %rdx
	cmpq		$512, %rdx
	jb		.Linv_l765

	/* Layer 4: len = 16, k = 15..8 */
	movl		$15, %eax
	xorl		%edx, %edx
.Linv_l4:
	vpbroadcastw	(%rsi, %rax, 2), %ymm8
	decl		%eax
	vmovdqu		(%rdi, %rdx), %ymm0
	vmovdqu		32(%rdi, %rdx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm8, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rdx)
	vmovdqu		%ymm1, 32(%rdi, %rdx)
	addq		$64, %rdx
	cmpq		$512, %rdx
	jb		.Linv_l4

	/* Layer 3: len = 32, k = 7..4 */
	movl		$7, %eax
	xorl		%edx, %edx
.Linv_l3:
	vpbroadcastw	(%rsi, %rax, 2), %ymm8
	decl		%eax
	vmovdqu		(%rdi, %rdx), %ymm0
	vmovdqu		64(%rdi, %rdx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm8, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rdx)
	vmovdqu		%ymm1, 64(%rdi, %rdx)
	vmovdqu		32(%rdi, %rdx), %ymm0
	vmovdqu		96(%rdi, %rdx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm8, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, 32(%rdi, %rdx)
	vmovdqu		%ymm1, 96(%rdi, %rdx)
	addq		$128, %rdx
	cmpq		$512, %rdx
	jb		.Linv_l3

	/* Layer 2: len = 64, k = 3, 2 */
	vpbroadcastw	6(%rsi), %ymm8
	vpbroadcastw	4(%rsi), %ymm9
	xorl		%ecx, %ecx
.Linv_l2:
	vmovdqu		(%rdi, %rcx), %ymm0
	vmovdqu		128(%rdi, %rcx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm8, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rcx)
	vmovdqu		%ymm1, 128(%rdi, %rcx)

	vmovdqu		256(%rdi, %rcx), %ymm0
	vmovdqu		384(%rdi, %rcx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm9, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, 256(%rdi, %rcx)
	vmovdqu		%ymm1, 384(%rdi, %rcx)
	addq		$32, %rcx
	cmpq		$128, %rcx
	jb		.Linv_l2

	/* Layer 1: len = 128, k = 1 */
	vpbroadcastw	2(%rsi), %ymm8
	xorl		%ecx, %ecx
.Linv_l1:
	vmovdqu		(%rdi, %rcx), %ymm0
	vmovdqu		256(%rdi, %rcx), %ymm1
	GS_BFLY		%ymm0, %ymm1, %ymm8, %ymm2, %ymm3, %ymm4
	vmovdqu		%ymm0, (%rdi, %rcx)
	vmovdqu		%ymm1, 256(%rdi, %rcx)
	addq		$32, %rcx
	cmpq		$256, %rcx
	jb		.Linv_l1

	/* Multiply all 256 coefficients by f = 1441 (128^-1 * R^2 mod 3329) */
	vpbroadcastw	.Lmlkem_f(%rip), %ymm8
	xorl		%ecx, %ecx
.Linv_scale:
	vmovdqu		(%rdi, %rcx), %ymm0
	FQMUL_AVX2	%ymm1, %ymm0, %ymm8, %ymm2, %ymm3
	vmovdqu		%ymm1, (%rdi, %rcx)
	addq		$32, %rcx
	cmpq		$512, %rcx
	jb		.Linv_scale

	vzeroupper
	ret
.size hw_mlkem768_invntt_avx2_asm, .-hw_mlkem768_invntt_avx2_asm

/*
 * void hw_mlkem768_basemul_acc_avx2_asm(int16_t r[256], const int16_t a[3*256],
 *                                       const int16_t b[3*256], const int16_t zetas[128]);
 *   %rdi = r (256 x int16_t = 512 B)
 *   %rsi = a (3 x 256 x int16_t = 1536 B)
 *   %rdx = b (3 x 256 x int16_t = 1536 B)
 *   %rcx = zetas (128 x int16_t; uses zetas[64..127])
 */
.macro BASEMUL_STEP aoff, boff, is_first
	vmovdqu		\aoff(%rsi, %rax), %ymm0
	vmovdqu		\boff(%rdx, %rax), %ymm1
	vpshufb		.Lbm_dup_even(%rip), %ymm0, %ymm2
	vpshufb		.Lbm_dup_odd(%rip), %ymm0, %ymm3
	vpshufb		.Lbm_swap(%rip), %ymm1, %ymm4
	FQMUL_AVX2	%ymm5, %ymm2, %ymm1, %ymm6, %ymm7
	FQMUL_AVX2	%ymm8, %ymm3, %ymm4, %ymm6, %ymm7
	FQMUL_AVX2	%ymm9, %ymm8, %ymm10, %ymm6, %ymm7
	vpblendw	$0x55, %ymm9, %ymm8, %ymm8
	vpaddw		%ymm5, %ymm8, %ymm8
	.if \is_first
		vmovdqa		%ymm8, %ymm11
	.else
		vpaddw		%ymm8, %ymm11, %ymm11
	.endif
.endm

.p2align 4
.globl hw_mlkem768_basemul_acc_avx2_asm
.type hw_mlkem768_basemul_acc_avx2_asm, @function
hw_mlkem768_basemul_acc_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_qinv(%rip), %ymm14
	vpbroadcastw	.Lmlkem_barrett(%rip), %ymm13
	vpbroadcastw	.Lmlkem_512(%rip), %ymm12
	addq		$128, %rcx			/* &zetas[64] */
	xorl		%eax, %eax
.Lbm_acc_loop:
	/* Load 4 zetas -> [z0,z0,-z0,-z0, z1,z1,-z1,-z1, z2,z2,-z2,-z2, z3,z3,-z3,-z3] */
	vmovq		(%rcx), %xmm11
	addq		$8, %rcx
	vpshufb		.Lbm_z01(%rip), %xmm11, %xmm10
	vpshufb		.Lbm_z23(%rip), %xmm11, %xmm11
	vinserti128	$1, %xmm11, %ymm10, %ymm10
	vpsignw		.Lbm_sgn(%rip), %ymm10, %ymm10

	BASEMUL_STEP	0,    0,    1
	BASEMUL_STEP	512,  512,  0
	BASEMUL_STEP	1024, 1024, 0

	/* barrett_reduce(ymm11) */
	vpmulhw		%ymm13, %ymm11, %ymm2
	vpaddw		%ymm12, %ymm2, %ymm2
	vpsraw		$10, %ymm2, %ymm2
	vpmullw		%ymm15, %ymm2, %ymm2
	vpsubw		%ymm2, %ymm11, %ymm11

	vmovdqu		%ymm11, (%rdi, %rax)
	addq		$32, %rax
	cmpq		$512, %rax
	jb		.Lbm_acc_loop

	vzeroupper
	ret
.size hw_mlkem768_basemul_acc_avx2_asm, .-hw_mlkem768_basemul_acc_avx2_asm

/*
 * void hw_mlkem768_poly_reduce_avx2_asm(int16_t r[256]);
 */
.p2align 4
.globl hw_mlkem768_poly_reduce_avx2_asm
.type hw_mlkem768_poly_reduce_avx2_asm, @function
hw_mlkem768_poly_reduce_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_barrett(%rip), %ymm13
	vpbroadcastw	.Lmlkem_512(%rip), %ymm12
	xorl		%eax, %eax
.Lred_loop:
	vmovdqu		(%rdi, %rax), %ymm0
	vpmulhw		%ymm13, %ymm0, %ymm1
	vpaddw		%ymm12, %ymm1, %ymm1
	vpsraw		$10, %ymm1, %ymm1
	vpmullw		%ymm15, %ymm1, %ymm1
	vpsubw		%ymm1, %ymm0, %ymm0
	vmovdqu		%ymm0, (%rdi, %rax)
	addq		$32, %rax
	cmpq		$512, %rax
	jb		.Lred_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_reduce_avx2_asm, .-hw_mlkem768_poly_reduce_avx2_asm

/*
 * void hw_mlkem768_poly_tomont_avx2_asm(int16_t r[256]);
 */
.p2align 4
.globl hw_mlkem768_poly_tomont_avx2_asm
.type hw_mlkem768_poly_tomont_avx2_asm, @function
hw_mlkem768_poly_tomont_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_qinv(%rip), %ymm14
	vpbroadcastw	.Lmlkem_mont_f(%rip), %ymm13
	xorl		%eax, %eax
.Ltm_loop:
	vmovdqu		(%rdi, %rax), %ymm0
	FQMUL_AVX2	%ymm1, %ymm0, %ymm13, %ymm2, %ymm3
	vmovdqu		%ymm1, (%rdi, %rax)
	addq		$32, %rax
	cmpq		$512, %rax
	jb		.Ltm_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_tomont_avx2_asm, .-hw_mlkem768_poly_tomont_avx2_asm

/*
 * void hw_mlkem768_poly_tobytes_avx2_asm(uint8_t r[384], const int16_t a[256]);
 *   %rdi = r (384 bytes)
 *   %rsi = a (256 x int16_t = 512 bytes)
 */
.p2align 4
.globl hw_mlkem768_poly_tobytes_avx2_asm
.type hw_mlkem768_poly_tobytes_avx2_asm, @function
hw_mlkem768_poly_tobytes_avx2_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %ymm15
	vpbroadcastw	.Lmlkem_barrett(%rip), %ymm13
	vpbroadcastw	.Lmlkem_512(%rip), %ymm12
	vmovdqa		.Ltb_pack12(%rip), %ymm11
	vmovdqa		.Ltb_shuf12(%rip), %ymm10
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ltb_loop:
	vmovdqu		(%rsi, %rax), %ymm0
	/* barrett_reduce */
	vpmulhw		%ymm13, %ymm0, %ymm1
	vpaddw		%ymm12, %ymm1, %ymm1
	vpsraw		$10, %ymm1, %ymm1
	vpmullw		%ymm15, %ymm1, %ymm1
	vpsubw		%ymm1, %ymm0, %ymm0
	/* caddq: a += (a >> 15) & q */
	vpsraw		$15, %ymm0, %ymm1
	vpand		%ymm15, %ymm1, %ymm1
	vpaddw		%ymm1, %ymm0, %ymm0
	/* csubq: a -= q; a += (a >> 15) & q */
	vpsubw		%ymm15, %ymm0, %ymm0
	vpsraw		$15, %ymm0, %ymm1
	vpand		%ymm15, %ymm1, %ymm1
	vpaddw		%ymm1, %ymm0, %ymm0
	/* Pack pairs (t0, t1) -> t0 + 4096*t1 in 24 low bits of each dword */
	vpmaddwd	%ymm11, %ymm0, %ymm0
	vpshufb		%ymm10, %ymm0, %ymm0
	vmovq		%xmm0, (%rdi, %rcx)
	vpextrd		$2, %xmm0, 8(%rdi, %rcx)
	vextracti128	$1, %ymm0, %xmm0
	vmovq		%xmm0, 12(%rdi, %rcx)
	vpextrd		$2, %xmm0, 20(%rdi, %rcx)
	addq		$32, %rax
	addq		$24, %rcx
	cmpq		$512, %rax
	jb		.Ltb_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_tobytes_avx2_asm, .-hw_mlkem768_poly_tobytes_avx2_asm

/*
 * 4-way AVX2 Keccak-f[1600]
 *   void hw_keccak_f1600_x4_avx2_asm(uint64_t state[25 * 4]);
 *
 * State layout: lane i (0..24) holds 4 contiguous uint64_t values at offset 32*i.
 * Executes 12 iterations of a 2-round ping-pong loop between (%rdi) and 32B-aligned (%rsp).
 * Register allocation:
 *   ymm0..ymm4   = row B[0..4] (after Theta + Rho + Pi)
 *   ymm5..ymm9   = D[0..4]
 *   ymm10..ymm14 = C[0..4] (accumulated on the fly for the next round)
 *   ymm15        = scratch temp / round constant
 */
.macro ROTL64_AVX2 dst, src, r
	.if \r == 0
		vmovdqa		\src, \dst
	.elseif \r == 1
		vpaddq		\src, \src, %ymm15
		vpsrlq		$63, \src, \dst
		vpxor		%ymm15, \dst, \dst
	.elseif \r == 8
		vpshufb		.Lkeccak_rot8(%rip), \src, \dst
	.elseif \r == 56
		vpshufb		.Lkeccak_rot56(%rip), \src, \dst
	.else
		vpsllq		$\r, \src, %ymm15
		vpsrlq		$(64 - \r), \src, \dst
		vpxor		%ymm15, \dst, \dst
	.endif
.endm

.macro LOAD_B dst, base, idx, dreg, r
	.if \r == 0
		vpxor		(\idx * 32)(\base), \dreg, \dst
	.elseif \r == 8
		vpxor		(\idx * 32)(\base), \dreg, \dst
		vpshufb		.Lkeccak_rot8(%rip), \dst, \dst
	.elseif \r == 56
		vpxor		(\idx * 32)(\base), \dreg, \dst
		vpshufb		.Lkeccak_rot56(%rip), \dst, \dst
	.elseif \r == 1
		vpxor		(\idx * 32)(\base), \dreg, \dst
		vpaddq		\dst, \dst, %ymm15
		vpsrlq		$63, \dst, \dst
		vpxor		%ymm15, \dst, \dst
	.else
		vpxor		(\idx * 32)(\base), \dreg, \dst
		vpsllq		$\r, \dst, %ymm15
		vpsrlq		$(64 - \r), \dst, \dst
		vpxor		%ymm15, \dst, \dst
	.endif
.endm

.macro CHI_ROW dst, y, rc_off
	vpandn		%ymm2, %ymm1, %ymm15
	vpxor		%ymm0, %ymm15, %ymm15
	.if \y == 0
		vpxor		\rc_off(%rcx), %ymm15, %ymm15
		vmovdqa		%ymm15, %ymm10
	.else
		vpxor		%ymm15, %ymm10, %ymm10
	.endif
	vmovdqu		%ymm15, ((\y * 5 + 0) * 32)(\dst)

	vpandn		%ymm3, %ymm2, %ymm15
	vpxor		%ymm1, %ymm15, %ymm15
	.if \y == 0
		vmovdqa		%ymm15, %ymm11
	.else
		vpxor		%ymm15, %ymm11, %ymm11
	.endif
	vmovdqu		%ymm15, ((\y * 5 + 1) * 32)(\dst)

	vpandn		%ymm4, %ymm3, %ymm15
	vpxor		%ymm2, %ymm15, %ymm15
	.if \y == 0
		vmovdqa		%ymm15, %ymm12
	.else
		vpxor		%ymm15, %ymm12, %ymm12
	.endif
	vmovdqu		%ymm15, ((\y * 5 + 2) * 32)(\dst)

	vpandn		%ymm0, %ymm4, %ymm15
	vpxor		%ymm3, %ymm15, %ymm15
	.if \y == 0
		vmovdqa		%ymm15, %ymm13
	.else
		vpxor		%ymm15, %ymm13, %ymm13
	.endif
	vmovdqu		%ymm15, ((\y * 5 + 3) * 32)(\dst)

	vpandn		%ymm1, %ymm0, %ymm15
	vpxor		%ymm4, %ymm15, %ymm15
	.if \y == 0
		vmovdqa		%ymm15, %ymm14
	.else
		vpxor		%ymm15, %ymm14, %ymm14
	.endif
	vmovdqu		%ymm15, ((\y * 5 + 4) * 32)(\dst)
.endm

.macro COMPUTE_D_FROM_C
	ROTL64_AVX2	%ymm5, %ymm11, 1
	vpxor		%ymm14, %ymm5, %ymm5
	ROTL64_AVX2	%ymm6, %ymm12, 1
	vpxor		%ymm10, %ymm6, %ymm6
	ROTL64_AVX2	%ymm7, %ymm13, 1
	vpxor		%ymm11, %ymm7, %ymm7
	ROTL64_AVX2	%ymm8, %ymm14, 1
	vpxor		%ymm12, %ymm8, %ymm8
	ROTL64_AVX2	%ymm9, %ymm10, 1
	vpxor		%ymm13, %ymm9, %ymm9
.endm

.macro KECCAK_ROUND_X4 src, dst, rc_off
	/* Row 0 */
	LOAD_B		%ymm0, \src, 0,  %ymm5, 0
	LOAD_B		%ymm1, \src, 6,  %ymm6, 44
	LOAD_B		%ymm2, \src, 12, %ymm7, 43
	LOAD_B		%ymm3, \src, 18, %ymm8, 21
	LOAD_B		%ymm4, \src, 24, %ymm9, 14
	CHI_ROW		\dst, 0, \rc_off

	/* Row 1 */
	LOAD_B		%ymm0, \src, 3,  %ymm8, 28
	LOAD_B		%ymm1, \src, 9,  %ymm9, 20
	LOAD_B		%ymm2, \src, 10, %ymm5, 3
	LOAD_B		%ymm3, \src, 16, %ymm6, 45
	LOAD_B		%ymm4, \src, 22, %ymm7, 61
	CHI_ROW		\dst, 1, \rc_off

	/* Row 2 */
	LOAD_B		%ymm0, \src, 1,  %ymm6, 1
	LOAD_B		%ymm1, \src, 7,  %ymm7, 6
	LOAD_B		%ymm2, \src, 13, %ymm8, 25
	LOAD_B		%ymm3, \src, 19, %ymm9, 8
	LOAD_B		%ymm4, \src, 20, %ymm5, 18
	CHI_ROW		\dst, 2, \rc_off

	/* Row 3 */
	LOAD_B		%ymm0, \src, 4,  %ymm9, 27
	LOAD_B		%ymm1, \src, 5,  %ymm5, 36
	LOAD_B		%ymm2, \src, 11, %ymm6, 10
	LOAD_B		%ymm3, \src, 17, %ymm7, 15
	LOAD_B		%ymm4, \src, 23, %ymm8, 56
	CHI_ROW		\dst, 3, \rc_off

	/* Row 4 */
	LOAD_B		%ymm0, \src, 2,  %ymm7, 62
	LOAD_B		%ymm1, \src, 8,  %ymm8, 55
	LOAD_B		%ymm2, \src, 14, %ymm9, 39
	LOAD_B		%ymm3, \src, 15, %ymm5, 41
	LOAD_B		%ymm4, \src, 21, %ymm6, 2
	CHI_ROW		\dst, 4, \rc_off

	COMPUTE_D_FROM_C
.endm

.p2align 4
.globl hw_keccak_f1600_x4_avx2_asm
.type hw_keccak_f1600_x4_avx2_asm, @function
hw_keccak_f1600_x4_avx2_asm:
	pushq		%rbp
	movq		%rsp, %rbp
	andq		$-32, %rsp
	subq		$800, %rsp			/* 25 * 32B aligned ping-pong state */

	/* Initial C[0..4] from (%rdi) */
	vmovdqu		(0*32)(%rdi), %ymm10
	vpxor		(5*32)(%rdi), %ymm10, %ymm10
	vpxor		(10*32)(%rdi), %ymm10, %ymm10
	vpxor		(15*32)(%rdi), %ymm10, %ymm10
	vpxor		(20*32)(%rdi), %ymm10, %ymm10

	vmovdqu		(1*32)(%rdi), %ymm11
	vpxor		(6*32)(%rdi), %ymm11, %ymm11
	vpxor		(11*32)(%rdi), %ymm11, %ymm11
	vpxor		(16*32)(%rdi), %ymm11, %ymm11
	vpxor		(21*32)(%rdi), %ymm11, %ymm11

	vmovdqu		(2*32)(%rdi), %ymm12
	vpxor		(7*32)(%rdi), %ymm12, %ymm12
	vpxor		(12*32)(%rdi), %ymm12, %ymm12
	vpxor		(17*32)(%rdi), %ymm12, %ymm12
	vpxor		(22*32)(%rdi), %ymm12, %ymm12

	vmovdqu		(3*32)(%rdi), %ymm13
	vpxor		(8*32)(%rdi), %ymm13, %ymm13
	vpxor		(13*32)(%rdi), %ymm13, %ymm13
	vpxor		(18*32)(%rdi), %ymm13, %ymm13
	vpxor		(23*32)(%rdi), %ymm13, %ymm13

	vmovdqu		(4*32)(%rdi), %ymm14
	vpxor		(9*32)(%rdi), %ymm14, %ymm14
	vpxor		(14*32)(%rdi), %ymm14, %ymm14
	vpxor		(19*32)(%rdi), %ymm14, %ymm14
	vpxor		(24*32)(%rdi), %ymm14, %ymm14

	COMPUTE_D_FROM_C

	leaq		.Lkeccak_rc_x4(%rip), %rcx
	movl		$12, %eax
.Lkeccak_x4_loop:
	KECCAK_ROUND_X4	%rdi, %rsp, 0
	KECCAK_ROUND_X4	%rsp, %rdi, 32
	addq		$64, %rcx
	decl		%eax
	jnz		.Lkeccak_x4_loop

	movq		%rbp, %rsp
	popq		%rbp
	vzeroupper
	ret
.size hw_keccak_f1600_x4_avx2_asm, .-hw_keccak_f1600_x4_avx2_asm

.section .rodata
.p2align 5
.Lbm_dup_even:
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
.Lbm_dup_odd:
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
.Lbm_swap:
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
.Lbm_sgn:
	.short 1,1,-1,-1, 1,1,-1,-1, 1,1,-1,-1, 1,1,-1,-1
.Lbm_z01:
	.byte 0,1,0,1,0,1,0,1, 2,3,2,3,2,3,2,3
.Lbm_z23:
	.byte 4,5,4,5,4,5,4,5, 6,7,6,7,6,7,6,7
.Ltb_pack12:
	.short 1,4096,1,4096,1,4096,1,4096, 1,4096,1,4096,1,4096,1,4096
.Ltb_shuf12:
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
.Lkeccak_rot8:
	.byte 7,0,1,2,3,4,5,6, 15,8,9,10,11,12,13,14
	.byte 7,0,1,2,3,4,5,6, 15,8,9,10,11,12,13,14
.Lkeccak_rot56:
	.byte 1,2,3,4,5,6,7,0, 9,10,11,12,13,14,15,8
	.byte 1,2,3,4,5,6,7,0, 9,10,11,12,13,14,15,8
.Lkeccak_rc_x4:
	.quad 0x0000000000000001, 0x0000000000000001, 0x0000000000000001, 0x0000000000000001
	.quad 0x0000000000008082, 0x0000000000008082, 0x0000000000008082, 0x0000000000008082
	.quad 0x800000000000808a, 0x800000000000808a, 0x800000000000808a, 0x800000000000808a
	.quad 0x8000000080008000, 0x8000000080008000, 0x8000000080008000, 0x8000000080008000
	.quad 0x000000000000808b, 0x000000000000808b, 0x000000000000808b, 0x000000000000808b
	.quad 0x0000000080000001, 0x0000000080000001, 0x0000000080000001, 0x0000000080000001
	.quad 0x8000000080008081, 0x8000000080008081, 0x8000000080008081, 0x8000000080008081
	.quad 0x8000000000008009, 0x8000000000008009, 0x8000000000008009, 0x8000000000008009
	.quad 0x000000000000008a, 0x000000000000008a, 0x000000000000008a, 0x000000000000008a
	.quad 0x0000000000000088, 0x0000000000000088, 0x0000000000000088, 0x0000000000000088
	.quad 0x0000000080008009, 0x0000000080008009, 0x0000000080008009, 0x0000000080008009
	.quad 0x000000008000000a, 0x000000008000000a, 0x000000008000000a, 0x000000008000000a
	.quad 0x000000008000808b, 0x000000008000808b, 0x000000008000808b, 0x000000008000808b
	.quad 0x800000000000008b, 0x800000000000008b, 0x800000000000008b, 0x800000000000008b
	.quad 0x8000000000008089, 0x8000000000008089, 0x8000000000008089, 0x8000000000008089
	.quad 0x8000000000008003, 0x8000000000008003, 0x8000000000008003, 0x8000000000008003
	.quad 0x8000000000008002, 0x8000000000008002, 0x8000000000008002, 0x8000000000008002
	.quad 0x8000000000000080, 0x8000000000000080, 0x8000000000000080, 0x8000000000000080
	.quad 0x000000000000800a, 0x000000000000800a, 0x000000000000800a, 0x000000000000800a
	.quad 0x800000008000000a, 0x800000008000000a, 0x800000008000000a, 0x800000008000000a
	.quad 0x8000000080008081, 0x8000000080008081, 0x8000000080008081, 0x8000000080008081
	.quad 0x8000000000008080, 0x8000000000008080, 0x8000000000008080, 0x8000000000008080
	.quad 0x0000000080000001, 0x0000000080000001, 0x0000000080000001, 0x0000000080000001
	.quad 0x8000000080008008, 0x8000000080008008, 0x8000000080008008, 0x8000000080008008

.p2align 1
.Lmlkem_mont_f:	.short 1353

.section .rodata
.p2align 1
.Lmlkem_q:	.short 3329
.Lmlkem_qinv:	.short -3327
.Lmlkem_barrett:.short 20159
.Lmlkem_512:	.short 512
.Lmlkem_f:	.short 1441

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
