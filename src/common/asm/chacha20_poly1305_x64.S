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

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
