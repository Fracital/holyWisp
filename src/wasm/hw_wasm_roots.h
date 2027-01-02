/*
 * hw_wasm_roots.h - compact built-in WebPKI CA trust store for holywisp-client.wasm.
 * Generated from /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem.
 */
#ifndef HW_WASM_ROOTS_H
#define HW_WASM_ROOTS_H

#include <stddef.h>
#include <stdint.h>

enum {
	HW_ROOT_KEY_RSA = 1,
	HW_ROOT_KEY_EC_P256 = 2,
	HW_ROOT_KEY_EC_P384 = 3,
	HW_ROOT_KEY_EC_P521 = 4,
	HW_ROOT_KEY_ED25519 = 5,
};

typedef struct hw_wasm_root {
	uint8_t subject_sha256[32];
	uint8_t key_type;
	uint8_t exp_flag;
	uint16_t key_len;
	uint16_t exp_len;
	uint16_t data_off;
} hw_wasm_root;

extern const hw_wasm_root hw_wasm_roots[];
extern const size_t hw_wasm_roots_count;
extern const uint8_t hw_wasm_roots_blob[];
extern const size_t hw_wasm_roots_blob_size;

int hw_wasm_roots_find_subject(const uint8_t subject_sha256[32], int start_idx);
int hw_wasm_roots_get_key(size_t idx, uint8_t *out_type, const uint8_t **out_key, size_t *out_key_len,
                          const uint8_t **out_e, size_t *out_e_len);

#endif
