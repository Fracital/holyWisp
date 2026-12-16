/*
 * holywisp/stomp_edge.h - C-ABI v1 for STomp server-side 1-RTT Page Bundler (libstomp_edge.so).
 *
 * Shared contract between holyWisp (C11 edge host) and powerMouse's Rust bundler
 * (rust/stomp-edge -> libstomp_edge.so). Loaded via atomic copy+dlopen with refcounted
 * zero-downtime HMR (no dropped Wisp/QUIC connections on reload).
 */
#ifndef HOLYWISP_STOMP_EDGE_H
#define HOLYWISP_STOMP_EDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_STOMP_EDGE_ABI_VERSION 1U

// Page Bundle v1 wire constants (over Wisp stream type HW_STREAM_PAGE_BUNDLE=0x05 or HTTP POST).
#define HW_PB_WIRE_VERSION  1U
#define HW_PB_KEY_LEN       16U
#define HW_PB_RESP_XOR_MASK 0x5AU
#define HW_PB_MAX_REQ_BYTES (2U * 1024U * 1024U)

// Entry types in streamed response frames.
#define HW_PB_ENTRY_HTML          0x01U
#define HW_PB_ENTRY_CSS           0x02U
#define HW_PB_ENTRY_JS            0x03U
#define HW_PB_ENTRY_FONT          0x04U
#define HW_PB_ENTRY_ICON          0x05U
#define HW_PB_ENTRY_CACHE_HIT_ACK 0x06U
#define HW_PB_ENTRY_TRAILER       0xFFU

// Streaming chunk callback invoked by libstomp_edge.so as HTML + subresources finish fetching.
// Return 0 to continue, or non-zero to abort bundling (e.g. client disconnected).
typedef int (*hw_stomp_emit_fn)(void *ud, const uint8_t *chunk, size_t len, int is_final);

// Host services vtable provided by holyWisp to libstomp_edge.so at init().
typedef struct hw_stomp_edge_host_v1 {
	uint32_t abi_version; // HW_STOMP_EDGE_ABI_VERSION
	void *host_ctx;

	// SSRF egress check: returns 1 if ip_str is allowed (public unicast), 0 if blocked, -1 on parse error.
	int (*egress_check_addr)(void *host_ctx, const char *ip_str);

	// Optional shared edge Redis get/set for subresource caching.
	// redis_get: returns 0 and malloc'd *val_out (caller frees via free_fn or libc free), -1 on miss/error.
	int (*redis_get)(void *host_ctx, const char *key, char **val_out, size_t *len_out);
	int (*redis_set)(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms);
	void (*free_buf)(void *ptr);

	// Structured host logger (level: 0=debug, 1=info, 2=warn, 3=error).
	void (*log)(void *host_ctx, int level, const char *msg);
} hw_stomp_edge_host_v1;

// Plugin vtable exported by libstomp_edge.so via:
//   const hw_stomp_edge_v1 *hw_stomp_edge_v1_entry(void);
typedef struct hw_stomp_edge_v1 {
	uint32_t abi_version; // Must be HW_STOMP_EDGE_ABI_VERSION

	void *(*init)(const hw_stomp_edge_host_v1 *host, const char *config_json, char *err, size_t err_cap);

	int (*bundle_page)(void *state, const uint8_t *req_buf, size_t req_len, const char *client_ip,
	                   hw_stomp_emit_fn emit_chunk, void *emit_ud, char *err, size_t err_cap);

	void (*destroy)(void *state);
} hw_stomp_edge_v1;

typedef const hw_stomp_edge_v1 *(*hw_stomp_edge_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif
