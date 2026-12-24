/* Minimal freestanding declarations for zig cc -target wasm32-freestanding. */
#ifndef STUDIO_DECOMP_WASM_STDLIB_H
#define STUDIO_DECOMP_WASM_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);

#endif /* STUDIO_DECOMP_WASM_STDLIB_H */
