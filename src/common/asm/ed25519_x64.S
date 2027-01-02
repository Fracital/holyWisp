/*
 * src/common/asm/ed25519_x64.S - AVX-512 IFMA (EVEX ymm, 4-lane 5x51-bit) Ed25519 verify core.
 *
 * SysV x86-64 ABI:
 *   int hw_ed25519_verify_ifma_core(const uint8_t sig[64], const uint8_t pub[32],
 *                                   const int8_t ws[257], const int8_t wh[257], int top);
 *     %rdi = sig (R || s)
 *     %rsi = pub (A)
 *     %rdx = ws (wNAF-8 digits of s, in {0, +/-1, ..., +/-127})
 *     %rcx = wh (wNAF-5 digits of h, in {0, +/-1, ..., +/-15})
 *     %r8d = top (highest index >= 0 with nonzero digit, or < 0 for identity)
 *
 * Caller must verify OSXSAVE + XCR0[1,2,5,6,7] + AVX512F/DQ/IFMA/VL via CPUID before calling.
 * Caller must already check s < L, y_A < p, y_R < p.
 * Executes vzeroupper before every return.
 */
#if defined(__x86_64__) && defined(__ELF__)

.equ OFF_AODDS,    0		/* 8 * 160 = 1280 bytes */
.equ OFF_R_REF,    1280		/* [x_R, y_R, 0, 0] */
.equ OFF_A2,       1440		/* 2*(-A) during precompute */
.equ OFF_CUR,      1600		/* cur during precompute / scratch */
.equ OFF_Z2,       1760
.equ OFF_Z9,       1920
.equ OFF_Z11,      2080
.equ OFF_Z2_5,     2240
.equ OFF_Z2_10,    2400
.equ OFF_Z2_20,    2560
.equ OFF_Z2_50,    2720
.equ OFF_Z2_100,   2880
.equ OFF_NUM,      3040
.equ OFF_DEN,      3200
.equ OFF_DEN3,     3360
.equ OFF_Y,        3520
.equ OFF_X,        3680
.equ OFF_T,        3840
.equ OFF_CANON,    4000		/* 128 bytes: canonical 32B LE lanes */
.equ FRAME_SIZE,   4160

/*
 * Pinned constants:
 *   %ymm31 = 0x0007ffffffffffff (M51)
 *   %ymm30 = 19
 * Pinned opmasks:
 *   %k1 = 0x8 (lane 3)
 *   %k2 = 0x7 (lanes 0, 1, 2)
 *   %k3 = 0x4 (lane 2)
 *   %k4 = 0x9 (lanes 0, 3)
 *   %k5 = 0x5 (lanes 0, 2)
 *   %k6 = 0xa (lanes 1, 3)
 *   %k7 = scratch
 */

.macro FE5X4_LOAD off, r0=%ymm0, r1=%ymm1, r2=%ymm2, r3=%ymm3, r4=%ymm4
	vmovdqa64 (\off+0)(%rsp), \r0
	vmovdqa64 (\off+32)(%rsp), \r1
	vmovdqa64 (\off+64)(%rsp), \r2
	vmovdqa64 (\off+96)(%rsp), \r3
	vmovdqa64 (\off+128)(%rsp), \r4
.endm

.macro FE5X4_LOAD_REG base, r0=%ymm5, r1=%ymm6, r2=%ymm7, r3=%ymm8, r4=%ymm9
	vmovdqa64 0(\base), \r0
	vmovdqa64 32(\base), \r1
	vmovdqa64 64(\base), \r2
	vmovdqa64 96(\base), \r3
	vmovdqa64 128(\base), \r4
.endm

.macro FE5X4_STORE off, r0=%ymm0, r1=%ymm1, r2=%ymm2, r3=%ymm3, r4=%ymm4
	vmovdqa64 \r0, (\off+0)(%rsp)
	vmovdqa64 \r1, (\off+32)(%rsp)
	vmovdqa64 \r2, (\off+64)(%rsp)
	vmovdqa64 \r3, (\off+96)(%rsp)
	vmovdqa64 \r4, (\off+128)(%rsp)
.endm

.macro FE5X4_CARRY_04
	vpsrlq	$51, %ymm4, %ymm28
	vpandq	%ymm31, %ymm4, %ymm4
	vpmullq	%ymm30, %ymm28, %ymm28

	vpsrlq	$51, %ymm3, %ymm29
	vpandq	%ymm31, %ymm3, %ymm3
	vpaddq	%ymm29, %ymm4, %ymm4

	vpsrlq	$51, %ymm2, %ymm29
	vpandq	%ymm31, %ymm2, %ymm2
	vpaddq	%ymm29, %ymm3, %ymm3

	vpsrlq	$51, %ymm1, %ymm29
	vpandq	%ymm31, %ymm1, %ymm1
	vpaddq	%ymm29, %ymm2, %ymm2

	vpsrlq	$51, %ymm0, %ymm29
	vpandq	%ymm31, %ymm0, %ymm0
	vpaddq	%ymm29, %ymm1, %ymm1

	vpaddq	%ymm28, %ymm0, %ymm0
.endm

/*
 * 4-lane 5x51-bit multiplication mod 2^255 - 19 using AVX-512 IFMA, without trailing carry.
 * Inputs:  a in %ymm0..%ymm4, b in %ymm5..%ymm9 (each limb < 2^52)
 * Output:  a*b in %ymm0..%ymm4 (each limb < 267 * 2^52 < 2^61)
 * Clobbers: %ymm10..%ymm29
 */
.macro FE5X4_MUL_NOCARRY
	vpxorq	%ymm10, %ymm10, %ymm10
	vpxorq	%ymm11, %ymm11, %ymm11
	vpxorq	%ymm12, %ymm12, %ymm12
	vpxorq	%ymm13, %ymm13, %ymm13
	vpxorq	%ymm14, %ymm14, %ymm14
	vpxorq	%ymm15, %ymm15, %ymm15
	vpxorq	%ymm16, %ymm16, %ymm16
	vpxorq	%ymm17, %ymm17, %ymm17
	vpxorq	%ymm18, %ymm18, %ymm18

	vpxorq	%ymm19, %ymm19, %ymm19
	vpxorq	%ymm20, %ymm20, %ymm20
	vpxorq	%ymm21, %ymm21, %ymm21
	vpxorq	%ymm22, %ymm22, %ymm22
	vpxorq	%ymm23, %ymm23, %ymm23
	vpxorq	%ymm24, %ymm24, %ymm24
	vpxorq	%ymm25, %ymm25, %ymm25
	vpxorq	%ymm26, %ymm26, %ymm26
	vpxorq	%ymm27, %ymm27, %ymm27

	/* i = 4 (high limbs first) */
	vpmadd52luq %ymm5, %ymm4, %ymm14
	vpmadd52huq %ymm5, %ymm4, %ymm23
	vpmadd52luq %ymm6, %ymm4, %ymm15
	vpmadd52huq %ymm6, %ymm4, %ymm24
	vpmadd52luq %ymm7, %ymm4, %ymm16
	vpmadd52huq %ymm7, %ymm4, %ymm25
	vpmadd52luq %ymm8, %ymm4, %ymm17
	vpmadd52huq %ymm8, %ymm4, %ymm26
	vpmadd52luq %ymm9, %ymm4, %ymm18
	vpmadd52huq %ymm9, %ymm4, %ymm27

	/* i = 3 */
	vpmadd52luq %ymm5, %ymm3, %ymm13
	vpmadd52huq %ymm5, %ymm3, %ymm22
	vpmadd52luq %ymm6, %ymm3, %ymm14
	vpmadd52huq %ymm6, %ymm3, %ymm23
	vpmadd52luq %ymm7, %ymm3, %ymm15
	vpmadd52huq %ymm7, %ymm3, %ymm24
	vpmadd52luq %ymm8, %ymm3, %ymm16
	vpmadd52huq %ymm8, %ymm3, %ymm25
	vpmadd52luq %ymm9, %ymm3, %ymm17
	vpmadd52huq %ymm9, %ymm3, %ymm26

	/* i = 2 */
	vpmadd52luq %ymm5, %ymm2, %ymm12
	vpmadd52huq %ymm5, %ymm2, %ymm21
	vpmadd52luq %ymm6, %ymm2, %ymm13
	vpmadd52huq %ymm6, %ymm2, %ymm22
	vpmadd52luq %ymm7, %ymm2, %ymm14
	vpmadd52huq %ymm7, %ymm2, %ymm23
	vpmadd52luq %ymm8, %ymm2, %ymm15
	vpmadd52huq %ymm8, %ymm2, %ymm24
	vpmadd52luq %ymm9, %ymm2, %ymm16
	vpmadd52huq %ymm9, %ymm2, %ymm25

	/* i = 1 */
	vpmadd52luq %ymm5, %ymm1, %ymm11
	vpmadd52huq %ymm5, %ymm1, %ymm20
	vpmadd52luq %ymm6, %ymm1, %ymm12
	vpmadd52huq %ymm6, %ymm1, %ymm21
	vpmadd52luq %ymm7, %ymm1, %ymm13
	vpmadd52huq %ymm7, %ymm1, %ymm22
	vpmadd52luq %ymm8, %ymm1, %ymm14
	vpmadd52huq %ymm8, %ymm1, %ymm23
	vpmadd52luq %ymm9, %ymm1, %ymm15
	vpmadd52huq %ymm9, %ymm1, %ymm24

	/* i = 0 */
	vpmadd52luq %ymm5, %ymm0, %ymm10
	vpmadd52huq %ymm5, %ymm0, %ymm19
	vpmadd52luq %ymm6, %ymm0, %ymm11
	vpmadd52huq %ymm6, %ymm0, %ymm20
	vpmadd52luq %ymm7, %ymm0, %ymm12
	vpmadd52huq %ymm7, %ymm0, %ymm21
	vpmadd52luq %ymm8, %ymm0, %ymm13
	vpmadd52huq %ymm8, %ymm0, %ymm22
	vpmadd52luq %ymm9, %ymm0, %ymm14
	vpmadd52huq %ymm9, %ymm0, %ymm23

	/* Fold t[k] = (L[k] + 2*H[k-1]) + 19*(L[k+5] + 2*H[k+4]).
	 * Shift+add *19 = (x<<4) + (x<<1) + x? Actually vpmullq is 1 uop/3cy on Zen4!
	 * Use vpmullq into independent dst regs and start ymm27 first. */
	vpaddq	%ymm27, %ymm27, %ymm27
	vpaddq	%ymm22, %ymm22, %ymm22
	vpaddq	%ymm22, %ymm14, %ymm4
	vpmullq	%ymm30, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm4, %ymm4

	vpaddq	%ymm26, %ymm26, %ymm26
	vpaddq	%ymm26, %ymm18, %ymm18
	vpaddq	%ymm21, %ymm21, %ymm21
	vpaddq	%ymm21, %ymm13, %ymm3
	vpmullq	%ymm30, %ymm18, %ymm18
	vpaddq	%ymm18, %ymm3, %ymm3

	vpaddq	%ymm25, %ymm25, %ymm25
	vpaddq	%ymm25, %ymm17, %ymm17
	vpaddq	%ymm20, %ymm20, %ymm20
	vpaddq	%ymm20, %ymm12, %ymm2
	vpmullq	%ymm30, %ymm17, %ymm17
	vpaddq	%ymm17, %ymm2, %ymm2

	vpaddq	%ymm24, %ymm24, %ymm24
	vpaddq	%ymm24, %ymm16, %ymm16
	vpaddq	%ymm19, %ymm19, %ymm19
	vpaddq	%ymm19, %ymm11, %ymm1
	vpmullq	%ymm30, %ymm16, %ymm16
	vpaddq	%ymm16, %ymm1, %ymm1

	vpaddq	%ymm23, %ymm23, %ymm23
	vpaddq	%ymm23, %ymm15, %ymm15
	vpmullq	%ymm30, %ymm15, %ymm15
	vpaddq	%ymm15, %ymm10, %ymm0
.endm

/*
 * 4-lane 5x51-bit multiplication mod 2^255 - 19 using AVX-512 IFMA.
 * Inputs:  a in %ymm0..%ymm4, b in %ymm5..%ymm9 (each limb < 2^52)
 * Output:  a*b in %ymm0..%ymm4 (each limb < 2^51 + 10260 << 2^52)
 * Clobbers: %ymm10..%ymm29
 */
.macro FE5X4_MUL_REGS
	FE5X4_MUL_NOCARRY
	FE5X4_CARRY_04
.endm

/*
 * 4-lane 5x51-bit squaring mod 2^255 - 19 using AVX-512 IFMA, without trailing carry.
 * Input/Output: a in %ymm0..%ymm4 (preserves %ymm5..%ymm9).
 * Output limbs < 229 * 2^52 < 2^60.
 */
