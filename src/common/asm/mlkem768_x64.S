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

/* ============================================================================
 * AVX-512F + AVX-512BW + AVX-512VL kernels for ML-KEM-768
 *
 * SysV x86-64 ABI:
 *   void hw_mlkem768_ntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
 *   void hw_mlkem768_invntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
 *   void hw_mlkem768_basemul_acc_avx512_asm(int16_t r[256], const int16_t a[3*256],
 *                                           const int16_t b[3*256], const int16_t zetas[128]);
 *   void hw_mlkem768_poly_reduce_avx512_asm(int16_t r[256]);
 *   void hw_mlkem768_poly_tomont_avx512_asm(int16_t r[256]);
 *   void hw_mlkem768_poly_tobytes_avx512_asm(uint8_t r[384], const int16_t a[256]);
 *   void hw_mlkem768_poly_compress4_avx512_asm(uint8_t r[128], const int16_t a[256]);
 *   void hw_mlkem768_polyvec_compress10_avx512_asm(uint8_t r[960], const int16_t a[3*256]);
 *   void hw_keccak_f1600_x4_avx512_asm(uint64_t state[25 * 4]);
 *   void hw_keccak_f1600_x8_avx512_asm(uint64_t state[25 * 8]);
 *
 * All functions execute vzeroupper before returning to SSE callers.
 * ============================================================================ */

.text

/* zmm_out = fqmul(zmm_a, zmm_b). Assumes zmm30 = qinv (-3327), zmm31 = q (3329). */
.macro FQMUL_AVX512 out, a, b, t, u
	vpmullw		\b, \a, \t
	vpmulhw		\b, \a, \out
	vpmullw		%zmm30, \t, \t
	vpmulhw		%zmm31, \t, \u
	vpsubw		\u, \out, \out
.endm

/* zmm_out = fqmul(zmm_a, zmm_b) with precomputed bq = lo16(b * qinv).
 * Saves 1 vpmullw and cuts critical-path latency by ~5 cycles (zmm31 = q). */
.macro FQMUL_K_AVX512 out, a, b, bq, t, u
	vpmullw		\bq, \a, \t
	vpmulhw		\b, \a, \out
	vpmulhw		%zmm31, \t, \u
	vpsubw		\u, \out, \out
.endm

/* zmm_a = barrett_reduce(zmm_a). Assumes zmm29 = 20159, zmm28 = 512, zmm31 = 3329. */
.macro BARRETT_AVX512 a, t
	vpmulhw		%zmm29, \a, \t
	vpaddw		%zmm28, \t, \t
	vpsraw		$10, \t, \t
	vpmullw		%zmm31, \t, \t
	vpsubw		\t, \a, \a
.endm

/* Cooley-Tukey butterfly on full 32-lane zmm registers (precomputed zq). */
.macro CT_BFLY_K_ZMM a, b, z, zq, t, u, v
	FQMUL_K_AVX512	\t, \b, \z, \zq, \u, \v
	vpsubw		\t, \a, \b
	vpaddw		\t, \a, \a
.endm

/* Cooley-Tukey butterfly on full 32-lane zmm registers. */
.macro CT_BFLY_ZMM a, b, z, t, u, v
	FQMUL_AVX512	\t, \b, \z, \u, \v
	vpsubw		\t, \a, \b
	vpaddw		\t, \a, \a
.endm

/* Gentleman-Sande butterfly without Barrett (precomputed zq). */
.macro GS_BFLY_NB_K_ZMM a, b, z, zq, t, u, v
	vpsubw		\a, \b, \v
	vpaddw		\b, \a, \a
	FQMUL_K_AVX512	\b, \v, \z, \zq, \t, \u
.endm

/* Gentleman-Sande butterfly on full 32-lane zmm registers. */
.macro GS_BFLY_ZMM a, b, z, t, u, v
	vpsubw		\a, \b, \v
	vpaddw		\b, \a, \a
	BARRETT_AVX512	\a, \t
	FQMUL_AVX512	\b, \v, \z, \t, \u
.endm

/*
 * void hw_mlkem768_ntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
 *
 * Full 256-coeff polynomial fits in zmm0..zmm7 (8 x 32 int16 = 512 B).
 * All 7 NTT layers run completely in registers with precomputed zeta*qinv.
 */
.p2align 4
.globl hw_mlkem768_ntt_avx512_asm
.type hw_mlkem768_ntt_avx512_asm, @function
hw_mlkem768_ntt_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	leaq		.Lmlkem_zetas_qinv(%rip), %rdx

	vmovdqu16	(0*64)(%rdi), %zmm0
	vmovdqu16	(1*64)(%rdi), %zmm1
	vmovdqu16	(2*64)(%rdi), %zmm2
	vmovdqu16	(3*64)(%rdi), %zmm3
	vmovdqu16	(4*64)(%rdi), %zmm4
	vmovdqu16	(5*64)(%rdi), %zmm5
	vmovdqu16	(6*64)(%rdi), %zmm6
	vmovdqu16	(7*64)(%rdi), %zmm7

	/* Layer 1: len = 128, k = 1 */
	vpbroadcastw	2(%rsi), %zmm16
	vpbroadcastw	2(%rdx), %zmm20
	CT_BFLY_K_ZMM	%zmm0, %zmm4, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm1, %zmm5, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13
	CT_BFLY_K_ZMM	%zmm2, %zmm6, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm3, %zmm7, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13

	/* Layer 2: len = 64, k = 2, 3 */
	vpbroadcastw	4(%rsi), %zmm16
	vpbroadcastw	6(%rsi), %zmm17
	vpbroadcastw	4(%rdx), %zmm20
	vpbroadcastw	6(%rdx), %zmm21
	CT_BFLY_K_ZMM	%zmm0, %zmm2, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm1, %zmm3, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13
	CT_BFLY_K_ZMM	%zmm4, %zmm6, %zmm17, %zmm21, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm5, %zmm7, %zmm17, %zmm21, %zmm11, %zmm12, %zmm13

	/* Layer 3: len = 32, k = 4..7 */
	vpbroadcastw	8(%rsi),  %zmm16
	vpbroadcastw	10(%rsi), %zmm17
	vpbroadcastw	12(%rsi), %zmm18
	vpbroadcastw	14(%rsi), %zmm19
	vpbroadcastw	8(%rdx),  %zmm20
	vpbroadcastw	10(%rdx), %zmm21
	vpbroadcastw	12(%rdx), %zmm22
	vpbroadcastw	14(%rdx), %zmm23
	CT_BFLY_K_ZMM	%zmm0, %zmm1, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm2, %zmm3, %zmm17, %zmm21, %zmm11, %zmm12, %zmm13
	CT_BFLY_K_ZMM	%zmm4, %zmm5, %zmm18, %zmm22, %zmm8,  %zmm9,  %zmm10
	CT_BFLY_K_ZMM	%zmm6, %zmm7, %zmm19, %zmm23, %zmm11, %zmm12, %zmm13

	/* Preload masks for in-zmm layers 4, 5, 6, 7. */
	movl		$0x0000FFFF, %eax
	kmovd		%eax, %k1			/* l4 lo */
	knotd		%k1, %k2			/* l4 hi */
	movl		$0x00FF00FF, %eax
	kmovd		%eax, %k3			/* l5 lo */
	knotd		%k3, %k4			/* l5 hi */
	movl		$0x0F0F0F0F, %eax
	kmovd		%eax, %k5			/* l6 lo */
	knotd		%k5, %k6			/* l6 hi */
	movl		$0x33333333, %eax
	kmovd		%eax, %k7			/* l7 lo */

	/* --- Layer 4 (len = 16) on all 8 ZMMs (k = 8..15) --- */
	.macro NTT_L4_PAIR za, zb, ia, ib
		vpbroadcastw	((8 + \ia) * 2)(%rsi), %zmm16
		vpbroadcastw	((8 + \ib) * 2)(%rsi), %zmm17
		vpbroadcastw	((8 + \ia) * 2)(%rdx), %zmm18
		vpbroadcastw	((8 + \ib) * 2)(%rdx), %zmm19
		vshufi64x2	$0x44, \za, \za, %zmm8
		vshufi64x2	$0xEE, \za, \za, %zmm9
		vshufi64x2	$0x44, \zb, \zb, %zmm11
		vshufi64x2	$0xEE, \zb, \zb, %zmm12
		FQMUL_K_AVX512	%zmm10, %zmm9,  %zmm16, %zmm18, %zmm20, %zmm21
		FQMUL_K_AVX512	%zmm13, %zmm12, %zmm17, %zmm19, %zmm22, %zmm23
		vpaddw		%zmm10, %zmm8,  \za{%k1}
		vpsubw		%zmm10, %zmm8,  \za{%k2}
		vpaddw		%zmm13, %zmm11, \zb{%k1}
		vpsubw		%zmm13, %zmm11, \zb{%k2}
	.endm
	NTT_L4_PAIR %zmm0, %zmm1, 0, 1
	NTT_L4_PAIR %zmm2, %zmm3, 2, 3
	NTT_L4_PAIR %zmm4, %zmm5, 4, 5
	NTT_L4_PAIR %zmm6, %zmm7, 6, 7

	/* --- Layer 5 (len = 8) on all 8 ZMMs (k = 16..31) --- */
	.macro NTT_L5_PAIR za, zb, ia, ib
		vpbroadcastw	((16 + 2 * \ia) * 2)(%rsi), %zmm16
		vpbroadcastw	((16 + 2 * \ia + 1) * 2)(%rsi), %zmm16{%k2}
		vpbroadcastw	((16 + 2 * \ib) * 2)(%rsi), %zmm17
		vpbroadcastw	((16 + 2 * \ib + 1) * 2)(%rsi), %zmm17{%k2}
		vpbroadcastw	((16 + 2 * \ia) * 2)(%rdx), %zmm18
		vpbroadcastw	((16 + 2 * \ia + 1) * 2)(%rdx), %zmm18{%k2}
		vpbroadcastw	((16 + 2 * \ib) * 2)(%rdx), %zmm19
		vpbroadcastw	((16 + 2 * \ib + 1) * 2)(%rdx), %zmm19{%k2}
		vshufi64x2	$0xA0, \za, \za, %zmm8
		vshufi64x2	$0xF5, \za, \za, %zmm9
		vshufi64x2	$0xA0, \zb, \zb, %zmm11
		vshufi64x2	$0xF5, \zb, \zb, %zmm12
		FQMUL_K_AVX512	%zmm10, %zmm9,  %zmm16, %zmm18, %zmm20, %zmm21
		FQMUL_K_AVX512	%zmm13, %zmm12, %zmm17, %zmm19, %zmm22, %zmm23
		vpaddw		%zmm10, %zmm8,  \za{%k3}
		vpsubw		%zmm10, %zmm8,  \za{%k4}
		vpaddw		%zmm13, %zmm11, \zb{%k3}
		vpsubw		%zmm13, %zmm11, \zb{%k4}
	.endm
	NTT_L5_PAIR %zmm0, %zmm1, 0, 1
	NTT_L5_PAIR %zmm2, %zmm3, 2, 3
	NTT_L5_PAIR %zmm4, %zmm5, 4, 5
	NTT_L5_PAIR %zmm6, %zmm7, 6, 7

	/* --- Layer 6 (len = 4) on all 8 ZMMs (k = 32..63) --- */
	vmovdqu16	64(%rsi),  %zmm24
	vmovdqu16	64(%rdx),  %zmm27
	vmovdqa64	.Lntt512_idx_l6(%rip), %zmm28
	vpbroadcastw	.Lmlkem_4w(%rip), %zmm22
	.macro NTT_L6_PAIR za, zb, do_last
		vpermw		%zmm24, %zmm28, %zmm16
		vpermw		%zmm27, %zmm28, %zmm18
		vpaddw		%zmm22, %zmm28, %zmm28
		vpermw		%zmm24, %zmm28, %zmm17
		vpermw		%zmm27, %zmm28, %zmm19
		.if !\do_last
			vpaddw	%zmm22, %zmm28, %zmm28
		.endif
		vpshufd		$0x44, \za, %zmm8
		vpshufd		$0xEE, \za, %zmm9
		vpshufd		$0x44, \zb, %zmm11
		vpshufd		$0xEE, \zb, %zmm12
		FQMUL_K_AVX512	%zmm10, %zmm9,  %zmm16, %zmm18, %zmm20, %zmm21
		FQMUL_K_AVX512	%zmm13, %zmm12, %zmm17, %zmm19, %zmm23, %zmm29
		vpaddw		%zmm10, %zmm8,  \za{%k5}
		vpsubw		%zmm10, %zmm8,  \za{%k6}
		vpaddw		%zmm13, %zmm11, \zb{%k5}
		vpsubw		%zmm13, %zmm11, \zb{%k6}
	.endm
	NTT_L6_PAIR %zmm0, %zmm1, 0
	NTT_L6_PAIR %zmm2, %zmm3, 0
	NTT_L6_PAIR %zmm4, %zmm5, 0
	NTT_L6_PAIR %zmm6, %zmm7, 1

	/* --- Layer 7 (len = 2) on all 8 ZMMs (k = 64..127) --- */
	vmovdqu16	128(%rsi), %zmm25
	vmovdqu16	192(%rsi), %zmm26
	vmovdqu16	128(%rdx), %zmm27
	vmovdqu16	192(%rdx), %zmm28
	vmovdqa64	.Lntt512_idx_l7(%rip), %zmm29
	vpbroadcastw	.Lmlkem_8w(%rip), %zmm23
	knotd		%k7, %k6			/* k7 = 0x33333333, k6 = 0xCCCCCCCC */
	.macro NTT_L7_PAIR za, zb, src_z, src_zq, reset_idx
		vpermw		\src_z,  %zmm29, %zmm16
		vpermw		\src_zq, %zmm29, %zmm18
		vpaddw		%zmm23, %zmm29, %zmm29
		vpermw		\src_z,  %zmm29, %zmm17
		vpermw		\src_zq, %zmm29, %zmm19
		.if \reset_idx == 1
			vmovdqa64 .Lntt512_idx_l7(%rip), %zmm29
		.elseif \reset_idx == 0
			vpaddw	%zmm23, %zmm29, %zmm29
		.endif
		vpshufd		$0xA0, \za, %zmm8
		vpshufd		$0xF5, \za, %zmm9
		vpshufd		$0xA0, \zb, %zmm11
		vpshufd		$0xF5, \zb, %zmm12
		FQMUL_K_AVX512	%zmm10, %zmm9,  %zmm16, %zmm18, %zmm20, %zmm21
		FQMUL_K_AVX512	%zmm13, %zmm12, %zmm17, %zmm19, %zmm22, %zmm24
		vpaddw		%zmm10, %zmm8,  \za{%k7}
		vpsubw		%zmm10, %zmm8,  \za{%k6}
		vpaddw		%zmm13, %zmm11, \zb{%k7}
		vpsubw		%zmm13, %zmm11, \zb{%k6}
	.endm
	NTT_L7_PAIR %zmm0, %zmm1, %zmm25, %zmm27, 0
	NTT_L7_PAIR %zmm2, %zmm3, %zmm25, %zmm27, 1
	NTT_L7_PAIR %zmm4, %zmm5, %zmm26, %zmm28, 0
	NTT_L7_PAIR %zmm6, %zmm7, %zmm26, %zmm28, 2

	vmovdqu16	%zmm0, (0*64)(%rdi)
	vmovdqu16	%zmm1, (1*64)(%rdi)
	vmovdqu16	%zmm2, (2*64)(%rdi)
	vmovdqu16	%zmm3, (3*64)(%rdi)
	vmovdqu16	%zmm4, (4*64)(%rdi)
	vmovdqu16	%zmm5, (5*64)(%rdi)
	vmovdqu16	%zmm6, (6*64)(%rdi)
	vmovdqu16	%zmm7, (7*64)(%rdi)

	.purgem NTT_L4_PAIR
	.purgem NTT_L5_PAIR
	.purgem NTT_L6_PAIR
	.purgem NTT_L7_PAIR
	vzeroupper
	ret
