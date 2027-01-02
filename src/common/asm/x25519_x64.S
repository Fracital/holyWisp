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

/* ==========================================================================
 * AVX-512 IFMA + VL 4-way parallel X25519 Montgomery ladder (radix 2^51).
 *
 * State packed across 4 qword lanes of five YMM registers:
 *   lane 0 = x2, lane 1 = z2, lane 2 = x3, lane 3 = z3.
 * Round 1 computes [AA, BB, DA, CB] = [A, B, D, C] * [A, B, A, B] in parallel.
 * Round 2 computes [x2, x3, t3, z2] = [AA, t1, t2, E] * [BB, t1, t2, t4].
 * Round 3 computes z3 = x1 * t3 in a single 5-lane ZMM pass (18 IFMA ops).
 * Final inversion reuses the register-resident BMI2+ADX fe25519 core.
 *
 * Constant-time: zero secret-dependent branches or memory indexing.
 * Always executes vzeroupper before returning.
 * ========================================================================== */

.macro FE51_MUL19_YMM dst, src, tmp
	vpsllq	$4, \src, \tmp
	vpaddq	\src, \tmp, \tmp
	vpsllq	$1, \src, \dst
	vpaddq	\tmp, \dst, \dst
.endm

/* Parallel carry across 5 limbs in ymm registers. Requires ymm0 = MASK51, ymm1 = 19.
 * Clobbers ymm23..ymm27. */
.macro FE51_CARRY_YMM r0, r1, r2, r3, r4
	vpsrlq	$51, \r0, %ymm23
	vpsrlq	$51, \r1, %ymm24
	vpsrlq	$51, \r2, %ymm25
	vpsrlq	$51, \r3, %ymm26
	vpsrlq	$51, \r4, %ymm27
	vpandq	%ymm0, \r0, \r0
	vpandq	%ymm0, \r1, \r1
	vpandq	%ymm0, \r2, \r2
	vpandq	%ymm0, \r3, \r3
	vpandq	%ymm0, \r4, \r4
	vpaddq	%ymm23, \r1, \r1
	vpaddq	%ymm24, \r2, \r2
	vpaddq	%ymm25, \r3, \r3
	vpaddq	%ymm26, \r4, \r4
	vpmullq	%ymm1, %ymm27, %ymm27
	vpaddq	%ymm27, \r0, \r0
.endm

/* 4-way parallel 5x51-bit multiplication mod 2^255 - 19 (schoolbook, parallel carry).
 * Inputs:  opA = ymm3..ymm7, opB = ymm8..ymm12, ymm0 = MASK51, ymm1 = 19.
 * Outputs: ymm3..ymm7 (each limb <= 2^51 + 4863).
 * Clobbers: ymm3..ymm30. */
.macro FE51_MUL_4X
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
	vpxorq	%ymm28, %ymm28, %ymm28
	vpxorq	%ymm29, %ymm29, %ymm29
	vpxorq	%ymm30, %ymm30, %ymm30

	/* i = 0 */
	vpmadd52luq	%ymm8,  %ymm3, %ymm13
	vpmadd52huq	%ymm8,  %ymm3, %ymm18
	vpmadd52luq	%ymm9,  %ymm3, %ymm14
	vpmadd52huq	%ymm9,  %ymm3, %ymm19
	vpmadd52luq	%ymm10, %ymm3, %ymm15
	vpmadd52huq	%ymm10, %ymm3, %ymm20
	vpmadd52luq	%ymm11, %ymm3, %ymm16
	vpmadd52huq	%ymm11, %ymm3, %ymm21
	vpmadd52luq	%ymm12, %ymm3, %ymm17
	vpmadd52huq	%ymm12, %ymm3, %ymm22

	/* i = 1 */
	vpmadd52luq	%ymm8,  %ymm4, %ymm14
	vpmadd52huq	%ymm8,  %ymm4, %ymm19
	vpmadd52luq	%ymm9,  %ymm4, %ymm15
	vpmadd52huq	%ymm9,  %ymm4, %ymm20
	vpmadd52luq	%ymm10, %ymm4, %ymm16
	vpmadd52huq	%ymm10, %ymm4, %ymm21
	vpmadd52luq	%ymm11, %ymm4, %ymm17
	vpmadd52huq	%ymm11, %ymm4, %ymm22
	vpmadd52luq	%ymm12, %ymm4, %ymm23
	vpmadd52huq	%ymm12, %ymm4, %ymm27

	/* i = 2 */
	vpmadd52luq	%ymm8,  %ymm5, %ymm15
	vpmadd52huq	%ymm8,  %ymm5, %ymm20
	vpmadd52luq	%ymm9,  %ymm5, %ymm16
	vpmadd52huq	%ymm9,  %ymm5, %ymm21
	vpmadd52luq	%ymm10, %ymm5, %ymm17
	vpmadd52huq	%ymm10, %ymm5, %ymm22
	vpmadd52luq	%ymm11, %ymm5, %ymm23
	vpmadd52huq	%ymm11, %ymm5, %ymm27
	vpmadd52luq	%ymm12, %ymm5, %ymm24
	vpmadd52huq	%ymm12, %ymm5, %ymm28

	/* i = 3 */
	vpmadd52luq	%ymm8,  %ymm6, %ymm16
	vpmadd52huq	%ymm8,  %ymm6, %ymm21
	vpmadd52luq	%ymm9,  %ymm6, %ymm17
	vpmadd52huq	%ymm9,  %ymm6, %ymm22
	vpmadd52luq	%ymm10, %ymm6, %ymm23
	vpmadd52huq	%ymm10, %ymm6, %ymm27
	vpmadd52luq	%ymm11, %ymm6, %ymm24
	vpmadd52huq	%ymm11, %ymm6, %ymm28
	vpmadd52luq	%ymm12, %ymm6, %ymm25
	vpmadd52huq	%ymm12, %ymm6, %ymm29

	/* i = 4 */
	vpmadd52luq	%ymm8,  %ymm7, %ymm17
	vpmadd52huq	%ymm8,  %ymm7, %ymm22
	vpmadd52luq	%ymm9,  %ymm7, %ymm23
	vpmadd52huq	%ymm9,  %ymm7, %ymm27
	vpmadd52luq	%ymm10, %ymm7, %ymm24
	vpmadd52huq	%ymm10, %ymm7, %ymm28
	vpmadd52luq	%ymm11, %ymm7, %ymm25
	vpmadd52huq	%ymm11, %ymm7, %ymm29
	vpmadd52luq	%ymm12, %ymm7, %ymm26
	vpmadd52huq	%ymm12, %ymm7, %ymm30

	/* Fold (lo0..4 = 13..17, hi0..4 = 18..22, lo_w0..3 = 23..26, hi_w0..3 = 27..30) */
	vpaddq	%ymm22, %ymm22, %ymm22
	vpaddq	%ymm22, %ymm23, %ymm23
	vpmullq	%ymm1, %ymm23, %ymm23
	vpaddq	%ymm23, %ymm13, %ymm3

	vpaddq	%ymm27, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm24, %ymm24
	vpmullq	%ymm1, %ymm24, %ymm24
	vpaddq	%ymm18, %ymm18, %ymm18
	vpaddq	%ymm18, %ymm14, %ymm4
	vpaddq	%ymm24, %ymm4, %ymm4

	vpaddq	%ymm28, %ymm28, %ymm28
	vpaddq	%ymm28, %ymm25, %ymm25
	vpmullq	%ymm1, %ymm25, %ymm25
	vpaddq	%ymm19, %ymm19, %ymm19
	vpaddq	%ymm19, %ymm15, %ymm5
	vpaddq	%ymm25, %ymm5, %ymm5

	vpaddq	%ymm29, %ymm29, %ymm29
	vpaddq	%ymm29, %ymm26, %ymm26
	vpmullq	%ymm1, %ymm26, %ymm26
	vpaddq	%ymm20, %ymm20, %ymm20
	vpaddq	%ymm20, %ymm16, %ymm6
	vpaddq	%ymm26, %ymm6, %ymm6

	vpmullq	%ymm1, %ymm30, %ymm30
	vpaddq	%ymm30, %ymm30, %ymm30
	vpaddq	%ymm21, %ymm21, %ymm21
	vpaddq	%ymm21, %ymm17, %ymm7
	vpaddq	%ymm30, %ymm7, %ymm7

	FE51_CARRY_YMM %ymm3, %ymm4, %ymm5, %ymm6, %ymm7
