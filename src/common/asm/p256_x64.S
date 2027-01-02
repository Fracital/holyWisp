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
	movabsq	$0xffffffff00000001, %rcx
	sbbq	%rcx, %r15
	sbbq	$0, %rbp		/* CF=1 means t < p, keep r8..r11 */

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%r14, %r10
	cmovncq	%r15, %r11
.endm

/* --------------------------------------------------------------------------
 * Inline macros for mod-p add / sub / double (zero call/ret overhead).
 * Inputs: dst, a, b are stack-frame offsets (e.g. DJ_X1(%rsp)) or mem refs.
 * Clobbers: rax, rcx, rdx, rsi, rdi, r8..r13.
 * -------------------------------------------------------------------------- */
.macro P256_ADD_P_OFF dst, a, b
	movq	\a+0(%rsp), %r8
	movq	\a+8(%rsp), %r9
	movq	\a+16(%rsp), %r10
	movq	\a+24(%rsp), %r11
	xorl	%eax, %eax
	addq	\b+0(%rsp), %r8
	adcq	\b+8(%rsp), %r9
	adcq	\b+16(%rsp), %r10
	adcq	\b+24(%rsp), %r11
	adcq	$0, %rax

	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %rsi
	movq	%r11, %rdx
	subq	$-1, %r12
	movl	$0xffffffff, %ecx
	sbbq	%rcx, %r13
	sbbq	$0, %rsi
	movabsq	$0xffffffff00000001, %rdi
	sbbq	%rdi, %rdx
	sbbq	$0, %rax

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%rsi, %r10
	cmovncq	%rdx, %r11

	movq	%r8, \dst+0(%rsp)
	movq	%r9, \dst+8(%rsp)
	movq	%r10, \dst+16(%rsp)
	movq	%r11, \dst+24(%rsp)
.endm

.macro P256_DBL_P_OFF dst, a
	movq	\a+0(%rsp), %r8
	movq	\a+8(%rsp), %r9
	movq	\a+16(%rsp), %r10
	movq	\a+24(%rsp), %r11
	xorl	%eax, %eax
	addq	%r8, %r8
	adcq	%r9, %r9
	adcq	%r10, %r10
	adcq	%r11, %r11
	adcq	$0, %rax

	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %rsi
	movq	%r11, %rdx
	subq	$-1, %r12
	movl	$0xffffffff, %ecx
	sbbq	%rcx, %r13
	sbbq	$0, %rsi
	movabsq	$0xffffffff00000001, %rdi
	sbbq	%rdi, %rdx
	sbbq	$0, %rax

	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%rsi, %r10
	cmovncq	%rdx, %r11

	movq	%r8, \dst+0(%rsp)
	movq	%r9, \dst+8(%rsp)
	movq	%r10, \dst+16(%rsp)
	movq	%r11, \dst+24(%rsp)
.endm

.macro P256_SUB_P_OFF dst, a, b
	movq	\a+0(%rsp), %r8
	movq	\a+8(%rsp), %r9
	movq	\a+16(%rsp), %r10
	movq	\a+24(%rsp), %r11
	subq	\b+0(%rsp), %r8
	sbbq	\b+8(%rsp), %r9
	sbbq	\b+16(%rsp), %r10
	sbbq	\b+24(%rsp), %r11
	sbbq	%rax, %rax

	movq	%rax, %r12
	movl	$0xffffffff, %ecx
	andq	%rax, %rcx
	movabsq	$0xffffffff00000001, %rdx
	andq	%rax, %rdx
	addq	%r12, %r8
	adcq	%rcx, %r9
	adcq	$0, %r10
	adcq	%rdx, %r11

	movq	%r8, \dst+0(%rsp)
	movq	%r9, \dst+8(%rsp)
	movq	%r10, \dst+16(%rsp)
	movq	%r11, \dst+24(%rsp)
.endm

/* --------------------------------------------------------------------------
 * Register-chained mod-p macros operating directly on (r8..r11).
 * Avoids reloading the accumulator from stack after .Lp256_mul_p_core /
 * .Lp256_sqr_p_core. Clobbers: rax, rcx, rdx, rsi, rdi, r12, r13.
 * -------------------------------------------------------------------------- */
.macro P256_STORE_REG dst
	movq	%r8, \dst+0(%rsp)
	movq	%r9, \dst+8(%rsp)
	movq	%r10, \dst+16(%rsp)
	movq	%r11, \dst+24(%rsp)
.endm

.macro P256_LOAD_REG src
	movq	\src+0(%rsp), %r8
	movq	\src+8(%rsp), %r9
	movq	\src+16(%rsp), %r10
	movq	\src+24(%rsp), %r11
.endm

.macro P256_DBL_REG
	xorl	%eax, %eax
	addq	%r8, %r8
	adcq	%r9, %r9
	adcq	%r10, %r10
	adcq	%r11, %r11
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
.endm

.macro P256_ADD_REG_MEM mem
	xorl	%eax, %eax
	addq	\mem+0(%rsp), %r8
	adcq	\mem+8(%rsp), %r9
	adcq	\mem+16(%rsp), %r10
	adcq	\mem+24(%rsp), %r11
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
.endm

.macro P256_SUB_REG_MEM mem
	subq	\mem+0(%rsp), %r8
	sbbq	\mem+8(%rsp), %r9
	sbbq	\mem+16(%rsp), %r10
	sbbq	\mem+24(%rsp), %r11
	sbbq	%rax, %rax

	movq	%rax, %r12
	movl	$0xffffffff, %ecx
	andq	%rax, %rcx
	movq	.Lp256_p3(%rip), %rdx
	andq	%rax, %rdx
	addq	%r12, %r8
	adcq	%rcx, %r9
	adcq	$0, %r10
	adcq	%rdx, %r11
.endm

.macro P256_SUB_MEM_REG mem
	movq	\mem+0(%rsp), %r12
	movq	\mem+8(%rsp), %r13
	movq	\mem+16(%rsp), %rsi
	movq	\mem+24(%rsp), %rdx
	subq	%r8, %r12
	sbbq	%r9, %r13
	sbbq	%r10, %rsi
	sbbq	%r11, %rdx
	sbbq	%rax, %rax

	movq	%rax, %r8
	movl	$0xffffffff, %ecx
	andq	%rax, %rcx
	movq	.Lp256_p3(%rip), %r11
	andq	%rax, %r11
	addq	%r12, %r8
	adcq	%r13, %rcx
	adcq	$0, %rsi
	adcq	%rdx, %r11
	movq	%rcx, %r9
	movq	%rsi, %r10
.endm

