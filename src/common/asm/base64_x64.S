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
	cmpq		$112, %rsi		/* 96 + 16 safe unmasked read slack */
	jb		.Lb64_512_check48u
	vmovdqu64	0(%rdi), %zmm0
	vmovdqu64	48(%rdi), %zmm1
	vpermb		%zmm0, %zmm4, %zmm0
	vpermb		%zmm1, %zmm4, %zmm1
	vpmultishiftqb	%zmm0, %zmm6, %zmm0
	vpmultishiftqb	%zmm1, %zmm6, %zmm1
	vpermb		%zmm5, %zmm0, %zmm0
	vpermb		%zmm5, %zmm1, %zmm1
	vmovdqu64	%zmm0, 0(%rdx)
	vmovdqu64	%zmm1, 64(%rdx)
	addq		$96, %rdi
	addq		$128, %rdx
	subq		$96, %rsi

.Lb64_512_check48u:
	cmpq		$64, %rsi
	jb		.Lb64_512_tail48
	vmovdqu64	0(%rdi), %zmm0
	vpermb		%zmm0, %zmm4, %zmm0
	vpmultishiftqb	%zmm0, %zmm6, %zmm0
	vpermb		%zmm5, %zmm0, %zmm0
	vmovdqu64	%zmm0, 0(%rdx)
	addq		$48, %rdi
	addq		$64, %rdx
	subq		$48, %rsi
	cmpq		$64, %rsi
	jae		.Lb64_512_check48u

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
	vmovdqa64	.Lb64_bw_one(%rip), %zmm12

	cmpq		$196, %rsi		/* 4 * 48 + 4 safe 16B read slack */
	jb		.Lb64_bw_check48

	.p2align 5
.Lb64_bw_loop192:
	vmovdqu		0(%rdi), %xmm0
	vinserti32x4	$1, 12(%rdi), %zmm0, %zmm0
	vinserti32x4	$2, 24(%rdi), %zmm0, %zmm0
	vinserti32x4	$3, 36(%rdi), %zmm0, %zmm0
	vmovdqu		48(%rdi), %xmm13
	vinserti32x4	$1, 60(%rdi), %zmm13, %zmm13
	vinserti32x4	$2, 72(%rdi), %zmm13, %zmm13
	vinserti32x4	$3, 84(%rdi), %zmm13, %zmm13
	vmovdqu		96(%rdi), %xmm14
	vinserti32x4	$1, 108(%rdi), %zmm14, %zmm16
	vinserti32x4	$2, 120(%rdi), %zmm16, %zmm16
	vinserti32x4	$3, 132(%rdi), %zmm16, %zmm16
	vmovdqu		144(%rdi), %xmm15
	vinserti32x4	$1, 156(%rdi), %zmm15, %zmm19
	vinserti32x4	$2, 168(%rdi), %zmm19, %zmm19
	vinserti32x4	$3, 180(%rdi), %zmm19, %zmm19

	vpshufb		%zmm4, %zmm0, %zmm0
	vpshufb		%zmm4, %zmm13, %zmm13
	vpshufb		%zmm4, %zmm16, %zmm16
	vpshufb		%zmm4, %zmm19, %zmm19

	vpandd		%zmm5, %zmm0, %zmm1
	vpandd		%zmm7, %zmm0, %zmm2
	vpandd		%zmm5, %zmm13, %zmm14
	vpandd		%zmm7, %zmm13, %zmm15
	vpandd		%zmm5, %zmm16, %zmm17
	vpandd		%zmm7, %zmm16, %zmm18
	vpandd		%zmm5, %zmm19, %zmm20
	vpandd		%zmm7, %zmm19, %zmm21

	vpmulhuw	%zmm6, %zmm1, %zmm1
	vpmullw		%zmm8, %zmm2, %zmm2
	vpmulhuw	%zmm6, %zmm14, %zmm14
	vpmullw		%zmm8, %zmm15, %zmm15
	vpmulhuw	%zmm6, %zmm17, %zmm17
	vpmullw		%zmm8, %zmm18, %zmm18
	vpmulhuw	%zmm6, %zmm20, %zmm20
	vpmullw		%zmm8, %zmm21, %zmm21

	vpord		%zmm2, %zmm1, %zmm1
	vpord		%zmm15, %zmm14, %zmm14
	vpord		%zmm18, %zmm17, %zmm17
	vpord		%zmm21, %zmm20, %zmm20

	vpsubusb	%zmm9, %zmm1, %zmm0
	vpsubusb	%zmm9, %zmm14, %zmm13
	vpsubusb	%zmm9, %zmm17, %zmm16
	vpsubusb	%zmm9, %zmm20, %zmm19

	vpcmpgtb	%zmm10, %zmm1, %k1
	vpcmpgtb	%zmm10, %zmm14, %k2
	vpcmpgtb	%zmm10, %zmm17, %k3
	vpcmpgtb	%zmm10, %zmm20, %k4

	vpaddb		%zmm12, %zmm0, %zmm0{%k1}
	vpaddb		%zmm12, %zmm13, %zmm13{%k2}
	vpaddb		%zmm12, %zmm16, %zmm16{%k3}
	vpaddb		%zmm12, %zmm19, %zmm19{%k4}

	vpshufb		%zmm0, %zmm11, %zmm0
	vpshufb		%zmm13, %zmm11, %zmm13
	vpshufb		%zmm16, %zmm11, %zmm16
	vpshufb		%zmm19, %zmm11, %zmm19

	vpaddb		%zmm0, %zmm1, %zmm1
	vpaddb		%zmm13, %zmm14, %zmm14
	vpaddb		%zmm16, %zmm17, %zmm17
	vpaddb		%zmm19, %zmm20, %zmm20

	vmovdqu64	%zmm1, 0(%rdx)
	vmovdqu64	%zmm14, 64(%rdx)
	vmovdqu64	%zmm17, 128(%rdx)
	vmovdqu64	%zmm20, 192(%rdx)

	addq		$192, %rdi
	addq		$256, %rdx
	subq		$192, %rsi
	cmpq		$196, %rsi
	jae		.Lb64_bw_loop192