.endm

/* 64-byte-aligned stack frame for hw_x25519_avx512ifma (all zeroed before return). */
	.equ	AV_X1R,   0	/* 5 * 64 = 320 bytes: rotated x1 in ZMM */
	.equ	AV_STATE, 320	/* 5 * 32 = 160 bytes: [x2, z2, x3, z3] */
	.equ	AV_A,     480	/* 32 bytes (reused for inversion slots) */
	.equ	AV_B,     512	/* 32 bytes */
	.equ	AV_C,     544	/* 32 bytes */
	.equ	AV_D,     576	/* 32 bytes */
	.equ	AV_DA,    608	/* 32 bytes */
	.equ	AV_CB,    640	/* 32 bytes */
	.equ	AV_X2,    672	/* 32 bytes */
	.equ	AV_Z2,    704	/* 32 bytes */
	.equ	AV_K,     736	/* 32 bytes */
	.equ	AV_OUT,   768	/* 8 bytes */
	.equ	AV_SIZE,  832	/* multiple of 64 */

	.globl	hw_x25519_avx512ifma
	.type	hw_x25519_avx512ifma, @function
	.p2align 4
hw_x25519_avx512ifma:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rsp, %rbp
	andq	$-64, %rsp
	subq	$AV_SIZE, %rsp

	movq	%rdi, AV_OUT(%rsp)

	/* Copy and clamp scalar k */
	movq	0(%rsi), %rax
	andq	$~7, %rax
	movq	%rax, AV_K+0(%rsp)
	movq	8(%rsi), %rax
	movq	%rax, AV_K+8(%rsp)
	movq	16(%rsi), %rax
	movq	%rax, AV_K+16(%rsp)
	movq	24(%rsi), %rax
	movq	$0x7fffffffffffffff, %rcx
	andq	%rcx, %rax
	movq	$0x4000000000000000, %rcx
	orq	%rcx, %rax
	movq	%rax, AV_K+24(%rsp)

	/* Unpack point u (clearing bit 255) into 5x51-bit limbs: r8..r12 */
	movq	0(%rdx), %rax
	movq	8(%rdx), %rbx
	movq	16(%rdx), %rcx
	movq	24(%rdx), %rdx
	movq	$0x7fffffffffffffff, %rsi
	andq	%rsi, %rdx
	movq	$0x0007ffffffffffff, %rdi	/* MASK51 */

	movq	%rax, %r8
	andq	%rdi, %r8			/* x1_0 */
	movq	%rax, %r9
	shrq	$51, %r9
	movq	%rbx, %rsi
	shlq	$13, %rsi
	orq	%rsi, %r9
	andq	%rdi, %r9			/* x1_1 */
	movq	%rbx, %r10
	shrq	$38, %r10
	movq	%rcx, %rsi
	shlq	$26, %rsi
	orq	%rsi, %r10
	andq	%rdi, %r10			/* x1_2 */
	movq	%rcx, %r11
	shrq	$25, %r11
	movq	%rdx, %rsi
	shlq	$39, %rsi
	orq	%rsi, %r11
	andq	%rdi, %r11			/* x1_3 */
	movq	%rdx, %r12
	shrq	$12, %r12
	andq	%rdi, %r12			/* x1_4 */

	/* Store YMM Round 3 tables inside AV_X1R (320 B):
	 *   AV_X1R +   0..127: AV_X1M[0..3] = [x0,x1,x2,x3], [0,x0,x1,x2], [0,0,x0,x1], [0,0,0,x0]
	 *   AV_X1R + 128..255: AV_X1W[0..3] = [x4,0,0,0], [x3,x4,0,0], [x2,x3,x4,0], [x1,x2,x3,x4]
	 *   AV_X1R + 256..287: AV_X1C4      = [x4,x3,x2,x1]
	 */
	xorl	%eax, %eax
	movq	%r8,  AV_X1R+0+0(%rsp)
	movq	%r9,  AV_X1R+0+8(%rsp)
	movq	%r10, AV_X1R+0+16(%rsp)
	movq	%r11, AV_X1R+0+24(%rsp)

	movq	%rax, AV_X1R+32+0(%rsp)
	movq	%r8,  AV_X1R+32+8(%rsp)
	movq	%r9,  AV_X1R+32+16(%rsp)
	movq	%r10, AV_X1R+32+24(%rsp)

	movq	%rax, AV_X1R+64+0(%rsp)
	movq	%rax, AV_X1R+64+8(%rsp)
	movq	%r8,  AV_X1R+64+16(%rsp)
	movq	%r9,  AV_X1R+64+24(%rsp)

	movq	%rax, AV_X1R+96+0(%rsp)
	movq	%rax, AV_X1R+96+8(%rsp)
	movq	%rax, AV_X1R+96+16(%rsp)
	movq	%r8,  AV_X1R+96+24(%rsp)

	movq	%r12, AV_X1R+128+0(%rsp)
	movq	%rax, AV_X1R+128+8(%rsp)
	movq	%rax, AV_X1R+128+16(%rsp)
	movq	%rax, AV_X1R+128+24(%rsp)

	movq	%r11, AV_X1R+160+0(%rsp)
	movq	%r12, AV_X1R+160+8(%rsp)
	movq	%rax, AV_X1R+160+16(%rsp)
	movq	%rax, AV_X1R+160+24(%rsp)

	movq	%r10, AV_X1R+192+0(%rsp)
	movq	%r11, AV_X1R+192+8(%rsp)
	movq	%r12, AV_X1R+192+16(%rsp)
	movq	%rax, AV_X1R+192+24(%rsp)

	movq	%r9,  AV_X1R+224+0(%rsp)
	movq	%r10, AV_X1R+224+8(%rsp)
	movq	%r11, AV_X1R+224+16(%rsp)
	movq	%r12, AV_X1R+224+24(%rsp)

	movq	%r12, AV_X1R+256+0(%rsp)
	movq	%r11, AV_X1R+256+8(%rsp)
	movq	%r10, AV_X1R+256+16(%rsp)
	movq	%r9,  AV_X1R+256+24(%rsp)

	/* Initialize state [x2=1, z2=0, x3=x1, z3=1] in AV_STATE */
	movq	$1,   AV_STATE+0+0(%rsp)
	movq	%rax, AV_STATE+0+8(%rsp)
	movq	%r8,  AV_STATE+0+16(%rsp)
	movq	$1,   AV_STATE+0+24(%rsp)

	movq	%rax, AV_STATE+32+0(%rsp)
	movq	%rax, AV_STATE+32+8(%rsp)
	movq	%r9,  AV_STATE+32+16(%rsp)
	movq	%rax, AV_STATE+32+24(%rsp)

	movq	%rax, AV_STATE+64+0(%rsp)
	movq	%rax, AV_STATE+64+8(%rsp)
	movq	%r10, AV_STATE+64+16(%rsp)
	movq	%rax, AV_STATE+64+24(%rsp)

	movq	%rax, AV_STATE+96+0(%rsp)
	movq	%rax, AV_STATE+96+8(%rsp)
	movq	%r11, AV_STATE+96+16(%rsp)
	movq	%rax, AV_STATE+96+24(%rsp)

	movq	%rax, AV_STATE+128+0(%rsp)
	movq	%rax, AV_STATE+128+8(%rsp)
	movq	%r12, AV_STATE+128+16(%rsp)
	movq	%rax, AV_STATE+128+24(%rsp)

	/* Persistent constants in ymm0..ymm1 and masks k1..k3 for YMM Round 3 */
	vpbroadcastq	.Lfe51_mask51(%rip), %ymm0
	vpbroadcastq	.Lfe51_19(%rip), %ymm1
	vpbroadcastq	.Lfe51_121666(%rip), %ymm2

	/* Detect public basepoint u == 9 (bit 255 already cleared in r8..r12). */
	movq	%r8, %rax
	xorq	$9, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	orq	%r12, %rax
	movq	%rax, %r14		/* r14 == 0 iff u == 9 */

	/* Lane masks for YMM Round 3 packing [t0, t1, t2, t3] */
	movl	$0x02, %eax
	kmovd	%eax, %k1
	movl	$0x04, %eax
	kmovd	%eax, %k2
	movl	$0x08, %eax
	kmovd	%eax, %k3

	/* Keep [x2, z2, x3, z3] resident in ymm3..ymm7 across all 255 iterations. */
	vmovdqa64	AV_STATE+0(%rsp), %ymm3
	vmovdqa64	AV_STATE+32(%rsp), %ymm4
	vmovdqa64	AV_STATE+64(%rsp), %ymm5
	vmovdqa64	AV_STATE+96(%rsp), %ymm6
	vmovdqa64	AV_STATE+128(%rsp), %ymm7

	movl	$254, %r12d		/* loop i = 254 downto 0 */
	xorl	%r13d, %r13d		/* swap = 0 */
	testq	%r14, %r14
	jz	.Lav_loop_base9

	.p2align 4
