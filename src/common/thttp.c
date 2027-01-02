/*
 * holywisp/thttp.h implementation.
 */
#include "holywisp/thttp.h"

#include "holywisp/hw.h"
#include "holywisp/wisp.h"

#include <string.h>

static inline uint16_t thttp_rd16_le(const uint8_t *p) {
	uint16_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap16(v);
#endif
	return v;
}

static inline uint32_t thttp_rd32_le(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

static inline uint64_t thttp_rd64_le(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}

static inline void thttp_wr16_le(uint8_t *p, uint16_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap16(v);
#endif
	memcpy(p, &v, sizeof(v));
}

static inline void thttp_wr32_le(uint8_t *p, uint32_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	memcpy(p, &v, sizeof(v));
}

static const uint8_t TCHAR_LUT[256] = {
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,  ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1,  ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,  ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1,  ['c'] = 1, ['d'] = 1,
    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1,  ['m'] = 1, ['n'] = 1,
    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1,  ['w'] = 1, ['x'] = 1,
    ['y'] = 1, ['z'] = 1, ['!'] = 1, ['#'] = 1, ['$'] = 1, ['%'] = 1, ['&'] = 1, ['\''] = 1, ['*'] = 1, ['+'] = 1,
    ['-'] = 1, ['.'] = 1, ['^'] = 1, ['_'] = 1, ['`'] = 1, ['|'] = 1, ['~'] = 1,
};

static const uint8_t VAL_BAD_LUT[256] = {
    ['\0'] = 1,
    ['\r'] = 1,
    ['\n'] = 1,
};

static const uint8_t PATH_BAD_LUT[256] = {
    [0x00] = 1, [0x01] = 1, [0x02] = 1, [0x03] = 1, [0x04] = 1, [0x05] = 1, [0x06] = 1, [0x07] = 1, [0x08] = 1,
    [0x09] = 1, [0x0a] = 1, [0x0b] = 1, [0x0c] = 1, [0x0d] = 1, [0x0e] = 1, [0x0f] = 1, [0x10] = 1, [0x11] = 1,
    [0x12] = 1, [0x13] = 1, [0x14] = 1, [0x15] = 1, [0x16] = 1, [0x17] = 1, [0x18] = 1, [0x19] = 1, [0x1a] = 1,
    [0x1b] = 1, [0x1c] = 1, [0x1d] = 1, [0x1e] = 1, [0x1f] = 1, [0x20] = 1, ['#'] = 1,  [0x7f] = 1,
};

static inline int valid_token(const char *s, size_t len) {
	if (HW_UNLIKELY(len == 0)) return 0;
	uint8_t ok = 1;
	size_t i = 0;
	while (i + 4 <= len) {
		ok &= TCHAR_LUT[(unsigned char)s[i]] & TCHAR_LUT[(unsigned char)s[i + 1]] & TCHAR_LUT[(unsigned char)s[i + 2]] &
		      TCHAR_LUT[(unsigned char)s[i + 3]];
		i += 4;
	}
	for (; i < len; i++) ok &= TCHAR_LUT[(unsigned char)s[i]];
	return ok;
}

static inline uint64_t swar_val_bad(uint64_t w) {
	const uint64_t lo = 0x0101010101010101ULL;
	const uint64_t hi = 0x8080808080808080ULL;
	uint64_t wr = w ^ 0x0d0d0d0d0d0d0d0dULL;
	uint64_t wn = w ^ 0x0a0a0a0a0a0a0a0aULL;
	uint64_t z0 = (w - lo) & ~w;
	uint64_t zr = (wr - lo) & ~wr;
	uint64_t zn = (wn - lo) & ~wn;
	return (z0 | zr | zn) & hi;
}

static inline int valid_value(const char *s, size_t len) {
	size_t i = 0;
	// Branchless SWAR check for '\0', '\r' (0x0d), or '\n' (0x0a), 16 bytes/iter then 8 bytes.
	while (i + 16 <= len) {
		uint64_t w0, w1;
		memcpy(&w0, s + i, 8);
		memcpy(&w1, s + i + 8, 8);
		if (HW_UNLIKELY((swar_val_bad(w0) | swar_val_bad(w1)) != 0)) return 0;
		i += 16;
	}
	if (i + 8 <= len) {
		uint64_t w;
		memcpy(&w, s + i, 8);
		if (HW_UNLIKELY(swar_val_bad(w) != 0)) return 0;
		i += 8;
	}
	uint8_t bad = 0;
	for (; i < len; i++) bad |= VAL_BAD_LUT[(unsigned char)s[i]];
	return !bad;
}

static inline uint64_t swar_path_bad(uint64_t w) {
	const uint64_t lo = 0x0101010101010101ULL;
	const uint64_t hi = 0x8080808080808080ULL;
	// Reject 0x00..0x20 (lt21), '#' (0x23), and DEL (0x7f).
	// If all bytes are >= 0x21, w - 0x21... never borrows across lanes and high bytes (>=0x80)
	// are cleared by & ~w; if any byte is < 0x21, the lowest-index such lane gets no borrow and
	// sets bit 7.
	uint64_t lt21 = (w - 0x2121212121212121ULL) & ~w;
	uint64_t wh = w ^ 0x2323232323232323ULL;
	uint64_t wd = w ^ 0x7f7f7f7f7f7f7f7fULL;
	uint64_t eqh = (wh - lo) & ~wh;
	uint64_t eqd = (wd - lo) & ~wd;
	return (lt21 | eqh | eqd) & hi;
}

static inline int valid_path(const char *s, size_t len) {
	// Reject controls, spaces, DEL and '#' (fragments are never sent on the wire and would
	// be stripped differently by upstream parsers than by the policy hook).
	if (HW_UNLIKELY(len == 0 || len > HW_THTTP_MAX_PATH || s[0] != '/')) return 0;
	size_t i = 1;
	while (i + 16 <= len) {
		uint64_t w0, w1;
		memcpy(&w0, s + i, 8);
		memcpy(&w1, s + i + 8, 8);
		if (HW_UNLIKELY((swar_path_bad(w0) | swar_path_bad(w1)) != 0)) return 0;
		i += 16;
	}
	if (i + 8 <= len) {
		uint64_t w;
		memcpy(&w, s + i, 8);
		if (HW_UNLIKELY(swar_path_bad(w) != 0)) return 0;
		i += 8;
	}
	uint8_t bad = 0;
	for (; i < len; i++) bad |= PATH_BAD_LUT[(unsigned char)s[i]];
	return !bad;
}

int hw_thttp_header_valid(const char *name, size_t name_len, const char *val, size_t val_len) {
	return valid_token(name, name_len) && valid_value(val, val_len);
}

static inline int thttp_ci_eq4(const char *p, uint32_t lit, uint32_t mask) {
	return (thttp_rd32_le((const uint8_t *)p) | mask) == lit;
}

static inline int thttp_ci_eq8(const char *p, uint64_t lit, uint64_t mask) {
	return (thttp_rd64_le((const uint8_t *)p) | mask) == lit;
}

int hw_thttp_header_stripped(const char *name, size_t len) {
	if (HW_UNLIKELY(len < 2 || len > 23)) return 0;
	// Exact length dispatch with SWAR lowercase masks (0x20 on ASCII letters only, 0x00 on '-').
	// Client IP headers: X-Real-IP(9), Forwarded(9), X-Client-IP(11), True-Client-IP(14),
	//                    X-Forwarded-For(15), CF-Connecting-IP(16).
	// Hop-by-hop/framing: TE(2), Host(4), Upgrade(7), Keep-Alive(10), Connection(10),
	//                     Content-Length(14), Proxy-Connection(16), Transfer-Encoding(17).
	// Internal: X-HolyWisp-Proxy-Secret(23).
	switch (len) {
	case 2:
		return ((unsigned char)name[0] | 0x20u) == 't' && ((unsigned char)name[1] | 0x20u) == 'e';
	case 4:
		return thttp_ci_eq4(name, 0x74736f68u, 0x20202020u); // "host"
	case 7:
		return thttp_ci_eq4(name, 0x72677075u, 0x20202020u) &&
		       thttp_ci_eq4(name + 3, 0x65646172u, 0x20202020u); // "upgrade"
	case 9:
		return (thttp_ci_eq8(name, 0x692d6c6165722d78ULL, 0x2000202020200020ULL) &&
		        thttp_ci_eq4(name + 5, 0x70692d6cu, 0x20200020u)) || // "x-real-ip"
		       (thttp_ci_eq8(name, 0x6564726177726f66ULL, 0x2020202020202020ULL) &&
		        thttp_ci_eq4(name + 5, 0x64656472u, 0x20202020u)); // "forwarded"
	case 10:
		return (thttp_ci_eq8(name, 0x697463656e6e6f63ULL, 0x2020202020202020ULL) &&
		        thttp_ci_eq4(name + 6, 0x6e6f6974u, 0x20202020u)) || // "connection"
		       (thttp_ci_eq8(name, 0x696c612d7065656bULL, 0x2020200020202020ULL) &&
		        thttp_ci_eq4(name + 6, 0x6576696cu, 0x20202020u)); // "keep-alive"
	case 11:
		return thttp_ci_eq8(name, 0x746e65696c632d78ULL, 0x2020202020200020ULL) &&
		       thttp_ci_eq4(name + 7, 0x70692d74u, 0x20200020u); // "x-client-ip"
	case 14:
		return (thttp_ci_eq8(name, 0x2d746e65746e6f63ULL, 0x0020202020202020ULL) &&
		        thttp_ci_eq4(name + 8, 0x676e656cu, 0x20202020u) &&
		        thttp_ci_eq4(name + 10, 0x6874676eu, 0x20202020u)) || // "content-length"
		       (thttp_ci_eq8(name, 0x696c632d65757274ULL, 0x2020200020202020ULL) &&
		        thttp_ci_eq4(name + 8, 0x2d746e65u, 0x00202020u) &&
		        thttp_ci_eq4(name + 10, 0x70692d74u, 0x20200020u)); // "true-client-ip"
	case 15:
		return thttp_ci_eq8(name, 0x726177726f662d78ULL, 0x2020202020200020ULL) &&
		       thttp_ci_eq4(name + 8, 0x2d646564u, 0x00202020u) &&
		       thttp_ci_eq4(name + 11, 0x726f662du, 0x20202000u); // "x-forwarded-for"
	case 16:
		return (thttp_ci_eq8(name, 0x656e6e6f632d6663ULL, 0x2020202020002020ULL) &&
		        thttp_ci_eq8(name + 8, 0x70692d676e697463ULL, 0x2020002020202020ULL)) || // "cf-connecting-ip"
		       (thttp_ci_eq8(name, 0x6f632d79786f7270ULL, 0x2020002020202020ULL) &&
		        thttp_ci_eq8(name + 8, 0x6e6f697463656e6eULL, 0x2020202020202020ULL)); // "proxy-connection"
	case 17:
		return thttp_ci_eq8(name, 0x726566736e617274ULL, 0x2020202020202020ULL) &&
		       thttp_ci_eq8(name + 8, 0x6e69646f636e652dULL, 0x2020202020202000ULL) &&
		       thttp_ci_eq4(name + 13, 0x676e6964u, 0x20202020u); // "transfer-encoding"
	case 23:
		return thttp_ci_eq8(name, 0x6977796c6f682d78ULL, 0x2020202020200020ULL) &&
		       thttp_ci_eq8(name + 8, 0x79786f72702d7073ULL, 0x2020202020002020ULL) &&
		       thttp_ci_eq4(name + 16, 0x6365732du, 0x20202000u) &&
		       thttp_ci_eq4(name + 19, 0x74657263u, 0x20202020u); // "x-holywisp-proxy-secret"
	default:
		return 0;
	}
}

ssize_t hw_thttp_frame_parse(const uint8_t *data, size_t len, size_t max_payload, uint8_t *type,
                             const uint8_t **payload, size_t *payload_len) {
	if (HW_UNLIKELY(len < HW_THTTP_FRAME_HDR_LEN)) return 0;
	uint8_t t = data[0];
	uint32_t plen = thttp_rd32_le(data + 1);
	if (HW_UNLIKELY((size_t)plen > max_payload)) return -1;
	if (HW_UNLIKELY(len - HW_THTTP_FRAME_HDR_LEN < (size_t)plen)) return 0;
	*type = t;
	*payload = data + HW_THTTP_FRAME_HDR_LEN;
	*payload_len = (size_t)plen;
	return (ssize_t)(HW_THTTP_FRAME_HDR_LEN + (size_t)plen);
}

static int parse_headers(const uint8_t *p, size_t left, hw_thttp_header *out, size_t *count) {
	if (HW_UNLIKELY(left < 2)) return -1;
	uint16_t n = thttp_rd16_le(p);
	p += 2;
	left -= 2;
	if (HW_UNLIKELY(n > HW_THTTP_MAX_HEADERS)) return -1;
	for (uint16_t i = 0; i < n; i++) {
		if (HW_UNLIKELY(left < 4)) return -1;
		uint16_t nlen = thttp_rd16_le(p);
		p += 2;
		left -= 2;
		if (HW_UNLIKELY(nlen > left || left - nlen < 2)) return -1;
		const char *name = (const char *)p;
		p += nlen;
		left -= nlen;

		uint16_t vlen = thttp_rd16_le(p);
		p += 2;
		left -= 2;
		if (HW_UNLIKELY(vlen > left)) return -1;
		const char *val = (const char *)p;
		p += vlen;
		left -= vlen;

		if (HW_UNLIKELY(!valid_token(name, nlen) || !valid_value(val, vlen))) return -1;
		out[i].name = name;
		out[i].name_len = nlen;
		out[i].val = val;
		out[i].val_len = vlen;
	}
	if (HW_UNLIKELY(left != 0)) return -1;
	*count = n;
	return 0;
}

int hw_thttp_parse_req_head(const uint8_t *payload, size_t len, hw_thttp_req_head *out) {
	if (HW_UNLIKELY(len > HW_THTTP_MAX_HEAD || len < 4)) return -1;
	const uint8_t *p = payload;
	size_t left = len;
	uint8_t flags = p[0];
	uint8_t mlen = p[1];
	p += 2;
	left -= 2;
	if (HW_UNLIKELY(mlen == 0 || mlen > HW_THTTP_MAX_METHOD || mlen > left)) return -1;
	const char *method = (const char *)p;
	if (HW_UNLIKELY(!valid_token(method, mlen))) return -1;
	p += mlen;
	left -= mlen;

	if (HW_UNLIKELY(left < 2)) return -1;
	uint16_t plen = thttp_rd16_le(p);
	p += 2;
	left -= 2;
	if (HW_UNLIKELY(plen > left)) return -1;
	const char *path = (const char *)p;
	if (HW_UNLIKELY(!valid_path(path, plen))) return -1;
	p += plen;
	left -= plen;

	size_t count = 0;
	if (HW_UNLIKELY(parse_headers(p, left, out->headers, &count) != 0)) return -1;
	out->flags = flags;
	out->method = method;
	out->method_len = mlen;
	out->path = path;
	out->path_len = plen;
	out->header_count = count;
	return 0;
}

int hw_thttp_parse_resp_head(const uint8_t *payload, size_t len, hw_thttp_resp_head *out) {
	if (HW_UNLIKELY(len > HW_THTTP_MAX_HEAD || len < 6)) return -1;
	const uint8_t *p = payload;
	size_t left = len;
	uint8_t flags = p[0];
	uint16_t status = thttp_rd16_le(p + 1);
	uint8_t prlen = p[3];
	p += 4;
	left -= 4;
	if (HW_UNLIKELY(prlen > HW_THTTP_MAX_PROTO || prlen > left)) return -1;
	const char *proto = (const char *)p;
	p += prlen;
	left -= prlen;

	size_t count = 0;
	if (HW_UNLIKELY(parse_headers(p, left, out->headers, &count) != 0)) return -1;
	out->flags = flags;
	out->status = status;
	out->proto = proto;
	out->proto_len = prlen;
	out->header_count = count;
	return 0;
}

int hw_thttp_parse_error(const uint8_t *payload, size_t len, uint16_t *code, const char **msg, size_t *msg_len) {
	if (HW_UNLIKELY(len < 2)) return -1;
	*code = thttp_rd16_le(payload);
	*msg = (const char *)(payload + 2);
	*msg_len = len - 2;
	return 0;
}

int hw_thttp_append_frame(hw_buf *dst, uint8_t type, const void *payload, size_t len) {
	if (HW_UNLIKELY(len > UINT32_MAX)) return -1;
	if (HW_UNLIKELY(hw_buf_reserve(dst, HW_THTTP_FRAME_HDR_LEN + len) != 0)) return -1;
	uint8_t *out = hw_buf_tail(dst);
	out[0] = type;
	thttp_wr32_le(out + 1, (uint32_t)len);
	if (len > 0) memcpy(out + HW_THTTP_FRAME_HDR_LEN, payload, len);
	hw_buf_commit(dst, HW_THTTP_FRAME_HDR_LEN + len);
	return 0;
}

static int headers_wire_size(const hw_thttp_header *headers, size_t count, size_t *out_size) {
	if (HW_UNLIKELY(count > HW_THTTP_MAX_HEADERS)) return -1;
	size_t sz = 2;
	for (size_t i = 0; i < count; i++) {
		size_t nl = headers[i].name_len;
		size_t vl = headers[i].val_len;
		if (HW_UNLIKELY(nl > UINT16_MAX || vl > UINT16_MAX)) return -1;
		sz += 4 + nl + vl;
	}
	*out_size = sz;
	return 0;
}

static uint8_t *write_headers(uint8_t *out, const hw_thttp_header *headers, size_t count) {
	thttp_wr16_le(out, (uint16_t)count);
	out += 2;
	for (size_t i = 0; i < count; i++) {
		uint16_t nl = (uint16_t)headers[i].name_len;
		uint16_t vl = (uint16_t)headers[i].val_len;
		thttp_wr16_le(out, nl);
		out += 2;
		if (nl > 0) {
			memcpy(out, headers[i].name, nl);
			out += nl;
		}
		thttp_wr16_le(out, vl);
		out += 2;
		if (vl > 0) {
			memcpy(out, headers[i].val, vl);
			out += vl;
		}
	}
	return out;
}

int hw_thttp_append_req_head(hw_buf *dst, uint8_t flags, const char *method, const char *path,
                             const hw_thttp_header *headers, size_t header_count) {
	size_t mlen = strlen(method);
	size_t plen = strlen(path);
	if (HW_UNLIKELY(mlen == 0 || mlen > HW_THTTP_MAX_METHOD || !valid_token(method, mlen) || !valid_path(path, plen))) {
		return -1;
	}
	size_t hdr_sz = 0;
	if (HW_UNLIKELY(headers_wire_size(headers, header_count, &hdr_sz) != 0)) return -1;
	size_t body_len = 2 + mlen + 2 + plen + hdr_sz;
	if (HW_UNLIKELY(body_len > HW_THTTP_MAX_HEAD)) return -1;
	if (HW_UNLIKELY(hw_buf_reserve(dst, HW_THTTP_FRAME_HDR_LEN + body_len) != 0)) return -1;
	uint8_t *out = hw_buf_tail(dst);
	out[0] = HW_THTTP_REQ_HEAD;
	thttp_wr32_le(out + 1, (uint32_t)body_len);
	out += HW_THTTP_FRAME_HDR_LEN;
	out[0] = flags;
	out[1] = (uint8_t)mlen;
	out += 2;
	memcpy(out, method, mlen);
	out += mlen;
	thttp_wr16_le(out, (uint16_t)plen);
	out += 2;
	memcpy(out, path, plen);
	out += plen;
	(void)write_headers(out, headers, header_count);
	hw_buf_commit(dst, HW_THTTP_FRAME_HDR_LEN + body_len);
	return 0;
}

int hw_thttp_append_resp_head(hw_buf *dst, uint8_t flags, uint16_t status, const char *proto,
                              const hw_thttp_header *headers, size_t header_count) {
	size_t prlen = proto ? strlen(proto) : 0;
	if (HW_UNLIKELY(prlen > HW_THTTP_MAX_PROTO)) return -1;
	size_t hdr_sz = 0;
	if (HW_UNLIKELY(headers_wire_size(headers, header_count, &hdr_sz) != 0)) return -1;
	size_t body_len = 4 + prlen + hdr_sz;
	if (HW_UNLIKELY(body_len > HW_THTTP_MAX_HEAD)) return -1;
	if (HW_UNLIKELY(hw_buf_reserve(dst, HW_THTTP_FRAME_HDR_LEN + body_len) != 0)) return -1;
	uint8_t *out = hw_buf_tail(dst);
	out[0] = HW_THTTP_RESP_HEAD;
	thttp_wr32_le(out + 1, (uint32_t)body_len);
	out += HW_THTTP_FRAME_HDR_LEN;
	out[0] = flags;
	thttp_wr16_le(out + 1, status);
	out[3] = (uint8_t)prlen;
	out += 4;
	if (prlen > 0) {
		memcpy(out, proto, prlen);
		out += prlen;
	}
	(void)write_headers(out, headers, header_count);
	hw_buf_commit(dst, HW_THTTP_FRAME_HDR_LEN + body_len);
	return 0;
}

int hw_thttp_append_error(hw_buf *dst, uint16_t code, const char *msg) {
	size_t mlen = msg ? strlen(msg) : 0;
	if (mlen > 1024) mlen = 1024;
	size_t body_len = 2 + mlen;
	if (HW_UNLIKELY(hw_buf_reserve(dst, HW_THTTP_FRAME_HDR_LEN + body_len) != 0)) return -1;
	uint8_t *out = hw_buf_tail(dst);
	out[0] = HW_THTTP_ERROR;
	thttp_wr32_le(out + 1, (uint32_t)body_len);
	thttp_wr16_le(out + HW_THTTP_FRAME_HDR_LEN, code);
	if (mlen > 0) memcpy(out + HW_THTTP_FRAME_HDR_LEN + 2, msg, mlen);
	hw_buf_commit(dst, HW_THTTP_FRAME_HDR_LEN + body_len);
	return 0;
}
