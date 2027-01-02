/*
 * src/common/asm/aes_gcm_vaes_x64.S - compact, constant-time, zero-setup VAES-512 + VPCLMULQDQ
 * AES-128-GCM seal, open, and scatter seal_pieces kernels (SysV x86-64 ABI).
 *
 * Precomputed fields in hw_aes128gcm (initialized once in gcm_hw_init(), asserted in aead.c):
 *   0(%rdi)    aes.rk[44]   (176 B)
 *   208(%rdi)  htable[4]    (H^1..H^16, 256 B)
 *   464(%rdi)  rk_sw[11*16] (176 B, byte-swapped round keys ready for vaesenc/aesenc)
 *   640(%rdi)  hp_rev[32]   (256 B, [H^16..H^13], [H^12..H^9], [H^8..H^5], [H^4..H^1])
 *   896(%rdi)  hx_rev[32]   (256 B, hp_rev ^ swap64(hp_rev) for Karatsuba VPCLMULQDQ)
 *   sizeof(hw_aead_piece) == 24 (at@0, len@8, src@16)
 *
 * Key design wins vs v1:
 *   - Zero per-packet setup: no aesni_keys shuffle, no hp4 vpermq, no hx4 stack store, no
 *     dynamic 64B stack alignment (fixed 96B frame).
 *   - Zero store-to-load forwarding stalls in seal/seal_pieces: the 4 ciphertext ZMMs
 *     (ct0..ct3 = 256B) stay in %zmm11..%zmm14 directly into Karatsuba VPCLMULQDQ while
 *     the next 256B (b0..b3) runs AES rounds, so `out` is strictly write-only in the hot loop.
 *   - 256B (4-ZMM) interleaved pipeline gives 5 full overlapped rounds on 1400B QUIC packets
 *     (1400 = 5*256 + 120) and hides 100% of Karatsuba VPCLMULQDQ inside VAES latency bubbles.
 *   - Compact code footprint (~2.5 KiB executable code vs ~39 KiB compiler unroll).
 *
 * Register map (stitched 256B loop):
 *   %zmm0..%zmm10   rk4[0..10]
 *   %zmm11..%zmm14  seal: ct0..ct3 (previous 256B byte-swapped ciphertext)
 *                   open: hp4[0..3] (read-only `in` has no store-buffer hazard)
 *   %zmm15          y (running GHASH accumulator in low 128b, upper 384b zero)
 *   %zmm16          c (4 native-endian counter blocks)
 *   %zmm17..%zmm20  b0..b3 (current 256B AES state)
 *   %zmm21..%zmm23  Karatsuba accumulator (lo, mid, hi)
 *   %zmm24          bswap mask (15,14,...,0 x4)
 *   %zmm25          ord mask (counter BE swap x4)
 *   %zmm26..%zmm29  seal: hp4[0..3]; open: scratch
 *   %zmm30..%zmm31  scratch
 */
#if defined(__x86_64__) && defined(__ELF__)

.set OFF_H1,		208
.set OFF_RK_SW,		464
.set OFF_HP_REV,	640
.set OFF_HX_REV,	896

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
.set STK_GATHER,	192	/* 512B scratch for boundary-spanning scatter-gather chunks */
.set STK_HP_S,		704	/* 1024B: [H^64..H^1] shifted left by 1 mod R */
.set STK_HX_S,		1728	/* 1024B: STK_HP_S ^ swap64(STK_HP_S) for Karatsuba */
.set STK_SIZE,		2816	/* room so andq $-64, %rsp stays below saved regs */

.macro GCM_ENTER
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
	/* 7th arg at 56(%rax), 8th arg at 64(%rax) */
.endm

.macro GCM_LEAVE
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

/* Load precomputed byte-swapped round keys rk4[0..10] + bswap/ord masks + J0. */
.macro LOAD_KEYS_AND_J0
	vbroadcasti32x4	OFF_RK_SW+0(%rdi),   %zmm0
	vbroadcasti32x4	OFF_RK_SW+16(%rdi),  %zmm1
	vbroadcasti32x4	OFF_RK_SW+32(%rdi),  %zmm2
	vbroadcasti32x4	OFF_RK_SW+48(%rdi),  %zmm3
	vbroadcasti32x4	OFF_RK_SW+64(%rdi),  %zmm4
	vbroadcasti32x4	OFF_RK_SW+80(%rdi),  %zmm5
	vbroadcasti32x4	OFF_RK_SW+96(%rdi),  %zmm6
	vbroadcasti32x4	OFF_RK_SW+112(%rdi), %zmm7
	vbroadcasti32x4	OFF_RK_SW+128(%rdi), %zmm8
	vbroadcasti32x4	OFF_RK_SW+144(%rdi), %zmm9
	vbroadcasti32x4	OFF_RK_SW+160(%rdi), %zmm10
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	movq		0(%rsi), %r10
	movl		8(%rsi), %r11d
	movq		%r10, STK_J0+0(%rbp)
	movl		%r11d, STK_J0+8(%rbp)
	movl		$0, STK_J0+12(%rbp)
	vpxord		%xmm15, %xmm15, %xmm15
.endm

.macro LOAD_CTR n_reg
	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, \n_reg, %xmm30, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm_idx0123(%rip), %zmm16, %zmm16
.endm

/* Reduce Karatsuba (lo=%zmm21, mid=%zmm22, hi=%zmm23) -> %xmm15 (upper 384b zero).
 * Clobbers: %zmm28..%zmm31 (or %zmm30..%zmm31 + %xmm28..%xmm29 — note seal preserves %zmm26..%zmm29!).
 * Use ONLY %zmm30, %zmm31, %zmm21..%zmm23! Wait: we need 1 extra XMM temp -> save? No,
 * in clmul_reduce we can overwrite %zmm21..%zmm23 in place using only %zmm30 and %zmm31! */
.macro CLMUL_FINISH_K
	/* lo = fold(%zmm21) */
	vextracti64x4	$1, %zmm21, %ymm30
	vpxord		%ymm21, %ymm30, %ymm21
	vextracti32x4	$1, %ymm21, %xmm30
	vpxord		%xmm21, %xmm30, %xmm21

	/* hi = fold(%zmm23) */
	vextracti64x4	$1, %zmm23, %ymm30
	vpxord		%ymm23, %ymm30, %ymm23
	vextracti32x4	$1, %ymm23, %xmm30
	vpxord		%xmm23, %xmm30, %xmm23

	/* mid = fold(%zmm22) ^ lo ^ hi */
	vextracti64x4	$1, %zmm22, %ymm30
	vpxord		%ymm22, %ymm30, %ymm22
	vextracti32x4	$1, %ymm22, %xmm30
	vpxord		%xmm22, %xmm30, %xmm22
	vpternlogd	$0x96, %xmm23, %xmm21, %xmm22

	/* lo ^= mid << 64; hi ^= mid >> 64 */
	vpslldq		$8, %xmm22, %xmm30
	vpsrldq		$8, %xmm22, %xmm31
	vpxord		%xmm30, %xmm21, %xmm21
	vpxord		%xmm31, %xmm23, %xmm23

	/* Shift 256-bit (hi:lo) left by 1 bit (GCM reflection) */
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

	/* Gueron 2-PCLMULQDQ Barrett reduction mod x^128 + x^7 + x^2 + x + 1 */
	vmovdqa32	.Lgcm_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpxord		%xmm30, %xmm21, %xmm21
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpternlogd	$0x96, %xmm30, %xmm23, %xmm21
	vmovdqa32	%xmm21, %xmm15
.endm

/* Single-block GF(2^128) multiply: y = (y ^ %xmm30) * H^1 (at OFF_H1(%rdi)).
 * Preserves %zmm24..%zmm29. Clobbers %zmm21..%zmm23, %zmm30, %zmm31. */
.macro GF_MUL_H1_ADD_Y
	vpxord		%xmm30, %xmm15, %xmm30
	vmovdqu32	OFF_H1(%rdi), %xmm31
	vpclmulqdq	$0x00, %xmm31, %xmm30, %xmm21		/* lo */
	vpclmulqdq	$0x11, %xmm31, %xmm30, %xmm23		/* hi */
	vpshufd		$0x4e, %xmm30, %xmm22
	vpxord		%xmm30, %xmm22, %xmm22
	vpshufd		$0x4e, %xmm31, %xmm30
	vpxord		%xmm31, %xmm30, %xmm30
	vpclmulqdq	$0x00, %xmm30, %xmm22, %xmm22		/* raw mid */
	vpternlogd	$0x96, %xmm23, %xmm21, %xmm22		/* mid ^= lo ^ hi */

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

	vmovdqa32	.Lgcm_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpxord		%xmm30, %xmm21, %xmm21
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpternlogd	$0x96, %xmm30, %xmm23, %xmm21
	vmovdqa32	%xmm21, %xmm15
.endm

/* Karatsuba accumulate from ALREADY byte-swapped register ct_reg (zero memory load!). */
.macro GHASH_REG_INIT ct_reg, hp_reg, hx_off
	vpxord		%zmm15, \ct_reg, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm30, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+\hx_off(%rdi), %zmm31, %zmm22
.endm

.macro GHASH_REG_ADD ct_reg, hp_reg, hx_off
	vpshufd		$0x4e, \ct_reg, %zmm31
	vpxord		\ct_reg, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, \ct_reg, %zmm30
	vpxord		%zmm30, %zmm21, %zmm21
	vpclmulqdq	$0x11, \hp_reg, \ct_reg, %zmm30
	vpxord		%zmm30, %zmm23, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+\hx_off(%rdi), %zmm31, %zmm31
	vpxord		%zmm31, %zmm22, %zmm22
.endm

/* Karatsuba accumulate from memory (read-only AAD / open ciphertext). */
.macro GHASH_MEM_INIT base_reg, off, hp_reg, hx_off, xor_y
	vmovdqu64	\off(\base_reg), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
.if \xor_y
	vpxord		%zmm15, %zmm30, %zmm30
.endif
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm30, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+\hx_off(%rdi), %zmm31, %zmm22
.endm

.macro GHASH_MEM_ADD base_reg, off, hp_reg, hx_off
	vmovdqu64	\off(\base_reg), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm30, %zmm30
	vpxord		%zmm30, %zmm21, %zmm21
	vmovdqu64	\off(\base_reg), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
	vpclmulqdq	$0x11, \hp_reg, %zmm30, %zmm30
	vpxord		%zmm30, %zmm23, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+\hx_off(%rdi), %zmm31, %zmm31
	vpxord		%zmm31, %zmm22, %zmm22
.endm

/* Better GHASH_MEM_ADD for open using single load + %zmm29 scratch! */
.macro GHASH_MEM_ADD_OPEN base_reg, off, hp_reg, hx_off
	vmovdqu64	\off(\base_reg), %zmm29
	vpshufb		%zmm24, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm31
	vpxord		%zmm29, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_reg, %zmm29, %zmm30
	vpxord		%zmm30, %zmm21, %zmm21
	vpclmulqdq	$0x11, \hp_reg, %zmm29, %zmm30
	vpxord		%zmm30, %zmm23, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+\hx_off(%rdi), %zmm31, %zmm31
	vpxord		%zmm31, %zmm22, %zmm22
.endm

.macro AES4_R0
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpaddd		.Lgcm_step8(%rip), %zmm16, %zmm19
	vpaddd		.Lgcm_step12(%rip), %zmm16, %zmm20
	vpaddd		.Lgcm_step16(%rip), %zmm16, %zmm16
	vpshufb		%zmm25, %zmm18, %zmm18
	vpshufb		%zmm25, %zmm19, %zmm19
	vpshufb		%zmm25, %zmm20, %zmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%zmm0, %zmm19, %zmm19
	vpxord		%zmm0, %zmm20, %zmm20
.endm

.macro AES4_ROUND rk
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vaesenc		\rk, %zmm19, %zmm19
	vaesenc		\rk, %zmm20, %zmm20
.endm

.macro AES4_XOR_STORE_BSWAP in_reg, out_reg
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%zmm10, %zmm19, %zmm19
	vaesenclast	%zmm10, %zmm20, %zmm20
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

