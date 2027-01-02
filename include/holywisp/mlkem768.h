/*
 * holywisp/mlkem768.h - Native FIPS 203 ML-KEM-768 (k=3, eta1=2, eta2=2, du=10, dv=4)
 * and SHA-3 / SHAKE primitives with zero external dependencies.
 *
 * Runtime dispatch on x86-64 ELF uses AVX2 NTT / InvNTT / BaseMul (src/common/asm/mlkem768_x64.S)
 * with a portable constant-time C11 fallback.
 *
 * Hybrid TLS 1.3 group X25519MLKEM768 (0x11ec, draft-ietf-tls-ecdhe-mlkem):
 *   Client key_share: ek (1184 B) || x25519_pub (32 B) = 1216 B
 *   Server key_share: ct (1088 B) || x25519_pub (32 B) = 1120 B
 *   Shared secret:    mlkem_ss (32 B) || x25519_ss (32 B) = 64 B
 */
#ifndef HOLYWISP_MLKEM768_H
#define HOLYWISP_MLKEM768_H

#include <stddef.h>
#include <stdint.h>

#define HW_MLKEM768_K         3
#define HW_MLKEM768_N         256
#define HW_MLKEM768_Q         3329
#define HW_MLKEM768_EK_LEN    1184
#define HW_MLKEM768_DK_LEN    2400
#define HW_MLKEM768_CT_LEN    1088
#define HW_MLKEM768_SS_LEN    32
#define HW_MLKEM768_SEED_LEN  32
#define HW_MLKEM768_COINS_LEN 32

#define HW_X25519MLKEM768_GROUP            0x11ec
#define HW_X25519MLKEM768_CLIENT_SHARE_LEN (HW_MLKEM768_EK_LEN + 32)
#define HW_X25519MLKEM768_SERVER_SHARE_LEN (HW_MLKEM768_CT_LEN + 32)
#define HW_X25519MLKEM768_SS_LEN           (HW_MLKEM768_SS_LEN + 32)

// FIPS 202 SHA-3 / SHAKE helpers (zero heap allocation, thread-safe).
void hw_mlkem768_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]);
void hw_mlkem768_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]);
void hw_mlkem768_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
void hw_mlkem768_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);

// Deterministic ML-KEM-768 key generation (FIPS 203 Algorithm 16 / ML-KEM.KeyGen_internal).
void hw_mlkem768_keygen_derand(uint8_t ek[HW_MLKEM768_EK_LEN], uint8_t dk[HW_MLKEM768_DK_LEN],
                               const uint8_t d[HW_MLKEM768_SEED_LEN], const uint8_t z[HW_MLKEM768_SEED_LEN]);

// Randomized ML-KEM-768 key generation using hw_sys_random. Returns 0 or -1.
int hw_mlkem768_keygen(uint8_t ek[HW_MLKEM768_EK_LEN], uint8_t dk[HW_MLKEM768_DK_LEN]);

// Deterministic ML-KEM-768 encapsulation (FIPS 203 Algorithm 17 / ML-KEM.Encaps_internal).
// Validates ek modulus check per FIPS 203 section 7.2. Returns 0 on valid ek, -1 otherwise.
int hw_mlkem768_encaps_derand(uint8_t ct[HW_MLKEM768_CT_LEN], uint8_t ss[HW_MLKEM768_SS_LEN],
                              const uint8_t ek[HW_MLKEM768_EK_LEN], const uint8_t m[HW_MLKEM768_COINS_LEN]);

// Randomized ML-KEM-768 encapsulation using hw_sys_random. Returns 0 or -1.
int hw_mlkem768_encaps(uint8_t ct[HW_MLKEM768_CT_LEN], uint8_t ss[HW_MLKEM768_SS_LEN],
                       const uint8_t ek[HW_MLKEM768_EK_LEN]);

// ML-KEM-768 decapsulation (FIPS 203 Algorithm 18 / ML-KEM.Decaps_internal).
// Constant-time implicit rejection on invalid ciphertext. Returns 0 on valid dk hash check, -1 otherwise.
int hw_mlkem768_decaps(uint8_t ss[HW_MLKEM768_SS_LEN], const uint8_t ct[HW_MLKEM768_CT_LEN],
                       const uint8_t dk[HW_MLKEM768_DK_LEN]);

// 1 when the AVX2 NTT/InvNTT/BaseMul backend is active, 0 for portable C11.
int hw_mlkem768_avx2_active(void);

// Test hook: 1 forces portable C11 fallback, 0 restores auto CPUID dispatch. Returns previous value.
int hw_mlkem768_force_portable(int force);

#endif
