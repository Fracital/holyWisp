/*
 * src/common/asm/http_scan_arm64.S - NEON "\r\n\r\n" HTTP header-end scanner (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 *
 * C declaration:
 *   size_t hw_http_head_end_neon_asm(const uint8_t *data, size_t len, size_t start);
 *
 * Scans data[start..len) for the final '\n' of a "\r\n\r\n" sequence (start >= 3).
 * Returns the byte offset immediately after "\r\n\r\n", or 0 if not found.
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * size_t hw_http_head_end_neon_asm(const uint8_t *data, size_t len, size_t start)
 *   x0 = data, x1 = len, x2 = start
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_http_head_end_neon_asm), 4
	cmp	x2, #3
	b.hs	LSYM(hs_start_ok)
	mov	x2, #3
LSYM(hs_start_ok):
	cmp	x2, x1
	b.hs	LSYM(hs_not_found)

	sub	x3, x1, x2		/* x3 = rem = len - start */
	cmp	x3, #32
	b.lo	LSYM(hs_scalar_loop)

	movi	v5.16b, #0x0a		/* '\n' repeated 16x */
	add	x4, x0, x2		/* x4 = cur = data + start */
	sub	x5, x4, #2		/* x5 = cur - 2 */
	add	x6, x0, x1
	sub	x6, x6, #32		/* x6 = last = data + len - 32 */

	.p2align 4
LSYM(hs_loop32):
	ldp	q0, q1, [x4]
	ldp	q2, q3, [x5]
	cmeq	v0.16b, v0.16b, v5.16b
	cmeq	v1.16b, v1.16b, v5.16b
	cmeq	v2.16b, v2.16b, v5.16b
	cmeq	v3.16b, v3.16b, v5.16b
	and	v0.16b, v0.16b, v2.16b
	and	v1.16b, v1.16b, v3.16b
	orr	v4.16b, v0.16b, v1.16b
	fmov	x7, d4
	mov	x8, v4.d[1]
	orr	x7, x7, x8
	cbnz	x7, LSYM(hs_hit32)

	add	x4, x4, #32
	add	x5, x5, #32
	cmp	x4, x6
	b.ls	LSYM(hs_loop32)

LSYM(hs_tail_check):
	/* Overlap final 32 bytes [len-32, len); skip only if the last loop32 hit len exactly. */
	sub	x7, x4, #32
	cmp	x7, x6
	b.eq	LSYM(hs_not_found)
	mov	x4, x6
	sub	x5, x6, #2
	ldp	q0, q1, [x4]
	ldp	q2, q3, [x5]
	cmeq	v0.16b, v0.16b, v5.16b
	cmeq	v1.16b, v1.16b, v5.16b
	cmeq	v2.16b, v2.16b, v5.16b
	cmeq	v3.16b, v3.16b, v5.16b
	and	v0.16b, v0.16b, v2.16b
	and	v1.16b, v1.16b, v3.16b
	orr	v4.16b, v0.16b, v1.16b
	fmov	x7, d4
	mov	x8, v4.d[1]
	orr	x7, x7, x8
	cbnz	x7, LSYM(hs_hit_last)
	mov	x0, #0
	ret

LSYM(hs_hit32):
	/* Convert 16-byte mask v0 into 64-bit nibble mask (4 bits per byte). */
	shrn	v0.8b, v0.8h, #4
	fmov	x7, d0
	cbz	x7, LSYM(hs_hit32_hi)
	mov	x9, x4
LSYM(hs_verify_lo):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3		/* nibble bit offset */
	lsr	x8, x8, #2		/* byte index 0..15 */
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_next_lo)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_next_lo):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_verify_lo)

LSYM(hs_hit32_hi):
	shrn	v1.8b, v1.8h, #4
	fmov	x7, d1
	cbz	x7, LSYM(hs_resume32)
	add	x9, x4, #16
LSYM(hs_verify_hi):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_next_hi)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_next_hi):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_verify_hi)

LSYM(hs_resume32):
	add	x4, x4, #32
	add	x5, x5, #32
	cmp	x4, x6
	b.ls	LSYM(hs_loop32)
	b	LSYM(hs_tail_check)

LSYM(hs_hit_last):
	shrn	v0.8b, v0.8h, #4
	fmov	x7, d0
	cbz	x7, LSYM(hs_hit_last_hi)
	mov	x9, x4
LSYM(hs_verify_last_lo):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_next_last_lo)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_next_last_lo):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_verify_last_lo)

LSYM(hs_hit_last_hi):
	shrn	v1.8b, v1.8h, #4
	fmov	x7, d1
	cbz	x7, LSYM(hs_not_found)
	add	x9, x4, #16
LSYM(hs_verify_last_hi):
	rbit	x8, x7
	clz	x8, x8
	and	x10, x8, #~3
	lsr	x8, x8, #2
	add	x11, x9, x8
	ldrb	w12, [x11, #-3]
	cmp	w12, #0x0d
	b.ne	LSYM(hs_next_last_hi)
	ldrb	w12, [x11, #-1]
	cmp	w12, #0x0d
	b.eq	LSYM(hs_found_x11)
LSYM(hs_next_last_hi):
	mov	x12, #0xf
	lsl	x12, x12, x10
	bic	x7, x7, x12
	cbnz	x7, LSYM(hs_verify_last_hi)

LSYM(hs_not_found):
	mov	x0, #0
	ret

LSYM(hs_found_x11):
	sub	x0, x11, x0
	add	x0, x0, #1
	ret

	.p2align 4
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
	mov	x0, #0
	ret
LSYM(hs_scalar_found):
	add	x0, x2, #1
	ret
FUNC_END SYM(hw_http_head_end_neon_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
