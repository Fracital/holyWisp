/*
 * src/common/asm/p256_x64.S - Constant-time NIST P-256 Montgomery arithmetic
 * and complete projective point operations (Renes-Costello-Batina algorithms 4 & 6)
 * for x86-64 (SysV ABI) using BMI2 + ADX (mulx, adcx, adox).
 *
 * Numbers are 4 x uint64_t limbs in little-endian radix 2^64.
 * Prime p = 2^256 - 2^224 + 2^192 + 2^96 - 1 uses zero-mulx SOS Montgomery reduction.
 * All operations are constant-time with no secret-dependent branches or memory indexing.
 */
#if defined(__x86_64__) && defined(__linux__)

	.text

/* --------------------------------------------------------------------------
 * Macro: P256_REDC_STEP q, a1, a2, a3, a4, [carry_regs...]
 * Adds q * p + q = (0, q_lo, q_hi, v0, v1) * 2^64 to (a1, a2, a3, a4) and
 * propagates carry through remaining registers up to %rbp.
 * Clobbers: rax, rbx, rcx, rdx.
 * -------------------------------------------------------------------------- */
.macro P256_REDC_ROUND q, a1, a2, a3, a4
	movq	\q, %rax
	movq	\q, %rbx
	movq	\q, %rcx
	movq	\q, %rdx
	shlq	$32, %rcx		/* q_lo */
	shrq	$32, %rdx		/* q_hi */
	subq	%rcx, %rbx		/* v0 = lo64(q * p[3]) */
	sbbq	%rdx, %rax		/* v1 = hi64(q * p[3]), never borrows */
	addq	%rcx, \a1
	adcq	%rdx, \a2
	adcq	%rbx, \a3
	adcq	%rax, \a4
.endm

/* --------------------------------------------------------------------------
 * Macro: P256_REDC_SOS
 * Reduces 512-bit product in (r8..r15) mod p = 2^256 - 2^224 + 2^192 + 2^96 - 1
 * into (r8..r11) in [0, p - 1]. Zero mulx instructions.
 * Clobbers: rax, rbx, rcx, rdx, rbp, r8..r15.
 * -------------------------------------------------------------------------- */
.macro P256_REDC_SOS
	xorl	%ebp, %ebp		/* t[8] carry */

	P256_REDC_ROUND %r8, %r9, %r10, %r11, %r12
	adcq	$0, %r13
	adcq	$0, %r14
	adcq	$0, %r15
	adcq	$0, %rbp

	P256_REDC_ROUND %r9, %r10, %r11, %r12, %r13
	adcq	$0, %r14
	adcq	$0, %r15
	adcq	$0, %rbp

	P256_REDC_ROUND %r10, %r11, %r12, %r13, %r14
	adcq	$0, %r15
	adcq	$0, %rbp

	P256_REDC_ROUND %r11, %r12, %r13, %r14, %r15
	adcq	$0, %rbp

	/* Conditional subtract p from (r12, r13, r14, r15, rbp) -> (r8..r11) */
	movq	%r12, %r8
	movq	%r13, %r9
	movq	%r14, %r10
	movq	%r15, %r11
	subq	$-1, %r12
	movl	$0xffffffff, %eax
	sbbq	%rax, %r13
	sbbq	$0, %r14
	sbbq	.Lp256_p3(%rip), %r15
	sbbq	$0, %rbp		/* CF=1 means t < p, keep r8..r11 */

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%r14, %r10
	cmovncq	%r15, %r11
.endm

/* --------------------------------------------------------------------------
 * Internal: .Lp256_mul_p_core
 * rdi = out[4], rsi = a[4], rcx = b[4] (may alias freely)
 * Clobbers: rax, rbx, rbp, rdx, r8..r15
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_mul_p_core:
	/* j = 0: a * b[0] -> r8..r12 */
	movq	0(%rcx), %rdx
	mulxq	0(%rsi), %r8, %r9
	mulxq	8(%rsi), %rax, %r10
	addq	%rax, %r9
	mulxq	16(%rsi), %rax, %r11
	adcq	%rax, %r10
	mulxq	24(%rsi), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12

	/* j = 1: a * b[1] -> r9..r13 */
	movq	8(%rcx), %rdx
	xorl	%eax, %eax
	mulxq	0(%rsi), %rax, %rbx
	adcxq	%rax, %r9
	adoxq	%rbx, %r10
	mulxq	8(%rsi), %rax, %rbx
	adcxq	%rax, %r10
	adoxq	%rbx, %r11
	mulxq	16(%rsi), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	24(%rsi), %rax, %r13
	adcxq	%rax, %r12
	movl	$0, %eax
	adoxq	%rax, %r13
	adcxq	%rax, %r13

	/* j = 2: a * b[2] -> r10..r14 */
	movq	16(%rcx), %rdx
	xorl	%eax, %eax
	mulxq	0(%rsi), %rax, %rbx
	adcxq	%rax, %r10
	adoxq	%rbx, %r11
	mulxq	8(%rsi), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	16(%rsi), %rax, %rbx
	adcxq	%rax, %r12
	adoxq	%rbx, %r13
	mulxq	24(%rsi), %rax, %r14
	adcxq	%rax, %r13
	movl	$0, %eax
	adoxq	%rax, %r14
	adcxq	%rax, %r14

	/* j = 3: a * b[3] -> r11..r15 */
	movq	24(%rcx), %rdx
	xorl	%eax, %eax
	mulxq	0(%rsi), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	8(%rsi), %rax, %rbx
	adcxq	%rax, %r12
	adoxq	%rbx, %r13
	mulxq	16(%rsi), %rax, %rbx
	adcxq	%rax, %r13
	adoxq	%rbx, %r14
	mulxq	24(%rsi), %rax, %r15
	adcxq	%rax, %r14
	movl	$0, %eax
	adoxq	%rax, %r15
	adcxq	%rax, %r15

	P256_REDC_SOS

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sqr_p_core
 * rdi = out[4], rsi = a[4] (may alias freely)
 * 6 off-diagonal + shift-left-1 + 4 diagonal = 10 mulx + zero-mulx P256_REDC_SOS.
 * Clobbers: rax, rbx, rbp, rcx, rdx, r8..r15
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sqr_p_core:
	/* Off-diagonal: a0*a1, a0*a2, a0*a3 */
	movq	0(%rsi), %rdx
	mulxq	8(%rsi), %r9, %r10
	mulxq	16(%rsi), %rax, %r11
	addq	%rax, %r10
	mulxq	24(%rsi), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12

	/* a1*a2, a1*a3 */
	movq	8(%rsi), %rdx
	xorl	%eax, %eax
	mulxq	16(%rsi), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	24(%rsi), %rax, %r13
	adcxq	%rax, %r12
	movl	$0, %eax
	adoxq	%rax, %r13
	adcxq	%rax, %r13

	/* a2*a3 */
	movq	16(%rsi), %rdx
	mulxq	24(%rsi), %rax, %r14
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

	/* Add diagonal squares (uninterrupted CF chain; mulx preserves CF) */
	movq	0(%rsi), %rdx
	mulxq	%rdx, %r8, %rax
	movq	8(%rsi), %rdx
	mulxq	%rdx, %rbx, %rcx
	addq	%rax, %r9
	adcq	%rbx, %r10
	adcq	%rcx, %r11
	movq	16(%rsi), %rdx
	mulxq	%rdx, %rax, %rbx
	adcq	%rax, %r12
	adcq	%rbx, %r13
	movq	24(%rsi), %rdx
	mulxq	%rdx, %rax, %rbx
	adcq	%rax, %r14
	adcq	%rbx, %r15

	P256_REDC_SOS

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sqr_n_p
 * rdi = out[4], rsi = a[4], ecx = count (>= 1)
 * Clobbers: rax, rbx, rbp, rcx, rdx, r8..r15, rsi
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sqr_n_p:
	subq	$16, %rsp
	movl	%ecx, 0(%rsp)
	movq	%rdi, 8(%rsp)
	call	.Lp256_sqr_p_core
	decl	0(%rsp)
	jz	2f
	.p2align 4
1:
	movq	8(%rsp), %rdi
	movq	%rdi, %rsi
	call	.Lp256_sqr_p_core
	decl	0(%rsp)
	jnz	1b
2:
	addq	$16, %rsp
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_add_p_core
 * rdi = out[4], rsi = a[4], rcx = b[4] (mod p)
 * Clobbers: rax, rdx, r8..r11, r12, r13, rsi
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_add_p_core:
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	xorl	%eax, %eax
	addq	0(%rcx), %r8
	adcq	8(%rcx), %r9
	adcq	16(%rcx), %r10
	adcq	24(%rcx), %r11
	adcq	$0, %rax

	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %rsi
	movq	%r11, %rdx
	subq	$-1, %r12
	movl	$0xffffffff, %ecx
	sbbq	%rcx, %r13
	sbbq	$0, %rsi
	sbbq	.Lp256_p3(%rip), %rdx
	sbbq	$0, %rax

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%rsi, %r10
	cmovncq	%rdx, %r11

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sub_p_core
 * rdi = out[4], rsi = a[4], rcx = b[4] (mod p)
 * Clobbers: rax, rdx, r8..r11, r12, r13, rsi
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sub_p_core:
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	subq	0(%rcx), %r8
	sbbq	8(%rcx), %r9
	sbbq	16(%rcx), %r10
	sbbq	24(%rcx), %r11
	sbbq	%rax, %rax		/* 0 if a >= b, -1 if borrow */

	movq	%rax, %r12		/* p[0] = -1 */
	movl	$0xffffffff, %ecx
	andq	%rax, %rcx		/* p[1] & mask */
	movq	.Lp256_p3(%rip), %rdx
	andq	%rax, %rdx		/* p[3] & mask */
	addq	%r12, %r8
	adcq	%rcx, %r9
	adcq	$0, %r10		/* p[2] = 0 */
	adcq	%rdx, %r11

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Macro: P256_CIOS_ROUND b_off, a_ptr, m_ptr, m0inv_reg
 * One unrolled CIOS iteration for general 256-bit modulus m.
 * Accumulator in r8..r13 (r13 == 0 on entry).
 * -------------------------------------------------------------------------- */