.size hw_mlkem768_ntt_avx512_asm, .-hw_mlkem768_ntt_avx512_asm

/*
 * void hw_mlkem768_invntt_avx512_asm(int16_t r[256], const int16_t zetas[128]);
 *
 * Full 256-coeff polynomial fits in zmm0..zmm7. Lazy Barrett (only once after layer 5,
 * proven overflow-free for |x| <= 3329 because max|fqmul(any, |z|<=1664)| = 2490 < 0.75q
 * and 8*q = 26632 < 32767) + precomputed zeta*qinv on all 7 layers and final f = 1441.
 */
.p2align 4
.globl hw_mlkem768_invntt_avx512_asm
.type hw_mlkem768_invntt_avx512_asm, @function
hw_mlkem768_invntt_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	leaq		.Lmlkem_zetas_qinv(%rip), %rdx

	vmovdqu16	(0*64)(%rdi), %zmm0
	vmovdqu16	(1*64)(%rdi), %zmm1
	vmovdqu16	(2*64)(%rdi), %zmm2
	vmovdqu16	(3*64)(%rdi), %zmm3
	vmovdqu16	(4*64)(%rdi), %zmm4
	vmovdqu16	(5*64)(%rdi), %zmm5
	vmovdqu16	(6*64)(%rdi), %zmm6
	vmovdqu16	(7*64)(%rdi), %zmm7

	movl		$0x0000FFFF, %eax
	kmovd		%eax, %k1
	knotd		%k1, %k2
	movl		$0x00FF00FF, %eax
	kmovd		%eax, %k3
	knotd		%k3, %k4
	movl		$0x0F0F0F0F, %eax
	kmovd		%eax, %k5
	knotd		%k5, %k6
	movl		$0x33333333, %eax
	kmovd		%eax, %k7

	/* --- Layer 7 (len = 2): k = 127 down to 64 (no Barrett) --- */
	vmovdqu16	192(%rsi), %zmm25		/* zetas[96..127] */
	vmovdqu16	128(%rsi), %zmm26		/* zetas[64..95] */
	vmovdqu16	192(%rdx), %zmm27		/* zq[96..127] */
	vmovdqu16	128(%rdx), %zmm30		/* zq[64..95] */
	vmovdqa64	.Linv512_idx_l7(%rip), %zmm24
	vpbroadcastw	.Lmlkem_8w(%rip), %zmm23

	.macro GS_NB_IN_ZMM z, zeta, zetaq, lo, hi, diff, t, u, v, klo, khi
		vpaddw		\hi, \lo, \z{\klo}
		vpsubw		\lo, \hi, \diff
		FQMUL_K_AVX512	\u, \diff, \zeta, \zetaq, \t, \v
		vmovdqu16	\u, \z{\khi}
	.endm

	knotd		%k7, %k6
	.macro INV_L7_PAIR za, zb, src_z, src_zq, reset_idx
		vpermw		\src_z,  %zmm24, %zmm16
		vpermw		\src_zq, %zmm24, %zmm18
		vpsubw		%zmm23, %zmm24, %zmm24
		vpermw		\src_z,  %zmm24, %zmm17
		vpermw		\src_zq, %zmm24, %zmm19
		.if \reset_idx == 1
			vmovdqa64 .Linv512_idx_l7(%rip), %zmm24
		.elseif \reset_idx == 0
			vpsubw	%zmm23, %zmm24, %zmm24
		.endif
		vpshufd		$0xA0, \za, %zmm8
		vpshufd		$0xF5, \za, %zmm9
		vpshufd		$0xA0, \zb, %zmm11
		vpshufd		$0xF5, \zb, %zmm12
		GS_NB_IN_ZMM	\za, %zmm16, %zmm18, %zmm8,  %zmm9,  %zmm10, %zmm14, %zmm20, %zmm21, %k7, %k6
		GS_NB_IN_ZMM	\zb, %zmm17, %zmm19, %zmm11, %zmm12, %zmm13, %zmm15, %zmm22, %zmm21, %k7, %k6
	.endm
	INV_L7_PAIR %zmm0, %zmm1, %zmm25, %zmm27, 0
	INV_L7_PAIR %zmm2, %zmm3, %zmm25, %zmm27, 1
	INV_L7_PAIR %zmm4, %zmm5, %zmm26, %zmm30, 0
	INV_L7_PAIR %zmm6, %zmm7, %zmm26, %zmm30, 2

	/* --- Layer 6 (len = 4): k = 63 down to 32 (no Barrett) --- */
	knotd		%k5, %k6
	vmovdqu16	64(%rsi), %zmm25
	vmovdqu16	64(%rdx), %zmm27
	vmovdqa64	.Linv512_idx_l6(%rip), %zmm24
	vpbroadcastw	.Lmlkem_4w(%rip), %zmm23
	.macro INV_L6_PAIR za, zb, do_last
		vpermw		%zmm25, %zmm24, %zmm16
		vpermw		%zmm27, %zmm24, %zmm18
		vpsubw		%zmm23, %zmm24, %zmm24
		vpermw		%zmm25, %zmm24, %zmm17
		vpermw		%zmm27, %zmm24, %zmm19
		.if !\do_last
			vpsubw	%zmm23, %zmm24, %zmm24
		.endif
		vpshufd		$0x44, \za, %zmm8
		vpshufd		$0xEE, \za, %zmm9
		vpshufd		$0x44, \zb, %zmm11
		vpshufd		$0xEE, \zb, %zmm12
		GS_NB_IN_ZMM	\za, %zmm16, %zmm18, %zmm8,  %zmm9,  %zmm10, %zmm14, %zmm20, %zmm21, %k5, %k6
		GS_NB_IN_ZMM	\zb, %zmm17, %zmm19, %zmm11, %zmm12, %zmm13, %zmm15, %zmm22, %zmm21, %k5, %k6
	.endm
	INV_L6_PAIR %zmm0, %zmm1, 0
	INV_L6_PAIR %zmm2, %zmm3, 0
	INV_L6_PAIR %zmm4, %zmm5, 0
	INV_L6_PAIR %zmm6, %zmm7, 1

	/* --- Layer 5 (len = 8): k = 31 down to 16 (no Barrett) --- */
	.macro INV_L5_PAIR za, zb, ia, ib
		vpbroadcastw	((31 - 2 * \ia) * 2)(%rsi), %zmm16
		vpbroadcastw	((31 - 2 * \ia - 1) * 2)(%rsi), %zmm16{%k2}
		vpbroadcastw	((31 - 2 * \ib) * 2)(%rsi), %zmm17
		vpbroadcastw	((31 - 2 * \ib - 1) * 2)(%rsi), %zmm17{%k2}
		vpbroadcastw	((31 - 2 * \ia) * 2)(%rdx), %zmm18
		vpbroadcastw	((31 - 2 * \ia - 1) * 2)(%rdx), %zmm18{%k2}
		vpbroadcastw	((31 - 2 * \ib) * 2)(%rdx), %zmm19
		vpbroadcastw	((31 - 2 * \ib - 1) * 2)(%rdx), %zmm19{%k2}
		vshufi64x2	$0xA0, \za, \za, %zmm8
		vshufi64x2	$0xF5, \za, \za, %zmm9
		vshufi64x2	$0xA0, \zb, \zb, %zmm11
		vshufi64x2	$0xF5, \zb, \zb, %zmm12
		GS_NB_IN_ZMM	\za, %zmm16, %zmm18, %zmm8,  %zmm9,  %zmm10, %zmm14, %zmm20, %zmm21, %k3, %k4
		GS_NB_IN_ZMM	\zb, %zmm17, %zmm19, %zmm11, %zmm12, %zmm13, %zmm15, %zmm22, %zmm21, %k3, %k4
	.endm
	INV_L5_PAIR %zmm0, %zmm1, 0, 1
	INV_L5_PAIR %zmm2, %zmm3, 2, 3
	INV_L5_PAIR %zmm4, %zmm5, 4, 5
	INV_L5_PAIR %zmm6, %zmm7, 6, 7

	/* Single Barrett pass after layer 5: brings all 256 coeffs back into [-1664, 1664]. */
	BARRETT_AVX512	%zmm0, %zmm8
	BARRETT_AVX512	%zmm1, %zmm9
	BARRETT_AVX512	%zmm2, %zmm10
	BARRETT_AVX512	%zmm3, %zmm11
	BARRETT_AVX512	%zmm4, %zmm12
	BARRETT_AVX512	%zmm5, %zmm13
	BARRETT_AVX512	%zmm6, %zmm14
	BARRETT_AVX512	%zmm7, %zmm15

	/* --- Layer 4 (len = 16): k = 15 down to 8 (no Barrett) --- */
	.macro INV_L4_PAIR za, zb, ia, ib
		vpbroadcastw	((15 - \ia) * 2)(%rsi), %zmm16
		vpbroadcastw	((15 - \ib) * 2)(%rsi), %zmm17
		vpbroadcastw	((15 - \ia) * 2)(%rdx), %zmm18
		vpbroadcastw	((15 - \ib) * 2)(%rdx), %zmm19
		vshufi64x2	$0x44, \za, \za, %zmm8
		vshufi64x2	$0xEE, \za, \za, %zmm9
		vshufi64x2	$0x44, \zb, \zb, %zmm11
		vshufi64x2	$0xEE, \zb, \zb, %zmm12
		GS_NB_IN_ZMM	\za, %zmm16, %zmm18, %zmm8,  %zmm9,  %zmm10, %zmm14, %zmm20, %zmm21, %k1, %k2
		GS_NB_IN_ZMM	\zb, %zmm17, %zmm19, %zmm11, %zmm12, %zmm13, %zmm15, %zmm22, %zmm21, %k1, %k2
	.endm
	INV_L4_PAIR %zmm0, %zmm1, 0, 1
	INV_L4_PAIR %zmm2, %zmm3, 2, 3
	INV_L4_PAIR %zmm4, %zmm5, 4, 5
	INV_L4_PAIR %zmm6, %zmm7, 6, 7

	/* --- Layer 3 (len = 32): k = 7, 6, 5, 4 (no Barrett) --- */
	vpbroadcastw	14(%rsi), %zmm16
	vpbroadcastw	12(%rsi), %zmm17
	vpbroadcastw	10(%rsi), %zmm18
	vpbroadcastw	8(%rsi),  %zmm19
	vpbroadcastw	14(%rdx), %zmm20
	vpbroadcastw	12(%rdx), %zmm21
	vpbroadcastw	10(%rdx), %zmm22
	vpbroadcastw	8(%rdx),  %zmm23
	GS_BFLY_NB_K_ZMM	%zmm0, %zmm1, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm2, %zmm3, %zmm17, %zmm21, %zmm11, %zmm12, %zmm13
	GS_BFLY_NB_K_ZMM	%zmm4, %zmm5, %zmm18, %zmm22, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm6, %zmm7, %zmm19, %zmm23, %zmm11, %zmm12, %zmm13

	/* --- Layer 2 (len = 64): k = 3, 2 (no Barrett) --- */
	vpbroadcastw	6(%rsi), %zmm16
	vpbroadcastw	4(%rsi), %zmm17
	vpbroadcastw	6(%rdx), %zmm20
	vpbroadcastw	4(%rdx), %zmm21
	GS_BFLY_NB_K_ZMM	%zmm0, %zmm2, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm1, %zmm3, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13
	GS_BFLY_NB_K_ZMM	%zmm4, %zmm6, %zmm17, %zmm21, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm5, %zmm7, %zmm17, %zmm21, %zmm11, %zmm12, %zmm13

	/* --- Layer 1 (len = 128): k = 1 (no Barrett) --- */
	vpbroadcastw	2(%rsi), %zmm16
	vpbroadcastw	2(%rdx), %zmm20
	GS_BFLY_NB_K_ZMM	%zmm0, %zmm4, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm1, %zmm5, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13
	GS_BFLY_NB_K_ZMM	%zmm2, %zmm6, %zmm16, %zmm20, %zmm8,  %zmm9,  %zmm10
	GS_BFLY_NB_K_ZMM	%zmm3, %zmm7, %zmm16, %zmm20, %zmm11, %zmm12, %zmm13

	/* --- Scale all 256 coefficients by f = 1441 (f_qinv = -10079) --- */
	vpbroadcastw	.Lmlkem_f(%rip), %zmm16
	vpbroadcastw	.Lmlkem_f_qinv(%rip), %zmm17
	FQMUL_K_AVX512	%zmm0, %zmm0, %zmm16, %zmm17, %zmm8,  %zmm9
	FQMUL_K_AVX512	%zmm1, %zmm1, %zmm16, %zmm17, %zmm10, %zmm11
	FQMUL_K_AVX512	%zmm2, %zmm2, %zmm16, %zmm17, %zmm12, %zmm13
	FQMUL_K_AVX512	%zmm3, %zmm3, %zmm16, %zmm17, %zmm14, %zmm15
	FQMUL_K_AVX512	%zmm4, %zmm4, %zmm16, %zmm17, %zmm8,  %zmm9
	FQMUL_K_AVX512	%zmm5, %zmm5, %zmm16, %zmm17, %zmm10, %zmm11
	FQMUL_K_AVX512	%zmm6, %zmm6, %zmm16, %zmm17, %zmm12, %zmm13
	FQMUL_K_AVX512	%zmm7, %zmm7, %zmm16, %zmm17, %zmm14, %zmm15

	vmovdqu16	%zmm0, (0*64)(%rdi)
	vmovdqu16	%zmm1, (1*64)(%rdi)
	vmovdqu16	%zmm2, (2*64)(%rdi)
	vmovdqu16	%zmm3, (3*64)(%rdi)
	vmovdqu16	%zmm4, (4*64)(%rdi)
	vmovdqu16	%zmm5, (5*64)(%rdi)
	vmovdqu16	%zmm6, (6*64)(%rdi)
	vmovdqu16	%zmm7, (7*64)(%rdi)

	.purgem GS_NB_IN_ZMM
	.purgem INV_L7_PAIR
	.purgem INV_L6_PAIR
	.purgem INV_L5_PAIR
	.purgem INV_L4_PAIR
	vzeroupper
	ret