.Lav_loop:
	/* Extract scalar bit i and compute swap ^= bit */
	movl	%r12d, %ecx
	movl	%ecx, %eax
	shrl	$3, %eax
	movzbl	AV_K(%rsp, %rax, 1), %eax
	andl	$7, %ecx
	shrl	%cl, %eax
	andl	$1, %eax
	movl	%eax, %edx
	xorl	%r13d, %edx		/* swap_diff = prev_swap ^ bit */
	movl	%eax, %r13d		/* prev_swap = bit */
	negl	%edx			/* 0 or 0xffffffff */
	kmovd	%edx, %k5		/* mask: 0x0f if swap else 0 */

	/* Branchless cswap((x2, z2), (x3, z3)) in-register (ymm3..ymm7) */
	vpermq		$0x4e, %ymm3, %ymm8
	vpblendmq	%ymm8, %ymm3, %ymm3{%k5}
	vpermq		$0x4e, %ymm4, %ymm9
	vpblendmq	%ymm9, %ymm4, %ymm4{%k5}
	vpermq		$0x4e, %ymm5, %ymm10
	vpblendmq	%ymm10, %ymm5, %ymm5{%k5}
	vpermq		$0x4e, %ymm6, %ymm11
	vpblendmq	%ymm11, %ymm6, %ymm6{%k5}
	vpermq		$0x4e, %ymm7, %ymm12
	vpblendmq	%ymm12, %ymm7, %ymm7{%k5}

	/* Build [A, B, C, D] = [x2+z2, x2-z2, x3+z3, x3-z3] in ymm3..ymm7 */
	movl	$0x0a, %eax		/* lanes 1, 3 = sub; lanes 0, 2 = add */
	kmovd	%eax, %k5

.macro FE51_ABCD_LANE reg, rx, rz, rsum, tp
	vpermq		$0xa0, \reg, \rx
	vpermq		$0xf5, \reg, \rz
	vpaddq		\rz, \rx, \rsum
	vpaddq		\tp, \rx, \rx
	vpsubq		\rz, \rx, \rx
	vpblendmq	\rx, \rsum, \reg{%k5}
.endm
	FE51_ABCD_LANE %ymm3, %ymm8,  %ymm13, %ymm18, .Lfe51_2p0(%rip){1to4}
	FE51_ABCD_LANE %ymm4, %ymm9,  %ymm14, %ymm19, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm5, %ymm10, %ymm15, %ymm20, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm6, %ymm11, %ymm16, %ymm21, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm7, %ymm12, %ymm17, %ymm22, .Lfe51_2p1(%rip){1to4}
	FE51_CARRY_YMM %ymm3, %ymm4, %ymm5, %ymm6, %ymm7

	/* Round 1: opA = [A, B, D, C] (0xb4), opB = [A, B, A, B] (0x44) */
	vpermq	$0x44, %ymm3, %ymm8
	vpermq	$0xb4, %ymm3, %ymm3
	vpermq	$0x44, %ymm4, %ymm9
	vpermq	$0xb4, %ymm4, %ymm4
	vpermq	$0x44, %ymm5, %ymm10
	vpermq	$0xb4, %ymm5, %ymm5
	vpermq	$0x44, %ymm6, %ymm11
	vpermq	$0xb4, %ymm6, %ymm6
	vpermq	$0x44, %ymm7, %ymm12
	vpermq	$0xb4, %ymm7, %ymm7
	FE51_MUL_4X
	/* Output R1 = ymm3..ymm7 = [AA, BB, DA, CB] */

	/* Build opA2 = [AA, t1, t2, E] in ymm8..ymm12 and keep BB in ymm18..ymm22 (zero spill!) */
	movl	$0x02, %eax
	kmovd	%eax, %k5
	movl	$0x0c, %eax
	kmovd	%eax, %k6
.macro FE51_STAGE2_LANE r1, dst, t_a, t_b, t_s, tp
	vpermq		$0xa0, \r1, \t_a		/* [AA, AA, DA, DA] */
	vpermq		$0xf5, \r1, \t_b		/* [BB, BB, CB, CB] */
	vpaddq		\t_b, \t_a, \t_s		/* sum: lane 2 = t1 */
	vpaddq		\tp, \t_a, \t_a
	vpsubq		\t_b, \t_a, \t_a		/* dif: lane 1 = E, lane 3 = t2 */
	vpermq		$0x08, \t_s, \t_s		/* pos 1 = t1 */
	vpermq		$0x78, \t_a, \t_a		/* pos 2 = t2, pos 3 = E */
	vpblendmq	\t_s, \r1, \dst{%k5}		/* [AA, t1, _, _] */
	vpblendmq	\t_a, \dst, \dst{%k6}		/* [AA, t1, t2, E] */
.endm
	FE51_STAGE2_LANE %ymm3, %ymm8,  %ymm13, %ymm18, %ymm23, .Lfe51_2p0(%rip){1to4}
	FE51_STAGE2_LANE %ymm4, %ymm9,  %ymm14, %ymm19, %ymm24, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm5, %ymm10, %ymm15, %ymm20, %ymm25, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm6, %ymm11, %ymm16, %ymm21, %ymm26, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm7, %ymm12, %ymm17, %ymm22, %ymm27, .Lfe51_2p1(%rip){1to4}
	FE51_CARRY_YMM %ymm8, %ymm9, %ymm10, %ymm11, %ymm12

	/* Compute t4 = BB + 121666 * E (preserving BB in ymm18..ymm22, ymm2 = 121666). */
.macro FE51_MUL_A24 src, lo, hi
	vpxorq		\lo, \lo, \lo
	vpxorq		\hi, \hi, \hi
	vpmadd52luq	%ymm2, \src, \lo
	vpmadd52huq	%ymm2, \src, \hi
.endm
	FE51_MUL_A24 %ymm8,  %ymm13, %ymm23
	FE51_MUL_A24 %ymm9,  %ymm14, %ymm24
	FE51_MUL_A24 %ymm10, %ymm15, %ymm25
	FE51_MUL_A24 %ymm11, %ymm16, %ymm26
	FE51_MUL_A24 %ymm12, %ymm17, %ymm27

	/* Combine lo_i + 2*hi_{i-1} (and 38*hi_4 -> lane 0) + BB (broadcast from ymm18..22) */
	vpmullq	%ymm1, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm13, %ymm13
	vpaddq	%ymm23, %ymm23, %ymm23
	vpaddq	%ymm23, %ymm14, %ymm14
	vpaddq	%ymm24, %ymm24, %ymm24
	vpaddq	%ymm24, %ymm15, %ymm15
	vpaddq	%ymm25, %ymm25, %ymm25
	vpaddq	%ymm25, %ymm16, %ymm16
	vpaddq	%ymm26, %ymm26, %ymm26
	vpaddq	%ymm26, %ymm17, %ymm17

	vpermq		$0x00, %ymm18, %ymm18
	vpaddq		%ymm18, %ymm13, %ymm13
	vpermq		$0x00, %ymm19, %ymm19
	vpaddq		%ymm19, %ymm14, %ymm14
	vpermq		$0x00, %ymm20, %ymm20
	vpaddq		%ymm20, %ymm15, %ymm15
	vpermq		$0x00, %ymm21, %ymm21
	vpaddq		%ymm21, %ymm16, %ymm16
	vpermq		$0x00, %ymm22, %ymm22
	vpaddq		%ymm22, %ymm17, %ymm17
	FE51_CARRY_YMM %ymm13, %ymm14, %ymm15, %ymm16, %ymm17

	/* Pack Round 2: opA2 in ymm3..ymm7, opB2 = [BB, t1, t2, t4] in ymm8..ymm12 */
	movl	$0x01, %eax
	kmovd	%eax, %k5
	movl	$0x08, %eax
	kmovd	%eax, %k6
.macro FE51_PACK_R2 src_a2, dst_a2, bb, t4
	vmovdqa64	\src_a2, \dst_a2
	vpblendmq	\bb, \src_a2, \src_a2{%k5}
	vpblendmq	\t4, \src_a2, \src_a2{%k6}
