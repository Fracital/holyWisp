/*
 * holywisp/thttp.h implementation.
 */
#include "holywisp/thttp.h"

#include "holywisp/wisp.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

static int is_tchar(unsigned char c) {
	if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return 1;
	switch (c) {
	case '!':
	case '#':
	case '$':
	case '%':
	case '&':
	case '\'':
	case '*':
	case '+':
	case '-':
	case '.':
	case '^':
	case '_':
	case '`':
	case '|':
	case '~':
		return 1;
	default:
		return 0;
	}
}

static int valid_token(const char *s, size_t len) {
	if (len == 0) return 0;
	for (size_t i = 0; i < len; i++) {
		if (!is_tchar((unsigned char)s[i])) return 0;
	}
	return 1;
}

static int valid_value(const char *s, size_t len) {
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '\0' || c == '\r' || c == '\n') return 0;
	}
	return 1;
}

static int valid_path(const char *s, size_t len) {
	if (len == 0 || len > HW_THTTP_MAX_PATH || s[0] != '/') return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		// Reject controls, spaces, DEL and '#' (fragments are never sent on the wire and would
		// be stripped differently by upstream parsers than by the policy hook).
		if (c <= 0x20 || c == 0x7f || c == '#') return 0;
	}
	return 1;
}

int hw_thttp_header_valid(const char *name, size_t name_len, const char *val, size_t val_len) {
	return valid_token(name, name_len) && valid_value(val, val_len);
}

static int ci_eq(const char *a, size_t len, const char *lit) {
	size_t n = strlen(lit);
	return len == n && strncasecmp(a, lit, n) == 0;
}

int hw_thttp_header_stripped(const char *name, size_t len) {
	// Client-supplied IP headers: always stripped so the server's verified X-Real-IP cannot be
	// spoofed or shadowed.
	if (ci_eq(name, len, "x-real-ip") || ci_eq(name, len, "x-forwarded-for") || ci_eq(name, len, "forwarded") ||
	    ci_eq(name, len, "true-client-ip") || ci_eq(name, len, "cf-connecting-ip") || ci_eq(name, len, "x-client-ip")) {
		return 1;
	}
	// Hop-by-hop and framing headers: Host is taken from the validated CONNECT target, and framing
	// is owned by the upstream HTTP/3, HTTP/2 or HTTP/1.1 engine to prevent smuggling.
	if (ci_eq(name, len, "host") || ci_eq(name, len, "connection") || ci_eq(name, len, "keep-alive") ||
	    ci_eq(name, len, "proxy-connection") || ci_eq(name, len, "transfer-encoding") || ci_eq(name, len, "upgrade") ||
	    ci_eq(name, len, "te") || ci_eq(name, len, "content-length")) {
		return 1;
	}
	// Internal holyWisp secret header: never forwarded from a client.
	if (ci_eq(name, len, "x-holywisp-proxy-secret")) return 1;
	return 0;
}

ssize_t hw_thttp_frame_parse(const uint8_t *data, size_t len, size_t max_payload, uint8_t *type,
                             const uint8_t **payload, size_t *payload_len) {
	if (len < HW_THTTP_FRAME_HDR_LEN) return 0;
	uint8_t t = data[0];
	uint32_t plen = hw_le32(data + 1);
	if ((size_t)plen > max_payload) return -1;
	if (len - HW_THTTP_FRAME_HDR_LEN < (size_t)plen) return 0;
	*type = t;
	*payload = data + HW_THTTP_FRAME_HDR_LEN;
	*payload_len = (size_t)plen;
	return (ssize_t)(HW_THTTP_FRAME_HDR_LEN + (size_t)plen);
}

static int parse_headers(const uint8_t *p, size_t left, hw_thttp_header *out, size_t *count) {
	if (left < 2) return -1;
	uint16_t n = hw_le16(p);
	p += 2;
	left -= 2;
	if (n > HW_THTTP_MAX_HEADERS) return -1;
	for (uint16_t i = 0; i < n; i++) {
		if (left < 2) return -1;
		uint16_t nlen = hw_le16(p);
		p += 2;
		left -= 2;
		if (nlen > left) return -1;
		const char *name = (const char *)p;
		p += nlen;
		left -= nlen;

		if (left < 2) return -1;
		uint16_t vlen = hw_le16(p);
		p += 2;
		left -= 2;
		if (vlen > left) return -1;
		const char *val = (const char *)p;
		p += vlen;
		left -= vlen;

		if (!hw_thttp_header_valid(name, nlen, val, vlen)) return -1;
		out[i].name = name;
		out[i].name_len = nlen;
		out[i].val = val;
		out[i].val_len = vlen;
	}
	if (left != 0) return -1;
	*count = n;
	return 0;
}

int hw_thttp_parse_req_head(const uint8_t *payload, size_t len, hw_thttp_req_head *out) {
	memset(out, 0, sizeof(*out));
	if (len > HW_THTTP_MAX_HEAD || len < 4) return -1;
	const uint8_t *p = payload;
	size_t left = len;
	out->flags = p[0];
	uint8_t mlen = p[1];
	p += 2;
	left -= 2;
	if (mlen == 0 || mlen > HW_THTTP_MAX_METHOD || mlen > left) return -1;
	out->method = (const char *)p;
	out->method_len = mlen;
	if (!valid_token(out->method, out->method_len)) return -1;
	p += mlen;
	left -= mlen;

	if (left < 2) return -1;
	uint16_t plen = hw_le16(p);
	p += 2;
	left -= 2;
	if (plen > left) return -1;
	out->path = (const char *)p;
	out->path_len = plen;
	if (!valid_path(out->path, out->path_len)) return -1;
	p += plen;
	left -= plen;

	return parse_headers(p, left, out->headers, &out->header_count);
}