.size hw_mlkem768_invntt_avx512_asm, .-hw_mlkem768_invntt_avx512_asm

/*
 * void hw_mlkem768_basemul_acc_avx512_asm(int16_t r[256], const int16_t a[3*256],
 *                                         const int16_t b[3*256], const int16_t zetas[128]);
 *
 * Uses delayed 32-bit vpmaddwd accumulation across all 3 polyvec lanes, then a single
 * 32-bit Montgomery reduction per output polynomial pair (saves 2/3 of all reductions!).
 * Processes 32 coefficients per iteration (8 iterations total).
 */
.macro MRED32_ZMM dst, t
	vpmulld		%zmm27, \dst, \t
	vpslld		$16, \t, \t
	vpsrad		$16, \t, \t
	vpmulld		%zmm26, \t, \t
	vpsubd		\t, \dst, \dst
	vpsrad		$16, \dst, \dst
.endm

.macro BASEMUL_ACC_32_STEP aoff, boff, acc00, acc11, accodd
	vmovdqu16	\aoff(%rsi, %rax), %zmm0
	vmovdqu16	\boff(%rdx, %rax), %zmm1
	vpshufb		%zmm23, %zmm1, %zmm2		/* swap (b0, b1) -> (b1, b0) */
	vpandd		%zmm25, %zmm0, %zmm3		/* even words of a, odd = 0 */
	vpandd		%zmm24, %zmm0, %zmm4		/* odd words of a, even = 0 */
	vpmaddwd	%zmm2, %zmm0, %zmm5		/* a0*b1 + a1*b0 */
	vpmaddwd	%zmm1, %zmm3, %zmm6		/* a0*b0 */
	vpmaddwd	%zmm1, %zmm4, %zmm7		/* a1*b1 */
	vpaddd		%zmm5, \accodd, \accodd
	vpaddd		%zmm6, \acc00, \acc00
	vpaddd		%zmm7, \acc11, \acc11
.endm

.p2align 4
.globl hw_mlkem768_basemul_acc_avx512_asm
.type hw_mlkem768_basemul_acc_avx512_asm, @function
hw_mlkem768_basemul_acc_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vpbroadcastd	.Lmlkem_qinv_d(%rip), %zmm27
	vpbroadcastd	.Lmlkem_q_d(%rip), %zmm26
	vpbroadcastd	.Lmlkem_lo16_mask(%rip), %zmm25
	vpbroadcastd	.Lmlkem_hi16_mask(%rip), %zmm24
	vmovdqa64	.Lbm512_swap(%rip), %zmm23
	vmovdqa64	.Lbm512_zidx_d(%rip), %zmm22
	vmovdqu16	128(%rcx), %zmm21		/* zetas[64..95] */
	vmovdqu16	192(%rcx), %zmm20		/* zetas[96..127] */
	leaq		.Lmlkem_zetas_qinv(%rip), %r8
	vmovdqu16	128(%r8), %zmm19		/* zq[64..95] */
	vmovdqu16	192(%r8), %zmm18		/* zq[96..127] */
	vpbroadcastw	.Lmlkem_8w(%rip), %zmm17
	movl		$0x44444444, %eax		/* negate low words of odd pairs (word 2 mod 4) */
	kmovd		%eax, %k2
	vpxorq		%zmm16, %zmm16, %zmm16

	xorl		%eax, %eax
.Lbm512_loop_lo:
	/* Compute zeta vector [z0, -z0, z1, -z1, ...] in low 16 bits of each dword */
	vpermw		%zmm21, %zmm22, %zmm14
	vpermw		%zmm19, %zmm22, %zmm15
	vpsubw		%zmm14, %zmm16, %zmm14{%k2}
	vpsubw		%zmm15, %zmm16, %zmm15{%k2}
	vpaddw		%zmm17, %zmm22, %zmm22

	vmovdqu16	0(%rsi, %rax), %zmm0
	vmovdqu16	0(%rdx, %rax), %zmm1
	vpshufb		%zmm23, %zmm1, %zmm2
	vpandd		%zmm25, %zmm0, %zmm3
	vpandd		%zmm24, %zmm0, %zmm4
	vpmaddwd	%zmm2, %zmm0, %zmm10		/* sodd */
	vpmaddwd	%zmm1, %zmm3, %zmm8		/* s00 */
	vpmaddwd	%zmm1, %zmm4, %zmm9		/* s11 */
	BASEMUL_ACC_32_STEP	512,  512,  %zmm8, %zmm9, %zmm10
	BASEMUL_ACC_32_STEP	1024, 1024, %zmm8, %zmm9, %zmm10

	MRED32_ZMM	%zmm8,  %zmm11
	MRED32_ZMM	%zmm9,  %zmm12
	MRED32_ZMM	%zmm10, %zmm13
	FQMUL_K_AVX512	%zmm9, %zmm9, %zmm14, %zmm15, %zmm11, %zmm12
	vpaddw		%zmm8, %zmm9, %zmm8
	vpslld		$16, %zmm10, %zmm10
	vpandd		%zmm25, %zmm8, %zmm8
	vpord		%zmm10, %zmm8, %zmm8
	BARRETT_AVX512	%zmm8, %zmm2
	vmovdqu16	%zmm8, (%rdi, %rax)
	addq		$64, %rax
	cmpq		$256, %rax
	jb		.Lbm512_loop_lo

	vmovdqa64	.Lbm512_zidx_d(%rip), %zmm22
.Lbm512_loop_hi:
	vpermw		%zmm20, %zmm22, %zmm14
	vpermw		%zmm18, %zmm22, %zmm15
	vpsubw		%zmm14, %zmm16, %zmm14{%k2}
	vpsubw		%zmm15, %zmm16, %zmm15{%k2}
	vpaddw		%zmm17, %zmm22, %zmm22

	vmovdqu16	0(%rsi, %rax), %zmm0
	vmovdqu16	0(%rdx, %rax), %zmm1
	vpshufb		%zmm23, %zmm1, %zmm2
	vpandd		%zmm25, %zmm0, %zmm3
	vpandd		%zmm24, %zmm0, %zmm4
	vpmaddwd	%zmm2, %zmm0, %zmm10
	vpmaddwd	%zmm1, %zmm3, %zmm8
	vpmaddwd	%zmm1, %zmm4, %zmm9
	BASEMUL_ACC_32_STEP	512,  512,  %zmm8, %zmm9, %zmm10
	BASEMUL_ACC_32_STEP	1024, 1024, %zmm8, %zmm9, %zmm10

	MRED32_ZMM	%zmm8,  %zmm11
	MRED32_ZMM	%zmm9,  %zmm12
	MRED32_ZMM	%zmm10, %zmm13
	FQMUL_K_AVX512	%zmm9, %zmm9, %zmm14, %zmm15, %zmm11, %zmm12
	vpaddw		%zmm8, %zmm9, %zmm8
	vpslld		$16, %zmm10, %zmm10
	vpandd		%zmm25, %zmm8, %zmm8
	vpord		%zmm10, %zmm8, %zmm8
	BARRETT_AVX512	%zmm8, %zmm2
	vmovdqu16	%zmm8, (%rdi, %rax)
	addq		$64, %rax
	cmpq		$512, %rax
	jb		.Lbm512_loop_hi

	.purgem MRED32_ZMM
	.purgem BASEMUL_ACC_32_STEP
	vzeroupper
	ret
.size hw_mlkem768_basemul_acc_avx512_asm, .-hw_mlkem768_basemul_acc_avx512_asm

/*
 * void hw_mlkem768_poly_reduce_avx512_asm(int16_t r[256]);
 */
.p2align 4
.globl hw_mlkem768_poly_reduce_avx512_asm
.type hw_mlkem768_poly_reduce_avx512_asm, @function
hw_mlkem768_poly_reduce_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28

	vmovdqu16	(0*64)(%rdi), %zmm0
	vmovdqu16	(1*64)(%rdi), %zmm1
	vmovdqu16	(2*64)(%rdi), %zmm2
	vmovdqu16	(3*64)(%rdi), %zmm3
	vmovdqu16	(4*64)(%rdi), %zmm4
	vmovdqu16	(5*64)(%rdi), %zmm5
	vmovdqu16	(6*64)(%rdi), %zmm6
	vmovdqu16	(7*64)(%rdi), %zmm7

	BARRETT_AVX512	%zmm0, %zmm8
	BARRETT_AVX512	%zmm1, %zmm9
	BARRETT_AVX512	%zmm2, %zmm10
	BARRETT_AVX512	%zmm3, %zmm11
	BARRETT_AVX512	%zmm4, %zmm8
	BARRETT_AVX512	%zmm5, %zmm9
	BARRETT_AVX512	%zmm6, %zmm10
	BARRETT_AVX512	%zmm7, %zmm11

	vmovdqu16	%zmm0, (0*64)(%rdi)
	vmovdqu16	%zmm1, (1*64)(%rdi)
	vmovdqu16	%zmm2, (2*64)(%rdi)
	vmovdqu16	%zmm3, (3*64)(%rdi)
	vmovdqu16	%zmm4, (4*64)(%rdi)
	vmovdqu16	%zmm5, (5*64)(%rdi)
	vmovdqu16	%zmm6, (6*64)(%rdi)
	vmovdqu16	%zmm7, (7*64)(%rdi)
	vzeroupper
	ret
