/*
 * src/common/asm/http_scan_x64.S - AVX-512BW and AVX2 HTTP header scanners (SysV x86-64).
 *
 * Exports:
 *   size_t hw_http_head_end_avx512bw_asm(const uint8_t *data, size_t len, size_t start);
 *   size_t hw_http_find_crlf_clean_avx512bw_asm(const uint8_t *p, size_t n);
 *   int    hw_http_check_rline_avx512bw_asm(const uint8_t *p, size_t n);
 *   int    hw_http_check_token_avx512bw_asm(const uint8_t *p, size_t n);
 *   size_t hw_http_head_end_avx2_asm(const uint8_t *data, size_t len, size_t start);
 *
 * hw_http_head_end_* scans data[start..len) for the final '\n' of a "\r\n\r\n" sequence
 * (start >= 3) and returns the offset immediately after "\r\n\r\n", or 0 if not found.
 * Only caller-saved registers are used; no stack frame is allocated.
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* --------------------------------------------------------------------------
 * size_t hw_http_head_end_avx512bw_asm(const uint8_t *data, size_t len, size_t start)
 *   %rdi = data, %rsi = len, %rdx = start
 * 64B/lane AVX-512BW scanner: single-load per 64B (zero -2 unaligned loads!).
 * 4x unrolled (256B/iter) emits 64-bit '\n' masks into k1..k4 and computes
 *   hit = m & ((m << 2) | (prev >> 62))
 * using 1-uop shlq/shrq/orq in GPRs (faster than shldq and kshift on Zen 4).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.global hw_http_head_end_avx512bw_asm
	.type hw_http_head_end_avx512bw_asm, @function
hw_http_head_end_avx512bw_asm:
	cmpq	$3, %rdx
	jae	.Lhs5_start_ok
	movl	$3, %edx
.Lhs5_start_ok:
	cmpq	%rsi, %rdx
	jae	.Lhs5_not_found_plain

	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm5	/* %zmm5 = '\n' x 64 */

	leaq	(%rdi, %rdx), %r9	/* %r9 = cur = data + start */
	movq	%rsi, %r8
	subq	%rdx, %r8		/* %r8 = rem = len - start */

	/* Seed %r10 bits 62..63 with (data[start-2] == '\n', data[start-1] == '\n'). */
	xorl	%r10d, %r10d
	cmpb	$0x0a, -2(%r9)
	sete	%r10b
	shlq	$62, %r10
	xorl	%eax, %eax
	cmpb	$0x0a, -1(%r9)
	sete	%al
	shlq	$63, %rax
	orq	%rax, %r10

	cmpq	$256, %r8
	jb	.Lhs5_check64

	leaq	-256(%rdi, %rsi), %r11	/* %r11 = last256 = data + len - 256 */
	.p2align 5
.Lhs5_loop256:
	/* Single load per 64B (zero -2 cross-line splits) + hoisted parallel kmovq. */
	vpcmpeqb (%r9), %zmm5, %k1
	vpcmpeqb 64(%r9), %zmm5, %k2
	vpcmpeqb 128(%r9), %zmm5, %k3
	vpcmpeqb 192(%r9), %zmm5, %k4

	kmovq	%k1, %rax		/* m0 */
	kmovq	%k2, %rdx		/* m1 */
	kmovq	%k3, %r8		/* m2 */
	movq	%rax, %rcx
	shlq	$2, %rcx
	shrq	$62, %r10
	orq	%r10, %rcx
	andq	%rax, %rcx		/* hit0 */

	shrq	$62, %rax
	movq	%rdx, %r10
	shlq	$2, %r10
	orq	%rax, %r10
	andq	%rdx, %r10		/* hit1 */
	orq	%r10, %rcx

	shrq	$62, %rdx
	kmovq	%k4, %rax		/* m3 */
	movq	%r8, %r10
	shlq	$2, %r10
	orq	%rdx, %r10
	andq	%r8, %r10		/* hit2 */
	orq	%r10, %rcx

	shrq	$62, %r8
	movq	%rax, %r10
	shlq	$2, %r10
	orq	%r8, %r10
	andq	%rax, %r10		/* hit3 */
	orq	%r10, %rcx
	movq	%rax, %r10		/* next iter's prev = m3 */

	testq	%rcx, %rcx
	jnz	.Lhs5_hit256

	addq	$256, %r9
	cmpq	%r11, %r9
	jbe	.Lhs5_loop256

