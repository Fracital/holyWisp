/* Minimal freestanding declarations for zig cc -target wasm32-freestanding. */
#ifndef STUDIO_DECOMP_WASM_STDIO_H
#define STUDIO_DECOMP_WASM_STDIO_H

#include <stdarg.h>
#include <stddef.h>

typedef struct rbx_wasm_file FILE;

int snprintf(char *buf, size_t size, const char *fmt, ...);
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

#endif /* STUDIO_DECOMP_WASM_STDIO_H */
