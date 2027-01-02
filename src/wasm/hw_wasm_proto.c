/*
 * hw_wasm_proto.c - freestanding Wisp v1/v2, 0xE5 THTTP TLV, RFC 6455 WebSocket (SIMD128),
 * HTTP/2 framing, and hex codec aligned with UltravioletDeluxe wisp_proto.wat ABI.
 *
 * Zero host imports. Compiled with clang --target=wasm32 -O3 -msimd128 -mbulk-memory -nostdlib.
 */
#include "hw_wasm_mem.h"

#include <wasm_simd128.h>

// Freestanding bulk-memory definitions so clang never emits undefined libc imports.
void *memcpy(void *dst, const void *src, size_t n) {
	return __builtin_memcpy(dst, src, n);
}

void *memmove(void *dst, const void *src, size_t n) {
	return __builtin_memmove(dst, src, n);
}

void *memset(void *dst, int c, size_t n) {
	return __builtin_memset(dst, c, n);
}

static uint32_t g_heap_ptr = 0;

static uint32_t heap_base_addr(void) {
	return (uint32_t)(uintptr_t)&__heap_base;
}

static uint32_t heap_cur(void) {
	uint32_t base = heap_base_addr();
	if (g_heap_ptr < base) g_heap_ptr = base;
	return g_heap_ptr;
}

HW_WASM_EXPORT("alloc")
uint32_t wasm_alloc(int32_t len) {
	if (len < 0) __builtin_trap();
	uint32_t h = heap_cur();
	uint32_t ptr = (h + 7u) & ~7u;
	if (ptr < h) __builtin_trap();
	uint32_t end = ptr + (uint32_t)len;
	if (end < ptr) __builtin_trap();
	if (!hw_wasm_ensure_range(ptr, (uint32_t)len)) __builtin_trap();
	g_heap_ptr = end;
	return ptr;
}

HW_WASM_EXPORT("hw_alloc")
uint32_t wasm_hw_alloc(int32_t len) {
	return wasm_alloc(len);
}

HW_WASM_EXPORT("reset")
void wasm_reset(void) {
	hw_wasm_tls_reset_pool();
	g_heap_ptr = heap_base_addr();
	__builtin_memset((uint8_t *)(uintptr_t)HW_WASM_SCRATCH_BASE, 0, HW_WASM_SCRATCH_SIZE);
}

HW_WASM_EXPORT("get_result_ptr")
uint32_t wasm_get_result_ptr(int32_t kind) {
	switch (kind) {
	case 0:
		return HW_WASM_RES_WISP;
	case 1:
		return HW_WASM_RES_HTTP;
	case 2:
		return HW_WASM_RES_CHUNKED;
	case 3:
		return HW_WASM_RES_THTTP;
	case 4:
		return HW_WASM_RES_WS;
	case 5:
		return HW_WASM_RES_TLS_H2;
	default:
		return HW_WASM_RES_WISP;
	}
}

HW_WASM_EXPORT("heap_base")
uint32_t wasm_heap_base(void) {
	return heap_base_addr();
}

// ===========================================================================
// 1. Wisp v1/v2 Wire Packet Encoder & Decoder
// ===========================================================================

HW_WASM_EXPORT("wisp_encode_connect")
uint32_t wisp_encode_connect(uint32_t out_ptr, uint32_t sid, uint32_t stream_type, uint32_t port, uint32_t host_ptr,
                             uint32_t host_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0x01;
	hw_wasm_put_le32(out + 1, sid);
	out[5] = (uint8_t)stream_type;
	hw_wasm_put_le16(out + 6, (uint16_t)port);
	if (host_len && host_ptr != out_ptr + 8u) {
		__builtin_memmove(out + 8, (const uint8_t *)(uintptr_t)host_ptr, host_len);
	}
	return 8u + host_len;
}

HW_WASM_EXPORT("wisp_encode_data")
uint32_t wisp_encode_data(uint32_t out_ptr, uint32_t sid, uint32_t data_ptr, uint32_t data_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0x02;
	hw_wasm_put_le32(out + 1, sid);
	if (data_len && data_ptr != out_ptr + 5u) {
		__builtin_memmove(out + 5, (const uint8_t *)(uintptr_t)data_ptr, data_len);
	}
	return 5u + data_len;
}

HW_WASM_EXPORT("wisp_encode_continue")
uint32_t wisp_encode_continue(uint32_t out_ptr, uint32_t sid, uint32_t remaining) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0x03;
	hw_wasm_put_le32(out + 1, sid);
	hw_wasm_put_le32(out + 5, remaining);
	return 9u;
}

HW_WASM_EXPORT("wisp_encode_close")
uint32_t wisp_encode_close(uint32_t out_ptr, uint32_t sid, uint32_t reason) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0x04;
	hw_wasm_put_le32(out + 1, sid);
	out[5] = (uint8_t)reason;
	return 6u;
}

HW_WASM_EXPORT("wisp_encode_credit")
uint32_t wisp_encode_credit(uint32_t out_ptr, uint32_t sid, uint32_t limit_lo, uint32_t limit_hi) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0xe2;
	hw_wasm_put_le32(out + 1, sid);
	hw_wasm_put_le32(out + 5, limit_lo);
	hw_wasm_put_le32(out + 9, limit_hi);
	return 13u;
}

HW_WASM_EXPORT("wisp_encode_upload_credit")
uint32_t wisp_encode_upload_credit(uint32_t out_ptr, uint32_t sid, uint32_t limit_lo, uint32_t limit_hi) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0xe4;
	hw_wasm_put_le32(out + 1, sid);
	hw_wasm_put_le32(out + 5, limit_lo);
	hw_wasm_put_le32(out + 9, limit_hi);
	return 13u;
}

HW_WASM_EXPORT("wisp_encode_client_info")
uint32_t wisp_encode_client_info(uint32_t out_ptr, uint32_t caps_mask, int32_t credit_win) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	uint32_t off = 7;
	out[0] = 0x05;
	hw_wasm_put_le32(out + 1, 0);
	out[5] = 2;
	out[6] = 0;
	if (caps_mask & 4u) {
		out[off] = 0x05;
		hw_wasm_put_le32(out + off + 1, 0);
		off += 5;
	}
	if ((caps_mask & 8u) && credit_win > 0) {
		uint32_t win = (uint32_t)credit_win;
		if (win < 16384u) win = 16384u;
		out[off] = 0xe2;
		hw_wasm_put_le32(out + off + 1, 4);
		hw_wasm_put_le32(out + off + 5, win);
		off += 9;
	}
	if (caps_mask & 32u) {
		out[off] = 0xe5;
		hw_wasm_put_le32(out + off + 1, 2);
		out[off + 5] = 1;
		out[off + 6] = 3;
		off += 7;
	}
	return off;
}

HW_WASM_EXPORT("wisp_encode_info_ext")
uint32_t wisp_encode_info_ext(uint32_t out_ptr, uint32_t ext_id, uint32_t meta_ptr, uint32_t meta_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = (uint8_t)ext_id;
	hw_wasm_put_le32(out + 1, meta_len);
	if (meta_len) __builtin_memmove(out + 5, (const uint8_t *)(uintptr_t)meta_ptr, meta_len);
	return 5u + meta_len;
}

HW_WASM_EXPORT("wisp_encode_wt_frame")
uint32_t wisp_encode_wt_frame(uint32_t out_ptr, uint32_t pkt_ptr, uint32_t pkt_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	hw_wasm_put_le32(out, pkt_len);
	if (pkt_len && pkt_ptr != out_ptr + 4u) {
		__builtin_memmove(out + 4, (const uint8_t *)(uintptr_t)pkt_ptr, pkt_len);
	}
	return 4u + pkt_len;
}

HW_WASM_EXPORT("wisp_decode_wt_frame")
int32_t wisp_decode_wt_frame(uint32_t buf_ptr, uint32_t buf_len) {
	if (buf_len < 4u) return -1;
	uint32_t len = hw_wasm_le32((const uint8_t *)(uintptr_t)buf_ptr);
	if (len > HW_WASM_MAX_WT_FRAME) return -2;
	if (buf_len - 4u < len) return -1;
	return (int32_t)len;
}

