/*
 * src/common/asm/ws_unmask_arm64.S - NEON 128B-unrolled WebSocket mask/unmask kernel (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 *
 * C declaration:
 *   void hw_ws_mask_neon_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32);
 *
 * m32 is already rotated to match offset & 3. dst and src are either identical (in-place)
 * or non-overlapping.
 *
 * Pure ARMv8-A ASIMD; zero optional extensions (safe on S8/SM-G950U1 and S22/SM-S908U).
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * void hw_ws_mask_neon_asm(uint8_t *dst, const uint8_t *src, size_t len, uint32_t m32)
 *   x0 = dst, x1 = src, x2 = len, w3 = m32
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_ws_mask_neon_asm), 4
	cbz	x2, LSYM(ws_ret)

	cmp	x2, #16
	b.lo	LSYM(ws_tail15)

	dup	v0.4s, w3

	/* Fast straight-line path for common <= 64B frames (no peel overhead). */
	cmp	x2, #64
	b.lo	LSYM(ws_loop16_check)
	b.ne	LSYM(ws_gt64)
	ldp	q1, q2, [x1]
	ldp	q3, q4, [x1, #32]
	eor	v1.16b, v1.16b, v0.16b
	eor	v2.16b, v2.16b, v0.16b
	eor	v3.16b, v3.16b, v0.16b
	eor	v4.16b, v4.16b, v0.16b
	stp	q1, q2, [x0]
	stp	q3, q4, [x0, #32]
	ret

LSYM(ws_gt64):
	cmp	x2, #256
	b.lo	LSYM(ws_loop128_check)

	/* Peel dst to a 16-byte boundary for aligned hot-loop stores (and loads when in-place).
	 * Rotate m32 on 1- and 2-byte peels to keep mask phase aligned with src/dst. */
	ands	x4, x0, #15
	b.eq	LSYM(ws_loop128_check)

	tbz	x0, #0, LSYM(ws_p2)
	ldrb	w4, [x1], #1
	eor	w4, w4, w3
	strb	w4, [x0], #1
	sub	x2, x2, #1
	ror	w3, w3, #8

LSYM(ws_p2):
	tbz	x0, #1, LSYM(ws_p4)
	ldrh	w4, [x1], #2
	eor	w4, w4, w3
	strh	w4, [x0], #2
	sub	x2, x2, #2
	ror	w3, w3, #16

LSYM(ws_p4):
	tbz	x0, #2, LSYM(ws_p8)
	ldr	w4, [x1], #4
	eor	w4, w4, w3
	str	w4, [x0], #4
	sub	x2, x2, #4

LSYM(ws_p8):
	dup	v0.4s, w3
	tbz	x0, #3, LSYM(ws_loop128_check)
	ldr	d1, [x1], #8
	eor	v1.8b, v1.8b, v0.8b
	str	d1, [x0], #8
	sub	x2, x2, #8

LSYM(ws_loop128_check):
	cmp	x2, #128
	b.lo	LSYM(ws_loop64_check)

	/* Issue first 128B load burst ahead of loop body for better ILP. */
	.p2align 4
LSYM(ws_loop128):
	ldp	q1, q2, [x1]
	ldp	q3, q4, [x1, #32]
	ldp	q5, q6, [x1, #64]
	ldp	q7, q16, [x1, #96]
	add	x1, x1, #128
	eor	v1.16b, v1.16b, v0.16b
	eor	v2.16b, v2.16b, v0.16b
	eor	v3.16b, v3.16b, v0.16b
	eor	v4.16b, v4.16b, v0.16b
	eor	v5.16b, v5.16b, v0.16b
	eor	v6.16b, v6.16b, v0.16b
	eor	v7.16b, v7.16b, v0.16b
	eor	v16.16b, v16.16b, v0.16b
	stp	q1, q2, [x0]
	stp	q3, q4, [x0, #32]
	stp	q5, q6, [x0, #64]
	stp	q7, q16, [x0, #96]
	add	x0, x0, #128
	sub	x2, x2, #128
	cmp	x2, #128
	b.hs	LSYM(ws_loop128)

LSYM(ws_loop64_check):
	cmp	x2, #64
	b.lo	LSYM(ws_loop16_check)

	ldp	q1, q2, [x1]
	ldp	q3, q4, [x1, #32]
	add	x1, x1, #64
	eor	v1.16b, v1.16b, v0.16b
	eor	v2.16b, v2.16b, v0.16b
	eor	v3.16b, v3.16b, v0.16b
	eor	v4.16b, v4.16b, v0.16b
	stp	q1, q2, [x0]
	stp	q3, q4, [x0, #32]
	add	x0, x0, #64
	sub	x2, x2, #64

LSYM(ws_loop16_check):
	cbz	x2, LSYM(ws_ret)
	cmp	x2, #16
	b.lo	LSYM(ws_tail15)

LSYM(ws_loop16):
	ldr	q1, [x1], #16
	eor	v1.16b, v1.16b, v0.16b
	str	q1, [x0], #16
	sub	x2, x2, #16
	cmp	x2, #16
	b.hs	LSYM(ws_loop16)
	cbz	x2, LSYM(ws_ret)

LSYM(ws_tail15):
	tbz	x2, #3, LSYM(ws_t4)
	mov	w4, w3
	orr	x4, x4, x4, lsl #32
	ldr	x5, [x1], #8
	eor	x5, x5, x4
	str	x5, [x0], #8

LSYM(ws_t4):
	tbz	x2, #2, LSYM(ws_t2)
	ldr	w5, [x1], #4
	eor	w5, w5, w3
	str	w5, [x0], #4

LSYM(ws_t2):
	tbz	x2, #1, LSYM(ws_t1)
	ldrh	w5, [x1], #2
	eor	w5, w5, w3
	strh	w5, [x0], #2
	ror	w3, w3, #16

LSYM(ws_t1):
	tbz	x2, #0, LSYM(ws_ret)
	ldrb	w5, [x1]
	eor	w5, w5, w3
	strb	w5, [x0]

LSYM(ws_ret):
	ret
FUNC_END SYM(hw_ws_mask_neon_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