.macro P256_CIOS_ROUND b_off, m_ptr, m0inv_val
	movq	16(%rsp), %rbx
	movq	\b_off(%rbx), %rdx
	movq	8(%rsp), %rsi
	xorl	%eax, %eax
	mulxq	0(%rsi), %rcx, %r14
	adcxq	%rcx, %r8
	adoxq	%r14, %r9
	mulxq	8(%rsi), %rcx, %r14
	adcxq	%rcx, %r9
	adoxq	%r14, %r10
	mulxq	16(%rsi), %rcx, %r14
	adcxq	%rcx, %r10
	adoxq	%r14, %r11
	mulxq	24(%rsi), %rcx, %r14
	adcxq	%rcx, %r11
	adoxq	%r14, %r12
	adcxq	%rax, %r12
	adoxq	%rax, %r13
	adcxq	%rax, %r13

	movq	%r8, %rdx
	imulq	\m0inv_val, %rdx
	movq	\m_ptr, %rsi
	xorl	%eax, %eax
	mulxq	0(%rsi), %rcx, %r14
	adcxq	%rcx, %r8
	adoxq	%r14, %r9
	mulxq	8(%rsi), %rcx, %r14
	adcxq	%rcx, %r9
	adoxq	%r14, %r10
	mulxq	16(%rsi), %rcx, %r14
	adcxq	%rcx, %r10
	adoxq	%r14, %r11
	mulxq	24(%rsi), %rcx, %r14
	adcxq	%rcx, %r11
	adoxq	%r14, %r12
	adcxq	%rax, %r12
	adoxq	%rax, %r13
	adcxq	%rax, %r13

	movq	%r9, %r8
	movq	%r10, %r9
	movq	%r11, %r10
	movq	%r12, %r11
	movq	%r13, %r12
	xorl	%r13d, %r13d
.endm

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_mul_bmi2_adx(r, a, b, m, m0inv)
 * Fully unrolled CIOS Montgomery multiplication mod m (used for group order n).
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_mul_bmi2_adx
	.type hw_p256_mont_mul_bmi2_adx, @function
hw_p256_mont_mul_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$48, %rsp

	movq	%rdi, 0(%rsp)
	movq	%rsi, 8(%rsp)
	movq	%rdx, 16(%rsp)
	movq	%rcx, 24(%rsp)
	movq	%r8, 32(%rsp)

	xorl	%r8d, %r8d
	xorl	%r9d, %r9d
	xorl	%r10d, %r10d
	xorl	%r11d, %r11d
	xorl	%r12d, %r12d
	xorl	%r13d, %r13d

	P256_CIOS_ROUND 0,  24(%rsp), 32(%rsp)
	P256_CIOS_ROUND 8,  24(%rsp), 32(%rsp)
	P256_CIOS_ROUND 16, 24(%rsp), 32(%rsp)
	P256_CIOS_ROUND 24, 24(%rsp), 32(%rsp)

	movq	24(%rsp), %rsi
	movq	%r8, %r14
	movq	%r9, %r15
	movq	%r10, %rcx
	movq	%r11, %rbx
	subq	0(%rsi), %r14
	sbbq	8(%rsi), %r15
	sbbq	16(%rsi), %rcx
	sbbq	24(%rsi), %rbx
	sbbq	$0, %r12

	cmovncq	%r14, %r8
	cmovncq	%r15, %r9
	cmovncq	%rcx, %r10
	cmovncq	%rbx, %r11

	movq	0(%rsp), %rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)

	addq	$48, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_mul_bmi2_adx, .-hw_p256_mont_mul_bmi2_adx

/* --------------------------------------------------------------------------
 * Internal: .Lp256_mul_n_core
 * Fully unrolled CIOS Montgomery multiplication mod group order n.
 * rdi = out[4], rsi = a[4], rcx = b[4] (may alias freely).
 * Clobbers: rax, rbx, rbp, rcx, rdx, r8..r15, rsi
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_mul_n_core:
	subq	$24, %rsp
	movq	%rdi, 0(%rsp)
	movq	%rsi, 8(%rsp)
	movq	%rcx, 16(%rsp)

	xorl	%r8d, %r8d
	xorl	%r9d, %r9d
	xorl	%r10d, %r10d
	xorl	%r11d, %r11d
	xorl	%r12d, %r12d
	xorl	%r13d, %r13d

	leaq	.Lp256_n_m(%rip), %rbp
	movq	.Lp256_n_m0inv(%rip), %rdi

	P256_CIOS_ROUND 0,  %rbp, %rdi
	P256_CIOS_ROUND 8,  %rbp, %rdi
	P256_CIOS_ROUND 16, %rbp, %rdi
	P256_CIOS_ROUND 24, %rbp, %rdi

	movq	%r8, %r14
	movq	%r9, %r15
	movq	%r10, %rcx
	movq	%r11, %rbx
	subq	0(%rbp), %r14
	sbbq	8(%rbp), %r15
	sbbq	16(%rbp), %rcx
	sbbq	24(%rbp), %rbx
	sbbq	$0, %r12

	cmovncq	%r14, %r8
	cmovncq	%r15, %r9
	cmovncq	%rcx, %r10
	cmovncq	%rbx, %r11

	movq	0(%rsp), %rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	addq	$24, %rsp
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sqr_k_n
 * Squares [rsi] `ecx` times mod n into [rdi].
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sqr_k_n:
	subq	$16, %rsp
	movl	%ecx, 0(%rsp)
	movq	%rdi, 8(%rsp)
	movq	%rsi, %rcx
	call	.Lp256_mul_n_core
	decl	0(%rsp)
	jz	2f
	.p2align 4
1:
	movq	8(%rsp), %rdi
	movq	%rdi, %rsi
	movq	%rdi, %rcx
	call	.Lp256_mul_n_core
	decl	0(%rsp)
	jnz	1b
2:
	addq	$16, %rsp
	ret

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_inv_n_bmi2_adx(r[4], a[4])
 * Computes a^(n - 2) mod n in Montgomery form. Public exponent n - 2.
 * Top 128 bits: 0xffffffff00000000ffffffffffffffff; lower 128 bits: 4-bit window.
 * -------------------------------------------------------------------------- */
	.equ	IN_TAB,  0	/* 16 * 32 = 512 bytes */
	.equ	IN_F32,  512
	.equ	IN_X,    544
	.equ	IN_OUT,  576
	.equ	IN_NIB,  584
	.equ	IN_SZ,   592

	.p2align 4
	.globl hw_p256_mont_inv_n_bmi2_adx
	.type hw_p256_mont_inv_n_bmi2_adx, @function
hw_p256_mont_inv_n_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$IN_SZ, %rsp

	movq	%rdi, IN_OUT(%rsp)
	/* tab[0] = MOD_N_ONE */
	leaq	.Lp256_n_one(%rip), %rax
	.irp off, 0, 8, 16, 24
	movq	\off(%rax), %rcx
	movq	%rcx, IN_TAB+\off(%rsp)
	movq	\off(%rsi), %rcx
	movq	%rcx, IN_TAB+32+\off(%rsp)
	.endr

	/* tab[2..15] = tab[i-1] * tab[1] */
	movq	$2, IN_NIB(%rsp)
	.p2align 4