HW_WASM_EXPORT("wisp_decode_packet")
int32_t wisp_decode_packet(uint32_t pkt_ptr, uint32_t pkt_len) {
	if (pkt_len < 5u) return -1;
	const uint8_t *pkt = (const uint8_t *)(uintptr_t)pkt_ptr;
	uint32_t *res = (uint32_t *)(uintptr_t)HW_WASM_RES_WISP;
	uint32_t type = pkt[0];
	uint32_t sid = hw_wasm_le32(pkt + 1);
	uint32_t plen = pkt_len - 5u;
	const uint8_t *p = pkt + 5;
	// Inline 3 v128 stores avoid calling memory.fill for the fixed 48-byte result struct.
	v128_t zero = wasm_i32x4_splat(0);
	wasm_v128_store(res, zero);
	wasm_v128_store(res + 4, zero);
	wasm_v128_store(res + 8, zero);
	res[0] = type;
	res[1] = sid;
	res[2] = 5u;
	res[3] = plen;
	switch (type) {
	case 1:
		if (plen < 3u) return -1;
		res[4] = p[0];
		res[5] = hw_wasm_le16(p + 1);
		return (int32_t)type;
	case 2:
		return (int32_t)type;
	case 3:
		if (plen < 4u) return -1;
		res[4] = hw_wasm_le32(p);
		return (int32_t)type;
	case 4:
		res[4] = plen >= 1u ? p[0] : 1u;
		return (int32_t)type;
	case 0xe2:
	case 0xe4:
		if (plen < 8u) return -1;
		res[6] = hw_wasm_le32(p);
		res[7] = hw_wasm_le32(p + 4);
		return (int32_t)type;
	case 5: {
		if (plen < 2u) return (int32_t)type;
		res[4] = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
		if (p[0] == 2u) {
			uint32_t caps = 1u;
			uint32_t up_win = 0u;
			uint32_t slim = 0u;
			uint32_t ext_count = 0u;
			uint32_t off = 2u;
			while (off + 5u <= plen) {
				uint32_t eid = p[off];
				uint32_t elen = hw_wasm_le32(p + off + 1);
				off += 5u;
				if (elen > plen - off) break;
				ext_count++;
				switch (eid) {
				case 0x01:
					caps |= 2u;
					break;
				case 0x02:
					caps |= 256u;
					break;
				case 0x04:
					caps |= 64u;
					res[8] = 5u + off;
					res[9] = elen;
					break;
				case 0x05:
					caps |= 4u;
					break;
				case 0xe1:
					caps |= 512u;
					break;
				case 0xe2:
					caps |= 8u;
					break;
				case 0xe3:
					if (elen >= 4u) {
						caps |= 128u;
						slim = hw_wasm_le32(p + off);
					}
					break;
				case 0xe4:
					if (elen >= 4u) {
						caps |= 16u;
						up_win = hw_wasm_le32(p + off);
					}
					break;
				case 0xe5:
					caps |= 32u;
					break;
				default:
					break;
				}
				off += elen;
			}
			res[5] = caps;
			res[6] = up_win;
			res[7] = slim;
			res[10] = ext_count;
		}
		return (int32_t)type;
	}
	default:
		return (int32_t)type;
	}
}

static const uint8_t *wisp_find_info_ext(const uint8_t *p, uint32_t pkt_len, uint32_t target, uint32_t *out_len) {
	if (pkt_len < 7u || p[0] != 0x05 || hw_wasm_le32(p + 1) != 0u) return NULL;
	uint32_t at = 7u;
	while (at + 5u <= pkt_len) {
		uint32_t id = p[at];
		uint32_t len = hw_wasm_le32(p + at + 1);
		at += 5u;
		if (len > pkt_len - at) break;
		if (id == target) {
			if (out_len) *out_len = len;
			return p + at;
		}
		at += len;
	}
	return NULL;
}

HW_WASM_EXPORT("wisp_names_stream_credit")
int32_t wisp_names_stream_credit(uint32_t pkt_ptr, uint32_t pkt_len) {
	return wisp_find_info_ext((const uint8_t *)(uintptr_t)pkt_ptr, pkt_len, 0xe2u, NULL) != NULL;
}

HW_WASM_EXPORT("wisp_server_stream_limit")
uint32_t wisp_server_stream_limit(uint32_t pkt_ptr, uint32_t pkt_len) {
	uint32_t len = 0;
	const uint8_t *val = wisp_find_info_ext((const uint8_t *)(uintptr_t)pkt_ptr, pkt_len, 0xe3u, &len);
	return (val && len >= 4u) ? hw_wasm_le32(val) : 0u;
}

