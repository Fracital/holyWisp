/*
 * holywisp/wisp.h - Wisp v1/v2 packet codec (https://github.com/MercuryWorkshop/wisp-protocol).
 *
 * A packet is 1 byte type, 4 bytes little-endian stream id, payload. Pure functions, no I/O.
 */
#ifndef HOLYWISP_WISP_H
#define HOLYWISP_WISP_H

#include <stddef.h>
#include <stdint.h>

#define HW_WISP_HEADER_LEN  5
#define HW_WISP_MAJOR       2
#define HW_WISP_MINOR       1
#define HW_WISP_V2_PROTOCOL "wisp-v2"

enum hw_wisp_type {
	HW_WISP_CONNECT = 0x01,
	HW_WISP_DATA = 0x02,
	HW_WISP_CONTINUE = 0x03,
	HW_WISP_CLOSE = 0x04,
	HW_WISP_INFO = 0x05
};

enum hw_stream_type {
	HW_STREAM_TCP = 0x01,
	HW_STREAM_UDP = 0x02,
	HW_STREAM_TERM = 0x03,       // Twisp: a PTY running the command named in the hostname field
	HW_STREAM_HTTP = 0x04,       // Transparent HTTP/S: structured HTTP over a Wisp v2 stream (ext 0xE5)
	HW_STREAM_PAGE_BUNDLE = 0x05 // STomp server-side 1-RTT page bundle over a Wisp v2 stream (ext 0xE7)
};

// The longest host a CONNECT for a TCP or UDP stream may name (a DNS name's limit).
#define HW_WISP_HOST_MAX 255
// The longest command line a Twisp CONNECT may carry in the hostname field: a command line is not
// a host name, and 255 bytes cut a shell one-liner short.
#define HW_TWISP_CMD_MAX 4096

// Twisp resize: payload rows(u16 LE) cols(u16 LE).
#define HW_WISP_TWISP_RESIZE 0xF0
// Lanes (docs/webtransport.md, "Lanes"): the first packet of each extra WebTransport stream a
// client opens, on stream 0, payload index(u8). Never valid anywhere else (an unknown type there).
#define HW_WISP_LANE 0xE1
// Stream credit (a byte window per TCP or Twisp stream toward the client): client -> server,
// payload limit(u64 LE), the total DATA payload bytes the server may have sent on the stream from
// its start. Bytes after it are reserved. Only on a session where both INFOs named HW_EXT_CREDIT.
#define HW_WISP_CREDIT 0xE2
// The smallest initial window: a client that names a smaller one gets this.
#define HW_WISP_CREDIT_MIN 16384
// Upload credit (docs/extensions.md; a byte window per TCP or Twisp stream toward the server):
// server -> client, payload limit(u64 LE), the total DATA payload bytes the client may have sent on
// the stream from its start. Bytes after it are reserved. Only on a session where both INFOs named
// HW_EXT_UPLOAD_CREDIT.
#define HW_WISP_UPLOAD_CREDIT 0xE4
// Virtual LAN (docs/extensions.md, "0xE6 virtual LAN"): both ways, payload op(u8) then the op's
// body. Only on a session where both INFOs named HW_EXT_VLAN together with credit and upload credit.
#define HW_WISP_VLAN     0xE6
#define HW_VLAN_VERSION  1
#define HW_VLAN_FLAG_UDP 0x01
// Ids of the streams the server opens with ACCEPT: the top bit set, so they never meet the client's.
#define HW_VLAN_SERVER_ID 0x80000000u

enum hw_vlan_op {
	HW_VLAN_JOIN = 0x01,
	HW_VLAN_LEAVE = 0x02,
	HW_VLAN_LISTEN = 0x03,
	HW_VLAN_UNLISTEN = 0x04,
	HW_VLAN_ANNOUNCE = 0x05,
	HW_VLAN_WITHDRAW = 0x06,
	HW_VLAN_RENAME = 0x07,
	HW_VLAN_ROOM_SET = 0x08,
	HW_VLAN_ALLOW = 0x09,
	HW_VLAN_DISALLOW = 0x0A,
	HW_VLAN_BAN = 0x0B,
	HW_VLAN_UNBAN = 0x0C,
	HW_VLAN_KICK = 0x0D,
	HW_VLAN_CLOSE_ROOM = 0x0E,
	HW_VLAN_ASSIGN = 0x81,
	HW_VLAN_REFUSED = 0x82,
	HW_VLAN_PEER = 0x83,
	HW_VLAN_SERVICE = 0x84,
	HW_VLAN_ACCEPT = 0x85,
	HW_VLAN_SYNCED = 0x86,
	HW_VLAN_ROOM = 0x87,
	HW_VLAN_LEFT = 0x88
};
#define HW_VLAN_ROOM_WHITELIST 0x01

