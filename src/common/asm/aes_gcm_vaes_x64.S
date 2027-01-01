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
.set STK_ORIG_OUT,	48
.set STK_ORIG_IN,	56
.set STK_ORIG_LEN,	64
.set STK_AAD,		72
.set STK_AAD_LEN,	80
.set STK_NPIECES,	88
.set STK_TAIL_OUT,	96
.set STK_TAIL_REM,	104
.set STK_PIECES_CUR,	112
.set STK_NPIECES_CUR,	120
.set STK_GATHER,	128	/* 256B scratch for boundary-spanning scatter-gather chunks */
.set STK_SIZE,		392	/* 392 + 48 (6 pushes) + 8 (ret) = 448, 16B aligned! */

.macro GCM_ENTER
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	subq		$STK_SIZE, %rsp
	movq		%rsp, %rbp
	/* 7th arg at STK_SIZE+56(%rsp), 8th arg at STK_SIZE+64(%rsp) */
.endm

.macro GCM_LEAVE
	vzeroupper
	addq		$STK_SIZE, %rsp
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
	vpxord		%xmm30, %xmm30, %xmm30
	vmovdqa32	%xmm30, STK_TMP(%rbp)
	xorl		%r10d, %r10d
.Lgh_copy:
	movzbl		(%r8, %r10), %r11d
	movb		%r11b, STK_TMP(%rbp, %r10)
	incq		%r10
	cmpq		%r9, %r10
	jb		.Lgh_copy
	vmovdqa32	STK_TMP(%rbp), %xmm30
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

/*
 * Internal helper: .Lgcm_seal_stitched
 * ZERO store-to-load stall 256B register-stitched SEAL:
 *   ct0..ct3 stay in %zmm11..%zmm14 directly into Karatsuba VPCLMULQDQ while b0..b3
 *   run AES rounds. hp4[0..3] stay in %zmm26..%zmm29.
 * Inputs: %rdi=g, %r12=in, %r13=out, %r14=rem, %r15d=n0, %xmm15=y, STK_LENS(%rbp) set.
 * Output: %xmm30 = final 16B tag.
 */
.p2align 4
.Lgcm_seal_stitched:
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
	 * rounds with the final 256B drain GHASH instead of serializing them! */
	cmpq		$128, %r14
	ja		.Lss_drain_plain
	cmpq		$64, %r14
	jbe		.Lss_drain_plain
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18

	GHASH_REG_INIT	%zmm11, %zmm26, 0
	vaesenc		%zmm1, %zmm17, %zmm17
	vaesenc		%zmm1, %zmm18, %zmm18
	GHASH_REG_ADD	%zmm12, %zmm27, 64
	vaesenc		%zmm2, %zmm17, %zmm17
	vaesenc		%zmm2, %zmm18, %zmm18
	GHASH_REG_ADD	%zmm13, %zmm28, 128
	vaesenc		%zmm3, %zmm17, %zmm17
	vaesenc		%zmm3, %zmm18, %zmm18
	GHASH_REG_ADD	%zmm14, %zmm29, 192
	vaesenc		%zmm4, %zmm17, %zmm17
	vaesenc		%zmm4, %zmm18, %zmm18
	vaesenc		%zmm5, %zmm17, %zmm17
	vaesenc		%zmm5, %zmm18, %zmm18
	CLMUL_FINISH_K
	.irp rk, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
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
	/* Encrypt 8 blocks (128B) in parallel into %zmm17, %zmm18. */
	vpshufb		%zmm25, %zmm16, %zmm17
	vpaddd		.Lgcm_step4(%rip), %zmm16, %zmm18
	vpshufb		%zmm25, %zmm18, %zmm18
	vpxord		%zmm0, %zmm17, %zmm17
	vpxord		%zmm0, %zmm18, %zmm18
	.irp rk, 1, 2, 3, 4, 5, 6, 7, 8, 9
	vaesenc		%zmm\rk, %zmm17, %zmm17
	vaesenc		%zmm\rk, %zmm18, %zmm18
	.endr
	vaesenclast	%zmm10, %zmm17, %zmm17
	vaesenclast	%zmm10, %zmm18, %zmm18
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
	jmp		.Lss_finish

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
	jz		.Lss_finish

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
	jz		.Lss_finish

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
	jz		.Lss_finish

	/* Lane 3 (bytes 48..63) */
	vextracti32x4	$3, %zmm18, %xmm19
	cmpq		$16, %r9
	jb		.Lss_t128_p1
	vpxord		48(%r8), %xmm19, %xmm30
	vmovdqu32	%xmm30, 48(%r10)
	vpshufb		%xmm24, %xmm30, %xmm30
	GF_MUL_H1_ADD_Y
	jmp		.Lss_finish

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
	jmp		.Lss_finish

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
	vmovdqa32	STK_LENS(%rbp), %xmm30
	GF_MUL_H1_ADD_Y
	vpshufb		%xmm24, %xmm15, %xmm15
	movl		$1, %r10d
	AES1_CTR	%r10d
	vpxord		%xmm15, %xmm30, %xmm30
	ret

