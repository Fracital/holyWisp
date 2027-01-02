/*
 * src/common/asm/base64_arm64.S - NEON Base64 encode/decode kernels (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 *   - Encode: contiguous ldp/ldr (96B unrolled, 48B tail) + 1-reg tbl repack +
 *             ushl bit-extract + 4-reg tbl alphabet LUT + stp (64B).
 *             Measured +35% over ld3/tbl4/st4 on Cortex-X2/A710 (S22).
 *   - Decode: hardware ld4 (64B) + 1-reg vqtbl1q nibble validation/conversion +
 *             usra pack + st3 (48B). Zero 4-reg tbl/tbx.
 *             Measured +28% over ld4/tbl4+tbx4/st3 on Cortex-X2/A710 (S22).
 *
 * Pure ARMv8-A ASIMD; zero optional extensions (safe on S8/SM-G950U1 and S22/SM-S908U).
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * size_t hw_base64_encode_neon_asm(const uint8_t *in, size_t len, char *out)
 *   x0 = in, x1 = len, x2 = out
 * Returns input bytes consumed (multiple of 48).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_base64_encode_neon_asm), 4
	cmp	x1, #48
	b.lo	LSYM(b64_zero)

	mov	x3, x0			/* save start ptr */
	LOAD_ADDR x4, LSYM(b64e_consts)
	ldp	q16, q17, [x4]		/* v16=shuf0, v17=shuf1 */
	ldp	q18, q19, [x4, #32]	/* v18=mask0, v19=mask1 */
	ldp	q20, q21, [x4, #64]	/* v20=shift0, v21=shift1 */
	add	x4, x4, #96
	ld1	{v24.16b, v25.16b, v26.16b, v27.16b}, [x4] /* 64B alphabet LUT */

	cmp	x1, #96
	b.lo	LSYM(b64_loop48)

	.p2align 4
LSYM(b64_loop96):
	/* Block 0: exact 48B [0..48) */
	ldp	q0, q1, [x0]
	ldr	q2, [x0, #32]
	ext	v3.16b, v0.16b, v1.16b, #12
	ext	v4.16b, v1.16b, v2.16b, #8
	tbl	v0.16b, {v0.16b}, v16.16b
	tbl	v1.16b, {v3.16b}, v16.16b
	tbl	v3.16b, {v2.16b}, v17.16b
	tbl	v2.16b, {v4.16b}, v16.16b

	/* Block 1 load ahead to hide load latency behind Block 0 ALU. */
	ldp	q28, q29, [x0, #48]
	ldr	q30, [x0, #80]
	add	x0, x0, #96

	and	v4.16b, v0.16b, v18.16b
	and	v5.16b, v0.16b, v19.16b
	and	v6.16b, v1.16b, v18.16b
	and	v7.16b, v1.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v0.16b, v4.16b, v5.16b
	orr	v1.16b, v6.16b, v7.16b

	and	v4.16b, v2.16b, v18.16b
	and	v5.16b, v2.16b, v19.16b
	and	v6.16b, v3.16b, v18.16b
	and	v7.16b, v3.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v2.16b, v4.16b, v5.16b
	orr	v3.16b, v6.16b, v7.16b

	tbl	v0.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v0.16b
	tbl	v1.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v1.16b
	tbl	v2.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v2.16b
	tbl	v3.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v3.16b
	stp	q0, q1, [x2]
	stp	q2, q3, [x2, #32]

	/* Block 1: exact 48B [48..96) */
	ext	v3.16b, v28.16b, v29.16b, #12
	ext	v4.16b, v29.16b, v30.16b, #8
	tbl	v0.16b, {v28.16b}, v16.16b
	tbl	v1.16b, {v3.16b}, v16.16b
	tbl	v3.16b, {v30.16b}, v17.16b
	tbl	v2.16b, {v4.16b}, v16.16b

	and	v4.16b, v0.16b, v18.16b
	and	v5.16b, v0.16b, v19.16b
	and	v6.16b, v1.16b, v18.16b
	and	v7.16b, v1.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v0.16b, v4.16b, v5.16b
	orr	v1.16b, v6.16b, v7.16b

	and	v4.16b, v2.16b, v18.16b
	and	v5.16b, v2.16b, v19.16b
	and	v6.16b, v3.16b, v18.16b
	and	v7.16b, v3.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v2.16b, v4.16b, v5.16b
	orr	v3.16b, v6.16b, v7.16b

	tbl	v0.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v0.16b
	tbl	v1.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v1.16b
	tbl	v2.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v2.16b
	tbl	v3.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v3.16b
	stp	q0, q1, [x2, #64]
	stp	q2, q3, [x2, #96]
	add	x2, x2, #128

	sub	x1, x1, #96
	cmp	x1, #96
	b.hs	LSYM(b64_loop96)

	cmp	x1, #48
	b.lo	LSYM(b64_done)

LSYM(b64_loop48):
	ldp	q0, q1, [x0]
	ldr	q2, [x0, #32]
	add	x0, x0, #48
	ext	v3.16b, v0.16b, v1.16b, #12
	ext	v4.16b, v1.16b, v2.16b, #8
	tbl	v0.16b, {v0.16b}, v16.16b
	tbl	v1.16b, {v3.16b}, v16.16b
	tbl	v3.16b, {v2.16b}, v17.16b
	tbl	v2.16b, {v4.16b}, v16.16b

	and	v4.16b, v0.16b, v18.16b
	and	v5.16b, v0.16b, v19.16b
	and	v6.16b, v1.16b, v18.16b
	and	v7.16b, v1.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v0.16b, v4.16b, v5.16b
	orr	v1.16b, v6.16b, v7.16b

	and	v4.16b, v2.16b, v18.16b
	and	v5.16b, v2.16b, v19.16b
	and	v6.16b, v3.16b, v18.16b
	and	v7.16b, v3.16b, v19.16b
	ushl	v4.8h, v4.8h, v20.8h
	ushl	v5.8h, v5.8h, v21.8h
	ushl	v6.8h, v6.8h, v20.8h
	ushl	v7.8h, v7.8h, v21.8h
	orr	v2.16b, v4.16b, v5.16b
	orr	v3.16b, v6.16b, v7.16b

	tbl	v0.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v0.16b
	tbl	v1.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v1.16b
	tbl	v2.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v2.16b
	tbl	v3.16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v3.16b
	stp	q0, q1, [x2]
	stp	q2, q3, [x2, #32]
	add	x2, x2, #64

LSYM(b64_done):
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
	LOAD_ADDR x4, LSYM(b64d_consts)
	ldp	q16, q17, [x4]		/* v16=dec_lo, v17=dec_hi */
	ldr	q18, [x4, #32]		/* v18=dec_rol */
	movi	v20.16b, #0x0f
	movi	v21.16b, #0x2f		/* '/' */

	.p2align 4
LSYM(b64d_loop):
	ld4	{v0.16b, v1.16b, v2.16b, v3.16b}, [x0]

	/* Validate + convert v0, v1 with single-reg 16B vqtbl1q LUTs. */
	and	v4.16b, v0.16b, v20.16b
	ushr	v5.16b, v0.16b, #4
	and	v6.16b, v1.16b, v20.16b
	ushr	v7.16b, v1.16b, #4

	tbl	v4.16b, {v16.16b}, v4.16b
	tbl	v22.16b, {v17.16b}, v5.16b
	tbl	v6.16b, {v16.16b}, v6.16b
	tbl	v23.16b, {v17.16b}, v7.16b
	and	v4.16b, v4.16b, v22.16b
	and	v6.16b, v6.16b, v23.16b
	orr	v24.16b, v4.16b, v6.16b

	cmeq	v22.16b, v0.16b, v21.16b
	cmeq	v23.16b, v1.16b, v21.16b
	add	v5.16b, v5.16b, v22.16b
	add	v7.16b, v7.16b, v23.16b
	tbl	v5.16b, {v18.16b}, v5.16b
	tbl	v7.16b, {v18.16b}, v7.16b
	add	v0.16b, v0.16b, v5.16b
	add	v1.16b, v1.16b, v7.16b

	/* Validate + convert v2, v3 */
	and	v4.16b, v2.16b, v20.16b
	ushr	v5.16b, v2.16b, #4
	and	v6.16b, v3.16b, v20.16b
	ushr	v7.16b, v3.16b, #4

	tbl	v4.16b, {v16.16b}, v4.16b
	tbl	v22.16b, {v17.16b}, v5.16b
	tbl	v6.16b, {v16.16b}, v6.16b
	tbl	v23.16b, {v17.16b}, v7.16b
	and	v4.16b, v4.16b, v22.16b
	and	v6.16b, v6.16b, v23.16b
	orr	v25.16b, v4.16b, v6.16b

	/* Every byte of dec_lo is <= 0x20, so OR-ed error bytes are <= 0x3f;
	 * addp.2d cannot wrap to 0 from non-zero bytes. */
	orr	v24.16b, v24.16b, v25.16b
	addp	d24, v24.2d
	fmov	x4, d24
	cbnz	x4, LSYM(b64d_done)

	cmeq	v22.16b, v2.16b, v21.16b
	cmeq	v23.16b, v3.16b, v21.16b
	add	v5.16b, v5.16b, v22.16b
	add	v7.16b, v7.16b, v23.16b
	tbl	v5.16b, {v18.16b}, v5.16b
	tbl	v7.16b, {v18.16b}, v7.16b
	add	v2.16b, v2.16b, v5.16b
	add	v3.16b, v3.16b, v7.16b

	/* Pack 4 x 6-bit -> 3 x 8-bit bytes; bitfields are disjoint so usra == ushr+orr. */
	shl	v4.16b, v0.16b, #2
	shl	v5.16b, v1.16b, #4
	shl	v6.16b, v2.16b, #6
	usra	v4.16b, v1.16b, #4
	usra	v5.16b, v2.16b, #2
	orr	v6.16b, v6.16b, v3.16b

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
LSYM(b64e_consts):
	/* +0: shuf0 */
	.byte 1,0,2,1, 4,3,5,4, 7,6,8,7, 10,9,11,10
	/* +16: shuf1 (offset +4 for chunk [36..48) loaded from [32..48)) */
	.byte 5,4,6,5, 8,7,9,8, 11,10,12,11, 14,13,15,14
	/* +32: mask0 {0xfc00, 0x0fc0} x 4 */
	.hword 0xfc00, 0x0fc0, 0xfc00, 0x0fc0, 0xfc00, 0x0fc0, 0xfc00, 0x0fc0
	/* +48: mask1 {0x03f0, 0x003f} x 4 */
	.hword 0x03f0, 0x003f, 0x03f0, 0x003f, 0x03f0, 0x003f, 0x03f0, 0x003f
	/* +64: shift0 {-10, -6} x 4 */
	.hword -10, -6, -10, -6, -10, -6, -10, -6
	/* +80: shift1 {+4, +8} x 4 */
	.hword 4, 8, 4, 8, 4, 8, 4, 8
	/* +96: 64-byte RFC 4648 alphabet LUT */
	.ascii "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

	.p2align 4
LSYM(b64d_consts):
	/* dec_lo */
	.byte 0x01,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x04,0x08,0x10,0x10,0x10,0x20
	/* dec_hi */
	.byte 0xff,0xff,0x17,0x3c,0x01,0x38,0x01,0x38,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
	/* dec_rol */
	.byte 0x00,0x10,0x13,0x04,0xbf,0xbf,0xb9,0xb9,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