enum hw_close_reason {
	HW_CLOSE_UNKNOWN = 0x01,
	HW_CLOSE_VOLUNTARY = 0x02,
	HW_CLOSE_NETWORK_ERROR = 0x03,
	HW_CLOSE_INCOMPATIBLE = 0x04,
	// server only
	HW_CLOSE_INVALID_INFO = 0x41,
	HW_CLOSE_UNREACHABLE = 0x42,
	HW_CLOSE_NO_RESPONSE = 0x43,
	HW_CLOSE_REFUSED = 0x44,
	HW_CLOSE_TRANSFER_TIMEOUT = 0x47,
	HW_CLOSE_BLOCKED = 0x48,
	HW_CLOSE_THROTTLED = 0x49,
	// client only
	HW_CLOSE_CLIENT_ERROR = 0x81,
	// extensions
	HW_CLOSE_AUTH_BAD_PASSWORD = 0xc0,
	HW_CLOSE_AUTH_BAD_SIGNATURE = 0xc1,
	HW_CLOSE_AUTH_REQUIRED = 0xc2
};

enum hw_wisp_extension {
	HW_EXT_UDP = 0x01,
	HW_EXT_PASSWORD = 0x02,
	HW_EXT_CERTIFICATE = 0x03,
	HW_EXT_MOTD = 0x04,
	HW_EXT_STREAM_CONFIRM = 0x05,
	// Lanes, server -> client over WebTransport: meta lanes(u8), the most a session may have with
	// lane 0 included (0 or 1: none); further bytes are reserved.
	HW_EXT_LANES = 0xE1,
	// Stream credit. Server -> client: meta empty (any bytes are reserved). Client -> server, only
	// when the server's INFO had it: meta initial_window(u32 LE), further bytes reserved; a meta
	// under 4 bytes is as if the extension were absent.
	HW_EXT_CREDIT = 0xE2,
	// Stream limit (docs/extensions.md). Server -> client: meta max_streams(u32 LE), the most
	// streams the connection may have open at once, 0 for no limit; further bytes are reserved, and
	// a meta under 4 bytes is as if the extension were absent. Client -> server: meta empty (any
	// bytes are reserved).
	HW_EXT_STREAM_LIMIT = 0xE3,
	// Upload credit. Server -> client: meta initial_window(u32 LE), the bytes each TCP or Twisp
	// stream may send before its first grant; further bytes are reserved, and a meta under 4 bytes
	// is as if the extension were absent. Client -> server, only when the server's INFO had it:
	// meta empty (any bytes are reserved).
	HW_EXT_UPLOAD_CREDIT = 0xE4,
	// Transparent HTTP/S forwarding (docs/extensions.md). Off unless transparent-domain is
	// configured. Server -> client: meta version(u8)=1, flags(u8) (bit 0: HTTP/3+H2+H1.1 engine,
	// bit 1: streaming bodies); further bytes are reserved. Client -> server: meta empty.
	HW_EXT_TRANSPARENT_HTTP = 0xE5,
	// Virtual LAN (docs/extensions.md). Off unless vlan is on. Server -> client: meta version(u8),
	// flags(u8), prefix(4, network order), prefix_len(u8). Client -> server: version(u8), flags(u8).
	// Further bytes are reserved; a meta shorter than its fields is as if the extension were absent.
	HW_EXT_VLAN = 0xE6,
	// STomp server-side 1-RTT Page Bundle (libstomp_edge.so). Off unless stomp-edge-so is loaded.
	// Server -> client: meta version(u8)=1, flags(u8) (bit 0: zstd/br compression, bit 1: streaming
	// entries); further bytes are reserved. Client -> server: meta empty.
	HW_EXT_PAGE_BUNDLE = 0xE7
};

#define HW_THTTP_EXT_VERSION    1
#define HW_THTTP_FLAG_H3        0x01
#define HW_THTTP_FLAG_STREAMING 0x02

#define HW_PB_EXT_VERSION    1
#define HW_PB_FLAG_COMPRESS  0x01
#define HW_PB_FLAG_STREAMING 0x02

typedef struct hw_wisp_packet {
	uint8_t type;
	uint32_t stream_id;
	const uint8_t *payload;
	size_t payload_len;
} hw_wisp_packet;

typedef struct hw_wisp_connect {
	uint8_t stream_type;
	uint16_t port;
	const char *host; // not NUL-terminated
	size_t host_len;
} hw_wisp_connect;

