/*
 * holywisp/aead.h - the symmetric ciphers of the QUIC stack (holywisp/quic.h, holywisp/tls13.h):
 * AES-128 with GCM (FIPS 197, NIST SP 800-38D) and ChaCha20-Poly1305 (RFC 8439), plus the raw
 * block functions QUIC's header protection needs (RFC 9001 section 5.4).
 *
 * Which is used for what (docs/webtransport.md, "Cryptography"):
 * - AES-128-GCM and AES-128 header protection protect QUIC Initial packets, which RFC 9001
 *   requires. Their keys are derived from the client's Destination Connection ID, which is on
 *   the wire, so they protect nothing secret.
 * - For the Handshake and 1-RTT keys, where the keys are secret, TLS selects
 *   TLS_AES_128_GCM_SHA256 only where AES runs on the CPU's instructions (hw_aes128gcm_hw), and
 *   TLS_CHACHA20_POLY1305_SHA256 otherwise: the portable AES here is table-free and
 *   constant-time, but several times slower than ChaCha20, and is never chosen for bulk data.
 *   Every code path for secret keys must be constant-time.
 *
 * Every function is pure and thread-safe. Lengths are bytes. Seal writes len bytes of ciphertext
 * followed by the HW_AEAD_TAG-byte tag; open takes ciphertext with its tag and fails (-1, output
 * zeroed) when the tag does not verify. In both, out may equal in (in place) but may not
 * otherwise overlap it.
 */
#ifndef HOLYWISP_AEAD_H
#define HOLYWISP_AEAD_H

#include <stddef.h>
#include <stdint.h>

#define HW_AEAD_TAG   16
#define HW_AEAD_NONCE 12

// 1 when the n bytes at a and b are equal, 0 otherwise, in time that depends only on n.
int hw_ct_equal(const void *a, const void *b, size_t n);

// ---- AES-128 ------------------------------------------------------------------------------
typedef struct {
	uint32_t rk[44]; // expanded key schedule
} hw_aes128;

void hw_aes128_init(hw_aes128 *k, const uint8_t key[16]);
void hw_aes128_encrypt(const hw_aes128 *k, const uint8_t in[16], uint8_t out[16]);

// AES-128-GCM with a 12-byte nonce. init precomputes H and its tables from the key.
typedef struct {
	hw_aes128 aes;
	uint64_t htable[36]; // GHASH multiplication table for H (H^1..H^16 for 512-bit VPCLMULQDQ)
#if defined(__x86_64__)
	// Precomputed byte-swapped AES round keys and reversed GHASH powers (H^16..H^1) with
	// Karatsuba middle operands (h_lo ^ h_hi), eliminating per-packet setup on x86-64.
	uint8_t rk_sw[11 * 16]; // offset 464: 11x 16B round keys in AES-NI/VAES byte order
	uint64_t hp_rev[32];    // offset 640: [H^16..H^13], [H^12..H^9], [H^8..H^5], [H^4..H^1]
	uint64_t hx_rev[32];    // offset 896: hp_rev ^ swap64(hp_rev) for Karatsuba VPCLMULQDQ
#endif
} hw_aes128gcm;

void hw_aes128gcm_init(hw_aes128gcm *g, const uint8_t key[16]);
void hw_aes128gcm_seal(const hw_aes128gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                       const uint8_t *in, size_t len, uint8_t *out);
int hw_aes128gcm_open(const hw_aes128gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                      const uint8_t *in, size_t len, uint8_t *out);

// Part of a plaintext that is somewhere else: bytes [at, at + len) of it are at src.
typedef struct {
	size_t at, len;
	const uint8_t *src;
} hw_aead_piece;

// Seal in place, as hw_aes128gcm_seal with in == out, except that the plaintext's bytes in each
// piece are read from the piece's src (out holds anything there until then): a packet's stream
// data is encrypted from the send buffer straight into the packet, with no copy in between.
// pieces are in order of at, do not overlap each other, lie within len and do not overlap out.
void hw_aes128gcm_seal_pieces(const hw_aes128gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                              size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces, size_t npieces);

// 1 when AES-128 and AES-128-GCM here run on the CPU's AES and carry-less multiply instructions
// (AES-NI and PCLMULQDQ on x86-64), so that AES-128-GCM is fit for bulk data; 0 when they run the
// portable bitsliced code, as on every other architecture. The same answer on every thread for
// the life of the process (but for a test that forces the base kernels, aead_internal.h).
int hw_aes128gcm_hw(void);

// ---- AES-256 ------------------------------------------------------------------------------
typedef struct {
	uint32_t rk[60]; // expanded 14-round key schedule
} hw_aes256;

void hw_aes256_init(hw_aes256 *k, const uint8_t key[32]);
void hw_aes256_encrypt(const hw_aes256 *k, const uint8_t in[16], uint8_t out[16]);

// AES-256-GCM with a 12-byte nonce. init precomputes H, its GHASH powers, and byte-swapped keys.
typedef struct {
	hw_aes256 aes;       // offset 0: 240 B
	uint64_t htable[36]; // offset 240: 288 B (H^1..H^16 for VPCLMULQDQ / portable GHASH)
#if defined(__x86_64__)
	uint8_t rk_sw[15 * 16]; // offset 528: 240 B (15x 16B round keys in AES-NI/VAES byte order)
	uint64_t hp_rev[32];    // offset 768: 256 B ([H^16..H^13], [H^12..H^9], [H^8..H^5], [H^4..H^1])
	uint64_t hx_rev[32];    // offset 1024: 256 B (hp_rev ^ swap64(hp_rev) for Karatsuba VPCLMULQDQ)
#endif
} hw_aes256gcm;

void hw_aes256gcm_init(hw_aes256gcm *g, const uint8_t key[32]);
void hw_aes256gcm_seal(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                       const uint8_t *in, size_t len, uint8_t *out);
int hw_aes256gcm_open(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad, size_t aad_len,
                      const uint8_t *in, size_t len, uint8_t *out);
void hw_aes256gcm_seal_pieces(const hw_aes256gcm *g, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                              size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces, size_t npieces);

// 1 when AES-256-GCM runs on hardware AES instructions (VAES-512 or AES-NI + PCLMULQDQ), 0 on
// portable constant-time C11 fallback.
int hw_aes256gcm_hw(void);

// Test hook: force AES-256-GCM backend level (-1 = auto, 0 = portable C11, 1 = AES-NI, 2 = VAES-512).
// Returns the previous forced setting.
int hw_aes256gcm_force_level(int level);

// ---- ChaCha20-Poly1305 --------------------------------------------------------------------
// The ChaCha20 keystream XORed into len bytes, starting at block counter (RFC 8439 2.4).
// QUIC header protection calls it with the first four sample bytes as the counter and the
// other twelve as the nonce over five zero bytes.
void hw_chacha20_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *in,
                     uint8_t *out, size_t len);

// The Poly1305 one-time authenticator of len bytes under a 32-byte one-time key (RFC 8439 2.5).
// The AEAD below uses it internally; it is public for its RFC vectors.
void hw_poly1305(const uint8_t key[32], const uint8_t *msg, size_t len, uint8_t tag[HW_AEAD_TAG]);

void hw_chacha20poly1305_seal(const uint8_t key[32], const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                              size_t aad_len, const uint8_t *in, size_t len, uint8_t *out);
// Seal in place, as hw_chacha20poly1305_seal with in == out, except that the plaintext's bytes
// in each piece are read from the piece's src (out holds anything there until then): a packet's
// stream data is encrypted from the send buffer straight into the packet, with no copy in between.
// pieces are in order of at, do not overlap each other, lie within len and do not overlap out.
void hw_chacha20poly1305_seal_pieces(const uint8_t key[32], const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                                     size_t aad_len, uint8_t *out, size_t len, const hw_aead_piece *pieces,
                                     size_t npieces);
int hw_chacha20poly1305_open(const uint8_t key[32], const uint8_t nonce[HW_AEAD_NONCE], const uint8_t *aad,
                             size_t aad_len, const uint8_t *in, size_t len, uint8_t *out);

#endif
