/*
 * src/common/asm/aes256_gcm_vaes_x64.S - constant-time 14-round AES-256-GCM kernels
 * (SysV x86-64 ABI):
 *   1. VAES-512 + VPCLMULQDQ register-stitched 256B pipeline:
 *        hw_gcm256_vaes512_seal_asm
 *        hw_gcm256_vaes512_open_asm
 *        hw_gcm256_vaes512_seal_pieces_asm
 *      Requires AVX-512F + AVX-512VL + AVX-512BW + VAES + VPCLMULQDQ (OS ZMM state).
 *   2. Pure 128-bit SSE4.1 + SSSE3 + AES-NI + PCLMULQDQ fallback (no AVX required):
 *        hw_aes256_encrypt_aesni_asm
 *        hw_gcm256_aesni_init_asm
 *        hw_gcm256_aesni_seal_asm
 *        hw_gcm256_aesni_open_asm
 *        hw_gcm256_aesni_seal_pieces_asm
 *
 * Precomputed fields in hw_aes256gcm (asserted in src/common/aead_aes256.c):
 *   0(%rdi)     aes.rk[60]     (240 B)
 *   240(%rdi)   htable[0..35]  (288 B, H^1..H^16 at offset 272)
 *   528(%rdi)   rk_sw[15*16]   (240 B, 15x 16B byte-swapped round keys)
 *   768(%rdi)   hp_rev[32]     (256 B, [H^16..H^13], [H^12..H^9], [H^8..H^5], [H^4..H^1])
 *   1024(%rdi)  hx_rev[32]     (256 B, hp_rev ^ swap64(hp_rev) for Karatsuba VPCLMULQDQ)
 *   sizeof(hw_aead_piece) == 24 (at@0, len@8, src@16)
 */
#if defined(__x86_64__) && defined(__ELF__)

.set OFF256_H1,		272
.set OFF256_RK_SW,	528
.set OFF256_HP_REV,	768
.set OFF256_HX_REV,	1024

.set STK_J0,		0	/* 16B: nonce[0..11] || 0 */
.set STK_LENS,		16	/* 16B: [total_len*8, aad_len*8] */
.set STK_TMP,		32	/* 16B: partial block / keystream scratch */
.set STK_OLD_RSP,	48
.set STK_ORIG_OUT,	56
.set STK_ORIG_IN,	64
.set STK_ORIG_LEN,	72
.set STK_AAD,		80
.set STK_AAD_LEN,	88
.set STK_NPIECES,	96
.set STK_TAIL_OUT,	104
.set STK_TAIL_REM,	112
.set STK_PIECES_CUR,	120
.set STK_NPIECES_CUR,	128
.set STK_SP_TAIL_LEN,	136	/* 8B: trailing bytes at STK_SP_TAIL_OUT (0 for normal seal) */
.set STK_SP_TAIL_OUT,	144	/* 8B: pointer to trailing bytes after aligned body */
.set STK_SP_TAIL_COPY,	152	/* 8B: bytes saved in STK_SP_TAIL_BLK (0..15) */
.set STK_SP_TAIL_BLK,	160	/* 16B: saved piece tail bytes when (at + plen) % 16 != 0 */
.set STK_SP_TAIL_CTR,	176	/* 4B: block counter for trailing bytes */
.set STK_Y,		192	/* 64B-aligned: running GHASH accumulator (low 16B active, high 48B zero) */
.set STK_GATHER,	256	/* 512B scratch for boundary-spanning scatter-gather chunks */
.set STK_HP32,		768	/* 256B: [H^32..H^29], [H^28..H^25], [H^24..H^21], [H^20..H^17] */
.set STK_HX32,		1024	/* 256B: STK_HP32 ^ swap64(STK_HP32) for Karatsuba */
.set STK_CT,		1280	/* 512B: unused alias */
.set STK_HP_S,		1280	/* 1024B: [H^64..H^1] shifted left by 1 mod R */
.set STK_HX_S,		2304	/* 1024B: STK_HP_S ^ swap64(STK_HP_S) for Karatsuba */
.set STK_SIZE,		3392	/* extra room so andq $-64, %rsp stays below saved regs */

.macro GCM256_ENTER
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	subq		$STK_SIZE, %rsp
	andq		$-64, %rsp
	movq		%rax, STK_OLD_RSP(%rsp)
	movq		%rsp, %rbp
.endm

.macro GCM256_LEAVE_AVX
	vzeroupper
	movq		STK_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.endm

.macro GCM256_LEAVE_SSE
	movq		STK_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.endm

/* ============================================================================
 * Part 1: VAES-512 + VPCLMULQDQ 14-round AES-256-GCM
 * ============================================================================ */

.macro LOAD_KEYS256_AND_J0
	vbroadcasti32x4	OFF256_RK_SW+0(%rdi),   %zmm0
	vbroadcasti32x4	OFF256_RK_SW+16(%rdi),  %zmm1
	vbroadcasti32x4	OFF256_RK_SW+32(%rdi),  %zmm2
	vbroadcasti32x4	OFF256_RK_SW+48(%rdi),  %zmm3
	vbroadcasti32x4	OFF256_RK_SW+64(%rdi),  %zmm4
	vbroadcasti32x4	OFF256_RK_SW+80(%rdi),  %zmm5
	vbroadcasti32x4	OFF256_RK_SW+96(%rdi),  %zmm6
	vbroadcasti32x4	OFF256_RK_SW+112(%rdi), %zmm7
	vbroadcasti32x4	OFF256_RK_SW+128(%rdi), %zmm8
	vbroadcasti32x4	OFF256_RK_SW+144(%rdi), %zmm9
	vbroadcasti32x4	OFF256_RK_SW+160(%rdi), %zmm10
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	movq		0(%rsi), %r10
	movl		8(%rsi), %r11d
	movq		%r10, STK_J0+0(%rbp)
	movl		%r11d, STK_J0+8(%rbp)
	movl		$0, STK_J0+12(%rbp)
	vpxord		%xmm15, %xmm15, %xmm15
.endm

.macro LOAD_CTR256 n_reg
	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, \n_reg, %xmm30, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm256_idx0123(%rip), %zmm16, %zmm16
.endm

.macro CLMUL256_FINISH_K
	vextracti64x4	$1, %zmm21, %ymm30
	vpxord		%ymm21, %ymm30, %ymm21
	vextracti32x4	$1, %ymm21, %xmm30
	vpxord		%xmm21, %xmm30, %xmm21

	vextracti64x4	$1, %zmm23, %ymm30
	vpxord		%ymm23, %ymm30, %ymm23
	vextracti32x4	$1, %ymm23, %xmm30
	vpxord		%xmm23, %xmm30, %xmm23

	vextracti64x4	$1, %zmm22, %ymm30
	vpxord		%ymm22, %ymm30, %ymm22
	vextracti32x4	$1, %ymm22, %xmm30
	vpxord		%xmm22, %xmm30, %xmm22
	vpternlogd	$0x96, %xmm23, %xmm21, %xmm22

	vpslldq		$8, %xmm22, %xmm30
	vpsrldq		$8, %xmm22, %xmm31
	vpxord		%xmm30, %xmm21, %xmm21
	vpxord		%xmm31, %xmm23, %xmm23

	vpsrld		$31, %xmm21, %xmm30
	vpsrld		$31, %xmm23, %xmm31
	vpslld		$1, %xmm21, %xmm21
	vpslld		$1, %xmm23, %xmm23
	vpslldq		$4, %xmm31, %xmm31
	vpord		%xmm31, %xmm23, %xmm23
	vpsrldq		$12, %xmm30, %xmm31
	vpord		%xmm31, %xmm23, %xmm23
	vpslldq		$4, %xmm30, %xmm30
	vpord		%xmm30, %xmm21, %xmm21

	vmovdqa32	.Lgcm256_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpxord		%xmm30, %xmm21, %xmm21
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpternlogd	$0x96, %xmm30, %xmm23, %xmm21
	vmovdqa32	%xmm21, %xmm15
.endm

.macro GF256_MUL_H1_ADD_Y
	vpxord		%xmm30, %xmm15, %xmm30
	vmovdqu32	OFF256_H1(%rdi), %xmm31
	vpclmulqdq	$0x00, %xmm31, %xmm30, %xmm21
	vpclmulqdq	$0x11, %xmm31, %xmm30, %xmm23
	vpshufd		$0x4e, %xmm30, %xmm22
	vpxord		%xmm30, %xmm22, %xmm22
	vpshufd		$0x4e, %xmm31, %xmm30
	vpxord		%xmm31, %xmm30, %xmm30
	vpclmulqdq	$0x00, %xmm30, %xmm22, %xmm22
	vpternlogd	$0x96, %xmm23, %xmm21, %xmm22

	vpslldq		$8, %xmm22, %xmm30
	vpsrldq		$8, %xmm22, %xmm31
	vpxord		%xmm30, %xmm21, %xmm21
	vpxord		%xmm31, %xmm23, %xmm23

	vpsrld		$31, %xmm21, %xmm30
	vpsrld		$31, %xmm23, %xmm31
	vpslld		$1, %xmm21, %xmm21
	vpslld		$1, %xmm23, %xmm23
	vpslldq		$4, %xmm31, %xmm31
	vpord		%xmm31, %xmm23, %xmm23
	vpsrldq		$12, %xmm30, %xmm31
	vpord		%xmm31, %xmm23, %xmm23
	vpslldq		$4, %xmm30, %xmm30
	vpord		%xmm30, %xmm21, %xmm21

	vmovdqa32	.Lgcm256_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpxord		%xmm30, %xmm21, %xmm21
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpternlogd	$0x96, %xmm30, %xmm23, %xmm21
	vmovdqa32	%xmm21, %xmm15
.endm

.macro GHASH256_REG_INIT ct_reg, hp_reg, hx_off
	vpxord		%zmm15, \ct_reg, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm30, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF256_HX_REV+\hx_off(%rdi), %zmm31, %zmm22
.endm

.macro GHASH256_REG_ADD ct_reg, hp_reg, hx_off
	vpshufd		$0x4e, \ct_reg, %zmm31
	vpxord		\ct_reg, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, \ct_reg, %zmm30
	vpxord		%zmm30, %zmm21, %zmm21
	vpclmulqdq	$0x11, \hp_reg, \ct_reg, %zmm30
	vpxord		%zmm30, %zmm23, %zmm23
	vpclmulqdq	$0x00, OFF256_HX_REV+\hx_off(%rdi), %zmm31, %zmm31
	vpxord		%zmm31, %zmm22, %zmm22
.endm

.macro GHASH256_MEM_INIT base_reg, off, hp_reg, hx_off, xor_y
	vmovdqu64	\off(\base_reg), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
.if \xor_y
	vpxord		%zmm15, %zmm30, %zmm30
.endif
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm30, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF256_HX_REV+\hx_off(%rdi), %zmm31, %zmm22
.endm

.macro GHASH256_MEM_ADD_OPEN base_reg, off, hp_reg, hx_off
	vmovdqu64	\off(\base_reg), %zmm29
	vpshufb		%zmm24, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm31
	vpxord		%zmm29, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm29, %zmm30
	vpxord		%zmm30, %zmm21, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm29, %zmm30
	vpxord		%zmm30, %zmm23, %zmm23
	vpclmulqdq	$0x00, OFF256_HX_REV+\hx_off(%rdi), %zmm31, %zmm31
	vpxord		%zmm31, %zmm22, %zmm22
.endm

.macro AES4_256_R0
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm18
	vpaddd		.Lgcm256_step8(%rip), %zmm16, %zmm19
	vpaddd		.Lgcm256_step12(%rip), %zmm16, %zmm20
	vpaddd		.Lgcm256_step16(%rip), %zmm16, %zmm16
	vpshufb		%zmm25, %zmm18, %zmm18
	vpshufb		%zmm25, %zmm19, %zmm19
	vpshufb		%zmm25, %zmm20, %zmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%zmm0, %zmm19, %zmm19
	vpxord		%zmm0, %zmm20, %zmm20
.endm

.macro AES4_256_ROUND rk
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vaesenc		\rk, %zmm19, %zmm19
	vaesenc		\rk, %zmm20, %zmm20
.endm

/* Execute rounds 10..14 (rk[10] in %zmm10, rk[11..14] broadcast into %zmm30/%zmm31). */
.macro AES4_256_R10_14
	AES4_256_ROUND		%zmm10
	vbroadcasti32x4		OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4		OFF256_RK_SW+192(%rdi), %zmm31
	AES4_256_ROUND		%zmm30
	AES4_256_ROUND		%zmm31
	vbroadcasti32x4		OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4		OFF256_RK_SW+224(%rdi), %zmm31
	AES4_256_ROUND		%zmm30
	vaesenclast		%zmm31, %zmm17, %zmm17
	vaesenclast		%zmm31, %zmm18, %zmm18
	vaesenclast		%zmm31, %zmm19, %zmm19
	vaesenclast		%zmm31, %zmm20, %zmm20
.endm

.macro AES4_256_XOR_STORE_BSWAP in_reg, out_reg
	AES4_256_R10_14
	vpxord		0(\in_reg), %zmm17, %zmm17
	vpxord		64(\in_reg), %zmm18, %zmm18
	vpxord		128(\in_reg), %zmm19, %zmm19
	vpxord		192(\in_reg), %zmm20, %zmm20
	vmovdqu64	%zmm17, 0(\out_reg)
	vmovdqu64	%zmm18, 64(\out_reg)
	vmovdqu64	%zmm19, 128(\out_reg)
	vmovdqu64	%zmm20, 192(\out_reg)
	vpshufb		%zmm24, %zmm17, %zmm11
	vpshufb		%zmm24, %zmm18, %zmm12
	vpshufb		%zmm24, %zmm19, %zmm13
	vpshufb		%zmm24, %zmm20, %zmm14
.endm

.macro AES4_256_XOR_STORE in_reg, out_reg
	AES4_256_R10_14
	vpxord		0(\in_reg), %zmm17, %zmm17
	vpxord		64(\in_reg), %zmm18, %zmm18
	vpxord		128(\in_reg), %zmm19, %zmm19
	vpxord		192(\in_reg), %zmm20, %zmm20
	vmovdqu64	%zmm17, 0(\out_reg)
	vmovdqu64	%zmm18, 64(\out_reg)
	vmovdqu64	%zmm19, 128(\out_reg)
	vmovdqu64	%zmm20, 192(\out_reg)
.endm

.macro AES1_256_CTR n_reg
	movl		\n_reg, %r11d
	bswapl		%r11d
	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, %r11d, %xmm30, %xmm30
	vpxord		%xmm0, %xmm30, %xmm30
	vaesenc		%xmm1, %xmm30, %xmm30
	vaesenc		%xmm2, %xmm30, %xmm30
	vaesenc		%xmm3, %xmm30, %xmm30
	vaesenc		%xmm4, %xmm30, %xmm30
	vaesenc		%xmm5, %xmm30, %xmm30
	vaesenc		%xmm6, %xmm30, %xmm30
	vaesenc		%xmm7, %xmm30, %xmm30
	vaesenc		%xmm8, %xmm30, %xmm30
	vaesenc		%xmm9, %xmm30, %xmm30
	vaesenc		%xmm10, %xmm30, %xmm30
	vmovdqu32	OFF256_RK_SW+176(%rdi), %xmm31
	vaesenc		%xmm31, %xmm30, %xmm30
	vmovdqu32	OFF256_RK_SW+192(%rdi), %xmm31
	vaesenc		%xmm31, %xmm30, %xmm30
	vmovdqu32	OFF256_RK_SW+208(%rdi), %xmm31
	vaesenc		%xmm31, %xmm30, %xmm30
	vmovdqu32	OFF256_RK_SW+224(%rdi), %xmm31
	vaesenclast	%xmm31, %xmm30, %xmm30
.endm

.text

.p2align 4
.Lgcm256_ghash_buf:
	cmpq		$256, %r9
	jb		.Lgh256_128
	vmovdqu64	OFF256_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF256_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF256_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
.Lgh256_256_loop:
	cmpq		$256, %r9
	jb		.Lgh256_128
	vmovdqu64	0(%r8), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
	vpxord		%zmm15, %zmm30, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, %zmm26, %zmm30, %zmm21
	vpclmulqdq	$0x11, %zmm26, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF256_HX_REV+0(%rdi), %zmm31, %zmm22

	vmovdqu64	64(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH256_REG_ADD	%zmm17, %zmm27, 64
	vmovdqu64	128(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH256_REG_ADD	%zmm17, %zmm28, 128
	vmovdqu64	192(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH256_REG_ADD	%zmm17, %zmm29, 192
	CLMUL256_FINISH_K
	addq		$256, %r8
	subq		$256, %r9
	jmp		.Lgh256_256_loop

.Lgh256_128:
	cmpq		$128, %r9
	jb		.Lgh256_64
	vmovdqu64	OFF256_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_MEM_INIT	%r8, 0, %zmm28, 128, 1
	vmovdqu64	64(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH256_REG_ADD	%zmm17, %zmm29, 192
	CLMUL256_FINISH_K
	addq		$128, %r8
	subq		$128, %r9

.Lgh256_64:
	cmpq		$64, %r9
	jb		.Lgh256_16
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_MEM_INIT	%r8, 0, %zmm29, 192, 1
	CLMUL256_FINISH_K
	addq		$64, %r8
	subq		$64, %r9

.Lgh256_16:
	cmpq		$16, %r9
	jb		.Lgh256_rem
	vmovdqu32	0(%r8), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	addq		$16, %r8
	subq		$16, %r9
	jmp		.Lgh256_16

.Lgh256_rem:
	testq		%r9, %r9
	jz		.Lgh256_done
	movl		$1, %eax
	movl		%r9d, %ecx
	shll		%cl, %eax
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%r8), %xmm30{%k1}{z}
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
.Lgh256_done:
	ret

.p2align 4
.Lsp256_copy_fast:
	cmpq		$64, %r9
	jb		.Lscf256_32
.Lscf256_64:
	vmovdqu64	0(%r12), %zmm30
	vmovdqu64	%zmm30, 0(%r8)
	addq		$64, %r12
	addq		$64, %r8
	subq		$64, %r9
	cmpq		$64, %r9
	jae		.Lscf256_64
.Lscf256_32:
	cmpq		$32, %r9
	jb		.Lscf256_16
	vmovdqu64	0(%r12), %ymm30
	vmovdqu64	%ymm30, 0(%r8)
	addq		$32, %r12
	addq		$32, %r8
	subq		$32, %r9
.Lscf256_16:
	cmpq		$16, %r9
	jb		.Lscf256_8
	vmovdqu32	0(%r12), %xmm30
	vmovdqu32	%xmm30, 0(%r8)
	addq		$16, %r12
	addq		$16, %r8
	subq		$16, %r9
.Lscf256_8:
	cmpq		$8, %r9
	jb		.Lscf256_4
	movq		0(%r12), %rax
	movq		%rax, 0(%r8)
	addq		$8, %r12
	addq		$8, %r8
	subq		$8, %r9
.Lscf256_4:
	cmpq		$4, %r9
	jb		.Lscf256_1
	movl		0(%r12), %eax
	movl		%eax, 0(%r8)
	addq		$4, %r12
	addq		$4, %r8
	subq		$4, %r9
.Lscf256_1:
	testq		%r9, %r9
	jz		.Lscf256_done
.Lscf256_byte:
	movzbl		0(%r12), %eax
	movb		%al, 0(%r8)
	incq		%r12
	incq		%r8
	decq		%r9
	jnz		.Lscf256_byte
.Lscf256_done:
	ret

.p2align 4
.Lsp256_get_chunk:
	movq		STK_PIECES_CUR(%rbp), %rsi
	movq		STK_NPIECES_CUR(%rbp), %rcx
.Lgc256_skip:
	testq		%rcx, %rcx
	jz		.Lgc256_contig_out
	movq		0(%rsi), %rax
	addq		8(%rsi), %rax
	cmpq		%rbx, %rax
	ja		.Lgc256_check_cov
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lgc256_skip

.Lgc256_check_cov:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	leaq		(%rbx, %r9), %r11
	movq		0(%rsi), %rdx
	cmpq		%r11, %rdx
	jae		.Lgc256_contig_out
	cmpq		%rbx, %rdx
	ja		.Lgc256_gather
	cmpq		%r11, %rax
	jb		.Lgc256_gather
	movq		16(%rsi), %r12
	addq		%rbx, %r12
	subq		%rdx, %r12
	ret

.Lgc256_contig_out:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%rbx, %r12
	ret

.Lgc256_gather:
	movq		%rbx, %r10
	leaq		STK_GATHER(%rbp), %r8
.Lgc256_gloop:
	cmpq		%r11, %r10
	jae		.Lgc256_gdone
	testq		%rcx, %rcx
	jz		.Lgc256_g_tail_gap
	movq		0(%rsi), %rdx
	cmpq		%r11, %rdx
	jae		.Lgc256_g_tail_gap
	cmpq		%r10, %rdx
	jbe		.Lgc256_g_piece
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%r10, %r12
	movq		%rdx, %r9
	subq		%r10, %r9
	call		.Lsp256_copy_fast
	movq		0(%rsi), %r10
.Lgc256_g_piece:
	movq		0(%rsi), %rdx
	movq		8(%rsi), %rax
	addq		%rdx, %rax
	movq		%rax, %r9
	cmpq		%r11, %r9
	cmovaq		%r11, %r9
	movq		16(%rsi), %r12
	addq		%r10, %r12
	subq		%rdx, %r12
	movq		%r9, %rdx
	subq		%r10, %r9
	movq		%rdx, %r10
	pushq		%rax
	call		.Lsp256_copy_fast
	popq		%rax
	cmpq		%r10, %rax
	ja		.Lgc256_gloop
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lgc256_gloop

.Lgc256_g_tail_gap:
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%r10, %r12
	movq		%r11, %r9
	subq		%r10, %r9
	call		.Lsp256_copy_fast
.Lgc256_gdone:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	leaq		STK_GATHER(%rbp), %r12
	ret

.p2align 4
.Lgcm256_ctr_run:
	testq		%r9, %r9
	jz		.Lctr256_done
	LOAD_CTR256	%eax
.Lctr256_256:
	cmpq		$256, %r9
	jb		.Lctr256_128
	AES4_256_R0
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	AES4_256_ROUND	%zmm\rk
	.endr
	AES4_256_XOR_STORE	%r8, %r10
	addq		$256, %r8
	addq		$256, %r10
	addl		$16, %eax
	subq		$256, %r9
	jmp		.Lctr256_256

.Lctr256_128:
	cmpq		$128, %r9
	jb		.Lctr256_64
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm18
	vpaddd		.Lgcm256_step8(%rip), %zmm16, %zmm16
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%zmm31, %zmm18, %zmm18
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%zmm31, %zmm18, %zmm18
	vpxord		0(%r8), %zmm17, %zmm17
	vpxord		64(%r8), %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r10)
	vmovdqu64	%zmm18, 64(%r10)
	addq		$128, %r8
	addq		$128, %r10
	addl		$8, %eax
	subq		$128, %r9

.Lctr256_64:
	cmpq		$64, %r9
	jb		.Lctr256_16
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm16
	vpxord		%zmm0, %zmm17, %zmm17
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm30
	vaesenclast	%zmm30, %zmm17, %zmm17
	vpxord		0(%r8), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	addq		$64, %r8
	addq		$64, %r10
	addl		$4, %eax
	subq		$64, %r9

.Lctr256_16:
	cmpq		$16, %r9
	jb		.Lctr256_rem
	AES1_256_CTR	%eax
	vpxord		0(%r8), %xmm30, %xmm30
	vmovdqu32	%xmm30, 0(%r10)
	addq		$16, %r8
	addq		$16, %r10
	incl		%eax
	subq		$16, %r9
	jmp		.Lctr256_16

.Lctr256_rem:
	testq		%r9, %r9
	jz		.Lctr256_done
	AES1_256_CTR	%eax
	vmovdqa32	%xmm30, STK_TMP(%rbp)
	xorl		%ecx, %ecx
.Lctr256_byte:
	movzbl		(%r8, %rcx), %r11d
	xorb		STK_TMP(%rbp, %rcx), %r11b
	movb		%r11b, (%r10, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lctr256_byte
	vpxord		%xmm30, %xmm30, %xmm30
	vmovdqa32	%xmm30, STK_TMP(%rbp)
.Lctr256_done:
	ret

/* ============================================================================
 * 8-way VAES-512 (512 B / iter) + aggregated 32-block VPCLMULQDQ Karatsuba
 * Register map inside 512B loops:
 *   %zmm0..%zmm14   rk[0..14] (all 15 round keys resident, zero broadcasts)
 *   %zmm15..%zmm22  8 AES state ZMMs (32 blocks = 512 B)
 *   %zmm23          bswap mask
 *   %zmm24          ord mask
 *   %zmm25          counter vector [n+3, n+2, n+1, n]
 *   %zmm26..%zmm28  Karatsuba accumulators (lo, mid, hi)
 *   %zmm29..%zmm31  scratch
 * ============================================================================ */

.macro GHASH256_512_MUL4 dst_hp, dst_hx, src_hp, h16_reg, hx16_reg, poly_reg
	vmovdqu64	\src_hp, %zmm20
	vpshufd		$0x4e, %zmm20, %zmm21
	vpxord		%zmm20, %zmm21, %zmm21
	vpclmulqdq	$0x00, \h16_reg, %zmm20, %zmm22
	vpclmulqdq	$0x11, \h16_reg, %zmm20, %zmm24
	vpclmulqdq	$0x00, \hx16_reg, %zmm21, %zmm23
	vpternlogd	$0x96, %zmm24, %zmm22, %zmm23

	vpslldq		$8, %zmm23, %zmm20
	vpsrldq		$8, %zmm23, %zmm21
	vpxord		%zmm20, %zmm22, %zmm22
	vpxord		%zmm21, %zmm24, %zmm24

	vpsrld		$31, %zmm22, %zmm20
	vpsrld		$31, %zmm24, %zmm21
	vpslld		$1, %zmm22, %zmm22
	vpslld		$1, %zmm24, %zmm24
	vpslldq		$4, %zmm21, %zmm21
	vpord		%zmm21, %zmm24, %zmm24
	vpsrldq		$12, %zmm20, %zmm21
	vpord		%zmm21, %zmm24, %zmm24
	vpslldq		$4, %zmm20, %zmm20
	vpord		%zmm20, %zmm22, %zmm22

	vpclmulqdq	$0x10, \poly_reg, %zmm22, %zmm20
	vpshufd		$0x4e, %zmm22, %zmm22
	vpxord		%zmm20, %zmm22, %zmm22
	vpclmulqdq	$0x10, \poly_reg, %zmm22, %zmm20
	vpshufd		$0x4e, %zmm22, %zmm22
	vpternlogd	$0x96, %zmm20, %zmm24, %zmm22

	vmovdqa64	%zmm22, \dst_hp
	vpshufd		$0x4e, %zmm22, %zmm20
	vpxord		%zmm22, %zmm20, %zmm20
	vmovdqa64	%zmm20, \dst_hx
.endm

/* Build STK_HP32 = H^16 * [H^16..H^1] and STK_HX32 = swap64-xor. Clobbers %zmm17..%zmm24. */
.p2align 4
.Lgcm256_build_hp32:
	vbroadcasti32x4	OFF256_HP_REV+0(%rdi), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	vbroadcasti32x4	.Lgcm256_poly(%rip), %zmm19
	GHASH256_512_MUL4 STK_HP32+0(%rbp),   STK_HX32+0(%rbp),   OFF256_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19
	GHASH256_512_MUL4 STK_HP32+64(%rbp),  STK_HX32+64(%rbp),  OFF256_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19
	GHASH256_512_MUL4 STK_HP32+128(%rbp), STK_HX32+128(%rbp), OFF256_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19
	GHASH256_512_MUL4 STK_HP32+192(%rbp), STK_HX32+192(%rbp), OFF256_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19
	ret

.macro AES8_256_R0
	vpshufb		%zmm24, %zmm25, %zmm15
	vpaddd		.Lgcm256_step4(%rip),  %zmm25, %zmm16
	vpaddd		.Lgcm256_step8(%rip),  %zmm25, %zmm17
	vpaddd		.Lgcm256_step12(%rip), %zmm25, %zmm18
	vpaddd		.Lgcm256_step16(%rip), %zmm25, %zmm19
	vpaddd		.Lgcm256_step20(%rip), %zmm25, %zmm20
	vpaddd		.Lgcm256_step24(%rip), %zmm25, %zmm21
	vpaddd		.Lgcm256_step28(%rip), %zmm25, %zmm22
	vpaddd		.Lgcm256_step32(%rip), %zmm25, %zmm25
	vpshufb		%zmm24, %zmm16, %zmm16
	vpshufb		%zmm24, %zmm17, %zmm17
	vpshufb		%zmm24, %zmm18, %zmm18
	vpshufb		%zmm24, %zmm19, %zmm19
	vpshufb		%zmm24, %zmm20, %zmm20
	vpshufb		%zmm24, %zmm21, %zmm21
	vpshufb		%zmm24, %zmm22, %zmm22
	vpxord		%zmm0, %zmm15, %zmm15
	vpxord		%zmm0, %zmm16, %zmm16
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%zmm0, %zmm19, %zmm19
	vpxord		%zmm0, %zmm20, %zmm20
	vpxord		%zmm0, %zmm21, %zmm21
	vpxord		%zmm0, %zmm22, %zmm22
.endm

.macro AES8_256_ROUND rk
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vaesenc		\rk, %zmm19, %zmm19
	vaesenc		\rk, %zmm20, %zmm20
	vaesenc		\rk, %zmm21, %zmm21
	vaesenc		\rk, %zmm22, %zmm22
.endm

.macro AES8_256_LAST rk
	vaesenclast	\rk, %zmm15, %zmm15
	vaesenclast	\rk, %zmm16, %zmm16
	vaesenclast	\rk, %zmm17, %zmm17
	vaesenclast	\rk, %zmm18, %zmm18
	vaesenclast	\rk, %zmm19, %zmm19
	vaesenclast	\rk, %zmm20, %zmm20
	vaesenclast	\rk, %zmm21, %zmm21
	vaesenclast	\rk, %zmm22, %zmm22
.endm

.macro GHASH256_512_INIT_MEM base_reg, off, hp_mem, hx_mem, do_bswap
	vmovdqu64	\off(\base_reg), %zmm29
.if \do_bswap
	vpshufb		%zmm23, %zmm29, %zmm29
.endif
	vpxord		STK_Y(%rbp), %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm26
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm28
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm27
.endm

.macro GHASH256_512_ADD_MEM base_reg, off, hp_mem, hx_mem, do_bswap
	vmovdqu64	\off(\base_reg), %zmm29
.if \do_bswap
	vpshufb		%zmm23, %zmm29, %zmm29
.endif
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm26, %zmm26
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm28, %zmm28
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm27, %zmm27
.endm

/* Reduce Karatsuba accumulators %zmm26(lo), %zmm27(mid), %zmm28(hi) -> store Y to STK_Y(%rbp). */
.macro CLMUL256_512_FINISH
	vextracti64x4	$1, %zmm26, %ymm29
	vpxord		%ymm26, %ymm29, %ymm26
	vextracti32x4	$1, %ymm26, %xmm29
	vpxord		%xmm26, %xmm29, %xmm26

	vextracti64x4	$1, %zmm28, %ymm29
	vpxord		%ymm28, %ymm29, %ymm28
	vextracti32x4	$1, %ymm28, %xmm29
	vpxord		%xmm28, %xmm29, %xmm28

	vextracti64x4	$1, %zmm27, %ymm29
	vpxord		%ymm27, %ymm29, %ymm27
	vextracti32x4	$1, %ymm27, %xmm29
	vpxord		%xmm27, %xmm29, %xmm27
	vpternlogd	$0x96, %xmm28, %xmm26, %xmm27

	vpslldq		$8, %xmm27, %xmm29
	vpsrldq		$8, %xmm27, %xmm30
	vpxord		%xmm29, %xmm26, %xmm26
	vpxord		%xmm30, %xmm28, %xmm28

	vpsrld		$31, %xmm26, %xmm29
	vpsrld		$31, %xmm28, %xmm30
	vpslld		$1, %xmm26, %xmm26
	vpslld		$1, %xmm28, %xmm28
	vpslldq		$4, %xmm30, %xmm30
	vpord		%xmm30, %xmm28, %xmm28
	vpsrldq		$12, %xmm29, %xmm30
	vpord		%xmm30, %xmm28, %xmm28
	vpslldq		$4, %xmm29, %xmm29
	vpord		%xmm29, %xmm26, %xmm26

	vmovdqa32	.Lgcm256_poly(%rip), %xmm30
	vpclmulqdq	$0x10, %xmm30, %xmm26, %xmm29
	vpshufd		$0x4e, %xmm26, %xmm26
	vpxord		%xmm29, %xmm26, %xmm26
	vpclmulqdq	$0x10, %xmm30, %xmm26, %xmm29
	vpshufd		$0x4e, %xmm26, %xmm26
	vpternlogd	$0x96, %xmm29, %xmm28, %xmm26
	vmovdqa32	%xmm26, STK_Y(%rbp)
.endm

.macro AES8_REG_R0
	vpshufb		%zmm21, %zmm19, %zmm8
	vpaddd		.Lgcm256_step4(%rip),  %zmm19, %zmm9
	vpaddd		.Lgcm256_step8(%rip),  %zmm19, %zmm10
	vpaddd		.Lgcm256_step12(%rip), %zmm19, %zmm11
	vpaddd		.Lgcm256_step16(%rip), %zmm19, %zmm12
	vpaddd		.Lgcm256_step20(%rip), %zmm19, %zmm13
	vpaddd		.Lgcm256_step24(%rip), %zmm19, %zmm14
	vpaddd		.Lgcm256_step28(%rip), %zmm19, %zmm15
	vpaddd		.Lgcm256_step32(%rip), %zmm19, %zmm19
	vpshufb		%zmm21, %zmm9,  %zmm9
	vpshufb		%zmm21, %zmm10, %zmm10
	vpshufb		%zmm21, %zmm11, %zmm11
	vpshufb		%zmm21, %zmm12, %zmm12
	vpshufb		%zmm21, %zmm13, %zmm13
	vpshufb		%zmm21, %zmm14, %zmm14
	vpshufb		%zmm21, %zmm15, %zmm15
	vpxord		%zmm22, %zmm8,  %zmm8
	vpxord		%zmm22, %zmm9,  %zmm9
	vpxord		%zmm22, %zmm10, %zmm10
	vpxord		%zmm22, %zmm11, %zmm11
	vpxord		%zmm22, %zmm12, %zmm12
	vpxord		%zmm22, %zmm13, %zmm13
	vpxord		%zmm22, %zmm14, %zmm14
	vpxord		%zmm22, %zmm15, %zmm15
.endm

.macro AES8_REG_ROUND rk
	vaesenc		\rk, %zmm8,  %zmm8
	vaesenc		\rk, %zmm9,  %zmm9
	vaesenc		\rk, %zmm10, %zmm10
	vaesenc		\rk, %zmm11, %zmm11
	vaesenc		\rk, %zmm12, %zmm12
	vaesenc		\rk, %zmm13, %zmm13
	vaesenc		\rk, %zmm14, %zmm14
	vaesenc		\rk, %zmm15, %zmm15
.endm

.macro AES8_REG_LAST rk
	vaesenclast	\rk, %zmm8,  %zmm8
	vaesenclast	\rk, %zmm9,  %zmm9
	vaesenclast	\rk, %zmm10, %zmm10
	vaesenclast	\rk, %zmm11, %zmm11
	vaesenclast	\rk, %zmm12, %zmm12
	vaesenclast	\rk, %zmm13, %zmm13
	vaesenclast	\rk, %zmm14, %zmm14
	vaesenclast	\rk, %zmm15, %zmm15
.endm

.macro GHASH256_REG512_INIT ct_reg, hp_mem, hx_mem
	vpxord		STK_Y(%rbp), \ct_reg, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm16
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm17
.endm

.macro GHASH256_REG512_ADD ct_reg, hp_mem, hx_mem
	vpshufd		$0x4e, \ct_reg, %zmm30
	vpxord		\ct_reg, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, \ct_reg, %zmm29
	vpclmulqdq	$0x11, \hp_mem, \ct_reg, %zmm31
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm29, %zmm16, %zmm16
	vpxord		%zmm31, %zmm18, %zmm18
	vpxord		%zmm30, %zmm17, %zmm17
.endm

.macro CLMUL256_REG512_FINISH
	vextracti64x4	$1, %zmm16, %ymm29
	vpxord		%ymm16, %ymm29, %ymm16
	vextracti32x4	$1, %ymm16, %xmm29
	vpxord		%xmm16, %xmm29, %xmm16

	vextracti64x4	$1, %zmm18, %ymm29
	vpxord		%ymm18, %ymm29, %ymm18
	vextracti32x4	$1, %ymm18, %xmm29
	vpxord		%xmm18, %xmm29, %xmm18

	vextracti64x4	$1, %zmm17, %ymm29
	vpxord		%ymm17, %ymm29, %ymm17
	vextracti32x4	$1, %ymm17, %xmm29
	vpxord		%xmm17, %xmm29, %xmm17
	vpternlogd	$0x96, %xmm18, %xmm16, %xmm17

	vpslldq		$8, %xmm17, %xmm29
	vpsrldq		$8, %xmm17, %xmm30
	vpxord		%xmm29, %xmm16, %xmm16
	vpxord		%xmm30, %xmm18, %xmm18

	vpsrld		$31, %xmm16, %xmm29
	vpsrld		$31, %xmm18, %xmm30
	vpslld		$1, %xmm16, %xmm16
	vpslld		$1, %xmm18, %xmm18
	vpslldq		$4, %xmm30, %xmm30
	vpord		%xmm30, %xmm18, %xmm18
	vpsrldq		$12, %xmm29, %xmm30
	vpord		%xmm30, %xmm18, %xmm18
	vpslldq		$4, %xmm29, %xmm29
	vpord		%xmm29, %xmm16, %xmm16

	vmovdqa32	.Lgcm256_poly(%rip), %xmm30
	vpclmulqdq	$0x10, %xmm30, %xmm16, %xmm29
	vpshufd		$0x4e, %xmm16, %xmm16
	vpxord		%xmm29, %xmm16, %xmm16
	vpclmulqdq	$0x10, %xmm30, %xmm16, %xmm29
	vpshufd		$0x4e, %xmm16, %xmm16
	vpternlogd	$0x96, %xmm29, %xmm18, %xmm16
	vmovdqa32	%xmm16, STK_Y(%rbp)
.endm

/* Shift 4x128b reflected GF(2^128) elements left by 1 mod R. */
.macro SHL1_MOD4_256 dst_hp, dst_hx, src_hp, r_reg
	vmovdqu64	\src_hp, %zmm20
	vpsrad		$31, %zmm20, %zmm21
	vpshufd		$0xff, %zmm21, %zmm21
	vpsrld		$31, %zmm20, %zmm22
	vpslld		$1, %zmm20, %zmm20
	vpslldq		$4, %zmm22, %zmm22
	vpord		%zmm22, %zmm20, %zmm20
	vpternlogd	$0x78, \r_reg, %zmm21, %zmm20
	vmovdqa64	%zmm20, \dst_hp
	vpshufd		$0x4e, %zmm20, %zmm21
	vpxord		%zmm20, %zmm21, %zmm21
	vmovdqa64	%zmm21, \dst_hx
.endm

/* Multiply unshifted 4x128b src_hp by shifted h_sh mod R -> shifted dst_hp/dst_hx. */
.macro GHASH256_512_MUL4_NS dst_hp, dst_hx, src_hp, hsh_reg, hxsh_reg, poly_reg, r_reg
	vmovdqu64	\src_hp, %zmm20
	vpshufd		$0x4e, %zmm20, %zmm21
	vpxord		%zmm20, %zmm21, %zmm21
	vpclmulqdq	$0x00, \hsh_reg, %zmm20, %zmm22
	vpclmulqdq	$0x11, \hsh_reg, %zmm20, %zmm24
	vpclmulqdq	$0x00, \hxsh_reg, %zmm21, %zmm23
	vpternlogd	$0x96, %zmm24, %zmm22, %zmm23

	vpslldq		$8, %zmm23, %zmm20
	vpsrldq		$8, %zmm23, %zmm21
	vpxord		%zmm20, %zmm22, %zmm22
	vpxord		%zmm21, %zmm24, %zmm24

	vpclmulqdq	$0x10, \poly_reg, %zmm22, %zmm20
	vpshufd		$0x4e, %zmm22, %zmm22
	vpxord		%zmm20, %zmm22, %zmm22
	vpclmulqdq	$0x10, \poly_reg, %zmm22, %zmm20
	vpshufd		$0x4e, %zmm22, %zmm22
	vpternlogd	$0x96, %zmm20, %zmm24, %zmm22

	vpsrad		$31, %zmm22, %zmm20
	vpshufd		$0xff, %zmm20, %zmm20
	vpsrld		$31, %zmm22, %zmm21
	vpslld		$1, %zmm22, %zmm22
	vpslldq		$4, %zmm21, %zmm21
	vpord		%zmm21, %zmm22, %zmm22
	vpternlogd	$0x78, \r_reg, %zmm20, %zmm22

	vmovdqa64	%zmm22, \dst_hp
	vpshufd		$0x4e, %zmm22, %zmm20
	vpxord		%zmm22, %zmm20, %zmm20
	vmovdqa64	%zmm20, \dst_hx
.endm

/* Build STK_HP_S = [H^64..H^1] * x mod R and STK_HX_S. Preserves %xmm15 and %zmm0..%zmm10. */
.p2align 4
.Lgcm256_build_hp64_sh:
	vbroadcasti32x4	.Lgcm256_poly_r(%rip), %zmm29
	SHL1_MOD4_256 STK_HP_S+768(%rbp), STK_HX_S+768(%rbp), OFF256_HP_REV+0(%rdi),   %zmm29
	SHL1_MOD4_256 STK_HP_S+832(%rbp), STK_HX_S+832(%rbp), OFF256_HP_REV+64(%rdi),  %zmm29
	SHL1_MOD4_256 STK_HP_S+896(%rbp), STK_HX_S+896(%rbp), OFF256_HP_REV+128(%rdi), %zmm29
	SHL1_MOD4_256 STK_HP_S+960(%rbp), STK_HX_S+960(%rbp), OFF256_HP_REV+192(%rdi), %zmm29

	vbroadcasti32x4	.Lgcm256_poly(%rip), %zmm19
	vbroadcasti32x4	STK_HP_S+768(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH256_512_MUL4_NS STK_HP_S+512(%rbp), STK_HX_S+512(%rbp), OFF256_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+576(%rbp), STK_HX_S+576(%rbp), OFF256_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+640(%rbp), STK_HX_S+640(%rbp), OFF256_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+704(%rbp), STK_HX_S+704(%rbp), OFF256_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29

	vbroadcasti32x4	STK_HP_S+512(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH256_512_MUL4_NS STK_HP_S+256(%rbp), STK_HX_S+256(%rbp), OFF256_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+320(%rbp), STK_HX_S+320(%rbp), OFF256_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+384(%rbp), STK_HX_S+384(%rbp), OFF256_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+448(%rbp), STK_HX_S+448(%rbp), OFF256_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29

	vbroadcasti32x4	STK_HP_S+256(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH256_512_MUL4_NS STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp),   OFF256_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp),  OFF256_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+128(%rbp), STK_HX_S+128(%rbp), OFF256_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH256_512_MUL4_NS STK_HP_S+192(%rbp), STK_HX_S+192(%rbp), OFF256_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	ret

.macro SEAL256_R_GHASH_INIT rk, ct_reg, hp_mem, hx_mem
	vpshufb		%zmm20, \ct_reg, %zmm30
	vaesenc		\rk, %zmm8,  %zmm8
	vaesenc		\rk, %zmm9,  %zmm9
	vpxord		%zmm16, %zmm30, %zmm30
	vaesenc		\rk, %zmm10, %zmm10
	vaesenc		\rk, %zmm11, %zmm11
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_mem, %zmm30, %zmm16
	vaesenc		\rk, %zmm12, %zmm12
	vaesenc		\rk, %zmm13, %zmm13
	vpclmulqdq	$0x11, \hp_mem, %zmm30, %zmm18
	vaesenc		\rk, %zmm14, %zmm14
	vaesenc		\rk, %zmm15, %zmm15
	vpclmulqdq	$0x00, \hx_mem, %zmm31, %zmm17
.endm

.macro SEAL256_R_GHASH_ADD rk, ct_reg, hp_mem, hx_mem
	vpshufb		%zmm20, \ct_reg, \ct_reg
	vaesenc		\rk, %zmm8,  %zmm8
	vaesenc		\rk, %zmm9,  %zmm9
	vpshufd		$0x4e, \ct_reg, %zmm30
	vpxord		\ct_reg, %zmm30, %zmm30
	vaesenc		\rk, %zmm10, %zmm10
	vaesenc		\rk, %zmm11, %zmm11
	vpclmulqdq	$0x00, \hp_mem, \ct_reg, %zmm31
	vpxord		%zmm31, %zmm16, %zmm16
	vaesenc		\rk, %zmm12, %zmm12
	vaesenc		\rk, %zmm13, %zmm13
	vpclmulqdq	$0x11, \hp_mem, \ct_reg, %zmm31
	vpxord		%zmm31, %zmm18, %zmm18
	vaesenc		\rk, %zmm14, %zmm14
	vaesenc		\rk, %zmm15, %zmm15
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm17, %zmm17
.endm

.macro GHASH256_REG512_ADD_BSWAP ct_reg, hp_mem, hx_mem
	vpshufb		%zmm20, \ct_reg, \ct_reg
	vpshufd		$0x4e, \ct_reg, %zmm30
	vpxord		\ct_reg, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, \ct_reg, %zmm31
	vpxord		%zmm31, %zmm16, %zmm16
	vpclmulqdq	$0x11, \hp_mem, \ct_reg, %zmm31
	vpxord		%zmm31, %zmm18, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm17, %zmm17
.endm

.macro GHASH256_REG512_INIT_BSWAP ct_reg, hp_mem, hx_mem
	vpshufb		%zmm20, \ct_reg, %zmm30
	vpxord		%zmm16, %zmm30, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_mem, %zmm30, %zmm16
	vpclmulqdq	$0x11, \hp_mem, %zmm30, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm31, %zmm17
.endm

.macro CLMUL256_REG512_FINISH_NS
	vextracti64x4	$1, %zmm16, %ymm30
	vpxord		%ymm16, %ymm30, %ymm16
	vextracti64x4	$1, %zmm18, %ymm30
	vpxord		%ymm18, %ymm30, %ymm18
	vextracti64x4	$1, %zmm17, %ymm30
	vpxord		%ymm17, %ymm30, %ymm17

	vextracti32x4	$1, %ymm16, %xmm30
	vpxord		%xmm16, %xmm30, %xmm16
	vextracti32x4	$1, %ymm18, %xmm30
	vpxord		%xmm18, %xmm30, %xmm18
	vextracti32x4	$1, %ymm17, %xmm30
	vpxord		%xmm17, %xmm30, %xmm17

	vpternlogd	$0x96, %xmm18, %xmm16, %xmm17
	vpslldq		$8, %xmm17, %xmm30
	vpsrldq		$8, %xmm17, %xmm31
	vpxord		%xmm30, %xmm16, %xmm16
	vpxord		%xmm31, %xmm18, %xmm18

	vmovdqa32	.Lgcm256_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm16, %xmm30
	vpshufd		$0x4e, %xmm16, %xmm16
	vpxord		%xmm30, %xmm16, %xmm16
	vpclmulqdq	$0x10, %xmm31, %xmm16, %xmm30
	vpshufd		$0x4e, %xmm16, %xmm16
	vpternlogd	$0x96, %xmm30, %xmm18, %xmm16
.endm

.macro OPEN256_R_GHASH_INIT rk, base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vpshufb		%zmm23, %zmm29, %zmm29
	vpxord		%zmm26, %zmm29, %zmm29
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm26
	vaesenc		\rk, %zmm19, %zmm19
	vaesenc		\rk, %zmm20, %zmm20
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm28
	vaesenc		\rk, %zmm21, %zmm21
	vaesenc		\rk, %zmm22, %zmm22
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm27
.endm

.macro OPEN256_R_GHASH_ADD rk, base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vpshufb		%zmm23, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm26, %zmm26
	vaesenc		\rk, %zmm19, %zmm19
	vaesenc		\rk, %zmm20, %zmm20
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm28, %zmm28
	vaesenc		\rk, %zmm21, %zmm21
	vaesenc		\rk, %zmm22, %zmm22
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm27, %zmm27
.endm

.macro AES8_256_SEAL_EMIT
	vpxord		0(%r12),   %zmm8,  %zmm0
	vpxord		64(%r12),  %zmm9,  %zmm1
	vpxord		128(%r12), %zmm10, %zmm2
	vpxord		192(%r12), %zmm11, %zmm3
	vpxord		256(%r12), %zmm12, %zmm4
	vpxord		320(%r12), %zmm13, %zmm5
	vpxord		384(%r12), %zmm14, %zmm6
	vpxord		448(%r12), %zmm15, %zmm7
	vmovdqu64	%zmm0, 0(%r13)
	vmovdqu64	%zmm1, 64(%r13)
	vmovdqu64	%zmm2, 128(%r13)
	vmovdqu64	%zmm3, 192(%r13)
	vmovdqu64	%zmm4, 256(%r13)
	vmovdqu64	%zmm5, 320(%r13)
	vmovdqu64	%zmm6, 384(%r13)
	vmovdqu64	%zmm7, 448(%r13)
	addq		$512, %r12
	addq		$512, %r13
	addl		$32, %r15d
	subq		$512, %r14
.endm

.macro AES8_256_OPEN_EMIT
	vpxord		0(%r12),   %zmm15, %zmm15
	vpxord		64(%r12),  %zmm16, %zmm16
	vpxord		128(%r12), %zmm17, %zmm17
	vpxord		192(%r12), %zmm18, %zmm18
	vpxord		256(%r12), %zmm19, %zmm19
	vpxord		320(%r12), %zmm20, %zmm20
	vpxord		384(%r12), %zmm21, %zmm21
	vpxord		448(%r12), %zmm22, %zmm22
	vmovdqu64	%zmm15, 0(%r13)
	vmovdqu64	%zmm16, 64(%r13)
	vmovdqu64	%zmm17, 128(%r13)
	vmovdqu64	%zmm18, 192(%r13)
	vmovdqu64	%zmm19, 256(%r13)
	vmovdqu64	%zmm20, 320(%r13)
	vmovdqu64	%zmm21, 384(%r13)
	vmovdqu64	%zmm22, 448(%r13)
	addq		$512, %r12
	addq		$512, %r13
	addl		$32, %r15d
	subq		$512, %r14
.endm

/*
 * Register-resident 8-way VAES-512 seal (1024 B/reduction, shifted-H, Y in %zmm16):
 *   %zmm0..%zmm7   previous 512 B raw ciphertext (ct0..ct7, zero STLF!)
 *   %zmm8..%zmm15  current 512 B AES state (b0..b7)
 *   %zmm16..%zmm18 Karatsuba lo (Y in low 128b)/mid/hi
 *   %zmm19         counter vector [n+3..n]
 *   %zmm20         bswap mask
 *   %zmm21         ord mask
 *   %zmm22..%zmm29 rk[0..7] resident (rk[8..14] broadcast into %zmm30/%zmm31)
 */
.p2align 4
.Lgcm256_seal_stitched:
	cmpq		$4096, %r14
	jb		.Lss256_start256

	call		.Lgcm256_build_hp64_sh
	vmovdqa32	%xmm15, %xmm16			/* Y in low 128b, upper 384b zero */

	vmovdqa64	.Lgcm256_bswap(%rip), %zmm20
	vmovdqa64	.Lgcm256_ord(%rip), %zmm21
	vbroadcasti32x4	OFF256_RK_SW+0(%rdi),   %zmm22
	vbroadcasti32x4	OFF256_RK_SW+16(%rdi),  %zmm23
	vbroadcasti32x4	OFF256_RK_SW+32(%rdi),  %zmm24
	vbroadcasti32x4	OFF256_RK_SW+48(%rdi),  %zmm25
	vbroadcasti32x4	OFF256_RK_SW+64(%rdi),  %zmm26
	vbroadcasti32x4	OFF256_RK_SW+80(%rdi),  %zmm27
	vbroadcasti32x4	OFF256_RK_SW+96(%rdi),  %zmm28
	vbroadcasti32x4	OFF256_RK_SW+112(%rdi), %zmm29

	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, %r15d, %xmm30, %xmm19
	vshufi32x4	$0x00, %zmm19, %zmm19, %zmm19
	vpaddd		.Lgcm256_idx0123(%rip), %zmm19, %zmm19

	/* Prime first 512 B directly into ct0..ct7 (%zmm0..%zmm7) */
	AES8_REG_R0
	AES8_REG_ROUND	%zmm23
	AES8_REG_ROUND	%zmm24
	AES8_REG_ROUND	%zmm25
	AES8_REG_ROUND	%zmm26
	AES8_REG_ROUND	%zmm27
	AES8_REG_ROUND	%zmm28
	AES8_REG_ROUND	%zmm29
	.irp off, 128, 144, 160, 176, 192, 208
	vbroadcasti32x4	OFF256_RK_SW+\off(%rdi), %zmm31
	AES8_REG_ROUND	%zmm31
	.endr
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST	%zmm31
	AES8_256_SEAL_EMIT

.p2align 4
.Lss256_1024_loop:
	cmpq		$1024, %r14
	jb		.Lss256_1024_tail

	/* Chunk A (512 B): H^64..H^33_s (no reduction!) */
	prefetcht0	512(%r12)
	AES8_REG_R0
	SEAL256_R_GHASH_INIT	%zmm23, %zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	SEAL256_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	SEAL256_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	SEAL256_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	SEAL256_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	SEAL256_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	SEAL256_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	vbroadcasti32x4		OFF256_RK_SW+128(%rdi), %zmm30
	vpshufb			%zmm20, %zmm7, %zmm7
	vaesenc			%zmm30, %zmm8,  %zmm8
	vaesenc			%zmm30, %zmm9,  %zmm9
	vpshufd			$0x4e, %zmm7, %zmm31
	vpxord			%zmm7, %zmm31, %zmm31
	vaesenc			%zmm30, %zmm10, %zmm10
	vaesenc			%zmm30, %zmm11, %zmm11
	vpclmulqdq		$0x00, STK_HP_S+448(%rbp), %zmm7, %zmm29
	vpxord			%zmm29, %zmm16, %zmm16
	vaesenc			%zmm30, %zmm12, %zmm12
	vaesenc			%zmm30, %zmm13, %zmm13
	vpclmulqdq		$0x11, STK_HP_S+448(%rbp), %zmm7, %zmm29
	vpxord			%zmm29, %zmm18, %zmm18
	vaesenc			%zmm30, %zmm14, %zmm14
	vaesenc			%zmm30, %zmm15, %zmm15
	vpclmulqdq		$0x00, STK_HX_S+448(%rbp), %zmm31, %zmm31
	vpxord			%zmm31, %zmm17, %zmm17
	vbroadcasti32x4		OFF256_RK_SW+112(%rdi), %zmm29
	.irp off, 144, 160, 176, 192, 208
	vbroadcasti32x4		OFF256_RK_SW+\off(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	.endr
	vbroadcasti32x4		OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST		%zmm31
	AES8_256_SEAL_EMIT

	/* Chunk B (512 B): H^32..H^1_s + shift-free reduction interleaved across rounds 8..13! */
	prefetcht0	512(%r12)
	AES8_REG_R0
	SEAL256_R_GHASH_ADD	%zmm23, %zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	SEAL256_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	SEAL256_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	SEAL256_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	SEAL256_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	SEAL256_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	SEAL256_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	vbroadcasti32x4		OFF256_RK_SW+128(%rdi), %zmm30
	vpshufb			%zmm20, %zmm7, %zmm7
	vaesenc			%zmm30, %zmm8,  %zmm8
	vaesenc			%zmm30, %zmm9,  %zmm9
	vpshufd			$0x4e, %zmm7, %zmm31
	vpxord			%zmm7, %zmm31, %zmm31
	vaesenc			%zmm30, %zmm10, %zmm10
	vaesenc			%zmm30, %zmm11, %zmm11
	vpclmulqdq		$0x00, STK_HP_S+960(%rbp), %zmm7, %zmm29
	vpxord			%zmm29, %zmm16, %zmm16
	vaesenc			%zmm30, %zmm12, %zmm12
	vaesenc			%zmm30, %zmm13, %zmm13
	vpclmulqdq		$0x11, STK_HP_S+960(%rbp), %zmm7, %zmm29
	vpxord			%zmm29, %zmm18, %zmm18
	vaesenc			%zmm30, %zmm14, %zmm14
	vaesenc			%zmm30, %zmm15, %zmm15
	vpclmulqdq		$0x00, STK_HX_S+960(%rbp), %zmm31, %zmm31
	vpxord			%zmm31, %zmm17, %zmm17
	vbroadcasti32x4		OFF256_RK_SW+112(%rdi), %zmm29

	vbroadcasti32x4		OFF256_RK_SW+144(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	vextracti64x4		$1, %zmm16, %ymm30
	vpxord			%ymm16, %ymm30, %ymm16
	vextracti64x4		$1, %zmm18, %ymm30
	vpxord			%ymm18, %ymm30, %ymm18
	vextracti64x4		$1, %zmm17, %ymm30
	vpxord			%ymm17, %ymm30, %ymm17

	vbroadcasti32x4		OFF256_RK_SW+160(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vextracti32x4		$1, %ymm16, %xmm30
	vpxord			%xmm16, %xmm30, %xmm16
	vextracti32x4		$1, %ymm18, %xmm30
	vpxord			%xmm18, %xmm30, %xmm18
	vextracti32x4		$1, %ymm17, %xmm30
	vpxord			%xmm17, %xmm30, %xmm17
	vpternlogd		$0x96, %xmm18, %xmm16, %xmm17
	vpslldq			$8, %xmm17, %xmm30
	vpsrldq			$8, %xmm17, %xmm31
	vpxord			%xmm30, %xmm16, %xmm16
	vpxord			%xmm31, %xmm18, %xmm18

	vbroadcasti32x4		OFF256_RK_SW+176(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vmovdqa32		.Lgcm256_poly(%rip), %xmm31
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpxord			%xmm30, %xmm16, %xmm16

	vbroadcasti32x4		OFF256_RK_SW+192(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpternlogd		$0x96, %xmm30, %xmm18, %xmm16

	vbroadcasti32x4		OFF256_RK_SW+208(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vbroadcasti32x4		OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST		%zmm31
	AES8_256_SEAL_EMIT
	jmp			.Lss256_1024_loop

.Lss256_1024_tail:
	cmpq		$512, %r14
	jb		.Lss256_1024_drain_single

	AES8_REG_R0
	GHASH256_REG512_INIT_BSWAP	%zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	AES8_REG_ROUND			%zmm23
	GHASH256_REG512_ADD_BSWAP	%zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	AES8_REG_ROUND			%zmm24
	GHASH256_REG512_ADD_BSWAP	%zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	AES8_REG_ROUND			%zmm25
	GHASH256_REG512_ADD_BSWAP	%zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	AES8_REG_ROUND			%zmm26
	GHASH256_REG512_ADD_BSWAP	%zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	AES8_REG_ROUND			%zmm27
	GHASH256_REG512_ADD_BSWAP	%zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	AES8_REG_ROUND			%zmm28
	GHASH256_REG512_ADD_BSWAP	%zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	AES8_REG_ROUND			%zmm29
	GHASH256_REG512_ADD_BSWAP	%zmm7, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	.irp off, 128, 144, 160, 176, 192, 208
	vbroadcasti32x4		OFF256_RK_SW+\off(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	.endr
	vbroadcasti32x4		OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST		%zmm31
	AES8_256_SEAL_EMIT

	GHASH256_REG512_ADD_BSWAP	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)
	jmp		.Lss256_1024_drain_fin

.Lss256_1024_drain_single:
	GHASH256_REG512_INIT_BSWAP	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH256_REG512_ADD_BSWAP	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)

.Lss256_1024_drain_fin:
	CLMUL256_REG512_FINISH_NS
	vmovdqa32	%xmm16, %xmm15
	testq		%r14, %r14
	jz		.Lss256_1024_finish_zero
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF256_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	jmp		.Lss256_start256

.Lss256_1024_finish_zero:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vmovdqu32	OFF256_RK_SW+(\rki*16)(%rdi), %xmm\rki
	.endr
	vmovdqa32	.Lgcm256_bswap(%rip), %xmm24
	jmp		.Lss256_finish

.Lss256_start256:
	LOAD_CTR256	%r15d
	cmpq		$256, %r14
	jb		.Lss256_tail

	vmovdqu64	OFF256_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF256_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF256_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29

	AES4_256_R0
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	AES4_256_ROUND	%zmm\rk
	.endr
	AES4_256_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14

.p2align 4
.Lss256_loop:
	cmpq		$256, %r14
	jb		.Lss256_drain

	AES4_256_R0

	GHASH256_REG_INIT	%zmm11, %zmm26, 0
	AES4_256_ROUND		%zmm1

	GHASH256_REG_ADD	%zmm12, %zmm27, 64
	AES4_256_ROUND		%zmm2

	GHASH256_REG_ADD	%zmm13, %zmm28, 128
	AES4_256_ROUND		%zmm3

	GHASH256_REG_ADD	%zmm14, %zmm29, 192
	AES4_256_ROUND		%zmm4

	AES4_256_ROUND		%zmm5
	CLMUL256_FINISH_K
	AES4_256_ROUND		%zmm6
	AES4_256_ROUND		%zmm7
	AES4_256_ROUND		%zmm8
	AES4_256_ROUND		%zmm9
	AES4_256_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Lss256_loop

.Lss256_drain:
	cmpq		$128, %r14
	ja		.Lss256_drain_plain
	cmpq		$64, %r14
	jbe		.Lss256_drain_plain
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%xmm0, %xmm20, %xmm20

	GHASH256_REG_INIT	%zmm11, %zmm26, 0
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%zmm1, %zmm18, %zmm18
	vaesenc		%xmm1, %xmm20, %xmm20
	GHASH256_REG_ADD	%zmm12, %zmm27, 64
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%zmm2, %zmm18, %zmm18
	vaesenc		%xmm2, %xmm20, %xmm20
	GHASH256_REG_ADD	%zmm13, %zmm28, 128
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%zmm3, %zmm18, %zmm18
	vaesenc		%xmm3, %xmm20, %xmm20
	GHASH256_REG_ADD	%zmm14, %zmm29, 192
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%zmm4, %zmm18, %zmm18
	vaesenc		%xmm4, %xmm20, %xmm20
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%zmm5, %zmm18, %zmm18
	vaesenc		%xmm5, %xmm20, %xmm20
	CLMUL256_FINISH_K
	.irp rk, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%zmm31, %zmm18, %zmm18
	vaesenc		%xmm31, %xmm20, %xmm20
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%zmm31, %zmm18, %zmm18
	vaesenclast	%xmm31, %xmm20, %xmm20
	jmp		.Lss256_t128_emit

.Lss256_drain_plain:
	GHASH256_REG_INIT	%zmm11, %zmm26, 0
	GHASH256_REG_ADD	%zmm12, %zmm27, 64
	GHASH256_REG_ADD	%zmm13, %zmm28, 128
	GHASH256_REG_ADD	%zmm14, %zmm29, 192
	CLMUL256_FINISH_K

.Lss256_tail:
	cmpq		$64, %r14
	jne		.Lss256_tail_gen
	vpshufb		%zmm25, %zmm16, %zmm17
	vpxord		%zmm0, %zmm17, %zmm17
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm30
	vaesenclast	%zmm30, %zmm17, %zmm17
	vpxord		0(%r12), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_REG_INIT	%zmm17, %zmm29, 192
	CLMUL256_FINISH_K
	jmp		.Lss256_finish

.Lss256_tail_gen:
	cmpq		$128, %r14
	ja		.Lss256_tail_slow
	cmpq		$64, %r14
	jbe		.Lss256_tail_slow
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%xmm0, %xmm20, %xmm20
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%zmm31, %zmm18, %zmm18
	vaesenc		%xmm31, %xmm20, %xmm20
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%zmm31, %zmm18, %zmm18
	vaesenclast	%xmm31, %xmm20, %xmm20
.Lss256_t128_emit:
	vpxord		0(%r12), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_REG_INIT	%zmm17, %zmm29, 192
	CLMUL256_FINISH_K
	leaq		64(%r12), %r8
	leaq		64(%r13), %r10
	movq		%r14, %r9
	subq		$64, %r9
	cmpq		$49, %r9
	jb		.Lss256_t128_lanes
	movq		$-1, %rax
	movl		$64, %ecx
	subl		%r9d, %ecx
	shrq		%cl, %rax
	kmovq		%rax, %k1
	vmovdqu8	0(%r8), %zmm30{%k1}{z}
	vpxord		%zmm30, %zmm18, %zmm18
	vmovdqu8	%zmm18, 0(%r10){%k1}
	vmovdqu8	%zmm18, %zmm18{%k1}{z}
	vpshufb		%zmm24, %zmm18, %zmm18
	GHASH256_REG_INIT	%zmm18, %zmm29, 192
	CLMUL256_FINISH_K
	jmp		.Lss256_t128_done

.Lss256_t128_lanes:
	xorl		%ecx, %ecx
	cmpq		$16, %r9
	jb		.Lss256_t128_p0
	vpxord		0(%r8), %xmm18, %xmm30
	vmovdqu32	%xmm30, 0(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss256_t128_done

	vextracti32x4	$1, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss256_t128_p1
	vpxord		16(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 16(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss256_t128_done

	vextracti32x4	$2, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss256_t128_p1
	vpxord		32(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 32(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss256_t128_done

	vextracti32x4	$3, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss256_t128_p1
	vpxord		48(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 48(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	jmp		.Lss256_t128_done

.Lss256_t128_p0:
	vmovdqa32	%xmm18, %xmm19
.Lss256_t128_p1:
	vpxord		%xmm30, %xmm30, %xmm30
	vmovdqa32	%xmm30, STK_TMP(%rbp)
	xorl		%r11d, %r11d
.Lss256_t128_bl:
	movzbl		(%r8, %rcx), %eax
	vpextrb		$0, %xmm19, %esi
	xorb		%sil, %al
	vpsrldq		$1, %xmm19, %xmm19
	movb		%al, (%r10, %rcx)
	movb		%al, STK_TMP(%rbp, %r11)
	incq		%rcx
	incq		%r11
	cmpq		%r9, %r11
	jb		.Lss256_t128_bl
	vmovdqa32	STK_TMP(%rbp), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
.Lss256_t128_done:
	cmpq		$0, STK_SP_TAIL_LEN(%rbp)
	jne		.Lss256_finish
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Lss256_tail_slow:
	movq		%r13, STK_TAIL_OUT(%rbp)
	movq		%r14, STK_TAIL_REM(%rbp)
	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		%r15d, %eax
	call		.Lgcm256_ctr_run
	movq		STK_TAIL_OUT(%rbp), %r8
	movq		STK_TAIL_REM(%rbp), %r9
	call		.Lgcm256_ghash_buf

.Lss256_finish:
	movq		STK_SP_TAIL_LEN(%rbp), %r9
	testq		%r9, %r9
	jz		.Lss256_fin_lens
	movq		STK_SP_TAIL_OUT(%rbp), %r10
	movq		STK_SP_TAIL_COPY(%rbp), %rcx
	testq		%rcx, %rcx
	jz		.Lss256_ft_nocopy
	xorl		%eax, %eax
.Lss256_ft_cp:
	movzbl		STK_SP_TAIL_BLK(%rbp, %rax), %edx
	movb		%dl, (%r10, %rax)
	incq		%rax
	cmpq		%rcx, %rax
	jb		.Lss256_ft_cp
.Lss256_ft_nocopy:
	movl		STK_SP_TAIL_CTR(%rbp), %r15d
	cmpq		$16, %r9
	ja		.Lss256_ft_long
	/* Fast path: 1..16 trailing bytes (TLS 1.3 inner_type trailer is 1 byte!) */
	AES1_256_CTR	%r15d
	vpxord		%xmm29, %xmm29, %xmm29
	vmovdqa32	%xmm29, STK_TMP(%rbp)
	xorl		%ecx, %ecx
.Lss256_ft_xor:
	movzbl		(%r10, %rcx), %eax
	vpextrb		$0, %xmm30, %edx
	xorb		%dl, %al
	vpsrldq		$1, %xmm30, %xmm30
	movb		%al, (%r10, %rcx)
	movb		%al, STK_TMP(%rbp, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lss256_ft_xor
	vmovdqa32	STK_TMP(%rbp), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	jmp		.Lss256_fin_lens
.Lss256_ft_long:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF256_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	movq		%r10, %r8
	movl		%r15d, %eax
	movq		%r10, STK_TAIL_OUT(%rbp)
	movq		%r9, STK_TAIL_REM(%rbp)
	call		.Lgcm256_ctr_run
	movq		STK_TAIL_OUT(%rbp), %r8
	movq		STK_TAIL_REM(%rbp), %r9
	call		.Lgcm256_ghash_buf
.Lss256_fin_lens:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_256_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

.p2align 4
.Lgcm256_open_stitched:
	cmpq		$4096, %r14
	jb		.Los256_start256

	call		.Lgcm256_build_hp64_sh
	vmovdqa32	%xmm15, %xmm26			/* Y in low 128b, upper 384b zero */

	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm11
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm12
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm13
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm14
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm23
	vmovdqa64	.Lgcm256_ord(%rip), %zmm24
	vmovdqa32	STK_J0(%rbp), %xmm29
	vpinsrd		$3, %r15d, %xmm29, %xmm25
	vshufi32x4	$0x00, %zmm25, %zmm25, %zmm25
	vpaddd		.Lgcm256_idx0123(%rip), %zmm25, %zmm25

.p2align 4
.Los256_1024_loop:
	cmpq		$1024, %r14
	jb		.Los256_1024_done

	/* Chunk A (512 B): H^64..H^33_s (no reduction, ALL 15 rk resident!) */
	prefetcht0	512(%r12)
	AES8_256_R0
	OPEN256_R_GHASH_INIT	%zmm1, %r12, 0,   STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	OPEN256_R_GHASH_ADD	%zmm2, %r12, 64,  STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	OPEN256_R_GHASH_ADD	%zmm3, %r12, 128, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	OPEN256_R_GHASH_ADD	%zmm4, %r12, 192, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	OPEN256_R_GHASH_ADD	%zmm5, %r12, 256, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	OPEN256_R_GHASH_ADD	%zmm6, %r12, 320, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	OPEN256_R_GHASH_ADD	%zmm7, %r12, 384, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	OPEN256_R_GHASH_ADD	%zmm8, %r12, 448, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	.irp rk, 9, 10, 11, 12, 13
	AES8_256_ROUND		%zmm\rk
	.endr
	AES8_256_LAST		%zmm14
	AES8_256_OPEN_EMIT

	/* Chunk B (512 B): H^32..H^1_s + shift-free reduction interleaved across rounds 9..13! */
	prefetcht0	512(%r12)
	AES8_256_R0
	OPEN256_R_GHASH_ADD	%zmm1, %r12, 0,   STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	OPEN256_R_GHASH_ADD	%zmm2, %r12, 64,  STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	OPEN256_R_GHASH_ADD	%zmm3, %r12, 128, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	OPEN256_R_GHASH_ADD	%zmm4, %r12, 192, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	OPEN256_R_GHASH_ADD	%zmm5, %r12, 256, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	OPEN256_R_GHASH_ADD	%zmm6, %r12, 320, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	OPEN256_R_GHASH_ADD	%zmm7, %r12, 384, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	OPEN256_R_GHASH_ADD	%zmm8, %r12, 448, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)

	AES8_256_ROUND		%zmm9
	vextracti64x4		$1, %zmm26, %ymm29
	vpxord			%ymm26, %ymm29, %ymm26
	vextracti64x4		$1, %zmm28, %ymm29
	vpxord			%ymm28, %ymm29, %ymm28
	vextracti64x4		$1, %zmm27, %ymm29
	vpxord			%ymm27, %ymm29, %ymm27

	AES8_256_ROUND		%zmm10
	vextracti32x4		$1, %ymm26, %xmm29
	vpxord			%xmm26, %xmm29, %xmm26
	vextracti32x4		$1, %ymm28, %xmm29
	vpxord			%xmm28, %xmm29, %xmm28
	vextracti32x4		$1, %ymm27, %xmm29
	vpxord			%xmm27, %xmm29, %xmm27
	vpternlogd		$0x96, %xmm28, %xmm26, %xmm27
	vpslldq			$8, %xmm27, %xmm29
	vpsrldq			$8, %xmm27, %xmm30
	vpxord			%xmm29, %xmm26, %xmm26
	vpxord			%xmm30, %xmm28, %xmm28

	AES8_256_ROUND		%zmm11
	vmovdqa32		.Lgcm256_poly(%rip), %xmm30
	vpclmulqdq		$0x10, %xmm30, %xmm26, %xmm29
	vpshufd			$0x4e, %xmm26, %xmm26
	vpxord			%xmm29, %xmm26, %xmm26

	AES8_256_ROUND		%zmm12
	vpclmulqdq		$0x10, %xmm30, %xmm26, %xmm29
	vpshufd			$0x4e, %xmm26, %xmm26
	vpternlogd		$0x96, %xmm29, %xmm28, %xmm26

	AES8_256_ROUND		%zmm13
	AES8_256_LAST		%zmm14
	AES8_256_OPEN_EMIT
	jmp			.Los256_1024_loop

.Los256_1024_done:
	vmovdqa32	%xmm26, %xmm15
	testq		%r14, %r14
	jz		.Los256_1024_finish_zero
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	jmp		.Los256_start256

.Los256_1024_finish_zero:
	vmovdqa32	.Lgcm256_bswap(%rip), %xmm24
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_256_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

.Los256_start256:
	LOAD_CTR256	%r15d
	cmpq		$256, %r14
	jb		.Los256_tail

	vmovdqu64	OFF256_HP_REV+0(%rdi),   %zmm11
	vmovdqu64	OFF256_HP_REV+64(%rdi),  %zmm12
	vmovdqu64	OFF256_HP_REV+128(%rdi), %zmm13
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm14

.p2align 4
.Los256_loop:
	cmpq		$256, %r14
	jb		.Los256_tail

	AES4_256_R0

	GHASH256_MEM_INIT	%r12, 0,   %zmm11, 0,   1
	AES4_256_ROUND		%zmm1

	GHASH256_MEM_ADD_OPEN	%r12, 64,  %zmm12, 64
	AES4_256_ROUND		%zmm2

	GHASH256_MEM_ADD_OPEN	%r12, 128, %zmm13, 128
	AES4_256_ROUND		%zmm3

	GHASH256_MEM_ADD_OPEN	%r12, 192, %zmm14, 192
	AES4_256_ROUND		%zmm4

	AES4_256_ROUND		%zmm5
	CLMUL256_FINISH_K
	AES4_256_ROUND		%zmm6
	AES4_256_ROUND		%zmm7
	AES4_256_ROUND		%zmm8
	AES4_256_ROUND		%zmm9
	AES4_256_XOR_STORE	%r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Los256_loop

.Los256_tail:
	/* Fast overlapped 1-ZMM (64B) tail for open() (zero STLF, in-place safe). */
	cmpq		$64, %r14
	jne		.Los256_tail_128
	vmovdqu64	0(%r12), %zmm26
	vpshufb		%zmm24, %zmm26, %zmm28
	vpshufb		%zmm25, %zmm16, %zmm17
	vpxord		%zmm0, %zmm17, %zmm17
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_REG_INIT	%zmm28, %zmm29, 192
	.irp rk, 1, 2, 3, 4, 5
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	CLMUL256_FINISH_K
	.irp rk, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vaesenc		%zmm30, %zmm17, %zmm17
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm30
	vaesenclast	%zmm30, %zmm17, %zmm17
	vpxord		%zmm26, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	jmp		.Los256_fin_lens

.Los256_tail_128:
	/* Fast overlapped 2-ZMM (65..128B) tail for open() (covers 1400B QUIC tail = 120B!). */
	cmpq		$128, %r14
	ja		.Los256_tail_slow
	cmpq		$64, %r14
	jbe		.Los256_tail_slow
	movq		%r14, %r9
	subq		$64, %r9
	movl		$64, %ecx
	subl		%r9d, %ecx
	movq		$-1, %rax
	shrq		%cl, %rax
	kmovq		%rax, %k2
	vmovdqu64	0(%r12), %zmm26
	vmovdqu8	64(%r12), %zmm27{%k2}{z}
	vpshufb		%zmm24, %zmm26, %zmm28
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm256_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%xmm0, %xmm20, %xmm20
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_REG_INIT	%zmm28, %zmm29, 192
	.irp rk, 1, 2, 3, 4
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	CLMUL256_FINISH_K
	cmpq		$49, %r9
	jb		.Los256_t128_short
	vpshufb		%zmm24, %zmm27, %zmm28
	GHASH256_REG_INIT	%zmm28, %zmm29, 192
	.irp rk, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	CLMUL256_FINISH_K
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%zmm31, %zmm18, %zmm18
	vaesenc		%xmm31, %xmm20, %xmm20
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%zmm31, %zmm18, %zmm18
	vaesenclast	%xmm31, %xmm20, %xmm20
	vpxord		%zmm26, %zmm17, %zmm17
	vpxord		%zmm27, %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r13)
	vmovdqu8	%zmm18, 64(%r13){%k2}
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Los256_t128_short:
	.irp rk, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%zmm31, %zmm18, %zmm18
	vaesenc		%xmm31, %xmm20, %xmm20
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%zmm30, %zmm18, %zmm18
	vaesenc		%xmm30, %xmm20, %xmm20
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%zmm31, %zmm18, %zmm18
	vaesenclast	%xmm31, %xmm20, %xmm20
	vpxord		%zmm26, %zmm17, %zmm17
	vpxord		%zmm27, %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r13)
	vmovdqu8	%zmm18, 64(%r13){%k2}
	vpshufb		%xmm24, %xmm27, %xmm30
	GF256_MUL_H1_ADD_Y
	cmpq		$16, %r9
	jbe		.Los256_t128_fin_ej0
	vextracti32x4	$1, %zmm27, %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	cmpq		$32, %r9
	jbe		.Los256_t128_fin_ej0
	vextracti32x4	$2, %zmm27, %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
.Los256_t128_fin_ej0:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Los256_tail_slow:
	movq		%r12, %r8
	movq		%r14, %r9
	call		.Lgcm256_ghash_buf
	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		%r15d, %eax
	call		.Lgcm256_ctr_run

.Los256_fin_lens:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_256_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

/*
 * void hw_gcm256_vaes512_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                 const uint8_t *aad, size_t aad_len,
 *                                 const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 4
.globl hw_gcm256_vaes512_seal_asm
.type hw_gcm256_vaes512_seal_asm, @function
hw_gcm256_vaes512_seal_asm:
	/* Leaf fast path for len == 64 && aad_len <= 16: zero stack frame, overlaps J0
	 * encryption and AAD GHASH with the 4-block 14-round AES pipeline. */
	cmpq		$64, %r9
	jne		.Lseal256_gen
	cmpq		$16, %rcx
	ja		.Lseal256_gen
	movq		8(%rsp), %r10			/* out */
	vmovq		0(%rsi), %xmm16
	vpinsrd		$2, 8(%rsi), %xmm16, %xmm16
	movl		$1, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm19
	movl		$2, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm256_idx0123(%rip), %zmm16, %zmm16
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	vpshufb		%zmm25, %zmm16, %zmm17
	vpshufb		%xmm25, %xmm19, %xmm19
	vpxord		%xmm15, %xmm15, %xmm15
	testq		%rcx, %rcx
	jz		.Ls256_64_no_aad
	cmpq		$16, %rcx
	jne		.Ls256_64_part_aad
	vmovdqu32	0(%rdx), %xmm30
	jmp		.Ls256_64_aad_ready
.Ls256_64_part_aad:
	movl		$1, %eax
	movq		%rcx, %r11
	shll		%cl, %eax
	movq		%r11, %rcx
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%rdx), %xmm30{%k1}{z}
.Ls256_64_aad_ready:
	vpshufb		%xmm24, %xmm30, %xmm30
.Ls256_64_no_aad:
	vmovdqu64	0(%r8), %zmm18
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF256_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%xmm0, %xmm19, %xmm19
	testq		%rcx, %rcx
	jz		.Ls256_64_rounds_no_aad
	GF256_MUL_H1_ADD_Y
.Ls256_64_rounds_no_aad:
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%xmm\rk, %xmm19, %xmm19
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%xmm30, %xmm19, %xmm19
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%xmm31, %xmm19, %xmm19
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%xmm30, %xmm19, %xmm19
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%xmm31, %xmm19, %xmm19
	vpxord		%zmm18, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29
	GHASH256_REG_INIT	%zmm17, %zmm29, 192
	CLMUL256_FINISH_K
	movl		$512, %eax
	vmovq		%rax, %xmm30
	shlq		$3, %rcx
	vpinsrq		$1, %rcx, %xmm30, %xmm30
	GF256_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm19, %xmm15, %xmm15
	vmovdqu32	%xmm15, 64(%r10)
	vzeroupper
	ret

.Lseal256_gen:
	GCM256_ENTER
	movq		56(%rax), %r13
	movq		%r8, %r12
	movq		%r9, %r14
	movq		%rdx, %rbx
	movq		%rcx, %r15
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	LOAD_KEYS256_AND_J0

	movq		%r14, %r10
	shlq		$3, %r10
	movq		%r15, %r11
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lgcm256_ghash_buf

	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movl		$2, %r15d
	call		.Lgcm256_seal_stitched

	movq		STK_ORIG_OUT(%rbp), %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	vmovdqu32	%xmm30, (%r13, %r14)
	GCM256_LEAVE_AVX
.size hw_gcm256_vaes512_seal_asm, .-hw_gcm256_vaes512_seal_asm

/*
 * int hw_gcm256_vaes512_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                const uint8_t *aad, size_t aad_len,
 *                                const uint8_t *in, size_t len, uint8_t *out);
 * Note: len excludes the 16-byte tag (caller strips tag length).
 */
.p2align 4
.globl hw_gcm256_vaes512_open_asm
.type hw_gcm256_vaes512_open_asm, @function
hw_gcm256_vaes512_open_asm:
	/* Leaf fast path for len == 64 && aad_len <= 16: zero stack frame, overlaps J0
	 * encryption, AAD/CT/length GHASH, and the 4-block 14-round AES pipeline. */
	cmpq		$64, %r9
	jne		.Lopen256_gen
	cmpq		$16, %rcx
	ja		.Lopen256_gen
	movq		8(%rsp), %r10			/* out */
	vmovq		0(%rsi), %xmm16
	vpinsrd		$2, 8(%rsi), %xmm16, %xmm16
	movl		$1, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm19
	movl		$2, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm256_idx0123(%rip), %zmm16, %zmm16
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25
	vpshufb		%zmm25, %zmm16, %zmm17
	vpshufb		%xmm25, %xmm19, %xmm19
	vmovdqu64	0(%r8), %zmm18
	vmovdqu32	64(%r8), %xmm28
	vpxord		%xmm15, %xmm15, %xmm15
	testq		%rcx, %rcx
	jz		.Lo256_64_no_aad
	cmpq		$16, %rcx
	jne		.Lo256_64_part_aad
	vmovdqu32	0(%rdx), %xmm30
	jmp		.Lo256_64_aad_ready
.Lo256_64_part_aad:
	movl		$1, %eax
	movq		%rcx, %r11
	shll		%cl, %eax
	movq		%r11, %rcx
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%rdx), %xmm30{%k1}{z}
.Lo256_64_aad_ready:
	vpshufb		%xmm24, %xmm30, %xmm30
.Lo256_64_no_aad:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF256_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%xmm0, %xmm19, %xmm19
	testq		%rcx, %rcx
	jz		.Lo256_64_ct_ghash
	GF256_MUL_H1_ADD_Y
.Lo256_64_ct_ghash:
	vpshufb		%zmm24, %zmm18, %zmm20
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm26
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%xmm1, %xmm19, %xmm19
	GHASH256_REG_INIT	%zmm20, %zmm26, 192
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%xmm2, %xmm19, %xmm19
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%xmm3, %xmm19, %xmm19
	CLMUL256_FINISH_K
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%xmm4, %xmm19, %xmm19
	movl		$512, %eax
	vmovq		%rax, %xmm30
	shlq		$3, %rcx
	vpinsrq		$1, %rcx, %xmm30, %xmm30
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%xmm5, %xmm19, %xmm19
	GF256_MUL_H1_ADD_Y
	vaesenc		%zmm6, %zmm17, %zmm17
	vaesenc		%xmm6, %xmm19, %xmm19
	vpshufb		%xmm24, %xmm15, %xmm15
	.irp rk, 7, 8, 9, 10
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%xmm\rk, %xmm19, %xmm19
	.endr
	vbroadcasti32x4	OFF256_RK_SW+176(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+192(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%xmm30, %xmm19, %xmm19
	vaesenc		%zmm31, %zmm17, %zmm17
	vaesenc		%xmm31, %xmm19, %xmm19
	vbroadcasti32x4	OFF256_RK_SW+208(%rdi), %zmm30
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	vaesenc		%zmm30, %zmm17, %zmm17
	vaesenc		%xmm30, %xmm19, %xmm19
	vaesenclast	%zmm31, %zmm17, %zmm17
	vaesenclast	%xmm31, %xmm19, %xmm19
	vpxord		%xmm19, %xmm15, %xmm15
	vpxord		%xmm28, %xmm15, %xmm15
	vptestmd	%xmm15, %xmm15, %k1
	kmovb		%k1, %eax
	testl		%eax, %eax
	jnz		.Lo256_64_fail
	vpxord		%zmm18, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	xorl		%eax, %eax
	vzeroupper
	ret
.Lo256_64_fail:
	vpxord		%zmm0, %zmm0, %zmm0
	vmovdqu64	%zmm0, 0(%r10)
	movl		$-1, %eax
	vzeroupper
	ret

.Lopen256_gen:
	GCM256_ENTER
	movq		56(%rax), %r13
	movq		%r8, %r12
	movq		%r9, %r14
	movq		%rdx, %rbx
	movq		%rcx, %r15
	movq		%r12, STK_ORIG_IN(%rbp)
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	LOAD_KEYS256_AND_J0

	movq		%r14, %r10
	shlq		$3, %r10
	movq		%r15, %r11
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lgcm256_ghash_buf

	movl		$2, %r15d
	call		.Lgcm256_open_stitched

	movq		STK_ORIG_IN(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %rcx
	vpxord		(%r8, %rcx), %xmm30, %xmm30
	vptestmd	%xmm30, %xmm30, %k1
	kmovb		%k1, %eax
	testl		%eax, %eax
	jz		.Lopen256_ok

	testq		%rcx, %rcx
	jz		.Lopen256_fail
	pushq		%rdi
	movq		STK_ORIG_OUT(%rbp), %rdi
	xorl		%eax, %eax
	rep		stosb
	popq		%rdi
.Lopen256_fail:
	movl		$-1, %eax
	GCM256_LEAVE_AVX

.Lopen256_ok:
	xorl		%eax, %eax
	GCM256_LEAVE_AVX
.size hw_gcm256_vaes512_open_asm, .-hw_gcm256_vaes512_open_asm

/*
 * void hw_gcm256_vaes512_seal_pieces_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                        const uint8_t *aad, size_t aad_len,
 *                                        uint8_t *out, size_t len,
 *                                        const hw_aead_piece *pieces, size_t npieces);
 */
.p2align 4
.globl hw_gcm256_vaes512_seal_pieces_asm
.type hw_gcm256_vaes512_seal_pieces_asm, @function
hw_gcm256_vaes512_seal_pieces_asm:
	GCM256_ENTER
	movq		56(%rax), %r12
	movq		64(%rax), %r15
	movq		%rdx, STK_AAD(%rbp)
	movq		%rcx, STK_AAD_LEN(%rbp)
	movq		%r8, STK_ORIG_OUT(%rbp)
	movq		%r9, STK_ORIG_LEN(%rbp)
	movq		%r12, STK_ORIG_IN(%rbp)
	movq		%r15, STK_NPIECES(%rbp)

	LOAD_KEYS256_AND_J0

	movq		STK_ORIG_LEN(%rbp), %r14
	movq		STK_AAD_LEN(%rbp), %r11
	movq		%r14, %r10
	shlq		$3, %r10
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	testq		%r15, %r15
	jnz		.Lsp256_check1
	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm256_ghash_buf
	movq		STK_ORIG_OUT(%rbp), %r12
	movq		%r12, %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movl		$2, %r15d
	call		.Lgcm256_seal_stitched
	jmp		.Lsp256_store_tag

.Lsp256_check1:
	/* Fast path 1: any 1-piece layout with at + plen <= len (covers BOTH QUIC 1-RTT
	 * [hdr, piece] AND TLS 1.3 record [piece, inner_type trailer]!). */
	cmpq		$1, %r15
	jne		.Lsp256_general
	cmpq		$64, %r14
	jb		.Lsp256_general
	movq		0(%r12), %r13
	movq		8(%r12), %rax
	leaq		(%r13, %rax), %rcx
	cmpq		%r14, %rcx
	ja		.Lsp256_general
	leaq		15(%r13), %rbx
	andq		$-16, %rbx		/* head = (at + 15) & -16 */
	movq		%rcx, %r8
	andq		$-16, %r8		/* body_end = end & -16 */
	cmpq		%r8, %rbx
	jae		.Lsp256_general
	movq		%r8, %r9
	subq		%rbx, %r9		/* body_len = body_end - head */
	cmpq		$64, %r9
	jb		.Lsp256_general

	movq		%r14, %r11
	subq		%r8, %r11		/* tail_len = len - body_end */
	movq		%r11, STK_SP_TAIL_LEN(%rbp)
	movq		STK_ORIG_OUT(%rbp), %r10
	leaq		(%r10, %r8), %r11
	movq		%r11, STK_SP_TAIL_OUT(%rbp)
	movq		%r8, %r11
	shrq		$4, %r11
	addl		$2, %r11d
	movl		%r11d, STK_SP_TAIL_CTR(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)
	movq		%r9, STK_NPIECES(%rbp)

	movq		16(%r12), %r12
	movq		%rcx, %r11
	subq		%r8, %r11		/* tail_copy = end - body_end (0..15) */
	movq		%r11, STK_SP_TAIL_COPY(%rbp)
	testq		%r11, %r11
	jz		.Lsp256_1_notailcp
	movq		%r8, %rdx
	subq		%r13, %rdx
	xorl		%eax, %eax
.Lsp256_1_tailcp:
	leaq		(%rdx, %rax), %r9
	movzbl		(%r12, %r9), %ecx
	movb		%cl, STK_SP_TAIL_BLK(%rbp, %rax)
	incq		%rax
	cmpq		%r11, %rax
	jb		.Lsp256_1_tailcp
.Lsp256_1_notailcp:
	movq		%rbx, %rcx
	subq		%r13, %rcx		/* head_copy = head - at (0..15) */
	jz		.Lsp256_1_nocopy
	xorl		%eax, %eax
.Lsp256_1_copy:
	movzbl		(%r12, %rax), %edx
	addq		%r13, %rax
	movb		%dl, (%r10, %rax)
	subq		%r13, %rax
	incq		%rax
	cmpq		%rcx, %rax
	jb		.Lsp256_1_copy
.Lsp256_1_nocopy:
	addq		%rcx, %r12
	movq		%rbx, STK_PIECES_CUR(%rbp)
	movq		%r12, STK_TAIL_REM(%rbp)

	testq		%rbx, %rbx
	jz		.Lsp256_1_ghash
	movq		%r10, %r8
	movq		%rbx, %r9
	movl		$2, %eax
	call		.Lgcm256_ctr_run

.Lsp256_1_ghash:
	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm256_ghash_buf
	movq		STK_PIECES_CUR(%rbp), %rbx
	testq		%rbx, %rbx
	jz		.Lsp256_1_stitch
	movq		STK_ORIG_OUT(%rbp), %r8
	movq		%rbx, %r9
	call		.Lgcm256_ghash_buf

.Lsp256_1_stitch:
	movq		STK_TAIL_REM(%rbp), %r12
	movq		STK_ORIG_OUT(%rbp), %r13
	addq		%rbx, %r13
	movq		STK_NPIECES(%rbp), %r14
	shrq		$4, %rbx
	leal		2(%rbx), %r15d
	call		.Lgcm256_seal_stitched
	jmp		.Lsp256_store_tag

.Lsp256_general:
	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movq		STK_ORIG_IN(%rbp), %rax
	movq		STK_NPIECES(%rbp), %rcx
	movq		%rax, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)

	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm256_ghash_buf

	movq		STK_ORIG_OUT(%rbp), %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	xorq		%rbx, %rbx
	movl		$2, %r15d

	cmpq		$4096, %r14
	jb		.Lspg256_small

	/* 8-way VAES-512 scatter-gather path (len >= 4096) */
	call		.Lgcm256_build_hp32
	vmovdqa32	%xmm15, STK_Y(%rbp)
	vpxord		%zmm29, %zmm29, %zmm29
	vmovdqu32	%xmm29, STK_Y+16(%rbp)
	vmovdqu64	%ymm29, STK_Y+32(%rbp)
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm20
	vmovdqa64	.Lgcm256_ord(%rip), %zmm21
	vbroadcasti32x4	OFF256_RK_SW+0(%rdi),  %zmm22
	vbroadcasti32x4	OFF256_RK_SW+16(%rdi), %zmm23
	vbroadcasti32x4	OFF256_RK_SW+32(%rdi), %zmm24
	vbroadcasti32x4	OFF256_RK_SW+48(%rdi), %zmm25
	vbroadcasti32x4	OFF256_RK_SW+64(%rdi), %zmm26
	vbroadcasti32x4	OFF256_RK_SW+80(%rdi), %zmm27
	vbroadcasti32x4	OFF256_RK_SW+96(%rdi), %zmm28
	vmovdqa32	STK_J0(%rbp), %xmm29
	vpinsrd		$3, %r15d, %xmm29, %xmm19
	vshufi32x4	$0x00, %zmm19, %zmm19, %zmm19
	vpaddd		.Lgcm256_idx0123(%rip), %zmm19, %zmm19

	AES8_REG_R0
	AES8_REG_ROUND	%zmm23
	AES8_REG_ROUND	%zmm24
	AES8_REG_ROUND	%zmm25
	AES8_REG_ROUND	%zmm26
	AES8_REG_ROUND	%zmm27
	AES8_REG_ROUND	%zmm28
	.irp off, 112, 128, 144, 160, 176, 192, 208
	vbroadcasti32x4	OFF256_RK_SW+\off(%rdi), %zmm31
	AES8_REG_ROUND	%zmm31
	.endr
	vbroadcasti32x4	OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST	%zmm31
	movl		$512, %r9d
	call		.Lsp256_get_chunk
	vpxord		0(%r12),   %zmm8,  %zmm8
	vpxord		64(%r12),  %zmm9,  %zmm9
	vpxord		128(%r12), %zmm10, %zmm10
	vpxord		192(%r12), %zmm11, %zmm11
	vpxord		256(%r12), %zmm12, %zmm12
	vpxord		320(%r12), %zmm13, %zmm13
	vpxord		384(%r12), %zmm14, %zmm14
	vpxord		448(%r12), %zmm15, %zmm15
	vmovdqu64	%zmm8,  0(%r13)
	vmovdqu64	%zmm9,  64(%r13)
	vmovdqu64	%zmm10, 128(%r13)
	vmovdqu64	%zmm11, 192(%r13)
	vmovdqu64	%zmm12, 256(%r13)
	vmovdqu64	%zmm13, 320(%r13)
	vmovdqu64	%zmm14, 384(%r13)
	vmovdqu64	%zmm15, 448(%r13)
	vpshufb		%zmm20, %zmm8,  %zmm0
	vpshufb		%zmm20, %zmm9,  %zmm1
	vpshufb		%zmm20, %zmm10, %zmm2
	vpshufb		%zmm20, %zmm11, %zmm3
	vpshufb		%zmm20, %zmm12, %zmm4
	vpshufb		%zmm20, %zmm13, %zmm5
	vpshufb		%zmm20, %zmm14, %zmm6
	vpshufb		%zmm20, %zmm15, %zmm7
	addq		$512, %rbx
	addq		$512, %r13
	addl		$32, %r15d
	subq		$512, %r14

.p2align 4
.Lspg256_512_loop:
	cmpq		$512, %r14
	jb		.Lspg256_512_drain

	AES8_REG_R0
	GHASH256_REG512_INIT	%zmm0, STK_HP32+0(%rbp),       STK_HX32+0(%rbp)
	AES8_REG_ROUND		%zmm23
	GHASH256_REG512_ADD	%zmm1, STK_HP32+64(%rbp),      STK_HX32+64(%rbp)
	AES8_REG_ROUND		%zmm24
	GHASH256_REG512_ADD	%zmm2, STK_HP32+128(%rbp),     STK_HX32+128(%rbp)
	AES8_REG_ROUND		%zmm25
	GHASH256_REG512_ADD	%zmm3, STK_HP32+192(%rbp),     STK_HX32+192(%rbp)
	AES8_REG_ROUND		%zmm26
	GHASH256_REG512_ADD	%zmm4, OFF256_HP_REV+0(%rdi),  OFF256_HX_REV+0(%rdi)
	AES8_REG_ROUND		%zmm27
	GHASH256_REG512_ADD	%zmm5, OFF256_HP_REV+64(%rdi), OFF256_HX_REV+64(%rdi)
	AES8_REG_ROUND		%zmm28
	GHASH256_REG512_ADD	%zmm6, OFF256_HP_REV+128(%rdi),OFF256_HX_REV+128(%rdi)
	vbroadcasti32x4		OFF256_RK_SW+112(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	GHASH256_REG512_ADD	%zmm7, OFF256_HP_REV+192(%rdi),OFF256_HX_REV+192(%rdi)
	vbroadcasti32x4		OFF256_RK_SW+128(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	CLMUL256_REG512_FINISH
	vbroadcasti32x4		OFF256_RK_SW+144(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vbroadcasti32x4		OFF256_RK_SW+160(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	vbroadcasti32x4		OFF256_RK_SW+176(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vbroadcasti32x4		OFF256_RK_SW+192(%rdi), %zmm31
	AES8_REG_ROUND		%zmm31
	vbroadcasti32x4		OFF256_RK_SW+208(%rdi), %zmm30
	AES8_REG_ROUND		%zmm30
	vbroadcasti32x4		OFF256_RK_SW+224(%rdi), %zmm31
	AES8_REG_LAST		%zmm31

	movl		$512, %r9d
	call		.Lsp256_get_chunk
	vpxord		0(%r12),   %zmm8,  %zmm8
	vpshufb		%zmm20, %zmm8,  %zmm0
	vmovdqu64	%zmm8,  0(%r13)
	vpxord		64(%r12),  %zmm9,  %zmm9
	vpshufb		%zmm20, %zmm9,  %zmm1
	vmovdqu64	%zmm9,  64(%r13)
	vpxord		128(%r12), %zmm10, %zmm10
	vpshufb		%zmm20, %zmm10, %zmm2
	vmovdqu64	%zmm10, 128(%r13)
	vpxord		192(%r12), %zmm11, %zmm11
	vpshufb		%zmm20, %zmm11, %zmm3
	vmovdqu64	%zmm11, 192(%r13)
	vpxord		256(%r12), %zmm12, %zmm12
	vpshufb		%zmm20, %zmm12, %zmm4
	vmovdqu64	%zmm12, 256(%r13)
	vpxord		320(%r12), %zmm13, %zmm13
	vpshufb		%zmm20, %zmm13, %zmm5
	vmovdqu64	%zmm13, 320(%r13)
	vpxord		384(%r12), %zmm14, %zmm14
	vpshufb		%zmm20, %zmm14, %zmm6
	vmovdqu64	%zmm14, 384(%r13)
	vpxord		448(%r12), %zmm15, %zmm15
	vpshufb		%zmm20, %zmm15, %zmm7
	vmovdqu64	%zmm15, 448(%r13)
	addq		$512, %rbx
	addq		$512, %r13
	addl		$32, %r15d
	subq		$512, %r14
	jmp		.Lspg256_512_loop

.Lspg256_512_drain:
	GHASH256_REG512_INIT	%zmm0, STK_HP32+0(%rbp),       STK_HX32+0(%rbp)
	GHASH256_REG512_ADD	%zmm1, STK_HP32+64(%rbp),      STK_HX32+64(%rbp)
	GHASH256_REG512_ADD	%zmm2, STK_HP32+128(%rbp),     STK_HX32+128(%rbp)
	GHASH256_REG512_ADD	%zmm3, STK_HP32+192(%rbp),     STK_HX32+192(%rbp)
	GHASH256_REG512_ADD	%zmm4, OFF256_HP_REV+0(%rdi),  OFF256_HX_REV+0(%rdi)
	GHASH256_REG512_ADD	%zmm5, OFF256_HP_REV+64(%rdi), OFF256_HX_REV+64(%rdi)
	GHASH256_REG512_ADD	%zmm6, OFF256_HP_REV+128(%rdi),OFF256_HX_REV+128(%rdi)
	GHASH256_REG512_ADD	%zmm7, OFF256_HP_REV+192(%rdi),OFF256_HX_REV+192(%rdi)
	CLMUL256_REG512_FINISH
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF256_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa32	STK_Y(%rbp), %xmm15
	vmovdqa64	.Lgcm256_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm256_ord(%rip), %zmm25

.Lspg256_small:
	LOAD_CTR256	%r15d

	cmpq		$256, %r14
	jae		.Lspg256_256
	testq		%r14, %r14
	jz		.Lspg256_empty
	movq		%r14, %r9
	call		.Lsp256_get_chunk
	call		.Lss256_tail
	jmp		.Lsp256_store_tag

.Lspg256_empty:
	call		.Lss256_fin_lens
	jmp		.Lsp256_store_tag

.Lspg256_256:
	vmovdqu64	OFF256_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF256_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF256_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF256_HP_REV+192(%rdi), %zmm29

	movl		$256, %r9d
	call		.Lsp256_get_chunk
	AES4_256_R0
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	AES4_256_ROUND	%zmm\rk
	.endr
	AES4_256_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %rbx
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14

.p2align 4
.Lspg256_loop:
	cmpq		$256, %r14
	jb		.Lspg256_tail
	movl		$256, %r9d
	call		.Lsp256_get_chunk

	AES4_256_R0

	GHASH256_REG_INIT	%zmm11, %zmm26, 0
	AES4_256_ROUND		%zmm1

	GHASH256_REG_ADD	%zmm12, %zmm27, 64
	AES4_256_ROUND		%zmm2

	GHASH256_REG_ADD	%zmm13, %zmm28, 128
	AES4_256_ROUND		%zmm3

	GHASH256_REG_ADD	%zmm14, %zmm29, 192
	AES4_256_ROUND		%zmm4

	AES4_256_ROUND		%zmm5
	CLMUL256_FINISH_K
	AES4_256_ROUND		%zmm6
	AES4_256_ROUND		%zmm7
	AES4_256_ROUND		%zmm8
	AES4_256_ROUND		%zmm9
	AES4_256_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %rbx
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Lspg256_loop

.Lspg256_tail:
	testq		%r14, %r14
	jz		.Lspg256_drain_zero
	movq		%r14, %r9
	call		.Lsp256_get_chunk
.Lspg256_drain_zero:
	call		.Lss256_drain

.Lsp256_store_tag:
	movq		STK_ORIG_OUT(%rbp), %r10
	movq		STK_ORIG_LEN(%rbp), %r11
	vmovdqu32	%xmm30, (%r10, %r11)
	GCM256_LEAVE_AVX
.size hw_gcm256_vaes512_seal_pieces_asm, .-hw_gcm256_vaes512_seal_pieces_asm

/* ============================================================================
 * Part 2: Pure 128-bit SSE4.1 + SSSE3 + AES-NI + PCLMULQDQ (no AVX required)
 * ============================================================================ */

/* Single-block AES-256 encrypt: in=%xmm0, rk_sw at %rdi, out=%xmm0. Clobbers %xmm1. */
.macro SSE_AES256_BLOCK
	movdqu		OFF256_RK_SW+0(%rdi), %xmm1
	pxor		%xmm1, %xmm0
	.irp off, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208
	movdqu		OFF256_RK_SW+\off(%rdi), %xmm1
	aesenc		%xmm1, %xmm0
	.endr
	movdqu		OFF256_RK_SW+224(%rdi), %xmm1
	aesenclast	%xmm1, %xmm0
.endm

/*
 * void hw_aes256_encrypt_aesni_asm(const uint8_t rk_sw[15*16], const uint8_t in[16],
 *                                  uint8_t out[16]);
 */
.p2align 4
.globl hw_aes256_encrypt_aesni_asm
.type hw_aes256_encrypt_aesni_asm, @function
hw_aes256_encrypt_aesni_asm:
	movdqu		(%rsi), %xmm0
	movdqu		0(%rdi), %xmm1
	pxor		%xmm1, %xmm0
	.irp off, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208
	movdqu		\off(%rdi), %xmm1
	aesenc		%xmm1, %xmm0
	.endr
	movdqu		224(%rdi), %xmm1
	aesenclast	%xmm1, %xmm0
	movdqu		%xmm0, (%rdx)
	ret
.size hw_aes256_encrypt_aesni_asm, .-hw_aes256_encrypt_aesni_asm

/* GF(2^128) multiply: %xmm0 = %xmm0 * %xmm1 (reflected GCM mod x^128+x^7+x^2+x+1).
 * Clobbers: %xmm2..%xmm7. */
.p2align 4
.Lsse_gf_mul:
	movdqa		%xmm0, %xmm2
	movdqa		%xmm0, %xmm3
	pclmulqdq	$0x00, %xmm1, %xmm2		/* lo */
	pclmulqdq	$0x11, %xmm1, %xmm3		/* hi */
	pshufd		$0x4e, %xmm0, %xmm4
	pxor		%xmm0, %xmm4
	pshufd		$0x4e, %xmm1, %xmm5
	pxor		%xmm1, %xmm5
	pclmulqdq	$0x00, %xmm5, %xmm4		/* mid_raw */
	pxor		%xmm2, %xmm4
	pxor		%xmm3, %xmm4			/* mid = mid_raw ^ lo ^ hi */

	movdqa		%xmm4, %xmm5
	pslldq		$8, %xmm4
	psrldq		$8, %xmm5
	pxor		%xmm4, %xmm2			/* lo ^= mid << 64 */
	pxor		%xmm5, %xmm3			/* hi ^= mid >> 64 */

	/* Shift 256-bit (hi:lo) left by 1 bit */
	movdqa		%xmm2, %xmm4
	movdqa		%xmm3, %xmm5
	psrld		$31, %xmm4
	psrld		$31, %xmm5
	pslld		$1, %xmm2
	pslld		$1, %xmm3
	pslldq		$4, %xmm5
	por		%xmm5, %xmm3
	movdqa		%xmm4, %xmm5
	psrldq		$12, %xmm5
	por		%xmm5, %xmm3
	pslldq		$4, %xmm4
	por		%xmm4, %xmm2

	/* Gueron 2-PCLMULQDQ Barrett fold */
	movdqa		.Lgcm256_poly(%rip), %xmm6
	movdqa		%xmm2, %xmm4
	pclmulqdq	$0x10, %xmm6, %xmm4
	pshufd		$0x4e, %xmm2, %xmm2
	pxor		%xmm4, %xmm2
	movdqa		%xmm2, %xmm4
	pclmulqdq	$0x10, %xmm6, %xmm4
	pshufd		$0x4e, %xmm2, %xmm2
	pxor		%xmm4, %xmm2
	pxor		%xmm3, %xmm2
	movdqa		%xmm2, %xmm0
	ret

/*
 * void hw_gcm256_aesni_init_asm(hw_aes256gcm *g);
 * Assumes rk_sw[15*16] is already populated at OFF256_RK_SW(%rdi).
 * Fills H^1..H^16 at OFF256_H1(%rdi), hp_rev at OFF256_HP_REV(%rdi), hx_rev at OFF256_HX_REV(%rdi).
 */
.p2align 4
.globl hw_gcm256_aesni_init_asm
.type hw_gcm256_aesni_init_asm, @function
hw_gcm256_aesni_init_asm:
	pxor		%xmm0, %xmm0
	SSE_AES256_BLOCK
	movdqa		.Lgcm256_bswap(%rip), %xmm8
	pshufb		%xmm8, %xmm0
	movdqa		%xmm0, %xmm9			/* h = H^1 */
	movdqa		%xmm0, %xmm10			/* p = H^1 */
	xorl		%ecx, %ecx
.Linit_loop:
	movdqu		%xmm10, OFF256_H1(%rdi, %rcx)
	movl		$240, %eax
	subl		%ecx, %eax			/* rev_off = (15 - i) * 16 */
	movdqu		%xmm10, OFF256_HP_REV(%rdi, %rax)
	movdqa		%xmm10, %xmm11
	pshufd		$0x4e, %xmm11, %xmm11
	pxor		%xmm10, %xmm11
	movdqu		%xmm11, OFF256_HX_REV(%rdi, %rax)
	addq		$16, %rcx
	cmpq		$256, %rcx
	je		.Linit_done
	movdqa		%xmm10, %xmm0
	movdqa		%xmm9, %xmm1
	call		.Lsse_gf_mul
	movdqa		%xmm0, %xmm10
	jmp		.Linit_loop
.Linit_done:
	ret
.size hw_gcm256_aesni_init_asm, .-hw_gcm256_aesni_init_asm

/* Internal SSE helper: GHASH %r9 bytes at %r8 into %xmm15 (y).
 * Preserves %rdi, %rbp, %xmm14 (bswap mask). Clobbers %xmm0..%xmm7, %r8..%r11. */
.p2align 4
.Lsse_ghash_buf:
.Lsgh_16:
	cmpq		$16, %r9
	jb		.Lsgh_rem
	movdqu		(%r8), %xmm0
	pshufb		%xmm14, %xmm0
	pxor		%xmm15, %xmm0
	movdqu		OFF256_H1(%rdi), %xmm1
	call		.Lsse_gf_mul
	movdqa		%xmm0, %xmm15
	addq		$16, %r8
	subq		$16, %r9
	jmp		.Lsgh_16
.Lsgh_rem:
	testq		%r9, %r9
	jz		.Lsgh_done
	pxor		%xmm0, %xmm0
	movdqa		%xmm0, STK_TMP(%rbp)
	xorl		%r10d, %r10d
.Lsgh_cp:
	movzbl		(%r8, %r10), %r11d
	movb		%r11b, STK_TMP(%rbp, %r10)
	incq		%r10
	cmpq		%r9, %r10
	jb		.Lsgh_cp
	movdqa		STK_TMP(%rbp), %xmm0
	pshufb		%xmm14, %xmm0
	pxor		%xmm15, %xmm0
	movdqu		OFF256_H1(%rdi), %xmm1
	call		.Lsse_gf_mul
	movdqa		%xmm0, %xmm15
.Lsgh_done:
	ret

/* Internal SSE helper: CTR encrypt %r9 bytes from %r8 to %r10 starting at counter %eax.
 * Preserves %rdi, %rbp, %xmm14, %xmm15. */
.p2align 4
.Lsse_ctr_run:
	movl		%eax, %r11d
.Lsctr_16:
	cmpq		$16, %r9
	jb		.Lsctr_rem
	movl		%r11d, %ecx
	bswapl		%ecx
	movdqa		STK_J0(%rbp), %xmm0
	pinsrd		$3, %ecx, %xmm0
	SSE_AES256_BLOCK
	movdqu		(%r8), %xmm2
	pxor		%xmm2, %xmm0
	movdqu		%xmm0, (%r10)
	addq		$16, %r8
	addq		$16, %r10
	incl		%r11d
	subq		$16, %r9
	jmp		.Lsctr_16
.Lsctr_rem:
	testq		%r9, %r9
	jz		.Lsctr_done
	movl		%r11d, %ecx
	bswapl		%ecx
	movdqa		STK_J0(%rbp), %xmm0
	pinsrd		$3, %ecx, %xmm0
	SSE_AES256_BLOCK
	movdqa		%xmm0, STK_TMP(%rbp)
	xorl		%ecx, %ecx
.Lsctr_byte:
	movzbl		(%r8, %rcx), %eax
	xorb		STK_TMP(%rbp, %rcx), %al
	movb		%al, (%r10, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lsctr_byte
	pxor		%xmm0, %xmm0
	movdqa		%xmm0, STK_TMP(%rbp)
.Lsctr_done:
	ret

/* Internal SSE helper: finish GHASH(lens) and XOR E(J0|1) -> %xmm0. */
.p2align 4
.Lsse_finish_tag:
	movdqa		STK_LENS(%rbp), %xmm0
	pxor		%xmm15, %xmm0
	movdqu		OFF256_H1(%rdi), %xmm1
	call		.Lsse_gf_mul
	pshufb		%xmm14, %xmm0
	movdqa		%xmm0, %xmm15
	movl		$0x01000000, %eax		/* be32(1) */
	movdqa		STK_J0(%rbp), %xmm0
	pinsrd		$3, %eax, %xmm0
	SSE_AES256_BLOCK
	pxor		%xmm15, %xmm0
	ret

/*
 * void hw_gcm256_aesni_seal_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                               const uint8_t *aad, size_t aad_len,
 *                               const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 4
.globl hw_gcm256_aesni_seal_asm
.type hw_gcm256_aesni_seal_asm, @function
hw_gcm256_aesni_seal_asm:
	GCM256_ENTER
	movq		56(%rax), %r13		/* out */
	movq		%r8, %r12			/* in */
	movq		%r9, %r14			/* len */
	movq		%rdx, %rbx			/* aad */
	movq		%rcx, %r15			/* aad_len */
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	movq		0(%rsi), %rax
	movl		8(%rsi), %edx
	movq		%rax, STK_J0+0(%rbp)
	movl		%edx, STK_J0+8(%rbp)
	movl		$0, STK_J0+12(%rbp)
	movq		%r14, %rax
	shlq		$3, %rax
	movq		%r15, %rdx
	shlq		$3, %rdx
	movq		%rax, STK_LENS+0(%rbp)
	movq		%rdx, STK_LENS+8(%rbp)
	movdqa		.Lgcm256_bswap(%rip), %xmm14
	pxor		%xmm15, %xmm15

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lsse_ghash_buf

	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		$2, %eax
	call		.Lsse_ctr_run

	movq		STK_ORIG_OUT(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %r9
	call		.Lsse_ghash_buf

	call		.Lsse_finish_tag
	movq		STK_ORIG_OUT(%rbp), %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	movdqu		%xmm0, (%r13, %r14)
	GCM256_LEAVE_SSE
.size hw_gcm256_aesni_seal_asm, .-hw_gcm256_aesni_seal_asm

/*
 * int hw_gcm256_aesni_open_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                              const uint8_t *aad, size_t aad_len,
 *                              const uint8_t *in, size_t len, uint8_t *out);
 * Note: len excludes the 16-byte tag.
 */
.p2align 4
.globl hw_gcm256_aesni_open_asm
.type hw_gcm256_aesni_open_asm, @function
hw_gcm256_aesni_open_asm:
	GCM256_ENTER
	movq		56(%rax), %r13
	movq		%r8, %r12
	movq		%r9, %r14
	movq		%rdx, %rbx
	movq		%rcx, %r15
	movq		%r12, STK_ORIG_IN(%rbp)
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	movq		0(%rsi), %rax
	movl		8(%rsi), %edx
	movq		%rax, STK_J0+0(%rbp)
	movl		%edx, STK_J0+8(%rbp)
	movl		$0, STK_J0+12(%rbp)
	movq		%r14, %rax
	shlq		$3, %rax
	movq		%r15, %rdx
	shlq		$3, %rdx
	movq		%rax, STK_LENS+0(%rbp)
	movq		%rdx, STK_LENS+8(%rbp)
	movdqa		.Lgcm256_bswap(%rip), %xmm14
	pxor		%xmm15, %xmm15

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lsse_ghash_buf

	movq		%r12, %r8
	movq		%r14, %r9
	call		.Lsse_ghash_buf

	call		.Lsse_finish_tag

	movq		STK_ORIG_IN(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %rcx
	movdqu		(%r8, %rcx), %xmm1
	pxor		%xmm1, %xmm0
	ptest		%xmm0, %xmm0
	jz		.Lsse_open_ok

	testq		%rcx, %rcx
	jz		.Lsse_open_fail
	pushq		%rdi
	movq		STK_ORIG_OUT(%rbp), %rdi
	xorl		%eax, %eax
	rep		stosb
	popq		%rdi
.Lsse_open_fail:
	movl		$-1, %eax
	GCM256_LEAVE_SSE

.Lsse_open_ok:
	movq		STK_ORIG_IN(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %r9
	movq		STK_ORIG_OUT(%rbp), %r10
	movl		$2, %eax
	call		.Lsse_ctr_run
	xorl		%eax, %eax
	GCM256_LEAVE_SSE
.size hw_gcm256_aesni_open_asm, .-hw_gcm256_aesni_open_asm

/*
 * void hw_gcm256_aesni_seal_pieces_asm(const hw_aes256gcm *g, const uint8_t nonce[12],
 *                                      const uint8_t *aad, size_t aad_len,
 *                                      uint8_t *out, size_t len,
 *                                      const hw_aead_piece *pieces, size_t npieces);
 */
.p2align 4
.globl hw_gcm256_aesni_seal_pieces_asm
.type hw_gcm256_aesni_seal_pieces_asm, @function
hw_gcm256_aesni_seal_pieces_asm:
	GCM256_ENTER
	movq		56(%rax), %r12		/* pieces */
	movq		64(%rax), %r15		/* npieces */
	movq		%rdx, STK_AAD(%rbp)
	movq		%rcx, STK_AAD_LEN(%rbp)
	movq		%r8, STK_ORIG_OUT(%rbp)
	movq		%r9, STK_ORIG_LEN(%rbp)

	movq		0(%rsi), %rax
	movl		8(%rsi), %edx
	movq		%rax, STK_J0+0(%rbp)
	movl		%edx, STK_J0+8(%rbp)
	movl		$0, STK_J0+12(%rbp)
	movq		%r9, %rax
	shlq		$3, %rax
	movq		%rcx, %rdx
	shlq		$3, %rdx
	movq		%rax, STK_LENS+0(%rbp)
	movq		%rdx, STK_LENS+8(%rbp)
	movdqa		.Lgcm256_bswap(%rip), %xmm14
	pxor		%xmm15, %xmm15

	/* First pass: materialize full ciphertext into out via CTR per gap/piece. */
	movq		%r12, %rsi			/* piece ptr */
	movq		%r15, %rbx			/* remaining pieces */
	xorq		%r13, %r13			/* pos = 0 */
	movq		STK_ORIG_OUT(%rbp), %r14	/* out */
.Lsse_sp_loop:
	testq		%rbx, %rbx
	jz		.Lsse_sp_tail
	movq		0(%rsi), %rax			/* p->at */
	cmpq		%r13, %rax
	jbe		.Lsse_sp_piece
	/* Encrypt gap [pos, p->at) in place in out */
	movq		%rax, %r9
	subq		%r13, %r9
	leaq		(%r14, %r13), %r8
	movq		%r8, %r10
	movq		%r13, %rax
	call		.Lsse_ctr_from_pos
	movq		0(%rsi), %r13
.Lsse_sp_piece:
	/* Encrypt piece [p->at, p->at + p->len) from p->src to out + p->at */
	movq		16(%rsi), %r8
	movq		8(%rsi), %r9
	leaq		(%r14, %r13), %r10
	movq		%r13, %rax
	call		.Lsse_ctr_from_pos
	addq		8(%rsi), %r13
	addq		$24, %rsi
	decq		%rbx
	jmp		.Lsse_sp_loop

.Lsse_sp_tail:
	movq		STK_ORIG_LEN(%rbp), %rax
	cmpq		%r13, %rax
	jbe		.Lsse_sp_ghash
	movq		%rax, %r9
	subq		%r13, %r9
	leaq		(%r14, %r13), %r8
	movq		%r8, %r10
	movq		%r13, %rax
	call		.Lsse_ctr_from_pos

.Lsse_sp_ghash:
	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lsse_ghash_buf
	movq		STK_ORIG_OUT(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %r9
	call		.Lsse_ghash_buf
	call		.Lsse_finish_tag
	movq		STK_ORIG_OUT(%rbp), %r10
	movq		STK_ORIG_LEN(%rbp), %r11
	movdqu		%xmm0, (%r10, %r11)
	GCM256_LEAVE_SSE
.size hw_gcm256_aesni_seal_pieces_asm, .-hw_gcm256_aesni_seal_pieces_asm

/* Helper: CTR encrypt %r9 bytes from %r8 to %r10 starting at byte offset %rax.
 * Handles arbitrary unaligned start offset %rax safely.
 * Preserves %rdi, %rbp, %rsi, %rbx, %r13, %r14, %xmm14, %xmm15. */
.p2align 4
.Lsse_ctr_from_pos:
	testq		%r9, %r9
	jz		.Lcfp_done
	movq		%rax, %rdx
	shrq		$4, %rdx
	addl		$2, %edx			/* block counter n = 2 + pos/16 */
	andl		$15, %eax			/* intra-block offset 0..15 */
	jz		.Lcfp_aligned
	movl		%edx, %ecx
	bswapl		%ecx
	movdqa		STK_J0(%rbp), %xmm0
	pinsrd		$3, %ecx, %xmm0
	SSE_AES256_BLOCK
	movdqa		%xmm0, STK_TMP(%rbp)
	incl		%edx
.Lcfp_head:
	testq		%r9, %r9
	jz		.Lcfp_head_wipe
	cmpl		$16, %eax
	jae		.Lcfp_head_wipe
	movzbl		(%r8), %ecx
	xorb		STK_TMP(%rbp, %rax), %cl
	movb		%cl, (%r10)
	incq		%r8
	incq		%r10
	incq		%rax
	decq		%r9
	jmp		.Lcfp_head
.Lcfp_head_wipe:
	pxor		%xmm0, %xmm0
	movdqa		%xmm0, STK_TMP(%rbp)
.Lcfp_aligned:
	movl		%edx, %eax
	jmp		.Lsse_ctr_run
.Lcfp_done:
	ret

.section .rodata
.p2align 4
.Lgcm256_poly:
	.quad 0, 0xc200000000000000

.p2align 4
.Lgcm256_poly_r:
	.quad 1, 0xc200000000000000

.p2align 6
.Lgcm256_bswap:
	.rept 4
	.byte 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0
	.endr

.p2align 6
.Lgcm256_ord:
	.rept 4
	.byte 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 15, 14, 13, 12
	.endr

.p2align 6
.Lgcm256_idx0123:
	.long 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3

.p2align 6
.Lgcm256_step4:
	.rept 4
	.long 0, 0, 0, 4
	.endr

.p2align 6
.Lgcm256_step8:
	.rept 4
	.long 0, 0, 0, 8
	.endr

.p2align 6
.Lgcm256_step12:
	.rept 4
	.long 0, 0, 0, 12
	.endr

.p2align 6
.Lgcm256_step16:
	.rept 4
	.long 0, 0, 0, 16
	.endr

.p2align 6
.Lgcm256_step20:
	.rept 4
	.long 0, 0, 0, 20
	.endr

.p2align 6
.Lgcm256_step24:
	.rept 4
	.long 0, 0, 0, 24
	.endr

.p2align 6
.Lgcm256_step28:
	.rept 4
	.long 0, 0, 0, 28
	.endr

.p2align 6
.Lgcm256_step32:
	.rept 4
	.long 0, 0, 0, 32
	.endr

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
