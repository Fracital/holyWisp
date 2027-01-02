/*
 * src/common/asm/http_scan_arm64.S - NEON HTTP header scanners (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 *
 * Exports:
 *   size_t hw_http_head_end_neon_asm(const uint8_t *data, size_t len, size_t start);
 *   size_t hw_http_find_crlf_clean_neon_asm(const uint8_t *p, size_t n);
 *   int    hw_http_check_rline_neon_asm(const uint8_t *p, size_t n);
 *   int    hw_http_check_token_neon_asm(const uint8_t *p, size_t n);
 *
 * Pure ARMv8-A ASIMD; zero optional extensions (safe on S8/SM-G950U1 and S22/SM-S908U).
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * size_t hw_http_head_end_neon_asm(const uint8_t *data, size_t len, size_t start)
 *   x0 = data, x1 = len, x2 = start
 * Scans data[start..len) for the final '\n' of a "\r\n\r\n" sequence (start >= 3).
 * Single-load per 16B using ext(#14) on '\n' masks (no -2 unaligned loads in hot loop).
 * 64B/iter unrolled with addp.2d reduction.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_http_head_end_neon_asm), 4
	cmp	x2, #3
	b.hs	LSYM(hs_start_ok)
	mov	x2, #3
LSYM(hs_start_ok):
	cmp	x2, x1
	b.hs	LSYM(hs_not_found)

	sub	x3, x1, x2		/* x3 = rem = len - start */
	cmp	x3, #16
	b.lo	LSYM(hs_scalar_loop)

	movi	v16.16b, #0x0a		/* '\n' x 16 */
	add	x4, x0, x2		/* x4 = cur = data + start */
	add	x6, x0, x1		/* x6 = end = data + len */

	/* Seed v17.b[14..15] with (data[start-2] == '\n', data[start-1] == '\n'). */
	ldrb	w7, [x4, #-2]
	cmp	w7, #0x0a
	csetm	w7, eq
	ins	v17.b[14], w7
	ldrb	w8, [x4, #-1]
	cmp	w8, #0x0a
	csetm	w8, eq
	ins	v17.b[15], w8

	cmp	x3, #128
	b.lo	LSYM(hs_check64)

	sub	x5, x6, #128		/* x5 = last128 = end - 128 */
	.p2align 4
LSYM(hs_loop128):
	ldp	q0, q1, [x4]
	ldp	q2, q3, [x4, #32]
	cmeq	v0.16b, v0.16b, v16.16b
	cmeq	v1.16b, v1.16b, v16.16b
	cmeq	v2.16b, v2.16b, v16.16b
	cmeq	v3.16b, v3.16b, v16.16b
	ext	v4.16b, v17.16b, v0.16b, #14
	ext	v5.16b, v0.16b, v1.16b, #14
	ext	v6.16b, v1.16b, v2.16b, #14
	ext	v7.16b, v2.16b, v3.16b, #14
	and	v4.16b, v0.16b, v4.16b
	and	v5.16b, v1.16b, v5.16b
	and	v6.16b, v2.16b, v6.16b
	and	v7.16b, v3.16b, v7.16b
	orr	v18.16b, v4.16b, v5.16b
	orr	v19.16b, v6.16b, v7.16b
	orr	v18.16b, v18.16b, v19.16b

	ldp	q20, q21, [x4, #64]
	ldp	q22, q23, [x4, #96]
	cmeq	v20.16b, v20.16b, v16.16b
	cmeq	v21.16b, v21.16b, v16.16b
	cmeq	v22.16b, v22.16b, v16.16b
	cmeq	v23.16b, v23.16b, v16.16b
	ext	v24.16b, v3.16b, v20.16b, #14
	ext	v25.16b, v20.16b, v21.16b, #14
	ext	v26.16b, v21.16b, v22.16b, #14
	ext	v27.16b, v22.16b, v23.16b, #14
	and	v24.16b, v20.16b, v24.16b
	and	v25.16b, v21.16b, v25.16b
	and	v26.16b, v22.16b, v26.16b
	and	v27.16b, v23.16b, v27.16b
	orr	v28.16b, v24.16b, v25.16b
	orr	v29.16b, v26.16b, v27.16b
	orr	v28.16b, v28.16b, v29.16b

	orr	v19.16b, v18.16b, v28.16b
	addp	d19, v19.2d
	fmov	x7, d19
	cbnz	x7, LSYM(hs_hit128)

	mov	v17.16b, v23.16b
	add	x4, x4, #128
	cmp	x4, x5
	b.ls	LSYM(hs_loop128)

LSYM(hs_check64):
	sub	x5, x6, #64		/* x5 = last64 = end - 64 */
	cmp	x4, x5
	b.hi	LSYM(hs_check32)

	.p2align 4
LSYM(hs_loop64):
	ldp	q0, q1, [x4]
	ldp	q2, q3, [x4, #32]

	cmeq	v0.16b, v0.16b, v16.16b
	cmeq	v1.16b, v1.16b, v16.16b
	cmeq	v2.16b, v2.16b, v16.16b
	cmeq	v3.16b, v3.16b, v16.16b

	ext	v4.16b, v17.16b, v0.16b, #14
	ext	v5.16b, v0.16b, v1.16b, #14
	ext	v6.16b, v1.16b, v2.16b, #14
	ext	v7.16b, v2.16b, v3.16b, #14

	and	v4.16b, v0.16b, v4.16b
	and	v5.16b, v1.16b, v5.16b
	and	v6.16b, v2.16b, v6.16b
	and	v7.16b, v3.16b, v7.16b

	orr	v18.16b, v4.16b, v5.16b
	orr	v19.16b, v6.16b, v7.16b
	orr	v18.16b, v18.16b, v19.16b
	addp	d18, v18.2d
	fmov	x7, d18
	cbnz	x7, LSYM(hs_hit64)

	mov	v17.16b, v3.16b
	add	x4, x4, #64
	cmp	x4, x5
	b.ls	LSYM(hs_loop64)

LSYM(hs_check32):
	sub	x5, x6, #32		/* x5 = last32 = end - 32 */
	cmp	x4, x5
	b.hi	LSYM(hs_check16)
	ldp	q0, q1, [x4]
	cmeq	v0.16b, v0.16b, v16.16b
	cmeq	v1.16b, v1.16b, v16.16b
	ext	v4.16b, v17.16b, v0.16b, #14
	ext	v5.16b, v0.16b, v1.16b, #14
	and	v4.16b, v0.16b, v4.16b
	and	v5.16b, v1.16b, v5.16b
	orr	v18.16b, v4.16b, v5.16b
	addp	d18, v18.2d
	fmov	x7, d18
	cbnz	x7, LSYM(hs_hit32)
	mov	v17.16b, v1.16b
	add	x4, x4, #32

LSYM(hs_check16):
	sub	x5, x6, #16		/* x5 = last16 = end - 16 */
	cmp	x4, x5
	b.hi	LSYM(hs_tail)

	.p2align 4
LSYM(hs_loop16):
	ldr	q0, [x4]
	cmeq	v0.16b, v0.16b, v16.16b
	ext	v4.16b, v17.16b, v0.16b, #14
	and	v4.16b, v0.16b, v4.16b
	addp	d18, v4.2d
	fmov	x7, d18
	cbnz	x7, LSYM(hs_hit16)
	mov	v17.16b, v0.16b
	add	x4, x4, #16
	cmp	x4, x5
	b.ls	LSYM(hs_loop16)

LSYM(hs_tail):
	cmp	x4, x6
	b.eq	LSYM(hs_not_found)
	/* Overlap final 16 bytes [end-16, end) (safe: len - start >= 16 and start >= 3). */
	sub	x4, x6, #16
	sub	x5, x4, #2
	ldr	q0, [x4]
	ldr	q1, [x5]
	cmeq	v0.16b, v0.16b, v16.16b
	cmeq	v1.16b, v1.16b, v16.16b
	and	v4.16b, v0.16b, v1.16b
	addp	d18, v4.2d
	fmov	x7, d18
	cbz	x7, LSYM(hs_not_found)
	shrn	v4.8b, v4.8h, #4
	fmov	x7, d4
LSYM(hs_v_olap):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x4, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n_olap)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n_olap):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v_olap)
	mov	x0, #0
	ret

LSYM(hs_scalar_loop):
	ldrb	w7, [x0, x2]
	cmp	w7, #0x0a
	b.ne	LSYM(hs_scalar_next)
	add	x11, x0, x2
	ldrb	w7, [x11, #-1]
	cmp	w7, #0x0d
	b.ne	LSYM(hs_scalar_next)
	ldrb	w7, [x11, #-2]
	cmp	w7, #0x0a
	b.ne	LSYM(hs_scalar_next)
	ldrb	w7, [x11, #-3]
	cmp	w7, #0x0d
	b.eq	LSYM(hs_scalar_found)
LSYM(hs_scalar_next):
	add	x2, x2, #1
	cmp	x2, x1
	b.lo	LSYM(hs_scalar_loop)
LSYM(hs_not_found):
	mov	x0, #0
	ret
LSYM(hs_scalar_found):
	add	x0, x2, #1
	ret

LSYM(hs_hit128):
	/* Check first 64B (v4..v7), then second 64B (v24..v27). */
	addp	d18, v18.2d
	fmov	x7, d18
	cbz	x7, LSYM(hs_hit128_hi)
	shrn	v4.8b, v4.8h, #4
	fmov	x7, d4
	cbz	x7, LSYM(hs_h128_1)
	mov	x9, x4
LSYM(hs_v128_0):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_0)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_0):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_0)
LSYM(hs_h128_1):
	shrn	v5.8b, v5.8h, #4
	fmov	x7, d5
	cbz	x7, LSYM(hs_h128_2)
	add	x9, x4, #16
LSYM(hs_v128_1):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_1)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_1):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_1)
LSYM(hs_h128_2):
	shrn	v6.8b, v6.8h, #4
	fmov	x7, d6
	cbz	x7, LSYM(hs_h128_3)
	add	x9, x4, #32
LSYM(hs_v128_2):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_2)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_2):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_2)
LSYM(hs_h128_3):
	shrn	v7.8b, v7.8h, #4
	fmov	x7, d7
	cbz	x7, LSYM(hs_hit128_hi)
	add	x9, x4, #48
LSYM(hs_v128_3):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_3)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_3):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_3)

LSYM(hs_hit128_hi):
	shrn	v24.8b, v24.8h, #4
	fmov	x7, d24
	cbz	x7, LSYM(hs_h128_5)
	add	x9, x4, #64
LSYM(hs_v128_4):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_4)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_4):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_4)
LSYM(hs_h128_5):
	shrn	v25.8b, v25.8h, #4
	fmov	x7, d25
	cbz	x7, LSYM(hs_h128_6)
	add	x9, x4, #80
LSYM(hs_v128_5):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_5)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_5):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_5)
LSYM(hs_h128_6):
	shrn	v26.8b, v26.8h, #4
	fmov	x7, d26
	cbz	x7, LSYM(hs_h128_7)
	add	x9, x4, #96
LSYM(hs_v128_6):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_6)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_6):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_6)
LSYM(hs_h128_7):
	shrn	v27.8b, v27.8h, #4
	fmov	x7, d27
	cbz	x7, LSYM(hs_resume128)
	add	x9, x4, #112
