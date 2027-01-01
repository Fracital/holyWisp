/*
 * src/common/asm/asm_macros.h - shared ELF (Linux) and Mach-O (macOS Apple Silicon)
 * GNU assembler macros for AArch64 kernels.
 *
 * Runtime CPU feature detection hooks for callers:
 *   Linux  (__linux__): #include <sys/auxv.h>
 *                       unsigned long hwcap = getauxval(AT_HWCAP);
 *                       Check HWCAP_AES, HWCAP_PMULL, HWCAP_SHA2, HWCAP_ASIMD.
 *   macOS  (__APPLE__): #include <sys/sysctl.h>
 *                       sysctlbyname("hw.optional.arm.FEAT_AES", &v, &n, NULL, 0)
 *                       sysctlbyname("hw.optional.arm.FEAT_PMULL", &v, &n, NULL, 0)
 *                       sysctlbyname("hw.optional.arm.FEAT_SHA256", &v, &n, NULL, 0)
 *                       (Apple Silicon guarantees ASIMD/NEON; FEAT_AES/PMULL/SHA256 are also present.)
 *
 * Calling convention invariant:
 *   AAPCS64 on both Linux ELF and Darwin Mach-O passes integer/pointer arguments in x0..x7
 *   and returns in x0/x1. Register x18 is reserved on Darwin and must never be modified.
 *   Stack pointer sp must stay 16-byte aligned at all times.
 */
#ifndef HOLYWISP_ASM_MACROS_H
#define HOLYWISP_ASM_MACROS_H

#if defined(__APPLE__)
#define SYM(name)      _##name
#define LSYM(name)     L##name
#define RODATA_SECTION .section __TEXT,__const
#define GNU_STACK_NOTE
#else
#define SYM(name)      name
#define LSYM(name)     .L##name
#define RODATA_SECTION .section .rodata
#if defined(__ELF__)
#define GNU_STACK_NOTE .section .note.GNU-stack,"",%progbits
#else
#define GNU_STACK_NOTE
#endif
#endif

#if defined(__ASSEMBLER__)

/* Begin an exported AArch64 function aligned to 2^align_log2 bytes. */
.macro FUNC_START name, align_log2=4
	.text
	.p2align \align_log2
	.globl \name
#if !defined(__APPLE__)
	.type \name, %function
#endif
\name:
.endm

/* End an exported AArch64 function (emits ELF .size metadata when supported). */
.macro FUNC_END name
#if !defined(__APPLE__)
	.size \name, .-\name
#endif
.endm

/* Load the address of a local or global symbol into reg (PC-relative, PIC-safe). */
.macro LOAD_ADDR reg, sym
#if defined(__APPLE__)
	adrp	\reg, \sym@PAGE
	add	\reg, \reg, \sym@PAGEOFF
#else
	adrp	\reg, \sym
	add	\reg, \reg, :lo12:\sym
#endif
.endm

#endif /* __ASSEMBLER__ */

#endif /* HOLYWISP_ASM_MACROS_H */
