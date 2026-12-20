/*
 * holywisp/ed25519_verify.h - verify-only Ed25519 (RFC 8032).
 *
 * Pure function with no state outside its arguments; safe from any thread.
 */
#ifndef HOLYWISP_ED25519_VERIFY_H
#define HOLYWISP_ED25519_VERIFY_H

#include <stddef.h>
#include <stdint.h>

#define HW_ED25519_PUB_LEN 32
#define HW_ED25519_SIG_LEN 64

// Verify an RFC 8032 Ed25519 signature. Returns 0 when valid, -1 when invalid.
int hw_ed25519_verify(const uint8_t sig[HW_ED25519_SIG_LEN], const uint8_t *msg, size_t msg_len,
                      const uint8_t pub[HW_ED25519_PUB_LEN]);

#endif