LSYM(hs_v128_7):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n128_7)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n128_7):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v128_7)
LSYM(hs_resume128):
	mov	v17.16b, v23.16b
	add	x4, x4, #128
	cmp	x4, x5
	b.ls	LSYM(hs_loop128)
	b	LSYM(hs_check64)

LSYM(hs_hit32):
	shrn	v4.8b, v4.8h, #4
	fmov	x7, d4
	cbz	x7, LSYM(hs_h32_1)
	mov	x9, x4
LSYM(hs_v32_0):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n32_0)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n32_0):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v32_0)
LSYM(hs_h32_1):
	shrn	v5.8b, v5.8h, #4
	fmov	x7, d5
	cbz	x7, LSYM(hs_resume32)
	add	x9, x4, #16
LSYM(hs_v32_1):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n32_1)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n32_1):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v32_1)
LSYM(hs_resume32):
	mov	v17.16b, v1.16b
	add	x4, x4, #32
	b	LSYM(hs_check16)

/* Hit inside 64B block: check v4, v5, v6, v7 in order using shrn 4-bit nibble masks. */
LSYM(hs_hit64):
	shrn	v4.8b, v4.8h, #4
	fmov	x7, d4
	cbz	x7, LSYM(hs_h64_1)
	mov	x9, x4
	b	LSYM(hs_v64_0)
LSYM(hs_h64_1):
	shrn	v5.8b, v5.8h, #4
	fmov	x7, d5
	cbz	x7, LSYM(hs_h64_2)
	add	x9, x4, #16
	b	LSYM(hs_v64_1)
LSYM(hs_h64_2):
	shrn	v6.8b, v6.8h, #4
	fmov	x7, d6
	cbz	x7, LSYM(hs_h64_3)
	add	x9, x4, #32
	b	LSYM(hs_v64_2)
