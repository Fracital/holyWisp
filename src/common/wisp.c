/*
 * holywisp/wisp.h implementation.
 */
#include "holywisp/wisp.h"

#include "holywisp/hw.h"

#include <string.h>

static inline uint16_t wisp_rd16_le(const uint8_t *p) {
	uint16_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap16(v);
#endif
	return v;
}

static inline uint32_t wisp_rd32_le(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

static inline uint64_t wisp_rd64_le(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}

static inline void wisp_wr16_le(uint8_t *p, uint16_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap16(v);
#endif
	memcpy(p, &v, sizeof(v));
}

static inline void wisp_wr32_le(uint8_t *p, uint32_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	memcpy(p, &v, sizeof(v));
}

static inline void wisp_wr64_le(uint8_t *p, uint64_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	memcpy(p, &v, sizeof(v));
}

static inline uint32_t wisp_rd32_be(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

int hw_wisp_parse(const uint8_t *data, size_t len, hw_wisp_packet *p) {
	if (HW_UNLIKELY(len < HW_WISP_HEADER_LEN)) return HW_ERR_INVALID;
	p->type = data[0];
	p->stream_id = wisp_rd32_le(data + 1);
	p->payload = data + HW_WISP_HEADER_LEN;
	p->payload_len = len - HW_WISP_HEADER_LEN;
	return HW_OK;
}

int hw_wisp_parse_connect(const hw_wisp_packet *p, hw_wisp_connect *out) {
	if (HW_UNLIKELY(p->payload_len < 3)) return HW_ERR_INVALID;
	out->stream_type = p->payload[0];
	out->port = wisp_rd16_le(p->payload + 1);
	out->host = (const char *)p->payload + 3;
	out->host_len = p->payload_len - 3;
	return HW_OK;
}

int hw_wisp_parse_info(const hw_wisp_packet *p, hw_wisp_info *out) {
	if (HW_UNLIKELY(p->payload_len < 2)) return HW_ERR_INVALID;
	memset(out, 0, sizeof(*out));
	out->major = p->payload[0];
	out->minor = p->payload[1];
	const uint8_t *d = p->payload + 2;
	size_t left = p->payload_len - 2;
	while (left > 0) {
		if (HW_UNLIKELY(left < 5)) return HW_ERR_INVALID;
		uint8_t id = d[0];
		uint32_t meta_len = wisp_rd32_le(d + 1);
		d += 5;
		left -= 5;
		if (HW_UNLIKELY(meta_len > left)) return HW_ERR_INVALID;
		const uint8_t *meta = d;
		switch (id) {
		case HW_EXT_UDP:
			out->has_udp = 1;
			break;
		case HW_EXT_STREAM_CONFIRM:
			out->has_stream_confirm = 1;
			break;
		case HW_EXT_MOTD:
			out->motd = (const char *)meta;
			out->motd_len = meta_len;
			break;
		case HW_EXT_PASSWORD:
			out->has_password = 1;
			if (meta_len == 1) {
				// server -> client: one byte, "required"
				out->password_required = meta[0] != 0;
			} else if (meta_len >= 1) {
				// client -> server: u8 username length, username, password
				size_t ulen = meta[0];
				if (1 + ulen > meta_len) return HW_ERR_INVALID;
				out->user = (const char *)meta + 1;
				out->user_len = ulen;
				out->pass = (const char *)meta + 1 + ulen;
				out->pass_len = meta_len - 1 - ulen;
			}
			break;
		case HW_EXT_LANES:
			// The count is the first byte; a longer meta is for later and its rest is skipped.
			if (meta_len >= 1) out->lanes = meta[0];
			break;
		case HW_EXT_CREDIT:
			// The server's is empty; the client's starts with its window, and the rest is for later.
			out->has_credit = 1;
			if (meta_len >= 4) {
				out->has_credit_window = 1;
				out->credit_window = wisp_rd32_le(meta);
			}
			break;
		case HW_EXT_STREAM_LIMIT:
			// The client's is empty; the server's starts with the limit, and the rest is for later.
			out->has_stream_limit = 1;
			if (meta_len >= 4) {
				out->has_max_streams = 1;
				out->max_streams = wisp_rd32_le(meta);
			}
			break;
		case HW_EXT_UPLOAD_CREDIT:
			// The client's is empty; the server's starts with its window, and the rest is for later.
			out->has_upload_credit = 1;
			if (meta_len >= 4) {
				out->has_upload_window = 1;
				out->upload_window = wisp_rd32_le(meta);
			}
			break;
		case HW_EXT_TRANSPARENT_HTTP:
			// The client's is empty; the server's starts with version(u8) and flags(u8).
			out->has_transparent_http = 1;
			if (meta_len >= 1) out->transparent_http_ver = meta[0];
			if (meta_len >= 2) out->transparent_http_flags = meta[1];
			break;
		case HW_EXT_VLAN:
			if (meta_len >= 2) {
				out->has_vlan = 1;
				out->vlan_version = meta[0];
				out->vlan_flags = meta[1];
			}
			if (meta_len >= 7) {
				out->has_vlan_prefix = 1;
				out->vlan_prefix = wisp_rd32_be(meta + 2);
				out->vlan_prefix_len = meta[6];
			}
			break;
		case HW_EXT_PAGE_BUNDLE:
			// The client's is empty; the server's starts with version(u8) and flags(u8).
			out->has_page_bundle = 1;
			if (meta_len >= 1) out->page_bundle_ver = meta[0];
			if (meta_len >= 2) out->page_bundle_flags = meta[1];
			break;
		default:
			// Unknown extensions are skipped by design (spec: "ignore extensions you don't know").
			break;
		}
		d += meta_len;
		left -= meta_len;
	}
	return HW_OK;
}

size_t hw_wisp_build_vlan(uint8_t *out, size_t cap, uint32_t stream_id, uint8_t op, const void *body, size_t body_len) {
	if (cap < HW_WISP_HEADER_LEN + 1 || body_len > cap - HW_WISP_HEADER_LEN - 1) return 0;
	hw_wisp_write_header(out, HW_WISP_VLAN, stream_id);
	out[HW_WISP_HEADER_LEN] = op;
	if (body_len) memcpy(out + HW_WISP_HEADER_LEN + 1, body, body_len);
	return HW_WISP_HEADER_LEN + 1 + body_len;
}

void hw_wisp_write_header(uint8_t out[HW_WISP_HEADER_LEN], uint8_t type, uint32_t stream_id) {
	out[0] = type;
	wisp_wr32_le(out + 1, stream_id);
}

size_t hw_wisp_build_connect(uint8_t *out, size_t cap, uint32_t stream_id, uint8_t stream_type, uint16_t port,
                             const char *host, size_t host_len) {
	if (HW_UNLIKELY(cap < HW_WISP_HEADER_LEN + 3 || host_len > cap - (HW_WISP_HEADER_LEN + 3))) return 0;
	out[0] = HW_WISP_CONNECT;
	wisp_wr32_le(out + 1, stream_id);
	out[5] = stream_type;
	wisp_wr16_le(out + 6, port);
	if (host_len) memcpy(out + 8, host, host_len);
	return HW_WISP_HEADER_LEN + 3 + host_len;
}

size_t hw_wisp_build_continue(uint8_t out[HW_WISP_HEADER_LEN + 4], uint32_t stream_id, uint32_t buffer_remaining) {
	out[0] = HW_WISP_CONTINUE;
	wisp_wr32_le(out + 1, stream_id);
	wisp_wr32_le(out + 5, buffer_remaining);
	return HW_WISP_HEADER_LEN + 4;
}

size_t hw_wisp_build_close(uint8_t out[HW_WISP_HEADER_LEN + 1], uint32_t stream_id, uint8_t reason) {
	out[0] = HW_WISP_CLOSE;
	wisp_wr32_le(out + 1, stream_id);
	out[5] = reason;
	return HW_WISP_HEADER_LEN + 1;
}

size_t hw_wisp_build_info(uint8_t out[HW_WISP_HEADER_LEN + 2], uint8_t major, uint8_t minor) {
	out[0] = HW_WISP_INFO;
	wisp_wr32_le(out + 1, 0);
	out[5] = major;
	out[6] = minor;
	return HW_WISP_HEADER_LEN + 2;
}

size_t hw_wisp_build_extension(uint8_t *out, size_t cap, uint8_t id, const void *meta, uint32_t meta_len) {
	if (HW_UNLIKELY(cap < 5 || meta_len > cap - 5)) return 0;
	out[0] = id;
	wisp_wr32_le(out + 1, meta_len);
	if (meta_len) memcpy(out + 5, meta, meta_len);
	return 5 + meta_len;
}

size_t hw_wisp_build_lane(uint8_t out[HW_WISP_HEADER_LEN + 1], uint8_t index) {
	out[0] = HW_WISP_LANE;
	wisp_wr32_le(out + 1, 0);
	out[5] = index;
	return HW_WISP_HEADER_LEN + 1;
}

int hw_wisp_parse_lane(const hw_wisp_packet *p, uint8_t *index) {
	if (HW_UNLIKELY(p->type != HW_WISP_LANE || p->stream_id != 0 || p->payload_len < 1)) return HW_ERR_INVALID;
	*index = p->payload[0];
	return HW_OK;
}

size_t hw_wisp_build_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit) {
	out[0] = HW_WISP_CREDIT;
	wisp_wr32_le(out + 1, stream_id);
	wisp_wr64_le(out + HW_WISP_HEADER_LEN, limit);
	return HW_WISP_HEADER_LEN + 8;
}

int hw_wisp_parse_credit(const hw_wisp_packet *p, uint64_t *limit) {
	if (HW_UNLIKELY(p->type != HW_WISP_CREDIT || p->payload_len < 8)) return HW_ERR_INVALID;
	*limit = wisp_rd64_le(p->payload);
	return HW_OK;
}

size_t hw_wisp_build_upload_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit) {
	out[0] = HW_WISP_UPLOAD_CREDIT;
	wisp_wr32_le(out + 1, stream_id);
	wisp_wr64_le(out + HW_WISP_HEADER_LEN, limit);
	return HW_WISP_HEADER_LEN + 8;
}

