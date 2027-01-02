/*
 * hw_wasm_mem.h - shared linear-memory layout and freestanding helpers for holywisp-client.wasm.
 *
 * Mirrors UltravioletDeluxe wisp_proto.wat:
 *   0..4095    : static metadata / LUT region (untouched by reset)
 *   4096..8191 : fixed result & scratch region (zeroed on reset)
 *     4096..4159 : Wisp decoded packet result struct (kind 0, 64 B)
 *     4160..4223 : HTTP/1.1 response head result struct (kind 1, 64 B)
 *     4224..4287 : chunked decoder state struct (kind 2, 64 B)
 *     4288..4351 : 0xE5 THTTP decoded frame/head result struct (kind 3, 64 B)
 *     4352..4415 : RFC 6455 WebSocket decoded frame header struct (kind 4, 64 B)
 *     4416..4671 : StreamCreditWatch scratch table (256 B)
 *     4672..4735 : ChaCha20 partial-block keystream scratch (64 B)
 *     4736..4863 : Poly1305 / SHA-256 scratch (128 B)
 *     4864..4927 : TLS 1.3 record / H2 frame decode result struct (kind 5, 64 B)
 *   >= 8192    : C shadow stack + .rodata/.data, followed by 8-byte-aligned bump heap (__heap_base)
 */
#ifndef HW_WASM_MEM_H
#define HW_WASM_MEM_H

#include <stddef.h>
#include <stdint.h>

#define HW_WASM_SCRATCH_BASE  4096u
#define HW_WASM_SCRATCH_SIZE  4096u
#define HW_WASM_RES_WISP      4096u
#define HW_WASM_RES_HTTP      4160u
#define HW_WASM_RES_CHUNKED   4224u
#define HW_WASM_RES_THTTP     4288u
#define HW_WASM_RES_WS        4352u
#define HW_WASM_RES_TLS_H2    4864u
#define HW_WASM_MAX_WT_FRAME  (16u * 1024u * 1024u)
#define HW_WASM_MAX_TLS_REC   (16384u + 256u)
#define HW_WASM_PAGE_BYTES    65536u
#define HW_WASM_MAX_MEM_BYTES 0xffff0000u

#define HW_WASM_EXPORT(name) __attribute__((export_name(name)))

extern uint8_t __heap_base;

static inline uint32_t hw_wasm_mem_bytes(void) {
	return (uint32_t)__builtin_wasm_memory_size(0) * HW_WASM_PAGE_BYTES;
}

static inline int hw_wasm_in_bounds(uint32_t ptr, uint32_t len) {
	uint32_t end = ptr + len;
	if (end < ptr) return 0;
	return end <= hw_wasm_mem_bytes();
}

static inline int hw_wasm_ensure_range(uint32_t ptr, uint32_t len) {
	uint32_t end = ptr + len;
	if (end < ptr || end > HW_WASM_MAX_MEM_BYTES) return 0;
	uint32_t cur = hw_wasm_mem_bytes();
	if (end <= cur) return 1;
	uint32_t extra = end - cur;
	uint32_t pages = ((extra - 1u) >> 16) + 1u;
	return __builtin_wasm_memory_grow(0, pages) != (size_t)-1;
}

static inline void hw_wasm_copy(void *dst, const void *src, size_t n) {
	if (n == 0 || dst == src) return;
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	if (d > s && (size_t)(d - s) < n) {
		for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
	} else {
		for (size_t i = 0; i < n; i++) d[i] = s[i];
	}
}

static inline void hw_wasm_zero(void *dst, size_t n) {
	uint8_t *d = (uint8_t *)dst;
	for (size_t i = 0; i < n; i++) d[i] = 0;
}

static inline int hw_wasm_ct_equal(const uint8_t *a, const uint8_t *b, size_t n) {
	uint32_t diff = 0;
	for (size_t i = 0; i < n; i++) diff |= (uint32_t)(a[i] ^ b[i]);
	return diff == 0;
}

static inline uint16_t hw_wasm_le16(const uint8_t *p) {
	uint16_t v;
	__builtin_memcpy(&v, p, 2);
	return v;
}

static inline uint32_t hw_wasm_le32(const uint8_t *p) {
	uint32_t v;
	__builtin_memcpy(&v, p, 4);
	return v;
}

static inline void hw_wasm_put_le16(uint8_t *p, uint16_t v) {
	__builtin_memcpy(p, &v, 2);
}

static inline void hw_wasm_put_le32(uint8_t *p, uint32_t v) {
	__builtin_memcpy(p, &v, 4);
}

static inline uint32_t hw_wasm_be32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint64_t hw_wasm_be64(const uint8_t *p) {
	return ((uint64_t)hw_wasm_be32(p) << 32) | (uint64_t)hw_wasm_be32(p + 4);
}

static inline void hw_wasm_put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline void hw_wasm_put_be64(uint8_t *p, uint64_t v) {
	hw_wasm_put_be32(p, (uint32_t)(v >> 32));
	hw_wasm_put_be32(p + 4, (uint32_t)v);
}

static inline uint32_t hw_wasm_rotl32(uint32_t x, int r) {
	return (x << r) | (x >> (32 - r));
}

static inline uint32_t hw_wasm_rotr32(uint32_t x, int r) {
	return (x >> r) | (x << (32 - r));
}

// Public exported API (declared once per STYLE.md so -Wmissing-prototypes stays clean).
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);

uint32_t wasm_alloc(int32_t len);
uint32_t wasm_hw_alloc(int32_t len);
void wasm_reset(void);
uint32_t wasm_get_result_ptr(int32_t kind);
uint32_t wasm_heap_base(void);

uint32_t wisp_encode_connect(uint32_t out_ptr, uint32_t sid, uint32_t stream_type, uint32_t port, uint32_t host_ptr,
                             uint32_t host_len);
uint32_t wisp_encode_data(uint32_t out_ptr, uint32_t sid, uint32_t data_ptr, uint32_t data_len);
uint32_t wisp_encode_continue(uint32_t out_ptr, uint32_t sid, uint32_t remaining);
uint32_t wisp_encode_close(uint32_t out_ptr, uint32_t sid, uint32_t reason);
uint32_t wisp_encode_credit(uint32_t out_ptr, uint32_t sid, uint32_t limit_lo, uint32_t limit_hi);
uint32_t wisp_encode_upload_credit(uint32_t out_ptr, uint32_t sid, uint32_t limit_lo, uint32_t limit_hi);
uint32_t wisp_encode_client_info(uint32_t out_ptr, uint32_t caps_mask, int32_t credit_win);
uint32_t wisp_encode_info_ext(uint32_t out_ptr, uint32_t ext_id, uint32_t meta_ptr, uint32_t meta_len);
uint32_t wisp_encode_wt_frame(uint32_t out_ptr, uint32_t pkt_ptr, uint32_t pkt_len);
int32_t wisp_decode_wt_frame(uint32_t buf_ptr, uint32_t buf_len);
int32_t wisp_decode_packet(uint32_t pkt_ptr, uint32_t pkt_len);
int32_t wisp_names_stream_credit(uint32_t pkt_ptr, uint32_t pkt_len);
uint32_t wisp_server_stream_limit(uint32_t pkt_ptr, uint32_t pkt_len);

uint32_t thttp_encode_tlv(uint32_t out_ptr, uint32_t tlv_type, uint32_t payload_ptr, uint32_t payload_len);
int32_t thttp_decode_tlv_head(uint32_t buf_ptr, uint32_t buf_len);
uint32_t wisp_encode_data_thttp_tlv(uint32_t out_ptr, uint32_t sid, uint32_t tlv_type, uint32_t payload_ptr,
                                    uint32_t payload_len);

void ws_unmask_in_place(uint32_t buf_ptr, uint32_t len, uint32_t mask_key);
void ws_mask_copy(uint32_t dst_ptr, uint32_t src_ptr, uint32_t len, uint32_t mask_key, uint32_t offset);
uint32_t ws_encode_masked_frame(uint32_t out_ptr, uint32_t opcode, uint32_t payload_ptr, uint32_t payload_len,
                                uint32_t mask_key);
int32_t ws_decode_frame_header(uint32_t buf_ptr, uint32_t buf_len);

uint32_t h2_encode_frame_header(uint32_t out_ptr, uint32_t payload_len, uint32_t type, uint32_t flags,
                                uint32_t stream_id);
int32_t h2_decode_frame_header(uint32_t buf_ptr, uint32_t buf_len);
uint32_t h2_encode_chrome_preface(uint32_t out_ptr, uint32_t out_cap);
uint32_t h2_encode_settings(uint32_t out_ptr, uint32_t out_cap, uint32_t params_ptr, uint32_t param_count);
uint32_t h2_encode_window_update(uint32_t out_ptr, uint32_t out_cap, uint32_t stream_id, uint32_t increment);
uint32_t h2_encode_headers(uint32_t out_ptr, uint32_t out_cap, uint32_t stream_id, uint32_t flags, uint32_t hpack_ptr,
                           uint32_t hpack_len);

int32_t hex_encode(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);
int32_t hex_decode(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);

int32_t chacha20_block(uint32_t key_ptr, uint32_t counter, uint32_t nonce_ptr, uint32_t out_ptr);
int32_t chacha20_xor(uint32_t key_ptr, uint32_t counter, uint32_t nonce_ptr, uint32_t in_ptr, uint32_t in_len,
                     uint32_t out_ptr);