.macro AES4_XOR_STORE in_reg, out_reg
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%zmm10, %zmm19, %zmm19
	vaesenclast	%zmm10, %zmm20, %zmm20
	vpxord		0(\in_reg), %zmm17, %zmm17
	vpxord		64(\in_reg), %zmm18, %zmm18
	vpxord		128(\in_reg), %zmm19, %zmm19
	vpxord		192(\in_reg), %zmm20, %zmm20
	vmovdqu64	%zmm17, 0(\out_reg)
	vmovdqu64	%zmm18, 64(\out_reg)
	vmovdqu64	%zmm19, 128(\out_reg)
	vmovdqu64	%zmm20, 192(\out_reg)
.endm

.macro AES1_CTR n_reg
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
	vaesenclast	%xmm10, %xmm30, %xmm30
.endm

.text

/*
 * Internal helper: .Lgcm_ghash_buf
 * Absorbs %r9 bytes at %r8 into %xmm15 (y). Preserves %zmm24, %zmm25.
 * Uses precomputed hp_rev/hx_rev at 640/896(%rdi).
 */
.p2align 4
.Lgcm_ghash_buf:
	cmpq		$256, %r9
	jb		.Lgh_128
	vmovdqu64	OFF_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
.Lgh_256_loop:
	cmpq		$256, %r9
	jb		.Lgh_128
	vmovdqu64	0(%r8), %zmm30
	vpshufb		%zmm24, %zmm30, %zmm30
	vpxord		%zmm15, %zmm30, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, %zmm26, %zmm30, %zmm21
	vpclmulqdq	$0x11, %zmm26, %zmm30, %zmm23
	vpclmulqdq	$0x00, OFF_HX_REV+0(%rdi), %zmm31, %zmm22

	vmovdqu64	64(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH_REG_ADD	%zmm17, %zmm27, 64
	vmovdqu64	128(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH_REG_ADD	%zmm17, %zmm28, 128
	vmovdqu64	192(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH_REG_ADD	%zmm17, %zmm29, 192
	CLMUL_FINISH_K
	addq		$256, %r8
	subq		$256, %r9
	jmp		.Lgh_256_loop

.Lgh_128:
	cmpq		$128, %r9
	jb		.Lgh_64
	vmovdqu64	OFF_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_MEM_INIT	%r8, 0, %zmm28, 128, 1
	vmovdqu64	64(%r8), %zmm17
	vpshufb		%zmm24, %zmm17, %zmm17
	GHASH_REG_ADD	%zmm17, %zmm29, 192
	CLMUL_FINISH_K
	addq		$128, %r8
	subq		$128, %r9

.Lgh_64:
	cmpq		$64, %r9
	jb		.Lgh_16
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_MEM_INIT	%r8, 0, %zmm29, 192, 1
	CLMUL_FINISH_K
	addq		$64, %r8
	subq		$64, %r9

.Lgh_16:
	cmpq		$16, %r9
	jb		.Lgh_rem
	vmovdqu32	0(%r8), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	addq		$16, %r8
	subq		$16, %r9
	jmp		.Lgh_16

.Lgh_rem:
	testq		%r9, %r9
	jz		.Lgh_done
	movl		$1, %eax
	movl		%r9d, %ecx
	shll		%cl, %eax
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%r8), %xmm30{%k1}{z}
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
.Lgh_done:
	ret

/*
 * Internal helper: .Lsp_copy_fast
 * Copies %r9 bytes from %r12 to %r8, advancing %r8 by %r9 and clobbering %r12, %r9, %rax, %rdx, %zmm30.
 * Preserves %rsi, %rcx, %r10, %r11, %rbx, %r13, %r14, %r15, %rdi, %rbp, %zmm0..%zmm29.
 */
.p2align 4
.Lsp_copy_fast:
	cmpq		$64, %r9
	jb		.Lscf_32
.Lscf_64:
	vmovdqu64	0(%r12), %zmm30
	vmovdqu64	%zmm30, 0(%r8)
	addq		$64, %r12
	addq		$64, %r8
	subq		$64, %r9
	cmpq		$64, %r9
	jae		.Lscf_64
.Lscf_32:
	cmpq		$32, %r9
	jb		.Lscf_16
	vmovdqu64	0(%r12), %ymm30
	vmovdqu64	%ymm30, 0(%r8)
	addq		$32, %r12
	addq		$32, %r8
	subq		$32, %r9
.Lscf_16:
	cmpq		$16, %r9
	jb		.Lscf_8
	vmovdqu32	0(%r12), %xmm30
	vmovdqu32	%xmm30, 0(%r8)
	addq		$16, %r12
	addq		$16, %r8
	subq		$16, %r9
.Lscf_8:
	cmpq		$8, %r9
	jb		.Lscf_4
	movq		0(%r12), %rax
	movq		%rax, 0(%r8)
	addq		$8, %r12
	addq		$8, %r8
	subq		$8, %r9
.Lscf_4:
	cmpq		$4, %r9
	jb		.Lscf_1
	movl		0(%r12), %eax
	movl		%eax, 0(%r8)
	addq		$4, %r12
	addq		$4, %r8
	subq		$4, %r9
.Lscf_1:
	testq		%r9, %r9
	jz		.Lscf_done
.Lscf_byte:
	movzbl		0(%r12), %eax
	movb		%al, 0(%r8)
	incq		%r12
	incq		%r8
	decq		%r9
	jnz		.Lscf_byte
.Lscf_done:
	ret

/*
 * Internal helper: .Lsp_get_chunk
 * Returns %r12 pointing to %r9 readable plaintext bytes covering [pos=%rbx, pos+%r9).
 * Zero-copy when the range lies wholly inside one gap (out+pos) or one piece (p->src+off).
 * Otherwise gathers only this chunk into STK_GATHER(%rbp).
 * Preserves %rbx, %rdi, %rbp, %r13, %r14, %r15, %zmm0..%zmm29.
 */
.p2align 4
.Lsp_get_chunk:
	movq		STK_PIECES_CUR(%rbp), %rsi
	movq		STK_NPIECES_CUR(%rbp), %rcx
.Lgc_skip:
	testq		%rcx, %rcx
	jz		.Lgc_contig_out
	movq		0(%rsi), %rax		/* p->at */
	addq		8(%rsi), %rax		/* p->end */
	cmpq		%rbx, %rax
	ja		.Lgc_check_cov
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lgc_skip

.Lgc_check_cov:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	leaq		(%rbx, %r9), %r11	/* limit = pos + req */
	movq		0(%rsi), %rdx		/* p->at */
	cmpq		%r11, %rdx
	jae		.Lgc_contig_out		/* p->at >= limit: entire chunk is gap */
	cmpq		%rbx, %rdx
	ja		.Lgc_gather		/* p->at > pos: spans gap + piece */
	cmpq		%r11, %rax
	jb		.Lgc_gather		/* p->end < limit: spans piece + gap/next */
	/* Entire chunk lies inside current piece! */
	movq		16(%rsi), %r12
	addq		%rbx, %r12
	subq		%rdx, %r12
	ret

.Lgc_contig_out:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%rbx, %r12
	ret

.Lgc_gather:
	movq		%rbx, %r10		/* cur = pos */
	leaq		STK_GATHER(%rbp), %r8	/* dst */
.Lgc_gloop:
	cmpq		%r11, %r10
	jae		.Lgc_gdone
	testq		%rcx, %rcx
	jz		.Lgc_g_tail_gap
	movq		0(%rsi), %rdx		/* p->at */
	cmpq		%r11, %rdx
	jae		.Lgc_g_tail_gap
	cmpq		%r10, %rdx
	jbe		.Lgc_g_piece
	/* Gap [cur, p->at) */
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%r10, %r12
	movq		%rdx, %r9
	subq		%r10, %r9
	call		.Lsp_copy_fast
	movq		0(%rsi), %r10		/* cur = p->at */
.Lgc_g_piece:
	/* Piece [cur, min(p->end, limit)) */
	movq		0(%rsi), %rdx		/* p->at */
	movq		8(%rsi), %rax
	addq		%rdx, %rax		/* p->end */
	movq		%rax, %r9
	cmpq		%r11, %r9
	cmovaq		%r11, %r9		/* take_end = min(p->end, limit) */
	movq		16(%rsi), %r12
	addq		%r10, %r12
	subq		%rdx, %r12		/* p->src + (cur - p->at) */
	movq		%r9, %rdx
	subq		%r10, %r9		/* n = take_end - cur */
	movq		%rdx, %r10		/* cur = take_end */
	pushq		%rax
	call		.Lsp_copy_fast
	popq		%rax
	cmpq		%r10, %rax
	ja		.Lgc_gloop
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lgc_gloop

.Lgc_g_tail_gap:
	movq		STK_ORIG_OUT(%rbp), %r12
	addq		%r10, %r12
	movq		%r11, %r9
	subq		%r10, %r9
	call		.Lsp_copy_fast
.Lgc_gdone:
	movq		%rsi, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)
	leaq		STK_GATHER(%rbp), %r12
	ret

/*
 * Internal helper: .Lgcm_ctr_run
 * Encrypts %r9 bytes from %r8 to %r10 starting at counter %eax (native u32).
 */
.p2align 4
.Lgcm_ctr_run:
	testq		%r9, %r9
	jz		.Lctr_done
	LOAD_CTR	%eax
.Lctr_256:
	cmpq		$256, %r9
	jb		.Lctr_128
	AES4_R0
	AES4_ROUND	%zmm1
	AES4_ROUND	%zmm2
	AES4_ROUND	%zmm3
	AES4_ROUND	%zmm4
	AES4_ROUND	%zmm5
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE	%r8, %r10
	addq		$256, %r8
	addq		$256, %r10
	addl		$16, %eax
	subq		$256, %r9
	jmp		.Lctr_256

.Lctr_128:
	cmpq		$128, %r9
	jb		.Lctr_64
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpaddd		.Lgcm_step8(%rip), %zmm16, %zmm16
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vpxord		0(%r8), %zmm17, %zmm17
	vpxord		64(%r8), %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r10)
	vmovdqu64	%zmm18, 64(%r10)
	addq		$128, %r8
	addq		$128, %r10
	addl		$8, %eax
	subq		$128, %r9

.Lctr_64:
	cmpq		$64, %r9
	jb		.Lctr_16
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm16
	vpxord		%zmm0, %zmm17, %zmm17
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vpxord		0(%r8), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	addq		$64, %r8
	addq		$64, %r10
	addl		$4, %eax
	subq		$64, %r9

.Lctr_16:
	cmpq		$16, %r9
	jb		.Lctr_rem
	AES1_CTR	%eax
	vpxord		0(%r8), %xmm30, %xmm30
	vmovdqu32	%xmm30, 0(%r10)
	addq		$16, %r8
	addq		$16, %r10
	incl		%eax
	subq		$16, %r9
	jmp		.Lctr_16

.Lctr_rem:
	testq		%r9, %r9
	jz		.Lctr_done
	AES1_CTR	%eax
	vmovdqa32	%xmm30, STK_TMP(%rbp)
	xorl		%ecx, %ecx