.Lhs5_check64:
	leaq	-64(%rdi, %rsi), %r11	/* %r11 = last64 = data + len - 64 */
	cmpq	%r11, %r9
	ja	.Lhs5_tail
	.p2align 5
.Lhs5_loop64:
	vpcmpeqb (%r9), %zmm5, %k1
	kmovq	%k1, %rax
	movq	%rax, %rcx
	shlq	$2, %rcx
	shrq	$62, %r10
	orq	%r10, %rcx
	movq	%rax, %r10
	andq	%rax, %rcx
	testq	%rcx, %rcx
	jnz	.Lhs5_hit64

	addq	$64, %r9
	cmpq	%r11, %r9
	jbe	.Lhs5_loop64

.Lhs5_tail:
	leaq	(%rdi, %rsi), %rax
	subq	%r9, %rax		/* %rax = rem (0..63) */
	testq	%rax, %rax
	jz	.Lhs5_not_found_zmm
	movl	$64, %ecx
	subl	%eax, %ecx
	movq	$-1, %rax
	shrq	%cl, %rax
	kmovq	%rax, %k7
	vpcmpeqb (%r9), %zmm5, %k1{%k7}
	kmovq	%k1, %rax
	movq	%rax, %rcx
	shldq	$2, %r10, %rcx
	andq	%rax, %rcx
	testq	%rcx, %rcx
	jz	.Lhs5_not_found_zmm
	movq	%rcx, %rax
	movq	%r9, %rcx
.Lhs5_verify_tail:
	bsfq	%rax, %r8
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs5_verify_tail_n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs5_found_rcx
.Lhs5_verify_tail_n:
	leaq	-1(%rax), %rdx
	andq	%rdx, %rax
	jnz	.Lhs5_verify_tail

.Lhs5_not_found_zmm:
	vzeroupper
.Lhs5_not_found_plain:
	xorl	%eax, %eax
	ret

.Lhs5_hit256:
	/* Reconstruct prev (bits 62..63 from -2(%r9), -1(%r9)) on cold hit path. */
	xorl	%edx, %edx
	cmpb	$0x0a, -2(%r9)
	sete	%dl
	shlq	$62, %rdx
	xorl	%eax, %eax
	cmpb	$0x0a, -1(%r9)
	sete	%al
	shlq	$63, %rax
	orq	%rax, %rdx

	kmovq	%k1, %r8
	movq	%r8, %rax
	shldq	$2, %rdx, %rax
	andq	%r8, %rax
	testq	%rax, %rax
	jz	.Lhs5_hit256_1
	movq	%r9, %rcx
.Lhs5_v0:
	bsfq	%rax, %rdx
	cmpb	$0x0d, -3(%rcx, %rdx)
	jne	.Lhs5_v0n
	cmpb	$0x0d, -1(%rcx, %rdx)
	je	.Lhs5_found_rcx_rdx
.Lhs5_v0n:
	leaq	-1(%rax), %rdx
	andq	%rdx, %rax
	jnz	.Lhs5_v0
.Lhs5_hit256_1:
	kmovq	%k2, %rdx
	movq	%rdx, %rax
	shldq	$2, %r8, %rax
	andq	%rdx, %rax
	testq	%rax, %rax
	jz	.Lhs5_hit256_2
	leaq	64(%r9), %rcx
.Lhs5_v1:
	bsfq	%rax, %r8
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs5_v1n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs5_found_rcx
.Lhs5_v1n:
	leaq	-1(%rax), %r8
	andq	%r8, %rax
	jnz	.Lhs5_v1
.Lhs5_hit256_2:
	kmovq	%k3, %r8
	movq	%r8, %rax
	shldq	$2, %rdx, %rax
	andq	%r8, %rax
	testq	%rax, %rax
	jz	.Lhs5_hit256_3
	leaq	128(%r9), %rcx
.Lhs5_v2:
	bsfq	%rax, %rdx
	cmpb	$0x0d, -3(%rcx, %rdx)
	jne	.Lhs5_v2n
	cmpb	$0x0d, -1(%rcx, %rdx)
	je	.Lhs5_found_rcx_rdx
.Lhs5_v2n:
	leaq	-1(%rax), %rdx
	andq	%rdx, %rax
	jnz	.Lhs5_v2
.Lhs5_hit256_3:
	movq	%r10, %rax
	shldq	$2, %r8, %rax
	andq	%r10, %rax
	testq	%rax, %rax
	jz	.Lhs5_resume256
	leaq	192(%r9), %rcx
.Lhs5_v3:
	bsfq	%rax, %r8
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs5_v3n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs5_found_rcx
.Lhs5_v3n:
	leaq	-1(%rax), %rdx
	andq	%rdx, %rax
	jnz	.Lhs5_v3
.Lhs5_resume256:
	addq	$256, %r9
	cmpq	%r11, %r9
	jbe	.Lhs5_loop256
	jmp	.Lhs5_check64

.Lhs5_hit64:
	movq	%rcx, %rax
	movq	%r9, %rcx
.Lhs5_v64:
	bsfq	%rax, %r8
	cmpb	$0x0d, -3(%rcx, %r8)
	jne	.Lhs5_v64n
	cmpb	$0x0d, -1(%rcx, %r8)
	je	.Lhs5_found_rcx
.Lhs5_v64n:
	leaq	-1(%rax), %rdx
	andq	%rdx, %rax
	jnz	.Lhs5_v64
	addq	$64, %r9
	cmpq	%r11, %r9
	jbe	.Lhs5_loop64
	jmp	.Lhs5_tail

.Lhs5_found_rcx_rdx:
	leaq	1(%rcx, %rdx), %rax
	subq	%rdi, %rax
	vzeroupper
	ret

.Lhs5_found_rcx:
	leaq	1(%rcx, %r8), %rax
	subq	%rdi, %rax
	vzeroupper
	ret
	.size hw_http_head_end_avx512bw_asm, .-hw_http_head_end_avx512bw_asm

/* --------------------------------------------------------------------------
 * size_t hw_http_find_crlf_clean_avx512bw_asm(const uint8_t *p, size_t n)
 *   %rdi = p, %rsi = n
 * Single-pass 64B/iter scan for first byte in {'\r', '\n', '\0'}.
 * Returns offset of '\n' (pos + 1 >= 1) iff the first hit is '\r' followed by '\n'.
 * Returns 0 on '\0', bare '\n', bare '\r', or when no CRLF exists in p[0..n).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.global hw_http_find_crlf_clean_avx512bw_asm
	.type hw_http_find_crlf_clean_avx512bw_asm, @function
hw_http_find_crlf_clean_avx512bw_asm:
	cmpq	$2, %rsi
	jb	.Lfc_zero

	movl	$0x0d, %eax
	vpbroadcastb %eax, %zmm3	/* max special byte ('\r' = 0x0d) */
	movq	%rdi, %r9
	movq	%rsi, %r8		/* remaining bytes */

	cmpq	$64, %r8
	jb	.Lfc_tail

	cmpq	$256, %r8
	jb	.Lfc_loop64

	.p2align 5
.Lfc_loop256:
	/* Fast single-compare superset test: byte <= 0x0d catches '\0', '\n', '\r' in 1 op. */
	vpcmpub	$5, (%r9), %zmm3, %k1		/* 0x0d >= byte <=> byte <= 0x0d */
	vpcmpub	$5, 64(%r9), %zmm3, %k2
	vpcmpub	$5, 128(%r9), %zmm3, %k3
	vpcmpub	$5, 192(%r9), %zmm3, %k4
	korq	%k2, %k1, %k5
	korq	%k4, %k3, %k6
	kortestq %k6, %k5
	jnz	.Lfc_hit256
	addq	$256, %r9
	subq	$256, %r8
	cmpq	$256, %r8
	jae	.Lfc_loop256

.Lfc_loop64:
	cmpq	$64, %r8
	jb	.Lfc_tail
	vpcmpub	$5, (%r9), %zmm3, %k1
	kortestq %k1, %k1
	jnz	.Lfc_hit64
.Lfc_next64:
	addq	$64, %r9
	subq	$64, %r8
	jmp	.Lfc_loop64

.Lfc_tail:
	testq	%r8, %r8
	jz	.Lfc_fail
	movl	$64, %ecx
	subl	%r8d, %ecx
	movq	$-1, %rax
	shrq	%cl, %rax
	kmovq	%rax, %k7
	vpcmpub	$5, (%r9), %zmm3, %k1{%k7}
	kortestq %k1, %k1
	jz	.Lfc_fail
	/* Cold exact verification on tail */
	vmovdqu8 (%r9), %zmm4{%k7}{z}
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k1{%k7}
	vpcmpeqb %zmm4, %zmm1, %k2{%k7}
	vpcmpeqb %zmm4, %zmm2, %k3{%k7}
	korq	%k2, %k1, %k1
	korq	%k3, %k1, %k1
	kmovq	%k1, %rax
	testq	%rax, %rax
	jz	.Lfc_fail
	jmp	.Lfc_check_pos

.Lfc_hit256:
	/* Exact verification of the first chunk with a byte <= 0x0d. */
	kortestq %k1, %k1
	jnz	.Lfc_v256_0
	kortestq %k2, %k2
	jnz	.Lfc_v256_1
	kortestq %k3, %k3
	jnz	.Lfc_v256_2
	jmp	.Lfc_v256_3

.Lfc_v256_0:
	vmovdqu64 (%r9), %zmm4
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k5
	vpcmpeqb %zmm4, %zmm1, %k6
	vpcmpeqb %zmm4, %zmm2, %k7
	korq	%k6, %k5, %k5
	korq	%k7, %k5, %k5
	kmovq	%k5, %rax
	testq	%rax, %rax
	jnz	.Lfc_check_pos
	kortestq %k2, %k2
	jnz	.Lfc_v256_1
	kortestq %k3, %k3
	jnz	.Lfc_v256_2
	kortestq %k4, %k4
	jnz	.Lfc_v256_3
	addq	$256, %r9
	subq	$256, %r8
	cmpq	$256, %r8
	jae	.Lfc_loop256
	jmp	.Lfc_loop64

.Lfc_v256_1:
	addq	$64, %r9
	subq	$64, %r8
	vmovdqu64 (%r9), %zmm4
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k5
	vpcmpeqb %zmm4, %zmm1, %k6
	vpcmpeqb %zmm4, %zmm2, %k7
	korq	%k6, %k5, %k5
	korq	%k7, %k5, %k5
	kmovq	%k5, %rax
	testq	%rax, %rax
	jnz	.Lfc_check_pos
	kortestq %k3, %k3
	jnz	.Lfc_v256_2a
	kortestq %k4, %k4
	jnz	.Lfc_v256_3a
	addq	$192, %r9
	subq	$192, %r8
	cmpq	$256, %r8
	jae	.Lfc_loop256
	jmp	.Lfc_loop64

.Lfc_v256_2:
	addq	$64, %r9
	subq	$64, %r8
.Lfc_v256_2a:
	addq	$64, %r9
	subq	$64, %r8
	vmovdqu64 (%r9), %zmm4
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k5
	vpcmpeqb %zmm4, %zmm1, %k6
	vpcmpeqb %zmm4, %zmm2, %k7
	korq	%k6, %k5, %k5
	korq	%k7, %k5, %k5
	kmovq	%k5, %rax
	testq	%rax, %rax
	jnz	.Lfc_check_pos
	kortestq %k4, %k4
	jnz	.Lfc_v256_3b
	addq	$128, %r9
	subq	$128, %r8
	cmpq	$256, %r8
	jae	.Lfc_loop256
	jmp	.Lfc_loop64

.Lfc_v256_3:
	addq	$64, %r9
	subq	$64, %r8
.Lfc_v256_3a:
	addq	$64, %r9
	subq	$64, %r8
.Lfc_v256_3b:
	addq	$64, %r9
	subq	$64, %r8
	vmovdqu64 (%r9), %zmm4
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k5
	vpcmpeqb %zmm4, %zmm1, %k6
	vpcmpeqb %zmm4, %zmm2, %k7
	korq	%k6, %k5, %k5
	korq	%k7, %k5, %k5
	kmovq	%k5, %rax
	testq	%rax, %rax
	jnz	.Lfc_check_pos
	addq	$64, %r9
	subq	$64, %r8
	cmpq	$256, %r8
	jae	.Lfc_loop256
	jmp	.Lfc_loop64

.Lfc_hit64:
	vmovdqu64 (%r9), %zmm4
	movl	$0x0a, %eax
	vpbroadcastb %eax, %zmm1
	vpxorq	%zmm2, %zmm2, %zmm2
	vpcmpeqb %zmm4, %zmm3, %k1
	vpcmpeqb %zmm4, %zmm1, %k2
	vpcmpeqb %zmm4, %zmm2, %k3
	korq	%k2, %k1, %k1
	korq	%k3, %k1, %k1
	kmovq	%k1, %rax
	testq	%rax, %rax
	jz	.Lfc_next64

.Lfc_check_pos:
	bsfq	%rax, %rcx
	addq	%rcx, %r9		/* pointer to first special byte */
	subq	%rdi, %r9		/* %r9 = pos */
	cmpb	$0x0d, (%rdi, %r9)
	jne	.Lfc_fail
	leaq	1(%r9), %rax
	cmpq	%rsi, %rax
	jae	.Lfc_fail
	cmpb	$0x0a, (%rdi, %rax)
	jne	.Lfc_fail
	vzeroupper
	ret

.Lfc_fail:
	vzeroupper
.Lfc_zero:
	xorl	%eax, %eax
	ret
	.size hw_http_find_crlf_clean_avx512bw_asm, .-hw_http_find_crlf_clean_avx512bw_asm

/* --------------------------------------------------------------------------
 * int hw_http_check_rline_avx512bw_asm(const uint8_t *p, size_t n)
 *   %rdi = p, %rsi = n
 * Returns 1 if all bytes in p[0..n) satisfy c >= 0x20 && c != 0x7f, else 0.
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_http_check_rline_avx512bw_asm
	.type hw_http_check_rline_avx512bw_asm, @function
hw_http_check_rline_avx512bw_asm:
	testq	%rsi, %rsi
	jz	.Lrl_ok_plain

	movl	$0x20, %eax
	vpbroadcastb %eax, %zmm0
	movl	$0x7f, %eax
	vpbroadcastb %eax, %zmm1

	cmpq	$64, %rsi
	jb	.Lrl_tail

	cmpq	$256, %rsi
	jb	.Lrl_loop64

	.p2align 5
.Lrl_loop256:
	vmovdqu64 (%rdi), %zmm2
	vmovdqu64 64(%rdi), %zmm3
	vmovdqu64 128(%rdi), %zmm4
	vmovdqu64 192(%rdi), %zmm5
	vpcmpub	$6, %zmm2, %zmm0, %k1
	vpcmpeqb %zmm2, %zmm1, %k2
	vpcmpub	$6, %zmm3, %zmm0, %k3
	vpcmpeqb %zmm3, %zmm1, %k4
	vpcmpub	$6, %zmm4, %zmm0, %k5
	vpcmpeqb %zmm4, %zmm1, %k6
	korq	%k2, %k1, %k1
	korq	%k4, %k3, %k3
	vpcmpub	$6, %zmm5, %zmm0, %k2
	vpcmpeqb %zmm5, %zmm1, %k4
	korq	%k6, %k5, %k5
	korq	%k4, %k2, %k2
	korq	%k3, %k1, %k1
	korq	%k5, %k2, %k2
	kortestq %k2, %k1
	jnz	.Lrl_bad
	addq	$256, %rdi
	subq	$256, %rsi
	cmpq	$256, %rsi
	jae	.Lrl_loop256

.Lrl_loop64:
	cmpq	$64, %rsi
	jb	.Lrl_tail
	vmovdqu64 (%rdi), %zmm2
	vpcmpub	$6, %zmm2, %zmm0, %k1	/* 0x20 > byte <=> byte < 0x20 */
	vpcmpeqb %zmm2, %zmm1, %k2	/* byte == 0x7f */
	kortestq %k1, %k2
	jnz	.Lrl_bad
	addq	$64, %rdi
	subq	$64, %rsi
	jmp	.Lrl_loop64

.Lrl_tail:
	testq	%rsi, %rsi
	jz	.Lrl_ok
	movl	$64, %ecx
	subl	%esi, %ecx
	movq	$-1, %rax
	shrq	%cl, %rax
	kmovq	%rax, %k7
	vpcmpub	$6, (%rdi), %zmm0, %k1{%k7}
	vpcmpeqb (%rdi), %zmm1, %k2{%k7}
	kortestq %k1, %k2
	jnz	.Lrl_bad

.Lrl_ok:
	vzeroupper
.Lrl_ok_plain:
	movl	$1, %eax
	ret

.Lrl_bad:
	vzeroupper
	xorl	%eax, %eax
	ret
	.size hw_http_check_rline_avx512bw_asm, .-hw_http_check_rline_avx512bw_asm

/* --------------------------------------------------------------------------
 * int hw_http_check_token_avx512bw_asm(const uint8_t *p, size_t n)
 *   %rdi = p, %rsi = n
 * Returns 1 if all bytes in p[0..n) are RFC 9110 tchar, else 0.
 * Uses 2x 16-byte nibble LUTs replicated across 64 bytes (vpshufb + vptestnmb).
 * -------------------------------------------------------------------------- */
	.p2align 4
	.global hw_http_check_token_avx512bw_asm
	.type hw_http_check_token_avx512bw_asm, @function