/* In-place Jacobian doubling dbl-2001-b (a=-3, Z3=2*Y1*Z1): 3M + 5S, register-chained. */
.macro P256_DBL_JAC_IP acc, s0, s1, s2, s3, s4, s5, s6
	/* s0 = delta = Z1^2 */
	leaq	\s0(%rsp), %rdi
	leaq	\acc+64(%rsp), %rsi
	call	.Lp256_sqr_p_core
	/* s5 = X1 - delta */
	P256_SUB_MEM_REG \acc+0
	P256_STORE_REG \s5
	/* s6 = X1 + delta */
	P256_LOAD_REG \s0
	P256_ADD_REG_MEM \acc+0
	P256_STORE_REG \s6
	/* s1 = gamma = Y1^2 */
	leaq	\s1(%rsp), %rdi
	leaq	\acc+32(%rsp), %rsi
	call	.Lp256_sqr_p_core
	/* beta = X1 * gamma; s2 = 4*beta; s3 = 8*beta */
	leaq	\s2(%rsp), %rdi
	leaq	\acc+0(%rsp), %rsi
	leaq	\s1(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s2
	P256_DBL_REG
	P256_STORE_REG \s3
	/* Z3 = 2 * Y1 * Z1 -> acc+64 */
	leaq	\acc+64(%rsp), %rdi
	leaq	\acc+32(%rsp), %rsi
	leaq	\acc+64(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_REG
	P256_STORE_REG \acc+64
	/* alpha = 3 * (X1 - delta) * (X1 + delta) -> s4 */
	leaq	\s4(%rsp), %rdi
	leaq	\s5(%rsp), %rsi
	leaq	\s6(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_REG
	P256_ADD_REG_MEM \s4
	P256_STORE_REG \s4
	/* X3 = alpha^2 - 8*beta -> acc+0 */
	leaq	\acc+0(%rsp), %rdi
	leaq	\s4(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_REG_MEM \s3
	P256_STORE_REG \acc+0
	/* s5 = 4*beta - X3 */
	P256_SUB_MEM_REG \s2
	P256_STORE_REG \s5
	/* s6 = 8 * gamma^2 */
	leaq	\s6(%rsp), %rdi
	leaq	\s1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_REG
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s6
	/* Y3 = alpha * (4*beta - X3) - 8*gamma^2 -> acc+32 */
	leaq	\acc+32(%rsp), %rdi
	leaq	\s4(%rsp), %rsi
	leaq	\s5(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM \s6
	P256_STORE_REG \acc+32
.endm

/* In-place public mixed Jacobian+Affine addition (madd-2007-bl: 7M + 4S). */
.macro P256_MADD_JAC_IP acc, ga, s0, s1, s2, s3, s4, s5, s6, s7, s8, lbl_id
	/* Check acc.Z == 0 */
	movq	\acc+64(%rsp), %rax
	orq	\acc+72(%rsp), %rax
	orq	\acc+80(%rsp), %rax
	orq	\acc+88(%rsp), %rax
	jnz	.Lmip_go_\lbl_id
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\ga+\off(%rsp), %rax
	movq	%rax, \acc+\off(%rsp)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, \acc+64+\off(%rsp)
	.endr
	jmp	.Lmip_end_\lbl_id
.Lmip_go_\lbl_id:
	/* s0 = Z1Z1 = Z1^2 */
	leaq	\s0(%rsp), %rdi
	leaq	\acc+64(%rsp), %rsi
	call	.Lp256_sqr_p_core
	/* s7 = Z1 * Z1Z1 */
	leaq	\s7(%rsp), %rdi
	leaq	\acc+64(%rsp), %rsi
	leaq	\s0(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* s1 = H = qx * Z1Z1 - X1 */
	leaq	\s1(%rsp), %rdi
	leaq	\ga+0(%rsp), %rsi
	leaq	\s0(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM \acc+0
	P256_STORE_REG \s1
	/* s5 = R = qy * Z1 * Z1Z1 - Y1 */
	leaq	\s5(%rsp), %rdi
	leaq	\ga+32(%rsp), %rsi
	leaq	\s7(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM \acc+32
	P256_STORE_REG \s5
	/* Check H == 0 */
	movq	\s1+0(%rsp), %rax
	orq	\s1+8(%rsp), %rax
	orq	\s1+16(%rsp), %rax
	orq	\s1+24(%rsp), %rax
	jnz	.Lmip_add_\lbl_id
	movq	\s5+0(%rsp), %rax
	orq	\s5+8(%rsp), %rax
	orq	\s5+16(%rsp), %rax
	orq	\s5+24(%rsp), %rax
	jnz	.Lmip_inf_\lbl_id
	P256_DBL_JAC_IP \acc, \s0, \s1, \s2, \s3, \s4, \s5, \s6
	jmp	.Lmip_end_\lbl_id
.Lmip_inf_\lbl_id:
	xorl	%eax, %eax
	.irp off, 0, 8, 16, 24, 64, 72, 80, 88
	movq	%rax, \acc+\off(%rsp)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, \acc+32+\off(%rsp)
	.endr
	jmp	.Lmip_end_\lbl_id
.Lmip_add_\lbl_id:
	/* s5 = RV = 2 * R */
	P256_LOAD_REG \s5
	P256_DBL_REG
	P256_STORE_REG \s5
	/* s2 = HH = H^2; s3 = I = 4*HH */
	leaq	\s2(%rsp), %rdi
	leaq	\s1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s3
	/* s4 = J = H * I */
	leaq	\s4(%rsp), %rdi
	leaq	\s1(%rsp), %rsi
	leaq	\s3(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* s6 = V = X1 * I */
	leaq	\s6(%rsp), %rdi
	leaq	\acc+0(%rsp), %rsi
	leaq	\s3(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* s7 = 2 * Y1 * J */
	leaq	\s7(%rsp), %rdi
	leaq	\acc+32(%rsp), %rsi
	leaq	\s4(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_REG
	P256_STORE_REG \s7
	/* X3 = RV^2 - J - 2*V -> acc+0 (X1 is dead) */
	leaq	\acc+0(%rsp), %rdi
	leaq	\s5(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_REG_MEM \s4
	P256_SUB_REG_MEM \s6
	P256_SUB_REG_MEM \s6
	P256_STORE_REG \acc+0
	/* s8 = V - X3 */
	P256_SUB_MEM_REG \s6
	P256_STORE_REG \s8
	/* Z3 = (Z1 + H)^2 - Z1Z1 - HH -> acc+64 */
	P256_LOAD_REG \acc+64
	P256_ADD_REG_MEM \s1
	P256_STORE_REG \acc+64
	leaq	\acc+64(%rsp), %rdi
	leaq	\acc+64(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_REG_MEM \s0
	P256_SUB_REG_MEM \s2
	P256_STORE_REG \acc+64
	/* Y3 = RV * (V - X3) - 2*Y1*J -> acc+32 */
	leaq	\acc+32(%rsp), %rdi
	leaq	\s5(%rsp), %rsi
	leaq	\s8(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM \s7
	P256_STORE_REG \acc+32
.Lmip_end_\lbl_id:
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
 * Macro: P256_REDC_N_STEP q_src, a0, a1, a2, a3, a4
 * One SOS reduction step mod n (m_ptr in %rbp, m0inv in %rdi).
 * Clobbers: rax, rbx, rcx, rdx.
 * -------------------------------------------------------------------------- */
.macro P256_REDC_N_STEP q_src, a0, a1, a2, a3, a4
	movq	\q_src, %rdx
	imulq	%rdi, %rdx
	xorl	%eax, %eax
	mulxq	0(%rbp), %rcx, %rbx
	adcxq	%rcx, \a0
	adoxq	%rbx, \a1
	mulxq	8(%rbp), %rcx, %rbx
	adcxq	%rcx, \a1
	adoxq	%rbx, \a2
	mulxq	16(%rbp), %rcx, %rbx
	adcxq	%rcx, \a2
	adoxq	%rbx, \a3
	mulxq	24(%rbp), %rcx, %rbx
	adcxq	%rcx, \a3
	adoxq	%rbx, \a4
	adcxq	%rax, \a4
.endm

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sqr_n_core
 * Dedicated 10-mulx squaring + CIOS/SOS reduction mod group order n.
 * rdi = out[4], rsi = a[4] (may alias freely).
 * Uses register-resident operands & dual-carry chain with zero setc/seto.
 * Clobbers: rax, rbx, rbp, rcx, rdx, r8..r15, rsi, rdi
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sqr_n_core:
	pushq	%rdi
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

	/* Add diagonal squares */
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

	/* 4-round SOS reduction mod n into (r12..r15, rsi) */
	leaq	.Lp256_n_m(%rip), %rbp
	movq	.Lp256_n_m0inv(%rip), %rdi
	xorl	%esi, %esi

	/* Round 0: r8 -> zero; carry out CF+OF into r13..rsi */
	P256_REDC_N_STEP %r8, %r8, %r9, %r10, %r11, %r12
	setc	%al
	seto	%cl
	addb	%cl, %al
	movzbl	%al, %eax
	addq	%rax, %r13
	adcq	$0, %r14
	adcq	$0, %r15
	adcq	$0, %rsi

	/* Round 1 */
	P256_REDC_N_STEP %r9, %r9, %r10, %r11, %r12, %r13
	setc	%al
	seto	%cl
	addb	%cl, %al
	movzbl	%al, %eax
	addq	%rax, %r14
	adcq	$0, %r15
	adcq	$0, %rsi

	/* Round 2 */
	P256_REDC_N_STEP %r10, %r10, %r11, %r12, %r13, %r14
	setc	%al
	seto	%cl
	addb	%cl, %al
	movzbl	%al, %eax
	addq	%rax, %r15
	adcq	$0, %rsi

	/* Round 3 */
	P256_REDC_N_STEP %r11, %r11, %r12, %r13, %r14, %r15
	setc	%al
	seto	%cl
	addb	%cl, %al
	movzbl	%al, %eax
	addq	%rax, %rsi

	/* Conditional subtract n from (r12, r13, r14, r15, rsi) */
	movq	%r12, %r8
	movq	%r13, %r9
	movq	%r14, %r10
	movq	%r15, %r11
	subq	0(%rbp), %r12
	sbbq	8(%rbp), %r13
	sbbq	16(%rbp), %r14
	sbbq	24(%rbp), %r15
	sbbq	$0, %rsi
	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%r14, %r10
	cmovncq	%r15, %r11

	popq	%rdi
	movq	%r8, 0(%rdi)
	movq	%r9, 8(%rdi)
	movq	%r10, 16(%rdi)
	movq	%r11, 24(%rdi)
	ret

/* --------------------------------------------------------------------------
 * Internal: .Lp256_sqr_k_n
 * Squares [rsi] `ecx` times mod n into [rdi] using dedicated 10-mulx sqr_n.
 * -------------------------------------------------------------------------- */
	.p2align 4
.Lp256_sqr_k_n:
	subq	$16, %rsp
	movl	%ecx, 0(%rsp)
	movq	%rdi, 8(%rsp)
	call	.Lp256_sqr_n_core
	decl	0(%rsp)
	jz	2f
	.p2align 4
1:
	movq	8(%rsp), %rdi
	movq	%rdi, %rsi
	call	.Lp256_sqr_n_core
	decl	0(%rsp)
	jnz	1b
2:
	addq	$16, %rsp
	ret

/* --------------------------------------------------------------------------
 * Bernstein-Yang safegcd62 (5x62 signed limbs, 10 batches = 620 >= 590 steps).
 * Constant-time for secret inputs (inv_p, inv_n): zero secret branches, zero
 * secret memory indexing, stack workspace wiped before return.
 * Public early-exit variants (inv_p_pub, inv_n_pub) are for verify only and
 * additionally use BMI1 tzcntq to skip runs of trailing zeros in g0.
 *
 * Returns a^(-1) * R^2 mod M (Montgomery inverse of Montgomery-form a).
 * If a == 0, returns 0.
 * -------------------------------------------------------------------------- */
.macro SG_DIVSTEPS62_CT
	movl	$1, %r8d		/* u = 1 */
	xorl	%r9d, %r9d		/* v = 0 */
	xorl	%r10d, %r10d		/* q = 0 */
	movl	$1, %r11d		/* r = 1 */
	movl	$62, %ecx
	.p2align 4
1:
	movq	%rsi, %rdi
	negq	%rdi
	movq	%r8, %r13
	negq	%r13
	movq	%r9, %r14
	negq	%r14
	movq	%r12, %rax
	negq	%rax

	testq	%r12, %r12
	cmovnsq	%rsi, %rdi
	cmovnsq	%r8, %r13
	cmovnsq	%r9, %r14

	movq	%r12, %rbx
	shrq	$63, %rbx
	andl	%edx, %ebx

	movq	%rdx, %rbp
	addq	%rdx, %rdi
	addq	%r10, %r13
	addq	%r11, %r14

	testl	$1, %edx
	cmovnzq	%rdi, %rdx
	movq	%r10, %rdi
	cmovnzq	%r13, %r10
	movq	%r11, %r15
	cmovnzq	%r14, %r11
	sarq	$1, %rdx

	testl	%ebx, %ebx
	cmovnzq	%rax, %r12
	cmovnzq	%rbp, %rsi
	cmovnzq	%rdi, %r8
	cmovnzq	%r15, %r9

	addq	%r8, %r8
	addq	%r9, %r9
	decq	%r12
	decl	%ecx
	jnz	1b
.endm

.macro SG_DIVSTEPS62_PUB
	movl	$1, %r8d		/* u = 1 */
	xorl	%r9d, %r9d		/* v = 0 */
	xorl	%r10d, %r10d		/* q = 0 */
	movl	$1, %r11d		/* r = 1 */
	movl	$62, %ebp		/* rem = 62 */
	movabsq	$0x3fffffffffffffff, %r15
	.p2align 4
1:
	testl	%ebp, %ebp
	jz	3f
	movq	%rdx, %rax
	andq	%r15, %rax
	jnz	2f
	movl	%ebp, %ecx
	shlq	%cl, %r8
	shlq	%cl, %r9
	subq	%rbp, %r12
	jmp	3f
2:
	tzcntq	%rax, %rcx
	cmpl	%ebp, %ecx
	cmovgl	%ebp, %ecx
	testl	%ecx, %ecx
	jz	4f
	sarq	%cl, %rdx
	shlq	%cl, %r8
	shlq	%cl, %r9
	subq	%rcx, %r12
	subl	%ecx, %ebp
	jz	3f
4:
	testq	%r12, %r12
	jns	5f
	negq	%r12
	movq	%rdx, %rax
	subq	%rsi, %rdx
	movq	%rax, %rsi
	movq	%r8, %rax
	movq	%r10, %r8
	subq	%rax, %r10
	movq	%r9, %rax
	movq	%r11, %r9
	subq	%rax, %r11
	jmp	6f
5:
	addq	%rsi, %rdx
	addq	%r8, %r10
	addq	%r9, %r11
6:
	sarq	$1, %rdx
	addq	%r8, %r8
	addq	%r9, %r9
	decq	%r12
	decl	%ebp
	jmp	1b
3:
.endm

.macro SG_MULADD_SHIFT_FG out_off, a_off, b_off, x_reg, y_reg
	movq	\a_off+0(%rsp), %rax
	imulq	\x_reg
	movq	%rax, %r8
	movq	%rdx, %r9
	movq	\b_off+0(%rsp), %rax
	imulq	\y_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	shrdq	$62, %r9, %r8
	sarq	$62, %r9
	.irp i, 1, 2, 3, 4
	movq	\a_off+(8*\i)(%rsp), %rax
	imulq	\x_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	\b_off+(8*\i)(%rsp), %rax
	imulq	\y_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	%r8, %rcx
	shlq	$2, %rcx
	shrq	$2, %rcx
	movq	%rcx, \out_off+(8*(\i-1))(%rsp)
	shrdq	$62, %r9, %r8
	sarq	$62, %r9
	.endr
	movq	%r8, \out_off+32(%rsp)
.endm

.macro SG_MULADD_SHIFT_DE out_off, a_off, b_off, x_reg, y_reg, m_sym, m0inv_val
	leaq	\m_sym(%rip), %rbp
	movq	\a_off+0(%rsp), %rax
	imulq	\x_reg
	movq	%rax, %r8
	movq	%rdx, %r9
	movq	\b_off+0(%rsp), %rax
	imulq	\y_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	%r8, %rcx
	.if \m0inv_val != 1
	movq	$\m0inv_val, %rax
	imulq	%rax, %rcx
	.endif
	shlq	$2, %rcx
	shrq	$2, %rcx
	movq	%rcx, %rsi
	movq	0(%rbp), %rax
	mulq	%rsi
	addq	%rax, %r8
	adcq	%rdx, %r9
	shrdq	$62, %r9, %r8
	sarq	$62, %r9
	.irp i, 1, 2, 3, 4
	movq	\a_off+(8*\i)(%rsp), %rax
	imulq	\x_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	\b_off+(8*\i)(%rsp), %rax
	imulq	\y_reg
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	(8*\i)(%rbp), %rax
	mulq	%rsi
	addq	%rax, %r8
	adcq	%rdx, %r9
	movq	%r8, %rcx
	shlq	$2, %rcx
	shrq	$2, %rcx
	movq	%rcx, \out_off+(8*(\i-1))(%rsp)
	shrdq	$62, %r9, %r8
	sarq	$62, %r9
	.endr
	movq	%r8, %rax
	sarq	$63, %rax
	movq	%rax, %rsi
	xorl	%ecx, %ecx
	.irp i, 0, 1, 2, 3
	movq	(8*\i)(%rbp), %rdx
	andq	%rsi, %rdx
	addq	\out_off+(8*\i)(%rsp), %rdx
	addq	%rcx, %rdx
	movq	%rdx, %rcx
	shrq	$62, %rcx
	shlq	$2, %rdx
	shrq	$2, %rdx
	movq	%rdx, \out_off+(8*\i)(%rsp)
	.endr
	movq	32(%rbp), %rdx
	andq	%rsi, %rdx
	addq	%r8, %rdx
	addq	%rcx, %rdx
	movq	%rdx, %r8

	movq	\out_off+0(%rsp), %rax
	subq	0(%rbp), %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	%rax, %r10
	movq	\out_off+8(%rsp), %rax
	subq	8(%rbp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	%rax, %r11
	movq	\out_off+16(%rsp), %rax
	subq	16(%rbp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	%rax, %rdi
	movq	\out_off+24(%rsp), %rax
	subq	24(%rbp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	%rax, %rsi
	movq	%r8, %rax
	subq	32(%rbp), %rax
	addq	%rcx, %rax
	testq	%rax, %rax
	movq	\out_off+0(%rsp), %rcx
	cmovsq	%rcx, %r10
	movq	%r10, \out_off+0(%rsp)
	movq	\out_off+8(%rsp), %rcx
	cmovsq	%rcx, %r11
	movq	%r11, \out_off+8(%rsp)
	movq	\out_off+16(%rsp), %rcx
	cmovsq	%rcx, %rdi
	movq	%rdi, \out_off+16(%rsp)
	movq	\out_off+24(%rsp), %rcx
	cmovsq	%rcx, %rsi
	movq	%rsi, \out_off+24(%rsp)
	cmovsq	%r8, %rax
	movq	%rax, \out_off+32(%rsp)
.endm

	.equ	SG_F,    0
	.equ	SG_G,    40
	.equ	SG_D,    80
	.equ	SG_E,    120
	.equ	SG_NF,   160
	.equ	SG_NG,   200
	.equ	SG_ND,   240
	.equ	SG_NE,   280
	.equ	SG_ETA,  320
	.equ	SG_OUT,  328
	.equ	SG_CNT,  336
	.equ	SG_SZ,   352

.macro SG_LOAD_4x64_TO_5x62 dst_off
	movq	0(%rsi), %rax
	movq	8(%rsi), %rbx
	movq	16(%rsi), %rcx
	movq	24(%rsi), %rdx
	movq	%rax, %r8
	shlq	$2, %r8
	shrq	$2, %r8
	movq	%r8, \dst_off+0(%rsp)
	movq	%rax, %r8
	shrdq	$62, %rbx, %r8
	shlq	$2, %r8
	shrq	$2, %r8
	movq	%r8, \dst_off+8(%rsp)
	movq	%rbx, %r8
	shrdq	$60, %rcx, %r8
	shlq	$2, %r8
	shrq	$2, %r8
	movq	%r8, \dst_off+16(%rsp)
	movq	%rcx, %r8
	shrdq	$58, %rdx, %r8
	shlq	$2, %r8
	shrq	$2, %r8
	movq	%r8, \dst_off+24(%rsp)
	shrq	$56, %rdx
	movq	%rdx, \dst_off+32(%rsp)
.endm

.macro SG_STORE_5x62_TO_4x64 src_off, dst_ptr
	movq	\src_off+0(%rsp), %r8
	movq	\src_off+8(%rsp), %r9
	movq	\src_off+16(%rsp), %r10
	movq	\src_off+24(%rsp), %r11
	movq	\src_off+32(%rsp), %rax
	movq	%r9, %rbx
	shlq	$62, %rbx
	orq	%rbx, %r8
	movq	%r8, 0(\dst_ptr)
	shrq	$2, %r9
	movq	%r10, %rbx
	shlq	$60, %rbx
	orq	%rbx, %r9
	movq	%r9, 8(\dst_ptr)
	shrq	$4, %r10
	movq	%r11, %rbx
	shlq	$58, %rbx
	orq	%rbx, %r10
	movq	%r10, 16(\dst_ptr)
	shrq	$6, %r11
	shlq	$56, %rax
	orq	%rax, %r11
	movq	%r11, 24(\dst_ptr)
.endm

.macro DEFINE_P256_SAFEGCD fname, m_sym, rr_sym, m0inv_val, is_pub
	.p2align 4
	.globl \fname
	.type \fname, @function
\fname:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$SG_SZ, %rsp
	movq	%rdi, SG_OUT(%rsp)
	SG_LOAD_4x64_TO_5x62 SG_G
	leaq	\m_sym(%rip), %rax
	leaq	\rr_sym(%rip), %rcx
	xorl	%edx, %edx
	.irp off, 0, 8, 16, 24, 32
	movq	\off(%rax), %r8
	movq	%r8, SG_F+\off(%rsp)
	movq	%rdx, SG_D+\off(%rsp)
	movq	\off(%rcx), %r8
	movq	%r8, SG_E+\off(%rsp)
	.endr
	movq	$-1, SG_ETA(%rsp)
	movl	$10, SG_CNT(%rsp)
	.p2align 4
.Lsg_loop_\fname:
	.if \is_pub
	movq	SG_G+0(%rsp), %rax
	orq	SG_G+8(%rsp), %rax
	orq	SG_G+16(%rsp), %rax
	orq	SG_G+24(%rsp), %rax
	orq	SG_G+32(%rsp), %rax
	jz	.Lsg_done_\fname
	.endif
	movq	SG_ETA(%rsp), %r12
	movq	SG_F+0(%rsp), %rsi
	movq	SG_G+0(%rsp), %rdx
	.if \is_pub
	SG_DIVSTEPS62_PUB
	.else
	SG_DIVSTEPS62_CT
	.endif
	movq	%r12, SG_ETA(%rsp)
	movq	%r8, %r12
	movq	%r9, %r13
	movq	%r10, %r14
	movq	%r11, %r15
	SG_MULADD_SHIFT_FG SG_NF, SG_F, SG_G, %r12, %r13
	SG_MULADD_SHIFT_FG SG_NG, SG_F, SG_G, %r14, %r15
	SG_MULADD_SHIFT_DE SG_ND, SG_D, SG_E, %r12, %r13, \m_sym, \m0inv_val
	SG_MULADD_SHIFT_DE SG_NE, SG_D, SG_E, %r14, %r15, \m_sym, \m0inv_val
	.irp off, 0, 8, 16, 24, 32
	movq	SG_NF+\off(%rsp), %rax
	movq	%rax, SG_F+\off(%rsp)
	movq	SG_NG+\off(%rsp), %rax
	movq	%rax, SG_G+\off(%rsp)
	movq	SG_ND+\off(%rsp), %rax
	movq	%rax, SG_D+\off(%rsp)
	movq	SG_NE+\off(%rsp), %rax
	movq	%rax, SG_E+\off(%rsp)
	.endr
	decl	SG_CNT(%rsp)
	jnz	.Lsg_loop_\fname
.Lsg_done_\fname:
	movq	SG_F+32(%rsp), %rax
	sarq	$63, %rax
	movq	SG_D+0(%rsp), %rcx
	orq	SG_D+8(%rsp), %rcx
	orq	SG_D+16(%rsp), %rcx
	orq	SG_D+24(%rsp), %rcx
	orq	SG_D+32(%rsp), %rcx
	negq	%rcx
	sbbq	%rcx, %rcx
	andq	%rcx, %rax
	movq	%rax, %r12
	leaq	\m_sym(%rip), %rbp
	xorl	%ecx, %ecx
	.irp i, 0, 1, 2, 3
	movq	(8*\i)(%rbp), %rax
	subq	SG_D+(8*\i)(%rsp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	SG_D+(8*\i)(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SG_D+(8*\i)(%rsp)
	.endr
	movq	32(%rbp), %rax
	subq	SG_D+32(%rsp), %rax
	addq	%rcx, %rax
	movq	SG_D+32(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SG_D+32(%rsp)
	movq	SG_OUT(%rsp), %rdi
	SG_STORE_5x62_TO_4x64 SG_D, %rdi
	.if !\is_pub
	/* Wipe stack workspace (contains secret k/Z state) */
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(SG_SZ / 8), %ecx
	rep stosq
	.endif
	addq	$SG_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size \fname, .-\fname
.endm

DEFINE_P256_SAFEGCD hw_p256_mont_inv_n_bmi2_adx,     .Lp256_n62, .Lp256_n_rr62, 0x0cd1c8aaee00bc4f, 0
DEFINE_P256_SAFEGCD hw_p256_mont_inv_n_pub_bmi2_adx, .Lp256_n62, .Lp256_n_rr62, 0x0cd1c8aaee00bc4f, 1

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
 * Exported: hw_p256_mont_inv_p_bmi2_adx(r, a) & hw_p256_mont_inv_p_pub_bmi2_adx
 * Constant-time (10 batches) / public early-exit+tzcnt Bernstein-Yang safegcd62.
 * -------------------------------------------------------------------------- */
DEFINE_P256_SAFEGCD hw_p256_mont_inv_p_bmi2_adx,     .Lp256_p62, .Lp256_p_rr62, 1, 0
DEFINE_P256_SAFEGCD hw_p256_mont_inv_p_pub_bmi2_adx, .Lp256_p62, .Lp256_p_rr62, 1, 1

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
	P256_SUB_P_OFF DJ_T0, DJ_X1, DJ_DELTA
	P256_ADD_P_OFF DJ_T1, DJ_X1, DJ_DELTA
	leaq	DJ_ALPHA(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	leaq	DJ_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_P_OFF DJ_T0, DJ_ALPHA
	P256_ADD_P_OFF DJ_ALPHA, DJ_T0, DJ_ALPHA

	/* X3 = alpha^2 - 8 * beta */
	leaq	DJ_X3(%rsp), %rdi
	leaq	DJ_ALPHA(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_P_OFF DJ_T0, DJ_BETA
	P256_DBL_P_OFF DJ_T0, DJ_T0
	P256_DBL_P_OFF DJ_T1, DJ_T0
	P256_SUB_P_OFF DJ_X3, DJ_X3, DJ_T1

	/* Y3 = alpha * (4 * beta - X3) - 8 * gamma^2 */
	P256_SUB_P_OFF DJ_T0, DJ_T0, DJ_X3
	leaq	DJ_Y3(%rsp), %rdi
	leaq	DJ_ALPHA(%rsp), %rsi
	leaq	DJ_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	DJ_T1(%rsp), %rdi
	leaq	DJ_GAMMA(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_P_OFF DJ_T1, DJ_T1
	P256_DBL_P_OFF DJ_T1, DJ_T1
	P256_DBL_P_OFF DJ_T1, DJ_T1
	P256_SUB_P_OFF DJ_Y3, DJ_Y3, DJ_T1

	/* Z3 = (Y1 + Z1)^2 - gamma - delta */
	P256_ADD_P_OFF DJ_T0, DJ_Y1, DJ_Z1
	leaq	DJ_Z3(%rsp), %rdi
	leaq	DJ_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_P_OFF DJ_Z3, DJ_Z3, DJ_GAMMA
	P256_SUB_P_OFF DJ_Z3, DJ_Z3, DJ_DELTA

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
	/* H = U2 - X1; HH = H^2; I = 4 * HH; J = H * I */
	leaq	MA_HH(%rsp), %rdi
	leaq	MA_H(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_P_OFF MA_I, MA_HH
	P256_DBL_P_OFF MA_I, MA_I
	leaq	MA_J(%rsp), %rdi
	leaq	MA_H(%rsp), %rsi
	leaq	MA_I(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* RV = 2 * (S2 - Y1) */
	P256_DBL_P_OFF MA_RV, MA_RV

	/* V = X1 * I */
	leaq	MA_V(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	leaq	MA_I(%rsp), %rcx
	call	.Lp256_mul_p_core

	/* X3 = RV^2 - J - 2*V */
	leaq	MA_X3(%rsp), %rdi
	leaq	MA_RV(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_P_OFF MA_X3, MA_X3, MA_J
	P256_DBL_P_OFF MA_T0, MA_V
	P256_SUB_P_OFF MA_X3, MA_X3, MA_T0

	/* Y3 = RV * (V - X3) - 2 * Y1 * J */
	P256_SUB_P_OFF MA_T0, MA_V, MA_X3
	leaq	MA_Y3(%rsp), %rdi
	leaq	MA_RV(%rsp), %rsi
	leaq	MA_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MA_T0(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$32, %rsi
	leaq	MA_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_P_OFF MA_T0, MA_T0
	P256_SUB_P_OFF MA_Y3, MA_Y3, MA_T0

	/* Z3 = (Z1 + H)^2 - Z1Z1 - HH */
	leaq	MA_T0(%rsp), %rdi
	movq	MA_P(%rsp), %rsi
	addq	$64, %rsi
	leaq	MA_H(%rsp), %rcx
	call	.Lp256_add_p_core
	leaq	MA_Z3(%rsp), %rdi
	leaq	MA_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_P_OFF MA_Z3, MA_Z3, MA_Z1Z1
	P256_SUB_P_OFF MA_Z3, MA_Z3, MA_HH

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
	P256_SUB_P_OFF MG_H, MG_U2, MG_ACC_X
	leaq	MG_HH(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_P_OFF MG_I, MG_HH
	P256_DBL_P_OFF MG_I, MG_I
	leaq	MG_J(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* RV = 2 * (S2 - Y1) */
	P256_SUB_P_OFF MG_RV, MG_S2, MG_ACC_Y
	P256_DBL_P_OFF MG_RV, MG_RV
	/* V = X1 * I */
	leaq	MG_V(%rsp), %rdi
	leaq	MG_ACC_X(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* X3 = RV^2 - J - 2*V */
	leaq	MG_X3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_P_OFF MG_X3, MG_X3, MG_J
	P256_DBL_P_OFF MG_T0, MG_V
	P256_SUB_P_OFF MG_X3, MG_X3, MG_T0
	/* Y3 = RV * (V - X3) - 2 * Y1 * J */
	P256_SUB_P_OFF MG_T0, MG_V, MG_X3
	leaq	MG_Y3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Y(%rsp), %rsi
	leaq	MG_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_P_OFF MG_T0, MG_T0
	P256_SUB_P_OFF MG_Y3, MG_Y3, MG_T0
	/* Z3 = (Z1 + H)^2 - Z1Z1 - HH */
	P256_ADD_P_OFF MG_T0, MG_ACC_Z, MG_H
	leaq	MG_Z3(%rsp), %rdi
	leaq	MG_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_P_OFF MG_Z3, MG_Z3, MG_Z1Z1
	P256_SUB_P_OFF MG_Z3, MG_Z3, MG_HH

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

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mul_g_avx512(x[4], y[4], z[4], k[4], table[][8])
 * Constant-time w=6 signed Booth fixed-base multiplication using AVX-512F+VL
 * unrolled-x4 64-byte ZMM masked linear table scans and inlined madd-2007-bl.
 * Zero secret branches, zero secret-indexed loads, vzeroupper before return.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mul_g_avx512
	.type hw_p256_mul_g_avx512, @function
hw_p256_mul_g_avx512:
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

	/* Copy k[0..3] with zero guard qword */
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

	/* Window 0 Booth digit */
	movq	MG_K+0(%rsp), %rax
	shlq	$1, %rax
	andl	$0x7f, %eax
	movl	%eax, %ebx
	shrl	$6, %ebx
	andl	$0x3f, %eax
	movl	%eax, %ecx
	xorl	$0x3f, %ecx
	testl	%ebx, %ebx
	cmovnzq	%rcx, %rax
	incq	%rax
	shrq	$1, %rax
	movq	%rax, MG_MAG(%rsp)

	/* AVX-512 constant-time scan of window 0 (32 x 64 B entries, unrolled x4) */
	vpbroadcastq	%rax, %zmm1
	vpxorq		%zmm0, %zmm0, %zmm0
	vpbroadcastq	.Lp256_scan_one(%rip), %zmm2
	vmovdqa64	%zmm2, %zmm3
	movq		MG_TAB(%rsp), %rsi
	movl		$8, %ecx
	.p2align 4
.Lmga_scan0:
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	0(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	64(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	128(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	192(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	addq		$256, %rsi
	decl		%ecx
	jnz		.Lmga_scan0
	movq		%rsi, MG_TAB(%rsp)
	vmovdqu64	%zmm0, MG_QX(%rsp)

	/* Conditional negate qy if sign != 0 && y != 0 */
	movq	MG_QY+0(%rsp), %r12
	movq	MG_QY+8(%rsp), %r13
	movq	MG_QY+16(%rsp), %r14
	movq	MG_QY+24(%rsp), %r15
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
	movabsq	$0xffffffff00000001, %rdi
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
	movq	MG_QX+0(%rsp), %r8
	movq	MG_QX+8(%rsp), %r9
	movq	MG_QX+16(%rsp), %r10
	movq	MG_QX+24(%rsp), %r11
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
	movl	$0, %r8d
	cmovzq	%r8, %rax
	cmovzq	%r8, %rdx
	cmovzq	%r8, %rcx
	cmovzq	%r8, %rdi
	movq	%rax, MG_ACC_Z+0(%rsp)
	movq	%rdx, MG_ACC_Z+8(%rsp)
	movq	%rcx, MG_ACC_Z+16(%rsp)
	movq	%rdi, MG_ACC_Z+24(%rsp)

	/* Windows 1..42 (zmm2 keeps {1,1,...} live across entire loop) */
	movq	$1, MG_WIN(%rsp)
	.p2align 4
.Lmga_loop:
	movq	MG_WIN(%rsp), %rcx
	leaq	(%rcx,%rcx,2), %rax
	leaq	-1(%rax,%rax), %rcx
	movq	%rcx, %rax
	shrq	$6, %rax
	movq	MG_K(%rsp,%rax,8), %rdx
	movq	MG_K+8(%rsp,%rax,8), %r8
	shrdq	%cl, %r8, %rdx
	andl	$0x7f, %edx

	movl	%edx, %ebx
	shrl	$6, %ebx
	andl	$0x3f, %edx
	movl	%edx, %ecx
	xorl	$0x3f, %ecx
	testl	%ebx, %ebx
	cmovnzq	%rcx, %rdx
	incq	%rdx
	shrq	$1, %rdx
	movq	%rdx, MG_MAG(%rsp)

	/* Public loop count: 8*4 = 32 for win 1..41, 4*4 = 16 for win 42 */
	movl	$8, %ecx
	movl	$4, %eax
	cmpq	$42, MG_WIN(%rsp)
	cmove	%eax, %ecx

	vpbroadcastq	%rdx, %zmm1
	vpxorq		%zmm0, %zmm0, %zmm0
	vmovdqa64	%zmm2, %zmm3
	movq		MG_TAB(%rsp), %rsi
	.p2align 4
.Lmga_scan:
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	0(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	64(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	128(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	vpcmpeqq	%zmm3, %zmm1, %k1
	vmovdqu64	192(%rsi), %zmm4
	vpblendmq	%zmm4, %zmm0, %zmm0{%k1}
	vpaddq		%zmm2, %zmm3, %zmm3
	addq		$256, %rsi
	decl		%ecx
	jnz		.Lmga_scan
	movq		%rsi, MG_TAB(%rsp)
	vmovdqu64	%zmm0, MG_QX(%rsp)

	/* Conditional negate qy */
	movq	MG_QY+0(%rsp), %r12
	movq	MG_QY+8(%rsp), %r13
	movq	MG_QY+16(%rsp), %r14
	movq	MG_QY+24(%rsp), %r15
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
	movabsq	$0xffffffff00000001, %rdi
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

	/* Register-chained constant-time madd-2007-bl (7M + 4S, zero add/sub reloads) */
	leaq	MG_Z1Z1(%rsp), %rdi
	leaq	MG_ACC_Z(%rsp), %rsi
	call	.Lp256_sqr_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Z(%rsp), %rsi
	leaq	MG_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_H(%rsp), %rdi
	leaq	MG_QX(%rsp), %rsi
	leaq	MG_Z1Z1(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM MG_ACC_X
	P256_STORE_REG MG_H
	leaq	MG_RV(%rsp), %rdi
	leaq	MG_QY(%rsp), %rsi
	leaq	MG_T0(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM MG_ACC_Y
	P256_DBL_REG
	P256_STORE_REG MG_RV
	leaq	MG_HH(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG MG_I
	leaq	MG_J(%rsp), %rdi
	leaq	MG_H(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_V(%rsp), %rdi
	leaq	MG_ACC_X(%rsp), %rsi
	leaq	MG_I(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	MG_T0(%rsp), %rdi
	leaq	MG_ACC_Y(%rsp), %rsi
	leaq	MG_J(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_DBL_REG
	P256_STORE_REG MG_T0
	leaq	MG_X3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_REG_MEM MG_J
	P256_SUB_REG_MEM MG_V
	P256_SUB_REG_MEM MG_V
	P256_STORE_REG MG_X3
	P256_SUB_MEM_REG MG_V
	P256_STORE_REG MG_U2
	leaq	MG_Y3(%rsp), %rdi
	leaq	MG_RV(%rsp), %rsi
	leaq	MG_U2(%rsp), %rcx
	call	.Lp256_mul_p_core
	P256_SUB_REG_MEM MG_T0
	P256_STORE_REG MG_Y3
	P256_LOAD_REG MG_ACC_Z
	P256_ADD_REG_MEM MG_H
	P256_STORE_REG MG_T0
	leaq	MG_Z3(%rsp), %rdi
	leaq	MG_T0(%rsp), %rsi
	call	.Lp256_sqr_p_core
	P256_SUB_REG_MEM MG_Z1Z1
	P256_SUB_REG_MEM MG_HH
	P256_STORE_REG MG_Z3

	/* Branchless double select with AVX-512 vpblendmq (96 B = 1 zmm + 1 ymm) */
	movq	MG_ACC_Z+0(%rsp), %rax
	orq	MG_ACC_Z+8(%rsp), %rax
	orq	MG_ACC_Z+16(%rsp), %rax
	orq	MG_ACC_Z+24(%rsp), %rax
	negq	%rax			/* CF=0 iff acc_inf */
	sbbq	%rax, %rax		/* -1 if valid, 0 if acc_inf */
	notq	%rax			/* -1 if acc_inf, 0 if valid */
	kmovd	%eax, %k1

	movq	MG_MAG(%rsp), %rbx
	negq	%rbx			/* CF=1 iff mag != 0 */
	sbbq	%rbx, %rbx		/* -1 if use_new, 0 if q_zero */
	kmovd	%ebx, %k2

	/* X, Y (64 bytes in zmm) */
	vmovdqu64	MG_X3(%rsp), %zmm0
	vmovdqu64	MG_QX(%rsp), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqu64	MG_ACC_X(%rsp), %zmm3
	vpblendmq	%zmm0, %zmm3, %zmm3{%k2}
	vmovdqu64	%zmm3, MG_ACC_X(%rsp)

	/* Z (32 bytes in ymm) */
	vmovdqu64	MG_Z3(%rsp), %ymm0
	vmovdqu64	.Lp256_one_mont(%rip), %ymm1
	vpblendmq	%ymm1, %ymm0, %ymm0{%k1}
	vmovdqu64	MG_ACC_Z(%rsp), %ymm3
	vpblendmq	%ymm0, %ymm3, %ymm3{%k2}
	vmovdqu64	%ymm3, MG_ACC_Z(%rsp)

	incq	MG_WIN(%rsp)
	cmpq	$43, MG_WIN(%rsp)
	jne	.Lmga_loop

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

	vzeroupper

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
	.size hw_p256_mul_g_avx512, .-hw_p256_mul_g_avx512

/* --------------------------------------------------------------------------
 * Macro: P256_MUL_P_MEM_OFF dst_off, a_off, b_off
 * Calls .Lp256_mul_p_core with stack-frame offsets.
 * -------------------------------------------------------------------------- */
/* --------------------------------------------------------------------------
 * Exported: hw_p256_mul_shamir_bmi2_adx(r, w1, w2, top, g_table, q_aff)
 * Public joint scalar mul u1*G + u2*Q using wNAF-6 (g_table, affine!) and
 * wNAF-5 (q_tab, converted to affine in ONE batch inversion: 1 inv + 19 mul
 * saves ~40 * 4M = 160 field multiplications per verify!).
 * Zero C<->ASM calls inside the entire 256-bit Shamir loop.
 * -------------------------------------------------------------------------- */
	.equ	SH_ACC,   0	/* 96 bytes: current Jacobian accumulator */
	.equ	SH_QTAB,  96	/* 8 * 96 = 768 bytes: (1,3,..,15)*Q in Jacobian */
	.equ	SH_QAFF_T,864	/* 8 * 64 = 512 bytes: (1,3,..,15)*Q in Affine */
	.equ	SH_Q2,    1376	/* 96 bytes: 2*Q */
	.equ	SH_PROD,  1472	/* 8 * 32 = 256 bytes: prefix products of Z */
	.equ	SH_GA,    1728	/* 64 bytes: negated affine point buffer */
	.equ	SH_T0,    1792	/* 32 bytes: scratch */
	.equ	SH_T1,    1824	/* 32 bytes: scratch */
	.equ	SH_T2,    1856	/* 32 bytes: scratch */
	.equ	SH_OUT,   1888	/* 8 bytes */
	.equ	SH_W1,    1896	/* 8 bytes */
	.equ	SH_W2,    1904	/* 8 bytes */
	.equ	SH_GTAB,  1912	/* 8 bytes */
	.equ	SH_QAFF,  1920	/* 8 bytes */
	.equ	SH_I,     1928	/* 8 bytes */
	.equ	SH_START, 1936	/* 8 bytes */
	.equ	SH_S0,    1952
	.equ	SH_S1,    1984
	.equ	SH_S2,    2016
	.equ	SH_S3,    2048
	.equ	SH_S4,    2080
	.equ	SH_S5,    2112
	.equ	SH_S6,    2144
	.equ	SH_S7,    2176
	.equ	SH_S8,    2208
	.equ	SH_SZ,    2240

	.p2align 4
	.globl hw_p256_mul_shamir_bmi2_adx
	.type hw_p256_mul_shamir_bmi2_adx, @function
hw_p256_mul_shamir_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$SH_SZ, %rsp

	movq	%rdi, SH_OUT(%rsp)
	movq	%rsi, SH_W1(%rsp)
	movq	%rdx, SH_W2(%rsp)
	movslq	%ecx, %rax
	movq	%rax, SH_I(%rsp)
	movq	%r8,  SH_GTAB(%rsp)
	movq	%r9,  SH_QAFF(%rsp)
	xorl	%eax, %eax
	movq	%rax, SH_START(%rsp)

	/* acc = infinity (0, ONE_MONT, 0) */
	.irp off, 0, 8, 16, 24, 64, 72, 80, 88
	movq	%rax, SH_ACC+\off(%rsp)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rcx
	movq	%rcx, SH_ACC+32+\off(%rsp)
	movq	%rcx, SH_QTAB+64+\off(%rsp)
	.endr

	/* q_tab[0] = (q_aff.x, q_aff.y, ONE_MONT), q_aff_t[0] = q_aff */
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%r9), %rcx
	movq	%rcx, SH_QTAB+\off(%rsp)
	movq	%rcx, SH_QAFF_T+\off(%rsp)
	.endr

	/* q2 = 2 * Q */
	leaq	SH_Q2(%rsp), %rdi
	leaq	SH_QTAB(%rsp), %rsi
	call	.Lp256_dbl_jac_core

	/* q_tab[1..7] = q_tab[j-1] + q2 */
	movq	$1, SH_START(%rsp)
	.p2align 4
.Lsh_pre_loop:
	movq	SH_START(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB(%rsp,%rax,1), %rdi
	leaq	-96(%rdi), %rsi
	leaq	SH_Q2(%rsp), %rdx
	call	hw_p256_point_add_jac_bmi2_adx
	incq	SH_START(%rsp)
	cmpq	$8, SH_START(%rsp)
	jne	.Lsh_pre_loop

	/* Check that no q_tab[1..7].z is zero (extremely rare small-order Q) */
	xorl	%r13d, %r13d
	movl	$1, %r12d
1:
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	movq	SH_QTAB+64(%rsp,%rax,1), %rcx
	orq	SH_QTAB+72(%rsp,%rax,1), %rcx
	orq	SH_QTAB+80(%rsp,%rax,1), %rcx
	orq	SH_QTAB+88(%rsp,%rax,1), %rcx
	jnz	2f
	movl	$1, %r13d
2:
	incl	%r12d
	cmpl	$8, %r12d
	jne	1b
	testl	%r13d, %r13d
	jnz	.Lsh_fallback_jac

	/* Montgomery batch inversion of q_tab[1..7].z -> affine q_aff_t[1..7] */
	/* prod[1] = q_tab[1].z */
	.irp off, 0, 8, 16, 24
	movq	SH_QTAB+96+64+\off(%rsp), %rax
	movq	%rax, SH_PROD+32+\off(%rsp)
	.endr
	movq	$2, SH_START(%rsp)
	.p2align 4
.Lsh_pref:
	movq	SH_START(%rsp), %rax
	shlq	$5, %rax
	leaq	SH_PROD(%rsp,%rax,1), %rdi
	leaq	-32(%rdi), %rsi
	movq	SH_START(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB+64(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	incq	SH_START(%rsp)
	cmpq	$8, SH_START(%rsp)
	jne	.Lsh_pref

	/* SH_T0 = inv(prod[7]) (public early-exit safegcd62) */
	leaq	SH_T0(%rsp), %rdi
	leaq	SH_PROD+224(%rsp), %rsi
	call	hw_p256_mont_inv_p_pub_bmi2_adx

	/* Backward pass j = 7 down to 1: convert q_tab[j] -> q_aff_t[j]
	 * Note: .Lp256_mul_p_core clobbers %rbp; save loop index in %r12?
	 * Wait: .Lp256_mul_p_core clobbers %r12 too! Store j in SH_START(%rsp)! */
	movq	$7, SH_START(%rsp)
	.p2align 4
.Lsh_back:
	movq	SH_START(%rsp), %r12
	cmpq	$1, %r12
	je	.Lsh_back_last
	/* SH_T1 (zinv) = SH_T0 * prod[j-1] */
	movq	%r12, %rax
	shlq	$5, %rax
	leaq	SH_T1(%rsp), %rdi
	leaq	SH_T0(%rsp), %rsi
	leaq	SH_PROD-32(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	/* SH_T0 = SH_T0 * q_tab[j].z */
	movq	SH_START(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	SH_T0(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_QTAB+64(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	jmp	.Lsh_back_conv
.Lsh_back_last:
	.irp off, 0, 8, 16, 24
	movq	SH_T0+\off(%rsp), %rax
	movq	%rax, SH_T1+\off(%rsp)
	.endr
.Lsh_back_conv:
	/* SH_T2 = zinv^2 */
	leaq	SH_T2(%rsp), %rdi
	leaq	SH_T1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	/* q_aff_t[j].x = q_tab[j].x * zinv^2 */
	movq	SH_START(%rsp), %r12
	movq	%r12, %rax
	shlq	$6, %rax
	leaq	SH_QAFF_T(%rsp,%rax,1), %rdi
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB(%rsp,%rax,1), %rsi
	leaq	SH_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* SH_T2 = zinv^3 */
	leaq	SH_T2(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
	/* q_aff_t[j].y = q_tab[j].y * zinv^3 */
	movq	SH_START(%rsp), %r12
	movq	%r12, %rax
	shlq	$6, %rax
	leaq	SH_QAFF_T+32(%rsp,%rax,1), %rdi
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB+32(%rsp,%rax,1), %rsi
	leaq	SH_T2(%rsp), %rcx
	call	.Lp256_mul_p_core

	decq	SH_START(%rsp)
	jnz	.Lsh_back
	/* Reset SH_START = 0 for the main loop! */
	movq	$0, SH_START(%rsp)

	/* Main Shamir loop (ALL operations inlined & register-chained: zero call/ret overhead!) */
	.p2align 4
.Lsh_loop:
	cmpq	$0, SH_START(%rsp)
	je	1f
	P256_DBL_JAC_IP SH_ACC, SH_S0, SH_S1, SH_S2, SH_S3, SH_S4, SH_S5, SH_S6
1:
	/* d1 = w1[i] */
	movq	SH_I(%rsp), %rax
	movq	SH_W1(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	2f
	movq	%rbx, %rcx
	negq	%rcx
	cmovlq	%rbx, %rcx
	decq	%rcx
	shlq	$6, %rcx
	addq	SH_GTAB(%rsp), %rcx
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rcx), %rax
	movq	%rax, SH_GA+\off(%rsp)
	.endr
	testq	%rbx, %rbx
	jns	10f
	movq	SH_GA+32(%rsp), %r8
	movq	SH_GA+40(%rsp), %r9
	movq	SH_GA+48(%rsp), %r10
	movq	SH_GA+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	10f
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	movq	%rax, SH_GA+32(%rsp)
	movq	%rdx, SH_GA+40(%rsp)
	movq	%rcx, SH_GA+48(%rsp)
	movq	%rdi, SH_GA+56(%rsp)
10:
	P256_MADD_JAC_IP SH_ACC, SH_GA, SH_S0, SH_S1, SH_S2, SH_S3, SH_S4, SH_S5, SH_S6, SH_S7, SH_S8, g1
	movq	$1, SH_START(%rsp)
2:
	/* d2 = w2[i] (now ALWAYS affine via SH_QAFF_T!) */
	movq	SH_I(%rsp), %rax
	movq	SH_W2(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	3f
	movq	%rbx, %rcx
	negq	%rcx
	cmovlq	%rbx, %rcx
	decq	%rcx
	shrq	$1, %rcx
	shlq	$6, %rcx
	leaq	SH_QAFF_T(%rsp,%rcx,1), %rdx
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rdx), %rax
	movq	%rax, SH_GA+\off(%rsp)
	.endr
	testq	%rbx, %rbx
	jns	21f
	movq	SH_GA+32(%rsp), %r8
	movq	SH_GA+40(%rsp), %r9
	movq	SH_GA+48(%rsp), %r10
	movq	SH_GA+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	21f
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	movq	%rax, SH_GA+32(%rsp)
	movq	%rdx, SH_GA+40(%rsp)
	movq	%rcx, SH_GA+48(%rsp)
	movq	%rdi, SH_GA+56(%rsp)
21:
	P256_MADD_JAC_IP SH_ACC, SH_GA, SH_S0, SH_S1, SH_S2, SH_S3, SH_S4, SH_S5, SH_S6, SH_S7, SH_S8, q2
	movq	$1, SH_START(%rsp)
3:
	decq	SH_I(%rsp)
	jns	.Lsh_loop
	jmp	.Lsh_done

	/* Rare fallback if any odd multiple of Q hit infinity */
.Lsh_fallback_jac:
	.p2align 4
.Lsh_fb_loop:
	cmpq	$0, SH_START(%rsp)
	je	1f
	leaq	SH_ACC(%rsp), %rdi
	movq	%rdi, %rsi
	call	.Lp256_dbl_jac_core
1:
	movq	SH_I(%rsp), %rax
	movq	SH_W1(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	2f
	movq	%rbx, %rcx
	negq	%rcx
	cmovlq	%rbx, %rcx
	decq	%rcx
	shlq	$6, %rcx
	addq	SH_GTAB(%rsp), %rcx
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rcx), %rax
	movq	%rax, SH_GA+\off(%rsp)
	.endr
	testq	%rbx, %rbx
	jns	10f
	movq	SH_GA+32(%rsp), %r8
	movq	SH_GA+40(%rsp), %r9
	movq	SH_GA+48(%rsp), %r10
	movq	SH_GA+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	10f
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movabsq	$0xffffffff00000001, %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	movq	%rax, SH_GA+32(%rsp)
	movq	%rdx, SH_GA+40(%rsp)
	movq	%rcx, SH_GA+48(%rsp)
	movq	%rdi, SH_GA+56(%rsp)
10:
	leaq	SH_ACC(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_GA(%rsp), %rdx
	call	hw_p256_point_madd_jac_bmi2_adx
	movq	$1, SH_START(%rsp)
2:
	movq	SH_I(%rsp), %rax
	movq	SH_W2(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	3f
	movq	%rbx, %rcx
	negq	%rcx
	cmovlq	%rbx, %rcx
	decq	%rcx
	shrq	$1, %rcx
	imulq	$96, %rcx, %rcx
	leaq	SH_QTAB(%rsp,%rcx,1), %rdx
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	\off(%rdx), %rax
	movq	%rax, SH_Q2+\off(%rsp)
	.endr
	testq	%rbx, %rbx
	jns	22f
	movq	SH_Q2+32(%rsp), %r8
	movq	SH_Q2+40(%rsp), %r9
	movq	SH_Q2+48(%rsp), %r10
	movq	SH_Q2+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	22f
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movabsq	$0xffffffff00000001, %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	movq	%rax, SH_Q2+32(%rsp)
	movq	%rdx, SH_Q2+40(%rsp)
	movq	%rcx, SH_Q2+48(%rsp)
	movq	%rdi, SH_Q2+56(%rsp)
22:
	leaq	SH_ACC(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_Q2(%rsp), %rdx
	call	hw_p256_point_add_jac_bmi2_adx
	movq	$1, SH_START(%rsp)
3:
	decq	SH_I(%rsp)
	jns	.Lsh_fb_loop

.Lsh_done:
	/* Write result */
	movq	SH_OUT(%rsp), %rdi
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88
	movq	SH_ACC+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	.endr

	addq	$SH_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mul_shamir_bmi2_adx, .-hw_p256_mul_shamir_bmi2_adx

	.section .rodata
	.p2align 3
.Lp256_scan_one:
	.quad	1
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
.Lp256_p62:
	.quad	0x3fffffffffffffff
	.quad	0x00000003ffffffff
	.quad	0x0000000000000000
	.quad	0x3fffffc000000040
	.quad	0x00000000000000ff
.Lp256_n62:
	.quad	0x33b9cac2fc632551
	.quad	0x339beab69c5e7a13
	.quad	0x3ffffffffffffffb
	.quad	0x3fffffc00000003f
	.quad	0x00000000000000ff
.Lp256_p_rr62:
	.quad	0x0000000000000003
	.quad	0x3fffffeffffffffc
	.quad	0x3fffffffffffffef
	.quad	0x0000013fffffff7f
	.quad	0x0000000000000000
.Lp256_n_rr62:
	.quad	0x03244c95be79eea2
	.quad	0x1a65e67126f5be9a
	.quad	0x045b2392b6bec594
	.quad	0x384b653cf655880a
	.quad	0x0000000000000066

	.section .note.GNU-stack,"",@progbits
#endif
