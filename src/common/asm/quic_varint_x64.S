/*
 * src/common/asm/quic_varint_x64.S - lzcnt/bswap QUIC varint codec (SysV x86-64).
 *
 * Exports:
 *   size_t hw_qw_varint_len_asm(uint64_t v);
 *   size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v);
 *   size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v);
 *
 * Requires LZCNT (CPUID 0x80000001 ECX bit 5); callers dispatch to C11 fallback otherwise.
 * Only caller-saved registers are clobbered; no stack frame is used.
 */
#if defined(__x86_64__) && defined(__linux__) && !defined(HW_NO_ASM)

	.text

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_len_asm(uint64_t v)
 *   %rdi = v -> returns 1, 2, 4, or 8.
 *
 * q = (65 - lzcnt(v | 1)) >> 3 is in 0..8:
 *   q=0 (v < 2^6) -> 1, q=1 (v < 2^14) -> 2, q=2..3 (v < 2^30) -> 4, q=4..8 -> 8.
 * Nibble lookup in 0x888884421 gives the byte width with zero branches and zero memory loads.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_qw_varint_len_asm
	.type hw_qw_varint_len_asm, @function
hw_qw_varint_len_asm:
	orq	$1, %rdi
	lzcntq	%rdi, %rax
	movl	$65, %ecx
	subl	%eax, %ecx
	shrl	$3, %ecx
	shll	$2, %ecx
	movabsq	$0x888884421, %rax
	shrq	%cl, %rax
	andl	$0xf, %eax
	ret
	.size hw_qw_varint_len_asm, .-hw_qw_varint_len_asm

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v)
 *   %rdi = p, %rsi = cap, %rdx = v -> returns bytes written (1,2,4,8) or 0.
 *
 * Single lzcntq derives the range check (v > 2^62 - 1 <=> lz < 2) and width:
 *   lz >= 58 -> 1 B, lz >= 50 -> 2 B, lz >= 34 -> 4 B, lz >= 2 -> 8 B.
 * Never writes past p + len.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_qw_varint_put_asm
	.type hw_qw_varint_put_asm, @function
hw_qw_varint_put_asm:
	lzcntq	%rdx, %rcx
	cmpl	$58, %ecx
	jae	.Lput_1
	cmpl	$50, %ecx
	jae	.Lput_2
	cmpl	$34, %ecx
	jae	.Lput_4
	cmpl	$2, %ecx
	jb	.Lput_zero
	cmpq	$8, %rsi
	jb	.Lput_zero
	movabsq	$0xc000000000000000, %rax
	orq	%rdx, %rax
	bswapq	%rax
	movq	%rax, (%rdi)
	movl	$8, %eax
	ret
.Lput_1:
	testq	%rsi, %rsi
	jz	.Lput_zero
	movb	%dl, (%rdi)
	movl	$1, %eax
	ret
.Lput_2:
	cmpq	$2, %rsi
	jb	.Lput_zero
	orl	$0x4000, %edx
	bswapl	%edx
	shrl	$16, %edx
	movw	%dx, (%rdi)
	movl	$2, %eax
	ret
.Lput_4:
	cmpq	$4, %rsi
	jb	.Lput_zero
	orl	$0x80000000, %edx
	bswapl	%edx
	movl	%edx, (%rdi)
	movl	$4, %eax
	ret
.Lput_zero:
	xorl	%eax, %eax
	ret
	.size hw_qw_varint_put_asm, .-hw_qw_varint_put_asm

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v)
 *   %rdi = p, %rsi = len, %rdx = v -> returns bytes read (1,2,4,8) or 0.
 *
 * Hot path (len >= 8) is branchless: loads 8 bytes and bswaps in parallel with tag decode,
 * using packed shift table 0x00203038 (shifts 56, 48, 32, 0 for tags 0..3).
 * Short path (len < 8) loads exact 1, 2, or 4 bytes with zero overread.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_qw_varint_get_asm
	.type hw_qw_varint_get_asm, @function
hw_qw_varint_get_asm:
	cmpq	$8, %rsi
	jb	.Lget_short

	movq	(%rdi), %rax
	movzbl	(%rdi), %ecx
	bswapq	%rax
	shrl	$6, %ecx
	movabsq	$0x3fffffffffffffff, %r9
	movl	$1, %r8d
	andq	%r9, %rax
	shll	%cl, %r8d
	shll	$3, %ecx
	movl	$0x00203038, %r9d
	shrl	%cl, %r9d
	movl	%r9d, %ecx
	shrq	%cl, %rax
	movq	%rax, (%rdx)
	movq	%r8, %rax
	ret

.Lget_short:
	testq	%rsi, %rsi
	jz	.Lget_zero
	movzbl	(%rdi), %eax
	shrl	$6, %eax
	movl	$1, %r8d
	movl	%eax, %ecx
	shll	%cl, %r8d
	cmpq	%r8, %rsi
	jb	.Lget_zero
	cmpl	$2, %r8d
	je	.Lget_e2
	ja	.Lget_e4
	movzbl	(%rdi), %eax
	movq	%rax, (%rdx)
	movq	%r8, %rax
	ret
.Lget_e2:
	movzwl	(%rdi), %eax
	bswapl	%eax
	shrl	$16, %eax
	andl	$0x3fff, %eax
	movq	%rax, (%rdx)
	movq	%r8, %rax
	ret
.Lget_e4:
	movl	(%rdi), %eax
	bswapl	%eax
	andl	$0x3fffffff, %eax
	movq	%rax, (%rdx)
	movq	%r8, %rax
	ret
.Lget_zero:
	xorl	%eax, %eax
	ret
	.size hw_qw_varint_get_asm, .-hw_qw_varint_get_asm

#endif /* __x86_64__ && __linux__ && !HW_NO_ASM */

.section .note.GNU-stack,"",@progbits