.endm
	FE51_PACK_R2 %ymm8,  %ymm3, %ymm18, %ymm13
	FE51_PACK_R2 %ymm9,  %ymm4, %ymm19, %ymm14
	FE51_PACK_R2 %ymm10, %ymm5, %ymm20, %ymm15
	FE51_PACK_R2 %ymm11, %ymm6, %ymm21, %ymm16
	FE51_PACK_R2 %ymm12, %ymm7, %ymm22, %ymm17
	FE51_MUL_4X
	/* Output R2 = ymm3..ymm7 = [x2_new, x3_new, t3, z2_new] */

	/* Round 3: z3_new = x1 * t3 in 4-lane YMM (18 YMM vpmadd52 ops, zero ZMM ops!).
	 * Permute ymm3..ymm7 in-place to [x2_new, z2_new, x3_new, _]. */
	vpermq		$0xaa, %ymm3, %ymm18		/* t0 bcast */
	vpermq		$0x9c, %ymm3, %ymm3
	vpermq		$0xaa, %ymm4, %ymm19		/* t1 bcast */
	vpermq		$0x9c, %ymm4, %ymm4
	vpermq		$0xaa, %ymm5, %ymm20		/* t2 bcast */
	vpermq		$0x9c, %ymm5, %ymm5
	vpermq		$0xaa, %ymm6, %ymm21		/* t3 bcast */
	vpermq		$0x9c, %ymm6, %ymm6
	vpermq		$0xaa, %ymm7, %ymm22		/* t4 bcast */
	vpermq		$0x9c, %ymm7, %ymm7

	/* Pack T = [t0, t1, t2, t3] into ymm23 (k1=0x02, k2=0x04, k3=0x08). */
	vmovdqa64	%ymm18, %ymm23
	vpblendmq	%ymm19, %ymm23, %ymm23{%k1}
	vpblendmq	%ymm20, %ymm23, %ymm23{%k2}
	vpblendmq	%ymm21, %ymm23, %ymm23{%k3}

	/* Scalar t4 * x0 -> rdx:rax (overlaps with YMM vpmadd52 chain!) */
	vmovq		%xmm22, %rax
	mulq		AV_X1R+0(%rsp)			/* rdx:rax = t4 * x0 */
	movq		%rax, %r8
	movq		$0x000fffffffffffff, %r10	/* MASK52 */
	andq		%r10, %r8			/* r8 = lo52(t4*x0) */
	shrq		$52, %rax
	shlq		$12, %rdx
	orq		%rdx, %rax			/* rax = hi(t4*x0) */

	/* Main (cols 0..3): m_lo/m_hi = sum_{i=0..3} t_i * X1M[i] */
	vpxorq		%ymm13, %ymm13, %ymm13
	vpxorq		%ymm14, %ymm14, %ymm14
	vmovdqa64	AV_X1R+0(%rsp), %ymm24
	vpmadd52luq	%ymm24, %ymm18, %ymm13
	vpmadd52huq	%ymm24, %ymm18, %ymm14
	vmovdqa64	AV_X1R+32(%rsp), %ymm25
	vpmadd52luq	%ymm25, %ymm19, %ymm13
	vpmadd52huq	%ymm25, %ymm19, %ymm14
	vmovdqa64	AV_X1R+64(%rsp), %ymm24
	vpmadd52luq	%ymm24, %ymm20, %ymm13
	vpmadd52huq	%ymm24, %ymm20, %ymm14
	vmovdqa64	AV_X1R+96(%rsp), %ymm25
	vpmadd52luq	%ymm25, %ymm21, %ymm13
	vpmadd52huq	%ymm25, %ymm21, %ymm14

	/* Wrap (cols 0..3): w_lo/w_hi = sum_{i=0..3} t_{i+1} * X1W[i] */
	vpxorq		%ymm15, %ymm15, %ymm15
	vpxorq		%ymm16, %ymm16, %ymm16
	vmovdqa64	AV_X1R+128(%rsp), %ymm24
	vpmadd52luq	%ymm24, %ymm19, %ymm15
	vpmadd52huq	%ymm24, %ymm19, %ymm16
	vmovdqa64	AV_X1R+160(%rsp), %ymm25
	vpmadd52luq	%ymm25, %ymm20, %ymm15
	vpmadd52huq	%ymm25, %ymm20, %ymm16
	vmovdqa64	AV_X1R+192(%rsp), %ymm24
	vpmadd52luq	%ymm24, %ymm21, %ymm15
	vpmadd52huq	%ymm24, %ymm21, %ymm16
	vmovdqa64	AV_X1R+224(%rsp), %ymm25
	vpmadd52luq	%ymm25, %ymm22, %ymm15
	vpmadd52huq	%ymm25, %ymm22, %ymm16

	/* Col 4 dot product: [t0,t1,t2,t3] * [x4,x3,x2,x1] */
	vpxorq		%ymm17, %ymm17, %ymm17
	vpxorq		%ymm18, %ymm18, %ymm18
	vmovdqa64	AV_X1R+256(%rsp), %ymm24
	vpmadd52luq	%ymm24, %ymm23, %ymm17
	vpmadd52huq	%ymm24, %ymm23, %ymm18

	/* Fold wrap by 19 into main */
	vpmullq		%ymm1, %ymm15, %ymm15
	vpmullq		%ymm1, %ymm16, %ymm16
	vpaddq		%ymm15, %ymm13, %ymm13		/* m_lo = c0..c3 lo */
	vpaddq		%ymm16, %ymm14, %ymm14		/* m_hi = c0..c3 hi */

	/* Combine c_lo = lo & MASK51, c_carry = (lo >> 51) + 2*hi for cols 0..3 */
	vpandq		%ymm0, %ymm13, %ymm15		/* r0..r3 */
	vpsrlq		$51, %ymm13, %ymm13
	vpaddq		%ymm14, %ymm14, %ymm14
	vpaddq		%ymm14, %ymm13, %ymm13		/* carry0..carry3 */

	/* Horizontal sum of col 4 (lo & hi) */
	vextracti64x2	$1, %ymm17, %xmm19
	vpaddq		%xmm19, %xmm17, %xmm17
	vpshufd		$0xee, %xmm17, %xmm19
	vpaddq		%xmm19, %xmm17, %xmm17		/* col4_lo in xmm17[0] */
	vextracti64x2	$1, %ymm18, %xmm20
	vpaddq		%xmm20, %xmm18, %xmm18
	vpshufd		$0xee, %xmm18, %xmm20
	vpaddq		%xmm20, %xmm18, %xmm18		/* col4_hi in xmm18[0] */

	/* Carry propagation for z3[0..4] in GPRs (carry0..carry3 are up to ~2^57).
	 * Output: z3[0..3] < 2^51, z3[4] < 2^51 + 64; ABCD handles up to 2^51 + 2^12 safely. */
	vmovq		%xmm17, %r9
	addq		%r8, %r9			/* col4_lo + lo52(t4*x0) */
	vmovq		%xmm18, %r11
	addq		%rax, %r11			/* col4_hi + hi(t4*x0) */
	movq		$0x0007ffffffffffff, %rdx	/* MASK51 */
	movq		%r9, %r10
	andq		%rdx, %r10			/* r4 base */
	shrq		$51, %r9
	leaq		(%r9, %r11, 2), %r11		/* carry4 */

	vmovq		%xmm15, %rax			/* r0 */
	vpextrq		$1, %xmm15, %rcx		/* r1 */
	vextracti64x2	$1, %ymm15, %xmm19
	vmovq		%xmm19, %rsi			/* r2 */
	vpextrq		$1, %xmm19, %rdi		/* r3 */

	vmovq		%xmm13, %r8			/* carry0 */
	addq		%r8, %rcx
	vpextrq		$1, %xmm13, %r8			/* carry1 */
	addq		%r8, %rsi
	vextracti64x2	$1, %ymm13, %xmm20
	vmovq		%xmm20, %r8			/* carry2 */
	addq		%r8, %rdi
	vpextrq		$1, %xmm20, %r8			/* carry3 */
	addq		%r8, %r10

	/* Single carry chain: r4->carry4->r0->r1->r2->r3->r4 (leaves r0..r3 < 2^51, r4 < 2^51+64). */
	movq		%r10, %r8
	shrq		$51, %r8
	andq		%rdx, %r10
	addq		%r8, %r11
	imulq		$19, %r11, %r11
	addq		%r11, %rax
	movq		%rax, %r8
	shrq		$51, %r8
	andq		%rdx, %rax
	addq		%r8, %rcx
	movq		%rcx, %r8
	shrq		$51, %r8
	andq		%rdx, %rcx
	addq		%r8, %rsi
	movq		%rsi, %r8
	shrq		$51, %r8
	andq		%rdx, %rsi
	addq		%r8, %rdi
	movq		%rdi, %r8
	shrq		$51, %r8
	andq		%rdx, %rdi
	addq		%r8, %r10

	vpbroadcastq	%rax, %ymm3{%k3}
	vpbroadcastq	%rcx, %ymm4{%k3}
	vpbroadcastq	%rsi, %ymm5{%k3}
	vpbroadcastq	%rdi, %ymm6{%k3}
	vpbroadcastq	%r10, %ymm7{%k3}

	decl	%r12d
	jns	.Lav_loop
	jmp	.Lav_loop_done

	/* Fast constant-time ladder for public basepoint u == 9:
	 * replaces Round 3's multiply with z3_new = (t3 << 3) + t3 (YMM only!). */
	.p2align 4
.Lav_loop_base9:
	movl	%r12d, %ecx
	movl	%ecx, %eax
	shrl	$3, %eax
	movzbl	AV_K(%rsp, %rax, 1), %eax
	andl	$7, %ecx
	shrl	%cl, %eax
	andl	$1, %eax
	movl	%eax, %edx
	xorl	%r13d, %edx
	movl	%eax, %r13d
	negl	%edx
	kmovd	%edx, %k5

	vpermq		$0x4e, %ymm3, %ymm8
	vpblendmq	%ymm8, %ymm3, %ymm3{%k5}
	vpermq		$0x4e, %ymm4, %ymm9
	vpblendmq	%ymm9, %ymm4, %ymm4{%k5}
	vpermq		$0x4e, %ymm5, %ymm10
	vpblendmq	%ymm10, %ymm5, %ymm5{%k5}
	vpermq		$0x4e, %ymm6, %ymm11
	vpblendmq	%ymm11, %ymm6, %ymm6{%k5}
	vpermq		$0x4e, %ymm7, %ymm12
	vpblendmq	%ymm12, %ymm7, %ymm7{%k5}

	movl	$0x0a, %eax
	kmovd	%eax, %k5
	FE51_ABCD_LANE %ymm3, %ymm8,  %ymm13, %ymm18, .Lfe51_2p0(%rip){1to4}
	FE51_ABCD_LANE %ymm4, %ymm9,  %ymm14, %ymm19, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm5, %ymm10, %ymm15, %ymm20, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm6, %ymm11, %ymm16, %ymm21, .Lfe51_2p1(%rip){1to4}
	FE51_ABCD_LANE %ymm7, %ymm12, %ymm17, %ymm22, .Lfe51_2p1(%rip){1to4}
	FE51_CARRY_YMM %ymm3, %ymm4, %ymm5, %ymm6, %ymm7

	vpermq	$0x44, %ymm3, %ymm8
	vpermq	$0xb4, %ymm3, %ymm3
	vpermq	$0x44, %ymm4, %ymm9
	vpermq	$0xb4, %ymm4, %ymm4
	vpermq	$0x44, %ymm5, %ymm10
	vpermq	$0xb4, %ymm5, %ymm5
	vpermq	$0x44, %ymm6, %ymm11
	vpermq	$0xb4, %ymm6, %ymm6
	vpermq	$0x44, %ymm7, %ymm12
	vpermq	$0xb4, %ymm7, %ymm7
	FE51_MUL_4X

	movl	$0x02, %eax
	kmovd	%eax, %k5
	movl	$0x0c, %eax
	kmovd	%eax, %k6
	FE51_STAGE2_LANE %ymm3, %ymm8,  %ymm13, %ymm18, %ymm23, .Lfe51_2p0(%rip){1to4}
	FE51_STAGE2_LANE %ymm4, %ymm9,  %ymm14, %ymm19, %ymm24, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm5, %ymm10, %ymm15, %ymm20, %ymm25, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm6, %ymm11, %ymm16, %ymm21, %ymm26, .Lfe51_2p1(%rip){1to4}
	FE51_STAGE2_LANE %ymm7, %ymm12, %ymm17, %ymm22, %ymm27, .Lfe51_2p1(%rip){1to4}
	FE51_CARRY_YMM %ymm8, %ymm9, %ymm10, %ymm11, %ymm12
	FE51_MUL_A24 %ymm8,  %ymm13, %ymm23
	FE51_MUL_A24 %ymm9,  %ymm14, %ymm24
	FE51_MUL_A24 %ymm10, %ymm15, %ymm25
	FE51_MUL_A24 %ymm11, %ymm16, %ymm26
	FE51_MUL_A24 %ymm12, %ymm17, %ymm27

	vpmullq	%ymm1, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm27, %ymm27
	vpaddq	%ymm27, %ymm13, %ymm13
	vpaddq	%ymm23, %ymm23, %ymm23
	vpaddq	%ymm23, %ymm14, %ymm14
	vpaddq	%ymm24, %ymm24, %ymm24
	vpaddq	%ymm24, %ymm15, %ymm15
	vpaddq	%ymm25, %ymm25, %ymm25
	vpaddq	%ymm25, %ymm16, %ymm16
	vpaddq	%ymm26, %ymm26, %ymm26
	vpaddq	%ymm26, %ymm17, %ymm17

	vpermq		$0x00, %ymm18, %ymm18
	vpaddq		%ymm18, %ymm13, %ymm13
	vpermq		$0x00, %ymm19, %ymm19
	vpaddq		%ymm19, %ymm14, %ymm14
	vpermq		$0x00, %ymm20, %ymm20
	vpaddq		%ymm20, %ymm15, %ymm15
	vpermq		$0x00, %ymm21, %ymm21
	vpaddq		%ymm21, %ymm16, %ymm16
	vpermq		$0x00, %ymm22, %ymm22
	vpaddq		%ymm22, %ymm17, %ymm17
	FE51_CARRY_YMM %ymm13, %ymm14, %ymm15, %ymm16, %ymm17

	movl	$0x01, %eax
	kmovd	%eax, %k5
	movl	$0x08, %eax
	kmovd	%eax, %k6
	FE51_PACK_R2 %ymm8,  %ymm3, %ymm18, %ymm13
	FE51_PACK_R2 %ymm9,  %ymm4, %ymm19, %ymm14
	FE51_PACK_R2 %ymm10, %ymm5, %ymm20, %ymm15
	FE51_PACK_R2 %ymm11, %ymm6, %ymm21, %ymm16
	FE51_PACK_R2 %ymm12, %ymm7, %ymm22, %ymm17
	FE51_MUL_4X
	/* Output R2 = ymm3..ymm7 = [x2_new, x3_new, t3, z2_new] */

	/* z3_new = 9 * t3 (lane 2), carry in YMM, blend into lane 3 (%k6 = 0x08)! */
	vpsllq	$3, %ymm3, %ymm13
	vpaddq	%ymm3, %ymm13, %ymm13
	vpermq	$0x9c, %ymm3, %ymm3
	vpsllq	$3, %ymm4, %ymm14
	vpaddq	%ymm4, %ymm14, %ymm14
	vpermq	$0x9c, %ymm4, %ymm4
	vpsllq	$3, %ymm5, %ymm15
	vpaddq	%ymm5, %ymm15, %ymm15
	vpermq	$0x9c, %ymm5, %ymm5
	vpsllq	$3, %ymm6, %ymm16
	vpaddq	%ymm6, %ymm16, %ymm16
	vpermq	$0x9c, %ymm6, %ymm6
	vpsllq	$3, %ymm7, %ymm17
	vpaddq	%ymm7, %ymm17, %ymm17
	vpermq	$0x9c, %ymm7, %ymm7

	FE51_CARRY_YMM %ymm13, %ymm14, %ymm15, %ymm16, %ymm17

	vpermq	$0xaa, %ymm13, %ymm3{%k6}
	vpermq	$0xaa, %ymm14, %ymm4{%k6}
	vpermq	$0xaa, %ymm15, %ymm5{%k6}
	vpermq	$0xaa, %ymm16, %ymm6{%k6}
	vpermq	$0xaa, %ymm17, %ymm7{%k6}

	decl	%r12d
	jns	.Lav_loop_base9

.Lav_loop_done:

	/* Final cswap((x2, z2), (x3, z3), prev_swap) in-register, then store once */
	negl	%r13d
	kmovd	%r13d, %k5
	vpermq		$0x4e, %ymm3, %ymm8
	vpblendmq	%ymm8, %ymm3, %ymm3{%k5}
	vmovdqa64	%ymm3, AV_STATE+0(%rsp)
	vpermq		$0x4e, %ymm4, %ymm9
	vpblendmq	%ymm9, %ymm4, %ymm4{%k5}
	vmovdqa64	%ymm4, AV_STATE+32(%rsp)
	vpermq		$0x4e, %ymm5, %ymm10
	vpblendmq	%ymm10, %ymm5, %ymm5{%k5}
	vmovdqa64	%ymm5, AV_STATE+64(%rsp)
	vpermq		$0x4e, %ymm6, %ymm11
	vpblendmq	%ymm11, %ymm6, %ymm6{%k5}
	vmovdqa64	%ymm6, AV_STATE+96(%rsp)
	vpermq		$0x4e, %ymm7, %ymm12
	vpblendmq	%ymm12, %ymm7, %ymm7{%k5}
	vmovdqa64	%ymm7, AV_STATE+128(%rsp)

	/* Clean upper vector state before scalar extraction & inversion */
	vzeroupper

	/* Helper sequence to reduce 5x51-bit -> 4x64-bit strictly < 2^255:
	 * First extract x2 (lane 0 -> AV_X2). */
	movq	$0x0007ffffffffffff, %rsi
	movq	AV_STATE+0+0(%rsp), %r8
	movq	AV_STATE+32+0(%rsp), %r9
	movq	AV_STATE+64+0(%rsp), %r10
	movq	AV_STATE+96+0(%rsp), %r11
	movq	AV_STATE+128+0(%rsp), %r12
	/* Carry pass 1 & 2 */
	.rept 2
	movq	%r8, %rax
	shrq	$51, %rax
	andq	%rsi, %r8
	addq	%rax, %r9
	movq	%r9, %rax
	shrq	$51, %rax
	andq	%rsi, %r9
	addq	%rax, %r10
	movq	%r10, %rax
	shrq	$51, %rax
	andq	%rsi, %r10
	addq	%rax, %r11
	movq	%r11, %rax
	shrq	$51, %rax
	andq	%rsi, %r11
	addq	%rax, %r12
	movq	%r12, %rax
	shrq	$51, %rax
	andq	%rsi, %r12
	imulq	$19, %rax, %rax
	addq	%rax, %r8
	.endr
	movq	%r8, %rax
	movq	%r9, %rbx
	shlq	$51, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_X2+0(%rsp)
	movq	%r9, %rax
	shrq	$13, %rax
	movq	%r10, %rbx
	shlq	$38, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_X2+8(%rsp)
	movq	%r10, %rax
	shrq	$26, %rax
	movq	%r11, %rbx
	shlq	$25, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_X2+16(%rsp)
	movq	%r11, %rax
	shrq	$39, %rax
	movq	%r12, %rbx
	shlq	$12, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_X2+24(%rsp)

	/* Extract z2 (lane 1 -> AV_Z2). */
	movq	AV_STATE+0+8(%rsp), %r8
	movq	AV_STATE+32+8(%rsp), %r9
	movq	AV_STATE+64+8(%rsp), %r10
	movq	AV_STATE+96+8(%rsp), %r11
	movq	AV_STATE+128+8(%rsp), %r12
	.rept 2
	movq	%r8, %rax
	shrq	$51, %rax
	andq	%rsi, %r8
	addq	%rax, %r9
	movq	%r9, %rax
	shrq	$51, %rax
	andq	%rsi, %r9
	addq	%rax, %r10
	movq	%r10, %rax
	shrq	$51, %rax
	andq	%rsi, %r10
	addq	%rax, %r11
	movq	%r11, %rax
	shrq	$51, %rax
	andq	%rsi, %r11
	addq	%rax, %r12
	movq	%r12, %rax
	shrq	$51, %rax
	andq	%rsi, %r12
	imulq	$19, %rax, %rax
	addq	%rax, %r8
	.endr
	movq	%r8, %rax
	movq	%r9, %rbx
	shlq	$51, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_Z2+0(%rsp)
	movq	%r9, %rax
	shrq	$13, %rax
	movq	%r10, %rbx
	shlq	$38, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_Z2+8(%rsp)
	movq	%r10, %rax
	shrq	$26, %rax
	movq	%r11, %rbx
	shlq	$25, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_Z2+16(%rsp)
	movq	%r11, %rax
	shrq	$39, %rax
	movq	%r12, %rbx
	shlq	$12, %rbx
	orq	%rbx, %rax
	movq	%rax, AV_Z2+24(%rsp)

	/* Note: .Lfe25519_sqr_n_core clobbers %rbp! Save it in %r15? No, save on stack!
	 * Wait: store original rsp inside AV_SIZE? We already have AV_OUT at 768;
	 * put saved_rsp at 776. */
	movq	%rbp, 776(%rsp)

	/* Invert z2: z2^(2^255 - 21) using existing BMI2+ADX register-resident core */
	leaq	AV_A(%rsp), %rdi	/* z_2 = z^2 */
	leaq	AV_Z2(%rsp), %rsi
	call	.Lfe25519_sqr_core

	leaq	AV_D(%rsp), %rdi	/* a = z^8 */
	leaq	AV_A(%rsp), %rsi
	movl	$2, %ecx
	call	.Lfe25519_sqr_n_core

	leaq	AV_B(%rsp), %rdi	/* z_9 = z^9 */
	leaq	AV_D(%rsp), %rsi
	leaq	AV_Z2(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_C(%rsp), %rdi	/* z11 = z^11 */
	leaq	AV_B(%rsp), %rsi
	leaq	AV_A(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_D(%rsp), %rdi	/* a = z^22 */
	leaq	AV_C(%rsp), %rsi
	call	.Lfe25519_sqr_core

	leaq	AV_D(%rsp), %rdi	/* a = z^(2^5 - 1) */
	leaq	AV_D(%rsp), %rsi
	leaq	AV_B(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_DA(%rsp), %rdi	/* b = z^(2^10 - 1) */
	leaq	AV_D(%rsp), %rsi
	movl	$5, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_DA(%rsp), %rdi
	leaq	AV_DA(%rsp), %rsi
	leaq	AV_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_CB(%rsp), %rdi	/* c = z^(2^20 - 1) */
	leaq	AV_DA(%rsp), %rsi
	movl	$10, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_CB(%rsp), %rdi
	leaq	AV_CB(%rsp), %rsi
	leaq	AV_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_D(%rsp), %rdi	/* a = z^(2^40 - 1) */
	leaq	AV_CB(%rsp), %rsi
	movl	$20, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_D(%rsp), %rdi
	leaq	AV_D(%rsp), %rsi
	leaq	AV_CB(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_D(%rsp), %rdi	/* a = z^(2^50 - 1) */
	leaq	AV_D(%rsp), %rsi
	movl	$10, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_D(%rsp), %rdi
	leaq	AV_D(%rsp), %rsi
	leaq	AV_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_DA(%rsp), %rdi	/* b = z^(2^100 - 1) */
	leaq	AV_D(%rsp), %rsi
	movl	$50, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_DA(%rsp), %rdi
	leaq	AV_DA(%rsp), %rsi
	leaq	AV_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_CB(%rsp), %rdi	/* c = z^(2^200 - 1) */
	leaq	AV_DA(%rsp), %rsi
	movl	$100, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_CB(%rsp), %rdi
	leaq	AV_CB(%rsp), %rsi
	leaq	AV_DA(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_CB(%rsp), %rdi	/* c = z^(2^250 - 1) */
	leaq	AV_CB(%rsp), %rsi
	movl	$50, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_CB(%rsp), %rdi
	leaq	AV_CB(%rsp), %rsi
	leaq	AV_D(%rsp), %rcx
	call	.Lfe25519_mul_core

	leaq	AV_CB(%rsp), %rdi	/* c = z^(2^255 - 32) */
	leaq	AV_CB(%rsp), %rsi
	movl	$5, %ecx
	call	.Lfe25519_sqr_n_core
	leaq	AV_Z2(%rsp), %rdi	/* z2 = z^(2^255 - 21) */
	leaq	AV_CB(%rsp), %rsi
	leaq	AV_C(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* x2 = x2 * z2 */
	leaq	AV_X2(%rsp), %rdi
	leaq	AV_X2(%rsp), %rsi
	leaq	AV_Z2(%rsp), %rcx
	call	.Lfe25519_mul_core

	/* Canonical reduction mod p = 2^255 - 19 */
	movq	AV_X2+0(%rsp), %r8
	movq	AV_X2+8(%rsp), %r9
	movq	AV_X2+16(%rsp), %r10
	movq	AV_X2+24(%rsp), %r11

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
	testq	%r15, %r15
	cmovsq	%r12, %r8
	cmovsq	%r13, %r9
	cmovsq	%r14, %r10
	cmovsq	%rax, %r11

	movq	AV_OUT(%rsp), %rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)

	/* Check all-zero output */
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	negq	%rax
	sbbq	%rax, %rax
	notq	%rax
	movl	%eax, %ebx

	/* Restore saved original rsp before wiping stack */
	movq	776(%rsp), %rbp

	/* Wipe stack workspace */
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(AV_SIZE / 8), %ecx
	rep stosq

	movl	%ebx, %eax
	movq	%rbp, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size	hw_x25519_avx512ifma, .-hw_x25519_avx512ifma

	.section .rodata
	.p2align 6
.Lfe51_rotl1_idx:
	.quad	4, 0, 1, 2, 3, 5, 6, 7
.Lfe51_mask51:
	.quad	0x0007ffffffffffff
.Lfe51_2p0:
	.quad	0x000fffffffffffda	/* 2 * (2^51 - 19) */
.Lfe51_2p1:
	.quad	0x000ffffffffffffe	/* 2 * (2^51 - 1) */
.Lfe51_121666:
	.quad	121666
.Lfe51_19:
	.quad	19

#endif /* __x86_64__ && __linux__ */

.section .note.GNU-stack,"",@progbits
