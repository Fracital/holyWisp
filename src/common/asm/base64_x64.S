/*
 * src/common/asm/base64_x64.S - AVX-512 VBMI, AVX-512BW, and AVX2 Base64 encode/decode kernels (SysV x86-64).
 *
 * Exports:
 *   size_t hw_base64_encode_avx512vbmi_asm(const uint8_t *in, size_t len, char *out);
 *   size_t hw_base64_encode_avx512bw_asm(const uint8_t *in, size_t len, char *out);
 *   size_t hw_base64_encode_avx2_asm(const uint8_t *in, size_t len, char *out);
 *   size_t hw_base64_decode_avx512vbmi_asm(const char *in, size_t len, uint8_t *out);
 *   size_t hw_base64_decode_avx512bw_asm(const char *in, size_t len, uint8_t *out);
 *   size_t hw_base64_decode_avx2_asm(const char *in, size_t len, uint8_t *out);
 *
 * Encode returns the number of INPUT bytes consumed (multiple of 3); caller encodes tail + '\0'.
 * Decode processes non-padded input chunks and returns the number of INPUT chars consumed
 * (multiple of 4), stopping cleanly before any invalid byte or tail so the caller performs
 * strict RFC 4648 validation/padding on the remainder.
 * Never reads before `in` or past `in + len`, and never writes past decoded output capacity.
 */
#if defined(__x86_64__) && defined(__ELF__) && !defined(HW_NO_ASM)

	.text

/* --------------------------------------------------------------------------
 * size_t hw_base64_encode_avx512vbmi_asm(const uint8_t *in, size_t len, char *out)
 *   %rdi = in, %rsi = len, %rdx = out
 * Uses vpermb + vpmultishiftqb + vpermb (3 ALU ops per 48B -> 64B block, 4x unrolled
 * to 192B -> 256B/iter). Masked vmovdqu64 (k1=0x3f) handles the final 48..63B block
 * with zero overread.
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_encode_avx512vbmi_asm
	.type hw_base64_encode_avx512vbmi_asm, @function
hw_base64_encode_avx512vbmi_asm:
	cmpq	$48, %rsi
	jb	.Lb64_512_zero

	movq		%rdi, %r8
	vmovdqa64	.Lb64_vbmi_ms_shuf(%rip), %zmm4
	vmovdqa64	.Lb64_vbmi_lut(%rip), %zmm5
	movabsq		$0x00060c12181e242a, %rax
	vpbroadcastq	%rax, %zmm6

	cmpq		$208, %rsi		/* 192 + 16 safe unmasked read slack */
	jb		.Lb64_512_check64

	.p2align 5
.Lb64_512_loop192:
	vmovdqu64	0(%rdi), %zmm0
	vmovdqu64	48(%rdi), %zmm1
	vmovdqu64	96(%rdi), %zmm2
	vmovdqu64	144(%rdi), %zmm3

	vpermb		%zmm0, %zmm4, %zmm0
	vpermb		%zmm1, %zmm4, %zmm1
	vpermb		%zmm2, %zmm4, %zmm2
	vpermb		%zmm3, %zmm4, %zmm3

	vpmultishiftqb	%zmm0, %zmm6, %zmm0
	vpmultishiftqb	%zmm1, %zmm6, %zmm1
	vpmultishiftqb	%zmm2, %zmm6, %zmm2
	vpmultishiftqb	%zmm3, %zmm6, %zmm3

	vpermb		%zmm5, %zmm0, %zmm0
	vpermb		%zmm5, %zmm1, %zmm1
	vpermb		%zmm5, %zmm2, %zmm2
	vpermb		%zmm5, %zmm3, %zmm3

	vmovdqu64	%zmm0, 0(%rdx)
	vmovdqu64	%zmm1, 64(%rdx)
	vmovdqu64	%zmm2, 128(%rdx)
	vmovdqu64	%zmm3, 192(%rdx)

	addq		$192, %rdi
	addq		$256, %rdx
	subq		$192, %rsi
	cmpq		$208, %rsi
	jae		.Lb64_512_loop192

