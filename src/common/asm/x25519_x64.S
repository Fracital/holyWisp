/*
 * src/common/asm/x25519_x64.S - constant-time X25519 (RFC 7748) using x86-64 BMI2 + ADX
 * (mulx, adcx, adox) in 4x64-bit redundant radix-2^64 representation mod 2^256 - 38 (= 2p).
 *
 * Every function is constant-time: zero secret-dependent branches and zero secret-dependent
 * memory indexing. Uses System V AMD64 ABI.
 */
#if defined(__x86_64__) && defined(__linux__)

	.text

/* --------------------------------------------------------------------------
 * Macro: fe25519_reduce_38
 * Folds 512-bit accumulator (r8..r11 = low, r12..r15 = high) modulo 2^256 - 38
 * into r8..r11 in [0, 2^256 - 1]. Clobbers rax, rbx, rdx, r12.
 * -------------------------------------------------------------------------- */
.macro FE25519_REDUCE_38
	movl	$38, %edx
	xorl	%eax, %eax		/* clear CF, OF */
	mulx	%r12, %rax, %rbx
	adcx	%rax, %r8
	adox	%rbx, %r9
	mulx	%r13, %rax, %rbx
	adcx	%rax, %r9
	adox	%rbx, %r10
	mulx	%r14, %rax, %rbx
	adcx	%rax, %r10
	adox	%rbx, %r11
	mulx	%r15, %rax, %r12
	adcx	%rax, %r11
	movl	$0, %eax		/* preserve CF, OF */
	adox	%rax, %r12
	adcx	%rax, %r12		/* r12 in [0, 38] */
	imulq	$38, %r12, %r12		/* r12 in [0, 1444] */
	addq	%r12, %r8
	adcq	$0, %r9
	adcq	$0, %r10
	adcq	$0, %r11
	cmovc	%rdx, %rax		/* rax = CF ? 38 : 0 (rdx == 38, rax == 0) */
	addq	%rax, %r8		/* r8 < 1444 when CF == 1, so no carry into r9 */
.endm

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_mul_core
 * Inputs: rdi = out[4], rsi = a[4], rcx = b[4] (may alias freely)
 * Clobbers: rax, rbx, rdx, r8..r15
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_mul_core:
	/* j = 0: a * b[0] -> r8..r12 */
	movq	0(%rcx), %rdx
	mulx	0(%rsi), %r8, %r9
	mulx	8(%rsi), %rax, %r10
	addq	%rax, %r9
	mulx	16(%rsi), %rax, %r11
	adcq	%rax, %r10
	mulx	24(%rsi), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12

	/* j = 1: a * b[1] -> r9..r13 */
	movq	8(%rcx), %rdx
	xorl	%eax, %eax
	mulx	0(%rsi), %rax, %rbx
	adcx	%rax, %r9
	adox	%rbx, %r10
	mulx	8(%rsi), %rax, %rbx
	adcx	%rax, %r10
	adox	%rbx, %r11
	mulx	16(%rsi), %rax, %rbx
	adcx	%rax, %r11
	adox	%rbx, %r12
	mulx	24(%rsi), %rax, %r13
	adcx	%rax, %r12
	movl	$0, %eax
	adox	%rax, %r13
	adcx	%rax, %r13

	/* j = 2: a * b[2] -> r10..r14 */
	movq	16(%rcx), %rdx
	xorl	%eax, %eax
	mulx	0(%rsi), %rax, %rbx
	adcx	%rax, %r10
	adox	%rbx, %r11
	mulx	8(%rsi), %rax, %rbx
	adcx	%rax, %r11
	adox	%rbx, %r12
	mulx	16(%rsi), %rax, %rbx
	adcx	%rax, %r12
	adox	%rbx, %r13
	mulx	24(%rsi), %rax, %r14
	adcx	%rax, %r13
	movl	$0, %eax
	adox	%rax, %r14
	adcx	%rax, %r14

	/* j = 3: a * b[3] -> r11..r15 */
	movq	24(%rcx), %rdx
	xorl	%eax, %eax
	mulx	0(%rsi), %rax, %rbx
	adcx	%rax, %r11
	adox	%rbx, %r12
	mulx	8(%rsi), %rax, %rbx
	adcx	%rax, %r12
	adox	%rbx, %r13
	mulx	16(%rsi), %rax, %rbx
	adcx	%rax, %r13
	adox	%rbx, %r14
	mulx	24(%rsi), %rax, %r15
	adcx	%rax, %r14
	movl	$0, %eax
	adox	%rax, %r15
	adcx	%rax, %r15

	FE25519_REDUCE_38

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_sqr_core
 * Inputs: rdi = out[4], rsi = a[4] (may alias freely)
 * Clobbers: rax, rbx, rcx, rdx, r8..r15
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_sqr_core:
	/* Off-diagonal products: a0*a1, a0*a2, a0*a3 */
	movq	0(%rsi), %rdx
	mulx	8(%rsi), %r9, %r10
	mulx	16(%rsi), %rax, %r11
	addq	%rax, %r10
	mulx	24(%rsi), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12

	/* a1*a2, a1*a3 */
	movq	8(%rsi), %rdx
	xorl	%eax, %eax
	mulx	16(%rsi), %rax, %rbx
	adcx	%rax, %r11
	adox	%rbx, %r12
	mulx	24(%rsi), %rax, %r13
	adcx	%rax, %r12
	movl	$0, %eax
	adox	%rax, %r13
	adcx	%rax, %r13

	/* a2*a3 */
	movq	16(%rsi), %rdx
	mulx	24(%rsi), %rax, %r14
	addq	%rax, %r13
	adcq	$0, %r14

	/* Double off-diagonal terms (r9..r14 << 1 -> r9..r15) */
	xorl	%r15d, %r15d
	addq	%r9, %r9
	adcq	%r10, %r10
	adcq	%r11, %r11
	adcq	%r12, %r12
	adcq	%r13, %r13
	adcq	%r14, %r14
	adcq	$0, %r15

	/* Add diagonal squares: single uninterrupted CF chain (mulx preserves CF) */
	movq	0(%rsi), %rdx
	mulx	%rdx, %r8, %rax
	movq	8(%rsi), %rdx
	mulx	%rdx, %rbx, %rcx
	addq	%rax, %r9
	adcq	%rbx, %r10
	adcq	%rcx, %r11
	movq	16(%rsi), %rdx
	mulx	%rdx, %rax, %rbx
	adcq	%rax, %r12
	adcq	%rbx, %r13
	movq	24(%rsi), %rdx
	mulx	%rdx, %rax, %rbx
	adcq	%rax, %r14
	adcq	%rbx, %r15

	FE25519_REDUCE_38

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_sqr_n_core
 * Register-resident repeated squaring: keeps (a0..a3) in (rsi, rdi, rbp, rcx)
 * across all iterations to eliminate store-to-load forwarding stalls.
 * Inputs: rdi = out[4], rsi = a[4], ecx = count (>= 1)
 * Clobbers: rax, rbx, rcx, rdx, r8..r15, rsi, rdi, rbp
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_sqr_n_core:
	subq	$16, %rsp
	movl	%ecx, 0(%rsp)
	movq	%rdi, 8(%rsp)

	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11

	.p2align 4
1:
	movq	%r8, %rsi		/* a0 */
	movq	%r9, %rdi		/* a1 */
	movq	%r10, %rbp		/* a2 */
	movq	%r11, %rcx		/* a3 */

	/* Off-diagonal products: a0*a1, a0*a2, a0*a3 */
	movq	%rsi, %rdx
	mulx	%rdi, %r9, %r10
	mulx	%rbp, %rax, %r11
	addq	%rax, %r10
	mulx	%rcx, %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12

	/* a1*a2, a1*a3 */
	movq	%rdi, %rdx
	xorl	%eax, %eax
	mulx	%rbp, %rax, %rbx
	adcx	%rax, %r11
	adox	%rbx, %r12
	mulx	%rcx, %rax, %r13
	adcx	%rax, %r12
	movl	$0, %eax
	adox	%rax, %r13
	adcx	%rax, %r13

	/* a2*a3 */
	movq	%rbp, %rdx
	mulx	%rcx, %rax, %r14
	addq	%rax, %r13
	adcq	$0, %r14

	/* Double off-diagonal terms (r9..r14 << 1 -> r9..r15) */
	xorl	%r15d, %r15d
	addq	%r9, %r9
	adcq	%r10, %r10
	adcq	%r11, %r11
	adcq	%r12, %r12
	adcq	%r13, %r13
	adcq	%r14, %r14
	adcq	$0, %r15

	/* Add diagonal squares: single uninterrupted CF chain */
	movq	%rsi, %rdx
	mulx	%rdx, %r8, %rax
	movq	%rdi, %rdx
	mulx	%rdx, %rbx, %rsi
	addq	%rax, %r9
	adcq	%rbx, %r10
	adcq	%rsi, %r11
	movq	%rbp, %rdx
	mulx	%rdx, %rax, %rbx
	adcq	%rax, %r12
	adcq	%rbx, %r13
	movq	%rcx, %rdx
	mulx	%rdx, %rax, %rbx
	adcq	%rax, %r14
	adcq	%rbx, %r15

	FE25519_REDUCE_38

	decl	0(%rsp)
	jnz	1b

	movq	8(%rsp), %rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	addq	$16, %rsp
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_add_core
 * out = (a + b) mod (2^256 - 38)
 * Inputs: rdi = out[4], rsi = a[4], rcx = b[4]
 * Clobbers: rax, rdx, r8..r11
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_add_core:
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	addq	0(%rcx), %r8
	adcq	8(%rcx), %r9
	adcq	16(%rcx), %r10
	adcq	24(%rcx), %r11
	movl	$38, %edx
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %r8
	adcq	$0, %r9
	adcq	$0, %r10
	adcq	$0, %r11
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %r8
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_sub_core
 * out = (a - b) mod (2^256 - 38)
 * Inputs: rdi = out[4], rsi = a[4], rcx = b[4]
 * Clobbers: rax, rdx, r8..r11
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_sub_core:
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	subq	0(%rcx), %r8
	sbbq	8(%rcx), %r9
	sbbq	16(%rcx), %r10
	sbbq	24(%rcx), %r11
	movl	$38, %edx
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r8
	sbbq	$0, %r9
	sbbq	$0, %r10
	sbbq	$0, %r11
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r8
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lfe25519_mul121666_core
 * out = (a * 121666) mod (2^256 - 38)
 * Inputs: rdi = out[4], rsi = a[4]
 * Clobbers: rax, rdx, r8..r12
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lfe25519_mul121666_core:
	movl	$121666, %edx
	mulx	0(%rsi), %r8, %r9
	mulx	8(%rsi), %rax, %r10
	addq	%rax, %r9
	mulx	16(%rsi), %rax, %r11
	adcq	%rax, %r10
	mulx	24(%rsi), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12
	imulq	$38, %r12, %r12		/* <= 121665 * 38 = 4623270 */
	movl	$38, %edx
	xorl	%eax, %eax
	addq	%r12, %r8
	adcq	$0, %r9
	adcq	$0, %r10
	adcq	$0, %r11
	cmovc	%rdx, %rax
	addq	%rax, %r8		/* r8 < 4623270 when CF == 1, cannot carry */
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Exported: hw_fe25519_mul_bmi2(uint64_t r[4], const uint64_t a[4], const uint64_t b[4])
 * -------------------------------------------------------------------------- */
	.globl	hw_fe25519_mul_bmi2
	.type	hw_fe25519_mul_bmi2, @function
	.p2align 4
hw_fe25519_mul_bmi2:
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rdx, %rcx
	call	.Lfe25519_mul_core
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	ret
	.size	hw_fe25519_mul_bmi2, .-hw_fe25519_mul_bmi2

/* --------------------------------------------------------------------------
 * Exported: hw_fe25519_sqr_bmi2(uint64_t r[4], const uint64_t a[4])
 * -------------------------------------------------------------------------- */
	.globl	hw_fe25519_sqr_bmi2
	.type	hw_fe25519_sqr_bmi2, @function
	.p2align 4
hw_fe25519_sqr_bmi2:
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	call	.Lfe25519_sqr_core
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	ret
	.size	hw_fe25519_sqr_bmi2, .-hw_fe25519_sqr_bmi2

/* --------------------------------------------------------------------------
 * Exported: hw_fe25519_mul121666_bmi2(uint64_t r[4], const uint64_t a[4])
 * -------------------------------------------------------------------------- */
	.globl	hw_fe25519_mul121666_bmi2
	.type	hw_fe25519_mul121666_bmi2, @function
	.p2align 4
hw_fe25519_mul121666_bmi2:
	pushq	%r12
	call	.Lfe25519_mul121666_core
	popq	%r12
	ret
	.size	hw_fe25519_mul121666_bmi2, .-hw_fe25519_mul121666_bmi2

/* --------------------------------------------------------------------------
 * Exported: hw_fe25519_cswap_bmi2(uint64_t a[4], uint64_t b[4], uint64_t swap)
 * Swaps a and b when swap != 0, branchlessly.
 * -------------------------------------------------------------------------- */
	.globl	hw_fe25519_cswap_bmi2
	.type	hw_fe25519_cswap_bmi2, @function
	.p2align 4
hw_fe25519_cswap_bmi2:
	negq	%rdx			/* CF = (swap != 0) */
	sbbq	%rcx, %rcx		/* rcx = swap ? -1 : 0 */
	movq	0(%rdi), %r8
	movq	0(%rsi), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, 0(%rdi)
	movq	%r9, 0(%rsi)
	movq	8(%rdi), %r8
	movq	8(%rsi), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, 8(%rdi)
	movq	%r9, 8(%rsi)
	movq	16(%rdi), %r8
	movq	16(%rsi), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, 16(%rdi)
	movq	%r9, 16(%rsi)
	movq	24(%rdi), %r8
	movq	24(%rsi), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, 24(%rdi)
	movq	%r9, 24(%rsi)
	ret
	.size	hw_fe25519_cswap_bmi2, .-hw_fe25519_cswap_bmi2

/* --------------------------------------------------------------------------
 * Exported: hw_x25519_bmi2(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
 * Returns 0 on success, -1 if output is all-zero (small-order point).
 * Stack layout (all 32-byte field elements, zeroed before return):
 *   0:   k[32]   (clamped scalar)
 *   32:  x1[32]
 *   64:  x2[32]
 *   96:  z2[32]
 *   128: x3[32]
 *   160: z3[32]
 *   192: a[32]
 *   224: aa[32]
 *   256: b[32]
 *   288: bb[32]
 *   320: e[32]
 *   352: c[32]
 *   384: d[32]
 *   416: da[32]
 *   448: cb[32]
 *   480: t[32]
 *   512: out_ptr (saved rdi)
 *   520: loop_i  (254 downto 0)
 *   528: swap    (0 or 1)
 * -------------------------------------------------------------------------- */
	.equ	ST_K,    0
	.equ	ST_X1,   32
	.equ	ST_X2,   64
	.equ	ST_Z2,   96
	.equ	ST_X3,   128
	.equ	ST_Z3,   160
	.equ	ST_A,    192
	.equ	ST_AA,   224
	.equ	ST_B,    256
	.equ	ST_BB,   288
	.equ	ST_E,    320
	.equ	ST_C,    352
	.equ	ST_D,    384
	.equ	ST_DA,   416
	.equ	ST_CB,   448
	.equ	ST_T,    480
	.equ	ST_OUT,  512
	.equ	ST_I,    520
	.equ	ST_SWAP, 528
	.equ	ST_SIZE, 544

	.globl	hw_x25519_bmi2
	.type	hw_x25519_bmi2, @function
	.p2align 4
hw_x25519_bmi2:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$ST_SIZE, %rsp

	movq	%rdi, ST_OUT(%rsp)

	/* Copy and clamp scalar k */
	movq	0(%rsi), %rax
	andq	$~7, %rax		/* k[0] &= 248 */
	movq	%rax, ST_K+0(%rsp)
	movq	8(%rsi), %rax
	movq	%rax, ST_K+8(%rsp)
	movq	16(%rsi), %rax
	movq	%rax, ST_K+16(%rsp)
	movq	24(%rsi), %rax
	movq	$0x7fffffffffffffff, %rcx
	andq	%rcx, %rax		/* k[31] &= 127 */
	movq	$0x4000000000000000, %rcx
	orq	%rcx, %rax		/* k[31] |= 64 */
	movq	%rax, ST_K+24(%rsp)

	/* Load point u into x1 and x3, masking bit 255 */
	movq	0(%rdx), %r8
	movq	8(%rdx), %r9
	movq	16(%rdx), %r10
	movq	24(%rdx), %r11
	movq	$0x7fffffffffffffff, %rcx
	andq	%rcx, %r11
	movq	%r8, ST_X1+0(%rsp)
	movq	%r9, ST_X1+8(%rsp)
	movq	%r10, ST_X1+16(%rsp)
	movq	%r11, ST_X1+24(%rsp)
	movq	%r8, ST_X3+0(%rsp)
	movq	%r9, ST_X3+8(%rsp)
	movq	%r10, ST_X3+16(%rsp)
	movq	%r11, ST_X3+24(%rsp)

	/* x2 = 1, z2 = 0, z3 = 1 */
	xorl	%eax, %eax
	movq	$1, ST_X2+0(%rsp)
	movq	%rax, ST_X2+8(%rsp)
	movq	%rax, ST_X2+16(%rsp)
	movq	%rax, ST_X2+24(%rsp)
	movq	%rax, ST_Z2+0(%rsp)
	movq	%rax, ST_Z2+8(%rsp)
	movq	%rax, ST_Z2+16(%rsp)
	movq	%rax, ST_Z2+24(%rsp)
	movq	$1, ST_Z3+0(%rsp)
	movq	%rax, ST_Z3+8(%rsp)
	movq	%rax, ST_Z3+16(%rsp)
	movq	%rax, ST_Z3+24(%rsp)

	movq	$254, ST_I(%rsp)
	movq	%rax, ST_SWAP(%rsp)

	.p2align 4
