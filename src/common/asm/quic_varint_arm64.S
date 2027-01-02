/*
 * src/common/asm/quic_varint_arm64.S - branchless clz/rev QUIC varint codec (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu/musl) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A instructions only (no optional extensions required).
 *
 * C declarations:
 *   size_t hw_qw_varint_len_asm(uint64_t v);
 *   size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v);
 *   size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v);
 *
 * Only caller-saved registers are used; no stack frame; x18 is never touched.
 */
#if defined(__aarch64__) && !defined(HW_NO_ASM)

#include "asm_macros.h"

.arch armv8-a

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_len_asm(uint64_t v)
 *   x0 = v -> returns 1, 2, 4, or 8.
 *
 * clz(0) == 64 works directly without orr #1:
 *   tag = (clz < 58) + (clz < 50) + (clz < 34); return 1 << tag.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_len_asm), 4
	clz	x0, x0
	cmp	x0, #58
	cset	w1, lo
	cmp	x0, #50
	cinc	w1, w1, lo
	cmp	x0, #34
	cinc	w1, w1, lo
	mov	w0, #1
	lsl	w0, w0, w1
	ret
FUNC_END SYM(hw_qw_varint_len_asm)

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v)
 *   x0 = p, x1 = cap, x2 = v -> returns bytes written (1, 2, 4, 8) or 0.
 *
 * Fast path (cap >= 8): branchless on encoding width (single 8B store),
 * eliminating the 4-way width branch mispredict on mixed varints.
 * Short path (cap < 8): writes exact 1, 2, or 4 bytes; never writes past p + cap.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_put_asm), 4
	cmp	x1, #8
	b.lo	LSYM(put_short)
	lsr	x3, x2, #62
	cbnz	x3, LSYM(put_zero)

	clz	x3, x2
	cmp	x3, #58
	cset	w4, lo
	cmp	x3, #50
	cinc	w4, w4, lo
	cmp	x3, #34
	cinc	w4, w4, lo		/* x4 = tag in 0..3 */

	mov	w5, #1
	lsl	w5, w5, w4		/* w5 = len in {1, 2, 4, 8} */
	lsl	w6, w4, #3		/* w6 = 8 * tag */
	movz	w7, #0x3038
	movk	w7, #0x0020, lsl #16	/* shift table: {56, 48, 32, 0} */
	lsr	w6, w7, w6
	lsl	x2, x2, x6		/* v << shift */
	orr	x2, x2, x4, lsl #62	/* (tag << 62) | (v << shift) */
	rev	x2, x2
	str	x2, [x0]
	mov	x0, x5
	ret

LSYM(put_short):
	clz	x3, x2
	cmp	x3, #58
	b.hs	LSYM(put_s1)
	cmp	x3, #50
	b.hs	LSYM(put_s2)
	cmp	x3, #34
	b.lo	LSYM(put_zero)
	cmp	x1, #4
	b.lo	LSYM(put_zero)
	orr	w2, w2, #0x80000000
	rev	w2, w2
	str	w2, [x0]
	mov	x0, #4
	ret
LSYM(put_s2):
	cmp	x1, #2
	b.lo	LSYM(put_zero)
	orr	w2, w2, #0x4000
	rev16	w2, w2
	strh	w2, [x0]
	mov	x0, #2
	ret
LSYM(put_s1):
	cbz	x1, LSYM(put_zero)
	strb	w2, [x0]
	mov	x0, #1
	ret
LSYM(put_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_qw_varint_put_asm)

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v)
 *   x0 = p, x1 = len, x2 = v -> returns bytes read (1, 2, 4, 8) or 0.
 *
 * Fast path (len >= 8): single 8-byte load, zero redundant length checks.
 * Short path (len < 8): loads exact 1, 2, or 4 bytes (zero overread).
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_get_asm), 4
	cmp	x1, #8
	b.lo	LSYM(get_short)

	ldr	x3, [x0]
	ldrb	w4, [x0]		/* runs in parallel with ldr x3 + rev x3 */
	rev	x3, x3
	lsr	w4, w4, #6		/* tag = p[0] >> 6 in 0..3 */
	mov	w5, #1
	lsl	x5, x5, x4		/* n = 1 << tag in {1, 2, 4, 8} */
	lsl	x3, x3, #2		/* drop top 2-bit tag */
	mov	w6, #66
	sub	w6, w6, w5, lsl #3	/* {58, 50, 34, 2} */
	lsr	x3, x3, x6
	str	x3, [x2]
	mov	x0, x5
	ret

LSYM(get_short):
	cbz	x1, LSYM(get_zero)
	ldrb	w3, [x0]
	lsr	w4, w3, #6
	mov	w5, #1
	lsl	x5, x5, x4
	cmp	x1, x5
	b.lo	LSYM(get_zero)
	cmp	w4, #1
	b.lo	LSYM(get_s1)
	b.eq	LSYM(get_s2)
	ldr	w3, [x0]
	rev	w3, w3
	and	w3, w3, #0x3fffffff
	str	x3, [x2]
	mov	x0, #4
	ret
LSYM(get_s2):
	ldrh	w3, [x0]
	rev16	w3, w3
	and	w3, w3, #0x3fff
	str	x3, [x2]
	mov	x0, #2
	ret
LSYM(get_s1):
	str	x3, [x2]
	mov	x0, #1
	ret
LSYM(get_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_qw_varint_get_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