.Lb64_512_check64:
	cmpq		$64, %rsi
	jb		.Lb64_512_tail48
	.p2align 5
.Lb64_512_loop48u:
	vmovdqu64	0(%rdi), %zmm0
	vpermb		%zmm0, %zmm4, %zmm0
	vpmultishiftqb	%zmm0, %zmm6, %zmm0
	vpermb		%zmm5, %zmm0, %zmm0
	vmovdqu64	%zmm0, 0(%rdx)
	addq		$48, %rdi
	addq		$64, %rdx
	subq		$48, %rsi
	cmpq		$64, %rsi
	jae		.Lb64_512_loop48u

.Lb64_512_tail48:
	cmpq		$48, %rsi
	jb		.Lb64_512_done
	movl		$0x3f, %eax
	kmovd		%eax, %k1
	vmovdqu64	0(%rdi), %zmm0{%k1}{z}
	vpermb		%zmm0, %zmm4, %zmm0
	vpmultishiftqb	%zmm0, %zmm6, %zmm0
	vpermb		%zmm5, %zmm0, %zmm0
	vmovdqu64	%zmm0, 0(%rdx)
	addq		$48, %rdi

.Lb64_512_done:
	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64_512_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_encode_avx512vbmi_asm, .-hw_base64_encode_avx512vbmi_asm

/* --------------------------------------------------------------------------
 * size_t hw_base64_encode_avx512bw_asm(const uint8_t *in, size_t len, char *out)
 *   %rdi = in, %rsi = len, %rdx = out
 * AVX-512F+BW+VL fallback (no VBMI): 48B -> 64B using four 16-byte loads into
 * 128-bit lanes (requires len >= 52 for unmasked 16-byte read slack).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_encode_avx512bw_asm
	.type hw_base64_encode_avx512bw_asm, @function
hw_base64_encode_avx512bw_asm:
	cmpq	$52, %rsi
	jb	.Lb64_bw_zero

	movq		%rdi, %r8
	vmovdqa64	.Lb64_bw_shuf(%rip), %zmm4
	vmovdqa64	.Lb64_m0_mask(%rip), %zmm5
	vmovdqa64	.Lb64_m0_mul(%rip), %zmm6
	vmovdqa64	.Lb64_m1_mask(%rip), %zmm7
	vmovdqa64	.Lb64_m1_mul(%rip), %zmm8
	vmovdqa64	.Lb64_bw_c51(%rip), %zmm9
	vmovdqa64	.Lb64_bw_c25(%rip), %zmm10
	vmovdqa64	.Lb64_bw_lut(%rip), %zmm11

	.p2align 5
.Lb64_bw_loop:
	vmovdqu		0(%rdi), %xmm0
	vinserti32x4	$1, 12(%rdi), %zmm0, %zmm0
	vinserti32x4	$2, 24(%rdi), %zmm0, %zmm0
	vinserti32x4	$3, 36(%rdi), %zmm0, %zmm0
	vpshufb		%zmm4, %zmm0, %zmm0

	vpandd		%zmm5, %zmm0, %zmm1
	vpandd		%zmm7, %zmm0, %zmm2
	vpmulhuw	%zmm6, %zmm1, %zmm1
	vpmullw		%zmm8, %zmm2, %zmm2
	vpord		%zmm2, %zmm1, %zmm1

	vpsubusb	%zmm9, %zmm1, %zmm0
	vpcmpgtb	%zmm10, %zmm1, %k1
	vpaddb		.Lb64_bw_one(%rip), %zmm0, %zmm0{%k1}
	vpshufb		%zmm0, %zmm11, %zmm0
	vpaddb		%zmm0, %zmm1, %zmm1

	vmovdqu64	%zmm1, 0(%rdx)

	addq		$48, %rdi
	addq		$64, %rdx
	subq		$48, %rsi
	cmpq		$52, %rsi
	jae		.Lb64_bw_loop

	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64_bw_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_encode_avx512bw_asm, .-hw_base64_encode_avx512bw_asm

/* --------------------------------------------------------------------------
 * size_t hw_base64_encode_avx2_asm(const uint8_t *in, size_t len, char *out)
 *   %rdi = in, %rsi = len, %rdx = out
 * Encodes 24 input bytes -> 32 ASCII output bytes per YMM iteration (len >= 28).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_encode_avx2_asm
	.type hw_base64_encode_avx2_asm, @function
hw_base64_encode_avx2_asm:
	cmpq	$28, %rsi
	jb	.Lb64_256_zero

	movq	%rdi, %r8
	vmovdqa	.Lb64_avx2_shuf(%rip), %ymm4
	vmovdqa	.Lb64_m0_mask(%rip), %ymm5
	vmovdqa	.Lb64_m0_mul(%rip), %ymm6
	vmovdqa	.Lb64_m1_mask(%rip), %ymm7
	vmovdqa	.Lb64_m1_mul(%rip), %ymm8
	vmovdqa	.Lb64_avx2_c51(%rip), %ymm9
	vmovdqa	.Lb64_avx2_c25(%rip), %ymm10
	vmovdqa	.Lb64_avx2_lut(%rip), %ymm11

	.p2align 5
.Lb64_256_loop:
	vmovdqu		0(%rdi), %xmm0
	vinserti128	$1, 12(%rdi), %ymm0, %ymm0
	vpshufb		%ymm4, %ymm0, %ymm0

	vpand		%ymm5, %ymm0, %ymm1
	vpand		%ymm7, %ymm0, %ymm2
	vpmulhuw	%ymm6, %ymm1, %ymm1
	vpmullw		%ymm8, %ymm2, %ymm2
	vpor		%ymm2, %ymm1, %ymm1

	vpsubusb	%ymm9, %ymm1, %ymm0
	vpcmpgtb	%ymm10, %ymm1, %ymm2
	vpsubb		%ymm2, %ymm0, %ymm0
	vpshufb		%ymm0, %ymm11, %ymm0
	vpaddb		%ymm0, %ymm1, %ymm1

	vmovdqu		%ymm1, 0(%rdx)

	addq		$24, %rdi
	addq		$32, %rdx
	subq		$24, %rsi
	cmpq		$28, %rsi
	jae		.Lb64_256_loop

	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64_256_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_encode_avx2_asm, .-hw_base64_encode_avx2_asm

/* --------------------------------------------------------------------------
 * size_t hw_base64_decode_avx512vbmi_asm(const char *in, size_t len, uint8_t *out)
 *   %rdi = in, %rsi = len (caller passes non-padded prefix length), %rdx = out
 * 4x unrolled 64B -> 48B (256 chars -> 192 bytes/iter) with single error check
 * per 256 bytes via vpermi2b + vpternlogd + vpmovb2m + kortestq.
 * Uses masked 48-byte store on the final chunk so out is never overwritten.
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_decode_avx512vbmi_asm
	.type hw_base64_decode_avx512vbmi_asm, @function
hw_base64_decode_avx512vbmi_asm:
	cmpq	$64, %rsi
	jb	.Lb64d_512_zero

	movq		%rdi, %r8
	movabsq		$0x0000ffffffffffff, %rax
	kmovq		%rax, %k1		/* 48-byte store mask */

	vmovdqa64	.Lb64d_vbmi_lut0(%rip), %zmm4
	vmovdqa64	.Lb64d_vbmi_lut1(%rip), %zmm5
	vmovdqa64	.Lb64d_vbmi_pack(%rip), %zmm6
	vmovdqa64	.Lb64d_mul1(%rip), %zmm7	/* 0x01400140 */
	vmovdqa64	.Lb64d_mul2(%rip), %zmm8	/* 0x00011000 */

	cmpq		$256, %rsi
	jb		.Lb64d_512_loop64

	.p2align 5