int hw_thttp_parse_resp_head(const uint8_t *payload, size_t len, hw_thttp_resp_head *out) {
	memset(out, 0, sizeof(*out));
	if (len > HW_THTTP_MAX_HEAD || len < 6) return -1;
	const uint8_t *p = payload;
	size_t left = len;
	out->flags = p[0];
	out->status = hw_le16(p + 1);
	uint8_t prlen = p[3];
	p += 4;
	left -= 4;
	if (prlen > HW_THTTP_MAX_PROTO || prlen > left) return -1;
	out->proto = (const char *)p;
	out->proto_len = prlen;
	p += prlen;
	left -= prlen;

	return parse_headers(p, left, out->headers, &out->header_count);
}

int hw_thttp_parse_error(const uint8_t *payload, size_t len, uint16_t *code, const char **msg, size_t *msg_len) {
	if (len < 2) return -1;
	*code = hw_le16(payload);
	*msg = (const char *)(payload + 2);
	*msg_len = len - 2;
	return 0;
}

int hw_thttp_append_frame(hw_buf *dst, uint8_t type, const void *payload, size_t len) {
	if (len > UINT32_MAX) return -1;
	uint8_t hdr[HW_THTTP_FRAME_HDR_LEN];
	hdr[0] = type;
	hw_put_le32(hdr + 1, (uint32_t)len);
	if (hw_buf_append(dst, hdr, sizeof(hdr)) != 0) return -1;
	if (len > 0 && hw_buf_append(dst, payload, len) != 0) return -1;
	return 0;
}

static int append_headers(hw_buf *b, const hw_thttp_header *headers, size_t count) {
	if (count > HW_THTTP_MAX_HEADERS) return -1;
	uint8_t nbuf[2];
	hw_put_le16(nbuf, (uint16_t)count);
	if (hw_buf_append(b, nbuf, 2) != 0) return -1;
	for (size_t i = 0; i < count; i++) {
		if (headers[i].name_len > UINT16_MAX || headers[i].val_len > UINT16_MAX) return -1;
		uint8_t lb[2];
		hw_put_le16(lb, (uint16_t)headers[i].name_len);
		if (hw_buf_append(b, lb, 2) != 0) return -1;
		if (hw_buf_append(b, headers[i].name, headers[i].name_len) != 0) return -1;
		hw_put_le16(lb, (uint16_t)headers[i].val_len);
		if (hw_buf_append(b, lb, 2) != 0) return -1;
		if (headers[i].val_len > 0 && hw_buf_append(b, headers[i].val, headers[i].val_len) != 0) return -1;
	}
	return 0;
}

int hw_thttp_append_req_head(hw_buf *dst, uint8_t flags, const char *method, const char *path,
                             const hw_thttp_header *headers, size_t header_count) {
	size_t mlen = strlen(method);
	size_t plen = strlen(path);
	if (mlen == 0 || mlen > HW_THTTP_MAX_METHOD || !valid_token(method, mlen) || !valid_path(path, plen)) return -1;
	hw_buf body;
	hw_buf_init(&body);
	uint8_t pre[2] = {flags, (uint8_t)mlen};
	uint8_t pl[2];
	hw_put_le16(pl, (uint16_t)plen);
	int rc = hw_buf_append(&body, pre, 2) || hw_buf_append(&body, method, mlen) || hw_buf_append(&body, pl, 2) ||
	         hw_buf_append(&body, path, plen) || append_headers(&body, headers, header_count);
	if (rc == 0 && hw_buf_avail(&body) <= HW_THTTP_MAX_HEAD) {
		rc = hw_thttp_append_frame(dst, HW_THTTP_REQ_HEAD, hw_buf_head(&body), hw_buf_avail(&body));
	} else {
		rc = -1;
	}
	hw_buf_free(&body);
	return rc;
}

int hw_thttp_append_resp_head(hw_buf *dst, uint8_t flags, uint16_t status, const char *proto,
                              const hw_thttp_header *headers, size_t header_count) {
	size_t prlen = proto ? strlen(proto) : 0;
	if (prlen > HW_THTTP_MAX_PROTO) return -1;
	hw_buf body;
	hw_buf_init(&body);
	uint8_t pre[4];
	pre[0] = flags;
	hw_put_le16(pre + 1, status);
	pre[3] = (uint8_t)prlen;
	int rc = hw_buf_append(&body, pre, 4) || (prlen > 0 && hw_buf_append(&body, proto, prlen)) ||
	         append_headers(&body, headers, header_count);
	if (rc == 0 && hw_buf_avail(&body) <= HW_THTTP_MAX_HEAD) {
		rc = hw_thttp_append_frame(dst, HW_THTTP_RESP_HEAD, hw_buf_head(&body), hw_buf_avail(&body));
	} else {
		rc = -1;
	}
	hw_buf_free(&body);
	return rc;
}

int hw_thttp_append_error(hw_buf *dst, uint16_t code, const char *msg) {
	size_t mlen = msg ? strlen(msg) : 0;
	if (mlen > 1024) mlen = 1024;
	uint8_t tmp[2 + 1024];
	hw_put_le16(tmp, code);
	for (size_t i = 0; i < mlen; i++) tmp[2 + i] = (uint8_t)msg[i];
	return hw_thttp_append_frame(dst, HW_THTTP_ERROR, tmp, 2 + mlen);
}