// ===========================================================================
// 2. 0xE5 Transparent HTTP/S TLV Framing (zero-copy prepend)
// ===========================================================================

HW_WASM_EXPORT("thttp_encode_tlv")
uint32_t thttp_encode_tlv(uint32_t out_ptr, uint32_t tlv_type, uint32_t payload_ptr, uint32_t payload_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = (uint8_t)tlv_type;
	hw_wasm_put_le32(out + 1, payload_len);
	if (payload_len && payload_ptr != out_ptr + 5u) {
		__builtin_memmove(out + 5, (const uint8_t *)(uintptr_t)payload_ptr, payload_len);
	}
	return 5u + payload_len;
}

HW_WASM_EXPORT("thttp_decode_tlv_head")
int32_t thttp_decode_tlv_head(uint32_t buf_ptr, uint32_t buf_len) {
	if (buf_len < 5u) return -1;
	const uint8_t *p = (const uint8_t *)(uintptr_t)buf_ptr;
	uint32_t type = p[0];
	uint32_t len = hw_wasm_le32(p + 1);
	if (len > buf_len - 5u) return -1;
	uint32_t *res = (uint32_t *)(uintptr_t)HW_WASM_RES_THTTP;
	res[0] = type;
	res[1] = len;
	res[2] = 5u;
	res[3] = 5u + len;
	return (int32_t)type;
}

// Combined zero-copy Wisp v2 DATA + 0xE5 THTTP TLV header prepend.
// Zero-copy when payload_ptr == out_ptr + 10.
HW_WASM_EXPORT("wisp_encode_data_thttp_tlv")
uint32_t wisp_encode_data_thttp_tlv(uint32_t out_ptr, uint32_t sid, uint32_t tlv_type, uint32_t payload_ptr,
                                    uint32_t payload_len) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	out[0] = 0x02;
	hw_wasm_put_le32(out + 1, sid);
	out[5] = (uint8_t)tlv_type;
	hw_wasm_put_le32(out + 6, payload_len);
	if (payload_len && payload_ptr != out_ptr + 10u) {
		__builtin_memmove(out + 10, (const uint8_t *)(uintptr_t)payload_ptr, payload_len);
	}
	return 10u + payload_len;
}

// ===========================================================================
// 3. RFC 6455 WebSocket Framing & SIMD128 Mask/Unmask
// ===========================================================================

static inline uint32_t rot_mask_u32(uint32_t mask_key, uint32_t offset) {
	uint32_t sh = (offset & 3u) << 3;
	return sh ? ((mask_key >> sh) | (mask_key << (32u - sh))) : mask_key;
}

static void ws_mask_simd(uint8_t *dst, const uint8_t *src, uint32_t len, uint32_t m32) {
	v128_t vm = wasm_i32x4_splat((int32_t)m32);
	uint32_t i = 0;
	for (; i + 64u <= len; i += 64u) {
		v128_t a = wasm_v128_load(src + i);
		v128_t b = wasm_v128_load(src + i + 16);
		v128_t c = wasm_v128_load(src + i + 32);
		v128_t d = wasm_v128_load(src + i + 48);
		wasm_v128_store(dst + i, wasm_v128_xor(a, vm));
		wasm_v128_store(dst + i + 16, wasm_v128_xor(b, vm));
		wasm_v128_store(dst + i + 32, wasm_v128_xor(c, vm));
		wasm_v128_store(dst + i + 48, wasm_v128_xor(d, vm));
	}
	for (; i + 16u <= len; i += 16u) {
		wasm_v128_store(dst + i, wasm_v128_xor(wasm_v128_load(src + i), vm));
	}
	for (; i + 4u <= len; i += 4u) {
		uint32_t w;
		__builtin_memcpy(&w, src + i, 4);
		w ^= m32;
		__builtin_memcpy(dst + i, &w, 4);
	}
	for (; i < len; i++) {
		dst[i] = (uint8_t)(src[i] ^ (uint8_t)(m32 >> ((i & 3u) << 3)));
	}
}

HW_WASM_EXPORT("ws_unmask_in_place")
void ws_unmask_in_place(uint32_t buf_ptr, uint32_t len, uint32_t mask_key) {
	uint8_t *buf = (uint8_t *)(uintptr_t)buf_ptr;
	ws_mask_simd(buf, buf, len, mask_key);
}

HW_WASM_EXPORT("ws_mask_copy")
void ws_mask_copy(uint32_t dst_ptr, uint32_t src_ptr, uint32_t len, uint32_t mask_key, uint32_t offset) {
	if (len == 0) return;
	uint8_t *dst = (uint8_t *)(uintptr_t)dst_ptr;
	const uint8_t *src = (const uint8_t *)(uintptr_t)src_ptr;
	uint32_t m32 = rot_mask_u32(mask_key, offset);
	if (dst != src && dst > src && (uint32_t)(dst - src) < len) {
		__builtin_memmove(dst, src, len);
		src = dst;
	}
	ws_mask_simd(dst, src, len, m32);
}

HW_WASM_EXPORT("ws_encode_masked_frame")
uint32_t ws_encode_masked_frame(uint32_t out_ptr, uint32_t opcode, uint32_t payload_ptr, uint32_t payload_len,
                                uint32_t mask_key) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	uint32_t off;
	out[0] = (uint8_t)(0x80u | (opcode & 0x0fu));
	if (payload_len < 126u) {
		out[1] = (uint8_t)(0x80u | payload_len);
		off = 2u;
	} else if (payload_len <= 65535u) {
		out[1] = 0x80u | 126u;
		out[2] = (uint8_t)(payload_len >> 8);
		out[3] = (uint8_t)payload_len;
		off = 4u;
	} else {
		out[1] = 0x80u | 127u;
		out[2] = 0;
		out[3] = 0;
		out[4] = 0;
		out[5] = 0;
		out[6] = (uint8_t)(payload_len >> 24);
		out[7] = (uint8_t)(payload_len >> 16);
		out[8] = (uint8_t)(payload_len >> 8);
		out[9] = (uint8_t)payload_len;
		off = 10u;
	}
	hw_wasm_put_le32(out + off, mask_key);
	off += 4u;
	if (payload_len) {
		uint8_t *dst = out + off;
		const uint8_t *src = (const uint8_t *)(uintptr_t)payload_ptr;
		if (dst != src && dst > src && (uint32_t)(dst - src) < payload_len) {
			__builtin_memmove(dst, src, payload_len);
			src = dst;
		}
		ws_mask_simd(dst, src, payload_len, mask_key);
	}
	return off + payload_len;
}

HW_WASM_EXPORT("ws_decode_frame_header")
int32_t ws_decode_frame_header(uint32_t buf_ptr, uint32_t buf_len) {
	if (buf_len < 2u) return 0;
	const uint8_t *buf = (const uint8_t *)(uintptr_t)buf_ptr;
	uint32_t b0 = buf[0];
	uint32_t b1 = buf[1];
	uint32_t fin = b0 >> 7;
	uint32_t opcode = b0 & 0x0fu;
	uint32_t masked = b1 >> 7;
	uint32_t plen = b1 & 0x7fu;
	uint32_t off = 2u;
	uint32_t mask_key = 0u;
	if (plen == 126u) {
		if (buf_len < 4u) return 0;
		plen = ((uint32_t)buf[2] << 8) | (uint32_t)buf[3];
		off = 4u;
	} else if (plen == 127u) {
		if (buf_len < 10u) return 0;
		uint32_t hi = hw_wasm_be32(buf + 2);
		if (hi) return -1;
		plen = hw_wasm_be32(buf + 6);
		if ((int32_t)plen < 0) return -1;
		off = 10u;
	}
	if (masked) {
		if (buf_len < off + 4u) return 0;
		mask_key = hw_wasm_le32(buf + off);
		off += 4u;
	}
	if (plen > buf_len - off) return 0;
	uint32_t total = off + plen;
	uint32_t *res = (uint32_t *)(uintptr_t)HW_WASM_RES_WS;
	res[0] = fin;
	res[1] = opcode;
	res[2] = masked;
	res[3] = mask_key;
	res[4] = off;
	res[5] = plen;
	res[6] = total;
	return (int32_t)total;
}

// ===========================================================================
// 4. HTTP/2 Frame Header Helpers (RFC 9113)
// ===========================================================================

HW_WASM_EXPORT("h2_encode_frame_header")
uint32_t h2_encode_frame_header(uint32_t out_ptr, uint32_t payload_len, uint32_t type, uint32_t flags,
                                uint32_t stream_id) {
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	hw_wasm_put_be32(out, (payload_len << 8) | (type & 0xffu));
	out[4] = (uint8_t)flags;
	hw_wasm_put_be32(out + 5, stream_id & 0x7fffffffu);
	return 9u;
}

HW_WASM_EXPORT("h2_decode_frame_header")
int32_t h2_decode_frame_header(uint32_t buf_ptr, uint32_t buf_len) {
	if (buf_len < 9u) return 0;
	const uint8_t *b = (const uint8_t *)(uintptr_t)buf_ptr;
	uint32_t w0 = hw_wasm_be32(b);
	uint32_t len = w0 >> 8;
	uint32_t *res = (uint32_t *)(uintptr_t)HW_WASM_RES_TLS_H2;
	res[0] = len;
	res[1] = w0 & 0xffu;
	res[2] = b[4];
	res[3] = hw_wasm_be32(b + 5) & 0x7fffffffu;
	if (buf_len < 9u + len) return 0;
	return (int32_t)(9u + len);
}

// Encodes SETTINGS frame (type 0x04, stream 0) with param_count (id:u16le, val:u32le) pairs.
HW_WASM_EXPORT("h2_encode_settings")
uint32_t h2_encode_settings(uint32_t out_ptr, uint32_t out_cap, uint32_t params_ptr, uint32_t param_count) {
	if (param_count > (16u * 1024u * 1024u - 1u) / 6u) return 0;
	uint32_t plen = param_count * 6u;
	uint32_t total = 9u + plen;
	if (out_cap < total || (param_count && !hw_wasm_in_bounds(params_ptr, param_count * 8u))) return 0;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	(void)h2_encode_frame_header(out_ptr, plen, 0x04u, 0x00u, 0u);
	const uint32_t *kv = (const uint32_t *)(uintptr_t)params_ptr;
	for (uint32_t i = 0; i < param_count; i++) {
		uint16_t id = __builtin_bswap16((uint16_t)kv[i * 2u]);
		uint32_t val = kv[i * 2u + 1u];
		uint8_t *p = out + 9u + i * 6u;
		__builtin_memcpy(p, &id, 2);
		hw_wasm_put_be32(p + 2, val);
	}
	return total;
}

HW_WASM_EXPORT("h2_encode_window_update")
uint32_t h2_encode_window_update(uint32_t out_ptr, uint32_t out_cap, uint32_t stream_id, uint32_t increment) {
	if (out_cap < 13u || increment == 0u || increment > 0x7fffffffu) return 0;
	(void)h2_encode_frame_header(out_ptr, 4u, 0x08u, 0x00u, stream_id);
	hw_wasm_put_be32((uint8_t *)(uintptr_t)(out_ptr + 9u), increment & 0x7fffffffu);
	return 13u;
}

HW_WASM_EXPORT("h2_encode_headers")
uint32_t h2_encode_headers(uint32_t out_ptr, uint32_t out_cap, uint32_t stream_id, uint32_t flags, uint32_t hpack_ptr,
                           uint32_t hpack_len) {
	if (stream_id == 0u || hpack_len > (16u * 1024u * 1024u - 1u)) return 0;
	uint32_t total = 9u + hpack_len;
	if (out_cap < total) return 0;
	(void)h2_encode_frame_header(out_ptr, hpack_len, 0x01u, flags, stream_id);
	if (hpack_len && hpack_ptr != out_ptr + 9u) {
		__builtin_memmove((uint8_t *)(uintptr_t)(out_ptr + 9u), (const uint8_t *)(uintptr_t)hpack_ptr, hpack_len);
	}
	return total;
}

