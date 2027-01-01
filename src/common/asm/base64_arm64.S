/*
 * src/common/asm/base64_arm64.S - NEON Base64 encode/decode kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 *   - Encode: hardware de-interleaving ld3 (48B) + 4-reg tbl + interleaving st4 (64B).
 *   - Decode: hardware de-interleaving ld4 (64B) + 128B tbl/tbx LUT + umaxv check + st3 (48B).
 *
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

FUNC_START SYM(hw_base64_encode_neon_asm), 4
	cmp	x1, #48
	b.lo	LSYM(b64_zero)

	mov	x3, x0			/* save start ptr */
	LOAD_ADDR x4, LSYM(b64_lut)
	ld1	{v16.16b, v17.16b, v18.16b, v19.16b}, [x4]
	movi	v20.16b, #0x3f

	.p2align 4
LSYM(b64_loop):
	ld3	{v0.16b, v1.16b, v2.16b}, [x0], #48

	ushr	v4.16b, v0.16b, #2			/* idx0 = b0 >> 2 */

	ushr	v5.16b, v1.16b, #4
	shl	v0.16b, v0.16b, #4
	orr	v5.16b, v5.16b, v0.16b
	and	v5.16b, v5.16b, v20.16b			/* idx1 = ((b0 << 4) | (b1 >> 4)) & 63 */

	ushr	v6.16b, v2.16b, #6
	shl	v1.16b, v1.16b, #2
	orr	v6.16b, v6.16b, v1.16b
	and	v6.16b, v6.16b, v20.16b			/* idx2 = ((b1 << 2) | (b2 >> 6)) & 63 */

	and	v7.16b, v2.16b, v20.16b			/* idx3 = b2 & 63 */

	tbl	v4.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v4.16b
	tbl	v5.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v5.16b
	tbl	v6.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v6.16b
	tbl	v7.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v7.16b

	st4	{v4.16b, v5.16b, v6.16b, v7.16b}, [x2], #64

	sub	x1, x1, #48
	cmp	x1, #48
	b.hs	LSYM(b64_loop)

	sub	x0, x0, x3
	ret

LSYM(b64_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_base64_encode_neon_asm)

/* --------------------------------------------------------------------------
 * size_t hw_base64_decode_neon_asm(const char *in, size_t len, uint8_t *out)
 *   x0 = in, x1 = len (non-padded prefix), x2 = out
 * Returns input chars consumed (multiple of 64); stops before any invalid byte.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_base64_decode_neon_asm), 4
	cmp	x1, #64
	b.lo	LSYM(b64d_zero)

	mov	x3, x0
	LOAD_ADDR x4, LSYM(b64d_lut0)
	ld1	{v16.16b, v17.16b, v18.16b, v19.16b}, [x4], #64
	ld1	{v20.16b, v21.16b, v22.16b, v23.16b}, [x4]
	movi	v24.16b, #64

	.p2align 4
LSYM(b64d_loop):
	ld4	{v0.16b, v1.16b, v2.16b, v3.16b}, [x0]

	/* Track high-bit bytes (>= 128) across all 64 inputs */
	orr	v25.16b, v0.16b, v1.16b
	orr	v26.16b, v2.16b, v3.16b
	orr	v25.16b, v25.16b, v26.16b

	/* 128-entry LUT lookup: tbl for 0..63, then tbx after subtracting 64 for 64..127 */
	sub	v4.16b, v0.16b, v24.16b
	sub	v5.16b, v1.16b, v24.16b
	sub	v6.16b, v2.16b, v24.16b
	sub	v7.16b, v3.16b, v24.16b

	tbl	v0.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v0.16b
	tbl	v1.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v1.16b
	tbl	v2.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v2.16b
	tbl	v3.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v3.16b

	tbx	v0.16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v4.16b
	tbx	v1.16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v5.16b
	tbx	v2.16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v6.16b
	tbx	v3.16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v7.16b

	/* Also flag any LUT miss (0x00 from tbl out-of-range when >= 128 already in v25) or 0x80 */
	orr	v26.16b, v0.16b, v1.16b
	orr	v27.16b, v2.16b, v3.16b
	orr	v26.16b, v26.16b, v27.16b
	orr	v25.16b, v25.16b, v26.16b
	umaxv	b25, v25.16b
	fmov	w5, s25
	tst	w5, #0x80
	b.ne	LSYM(b64d_done)

	/* Pack 4 x 6-bit -> 3 x 8-bit bytes */
	shl	v4.16b, v0.16b, #2
	ushr	v5.16b, v1.16b, #4
	orr	v4.16b, v4.16b, v5.16b			/* b0 = (a << 2) | (b >> 4) */

	shl	v5.16b, v1.16b, #4
	ushr	v6.16b, v2.16b, #2
	orr	v5.16b, v5.16b, v6.16b			/* b1 = (b << 4) | (c >> 2) */

	shl	v6.16b, v2.16b, #6
	orr	v6.16b, v6.16b, v3.16b			/* b2 = (c << 6) | d */

	st3	{v4.16b, v5.16b, v6.16b}, [x2], #48

	add	x0, x0, #64
	sub	x1, x1, #64
	cmp	x1, #64
	b.hs	LSYM(b64d_loop)

LSYM(b64d_done):
	sub	x0, x0, x3
	ret

LSYM(b64d_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_base64_decode_neon_asm)

RODATA_SECTION
	.p2align 4
LSYM(b64_lut):
	.ascii "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

	.p2align 4
LSYM(b64d_lut0):
	.fill 43, 1, 0x80
	.byte 62				/* 43 '+' */
	.byte 0x80, 0x80, 0x80
	.byte 63				/* 47 '/' */
	.byte 52, 53, 54, 55, 56, 57, 58, 59, 60, 61	/* 48..57 '0'..'9' */
	.fill 6, 1, 0x80
LSYM(b64d_lut1):
	.byte 0x80				/* 64 '@' */
	.byte  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25
	.fill 6, 1, 0x80
	.byte 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51
	.fill 5, 1, 0x80

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