LSYM(hs_h64_3):
	shrn	v7.8b, v7.8h, #4
	fmov	x7, d7
	cbz	x7, LSYM(hs_resume64)
	add	x9, x4, #48
	b	LSYM(hs_v64_3)

LSYM(hs_v64_0):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n64_0)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n64_0):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v64_0)
	b	LSYM(hs_h64_1)

LSYM(hs_v64_1):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n64_1)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n64_1):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v64_1)
	b	LSYM(hs_h64_2)

LSYM(hs_v64_2):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n64_2)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n64_2):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v64_2)
	b	LSYM(hs_h64_3)

LSYM(hs_v64_3):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n64_3)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n64_3):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v64_3)
LSYM(hs_resume64):
	mov	v17.16b, v3.16b
	add	x4, x4, #64
	cmp	x4, x5
	b.ls	LSYM(hs_loop64)
	b	LSYM(hs_check32)

LSYM(hs_hit16):
	shrn	v4.8b, v4.8h, #4
	fmov	x7, d4
LSYM(hs_v16):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x4, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_n16)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_n16):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_v16)
	mov	v17.16b, v0.16b
	add	x4, x4, #16
	cmp	x4, x5
	b.ls	LSYM(hs_loop16)
	b	LSYM(hs_tail)

LSYM(hs_found_x11):
	sub	x0, x11, x0
	add	x0, x0, #1
	ret
FUNC_END SYM(hw_http_head_end_neon_asm)

/* --------------------------------------------------------------------------
 * size_t hw_http_find_crlf_clean_neon_asm(const uint8_t *p, size_t n)
 *   x0 = p, x1 = n
 * Finds first byte in {0x00, '\r', '\n'}. Returns its offset (index of '\n')
 * iff it is '\r' immediately followed by '\n', otherwise returns 0.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_http_find_crlf_clean_neon_asm), 4
	cbz	x1, LSYM(cc_zero)
	mov	x2, x0			/* cur */
	add	x3, x0, x1		/* end */
	cmp	x1, #16
	b.lo	LSYM(cc_scalar)

	movi	v16.16b, #0x0d		/* '\r' */
	movi	v17.16b, #0x0a		/* '\n' */

	.p2align 4
LSYM(cc_loop16):
	ldr	q0, [x2]
	cmeq	v1.16b, v0.16b, #0	/* byte == 0x00 */
	cmeq	v2.16b, v0.16b, v16.16b	/* byte == '\r' */
	cmeq	v3.16b, v0.16b, v17.16b	/* byte == '\n' */
	orr	v1.16b, v1.16b, v2.16b
	orr	v1.16b, v1.16b, v3.16b
	addp	d4, v1.2d
	fmov	x4, d4
	cbnz	x4, LSYM(cc_hit16)
	add	x2, x2, #16
	sub	x1, x1, #16
	cmp	x1, #16
	b.hs	LSYM(cc_loop16)
	cbz	x1, LSYM(cc_zero)

LSYM(cc_scalar):
	ldrb	w4, [x2]
	cbz	w4, LSYM(cc_zero)
	cmp	w4, #0x0d
	b.eq	LSYM(cc_check_lf)
	cmp	w4, #0x0a
	b.eq	LSYM(cc_zero)
	add	x2, x2, #1
	cmp	x2, x3
	b.lo	LSYM(cc_scalar)
LSYM(cc_zero):
	mov	x0, #0
	ret

LSYM(cc_hit16):
	shrn	v1.8b, v1.8h, #4
	fmov	x4, d1
	rbit	x5, x4
	clz	x5, x5
	lsr	x5, x5, #2		/* first special byte index 0..15 */
	add	x2, x2, x5
	ldrb	w4, [x2]
	cmp	w4, #0x0d
	b.ne	LSYM(cc_zero)

LSYM(cc_check_lf):
	add	x4, x2, #1
	cmp	x4, x3
	b.hs	LSYM(cc_zero)
	ldrb	w5, [x4]
	cmp	w5, #0x0a
	b.ne	LSYM(cc_zero)
	sub	x0, x4, x0
	ret
FUNC_END SYM(hw_http_find_crlf_clean_neon_asm)

/* --------------------------------------------------------------------------
 * int hw_http_check_rline_neon_asm(const uint8_t *p, size_t n)
 *   x0 = p, x1 = n
 * Returns 1 if all bytes in p[0..n) satisfy c >= 0x20 && c != 0x7f, else 0.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_http_check_rline_neon_asm), 4
	cmp	x1, #16
	b.lo	LSYM(rl_scalar)

	movi	v16.16b, #0x20
	movi	v17.16b, #0x7f
	movi	v18.16b, #0

	.p2align 4
LSYM(rl_loop16):
	ldr	q0, [x0], #16
	cmhi	v1.16b, v16.16b, v0.16b	/* byte < 0x20 */
	cmeq	v2.16b, v0.16b, v17.16b	/* byte == 0x7f */
	orr	v1.16b, v1.16b, v2.16b
	orr	v18.16b, v18.16b, v1.16b
	sub	x1, x1, #16
	cmp	x1, #16
	b.hs	LSYM(rl_loop16)

	addp	d18, v18.2d
	fmov	x2, d18
	cbnz	x2, LSYM(rl_bad)
	cbz	x1, LSYM(rl_ok)

LSYM(rl_scalar):
	cbz	x1, LSYM(rl_ok)
LSYM(rl_sloop):
	ldrb	w2, [x0], #1
	cmp	w2, #0x20
	b.lo	LSYM(rl_bad)
	cmp	w2, #0x7f
	b.eq	LSYM(rl_bad)
	subs	x1, x1, #1
	b.ne	LSYM(rl_sloop)
LSYM(rl_ok):
	mov	w0, #1
	ret
LSYM(rl_bad):
	mov	w0, #0
	ret
FUNC_END SYM(hw_http_check_rline_neon_asm)

/* --------------------------------------------------------------------------
 * int hw_http_check_token_neon_asm(const uint8_t *p, size_t n)
 *   x0 = p, x1 = n
 * Returns 1 if all bytes in p[0..n) are RFC 9110 tchar, else 0.
 * Uses 2x 16-byte vqtbl1q nibble LUTs (exact for all 256 byte values).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_http_check_token_neon_asm), 4
	cbz	x1, LSYM(tk_ok)
	LOAD_ADDR x2, LSYM(hs_tchar_lo)
	ldp	q16, q17, [x2]		/* v16 = tlo, v17 = thi */
	cmp	x1, #16
	b.lo	LSYM(tk_scalar)

	movi	v18.16b, #0x0f
	movi	v19.16b, #0		/* accumulate validity: wait, check per-vec with and */

	.p2align 4
LSYM(tk_loop16):
	ldr	q0, [x0], #16
	and	v1.16b, v0.16b, v18.16b	/* lo nibble 0..15 */
	ushr	v2.16b, v0.16b, #4	/* hi nibble 0..15 */
	tbl	v1.16b, {v16.16b}, v1.16b
	tbl	v2.16b, {v17.16b}, v2.16b
	and	v1.16b, v1.16b, v2.16b	/* nonzero iff valid */
	cmeq	v1.16b, v1.16b, #0	/* 0xFF iff invalid */
	orr	v19.16b, v19.16b, v1.16b
	sub	x1, x1, #16
	cmp	x1, #16
	b.hs	LSYM(tk_loop16)

	addp	d19, v19.2d
	fmov	x3, d19
	cbnz	x3, LSYM(tk_bad)
	cbz	x1, LSYM(tk_ok)

LSYM(tk_scalar):
	LOAD_ADDR x2, LSYM(hs_tchar_lo)
	add	x4, x2, #16
LSYM(tk_sloop):
	ldrb	w3, [x0], #1
	and	w5, w3, #0x0f
	lsr	w6, w3, #4
	ldrb	w5, [x2, x5]
	ldrb	w6, [x4, x6]
	tst	w5, w6
	b.eq	LSYM(tk_bad)
	subs	x1, x1, #1
	b.ne	LSYM(tk_sloop)
LSYM(tk_ok):
	mov	w0, #1
	ret
LSYM(tk_bad):
	mov	w0, #0
	ret
FUNC_END SYM(hw_http_check_token_neon_asm)

RODATA_SECTION
	.p2align 4
LSYM(hs_tchar_lo):
	.byte 0x2b,0x3f,0x3b,0x3f,0x3f,0x3f,0x3f,0x3f,0x3b,0x3b,0x3e,0x34,0x32,0x34,0x3e,0x38
LSYM(hs_tchar_hi):
	.byte 0x00,0x00,0x04,0x01,0x10,0x08,0x20,0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
