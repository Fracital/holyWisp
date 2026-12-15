/*
 * holywisp/ffi.h - zero-copy C11 FFI ABI for Rust <-> holyWisp interop.
 *
 * All functions are stateless and safe to call from any thread. Owned buffers (`hw_ffi_buf`)
 * follow single-owner semantics: the holder calls `hw_ffi_buf_drop` once when done.
 */
#ifndef HOLYWISP_FFI_H
#define HOLYWISP_FFI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_FFI_ABI_VERSION 1U

// Borrowed immutable byte slice (maps 1:1 to Rust &[u8]).
typedef struct hw_ffi_slice {
	const uint8_t *ptr;
	size_t len;
} hw_ffi_slice;

// Borrowed mutable byte slice (maps 1:1 to Rust &mut [u8]).
typedef struct hw_ffi_mut_slice {
	uint8_t *ptr;
	size_t len;
} hw_ffi_mut_slice;

// Owned byte buffer that crosses the Rust <-> C boundary without copying.
// The allocator sets `drop_fn` and `drop_ctx`; the consumer releases it via `hw_ffi_buf_drop`.
typedef struct hw_ffi_buf {
	uint8_t *ptr;
	size_t len;
	size_t cap;
	void (*drop_fn)(void *ctx, uint8_t *ptr, size_t cap);
	void *drop_ctx;
} hw_ffi_buf;

// Zero-copy parsed Wisp v1/v2 packet view; `payload.ptr` borrows into the input buffer.
typedef struct hw_ffi_wisp_packet {
	uint8_t type;
	uint32_t stream_id;
	hw_ffi_slice payload;
} hw_ffi_wisp_packet;

// Return the compiled FFI ABI version (`HW_FFI_ABI_VERSION`).
uint32_t hw_ffi_abi_version(void);

// Allocate a C-owned buffer of `cap` bytes with a libc drop callback.
// Returns a zeroed struct (ptr == NULL) if `cap == 0` or allocation fails.
hw_ffi_buf hw_ffi_buf_alloc(size_t cap);

// Invoke `buf->drop_fn` (if set) and zero `*buf` so repeated drops are safe no-ops.
void hw_ffi_buf_drop(hw_ffi_buf *buf);

// Parse a Wisp packet header without copying the payload.
// On success returns 0 and sets `out->payload.ptr = raw.ptr + 5`. Returns HW_ERR_INVALID (-1)
// if `raw` is shorter than 5 bytes or arguments are invalid.
int hw_ffi_wisp_parse(hw_ffi_slice raw, hw_ffi_wisp_packet *out);

// Write a 5-byte Wisp packet header into `out`.
// Returns 5 on success, or 0 if `out.ptr` is NULL or `out.len < 5`.
size_t hw_ffi_wisp_write_header(hw_ffi_mut_slice out, uint8_t type, uint32_t stream_id);

// XOR `payload` in place with `mask`, starting at `offset` in the 4-byte mask cycle.
// Uses holyWisp's AVX2/SIMD WebSocket mask kernel on x86_64.
// Returns 0 on success, HW_ERR_INVALID (-1) on invalid arguments.
int hw_ffi_ws_mask_inplace(hw_ffi_mut_slice payload, const uint8_t mask[4], size_t offset);

// Rewrite a KrunkNative KNET_CONNECT_RESPONSE datagram by replacing any forwarded IP with
// `client_ip`. Safe for in-place rewrite (`in_pkt.ptr == out_pkt.ptr`).
// Returns 1 if rewritten (`*out_len` set), 0 if `in_pkt` is not a KNET_CONNECT_RESPONSE,
// or -1 on invalid arguments, invalid `client_ip`, or insufficient `out_pkt.len`.
int hw_ffi_knet_rewrite(hw_ffi_slice in_pkt, hw_ffi_slice client_ip, hw_ffi_mut_slice out_pkt, size_t *out_len);

// Normalize and deduplicate an HTTP/1.1 response head (status line, headers, and CRLFCRLF).
// Writes the normalized byte length to `*out_len` if non-NULL.
// Returns 0 on success, -1 on malformed input, injection attempt, or insufficient `out_head.len`.
int hw_ffi_hdr_normalize(hw_ffi_slice raw_http1_head, hw_ffi_mut_slice out_head, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
