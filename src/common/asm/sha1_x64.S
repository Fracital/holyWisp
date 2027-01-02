/*
 * src/common/asm/sha1_x64.S - SHA-NI SHA-1 compression kernels (SysV x86-64).
 *
 * Exports:
 *   void hw_sha1_blocks_shani_asm(uint32_t h[5], const uint8_t *data, size_t blocks);
 *   void hw_sha1_shani_asm(const uint8_t *data, size_t len, uint8_t out[20]);
 *
 * Caller must verify SSSE3 + SSE4.1 + SHA-NI via CPUID before calling.
 * Uses legacy SSE encoding only (no VEX/EVEX state touched).
 *
 * Optimization notes:
 *   - On Zen 4, sha1rnds4 has 6-cycle latency (120 core cyc/block roof), while
 *     sha1nexte/sha1msg1/sha1msg2 have 2-cycle latency.
 *   - Software-pipelining the next block's 4x movdqu + 4x pshufb into rounds 64..79
 *     of the current block hides load and byte-swap latency completely behind the
 *     final sha1rnds4 chain with zero branches inside the pipelined loop.
 *   - hw_sha1_shani_asm fuses bulk compression, padding block construction, and
 *     big-endian digest output in a single leaf call (no double h[5] load/store,
 *     no memset call, zero-copy fast path when len % 64 == 0).
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* Compress 1 SHA-1 block already loaded & byte-swapped in xmm3..xmm6.
 * Inputs:  xmm0 = [d,c,b,a], xmm1 = [0,0,0,e], xmm3..xmm6 = W[0..15] (host LE order).
 * Outputs: xmm0 = updated [d,c,b,a], xmm1 = updated [?,?,?,e].
 * Clobbers: xmm2, xmm3..xmm6, xmm8, xmm9. */
.macro SHA1_BLOCK_BODY pipe=0
	movdqa		%xmm0, %xmm8		/* abcd_save */
	movdqa		%xmm1, %xmm9		/* e0_save */

	/* Rounds 0..3 */
	paddd		%xmm3, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$0, %xmm1, %xmm0

	/* Rounds 4..7 */
	sha1nexte	%xmm4, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$0, %xmm2, %xmm0
	sha1msg1	%xmm4, %xmm3

	/* Rounds 8..11 */
	sha1nexte	%xmm5, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$0, %xmm1, %xmm0
	sha1msg1	%xmm5, %xmm4
	pxor		%xmm5, %xmm3

	/* Rounds 12..15 */
	sha1nexte	%xmm6, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$0, %xmm2, %xmm0
	sha1msg1	%xmm6, %xmm5
	pxor		%xmm6, %xmm4
	sha1msg2	%xmm6, %xmm3

	/* Rounds 16..19 */
	sha1nexte	%xmm3, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$0, %xmm1, %xmm0
	sha1msg1	%xmm3, %xmm6
	pxor		%xmm3, %xmm5
	sha1msg2	%xmm3, %xmm4

	/* Rounds 20..23 */
	sha1nexte	%xmm4, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$1, %xmm2, %xmm0
	sha1msg1	%xmm4, %xmm3
	pxor		%xmm4, %xmm6
	sha1msg2	%xmm4, %xmm5

	/* Rounds 24..27 */
	sha1nexte	%xmm5, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$1, %xmm1, %xmm0
	sha1msg1	%xmm5, %xmm4
	pxor		%xmm5, %xmm3
	sha1msg2	%xmm5, %xmm6

	/* Rounds 28..31 */
	sha1nexte	%xmm6, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$1, %xmm2, %xmm0
	sha1msg1	%xmm6, %xmm5
	pxor		%xmm6, %xmm4
	sha1msg2	%xmm6, %xmm3

	/* Rounds 32..35 */
	sha1nexte	%xmm3, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$1, %xmm1, %xmm0
	sha1msg1	%xmm3, %xmm6
	pxor		%xmm3, %xmm5
	sha1msg2	%xmm3, %xmm4

	/* Rounds 36..39 */
	sha1nexte	%xmm4, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$1, %xmm2, %xmm0
	sha1msg1	%xmm4, %xmm3
	pxor		%xmm4, %xmm6
	sha1msg2	%xmm4, %xmm5

	/* Rounds 40..43 */
	sha1nexte	%xmm5, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$2, %xmm1, %xmm0
	sha1msg1	%xmm5, %xmm4
	pxor		%xmm5, %xmm3
	sha1msg2	%xmm5, %xmm6

	/* Rounds 44..47 */
	sha1nexte	%xmm6, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$2, %xmm2, %xmm0
	sha1msg1	%xmm6, %xmm5
	pxor		%xmm6, %xmm4
	sha1msg2	%xmm6, %xmm3

	/* Rounds 48..51 */
	sha1nexte	%xmm3, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$2, %xmm1, %xmm0
	sha1msg1	%xmm3, %xmm6
	pxor		%xmm3, %xmm5
	sha1msg2	%xmm3, %xmm4

	/* Rounds 52..55 */
	sha1nexte	%xmm4, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$2, %xmm2, %xmm0
	sha1msg1	%xmm4, %xmm3
	pxor		%xmm4, %xmm6
	sha1msg2	%xmm4, %xmm5

	/* Rounds 56..59 */
	sha1nexte	%xmm5, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$2, %xmm1, %xmm0
	sha1msg1	%xmm5, %xmm4
	pxor		%xmm5, %xmm3
	sha1msg2	%xmm5, %xmm6

	/* Rounds 60..63 */
	sha1nexte	%xmm6, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$3, %xmm2, %xmm0
	sha1msg1	%xmm6, %xmm5
	pxor		%xmm6, %xmm4
	sha1msg2	%xmm6, %xmm3

	/* Rounds 64..67 */
	sha1nexte	%xmm3, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$3, %xmm1, %xmm0
	sha1msg1	%xmm3, %xmm6
	pxor		%xmm3, %xmm5
	sha1msg2	%xmm3, %xmm4
.if \pipe
	/* xmm3 is now dead; preload next block W[0..3] */
	movdqu		0(%rsi), %xmm3
	pshufb		%xmm7, %xmm3
.endif

	/* Rounds 68..71 */
	sha1nexte	%xmm4, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$3, %xmm2, %xmm0
	pxor		%xmm4, %xmm6
	sha1msg2	%xmm4, %xmm5
.if \pipe
	/* xmm4 is now dead; preload next block W[4..7] */
	movdqu		16(%rsi), %xmm4
	pshufb		%xmm7, %xmm4
.endif

	/* Rounds 72..75 */
	sha1nexte	%xmm5, %xmm1
	movdqa		%xmm0, %xmm2
	sha1rnds4	$3, %xmm1, %xmm0
	sha1msg2	%xmm5, %xmm6
.if \pipe
	/* xmm5 is now dead; preload next block W[8..11] */
	movdqu		32(%rsi), %xmm5
	pshufb		%xmm7, %xmm5
.endif

	/* Rounds 76..79 */
	sha1nexte	%xmm6, %xmm2
	movdqa		%xmm0, %xmm1
	sha1rnds4	$3, %xmm2, %xmm0
.if \pipe
	/* xmm6 is now dead; preload next block W[12..15] */
	movdqu		48(%rsi), %xmm6
	addq		$64, %rsi
	pshufb		%xmm7, %xmm6
.endif

	sha1nexte	%xmm9, %xmm1
	paddd		%xmm8, %xmm0
.endm

/* ==========================================================================
 * void hw_sha1_blocks_shani_asm(uint32_t h[5], const uint8_t *data, size_t blocks)
 *   %rdi = h[5], %rsi = data, %rdx = blocks
 * ========================================================================== */
	.p2align 5
	.globl hw_sha1_blocks_shani_asm
	.type hw_sha1_blocks_shani_asm, @function
hw_sha1_blocks_shani_asm:
	testq		%rdx, %rdx
	jz		.Lsha1_blk_done

	movdqu		0(%rdi), %xmm0		/* [a, b, c, d] */
	pxor		%xmm1, %xmm1
	pinsrd		$3, 16(%rdi), %xmm1	/* [0, 0, 0, e] */
	pshufd		$0x1b, %xmm0, %xmm0	/* [d, c, b, a] */
	movdqa		.Lsha1_bswap(%rip), %xmm7

	movdqu		0(%rsi), %xmm3
	movdqu		16(%rsi), %xmm4
	movdqu		32(%rsi), %xmm5
	movdqu		48(%rsi), %xmm6
	addq		$64, %rsi
	pshufb		%xmm7, %xmm3
	pshufb		%xmm7, %xmm4
	pshufb		%xmm7, %xmm5
	pshufb		%xmm7, %xmm6

	decq		%rdx
	jz		.Lsha1_blk_last

	.p2align 5
.Lsha1_blk_loop:
	SHA1_BLOCK_BODY 1
	decq		%rdx
	jnz		.Lsha1_blk_loop

.Lsha1_blk_last:
	SHA1_BLOCK_BODY 0

	pshufd		$0x1b, %xmm0, %xmm0
	movdqu		%xmm0, 0(%rdi)
	pextrd		$3, %xmm1, 16(%rdi)

.Lsha1_blk_done:
	ret
	.size hw_sha1_blocks_shani_asm, .-hw_sha1_blocks_shani_asm

/* ==========================================================================
 * void hw_sha1_shani_asm(const uint8_t *data, size_t len, uint8_t out[20])
 *   %rdi = data, %rsi = len, %rdx = out
 * ========================================================================== */
	.p2align 5
	.globl hw_sha1_shani_asm
	.type hw_sha1_shani_asm, @function
hw_sha1_shani_asm:
	/* Register mapping:
	 *   %r10 = original len (bytes)
	 *   %r9  = full blocks (len >> 6)
	 *   %r8  = remaining (len & 63, zero-extended)
	 *   %rsi = data cursor
	 *   %rdx = out[20] (preserved throughout) */
	movq		%rsi, %r10
	movq		%rsi, %r9
	movl		%esi, %r8d
	movq		%rdi, %rsi
	shrq		$6, %r9
	andl		$63, %r8d

	movdqa		.Lsha1_iv_dcba(%rip), %xmm0
	movdqa		.Lsha1_iv_e(%rip), %xmm1
	movdqa		.Lsha1_bswap(%rip), %xmm7

	testq		%r9, %r9
	jz		.Lsha1_tail

	/* Preload block 0 */
	movdqu		0(%rsi), %xmm3
	movdqu		16(%rsi), %xmm4
	movdqu		32(%rsi), %xmm5
	movdqu		48(%rsi), %xmm6
	addq		$64, %rsi
	pshufb		%xmm7, %xmm3
	pshufb		%xmm7, %xmm4
	pshufb		%xmm7, %xmm5
	pshufb		%xmm7, %xmm6

	decq		%r9
	jz		.Lsha1_full_last

	.p2align 5
.Lsha1_full_loop:
	SHA1_BLOCK_BODY 1
	decq		%r9
	jnz		.Lsha1_full_loop

.Lsha1_full_last:
	SHA1_BLOCK_BODY 0

.Lsha1_tail:
	/* Fast path: remaining == 0 -> padding block is pure constants [0x80000000, 0..0, bits_hi, bits_lo]. */
	testl		%r8d, %r8d
	jnz		.Lsha1_tail_nonempty

	movdqa		.Lsha1_pad0(%rip), %xmm3
	pxor		%xmm4, %xmm4
	pxor		%xmm5, %xmm5
	shlq		$3, %r10
	movq		%r10, %xmm6
	SHA1_BLOCK_BODY 0

	/* Big-endian store of 20-byte digest to %rdx */
	pshufb		%xmm7, %xmm0
	movdqu		%xmm0, 0(%rdx)
	pextrd		$3, %xmm1, %eax
	bswapl		%eax
	movl		%eax, 16(%rdx)
	ret

.Lsha1_tail_nonempty:
	/* Allocate 128-byte aligned tail buffer on stack (entry rsp % 16 == 8 -> -136 gives % 16 == 0). */
	subq		$136, %rsp
	pxor		%xmm10, %xmm10
	movdqa		%xmm10, 0(%rsp)
	movdqa		%xmm10, 16(%rsp)
	movdqa		%xmm10, 32(%rsp)
	movdqa		%xmm10, 48(%rsp)
	cmpl		$56, %r8d
	jb		.Lsha1_copy_tail
	movdqa		%xmm10, 64(%rsp)
	movdqa		%xmm10, 80(%rsp)
	movdqa		%xmm10, 96(%rsp)
	movdqa		%xmm10, 112(%rsp)