.Lb64_bw_check48:
	cmpq		$52, %rsi
	jb		.Lb64_bw_done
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
	vpaddb		%zmm12, %zmm0, %zmm0{%k1}
	vpshufb		%zmm0, %zmm11, %zmm0
	vpaddb		%zmm0, %zmm1, %zmm1

	vmovdqu64	%zmm1, 0(%rdx)

	addq		$48, %rdi
	addq		$64, %rdx
	subq		$48, %rsi
	cmpq		$52, %rsi
	jae		.Lb64_bw_loop

.Lb64_bw_done:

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

	cmpq	$52, %rsi		/* 2 * 24 + 4 safe 16B read slack */
	jb	.Lb64_256_check24

	.p2align 5
.Lb64_256_loop48:
	vmovdqu		0(%rdi), %xmm0
	vinserti128	$1, 12(%rdi), %ymm0, %ymm0
	vmovdqu		24(%rdi), %xmm3
	vinserti128	$1, 36(%rdi), %ymm3, %ymm3
	vpshufb		%ymm4, %ymm0, %ymm0
	vpshufb		%ymm4, %ymm3, %ymm3

	vpand		%ymm5, %ymm0, %ymm1
	vpand		%ymm7, %ymm0, %ymm2
	vpand		%ymm5, %ymm3, %ymm12
	vpand		%ymm7, %ymm3, %ymm13
	vpmulhuw	%ymm6, %ymm1, %ymm1
	vpmullw		%ymm8, %ymm2, %ymm2
	vpmulhuw	%ymm6, %ymm12, %ymm12
	vpmullw		%ymm8, %ymm13, %ymm13
	vpor		%ymm2, %ymm1, %ymm1
	vpor		%ymm13, %ymm12, %ymm12

	vpsubusb	%ymm9, %ymm1, %ymm0
	vpcmpgtb	%ymm10, %ymm1, %ymm2
	vpsubusb	%ymm9, %ymm12, %ymm3
	vpcmpgtb	%ymm10, %ymm12, %ymm13
	vpsubb		%ymm2, %ymm0, %ymm0
	vpsubb		%ymm13, %ymm3, %ymm3
	vpshufb		%ymm0, %ymm11, %ymm0
	vpshufb		%ymm3, %ymm11, %ymm3
	vpaddb		%ymm0, %ymm1, %ymm1
	vpaddb		%ymm3, %ymm12, %ymm12

	vmovdqu		%ymm1, 0(%rdx)
	vmovdqu		%ymm12, 32(%rdx)

	addq		$48, %rdi
	addq		$64, %rdx
	subq		$48, %rsi
	cmpq		$52, %rsi
	jae		.Lb64_256_loop48

.Lb64_256_check24:
	cmpq	$28, %rsi
	jb	.Lb64_256_done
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

.Lb64_256_done:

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

	vmovdqa64	.Lb64d_vbmi_lut0(%rip), %zmm4
	vmovdqa64	.Lb64d_vbmi_lut1(%rip), %zmm5
	vmovdqa64	.Lb64d_vbmi_pack(%rip), %zmm6
	vmovdqa64	.Lb64d_mul1(%rip), %zmm7	/* 0x01400140 */
	vmovdqa64	.Lb64d_mul2(%rip), %zmm8	/* 0x00011000 */

	cmpq		$256, %rsi
	jb		.Lb64d_512_check128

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
	/* Full unmasked 64B store on interior iterations (rsi >= 284 guarantees >= 21B slack). */
	cmpq		$512, %rsi
	jb		.Lb64d_512_store_tail
	vmovdqu64	%zmm17, 144(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi
	jmp		.Lb64d_512_loop256
.Lb64d_512_store_tail:
	cmpq		$284, %rsi
	jb		.Lb64d_512_store_last
	vmovdqu64	%zmm17, 144(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi
	jmp		.Lb64d_512_check128
.Lb64d_512_store_last:
	vmovdqu64	%ymm17, 144(%rdx)
	vextracti32x4	$2, %zmm17, %xmm17
	vmovdqu64	%xmm17, 176(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi

.Lb64d_512_check128:
	cmpq		$128, %rsi
	jb		.Lb64d_512_loop64
	vmovdqu64	0(%rdi), %zmm0
	vmovdqu64	64(%rdi), %zmm10
	vmovdqa64	%zmm0, %zmm1
	vmovdqa64	%zmm10, %zmm11
	vpermi2b	%zmm5, %zmm4, %zmm1
	vpermi2b	%zmm5, %zmm4, %zmm11
	vpternlogd	$0xfe, %zmm1, %zmm10, %zmm0
	vpord		%zmm11, %zmm0, %zmm0
	vpmovb2m	%zmm0, %k2
	kortestq	%k2, %k2
	jnz		.Lb64d_512_done

	vpmaddubsw	%zmm7, %zmm1, %zmm1
	vpmaddubsw	%zmm7, %zmm11, %zmm11
	vpmaddwd	%zmm8, %zmm1, %zmm1
	vpmaddwd	%zmm8, %zmm11, %zmm11
	vpermb		%zmm1, %zmm6, %zmm1
	vpermb		%zmm11, %zmm6, %zmm11

	vmovdqu64	%zmm1, 0(%rdx)
	vmovdqu		%ymm11, 48(%rdx)
	vextracti32x4	$2, %zmm11, %xmm11
	vmovdqu		%xmm11, 80(%rdx)

	addq		$128, %rdi
	addq		$96, %rdx
	subq		$128, %rsi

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
	vmovdqu		%ymm1, 0(%rdx)
	vextracti32x4	$2, %zmm1, %xmm1
	vmovdqu		%xmm1, 32(%rdx)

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
	vmovdqa64	.Lb64d_bw_dpack(%rip), %zmm13

	cmpq		$256, %rsi
	jb		.Lb64d_bw_check64

	.p2align 5
.Lb64d_bw_loop256:
	vmovdqu64	0(%rdi), %zmm0
	vmovdqu64	64(%rdi), %zmm14
	vmovdqu64	128(%rdi), %zmm18
	vmovdqu64	192(%rdi), %zmm22

	vpsrlw		$4, %zmm0, %zmm1
	vpsrlw		$4, %zmm14, %zmm15
	vpsrlw		$4, %zmm18, %zmm19
	vpsrlw		$4, %zmm22, %zmm23

	vpandd		%zmm9, %zmm1, %zmm1
	vpandd		%zmm9, %zmm15, %zmm15
	vpandd		%zmm9, %zmm19, %zmm19
	vpandd		%zmm9, %zmm23, %zmm23
	/* Mula uses vptestmb ((lut_hi & lut_lo) != 0 => invalid), so lo MUST mask off bit 7. */
	vpandd		%zmm9, %zmm0, %zmm2
	vpandd		%zmm9, %zmm14, %zmm16
	vpandd		%zmm9, %zmm18, %zmm20
	vpandd		%zmm9, %zmm22, %zmm24

	vpshufb		%zmm2, %zmm4, %zmm2
	vpshufb		%zmm1, %zmm5, %zmm3
	vpshufb		%zmm16, %zmm4, %zmm16
	vpshufb		%zmm15, %zmm5, %zmm17
	vpshufb		%zmm20, %zmm4, %zmm20
	vpshufb		%zmm19, %zmm5, %zmm21
	vpshufb		%zmm24, %zmm4, %zmm24
	vpshufb		%zmm23, %zmm5, %zmm25

	vptestmb	%zmm3, %zmm2, %k1
	vptestmb	%zmm17, %zmm16, %k2
	vptestmb	%zmm21, %zmm20, %k3
	vptestmb	%zmm25, %zmm24, %k4
	korq		%k2, %k1, %k1
	korq		%k4, %k3, %k3
	kortestq	%k3, %k1
	jnz		.Lb64d_bw_done

	vpcmpeqb	%zmm10, %zmm0, %k1
	vpcmpeqb	%zmm10, %zmm14, %k2
	vpcmpeqb	%zmm10, %zmm18, %k3
	vpcmpeqb	%zmm10, %zmm22, %k4
	vpaddb		%zmm12, %zmm1, %zmm1{%k1}
	vpaddb		%zmm12, %zmm15, %zmm15{%k2}
	vpaddb		%zmm12, %zmm19, %zmm19{%k3}
	vpaddb		%zmm12, %zmm23, %zmm23{%k4}

	vpshufb		%zmm1, %zmm6, %zmm1
	vpshufb		%zmm15, %zmm6, %zmm15
	vpshufb		%zmm19, %zmm6, %zmm19
	vpshufb		%zmm23, %zmm6, %zmm23

	vpaddb		%zmm1, %zmm0, %zmm0
	vpaddb		%zmm15, %zmm14, %zmm14
	vpaddb		%zmm19, %zmm18, %zmm18
	vpaddb		%zmm23, %zmm22, %zmm22

	vpmaddubsw	%zmm7, %zmm0, %zmm0
	vpmaddubsw	%zmm7, %zmm14, %zmm14
	vpmaddubsw	%zmm7, %zmm18, %zmm18
	vpmaddubsw	%zmm7, %zmm22, %zmm22

	vpmaddwd	%zmm8, %zmm0, %zmm0
	vpmaddwd	%zmm8, %zmm14, %zmm14
	vpmaddwd	%zmm8, %zmm18, %zmm18
	vpmaddwd	%zmm8, %zmm22, %zmm22

	vpshufb		%zmm11, %zmm0, %zmm0
	vpshufb		%zmm11, %zmm14, %zmm14
	vpshufb		%zmm11, %zmm18, %zmm18
	vpshufb		%zmm11, %zmm22, %zmm22

	vpermd		%zmm0, %zmm13, %zmm0
	vpermd		%zmm14, %zmm13, %zmm14
	vpermd		%zmm18, %zmm13, %zmm18
	vpermd		%zmm22, %zmm13, %zmm22

	vmovdqu64	%zmm0, 0(%rdx)
	vmovdqu64	%zmm14, 48(%rdx)
	vmovdqu64	%zmm18, 96(%rdx)
	cmpq		$512, %rsi
	jb		.Lb64d_bw_store_tail
	vmovdqu64	%zmm22, 144(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi
	jmp		.Lb64d_bw_loop256
.Lb64d_bw_store_tail:
	cmpq		$284, %rsi
	jb		.Lb64d_bw_store_last
	vmovdqu64	%zmm22, 144(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi
	jmp		.Lb64d_bw_check64
.Lb64d_bw_store_last:
	vmovdqu64	%ymm22, 144(%rdx)
	vextracti32x4	$2, %zmm22, %xmm22
	vmovdqu64	%xmm22, 176(%rdx)
	addq		$256, %rdi
	addq		$192, %rdx
	subq		$256, %rsi

.Lb64d_bw_check64:
	cmpq		$64, %rsi
	jb		.Lb64d_bw_done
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
	vpermd		%zmm0, %zmm13, %zmm0

	vmovdqu		%ymm0, 0(%rdx)
	vextracti32x4	$2, %zmm0, %xmm0
	vmovdqu		%xmm0, 32(%rdx)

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

	cmpq	$64, %rsi
	jb	.Lb64d_256_check32

	.p2align 5
.Lb64d_256_loop64:
	vmovdqu		0(%rdi), %ymm0
	vmovdqu		32(%rdi), %ymm12
	vpsrlw		$4, %ymm0, %ymm1
	vpsrlw		$4, %ymm12, %ymm13
	vpand		%ymm9, %ymm1, %ymm1
	vpand		%ymm9, %ymm13, %ymm13

	/* Note: lut_lo needs & 0x0f only because bits 4..6 don't hurt, wait:
	 * on AVX2 vpshufb zeroes output if bit 7 is set, and bit 7 is INVALID (0x10 bit in lut_hi)!
	 * Wait: verify in lut_lo: 0x00 in vpshufb & lut_hi == 0, whereas vptest checks (a & b) != 0!
	 * SO AVX2 Mula MUST keep vpand 0x0f for lo because 0 & lut_hi == 0 would look VALID! */
	vpand		%ymm9, %ymm0, %ymm2
	vpand		%ymm9, %ymm12, %ymm14
	vpshufb		%ymm2, %ymm4, %ymm2
	vpshufb		%ymm1, %ymm5, %ymm3
	vpshufb		%ymm14, %ymm4, %ymm14
	vpshufb		%ymm13, %ymm5, %ymm15
	vpand		%ymm3, %ymm2, %ymm2
	vpand		%ymm15, %ymm14, %ymm14
	vpor		%ymm14, %ymm2, %ymm2
	vptest		%ymm2, %ymm2
	jnz		.Lb64d_256_done

	vpcmpeqb	%ymm10, %ymm0, %ymm2
	vpcmpeqb	%ymm10, %ymm12, %ymm14
	vpaddb		%ymm2, %ymm1, %ymm1
	vpaddb		%ymm14, %ymm13, %ymm13
	vpshufb		%ymm1, %ymm6, %ymm1
	vpshufb		%ymm13, %ymm6, %ymm13
	vpaddb		%ymm1, %ymm0, %ymm0
	vpaddb		%ymm13, %ymm12, %ymm12

	vpmaddubsw	%ymm7, %ymm0, %ymm0
	vpmaddubsw	%ymm7, %ymm12, %ymm12
	vpmaddwd	%ymm8, %ymm0, %ymm0
	vpmaddwd	%ymm8, %ymm12, %ymm12
	vpshufb		%ymm11, %ymm0, %ymm0
	vpshufb		%ymm11, %ymm12, %ymm12

	vextracti128	$1, %ymm0, %xmm1
	vextracti128	$1, %ymm12, %xmm13
	vmovq		%xmm0, 0(%rdx)
	vpextrd		$2, %xmm0, 8(%rdx)
	vmovq		%xmm1, 12(%rdx)
	vpextrd		$2, %xmm1, 20(%rdx)
	vmovq		%xmm12, 24(%rdx)
	vpextrd		$2, %xmm12, 32(%rdx)
	vmovq		%xmm13, 36(%rdx)
	vpextrd		$2, %xmm13, 44(%rdx)

	addq		$64, %rdi
	addq		$48, %rdx
	subq		$64, %rsi
	cmpq		$64, %rsi
	jae		.Lb64d_256_loop64

.Lb64d_256_check32:
	cmpq	$32, %rsi
	jb	.Lb64d_256_done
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
	.p2align 6
.Lb64d_bw_dpack:
	.long  0,  1,  2,  4,  5,  6,  8,  9, 10, 12, 13, 14,  0,  0,  0,  0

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
