/*
 * src/common/asm/http_scan_x64.S - AVX2 "\r\n\r\n" HTTP header-end scanner (SysV x86-64).
 *
 * Exports:
 *   size_t hw_http_head_end_avx2_asm(const uint8_t *data, size_t len, size_t start);
 *
 * Scans data[start..len) for the final '\n' of a "\r\n\r\n" sequence (start >= 3).
 * Returns the byte offset immediately after "\r\n\r\n", or 0 if not found.
 * Uses a 128-byte independent 4-way AVX2 unroll with zero loop-carried dependency for bulk
 * headers, falling back to 64B/32B AVX2 steps and a scalar tail for short inputs.
 * Only caller-saved registers are used; no stack frame is allocated.
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text
	.p2align 4
	.global hw_http_head_end_avx2_asm
	.type hw_http_head_end_avx2_asm, @function
hw_http_head_end_avx2_asm:
	/* %rdi = data, %rsi = len, %rdx = start */
	cmpq	$3, %rdx
	jae	.Lhs_start_ok
	movl	$3, %edx
.Lhs_start_ok:
	cmpq	%rsi, %rdx
	jae	.Lhs_not_found_plain

	movq	%rsi, %r8
	subq	%rdx, %r8		/* %r8 = rem = len - start */
	cmpq	$32, %r8
	jb	.Lhs_scalar_loop

	movl	$0x0a, %eax
	vmovd	%eax, %xmm5
	vpbroadcastb %xmm5, %ymm5	/* %ymm5 = '\n' repeated 32x */

	leaq	(%rdi, %rdx), %r9	/* %r9 = cur = data + start */
	leaq	-32(%rdi, %rsi), %r10	/* %r10 = last32 = data + len - 32 */

	cmpq	$128, %r8
	jb	.Lhs_check64

	leaq	-128(%rdi, %rsi), %r11	/* %r11 = last128 = data + len - 128 */
	.p2align 4
.Lhs_loop128:
	vmovdqu	(%r9), %ymm0
	vmovdqu	-2(%r9), %ymm1
	vpcmpeqb %ymm5, %ymm0, %ymm0
	vpcmpeqb %ymm5, %ymm1, %ymm1
	vpand	%ymm1, %ymm0, %ymm0

	vmovdqu	32(%r9), %ymm2
	vmovdqu	30(%r9), %ymm3
	vpcmpeqb %ymm5, %ymm2, %ymm2
	vpcmpeqb %ymm5, %ymm3, %ymm3
	vpand	%ymm3, %ymm2, %ymm2

	vmovdqu	64(%r9), %ymm6
	vmovdqu	62(%r9), %ymm7
	vpcmpeqb %ymm5, %ymm6, %ymm6
	vpcmpeqb %ymm5, %ymm7, %ymm7
	vpand	%ymm7, %ymm6, %ymm6

	vmovdqu	96(%r9), %ymm8
	vmovdqu	94(%r9), %ymm9
	vpcmpeqb %ymm5, %ymm8, %ymm8
	vpcmpeqb %ymm5, %ymm9, %ymm9
	vpand	%ymm9, %ymm8, %ymm8

	vpor	%ymm2, %ymm0, %ymm4
	vpor	%ymm8, %ymm6, %ymm10
	vpor	%ymm10, %ymm4, %ymm4
	vpmovmskb %ymm4, %eax
	testl	%eax, %eax
	jnz	.Lhs_hit128

	addq	$128, %r9
	cmpq	%r11, %r9
	jbe	.Lhs_loop128

.Lhs_check64:
	leaq	-64(%rdi, %rsi), %r11	/* %r11 = last64 = data + len - 64 */
	cmpq	%r11, %r9
	ja	.Lhs_check32
	.p2align 4
.Lhs_loop64:
	vmovdqu	(%r9), %ymm0
	vmovdqu	-2(%r9), %ymm1
	vpcmpeqb %ymm5, %ymm0, %ymm0
	vpcmpeqb %ymm5, %ymm1, %ymm1
	vpand	%ymm1, %ymm0, %ymm0

	vmovdqu	32(%r9), %ymm2
	vmovdqu	30(%r9), %ymm3
	vpcmpeqb %ymm5, %ymm2, %ymm2
	vpcmpeqb %ymm5, %ymm3, %ymm3
	vpand	%ymm3, %ymm2, %ymm2

	vpor	%ymm2, %ymm0, %ymm4
	vpmovmskb %ymm4, %eax
	testl	%eax, %eax
	jnz	.Lhs_hit64

	addq	$64, %r9
	cmpq	%r11, %r9
	jbe	.Lhs_loop64