.Lladder_loop:
	movq	ST_I(%rsp), %rcx
	movq	%rcx, %rax
	shrq	$3, %rax
	movzbl	ST_K(%rsp, %rax, 1), %eax
	andl	$7, %ecx
	shrl	%cl, %eax
	andl	$1, %eax

	movq	ST_SWAP(%rsp), %rdx
	xorq	%rax, %rdx		/* swap ^= bit */
	movq	%rax, ST_SWAP(%rsp)	/* swap = bit */
	testq	%rdx, %rdx		/* ZF = (swap == 0); preserved across mov/store */

	/* Fused cswap + A = x2 + z2, B = x2 - z2 (no writeback of swapped x2/z2/x3/z3!) */
	/* First swap (x2, x3) into (r8..r11, r12..r15) */
	movq	ST_X2+0(%rsp), %r8
	movq	ST_X3+0(%rsp), %rax
	movq	%r8, %rbx
	cmovnzq	%rax, %r8
	cmovnzq	%rbx, %rax
	movq	%rax, ST_C+0(%rsp)	/* swapped x3 */

	movq	ST_X2+8(%rsp), %r9
	movq	ST_X3+8(%rsp), %rax
	movq	%r9, %rbx
	cmovnzq	%rax, %r9
	cmovnzq	%rbx, %rax
	movq	%rax, ST_C+8(%rsp)

	movq	ST_X2+16(%rsp), %r10
	movq	ST_X3+16(%rsp), %rax
	movq	%r10, %rbx
	cmovnzq	%rax, %r10
	cmovnzq	%rbx, %rax
	movq	%rax, ST_C+16(%rsp)

	movq	ST_X2+24(%rsp), %r11
	movq	ST_X3+24(%rsp), %rax
	movq	%r11, %rbx
	cmovnzq	%rax, %r11
	cmovnzq	%rbx, %rax
	movq	%rax, ST_C+24(%rsp)

	/* Swap (z2, z3) into (r12..r15, ST_D) */
	movq	ST_Z2+0(%rsp), %r12
	movq	ST_Z3+0(%rsp), %rax
	movq	%r12, %rbx
	cmovnzq	%rax, %r12
	cmovnzq	%rbx, %rax
	movq	%rax, ST_D+0(%rsp)	/* swapped z3 */

	movq	ST_Z2+8(%rsp), %r13
	movq	ST_Z3+8(%rsp), %rax
	movq	%r13, %rbx
	cmovnzq	%rax, %r13
	cmovnzq	%rbx, %rax
	movq	%rax, ST_D+8(%rsp)

	movq	ST_Z2+16(%rsp), %r14
	movq	ST_Z3+16(%rsp), %rax
	movq	%r14, %rbx
	cmovnzq	%rax, %r14
	cmovnzq	%rbx, %rax
	movq	%rax, ST_D+16(%rsp)

	movq	ST_Z2+24(%rsp), %r15
	movq	ST_Z3+24(%rsp), %rax
	movq	%r15, %rbx
	cmovnzq	%rax, %r15
	cmovnzq	%rbx, %rax
	movq	%rax, ST_D+24(%rsp)

	/* Inline A = x2 + z2 -> ST_A */
	movq	%r8, %rax
	movq	%r9, %rbx
	movq	%r10, %rcx
	movq	%r11, %rdi
	addq	%r12, %rax
	adcq	%r13, %rbx
	adcq	%r14, %rcx
	adcq	%r15, %rdi
	movl	$38, %edx
	movl	$0, %esi
	cmovc	%rdx, %rsi
	addq	%rsi, %rax
	adcq	$0, %rbx
	adcq	$0, %rcx
	adcq	$0, %rdi
	movl	$0, %esi
	cmovc	%rdx, %rsi
	addq	%rsi, %rax
	movq	%rax, ST_A+0(%rsp)
	movq	%rbx, ST_A+8(%rsp)
	movq	%rcx, ST_A+16(%rsp)
	movq	%rdi, ST_A+24(%rsp)

	/* Inline B = x2 - z2 -> ST_B */
	subq	%r12, %r8
	sbbq	%r13, %r9
	sbbq	%r14, %r10
	sbbq	%r15, %r11
	movl	$0, %esi
	cmovc	%rdx, %rsi
	subq	%rsi, %r8
	sbbq	$0, %r9
	sbbq	$0, %r10
	sbbq	$0, %r11
	movl	$0, %esi
	cmovc	%rdx, %rsi
	subq	%rsi, %r8
	movq	%r8, ST_B+0(%rsp)
	movq	%r9, ST_B+8(%rsp)
	movq	%r10, ST_B+16(%rsp)
	movq	%r11, ST_B+24(%rsp)

	/* Load swapped x3 (ST_C) and z3 (ST_D), inline C = x3+z3, D = x3-z3 */
	movq	ST_C+0(%rsp), %r8
	movq	ST_C+8(%rsp), %r9
	movq	ST_C+16(%rsp), %r10
	movq	ST_C+24(%rsp), %r11
	movq	ST_D+0(%rsp), %r12
	movq	ST_D+8(%rsp), %r13
	movq	ST_D+16(%rsp), %r14
	movq	ST_D+24(%rsp), %r15

	movq	%r8, %rax
	movq	%r9, %rbx
	movq	%r10, %rcx
	movq	%r11, %rdi
	addq	%r12, %rax
	adcq	%r13, %rbx
	adcq	%r14, %rcx
	adcq	%r15, %rdi
	movl	$0, %esi
	cmovc	%rdx, %rsi
	addq	%rsi, %rax
	adcq	$0, %rbx
	adcq	$0, %rcx
	adcq	$0, %rdi
	movl	$0, %esi
	cmovc	%rdx, %rsi
	addq	%rsi, %rax
	movq	%rax, ST_C+0(%rsp)
	movq	%rbx, ST_C+8(%rsp)
	movq	%rcx, ST_C+16(%rsp)
	movq	%rdi, ST_C+24(%rsp)

	subq	%r12, %r8
	sbbq	%r13, %r9
	sbbq	%r14, %r10
	sbbq	%r15, %r11
	movl	$0, %esi
	cmovc	%rdx, %rsi
	subq	%rsi, %r8
	sbbq	$0, %r9
	sbbq	$0, %r10
	sbbq	$0, %r11
	movl	$0, %esi
	cmovc	%rdx, %rsi
	subq	%rsi, %r8
	movq	%r8, ST_D+0(%rsp)
	movq	%r9, ST_D+8(%rsp)
	movq	%r10, ST_D+16(%rsp)
	movq	%r11, ST_D+24(%rsp)

	/* AA = A^2 */
	leaq	ST_AA(%rsp), %rdi
	leaq	ST_A(%rsp), %rsi
	call	.Lfe25519_sqr_core

	/* BB = B^2 (result left in r8..r11!) */
	leaq	ST_BB(%rsp), %rdi
	leaq	ST_B(%rsp), %rsi
	call	.Lfe25519_sqr_core

	/* Inline E = AA - BB directly while BB is in r8..r11 */
	movq	ST_AA+0(%rsp), %r12
	movq	ST_AA+8(%rsp), %r13
	movq	ST_AA+16(%rsp), %r14
	movq	ST_AA+24(%rsp), %r15
	subq	%r8, %r12
	sbbq	%r9, %r13
	sbbq	%r10, %r14
	sbbq	%r11, %r15
	movl	$38, %edx
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r12
	sbbq	$0, %r13
	sbbq	$0, %r14
	sbbq	$0, %r15
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r12
	movq	%r12, ST_E+0(%rsp)
	movq	%r13, ST_E+8(%rsp)
	movq	%r14, ST_E+16(%rsp)
	movq	%r15, ST_E+24(%rsp)

	/* Inline t = 121666 * E + BB while E is in r12..r15 and BB in r8..r11! */
	movl	$121666, %edx
	mulx	%r12, %rcx, %rbx
	mulx	%r13, %rax, %rsi
	addq	%rax, %rbx
	mulx	%r14, %rax, %rdi
	adcq	%rax, %rsi
	mulx	%r15, %rax, %r12
	adcq	%rax, %rdi
	adcq	$0, %r12
	imulq	$38, %r12, %r12
	movl	$38, %edx
	xorl	%eax, %eax
	addq	%r12, %rcx
	adcq	$0, %rbx
	adcq	$0, %rsi
	adcq	$0, %rdi
	cmovc	%rdx, %rax
	addq	%rax, %rcx
	/* t += BB (r8..r11) */
	addq	%r8, %rcx
	adcq	%r9, %rbx
	adcq	%r10, %rsi
	adcq	%r11, %rdi
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %rcx
	adcq	$0, %rbx
	adcq	$0, %rsi
	adcq	$0, %rdi
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %rcx
	movq	%rcx, ST_T+0(%rsp)
	movq	%rbx, ST_T+8(%rsp)
	movq	%rsi, ST_T+16(%rsp)
	movq	%rdi, ST_T+24(%rsp)

	/* z2 = E * t (reuses ST_T, does not touch AA/BB!) */
	leaq	ST_Z2(%rsp), %rdi
	leaq	ST_E(%rsp), %rsi
	leaq	ST_T(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* x2 = AA * BB */
	leaq	ST_X2(%rsp), %rdi
	leaq	ST_AA(%rsp), %rsi
	leaq	ST_BB(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* DA = D * A */
	leaq	ST_DA(%rsp), %rdi
	leaq	ST_D(%rsp), %rsi
	leaq	ST_A(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* CB = C * B (result left in r8..r11!) */
	leaq	ST_CB(%rsp), %rdi
	leaq	ST_C(%rsp), %rsi
	leaq	ST_B(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* Inline t = DA + CB -> ST_T and d = DA - CB -> ST_CB (single load of DA, CB already in r8..r11) */
	movq	ST_DA+0(%rsp), %r12
	movq	ST_DA+8(%rsp), %r13
	movq	ST_DA+16(%rsp), %r14
	movq	ST_DA+24(%rsp), %r15

	movq	%r12, %rcx
	movq	%r13, %rbx
	movq	%r14, %rsi
	movq	%r15, %rdi
	addq	%r8, %rcx
	adcq	%r9, %rbx
	adcq	%r10, %rsi
	adcq	%r11, %rdi
	movl	$38, %edx
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %rcx
	adcq	$0, %rbx
	adcq	$0, %rsi
	adcq	$0, %rdi
	movl	$0, %eax
	cmovc	%rdx, %rax
	addq	%rax, %rcx
	movq	%rcx, ST_T+0(%rsp)
	movq	%rbx, ST_T+8(%rsp)
	movq	%rsi, ST_T+16(%rsp)
	movq	%rdi, ST_T+24(%rsp)

	subq	%r8, %r12
	sbbq	%r9, %r13
	sbbq	%r10, %r14
	sbbq	%r11, %r15
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r12
	sbbq	$0, %r13
	sbbq	$0, %r14
	sbbq	$0, %r15
	movl	$0, %eax
	cmovc	%rdx, %rax
	subq	%rax, %r12
	movq	%r12, ST_CB+0(%rsp)
	movq	%r13, ST_CB+8(%rsp)
	movq	%r14, ST_CB+16(%rsp)
	movq	%r15, ST_CB+24(%rsp)

	/* x3 = (DA + CB)^2 */
	leaq	ST_X3(%rsp), %rdi
	leaq	ST_T(%rsp), %rsi
	call	.Lfe25519_sqr_core

	/* t = (DA - CB)^2; z3 = x1 * t */
	leaq	ST_T(%rsp), %rdi
	leaq	ST_CB(%rsp), %rsi
	call	.Lfe25519_sqr_core
	leaq	ST_Z3(%rsp), %rdi
	leaq	ST_X1(%rsp), %rsi
	leaq	ST_T(%rsp), %rcx
	call	.Lfe25519_mul_core

	decq	ST_I(%rsp)
	jns	.Lladder_loop

	/* Final cswap(x2, x3, swap) and cswap(z2, z3, swap) */
	movq	ST_SWAP(%rsp), %rdx
	negq	%rdx
	sbbq	%rcx, %rcx
	.irp	OFF, 0, 8, 16, 24
	movq	ST_X2+\OFF(%rsp), %r8
	movq	ST_X3+\OFF(%rsp), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, ST_X2+\OFF(%rsp)
	movq	%r9, ST_X3+\OFF(%rsp)

	movq	ST_Z2+\OFF(%rsp), %r8
	movq	ST_Z3+\OFF(%rsp), %r9
	movq	%r8, %rax
	xorq	%r9, %rax
	andq	%rcx, %rax
	xorq	%rax, %r8
	xorq	%rax, %r9
	movq	%r8, ST_Z2+\OFF(%rsp)
	movq	%r9, ST_Z3+\OFF(%rsp)
	.endr

	/* Invert z2: z2^(2^255 - 21) using slots:
	 *   z2  = ST_Z2 (input z)
	 *   z_2 = ST_A
	 *   z_9 = ST_B
	 *   z11 = ST_C
	 *   a   = ST_D
	 *   b   = ST_DA
	 *   c   = ST_CB
	 */
	leaq	ST_A(%rsp), %rdi	/* z_2 = z^2 */
	leaq	ST_Z2(%rsp), %rsi
	call	.Lfe25519_sqr_core

	leaq	ST_D(%rsp), %rdi	/* a = z^8 */
	leaq	ST_A(%rsp), %rsi
	movl	$2, %ecx
	call	.Lfe25519_sqr_n_core

	leaq	ST_B(%rsp), %rdi	/* z_9 = z^9 */
	leaq	ST_D(%rsp), %rsi
	leaq	ST_Z2(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_C(%rsp), %rdi	/* z11 = z^11 */
	leaq	ST_B(%rsp), %rsi
	leaq	ST_A(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_D(%rsp), %rdi	/* a = z^22 */
	leaq	ST_C(%rsp), %rsi
	call	.Lfe25519_sqr_core

	leaq	ST_D(%rsp), %rdi	/* a = z^(2^5 - 1) */
	leaq	ST_D(%rsp), %rsi
	leaq	ST_B(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_DA(%rsp), %rdi	/* b = a^(2^5) */
	leaq	ST_D(%rsp), %rsi
	movl	$5, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_DA(%rsp), %rdi	/* b = z^(2^10 - 1) */
	leaq	ST_DA(%rsp), %rsi
	leaq	ST_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_CB(%rsp), %rdi	/* c = b^(2^10) */
	leaq	ST_DA(%rsp), %rsi
	movl	$10, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_CB(%rsp), %rdi	/* c = z^(2^20 - 1) */
	leaq	ST_CB(%rsp), %rsi
	leaq	ST_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_D(%rsp), %rdi	/* a = c^(2^20) */
	leaq	ST_CB(%rsp), %rsi
	movl	$20, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_D(%rsp), %rdi	/* a = z^(2^40 - 1) */
	leaq	ST_D(%rsp), %rsi
	leaq	ST_CB(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_D(%rsp), %rdi	/* a = a^(2^10) */
	leaq	ST_D(%rsp), %rsi
	movl	$10, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_D(%rsp), %rdi	/* a = z^(2^50 - 1) */
	leaq	ST_D(%rsp), %rsi
	leaq	ST_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_DA(%rsp), %rdi	/* b = a^(2^50) */
	leaq	ST_D(%rsp), %rsi
	movl	$50, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_DA(%rsp), %rdi	/* b = z^(2^100 - 1) */
	leaq	ST_DA(%rsp), %rsi
	leaq	ST_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_CB(%rsp), %rdi	/* c = b^(2^100) */
	leaq	ST_DA(%rsp), %rsi
	movl	$100, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_CB(%rsp), %rdi	/* c = z^(2^200 - 1) */
	leaq	ST_CB(%rsp), %rsi
	leaq	ST_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_CB(%rsp), %rdi	/* c = c^(2^50) */
	leaq	ST_CB(%rsp), %rsi
	movl	$50, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_CB(%rsp), %rdi	/* c = z^(2^250 - 1) */
	leaq	ST_CB(%rsp), %rsi
	leaq	ST_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	ST_CB(%rsp), %rdi	/* c = c^(2^5) = z^(2^255 - 32) */
	leaq	ST_CB(%rsp), %rsi
	movl	$5, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	ST_Z2(%rsp), %rdi	/* z2 = c * z11 = z^(2^255 - 21) */
	leaq	ST_CB(%rsp), %rsi
	leaq	ST_C(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* x2 = x2 * z2 */
	leaq	ST_X2(%rsp), %rdi
	leaq	ST_X2(%rsp), %rsi
	leaq	ST_Z2(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* Canonical reduction mod p = 2^255 - 19, constant-time:
	 * 1) b = r11 >> 63; r11 &= 0x7fffffffffffffff; r += 19 * b  -> [0, 2^255 + 18]
	 * 2) t = r + 19; sel = (t3 >> 63); t3 &= 0x7fffffffffffffff; out = sel ? t : r
	 */
	movq	ST_X2+0(%rsp), %r8
	movq	ST_X2+8(%rsp), %r9
	movq	ST_X2+16(%rsp), %r10
	movq	ST_X2+24(%rsp), %r11

	movq	%r11, %rax
	shrq	$63, %rax
	movq	$0x7fffffffffffffff, %rcx
	andq	%rcx, %r11
	imulq	$19, %rax, %rax
	addq	%rax, %r8
	adcq	$0, %r9
	adcq	$0, %r10
	adcq	$0, %r11

	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %r14
	movq	%r11, %r15
	addq	$19, %r12
	adcq	$0, %r13
	adcq	$0, %r14
	adcq	$0, %r15
	movq	%r15, %rax
	andq	%rcx, %rax
	testq	%r15, %r15		/* SF = bit 63 of r15 (1 iff r >= p) */
	cmovsq	%r12, %r8
	cmovsq	%r13, %r9
	cmovsq	%r14, %r10
	cmovsq	%rax, %r11

	movq	ST_OUT(%rsp), %rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)

	/* Check all-zero output */
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	negq	%rax			/* CF = (out != 0) */
	sbbq	%rax, %rax		/* -1 if non-zero, 0 if zero */
	notq	%rax			/*  0 if non-zero, -1 if zero */
	movl	%eax, %ebx		/* return value in ebx across wipe */

	/* Wipe stack workspace (ST_SIZE bytes) */
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(ST_SIZE / 8), %ecx
	rep stosq

	movl	%ebx, %eax
	addq	$ST_SIZE, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size	hw_x25519_bmi2, .-hw_x25519_bmi2

#endif /* __x86_64__ && __linux__ */

.section .note.GNU-stack,"",@progbits