int hw_wisp_parse_upload_credit(const hw_wisp_packet *p, uint64_t *limit) {
	if (HW_UNLIKELY(p->type != HW_WISP_UPLOAD_CREDIT || p->payload_len < 8)) return HW_ERR_INVALID;
	*limit = wisp_rd64_le(p->payload);
	return HW_OK;
}

const char *hw_wisp_type_str(uint8_t type) {
	switch (type) {
	case HW_WISP_CONNECT:
		return "CONNECT";
	case HW_WISP_DATA:
		return "DATA";
	case HW_WISP_CONTINUE:
		return "CONTINUE";
	case HW_WISP_CLOSE:
		return "CLOSE";
	case HW_WISP_INFO:
		return "INFO";
	case HW_WISP_LANE:
		return "LANE";
	case HW_WISP_CREDIT:
		return "CREDIT";
	case HW_WISP_UPLOAD_CREDIT:
		return "UPLOAD_CREDIT";
	case HW_WISP_VLAN:
		return "VLAN";
	default:
		return "UNKNOWN";
	}
}

const char *hw_close_reason_str(uint8_t reason) {
	switch (reason) {
	case HW_CLOSE_UNKNOWN:
		return "unknown";
	case HW_CLOSE_VOLUNTARY:
		return "voluntary";
	case HW_CLOSE_NETWORK_ERROR:
		return "network error";
	case HW_CLOSE_INCOMPATIBLE:
		return "incompatible extensions";
	case HW_CLOSE_INVALID_INFO:
		return "invalid stream info";
	case HW_CLOSE_UNREACHABLE:
		return "unreachable host";
	case HW_CLOSE_NO_RESPONSE:
		return "no response";
	case HW_CLOSE_REFUSED:
		return "connection refused";
	case HW_CLOSE_TRANSFER_TIMEOUT:
		return "transfer timeout";
	case HW_CLOSE_BLOCKED:
		return "host blocked";
	case HW_CLOSE_THROTTLED:
		return "throttled";
	case HW_CLOSE_CLIENT_ERROR:
		return "client error";
	case HW_CLOSE_AUTH_BAD_PASSWORD:
		return "bad password";
	case HW_CLOSE_AUTH_BAD_SIGNATURE:
		return "bad signature";
	case HW_CLOSE_AUTH_REQUIRED:
		return "authentication required";
	default:
		return "?";
	}
}
