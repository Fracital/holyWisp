/*
 * holywisp/sha512.h - SHA-512 (FIPS 180-4) for npm integrity verification (SRI) and
 * verify-only Ed25519 (RFC 8032).
 *
 * Pure functions with no state outside their arguments; safe from any thread.
 */
#ifndef HOLYWISP_SHA512_H
#define HOLYWISP_SHA512_H

#include <stddef.h>
#include <stdint.h>

#define HW_SHA384_LEN   48
#define HW_SHA384_BLOCK 128
#define HW_SHA512_LEN   64
#define HW_SHA512_BLOCK 128

typedef struct {
	uint64_t h[8];
	uint64_t len_lo; // bytes hashed so far (low 64 bits)
	uint64_t len_hi; // bytes hashed so far (high 64 bits)
	uint8_t buf[HW_SHA512_BLOCK];
	size_t n; // bytes in buf
} hw_sha512_ctx;

typedef hw_sha512_ctx hw_sha384_ctx;

// Incremental SHA-512. A context may be copied by value to fork a running hash.
void hw_sha512_init(hw_sha512_ctx *c);
void hw_sha512_update(hw_sha512_ctx *c, const void *data, size_t len);
void hw_sha512_final(hw_sha512_ctx *c, uint8_t out[HW_SHA512_LEN]);

// One-shot SHA-512 of data.
void hw_sha512(const void *data, size_t len, uint8_t out[HW_SHA512_LEN]);

// Incremental SHA-384 (FIPS 180-4 section 5.3.4). Reuses the SHA-512 compression function.
void hw_sha384_init(hw_sha384_ctx *c);
void hw_sha384_update(hw_sha384_ctx *c, const void *data, size_t len);
void hw_sha384_final(hw_sha384_ctx *c, uint8_t out[HW_SHA384_LEN]);

// One-shot SHA-384 of data.
void hw_sha384(const void *data, size_t len, uint8_t out[HW_SHA384_LEN]);

#endif
