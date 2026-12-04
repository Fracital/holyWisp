/*
 * holywisp/thttp.h - Transparent HTTP/S stream framing codec (Wisp v2 extension 0xE5, stream type
 * HW_STREAM_HTTP 0x04).
 *
 * A transparent HTTP/S stream carries binary TLV frames inside Wisp DATA packets:
 *   frame_type(u8) payload_len(u32 LE) payload[payload_len]
 *
 * Pure functions, no I/O. Every length is checked against the caller's buffer.
 */
#ifndef HOLYWISP_THTTP_H
#define HOLYWISP_THTTP_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>

#define HW_THTTP_FRAME_HDR_LEN 5
#define HW_THTTP_MAX_HEADERS   128
#define HW_THTTP_MAX_HEAD      (64 * 1024)
#define HW_THTTP_MAX_METHOD    32
#define HW_THTTP_MAX_PATH      16384
#define HW_THTTP_MAX_PROTO     16

enum hw_thttp_frame_type {
	// Client -> server
	HW_THTTP_REQ_HEAD = 0x01,
	HW_THTTP_REQ_BODY = 0x02,
	HW_THTTP_REQ_END = 0x03,
	// Server -> client
	HW_THTTP_RESP_HEAD = 0x11,
	HW_THTTP_RESP_BODY = 0x12,
	HW_THTTP_RESP_END = 0x13,
	HW_THTTP_ERROR = 0x14
};

// REQ_HEAD flags
#define HW_THTTP_REQ_HTTPS      0x01
#define HW_THTTP_REQ_END_STREAM 0x02

// RESP_HEAD flags
#define HW_THTTP_RESP_END_STREAM 0x01

typedef struct hw_thttp_header {
	const char *name; // points into caller buffer, not NUL-terminated
	size_t name_len;
	const char *val;
	size_t val_len;
} hw_thttp_header;

typedef struct hw_thttp_req_head {
	uint8_t flags;
	const char *method;
	size_t method_len;
	const char *path;
	size_t path_len;
	hw_thttp_header headers[HW_THTTP_MAX_HEADERS];
	size_t header_count;
} hw_thttp_req_head;

typedef struct hw_thttp_resp_head {
	uint8_t flags;
	uint16_t status;
	const char *proto;
	size_t proto_len;
	hw_thttp_header headers[HW_THTTP_MAX_HEADERS];
	size_t header_count;
} hw_thttp_resp_head;

// Try to parse one TLV frame from data[0..len).
// Returns:
//   > 0 : total bytes consumed (HW_THTTP_FRAME_HDR_LEN + payload_len)
//     0 : need more bytes
//    -1 : malformed or payload_len exceeds max_payload
ssize_t hw_thttp_frame_parse(const uint8_t *data, size_t len, size_t max_payload, uint8_t *type,
                             const uint8_t **payload, size_t *payload_len);

// Parse a REQ_HEAD payload. Validates method (HTTP token), path (starts with '/', no CR/LF/NUL/space),
// and every header name (HTTP token) and value (no CR/LF/NUL). Returns 0 or -1.
int hw_thttp_parse_req_head(const uint8_t *payload, size_t len, hw_thttp_req_head *out);

// Parse a RESP_HEAD payload. Returns 0 or -1.
int hw_thttp_parse_resp_head(const uint8_t *payload, size_t len, hw_thttp_resp_head *out);

// Parse an ERROR payload: code(u16 LE) + UTF-8 message. Returns 0 or -1.
int hw_thttp_parse_error(const uint8_t *payload, size_t len, uint16_t *code, const char **msg, size_t *msg_len);

// Append encoded frames into dst. Returns 0 on success, -1 on allocation or invalid input.
int hw_thttp_append_frame(hw_buf *dst, uint8_t type, const void *payload, size_t len);
int hw_thttp_append_req_head(hw_buf *dst, uint8_t flags, const char *method, const char *path,
                             const hw_thttp_header *headers, size_t header_count);
int hw_thttp_append_resp_head(hw_buf *dst, uint8_t flags, uint16_t status, const char *proto,
                              const hw_thttp_header *headers, size_t header_count);
int hw_thttp_append_error(hw_buf *dst, uint16_t code, const char *msg);

// 1 if a client-supplied header must be stripped before forwarding upstream: spoofable client IP
// headers (X-Real-IP, X-Forwarded-For, Forwarded, True-Client-IP, CF-Connecting-IP, X-Client-IP),
// hop-by-hop framing headers (Connection, Keep-Alive, Proxy-Connection, Transfer-Encoding, Upgrade,
// TE, Host, Content-Length), and holyWisp's internal proxy-secret header.
int hw_thttp_header_stripped(const char *name, size_t len);

// 1 if a header name is a valid RFC 9110 token (non-empty) and value has no CR, LF or NUL.
int hw_thttp_header_valid(const char *name, size_t name_len, const char *val, size_t val_len);

#endif