int32_t poly1305_mac(uint32_t key_ptr, uint32_t msg_ptr, uint32_t msg_len, uint32_t tag_out_ptr);
int32_t chacha20_poly1305_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len,
                               uint32_t pt_ptr, uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr);
int32_t chacha20_poly1305_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len,
                               uint32_t ct_ptr, uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr);
int32_t aes128_encrypt_block(uint32_t key_ptr, uint32_t in_ptr, uint32_t out_ptr);
int32_t aes128gcm_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t pt_ptr,
                       uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr);
int32_t aes128gcm_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t ct_ptr,
                       uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr);
int32_t aes256_encrypt_block(uint32_t key_ptr, uint32_t in_ptr, uint32_t out_ptr);
int32_t aes256gcm_seal(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t pt_ptr,
                       uint32_t pt_len, uint32_t ct_out_ptr, uint32_t tag_out_ptr);
int32_t aes256gcm_open(uint32_t key_ptr, uint32_t nonce_ptr, uint32_t aad_ptr, uint32_t aad_len, uint32_t ct_ptr,
                       uint32_t ct_len, uint32_t tag_ptr, uint32_t pt_out_ptr);
int32_t sha256_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);
int32_t hmac_sha256(uint32_t key_ptr, uint32_t key_len, uint32_t msg_ptr, uint32_t msg_len, uint32_t out_ptr);
int32_t hkdf_extract_sha256(uint32_t salt_ptr, uint32_t salt_len, uint32_t ikm_ptr, uint32_t ikm_len,
                            uint32_t prk_out_ptr);
int32_t hkdf_expand_label_sha256(uint32_t secret_ptr, uint32_t label_ptr, uint32_t label_len, uint32_t ctx_ptr,
                                 uint32_t ctx_len, uint32_t out_ptr, uint32_t out_len);
int32_t sha384_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);
int32_t hmac_sha384(uint32_t key_ptr, uint32_t key_len, uint32_t msg_ptr, uint32_t msg_len, uint32_t out_ptr);
int32_t hkdf_extract_sha384(uint32_t salt_ptr, uint32_t salt_len, uint32_t ikm_ptr, uint32_t ikm_len,
                            uint32_t prk_out_ptr);
int32_t hkdf_expand_label_sha384(uint32_t secret_ptr, uint32_t label_ptr, uint32_t label_len, uint32_t ctx_ptr,
                                 uint32_t ctx_len, uint32_t out_ptr, uint32_t out_len);
int32_t tls13_make_nonce(uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi, uint32_t nonce_out_ptr);
int32_t tls13_chacha20_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                   uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr);
int32_t tls13_chacha20_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                   uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr);
int32_t tls13_aes128gcm_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr);
int32_t tls13_aes128gcm_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr);
int32_t tls13_aes256gcm_seal_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t content_type, uint32_t pt_ptr, uint32_t pt_len, uint32_t out_ptr);
int32_t tls13_aes256gcm_open_record(uint32_t key_ptr, uint32_t iv_ptr, uint32_t seq_lo, uint32_t seq_hi,
                                    uint32_t rec_ptr, uint32_t rec_len, uint32_t pt_out_ptr, uint32_t out_ct_ptr);

// Wave 2: X25519 & UV2-compatible hw_tls_* client handshake exports (0 imports).
void hw_dealloc(uint32_t ptr, uint32_t len);
int32_t x25519_scalarmult(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t point_ptr);
int32_t hw_tls_seed(uint32_t seed_ptr, uint32_t seed_len);
uint32_t hw_tls_new(uint32_t host_ptr, uint32_t host_len, uint32_t alpn_flags, uint32_t ech_ptr, uint32_t ech_len);
int32_t hw_tls_set_pin(uint32_t id, uint32_t pin32_ptr);
int32_t hw_tls_set_spki_pin(uint32_t id, uint32_t pin32_ptr);
int32_t hw_tls_set_now_ms(double now_ms);
int32_t hw_tls_last_error(uint32_t id, uint32_t out_ptr, uint32_t out_cap);
int32_t hw_tls_pull_net(uint32_t id, uint32_t out_ptr, uint32_t out_cap);
int32_t hw_tls_feed_net(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_tls_is_handshaking(uint32_t id);
int32_t hw_tls_is_resumed(uint32_t id);
int32_t hw_tls_key_update(uint32_t id, uint32_t request_update);
int32_t hw_tls_cipher(uint32_t id);
int32_t hw_tls_group(uint32_t id);
int32_t hw_tls_alpn(uint32_t id);
int32_t hw_tls_read_app(uint32_t id, uint32_t out_ptr, uint32_t out_cap);
int32_t hw_tls_write_app(uint32_t id, uint32_t in_ptr, uint32_t in_len);
void hw_tls_close(uint32_t id);
void hw_tls_free(uint32_t id);

// Wave 7: streaming / uncapped Brotli + zlib + gzip + raw DEFLATE HTTP body decoders (0 imports).
uint32_t hw_br_stream_new(void);
int32_t hw_br_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_br_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_br_stream_free(uint32_t id);
uint32_t hw_zlib_stream_new(uint32_t mode);
int32_t hw_zlib_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_zlib_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_zlib_stream_free(uint32_t id);

// Wave 8: streaming / capped RFC 8878 Zstd HTTP body decoder (0 imports).
int32_t hw_inflate_zstd(uint32_t src_ptr, uint32_t src_len, uint32_t dst_ptr, uint32_t dst_cap);
uint32_t hw_zstd_stream_new(void);
int32_t hw_zstd_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_zstd_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_zstd_stream_free(uint32_t id);

// Wave 5: SHA3/SHAKE, FIPS 203 ML-KEM-768, P-256 & P-384 ECDHE exports (0 imports).
int32_t sha3_256_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);
int32_t sha3_512_hash(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr);
int32_t shake128_xof(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr, uint32_t out_len);
int32_t shake256_xof(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr, uint32_t out_len);
int32_t mlkem768_keygen(uint32_t d_ptr, uint32_t z_ptr, uint32_t ek_out_ptr, uint32_t dk_out_ptr);
int32_t mlkem768_decaps(uint32_t dk_ptr, uint32_t ct_ptr, uint32_t ss_out_ptr);
int32_t p256_ecdh(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t peer_ptr, uint32_t peer_len);
int32_t p384_ecdh(uint32_t out_ptr, uint32_t scalar_ptr, uint32_t peer_ptr, uint32_t peer_len);

// Internal helpers shared between hw_wasm_crypto.c and hw_wasm_tls.c (not exported).
void hw_wasm_wipe(void *p, size_t n);
void hw_wasm_tls_reset_pool(void);
void hw_wasm_inflate_reset_pool(void);
void hw_wasm_sha3_256_raw(const uint8_t *in, size_t in_len, uint8_t out[32]);
void hw_wasm_sha3_512_raw(const uint8_t *in, size_t in_len, uint8_t out[64]);
void hw_wasm_shake128_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
void hw_wasm_shake256_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
void hw_wasm_mlkem768_keygen_raw(const uint8_t d[32], const uint8_t z[32], uint8_t ek[1184], uint8_t dk[2400]);
void hw_wasm_mlkem768_decaps_raw(const uint8_t dk[2400], const uint8_t ct[1088], uint8_t ss[32]);
int hw_wasm_p256_public_raw(const uint8_t d[32], uint8_t pub[65]);
int hw_wasm_p256_ecdh_raw(const uint8_t d[32], const uint8_t peer[65], uint8_t out_x[32]);
int hw_wasm_p384_public_raw(const uint8_t d[48], uint8_t pub[97]);
int hw_wasm_p384_ecdh_raw(const uint8_t d[48], const uint8_t peer[97], uint8_t out_x[48]);
int hw_wasm_chacha20_raw(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t *in,
                         uint32_t len, uint8_t *out);
void hw_wasm_sha256_raw(const uint8_t *in, uint32_t len, uint8_t out[32]);
void hw_wasm_hmac_sha256_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]);
void hw_wasm_sha384_raw(const uint8_t *in, uint32_t len, uint8_t out[48]);
void hw_wasm_hmac_sha384_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[48]);
int hw_wasm_hkdf_expand_label_raw(const uint8_t secret[32], const char *label, size_t label_len, const uint8_t *ctx,
                                  size_t ctx_len, uint8_t *out, size_t out_len);
int hw_wasm_hkdf_expand_label_sha384_raw(const uint8_t secret[48], const char *label, size_t label_len,
                                         const uint8_t *ctx, size_t ctx_len, uint8_t *out, size_t out_len);
void hw_wasm_tls12_prf_raw(int use_sha384, const uint8_t *secret, size_t secret_len, const char *label,
                           size_t label_len, const uint8_t *seed, size_t seed_len, uint8_t *out, size_t out_len);
int32_t hw_wasm_tls13_seal_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq, uint8_t ctype,
                               const uint8_t *pt, uint32_t pt_len, uint8_t *out);
int32_t hw_wasm_tls13_open_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq,
                               const uint8_t *rec, uint32_t rec_len, uint8_t *pt_out, uint8_t *out_ct,
                               uint32_t *out_consumed);
int32_t hw_wasm_tls12_seal_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq, uint8_t ctype,
                               const uint8_t *pt, uint32_t pt_len, uint8_t *out);
int32_t hw_wasm_tls12_open_raw(uint16_t cipher, const uint8_t *key, const uint8_t iv[12], uint64_t seq,
                               const uint8_t *rec, uint32_t rec_len, uint8_t *pt_out, uint8_t *out_ct,
                               uint32_t *out_consumed);

#endif