hw_http_check_token_avx512bw_asm:
	testq	%rsi, %rsi
	jz	.Ltk_ok_plain

	vmovdqa64 .Lhs_tchar_lo(%rip), %zmm4
	vmovdqa64 .Lhs_tchar_hi(%rip), %zmm5
	movl	$0x0f, %eax
	vpbroadcastb %eax, %zmm6

	cmpq	$64, %rsi
	jb	.Ltk_tail

	cmpq	$256, %rsi
	jb	.Ltk_loop64

	.p2align 5
.Ltk_loop256:
	vmovdqu64 (%rdi), %zmm0
	vmovdqu64 64(%rdi), %zmm7
	vmovdqu64 128(%rdi), %zmm10
	vmovdqu64 192(%rdi), %zmm13

	vpsrlw	$4, %zmm0, %zmm1
	vpsrlw	$4, %zmm7, %zmm8
	vpsrlw	$4, %zmm10, %zmm11
	vpsrlw	$4, %zmm13, %zmm14

	vpandd	%zmm6, %zmm1, %zmm1
	vpandd	%zmm6, %zmm8, %zmm8
	vpandd	%zmm6, %zmm11, %zmm11
	vpandd	%zmm6, %zmm14, %zmm14

	/* vpshufb zeroes output if bit 7 of index is set -> vptestnmb flags >= 0x80 invalid. */
	vpshufb	%zmm0, %zmm4, %zmm2
	vpshufb	%zmm1, %zmm5, %zmm3
	vpshufb	%zmm7, %zmm4, %zmm9
	vpshufb	%zmm8, %zmm5, %zmm8
	vpshufb	%zmm10, %zmm4, %zmm12
	vpshufb	%zmm11, %zmm5, %zmm11
	vpshufb	%zmm13, %zmm4, %zmm15
	vpshufb	%zmm14, %zmm5, %zmm14

	vptestnmb %zmm3, %zmm2, %k1
	vptestnmb %zmm8, %zmm9, %k2
	vptestnmb %zmm11, %zmm12, %k3
	vptestnmb %zmm14, %zmm15, %k4
	korq	%k2, %k1, %k1
	korq	%k4, %k3, %k3
	kortestq %k3, %k1
	jnz	.Ltk_bad
	addq	$256, %rdi
	subq	$256, %rsi
	cmpq	$256, %rsi
	jae	.Ltk_loop256

.Ltk_loop64:
	cmpq	$64, %rsi
	jb	.Ltk_tail
	vmovdqu64 (%rdi), %zmm0
	vpsrlw	$4, %zmm0, %zmm1
	vpandd	%zmm6, %zmm1, %zmm1
	vpshufb	%zmm0, %zmm4, %zmm2
	vpshufb	%zmm1, %zmm5, %zmm3
	vptestnmb %zmm3, %zmm2, %k1
	kortestq %k1, %k1
	jnz	.Ltk_bad
	addq	$64, %rdi
	subq	$64, %rsi
	jmp	.Ltk_loop64

.Ltk_tail:
	testq	%rsi, %rsi
	jz	.Ltk_ok
	movl	$64, %ecx
	subl	%esi, %ecx
	movq	$-1, %rax
	shrq	%cl, %rax
	kmovq	%rax, %k7
	vmovdqu8 (%rdi), %zmm0{%k7}{z}
	vpsrlw	$4, %zmm0, %zmm1
	vpandd	%zmm6, %zmm1, %zmm1
	vpshufb	%zmm0, %zmm4, %zmm2
	vpshufb	%zmm1, %zmm5, %zmm3
	vptestnmb %zmm3, %zmm2, %k1{%k7}
	kortestq %k1, %k1
	jnz	.Ltk_bad

.Ltk_ok:
	vzeroupper
.Ltk_ok_plain:
	movl	$1, %eax
	ret

.Ltk_bad:
	vzeroupper
	xorl	%eax, %eax
	ret
	.size hw_http_check_token_avx512bw_asm, .-hw_http_check_token_avx512bw_asm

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
	.p2align 5
.Lhs_loop128:
	/* Dual-load vpor tree keeps zero loop-carried dep and one vpmovmskb per 128B. */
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
	.p2align 5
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

	.section .rodata
	.p2align 6
.Lhs_tchar_lo:
	.rept 4
	.byte 0xe8, 0xfc, 0xf8, 0xfc, 0xfc, 0xfc, 0xfc, 0xfc, 0xf8, 0xf8, 0xf4, 0x54, 0xd0, 0x54, 0xf4, 0x70
	.endr
.Lhs_tchar_hi:
	.rept 4
	.byte 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
	.endr

.section .note.GNU-stack,"",@progbits

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */
