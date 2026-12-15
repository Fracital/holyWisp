/*
 * holywisp/ffi.h implementation: zero-copy C11 FFI boundary over holyWisp common and server
 * primitives.
 */
#include "holywisp/ffi.h"

#include "holywisp/hw.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "hdr_norm.h"
#include "knet_bridge.h"

#include <stdlib.h>
#include <string.h>

static void ffi_libc_drop(void *ctx, uint8_t *ptr, size_t cap) {
	(void)ctx;
	(void)cap;
	free(ptr);
}

uint32_t hw_ffi_abi_version(void) {
	return HW_FFI_ABI_VERSION;
}

hw_ffi_buf hw_ffi_buf_alloc(size_t cap) {
	hw_ffi_buf buf = {0};
	if (cap == 0) return buf;
	uint8_t *p = malloc(cap);
	if (!p) return buf;
	buf.ptr = p;
	buf.len = 0;
	buf.cap = cap;
	buf.drop_fn = ffi_libc_drop;
	buf.drop_ctx = NULL;
	return buf;
}

void hw_ffi_buf_drop(hw_ffi_buf *buf) {
	if (!buf) return;
	if (buf->drop_fn) buf->drop_fn(buf->drop_ctx, buf->ptr, buf->cap);
	memset(buf, 0, sizeof(*buf));
}

int hw_ffi_wisp_parse(hw_ffi_slice raw, hw_ffi_wisp_packet *out) {
	if (!out || !raw.ptr) return HW_ERR_INVALID;
	hw_wisp_packet pkt;
	int rc = hw_wisp_parse(raw.ptr, raw.len, &pkt);
	if (rc != HW_OK) return rc;
	out->type = pkt.type;
	out->stream_id = pkt.stream_id;
	out->payload.ptr = pkt.payload;
	out->payload.len = pkt.payload_len;
	return HW_OK;
}

size_t hw_ffi_wisp_write_header(hw_ffi_mut_slice out, uint8_t type, uint32_t stream_id) {
	if (!out.ptr || out.len < HW_WISP_HEADER_LEN) return 0;
	hw_wisp_write_header(out.ptr, type, stream_id);
	return HW_WISP_HEADER_LEN;
}

int hw_ffi_ws_mask_inplace(hw_ffi_mut_slice payload, const uint8_t mask[4], size_t offset) {
	if (!mask) return HW_ERR_INVALID;
	if (payload.len == 0) return HW_OK;
	if (!payload.ptr) return HW_ERR_INVALID;
	hw_ws_mask(payload.ptr, payload.len, mask, offset);
	return HW_OK;
}

int hw_ffi_knet_rewrite(hw_ffi_slice in_pkt, hw_ffi_slice client_ip, hw_ffi_mut_slice out_pkt, size_t *out_len) {
	if (!in_pkt.ptr && in_pkt.len > 0) return HW_ERR_INVALID;
	if (!in_pkt.ptr || in_pkt.len < HW_KNET_CONNECT_BASE_LEN || in_pkt.ptr[0] != HW_KNET_CONNECT_RESPONSE) return 0;
	if (!client_ip.ptr || client_ip.len == 0 || client_ip.len > HW_KNET_FORWARDED_MAX) return HW_ERR_INVALID;
	// Reject embedded NUL bytes so the slice length matches what strlen sees in hw_knet_rewrite_connect.
	if (memchr(client_ip.ptr, '\0', client_ip.len) != NULL) return HW_ERR_INVALID;

	char ip_buf[HW_KNET_FORWARDED_MAX + 1];
	memcpy(ip_buf, client_ip.ptr, client_ip.len);
	ip_buf[client_ip.len] = '\0';
	return hw_knet_rewrite_connect(in_pkt.ptr, in_pkt.len, ip_buf, out_pkt.ptr, out_pkt.len, out_len);
}

int hw_ffi_hdr_normalize(hw_ffi_slice raw_http1_head, hw_ffi_mut_slice out_head, size_t *out_len) {
	if (!raw_http1_head.ptr || raw_http1_head.len == 0 || !out_head.ptr || out_head.len == 0) return HW_ERR_INVALID;
	return hw_hdr_normalize_http1_head(raw_http1_head.ptr, raw_http1_head.len, out_head.ptr, out_head.len, out_len);
}
