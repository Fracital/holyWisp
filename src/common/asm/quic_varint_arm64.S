/*
 * src/common/asm/quic_varint_arm64.S - branchless clz/rev QUIC varint codec (AArch64).
 *
 * Supports both Linux ELF (aarch64-linux-gnu) and macOS Mach-O (aarch64-macos).
 * Uses base ARMv8-A instructions only (no optional extensions required).
 *
 * C declarations:
 *   size_t hw_qw_varint_len_asm(uint64_t v);
 *   size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v);
 *   size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v);
 *
 * Runtime feature detection:
 *   None required beyond AArch64 baseline (clz, rev, rev16 are mandatory in ARMv8-A).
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
 * q = (65 - clz(v | 1)) >> 3 is in 0..8:
 *   q=0 (v < 2^6) -> 1, q=1 (v < 2^14) -> 2, q=2..3 (v < 2^30) -> 4, q=4..8 -> 8.
 * Nibble lookup in 0x888884421 gives the byte width with zero branches and zero loads.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_len_asm), 4
	orr	x0, x0, #1
	clz	x0, x0
	mov	w1, #65
	sub	w1, w1, w0
	lsr	w1, w1, #3
	lsl	w1, w1, #2
	movz	x0, #0x4421
	movk	x0, #0x8888, lsl #16
	movk	x0, #0x0008, lsl #32
	lsr	x0, x0, x1
	and	x0, x0, #0xf
	ret
FUNC_END SYM(hw_qw_varint_len_asm)

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_put_asm(uint8_t *p, size_t cap, uint64_t v)
 *   x0 = p, x1 = cap, x2 = v -> returns bytes written (1, 2, 4, 8) or 0.
 *
 * 2-bit tag table 0x3ffa4 maps q = (65 - clz(v | 1)) >> 3 to tag in {0, 1, 2, 3}.
 * len = 1 << tag. Never writes past p + len.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_put_asm), 4
	lsr	x3, x2, #62
	cbnz	x3, LSYM(put_zero)

	orr	x3, x2, #1
	clz	x3, x3
	mov	w4, #65
	sub	w4, w4, w3
	lsr	w4, w4, #3		/* w4 = q in 0..8 */
	lsl	w5, w4, #1		/* w5 = 2 * q */
	movz	w4, #0xffa4
	movk	w4, #0x0003, lsl #16
	lsr	w4, w4, w5
	and	w4, w4, #3		/* x4 = tag in 0..3 */

	mov	w5, #1
	lsl	x5, x5, x4		/* x5 = len in {1, 2, 4, 8} */
	cmp	x1, x5
	b.lo	LSYM(put_zero)

	lsl	w6, w5, #3		/* w6 = 8 * len in {8, 16, 32, 64} */
	sub	w7, w6, #2		/* w7 = 8 * len - 2 in {6, 14, 30, 62} */
	lsl	x4, x4, x7
	orr	x4, x4, x2
	rev	x4, x4
	neg	w6, w6			/* w6 & 63 == 64 - 8 * len (56, 48, 32, 0) */
	lsr	x4, x4, x6

	cmp	w5, #4
	b.eq	LSYM(put_s4)
	b.hi	LSYM(put_s8)
	cmp	w5, #2
	b.eq	LSYM(put_s2)
	strb	w4, [x0]
	mov	x0, x5
	ret
LSYM(put_s2):
	strh	w4, [x0]
	mov	x0, x5
	ret
LSYM(put_s4):
	str	w4, [x0]
	mov	x0, x5
	ret
LSYM(put_s8):
	str	x4, [x0]
	mov	x0, x5
	ret
LSYM(put_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_qw_varint_put_asm)

/* --------------------------------------------------------------------------
 * size_t hw_qw_varint_get_asm(const uint8_t *p, size_t len, uint64_t *v)
 *   x0 = p, x1 = len, x2 = v -> returns bytes read (1, 2, 4, 8) or 0.
 *
 * Uses a single unaligned 8-byte load + rev + shift when len >= 8 (zero overread).
 * When len < 8, loads the exact 1, 2, or 4 bytes.
 * -------------------------------------------------------------------------- */
FUNC_START SYM(hw_qw_varint_get_asm), 4
	cbz	x1, LSYM(get_zero)

	ldrb	w3, [x0]
	lsr	w4, w3, #6		/* tag = p[0] >> 6 in 0..3 */
	mov	w5, #1
	lsl	x5, x5, x4		/* n = 1 << tag in {1, 2, 4, 8} */
	cmp	x1, x5
	b.lo	LSYM(get_zero)

	cmp	x1, #8
	b.lo	LSYM(get_short)

	ldr	x3, [x0]
	rev	x3, x3
	lsl	x3, x3, #2		/* drop top 2-bit tag */
	mov	w6, #66
	sub	w6, w6, w5, lsl #3	/* 58, 50, 34, 2 for n = 1, 2, 4, 8 */
	lsr	x3, x3, x6
	str	x3, [x2]
	mov	x0, x5
	ret

LSYM(get_short):
	cmp	w5, #2
	b.eq	LSYM(get_s2)
	b.hi	LSYM(get_s4)
	and	w3, w3, #0x3f
	str	x3, [x2]
	mov	x0, #1
	ret
LSYM(get_s2):
	ldrh	w3, [x0]
	rev16	w3, w3
	and	w3, w3, #0x3fff
	str	x3, [x2]
	mov	x0, #2
	ret
LSYM(get_s4):
	ldr	w3, [x0]
	rev	w3, w3
	and	w3, w3, #0x3fffffff
	str	x3, [x2]
	mov	x0, #4
	ret
LSYM(get_zero):
	mov	x0, #0
	ret
FUNC_END SYM(hw_qw_varint_get_asm)

GNU_STACK_NOTE

#endif /* __aarch64__ && !HW_NO_ASM */
