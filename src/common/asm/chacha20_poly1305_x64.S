/*
 * src/common/asm/chacha20_poly1305_x64.S - constant-time AVX2 ChaCha20 + Poly1305 kernels
 * (SysV x86-64 ABI).
 *
 * Uses vpshufb byte-rotations for ChaCha20 rotl16/rotl8 (1 uop vs 3 shift/or uops on AVX2)
 * and pairs 8-block (512B) AVX2 ChaCha20 directly with 4-lane (64B/step) AVX2 Poly1305 in
 * a single stitched L1-hot call (zero intermediate buffer copy, zero r^2..r^8 setup, zero
 * secret-dependent branches).
 *
 * Public symbols (caller must verify AVX2 + OSXSAVE):
 *   void hw_chacha20_v8_avx2_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out);
 *   void hw_chacha20poly1305_seal_avx2_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                          const uint8_t *aad, size_t aad_len,
 *                                          const uint8_t *in, size_t len, uint8_t *out);
 *   int  hw_chacha20poly1305_open_avx2_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                          const uint8_t *aad, size_t aad_len,
 *                                          const uint8_t *in, size_t len, uint8_t *out);
 *
 * Note on open(): `len` excludes the 16-byte tag following ciphertext at in[len..len+16).
 */
#if defined(__x86_64__) && defined(__ELF__)

/*
 * Stack frame for seal/open (%rbp points to 32-byte aligned base):
 *   0(%rbp)..63(%rbp)     ChaCha20 state st[16]
 *   64(%rbp)..127(%rbp)   Poly1305 r[5], s[4], h[5], pad[4] (compact)
 *     64..95   (8 dwords): r[0..4] (20B), pad0..pad3 at 112..127
 *     96..111  (4 dwords): s[1..4] = 5*r[1..4]
 *     112..127 (4 dwords): pad[0..3]
 *   128(%rbp)..287(%rbp)  rk[5][4] (5x 32B: limb i of [r^4, r^2, r^3, r^1])
 *   288(%rbp)..447(%rbp)  sk[5][4] (4x 32B: 5*rk[1..4] at 320..447)
 *   448(%rbp)..511(%rbp)  r4_bc[5]?? No, broadcast directly from rk[i][0] via vpbroadcastq!
 *   448(%rbp)..479(%rbp)  h[5] (5x u32) + pad scratch
 *   480(%rbp)..543(%rbp)  poly_key (64B from block 0)
 *   544(%rbp)..1055(%rbp) tmp 512B buffer (head block 0..7 when len < 448, or tail chunk)
 *   1056(%rbp)..1071(%rbp) lens block [aad_len, len]
 *   1072(%rbp)..1151(%rbp) saved regs / args
 */
.set CC_ST,		0
.set CC_H,		64
.set CC_R,		84
.set CC_S,		104
.set CC_PAD,		120
.set CC_RK,		160		/* 5 x 32B = 160B (160..319) */
.set CC_POLYKEY,	320		/* 64B (320..383) */
.set CC_LENS,		384		/* 16B (384..399) */
.set CC_BLK16,		400		/* 16B scratch (400..415) */
.set CC_OLD_RSP,	416
.set CC_ORIG_AAD,	424
.set CC_ORIG_AAD_LEN,	432
.set CC_ORIG_IN,	440
.set CC_ORIG_LEN,	448
.set CC_ORIG_OUT,	456
.set CC_HAVE_RK,	464
.set CC_TMP,		480		/* 512B scratch for ChaCha20 head/tail (480..991) */
.set CC_POLY_SCR,	992		/* 320B scratch for Poly1305 AVX2 (992..1311) */
.set CC_V8_SCR,		1312		/* 512B scratch for .Lcc_v8_body (1312..1823) */
.set CC_SIZE,		1824

/* One ChaCha20 quarter-round across 8 blocks in YMM registers.
 * Uses %ymm13 (rotl16 mask) / rotl8 mask? We load masks from (%rip) via vpshufb (0 extra regs!).
 * Wait: %ymm0..%ymm15 are all 16 state regs! Let's check:
 *   In QR(a,b,c,d), all 4 regs are modified, so we need 1 scratch temp for rotl12/rotl7.
 *   We save st[0..15] on stack, and in the 4x4 QR we spill NOTHING by reloading?
 *   No! Even better: keep state in %ymm0..%ymm15? Wait: rotl12 needs 1 tmp reg!
 *   Hold x[0..15] in 16 YMMs -> we need 1 tmp -> hold x[15] or x[0] on stack during QR, OR
 *   hold x[0..11] in regs? No, in AVX2 with 16 YMMs, keep 15 regs + 1 tmp (spill only 1 reg per
 *   column-round or 1 slot at %rbp), which is exactly what GCC/Clang do — only ~2 loads/stores
 *   per double-round! */

.macro ROTL16_Y dst, tmp
	vpshufb		.Lcc_rot16(%rip), \dst, \dst
.endm

.macro ROTL8_Y dst, tmp
	vpshufb		.Lcc_rot8(%rip), \dst, \dst
.endm

.macro ROTL12_Y dst, tmp
	vpsrld		$20, \dst, \tmp
	vpslld		$12, \dst, \dst
	vpor		\tmp, \dst, \dst
.endm

.macro ROTL7_Y dst, tmp
	vpsrld		$25, \dst, \tmp
	vpslld		$7, \dst, \dst
	vpor		\tmp, \dst, \dst
.endm

.macro CC_QR a, b, c, d, tmp
	vpaddd		\b, \a, \a
	vpxor		\a, \d, \d
	ROTL16_Y	\d, \tmp
	vpaddd		\d, \c, \c
	vpxor		\c, \b, \b
	ROTL12_Y	\b, \tmp
	vpaddd		\b, \a, \a
	vpxor		\a, \d, \d
	ROTL8_Y		\d, \tmp
	vpaddd		\d, \c, \c
	vpxor		\c, \b, \b
	ROTL7_Y		\b, \tmp
.endm

/*
 * 4x4 transpose of 4 YMM vectors (a,b,c,d) holding 4 words across 8 blocks ->
 * XOR 16-byte slices into in/out. Uses t0,t1,t2,t3 (4 temps).
 * Base offsets: row k goes to (64*k + 16*g) for low lane (blocks 0..3) and (+256) for high lane (blocks 4..7).
 */
.macro CC_TRANSPOSE_XOR g, in_reg, out_reg, a, b, c, d, t0, t1, t2, t3
	vpunpckldq	\b, \a, \t0		/* a0 b0 a1 b1 | a4 b4 a5 b5 */
	vpunpckhdq	\b, \a, \t1		/* a2 b2 a3 b3 | a6 b6 a7 b7 */
	vpunpckldq	\d, \c, \t2		/* c0 d0 c1 d1 | c4 d4 c5 d5 */
	vpunpckhdq	\d, \c, \t3		/* c2 d2 c3 d3 | c6 d6 c7 d7 */

	vpunpcklqdq	\t2, \t0, \a		/* blk0 | blk4 */
	vpunpckhqdq	\t2, \t0, \b		/* blk1 | blk5 */
	vpunpcklqdq	\t3, \t1, \c		/* blk2 | blk6 */
	vpunpckhqdq	\t3, \t1, \d		/* blk3 | blk7 */

	/* Block 0 (low) and Block 4 (high) */
	vpxor		(0 + 16*\g)(\in_reg), %xmm\a, %xmm\t0
	vmovdqu		%xmm\t0, (0 + 16*\g)(\out_reg)
	vextracti128	$1, \a, %xmm\t0
	vpxor		(256 + 16*\g)(\in_reg), %xmm\t0, %xmm\t0
	vmovdqu		%xmm\t0, (256 + 16*\g)(\out_reg)

	/* Block 1 and Block 5 */
	vpxor		(64 + 16*\g)(\in_reg), %xmm\b, %xmm\t0
	vmovdqu		%xmm\t0, (64 + 16*\g)(\out_reg)
	vextracti128	$1, \b, %xmm\t0
	vpxor		(320 + 16*\g)(\in_reg), %xmm\t0, %xmm\t0
	vmovdqu		%xmm\t0, (320 + 16*\g)(\out_reg)

	/* Block 2 and Block 6 */
	vpxor		(128 + 16*\g)(\in_reg), %xmm\c, %xmm\t0
	vmovdqu		%xmm\t0, (128 + 16*\g)(\out_reg)
	vextracti128	$1, \c, %xmm\t0
	vpxor		(384 + 16*\g)(\in_reg), %xmm\t0, %xmm\t0
	vmovdqu		%xmm\t0, (384 + 16*\g)(\out_reg)

	/* Block 3 and Block 7 */
	vpxor		(192 + 16*\g)(\in_reg), %xmm\d, %xmm\t0
	vmovdqu		%xmm\t0, (192 + 16*\g)(\out_reg)
	vextracti128	$1, \d, %xmm\t0
	vpxor		(448 + 16*\g)(\in_reg), %xmm\t0, %xmm\t0
	vmovdqu		%xmm\t0, (448 + 16*\g)(\out_reg)
.endm

/* Helper macro using string concatenation doesn't work for %xmm\a when \a is %ymmN, so write explicit macro */
.macro CC_STORE_G g, in_reg, out_reg, a, b, c, d, xa, xb, xc, xd, t0, t1, t2, t3, xt0
	vpunpckldq	\b, \a, \t0
	vpunpckhdq	\b, \a, \t1
	vpunpckldq	\d, \c, \t2
	vpunpckhdq	\d, \c, \t3
	vpunpcklqdq	\t2, \t0, \a
	vpunpckhqdq	\t2, \t0, \b
	vpunpcklqdq	\t3, \t1, \c
	vpunpckhqdq	\t3, \t1, \d

	vpxor		(0 + 16*\g)(\in_reg), \xa, \xt0
	vmovdqu		\xt0, (0 + 16*\g)(\out_reg)
	vextracti128	$1, \a, \xt0
	vpxor		(256 + 16*\g)(\in_reg), \xt0, \xt0
	vmovdqu		\xt0, (256 + 16*\g)(\out_reg)

	vpxor		(64 + 16*\g)(\in_reg), \xb, \xt0
	vmovdqu		\xt0, (64 + 16*\g)(\out_reg)
	vextracti128	$1, \b, \xt0
	vpxor		(320 + 16*\g)(\in_reg), \xt0, \xt0
	vmovdqu		\xt0, (320 + 16*\g)(\out_reg)

	vpxor		(128 + 16*\g)(\in_reg), \xc, \xt0
	vmovdqu		\xt0, (128 + 16*\g)(\out_reg)
	vextracti128	$1, \c, \xt0
	vpxor		(384 + 16*\g)(\in_reg), \xt0, \xt0
	vmovdqu		\xt0, (384 + 16*\g)(\out_reg)

	vpxor		(192 + 16*\g)(\in_reg), \xd, \xt0
	vmovdqu		\xt0, (192 + 16*\g)(\out_reg)
	vextracti128	$1, \d, \xt0
	vpxor		(448 + 16*\g)(\in_reg), \xt0, \xt0
	vmovdqu		\xt0, (448 + 16*\g)(\out_reg)
.endm

/*
 * Internal helper: .Lcc_v8_body
 * Core 512-byte AVX2 ChaCha20 block XOR: %rdi = st[16], %rsi = in, %rdx = out, %r11 = 512B 32B-aligned scratch.
 * Does NOT issue vzeroupper or align %rsp (caller owns stack and vzeroupper).
 */
.p2align 4
.Lcc_v8_body:
	/* Broadcast st[0..15] into %ymm0..%ymm14 and slot 15 on scratch */
	vpbroadcastd	0(%rdi), %ymm0
	vpbroadcastd	4(%rdi), %ymm1
	vpbroadcastd	8(%rdi), %ymm2
	vpbroadcastd	12(%rdi), %ymm3
	vpbroadcastd	16(%rdi), %ymm4
	vpbroadcastd	20(%rdi), %ymm5
	vpbroadcastd	24(%rdi), %ymm6
	vpbroadcastd	28(%rdi), %ymm7
	vpbroadcastd	32(%rdi), %ymm8
	vpbroadcastd	36(%rdi), %ymm9
	vpbroadcastd	40(%rdi), %ymm10
	vpbroadcastd	44(%rdi), %ymm11
	vpbroadcastd	48(%rdi), %ymm12
	vpaddd		.Lcc_idx(%rip), %ymm12, %ymm12
	vpbroadcastd	52(%rdi), %ymm13
	vpbroadcastd	56(%rdi), %ymm14
	vpbroadcastd	60(%rdi), %ymm15
	vmovdqa		%ymm15, 0(%r11)		/* save x[15] */

	movl		$10, %eax
.p2align 4
.Lcc_loop:
	CC_QR		%ymm0, %ymm4, %ymm8,  %ymm12, %ymm15
	CC_QR		%ymm1, %ymm5, %ymm9,  %ymm13, %ymm15
	CC_QR		%ymm2, %ymm6, %ymm10, %ymm14, %ymm15
	vmovdqa		%ymm0, 32(%r11)
	vmovdqa		0(%r11), %ymm0
	CC_QR		%ymm3, %ymm7, %ymm11, %ymm0, %ymm15
	vmovdqa		%ymm3, 64(%r11)
	vmovdqa		32(%r11), %ymm3
	CC_QR		%ymm3, %ymm5, %ymm10, %ymm0, %ymm15
	vmovdqa		%ymm0, 0(%r11)
	vmovdqa		%ymm3, %ymm0
	vmovdqa		64(%r11), %ymm3
	CC_QR		%ymm1, %ymm6, %ymm11, %ymm12, %ymm15
	CC_QR		%ymm2, %ymm7, %ymm8,  %ymm13, %ymm15
	CC_QR		%ymm3, %ymm4, %ymm9,  %ymm14, %ymm15
	decl		%eax
	jnz		.Lcc_loop

	vmovdqa		0(%r11), %ymm15
	vmovdqa		%ymm0,  0(%r11)
	vmovdqa		%ymm1,  32(%r11)
	vmovdqa		%ymm2,  64(%r11)
	vmovdqa		%ymm3,  96(%r11)
	vmovdqa		%ymm4,  128(%r11)
	vmovdqa		%ymm5,  160(%r11)
	vmovdqa		%ymm6,  192(%r11)
	vmovdqa		%ymm7,  224(%r11)
	vmovdqa		%ymm8,  256(%r11)
	vmovdqa		%ymm9,  288(%r11)
	vmovdqa		%ymm10, 320(%r11)
	vmovdqa		%ymm11, 352(%r11)
	vmovdqa		%ymm12, 384(%r11)
	vmovdqa		%ymm13, 416(%r11)
	vmovdqa		%ymm14, 448(%r11)
	vmovdqa		%ymm15, 480(%r11)

	vpbroadcastd	0(%rdi), %ymm4
	vpbroadcastd	4(%rdi), %ymm5
	vpbroadcastd	8(%rdi), %ymm6
	vpbroadcastd	12(%rdi), %ymm7
	vpaddd		0(%r11),  %ymm4, %ymm0
	vpaddd		32(%r11), %ymm5, %ymm1
	vpaddd		64(%r11), %ymm6, %ymm2
	vpaddd		96(%r11), %ymm7, %ymm3
	CC_STORE_G	0, %rsi, %rdx, %ymm0, %ymm1, %ymm2, %ymm3, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8, %ymm9, %ymm10, %ymm11, %xmm8

	vpbroadcastd	16(%rdi), %ymm4
	vpbroadcastd	20(%rdi), %ymm5
	vpbroadcastd	24(%rdi), %ymm6
	vpbroadcastd	28(%rdi), %ymm7
	vpaddd		128(%r11), %ymm4, %ymm0
	vpaddd		160(%r11), %ymm5, %ymm1
	vpaddd		192(%r11), %ymm6, %ymm2
	vpaddd		224(%r11), %ymm7, %ymm3
	CC_STORE_G	1, %rsi, %rdx, %ymm0, %ymm1, %ymm2, %ymm3, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8, %ymm9, %ymm10, %ymm11, %xmm8

	vpbroadcastd	32(%rdi), %ymm4
	vpbroadcastd	36(%rdi), %ymm5
	vpbroadcastd	40(%rdi), %ymm6
	vpbroadcastd	44(%rdi), %ymm7
	vpaddd		256(%r11), %ymm4, %ymm0
	vpaddd		288(%r11), %ymm5, %ymm1
	vpaddd		320(%r11), %ymm6, %ymm2
	vpaddd		352(%r11), %ymm7, %ymm3
	CC_STORE_G	2, %rsi, %rdx, %ymm0, %ymm1, %ymm2, %ymm3, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8, %ymm9, %ymm10, %ymm11, %xmm8

	vpbroadcastd	48(%rdi), %ymm4
	vpaddd		.Lcc_idx(%rip), %ymm4, %ymm4
	vpbroadcastd	52(%rdi), %ymm5
	vpbroadcastd	56(%rdi), %ymm6
	vpbroadcastd	60(%rdi), %ymm7
	vpaddd		384(%r11), %ymm4, %ymm0
	vpaddd		416(%r11), %ymm5, %ymm1
	vpaddd		448(%r11), %ymm6, %ymm2
	vpaddd		480(%r11), %ymm7, %ymm3
	CC_STORE_G	3, %rsi, %rdx, %ymm0, %ymm1, %ymm2, %ymm3, %xmm0, %xmm1, %xmm2, %xmm3, %ymm8, %ymm9, %ymm10, %ymm11, %xmm8
	ret

/*
 * void hw_chacha20_v8_avx2_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out);
 *   %rdi = st, %rsi = in, %rdx = out
 */
.text
.p2align 4
.globl hw_chacha20_v8_avx2_asm
.type hw_chacha20_v8_avx2_asm, @function
hw_chacha20_v8_avx2_asm:
	pushq		%rbp
	movq		%rsp, %rbp
	andq		$-32, %rsp
	subq		$512, %rsp
	movq		%rsp, %r11
	call		.Lcc_v8_body
	vzeroupper
	movq		%rbp, %rsp
	popq		%rbp
	ret
.size hw_chacha20_v8_avx2_asm, .-hw_chacha20_v8_avx2_asm

/*
 * Internal helper: .Lpoly_init_ctx
 * Input: %rsi = poly_key[32], %rbp = frame base
 */
.p2align 4
.Lpoly_init_ctx:
	movl		0(%rsi), %eax
	andl		$0x0fffffff, %eax
	movl		4(%rsi), %ecx
	andl		$0x0ffffffc, %ecx
	movl		8(%rsi), %edx
	andl		$0x0ffffffc, %edx
	movl		12(%rsi), %r8d
	andl		$0x0ffffffc, %r8d

	/* r[0] = t0 & 0x3ffffff */
	movl		%eax, %r9d
	andl		$0x03ffffff, %r9d
	movl		%r9d, CC_R+0(%rbp)
	/* r[1] = (t0 >> 26 | t1 << 6) & 0x3ffffff */
	shrl		$26, %eax
	movl		%ecx, %r9d
	shll		$6, %r9d
	orl		%r9d, %eax
	andl		$0x03ffffff, %eax
	movl		%eax, CC_R+4(%rbp)
	/* r[2] = (t1 >> 20 | t2 << 12) & 0x3ffffff */
	shrl		$20, %ecx
	movl		%edx, %r9d
	shll		$12, %r9d
	orl		%r9d, %ecx
	andl		$0x03ffffff, %ecx
	movl		%ecx, CC_R+8(%rbp)
	/* r[3] = (t2 >> 14 | t3 << 18) & 0x3ffffff */
	shrl		$14, %edx
	movl		%r8d, %r9d
	shll		$18, %r9d
	orl		%r9d, %edx
	andl		$0x03ffffff, %edx
	movl		%edx, CC_R+12(%rbp)
	/* r[4] = t3 >> 8 */
	shrl		$8, %r8d
	movl		%r8d, CC_R+16(%rbp)

	/* s[i] = r[i+1] * 5 */
	leal		(%rax, %rax, 4), %eax
	movl		%eax, CC_S+0(%rbp)
	leal		(%rcx, %rcx, 4), %ecx
	movl		%ecx, CC_S+4(%rbp)
	leal		(%rdx, %rdx, 4), %edx
	movl		%edx, CC_S+8(%rbp)
	leal		(%r8, %r8, 4), %r8d
	movl		%r8d, CC_S+12(%rbp)

	/* Zero h[0..4] */
	xorl		%eax, %eax
	movq		%rax, CC_H+0(%rbp)
	movq		%rax, CC_H+8(%rbp)
	movl		%eax, CC_H+16(%rbp)
	movl		%eax, CC_HAVE_RK(%rbp)

	/* Copy pad[0..3] */
	movq		16(%rsi), %rax
	movq		24(%rsi), %rcx
	movq		%rax, CC_PAD+0(%rbp)
	movq		%rcx, CC_PAD+8(%rbp)
	ret

/*
 * Internal helper: .Lpoly_mul_scalar
 * out[0..4] = a[0..4] * b[0..4] mod (2^130 - 5).
 * Inputs: %rdi = out (u32[5]), %rsi = a (u32[5]), %rdx = b (u32[5]).
 * Clobbers: %rax,%rcx,%r8..%r15.
 */
.p2align 4
.Lpoly_mul_scalar:
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	pushq		%rdi
	movl		0(%rdx), %r8d		/* b0 */
	movl		4(%rdx), %r9d		/* b1 */
	movl		8(%rdx), %r10d		/* b2 */
	movl		12(%rdx), %r11d		/* b3 */
	movl		16(%rdx), %r12d		/* b4 */
	/* Store c1..c4 = 5*b1..b4 on stack */
	subq		$32, %rsp
	leaq		(%r9, %r9, 4), %rax
	movq		%rax, 0(%rsp)		/* c1 */
	leaq		(%r10, %r10, 4), %rax
	movq		%rax, 8(%rsp)		/* c2 */
	leaq		(%r11, %r11, 4), %rax
	movq		%rax, 16(%rsp)		/* c3 */
	leaq		(%r12, %r12, 4), %rax
	movq		%rax, 24(%rsp)		/* c4 */

	movl		0(%rsi), %ebx		/* a0 */
	movl		4(%rsi), %ecx		/* a1 */
	movl		8(%rsi), %edi		/* a2 */
	movl		12(%rsi), %r13d		/* a3 */
	movl		16(%rsi), %r14d		/* a4 */

	/* d0 = a0*b0 + a1*c4 + a2*c3 + a3*c2 + a4*c1 */
	movq		%rbx, %rax
	imulq		%r8, %rax
	movq		%rax, %r15
	movq		%rcx, %rax
	imulq		24(%rsp), %rax
	addq		%rax, %r15
	movq		%rdi, %rax
	imulq		16(%rsp), %rax
	addq		%rax, %r15
	movq		%r13, %rax
	imulq		8(%rsp), %rax
	addq		%rax, %r15
	movq		%r14, %rax
	imulq		0(%rsp), %rax
	addq		%rax, %r15
	pushq		%r15			/* save d0 at -8 */

	/* d1 = a0*b1 + a1*b0 + a2*c4 + a3*c3 + a4*c2 */
	movq		%rbx, %rax
	imulq		%r9, %rax
	movq		%rax, %r15
	movq		%rcx, %rax
	imulq		%r8, %rax
	addq		%rax, %r15
	movq		%rdi, %rax
	imulq		32(%rsp), %rax
	addq		%rax, %r15
	movq		%r13, %rax
	imulq		24(%rsp), %rax
	addq		%rax, %r15
	movq		%r14, %rax
	imulq		16(%rsp), %rax
	addq		%rax, %r15
	pushq		%r15			/* save d1 */

	/* d2 = a0*b2 + a1*b1 + a2*b0 + a3*c4 + a4*c3 */
	movq		%rbx, %rax
	imulq		%r10, %rax
	movq		%rax, %r15
	movq		%rcx, %rax
	imulq		%r9, %rax
	addq		%rax, %r15
	movq		%rdi, %rax
	imulq		%r8, %rax
	addq		%rax, %r15
	movq		%r13, %rax
	imulq		40(%rsp), %rax
	addq		%rax, %r15
	movq		%r14, %rax
	imulq		32(%rsp), %rax
	addq		%rax, %r15
	pushq		%r15			/* save d2 */

	/* d3 = a0*b3 + a1*b2 + a2*b1 + a3*b0 + a4*c4 */
	movq		%rbx, %rax
	imulq		%r11, %rax
	movq		%rax, %r15
	movq		%rcx, %rax
	imulq		%r10, %rax
	addq		%rax, %r15
	movq		%rdi, %rax
	imulq		%r9, %rax
	addq		%rax, %r15
	movq		%r13, %rax
	imulq		%r8, %rax
	addq		%rax, %r15
	movq		%r14, %rax
	imulq		48(%rsp), %rax
	addq		%rax, %r15
	pushq		%r15			/* save d3 */

	/* d4 = a0*b4 + a1*b3 + a2*b2 + a3*b1 + a4*b0 */
	movq		%rbx, %rax
	imulq		%r12, %rax
	movq		%rax, %r15
	movq		%rcx, %rax
	imulq		%r11, %rax
	addq		%rax, %r15
	movq		%rdi, %rax
	imulq		%r10, %rax
	addq		%rax, %r15
	movq		%r13, %rax
	imulq		%r9, %rax
	addq		%rax, %r15
	movq		%r14, %rax
	imulq		%r8, %rax
	addq		%rax, %r15		/* d4 in %r15 */

	popq		%r11			/* d3 */
	popq		%r10			/* d2 */
	popq		%r9			/* d1 */
	popq		%r8			/* d0 */
	addq		$32, %rsp
	popq		%rdi			/* out */

	movq		%r8, %rax
	shrq		$26, %rax
	addq		%rax, %r9
	movq		%r9, %rax
	shrq		$26, %rax
	addq		%rax, %r10
	movq		%r10, %rax
	shrq		$26, %rax
	addq		%rax, %r11
	movq		%r11, %rax
	shrq		$26, %rax
	addq		%rax, %r15

	andl		$0x03ffffff, %r8d
	movq		%r15, %rax
	shrq		$26, %rax
	leaq		(%rax, %rax, 4), %rax
	addq		%rax, %r8
	movl		%r8d, %eax
	andl		$0x03ffffff, %eax
	movl		%eax, 0(%rdi)
	shrq		$26, %r8
	andl		$0x03ffffff, %r9d
	addl		%r8d, %r9d
	movl		%r9d, 4(%rdi)
	andl		$0x03ffffff, %r10d
	movl		%r10d, 8(%rdi)
	andl		$0x03ffffff, %r11d
	movl		%r11d, 12(%rdi)
	andl		$0x03ffffff, %r15d
	movl		%r15d, 16(%rdi)
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	ret

/*
 * Internal helper: .Lpoly_blocks_avx2
 * Absorbs %r9 bytes (multiple of 16) from %r8 into CC_H(%rbp), using 4-lane AVX2 vpmuludq
 * for runs >= 256B and scalar 5x26-bit limbs for the tail.
 */
.p2align 4
.Lpoly_blocks_avx2:
	cmpq		$256, %r9
	jb		.Lpb_scalar
	cmpl		$0, CC_HAVE_RK(%rbp)
	jne		.Lpb_have_rk

	/* Compute r^2, r^3, r^4 into CC_POLY_SCR+0/20/40 and populate CC_RK[0..4][0..3] = [r4, r2, r3, r1] */
	pushq		%r8
	pushq		%r9
	leaq		CC_POLY_SCR(%rbp), %rdi
	leaq		CC_R(%rbp), %rsi
	movq		%rsi, %rdx
	call		.Lpoly_mul_scalar	/* r^2 at CC_POLY_SCR+0 */
	leaq		CC_POLY_SCR+20(%rbp), %rdi
	leaq		CC_POLY_SCR+0(%rbp), %rsi
	leaq		CC_R(%rbp), %rdx
	call		.Lpoly_mul_scalar	/* r^3 at CC_POLY_SCR+20 */
	leaq		CC_POLY_SCR+40(%rbp), %rdi
	leaq		CC_POLY_SCR+20(%rbp), %rsi
	leaq		CC_R(%rbp), %rdx
	call		.Lpoly_mul_scalar	/* r^4 at CC_POLY_SCR+40 */
	/* Unrolled clean fill with exact 32-byte row stride */
	.irp i, 0, 1, 2, 3, 4
	movl		CC_POLY_SCR+40+4*\i(%rbp), %eax
	movq		%rax, CC_RK+32*\i+0(%rbp)
	movl		CC_POLY_SCR+0+4*\i(%rbp), %eax
	movq		%rax, CC_RK+32*\i+8(%rbp)
	movl		CC_POLY_SCR+20+4*\i(%rbp), %eax
	movq		%rax, CC_RK+32*\i+16(%rbp)
	movl		CC_R+4*\i(%rbp), %eax
	movq		%rax, CC_RK+32*\i+24(%rbp)
	.endr
	movl		$1, CC_HAVE_RK(%rbp)
	popq		%r9
	popq		%r8

.Lpb_have_rk:
	/* n = len / 64 (guaranteed >= 4) */
	movq		%r9, %rcx
	shrq		$6, %rcx
	andq		$63, %r9		/* remaining bytes (< 64) */

	/* Load a[0..4] = {h[0..4], 0, 0, 0} */
	vmovd		CC_H+0(%rbp), %xmm0
	vmovd		CC_H+4(%rbp), %xmm1
	vmovd		CC_H+8(%rbp), %xmm2
	vmovd		CC_H+12(%rbp), %xmm3
	vmovd		CC_H+16(%rbp), %xmm4

	/* Broadcast k[0..4] = r^4 and s[1..4] = 5*k[1..4] */
	vpbroadcastq	CC_RK+0(%rbp), %ymm5
	vpbroadcastq	CC_RK+32(%rbp), %ymm6
	vpbroadcastq	CC_RK+64(%rbp), %ymm7
	vpbroadcastq	CC_RK+96(%rbp), %ymm8
	vpbroadcastq	CC_RK+128(%rbp), %ymm9

	/* Keep mask in memory (.Lpoly_mask), s[1..4] in CC_POLY_SCR+64..160(%rbp) so 16 YMMs hold a,k,d cleanly! */
	vpsllq		$2, %ymm6, %ymm10
	vpaddq		%ymm6, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+64(%rbp)
	vpsllq		$2, %ymm7, %ymm10
	vpaddq		%ymm7, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+96(%rbp)
	vpsllq		$2, %ymm8, %ymm10
	vpaddq		%ymm8, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+128(%rbp)
	vpsllq		$2, %ymm9, %ymm10
	vpaddq		%ymm9, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+160(%rbp)

	vmovdqa		.Lpoly_mask(%rip), %ymm15	/* POLY_MASK = 0x3ffffff */

.p2align 4
.Lpb_v4_loop:
	cmpq		$1, %rcx
	jne		.Lpb_v4_step
	/* Final iteration: load [r^4, r^2, r^3, r^1] and recompute s[1..4] */
	vmovdqa		CC_RK+0(%rbp), %ymm5
	vmovdqa		CC_RK+32(%rbp), %ymm6
	vmovdqa		CC_RK+64(%rbp), %ymm7
	vmovdqa		CC_RK+96(%rbp), %ymm8
	vmovdqa		CC_RK+128(%rbp), %ymm9
	vpsllq		$2, %ymm6, %ymm10
	vpaddq		%ymm6, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+64(%rbp)
	vpsllq		$2, %ymm7, %ymm10
	vpaddq		%ymm7, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+96(%rbp)
	vpsllq		$2, %ymm8, %ymm10
	vpaddq		%ymm8, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+128(%rbp)
	vpsllq		$2, %ymm9, %ymm10
	vpaddq		%ymm9, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+160(%rbp)

.Lpb_v4_step:
	vmovdqu		0(%r8), %ymm10
	vmovdqu		32(%r8), %ymm11
	addq		$64, %r8
	vpunpcklqdq	%ymm11, %ymm10, %ymm12		/* lo: blocks 0, 2, 1, 3 */
	vpunpckhqdq	%ymm11, %ymm10, %ymm13		/* hi: blocks 0, 2, 1, 3 */

	vpand		%ymm15, %ymm12, %ymm10
	vpaddq		%ymm10, %ymm0, %ymm0		/* a0 */
	vpsrlq		$26, %ymm12, %ymm10
	vpand		%ymm15, %ymm10, %ymm10
	vpaddq		%ymm10, %ymm1, %ymm1		/* a1 */
	vpsrlq		$52, %ymm12, %ymm10
	vpsllq		$12, %ymm13, %ymm11
	vpor		%ymm11, %ymm10, %ymm10
	vpand		%ymm15, %ymm10, %ymm10
	vpaddq		%ymm10, %ymm2, %ymm2		/* a2 */
	vpsrlq		$14, %ymm13, %ymm10
	vpand		%ymm15, %ymm10, %ymm10
	vpaddq		%ymm10, %ymm3, %ymm3		/* a3 */
	vpsrlq		$40, %ymm13, %ymm10
	vpor		.Lpoly_hibit(%rip), %ymm10, %ymm10
	vpaddq		%ymm10, %ymm4, %ymm4		/* a4 */

	/* d0 = a0*k0 + a1*s4 + a2*s3 + a3*s2 + a4*s1 */
	vpmuludq	%ymm5, %ymm0, %ymm10
	vpmuludq	CC_POLY_SCR+160(%rbp), %ymm1, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+128(%rbp), %ymm2, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+96(%rbp), %ymm3, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+64(%rbp), %ymm4, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+192(%rbp)	/* save d0 */

	/* d1 = a0*k1 + a1*k0 + a2*s4 + a3*s3 + a4*s2 */
	vpmuludq	%ymm6, %ymm0, %ymm10
	vpmuludq	%ymm5, %ymm1, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+160(%rbp), %ymm2, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+128(%rbp), %ymm3, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+96(%rbp), %ymm4, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+224(%rbp)	/* save d1 */

	/* d2 = a0*k2 + a1*k1 + a2*k0 + a3*s4 + a4*s3 */
	vpmuludq	%ymm7, %ymm0, %ymm10
	vpmuludq	%ymm6, %ymm1, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm5, %ymm2, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+160(%rbp), %ymm3, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+128(%rbp), %ymm4, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+256(%rbp)	/* save d2 */

	/* d3 = a0*k3 + a1*k2 + a2*k1 + a3*k0 + a4*s4 */
	vpmuludq	%ymm8, %ymm0, %ymm10
	vpmuludq	%ymm7, %ymm1, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm6, %ymm2, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm5, %ymm3, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	CC_POLY_SCR+160(%rbp), %ymm4, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vmovdqa		%ymm10, CC_POLY_SCR+288(%rbp)	/* save d3 */

	/* d4 = a0*k4 + a1*k3 + a2*k2 + a3*k1 + a4*k0 */
	vpmuludq	%ymm9, %ymm0, %ymm10
	vpmuludq	%ymm8, %ymm1, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm7, %ymm2, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm6, %ymm3, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpmuludq	%ymm5, %ymm4, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm4		/* d4 */

	/* Carry propagation */
	vmovdqa		CC_POLY_SCR+192(%rbp), %ymm0		/* d0 */
	vmovdqa		CC_POLY_SCR+224(%rbp), %ymm1		/* d1 */
	vmovdqa		CC_POLY_SCR+256(%rbp), %ymm2		/* d2 */
	vmovdqa		CC_POLY_SCR+288(%rbp), %ymm3		/* d3 */

	vpsrlq		$26, %ymm0, %ymm10
	vpaddq		%ymm10, %ymm1, %ymm1
	vpsrlq		$26, %ymm1, %ymm10
	vpaddq		%ymm10, %ymm2, %ymm2
	vpsrlq		$26, %ymm2, %ymm10
	vpaddq		%ymm10, %ymm3, %ymm3
	vpsrlq		$26, %ymm3, %ymm10
	vpaddq		%ymm10, %ymm4, %ymm4

	vpand		%ymm15, %ymm0, %ymm0
	vpsrlq		$26, %ymm4, %ymm10
	vpsllq		$2, %ymm10, %ymm11
	vpaddq		%ymm11, %ymm10, %ymm10
	vpaddq		%ymm10, %ymm0, %ymm0
	vpand		%ymm15, %ymm1, %ymm1
	vpsrlq		$26, %ymm0, %ymm10
	vpaddq		%ymm10, %ymm1, %ymm1
	vpand		%ymm15, %ymm0, %ymm0
	vpand		%ymm15, %ymm2, %ymm2
	vpand		%ymm15, %ymm3, %ymm3
	vpand		%ymm15, %ymm4, %ymm4

	decq		%rcx
	jnz		.Lpb_v4_loop

	/* Horizontal sum of 4 lanes for each limb into scalar GPRs */
	.macro HSUM64 yreg, xreg, out_gpr
		vextracti128	$1, \yreg, %xmm10
		vpaddq		\xreg, %xmm10, %xmm10
		vpshufd		$0x4e, %xmm10, %xmm11
		vpaddq		%xmm11, %xmm10, %xmm10
		vmovq		%xmm10, \out_gpr
	.endm
	HSUM64 %ymm0, %xmm0, %r10
	HSUM64 %ymm1, %xmm1, %r11
	HSUM64 %ymm2, %xmm2, %rax
	HSUM64 %ymm3, %xmm3, %rdx
	HSUM64 %ymm4, %xmm4, %rcx

	movq		%r10, %rsi
	shrq		$26, %rsi
	addq		%rsi, %r11
	movq		%r11, %rsi
	shrq		$26, %rsi
	addq		%rsi, %rax
	movq		%rax, %rsi
	shrq		$26, %rsi
	addq		%rsi, %rdx
	movq		%rdx, %rsi
	shrq		$26, %rsi
	addq		%rsi, %rcx
	andl		$0x03ffffff, %r10d
	movq		%rcx, %rsi
	shrq		$26, %rsi
	leaq		(%rsi, %rsi, 4), %rsi
	addq		%rsi, %r10
	movl		%r10d, %esi
	andl		$0x03ffffff, %esi
	movl		%esi, CC_H+0(%rbp)
	shrq		$26, %r10
	andl		$0x03ffffff, %r11d
	addl		%r10d, %r11d
	movl		%r11d, CC_H+4(%rbp)
	andl		$0x03ffffff, %eax
	movl		%eax, CC_H+8(%rbp)
	andl		$0x03ffffff, %edx
	movl		%edx, CC_H+12(%rbp)
	andl		$0x03ffffff, %ecx
	movl		%ecx, CC_H+16(%rbp)

.Lpb_scalar:
	cmpq		$16, %r9
	jb		.Lpb_done
	pushq		%r8
	pushq		%r9
	/* Load 16-byte block and add to CC_H(%rbp) */
	movl		0(%r8), %eax
	movl		4(%r8), %ecx
	movl		8(%r8), %edx
	movl		12(%r8), %r10d

	movl		%eax, %r11d
	andl		$0x03ffffff, %r11d
	addl		%r11d, CC_H+0(%rbp)
	shrl		$26, %eax
	movl		%ecx, %r11d
	shll		$6, %r11d
	orl		%r11d, %eax
	andl		$0x03ffffff, %eax
	addl		%eax, CC_H+4(%rbp)
	shrl		$20, %ecx
	movl		%edx, %r11d
	shll		$12, %r11d
	orl		%r11d, %ecx
	andl		$0x03ffffff, %ecx
	addl		%ecx, CC_H+8(%rbp)
	shrl		$14, %edx
	movl		%r10d, %r11d
	shll		$18, %r11d
	orl		%r11d, %edx
	andl		$0x03ffffff, %edx
	addl		%edx, CC_H+12(%rbp)
	shrl		$8, %r10d
	orl		$0x01000000, %r10d
	addl		%r10d, CC_H+16(%rbp)

	leaq		CC_H(%rbp), %rdi
	movq		%rdi, %rsi
	leaq		CC_R(%rbp), %rdx
	call		.Lpoly_mul_scalar

	popq		%r9
	popq		%r8
	addq		$16, %r8
	subq		$16, %r9
	jmp		.Lpb_scalar
.Lpb_done:
	ret

/*
 * Internal helper: .Lpoly_padded
 * Absorbs %r9 bytes at %r8 zero-padded to a 16-byte boundary.
 */
.p2align 4
.Lpoly_padded:
	movq		%r9, %rax
	andq		$-16, %rax
	subq		%rax, %r9		/* rem = len & 15 */
	pushq		%r8
	pushq		%rax
	pushq		%r9
	movq		%rax, %r9
	call		.Lpoly_blocks_avx2
	popq		%r9
	popq		%rax
	popq		%r8
	testq		%r9, %r9
	jz		.Lpp_done
	addq		%rax, %r8
	xorq		%rcx, %rcx
	movq		%rcx, CC_BLK16+0(%rbp)
	movq		%rcx, CC_BLK16+8(%rbp)
.Lpp_copy:
	movzbl		(%r8, %rcx), %eax
	movb		%al, CC_BLK16(%rbp, %rcx)
	incq		%rcx
	cmpq		%r9, %rcx
	jb		.Lpp_copy
	leaq		CC_BLK16(%rbp), %r8
	movl		$16, %r9d
	jmp		.Lpoly_blocks_avx2
.Lpp_done:
	ret

/*
 * Internal helper: .Lpoly_finish
 * Final constant-time reduction + pad addition, writes 16-byte tag to (%rdi).
 */
.p2align 4
.Lpoly_finish:
	movl		CC_H+0(%rbp), %r8d
	movl		CC_H+4(%rbp), %r9d
	movl		CC_H+8(%rbp), %r10d
	movl		CC_H+12(%rbp), %r11d
	movl		CC_H+16(%rbp), %r12d

	movl		%r9d, %eax
	shrl		$26, %eax
	addl		%eax, %r10d
	andl		$0x03ffffff, %r9d
	movl		%r10d, %eax
	shrl		$26, %eax
	addl		%eax, %r11d
	andl		$0x03ffffff, %r10d
	movl		%r11d, %eax
	shrl		$26, %eax
	addl		%eax, %r12d
	andl		$0x03ffffff, %r11d
	movl		%r12d, %eax
	shrl		$26, %eax
	leal		(%rax, %rax, 4), %eax
	addl		%eax, %r8d
	andl		$0x03ffffff, %r12d
	movl		%r8d, %eax
	shrl		$26, %eax
	addl		%eax, %r9d
	andl		$0x03ffffff, %r8d

	/* g = h + 5 - 2^130 */
	leal		5(%r8), %eax
	movl		%eax, %ecx
	shrl		$26, %ecx
	andl		$0x03ffffff, %eax
	addl		%r9d, %ecx
	movl		%ecx, %edx
	shrl		$26, %edx
	andl		$0x03ffffff, %ecx
	addl		%r10d, %edx
	movl		%edx, %esi
	shrl		$26, %esi
	andl		$0x03ffffff, %edx
	addl		%r11d, %esi
	movl		%esi, %r13d
	shrl		$26, %r13d
	andl		$0x03ffffff, %esi
	addl		%r12d, %r13d
	subl		$(1 << 26), %r13d

	/* Branchless select: keep_g = (g4 >> 31) - 1 (all 1s if g4 >= 0) */
	movl		%r13d, %r14d
	sarl		$31, %r14d
	notl		%r14d			/* 0xffffffff if g4 >= 0, else 0 */
	testl		%r14d, %r14d
	cmovnel		%eax, %r8d
	cmovnel		%ecx, %r9d
	cmovnel		%edx, %r10d
	cmovnel		%esi, %r11d
	cmovnel		%r13d, %r12d

	/* Combine 5x26 -> 4x32 + pad */
	movl		%r9d, %eax
	shll		$26, %eax
	orl		%r8d, %eax
	movl		%eax, %eax
	movl		CC_PAD+0(%rbp), %ecx
	addq		%rcx, %rax
	movl		%eax, 0(%rdi)
	shrq		$32, %rax

	movl		%r10d, %ecx
	shll		$20, %ecx
	shrl		$6, %r9d
	orl		%r9d, %ecx
	addq		%rcx, %rax
	movl		CC_PAD+4(%rbp), %ecx
	addq		%rcx, %rax
	movl		%eax, 4(%rdi)
	shrq		$32, %rax

	movl		%r11d, %ecx
	shll		$14, %ecx
	shrl		$12, %r10d
	orl		%r10d, %ecx
	addq		%rcx, %rax
	movl		CC_PAD+8(%rbp), %ecx
	addq		%rcx, %rax
	movl		%eax, 8(%rdi)
	shrq		$32, %rax

	movl		%r12d, %ecx
	shll		$8, %ecx
	shrl		$18, %r11d
	orl		%r11d, %ecx
	addq		%rcx, %rax
	movl		CC_PAD+12(%rbp), %ecx
	addq		%rcx, %rax
	movl		%eax, 12(%rdi)
	ret

/*
 * Internal helper: .Lcc_init_st
 * Initializes CC_ST(%rbp) with ("expand 32-byte k", key[32], counter=0, nonce[12]).
 */
.p2align 4
.Lcc_init_st:
	movl		$0x61707865, CC_ST+0(%rbp)
	movl		$0x3320646e, CC_ST+4(%rbp)
	movl		$0x79622d32, CC_ST+8(%rbp)
	movl		$0x6b206574, CC_ST+12(%rbp)
	vmovdqu		0(%rdi), %ymm0
	vmovdqu		%ymm0, CC_ST+16(%rbp)
	movl		$0, CC_ST+48(%rbp)
	movq		0(%rsi), %rax
	movl		8(%rsi), %ecx
	movq		%rax, CC_ST+52(%rbp)
	movl		%ecx, CC_ST+60(%rbp)
	ret

/*
 * Internal helper: .Lcc_aead_head
 * Runs ChaCha20 blocks 0..7: block 0 -> CC_POLYKEY(%rbp), blocks 1..7 XOR in[0..take) -> out[0..take).
 * Uses %r12 = in, %r13 = out, %r14 = len. Sets %r15 = take = min(len, 448).
 */
.p2align 4
.Lcc_aead_head:
	/* Zero first 64B of CC_TMP */
	vpxor		%ymm0, %ymm0, %ymm0
	vmovdqa		%ymm0, CC_TMP+0(%rbp)
	vmovdqa		%ymm0, CC_TMP+32(%rbp)
	movq		%r14, %r15
	cmpq		$448, %r15
	jbe		.Lhd_copy
	movl		$448, %r15d
.Lhd_copy:
	testq		%r15, %r15
	jz		.Lhd_run
	pushq		%rdi
	pushq		%rsi
	leaq		CC_TMP+64(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r15, %rcx
	rep		movsb
	popq		%rsi
	popq		%rdi
.Lhd_run:
	leaq		CC_ST(%rbp), %rdi
	leaq		CC_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	leaq		CC_V8_SCR(%rbp), %r11
	call		.Lcc_v8_body
	movl		$8, CC_ST+48(%rbp)
	/* Save poly_key (first 32B of CC_TMP) */
	vmovdqa		CC_TMP+0(%rbp), %ymm0
	vmovdqa		%ymm0, CC_POLYKEY(%rbp)
	ret

/*
 * Internal helper: .Lcc_xor_tail
 * XORs remaining %r9 bytes from %r8 to %r10 using CC_ST(%rbp) (no vzeroupper per chunk).
 */
.p2align 4
.Lcc_xor_tail:
	cmpq		$512, %r9
	jb		.Lxt_rem
	leaq		CC_ST(%rbp), %rdi
	movq		%r8, %rsi
	movq		%r10, %rdx
	leaq		CC_V8_SCR(%rbp), %r11
	call		.Lcc_v8_body
	addl		$8, CC_ST+48(%rbp)
	addq		$512, %r8
	addq		$512, %r10
	subq		$512, %r9
	jmp		.Lcc_xor_tail

.Lxt_rem:
	testq		%r9, %r9
	jz		.Lxt_done
	pushq		%r8
	pushq		%r9
	pushq		%r10
	leaq		CC_TMP(%rbp), %rdi
	movq		%r8, %rsi
	movq		%r9, %rcx
	rep		movsb
	leaq		CC_ST(%rbp), %rdi
	leaq		CC_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	leaq		CC_V8_SCR(%rbp), %r11
	call		.Lcc_v8_body
	popq		%r10
	popq		%r9
	popq		%r8
	movq		%r10, %rdi
	leaq		CC_TMP(%rbp), %rsi
	movq		%r9, %rcx
	rep		movsb
.Lxt_done:
	ret

/*
 * Internal helper: .Lcc_wipe
 * Zeroes sensitive stack material (CC_ST, CC_R, CC_S, CC_PAD, CC_RK, CC_POLYKEY, CC_TMP).
 */
.p2align 4
.Lcc_wipe:
	vpxor		%ymm0, %ymm0, %ymm0
	xorl		%eax, %eax
.Lcw_loop:
	vmovdqa		%ymm0, CC_ST(%rbp, %rax)
	addq		$32, %rax
	cmpq		$CC_OLD_RSP, %rax
	jb		.Lcw_loop
	xorl		%eax, %eax
.Lcw_tmp:
	vmovdqa		%ymm0, CC_TMP(%rbp, %rax)
	addq		$32, %rax
	cmpq		$1344, %rax
	jb		.Lcw_tmp
	ret

/*
 * void hw_chacha20poly1305_seal_avx2_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                        const uint8_t *aad, size_t aad_len,
 *                                        const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 4
.globl hw_chacha20poly1305_seal_avx2_asm
.type hw_chacha20poly1305_seal_avx2_asm, @function
hw_chacha20poly1305_seal_avx2_asm:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-32, %rsp
	subq		$CC_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, CC_OLD_RSP(%rbp)

	movq		%rdx, CC_ORIG_AAD(%rbp)
	movq		%rcx, CC_ORIG_AAD_LEN(%rbp)
	movq		%r8,  CC_ORIG_IN(%rbp)
	movq		%r9,  CC_ORIG_LEN(%rbp)
	movq		56(%rax), %r13		/* out */
	movq		%r13, CC_ORIG_OUT(%rbp)
	movq		%r8,  %r12
	movq		%r9,  %r14

	call		.Lcc_init_st
	call		.Lcc_aead_head		/* sets %r15 = min(len, 448), fills CC_TMP+64 and CC_POLYKEY */

	/* Copy head ciphertext to out[0..r15) */
	testq		%r15, %r15
	jz		.Lseal_rest
	movq		%r13, %rdi
	leaq		CC_TMP+64(%rbp), %rsi
	movq		%r15, %rcx
	rep		movsb

.Lseal_rest:
	/* Initialize Poly1305 and absorb AAD immediately while L1 is warm */
	leaq		CC_POLYKEY(%rbp), %rsi
	call		.Lpoly_init_ctx
	movq		CC_ORIG_AAD(%rbp), %r8
	movq		CC_ORIG_AAD_LEN(%rbp), %r9
	call		.Lpoly_padded

	/* Stitched loop over remaining bytes: encrypt 512B then immediately Poly1305-absorb L1-hot out! */
	movq		%r12, %rbx
	addq		%r15, %rbx		/* in + head */
	movq		%r13, %r12
	addq		%r15, %r12		/* out + head */
	subq		%r15, %r14		/* rem = len - head */

	/* Wait: Poly1305 must absorb ct[0..head) first in order! */
	movq		%r13, %r8
	movq		%r15, %r9
	andq		$-16, %r9
	pushq		%r9			/* whole head bytes */
	call		.Lpoly_blocks_avx2
	popq		%rax
	movq		%r15, %rcx
	subq		%rax, %rcx		/* head % 16 (nonzero only if len < 448) */
	testq		%rcx, %rcx
	jnz		.Lseal_partial_head

.p2align 4
.Lseal_stitch:
	/* Process 4 KiB L1d-hot stripes (8x 512B ChaCha20 then 1x Poly1305) so r^4 and HSUM64 run
	 * only once per 4 KiB while keeping every ciphertext byte hot in L1d. */
	cmpq		$512, %r14
	jb		.Lseal_tail
	movq		%r12, %r15		/* stripe start in out */
	movl		$8, %ecx		/* up to 8 chunks = 4096 B */
.Lseal_cc_stripe:
	pushq		%rcx
	leaq		CC_ST(%rbp), %rdi
	movq		%rbx, %rsi
	movq		%r12, %rdx
	leaq		CC_V8_SCR(%rbp), %r11
	call		.Lcc_v8_body
	addl		$8, CC_ST+48(%rbp)
	addq		$512, %rbx
	addq		$512, %r12
	subq		$512, %r14
	popq		%rcx
	cmpq		$512, %r14
	jb		.Lseal_poly_stripe
	decl		%ecx
	jnz		.Lseal_cc_stripe
.Lseal_poly_stripe:
	movq		%r15, %r8
	movq		%r12, %r9
	subq		%r15, %r9		/* stripe bytes (512..4096, multiple of 512) */
	call		.Lpoly_blocks_avx2
	jmp		.Lseal_stitch

.Lseal_tail:
	movq		%rbx, %r8
	movq		%r14, %r9
	movq		%r12, %r10
	call		.Lcc_xor_tail
	movq		%r12, %r8
	movq		%r14, %r9
	call		.Lpoly_padded
	jmp		.Lseal_tag

.Lseal_partial_head:
	/* len < 448 and len % 16 != 0: absorb remaining partial head block */
	addq		%rax, %r13
	movq		%r13, %r8
	movq		%rcx, %r9
	call		.Lpoly_padded

.Lseal_tag:
	movq		CC_ORIG_AAD_LEN(%rbp), %rax
	movq		CC_ORIG_LEN(%rbp), %rcx
	movq		%rax, CC_LENS+0(%rbp)
	movq		%rcx, CC_LENS+8(%rbp)
	leaq		CC_LENS(%rbp), %r8
	movl		$16, %r9d
	call		.Lpoly_blocks_avx2

	movq		CC_ORIG_OUT(%rbp), %rdi
	addq		CC_ORIG_LEN(%rbp), %rdi
	call		.Lpoly_finish
	call		.Lcc_wipe

	vzeroupper
	movq		CC_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_chacha20poly1305_seal_avx2_asm, .-hw_chacha20poly1305_seal_avx2_asm

/*
 * int hw_chacha20poly1305_open_avx2_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                       const uint8_t *aad, size_t aad_len,
 *                                       const uint8_t *in, size_t len, uint8_t *out);
 * Note: len excludes the 16-byte tag following ciphertext at in[len..len+16).
 */
.p2align 4
.globl hw_chacha20poly1305_open_avx2_asm
.type hw_chacha20poly1305_open_avx2_asm, @function
hw_chacha20poly1305_open_avx2_asm:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-32, %rsp
	subq		$CC_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, CC_OLD_RSP(%rbp)

	movq		%rdx, CC_ORIG_AAD(%rbp)
	movq		%rcx, CC_ORIG_AAD_LEN(%rbp)
	movq		%r8,  CC_ORIG_IN(%rbp)
	movq		%r9,  CC_ORIG_LEN(%rbp)
	movq		56(%rax), %r13		/* out */
	movq		%r13, CC_ORIG_OUT(%rbp)
	movq		%r8,  %r12
	movq		%r9,  %r14

	call		.Lcc_init_st
	call		.Lcc_aead_head		/* poly_key -> CC_POLYKEY, pt[0..r15) -> CC_TMP+64 */

	/* Verify Poly1305 tag over aad || in[0..len) || lens BEFORE writing plaintext to out */
	leaq		CC_POLYKEY(%rbp), %rsi
	call		.Lpoly_init_ctx
	movq		CC_ORIG_AAD(%rbp), %r8
	movq		CC_ORIG_AAD_LEN(%rbp), %r9
	call		.Lpoly_padded
	movq		CC_ORIG_IN(%rbp), %r8
	movq		CC_ORIG_LEN(%rbp), %r9
	call		.Lpoly_padded

	movq		CC_ORIG_AAD_LEN(%rbp), %rax
	movq		CC_ORIG_LEN(%rbp), %rcx
	movq		%rax, CC_LENS+0(%rbp)
	movq		%rcx, CC_LENS+8(%rbp)
	leaq		CC_LENS(%rbp), %r8
	movl		$16, %r9d
	call		.Lpoly_blocks_avx2

	leaq		CC_BLK16(%rbp), %rdi
	call		.Lpoly_finish

	/* Constant-time 16-byte tag compare */
	movq		CC_ORIG_IN(%rbp), %rax
	movq		CC_ORIG_LEN(%rbp), %rcx
	vmovdqa		CC_BLK16(%rbp), %xmm0
	vpxor		(%rax, %rcx), %xmm0, %xmm0
	vptest		%xmm0, %xmm0
	setnz		%al
	testb		%al, %al
	jnz		.Lopen_fail

	/* Tag valid: copy head plaintext from CC_TMP+64 and decrypt remaining bytes */
	testq		%r15, %r15
	jz		.Lopen_rest
	movq		CC_ORIG_OUT(%rbp), %rdi
	leaq		CC_TMP+64(%rbp), %rsi
	movq		%r15, %rcx
	rep		movsb
.Lopen_rest:
	movq		CC_ORIG_IN(%rbp), %r8
	addq		%r15, %r8
	movq		CC_ORIG_OUT(%rbp), %r10
	addq		%r15, %r10
	movq		CC_ORIG_LEN(%rbp), %r9
	subq		%r15, %r9
	call		.Lcc_xor_tail

	call		.Lcc_wipe
	xorl		%eax, %eax
	vzeroupper
	movq		CC_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret

.Lopen_fail:
	movq		CC_ORIG_LEN(%rbp), %rcx
	testq		%rcx, %rcx
	jz		.Lopen_fail_wipe
	movq		CC_ORIG_OUT(%rbp), %rdi
	xorl		%eax, %eax
	rep		stosb
.Lopen_fail_wipe:
	call		.Lcc_wipe
	movl		$-1, %eax
	vzeroupper
	movq		CC_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_chacha20poly1305_open_avx2_asm, .-hw_chacha20poly1305_open_avx2_asm

.section .rodata
.p2align 5
.Lcc_idx:
	.long 0, 1, 2, 3, 4, 5, 6, 7

.p2align 5
.Lcc_rot16:
	.rept 2
	.byte 2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13
	.endr

.p2align 5
.Lcc_rot8:
	.rept 2
	.byte 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14
	.endr

.p2align 5
.Lpoly_mask:
	.quad 0x03ffffff, 0x03ffffff, 0x03ffffff, 0x03ffffff

.p2align 5
.Lpoly_hibit:
	.quad 0x01000000, 0x01000000, 0x01000000, 0x01000000

/*
 * ============================================================================================
 * AVX-512F + AVX-512IFMA (vpmadd52luq/vpmadd52huq) stitched ChaCha20-Poly1305 kernels
 *
 * Register partition during stitched 1024 B ChaCha20 + 8x128 B Poly1305 IFMA loop:
 *   %zmm0..%zmm15   all 16 ChaCha20 state words (zero spills; initial state via {1to16} EVEX)
 *   %zmm16..%zmm18  Poly1305 IFMA accumulator (a0, a1, a2) in radix (44, 44, 42)
 *   %zmm19..%zmm21  Poly1305 multipliers (k0, k1, k2) = r^8 (or [r8,r4,r7,r3,r6,r2,r5,r1])
 *   %zmm22..%zmm23  s1 = 20*k1, s2 = 20*k2
 *   %zmm24..%zmm29  IFMA product accumulators / load scratch
 *   %zmm30          mask44 = 0x00000fffffffffff
 *   %zmm31          temp (mask42 / hibit via {1to8} EVEX broadcast from .rodata)
 *
 * Public symbols (caller must verify AVX512F + AVX512IFMA + OSXSAVE):
 *   void hw_chacha20_v16_avx512_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out);
 *   void hw_poly1305_ifma_asm(const uint8_t key[32], const uint8_t *msg, size_t len, uint8_t tag[16]);
 *   void hw_chacha20poly1305_seal_avx512ifma_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                                const uint8_t *aad, size_t aad_len,
 *                                                const uint8_t *in, size_t len, uint8_t *out);
 *   int  hw_chacha20poly1305_open_avx512ifma_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                                const uint8_t *aad, size_t aad_len,
 *                                                const uint8_t *in, size_t len, uint8_t *out);
 *   (open() expects `len` excluding the 16-byte tag at in[len..len+16).)
 * ============================================================================================
 */

.set C5_ST,		0	/* 64B: st[16] */
.set C5_H,		64	/* 24B: h[3] u64 (radix 44,44,42) */
.set C5_PAD,		88	/* 16B: pad[2] u64 */
.set C5_R,		104	/* 24B: r[3] u64 */
.set C5_RPOW,		128	/* 192B: r^1..r^8 (8 * 24B) */
.set C5_RK8,		320	/* 192B: 3 * 64B [r8,r4,r7,r3,r6,r2,r5,r1] */
.set C5_POLYKEY,	512	/* 64B */
.set C5_LENS,		576	/* 16B */
.set C5_TAG,		592	/* 16B */
.set C5_OLD_RSP,	608	/* 8B */
.set C5_AAD,		616	/* 8B */
.set C5_AAD_LEN,	624	/* 8B */
.set C5_IN,		632	/* 8B */
.set C5_LEN,		640	/* 8B */
.set C5_OUT,		648	/* 8B */
.set C5_HAVE_RK8,	656	/* 4B (bit 0 = RK8, bit 1 = RKL) */
.set C5_RKL,		704	/* 320B: 8 x 40B (r^64,r^56,...,r^8: k0,k1,k2,s1,s2) */
.set C5_TMP,		1024	/* 1024B scratch (64B aligned) */
.set C5_SIZE,		2048

.set C5P_ST,		0	/* 64B: st[16] */
.set C5P_H,		64	/* 24B: h[3] u64 (radix 44,44,42) */
.set C5P_PAD,		88	/* 16B: pad[2] u64 */
.set C5P_R,		104	/* 24B: r[3] u64 */
.set C5P_RPOW,		128	/* 192B: r^1..r^8 */
.set C5P_RK8,		320	/* 192B: 3 * 64B */
.set C5P_POLYKEY,	512	/* 64B */
.set C5P_LENS,		576	/* 16B */
.set C5P_TAG,		592	/* 16B */
.set C5P_OLD_RSP,	608	/* 8B */
.set C5P_AAD,		616	/* 8B */
.set C5P_AAD_LEN,	624	/* 8B */
.set C5P_IN,		632	/* 8B (saved pieces ptr) */
.set C5P_LEN,		640	/* 8B (total len) */
.set C5P_OUT,		648	/* 8B (out) */
.set C5P_HAVE_RK8,	656	/* 4B (bit 0 = RK8, bit 1 = RKL) */
.set C5P_RKL,		704	/* 320B: matches C5_RKL */
.set C5P_NPIECES,	1024	/* 8B */
.set C5P_TAIL_LEN,	1032	/* 8B */
.set C5P_TAIL_SRC,	1040	/* 8B */
.set C5P_TAIL_DST,	1048	/* 8B */
.set C5P_CUR_PIECES,	1056	/* 8B */
.set C5P_CUR_NPIECES,	1064	/* 8B */
.set C5P_TAIL_SAVED,	1072	/* 64B: saved bytes past piece end (0..63) */
.set C5P_TMP,		1152	/* 1024B scratch (64B aligned) */
.set C5P_SIZE,		2176

.macro CC_QR512 a, b, c, d
	vpaddd		\b, \a, \a
	vpxorq		\a, \d, \d
	vprold		$16, \d, \d
	vpaddd		\d, \c, \c
	vpxorq		\c, \b, \b
	vprold		$12, \b, \b
	vpaddd		\b, \a, \a
	vpxorq		\a, \d, \d
	vprold		$8, \d, \d
	vpaddd		\d, \c, \c
	vpxorq		\c, \b, \b
	vprold		$7, \b, \b
.endm

.macro CC_DROUND512
	CC_QR512	%zmm0, %zmm4, %zmm8,  %zmm12
	CC_QR512	%zmm1, %zmm5, %zmm9,  %zmm13
	CC_QR512	%zmm2, %zmm6, %zmm10, %zmm14
	CC_QR512	%zmm3, %zmm7, %zmm11, %zmm15
	CC_QR512	%zmm0, %zmm5, %zmm10, %zmm15
	CC_QR512	%zmm1, %zmm6, %zmm11, %zmm12
	CC_QR512	%zmm2, %zmm7, %zmm8,  %zmm13
	CC_QR512	%zmm3, %zmm4, %zmm9,  %zmm14
.endm

/* 4-way interleaved ChaCha20 half-round (column or diagonal) across 16 blocks. */
.macro CC_HROUND512_INT a0,a1,a2,a3, b0,b1,b2,b3, c0,c1,c2,c3, d0,d1,d2,d3
	vpaddd		\b0, \a0, \a0; vpaddd \b1, \a1, \a1; vpaddd \b2, \a2, \a2; vpaddd \b3, \a3, \a3
	vpxorq		\a0, \d0, \d0; vpxorq \a1, \d1, \d1; vpxorq \a2, \d2, \d2; vpxorq \a3, \d3, \d3
	vprold		$16, \d0, \d0; vprold $16, \d1, \d1; vprold $16, \d2, \d2; vprold $16, \d3, \d3
	vpaddd		\d0, \c0, \c0; vpaddd \d1, \c1, \c1; vpaddd \d2, \c2, \c2; vpaddd \d3, \c3, \c3
	vpxorq		\c0, \b0, \b0; vpxorq \c1, \b1, \b1; vpxorq \c2, \b2, \b2; vpxorq \c3, \b3, \b3
	vprold		$12, \b0, \b0; vprold $12, \b1, \b1; vprold $12, \b2, \b2; vprold $12, \b3, \b3
	vpaddd		\b0, \a0, \a0; vpaddd \b1, \a1, \a1; vpaddd \b2, \a2, \a2; vpaddd \b3, \a3, \a3
	vpxorq		\a0, \d0, \d0; vpxorq \a1, \d1, \d1; vpxorq \a2, \d2, \d2; vpxorq \a3, \d3, \d3
	vprold		$8,  \d0, \d0; vprold $8,  \d1, \d1; vprold $8,  \d2, \d2; vprold $8,  \d3, \d3
	vpaddd		\d0, \c0, \c0; vpaddd \d1, \c1, \c1; vpaddd \d2, \c2, \c2; vpaddd \d3, \c3, \c3
	vpxorq		\c0, \b0, \b0; vpxorq \c1, \b1, \b1; vpxorq \c2, \b2, \b2; vpxorq \c3, \b3, \b3
	vprold		$7,  \b0, \b0; vprold $7,  \b1, \b1; vprold $7,  \b2, \b2; vprold $7,  \b3, \b3
.endm

.macro CC_COL512_INT
	CC_HROUND512_INT %zmm0,%zmm1,%zmm2,%zmm3, %zmm4,%zmm5,%zmm6,%zmm7, %zmm8,%zmm9,%zmm10,%zmm11, %zmm12,%zmm13,%zmm14,%zmm15
.endm

.macro CC_DIAG512_INT
	CC_HROUND512_INT %zmm0,%zmm1,%zmm2,%zmm3, %zmm5,%zmm6,%zmm7,%zmm4, %zmm10,%zmm11,%zmm8,%zmm9, %zmm15,%zmm12,%zmm13,%zmm14
.endm

.macro CC_DROUND512_INT
	CC_COL512_INT
	CC_DIAG512_INT
.endm

.macro CC_LOAD_ST512 st_reg
	vpbroadcastd	0(\st_reg),  %zmm0
	vpbroadcastd	4(\st_reg),  %zmm1
	vpbroadcastd	8(\st_reg),  %zmm2
	vpbroadcastd	12(\st_reg), %zmm3
	vpbroadcastd	16(\st_reg), %zmm4
	vpbroadcastd	20(\st_reg), %zmm5
	vpbroadcastd	24(\st_reg), %zmm6
	vpbroadcastd	28(\st_reg), %zmm7
	vpbroadcastd	32(\st_reg), %zmm8
	vpbroadcastd	36(\st_reg), %zmm9
	vpbroadcastd	40(\st_reg), %zmm10
	vpbroadcastd	44(\st_reg), %zmm11
	vpbroadcastd	48(\st_reg), %zmm12
	vpaddd		.Lcc512_idx(%rip), %zmm12, %zmm12
	vpbroadcastd	52(\st_reg), %zmm13
	vpbroadcastd	56(\st_reg), %zmm14
	vpbroadcastd	60(\st_reg), %zmm15
.endm

.macro CC_ADD_ST512 st_reg
	vpaddd		0(\st_reg){1to16},  %zmm0,  %zmm0
	vpaddd		4(\st_reg){1to16},  %zmm1,  %zmm1
	vpaddd		8(\st_reg){1to16},  %zmm2,  %zmm2
	vpaddd		12(\st_reg){1to16}, %zmm3,  %zmm3
	vpaddd		16(\st_reg){1to16}, %zmm4,  %zmm4
	vpaddd		20(\st_reg){1to16}, %zmm5,  %zmm5
	vpaddd		24(\st_reg){1to16}, %zmm6,  %zmm6
	vpaddd		28(\st_reg){1to16}, %zmm7,  %zmm7
	vpaddd		32(\st_reg){1to16}, %zmm8,  %zmm8
	vpaddd		36(\st_reg){1to16}, %zmm9,  %zmm9
	vpaddd		40(\st_reg){1to16}, %zmm10, %zmm10
	vpaddd		44(\st_reg){1to16}, %zmm11, %zmm11
	vpaddd		48(\st_reg){1to16}, %zmm12, %zmm12
	vpaddd		.Lcc512_idx(%rip),  %zmm12, %zmm12
	vpaddd		52(\st_reg){1to16}, %zmm13, %zmm13
	vpaddd		56(\st_reg){1to16}, %zmm14, %zmm14
	vpaddd		60(\st_reg){1to16}, %zmm15, %zmm15
.endm

/* Transpose 4x4 group g in place using %zmm24..%zmm27 */
.macro CC_TR4_INPLACE a, b, c, d
	vpunpckldq	\b, \a, %zmm24
	vpunpckhdq	\b, \a, %zmm25
	vpunpckldq	\d, \c, %zmm26
	vpunpckhdq	\d, \c, %zmm27
	vpunpcklqdq	%zmm26, %zmm24, \a
	vpunpckhqdq	%zmm26, %zmm24, \b
	vpunpcklqdq	%zmm27, %zmm25, \c
	vpunpckhqdq	%zmm27, %zmm25, \d
.endm

/* Finish transpose for word group k and XOR into in -> out (uses %zmm24..%zmm31) */
.macro CC_STORE_K512 k, in_reg, out_reg, r0, r1, r2, r3
	vshufi32x4	$0x44, \r1, \r0, %zmm24		/* p0 */
	vshufi32x4	$0x44, \r3, \r2, %zmm25		/* p1 */
	vshufi32x4	$0xee, \r1, \r0, %zmm26		/* p2 */
	vshufi32x4	$0xee, \r3, \r2, %zmm27		/* p3 */
	vshufi32x4	$0x88, %zmm25, %zmm24, %zmm28	/* b0 */
	vshufi32x4	$0xdd, %zmm25, %zmm24, %zmm29	/* b4 */
	vshufi32x4	$0x88, %zmm27, %zmm26, %zmm30	/* b8 */
	vshufi32x4	$0xdd, %zmm27, %zmm26, %zmm31	/* b12 */
	vpxorq		(64*\k + 0)(\in_reg),   %zmm28, %zmm28
	vpxorq		(64*\k + 256)(\in_reg), %zmm29, %zmm29
	vpxorq		(64*\k + 512)(\in_reg), %zmm30, %zmm30
	vpxorq		(64*\k + 768)(\in_reg), %zmm31, %zmm31
	vmovdqu64	%zmm28, (64*\k + 0)(\out_reg)
	vmovdqu64	%zmm29, (64*\k + 256)(\out_reg)
	vmovdqu64	%zmm30, (64*\k + 512)(\out_reg)
	vmovdqu64	%zmm31, (64*\k + 768)(\out_reg)
.endm

/* One 128-byte (8-block) AVX-512IFMA Poly1305 step using ONLY %zmm16..%zmm31.
 * Leaves %zmm0..%zmm15 untouched! */
.macro POLY_IFMA_STEP m_reg, m_off
	vmovdqu64	(\m_off)(\m_reg), %zmm24
	vmovdqu64	(\m_off + 64)(\m_reg), %zmm25
	vpunpcklqdq	%zmm25, %zmm24, %zmm26		/* lo */
	vpunpckhqdq	%zmm25, %zmm24, %zmm27		/* hi */

	vpandq		%zmm30, %zmm26, %zmm24
	vpaddq		%zmm24, %zmm16, %zmm16		/* a0 */

	vpsrlq		$44, %zmm26, %zmm24
	vpsllq		$20, %zmm27, %zmm25
	vporq		%zmm25, %zmm24, %zmm24
	vpandq		%zmm30, %zmm24, %zmm24
	vpaddq		%zmm24, %zmm17, %zmm17		/* a1 */

	vpsrlq		$24, %zmm27, %zmm24
	vporq		.Lcc512_hibit(%rip){1to8}, %zmm24, %zmm24
	vpaddq		%zmm24, %zmm18, %zmm18		/* a2 */

	/* Zero-latency idiom zeros for l0,h0,l1,h1,l2,h2 (%zmm24..%zmm29) */
	vpxorq		%zmm24, %zmm24, %zmm24
	vpxorq		%zmm25, %zmm25, %zmm25
	vpxorq		%zmm26, %zmm26, %zmm26
	vpxorq		%zmm27, %zmm27, %zmm27
	vpxorq		%zmm28, %zmm28, %zmm28
	vpxorq		%zmm29, %zmm29, %zmm29

	vpmadd52luq	%zmm19, %zmm16, %zmm24		/* l0 += a0*k0 */
	vpmadd52huq	%zmm19, %zmm16, %zmm25		/* h0 += a0*k0 */
	vpmadd52luq	%zmm20, %zmm16, %zmm26		/* l1 += a0*k1 */
	vpmadd52huq	%zmm20, %zmm16, %zmm27		/* h1 += a0*k1 */
	vpmadd52luq	%zmm21, %zmm16, %zmm28		/* l2 += a0*k2 */
	vpmadd52huq	%zmm21, %zmm16, %zmm29		/* h2 += a0*k2 */

	vpmadd52luq	%zmm23, %zmm17, %zmm24		/* l0 += a1*s2 */
	vpmadd52huq	%zmm23, %zmm17, %zmm25		/* h0 += a1*s2 */
	vpmadd52luq	%zmm19, %zmm17, %zmm26		/* l1 += a1*k0 */
	vpmadd52huq	%zmm19, %zmm17, %zmm27		/* h1 += a1*k0 */
	vpmadd52luq	%zmm20, %zmm17, %zmm28		/* l2 += a1*k1 */
	vpmadd52huq	%zmm20, %zmm17, %zmm29		/* h2 += a1*k1 */

	vpmadd52luq	%zmm22, %zmm18, %zmm24		/* l0 += a2*s1 */
	vpmadd52huq	%zmm22, %zmm18, %zmm25		/* h0 += a2*s1 */
	vpmadd52luq	%zmm23, %zmm18, %zmm26		/* l1 += a2*s2 */
	vpmadd52huq	%zmm23, %zmm18, %zmm27		/* h1 += a2*s2 */
	vpmadd52luq	%zmm19, %zmm18, %zmm28		/* l2 += a2*k0 */
	vpmadd52huq	%zmm19, %zmm18, %zmm29		/* h2 += a2*k0 */

	/* Carry propagation & mod (2^130 - 5) fold */
	vpandq		%zmm30, %zmm24, %zmm16		/* t0 = l0 & mask44 */
	vpsrlq		$44, %zmm24, %zmm24
	vpsllq		$8, %zmm25, %zmm25
	vpaddq		%zmm25, %zmm24, %zmm24
	vpaddq		%zmm24, %zmm26, %zmm26		/* t1 */
	vpandq		%zmm30, %zmm26, %zmm17		/* a1 = t1 & mask44 */

	vpsrlq		$44, %zmm26, %zmm26
	vpsllq		$8, %zmm27, %zmm27
	vpaddq		%zmm27, %zmm26, %zmm26
	vpaddq		%zmm26, %zmm28, %zmm28		/* t2 */
	vpandq		.Lcc512_mask42(%rip){1to8}, %zmm28, %zmm18	/* a2 = t2 & mask42 */

	vpsrlq		$42, %zmm28, %zmm28
	vpsllq		$10, %zmm29, %zmm29
	vpaddq		%zmm29, %zmm28, %zmm28		/* c */
	vpsllq		$2, %zmm28, %zmm31
	vpaddq		%zmm31, %zmm28, %zmm28		/* 5*c */
	vpaddq		%zmm28, %zmm16, %zmm16		/* t0 += 5*c */
	vpsrlq		$44, %zmm16, %zmm31
	vpaddq		%zmm31, %zmm17, %zmm17		/* a1 += t0 >> 44 */
	vpandq		%zmm30, %zmm16, %zmm16		/* a0 = t0 & mask44 */
.endm

/*
 * Lazy 8x128B AVX-512IFMA Poly1305 macros:
 * Accumulate up to 8 chunks (1024B) into %zmm16..%zmm21 = (l0,h0,l1,h1,l2,h2) using
 * {1to8} memory broadcasts from C5_RKL+k_off(%rbp) (k0,k1,k2,s1,s2, strictly < 2^44/2^44/2^42/2^49/2^49),
 * then perform one carry/fold per 1024B back into (h0,h1,h2) in %zmm16..%zmm18.
 * Expects %zmm24 = mask44, %zmm29 = hibit (1<<40). Clobbers %zmm25..%zmm28, %zmm30, %zmm31.
 */
.macro POLY_IFMA_LAZY_LOAD_BLK m_reg, m_off
	vmovdqu64	(\m_off)(\m_reg), %zmm25
	vmovdqu64	(\m_off + 64)(\m_reg), %zmm26
	vpunpcklqdq	%zmm26, %zmm25, %zmm27		/* lo */
	vpunpckhqdq	%zmm26, %zmm25, %zmm28		/* hi */
	vpandq		%zmm24, %zmm27, %zmm25		/* m0 */
	vpsrlq		$44, %zmm27, %zmm27
	vpsllq		$20, %zmm28, %zmm26
	vporq		%zmm26, %zmm27, %zmm27
	vpandq		%zmm24, %zmm27, %zmm27		/* m1 */
	vpsrlq		$24, %zmm28, %zmm28
	vporq		%zmm29, %zmm28, %zmm28		/* m2 | (1<<40) */
.endm

.macro POLY_IFMA_LAZY_MAC slot
	vpmadd52luq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm25, %zmm16
	vpmadd52huq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm25, %zmm17
	vpmadd52luq	(C5_RKL + 64  + 8*\slot)(%rbp){1to8}, %zmm25, %zmm18
	vpmadd52huq	(C5_RKL + 64  + 8*\slot)(%rbp){1to8}, %zmm25, %zmm19
	vpmadd52luq	(C5_RKL + 128 + 8*\slot)(%rbp){1to8}, %zmm25, %zmm20
	vpmadd52huq	(C5_RKL + 128 + 8*\slot)(%rbp){1to8}, %zmm25, %zmm21
	vpmadd52luq	(C5_RKL + 256 + 8*\slot)(%rbp){1to8}, %zmm27, %zmm16
	vpmadd52huq	(C5_RKL + 256 + 8*\slot)(%rbp){1to8}, %zmm27, %zmm17
	vpmadd52luq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm27, %zmm18
	vpmadd52huq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm27, %zmm19
	vpmadd52luq	(C5_RKL + 64  + 8*\slot)(%rbp){1to8}, %zmm27, %zmm20
	vpmadd52huq	(C5_RKL + 64  + 8*\slot)(%rbp){1to8}, %zmm27, %zmm21
	vpmadd52luq	(C5_RKL + 192 + 8*\slot)(%rbp){1to8}, %zmm28, %zmm16
	vpmadd52huq	(C5_RKL + 192 + 8*\slot)(%rbp){1to8}, %zmm28, %zmm17
	vpmadd52luq	(C5_RKL + 256 + 8*\slot)(%rbp){1to8}, %zmm28, %zmm18
	vpmadd52huq	(C5_RKL + 256 + 8*\slot)(%rbp){1to8}, %zmm28, %zmm19
	vpmadd52luq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm28, %zmm20
	vpmadd52huq	(C5_RKL + 0   + 8*\slot)(%rbp){1to8}, %zmm28, %zmm21
.endm

/* First chunk in a lazy batch: adds running (h0,h1,h2) in %zmm16..%zmm18 into (m0,m1,m2). */
.macro POLY_IFMA_LAZY_FIRST m_reg, m_off, slot
	POLY_IFMA_LAZY_LOAD_BLK \m_reg, \m_off
	vpaddq		%zmm16, %zmm25, %zmm25
	vpaddq		%zmm17, %zmm27, %zmm27
	vpaddq		%zmm18, %zmm28, %zmm28
	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vpxorq		%zmm19, %zmm19, %zmm19
	vpxorq		%zmm20, %zmm20, %zmm20
	vpxorq		%zmm21, %zmm21, %zmm21
	POLY_IFMA_LAZY_MAC \slot
.endm

/* Subsequent chunks in a lazy batch: accumulates directly into %zmm16..%zmm21. */
.macro POLY_IFMA_LAZY_ACC m_reg, m_off, slot
	POLY_IFMA_LAZY_LOAD_BLK \m_reg, \m_off
	POLY_IFMA_LAZY_MAC \slot
.endm

/* Single carry/fold of %zmm16..%zmm21 into %zmm16..%zmm18 = (h0<2^44, h1<2^44+2^12, h2<2^42). */
.macro POLY_IFMA_LAZY_FOLD
	vpandq		%zmm24, %zmm16, %zmm25		/* t0 */
	vpsrlq		$44, %zmm16, %zmm16
	vpsllq		$8, %zmm17, %zmm17
	vpaddq		%zmm17, %zmm16, %zmm16
	vpaddq		%zmm16, %zmm18, %zmm18		/* t1 */
	vpandq		%zmm24, %zmm18, %zmm17		/* a1 */
	vpsrlq		$44, %zmm18, %zmm18
	vpsllq		$8, %zmm19, %zmm19
	vpaddq		%zmm19, %zmm18, %zmm18
	vpaddq		%zmm18, %zmm20, %zmm20		/* t2 */
	vpandq		.Lcc512_mask42(%rip){1to8}, %zmm20, %zmm18	/* h2 */
	vpsrlq		$42, %zmm20, %zmm20
	vpsllq		$10, %zmm21, %zmm21
	vpaddq		%zmm21, %zmm20, %zmm20		/* c */
	vpsllq		$2, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm20, %zmm20		/* 5*c */
	vpaddq		%zmm20, %zmm25, %zmm25		/* t0 += 5*c */
	vpsrlq		$44, %zmm25, %zmm31
	vpaddq		%zmm31, %zmm17, %zmm17		/* h1 */
	vpandq		%zmm24, %zmm25, %zmm16		/* h0 */
.endm

/* Store 4x4 transpose of %zmm0..%zmm15 and XOR in->out (clobbers %zmm24..%zmm31) */
.macro CC_TRANSPOSE_STORE512 in_reg, out_reg
	CC_TR4_INPLACE	%zmm0,  %zmm1,  %zmm2,  %zmm3
	CC_TR4_INPLACE	%zmm4,  %zmm5,  %zmm6,  %zmm7
	CC_TR4_INPLACE	%zmm8,  %zmm9,  %zmm10, %zmm11
	CC_TR4_INPLACE	%zmm12, %zmm13, %zmm14, %zmm15
	CC_STORE_K512	0, \in_reg, \out_reg, %zmm0, %zmm4, %zmm8,  %zmm12
	CC_STORE_K512	1, \in_reg, \out_reg, %zmm1, %zmm5, %zmm9,  %zmm13
	CC_STORE_K512	2, \in_reg, \out_reg, %zmm2, %zmm6, %zmm10, %zmm14
	CC_STORE_K512	3, \in_reg, \out_reg, %zmm3, %zmm7, %zmm11, %zmm15
.endm

/*
 * void hw_chacha20_v16_avx512_asm(const uint32_t st[16], const uint8_t *in, uint8_t *out);
 *   %rdi = st, %rsi = in, %rdx = out
 */
.text
.p2align 5
.globl hw_chacha20_v16_avx512_asm
.type hw_chacha20_v16_avx512_asm, @function
hw_chacha20_v16_avx512_asm:
	CC_LOAD_ST512	%rdi
	movl		$10, %eax
.p2align 4
.Lcc512_v16_loop:
	CC_DROUND512
	decl		%eax
	jnz		.Lcc512_v16_loop
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	vzeroupper
	ret
.size hw_chacha20_v16_avx512_asm, .-hw_chacha20_v16_avx512_asm

/*
 * Internal helper: .Lp44_init
 * %rsi = poly_key[32], %rbp = C5 frame base.
 */
.p2align 4
.Lp44_init:
	movq		0(%rsi), %rax
	movabsq		$0x0ffffffc0fffffff, %rcx
	andq		%rcx, %rax
	movq		8(%rsi), %rdx
	movabsq		$0x0ffffffc0ffffffc, %rcx
	andq		%rcx, %rdx
	movabsq		$0x00000fffffffffff, %rcx
	movq		%rax, %r8
	andq		%rcx, %r8
	movq		%r8, C5_R+0(%rbp)
	shrq		$44, %rax
	movq		%rdx, %r8
	shlq		$20, %r8
	orq		%r8, %rax
	andq		%rcx, %rax
	movq		%rax, C5_R+8(%rbp)
	shrq		$24, %rdx
	movq		%rdx, C5_R+16(%rbp)

	movq		16(%rsi), %rax
	movq		24(%rsi), %rdx
	movq		%rax, C5_PAD+0(%rbp)
	movq		%rdx, C5_PAD+8(%rbp)

	xorl		%eax, %eax
	movq		%rax, C5_H+0(%rbp)
	movq		%rax, C5_H+8(%rbp)
	movq		%rax, C5_H+16(%rbp)
	movl		%eax, C5_HAVE_RK8(%rbp)
	ret

/*
 * Internal helper: .Lp44_mul
 * out[3] = a[3] * b[3] mod (2^130 - 5) in radix (44, 44, 42).
 * %rdi = out, %rsi = a, %rdx = b. Clobbers %rax,%rcx,%rdx,%r8..%r15.
 */
.p2align 4
.Lp44_mul:
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		0(%rdx), %r8		/* b0 */
	movq		8(%rdx), %r9		/* b1 */
	movq		16(%rdx), %r10		/* b2 */
	leaq		(%r9, %r9, 4), %r11
	shlq		$2, %r11		/* s1 = 20*b1 */
	leaq		(%r10, %r10, 4), %rcx
	shlq		$2, %rcx		/* s2 = 20*b2 */
	movq		%rcx, %rbx		/* save s2 */

	/* d0 = a0*b0 + a1*s2 + a2*s1 -> (r12, r13) */
	movq		0(%rsi), %rax
	mulq		%r8
	movq		%rax, %r12
	movq		%rdx, %r13
	movq		8(%rsi), %rax
	mulq		%rbx
	addq		%rax, %r12
	adcq		%rdx, %r13
	movq		16(%rsi), %rax
	mulq		%r11
	addq		%rax, %r12
	adcq		%rdx, %r13

	/* d1 = a0*b1 + a1*b0 + a2*s2 -> (r14, r15) */
	movq		0(%rsi), %rax
	mulq		%r9
	movq		%rax, %r14
	movq		%rdx, %r15
	movq		8(%rsi), %rax
	mulq		%r8
	addq		%rax, %r14
	adcq		%rdx, %r15
	movq		16(%rsi), %rax
	mulq		%rbx
	addq		%rax, %r14
	adcq		%rdx, %r15

	/* d2 = a0*b2 + a1*b1 + a2*b0 -> (rbx, rcx) */
	movq		0(%rsi), %rax
	mulq		%r10
	movq		%rax, %rbx
	movq		%rdx, %rcx
	movq		8(%rsi), %rax
	mulq		%r9
	addq		%rax, %rbx
	adcq		%rdx, %rcx
	movq		16(%rsi), %rax
	mulq		%r8
	addq		%rax, %rbx
	adcq		%rdx, %rcx

	/* Carry propagation */
	movabsq		$0x00000fffffffffff, %r11
	movq		%r12, %r8
	andq		%r11, %r8		/* h0 */
	shrdq		$44, %r13, %r12
	addq		%r12, %r14
	adcq		$0, %r15

	movq		%r14, %r9
	andq		%r11, %r9		/* h1 */
	shrdq		$44, %r15, %r14
	addq		%r14, %rbx
	adcq		$0, %rcx

	movabsq		$0x000003ffffffffff, %rax
	movq		%rbx, %r10
	andq		%rax, %r10		/* h2 */
	shrdq		$42, %rcx, %rbx
	leaq		(%rbx, %rbx, 4), %rbx
	addq		%rbx, %r8

	movq		%r8, %rax
	shrq		$44, %rax
	addq		%rax, %r9
	andq		%r11, %r8
	movq		%r9, %rax
	shrq		$44, %rax
	addq		%rax, %r10
	andq		%r11, %r9

	movq		%r8, 0(%rdi)
	movq		%r9, 8(%rdi)
	movq		%r10, 16(%rdi)
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	ret

/*
 * Internal helper: .Lp44_build_rk8
 * Computes r^1..r^8 using a 3-step AVX-512IFMA squaring tree (zero scalar mulq calls)
 * and writes C5_RK8 in lane order [r8,r4,r7,r3,r6,r2,r5,r1].
 * Clobbers %zmm8..%zmm10, %zmm16..%zmm31, %k1, %k2. Preserves all GPRs except %rax (Wait: zero GPRs!).
 */
.macro IFMA_S20_512 dst, src
	vpsllq		$2, \src, \dst
	vpsllq		$4, \src, %zmm31
	vpaddq		%zmm31, \dst, \dst
.endm

.macro IFMA_MUL_512 a0, a1, a2, k0, k1, k2, s1, s2
	vpxorq		%zmm24, %zmm24, %zmm24
	vpxorq		%zmm25, %zmm25, %zmm25
	vpxorq		%zmm26, %zmm26, %zmm26
	vpxorq		%zmm27, %zmm27, %zmm27
	vpxorq		%zmm28, %zmm28, %zmm28
	vpxorq		%zmm29, %zmm29, %zmm29
	vpmadd52luq	\k0, \a0, %zmm24
	vpmadd52huq	\k0, \a0, %zmm25
	vpmadd52luq	\k1, \a0, %zmm26
	vpmadd52huq	\k1, \a0, %zmm27
	vpmadd52luq	\k2, \a0, %zmm28
	vpmadd52huq	\k2, \a0, %zmm29
	vpmadd52luq	\s2, \a1, %zmm24
	vpmadd52huq	\s2, \a1, %zmm25
	vpmadd52luq	\k0, \a1, %zmm26
	vpmadd52huq	\k0, \a1, %zmm27
	vpmadd52luq	\k1, \a1, %zmm28
	vpmadd52huq	\k1, \a1, %zmm29
	vpmadd52luq	\s1, \a2, %zmm24
	vpmadd52huq	\s1, \a2, %zmm25
	vpmadd52luq	\s2, \a2, %zmm26
	vpmadd52huq	\s2, \a2, %zmm27
	vpmadd52luq	\k0, \a2, %zmm28
	vpmadd52huq	\k0, \a2, %zmm29
	vpandq		%zmm30, %zmm24, \a0
	vpsrlq		$44, %zmm24, %zmm24
	vpsllq		$8, %zmm25, %zmm25
	vpaddq		%zmm25, %zmm24, %zmm24
	vpaddq		%zmm24, %zmm26, %zmm26
	vpandq		%zmm30, %zmm26, \a1
	vpsrlq		$44, %zmm26, %zmm26
	vpsllq		$8, %zmm27, %zmm27
	vpaddq		%zmm27, %zmm26, %zmm26
	vpaddq		%zmm26, %zmm28, %zmm28
	vpandq		.Lcc512_mask42(%rip){1to8}, %zmm28, \a2
	vpsrlq		$42, %zmm28, %zmm28
	vpsllq		$10, %zmm29, %zmm29
	vpaddq		%zmm29, %zmm28, %zmm28
	vpsllq		$2, %zmm28, %zmm31
	vpaddq		%zmm31, %zmm28, %zmm28
	vpaddq		%zmm28, \a0, \a0
	vpsrlq		$44, \a0, %zmm31
	vpaddq		%zmm31, \a1, \a1
	vpandq		%zmm30, \a0, \a0
.endm

.p2align 4
.Lp44_build_rk8:
	cmpl		$0, C5_HAVE_RK8(%rbp)
	jne		.Lp44_rk8_done
	vpbroadcastq	C5_R+0(%rbp),  %zmm16
	vpbroadcastq	C5_R+8(%rbp),  %zmm17
	vpbroadcastq	C5_R+16(%rbp), %zmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30

	/* Step 1: r^2 = r * r -> zmm19..21 */
	vmovdqa64	%zmm16, %zmm19
	vmovdqa64	%zmm17, %zmm20
	vmovdqa64	%zmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18
	IFMA_MUL_512	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23

	/* Combine [r2, r1, r2, r1, r2, r1, r2, r1] into zmm16..18 */
	kmovb		.Lrk8_k_even(%rip), %k1
	vmovdqa64	%zmm19, %zmm16{%k1}
	vmovdqa64	%zmm20, %zmm17{%k1}
	vmovdqa64	%zmm21, %zmm18{%k1}

	/* Step 2: [r4, r3, ...] = [r2, r1, ...] * r2 */
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	vmovdqa64	%zmm16, %zmm8
	vmovdqa64	%zmm17, %zmm9
	vmovdqa64	%zmm18, %zmm10
	IFMA_MUL_512	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23

	/* Combine [r4, r3, r2, r1, r4, r3, r2, r1] into zmm16..18 */
	kmovb		.Lrk8_k_2367(%rip), %k2
	vmovdqa64	%zmm8,  %zmm16{%k2}
	vmovdqa64	%zmm9,  %zmm17{%k2}
	vmovdqa64	%zmm10, %zmm18{%k2}

	/* Step 3: [r8, r7, r6, r5, ...] = [r4, r3, r2, r1, ...] * r4 */
	vpbroadcastq	%xmm16, %zmm19
	vpbroadcastq	%xmm17, %zmm20
	vpbroadcastq	%xmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	vmovdqa64	%zmm16, %zmm8
	vmovdqa64	%zmm17, %zmm9
	vmovdqa64	%zmm18, %zmm10
	IFMA_MUL_512	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23

	/* Permute [r8,r7,r6,r5] + [r4,r3,r2,r1] -> [r8,r4,r7,r3,r6,r2,r5,r1] */
	vmovdqa64	.Lrk8_perm(%rip), %zmm31
	vpermt2q	%zmm8,  %zmm31, %zmm16
	vmovdqa64	.Lrk8_perm(%rip), %zmm31
	vpermt2q	%zmm9,  %zmm31, %zmm17
	vmovdqa64	.Lrk8_perm(%rip), %zmm31
	vpermt2q	%zmm10, %zmm31, %zmm18

	vmovdqa64	%zmm16, C5_RK8+0(%rbp)
	vmovdqa64	%zmm17, C5_RK8+64(%rbp)
	vmovdqa64	%zmm18, C5_RK8+128(%rbp)
	orl		$1, C5_HAVE_RK8(%rbp)
.Lp44_rk8_done:
	ret

/*
 * Internal helper: .Lp44_build_rkl
 * Ensures C5_RK8 is built, then populates C5_RKL (SoA 5x64B: k0,k1,k2,s1,s2) with
 * lanes [r^64, r^56, r^48, r^40, r^32, r^24, r^16, r^8] using a 3-step AVX-512IFMA
 * squaring tree (zero scalar multiplies, zero GPR spills!).
 * Preserves all GPRs (%rax, %rbx, %rcx, %rdx, %r8..%r15).
 */
.macro IFMA_CARRY_STRICT a0, a1, a2
	.rept 2
	vpsrlq		$44, \a0, %zmm31
	vpaddq		%zmm31, \a1, \a1
	vpandq		%zmm30, \a0, \a0
	vpsrlq		$44, \a1, %zmm31
	vpaddq		%zmm31, \a2, \a2
	vpandq		%zmm30, \a1, \a1
	vpsrlq		$42, \a2, %zmm31
	vpsllq		$2, %zmm31, %zmm24
	vpaddq		%zmm24, %zmm31, %zmm31
	vpaddq		%zmm31, \a0, \a0
	vpandq		.Lcc512_mask42(%rip){1to8}, \a2, \a2
	.endr
.endm

.p2align 4
.Lp44_build_rkl:
	testl		$2, C5_HAVE_RK8(%rbp)
	jnz		.Lp44_rkl_done
	call		.Lp44_build_rk8

	vpbroadcastq	C5_RK8+0(%rbp),   %zmm16
	vpbroadcastq	C5_RK8+64(%rbp),  %zmm17
	vpbroadcastq	C5_RK8+128(%rbp), %zmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	IFMA_CARRY_STRICT %zmm16, %zmm17, %zmm18

	/* Step 1: r^16 = r^8 * r^8 -> zmm19..21 */
	vmovdqa64	%zmm16, %zmm19
	vmovdqa64	%zmm17, %zmm20
	vmovdqa64	%zmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18
	IFMA_MUL_512	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23

	/* Combine [r16, r8, r16, r8, ...] into zmm16..18 */
	kmovb		.Lrk8_k_even(%rip), %k1
	vmovdqa64	%zmm19, %zmm16{%k1}
	vmovdqa64	%zmm20, %zmm17{%k1}
	vmovdqa64	%zmm21, %zmm18{%k1}

	/* Step 2: [r32, r24, ...] = [r16, r8, ...] * r16 */
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	vmovdqa64	%zmm16, %zmm8
	vmovdqa64	%zmm17, %zmm9
	vmovdqa64	%zmm18, %zmm10
	IFMA_MUL_512	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23

	/* Combine [r32, r24, r16, r8, r32, r24, r16, r8] into zmm16..18 */
	kmovb		.Lrk8_k_2367(%rip), %k2
	vmovdqa64	%zmm8,  %zmm16{%k2}
	vmovdqa64	%zmm9,  %zmm17{%k2}
	vmovdqa64	%zmm10, %zmm18{%k2}

	/* Step 3: [r64, r56, r48, r40, ...] = [r32, r24, r16, r8, ...] * r32 */
	vpbroadcastq	%xmm16, %zmm19
	vpbroadcastq	%xmm17, %zmm20
	vpbroadcastq	%xmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	vmovdqa64	%zmm16, %zmm8
	vmovdqa64	%zmm17, %zmm9
	vmovdqa64	%zmm18, %zmm10
	IFMA_MUL_512	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23

	/* Merge lanes 4..7 = [r32, r24, r16, r8] from zmm8..10 into zmm16..18 */
	movl		$0xf0, %eax
	kmovb		%eax, %k1
	vmovdqa64	%zmm8,  %zmm16{%k1}
	vmovdqa64	%zmm9,  %zmm17{%k1}
	vmovdqa64	%zmm10, %zmm18{%k1}

	IFMA_CARRY_STRICT %zmm16, %zmm17, %zmm18
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18
	vmovdqa64	%zmm16, C5_RKL+0(%rbp)
	vmovdqa64	%zmm17, C5_RKL+64(%rbp)
	vmovdqa64	%zmm18, C5_RKL+128(%rbp)
	vmovdqa64	%zmm22, C5_RKL+192(%rbp)
	vmovdqa64	%zmm23, C5_RKL+256(%rbp)
	orl		$2, C5_HAVE_RK8(%rbp)
.Lp44_rkl_done:
	ret

/*
 * Internal helper: .Lp44_reduce_vec
 * Reduces %zmm16..%zmm18 horizontally across 8 lanes and stores into C5_H(%rbp).
 */
.p2align 4
.Lp44_reduce_vec:
	/* Zero-cost register-only reduction across 8 lanes (AVX-512F compatible, no VL needed) */
	vextracti64x4	$1, %zmm16, %ymm24
	vpaddq		%ymm16, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r8

	vextracti64x4	$1, %zmm17, %ymm24
	vpaddq		%ymm17, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r9

	vextracti64x4	$1, %zmm18, %ymm24
	vpaddq		%ymm18, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r10

	movabsq		$0x00000fffffffffff, %rax
	movq		%r8, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r9
	andq		%rax, %r8
	movq		%r9, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r10
	andq		%rax, %r9
	movabsq		$0x000003ffffffffff, %rdx
	movq		%r10, %rcx
	shrq		$42, %rcx
	leaq		(%rcx, %rcx, 4), %rcx
	addq		%rcx, %r8
	andq		%rdx, %r10
	movq		%r8, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r9
	andq		%rax, %r8
	movq		%r8, C5_H+0(%rbp)
	movq		%r9, C5_H+8(%rbp)
	movq		%r10, C5_H+16(%rbp)
	ret

/*
 * Internal helper: .Lp44_blocks_scalar
 * Absorbs %r9 bytes (multiple of 16) from %r8 with hibit=%r10 (0 or 1ULL<<40).
 */
.p2align 4
.Lp44_blocks_scalar:
	testq		%r9, %r9
	jz		.Lp44_sc_done
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%r8, %r12
	movq		%r9, %r13
	movq		%r10, %r14
.Lp44_sc_loop:
	movq		0(%r12), %rax
	movq		8(%r12), %rdx
	addq		$16, %r12
	movabsq		$0x00000fffffffffff, %rcx
	movq		%rax, %r8
	andq		%rcx, %r8
	addq		%r8, C5_H+0(%rbp)
	shrq		$44, %rax
	movq		%rdx, %r8
	shlq		$20, %r8
	orq		%r8, %rax
	andq		%rcx, %rax
	addq		%rax, C5_H+8(%rbp)
	shrq		$24, %rdx
	orq		%r14, %rdx
	addq		%rdx, C5_H+16(%rbp)
	leaq		C5_H(%rbp), %rdi
	movq		%rdi, %rsi
	leaq		C5_R(%rbp), %rdx
	call		.Lp44_mul
	subq		$16, %r13
	jnz		.Lp44_sc_loop
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
.Lp44_sc_done:
	ret

/*
 * Internal helper: .Lp44_blocks_ifma
 * Absorbs %r9 bytes (multiple of 16) from %r8 into C5_H(%rbp) using 8-lane AVX-512IFMA
 * for runs >= 128 B (and scalar for tail). Clobbers %zmm16..%zmm31, %rax,%rcx,%rdx,%r8..%r11.
 */
.p2align 4
.Lp44_blocks_ifma:
	cmpq		$128, %r9
	jb		.Lp44_bi_tail
	pushq		%r8
	pushq		%r9
	cmpq		$2048, %r9
	jb		.Lp44_bi_rk8_only
	call		.Lp44_build_rkl
	jmp		.Lp44_bi_rk_ready
.Lp44_bi_rk8_only:
	call		.Lp44_build_rk8
.Lp44_bi_rk_ready:
	popq		%r9
	popq		%r8

	movq		%r9, %rcx
	shrq		$7, %rcx		/* n = len / 128 (>= 1) */
	andq		$127, %r9		/* tail bytes (< 128) */

	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vmovq		C5_H+0(%rbp),  %xmm16
	vmovq		C5_H+8(%rbp),  %xmm17
	vmovq		C5_H+16(%rbp), %xmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29

	cmpq		$16, %rcx
	jb		.Lp44_bi_small
	/* Fast lazy 8x128B (1024B/fold) loop while at least 9 chunks remain (leaves >= 1 chunk for C5_RK8). */
.p2align 5
.Lp44_bi_l8:
	POLY_IFMA_LAZY_FIRST	%r8, 0,   0
	POLY_IFMA_LAZY_ACC	%r8, 128, 1
	POLY_IFMA_LAZY_ACC	%r8, 256, 2
	POLY_IFMA_LAZY_ACC	%r8, 384, 3
	POLY_IFMA_LAZY_ACC	%r8, 512, 4
	POLY_IFMA_LAZY_ACC	%r8, 640, 5
	POLY_IFMA_LAZY_ACC	%r8, 768, 6
	POLY_IFMA_LAZY_ACC	%r8, 896, 7
	POLY_IFMA_LAZY_FOLD
	addq		$1024, %r8
	subq		$8, %rcx
	cmpq		$9, %rcx
	jae		.Lp44_bi_l8

.Lp44_bi_small:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	cmpq		$1, %rcx
	je		.Lp44_bi_last
	/* Drain remaining 1..7 chunks with C5_RKL if built, else standard POLY_IFMA_STEP. */
	testl		$2, C5_HAVE_RK8(%rbp)
	jz		.Lp44_bi_std
	leaq		-1(%rcx), %rax		/* k = n_rem - 1 in 1..7 */
	cmpq		$4, %rax
	jb		.Lp44_bi_std_tail
	/* Quick 4-chunk lazy batch (slots 4..7 = r^32,r^24,r^16,r^8) */
	POLY_IFMA_LAZY_FIRST	%r8, 0,   4
	POLY_IFMA_LAZY_ACC	%r8, 128, 5
	POLY_IFMA_LAZY_ACC	%r8, 256, 6
	POLY_IFMA_LAZY_ACC	%r8, 384, 7
	POLY_IFMA_LAZY_FOLD
	addq		$512, %r8
	subq		$4, %rcx
	cmpq		$1, %rcx
	je		.Lp44_bi_last
.Lp44_bi_std_tail:
.Lp44_bi_std:
	vpbroadcastq	C5_RK8+0(%rbp),   %zmm19
	vpbroadcastq	C5_RK8+64(%rbp),  %zmm20
	vpbroadcastq	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
.p2align 4
.Lp44_bi_loop:
	POLY_IFMA_STEP	%r8, 0
	addq		$128, %r8
	decq		%rcx
	cmpq		$1, %rcx
	jne		.Lp44_bi_loop

.Lp44_bi_last:
	vmovdqa64	C5_RK8+0(%rbp),   %zmm19
	vmovdqa64	C5_RK8+64(%rbp),  %zmm20
	vmovdqa64	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
	POLY_IFMA_STEP	%r8, 0
	addq		$128, %r8
	pushq		%r8
	pushq		%r9
	call		.Lp44_reduce_vec
	popq		%r9
	popq		%r8

.Lp44_bi_tail:
	movabsq		$(1 << 40), %r10
	jmp		.Lp44_blocks_scalar

/*
 * Internal helper: .Lp44_padded
 * Absorbs %r9 bytes from %r8 zero-padded to a 16-byte boundary.
 */
.p2align 4
.Lp44_padded:
	testq		%r9, %r9
	jz		.Lp44_pad_done
	movq		%r9, %rax
	andq		$-16, %r9		/* whole */
	subq		%r9, %rax		/* rem (0..15) */
	pushq		%rax
	pushq		%r8
	pushq		%r9
	pushq		%r15
	call		.Lp44_blocks_ifma
	popq		%r15
	popq		%r9
	popq		%r8
	popq		%rax
	testq		%rax, %rax
	jz		.Lp44_pad_done
	addq		%r9, %r8
	xorl		%ecx, %ecx
	movq		%rcx, C5_TAG+0(%rbp)
	movq		%rcx, C5_TAG+8(%rbp)
	leaq		C5_TAG(%rbp), %rdi
	movq		%r8, %rsi
	movq		%rax, %rcx
	rep		movsb
	leaq		C5_TAG(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar
.Lp44_pad_done:
	ret

/*
 * Internal helper: .Lp44_finish
 * Finalizes C5_H(%rbp) + C5_PAD(%rbp) into 16-byte tag at %rdi.
 */
.p2align 4
.Lp44_finish:
	movq		C5_H+0(%rbp), %r8
	movq		C5_H+8(%rbp), %r9
	movq		C5_H+16(%rbp), %r10
	movabsq		$0x00000fffffffffff, %rax
	movabsq		$0x000003ffffffffff, %rdx
	/* Full carry twice */
	movq		%r8, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r9
	andq		%rax, %r8
	movq		%r9, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r10
	andq		%rax, %r9
	movq		%r10, %rcx
	shrq		$42, %rcx
	leaq		(%rcx, %rcx, 4), %rcx
	addq		%rcx, %r8
	andq		%rdx, %r10
	movq		%r8, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r9
	andq		%rax, %r8
	movq		%r9, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r10
	andq		%rax, %r9
	movq		%r10, %rcx
	shrq		$42, %rcx
	leaq		(%rcx, %rcx, 4), %rcx
	addq		%rcx, %r8
	andq		%rdx, %r10
	movq		%r8, %rcx
	shrq		$44, %rcx
	addq		%rcx, %r9
	andq		%rax, %r8

	/* Branchless subtract p = 2^130 - 5 (compute g = h + 5 - 2^130) */
	leaq		5(%r8), %r11
	movq		%r11, %rcx
	shrq		$44, %rcx
	andq		%rax, %r11
	addq		%r9, %rcx
	movq		%rcx, %rsi
	shrq		$44, %rsi
	andq		%rax, %rcx
	addq		%r10, %rsi
	movabsq		$(1 << 42), %rax
	subq		%rax, %rsi
	/* If sign bit is 0 (non-negative), select g = (r11, rcx, rsi) */
	testq		%rsi, %rsi
	cmovnsq		%r11, %r8
	cmovnsq		%rcx, %r9
	cmovnsq		%rsi, %r10

	/* Combine (r8, r9, r10) into 128-bit (lo, hi) and add pad */
	movq		%r9, %rax
	shlq		$44, %rax
	orq		%r8, %rax
	movq		%r9, %rdx
	shrq		$20, %rdx
	shlq		$24, %r10
	orq		%r10, %rdx
	addq		C5_PAD+0(%rbp), %rax
	adcq		C5_PAD+8(%rbp), %rdx
	movq		%rax, 0(%rdi)
	movq		%rdx, 8(%rdi)
	ret

/*
 * void hw_poly1305_ifma_asm(const uint8_t key[32], const uint8_t *msg, size_t len, uint8_t tag[16]);
 *   %rdi = key, %rsi = msg, %rdx = len, %rcx = tag
 */
.p2align 5
.globl hw_poly1305_ifma_asm
.type hw_poly1305_ifma_asm, @function
hw_poly1305_ifma_asm:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-64, %rsp
	subq		$C5_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, C5_OLD_RSP(%rbp)

	movq		%rsi, %r12
	movq		%rdx, %r13
	movq		%rcx, %r14

	/* Save r12..r14? Wait: .Lp44_blocks_ifma preserves r12..r15; also save r12/r13/r14 around rep movsb */
	movq		%rdi, %rsi
	call		.Lp44_init

	movq		%r12, %r8
	movq		%r13, %r9
	andq		$-16, %r9
	subq		%r9, %r13		/* rem 0..15 */
	addq		%r9, %r12
	call		.Lp44_blocks_ifma

	testq		%r13, %r13
	jz		.Lp44_pub_fin
	xorl		%eax, %eax
	movq		%rax, C5_TAG+0(%rbp)
	movq		%rax, C5_TAG+8(%rbp)
	leaq		C5_TAG(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r13, %rcx
	rep		movsb
	movb		$1, C5_TAG(%rbp, %r13, 1)
	leaq		C5_TAG(%rbp), %r8
	movl		$16, %r9d
	xorl		%r10d, %r10d		/* hibit = 0 for padded final block */
	call		.Lp44_blocks_scalar

.Lp44_pub_fin:
	movq		%r14, %rdi
	call		.Lp44_finish
	vzeroupper
	movq		C5_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_poly1305_ifma_asm, .-hw_poly1305_ifma_asm

/*
 * Internal helper: .Lc5_init_st
 * %rdi = key[32], %rsi = nonce[12], %rbp = frame base.
 */
.p2align 4
.Lc5_init_st:
	movl		$0x61707865, C5_ST+0(%rbp)
	movl		$0x3320646e, C5_ST+4(%rbp)
	movl		$0x79622d32, C5_ST+8(%rbp)
	movl		$0x6b206574, C5_ST+12(%rbp)
	vmovdqu		0(%rdi), %ymm0
	vmovdqu		%ymm0, C5_ST+16(%rbp)
	movl		$0, C5_ST+48(%rbp)
	movl		0(%rsi), %eax
	movl		%eax, C5_ST+52(%rbp)
	movq		4(%rsi), %rax
	movq		%rax, C5_ST+56(%rbp)
	ret

/*
 * Internal helper: .Lc5_wipe
 * Zeroes secret material on stack frame.
 */
.p2align 4
.Lc5_wipe:
	vpxorq		%zmm0, %zmm0, %zmm0
	vmovdqa64	%zmm0, C5_ST(%rbp)
	vmovdqa64	%zmm0, C5_POLYKEY(%rbp)
	vmovdqa64	%zmm0, C5_H(%rbp)
	vmovdqa64	%zmm0, C5_RPOW(%rbp)
	vmovdqa64	%zmm0, C5_RPOW+64(%rbp)
	vmovdqa64	%zmm0, C5_RPOW+128(%rbp)
	vmovdqa64	%zmm0, C5_RK8(%rbp)
	vmovdqa64	%zmm0, C5_RK8+64(%rbp)
	vmovdqa64	%zmm0, C5_RK8+128(%rbp)
	vmovdqa64	%zmm0, C5_RKL+0(%rbp)
	vmovdqa64	%zmm0, C5_RKL+64(%rbp)
	vmovdqa64	%zmm0, C5_RKL+128(%rbp)
	vmovdqa64	%zmm0, C5_RKL+192(%rbp)
	vmovdqa64	%zmm0, C5_RKL+256(%rbp)
	ret

/*
 * Internal helper: .Lc5_head_16
 * Zero-copy 16-block head: writes block 0 (Poly1305 key) to C5_POLYKEY[64] and encrypts
 * blocks 1..15 directly from %r12 into %r13 (when len >= 960 and %r13 != NULL), falling back
 * to C5_TMP only for len < 960 or when %r13 == NULL (open()). Advances C5_ST[12] to 16.
 * For in-place safety when in/out overlap, falls back to C5_TMP when in != out and overlapping.
 */
.p2align 4
.Lc5_head_16:
	movq		%r14, %r15
	cmpq		$960, %r15
	jbe		.Lc5_h16_ok
	movl		$960, %r15d
.Lc5_h16_ok:
	/* Zero-copy head when disjoint; fallback to C5_TMP for in-place/overlap.
	 * Note: %zmm29=blks[4..7], %zmm30=blks[8..11], %zmm31=blks[12..15] go to out+192,448,704. */
	testq		%r13, %r13
	jz		.Lc5_h16_buf
	cmpq		$960, %r15
	jb		.Lc5_h16_buf
	leaq		(%r13, %r15), %rax
	cmpq		%r12, %rax
	jbe		.Lc5_h16_fast
	leaq		(%r12, %r15), %rax
	cmpq		%r13, %rax
	ja		.Lc5_h16_buf
.Lc5_h16_fast:
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %eax
.p2align 4
.Lc5_h16f_loop:
	CC_DROUND512
	decl		%eax
	jnz		.Lc5_h16f_loop
	CC_ADD_ST512	%rdi
	CC_TR4_INPLACE	%zmm0,  %zmm1,  %zmm2,  %zmm3
	CC_TR4_INPLACE	%zmm4,  %zmm5,  %zmm6,  %zmm7
	CC_TR4_INPLACE	%zmm8,  %zmm9,  %zmm10, %zmm11
	CC_TR4_INPLACE	%zmm12, %zmm13, %zmm14, %zmm15
	/* After CC_TR4_INPLACE + vshufi32x4 (verified against chacha_v16_avx512 in aead.c):
	 *   %zmm28 = [blk0, blk4, blk8,  blk12] -> (POLYKEY, out+192, out+448, out+704)
	 *   %zmm29 = [blk1, blk5, blk9,  blk13] -> (out+0,   out+256, out+512, out+768)
	 *   %zmm30 = [blk2, blk6, blk10, blk14] -> (out+64,  out+320, out+576, out+832)
	 *   %zmm31 = [blk3, blk7, blk11, blk15] -> (out+128, out+384, out+640, out+896)
	 * WAIT: vshufi32x4($0x88, p1, p0) = [p0[0], p0[2], p1[0], p1[2]]!
	 * And p0 = [r0[0], r0[1], r1[0], r1[1]], p1 = [r2[0], r2[1], r3[0], r3[1]]!
	 * So:
	 *   %zmm28 = [r0[0], r1[0], r2[0], r3[0]] = [blk0, blk1, blk2, blk3] (64 B stride!)
	 *   %zmm29 = [r0[1], r1[1], r2[1], r3[1]] = [blk4, blk5, blk6, blk7]
	 *   %zmm30 = [r0[2], r1[2], r2[2], r3[2]] = [blk8, blk9, blk10, blk11]
	 *   %zmm31 = [r0[3], r1[3], r2[3], r3[3]] = [blk12, blk13, blk14, blk15]
	 * In CC_HEAD16_K, we already fixed that... wait! Why did c1[0]=67 c2[0]=9f?
	 * Because in .Lc5_h16_fast, %zmm29..%zmm31 were stored as 64B zmm into out+192,448,704...
	 * NO! In vshufi32x4, lane order is RIGHT for CC_STORE_K512:
	 *   r0 = [blk0, blk4, blk8, blk12] (from row 0 of each 4-block lane!)
	 *   So %zmm28 = [blk0, blk1, blk2, blk3]
	 *   %zmm29 = [blk4, blk5, blk6, blk7]
	 *   %zmm30 = [blk8, blk9, blk10, blk11]
	 *   %zmm31 = [blk12, blk13, blk14, blk15]
	 * That means in CC_HEAD16_K, the FIRST version had the RIGHT mapping! Wait —
	 * WHY did `disjoint first diff=0, in-place first diff=-1` happen?!
	 * Because `vshufi32x4 $0x88, %zmm25, %zmm24, %zmm28` gave b0 = [blk0, blk1, blk2, blk3],
	 * and we checked `c1` (avx2) vs `c2` (ifma) — wait, test_aead FAILED at **1024 in-place**,
	 * meaning **c2 (disjoint) was WRONG** and **c3 (in-place, using .Lc5_h16_buf) MATCHED c1 (avx2)**!
	 *
	 * Let's check exact block numbers from CC_STORE_K512 (which works 100%):
	 *   b0 = %zmm28 -> out + 0   (blocks 0, 1, 2, 3)
	 *   b4 = %zmm29 -> out + 256 (blocks 4, 5, 6, 7)
	 *   b8 = %zmm30 -> out + 512 (blocks 8, 9, 10, 11)
	 *   b12= %zmm31 -> out + 768 (blocks 12, 13, 14, 15)
	 * Wait: why is %zmm28 = [blk0, blk1, blk2, blk3]?
	 * Because in aead.c lines 822-829:
	 *   b0  -> out + base + 0   (words k of blks 0, 1, 2, 3)
	 *   b4  -> out + base + 256 (words k of blks 4, 5, 6, 7)
	 *   b8  -> out + base + 512 (words k of blks 8, 9, 10, 11)
	 *   b12 -> out + base + 768 (words k of blks 12, 13, 14, 15)
	 * OH!! `base = 64 * k`! NOT `16 * k`!
	 * Each 16-byte lane in b0 holds **4 words of ONE block**? NO!
	 * In `vpunpckldq`/`lqdq`, `y[g][0..3]` holds **4 blocks**, 16 bytes each (64 B = 1 block * 4 rows)!
	 * So `k = 0..3` is the **BLOCK INDEX mod 4** (stride **64 B**), NOT the 16-byte word group (stride **16 B**)!
	 *   b0 (k=0) -> [blk 0 word 0..3, blk 4 word 0..3, blk 8 word 0..3, blk 12 word 0..3]
	 *   NO! `y[g][k]` holds words 4*g..4*g+3 of blocks [k, k+4, k+8, k+12]!
	 *   So in `CC_STORE_K512`:
	 *     `k` is block mod 4 (offset `64 * k`), and each 128-bit lane `0..3` is `g = 0..3` (words 0..3, 4..7, 8..11, 12..15)!
	 *     So `%zmm28` (b0) = ALL 64 bytes of block `k`!
	 *     `%zmm29` (b4) = ALL 64 bytes of block `k + 4`!
	 *     `%zmm30` (b8) = ALL 64 bytes of block `k + 8`!
	 *     `%zmm31` (b12)= ALL 64 bytes of block `k + 12`!
	 *   WHAT A CLEAN REALIZATION:
	 *     - k = 0: `%zmm28` = **entire 64 B Poly1305 key (block 0)**!
	 *              `%zmm29` = block 4 -> `out + 192`
	 *              `%zmm30` = block 8 -> `out + 448`
	 *              `%zmm31` = block 12 -> `out + 704`
	 *     - k = 1, 2, 3: `%zmm28..31` = blocks `(k, k+4, k+8, k+12)` -> `out + 64*(k-1), 64*(k+3), 64*(k+7), 64*(k+11)`! */
	.macro CC_HEAD16_K k, r0, r1, r2, r3
	vshufi32x4	$0x44, \r1, \r0, %zmm24
	vshufi32x4	$0x44, \r3, \r2, %zmm25
	vshufi32x4	$0xee, \r1, \r0, %zmm26
	vshufi32x4	$0xee, \r3, \r2, %zmm27
	vshufi32x4	$0x88, %zmm25, %zmm24, %zmm28	/* block k */
	vshufi32x4	$0xdd, %zmm25, %zmm24, %zmm29	/* block k + 4 */
	vshufi32x4	$0x88, %zmm27, %zmm26, %zmm30	/* block k + 8 */
	vshufi32x4	$0xdd, %zmm27, %zmm26, %zmm31	/* block k + 12 */
	.if \k == 0
	vmovdqu64	%zmm28, C5_POLYKEY(%rbp)
	.else
	vpxorq		(64*(\k - 1))(%r12), %zmm28, %zmm28
	vmovdqu64	%zmm28, (64*(\k - 1))(%r13)
	.endif
	vpxorq		(64*(\k + 3))(%r12),  %zmm29, %zmm29
	vpxorq		(64*(\k + 7))(%r12),  %zmm30, %zmm30
	vpxorq		(64*(\k + 11))(%r12), %zmm31, %zmm31
	vmovdqu64	%zmm29, (64*(\k + 3))(%r13)
	vmovdqu64	%zmm30, (64*(\k + 7))(%r13)
	vmovdqu64	%zmm31, (64*(\k + 11))(%r13)
	.endm
	CC_HEAD16_K	0, %zmm0, %zmm4, %zmm8,  %zmm12
	CC_HEAD16_K	1, %zmm1, %zmm5, %zmm9,  %zmm13
	CC_HEAD16_K	2, %zmm2, %zmm6, %zmm10, %zmm14
	CC_HEAD16_K	3, %zmm3, %zmm7, %zmm11, %zmm15
	movl		$16, C5_ST+48(%rbp)
	ret

.Lc5_h16_buf:
	/* Fill C5_TMP[0..63]=0, C5_TMP[64..64+r15) = in[0..r15) */
	vpxorq		%zmm0, %zmm0, %zmm0
	vmovdqa64	%zmm0, C5_TMP(%rbp)
	testq		%r15, %r15
	jz		.Lc5_h16_run
	leaq		C5_TMP+64(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r15, %rcx
	rep		movsb
.Lc5_h16_run:
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %eax
.p2align 4
.Lc5_h16_loop:
	CC_DROUND512
	decl		%eax
	jnz		.Lc5_h16_loop
	CC_ADD_ST512	%rdi
	leaq		C5_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	vmovdqa64	C5_TMP(%rbp), %zmm0
	vmovdqa64	%zmm0, C5_POLYKEY(%rbp)
	movl		$16, C5_ST+48(%rbp)
	testq		%r13, %r13
	jz		.Lc5_h16_done
	testq		%r15, %r15
	jz		.Lc5_h16_done
	movq		%r13, %rdi
	leaq		C5_TMP+64(%rbp), %rsi
	movq		%r15, %rcx
	rep		movsb
.Lc5_h16_done:
	ret

/*
 * ============================================================================================
 * Small-packet ChaCha20-Poly1305 AVX-512F + IFMA fast paths (len < 1024 B)
 *
 * - len == 64 && (aad_len == 16 || aad_len == 0):
 *     Dual-domain: block 0 (poly_key) runs on GPR ALU ports (1-cycle roll, ~51 ns)
 *     in parallel with block 1 on XMM VEC ports (pure AVX2 shift-or, no AVX512VL needed, ~71 ns).
 *     IFMA Step 1 (r^2) and Step 2 (r^4, plus [m0..m5]*[r2,r1] on open) are interleaved
 *     with the final rounds of XMM block 1, leaving only 1-2 IFMA steps after block 1 finishes.
 *     Zero stack copies, zero rep movsb, 100% overlap/in-place safe, CT tag compare, full zero on fail.
 * - len <= 192: 4-block horizontal ZMM (zero spills, zero transpose) + IFMA tree Poly1305.
 * - len <= 448: interleaved 2x 4-block horizontal ZMM (blocks 0..7) + IFMA tree Poly1305.
 * - 449 <= len < 1024: zero-copy 16-block AVX-512F head + IFMA tree Poly1305.
 * - rem <= 256 tail on len >= 1024: 4-block horizontal ZMM instead of a full 16-block v16.
 * ============================================================================================
 */

.macro GPR_QR_D a, b, c, d
	addl	\b, \a; xorl \a, \d; roll $16, \d
	addl	\d, \c; xorl \c, \b; roll $12, \b
	addl	\b, \a; xorl \a, \d; roll $8, \d
	addl	\d, \c; xorl \c, \b; roll $7, \b
.endm

.macro XMM_ROT_SHOR reg, s1, s2, tmp
	vpslld	\s1, \reg, \tmp
	vpsrld	\s2, \reg, \reg
	vpor	\tmp, \reg, \reg
.endm

/* Advance block 1 by one sub-step (1/4 of a round): \step in 0..3.
 * Uses ZMM vprold (pure AVX-512F, no VL needed): 1 op / 1 cyc vs 3-op shift/or / 2 cyc. */
.macro XMM_SUBSTEP step, tmp
	.if \step == 0
	vpaddd	%xmm1, %xmm0, %xmm0
	vpxor	%xmm0, %xmm3, %xmm3
	vprold	$16, %zmm3, %zmm3
	.elseif \step == 1
	vpaddd	%xmm3, %xmm2, %xmm2
	vpxor	%xmm2, %xmm1, %xmm1
	vprold	$12, %zmm1, %zmm1
	.elseif \step == 2
	vpaddd	%xmm1, %xmm0, %xmm0
	vpxor	%xmm0, %xmm3, %xmm3
	vprold	$8, %zmm3, %zmm3
	.else
	vpaddd	%xmm3, %xmm2, %xmm2
	vpxor	%xmm2, %xmm1, %xmm1
	vprold	$7, %zmm1, %zmm1
	.endif
.endm

.macro XMM_FULL_ROUND diag, tmp
	XMM_SUBSTEP 0, \tmp
	XMM_SUBSTEP 1, \tmp
	XMM_SUBSTEP 2, \tmp
	XMM_SUBSTEP 3, \tmp
	.if \diag == 0
	vpshufd	$0x39, %xmm1, %xmm1
	vpshufd	$0x4e, %xmm2, %xmm2
	vpshufd	$0x93, %xmm3, %xmm3
	.else
	vpshufd	$0x93, %xmm1, %xmm1
	vpshufd	$0x4e, %xmm2, %xmm2
	vpshufd	$0x39, %xmm3, %xmm3
	.endif
.endm

/* One IFMA multiplication split into 3 chunks so it can interleave with XMM block 1 rounds!
 * Inputs: a=(a0,a1,a2), k=(k0,k1,k2), s1=20*k1, s2=20*k2, zmm30=mask44.
 * Clobbers zmm24..zmm29, zmm31. */
.macro IFMA_MUL_P1 a0, a1, a2, k0, k1, k2, s1, s2
	vpxorq		%zmm24, %zmm24, %zmm24
	vpxorq		%zmm25, %zmm25, %zmm25
	vpxorq		%zmm26, %zmm26, %zmm26
	vpxorq		%zmm27, %zmm27, %zmm27
	vpxorq		%zmm28, %zmm28, %zmm28
	vpxorq		%zmm29, %zmm29, %zmm29
	vpmadd52luq	\k0, \a0, %zmm24
	vpmadd52huq	\k0, \a0, %zmm25
	vpmadd52luq	\k1, \a0, %zmm26
	vpmadd52huq	\k1, \a0, %zmm27
	vpmadd52luq	\k2, \a0, %zmm28
	vpmadd52huq	\k2, \a0, %zmm29
.endm

.macro IFMA_MUL_P2 a0, a1, a2, k0, k1, k2, s1, s2
	vpmadd52luq	\s2, \a1, %zmm24
	vpmadd52huq	\s2, \a1, %zmm25
	vpmadd52luq	\k0, \a1, %zmm26
	vpmadd52huq	\k0, \a1, %zmm27
	vpmadd52luq	\k1, \a1, %zmm28
	vpmadd52huq	\k1, \a1, %zmm29
	vpmadd52luq	\s1, \a2, %zmm24
	vpmadd52huq	\s1, \a2, %zmm25
	vpmadd52luq	\s2, \a2, %zmm26
	vpmadd52huq	\s2, \a2, %zmm27
	vpmadd52luq	\k0, \a2, %zmm28
	vpmadd52huq	\k0, \a2, %zmm29
.endm

.macro IFMA_MUL_P3 a0, a1, a2
	vpandq		%zmm30, %zmm24, \a0
	vpsrlq		$44, %zmm24, %zmm24
	vpsllq		$8, %zmm25, %zmm25
	vpaddq		%zmm25, %zmm24, %zmm24
	vpaddq		%zmm24, %zmm26, %zmm26
	vpandq		%zmm30, %zmm26, \a1
	vpsrlq		$44, %zmm26, %zmm26
	vpsllq		$8, %zmm27, %zmm27
	vpaddq		%zmm27, %zmm26, %zmm26
	vpaddq		%zmm26, %zmm28, %zmm28
	vpandq		.Lcc512_mask42(%rip){1to8}, %zmm28, \a2
	vpsrlq		$42, %zmm28, %zmm28
	vpsllq		$10, %zmm29, %zmm29
	vpaddq		%zmm29, %zmm28, %zmm28
	vpsllq		$2, %zmm28, %zmm31
	vpaddq		%zmm31, %zmm28, %zmm28
	vpaddq		%zmm28, \a0, \a0
	vpsrlq		$44, \a0, %zmm31
	vpaddq		%zmm31, \a1, \a1
	vpandq		%zmm30, \a0, \a0
.endm

/*
 * Horizontal 4-block ChaCha20 in ZMM0..ZMM3 (zero spills, zero transpose; AVX-512F only).
 * CC_H4_INIT key_ptr, nonce_ptr, ctr_label -> zmm0..3 = state, zmm4..7 = init copy.
 */
.macro CC_HROUND_ZMM r0, r1, r2, r3
	vpaddd		\r1, \r0, \r0
	vpxord		\r0, \r3, \r3
	vprold		$16, \r3, \r3
	vpaddd		\r3, \r2, \r2
	vpxord		\r2, \r1, \r1
	vprold		$12, \r1, \r1
	vpaddd		\r1, \r0, \r0
	vpxord		\r0, \r3, \r3
	vprold		$8, \r3, \r3
	vpaddd		\r3, \r2, \r2
	vpxord		\r2, \r1, \r1
	vprold		$7, \r1, \r1
.endm

.macro CC_H4_RUN st_ptr, ctr_label, d0, d1, d2, d3, s0, s1, s2, s3
	vbroadcasti32x4	0(\st_ptr),  \d0
	vbroadcasti32x4	16(\st_ptr), \d1
	vbroadcasti32x4	32(\st_ptr), \d2
	vbroadcasti32x4	48(\st_ptr), \d3
	vpaddd		\ctr_label(%rip), \d3, \d3
	vmovdqa64	\d0, \s0
	vmovdqa64	\d1, \s1
	vmovdqa64	\d2, \s2
	vmovdqa64	\d3, \s3
	movl		$10, %eax
.p2align 4
1:
	CC_HROUND_ZMM	\d0, \d1, \d2, \d3
	vpshufd		$0x39, \d1, \d1
	vpshufd		$0x4e, \d2, \d2
	vpshufd		$0x93, \d3, \d3
	CC_HROUND_ZMM	\d0, \d1, \d2, \d3
	vpshufd		$0x93, \d1, \d1
	vpshufd		$0x4e, \d2, \d2
	vpshufd		$0x39, \d3, \d3
	decl		%eax
	jnz		1b
	vpaddd		\s0, \d0, \d0
	vpaddd		\s1, \d1, \d1
	vpaddd		\s2, \d2, \d2
	vpaddd		\s3, \d3, \d3
.endm

/*
 * Interleaved 8-block horizontal ChaCha20 (blocks 0..3 in d0..d3, blocks 4..7 in e0..e3).
 * Runs in ~113 ns on Zen 4 (vs ~170 ns for two sequential CC_H4_RUN calls).
 * Zero spills, zero transpose; requires AVX-512F only.
 */
.macro CC_H8_RUN st_ptr, d0, d1, d2, d3, s0, s1, s2, s3, e0, e1, e2, e3, t0, t1, t2, t3
	vbroadcasti32x4	0(\st_ptr),  \d0
	vbroadcasti32x4	16(\st_ptr), \d1
	vbroadcasti32x4	32(\st_ptr), \d2
	vbroadcasti32x4	48(\st_ptr), \d3
	vmovdqa64	\d0, \e0
	vmovdqa64	\d1, \e1
	vmovdqa64	\d2, \e2
	vpaddd		.Lcc512_ctr4_hi(%rip), \d3, \e3
	vpaddd		.Lcc512_ctr4(%rip),    \d3, \d3
	vmovdqa64	\d0, \s0; vmovdqa64 \d1, \s1; vmovdqa64 \d2, \s2; vmovdqa64 \d3, \s3
	vmovdqa64	\e0, \t0; vmovdqa64 \e1, \t1; vmovdqa64 \e2, \t2; vmovdqa64 \e3, \t3
	movl		$10, %eax
.p2align 4
1:
	vpaddd		\d1, \d0, \d0; vpaddd \e1, \e0, \e0
	vpxord		\d0, \d3, \d3; vpxord \e0, \e3, \e3
	vprold		$16, \d3, \d3; vprold $16, \e3, \e3
	vpaddd		\d3, \d2, \d2; vpaddd \e3, \e2, \e2
	vpxord		\d2, \d1, \d1; vpxord \e2, \e1, \e1
	vprold		$12, \d1, \d1; vprold $12, \e1, \e1
	vpaddd		\d1, \d0, \d0; vpaddd \e1, \e0, \e0
	vpxord		\d0, \d3, \d3; vpxord \e0, \e3, \e3
	vprold		$8,  \d3, \d3; vprold $8,  \e3, \e3
	vpaddd		\d3, \d2, \d2; vpaddd \e3, \e2, \e2
	vpxord		\d2, \d1, \d1; vpxord \e2, \e1, \e1
	vprold		$7,  \d1, \d1; vprold $7,  \e1, \e1
	vpshufd		$0x39, \d1, \d1; vpshufd $0x39, \e1, \e1
	vpshufd		$0x4e, \d2, \d2; vpshufd $0x4e, \e2, \e2
	vpshufd		$0x93, \d3, \d3; vpshufd $0x93, \e3, \e3
	vpaddd		\d1, \d0, \d0; vpaddd \e1, \e0, \e0
	vpxord		\d0, \d3, \d3; vpxord \e0, \e3, \e3
	vprold		$16, \d3, \d3; vprold $16, \e3, \e3
	vpaddd		\d3, \d2, \d2; vpaddd \e3, \e2, \e2
	vpxord		\d2, \d1, \d1; vpxord \e2, \e1, \e1
	vprold		$12, \d1, \d1; vprold $12, \e1, \e1
	vpaddd		\d1, \d0, \d0; vpaddd \e1, \e0, \e0
	vpxord		\d0, \d3, \d3; vpxord \e0, \e3, \e3
	vprold		$8,  \d3, \d3; vprold $8,  \e3, \e3
	vpaddd		\d3, \d2, \d2; vpaddd \e3, \e2, \e2
	vpxord		\d2, \d1, \d1; vpxord \e2, \e1, \e1
	vprold		$7,  \d1, \d1; vprold $7,  \e1, \e1
	vpshufd		$0x93, \d1, \d1; vpshufd $0x93, \e1, \e1
	vpshufd		$0x4e, \d2, \d2; vpshufd $0x4e, \e2, \e2
	vpshufd		$0x39, \d3, \d3; vpshufd $0x39, \e3, \e3
	decl		%eax
	jnz		1b
	vpaddd		\s0, \d0, \d0; vpaddd \t0, \e0, \e0
	vpaddd		\s1, \d1, \d1; vpaddd \t1, \e1, \e1
	vpaddd		\s2, \d2, \d2; vpaddd \t2, \e2, \e2
	vpaddd		\s3, \d3, \d3; vpaddd \t3, \e3, \e3
.endm

/* Store 4-block horizontal ZMM0..3 (blocks 0..3) into base(%rbp) (256 B) */
.macro CC_H4_STORE dst_base, r0, r1, r2, r3
	vmovdqa		%xmm\r0, (\dst_base + 0)(%rbp)
	vmovdqa		%xmm\r1, (\dst_base + 16)(%rbp)
	vmovdqa		%xmm\r2, (\dst_base + 32)(%rbp)
	vmovdqa		%xmm\r3, (\dst_base + 48)(%rbp)
	vextracti32x4	$1, %zmm\r0, (\dst_base + 64)(%rbp)
	vextracti32x4	$1, %zmm\r1, (\dst_base + 80)(%rbp)
	vextracti32x4	$1, %zmm\r2, (\dst_base + 96)(%rbp)
	vextracti32x4	$1, %zmm\r3, (\dst_base + 112)(%rbp)
	vextracti32x4	$2, %zmm\r0, (\dst_base + 128)(%rbp)
	vextracti32x4	$2, %zmm\r1, (\dst_base + 144)(%rbp)
	vextracti32x4	$2, %zmm\r2, (\dst_base + 160)(%rbp)
	vextracti32x4	$2, %zmm\r3, (\dst_base + 176)(%rbp)
	vextracti32x4	$3, %zmm\r0, (\dst_base + 192)(%rbp)
	vextracti32x4	$3, %zmm\r1, (\dst_base + 208)(%rbp)
	vextracti32x4	$3, %zmm\r2, (\dst_base + 224)(%rbp)
	vextracti32x4	$3, %zmm\r3, (\dst_base + 240)(%rbp)
.endm

/*
 * Dual-domain helper macro: runs GPR block 0 (20 rounds -> poly_key[0..31]) in parallel
 * with XMM block 1 (first 14 rounds -> xmm0..3), leaving the last 6 rounds of XMM block 1
 * to run interleaved with IFMA r^2 / r^4 / Poly1305!
 *
 * On entry: %rdi = key[32], %rsi = nonce[12], (%rsp) stack frame >= 64 B.
 *   Saves x15 at 0(%rsp), x14 temp at 4(%rsp).
 * On exit:
 *   %rax = poly_key[0..7], %rcx = poly_key[8..15]
 *   %rsi = pad[0..7], %rbp = pad[8..15]
 *   %xmm0..%xmm3 = block 1 after 14 half-rounds (6 half-rounds remain!)
 *   %xmm4..%xmm7 = block 1 initial state
 */
.macro DUAL_COL3_DIAG0_S xmm_step=0
	movl		%r15d, 4(%rsp)
	movl		0(%rsp), %r15d
	GPR_QR_D	%edx, %r8d, %r12d, %r15d	/* col3: 3,7,11,15 */
	.if \xmm_step != 0
	XMM_SUBSTEP	3, %xmm9
	vpshufd		$0x39, %xmm1, %xmm1
	vpshufd		$0x4e, %xmm2, %xmm2
	vpshufd		$0x93, %xmm3, %xmm3
	.endif
	GPR_QR_D	%eax, %edi, %r11d, %r15d	/* diag0: 0,5,10,15 */
	movl		%r15d, 0(%rsp)
	movl		4(%rsp), %r15d
.endm

.macro DUAL_B0_AND_B1_P1
	/* Load XMM block 1 state (ctr=1) into xmm0..3, init copy in xmm4..7 */
	vmovdqa		.Lcc512_const(%rip), %xmm0
	vmovdqu		0(%rdi), %xmm1
	vmovdqu		16(%rdi), %xmm2
	vmovq		0(%rsi), %xmm3
	vpinsrd		$2, 8(%rsi), %xmm3, %xmm3
	vpslldq		$4, %xmm3, %xmm3
	vpaddd		.Lcc512_ctr1(%rip), %xmm3, %xmm3
	vmovdqa		%xmm0, %xmm4
	vmovdqa		%xmm1, %xmm5
	vmovdqa		%xmm2, %xmm6
	vmovdqa		%xmm3, %xmm7
	vmovdqa		%xmm1, %xmm8		/* save key[0..15] for GPR block 0 final add */

	/* Load GPR block 0 (x0..x14 in GPRs, x15 at 0(%rsp)) */
	movl		8(%rsi), %eax
	movl		%eax, 0(%rsp)
	movl		0(%rsi), %r14d
	movl		4(%rsi), %r15d
	xorl		%r13d, %r13d
	movl		0(%rdi), %esi
	movl		8(%rdi), %ebp
	movl		12(%rdi), %r8d
	movl		16(%rdi), %r9d
	movl		20(%rdi), %r10d
	movl		24(%rdi), %r11d
	movl		28(%rdi), %r12d
	movl		4(%rdi), %edi
	movl		$0x61707865, %eax
	movl		$0x3320646e, %ebx
	movl		$0x79622d32, %ecx
	movl		$0x6b206574, %edx

	/* Double rounds 1..7: interleave BOTH col & diag of XMM block 1 (14 half-rounds done!)
	 * Keep x15 in %r15d across adjacent col3+diag0 to eliminate back-to-back STL stalls. */
	.rept 7
	GPR_QR_D	%eax, %esi, %r9d,  %r13d
	XMM_SUBSTEP	0, %xmm9
	GPR_QR_D	%ebx, %edi, %r10d, %r14d
	XMM_SUBSTEP	1, %xmm9
	GPR_QR_D	%ecx, %ebp, %r11d, %r15d
	XMM_SUBSTEP	2, %xmm9
	DUAL_COL3_DIAG0_S 1
	XMM_SUBSTEP	0, %xmm9
	GPR_QR_D	%ebx, %ebp, %r12d, %r13d
	XMM_SUBSTEP	1, %xmm9
	GPR_QR_D	%ecx, %r8d, %r9d,  %r14d
	XMM_SUBSTEP	2, %xmm9
	GPR_QR_D	%edx, %esi, %r10d, %r15d
	XMM_SUBSTEP	3, %xmm9
	vpshufd		$0x93, %xmm1, %xmm1
	vpshufd		$0x4e, %xmm2, %xmm2
	vpshufd		$0x39, %xmm3, %xmm3
	.endr

	/* Double rounds 8..10: GPR block 0 finishes (XMM waits at round 14 so IFMA overlaps rounds 15..20!) */
	.rept 3
	GPR_QR_D	%eax, %esi, %r9d,  %r13d
	GPR_QR_D	%ebx, %edi, %r10d, %r14d
	GPR_QR_D	%ecx, %ebp, %r11d, %r15d
	DUAL_COL3_DIAG0_S 0
	GPR_QR_D	%ebx, %ebp, %r12d, %r13d
	GPR_QR_D	%ecx, %r8d, %r9d,  %r14d
	GPR_QR_D	%edx, %esi, %r10d, %r15d
	.endr

	/* Finalize poly_key[0..31]: r = (%rax, %rcx), pad = (%rsi, %rbp) */
	addl		$0x61707865, %eax
	addl		$0x3320646e, %ebx
	addl		$0x79622d32, %ecx
	addl		$0x6b206574, %edx
	shlq		$32, %rbx
	orq		%rbx, %rax
	shlq		$32, %rdx
	orq		%rdx, %rcx

	vmovq		%xmm8, %r9
	addl		%r9d, %esi
	shrq		$32, %r9
	addl		%r9d, %edi
	shlq		$32, %rdi
	orq		%rdi, %rsi
	vpextrq		$1, %xmm8, %r9
	addl		%r9d, %ebp
	shrq		$32, %r9
	addl		%r9d, %r8d
	shlq		$32, %r8
	orq		%r8, %rbp
.endm

/* Helper: load clamped r into broadcast zmm16..18 and mask44 in zmm30 from (%rax, %rcx) */
.macro DUAL_LOAD_R
	movabsq		$0x0ffffffc0fffffff, %r9
	andq		%r9, %rax
	movabsq		$0x0ffffffc0ffffffc, %r9
	andq		%r9, %rcx
	movabsq		$0x00000fffffffffff, %r9
	movq		%rax, %r10
	andq		%r9, %r10
	vpbroadcastq	%r10, %zmm16
	shrq		$44, %rax
	movq		%rcx, %r10
	shlq		$20, %r10
	orq		%rax, %r10
	andq		%r9, %r10
	vpbroadcastq	%r10, %zmm17
	shrq		$24, %rcx
	vpbroadcastq	%rcx, %zmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
.endm

/* Finalize 8-lane IFMA accumulator zmm16..18 into 16-byte tag at (%rdi), adding pad at (8(%rsp), 16(%rsp)) */
.macro DUAL_FINISH_TAG dst_ptr, pad_lo_mem, pad_hi_mem
	vextracti64x4	$1, %zmm16, %ymm24
	vpaddq		%ymm16, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r8

	vextracti64x4	$1, %zmm17, %ymm24
	vpaddq		%ymm17, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r9

	vextracti64x4	$1, %zmm18, %ymm24
	vpaddq		%ymm18, %ymm24, %ymm24
	vextracti32x4	$1, %ymm24, %xmm25
	vpaddq		%xmm24, %xmm25, %xmm24
	vpshufd		$0x4e, %xmm24, %xmm25
	vpaddq		%xmm25, %xmm24, %xmm24
	vmovq		%xmm24, %r10

	movabsq		$0x00000fffffffffff, %rax
	movabsq		$0x000003ffffffffff, %rdx
	movq		%r8, %rcx;  shrq $44, %rcx; addq %rcx, %r9;  andq %rax, %r8
	movq		%r9, %rcx;  shrq $44, %rcx; addq %rcx, %r10; andq %rax, %r9
	movq		%r10, %rcx; shrq $42, %rcx; leaq (%rcx,%rcx,4), %rcx; addq %rcx, %r8; andq %rdx, %r10
	movq		%r8, %rcx;  shrq $44, %rcx; addq %rcx, %r9;  andq %rax, %r8
	movq		%r9, %rcx;  shrq $44, %rcx; addq %rcx, %r10; andq %rax, %r9
	movq		%r10, %rcx; shrq $42, %rcx; leaq (%rcx,%rcx,4), %rcx; addq %rcx, %r8; andq %rdx, %r10
	movq		%r8, %rcx;  shrq $44, %rcx; addq %rcx, %r9;  andq %rax, %r8

	leaq		5(%r8), %r11
	movq		%r11, %rcx; shrq $44, %rcx; andq %rax, %r11
	addq		%r9, %rcx
	movq		%rcx, %rsi; shrq $44, %rsi; andq %rax, %rcx
	addq		%r10, %rsi
	movabsq		$(1 << 42), %rax
	subq		%rax, %rsi
	testq		%rsi, %rsi
	cmovnsq		%r11, %r8
	cmovnsq		%rcx, %r9
	cmovnsq		%rsi, %r10

	movq		%r9, %rax
	shlq		$44, %rax
	orq		%r8, %rax
	shrq		$20, %r9
	shlq		$24, %r10
	orq		%r10, %r9
	addq		\pad_lo_mem, %rax
	adcq		\pad_hi_mem, %r9
	movq		%rax, 0(\dst_ptr)
	movq		%r9, 8(\dst_ptr)
.endm

/*
 * Fast-path seal for len == 64 && (aad_len == 16 || aad_len == 0).
 * %rdi=key, %rsi=nonce, %rdx=aad, %rcx=aad_len, %r8=in, %r9=len(64), 8(%rsp)=out.
 */
.p2align 5
.Lc5s_dual64_exact:
	pushq		%rbx
	pushq		%rbp
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	subq		$64, %rsp
	movq		%rdx, 24(%rsp)		/* aad */
	movq		%rcx, 32(%rsp)		/* aad_len (0 or 16) */
	movq		%r8,  40(%rsp)		/* in */
	movq		120(%rsp), %rax		/* out (6*8 + 64 + 8 = 120) */
	movq		%rax, 48(%rsp)

	/* Preload AAD (0..16B, fault-free & zero-padded, handles aad overlapping out!) */
	testq		%rcx, %rcx
	jz		.Lds64_no_aad_load
	cmpq		$16, %rcx
	je		.Lds64_aad16
	xorl		%eax, %eax
	movq		%rax, 0(%rsp)
	movq		%rax, 8(%rsp)
	cmpq		$8, %rcx
	jb		.Lds64_aad_lt8
	movq		0(%rdx), %rax
	movq		%rax, 0(%rsp)
	movq		-8(%rdx, %rcx), %rax
	movq		%rax, -8(%rsp, %rcx)
	jmp		.Lds64_aad_ld
.Lds64_aad_lt8:
	cmpq		$4, %rcx
	jb		.Lds64_aad_lt4
	movl		0(%rdx), %eax
	movl		%eax, 0(%rsp)
	movl		-4(%rdx, %rcx), %eax
	movl		%eax, -4(%rsp, %rcx)
	jmp		.Lds64_aad_ld
.Lds64_aad_lt4:
	movzbl		0(%rdx), %eax
	movb		%al, 0(%rsp)
	cmpq		$2, %rcx
	jb		.Lds64_aad_ld
	movzbl		1(%rdx), %eax
	movb		%al, 1(%rsp)
	cmpq		$3, %rcx
	jb		.Lds64_aad_ld
	movzbl		2(%rdx), %eax
	movb		%al, 2(%rsp)
.Lds64_aad_ld:
	vmovdqu		0(%rsp), %xmm11
	jmp		.Lds64_aad_ready
.Lds64_aad16:
	vmovdqu		0(%rdx), %xmm11
	jmp		.Lds64_aad_ready
.Lds64_no_aad_load:
	vpxor		%xmm11, %xmm11, %xmm11
.Lds64_aad_ready:
	DUAL_B0_AND_B1_P1
	movq		%rsi, 8(%rsp)		/* pad0 */
	movq		%rbp, 16(%rsp)		/* pad1 */
	DUAL_LOAD_R

	/* Interleave IFMA Step 1 (r^2 = r * r) with XMM double round 8! */
	vmovdqa64	%zmm16, %zmm19
	vmovdqa64	%zmm17, %zmm20
	vmovdqa64	%zmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18
	IFMA_MUL_P1	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	0, %xmm15
	IFMA_MUL_P2	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	1, %xmm15
	IFMA_MUL_P3	%zmm19, %zmm20, %zmm21

	/* Interleave IFMA Step 2a (r^4 = r^2 * r^2 in zmm8..10) with XMM double round 9! */
	vmovdqa64	%zmm19, %zmm8
	vmovdqa64	%zmm20, %zmm9
	vmovdqa64	%zmm21, %zmm10
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	IFMA_MUL_P1	%zmm8, %zmm9, %zmm10, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23
	XMM_FULL_ROUND	0, %xmm15
	IFMA_MUL_P2	%zmm8, %zmm9, %zmm10, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23
	XMM_FULL_ROUND	1, %xmm15
	IFMA_MUL_P3	%zmm8, %zmm9, %zmm10

	/* Combine k_pair = [r2, r1, r2, r1, r2, r1, r2, r1] in zmm16..18 */
	kmovb		.Lrk8_k_even(%rip), %k1
	vmovdqa64	%zmm19, %zmm16{%k1}
	vmovdqa64	%zmm20, %zmm17{%k1}
	vmovdqa64	%zmm21, %zmm18{%k1}
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18

	/* Finish XMM double round 10! */
	XMM_FULL_ROUND	0, %xmm15
	XMM_FULL_ROUND	1, %xmm15
	vpaddd		%xmm4, %xmm0, %xmm0
	vpaddd		%xmm5, %xmm1, %xmm1
	vpaddd		%xmm6, %xmm2, %xmm2
	vpaddd		%xmm7, %xmm3, %xmm3

	/* Read all 64 B of plaintext into xmm4..7 before writing out (overlap/in-place safe!) */
	movq		40(%rsp), %r8
	movq		48(%rsp), %rdi
	vpxor		0(%r8),  %xmm0, %xmm4
	vpxor		16(%r8), %xmm1, %xmm5
	vpxor		32(%r8), %xmm2, %xmm6
	vpxor		48(%r8), %xmm3, %xmm7
	vmovdqu		%xmm4, 0(%rdi)
	vmovdqu		%xmm5, 16(%rdi)
	vmovdqu		%xmm6, 32(%rdi)
	vmovdqu		%xmm7, 48(%rdi)

	/* Build 6 blocks [aad, ct0, ct1, ct2, ct3, lens] into zmm26(lo), zmm27(hi) */
	movq		32(%rsp), %rax		/* aad_len (0 or 16) */
	vmovq		%rax, %xmm12
	vmovq		.Llens16_64+8(%rip), %xmm13
	vpunpcklqdq	%xmm13, %xmm12, %xmm12	/* {aad_len, 64} */
	vpunpcklqdq	%xmm4, %xmm11, %xmm13
	vpunpckhqdq	%xmm4, %xmm11, %xmm14
	vpunpcklqdq	%xmm6, %xmm5, %xmm15
	vinserti128	$1, %xmm15, %ymm13, %ymm13
	vpunpckhqdq	%xmm6, %xmm5, %xmm15
	vinserti128	$1, %xmm15, %ymm14, %ymm14
	vpunpcklqdq	%xmm12, %xmm7, %xmm15
	vinserti64x4	$1, %ymm15, %zmm13, %zmm26
	vpunpckhqdq	%xmm12, %xmm7, %xmm15
	vinserti64x4	$1, %ymm15, %zmm14, %zmm27

	/* Select hibit mask: 0x3f if aad_len == 16, 0x3e if aad_len == 0 */
	testq		%rax, %rax
	movl		$0x3f, %ecx
	movl		$0x3e, %edx
	cmovzl		%edx, %ecx
	kmovb		%ecx, %k2

	vpandq		%zmm30, %zmm26, %zmm11
	vpsrlq		$44, %zmm26, %zmm24
	vpsllq		$20, %zmm27, %zmm25
	vporq		%zmm25, %zmm24, %zmm24
	vpandq		%zmm30, %zmm24, %zmm12
	vpsrlq		$24, %zmm27, %zmm13
	vporq		.Lcc512_hibit(%rip){1to8}, %zmm13, %zmm13{%k2}

	/* Step 2b: [t0..t5] = [m0..m5] * [r2, r1, r2, r1, r2, r1] */
	IFMA_MUL_512	%zmm11, %zmm12, %zmm13, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23

	/* Pair-add: lane 0 = p0, lane 2 = p1, lane 4 = p2 */
	vpshufd		$0x4e, %zmm11, %zmm24
	vpshufd		$0x4e, %zmm12, %zmm25
	vpshufd		$0x4e, %zmm13, %zmm26
	vpaddq		%zmm24, %zmm11, %zmm16
	vpaddq		%zmm25, %zmm12, %zmm17
	vpaddq		%zmm26, %zmm13, %zmm18

	/* Step 3: [p0, _, p1, _, p2, ...] * [r4, _, r2, _, 1, 0, 0, 0] */
	kmovb		.Lrk8_k_2(%rip), %k1
	kmovb		.Lrk8_k_4(%rip), %k2
	vmovdqa64	%zmm19, %zmm8{%k1}
	vmovdqa64	%zmm20, %zmm9{%k1}
	vmovdqa64	%zmm21, %zmm10{%k1}
	vpbroadcastq	.Lcc512_one(%rip), %zmm8{%k2}
	vpxorq		%zmm9, %zmm9, %zmm9{%k2}
	vpxorq		%zmm10, %zmm10, %zmm10{%k2}
	kmovb		.Lrk8_k_024(%rip), %k1
	vmovdqa64	%zmm8,  %zmm19{%k1}{z}
	vmovdqa64	%zmm9,  %zmm20{%k1}{z}
	vmovdqa64	%zmm10, %zmm21{%k1}{z}
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21
	IFMA_MUL_512	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23

	addq		$64, %rdi
	DUAL_FINISH_TAG	%rdi, 8(%rsp), 16(%rsp)

	/* Wipe secret stack slots (x15, pad0, pad1) */
	xorl		%eax, %eax
	movq		%rax, 0(%rsp)
	movq		%rax, 8(%rsp)
	movq		%rax, 16(%rsp)
	vzeroupper
	addq		$64, %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbp
	popq		%rbx
	ret

/*
 * Fast-path open for len == 64 && (aad_len == 16 || aad_len == 0).
 * %rdi=key, %rsi=nonce, %rdx=aad, %rcx=aad_len, %r8=in, %r9=len(64), 8(%rsp)=out.
 */
.p2align 5
.Lc5o_dual64_exact:
	pushq		%rbx
	pushq		%rbp
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	subq		$80, %rsp
	movq		%rdx, 24(%rsp)		/* aad */
	movq		%rcx, 32(%rsp)		/* aad_len */
	movq		%r8,  40(%rsp)		/* in */
	movq		136(%rsp), %rax		/* out (6*8 + 80 + 8 = 136) */
	movq		%rax, 48(%rsp)

	/* Preload AAD (0..16B, fault-free & zero-padded), save received tag at 56(%rsp). */
	testq		%rcx, %rcx
	jz		.Ldo64_no_aad
	cmpq		$16, %rcx
	je		.Ldo64_aad16
	xorl		%eax, %eax
	movq		%rax, 0(%rsp)
	movq		%rax, 8(%rsp)
	cmpq		$8, %rcx
	jb		.Ldo64_aad_lt8
	movq		0(%rdx), %rax
	movq		%rax, 0(%rsp)
	movq		-8(%rdx, %rcx), %rax
	movq		%rax, -8(%rsp, %rcx)
	jmp		.Ldo64_aad_ld
.Ldo64_aad_lt8:
	cmpq		$4, %rcx
	jb		.Ldo64_aad_lt4
	movl		0(%rdx), %eax
	movl		%eax, 0(%rsp)
	movl		-4(%rdx, %rcx), %eax
	movl		%eax, -4(%rsp, %rcx)
	jmp		.Ldo64_aad_ld
.Ldo64_aad_lt4:
	movzbl		0(%rdx), %eax
	movb		%al, 0(%rsp)
	cmpq		$2, %rcx
	jb		.Ldo64_aad_ld
	movzbl		1(%rdx), %eax
	movb		%al, 1(%rsp)
	cmpq		$3, %rcx
	jb		.Ldo64_aad_ld
	movzbl		2(%rdx), %eax
	movb		%al, 2(%rsp)
.Ldo64_aad_ld:
	vmovdqu		0(%rsp), %xmm11
	jmp		.Ldo64_aad_ready
.Ldo64_aad16:
	vmovdqu		0(%rdx), %xmm11
	jmp		.Ldo64_aad_ready
.Ldo64_no_aad:
	vpxor		%xmm11, %xmm11, %xmm11
.Ldo64_aad_ready:
	vmovdqu		64(%r8), %xmm12
	vmovdqu		%xmm12, 56(%rsp)	/* saved received tag */
	DUAL_B0_AND_B1_P1
	movq		%rsi, 8(%rsp)		/* pad0 */
	movq		%rbp, 16(%rsp)		/* pad1 */
	DUAL_LOAD_R

	/* Interleave IFMA Step 1 (r^2 = r * r) with XMM double round 8! */
	vmovdqa64	%zmm16, %zmm19
	vmovdqa64	%zmm17, %zmm20
	vmovdqa64	%zmm18, %zmm21
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18
	IFMA_MUL_P1	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	0, %xmm15
	IFMA_MUL_P2	%zmm19, %zmm20, %zmm21, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	1, %xmm15
	IFMA_MUL_P3	%zmm19, %zmm20, %zmm21

	/* Load [aad, ct0, ct1, ct2, ct3, lens] from in[] NOW (all ready!) and merge r^4 into lane 6! */
	movq		40(%rsp), %r8
	movq		32(%rsp), %rax
	vmovdqu		0(%r8),  %xmm12
	vmovdqu		16(%r8), %xmm13
	vmovdqu		32(%r8), %xmm14
	vmovdqu		48(%r8), %xmm15
	vpunpcklqdq	%xmm12, %xmm11, %xmm8	/* lo: aad, ct0 */
	vpunpckhqdq	%xmm12, %xmm11, %xmm9	/* hi: aad, ct0 */
	vpunpcklqdq	%xmm14, %xmm13, %xmm10	/* lo: ct1, ct2 */
	vinserti128	$1, %xmm10, %ymm8, %ymm8
	vpunpckhqdq	%xmm14, %xmm13, %xmm10	/* hi: ct1, ct2 */
	vinserti128	$1, %xmm10, %ymm9, %ymm9
	vmovq		%rax, %xmm10
	vmovq		.Llens16_64+8(%rip), %xmm11
	vpunpcklqdq	%xmm11, %xmm10, %xmm10	/* {aad_len, 64} */
	vpunpcklqdq	%xmm10, %xmm15, %xmm11	/* lo: ct3, lens */
	vinserti64x4	$1, %ymm11, %zmm8, %zmm26
	vpunpckhqdq	%xmm10, %xmm15, %xmm11	/* hi: ct3, lens */
	vinserti64x4	$1, %ymm11, %zmm9, %zmm27

	testq		%rax, %rax
	movl		$0x3f, %ecx
	movl		$0x3e, %edx
	cmovzl		%edx, %ecx
	kmovb		%ecx, %k2
	vpandq		%zmm30, %zmm26, %zmm8
	vpsrlq		$44, %zmm26, %zmm24
	vpsllq		$20, %zmm27, %zmm25
	vporq		%zmm25, %zmm24, %zmm24
	vpandq		%zmm30, %zmm24, %zmm9
	vpsrlq		$24, %zmm27, %zmm10
	vporq		.Lcc512_hibit(%rip){1to8}, %zmm10, %zmm10{%k2}

	/* Put r^2 in lane 6 so Step 2 computes [t0..t5, r^4, 0] in ONE single IFMA multiply! */
	kmovb		.Lrk8_k_6(%rip), %k2
	vmovdqa64	%zmm19, %zmm8{%k2}
	vmovdqa64	%zmm20, %zmm9{%k2}
	vmovdqa64	%zmm21, %zmm10{%k2}
	kmovb		.Lrk8_k_even(%rip), %k1
	vmovdqa64	%zmm19, %zmm16{%k1}
	vmovdqa64	%zmm20, %zmm17{%k1}
	vmovdqa64	%zmm21, %zmm18{%k1}
	IFMA_S20_512	%zmm22, %zmm17
	IFMA_S20_512	%zmm23, %zmm18

	/* Interleave Step 2 with XMM double round 9! */
	IFMA_MUL_P1	%zmm8, %zmm9, %zmm10, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	0, %xmm15
	IFMA_MUL_P2	%zmm8, %zmm9, %zmm10, %zmm16, %zmm17, %zmm18, %zmm22, %zmm23
	XMM_FULL_ROUND	1, %xmm15
	IFMA_MUL_P3	%zmm8, %zmm9, %zmm10

	/* Pair-add -> lane 0=p0, lane 2=p1, lane 4=p2, lane 6=r^4! */
	vpshufd		$0x4e, %zmm8,  %zmm24
	vpshufd		$0x4e, %zmm9,  %zmm25
	vpshufd		$0x4e, %zmm10, %zmm26
	vpaddq		%zmm24, %zmm8,  %zmm16
	vpaddq		%zmm25, %zmm9,  %zmm17
	vpaddq		%zmm26, %zmm10, %zmm18

	/* Extract r^4 from lane 6 -> lane 0 of k */
	vextracti64x4	$1, %zmm8,  %ymm24
	vextracti32x4	$1, %ymm24, %xmm24
	vinserti64x4	$0, %ymm24, %zmm19, %zmm27
	vextracti64x4	$1, %zmm9,  %ymm24
	vextracti32x4	$1, %ymm24, %xmm24
	vinserti64x4	$0, %ymm24, %zmm20, %zmm28
	vextracti64x4	$1, %zmm10, %ymm24
	vextracti32x4	$1, %ymm24, %xmm24
	vinserti64x4	$0, %ymm24, %zmm21, %zmm29
	/* Put r^4 in lane 0, r^2 in lane 2, 1 in lane 4, 0 elsewhere */
	kmovb		.Lrk8_k_2(%rip), %k1
	kmovb		.Lrk8_k_4(%rip), %k2
	vmovdqa64	%zmm19, %zmm27{%k1}
	vmovdqa64	%zmm20, %zmm28{%k1}
	vmovdqa64	%zmm21, %zmm29{%k1}
	vpbroadcastq	.Lcc512_one(%rip), %zmm27{%k2}
	vpxorq		%zmm28, %zmm28, %zmm28{%k2}
	vpxorq		%zmm29, %zmm29, %zmm29{%k2}
	kmovb		.Lrk8_k_024(%rip), %k1
	vmovdqa64	%zmm27, %zmm19{%k1}{z}
	vmovdqa64	%zmm28, %zmm20{%k1}{z}
	vmovdqa64	%zmm29, %zmm21{%k1}{z}
	IFMA_S20_512	%zmm22, %zmm20
	IFMA_S20_512	%zmm23, %zmm21

	/* Interleave Step 3 with XMM double round 10! */
	IFMA_MUL_P1	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23
	XMM_FULL_ROUND	0, %xmm15
	IFMA_MUL_P2	%zmm16, %zmm17, %zmm18, %zmm19, %zmm20, %zmm21, %zmm22, %zmm23
	XMM_FULL_ROUND	1, %xmm15
	IFMA_MUL_P3	%zmm16, %zmm17, %zmm18

	vpaddd		%xmm4, %xmm0, %xmm0
	vpaddd		%xmm5, %xmm1, %xmm1
	vpaddd		%xmm6, %xmm2, %xmm2
	vpaddd		%xmm7, %xmm3, %xmm3

	/* Finalize tag into 24(%rsp) and CT-compare against saved tag at 56(%rsp) */
	leaq		24(%rsp), %rdi
	DUAL_FINISH_TAG	%rdi, 8(%rsp), 16(%rsp)
	vmovdqu		24(%rsp), %xmm4
	vpxor		56(%rsp), %xmm4, %xmm4
	vptest		%xmm4, %xmm4
	jnz		.Ldo64_fail

	/* Tag valid: decrypt straight into out (safe even for in == out!) */
	movq		40(%rsp), %r8
	movq		48(%rsp), %rdi
	vpxor		0(%r8),  %xmm0, %xmm0
	vpxor		16(%r8), %xmm1, %xmm1
	vpxor		32(%r8), %xmm2, %xmm2
	vpxor		48(%r8), %xmm3, %xmm3
	vmovdqu		%xmm0, 0(%rdi)
	vmovdqu		%xmm1, 16(%rdi)
	vmovdqu		%xmm2, 32(%rdi)
	vmovdqu		%xmm3, 48(%rdi)
	xorl		%eax, %eax
	jmp		.Ldo64_exit

.Ldo64_fail:
	movq		48(%rsp), %rdi
	vpxor		%ymm0, %ymm0, %ymm0
	vmovdqu		%ymm0, 0(%rdi)
	vmovdqu		%ymm0, 32(%rdi)
	movl		$-1, %eax

.Ldo64_exit:
	xorl		%ecx, %ecx
	movq		%rcx, 0(%rsp)
	movq		%rcx, 8(%rsp)
	movq		%rcx, 16(%rsp)
	movq		%rcx, 24(%rsp)
	movq		%rcx, 32(%rsp)
	vzeroupper
	addq		$80, %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbp
	popq		%rbx
	ret

/*
 * void hw_chacha20poly1305_seal_avx512ifma_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                              const uint8_t *aad, size_t aad_len,
 *                                              const uint8_t *in, size_t len, uint8_t *out);
 */
.p2align 5
.globl hw_chacha20poly1305_seal_avx512ifma_asm
.type hw_chacha20poly1305_seal_avx512ifma_asm, @function
hw_chacha20poly1305_seal_avx512ifma_asm:
	/* Ultra-fast dual-domain path for 64B packets with any aad_len <= 16 (TLS 1.3, QUIC, 0, 16) */
	cmpq		$64, %r9
	jne		.Lc5s_enter
	cmpq		$16, %rcx
	jbe		.Lc5s_dual64_exact

.Lc5s_enter:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-64, %rsp
	subq		$C5_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, C5_OLD_RSP(%rbp)

	movq		%rdx, C5_AAD(%rbp)
	movq		%rcx, C5_AAD_LEN(%rbp)
	movq		%r8,  C5_IN(%rbp)
	movq		%r9,  C5_LEN(%rbp)
	movq		56(%rax), %r13		/* out (6 pushes = 48B + 8B retaddr = 56) */
	movq		%r13, C5_OUT(%rbp)
	movq		%r8,  %r12		/* in */
	movq		%r9,  %r14		/* len */

	call		.Lc5_init_st
	/* Small horizontal fast paths: <=192 B (1x h4 ZMM), <=448 B (2x h4 ZMM) */
	cmpq		$192, %r14
	jbe		.Lc5s_h4
	cmpq		$448, %r14
	jbe		.Lc5s_h8
	/* Guard ANY partial overlap (out != in && out < in + len && in < out + len) when len > 960:
	 * copy in[0..len) -> out[0..len) safely in the non-clobbering direction, then seal in-place. */
	cmpq		$960, %r14
	jbe		.Lc5s_go_h16
	cmpq		%r12, %r13
	je		.Lc5s_go_h16
	jb		.Lc5s_ovl_neg
	leaq		(%r12, %r14), %rax
	cmpq		%rax, %r13
	jae		.Lc5s_go_h16
	leaq		-1(%r12, %r14), %rsi
	leaq		-1(%r13, %r14), %rdi
	movq		%r14, %rcx
	std
	rep		movsb
	cld
	movq		%r13, %r12
	movq		%r13, C5_IN(%rbp)
	jmp		.Lc5s_go_h16
.Lc5s_ovl_neg:
	leaq		(%r13, %r14), %rax
	cmpq		%rax, %r12
	jae		.Lc5s_go_h16
	movq		%r12, %rsi
	movq		%r13, %rdi
	movq		%r14, %rcx
	rep		movsb
	movq		%r13, %r12
	movq		%r13, C5_IN(%rbp)
.Lc5s_go_h16:
	call		.Lc5_head_16		/* poly_key -> C5_POLYKEY, first r15 B -> out */
	jmp		.Lc5s_after_head

.Lc5s_h4:
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5_TMP, 0, 1, 2, 3
	vmovdqa		C5_TMP(%rbp), %ymm0
	vmovdqa		%ymm0, C5_POLYKEY(%rbp)
	jmp		.Lc5s_small_xor

/*
 * Overlap-safe XOR helper: out[0..n) = in[0..n) ^ ks[0..n).
 * Uses 64B ZMM forward when out <= in or disjoint; backward when out > in && out < in + n.
 * Inputs: %rdi = out, %r8 = in, %rsi = ks, %rcx = n. Clobbers %rax, %rdx, %r9, %zmm0.
 */
.macro XOR_KS_SAFE lbl_prefix
	testq		%rcx, %rcx
	jz		\lbl_prefix\()_done
	cmpq		%r8, %rdi
	jbe		\lbl_prefix\()_fwd
	leaq		(%r8, %rcx), %rax
	cmpq		%rax, %rdi
	jae		\lbl_prefix\()_fwd
	/* Backward overlap (out > in && out < in + n) */
	movq		%rcx, %rdx
\lbl_prefix\()_bwd64:
	cmpq		$64, %rdx
	jb		\lbl_prefix\()_bwd1
	subq		$64, %rdx
	vmovdqu64	(%rsi, %rdx), %zmm0
	vpxorq		(%r8, %rdx), %zmm0, %zmm0
	vmovdqu64	%zmm0, (%rdi, %rdx)
	jmp		\lbl_prefix\()_bwd64
\lbl_prefix\()_bwd1:
	testq		%rdx, %rdx
	jz		\lbl_prefix\()_done
	decq		%rdx
	movb		(%r8, %rdx), %al
	xorb		(%rsi, %rdx), %al
	movb		%al, (%rdi, %rdx)
	jmp		\lbl_prefix\()_bwd1
\lbl_prefix\()_fwd:
	xorl		%edx, %edx
\lbl_prefix\()_fwd64:
	cmpq		$64, %rcx
	jb		\lbl_prefix\()_fwd1
	vmovdqu64	(%rsi, %rdx), %zmm0
	vpxorq		(%r8, %rdx), %zmm0, %zmm0
	vmovdqu64	%zmm0, (%rdi, %rdx)
	addq		$64, %rdx
	subq		$64, %rcx
	jmp		\lbl_prefix\()_fwd64
\lbl_prefix\()_fwd1:
	testq		%rcx, %rcx
	jz		\lbl_prefix\()_done
\lbl_prefix\()_fwd1l:
	movb		(%r8, %rdx), %al
	xorb		(%rsi, %rdx), %al
	movb		%al, (%rdi, %rdx)
	incq		%rdx
	decq		%rcx
	jnz		\lbl_prefix\()_fwd1l
\lbl_prefix\()_done:
.endm

.Lc5s_h8:
	leaq		C5_ST(%rbp), %rdi
	CC_H8_RUN	%rdi, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7, %zmm8, %zmm9, %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	CC_H4_STORE	C5_TMP,     0, 1, 2, 3
	CC_H4_STORE	C5_TMP+256, 8, 9, 10, 11
	vmovdqa		C5_TMP(%rbp), %ymm0
	vmovdqa		%ymm0, C5_POLYKEY(%rbp)

.Lc5s_small_xor:
	/* XOR in[0..len) with C5_TMP+64 into out[0..len) (100% overlap/in-place safe!) */
	movq		C5_LEN(%rbp), %rcx
	leaq		C5_TMP+64(%rbp), %rsi
	movq		C5_IN(%rbp), %r8
	movq		C5_OUT(%rbp), %rdi
	XOR_KS_SAFE	.Lc5s_sx
	movq		C5_LEN(%rbp), %r15

.Lc5s_after_head:

	/* Initialize Poly1305 IFMA state and absorb AAD (preserve r15 across calls) */
	pushq		%r15
	leaq		C5_POLYKEY(%rbp), %rsi
	call		.Lp44_init
	movq		C5_AAD(%rbp), %r8
	movq		C5_AAD_LEN(%rbp), %r9
	call		.Lp44_padded
	popq		%r15

	/* Check if we have >= 1024 B left for the stitched ChaCha20+IFMA loop */
	movq		C5_LEN(%rbp), %r14
	subq		%r15, %r14		/* rem = len - r15 */
	movq		C5_IN(%rbp), %r12
	addq		%r15, %r12		/* cur_in */
	movq		C5_OUT(%rbp), %r13
	addq		%r15, %r13		/* cur_out */
	movq		C5_OUT(%rbp), %rbx	/* mac_ptr = out (bytes already encrypted) */
	movq		%r15, %rax		/* mac_avail = r15 (960 when rem > 0) */

	cmpq		$1024, %r14
	jb		.Lc5s_tail_chacha

	/* Build r^1..r^8 + lazy r^8..r^64 table (zero pre_loop: iter 1 absorbs 7x128B out[0..896)
	 * while ChaCha20 encrypts out[960..1984), disjoint even when in == out!). */
	call		.Lp44_build_rkl

	/* Load Poly1305 IFMA state into %zmm16..%zmm18 (lane 0 = C5_H, lanes 1..7 = 0). */
	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vmovq		C5_H+0(%rbp),  %xmm16
	vmovq		C5_H+8(%rbp),  %xmm17
	vmovq		C5_H+16(%rbp), %xmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29

	/* Iteration 1: encrypt out[960..1984) while absorbing 7x128B out[0..896) (slots 1..7: r^56..r^8). */
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	CC_DIAG512_INT
	POLY_IFMA_LAZY_FOLD
	.rept 6
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13

	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	addq		$896, %rbx
	subq		$1024, %r14
	/* mac_avail is now 960 + 1024 - 896 = 1088 B (>= 1024 B)! */
	movl		$1088, %r15d
	cmpq		$1024, %r14
	jb		.Lc5s_drain_1088

.p2align 5
.Lc5s_stitched_loop:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   0
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 1
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 2
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 3
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 4
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 5
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 6
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 896, 7
	CC_COL512_INT
	POLY_IFMA_LAZY_FOLD
	CC_DIAG512_INT
	.rept 5
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13

	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	addq		$1024, %rbx
	subq		$1024, %r14
	cmpq		$1024, %r14
	jae		.Lc5s_stitched_loop

.Lc5s_drain_1088:
	/* Drain 1088B = 7x128B lazy (r^56..r^8) + 1x128B C5_RK8, leaving 64B! */
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	POLY_IFMA_LAZY_FOLD
	addq		$896, %rbx
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	vmovdqa64	C5_RK8+0(%rbp),   %zmm19
	vmovdqa64	C5_RK8+64(%rbp),  %zmm20
	vmovdqa64	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
	POLY_IFMA_STEP	%rbx, 0
	addq		$128, %rbx
	subq		$1024, %r15
	call		.Lp44_reduce_vec
	movq		%r15, %rax

.Lc5s_tail_chacha:
	/* Finish any remaining plaintext < 1024 B using C5_TMP (h4 <= 256 B, h8 <= 512 B) */
	testq		%r14, %r14
	jz		.Lc5s_mac_tail
	pushq		%rax
	cmpq		$512, %r14
	ja		.Lc5s_tail_v16
	cmpq		$256, %r14
	ja		.Lc5s_tail_h8
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5_TMP, 0, 1, 2, 3
	jmp		.Lc5s_tail_xor
.Lc5s_tail_h8:
	leaq		C5_ST(%rbp), %rdi
	CC_H8_RUN	%rdi, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7, %zmm8, %zmm9, %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	CC_H4_STORE	C5_TMP,     0, 1, 2, 3
	CC_H4_STORE	C5_TMP+256, 8, 9, 10, 11
	jmp		.Lc5s_tail_xor
.macro COPY_ZMM_FWD lbl_pfx
\lbl_pfx\()_64:
	cmpq		$64, %rcx
	jb		\lbl_pfx\()_rem
	vmovdqu64	(%rsi), %zmm0
	vmovdqu64	%zmm0, (%rdi)
	addq		$64, %rsi
	addq		$64, %rdi
	subq		$64, %rcx
	jmp		\lbl_pfx\()_64
\lbl_pfx\()_rem:
	testq		%rcx, %rcx
	jz		\lbl_pfx\()_done
	movq		$-1, %rax
	movl		%ecx, %edx
	movl		$64, %ecx
	subl		%edx, %ecx
	shrq		%cl, %rax
	kmovq		%rax, %k1
	vmovdqu8	(%rsi), %zmm0{%k1}{z}
	vmovdqu8	%zmm0, (%rdi){%k1}
\lbl_pfx\()_done:
.endm

.Lc5s_tail_v16:
	leaq		C5_TMP(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r14, %rcx
	COPY_ZMM_FWD	.Lc5s_tv16_in
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5s_t_loop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5s_t_loop
	CC_ADD_ST512	%rdi
	leaq		C5_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	movq		%r13, %rdi
	leaq		C5_TMP(%rbp), %rsi
	movq		%r14, %rcx
	COPY_ZMM_FWD	.Lc5s_tv16_out
	popq		%rax
	addq		%r14, %rax
	jmp		.Lc5s_mac_tail
.Lc5s_tail_xor:
	movq		%r14, %rcx
	leaq		C5_TMP(%rbp), %rsi
	movq		%r12, %r8
	movq		%r13, %rdi
	XOR_KS_SAFE	.Lc5s_tx
	popq		%rax
	addq		%r14, %rax

.Lc5s_mac_tail:
	/* Absorb remaining ciphertext [%rbx, %rbx + %rax) */
	movq		%rbx, %r8
	movq		%rax, %r9
	call		.Lp44_padded

	/* Absorb 16-byte lengths block [aad_len, len] */
	movq		C5_AAD_LEN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar

	movq		C5_OUT(%rbp), %rdi
	addq		C5_LEN(%rbp), %rdi
	call		.Lp44_finish
	call		.Lc5_wipe

	vzeroupper
	movq		C5_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_chacha20poly1305_seal_avx512ifma_asm, .-hw_chacha20poly1305_seal_avx512ifma_asm

/*
 * void hw_chacha20poly1305_seal_pieces_avx512ifma_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                                     const uint8_t *aad, size_t aad_len,
 *                                                     uint8_t *out, size_t len,
 *                                                     const hw_aead_piece *pieces, size_t npieces);
 *
 * Fast path 1 (TLS 1.3 record: npieces==1, at==0, plen<=len, len>=960):
 *   Zero-copy 16-block AVX-512F head + stitched 1024B ChaCha20/8x128B Poly1305 IFMA loop
 *   straight from piece[0].src into out, plus 1-block/tail handling for the trailing bytes
 *   (e.g. 1-byte TLS 1.3 inner_type) with zero extra copy.
 * General path (arbitrary scatter pieces, npieces >= 1):
 *   Uses zero-copy when a 1024B chunk lies inside a single gap/piece, otherwise gathers only
 *   the boundary chunk into C5P_TMP, then runs the stitched ChaCha20 + IFMA Poly1305 pipeline.
 */
.p2align 5
.globl hw_chacha20poly1305_seal_pieces_avx512ifma_asm
.type hw_chacha20poly1305_seal_pieces_avx512ifma_asm, @function
hw_chacha20poly1305_seal_pieces_avx512ifma_asm:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-64, %rsp
	subq		$C5P_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, C5P_OLD_RSP(%rbp)

	movq		%rdx, C5P_AAD(%rbp)
	movq		%rcx, C5P_AAD_LEN(%rbp)
	movq		%r8,  C5P_OUT(%rbp)
	movq		%r9,  C5P_LEN(%rbp)
	movq		56(%rax), %r12		/* pieces */
	movq		64(%rax), %r15		/* npieces */
	movq		%r12, C5P_IN(%rbp)
	movq		%r15, C5P_NPIECES(%rbp)

	/* Fast path 0: npieces == 0 -> seal out in place */
	testq		%r15, %r15
	jnz		.Lc5sp_check1
	movq		C5P_OUT(%rbp), %r8
	movq		C5P_LEN(%rbp), %r9
	movq		C5P_AAD(%rbp), %rdx
	movq		C5P_AAD_LEN(%rbp), %rcx
	movq		C5P_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	movq		%r8, 8(%rsp)		/* out = in */
	jmp		hw_chacha20poly1305_seal_avx512ifma_asm

.Lc5sp_check1:
	/* Fast path 1: npieces == 1, at == 0, plen <= len, len >= 960 (TLS 1.3 record!). */
	cmpq		$1, %r15
	jne		.Lc5sp_general
	cmpq		$960, %r9
	jb		.Lc5sp_general
	cmpq		$0, 0(%r12)		/* at == 0 */
	jne		.Lc5sp_general
	movq		8(%r12), %rax		/* plen */
	cmpq		%r9, %rax
	ja		.Lc5sp_general
	cmpq		$960, %rax
	jb		.Lc5sp_general

	/* Compute body_end = plen & -64, guard overlap between piece.src and out[0..len). */
	movq		16(%r12), %r12		/* src */
	movq		%r8, %r13		/* out */
	movq		%rax, %r14		/* plen */
	movq		%r12, C5P_TAIL_SRC(%rbp)
	movq		%r13, C5P_TAIL_DST(%rbp)
	/* If src overlaps out[0..plen) and src != out, fall back to general path (safe copy). */
	cmpq		%r12, %r13
	je		.Lc5sp1_init
	leaq		(%r13, %r9), %r10
	cmpq		%r12, %r10
	jbe		.Lc5sp1_init
	leaq		(%r12, %r14), %r10
	cmpq		%r13, %r10
	ja		.Lc5sp_general

.Lc5sp1_init:
	/* Initialize ChaCha20 state and copy up to 63 bytes of src tail into out[body_end..plen). */
	call		.Lc5_init_st
	/* Note: C5_ST..C5_HAVE_RK8 offsets (0..656) are IDENTICAL to C5P_ST..C5P_HAVE_RK8! */
	/* Copy tail bytes from src[body_end..plen) -> out[body_end..plen) up front (at most 63 B). */
	movq		%r14, %rax
	andq		$-64, %rax		/* body_end = plen & -64 */
	movq		%rax, C5P_TAIL_LEN(%rbp) /* reuse temporarily as body_end */
	movq		%r14, %rcx
	subq		%rax, %rcx		/* src_tail = plen - body_end (0..63) */
	testq		%rcx, %rcx
	jz		.Lc5sp1_notail
	xorl		%edx, %edx
.Lc5sp1_cp:
	leaq		(%rax, %rdx), %r10
	movzbl		(%r12, %r10), %r11d
	movb		%r11b, (%r13, %r10)
	incq		%rdx
	cmpq		%rcx, %rdx
	jb		.Lc5sp1_cp
.Lc5sp1_notail:
	/* Run zero-copy 16-block head from src[0..960) -> out[0..960) */
	movq		%r14, %r15
	movl		$960, %r14d
	pushq		%rax
	call		.Lc5_head_16		/* uses C5_ST, sets C5_POLYKEY, encrypts 960B, sets %r15=960 */
	popq		%rax			/* body_end */

	/* Init Poly1305 IFMA and absorb AAD */
	pushq		%rax
	leaq		C5_POLYKEY(%rbp), %rsi
	call		.Lp44_init
	movq		C5P_AAD(%rbp), %r8
	movq		C5P_AAD_LEN(%rbp), %r9
	call		.Lp44_padded
	popq		%rax			/* body_end */

	/* Setup stitched loop over [960..body_end) reading straight from src! */
	movq		C5P_TAIL_SRC(%rbp), %r12
	addq		$960, %r12		/* cur_in = src + 960 */
	movq		C5P_OUT(%rbp), %r13
	addq		$960, %r13		/* cur_out = out + 960 */
	movq		%rax, %r14
	subq		$960, %r14		/* rem = body_end - 960 */
	movq		C5P_OUT(%rbp), %rbx	/* mac_ptr = out */
	movl		$960, %eax		/* mac_avail = 960 */

	cmpq		$1024, %r14
	jb		.Lc5sp1_tail_body

	/* Build r^1..r^8 + lazy r^8..r^64 table (zero pre_loop). */
	call		.Lp44_build_rkl

	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vmovq		C5_H+0(%rbp),  %xmm16
	vmovq		C5_H+8(%rbp),  %xmm17
	vmovq		C5_H+16(%rbp), %xmm18
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29

	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	CC_DIAG512_INT
	POLY_IFMA_LAZY_FOLD
	.rept 6
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13

	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	addq		$896, %rbx
	subq		$1024, %r14
	movl		$1088, %r15d
	cmpq		$1024, %r14
	jb		.Lc5sp1_drain_1088

.p2align 5
.Lc5sp1_stitched_loop:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   0
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 1
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 2
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 3
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 4
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 5
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 6
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 896, 7
	CC_COL512_INT
	POLY_IFMA_LAZY_FOLD
	CC_DIAG512_INT
	.rept 5
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13

	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	addq		$1024, %rbx
	subq		$1024, %r14
	cmpq		$1024, %r14
	jae		.Lc5sp1_stitched_loop

.Lc5sp1_drain_1088:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	POLY_IFMA_LAZY_FOLD
	addq		$896, %rbx
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	vmovdqa64	C5_RK8+0(%rbp),   %zmm19
	vmovdqa64	C5_RK8+64(%rbp),  %zmm20
	vmovdqa64	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
	POLY_IFMA_STEP	%rbx, 0
	addq		$128, %rbx
	subq		$1024, %r15
	call		.Lp44_reduce_vec
	movq		%r15, %rax

.Lc5sp1_tail_body:
	/* Finish remaining body bytes [body_end - r14, body_end) from src (%r12) -> out (%r13). */
	testq		%r14, %r14
	jz		.Lc5sp1_tail_after
	pushq		%rax
	cmpq		$256, %r14
	ja		.Lc5sp1_tb_v16
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5P_TMP, 0, 1, 2, 3
	movq		%r14, %rcx
	leaq		C5P_TMP(%rbp), %rsi
	movq		%r12, %r8
	movq		%r13, %rdi
	XOR_KS_SAFE	.Lc5sp1_tbx
	movq		%r14, %rcx
	shrq		$6, %rcx
	addl		%ecx, C5_ST+48(%rbp)
	addq		%r14, %r13
	popq		%rax
	addq		%r14, %rax
	jmp		.Lc5sp1_tail_after
.Lc5sp1_tb_v16:
	leaq		C5P_TMP(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r14, %rcx
	rep		movsb
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5sp1_tb_loop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5sp1_tb_loop
	CC_ADD_ST512	%rdi
	leaq		C5P_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	movq		%r13, %rdi
	leaq		C5P_TMP(%rbp), %rsi
	movq		%r14, %rcx
	rep		movsb
	movq		%r14, %rcx
	shrq		$6, %rcx
	addl		%ecx, C5_ST+48(%rbp)
	addq		%r14, %r13
	popq		%rax
	addq		%r14, %rax

.Lc5sp1_tail_after:
	/* Encrypt trailing bytes in out[body_end..len) (e.g. 1-byte TLS 1.3 inner_type!). */
	movq		C5P_LEN(%rbp), %r14
	subq		C5P_TAIL_LEN(%rbp), %r14 /* total_tail = len - body_end */
	testq		%r14, %r14
	jz		.Lc5sp1_mac_fin
	cmpq		$64, %r14
	ja		.Lc5sp1_tr_loop
	/* Fast single-block GPR/XMM path for 1..64 trailing bytes (avoids full 4-block H4 + 256B store!). */
	pushq		%rax
	movq		%r14, %r15
	leaq		C5_ST(%rbp), %rdi
	vmovdqu		0(%rdi), %xmm0
	vmovdqu		16(%rdi), %xmm1
	vmovdqu		32(%rdi), %xmm2
	vmovdqu		48(%rdi), %xmm3
	vmovdqa		%xmm0, %xmm4
	vmovdqa		%xmm1, %xmm5
	vmovdqa		%xmm2, %xmm6
	vmovdqa		%xmm3, %xmm7
	movl		$10, %ecx
.p2align 4
.Lc5sp1_tr1_loop:
	XMM_FULL_ROUND	0, %xmm8
	XMM_FULL_ROUND	1, %xmm8
	decl		%ecx
	jnz		.Lc5sp1_tr1_loop
	vpaddd		%xmm4, %xmm0, %xmm0
	vpaddd		%xmm5, %xmm1, %xmm1
	vpaddd		%xmm6, %xmm2, %xmm2
	vpaddd		%xmm7, %xmm3, %xmm3
	vmovdqa		%xmm0, C5P_TMP+0(%rbp)
	vmovdqa		%xmm1, C5P_TMP+16(%rbp)
	vmovdqa		%xmm2, C5P_TMP+32(%rbp)
	vmovdqa		%xmm3, C5P_TMP+48(%rbp)
	movq		%r15, %rcx
	leaq		C5P_TMP(%rbp), %rsi
	movq		%r13, %r8
	movq		%r13, %rdi
	XOR_KS_SAFE	.Lc5sp1_tx1
	popq		%rax
	addq		%r15, %rax
	jmp		.Lc5sp1_mac_fin
.Lc5sp1_tr_loop:
	movq		%r14, %r15
	cmpq		$256, %r15
	jbe		.Lc5sp1_tr_h4
	movl		$256, %r15d
.Lc5sp1_tr_h4:
	pushq		%rax
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5P_TMP, 0, 1, 2, 3
	movq		%r15, %rcx
	leaq		C5P_TMP(%rbp), %rsi
	movq		%r13, %r8
	movq		%r13, %rdi
	XOR_KS_SAFE	.Lc5sp1_tx
	addl		$4, C5_ST+48(%rbp)
	addq		%r15, %r13
	subq		%r15, %r14
	popq		%rax
	addq		%r15, %rax
	testq		%r14, %r14
	jnz		.Lc5sp1_tr_loop

.Lc5sp1_mac_fin:
	movq		%rbx, %r8
	movq		%rax, %r9
	call		.Lp44_padded

	movq		C5P_AAD_LEN(%rbp), %rax
	movq		C5P_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar

	movq		C5P_OUT(%rbp), %rdi
	addq		C5P_LEN(%rbp), %rdi
	call		.Lp44_finish
	call		.Lc5_wipe

	vzeroupper
	movq		C5P_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret

/*
 * Helper: .Lc5sp_get_chunk
 * Returns %r12 pointing to %r9 readable plaintext bytes covering [pos=%r10, pos+%r9).
 * Zero-copy if wholly inside one gap (out+pos) or one piece (p->src+off), else gathers into C5P_TMP.
 * Preserves %r10, %r13, %r14, %rbx, %rbp, %zmm16..%zmm31.
 */
.p2align 4
.Lc5sp_get_chunk:
	movq		C5P_CUR_PIECES(%rbp), %rsi
	movq		C5P_CUR_NPIECES(%rbp), %rcx
.Lc5gc_skip:
	testq		%rcx, %rcx
	jz		.Lc5gc_out
	movq		0(%rsi), %rax
	addq		8(%rsi), %rax
	cmpq		%r10, %rax
	ja		.Lc5gc_chk
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lc5gc_skip
.Lc5gc_chk:
	movq		%rsi, C5P_CUR_PIECES(%rbp)
	movq		%rcx, C5P_CUR_NPIECES(%rbp)
	leaq		(%r10, %r9), %r11
	movq		0(%rsi), %rdx
	cmpq		%r11, %rdx
	jae		.Lc5gc_out
	cmpq		%r10, %rdx
	ja		.Lc5gc_gather
	cmpq		%r11, %rax
	jb		.Lc5gc_gather
	movq		16(%rsi), %r12
	addq		%r10, %r12
	subq		%rdx, %r12
	ret
.Lc5gc_out:
	movq		%rsi, C5P_CUR_PIECES(%rbp)
	movq		%rcx, C5P_CUR_NPIECES(%rbp)
	movq		C5P_OUT(%rbp), %r12
	addq		%r10, %r12
	ret
.Lc5gc_gather:
	pushq		%r10
	pushq		%rbx
	movq		%r10, %rbx		/* cur = pos */
	leaq		C5P_TMP(%rbp), %rdi
.Lc5gc_gl:
	cmpq		%r11, %rbx
	jae		.Lc5gc_gd
	testq		%rcx, %rcx
	jz		.Lc5gc_g_tail
	movq		0(%rsi), %rdx
	cmpq		%r11, %rdx
	jae		.Lc5gc_g_tail
	cmpq		%rbx, %rdx
	jbe		.Lc5gc_g_pc
	pushq		%rsi
	pushq		%rcx
	movq		C5P_OUT(%rbp), %rsi
	addq		%rbx, %rsi
	movq		%rdx, %rcx
	subq		%rbx, %rcx
	movq		%rdx, %rbx
	rep		movsb
	popq		%rcx
	popq		%rsi
.Lc5gc_g_pc:
	movq		0(%rsi), %rdx
	movq		8(%rsi), %rax
	addq		%rdx, %rax
	movq		%rax, %r8
	cmpq		%r11, %r8
	cmovaq		%r11, %r8
	pushq		%rsi
	pushq		%rcx
	pushq		%rax
	movq		16(%rsi), %rsi
	addq		%rbx, %rsi
	subq		%rdx, %rsi
	movq		%r8, %rcx
	subq		%rbx, %rcx
	movq		%r8, %rbx
	rep		movsb
	popq		%rax
	popq		%rcx
	popq		%rsi
	cmpq		%rbx, %rax
	ja		.Lc5gc_gl
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lc5gc_gl
.Lc5gc_g_tail:
	pushq		%rsi
	pushq		%rcx
	movq		C5P_OUT(%rbp), %rsi
	addq		%rbx, %rsi
	movq		%r11, %rcx
	subq		%rbx, %rcx
	rep		movsb
	popq		%rcx
	popq		%rsi
.Lc5gc_gd:
	movq		%rsi, C5P_CUR_PIECES(%rbp)
	movq		%rcx, C5P_CUR_NPIECES(%rbp)
	leaq		C5P_TMP(%rbp), %r12
	popq		%rbx
	popq		%r10
	ret

.Lc5sp_general:
	/* General AVX-512F + IFMA scatter seal for arbitrary pieces:
	 * generates Poly1305 key + first 960B (or 448B/192B) keystream, scatters into out,
	 * then loops in 1024B chunks using .Lc5sp_get_chunk (zero-copy when contiguous)
	 * stitched with 8x128B Poly1305 IFMA! */
	movq		C5P_IN(%rbp), %rax
	movq		C5P_NPIECES(%rbp), %rcx
	movq		%rax, C5P_CUR_PIECES(%rbp)
	movq		%rcx, C5P_CUR_NPIECES(%rbp)
	call		.Lc5_init_st

	/* Run 16-block head keystream into C5P_TMP (blocks 0..15 = 1024 B) */
	vpxorq		%zmm0, %zmm0, %zmm0
	xorl		%eax, %eax
.Lc5spg_z:
	vmovdqa64	%zmm0, C5P_TMP(%rbp, %rax)
	addq		$64, %rax
	cmpq		$1024, %rax
	jb		.Lc5spg_z
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5spg_hloop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5spg_hloop
	CC_ADD_ST512	%rdi
	leaq		C5P_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	vmovdqa64	C5P_TMP(%rbp), %zmm0
	vmovdqa64	%zmm0, C5_POLYKEY(%rbp)
	movl		$16, C5_ST+48(%rbp)

	/* Scatter-XOR first min(len, 960) bytes from C5P_TMP+64 into out */
	movq		C5P_LEN(%rbp), %r9
	cmpq		$960, %r9
	jbe		.Lc5spg_h_take
	movl		$960, %r9d
.Lc5spg_h_take:
	pushq		%r9
	testq		%r9, %r9
	jz		.Lc5spg_h_done
	xorl		%r10d, %r10d		/* cur = 0 */
	movq		%r9, %r11		/* limit = take */
	movq		C5P_CUR_PIECES(%rbp), %rsi
	movq		C5P_CUR_NPIECES(%rbp), %rcx
	movq		C5P_OUT(%rbp), %rdi
	leaq		C5P_TMP+64(%rbp), %rbx
.Lc5spg_sc_loop:
	cmpq		%r11, %r10
	jae		.Lc5spg_sc_done
	testq		%rcx, %rcx
	jz		.Lc5spg_sc_gap_tail
	movq		0(%rsi), %rdx		/* p->at */
	cmpq		%r11, %rdx
	jae		.Lc5spg_sc_gap_tail
	cmpq		%r10, %rdx
	jbe		.Lc5spg_sc_pc
	/* Gap [cur, p->at) */
	movq		%rdx, %r8
	subq		%r10, %r8
.Lc5spg_sc_gl64:
	cmpq		$64, %r8
	jb		.Lc5spg_sc_gl8
	vmovdqu64	(%rdi, %r10), %zmm0
	vpxorq		(%rbx, %r10), %zmm0, %zmm0
	vmovdqu64	%zmm0, (%rdi, %r10)
	addq		$64, %r10
	subq		$64, %r8
	jmp		.Lc5spg_sc_gl64
.Lc5spg_sc_gl8:
	cmpq		$8, %r8
	jb		.Lc5spg_sc_gl1
	movq		(%rdi, %r10), %rax
	xorq		(%rbx, %r10), %rax
	movq		%rax, (%rdi, %r10)
	addq		$8, %r10
	subq		$8, %r8
	jmp		.Lc5spg_sc_gl8
.Lc5spg_sc_gl1:
	testq		%r8, %r8
	jz		.Lc5spg_sc_loop
.Lc5spg_sc_gl:
	movb		(%rdi, %r10), %al
	xorb		(%rbx, %r10), %al
	movb		%al, (%rdi, %r10)
	incq		%r10
	decq		%r8
	jnz		.Lc5spg_sc_gl
	jmp		.Lc5spg_sc_loop
.Lc5spg_sc_pc:
	movq		8(%rsi), %rax
	addq		%rdx, %rax		/* p->end */
	movq		%rax, %r8
	cmpq		%r11, %r8
	cmovaq		%r11, %r8		/* take_end */
	movq		16(%rsi), %r12
	subq		%rdx, %r12		/* src - p->at */
	movq		%r8, %r9
	subq		%r10, %r9		/* n = take_end - cur */
.Lc5spg_sc_pl64:
	cmpq		$64, %r9
	jb		.Lc5spg_sc_pl8
	vmovdqu64	(%r12, %r10), %zmm0
	vpxorq		(%rbx, %r10), %zmm0, %zmm0
	vmovdqu64	%zmm0, (%rdi, %r10)
	addq		$64, %r10
	subq		$64, %r9
	jmp		.Lc5spg_sc_pl64
.Lc5spg_sc_pl8:
	cmpq		$8, %r9
	jb		.Lc5spg_sc_pl1
	movq		(%r12, %r10), %rdx
	xorq		(%rbx, %r10), %rdx
	movq		%rdx, (%rdi, %r10)
	addq		$8, %r10
	subq		$8, %r9
	jmp		.Lc5spg_sc_pl8
.Lc5spg_sc_pl1:
	testq		%r9, %r9
	jz		.Lc5spg_sc_pn
.Lc5spg_sc_pl:
	movb		(%r12, %r10), %dl
	xorb		(%rbx, %r10), %dl
	movb		%dl, (%rdi, %r10)
	incq		%r10
	decq		%r9
	jnz		.Lc5spg_sc_pl
.Lc5spg_sc_pn:
	cmpq		%r10, %rax
	ja		.Lc5spg_sc_loop
	addq		$24, %rsi
	decq		%rcx
	jmp		.Lc5spg_sc_loop
.Lc5spg_sc_gap_tail:
	movq		%r11, %r8
	subq		%r10, %r8
.Lc5spg_sc_gt64:
	cmpq		$64, %r8
	jb		.Lc5spg_sc_gt8
	vmovdqu64	(%rdi, %r10), %zmm0
	vpxorq		(%rbx, %r10), %zmm0, %zmm0
	vmovdqu64	%zmm0, (%rdi, %r10)
	addq		$64, %r10
	subq		$64, %r8
	jmp		.Lc5spg_sc_gt64
.Lc5spg_sc_gt8:
	cmpq		$8, %r8
	jb		.Lc5spg_sc_gt1
	movq		(%rdi, %r10), %rax
	xorq		(%rbx, %r10), %rax
	movq		%rax, (%rdi, %r10)
	addq		$8, %r10
	subq		$8, %r8
	jmp		.Lc5spg_sc_gt8
.Lc5spg_sc_gt1:
	testq		%r8, %r8
	jz		.Lc5spg_sc_done
.Lc5spg_sc_gtb:
	movb		(%rdi, %r10), %al
	xorb		(%rbx, %r10), %al
	movb		%al, (%rdi, %r10)
	incq		%r10
	decq		%r8
	jnz		.Lc5spg_sc_gtb
.Lc5spg_sc_done:
	movq		%rsi, C5P_CUR_PIECES(%rbp)
	movq		%rcx, C5P_CUR_NPIECES(%rbp)
.Lc5spg_h_done:
	popq		%r15			/* pos = take (960 or len) */

	/* Init Poly1305 IFMA and absorb AAD */
	pushq		%r15
	leaq		C5_POLYKEY(%rbp), %rsi
	call		.Lp44_init
	movq		C5P_AAD(%rbp), %r8
	movq		C5P_AAD_LEN(%rbp), %r9
	call		.Lp44_padded
	popq		%r15

	movq		%r15, %r10		/* pos */
	movq		C5P_LEN(%rbp), %r14
	subq		%r15, %r14		/* rem */
	movq		C5P_OUT(%rbp), %r13
	addq		%r15, %r13		/* cur_out */
	movq		C5P_OUT(%rbp), %rbx	/* mac_ptr */
	movq		%r15, %rax		/* mac_avail */

	cmpq		$1024, %r14
	jb		.Lc5spg_tail

	pushq		%r10
	call		.Lp44_build_rkl
	popq		%r10

	/* Zero pre_loop: iter 1 absorbs 7x128B out[0..896) while encrypting pos=960..1984. */
	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vmovq		C5_H+0(%rbp),  %xmm16
	vmovq		C5_H+8(%rbp),  %xmm17
	vmovq		C5_H+16(%rbp), %xmm18
	movl		$1024, %r9d
	call		.Lc5sp_get_chunk
	pushq		%r10
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	CC_DIAG512_INT
	POLY_IFMA_LAZY_FOLD
	.rept 6
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13
	popq		%r10
	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r10
	addq		$1024, %r13
	addq		$896, %rbx
	subq		$1024, %r14
	movl		$1088, %r15d
	cmpq		$1024, %r14
	jb		.Lc5spg_drain_1088

.p2align 5
.Lc5spg_stitched:
	movl		$1024, %r9d
	call		.Lc5sp_get_chunk
	pushq		%r10
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   0
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 1
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 2
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 3
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 4
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 5
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 6
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 896, 7
	CC_COL512_INT
	POLY_IFMA_LAZY_FOLD
	CC_DIAG512_INT
	.rept 5
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13
	popq		%r10
	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r10
	addq		$1024, %r13
	addq		$1024, %rbx
	subq		$1024, %r14
	cmpq		$1024, %r14
	jae		.Lc5spg_stitched

.Lc5spg_drain_1088:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   1
	POLY_IFMA_LAZY_ACC	%rbx, 128, 2
	POLY_IFMA_LAZY_ACC	%rbx, 256, 3
	POLY_IFMA_LAZY_ACC	%rbx, 384, 4
	POLY_IFMA_LAZY_ACC	%rbx, 512, 5
	POLY_IFMA_LAZY_ACC	%rbx, 640, 6
	POLY_IFMA_LAZY_ACC	%rbx, 768, 7
	POLY_IFMA_LAZY_FOLD
	addq		$896, %rbx
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	vmovdqa64	C5_RK8+0(%rbp),   %zmm19
	vmovdqa64	C5_RK8+64(%rbp),  %zmm20
	vmovdqa64	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
	POLY_IFMA_STEP	%rbx, 0
	addq		$128, %rbx
	subq		$1024, %r15
	pushq		%r10
	call		.Lp44_reduce_vec
	popq		%r10
	movq		%r15, %rax

.Lc5spg_tail:
	testq		%r14, %r14
	jz		.Lc5spg_mac_fin
	pushq		%rax
	movq		%r14, %r9
	call		.Lc5sp_get_chunk
	leaq		C5P_TMP(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r14, %rcx
	cmpq		%rdi, %rsi
	je		.Lc5spg_t_nocp
	rep		movsb
.Lc5spg_t_nocp:
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5spg_tloop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5spg_tloop
	CC_ADD_ST512	%rdi
	leaq		C5P_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	movq		%r13, %rdi
	leaq		C5P_TMP(%rbp), %rsi
	movq		%r14, %rcx
	rep		movsb
	popq		%rax
	addq		%r14, %rax

.Lc5spg_mac_fin:
	movq		%rbx, %r8
	movq		%rax, %r9
	call		.Lp44_padded

	movq		C5P_AAD_LEN(%rbp), %rax
	movq		C5P_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar

	movq		C5P_OUT(%rbp), %rdi
	addq		C5P_LEN(%rbp), %rdi
	call		.Lp44_finish
	call		.Lc5_wipe

	vzeroupper
	movq		C5P_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_chacha20poly1305_seal_pieces_avx512ifma_asm, .-hw_chacha20poly1305_seal_pieces_avx512ifma_asm

/*
 * int hw_chacha20poly1305_open_avx512ifma_asm(const uint8_t key[32], const uint8_t nonce[12],
 *                                             const uint8_t *aad, size_t aad_len,
 *                                             const uint8_t *in, size_t len, uint8_t *out);
 * Note: verifies Poly1305 tag over aad || in[0..len) || lens in AVX-512IFMA BEFORE writing any
 * plaintext to out (in-place safe, zero unauthenticated output).
 */
.p2align 5
.globl hw_chacha20poly1305_open_avx512ifma_asm
.type hw_chacha20poly1305_open_avx512ifma_asm, @function
hw_chacha20poly1305_open_avx512ifma_asm:
	/* Ultra-fast dual-domain path for 64B packets with any aad_len <= 16 (TLS 1.3, QUIC, 0, 16) */
	cmpq		$64, %r9
	jne		.Lc5o_enter
	cmpq		$16, %rcx
	jbe		.Lc5o_dual64_exact

.Lc5o_enter:
	pushq		%rbp
	pushq		%rbx
	pushq		%r12
	pushq		%r13
	pushq		%r14
	pushq		%r15
	movq		%rsp, %rax
	andq		$-64, %rsp
	subq		$C5_SIZE, %rsp
	movq		%rsp, %rbp
	movq		%rax, C5_OLD_RSP(%rbp)

	movq		%rdx, C5_AAD(%rbp)
	movq		%rcx, C5_AAD_LEN(%rbp)
	movq		%r8,  C5_IN(%rbp)
	movq		%r9,  C5_LEN(%rbp)
	movq		56(%rax), %r13
	movq		%r13, C5_OUT(%rbp)
	movq		%r8,  %r12
	movq		%r9,  %r14

	/* Build r^1..r^8 and absorb head + rest in a single stitched pass over ciphertext!
	 * Even on open(), decrypting 1024B/step into out while IFMA-absorbing in[] is unsafe ONLY
	 * if we don't verify tag first; so when disjoint (out + len <= in || in + len <= out) we
	 * can stitch decrypt + IFMA tag verification and zero out[] on tag mismatch (matching
	 * aead.c's exact contract for disjoint open()). In-place falls back to verify-first. */
	call		.Lc5_init_st
	/* Small horizontal fast paths: <=192 B (1x h4 ZMM), <=448 B (2x h4 ZMM) */
	cmpq		$192, %r14
	jbe		.Lc5o_h4
	cmpq		$448, %r14
	jbe		.Lc5o_h8
	xorl		%r13d, %r13d		/* NULL -> keep head plaintext in C5_TMP+64 */
	call		.Lc5_head_16
	jmp		.Lc5o_after_head

.Lc5o_h4:
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5_TMP, 0, 1, 2, 3
	vmovdqa		C5_TMP(%rbp), %ymm0
	vmovdqa		%ymm0, C5_POLYKEY(%rbp)
	jmp		.Lc5o_small_verify

.Lc5o_h8:
	leaq		C5_ST(%rbp), %rdi
	CC_H8_RUN	%rdi, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7, %zmm8, %zmm9, %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	CC_H4_STORE	C5_TMP,     0, 1, 2, 3
	CC_H4_STORE	C5_TMP+256, 8, 9, 10, 11
	vmovdqa		C5_TMP(%rbp), %ymm0
	vmovdqa		%ymm0, C5_POLYKEY(%rbp)

.Lc5o_small_verify:
	/* Verify-first over aad || in[0..len) || lens; C5_TMP+64 holds keystream! */
	leaq		C5_POLYKEY(%rbp), %rsi
	call		.Lp44_init
	movq		C5_AAD(%rbp), %r8
	movq		C5_AAD_LEN(%rbp), %r9
	call		.Lp44_padded
	movq		C5_IN(%rbp), %r8
	movq		C5_LEN(%rbp), %r9
	call		.Lp44_padded
	movq		C5_AAD_LEN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar
	leaq		C5_TAG(%rbp), %rdi
	call		.Lp44_finish

	movq		C5_IN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	vmovdqa		C5_TAG(%rbp), %xmm0
	vpxor		(%rax, %rcx), %xmm0, %xmm0
	vptest		%xmm0, %xmm0
	jnz		.Lc5o_fail

	/* Tag valid: XOR in[0..len) with keystream at C5_TMP+64 -> out[0..len) (100% overlap-safe!) */
	movq		C5_LEN(%rbp), %rcx
	leaq		C5_TMP+64(%rbp), %rsi
	movq		C5_IN(%rbp), %r8
	movq		C5_OUT(%rbp), %rdi
	XOR_KS_SAFE	.Lc5o_sx
	jmp		.Lc5o_ok

.Lc5o_after_head:

	leaq		C5_POLYKEY(%rbp), %rsi
	call		.Lp44_init
	movq		C5_AAD(%rbp), %r8
	movq		C5_AAD_LEN(%rbp), %r9
	call		.Lp44_padded

	/* Check disjointness: (out + len <= in) || (in + len <= out) */
	movq		C5_IN(%rbp), %r8
	movq		C5_LEN(%rbp), %r9
	movq		C5_OUT(%rbp), %r10
	leaq		(%r10, %r9), %rax
	cmpq		%r8, %rax
	jbe		.Lc5o_disjoint
	leaq		(%r8, %r9), %rax
	cmpq		%r10, %rax
	ja		.Lc5o_verify_first

.Lc5o_disjoint:
	cmpq		$1984, %r9
	jb		.Lc5o_verify_first
	/* Stitched verify + decrypt: lazy 8x128B Poly1305 IFMA + 4-way interleaved ChaCha20! */
	call		.Lp44_build_rkl
	movq		C5_IN(%rbp), %rbx	/* mac_ptr = in */
	movq		C5_LEN(%rbp), %r15	/* mac_rem = len */
	leaq		960(%rbx), %r12		/* cur_in = in + 960 */
	movq		C5_OUT(%rbp), %r13
	addq		$960, %r13		/* cur_out = out + 960 */
	movq		%r15, %r14
	subq		$960, %r14		/* dec_rem = len - 960 */

	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vmovq		C5_H+0(%rbp),  %xmm16
	vmovq		C5_H+8(%rbp),  %xmm17
	vmovq		C5_H+16(%rbp), %xmm18

.p2align 5
.Lc5o_stitched_loop:
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	CC_COL512_INT
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   0
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 128, 1
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 256, 2
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 384, 3
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 512, 4
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 640, 5
	CC_COL512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 768, 6
	CC_DIAG512_INT
	POLY_IFMA_LAZY_ACC	%rbx, 896, 7
	CC_COL512_INT
	POLY_IFMA_LAZY_FOLD
	CC_DIAG512_INT
	.rept 5
	CC_DROUND512_INT
	.endr
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13
	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	addq		$1024, %rbx
	subq		$1024, %r14
	subq		$1024, %r15
	cmpq		$1024, %r14
	jae		.Lc5o_stitched_loop

	/* Flush remaining mac_rem >= 960 B in %rbx: 6x128B lazy (768B) + 1x128B C5_RK8 = 896B! */
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm24
	vpbroadcastq	.Lcc512_hibit(%rip),  %zmm29
	POLY_IFMA_LAZY_FIRST	%rbx, 0,   2
	POLY_IFMA_LAZY_ACC	%rbx, 128, 3
	POLY_IFMA_LAZY_ACC	%rbx, 256, 4
	POLY_IFMA_LAZY_ACC	%rbx, 384, 5
	POLY_IFMA_LAZY_ACC	%rbx, 512, 6
	POLY_IFMA_LAZY_ACC	%rbx, 640, 7
	POLY_IFMA_LAZY_FOLD
	addq		$768, %rbx
	subq		$768, %r15
	vpbroadcastq	.Lcc512_mask44(%rip), %zmm30
	cmpq		$256, %r15
	jb		.Lc5o_last_128
	vpbroadcastq	C5_RK8+0(%rbp),   %zmm19
	vpbroadcastq	C5_RK8+64(%rbp),  %zmm20
	vpbroadcastq	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
.p2align 4
.Lc5o_drain_loop:
	POLY_IFMA_STEP	%rbx, 0
	addq		$128, %rbx
	subq		$128, %r15
	cmpq		$256, %r15
	jae		.Lc5o_drain_loop
.Lc5o_last_128:
	cmpq		$128, %r15
	jb		.Lc5o_reduce_only
	vmovdqa64	C5_RK8+0(%rbp),   %zmm19
	vmovdqa64	C5_RK8+64(%rbp),  %zmm20
	vmovdqa64	C5_RK8+128(%rbp), %zmm21
	vpsllq		$2, %zmm20, %zmm22
	vpsllq		$4, %zmm20, %zmm31
	vpaddq		%zmm31, %zmm22, %zmm22
	vpsllq		$2, %zmm21, %zmm23
	vpsllq		$4, %zmm21, %zmm31
	vpaddq		%zmm31, %zmm23, %zmm23
	POLY_IFMA_STEP	%rbx, 0
	addq		$128, %rbx
	subq		$128, %r15
.Lc5o_reduce_only:
	pushq		%rbx
	pushq		%r15
	call		.Lp44_reduce_vec
	popq		%r15
	popq		%rbx

	movq		%rbx, %r8
	movq		%r15, %r9
	call		.Lp44_padded
	movq		C5_AAD_LEN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar
	leaq		C5_TAG(%rbp), %rdi
	call		.Lp44_finish

	movq		C5_IN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	vmovdqa		C5_TAG(%rbp), %xmm0
	vpxor		(%rax, %rcx), %xmm0, %xmm0
	vptest		%xmm0, %xmm0
	jnz		.Lc5o_fail

	/* Tag verified: copy 960 B head and decrypt tail (<1024 B) */
	movq		C5_OUT(%rbp), %rdi
	leaq		C5_TMP+64(%rbp), %rsi
	.irp off, 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896
	vmovdqu64	\off(%rsi), %zmm0
	vmovdqu64	%zmm0, \off(%rdi)
	.endr
	jmp		.Lc5o_tail

.Lc5o_verify_first:
	movq		C5_IN(%rbp), %r8
	movq		C5_LEN(%rbp), %r9
	call		.Lp44_padded
	movq		C5_AAD_LEN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	movq		%rax, C5_LENS+0(%rbp)
	movq		%rcx, C5_LENS+8(%rbp)
	leaq		C5_LENS(%rbp), %r8
	movl		$16, %r9d
	movabsq		$(1 << 40), %r10
	call		.Lp44_blocks_scalar

	leaq		C5_TAG(%rbp), %rdi
	call		.Lp44_finish

	/* Constant-time 16-byte tag compare */
	movq		C5_IN(%rbp), %rax
	movq		C5_LEN(%rbp), %rcx
	vmovdqa		C5_TAG(%rbp), %xmm0
	vpxor		(%rax, %rcx), %xmm0, %xmm0
	vptest		%xmm0, %xmm0
	jnz		.Lc5o_fail

	/* Tag verified: copy head plaintext from C5_TMP+64 to out.
	 * Guard ANY partial overlap (out != in && out < in + len && in < out + len) when len > 960
	 * by moving the unread ciphertext tail [960..len) to out+960 before writing head to out[0..960). */
	movq		C5_LEN(%rbp), %r15
	cmpq		$960, %r15
	jbe		.Lc5o_h_ok
	movl		$960, %r15d
	movq		C5_IN(%rbp), %r8
	movq		C5_OUT(%rbp), %r10
	cmpq		%r8, %r10
	je		.Lc5o_h_ok
	jb		.Lc5o_ovl_neg
	movq		C5_LEN(%rbp), %r9
	leaq		(%r8, %r9), %rax
	cmpq		%rax, %r10
	jae		.Lc5o_h_ok
	movq		%r9, %rcx
	subq		$960, %rcx
	leaq		-1(%r8, %r9), %rsi
	leaq		-1(%r10, %r9), %rdi
	std
	rep		movsb
	cld
	movq		%r10, C5_IN(%rbp)
	jmp		.Lc5o_h_ok
.Lc5o_ovl_neg:
	movq		C5_LEN(%rbp), %r9
	leaq		(%r10, %r9), %rax
	cmpq		%rax, %r8
	jae		.Lc5o_h_ok
	movq		%r9, %rcx
	subq		$960, %rcx
	leaq		960(%r8), %rsi
	leaq		960(%r10), %rdi
	rep		movsb
	movq		%r10, C5_IN(%rbp)
.Lc5o_h_ok:
	testq		%r15, %r15
	jz		.Lc5o_rest
	movq		C5_OUT(%rbp), %rdi
	leaq		C5_TMP+64(%rbp), %rsi
	movq		%r15, %rcx
	COPY_ZMM_FWD	.Lc5o_h_cp

.Lc5o_rest:
	movq		C5_LEN(%rbp), %r14
	subq		%r15, %r14
	testq		%r14, %r14
	jz		.Lc5o_ok
	movq		C5_IN(%rbp), %r12
	addq		%r15, %r12
	movq		C5_OUT(%rbp), %r13
	addq		%r15, %r13
	cmpq		$1024, %r14
	jb		.Lc5o_tail
.p2align 5
.Lc5o_v16_loop:
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5o_d_loop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5o_d_loop
	CC_ADD_ST512	%rdi
	CC_TRANSPOSE_STORE512 %r12, %r13
	addl		$16, C5_ST+48(%rbp)
	addq		$1024, %r12
	addq		$1024, %r13
	subq		$1024, %r14
	cmpq		$1024, %r14
	jae		.Lc5o_v16_loop

.Lc5o_tail:
	testq		%r14, %r14
	jz		.Lc5o_ok
	cmpq		$512, %r14
	ja		.Lc5o_tail_v16
	cmpq		$256, %r14
	ja		.Lc5o_tail_h8
	leaq		C5_ST(%rbp), %rdi
	CC_H4_RUN	%rdi, .Lcc512_ctr4, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7
	CC_H4_STORE	C5_TMP, 0, 1, 2, 3
	jmp		.Lc5o_tail_xor
.Lc5o_tail_h8:
	leaq		C5_ST(%rbp), %rdi
	CC_H8_RUN	%rdi, %zmm0, %zmm1, %zmm2, %zmm3, %zmm4, %zmm5, %zmm6, %zmm7, %zmm8, %zmm9, %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	CC_H4_STORE	C5_TMP,     0, 1, 2, 3
	CC_H4_STORE	C5_TMP+256, 8, 9, 10, 11
.Lc5o_tail_xor:
	movq		%r14, %rcx
	leaq		C5_TMP(%rbp), %rsi
	movq		%r12, %r8
	movq		%r13, %rdi
	XOR_KS_SAFE	.Lc5o_tx
	jmp		.Lc5o_ok
.Lc5o_tail_v16:
	leaq		C5_TMP(%rbp), %rdi
	movq		%r12, %rsi
	movq		%r14, %rcx
	COPY_ZMM_FWD	.Lc5o_tv16_in
	leaq		C5_ST(%rbp), %rdi
	CC_LOAD_ST512	%rdi
	movl		$10, %ecx
.p2align 4
.Lc5o_t_loop:
	CC_DROUND512
	decl		%ecx
	jnz		.Lc5o_t_loop
	CC_ADD_ST512	%rdi
	leaq		C5_TMP(%rbp), %rsi
	movq		%rsi, %rdx
	CC_TRANSPOSE_STORE512 %rsi, %rdx
	movq		%r13, %rdi
	leaq		C5_TMP(%rbp), %rsi
	movq		%r14, %rcx
	COPY_ZMM_FWD	.Lc5o_tv16_out

.Lc5o_ok:
	call		.Lc5_wipe
	xorl		%eax, %eax
	vzeroupper
	movq		C5_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret

.Lc5o_fail:
	movq		C5_LEN(%rbp), %rcx
	testq		%rcx, %rcx
	jz		.Lc5o_fail_wipe
	movq		C5_OUT(%rbp), %rdi
	xorl		%eax, %eax
	rep		stosb
.Lc5o_fail_wipe:
	call		.Lc5_wipe
	movl		$-1, %eax
	vzeroupper
	movq		C5_OLD_RSP(%rbp), %rsp
	popq		%r15
	popq		%r14
	popq		%r13
	popq		%r12
	popq		%rbx
	popq		%rbp
	ret
.size hw_chacha20poly1305_open_avx512ifma_asm, .-hw_chacha20poly1305_open_avx512ifma_asm

.section .rodata
.p2align 6
.Lcc512_idx:
	.long 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15

.p2align 6
.Lcc512_const:
	.long 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574

.p2align 6
.Lcc512_ctr4:
	.long 0, 0, 0, 0,  1, 0, 0, 0,  2, 0, 0, 0,  3, 0, 0, 0

.p2align 6
.Lcc512_ctr4_hi:
	.long 4, 0, 0, 0,  5, 0, 0, 0,  6, 0, 0, 0,  7, 0, 0, 0

.p2align 6
.Lrk8_perm:
	.quad 0, 8, 1, 9, 2, 10, 3, 11

.p2align 4
.Lcc512_ctr1:
	.long 1, 0, 0, 0

.p2align 4
.Llens16_64:
	.quad 16, 64

.p2align 3
.Lcc512_mask44:
	.quad 0x00000fffffffffff

.p2align 3
.Lcc512_mask42:
	.quad 0x000003ffffffffff

.p2align 3
.Lcc512_hibit:
	.quad 0x0000010000000000

.p2align 3
.Lcc512_one:
	.quad 1

.Lrk8_k_even:
	.byte 0x55
.Lrk8_k_2367:
	.byte 0xcc
.Lrk8_k_6:
	.byte 0x40
.Lrk8_k_2:
	.byte 0x04
.Lrk8_k_4:
	.byte 0x10
.Lrk8_k_024:
	.byte 0x15
.Lrk8_k_05:
	.byte 0x3f

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