.Lhs_check32:
	cmpq	%r10, %r9
	ja	.Lhs_tail_overlap
	vmovdqu	(%r9), %ymm0
	vmovdqu	-2(%r9), %ymm1
	vpcmpeqb %ymm5, %ymm0, %ymm0
	vpcmpeqb %ymm5, %ymm1, %ymm1
	vpand	%ymm1, %ymm0, %ymm0
	vpmovmskb %ymm0, %eax
	testl	%eax, %eax
	jnz	.Lhs_hit32

	addq	$32, %r9
	cmpq	%r10, %r9
	jbe	.Lhs_check32

.Lhs_tail_overlap:
	/* Skip redundant overlap if cur already hit end exactly. */
	leaq	(%rdi, %rsi), %rax
	cmpq	%rax, %r9
	je	.Lhs_not_found_avx
	/* Overlap final 32 bytes [len-32, len); safe because len - start >= 32 and start >= 3. */
	movq	%r10, %r9
	vmovdqu	(%r9), %ymm0
	vmovdqu	-2(%r9), %ymm1
	vpcmpeqb %ymm5, %ymm0, %ymm0
	vpcmpeqb %ymm5, %ymm1, %ymm1
	vpand	%ymm1, %ymm0, %ymm0
	vpmovmskb %ymm0, %eax
	testl	%eax, %eax
	jnz	.Lhs_hit32_last

.Lhs_not_found_avx:
	vzeroupper
.Lhs_not_found_plain:
	xorl	%eax, %eax
	ret

.Lhs_hit128:
	vpmovmskb %ymm0, %eax
	testl	%eax, %eax
	jz	.Lhs_hit128_1
	movq	%r9, %rcx
.Lhs_v0:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_v0n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_v0n:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_v0
.Lhs_hit128_1:
	vpmovmskb %ymm2, %eax
	testl	%eax, %eax
	jz	.Lhs_hit128_2
	leaq	32(%r9), %rcx
.Lhs_v1:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_v1n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_v1n:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_v1
.Lhs_hit128_2:
	vpmovmskb %ymm6, %eax
	testl	%eax, %eax
	jz	.Lhs_hit128_3
	leaq	64(%r9), %rcx
.Lhs_v2:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_v2n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_v2n:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_v2
.Lhs_hit128_3:
	vpmovmskb %ymm8, %eax
	testl	%eax, %eax
	jz	.Lhs_resume128
	leaq	96(%r9), %rcx
.Lhs_v3:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_v3n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_v3n:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_v3
.Lhs_resume128:
	addq	$128, %r9
	cmpq	%r11, %r9
	jbe	.Lhs_loop128
	jmp	.Lhs_check64

.Lhs_hit64:
	vpmovmskb %ymm0, %eax
	testl	%eax, %eax
	jz	.Lhs_hit64_hi
	movq	%r9, %rcx
.Lhs_verify_lo:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_next_lo
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_next_lo:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_verify_lo

.Lhs_hit64_hi:
	vpmovmskb %ymm2, %eax
	testl	%eax, %eax
	jz	.Lhs_resume64
	leaq	32(%r9), %rcx
.Lhs_verify_hi:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_next_hi
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_next_hi:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_verify_hi

.Lhs_resume64:
	addq	$64, %r9
	cmpq	%r11, %r9
	jbe	.Lhs_loop64
	jmp	.Lhs_check32

.Lhs_hit32:
	movq	%r9, %rcx
.Lhs_verify32:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_next32
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_next32:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_verify32
	addq	$32, %r9
	cmpq	%r10, %r9
	jbe	.Lhs_check32
	jmp	.Lhs_tail_overlap

.Lhs_hit32_last:
	movq	%r9, %rcx
.Lhs_verify_last:
	bsfl	%eax, %r8d
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs_next_last
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs_found_rcx
.Lhs_next_last:
	leal	-1(%eax), %edx
	andl	%edx, %eax
	jnz	.Lhs_verify_last
	vzeroupper
	xorl	%eax, %eax
	ret

.Lhs_found_rcx:
	leaq	1(%rcx, %r8), %rax
	subq	%rdi, %rax
	vzeroupper
	ret

	.p2align 4
.Lhs_scalar_loop:
	cmpb	$0x0a, (%rdi, %rdx)
	jne	.Lhs_scalar_next
	cmpb	$0x0d, -1(%rdi, %rdx)
	jne	.Lhs_scalar_next
	cmpb	$0x0a, -2(%rdi, %rdx)
	jne	.Lhs_scalar_next
	cmpb	$0x0d, -3(%rdi, %rdx)
	je	.Lhs_scalar_found
.Lhs_scalar_next:
	incq	%rdx
	cmpq	%rsi, %rdx
	jb	.Lhs_scalar_loop
	xorl	%eax, %eax
	ret
.Lhs_scalar_found:
	leaq	1(%rdx), %rax
	ret
	.size hw_http_head_end_avx2_asm, .-hw_http_head_end_avx2_asm

.section .note.GNU-stack,"",@progbits

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */
