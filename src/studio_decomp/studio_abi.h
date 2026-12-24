/*
 * studio_abi.h: Cross-target calling convention and ABI macros for
 * reconstructed RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000) C11 code.
 *
 * On x86 (i686-w64-mingw32-gcc and other 32-bit x86 toolchains), these expand
 * to the exact Win32/MSVC calling convention attributes so compiled COFF
 * objects match the original binary ABI. On non-x86 targets such as
 * wasm32-freestanding, they expand to empty tokens so the exact same C11 source
 * compiles cleanly with -Wall -Wextra -Werror.
 */
#ifndef STUDIO_DECOMP_STUDIO_ABI_H
#define STUDIO_DECOMP_STUDIO_ABI_H

#if defined(__i386__)
#define RBX_THISCALL __attribute__((thiscall))
#define RBX_FASTCALL __attribute__((fastcall))
#define RBX_STDCALL  __attribute__((stdcall))
#define RBX_CDECL    __attribute__((cdecl))
#else
#define RBX_THISCALL
#define RBX_FASTCALL
#define RBX_STDCALL
#define RBX_CDECL
#endif

#if defined(__GNUC__) || defined(__clang__)
#define RBX_NOINLINE __attribute__((noinline))
#else
#define RBX_NOINLINE
#endif

/* Win32 TEB ThreadLocalStoragePointer (%fs:0x2c) reader. */
#if defined(__i386__)
static inline void **rbx_abi_get_tls_array(void) {
    void **tls_array;
    __asm__("movl %%fs:0x2c, %0" : "=r"(tls_array));
    return tls_array;
}
#else
extern void **rbx_host_get_tls_array(void);
static inline void **rbx_abi_get_tls_array(void) {
    return rbx_host_get_tls_array();
}
#endif

#endif /* STUDIO_DECOMP_STUDIO_ABI_H */