.Lb64d_512_loop256:
	vmovdqu64	0(%rdi), %zmm0
	vmovdqu64	64(%rdi), %zmm10
	vmovdqu64	128(%rdi), %zmm13
	vmovdqu64	192(%rdi), %zmm16

	vmovdqa64	%zmm0, %zmm1
	vmovdqa64	%zmm10, %zmm11
	vmovdqa64	%zmm13, %zmm14
	vmovdqa64	%zmm16, %zmm17

	vpermi2b	%zmm5, %zmm4, %zmm1
	vpermi2b	%zmm5, %zmm4, %zmm11
	vpermi2b	%zmm5, %zmm4, %zmm14
	vpermi2b	%zmm5, %zmm4, %zmm17

	/* Combine bit 7 from raw input (>= 128) and LUT output (invalid ASCII < 128) */
	vpternlogd	$0xfe, %zmm1, %zmm10, %zmm0
	vpternlogd	$0xfe, %zmm14, %zmm16, %zmm13
	vpternlogd	$0xfe, %zmm11, %zmm13, %zmm0
	vpord		%zmm17, %zmm0, %zmm0
	vpmovb2m	%zmm0, %k2
	kortestq	%k2, %k2
	jnz		.Lb64d_512_done		/* stop before chunk; caller validates/rejects */

	vpmaddubsw	%zmm7, %zmm1, %zmm1
	vpmaddubsw	%zmm7, %zmm11, %zmm11
	vpmaddubsw	%zmm7, %zmm14, %zmm14
	vpmaddubsw	%zmm7, %zmm17, %zmm17

	vpmaddwd	%zmm8, %zmm1, %zmm1
	vpmaddwd	%zmm8, %zmm11, %zmm11
	vpmaddwd	%zmm8, %zmm14, %zmm14
	vpmaddwd	%zmm8, %zmm17, %zmm17

	vpermb		%zmm1, %zmm6, %zmm1
	vpermb		%zmm11, %zmm6, %zmm11
	vpermb		%zmm14, %zmm6, %zmm14
	vpermb		%zmm17, %zmm6, %zmm17

	vmovdqu64	%zmm1, 0(%rdx)
	vmovdqu64	%zmm11, 48(%rdx)
	vmovdqu64	%zmm14, 96(%rdx)
	vmovdqu8	%zmm17, 144(%rdx){%k1}

	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi
	cmpq		$256, %rsi
	jae		.Lb64d_512_loop256

.Lb64d_512_loop64:
	cmpq		$64, %rsi
	jb		.Lb64d_512_done
	vmovdqu64	0(%rdi), %zmm0
	vmovdqa64	%zmm0, %zmm1
	vpermi2b	%zmm5, %zmm4, %zmm1
	vpord		%zmm1, %zmm0, %zmm0
	vpmovb2m	%zmm0, %k2
	kortestq	%k2, %k2
	jnz		.Lb64d_512_done

	vpmaddubsw	%zmm7, %zmm1, %zmm1
	vpmaddwd	%zmm8, %zmm1, %zmm1
	vpermb		%zmm1, %zmm6, %zmm1
	vmovdqu8	%zmm1, 0(%rdx){%k1}

	addq		$64, %rdi
	addq		$48, %rdx
	subq		$64, %rsi
	jmp		.Lb64d_512_loop64

.Lb64d_512_done:
	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64d_512_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_decode_avx512vbmi_asm, .-hw_base64_decode_avx512vbmi_asm

/* --------------------------------------------------------------------------
 * size_t hw_base64_decode_avx512bw_asm(const char *in, size_t len, uint8_t *out)
 *   %rdi = in, %rsi = len (non-padded prefix length), %rdx = out
 * AVX-512F+BW+VL fallback (no VBMI): 64 chars -> 48 bytes using Mula's 5-bit
 * nibble LUT validator and vptestmb across 64-byte ZMM lanes.
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_decode_avx512bw_asm
	.type hw_base64_decode_avx512bw_asm, @function
hw_base64_decode_avx512bw_asm:
	cmpq	$64, %rsi
	jb	.Lb64d_bw_zero

	movq		%rdi, %r8
	vmovdqa64	.Lb64d_bw_lut_lo(%rip), %zmm4
	vmovdqa64	.Lb64d_bw_lut_hi(%rip), %zmm5
	vmovdqa64	.Lb64d_bw_lut_roll(%rip), %zmm6
	vmovdqa64	.Lb64d_mul1(%rip), %zmm7
	vmovdqa64	.Lb64d_mul2(%rip), %zmm8
	vmovdqa64	.Lb64d_bw_mask0f(%rip), %zmm9
	vmovdqa64	.Lb64d_bw_c2f(%rip), %zmm10
	vmovdqa64	.Lb64d_bw_pack(%rip), %zmm11
	vmovdqa64	.Lb64d_bw_neg1(%rip), %zmm12

	.p2align 5
.Lb64d_bw_loop:
	vmovdqu64	0(%rdi), %zmm0
	vpsrlw		$4, %zmm0, %zmm1
	vpandd		%zmm9, %zmm1, %zmm1
	vpandd		%zmm9, %zmm0, %zmm2

	vpshufb		%zmm2, %zmm4, %zmm2
	vpshufb		%zmm1, %zmm5, %zmm3
	vptestmb	%zmm3, %zmm2, %k2
	kortestq	%k2, %k2
	jnz		.Lb64d_bw_done

	vpcmpeqb	%zmm10, %zmm0, %k3
	vpaddb		%zmm12, %zmm1, %zmm1{%k3}
	vpshufb		%zmm1, %zmm6, %zmm1
	vpaddb		%zmm1, %zmm0, %zmm0

	vpmaddubsw	%zmm7, %zmm0, %zmm0
	vpmaddwd	%zmm8, %zmm0, %zmm0
	vpshufb		%zmm11, %zmm0, %zmm0

	vextracti32x4	$1, %zmm0, %xmm1
	vextracti32x4	$2, %zmm0, %xmm2
	vextracti32x4	$3, %zmm0, %xmm3
	vmovq		%xmm0, 0(%rdx)
	vpextrd		$2, %xmm0, 8(%rdx)
	vmovq		%xmm1, 12(%rdx)
	vpextrd		$2, %xmm1, 20(%rdx)
	vmovq		%xmm2, 24(%rdx)
	vpextrd		$2, %xmm2, 32(%rdx)
	vmovq		%xmm3, 36(%rdx)
	vpextrd		$2, %xmm3, 44(%rdx)

	addq		$64, %rdi
	addq		$48, %rdx
	subq		$64, %rsi
	cmpq		$64, %rsi
	jae		.Lb64d_bw_loop

.Lb64d_bw_done:
	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64d_bw_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_decode_avx512bw_asm, .-hw_base64_decode_avx512bw_asm

/* --------------------------------------------------------------------------
 * size_t hw_base64_decode_avx2_asm(const char *in, size_t len, uint8_t *out)
 *   %rdi = in, %rsi = len (caller passes non-padded prefix length), %rdx = out
 * Decodes 32 chars -> 24 bytes per YMM using Mula's 5-bit nibble LUT validator.
 * Stops before any invalid byte so the caller validates/rejects accurately.
 * Stores 16 + 8 bytes safely (zero overwrite past 24 bytes).
 * -------------------------------------------------------------------------- */
	.p2align 5
	.globl hw_base64_decode_avx2_asm
	.type hw_base64_decode_avx2_asm, @function
hw_base64_decode_avx2_asm:
	cmpq	$32, %rsi
	jb	.Lb64d_256_zero

	movq	%rdi, %r8
	vmovdqa	.Lb64d_avx2_lut_lo(%rip), %ymm4
	vmovdqa	.Lb64d_avx2_lut_hi(%rip), %ymm5
	vmovdqa	.Lb64d_avx2_lut_roll(%rip), %ymm6
	vmovdqa	.Lb64d_mul1(%rip), %ymm7
	vmovdqa	.Lb64d_mul2(%rip), %ymm8
	vmovdqa	.Lb64d_avx2_mask0f(%rip), %ymm9
	vmovdqa	.Lb64d_avx2_c2f(%rip), %ymm10
	vmovdqa	.Lb64d_avx2_pack(%rip), %ymm11

	.p2align 5
.Lb64d_256_loop:
	vmovdqu		0(%rdi), %ymm0
	vpsrlw		$4, %ymm0, %ymm1
	vpand		%ymm9, %ymm1, %ymm1		/* hi = (in >> 4) & 0x0f */
	vpand		%ymm9, %ymm0, %ymm2		/* lo = in & 0x0f */

	vpshufb		%ymm2, %ymm4, %ymm2		/* lut_lo[lo] */
	vpshufb		%ymm1, %ymm5, %ymm3		/* lut_hi[hi] */
	vptest		%ymm3, %ymm2
	jnz		.Lb64d_256_done			/* invalid byte in chunk */

	vpcmpeqb	%ymm10, %ymm0, %ymm2		/* -1 iff byte == '/' */
	vpaddb		%ymm2, %ymm1, %ymm1		/* 2 -> 1 for '/' */
	vpshufb		%ymm1, %ymm6, %ymm1		/* ASCII -> 6-bit delta */
	vpaddb		%ymm1, %ymm0, %ymm0		/* 32 x 6-bit values 0..63 */

	vpmaddubsw	%ymm7, %ymm0, %ymm0
	vpmaddwd	%ymm8, %ymm0, %ymm0
	vpshufb		%ymm11, %ymm0, %ymm0		/* 12B in lane 0, 12B in lane 1 */
	vextracti128	$1, %ymm0, %xmm1
	vmovq		%xmm0, 0(%rdx)
	vpextrd		$2, %xmm0, 8(%rdx)
	vmovq		%xmm1, 12(%rdx)
	vpextrd		$2, %xmm1, 20(%rdx)

	addq		$32, %rdi
	addq		$24, %rdx
	subq		$32, %rsi
	cmpq		$32, %rsi
	jae		.Lb64d_256_loop

.Lb64d_256_done:
	movq	%rdi, %rax
	subq	%r8, %rax
	vzeroupper
	ret

.Lb64d_256_zero:
	xorl	%eax, %eax
	ret
	.size hw_base64_decode_avx2_asm, .-hw_base64_decode_avx2_asm

	.section .rodata
	.p2align 6
.Lb64_vbmi_ms_shuf:
	.byte  5,  4,  3,  2,  1,  0,  0,  0, 11, 10,  9,  8,  7,  6,  6,  6
	.byte 17, 16, 15, 14, 13, 12, 12, 12, 23, 22, 21, 20, 19, 18, 18, 18
	.byte 29, 28, 27, 26, 25, 24, 24, 24, 35, 34, 33, 32, 31, 30, 30, 30
	.byte 41, 40, 39, 38, 37, 36, 36, 36, 47, 46, 45, 44, 43, 42, 42, 42

	.p2align 6
.Lb64_bw_shuf:
	.rept 4
	.byte  1,  0,  2,  1,  4,  3,  5,  4,  7,  6,  8,  7, 10,  9, 11, 10
	.endr
.Lb64_bw_c51:
	.fill 64, 1, 51
.Lb64_bw_c25:
	.fill 64, 1, 25
.Lb64_bw_one:
	.fill 64, 1, 1
.Lb64_bw_lut:
	.rept 4
	.byte 65, 71, -4, -4, -4, -4, -4, -4, -4, -4, -4, -4, -19, -16, 0, 0
	.endr

	.p2align 6
.Lb64_vbmi_lut:
	.ascii "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

	.p2align 6
.Lb64_m0_mask:
	.rept 16
	.long 0x0fc0fc00
	.endr
.Lb64_m0_mul:
	.rept 16
	.long 0x04000040
	.endr
.Lb64_m1_mask:
	.rept 16
	.long 0x003f03f0
	.endr
.Lb64_m1_mul:
	.rept 16
	.long 0x01000010
	.endr

	.p2align 5
.Lb64_avx2_shuf:
	.byte  1,  0,  2,  1,  4,  3,  5,  4,  7,  6,  8,  7, 10,  9, 11, 10
	.byte  1,  0,  2,  1,  4,  3,  5,  4,  7,  6,  8,  7, 10,  9, 11, 10

.Lb64_avx2_c51:
	.fill 32, 1, 51
.Lb64_avx2_c25:
	.fill 32, 1, 25
.Lb64_avx2_lut:
	.byte 65, 71, -4, -4, -4, -4, -4, -4, -4, -4, -4, -4, -19, -16, 0, 0
	.byte 65, 71, -4, -4, -4, -4, -4, -4, -4, -4, -4, -4, -19, -16, 0, 0

	/* Decode LUTs (RFC 4648 standard Base64; 0x80 = invalid) */
	.p2align 6
.Lb64d_vbmi_lut0:
	.fill 43, 1, 0x80
	.byte 62				/* 43 '+' */
	.byte 0x80, 0x80, 0x80
	.byte 63				/* 47 '/' */
	.byte 52, 53, 54, 55, 56, 57, 58, 59, 60, 61	/* 48..57 '0'..'9' */
	.fill 6, 1, 0x80

	.p2align 6
.Lb64d_vbmi_lut1:
	.byte 0x80				/* 64 '@' */
	.byte  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25 /* 'A'..'Z' */
	.fill 6, 1, 0x80
	.byte 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51 /* 'a'..'z' */
	.fill 5, 1, 0x80

	.p2align 6
.Lb64d_vbmi_pack:
	.byte  2,  1,  0,  6,  5,  4, 10,  9,  8, 14, 13, 12
	.byte 18, 17, 16, 22, 21, 20, 26, 25, 24, 30, 29, 28
	.byte 34, 33, 32, 38, 37, 36, 42, 41, 40, 46, 45, 44
	.byte 50, 49, 48, 54, 53, 52, 58, 57, 56, 62, 61, 60
	.fill 16, 1, 0

	.p2align 6
.Lb64d_mul1:
	.rept 16
	.long 0x01400140
	.endr
.Lb64d_mul2:
	.rept 16
	.long 0x00011000
	.endr

	.p2align 6
.Lb64d_bw_lut_lo:
	.rept 4
	.byte 0x15, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x13, 0x1a, 0x1b, 0x1b, 0x1b, 0x1a
	.endr
.Lb64d_bw_lut_hi:
	.rept 4
	.byte 0x10, 0x10, 0x01, 0x02, 0x04, 0x08, 0x04, 0x08, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10
	.endr
.Lb64d_bw_lut_roll:
	.rept 4
	.byte 0, 16, 19, 4, -65, -65, -71, -71, 0, 0, 0, 0, 0, 0, 0, 0
	.endr
.Lb64d_bw_mask0f:
	.fill 64, 1, 0x0f
.Lb64d_bw_c2f:
	.fill 64, 1, 0x2f
.Lb64d_bw_neg1:
	.fill 64, 1, -1
.Lb64d_bw_pack:
	.rept 4
	.byte  2,  1,  0,  6,  5,  4, 10,  9,  8, 14, 13, 12, -1, -1, -1, -1
	.endr

	.p2align 5
.Lb64d_avx2_lut_lo:
	.byte 0x15, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x13, 0x1a, 0x1b, 0x1b, 0x1b, 0x1a
	.byte 0x15, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x13, 0x1a, 0x1b, 0x1b, 0x1b, 0x1a
.Lb64d_avx2_lut_hi:
	.byte 0x10, 0x10, 0x01, 0x02, 0x04, 0x08, 0x04, 0x08, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10
	.byte 0x10, 0x10, 0x01, 0x02, 0x04, 0x08, 0x04, 0x08, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10
.Lb64d_avx2_lut_roll:
	.byte 0, 16, 19, 4, -65, -65, -71, -71, 0, 0, 0, 0, 0, 0, 0, 0
	.byte 0, 16, 19, 4, -65, -65, -71, -71, 0, 0, 0, 0, 0, 0, 0, 0
.Lb64d_avx2_mask0f:
	.fill 32, 1, 0x0f
.Lb64d_avx2_c2f:
	.fill 32, 1, 0x2f
.Lb64d_avx2_pack:
	.byte  2,  1,  0,  6,  5,  4, 10,  9,  8, 14, 13, 12, -1, -1, -1, -1
	.byte  2,  1,  0,  6,  5,  4, 10,  9,  8, 14, 13, 12, -1, -1, -1, -1

#endif /* __x86_64__ && __ELF__ && !HW_NO_ASM */

#if defined(__ELF__)
	.section .note.GNU-stack,"",@progbits
#endif