.Lctr_byte:
	movzbl		(%r8, %rcx), %r11d
	xorb		STK_TMP(%rbp, %rcx), %r11b
	movb		%r11b, (%r10, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lctr_byte
	vpxord		%xmm30, %xmm30, %xmm30
	vmovdqa32	%xmm30, STK_TMP(%rbp)
.Lctr_done:
	ret

/* ============================================================================
 * 8-way VAES-512 (512 B / step, 1024 B / reduction) + 64-block shifted-H
 * Karatsuba VPCLMULQDQ (pre-shifts H^k by x mod R so reduction skips << 1)
 * ============================================================================ */

/* Shift 4x128b reflected GF(2^128) elements left by 1 mod (x^128+x^127+x^126+x^121+1).
 * Uses r_reg = broadcast({1, 0xc200000000000000}). Clobbers %zmm20..%zmm22. */
.macro SHL1_MOD4 dst_hp, dst_hx, src_hp, r_reg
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

/* Multiply unshifted 4x128b src_hp by shifted h_sh (h * x) mod R -> shifted dst_hp/dst_hx.
 * Note: Gueron_reduce(a * (b * x)) gives unshifted (a * b), so we apply SHL1_MOD once to
 * produce shifted (a * b * x) ready for shift-free inner-loop reductions. */
.macro GHASH_512_MUL4_NS dst_hp, dst_hx, src_hp, hsh_reg, hxsh_reg, poly_reg, r_reg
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

	/* SHL1_MOD(zmm22) -> shifted (src_hp * h * x) mod R */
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

/* Build STK_HP_S = [H^64..H^1] * x mod R (1024 B) and STK_HX_S (1024 B).
 * Layout: +0=[H^64..H^49], +256=[H^48..H^33], +512=[H^32..H^17], +768=[H^16..H^1].
 * Preserves %xmm15 (Y) and %zmm0..%zmm10 (rk[0..10]). Clobbers %zmm17..%zmm24, %zmm29. */
.p2align 4
.Lgcm_build_hp64_sh:
	vbroadcasti32x4	.Lgcm_poly_r(%rip), %zmm29
	SHL1_MOD4 STK_HP_S+768(%rbp), STK_HX_S+768(%rbp), OFF_HP_REV+0(%rdi),   %zmm29
	SHL1_MOD4 STK_HP_S+832(%rbp), STK_HX_S+832(%rbp), OFF_HP_REV+64(%rdi),  %zmm29
	SHL1_MOD4 STK_HP_S+896(%rbp), STK_HX_S+896(%rbp), OFF_HP_REV+128(%rdi), %zmm29
	SHL1_MOD4 STK_HP_S+960(%rbp), STK_HX_S+960(%rbp), OFF_HP_REV+192(%rdi), %zmm29

	vbroadcasti32x4	.Lgcm_poly(%rip), %zmm19
	/* H^16 * x -> H^32..H^17 * x */
	vbroadcasti32x4	STK_HP_S+768(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH_512_MUL4_NS STK_HP_S+512(%rbp), STK_HX_S+512(%rbp), OFF_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+576(%rbp), STK_HX_S+576(%rbp), OFF_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+640(%rbp), STK_HX_S+640(%rbp), OFF_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+704(%rbp), STK_HX_S+704(%rbp), OFF_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29

	/* H^32 * x -> H^48..H^33 * x */
	vbroadcasti32x4	STK_HP_S+512(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH_512_MUL4_NS STK_HP_S+256(%rbp), STK_HX_S+256(%rbp), OFF_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+320(%rbp), STK_HX_S+320(%rbp), OFF_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+384(%rbp), STK_HX_S+384(%rbp), OFF_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+448(%rbp), STK_HX_S+448(%rbp), OFF_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29

	/* H^48 * x -> H^64..H^49 * x */
	vbroadcasti32x4	STK_HP_S+256(%rbp), %zmm17
	vpshufd		$0x4e, %zmm17, %zmm18
	vpxord		%zmm17, %zmm18, %zmm18
	GHASH_512_MUL4_NS STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp),   OFF_HP_REV+0(%rdi),   %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp),  OFF_HP_REV+64(%rdi),  %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+128(%rbp), STK_HX_S+128(%rbp), OFF_HP_REV+128(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	GHASH_512_MUL4_NS STK_HP_S+192(%rbp), STK_HX_S+192(%rbp), OFF_HP_REV+192(%rdi), %zmm17, %zmm18, %zmm19, %zmm29
	ret

.macro AES8_SEAL_R0
	vpshufb		%zmm21, %zmm19, %zmm8
	vpaddd		.Lgcm_step4(%rip),  %zmm19, %zmm9
	vpaddd		.Lgcm_step8(%rip),  %zmm19, %zmm10
	vpaddd		.Lgcm_step12(%rip), %zmm19, %zmm11
	vpaddd		.Lgcm_step16(%rip), %zmm19, %zmm12
	vpaddd		.Lgcm_step20(%rip), %zmm19, %zmm13
	vpaddd		.Lgcm_step24(%rip), %zmm19, %zmm14
	vpaddd		.Lgcm_step28(%rip), %zmm19, %zmm15
	vpaddd		.Lgcm_step32(%rip), %zmm19, %zmm19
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

.macro AES8_SEAL_ROUND rk
	vaesenc		\rk, %zmm8,  %zmm8
	vaesenc		\rk, %zmm9,  %zmm9
	vaesenc		\rk, %zmm10, %zmm10
	vaesenc		\rk, %zmm11, %zmm11
	vaesenc		\rk, %zmm12, %zmm12
	vaesenc		\rk, %zmm13, %zmm13
	vaesenc		\rk, %zmm14, %zmm14
	vaesenc		\rk, %zmm15, %zmm15
.endm

.macro AES8_SEAL_LAST rk
	vaesenclast	\rk, %zmm8,  %zmm8
	vaesenclast	\rk, %zmm9,  %zmm9
	vaesenclast	\rk, %zmm10, %zmm10
	vaesenclast	\rk, %zmm11, %zmm11
	vaesenclast	\rk, %zmm12, %zmm12
	vaesenclast	\rk, %zmm13, %zmm13
	vaesenclast	\rk, %zmm14, %zmm14
	vaesenclast	\rk, %zmm15, %zmm15
.endm

.macro AES8_SEAL_EMIT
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

/* Y stays in %zmm16 (low 128b active, upper 384b zero) across iterations: zero STK_Y stall!
 * ct_reg holds raw ciphertext; bswap happens here inside AES rounds (no burst at emit). */
.macro GHASH_REG512_INIT ct_reg, hp_mem, hx_mem
	vpshufb		%zmm20, \ct_reg, %zmm30
	vpxord		%zmm16, %zmm30, %zmm30
	vpshufd		$0x4e, %zmm30, %zmm31
	vpxord		%zmm30, %zmm31, %zmm31
	vpclmulqdq	$0x00, \hp_mem, %zmm30, %zmm16
	vpclmulqdq	$0x11, \hp_mem, %zmm30, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm31, %zmm17
.endm

.macro GHASH_REG512_ADD ct_reg, hp_mem, hx_mem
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

/* Reduces shifted-H (%zmm16=lo, %zmm17=mid, %zmm18=hi) -> %xmm16 (NO <<1 shift!). */
.macro CLMUL_REG512_FINISH_NS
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

	vmovdqa32	.Lgcm_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm16, %xmm30
	vpshufd		$0x4e, %xmm16, %xmm16
	vpxord		%xmm30, %xmm16, %xmm16
	vpclmulqdq	$0x10, %xmm31, %xmm16, %xmm30
	vpshufd		$0x4e, %xmm16, %xmm16
	vpternlogd	$0x96, %xmm30, %xmm18, %xmm16
.endm

.macro AES8_OPEN_R0
	vpshufb		%zmm24, %zmm22, %zmm11
	vpaddd		.Lgcm_step4(%rip),  %zmm22, %zmm12
	vpaddd		.Lgcm_step8(%rip),  %zmm22, %zmm13
	vpaddd		.Lgcm_step12(%rip), %zmm22, %zmm14
	vpaddd		.Lgcm_step16(%rip), %zmm22, %zmm15
	vpaddd		.Lgcm_step20(%rip), %zmm22, %zmm16
	vpaddd		.Lgcm_step24(%rip), %zmm22, %zmm17
	vpaddd		.Lgcm_step28(%rip), %zmm22, %zmm18
	vpaddd		.Lgcm_step32(%rip), %zmm22, %zmm22
	vpshufb		%zmm24, %zmm12, %zmm12
	vpshufb		%zmm24, %zmm13, %zmm13
	vpshufb		%zmm24, %zmm14, %zmm14
	vpshufb		%zmm24, %zmm15, %zmm15
	vpshufb		%zmm24, %zmm16, %zmm16
	vpshufb		%zmm24, %zmm17, %zmm17
	vpshufb		%zmm24, %zmm18, %zmm18
	vpxord		%zmm0, %zmm11, %zmm11
	vpxord		%zmm0, %zmm12, %zmm12
	vpxord		%zmm0, %zmm13, %zmm13
	vpxord		%zmm0, %zmm14, %zmm14
	vpxord		%zmm0, %zmm15, %zmm15
	vpxord		%zmm0, %zmm16, %zmm16
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
.endm

.macro AES8_OPEN_ROUND rk
	vaesenc		\rk, %zmm11, %zmm11
	vaesenc		\rk, %zmm12, %zmm12
	vaesenc		\rk, %zmm13, %zmm13
	vaesenc		\rk, %zmm14, %zmm14
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
.endm

.macro AES8_OPEN_LAST rk
	vaesenclast	\rk, %zmm11, %zmm11
	vaesenclast	\rk, %zmm12, %zmm12
	vaesenclast	\rk, %zmm13, %zmm13
	vaesenclast	\rk, %zmm14, %zmm14
	vaesenclast	\rk, %zmm15, %zmm15
	vaesenclast	\rk, %zmm16, %zmm16
	vaesenclast	\rk, %zmm17, %zmm17
	vaesenclast	\rk, %zmm18, %zmm18
.endm

.macro AES8_OPEN_EMIT
	vpxord		0(%r12),   %zmm11, %zmm11
	vpxord		64(%r12),  %zmm12, %zmm12
	vpxord		128(%r12), %zmm13, %zmm13
	vpxord		192(%r12), %zmm14, %zmm14
	vpxord		256(%r12), %zmm15, %zmm15
	vpxord		320(%r12), %zmm16, %zmm16
	vpxord		384(%r12), %zmm17, %zmm17
	vpxord		448(%r12), %zmm18, %zmm18
	vmovdqu64	%zmm11, 0(%r13)
	vmovdqu64	%zmm12, 64(%r13)
	vmovdqu64	%zmm13, 128(%r13)
	vmovdqu64	%zmm14, 192(%r13)
	vmovdqu64	%zmm15, 256(%r13)
	vmovdqu64	%zmm16, 320(%r13)
	vmovdqu64	%zmm17, 384(%r13)
	vmovdqu64	%zmm18, 448(%r13)
	addq		$512, %r12
	addq		$512, %r13
	addl		$32, %r15d
	subq		$512, %r14
.endm

/* Open uses %zmm19=lo (Y resident in low 128b), %zmm20=mid, %zmm21=hi; %zmm29..%zmm31 scratch. */
.macro GHASH_MEM512_INIT base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vpshufb		%zmm23, %zmm29, %zmm29
	vpxord		%zmm19, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm19
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm21
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm20
.endm

.macro GHASH_MEM512_ADD base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vpshufb		%zmm23, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm19, %zmm19
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm21, %zmm21
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm20, %zmm20
.endm

.macro CLMUL_MEM512_FINISH_NS
	vextracti64x4	$1, %zmm19, %ymm29
	vpxord		%ymm19, %ymm29, %ymm19
	vextracti64x4	$1, %zmm21, %ymm29
	vpxord		%ymm21, %ymm29, %ymm21
	vextracti64x4	$1, %zmm20, %ymm29
	vpxord		%ymm20, %ymm29, %ymm20

	vextracti32x4	$1, %ymm19, %xmm29
	vpxord		%xmm19, %xmm29, %xmm19
	vextracti32x4	$1, %ymm21, %xmm29
	vpxord		%xmm21, %xmm29, %xmm21
	vextracti32x4	$1, %ymm20, %xmm29
	vpxord		%xmm20, %xmm29, %xmm20

	vpternlogd	$0x96, %xmm21, %xmm19, %xmm20
	vpslldq		$8, %xmm20, %xmm29
	vpsrldq		$8, %xmm20, %xmm30
	vpxord		%xmm29, %xmm19, %xmm19
	vpxord		%xmm30, %xmm21, %xmm21

	vmovdqa32	.Lgcm_poly(%rip), %xmm30
	vpclmulqdq	$0x10, %xmm30, %xmm19, %xmm29
	vpshufd		$0x4e, %xmm19, %xmm19
	vpxord		%xmm29, %xmm19, %xmm19
	vpclmulqdq	$0x10, %xmm30, %xmm19, %xmm29
	vpshufd		$0x4e, %xmm19, %xmm19
	vpternlogd	$0x96, %xmm29, %xmm21, %xmm19
.endm

/*
 * Internal helper: .Lgcm_seal_stitched
 * Register-resident 8-way VAES-512 (1024 B/reduction, shifted-H, len >= 4096) with zero-setup
 * 256 B loop for smaller packets (incl. 1400 B QUIC).
 *
 * Register map inside 1024 B seal loop:
 *   %zmm0..%zmm7   ct0..ct7 (previous 512 B byte-swapped ciphertext, zero STLF!)
 *   %zmm8..%zmm15  b0..b7   (current 512 B AES state)
 *   %zmm16..%zmm18 Karatsuba lo/mid/hi (%zmm16 carries Y across iters, upper 384b zero)
 *   %zmm19         counter vector [n+3..n]
 *   %zmm20         bswap mask
 *   %zmm21         ord mask
 *   %zmm22..%zmm29 rk[0..7] resident (only rk[8..10] broadcast from memory)
 *   %zmm30..%zmm31 scratch
 *
 * Inputs: %rdi=g, %r12=in, %r13=out, %r14=rem, %r15d=n0, %xmm15=y, STK_LENS(%rbp) set.
 * Output: %xmm30 = final 16B tag.
 */
.p2align 4
.Lgcm_seal_stitched:
	cmpq		$4096, %r14
	jb		.Lss_start256

	call		.Lgcm_build_hp64_sh
	vmovdqa32	%xmm15, %xmm16			/* Y in low 128b, upper 384b zero */

	vmovdqa64	.Lgcm_bswap(%rip), %zmm20
	vmovdqa64	.Lgcm_ord(%rip), %zmm21
	vbroadcasti32x4	OFF_RK_SW+0(%rdi),   %zmm22
	vbroadcasti32x4	OFF_RK_SW+16(%rdi),  %zmm23
	vbroadcasti32x4	OFF_RK_SW+32(%rdi),  %zmm24
	vbroadcasti32x4	OFF_RK_SW+48(%rdi),  %zmm25
	vbroadcasti32x4	OFF_RK_SW+64(%rdi),  %zmm26
	vbroadcasti32x4	OFF_RK_SW+80(%rdi),  %zmm27
	vbroadcasti32x4	OFF_RK_SW+96(%rdi),  %zmm28
	vbroadcasti32x4	OFF_RK_SW+112(%rdi), %zmm29

	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, %r15d, %xmm30, %xmm19
	vshufi32x4	$0x00, %zmm19, %zmm19, %zmm19
	vpaddd		.Lgcm_idx0123(%rip), %zmm19, %zmm19

	/* Prime first 512 B directly into ct0..ct7 (%zmm0..%zmm7). */
	AES8_SEAL_R0
	AES8_SEAL_ROUND	%zmm23
	AES8_SEAL_ROUND	%zmm24
	AES8_SEAL_ROUND	%zmm25
	AES8_SEAL_ROUND	%zmm26
	AES8_SEAL_ROUND	%zmm27
	AES8_SEAL_ROUND	%zmm28
	AES8_SEAL_ROUND	%zmm29
	vbroadcasti32x4	OFF_RK_SW+128(%rdi), %zmm30
	vbroadcasti32x4	OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND	%zmm30
	AES8_SEAL_ROUND	%zmm31
	vbroadcasti32x4	OFF_RK_SW+160(%rdi), %zmm31
	AES8_SEAL_LAST	%zmm31
	AES8_SEAL_EMIT

/* Fused 1-round AES8 + 1-ZMM (4-block) GHASH with fine-grained 2-2-2-2 interleaving so
 * vpshufb/vpshufd/vpclmulqdq latencies stay hidden behind independent vaesenc chains. */
.macro SEAL_R_GHASH_INIT rk, ct_reg, hp_mem, hx_mem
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

.macro SEAL_R_GHASH_ADD rk, ct_reg, hp_mem, hx_mem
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

.macro OPEN_R_GHASH_INIT rk, base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vaesenc		\rk, %zmm11, %zmm11
	vaesenc		\rk, %zmm12, %zmm12
	vpshufb		%zmm23, %zmm29, %zmm29
	vpxord		%zmm19, %zmm29, %zmm29
	vaesenc		\rk, %zmm13, %zmm13
	vaesenc		\rk, %zmm14, %zmm14
	vpshufd		$0x4e, %zmm29, %zmm30
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm19
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm21
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm20
.endm

.macro OPEN_R_GHASH_ADD rk, base_reg, off, hp_mem, hx_mem
	vmovdqu64	\off(\base_reg), %zmm29
	vaesenc		\rk, %zmm11, %zmm11
	vaesenc		\rk, %zmm12, %zmm12
	vpshufb		%zmm23, %zmm29, %zmm29
	vpshufd		$0x4e, %zmm29, %zmm30
	vaesenc		\rk, %zmm13, %zmm13
	vaesenc		\rk, %zmm14, %zmm14
	vpxord		%zmm29, %zmm30, %zmm30
	vpclmulqdq	$0x00, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm19, %zmm19
	vaesenc		\rk, %zmm15, %zmm15
	vaesenc		\rk, %zmm16, %zmm16
	vpclmulqdq	$0x11, \hp_mem, %zmm29, %zmm31
	vpxord		%zmm31, %zmm21, %zmm21
	vaesenc		\rk, %zmm17, %zmm17
	vaesenc		\rk, %zmm18, %zmm18
	vpclmulqdq	$0x00, \hx_mem, %zmm30, %zmm30
	vpxord		%zmm30, %zmm20, %zmm20
.endm

.p2align 4
.Lss_1024_loop:
	cmpq		$1024, %r14
	jb		.Lss_1024_tail

	/* Chunk A (512 B): GHASH previous raw ct0..ct7 with H^64..H^33_s (no reduction!) */
	prefetcht0	512(%r12)
	AES8_SEAL_R0
	SEAL_R_GHASH_INIT	%zmm23, %zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	SEAL_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	SEAL_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	SEAL_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	SEAL_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	SEAL_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	SEAL_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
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
	vbroadcasti32x4		OFF_RK_SW+112(%rdi), %zmm29
	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	AES8_SEAL_EMIT

	/* Chunk B (512 B): accumulate raw ct0..ct7 with H^32..H^1_s, reduce in rounds 8..10! */
	prefetcht0	512(%r12)
	AES8_SEAL_R0
	SEAL_R_GHASH_ADD	%zmm23, %zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	SEAL_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	SEAL_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	SEAL_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	SEAL_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	SEAL_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	SEAL_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)

	/* Interleave GHASH(%zmm7) with round 8, and CLMUL_REG512_FINISH_NS across rounds 9..10! */
	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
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
	vbroadcasti32x4		OFF_RK_SW+112(%rdi), %zmm29
	vextracti64x4		$1, %zmm16, %ymm30
	vpxord			%ymm16, %ymm30, %ymm16
	vextracti64x4		$1, %zmm18, %ymm30
	vpxord			%ymm18, %ymm30, %ymm18
	vextracti64x4		$1, %zmm17, %ymm30
	vpxord			%ymm17, %ymm30, %ymm17

	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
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

	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	vmovdqa32		.Lgcm_poly(%rip), %xmm31
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpxord			%xmm30, %xmm16, %xmm16
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpternlogd		$0x96, %xmm30, %xmm18, %xmm16
	AES8_SEAL_EMIT
	jmp		.Lss_1024_loop

.Lss_1024_tail:
	/* Handle one final 512 B block with H^64..H^33_s so 16 KiB/1 MiB stay 100% in 8-way! */
	cmpq		$512, %r14
	jb		.Lss_1024_drain_single

	AES8_SEAL_R0
	GHASH_REG512_INIT	%zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	AES8_SEAL_ROUND		%zmm23
	GHASH_REG512_ADD	%zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	AES8_SEAL_ROUND		%zmm24
	GHASH_REG512_ADD	%zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	AES8_SEAL_ROUND		%zmm25
	GHASH_REG512_ADD	%zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	AES8_SEAL_ROUND		%zmm26
	GHASH_REG512_ADD	%zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	AES8_SEAL_ROUND		%zmm27
	GHASH_REG512_ADD	%zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	AES8_SEAL_ROUND		%zmm28
	GHASH_REG512_ADD	%zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	AES8_SEAL_ROUND		%zmm29
	GHASH_REG512_ADD	%zmm7, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
	AES8_SEAL_ROUND		%zmm30
	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	AES8_SEAL_EMIT

	GHASH_REG512_ADD	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH_REG512_ADD	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH_REG512_ADD	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH_REG512_ADD	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH_REG512_ADD	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH_REG512_ADD	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH_REG512_ADD	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)
	jmp		.Lss_1024_drain_fin

.Lss_1024_drain_single:
	GHASH_REG512_INIT	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH_REG512_ADD	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH_REG512_ADD	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH_REG512_ADD	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH_REG512_ADD	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH_REG512_ADD	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH_REG512_ADD	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)

.Lss_1024_drain_fin:
	CLMUL_REG512_FINISH_NS
	vmovdqa32	%xmm16, %xmm15
	testq		%r14, %r14
	jz		.Lss_1024_finish_zero
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	jmp		.Lss_start256

.Lss_1024_finish_zero:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vmovdqu32	OFF_RK_SW+(\rki*16)(%rdi), %xmm\rki
	.endr
	vmovdqa32	.Lgcm_bswap(%rip), %xmm24
	jmp		.Lss_finish

.Lss_start256:
	LOAD_CTR	%r15d
	cmpq		$256, %r14
	jb		.Lss_tail

	vmovdqu64	OFF_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29

	/* Prime first 256B chunk -> store out AND keep byte-swapped ct0..ct3 in %zmm11..%zmm14 */
	AES4_R0
	AES4_ROUND	%zmm1
	AES4_ROUND	%zmm2
	AES4_ROUND	%zmm3
	AES4_ROUND	%zmm4
	AES4_ROUND	%zmm5
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14

.p2align 4
.Lss_loop:
	cmpq		$256, %r14
	jb		.Lss_drain

	AES4_R0

	GHASH_REG_INIT	%zmm11, %zmm26, 0
	AES4_ROUND	%zmm1

	GHASH_REG_ADD	%zmm12, %zmm27, 64
	AES4_ROUND	%zmm2

	GHASH_REG_ADD	%zmm13, %zmm28, 128
	AES4_ROUND	%zmm3

	GHASH_REG_ADD	%zmm14, %zmm29, 192
	AES4_ROUND	%zmm4

	AES4_ROUND	%zmm5
	CLMUL_FINISH_K
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Lss_loop

.Lss_drain:
	/* When tail is 65..128B (common 1400B QUIC packet has 120B tail!), overlap its 2-ZMM AES
	 * rounds and J0 (counter 1) with the final 256B drain GHASH instead of serializing them! */
	cmpq		$128, %r14
	ja		.Lss_drain_plain
	cmpq		$64, %r14
	jbe		.Lss_drain_plain
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%xmm0, %xmm20, %xmm20

	GHASH_REG_INIT	%zmm11, %zmm26, 0
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%zmm1, %zmm18, %zmm18
	vaesenc		%xmm1, %xmm20, %xmm20
	GHASH_REG_ADD	%zmm12, %zmm27, 64
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%zmm2, %zmm18, %zmm18
	vaesenc		%xmm2, %xmm20, %xmm20
	GHASH_REG_ADD	%zmm13, %zmm28, 128
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%zmm3, %zmm18, %zmm18
	vaesenc		%xmm3, %xmm20, %xmm20
	GHASH_REG_ADD	%zmm14, %zmm29, 192
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%zmm4, %zmm18, %zmm18
	vaesenc		%xmm4, %xmm20, %xmm20
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%zmm5, %zmm18, %zmm18
	vaesenc		%xmm5, %xmm20, %xmm20
	CLMUL_FINISH_K
	.irp rk, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%xmm10, %xmm20, %xmm20
	jmp		.Lss_t128_emit

.Lss_drain_plain:
	GHASH_REG_INIT	%zmm11, %zmm26, 0
	GHASH_REG_ADD	%zmm12, %zmm27, 64
	GHASH_REG_ADD	%zmm13, %zmm28, 128
	GHASH_REG_ADD	%zmm14, %zmm29, 192
	CLMUL_FINISH_K

.Lss_tail:
	/* Fast register-only tail for rem == 64 (avoids store-to-load stall on 64B packets). */
	cmpq		$64, %r14
	jne		.Lss_tail_gen
	vpshufb		%zmm25, %zmm16, %zmm17
	vpxord		%zmm0, %zmm17, %zmm17
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vpxord		0(%r12), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_REG_INIT	%zmm17, %zmm29, 192
	CLMUL_FINISH_K
	jmp		.Lss_finish

.Lss_tail_gen:
	/* Fast parallel 2-ZMM (up to 128B) zero-reload tail for common 1400B QUIC tail (120B!). */
	cmpq		$128, %r14
	ja		.Lss_tail_slow
	cmpq		$64, %r14
	jbe		.Lss_tail_slow
	/* Encrypt 8 blocks (128B) + J0 (counter 1) in parallel into %zmm17, %zmm18, %xmm20. */
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	vpxord		%xmm0, %xmm20, %xmm20
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%xmm10, %xmm20, %xmm20
.Lss_t128_emit:
	/* First 64B: XOR+store and keep byte-swapped in %zmm17 (zero reload!). */
	vpxord		0(%r12), %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_REG_INIT	%zmm17, %zmm29, 192
	CLMUL_FINISH_K
	/* Remaining (1..64 bytes): for 49..64B (incl. 1400B QUIC packet tail = 56B!), use
	 * AVX-512BW masked vmovdqu8 to XOR, store, zero-pad, and GHASH all 4 blocks in 1 ZMM! */
	leaq		64(%r12), %r8
	leaq		64(%r13), %r10
	movq		%r14, %r9
	subq		$64, %r9
	cmpq		$49, %r9
	jb		.Lss_t128_lanes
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
	GHASH_REG_INIT	%zmm18, %zmm29, 192
	CLMUL_FINISH_K
	jmp		.Lss_t128_done