.macro FE5X4_SQR_NOCARRY
	vpxorq	%ymm10, %ymm10, %ymm10
	vpxorq	%ymm11, %ymm11, %ymm11
	vpxorq	%ymm12, %ymm12, %ymm12
	vpxorq	%ymm13, %ymm13, %ymm13
	vpxorq	%ymm14, %ymm14, %ymm14
	vpxorq	%ymm15, %ymm15, %ymm15
	vpxorq	%ymm16, %ymm16, %ymm16
	vpxorq	%ymm17, %ymm17, %ymm17
	vpxorq	%ymm18, %ymm18, %ymm18

	vpxorq	%ymm19, %ymm19, %ymm19
	vpxorq	%ymm20, %ymm20, %ymm20
	vpxorq	%ymm21, %ymm21, %ymm21
	vpxorq	%ymm22, %ymm22, %ymm22
	vpxorq	%ymm23, %ymm23, %ymm23
	vpxorq	%ymm24, %ymm24, %ymm24
	vpxorq	%ymm25, %ymm25, %ymm25
	vpxorq	%ymm26, %ymm26, %ymm26
	vpxorq	%ymm27, %ymm27, %ymm27

	vpmadd52luq %ymm4, %ymm3, %ymm17
	vpmadd52huq %ymm4, %ymm3, %ymm26

	vpmadd52luq %ymm4, %ymm2, %ymm16
	vpmadd52huq %ymm4, %ymm2, %ymm25
	vpmadd52luq %ymm3, %ymm2, %ymm15
	vpmadd52huq %ymm3, %ymm2, %ymm24

	vpmadd52luq %ymm4, %ymm1, %ymm15
	vpmadd52huq %ymm4, %ymm1, %ymm24
	vpmadd52luq %ymm3, %ymm1, %ymm14
	vpmadd52huq %ymm3, %ymm1, %ymm23
	vpmadd52luq %ymm2, %ymm1, %ymm13
	vpmadd52huq %ymm2, %ymm1, %ymm22

	vpmadd52luq %ymm4, %ymm0, %ymm14
	vpmadd52huq %ymm4, %ymm0, %ymm23
	vpmadd52luq %ymm3, %ymm0, %ymm13
	vpmadd52huq %ymm3, %ymm0, %ymm22
	vpmadd52luq %ymm2, %ymm0, %ymm12
	vpmadd52huq %ymm2, %ymm0, %ymm21
	vpmadd52luq %ymm1, %ymm0, %ymm11
	vpmadd52huq %ymm1, %ymm0, %ymm20

	vpaddq	%ymm17, %ymm17, %ymm17
	vpaddq	%ymm16, %ymm16, %ymm16
	vpaddq	%ymm15, %ymm15, %ymm15
	vpaddq	%ymm14, %ymm14, %ymm14
	vpaddq	%ymm13, %ymm13, %ymm13
	vpaddq	%ymm12, %ymm12, %ymm12
	vpaddq	%ymm11, %ymm11, %ymm11

	vpaddq	%ymm26, %ymm26, %ymm26
	vpaddq	%ymm25, %ymm25, %ymm25
	vpaddq	%ymm24, %ymm24, %ymm24
	vpaddq	%ymm23, %ymm23, %ymm23
	vpaddq	%ymm22, %ymm22, %ymm22
	vpaddq	%ymm21, %ymm21, %ymm21
	vpaddq	%ymm20, %ymm20, %ymm20

	/* Diagonal squares: a4^2 first (feeds t[4] and carry chain). */
	vpmadd52luq %ymm4, %ymm4, %ymm18
	vpmadd52huq %ymm4, %ymm4, %ymm27
	vpmadd52luq %ymm3, %ymm3, %ymm16
	vpmadd52huq %ymm3, %ymm3, %ymm25
	vpmadd52luq %ymm2, %ymm2, %ymm14
	vpmadd52huq %ymm2, %ymm2, %ymm23
	vpmadd52luq %ymm1, %ymm1, %ymm12
	vpmadd52huq %ymm1, %ymm1, %ymm21
	vpmadd52luq %ymm0, %ymm0, %ymm10
	vpmadd52huq %ymm0, %ymm0, %ymm19

	vpaddq	%ymm27, %ymm27, %ymm27
	vpmullq	%ymm30, %ymm27, %ymm27
	vpaddq	%ymm22, %ymm22, %ymm22
	vpaddq	%ymm22, %ymm14, %ymm4
	vpaddq	%ymm27, %ymm4, %ymm4

	vpaddq	%ymm26, %ymm26, %ymm26
	vpaddq	%ymm26, %ymm18, %ymm18
	vpmullq	%ymm30, %ymm18, %ymm18
	vpaddq	%ymm21, %ymm21, %ymm21
	vpaddq	%ymm21, %ymm13, %ymm3
	vpaddq	%ymm18, %ymm3, %ymm3

	vpaddq	%ymm25, %ymm25, %ymm25
	vpaddq	%ymm25, %ymm17, %ymm17
	vpmullq	%ymm30, %ymm17, %ymm17
	vpaddq	%ymm20, %ymm20, %ymm20
	vpaddq	%ymm20, %ymm12, %ymm2
	vpaddq	%ymm17, %ymm2, %ymm2

	vpaddq	%ymm24, %ymm24, %ymm24
	vpaddq	%ymm24, %ymm16, %ymm16
	vpmullq	%ymm30, %ymm16, %ymm16
	vpaddq	%ymm19, %ymm19, %ymm19
	vpaddq	%ymm19, %ymm11, %ymm1
	vpaddq	%ymm16, %ymm1, %ymm1

	vpaddq	%ymm23, %ymm23, %ymm23
	vpaddq	%ymm23, %ymm15, %ymm15
	vpmullq	%ymm30, %ymm15, %ymm15
	vpaddq	%ymm15, %ymm10, %ymm0
.endm

/*
 * 4-lane 5x51-bit squaring mod 2^255 - 19 using AVX-512 IFMA.
 * Input/Output: a in %ymm0..%ymm4 (preserves %ymm5..%ymm9).
 */
.macro FE5X4_SQR_REGS
	FE5X4_SQR_NOCARRY
	FE5X4_CARRY_04
.endm

/*
 * Square %ymm0..%ymm4 count times in place (zero stack traffic).
 */
.macro FE5X4_SQN count, reg=%r9d
	movl	\count, \reg
1:
	FE5X4_SQR_REGS
	decl	\reg
	jnz	1b
.endm

/*
 * Extended twisted Edwards doubling on P = %ymm0..%ymm4 = [X, Y, Z, T].
 * Inputs may be uncarried (< 267 * 2^52); outputs are uncarried (< 267 * 2^52).
 * Updates P in place in %ymm0..%ymm4.
 * Expects %r9d = 0xd.
 */
.macro PT5_DBL
	/* U = [X, Y, Z, X+Y] (X+Y < 534 * 2^52 < 2^62) */
	vpermq	$0x00, %ymm0, %ymm28
	vpermq	$0x55, %ymm0, %ymm29
	vpaddq	%ymm29, %ymm28, %ymm0{%k1}
	vpermq	$0x00, %ymm1, %ymm28
	vpermq	$0x55, %ymm1, %ymm29
	vpaddq	%ymm29, %ymm28, %ymm1{%k1}
	vpermq	$0x00, %ymm2, %ymm28
	vpermq	$0x55, %ymm2, %ymm29
	vpaddq	%ymm29, %ymm28, %ymm2{%k1}
	vpermq	$0x00, %ymm3, %ymm28
	vpermq	$0x55, %ymm3, %ymm29
	vpaddq	%ymm29, %ymm28, %ymm3{%k1}
	vpermq	$0x00, %ymm4, %ymm28
	vpermq	$0x55, %ymm4, %ymm29
	vpaddq	%ymm29, %ymm28, %ymm4{%k1}
	FE5X4_CARRY_04

	/* S = [A=X^2, B=Y^2, C'=Z^2, E'=(X+Y)^2], uncarried (< 229 * 2^52) */
	FE5X4_SQR_NOCARRY

	/* V = [E, G, F, H] = [E', B, B, 0] + 2048p - [A+B, A, A+2C', A+B] */
	kmovw	%r9d, %k7		/* lanes 0, 2, 3 (0xd) */
	.irp p, "0,5,1", "1,6,0", "2,7,0", "3,8,0", "4,9,0"
	_PT5_DBL_LIMB \p
	.endr
	FE5X4_CARRY_04

	/* L = [E, G, F, E], R = [F, H, G, H] (limb 4 first to overlap carry(t[4])*19 -> ymm0) */
	vpermq	$0xde, %ymm4, %ymm9
	vpermq	$0x24, %ymm4, %ymm4
	vpermq	$0xde, %ymm3, %ymm8
	vpermq	$0x24, %ymm3, %ymm3
	vpermq	$0xde, %ymm2, %ymm7
	vpermq	$0x24, %ymm2, %ymm2
	vpermq	$0xde, %ymm1, %ymm6
	vpermq	$0x24, %ymm1, %ymm1
	vpermq	$0xde, %ymm0, %ymm5
	vpermq	$0x24, %ymm0, %ymm0

	FE5X4_MUL_NOCARRY
.endm



.macro _PT5_DBL_LIMB s, p, is0
	vpermq	$0x17, %ymm\s, %ymm\p{%k2}{z}
	vpermq	$0x00, %ymm\s, %ymm10		/* [A, A, A, A] */
	vpermq	$0x65, %ymm\s, %ymm11		/* [B, B, C', B] */
	vpaddq	%ymm11, %ymm11, %ymm11{%k3}	/* [B, B, 2C', B] */
	vpaddq	%ymm11, %ymm10, %ymm10{%k7}	/* [A+B, A, A+2C', A+B] */
	.if \is0
	vpaddq	.Led_2048p0(%rip){1to4}, %ymm\p, %ymm\p
	.else
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm\p, %ymm\p
	.endif
	vpsubq	%ymm10, %ymm\p, %ymm\s
.endm

/*
 * Extended + cached/duif addition/subtraction.
 * P = %ymm0..%ymm4 = [X1, Y1, Z1, T1], uncarried (< 267 * 2^52).
 * q_ptr = pointer to 160-byte [y-x, y+x, 2dT, 2Z], carried (< 2^52).
 * neg_mask_gpr = 0 (add) or 0xf (sub).
 * Outputs P in %ymm0..%ymm4 uncarried (< 267 * 2^52).
 * Expects %r10d = 1, %r11d = 2.
 */
.macro _PT5_ADD_COMB s, p, t, is0
	vpermq	$0x7d, %ymm\s, %ymm\p
	vpermq	$0x28, %ymm\s, %ymm\t
	.if \is0
	vpaddq	.Led_2048p0(%rip){1to4}, %ymm\p, %ymm\p{%k5}
	.else
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm\p, %ymm\p{%k5}
	.endif
	vpsubq	%ymm\t, %ymm\p, %ymm\s{%k5}
	vpaddq	%ymm\t, %ymm\p, %ymm\s{%k6}
.endm



.macro PT5_ADD_CACHED_CLEAN q_ptr, neg_mask_gpr, may_neg=1
	/* Extract X1 in %ymm10..%ymm14, build [Y1, Y1, T1, Z1] in %ymm0..%ymm4. */
	vpermq	$0x00, %ymm0, %ymm10
	vpermq	$0xb5, %ymm0, %ymm0
	vpermq	$0x00, %ymm1, %ymm11
	vpermq	$0xb5, %ymm1, %ymm1
	vpermq	$0x00, %ymm2, %ymm12
	vpermq	$0xb5, %ymm2, %ymm2
	vpermq	$0x00, %ymm3, %ymm13
	vpermq	$0xb5, %ymm3, %ymm3
	vpermq	$0x00, %ymm4, %ymm14
	vpermq	$0xb5, %ymm4, %ymm4

	kmovw	%r10d, %k7		/* 0x1 */
	vpaddq	.Led_2048p0(%rip){1to4}, %ymm0, %ymm0{%k7}
	vpsubq	%ymm10, %ymm0, %ymm0{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm1, %ymm1{%k7}
	vpsubq	%ymm11, %ymm1, %ymm1{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm2, %ymm2{%k7}
	vpsubq	%ymm12, %ymm2, %ymm2{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm3, %ymm3{%k7}
	vpsubq	%ymm13, %ymm3, %ymm3{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm4, %ymm4{%k7}
	vpsubq	%ymm14, %ymm4, %ymm4{%k7}

	kmovw	%r11d, %k7		/* 0x2 */
	vpaddq	%ymm10, %ymm0, %ymm0{%k7}
	vpaddq	%ymm11, %ymm1, %ymm1{%k7}
	vpaddq	%ymm12, %ymm2, %ymm2{%k7}
	vpaddq	%ymm13, %ymm3, %ymm3{%k7}
	vpaddq	%ymm14, %ymm4, %ymm4{%k7}
	FE5X4_CARRY_04

	/* Load Q = [y-x, y+x, 2dT, 2Z], branchless swap lanes 0/1 if neg. */
	FE5X4_LOAD_REG \q_ptr
	.if \may_neg
	kmovw	\neg_mask_gpr, %k7
	vpermq	$0xe1, %ymm5, %ymm5{%k7}
	vpermq	$0xe1, %ymm6, %ymm6{%k7}
	vpermq	$0xe1, %ymm7, %ymm7{%k7}
	vpermq	$0xe1, %ymm8, %ymm8{%k7}
	vpermq	$0xe1, %ymm9, %ymm9{%k7}
	.endif

	FE5X4_MUL_NOCARRY

	/* V = [b-a, d+c, d-c, b+a] = pos([b,d,d,b]) +/- op([a,c,c,a]). */
	_PT5_ADD_COMB 0, 5, 10, 1
	_PT5_ADD_COMB 1, 6, 11, 0
	_PT5_ADD_COMB 2, 7, 12, 0
	_PT5_ADD_COMB 3, 8, 13, 0
	_PT5_ADD_COMB 4, 9, 14, 0

	.if \may_neg
	/* Preload L/R permute indices in parallel with FE5X4_CARRY_04. */
	testl	\neg_mask_gpr, \neg_mask_gpr
	leaq	.Led_perm_pos(%rip), %rax
	leaq	.Led_perm_neg(%rip), %r8
	cmovnzq	%r8, %rax
	vmovdqa64 0(%rax), %ymm15
	vmovdqa64 32(%rax), %ymm16
	FE5X4_CARRY_04
	/* Fused branchless swap lanes 1/2 (G, F) if neg + L/R permute (limb 4 first). */
	vpermq	%ymm4, %ymm16, %ymm9
	vpermq	%ymm4, %ymm15, %ymm4
	vpermq	%ymm3, %ymm16, %ymm8
	vpermq	%ymm3, %ymm15, %ymm3
	vpermq	%ymm2, %ymm16, %ymm7
	vpermq	%ymm2, %ymm15, %ymm2
	vpermq	%ymm1, %ymm16, %ymm6
	vpermq	%ymm1, %ymm15, %ymm1
	vpermq	%ymm0, %ymm16, %ymm5
	vpermq	%ymm0, %ymm15, %ymm0
	.else
	FE5X4_CARRY_04
	vpermq	$0xde, %ymm4, %ymm9
	vpermq	$0x24, %ymm4, %ymm4
	vpermq	$0xde, %ymm3, %ymm8
	vpermq	$0x24, %ymm3, %ymm3
	vpermq	$0xde, %ymm2, %ymm7
	vpermq	$0x24, %ymm2, %ymm2
	vpermq	$0xde, %ymm1, %ymm6
	vpermq	$0x24, %ymm1, %ymm1
	vpermq	$0xde, %ymm0, %ymm5
	vpermq	$0x24, %ymm0, %ymm0
	.endif

	FE5X4_MUL_NOCARRY
.endm

/*
 * Convert P = %ymm0..%ymm4 = [X, Y, Z, T] (uncarried < 267 * 2^52) to cached
 * [Y-X, Y+X, 2dT, 2Z] (carried < 2^52) and store at dst_ptr.
 * Clobbers %ymm5..%ymm29, %k7. Expects %r10d = 1, %r11d = 2.
 */
.macro PT5_TO_CACHED dst_ptr
	vpermq	$0x00, %ymm0, %ymm10
	vpermq	$0xb5, %ymm0, %ymm0
	vpermq	$0x00, %ymm1, %ymm11
	vpermq	$0xb5, %ymm1, %ymm1
	vpermq	$0x00, %ymm2, %ymm12
	vpermq	$0xb5, %ymm2, %ymm2
	vpermq	$0x00, %ymm3, %ymm13
	vpermq	$0xb5, %ymm3, %ymm3
	vpermq	$0x00, %ymm4, %ymm14
	vpermq	$0xb5, %ymm4, %ymm4

	kmovw	%r10d, %k7
	vpaddq	.Led_2048p0(%rip){1to4}, %ymm0, %ymm0{%k7}
	vpsubq	%ymm10, %ymm0, %ymm0{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm1, %ymm1{%k7}
	vpsubq	%ymm11, %ymm1, %ymm1{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm2, %ymm2{%k7}
	vpsubq	%ymm12, %ymm2, %ymm2{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm3, %ymm3{%k7}
	vpsubq	%ymm13, %ymm3, %ymm3{%k7}
	vpaddq	.Led_2048p1(%rip){1to4}, %ymm4, %ymm4{%k7}
	vpsubq	%ymm14, %ymm4, %ymm4{%k7}

	kmovw	%r11d, %k7
	vpaddq	%ymm10, %ymm0, %ymm0{%k7}
	vpaddq	%ymm11, %ymm1, %ymm1{%k7}
	vpaddq	%ymm12, %ymm2, %ymm2{%k7}
	vpaddq	%ymm13, %ymm3, %ymm3{%k7}
	vpaddq	%ymm14, %ymm4, %ymm4{%k7}
	FE5X4_CARRY_04

	leaq	.Led_k_tocached(%rip), %rax
	FE5X4_LOAD_REG %rax
	FE5X4_MUL_REGS

	vmovdqa64 %ymm0, 0(\dst_ptr)
	vmovdqa64 %ymm1, 32(\dst_ptr)
	vmovdqa64 %ymm2, 64(\dst_ptr)
	vmovdqa64 %ymm3, 96(\dst_ptr)
	vmovdqa64 %ymm4, 128(\dst_ptr)
.endm

/*
 * Canonicalize one lane (lane_idx in 0..3) of 5x51-bit vector at off(%rsp)
 * into 32-byte little-endian canonical mod p at dst(32 bytes).
 * Preserves %rdi, %rsi, %r12..%r15.
 */
.macro CANON_LANE_TO_BUF off, lane_idx, dst_off
	movq	(\off+0+\lane_idx*8)(%rsp), %r8
	movq	(\off+32+\lane_idx*8)(%rsp), %r9
	movq	(\off+64+\lane_idx*8)(%rsp), %r10
	movq	(\off+96+\lane_idx*8)(%rsp), %r11
	movq	(\off+128+\lane_idx*8)(%rsp), %rax
	call	.Lfe5_canon_scalar
	movq	%r8,  (\dst_off+0)(%rsp)
	movq	%r9,  (\dst_off+8)(%rsp)
	movq	%r10, (\dst_off+16)(%rsp)
	movq	%r11, (\dst_off+24)(%rsp)
.endm

.text
.p2align 4
/*
 * Canonicalize 5x51-bit scalar in (r8, r9, r10, r11, rax) mod (2^255 - 19)
 * into 4x64-bit canonical LE in (r8, r9, r10, r11).
 * Clobbers rax, rcx.
 */
.Lfe5_canon_scalar:
	movabsq	$0x0007ffffffffffff, %rcx
	/* Two carry ripples from limb 4 -> 0 -> 1 -> 2 -> 3 -> 4 -> 0 */
	pushq	%rdx
	movq	%rax, %rdx
	shrq	$51, %rdx
	andq	%rcx, %rax
	imulq	$19, %rdx, %rdx
	addq	%rdx, %r8

	movq	%r8, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r8
	addq	%rdx, %r9

	movq	%r9, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r9
	addq	%rdx, %r10

	movq	%r10, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r10
	addq	%rdx, %r11

	movq	%r11, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r11
	addq	%rdx, %rax

	movq	%rax, %rdx
	shrq	$51, %rdx
	andq	%rcx, %rax
	imulq	$19, %rdx, %rdx
	addq	%rdx, %r8

	movq	%r8, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r8
	addq	%rdx, %r9

	movq	%r9, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r9
	addq	%rdx, %r10

	movq	%r10, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r10
	addq	%rdx, %r11

	movq	%r11, %rdx
	shrq	$51, %rdx
	andq	%rcx, %r11
	addq	%rdx, %rax

	/* Conditional subtract p by computing q = (x + 19) >> 255. */
	pushq	%rbx
	pushq	%rsi
	movq	%r8, %rdx
	addq	$19, %rdx
	movq	%rdx, %rbx
	shrq	$51, %rbx
	andq	%rcx, %rdx

	addq	%r9, %rbx
	movq	%rbx, %rsi
	shrq	$51, %rsi
	andq	%rcx, %rbx

	addq	%r10, %rsi
	pushq	%rdi
	movq	%rsi, %rdi
	shrq	$51, %rdi
	andq	%rcx, %rsi

	addq	%r11, %rdi
	pushq	%r12
	movq	%rdi, %r12
	shrq	$51, %r12
	andq	%rcx, %rdi

	addq	%rax, %r12
	movq	%r12, %rcx
	shrq	$51, %rcx		/* 1 if x >= p */
	shlq	$13, %r12
	shrq	$13, %r12		/* mask limb 4 to 51 bits before testq %rcx */
	testq	%rcx, %rcx
	cmovnzq	%rdx, %r8
	cmovnzq	%rbx, %r9
	cmovnzq	%rsi, %r10
	cmovnzq	%rdi, %r11
	cmovnzq	%r12, %rax
	popq	%r12
	popq	%rdi
	popq	%rsi
	popq	%rbx
	popq	%rdx

	/* Pack 5x51-bit -> 4x64-bit LE in (r8, r9, r10, r11). */
	movq	%r9, %rcx
	shlq	$51, %rcx
	orq	%rcx, %r8

	shrq	$13, %r9
	movq	%r10, %rcx
	shlq	$38, %rcx
	orq	%rcx, %r9

	shrq	$26, %r10
	movq	%r11, %rcx
	shlq	$25, %rcx
	orq	%rcx, %r10

	shrq	$39, %r11
	movq	%rax, %rcx
	shlq	$12, %rcx
	orq	%rcx, %r11
	ret

/*
 * Unpack 32-byte LE (top bit masked) from (%rax) into 5x51-bit limbs at
 * lane offset (%rcx) of stack buffer (%rsp + off).
 * Better: inline unpack helper returning (r8..r11, rax).
 */
.Lunpack32_to_5x51:
	movq	0(%rdi), %r8
	movq	8(%rdi), %r9
	movq	16(%rdi), %r10
	movq	24(%rdi), %r11
	btrq	$63, %r11
	movabsq	$0x0007ffffffffffff, %rax
	movq	%r11, %rcx
	shrq	$12, %rcx
	andq	%rax, %rcx		/* limb 4 -> rcx */
	/* Save limb 4, pack 3, 2, 1, 0 */
	pushq	%rcx
	movq	%r11, %rcx
	shlq	$39, %rcx
	movq	%r10, %r11
	shrq	$25, %r11
	orq	%rcx, %r11
	andq	%rax, %r11		/* limb 3 -> r11 */

	movq	%r10, %rcx
	shlq	$26, %rcx
	movq	%r9, %r10
	shrq	$38, %r10
	orq	%rcx, %r10
	andq	%rax, %r10		/* limb 2 -> r10 */

	movq	%r9, %rcx
	shlq	$13, %rcx
	movq	%r8, %r9
	shrq	$51, %r9
	orq	%rcx, %r9
	andq	%rax, %r9		/* limb 1 -> r9 */

	andq	%rax, %r8		/* limb 0 -> r8 */
	popq	%rax			/* limb 4 -> rax */
	ret

.p2align 4
.globl hw_ed25519_verify_ifma_core
.type hw_ed25519_verify_ifma_core, @function
hw_ed25519_verify_ifma_core:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rsp, %rbp
	andq	$-32, %rsp
	subq	$FRAME_SIZE, %rsp

	/* Save arguments in callee-saved regs. */
	movq	%rdi, %r12		/* sig */
	movq	%rsi, %r13		/* pub */
	movq	%rdx, %r14		/* ws */
	movq	%rcx, %r15		/* wh */
	movl	%r8d, %ebx		/* top */

	/* Initialize pinned constants and opmasks. */
	movabsq	$0x0007ffffffffffff, %rax
	vpbroadcastq %rax, %ymm31
	movl	$19, %eax
	vpbroadcastq %rax, %ymm30
	movl	$0x8, %eax
	kmovw	%eax, %k1
	movl	$0x7, %eax
	kmovw	%eax, %k2
	movl	$0x4, %eax
	kmovw	%eax, %k3
	movl	$0x9, %eax
	kmovw	%eax, %k4
	movl	$0x5, %eax
	kmovw	%eax, %k5
	movl	$0xa, %eax
	kmovw	%eax, %k6

	/* Zero OFF_Y. */
	vpxorq	%ymm0, %ymm0, %ymm0
	FE5X4_STORE OFF_Y, %ymm0, %ymm0, %ymm0, %ymm0, %ymm0

	/* Unpack y_A (pub) into lane 0 of OFF_Y. */
	movq	%r13, %rdi
	call	.Lunpack32_to_5x51
	movq	%r8,  (OFF_Y+0)(%rsp)
	movq	%r9,  (OFF_Y+32)(%rsp)
	movq	%r10, (OFF_Y+64)(%rsp)
	movq	%r11, (OFF_Y+96)(%rsp)
	movq	%rax, (OFF_Y+128)(%rsp)

	/* Unpack y_R (sig[0..31]) into lane 1 of OFF_Y. */
	movq	%r12, %rdi
	call	.Lunpack32_to_5x51
	movq	%r8,  (OFF_Y+8)(%rsp)
	movq	%r9,  (OFF_Y+40)(%rsp)
	movq	%r10, (OFF_Y+72)(%rsp)
	movq	%r11, (OFF_Y+104)(%rsp)
	movq	%rax, (OFF_Y+136)(%rsp)

	/* Parallel (A, R) square-root decoding in lanes 0 and 1! */
	FE5X4_LOAD OFF_Y
	FE5X4_SQR_REGS			/* ymm0..4 = y^2 */
	FE5X4_STORE OFF_T		/* save y^2 */

	/* num = y^2 - 1 = y^2 + 2p - 1 */
	vpaddq	.Led_2p0m1(%rip){1to4}, %ymm0, %ymm0
	vpaddq	.Led_2p1(%rip){1to4}, %ymm1, %ymm1
	vpaddq	.Led_2p1(%rip){1to4}, %ymm2, %ymm2
	vpaddq	.Led_2p1(%rip){1to4}, %ymm3, %ymm3
	vpaddq	.Led_2p1(%rip){1to4}, %ymm4, %ymm4
	FE5X4_CARRY_04
	FE5X4_STORE OFF_NUM

	/* den = d * y^2 + 1 */
	FE5X4_LOAD OFF_T
	leaq	.Led_k_d(%rip), %rax
	FE5X4_LOAD_REG %rax
	FE5X4_MUL_REGS
	vpaddq	.Led_one(%rip){1to4}, %ymm0, %ymm0
	FE5X4_CARRY_04
	FE5X4_STORE OFF_DEN

	/* den2, den3, den4, den6, t = num * den^7 */
	FE5X4_SQR_REGS
	FE5X4_STORE OFF_Z2		/* den2 */
	FE5X4_LOAD OFF_DEN, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_DEN3		/* den3 */

	FE5X4_LOAD OFF_Z2
	FE5X4_SQR_REGS			/* den4 */
	FE5X4_LOAD OFF_Z2, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS			/* den6 */
	FE5X4_LOAD OFF_DEN, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS			/* den7 */
	FE5X4_LOAD OFF_NUM, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS			/* t = num * den^7 */
	FE5X4_STORE OFF_T

	/* pow2523(t): t^(2^252 - 3) in lockstep for BOTH A and R! */
	FE5X4_SQR_REGS
	FE5X4_STORE OFF_Z2
	FE5X4_SQN $2
	FE5X4_LOAD OFF_T, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z9
	FE5X4_LOAD OFF_Z2, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z11
	FE5X4_SQR_REGS
	FE5X4_LOAD OFF_Z9, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z2_5
	FE5X4_SQN $5
	FE5X4_LOAD OFF_Z2_5, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z2_10
	FE5X4_SQN $10
	FE5X4_LOAD OFF_Z2_10, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z2_20
	FE5X4_SQN $20
	FE5X4_LOAD OFF_Z2_20, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_SQN $10
	FE5X4_LOAD OFF_Z2_10, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z2_50
	FE5X4_SQN $50
	FE5X4_LOAD OFF_Z2_50, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_Z2_100
	FE5X4_SQN $100
	FE5X4_LOAD OFF_Z2_100, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_SQN $50
	FE5X4_LOAD OFF_Z2_50, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_SQN $2
	FE5X4_LOAD OFF_T, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS

	/* x = t * num * den^3 */
	FE5X4_LOAD OFF_NUM, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_LOAD OFF_DEN3, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_STORE OFF_X

	/* chk = x^2 * den */
	FE5X4_SQR_REGS
	FE5X4_LOAD OFF_DEN, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	/* diff = chk + 2p - num */
	FE5X4_LOAD OFF_NUM, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	vpaddq	.Led_2p0(%rip){1to4}, %ymm0, %ymm0
	vpsubq	%ymm5, %ymm0, %ymm0
	vpaddq	.Led_2p1(%rip){1to4}, %ymm1, %ymm1
	vpsubq	%ymm6, %ymm1, %ymm1
	vpaddq	.Led_2p1(%rip){1to4}, %ymm2, %ymm2
	vpsubq	%ymm7, %ymm2, %ymm2
	vpaddq	.Led_2p1(%rip){1to4}, %ymm3, %ymm3
	vpsubq	%ymm8, %ymm3, %ymm3
	vpaddq	.Led_2p1(%rip){1to4}, %ymm4, %ymm4
	vpsubq	%ymm9, %ymm4, %ymm4
	FE5X4_CARRY_04
	FE5X4_STORE OFF_T		/* save chk - num */

	/* x_alt = x * sqrt(-1) for both lanes (computed only if needed, cheap!). */
	CANON_LANE_TO_BUF OFF_T, 0, (OFF_CANON+0)
	CANON_LANE_TO_BUF OFF_T, 1, (OFF_CANON+32)
	movq	(OFF_CANON+0)(%rsp), %rax
	orq	(OFF_CANON+8)(%rsp), %rax
	orq	(OFF_CANON+16)(%rsp), %rax
	orq	(OFF_CANON+24)(%rsp), %rax
	movq	%rax, %r9		/* diffA != 0 */
	movq	(OFF_CANON+32)(%rsp), %rax
	orq	(OFF_CANON+40)(%rsp), %rax
	orq	(OFF_CANON+48)(%rsp), %rax
	orq	(OFF_CANON+56)(%rsp), %rax
	movq	%rax, %r10		/* diffR != 0 */

	/* If either lane needs sqrt(-1), compute x_alt = x * sqrt(-1) and re-check. */
	movq	%r9, %rax
	orq	%r10, %rax
	jz	.Lsqrt_ok

	/* Save r9/r10 across macro clobbers via stack CANON+64/72. */
	movq	%r9, (OFF_CANON+64)(%rsp)
	movq	%r10, (OFF_CANON+72)(%rsp)

	FE5X4_LOAD OFF_X
	leaq	.Led_k_sm1(%rip), %rax
	FE5X4_LOAD_REG %rax
	FE5X4_MUL_REGS

	/* Select lane 0 if diffA != 0, lane 1 if diffR != 0. */
	xorl	%eax, %eax
	cmpq	$0, (OFF_CANON+64)(%rsp)
	setnz	%al
	xorl	%ecx, %ecx
	cmpq	$0, (OFF_CANON+72)(%rsp)
	setnz	%cl
	shll	$1, %ecx
	orl	%ecx, %eax
	kmovw	%eax, %k7
	FE5X4_LOAD OFF_X, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	vmovdqa64 %ymm0, %ymm5{%k7}
	vmovdqa64 %ymm1, %ymm6{%k7}
	vmovdqa64 %ymm2, %ymm7{%k7}
	vmovdqa64 %ymm3, %ymm8{%k7}
	vmovdqa64 %ymm4, %ymm9{%k7}
	FE5X4_STORE OFF_X, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9

	/* Re-verify chk = x^2 * den == num for BOTH lanes. */
	FE5X4_LOAD OFF_X
	FE5X4_SQR_REGS
	FE5X4_LOAD OFF_DEN, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS
	FE5X4_LOAD OFF_NUM, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	vpaddq	.Led_2p0(%rip){1to4}, %ymm0, %ymm0
	vpsubq	%ymm5, %ymm0, %ymm0
	vpaddq	.Led_2p1(%rip){1to4}, %ymm1, %ymm1
	vpsubq	%ymm6, %ymm1, %ymm1
	vpaddq	.Led_2p1(%rip){1to4}, %ymm2, %ymm2
	vpsubq	%ymm7, %ymm2, %ymm2
	vpaddq	.Led_2p1(%rip){1to4}, %ymm3, %ymm3
	vpsubq	%ymm8, %ymm3, %ymm3
	vpaddq	.Led_2p1(%rip){1to4}, %ymm4, %ymm4
	vpsubq	%ymm9, %ymm4, %ymm4
	FE5X4_CARRY_04
	FE5X4_STORE OFF_T
	CANON_LANE_TO_BUF OFF_T, 0, (OFF_CANON+0)
	CANON_LANE_TO_BUF OFF_T, 1, (OFF_CANON+32)
	movq	(OFF_CANON+0)(%rsp), %rax
	orq	(OFF_CANON+8)(%rsp), %rax
	orq	(OFF_CANON+16)(%rsp), %rax
	orq	(OFF_CANON+24)(%rsp), %rax
	orq	(OFF_CANON+32)(%rsp), %rax
	orq	(OFF_CANON+40)(%rsp), %rax
	orq	(OFF_CANON+48)(%rsp), %rax
	orq	(OFF_CANON+56)(%rsp), %rax
	jnz	.Lfail

.Lsqrt_ok:
	/* Canonicalize x_A (lane 0) and x_R (lane 1) into OFF_CANON. */
	CANON_LANE_TO_BUF OFF_X, 0, (OFF_CANON+0)
	CANON_LANE_TO_BUF OFF_X, 1, (OFF_CANON+32)

	/* Check R sign canonicality: if x_R == 0 && (sig[31] >> 7) == 1 -> reject! */
	movzbl	31(%r12), %ecx
	shrl	$7, %ecx		/* s_R */
	movq	(OFF_CANON+32)(%rsp), %rax
	orq	(OFF_CANON+40)(%rsp), %rax
	orq	(OFF_CANON+48)(%rsp), %rax
	orq	(OFF_CANON+56)(%rsp), %rax
	testq	%rax, %rax
	jnz	.Lr_nonzero
	testl	%ecx, %ecx
	jnz	.Lfail
.Lr_nonzero:

	/* Determine negation mask for x_A (negate if par(x_A) == s_A) and x_R (negate if par(x_R) != s_R). */
	movzbl	(OFF_CANON+0)(%rsp), %eax
	andl	$1, %eax
	movzbl	31(%r13), %edx
	shrl	$7, %edx		/* s_A */
	xorl	%edx, %eax
	xorl	$1, %eax		/* bit 0 = 1 if negate x_A */

	movzbl	(OFF_CANON+32)(%rsp), %edx
	andl	$1, %edx
	xorl	%ecx, %edx		/* bit 1 = 1 if negate x_R */
	shll	$1, %edx
	orl	%edx, %eax
	kmovw	%eax, %k7

	/* Reload canonical x_A, x_R as 5x51-bit via unpack (no masking needed, < p). */
	movq	%r12, (OFF_CANON+64)(%rsp)
	leaq	(OFF_CANON+0)(%rsp), %rdi
	call	.Lunpack32_to_5x51
	movq	%r8,  (OFF_X+0)(%rsp)
	movq	%r9,  (OFF_X+32)(%rsp)
	movq	%r10, (OFF_X+64)(%rsp)
	movq	%r11, (OFF_X+96)(%rsp)
	movq	%rax, (OFF_X+128)(%rsp)
	leaq	(OFF_CANON+32)(%rsp), %rdi
	call	.Lunpack32_to_5x51
	movq	%r8,  (OFF_X+8)(%rsp)
	movq	%r9,  (OFF_X+40)(%rsp)
	movq	%r10, (OFF_X+72)(%rsp)
	movq	%r11, (OFF_X+104)(%rsp)
	movq	%rax, (OFF_X+136)(%rsp)
	movq	(OFF_CANON+64)(%rsp), %r12

	/* Apply conditional negation (p - x) using %k7. */
	FE5X4_LOAD OFF_X
	vbroadcastsd .Led_p0(%rip), %ymm5
	vpsubq	%ymm0, %ymm5, %ymm5
	vmovdqa64 %ymm5, %ymm0{%k7}
	vbroadcastsd .Led_p1(%rip), %ymm5
	vpsubq	%ymm1, %ymm5, %ymm5
	vmovdqa64 %ymm5, %ymm1{%k7}
	vbroadcastsd .Led_p1(%rip), %ymm5
	vpsubq	%ymm2, %ymm5, %ymm5
	vmovdqa64 %ymm5, %ymm2{%k7}
	vbroadcastsd .Led_p1(%rip), %ymm5
	vpsubq	%ymm3, %ymm5, %ymm5
	vmovdqa64 %ymm5, %ymm3{%k7}
	vbroadcastsd .Led_p1(%rip), %ymm5
	vpsubq	%ymm4, %ymm5, %ymm5
	vmovdqa64 %ymm5, %ymm4{%k7}
	FE5X4_STORE OFF_X

	/* Save R_ref = [x_R, y_R, 0, 0] in OFF_R_REF. */
	vpxorq	%ymm5, %ymm5, %ymm5
	FE5X4_STORE OFF_R_REF, %ymm5, %ymm5, %ymm5, %ymm5, %ymm5
	.irp idx, 0, 1, 2, 3, 4
	movq	(OFF_X+8+\idx*32)(%rsp), %rax
	movq	%rax, (OFF_R_REF+0+\idx*32)(%rsp)
	movq	(OFF_Y+8+\idx*32)(%rsp), %rax
	movq	%rax, (OFF_R_REF+8+\idx*32)(%rsp)
	.endr

	/* Build neg_A = [x_A, y_A, 1, x_A*y_A] in OFF_CUR. */
	FE5X4_LOAD OFF_X
	FE5X4_LOAD OFF_Y, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	FE5X4_MUL_REGS			/* lane 0 = x_A * y_A */
	FE5X4_STORE OFF_T		/* save T_A in lane 0 of OFF_T */

	vpxorq	%ymm0, %ymm0, %ymm0
	FE5X4_STORE OFF_CUR, %ymm0, %ymm0, %ymm0, %ymm0, %ymm0
	.irp idx, 0, 1, 2, 3, 4
	movq	(OFF_X+\idx*32)(%rsp), %rax
	movq	%rax, (OFF_CUR+0+\idx*32)(%rsp)
	movq	(OFF_Y+\idx*32)(%rsp), %rax
	movq	%rax, (OFF_CUR+8+\idx*32)(%rsp)
	movq	(OFF_T+\idx*32)(%rsp), %rax
	movq	%rax, (OFF_CUR+24+\idx*32)(%rsp)
	.endr
	movq	$1, (OFF_CUR+16)(%rsp)	/* Z_A = 1 */

	/* Pin mask constants in caller-saved GPRs for PT5_DBL / PT5_ADD_CACHED_CLEAN / PT5_TO_CACHED. */
	movl	$0xd, %r9d
	movl	$1, %r10d
	movl	$2, %r11d

	/* Precompute a_odds[0..7] = (1, 3, 5, 7, 9, 11, 13, 15) * (-A) in cached form. */
	FE5X4_LOAD OFF_CUR
	leaq	(OFF_AODDS+0)(%rsp), %rdi
	PT5_TO_CACHED %rdi		/* a_odds[0] = cached(-A) */

	FE5X4_LOAD OFF_CUR
	PT5_DBL				/* 2*(-A) */
	leaq	OFF_A2(%rsp), %rdi
	PT5_TO_CACHED %rdi		/* OFF_A2 = cached(2*(-A)) */

	/* Loop k = 1..7: cur += 2*(-A), a_odds[k] = cached(cur). */
	leaq	(OFF_AODDS+160)(%rsp), %rdi
	movl	$7, %ecx
.Laodds_loop:
	movq	%rdi, (OFF_CANON+64)(%rsp)
	movl	%ecx, (OFF_CANON+72)(%rsp)
	FE5X4_LOAD OFF_CUR
	leaq	OFF_A2(%rsp), %rsi
	PT5_ADD_CACHED_CLEAN %rsi, %edx, 0
	FE5X4_STORE OFF_CUR
	movq	(OFF_CANON+64)(%rsp), %rdi
	PT5_TO_CACHED %rdi
	addq	$160, %rdi
	movl	(OFF_CANON+72)(%rsp), %ecx
	decl	%ecx
	jnz	.Laodds_loop

	/* Initialize P = (0, 1, 1, 0). */
	vpxorq	%ymm0, %ymm0, %ymm0
	vpxorq	%ymm1, %ymm1, %ymm1
	vpxorq	%ymm2, %ymm2, %ymm2
	vpxorq	%ymm3, %ymm3, %ymm3
	vpxorq	%ymm4, %ymm4, %ymm4
	FE5X4_STORE OFF_CUR, %ymm0, %ymm0, %ymm0, %ymm0, %ymm0
	movq	$1, (OFF_CUR+8)(%rsp)	/* Y = 1 */
	movq	$1, (OFF_CUR+16)(%rsp)	/* Z = 1 */
	testl	%ebx, %ebx
	js	.Lverify_eq
	leaq	.Led_b_odds(%rip), %r13	/* base of 64-entry B_ODDS table */
	FE5X4_LOAD OFF_CUR
	jmp	.Lskip_dbl

.p2align 4
.Lwnaf_loop:
	PT5_DBL
.Lskip_dbl:
	/* Check ws[i] (B digit, wNAF-8). */
	movsbq	(%r14,%rbx), %rax
	testq	%rax, %rax
	jz	.Lno_b
	movq	%rax, %rcx
	sarq	$63, %rcx		/* 0 if pos, -1 if neg */
	xorq	%rcx, %rax
	subq	%rcx, %rax		/* |d| */
	subq	$1, %rax
	shrq	$1, %rax		/* idx in 0..63 */
	leaq	(%rax,%rax,4), %rax	/* 5*idx */
	shlq	$5, %rax		/* 160*idx */
	leaq	(%r13,%rax), %rdi
	andl	$0xf, %ecx		/* neg_mask: 0 or 0xf */
	PT5_ADD_CACHED_CLEAN %rdi, %ecx, 1
.Lno_b:
	/* Check wh[i] (A digit, wNAF-5). */
	movsbq	(%r15,%rbx), %rax
	testq	%rax, %rax
	jz	.Lno_a
	movq	%rax, %rcx
	sarq	$63, %rcx
	xorq	%rcx, %rax
	subq	%rcx, %rax
	subq	$1, %rax
	shrq	$1, %rax		/* idx in 0..7 */
	leaq	(%rax,%rax,4), %rax	/* 5*idx */
	shlq	$5, %rax		/* 160*idx */
	leaq	OFF_AODDS(%rsp,%rax), %rdi
	andl	$0xf, %ecx
	PT5_ADD_CACHED_CLEAN %rdi, %ecx, 1
.Lno_a:
	decl	%ebx
	jns	.Lwnaf_loop

	/* Carry P so Z_dup < 2^52 before FE5X4_MUL_REGS in .Lverify_eq. */
	FE5X4_CARRY_04
	FE5X4_STORE OFF_CUR

.Lverify_eq:
	/*
	 * Zero-inversion projective check:
	 *   X == x_R * Z (mod p), Y == y_R * Z (mod p), Z != 0 (mod p).
	 */
	FE5X4_LOAD OFF_CUR
	/* Check Z != 0 first. */
	CANON_LANE_TO_BUF OFF_CUR, 2, (OFF_CANON+0)
	movq	(OFF_CANON+0)(%rsp), %rax
	orq	(OFF_CANON+8)(%rsp), %rax
	orq	(OFF_CANON+16)(%rsp), %rax
	orq	(OFF_CANON+24)(%rsp), %rax
	jz	.Lfail

	/* Z_dup = [Z, Z, Z, Z] in %ymm5..%ymm9 */
	FE5X4_LOAD OFF_CUR, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	vpermq	$0xaa, %ymm5, %ymm5
	vpermq	$0xaa, %ymm6, %ymm6
	vpermq	$0xaa, %ymm7, %ymm7
	vpermq	$0xaa, %ymm8, %ymm8
	vpermq	$0xaa, %ymm9, %ymm9
	FE5X4_LOAD OFF_R_REF		/* [x_R, y_R, 0, 0] */
	FE5X4_MUL_REGS			/* [x_R*Z, y_R*Z, 0, 0] */

	/* diff = P + 2p - RZ */
	FE5X4_LOAD OFF_CUR, %ymm5, %ymm6, %ymm7, %ymm8, %ymm9
	vpaddq	.Led_2p0(%rip){1to4}, %ymm5, %ymm5
	vpsubq	%ymm0, %ymm5, %ymm0
	vpaddq	.Led_2p1(%rip){1to4}, %ymm6, %ymm6
	vpsubq	%ymm1, %ymm6, %ymm1
	vpaddq	.Led_2p1(%rip){1to4}, %ymm7, %ymm7
	vpsubq	%ymm2, %ymm7, %ymm2
	vpaddq	.Led_2p1(%rip){1to4}, %ymm8, %ymm8
	vpsubq	%ymm3, %ymm8, %ymm3
	vpaddq	.Led_2p1(%rip){1to4}, %ymm9, %ymm9
	vpsubq	%ymm4, %ymm9, %ymm4
	FE5X4_CARRY_04
	FE5X4_STORE OFF_T

	CANON_LANE_TO_BUF OFF_T, 0, (OFF_CANON+0)
	CANON_LANE_TO_BUF OFF_T, 1, (OFF_CANON+32)
	movq	(OFF_CANON+0)(%rsp), %rax
	orq	(OFF_CANON+8)(%rsp), %rax
	orq	(OFF_CANON+16)(%rsp), %rax
	orq	(OFF_CANON+24)(%rsp), %rax
	orq	(OFF_CANON+32)(%rsp), %rax
	orq	(OFF_CANON+40)(%rsp), %rax
	orq	(OFF_CANON+48)(%rsp), %rax
	orq	(OFF_CANON+56)(%rsp), %rax
	jnz	.Lfail

	xorl	%eax, %eax
	jmp	.Lret

.Lfail:
	movl	$-1, %eax

.Lret:
	vzeroupper
	movq	%rbp, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
.size hw_ed25519_verify_ifma_core, .-hw_ed25519_verify_ifma_core

.section .rodata
.p2align 3
.Led_p0:
	.quad 0x0007ffffffffffed
.Led_p1:
	.quad 0x0007ffffffffffff
.Led_2p0:
	.quad 0x000fffffffffffda
.Led_2p0m1:
	.quad 0x000fffffffffffd9
.Led_2p1:
	.quad 0x000ffffffffffffe
.Led_2048p0:
	.quad 0x3fffffffffff6800
.Led_2048p1:
	.quad 0x3ffffffffffff800
.Led_one:
	.quad 1

.p2align 5
.Led_perm_pos:
	.quad 0, 1, 2, 0
	.quad 2, 3, 1, 3
.Led_perm_neg:
	.quad 0, 2, 1, 0
	.quad 1, 3, 2, 3

.p2align 5
.Led_k_d:
	.quad 0x00034dca135978a3, 0x00034dca135978a3, 0x00034dca135978a3, 0x00034dca135978a3
	.quad 0x0001a8283b156ebd, 0x0001a8283b156ebd, 0x0001a8283b156ebd, 0x0001a8283b156ebd
	.quad 0x0005e7a26001c029, 0x0005e7a26001c029, 0x0005e7a26001c029, 0x0005e7a26001c029
	.quad 0x000739c663a03cbb, 0x000739c663a03cbb, 0x000739c663a03cbb, 0x000739c663a03cbb
	.quad 0x00052036cee2b6ff, 0x00052036cee2b6ff, 0x00052036cee2b6ff, 0x00052036cee2b6ff
.Led_k_tocached:
	.quad 0x0000000000000001, 0x0000000000000001, 0x00069b9426b2f159, 0x0000000000000002
	.quad 0x0000000000000000, 0x0000000000000000, 0x00035050762add7a, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0003cf44c0038052, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0006738cc7407977, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0002406d9dc56dff, 0x0000000000000000
.Led_k_sm1:
	.quad 0x00061b274a0ea0b0, 0x00061b274a0ea0b0, 0x00061b274a0ea0b0, 0x00061b274a0ea0b0
	.quad 0x0000d5a5fc8f189d, 0x0000d5a5fc8f189d, 0x0000d5a5fc8f189d, 0x0000d5a5fc8f189d
	.quad 0x0007ef5e9cbd0c60, 0x0007ef5e9cbd0c60, 0x0007ef5e9cbd0c60, 0x0007ef5e9cbd0c60
	.quad 0x00078595a6804c9e, 0x00078595a6804c9e, 0x00078595a6804c9e, 0x00078595a6804c9e
	.quad 0x0002b8324804fc1d, 0x0002b8324804fc1d, 0x0002b8324804fc1d, 0x0002b8324804fc1d
.Led_k_one:
	.quad 0x0000000000000001, 0x0000000000000001, 0x0000000000000001, 0x0000000000000001
	.quad 0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000
	.quad 0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000

.p2align 5
.Led_b_odds:
	/* 1*B */
	.quad 0x00003905d740913e, 0x000493c6f58c3b85, 0x00011205877aaa68, 0x0000000000000002
	.quad 0x0000ba2817d673a2, 0x0000df7181c325f7, 0x000479955893d579, 0x0000000000000000
	.quad 0x00023e2827f4e67c, 0x0000f50b0b3e4cb7, 0x00050d66309b67a0, 0x0000000000000000
	.quad 0x000133d2e0c21a34, 0x0005329385a44c32, 0x0002d42d0dbee5ee, 0x0000000000000000
	.quad 0x00044fd2f9298f81, 0x00007cf9d3a33d4b, 0x0006f117b689f0c6, 0x0000000000000000
	/* 3*B */
	.quad 0x00011fe8a4fcd265, 0x0005b0a84cee9730, 0x0006933f0dd0d889, 0x0000000000000002
	.quad 0x0007bcb8374faacc, 0x00061d10c97155e4, 0x00044386bb4c4295, 0x0000000000000000
	.quad 0x00052f5af4ef4d4f, 0x0004059cc8096a10, 0x0003cb6d3162508c, 0x0000000000000000
	.quad 0x0005314098f98d10, 0x00047a608da8014f, 0x00026368b872a2c6, 0x0000000000000000
	.quad 0x0002ab91587555bd, 0x0007a164e1b9a80f, 0x0005a2826af12b9b, 0x0000000000000000
	/* 5*B */
	.quad 0x000182c3a447d6ba, 0x0002bc4408a5bb33, 0x0003dbf1812a8285, 0x0000000000000002
	.quad 0x00022964e536eff2, 0x000078ebdda05442, 0x0000fa17ba3f9797, 0x0000000000000000
	.quad 0x000192821f540053, 0x0002ffb112354123, 0x0006f69cb49c3820, 0x0000000000000000
	.quad 0x0002f9f19e788e5c, 0x000375ee8df5862d, 0x00034d5a0db3858d, 0x0000000000000000
	.quad 0x000154a7e73eb1b5, 0x0002945ccf146e20, 0x00043aabe696b3bb, 0x0000000000000000
	/* 7*B */
	.quad 0x00072c9aaa3221b1, 0x00025cd0944ea3bf, 0x00036dc801b8b3a2, 0x0000000000000002
	.quad 0x000267774474f74d, 0x00075673b81a4d63, 0x0000e0a7d4935e30, 0x0000000000000000
	.quad 0x000064b0e9b28085, 0x000150b925d1c0d4, 0x0001deb7cecc0d7d, 0x0000000000000000
	.quad 0x0003f04ef53b27c9, 0x00013f38d9294114, 0x000053a94e20dd2c, 0x0000000000000000
	.quad 0x0001d6edd5d2e531, 0x000461bea69283c9, 0x0007a9fbb1c6a0f9, 0x0000000000000000
	/* 9*B */
	.quad 0x0006217e039d8064, 0x0006678aa6a8632f, 0x0004e8bf9045af1b, 0x0000000000000002
	.quad 0x0006dea408337e6d, 0x0005ea3788d8b365, 0x000514e33a45e0d6, 0x0000000000000000
	.quad 0x00057ac112628206, 0x00021bd6d6994279, 0x0007533c5b8bfe0f, 0x0000000000000000
	.quad 0x000647cb65e30473, 0x0007ace75919e4e3, 0x000583557b7e14c9, 0x0000000000000000
	.quad 0x00049c05a51fadc9, 0x00034b9ed338add7, 0x00073c172021b008, 0x0000000000000000
	/* 11*B */
	.quad 0x00075b0249864348, 0x000700848a802ade, 0x00032cc5fd6089e9, 0x0000000000000002
	.quad 0x00052ee11070262b, 0x0001e04605c4e5f7, 0x000426505c949b05, 0x0000000000000000
	.quad 0x000237ae54fb5acd, 0x0005c0d01b9767fb, 0x00046a18880c7ad2, 0x0000000000000000
	.quad 0x0003bfd1d03aaab5, 0x0007d7889f42388b, 0x0004a4221888ccda, 0x0000000000000000
	.quad 0x00018ab598029d5c, 0x0004275aae2546d8, 0x0003dc65522b53df, 0x0000000000000000
	/* 13*B */
	.quad 0x0007013b327fbf93, 0x0000c222a2007f6d, 0x0000a119732ea378, 0x0000000000000002
	.quad 0x0001336eeded6a0d, 0x000356b79bdb77ee, 0x00063bf1ba8e2a6c, 0x0000000000000000
	.quad 0x0002b565a2bbf3af, 0x00041ee81efe12ce, 0x00069f94cc90df9a, 0x0000000000000000
	.quad 0x000253ce89591955, 0x000120a9bd07097d, 0x000431d1779bfc48, 0x0000000000000000
	.quad 0x0000267882d17602, 0x000234fd7eec346f, 0x000497ba6fdaa097, 0x0000000000000000
	/* 15*B */
	.quad 0x0003cd86468ccf0b, 0x0006cc0313cfeaa0, 0x0002762f9bd0b516, 0x0000000000000002
	.quad 0x00048553221ac081, 0x0001a313848da499, 0x0001c6e7fbddcbb3, 0x0000000000000000
	.quad 0x0006c9464b4e0a6e, 0x0007cb534219230a, 0x00075909c3ace2bd, 0x0000000000000000
	.quad 0x00075fba84180403, 0x00039596dedefd60, 0x00042101972d3ec9, 0x0000000000000000
	.quad 0x00043b5cd4218d05, 0x00061e22917f12de, 0x000511d61210ae4d, 0x0000000000000000
	/* 17*B */
	.quad 0x000386484420de87, 0x000676ef950e9d81, 0x000182b8a5c8c854, 0x0000000000000002
	.quad 0x0002d6b25db68102, 0x0001b81ae089f258, 0x00073fcbe5406d8e, 0x0000000000000000
	.quad 0x000650b4962873c0, 0x00063c4922951883, 0x0005de3430cff451, 0x0000000000000000
	.quad 0x0004081cfd271394, 0x0002f1d54d9b3237, 0x000554b967ac8c41, 0x0000000000000000
	.quad 0x00071a7fe6fe2482, 0x0006d325924ddb85, 0x0004746c4b6559ee, 0x0000000000000000
	/* 19*B */
	.quad 0x000546c864741147, 0x00077b3c6dc69a2b, 0x0000f1cf79f10e67, 0x0000000000000002
	.quad 0x0003a1df99092690, 0x0004edf13ec2fa6e, 0x00043ccb0a2b7ea2, 0x0000000000000000
	.quad 0x0001ca8cc9f4d6bb, 0x0004e85ad77beac8, 0x00005089dfff776a, 0x0000000000000000
	.quad 0x00036b7fc9cd3b03, 0x0007dba2b28e7bda, 0x0001dd84e1d38b88, 0x0000000000000000
	.quad 0x000219663497db5e, 0x0005c9a51de34fe9, 0x0004804503c60822, 0x0000000000000000
	/* 21*B */
	.quad 0x000021d23a36d175, 0x00049ed02ca37fc7, 0x0002f5d278451edf, 0x0000000000000002
	.quad 0x0004fd3373c6476d, 0x000474c2b5957884, 0x000730b133997342, 0x0000000000000000
	.quad 0x00020e291eeed02a, 0x0005b8388e816683, 0x0006965420eb6975, 0x0000000000000000
	.quad 0x00062f2ecf2e7210, 0x0004b6c454b76be4, 0x000308a3bfa516cf, 0x0000000000000000
	.quad 0x000771e098858de4, 0x000553398a516506, 0x0005a5ed1d68ff5a, 0x0000000000000000
	/* 23*B */
	.quad 0x0005e0c558527359, 0x0005122afe150e83, 0x000068145e134b83, 0x0000000000000002
	.quad 0x0003395b73afd75c, 0x0004afc966bb0232, 0x0001e4860982c3cc, 0x0000000000000000
	.quad 0x000072afa4e4b970, 0x0001c478833c8268, 0x000068fb5f13d799, 0x0000000000000000
	.quad 0x00062214329e0f6d, 0x00017839c3fc148f, 0x0007c9283744547e, 0x0000000000000000
	.quad 0x000019b60135fefd, 0x00044acb897d8bf9, 0x000150c49fde6ad2, 0x0000000000000000
	/* 25*B */
	.quad 0x0001863c9cdca868, 0x0003f29509471138, 0x0007704b47a0b976, 0x0000000000000002
	.quad 0x0003770e295a1709, 0x000729eeb4ca31cf, 0x0002ae82e91aab17, 0x0000000000000000
	.quad 0x0000d85a3720fd13, 0x00069c22b575bfbc, 0x00050bd6429806cd, 0x0000000000000000
	.quad 0x0005e0ff1f71ab06, 0x0004910857bce212, 0x00068055158fd8ea, 0x0000000000000000
	.quad 0x00078a6d7791e05f, 0x0006b2b5a075bb99, 0x000725c7ffc4ad55, 0x0000000000000000
	/* 27*B */
	.quad 0x00002bf71cd098c0, 0x00026715d1cf99b2, 0x0006c426c2ac5053, 0x0000000000000002
	.quad 0x00049dabcc6cd230, 0x0002205441a69c88, 0x0005a65ece4b095e, 0x0000000000000000
	.quad 0x00040a6533f905b2, 0x000448427dcd4b54, 0x0000c44086f26bb6, 0x0000000000000000
	.quad 0x000573efac2eb8a4, 0x0001d191e88abdc5, 0x0007429568197885, 0x0000000000000000
	.quad 0x0004cd54625f855f, 0x000794cc9277cb1f, 0x0007008357b6fcc8, 0x0000000000000000
	/* 29*B */
	.quad 0x00039fbb82584a34, 0x0000672738773f01, 0x0003771cc0577de5, 0x0000000000000002
	.quad 0x00047a568f257a03, 0x000752bf799f6171, 0x0003ca06bb8b9952, 0x0000000000000000
	.quad 0x00014d88091ead91, 0x0006b4a6dae33323, 0x00000b81c5d50390, 0x0000000000000000
	.quad 0x0002145b18b1ce24, 0x0007b54696ead1dc, 0x00043512340780ec, 0x0000000000000000
	.quad 0x00013a92a3669d6d, 0x00006ef7e9851ad0, 0x0003c296ddf8a2af, 0x0000000000000000
	/* 31*B */
	.quad 0x00034d2ebb1f2541, 0x000515f9d914a713, 0x0002ed2436bda3e8, 0x0000000000000002
	.quad 0x0000e815b723ff9d, 0x00073191ff2255d5, 0x00002afd00f291ea, 0x0000000000000000
	.quad 0x000286b416e25443, 0x00054f5cc2a4bdef, 0x0000be7381dea321, 0x0000000000000000
	.quad 0x0000bdfe38d1bee8, 0x0003dd57fc118bcf, 0x0003e952d4b2b193, 0x0000000000000000
	.quad 0x0000a892c7007477, 0x0007a99d393490c7, 0x000286762d28302f, 0x0000000000000000
	/* 33*B */
	.quad 0x00058e2bce2ef5bd, 0x000036093ce35b25, 0x000512a66d597c6a, 0x0000000000000002
	.quad 0x00068ce8f78c6f8a, 0x0003b64d7552e9cf, 0x0000609a70a57551, 0x0000000000000000
	.quad 0x0006ee26e39261b2, 0x00071ee0fe0b8460, 0x000026c08a3c464c, 0x0000000000000000
	.quad 0x00033d0aa50bcf9d, 0x00069d0660c969e5, 0x0004531fc8ee39e1, 0x0000000000000000
	.quad 0x0007686f2a3d6f17, 0x00032f1da046a9d9, 0x000561305f8a9ad2, 0x0000000000000000
	/* 35*B */
	.quad 0x0002cc28e7b0c0d5, 0x0004978dec92aed1, 0x0001f773003ad2aa, 0x0000000000000002
	.quad 0x00077b60eb8a6ce4, 0x000069adae7ca201, 0x000005642cc10f76, 0x0000000000000000
	.quad 0x0004042985c277a6, 0x00011ee923290f55, 0x00003b48f82cfca6, 0x0000000000000000
	.quad 0x000636657b46d3eb, 0x00069641898d916c, 0x0002403c10ee4329, 0x0000000000000000
	.quad 0x000030a1aef2c57c, 0x00000aaec53e35d4, 0x00020be9c1c24065, 0x0000000000000000
	/* 37*B */
	.quad 0x0000e44ae2025e60, 0x000387d8249673a6, 0x00023283a2f81037, 0x0000000000000002
	.quad 0x0005f97b9727041c, 0x0005bea8dc927c2a, 0x000477aff97e23d1, 0x0000000000000000
	.quad 0x0005683472c0ecec, 0x0005bd8ed5650ef0, 0x0000b8958dbcbb68, 0x0000000000000000
	.quad 0x000188882eb1ce7c, 0x0000ef0e3fcd40e1, 0x0000205b97e8add6, 0x0000000000000000
	.quad 0x00069764c545067e, 0x000750ab3361f0ac, 0x00054f96b3fb7075, 0x0000000000000000
	/* 39*B */
	.quad 0x0005afc616b11ecd, 0x0005f20429669279, 0x00032df737b8856b, 0x0000000000000002
	.quad 0x00039f4aec8f22ef, 0x00008fafae4941f5, 0x0000608342f14e06, 0x0000000000000000
	.quad 0x0003b39e1625d92e, 0x00015d83c4eb7688, 0x0003967889d74175, 0x0000000000000000
	.quad 0x0005f85bd4508873, 0x0001cf379eca4146, 0x0001211907fba550, 0x0000000000000000
	.quad 0x00078e6839fbe85d, 0x0003d7fe9c52bb75, 0x00070f268f350088, 0x0000000000000000
	/* 41*B */
	.quad 0x0004112070dcf355, 0x00064583b1805f47, 0x00071f4b8c78338a, 0x0000000000000002
	.quad 0x0007dcff9c22e464, 0x00022c1baf832cd0, 0x00062cfc16bc2b23, 0x0000000000000000
	.quad 0x00054ada60e03325, 0x000132c01bd4d717, 0x00017cf51280d9aa, 0x0000000000000000
	.quad 0x00025cd98eef769a, 0x0004ecf4c3a75b8f, 0x0003bbae5e20a95a, 0x0000000000000000
	.quad 0x000404e56c039b8c, 0x0007c0d345cfad88, 0x00020d754762aaec, 0x0000000000000000
	/* 43*B */
	.quad 0x0004feb135b9f543, 0x0007c36fc73bb758, 0x00004a9cdf51f95d, 0x0000000000000002
	.quad 0x00063bd192ad93ae, 0x0004a6c797734bd1, 0x0005d963fbd596b8, 0x0000000000000000
	.quad 0x00044e2ea612cdf7, 0x0000ef248ab3950e, 0x00022d9b68ace54a, 0x0000000000000000
	.quad 0x000670f4991583ab, 0x00063154c9a53ec8, 0x0004a98e8836c599, 0x0000000000000000
	.quad 0x00038b8ada8790b4, 0x0002b8f1e46f3cee, 0x000049aeb32ceba1, 0x0000000000000000
	/* 45*B */
	.quad 0x00067d3c63dcfe7e, 0x00007d0b75fc7931, 0x00025b0a52ecbd81, 0x0000000000000002
	.quad 0x000112f0adc81aee, 0x00016f4ce4ba754a, 0x0005dc0695fce4a9, 0x0000000000000000
	.quad 0x00053df04c827165, 0x0005ace4c03fbe49, 0x0003b928c575047d, 0x0000000000000000
	.quad 0x0002fe5b33b430f0, 0x00027e0ec12a159c, 0x00023bf3512686e5, 0x0000000000000000
	.quad 0x00051c665e0c8d62, 0x000795ee17530f67, 0x0006cd19bf49dc54, 0x0000000000000000
	/* 47*B */
	.quad 0x0007619052179ca3, 0x0006612165afc386, 0x00050be3d39357a1, 0x0000000000000002
	.quad 0x0000c16593f0afd0, 0x0001171aa36203ff, 0x0003ab33d294a7b6, 0x0000000000000000
	.quad 0x000265c4795c7428, 0x0002642ea820a8aa, 0x0004c479ba59edb3, 0x0000000000000000
	.quad 0x00031c40515d5442, 0x0001f3bb7b313f10, 0x0004c30d184d326f, 0x0000000000000000
	.quad 0x0007520f3db40b2e, 0x0005e01b3a7429e4, 0x00071092c9ccef3c, 0x0000000000000000
	/* 49*B */
	.quad 0x0000523f0364918c, 0x0003d8ac74051dcf, 0x00056e31f0f9218a, 0x0000000000000002
	.quad 0x000687f56d638a7b, 0x00010ab6f543d0ad, 0x0005635f88e102f8, 0x0000000000000000
	.quad 0x00020796928ad013, 0x0005d0f3ac0fda90, 0x0002cbc5d969a5b8, 0x0000000000000000
	.quad 0x0005d38405a54f33, 0x0005ef1d2573e5e4, 0x000533fbc98b347a, 0x0000000000000000
	.quad 0x0000ea15b03d0257, 0x0004173a5bb7137a, 0x0005fc565614a4e3, 0x0000000000000000
	/* 51*B */
	.quad 0x0006570dc46d7ae5, 0x0002e1e67790988e, 0x0001827406651770, 0x0000000000000002
	.quad 0x00018a9f1b91e26d, 0x0001e38b9ae44912, 0x0004d144f286c265, 0x0000000000000000
	.quad 0x000436b6183f42ab, 0x000648fbb4075654, 0x00017488f0ee9281, 0x0000000000000000
	.quad 0x000550acaa4f8198, 0x00028df1d840cd72, 0x00019e6cdb5c760c, 0x0000000000000000
	.quad 0x00062711c414c454, 0x0003214c7409d466, 0x0005bea94073ecb8, 0x0000000000000000
	/* 53*B */
	.quad 0x0005bf0912c89be4, 0x0000ce63f343d2f8, 0x00063b34c3318301, 0x0000000000000002
	.quad 0x00062fadcaf38c83, 0x0001e0a87d1e368e, 0x0000e0e62d04d0b1, 0x0000000000000000
	.quad 0x00025ec196b3ce2c, 0x000045edbc019eea, 0x000676a233726701, 0x0000000000000000
	.quad 0x00077655ff4f017b, 0x0006979aed28d0d1, 0x00029e9a042d9769, 0x0000000000000000
	.quad 0x0003aacd5c148f61, 0x0004ad0785944f1b, 0x0003aff0cb1d9028, 0x0000000000000000
	/* 55*B */
	.quad 0x0005c7eb3a20405e, 0x0006430bf4c53505, 0x0000d89ed603f5e4, 0x0000000000000002
	.quad 0x0005fdb5aad930f8, 0x000264c3e4507244, 0x00051e1604018af8, 0x0000000000000000
	.quad 0x0004a757e63b8c47, 0x00074c9f19a39270, 0x0000b8eedc4a2218, 0x0000000000000000
	.quad 0x00028e9492972456, 0x00073f84f799bc47, 0x00051ba98b9384d0, 0x0000000000000000
	.quad 0x000110e7e86f4cd2, 0x0002ccf9f732bd99, 0x00005c557e0b9693, 0x0000000000000000
	/* 57*B */
	.quad 0x0001ce311fc97e6f, 0x0006bbb089c20eb0, 0x00016336fed69abf, 0x0000000000000002
	.quad 0x0006023f3fb5db1f, 0x0006df41fb0b9eee, 0x0004f066b929f9ec, 0x0000000000000000
	.quad 0x0007b49775e8fc98, 0x00051087ed87e16f, 0x0004e9ff9e6c5b93, 0x0000000000000000
	.quad 0x0003ad70adbf5045, 0x000102db5c9fa731, 0x00018c89bc4bb2ba, 0x0000000000000000
	.quad 0x0006e154c178fe98, 0x000289fef0841861, 0x0006afbf642a95ca, 0x0000000000000000
	/* 59*B */
	.quad 0x0000de0c62f5d2c1, 0x00055070f913a8cc, 0x00047f9308b8190f, 0x0000000000000002
	.quad 0x00049601cf734fb5, 0x000765619eac2bbc, 0x000414235c621f82, 0x0000000000000000
	.quad 0x0006b5c38263f0f6, 0x0003ab5225f47459, 0x00031f5ff41a5a76, 0x0000000000000000
	.quad 0x0004623ef5b56d06, 0x00076ced14ab5b48, 0x0006736773aab96d, 0x0000000000000000
	.quad 0x0000db4b851b9503, 0x00012c093cedb801, 0x00033aa8799c6635, 0x0000000000000000
	/* 61*B */
	.quad 0x0007f51ebd085cf2, 0x0000f588fc156cb1, 0x0004d5107f18c781, 0x0000000000000002
	.quad 0x00012cfa67e3f5e1, 0x000363414da4f069, 0x00064a4fd3a51a5e, 0x0000000000000000
	.quad 0x0001800cf1e3d46a, 0x0007296ad9b68aea, 0x0004f4cd0448bb37, 0x0000000000000000
	.quad 0x00054337615ff0a8, 0x0004d3711316ae43, 0x000671d38543151e, 0x0000000000000000
	.quad 0x000233c6f29e8e21, 0x000212cd0c1c8d58, 0x0001db7778911914, 0x0000000000000000
	/* 63*B */
	.quad 0x000352397c6bc26f, 0x00014769dd701ab6, 0x000017ed0920b962, 0x0000000000000002
	.quad 0x00018a7aa0227bbe, 0x00028339f1b4b667, 0x000187e33b53b6fd, 0x0000000000000000
	.quad 0x0005e68cc1ea5f8b, 0x0004ab214b8ae37b, 0x00055829907a1463, 0x0000000000000000
	.quad 0x0006fe3e3a7a1d5f, 0x00025f0aefa0b0fe, 0x000641f248e0a792, 0x0000000000000000
	.quad 0x00031ad97ad26e2a, 0x0007ae2ca8a017d2, 0x0001ed1fc53a6622, 0x0000000000000000
	/* 65*B */
	.quad 0x0001e98e4d89f26e, 0x000642a61c092d2d, 0x0003395b90a91537, 0x0000000000000002
	.quad 0x000510ae16fcfe97, 0x00031937e711d17f, 0x0006f9e6fcbe5943, 0x0000000000000000
	.quad 0x0002171172ce0b7c, 0x0004dc4bedcd4122, 0x00023a2feae6ea0f, 0x0000000000000000
	.quad 0x00055191edbf3682, 0x0002569f0c8b3ddf, 0x0004718c95011f06, 0x0000000000000000
	.quad 0x0005b12b36f28bc0, 0x000503d664a57aa2, 0x00036906685e9a1f, 0x0000000000000000
	/* 67*B */
	.quad 0x00010dd8b8699e48, 0x0004be3c4fd8781d, 0x0005984dcb3c75db, 0x0000000000000002
	.quad 0x0007463aeb8f8d63, 0x000242716afc8a89, 0x0004eafecacff977, 0x0000000000000000
	.quad 0x000760856e91c033, 0x00016cf4e4bf3c77, 0x00016606587ed97b, 0x0000000000000000
	.quad 0x0000cf2b008ee055, 0x0001d2f593f7325f, 0x0007b2d89c5ac45b, 0x0000000000000000
	.quad 0x0005b1112708474b, 0x000355dccf04805c, 0x000584587b225ae4, 0x0000000000000000
	/* 69*B */
	.quad 0x0003a363f12f57a6, 0x0005c10f66a67ed6, 0x0006a67d1e5a864d, 0x0000000000000002
	.quad 0x00036677857dc672, 0x0005997232f8890a, 0x00061bc54210c7e0, 0x0000000000000000
	.quad 0x0006016edd50d745, 0x0002c8862e13ad85, 0x0005a0ab3f96bab6, 0x0000000000000000
	.quad 0x000777eda40c0454, 0x00062a45a7ffe9c0, 0x0002ed35b0884775, 0x0000000000000000
	.quad 0x0003d8918fb87d11, 0x00005e27ba4b982a, 0x0007f8f3424d64a5, 0x0000000000000000
	/* 71*B */
	.quad 0x0006293624794ed1, 0x00024807b24886af, 0x00044f52761a3023, 0x0000000000000002
	.quad 0x0000ed1e1ed161da, 0x0003d8885fbc4f63, 0x000104d2decd135f, 0x0000000000000000
	.quad 0x00008ef30fb86fc3, 0x000115953e5523b4, 0x000791656699386a, 0x0000000000000000
	.quad 0x000362557eff0b67, 0x000132d7a918d23d, 0x00011871237a067e, 0x0000000000000000
	.quad 0x0000caa7059c3235, 0x0007e755cba0310f, 0x0004536c2aee70b3, 0x0000000000000000
	/* 73*B */
	.quad 0x0001a302599db7fa, 0x0003eff321ccb9c3, 0x0005e1f109bfa8d5, 0x0000000000000002
	.quad 0x0006fe05f844dc03, 0x00068ca42af7119c, 0x00073c44389e11c1, 0x0000000000000000
	.quad 0x0001c40635bad39c, 0x00058c5a2e68e2fd, 0x00025e21637093ab, 0x0000000000000000
	.quad 0x000238ff0dfc297f, 0x0003d9ee302ff687, 0x0005bd7d979ccd1b, 0x0000000000000000
	.quad 0x0007bbdf8041ba47, 0x0006a15d0f5ca449, 0x00055c206d4035cd, 0x0000000000000000
	/* 75*B */
	.quad 0x00038159b8443d37, 0x0007faad90de7625, 0x0004a994d633ebc7, 0x0000000000000002
	.quad 0x00055ad9ec9f2e2a, 0x0003c286391c6144, 0x0005cf46f4f7de07, 0x0000000000000000
	.quad 0x00047a7bf00acf6d, 0x000529672e089f46, 0x00033450af844449, 0x0000000000000000
	.quad 0x00075c2cce0a6006, 0x00061287ccedae10, 0x00021429fa184f70, 0x0000000000000000
	.quad 0x000278fc8bcd74e9, 0x0005cd6b3922ee71, 0x000468615291ab88, 0x0000000000000000
	/* 77*B */
	.quad 0x0001099c54a5efd2, 0x00003851d54ceb6f, 0x0002536e7bd0d4de, 0x0000000000000002
	.quad 0x00041e0af3f2ee34, 0x000559bfad6ce588, 0x00056cb47e3c535f, 0x0000000000000000
	.quad 0x000753ef3fd7141a, 0x000389e4afb488a7, 0x00072130d43d8496, 0x0000000000000000
	.quad 0x0006e9ee0c59c789, 0x000242fa5690a98c, 0x0007cc447ad13e59, 0x0000000000000000
	.quad 0x000636db66a5894e, 0x0005523e2f353889, 0x0005288cf65559b0, 0x0000000000000000
	/* 79*B */
	.quad 0x0005c8c50a97289b, 0x0002b629f0d9881c, 0x0005bda5e538767f, 0x0000000000000002
	.quad 0x00075d502547f652, 0x00027caae1ce21f2, 0x0000fa612c198d48, 0x0000000000000000
	.quad 0x0005da24a563faae, 0x00012eebeff2c7ec, 0x000354cd4580a64c, 0x0000000000000000
	.quad 0x00030a36eb796307, 0x0000e92ff727c4a4, 0x0004aa9e49cfb4ea, 0x0000000000000000
	.quad 0x00063f01b555a964, 0x00012c70c85f4524, 0x000437165416ab62, 0x0000000000000000
	/* 81*B */
	.quad 0x00000a2836e64b9a, 0x0005b1fbddfdad86, 0x0005018588e2dfa7, 0x0000000000000002
	.quad 0x00021e92a74e2c26, 0x00075c96cef1bc3a, 0x00003fa0ebdd53fe, 0x0000000000000000
	.quad 0x0007cd91d540da93, 0x000603747eb606fe, 0x000271d3959ce7d0, 0x0000000000000000
	.quad 0x00011e423291a7a3, 0x0000dbb5bc0c8ccc, 0x0004a735072f4bec, 0x0000000000000000
	.quad 0x0003ea46dc72c2dd, 0x00046fe985f1b972, 0x000088b0ca7df432, 0x0000000000000000
	/* 83*B */
	.quad 0x000445337c54aa9d, 0x00070e54fefe6cc0, 0x00073a96d7c70596, 0x0000000000000002
	.quad 0x0007cfc86df9a4c8, 0x0002751ca3b2820c, 0x0007615f603e6f13, 0x0000000000000000
	.quad 0x0004466d61db423a, 0x0004d68f7c3aee75, 0x000087035eabe3f9, 0x0000000000000000
	.quad 0x0001bcf6c7d0eb4a, 0x000449fd4f8711fa, 0x000556b20b23346a, 0x0000000000000000
	.quad 0x0007d5b0546110e1, 0x0003c755700af5ee, 0x0001ae5c564b3a77, 0x0000000000000000
	/* 85*B */
	.quad 0x0000e6863e708d5b, 0x0001ad4c0302594b, 0x00021d3be2a1592b, 0x0000000000000002
	.quad 0x00009914b654bfb1, 0x00028f8d4b709b41, 0x00054c571883eb7b, 0x0000000000000000
	.quad 0x0001d176412796b7, 0x0002178a904fef9b, 0x000109312caf6eaa, 0x0000000000000000
	.quad 0x0003c307983e740f, 0x000331a28073e004, 0x0005932abca49e6e, 0x0000000000000000
	.quad 0x0005d9cf1e818af1, 0x000201a641198d92, 0x0003aa0a0c361fe0, 0x0000000000000000
	/* 87*B */
	.quad 0x00046e21e149ef2e, 0x00045fe508dff693, 0x0000ae32ac67b877, 0x0000000000000002
	.quad 0x00004a00ce2d20cf, 0x00056cc1f071b283, 0x0001ea8fd8412729, 0x0000000000000000
	.quad 0x0001e2ccc2338304, 0x0001de95131f404a, 0x0003a126b5e8888a, 0x0000000000000000
	.quad 0x000094d8553aae4f, 0x0001a0239374eeae, 0x0003a5b0ba127bd8, 0x0000000000000000
	.quad 0x0006ee309f230d1a, 0x0003e6190f708b20, 0x00064cde98364f1d, 0x0000000000000000
	/* 89*B */
	.quad 0x0007d6e4071f6450, 0x0006b982b66c4ffa, 0x00060fe08e9dc54b, 0x0000000000000002
	.quad 0x0001f7c3ea3ee4e1, 0x000218c3e0b9085f, 0x0006b2f1c309a0b7, 0x0000000000000000
	.quad 0x0000a53ecdf4e3da, 0x000654ec3ee2d06c, 0x0003293b11cbbbbc, 0x0000000000000000
	.quad 0x000418c2797ed200, 0x00000396913cabc3, 0x0001f4578658a7ed, 0x0000000000000000
	.quad 0x0002c41a80e5b453, 0x00019767cc144203, 0x000393bc7b77c81c, 0x0000000000000000
	/* 91*B */
	.quad 0x00038645b73f4755, 0x000367a868cd8c15, 0x0004c5da306059bd, 0x0000000000000002
	.quad 0x0001b10773615d37, 0x00074719add93627, 0x0004acefccbf4853, 0x0000000000000000
	.quad 0x00070305ea7d72d4, 0x0004174ad15a144f, 0x0006b25a6c99b7af, 0x0000000000000000
	.quad 0x000731fbdc8a9de2, 0x00034b3df65cfb24, 0x0006461833026867, 0x0000000000000000
	.quad 0x0007c0cebbd0ca4e, 0x0006ebb5599ac3d3, 0x0007cead1176a994, 0x0000000000000000
	/* 93*B */
	.quad 0x00064cdb68564783, 0x00031e08c64de622, 0x00071bc104113fcc, 0x0000000000000002
	.quad 0x00003acd825866df, 0x0007af71922a0c43, 0x0001f1194e6b0a52, 0x0000000000000000
	.quad 0x0004bb8f4c4cca1d, 0x0006c048211cacec, 0x00017e905170f1f4, 0x0000000000000000
	.quad 0x0002a8bfe5c9f091, 0x00056e6e9b5b0e13, 0x0000b1c793ce3aeb, 0x0000000000000000
	.quad 0x00032e73d7c414d7, 0x0007b816374fe4d0, 0x0006f56ae3ce96f0, 0x0000000000000000
	/* 95*B */
	.quad 0x000096ed8c1e9273, 0x0002a3e186f6b4b9, 0x0001f73e611f6329, 0x0000000000000002
	.quad 0x000068c2dacbaba7, 0x00041e64af26a8ef, 0x0000d51039c82d81, 0x0000000000000000
	.quad 0x0003cbdc9b7e4dad, 0x000134dafe05997e, 0x0001b8b0d7c0cec5, 0x0000000000000000
	.quad 0x00068bcdc69bd16a, 0x000074a2b9edc733, 0x000466a870023ad2, 0x0000000000000000
	.quad 0x0006ff27a9feafb3, 0x0002bcbc96fc92ab, 0x00072b5a5b6de284, 0x0000000000000000
	/* 97*B */
	.quad 0x00069774ed68e720, 0x00012c4628a337c3, 0x00048a7b7f55128e, 0x0000000000000002
	.quad 0x0003297de2957e26, 0x00046c67f460e78e, 0x0006bab0c5b2e4a6, 0x0000000000000000
	.quad 0x0006450077e37426, 0x000490e5de68725e, 0x0003822130dd2f2d, 0x0000000000000000
	.quad 0x0000b3fe28b59cae, 0x00068435d2018c42, 0x0000a159b9f678b4, 0x0000000000000000
	.quad 0x00061aa1160d97b7, 0x0003485a7aa6fde7, 0x0002c6ce0503ee8d, 0x0000000000000000
	/* 99*B */
	.quad 0x0002dfb19c632889, 0x000717e676469b1a, 0x0002301df2db5c75, 0x0000000000000002
	.quad 0x00038525489e51b0, 0x00043c043c63d129, 0x00021501a33bc5e3, 0x0000000000000000
	.quad 0x0003da48697a5b33, 0x00044a290cd033b3, 0x000276b53f750382, 0x0000000000000000
	.quad 0x0003d4f27772b64d, 0x0001d3877054dc01, 0x0006fabc7001775c, 0x0000000000000000
	.quad 0x0000e77ad1d92649, 0x0000f8c2b5378339, 0x0004cc1e54c7258d, 0x0000000000000000
	/* 101*B */
	.quad 0x0004c0667543638e, 0x0003e1d86b3ae19c, 0x00008017f77d3efd, 0x0000000000000002
	.quad 0x00070c89c91f7e7f, 0x00028f3017a71713, 0x0003c70d3e486dcb, 0x0000000000000000
	.quad 0x0002a6ed9bd0987d, 0x0000d04fe40c7a9e, 0x000409977a7b4776, 0x0000000000000000
	.quad 0x0001727ae4d753a0, 0x00073bc322e1cfff, 0x0001525ed4e71ba7, 0x0000000000000000
	.quad 0x00062ef3fdce7514, 0x0007294f2237a32d, 0x0001928c87d15666, 0x0000000000000000
	/* 103*B */
	.quad 0x0004955ab57e2130, 0x000047d566087229, 0x0006cb9ba2be7da7, 0x0000000000000002
	.quad 0x0007b2c89ebea361, 0x000156b2eb18c947, 0x0003019c0fbab07a, 0x0000000000000000
	.quad 0x0002f4b265bfadfe, 0x000738a46cb6a68b, 0x000742ff1219ac76, 0x0000000000000000
	.quad 0x00031821023a7684, 0x00054a2baad4303a, 0x000387575fd24bc9, 0x0000000000000000
	.quad 0x00077db41774458f, 0x0004ae0ec1d4499f, 0x00017f1b3461da31, 0x0000000000000000
	/* 105*B */
	.quad 0x0004199b3403ce52, 0x00016b3d036c2886, 0x00038112702675c4, 0x0000000000000002
	.quad 0x00034f6ce21cb1c9, 0x0001dc7c9cf34134, 0x0005688d28e9c0ad, 0x0000000000000000
	.quad 0x0005da9cd4b28d84, 0x000105ec02eb1d75, 0x000712b1ffbf44e7, 0x0000000000000000
	.quad 0x00031368bb16bda2, 0x000126d5e3ac73ca, 0x0001c8229cd3ad7b, 0x0000000000000000
	.quad 0x0003d9b99a13ada9, 0x00078a82c43f443d, 0x0000b49208bd81bb, 0x0000000000000000
	/* 107*B */
	.quad 0x0002dcb32d287241, 0x000550fb0a0d0782, 0x0005a52e9dca709f, 0x0000000000000002
	.quad 0x0006b892b09826b7, 0x00062dd31ddac07f, 0x000378e7ff97b2fe, 0x0000000000000000
	.quad 0x0005a36039ecf45d, 0x0004026023ab23b5, 0x0004b8fe54948b42, 0x0000000000000000
	.quad 0x000290c3d6097e79, 0x00022460b1c9cc37, 0x00075a0fadd77b78, 0x0000000000000000
	.quad 0x000157ee7b2e1f28, 0x0003e40a64da2d51, 0x0005a277115c55fb, 0x0000000000000000
	/* 109*B */
	.quad 0x00023015328300cc, 0x0000d921e5854c55, 0x00051c12ec4132ed, 0x0000000000000002
	.quad 0x0007fab0f4f85562, 0x00070dfbc6364f68, 0x00031b2456b7b877, 0x0000000000000000
	.quad 0x0001b6e3c321fb1d, 0x000048b9b89cf1ec, 0x0005c21e5387d181, 0x0000000000000000
	.quad 0x000777279c16beac, 0x0006b9f1b1b72827, 0x000313c37a49ca2f, 0x0000000000000000
	.quad 0x0004689b02ab17df, 0x0000f4e191892dd3, 0x0003b2432ebc9edd, 0x0000000000000000
	/* 111*B */
	.quad 0x0006ccc2b78c2e59, 0x0000899781c7d8ef, 0x00030c8165159986, 0x0000000000000002
	.quad 0x000706382f92b777, 0x00010de7318502e0, 0x00022ef8a1e89a45, 0x0000000000000000
	.quad 0x00070258f43764dc, 0x0000db18be90ad68, 0x0003e81112e25ce4, 0x0000000000000000
	.quad 0x0005dcc6ff9a04f6, 0x000060da1115b11c, 0x00024358acb40b6a, 0x0000000000000000
	.quad 0x0006c55c1f2ab2db, 0x000361fd1330328d, 0x0003cd845a927b2c, 0x0000000000000000
	/* 113*B */
	.quad 0x000715addf6fd3b0, 0x000506d72c1951df, 0x00030728c55d3ecd, 0x0000000000000002
	.quad 0x0007cf1aebd6e3a2, 0x0004bd1f05fea25e, 0x000188cd2a66f481, 0x0000000000000000
	.quad 0x0000391b7101c8a9, 0x00006e39d7efa8cd, 0x000151333b5b850d, 0x0000000000000000
	.quad 0x00056887ab35ab69, 0x000156aab5585124, 0x00018dffa3616ab9, 0x0000000000000000
	.quad 0x00036121e8a0da91, 0x00045f998ac7247f, 0x00023b086cf066d5, 0x0000000000000000
	/* 115*B */
	.quad 0x00035118ea05195e, 0x00066080b4bdd58f, 0x0005416ee772f53b, 0x0000000000000002
	.quad 0x000046f82d20b86d, 0x000130c6974631ac, 0x0000b9739d12a1e8, 0x0000000000000000
	.quad 0x00034a3ccac75145, 0x0004b2f0e6f5f290, 0x0002581c43263fe3, 0x0000000000000000
	.quad 0x00053a7519c28496, 0x00030aa27f229a80, 0x00002857fe94e1ab, 0x0000000000000000
	.quad 0x00001ebb5388c6e8, 0x00016c5fa19014f1, 0x0004864ef1818473, 0x0000000000000000
	/* 117*B */
	.quad 0x0007c33297639ab3, 0x0005a83a0bd0b830, 0x00067a2f581c7dce, 0x0000000000000002
	.quad 0x0005640d1a71df02, 0x00037723868519a1, 0x00040905352db2c3, 0x0000000000000000
	.quad 0x000588f03cd11f1e, 0x000054fbd2193bae, 0x00062690f0ea7a25, 0x0000000000000000
	.quad 0x0007b62e6025c41d, 0x00012873379f4d82, 0x0003aa486ca53ddc, 0x0000000000000000
	.quad 0x0002a7adc0c34dba, 0x00026c03aed7f6bc, 0x00078b5169959e1d, 0x0000000000000000
	/* 119*B */
	.quad 0x00018254df5d180d, 0x0004c85a5769cc40, 0x0000aefe8f26908a, 0x0000000000000002
	.quad 0x0000ff9d3a8ca21f, 0x00074ae9ba657f2b, 0x0003bf6aa75a6f3d, 0x0000000000000000
	.quad 0x000239c47dd41854, 0x00061aa0db9bfa54, 0x0002133be85aeecc, 0x0000000000000000
	.quad 0x00038493ab951aa4, 0x0000da0ee5c50b2a, 0x000524ddc5bc9b75, 0x0000000000000000
	.quad 0x00002314bc90371e, 0x000457ec0224bcd2, 0x00079572c534fcf0, 0x0000000000000000
	/* 121*B */
	.quad 0x0005b23ca35b2d6f, 0x00034300e0749597, 0x000140b7fdd75dc4, 0x0000000000000002
	.quad 0x0007572598372473, 0x0004720c80988687, 0x00030b5f02d37e92, 0x0000000000000000
	.quad 0x00065ba812ec2836, 0x00022326917cdc98, 0x0002d212168ecc0e, 0x0000000000000000
	.quad 0x00079f82199bc406, 0x00050e0a49fb55cb, 0x00005515ac7118f6, 0x0000000000000000
	.quad 0x00070ddf8d98b60e, 0x0007890c0b6e7f19, 0x00045769691e89a7, 0x0000000000000000
	/* 123*B */
	.quad 0x0003e305345b2ddb, 0x00063ddc5ba643ad, 0x00021694608f59d8, 0x0000000000000002
	.quad 0x0006bd805d736a9c, 0x00033d37236d6721, 0x0003f7c7a18f9f87, 0x0000000000000000
	.quad 0x00055785f51ea730, 0x00019e76422173fb, 0x00013851c22537b8, 0x0000000000000000
	.quad 0x0006c10111aef7ee, 0x00063c45d73a082b, 0x000353c8285b3715, 0x0000000000000000
	.quad 0x00010b74232f01c1, 0x0002ec0f706b05c7, 0x0005d6fa9d25a3f4, 0x0000000000000000
	/* 125*B */
	.quad 0x00074185e46e6cbb, 0x00045afeb2a3a6dd, 0x000529dade891efa, 0x0000000000000002
	.quad 0x000025e447ca48db, 0x0000f3be01ccb585, 0x0005a245dcfb1925, 0x0000000000000000
	.quad 0x0005f49918a9a730, 0x00027e72b699b3b4, 0x00053854443ce9cf, 0x0000000000000000
	.quad 0x0004bd3cbffafbfa, 0x00038e032665fb0c, 0x000499791aacc114, 0x0000000000000000
	.quad 0x000645e704f775f6, 0x000574fa41887c9e, 0x0007420e574dcaab, 0x0000000000000000
	/* 127*B */
	.quad 0x0006a138a034513c, 0x00066e3f94234b1c, 0x0006491c21d364c9, 0x0000000000000002
	.quad 0x0005e8df3a73beec, 0x0004d36843821f07, 0x00058ca44944b47a, 0x0000000000000000
	.quad 0x00051b92983f9880, 0x000711529721ed87, 0x00001c725d1768ee, 0x0000000000000000
	.quad 0x0001e994571c80c6, 0x00003aa2a599d849, 0x0001e7ab7a88ece0, 0x0000000000000000
	.quad 0x00044ef4632b581b, 0x0002ba60fa9c3cdc, 0x0007054899c44b5f, 0x0000000000000000

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif

