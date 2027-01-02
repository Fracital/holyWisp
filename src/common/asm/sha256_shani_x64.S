/*
 * src/common/asm/sha256_shani_x64.S - pipelined SHA-NI SHA-256 compression kernels.
 *
 * SysV x86-64 ABI:
 *   void hw_sha256_blocks_shani_asm(uint32_t h[8], const uint8_t *data, size_t blocks);
 *     %rdi = h[8] (also start of hw_sha256_ctx)
 *     %rsi = data pointer
 *     %rdx = number of 64-byte blocks
 *
 *   void hw_sha256_shani_oneshot_asm(const uint8_t *data, size_t len, uint8_t out[32]);
 *     %rdi = data pointer
 *     %rsi = byte length
 *     %rdx = 32-byte digest output
 *
 * Caller must verify SSE4.1 + SHA-NI via CPUID before calling.
 * Uses legacy SSE encoding only (no VEX/EVEX state touched).
 */
#if defined(__x86_64__) && defined(__ELF__)

/*
 * Compress one 64-byte block whose byte-swapped words are already in
 * %xmm3..%xmm6, updating %xmm1 (state0 = [a,b,e,f]) and %xmm2 (state1 = [c,d,g,h]).
 * Clobbers %xmm0, %xmm7, %xmm9, %xmm10. Expects %rax = .Lsha_k.
 */