.size hw_mlkem768_poly_reduce_avx512_asm, .-hw_mlkem768_poly_reduce_avx512_asm

/*
 * void hw_mlkem768_poly_tomont_avx512_asm(int16_t r[256]);
 */
.p2align 4
.globl hw_mlkem768_poly_tomont_avx512_asm
.type hw_mlkem768_poly_tomont_avx512_asm, @function
hw_mlkem768_poly_tomont_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_mont_f(%rip), %zmm16
	vpbroadcastw	.Lmlkem_mont_f_qinv(%rip), %zmm17

	vmovdqu16	(0*64)(%rdi), %zmm0
	vmovdqu16	(1*64)(%rdi), %zmm1
	vmovdqu16	(2*64)(%rdi), %zmm2
	vmovdqu16	(3*64)(%rdi), %zmm3
	vmovdqu16	(4*64)(%rdi), %zmm4
	vmovdqu16	(5*64)(%rdi), %zmm5
	vmovdqu16	(6*64)(%rdi), %zmm6
	vmovdqu16	(7*64)(%rdi), %zmm7

	FQMUL_K_AVX512	%zmm0, %zmm0, %zmm16, %zmm17, %zmm8,  %zmm9
	FQMUL_K_AVX512	%zmm1, %zmm1, %zmm16, %zmm17, %zmm10, %zmm11
	FQMUL_K_AVX512	%zmm2, %zmm2, %zmm16, %zmm17, %zmm12, %zmm13
	FQMUL_K_AVX512	%zmm3, %zmm3, %zmm16, %zmm17, %zmm14, %zmm15
	FQMUL_K_AVX512	%zmm4, %zmm4, %zmm16, %zmm17, %zmm8,  %zmm9
	FQMUL_K_AVX512	%zmm5, %zmm5, %zmm16, %zmm17, %zmm10, %zmm11
	FQMUL_K_AVX512	%zmm6, %zmm6, %zmm16, %zmm17, %zmm12, %zmm13
	FQMUL_K_AVX512	%zmm7, %zmm7, %zmm16, %zmm17, %zmm14, %zmm15

	vmovdqu16	%zmm0, (0*64)(%rdi)
	vmovdqu16	%zmm1, (1*64)(%rdi)
	vmovdqu16	%zmm2, (2*64)(%rdi)
	vmovdqu16	%zmm3, (3*64)(%rdi)
	vmovdqu16	%zmm4, (4*64)(%rdi)
	vmovdqu16	%zmm5, (5*64)(%rdi)
	vmovdqu16	%zmm6, (6*64)(%rdi)
	vmovdqu16	%zmm7, (7*64)(%rdi)
	vzeroupper
	ret
.size hw_mlkem768_poly_tomont_avx512_asm, .-hw_mlkem768_poly_tomont_avx512_asm

/* Helper: canonicalize 32 int16 coefficients in zmm a to [0, q-1].
 * BARRETT_AVX512 always outputs [-1664, 1664] for every int16_t, so one caddq suffices. */
.macro CSUBQ_AVX512 a, t
	BARRETT_AVX512	\a, \t
	vpsraw		$15, \a, \t
	vpandq		%zmm31, \t, \t
	vpaddw		\t, \a, \a
.endm

/*
 * void hw_mlkem768_poly_tobytes_avx512_asm(uint8_t r[384], const int16_t a[256]);
 * Packs 32 coeffs -> 48 bytes per iteration (8 iterations).
 */
.p2align 4
.globl hw_mlkem768_poly_tobytes_avx512_asm
.type hw_mlkem768_poly_tobytes_avx512_asm, @function
hw_mlkem768_poly_tobytes_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vmovdqa64	.Ltb512_pack12(%rip), %zmm27
	vmovdqa64	.Ltb512_shuf12(%rip), %zmm26
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ltb512_loop:
	vmovdqu16	(%rsi, %rax), %zmm0
	CSUBQ_AVX512	%zmm0, %zmm1
	vpmaddwd	%zmm27, %zmm0, %zmm0
	vpshufb		%zmm26, %zmm0, %zmm0
	/* Each 128-bit lane holds 12 packed bytes at offsets 0..11 */
	vmovq		%xmm0, (%rdi, %rcx)
	vpextrd		$2, %xmm0, 8(%rdi, %rcx)
	vextracti32x4	$1, %zmm0, %xmm1
	vmovq		%xmm1, 12(%rdi, %rcx)
	vpextrd		$2, %xmm1, 20(%rdi, %rcx)
	vextracti32x4	$2, %zmm0, %xmm2
	vmovq		%xmm2, 24(%rdi, %rcx)
	vpextrd		$2, %xmm2, 32(%rdi, %rcx)
	vextracti32x4	$3, %zmm0, %xmm3
	vmovq		%xmm3, 36(%rdi, %rcx)
	vpextrd		$2, %xmm3, 44(%rdi, %rcx)
	addq		$64, %rax
	addq		$48, %rcx
	cmpq		$512, %rax
	jb		.Ltb512_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_tobytes_avx512_asm, .-hw_mlkem768_poly_tobytes_avx512_asm

/*
 * void hw_mlkem768_poly_compress4_avx512_asm(uint8_t r[128], const int16_t a[256]);
 * Exact Compress_4(x) = (((x << 4) + 1664) * 315) >> 20 & 0x0f using vpmulhuw >> 4.
 * Packs 32 coeffs -> 16 bytes per iteration (8 iterations = 128 B).
 */
.p2align 4
.globl hw_mlkem768_poly_compress4_avx512_asm
.type hw_mlkem768_poly_compress4_avx512_asm, @function
hw_mlkem768_poly_compress4_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vpbroadcastw	.Lmlkem_1664(%rip), %zmm27
	vpbroadcastw	.Lmlkem_315(%rip), %zmm26
	vpbroadcastw	.Lmlkem_15(%rip), %zmm25
	vpbroadcastd	.Lmlkem_pack4(%rip), %zmm24
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Lc4_512_loop:
	vmovdqu16	(%rsi, %rax), %zmm0
	vmovdqu16	64(%rsi, %rax), %zmm2
	CSUBQ_AVX512	%zmm0, %zmm1
	CSUBQ_AVX512	%zmm2, %zmm3
	vpsllw		$4, %zmm0, %zmm0
	vpsllw		$4, %zmm2, %zmm2
	vpaddw		%zmm27, %zmm0, %zmm0
	vpaddw		%zmm27, %zmm2, %zmm2
	vpmulhuw	%zmm26, %zmm0, %zmm0
	vpmulhuw	%zmm26, %zmm2, %zmm2
	vpsrlw		$4, %zmm0, %zmm0
	vpsrlw		$4, %zmm2, %zmm2
	vpandq		%zmm25, %zmm0, %zmm0
	vpandq		%zmm25, %zmm2, %zmm2
	vpmaddwd	%zmm24, %zmm0, %zmm0
	vpmaddwd	%zmm24, %zmm2, %zmm2
	vpmovdb		%zmm0, (%rdi, %rcx)
	vpmovdb		%zmm2, 16(%rdi, %rcx)
	addq		$128, %rax
	addq		$32, %rcx
	cmpq		$512, %rax
	jb		.Lc4_512_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_compress4_avx512_asm, .-hw_mlkem768_poly_compress4_avx512_asm

/*
 * void hw_mlkem768_polyvec_compress10_avx512_asm(uint8_t r[960], const int16_t a[3*256]);
 * Exact Compress_10(x) = ((x * 161271 + 261911) >> 19) & 0x3ff using signed 32-bit vpmulld.
 * Processes 32 coeffs -> 40 bytes per iteration (24 iterations = 768 coeffs -> 960 B).
 */
.p2align 4
.globl hw_mlkem768_polyvec_compress10_avx512_asm
.type hw_mlkem768_polyvec_compress10_avx512_asm, @function
hw_mlkem768_polyvec_compress10_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vpbroadcastd	.Lmlkem_c10_mul(%rip), %zmm27
	vpbroadcastd	.Lmlkem_c10_add(%rip), %zmm26
	vpbroadcastd	.Lmlkem_1023(%rip), %zmm25
	vpbroadcastq	.Lmlkem_c10_mask20(%rip), %zmm24
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Lc10_512_loop:
	vmovdqu16	(%rsi, %rax), %zmm0		/* 32 int16 coeffs */
	CSUBQ_AVX512	%zmm0, %zmm1
	vextracti64x4	$1, %zmm0, %ymm2		/* upper 16 coeffs */
	vpmovzxwd	%ymm0, %zmm0			/* lower 16 coeffs as u32 */
	vpmovzxwd	%ymm2, %zmm2			/* upper 16 coeffs as u32 */
	vpmulld		%zmm27, %zmm0, %zmm0
	vpmulld		%zmm27, %zmm2, %zmm2
	vpaddd		%zmm26, %zmm0, %zmm0
	vpaddd		%zmm26, %zmm2, %zmm2
	vpsrld		$19, %zmm0, %zmm0
	vpsrld		$19, %zmm2, %zmm2
	vpandd		%zmm25, %zmm0, %zmm0
	vpandd		%zmm25, %zmm2, %zmm2

	/* Pack 4 x 10-bit values -> 40 bits in low 5 bytes of q0 of each 128b lane */
	vpsrldq		$4, %zmm0, %zmm1
	vpsrldq		$4, %zmm2, %zmm3
	vpslld		$10, %zmm1, %zmm1
	vpslld		$10, %zmm3, %zmm3
	vpord		%zmm1, %zmm0, %zmm0
	vpord		%zmm3, %zmm2, %zmm2
	vpandd		%zmm24, %zmm0, %zmm0
	vpandd		%zmm24, %zmm2, %zmm2
	vpsrldq		$8, %zmm0, %zmm1
	vpsrldq		$8, %zmm2, %zmm3
	vpsllq		$20, %zmm1, %zmm1
	vpsllq		$20, %zmm3, %zmm3
	vporq		%zmm1, %zmm0, %zmm0
	vporq		%zmm3, %zmm2, %zmm2

	vmovq		%xmm0, %r8
	movl		%r8d, (%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 4(%rdi, %rcx)
	vextracti32x4	$1, %zmm0, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 5(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 9(%rdi, %rcx)
	vextracti32x4	$2, %zmm0, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 10(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 14(%rdi, %rcx)
	vextracti32x4	$3, %zmm0, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 15(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 19(%rdi, %rcx)

	vmovq		%xmm2, %r8
	movl		%r8d, 20(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 24(%rdi, %rcx)
	vextracti32x4	$1, %zmm2, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 25(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 29(%rdi, %rcx)
	vextracti32x4	$2, %zmm2, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 30(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 34(%rdi, %rcx)
	vextracti32x4	$3, %zmm2, %xmm1
	vmovq		%xmm1, %r8
	movl		%r8d, 35(%rdi, %rcx)
	shrq		$32, %r8
	movb		%r8b, 39(%rdi, %rcx)

	addq		$64, %rax
	addq		$40, %rcx
	cmpq		$1536, %rax
	jb		.Lc10_512_loop
	vzeroupper
	ret
.size hw_mlkem768_polyvec_compress10_avx512_asm, .-hw_mlkem768_polyvec_compress10_avx512_asm

/* ============================================================================
 * Register-resident AVX-512F+VL Keccak-f[1600] (4-way YMM-EVEX & 8-way ZMM)
 *
 * Uses zero stack spills:
 *   r0..r24  = Keccak state A[0..24] (25 registers)
 *   r25..r29 = Theta parity C[0..4]
 *   r30, r31 = scratch temporaries
 *
 * Uses vprolq (single-instruction 64-bit rotate), vpternlogq $0x96 (3-input XOR),
 * and vpternlogq $0xD2 (Chi: a ^ (~b & c)).
 * ============================================================================ */

.macro KECCAK_ROUND_EVEX r
	/* Theta C[0..4] = A[x] ^ A[x+5] ^ A[x+10] ^ A[x+15] ^ A[x+20] */
	vmovdqa64	%\r\()0,  %\r\()25
	vpternlogq	$0x96, %\r\()10, %\r\()5,  %\r\()25
	vpternlogq	$0x96, %\r\()20, %\r\()15, %\r\()25

	vmovdqa64	%\r\()1,  %\r\()26
	vpternlogq	$0x96, %\r\()11, %\r\()6,  %\r\()26
	vpternlogq	$0x96, %\r\()21, %\r\()16, %\r\()26

	vmovdqa64	%\r\()2,  %\r\()27
	vpternlogq	$0x96, %\r\()12, %\r\()7,  %\r\()27
	vpternlogq	$0x96, %\r\()22, %\r\()17, %\r\()27

	vmovdqa64	%\r\()3,  %\r\()28
	vpternlogq	$0x96, %\r\()13, %\r\()8,  %\r\()28
	vpternlogq	$0x96, %\r\()23, %\r\()18, %\r\()28

	vmovdqa64	%\r\()4,  %\r\()29
	vpternlogq	$0x96, %\r\()14, %\r\()9,  %\r\()29
	vpternlogq	$0x96, %\r\()24, %\r\()19, %\r\()29

	/* Theta D[x] and column XOR */
	vprolq		$1, %\r\()26, %\r\()30
	vpxorq		%\r\()29, %\r\()30, %\r\()30
	vpxorq		%\r\()30, %\r\()0,  %\r\()0
	vpxorq		%\r\()30, %\r\()5,  %\r\()5
	vpxorq		%\r\()30, %\r\()10, %\r\()10
	vpxorq		%\r\()30, %\r\()15, %\r\()15
	vpxorq		%\r\()30, %\r\()20, %\r\()20

	vprolq		$1, %\r\()27, %\r\()30
	vpxorq		%\r\()25, %\r\()30, %\r\()30
	vpxorq		%\r\()30, %\r\()1,  %\r\()1
	vpxorq		%\r\()30, %\r\()6,  %\r\()6
	vpxorq		%\r\()30, %\r\()11, %\r\()11
	vpxorq		%\r\()30, %\r\()16, %\r\()16
	vpxorq		%\r\()30, %\r\()21, %\r\()21

	vprolq		$1, %\r\()28, %\r\()30
	vpxorq		%\r\()26, %\r\()30, %\r\()30
	vpxorq		%\r\()30, %\r\()2,  %\r\()2
	vpxorq		%\r\()30, %\r\()7,  %\r\()7
	vpxorq		%\r\()30, %\r\()12, %\r\()12
	vpxorq		%\r\()30, %\r\()17, %\r\()17
	vpxorq		%\r\()30, %\r\()22, %\r\()22

	vprolq		$1, %\r\()29, %\r\()30
	vpxorq		%\r\()27, %\r\()30, %\r\()30
	vpxorq		%\r\()30, %\r\()3,  %\r\()3
	vpxorq		%\r\()30, %\r\()8,  %\r\()8
	vpxorq		%\r\()30, %\r\()13, %\r\()13
	vpxorq		%\r\()30, %\r\()18, %\r\()18
	vpxorq		%\r\()30, %\r\()23, %\r\()23

	vprolq		$1, %\r\()25, %\r\()30
	vpxorq		%\r\()28, %\r\()30, %\r\()30
	vpxorq		%\r\()30, %\r\()4,  %\r\()4
	vpxorq		%\r\()30, %\r\()9,  %\r\()9
	vpxorq		%\r\()30, %\r\()14, %\r\()14
	vpxorq		%\r\()30, %\r\()19, %\r\()19
	vpxorq		%\r\()30, %\r\()24, %\r\()24

	/* Rho + Pi 24-cycle in-place using vprolq */
	vmovdqa64	%\r\()1,  %\r\()30
	vprolq		$44, %\r\()6,  %\r\()1
	vprolq		$20, %\r\()9,  %\r\()6
	vprolq		$61, %\r\()22, %\r\()9
	vprolq		$39, %\r\()14, %\r\()22
	vprolq		$18, %\r\()20, %\r\()14
	vprolq		$62, %\r\()2,  %\r\()20
	vprolq		$43, %\r\()12, %\r\()2
	vprolq		$25, %\r\()13, %\r\()12
	vprolq		$8,  %\r\()19, %\r\()13
	vprolq		$56, %\r\()23, %\r\()19
	vprolq		$41, %\r\()15, %\r\()23
	vprolq		$27, %\r\()4,  %\r\()15
	vprolq		$14, %\r\()24, %\r\()4
	vprolq		$2,  %\r\()21, %\r\()24
	vprolq		$55, %\r\()8,  %\r\()21
	vprolq		$45, %\r\()16, %\r\()8
	vprolq		$36, %\r\()5,  %\r\()16
	vprolq		$28, %\r\()3,  %\r\()5
	vprolq		$21, %\r\()18, %\r\()3
	vprolq		$15, %\r\()17, %\r\()18
	vprolq		$10, %\r\()11, %\r\()17
	vprolq		$6,  %\r\()7,  %\r\()11
	vprolq		$3,  %\r\()10, %\r\()7
	vprolq		$1,  %\r\()30, %\r\()10

	/* Chi + Iota (vpternlogq $0xD2: dst = dst ^ (~src2 & src1)) */
	/* Row 0 + Iota */
	vmovdqa64	%\r\()0, %\r\()30
	vmovdqa64	%\r\()1, %\r\()31
	vpternlogq	$0xD2, %\r\()2,  %\r\()1,  %\r\()0
	vpxorq		(%rcx){1to8}, %\r\()0, %\r\()0
	vpternlogq	$0xD2, %\r\()3,  %\r\()2,  %\r\()1
	vpternlogq	$0xD2, %\r\()4,  %\r\()3,  %\r\()2
	vpternlogq	$0xD2, %\r\()30, %\r\()4,  %\r\()3
	vpternlogq	$0xD2, %\r\()31, %\r\()30, %\r\()4

	/* Row 1 */
	vmovdqa64	%\r\()5, %\r\()30
	vmovdqa64	%\r\()6, %\r\()31
	vpternlogq	$0xD2, %\r\()7,  %\r\()6,  %\r\()5
	vpternlogq	$0xD2, %\r\()8,  %\r\()7,  %\r\()6
	vpternlogq	$0xD2, %\r\()9,  %\r\()8,  %\r\()7
	vpternlogq	$0xD2, %\r\()30, %\r\()9,  %\r\()8
	vpternlogq	$0xD2, %\r\()31, %\r\()30, %\r\()9

	/* Row 2 */
	vmovdqa64	%\r\()10, %\r\()30
	vmovdqa64	%\r\()11, %\r\()31
	vpternlogq	$0xD2, %\r\()12, %\r\()11, %\r\()10
	vpternlogq	$0xD2, %\r\()13, %\r\()12, %\r\()11
	vpternlogq	$0xD2, %\r\()14, %\r\()13, %\r\()12
	vpternlogq	$0xD2, %\r\()30, %\r\()14, %\r\()13
	vpternlogq	$0xD2, %\r\()31, %\r\()30, %\r\()14

	/* Row 3 */
	vmovdqa64	%\r\()15, %\r\()30
	vmovdqa64	%\r\()16, %\r\()31
	vpternlogq	$0xD2, %\r\()17, %\r\()16, %\r\()15
	vpternlogq	$0xD2, %\r\()18, %\r\()17, %\r\()16
	vpternlogq	$0xD2, %\r\()19, %\r\()18, %\r\()17
	vpternlogq	$0xD2, %\r\()30, %\r\()19, %\r\()18
	vpternlogq	$0xD2, %\r\()31, %\r\()30, %\r\()19

	/* Row 4 */
	vmovdqa64	%\r\()20, %\r\()30
	vmovdqa64	%\r\()21, %\r\()31
	vpternlogq	$0xD2, %\r\()22, %\r\()21, %\r\()20
	vpternlogq	$0xD2, %\r\()23, %\r\()22, %\r\()21
	vpternlogq	$0xD2, %\r\()24, %\r\()23, %\r\()22
	vpternlogq	$0xD2, %\r\()30, %\r\()24, %\r\()23
	vpternlogq	$0xD2, %\r\()31, %\r\()30, %\r\()24
.endm

/* Same round macro for YMM-EVEX (4-way) using 1to4 broadcast for Iota. */
.macro KECCAK_ROUND_YMM_EVEX
	vmovdqa64	%ymm0,  %ymm25
	vpternlogq	$0x96, %ymm10, %ymm5,  %ymm25
	vpternlogq	$0x96, %ymm20, %ymm15, %ymm25

	vmovdqa64	%ymm1,  %ymm26
	vpternlogq	$0x96, %ymm11, %ymm6,  %ymm26
	vpternlogq	$0x96, %ymm21, %ymm16, %ymm26

	vmovdqa64	%ymm2,  %ymm27
	vpternlogq	$0x96, %ymm12, %ymm7,  %ymm27
	vpternlogq	$0x96, %ymm22, %ymm17, %ymm27

	vmovdqa64	%ymm3,  %ymm28
	vpternlogq	$0x96, %ymm13, %ymm8,  %ymm28
	vpternlogq	$0x96, %ymm23, %ymm18, %ymm28

	vmovdqa64	%ymm4,  %ymm29
	vpternlogq	$0x96, %ymm14, %ymm9,  %ymm29
	vpternlogq	$0x96, %ymm24, %ymm19, %ymm29

	vprolq		$1, %ymm26, %ymm30
	vpxorq		%ymm29, %ymm30, %ymm30
	vpxorq		%ymm30, %ymm0,  %ymm0
	vpxorq		%ymm30, %ymm5,  %ymm5
	vpxorq		%ymm30, %ymm10, %ymm10
	vpxorq		%ymm30, %ymm15, %ymm15
	vpxorq		%ymm30, %ymm20, %ymm20

	vprolq		$1, %ymm27, %ymm30
	vpxorq		%ymm25, %ymm30, %ymm30
	vpxorq		%ymm30, %ymm1,  %ymm1
	vpxorq		%ymm30, %ymm6,  %ymm6
	vpxorq		%ymm30, %ymm11, %ymm11
	vpxorq		%ymm30, %ymm16, %ymm16
	vpxorq		%ymm30, %ymm21, %ymm21

	vprolq		$1, %ymm28, %ymm30
	vpxorq		%ymm26, %ymm30, %ymm30
	vpxorq		%ymm30, %ymm2,  %ymm2
	vpxorq		%ymm30, %ymm7,  %ymm7
	vpxorq		%ymm30, %ymm12, %ymm12
	vpxorq		%ymm30, %ymm17, %ymm17
	vpxorq		%ymm30, %ymm22, %ymm22

	vprolq		$1, %ymm29, %ymm30
	vpxorq		%ymm27, %ymm30, %ymm30
	vpxorq		%ymm30, %ymm3,  %ymm3
	vpxorq		%ymm30, %ymm8,  %ymm8
	vpxorq		%ymm30, %ymm13, %ymm13
	vpxorq		%ymm30, %ymm18, %ymm18
	vpxorq		%ymm30, %ymm23, %ymm23

	vprolq		$1, %ymm25, %ymm30
	vpxorq		%ymm28, %ymm30, %ymm30
	vpxorq		%ymm30, %ymm4,  %ymm4
	vpxorq		%ymm30, %ymm9,  %ymm9
	vpxorq		%ymm30, %ymm14, %ymm14
	vpxorq		%ymm30, %ymm19, %ymm19
	vpxorq		%ymm30, %ymm24, %ymm24

	vmovdqa64	%ymm1,  %ymm30
	vprolq		$44, %ymm6,  %ymm1
	vprolq		$20, %ymm9,  %ymm6
	vprolq		$61, %ymm22, %ymm9
	vprolq		$39, %ymm14, %ymm22
	vprolq		$18, %ymm20, %ymm14
	vprolq		$62, %ymm2,  %ymm20
	vprolq		$43, %ymm12, %ymm2
	vprolq		$25, %ymm13, %ymm12
	vprolq		$8,  %ymm19, %ymm13
	vprolq		$56, %ymm23, %ymm19
	vprolq		$41, %ymm15, %ymm23
	vprolq		$27, %ymm4,  %ymm15
	vprolq		$14, %ymm24, %ymm4
	vprolq		$2,  %ymm21, %ymm24
	vprolq		$55, %ymm8,  %ymm21
	vprolq		$45, %ymm16, %ymm8
	vprolq		$36, %ymm5,  %ymm16
	vprolq		$28, %ymm3,  %ymm5
	vprolq		$21, %ymm18, %ymm3
	vprolq		$15, %ymm17, %ymm18
	vprolq		$10, %ymm11, %ymm17
	vprolq		$6,  %ymm7,  %ymm11
	vprolq		$3,  %ymm10, %ymm7
	vprolq		$1,  %ymm30, %ymm10

	vmovdqa64	%ymm0, %ymm30
	vmovdqa64	%ymm1, %ymm31
	vpternlogq	$0xD2, %ymm2,  %ymm1,  %ymm0
	vpxorq		(%rcx){1to4}, %ymm0, %ymm0
	vpternlogq	$0xD2, %ymm3,  %ymm2,  %ymm1
	vpternlogq	$0xD2, %ymm4,  %ymm3,  %ymm2
	vpternlogq	$0xD2, %ymm30, %ymm4,  %ymm3
	vpternlogq	$0xD2, %ymm31, %ymm30, %ymm4

	vmovdqa64	%ymm5, %ymm30
	vmovdqa64	%ymm6, %ymm31
	vpternlogq	$0xD2, %ymm7,  %ymm6,  %ymm5
	vpternlogq	$0xD2, %ymm8,  %ymm7,  %ymm6
	vpternlogq	$0xD2, %ymm9,  %ymm8,  %ymm7
	vpternlogq	$0xD2, %ymm30, %ymm9,  %ymm8
	vpternlogq	$0xD2, %ymm31, %ymm30, %ymm9

	vmovdqa64	%ymm10, %ymm30
	vmovdqa64	%ymm11, %ymm31
	vpternlogq	$0xD2, %ymm12, %ymm11, %ymm10
	vpternlogq	$0xD2, %ymm13, %ymm12, %ymm11
	vpternlogq	$0xD2, %ymm14, %ymm13, %ymm12
	vpternlogq	$0xD2, %ymm30, %ymm14, %ymm13
	vpternlogq	$0xD2, %ymm31, %ymm30, %ymm14

	vmovdqa64	%ymm15, %ymm30
	vmovdqa64	%ymm16, %ymm31
	vpternlogq	$0xD2, %ymm17, %ymm16, %ymm15
	vpternlogq	$0xD2, %ymm18, %ymm17, %ymm16
	vpternlogq	$0xD2, %ymm19, %ymm18, %ymm17
	vpternlogq	$0xD2, %ymm30, %ymm19, %ymm18
	vpternlogq	$0xD2, %ymm31, %ymm30, %ymm19

	vmovdqa64	%ymm20, %ymm30
	vmovdqa64	%ymm21, %ymm31
	vpternlogq	$0xD2, %ymm22, %ymm21, %ymm20
	vpternlogq	$0xD2, %ymm23, %ymm22, %ymm21
	vpternlogq	$0xD2, %ymm24, %ymm23, %ymm22
	vpternlogq	$0xD2, %ymm30, %ymm24, %ymm23
	vpternlogq	$0xD2, %ymm31, %ymm30, %ymm24
.endm

/*
 * void hw_keccak_f1600_x4_avx512_asm(uint64_t state[25 * 4]);
 */
.p2align 4
.globl hw_keccak_f1600_x4_avx512_asm
.type hw_keccak_f1600_x4_avx512_asm, @function
hw_keccak_f1600_x4_avx512_asm:
	vmovdqu64	(0 * 32)(%rdi), %ymm0
	vmovdqu64	(1 * 32)(%rdi), %ymm1
	vmovdqu64	(2 * 32)(%rdi), %ymm2
	vmovdqu64	(3 * 32)(%rdi), %ymm3
	vmovdqu64	(4 * 32)(%rdi), %ymm4
	vmovdqu64	(5 * 32)(%rdi), %ymm5
	vmovdqu64	(6 * 32)(%rdi), %ymm6
	vmovdqu64	(7 * 32)(%rdi), %ymm7
	vmovdqu64	(8 * 32)(%rdi), %ymm8
	vmovdqu64	(9 * 32)(%rdi), %ymm9
	vmovdqu64	(10 * 32)(%rdi), %ymm10
	vmovdqu64	(11 * 32)(%rdi), %ymm11
	vmovdqu64	(12 * 32)(%rdi), %ymm12
	vmovdqu64	(13 * 32)(%rdi), %ymm13
	vmovdqu64	(14 * 32)(%rdi), %ymm14
	vmovdqu64	(15 * 32)(%rdi), %ymm15
	vmovdqu64	(16 * 32)(%rdi), %ymm16
	vmovdqu64	(17 * 32)(%rdi), %ymm17
	vmovdqu64	(18 * 32)(%rdi), %ymm18
	vmovdqu64	(19 * 32)(%rdi), %ymm19
	vmovdqu64	(20 * 32)(%rdi), %ymm20
	vmovdqu64	(21 * 32)(%rdi), %ymm21
	vmovdqu64	(22 * 32)(%rdi), %ymm22
	vmovdqu64	(23 * 32)(%rdi), %ymm23
	vmovdqu64	(24 * 32)(%rdi), %ymm24

	leaq		.Lkeccak_rc_scalar(%rip), %rcx
	movl		$24, %eax
.Lkeccak_x4_512_loop:
	KECCAK_ROUND_YMM_EVEX
	addq		$8, %rcx
	decl		%eax
	jnz		.Lkeccak_x4_512_loop

	vmovdqu64	%ymm0, (0 * 32)(%rdi)
	vmovdqu64	%ymm1, (1 * 32)(%rdi)
	vmovdqu64	%ymm2, (2 * 32)(%rdi)
	vmovdqu64	%ymm3, (3 * 32)(%rdi)
	vmovdqu64	%ymm4, (4 * 32)(%rdi)
	vmovdqu64	%ymm5, (5 * 32)(%rdi)
	vmovdqu64	%ymm6, (6 * 32)(%rdi)
	vmovdqu64	%ymm7, (7 * 32)(%rdi)
	vmovdqu64	%ymm8, (8 * 32)(%rdi)
	vmovdqu64	%ymm9, (9 * 32)(%rdi)
	vmovdqu64	%ymm10, (10 * 32)(%rdi)
	vmovdqu64	%ymm11, (11 * 32)(%rdi)
	vmovdqu64	%ymm12, (12 * 32)(%rdi)
	vmovdqu64	%ymm13, (13 * 32)(%rdi)
	vmovdqu64	%ymm14, (14 * 32)(%rdi)
	vmovdqu64	%ymm15, (15 * 32)(%rdi)
	vmovdqu64	%ymm16, (16 * 32)(%rdi)
	vmovdqu64	%ymm17, (17 * 32)(%rdi)
	vmovdqu64	%ymm18, (18 * 32)(%rdi)
	vmovdqu64	%ymm19, (19 * 32)(%rdi)
	vmovdqu64	%ymm20, (20 * 32)(%rdi)
	vmovdqu64	%ymm21, (21 * 32)(%rdi)
	vmovdqu64	%ymm22, (22 * 32)(%rdi)
	vmovdqu64	%ymm23, (23 * 32)(%rdi)
	vmovdqu64	%ymm24, (24 * 32)(%rdi)
	vzeroupper
	ret
.size hw_keccak_f1600_x4_avx512_asm, .-hw_keccak_f1600_x4_avx512_asm

/*
 * void hw_keccak_f1600_x8_avx512_asm(uint64_t state[25 * 8]);
 */
.p2align 4
.globl hw_keccak_f1600_x8_avx512_asm
.type hw_keccak_f1600_x8_avx512_asm, @function
hw_keccak_f1600_x8_avx512_asm:
	vmovdqu64	(0 * 64)(%rdi), %zmm0
	vmovdqu64	(1 * 64)(%rdi), %zmm1
	vmovdqu64	(2 * 64)(%rdi), %zmm2
	vmovdqu64	(3 * 64)(%rdi), %zmm3
	vmovdqu64	(4 * 64)(%rdi), %zmm4
	vmovdqu64	(5 * 64)(%rdi), %zmm5
	vmovdqu64	(6 * 64)(%rdi), %zmm6
	vmovdqu64	(7 * 64)(%rdi), %zmm7
	vmovdqu64	(8 * 64)(%rdi), %zmm8
	vmovdqu64	(9 * 64)(%rdi), %zmm9
	vmovdqu64	(10 * 64)(%rdi), %zmm10
	vmovdqu64	(11 * 64)(%rdi), %zmm11
	vmovdqu64	(12 * 64)(%rdi), %zmm12
	vmovdqu64	(13 * 64)(%rdi), %zmm13
	vmovdqu64	(14 * 64)(%rdi), %zmm14
	vmovdqu64	(15 * 64)(%rdi), %zmm15
	vmovdqu64	(16 * 64)(%rdi), %zmm16
	vmovdqu64	(17 * 64)(%rdi), %zmm17
	vmovdqu64	(18 * 64)(%rdi), %zmm18
	vmovdqu64	(19 * 64)(%rdi), %zmm19
	vmovdqu64	(20 * 64)(%rdi), %zmm20
	vmovdqu64	(21 * 64)(%rdi), %zmm21
	vmovdqu64	(22 * 64)(%rdi), %zmm22
	vmovdqu64	(23 * 64)(%rdi), %zmm23
	vmovdqu64	(24 * 64)(%rdi), %zmm24

	leaq		.Lkeccak_rc_scalar(%rip), %rcx
	movl		$24, %eax
.Lkeccak_x8_512_loop:
	KECCAK_ROUND_EVEX zmm
	addq		$8, %rcx
	decl		%eax
	jnz		.Lkeccak_x8_512_loop

	vmovdqu64	%zmm0, (0 * 64)(%rdi)
	vmovdqu64	%zmm1, (1 * 64)(%rdi)
	vmovdqu64	%zmm2, (2 * 64)(%rdi)
	vmovdqu64	%zmm3, (3 * 64)(%rdi)
	vmovdqu64	%zmm4, (4 * 64)(%rdi)
	vmovdqu64	%zmm5, (5 * 64)(%rdi)
	vmovdqu64	%zmm6, (6 * 64)(%rdi)
	vmovdqu64	%zmm7, (7 * 64)(%rdi)
	vmovdqu64	%zmm8, (8 * 64)(%rdi)
	vmovdqu64	%zmm9, (9 * 64)(%rdi)
	vmovdqu64	%zmm10, (10 * 64)(%rdi)
	vmovdqu64	%zmm11, (11 * 64)(%rdi)
	vmovdqu64	%zmm12, (12 * 64)(%rdi)
	vmovdqu64	%zmm13, (13 * 64)(%rdi)
	vmovdqu64	%zmm14, (14 * 64)(%rdi)
	vmovdqu64	%zmm15, (15 * 64)(%rdi)
	vmovdqu64	%zmm16, (16 * 64)(%rdi)
	vmovdqu64	%zmm17, (17 * 64)(%rdi)
	vmovdqu64	%zmm18, (18 * 64)(%rdi)
	vmovdqu64	%zmm19, (19 * 64)(%rdi)
	vmovdqu64	%zmm20, (20 * 64)(%rdi)
	vmovdqu64	%zmm21, (21 * 64)(%rdi)
	vmovdqu64	%zmm22, (22 * 64)(%rdi)
	vmovdqu64	%zmm23, (23 * 64)(%rdi)
	vmovdqu64	%zmm24, (24 * 64)(%rdi)
	vzeroupper
	ret
.size hw_keccak_f1600_x8_avx512_asm, .-hw_keccak_f1600_x8_avx512_asm

.section .rodata
.p2align 6
.Lntt512_idx_l5:
	.short 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0
	.short 1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1
.Lntt512_idx_l6:
	.short 0,0,0,0,0,0,0,0, 1,1,1,1,1,1,1,1
	.short 2,2,2,2,2,2,2,2, 3,3,3,3,3,3,3,3
.Lntt512_idx_l7:
	.short 0,0,0,0, 1,1,1,1, 2,2,2,2, 3,3,3,3
	.short 4,4,4,4, 5,5,5,5, 6,6,6,6, 7,7,7,7
.Linv512_idx_l7:
	.short 31,31,31,31, 30,30,30,30, 29,29,29,29, 28,28,28,28
	.short 27,27,27,27, 26,26,26,26, 25,25,25,25, 24,24,24,24
.Linv512_idx_l6:
	.short 31,31,31,31,31,31,31,31, 30,30,30,30,30,30,30,30
	.short 29,29,29,29,29,29,29,29, 28,28,28,28,28,28,28,28
.Lbm512_dup_even:
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
	.byte 0,1,0,1, 4,5,4,5, 8,9,8,9, 12,13,12,13
.Lbm512_dup_odd:
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
	.byte 2,3,2,3, 6,7,6,7, 10,11,10,11, 14,15,14,15
.Lbm512_swap:
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
	.byte 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13
.Lbm512_zidx:
	.short 0,0,0,0, 1,1,1,1, 2,2,2,2, 3,3,3,3
	.short 4,4,4,4, 5,5,5,5, 6,6,6,6, 7,7,7,7
.Lbm512_zidx_d:
	.short 0,0,0,0, 1,1,1,1, 2,2,2,2, 3,3,3,3
	.short 4,4,4,4, 5,5,5,5, 6,6,6,6, 7,7,7,7
.Lmlkem_zetas_qinv:
	.short -20,31498,14745,787,13525,-12402,28191,-16694,-20907,27758,-3799,-15690,10690,1358,-11202,31164
	.short -5827,17363,-26360,-29057,5571,-1102,21438,-26242,-28073,24313,-10532,8800,18426,8859,26675,-16163
	.short -5689,-6516,1496,30967,-23565,20179,20710,25080,-12796,26616,16064,-12442,9134,-650,-25986,27837
	.short 19883,-28250,-15887,-8898,-28309,9075,-30199,18249,13426,14017,-29156,-12757,16832,4311,-24155,-17915
	.short -335,11182,-11477,13387,-32227,-14233,20494,-21655,-27738,13131,945,-4587,-14883,23092,6182,5493
	.short 32010,-32502,10631,30317,29175,-18741,-28762,12639,-18486,20100,17560,18525,-14430,19529,-5276,-12619
	.short -31183,20297,25435,2146,-7382,15355,24391,-32384,-20927,-6280,10946,-14903,24214,-11044,16989,14469
	.short 10335,-21498,-7934,-20198,-22502,23210,10906,-17442,31636,-23860,28644,-20257,23998,7756,-17422,23132
.Ltb512_pack12:
	.short 1,4096,1,4096,1,4096,1,4096, 1,4096,1,4096,1,4096,1,4096
	.short 1,4096,1,4096,1,4096,1,4096, 1,4096,1,4096,1,4096,1,4096
.Ltb512_shuf12:
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
	.byte 0,1,2, 4,5,6, 8,9,10, 12,13,14, -1,-1,-1,-1
.Lc10_pack_mul1:
	.short 1,1024,1,1024,1,1024,1,1024, 1,1024,1,1024,1,1024,1,1024
	.short 1,1024,1,1024,1,1024,1,1024, 1,1024,1,1024,1,1024,1,1024
.Lc10_shuf_b:
	.fill 64, 1, 0
.Lkeccak_rc_scalar:
	.quad 0x0000000000000001, 0x0000000000008082, 0x800000000000808a, 0x8000000080008000
	.quad 0x000000000000808b, 0x0000000080000001, 0x8000000080008081, 0x8000000000008009
	.quad 0x000000000000008a, 0x0000000000000088, 0x0000000080008009, 0x000000008000000a
	.quad 0x000000008000808b, 0x800000000000008b, 0x8000000000008089, 0x8000000000008003
	.quad 0x8000000000008002, 0x8000000000000080, 0x000000000000800a, 0x800000008000000a
	.quad 0x8000000080008081, 0x8000000000008080, 0x0000000080000001, 0x8000000080008008
.p2align 3
.Lmlkem_c10_mask20:	.quad 0x00000000000FFFFF
.p2align 2
.Lmlkem_c10_mul:	.long 161271
.Lmlkem_c10_add:	.long 261911
.Lmlkem_1023:		.long 1023
.Lmlkem_qinv_d:		.long -3327
.Lmlkem_q_d:		.long 3329
.Lmlkem_lo16_mask:	.long 0x0000FFFF
.Lmlkem_hi16_mask:	.long 0xFFFF0000
.Lmlkem_pack4:		.short 1, 16
.p2align 1
.Lmlkem_f_qinv:		.short -10079
.Lmlkem_mont_f_qinv:	.short 20553
.Lmlkem_4w:		.short 4
.Lmlkem_8w:		.short 8
.Lmlkem_1664:		.short 1664
.Lmlkem_315:		.short 315
.Lmlkem_15:		.short 15

/* ============================================================================
 * Wave 12: AVX-512BW/VBMI/VBMI2 pack, unpack, CBD, tomsg, and reject-sample
 * kernels (runtime dispatched only when CPUID reports required features).
 * ============================================================================ */

.text

/*
 * void hw_mlkem768_poly_tobytes_avx512_vbmi_asm(uint8_t r[384], const int16_t a[256]);
 * Uses vpermb + 48B masked store (no vextracti32x4 / vpextrd).
 */
.p2align 4
.globl hw_mlkem768_poly_tobytes_avx512_vbmi_asm
.type hw_mlkem768_poly_tobytes_avx512_vbmi_asm, @function
hw_mlkem768_poly_tobytes_avx512_vbmi_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vmovdqa64	.Ltb512_pack12(%rip), %zmm27
	vmovdqa64	.Ltb512_vpermb(%rip), %zmm26
	movabsq		$0x0000FFFFFFFFFFFF, %r8
	kmovq		%r8, %k7
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ltb512v_loop:
	vmovdqu16	(%rsi, %rax), %zmm0
	vmovdqu16	64(%rsi, %rax), %zmm2
	CSUBQ_AVX512	%zmm0, %zmm1
	CSUBQ_AVX512	%zmm2, %zmm3
	vpmaddwd	%zmm27, %zmm0, %zmm0
	vpmaddwd	%zmm27, %zmm2, %zmm2
	vpermb		%zmm0, %zmm26, %zmm0
	vpermb		%zmm2, %zmm26, %zmm2
	vmovdqu8	%zmm0, (%rdi, %rcx){%k7}
	vmovdqu8	%zmm2, 48(%rdi, %rcx){%k7}
	addq		$128, %rax
	addq		$96, %rcx
	cmpq		$512, %rax
	jb		.Ltb512v_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_tobytes_avx512_vbmi_asm, .-hw_mlkem768_poly_tobytes_avx512_vbmi_asm

/*
 * int hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm(int16_t r[256], const uint8_t a[384], int check_mod);
 * Returns 0 if valid (or !check_mod), -1 if any coeff >= 3329.
 */
.p2align 4
.globl hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm
.type hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm, @function
hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm:
	vmovdqa64	.Lfb512_vpermb(%rip), %zmm26
	vpbroadcastw	.Lmlkem_0fff(%rip), %zmm25
	vpbroadcastw	.Lmlkem_q(%rip), %zmm24
	movabsq		$0x0000FFFFFFFFFFFF, %r8
	kmovq		%r8, %k6
	movl		$0xAAAAAAAA, %r8d
	kmovd		%r8d, %k2
	kxorq		%k7, %k7, %k7
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Lfb512v_loop:
	vmovdqu8	(%rsi, %rcx), %zmm0{%k6}{z}
	vpermb		%zmm0, %zmm26, %zmm0
	vpsrlw		$4, %zmm0, %zmm0{%k2}
	vpandq		%zmm25, %zmm0, %zmm0
	vmovdqu16	%zmm0, (%rdi, %rax)
	vpcmpuw		$5, %zmm24, %zmm0, %k1		/* coeff >= q */
	korq		%k1, %k7, %k7
	addq		$64, %rax
	addq		$48, %rcx
	cmpq		$512, %rax
	jb		.Lfb512v_loop
	xorl		%eax, %eax
	testl		%edx, %edx
	jz		1f
	ktestd		%k7, %k7
	jz		1f
	movl		$-1, %eax
1:
	vzeroupper
	ret
.size hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm, .-hw_mlkem768_poly_frombytes_check_avx512_vbmi_asm

/*
 * void hw_mlkem768_polyvec_compress10_avx512_vbmi_asm(uint8_t r[960], const int16_t a[3*256]);
 * Exact signed 16-bit Compress_10(x) for BARRETT_AVX512 output x in [-1664, 1664]:
 *   hi = vpmulhw(x, 20159)
 *   rem = (int16_t)((x << 10) - hi * 3329)
 *   t = (hi + (rem > 1664)) & 0x3ff
 * Eliminates caddq/csubq completely; unrolled 2x (64 coeffs -> 80 B per iter).
 */
.p2align 4
.globl hw_mlkem768_polyvec_compress10_avx512_vbmi_asm
.type hw_mlkem768_polyvec_compress10_avx512_vbmi_asm, @function
hw_mlkem768_polyvec_compress10_avx512_vbmi_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vpbroadcastw	.Lmlkem_1664(%rip), %zmm27
	vpbroadcastw	.Lmlkem_one(%rip), %zmm26
	vpbroadcastw	.Lmlkem_03ff(%rip), %zmm25
	vmovdqa64	.Lc10_pack_mul1(%rip), %zmm24
	vmovdqa64	.Lc10_pack40_vpermb(%rip), %zmm23
	vpbroadcastq	.Lmlkem_c10_mask20(%rip), %zmm22
	movabsq		$0x000000FFFFFFFFFF, %r8
	kmovq		%r8, %k7
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Lc10_512v_loop:
	vmovdqu16	(%rsi, %rax), %zmm0
	vmovdqu16	64(%rsi, %rax), %zmm4
	BARRETT_AVX512	%zmm0, %zmm1
	BARRETT_AVX512	%zmm4, %zmm5
	vpmulhw		%zmm29, %zmm0, %zmm1		/* hi0 */
	vpmulhw		%zmm29, %zmm4, %zmm5		/* hi1 */
	vpsllw		$10, %zmm0, %zmm0
	vpsllw		$10, %zmm4, %zmm4
	vpmullw		%zmm31, %zmm1, %zmm2
	vpmullw		%zmm31, %zmm5, %zmm6
	vpsubw		%zmm2, %zmm0, %zmm0
	vpsubw		%zmm6, %zmm4, %zmm4
	vpcmpgtw	%zmm27, %zmm0, %k1
	vpcmpgtw	%zmm27, %zmm4, %k2
	vpaddw		%zmm26, %zmm1, %zmm1{%k1}
	vpaddw		%zmm26, %zmm5, %zmm5{%k2}
	vpandq		%zmm25, %zmm1, %zmm0
	vpandq		%zmm25, %zmm5, %zmm4
	vpmaddwd	%zmm24, %zmm0, %zmm0
	vpmaddwd	%zmm24, %zmm4, %zmm4
	vpsrlq		$32, %zmm0, %zmm1
	vpsrlq		$32, %zmm4, %zmm5
	vpandq		%zmm22, %zmm0, %zmm0
	vpandq		%zmm22, %zmm4, %zmm4
	vpsllq		$20, %zmm1, %zmm1
	vpsllq		$20, %zmm5, %zmm5
	vporq		%zmm1, %zmm0, %zmm0
	vporq		%zmm5, %zmm4, %zmm4
	vpermb		%zmm0, %zmm23, %zmm0
	vpermb		%zmm4, %zmm23, %zmm4
	vmovdqu8	%zmm0, (%rdi, %rcx){%k7}
	vmovdqu8	%zmm4, 40(%rdi, %rcx){%k7}
	addq		$128, %rax
	addq		$80, %rcx
	cmpq		$1536, %rax
	jb		.Lc10_512v_loop
	vzeroupper
	ret
.size hw_mlkem768_polyvec_compress10_avx512_vbmi_asm, .-hw_mlkem768_polyvec_compress10_avx512_vbmi_asm

/*
 * void hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm(int16_t r[3*256], const uint8_t a[960]);
 * Exact Decompress_10(t) = vpmulhrsw(t << 5, 3329) = ((t * 3329) + 512) >> 10.
 */
.p2align 4
.globl hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm
.type hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm, @function
hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm:
	vmovdqa64	.Ld10_unpack_vpermb(%rip), %zmm26
	vmovdqa64	.Ld10_shifts(%rip), %zmm25
	vpbroadcastw	.Lmlkem_03ff(%rip), %zmm24
	vpbroadcastw	.Lmlkem_q(%rip), %zmm23
	movabsq		$0x000000FFFFFFFFFF, %r8
	kmovq		%r8, %k7
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ld10_512v_loop:
	vmovdqu8	(%rsi, %rcx), %zmm0{%k7}{z}
	vpermb		%zmm0, %zmm26, %zmm0
	vpsrlvw		%zmm25, %zmm0, %zmm0
	vpandq		%zmm24, %zmm0, %zmm0
	vpsllw		$5, %zmm0, %zmm0
	vpmulhrsw	%zmm23, %zmm0, %zmm0
	vmovdqu16	%zmm0, (%rdi, %rax)
	addq		$64, %rax
	addq		$40, %rcx
	cmpq		$1536, %rax
	jb		.Ld10_512v_loop
	vzeroupper
	ret
.size hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm, .-hw_mlkem768_polyvec_decompress10_avx512_vbmi_asm

/*
 * void hw_mlkem768_poly_decompress4_avx512_asm(int16_t r[256], const uint8_t a[128]);
 * Exact Decompress_4(t) = vpmulhrsw(t << 11, 3329) = ((t * 3329) + 8) >> 4.
 */
.p2align 4
.globl hw_mlkem768_poly_decompress4_avx512_asm
.type hw_mlkem768_poly_decompress4_avx512_asm, @function
hw_mlkem768_poly_decompress4_avx512_asm:
	vpbroadcastw	.Lmlkem_000f(%rip), %zmm24
	vpbroadcastw	.Lmlkem_q(%rip), %zmm23
	movl		$0xAAAAAAAA, %r8d
	kmovd		%r8d, %k2
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ld4_512_loop:
	/* 16 bytes -> 32 nibbles -> 32 int16 */
	vmovdqu		(%rsi, %rcx), %xmm0
	vpunpcklbw	%xmm0, %xmm0, %xmm1		/* dup bytes 0..7 */
	vpunpckhbw	%xmm0, %xmm0, %xmm2		/* dup bytes 8..15 */
	vinserti128	$1, %xmm2, %ymm1, %ymm0
	vpmovzxbw	%ymm0, %zmm0			/* 32 words: [b0,b0, b1,b1, ...] */
	vpsrlw		$4, %zmm0, %zmm0{%k2}		/* odd words: high nibble */
	vpandq		%zmm24, %zmm0, %zmm0		/* mask 0x0f */
	vpsllw		$11, %zmm0, %zmm0
	vpmulhrsw	%zmm23, %zmm0, %zmm0
	vmovdqu16	%zmm0, (%rdi, %rax)
	addq		$64, %rax
	addq		$16, %rcx
	cmpq		$512, %rax
	jb		.Ld4_512_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_decompress4_avx512_asm, .-hw_mlkem768_poly_decompress4_avx512_asm

/*
 * void hw_mlkem768_poly_tomsg_avx512_asm(uint8_t msg[32], const int16_t a[256]);
 * Exact: for BARRETT_AVX512 output x in [-1664, 1664],
 *   833 <= csubq(x) <= 2496  <=>  |x| >= 833.
 * Eliminates caddq/csubq completely; unrolled 2x.
 */
.p2align 4
.globl hw_mlkem768_poly_tomsg_avx512_asm
.type hw_mlkem768_poly_tomsg_avx512_asm, @function
hw_mlkem768_poly_tomsg_avx512_asm:
	vpbroadcastw	.Lmlkem_q(%rip), %zmm31
	vpbroadcastw	.Lmlkem_barrett(%rip), %zmm29
	vpbroadcastw	.Lmlkem_512(%rip), %zmm28
	vpbroadcastw	.Lmlkem_833(%rip), %zmm27
	xorl		%eax, %eax
	xorl		%ecx, %ecx
.Ltm_msg_loop:
	vmovdqu16	(%rsi, %rax), %zmm0
	vmovdqu16	64(%rsi, %rax), %zmm2
	BARRETT_AVX512	%zmm0, %zmm1
	BARRETT_AVX512	%zmm2, %zmm3
	vpabsw		%zmm0, %zmm0
	vpabsw		%zmm2, %zmm2
	vpcmpuw		$5, %zmm27, %zmm0, %k1		/* |x| >= 833 */
	vpcmpuw		$5, %zmm27, %zmm2, %k2
	kmovd		%k1, (%rdi, %rcx)
	kmovd		%k2, 4(%rdi, %rcx)
	addq		$128, %rax
	addq		$8, %rcx
	cmpq		$512, %rax
	jb		.Ltm_msg_loop
	vzeroupper
	ret
.size hw_mlkem768_poly_tomsg_avx512_asm, .-hw_mlkem768_poly_tomsg_avx512_asm

/*
 * void hw_mlkem768_cbd_eta2_avx512_asm(int16_t r[256], const uint8_t buf[128]);
 * Processes 64 bytes (128 coeffs) per half; 2 halves = 256 coeffs.
 */
.p2align 4
.globl hw_mlkem768_cbd_eta2_avx512_asm
.type hw_mlkem768_cbd_eta2_avx512_asm, @function
hw_mlkem768_cbd_eta2_avx512_asm:
	vpbroadcastb	.Lcbd_55(%rip), %zmm28
	vpbroadcastb	.Lcbd_03(%rip), %zmm27
	vmovdqa64	.Lcbd_t2q_lo(%rip), %zmm26
	vmovdqa64	.Lcbd_t2q_hi(%rip), %zmm25

	.macro CBD_HALF off_in, off_out
		vmovdqu8	\off_in(%rsi), %zmm0
		vpsrlw		$1, %zmm0, %zmm1
		vpandq		%zmm28, %zmm0, %zmm0
		vpandq		%zmm28, %zmm1, %zmm1
		vpaddb		%zmm1, %zmm0, %zmm0		/* d: 2-bit sums in [0,2] */

		vpandq		%zmm27, %zmm0, %zmm1		/* a_even = d & 0x03 */
		vpsrlw		$2, %zmm0, %zmm2
		vpandq		%zmm27, %zmm2, %zmm2		/* b_even = (d >> 2) & 0x03 */
		vpsubb		%zmm2, %zmm1, %zmm1		/* c_even (int8 in [-2,2]) */

		vpsrlw		$4, %zmm0, %zmm3
		vpandq		%zmm27, %zmm3, %zmm3		/* a_odd = (d >> 4) & 0x03 */
		vpsrlw		$6, %zmm0, %zmm4
		vpandq		%zmm27, %zmm4, %zmm4		/* b_odd = (d >> 6) & 0x03 */
		vpsubb		%zmm4, %zmm3, %zmm3		/* c_odd (int8 in [-2,2]) */

		/* Interleave bytes per 128b lane: a=[0..15,32..47,64..79,96..111], b=[16..31,48..63,80..95,112..127] */
		vpunpcklbw	%zmm3, %zmm1, %zmm2
		vpunpckhbw	%zmm3, %zmm1, %zmm4
		vmovdqa64	%zmm26, %zmm5
		vpermi2q	%zmm4, %zmm2, %zmm5		/* bytes [0..63] in linear order */
		vmovdqa64	%zmm25, %zmm6
		vpermi2q	%zmm4, %zmm2, %zmm6		/* bytes [64..127] in linear order */

		vpmovsxbw	%ymm5, %zmm0
		vmovdqu16	%zmm0, (\off_out + 0)(%rdi)
		vextracti64x4	$1, %zmm5, %ymm5
		vpmovsxbw	%ymm5, %zmm0
		vmovdqu16	%zmm0, (\off_out + 64)(%rdi)
		vpmovsxbw	%ymm6, %zmm0
		vmovdqu16	%zmm0, (\off_out + 128)(%rdi)
		vextracti64x4	$1, %zmm6, %ymm6
		vpmovsxbw	%ymm6, %zmm0
		vmovdqu16	%zmm0, (\off_out + 192)(%rdi)
	.endm

	CBD_HALF	0,  0
	CBD_HALF	64, 256
	.purgem CBD_HALF
	vzeroupper
	ret
.size hw_mlkem768_cbd_eta2_avx512_asm, .-hw_mlkem768_cbd_eta2_avx512_asm

/*
 * unsigned hw_mlkem768_reject_sample_avx512_vbmi2_asm(int16_t dst[256], unsigned ctr,
 *                                                     const uint8_t *buf, size_t len);
 *   %rdi = dst (256 x int16_t)
 *   %esi = ctr
 *   %rdx = buf
 *   %rcx = len
 * Branchless 48B->32 cand + 24B->16 cand via vpermb + vpcmpuw + vpcompressw.
 */
.p2align 4
.globl hw_mlkem768_reject_sample_avx512_vbmi2_asm
.type hw_mlkem768_reject_sample_avx512_vbmi2_asm, @function
hw_mlkem768_reject_sample_avx512_vbmi2_asm:
	subq		$72, %rsp			/* 64B stack tail buffer */
	movl		%esi, %eax			/* eax = ctr */
	xorl		%r8d, %r8d			/* r8 = pos */
	vmovdqa64	.Lfb512_vpermb(%rip), %zmm26
	vpbroadcastw	.Lmlkem_0fff(%rip), %zmm25
	vpbroadcastw	.Lmlkem_q(%rip), %zmm24
	movabsq		$0x0000FFFFFFFFFFFF, %r9
	kmovq		%r9, %k6			/* 48B load mask */
	movl		$0x00FFFFFF, %r9d
	kmovd		%r9d, %k5			/* 24B load mask */
	movl		$0xAAAAAAAA, %r9d
	kmovd		%r9d, %k2			/* odd words >> 4 */

.Lrej_loop48:
	cmpl		$256, %eax
	jae		.Lrej_done
	leaq		48(%r8), %r9
	cmpq		%rcx, %r9
	ja		.Lrej_try24

	vmovdqu8	(%rdx, %r8), %zmm0{%k6}{z}
	vpermb		%zmm0, %zmm26, %zmm0
	vpsrlw		$4, %zmm0, %zmm0{%k2}
	vpandq		%zmm25, %zmm0, %zmm0
	vpcmpuw		$1, %zmm24, %zmm0, %k1		/* cand < 3329 */
	kmovd		%k1, %r10d
	popcntl		%r10d, %r10d			/* r10 = count accepted */
	addq		$48, %r8

	cmpl		$224, %eax
	ja		.Lrej_tail48
	vpcompressw	%zmm0, %zmm1{%k1}{z}
	vmovdqu16	%zmm1, (%rdi, %rax, 2)
	addl		%r10d, %eax
	jmp		.Lrej_loop48

.Lrej_tail48:
	vpcompressw	%zmm0, %zmm1{%k1}{z}
	vmovdqu16	%zmm1, (%rsp)
	movl		$256, %r11d
	subl		%eax, %r11d			/* remaining slots */
	cmpl		%r11d, %r10d
	cmovael		%r11d, %r10d			/* copy min(accepted, remaining) */
	xorl		%r11d, %r11d
1:
	cmpl		%r10d, %r11d
	jae		.Lrej_loop48
	movw		(%rsp, %r11, 2), %r9w
	movw		%r9w, (%rdi, %rax, 2)
	incl		%eax
	incl		%r11d
	jmp		1b

.Lrej_try24:
	leaq		24(%r8), %r9
	cmpq		%rcx, %r9
	ja		.Lrej_scalar

	vmovdqu8	(%rdx, %r8), %ymm0{%k5}{z}
	vpermb		%ymm0, %ymm26, %ymm0
	vpsrlw		$4, %ymm0, %ymm0{%k2}
	vpandq		%ymm25, %ymm0, %ymm0
	vpcmpuw		$1, %ymm24, %ymm0, %k1
	kmovw		%k1, %r10d
	popcntl		%r10d, %r10d
	addq		$24, %r8

	cmpl		$240, %eax
	ja		.Lrej_tail24
	vpcompressw	%ymm0, %ymm1{%k1}{z}
	vmovdqu16	%ymm1, (%rdi, %rax, 2)
	addl		%r10d, %eax
	jmp		.Lrej_scalar

.Lrej_tail24:
	vpcompressw	%ymm0, %ymm1{%k1}{z}
	vmovdqu16	%ymm1, (%rsp)
	movl		$256, %r11d
	subl		%eax, %r11d
	cmpl		%r11d, %r10d
	cmovael		%r11d, %r10d
	xorl		%r11d, %r11d
2:
	cmpl		%r10d, %r11d
	jae		.Lrej_scalar
	movw		(%rsp, %r11, 2), %r9w
	movw		%r9w, (%rdi, %rax, 2)
	incl		%eax
	incl		%r11d
	jmp		2b

.Lrej_scalar:
	cmpl		$256, %eax
	jae		.Lrej_done
	leaq		3(%r8), %r9
	cmpq		%rcx, %r9
	ja		.Lrej_done
	movzbl		(%rdx, %r8), %r9d
	movzbl		1(%rdx, %r8), %r10d
	movzbl		2(%rdx, %r8), %r11d
	addq		$3, %r8
	shll		$8, %r10d
	orl		%r10d, %r9d
	movl		%r9d, %r10d
	andl		$0x0fff, %r9d
	cmpl		$3329, %r9d
	jae		3f
	movw		%r9w, (%rdi, %rax, 2)
	incl		%eax
	cmpl		$256, %eax
	jae		.Lrej_done
3:
	shrl		$12, %r10d
	shll		$4, %r11d
	orl		%r11d, %r10d
	cmpl		$3329, %r10d
	jae		.Lrej_scalar
	movw		%r10w, (%rdi, %rax, 2)
	incl		%eax
	jmp		.Lrej_scalar

.Lrej_done:
	addq		$72, %rsp
	vzeroupper
	ret
.size hw_mlkem768_reject_sample_avx512_vbmi2_asm, .-hw_mlkem768_reject_sample_avx512_vbmi2_asm

.section .rodata
.p2align 6
.Ltb512_vpermb:
	.byte 0,1,2,4,5,6,8,9,10,12,13,14,16,17,18,20
	.byte 21,22,24,25,26,28,29,30,32,33,34,36,37,38,40,41
	.byte 42,44,45,46,48,49,50,52,53,54,56,57,58,60,61,62
	.byte 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
.Lfb512_vpermb:
	.byte 0,1,1,2,3,4,4,5,6,7,7,8,9,10,10,11
	.byte 12,13,13,14,15,16,16,17,18,19,19,20,21,22,22,23
	.byte 24,25,25,26,27,28,28,29,30,31,31,32,33,34,34,35
	.byte 36,37,37,38,39,40,40,41,42,43,43,44,45,46,46,47
.Lc10_pack40_vpermb:
	.byte 0,1,2,3,4,8,9,10,11,12,16,17,18,19,20,24
	.byte 25,26,27,28,32,33,34,35,36,40,41,42,43,44,48,49
	.byte 50,51,52,56,57,58,59,60,0,0,0,0,0,0,0,0
	.byte 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
.Ld10_unpack_vpermb:
	.byte 0,1,1,2,2,3,3,4,5,6,6,7,7,8,8,9
	.byte 10,11,11,12,12,13,13,14,15,16,16,17,17,18,18,19
	.byte 20,21,21,22,22,23,23,24,25,26,26,27,27,28,28,29
	.byte 30,31,31,32,32,33,33,34,35,36,36,37,37,38,38,39
.Ld10_shifts:
	.short 0,2,4,6, 0,2,4,6, 0,2,4,6, 0,2,4,6
	.short 0,2,4,6, 0,2,4,6, 0,2,4,6, 0,2,4,6
.Lcbd_t2q_lo:
	.quad 0,1, 8,9, 2,3, 10,11
.Lcbd_t2q_hi:
	.quad 4,5, 12,13, 6,7, 14,15
.p2align 1
.Lmlkem_0fff:		.short 0x0fff
.Lmlkem_03ff:		.short 0x03ff
.Lmlkem_000f:		.short 0x000f
.Lmlkem_833:		.short 833
.Lmlkem_1663:		.short 1663
.Lmlkem_one:		.short 1
.p2align 0
.Lcbd_55:		.byte 0x55
.Lcbd_03:		.byte 0x03

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