// Everything an INFO packet can tell us (either direction).
typedef struct hw_wisp_info {
	uint8_t major;
	uint8_t minor;
	int has_udp;
	int has_stream_confirm;
	int has_password;      // extension present
	int password_required; // server->client meta byte
	const char *user;      // client->server, not NUL-terminated
	size_t user_len;
	const char *pass;
	size_t pass_len;
	const char *motd; // server->client
	size_t motd_len;
	int lanes;                      // server->client HW_EXT_LANES: lanes offered, lane 0 included; 0 when absent
	int has_credit;                 // HW_EXT_CREDIT present, whatever its meta
	int has_credit_window;          // ... with an initial window (client->server: a meta of 4 bytes or more)
	uint32_t credit_window;         // that window as sent, 0 without one
	int has_stream_limit;           // HW_EXT_STREAM_LIMIT present, whatever its meta
	int has_max_streams;            // ... with a limit (server->client: a meta of 4 bytes or more)
	uint32_t max_streams;           // that limit as sent (0: none), 0 without one
	int has_upload_credit;          // HW_EXT_UPLOAD_CREDIT present, whatever its meta
	int has_upload_window;          // ... with an initial window (server->client: a meta of 4 bytes or more)
	uint32_t upload_window;         // that window as sent, 0 without one
	int has_transparent_http;       // HW_EXT_TRANSPARENT_HTTP present
	uint8_t transparent_http_ver;   // server->client version byte (0 when absent)
	uint8_t transparent_http_flags; // server->client capability flags (0 when absent)
	int has_vlan;                   // HW_EXT_VLAN present with at least version and flags
	uint8_t vlan_version;
	uint8_t vlan_flags;
	int has_vlan_prefix;  // ... and (server->client) the prefix, 7 bytes of meta or more
	uint32_t vlan_prefix; // host byte order
	uint8_t vlan_prefix_len;
	int has_page_bundle;       // HW_EXT_PAGE_BUNDLE (0xE7) present
	uint8_t page_bundle_ver;   // server->client version byte (0 when absent)
	uint8_t page_bundle_flags; // server->client capability flags (0 when absent)
} hw_wisp_info;

static inline uint32_t hw_le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint16_t hw_le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}
static inline void hw_put_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}
static inline uint64_t hw_le64(const uint8_t *p) {
	return (uint64_t)hw_le32(p) | (uint64_t)hw_le32(p + 4) << 32;
}
static inline void hw_put_le64(uint8_t *p, uint64_t v) {
	hw_put_le32(p, (uint32_t)v);
	hw_put_le32(p + 4, (uint32_t)(v >> 32));
}
static inline void hw_put_le16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

// 0 on success, HW_ERR_INVALID when len < 5. payload points into data.
int hw_wisp_parse(const uint8_t *data, size_t len, hw_wisp_packet *p);
int hw_wisp_parse_connect(const hw_wisp_packet *p, hw_wisp_connect *out);
// Accepts both directions; unknown extensions are skipped. HW_ERR_INVALID on truncation.
int hw_wisp_parse_info(const hw_wisp_packet *p, hw_wisp_info *out);

void hw_wisp_write_header(uint8_t out[HW_WISP_HEADER_LEN], uint8_t type, uint32_t stream_id);
// Builders return bytes written, 0 when cap is too small.
size_t hw_wisp_build_connect(uint8_t *out, size_t cap, uint32_t stream_id, uint8_t stream_type, uint16_t port,
                             const char *host, size_t host_len);
size_t hw_wisp_build_continue(uint8_t out[HW_WISP_HEADER_LEN + 4], uint32_t stream_id, uint32_t buffer_remaining);
size_t hw_wisp_build_close(uint8_t out[HW_WISP_HEADER_LEN + 1], uint32_t stream_id, uint8_t reason);
// INFO header (type, stream 0, major, minor); append extensions with hw_wisp_build_extension.
size_t hw_wisp_build_info(uint8_t out[HW_WISP_HEADER_LEN + 2], uint8_t major, uint8_t minor);
size_t hw_wisp_build_extension(uint8_t *out, size_t cap, uint8_t id, const void *meta, uint32_t meta_len);
// LANE: type HW_WISP_LANE, stream 0, the index. Returns HW_WISP_HEADER_LEN + 1.
size_t hw_wisp_build_lane(uint8_t out[HW_WISP_HEADER_LEN + 1], uint8_t index);
// The index of a LANE packet: 0, or HW_ERR_INVALID when p is not one (another type, a stream other
// than 0, no index). Bytes after the index are reserved and ignored.
int hw_wisp_parse_lane(const hw_wisp_packet *p, uint8_t *index);
// CREDIT: type HW_WISP_CREDIT, the stream, limit as u64 LE. Returns HW_WISP_HEADER_LEN + 8.
size_t hw_wisp_build_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit);
// The limit a CREDIT packet carries: 0, or HW_ERR_INVALID when p is not one (another type, a
// payload under 8 bytes). Any stream id is taken; whether the packet applies to it is the
// receiver's question. Bytes after the limit are reserved and ignored.
int hw_wisp_parse_credit(const hw_wisp_packet *p, uint64_t *limit);
// UPLOAD_CREDIT: type HW_WISP_UPLOAD_CREDIT, the stream, limit as u64 LE. Returns
// HW_WISP_HEADER_LEN + 8.
size_t hw_wisp_build_upload_credit(uint8_t out[HW_WISP_HEADER_LEN + 8], uint32_t stream_id, uint64_t limit);
// The limit an UPLOAD_CREDIT packet carries: 0, or HW_ERR_INVALID when p is not one (another
// type, a payload under 8 bytes). Bytes after the limit are reserved and ignored.
int hw_wisp_parse_upload_credit(const hw_wisp_packet *p, uint64_t *limit);

// VLAN: type HW_WISP_VLAN, the stream, op, then body. Returns bytes written, 0 when cap is short.
size_t hw_wisp_build_vlan(uint8_t *out, size_t cap, uint32_t stream_id, uint8_t op, const void *body, size_t body_len);

const char *hw_wisp_type_str(uint8_t type);
const char *hw_close_reason_str(uint8_t reason);

#endif