.macro SHA256_COMPRESS_BLOCK
	movdqa	%xmm1, %xmm9		/* abef_save */
	movdqa	%xmm2, %xmm10		/* cdgh_save */

	/* Rounds 0..3 */
	movdqa	%xmm3, %xmm0
	paddd	0(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 4..7 */
	movdqa	%xmm4, %xmm0
	paddd	16(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 8..11 */
	movdqa	%xmm5, %xmm0
	paddd	32(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 12..15 */
	movdqa	%xmm6, %xmm0
	paddd	48(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 16..47 */
	.irp rbase, 64, 128
	movdqa	%xmm3, %xmm0
	paddd	(\rbase+0)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	(\rbase+16)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	(\rbase+32)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	(\rbase+48)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1
	.endr

	/* Rounds 48..63 (dead schedule ops omitted) */
	movdqa	%xmm3, %xmm0
	paddd	192(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	208(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	224(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	240(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	paddd	%xmm9, %xmm1
	paddd	%xmm10, %xmm2
.endm

/*
 * Specialized compression for an exact-multiple-of-64 padding block where
 * %xmm3 = [0x80000000, 0, 0, 0], %xmm4 = 0, %xmm5 = 0, %xmm6 = [0, 0, bitlen_hi, bitlen_lo].
 * Skips dead loads/adds on the zero halves of W[4..11] and simplifies W[16..19].
 */
.macro SHA256_COMPRESS_PAD_BLOCK
	movdqa	%xmm1, %xmm9
	movdqa	%xmm2, %xmm10

	/* Rounds 0..3: W[0..3] = [0x80000000, 0, 0, 0] */
	movdqa	%xmm3, %xmm0
	paddd	0(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 4..7: W[4..7] = 0 -> use K[4..7] directly */
	movdqa	16(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 8..11: W[8..11] = 0 -> use K[8..11] directly */
	movdqa	32(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 12..15: W[12..15] = %xmm6, %xmm5 = 0 */
	movdqa	%xmm6, %xmm0
	paddd	48(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	pslldq	$12, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 16..47 */
	.irp rbase, 64, 128
	movdqa	%xmm3, %xmm0
	paddd	(\rbase+0)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	(\rbase+16)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	(\rbase+32)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	(\rbase+48)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1
	.endr

	/* Rounds 48..63 (dead schedule ops omitted) */
	movdqa	%xmm3, %xmm0
	paddd	192(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	208(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	224(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	240(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	paddd	%xmm9, %xmm1
	paddd	%xmm10, %xmm2
.endm

/*
 * Pipelined version: overlaps load + byte-swap of next block directly into
 * %xmm3..%xmm6 as each register becomes dead during rounds 52..63 (no temp
 * registers or redundant movdqa copies). Advances \ptr by 64.
 */
.macro SHA256_COMPRESS_AND_PRELOAD ptr
	movdqa	%xmm1, %xmm9
	movdqa	%xmm2, %xmm10

	/* Rounds 0..3 */
	movdqa	%xmm3, %xmm0
	paddd	0(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 4..7 */
	movdqa	%xmm4, %xmm0
	paddd	16(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 8..11 */
	movdqa	%xmm5, %xmm0
	paddd	32(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 12..15 */
	movdqa	%xmm6, %xmm0
	paddd	48(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 16..47 */
	.irp rbase, 64, 128
	movdqa	%xmm3, %xmm0
	paddd	(\rbase+0)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm4, %xmm0
	paddd	(\rbase+16)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm4, %xmm3
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm5, %xmm0
	paddd	(\rbase+32)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm5, %xmm4
	sha256rnds2 %xmm0, %xmm2, %xmm1

	movdqa	%xmm6, %xmm0
	paddd	(\rbase+48)(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm6, %xmm7
	palignr	$4, %xmm5, %xmm7
	paddd	%xmm7, %xmm3
	sha256msg2 %xmm6, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm6, %xmm5
	sha256rnds2 %xmm0, %xmm2, %xmm1
	.endr

	/* Rounds 48..51 */
	movdqa	%xmm3, %xmm0
	paddd	192(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm3, %xmm7
	palignr	$4, %xmm6, %xmm7
	paddd	%xmm7, %xmm4
	sha256msg2 %xmm3, %xmm4
	pshufd	$0x0e, %xmm0, %xmm0
	sha256msg1 %xmm3, %xmm6
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 52..55 + preload next block 0..15 directly into dead %xmm3 */
	movdqa	%xmm4, %xmm0
	paddd	208(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm4, %xmm7
	palignr	$4, %xmm3, %xmm7
	paddd	%xmm7, %xmm5
	sha256msg2 %xmm4, %xmm5
	movdqu	0(\ptr), %xmm3
	pshufb	%xmm8, %xmm3
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 56..59 + preload next block 16..47 directly into dead %xmm4/%xmm5 */
	movdqa	%xmm5, %xmm0
	paddd	224(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqa	%xmm5, %xmm7
	palignr	$4, %xmm4, %xmm7
	movdqu	16(\ptr), %xmm4
	paddd	%xmm7, %xmm6
	sha256msg2 %xmm5, %xmm6
	movdqu	32(\ptr), %xmm5
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	/* Rounds 60..63 + preload next block 48..63 directly into dead %xmm6 */
	movdqa	%xmm6, %xmm0
	paddd	240(%rax), %xmm0
	sha256rnds2 %xmm0, %xmm1, %xmm2
	movdqu	48(\ptr), %xmm6
	pshufb	%xmm8, %xmm6
	prefetcht0 512(\ptr)
	addq	$64, \ptr
	pshufd	$0x0e, %xmm0, %xmm0
	sha256rnds2 %xmm0, %xmm2, %xmm1

	paddd	%xmm9, %xmm1
	paddd	%xmm10, %xmm2
.endm

.text
.p2align 4
.globl hw_sha256_blocks_shani_asm
.type hw_sha256_blocks_shani_asm, @function
hw_sha256_blocks_shani_asm:
	testq	%rdx, %rdx
	jz	.Lsha_done

	movdqu	0(%rdi), %xmm7		/* [a, b, c, d] */
	movdqu	16(%rdi), %xmm2		/* [e, f, g, h] */
	pshufd	$0xb1, %xmm7, %xmm7	/* [b, a, d, c] */
	pshufd	$0x1b, %xmm2, %xmm2	/* [h, g, f, e] */
	movdqa	%xmm7, %xmm1
	palignr	$8, %xmm2, %xmm1	/* state0 = [f, e, b, a] */
	pblendw	$0xf0, %xmm7, %xmm2	/* state1 = [h, g, d, c] */

	movdqa	.Lsha_bswap(%rip), %xmm8
	leaq	.Lsha_k(%rip), %rax

	movdqu	0(%rsi), %xmm3
	movdqu	16(%rsi), %xmm4
	movdqu	32(%rsi), %xmm5
	movdqu	48(%rsi), %xmm6
	addq	$64, %rsi
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6

	decq	%rdx
	jz	.Lsha_last

	.p2align 4
.Lsha_loop:
	SHA256_COMPRESS_AND_PRELOAD %rsi
	decq	%rdx
	jnz	.Lsha_loop

.Lsha_last:
	SHA256_COMPRESS_BLOCK

	pshufd	$0x1b, %xmm1, %xmm7	/* [a, b, e, f] */
	pshufd	$0xb1, %xmm2, %xmm2	/* [g, h, c, d] */
	movdqa	%xmm7, %xmm1
	pblendw	$0xf0, %xmm2, %xmm1	/* [a, b, c, d] */
	palignr	$8, %xmm7, %xmm2	/* [e, f, g, h] */
	movdqu	%xmm1, 0(%rdi)
	movdqu	%xmm2, 16(%rdi)

.Lsha_done:
	ret
.size hw_sha256_blocks_shani_asm, .-hw_sha256_blocks_shani_asm

/*
 * One-shot SHA-256 over (data, len) -> out[32] using pre-shuffled IV constants,
 * zero-copy exact-multiple-of-64 padding, and overlapped next-block loads.
 *   %rdi = data
 *   %rsi = len
 *   %rdx = out[32]
 */
.p2align 4
.globl hw_sha256_shani_oneshot_asm
.type hw_sha256_shani_oneshot_asm, @function
hw_sha256_shani_oneshot_asm:
	movdqa	.Lsha_iv0(%rip), %xmm1
	movdqa	.Lsha_iv1(%rip), %xmm2
	movdqa	.Lsha_bswap(%rip), %xmm8
	leaq	.Lsha_k(%rip), %rax

	movq	%rsi, %r8		/* save len */
	movq	%rsi, %rcx
	shrq	$6, %rcx		/* full blocks = len / 64 */
	andl	$63, %esi		/* rem = len % 64 */
	shlq	$3, %r8			/* bit length */

	testq	%rcx, %rcx
	jz	.Loneshot_tail

	movdqu	0(%rdi), %xmm3
	movdqu	16(%rdi), %xmm4
	movdqu	32(%rdi), %xmm5
	movdqu	48(%rdi), %xmm6
	addq	$64, %rdi
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6

	decq	%rcx
	jz	.Loneshot_last_full

	.p2align 4
.Loneshot_loop:
	SHA256_COMPRESS_AND_PRELOAD %rdi
	decq	%rcx
	jnz	.Loneshot_loop

.Loneshot_last_full:
	SHA256_COMPRESS_BLOCK

	/* Fast zero-stack path when len is an exact multiple of 64 (e.g. 64B, 16K, 64K, 1M). */
	testl	%esi, %esi
	jnz	.Loneshot_tail

	movdqa	.Lsha_pad0(%rip), %xmm3	/* [0x80000000, 0, 0, 0] */
	pxor	%xmm4, %xmm4
	pxor	%xmm5, %xmm5
	movq	%r8, %rcx
	rorq	$32, %rcx		/* [hi32(bits), lo32(bits)] in LE -> lanes 2, 3 */
	movq	%rcx, %xmm6
	pslldq	$8, %xmm6
	SHA256_COMPRESS_PAD_BLOCK
	jmp	.Loneshot_store

.Loneshot_tail:
	/* Allocate 128-byte scratch buffer on stack (16-byte aligned). */
	subq	$136, %rsp
	pxor	%xmm0, %xmm0
	movdqa	%xmm0, 0(%rsp)
	movdqa	%xmm0, 16(%rsp)
	movdqa	%xmm0, 32(%rsp)
	movdqa	%xmm0, 48(%rsp)
	cmpl	$56, %esi
	jb	.Loneshot_copy
	movdqa	%xmm0, 64(%rsp)
	movdqa	%xmm0, 80(%rsp)
	movdqa	%xmm0, 96(%rsp)
	movdqa	%xmm0, 112(%rsp)

.Loneshot_copy:
	/* Copy %esi (0..63) remaining bytes from %rdi to %rsp. */
	movl	%esi, %ecx
	xorl	%r9d, %r9d
	cmpl	$32, %ecx
	jb	.Loneshot_c16
	movdqu	0(%rdi), %xmm3
	movdqu	16(%rdi), %xmm4
	movdqu	%xmm3, 0(%rsp)
	movdqu	%xmm4, 16(%rsp)
	addl	$32, %r9d
	subl	$32, %ecx
.Loneshot_c16:
	cmpl	$16, %ecx
	jb	.Loneshot_c8
	movdqu	(%rdi,%r9), %xmm3
	movdqu	%xmm3, (%rsp,%r9)
	addl	$16, %r9d
	subl	$16, %ecx
.Loneshot_c8:
	cmpl	$8, %ecx
	jb	.Loneshot_c4
	movq	(%rdi,%r9), %r10
	movq	%r10, (%rsp,%r9)
	addl	$8, %r9d
	subl	$8, %ecx
.Loneshot_c4:
	cmpl	$4, %ecx
	jb	.Loneshot_c1
	movl	(%rdi,%r9), %r10d
	movl	%r10d, (%rsp,%r9)
	addl	$4, %r9d
	subl	$4, %ecx
.Loneshot_c1:
	testl	%ecx, %ecx
	jz	.Loneshot_pad
.Loneshot_c1_loop:
	movzbl	(%rdi,%r9), %r10d
	movb	%r10b, (%rsp,%r9)
	incl	%r9d
	decl	%ecx
	jnz	.Loneshot_c1_loop

.Loneshot_pad:
	movb	$0x80, (%rsp,%rsi)
	bswapq	%r8
	cmpl	$56, %esi
	jae	.Loneshot_two_blocks

	movq	%r8, 56(%rsp)
	movdqa	0(%rsp), %xmm3
	movdqa	16(%rsp), %xmm4
	movdqa	32(%rsp), %xmm5
	movdqa	48(%rsp), %xmm6
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6
	SHA256_COMPRESS_BLOCK
	addq	$136, %rsp
	jmp	.Loneshot_store

.Loneshot_two_blocks:
	movq	%r8, 120(%rsp)
	movdqa	0(%rsp), %xmm3
	movdqa	16(%rsp), %xmm4
	movdqa	32(%rsp), %xmm5
	movdqa	48(%rsp), %xmm6
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6
	SHA256_COMPRESS_BLOCK

	movdqa	64(%rsp), %xmm3
	movdqa	80(%rsp), %xmm4
	movdqa	96(%rsp), %xmm5
	movdqa	112(%rsp), %xmm6
	pshufb	%xmm8, %xmm3
	pshufb	%xmm8, %xmm4
	pshufb	%xmm8, %xmm5
	pshufb	%xmm8, %xmm6
	SHA256_COMPRESS_BLOCK
	addq	$136, %rsp

.Loneshot_store:
	pshufd	$0x1b, %xmm1, %xmm7	/* [a, b, e, f] */
	pshufd	$0xb1, %xmm2, %xmm2	/* [g, h, c, d] */
	movdqa	%xmm7, %xmm1
	pblendw	$0xf0, %xmm2, %xmm1	/* [a, b, c, d] */
	palignr	$8, %xmm7, %xmm2	/* [e, f, g, h] */
	pshufb	%xmm8, %xmm1
	pshufb	%xmm8, %xmm2
	movdqu	%xmm1, 0(%rdx)
	movdqu	%xmm2, 16(%rdx)
	ret
.size hw_sha256_shani_oneshot_asm, .-hw_sha256_shani_oneshot_asm

.section .rodata
.p2align 4
.Lsha_bswap:
	.byte 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12
.Lsha_iv0:
	.long 0x9b05688c, 0x510e527f, 0xbb67ae85, 0x6a09e667
.Lsha_iv1:
	.long 0x5be0cd19, 0x1f83d9ab, 0xa54ff53a, 0x3c6ef372
.Lsha_pad0:
	.long 0x80000000, 0, 0, 0

.p2align 6
.Lsha_k:
	.long 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5
	.long 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
	.long 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3
	.long 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
	.long 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc
	.long 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
	.long 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7
	.long 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
	.long 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13
	.long 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
	.long 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3
	.long 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
	.long 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5
	.long 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
	.long 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208
	.long 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2

#endif

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