.Lsha1_copy_tail:
	/* Exact non-overreading copy of %r8d (1..63) bytes from (%rsi) to (%rsp). */
	cmpl		$32, %r8d
	jb		.Lsha1_copy_lt32
	movdqu		0(%rsi), %xmm3
	movdqu		16(%rsi), %xmm4
	movdqu		-32(%rsi, %r8), %xmm5
	movdqu		-16(%rsi, %r8), %xmm6
	movdqu		%xmm3, 0(%rsp)
	movdqu		%xmm4, 16(%rsp)
	movdqu		%xmm5, -32(%rsp, %r8)
	movdqu		%xmm6, -16(%rsp, %r8)
	jmp		.Lsha1_pad_tail

.Lsha1_copy_lt32:
	cmpl		$16, %r8d
	jb		.Lsha1_copy_lt16
	movdqu		0(%rsi), %xmm3
	movdqu		-16(%rsi, %r8), %xmm4
	movdqu		%xmm3, 0(%rsp)
	movdqu		%xmm4, -16(%rsp, %r8)
	jmp		.Lsha1_pad_tail

.Lsha1_copy_lt16:
	cmpl		$8, %r8d
	jb		.Lsha1_copy_lt8
	movq		0(%rsi), %rax
	movq		-8(%rsi, %r8), %rcx
	movq		%rax, 0(%rsp)
	movq		%rcx, -8(%rsp, %r8)
	jmp		.Lsha1_pad_tail

.Lsha1_copy_lt8:
	cmpl		$4, %r8d
	jb		.Lsha1_copy_lt4
	movl		0(%rsi), %eax
	movl		-4(%rsi, %r8), %ecx
	movl		%eax, 0(%rsp)
	movl		%ecx, -4(%rsp, %r8)
	jmp		.Lsha1_pad_tail

.Lsha1_copy_lt4:
	cmpl		$2, %r8d
	jb		.Lsha1_copy_1
	movzwl		0(%rsi), %eax
	movzwl		-2(%rsi, %r8), %ecx
	movw		%ax, 0(%rsp)
	movw		%cx, -2(%rsp, %r8)
	jmp		.Lsha1_pad_tail

.Lsha1_copy_1:
	movzbl		0(%rsi), %eax
	movb		%al, 0(%rsp)

.Lsha1_pad_tail:
	movb		$0x80, (%rsp, %r8)
	shlq		$3, %r10
	bswapq		%r10
	cmpl		$56, %r8d
	jae		.Lsha1_tail_two_blocks

	/* Single final block */
	movq		%r10, 56(%rsp)
	movdqa		0(%rsp), %xmm3
	movdqa		16(%rsp), %xmm4
	movdqa		32(%rsp), %xmm5
	movdqa		48(%rsp), %xmm6
	pshufb		%xmm7, %xmm3
	pshufb		%xmm7, %xmm4
	pshufb		%xmm7, %xmm5
	pshufb		%xmm7, %xmm6
	SHA1_BLOCK_BODY 0

	addq		$136, %rsp
	pshufb		%xmm7, %xmm0
	movdqu		%xmm0, 0(%rdx)
	pextrd		$3, %xmm1, %eax
	bswapl		%eax
	movl		%eax, 16(%rdx)
	ret

.Lsha1_tail_two_blocks:
	/* Two final blocks (remaining 56..63) */
	movq		%r10, 120(%rsp)
	movdqa		0(%rsp), %xmm3
	movdqa		16(%rsp), %xmm4
	movdqa		32(%rsp), %xmm5
	movdqa		48(%rsp), %xmm6
	pshufb		%xmm7, %xmm3
	pshufb		%xmm7, %xmm4
	pshufb		%xmm7, %xmm5
	pshufb		%xmm7, %xmm6
	leaq		64(%rsp), %rsi
	SHA1_BLOCK_BODY 1
	SHA1_BLOCK_BODY 0

	addq		$136, %rsp
	pshufb		%xmm7, %xmm0
	movdqu		%xmm0, 0(%rdx)
	pextrd		$3, %xmm1, %eax
	bswapl		%eax
	movl		%eax, 16(%rdx)
	ret
	.size hw_sha1_shani_asm, .-hw_sha1_shani_asm

	.section .rodata
	.p2align 4
.Lsha1_bswap:
	.byte 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0
.Lsha1_iv_dcba:
	.long 0x10325476, 0x98BADCFE, 0xEFCDAB89, 0x67452301
.Lsha1_iv_e:
	.long 0, 0, 0, 0xC3D2E1F0
.Lsha1_pad0:
	.long 0, 0, 0, 0x80000000

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */

#if defined(__ELF__)
	.section .note.GNU-stack,"",@progbits
#endif