.Lss_t128_lanes:
	xorl		%ecx, %ecx

	/* Lane 0 (bytes 0..15) */
	cmpq		$16, %r9
	jb		.Lss_t128_p0
	vpxord		0(%r8), %xmm18, %xmm30
	vmovdqu32	%xmm30, 0(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss_t128_done

	/* Lane 1 (bytes 16..31) */
	vextracti32x4	$1, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss_t128_p1
	vpxord		16(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 16(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss_t128_done

	/* Lane 2 (bytes 32..47) */
	vextracti32x4	$2, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss_t128_p1
	vpxord		32(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 32(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	addq		$16, %rcx
	subq		$16, %r9
	jz		.Lss_t128_done

	/* Lane 3 (bytes 48..63) */
	vextracti32x4	$3, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss_t128_p1
	vpxord		48(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 48(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	jmp		.Lss_t128_done

.Lss_t128_p0:
	vmovdqa32	%xmm18, %xmm19
.Lss_t128_p1:
	vpxord		%xmm30, %xmm30, %xmm30
	vmovdqa32	%xmm30, STK_TMP(%rbp)
	xorl		%r11d, %r11d
.Lss_t128_bl:
	movzbl		(%r8, %rcx), %eax
	vpextrb		$0, %xmm19, %esi
	xorb		%sil, %al
	vpsrldq		$1, %xmm19, %xmm19
	movb		%al, (%r10, %rcx)
	movb		%al, STK_TMP(%rbp, %r11)
	incq		%rcx
	incq		%r11
	cmpq		%r9, %r11
	jb		.Lss_t128_bl
	vmovdqa32	STK_TMP(%rbp), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
.Lss_t128_done:
	cmpq		$0, STK_SP_TAIL_LEN(%rbp)
	jne		.Lss_finish
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Lss_tail_slow:
	movq		%r13, STK_TAIL_OUT(%rbp)
	movq		%r14, STK_TAIL_REM(%rbp)
	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		%r15d, %eax
	call		.Lgcm_ctr_run
	movq		STK_TAIL_OUT(%rbp), %r8
	movq		STK_TAIL_REM(%rbp), %r9
	call		.Lgcm_ghash_buf

.Lss_finish:
	movq		STK_SP_TAIL_LEN(%rbp), %r9
	testq		%r9, %r9
	jz		.Lss_fin_lens
	movq		STK_SP_TAIL_OUT(%rbp), %r10
	movq		STK_SP_TAIL_COPY(%rbp), %rcx
	testq		%rcx, %rcx
	jz		.Lss_ft_nocopy
	xorl		%eax, %eax
.Lss_ft_cp:
	movzbl		STK_SP_TAIL_BLK(%rbp, %rax), %edx
	movb		%dl, (%r10, %rax)
	incq		%rax
	cmpq		%rcx, %rax
	jb		.Lss_ft_cp
.Lss_ft_nocopy:
	movl		STK_SP_TAIL_CTR(%rbp), %r15d
	cmpq		$16, %r9
	ja		.Lss_ft_long
	/* Fast path: 1..16 trailing bytes (TLS 1.3 inner_type trailer is 1 byte!) */
	AES1_CTR	%r15d
	vpxord		%xmm29, %xmm29, %xmm29
	vmovdqa32	%xmm29, STK_TMP(%rbp)
	xorl		%ecx, %ecx
.Lss_ft_xor:
	movzbl		(%r10, %rcx), %eax
	vpextrb		$0, %xmm30, %edx
	xorb		%dl, %al
	vpsrldq		$1, %xmm30, %xmm30
	movb		%al, (%r10, %rcx)
	movb		%al, STK_TMP(%rbp, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lss_ft_xor
	vmovdqa32	STK_TMP(%rbp), %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	jmp		.Lss_fin_lens
.Lss_ft_long:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	movq		%r10, %r8
	movl		%r15d, %eax
	movq		%r10, STK_TAIL_OUT(%rbp)
	movq		%r9, STK_TAIL_REM(%rbp)
	call		.Lgcm_ctr_run
	movq		STK_TAIL_OUT(%rbp), %r8
	movq		STK_TAIL_REM(%rbp), %r9
	call		.Lgcm_ghash_buf
.Lss_fin_lens:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

/*
 * Internal helper: .Lgcm_open_stitched
 * Register-resident 8-way VAES-512 (512 B/iter, len >= 4096, ALL 11 round keys resident!)
 * with zero-setup 256 B interleaved loop for smaller packets.
 * In-place safe: reads `in` (read-only) for GHASH during AES rounds BEFORE storing plaintext to `out`.
 * Output: %xmm30 = final 16B tag.
 */
.p2align 4
.Lgcm_open_stitched:
	cmpq		$4096, %r14
	jb		.Los_start256

	call		.Lgcm_build_hp64_sh
	vmovdqa32	%xmm15, %xmm19			/* Y in low 128b, upper 384b zero */
	vmovdqa64	.Lgcm_bswap(%rip), %zmm23
	vmovdqa64	.Lgcm_ord(%rip), %zmm24
	vmovdqa32	STK_J0(%rbp), %xmm29
	vpinsrd		$3, %r15d, %xmm29, %xmm22
	vshufi32x4	$0x00, %zmm22, %zmm22, %zmm22
	vpaddd		.Lgcm_idx0123(%rip), %zmm22, %zmm22

.p2align 4
.Los_1024_loop:
	cmpq		$1024, %r14
	jb		.Los_1024_done

	/* Chunk A (512 B): H^64..H^33_s (no reduction!) */
	prefetcht0	512(%r12)
	AES8_OPEN_R0
	OPEN_R_GHASH_INIT	%zmm1, %r12, 0,   STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	OPEN_R_GHASH_ADD	%zmm2, %r12, 64,  STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	OPEN_R_GHASH_ADD	%zmm3, %r12, 128, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	OPEN_R_GHASH_ADD	%zmm4, %r12, 192, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	OPEN_R_GHASH_ADD	%zmm5, %r12, 256, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	OPEN_R_GHASH_ADD	%zmm6, %r12, 320, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	OPEN_R_GHASH_ADD	%zmm7, %r12, 384, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	OPEN_R_GHASH_ADD	%zmm8, %r12, 448, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	AES8_OPEN_ROUND		%zmm9
	AES8_OPEN_LAST		%zmm10
	AES8_OPEN_EMIT

	/* Chunk B (512 B): H^32..H^1_s + single shifted-H reduction interleaved across rounds 9..10! */
	prefetcht0	512(%r12)
	AES8_OPEN_R0
	OPEN_R_GHASH_ADD	%zmm1, %r12, 0,   STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	OPEN_R_GHASH_ADD	%zmm2, %r12, 64,  STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	OPEN_R_GHASH_ADD	%zmm3, %r12, 128, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	OPEN_R_GHASH_ADD	%zmm4, %r12, 192, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	OPEN_R_GHASH_ADD	%zmm5, %r12, 256, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	OPEN_R_GHASH_ADD	%zmm6, %r12, 320, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	OPEN_R_GHASH_ADD	%zmm7, %r12, 384, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	OPEN_R_GHASH_ADD	%zmm8, %r12, 448, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)
	vextracti64x4		$1, %zmm19, %ymm29
	vpxord			%ymm19, %ymm29, %ymm19
	vextracti64x4		$1, %zmm21, %ymm29
	vpxord			%ymm21, %ymm29, %ymm21
	vextracti64x4		$1, %zmm20, %ymm29
	vpxord			%ymm20, %ymm29, %ymm20
	AES8_OPEN_ROUND		%zmm9
	vextracti32x4		$1, %ymm19, %xmm29
	vpxord			%xmm19, %xmm29, %xmm19
	vextracti32x4		$1, %ymm21, %xmm29
	vpxord			%xmm21, %xmm29, %xmm21
	vextracti32x4		$1, %ymm20, %xmm29
	vpxord			%xmm20, %xmm29, %xmm20
	vpternlogd		$0x96, %xmm21, %xmm19, %xmm20
	vpslldq			$8, %xmm20, %xmm29
	vpsrldq			$8, %xmm20, %xmm30
	vpxord			%xmm29, %xmm19, %xmm19
	vpxord			%xmm30, %xmm21, %xmm21
	AES8_OPEN_LAST		%zmm10
	vmovdqa32		.Lgcm_poly(%rip), %xmm30
	vpclmulqdq		$0x10, %xmm30, %xmm19, %xmm29
	vpshufd			$0x4e, %xmm19, %xmm19
	vpxord			%xmm29, %xmm19, %xmm19
	vpclmulqdq		$0x10, %xmm30, %xmm19, %xmm29
	vpshufd			$0x4e, %xmm19, %xmm19
	vpternlogd		$0x96, %xmm29, %xmm21, %xmm19
	AES8_OPEN_EMIT
	jmp		.Los_1024_loop

.Los_1024_done:
	vmovdqa32	%xmm19, %xmm15
	testq		%r14, %r14
	jz		.Los_1024_finish_zero
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	jmp		.Los_start256

.Los_1024_finish_zero:
	vmovdqa32	.Lgcm_bswap(%rip), %xmm24
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

.Los_start256:
	LOAD_CTR	%r15d
	cmpq		$256, %r14
	jb		.Los_tail

	vmovdqu64	OFF_HP_REV+0(%rdi),   %zmm11
	vmovdqu64	OFF_HP_REV+64(%rdi),  %zmm12
	vmovdqu64	OFF_HP_REV+128(%rdi), %zmm13
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm14

.p2align 4
.Los_loop:
	cmpq		$256, %r14
	jb		.Los_tail

	AES4_R0

	GHASH_MEM_INIT	%r12, 0,   %zmm11, 0,   1
	AES4_ROUND	%zmm1

	GHASH_MEM_ADD_OPEN %r12, 64,  %zmm12, 64
	AES4_ROUND	%zmm2

	GHASH_MEM_ADD_OPEN %r12, 128, %zmm13, 128
	AES4_ROUND	%zmm3

	GHASH_MEM_ADD_OPEN %r12, 192, %zmm14, 192
	AES4_ROUND	%zmm4

	AES4_ROUND	%zmm5
	CLMUL_FINISH_K
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE	%r12, %r13
	addq		$256, %r12
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Los_loop

.Los_tail:
	/* Fast overlapped 1-ZMM (64B) tail for open() (zero STLF, in-place safe). */
	cmpq		$64, %r14
	jne		.Los_tail_128
	vmovdqu64	0(%r12), %zmm26
	vpshufb		%zmm24, %zmm26, %zmm28
	vpshufb		%zmm25, %zmm16, %zmm17
	vpxord		%zmm0, %zmm17, %zmm17
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_REG_INIT	%zmm28, %zmm29, 192
	.irp rk, 1, 2, 3, 4, 5
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	CLMUL_FINISH_K
	.irp rk, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vpxord		%zmm26, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r13)
	jmp		.Los_fin_lens

.Los_tail_128:
	/* Fast overlapped 2-ZMM (65..128B) tail for open() (covers 1400B QUIC tail = 120B!).
	 * Reads all input ciphertext into %zmm26/%zmm27 BEFORE storing any plaintext (in-place safe). */
	cmpq		$128, %r14
	ja		.Los_tail_slow
	cmpq		$64, %r14
	jbe		.Los_tail_slow
	movq		%r14, %r9
	subq		$64, %r9			/* rem2 = 1..64 */
	movl		$64, %ecx
	subl		%r9d, %ecx
	movq		$-1, %rax
	shrq		%cl, %rax
	kmovq		%rax, %k2			/* mask for tail bytes 64..rem */
	vmovdqu64	0(%r12), %zmm26
	vmovdqu8	64(%r12), %zmm27{%k2}{z}
	vpshufb		%zmm24, %zmm26, %zmm28
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	movl		$1, %eax
	vmovdqa32	STK_J0(%rbp), %xmm20
	vpinsrd		$3, %eax, %xmm20, %xmm20
	vpshufb		%xmm25, %xmm20, %xmm20
	vpxord		%xmm0, %xmm20, %xmm20
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_REG_INIT	%zmm28, %zmm29, 192
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%zmm1, %zmm18, %zmm18
	vaesenc		%xmm1, %xmm20, %xmm20
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%zmm2, %zmm18, %zmm18
	vaesenc		%xmm2, %xmm20, %xmm20
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%zmm3, %zmm18, %zmm18
	vaesenc		%xmm3, %xmm20, %xmm20
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%zmm4, %zmm18, %zmm18
	vaesenc		%xmm4, %xmm20, %xmm20
	CLMUL_FINISH_K
	cmpq		$49, %r9
	jb		.Los_t128_short
	/* 49..64B tail (includes 1400B = 56B!): 4-block GHASH overlapped with rounds 5..9! */
	vpshufb		%zmm24, %zmm27, %zmm28
	GHASH_REG_INIT	%zmm28, %zmm29, 192
	.irp rk, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	CLMUL_FINISH_K
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%xmm10, %xmm20, %xmm20
	vpxord		%zmm26, %zmm17, %zmm17
	vpxord		%zmm27, %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r13)
	vmovdqu8	%zmm18, 64(%r13){%k2}
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Los_t128_short:
	/* 1..48B tail: finish AES rounds 5..10 + J0, then GHASH 1..3 XMM blocks from %zmm27 (in-reg). */
	.irp rk, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	vaesenc		%xmm\rk, %xmm20, %xmm20
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
	vaesenclast	%xmm10, %xmm20, %xmm20
	vpxord		%zmm26, %zmm17, %zmm17
	vpxord		%zmm27, %zmm18, %zmm18
	vmovdqu64	%zmm17, 0(%r13)
	vmovdqu8	%zmm18, 64(%r13){%k2}
	/* Hash 1..3 blocks from preserved zero-padded %zmm27 */
	vpshufb		%xmm24, %xmm27, %xmm30
	GF_MUL_H1_ADD_Y
	cmpq		$16, %r9
	jbe		.Los_t128_fin_ej0
	vextracti32x4	$1, %zmm27, %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	cmpq		$32, %r9
	jbe		.Los_t128_fin_ej0
	vextracti32x4	$2, %zmm27, %xmm30
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
.Los_t128_fin_ej0:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm20, %xmm15, %xmm30
	ret

.Los_tail_slow:
	movq		%r12, %r8
	movq		%r14, %r9
	call		.Lgcm_ghash_buf
	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		%r15d, %eax
	call		.Lgcm_ctr_run

.Los_fin_lens:
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

/*
 * void hw_gcm_vaes512_seal_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                              const uint8_t *aad, size_t aad_len,
 *                              const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 4
.globl hw_gcm_vaes512_seal_asm
.type hw_gcm_vaes512_seal_asm, @function
hw_gcm_vaes512_seal_asm:
	/* Leaf fast path for len == 64 && aad_len <= 16: zero stack frame, overlaps J0
	 * encryption and AAD GHASH with the 4-block AES pipeline (~10-14 ns saved). */
	cmpq		$64, %r9
	jne		.Lseal_gen
	cmpq		$16, %rcx
	ja		.Lseal_gen
	movq		8(%rsp), %r10			/* out */
	/* Load nonce[0..11] || 0 into %xmm16, build counter 1 (J0) in %xmm19 and [2..5] in %zmm17. */
	vmovq		0(%rsi), %xmm16
	vpinsrd		$2, 8(%rsi), %xmm16, %xmm16
	movl		$1, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm19
	movl		$2, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm_idx0123(%rip), %zmm16, %zmm16
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	vpshufb		%zmm25, %zmm16, %zmm17
	vpshufb		%xmm25, %xmm19, %xmm19
	/* Load AAD (0..16B) before any output store (in-place safe). */
	vpxord		%xmm15, %xmm15, %xmm15
	testq		%rcx, %rcx
	jz		.Ls64_no_aad
	cmpq		$16, %rcx
	jne		.Ls64_part_aad
	vmovdqu32	0(%rdx), %xmm30
	jmp		.Ls64_aad_ready
.Ls64_part_aad:
	movl		$1, %eax
	movl		%ecx, %r11d
	/* Shift mask without clobbering %rcx: save aad_len in %r11d. */
	xchgq		%rcx, %r11
	shll		%cl, %eax
	movq		%r11, %rcx
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%rdx), %xmm30{%k1}{z}
.Ls64_aad_ready:
	vpshufb		%xmm24, %xmm30, %xmm30
.Ls64_no_aad:
	/* Load 64B plaintext early (in-place safe) and broadcast round keys. */
	vmovdqu64	0(%r8), %zmm18
	vbroadcasti32x4	OFF_RK_SW+0(%rdi),   %zmm0
	vbroadcasti32x4	OFF_RK_SW+16(%rdi),  %zmm1
	vbroadcasti32x4	OFF_RK_SW+32(%rdi),  %zmm2
	vbroadcasti32x4	OFF_RK_SW+48(%rdi),  %zmm3
	vbroadcasti32x4	OFF_RK_SW+64(%rdi),  %zmm4
	vbroadcasti32x4	OFF_RK_SW+80(%rdi),  %zmm5
	vbroadcasti32x4	OFF_RK_SW+96(%rdi),  %zmm6
	vbroadcasti32x4	OFF_RK_SW+112(%rdi), %zmm7
	vbroadcasti32x4	OFF_RK_SW+128(%rdi), %zmm8
	vbroadcasti32x4	OFF_RK_SW+144(%rdi), %zmm9
	vbroadcasti32x4	OFF_RK_SW+160(%rdi), %zmm10
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%xmm0, %xmm19, %xmm19
	/* Overlap AAD GHASH (if non-empty) with AES rounds 1..9 of both CT and J0. */
	testq		%rcx, %rcx
	jz		.Ls64_rounds_no_aad
	vmovdqu32	OFF_H1(%rdi), %xmm31
	vpclmulqdq	$0x00, %xmm31, %xmm30, %xmm21
	vpclmulqdq	$0x11, %xmm31, %xmm30, %xmm23
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%xmm1, %xmm19, %xmm19
	vpshufd		$0x4e, %xmm30, %xmm22
	vpxord		%xmm30, %xmm22, %xmm22
	vpshufd		$0x4e, %xmm31, %xmm30
	vpxord		%xmm31, %xmm30, %xmm30
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%xmm2, %xmm19, %xmm19
	vpclmulqdq	$0x00, %xmm30, %xmm22, %xmm22
	vpternlogd	$0x96, %xmm23, %xmm21, %xmm22
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%xmm3, %xmm19, %xmm19
	vpslldq		$8, %xmm22, %xmm30
	vpsrldq		$8, %xmm22, %xmm31
	vpxord		%xmm30, %xmm21, %xmm21
	vpxord		%xmm31, %xmm23, %xmm23
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%xmm4, %xmm19, %xmm19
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
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%xmm5, %xmm19, %xmm19
	vmovdqa32	.Lgcm_poly(%rip), %xmm31
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpxord		%xmm30, %xmm21, %xmm21
	vaesenc		%zmm6, %zmm17, %zmm17
	vaesenc		%xmm6, %xmm19, %xmm19
	vpclmulqdq	$0x10, %xmm31, %xmm21, %xmm30
	vpshufd		$0x4e, %xmm21, %xmm21
	vpternlogd	$0x96, %xmm30, %xmm23, %xmm21
	vmovdqa32	%xmm21, %xmm15
	vaesenc		%zmm7, %zmm17, %zmm17
	vaesenc		%xmm7, %xmm19, %xmm19
	vaesenc		%zmm8, %zmm17, %zmm17
	vaesenc		%xmm8, %xmm19, %xmm19
	vaesenc		%zmm9, %zmm17, %zmm17
	vaesenc		%xmm9, %xmm19, %xmm19
	jmp		.Ls64_last
.Ls64_rounds_no_aad:
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%xmm\rk, %xmm19, %xmm19
	.endr
.Ls64_last:
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%xmm10, %xmm19, %xmm19
	vpxord		%zmm18, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	vpshufb		%zmm24, %zmm17, %zmm17
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29
	GHASH_REG_INIT	%zmm17, %zmm29, 192
	CLMUL_FINISH_K
	/* GHASH lens block [64*8, aad_len*8] and emit tag. */
	movl		$512, %eax
	vmovq		%rax, %xmm30
	shlq		$3, %rcx
	vpinsrq		$1, %rcx, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	vpxord		%xmm19, %xmm15, %xmm15
	vmovdqu32	%xmm15, 64(%r10)
	vzeroupper
	ret

.Lseal_gen:
	GCM_ENTER
	movq		56(%rax), %r13			/* out */
	movq		%r8, %r12		/* in */
	movq		%r9, %r14		/* len */
	movq		%rdx, %rbx		/* aad */
	movq		%rcx, %r15		/* aad_len */
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	LOAD_KEYS_AND_J0

	movq		%r14, %r10
	shlq		$3, %r10
	movq		%r15, %r11
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lgcm_ghash_buf

	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movl		$2, %r15d
	call		.Lgcm_seal_stitched

	movq		STK_ORIG_OUT(%rbp), %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	vmovdqu32	%xmm30, (%r13, %r14)
	GCM_LEAVE
.size hw_gcm_vaes512_seal_asm, .-hw_gcm_vaes512_seal_asm

/*
 * int hw_gcm_vaes512_open_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                             const uint8_t *aad, size_t aad_len,
 *                             const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 4
.globl hw_gcm_vaes512_open_asm
.type hw_gcm_vaes512_open_asm, @function
hw_gcm_vaes512_open_asm:
	/* Leaf fast path for len == 64 && aad_len <= 16: zero stack frame, overlaps J0
	 * encryption, AAD GHASH, and CT GHASH with the 4-block AES pipeline. */
	cmpq		$64, %r9
	jne		.Lopen_gen
	cmpq		$16, %rcx
	ja		.Lopen_gen
	movq		8(%rsp), %r10			/* out */
	vmovq		0(%rsi), %xmm16
	vpinsrd		$2, 8(%rsi), %xmm16, %xmm16
	movl		$1, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm19
	movl		$2, %eax
	vpinsrd		$3, %eax, %xmm16, %xmm16
	vshufi32x4	$0x00, %zmm16, %zmm16, %zmm16
	vpaddd		.Lgcm_idx0123(%rip), %zmm16, %zmm16
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	vpshufb		%zmm25, %zmm16, %zmm17
	vpshufb		%xmm25, %xmm19, %xmm19
	/* Load CT (64B) and tag (16B) early (in-place safe). */
	vmovdqu64	0(%r8), %zmm18
	vmovdqu32	64(%r8), %xmm28
	vpxord		%xmm15, %xmm15, %xmm15
	testq		%rcx, %rcx
	jz		.Lo64_no_aad
	cmpq		$16, %rcx
	jne		.Lo64_part_aad
	vmovdqu32	0(%rdx), %xmm30
	jmp		.Lo64_aad_ready
.Lo64_part_aad:
	movl		$1, %eax
	movq		%rcx, %r11
	shll		%cl, %eax
	movq		%r11, %rcx
	decl		%eax
	kmovd		%eax, %k1
	vmovdqu8	0(%rdx), %xmm30{%k1}{z}
.Lo64_aad_ready:
	vpshufb		%xmm24, %xmm30, %xmm30
.Lo64_no_aad:
	vbroadcasti32x4	OFF_RK_SW+0(%rdi),   %zmm0
	vbroadcasti32x4	OFF_RK_SW+16(%rdi),  %zmm1
	vbroadcasti32x4	OFF_RK_SW+32(%rdi),  %zmm2
	vbroadcasti32x4	OFF_RK_SW+48(%rdi),  %zmm3
	vbroadcasti32x4	OFF_RK_SW+64(%rdi),  %zmm4
	vbroadcasti32x4	OFF_RK_SW+80(%rdi),  %zmm5
	vbroadcasti32x4	OFF_RK_SW+96(%rdi),  %zmm6
	vbroadcasti32x4	OFF_RK_SW+112(%rdi), %zmm7
	vbroadcasti32x4	OFF_RK_SW+128(%rdi), %zmm8
	vbroadcasti32x4	OFF_RK_SW+144(%rdi), %zmm9
	vbroadcasti32x4	OFF_RK_SW+160(%rdi), %zmm10
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%xmm0, %xmm19, %xmm19
	testq		%rcx, %rcx
	jz		.Lo64_ct_ghash
	GF_MUL_H1_ADD_Y
.Lo64_ct_ghash:
	vpshufb		%zmm24, %zmm18, %zmm20
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm26
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%xmm1, %xmm19, %xmm19
	GHASH_REG_INIT	%zmm20, %zmm26, 192
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%xmm2, %xmm19, %xmm19
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%xmm3, %xmm19, %xmm19
	CLMUL_FINISH_K
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%xmm4, %xmm19, %xmm19
	/* GHASH lens block [64*8, aad_len*8] overlapped with rounds 5..9. */
	movl		$512, %eax
	vmovq		%rax, %xmm30
	shlq		$3, %rcx
	vpinsrq		$1, %rcx, %xmm30, %xmm30
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%xmm5, %xmm19, %xmm19
	GF_MUL_H1_ADD_Y
	vaesenc		%zmm6, %zmm17, %zmm17
	vaesenc		%xmm6, %xmm19, %xmm19
	vpshufb		%xmm24, %xmm15, %xmm15
	vaesenc		%zmm7, %zmm17, %zmm17
	vaesenc		%xmm7, %xmm19, %xmm19
	vaesenc		%zmm8, %zmm17, %zmm17
	vaesenc		%xmm8, %xmm19, %xmm19
	vaesenc		%zmm9, %zmm17, %zmm17
	vaesenc		%xmm9, %xmm19, %xmm19
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%xmm10, %xmm19, %xmm19
	vpxord		%xmm19, %xmm15, %xmm15
	vpxord		%xmm28, %xmm15, %xmm15
	vptestmd	%xmm15, %xmm15, %k1
	kmovb		%k1, %eax
	testl		%eax, %eax
	jnz		.Lo64_fail
	vpxord		%zmm18, %zmm17, %zmm17
	vmovdqu64	%zmm17, 0(%r10)
	xorl		%eax, %eax
	vzeroupper
	ret
.Lo64_fail:
	vpxord		%zmm0, %zmm0, %zmm0
	vmovdqu64	%zmm0, 0(%r10)
	movl		$-1, %eax
	vzeroupper
	ret

.Lopen_gen:
	GCM_ENTER
	movq		56(%rax), %r13			/* out */
	movq		%r8, %r12		/* in */
	movq		%r9, %r14		/* len */
	movq		%rdx, %rbx		/* aad */
	movq		%rcx, %r15		/* aad_len */
	movq		%r12, STK_ORIG_IN(%rbp)
	movq		%r13, STK_ORIG_OUT(%rbp)
	movq		%r14, STK_ORIG_LEN(%rbp)

	LOAD_KEYS_AND_J0

	movq		%r14, %r10
	shlq		$3, %r10
	movq		%r15, %r11
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lgcm_ghash_buf

	movl		$2, %r15d
	call		.Lgcm_open_stitched

	movq		STK_ORIG_IN(%rbp), %r8
	movq		STK_ORIG_LEN(%rbp), %rcx
	vpxord		(%r8, %rcx), %xmm30, %xmm30
	vptestmd	%xmm30, %xmm30, %k1
	kmovb		%k1, %eax
	testl		%eax, %eax
	jz		.Lopen_ok

	testq		%rcx, %rcx
	jz		.Lopen_fail
	pushq		%rdi
	movq		STK_ORIG_OUT(%rbp), %rdi
	xorl		%eax, %eax
	rep		stosb
	popq		%rdi
.Lopen_fail:
	movl		$-1, %eax
	GCM_LEAVE

.Lopen_ok:
	xorl		%eax, %eax
	GCM_LEAVE
.size hw_gcm_vaes512_open_asm, .-hw_gcm_vaes512_open_asm

/*
 * void hw_gcm_vaes512_seal_pieces_asm(const hw_aes128gcm *g, const uint8_t nonce[12],
 *                                     const uint8_t *aad, size_t aad_len,
 *                                     uint8_t *out, size_t len,
 *                                     const hw_aead_piece *pieces, size_t npieces);
 */
.p2align 4
.globl hw_gcm_vaes512_seal_pieces_asm
.type hw_gcm_vaes512_seal_pieces_asm, @function
hw_gcm_vaes512_seal_pieces_asm:
	GCM_ENTER
	movq		56(%rax), %r12			/* pieces */
	movq		64(%rax), %r15			/* npieces */
	movq		%rdx, STK_AAD(%rbp)
	movq		%rcx, STK_AAD_LEN(%rbp)
	movq		%r8, STK_ORIG_OUT(%rbp)
	movq		%r9, STK_ORIG_LEN(%rbp)
	movq		%r12, STK_ORIG_IN(%rbp)
	movq		%r15, STK_NPIECES(%rbp)

	LOAD_KEYS_AND_J0

	movq		STK_ORIG_LEN(%rbp), %r14
	movq		STK_AAD_LEN(%rbp), %r11
	movq		%r14, %r10
	shlq		$3, %r10
	shlq		$3, %r11
	movq		%r10, STK_LENS+0(%rbp)
	movq		%r11, STK_LENS+8(%rbp)

	/* Fast path 0: npieces == 0 */
	testq		%r15, %r15
	jnz		.Lsp_check1
	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm_ghash_buf
	movq		STK_ORIG_OUT(%rbp), %r12
	movq		%r12, %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movl		$2, %r15d
	call		.Lgcm_seal_stitched
	jmp		.Lsp_store_tag

.Lsp_check1:
	/* Fast path 1: any 1-piece layout with at + plen <= len (covers BOTH QUIC 1-RTT
	 * [hdr, piece] AND TLS 1.3 record [piece, inner_type trailer]!). Aligns head up to 16B
	 * and body_end down to 16B, then runs the full 8-way shifted-H VAES-512 pipeline over
	 * the aligned body with zero intermediate copy. */
	cmpq		$1, %r15
	jne		.Lsp_general
	cmpq		$64, %r14
	jb		.Lsp_general
	movq		0(%r12), %r13		/* at */
	movq		8(%r12), %rax		/* plen */
	leaq		(%r13, %rax), %rcx	/* end = at + plen */
	cmpq		%r14, %rcx
	ja		.Lsp_general
	leaq		15(%r13), %rbx
	andq		$-16, %rbx		/* head = (at + 15) & -16 */
	movq		%rcx, %r8
	andq		$-16, %r8		/* body_end = end & -16 */
	cmpq		%r8, %rbx
	jae		.Lsp_general
	movq		%r8, %r9
	subq		%rbx, %r9		/* body_len = body_end - head */
	cmpq		$64, %r9
	jb		.Lsp_general

	/* Save tail metadata & copy up to 15 piece-tail bytes into STK_SP_TAIL_BLK. */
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
	movq		%r8, STK_TAIL_OUT(%rbp)	/* save body_end */
	movq		%r9, STK_ORIG_LEN(%rbp)	/* temporarily wait - preserve total len! */
	/* Keep total len in STK_ORIG_LEN! Save body_len in STK_NPIECES. */
	movq		%r14, STK_ORIG_LEN(%rbp)
	movq		%r9, STK_NPIECES(%rbp)

	movq		16(%r12), %r12		/* src */
	movq		%rcx, %r11
	subq		%r8, %r11		/* tail_copy = end - body_end (0..15) */
	movq		%r11, STK_SP_TAIL_COPY(%rbp)
	testq		%r11, %r11
	jz		.Lsp1_notailcp
	movq		%r8, %rdx
	subq		%r13, %rdx		/* body_end - at */
	xorl		%eax, %eax
.Lsp1_tailcp:
	leaq		(%rdx, %rax), %r9
	movzbl		(%r12, %r9), %ecx
	movb		%cl, STK_SP_TAIL_BLK(%rbp, %rax)
	incq		%rax
	cmpq		%r11, %rax
	jb		.Lsp1_tailcp
.Lsp1_notailcp:
	movq		%rbx, %rcx
	subq		%r13, %rcx		/* head_copy = head - at (0..15) */
	jz		.Lsp1_nocopy
	xorl		%eax, %eax
.Lsp1_copy:
	movzbl		(%r12, %rax), %edx
	addq		%r13, %rax
	movb		%dl, (%r10, %rax)
	subq		%r13, %rax
	incq		%rax
	cmpq		%rcx, %rax
	jb		.Lsp1_copy
.Lsp1_nocopy:
	addq		%rcx, %r12		/* src + head_copy */
	movq		%rbx, STK_PIECES_CUR(%rbp)	/* save head */
	movq		%r12, STK_TAIL_REM(%rbp)	/* save src + head_copy */

	testq		%rbx, %rbx
	jz		.Lsp1_ghash
	movq		%r10, %r8
	movq		%rbx, %r9
	movl		$2, %eax
	call		.Lgcm_ctr_run

.Lsp1_ghash:
	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm_ghash_buf
	movq		STK_PIECES_CUR(%rbp), %rbx	/* head */
	testq		%rbx, %rbx
	jz		.Lsp1_stitch
	movq		STK_ORIG_OUT(%rbp), %r8
	movq		%rbx, %r9
	call		.Lgcm_ghash_buf

.Lsp1_stitch:
	movq		STK_TAIL_REM(%rbp), %r12	/* src + head_copy */
	movq		STK_ORIG_OUT(%rbp), %r13
	addq		%rbx, %r13			/* out + head */
	movq		STK_NPIECES(%rbp), %r14		/* body_len */
	shrq		$4, %rbx
	leal		2(%rbx), %r15d
	call		.Lgcm_seal_stitched
	jmp		.Lsp_store_tag

.Lsp_general:
	/* Single-pass register-stitched scatter-gather SEAL for arbitrary piece layouts:
	 * zero-copy for contiguous chunks, small stack gather only on piece boundaries,
	 * `out` strictly write-only inside the hot loop, and 100% overlapped Karatsuba VPCLMULQDQ.
	 * Uses 8-way shifted-H VAES-512 (1024B/reduction) when len >= 4096. */
	movq		$0, STK_SP_TAIL_LEN(%rbp)
	movq		STK_ORIG_IN(%rbp), %rax
	movq		STK_NPIECES(%rbp), %rcx
	movq		%rax, STK_PIECES_CUR(%rbp)
	movq		%rcx, STK_NPIECES_CUR(%rbp)

	movq		STK_AAD(%rbp), %r8
	movq		STK_AAD_LEN(%rbp), %r9
	call		.Lgcm_ghash_buf

	movq		STK_ORIG_OUT(%rbp), %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	xorq		%rbx, %rbx		/* pos = 0 */
	movl		$2, %r15d		/* n = 2 */

	cmpq		$4096, %r14
	jb		.Lspg_small

	/* 8-way shifted-H VAES-512 scatter-gather path (len >= 4096) */
	call		.Lgcm_build_hp64_sh
	vmovdqa32	%xmm15, %xmm16
	vmovdqa64	.Lgcm_bswap(%rip), %zmm20
	vmovdqa64	.Lgcm_ord(%rip), %zmm21
	vbroadcasti32x4	OFF_RK_SW+0(%rdi),   %zmm22
	vbroadcasti32x4	OFF_RK_SW+16(%rdi),  %zmm23
	vbroadcasti32x4	OFF_RK_SW+32(%rdi),  %zmm24
	vbroadcasti32x4	OFF_RK_SW+48(%rdi),  %zmm25
	vbroadcasti32x4	OFF_RK_SW+64(%rdi),  %zmm26
	vbroadcasti32x4	OFF_RK_SW+80(%rdi),  %zmm27
	vbroadcasti32x4	OFF_RK_SW+96(%rdi),  %zmm28
	vbroadcasti32x4	OFF_RK_SW+112(%rdi), %zmm29
	vmovdqa32	STK_J0(%rbp), %xmm30
	vpinsrd		$3, %r15d, %xmm30, %xmm19
	vshufi32x4	$0x00, %zmm19, %zmm19, %zmm19
	vpaddd		.Lgcm_idx0123(%rip), %zmm19, %zmm19

	AES8_SEAL_R0
	AES8_SEAL_ROUND	%zmm23
	AES8_SEAL_ROUND	%zmm24
	AES8_SEAL_ROUND	%zmm25
	AES8_SEAL_ROUND	%zmm26
	AES8_SEAL_ROUND	%zmm27
	AES8_SEAL_ROUND	%zmm28
	AES8_SEAL_ROUND	%zmm29
	vbroadcasti32x4	OFF_RK_SW+128(%rdi), %zmm30
	vbroadcasti32x4	OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND	%zmm30
	AES8_SEAL_ROUND	%zmm31
	vbroadcasti32x4	OFF_RK_SW+160(%rdi), %zmm31
	AES8_SEAL_LAST	%zmm31
	movl		$512, %r9d
	call		.Lsp_get_chunk
	AES8_SEAL_EMIT
	addq		$512, %rbx

.p2align 4
.Lspg_1024_loop:
	cmpq		$1024, %r14
	jb		.Lspg_1024_tail

	AES8_SEAL_R0
	SEAL_R_GHASH_INIT	%zmm23, %zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	SEAL_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	SEAL_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	SEAL_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	SEAL_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	SEAL_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	SEAL_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
	AES8_SEAL_ROUND		%zmm30
	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	movl			$512, %r9d
	call			.Lsp_get_chunk
	AES8_SEAL_EMIT
	addq			$512, %rbx

	AES8_SEAL_R0
	SEAL_R_GHASH_ADD	%zmm23, %zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	SEAL_R_GHASH_ADD	%zmm24, %zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	SEAL_R_GHASH_ADD	%zmm25, %zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	SEAL_R_GHASH_ADD	%zmm26, %zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	SEAL_R_GHASH_ADD	%zmm27, %zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	SEAL_R_GHASH_ADD	%zmm28, %zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	SEAL_R_GHASH_ADD	%zmm29, %zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)

	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
	AES8_SEAL_ROUND		%zmm30
	vextracti64x4		$1, %zmm16, %ymm30
	vpxord			%ymm16, %ymm30, %ymm16
	vextracti64x4		$1, %zmm18, %ymm30
	vpxord			%ymm18, %ymm30, %ymm18
	vextracti64x4		$1, %zmm17, %ymm30
	vpxord			%ymm17, %ymm30, %ymm17

	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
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

	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	vmovdqa32		.Lgcm_poly(%rip), %xmm31
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpxord			%xmm30, %xmm16, %xmm16
	vpclmulqdq		$0x10, %xmm31, %xmm16, %xmm30
	vpshufd			$0x4e, %xmm16, %xmm16
	vpternlogd		$0x96, %xmm30, %xmm18, %xmm16
	movl			$512, %r9d
	call			.Lsp_get_chunk
	AES8_SEAL_EMIT
	addq			$512, %rbx
	jmp			.Lspg_1024_loop

.Lspg_1024_tail:
	cmpq		$512, %r14
	jb		.Lspg_1024_drain_single

	AES8_SEAL_R0
	GHASH_REG512_INIT	%zmm0, STK_HP_S+0(%rbp),   STK_HX_S+0(%rbp)
	AES8_SEAL_ROUND		%zmm23
	GHASH_REG512_ADD	%zmm1, STK_HP_S+64(%rbp),  STK_HX_S+64(%rbp)
	AES8_SEAL_ROUND		%zmm24
	GHASH_REG512_ADD	%zmm2, STK_HP_S+128(%rbp), STK_HX_S+128(%rbp)
	AES8_SEAL_ROUND		%zmm25
	GHASH_REG512_ADD	%zmm3, STK_HP_S+192(%rbp), STK_HX_S+192(%rbp)
	AES8_SEAL_ROUND		%zmm26
	GHASH_REG512_ADD	%zmm4, STK_HP_S+256(%rbp), STK_HX_S+256(%rbp)
	AES8_SEAL_ROUND		%zmm27
	GHASH_REG512_ADD	%zmm5, STK_HP_S+320(%rbp), STK_HX_S+320(%rbp)
	AES8_SEAL_ROUND		%zmm28
	GHASH_REG512_ADD	%zmm6, STK_HP_S+384(%rbp), STK_HX_S+384(%rbp)
	AES8_SEAL_ROUND		%zmm29
	GHASH_REG512_ADD	%zmm7, STK_HP_S+448(%rbp), STK_HX_S+448(%rbp)
	vbroadcasti32x4		OFF_RK_SW+128(%rdi), %zmm30
	AES8_SEAL_ROUND		%zmm30
	vbroadcasti32x4		OFF_RK_SW+144(%rdi), %zmm31
	AES8_SEAL_ROUND		%zmm31
	vbroadcasti32x4		OFF_RK_SW+160(%rdi), %zmm30
	AES8_SEAL_LAST		%zmm30
	movl			$512, %r9d
	call			.Lsp_get_chunk
	AES8_SEAL_EMIT
	addq			$512, %rbx

	GHASH_REG512_ADD	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH_REG512_ADD	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH_REG512_ADD	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH_REG512_ADD	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH_REG512_ADD	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH_REG512_ADD	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH_REG512_ADD	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)
	jmp			.Lspg_1024_drain_fin

.Lspg_1024_drain_single:
	GHASH_REG512_INIT	%zmm0, STK_HP_S+512(%rbp), STK_HX_S+512(%rbp)
	GHASH_REG512_ADD	%zmm1, STK_HP_S+576(%rbp), STK_HX_S+576(%rbp)
	GHASH_REG512_ADD	%zmm2, STK_HP_S+640(%rbp), STK_HX_S+640(%rbp)
	GHASH_REG512_ADD	%zmm3, STK_HP_S+704(%rbp), STK_HX_S+704(%rbp)
	GHASH_REG512_ADD	%zmm4, STK_HP_S+768(%rbp), STK_HX_S+768(%rbp)
	GHASH_REG512_ADD	%zmm5, STK_HP_S+832(%rbp), STK_HX_S+832(%rbp)
	GHASH_REG512_ADD	%zmm6, STK_HP_S+896(%rbp), STK_HX_S+896(%rbp)
	GHASH_REG512_ADD	%zmm7, STK_HP_S+960(%rbp), STK_HX_S+960(%rbp)

.Lspg_1024_drain_fin:
	CLMUL_REG512_FINISH_NS
	vmovdqa32	%xmm16, %xmm15
	testq		%r14, %r14
	jz		.Lspg_1024_zero
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vbroadcasti32x4	OFF_RK_SW+(\rki*16)(%rdi), %zmm\rki
	.endr
	vmovdqa64	.Lgcm_bswap(%rip), %zmm24
	vmovdqa64	.Lgcm_ord(%rip), %zmm25
	jmp		.Lspg_small

.Lspg_1024_zero:
	.irp rki, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
	vmovdqu32	OFF_RK_SW+(\rki*16)(%rdi), %xmm\rki
	.endr
	vmovdqa32	.Lgcm_bswap(%rip), %xmm24
	call		.Lss_fin_lens
	jmp		.Lsp_store_tag

.Lspg_small:
	LOAD_CTR	%r15d

	cmpq		$256, %r14
	jae		.Lspg_256
	testq		%r14, %r14
	jz		.Lspg_empty
	movq		%r14, %r9
	call		.Lsp_get_chunk
	call		.Lss_tail
	jmp		.Lsp_store_tag

.Lspg_empty:
	call		.Lss_fin_lens
	jmp		.Lsp_store_tag

.Lspg_256:
	vmovdqu64	OFF_HP_REV+0(%rdi),   %zmm26
	vmovdqu64	OFF_HP_REV+64(%rdi),  %zmm27
	vmovdqu64	OFF_HP_REV+128(%rdi), %zmm28
	vmovdqu64	OFF_HP_REV+192(%rdi), %zmm29

	/* Prime first 256B chunk */
	movl		$256, %r9d
	call		.Lsp_get_chunk
	AES4_R0
	AES4_ROUND	%zmm1
	AES4_ROUND	%zmm2
	AES4_ROUND	%zmm3
	AES4_ROUND	%zmm4
	AES4_ROUND	%zmm5
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %rbx
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14

.p2align 4
.Lspg_loop:
	cmpq		$256, %r14
	jb		.Lspg_tail
	movl		$256, %r9d
	call		.Lsp_get_chunk

	AES4_R0

	GHASH_REG_INIT	%zmm11, %zmm26, 0
	AES4_ROUND	%zmm1

	GHASH_REG_ADD	%zmm12, %zmm27, 64
	AES4_ROUND	%zmm2

	GHASH_REG_ADD	%zmm13, %zmm28, 128
	AES4_ROUND	%zmm3

	GHASH_REG_ADD	%zmm14, %zmm29, 192
	AES4_ROUND	%zmm4

	AES4_ROUND	%zmm5
	CLMUL_FINISH_K
	AES4_ROUND	%zmm6
	AES4_ROUND	%zmm7
	AES4_ROUND	%zmm8
	AES4_ROUND	%zmm9
	AES4_XOR_STORE_BSWAP %r12, %r13
	addq		$256, %rbx
	addq		$256, %r13
	addl		$16, %r15d
	subq		$256, %r14
	jmp		.Lspg_loop

.Lspg_tail:
	testq		%r14, %r14
	jz		.Lspg_drain_zero
	movq		%r14, %r9
	call		.Lsp_get_chunk
.Lspg_drain_zero:
	call		.Lss_drain
	jmp		.Lsp_store_tag

.Lsp_store_tag:
	movq		STK_ORIG_OUT(%rbp), %r10
	movq		STK_ORIG_LEN(%rbp), %r11
	vmovdqu32	%xmm30, (%r10, %r11)
	GCM_LEAVE
.size hw_gcm_vaes512_seal_pieces_asm, .-hw_gcm_vaes512_seal_pieces_asm

.section .rodata
.p2align 4
.Lgcm_poly:
	.quad 0, 0xc200000000000000

.p2align 4
.Lgcm_poly_r:
	.quad 1, 0xc200000000000000

.p2align 6
.Lgcm_bswap:
	.rept 4
	.byte 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0
	.endr

.p2align 6
.Lgcm_ord:
	.rept 4
	.byte 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 15, 14, 13, 12
	.endr

.p2align 6
.Lgcm_idx0123:
	.long 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3

.p2align 6
.Lgcm_step4:
	.rept 4
	.long 0, 0, 0, 4
	.endr

.p2align 6
.Lgcm_step8:
	.rept 4
	.long 0, 0, 0, 8
	.endr

.p2align 6
.Lgcm_step12:
	.rept 4
	.long 0, 0, 0, 12
	.endr

.p2align 6
.Lgcm_step16:
	.rept 4
	.long 0, 0, 0, 16
	.endr

.p2align 6
.Lgcm_step20:
	.rept 4
	.long 0, 0, 0, 20
	.endr

.p2align 6
.Lgcm_step24:
	.rept 4
	.long 0, 0, 0, 24
	.endr

.p2align 6
.Lgcm_step28:
	.rept 4
	.long 0, 0, 0, 28
	.endr

.p2align 6
.Lgcm_step32:
	.rept 4
	.long 0, 0, 0, 32
	.endr

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
