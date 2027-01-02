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

/* --------------------------------------------------------------------------
 * Inline P-256 mod-p CIOS multiply & SOS square (zero call/ret overhead).
 * Result returned directly in (r8..r11) in [0, p-1].
 * Clobbers: rax, rbx, rcx, rdx, rbp, r8..r15.
 * -------------------------------------------------------------------------- */
.macro P256_MUL_P_INLINE a_off, b_off
	movq	\a_off+0(%rsp), %rdx
	mulxq	\b_off+0(%rsp), %r8, %r9
	mulxq	\b_off+8(%rsp), %rax, %r10
	addq	%rax, %r9
	mulxq	\b_off+16(%rsp), %rax, %r11
	adcq	%rax, %r10
	mulxq	\b_off+24(%rsp), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12
	xorl	%r13d, %r13d
	movq	%r8, %rdx
	shlq	$32, %r8
	movq	%rdx, %rax
	shrq	$32, %rax
	movq	%rdx, %rbx
	movq	%rdx, %rcx
	subq	%r8, %rbx
	sbbq	%rax, %rcx
	addq	%r8, %r9
	adcq	%rax, %r10
	adcq	%rbx, %r11
	adcq	%rcx, %r12
	adcq	$0, %r13

	movq	\a_off+8(%rsp), %rdx
	xorl	%r14d, %r14d
	mulxq	\b_off+0(%rsp), %rax, %rbx
	adcxq	%rax, %r9
	adoxq	%rbx, %r10
	mulxq	\b_off+8(%rsp), %rax, %rbx
	adcxq	%rax, %r10
	adoxq	%rbx, %r11
	mulxq	\b_off+16(%rsp), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	\b_off+24(%rsp), %rax, %rbx
	adcxq	%rax, %r12
	adoxq	%rbx, %r13
	movl	$0, %eax
	adcxq	%rax, %r13
	adoxq	%rax, %r14
	adcxq	%rax, %r14
	movq	%r9, %rdx
	shlq	$32, %r9
	movq	%rdx, %rax
	shrq	$32, %rax
	movq	%rdx, %rbx
	movq	%rdx, %rcx
	subq	%r9, %rbx
	sbbq	%rax, %rcx
	addq	%r9, %r10
	adcq	%rax, %r11
	adcq	%rbx, %r12
	adcq	%rcx, %r13
	adcq	$0, %r14

	movq	\a_off+16(%rsp), %rdx
	xorl	%r15d, %r15d
	mulxq	\b_off+0(%rsp), %rax, %rbx
	adcxq	%rax, %r10
	adoxq	%rbx, %r11
	mulxq	\b_off+8(%rsp), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	\b_off+16(%rsp), %rax, %rbx
	adcxq	%rax, %r12
	adoxq	%rbx, %r13
	mulxq	\b_off+24(%rsp), %rax, %rbx
	adcxq	%rax, %r13
	adoxq	%rbx, %r14
	movl	$0, %eax
	adcxq	%rax, %r14
	adoxq	%rax, %r15
	adcxq	%rax, %r15
	movq	%r10, %rdx
	shlq	$32, %r10
	movq	%rdx, %rax
	shrq	$32, %rax
	movq	%rdx, %rbx
	movq	%rdx, %rcx
	subq	%r10, %rbx
	sbbq	%rax, %rcx
	addq	%r10, %r11
	adcq	%rax, %r12
	adcq	%rbx, %r13
	adcq	%rcx, %r14
	adcq	$0, %r15

	movq	\a_off+24(%rsp), %rdx
	xorl	%ebp, %ebp
	mulxq	\b_off+0(%rsp), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	\b_off+8(%rsp), %rax, %rbx
	adcxq	%rax, %r12
	adoxq	%rbx, %r13
	mulxq	\b_off+16(%rsp), %rax, %rbx
	adcxq	%rax, %r13
	adoxq	%rbx, %r14
	mulxq	\b_off+24(%rsp), %rax, %rbx
	adcxq	%rax, %r14
	adoxq	%rbx, %r15
	movl	$0, %eax
	adcxq	%rax, %r15
	adoxq	%rax, %rbp
	adcxq	%rax, %rbp
	movq	%r11, %rdx
	shlq	$32, %r11
	movq	%rdx, %rax
	shrq	$32, %rax
	movq	%rdx, %rbx
	movq	%rdx, %rcx
	subq	%r11, %rbx
	sbbq	%rax, %rcx
	addq	%r11, %r12
	adcq	%rax, %r13
	adcq	%rbx, %r14
	adcq	%rcx, %r15
	adcq	$0, %rbp

	movq	%r12, %r8
	movq	%r13, %r9
	movq	%r14, %r10
	movq	%r15, %r11
	subq	$-1, %r12
	movl	$0xffffffff, %eax
	sbbq	%rax, %r13
	sbbq	$0, %r14
	sbbq	.Lp256_p3(%rip), %r15
	sbbq	$0, %rbp
	cmovncq	%r12, %r8
	cmovncq	%r13, %r9
	cmovncq	%r14, %r10
	cmovncq	%r15, %r11
.endm

.macro P256_SQR_P_INLINE a_off
	movq	\a_off+0(%rsp), %rdx
	mulxq	\a_off+8(%rsp), %r9, %r10
	mulxq	\a_off+16(%rsp), %rax, %r11
	addq	%rax, %r10
	mulxq	\a_off+24(%rsp), %rax, %r12
	adcq	%rax, %r11
	adcq	$0, %r12
	movq	\a_off+8(%rsp), %rdx
	xorl	%eax, %eax
	mulxq	\a_off+16(%rsp), %rax, %rbx
	adcxq	%rax, %r11
	adoxq	%rbx, %r12
	mulxq	\a_off+24(%rsp), %rax, %r13
	adcxq	%rax, %r12
	movl	$0, %eax
	adoxq	%rax, %r13
	adcxq	%rax, %r13
	movq	\a_off+16(%rsp), %rdx
	mulxq	\a_off+24(%rsp), %rax, %r14
	addq	%rax, %r13
	adcq	$0, %r14
	xorl	%r15d, %r15d
	addq	%r9, %r9
	adcq	%r10, %r10
	adcq	%r11, %r11
	adcq	%r12, %r12
	adcq	%r13, %r13
	adcq	%r14, %r14
	adcq	$0, %r15
	movq	\a_off+0(%rsp), %rdx
	mulxq	%rdx, %r8, %rax
	movq	\a_off+8(%rsp), %rdx
	mulxq	%rdx, %rbx, %rcx
	addq	%rax, %r9
	adcq	%rbx, %r10
	adcq	%rcx, %r11
	movq	\a_off+16(%rsp), %rdx
	mulxq	%rdx, %rax, %rbx
	adcq	%rax, %r12
	adcq	%rbx, %r13
	movq	\a_off+24(%rsp), %rdx
	mulxq	%rdx, %rax, %rbx
	adcq	%rax, %r14
	adcq	%rbx, %r15
	P256_REDC_SOS
.endm

/* In-place Jacobian doubling dbl-2001-b (a=-3, Z3=(Y1+Z1)^2-gamma-delta): 3M + 5S, fully inlined. */
.macro P256_DBL_JAC_IP acc, s0, s1, s2, s3, s4, s5, s6
	/* s0 = delta = Z1^2 */
	P256_SQR_P_INLINE \acc+64
	P256_STORE_REG \s0
	/* s5 = X1 - delta */
	P256_SUB_MEM_REG \acc+0
	P256_STORE_REG \s5
	/* s6 = X1 + delta */
	P256_LOAD_REG \s0
	P256_ADD_REG_MEM \acc+0
	P256_STORE_REG \s6
	/* s1 = gamma = Y1^2 */
	P256_SQR_P_INLINE \acc+32
	P256_STORE_REG \s1
	/* beta = X1 * gamma; s2 = 4*beta; s3 = 8*beta */
	P256_MUL_P_INLINE \acc+0, \s1
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s2
	P256_DBL_REG
	P256_STORE_REG \s3
	/* Z3 = (Y1 + Z1)^2 - gamma - delta -> acc+64 (saves 1M -> 1S vs 2*Y1*Z1) */
	P256_LOAD_REG \acc+32
	P256_ADD_REG_MEM \acc+64
	P256_STORE_REG \s4
	P256_SQR_P_INLINE \s4
	P256_SUB_REG_MEM \s1
	P256_SUB_REG_MEM \s0
	P256_STORE_REG \acc+64
	/* alpha = 3 * (X1 - delta) * (X1 + delta) -> s4 */
	P256_MUL_P_INLINE \s5, \s6
	P256_STORE_REG \s4
	P256_DBL_REG
	P256_ADD_REG_MEM \s4
	P256_STORE_REG \s4
	/* X3 = alpha^2 - 8*beta -> acc+0 */
	P256_SQR_P_INLINE \s4
	P256_SUB_REG_MEM \s3
	P256_STORE_REG \acc+0
	/* s5 = 4*beta - X3 */
	P256_SUB_MEM_REG \s2
	P256_STORE_REG \s5
	/* s6 = 8 * gamma^2 */
	P256_SQR_P_INLINE \s1
	P256_DBL_REG
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s6
	/* Y3 = alpha * (4*beta - X3) - 8*gamma^2 -> acc+32 */
	P256_MUL_P_INLINE \s4, \s5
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
	P256_SQR_P_INLINE \acc+64
	P256_STORE_REG \s0
	/* s7 = Z1 * Z1Z1 */
	P256_MUL_P_INLINE \acc+64, \s0
	P256_STORE_REG \s7
	/* s1 = H = qx * Z1Z1 - X1 */
	P256_MUL_P_INLINE \ga+0, \s0
	P256_SUB_REG_MEM \acc+0
	P256_STORE_REG \s1
	/* s5 = R = qy * Z1 * Z1Z1 - Y1 */
	P256_MUL_P_INLINE \ga+32, \s7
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
	leaq	\acc(%rsp), %rdi
	movq	%rdi, %rsi
	call	.Lp256_dbl_jac_core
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
	P256_SQR_P_INLINE \s1
	P256_STORE_REG \s2
	P256_DBL_REG
	P256_DBL_REG
	P256_STORE_REG \s3
	/* s4 = J = H * I */
	P256_MUL_P_INLINE \s1, \s3
	P256_STORE_REG \s4
	/* s6 = V = X1 * I */
	P256_MUL_P_INLINE \acc+0, \s3
	P256_STORE_REG \s6
	/* s7 = 2 * Y1 * J */
	P256_MUL_P_INLINE \acc+32, \s4
	P256_DBL_REG
	P256_STORE_REG \s7
	/* X3 = RV^2 - J - 2*V -> acc+0 (X1 is dead) */
	P256_SQR_P_INLINE \s5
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
	P256_SQR_P_INLINE \acc+64
	P256_SUB_REG_MEM \s0
	P256_SUB_REG_MEM \s2
	P256_STORE_REG \acc+64
	/* Y3 = RV * (V - X3) - 2*Y1*J -> acc+32 */
	P256_MUL_P_INLINE \s5, \s8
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

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mul_var_bmi2_adx(r, w2, top, q_aff)
 * Public variable-base scalar mul u2*Q using wNAF-5 with Montgomery batch
 * inversion of q_tab[1..7] to affine and fully inlined 3M+5S dbl-2001-b +
 * madd-2007-bl. Paired with hw_p256_mul_g_pub_avx512ifma for verify.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mul_var_bmi2_adx
	.type hw_p256_mul_var_bmi2_adx, @function
hw_p256_mul_var_bmi2_adx:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$SH_SZ, %rsp

	movq	%rdi, SH_OUT(%rsp)
	movq	%rsi, SH_W2(%rsp)
	movslq	%edx, %rax
	movq	%rax, SH_I(%rsp)
	movq	%rcx, SH_QAFF(%rsp)
	xorl	%eax, %eax
	movq	%rax, SH_START(%rsp)

	/* acc = infinity (0, ONE_MONT, 0) */
	.irp off, 0, 8, 16, 24, 64, 72, 80, 88
	movq	%rax, SH_ACC+\off(%rsp)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rdx
	movq	%rdx, SH_ACC+32+\off(%rsp)
	movq	%rdx, SH_QTAB+64+\off(%rsp)
	.endr

	/* q_tab[0] = (q_aff, ONE_MONT), q_aff_t[0] = q_aff */
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rcx), %rdx
	movq	%rdx, SH_QTAB+\off(%rsp)
	movq	%rdx, SH_QAFF_T+\off(%rsp)
	.endr

	/* q2 = 2 * Q */
	leaq	SH_Q2(%rsp), %rdi
	leaq	SH_QTAB(%rsp), %rsi
	call	.Lp256_dbl_jac_core

	/* q_tab[1..7] = q_tab[j-1] + q2 */
	movq	$1, SH_START(%rsp)
	.p2align 4
.Lmv_pre_loop:
	movq	SH_START(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB(%rsp,%rax,1), %rdi
	leaq	-96(%rdi), %rsi
	leaq	SH_Q2(%rsp), %rdx
	call	hw_p256_point_add_jac_bmi2_adx
	incq	SH_START(%rsp)
	cmpq	$8, SH_START(%rsp)
	jne	.Lmv_pre_loop

	/* Check that no q_tab[1..7].z is zero */
	xorl	%r13d, %r13d
	movl	$1, %r12d
1:
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	movq	SH_QTAB+64(%rsp,%rax,1), %rdx
	orq	SH_QTAB+72(%rsp,%rax,1), %rdx
	orq	SH_QTAB+80(%rsp,%rax,1), %rdx
	orq	SH_QTAB+88(%rsp,%rax,1), %rdx
	jnz	2f
	movl	$1, %r13d
2:
	incl	%r12d
	cmpl	$8, %r12d
	jne	1b
	testl	%r13d, %r13d
	jnz	.Lmv_fallback_jac

	/* Montgomery batch inversion of q_tab[1..7].z -> affine q_aff_t[1..7] */
	.irp off, 0, 8, 16, 24
	movq	SH_QTAB+96+64+\off(%rsp), %rax
	movq	%rax, SH_PROD+32+\off(%rsp)
	.endr
	movq	$2, SH_START(%rsp)
	.p2align 4
.Lmv_pref:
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
	jne	.Lmv_pref

	leaq	SH_T0(%rsp), %rdi
	leaq	SH_PROD+224(%rsp), %rsi
	call	hw_p256_mont_inv_p_pub_bmi2_adx

	movq	$7, SH_START(%rsp)
	.p2align 4
.Lmv_back:
	movq	SH_START(%rsp), %r12
	cmpq	$1, %r12
	je	.Lmv_back_last
	movq	%r12, %rax
	shlq	$5, %rax
	leaq	SH_T1(%rsp), %rdi
	leaq	SH_T0(%rsp), %rsi
	leaq	SH_PROD-32(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	movq	SH_START(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	SH_T0(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_QTAB+64(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	jmp	.Lmv_back_conv
.Lmv_back_last:
	.irp off, 0, 8, 16, 24
	movq	SH_T0+\off(%rsp), %rax
	movq	%rax, SH_T1+\off(%rsp)
	.endr
.Lmv_back_conv:
	leaq	SH_T2(%rsp), %rdi
	leaq	SH_T1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	movq	SH_START(%rsp), %r12
	movq	%r12, %rax
	shlq	$6, %rax
	leaq	SH_QAFF_T(%rsp,%rax,1), %rdi
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	leaq	SH_QTAB(%rsp,%rax,1), %rsi
	leaq	SH_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	SH_T2(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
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
	jnz	.Lmv_back

	/* First nonzero digit starts at SH_I (top >= 0): initialize acc directly, skip leading dbl */
	movq	SH_I(%rsp), %rax
	movq	SH_W2(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	movq	%rbx, %rcx
	negq	%rcx
	cmovlq	%rbx, %rcx
	decq	%rcx
	shrq	$1, %rcx
	shlq	$6, %rcx
	leaq	SH_QAFF_T(%rsp,%rcx,1), %rdx
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rdx), %rax
	movq	%rax, SH_ACC+\off(%rsp)
	.endr
	testq	%rbx, %rbx
	jns	.Lmv_init_pos
	movq	SH_ACC+32(%rsp), %r8
	movq	SH_ACC+40(%rsp), %r9
	movq	SH_ACC+48(%rsp), %r10
	movq	SH_ACC+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	.Lmv_init_pos
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	movq	%rax, SH_ACC+32(%rsp)
	movq	%rdx, SH_ACC+40(%rsp)
	movq	%rcx, SH_ACC+48(%rsp)
	movq	%rdi, SH_ACC+56(%rsp)
.Lmv_init_pos:
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rax
	movq	%rax, SH_ACC+64+\off(%rsp)
	.endr
	decq	SH_I(%rsp)
	js	.Lmv_done

	.p2align 4
.Lmv_loop:
	P256_DBL_JAC_IP SH_ACC, SH_S0, SH_S1, SH_S2, SH_S3, SH_S4, SH_S5, SH_S6
	movq	SH_I(%rsp), %rax
	movq	SH_W2(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	.Lmv_next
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
	jns	.Lmv_pos
	movq	SH_GA+32(%rsp), %r8
	movq	SH_GA+40(%rsp), %r9
	movq	SH_GA+48(%rsp), %r10
	movq	SH_GA+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	.Lmv_pos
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
.Lmv_pos:
	P256_MADD_JAC_IP SH_ACC, SH_GA, SH_S0, SH_S1, SH_S2, SH_S3, SH_S4, SH_S5, SH_S6, SH_S7, SH_S8, mv
.Lmv_next:
	decq	SH_I(%rsp)
	jns	.Lmv_loop
	jmp	.Lmv_done

.Lmv_fallback_jac:
	movq	$0, SH_START(%rsp)
	.p2align 4
.Lmv_fb_loop:
	cmpq	$0, SH_START(%rsp)
	je	1f
	leaq	SH_ACC(%rsp), %rdi
	movq	%rdi, %rsi
	call	.Lp256_dbl_jac_core
1:
	movq	SH_I(%rsp), %rax
	movq	SH_W2(%rsp), %rsi
	movsbq	(%rsi,%rax,1), %rbx
	testq	%rbx, %rbx
	jz	2f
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
	jns	3f
	movq	SH_Q2+32(%rsp), %r8
	movq	SH_Q2+40(%rsp), %r9
	movq	SH_Q2+48(%rsp), %r10
	movq	SH_Q2+56(%rsp), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	jz	3f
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
3:
	leaq	SH_ACC(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	SH_Q2(%rsp), %rdx
	call	hw_p256_point_add_jac_bmi2_adx
	movq	$1, SH_START(%rsp)
2:
	decq	SH_I(%rsp)
	jns	.Lmv_fb_loop

.Lmv_done:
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
	.size hw_p256_mul_var_bmi2_adx, .-hw_p256_mul_var_bmi2_adx

/* --------------------------------------------------------------------------
 * AVX-512VL 2-lane constant-time safegcd62 divsteps (lane 0 = p, lane 1 = n).
 * Inputs:  xmm0 = eta[2], xmm1 = f[2], xmm2 = g[2]
 * Clobbers: xmm3..xmm15, k1..k3
 * Outputs: xmm0 = eta'[2], xmm3 = u[2], xmm4 = v[2], xmm5 = q[2], xmm6 = r[2]
 * -------------------------------------------------------------------------- */
.macro SG_DIVSTEPS62_CT_DUAL_XMM
	vpbroadcastq	.Lp256_scan_one(%rip), %xmm3	/* u = 1 */
	vpxorq		%xmm4, %xmm4, %xmm4		/* v = 0 */
	vpxorq		%xmm5, %xmm5, %xmm5		/* q = 0 */
	vmovdqa64	%xmm3, %xmm6			/* r = 1 */
	vmovdqa64	%xmm3, %xmm14			/* const 1 */
	vpxorq		%xmm15, %xmm15, %xmm15		/* const 0 */
	movl		$62, %eax
	.p2align 4
1:
	vpcmpgtq	%xmm0, %xmm15, %k1		/* k1 = (eta < 0) */
	vpandq		%xmm14, %xmm2, %xmm7
	vpcmpeqq	%xmm14, %xmm7, %k2		/* k2 = (g & 1) */
	kandb		%k1, %k2, %k3			/* k3 = swap */

	vpsubq		%xmm1, %xmm15, %xmm7
	vpblendmq	%xmm7, %xmm1, %xmm7{%k1}
	vpaddq		%xmm2, %xmm7, %xmm7		/* g + (k1 ? -f : f) */
	vpsubq		%xmm3, %xmm15, %xmm8
	vpblendmq	%xmm8, %xmm3, %xmm8{%k1}
	vpaddq		%xmm5, %xmm8, %xmm8		/* q + (k1 ? -u : u) */
	vpsubq		%xmm4, %xmm15, %xmm9
	vpblendmq	%xmm9, %xmm4, %xmm9{%k1}
	vpaddq		%xmm6, %xmm9, %xmm9		/* r + (k1 ? -v : v) */

	vpsubq		%xmm14, %xmm0, %xmm10		/* eta - 1 */
	vpternlogq	$0x55, %xmm0, %xmm0, %xmm11	/* ~eta = -eta - 1 */
	vpblendmq	%xmm11, %xmm10, %xmm11{%k1}
	vpblendmq	%xmm11, %xmm10, %xmm0{%k2}	/* new eta */

	vmovdqa64	%xmm2, %xmm10			/* save old g */
	vmovdqa64	%xmm5, %xmm11			/* save old q */
	vmovdqa64	%xmm6, %xmm12			/* save old r */

	vpblendmq	%xmm7, %xmm2, %xmm2{%k2}
	vpsraq		$1, %xmm2, %xmm2		/* new g */
	vpblendmq	%xmm8, %xmm5, %xmm5{%k2}	/* new q */
	vpblendmq	%xmm9, %xmm6, %xmm6{%k2}	/* new r */

	vpblendmq	%xmm10, %xmm1, %xmm1{%k3}	/* new f */
	vpblendmq	%xmm11, %xmm3, %xmm3{%k3}	/* new u */
	vpblendmq	%xmm12, %xmm4, %xmm4{%k3}	/* new v */

	vpaddq		%xmm3, %xmm3, %xmm3
	vpaddq		%xmm4, %xmm4, %xmm4
	decl		%eax
	jnz		1b
.endm

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_inv_p_avx512(r[4], a[4])
 * Constant-time single safegcd62 mod p using XMM vpblendmq divsteps62.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.globl hw_p256_mont_inv_p_avx512
	.type hw_p256_mont_inv_p_avx512, @function
hw_p256_mont_inv_p_avx512:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$SG_SZ, %rsp
	movq	%rdi, SG_OUT(%rsp)
	SG_LOAD_4x64_TO_5x62 SG_G
	leaq	.Lp256_p62(%rip), %rax
	leaq	.Lp256_p_rr62(%rip), %rcx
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
.Lsg_avx_p_loop:
	vmovq		SG_ETA(%rsp), %xmm0
	vmovq		SG_F+0(%rsp), %xmm1
	vmovq		SG_G+0(%rsp), %xmm2
	SG_DIVSTEPS62_CT_DUAL_XMM
	vmovq		%xmm0, SG_ETA(%rsp)
	vmovq		%xmm3, %r12
	vmovq		%xmm4, %r13
	vmovq		%xmm5, %r14
	vmovq		%xmm6, %r15
	SG_MULADD_SHIFT_FG SG_NF, SG_F, SG_G, %r12, %r13
	SG_MULADD_SHIFT_FG SG_NG, SG_F, SG_G, %r14, %r15
	SG_MULADD_SHIFT_DE SG_ND, SG_D, SG_E, %r12, %r13, .Lp256_p62, 1
	SG_MULADD_SHIFT_DE SG_NE, SG_D, SG_E, %r14, %r15, .Lp256_p62, 1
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
	jnz	.Lsg_avx_p_loop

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
	leaq	.Lp256_p62(%rip), %rbp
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
	vzeroupper
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(SG_SZ / 8), %ecx
	rep stosq
	addq	$SG_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_inv_p_avx512, .-hw_p256_mont_inv_p_avx512

/* --------------------------------------------------------------------------
 * Exported: hw_p256_mont_inv_pn_dual_avx512(rp[4], ap[4], rn[4], an[4])
 * Constant-time dual safegcd62 computing rp = inv_p(ap) and rn = inv_n(an)
 * simultaneously using 2-lane AVX-512VL XMM vpblendmq divsteps62.
 * -------------------------------------------------------------------------- */
	.equ	SGD_P_BASE, 0
	.equ	SGD_N_BASE, 352
	.equ	SGD_UVQR,   704	/* 4 * 16 = 64 bytes: u,v,q,r for [p,n] */
	.equ	SGD_ETA2,   768	/* 16 bytes */
	.equ	SGD_OUT_P,  784
	.equ	SGD_OUT_N,  792
	.equ	SGD_CNT,    800
	.equ	SGD_SZ,     816

	.p2align 4
	.globl hw_p256_mont_inv_pn_dual_avx512
	.type hw_p256_mont_inv_pn_dual_avx512, @function
hw_p256_mont_inv_pn_dual_avx512:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	subq	$SGD_SZ, %rsp

	movq	%rdi, SGD_OUT_P(%rsp)
	movq	%rdx, SGD_OUT_N(%rsp)
	movq	%rcx, %r15

	/* Load ap into lane 0 (offset 0) */
	SG_LOAD_4x64_TO_5x62 (SGD_P_BASE + SG_G)
	/* Load an into lane 1 (offset 352) */
	movq	%r15, %rsi
	SG_LOAD_4x64_TO_5x62 (SGD_N_BASE + SG_G)

	leaq	.Lp256_p62(%rip), %rax
	leaq	.Lp256_p_rr62(%rip), %rcx
	xorl	%edx, %edx
	.irp off, 0, 8, 16, 24, 32
	movq	\off(%rax), %r8
	movq	%r8, SGD_P_BASE+SG_F+\off(%rsp)
	movq	%rdx, SGD_P_BASE+SG_D+\off(%rsp)
	movq	\off(%rcx), %r8
	movq	%r8, SGD_P_BASE+SG_E+\off(%rsp)
	.endr

	leaq	.Lp256_n62(%rip), %rax
	leaq	.Lp256_n_rr62(%rip), %rcx
	.irp off, 0, 8, 16, 24, 32
	movq	\off(%rax), %r8
	movq	%r8, SGD_N_BASE+SG_F+\off(%rsp)
	movq	%rdx, SGD_N_BASE+SG_D+\off(%rsp)
	movq	\off(%rcx), %r8
	movq	%r8, SGD_N_BASE+SG_E+\off(%rsp)
	.endr

	movq	$-1, SGD_ETA2+0(%rsp)
	movq	$-1, SGD_ETA2+8(%rsp)
	movl	$10, SGD_CNT(%rsp)

	.p2align 4
.Lsgd_loop:
	vmovdqu64	SGD_ETA2(%rsp), %xmm0
	vmovq		SGD_P_BASE+SG_F+0(%rsp), %xmm1
	vpinsrq		$1, SGD_N_BASE+SG_F+0(%rsp), %xmm1, %xmm1
	vmovq		SGD_P_BASE+SG_G+0(%rsp), %xmm2
	vpinsrq		$1, SGD_N_BASE+SG_G+0(%rsp), %xmm2, %xmm2

	SG_DIVSTEPS62_CT_DUAL_XMM

	vmovdqu64	%xmm0, SGD_ETA2(%rsp)
	vmovdqu64	%xmm3, SGD_UVQR+0(%rsp)
	vmovdqu64	%xmm4, SGD_UVQR+16(%rsp)
	vmovdqu64	%xmm5, SGD_UVQR+32(%rsp)
	vmovdqu64	%xmm6, SGD_UVQR+48(%rsp)

	/* Update lane 0 (mod p) */
	movq	SGD_UVQR+0(%rsp), %r12
	movq	SGD_UVQR+16(%rsp), %r13
	movq	SGD_UVQR+32(%rsp), %r14
	movq	SGD_UVQR+48(%rsp), %r15
	SG_MULADD_SHIFT_FG (SGD_P_BASE+SG_NF), (SGD_P_BASE+SG_F), (SGD_P_BASE+SG_G), %r12, %r13
	SG_MULADD_SHIFT_FG (SGD_P_BASE+SG_NG), (SGD_P_BASE+SG_F), (SGD_P_BASE+SG_G), %r14, %r15
	SG_MULADD_SHIFT_DE (SGD_P_BASE+SG_ND), (SGD_P_BASE+SG_D), (SGD_P_BASE+SG_E), %r12, %r13, .Lp256_p62, 1
	SG_MULADD_SHIFT_DE (SGD_P_BASE+SG_NE), (SGD_P_BASE+SG_D), (SGD_P_BASE+SG_E), %r14, %r15, .Lp256_p62, 1
	.irp off, 0, 8, 16, 24, 32
	movq	SGD_P_BASE+SG_NF+\off(%rsp), %rax
	movq	%rax, SGD_P_BASE+SG_F+\off(%rsp)
	movq	SGD_P_BASE+SG_NG+\off(%rsp), %rax
	movq	%rax, SGD_P_BASE+SG_G+\off(%rsp)
	movq	SGD_P_BASE+SG_ND+\off(%rsp), %rax
	movq	%rax, SGD_P_BASE+SG_D+\off(%rsp)
	movq	SGD_P_BASE+SG_NE+\off(%rsp), %rax
	movq	%rax, SGD_P_BASE+SG_E+\off(%rsp)
	.endr

	/* Update lane 1 (mod n) */
	movq	SGD_UVQR+8(%rsp), %r12
	movq	SGD_UVQR+24(%rsp), %r13
	movq	SGD_UVQR+40(%rsp), %r14
	movq	SGD_UVQR+56(%rsp), %r15
	SG_MULADD_SHIFT_FG (SGD_N_BASE+SG_NF), (SGD_N_BASE+SG_F), (SGD_N_BASE+SG_G), %r12, %r13
	SG_MULADD_SHIFT_FG (SGD_N_BASE+SG_NG), (SGD_N_BASE+SG_F), (SGD_N_BASE+SG_G), %r14, %r15
	SG_MULADD_SHIFT_DE (SGD_N_BASE+SG_ND), (SGD_N_BASE+SG_D), (SGD_N_BASE+SG_E), %r12, %r13, .Lp256_n62, 0x0cd1c8aaee00bc4f
	SG_MULADD_SHIFT_DE (SGD_N_BASE+SG_NE), (SGD_N_BASE+SG_D), (SGD_N_BASE+SG_E), %r14, %r15, .Lp256_n62, 0x0cd1c8aaee00bc4f
	.irp off, 0, 8, 16, 24, 32
	movq	SGD_N_BASE+SG_NF+\off(%rsp), %rax
	movq	%rax, SGD_N_BASE+SG_F+\off(%rsp)
	movq	SGD_N_BASE+SG_NG+\off(%rsp), %rax
	movq	%rax, SGD_N_BASE+SG_G+\off(%rsp)
	movq	SGD_N_BASE+SG_ND+\off(%rsp), %rax
	movq	%rax, SGD_N_BASE+SG_D+\off(%rsp)
	movq	SGD_N_BASE+SG_NE+\off(%rsp), %rax
	movq	%rax, SGD_N_BASE+SG_E+\off(%rsp)
	.endr

	decl	SGD_CNT(%rsp)
	jnz	.Lsgd_loop

	/* Finalize lane 0 (mod p) */
	movq	SGD_P_BASE+SG_F+32(%rsp), %rax
	sarq	$63, %rax
	movq	SGD_P_BASE+SG_D+0(%rsp), %rcx
	orq	SGD_P_BASE+SG_D+8(%rsp), %rcx
	orq	SGD_P_BASE+SG_D+16(%rsp), %rcx
	orq	SGD_P_BASE+SG_D+24(%rsp), %rcx
	orq	SGD_P_BASE+SG_D+32(%rsp), %rcx
	negq	%rcx
	sbbq	%rcx, %rcx
	andq	%rcx, %rax
	movq	%rax, %r12
	leaq	.Lp256_p62(%rip), %rbp
	xorl	%ecx, %ecx
	.irp i, 0, 1, 2, 3
	movq	(8*\i)(%rbp), %rax
	subq	SGD_P_BASE+SG_D+(8*\i)(%rsp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	SGD_P_BASE+SG_D+(8*\i)(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SGD_P_BASE+SG_D+(8*\i)(%rsp)
	.endr
	movq	32(%rbp), %rax
	subq	SGD_P_BASE+SG_D+32(%rsp), %rax
	addq	%rcx, %rax
	movq	SGD_P_BASE+SG_D+32(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SGD_P_BASE+SG_D+32(%rsp)
	movq	SGD_OUT_P(%rsp), %rdi
	SG_STORE_5x62_TO_4x64 (SGD_P_BASE+SG_D), %rdi

	/* Finalize lane 1 (mod n) */
	movq	SGD_N_BASE+SG_F+32(%rsp), %rax
	sarq	$63, %rax
	movq	SGD_N_BASE+SG_D+0(%rsp), %rcx
	orq	SGD_N_BASE+SG_D+8(%rsp), %rcx
	orq	SGD_N_BASE+SG_D+16(%rsp), %rcx
	orq	SGD_N_BASE+SG_D+24(%rsp), %rcx
	orq	SGD_N_BASE+SG_D+32(%rsp), %rcx
	negq	%rcx
	sbbq	%rcx, %rcx
	andq	%rcx, %rax
	movq	%rax, %r12
	leaq	.Lp256_n62(%rip), %rbp
	xorl	%ecx, %ecx
	.irp i, 0, 1, 2, 3
	movq	(8*\i)(%rbp), %rax
	subq	SGD_N_BASE+SG_D+(8*\i)(%rsp), %rax
	addq	%rcx, %rax
	movq	%rax, %rcx
	sarq	$62, %rcx
	shlq	$2, %rax
	shrq	$2, %rax
	movq	SGD_N_BASE+SG_D+(8*\i)(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SGD_N_BASE+SG_D+(8*\i)(%rsp)
	.endr
	movq	32(%rbp), %rax
	subq	SGD_N_BASE+SG_D+32(%rsp), %rax
	addq	%rcx, %rax
	movq	SGD_N_BASE+SG_D+32(%rsp), %rdx
	testq	%r12, %r12
	cmovnzq	%rax, %rdx
	movq	%rdx, SGD_N_BASE+SG_D+32(%rsp)
	movq	SGD_OUT_N(%rsp), %rdi
	SG_STORE_5x62_TO_4x64 (SGD_N_BASE+SG_D), %rdi

	vzeroupper
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(SGD_SZ / 8), %ecx
	rep stosq
	addq	$SGD_SZ, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size hw_p256_mont_inv_pn_dual_avx512, .-hw_p256_mont_inv_pn_dual_avx512

/* ==========================================================================
 * 8-lane AVX-512 IFMA (5x52, R = 2^260 mod p) P-256 Fixed-Base Scalar Mul
 * Constant-time hw_p256_mul_g_avx512ifma (outputs projective X, Y, Z in R256)
 * Public O(1)   hw_p256_mul_g_pub_avx512ifma (outputs Jacobian X, Y, Z in R256)
 *
 * Pinned ZMM constants:
 *   zmm27 = MASK52 (0x000fffffffffffff)
 *   zmm28 = p[1]   (0x00000fffffffffff)
 *   zmm29 = p[3]   (0x0000001000000000)
 *   zmm30 = p[4]   (0x0000ffffffff0000)
 *   zmm31 = 0
 * ========================================================================== */
.macro IFMA8_SB breg, t0, t1, t2, t3, t4, t5
	vpmadd52luq	%zmm0, \breg, \t0
	vpmadd52huq	%zmm0, \breg, \t1
	vpmadd52luq	%zmm1, \breg, \t1
	vpmadd52huq	%zmm1, \breg, \t2
	vpmadd52luq	%zmm2, \breg, \t2
	vpmadd52huq	%zmm2, \breg, \t3
	vpmadd52luq	%zmm3, \breg, \t3
	vpmadd52huq	%zmm3, \breg, \t4
	vpmadd52luq	%zmm4, \breg, \t4
	vpmadd52huq	%zmm4, \breg, \t5
.endm

.macro IFMA8_RED_STEP t0, t1, t2, t3, t4, t5
	vpandq		%zmm27, \t0, %zmm21
	vpsrlq		$52, \t0, %zmm22
	vpaddq		%zmm21, %zmm22, %zmm22
	vpaddq		%zmm22, \t1, \t1
	vpmadd52luq	%zmm28, %zmm21, \t1
	vpmadd52huq	%zmm28, %zmm21, \t2
	vpmadd52luq	%zmm29, %zmm21, \t3
	vpmadd52huq	%zmm29, %zmm21, \t4
	vpmadd52luq	%zmm30, %zmm21, \t4
	vpmadd52huq	%zmm30, %zmm21, \t5
.endm

.macro IFMA8_FINAL_CARRY dst_off, t0, t1, t2, t3, t4
	vpsrlq		$52, \t0, %zmm20
	vpandq		%zmm27, \t0, \t0
	vpaddq		%zmm20, \t1, \t1
	vpsrlq		$52, \t1, %zmm20
	vpandq		%zmm27, \t1, \t1
	vpaddq		%zmm20, \t2, \t2
	vpsrlq		$52, \t2, %zmm20
	vpandq		%zmm27, \t2, \t2
	vpaddq		%zmm20, \t3, \t3
	vpsrlq		$52, \t3, %zmm20
	vpandq		%zmm27, \t3, \t3
	vpaddq		%zmm20, \t4, \t4
	vmovdqa64	\t0, \dst_off+0(%rsp)
	vmovdqa64	\t1, \dst_off+64(%rsp)
	vmovdqa64	\t2, \dst_off+128(%rsp)
	vmovdqa64	\t3, \dst_off+192(%rsp)
	vmovdqa64	\t4, \dst_off+256(%rsp)
.endm

/* dst = a * b * 2^-260 mod p (inputs < 4*p, limbs < 2^52; output < 2*p, limbs < 2^52) */
.macro IFMA8_MUL_P dst_off, a_off, b_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vmovdqa64	\b_off+0(%rsp), %zmm5
	vmovdqa64	\b_off+64(%rsp), %zmm6
	vmovdqa64	\b_off+128(%rsp), %zmm7
	vmovdqa64	\b_off+192(%rsp), %zmm8
	vmovdqa64	\b_off+256(%rsp), %zmm9
	vpxorq		%zmm10, %zmm10, %zmm10
	vpxorq		%zmm11, %zmm11, %zmm11
	vpxorq		%zmm12, %zmm12, %zmm12
	vpxorq		%zmm13, %zmm13, %zmm13
	vpxorq		%zmm14, %zmm14, %zmm14
	vpxorq		%zmm15, %zmm15, %zmm15
	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vpxorq		%zmm19, %zmm19, %zmm19
	IFMA8_SB %zmm5, %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	IFMA8_SB %zmm6, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15, %zmm16
	IFMA8_SB %zmm7, %zmm12, %zmm13, %zmm14, %zmm15, %zmm16, %zmm17
	IFMA8_SB %zmm8, %zmm13, %zmm14, %zmm15, %zmm16, %zmm17, %zmm18
	IFMA8_SB %zmm9, %zmm14, %zmm15, %zmm16, %zmm17, %zmm18, %zmm19
	IFMA8_RED_STEP %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	IFMA8_RED_STEP %zmm11, %zmm12, %zmm13, %zmm14, %zmm15, %zmm16
	IFMA8_RED_STEP %zmm12, %zmm13, %zmm14, %zmm15, %zmm16, %zmm17
	IFMA8_RED_STEP %zmm13, %zmm14, %zmm15, %zmm16, %zmm17, %zmm18
	IFMA8_RED_STEP %zmm14, %zmm15, %zmm16, %zmm17, %zmm18, %zmm19
	IFMA8_FINAL_CARRY \dst_off, %zmm15, %zmm16, %zmm17, %zmm18, %zmm19
.endm

/* dst = a^2 * 2^-260 mod p (15 products instead of 25!) */
.macro IFMA8_SQR_P dst_off, a_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpxorq		%zmm10, %zmm10, %zmm10
	vpxorq		%zmm11, %zmm11, %zmm11
	vpxorq		%zmm12, %zmm12, %zmm12
	vpxorq		%zmm13, %zmm13, %zmm13
	vpxorq		%zmm14, %zmm14, %zmm14
	vpxorq		%zmm15, %zmm15, %zmm15
	vpxorq		%zmm16, %zmm16, %zmm16
	vpxorq		%zmm17, %zmm17, %zmm17
	vpxorq		%zmm18, %zmm18, %zmm18
	vpxorq		%zmm19, %zmm19, %zmm19
	/* Off-diagonal products (10 pairs) */
	vpmadd52luq	%zmm1, %zmm0, %zmm11
	vpmadd52huq	%zmm1, %zmm0, %zmm12
	vpmadd52luq	%zmm2, %zmm0, %zmm12
	vpmadd52huq	%zmm2, %zmm0, %zmm13
	vpmadd52luq	%zmm3, %zmm0, %zmm13
	vpmadd52huq	%zmm3, %zmm0, %zmm14
	vpmadd52luq	%zmm4, %zmm0, %zmm14
	vpmadd52huq	%zmm4, %zmm0, %zmm15
	vpmadd52luq	%zmm2, %zmm1, %zmm13
	vpmadd52huq	%zmm2, %zmm1, %zmm14
	vpmadd52luq	%zmm3, %zmm1, %zmm14
	vpmadd52huq	%zmm3, %zmm1, %zmm15
	vpmadd52luq	%zmm4, %zmm1, %zmm15
	vpmadd52huq	%zmm4, %zmm1, %zmm16
	vpmadd52luq	%zmm3, %zmm2, %zmm15
	vpmadd52huq	%zmm3, %zmm2, %zmm16
	vpmadd52luq	%zmm4, %zmm2, %zmm16
	vpmadd52huq	%zmm4, %zmm2, %zmm17
	vpmadd52luq	%zmm4, %zmm3, %zmm17
	vpmadd52huq	%zmm4, %zmm3, %zmm18
	/* Double off-diagonals */
	vpaddq		%zmm11, %zmm11, %zmm11
	vpaddq		%zmm12, %zmm12, %zmm12
	vpaddq		%zmm13, %zmm13, %zmm13
	vpaddq		%zmm14, %zmm14, %zmm14
	vpaddq		%zmm15, %zmm15, %zmm15
	vpaddq		%zmm16, %zmm16, %zmm16
	vpaddq		%zmm17, %zmm17, %zmm17
	vpaddq		%zmm18, %zmm18, %zmm18
	/* Add 5 diagonal squares */
	vpmadd52luq	%zmm0, %zmm0, %zmm10
	vpmadd52huq	%zmm0, %zmm0, %zmm11
	vpmadd52luq	%zmm1, %zmm1, %zmm12
	vpmadd52huq	%zmm1, %zmm1, %zmm13
	vpmadd52luq	%zmm2, %zmm2, %zmm14
	vpmadd52huq	%zmm2, %zmm2, %zmm15
	vpmadd52luq	%zmm3, %zmm3, %zmm16
	vpmadd52huq	%zmm3, %zmm3, %zmm17
	vpmadd52luq	%zmm4, %zmm4, %zmm18
	vpmadd52huq	%zmm4, %zmm4, %zmm19
	IFMA8_RED_STEP %zmm10, %zmm11, %zmm12, %zmm13, %zmm14, %zmm15
	IFMA8_RED_STEP %zmm11, %zmm12, %zmm13, %zmm14, %zmm15, %zmm16
	IFMA8_RED_STEP %zmm12, %zmm13, %zmm14, %zmm15, %zmm16, %zmm17
	IFMA8_RED_STEP %zmm13, %zmm14, %zmm15, %zmm16, %zmm17, %zmm18
	IFMA8_RED_STEP %zmm14, %zmm15, %zmm16, %zmm17, %zmm18, %zmm19
	IFMA8_FINAL_CARRY \dst_off, %zmm15, %zmm16, %zmm17, %zmm18, %zmm19
.endm

/* dst = (a + b) mod 2*p (inputs < 2*p, limbs < 2^52; output < 2*p, limbs < 2^52) */
.macro IFMA8_ADD_P dst_off, a_off, b_off
	vpaddq		\b_off+0(%rsp), \a_off+0(%rsp), %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vpaddq		\b_off+64(%rsp), %zmm1, %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vpaddq		\b_off+128(%rsp), %zmm2, %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vpaddq		\b_off+192(%rsp), %zmm3, %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpaddq		\b_off+256(%rsp), %zmm4, %zmm4
	/* Wait: AT&T syntax can't take two memory operands! Load a0 first */
.endm

/* Correct AT&T syntax IFMA8_ADD_P / IFMA8_DBL_P / IFMA8_SUB_P / IFMA8_CSUB_P */
.macro IFMA8_REDUCE_2P
	/* Assumes sum in zmm0..zmm4 with limbs < 2^53, value < 4*p. Carry sweep then csub 2*p. */
	vpsrlq		$52, %zmm0, %zmm20
	vpandq		%zmm27, %zmm0, %zmm0
	vpaddq		%zmm20, %zmm1, %zmm1
	vpsrlq		$52, %zmm1, %zmm20
	vpandq		%zmm27, %zmm1, %zmm1
	vpaddq		%zmm20, %zmm2, %zmm2
	vpsrlq		$52, %zmm2, %zmm20
	vpandq		%zmm27, %zmm2, %zmm2
	vpaddq		%zmm20, %zmm3, %zmm3
	vpsrlq		$52, %zmm3, %zmm20
	vpandq		%zmm27, %zmm3, %zmm3
	vpaddq		%zmm20, %zmm4, %zmm4

	/* d = zmm0..4 - 2*p with signed borrow */
	vpsubq		.Lp256_2p0_52(%rip){1to8}, %zmm0, %zmm5
	vpsraq		$52, %zmm5, %zmm20
	vpandq		%zmm27, %zmm5, %zmm5
	vpsubq		.Lp256_2p1_52(%rip){1to8}, %zmm1, %zmm6
	vpaddq		%zmm20, %zmm6, %zmm6
	vpsraq		$52, %zmm6, %zmm20
	vpandq		%zmm27, %zmm6, %zmm6
	vpaddq		%zmm20, %zmm2, %zmm7		/* 2*p2 == 0 */
	vpsraq		$52, %zmm7, %zmm20
	vpandq		%zmm27, %zmm7, %zmm7
	vpsubq		.Lp256_2p3_52(%rip){1to8}, %zmm3, %zmm8
	vpaddq		%zmm20, %zmm8, %zmm8
	vpsraq		$52, %zmm8, %zmm20
	vpandq		%zmm27, %zmm8, %zmm8
	vpsubq		.Lp256_2p4_52(%rip){1to8}, %zmm4, %zmm9
	vpaddq		%zmm20, %zmm9, %zmm9

	vpcmpgtq	%zmm9, %zmm31, %k1		/* k1 = (d < 0) => keep zmm0..4 */
	vpblendmq	%zmm0, %zmm5, %zmm0{%k1}
	vpblendmq	%zmm1, %zmm6, %zmm1{%k1}
	vpblendmq	%zmm2, %zmm7, %zmm2{%k1}
	vpblendmq	%zmm3, %zmm8, %zmm3{%k1}
	vpblendmq	%zmm4, %zmm9, %zmm4{%k1}
.endm

.macro IFMA8_ADD dst_off, a_off, b_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vpaddq		\b_off+0(%rsp), %zmm0, %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vpaddq		\b_off+64(%rsp), %zmm1, %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vpaddq		\b_off+128(%rsp), %zmm2, %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vpaddq		\b_off+192(%rsp), %zmm3, %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpaddq		\b_off+256(%rsp), %zmm4, %zmm4
	IFMA8_REDUCE_2P
	vmovdqa64	%zmm0, \dst_off+0(%rsp)
	vmovdqa64	%zmm1, \dst_off+64(%rsp)
	vmovdqa64	%zmm2, \dst_off+128(%rsp)
	vmovdqa64	%zmm3, \dst_off+192(%rsp)
	vmovdqa64	%zmm4, \dst_off+256(%rsp)
.endm

.macro IFMA8_DBL dst_off, a_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vpaddq		%zmm0, %zmm0, %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vpaddq		%zmm1, %zmm1, %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vpaddq		%zmm2, %zmm2, %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vpaddq		%zmm3, %zmm3, %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpaddq		%zmm4, %zmm4, %zmm4
	IFMA8_REDUCE_2P
	vmovdqa64	%zmm0, \dst_off+0(%rsp)
	vmovdqa64	%zmm1, \dst_off+64(%rsp)
	vmovdqa64	%zmm2, \dst_off+128(%rsp)
	vmovdqa64	%zmm3, \dst_off+192(%rsp)
	vmovdqa64	%zmm4, \dst_off+256(%rsp)
.endm

/* dst = (a - b) mod 2*p (inputs < 2*p, limbs < 2^52; output < 2*p, limbs < 2^52) */
.macro IFMA8_SUB dst_off, a_off, b_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vpsubq		\b_off+0(%rsp), %zmm0, %zmm0
	vpsraq		$52, %zmm0, %zmm20
	vpandq		%zmm27, %zmm0, %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vpsubq		\b_off+64(%rsp), %zmm1, %zmm1
	vpaddq		%zmm20, %zmm1, %zmm1
	vpsraq		$52, %zmm1, %zmm20
	vpandq		%zmm27, %zmm1, %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vpsubq		\b_off+128(%rsp), %zmm2, %zmm2
	vpaddq		%zmm20, %zmm2, %zmm2
	vpsraq		$52, %zmm2, %zmm20
	vpandq		%zmm27, %zmm2, %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vpsubq		\b_off+192(%rsp), %zmm3, %zmm3
	vpaddq		%zmm20, %zmm3, %zmm3
	vpsraq		$52, %zmm3, %zmm20
	vpandq		%zmm27, %zmm3, %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpsubq		\b_off+256(%rsp), %zmm4, %zmm4
	vpaddq		%zmm20, %zmm4, %zmm4

	/* If d_4 < 0, add back 2*p and propagate carries */
	vpcmpgtq	%zmm4, %zmm31, %k1		/* k1 = (d < 0) */
	vpaddq		.Lp256_2p0_52(%rip){1to8}, %zmm0, %zmm0{%k1}
	vpsrlq		$52, %zmm0, %zmm20
	vpandq		%zmm27, %zmm0, %zmm0
	vpaddq		.Lp256_2p1_52(%rip){1to8}, %zmm1, %zmm1{%k1}
	vpaddq		%zmm20, %zmm1, %zmm1
	vpsrlq		$52, %zmm1, %zmm20
	vpandq		%zmm27, %zmm1, %zmm1
	vpaddq		%zmm20, %zmm2, %zmm2
	vpsrlq		$52, %zmm2, %zmm20
	vpandq		%zmm27, %zmm2, %zmm2
	vpaddq		.Lp256_2p3_52(%rip){1to8}, %zmm3, %zmm3{%k1}
	vpaddq		%zmm20, %zmm3, %zmm3
	vpsrlq		$52, %zmm3, %zmm20
	vpandq		%zmm27, %zmm3, %zmm3
	vpaddq		.Lp256_2p4_52(%rip){1to8}, %zmm4, %zmm4{%k1}
	vpaddq		%zmm20, %zmm4, %zmm4

	vmovdqa64	%zmm0, \dst_off+0(%rsp)
	vmovdqa64	%zmm1, \dst_off+64(%rsp)
	vmovdqa64	%zmm2, \dst_off+128(%rsp)
	vmovdqa64	%zmm3, \dst_off+192(%rsp)
	vmovdqa64	%zmm4, \dst_off+256(%rsp)
.endm

/* Normalize zmm0..zmm4 from [0, 2*p) -> [0, p) */
.macro IFMA8_NORM_P
	vpsubq		.Lp256_p0_52(%rip){1to8}, %zmm0, %zmm5
	vpsraq		$52, %zmm5, %zmm20
	vpandq		%zmm27, %zmm5, %zmm5
	vpsubq		%zmm28, %zmm1, %zmm6
	vpaddq		%zmm20, %zmm6, %zmm6
	vpsraq		$52, %zmm6, %zmm20
	vpandq		%zmm27, %zmm6, %zmm6
	vpaddq		%zmm20, %zmm2, %zmm7
	vpsraq		$52, %zmm7, %zmm20
	vpandq		%zmm27, %zmm7, %zmm7
	vpsubq		%zmm29, %zmm3, %zmm8
	vpaddq		%zmm20, %zmm8, %zmm8
	vpsraq		$52, %zmm8, %zmm20
	vpandq		%zmm27, %zmm8, %zmm8
	vpsubq		%zmm30, %zmm4, %zmm9
	vpaddq		%zmm20, %zmm9, %zmm9
	vpcmpgtq	%zmm9, %zmm31, %k1		/* k1 = (a < p) */
	vpblendmq	%zmm0, %zmm5, %zmm0{%k1}
	vpblendmq	%zmm1, %zmm6, %zmm1{%k1}
	vpblendmq	%zmm2, %zmm7, %zmm2{%k1}
	vpblendmq	%zmm3, %zmm8, %zmm3{%k1}
	vpblendmq	%zmm4, %zmm9, %zmm4{%k1}
.endm

/* Helper: load constant 1 (R_52) into dst_off */
.macro IFMA8_LOAD_ONE dst_off
	vpbroadcastq	.Lp256_one0_52(%rip), %zmm0
	vmovdqa64	%zmm0, \dst_off+0(%rsp)
	vpbroadcastq	.Lp256_one1_52(%rip), %zmm0
	vmovdqa64	%zmm0, \dst_off+64(%rsp)
	vpbroadcastq	.Lp256_one2_52(%rip), %zmm0
	vmovdqa64	%zmm0, \dst_off+128(%rsp)
	vpbroadcastq	.Lp256_one3_52(%rip), %zmm0
	vmovdqa64	%zmm0, \dst_off+192(%rsp)
	vpbroadcastq	.Lp256_one4_52(%rip), %zmm0
	vmovdqa64	%zmm0, \dst_off+256(%rsp)
.endm

/* Fast lazy add (no csub 2*p): inputs < 2*p, limbs < 2^52 -> output < 4*p, limbs < 2^52.
 * Safe as direct input to IFMA8_MUL_P / IFMA8_SQR_P (since (4*p)^2 < R*p -> out < 2*p). */
.macro IFMA8_ADD_FAST dst_off, a_off, b_off
	vmovdqa64	\a_off+0(%rsp), %zmm0
	vpaddq		\b_off+0(%rsp), %zmm0, %zmm0
	vmovdqa64	\a_off+64(%rsp), %zmm1
	vpaddq		\b_off+64(%rsp), %zmm1, %zmm1
	vmovdqa64	\a_off+128(%rsp), %zmm2
	vpaddq		\b_off+128(%rsp), %zmm2, %zmm2
	vmovdqa64	\a_off+192(%rsp), %zmm3
	vpaddq		\b_off+192(%rsp), %zmm3, %zmm3
	vmovdqa64	\a_off+256(%rsp), %zmm4
	vpaddq		\b_off+256(%rsp), %zmm4, %zmm4
	vpsrlq		$52, %zmm0, %zmm20
	vpandq		%zmm27, %zmm0, %zmm0
	vpaddq		%zmm20, %zmm1, %zmm1
	vpsrlq		$52, %zmm1, %zmm20
	vpandq		%zmm27, %zmm1, %zmm1
	vpaddq		%zmm20, %zmm2, %zmm2
	vpsrlq		$52, %zmm2, %zmm20
	vpandq		%zmm27, %zmm2, %zmm2
	vpaddq		%zmm20, %zmm3, %zmm3
	vpsrlq		$52, %zmm3, %zmm20
	vpandq		%zmm27, %zmm3, %zmm3
	vpaddq		%zmm20, %zmm4, %zmm4
	vmovdqa64	%zmm0, \dst_off+0(%rsp)
	vmovdqa64	%zmm1, \dst_off+64(%rsp)
	vmovdqa64	%zmm2, \dst_off+128(%rsp)
	vmovdqa64	%zmm3, \dst_off+192(%rsp)
	vmovdqa64	%zmm4, \dst_off+256(%rsp)
.endm

/* R-C-B complete projective addition algorithm 4 (a = -3, b):
 * (X1, Y1, Z1) = P_off, (X2, Y2, Z2) = Q_off -> (X3, Y3, Z3) = P_off (in-place).
 * Uses scratch T0..T4 (5 * 320 B). 100% branchless, zero exceptions. */
.macro IFMA8_RCB_ADD_IP p_off, q_off, t0, t1, t2, t3, t4, x3, y3, z3, b3_off
	IFMA8_MUL_P \t0, \p_off+0,   \q_off+0		/* t0 = X1 * X2 */
	IFMA8_MUL_P \t1, \p_off+320, \q_off+320		/* t1 = Y1 * Y2 */
	IFMA8_MUL_P \t2, \p_off+640, \q_off+640		/* t2 = Z1 * Z2 */

	IFMA8_ADD_FAST \t3, \p_off+0,   \p_off+320	/* X1 + Y1 (< 4*p) */
	IFMA8_ADD_FAST \t4, \q_off+0,   \q_off+320	/* X2 + Y2 (< 4*p) */
	IFMA8_MUL_P \t3, \t3, \t4			/* < 2*p */
	IFMA8_ADD \t4, \t0, \t1
	IFMA8_SUB \t3, \t3, \t4				/* t3 = (X1+Y1)(X2+Y2) - (t0+t1) */

	IFMA8_ADD_FAST \t4, \p_off+320, \p_off+640	/* Y1 + Z1 (< 4*p) */
	IFMA8_ADD_FAST \x3, \q_off+320, \q_off+640	/* Y2 + Z2 (< 4*p) */
	IFMA8_MUL_P \t4, \t4, \x3			/* < 2*p */
	IFMA8_ADD \x3, \t1, \t2
	IFMA8_SUB \t4, \t4, \x3				/* t4 = (Y1+Z1)(Y2+Z2) - (t1+t2) */

	IFMA8_ADD_FAST \x3, \p_off+0,   \p_off+640	/* X1 + Z1 (< 4*p) */
	IFMA8_ADD_FAST \y3, \q_off+0,   \q_off+640	/* X2 + Z2 (< 4*p) */
	IFMA8_MUL_P \x3, \x3, \y3			/* < 2*p */
	IFMA8_ADD \y3, \t0, \t2
	IFMA8_SUB \y3, \x3, \y3				/* Y3 = (X1+Z1)(X2+Z2) - (t0+t2) */

	IFMA8_MUL_P \z3, \b3_off, \t2			/* Z3 = b * t2 */
	IFMA8_SUB \x3, \y3, \z3				/* X3 = Y3 - Z3 */
	IFMA8_DBL \z3, \x3
	IFMA8_ADD \x3, \x3, \z3				/* X3 = 3 * (Y3 - b*t2) */
	IFMA8_SUB \z3, \t1, \x3				/* Z3 = t1 - X3 */
	IFMA8_ADD \x3, \t1, \x3				/* X3 = t1 + X3 */

	IFMA8_MUL_P \y3, \b3_off, \y3			/* Y3 = b * Y3 */
	IFMA8_DBL \t1, \t2
	IFMA8_ADD \t2, \t1, \t2				/* t2 = 3 * t2 */
	IFMA8_SUB \y3, \y3, \t2
	IFMA8_SUB \y3, \y3, \t0
	IFMA8_DBL \t1, \y3
	IFMA8_ADD \y3, \t1, \y3				/* Y3 = 3*(b*Y3 - 3*t2 - t0) */

	IFMA8_DBL \t1, \t0
	IFMA8_ADD \t0, \t1, \t0
	IFMA8_SUB \t0, \t0, \t2				/* t0 = 3*t0 - 3*t2 */

	IFMA8_MUL_P \t1, \t4, \y3			/* t1 = t4 * Y3 */
	IFMA8_MUL_P \t2, \t0, \y3			/* t2 = t0 * Y3 */
	IFMA8_MUL_P \y3, \x3, \z3			/* Y3 = X3 * Z3 */
	IFMA8_ADD \p_off+320, \y3, \t2			/* out.Y = X3*Z3 + t0*Y3 */

	IFMA8_MUL_P \x3, \t3, \x3			/* X3 = t3 * X3 */
	IFMA8_SUB \p_off+0, \x3, \t1			/* out.X = t3*X3 - t4*Y3 */

	IFMA8_MUL_P \z3, \t4, \z3			/* Z3 = t4 * Z3 */
	IFMA8_MUL_P \t1, \t3, \t0			/* t1 = t3 * t0 */
	IFMA8_ADD \p_off+640, \z3, \t1			/* out.Z = t4*Z3 + t3*t0 */
.endm

/* Stack frame for 8-lane IFMA mul_g (all offsets 64-byte aligned) */
	.equ	IF_AX,    0	/* 320 B each */
	.equ	IF_AY,    320
	.equ	IF_AZ,    640
	.equ	IF_QX,    960
	.equ	IF_QY,    1280
	.equ	IF_Z1Z1,  1600
	.equ	IF_U2,    1920
	.equ	IF_S2,    2240
	.equ	IF_H,     2560
	.equ	IF_HH,    2880
	.equ	IF_I,     3200
	.equ	IF_J,     3520
	.equ	IF_RV,    3840
	.equ	IF_V,     4160
	.equ	IF_T0,    4480
	.equ	IF_X3,    4800
	.equ	IF_Y3,    5120
	.equ	IF_Z3,    5440
	.equ	IF_B3,    5760
	.equ	IF_PQ,    6080	/* 960 B: Q for tree combine */
	.equ	IF_K,     7040	/* 64 B: k' (40 B) + pad */
	.equ	IF_MAG,   7104	/* 64 B: 8 lanes mag */
	.equ	IF_SIGN,  7168	/* 64 B: 8 lanes sign */
	.equ	IF_OUTX,  7232
	.equ	IF_OUTY,  7240
	.equ	IF_OUTZ,  7248
	.equ	IF_TAB,   7256
	.equ	IF_FLIP,  7264
	.equ	IF_ITER,  7272
	.equ	IF_ORIGSP,7280
	.equ	IF_SZ,    7360

/* Shared helper: recode 8 Booth w=4 digits for iteration `iter` (in %r12 = 0..7)
 * from k' at IF_K(%rsp) into IF_MAG(%rsp) and IF_SIGN(%rsp) (8 x uint64_t each). */
.macro IFMA8_RECODE_ITER
	xorl	%r15d, %r15d
90:
	movq	%r12, %rax
	shlq	$3, %rax
	addq	%r15, %rax		/* win = 8 * iter + lane */
	testq	%rax, %rax
	jnz	91f
	movq	IF_K(%rsp), %rdx
	shlq	$1, %rdx
	andl	$0x1f, %edx
	jmp	92f
91:
	leaq	-1(,%rax,4), %rcx	/* bit_pos = 4 * win - 1 */
	movq	%rcx, %rax
	shrq	$6, %rax
	movq	IF_K(%rsp,%rax,8), %rdx
	movq	IF_K+8(%rsp,%rax,8), %r14
	shrdq	%cl, %r14, %rdx
	andl	$0x1f, %edx
92:
	movl	%edx, %eax
	shrl	$4, %eax		/* sign in {0, 1} */
	andl	$0xf, %edx
	movl	%edx, %r13d
	xorl	$0xf, %r13d
	testl	%eax, %eax
	cmovnzq	%r13, %rdx
	incq	%rdx
	shrq	$1, %rdx		/* mag in 0..8 */
	movq	%rax, IF_SIGN(%rsp,%r15,8)
	movq	%rdx, IF_MAG(%rsp,%r15,8)
	incq	%r15
	cmpq	$8, %r15
	jne	90b
.endm

/* Conditional negate IF_QY (8 lanes) where IF_SIGN == 1 && IF_MAG != 0.
 * Table entries satisfy 0 <= qy < p and qy != 0 for all valid mags. */
.macro IFMA8_CNEG_QY
	vmovdqa64	IF_SIGN(%rsp), %zmm0
	vpcmpneqq	%zmm31, %zmm0, %k1		/* k1 = (sign != 0) */
	vmovdqa64	IF_MAG(%rsp), %zmm0
	vpcmpneqq	%zmm31, %zmm0, %k2		/* k2 = (mag != 0) */
	kandb		%k1, %k2, %k1			/* k1 = (sign && mag != 0) */

	vpbroadcastq	.Lp256_p0_52(%rip), %zmm0
	vpsubq		IF_QY+0(%rsp), %zmm0, %zmm0
	vpsraq		$52, %zmm0, %zmm20
	vpandq		%zmm27, %zmm0, %zmm0
	vmovdqa64	%zmm28, %zmm1
	vpsubq		IF_QY+64(%rsp), %zmm1, %zmm1
	vpaddq		%zmm20, %zmm1, %zmm1
	vpsraq		$52, %zmm1, %zmm20
	vpandq		%zmm27, %zmm1, %zmm1
	vpxorq		%zmm2, %zmm2, %zmm2
	vpsubq		IF_QY+128(%rsp), %zmm2, %zmm2
	vpaddq		%zmm20, %zmm2, %zmm2
	vpsraq		$52, %zmm2, %zmm20
	vpandq		%zmm27, %zmm2, %zmm2
	vmovdqa64	%zmm29, %zmm3
	vpsubq		IF_QY+192(%rsp), %zmm3, %zmm3
	vpaddq		%zmm20, %zmm3, %zmm3
	vpsraq		$52, %zmm3, %zmm20
	vpandq		%zmm27, %zmm3, %zmm3
	vmovdqa64	%zmm30, %zmm4
	vpsubq		IF_QY+256(%rsp), %zmm4, %zmm4
	vpaddq		%zmm20, %zmm4, %zmm4

	vmovdqa64	IF_QY+0(%rsp), %zmm5
	vpblendmq	%zmm0, %zmm5, %zmm5{%k1}
	vmovdqa64	%zmm5, IF_QY+0(%rsp)
	vmovdqa64	IF_QY+64(%rsp), %zmm5
	vpblendmq	%zmm1, %zmm5, %zmm5{%k1}
	vmovdqa64	%zmm5, IF_QY+64(%rsp)
	vmovdqa64	IF_QY+128(%rsp), %zmm5
	vpblendmq	%zmm2, %zmm5, %zmm5{%k1}
	vmovdqa64	%zmm5, IF_QY+128(%rsp)
	vmovdqa64	IF_QY+192(%rsp), %zmm5
	vpblendmq	%zmm3, %zmm5, %zmm5{%k1}
	vmovdqa64	%zmm5, IF_QY+192(%rsp)
	vmovdqa64	IF_QY+256(%rsp), %zmm5
	vpblendmq	%zmm4, %zmm5, %zmm5{%k1}
	vmovdqa64	%zmm5, IF_QY+256(%rsp)
.endm

/* Constant-time load of IF_QX, IF_QY for iteration %r12 from table ptr %rsi (5120 B/iter) */
.macro IFMA8_LOAD_Q_CT
	movq		%r12, %rax
	imulq		$5120, %rax, %rax
	addq		IF_TAB(%rsp), %rax
	vmovdqa64	IF_MAG(%rsp), %zmm25
	vpxorq		%zmm0, %zmm0, %zmm0
	vpxorq		%zmm1, %zmm1, %zmm1
	vpxorq		%zmm2, %zmm2, %zmm2
	vpxorq		%zmm3, %zmm3, %zmm3
	vpxorq		%zmm4, %zmm4, %zmm4
	vpxorq		%zmm5, %zmm5, %zmm5
	vpxorq		%zmm6, %zmm6, %zmm6
	vpxorq		%zmm7, %zmm7, %zmm7
	vpxorq		%zmm8, %zmm8, %zmm8
	vpxorq		%zmm9, %zmm9, %zmm9
	vpbroadcastq	.Lp256_scan_one(%rip), %zmm23
	vmovdqa64	%zmm23, %zmm24
	movl		$8, %ecx
95:
	vpcmpeqq	%zmm24, %zmm25, %k1
	vpblendmq	0(%rax), %zmm0, %zmm0{%k1}
	vpblendmq	64(%rax), %zmm1, %zmm1{%k1}
	vpblendmq	128(%rax), %zmm2, %zmm2{%k1}
	vpblendmq	192(%rax), %zmm3, %zmm3{%k1}
	vpblendmq	256(%rax), %zmm4, %zmm4{%k1}
	vpblendmq	320(%rax), %zmm5, %zmm5{%k1}
	vpblendmq	384(%rax), %zmm6, %zmm6{%k1}
	vpblendmq	448(%rax), %zmm7, %zmm7{%k1}
	vpblendmq	512(%rax), %zmm8, %zmm8{%k1}
	vpblendmq	576(%rax), %zmm9, %zmm9{%k1}
	vpaddq		%zmm23, %zmm24, %zmm24
	addq		$640, %rax
	decl		%ecx
	jnz		95b
	vmovdqa64	%zmm0, IF_QX+0(%rsp)
	vmovdqa64	%zmm1, IF_QX+64(%rsp)
	vmovdqa64	%zmm2, IF_QX+128(%rsp)
	vmovdqa64	%zmm3, IF_QX+192(%rsp)
	vmovdqa64	%zmm4, IF_QX+256(%rsp)
	vmovdqa64	%zmm5, IF_QY+0(%rsp)
	vmovdqa64	%zmm6, IF_QY+64(%rsp)
	vmovdqa64	%zmm7, IF_QY+128(%rsp)
	vmovdqa64	%zmm8, IF_QY+192(%rsp)
	vmovdqa64	%zmm9, IF_QY+256(%rsp)
.endm

/* Public O(1) indexed load of IF_QX, IF_QY for iteration %r12 from table */
.macro IFMA8_LOAD_Q_PUB
	movq		%r12, %rax
	imulq		$5120, %rax, %rax
	addq		IF_TAB(%rsp), %rax
	xorl		%ecx, %ecx
96:
	movq		IF_MAG(%rsp,%rcx,8), %rdx
	testq		%rdx, %rdx
	jz		97f
	decq		%rdx
	imulq		$640, %rdx, %rdx
	addq		%rax, %rdx
	.irp l, 0, 1, 2, 3, 4
	movq		(64*\l)(%rdx,%rcx,8), %r8
	movq		%r8, IF_QX+(64*\l)(%rsp,%rcx,8)
	movq		(320+64*\l)(%rdx,%rcx,8), %r8
	movq		%r8, IF_QY+(64*\l)(%rsp,%rcx,8)
	.endr
	jmp		98f
97:
	xorl		%r8d, %r8d
	.irp l, 0, 1, 2, 3, 4
	movq		%r8, IF_QX+(64*\l)(%rsp,%rcx,8)
	movq		%r8, IF_QY+(64*\l)(%rsp,%rcx,8)
	.endr
98:
	incq		%rcx
	cmpq		$8, %rcx
	jne		96b
.endm

.macro IFMA8_UNPACK_LANE lane, out_ptr
	movq	IF_X3+0+(8*\lane)(%rsp), %r8
	movq	IF_X3+64+(8*\lane)(%rsp), %r9
	movq	IF_X3+128+(8*\lane)(%rsp), %r10
	movq	IF_X3+192+(8*\lane)(%rsp), %r11
	movq	IF_X3+256+(8*\lane)(%rsp), %rax
	movq	%r9, %rbx
	shlq	$52, %rbx
	orq	%rbx, %r8
	movq	%r8, 0(\out_ptr)
	shrq	$12, %r9
	movq	%r10, %rbx
	shlq	$40, %rbx
	orq	%rbx, %r9
	movq	%r9, 8(\out_ptr)
	shrq	$24, %r10
	movq	%r11, %rbx
	shlq	$28, %rbx
	orq	%rbx, %r10
	movq	%r10, 16(\out_ptr)
	shrq	$36, %r11
	shlq	$16, %rax
	orq	%rax, %r11
	movq	%r11, 24(\out_ptr)
.endm

/* Common body: prologue + k' = min(k, n-k) + 8-lane madd loop + RCB tree combine + convert to R256 */
.macro DEFINE_IFMA8_MUL_G fname, is_pub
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
	movq	%rsp, %rbp
	subq	$IF_SZ, %rsp
	andq	$-64, %rsp
	movq	%rbp, IF_ORIGSP(%rsp)
	movq	%rdi, IF_OUTX(%rsp)
	movq	%rsi, IF_OUTY(%rsp)
	movq	%rdx, IF_OUTZ(%rsp)
	movq	%r8,  IF_TAB(%rsp)

	/* k' = min(k, n - k), flip = (k > (n-1)/2) -> 0 <= k' <= (n-1)/2 < 2^255 */
	movq	0(%rcx), %r8
	movq	8(%rcx), %r9
	movq	16(%rcx), %r10
	movq	24(%rcx), %r11
	leaq	.Lp256_n_m(%rip), %rax
	movq	0(%rax), %r12
	movq	8(%rax), %r13
	movq	16(%rax), %r14
	movq	24(%rax), %r15
	subq	%r8, %r12
	sbbq	%r9, %r13
	sbbq	%r10, %r14
	sbbq	%r11, %r15
	leaq	.Lp256_half_n(%rip), %rax
	movq	0(%rax), %rbx
	subq	%r8, %rbx
	movq	8(%rax), %rbx
	sbbq	%r9, %rbx
	movq	16(%rax), %rbx
	sbbq	%r10, %rbx
	movq	24(%rax), %rbx
	sbbq	%r11, %rbx
	sbbq	%rax, %rax		/* -1 if k > half_n else 0 */
	movq	%rax, IF_FLIP(%rsp)
	testq	%rax, %rax
	cmovnzq	%r12, %r8
	cmovnzq	%r13, %r9
	cmovnzq	%r14, %r10
	cmovnzq	%r15, %r11
	movq	%r8,  IF_K+0(%rsp)
	movq	%r9,  IF_K+8(%rsp)
	movq	%r10, IF_K+16(%rsp)
	movq	%r11, IF_K+24(%rsp)
	xorl	%eax, %eax
	movq	%rax, IF_K+32(%rsp)
	movq	%rax, IF_K+40(%rsp)

	/* Pin ZMM constants */
	vpbroadcastq	.Lp256_mask52(%rip), %zmm27
	vpbroadcastq	.Lp256_p1_52(%rip), %zmm28
	vpbroadcastq	.Lp256_p3_52(%rip), %zmm29
	vpbroadcastq	.Lp256_p4_52(%rip), %zmm30
	vpxorq		%zmm31, %zmm31, %zmm31

	/* Iteration 0: direct init acc = mag ? (qx, qy, ONE_R52) : (0, ONE_R52, 0) */
	xorl	%r12d, %r12d
	IFMA8_RECODE_ITER
	.if \is_pub
	IFMA8_LOAD_Q_PUB
	.else
	IFMA8_LOAD_Q_CT
	.endif
	IFMA8_CNEG_QY

	vmovdqa64	IF_MAG(%rsp), %zmm0
	vpcmpeqq	%zmm31, %zmm0, %k1		/* k1 = (mag == 0) */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IF_QX+(64*\l)(%rsp), %zmm0
	vmovdqa64	%zmm0, IF_AX+(64*\l)(%rsp)
	.endr
	vmovdqa64	IF_QY+0(%rsp), %zmm0
	vpbroadcastq	.Lp256_one0_52(%rip), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqa64	%zmm0, IF_AY+0(%rsp)
	vpblendmq	%zmm31, %zmm1, %zmm1{%k1}
	vmovdqa64	%zmm1, IF_AZ+0(%rsp)
	vmovdqa64	IF_QY+64(%rsp), %zmm0
	vpbroadcastq	.Lp256_one1_52(%rip), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqa64	%zmm0, IF_AY+64(%rsp)
	vpblendmq	%zmm31, %zmm1, %zmm1{%k1}
	vmovdqa64	%zmm1, IF_AZ+64(%rsp)
	vmovdqa64	IF_QY+128(%rsp), %zmm0
	vpbroadcastq	.Lp256_one2_52(%rip), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqa64	%zmm0, IF_AY+128(%rsp)
	vpblendmq	%zmm31, %zmm1, %zmm1{%k1}
	vmovdqa64	%zmm1, IF_AZ+128(%rsp)
	vmovdqa64	IF_QY+192(%rsp), %zmm0
	vpbroadcastq	.Lp256_one3_52(%rip), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqa64	%zmm0, IF_AY+192(%rsp)
	vpblendmq	%zmm31, %zmm1, %zmm1{%k1}
	vmovdqa64	%zmm1, IF_AZ+192(%rsp)
	vmovdqa64	IF_QY+256(%rsp), %zmm0
	vpbroadcastq	.Lp256_one4_52(%rip), %zmm1
	vpblendmq	%zmm1, %zmm0, %zmm0{%k1}
	vmovdqa64	%zmm0, IF_AY+256(%rsp)
	vpblendmq	%zmm31, %zmm1, %zmm1{%k1}
	vmovdqa64	%zmm1, IF_AZ+256(%rsp)

	/* Iterations 1..7: 8-lane madd-2007-bl */
	movq	$1, IF_ITER(%rsp)
	.p2align 4
.Lif_loop_\fname:
	movq	IF_ITER(%rsp), %r12
	IFMA8_RECODE_ITER
	.if \is_pub
	IFMA8_LOAD_Q_PUB
	.else
	IFMA8_LOAD_Q_CT
	.endif
	IFMA8_CNEG_QY

	IFMA8_SQR_P IF_Z1Z1, IF_AZ
	IFMA8_MUL_P IF_U2, IF_QX, IF_Z1Z1
	IFMA8_MUL_P IF_T0, IF_AZ, IF_Z1Z1
	IFMA8_MUL_P IF_S2, IF_QY, IF_T0
	IFMA8_SUB IF_H, IF_U2, IF_AX
	IFMA8_SQR_P IF_HH, IF_H
	IFMA8_DBL IF_I, IF_HH
	IFMA8_DBL IF_I, IF_I
	IFMA8_MUL_P IF_J, IF_H, IF_I
	IFMA8_SUB IF_RV, IF_S2, IF_AY
	IFMA8_DBL IF_RV, IF_RV
	IFMA8_MUL_P IF_V, IF_AX, IF_I
	IFMA8_SQR_P IF_X3, IF_RV
	IFMA8_SUB IF_X3, IF_X3, IF_J
	IFMA8_DBL IF_T0, IF_V
	IFMA8_SUB IF_X3, IF_X3, IF_T0
	IFMA8_SUB IF_T0, IF_V, IF_X3
	IFMA8_MUL_P IF_Y3, IF_RV, IF_T0
	IFMA8_MUL_P IF_T0, IF_AY, IF_J
	IFMA8_DBL IF_T0, IF_T0
	IFMA8_SUB IF_Y3, IF_Y3, IF_T0
	IFMA8_ADD_FAST IF_T0, IF_AZ, IF_H
	IFMA8_SQR_P IF_Z3, IF_T0
	IFMA8_SUB IF_Z3, IF_Z3, IF_Z1Z1
	IFMA8_SUB IF_Z3, IF_Z3, IF_HH

	/* Branchless double select:
	 *   tmp = (AZ == 0) ? (QX, QY, ONE_R52) : (X3, Y3, Z3)
	 *   acc = (mag == 0) ? acc : tmp */
	vmovdqa64	IF_AZ+0(%rsp), %zmm0
	vporq		IF_AZ+64(%rsp), %zmm0, %zmm0
	vporq		IF_AZ+128(%rsp), %zmm0, %zmm0
	vporq		IF_AZ+192(%rsp), %zmm0, %zmm0
	vporq		IF_AZ+256(%rsp), %zmm0, %zmm0
	vpcmpeqq	%zmm31, %zmm0, %k1		/* k1 = acc_inf */
	vmovdqa64	IF_MAG(%rsp), %zmm0
	vpcmpneqq	%zmm31, %zmm0, %k2		/* k2 = (mag != 0) */

	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IF_X3+(64*\l)(%rsp), %zmm0
	vpblendmq	IF_QX+(64*\l)(%rsp), %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AX+(64*\l)(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AX+(64*\l)(%rsp)
	vmovdqa64	IF_Y3+(64*\l)(%rsp), %zmm0
	vpblendmq	IF_QY+(64*\l)(%rsp), %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AY+(64*\l)(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AY+(64*\l)(%rsp)
	.endr
	vmovdqa64	IF_Z3+0(%rsp), %zmm0
	vpbroadcastq	.Lp256_one0_52(%rip), %zmm2
	vpblendmq	%zmm2, %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AZ+0(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AZ+0(%rsp)
	vmovdqa64	IF_Z3+64(%rsp), %zmm0
	vpbroadcastq	.Lp256_one1_52(%rip), %zmm2
	vpblendmq	%zmm2, %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AZ+64(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AZ+64(%rsp)
	vmovdqa64	IF_Z3+128(%rsp), %zmm0
	vpbroadcastq	.Lp256_one2_52(%rip), %zmm2
	vpblendmq	%zmm2, %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AZ+128(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AZ+128(%rsp)
	vmovdqa64	IF_Z3+192(%rsp), %zmm0
	vpbroadcastq	.Lp256_one3_52(%rip), %zmm2
	vpblendmq	%zmm2, %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AZ+192(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AZ+192(%rsp)
	vmovdqa64	IF_Z3+256(%rsp), %zmm0
	vpbroadcastq	.Lp256_one4_52(%rip), %zmm2
	vpblendmq	%zmm2, %zmm0, %zmm0{%k1}
	vmovdqa64	IF_AZ+256(%rsp), %zmm1
	vpblendmq	%zmm0, %zmm1, %zmm1{%k2}
	vmovdqa64	%zmm1, IF_AZ+256(%rsp)

	incq	IF_ITER(%rsp)
	cmpq	$8, IF_ITER(%rsp)
	jne	.Lif_loop_\fname

	/* Convert 8 Jacobian lanes -> projective (X*Z, Y, Z^3) */
	IFMA8_SQR_P IF_Z1Z1, IF_AZ		/* Z^2 */
	IFMA8_MUL_P IF_AX, IF_AX, IF_AZ		/* X_p = X * Z */
	IFMA8_MUL_P IF_AZ, IF_Z1Z1, IF_AZ	/* Z_p = Z^3 */

	/* Load 3*b (R_52) into IF_B3 */
	vpbroadcastq	.Lp256_3b0_52(%rip), %zmm0
	vmovdqa64	%zmm0, IF_B3+0(%rsp)
	vpbroadcastq	.Lp256_3b1_52(%rip), %zmm0
	vmovdqa64	%zmm0, IF_B3+64(%rsp)
	vpbroadcastq	.Lp256_3b2_52(%rip), %zmm0
	vmovdqa64	%zmm0, IF_B3+128(%rsp)
	vpbroadcastq	.Lp256_3b3_52(%rip), %zmm0
	vmovdqa64	%zmm0, IF_B3+192(%rsp)
	vpbroadcastq	.Lp256_3b4_52(%rip), %zmm0
	vmovdqa64	%zmm0, IF_B3+256(%rsp)

	/* Tree combine Round 1: lanes 0..3 += lanes 4..7 */
	.irp off, 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896
	vmovdqa64	IF_AX+\off(%rsp), %zmm0
	vshufi64x2	$0xee, %zmm0, %zmm0, %zmm0	/* hi 256b -> lo 256b */
	vmovdqa64	%zmm0, IF_PQ+\off(%rsp)
	.endr
	IFMA8_RCB_ADD_IP IF_AX, IF_PQ, IF_Z1Z1, IF_U2, IF_S2, IF_H, IF_HH, IF_X3, IF_Y3, IF_Z3, IF_B3

	/* Tree combine Round 2: lanes 0..1 += lanes 2..3 */
	.irp off, 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896
	vmovdqa64	IF_AX+\off(%rsp), %zmm0
	vshufi64x2	$0x55, %zmm0, %zmm0, %zmm0	/* lane 2..3 -> lane 0..1 */
	vmovdqa64	%zmm0, IF_PQ+\off(%rsp)
	.endr
	IFMA8_RCB_ADD_IP IF_AX, IF_PQ, IF_Z1Z1, IF_U2, IF_S2, IF_H, IF_HH, IF_X3, IF_Y3, IF_Z3, IF_B3

	/* Tree combine Round 3: pack lane 0 & lane 1 (X0,Y0,Z0, X1,Y1,Z1) -> 1 IFMA8_MUL_P
	 * converts all 6 coords R=2^260 -> R=2^256 simultaneously, then 1 scalar CT RCB add! */
	vmovq		IF_AX+0(%rsp), %xmm0
	vpinsrq		$1, IF_AY+0(%rsp), %xmm0, %xmm0
	vmovq		IF_AZ+0(%rsp), %xmm1
	vpinsrq		$1, IF_AX+8(%rsp), %xmm1, %xmm1
	vinserti64x2	$1, %xmm1, %ymm0, %ymm0
	vmovq		IF_AY+8(%rsp), %xmm2
	vpinsrq		$1, IF_AZ+8(%rsp), %xmm2, %xmm2
	vinserti64x4	$1, %ymm2, %zmm0, %zmm0
	vmovdqa64	%zmm0, IF_T0+0(%rsp)
	vpbroadcastq	.Lp256_r256_to_r52_0(%rip), %zmm2
	vmovdqa64	%zmm2, IF_Z1Z1+0(%rsp)

	vmovq		IF_AX+64(%rsp), %xmm0
	vpinsrq		$1, IF_AY+64(%rsp), %xmm0, %xmm0
	vmovq		IF_AZ+64(%rsp), %xmm1
	vpinsrq		$1, IF_AX+72(%rsp), %xmm1, %xmm1
	vinserti64x2	$1, %xmm1, %ymm0, %ymm0
	vmovq		IF_AY+72(%rsp), %xmm2
	vpinsrq		$1, IF_AZ+72(%rsp), %xmm2, %xmm2
	vinserti64x4	$1, %ymm2, %zmm0, %zmm0
	vmovdqa64	%zmm0, IF_T0+64(%rsp)
	vpbroadcastq	.Lp256_r256_to_r52_1(%rip), %zmm2
	vmovdqa64	%zmm2, IF_Z1Z1+64(%rsp)

	vmovq		IF_AX+128(%rsp), %xmm0
	vpinsrq		$1, IF_AY+128(%rsp), %xmm0, %xmm0
	vmovq		IF_AZ+128(%rsp), %xmm1
	vpinsrq		$1, IF_AX+136(%rsp), %xmm1, %xmm1
	vinserti64x2	$1, %xmm1, %ymm0, %ymm0
	vmovq		IF_AY+136(%rsp), %xmm2
	vpinsrq		$1, IF_AZ+136(%rsp), %xmm2, %xmm2
	vinserti64x4	$1, %ymm2, %zmm0, %zmm0
	vmovdqa64	%zmm0, IF_T0+128(%rsp)
	vpbroadcastq	.Lp256_r256_to_r52_2(%rip), %zmm2
	vmovdqa64	%zmm2, IF_Z1Z1+128(%rsp)

	vmovq		IF_AX+192(%rsp), %xmm0
	vpinsrq		$1, IF_AY+192(%rsp), %xmm0, %xmm0
	vmovq		IF_AZ+192(%rsp), %xmm1
	vpinsrq		$1, IF_AX+200(%rsp), %xmm1, %xmm1
	vinserti64x2	$1, %xmm1, %ymm0, %ymm0
	vmovq		IF_AY+200(%rsp), %xmm2
	vpinsrq		$1, IF_AZ+200(%rsp), %xmm2, %xmm2
	vinserti64x4	$1, %ymm2, %zmm0, %zmm0
	vmovdqa64	%zmm0, IF_T0+192(%rsp)
	vpbroadcastq	.Lp256_r256_to_r52_3(%rip), %zmm2
	vmovdqa64	%zmm2, IF_Z1Z1+192(%rsp)

	vmovq		IF_AX+256(%rsp), %xmm0
	vpinsrq		$1, IF_AY+256(%rsp), %xmm0, %xmm0
	vmovq		IF_AZ+256(%rsp), %xmm1
	vpinsrq		$1, IF_AX+264(%rsp), %xmm1, %xmm1
	vinserti64x2	$1, %xmm1, %ymm0, %ymm0
	vmovq		IF_AY+264(%rsp), %xmm2
	vpinsrq		$1, IF_AZ+264(%rsp), %xmm2, %xmm2
	vinserti64x4	$1, %ymm2, %zmm0, %zmm0
	vmovdqa64	%zmm0, IF_T0+256(%rsp)
	vpbroadcastq	.Lp256_r256_to_r52_4(%rip), %zmm2
	vmovdqa64	%zmm2, IF_Z1Z1+256(%rsp)

	IFMA8_MUL_P IF_X3, IF_T0, IF_Z1Z1
	vmovdqa64	IF_X3+0(%rsp), %zmm0
	vmovdqa64	IF_X3+64(%rsp), %zmm1
	vmovdqa64	IF_X3+128(%rsp), %zmm2
	vmovdqa64	IF_X3+192(%rsp), %zmm3
	vmovdqa64	IF_X3+256(%rsp), %zmm4
	IFMA8_NORM_P
	vmovdqa64	%zmm0, IF_X3+0(%rsp)
	vmovdqa64	%zmm1, IF_X3+64(%rsp)
	vmovdqa64	%zmm2, IF_X3+128(%rsp)
	vmovdqa64	%zmm3, IF_X3+192(%rsp)
	vmovdqa64	%zmm4, IF_X3+256(%rsp)

	/* Unpack P0 (lanes 0,1,2) into IF_PQ+0 and P1 (lanes 3,4,5) into IF_PQ+96 */
	leaq	IF_PQ+0(%rsp), %rdi
	IFMA8_UNPACK_LANE 0, %rdi
	leaq	IF_PQ+32(%rsp), %rdi
	IFMA8_UNPACK_LANE 1, %rdi
	leaq	IF_PQ+64(%rsp), %rdi
	IFMA8_UNPACK_LANE 2, %rdi
	leaq	IF_PQ+96(%rsp), %rdi
	IFMA8_UNPACK_LANE 3, %rdi
	leaq	IF_PQ+128(%rsp), %rdi
	IFMA8_UNPACK_LANE 4, %rdi
	leaq	IF_PQ+160(%rsp), %rdi
	IFMA8_UNPACK_LANE 5, %rdi

	vzeroupper

	/* Final complete CT projective add P0 + P1 -> IF_PQ+192 (saves 14 ZMM muls!) */
	leaq	IF_PQ+192(%rsp), %rdi
	leaq	IF_PQ+0(%rsp), %rsi
	leaq	IF_PQ+96(%rsp), %rdx
	call	hw_p256_point_add_bmi2_adx

	/* Write (X, Y, Z) to output pointers */
	movq	IF_OUTX(%rsp), %rdi
	movq	IF_OUTY(%rsp), %rsi
	movq	IF_OUTZ(%rsp), %rdx
	.irp off, 0, 8, 16, 24
	movq	IF_PQ+192+\off(%rsp), %rax
	movq	%rax, \off(%rdi)
	movq	IF_PQ+224+\off(%rsp), %rax
	movq	%rax, \off(%rsi)
	movq	IF_PQ+256+\off(%rsp), %rax
	movq	%rax, \off(%rdx)
	.endr

	/* If flip == 1 (k > half_n) && Y != 0, negate Y mod p */
	movq	IF_OUTY(%rsp), %rsi
	movq	0(%rsi), %r8
	movq	8(%rsi), %r9
	movq	16(%rsi), %r10
	movq	24(%rsi), %r11
	movq	%r8, %rax
	orq	%r9, %rax
	orq	%r10, %rax
	orq	%r11, %rax
	movq	IF_FLIP(%rsp), %rbx
	testq	%rax, %rax
	movl	$0, %ecx
	cmovzq	%rcx, %rbx
	movq	$-1, %rax
	movl	$0xffffffff, %edx
	xorl	%ecx, %ecx
	movq	.Lp256_p3(%rip), %rdi
	subq	%r8, %rax
	sbbq	%r9, %rdx
	sbbq	%r10, %rcx
	sbbq	%r11, %rdi
	testq	%rbx, %rbx
	cmovnzq	%rax, %r8
	cmovnzq	%rdx, %r9
	cmovnzq	%rcx, %r10
	cmovnzq	%rdi, %r11
	movq	%r8, 0(%rsi)
	movq	%r9, 8(%rsi)
	movq	%r10, 16(%rsi)
	movq	%r11, 24(%rsi)

	vzeroupper

	.if \is_pub
	/* Convert projective (X_p, Y_p, Z_p) -> Jacobian (X_p*Z_p, Y_p*Z_p^2, Z_p) */
	movq	IF_OUTZ(%rsp), %rsi
	leaq	IF_T0(%rsp), %rdi
	call	.Lp256_sqr_p_core		/* Z^2 */
	movq	IF_OUTX(%rsp), %rdi
	movq	%rdi, %rsi
	movq	IF_OUTZ(%rsp), %rcx
	call	.Lp256_mul_p_core		/* X_j = X_p * Z */
	movq	IF_OUTY(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	IF_T0(%rsp), %rcx
	call	.Lp256_mul_p_core		/* Y_j = Y_p * Z^2 */
	.else
	/* Save original rsp before wiping stack workspace (contains secret k and partial points) */
	movq	IF_ORIGSP(%rsp), %rbp
	xorl	%eax, %eax
	movq	%rsp, %rdi
	movl	$(IF_SZ / 8), %ecx
	rep stosq
	movq	%rbp, %rsp
	.endif

	.if \is_pub
	movq	IF_ORIGSP(%rsp), %rsp
	.endif
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret
	.size \fname, .-\fname
.endm

DEFINE_IFMA8_MUL_G hw_p256_mul_g_avx512ifma, 0
DEFINE_IFMA8_MUL_G hw_p256_mul_g_pub_avx512ifma, 1

/* ==========================================================================
 * 2-lane AVX-512 IFMA (5x52, R = 2^260 mod p) P-256 variable-base scalar mul
 *
 *   hw_p256_mul_var_ifma2(point_jac *r, const int8_t w2[257], int top,
 *                         const uint64_t q_aff[8])
 *
 * Public inputs only (hw_p256_verify when AVX-512 IFMA is available).
 * Parallelizes dbl-2001-b (3M+5S -> 2S+2M = 4 ops) and madd-2007-bl
 * (7M+4S -> 2S+4M = 6 ops) across the two 64-bit lanes of XMM registers.
 * Uses shift-based Montgomery reduction (I2_RED) and zero-branch k=a>>256
 * reduction (I2_RED_K256).
 *
 * Pinned XMM constants:
 *   xmm26 = 0xff, xmm27 = MASK52, xmm28 = p1, xmm29 = p3, xmm30 = p4, xmm31 = 0
 * ========================================================================== */
.macro I2_SB breg, t0, t1, t2, t3, t4, t5
	vpmadd52luq	%xmm0, \breg, \t0
	vpmadd52huq	%xmm0, \breg, \t1
	vpmadd52luq	%xmm1, \breg, \t1
	vpmadd52huq	%xmm1, \breg, \t2
	vpmadd52luq	%xmm2, \breg, \t2
	vpmadd52huq	%xmm2, \breg, \t3
	vpmadd52luq	%xmm3, \breg, \t3
	vpmadd52huq	%xmm3, \breg, \t4
	vpmadd52luq	%xmm4, \breg, \t4
	vpmadd52huq	%xmm4, \breg, \t5
.endm

.macro I2_RED t0, t1, t2, t3, t4, t5
	vpandq		%xmm27, \t0, %xmm21
	vpsrlq		$52, \t0, %xmm22
	vpandq		%xmm26, %xmm21, %xmm23
	vpsllq		$44, %xmm23, %xmm23
	vpaddq		%xmm22, \t1, \t1
	vpaddq		%xmm23, \t1, \t1
	vpsrlq		$8, %xmm21, %xmm22
	vpaddq		%xmm22, \t2, \t2
	vpmadd52luq	%xmm29, %xmm21, \t3
	vpmadd52huq	%xmm29, %xmm21, \t4
	vpmadd52luq	%xmm30, %xmm21, \t4
	vpmadd52huq	%xmm30, %xmm21, \t5
.endm

.macro I2_CARRY t0, t1, t2, t3, t4
	vpsrlq		$52, \t0, %xmm20
	vpandq		%xmm27, \t0, %xmm0
	vpaddq		%xmm20, \t1, %xmm1
	vpsrlq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vpaddq		%xmm20, \t2, %xmm2
	vpsrlq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vpaddq		%xmm20, \t3, %xmm3
	vpsrlq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vpaddq		%xmm20, \t4, %xmm4
.endm

.macro I2_CARRY_R
	vpsrlq		$52, %xmm0, %xmm20
	vpandq		%xmm27, %xmm0, %xmm0
	vpaddq		%xmm20, %xmm1, %xmm1
	vpsrlq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vpaddq		%xmm20, %xmm2, %xmm2
	vpsrlq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vpaddq		%xmm20, %xmm3, %xmm3
	vpsrlq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm4, %xmm4
.endm

.macro I2_CARRY_B
	vpsrlq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsrlq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vpaddq		%xmm20, %xmm7, %xmm7
	vpsrlq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsrlq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vpaddq		%xmm20, %xmm9, %xmm9
.endm

/* Fused single-sweep reduction of uncarried xmm0..4 (from bias-sub with 0 < a < 2^260,
 * where carry/borrow into limb 4 is in [-2, +4] and a4 >= 2^48).
 * Uses k = (a4 + (a3 >>s 52) - 1) >> 48 so r = a - k*p is ALWAYS >= 0 and < 2.0001*p.
 * Eliminates an entire 5-limb serial vpsraq sweep! */
.macro I2_RED_K256_FUSED
	vpsraq		$52, %xmm3, %xmm20
	vpaddq		%xmm4, %xmm20, %xmm20
	vpsubq		.Lp256_scan_one(%rip){1to2}, %xmm20, %xmm20
	vpsrlq		$48, %xmm20, %xmm20
	vpaddq		%xmm20, %xmm0, %xmm0
	vpsllq		$44, %xmm20, %xmm21
	vpsubq		%xmm21, %xmm1, %xmm1
	vpsllq		$36, %xmm20, %xmm22
	vpsubq		%xmm22, %xmm3, %xmm3
	vpsllq		$48, %xmm20, %xmm23
	vpsubq		%xmm23, %xmm4, %xmm4
	vpsllq		$16, %xmm20, %xmm23
	vpaddq		%xmm23, %xmm4, %xmm4
	vpsraq		$52, %xmm0, %xmm20
	vpandq		%xmm27, %xmm0, %xmm0
	vpaddq		%xmm20, %xmm1, %xmm1
	vpsraq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vpaddq		%xmm20, %xmm2, %xmm2
	vpsraq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vpaddq		%xmm20, %xmm3, %xmm3
	vpsraq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm4, %xmm4
.endm

/* Zero-branch reduction of xmm0..4 (0 <= a < 2^260, limbs < 2^52) to [0, 1.0001*p). */
.macro I2_RED_K256
	vpsrlq		$48, %xmm4, %xmm20
	vpandq		.Lp256_mask48(%rip){1to2}, %xmm4, %xmm4
	vpaddq		%xmm20, %xmm0, %xmm0
	vpsllq		$44, %xmm20, %xmm21
	vpsubq		%xmm21, %xmm1, %xmm1
	vpsllq		$36, %xmm20, %xmm22
	vpsubq		%xmm22, %xmm3, %xmm3
	vpsllq		$16, %xmm20, %xmm23
	vpaddq		%xmm23, %xmm4, %xmm4
	vpsraq		$52, %xmm0, %xmm20
	vpandq		%xmm27, %xmm0, %xmm0
	vpaddq		%xmm20, %xmm1, %xmm1
	vpsraq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vpaddq		%xmm20, %xmm2, %xmm2
	vpsraq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vpaddq		%xmm20, %xmm3, %xmm3
	vpsraq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm4, %xmm4
.endm

.macro I2_SQR_R
	vpxorq		%xmm10, %xmm10, %xmm10
	vpxorq		%xmm11, %xmm11, %xmm11
	vpxorq		%xmm12, %xmm12, %xmm12
	vpxorq		%xmm13, %xmm13, %xmm13
	vpxorq		%xmm14, %xmm14, %xmm14
	vpxorq		%xmm15, %xmm15, %xmm15
	vpxorq		%xmm16, %xmm16, %xmm16
	vpxorq		%xmm17, %xmm17, %xmm17
	vpxorq		%xmm18, %xmm18, %xmm18
	vpxorq		%xmm19, %xmm19, %xmm19
	vpmadd52luq	%xmm1, %xmm0, %xmm11
	vpmadd52huq	%xmm1, %xmm0, %xmm12
	vpmadd52luq	%xmm2, %xmm0, %xmm12
	vpmadd52huq	%xmm2, %xmm0, %xmm13
	vpmadd52luq	%xmm3, %xmm0, %xmm13
	vpmadd52huq	%xmm3, %xmm0, %xmm14
	vpmadd52luq	%xmm4, %xmm0, %xmm14
	vpmadd52huq	%xmm4, %xmm0, %xmm15
	vpmadd52luq	%xmm2, %xmm1, %xmm13
	vpmadd52huq	%xmm2, %xmm1, %xmm14
	vpmadd52luq	%xmm3, %xmm1, %xmm14
	vpmadd52huq	%xmm3, %xmm1, %xmm15
	vpmadd52luq	%xmm4, %xmm1, %xmm15
	vpmadd52huq	%xmm4, %xmm1, %xmm16
	vpmadd52luq	%xmm3, %xmm2, %xmm15
	vpmadd52huq	%xmm3, %xmm2, %xmm16
	vpmadd52luq	%xmm4, %xmm2, %xmm16
	vpmadd52huq	%xmm4, %xmm2, %xmm17
	vpmadd52luq	%xmm4, %xmm3, %xmm17
	vpmadd52huq	%xmm4, %xmm3, %xmm18
	vpaddq		%xmm11, %xmm11, %xmm11
	vpaddq		%xmm12, %xmm12, %xmm12
	vpaddq		%xmm13, %xmm13, %xmm13
	vpaddq		%xmm14, %xmm14, %xmm14
	vpaddq		%xmm15, %xmm15, %xmm15
	vpaddq		%xmm16, %xmm16, %xmm16
	vpaddq		%xmm17, %xmm17, %xmm17
	vpaddq		%xmm18, %xmm18, %xmm18
	vpmadd52luq	%xmm0, %xmm0, %xmm10
	vpmadd52huq	%xmm0, %xmm0, %xmm11
	vpmadd52luq	%xmm1, %xmm1, %xmm12
	vpmadd52huq	%xmm1, %xmm1, %xmm13
	vpmadd52luq	%xmm2, %xmm2, %xmm14
	vpmadd52huq	%xmm2, %xmm2, %xmm15
	vpmadd52luq	%xmm3, %xmm3, %xmm16
	vpmadd52huq	%xmm3, %xmm3, %xmm17
	vpmadd52luq	%xmm4, %xmm4, %xmm18
	vpmadd52huq	%xmm4, %xmm4, %xmm19
	I2_RED %xmm10, %xmm11, %xmm12, %xmm13, %xmm14, %xmm15
	I2_RED %xmm11, %xmm12, %xmm13, %xmm14, %xmm15, %xmm16
	I2_RED %xmm12, %xmm13, %xmm14, %xmm15, %xmm16, %xmm17
	I2_RED %xmm13, %xmm14, %xmm15, %xmm16, %xmm17, %xmm18
	I2_RED %xmm14, %xmm15, %xmm16, %xmm17, %xmm18, %xmm19
	I2_CARRY %xmm15, %xmm16, %xmm17, %xmm18, %xmm19
.endm

.macro I2_MUL_R
	vpxorq		%xmm10, %xmm10, %xmm10
	vpxorq		%xmm11, %xmm11, %xmm11
	vpxorq		%xmm12, %xmm12, %xmm12
	vpxorq		%xmm13, %xmm13, %xmm13
	vpxorq		%xmm14, %xmm14, %xmm14
	vpxorq		%xmm15, %xmm15, %xmm15
	vpxorq		%xmm16, %xmm16, %xmm16
	vpxorq		%xmm17, %xmm17, %xmm17
	vpxorq		%xmm18, %xmm18, %xmm18
	vpxorq		%xmm19, %xmm19, %xmm19
	I2_SB %xmm5, %xmm10, %xmm11, %xmm12, %xmm13, %xmm14, %xmm15
	I2_SB %xmm6, %xmm11, %xmm12, %xmm13, %xmm14, %xmm15, %xmm16
	I2_SB %xmm7, %xmm12, %xmm13, %xmm14, %xmm15, %xmm16, %xmm17
	I2_SB %xmm8, %xmm13, %xmm14, %xmm15, %xmm16, %xmm17, %xmm18
	I2_SB %xmm9, %xmm14, %xmm15, %xmm16, %xmm17, %xmm18, %xmm19
	I2_RED %xmm10, %xmm11, %xmm12, %xmm13, %xmm14, %xmm15
	I2_RED %xmm11, %xmm12, %xmm13, %xmm14, %xmm15, %xmm16
	I2_RED %xmm12, %xmm13, %xmm14, %xmm15, %xmm16, %xmm17
	I2_RED %xmm13, %xmm14, %xmm15, %xmm16, %xmm17, %xmm18
	I2_RED %xmm14, %xmm15, %xmm16, %xmm17, %xmm18, %xmm19
	I2_CARRY %xmm15, %xmm16, %xmm17, %xmm18, %xmm19
.endm

.macro I2_STORE off
	vmovdqa64	%xmm0, \off+0(%rsp)
	vmovdqa64	%xmm1, \off+16(%rsp)
	vmovdqa64	%xmm2, \off+32(%rsp)
	vmovdqa64	%xmm3, \off+48(%rsp)
	vmovdqa64	%xmm4, \off+64(%rsp)
.endm

.macro I2_LOAD off
	vmovdqa64	\off+0(%rsp), %xmm0
	vmovdqa64	\off+16(%rsp), %xmm1
	vmovdqa64	\off+32(%rsp), %xmm2
	vmovdqa64	\off+48(%rsp), %xmm3
	vmovdqa64	\off+64(%rsp), %xmm4
.endm

.macro I2_LOAD_B off
	vmovdqa64	\off+0(%rsp), %xmm5
	vmovdqa64	\off+16(%rsp), %xmm6
	vmovdqa64	\off+32(%rsp), %xmm7
	vmovdqa64	\off+48(%rsp), %xmm8
	vmovdqa64	\off+64(%rsp), %xmm9
.endm

/* Normalize xmm0..4 from [0, 2*p) -> [0, p) */
.macro I2_NORM_P
	vpsubq		%xmm27, %xmm0, %xmm5
	vpsraq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vpsubq		%xmm28, %xmm1, %xmm6
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsraq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vpaddq		%xmm20, %xmm2, %xmm7
	vpsraq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vpsubq		%xmm29, %xmm3, %xmm8
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsraq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vpsubq		%xmm30, %xmm4, %xmm9
	vpaddq		%xmm20, %xmm9, %xmm9
	vpcmpgtq	%xmm9, %xmm31, %k1
	vpblendmq	%xmm0, %xmm5, %xmm0{%k1}
	vpblendmq	%xmm1, %xmm6, %xmm1{%k1}
	vpblendmq	%xmm2, %xmm7, %xmm2{%k1}
	vpblendmq	%xmm3, %xmm8, %xmm3{%k1}
	vpblendmq	%xmm4, %xmm9, %xmm4{%k1}
.endm

/* Pack 4x64 Montgomery (R=2^256) at (base) into 5x52 in lane 0 of dst_off (uses r8..r11, rax, r14=MASK52) */
.macro I2_PACK_4x64 ptr, dst_off
	movq		0(\ptr), %r8
	movq		8(\ptr), %r9
	movq		16(\ptr), %r10
	movq		24(\ptr), %r11
	movq		%r8, %rax
	andq		%r14, %rax
	vmovq		%rax, %xmm0
	shrdq		$52, %r9, %r8
	andq		%r14, %r8
	vmovq		%r8, %xmm1
	shrdq		$40, %r10, %r9
	andq		%r14, %r9
	vmovq		%r9, %xmm2
	shrdq		$28, %r11, %r10
	andq		%r14, %r10
	vmovq		%r10, %xmm3
	shrq		$16, %r11
	vmovq		%r11, %xmm4
	I2_STORE	\dst_off
.endm

/* Stack layout for hw_p256_mul_var_ifma2 (64-byte aligned via %rbp) */
	.equ	IV_OUT,    0	/* 8 B */
	.equ	IV_W2,     8	/* 8 B */
	.equ	IV_I,      16	/* 8 B */
	.equ	IV_QAFF,   24	/* 8 B */
	.equ	IV_CNT,    32	/* 8 B */
	.equ	IV_ZY,     64	/* 80 B: [Z, Y] in R=2^260 */
	.equ	IV_XX,     144	/* 80 B: [X, X] in R=2^260 */
	.equ	IV_DG,     224	/* 80 B: scratch */
	.equ	IV_B2,     304	/* 80 B: scratch */
	.equ	IV_BA,     384	/* 80 B: scratch */
	.equ	IV_XZ,     464	/* 80 B: scratch */
	.equ	IV_QA,     544	/* 80 B: [qx, qy] in R=2^260 */
	.equ	IV_IJ,     624	/* 80 B: scratch */
	.equ	IV_HH,     704	/* 80 B: scratch */
	.equ	IV_QT52,   784	/* 8 * 80 = 640 B: precomputed affine odd multiples [qx, qy] in R=2^260 */
	.equ	IV_QTAB,   1424	/* 8 * 96 = 768 B: Jacobian 4x64 table for precompute */
	.equ	IV_Q2,     2192	/* 96 B */
	.equ	IV_PROD,   2288	/* 8 * 32 = 256 B */
	.equ	IV_T0,     2544	/* 32 B */
	.equ	IV_T1,     2576	/* 32 B */
	.equ	IV_T2,     2608	/* 32 B */
	.equ	IV_ORIGSP, 2640	/* 8 B */
	.equ	IV_QAFF_T, 2656	/* 8 * 64 = 512 B: 4x64 affine table for fallback / pack */
	.equ	IV_SZ,     3200

/* 2-lane IFMA dbl-2001-b on IV_ZY=[Z,Y], IV_XX=[X,X]. Both < 1.0001*p on entry/exit. */
.macro I2_DBL_JAC_M
	I2_LOAD		IV_ZY
	I2_SQR_R
	I2_STORE	IV_DG

	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_DG+(16*\l)(%rsp), %xmm10
	vmovdqa64	IV_XX+(16*\l)(%rsp), %xmm11
	vpunpcklqdq	%xmm10, %xmm10, %xmm12
	vpaddq		%xmm12, %xmm11, %xmm13
	vpunpckhqdq	%xmm13, %xmm10, %xmm13
	vmovdqa64	%xmm13, IV_B2+(16*\l)(%rsp)
	.endr
	vmovdqa64	IV_XX+0(%rsp), %xmm0
	vpaddq		.Lp256_2p0_52(%rip){1to2}, %xmm0, %xmm0
	vmovdqa64	IV_DG+0(%rsp), %xmm6
	vpunpcklqdq	%xmm6, %xmm6, %xmm6
	vpsubq		%xmm6, %xmm0, %xmm0
	vpsraq		$52, %xmm0, %xmm20
	vpandq		%xmm27, %xmm0, %xmm0
	vmovdqa64	IV_XX+16(%rsp), %xmm1
	vpaddq		.Lp256_2p1_52(%rip){1to2}, %xmm1, %xmm1
	vmovdqa64	IV_DG+16(%rsp), %xmm6
	vpunpcklqdq	%xmm6, %xmm6, %xmm6
	vpsubq		%xmm6, %xmm1, %xmm1
	vpaddq		%xmm20, %xmm1, %xmm1
	vpsraq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vmovdqa64	IV_XX+32(%rsp), %xmm2
	vmovdqa64	IV_DG+32(%rsp), %xmm6
	vpunpcklqdq	%xmm6, %xmm6, %xmm6
	vpsubq		%xmm6, %xmm2, %xmm2
	vpaddq		%xmm20, %xmm2, %xmm2
	vpsraq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vmovdqa64	IV_XX+48(%rsp), %xmm3
	vpaddq		.Lp256_2p3_52(%rip){1to2}, %xmm3, %xmm3
	vmovdqa64	IV_DG+48(%rsp), %xmm6
	vpunpcklqdq	%xmm6, %xmm6, %xmm6
	vpsubq		%xmm6, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm3, %xmm3
	vpsraq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vmovdqa64	IV_XX+64(%rsp), %xmm4
	vpaddq		.Lp256_2p4_52(%rip){1to2}, %xmm4, %xmm4
	vmovdqa64	IV_DG+64(%rsp), %xmm6
	vpunpcklqdq	%xmm6, %xmm6, %xmm6
	vpsubq		%xmm6, %xmm4, %xmm4
	vpaddq		%xmm20, %xmm4, %xmm4
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_XX+(16*\l)(%rsp), %xmm6
	vpunpcklqdq	%xmm\l, %xmm6, %xmm\l
	.endr
	I2_LOAD_B	IV_B2
	I2_CARRY_B

	I2_MUL_R
	.irp l, 0, 1, 2, 3, 4
	vpaddq		%xmm\l, %xmm\l, %xmm5
	vpaddq		%xmm\l, %xmm5, %xmm6
	vpaddq		%xmm5, %xmm5, %xmm5
	vpblendd	$0x0c, %xmm6, %xmm5, %xmm\l
	.endr
	vpsrlq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm4, %xmm4
	I2_RED_K256
	I2_STORE	IV_BA

	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_ZY+(16*\l)(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm6
	vpaddq		%xmm5, %xmm6, %xmm5
	vpunpckhqdq	%xmm\l, %xmm\l, %xmm6
	vpunpcklqdq	%xmm5, %xmm6, %xmm\l
	.endr
	I2_CARRY_R

	I2_SQR_R
	I2_STORE	IV_XZ

	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_DG+(16*\l)(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm6
	vpaddq		%xmm5, %xmm6, %xmm5
	vmovdqa64	IV_BA+(16*\l)(%rsp), %xmm6
	vpaddq		%xmm6, %xmm6, %xmm6
	vpunpcklqdq	%xmm5, %xmm6, %xmm\l
	.endr
	I2_CARRY_R
	/* [X3, Z3] = IV_XZ + 6*p - [2*b4, gamma+delta] -> SINGLE-SWEEP I2_RED_K256_FUSED */
	vmovdqa64	IV_XZ+0(%rsp), %xmm5
	vpaddq		.Lp256_6p0_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm0, %xmm5, %xmm0
	vmovdqa64	IV_XZ+16(%rsp), %xmm5
	vpaddq		.Lp256_6p1_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm1, %xmm5, %xmm1
	vmovdqa64	IV_XZ+32(%rsp), %xmm5
	vpsubq		%xmm2, %xmm5, %xmm2
	vmovdqa64	IV_XZ+48(%rsp), %xmm5
	vpaddq		.Lp256_6p3_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm3, %xmm5, %xmm3
	vmovdqa64	IV_XZ+64(%rsp), %xmm5
	vpaddq		.Lp256_6p4_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm4, %xmm5, %xmm4
	I2_RED_K256_FUSED
	I2_STORE	IV_XZ

	.irp l, 0, 1, 2, 3, 4
	vpunpcklqdq	%xmm\l, %xmm\l, %xmm5
	vmovdqa64	%xmm5, IV_XX+(16*\l)(%rsp)
	.endr

	/* Step 4 (M): A = [alpha, gamma], B = [b4 - X3 + 4p, gamma] (4p handles X3 up to 2.0001*p) */
	vmovdqa64	IV_BA+0(%rsp), %xmm5
	vpaddq		.Lp256_4p0_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		IV_XZ+0(%rsp), %xmm5, %xmm5
	vpsraq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vmovdqa64	IV_BA+16(%rsp), %xmm6
	vpaddq		.Lp256_4p1_52(%rip){1to2}, %xmm6, %xmm6
	vpsubq		IV_XZ+16(%rsp), %xmm6, %xmm6
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsraq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vmovdqa64	IV_BA+32(%rsp), %xmm7
	vpsubq		IV_XZ+32(%rsp), %xmm7, %xmm7
	vpaddq		%xmm20, %xmm7, %xmm7
	vpsraq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vmovdqa64	IV_BA+48(%rsp), %xmm8
	vpaddq		.Lp256_4p3_52(%rip){1to2}, %xmm8, %xmm8
	vpsubq		IV_XZ+48(%rsp), %xmm8, %xmm8
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsraq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vmovdqa64	IV_BA+64(%rsp), %xmm9
	vpaddq		.Lp256_4p4_52(%rip){1to2}, %xmm9, %xmm9
	vpsubq		IV_XZ+64(%rsp), %xmm9, %xmm9
	vpaddq		%xmm20, %xmm9, %xmm9

	vmovdqa64	IV_DG+0(%rsp), %xmm10
	vmovdqa64	IV_BA+0(%rsp), %xmm11
	vpunpckhqdq	%xmm10, %xmm11, %xmm0
	vpblendd	$0x0c, %xmm10, %xmm5, %xmm5
	vmovdqa64	IV_DG+16(%rsp), %xmm10
	vmovdqa64	IV_BA+16(%rsp), %xmm11
	vpunpckhqdq	%xmm10, %xmm11, %xmm1
	vpblendd	$0x0c, %xmm10, %xmm6, %xmm6
	vmovdqa64	IV_DG+32(%rsp), %xmm10
	vmovdqa64	IV_BA+32(%rsp), %xmm11
	vpunpckhqdq	%xmm10, %xmm11, %xmm2
	vpblendd	$0x0c, %xmm10, %xmm7, %xmm7
	vmovdqa64	IV_DG+48(%rsp), %xmm10
	vmovdqa64	IV_BA+48(%rsp), %xmm11
	vpunpckhqdq	%xmm10, %xmm11, %xmm3
	vpblendd	$0x0c, %xmm10, %xmm8, %xmm8
	vmovdqa64	IV_DG+64(%rsp), %xmm10
	vmovdqa64	IV_BA+64(%rsp), %xmm11
	vpunpckhqdq	%xmm10, %xmm11, %xmm4
	vpblendd	$0x0c, %xmm10, %xmm9, %xmm9

	I2_MUL_R

	/* Y3 = Y3_t + 12*p - 8*g2_t -> SINGLE-SWEEP I2_RED_K256_FUSED */
	vpunpckhqdq	%xmm0, %xmm0, %xmm5
	vpsllq		$3, %xmm5, %xmm5
	vpaddq		.Lp256_12p0_52(%rip){1to2}, %xmm0, %xmm0
	vpsubq		%xmm5, %xmm0, %xmm0
	vpunpckhqdq	%xmm1, %xmm1, %xmm5
	vpsllq		$3, %xmm5, %xmm5
	vpaddq		.Lp256_12p1_52(%rip){1to2}, %xmm1, %xmm1
	vpsubq		%xmm5, %xmm1, %xmm1
	vpunpckhqdq	%xmm2, %xmm2, %xmm5
	vpsllq		$3, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm2, %xmm2
	vpunpckhqdq	%xmm3, %xmm3, %xmm5
	vpsllq		$3, %xmm5, %xmm5
	vpaddq		.Lp256_12p3_52(%rip){1to2}, %xmm3, %xmm3
	vpsubq		%xmm5, %xmm3, %xmm3
	vpunpckhqdq	%xmm4, %xmm4, %xmm5
	vpsllq		$3, %xmm5, %xmm5
	vpaddq		.Lp256_12p4_52(%rip){1to2}, %xmm4, %xmm4
	vpsubq		%xmm5, %xmm4, %xmm4
	I2_RED_K256_FUSED

	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_XZ+(16*\l)(%rsp), %xmm5
	vshufpd		$0x01, %xmm\l, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+(16*\l)(%rsp)
	.endr
.endm

	.p2align 4
	.globl hw_p256_mul_var_ifma2
	.type hw_p256_mul_var_ifma2, @function
hw_p256_mul_var_ifma2:
	pushq	%rbx
	pushq	%rbp
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rsp, %rbp
	subq	$IV_SZ, %rsp
	andq	$-64, %rsp
	movq	%rbp, IV_ORIGSP(%rsp)

	movq	%rdi, IV_OUT(%rsp)
	movq	%rsi, IV_W2(%rsp)
	movslq	%edx, %rax
	movq	%rax, IV_I(%rsp)
	movq	%rcx, IV_QAFF(%rsp)

	/* Precompute affine odd multiples q_aff_t[0..7] = (1,3,...,15)*Q in 4x64 Montgomery (R=2^256) */
	xorl	%eax, %eax
	.irp off, 0, 8, 16, 24, 32, 40, 48, 56
	movq	\off(%rcx), %rdx
	movq	%rdx, IV_QTAB+\off(%rsp)
	movq	%rdx, IV_QAFF_T+\off(%rsp)
	.endr
	leaq	.Lp256_one_mont(%rip), %rsi
	.irp off, 0, 8, 16, 24
	movq	\off(%rsi), %rdx
	movq	%rdx, IV_QTAB+64+\off(%rsp)
	.endr
	leaq	IV_Q2(%rsp), %rdi
	leaq	IV_QTAB(%rsp), %rsi
	call	.Lp256_dbl_jac_core
	movq	$1, IV_CNT(%rsp)
	.p2align 4
.Liv_pre_loop:
	movq	IV_CNT(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	IV_QTAB(%rsp,%rax,1), %rdi
	leaq	-96(%rdi), %rsi
	leaq	IV_Q2(%rsp), %rdx
	call	hw_p256_point_add_jac_bmi2_adx
	incq	IV_CNT(%rsp)
	cmpq	$8, IV_CNT(%rsp)
	jne	.Liv_pre_loop

	/* Check that no q_tab[1..7].z is zero (rare small-order Q) */
	xorl	%r13d, %r13d
	movl	$1, %r12d
1:
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	movq	IV_QTAB+64(%rsp,%rax,1), %rdx
	orq	IV_QTAB+72(%rsp,%rax,1), %rdx
	orq	IV_QTAB+80(%rsp,%rax,1), %rdx
	orq	IV_QTAB+88(%rsp,%rax,1), %rdx
	jnz	2f
	movl	$1, %r13d
2:
	incl	%r12d
	cmpl	$8, %r12d
	jne	1b
	testl	%r13d, %r13d
	jnz	.Liv_fallback_jac

	/* Montgomery batch inversion of q_tab[1..7].z -> affine IV_QAFF_T[1..7] */
	.irp off, 0, 8, 16, 24
	movq	IV_QTAB+96+64+\off(%rsp), %rax
	movq	%rax, IV_PROD+32+\off(%rsp)
	.endr
	movq	$2, IV_CNT(%rsp)
	.p2align 4
.Liv_pref:
	movq	IV_CNT(%rsp), %rax
	shlq	$5, %rax
	leaq	IV_PROD(%rsp,%rax,1), %rdi
	leaq	-32(%rdi), %rsi
	movq	IV_CNT(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	IV_QTAB+64(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	incq	IV_CNT(%rsp)
	cmpq	$8, IV_CNT(%rsp)
	jne	.Liv_pref

	leaq	IV_T0(%rsp), %rdi
	leaq	IV_PROD+224(%rsp), %rsi
	call	hw_p256_mont_inv_p_pub_bmi2_adx

	movq	$7, IV_CNT(%rsp)
	.p2align 4
.Liv_back:
	movq	IV_CNT(%rsp), %r12
	cmpq	$1, %r12
	je	.Liv_back_last
	movq	%r12, %rax
	shlq	$5, %rax
	leaq	IV_T1(%rsp), %rdi
	leaq	IV_T0(%rsp), %rsi
	leaq	IV_PROD-32(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	movq	IV_CNT(%rsp), %rax
	imulq	$96, %rax, %rax
	leaq	IV_T0(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	IV_QTAB+64(%rsp,%rax,1), %rcx
	call	.Lp256_mul_p_core
	jmp	.Liv_back_conv
.Liv_back_last:
	.irp off, 0, 8, 16, 24
	movq	IV_T0+\off(%rsp), %rax
	movq	%rax, IV_T1+\off(%rsp)
	.endr
.Liv_back_conv:
	leaq	IV_T2(%rsp), %rdi
	leaq	IV_T1(%rsp), %rsi
	call	.Lp256_sqr_p_core
	movq	IV_CNT(%rsp), %r12
	movq	%r12, %rax
	shlq	$6, %rax
	leaq	IV_QAFF_T(%rsp,%rax,1), %rdi
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	leaq	IV_QTAB(%rsp,%rax,1), %rsi
	leaq	IV_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	leaq	IV_T2(%rsp), %rdi
	movq	%rdi, %rsi
	leaq	IV_T1(%rsp), %rcx
	call	.Lp256_mul_p_core
	movq	IV_CNT(%rsp), %r12
	movq	%r12, %rax
	shlq	$6, %rax
	leaq	IV_QAFF_T+32(%rsp,%rax,1), %rdi
	movq	%r12, %rax
	imulq	$96, %rax, %rax
	leaq	IV_QTAB+32(%rsp,%rax,1), %rsi
	leaq	IV_T2(%rsp), %rcx
	call	.Lp256_mul_p_core
	decq	IV_CNT(%rsp)
	jnz	.Liv_back

	/* Pin XMM constants & pack IV_QAFF_T[0..7] -> IV_QT52[0..7] as [qx, qy] in R=2^260 */
	vpbroadcastq	.Lp256_mask8(%rip), %xmm26
	vpbroadcastq	.Lp256_mask52(%rip), %xmm27
	vpbroadcastq	.Lp256_p1_52(%rip), %xmm28
	vpbroadcastq	.Lp256_p3_52(%rip), %xmm29
	vpbroadcastq	.Lp256_p4_52(%rip), %xmm30
	vpxorq		%xmm31, %xmm31, %xmm31
	movq		.Lp256_mask52(%rip), %r14

	xorl		%r12d, %r12d
	.p2align 4
.Liv_pack_tab:
	movq		%r12, %rax
	shlq		$6, %rax
	leaq		IV_QAFF_T(%rsp,%rax,1), %rsi
	I2_PACK_4x64	%rsi, IV_DG
	addq		$32, %rsi
	I2_PACK_4x64	%rsi, IV_B2
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_DG+(16*\l)(%rsp), %xmm10
	vmovdqa64	IV_B2+(16*\l)(%rsp), %xmm11
	vpunpcklqdq	%xmm11, %xmm10, %xmm\l
	.endr
	vpbroadcastq	.Lp256_c256_to_260_0(%rip), %xmm5
	vpbroadcastq	.Lp256_c256_to_260_1(%rip), %xmm6
	vpbroadcastq	.Lp256_c256_to_260_2(%rip), %xmm7
	vpbroadcastq	.Lp256_c256_to_260_3(%rip), %xmm8
	vpbroadcastq	.Lp256_c256_to_260_4(%rip), %xmm9
	I2_MUL_R
	I2_NORM_P
	movq		%r12, %rax
	imulq		$80, %rax, %rax
	leaq		IV_QT52(%rsp,%rax,1), %rdx
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	%xmm\l, (16*\l)(%rdx)
	.endr
	incl		%r12d
	cmpl		$8, %r12d
	jne		.Liv_pack_tab

	/* Helper to init acc from first nonzero digit w2[top] */
	movq		IV_I(%rsp), %rax
	movq		IV_W2(%rsp), %rsi
	movsbq		(%rsi,%rax,1), %rbx
	movq		%rbx, %rcx
	negq		%rcx
	cmovlq		%rbx, %rcx
	decq		%rcx
	shrq		$1, %rcx
	imulq		$80, %rcx, %rcx
	leaq		IV_QT52(%rsp,%rcx,1), %rdx
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	(16*\l)(%rdx), %xmm\l
	.endr
	testq		%rbx, %rbx
	jns		.Liv_init_pos
	/* Negate qy in lane 1: qy' = p - qy (guaranteed 0 < qy < p) */
	vmovdqa64	%xmm27, %xmm5
	vpsubq		%xmm0, %xmm5, %xmm5
	vpsraq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vmovdqa64	%xmm28, %xmm6
	vpsubq		%xmm1, %xmm6, %xmm6
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsraq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vpxorq		%xmm7, %xmm7, %xmm7
	vpsubq		%xmm2, %xmm7, %xmm7
	vpaddq		%xmm20, %xmm7, %xmm7
	vpsraq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vmovdqa64	%xmm29, %xmm8
	vpsubq		%xmm3, %xmm8, %xmm8
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsraq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vmovdqa64	%xmm30, %xmm9
	vpsubq		%xmm4, %xmm9, %xmm9
	vpaddq		%xmm20, %xmm9, %xmm9
	vpblendd	$0x0c, %xmm5, %xmm0, %xmm0
	vpblendd	$0x0c, %xmm6, %xmm1, %xmm1
	vpblendd	$0x0c, %xmm7, %xmm2, %xmm2
	vpblendd	$0x0c, %xmm8, %xmm3, %xmm3
	vpblendd	$0x0c, %xmm9, %xmm4, %xmm4
.Liv_init_pos:
	/* acc = (qx, qy, ONE_52) -> IV_XX=[qx,qx], IV_ZY=[ONE_52, qy] */
	.irp l, 0, 1, 2, 3, 4
	vpunpcklqdq	%xmm\l, %xmm\l, %xmm5
	vmovdqa64	%xmm5, IV_XX+(16*\l)(%rsp)
	.endr
	vpbroadcastq	.Lp256_one0_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm0, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+0(%rsp)
	vpbroadcastq	.Lp256_one1_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm1, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+16(%rsp)
	vpbroadcastq	.Lp256_one2_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm2, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+32(%rsp)
	vpbroadcastq	.Lp256_one3_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm3, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+48(%rsp)
	vpbroadcastq	.Lp256_one4_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm4, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+64(%rsp)

	decq		IV_I(%rsp)
	js		.Liv_done

	.p2align 4
.Liv_loop:
	I2_DBL_JAC_M

	movq		IV_I(%rsp), %rax
	movq		IV_W2(%rsp), %rsi
	movsbq		(%rsi,%rax,1), %rbx
	testq		%rbx, %rbx
	jz		.Liv_next

	/* Load qa = [qx, +/-qy] in R=2^260 into IV_QA */
	movq		%rbx, %rcx
	negq		%rcx
	cmovlq		%rbx, %rcx
	decq		%rcx
	shrq		$1, %rcx
	imulq		$80, %rcx, %rcx
	leaq		IV_QT52(%rsp,%rcx,1), %rdx
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	(16*\l)(%rdx), %xmm\l
	.endr
	testq		%rbx, %rbx
	jns		.Liv_qa_pos
	vmovdqa64	%xmm27, %xmm5
	vpsubq		%xmm0, %xmm5, %xmm5
	vpsraq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vmovdqa64	%xmm28, %xmm6
	vpsubq		%xmm1, %xmm6, %xmm6
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsraq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vpxorq		%xmm7, %xmm7, %xmm7
	vpsubq		%xmm2, %xmm7, %xmm7
	vpaddq		%xmm20, %xmm7, %xmm7
	vpsraq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vmovdqa64	%xmm29, %xmm8
	vpsubq		%xmm3, %xmm8, %xmm8
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsraq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vmovdqa64	%xmm30, %xmm9
	vpsubq		%xmm4, %xmm9, %xmm9
	vpaddq		%xmm20, %xmm9, %xmm9
	vpblendd	$0x0c, %xmm5, %xmm0, %xmm0
	vpblendd	$0x0c, %xmm6, %xmm1, %xmm1
	vpblendd	$0x0c, %xmm7, %xmm2, %xmm2
	vpblendd	$0x0c, %xmm8, %xmm3, %xmm3
	vpblendd	$0x0c, %xmm9, %xmm4, %xmm4
.Liv_qa_pos:
	I2_STORE	IV_QA

	/* Check acc.Z == 0 (fast path; rare Z==p or Z==2p handled cleanly by H==0/hzero_go) */
	I2_LOAD		IV_ZY
	vporq		%xmm1, %xmm0, %xmm5
	vporq		%xmm2, %xmm5, %xmm5
	vporq		%xmm3, %xmm5, %xmm5
	vporq		%xmm4, %xmm5, %xmm5
	vmovq		%xmm5, %rax
	testq		%rax, %rax
	jnz		.Liv_madd_go
	I2_LOAD		IV_QA
	.irp l, 0, 1, 2, 3, 4
	vpunpcklqdq	%xmm\l, %xmm\l, %xmm5
	vmovdqa64	%xmm5, IV_XX+(16*\l)(%rsp)
	.endr
	vpbroadcastq	.Lp256_one0_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm0, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+0(%rsp)
	vpbroadcastq	.Lp256_one1_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm1, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+16(%rsp)
	vpbroadcastq	.Lp256_one2_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm2, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+32(%rsp)
	vpbroadcastq	.Lp256_one3_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm3, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+48(%rsp)
	vpbroadcastq	.Lp256_one4_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm4, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+64(%rsp)
	jmp		.Liv_next

.Liv_madd_go:
	/* 2-lane IFMA madd-2007-bl: 2S + 4M = 6 field op pairs! */
	/* Step 1 (S): [Z1Z1, _] = [Z1^2, _] */
	I2_LOAD		IV_ZY
	I2_SQR_R
	I2_STORE	IV_DG				/* lane0 = Z1Z1 */

	/* Step 2 (M): [U2, Z1Z1Z1] = [qx, Z1] * [Z1Z1, Z1Z1] */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_QA+(16*\l)(%rsp), %xmm10	/* [qx, qy] */
	vmovdqa64	IV_ZY+(16*\l)(%rsp), %xmm11	/* [Z1, Y1] */
	vpunpcklqdq	%xmm11, %xmm10, %xmm\l		/* [qx, Z1] */
	vmovdqa64	IV_DG+(16*\l)(%rsp), %xmm12
	vpunpcklqdq	%xmm12, %xmm12, %xmm12		/* [Z1Z1, Z1Z1] */
	vmovdqa64	%xmm12, IV_B2+(16*\l)(%rsp)
	.endr
	I2_LOAD_B	IV_B2
	I2_MUL_R					/* [U2, Z1^3] */
	I2_STORE	IV_BA

	/* H = U2 - X1 + 4*p -> I2_RED_K256_FUSED (handles X1 up to 2.0001*p) */
	vmovdqa64	IV_BA+0(%rsp), %xmm0
	vpaddq		.Lp256_4p0_52(%rip){1to2}, %xmm0, %xmm0
	vpsubq		IV_XX+0(%rsp), %xmm0, %xmm0
	vmovdqa64	IV_BA+16(%rsp), %xmm1
	vpaddq		.Lp256_4p1_52(%rip){1to2}, %xmm1, %xmm1
	vpsubq		IV_XX+16(%rsp), %xmm1, %xmm1
	vmovdqa64	IV_BA+32(%rsp), %xmm2
	vpsubq		IV_XX+32(%rsp), %xmm2, %xmm2
	vmovdqa64	IV_BA+48(%rsp), %xmm3
	vpaddq		.Lp256_4p3_52(%rip){1to2}, %xmm3, %xmm3
	vpsubq		IV_XX+48(%rsp), %xmm3, %xmm3
	vmovdqa64	IV_BA+64(%rsp), %xmm4
	vpaddq		.Lp256_4p4_52(%rip){1to2}, %xmm4, %xmm4
	vpsubq		IV_XX+64(%rsp), %xmm4, %xmm4
	I2_RED_K256_FUSED
	I2_RED_K256
	I2_NORM_P
	I2_STORE	IV_HH				/* lane0 = H (in [0, p)) */

	/* Check H == 0 */
	vporq		%xmm1, %xmm0, %xmm5
	vporq		%xmm2, %xmm5, %xmm5
	vporq		%xmm3, %xmm5, %xmm5
	vporq		%xmm4, %xmm5, %xmm5
	vmovq		%xmm5, %rax
	testq		%rax, %rax
	jz		.Liv_madd_hzero

	/* Step 3 (M): [S2, HH] = [qy, H] * [Z1^3, H] */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_QA+(16*\l)(%rsp), %xmm10	/* [qx, qy] */
	vmovdqa64	IV_HH+(16*\l)(%rsp), %xmm11	/* [H, _] */
	vshufpd		$0x01, %xmm11, %xmm10, %xmm10	/* [qy, H] */
	vmovdqa64	IV_BA+(16*\l)(%rsp), %xmm12	/* [U2, Z1^3] */
	vshufpd		$0x01, %xmm11, %xmm12, %xmm12	/* [Z1^3, H] */
	vmovdqa64	%xmm10, IV_B2+(16*\l)(%rsp)
	vmovdqa64	%xmm12, IV_XZ+(16*\l)(%rsp)
	.endr
	I2_LOAD		IV_B2
	I2_LOAD_B	IV_XZ
	I2_MUL_R					/* [S2, HH] */
	I2_STORE	IV_BA

	/* Compute [R = 2*(S2 - Y1 + 4p), I = 4*HH] -> I2_RED_K256 (handles Y1 up to 2.0001*p) */
	vmovdqa64	IV_BA+0(%rsp), %xmm0
	vpaddq		.Lp256_4p0_52(%rip){1to2}, %xmm0, %xmm0
	vmovdqa64	IV_ZY+0(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5		/* [Y1, Y1] */
	vpsubq		%xmm5, %xmm0, %xmm0
	vpsraq		$52, %xmm0, %xmm20
	vpandq		%xmm27, %xmm0, %xmm0
	vmovdqa64	IV_BA+16(%rsp), %xmm1
	vpaddq		.Lp256_4p1_52(%rip){1to2}, %xmm1, %xmm1
	vmovdqa64	IV_ZY+16(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm1, %xmm1
	vpaddq		%xmm20, %xmm1, %xmm1
	vpsraq		$52, %xmm1, %xmm20
	vpandq		%xmm27, %xmm1, %xmm1
	vmovdqa64	IV_BA+32(%rsp), %xmm2
	vmovdqa64	IV_ZY+32(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm2, %xmm2
	vpaddq		%xmm20, %xmm2, %xmm2
	vpsraq		$52, %xmm2, %xmm20
	vpandq		%xmm27, %xmm2, %xmm2
	vmovdqa64	IV_BA+48(%rsp), %xmm3
	vpaddq		.Lp256_4p3_52(%rip){1to2}, %xmm3, %xmm3
	vmovdqa64	IV_ZY+48(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm3, %xmm3
	vpaddq		%xmm20, %xmm3, %xmm3
	vpsraq		$52, %xmm3, %xmm20
	vpandq		%xmm27, %xmm3, %xmm3
	vmovdqa64	IV_BA+64(%rsp), %xmm4
	vpaddq		.Lp256_4p4_52(%rip){1to2}, %xmm4, %xmm4
	vmovdqa64	IV_ZY+64(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm4, %xmm4
	vpaddq		%xmm20, %xmm4, %xmm4
	/* Pack [2*(S2-Y1+2p), 4*HH] -> carry -> I2_RED_K256 */
	.irp l, 0, 1, 2, 3, 4
	vpaddq		%xmm\l, %xmm\l, %xmm\l		/* lane0 = 2*(S2-Y1+2p) */
	vmovdqa64	IV_BA+(16*\l)(%rsp), %xmm5	/* [S2, HH] */
	vpsllq		$2, %xmm5, %xmm5		/* lane1 = 4*HH */
	vpblendd	$0x0c, %xmm5, %xmm\l, %xmm\l	/* [R_raw, I_raw] */
	.endr
	I2_CARRY_R
	I2_RED_K256					/* [R, I] (< 1.0001*p) */
	I2_STORE	IV_IJ

	/* Step 4 (M): [J, V] = [H, X1] * [I, I] */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_HH+(16*\l)(%rsp), %xmm10	/* [H, _] */
	vmovdqa64	IV_XX+(16*\l)(%rsp), %xmm11	/* [X1, X1] */
	vpunpcklqdq	%xmm11, %xmm10, %xmm\l		/* [H, X1] */
	vmovdqa64	IV_IJ+(16*\l)(%rsp), %xmm12	/* [R, I] */
	vpunpckhqdq	%xmm12, %xmm12, %xmm12		/* [I, I] */
	vmovdqa64	%xmm12, IV_B2+(16*\l)(%rsp)
	.endr
	I2_LOAD_B	IV_B2
	I2_MUL_R					/* [J, V] (< 1.25*p) */
	I2_STORE	IV_B2

	/* Step 5 (S): [X3_t, Z3_t] = [R^2, (Z1 + H)^2] */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_ZY+(16*\l)(%rsp), %xmm10	/* [Z1, Y1] */
	vpaddq		IV_HH+(16*\l)(%rsp), %xmm10, %xmm10	/* [Z1+H, ...] */
	vmovdqa64	IV_IJ+(16*\l)(%rsp), %xmm11	/* [R, I] */
	vpunpcklqdq	%xmm10, %xmm11, %xmm\l		/* [R, Z1+H] */
	.endr
	I2_CARRY_R
	I2_SQR_R					/* [X3_t, Z3_t] (< 2p) */
	I2_STORE	IV_XZ

	/* Subtrahend S = [J + 2*V, Z1Z1 + HH] (< 3.75p, < 2.5p) */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_B2+(16*\l)(%rsp), %xmm10	/* [J, V] */
	vpunpckhqdq	%xmm10, %xmm10, %xmm11		/* [V, V] */
	vpaddq		%xmm11, %xmm11, %xmm11		/* [2*V, 2*V] */
	vpaddq		%xmm10, %xmm11, %xmm10		/* lane0 = J + 2*V */
	vmovdqa64	IV_DG+(16*\l)(%rsp), %xmm11	/* lane0 = Z1Z1 */
	vmovdqa64	IV_BA+(16*\l)(%rsp), %xmm12	/* lane1 = HH */
	vshufpd		$0x01, %xmm11, %xmm12, %xmm12	/* [HH, Z1Z1] */
	vpaddq		%xmm12, %xmm11, %xmm11		/* lane0 = Z1Z1 + HH */
	vpunpcklqdq	%xmm11, %xmm10, %xmm\l		/* [J+2*V, Z1Z1+HH] */
	.endr
	I2_CARRY_R
	/* [X3, Z3] = IV_XZ + 6*p - S -> SINGLE-SWEEP I2_RED_K256_FUSED */
	vmovdqa64	IV_XZ+0(%rsp), %xmm5
	vpaddq		.Lp256_6p0_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm0, %xmm5, %xmm0
	vmovdqa64	IV_XZ+16(%rsp), %xmm5
	vpaddq		.Lp256_6p1_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm1, %xmm5, %xmm1
	vmovdqa64	IV_XZ+32(%rsp), %xmm5
	vpsubq		%xmm2, %xmm5, %xmm2
	vmovdqa64	IV_XZ+48(%rsp), %xmm5
	vpaddq		.Lp256_6p3_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm3, %xmm5, %xmm3
	vmovdqa64	IV_XZ+64(%rsp), %xmm5
	vpaddq		.Lp256_6p4_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		%xmm4, %xmm5, %xmm4
	I2_RED_K256_FUSED
	I2_STORE	IV_XZ

	/* Update IV_XX = [X3, X3] */
	.irp l, 0, 1, 2, 3, 4
	vpunpcklqdq	%xmm\l, %xmm\l, %xmm5
	vmovdqa64	%xmm5, IV_XX+(16*\l)(%rsp)
	.endr

	/* Step 6 (M): A = [R, Y1], B = [V - X3 + 4p, J] (4p handles X3 up to 2.0001*p) */
	vmovdqa64	IV_B2+0(%rsp), %xmm5
	vpunpckhqdq	%xmm5, %xmm5, %xmm5		/* [V, V] */
	vpaddq		.Lp256_4p0_52(%rip){1to2}, %xmm5, %xmm5
	vpsubq		IV_XZ+0(%rsp), %xmm5, %xmm5
	vpsraq		$52, %xmm5, %xmm20
	vpandq		%xmm27, %xmm5, %xmm5
	vmovdqa64	IV_B2+16(%rsp), %xmm6
	vpunpckhqdq	%xmm6, %xmm6, %xmm6
	vpaddq		.Lp256_4p1_52(%rip){1to2}, %xmm6, %xmm6
	vpsubq		IV_XZ+16(%rsp), %xmm6, %xmm6
	vpaddq		%xmm20, %xmm6, %xmm6
	vpsraq		$52, %xmm6, %xmm20
	vpandq		%xmm27, %xmm6, %xmm6
	vmovdqa64	IV_B2+32(%rsp), %xmm7
	vpunpckhqdq	%xmm7, %xmm7, %xmm7
	vpsubq		IV_XZ+32(%rsp), %xmm7, %xmm7
	vpaddq		%xmm20, %xmm7, %xmm7
	vpsraq		$52, %xmm7, %xmm20
	vpandq		%xmm27, %xmm7, %xmm7
	vmovdqa64	IV_B2+48(%rsp), %xmm8
	vpunpckhqdq	%xmm8, %xmm8, %xmm8
	vpaddq		.Lp256_4p3_52(%rip){1to2}, %xmm8, %xmm8
	vpsubq		IV_XZ+48(%rsp), %xmm8, %xmm8
	vpaddq		%xmm20, %xmm8, %xmm8
	vpsraq		$52, %xmm8, %xmm20
	vpandq		%xmm27, %xmm8, %xmm8
	vmovdqa64	IV_B2+64(%rsp), %xmm9
	vpunpckhqdq	%xmm9, %xmm9, %xmm9
	vpaddq		.Lp256_4p4_52(%rip){1to2}, %xmm9, %xmm9
	vpsubq		IV_XZ+64(%rsp), %xmm9, %xmm9
	vpaddq		%xmm20, %xmm9, %xmm9

	vmovdqa64	IV_IJ+0(%rsp), %xmm10		/* [R, I] */
	vmovdqa64	IV_ZY+0(%rsp), %xmm11		/* [Z1, Y1] */
	vshufpd		$0x02, %xmm11, %xmm10, %xmm0	/* [R, Y1] */
	vmovdqa64	IV_B2+0(%rsp), %xmm12		/* [J, V] */
	vpunpcklqdq	%xmm12, %xmm5, %xmm5		/* [V-X3+2p, J] */

	vmovdqa64	IV_IJ+16(%rsp), %xmm10
	vmovdqa64	IV_ZY+16(%rsp), %xmm11
	vshufpd		$0x02, %xmm11, %xmm10, %xmm1
	vmovdqa64	IV_B2+16(%rsp), %xmm12
	vpunpcklqdq	%xmm12, %xmm6, %xmm6

	vmovdqa64	IV_IJ+32(%rsp), %xmm10
	vmovdqa64	IV_ZY+32(%rsp), %xmm11
	vshufpd		$0x02, %xmm11, %xmm10, %xmm2
	vmovdqa64	IV_B2+32(%rsp), %xmm12
	vpunpcklqdq	%xmm12, %xmm7, %xmm7

	vmovdqa64	IV_IJ+48(%rsp), %xmm10
	vmovdqa64	IV_ZY+48(%rsp), %xmm11
	vshufpd		$0x02, %xmm11, %xmm10, %xmm3
	vmovdqa64	IV_B2+48(%rsp), %xmm12
	vpunpcklqdq	%xmm12, %xmm8, %xmm8

	vmovdqa64	IV_IJ+64(%rsp), %xmm10
	vmovdqa64	IV_ZY+64(%rsp), %xmm11
	vshufpd		$0x02, %xmm11, %xmm10, %xmm4
	vmovdqa64	IV_B2+64(%rsp), %xmm12
	vpunpcklqdq	%xmm12, %xmm9, %xmm9

	I2_MUL_R					/* [Y3_t, S1J] (< 2p, < 1.25p) */

	/* Y3 = Y3_t + 6*p - 2*S1J -> SINGLE-SWEEP I2_RED_K256_FUSED */
	vpunpckhqdq	%xmm0, %xmm0, %xmm5
	vpaddq		%xmm5, %xmm5, %xmm5
	vpaddq		.Lp256_6p0_52(%rip){1to2}, %xmm0, %xmm0
	vpsubq		%xmm5, %xmm0, %xmm0
	vpunpckhqdq	%xmm1, %xmm1, %xmm5
	vpaddq		%xmm5, %xmm5, %xmm5
	vpaddq		.Lp256_6p1_52(%rip){1to2}, %xmm1, %xmm1
	vpsubq		%xmm5, %xmm1, %xmm1
	vpunpckhqdq	%xmm2, %xmm2, %xmm5
	vpaddq		%xmm5, %xmm5, %xmm5
	vpsubq		%xmm5, %xmm2, %xmm2
	vpunpckhqdq	%xmm3, %xmm3, %xmm5
	vpaddq		%xmm5, %xmm5, %xmm5
	vpaddq		.Lp256_6p3_52(%rip){1to2}, %xmm3, %xmm3
	vpsubq		%xmm5, %xmm3, %xmm3
	vpunpckhqdq	%xmm4, %xmm4, %xmm5
	vpaddq		%xmm5, %xmm5, %xmm5
	vpaddq		.Lp256_6p4_52(%rip){1to2}, %xmm4, %xmm4
	vpsubq		%xmm5, %xmm4, %xmm4
	I2_RED_K256_FUSED

	/* Update IV_ZY = [Z3 (IV_XZ lane 1), Y3 (xmm lane 0)] */
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	IV_XZ+(16*\l)(%rsp), %xmm5
	vshufpd		$0x01, %xmm\l, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+(16*\l)(%rsp)
	.endr
	jmp		.Liv_next

.Liv_madd_hzero:
	I2_LOAD		IV_ZY
	I2_RED_K256
	I2_NORM_P
	vporq		%xmm1, %xmm0, %xmm5
	vporq		%xmm2, %xmm5, %xmm5
	vporq		%xmm3, %xmm5, %xmm5
	vporq		%xmm4, %xmm5, %xmm5
	vmovq		%xmm5, %rax
	testq		%rax, %rax
	jnz		.Liv_hzero_go
	/* acc == infinity: should never reach here, set to qa */
	I2_LOAD		IV_QA
	.irp l, 0, 1, 2, 3, 4
	vpunpcklqdq	%xmm\l, %xmm\l, %xmm5
	vmovdqa64	%xmm5, IV_XX+(16*\l)(%rsp)
	.endr
	vpbroadcastq	.Lp256_one0_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm0, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+0(%rsp)
	vpbroadcastq	.Lp256_one1_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm1, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+16(%rsp)
	vpbroadcastq	.Lp256_one2_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm2, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+32(%rsp)
	vpbroadcastq	.Lp256_one3_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm3, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+48(%rsp)
	vpbroadcastq	.Lp256_one4_52(%rip), %xmm5
	vpblendd	$0x0c, %xmm4, %xmm5, %xmm5
	vmovdqa64	%xmm5, IV_ZY+64(%rsp)
	jmp		.Liv_next
.Liv_hzero_go:
	/* H == 0: check S2 == Y1 (double vs infinity) */
	I2_LOAD		IV_QA
	vmovdqa64	IV_BA+0(%rsp), %xmm5
	vmovdqa64	IV_BA+16(%rsp), %xmm6
	vmovdqa64	IV_BA+32(%rsp), %xmm7
	vmovdqa64	IV_BA+48(%rsp), %xmm8
	vmovdqa64	IV_BA+64(%rsp), %xmm9
	.irp l, 0, 1, 2, 3, 4
	vpunpckhqdq	%xmm\l, %xmm\l, %xmm\l
	.endr
	vpunpckhqdq	%xmm5, %xmm5, %xmm5
	vpunpckhqdq	%xmm6, %xmm6, %xmm6
	vpunpckhqdq	%xmm7, %xmm7, %xmm7
	vpunpckhqdq	%xmm8, %xmm8, %xmm8
	vpunpckhqdq	%xmm9, %xmm9, %xmm9
	I2_MUL_R
	I2_NORM_P
	I2_STORE	IV_B2
	I2_LOAD		IV_ZY
	.irp l, 0, 1, 2, 3, 4
	vpunpckhqdq	%xmm\l, %xmm\l, %xmm\l
	.endr
	I2_RED_K256
	I2_NORM_P
	vmovdqa64	IV_B2+0(%rsp), %xmm5
	vpxorq		%xmm0, %xmm5, %xmm5
	vmovdqa64	IV_B2+16(%rsp), %xmm6
	vpxorq		%xmm1, %xmm6, %xmm6
	vporq		%xmm6, %xmm5, %xmm5
	vmovdqa64	IV_B2+32(%rsp), %xmm6
	vpxorq		%xmm2, %xmm6, %xmm6
	vporq		%xmm6, %xmm5, %xmm5
	vmovdqa64	IV_B2+48(%rsp), %xmm6
	vpxorq		%xmm3, %xmm6, %xmm6
	vporq		%xmm6, %xmm5, %xmm5
	vmovdqa64	IV_B2+64(%rsp), %xmm6
	vpxorq		%xmm4, %xmm6, %xmm6
	vporq		%xmm6, %xmm5, %xmm5
	vmovq		%xmm5, %rax
	testq		%rax, %rax
	jnz		.Liv_madd_inf
	I2_DBL_JAC_M
	jmp		.Liv_next
.Liv_madd_inf:
	.irp l, 0, 1, 2, 3, 4
	vmovdqa64	%xmm31, IV_XX+(16*\l)(%rsp)
	.endr
	vpbroadcastq	.Lp256_one0_52(%rip), %xmm5
	vpunpcklqdq	%xmm5, %xmm31, %xmm5
	vmovdqa64	%xmm5, IV_ZY+0(%rsp)
	vpbroadcastq	.Lp256_one1_52(%rip), %xmm5
	vpunpcklqdq	%xmm5, %xmm31, %xmm5
	vmovdqa64	%xmm5, IV_ZY+16(%rsp)
	vpbroadcastq	.Lp256_one2_52(%rip), %xmm5
	vpunpcklqdq	%xmm5, %xmm31, %xmm5
	vmovdqa64	%xmm5, IV_ZY+32(%rsp)
	vpbroadcastq	.Lp256_one3_52(%rip), %xmm5
	vpunpcklqdq	%xmm5, %xmm31, %xmm5
	vmovdqa64	%xmm5, IV_ZY+48(%rsp)
	vpbroadcastq	.Lp256_one4_52(%rip), %xmm5
	vpunpcklqdq	%xmm5, %xmm31, %xmm5
	vmovdqa64	%xmm5, IV_ZY+64(%rsp)

.Liv_next:
	decq		IV_I(%rsp)
	jns		.Liv_loop

.Liv_done:
	/* Convert (X, Y, Z) back from R=2^260 -> R=2^256 and normalize mod p */
	I2_LOAD		IV_ZY
	vpbroadcastq	.Lp256_r256_to_r52_0(%rip), %xmm5
	vpbroadcastq	.Lp256_r256_to_r52_1(%rip), %xmm6
	vpbroadcastq	.Lp256_r256_to_r52_2(%rip), %xmm7
	vpbroadcastq	.Lp256_r256_to_r52_3(%rip), %xmm8
	vpbroadcastq	.Lp256_r256_to_r52_4(%rip), %xmm9
	I2_MUL_R
	I2_NORM_P
	I2_STORE	IV_ZY

	I2_LOAD		IV_XX
	vpbroadcastq	.Lp256_r256_to_r52_0(%rip), %xmm5
	vpbroadcastq	.Lp256_r256_to_r52_1(%rip), %xmm6
	vpbroadcastq	.Lp256_r256_to_r52_2(%rip), %xmm7
	vpbroadcastq	.Lp256_r256_to_r52_3(%rip), %xmm8
	vpbroadcastq	.Lp256_r256_to_r52_4(%rip), %xmm9
	I2_MUL_R
	I2_NORM_P
	I2_STORE	IV_XX

	movq		IV_OUT(%rsp), %rdi
	.irp coord, 0, 1, 2
	.if \coord == 0
	movq	IV_XX+0(%rsp), %r8
	movq	IV_XX+16(%rsp), %r9
	movq	IV_XX+32(%rsp), %r10
	movq	IV_XX+48(%rsp), %r11
	movq	IV_XX+64(%rsp), %rax
	.elseif \coord == 1
	movq	IV_ZY+8(%rsp), %r8
	movq	IV_ZY+24(%rsp), %r9
	movq	IV_ZY+40(%rsp), %r10
	movq	IV_ZY+56(%rsp), %r11
	movq	IV_ZY+72(%rsp), %rax
	.else
	movq	IV_ZY+0(%rsp), %r8
	movq	IV_ZY+16(%rsp), %r9
	movq	IV_ZY+32(%rsp), %r10
	movq	IV_ZY+48(%rsp), %r11
	movq	IV_ZY+64(%rsp), %rax
	.endif
	movq	%r9, %rcx
	shlq	$52, %rcx
	orq	%rcx, %r8
	movq	%r8, (32*\coord+0)(%rdi)
	shrq	$12, %r9
	movq	%r10, %rcx
	shlq	$40, %rcx
	orq	%rcx, %r9
	movq	%r9, (32*\coord+8)(%rdi)
	shrq	$24, %r10
	movq	%r11, %rcx
	shlq	$28, %rcx
	orq	%rcx, %r10
	movq	%r10, (32*\coord+16)(%rdi)
	shrq	$36, %r11
	shlq	$16, %rax
	orq	%rax, %r11
	movq	%r11, (32*\coord+24)(%rdi)
	.endr

	vzeroupper
	movq	IV_ORIGSP(%rsp), %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret

.Liv_fallback_jac:
	movq	IV_OUT(%rsp), %rdi
	movq	IV_W2(%rsp), %rsi
	movq	IV_I(%rsp), %rdx
	movq	IV_QAFF(%rsp), %rcx
	movq	IV_ORIGSP(%rsp), %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	jmp	hw_p256_mul_var_bmi2_adx
	.size hw_p256_mul_var_ifma2, .-hw_p256_mul_var_ifma2

	.section .rodata
	.p2align 3
.Lp256_mask8:
	.quad	0x00000000000000ff
.Lp256_mask48:
	.quad	0x0000ffffffffffff
.Lp256_4p0_52:
	.quad	0x000ffffffffffffc
.Lp256_4p1_52:
	.quad	0x00003fffffffffff
.Lp256_4p3_52:
	.quad	0x0000004000000000
.Lp256_4p4_52:
	.quad	0x0003fffffffc0000
.Lp256_6p0_52:
	.quad	0x000ffffffffffffa
.Lp256_6p1_52:
	.quad	0x00005fffffffffff
.Lp256_6p3_52:
	.quad	0x0000006000000000
.Lp256_6p4_52:
	.quad	0x0005fffffffa0000
.Lp256_12p0_52:
	.quad	0x000ffffffffffff4
.Lp256_12p1_52:
	.quad	0x0000bfffffffffff
.Lp256_12p3_52:
	.quad	0x000000c000000000
.Lp256_12p4_52:
	.quad	0x000bfffffff40000
.Lp256_c256_to_260_0:
	.quad	0x0000000000000100
.Lp256_c256_to_260_1:
	.quad	0x0000000000000000
.Lp256_c256_to_260_2:
	.quad	0x000fffffffffffff
.Lp256_c256_to_260_3:
	.quad	0x000fefffffffffff
.Lp256_c256_to_260_4:
	.quad	0x0000000000ffffff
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
.Lp256_half_n:
	.quad	0x79dce5617e3192a8
	.quad	0xde737d56d38bcf42
	.quad	0x7fffffffffffffff
	.quad	0x7fffffff80000000
.Lp256_mask52:
	.quad	0x000fffffffffffff
.Lp256_p0_52:
	.quad	0x000fffffffffffff
.Lp256_p1_52:
	.quad	0x00000fffffffffff
.Lp256_p3_52:
	.quad	0x0000001000000000
.Lp256_p4_52:
	.quad	0x0000ffffffff0000
.Lp256_2p0_52:
	.quad	0x000ffffffffffffe
.Lp256_2p1_52:
	.quad	0x00001fffffffffff
.Lp256_2p3_52:
	.quad	0x0000002000000000
.Lp256_2p4_52:
	.quad	0x0001fffffffe0000
.Lp256_one0_52:
	.quad	0x0000000000000010
.Lp256_one1_52:
	.quad	0x000f000000000000
.Lp256_one2_52:
	.quad	0x000fffffffffffff
.Lp256_one3_52:
	.quad	0x000ffeffffffffff
.Lp256_one4_52:
	.quad	0x00000000000fffff
.Lp256_3b0_52:
	.quad	0x000df6229c4bddfd
.Lp256_3b1_52:
	.quad	0x000ca8843090d89c
.Lp256_3b2_52:
	.quad	0x000212ed6acf005c
.Lp256_3b3_52:
	.quad	0x00083415a220abf7
.Lp256_3b4_52:
	.quad	0x0000c30061dd4874
.Lp256_r256_to_r52_0:
	.quad	0x0000000000000001
.Lp256_r256_to_r52_1:
	.quad	0x000ff00000000000
.Lp256_r256_to_r52_2:
	.quad	0x000fffffffffffff
.Lp256_r256_to_r52_3:
	.quad	0x000fffefffffffff
.Lp256_r256_to_r52_4:
	.quad	0x000000000000ffff

	.section .note.GNU-stack,"",@progbits
#endif