.Lin_tab_loop:
	movq	IN_NIB(%rsp), %rax
	shlq	$5, %rax
	leaq	IN_TAB(%rsp,%rax,1), %rdi
	leaq	-32(%rdi), %rsi
	leaq	IN_TAB+32(%rsp), %rcx
	call	.Lp256_mul_n_core
	incq	IN_NIB(%rsp)
	cmpq	$16, IN_NIB(%rsp)
	jne	.Lin_tab_loop

	/* f2 = a^3 (tab[3]); f4 = f2^(2^2)*f2; f8 = f4^(2^4)*f4; f16; f32 */
	leaq	IN_X(%rsp), %rdi
	leaq	IN_TAB+96(%rsp), %rsi
	movl	$2, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_F32(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_TAB+96(%rsp), %rcx
	call	.Lp256_mul_n_core		/* f4 */

	leaq	IN_X(%rsp), %rdi
	leaq	IN_F32(%rsp), %rsi
	movl	$4, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_F32(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_F32(%rsp), %rcx
	call	.Lp256_mul_n_core		/* f8 */

	leaq	IN_X(%rsp), %rdi
	leaq	IN_F32(%rsp), %rsi
	movl	$8, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_F32(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_F32(%rsp), %rcx
	call	.Lp256_mul_n_core		/* f16 */

	leaq	IN_X(%rsp), %rdi
	leaq	IN_F32(%rsp), %rsi
	movl	$16, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_F32(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_F32(%rsp), %rcx
	call	.Lp256_mul_n_core		/* f32 */

	/* Top 128 bits: 0xffffffff 00000000 ffffffff ffffffff */
	leaq	IN_X(%rsp), %rdi
	leaq	IN_F32(%rsp), %rsi
	movl	$64, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_X(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_F32(%rsp), %rcx
	call	.Lp256_mul_n_core
	leaq	IN_X(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	movl	$32, %ecx
	call	.Lp256_sqr_k_n
	leaq	IN_X(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_F32(%rsp), %rcx
	call	.Lp256_mul_n_core

	/* Lower 128 bits: 32 nibbles of n - 2 (public constant) */
	movq	$31, IN_NIB(%rsp)
	.p2align 4
.Lin_nib_loop:
	leaq	IN_X(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	movl	$4, %ecx
	call	.Lp256_sqr_k_n
	movq	IN_NIB(%rsp), %rcx
	movq	%rcx, %rax
	shrq	$4, %rax
	leaq	.Lp256_n_m2(%rip), %rdx
	movq	(%rdx,%rax,8), %rax
	andl	$15, %ecx
	shll	$2, %ecx
	shrq	%cl, %rax
	andl	$15, %eax
	jz	1f
	shlq	$5, %rax
	leaq	IN_X(%rsp), %rdi
	leaq	IN_X(%rsp), %rsi
	leaq	IN_TAB(%rsp,%rax,1), %rcx
	call	.Lp256_mul_n_core
1:
	decq	IN_NIB(%rsp)
	jns	.Lin_nib_loop

	movq	IN_OUT(%rsp), %rdi
	.irp off, 0, 8, 16, 24
	movq	IN_X+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr

	/* Wipe stack workspace (contains powers of secret k during sign) */
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(IN_SZ / 8), %ecx
	rep stosq

	addq	$IN_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_inv_n_bmi2_adx, .-hw_p256_mont_inv_n_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_mul_p_bmi2_adx(r, a, b)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_mul_p_bmi2_adx
	.type hw_p256_mont_mul_p_bmi2_adx, @function
hw_p256_mont_mul_p_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rdx, %rcx
	call	.Lp256_mul_p_core
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_mul_p_bmi2_adx, .-hw_p256_mont_mul_p_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_sqr_p_bmi2_adx(r, a)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_sqr_p_bmi2_adx
	.type hw_p256_mont_sqr_p_bmi2_adx, @function
hw_p256_mont_sqr_p_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	call	.Lp256_sqr_p_core
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_sqr_p_bmi2_adx, .-hw_p256_mont_sqr_p_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_inv_p_bmi2_adx(r, a)
 * Computes a^(p - 2) in Montgomery form using addition chain (255 sqr, 12 mul).
 * -------------------------------------------------------------------------- */
	.equ	INV_A,   0
	.equ	INV_F2,  32
	.equ	INV_F3,  64
	.equ	INV_F30, 96
	.equ	INV_F32, 128
	.equ	INV_T,   160
	.equ	INV_OUT, 192
	.equ	INV_SZ,  208

	.p2align 4
	.globl hw_p256_mont_inv_p_bmi2_adx
	.type hw_p256_mont_inv_p_bmi2_adx, @function
hw_p256_mont_inv_p_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$INV_SZ, %rsp

	movq	%rdi, INV_OUT(%rsp)
	/* Copy input a into INV_A */
	movq	0(%rsi), %rax
	movq	%rax, INV_A+0(%rsp)
	movq	8(%rsi), %rax
	movq	%rax, INV_A+8(%rsp)
	movq	16(%rsi), %rax
	movq	%rax, INV_A+16(%rsp)
	movq	24(%rsi), %rax
	movq	%rax, INV_A+24(%rsp)

	/* f2 = a^2 * a  (2^2 - 1) */
	leaq	INV_F2(%rsp), %rdi
	leaq	INV_A(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	INV_F2(%rsp), %rdi
	leaq	INV_F2(%rsp), %rsi
	leaq	INV_A(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* f3 = f2^2 * a  (2^3 - 1) */
	leaq	INV_F3(%rsp), %rdi
	leaq	INV_F2(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	INV_F3(%rsp), %rdi
	leaq	INV_F3(%rsp), %rsi
	leaq	INV_A(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = f3^(2^3) * f3  (2^6 - 1) */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_F3(%rsp), %rsi
	movl	$3, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_F3(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* f30 = t^(2^6) * t  (2^12 - 1) */
	leaq	INV_F30(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	movl	$6, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_F30(%rsp), %rdi
	leaq	INV_F30(%rsp), %rsi
	leaq	INV_T(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* f30 = f30^(2^3) * f3  (2^15 - 1) */
	leaq	INV_F30(%rsp), %rdi
	leaq	INV_F30(%rsp), %rsi
	movl	$3, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_F30(%rsp), %rdi
	leaq	INV_F30(%rsp), %rsi
	leaq	INV_F3(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = f30^(2^15) * f30  (2^30 - 1) -> store in INV_F30 */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_F30(%rsp), %rsi
	movl	$15, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_F30(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_F30(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* f32 = f30^(2^2) * f2  (2^32 - 1) */
	leaq	INV_F32(%rsp), %rdi
	leaq	INV_F30(%rsp), %rsi
	movl	$2, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_F32(%rsp), %rdi
	leaq	INV_F32(%rsp), %rsi
	leaq	INV_F2(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = f32^(2^32) * a */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_F32(%rsp), %rsi
	movl	$32, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_A(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = t^(2^128) * f32 */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	movl	$128, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_F32(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = t^(2^32) * f32 */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	movl	$32, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_F32(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = t^(2^30) * f30 */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	movl	$30, %ecx
	call	.Lp256_sqr_n_p
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_F30(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t = t^(2^2) * a = a^(p - 2) */
	leaq	INV_T(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	movl	$2, %ecx
	call	.Lp256_sqr_n_p
	movq	INV_OUT(%rsp), %rdi
	leaq	INV_T(%rsp), %rsi
	leaq	INV_A(%rsp), %rcx
	call	.Lp256_mul_p_core

	addq	$INV_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_inv_p_bmi2_adx, .-hw_p256_mont_inv_p_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_add_bmi2_adx(r, a, b, m)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_add_bmi2_adx
	.type hw_p256_mont_add_bmi2_adx, @function
hw_p256_mont_add_bmi2_adx:
	pushq	%r12
	pushq	%r13
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	xorl	%eax, %eax
	addq	0(%rdx), %r8
	adcq	8(%rdx), %r9
	adcq	16(%rdx), %r10
	adcq	24(%rdx), %r11
	adcq	$0, %rax

	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %rsi
	movq	%r11, %rdx
	subq	0(%rcx), %r12
	sbbq	8(%rcx), %r13
	sbbq	16(%rcx), %rsi
	sbbq	24(%rcx), %rdx
	sbbq	$0, %rax

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%rsi, %r10
	cmovncq	%rdx, %r11

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	popq	%r13
	popq	%r12
	ret
	.size hw_p256_mont_add_bmi2_adx, .-hw_p256_mont_add_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_sub_bmi2_adx(r, a, b, m)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_sub_bmi2_adx
	.type hw_p256_mont_sub_bmi2_adx, @function
hw_p256_mont_sub_bmi2_adx:
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	subq	0(%rdx), %r8
	sbbq	8(%rdx), %r9
	sbbq	16(%rdx), %r10
	sbbq	24(%rdx), %r11
	sbbq	%rax, %rax

	movq	0(%rcx), %rsi
	andq	%rax, %rsi
	movq	8(%rcx), %rdx
	andq	%rax, %rdx
	addq	%rsi, %r8
	adcq	%rdx, %r9
	movq	16(%rcx), %rsi
	andq	%rax, %rsi
	movq	24(%rcx), %rdx
	andq	%rax, %rdx
	adcq	%rsi, %r10
	adcq	%rdx, %r11

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret
	.size hw_p256_mont_sub_bmi2_adx, .-hw_p256_mont_sub_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_neg_bmi2_adx(r, a, m)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_neg_bmi2_adx
	.type hw_p256_mont_neg_bmi2_adx, @function
hw_p256_mont_neg_bmi2_adx:
	movq	0(%rsi), %rax
	orq	8(%rsi), %rax
	orq	16(%rsi), %rax
	orq	24(%rsi), %rax

	movq	0(%rdx), %r8
	movq	8(%rdx), %r9
	movq	16(%rdx), %r10
	movq	24(%rdx), %r11
	subq	0(%rsi), %r8
	sbbq	8(%rsi), %r9
	sbbq	16(%rsi), %r10
	sbbq	24(%rsi), %r11

	testq	%rax, %rax
	cmovzq	%rax, %r8
	cmovzq	%rax, %r9
	cmovzq	%rax, %r10
	cmovzq	%rax, %r11

	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret
	.size hw_p256_mont_neg_bmi2_adx, .-hw_p256_mont_neg_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_cswap_bmi2_adx(a, b, swap)
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_cswap_bmi2_adx
	.type hw_p256_cswap_bmi2_adx, @function
hw_p256_cswap_bmi2_adx:
	negq	%rdx
	.irp off, 0, 8, 16, 24
	movq	\off(%rdi), %rax
	movq	\off(%rsi), %rcx
	movq	%rax, %r8
	xorq	%rcx, %r8
	andq	%rdx, %r8
	xorq	%r8, %rax
	xorq	%r8, %rcx
	movq	%rax, \off(%rdi)
	movq	%rcx, \off(%rsi)
	.endr
	ret
	.size hw_p256_cswap_bmi2_adx, .-hw_p256_cswap_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_select_point_bmi2_adx(r[12], table[16][12], idx)
 * Constant-time linear scan of 16 projective points (96 bytes each).
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_select_point_bmi2_adx
	.type hw_p256_select_point_bmi2_adx, @function
hw_p256_select_point_bmi2_adx:
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15

	/* Zero output buffer */
	xorl	%eax, %eax
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	%rax, \off(%rdi)
	.endr

	xorl	%ecx, %ecx		/* j = 0..15 */
	.p2align 4
.Lsel_loop:
	movq	%rcx, %rax
	xorq	%rdx, %rax		/* 0 iff j == idx */
	subq	$1, %rax		/* CF = 1 iff j == idx */
	sbbq	%r8, %r8		/* mask = -1 iff j == idx, else 0 */

	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	\off(%rsi), %r9
	andq	%r8, %r9
	orq	%r9, \off(%rdi)
	.endr

	addq	$96, %rsi
	incq	%rcx
	cmpq	$16, %rcx
	jne	.Lsel_loop

	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	ret
	.size hw_p256_select_point_bmi2_adx, .-hw_p256_select_point_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_point_add_bmi2_adx(r[12], p[12], q[12])
 * Complete Renes-Costello-Batina algorithm 4 (a = -3) in Montgomery form.
 * Any of r, p, q may alias. Zero C<->asm call overhead inside the formula.
 * -------------------------------------------------------------------------- */
	.equ	PA_T0,  0
	.equ	PA_T1,  32
	.equ	PA_T2,  64
	.equ	PA_T3,  96
	.equ	PA_T4,  128
	.equ	PA_X3,  160
	.equ	PA_Y3,  192
	.equ	PA_Z3,  224
	.equ	PA_R,   256
	.equ	PA_P,   264
	.equ	PA_Q,   272
	.equ	PA_SZ,  288

	.p2align 4
	.globl hw_p256_point_add_bmi2_adx
	.type hw_p256_point_add_bmi2_adx, @function
hw_p256_point_add_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$PA_SZ, %rsp

	movq	%rdi, PA_R(%rsp)
	movq	%rsi, PA_P(%rsp)
	movq	%rdx, PA_Q(%rsp)

	/* t0 = p.x * q.x */
	leaq	PA_T0(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	movq	PA_Q(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* t1 = p.y * q.y */
	leaq	PA_T1(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	addq	$32, %rsi
	movq	PA_Q(%rsp), %rcx
	addq	$32, %rcx
	call	.Lp256_mul_p_core
	/* t2 = p.z * q.z */
	leaq	PA_T2(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	addq	$64, %rsi
	movq	PA_Q(%rsp), %rcx
	addq	$64, %rcx
	call	.Lp256_mul_p_core

	/* t3 = p.x + p.y; t4 = q.x + q.y; t3 = t3 * t4; t4 = t0 + t1; t3 = t3 - t4 */
	leaq	PA_T3(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T4(%rsp), %rdi
	movq	PA_Q(%rsp), %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T3(%rsp), %rdi
	leaq	PA_T3(%rsp), %rsi
	leaq	PA_T4(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_T4(%rsp), %rdi
	leaq	PA_T0(%rsp), %rsi
	leaq	PA_T1(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T3(%rsp), %rdi
	leaq	PA_T3(%rsp), %rsi
	leaq	PA_T4(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* t4 = p.y + p.z; x3 = q.y + q.z; t4 = t4 * x3; x3 = t1 + t2; t4 = t4 - x3 */
	leaq	PA_T4(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	addq	$32, %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_X3(%rsp), %rdi
	movq	PA_Q(%rsp), %rsi
	addq	$32, %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T4(%rsp), %rdi
	leaq	PA_T4(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T4(%rsp), %rdi
	leaq	PA_T4(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* x3 = p.x + p.z; y3 = q.x + q.z; x3 = x3 * y3; y3 = t0 + t2; y3 = x3 - y3 */
	leaq	PA_X3(%rsp), %rdi
	movq	PA_P(%rsp), %rsi
	leaq	64(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_Y3(%rsp), %rdi
	movq	PA_Q(%rsp), %rsi
	leaq	64(%rsi), %rcx
	call	.Lp256_add_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_T0(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* z3 = B * t2; x3 = y3 - z3; z3 = x3 + x3; x3 = x3 + z3 */
	leaq	PA_Z3(%rsp), %rdi
	leaq	.Lp256_b_mont(%rip), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_Y3(%rsp), %rsi
	leaq	PA_Z3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PA_Z3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_Z3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* z3 = t1 - x3; x3 = t1 + x3 */
	leaq	PA_Z3(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* y3 = B * y3; t1 = t2 + t2; t2 = t1 + t2; y3 = y3 - t2; y3 = y3 - t0 */
	leaq	PA_Y3(%rsp), %rdi
	leaq	.Lp256_b_mont(%rip), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_T1(%rsp), %rdi
	leaq	PA_T2(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T2(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_Y3(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_Y3(%rsp), %rsi
	leaq	PA_T0(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* t1 = y3 + y3; y3 = t1 + y3 */
	leaq	PA_T1(%rsp), %rdi
	leaq	PA_Y3(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* t1 = t0 + t0; t0 = t1 + t0; t0 = t0 - t2 */
	leaq	PA_T1(%rsp), %rdi
	leaq	PA_T0(%rsp), %rsi
	leaq	PA_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T0(%rsp), %rdi
	leaq	PA_T1(%rsp), %rsi
	leaq	PA_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PA_T0(%rsp), %rdi
	leaq	PA_T0(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* t1 = t4 * y3; t2 = t0 * y3; y3 = x3 * z3; y3 = y3 + t2 */
	leaq	PA_T1(%rsp), %rdi
	leaq	PA_T4(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_T2(%rsp), %rdi
	leaq	PA_T0(%rsp), %rsi
	leaq	PA_Y3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_Z3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_Y3(%rsp), %rdi
	leaq	PA_Y3(%rsp), %rsi
	leaq	PA_T2(%rsp), %rcx
	call	.Lp256_add_p_core

	/* x3 = t3 * x3; x3 = x3 - t1 */
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_T3(%rsp), %rsi
	leaq	PA_X3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_X3(%rsp), %rdi
	leaq	PA_X3(%rsp), %rsi
	leaq	PA_T1(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* z3 = t4 * z3; t1 = t3 * t0; z3 = z3 + t1 */
	leaq	PA_Z3(%rsp), %rdi
	leaq	PA_T4(%rsp), %rsi
	leaq	PA_Z3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_T1(%rsp), %rdi
	leaq	PA_T3(%rsp), %rsi
	leaq	PA_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PA_Z3(%rsp), %rdi
	leaq	PA_Z3(%rsp), %rsi
	leaq	PA_T1(%rsp), %rcx
	call	.Lp256_add_p_core

	/* Write result r = (x3, y3, z3) */
	movq	PA_R(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	PA_X3+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr

	addq	$PA_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_point_add_bmi2_adx, .-hw_p256_point_add_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_point_double_bmi2_adx(r[12], p[12])
 * Complete Renes-Costello-Batina algorithm 6 (a = -3) in Montgomery form.
 * r and p may alias. Uses real 10-mulx squaring for X^2, Y^2, Z^2.
 * -------------------------------------------------------------------------- */
	.equ	PD_T0,  0
	.equ	PD_T1,  32
	.equ	PD_T2,  64
	.equ	PD_T3,  96
	.equ	PD_X3,  128
	.equ	PD_Y3,  160
	.equ	PD_Z3,  192
	.equ	PD_R,   224
	.equ	PD_P,   232
	.equ	PD_SZ,  240

	.p2align 4
	.globl hw_p256_point_double_bmi2_adx
	.type hw_p256_point_double_bmi2_adx, @function
hw_p256_point_double_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$PD_SZ, %rsp

	movq	%rdi, PD_R(%rsp)
	movq	%rsi, PD_P(%rsp)

	/* t0 = x^2; t1 = y^2; t2 = z^2 */
	leaq	PD_T0(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	PD_T1(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	addq	$32, %rsi
	call	.Lp256_sqr_p_core
	leaq	PD_T2(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	addq	$64, %rsi
	call	.Lp256_sqr_p_core

	/* t3 = x * y; t3 = t3 + t3 */
	leaq	PD_T3(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_T3(%rsp), %rdi
	leaq	PD_T3(%rsp), %rsi
	leaq	PD_T3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* z3 = x * z; z3 = z3 + z3 */
	leaq	PD_Z3(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	leaq	64(%rsi), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* y3 = B * t2; y3 = y3 - z3; x3 = y3 + y3; y3 = x3 + y3 */
	leaq	PD_Y3(%rsp), %rdi
	leaq	.Lp256_b_mont(%rip), %rsi
	leaq	PD_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_Y3(%rsp), %rdi
	leaq	PD_Y3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PD_X3(%rsp), %rdi
	leaq	PD_Y3(%rsp), %rsi
	leaq	PD_Y3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_Y3(%rsp), %rdi
	leaq	PD_X3(%rsp), %rsi
	leaq	PD_Y3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* x3 = t1 - y3; y3 = t1 + y3; y3 = x3 * y3; x3 = x3 * t3 */
	leaq	PD_X3(%rsp), %rdi
	leaq	PD_T1(%rsp), %rsi
	leaq	PD_Y3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PD_Y3(%rsp), %rdi
	leaq	PD_T1(%rsp), %rsi
	leaq	PD_Y3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_Y3(%rsp), %rdi
	leaq	PD_X3(%rsp), %rsi
	leaq	PD_Y3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_X3(%rsp), %rdi
	leaq	PD_X3(%rsp), %rsi
	leaq	PD_T3(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* t3 = t2 + t2; t2 = t2 + t3 */
	leaq	PD_T3(%rsp), %rdi
	leaq	PD_T2(%rsp), %rsi
	leaq	PD_T2(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_T2(%rsp), %rdi
	leaq	PD_T2(%rsp), %rsi
	leaq	PD_T3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* z3 = B * z3; z3 = z3 - t2; z3 = z3 - t0; t3 = z3 + z3; z3 = z3 + t3 */
	leaq	PD_Z3(%rsp), %rdi
	leaq	.Lp256_b_mont(%rip), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_T2(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_T0(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PD_T3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_T3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* t3 = t0 + t0; t0 = t3 + t0; t0 = t0 - t2; t0 = t0 * z3; y3 = y3 + t0 */
	leaq	PD_T3(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_T0(%rsp), %rdi
	leaq	PD_T3(%rsp), %rsi
	leaq	PD_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_T0(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_T2(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	PD_T0(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_Y3(%rsp), %rdi
	leaq	PD_Y3(%rsp), %rsi
	leaq	PD_T0(%rsp), %rcx
	call	.Lp256_add_p_core

	/* t0 = p.y * p.z; t0 = t0 + t0; z3 = t0 * z3; x3 = x3 - z3 */
	leaq	PD_T0(%rsp), %rdi
	movq	PD_P(%rsp), %rsi
	addq	$32, %rsi
	leaq	32(%rsi), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_T0(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_X3(%rsp), %rdi
	leaq	PD_X3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* z3 = t0 * t1; z3 = z3 + z3; z3 = z3 + z3 */
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_T0(%rsp), %rsi
	leaq	PD_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	PD_Z3(%rsp), %rdi
	leaq	PD_Z3(%rsp), %rsi
	leaq	PD_Z3(%rsp), %rcx
	call	.Lp256_add_p_core

	/* Write result r = (x3, y3, z3) */
	movq	PD_R(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	PD_X3+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr

	addq	$PD_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_point_double_bmi2_adx, .-hw_p256_point_double_bmi2_adx

/* --------------------------------------------------------------------------
 * Internal: .Lp256_dbl_jac_core
 * Jacobian doubling dbl-2001-b (a = -3): 3M + 5S.
 * rdi = r[12], rsi = p[12] (may alias freely).
 * Clobbers: rax, rbx, rbp, rcx, rdx, r8..r15, rsi, rdi
 * -------------------------------------------------------------------------- */
	.equ	DJ_X1,    0
	.equ	DJ_Y1,    32
	.equ	DJ_Z1,    64
	.equ	DJ_DELTA, 96
	.equ	DJ_GAMMA, 128
	.equ	DJ_BETA,  160
	.equ	DJ_ALPHA, 192
	.equ	DJ_T0,    224
	.equ	DJ_T1,    256
	.equ	DJ_X3,    288
	.equ	DJ_Y3,    320
	.equ	DJ_Z3,    352
	.equ	DJ_R,     384
	.equ	DJ_SZ,    400

	.p2align 4
.Lp256_dbl_jac_core:
	subq	$DJ_SZ, %rsp
	movq	%rdi, DJ_R(%rsp)
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	\off(%rsi), %rax
	movq	%rax, DJ_X1+\off(%rsp)
	.endr

	/* delta = Z1^2; gamma = Y1^2 */
	leaq	DJ_DELTA(%rsp), %rdi
	leaq	DJ_Z1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	DJ_GAMMA(%rsp), %rdi
	leaq	DJ_Y1(%rsp), %rsi
	call	.Lp256_sqr_p_core

	/* beta = X1 * gamma */
	leaq	DJ_BETA(%rsp), %rdi
	leaq	DJ_X1(%rsp), %rsi
	leaq	DJ_GAMMA(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* alpha = 3 * (X1 - delta) * (X1 + delta) */
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_X1(%rsp), %rsi
	leaq	DJ_DELTA(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_X1(%rsp), %rsi
	leaq	DJ_DELTA(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	DJ_ALPHA(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_ALPHA(%rsp), %rsi
	leaq	DJ_ALPHA(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	DJ_ALPHA(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_ALPHA(%rsp), %rcx
	call	.Lp256_add_p_core

	/* X3 = alpha^2 - 8 * beta */
	leaq	DJ_X3(%rsp), %rdi
	leaq	DJ_ALPHA(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_BETA(%rsp), %rsi
	leaq	DJ_BETA(%rsp), %rcx
	call	.Lp256_add_p_core		/* 2*beta */
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_T0(%rsp), %rcx
	call	.Lp256_add_p_core		/* 4*beta */
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_T0(%rsp), %rcx
	call	.Lp256_add_p_core		/* 8*beta */
	leaq	DJ_X3(%rsp), %rdi
	leaq	DJ_X3(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Y3 = alpha * (4 * beta - X3) - 8 * gamma^2 */
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_X3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	DJ_Y3(%rsp), %rdi
	leaq	DJ_ALPHA(%rsp), %rsi
	leaq	DJ_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_GAMMA(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_T1(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_add_p_core		/* 2*gamma^2 */
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_T1(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_add_p_core		/* 4*gamma^2 */
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_T1(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_add_p_core		/* 8*gamma^2 */
	leaq	DJ_Y3(%rsp), %rdi
	leaq	DJ_Y3(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Z3 = (Y1 + Z1)^2 - gamma - delta */
	leaq	DJ_T0(%rsp), %rdi
	leaq	DJ_Y1(%rsp), %rsi
	leaq	DJ_Z1(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	DJ_Z3(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	DJ_Z3(%rsp), %rdi
	leaq	DJ_Z3(%rsp), %rsi
	leaq	DJ_GAMMA(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	DJ_Z3(%rsp), %rdi
	leaq	DJ_Z3(%rsp), %rsi
	leaq	DJ_DELTA(%rsp), %rcx
	call	.Lp256_sub_p_core

	movq	DJ_R(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	DJ_X3+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr
	addq	$DJ_SZ, %rsp
	ret

/* --------------------------------------------------------------------------
 * Exported: hw_p256_point_dbl_jac_bmi2_adx(r[12], p[12])
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_point_dbl_jac_bmi2_adx
	.type hw_p256_point_dbl_jac_bmi2_adx, @function
hw_p256_point_dbl_jac_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	call	.Lp256_dbl_jac_core
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_point_dbl_jac_bmi2_adx, .-hw_p256_point_dbl_jac_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_point_madd_jac_bmi2_adx(r[12], p[12], q_aff[8])
 * Mixed Jacobian + Affine addition (madd-2007-bl): 7M + 4S.
 * Public inputs only (used by hw_p256_verify). r and p may alias.
 * -------------------------------------------------------------------------- */
	.equ	MA_Z1Z1, 0
	.equ	MA_U2,   32
	.equ	MA_S2,   64
	.equ	MA_H,    96
	.equ	MA_HH,   128
	.equ	MA_I,    160
	.equ	MA_J,    192
	.equ	MA_RV,   224
	.equ	MA_V,    256
	.equ	MA_T0,   288
	.equ	MA_X3,   320
	.equ	MA_Y3,   352
	.equ	MA_Z3,   384
	.equ	MA_R,    416
	.equ	MA_P,    424
	.equ	MA_Q,    432
	.equ	MA_SZ,   448

	.p2align 4
	.globl hw_p256_point_madd_jac_bmi2_adx
	.type hw_p256_point_madd_jac_bmi2_adx, @function
hw_p256_point_madd_jac_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15

	/* Check P == infinity (Z1 == 0) */
	movq	64(%rsi), %rax
	orq	72(%rsi), %rax
	orq	80(%rsi), %rax
	orq	88(%rsi), %rax
	jnz	1f
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rdx), %rax
	movq	%rax, \off(%rdi)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, 64+\off(%rdi)
	.endr
	jmp	.Lmadd_done

1:
	subq	$MA_SZ, %rsp
	movq	%rdi, MA_R(%rsp)
	movq	%rsi, MA_P(%rsp)
	movq	%rdx, MA_Q(%rsp)

	/* Z1Z1 = Z1^2 */
	leaq	MA_Z1Z1(%rsp), %rdi
	leaq	64(%rsi), %rsi
	call	.Lp256_sqr_p_core

	/* U2 = q.x * Z1Z1 */
	leaq	MA_U2(%rsp), %rdi
	movq	MA_Q(%rsp), %rsi
	leaq	MA_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* S2 = q.y * Z1 * Z1Z1 */
	leaq	MA_T0(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$64, %rsi
	leaq	MA_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MA_S2(%rsp), %rdi
	movq	MA_Q(%rsp), %rsi
	addq	$32, %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* H = U2 - X1; RV = S2 - Y1 */
	leaq	MA_H(%rsp), %rdi
	leaq	MA_U2(%rsp), %rsi
	movq	MA_P(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MA_RV(%rsp), %rdi
	leaq	MA_S2(%rsp), %rsi
	movq	MA_P(%rsp), %rcx
	addq	$32, %rcx
	call	.Lp256_sub_p_core

	/* Public check: H == 0 -> P == Q or P == -Q */
	movq	MA_H+0(%rsp), %rax
	orq	MA_H+8(%rsp), %rax
	orq	MA_H+16(%rsp), %rax
	orq	MA_H+24(%rsp), %rax
	jnz	2f
	movq	MA_RV+0(%rsp), %rax
	orq	MA_RV+8(%rsp), %rax
	orq	MA_RV+16(%rsp), %rax
	orq	MA_RV+24(%rsp), %rax
	jnz	3f
	/* P == Q: double P */
	movq	MA_R(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$MA_SZ, %rsp
	call	.Lp256_dbl_jac_core
	jmp	.Lmadd_done
3:
	/* P == -Q: infinity (0, R, 0) */
	movq	MA_R(%rsp), %rdi
	xorl	%eax, %eax
	.irp off, 0, 8, 16, 24, 64, 72, 80, 88
	movq	%rax, \off(%rdi)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, 32+\off(%rdi)
	.endr
	addq	$MA_SZ, %rsp
	jmp	.Lmadd_done

2:
	/* HH = H^2; I = 4 * HH; J = H * I */
	leaq	MA_HH(%rsp), %rdi
	leaq	MA_H(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MA_I(%rsp), %rdi
	leaq	MA_HH(%rsp), %rsi
	leaq	MA_HH(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_I(%rsp), %rdi
	leaq	MA_I(%rsp), %rsi
	leaq	MA_I(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_J(%rsp), %rdi
	leaq	MA_H(%rsp), %rsi
	leaq	MA_I(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* RV = 2 * (S2 - Y1) */
	leaq	MA_RV(%rsp), %rdi
	leaq	MA_RV(%rsp), %rsi
	leaq	MA_RV(%rsp), %rcx
	call	.Lp256_add_p_core

	/* V = X1 * I */
	leaq	MA_V(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	leaq	MA_I(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* X3 = RV^2 - J - 2*V */
	leaq	MA_X3(%rsp), %rdi
	leaq	MA_RV(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MA_X3(%rsp), %rdi
	leaq	MA_X3(%rsp), %rsi
	leaq	MA_J(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MA_T0(%rsp), %rdi
	leaq	MA_V(%rsp), %rsi
	leaq	MA_V(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_X3(%rsp), %rdi
	leaq	MA_X3(%rsp), %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Y3 = RV * (V - X3) - 2 * Y1 * J */
	leaq	MA_T0(%rsp), %rdi
	leaq	MA_V(%rsp), %rsi
	leaq	MA_X3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MA_Y3(%rsp), %rdi
	leaq	MA_RV(%rsp), %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MA_T0(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$32, %rsi
	leaq	MA_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MA_T0(%rsp), %rdi
	leaq	MA_T0(%rsp), %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_Y3(%rsp), %rdi
	leaq	MA_Y3(%rsp), %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Z3 = (Z1 + H)^2 - Z1Z1 - HH */
	leaq	MA_T0(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$64, %rsi
	leaq	MA_H(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_Z3(%rsp), %rdi
	leaq	MA_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MA_Z3(%rsp), %rdi
	leaq	MA_Z3(%rsp), %rsi
	leaq	MA_Z1Z1(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MA_Z3(%rsp), %rdi
	leaq	MA_Z3(%rsp), %rsi
	leaq	MA_HH(%rsp), %rcx
	call	.Lp256_sub_p_core

	movq	MA_R(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	MA_X3+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr
	addq	$MA_SZ, %rsp

.Lmadd_done:
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_point_madd_jac_bmi2_adx, .-hw_p256_point_madd_jac_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_point_add_jac_bmi2_adx(r[12], p[12], q[12])
 * Complete-branching Jacobian addition (add-2007-bl): 11M + 5S.
 * Public inputs only (used by hw_p256_verify). r, p, q may alias.
 * -------------------------------------------------------------------------- */
	.equ	AJ_Z1Z1, 0
	.equ	AJ_Z2Z2, 32
	.equ	AJ_U1,   64
	.equ	AJ_U2,   96
	.equ	AJ_S1,   128
	.equ	AJ_S2,   160
	.equ	AJ_H,    192
	.equ	AJ_I,    224
	.equ	AJ_J,    256
	.equ	AJ_RR,   288
	.equ	AJ_V,    320
	.equ	AJ_T0,   352
	.equ	AJ_X3,   384
	.equ	AJ_Y3,   416
	.equ	AJ_Z3,   448
	.equ	AJ_R,    480
	.equ	AJ_P,    488
	.equ	AJ_Q,    496
	.equ	AJ_SZ,   512

	.p2align 4
	.globl hw_p256_point_add_jac_bmi2_adx
	.type hw_p256_point_add_jac_bmi2_adx, @function
hw_p256_point_add_jac_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15

	movq	64(%rsi), %rax
	orq	72(%rsi), %rax
	orq	80(%rsi), %rax
	orq	88(%rsi), %rax
	jnz	1f
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	\off(%rdx), %rax
	movq	%rax, \off(%rdi)
	.endr
	jmp	.Laj_done

1:
	movq	64(%rdx), %rax
	orq	72(%rdx), %rax
	orq	80(%rdx), %rax
	orq	88(%rdx), %rax
	jnz	2f
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	\off(%rsi), %rax
	movq	%rax, \off(%rdi)
	.endr
	jmp	.Laj_done

2:
	subq	$AJ_SZ, %rsp
	movq	%rdi, AJ_R(%rsp)
	movq	%rsi, AJ_P(%rsp)
	movq	%rdx, AJ_Q(%rsp)

	/* Z1Z1 = Z1^2; Z2Z2 = Z2^2 */
	leaq	AJ_Z1Z1(%rsp), %rdi
	leaq	64(%rsi), %rsi
	call	.Lp256_sqr_p_core
	leaq	AJ_Z2Z2(%rsp), %rdi
	movq	AJ_Q(%rsp), %rsi
	addq	$64, %rsi
	call	.Lp256_sqr_p_core

	/* U1 = X1 * Z2Z2; U2 = X2 * Z1Z1 */
	leaq	AJ_U1(%rsp), %rdi
	movq	AJ_P(%rsp), %rsi
	leaq	AJ_Z2Z2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_U2(%rsp), %rdi
	movq	AJ_Q(%rsp), %rsi
	leaq	AJ_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* S1 = Y1 * Z2 * Z2Z2; S2 = Y2 * Z1 * Z1Z1 */
	leaq	AJ_T0(%rsp), %rdi
	movq	AJ_Q(%rsp), %rsi
	addq	$64, %rsi
	leaq	AJ_Z2Z2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_S1(%rsp), %rdi
	movq	AJ_P(%rsp), %rsi
	addq	$32, %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_T0(%rsp), %rdi
	movq	AJ_P(%rsp), %rsi
	addq	$64, %rsi
	leaq	AJ_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_S2(%rsp), %rdi
	movq	AJ_Q(%rsp), %rsi
	addq	$32, %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* H = U2 - U1; RR = S2 - S1 */
	leaq	AJ_H(%rsp), %rdi
	leaq	AJ_U2(%rsp), %rsi
	leaq	AJ_U1(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	AJ_RR(%rsp), %rdi
	leaq	AJ_S2(%rsp), %rsi
	leaq	AJ_S1(%rsp), %rcx
	call	.Lp256_sub_p_core

	movq	AJ_H+0(%rsp), %rax
	orq	AJ_H+8(%rsp), %rax
	orq	AJ_H+16(%rsp), %rax
	orq	AJ_H+24(%rsp), %rax
	jnz	3f
	movq	AJ_RR+0(%rsp), %rax
	orq	AJ_RR+8(%rsp), %rax
	orq	AJ_RR+16(%rsp), %rax
	orq	AJ_RR+24(%rsp), %rax
	jnz	4f
	movq	AJ_R(%rsp), %rdi
	movq	AJ_P(%rsp), %rsi
	addq	$AJ_SZ, %rsp
	call	.Lp256_dbl_jac_core
	jmp	.Laj_done
4:
	movq	AJ_R(%rsp), %rdi
	xorl	%eax, %eax
	.irp off, 0, 8, 16, 24, 64, 72, 80, 88
	movq	%rax, \off(%rdi)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, 32+\off(%rdi)
	.endr
	addq	$AJ_SZ, %rsp
	jmp	.Laj_done

3:
	/* I = (2 * H)^2; J = H * I; RR = 2 * RR; V = U1 * I */
	leaq	AJ_T0(%rsp), %rdi
	leaq	AJ_H(%rsp), %rsi
	leaq	AJ_H(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	AJ_I(%rsp), %rdi
	leaq	AJ_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	AJ_J(%rsp), %rdi
	leaq	AJ_H(%rsp), %rsi
	leaq	AJ_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_RR(%rsp), %rdi
	leaq	AJ_RR(%rsp), %rsi
	leaq	AJ_RR(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	AJ_V(%rsp), %rdi
	leaq	AJ_U1(%rsp), %rsi
	leaq	AJ_I(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* X3 = RR^2 - J - 2*V */
	leaq	AJ_X3(%rsp), %rdi
	leaq	AJ_RR(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	AJ_X3(%rsp), %rdi
	leaq	AJ_X3(%rsp), %rsi
	leaq	AJ_J(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	AJ_T0(%rsp), %rdi
	leaq	AJ_V(%rsp), %rsi
	leaq	AJ_V(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	AJ_X3(%rsp), %rdi
	leaq	AJ_X3(%rsp), %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Y3 = RR * (V - X3) - 2 * S1 * J */
	leaq	AJ_T0(%rsp), %rdi
	leaq	AJ_V(%rsp), %rsi
	leaq	AJ_X3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	AJ_Y3(%rsp), %rdi
	leaq	AJ_RR(%rsp), %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_T0(%rsp), %rdi
	leaq	AJ_S1(%rsp), %rsi
	leaq	AJ_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	AJ_T0(%rsp), %rdi
	leaq	AJ_T0(%rsp), %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	AJ_Y3(%rsp), %rdi
	leaq	AJ_Y3(%rsp), %rsi
	leaq	AJ_T0(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Z3 = ((Z1 + Z2)^2 - Z1Z1 - Z2Z2) * H */
	leaq	AJ_T0(%rsp), %rdi
	movq	AJ_P(%rsp), %rsi
	addq	$64, %rsi
	movq	AJ_Q(%rsp), %rcx
	addq	$64, %rcx
	call	.Lp256_add_p_core
	leaq	AJ_Z3(%rsp), %rdi
	leaq	AJ_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	AJ_Z3(%rsp), %rdi
	leaq	AJ_Z3(%rsp), %rsi
	leaq	AJ_Z1Z1(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	AJ_Z3(%rsp), %rdi
	leaq	AJ_Z3(%rsp), %rsi
	leaq	AJ_Z2Z2(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	AJ_Z3(%rsp), %rdi
	leaq	AJ_Z3(%rsp), %rsi
	leaq	AJ_H(%rsp), %rcx
	call	.Lp256_mul_p_core

	movq	AJ_R(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	AJ_X3+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr
	addq	$AJ_SZ, %rsp

.Laj_done:
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_point_add_jac_bmi2_adx, .-hw_p256_point_add_jac_bmi2_adx

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mul_g_bmi2_adx(x[4], y[4], z[4], k[4], table[][8])
 * Constant-time fixed-base scalar multiplication k * G for 1 <= k < n.
 * Uses w=6 signed Booth recoding over 43 precomputed affine Montgomery windows
 * (windows 0..41: 32 entries each; window 42: 16 entries) and Jacobian+Affine
 * mixed addition (madd-2007-bl). Zero doublings, zero secret branches, zero
 * secret-indexed memory loads. Stack workspace is wiped before returning.
 *
 * For 1 <= k < n, Booth w=6 satisfies acc != +-Q at every window i = 0..42.
 * Edge cases acc == infinity and digit == 0 are handled branchlessly via masks.
 * -------------------------------------------------------------------------- */
	.equ	MG_ACC_X, 0
	.equ	MG_ACC_Y, 32
	.equ	MG_ACC_Z, 64
	.equ	MG_QX,    96
	.equ	MG_QY,    128
	.equ	MG_Z1Z1,  160
	.equ	MG_U2,    192
	.equ	MG_S2,    224
	.equ	MG_H,     256
	.equ	MG_HH,    288
	.equ	MG_I,     320
	.equ	MG_J,     352
	.equ	MG_RV,    384
	.equ	MG_V,     416
	.equ	MG_T0,    448
	.equ	MG_X3,    480
	.equ	MG_Y3,    512
	.equ	MG_Z3,    544
	.equ	MG_K,     576	/* 40 bytes: k[0..3] + zero guard qword */
	.equ	MG_OUT_X, 616
	.equ	MG_OUT_Y, 624
	.equ	MG_OUT_Z, 632
	.equ	MG_TAB,   640
	.equ	MG_WIN,   648
	.equ	MG_MAG,   656
	.equ	MG_SZ,    672

	.p2align 4
	.globl hw_p256_mul_g_bmi2_adx
	.type hw_p256_mul_g_bmi2_adx, @function
hw_p256_mul_g_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$MG_SZ, %rsp

	movq	%rdi, MG_OUT_X(%rsp)
	movq	%rsi, MG_OUT_Y(%rsp)
	movq	%rdx, MG_OUT_Z(%rsp)
	movq	%r8,  MG_TAB(%rsp)

	/* Copy k[0..3] with zero guard qword at MG_K+32 */
	movq	0(%rcx), %rax
	movq	%rax, MG_K+0(%rsp)
	movq	8(%rcx), %rax
	movq	%rax, MG_K+8(%rsp)
	movq	16(%rcx), %rax
	movq	%rax, MG_K+16(%rsp)
	movq	24(%rcx), %rax
	movq	%rax, MG_K+24(%rsp)
	xorl	%eax, %eax
	movq	%rax, MG_K+32(%rsp)

	/* Window 0: b = (k[0] << 1) & 0x7f -> sign, mag in 0..32 */
	movq	MG_K+0(%rsp), %rax
	shlq	$1, %rax
	andl	$0x7f, %eax
	movl	%eax, %ebx
	shrl	$6, %ebx		/* sign in {0, 1} */
	andl	$0x3f, %eax		/* d in 0..63 */
	movl	%eax, %ecx
	xorl	$0x3f, %ecx
	testl	%ebx, %ebx
	cmovnzq	%rcx, %rax
	incq	%rax
	shrq	$1, %rax		/* mag in 0..32 */
	movq	%rax, MG_MAG(%rsp)

	/* Linear constant-time scan of window 0 (32 entries at MG_TAB) */
	xorl	%r8d, %r8d
	xorl	%r9d, %r9d
	xorl	%r10d, %r10d
	xorl	%r11d, %r11d
	xorl	%r12d, %r12d
	xorl	%r13d, %r13d
	xorl	%r14d, %r14d
	xorl	%r15d, %r15d
	movq	MG_TAB(%rsp), %rsi
	movl	$1, %ecx
	.p2align 4
.Lmg_scan0:
	movq	%rcx, %rdx
	xorq	%rax, %rdx
	subq	$1, %rdx
	sbbq	%rdx, %rdx		/* -1 iff j == mag */
	movq	0(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r8
	movq	8(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r9
	movq	16(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r10
	movq	24(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r11
	movq	32(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r12
	movq	40(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r13
	movq	48(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r14
	movq	56(%rsi), %rdi
	andq	%rdx, %rdi
	orq	%rdi, %r15
	addq	$64, %rsi
	incl	%ecx
	cmpl	$33, %ecx
	jne	.Lmg_scan0
	movq	%rsi, MG_TAB(%rsp)

	/* Conditionally negate y if sign != 0 && y != 0 */
	movq	%r12, %rax
	orq	%r13, %rax
	orq	%r14, %rax
	orq	%r15, %rax
	testq	%rax, %rax
	movl	$0, %ecx
	cmovzq	%rcx, %rbx		/* rbx = (sign != 0 && y != 0) */
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r12, %rax
	sbbq	%r13, %rdx
	sbbq	%r14, %rcx
	sbbq	%r15, %rdi
	testq	%rbx, %rbx
	cmovnzq	%rax, %r12
	cmovnzq	%rdx, %r13
	cmovnzq	%rcx, %r14
	cmovnzq	%rdi, %r15

	/* acc = mag ? (qx, qy, R_MONT) : (0, R_MONT, 0) */
	movq	MG_MAG(%rsp), %rbx
	testq	%rbx, %rbx
	leaq	.Lp256_one_mont(%rip), %rsi
	movq	%r8, MG_ACC_X+0(%rsp)
	movq	%r9, MG_ACC_X+8(%rsp)
	movq	%r10, MG_ACC_X+16(%rsp)
	movq	%r11, MG_ACC_X+24(%rsp)
	movq	0(%rsi), %rax
	movq	8(%rsi), %rdx
	movq	16(%rsi), %rcx
	movq	24(%rsi), %rdi
	cmovzq	%rax, %r12
	cmovzq	%rdx, %r13
	cmovzq	%rcx, %r14
	cmovzq	%rdi, %r15
	movq	%r12, MG_ACC_Y+0(%rsp)
	movq	%r13, MG_ACC_Y+8(%rsp)
	movq	%r14, MG_ACC_Y+16(%rsp)
	movq	%r15, MG_ACC_Y+24(%rsp)
	movl	$0, %r8d		/* preserves ZF from testq %rbx, %rbx */
	cmovzq	%r8, %rax
	cmovzq	%r8, %rdx
	cmovzq	%r8, %rcx
	cmovzq	%r8, %rdi
	movq	%rax, MG_ACC_Z+0(%rsp)
	movq	%rdx, MG_ACC_Z+8(%rsp)
	movq	%rcx, MG_ACC_Z+16(%rsp)
	movq	%rdi, MG_ACC_Z+24(%rsp)

	/* Windows 1..42 */
	movq	$1, MG_WIN(%rsp)
	.p2align 4
.Lmg_loop:
	movq	MG_WIN(%rsp), %rcx
	/* bit_pos = 6 * win - 1 */
	leaq	(%rcx,%rcx,2), %rax
	leaq	-1(%rax,%rax), %rcx	/* bit_pos */
	movq	%rcx, %rax
	shrq	$6, %rax		/* qword index 0..3 */
	movq	MG_K(%rsp,%rax,8), %rdx
	movq	MG_K+8(%rsp,%rax,8), %r8
	shrdq	%cl, %r8, %rdx		/* uses low 6 bits of cl */
	andl	$0x7f, %edx

	movl	%edx, %ebx
	shrl	$6, %ebx		/* sign in {0, 1} */
	andl	$0x3f, %edx		/* d in 0..63 */
	movl	%edx, %ecx
	xorl	$0x3f, %ecx
	testl	%ebx, %ebx
	cmovnzq	%rcx, %rdx
	incq	%rdx
	shrq	$1, %rdx		/* mag in 0..32 (0..16 on win 42) */
	movq	%rdx, MG_MAG(%rsp)

	/* scan_end = (win == 42) ? 17 : 33 (public loop bound) */
	movl	$33, %ebp
	movl	$17, %ecx
	cmpq	$42, MG_WIN(%rsp)
	cmove	%ecx, %ebp

	xorl	%r8d, %r8d
	xorl	%r9d, %r9d
	xorl	%r10d, %r10d
	xorl	%r11d, %r11d
	xorl	%r12d, %r12d
	xorl	%r13d, %r13d
	xorl	%r14d, %r14d
	xorl	%r15d, %r15d
	movq	MG_TAB(%rsp), %rsi
	movl	$1, %ecx
	.p2align 4
.Lmg_scan:
	movq	%rcx, %rax
	xorq	%rdx, %rax
	subq	$1, %rax
	sbbq	%rax, %rax		/* -1 iff j == mag */
	movq	0(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r8
	movq	8(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r9
	movq	16(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r10
	movq	24(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r11
	movq	32(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r12
	movq	40(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r13
	movq	48(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r14
	movq	56(%rsi), %rdi
	andq	%rax, %rdi
	orq	%rdi, %r15
	addq	$64, %rsi
	incl	%ecx
	cmpl	%ebp, %ecx
	jne	.Lmg_scan
	movq	%rsi, MG_TAB(%rsp)

	/* Store qx */
	movq	%r8, MG_QX+0(%rsp)
	movq	%r9, MG_QX+8(%rsp)
	movq	%r10, MG_QX+16(%rsp)
	movq	%r11, MG_QX+24(%rsp)

	/* Conditional negate qy if sign != 0 && y != 0 */
	movq	%r12, %rax
	orq	%r13, %rax
	orq	%r14, %rax
	orq	%r15, %rax
	testq	%rax, %rax
	movl	$0, %ecx
	cmovzq	%rcx, %rbx
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r12, %rax
	sbbq	%r13, %rdx
	sbbq	%r14, %rcx
	sbbq	%r15, %rdi
	testq	%rbx, %rbx
	cmovnzq	%rax, %r12
	cmovnzq	%rdx, %r13
	cmovnzq	%rcx, %r14
	cmovnzq	%rdi, %r15
	movq	%r12, MG_QY+0(%rsp)
	movq	%r13, MG_QY+8(%rsp)
	movq	%r14, MG_QY+16(%rsp)
	movq	%r15, MG_QY+24(%rsp)

	/* Unconditional mixed Jacobian+Affine addition: madd-2007-bl (7M + 4S) */
	/* Z1Z1 = Z1^2 */
	leaq	MG_Z1Z1(%rsp), %rdi
	leaq	MG_ACC_Z(%rsp), %rsi
	call	.Lp256_sqr_p_core
	/* U2 = qx * Z1Z1 */
	leaq	MG_U2(%rsp), %rdi
	leaq	MG_QX(%rsp), %rsi
	leaq	MG_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* S2 = qy * Z1 * Z1Z1 */
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Z(%rsp), %rsi
	leaq	MG_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_S2(%rsp), %rdi
	leaq	MG_QY(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* H = U2 - X1; HH = H^2; I = 4 * HH; J = H * I */
	leaq	MG_H(%rsp), %rdi
	leaq	MG_U2(%rsp), %rsi
	leaq	MG_ACC_X(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MG_HH(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MG_I(%rsp), %rdi
	leaq	MG_HH(%rsp), %rsi
	leaq	MG_HH(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MG_I(%rsp), %rdi
	leaq	MG_I(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MG_J(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* RV = 2 * (S2 - Y1) */
	leaq	MG_RV(%rsp), %rdi
	leaq	MG_S2(%rsp), %rsi
	leaq	MG_ACC_Y(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MG_RV(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	leaq	MG_RV(%rsp), %rcx
	call	.Lp256_add_p_core
	/* V = X1 * I */
	leaq	MG_V(%rsp), %rdi
	leaq	MG_ACC_X(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* X3 = RV^2 - J - 2*V */
	leaq	MG_X3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MG_X3(%rsp), %rdi
	leaq	MG_X3(%rsp), %rsi
	leaq	MG_J(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_V(%rsp), %rsi
	leaq	MG_V(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MG_X3(%rsp), %rdi
	leaq	MG_X3(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_sub_p_core
	/* Y3 = RV * (V - X3) - 2 * Y1 * J */
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_V(%rsp), %rsi
	leaq	MG_X3(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MG_Y3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Y(%rsp), %rsi
	leaq	MG_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_T0(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MG_Y3(%rsp), %rdi
	leaq	MG_Y3(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_sub_p_core
	/* Z3 = (Z1 + H)^2 - Z1Z1 - HH */
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Z(%rsp), %rsi
	leaq	MG_H(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MG_Z3(%rsp), %rdi
	leaq	MG_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MG_Z3(%rsp), %rdi
	leaq	MG_Z3(%rsp), %rsi
	leaq	MG_Z1Z1(%rsp), %rcx
	call	.Lp256_sub_p_core
	leaq	MG_Z3(%rsp), %rdi
	leaq	MG_Z3(%rsp), %rsi
	leaq	MG_HH(%rsp), %rcx
	call	.Lp256_sub_p_core

	/* Branchless double select:
	 *   tmp = (ACC_Z == 0) ? (qx, qy, R_MONT) : (X3, Y3, Z3)
	 *   acc = (mag == 0)   ? acc              : tmp
	 */
	movq	MG_ACC_Z+0(%rsp), %rax
	orq	MG_ACC_Z+8(%rsp), %rax
	orq	MG_ACC_Z+16(%rsp), %rax
	orq	MG_ACC_Z+24(%rsp), %rax
	movq	MG_MAG(%rsp), %rbx	/* 0 iff q_zero */
	leaq	.Lp256_one_mont(%rip), %rsi

	.irp off, 0, 8, 16, 24
	testq	%rax, %rax		/* ZF = 1 iff acc_inf */
	movq	MG_X3+\off(%rsp), %r8
	movq	MG_QX+\off(%rsp), %r9
	cmovzq	%r9, %r8
	movq	MG_ACC_X+\off(%rsp), %r10
	testq	%rbx, %rbx
	cmovnzq	%r8, %r10
	movq	%r10, MG_ACC_X+\off(%rsp)

	testq	%rax, %rax
	movq	MG_Y3+\off(%rsp), %r8
	movq	MG_QY+\off(%rsp), %r9
	cmovzq	%r9, %r8
	movq	MG_ACC_Y+\off(%rsp), %r10
	testq	%rbx, %rbx
	cmovnzq	%r8, %r10
	movq	%r10, MG_ACC_Y+\off(%rsp)

	testq	%rax, %rax
	movq	MG_Z3+\off(%rsp), %r8
	movq	\off(%rsi), %r9
	cmovzq	%r9, %r8
	movq	MG_ACC_Z+\off(%rsp), %r10
	testq	%rbx, %rbx
	cmovnzq	%r8, %r10
	movq	%r10, MG_ACC_Z+\off(%rsp)
	.endr

	incq	MG_WIN(%rsp)
	cmpq	$43, MG_WIN(%rsp)
	jne	.Lmg_loop

	/* Write result (x, y, z) */
	movq	MG_OUT_X(%rsp), %rdi
	movq	MG_OUT_Y(%rsp), %rsi
	movq	MG_OUT_Z(%rsp), %rdx
	.irp off, 0, 8, 16, 24
	movq	MG_ACC_X+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	movq	MG_ACC_Y+\off(%rsp), %rax
	movq	%rax, \off(%rsi)
	movq	MG_ACC_Z+\off(%rsp), %rax
	movq	%rax, \off(%rdx)
	.endr

	/* Wipe stack workspace */
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(MG_SZ / 8), %ecx
	rep stosq

	addq	$MG_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mul_g_bmi2_adx, .-hw_p256_mul_g_bmi2_adx

	.section .rodata
	.p2align 3
.Lp256_p3:
	.quad	0xffffffff00000001
.Lp256_one_mont:
	.quad	0x0000000000000001
	.quad	0xffffffff00000000
	.quad	0xffffffffffffffff
	.quad	0x00000000fffffffe
.Lp256_b_mont:
	.quad	0xd89cdf6229c4bddf
	.quad	0xacf005cd78843090
	.quad	0xe5a220abf7212ed6
	.quad	0xdc30061d04874834
.Lp256_n_m:
	.quad	0xf3b9cac2fc632551
	.quad	0xbce6faada7179e84
	.quad	0xffffffffffffffff
	.quad	0xffffffff00000000
.Lp256_n_m0inv:
	.quad	0xccd1c8aaee00bc4f
.Lp256_n_one:
	.quad	0x0c46353d039cdaaf
	.quad	0x4319055258e8617b
	.quad	0x0000000000000000
	.quad	0x00000000ffffffff
.Lp256_n_m2:
	.quad	0xf3b9cac2fc63254f
	.quad	0xbce6faada7179e84

	.section .note.GNU-stack,"",@progbits
#endif
