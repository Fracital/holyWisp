/* Minimal freestanding declarations for zig cc -target wasm32-freestanding. */
#ifndef STUDIO_DECOMP_WASM_CTYPE_H
#define STUDIO_DECOMP_WASM_CTYPE_H

int tolower(int c);
int toupper(int c);
int isalnum(int c);
int isalpha(int c);
int isdigit(int c);
int isspace(int c);

#endif /* STUDIO_DECOMP_WASM_CTYPE_H */
