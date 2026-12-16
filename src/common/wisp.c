/*
 * holywisp/wisp.h implementation.
 */
#include "holywisp/wisp.h"

#include "holywisp/hw.h"

#include <string.h>

int hw_wisp_parse(const uint8_t *data, size_t len, hw_wisp_packet *p) {
	if (len < HW_WISP_HEADER_LEN) return HW_ERR_INVALID;
	p->type = data[0];
	p->stream_id = hw_le32(data + 1);
	p->payload = data + HW_WISP_HEADER_LEN;
	p->payload_len = len - HW_WISP_HEADER_LEN;
	return HW_OK;
}

int hw_wisp_parse_connect(const hw_wisp_packet *p, hw_wisp_connect *out) {
	if (p->payload_len < 3) return HW_ERR_INVALID;
	out->stream_type = p->payload[0];
	out->port = hw_le16(p->payload + 1);
	out->host = (const char *)p->payload + 3;
	out->host_len = p->payload_len - 3;
	return HW_OK;
}

int hw_wisp_parse_info(const hw_wisp_packet *p, hw_wisp_info *out) {
	memset(out, 0, sizeof(*out));
	if (p->payload_len < 2) return HW_ERR_INVALID;
	out->major = p->payload[0];
	out->minor = p->payload[1];
	const uint8_t *d = p->payload + 2;
	size_t left = p->payload_len - 2;
	while (left > 0) {
		if (left < 5) return HW_ERR_INVALID;
		uint8_t id = d[0];
		uint32_t meta_len = hw_le32(d + 1);
		d += 5;
		left -= 5;
		if (meta_len > left) return HW_ERR_INVALID;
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
				out->credit_window = hw_le32(meta);
			}
			break;
		case HW_EXT_STREAM_LIMIT:
			// The client's is empty; the server's starts with the limit, and the rest is for later.
			out->has_stream_limit = 1;
			if (meta_len >= 4) {
				out->has_max_streams = 1;
				out->max_streams = hw_le32(meta);
			}
			break;
		case HW_EXT_UPLOAD_CREDIT:
			// The client's is empty; the server's starts with its window, and the rest is for later.
			out->has_upload_credit = 1;
			if (meta_len >= 4) {
				out->has_upload_window = 1;
				out->upload_window = hw_le32(meta);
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
				out->vlan_prefix = (uint32_t)meta[2] << 24 | (uint32_t)meta[3] << 16 | (uint32_t)meta[4] << 8 | meta[5];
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
	hw_put_le32(out + 1, stream_id);
}

size_t hw_wisp_build_connect(uint8_t *out, size_t cap, uint32_t stream_id, uint8_t stream_type, uint16_t port,
                             const char *host, size_t host_len) {
	size_t need = HW_WISP_HEADER_LEN + 3 + host_len;
	if (cap < need) return 0;
	hw_wisp_write_header(out, HW_WISP_CONNECT, stream_id);
	out[5] = stream_type;
	hw_put_le16(out + 6, port);
	memcpy(out + 8, host, host_len);
	return need;
}

size_t hw_wisp_build_continue(uint8_t out[HW_WISP_HEADER_LEN + 4], uint32_t stream_id, uint32_t buffer_remaining) {
	hw_wisp_write_header(out, HW_WISP_CONTINUE, stream_id);
	hw_put_le32(out + 5, buffer_remaining);
	return HW_WISP_HEADER_LEN + 4;
}

size_t hw_wisp_build_close(uint8_t out[HW_WISP_HEADER_LEN + 1], uint32_t stream_id, uint8_t reason) {
	hw_wisp_write_header(out, HW_WISP_CLOSE, stream_id);
	out[5] = reason;
	return HW_WISP_HEADER_LEN + 1;
}

size_t hw_wisp_build_info(uint8_t out[HW_WISP_HEADER_LEN + 2], uint8_t major, uint8_t minor) {
	hw_wisp_write_header(out, HW_WISP_INFO, 0);
	out[5] = major;
	out[6] = minor;
	return HW_WISP_HEADER_LEN + 2;
}

size_t hw_wisp_build_extension(uint8_t *out, size_t cap, uint8_t id, const void *meta, uint32_t meta_len) {
	size_t need = 5 + meta_len;
	if (cap < need) return 0;
	out[0] = id;
	hw_put_le32(out + 1, meta_len);
	if (meta_len) memcpy(out + 5, meta, meta_len);
	return need;
}

size_t hw_wisp_build_lane(uint8_t out[HW_WISP_HEADER_LEN + 1], uint8_t index) {
	hw_wisp_write_header(out, HW_WISP_LANE, 0);
	out[5] = index;
	return HW_WISP_HEADER_LEN + 1;
}

int hw_wisp_parse_lane(const hw_wisp_packet *p, uint8_t *index) {
	if (p->type != HW_WISP_LANE || p->stream_id != 0 || p->payload_len < 1) return HW_ERR_INVALID;
	*index = p->payload[0];
	return HW_OK;
}

size_t hw_wisp_build_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit) {
	hw_wisp_write_header(out, HW_WISP_CREDIT, stream_id);
	hw_put_le64(out + HW_WISP_HEADER_LEN, limit);
	return HW_WISP_HEADER_LEN + 8;
}

int hw_wisp_parse_credit(const hw_wisp_packet *p, uint64_t *limit) {
	if (p->type != HW_WISP_CREDIT || p->payload_len < 8) return HW_ERR_INVALID;
	*limit = hw_le64(p->payload);
	return HW_OK;
}

size_t hw_wisp_build_upload_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit) {
	hw_wisp_write_header(out, HW_WISP_UPLOAD_CREDIT, stream_id);
	hw_put_le64(out + HW_WISP_HEADER_LEN, limit);
	return HW_WISP_HEADER_LEN + 8;
}

int hw_wisp_parse_upload_credit(const hw_wisp_packet *p, uint64_t *limit) {
	if (p->type != HW_WISP_UPLOAD_CREDIT || p->payload_len < 8) return HW_ERR_INVALID;
	*limit = hw_le64(p->payload);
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