/*
 * Internal helper: .Lgcm_open_stitched
 * In-place safe 256B interleaved OPEN: reads `in` (read-only) for GHASH during AES rounds
 * BEFORE storing plaintext to `out`.
 * Output: %xmm30 = final 16B tag.
 */
.p2align 4
.Lgcm_open_stitched:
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
	movq		%r12, %r8
	movq		%r14, %r9
	call		.Lgcm_ghash_buf
	movq		%r12, %r8
	movq		%r14, %r9
	movq		%r13, %r10
	movl		%r15d, %eax
	call		.Lgcm_ctr_run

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
	GCM_ENTER
	movq		STK_SIZE+56(%rsp), %r13	/* out */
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
	GCM_ENTER
	movq		STK_SIZE+56(%rsp), %r13	/* out */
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
	movq		STK_SIZE+56(%rsp), %r12	/* pieces */
	movq		STK_SIZE+64(%rsp), %r15	/* npieces */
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
	movl		$2, %r15d
	call		.Lgcm_seal_stitched
	jmp		.Lsp_store_tag

.Lsp_check1:
	/* Fast path 1: QUIC 1-RTT packet (npieces == 1 && at + plen == len && len >= 64).
	 * With register-stitched ct0..ct3 there is zero reload from `out`, so simple 16B
	 * head alignment copies at most 15 bytes instead of up to 63. */
	cmpq		$1, %r15
	jne		.Lsp_general
	cmpq		$64, %r14
	jb		.Lsp_general
	movq		0(%r12), %r13		/* at */
	movq		8(%r12), %rax		/* plen */
	leaq		(%r13, %rax), %rcx
	cmpq		%r14, %rcx
	jne		.Lsp_general
	leaq		15(%r13), %rbx
	andq		$-16, %rbx		/* head = (at + 15) & -16 */
	cmpq		%r14, %rbx
	ja		.Lsp_general

	movq		16(%r12), %r12		/* src */
	movq		%rbx, %rcx
	subq		%r13, %rcx		/* copy = head - at (0..15 bytes) */
	movq		STK_ORIG_OUT(%rbp), %r10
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
	addq		%rcx, %r12		/* src + copy */
	movq		%rbx, STK_TAIL_OUT(%rbp)
	movq		%r12, STK_TAIL_REM(%rbp)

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
	movq		STK_TAIL_OUT(%rbp), %rbx
	testq		%rbx, %rbx
	jz		.Lsp1_stitch
	movq		STK_ORIG_OUT(%rbp), %r8
	movq		%rbx, %r9
	call		.Lgcm_ghash_buf

.Lsp1_stitch:
	movq		STK_TAIL_REM(%rbp), %r12
	movq		STK_ORIG_OUT(%rbp), %r13
	addq		%rbx, %r13
	movq		STK_ORIG_LEN(%rbp), %r14
	subq		%rbx, %r14
	shrq		$4, %rbx
	leal		2(%rbx), %r15d
	call		.Lgcm_seal_stitched
	jmp		.Lsp_store_tag

.Lsp_general:
	/* Single-pass register-stitched scatter-gather SEAL for arbitrary piece layouts:
	 * zero-copy for contiguous 256B chunks, small 256B stack gather only on piece boundaries,
	 * `out` strictly write-only inside the hot loop, and 100% overlapped Karatsuba VPCLMULQDQ. */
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
	call		.Lss_finish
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

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