// Chrome HTTP/2 client connection preface: 24-byte magic + Chrome SETTINGS + connection WINDOW_UPDATE.
HW_WASM_EXPORT("h2_encode_chrome_preface")
uint32_t h2_encode_chrome_preface(uint32_t out_ptr, uint32_t out_cap) {
	// Pre-encoded: "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n" (24 B) + SETTINGS(len=24, id=1:65536, 2:0, 4:6291456, 6:262144) (33 B)
	// + WINDOW_UPDATE(stream=0, inc=15663105) (13 B) = 70 B exact.
	static const uint8_t chrome_preface[70] = {
	    'P',  'R',  'I',  ' ',  '*',  ' ',  'H',  'T',  'T',  'P',  '/',  '2',  '.',  '0',  '\r', '\n', '\r', '\n',
	    'S',  'M',  '\r', '\n', '\r', '\n', 0x00, 0x00, 0x18, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
	    0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x60, 0x00, 0x00, 0x00, 0x06, 0x00,
	    0x04, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xef, 0x00, 0x01,
	};
	if (out_cap < sizeof(chrome_preface)) return 0;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	// Inline 5 SIMD128 stores (covering 0..69 with overlap at 54..69) avoids V8's memory.copy builtin call.
	wasm_v128_store(out, wasm_v128_load(chrome_preface));
	wasm_v128_store(out + 16, wasm_v128_load(chrome_preface + 16));
	wasm_v128_store(out + 32, wasm_v128_load(chrome_preface + 32));
	wasm_v128_store(out + 48, wasm_v128_load(chrome_preface + 48));
	wasm_v128_store(out + 54, wasm_v128_load(chrome_preface + 54));
	return (uint32_t)sizeof(chrome_preface);
}

// ===========================================================================
// 5. Hex Codec (chacha20_simd.wat ABI parity)
// ===========================================================================

static const char HEX_LOWER[] = "0123456789abcdef";

static inline int hex_val(uint8_t c) {
	if (c >= '0' && c <= '9') return (int)(c - '0');
	if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
	if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
	return -1;
}

HW_WASM_EXPORT("hex_encode")
int32_t hex_encode(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if (!hw_wasm_in_bounds(in_ptr, in_len)) return -1;
	if (in_len > 0x7fffffffu / 2u) return -1;
	if (!hw_wasm_ensure_range(out_ptr, in_len * 2u)) return -1;
	const uint8_t *in = (const uint8_t *)(uintptr_t)in_ptr;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	uint32_t i = 0;
	if (in_len >= 16u && (out + in_len * 2u <= in || out >= in + in_len)) {
		v128_t lut = wasm_v128_load(HEX_LOWER);
		v128_t mask = wasm_i8x16_splat(0x0f);
		for (; i + 16u <= in_len; i += 16u) {
			v128_t v = wasm_v128_load(in + i);
			v128_t hi = wasm_i8x16_swizzle(lut, wasm_u8x16_shr(v, 4));
			v128_t lo = wasm_i8x16_swizzle(lut, wasm_v128_and(v, mask));
			v128_t out0 = wasm_i8x16_shuffle(hi, lo, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
			v128_t out1 = wasm_i8x16_shuffle(hi, lo, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
			wasm_v128_store(out + i * 2u, out0);
			wasm_v128_store(out + i * 2u + 16u, out1);
		}
	}
	for (; i < in_len; i++) {
		uint8_t b = in[i];
		out[i * 2u] = (uint8_t)HEX_LOWER[b >> 4];
		out[i * 2u + 1u] = (uint8_t)HEX_LOWER[b & 15u];
	}
	return (int32_t)(in_len * 2u);
}

HW_WASM_EXPORT("hex_decode")
int32_t hex_decode(uint32_t in_ptr, uint32_t in_len, uint32_t out_ptr) {
	if ((in_len & 1u) != 0) return -1;
	if (!hw_wasm_in_bounds(in_ptr, in_len)) return -1;
	uint32_t out_len = in_len >> 1;
	if (!hw_wasm_ensure_range(out_ptr, out_len)) return -1;
	const uint8_t *in = (const uint8_t *)(uintptr_t)in_ptr;
	uint8_t *out = (uint8_t *)(uintptr_t)out_ptr;
	for (uint32_t i = 0; i < out_len; i++) {
		int hi = hex_val(in[i * 2u]);
		int lo = hex_val(in[i * 2u + 1u]);
		if (hi < 0 || lo < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return (int32_t)out_len;
}
