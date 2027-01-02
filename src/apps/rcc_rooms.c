/*
 * apps/rcc_rooms.c - First-party Roblox RCC game room module (`use rcc_rooms;`).
 *
 * Ports local-rcc (frames, .rbxl loader, schema loader, bitstream, join-batch replicator,
 * replay loader, and wt-relay session state machine) into holyWisp's HW_APP_ABI_VERSION 1
 * module interface, using holyWisp's event loop, hw_buf, hw_sys_*, and HW_* logging.
 *
 * Runtime zstd dependency: libzstd is loaded lazily via hw_sys_dlopen so the server binary
 * has no hard link dependency on libzstd.
 */
#include "rcc_rooms.h"

#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/blake2b.h"
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "../engine/lobby_orch.h"
#include "../engine/luau_vm.h"
#include "rcc_motion.h"
#include "rcc_place_xml.h"
#include "rcc_rooms_aoi.h"
#include "roblox_catalog.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define RCC_MAX_STREAM_MSG   (64u << 20)
#define RCC_MAX_FILE_BYTES   (64u << 20)
#define RCC_MAX_CHUNK_UNCOMP (128u << 20)
#define RCC_FIRST_NEW_ID     0x00100000u
#define RCC_REC_HDR          12u
#define RCC_DEFAULT_MAX_ROOM 64u
#define RCC_TICKET_TTL_SEC   120
#define RCC_SQRT2_F          1.4142135623730950488f

#define RBXL_MAGIC "<roblox!\x89\xff\x0d\x0a\x1a\x0a"

// ---- Runtime-dlopen libzstd loader (no hard link dependency) ----------------------------------

typedef struct rcc_zstd_api {
	void *dl;
	size_t (*compress)(void *dst, size_t dst_cap, const void *src, size_t src_size, int level);
	size_t (*compress_bound)(size_t src_size);
	size_t (*decompress)(void *dst, size_t dst_cap, const void *src, size_t comp_size);
	unsigned (*is_error)(size_t code);
	int ready;
} rcc_zstd_api;

static pthread_once_t g_zstd_once = PTHREAD_ONCE_INIT;
static rcc_zstd_api g_zstd;

static int load_sym(void *dl, const char *name, void *fn_out) {
	void *sym = hw_sys_dlsym(dl, name);
	if (!sym) return -1;
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

static void zstd_init_once(void) {
	void *dl = hw_sys_dlopen("libzstd.so.1");
	if (!dl) dl = hw_sys_dlopen("libzstd.so");
	if (!dl) return;
	if (load_sym(dl, "ZSTD_compress", &g_zstd.compress) != 0 ||
	    load_sym(dl, "ZSTD_compressBound", &g_zstd.compress_bound) != 0 ||
	    load_sym(dl, "ZSTD_decompress", &g_zstd.decompress) != 0 ||
	    load_sym(dl, "ZSTD_isError", &g_zstd.is_error) != 0) {
		hw_sys_dlclose(dl);
		memset(&g_zstd, 0, sizeof(g_zstd));
		return;
	}
	g_zstd.dl = dl;
	g_zstd.ready = 1;
}

static const rcc_zstd_api *rcc_zstd(void) {
	pthread_once(&g_zstd_once, zstd_init_once);
	return g_zstd.ready ? &g_zstd : NULL;
}

// ---- Math helpers (avoids -lm link requirement) -----------------------------------------------

static float rcc_fabsf(float x) {
	return x < 0.0f ? -x : x;
}

static float rcc_sqrtf(float x) {
	if (x <= 0.0f) return 0.0f;
	float g = x >= 1.0f ? x : 1.0f;
	for (int i = 0; i < 24; i++) {
		g = 0.5f * (g + x / g);
	}
	return g;
}

static int rcc_is_finite_f32(float x) {
	uint32_t u = 0;
	memcpy(&u, &x, sizeof(u));
	return (u & 0x7f800000u) != 0x7f800000u;
}

static int rcc_cmp_f32(const void *a, const void *b) {
	float fa = *(const float *)a;
	float fb = *(const float *)b;
	return (fa > fb) - (fa < fb);
}

// ---- Small utility helpers --------------------------------------------------------------------

static void set_err(char *err, size_t cap, const char *msg) {
	if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "error");
}

static void hex_encode_lower(const uint8_t *in, size_t len, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0x0f];
	}
	out[len * 2] = '\0';
}

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	return -1;
}

static int hex_decode_lower(const char *hex, size_t hex_len, uint8_t *out, size_t out_len) {
	if (!hex || !out || hex_len != out_len * 2) return -1;
	for (size_t i = 0; i < out_len; i++) {
		int hi = hex_nibble(hex[i * 2]);
		int lo = hex_nibble(hex[i * 2 + 1]);
		if (hi < 0 || lo < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return 0;
}

static uint64_t get_le64(const uint8_t *p) {
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
	return v;
}

static uint64_t now_us(clockid_t clk) {
	struct timespec ts;
	clock_gettime(clk, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void put_le(uint8_t *p, uint64_t v, int n) {
	for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

// ---- wt-relay frame codec & per-stream framing (byte-identical to local-rcc/src/frames.c) -----

int hw_rcc_frame_parse(const uint8_t *data, size_t len, hw_rcc_frame *out) {
	if (!data || !out || len < 5) return -1;
	out->type = data[0];
	out->id = ((uint32_t)data[1] << 24) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 8) | data[4];
	out->payload = data + 5;
	out->len = len - 5;
	return 0;
}

int hw_rcc_frame_encode(hw_buf *out, uint8_t type, uint32_t id, const void *payload, size_t len) {
	uint8_t hdr[5] = {type, (uint8_t)(id >> 24), (uint8_t)(id >> 16), (uint8_t)(id >> 8), (uint8_t)id};
	if (hw_buf_append(out, hdr, sizeof(hdr)) != 0) return -1;
	return len ? hw_buf_append(out, payload, len) : 0;
}

int hw_rcc_stream_msg_encode(hw_buf *out, int flag, const void *body, size_t len) {
	if (len > 0x7fffffffu) return -1;
	uint32_t w = (uint32_t)len | (flag ? 0x80000000u : 0u);
	uint8_t hdr[4] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w};
	if (hw_buf_append(out, hdr, 4) != 0) return -1;
	return len ? hw_buf_append(out, body, len) : 0;
}

int hw_rcc_stream_feed(hw_rcc_stream_rx *rx, uint32_t stream_id, const void *data, size_t len, hw_rcc_msg_cb cb,
                       void *ud) {
	if (len > 0 && hw_buf_append(&rx->buf, data, len) != 0) return -1;
	rx->bytes += len;

	const uint8_t *p = hw_buf_head(&rx->buf);
	size_t avail = hw_buf_avail(&rx->buf);
	size_t off = 0;
	int parsed = 0;

	if (!rx->have_hdr) {
		if (avail < HW_RCC_STREAM_HDR_LEN) return 0;
		memcpy(rx->hdr, p, HW_RCC_STREAM_HDR_LEN);
		rx->have_hdr = 1;
		off = HW_RCC_STREAM_HDR_LEN;
	}

	while (avail - off >= 4) {
		uint32_t w = ((uint32_t)p[off] << 24) | ((uint32_t)p[off + 1] << 16) | ((uint32_t)p[off + 2] << 8) | p[off + 3];
		uint32_t mlen = w & 0x7fffffffu;
		if (mlen > RCC_MAX_STREAM_MSG) return -1;
		if (avail - off - 4 < mlen) break;
		if (cb) cb(ud, stream_id, rx->hdr, (int)(w >> 31), p + off + 4, mlen);
		off += 4 + mlen;
		rx->messages++;
		parsed++;
	}
	hw_buf_consume(&rx->buf, off);
	return parsed;
}

// ---- Bit-level writer/reader (byte-identical to local-rcc/src/bitstream.c) --------------------

void hw_rcc_bits_init(hw_rcc_bits *b) {
	hw_buf_init(&b->buf);
	b->bitpos = 0;
}

void hw_rcc_bits_free(hw_rcc_bits *b) {
	hw_buf_free(&b->buf);
	b->bitpos = 0;
}

int hw_rcc_bits_write(hw_rcc_bits *b, uint64_t value, unsigned nbits) {
	for (int i = (int)nbits - 1; i >= 0; i--) {
		if (b->bitpos == 0 && hw_buf_append_u8(&b->buf, 0) != 0) return -1;
		if ((value >> i) & 1u) b->buf.data[b->buf.len - 1] |= (uint8_t)(0x80u >> b->bitpos);
		b->bitpos = (b->bitpos + 1) & 7u;
	}
	return 0;
}

void hw_rcc_bits_align(hw_rcc_bits *b) {
	b->bitpos = 0;
}

int hw_rcc_bits_write_bytes(hw_rcc_bits *b, const void *data, size_t len) {
	if (b->bitpos == 0) return len ? hw_buf_append(&b->buf, data, len) : 0;
	const uint8_t *p = data;
	for (size_t i = 0; i < len; i++) {
		if (hw_rcc_bits_write(b, p[i], 8) != 0) return -1;
	}
	return 0;
}

int hw_rcc_bits_write_varint(hw_rcc_bits *b, uint64_t v) {
	do {
		uint8_t byte = (uint8_t)(v & 0x7fu);
		v >>= 7;
		if (v) byte |= 0x80u;
		if (hw_rcc_bits_write(b, byte, 8) != 0) return -1;
	} while (v);
	return 0;
}

int hw_rcc_bits_write_string(hw_rcc_bits *b, const char *s, size_t len) {
	if (hw_rcc_bits_write_varint(b, len) != 0) return -1;
	return hw_rcc_bits_write_bytes(b, s, len);
}

int hw_rcc_br_read(hw_rcc_bitreader *r, unsigned nbits, uint64_t *out) {
	if (nbits > 64 || r->bit + nbits > r->len * 8) return -1;
	uint64_t v = 0;
	for (unsigned i = 0; i < nbits; i++, r->bit++) {
		v = (v << 1) | ((r->data[r->bit >> 3] >> (7 - (r->bit & 7))) & 1u);
	}
	*out = v;
	return 0;
}

int hw_rcc_br_varint(hw_rcc_bitreader *r, uint64_t *out) {
	uint64_t v = 0;
	uint64_t byte = 0;
	for (unsigned shift = 0; shift < 64; shift += 7) {
		if (hw_rcc_br_read(r, 8, &byte) != 0) return -1;
		v |= (byte & 0x7fu) << shift;
		if (!(byte & 0x80u)) {
			*out = v;
			return 0;
		}
	}
	return -1;
}

size_t hw_rcc_br_remaining_bits(const hw_rcc_bitreader *r) {
	return r->len * 8 - r->bit;
}

// ---- Axis-aligned rotation table & 0x81 service parser (local-rcc/src/schema.c) ---------------

static const float K_AXES[6][3] = {
    {1.0f, 0.0f, 0.0f},  {0.0f, 1.0f, 0.0f},  {0.0f, 0.0f, 1.0f},
    {-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f},
};

int hw_rcc_rot_from_id(uint8_t id, float m[9]) {
	if (id < 1 || id > 36) return -1;
	const float *c0 = K_AXES[(id - 1) / 6];
	const float *c1 = K_AXES[(id - 1) % 6];
	m[0] = c0[0];
	m[1] = c1[0];
	m[3] = c0[1];
	m[4] = c1[1];
	m[6] = c0[2];
	m[7] = c1[2];
	m[2] = c0[1] * c1[2] - c1[1] * c0[2];
	m[5] = c1[0] * c0[2] - c0[0] * c1[2];
	m[8] = c0[0] * c1[1] - c1[0] * c0[1];
	return 0;
}

uint8_t hw_rcc_rot_to_id(const float m[9]) {
	for (uint8_t id = 1; id <= 36; id++) {
		float r[9];
		hw_rcc_rot_from_id(id, r);
		int same = 1;
		for (int i = 0; i < 9 && same; i++) same = rcc_fabsf(r[i] - m[i]) < 1e-4f;
		if (same && rcc_fabsf(r[8]) + rcc_fabsf(r[5]) + rcc_fabsf(r[2]) > 0.5f) return id;
	}
	return 0;
}

static int rd_varint(const uint8_t *p, size_t len, size_t *pos, uint64_t *out) {
	uint64_t v = 0;
	for (unsigned shift = 0; shift < 64; shift += 7) {
		if (*pos >= len) return -1;
		uint8_t b = p[(*pos)++];
		v |= (uint64_t)(b & 0x7fu) << shift;
		if (!(b & 0x80u)) {
			*out = v;
			return 0;
		}
	}
	return -1;
}

int hw_rcc_services_parse(const uint8_t *msg, size_t len, hw_rcc_service_ids *out) {
	out->count = 0;
	if (len < 14 || msg[0] != 0x81) return -1;
	size_t pos = 13;
	uint64_t count = 0;
	if (rd_varint(msg, len, &pos, &count) != 0) return -1;
	for (uint64_t i = 0; i < count; i++) {
		uint64_t peer = 0;
		if (rd_varint(msg, len, &pos, &peer) != 0 || pos + 8 > len) return -1;
		if (out->count < HW_RCC_MAX_SERVICES) {
			out->id[out->count] = (uint32_t)msg[pos] | ((uint32_t)msg[pos + 1] << 8) | ((uint32_t)msg[pos + 2] << 16) |
			                      ((uint32_t)msg[pos + 3] << 24);
			out->class_id[out->count] = (int)((uint32_t)msg[pos + 4] | ((uint32_t)msg[pos + 5] << 8));
			out->count++;
		}
		pos += 8;
	}
	return 0;
}

int hw_rcc_services_find(const uint8_t *msg, size_t len, int class_id, uint32_t *id_out) {
	hw_rcc_service_ids s;
	if (hw_rcc_services_parse(msg, len, &s) != 0) return -1;
	for (size_t i = 0; i < s.count; i++) {
		if (s.class_id[i] == class_id) {
			*id_out = s.id[i];
			return 0;
		}
	}
	return -1;
}

// ---- Minimal zero-dependency JSON cursor for schema.json & HTTP/WS control payloads -----------

typedef struct jcur {
	const char *p;
	const char *end;
} jcur;

static void j_ws(jcur *c) {
	while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static int j_expect(jcur *c, char ch) {
	j_ws(c);
	if (c->p >= c->end || *c->p != ch) return -1;
	c->p++;
	return 0;
}

static int j_parse_str(jcur *c, char *out, size_t cap) {
	j_ws(c);
	if (c->p >= c->end || *c->p != '"') return -1;
	c->p++;
	size_t n = 0;
	while (c->p < c->end && *c->p != '"') {
		char ch = *c->p++;
		if (ch == '\\') {
			if (c->p >= c->end) return -1;
			char esc = *c->p++;
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				ch = esc;
				break;
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			case 'u':
				if (c->end - c->p < 4) return -1;
				c->p += 4;
				ch = '?';
				break;
			default:
				return -1;
			}
		}
		if (out && cap > 0 && n + 1 < cap) out[n++] = ch;
	}
	if (c->p >= c->end || *c->p != '"') return -1;
	c->p++;
	if (out && cap > 0) out[n] = '\0';
	return 0;
}

static int j_parse_i64(jcur *c, int64_t *out) {
	j_ws(c);
	if (c->p >= c->end) return -1;
	int neg = 0;
	if (*c->p == '-') {
		neg = 1;
		c->p++;
	}
	if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
	uint64_t uv = 0;
	uint64_t lim = neg ? ((uint64_t)INT64_MAX + 1u) : (uint64_t)INT64_MAX;
	while (c->p < c->end && isdigit((unsigned char)*c->p)) {
		unsigned d = (unsigned)(*c->p - '0');
		if (uv > (lim - d) / 10u) {
			uv = lim;
		} else {
			uv = uv * 10u + d;
		}
		c->p++;
	}
	// Skip fractional/exponent part if present.
	if (c->p < c->end && *c->p == '.') {
		c->p++;
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
	}
	if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
		c->p++;
		if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
	}
	if (out) {
		if (neg) {
			*out = (uv >= (uint64_t)INT64_MAX + 1u) ? INT64_MIN : -(int64_t)uv;
		} else {
			*out = (int64_t)uv;
		}
	}
	return 0;
}

static int j_skip_value(jcur *c, int depth);

static int j_skip_array(jcur *c, int depth) {
	if (depth > 32 || j_expect(c, '[') != 0) return -1;
	j_ws(c);
	if (c->p < c->end && *c->p == ']') {
		c->p++;
		return 0;
	}
	for (;;) {
		if (j_skip_value(c, depth + 1) != 0) return -1;
		j_ws(c);
		if (c->p < c->end && *c->p == ',') {
			c->p++;
			continue;
		}
		return j_expect(c, ']');
	}
}

static int j_skip_object(jcur *c, int depth) {
	if (depth > 32 || j_expect(c, '{') != 0) return -1;
	j_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		if (j_parse_str(c, NULL, 0) != 0) return -1;
		if (j_expect(c, ':') != 0) return -1;
		if (j_skip_value(c, depth + 1) != 0) return -1;
		j_ws(c);
		if (c->p < c->end && *c->p == ',') {
			c->p++;
			continue;
		}
		return j_expect(c, '}');
	}
}

static int j_skip_value(jcur *c, int depth) {
	j_ws(c);
	if (c->p >= c->end) return -1;
	char ch = *c->p;
	if (ch == '"') return j_parse_str(c, NULL, 0);
	if (ch == '{') return j_skip_object(c, depth);
	if (ch == '[') return j_skip_array(c, depth);
	if (ch == '-' || isdigit((unsigned char)ch)) return j_parse_i64(c, NULL);
	if (c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
		c->p += 5;
		return 0;
	}
	if (c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		return 0;
	}
	return -1;
}

static int j_object_get_str(const char *json, size_t len, const char *want_key, char *out, size_t cap) {
	jcur c = {json, json + len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return -1;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0) return -1;
		if (j_expect(&c, ':') != 0) return -1;
		if (strcmp(key, want_key) == 0) {
			return j_parse_str(&c, out, cap);
		}
		if (j_skip_value(&c, 0) != 0) return -1;
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

static int j_object_get_i64(const char *json, size_t len, const char *want_key, int64_t *out) {
	jcur c = {json, json + len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return -1;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0) return -1;
		if (j_expect(&c, ':') != 0) return -1;
		if (strcmp(key, want_key) == 0) {
			return j_parse_i64(&c, out);
		}
		if (j_skip_value(&c, 0) != 0) return -1;
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

static int j_object_get_f64(const char *json, size_t len, const char *want_key, double *out) {
	jcur c = {json, json + len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return -1;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0) return -1;
		if (j_expect(&c, ':') != 0) return -1;
		if (strcmp(key, want_key) == 0) {
			j_ws(&c);
			char nb[40];
			size_t n = 0;
			while (c.p + n < c.end && n + 1 < sizeof(nb) && strchr("+-0123456789.eE", c.p[n]) != NULL) {
				nb[n] = c.p[n];
				n++;
			}
			if (n == 0) return -1;
			nb[n] = '\0';
			char *endp = NULL;
			double v = strtod(nb, &endp);
			if (endp != nb + n || !isfinite(v)) return -1;
			*out = v;
			return 0;
		}
		if (j_skip_value(&c, 0) != 0) return -1;
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

static int j_object_get_bool(const char *json, size_t len, const char *want_key, int *out) {
	jcur c = {json, json + len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return -1;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0) return -1;
		if (j_expect(&c, ':') != 0) return -1;
		if (strcmp(key, want_key) == 0) {
			j_ws(&c);
			if (c.end - c.p >= 4 && memcmp(c.p, "true", 4) == 0) {
				if (out) *out = 1;
				return 0;
			}
			if (c.end - c.p >= 5 && memcmp(c.p, "false", 5) == 0) {
				if (out) *out = 0;
				return 0;
			}
			return -1;
		}
		if (j_skip_value(&c, 0) != 0) return -1;
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

// ---- Replication schema loader (data/schema.json) ---------------------------------------------

static int parse_schema_prop(jcur *c, hw_rcc_schema_prop *pr) {
	memset(pr, 0, sizeof(*pr));
	if (j_expect(c, '{') != 0) return -1;
	j_ws(c);
	char name[256] = "";
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		pr->name = strdup("");
		return pr->name ? 0 : -1;
	}
	for (;;) {
		char key[64];
		if (j_parse_str(c, key, sizeof(key)) != 0 || j_expect(c, ':') != 0) return -1;
		if (strcmp(key, "name") == 0) {
			if (j_parse_str(c, name, sizeof(name)) != 0) return -1;
		} else if (strcmp(key, "type") == 0) {
			int64_t v = 0;
			if (j_parse_i64(c, &v) != 0) return -1;
			pr->type = (uint8_t)v;
		} else if (strcmp(key, "id") == 0) {
			int64_t v = 0;
			if (j_parse_i64(c, &v) != 0) return -1;
			pr->id = (uint16_t)v;
		} else {
			if (j_skip_value(c, 0) != 0) return -1;
		}
		j_ws(c);
		if (c->p < c->end && *c->p == ',') {
			c->p++;
			continue;
		}
		if (j_expect(c, '}') != 0) return -1;
		break;
	}
	pr->name = strdup(name);
	return pr->name ? 0 : -1;
}

static int parse_schema_class(jcur *c, hw_rcc_schema_class *sc) {
	memset(sc, 0, sizeof(*sc));
	if (j_expect(c, '{') != 0) return -1;
	j_ws(c);
	char name[256] = "";
	size_t prop_cap = 0;
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		sc->name = strdup("");
		return sc->name ? 0 : -1;
	}
	for (;;) {
		char key[64];
		if (j_parse_str(c, key, sizeof(key)) != 0 || j_expect(c, ':') != 0) return -1;
		if (strcmp(key, "name") == 0) {
			if (j_parse_str(c, name, sizeof(name)) != 0) return -1;
		} else if (strcmp(key, "props") == 0) {
			if (j_expect(c, '[') != 0) return -1;
			j_ws(c);
			if (c->p < c->end && *c->p == ']') {
				c->p++;
			} else {
				for (;;) {
					if (sc->prop_count == prop_cap) {
						size_t ncap = prop_cap ? prop_cap * 2 : 16;
						hw_rcc_schema_prop *np = realloc(sc->props, ncap * sizeof(*np));
						if (!np) return -1;
						sc->props = np;
						prop_cap = ncap;
					}
					if (parse_schema_prop(c, &sc->props[sc->prop_count]) != 0) return -1;
					sc->prop_count++;
					j_ws(c);
					if (c->p < c->end && *c->p == ',') {
						c->p++;
						continue;
					}
					if (j_expect(c, ']') != 0) return -1;
					break;
				}
			}
		} else {
			if (j_skip_value(c, 0) != 0) return -1;
		}
		j_ws(c);
		if (c->p < c->end && *c->p == ',') {
			c->p++;
			continue;
		}
		if (j_expect(c, '}') != 0) return -1;
		break;
	}
	sc->name = strdup(name);
	return sc->name ? 0 : -1;
}

int hw_rcc_schema_load(const char *path, hw_rcc_schema *out, char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	FILE *f = fopen(path, "rb");
	if (!f) {
		if (err && err_cap) snprintf(err, err_cap, "cannot open %s", path);
		return -1;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		set_err(err, err_cap, "seek failed");
		return -1;
	}
	long sz = ftell(f);
	if (sz <= 0 || (size_t)sz > RCC_MAX_FILE_BYTES || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		set_err(err, err_cap, "invalid schema size");
		return -1;
	}
	char *text = malloc((size_t)sz + 1);
	if (!text || fread(text, 1, (size_t)sz, f) != (size_t)sz) {
		fclose(f);
		free(text);
		set_err(err, err_cap, "read failed");
		return -1;
	}
	fclose(f);
	text[sz] = '\0';

	jcur c = {text, text + sz};
	int found_classes = 0;
	size_t cap = 0;
	if (j_expect(&c, '{') != 0) goto fail;
	j_ws(&c);
	if (c.p < c.end && *c.p != '}') {
		for (;;) {
			char key[64];
			if (j_parse_str(&c, key, sizeof(key)) != 0 || j_expect(&c, ':') != 0) goto fail;
			if (strcmp(key, "classes") == 0) {
				found_classes = 1;
				if (j_expect(&c, '[') != 0) goto fail;
				j_ws(&c);
				if (c.p < c.end && *c.p == ']') {
					c.p++;
				} else {
					for (;;) {
						if (out->class_count == cap) {
							size_t ncap = cap ? cap * 2 : 256;
							hw_rcc_schema_class *nc = realloc(out->classes, ncap * sizeof(*nc));
							if (!nc) goto fail;
							out->classes = nc;
							cap = ncap;
						}
						if (parse_schema_class(&c, &out->classes[out->class_count]) != 0) goto fail;
						out->class_count++;
						j_ws(&c);
						if (c.p < c.end && *c.p == ',') {
							c.p++;
							continue;
						}
						if (j_expect(&c, ']') != 0) goto fail;
						break;
					}
				}
			} else {
				if (j_skip_value(&c, 0) != 0) goto fail;
			}
			j_ws(&c);
			if (c.p < c.end && *c.p == ',') {
				c.p++;
				continue;
			}
			if (j_expect(&c, '}') != 0) goto fail;
			break;
		}
	}
	free(text);
	if (!found_classes) {
		hw_rcc_schema_free(out);
		set_err(err, err_cap, "schema has no classes array");
		return -1;
	}
	return 0;

fail:
	free(text);
	hw_rcc_schema_free(out);
	set_err(err, err_cap, "malformed schema.json");
	return -1;
}

void hw_rcc_schema_free(hw_rcc_schema *s) {
	if (!s) return;
	for (size_t i = 0; i < s->class_count; i++) {
		for (size_t k = 0; k < s->classes[i].prop_count; k++) free(s->classes[i].props[k].name);
		free(s->classes[i].props);
		free(s->classes[i].name);
	}
	free(s->classes);
	memset(s, 0, sizeof(*s));
}

int hw_rcc_schema_class_id(const hw_rcc_schema *s, const char *name) {
	for (size_t i = 0; i < s->class_count; i++) {
		if (strcmp(s->classes[i].name, name) == 0) return (int)i;
	}
	return -1;
}

int hw_rcc_schema_prop_index(const hw_rcc_schema *s, int class_id, const char *name) {
	if (class_id < 0 || (size_t)class_id >= s->class_count) return -1;
	const hw_rcc_schema_class *c = &s->classes[class_id];
	for (size_t i = 0; i < c->prop_count; i++) {
		if (strcmp(c->props[i].name, name) == 0) return (int)i;
	}
	return -1;
}

// ---- Roblox binary place loader (.rbxl / .rbxm, local-rcc/src/rbxl.c) -------------------------

static long lz4_block_decode(const uint8_t *src, size_t slen, uint8_t *dst, size_t dcap) {
	size_t ip = 0;
	size_t op = 0;
	while (ip < slen) {
		uint8_t token = src[ip++];
		size_t lit = token >> 4;
		if (lit == 15) {
			uint8_t b;
			do {
				if (ip >= slen) return -1;
				b = src[ip++];
				if (lit > dcap - op || b > (dcap - op) - lit) return -1;
				lit += b;
			} while (b == 255);
		}
		if (lit > slen - ip || lit > dcap - op) return -1;
		memcpy(dst + op, src + ip, lit);
		ip += lit;
		op += lit;
		if (ip >= slen) break;
		if (slen - ip < 2) return -1;
		size_t offset = (size_t)src[ip] | ((size_t)src[ip + 1] << 8);
		ip += 2;
		if (offset == 0 || offset > op) return -1;
		size_t mlen = token & 15;
		if (mlen == 15) {
			uint8_t b;
			do {
				if (ip >= slen) return -1;
				b = src[ip++];
				if (mlen > dcap - op || b > (dcap - op) - mlen) return -1;
				mlen += b;
			} while (b == 255);
		}
		if (mlen > dcap - op || 4u > (dcap - op) - mlen) return -1;
		mlen += 4;
		for (size_t i = 0; i < mlen; i++, op++) dst[op] = dst[op - offset];
	}
	return (long)op;
}

static uint8_t *chunk_payload(const uint8_t *hdr, const uint8_t *end, size_t *out_len) {
	uint32_t clen = 0;
	uint32_t ulen = 0;
	memcpy(&clen, hdr + 4, 4);
	memcpy(&ulen, hdr + 8, 4);
	if (ulen > RCC_MAX_CHUNK_UNCOMP) return NULL;
	const uint8_t *data = hdr + 16;
	size_t avail = (size_t)(end - data);
	uint8_t *out = malloc(ulen ? ulen : 1);
	if (!out) return NULL;
	if (clen == 0) {
		if (ulen > avail) {
			free(out);
			return NULL;
		}
		if (ulen) memcpy(out, data, ulen);
	} else {
		if (clen > avail) {
			free(out);
			return NULL;
		}
		uint32_t magic = 0;
		if (clen >= 4) memcpy(&magic, data, 4);
		if (magic == 0xFD2FB528u) {
			const rcc_zstd_api *zs = rcc_zstd();
			if (!zs) {
				free(out);
				return NULL;
			}
			size_t r = zs->decompress(out, ulen, data, clen);
			if (zs->is_error(r) || r != ulen) {
				free(out);
				return NULL;
			}
		} else if (lz4_block_decode(data, clen, out, ulen) != (long)ulen) {
			free(out);
			return NULL;
		}
	}
	*out_len = ulen;
	return out;
}

typedef struct rbxl_cur {
	const uint8_t *p;
	size_t len;
	size_t pos;
	int bad;
} rbxl_cur;

static int need(rbxl_cur *c, size_t n) {
	if (c->bad || c->len - c->pos < n) {
		c->bad = 1;
		return 0;
	}
	return 1;
}

static uint32_t rd_u32(rbxl_cur *c) {
	uint32_t v = 0;
	if (need(c, 4)) {
		memcpy(&v, c->p + c->pos, 4);
		c->pos += 4;
	}
	return v;
}

static uint8_t rd_u8(rbxl_cur *c) {
	return need(c, 1) ? c->p[c->pos++] : 0;
}

static char *rd_str(rbxl_cur *c, size_t *len_out) {
	uint32_t n = rd_u32(c);
	if (!need(c, n)) return NULL;
	char *s = malloc((size_t)n + 1);
	if (!s) {
		c->bad = 1;
		return NULL;
	}
	if (n) memcpy(s, c->p + c->pos, n);
	s[n] = '\0';
	c->pos += n;
	if (len_out) *len_out = n;
	return s;
}

static int read_interleaved(rbxl_cur *c, size_t count, size_t width, uint8_t *out) {
	if (count > SIZE_MAX / width || !need(c, count * width)) return -1;
	const uint8_t *src = c->p + c->pos;
	for (size_t i = 0; i < count; i++) {
		for (size_t b = 0; b < width; b++) out[i * width + b] = src[b * count + i];
	}
	c->pos += count * width;
	return 0;
}

static uint32_t be32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t be64(const uint8_t *p) {
	return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}

static int32_t unzig32(uint32_t v) {
	return (int32_t)((v >> 1) ^ (uint32_t)-(int32_t)(v & 1u));
}

static int64_t unzig64(uint64_t v) {
	return (int64_t)((v >> 1) ^ (uint64_t)-(int64_t)(v & 1u));
}

static float unrot_f32(uint32_t v) {
	uint32_t r = (v >> 1) | (v << 31);
	float f = 0.0f;
	memcpy(&f, &r, 4);
	return f;
}

static int read_i32s(rbxl_cur *c, size_t count, int32_t *out) {
	uint8_t *tmp = malloc(count * 4 + 1);
	if (!tmp) return -1;
	if (read_interleaved(c, count, 4, tmp) != 0) {
		free(tmp);
		return -1;
	}
	for (size_t i = 0; i < count; i++) out[i] = unzig32(be32(tmp + i * 4));
	free(tmp);
	return 0;
}

static int read_i64s(rbxl_cur *c, size_t count, int64_t *out) {
	uint8_t *tmp = malloc(count * 8 + 1);
	if (!tmp) return -1;
	if (read_interleaved(c, count, 8, tmp) != 0) {
		free(tmp);
		return -1;
	}
	for (size_t i = 0; i < count; i++) out[i] = unzig64(be64(tmp + i * 8));
	free(tmp);
	return 0;
}

static int read_u64s(rbxl_cur *c, size_t count, uint64_t *out) {
	uint8_t *tmp = malloc(count * 8 + 1);
	if (!tmp) return -1;
	if (read_interleaved(c, count, 8, tmp) != 0) {
		free(tmp);
		return -1;
	}
	for (size_t i = 0; i < count; i++) out[i] = be64(tmp + i * 8);
	free(tmp);
	return 0;
}

static int read_f32s(rbxl_cur *c, size_t count, float *out) {
	uint8_t *tmp = malloc(count * 4 + 1);
	if (!tmp) return -1;
	if (read_interleaved(c, count, 4, tmp) != 0) {
		free(tmp);
		return -1;
	}
	for (size_t i = 0; i < count; i++) out[i] = unrot_f32(be32(tmp + i * 4));
	free(tmp);
	return 0;
}

static int read_refs(rbxl_cur *c, size_t count, int32_t *out) {
	if (read_i32s(c, count, out) != 0) return -1;
	for (size_t i = 1; i < count; i++) out[i] = (int32_t)((uint32_t)out[i] + (uint32_t)out[i - 1]);
	return 0;
}

static int inst_add_prop(hw_rcc_instance *in, const char *name, uint8_t type, const void *raw, size_t len) {
	hw_rcc_prop *np = realloc(in->props, (in->prop_count + 1) * sizeof(*np));
	if (!np) return -1;
	in->props = np;
	hw_rcc_prop *p = &np[in->prop_count];
	p->name = strdup(name);
	p->type = type;
	p->raw = malloc(len ? len : 1);
	if (!p->name || !p->raw) {
		free(p->name);
		free(p->raw);
		return -1;
	}
	if (len) memcpy(p->raw, raw, len);
	p->raw_len = len;
	in->prop_count++;
	return 0;
}

static int parse_prop(hw_rcc_place *pl, rbxl_cur *c) {
	uint32_t class_id = rd_u32(c);
	char *name = rd_str(c, NULL);
	uint8_t type = rd_u8(c);
	if (c->bad || !name) {
		free(name);
		return -1;
	}

	hw_rcc_class *cls = NULL;
	for (size_t i = 0; i < pl->class_count; i++) {
		if (pl->classes[i].id == class_id) cls = &pl->classes[i];
	}
	if (!cls) {
		free(name);
		return 0;
	}

	size_t n = 0;
	int32_t *refs = malloc((cls->instance_count + 1) * sizeof(int32_t));
	if (!refs) {
		free(name);
		return -1;
	}
	for (size_t i = 0; i < pl->instance_count && n < cls->instance_count; i++) {
		if (pl->instances[i].ref >= 0 && pl->instances[i].class_id == class_id) refs[n++] = (int32_t)i;
	}

	int rc = 0;
	switch (type) {
	case HW_RCC_PT_STRING:
	case 0x1D: // legacy Bytecode string array
		for (size_t i = 0; i < n && !c->bad; i++) {
			size_t sl = 0;
			char *s = rd_str(c, &sl);
			if (!s) {
				rc = -1;
				break;
			}
			rc |= inst_add_prop(&pl->instances[refs[i]], name, HW_RCC_PT_STRING, s, sl);
			free(s);
		}
		break;
	case HW_RCC_PT_BOOL:
	case HW_RCC_PT_FACES:
	case HW_RCC_PT_AXES:
		for (size_t i = 0; i < n; i++) {
			uint8_t v = rd_u8(c);
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v, 1);
		}
		break;
	case HW_RCC_PT_INT32:
	case HW_RCC_PT_ENUM:
	case HW_RCC_PT_BRICKCOLOR:
	case HW_RCC_PT_SHAREDSTRING: {
		int32_t *v = malloc((n + 1) * sizeof(int32_t));
		if (!v) {
			rc = -1;
			break;
		}
		if (type == HW_RCC_PT_INT32) {
			rc = read_i32s(c, n, v);
		} else {
			uint8_t *tmp = malloc(n * 4 + 1);
			rc = tmp ? read_interleaved(c, n, 4, tmp) : -1;
			for (size_t i = 0; rc == 0 && i < n; i++) v[i] = (int32_t)be32(tmp + i * 4);
			free(tmp);
		}
		for (size_t i = 0; rc == 0 && i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i], 4);
		free(v);
		break;
	}
	case HW_RCC_PT_INT64: {
		int64_t *v = malloc((n + 1) * sizeof(int64_t));
		if (!v) {
			rc = -1;
			break;
		}
		rc = read_i64s(c, n, v);
		for (size_t i = 0; rc == 0 && i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i], 8);
		free(v);
		break;
	}
	case HW_RCC_PT_SECURITYCAPS: {
		uint64_t *v = malloc((n + 1) * sizeof(uint64_t));
		if (!v) {
			rc = -1;
			break;
		}
		rc = read_u64s(c, n, v);
		for (size_t i = 0; rc == 0 && i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i], 8);
		free(v);
		break;
	}
	case HW_RCC_PT_FLOAT: {
		float *v = malloc((n + 1) * sizeof(float));
		if (!v) {
			rc = -1;
			break;
		}
		rc = read_f32s(c, n, v);
		for (size_t i = 0; rc == 0 && i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i], 4);
		free(v);
		break;
	}
	case HW_RCC_PT_DOUBLE:
		if (!need(c, n * 8)) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, c->p + c->pos, 8);
			c->pos += 8;
		}
		break;
	case HW_RCC_PT_UDIM: {
		float *sc = malloc((n + 1) * sizeof(float));
		int32_t *off = malloc((n + 1) * sizeof(int32_t));
		if (!sc || !off) {
			rc = -1;
		} else if (read_f32s(c, n, sc) != 0 || read_i32s(c, n, off) != 0) {
			rc = -1;
		} else {
			for (size_t i = 0; i < n; i++) {
				uint8_t raw[8];
				memcpy(raw, &sc[i], 4);
				memcpy(raw + 4, &off[i], 4);
				rc |= inst_add_prop(&pl->instances[refs[i]], name, type, raw, sizeof(raw));
			}
		}
		free(sc);
		free(off);
		break;
	}
	case HW_RCC_PT_UDIM2: {
		float *sx = malloc((n + 1) * sizeof(float));
		float *sy = malloc((n + 1) * sizeof(float));
		int32_t *ox = malloc((n + 1) * sizeof(int32_t));
		int32_t *oy = malloc((n + 1) * sizeof(int32_t));
		if (!sx || !sy || !ox || !oy) {
			rc = -1;
		} else if (read_f32s(c, n, sx) != 0 || read_f32s(c, n, sy) != 0 || read_i32s(c, n, ox) != 0 ||
		           read_i32s(c, n, oy) != 0) {
			rc = -1;
		} else {
			for (size_t i = 0; i < n; i++) {
				uint8_t raw[16];
				memcpy(raw, &sx[i], 4);
				memcpy(raw + 4, &ox[i], 4);
				memcpy(raw + 8, &sy[i], 4);
				memcpy(raw + 12, &oy[i], 4);
				rc |= inst_add_prop(&pl->instances[refs[i]], name, type, raw, sizeof(raw));
			}
		}
		free(sx);
		free(sy);
		free(ox);
		free(oy);
		break;
	}
	case HW_RCC_PT_RAY:
		if (!need(c, n * 24)) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, c->p + c->pos, 24);
			c->pos += 24;
		}
		break;
	case HW_RCC_PT_VECTOR3INT16:
		if (!need(c, n * 6)) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, c->p + c->pos, 6);
			c->pos += 6;
		}
		break;
	case HW_RCC_PT_NUMBERRANGE:
		if (!need(c, n * 8)) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, c->p + c->pos, 8);
			c->pos += 8;
		}
		break;
	case HW_RCC_PT_RECT: {
		float *v = malloc((n * 4 + 1) * sizeof(float));
		float *col = malloc((n + 1) * sizeof(float));
		if (!v || !col) {
			rc = -1;
		} else {
			for (size_t k = 0; rc == 0 && k < 4; k++) {
				rc = read_f32s(c, n, col);
				for (size_t i = 0; i < n; i++) v[i * 4 + k] = col[i];
			}
			for (size_t i = 0; rc == 0 && i < n; i++) {
				rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i * 4], 16);
			}
		}
		free(col);
		free(v);
		break;
	}
	case HW_RCC_PT_NUMBERSEQ:
	case HW_RCC_PT_COLORSEQ: {
		size_t rec_sz = type == HW_RCC_PT_NUMBERSEQ ? 12u : 20u;
		for (size_t i = 0; i < n && !c->bad; i++) {
			uint32_t kcnt = rd_u32(c);
			size_t bytes = (size_t)kcnt * rec_sz;
			if (kcnt > (1u << 16) || !need(c, bytes)) {
				rc = -1;
				break;
			}
			c->pos += bytes;
		}
		break;
	}
	case HW_RCC_PT_PHYSPROPS:
		for (size_t i = 0; i < n && !c->bad; i++) {
			size_t start = c->pos;
			uint8_t flags = rd_u8(c);
			if ((flags & 1u) != 0) {
				if (!need(c, 20)) {
					rc = -1;
					break;
				}
				c->pos += 20;
			}
			if ((flags & 2u) != 0) {
				if (!need(c, 4)) {
					rc = -1;
					break;
				}
				c->pos += 4;
			}
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, c->p + start, c->pos - start);
		}
		break;
	case HW_RCC_PT_UNIQUEID: {
		uint8_t *tmp = malloc(n * 16 + 1);
		if (!tmp) {
			rc = -1;
			break;
		}
		rc = read_interleaved(c, n, 16, tmp);
		for (size_t i = 0; rc == 0 && i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, tmp + i * 16, 16);
		}
		free(tmp);
		break;
	}
	case HW_RCC_PT_FONT:
		for (size_t i = 0; i < n && !c->bad; i++) {
			size_t flen = 0;
			char *family = rd_str(c, &flen);
			if (!family || !need(c, 3)) {
				free(family);
				rc = -1;
				break;
			}
			c->pos += 3; // weight(u16) + style(u8)
			char *cached = rd_str(c, NULL);
			free(cached);
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, family, flen);
			free(family);
		}
		break;
	case HW_RCC_PT_CONTENT: {
		// Modern Roblox binary Content (0x22): source_types(i32[n]), uris(u32 + str[]),
		// objects(u32 + refs[]), external_objects(u32 + refs[]).
		int32_t *stypes = malloc((n + 1) * sizeof(int32_t));
		if (!stypes || read_i32s(c, n, stypes) != 0) {
			free(stypes);
			rc = -1;
			break;
		}
		uint32_t uri_cnt = rd_u32(c);
		if (c->bad || uri_cnt > n) {
			free(stypes);
			rc = -1;
			break;
		}
		size_t uri_idx = 0;
		for (size_t i = 0; i < n && !c->bad; i++) {
			if (stypes[i] == 1 && uri_idx < uri_cnt) {
				size_t ulen = 0;
				char *u = rd_str(c, &ulen);
				if (!u) {
					rc = -1;
					break;
				}
				rc |= inst_add_prop(&pl->instances[refs[i]], name, type, u, ulen);
				free(u);
				uri_idx++;
			} else {
				rc |= inst_add_prop(&pl->instances[refs[i]], name, type, "", 0);
			}
		}
		free(stypes);
		c->pos = c->len;
		break;
	}
	case HW_RCC_PT_VECTOR3:
	case HW_RCC_PT_COLOR3:
	case HW_RCC_PT_VECTOR2: {
		size_t comps = type == HW_RCC_PT_VECTOR2 ? 2 : 3;
		float *v = malloc((n * comps + 1) * sizeof(float));
		if (!v) {
			rc = -1;
			break;
		}
		float *col = malloc((n + 1) * sizeof(float));
		for (size_t k = 0; col && rc == 0 && k < comps; k++) {
			rc = read_f32s(c, n, col);
			for (size_t i = 0; i < n; i++) v[i * comps + k] = col[i];
		}
		for (size_t i = 0; rc == 0 && i < n; i++) {
			rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i * comps], comps * 4);
		}
		free(col);
		free(v);
		break;
	}
	case HW_RCC_PT_COLOR3U8: {
		uint8_t *v = malloc(n * 3 + 1);
		if (!v || !need(c, n * 3)) {
			free(v);
			rc = -1;
			break;
		}
		for (size_t k = 0; k < 3; k++) {
			for (size_t i = 0; i < n; i++) v[i * 3 + k] = c->p[c->pos++];
		}
		for (size_t i = 0; i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i * 3], 3);
		free(v);
		break;
	}
	case HW_RCC_PT_REF: {
		int32_t *v = malloc((n + 1) * sizeof(int32_t));
		if (!v) {
			rc = -1;
			break;
		}
		rc = read_refs(c, n, v);
		for (size_t i = 0; rc == 0 && i < n; i++) rc |= inst_add_prop(&pl->instances[refs[i]], name, type, &v[i], 4);
		free(v);
		break;
	}
	case HW_RCC_PT_CFRAME:
	case HW_RCC_PT_OPTCFRAME: {
		float *rot = calloc(n * 9 + 1, sizeof(float));
		if (!rot) {
			rc = -1;
			break;
		}
		if (type == HW_RCC_PT_OPTCFRAME && rd_u8(c) != HW_RCC_PT_CFRAME) {
			free(rot);
			rc = -1;
			break;
		}
		for (size_t i = 0; i < n && !c->bad; i++) {
			uint8_t id = rd_u8(c);
			if (id == 0) {
				if (!need(c, 36)) break;
				memcpy(&rot[i * 9], c->p + c->pos, 36);
				c->pos += 36;
			} else if (hw_rcc_rot_from_id(id, &rot[i * 9]) != 0) {
				c->bad = 1;
				break;
			}
		}
		float *pos = malloc((n * 3 + 1) * sizeof(float));
		float *col = malloc((n + 1) * sizeof(float));
		for (size_t k = 0; pos && col && !c->bad && k < 3; k++) {
			if (read_f32s(c, n, col) != 0) break;
			for (size_t i = 0; i < n; i++) pos[i * 3 + k] = col[i];
		}
		const uint8_t *present = NULL;
		if (type == HW_RCC_PT_OPTCFRAME) {
			(void)rd_u8(c);
			if (need(c, n)) {
				present = c->p + c->pos;
				c->pos += n;
			}
		}
		for (size_t i = 0; pos && !c->bad && i < n; i++) {
			if (present && !present[i]) continue;
			float v[12];
			memcpy(v, &pos[i * 3], 12);
			memcpy(v + 3, &rot[i * 9], 36);
			rc |= inst_add_prop(&pl->instances[refs[i]], name, HW_RCC_PT_CFRAME, v, sizeof(v));
		}
		free(rot);
		free(pos);
		free(col);
		if (c->bad) rc = -1;
		break;
	}
	default:
		c->pos = c->len;
		break;
	}
	free(refs);
	free(name);
	return c->bad ? -1 : rc;
}

int hw_rcc_place_load(const char *path, hw_rcc_place *out, char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	FILE *f = fopen(path, "rb");
	if (!f) {
		set_err(err, err_cap, "cannot open place file");
		return -1;
	}
	uint8_t probe[4096];
	size_t pn = fread(probe, 1, sizeof(probe), f);
	if (pn < 7) {
		fclose(f);
		set_err(err, err_cap, "invalid place file size");
		return -1;
	}
	if (hw_rcc_place_is_xml(probe, pn)) {
		fclose(f);
		return hw_rcc_place_load_xml_file(path, out, err, err_cap);
	}
	if (pn < 32 || memcmp(probe, RBXL_MAGIC, 14) != 0) {
		fclose(f);
		set_err(err, err_cap, "not a Roblox .rbxl/.rbxm/.rbxlx/.rbxmx file");
		return -1;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		set_err(err, err_cap, "seek failed");
		return -1;
	}
	long fsz = ftell(f);
	if (fsz < 32 || (size_t)fsz > RCC_MAX_FILE_BYTES || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		set_err(err, err_cap, "invalid place file size");
		return -1;
	}
	uint8_t *file = malloc((size_t)fsz);
	if (!file || fread(file, 1, (size_t)fsz, f) != (size_t)fsz) {
		fclose(f);
		free(file);
		set_err(err, err_cap, "read failed");
		return -1;
	}
	fclose(f);
	int32_t n_classes = 0;
	int32_t n_inst = 0;
	memcpy(&n_classes, file + 16, 4);
	memcpy(&n_inst, file + 20, 4);
	if (n_classes < 0 || n_classes > (1 << 20) || n_inst < 0 || n_inst > (1 << 24)) {
		free(file);
		set_err(err, err_cap, "bad header counts");
		return -1;
	}

	out->classes = calloc((size_t)n_classes + 1, sizeof(hw_rcc_class));
	out->instances = calloc((size_t)n_inst + 1, sizeof(hw_rcc_instance));
	out->instance_count = (size_t)n_inst;
	if (!out->classes || !out->instances) {
		free(file);
		hw_rcc_place_free(out);
		set_err(err, err_cap, "oom");
		return -1;
	}
	for (size_t i = 0; i < out->instance_count; i++) {
		out->instances[i].ref = -1;
		out->instances[i].parent = -1;
	}

	const uint8_t *p = file + 32;
	const uint8_t *end = file + fsz;
	int rc = 0;
	int saw_end = 0;
	while (!saw_end && end - p >= 16) {
		char name[5] = {0};
		memcpy(name, p, 4);
		uint32_t clen = 0;
		uint32_t stored = 0;
		memcpy(&clen, p + 4, 4);
		memcpy(&stored, p + 8, 4);
		size_t ulen = 0;
		uint8_t *data = chunk_payload(p, end, &ulen);
		if (!data) {
			set_err(err, err_cap, "chunk decompress failed");
			rc = -1;
			break;
		}
		size_t step = 16u + (size_t)(clen ? clen : stored);
		if (step > (size_t)(end - p)) {
			free(data);
			set_err(err, err_cap, "truncated chunk");
			rc = -1;
			break;
		}
		p += step;

		rbxl_cur c = {data, ulen, 0, 0};
		if (strcmp(name, "INST") == 0) {
			uint32_t id = rd_u32(&c);
			char *cname = rd_str(&c, NULL);
			uint8_t svc = rd_u8(&c);
			uint32_t count = rd_u32(&c);
			int32_t *refs = (!c.bad && cname && out->class_count < (size_t)n_classes)
			                    ? malloc(((size_t)count + 1) * sizeof(int32_t))
			                    : NULL;
			if (!refs || read_refs(&c, count, refs) != 0) {
				free(cname);
				free(refs);
				free(data);
				set_err(err, err_cap, "bad INST");
				rc = -1;
				break;
			}
			hw_rcc_class *cls = &out->classes[out->class_count++];
			cls->id = id;
			cls->name = cname;
			cls->is_service = svc;
			cls->instance_count = count;
			for (uint32_t i = 0; i < count; i++) {
				if (refs[i] < 0 || (size_t)refs[i] >= out->instance_count) continue;
				out->instances[refs[i]].ref = refs[i];
				out->instances[refs[i]].class_id = id;
			}
			free(refs);
		} else if (strcmp(name, "PROP") == 0) {
			(void)parse_prop(out, &c);
		} else if (strcmp(name, "PRNT") == 0) {
			(void)rd_u8(&c);
			uint32_t count = rd_u32(&c);
			int32_t *kids = malloc(((size_t)count + 1) * sizeof(int32_t));
			int32_t *pars = malloc(((size_t)count + 1) * sizeof(int32_t));
			if (kids && pars && read_refs(&c, count, kids) == 0 && read_refs(&c, count, pars) == 0) {
				for (uint32_t i = 0; i < count; i++) {
					if (kids[i] >= 0 && (size_t)kids[i] < out->instance_count) {
						out->instances[kids[i]].parent = pars[i];
					}
				}
			}
			free(kids);
			free(pars);
		} else if (strcmp(name, "SSTR") == 0) {
			(void)rd_u32(&c);
			uint32_t count = rd_u32(&c);
			out->shared_strings = calloc((size_t)count + 1, sizeof(char *));
			out->shared_string_lens = calloc((size_t)count + 1, sizeof(size_t));
			for (uint32_t i = 0; out->shared_strings && out->shared_string_lens && i < count && !c.bad; i++) {
				if (need(&c, 16)) c.pos += 16;
				out->shared_strings[i] = rd_str(&c, &out->shared_string_lens[i]);
				out->shared_string_count++;
			}
		} else if (strcmp(name, "SIGN") == 0 && ulen >= 25 && memcmp(data, "END\0", 4) == 0) {
			saw_end = 1;
		} else if (strcmp(name, "END") == 0) {
			saw_end = 1;
		}
		free(data);
	}
	free(file);
	if (rc == 0 && !saw_end) {
		set_err(err, err_cap, "missing END chunk");
		rc = -1;
	}
	if (rc != 0) hw_rcc_place_free(out);
	return rc;
}

void hw_rcc_place_free(hw_rcc_place *p) {
	if (!p) return;
	for (size_t i = 0; i < p->class_count; i++) free(p->classes[i].name);
	for (size_t i = 0; i < p->instance_count; i++) {
		for (size_t k = 0; k < p->instances[i].prop_count; k++) {
			free(p->instances[i].props[k].name);
			free(p->instances[i].props[k].raw);
		}
		free(p->instances[i].props);
	}
	for (size_t i = 0; i < p->shared_string_count; i++) free(p->shared_strings[i]);
	free(p->shared_strings);
	free(p->shared_string_lens);
	free(p->classes);
	free(p->instances);
	memset(p, 0, sizeof(*p));
}

const hw_rcc_class *hw_rcc_place_class(const hw_rcc_place *p, uint32_t class_id) {
	for (size_t i = 0; i < p->class_count; i++) {
		if (p->classes[i].id == class_id) return &p->classes[i];
	}
	return NULL;
}

const hw_rcc_prop *hw_rcc_instance_prop(const hw_rcc_instance *in, const char *name) {
	for (size_t i = 0; i < in->prop_count; i++) {
		if (strcmp(in->props[i].name, name) == 0) return &in->props[i];
	}
	return NULL;
}

void hw_rcc_instance_name(const hw_rcc_instance *in, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const hw_rcc_prop *p = hw_rcc_instance_prop(in, "Name");
	size_t n = p ? p->raw_len : 0;
	if (n >= cap) n = cap - 1;
	if (n) memcpy(out, p->raw, n);
	out[n] = '\0';
}

// ---- Join batch replicator (byte-identical to local-rcc/src/joindata.c) -----------------------

struct hw_rcc_replicator {
	const hw_rcc_place *place;
	const hw_rcc_schema *schema;
	int32_t *order;
	size_t order_len;
};

static int visit_parent(const hw_rcc_place *p, int32_t ref, uint8_t *state, int32_t *order, size_t *n) {
	if (ref < 0 || (size_t)ref >= p->instance_count || p->instances[ref].ref < 0) return 0;
	if (state[ref] == 2) return 0;
	if (state[ref] == 1) return -1;
	state[ref] = 1;
	if (visit_parent(p, p->instances[ref].parent, state, order, n) != 0) return -1;
	state[ref] = 2;
	order[(*n)++] = ref;
	return 0;
}

hw_rcc_replicator *hw_rcc_replicator_new(const hw_rcc_place *place, const hw_rcc_schema *schema) {
	hw_rcc_replicator *r = calloc(1, sizeof(*r));
	if (!r) return NULL;
	r->place = place;
	r->schema = schema;
	r->order = calloc(place->instance_count + 1, sizeof(int32_t));
	uint8_t *state = calloc(place->instance_count + 1, 1);
	if (!r->order || !state) {
		free(state);
		hw_rcc_replicator_free(r);
		return NULL;
	}
	for (size_t i = 0; i < place->instance_count; i++) {
		if (visit_parent(place, (int32_t)i, state, r->order, &r->order_len) != 0) {
			free(state);
			hw_rcc_replicator_free(r);
			return NULL;
		}
	}
	free(state);
	return r;
}

void hw_rcc_replicator_free(hw_rcc_replicator *r) {
	if (!r) return;
	free(r->order);
	free(r);
}

static int put_bytes(hw_buf *b, const void *p, size_t n) {
	return n ? hw_buf_append(b, p, n) : 0;
}

static int put_u8(hw_buf *b, uint8_t v) {
	return hw_buf_append_u8(b, v);
}

static int put_u32le(hw_buf *b, uint32_t v) {
	uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
	return put_bytes(b, x, 4);
}

static int put_f32(hw_buf *b, float f) {
	uint32_t u = 0;
	memcpy(&u, &f, 4);
	return put_u32le(b, u);
}

static int put_varint(hw_buf *b, uint64_t v) {
	uint8_t x[10];
	size_t n = 0;
	do {
		x[n] = (uint8_t)(v & 0x7fu);
		v >>= 7;
		if (v) x[n] |= 0x80u;
		n++;
	} while (v);
	return put_bytes(b, x, n);
}

static int put_ref(hw_buf *b, uint32_t id) {
	return put_u8(b, 1) | put_u32le(b, id);
}

static int put_str(hw_buf *b, const void *s, size_t n) {
	return put_varint(b, n) | put_bytes(b, s, n);
}

static int32_t rd_prop_i32(const hw_rcc_prop *p) {
	int32_t v = 0;
	if (p->raw_len >= 4) memcpy(&v, p->raw, 4);
	return v;
}

static float rd_prop_f32(const hw_rcc_prop *p, size_t i) {
	float v = 0.0f;
	if (p->raw_len >= (i + 1) * 4) memcpy(&v, p->raw + i * 4, 4);
	return v;
}

static void brickcolor_rgb(int32_t id, uint8_t rgb[3]) {
	static const struct {
		int16_t id;
		uint8_t r;
		uint8_t g;
		uint8_t b;
	} palette[] = {
	    {1, 242, 243, 243},    {2, 161, 165, 162},    {3, 249, 233, 153},    {5, 215, 197, 154},
	    {6, 194, 218, 184},    {9, 232, 186, 200},    {11, 128, 187, 219},   {12, 203, 132, 66},
	    {18, 204, 142, 105},   {21, 196, 40, 28},     {22, 196, 112, 160},   {23, 13, 105, 172},
	    {24, 245, 205, 48},    {25, 98, 71, 50},      {26, 27, 42, 53},      {27, 109, 110, 108},
	    {28, 40, 127, 71},     {29, 161, 196, 140},   {36, 243, 207, 155},   {37, 75, 151, 75},
	    {38, 160, 95, 53},     {39, 193, 202, 222},   {40, 236, 236, 236},   {41, 205, 84, 75},
	    {42, 193, 223, 240},   {43, 123, 182, 232},   {44, 247, 241, 141},   {45, 180, 210, 228},
	    {47, 217, 133, 108},   {48, 132, 182, 141},   {49, 248, 241, 132},   {50, 236, 232, 222},
	    {100, 238, 196, 182},  {101, 218, 134, 122},  {102, 110, 153, 202},  {103, 199, 193, 183},
	    {104, 107, 50, 124},   {105, 226, 155, 64},   {106, 218, 133, 65},   {107, 0, 143, 156},
	    {108, 104, 92, 67},    {110, 67, 84, 147},    {111, 191, 183, 177},  {112, 104, 116, 172},
	    {113, 229, 173, 200},  {115, 199, 210, 60},   {116, 85, 165, 175},   {118, 183, 215, 213},
	    {119, 164, 189, 71},   {120, 217, 228, 167},  {121, 231, 172, 88},   {123, 211, 111, 76},
	    {124, 146, 57, 120},   {125, 234, 184, 146},  {126, 165, 165, 203},  {127, 220, 188, 129},
	    {128, 174, 122, 89},   {131, 156, 163, 168},  {133, 213, 115, 61},   {134, 216, 221, 86},
	    {135, 116, 134, 157},  {136, 135, 124, 98},   {137, 224, 152, 100},  {138, 149, 138, 115},
	    {140, 32, 58, 86},     {141, 39, 70, 45},     {143, 207, 226, 247},  {145, 121, 136, 161},
	    {146, 149, 142, 163},  {147, 147, 135, 103},  {148, 87, 88, 87},     {149, 22, 29, 50},
	    {150, 171, 173, 172},  {151, 120, 144, 130},  {153, 149, 121, 119},  {154, 123, 46, 47},
	    {157, 255, 246, 123},  {158, 225, 164, 194},  {192, 105, 64, 40},    {194, 163, 162, 165},
	    {199, 99, 95, 98},     {208, 229, 228, 223},  {217, 124, 92, 70},    {226, 253, 234, 141},
	    {301, 80, 109, 84},    {302, 91, 93, 105},    {303, 0, 16, 176},     {304, 44, 101, 29},
	    {305, 82, 124, 174},   {306, 51, 88, 130},    {307, 16, 42, 220},    {308, 61, 21, 133},
	    {309, 52, 142, 64},    {310, 91, 154, 76},    {311, 159, 161, 172},  {312, 89, 34, 89},
	    {313, 31, 128, 29},    {314, 159, 173, 192},  {315, 9, 137, 207},    {316, 123, 0, 123},
	    {317, 124, 156, 107},  {318, 138, 171, 133},  {319, 185, 196, 177},  {320, 202, 203, 209},
	    {321, 167, 94, 155},   {322, 123, 47, 123},   {323, 148, 190, 129},  {324, 168, 189, 153},
	    {325, 223, 223, 222},  {327, 121, 181, 181},  {328, 201, 201, 201},  {329, 4, 175, 236},
	    {330, 248, 217, 109},  {331, 255, 148, 148},  {332, 117, 0, 0},      {333, 105, 102, 92},
	    {334, 86, 66, 54},     {335, 108, 88, 75},    {336, 199, 172, 120},  {337, 215, 169, 75},
	    {338, 175, 148, 131},  {339, 143, 76, 42},    {340, 218, 134, 122},  {341, 170, 85, 0},
	    {342, 170, 0, 170},    {343, 170, 0, 0},      {344, 0, 255, 255},    {345, 0, 170, 0},
	    {346, 0, 0, 170},      {347, 255, 102, 204},  {348, 177, 167, 255},  {349, 180, 128, 255},
	    {350, 98, 37, 209},    {351, 255, 176, 0},    {352, 255, 89, 89},    {353, 177, 229, 166},
	    {354, 143, 76, 42},    {355, 110, 153, 202},  {356, 204, 142, 105},  {357, 199, 212, 228},
	    {358, 180, 210, 228},  {359, 175, 221, 255},  {360, 163, 162, 165},  {361, 86, 36, 36},
	    {362, 118, 104, 70},   {363, 178, 158, 115},  {364, 90, 76, 66},     {365, 124, 92, 70},
	    {1001, 248, 248, 248}, {1002, 205, 205, 205}, {1003, 17, 17, 17},    {1004, 255, 0, 0},
	    {1005, 255, 176, 0},   {1006, 180, 128, 255}, {1007, 163, 75, 75},   {1008, 193, 190, 66},
	    {1009, 255, 255, 0},   {1010, 0, 0, 255},     {1011, 0, 32, 96},     {1012, 33, 84, 185},
	    {1013, 4, 175, 236},   {1014, 170, 85, 0},    {1015, 170, 0, 170},   {1016, 255, 102, 204},
	    {1017, 255, 175, 0},   {1018, 18, 238, 212},  {1019, 0, 255, 255},   {1020, 0, 255, 0},
	    {1021, 58, 125, 21},   {1022, 127, 142, 100}, {1023, 140, 91, 159},  {1024, 175, 221, 255},
	    {1025, 255, 201, 201}, {1026, 177, 167, 255}, {1027, 159, 243, 233}, {1028, 204, 255, 204},
	    {1029, 255, 255, 204}, {1030, 255, 204, 153}, {1031, 98, 37, 209},   {1032, 255, 0, 191},
	};
	for (size_t i = 0; i < HW_ARRAY_LEN(palette); i++) {
		if (palette[i].id == id) {
			rgb[0] = palette[i].r;
			rgb[1] = palette[i].g;
			rgb[2] = palette[i].b;
			return;
		}
	}
	rgb[0] = 163;
	rgb[1] = 162;
	rgb[2] = 165;
}

static int put_quat(hw_buf *b, const float r[9]) {
	// Exact WebClient.wasm 6-byte packed quaternion (offset 0x1729f7b, table 0x5b423d1):
	//   table[big] = { {3,1,2}, {0,3,2}, {0,1,3}, {0,1,2} } (overwrite slot `big` with q[3]).
	//   Each component is 15-bit offset-binary: (trunc(sign * q[idx] / norm * sqrt(2) * 16383) + 16383) & 0x7fff.
	//   Output is 3 little-endian u16s: c[0], (c[1] | (c[2] << 15)) & 0xffff, ((big << 30) | (c[2] << 15)) >> 16.
	static const uint8_t K_QIDX[4][3] = {{3, 1, 2}, {0, 3, 2}, {0, 1, 3}, {0, 1, 2}};
	float q[4];
	float diag = 1.0f + r[0] + r[4] + r[8];
	if (diag > 0.0f) {
		float s = rcc_sqrtf(diag);
		q[0] = (r[7] - r[5]) / (2.0f * s);
		q[1] = (r[2] - r[6]) / (2.0f * s);
		q[2] = (r[3] - r[1]) / (2.0f * s);
		q[3] = s / 2.0f;
	} else if (r[0] > r[4] && r[0] > r[8]) {
		float s = -rcc_sqrtf(r[0] - r[4] - r[8] + 1.0f);
		q[0] = s / 2.0f;
		q[1] = (r[3] + r[1]) / (2.0f * s);
		q[2] = (r[6] + r[2]) / (2.0f * s);
		q[3] = (r[7] - r[5]) / (2.0f * s);
	} else if (r[4] <= r[8]) {
		float s = -rcc_sqrtf(r[8] - r[0] - r[4] + 1.0f);
		q[0] = (r[6] + r[2]) / (2.0f * s);
		q[1] = (r[7] + r[5]) / (2.0f * s);
		q[2] = s / 2.0f;
		q[3] = (r[3] - r[1]) / (2.0f * s);
	} else {
		float s = -rcc_sqrtf(r[4] - r[0] - r[8] + 1.0f);
		q[0] = (r[3] + r[1]) / (2.0f * s);
		q[1] = s / 2.0f;
		q[2] = (r[7] + r[5]) / (2.0f * s);
		q[3] = (r[2] - r[6]) / (2.0f * s);
	}
	int big = 0;
	for (int i = 1; i < 4; i++) {
		if (rcc_fabsf(q[i]) > rcc_fabsf(q[big])) big = i;
	}
	float norm = rcc_sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	float sign = q[big] < 0.0f ? -1.0f : 1.0f;
	uint32_t c[3] = {0, 0, 0};
	// Exact WebClient.wasm (0x87cc20/0x87cf20) CFrame replication codec:
	// skip `big` in ascending order, signed 15-bit two's complement, w = (big<<30)|(c[1]<<15)|c[2], LE.
	(void)K_QIDX;
	for (int i = 0, k = 0; i < 4; i++) {
		if (i == big) continue;
		float v = sign * q[i] / norm * RCC_SQRT2_F * 16383.0f;
		v += v < 0.0f ? -0.5f : 0.5f;
		c[k++] = (uint32_t)((int32_t)v & 0x7fff);
	}
	uint32_t w = ((uint32_t)big << 30) | (c[1] << 15) | c[2];
	uint8_t x[6] = {(uint8_t)c[0],     (uint8_t)(c[0] >> 8), (uint8_t)w,
	                (uint8_t)(w >> 8), (uint8_t)(w >> 16),   (uint8_t)(w >> 24)};
	return put_bytes(b, x, 6);
}

static int put_cframe(hw_buf *b, const hw_rcc_prop *p) {
	if (p->raw_len < 48) return -1;
	float v[12];
	memcpy(v, p->raw, sizeof(v));
	int rc = put_f32(b, v[0]) | put_f32(b, v[1]) | put_f32(b, v[2]);
	uint8_t id = hw_rcc_rot_to_id(v + 3);
	rc |= put_u8(b, id);
	if (!id) rc |= put_quat(b, v + 3);
	return rc;
}

typedef struct rcc_ps_dict {
	uint8_t (*keys)[16];
	size_t count;
	size_t cap;
	int max_entries; // <0 unlimited, 0 disabled, >0 cap
	hw_buf raw;
} rcc_ps_dict;

typedef struct enc_ctx {
	const hw_rcc_place *place;
	const uint32_t *new_id;
	rcc_ps_dict *ps_dict;
} enc_ctx;

static int ps_dict_add_source(rcc_ps_dict *d, const uint8_t *src, size_t src_len, uint8_t key_out[16]) {
	if (!d || d->max_entries == 0 || !src || src_len == 0) return 0;
	char cerr[128] = "";
	hw_luau_program *prog = hw_luau_compile((const char *)src, src_len, cerr, sizeof(cerr));
	if (!prog) return 0;
	size_t bc_len = 0;
	const uint8_t *bc = hw_luau_program_bytecode(prog, &bc_len);
	if (!bc || bc_len == 0) {
		hw_luau_program_free(prog);
		return 0;
	}
	uint8_t key16[16];
	hw_blake2b(bc, bc_len, key16, 16);
	for (size_t i = 0; i < d->count; i++) {
		if (memcmp(d->keys[i], key16, 16) == 0) {
			memcpy(key_out, key16, 16);
			hw_luau_program_free(prog);
			return 1;
		}
	}
	if (d->max_entries > 0 && (int)d->count >= d->max_entries) {
		hw_luau_program_free(prog);
		return 0;
	}
	if (d->count >= d->cap) {
		size_t ncap = d->cap ? d->cap * 2u : 16u;
		uint8_t(*nk)[16] = realloc(d->keys, ncap * sizeof(*nk));
		if (!nk) {
			hw_luau_program_free(prog);
			return -1;
		}
		d->keys = nk;
		d->cap = ncap;
	}
	int rc = put_bytes(&d->raw, key16, 16) | put_u8(&d->raw, 0x00) | put_varint(&d->raw, (uint32_t)bc_len) |
	         put_bytes(&d->raw, bc, bc_len);
	hw_luau_program_free(prog);
	if (rc != 0) return -1;
	memcpy(d->keys[d->count++], key16, 16);
	memcpy(key_out, key16, 16);
	return 1;
}

static int rcc_protected_string_limit_from_env(void) {
	const char *env = getenv("HW_RCC_PROTECTED_STRING_LIMIT");
	// Default to -1 so LocalScripts and ModuleScripts replicate when unset; explicit 0 still disables.
	if (!env || !env[0]) return -1;
	if (strcmp(env, "all") == 0 || strcmp(env, "-1") == 0) return -1;
	int v = atoi(env);
	return v > 0 ? v : 0;
}

static int write_value(hw_buf *b, const enc_ctx *cx, int idx, uint8_t net, const hw_rcc_prop *p) {
	hw_buf v = {0};
	int rc = 0;
	int ok = 1;
	switch (net) {
	case 2:
	case 8:
		if (p->type != HW_RCC_PT_STRING) {
			ok = 0;
			break;
		}
		rc = put_str(&v, p->raw, p->raw_len);
		break;
	case 49: {
		if (p->type != HW_RCC_PT_STRING) {
			ok = 0;
			break;
		}
		size_t n = p->raw_len > 127 ? 127 : p->raw_len;
		rc = put_u8(&v, (uint8_t)n) | put_bytes(&v, p->raw, n);
		break;
	}
	case 7:
		if (p->type != HW_RCC_PT_ENUM && p->type != HW_RCC_PT_INT32) {
			ok = 0;
			break;
		}
		rc = put_varint(&v, (uint32_t)rd_prop_i32(p));
		break;
	case 9:
		if (p->type != HW_RCC_PT_BOOL) {
			ok = 0;
			break;
		}
		rc = put_u8(&v, p->raw_len && p->raw[0] ? 1 : 0);
		break;
	case 10: {
		if (p->type != HW_RCC_PT_INT32) {
			ok = 0;
			break;
		}
		int32_t x = rd_prop_i32(p);
		rc = put_varint(&v, ((uint32_t)x << 1) ^ (uint32_t)(x >> 31));
		break;
	}
	case 11:
		if (p->type != HW_RCC_PT_FLOAT) {
			ok = 0;
			break;
		}
		rc = put_f32(&v, rd_prop_f32(p, 0));
		break;
	case 12: {
		double d = 0.0;
		if (p->type == HW_RCC_PT_DOUBLE && p->raw_len >= 8) {
			memcpy(&d, p->raw, 8);
		} else if (p->type == HW_RCC_PT_FLOAT) {
			d = (double)rd_prop_f32(p, 0);
		} else {
			ok = 0;
			break;
		}
		uint64_t u = 0;
		memcpy(&u, &d, 8);
		uint8_t le[8] = {(uint8_t)u,         (uint8_t)(u >> 8),  (uint8_t)(u >> 16), (uint8_t)(u >> 24),
		                 (uint8_t)(u >> 32), (uint8_t)(u >> 40), (uint8_t)(u >> 48), (uint8_t)(u >> 56)};
		rc = put_bytes(&v, le, 8);
		break;
	}
	case 13:
		if (p->type != HW_RCC_PT_UDIM || !p->raw || p->raw_len < 8) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, p->raw, 8);
		break;
	case 14:
		if (p->type != HW_RCC_PT_UDIM2 || !p->raw || p->raw_len < 16) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, p->raw, 16);
		break;
	case 16:
	case 17:
		if ((p->type != HW_RCC_PT_FACES && p->type != HW_RCC_PT_AXES && p->type != HW_RCC_PT_INT32) || !p->raw ||
		    p->raw_len < 1) {
			ok = 0;
			break;
		}
		rc = put_u8(&v, p->raw[0]);
		break;
	case 18: {
		if (p->type != HW_RCC_PT_BRICKCOLOR && p->type != HW_RCC_PT_INT32) {
			ok = 0;
			break;
		}
		uint16_t bc = (uint16_t)rd_prop_i32(p);
		uint8_t bc_le[2] = {(uint8_t)bc, (uint8_t)(bc >> 8)};
		rc = put_bytes(&v, bc_le, 2);
		break;
	}
	case 19:
		if (p->type != HW_RCC_PT_COLOR3) {
			ok = 0;
			break;
		}
		rc = put_f32(&v, rd_prop_f32(p, 0)) | put_f32(&v, rd_prop_f32(p, 1)) | put_f32(&v, rd_prop_f32(p, 2));
		break;
	case 20: {
		uint8_t rgb[3];
		if (p->type == HW_RCC_PT_COLOR3U8 && p->raw_len >= 3) {
			memcpy(rgb, p->raw, 3);
		} else if (p->type == HW_RCC_PT_BRICKCOLOR) {
			brickcolor_rgb(rd_prop_i32(p), rgb);
		} else if (p->type == HW_RCC_PT_INT32) {
			int32_t val = rd_prop_i32(p);
			if (strcmp(p->name, "Color3uint8") == 0 || (((uint32_t)val) & 0xff000000u) == 0xff000000u) {
				rgb[0] = (uint8_t)(((uint32_t)val >> 16) & 0xffu);
				rgb[1] = (uint8_t)(((uint32_t)val >> 8) & 0xffu);
				rgb[2] = (uint8_t)((uint32_t)val & 0xffu);
			} else {
				brickcolor_rgb(val, rgb);
			}
		} else if (p->type == HW_RCC_PT_COLOR3) {
			for (int i = 0; i < 3; i++) {
				float f = rd_prop_f32(p, (size_t)i);
				rgb[i] = (uint8_t)(f <= 0.0f ? 0 : f >= 1.0f ? 255 : f * 255.0f + 0.5f);
			}
		} else {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, rgb, 3);
		break;
	}
	case 21:
		if (p->type != HW_RCC_PT_VECTOR2) {
			ok = 0;
			break;
		}
		rc = put_f32(&v, rd_prop_f32(p, 0)) | put_f32(&v, rd_prop_f32(p, 1));
		break;
	case 22:
		if (p->type != HW_RCC_PT_VECTOR3) {
			ok = 0;
			break;
		}
		rc = put_f32(&v, rd_prop_f32(p, 0)) | put_f32(&v, rd_prop_f32(p, 1)) | put_f32(&v, rd_prop_f32(p, 2));
		break;
	case 23:
		if (p->type != HW_RCC_PT_NUMBERRANGE || !p->raw || p->raw_len < 8) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, p->raw, 8);
		break;
	case 24:
		if (p->type != HW_RCC_PT_RECT || !p->raw || p->raw_len < 16) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, p->raw, 16);
		break;
	case 25:
		if (p->type != HW_RCC_PT_PHYSPROPS || !p->raw || p->raw_len < 1 || p->raw_len > 25) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, p->raw, p->raw_len);
		break;
	case 27:
		if ((p->type != HW_RCC_PT_CFRAME && p->type != HW_RCC_PT_OPTCFRAME) || !p->raw || p->raw_len < 48) {
			ok = 0;
			break;
		}
		rc = put_cframe(&v, p);
		break;
	case 28: {
		if (p->type != HW_RCC_PT_REF) {
			ok = 0;
			break;
		}
		int32_t r = rd_prop_i32(p);
		if (r < 0 || (size_t)r >= cx->place->instance_count) {
			rc = put_u8(&v, 0);
		} else if (cx->new_id && cx->new_id[r]) {
			rc = put_ref(&v, cx->new_id[r]);
		} else {
			ok = 0;
		}
		break;
	}
	case 44: {
		int64_t x = 0;
		if (p->type == HW_RCC_PT_INT64 && p->raw_len >= 8) {
			memcpy(&x, p->raw, 8);
		} else if (p->type == HW_RCC_PT_INT32) {
			x = (int64_t)rd_prop_i32(p);
		} else {
			ok = 0;
			break;
		}
		uint64_t zz = ((uint64_t)x << 1) ^ (uint64_t)(x >> 63);
		rc = put_varint(&v, zz);
		break;
	}
	case 47: {
		// ProtectedString in join/replication prop stream is 16 raw BLAKE2b-128 bytes with no length prefix,
		// referencing an entry in the preceding 0xba 0x16 0x01 dictionary packet.
		if (!cx || !cx->ps_dict || (p->type != HW_RCC_PT_STRING && p->type != HW_RCC_PT_SHAREDSTRING) || !p->raw ||
		    p->raw_len == 0) {
			ok = 0;
			break;
		}
		uint8_t key16[16];
		int pr = ps_dict_add_source(cx->ps_dict, p->raw, p->raw_len, key16);
		if (pr < 0) {
			rc = -1;
			break;
		}
		if (pr == 0) {
			ok = 0;
			break;
		}
		rc = put_bytes(&v, key16, 16);
		break;
	}
	case 61: {
		// Content in join batches (0xba 0x16 0x04) and 0xbf new-instance items: 0x00 for None,
		// else 0x01 followed by varstr URI (verified against local-rcc joindata_decode.js).
		if (p->type != HW_RCC_PT_CONTENT && p->type != HW_RCC_PT_STRING) {
			ok = 0;
			break;
		}
		if (!p->raw || p->raw_len == 0) {
			rc = put_u8(&v, 0u);
		} else {
			rc = put_u8(&v, 1u) | put_str(&v, p->raw, p->raw_len);
		}
		break;
	}
	default:
		ok = 0;
		break;
	}
	if (ok && rc == 0) rc = put_u8(b, (uint8_t)idx) | put_bytes(b, hw_buf_head(&v), hw_buf_avail(&v));
	hw_buf_free(&v);
	return rc ? -1 : ok;
}

static const char *net_prop_name(const char *cls, const char *name) {
	if (strcmp(name, "BrickColor") == 0 || strcmp(name, "Color") == 0) return "Color3uint8";
	if (strcmp(name, "Size") == 0 && strcmp(cls, "Workspace") != 0) return "size";
	if (strcmp(name, "Shape") == 0 && strcmp(cls, "Part") == 0) return "shape";
	// Map legacy .rbxl/.rbxlx ContentId property names to 0.745 schema *Content names.
	if (strcmp(name, "Texture") == 0 &&
	    (strcmp(cls, "Decal") == 0 || strcmp(cls, "Texture") == 0 || strcmp(cls, "ParticleEmitter") == 0 ||
	     strcmp(cls, "Beam") == 0 || strcmp(cls, "Trail") == 0)) {
		return "TextureContent";
	}
	if (strcmp(name, "TexturePack") == 0 && (strcmp(cls, "Decal") == 0 || strcmp(cls, "Texture") == 0)) {
		return "TexturePackContent";
	}
	if (strcmp(cls, "ImageLabel") == 0 || strcmp(cls, "ImageButton") == 0) {
		if (strcmp(name, "Image") == 0) return "ImageContent";
		if (strcmp(name, "HoverImage") == 0) return "HoverImageContent";
		if (strcmp(name, "PressedImage") == 0) return "PressedImageContent";
	}
	if (strcmp(cls, "MeshPart") == 0 || strcmp(cls, "SpecialMesh") == 0) {
		if (strcmp(name, "MeshId") == 0) return "MeshContent";
		if (strcmp(name, "TextureID") == 0 || strcmp(name, "TextureId") == 0) return "TextureContent";
	}
	if (strcmp(cls, "Shirt") == 0 && strcmp(name, "ShirtTemplate") == 0) return "ShirtTemplateContent";
	if (strcmp(cls, "Pants") == 0 && strcmp(name, "PantsTemplate") == 0) return "PantsTemplateContent";
	if (strcmp(cls, "ShirtGraphic") == 0 && strcmp(name, "Graphic") == 0) return "TextureContent";
	if (strcmp(cls, "Sound") == 0 && strcmp(name, "SoundId") == 0) return "AudioContent";
	if (strcmp(cls, "Sound") == 0 && strcmp(name, "Playing") == 0) return "PlayingReplicator";
	if (strcmp(cls, "SurfaceAppearance") == 0) {
		if (strcmp(name, "ColorMap") == 0) return "ColorMapContent";
		if (strcmp(name, "MetalnessMap") == 0) return "MetalnessMapContent";
		if (strcmp(name, "NormalMap") == 0) return "NormalMapContent";
		if (strcmp(name, "RoughnessMap") == 0) return "RoughnessMapContent";
	}
	if (strcmp(cls, "Animation") == 0 && strcmp(name, "AnimationId") == 0) return "AnimationContent";
	if (strcmp(cls, "AudioPlayer") == 0 && strcmp(name, "Asset") == 0) return "AssetContent";
	if (strcmp(cls, "Tool") == 0 && strcmp(name, "TextureId") == 0) return "TextureContent";
	if (strcmp(cls, "Sky") == 0) {
		if (strcmp(name, "MoonTextureId") == 0) return "MoonTextureContent";
		if (strcmp(name, "SunTextureId") == 0) return "SunTextureContent";
		if (strcmp(name, "SkyboxBk") == 0) return "SkyboxBackContent";
		if (strcmp(name, "SkyboxDn") == 0) return "SkyboxDownContent";
		if (strcmp(name, "SkyboxFt") == 0) return "SkyboxFrontContent";
		if (strcmp(name, "SkyboxLf") == 0) return "SkyboxLeftContent";
		if (strcmp(name, "SkyboxRt") == 0) return "SkyboxRightContent";
		if (strcmp(name, "SkyboxUp") == 0) return "SkyboxUpContent";
	}
	return name;
}

static int parse_time_of_day_clock(const uint8_t *raw, size_t len, float *out) {
	if (!raw || len == 0 || len > 32u || !out) return -1;
	char buf[33];
	memcpy(buf, raw, len);
	buf[len] = '\0';
	const char *p = buf;
	while (*p == ' ' || *p == '\t') p++;
	if (!isdigit((unsigned char)*p)) return -1;
	char *endp = NULL;
	long h = strtol(p, &endp, 10);
	if (endp == p || h < 0 || h > 24 || *endp != ':') return -1;
	p = endp + 1;
	if (!isdigit((unsigned char)*p)) return -1;
	long m = strtol(p, &endp, 10);
	if (endp == p || m < 0 || m >= 60) return -1;
	double sec = 0.0;
	if (*endp == ':') {
		p = endp + 1;
		if (!isdigit((unsigned char)*p)) return -1;
		sec = strtod(p, &endp);
		if (endp == p || !isfinite(sec) || sec < 0.0 || sec >= 60.0) return -1;
	}
	while (*endp == ' ' || *endp == '\t') endp++;
	if (*endp != '\0') return -1;
	if (h == 24 && (m > 0 || sec > 0.0)) return -1;
	double clk = (double)h + (double)m / 60.0 + sec / 3600.0;
	if (clk < 0.0) clk = 0.0;
	if (clk > 24.0) clk = 24.0;
	*out = (float)clk;
	return 0;
}

int hw_rcc_replicator_service_props(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *out,
                                    size_t *prop_count) {
	static const char *const services[] = {"Lighting", "Workspace"};
	static const char *const ws_props[] = {"Gravity", "FallenPartsDestroyHeight"};
	const hw_rcc_place *p = r->place;
	const hw_rcc_schema *s = r->schema;
	enc_ctx cx = {p, NULL, NULL};
	hw_buf msg = {0};
	size_t n = 0;
	int rc = put_u8(&msg, 0xba);
	for (size_t i = 0; i < p->instance_count && rc == 0; i++) {
		const hw_rcc_instance *in = &p->instances[i];
		const hw_rcc_class *c = in->ref >= 0 ? hw_rcc_place_class(p, in->class_id) : NULL;
		if (!c || in->parent != -1) continue;
		int which = -1;
		for (int k = 0; k < 2; k++) {
			if (strcmp(c->name, services[k]) == 0) which = k;
		}
		if (which < 0) continue;
		int cid = hw_rcc_schema_class_id(s, c->name);
		uint32_t live = 0;
		for (size_t k = 0; k < svc->count; k++) {
			if (svc->class_id[k] == cid) live = svc->id[k];
		}
		if (cid < 0 || !live) continue;
		const hw_rcc_schema_class *sc = &s->classes[cid];
		int wrote_fallen = 0;
		int wrote_brightness = 0;
		int wrote_exposure = 0;
		int wrote_clocktime = 0;
		int has_tod_clock = 0;
		float tod_clock = 14.0f;
		int wrote_ambient = 0;
		int wrote_outdoor_ambient = 0;
		for (size_t j = 0; j < in->prop_count && rc == 0; j++) {
			const hw_rcc_prop *pr = &in->props[j];
			hw_rcc_prop pr_fix;
			uint8_t fog_zero[4];
			if (which == 1 && strcmp(pr->name, ws_props[0]) != 0 && strcmp(pr->name, ws_props[1]) != 0) continue;
			if (strcmp(pr->name, "Name") == 0) continue;
			if (which == 1 && strcmp(pr->name, "FallenPartsDestroyHeight") == 0) wrote_fallen = 1;
			if (which == 0 && strcmp(pr->name, "TimeOfDay") == 0 && pr->type == HW_RCC_PT_STRING && pr->raw &&
			    pr->raw_len > 0) {
				float parsed_clk = 14.0f;
				if (parse_time_of_day_clock(pr->raw, pr->raw_len, &parsed_clk) == 0) {
					tod_clock = parsed_clk;
					has_tod_clock = 1;
				}
			}
			if (which == 0 && pr->type == HW_RCC_PT_FLOAT && pr->raw && pr->raw_len >= 4) {
				float fv = rd_prop_f32(pr, 0);
				// Normalize extreme/corrupted Lighting values that blow out the viewport to pure white (e.g. Pizza
				// Place) by skipping here so the authentic Roblox defaults are emitted explicitly below.
				if (!rcc_is_finite_f32(fv)) continue;
				if (strcmp(pr->name, "Brightness") == 0) {
					if (fv <= 0.0f || fv > 3.0f) continue;
					wrote_brightness = 1;
				}
				if (strcmp(pr->name, "ExposureCompensation") == 0) {
					if (fv > 1.0f || fv < -3.0f) continue;
					wrote_exposure = 1;
				}
				if (strcmp(pr->name, "ClockTime") == 0) {
					if (fv < 0.0f || fv > 24.0f) continue;
					wrote_clocktime = 1;
				}
				if (strcmp(pr->name, "FogEnd") == 0 && fv < 100.0f) continue;
				// Pizza Place ships FogStart == FogEnd == 1e6: a zero-width fog ramp divides by zero in
				// the client shader and can paint the viewport solid FogColor. Whenever the ramp is empty
				// or inverted, send an explicit FogStart of 0 (never rely on the template's recorded value).
				if (strcmp(pr->name, "FogStart") == 0) {
					const hw_rcc_prop *fe = hw_rcc_instance_prop(in, "FogEnd");
					float fend = (fe && fe->type == HW_RCC_PT_FLOAT && fe->raw && fe->raw_len >= 4) ? rd_prop_f32(fe, 0)
					                                                                                : 100000.0f;
					if (fv >= fend || fv >= 100000.0f) {
						pr_fix = *pr;
						memset(fog_zero, 0, sizeof(fog_zero));
						pr_fix.raw = fog_zero;
						pr_fix.raw_len = 4;
						pr = &pr_fix;
					}
				}
			}
			if (which == 0 && strcmp(pr->name, "Ambient") == 0 && pr->type == HW_RCC_PT_COLOR3 && pr->raw &&
			    pr->raw_len >= 12) {
				float cr = rd_prop_f32(pr, 0), cg = rd_prop_f32(pr, 1), cb = rd_prop_f32(pr, 2);
				// Normalize blown-out white/near-white Ambient to authentic Roblox default (70, 70, 70).
				if (!rcc_is_finite_f32(cr) || !rcc_is_finite_f32(cg) || !rcc_is_finite_f32(cb) ||
				    (cr > 0.8f && cg > 0.8f && cb > 0.8f)) {
					continue;
				}
				wrote_ambient = 1;
			}
			if (which == 0 && strcmp(pr->name, "OutdoorAmbient") == 0 && pr->type == HW_RCC_PT_COLOR3 && pr->raw &&
			    pr->raw_len >= 12) {
				float cr = rd_prop_f32(pr, 0), cg = rd_prop_f32(pr, 1), cb = rd_prop_f32(pr, 2);
				// Normalize blown-out white/near-white OutdoorAmbient to authentic Roblox default (128, 128, 128).
				if (!rcc_is_finite_f32(cr) || !rcc_is_finite_f32(cg) || !rcc_is_finite_f32(cb) ||
				    (cr > 0.8f && cg > 0.8f && cb > 0.8f)) {
					continue;
				}
				wrote_outdoor_ambient = 1;
			}
			int pi = hw_rcc_schema_prop_index(s, cid, net_prop_name(c->name, pr->name));
			if (pi < 0) continue;
			hw_buf v = {0};
			int w = write_value(&v, &cx, 0, sc->props[pi].type, pr);
			if (w == 1) {
				uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
				rc |= put_u8(&msg, 0xdd) | put_ref(&msg, live) | put_bytes(&msg, id_le, 2) | put_u8(&msg, 1) |
				      put_bytes(&msg, hw_buf_head(&v) + 1, hw_buf_avail(&v) - 1);
				n++;
			} else if (w < 0) {
				rc = -1;
			}
			hw_buf_free(&v);
		}
		if (which == 0 && rc == 0) {
			const struct {
				const char *name;
				float val;
			} light_floats[3] = {
			    {"Brightness", 2.0f},
			    {"ExposureCompensation", 0.0f},
			    {"ClockTime", has_tod_clock ? tod_clock : 14.0f},
			};
			int light_written[3] = {wrote_brightness, wrote_exposure, wrote_clocktime};
			for (int k = 0; k < 3 && rc == 0; k++) {
				if (light_written[k]) continue;
				int pi = hw_rcc_schema_prop_index(s, cid, light_floats[k].name);
				if (pi >= 0 && sc->props[pi].type == 11) {
					uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
					rc |= put_u8(&msg, 0xdd) | put_ref(&msg, live) | put_bytes(&msg, id_le, 2) | put_u8(&msg, 1) |
					      put_f32(&msg, light_floats[k].val);
					n++;
				}
			}
			if (!wrote_ambient && rc == 0) {
				int pi = hw_rcc_schema_prop_index(s, cid, "Ambient");
				if (pi >= 0 && sc->props[pi].type == 19) {
					static const float amb_c = 70.0f / 255.0f;
					uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
					rc |= put_u8(&msg, 0xdd) | put_ref(&msg, live) | put_bytes(&msg, id_le, 2) | put_u8(&msg, 1) |
					      put_f32(&msg, amb_c) | put_f32(&msg, amb_c) | put_f32(&msg, amb_c);
					n++;
				}
			}
			if (!wrote_outdoor_ambient && rc == 0) {
				int pi = hw_rcc_schema_prop_index(s, cid, "OutdoorAmbient");
				if (pi >= 0 && sc->props[pi].type == 19) {
					static const float out_amb_c = 128.0f / 255.0f;
					uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
					rc |= put_u8(&msg, 0xdd) | put_ref(&msg, live) | put_bytes(&msg, id_le, 2) | put_u8(&msg, 1) |
					      put_f32(&msg, out_amb_c) | put_f32(&msg, out_amb_c) | put_f32(&msg, out_amb_c);
					n++;
				}
			}
		}
		if (which == 1 && !wrote_fallen && rc == 0) {
			int pi = hw_rcc_schema_prop_index(s, cid, "FallenPartsDestroyHeight");
			if (pi >= 0 && sc->props[pi].type == 11) {
				uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
				rc |= put_u8(&msg, 0xdd) | put_ref(&msg, live) | put_bytes(&msg, id_le, 2) | put_u8(&msg, 1) |
				      put_f32(&msg, -150.0f);
				n++;
			}
		}
	}
	rc |= put_u8(&msg, 0x00);
	if (rc == 0 && n) rc = put_bytes(out, hw_buf_head(&msg), hw_buf_avail(&msg));
	hw_buf_free(&msg);
	if (prop_count) *prop_count = n;
	return rc ? -1 : 0;
}

static const char *const K_CONTENT_SERVICES[] = {"Workspace",       "Lighting",   "ReplicatedStorage",
                                                 "ReplicatedFirst", "StarterGui", "StarterPack",
                                                 "StarterPlayer",   "Teams",      "SoundService"};

static int content_service(const hw_rcc_place *p, int32_t ref) {
	const hw_rcc_class *c = hw_rcc_place_class(p, p->instances[ref].class_id);
	if (!c || p->instances[ref].parent != -1) return -1;
	for (size_t i = 0; i < HW_ARRAY_LEN(K_CONTENT_SERVICES); i++) {
		if (strcmp(c->name, K_CONTENT_SERVICES[i]) == 0) return (int)i;
	}
	return -1;
}

static int is_descendant_of_tool(const hw_rcc_place *p, int32_t ref) {
	for (int depth = 0; depth < 64 && ref >= 0 && (size_t)ref < p->instance_count; depth++) {
		const hw_rcc_class *c = hw_rcc_place_class(p, p->instances[ref].class_id);
		if (c && c->name && strcmp(c->name, "Tool") == 0) return 1;
		ref = p->instances[ref].parent;
	}
	return 0;
}

static int is_static_map_part_class(const char *name) {
	if (!name) return 0;
	return strcmp(name, "Part") == 0 || strcmp(name, "WedgePart") == 0 || strcmp(name, "CornerWedgePart") == 0 ||
	       strcmp(name, "TrussPart") == 0 || strcmp(name, "SpawnLocation") == 0 || strcmp(name, "MeshPart") == 0 ||
	       strcmp(name, "UnionOperation") == 0 || strcmp(name, "Seat") == 0 || strcmp(name, "VehicleSeat") == 0;
}

static int rcc_replicator_join_batch_ex(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, uint32_t backpack_id,
                                        hw_buf *ps_dict_out, int ps_limit, hw_buf *out, size_t *instance_count) {
	const rcc_zstd_api *zs = rcc_zstd();
	if (!zs) return -1;

	const hw_rcc_place *p = r->place;
	const hw_rcc_schema *s = r->schema;

	uint32_t *live = calloc(p->instance_count + 1, sizeof(uint32_t));
	uint32_t *new_id = calloc(p->instance_count + 1, sizeof(uint32_t));
	if (!live || !new_id) {
		free(live);
		free(new_id);
		return -1;
	}
	for (size_t i = 0; i < p->instance_count; i++) {
		if (p->instances[i].ref < 0) continue;
		int si = content_service(p, (int32_t)i);
		if (si < 0) continue;
		int cid = hw_rcc_schema_class_id(s, K_CONTENT_SERVICES[si]);
		for (size_t k = 0; k < svc->count; k++) {
			if (svc->class_id[k] == cid) live[i] = svc->id[k];
		}
	}

	uint32_t next = RCC_FIRST_NEW_ID;
	for (size_t k = 0; k < r->order_len; k++) {
		int32_t ref = r->order[k];
		const hw_rcc_instance *in = &p->instances[ref];
		const hw_rcc_class *c = hw_rcc_place_class(p, in->class_id);
		if (!c || in->parent < 0) continue;
		int parent_is_hopper = 0;
		if (backpack_id != 0 && strcmp(c->name, "HopperBin") == 0) {
			const hw_rcc_class *pc = hw_rcc_place_class(p, p->instances[in->parent].class_id);
			if (pc && pc->name && strcmp(pc->name, "Hopper") == 0 && p->instances[in->parent].parent == -1) {
				parent_is_hopper = 1;
			}
		}
		if (!live[in->parent] && !new_id[in->parent] && !parent_is_hopper) continue;
		if (strcmp(c->name, "Camera") == 0 || strcmp(c->name, "Terrain") == 0 ||
		    strcmp(c->name, "ColorCorrectionEffect") == 0 || strcmp(c->name, "BloomEffect") == 0 ||
		    strcmp(c->name, "SunRaysEffect") == 0 || strcmp(c->name, "BlurEffect") == 0) {
			continue;
		}
		if (hw_rcc_schema_class_id(s, c->name) < 0) continue;
		new_id[ref] = next++;
	}

	rcc_ps_dict ps_dict;
	memset(&ps_dict, 0, sizeof(ps_dict));
	ps_dict.max_entries = (ps_dict_out != NULL) ? ps_limit : 0;
	enc_ctx cx = {p, new_id, (ps_dict_out != NULL && ps_limit != 0) ? &ps_dict : NULL};
	hw_buf raw = {0};
	size_t count = 0;
	int rc = 0;
	for (size_t k = 0; k < r->order_len && rc == 0; k++) {
		int32_t ref = r->order[k];
		if (!new_id[ref]) continue;
		const hw_rcc_instance *in = &p->instances[ref];
		const hw_rcc_class *c = hw_rcc_place_class(p, in->class_id);
		int cid = hw_rcc_schema_class_id(s, c->name);
		const hw_rcc_schema_class *sc = &s->classes[cid];

		int is_sp_hopper = 0;
		if (backpack_id != 0 && (strcmp(c->name, "HopperBin") == 0 || strcmp(c->name, "Tool") == 0) &&
		    in->parent >= 0) {
			const hw_rcc_class *pc = hw_rcc_place_class(p, p->instances[in->parent].class_id);
			if (pc && pc->name && (strcmp(pc->name, "StarterPack") == 0 || strcmp(pc->name, "Hopper") == 0) &&
			    p->instances[in->parent].parent == -1) {
				is_sp_hopper = 1;
			}
		}
		int tool_cid = is_sp_hopper ? hw_rcc_schema_class_id(s, "Tool") : -1;
		if (is_sp_hopper && tool_cid >= 0) {
			// Deferred to build_place_backpack_tools_packet() post-join after Player.Backpack exists.
			continue;
		}
		rc |= put_ref(&raw, new_id[ref]);
		uint8_t cls_le[2] = {(uint8_t)cid, (uint8_t)(cid >> 8)};
		rc |= put_bytes(&raw, cls_le, 2);
		int force_anchor = 0;
		if (is_static_map_part_class(c->name) && !is_descendant_of_tool(p, ref)) {
			const char *fa_env = getenv("HW_RCC_FORCE_ANCHOR");
			if (fa_env && strcmp(fa_env, "1") == 0) {
				force_anchor = 1;
			} else {
				// Only force-anchor parts that omit Anchored; respect explicit Anchored=false
				// so vehicles, balls, doors, and physics parts actually move in-game.
				if (!hw_rcc_instance_prop(in, "Anchored")) force_anchor = 1;
			}
		}
		for (size_t pi = 0; pi < sc->prop_count && pi < 0xff && rc == 0; pi++) {
			if (force_anchor && strcmp(sc->props[pi].name, "Anchored") == 0 && sc->props[pi].type == 9) {
				// Emit Anchored=true in-order so static map parts never collapse without welds.
				rc |= put_u8(&raw, (uint8_t)pi) | put_u8(&raw, 1);
				continue;
			}
			int wrote_prop = 0;
			for (size_t j = 0; j < in->prop_count; j++) {
				if (strcmp(net_prop_name(c->name, in->props[j].name), sc->props[pi].name) != 0 &&
				    strcmp(in->props[j].name, sc->props[pi].name) != 0)
					continue;
				int w = write_value(&raw, &cx, (int)pi, sc->props[pi].type, &in->props[j]);
				if (w < 0) rc = -1;
				if (w != 0) {
					wrote_prop = 1;
					break;
				}
			}
			if (!wrote_prop && rc == 0 && strcmp(c->name, "Part") == 0 && strcmp(sc->props[pi].name, "shape") == 0 &&
			    sc->props[pi].type == 7) {
				// Emit default Part.shape = 1 (Block) in-order so omitted shape never defaults to 0 (Ball).
				rc |= put_u8(&raw, (uint8_t)pi) | put_u8(&raw, 1);
			}
		}
		rc |= put_u8(&raw, 0xff);
		uint32_t parent_id = live[in->parent] ? live[in->parent] : new_id[in->parent];
		if (backpack_id != 0 && (strcmp(c->name, "Tool") == 0 || strcmp(c->name, "HopperBin") == 0) &&
		    in->parent >= 0) {
			const hw_rcc_class *pc = hw_rcc_place_class(p, p->instances[in->parent].class_id);
			if (pc && pc->name && strcmp(pc->name, "StarterPack") == 0 && p->instances[in->parent].parent == -1) {
				parent_id = backpack_id;
			}
		}
		rc |= put_ref(&raw, parent_id);
		count++;
	}
	free(new_id);
	free(live);
	if (rc != 0) {
		free(ps_dict.keys);
		hw_buf_free(&ps_dict.raw);
		hw_buf_free(&raw);
		return -1;
	}
	if (count == 0) {
		free(ps_dict.keys);
		hw_buf_free(&ps_dict.raw);
		hw_buf_free(&raw);
		if (instance_count) *instance_count = 0;
		return 0;
	}

	if (ps_dict_out && ps_dict.count > 0) {
		size_t dr_len = hw_buf_avail(&ps_dict.raw);
		size_t dzcap = zs->compress_bound(dr_len);
		uint8_t *dz = malloc(dzcap ? dzcap : 1);
		size_t dzlen = dz ? zs->compress(dz, dzcap, hw_buf_head(&ps_dict.raw), dr_len, 3) : 0;
		if (!dz || zs->is_error(dzlen)) {
			free(dz);
			free(ps_dict.keys);
			hw_buf_free(&ps_dict.raw);
			hw_buf_free(&raw);
			return -1;
		}
		static const uint8_t dhead[3] = {0xba, 0x16, 0x01};
		int drc = put_bytes(ps_dict_out, dhead, 3) | put_u32le(ps_dict_out, (uint32_t)dzlen) |
		          put_u32le(ps_dict_out, (uint32_t)dr_len) | put_bytes(ps_dict_out, dz, dzlen) | put_u8(ps_dict_out, 0);
		free(dz);
		if (drc != 0) {
			free(ps_dict.keys);
			hw_buf_free(&ps_dict.raw);
			hw_buf_free(&raw);
			return -1;
		}
	}
	free(ps_dict.keys);
	hw_buf_free(&ps_dict.raw);

	size_t raw_len = hw_buf_avail(&raw);
	size_t zcap = zs->compress_bound(raw_len);
	uint8_t *z = malloc(zcap ? zcap : 1);
	size_t zlen = z ? zs->compress(z, zcap, hw_buf_head(&raw), raw_len, 3) : 0;
	if (!z || zs->is_error(zlen)) {
		free(z);
		hw_buf_free(&raw);
		return -1;
	}

	static const uint8_t head[3] = {0xba, 0x16, 0x04};
	rc = put_bytes(out, head, 3) | put_u32le(out, (uint32_t)zlen) | put_u32le(out, (uint32_t)raw_len) |
	     put_bytes(out, z, zlen) | put_u32le(out, (uint32_t)count) | put_u8(out, 0) | put_u8(out, 0);
	free(z);
	hw_buf_free(&raw);
	if (instance_count) *instance_count = count;
	return rc ? -1 : 0;
}

int hw_rcc_replicator_join_batch(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *out,
                                 size_t *instance_count) {
	return rcc_replicator_join_batch_ex(r, svc, 0, NULL, 0, out, instance_count);
}

int hw_rcc_replicator_join_batch_with_scripts(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *ps_dict_out,
                                              int ps_limit, hw_buf *out, size_t *instance_count) {
	return rcc_replicator_join_batch_ex(r, svc, 0, ps_dict_out, ps_limit, out, instance_count);
}

// ---- Template replay loader (byte-identical to local-rcc/src/replay.c) ------------------------

int hw_rcc_replay_load(const char *path, hw_rcc_replay *out, char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	FILE *f = fopen(path, "rb");
	if (!f) {
		set_err(err, err_cap, "cannot open replay");
		return -1;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		set_err(err, err_cap, "seek failed");
		return -1;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > RCC_MAX_FILE_BYTES || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		set_err(err, err_cap, "invalid replay size");
		return -1;
	}
	out->blob = malloc(sz > 0 ? (size_t)sz : 1);
	if (!out->blob || (sz > 0 && fread(out->blob, 1, (size_t)sz, f) != (size_t)sz)) {
		fclose(f);
		hw_rcc_replay_free(out);
		set_err(err, err_cap, "read failed");
		return -1;
	}
	fclose(f);

	size_t cap = 0;
	for (size_t p = 0; p + RCC_REC_HDR <= (size_t)sz;) {
		const uint8_t *h = out->blob + p;
		size_t len = ((size_t)h[8] << 24) | ((size_t)h[9] << 16) | ((size_t)h[10] << 8) | h[11];
		if (p + RCC_REC_HDR + len > (size_t)sz || (h[0] != 1 && h[0] != 2)) {
			hw_rcc_replay_free(out);
			if (err && err_cap) snprintf(err, err_cap, "corrupt replay at %zu", p);
			return -1;
		}
		if (out->count == cap) {
			cap = cap ? cap * 2 : 1024;
			hw_rcc_replay_event *n = realloc(out->events, cap * sizeof(*n));
			if (!n) {
				hw_rcc_replay_free(out);
				set_err(err, err_cap, "oom");
				return -1;
			}
			out->events = n;
		}
		hw_rcc_replay_event *e = &out->events[out->count++];
		e->kind = h[0];
		memcpy(e->hdr, h + 1, HW_RCC_STREAM_HDR_LEN);
		e->data = h + RCC_REC_HDR;
		e->len = len;
		p += RCC_REC_HDR + len;
	}
	return 0;
}

void hw_rcc_replay_free(hw_rcc_replay *r) {
	if (!r) return;
	free(r->events);
	free(r->blob);
	memset(r, 0, sizeof(*r));
}

// ---- Security helpers: same-origin check & allowlisted place path resolution ------------------

int hw_rcc_same_origin(const char *origin, const char *host) {
	if (!origin || !*origin || !host || !*host) return 0;
	const char *o = strstr(origin, "://");
	if (!o) return 0;
	size_t slen = (size_t)(o - origin);
	if (!((slen == 4u && strncasecmp(origin, "http", 4) == 0) ||
	      (slen == 5u && strncasecmp(origin, "https", 5) == 0))) {
		return 0;
	}
	o += 3;
	size_t olen = strcspn(o, "/?#");
	if (olen == 0 || o[olen] != '\0') return 0;
	// Reject whitespace, control characters, or userinfo '@' in Origin host.
	for (size_t i = 0; i < olen; i++) {
		unsigned char ch = (unsigned char)o[i];
		if (ch <= 0x20 || ch == 0x7f || ch == '@') return 0;
	}
	size_t hlen = strlen(host);
	if (olen != hlen) return 0;
	return strncasecmp(o, host, olen) == 0;
}

static int valid_place_token(const char *name) {
	if (!name || !*name) return 0;
	if (name[0] == '.' || name[0] == '/' || name[0] == '\\') return 0;
	size_t len = strlen(name);
	if (len > 128) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.')) {
			return 0;
		}
		if (c == '.' && i + 1 < len && name[i + 1] == '.') return 0;
	}
	return 1;
}

int hw_rcc_resolve_place_path(const char *places_dir, const char *place_name, char *out, size_t out_cap, char *err,
                              size_t err_cap) {
	if (!places_dir || !*places_dir || !out || out_cap < 2) {
		set_err(err, err_cap, "places directory not configured");
		return -1;
	}
	if (!valid_place_token(place_name)) {
		set_err(err, err_cap, "invalid place name");
		return -1;
	}

	char base_real[PATH_MAX];
	if (!hw_sys_realpath(places_dir, base_real, sizeof(base_real))) {
		set_err(err, err_cap, "places directory unavailable");
		return -1;
	}
	size_t blen = strlen(base_real);
	while (blen > 1 && base_real[blen - 1] == '/') base_real[--blen] = '\0';

	size_t nlen = strlen(place_name);
	int has_ext = (nlen > 5 && strcasecmp(place_name + nlen - 5, ".rbxl") == 0) ||
	              (nlen > 5 && strcasecmp(place_name + nlen - 5, ".rbxm") == 0) ||
	              (nlen > 6 && strcasecmp(place_name + nlen - 6, ".rbxlx") == 0) ||
	              (nlen > 6 && strcasecmp(place_name + nlen - 6, ".rbxmx") == 0);

	char candidate[PATH_MAX + 256];
	char resolved[PATH_MAX];
	int found = 0;
	if (has_ext) {
		int n = snprintf(candidate, sizeof(candidate), "%s/%s", base_real, place_name);
		if (n <= 0 || (size_t)n >= sizeof(candidate)) {
			set_err(err, err_cap, "place path too long");
			return -1;
		}
		found = hw_sys_realpath(candidate, resolved, sizeof(resolved)) != NULL;
	} else {
		static const char *const k_exts[] = {".rbxl", ".rbxlx", ".rbxm", ".rbxmx"};
		for (size_t ei = 0; ei < HW_ARRAY_LEN(k_exts); ei++) {
			int n = snprintf(candidate, sizeof(candidate), "%s/%s%s", base_real, place_name, k_exts[ei]);
			if (n <= 0 || (size_t)n >= sizeof(candidate)) {
				set_err(err, err_cap, "place path too long");
				return -1;
			}
			if (hw_sys_realpath(candidate, resolved, sizeof(resolved))) {
				found = 1;
				break;
			}
		}
	}
	if (!found) {
		set_err(err, err_cap, "place not found");
		return -1;
	}
	// Strictly require resolved path to live inside base_real/ (blocks symlink escape).
	if (strncmp(resolved, base_real, blen) != 0 || resolved[blen] != '/') {
		set_err(err, err_cap, "place outside allowlisted directory");
		return -1;
	}
	struct stat st;
	if (stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) {
		set_err(err, err_cap, "place is not a regular file");
		return -1;
	}
	if ((uint64_t)st.st_size > RCC_MAX_FILE_BYTES) {
		set_err(err, err_cap, "place file too large");
		return -1;
	}
	if (strlen(resolved) + 1 > out_cap) {
		set_err(err, err_cap, "output buffer too small");
		return -1;
	}
	memcpy(out, resolved, strlen(resolved) + 1);
	return 0;
}

// ---- Room & Session State ---------------------------------------------------------------------

static const uint8_t K_BULK_HDR[HW_RCC_STREAM_HDR_LEN] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
static const uint8_t K_KEEPALIVE_HDR[HW_RCC_STREAM_HDR_LEN] = {0x06, 0x01, 0x06, 0x00, 0x00, 0x00, 0x01};

#define RCC_SLAB_CHUNK_SHIFT        6u
#define RCC_SLAB_CHUNK_SIZE         (1u << RCC_SLAB_CHUNK_SHIFT) // 64 sessions per slab chunk (1 bitset word)
#define RCC_SLAB_MAX_CHUNKS         64u                          // 64 * 64 = 4096 max players per lobby
#define RCC_REPLAY_WORDS            (HW_RCC_REPLAY_WINDOW_BITS / 64u)
#define RCC_TICKET_PAYLOAD          24u // jti(u64 LE) | exp(i64 LE) | account_id(i64 LE)
#define RCC_TICKET_RAW_LEN          (RCC_TICKET_PAYLOAD + HW_SHA256_LEN) // 56 bytes
#define RCC_TICKET_HEX_LEN          (RCC_TICKET_RAW_LEN * 2u)            // 112 lowercase hex chars
#define RCC_EXTRA_STREAMS           (HW_RCC_MAX_STREAMS - HW_RCC_INLINE_STREAMS)
#define RCC_PLACE_CACHE_DEFAULT_MAX 32u
#define RCC_PLACE_CACHE_HARD_MAX    256u
#define RCC_PREWARM_DEFAULT_ROOMS   4u
#define RCC_WARM_POOL_MAX           16u
#define RCC_PRESENCE_QUEUE_MAX      64u

_Static_assert(HW_RCC_MAX_PLAYERS <= RCC_SLAB_CHUNK_SIZE * RCC_SLAB_MAX_CHUNKS,
               "HW_RCC_MAX_PLAYERS exceeds 64-word summary bitset");
_Static_assert(HW_RCC_MAX_ROOMS <= 128u, "HW_RCC_MAX_ROOMS exceeds 2-word room_avail_bits bitset");
_Static_assert((RCC_REPLAY_WORDS & (RCC_REPLAY_WORDS - 1u)) == 0, "RCC_REPLAY_WORDS must be a power of two");

typedef struct rcc_room rcc_room;
typedef struct rcc_rooms_state rcc_rooms_state;

typedef struct rcc_stream_pool_slot {
	hw_rcc_stream_rx rx;
	int16_t next_free;
} rcc_stream_pool_slot;

typedef struct rcc_out_chan {
	uint32_t id;
	uint8_t hdr[HW_RCC_STREAM_HDR_LEN];
	uint8_t pad;
} rcc_out_chan;

// Measured continuity of what a player's peers are sent, kept per session and served by the debug
// routes. "raw" is the stream of snapshots as the server received them (what the pre-interpolation
// broadcast sent); "sent" is the interpolated stream the tick actually sends.
typedef struct rcc_motion_stats {
	uint32_t raw_n;
	uint32_t raw_jumps;
	uint32_t sent_n;
	uint32_t sent_jumps;
	uint32_t extrap_n;
	uint32_t sent_yaw_jumps; // sent yaw steps above RCC_MOTION_JUMP_DEG
	uint64_t last_sent_us;
	float raw_max_step;
	float raw_max_speed;
	float sent_max_step;
	float sent_max_speed;
	float max_vel_err;
	float last_sent[3];
	float last_sent_yaw;
	uint8_t has_last;
} rcc_motion_stats;

#define RCC_MOTION_JUMP_STUDS 0.4f // one sent step above this is a jump (2x a 6 stud/s walker's 30 Hz step)
#define RCC_MOTION_JUMP_DEG   3.0f // one sent yaw step above this is a jump

typedef struct rcc_session {
	rcc_rooms_state *st;
	rcc_room *room;
	hw_app_ws_conn *ws;
	unsigned id;
	uint32_t player_slot;
	int64_t account_id;
	uint64_t dgrams_in;
	uint64_t dgrams_out;
	hw_rcc_stream_rx rx_inline[HW_RCC_INLINE_STREAMS];
	rcc_stream_pool_slot *rx_pool;
	rcc_out_chan *out_extra;
	rcc_out_chan out_inline[HW_RCC_INLINE_STREAMS];
	uint32_t next_out_stream;
	int16_t rx_free_head;
	uint8_t ready;
	uint8_t out_count;
	uint8_t out_extra_cap;
	uint8_t rx_pool_cap;
	uint8_t rx_pool_used;
	uint8_t rx_extra_idx[RCC_EXTRA_STREAMS];
	uint16_t dgram_seq[256];
	float last_pos[3];
	float last_yaw;
	float walk_phase;
	uint64_t last_bcast_us;
	uint32_t void_respawns;
	uint32_t equipped_tool_id;
	uint8_t equipped_tool_kind;
	uint64_t last_tool_switch_us;
	uint8_t tool_count;
	uint32_t tool_ids[16];
	uint8_t tool_kinds[16];
	uint64_t join_us;
	uint64_t last_keepalive_us;
	uint64_t last_rx_us;
	uint64_t forcefield_until_us;
	uint64_t last_move_us;
	uint64_t last_sword_us;
	uint64_t sword_swing_until_us;
	uint32_t sword_swing_tool_id;
	uint32_t active_hrp_id;
	uint64_t tool_cd_until_us[12];
	float health;
	uint8_t has_forcefield;
	uint8_t logged_unknown_dgrams;
	uint8_t settle_spawn_sent;
	uint8_t has_pos;
	uint8_t pos_dirty;
	uint8_t peers_synced;
	uint8_t guest_gender;
	uint8_t sent_shoulder_valid;
	uint64_t native_phys_us; // last native 0xa1 datagram: peers' clients interpolate that stream themselves
	float sent_shoulder[2];
	hw_rcc_motion_ring motion;
	hw_rcc_arms arms;
	rcc_motion_stats mstat;
	char resume_token[33];
} rcc_session;

_Static_assert(sizeof(rcc_session) <= 2048, "rcc_session must stay <= 2 KiB");

typedef struct rcc_player_slab {
	rcc_session **chunks;
	uint64_t *avail_bits;
	uint64_t summary_bits;
	uint32_t max_chunks;
	uint32_t alloc_chunks;
} rcc_player_slab;

typedef enum rcc_script_kind {
	RCC_SCRIPT_SERVER = 0,
	RCC_SCRIPT_LOCAL = 1,
	RCC_SCRIPT_MODULE = 2
} rcc_script_kind;

// Immutable script descriptor extracted once during cold place parse (points into owning hw_rcc_place).
typedef struct rcc_cached_script {
	char name[128];
	const uint8_t *source;
	size_t source_len;
	int32_t instance_ref;
	int32_t parent_ref;
	uint8_t kind;
	uint8_t disabled;
} rcc_cached_script;

#define RCC_MAX_REMOTES        64u
#define RCC_MAX_PENDING_INVOKE 32u
#define RCC_MAX_TAGS           128u
#define RCC_MAX_ATTRS          128u
#define RCC_CONSOLE_RING_SIZE  128u
#define RCC_PHYS_MAX_BW_BPS    65536u
#define RCC_PHYS_SLEEP_US      500000ULL
#define RCC_PHYS_SLEEP_EPS_SQ  (0.01f * 0.01f)
#define RCC_INVOKE_TIMEOUT_US  5000000ULL

typedef struct rcc_console_line {
	uint64_t seq;
	int64_t ts_ms;
	uint8_t level; // 0=info, 1=warn, 2=error, 3=output
	char msg[256];
} rcc_console_line;

typedef struct rcc_tag_entry {
	uint32_t net_id;
	char tag[48];
	uint8_t used;
} rcc_tag_entry;

typedef struct rcc_attr_entry {
	uint32_t net_id;
	char key[32];
	char val[64];
	uint8_t used;
} rcc_attr_entry;

typedef struct rcc_remote_entry {
	uint32_t net_id;
	uint8_t kind;        // 1 = RemoteEvent, 2 = UnreliableRemoteEvent, 3 = RemoteFunction
	uint8_t server_only; // 1 = descendant of ServerScriptService/ServerStorage/HttpService/NonReplicatedCSG
} rcc_remote_entry;

typedef struct rcc_pending_invoke {
	uint32_t req_id;
	uint32_t remote_id;
	uint32_t caller_slot;
	uint64_t expire_us;
	uint8_t used;
} rcc_pending_invoke;

typedef struct rcc_place_template {
	char path[PATH_MAX];
	dev_t dev;
	ino_t ino;
	off_t size;
	time_t mtime;
	size_t refcount;
	int in_cache;
	hw_rcc_place place;
	rcc_cached_script *scripts;
	size_t script_count;
	size_t script_source_bytes;
	rcc_remote_entry remotes[RCC_MAX_REMOTES];
	size_t remote_count;
	hw_rcc_replicator *replicator; // shared immutable topological order
	hw_buf join_ps_dict_buf;       // optional pre-baked 0xba 0x16 0x01 ProtectedString bytecode dictionary
	hw_buf join_batch_buf;         // pre-baked compressed 0xba 0x16 0x04 join batch for template_svc
	hw_buf service_props_buf;      // pre-baked 0xba 0xdd service props for template_svc
	size_t join_instances;
	size_t join_service_props;
	int join_baked;
	float spawn_pos[3];
	float spawn_surface_y;
	float fallen_parts_destroy_height;
	uint8_t has_spawn_location;
	uint8_t has_fallen_height;
	struct rcc_place_template *lru_prev;
	struct rcc_place_template *lru_next;
	struct rcc_place_template *free_next;
} rcc_place_template;

// Pre-warmed / recycled per-room slab + AOI backing buffers to eliminate per-create heap churn.
typedef struct rcc_warm_res {
	rcc_player_slab slab;
	hw_rcc_aoi aoi;
	size_t capacity_players;
} rcc_warm_res;

typedef struct rcc_room_deferred {
	rcc_warm_res res;
	int has_res;
	rcc_place_template *free_tpls;
	uint64_t destroy_lobby_id;
} rcc_room_deferred;

typedef struct rcc_presence_snap {
	int64_t place_id;
	int active_players;
	int active_rooms;
} rcc_presence_snap;

#define RCC_RESUME_SLOTS_MAX 32u
#define RCC_RESUME_TTL_SEC   90
#define RCC_CHECKPOINT_TTL_S 300

typedef struct rcc_resume_slot {
	int used;
	int64_t account_id;
	uint32_t player_slot;
	char username[64];
	char display_name[64];
	float pos[3];
	float yaw;
	float health;
	uint8_t equipped_tool_kind;
	char resume_token[33];
	int64_t exp_sec;
} rcc_resume_slot;

#define RCC_TOOL_NONE      0u
#define RCC_TOOL_SWORD     1u
#define RCC_TOOL_ROCKET    2u
#define RCC_TOOL_SLINGSHOT 3u
#define RCC_TOOL_PAINTBALL 4u
#define RCC_TOOL_TROWEL    5u
#define RCC_TOOL_TIMEBOMB  6u
#define RCC_TOOL_SUPERBALL 7u
#define RCC_TOOL_SOUND     8u
#define RCC_TOOL_EXPLOSION 9u
#define RCC_TOOL_SNOWBALL  10u
#define RCC_TOOL_SUPERJUMP 11u
#define RCC_TOOL_TELEPORT  12u
#define RCC_TOOL_TORCH     13u
#define RCC_TOOL_SLED      14u
#define RCC_TOOL_PART      15u

#define HW_RCC_TOOL_DGRAM_KIND       0x5bu
#define HW_RCC_TOOL_EQUIP_DGRAM_KIND 0x5cu
#define RCC_KEEPALIVE_INTERVAL_US    10000000ULL  // 10s (< 15s) to prevent ~35s idle Error 277
#define RCC_INACTIVITY_REAP_US       300000000ULL // 300s (5m) grace to avoid backgrounded-tab AFK disconnects
#define RCC_EMPTY_ROOM_GRACE_US      30000000ULL  // 30s grace before reaping an emptied room
#define RCC_NEVER_JOINED_REAP_US     120000000ULL // 120s grace before reaping a never-joined room
#define RCC_DYN_PARTS_MAX            512u
#define RCC_TERRAIN_PARTS_MAX        512u

typedef struct rcc_dyn_part {
	int used;
	uint32_t id;
	uint8_t kind; // RCC_TOOL_* projectile/wall/bomb/part
	uint32_t owner_session_id;
	char name[64];
	char class_name[32];
	float pos[3];
	float size[3];
	float vel[3];
	float yaw;
	float transparency;
	char material[32];
	uint8_t rgb[3];
	uint8_t shape;       // 0=Ball, 1=Block, 2=Cylinder, 3=WedgePart
	uint8_t anchored;    // 0/1
	uint8_t can_collide; // 0/1
	uint64_t exp_us;
	uint64_t next_flash_us;
	uint8_t flash_state;
} rcc_dyn_part;

struct rcc_room {
	int used;
	char id[33];
	char place_name[128];
	char title[128];
	int is_private;
	char access_code[65];
	int64_t owner_account_id;
	int64_t created_sec;
	uint64_t empty_since_us;
	uint8_t ever_joined;
	size_t max_players;
	size_t slab_capacity;
	size_t active_players;
	size_t ready_players;
	rcc_player_slab slab;
	uint64_t next_jti;
	uint64_t replay_min_jti;
	uint64_t replay_max_word;
	uint64_t replay_bits[RCC_REPLAY_WORDS];
	hw_rcc_aoi aoi;
	uint32_t aoi_radius; // 0 defaults to 1 (3x3 Moore neighborhood hysteresis)
	uint32_t tick;
	uint64_t tick_count;
	uint8_t paused;
	uint32_t next_invoke_id;
	uint64_t remote_events_routed;
	uint64_t remote_funcs_routed;
	uint64_t remote_blocked_count;
	uint64_t stream_updates_sent;
	uint64_t stream_cell_transitions;
	uint64_t request_char_count;
	uint64_t tags_routed;
	uint64_t attrs_routed;
	uint64_t events_unknown_count;
	uint64_t deletes_accepted;
	uint64_t deletes_rejected;
	uint64_t phys_batches_sent;
	uint64_t phys_batched_entries;
	uint64_t stats_packets_sent;
	uint64_t last_stats_emit_us;
	uint64_t initial_server_time_us;
	uint32_t markers_sent;
	rcc_pending_invoke pending_invokes[RCC_MAX_PENDING_INVOKE];
	rcc_tag_entry *tags;            // lazily allocated RCC_MAX_TAGS slots
	rcc_attr_entry *attrs;          // lazily allocated RCC_MAX_ATTRS slots
	rcc_console_line *console_ring; // lazily allocated RCC_CONSOLE_RING_SIZE slots
	uint64_t console_next_seq;
	uint32_t phys_bw_budget_bps;
	uint64_t phys_suppressed_total;
	struct {
		uint64_t bw_last_us;
		uint64_t still_since_us;
		uint64_t ping_sent_us;
		uint64_t last_char_req_us;
		int32_t bw_leftover;
		uint32_t suppressed;
		uint32_t rtt_us;
		uint32_t last_aoi_cell;
		float last_sent_pos[3];
		uint8_t sleeping;
		uint8_t has_aoi_cell;
	} *phys_state; // lazily allocated per room for PhysicsSenderS2 rate/bandwidth/sleep/RTT state
	rcc_place_template *place_tpl;
	hw_rcc_replicator *replicator; // borrowed from place_tpl->replicator
	size_t join_instances;
	size_t join_service_props;
	uint64_t lobby_id;
	rcc_resume_slot resume_slots[RCC_RESUME_SLOTS_MAX];
	uint32_t next_dyn_id;
	rcc_dyn_part dyn_parts[RCC_DYN_PARTS_MAX];
	rcc_dyn_part *terrain_parts; // lazily allocated RCC_TERRAIN_PARTS_MAX slots
	uint8_t has_custom_spawn;
	float custom_spawn_pos[3];
	float custom_spawn_yaw;
};

struct rcc_rooms_state {
	pthread_mutex_t mu;
	char places_dir[PATH_MAX];
	char data_dir[PATH_MAX];
	char schema_path[PATH_MAX + 32];
	char template_path[PATH_MAX + 32];
	char default_place[128];
	size_t max_rooms;
	size_t default_max_players;
	size_t place_cache_max;
	size_t prewarm_rooms;
	uint8_t ticket_key[HW_SHA256_LEN];
	hw_app_pg_pool *pg;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	hw_rcc_schema schema;
	hw_rcc_replay replay;
	int schema_loaded;
	int replay_loaded;
	hw_rcc_service_ids template_svc;
	size_t template_last_batch;
	int template_has_inject;
	uint32_t template_hrp_id;
	uint16_t template_cframe_prop_id;
	uint16_t template_vel_prop_id;
	uint8_t template_has_hrp;
	uint8_t template_has_cframe_prop;
	uint8_t template_has_vel_prop;
	uint32_t template_right_shoulder_id;
	uint16_t template_motor_c0_prop_id;
	uint8_t template_has_right_shoulder;
	uint16_t template_parent_prop_id;
	uint8_t template_has_parent_prop;
	uint32_t template_humanoid_id;
	uint16_t template_health_prop_id;
	uint8_t template_has_humanoid;
	uint8_t template_has_health_prop;
	uint32_t template_backpack_id;
	uint8_t template_has_backpack;
	uint32_t template_shirt_id;
	uint32_t template_pants_id;
	uint32_t template_bodycolors_id;
	uint32_t template_charmesh_ids[8];
	uint8_t template_charmesh_count;
	uint8_t template_has_player;
	int64_t template_player_uid;
	uint8_t template_player_uid_varint[16];
	size_t template_player_uid_varint_len;
	char template_player_uid_str[32];
	size_t template_player_uid_str_len;
	char template_player_name[64];
	size_t template_player_name_len;
	char template_player_charapp[128];
	size_t template_player_charapp_len;
	struct {
		int64_t account_id;
		char username[64];
		char display_name[64];
		char host[128];
		int64_t shirt_tex_id;
		int64_t pants_tex_id;
		int64_t hair_asset_id;
		uint16_t body_colors[6];
		uint8_t has_appearance;
	} player_cache[64];
	size_t player_cache_next;
	unsigned next_session_id;
	// Refcounted parsed-place LRU cache (head = MRU, tail = LRU).
	rcc_place_template *place_lru_head;
	rcc_place_template *place_lru_tail;
	size_t place_cache_count;
	// O(1) room slot availability bitset + pre-warmed/recycled room resource pool.
	uint64_t room_avail_bits[2];
	rcc_warm_res warm_pool[RCC_WARM_POOL_MAX];
	size_t warm_pool_count;
	rcc_room rooms[HW_RCC_MAX_ROOMS];
	// Lazily allocated in-process WebRTC Voice Chat signaling rooms (zero bloat on rcc_room).
	void *voice_rooms[HW_RCC_MAX_ROOMS];
	// Non-blocking coalesced async Postgres presence sync worker (started only when pg != NULL).
	pthread_mutex_t presence_mu;
	pthread_cond_t presence_cv;
	pthread_t presence_thread;
	int presence_running;
	int presence_stop;
	rcc_presence_snap presence_q[RCC_PRESENCE_QUEUE_MAX];
	size_t presence_head;
	size_t presence_count;
	// Dedicated background Luau / lobby orchestrator tick thread (never blocks on_ws/on_http).
	pthread_mutex_t engine_mu;
	pthread_mutex_t engine_q_mu;
	pthread_cond_t engine_cv;
	pthread_t engine_thread;
	int engine_running;
	int engine_stop;
	int engine_ready;
	uint64_t engine_next_lobby_id;
	hw_luau_config engine_luau_cfg;
	hw_lobby_template_cache lobby_templates;
	hw_lobby_orch orch;
	struct {
		uint8_t kind; // 1=join..6=rf,7=click,8=prompt,9=chat,10=remote_ws,11=remote_invoke
		uint64_t lobby_id;
		uint64_t user_id;
		int32_t inst_ref;
		uint32_t req_id;
		uint32_t caller_slot;
		float pos[3];
		float yaw;
		char req_key[64];
		char name[256];
		char payload[512];
	} engine_evts[128];
	size_t engine_evt_head;
	size_t engine_evt_count;
	struct {
		uint64_t lobby_id;
		uint32_t max_players;
		char place_path[PATH_MAX];
		char place_name[128];
	} engine_attach_q[32];
	size_t engine_attach_head;
	size_t engine_attach_count;
};

size_t hw_rcc_session_sizeof(void) {
	return sizeof(rcc_session);
}

size_t hw_rcc_room_sizeof(void) {
	return sizeof(rcc_room);
}

// ---- Refcounted parsed-place LRU cache (place + extracted scripts + pre-baked join batch) -----

static int is_script_class_name(const char *cname, uint8_t *kind_out) {
	if (!cname) return 0;
	if (strcmp(cname, "Script") == 0) {
		*kind_out = RCC_SCRIPT_SERVER;
		return 1;
	}
	if (strcmp(cname, "LocalScript") == 0) {
		*kind_out = RCC_SCRIPT_LOCAL;
		return 1;
	}
	if (strcmp(cname, "ModuleScript") == 0) {
		*kind_out = RCC_SCRIPT_MODULE;
		return 1;
	}
	return 0;
}

static int place_extract_scripts(const hw_rcc_place *place, rcc_cached_script **scripts_out, size_t *count_out,
                                 size_t *bytes_out) {
	*scripts_out = NULL;
	*count_out = 0;
	*bytes_out = 0;
	if (!place || place->instance_count == 0) return 0;

	size_t n = 0;
	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *inst = &place->instances[i];
		if (inst->ref < 0) continue;
		const hw_rcc_class *cls = hw_rcc_place_class(place, inst->class_id);
		uint8_t kind = 0;
		if (!cls || !is_script_class_name(cls->name, &kind)) continue;
		if (!hw_rcc_instance_prop(inst, "Source")) continue;
		n++;
	}
	if (n == 0) return 0;

	rcc_cached_script *arr = calloc(n, sizeof(*arr));
	if (!arr) return -1;

	size_t idx = 0;
	size_t total_bytes = 0;
	for (size_t i = 0; i < place->instance_count && idx < n; i++) {
		const hw_rcc_instance *inst = &place->instances[i];
		if (inst->ref < 0) continue;
		const hw_rcc_class *cls = hw_rcc_place_class(place, inst->class_id);
		uint8_t kind = 0;
		if (!cls || !is_script_class_name(cls->name, &kind)) continue;

		const hw_rcc_prop *src = hw_rcc_instance_prop(inst, "Source");
		if (!src) continue;
		const uint8_t *sdata = NULL;
		size_t slen = 0;
		if (src->type == HW_RCC_PT_STRING) {
			sdata = src->raw;
			slen = src->raw_len;
		} else if (src->type == HW_RCC_PT_SHAREDSTRING && src->raw && src->raw_len >= 4) {
			uint32_t sidx = 0;
			memcpy(&sidx, src->raw, 4);
			if (sidx < place->shared_string_count && place->shared_strings && place->shared_string_lens) {
				sdata = (const uint8_t *)place->shared_strings[sidx];
				slen = place->shared_string_lens[sidx];
			}
		} else {
			continue;
		}

		rcc_cached_script *cs = &arr[idx++];
		hw_rcc_instance_name(inst, cs->name, sizeof(cs->name));
		if (!cs->name[0]) snprintf(cs->name, sizeof(cs->name), "%s", cls->name);
		cs->source = sdata;
		cs->source_len = slen;
		cs->instance_ref = inst->ref;
		cs->parent_ref = inst->parent;
		cs->kind = kind;
		const hw_rcc_prop *dis = hw_rcc_instance_prop(inst, "Disabled");
		if (dis && dis->type == HW_RCC_PT_BOOL && dis->raw && dis->raw_len >= 1) {
			cs->disabled = dis->raw[0] != 0 ? 1u : 0u;
		}
		total_bytes += slen;
	}
	*scripts_out = arr;
	*count_out = idx;
	*bytes_out = total_bytes;
	return 0;
}

static void place_template_free(rcc_place_template *tpl) {
	if (!tpl) return;
	hw_buf_free(&tpl->join_ps_dict_buf);
	hw_buf_free(&tpl->join_batch_buf);
	hw_buf_free(&tpl->service_props_buf);
	hw_rcc_replicator_free(tpl->replicator);
	free(tpl->scripts);
	hw_rcc_place_free(&tpl->place);
	free(tpl);
}

static void place_free_list(rcc_place_template *head) {
	while (head) {
		rcc_place_template *next = head->free_next;
		place_template_free(head);
		head = next;
	}
}

static void place_lru_unlink_locked(rcc_rooms_state *st, rcc_place_template *tpl) {
	if (!tpl->in_cache) return;
	if (tpl->lru_prev) {
		tpl->lru_prev->lru_next = tpl->lru_next;
	} else {
		st->place_lru_head = tpl->lru_next;
	}
	if (tpl->lru_next) {
		tpl->lru_next->lru_prev = tpl->lru_prev;
	} else {
		st->place_lru_tail = tpl->lru_prev;
	}
	tpl->lru_prev = NULL;
	tpl->lru_next = NULL;
	tpl->in_cache = 0;
	if (st->place_cache_count > 0) st->place_cache_count--;
}

static void place_lru_push_head_locked(rcc_rooms_state *st, rcc_place_template *tpl) {
	tpl->lru_prev = NULL;
	tpl->lru_next = st->place_lru_head;
	if (st->place_lru_head) {
		st->place_lru_head->lru_prev = tpl;
	} else {
		st->place_lru_tail = tpl;
	}
	st->place_lru_head = tpl;
	tpl->in_cache = 1;
	st->place_cache_count++;
}

static void place_lru_move_head_locked(rcc_rooms_state *st, rcc_place_template *tpl) {
	if (st->place_lru_head == tpl) return;
	place_lru_unlink_locked(st, tpl);
	place_lru_push_head_locked(st, tpl);
}

static void place_lru_evict_locked(rcc_rooms_state *st, rcc_place_template **free_list) {
	while (st->place_cache_count > st->place_cache_max) {
		rcc_place_template *cand = st->place_lru_tail;
		while (cand && cand->refcount > 0) cand = cand->lru_prev;
		if (!cand) break; // all cached templates are pinned by active rooms
		place_lru_unlink_locked(st, cand);
		cand->free_next = *free_list;
		*free_list = cand;
	}
}

static void place_cache_invalidate_path_locked(rcc_rooms_state *st, const char *path, rcc_place_template **free_list) {
	rcc_place_template *cur = st->place_lru_head;
	while (cur) {
		rcc_place_template *next = cur->lru_next;
		if (strcmp(cur->path, path) == 0) {
			place_lru_unlink_locked(st, cur);
			if (cur->refcount == 0) {
				cur->free_next = *free_list;
				*free_list = cur;
			}
		}
		cur = next;
	}
}

static int place_template_matches(const rcc_place_template *cur, const char *resolved_path, const struct stat *sb) {
	return cur->size == sb->st_size && cur->mtime == sb->st_mtime && cur->dev == sb->st_dev && cur->ino == sb->st_ino &&
	       strcmp(cur->path, resolved_path) == 0;
}

static int is_spawn_fallback_part_class(const char *cname) {
	if (!cname) return 0;
	return strcmp(cname, "Part") == 0 || strcmp(cname, "WedgePart") == 0 || strcmp(cname, "TrussPart") == 0;
}

static int inst_read_cframe_pos(const hw_rcc_instance *in, float pos_out[3]) {
	const hw_rcc_prop *cf = hw_rcc_instance_prop(in, "CFrame");
	if (!cf || cf->type != HW_RCC_PT_CFRAME || !cf->raw || cf->raw_len < 48) return 0;
	float x = rd_prop_f32(cf, 0);
	float y = rd_prop_f32(cf, 1);
	float z = rd_prop_f32(cf, 2);
	if (!rcc_is_finite_f32(x) || !rcc_is_finite_f32(y) || !rcc_is_finite_f32(z)) return 0;
	pos_out[0] = x;
	pos_out[1] = y;
	pos_out[2] = z;
	return 1;
}

static float inst_read_size_y(const hw_rcc_instance *in) {
	const hw_rcc_prop *sz = hw_rcc_instance_prop(in, "Size");
	if (!sz) sz = hw_rcc_instance_prop(in, "size");
	if (!sz || sz->type != HW_RCC_PT_VECTOR3 || !sz->raw || sz->raw_len < 12) return 0.0f;
	float sy = rd_prop_f32(sz, 1);
	return (rcc_is_finite_f32(sy) && sy > 0.0f) ? sy : 0.0f;
}

static int inst_read_bool_default(const hw_rcc_instance *in, const char *name, int def) {
	const hw_rcc_prop *p = hw_rcc_instance_prop(in, name);
	if (!p || p->type != HW_RCC_PT_BOOL || !p->raw || p->raw_len < 1) return def;
	return p->raw[0] != 0;
}

static int inst_is_under_workspace(const hw_rcc_place *place, const hw_rcc_instance *in) {
	if (!place || !in) return 0;
	int32_t cur = in->parent;
	for (int depth = 0; depth < 64 && cur >= 0 && (size_t)cur < place->instance_count; depth++) {
		const hw_rcc_instance *p = &place->instances[cur];
		if (p->parent == -1) {
			const hw_rcc_class *pc = hw_rcc_place_class(place, p->class_id);
			return (pc && pc->name && strcmp(pc->name, "Workspace") == 0) ? 1 : 0;
		}
		cur = p->parent;
	}
	return 0;
}

// Compute per-place spawn position and FallenPartsDestroyHeight from the parsed DataModel:
//   1. First enabled SpawnLocation CFrame + (0, size.y/2 + 4, 0).
//   2. Fallback: highest anchored Part/WedgePart/TrussPart surface near (0, 0), or near the
//      median X/Z if the map has no anchored parts within 128 studs of the origin.
//   3. Workspace.FallenPartsDestroyHeight (default -500.0f), clamped down to min_part_y - 120.0f.
static void place_compute_spawn_info(const hw_rcc_place *place, float spawn_pos_out[3], float *fallen_height_out,
                                     uint8_t *has_spawn_loc_out, uint8_t *has_fallen_out) {
	static const float K_DEFAULT_SPAWN[3] = {0.0f, 5.0f, 0.0f};
	static const float K_DEFAULT_FALLEN_Y = -500.0f;
	static const float K_NEAR_RADIUS_SQ = 128.0f * 128.0f;
	static const float K_SPAWN_CLEARANCE_Y = 5.5f;
	static const float K_FALLEN_MARGIN_Y = 120.0f;

	memcpy(spawn_pos_out, K_DEFAULT_SPAWN, sizeof(K_DEFAULT_SPAWN));
	*fallen_height_out = K_DEFAULT_FALLEN_Y;
	*has_spawn_loc_out = 0;
	*has_fallen_out = 0;
	if (!place || place->instance_count == 0) return;

	int has_any_part = 0;
	int spawn_can_collide = 1;
	int spawn_is_neutral = 0;
	float min_part_y = 0.0f;
	int have_near_origin = 0;
	float near_best_pos[3] = {0.0f, 0.0f, 0.0f};
	float near_best_surf_y = -1e30f;
	float near_best_dist_sq = 1e30f;
	float near_best_area = -1.0f;
	size_t anchored_count = 0;

	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *in = &place->instances[i];
		if (in->ref < 0) continue;
		const hw_rcc_class *c = hw_rcc_place_class(place, in->class_id);
		if (!c || !c->name) continue;

		if (in->parent == -1 && strcmp(c->name, "Workspace") == 0) {
			const hw_rcc_prop *fp = hw_rcc_instance_prop(in, "FallenPartsDestroyHeight");
			if (fp && fp->type == HW_RCC_PT_FLOAT && fp->raw && fp->raw_len >= 4) {
				float v = rd_prop_f32(fp, 0);
				if (rcc_is_finite_f32(v)) {
					*fallen_height_out = v;
					*has_fallen_out = 1;
				}
			}
			continue;
		}

		int is_spawn = (strcmp(c->name, "SpawnLocation") == 0);
		int is_part = is_spawn_fallback_part_class(c->name);
		if (!is_spawn && !is_part) continue;
		if (!inst_is_under_workspace(place, in)) continue;

		float pos[3];
		if (!inst_read_cframe_pos(in, pos)) continue;
		float sy = inst_read_size_y(in);
		float bot_y = pos[1] - sy * 0.5f;
		float surf_y = pos[1] + sy * 0.5f;
		if (!has_any_part || bot_y < min_part_y) {
			min_part_y = bot_y;
			has_any_part = 1;
		}

		if (is_spawn && inst_read_bool_default(in, "Enabled", 1)) {
			int is_neutral = inst_read_bool_default(in, "Neutral", 1);
			if (!*has_spawn_loc_out || (is_neutral && !spawn_is_neutral)) {
				spawn_pos_out[0] = pos[0];
				spawn_pos_out[1] = surf_y + K_SPAWN_CLEARANCE_Y;
				spawn_pos_out[2] = pos[2];
				spawn_can_collide = inst_read_bool_default(in, "CanCollide", 1);
				spawn_is_neutral = is_neutral;
				*has_spawn_loc_out = 1;
			}
		}

		if (is_part && inst_read_bool_default(in, "Anchored", 0)) {
			anchored_count++;
			float dist_sq = pos[0] * pos[0] + pos[2] * pos[2];
			if (dist_sq <= K_NEAR_RADIUS_SQ) {
				float sx = 1.0f;
				float sz = 1.0f;
				for (size_t jp = 0; jp < in->prop_count; jp++) {
					const hw_rcc_prop *szp = &in->props[jp];
					if ((strcmp(szp->name, "Size") == 0 || strcmp(szp->name, "size") == 0) &&
					    szp->type == HW_RCC_PT_VECTOR3 && szp->raw_len >= 12) {
						sx = rcc_fabsf(rd_prop_f32(szp, 0));
						sz = rcc_fabsf(rd_prop_f32(szp, 2));
						break;
					}
				}
				float area = sx * sz;
				// Prefer wide flat ground/baseplate surfaces near origin over tall narrow props/roofs.
				int better = !have_near_origin || (area > near_best_area * 1.25f) ||
				             (area >= near_best_area * 0.8f && surf_y < near_best_surf_y) ||
				             (area == near_best_area && surf_y == near_best_surf_y && dist_sq < near_best_dist_sq);
				if (better) {
					have_near_origin = 1;
					near_best_area = area;
					near_best_surf_y = surf_y;
					near_best_dist_sq = dist_sq;
					near_best_pos[0] = pos[0];
					near_best_pos[1] = surf_y + K_SPAWN_CLEARANCE_Y;
					near_best_pos[2] = pos[2];
				}
			}
		}
	}

	if (!*has_spawn_loc_out && anchored_count > 0) {
		if (have_near_origin) {
			memcpy(spawn_pos_out, near_best_pos, sizeof(near_best_pos));
		} else {
			float *xs = malloc(anchored_count * sizeof(float));
			float *zs = malloc(anchored_count * sizeof(float));
			if (xs && zs) {
				size_t k = 0;
				for (size_t i = 0; i < place->instance_count && k < anchored_count; i++) {
					const hw_rcc_instance *in = &place->instances[i];
					if (in->ref < 0) continue;
					const hw_rcc_class *c = hw_rcc_place_class(place, in->class_id);
					if (!c || !is_spawn_fallback_part_class(c->name)) continue;
					if (!inst_is_under_workspace(place, in)) continue;
					if (!inst_read_bool_default(in, "Anchored", 0)) continue;
					float pos[3];
					if (!inst_read_cframe_pos(in, pos)) continue;
					xs[k] = pos[0];
					zs[k] = pos[2];
					k++;
				}
				if (k > 0) {
					qsort(xs, k, sizeof(float), rcc_cmp_f32);
					qsort(zs, k, sizeof(float), rcc_cmp_f32);
					float med_x = xs[k / 2u];
					float med_z = zs[k / 2u];
					int have_near_med = 0;
					int have_any = 0;
					float med_best_pos[3] = {0.0f, 0.0f, 0.0f};
					float med_best_surf = -1e30f;
					float med_best_d2 = 1e30f;
					float any_best_pos[3] = {0.0f, 0.0f, 0.0f};
					float any_best_surf = -1e30f;
					float any_best_d2 = 1e30f;
					for (size_t i = 0; i < place->instance_count; i++) {
						const hw_rcc_instance *in = &place->instances[i];
						if (in->ref < 0) continue;
						const hw_rcc_class *c = hw_rcc_place_class(place, in->class_id);
						if (!c || !is_spawn_fallback_part_class(c->name)) continue;
						if (!inst_is_under_workspace(place, in)) continue;
						if (!inst_read_bool_default(in, "Anchored", 0)) continue;
						float pos[3];
						if (!inst_read_cframe_pos(in, pos)) continue;
						float sy = inst_read_size_y(in);
						float surf_y = pos[1] + sy * 0.5f;
						float dx = pos[0] - med_x;
						float dz = pos[2] - med_z;
						float d2 = dx * dx + dz * dz;
						if (d2 <= K_NEAR_RADIUS_SQ && (!have_near_med || surf_y > med_best_surf ||
						                               (surf_y == med_best_surf && d2 < med_best_d2))) {
							have_near_med = 1;
							med_best_surf = surf_y;
							med_best_d2 = d2;
							med_best_pos[0] = pos[0];
							med_best_pos[1] = surf_y + K_SPAWN_CLEARANCE_Y;
							med_best_pos[2] = pos[2];
						}
						if (!have_any || surf_y > any_best_surf || (surf_y == any_best_surf && d2 < any_best_d2)) {
							have_any = 1;
							any_best_surf = surf_y;
							any_best_d2 = d2;
							any_best_pos[0] = pos[0];
							any_best_pos[1] = surf_y + K_SPAWN_CLEARANCE_Y;
							any_best_pos[2] = pos[2];
						}
					}
					if (have_near_med) {
						memcpy(spawn_pos_out, med_best_pos, sizeof(med_best_pos));
					} else if (have_any) {
						memcpy(spawn_pos_out, any_best_pos, sizeof(any_best_pos));
					}
				}
			}
			free(xs);
			free(zs);
		}
	}

	if (*has_spawn_loc_out && !spawn_can_collide) {
		// If the SpawnLocation is non-collidable (e.g. NDS outer-rim pads), snap spawn dead-center over a nearby
		// wide anchored collidable floor slab at the same elevation.
		float best_slab_area = 0.0f;
		float best_slab_pos[3] = {0.0f, 0.0f, 0.0f};
		float spawn_x = spawn_pos_out[0];
		float spawn_y = spawn_pos_out[1] - K_SPAWN_CLEARANCE_Y;
		float spawn_z = spawn_pos_out[2];
		for (size_t i = 0; i < place->instance_count; i++) {
			const hw_rcc_instance *in = &place->instances[i];
			if (in->ref < 0) continue;
			const hw_rcc_class *c = hw_rcc_place_class(place, in->class_id);
			if (!c || !is_spawn_fallback_part_class(c->name)) continue;
			if (!inst_is_under_workspace(place, in)) continue;
			if (!inst_read_bool_default(in, "Anchored", 0)) continue;
			if (!inst_read_bool_default(in, "CanCollide", 1)) continue;
			float pos[3];
			if (!inst_read_cframe_pos(in, pos)) continue;
			float dx = pos[0] - spawn_x;
			float dz = pos[2] - spawn_z;
			if (dx * dx + dz * dz > 48.0f * 48.0f) continue;
			float sy = inst_read_size_y(in);
			float surf_y = pos[1] + sy * 0.5f;
			if (surf_y < spawn_y - 4.0f || surf_y > spawn_y + 6.0f) continue;
			float sx = 1.0f;
			float sz = 1.0f;
			for (size_t jp = 0; jp < in->prop_count; jp++) {
				const hw_rcc_prop *szp = &in->props[jp];
				if ((strcmp(szp->name, "Size") == 0 || strcmp(szp->name, "size") == 0) &&
				    szp->type == HW_RCC_PT_VECTOR3 && szp->raw_len >= 12) {
					sx = rcc_fabsf(rd_prop_f32(szp, 0));
					sz = rcc_fabsf(rd_prop_f32(szp, 2));
					break;
				}
			}
			float area = sx * sz;
			if (area >= 200.0f && area > best_slab_area) {
				best_slab_area = area;
				best_slab_pos[0] = pos[0];
				best_slab_pos[1] = surf_y + K_SPAWN_CLEARANCE_Y;
				best_slab_pos[2] = pos[2];
			}
		}
		if (best_slab_area >= 200.0f) {
			memcpy(spawn_pos_out, best_slab_pos, sizeof(best_slab_pos));
		}
	}

	if (has_any_part && *fallen_height_out > min_part_y - K_FALLEN_MARGIN_Y) {
		*fallen_height_out = min_part_y - K_FALLEN_MARGIN_Y;
	}
}

// Parse .rbxl/.rbxlx, extract scripts, build immutable replicator, and pre-bake join batch outside st->mu.
static void place_template_index_remotes(rcc_place_template *tpl, const hw_rcc_schema *s,
                                         const hw_rcc_service_ids *svc);

static rcc_place_template *place_template_build(const rcc_rooms_state *st, const char *resolved_path,
                                                const struct stat *sb, char *err, size_t err_cap) {
	rcc_place_template *tpl = calloc(1, sizeof(*tpl));
	if (!tpl) {
		set_err(err, err_cap, "oom");
		return NULL;
	}
	if (hw_rcc_place_load(resolved_path, &tpl->place, err, err_cap) != 0) {
		free(tpl);
		return NULL;
	}
	if (place_extract_scripts(&tpl->place, &tpl->scripts, &tpl->script_count, &tpl->script_source_bytes) != 0) {
		place_template_free(tpl);
		set_err(err, err_cap, "oom");
		return NULL;
	}
	place_compute_spawn_info(&tpl->place, tpl->spawn_pos, &tpl->fallen_parts_destroy_height, &tpl->has_spawn_location,
	                         &tpl->has_fallen_height);
	// place_compute_spawn_info adds K_SPAWN_CLEARANCE_Y (5.5f) above the surface top.
	tpl->spawn_surface_y = tpl->spawn_pos[1] - 5.5f;
	HW_INFO("rcc", "place %s spawn=(%.2f, %.2f, %.2f) source=%s fallen_height=%.2f%s", resolved_path, tpl->spawn_pos[0],
	        tpl->spawn_pos[1], tpl->spawn_pos[2], tpl->has_spawn_location ? "SpawnLocation" : "fallback",
	        tpl->fallen_parts_destroy_height, tpl->has_fallen_height ? "" : " (default)");
	if (st->schema_loaded) {
		tpl->replicator = hw_rcc_replicator_new(&tpl->place, &st->schema);
		if (!tpl->replicator) {
			place_template_free(tpl);
			set_err(err, err_cap, "replicator failed (invalid parent graph)");
			return NULL;
		}
		if (st->template_has_inject) {
			size_t ni = 0;
			size_t np = 0;
			int ps_lim = rcc_protected_string_limit_from_env();
			if (rcc_replicator_join_batch_ex(tpl->replicator, &st->template_svc, st->template_backpack_id,
			                                 &tpl->join_ps_dict_buf, ps_lim, &tpl->join_batch_buf, &ni) == 0 &&
			    hw_rcc_replicator_service_props(tpl->replicator, &st->template_svc, &tpl->service_props_buf, &np) ==
			        0) {
				tpl->join_instances = ni;
				tpl->join_service_props = np;
				tpl->join_baked = 1;
				place_template_index_remotes(tpl, &st->schema, &st->template_svc);
			} else {
				hw_buf_free(&tpl->join_ps_dict_buf);
				hw_buf_free(&tpl->join_batch_buf);
				hw_buf_free(&tpl->service_props_buf);
			}
		}
	}
	snprintf(tpl->path, sizeof(tpl->path), "%s", resolved_path);
	tpl->dev = sb->st_dev;
	tpl->ino = sb->st_ino;
	tpl->size = sb->st_size;
	tpl->mtime = sb->st_mtime;
	return tpl;
}

static int is_server_only_service_name(const char *name) {
	return name && (strcmp(name, "ServerScriptService") == 0 || strcmp(name, "ServerStorage") == 0 ||
	                strcmp(name, "NonReplicatedCSGDictionaryService") == 0 || strcmp(name, "HttpService") == 0);
}

static uint8_t rcc_remote_kind_for_class(const char *name) {
	if (!name) return 0u;
	if (strcmp(name, "RemoteEvent") == 0) return 1u;
	if (strcmp(name, "UnreliableRemoteEvent") == 0) return 2u;
	if (strcmp(name, "RemoteFunction") == 0) return 3u;
	return 0u;
}

static void place_template_index_remotes(rcc_place_template *tpl, const hw_rcc_schema *s,
                                         const hw_rcc_service_ids *svc) {
	if (!tpl || !s || !svc) return;
	tpl->remote_count = 0;
	const hw_rcc_place *p = &tpl->place;
	// Assign deterministic net IDs matching rcc_replicator_join_batch_ex for replicated remotes.
	// Remotes under server-only services are recorded with server_only=1 so incoming 0xf6 is rejected.
	uint32_t next_net = RCC_FIRST_NEW_ID;
	for (size_t i = 0; i < p->instance_count && tpl->remote_count < RCC_MAX_REMOTES; i++) {
		const hw_rcc_instance *in = &p->instances[i];
		const hw_rcc_class *c = hw_rcc_place_class(p, in->class_id);
		if (!c || !c->name) continue;
		uint8_t kind = rcc_remote_kind_for_class(c->name);
		if (!kind) continue;
		int server_only = 0;
		int32_t cur = in->parent;
		for (int depth = 0; depth < 64 && cur >= 0 && (size_t)cur < p->instance_count; depth++) {
			const hw_rcc_class *pc = hw_rcc_place_class(p, p->instances[cur].class_id);
			if (pc && is_server_only_service_name(pc->name)) {
				server_only = 1;
				break;
			}
			cur = p->instances[cur].parent;
		}
		rcc_remote_entry *re = &tpl->remotes[tpl->remote_count++];
		re->net_id = server_only ? (uint32_t)(0x7f000000u + (uint32_t)in->ref) : (next_net + (uint32_t)i);
		re->kind = kind;
		re->server_only = (uint8_t)server_only;
	}
}

static int rcc_phys_budget_consume(rcc_room *room, uint32_t slot, uint64_t now_m, size_t pkt_len) {
	if (!room || slot >= room->max_players) return 1;
	if (!room->phys_state) {
		room->phys_state = calloc(room->max_players ? room->max_players : 1u, sizeof(*room->phys_state));
		if (!room->phys_state) return 1;
	}
	uint32_t bps = room->phys_bw_budget_bps ? room->phys_bw_budget_bps : RCC_PHYS_MAX_BW_BPS;
	int32_t max_burst = (int32_t)bps;
	if (room->phys_state[slot].bw_last_us == 0) {
		room->phys_state[slot].bw_last_us = now_m;
		room->phys_state[slot].bw_leftover = max_burst;
	} else if (now_m > room->phys_state[slot].bw_last_us) {
		uint64_t elapsed_us = now_m - room->phys_state[slot].bw_last_us;
		room->phys_state[slot].bw_last_us = now_m;
		if (elapsed_us > 1000000ULL) elapsed_us = 1000000ULL;
		int64_t refill = (int64_t)((elapsed_us * (uint64_t)bps) / 1000000ULL);
		int64_t next = (int64_t)room->phys_state[slot].bw_leftover + refill;
		if (next > max_burst) next = max_burst;
		if (next < -max_burst) next = -max_burst;
		room->phys_state[slot].bw_leftover = (int32_t)next;
	}
	if (room->phys_state[slot].bw_leftover < (int32_t)pkt_len) {
		room->phys_state[slot].suppressed++;
		room->phys_suppressed_total++;
		return 0;
	}
	room->phys_state[slot].bw_leftover -= (int32_t)pkt_len;
	return 1;
}

static int rcc_phys_sleep_check(rcc_room *room, uint32_t slot, uint64_t now_m, const float pos[3]) {
	if (!room || !pos || slot >= room->max_players) return 0;
	if (!room->phys_state) {
		room->phys_state = calloc(room->max_players ? room->max_players : 1u, sizeof(*room->phys_state));
		if (!room->phys_state) return 0;
	}
	float dx = pos[0] - room->phys_state[slot].last_sent_pos[0];
	float dy = pos[1] - room->phys_state[slot].last_sent_pos[1];
	float dz = pos[2] - room->phys_state[slot].last_sent_pos[2];
	float d2 = dx * dx + dy * dy + dz * dz;
	if (d2 > RCC_PHYS_SLEEP_EPS_SQ) {
		room->phys_state[slot].last_sent_pos[0] = pos[0];
		room->phys_state[slot].last_sent_pos[1] = pos[1];
		room->phys_state[slot].last_sent_pos[2] = pos[2];
		room->phys_state[slot].still_since_us = now_m;
		room->phys_state[slot].sleeping = 0u;
		return 0;
	}
	if (room->phys_state[slot].still_since_us == 0u) {
		room->phys_state[slot].still_since_us = now_m;
		return 0;
	}
	if (now_m >= room->phys_state[slot].still_since_us &&
	    (now_m - room->phys_state[slot].still_since_us) >= RCC_PHYS_SLEEP_US) {
		room->phys_state[slot].sleeping = 1u;
		room->phys_state[slot].suppressed++;
		room->phys_suppressed_total++;
		return 1;
	}
	return 0;
}

static rcc_place_template *place_cache_lookup_locked(rcc_rooms_state *st, const char *resolved_path,
                                                     const struct stat *sb, rcc_place_template **free_list) {
	rcc_place_template *cur = st->place_lru_head;
	while (cur) {
		rcc_place_template *next = cur->lru_next;
		if (strcmp(cur->path, resolved_path) == 0) {
			if (place_template_matches(cur, resolved_path, sb)) {
				place_lru_move_head_locked(st, cur);
				cur->refcount++;
				return cur;
			}
			// Stale entry (mtime/size/inode changed): unlink from LRU and defer free if unreferenced.
			place_lru_unlink_locked(st, cur);
			if (cur->refcount == 0) {
				cur->free_next = *free_list;
				*free_list = cur;
			}
		}
		cur = next;
	}
	return NULL;
}

static rcc_place_template *place_cache_insert_locked(rcc_rooms_state *st, rcc_place_template *tpl,
                                                     rcc_place_template **free_list) {
	// Deduplicate against concurrent cold parses of the exact same (path, mtime, size, dev, ino).
	for (rcc_place_template *cur = st->place_lru_head; cur; cur = cur->lru_next) {
		if (cur->size == tpl->size && cur->mtime == tpl->mtime && cur->dev == tpl->dev && cur->ino == tpl->ino &&
		    strcmp(cur->path, tpl->path) == 0) {
			place_lru_move_head_locked(st, cur);
			cur->refcount++;
			tpl->free_next = *free_list;
			*free_list = tpl;
			return cur;
		}
	}
	tpl->refcount = 1;
	place_lru_push_head_locked(st, tpl);
	place_lru_evict_locked(st, free_list);
	return tpl;
}

static void place_cache_release_locked(rcc_rooms_state *st, rcc_place_template *tpl, rcc_place_template **free_list) {
	if (!st || !tpl) return;
	if (tpl->refcount > 0) tpl->refcount--;
	if (tpl->refcount > 0) return;

	if (!tpl->in_cache) {
		if (free_list) {
			tpl->free_next = *free_list;
			*free_list = tpl;
		} else {
			place_template_free(tpl);
		}
		return;
	}
	if (st->place_cache_count > st->place_cache_max) {
		place_lru_unlink_locked(st, tpl);
		if (free_list) {
			tpl->free_next = *free_list;
			*free_list = tpl;
		} else {
			place_template_free(tpl);
		}
	}
	// Otherwise keep warm in LRU with refcount == 0 for subsequent warm room creates.
}

// ---- Slab-backed dynamic player table with O(1) bitset free-list & pre-warmed pool ------------

static void session_cleanup(rcc_session *s) {
	if (!s) return;
	for (size_t i = 0; i < HW_RCC_INLINE_STREAMS; i++) hw_buf_free(&s->rx_inline[i].buf);
	for (size_t i = 0; i < s->rx_pool_used; i++) hw_buf_free(&s->rx_pool[i].rx.buf);
	free(s->rx_pool);
	free(s->out_extra);
}

static void slab_configure_window(rcc_player_slab *slab, size_t max_players) {
	if (!slab || !slab->avail_bits) return;
	for (uint32_t w = 0; w < slab->max_chunks; w++) slab->avail_bits[w] = 0;
	slab->summary_bits = 0;
	if (slab->alloc_chunks > 0 && slab->chunks[0]) {
		uint64_t valid_mask = (max_players >= RCC_SLAB_CHUNK_SIZE) ? ~0ULL : ((1ULL << max_players) - 1ULL);
		slab->avail_bits[0] = valid_mask;
		if (valid_mask != 0) slab->summary_bits = 1ULL;
	}
}

static int slab_init_prewarmed(rcc_player_slab *slab, size_t max_players) {
	memset(slab, 0, sizeof(*slab));
	uint32_t nchunks = (uint32_t)((max_players + RCC_SLAB_CHUNK_SIZE - 1u) >> RCC_SLAB_CHUNK_SHIFT);
	if (nchunks == 0) nchunks = 1;
	if (nchunks > RCC_SLAB_MAX_CHUNKS) nchunks = RCC_SLAB_MAX_CHUNKS;
	slab->chunks = calloc(nchunks, sizeof(*slab->chunks));
	slab->avail_bits = calloc(nchunks, sizeof(*slab->avail_bits));
	rcc_session *chunk0 = calloc(RCC_SLAB_CHUNK_SIZE, sizeof(*chunk0));
	if (!slab->chunks || !slab->avail_bits || !chunk0) {
		free(chunk0);
		free(slab->chunks);
		free(slab->avail_bits);
		memset(slab, 0, sizeof(*slab));
		return -1;
	}
	slab->max_chunks = nchunks;
	slab->chunks[0] = chunk0;
	slab->alloc_chunks = 1;
	slab_configure_window(slab, max_players);
	return 0;
}

static void slab_reset_for_pool(rcc_player_slab *slab) {
	if (!slab) return;
	for (uint32_t w = 1; w < slab->alloc_chunks; w++) {
		if (!slab->chunks[w]) continue;
		for (uint32_t b = 0; b < RCC_SLAB_CHUNK_SIZE; b++) {
			if (!(slab->avail_bits[w] & (1ULL << b))) {
				session_cleanup(&slab->chunks[w][b]);
			}
		}
		free(slab->chunks[w]);
		slab->chunks[w] = NULL;
		slab->avail_bits[w] = 0;
	}
	if (slab->alloc_chunks > 0 && slab->chunks[0]) {
		for (uint32_t b = 0; b < RCC_SLAB_CHUNK_SIZE; b++) {
			if (!(slab->avail_bits[0] & (1ULL << b))) {
				session_cleanup(&slab->chunks[0][b]);
				memset(&slab->chunks[0][b], 0, sizeof(rcc_session));
			}
		}
		slab->alloc_chunks = 1;
	} else {
		slab->alloc_chunks = 0;
	}
	slab->summary_bits = 0;
}

static void slab_destroy(rcc_player_slab *slab) {
	if (!slab) return;
	for (uint32_t w = 0; w < slab->alloc_chunks; w++) {
		if (!slab->chunks[w]) continue;
		for (uint32_t b = 0; b < RCC_SLAB_CHUNK_SIZE; b++) {
			if (!(slab->avail_bits[w] & (1ULL << b))) {
				session_cleanup(&slab->chunks[w][b]);
			}
		}
		free(slab->chunks[w]);
	}
	free(slab->chunks);
	free(slab->avail_bits);
	memset(slab, 0, sizeof(*slab));
}

static int warm_res_alloc(rcc_warm_res *out, size_t capacity_players) {
	memset(out, 0, sizeof(*out));
	if (slab_init_prewarmed(&out->slab, capacity_players) != 0) return -1;
	hw_rcc_aoi_config aoi_cfg;
	hw_rcc_aoi_config_default(&aoi_cfg);
	aoi_cfg.max_players = (uint32_t)capacity_players;
	if (hw_rcc_aoi_init(&out->aoi, &aoi_cfg) != 0) {
		slab_destroy(&out->slab);
		memset(out, 0, sizeof(*out));
		return -1;
	}
	out->capacity_players = capacity_players;
	return 0;
}

static void warm_res_free(rcc_warm_res *res) {
	if (!res) return;
	hw_rcc_aoi_free(&res->aoi);
	slab_destroy(&res->slab);
	memset(res, 0, sizeof(*res));
}

static int warm_pool_pop_locked(rcc_rooms_state *st, size_t min_players, rcc_warm_res *out) {
	for (size_t i = st->warm_pool_count; i > 0; i--) {
		if (st->warm_pool[i - 1].capacity_players >= min_players) {
			*out = st->warm_pool[i - 1];
			if (i < st->warm_pool_count) {
				st->warm_pool[i - 1] = st->warm_pool[st->warm_pool_count - 1];
			}
			st->warm_pool_count--;
			return 1;
		}
	}
	return 0;
}

static rcc_room *room_slot_alloc_locked(rcc_rooms_state *st) {
	for (size_t w = 0; w < 2; w++) {
		if (st->room_avail_bits[w] != 0) {
			unsigned bit = (unsigned)__builtin_ctzll(st->room_avail_bits[w]);
			size_t idx = (w << 6) | bit;
			if (idx >= st->max_rooms) return NULL;
			st->room_avail_bits[w] &= ~(1ULL << bit);
			return &st->rooms[idx];
		}
	}
	return NULL;
}

static void room_slot_free_locked(rcc_rooms_state *st, rcc_room *r) {
	if (!st || !r) return;
	size_t idx = (size_t)(r - st->rooms);
	if (idx < st->max_rooms) {
		st->room_avail_bits[idx >> 6] |= (1ULL << (idx & 63u));
	}
}

static void engine_detach_room(rcc_rooms_state *st, uint64_t lobby_id) {
	if (!st || !lobby_id) return;
	pthread_mutex_lock(&st->engine_q_mu);
	for (size_t i = 0; i < st->engine_attach_count; i++) {
		size_t idx = (st->engine_attach_head + i) % HW_ARRAY_LEN(st->engine_attach_q);
		if (st->engine_attach_q[idx].lobby_id == lobby_id) {
			st->engine_attach_q[idx].lobby_id = 0;
		}
	}
	pthread_mutex_unlock(&st->engine_q_mu);
	// Always destroy under engine_mu even if a queued attach entry was cancelled:
	// handle_exec_room() may have already called engine_attach_room_sync() for this lobby_id,
	// and returning early would leak the lobby and skip game:BindToClose() flushes.
	pthread_mutex_lock(&st->engine_mu);
	if (st->engine_ready) {
		(void)hw_lobby_orch_destroy_lobby(&st->orch, lobby_id);
	}
	pthread_mutex_unlock(&st->engine_mu);
}

static void room_deferred_flush(rcc_room_deferred *def) {
	if (!def) return;
	if (def->has_res) {
		warm_res_free(&def->res);
		def->has_res = 0;
	}
	if (def->free_tpls) {
		place_free_list(def->free_tpls);
		def->free_tpls = NULL;
	}
}

static rcc_session *slab_alloc(rcc_room *r) {
	rcc_player_slab *slab = &r->slab;
	if (slab->summary_bits != 0) {
		uint32_t w = (uint32_t)__builtin_ctzll(slab->summary_bits);
		uint32_t b = (uint32_t)__builtin_ctzll(slab->avail_bits[w]);
		uint32_t slot = (w << RCC_SLAB_CHUNK_SHIFT) | b;
		if (slot >= r->max_players) return NULL;
		slab->avail_bits[w] &= ~(1ULL << b);
		if (slab->avail_bits[w] == 0) slab->summary_bits &= ~(1ULL << w);
		rcc_session *s = &slab->chunks[w][b];
		memset(s, 0, sizeof(*s));
		s->player_slot = slot;
		s->rx_free_head = -1;
		return s;
	}
	if (slab->alloc_chunks >= slab->max_chunks) return NULL;
	uint32_t w = slab->alloc_chunks;
	size_t base = (size_t)w << RCC_SLAB_CHUNK_SHIFT;
	if (base >= r->max_players) return NULL;
	rcc_session *chunk = calloc(RCC_SLAB_CHUNK_SIZE, sizeof(*chunk));
	if (!chunk) return NULL;
	slab->chunks[w] = chunk;
	slab->alloc_chunks++;
	size_t rem = r->max_players - base;
	uint64_t valid_mask = (rem >= RCC_SLAB_CHUNK_SIZE) ? ~0ULL : ((1ULL << rem) - 1ULL);
	slab->avail_bits[w] = valid_mask & ~1ULL;
	if (slab->avail_bits[w] != 0) slab->summary_bits |= (1ULL << w);
	rcc_session *s = &chunk[0];
	s->player_slot = (uint32_t)base;
	s->rx_free_head = -1;
	return s;
}

static int slab_release(rcc_room *r, rcc_session *s) {
	rcc_player_slab *slab = &r->slab;
	uint32_t slot = s->player_slot;
	uint32_t w = slot >> RCC_SLAB_CHUNK_SHIFT;
	uint32_t b = slot & (RCC_SLAB_CHUNK_SIZE - 1u);
	if (slot >= r->max_players || w >= slab->alloc_chunks || !slab->chunks[w]) return -1;
	if (&slab->chunks[w][b] != s) return -1;
	uint64_t bit = 1ULL << b;
	if (slab->avail_bits[w] & bit) return -1;
	session_cleanup(s);
	memset(s, 0, sizeof(*s));
	slab->avail_bits[w] |= bit;
	slab->summary_bits |= (1ULL << w);
	return 0;
}

// ---- Stateless HMAC-SHA256 expiring join tickets + per-room jti replay bitset -----------------

static void ticket_compute_mac(const uint8_t key[HW_SHA256_LEN], const char *room_id,
                               const uint8_t payload[RCC_TICKET_PAYLOAD], uint8_t mac_out[HW_SHA256_LEN]) {
	uint8_t msg[16 + 33 + RCC_TICKET_PAYLOAD];
	static const char prefix[] = "rcc-join-v1|";
	size_t plen = sizeof(prefix) - 1u;
	size_t rlen = strlen(room_id);
	if (rlen > 32) rlen = 32;
	memcpy(msg, prefix, plen);
	memcpy(msg + plen, room_id, rlen);
	msg[plen + rlen] = '|';
	memcpy(msg + plen + rlen + 1u, payload, RCC_TICKET_PAYLOAD);
	hw_hmac_sha256(key, HW_SHA256_LEN, msg, plen + rlen + 1u + RCC_TICKET_PAYLOAD, mac_out);
}

static void ticket_mint_locked(const rcc_rooms_state *st, rcc_room *r, int64_t account_id, int64_t now_s,
                               char token_out[RCC_TICKET_HEX_LEN + 1]) {
	uint64_t jti = r->next_jti++;
	int64_t exp = now_s + RCC_TICKET_TTL_SEC;
	uint8_t raw[RCC_TICKET_RAW_LEN];
	put_le(raw, jti, 8);
	put_le(raw + 8, (uint64_t)exp, 8);
	put_le(raw + 16, (uint64_t)account_id, 8);
	ticket_compute_mac(st->ticket_key, r->id, raw, raw + RCC_TICKET_PAYLOAD);
	hex_encode_lower(raw, sizeof(raw), token_out);
}

static int ticket_verify_and_consume_locked(const rcc_rooms_state *st, rcc_room *r, const char *token, int64_t now_s,
                                            int64_t *account_id_out) {
	if (!token || strlen(token) != RCC_TICKET_HEX_LEN) return -1;
	uint8_t raw[RCC_TICKET_RAW_LEN];
	if (hex_decode_lower(token, RCC_TICKET_HEX_LEN, raw, sizeof(raw)) != 0) return -1;

	uint8_t expected_mac[HW_SHA256_LEN];
	ticket_compute_mac(st->ticket_key, r->id, raw, expected_mac);
	if (!hw_ct_equal(expected_mac, raw + RCC_TICKET_PAYLOAD, HW_SHA256_LEN)) return -1;

	uint64_t jti = get_le64(raw);
	int64_t exp = (int64_t)get_le64(raw + 8);
	int64_t acct_id = (int64_t)get_le64(raw + 16);

	if (exp < now_s) return -1;
	if (jti == 0 || jti >= r->next_jti || jti < r->replay_min_jti) return -1;

	uint64_t word = jti >> 6;
	if (word > r->replay_max_word) {
		uint64_t diff = word - r->replay_max_word;
		if (diff >= RCC_REPLAY_WORDS) {
			memset(r->replay_bits, 0, sizeof(r->replay_bits));
		} else {
			for (uint64_t w = r->replay_max_word + 1u; w <= word; w++) {
				r->replay_bits[w & (RCC_REPLAY_WORDS - 1u)] = 0;
			}
		}
		r->replay_max_word = word;
		if (word >= RCC_REPLAY_WORDS) {
			uint64_t new_min = (word - RCC_REPLAY_WORDS + 1u) << 6;
			if (new_min > r->replay_min_jti) r->replay_min_jti = new_min;
		}
	}
	uint64_t *slot = &r->replay_bits[word & (RCC_REPLAY_WORDS - 1u)];
	uint64_t bit = 1ULL << (jti & 63u);
	if (*slot & bit) return -1; // replay rejected
	*slot |= bit;

	if (account_id_out) *account_id_out = acct_id;
	return 0;
}

static int ticket_verify_resume_locked(const rcc_rooms_state *st, const rcc_room *r, const char *token, int64_t now_s,
                                       int64_t *account_id_out) {
	if (!token || strlen(token) != RCC_TICKET_HEX_LEN) return -1;
	uint8_t raw[RCC_TICKET_RAW_LEN];
	if (hex_decode_lower(token, RCC_TICKET_HEX_LEN, raw, sizeof(raw)) != 0) return -1;

	uint8_t expected_mac[HW_SHA256_LEN];
	ticket_compute_mac(st->ticket_key, r->id, raw, expected_mac);
	if (!hw_ct_equal(expected_mac, raw + RCC_TICKET_PAYLOAD, HW_SHA256_LEN)) return -1;

	uint64_t jti = get_le64(raw);
	int64_t exp = (int64_t)get_le64(raw + 8);
	int64_t acct_id = (int64_t)get_le64(raw + 16);

	if (exp < now_s) return -1;
	if (jti == 0 || jti >= r->next_jti) return -1;
	if (account_id_out) *account_id_out = acct_id;
	return 0;
}

static void rcc_voice_drop_room_locked(rcc_rooms_state *st, const char *room_id);

static void room_clear_locked(rcc_rooms_state *st, rcc_room *r, int allow_recycle, rcc_room_deferred *def) {
	if (!r) return;
	if (allow_recycle && r->aoi.active_players == 0 && r->slab_capacity > 0 &&
	    st->warm_pool_count < RCC_WARM_POOL_MAX) {
		slab_reset_for_pool(&r->slab);
		hw_rcc_aoi_clear_dirty(&r->aoi);
		st->warm_pool[st->warm_pool_count].slab = r->slab;
		st->warm_pool[st->warm_pool_count].aoi = r->aoi;
		st->warm_pool[st->warm_pool_count].capacity_players = r->slab_capacity;
		st->warm_pool_count++;
	} else if (def && !def->has_res) {
		def->res.slab = r->slab;
		def->res.aoi = r->aoi;
		def->res.capacity_players = r->slab_capacity;
		def->has_res = 1;
	} else {
		hw_rcc_aoi_free(&r->aoi);
		slab_destroy(&r->slab);
	}
	place_cache_release_locked(st, r->place_tpl, def ? &def->free_tpls : NULL);
	if (def && r->lobby_id) def->destroy_lobby_id = r->lobby_id;
	free(r->terrain_parts);
	r->terrain_parts = NULL;
	free(r->phys_state);
	r->phys_state = NULL;
	free(r->tags);
	r->tags = NULL;
	free(r->attrs);
	r->attrs = NULL;
	free(r->console_ring);
	r->console_ring = NULL;
	r->console_next_seq = 0;
	if (r->id[0]) rcc_voice_drop_room_locked(st, r->id);
	memset(r, 0, sizeof(*r));
	room_slot_free_locked(st, r);
}

// ---- wt-relay session protocol (byte-identical to local-rcc/src/session.c) --------------------

static int session_send_frame(rcc_session *s, uint8_t type, uint32_t id, const void *payload, size_t len) {
	if (!s || !s->ws || !s->ws->send) return -1;
	hw_buf out = {0};
	if (hw_rcc_frame_encode(&out, type, id, payload, len) != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = s->ws->send(s->ws, HW_APP_WS_BINARY, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc;
}

static void session_send_control(rcc_session *s, const char *json) {
	if (!s || !s->ws || !s->ws->send || !json) return;
	(void)s->ws->send(s->ws, HW_APP_WS_TEXT, (const uint8_t *)json, strlen(json));
}

static uint32_t session_channel_stream(rcc_session *s, const uint8_t hdr[HW_RCC_STREAM_HDR_LEN]) {
	for (uint8_t i = 0; i < s->out_count; i++) {
		const rcc_out_chan *ch = (i < HW_RCC_INLINE_STREAMS) ? &s->out_inline[i]
		                                                     : &s->out_extra[i - HW_RCC_INLINE_STREAMS];
		if (memcmp(ch->hdr, hdr, HW_RCC_STREAM_HDR_LEN) == 0) return ch->id;
	}
	uint32_t id = s->next_out_stream++;
	if (s->out_count < HW_RCC_MAX_STREAMS) {
		if (s->out_count < HW_RCC_INLINE_STREAMS) {
			memcpy(s->out_inline[s->out_count].hdr, hdr, HW_RCC_STREAM_HDR_LEN);
			s->out_inline[s->out_count].id = id;
			s->out_count++;
		} else {
			uint8_t extra_idx = (uint8_t)(s->out_count - HW_RCC_INLINE_STREAMS);
			if (extra_idx >= s->out_extra_cap) {
				uint8_t ncap = s->out_extra_cap ? (uint8_t)(s->out_extra_cap * 2u) : 8u;
				if (ncap > RCC_EXTRA_STREAMS) ncap = RCC_EXTRA_STREAMS;
				rcc_out_chan *ne = realloc(s->out_extra, (size_t)ncap * sizeof(*ne));
				if (ne) {
					s->out_extra = ne;
					s->out_extra_cap = ncap;
				}
			}
			if (extra_idx < s->out_extra_cap) {
				memcpy(s->out_extra[extra_idx].hdr, hdr, HW_RCC_STREAM_HDR_LEN);
				s->out_extra[extra_idx].id = id;
				s->out_count++;
			}
		}
	}
	(void)session_send_frame(s, HW_RCC_T_INCOMING, id, NULL, 0);
	(void)session_send_frame(s, HW_RCC_T_DATA, id, hdr, HW_RCC_STREAM_HDR_LEN);
	return id;
}

static hw_rcc_stream_rx *session_rx_get(rcc_session *s, uint32_t stream_id, int create) {
	if (stream_id >= HW_RCC_MAX_STREAMS) return NULL;
	if (stream_id < HW_RCC_INLINE_STREAMS) return &s->rx_inline[stream_id];
	uint32_t off = stream_id - HW_RCC_INLINE_STREAMS;
	uint8_t idx = s->rx_extra_idx[off];
	if (idx != 0) return &s->rx_pool[idx - 1u].rx;
	if (!create) return NULL;
	if (s->rx_free_head >= 0) {
		int16_t slot = s->rx_free_head;
		s->rx_free_head = s->rx_pool[slot].next_free;
		memset(&s->rx_pool[slot].rx, 0, sizeof(hw_rcc_stream_rx));
		s->rx_pool[slot].next_free = -1;
		s->rx_extra_idx[off] = (uint8_t)(slot + 1);
		return &s->rx_pool[slot].rx;
	}
	if (s->rx_pool_used >= RCC_EXTRA_STREAMS) return NULL;
	if (s->rx_pool_used >= s->rx_pool_cap) {
		uint8_t ncap = s->rx_pool_cap ? (uint8_t)(s->rx_pool_cap * 2u) : 8u;
		if (ncap > RCC_EXTRA_STREAMS) ncap = RCC_EXTRA_STREAMS;
		rcc_stream_pool_slot *np = realloc(s->rx_pool, (size_t)ncap * sizeof(*np));
		if (!np) return NULL;
		memset(np + s->rx_pool_cap, 0, (size_t)(ncap - s->rx_pool_cap) * sizeof(*np));
		s->rx_pool = np;
		s->rx_pool_cap = ncap;
	}
	uint8_t slot = s->rx_pool_used++;
	memset(&s->rx_pool[slot].rx, 0, sizeof(hw_rcc_stream_rx));
	s->rx_pool[slot].next_free = -1;
	s->rx_extra_idx[off] = (uint8_t)(slot + 1u);
	return &s->rx_pool[slot].rx;
}

static void session_rx_release(rcc_session *s, uint32_t stream_id) {
	if (stream_id >= HW_RCC_MAX_STREAMS) return;
	if (stream_id < HW_RCC_INLINE_STREAMS) {
		hw_buf_free(&s->rx_inline[stream_id].buf);
		memset(&s->rx_inline[stream_id], 0, sizeof(hw_rcc_stream_rx));
		return;
	}
	uint32_t off = stream_id - HW_RCC_INLINE_STREAMS;
	uint8_t idx = s->rx_extra_idx[off];
	if (idx == 0) return;
	uint8_t slot = (uint8_t)(idx - 1u);
	hw_buf_free(&s->rx_pool[slot].rx.buf);
	memset(&s->rx_pool[slot].rx, 0, sizeof(hw_rcc_stream_rx));
	s->rx_pool[slot].next_free = s->rx_free_head;
	s->rx_free_head = (int16_t)slot;
	s->rx_extra_idx[off] = 0;
}

#define RCC_PEER_ID_BASE   0x40000000u
#define RCC_PEER_ID_STRIDE 64u
#define RCC_PEER_MAX_BCAST 64u

static rcc_session *slab_at(const rcc_player_slab *slab, size_t slot);
static int build_peer_cframe_packet(const rcc_rooms_state *st, uint32_t slot, const float pos[3], float yaw,
                                    float walk_phase, const hw_rcc_arms *arms, hw_buf *out);
static int build_peer_arms_pose(const rcc_rooms_state *st, uint32_t slot, const hw_rcc_arms *arms, hw_buf *out);
static int build_local_right_shoulder_c0_update(const rcc_rooms_state *st, float delta_rad, hw_buf *out);
static int resolve_hair_info(int64_t hair_asset_id, int64_t *hmesh, int64_t *htex, float offset[3], float scale[3]);

static uint32_t peer_base_id(uint32_t slot) {
	return RCC_PEER_ID_BASE + slot * RCC_PEER_ID_STRIDE;
}

static uint32_t find_svc_id(const hw_rcc_service_ids *svc, const hw_rcc_schema *schema, const char *cls_name) {
	if (!svc || !schema || !cls_name) return 0;
	int cid = hw_rcc_schema_class_id(schema, cls_name);
	if (cid < 0) return 0;
	for (size_t k = 0; k < svc->count; k++) {
		if (svc->class_id[k] == cid) return svc->id[k];
	}
	return 0;
}

static int put_schema_prop_str(hw_buf *b, const hw_rcc_schema_class *sc, const char *prop_name, const char *val) {
	if (!sc || !prop_name || !val) return 0;
	for (size_t pi = 0; pi < sc->prop_count && pi < 0xff; pi++) {
		if (strcmp(sc->props[pi].name, prop_name) != 0) continue;
		size_t vlen = strlen(val);
		if (sc->props[pi].type == 49) {
			if (vlen > 127) vlen = 127;
			return put_u8(b, (uint8_t)pi) | put_u8(b, (uint8_t)vlen) | put_bytes(b, val, vlen);
		}
		if (sc->props[pi].type == 2 || sc->props[pi].type == 8) {
			return put_u8(b, (uint8_t)pi) | put_str(b, val, vlen);
		}
		return 0;
	}
	return 0;
}

static void session_send_bulk(rcc_session *s, const hw_buf *body);
static int rd_u32le_at(const uint8_t *p, size_t len, size_t pos, uint32_t *out);
static void session_send_spawn_cframe(rcc_session *s, const float pos[3]);

static int build_forcefield_spawn(const rcc_rooms_state *st, uint32_t ff_id, uint32_t parent_id, hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	int cid_ff = hw_rcc_schema_class_id(&st->schema, "ForceField");
	if (cid_ff < 0) return 0;
	const hw_rcc_schema_class *sc = &st->schema.classes[cid_ff];
	uint8_t cls_le[2] = {(uint8_t)cid_ff, (uint8_t)(cid_ff >> 8)};
	int rc = put_u8(out, 0xba) | put_u8(out, 0xbf) | put_ref(out, ff_id) | put_bytes(out, cls_le, 2) |
	         put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc->props[pi].name;
		if (strcmp(pn, "Visible") == 0 && sc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
		} else if (strcmp(pn, "Name") == 0 && sc->props[pi].type == 49) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 10u) | put_bytes(out, "ForceField", 10u);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, parent_id) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static float place_fall_height(const rcc_room *room) {
	if (room && room->place_tpl) return room->place_tpl->fallen_parts_destroy_height;
	return -500.0f;
}

static size_t room_collect_other_sessions_locked(rcc_room *room, const rcc_session *self, rcc_session **out,
                                                 size_t max_out) {
	if (!room || !out || max_out == 0) return 0;
	size_t n = 0;
	for (uint32_t i = 0; i < room->max_players && n < max_out; i++) {
		rcc_session *peer = slab_at(&room->slab, i);
		if (!peer || peer == self || !peer->ws || !peer->peers_synced) continue;
		out[n++] = peer;
	}
	return n;
}

static size_t room_collect_ready_sessions_locked(rcc_room *room, const rcc_session *self, rcc_session **out,
                                                 size_t max_out) {
	if (!room || !out || max_out == 0) return 0;
	size_t n = 0;
	for (uint32_t i = 0; i < room->max_players && n < max_out; i++) {
		rcc_session *peer = slab_at(&room->slab, i);
		if (!peer || peer == self || !peer->ws || !peer->ready) continue;
		out[n++] = peer;
	}
	return n;
}

static void session_grant_forcefield(rcc_session *s);

static void room_spawn_base(const rcc_room *r, float out[3]) {
	if (r && r->has_custom_spawn) {
		memcpy(out, r->custom_spawn_pos, 12);
		return;
	}
	if (r && r->place_tpl) {
		memcpy(out, r->place_tpl->spawn_pos, 12);
		return;
	}
	out[0] = 0.0f;
	out[1] = 5.0f;
	out[2] = 0.0f;
}

static void rcc_slot_spawn_pos(const float base[3], uint32_t slot, float out[3]) {
	out[0] = base[0];
	out[1] = base[1];
	out[2] = base[2];
	if (slot == 0u) return;
	// Spread players around the spawn pad in a 6-stud ring (8 per ring) so avatars never stack vertically.
	uint32_t idx = slot - 1u;
	uint32_t ring = idx / 8u;
	uint32_t pos = idx % 8u;
	float radius = 6.0f + (float)ring * 4.0f;
	float angle = (float)pos * (3.14159265f * 0.25f);
	out[0] += cosf(angle) * radius;
	out[2] += sinf(angle) * radius;
}

static void session_send_respawn(rcc_session *s) {
	if (!s || !s->st || !s->ws || !s->room || !s->room->place_tpl) return;
	float spawn_pos[3];
	rcc_session *others[RCC_PEER_MAX_BCAST];
	size_t n_others = 0;
	uint32_t my_slot = 0;
	float my_yaw = 0.0f;
	pthread_mutex_lock(&s->st->mu);
	my_slot = s->player_slot;
	float base_sp[3];
	room_spawn_base(s->room, base_sp);
	rcc_slot_spawn_pos(base_sp, my_slot, spawn_pos);
	s->health = 100.0f;
	memcpy(s->last_pos, spawn_pos, sizeof(s->last_pos));
	s->has_pos = 1;
	s->walk_phase = 0.0f;
	my_yaw = s->room->has_custom_spawn ? s->room->custom_spawn_yaw : s->last_yaw;
	if (s->peers_synced) {
		n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
	}
	pthread_mutex_unlock(&s->st->mu);
	if (s->st->template_has_humanoid && s->st->template_has_health_prop) {
		hw_buf pkt = {0};
		uint8_t hp_id_le[2] = {(uint8_t)s->st->template_health_prop_id, (uint8_t)(s->st->template_health_prop_id >> 8)};
		int rc = put_u8(&pkt, 0xba) | put_u8(&pkt, 0xdd) | put_ref(&pkt, s->st->template_humanoid_id) |
		         put_bytes(&pkt, hp_id_le, 2) | put_u8(&pkt, 1) | put_f32(&pkt, 100.0f) | put_u8(&pkt, 0x00);
		if (rc == 0) session_send_bulk(s, &pkt);
		hw_buf_free(&pkt);
	}
	session_grant_forcefield(s);
	if ((s->active_hrp_id || s->st->template_has_hrp) && s->st->template_has_cframe_prop) {
		session_send_spawn_cframe(s, spawn_pos);
	}
	if (n_others > 0) {
		hw_buf cf_pkt = {0};
		if (build_peer_cframe_packet(s->st, my_slot, spawn_pos, my_yaw, 0.0f, &s->arms, &cf_pkt) > 0) {
			for (size_t i = 0; i < n_others; i++) session_send_bulk(others[i], &cf_pkt);
		}
		hw_buf_free(&cf_pkt);
		if (s->st->template_has_humanoid && s->st->template_has_health_prop) {
			hw_buf hp_pkt = {0};
			uint8_t hp_id_le[2] = {(uint8_t)s->st->template_health_prop_id,
			                       (uint8_t)(s->st->template_health_prop_id >> 8)};
			int rc = put_u8(&hp_pkt, 0xba) | put_u8(&hp_pkt, 0xdd) | put_ref(&hp_pkt, peer_base_id(my_slot) + 10u) |
			         put_bytes(&hp_pkt, hp_id_le, 2) | put_u8(&hp_pkt, 1) | put_f32(&hp_pkt, 100.0f) |
			         put_u8(&hp_pkt, 0x00);
			if (rc == 0) {
				for (size_t i = 0; i < n_others; i++) session_send_bulk(others[i], &hp_pkt);
			}
			hw_buf_free(&hp_pkt);
		}
	}
	HW_INFO("rcc", "#%u room=%s respawned player at (%.2f, %.2f, %.2f)", s->id, s->room->id, spawn_pos[0], spawn_pos[1],
	        spawn_pos[2]);
}

static void room_bcast_bulk(rcc_rooms_state *st, rcc_room *room, const hw_buf *pkt) {
	if (!st || !room || !pkt || hw_buf_avail(pkt) == 0) return;
	rcc_session *dsts[RCC_PEER_MAX_BCAST];
	size_t n = 0;
	pthread_mutex_lock(&st->mu);
	for (uint32_t i = 0; i < room->max_players && n < RCC_PEER_MAX_BCAST; i++) {
		rcc_session *p = slab_at(&room->slab, i);
		if (p && p->ws && p->peers_synced) dsts[n++] = p;
	}
	pthread_mutex_unlock(&st->mu);
	for (size_t i = 0; i < n; i++) session_send_bulk(dsts[i], pkt);
}

static int put_yaw_cframe_rot(hw_buf *out, float yaw) {
	if (rcc_fabsf(yaw) < 1e-4f) {
		return put_u8(out, 2u);
	}
	float cy = cosf(yaw);
	float sy = sinf(yaw);
	float rot[9] = {cy, 0.0f, sy, 0.0f, 1.0f, 0.0f, -sy, 0.0f, cy};
	return put_u8(out, 0u) | put_quat(out, rot);
}

static int put_dir_cframe_rot(hw_buf *out, const float dir[3], float fallback_yaw) {
	float len = rcc_sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	if (len < 1e-4f) {
		return put_yaw_cframe_rot(out, fallback_yaw);
	}
	// Back (+Z) = -normalize(dir), Right (+X) = normalize(cross((0,1,0), Back)), Up (+Y) = cross(Back, Right).
	float bx = -dir[0] / len;
	float by = -dir[1] / len;
	float bz = -dir[2] / len;
	float rx = bz;
	float ry = 0.0f;
	float rz = -bx;
	float rlen = rcc_sqrtf(rx * rx + rz * rz);
	if (rlen < 1e-4f) {
		return put_yaw_cframe_rot(out, fallback_yaw);
	}
	rx /= rlen;
	rz /= rlen;
	float ux = by * rz - bz * ry;
	float uy = bz * rx - bx * rz;
	float uz = bx * ry - by * rx;
	float rot[9] = {rx, ux, bx, ry, uy, by, rz, uz, bz};
	return put_u8(out, 0u) | put_quat(out, rot);
}

static uint32_t rcc_material_token(const char *mat) {
	if (!mat || !mat[0]) return 0u;
	if (strcasecmp(mat, "Plastic") == 0) return 256u;
	if (strcasecmp(mat, "SmoothPlastic") == 0) return 272u;
	if (strcasecmp(mat, "Neon") == 0) return 288u;
	if (strcasecmp(mat, "Wood") == 0) return 512u;
	if (strcasecmp(mat, "WoodPlanks") == 0) return 528u;
	if (strcasecmp(mat, "Marble") == 0) return 784u;
	if (strcasecmp(mat, "Basalt") == 0) return 788u;
	if (strcasecmp(mat, "Slate") == 0) return 800u;
	if (strcasecmp(mat, "CrackedLava") == 0) return 804u;
	if (strcasecmp(mat, "Concrete") == 0) return 816u;
	if (strcasecmp(mat, "Limestone") == 0) return 820u;
	if (strcasecmp(mat, "Granite") == 0) return 832u;
	if (strcasecmp(mat, "Pavement") == 0) return 836u;
	if (strcasecmp(mat, "Brick") == 0) return 848u;
	if (strcasecmp(mat, "Pebble") == 0) return 864u;
	if (strcasecmp(mat, "Cobblestone") == 0) return 880u;
	if (strcasecmp(mat, "Rock") == 0) return 896u;
	if (strcasecmp(mat, "Sandstone") == 0) return 912u;
	if (strcasecmp(mat, "CorrodedMetal") == 0) return 1040u;
	if (strcasecmp(mat, "DiamondPlate") == 0) return 1056u;
	if (strcasecmp(mat, "Foil") == 0) return 1072u;
	if (strcasecmp(mat, "Metal") == 0) return 1088u;
	if (strcasecmp(mat, "Grass") == 0) return 1280u;
	if (strcasecmp(mat, "LeafyGrass") == 0) return 1284u;
	if (strcasecmp(mat, "Sand") == 0) return 1296u;
	if (strcasecmp(mat, "Fabric") == 0) return 1312u;
	if (strcasecmp(mat, "Snow") == 0) return 1328u;
	if (strcasecmp(mat, "Mud") == 0) return 1344u;
	if (strcasecmp(mat, "Ground") == 0) return 1360u;
	if (strcasecmp(mat, "Asphalt") == 0) return 1376u;
	if (strcasecmp(mat, "Salt") == 0) return 1392u;
	if (strcasecmp(mat, "Ice") == 0) return 1536u;
	if (strcasecmp(mat, "Glacier") == 0) return 1552u;
	if (strcasecmp(mat, "Glass") == 0) return 1568u;
	if (strcasecmp(mat, "ForceField") == 0) return 1584u;
	if (strcasecmp(mat, "Air") == 0) return 1792u;
	if (strcasecmp(mat, "Water") == 0) return 2048u;
	if (strcasecmp(mat, "Cardboard") == 0) return 2304u;
	if (strcasecmp(mat, "Carpet") == 0) return 2305u;
	if (strcasecmp(mat, "CeramicTiles") == 0) return 2306u;
	if (strcasecmp(mat, "ClayRoofTiles") == 0) return 2307u;
	if (strcasecmp(mat, "RoofShingles") == 0) return 2308u;
	if (strcasecmp(mat, "Leather") == 0) return 2309u;
	if (strcasecmp(mat, "Plaster") == 0) return 2310u;
	if (strcasecmp(mat, "Rubber") == 0) return 2311u;
	return 0u;
}

static int append_dyn_part_bf(const rcc_rooms_state *st, uint32_t id, uint8_t shape, const float pos[3],
                              const float dir[3], float yaw, const float sz[3], const uint8_t rgb[3], uint8_t anchored,
                              uint8_t can_collide, float transparency, const char *mesh_uri, const char *tex_uri,
                              const char *name, const char *class_name, const char *material, hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	const char *part_name = (name && name[0]) ? name : "ToolPart";
	size_t part_name_len = strlen(part_name);
	if (part_name_len > 63u) part_name_len = 63u;
	const hw_rcc_schema *sc_all = &st->schema;
	int is_spawn = (class_name && class_name[0]) ? (strcmp(class_name, "SpawnLocation") == 0)
	                                             : (name && strcmp(name, "SpawnLocation") == 0);
	int is_wedge = (class_name && strcmp(class_name, "WedgePart") == 0) || shape == 3u;
	int cid_part = -1;
	if (is_spawn) {
		cid_part = hw_rcc_schema_class_id(sc_all, "SpawnLocation");
	} else if (is_wedge) {
		cid_part = hw_rcc_schema_class_id(sc_all, "WedgePart");
	}
	if (cid_part < 0) cid_part = hw_rcc_schema_class_id(sc_all, "Part");
	uint32_t svc_ws = find_svc_id(&st->template_svc, sc_all, "Workspace");
	if (cid_part < 0 || !svc_ws) return 0;
	const hw_rcc_schema_class *sc_pt = &sc_all->classes[cid_part];
	uint8_t cls_le[2] = {(uint8_t)cid_part, (uint8_t)(cid_part >> 8)};
	uint32_t mat_tok = rcc_material_token(material);
	int rc = put_u8(out, 0xbf) | put_ref(out, id) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc_pt->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc_pt->props[pi].name;
		if (strcmp(pn, "shape") == 0 && sc_pt->props[pi].type == 7) {
			rc |= put_u8(out, (uint8_t)pi) | put_varint(out, shape);
		} else if (strcmp(pn, "Anchored") == 0 && sc_pt->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, anchored);
		} else if (strcmp(pn, "CFrame") == 0 && sc_pt->props[pi].type == 27) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, pos[0]) | put_f32(out, pos[1]) | put_f32(out, pos[2]) |
			      (dir ? put_dir_cframe_rot(out, dir, yaw) : put_yaw_cframe_rot(out, yaw));
		} else if (strcmp(pn, "CanCollide") == 0 && sc_pt->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, can_collide ? 1u : 0u);
		} else if (strcmp(pn, "Transparency") == 0 && sc_pt->props[pi].type == 11 && transparency > 0.001f) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, transparency);
		} else if (strcmp(pn, "Color3uint8") == 0 && sc_pt->props[pi].type == 20) {
			rc |= put_u8(out, (uint8_t)pi) | put_bytes(out, rgb, 3);
		} else if (strcmp(pn, "Material") == 0 && sc_pt->props[pi].type == 7 && mat_tok != 0u) {
			rc |= put_u8(out, (uint8_t)pi) | put_varint(out, mat_tok);
		} else if (strcmp(pn, "size") == 0 && sc_pt->props[pi].type == 22) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, sz[0]) | put_f32(out, sz[1]) | put_f32(out, sz[2]);
		} else if (strcmp(pn, "TopSurface") == 0 && sc_pt->props[pi].type == 7 && is_spawn) {
			rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 0u);
		} else if (strcmp(pn, "Name") == 0 && sc_pt->props[pi].type == 49) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)part_name_len) |
			      put_bytes(out, part_name, part_name_len);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, svc_ws);
	if (is_spawn && rc == 0) {
		int decal_cid = hw_rcc_schema_class_id(sc_all, "Decal");
		if (decal_cid >= 0) {
			const hw_rcc_schema_class *dc = &sc_all->classes[decal_cid];
			uint8_t dcls_le[2] = {(uint8_t)decal_cid, (uint8_t)(decal_cid >> 8)};
			uint32_t decal_id = id + 0x20000000u;
			static const char spawn_tex[] = "rbxasset://textures/SpawnLocation.png";
			rc |= put_u8(out, 0xbf) | put_ref(out, decal_id) | put_bytes(out, dcls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < dc->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = dc->props[pi].name;
				if (strcmp(pn, "Face") == 0 && dc->props[pi].type == 7) {
					rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 1u);
				} else if ((strcmp(pn, "Texture") == 0 || strcmp(pn, "TextureContent") == 0) &&
				           (dc->props[pi].type == 28 || dc->props[pi].type == 61)) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, spawn_tex, sizeof(spawn_tex) - 1u);
				} else if (strcmp(pn, "Name") == 0 && dc->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 5u) | put_bytes(out, "Decal", 5u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, id);
		}
	}
	int sm_cid = (mesh_uri && mesh_uri[0]) ? hw_rcc_schema_class_id(sc_all, "SpecialMesh") : -1;
	if (sm_cid >= 0 && rc == 0) {
		const hw_rcc_schema_class *smsc = &sc_all->classes[sm_cid];
		uint8_t smcls_le[2] = {(uint8_t)sm_cid, (uint8_t)(sm_cid >> 8)};
		uint32_t sm_id = id + 0x10000000u;
		rc |= put_u8(out, 0xbf) | put_ref(out, sm_id) | put_bytes(out, smcls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < smsc->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = smsc->props[pi].name;
			if (strcmp(pn, "MeshType") == 0 && smsc->props[pi].type == 7) {
				rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u);
			} else if (strcmp(pn, "MeshContent") == 0 && smsc->props[pi].type == 61) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, mesh_uri, strlen(mesh_uri));
			} else if (strcmp(pn, "TextureContent") == 0 && smsc->props[pi].type == 61 && tex_uri && tex_uri[0]) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, tex_uri, strlen(tex_uri));
			} else if (strcmp(pn, "Scale") == 0 && smsc->props[pi].type == 22) {
				rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 1.0f) | put_f32(out, 1.0f) | put_f32(out, 1.0f);
			} else if (strcmp(pn, "Name") == 0 && smsc->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "Mesh", 4u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, id);
	}
	return rc ? -1 : 1;
}

static int build_dyn_part_spawn_named(const rcc_rooms_state *st, uint32_t id, uint8_t shape, const float pos[3],
                                      const float dir[3], float yaw, const float sz[3], const uint8_t rgb[3],
                                      uint8_t anchored, uint8_t can_collide, float transparency, const char *mesh_uri,
                                      const char *tex_uri, const char *name, const char *class_name,
                                      const char *material, hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	int rc = put_u8(out, 0xba);
	int r = append_dyn_part_bf(st, id, shape, pos, dir, yaw, sz, rgb, anchored, can_collide, transparency, mesh_uri,
	                           tex_uri, name, class_name, material, out);
	if (r <= 0) return r;
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static void send_or_bcast_dyn_parts_chunked(rcc_rooms_state *st, rcc_room *room, rcc_session *only_sess,
                                            const rcc_dyn_part *parts, size_t count) {
	if (!st || !parts || count == 0) return;
	const size_t chunk = 16u;
	for (size_t off = 0; off < count; off += chunk) {
		size_t end = off + chunk;
		if (end > count) end = count;
		hw_buf pkt = {0};
		int rc = put_u8(&pkt, 0xba);
		int wrote = 0;
		for (size_t i = off; i < end && rc == 0; i++) {
			const rcc_dyn_part *dp = &parts[i];
			const char *pname = dp->name[0] ? dp->name : "ToolPart";
			int r = append_dyn_part_bf(st, dp->id, dp->shape, dp->pos, NULL, dp->yaw, dp->size, dp->rgb, dp->anchored,
			                           dp->can_collide, dp->transparency, NULL, NULL, pname, dp->class_name,
			                           dp->material, &pkt);
			if (r < 0) {
				rc = -1;
				break;
			}
			if (r > 0) wrote++;
		}
		rc |= put_u8(&pkt, 0x00);
		if (rc == 0 && wrote > 0) {
			if (only_sess) {
				session_send_bulk(only_sess, &pkt);
			} else if (room) {
				room_bcast_bulk(st, room, &pkt);
			}
		}
		hw_buf_free(&pkt);
	}
}

static int build_dyn_part_spawn(const rcc_rooms_state *st, uint32_t id, uint8_t shape, const float pos[3],
                                const float dir[3], float yaw, const float sz[3], const uint8_t rgb[3],
                                uint8_t anchored, const char *mesh_uri, const char *tex_uri, hw_buf *out) {
	return build_dyn_part_spawn_named(st, id, shape, pos, dir, yaw, sz, rgb, anchored, anchored, 0.0f, mesh_uri,
	                                  tex_uri, NULL, NULL, NULL, out);
}

static int build_dyn_part_move(const rcc_rooms_state *st, uint32_t id, const float pos[3], const float dir[3],
                               float yaw, hw_buf *out) {
	if (!st || !st->template_has_cframe_prop || !out) return 0;
	uint8_t cf_id_le[2] = {(uint8_t)st->template_cframe_prop_id, (uint8_t)(st->template_cframe_prop_id >> 8)};
	int rc = put_u8(out, 0xba) | put_u8(out, 0xdd) | put_ref(out, id) | put_bytes(out, cf_id_le, 2) | put_u8(out, 1) |
	         put_f32(out, pos[0]) | put_f32(out, pos[1]) | put_f32(out, pos[2]) |
	         (dir ? put_dir_cframe_rot(out, dir, yaw) : put_yaw_cframe_rot(out, yaw)) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_dyn_parts_batch_destroy(const uint32_t *ids, size_t count, hw_buf *out) {
	if (!out || !ids || count == 0) return 0;
	// 0xb4 is ItemTypeBatchDelete: 0xb4 <u32 LE count> <ref_0>...
	int rc = put_u8(out, 0xba) | put_u8(out, 0xb4) | put_u32le(out, (uint32_t)count);
	for (size_t i = 0; i < count && rc == 0; i++) {
		rc |= put_ref(out, ids[i]);
	}
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_dyn_part_destroy(uint32_t id, hw_buf *out) {
	return build_dyn_parts_batch_destroy(&id, 1u, out);
}

static int put_part_prop_dd(hw_buf *out, const hw_rcc_schema *sc_all, int cid_part, uint32_t id, const char *prop_name,
                            uint8_t want_type, int *wrote, const float pos[3], float yaw, const float sz[3],
                            const uint8_t rgb[3], uint8_t bval, float fval, const char *sval, uint32_t eval) {
	int pi = hw_rcc_schema_prop_index(sc_all, cid_part, prop_name);
	if (pi < 0 || sc_all->classes[cid_part].props[pi].type != want_type) return 0;
	uint16_t pid = sc_all->classes[cid_part].props[pi].id;
	uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
	int rc = put_u8(out, 0xdd) | put_ref(out, id) | put_bytes(out, id_le, 2) | put_u8(out, 1u);
	if (want_type == 27u) {
		rc |= put_f32(out, pos[0]) | put_f32(out, pos[1]) | put_f32(out, pos[2]) | put_yaw_cframe_rot(out, yaw);
	} else if (want_type == 22u) {
		rc |= put_f32(out, sz[0]) | put_f32(out, sz[1]) | put_f32(out, sz[2]);
	} else if (want_type == 20u) {
		rc |= put_bytes(out, rgb, 3);
	} else if (want_type == 9u) {
		rc |= put_u8(out, bval ? 1u : 0u);
	} else if (want_type == 11u) {
		rc |= put_f32(out, fval);
	} else if (want_type == 7u) {
		rc |= put_varint(out, eval);
	} else if (want_type == 49u) {
		size_t slen = sval ? strlen(sval) : 0u;
		if (slen > 63u) slen = 63u;
		rc |= put_u8(out, (uint8_t)slen) | (slen ? put_bytes(out, sval, slen) : 0);
	}
	if (rc == 0 && wrote) (*wrote)++;
	return rc;
}

static int build_dyn_part_props_update(const rcc_rooms_state *st, uint32_t id, int upd_cf, const float pos[3],
                                       float yaw, int upd_sz, const float sz[3], int upd_rgb, const uint8_t rgb[3],
                                       int upd_anch, uint8_t anchored, int upd_col, uint8_t can_collide, int upd_trans,
                                       float transparency, int upd_name, const char *name, const char *class_name,
                                       int upd_mat, const char *material, int upd_shape, uint8_t shape, hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	const hw_rcc_schema *sc_all = &st->schema;
	int is_spawn = (class_name && class_name[0]) ? (strcmp(class_name, "SpawnLocation") == 0)
	                                             : (name && strcmp(name, "SpawnLocation") == 0);
	int is_wedge = (class_name && strcmp(class_name, "WedgePart") == 0);
	int cid_part = -1;
	if (is_spawn) {
		cid_part = hw_rcc_schema_class_id(sc_all, "SpawnLocation");
	} else if (is_wedge) {
		cid_part = hw_rcc_schema_class_id(sc_all, "WedgePart");
	}
	if (cid_part < 0) cid_part = hw_rcc_schema_class_id(sc_all, "Part");
	if (cid_part < 0) return 0;
	int wrote = 0;
	int rc = put_u8(out, 0xba);
	if (upd_cf && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "CFrame", 27u, &wrote, pos, yaw, NULL, NULL, 0u, 0.0f, NULL,
		                       0u);
	if (upd_sz && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "size", 22u, &wrote, NULL, 0.0f, sz, NULL, 0u, 0.0f, NULL,
		                       0u);
	if (upd_rgb && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "Color3uint8", 20u, &wrote, NULL, 0.0f, NULL, rgb, 0u, 0.0f,
		                       NULL, 0u);
	if (upd_anch && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "Anchored", 9u, &wrote, NULL, 0.0f, NULL, NULL, anchored,
		                       0.0f, NULL, 0u);
	if (upd_col && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "CanCollide", 9u, &wrote, NULL, 0.0f, NULL, NULL, can_collide,
		                       0.0f, NULL, 0u);
	if (upd_trans && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "Transparency", 11u, &wrote, NULL, 0.0f, NULL, NULL, 0u,
		                       transparency, NULL, 0u);
	if (upd_mat && material && material[0] && rc == 0) {
		uint32_t mat_tok = rcc_material_token(material);
		if (mat_tok != 0u) {
			rc |= put_part_prop_dd(out, sc_all, cid_part, id, "Material", 7u, &wrote, NULL, 0.0f, NULL, NULL, 0u, 0.0f,
			                       NULL, mat_tok);
		}
	}
	if (upd_shape && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "shape", 7u, &wrote, NULL, 0.0f, NULL, NULL, 0u, 0.0f, NULL,
		                       shape);
	if (upd_name && rc == 0)
		rc |= put_part_prop_dd(out, sc_all, cid_part, id, "Name", 49u, &wrote, NULL, 0.0f, NULL, NULL, 0u, 0.0f, name,
		                       0u);
	rc |= put_u8(out, 0x00);
	if (rc) return -1;
	return wrote > 0 ? 1 : 0;
}

static int build_sound_play_packet(const rcc_rooms_state *st, uint32_t sound_id, const char *audio_uri, float volume,
                                   hw_buf *out) {
	if (!st || !st->schema_loaded || !out || !audio_uri || !audio_uri[0]) return 0;
	const hw_rcc_schema *sc_all = &st->schema;
	int cid_snd = hw_rcc_schema_class_id(sc_all, "Sound");
	uint32_t svc_ws = find_svc_id(&st->template_svc, sc_all, "Workspace");
	if (cid_snd < 0 || !svc_ws) return 0;
	const hw_rcc_schema_class *sc = &sc_all->classes[cid_snd];
	uint8_t cls_le[2] = {(uint8_t)cid_snd, (uint8_t)(cid_snd >> 8)};
	int rc = put_u8(out, 0xba) | put_u8(out, 0xbf) | put_ref(out, sound_id) | put_bytes(out, cls_le, 2) |
	         put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc->props[pi].name;
		if (strcmp(pn, "AudioContent") == 0 && sc->props[pi].type == 61) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, audio_uri, strlen(audio_uri));
		} else if (strcmp(pn, "Looped") == 0 && sc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
		} else if (strcmp(pn, "PlayingReplicator") == 0 && sc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
		} else if (strcmp(pn, "Volume") == 0 && sc->props[pi].type == 11) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, volume);
		} else if (strcmp(pn, "Name") == 0 && sc->props[pi].type == 49) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 9u) | put_bytes(out, "ToolSound", 9u);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, svc_ws) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_explosion_spawn_packet(const rcc_rooms_state *st, uint32_t exp_id, const float pos[3],
                                        float blast_radius, hw_buf *out) {
	if (!st || !st->schema_loaded || !out || !pos) return 0;
	const hw_rcc_schema *sc_all = &st->schema;
	int cid_exp = hw_rcc_schema_class_id(sc_all, "Explosion");
	uint32_t svc_ws = find_svc_id(&st->template_svc, sc_all, "Workspace");
	if (cid_exp < 0 || !svc_ws) return 0;
	const hw_rcc_schema_class *sc = &sc_all->classes[cid_exp];
	uint8_t cls_le[2] = {(uint8_t)cid_exp, (uint8_t)(cid_exp >> 8)};
	int rc = put_u8(out, 0xba) | put_u8(out, 0xbf) | put_ref(out, exp_id) | put_bytes(out, cls_le, 2) |
	         put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc->props[pi].name;
		if (strcmp(pn, "BlastPressure") == 0 && sc->props[pi].type == 11) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 500000.0f);
		} else if (strcmp(pn, "BlastRadius") == 0 && sc->props[pi].type == 11) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, blast_radius);
		} else if (strcmp(pn, "Position") == 0 && sc->props[pi].type == 22) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, pos[0]) | put_f32(out, pos[1]) | put_f32(out, pos[2]);
		} else if (strcmp(pn, "Name") == 0 && sc->props[pi].type == 49) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 9u) | put_bytes(out, "Explosion", 9u);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, svc_ws) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_tool_grip_update(const rcc_rooms_state *st, uint32_t tool_id, int swung, hw_buf *out) {
	if (!st || !st->schema_loaded || !out || !tool_id) return 0;
	int cid_tool = hw_rcc_schema_class_id(&st->schema, "Tool");
	if (cid_tool < 0) return 0;
	const hw_rcc_schema_class *sc = &st->schema.classes[cid_tool];
	uint16_t grip_prop_id = 0;
	int found = 0;
	for (size_t pi = 0; pi < sc->prop_count; pi++) {
		if (strcmp(sc->props[pi].name, "Grip") == 0 && sc->props[pi].type == 27) {
			grip_prop_id = sc->props[pi].id;
			found = 1;
			break;
		}
	}
	if (!found) return 0;
	uint8_t id_le[2] = {(uint8_t)grip_prop_id, (uint8_t)(grip_prop_id >> 8)};
	// Official LinkedSword 125013769 Grips.Up vs Grips.Out (Right=(0,-1,0), Up=(-1,0,0), Back=(0,0,-1)).
	float gp_up[3] = {0.0f, 0.0f, -1.5f};
	float gp_swung[3] = {0.0f, 0.0f, -1.8f};
	float rot_upright[9] = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
	float rot_swung[9] = {0.0f, -1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f};
	const float *gp = swung ? gp_swung : gp_up;
	int rc = put_u8(out, 0xba) | put_u8(out, 0xdd) | put_ref(out, tool_id) | put_bytes(out, id_le, 2) |
	         put_u8(out, 1u) | put_f32(out, gp[0]) | put_f32(out, gp[1]) | put_f32(out, gp[2]) | put_u8(out, 0u) |
	         put_quat(out, swung ? rot_swung : rot_upright) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_peer_tool_spawn_packet(const rcc_rooms_state *st, uint32_t slot, uint8_t kind, uint8_t hand,
                                        hw_buf *out) {
	// Spawn a peer's equipped Tool + Handle (+ SpecialMesh) parented to the peer Character Model (base + 2u)
	// using reserved offsets 20..22 so other clients see the held tool alongside the raised right arm.
	if (!st || !st->schema_loaded || !out || kind == RCC_TOOL_NONE) return 0;
	int tool_cid = hw_rcc_schema_class_id(&st->schema, "Tool");
	int part_cid = hw_rcc_schema_class_id(&st->schema, "Part");
	if (tool_cid < 0) return 0;
	const hw_rcc_schema_class *tsc = &st->schema.classes[tool_cid];
	const hw_rcc_schema_class *psc = part_cid >= 0 ? &st->schema.classes[part_cid] : NULL;
	const char *tname = "Tool";
	const char *mesh_uri = "";
	const char *tex_uri = "";
	float mesh_scale[3] = {1.0f, 1.0f, 1.0f};
	float grip_pos[3] = {0.0f, 0.0f, -1.5f};
	float grip_rot[9] = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
	int has_grip_rot = 0;
	uint8_t handle_shape = 1u;
	uint8_t handle_rgb[3] = {163, 162, 165};
	float handle_sz[3] = {1.0f, 1.0f, 2.0f};
	switch (kind) {
	case RCC_TOOL_SWORD:
		tname = "Sword";
		mesh_uri = "http://www.roblox.com/asset/?id=12221720";
		tex_uri = "http://www.roblox.com/asset/?id=12224218";
		has_grip_rot = 1;
		handle_sz[0] = 1.0f;
		handle_sz[1] = 0.8f;
		handle_sz[2] = 4.0f;
		break;
	case RCC_TOOL_ROCKET:
		tname = "RocketLauncher";
		mesh_uri = "http://www.roblox.com/asset/?id=168894022";
		tex_uri = "http://www.roblox.com/asset/?id=168893936";
		mesh_scale[0] = 0.75f;
		mesh_scale[1] = 0.75f;
		mesh_scale[2] = 0.75f;
		grip_pos[0] = 0.05f;
		grip_pos[1] = -0.55f;
		grip_pos[2] = -0.70f;
		has_grip_rot = 0;
		handle_rgb[0] = 99;
		handle_rgb[1] = 95;
		handle_rgb[2] = 98;
		handle_sz[0] = 1.0f;
		handle_sz[1] = 1.0f;
		handle_sz[2] = 4.0f;
		break;
	case RCC_TOOL_SLINGSHOT:
		tname = "Slingshot";
		mesh_uri = "http://www.roblox.com/asset/?id=12221626";
		tex_uri = "";
		mesh_scale[0] = 0.5f;
		mesh_scale[1] = 0.5f;
		mesh_scale[2] = 0.5f;
		grip_pos[0] = 0.0f;
		grip_pos[1] = -0.7f;
		grip_pos[2] = 0.0f;
		has_grip_rot = 0;
		handle_rgb[0] = 105;
		handle_rgb[1] = 64;
		handle_rgb[2] = 40;
		handle_sz[0] = 2.0f;
		handle_sz[1] = 2.4f;
		handle_sz[2] = 1.0f;
		break;
	case RCC_TOOL_PAINTBALL:
		tname = "PaintballGun";
		mesh_uri = "http://www.roblox.com/asset/?id=998137795";
		tex_uri = "";
		mesh_scale[0] = 0.75f;
		mesh_scale[1] = 0.75f;
		mesh_scale[2] = 0.75f;
		grip_pos[0] = -0.4f;
		grip_pos[1] = -0.5f;
		grip_pos[2] = -0.07f;
		has_grip_rot = 0;
		handle_rgb[0] = 27;
		handle_rgb[1] = 42;
		handle_rgb[2] = 53;
		handle_sz[0] = 3.0f;
		handle_sz[1] = 2.0f;
		handle_sz[2] = 1.0f;
		break;
	case RCC_TOOL_TROWEL:
		tname = "Trowel";
		mesh_uri = "http://www.roblox.com/asset/?id=12221793";
		tex_uri = "http://www.roblox.com/asset/?id=12229499";
		mesh_scale[0] = 1.0f;
		mesh_scale[1] = 1.0f;
		mesh_scale[2] = 1.0f;
		grip_pos[0] = 0.0f;
		grip_pos[1] = -1.3f;
		grip_pos[2] = 0.0f;
		has_grip_rot = 0;
		handle_sz[0] = 1.0f;
		handle_sz[1] = 4.4f;
		handle_sz[2] = 1.0f;
		break;
	case RCC_TOOL_TIMEBOMB:
		tname = "Timebomb";
		mesh_uri = "http://www.roblox.com/asset/?id=11563093";
		tex_uri = "http://www.roblox.com/asset/?id=11563076";
		mesh_scale[0] = 0.8f;
		mesh_scale[1] = 0.8f;
		mesh_scale[2] = 0.8f;
		handle_shape = 0u;
		grip_pos[0] = 0.0f;
		grip_pos[1] = 0.0f;
		grip_pos[2] = 0.0f;
		has_grip_rot = 0;
		handle_rgb[0] = 27;
		handle_rgb[1] = 42;
		handle_rgb[2] = 53;
		handle_sz[0] = 1.6f;
		handle_sz[1] = 1.6f;
		handle_sz[2] = 1.6f;
		break;
	case RCC_TOOL_SUPERBALL:
		tname = "Superball";
		handle_shape = 0u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 255;
		handle_rgb[1] = 0;
		handle_rgb[2] = 0;
		handle_sz[0] = 2.0f;
		handle_sz[1] = 2.0f;
		handle_sz[2] = 2.0f;
		break;
	case RCC_TOOL_SNOWBALL:
		tname = "Snowball";
		handle_shape = 0u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 242;
		handle_rgb[1] = 243;
		handle_rgb[2] = 243;
		handle_sz[0] = 1.0f;
		handle_sz[1] = 1.0f;
		handle_sz[2] = 1.0f;
		break;
	case RCC_TOOL_SUPERJUMP:
		tname = "SuperJump";
		handle_shape = 1u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 13;
		handle_rgb[1] = 105;
		handle_rgb[2] = 172;
		handle_sz[0] = 1.0f;
		handle_sz[1] = 1.0f;
		handle_sz[2] = 1.5f;
		break;
	case RCC_TOOL_TELEPORT:
		tname = "Teleport";
		handle_shape = 1u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 107;
		handle_rgb[1] = 50;
		handle_rgb[2] = 124;
		handle_sz[0] = 0.8f;
		handle_sz[1] = 1.2f;
		handle_sz[2] = 0.8f;
		break;
	case RCC_TOOL_TORCH:
		tname = "Torch";
		handle_shape = 1u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 105;
		handle_rgb[1] = 64;
		handle_rgb[2] = 40;
		handle_sz[0] = 0.5f;
		handle_sz[1] = 2.6f;
		handle_sz[2] = 0.5f;
		break;
	case RCC_TOOL_SLED:
		tname = "WinterSled";
		handle_shape = 1u;
		grip_pos[2] = 0.0f;
		handle_rgb[0] = 196;
		handle_rgb[1] = 40;
		handle_rgb[2] = 28;
		handle_sz[0] = 1.8f;
		handle_sz[1] = 0.4f;
		handle_sz[2] = 3.2f;
		break;
	default:
		return 0;
	}
	uint32_t base = peer_base_id(slot);
	uint32_t tool_id = base + 20u;
	uint32_t char_id = base + 2u;
	uint32_t handle_id = base + 21u;
	uint32_t sm_id = base + 22u;
	uint8_t tcls_le[2] = {(uint8_t)tool_cid, (uint8_t)(tool_cid >> 8)};
	uint8_t pcls_le[2] = {(uint8_t)(part_cid >= 0 ? part_cid : 0), (uint8_t)(part_cid >= 0 ? (part_cid >> 8) : 0)};
	size_t tlen = strlen(tname);
	int rc = put_u8(out, 0xba) | put_u8(out, 0xbf) | put_ref(out, tool_id) | put_bytes(out, tcls_le, 2) |
	         put_u8(out, 0xff);
	for (size_t pi = 0; pi < tsc->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = tsc->props[pi].name;
		if (strcmp(pn, "CanBeDropped") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0);
		} else if (strcmp(pn, "Enabled") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1);
		} else if (strcmp(pn, "RequiresHandle") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, psc ? 1 : 0);
		} else if (strcmp(pn, "Grip") == 0 && tsc->props[pi].type == 27) {
			rc |= put_u8(out, (uint8_t)pi) | put_f32(out, grip_pos[0]) | put_f32(out, grip_pos[1]) |
			      put_f32(out, grip_pos[2]);
			if (has_grip_rot) {
				rc |= put_u8(out, 0) | put_quat(out, grip_rot);
			} else {
				rc |= put_u8(out, 2);
			}
		} else if (strcmp(pn, "Name") == 0 && tsc->props[pi].type == 49) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)tlen) | put_bytes(out, tname, tlen);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, char_id);
	if (psc) {
		rc |= put_u8(out, 0xbf) | put_ref(out, handle_id) | put_bytes(out, pcls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < psc->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = psc->props[pi].name;
			if (strcmp(pn, "shape") == 0 && psc->props[pi].type == 7) {
				rc |= put_u8(out, (uint8_t)pi) | put_varint(out, handle_shape);
			} else if (strcmp(pn, "Anchored") == 0 && psc->props[pi].type == 9) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
			} else if (strcmp(pn, "CanCollide") == 0 && psc->props[pi].type == 9) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
			} else if (strcmp(pn, "Color3uint8") == 0 && psc->props[pi].type == 20) {
				rc |= put_u8(out, (uint8_t)pi) | put_bytes(out, handle_rgb, 3);
			} else if (strcmp(pn, "size") == 0 && psc->props[pi].type == 22) {
				rc |= put_u8(out, (uint8_t)pi) | put_f32(out, handle_sz[0]) | put_f32(out, handle_sz[1]) |
				      put_f32(out, handle_sz[2]);
			} else if (strcmp(pn, "Name") == 0 && psc->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 6u) | put_bytes(out, "Handle", 6u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, tool_id);
		int sm_cid = mesh_uri[0] ? hw_rcc_schema_class_id(&st->schema, "SpecialMesh") : -1;
		if (sm_cid >= 0) {
			const hw_rcc_schema_class *smsc = &st->schema.classes[sm_cid];
			uint8_t smcls_le[2] = {(uint8_t)sm_cid, (uint8_t)(sm_cid >> 8)};
			rc |= put_u8(out, 0xbf) | put_ref(out, sm_id) | put_bytes(out, smcls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < smsc->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = smsc->props[pi].name;
				if (strcmp(pn, "MeshType") == 0 && smsc->props[pi].type == 7) {
					rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u);
				} else if (strcmp(pn, "MeshContent") == 0 && smsc->props[pi].type == 61) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1) | put_str(out, mesh_uri, strlen(mesh_uri));
				} else if (strcmp(pn, "TextureContent") == 0 && smsc->props[pi].type == 61 && tex_uri[0]) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1) | put_str(out, tex_uri, strlen(tex_uri));
				} else if (strcmp(pn, "Scale") == 0 && smsc->props[pi].type == 22) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, mesh_scale[0]) | put_f32(out, mesh_scale[1]) |
					      put_f32(out, mesh_scale[2]);
				} else if (strcmp(pn, "Name") == 0 && smsc->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "Mesh", 4u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, handle_id);
		}
		// Attach Handle to the peer's Right Arm (base + 7u) with a RightGrip Weld (base + 30u) so the tool
		// stays in the peer's hand instead of falling out of the world as an unwelded unanchored Part.
		int cid_weld = hw_rcc_schema_class_id(&st->schema, "Weld");
		if (cid_weld >= 0 && rc == 0) {
			static const float K_GRIP_C0_ROT[9] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f};
			const hw_rcc_schema_class *sc_wd = &st->schema.classes[cid_weld];
			uint32_t grip_id = base + 30u;
			const int left_hand = hand == HW_RCC_HAND_LEFT;
			uint32_t right_arm_id = base + (left_hand ? 6u : 7u); // the arm part of the holding hand
			uint8_t wdcls_le[2] = {(uint8_t)cid_weld, (uint8_t)(cid_weld >> 8)};
			rc |= put_u8(out, 0xbf) | put_ref(out, grip_id) | put_bytes(out, wdcls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_wd->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (strcmp(pn, "C0") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, HW_RCC_GRIP_C0_X) | put_f32(out, HW_RCC_GRIP_C0_Y) |
					      put_f32(out, HW_RCC_GRIP_C0_Z) | put_u8(out, 0u) | put_quat(out, K_GRIP_C0_ROT);
				} else if (strcmp(pn, "C1") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, grip_pos[0]) | put_f32(out, grip_pos[1]) |
					      put_f32(out, grip_pos[2]);
					if (has_grip_rot) {
						rc |= put_u8(out, 0u) | put_quat(out, grip_rot);
					} else {
						rc |= put_u8(out, 2u);
					}
				} else if (strcmp(pn, "Name") == 0 && sc_wd->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, left_hand ? 8u : 9u) |
					      put_bytes(out, left_hand ? "LeftGrip" : "RightGrip", left_hand ? 8u : 9u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, right_arm_id);
			for (size_t pi = 0; pi < sc_wd->prop_count && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part0") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, grip_id) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, right_arm_id);
				} else if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part1") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, grip_id) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, handle_id);
				}
			}
		}
	}
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static uint32_t room_alloc_dyn_locked(rcc_room *room, uint8_t kind, uint32_t owner_id, const float pos[3],
                                      const float vel[3], float yaw, uint64_t ttl_us);
static int player_cache_get_locked(const rcc_rooms_state *st, int64_t account_id, char uname[64], char dname[64],
                                   char host[128]);

static void room_play_sound(rcc_rooms_state *st, rcc_room *room, uint32_t owner_id, const char *audio_uri,
                            float volume) {
	if (!st || !room || !audio_uri || !audio_uri[0]) return;
	float zero[3] = {0.0f, 0.0f, 0.0f};
	pthread_mutex_lock(&st->mu);
	uint32_t sid = room_alloc_dyn_locked(room, RCC_TOOL_SOUND, owner_id, zero, zero, 0.0f, 2000000u);
	pthread_mutex_unlock(&st->mu);
	if (!sid) return;
	hw_buf pkt = {0};
	if (build_sound_play_packet(st, sid, audio_uri, volume, &pkt) > 0) {
		room_bcast_bulk(st, room, &pkt);
	}
	hw_buf_free(&pkt);
}

static void room_spawn_explosion(rcc_rooms_state *st, rcc_room *room, uint32_t owner_id, const float pos[3],
                                 float blast_radius) {
	if (!st || !room || !pos) return;
	float zero[3] = {0.0f, 0.0f, 0.0f};
	pthread_mutex_lock(&st->mu);
	uint32_t eid = room_alloc_dyn_locked(room, RCC_TOOL_EXPLOSION, owner_id, pos, zero, 0.0f, 1500000u);
	pthread_mutex_unlock(&st->mu);
	if (!eid) return;
	hw_buf pkt = {0};
	if (build_explosion_spawn_packet(st, eid, pos, blast_radius, &pkt) > 0) {
		room_bcast_bulk(st, room, &pkt);
	}
	hw_buf_free(&pkt);
	room_play_sound(st, room, owner_id, "http://www.roblox.com/asset/?id=12222084", 0.8f);
}

static int rd_varint_at(const uint8_t *buf, size_t len, size_t *pos, uint64_t *out) {
	uint64_t v = 0;
	unsigned shift = 0;
	while (*pos < len && shift < 64) {
		uint8_t b = buf[(*pos)++];
		v |= (uint64_t)(b & 0x7fu) << shift;
		if (!(b & 0x80u)) {
			*out = v;
			return 0;
		}
		shift += 7;
	}
	return -1;
}

static int rd_str_at(const uint8_t *buf, size_t len, size_t *pos, char *out, size_t cap) {
	uint64_t sl = 0;
	if (rd_varint_at(buf, len, pos, &sl) != 0 || *pos + sl > len) return -1;
	if (out && cap > 0) {
		size_t n = sl < cap - 1 ? (size_t)sl : cap - 1;
		if (n > 0) memcpy(out, buf + *pos, n);
		out[n] = '\0';
	}
	*pos += (size_t)sl;
	return 0;
}

static int rd_ref_at(const uint8_t *buf, size_t len, size_t *pos, uint32_t *out) {
	if (*pos >= len) return -1;
	uint8_t peer = buf[(*pos)++];
	if (peer == 0) {
		if (out) *out = 0;
		return 0;
	}
	if (*pos + 4 > len) return -1;
	uint32_t v = 0;
	if (rd_u32le_at(buf, len, *pos, &v) != 0) return -1;
	if (out) *out = v;
	*pos += 4;
	return 0;
}

static int build_tcs_chat_replicate_packet(uint32_t tcs_ref, uint16_t ev_id, const char *text, const char *metadata,
                                           const char *msg_id, const char *prefix_text, uint32_t chan_ref,
                                           uint32_t src_ref, int64_t ts_ms, hw_buf *out) {
	if (!out || !tcs_ref || !text) return 0;
	uint8_t ev_le[2] = {(uint8_t)ev_id, (uint8_t)(ev_id >> 8)};
	uint64_t zz_ts = ((uint64_t)ts_ms << 1) ^ (uint64_t)(ts_ms >> 63);
	int rc = put_u8(out, 0xba) | put_u8(out, 0xf6) | put_ref(out, tcs_ref) | put_bytes(out, ev_le, 2) |
	         put_str(out, text, strlen(text)) |
	         put_str(out, metadata ? metadata : "", metadata ? strlen(metadata) : 0) |
	         put_str(out, msg_id ? msg_id : "", msg_id ? strlen(msg_id) : 0) |
	         put_str(out, prefix_text ? prefix_text : "", prefix_text ? strlen(prefix_text) : 0) |
	         put_ref(out, chan_ref) | put_ref(out, src_ref) | put_varint(out, zz_ts) | put_varint(out, 2u) |
	         put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static size_t session_damage_peers_near(rcc_rooms_state *st, rcc_room *room, uint32_t attacker_id,
                                        const float center[3], float radius, float dmg) {
	if (!st || !room) return 0;
	float r2 = radius * radius;
	rcc_session *hits[RCC_PEER_MAX_BCAST];
	float new_hps[RCC_PEER_MAX_BCAST];
	size_t nhits = 0;
	uint64_t now_m = now_us(CLOCK_MONOTONIC);
	pthread_mutex_lock(&st->mu);
	for (uint32_t i = 0; i < room->max_players && nhits < RCC_PEER_MAX_BCAST; i++) {
		rcc_session *p = slab_at(&room->slab, i);
		if (!p || !p->ws || !p->peers_synced || p->id == attacker_id || !p->has_pos) continue;
		if (p->has_forcefield && now_m < p->forcefield_until_us) continue;
		float dx = p->last_pos[0] - center[0];
		float dy = p->last_pos[1] - center[1];
		float dz = p->last_pos[2] - center[2];
		if (dx * dx + dy * dy + dz * dz <= r2) {
			if (p->health <= 0.0f) p->health = 100.0f;
			p->health -= dmg;
			if (p->health < 0.0f) p->health = 0.0f;
			hits[nhits] = p;
			new_hps[nhits] = p->health;
			nhits++;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (nhits > 0 && st->template_has_humanoid && st->template_has_health_prop) {
		uint8_t hp_id_le[2] = {(uint8_t)st->template_health_prop_id, (uint8_t)(st->template_health_prop_id >> 8)};
		for (size_t i = 0; i < nhits; i++) {
			hw_buf pkt = {0};
			int rc = put_u8(&pkt, 0xba) | put_u8(&pkt, 0xdd) | put_ref(&pkt, st->template_humanoid_id) |
			         put_bytes(&pkt, hp_id_le, 2) | put_u8(&pkt, 1) | put_f32(&pkt, new_hps[i]) | put_u8(&pkt, 0x00);
			if (rc == 0) session_send_bulk(hits[i], &pkt);
			hw_buf_free(&pkt);
			// Mirror Health change onto the victim's peer Humanoid for other clients.
			rcc_session *others[RCC_PEER_MAX_BCAST];
			size_t n_others = 0;
			uint32_t vslot = 0;
			pthread_mutex_lock(&st->mu);
			vslot = hits[i]->player_slot;
			n_others = room_collect_other_sessions_locked(room, hits[i], others, RCC_PEER_MAX_BCAST);
			pthread_mutex_unlock(&st->mu);
			if (n_others > 0) {
				hw_buf php = {0};
				int prc = put_u8(&php, 0xba) | put_u8(&php, 0xdd) | put_ref(&php, peer_base_id(vslot) + 10u) |
				          put_bytes(&php, hp_id_le, 2) | put_u8(&php, 1) | put_f32(&php, new_hps[i]) |
				          put_u8(&php, 0x00);
				if (prc == 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &php);
				}
				hw_buf_free(&php);
			}
			if (new_hps[i] <= 0.0f) session_send_respawn(hits[i]);
		}
	}
	return nhits;
}

static uint32_t room_alloc_dyn_locked(rcc_room *room, uint8_t kind, uint32_t owner_id, const float pos[3],
                                      const float vel[3], float yaw, uint64_t ttl_us) {
	if (!room) return 0;
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (!room->dyn_parts[i].used) {
			uint32_t id = 0x60000000u + (++room->next_dyn_id & 0x0fffffffu);
			room->dyn_parts[i].used = 1;
			room->dyn_parts[i].id = id;
			room->dyn_parts[i].kind = kind;
			room->dyn_parts[i].owner_session_id = owner_id;
			room->dyn_parts[i].name[0] = '\0';
			room->dyn_parts[i].class_name[0] = '\0';
			memcpy(room->dyn_parts[i].pos, pos, 12);
			room->dyn_parts[i].size[0] = 0.0f;
			room->dyn_parts[i].size[1] = 0.0f;
			room->dyn_parts[i].size[2] = 0.0f;
			memcpy(room->dyn_parts[i].vel, vel, 12);
			room->dyn_parts[i].yaw = yaw;
			room->dyn_parts[i].transparency = 0.0f;
			snprintf(room->dyn_parts[i].material, sizeof(room->dyn_parts[i].material), "Plastic");
			room->dyn_parts[i].rgb[0] = 163u;
			room->dyn_parts[i].rgb[1] = 162u;
			room->dyn_parts[i].rgb[2] = 165u;
			room->dyn_parts[i].shape = 1u;
			room->dyn_parts[i].anchored = 1u;
			room->dyn_parts[i].can_collide = 1u;
			uint64_t now = now_us(CLOCK_MONOTONIC);
			room->dyn_parts[i].exp_us = (ttl_us == 0) ? UINT64_MAX : (now + ttl_us);
			room->dyn_parts[i].next_flash_us = now + 250000u;
			room->dyn_parts[i].flash_state = 0;
			return id;
		}
	}
	return 0;
}

static int rcc_tool_cd_slot(uint8_t kind) {
	if (kind >= 1u && kind <= 7u) return (int)(kind - 1u);
	if (kind >= 10u && kind <= 14u) return (int)(7u + (kind - 10u));
	return -1;
}

static void rcc_aim_to_angles(float aim_x, float aim_y, float *yaw_off_out, float *pitch_out) {
	float nx = aim_x / 127.0f;
	float ny = aim_y / 127.0f;
	if (nx < -1.0f) nx = -1.0f;
	if (nx > 1.0f) nx = 1.0f;
	if (ny < -1.0f) ny = -1.0f;
	if (ny > 1.0f) ny = 1.0f;
	// Perspective ray angle for Roblox's default 70 deg vertical FOV on a 16:9 viewport:
	//   tan(35 deg) = 0.7002f, tan(35 deg) * 16/9 = 1.2448f.
	if (yaw_off_out) *yaw_off_out = atanf(nx * 1.2448f);
	if (pitch_out) *pitch_out = atanf(ny * 0.7002f);
}

static void session_activate_tool(rcc_session *s, uint8_t kind, float aim_yaw_off, float aim_pitch) {
	if (!s || !s->st || !s->room || kind == RCC_TOOL_NONE) return;
	// Do not send server-side shoulder pose updates to the local session (s); let the local client
	// animate its own character so it never fights local Animate or triggers imitation warnings.
	uint64_t now_cd = now_us(CLOCK_MONOTONIC);
	int cd_slot = rcc_tool_cd_slot(kind);
	if (cd_slot >= 0 && now_cd < s->tool_cd_until_us[cd_slot]) return;
	static const uint64_t K_TOOL_CD_US[12] = {
	    250000u,  500000u, 3000000u, 500000u,  4000000u, 4000000u,
	    1000000u, 400000u, 1500000u, 1200000u, 600000u,  1000000u,
	};
	if (cd_slot >= 0 && K_TOOL_CD_US[cd_slot] > 0u) {
		s->tool_cd_until_us[cd_slot] = now_cd + K_TOOL_CD_US[cd_slot];
	}
	float pos[3] = {0.0f, 5.0f, 0.0f};
	float yaw = s->last_yaw;
	if (s->has_pos) {
		memcpy(pos, s->last_pos, sizeof(pos));
	} else if (s->room && (s->room->has_custom_spawn || s->room->place_tpl)) {
		room_spawn_base(s->room, pos);
	}
	float eff_yaw = yaw - aim_yaw_off;
	float cp = cosf(aim_pitch);
	float sp_dir = sinf(aim_pitch);
	float fx = -sinf(eff_yaw) * cp;
	float fz = -cosf(eff_yaw) * cp;
	if (kind == RCC_TOOL_SWORD) {
		uint64_t now_sw = now_us(CLOCK_MONOTONIC);
		int is_lunge = (s->last_sword_us != 0 && now_sw >= s->last_sword_us && now_sw - s->last_sword_us < 450000u);
		s->last_sword_us = now_sw;
		room_play_sound(
		    s->st, s->room, s->id,
		    is_lunge ? "http://www.roblox.com/asset/?id=12222200" : "http://www.roblox.com/asset/?id=12222216", 0.65f);
		uint32_t sw_tool = s->equipped_tool_id;
		if (!sw_tool) {
			for (uint8_t ti = 0; ti < s->tool_count; ti++) {
				if (s->tool_kinds[ti] == RCC_TOOL_SWORD) {
					sw_tool = s->tool_ids[ti];
					break;
				}
			}
		}
		if (sw_tool) {
			hw_buf gpkt = {0};
			if (build_tool_grip_update(s->st, sw_tool, 1, &gpkt) > 0) {
				session_send_bulk(s, &gpkt);
			}
			hw_buf_free(&gpkt);
			hw_buf local_arm_pkt = {0};
			if (build_local_right_shoulder_c0_update(s->st, is_lunge ? 0.55f : -1.15f, &local_arm_pkt) > 0) {
				session_send_bulk(s, &local_arm_pkt);
			}
			hw_buf_free(&local_arm_pkt);
			rcc_session *others[RCC_PEER_MAX_BCAST];
			size_t n_others = 0;
			uint32_t my_slot = 0;
			hw_rcc_arms swing_arms;
			memset(&swing_arms, 0, sizeof(swing_arms));
			pthread_mutex_lock(&s->st->mu);
			s->sword_swing_tool_id = sw_tool;
			s->sword_swing_until_us = now_sw + 220000u;
			float swing_ang = is_lunge ? 2.15f : 0.45f;
			hw_rcc_arms_set_target(&s->arms, HW_RCC_ARM_RIGHT, swing_ang, 0.35f);
			s->arms.shoulder[HW_RCC_ARM_RIGHT] = swing_ang;
			s->pos_dirty = 1;
			swing_arms = s->arms;
			my_slot = s->player_slot;
			if (s->peers_synced && s->room) {
				n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
			}
			pthread_mutex_unlock(&s->st->mu);
			if (n_others > 0) {
				hw_buf pgpkt = {0};
				if (build_tool_grip_update(s->st, peer_base_id(my_slot) + 20u, 1, &pgpkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &pgpkt);
				}
				hw_buf_free(&pgpkt);
				hw_buf sh_pkt = {0};
				if (build_peer_arms_pose(s->st, my_slot, &swing_arms, &sh_pkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &sh_pkt);
				}
				hw_buf_free(&sh_pkt);
			}
		}
		if (is_lunge && s->st->template_has_hrp && s->st->template_has_vel_prop) {
			hw_buf vpkt = {0};
			uint8_t vel_id_le[2] = {(uint8_t)s->st->template_vel_prop_id, (uint8_t)(s->st->template_vel_prop_id >> 8)};
			int vrc = put_u8(&vpkt, 0xba) | put_u8(&vpkt, 0xdd) | put_ref(&vpkt, s->st->template_hrp_id) |
			          put_bytes(&vpkt, vel_id_le, 2) | put_u8(&vpkt, 1) | put_f32(&vpkt, fx * 45.0f) |
			          put_f32(&vpkt, 22.0f) | put_f32(&vpkt, fz * 45.0f) | put_u8(&vpkt, 0x00);
			if (vrc == 0) session_send_bulk(s, &vpkt);
			hw_buf_free(&vpkt);
		}
		float hit_pos[3] = {pos[0] + fx * 3.5f, pos[1], pos[2] + fz * 3.5f};
		session_damage_peers_near(s->st, s->room, s->id, hit_pos, 6.0f, is_lunge ? 50.0f : 34.0f);
		return;
	}
	if (kind == RCC_TOOL_TROWEL) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=12221944", 0.55f);
		float rx = cosf(eff_yaw);
		float rz = -sinf(eff_yaw);
		float wall_dist = 6.0f + aim_pitch * 12.0f;
		if (wall_dist < 4.0f) wall_dist = 4.0f;
		if (wall_dist > 14.0f) wall_dist = 14.0f;
		static const float sz[3] = {4.0f, 2.0f, 1.0f};
		static const uint8_t brick_palette[10][3] = {
		    {196, 40, 28},  // Bright red
		    {13, 105, 172}, // Bright blue
		    {245, 205, 48}, // Bright yellow
		    {75, 151, 75},  // Bright green
		    {218, 133, 65}, // Bright orange
		    {107, 50, 124}, // Bright violet
		    {4, 175, 236},  // Cyan
		    {0, 255, 0},    // Lime green
		    {255, 255, 0},  // New Yeller
		    {255, 0, 191},  // Hot pink
		};
		float zero[3] = {0.0f, 0.0f, 0.0f};
		for (int row = 0; row < 3; row++) {
			float row_off = (row == 1) ? 1.5f : 0.0f;
			float by = pos[1] - 1.5f + (float)row * 2.0f;
			for (int bi = -1; bi <= 1; bi++) {
				float lat = (float)(bi * 4) + row_off;
				float bp[3] = {pos[0] + fx * wall_dist + rx * lat, by, pos[2] + fz * wall_dist + rz * lat};
				pthread_mutex_lock(&s->st->mu);
				uint32_t id = room_alloc_dyn_locked(s->room, kind, s->id, bp, zero, eff_yaw, 25000000u);
				pthread_mutex_unlock(&s->st->mu);
				if (id) {
					const uint8_t *rgb = brick_palette[(id + (uint32_t)(row * 3 + bi + 1) * 3u) % 10u];
					hw_buf pkt = {0};
					if (build_dyn_part_spawn(s->st, id, 1u, bp, NULL, eff_yaw, sz, rgb, 1u, NULL, NULL, &pkt) > 0)
						room_bcast_bulk(s->st, s->room, &pkt);
					hw_buf_free(&pkt);
				}
			}
		}
		return;
	}
	if (kind == RCC_TOOL_TIMEBOMB) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=11565378", 0.6f);
		static const float sz[3] = {2.0f, 2.0f, 2.0f};
		static const uint8_t rgb[3] = {27, 42, 53};
		float zero[3] = {0.0f, 0.0f, 0.0f};
		float bp[3] = {pos[0] + fx * 2.0f, pos[1] - 1.5f, pos[2] + fz * 2.0f};
		pthread_mutex_lock(&s->st->mu);
		uint32_t id = room_alloc_dyn_locked(s->room, kind, s->id, bp, zero, 0.0f, 3000000u);
		pthread_mutex_unlock(&s->st->mu);
		if (id) {
			hw_buf pkt = {0};
			if (build_dyn_part_spawn(s->st, id, 0u, bp, NULL, 0.0f, sz, rgb, 1u,
			                         "http://www.roblox.com/asset/?id=11563093",
			                         "http://www.roblox.com/asset/?id=11563076", &pkt) > 0)
				room_bcast_bulk(s->st, s->room, &pkt);
			hw_buf_free(&pkt);
		}
		return;
	}
	if (kind == RCC_TOOL_SUPERJUMP) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=12222200", 0.55f);
		if (s->st->template_has_hrp && s->st->template_has_vel_prop) {
			hw_buf vpkt = {0};
			uint8_t vel_id_le[2] = {(uint8_t)s->st->template_vel_prop_id, (uint8_t)(s->st->template_vel_prop_id >> 8)};
			int vrc = put_u8(&vpkt, 0xba) | put_u8(&vpkt, 0xdd) | put_ref(&vpkt, s->st->template_hrp_id) |
			          put_bytes(&vpkt, vel_id_le, 2) | put_u8(&vpkt, 1) | put_f32(&vpkt, fx * 18.0f) |
			          put_f32(&vpkt, 85.0f) | put_f32(&vpkt, fz * 18.0f) | put_u8(&vpkt, 0x00);
			if (vrc == 0) session_send_bulk(s, &vpkt);
			hw_buf_free(&vpkt);
		} else {
			HW_INFO("rcc", "#%u SuperJump activate skipped velocity impulse (template HRP/vel prop unavailable)",
			        s->id);
		}
		return;
	}
	if (kind == RCC_TOOL_SLED) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=12221944", 0.5f);
		if (s->st->template_has_hrp && s->st->template_has_vel_prop) {
			hw_buf vpkt = {0};
			uint8_t vel_id_le[2] = {(uint8_t)s->st->template_vel_prop_id, (uint8_t)(s->st->template_vel_prop_id >> 8)};
			int vrc = put_u8(&vpkt, 0xba) | put_u8(&vpkt, 0xdd) | put_ref(&vpkt, s->st->template_hrp_id) |
			          put_bytes(&vpkt, vel_id_le, 2) | put_u8(&vpkt, 1) | put_f32(&vpkt, fx * 55.0f) |
			          put_f32(&vpkt, 6.0f) | put_f32(&vpkt, fz * 55.0f) | put_u8(&vpkt, 0x00);
			if (vrc == 0) session_send_bulk(s, &vpkt);
			hw_buf_free(&vpkt);
			HW_INFO("rcc", "#%u WinterSled forward impulse applied (custom sled Lua physics runs client-side)", s->id);
		} else {
			HW_INFO("rcc", "#%u WinterSled requires client-side Lua physics; no template HRP/vel prop", s->id);
		}
		return;
	}
	if (kind == RCC_TOOL_TELEPORT) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=12222170", 0.55f);
		float tp_pos[3] = {pos[0] + fx * 24.0f, pos[1] + 2.0f, pos[2] + fz * 24.0f};
		pthread_mutex_lock(&s->st->mu);
		memcpy(s->last_pos, tp_pos, sizeof(s->last_pos));
		s->has_pos = 1;
		s->pos_dirty = 1;
		rcc_session *others[RCC_PEER_MAX_BCAST];
		size_t n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
		uint32_t my_slot = s->player_slot;
		float my_walk = s->walk_phase;
		hw_rcc_arms my_arms = s->arms;
		pthread_mutex_unlock(&s->st->mu);
		session_send_spawn_cframe(s, tp_pos);
		if (n_others > 0) {
			hw_buf cf_pkt = {0};
			if (build_peer_cframe_packet(s->st, my_slot, tp_pos, yaw, my_walk, &my_arms, &cf_pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &cf_pkt);
			}
			hw_buf_free(&cf_pkt);
		}
		return;
	}
	if (kind == RCC_TOOL_TORCH) {
		room_play_sound(s->st, s->room, s->id, "http://www.roblox.com/asset/?id=12221944", 0.4f);
		static const float sz[3] = {0.9f, 0.9f, 0.9f};
		static const uint8_t rgb[3] = {255u, 160u, 40u};
		float zero[3] = {0.0f, 0.0f, 0.0f};
		float fp[3] = {pos[0] + fx * 2.2f, pos[1] + 1.4f, pos[2] + fz * 2.2f};
		pthread_mutex_lock(&s->st->mu);
		uint32_t id = room_alloc_dyn_locked(s->room, kind, s->id, fp, zero, 0.0f, 1500000u);
		pthread_mutex_unlock(&s->st->mu);
		if (id) {
			hw_buf pkt = {0};
			if (build_dyn_part_spawn(s->st, id, 0u, fp, NULL, 0.0f, sz, rgb, 1u, NULL, NULL, &pkt) > 0) {
				room_bcast_bulk(s->st, s->room, &pkt);
			}
			hw_buf_free(&pkt);
		}
		HW_INFO("rcc", "#%u Torch flame puff spawned (dynamic PointLight/flicker Lua runs client-side)", s->id);
		return;
	}
	// Projectile tools: distinct sounds, real 3D meshes, colors, arcs, and full 3D orientation.
	const char *snd = "http://www.roblox.com/asset/?id=12222095";
	const char *proj_mesh = "http://www.roblox.com/asset/?id=168893996";
	const char *proj_tex = "http://www.roblox.com/asset/?id=168893936";
	float speed = 2.5f;
	float vy = sp_dir * speed;
	uint8_t shape = 1u;
	float sz[3] = {1.2f, 1.2f, 4.0f};
	uint8_t rgb[3] = {196u, 40u, 28u};
	float proj_yaw = eff_yaw;
	if (kind == RCC_TOOL_SLINGSHOT) {
		snd = "http://www.roblox.com/asset/?id=12222170";
		proj_mesh = NULL;
		proj_tex = NULL;
		speed = 3.2f;
		vy = sp_dir * speed + 0.55f;
		shape = 0u;
		sz[0] = 0.6f;
		sz[1] = 0.6f;
		sz[2] = 0.6f;
		rgb[0] = 163u;
		rgb[1] = 162u;
		rgb[2] = 165u;
		proj_yaw = 0.0f;
	} else if (kind == RCC_TOOL_SUPERBALL) {
		snd = "http://www.roblox.com/asset/?id=12222124";
		proj_mesh = NULL;
		proj_tex = NULL;
		speed = 3.0f;
		vy = sp_dir * speed + 0.65f;
		shape = 0u;
		sz[0] = 1.6f;
		sz[1] = 1.6f;
		sz[2] = 1.6f;
		rgb[0] = 196u;
		rgb[1] = 40u;
		rgb[2] = 28u;
		proj_yaw = 0.0f;
	} else if (kind == RCC_TOOL_PAINTBALL) {
		snd = "http://www.roblox.com/asset/?id=12222054";
		proj_mesh = NULL;
		proj_tex = NULL;
		speed = 3.6f;
		vy = sp_dir * speed + 0.35f;
		shape = 0u;
		sz[0] = 0.7f;
		sz[1] = 0.7f;
		sz[2] = 0.7f;
		rgb[0] = 255u;
		rgb[1] = 89u;
		rgb[2] = 89u;
		proj_yaw = 0.0f;
	} else if (kind == RCC_TOOL_SNOWBALL) {
		snd = "http://www.roblox.com/asset/?id=12222170";
		proj_mesh = NULL;
		proj_tex = NULL;
		speed = 3.0f;
		vy = sp_dir * speed + 0.55f;
		shape = 0u;
		sz[0] = 0.75f;
		sz[1] = 0.75f;
		sz[2] = 0.75f;
		rgb[0] = 242u;
		rgb[1] = 243u;
		rgb[2] = 243u;
		proj_yaw = 0.0f;
	}
	room_play_sound(s->st, s->room, s->id, snd, 0.6f);
	float vel[3] = {fx * speed, vy, fz * speed};
	float sp[3] = {pos[0] + fx * 3.0f, pos[1] + 0.5f + sp_dir * 1.5f, pos[2] + fz * 3.0f};
	pthread_mutex_lock(&s->st->mu);
	uint32_t id = room_alloc_dyn_locked(s->room, kind, s->id, sp, vel, proj_yaw, 3000000u);
	pthread_mutex_unlock(&s->st->mu);
	if (id) {
		hw_buf pkt = {0};
		if (build_dyn_part_spawn(s->st, id, shape, sp, (kind == RCC_TOOL_ROCKET) ? vel : NULL, proj_yaw, sz, rgb, 1u,
		                         proj_mesh, proj_tex, &pkt) > 0)
			room_bcast_bulk(s->st, s->room, &pkt);
		hw_buf_free(&pkt);
	}
}

int hw_rcc_tool_dd_classify(int has_parent_prop, uint16_t parent_prop_id, uint16_t prop_id, uint8_t val_flag,
                            uint32_t new_parent, uint32_t backpack_id) {
	// Only treat Tool.Parent property writes as equip/unequip; unrelated properties such as 0x2851 (10321)
	// with val_flag == 0x00 previously triggered bogus unequips 330-533ms after equipping.
	if (!has_parent_prop || prop_id != parent_prop_id) return 0;
	if (val_flag == 0x00) return 1;
	if (val_flag != 0x01) return 0;
	if (new_parent == backpack_id || new_parent == 0u) return 1;
	return 2;
}

// Record the pose the server just learned for a player in its snapshot ring and in the raw-stream
// statistics. A teleport (void respawn) restarts the ring so it is never interpolated across.
static void session_motion_push(rcc_session *s, uint64_t now_m, int teleport) {
	if (!teleport && s->motion.count > 0) {
		// A jump beyond the teleport distance (the first move after join, a server respawn) restarts the
		// ring; it is not motion, so it is neither a raw speed sample nor a sent step.
		const hw_rcc_motion_snap *last = &s->motion.s[(s->motion.head + HW_RCC_MOTION_RING - 1u) % HW_RCC_MOTION_RING];
		float tx = s->last_pos[0] - last->pos[0], ty = s->last_pos[1] - last->pos[1],
		      tz = s->last_pos[2] - last->pos[2];
		if (sqrtf(tx * tx + ty * ty + tz * tz) > HW_RCC_MOTION_TELEPORT_DIST) teleport = 1;
	}
	if (teleport) {
		hw_rcc_motion_reset(&s->motion);
		s->mstat.has_last = 0;
	} else if (s->motion.count > 0) {
		const hw_rcc_motion_snap *prev = &s->motion.s[(s->motion.head + HW_RCC_MOTION_RING - 1u) % HW_RCC_MOTION_RING];
		if (now_m > prev->t_us + 5000u) {
			float dx = s->last_pos[0] - prev->pos[0], dy = s->last_pos[1] - prev->pos[1],
			      dz = s->last_pos[2] - prev->pos[2];
			float step = sqrtf(dx * dx + dy * dy + dz * dz);
			float speed = step / ((float)(now_m - prev->t_us) * 1e-6f);
			s->mstat.raw_n++;
			if (step > s->mstat.raw_max_step) s->mstat.raw_max_step = step;
			if (speed > s->mstat.raw_max_speed) s->mstat.raw_max_speed = speed;
			if (step > RCC_MOTION_JUMP_STUDS) s->mstat.raw_jumps++;
		}
	}
	(void)hw_rcc_motion_push(&s->motion, now_m, s->last_pos, s->last_yaw);
}

// Measure what the tick is about to send: step and speed against the previous sent pose, and how far
// the sampled velocity is from the position delta actually sent (the velocity-versus-delta error).
static void session_motion_note_sent(rcc_session *s, uint64_t now_m, const float pos[3],
                                     const hw_rcc_motion_sample *smp) {
	rcc_motion_stats *m = &s->mstat;
	if (smp->state == HW_RCC_MOTION_EXTRAP) m->extrap_n++;
	if (m->has_last && now_m > m->last_sent_us) {
		float dt = (float)(now_m - m->last_sent_us) * 1e-6f;
		float dx = pos[0] - m->last_sent[0], dy = pos[1] - m->last_sent[1], dz = pos[2] - m->last_sent[2];
		float step = sqrtf(dx * dx + dy * dy + dz * dz);
		float speed = step / dt;
		float ex = dx - smp->vel[0] * dt, ey = dy - smp->vel[1] * dt, ez = dz - smp->vel[2] * dt;
		float err = sqrtf(ex * ex + ey * ey + ez * ez);
		m->sent_n++;
		if (step > m->sent_max_step) m->sent_max_step = step;
		if (speed > m->sent_max_speed) m->sent_max_speed = speed;
		if (err > m->max_vel_err) m->max_vel_err = err;
		if (step > RCC_MOTION_JUMP_STUDS) m->sent_jumps++;
		float dyaw = fabsf(hw_rcc_wrap_pi(smp->yaw - m->last_sent_yaw)) * (180.0f / 3.14159265f);
		if (dyaw > RCC_MOTION_JUMP_DEG) m->sent_yaw_jumps++;
	}
	memcpy(m->last_sent, pos, sizeof(m->last_sent));
	m->last_sent_yaw = smp->yaw;
	m->last_sent_us = now_m;
	m->has_last = 1;
}

// Rx(angle) * rest, both 3x3 row-major.
static void rot_x_times(float angle, const float rest[9], float out[9]) {
	float c = cosf(angle), sn = sinf(angle);
	for (int col = 0; col < 3; col++) {
		out[col] = rest[col];
		out[3 + col] = c * rest[3 + col] - sn * rest[6 + col];
		out[6 + col] = sn * rest[3 + col] + c * rest[6 + col];
	}
}

// Drive both R6 shoulder Motor6Ds (Left Shoulder base + 26u, Right Shoulder base + 27u) from the
// session's arm state. C0 carries Rx(shoulder angle) * C0_REST about the shoulder pivot; C1 keeps its
// rest frame so Part1 = Part0 * C0 * C1^-1. The angles are the slewed ones, so a stream of these
// packets while an arm moves is a continuous swing. R6 has no elbow joint, so the elbow angle stays in
// the state (and the debug JSON) and is applied only when the rig has an elbow Motor6D.
static int build_peer_arms_pose(const rcc_rooms_state *st, uint32_t slot, const hw_rcc_arms *arms, hw_buf *out) {
	if (!st || !st->schema_loaded || !out || !arms) return 0;
	uint16_t c0_prop_id = st->template_motor_c0_prop_id;
	uint16_t c1_prop_id = 0;
	int cid_m6d = hw_rcc_schema_class_id(&st->schema, "Motor6D");
	if (cid_m6d >= 0) {
		const hw_rcc_schema_class *sc_m6 = &st->schema.classes[cid_m6d];
		for (size_t pi = 0; pi < sc_m6->prop_count; pi++) {
			if (sc_m6->props[pi].type != 27) continue;
			if (c0_prop_id == 0 && strcmp(sc_m6->props[pi].name, "C0") == 0) {
				c0_prop_id = (uint16_t)sc_m6->props[pi].id;
			} else if (strcmp(sc_m6->props[pi].name, "C1") == 0) {
				c1_prop_id = (uint16_t)sc_m6->props[pi].id;
			}
		}
	}
	if (c0_prop_id == 0) return 0;
	static const float REST[2][9] = {
	    {0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f}, // Left Shoulder C0 and C1 rest
	    {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f}, // Right Shoulder C0 and C1 rest
	};
	static const float C0_POS[2][3] = {{-1.0f, 0.5f, 0.0f}, {1.0f, 0.5f, 0.0f}};
	static const float C1_POS[2][3] = {{0.5f, 0.5f, 0.0f}, {-0.5f, 0.5f, 0.0f}};
	uint8_t c0_le[2] = {(uint8_t)c0_prop_id, (uint8_t)(c0_prop_id >> 8)};
	int rc = put_u8(out, 0xba);
	for (unsigned side = 0; side < 2u; side++) {
		float rot[9];
		rot_x_times(arms->shoulder[side], REST[side], rot);
		uint32_t jid = peer_base_id(slot) + 26u + side;
		rc |= put_u8(out, 0xdd) | put_ref(out, jid) | put_bytes(out, c0_le, 2) | put_u8(out, 1u) |
		      put_f32(out, C0_POS[side][0]) | put_f32(out, C0_POS[side][1]) | put_f32(out, C0_POS[side][2]) |
		      put_u8(out, 0u) | put_quat(out, rot);
		if (c1_prop_id != 0) {
			uint8_t c1_le[2] = {(uint8_t)c1_prop_id, (uint8_t)(c1_prop_id >> 8)};
			rc |= put_u8(out, 0xdd) | put_ref(out, jid) | put_bytes(out, c1_le, 2) | put_u8(out, 1u) |
			      put_f32(out, C1_POS[side][0]) | put_f32(out, C1_POS[side][1]) | put_f32(out, C1_POS[side][2]) |
			      put_u8(out, 0u) | put_quat(out, REST[side]);
		}
	}
	rc |= put_u8(out, 0x00);
	return rc == 0 ? 1 : -1;
}

static int build_local_right_shoulder_c0_update(const rcc_rooms_state *st, float delta_rad, hw_buf *out) {
	if (!st || !st->schema_loaded || !out || !st->template_has_right_shoulder || !st->template_right_shoulder_id ||
	    !st->template_motor_c0_prop_id) {
		return 0;
	}
	static const float REST_RIGHT[9] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f};
	static const float C0_POS[3] = {1.0f, 0.5f, 0.0f};
	float rot[9];
	rot_x_times(delta_rad, REST_RIGHT, rot);
	uint8_t c0_le[2] = {(uint8_t)st->template_motor_c0_prop_id, (uint8_t)(st->template_motor_c0_prop_id >> 8)};
	int rc = put_u8(out, 0xba) | put_u8(out, 0xdd) | put_ref(out, st->template_right_shoulder_id) |
	         put_bytes(out, c0_le, 2) | put_u8(out, 1u) | put_f32(out, C0_POS[0]) | put_f32(out, C0_POS[1]) |
	         put_f32(out, C0_POS[2]) | put_u8(out, 0u) | put_quat(out, rot) | put_u8(out, 0x00);
	return rc == 0 ? 1 : -1;
}

static void session_set_equipped_tool(rcc_session *s, uint32_t oid, uint8_t kind, int equipped) {
	if (!s || !s->st || !s->ws) return;
	int is_guest = (s->account_id < 0) ? 1 : 0;
	HW_INFO("rcc", "#%u tool equip=%d oid=%u kind=%u", s->id, equipped, oid, (unsigned)kind);
	rcc_session *others[RCC_PEER_MAX_BCAST];
	size_t n_others = 0;
	uint32_t my_slot = 0;
	float my_pos[3] = {0.0f, 5.0f, 0.0f};
	float my_yaw = 0.0f;
	float my_walk = 0.0f;
	uint8_t prev_kind = s->equipped_tool_kind;
	hw_rcc_arms my_arms;
	memset(&my_arms, 0, sizeof(my_arms));
	if (!equipped) {
		if (oid == 0 || s->equipped_tool_id == oid) {
			if (s->equipped_tool_id != 0 || s->equipped_tool_kind != RCC_TOOL_NONE) {
				s->last_tool_switch_us = now_us(CLOCK_MONOTONIC);
			}
			s->equipped_tool_id = 0;
			s->equipped_tool_kind = RCC_TOOL_NONE;
			// Keep shoulder pose updates strictly peer-only so the server never poses the local player's rig.
			(void)is_guest;
			pthread_mutex_lock(&s->st->mu);
			hw_rcc_arms_set_hold(&s->arms, 0, s->arms.hand);
			s->pos_dirty = 1;
			pthread_mutex_unlock(&s->st->mu);
			if (s->room && s->peers_synced) {
				pthread_mutex_lock(&s->st->mu);
				my_slot = s->player_slot;
				my_arms = s->arms;
				if (s->has_pos) memcpy(my_pos, s->last_pos, sizeof(my_pos));
				my_yaw = s->last_yaw;
				my_walk = s->walk_phase;
				n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
				pthread_mutex_unlock(&s->st->mu);
				if (n_others > 0) {
					hw_buf dg_pkt = {0};
					if (build_dyn_part_destroy(peer_base_id(my_slot) + 30u, &dg_pkt) > 0) {
						for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &dg_pkt);
					}
					hw_buf_free(&dg_pkt);
					hw_buf dt_pkt = {0};
					if (build_dyn_part_destroy(peer_base_id(my_slot) + 20u, &dt_pkt) > 0) {
						for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &dt_pkt);
					}
					hw_buf_free(&dt_pkt);
					hw_buf cf_pkt = {0};
					if (build_peer_cframe_packet(s->st, my_slot, my_pos, my_yaw, my_walk, &my_arms, &cf_pkt) > 0) {
						for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &cf_pkt);
					}
					hw_buf_free(&cf_pkt);
				}
			}
		}
		return;
	}
	if (s->equipped_tool_id != oid || s->equipped_tool_kind != kind) {
		s->last_tool_switch_us = now_us(CLOCK_MONOTONIC);
	}
	s->equipped_tool_id = oid;
	s->equipped_tool_kind = kind;
	// Keep shoulder pose updates strictly peer-only so the server never poses the local player's rig.
	(void)is_guest;
	pthread_mutex_lock(&s->st->mu);
	hw_rcc_arms_set_hold(&s->arms, 1, s->arms.hand);
	s->pos_dirty = 1;
	pthread_mutex_unlock(&s->st->mu);
	if (s->room && s->peers_synced) {
		pthread_mutex_lock(&s->st->mu);
		my_slot = s->player_slot;
		my_arms = s->arms;
		if (s->has_pos) memcpy(my_pos, s->last_pos, sizeof(my_pos));
		my_yaw = s->last_yaw;
		my_walk = s->walk_phase;
		n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
		pthread_mutex_unlock(&s->st->mu);
		if (n_others > 0) {
			uint32_t peer_tool_id = peer_base_id(my_slot) + 20u;
			if (prev_kind != RCC_TOOL_NONE) {
				hw_buf dg_pkt = {0};
				if (build_dyn_part_destroy(peer_base_id(my_slot) + 30u, &dg_pkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &dg_pkt);
				}
				hw_buf_free(&dg_pkt);
				hw_buf dt_pkt = {0};
				if (build_dyn_part_destroy(peer_tool_id, &dt_pkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &dt_pkt);
				}
				hw_buf_free(&dt_pkt);
			}
			hw_buf pt_pkt = {0};
			if (build_peer_tool_spawn_packet(s->st, my_slot, kind, my_arms.hand, &pt_pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &pt_pkt);
			}
			hw_buf_free(&pt_pkt);
			if (kind == RCC_TOOL_SWORD) {
				hw_buf gp_pkt = {0};
				if (build_tool_grip_update(s->st, peer_tool_id, 0, &gp_pkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &gp_pkt);
				}
				hw_buf_free(&gp_pkt);
			}
			hw_buf cf_pkt = {0};
			if (build_peer_cframe_packet(s->st, my_slot, my_pos, my_yaw, my_walk, &my_arms, &cf_pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &cf_pkt);
			}
			hw_buf_free(&cf_pkt);
		}
	}
}

static int skip_varint_bounded(const uint8_t *buf, size_t len, size_t *pos) {
	size_t steps = 0;
	while (*pos < len && steps < 10 && (buf[*pos] & 0x80u)) {
		(*pos)++;
		steps++;
	}
	if (*pos >= len || steps >= 10) return -1;
	(*pos)++;
	return 0;
}

static int skip_schema_f6_args(const uint8_t *buf, size_t len, size_t *pos, int is_anim, uint16_t ev_id) {
	// Schema-typed 0xf6 event argument lengths verified against Roblox 0.745 schema.json and live TX capture.
	// Returns 0 on exact boundary advance, -1 on unknown/truncated event (caller stops cleanly).
	if (is_anim) {
		switch (ev_id) {
		case 278u: // AnimationPlayed [ref]
		case 279u: // AnimationPlayedCoreScript [ref]
		case 280u: // AnimationStreamTrackPlayed [ref]
		case 284u: // StreamSyncRequest [ref]
			return rd_ref_at(buf, len, pos, NULL);
		case 283u: // OnStreamingUpdated2 [flags:1B, f32, f32, enum(varint), bool:1B, zigzag(varint)]
			if (*pos + 9 > len) return -1;
			(*pos) += 1 + 4 + 4;
			if (skip_varint_bounded(buf, len, pos) != 0) return -1;
			if (*pos + 1 > len) return -1;
			(*pos) += 1;
			return skip_varint_bounded(buf, len, pos);
		default:
			return -1;
		}
	}
	switch (ev_id) {
	case 2770u: // Humanoid.AnimationPlayed [ref]
	case 2790u: // Humanoid.ServerEquipTool [ref]
		return rd_ref_at(buf, len, pos, NULL);
	case 2786u: // Humanoid.Running [f32]
		if (*pos + 4 > len) return -1;
		(*pos) += 4;
		return 0;
	case 2792u: // Humanoid.StateChanged [enum, enum]
		if (skip_varint_bounded(buf, len, pos) != 0) return -1;
		return skip_varint_bounded(buf, len, pos);
	case 6067u: // Tool.Activated (0 args)
		return 0;
	case 5931u: // TextChatService.ClientToServerMessageReplicateSignalV2
	case 5932u: // TextChatService.ClientToServerMessageReplicateSignalV3
	case 5933u: // TextChatService.ClientToServerMessageReplicateSignalV4
	case 1334u: // Chat.Chatted
		return 0;
	default:
		return -1;
	}
}

int hw_rcc_build_anim_relay(const uint8_t *body, size_t len, uint32_t src_hum_id, uint32_t dst_hum_id,
                            uint32_t src_anim_id, uint32_t dst_anim_id, uint8_t *out, size_t out_cap) {
	if (!body || len < 2 || body[0] != 0xba || src_hum_id == 0 || dst_hum_id == 0 || !out) return 0;
	if (out_cap < 2) return -1;
	size_t wp = 0;
	out[wp++] = 0xba;
	int matched = 0;
	size_t pos = 1;
	while (pos < len) {
		uint8_t op = body[pos];
		if (op == 0x00) break;
		if (op == 0xdd) {
			size_t cp = pos + 1;
			uint32_t tid = 0;
			if (rd_ref_at(body, len, &cp, &tid) != 0) break;
			if (cp + 2 > len) break;
			uint16_t pid = (uint16_t)((uint16_t)body[cp] | ((uint16_t)body[cp + 1] << 8));
			size_t val_start = cp + 2;
			size_t val_end = val_start;
			if (pid == 0x0f04u) {
				// Live Roblox 0.745 wire: MoveDirectionInternal (0x0f04) is 12 bytes directly (no 0x01 vflag).
				if (val_start + 12 > len) break;
				val_end = val_start + 12;
			} else if (pid == 0x0f07u) {
				// Live Roblox 0.745 wire: NetworkHumanoidState (0x0f07) is 2 bytes directly (0x00 <state>).
				if (val_start + 2 > len) break;
				val_end = val_start + 2;
			} else {
				break;
			}
			if (tid == src_hum_id) {
				hw_buf ref_buf = {0};
				if (put_ref(&ref_buf, dst_hum_id) != 0) {
					hw_buf_free(&ref_buf);
					return -1;
				}
				size_t rlen = hw_buf_avail(&ref_buf);
				size_t tail_len = val_end - cp;
				if (wp + 1 + rlen + tail_len + 1 > out_cap) {
					hw_buf_free(&ref_buf);
					return -1;
				}
				out[wp++] = 0xdd;
				memcpy(out + wp, hw_buf_head(&ref_buf), rlen);
				wp += rlen;
				memcpy(out + wp, body + cp, tail_len);
				wp += tail_len;
				hw_buf_free(&ref_buf);
				matched++;
			}
			pos = val_end;
		} else if (op == 0xf6) {
			size_t cp = pos + 1;
			uint32_t tid = 0;
			if (rd_ref_at(body, len, &cp, &tid) != 0) break;
			if (cp + 2 > len) break;
			uint16_t ev_id = (uint16_t)((uint16_t)body[cp] | ((uint16_t)body[cp + 1] << 8));
			size_t arg_pos = cp + 2;
			int is_anim = (src_anim_id != 0 && tid == src_anim_id);
			int is_hum = (tid == src_hum_id);
			if (!is_anim && !is_hum) break;
			if (skip_schema_f6_args(body, len, &arg_pos, is_anim, ev_id) != 0) break;
			uint32_t dst_id = is_anim ? dst_anim_id : dst_hum_id;
			if (dst_id != 0) {
				hw_buf ref_buf = {0};
				if (put_ref(&ref_buf, dst_id) != 0) {
					hw_buf_free(&ref_buf);
					return -1;
				}
				size_t rlen = hw_buf_avail(&ref_buf);
				size_t tail_len = arg_pos - cp;
				if (wp + 1 + rlen + tail_len + 1 > out_cap) {
					hw_buf_free(&ref_buf);
					return -1;
				}
				out[wp++] = 0xf6;
				memcpy(out + wp, hw_buf_head(&ref_buf), rlen);
				wp += rlen;
				memcpy(out + wp, body + cp, tail_len);
				wp += tail_len;
				hw_buf_free(&ref_buf);
				matched++;
			}
			pos = arg_pos;
		} else {
			break;
		}
	}
	if (matched == 0) return 0;
	if (wp + 1 > out_cap) return -1;
	out[wp++] = 0x00;
	return (int)wp;
}

static void rcc_walk_0xba_health_cframe(const uint8_t *body, size_t len, uint32_t hum_id, uint16_t hp_pid,
                                        uint32_t hrp_id, uint16_t cf_pid, int *got_hp, float *hp_out, int *got_cf,
                                        float pos_out[3]) {
	*got_hp = 0;
	*got_cf = 0;
	if (!body || len < 2 || body[0] != 0xba) return;
	size_t pos = 1;
	while (pos < len) {
		uint8_t op = body[pos];
		if (op == 0x00) break;
		if (op == 0xdd) {
			size_t cp = pos + 1;
			uint32_t tid = 0;
			if (rd_ref_at(body, len, &cp, &tid) != 0 || cp + 2 > len) break;
			uint16_t pid = (uint16_t)((uint16_t)body[cp] | ((uint16_t)body[cp + 1] << 8));
			size_t vpos = cp + 2;
			if (hum_id && tid == hum_id && pid == hp_pid && vpos + 5 <= len && body[vpos] == 0x01) {
				memcpy(hp_out, body + vpos + 1, 4);
				*got_hp = 1;
				pos = vpos + 5;
			} else if (hrp_id && tid == hrp_id && pid == cf_pid && vpos + 13 <= len && body[vpos] == 0x01) {
				memcpy(&pos_out[0], body + vpos + 1, 4);
				memcpy(&pos_out[1], body + vpos + 5, 4);
				memcpy(&pos_out[2], body + vpos + 9, 4);
				*got_cf = 1;
				pos = vpos + 13;
			} else if (pid == 0x0f04u && vpos + 12 <= len) {
				pos = vpos + 12;
			} else if (pid == 0x0f07u && vpos + 2 <= len) {
				pos = vpos + 2;
			} else {
				break;
			}
		} else {
			break;
		}
	}
}

static void room_console_push_locked(rcc_room *r, uint8_t level, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void engine_enqueue_evt(rcc_rooms_state *st, uint8_t kind, uint64_t lobby_id, uint64_t user_id, int32_t inst_ref,
                               float x, float y, float z, float yaw, const char *name);
static void engine_enqueue_remote_evt(rcc_rooms_state *st, uint64_t lobby_id, uint64_t user_id, const char *name,
                                      const char *args_json);
static void engine_enqueue_remote_invoke_evt(rcc_rooms_state *st, uint64_t lobby_id, uint64_t user_id,
                                             uint32_t caller_slot, const char *req_key, const char *name,
                                             const char *args_json);

static void json_extract_args_array(const char *data, size_t len, char *out, size_t cap) {
	if (!out || cap < 3u) return;
	out[0] = '[';
	out[1] = ']';
	out[2] = '\0';
	if (!data || len < 8u) return;
	const char *ap = strstr(data, "\"args\"");
	if (!ap || (size_t)(ap - data) >= len) return;
	ap = strchr(ap + 6, ':');
	if (!ap || (size_t)(ap - data) >= len) return;
	ap++;
	while ((size_t)(ap - data) < len && (*ap == ' ' || *ap == '\t')) ap++;
	if ((size_t)(ap - data) >= len || *ap != '[') return;
	int depth = 0, in_str = 0, esc = 0;
	const char *start = ap;
	while ((size_t)(ap - data) < len) {
		char ch = *ap++;
		if (in_str) {
			if (esc) {
				esc = 0;
			} else if (ch == '\\') {
				esc = 1;
			} else if (ch == '"') {
				in_str = 0;
			}
		} else if (ch == '"') {
			in_str = 1;
		} else if (ch == '[') {
			depth++;
		} else if (ch == ']') {
			if (--depth == 0) {
				size_t alen = (size_t)(ap - start);
				if (alen > 0 && alen < cap) {
					memcpy(out, start, alen);
					out[alen] = '\0';
				}
				return;
			}
		}
	}
}
static void engine_enqueue_evt_full(rcc_rooms_state *st, uint8_t kind, uint64_t lobby_id, uint64_t user_id,
                                    int32_t inst_ref, uint32_t req_id, uint32_t caller_slot, float x, float y, float z,
                                    float yaw, const char *name);
static void room_clear_instance_meta_locked(rcc_room *r, uint32_t net_id);

static int json_append(hw_buf *b, const char *s);
static int json_append_escaped(hw_buf *b, const char *s);

static void session_on_client_msg(void *ud, uint32_t stream_id, const uint8_t hdr[HW_RCC_STREAM_HDR_LEN], int flag,
                                  const uint8_t *body, size_t len) {
	rcc_session *s = ud;
	HW_DEBUG("rcc", "#%u stream %u hdr %02x%02x%02x%02x%02x%02x%02x flag=%d len=%zu first=%02x", s->id, stream_id,
	         hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], hdr[6], flag, len, len ? body[0] : 0);
	if (memcmp(hdr, K_KEEPALIVE_HDR, HW_RCC_STREAM_HDR_LEN) == 0) {
		uint64_t now_m = now_us(CLOCK_MONOTONIC);
		s->last_keepalive_us = now_m;
		if (s->room && s->player_slot < s->room->max_players && s->room->phys_state) {
			uint64_t sent = s->room->phys_state[s->player_slot].ping_sent_us;
			if (sent != 0 && now_m >= sent && (now_m - sent) < 30000000ULL) {
				s->room->phys_state[s->player_slot].rtt_us = (uint32_t)(now_m - sent);
			}
		}
		hw_buf msg = {0};
		if (hw_rcc_stream_msg_encode(&msg, flag, body, len) == 0) {
			(void)session_send_frame(s, HW_RCC_T_DATA, session_channel_stream(s, K_KEEPALIVE_HDR), hw_buf_head(&msg),
			                         hw_buf_avail(&msg));
		}
		hw_buf_free(&msg);
		return;
	}
	int got_hp = 0, got_cf = 0;
	float parsed_hp = 100.0f;
	float parsed_pos[3] = {0.0f, 0.0f, 0.0f};
	if (s->st && body && len >= 6 && body[0] == 0xba) {
		uint32_t hum_id = (s->st->template_has_humanoid && s->st->template_has_health_prop)
		                      ? s->st->template_humanoid_id
		                      : 0u;
		uint16_t hp_pid = s->st->template_has_health_prop ? (uint16_t)s->st->template_health_prop_id : 0u;
		uint32_t hrp_id = (s->room && s->st->template_has_hrp && s->st->template_has_cframe_prop)
		                      ? s->st->template_hrp_id
		                      : 0u;
		uint16_t cf_pid = s->st->template_has_cframe_prop ? (uint16_t)s->st->template_cframe_prop_id : 0u;
		rcc_walk_0xba_health_cframe(body, len, hum_id, hp_pid, hrp_id, cf_pid, &got_hp, &parsed_hp, &got_cf,
		                            parsed_pos);
	}
	if (got_hp && parsed_hp <= 0.0f) {
		session_send_respawn(s);
	}
	if (got_cf && s->room) {
		float x = parsed_pos[0], y = parsed_pos[1], z = parsed_pos[2];
		if (rcc_is_finite_f32(x) && rcc_is_finite_f32(y) && rcc_is_finite_f32(z)) {
			int do_respawn = 0;
			int do_bcast = 0;
			float fall_h = -500.0f;
			float spawn_pos[3] = {0.0f, 5.0f, 0.0f};
			rcc_session *others[RCC_PEER_MAX_BCAST];
			size_t n_others = 0;
			uint64_t now_m = now_us(CLOCK_MONOTONIC);
			pthread_mutex_lock(&s->st->mu);
			fall_h = place_fall_height(s->room);
			if (s->room && (s->room->has_custom_spawn || s->room->place_tpl)) {
				room_spawn_base(s->room, spawn_pos);
			}
			if (s->has_pos) {
				float dx = x - s->last_pos[0];
				float dz = z - s->last_pos[2];
				float dist = rcc_sqrtf(dx * dx + dz * dz);
				if (dist > 0.02f && dist < 20.0f) {
					s->walk_phase += dist * 1.4f;
					if (s->walk_phase > 628.3185f) s->walk_phase -= 628.3185f;
					s->last_yaw = atan2f(-dx, -dz);
					s->last_move_us = now_m;
				} else if (dist <= 0.02f) {
					s->walk_phase = 0.0f;
				}
			}
			s->last_pos[0] = x;
			s->last_pos[1] = y;
			s->last_pos[2] = z;
			s->has_pos = 1;
			s->pos_dirty = 1;
			if (y < fall_h) {
				do_respawn = 1;
				s->void_respawns++;
				memcpy(s->last_pos, spawn_pos, sizeof(s->last_pos));
			}
			session_motion_push(s, now_m, do_respawn);
			// Peers are sent the interpolated pose by hw_rcc_rooms_tick; only a teleport goes out at once.
			if (do_respawn) {
				s->last_bcast_us = now_m;
				s->pos_dirty = 0;
				do_bcast = 1;
			}
			float bcast_walk = s->walk_phase;
			hw_rcc_arms bcast_arms = s->arms;
			if (do_bcast && s->peers_synced && s->room) {
				n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
			}
			pthread_mutex_unlock(&s->st->mu);
			if (do_respawn) {
				if (s->st->template_has_humanoid && s->st->template_has_health_prop) {
					hw_buf hp_pkt = {0};
					uint8_t hp_id_le[2] = {(uint8_t)s->st->template_health_prop_id,
					                       (uint8_t)(s->st->template_health_prop_id >> 8)};
					int hrc = put_u8(&hp_pkt, 0xba) | put_u8(&hp_pkt, 0xdd) |
					          put_ref(&hp_pkt, s->st->template_humanoid_id) | put_bytes(&hp_pkt, hp_id_le, 2) |
					          put_u8(&hp_pkt, 1) | put_f32(&hp_pkt, 0.0f) | put_u8(&hp_pkt, 0x00);
					if (hrc == 0) session_send_bulk(s, &hp_pkt);
					hw_buf_free(&hp_pkt);
				}
				session_send_respawn(s);
			}
			if (n_others > 0) {
				hw_buf cf_pkt = {0};
				if (build_peer_cframe_packet(s->st, s->player_slot, s->last_pos, s->last_yaw, bcast_walk, &bcast_arms,
				                             &cf_pkt) > 0) {
					for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &cf_pkt);
				}
				hw_buf_free(&cf_pkt);
			}
		}
	}
	// Relay Humanoid MoveDirection (0x0f04) / State (0x0f07) structurally from opcode boundaries.
	// Never scan payload bytes or copy raw 0xf6 tails (which double-terminated 0xba and caused Error 260).
	if (s->st && s->room && s->peers_synced && s->st->template_has_humanoid && body && len >= 6 && body[0] == 0xba) {
		uint32_t peer_hum = peer_base_id(s->player_slot) + 10u;
		uint32_t peer_anim = peer_base_id(s->player_slot) + 23u;
		uint8_t relay_raw[256];
		int rlen = hw_rcc_build_anim_relay(body, len, s->st->template_humanoid_id, peer_hum, 0x513fu, peer_anim,
		                                   relay_raw, sizeof(relay_raw));
		if (rlen > 0) {
			hw_buf relay = {0};
			if (put_bytes(&relay, relay_raw, (size_t)rlen) == 0) {
				rcc_session *others[RCC_PEER_MAX_BCAST];
				size_t n_others = 0;
				pthread_mutex_lock(&s->st->mu);
				n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
				pthread_mutex_unlock(&s->st->mu);
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &relay);
			}
			hw_buf_free(&relay);
		}
	}
	// Intercept TextChatService ClientToServerMessageReplicateSignalV2/V3/V4 (5931..5933) and Tool.Activated (6067).
	if (s->room && body && len >= 10 && body[0] == 0xba && body[1] == 0xf6) {
		size_t cp = 2;
		uint32_t inst_ref = 0;
		if (rd_ref_at(body, len, &cp, &inst_ref) == 0 && cp + 2 <= len) {
			uint16_t ev_id = (uint16_t)((uint16_t)body[cp] | ((uint16_t)body[cp + 1] << 8));
			cp += 2;
			if (ev_id == 5931u || ev_id == 5932u || ev_id == 5933u) {
				char chat_text[204] = "";
				char chat_meta[128] = "";
				char chat_mid[96] = "";
				uint32_t chan_ref = 0, src_ref = 0;
				if (rd_str_at(body, len, &cp, chat_text, sizeof(chat_text)) == 0 &&
				    rd_str_at(body, len, &cp, chat_meta, sizeof(chat_meta)) == 0 &&
				    rd_str_at(body, len, &cp, chat_mid, sizeof(chat_mid)) == 0 &&
				    rd_ref_at(body, len, &cp, &chan_ref) == 0 && rd_ref_at(body, len, &cp, &src_ref) == 0 &&
				    chat_text[0] != '\0') {
					char uname[64] = "", dname[64] = "", host[128] = "", prefix[80] = "";
					snprintf(dname, sizeof(dname), "Guest %u", (unsigned)(s->id ? s->id : s->player_slot));
					rcc_session *others[RCC_PEER_MAX_BCAST];
					size_t n_others = 0;
					uint32_t my_slot = s->player_slot;
					pthread_mutex_lock(&s->st->mu);
					if (s->account_id != 0) {
						(void)player_cache_get_locked(s->st, s->account_id, uname, dname, host);
					}
					for (uint32_t oi = 0; oi < s->room->max_players && n_others < RCC_PEER_MAX_BCAST; oi++) {
						rcc_session *peer = slab_at(&s->room->slab, oi);
						if (peer && peer != s && peer->ws && peer->peers_synced) others[n_others++] = peer;
					}
					pthread_mutex_unlock(&s->st->mu);
					snprintf(prefix, sizeof(prefix), "%s:", dname);
					int64_t ts_sec = (int64_t)(now_us(CLOCK_REALTIME) / 1000000ULL);
					hw_buf self_pkt = {0};
					if (build_tcs_chat_replicate_packet(inst_ref, 5945u, chat_text, chat_meta, chat_mid, prefix,
					                                    chan_ref, src_ref, ts_sec, &self_pkt) > 0) {
						session_send_bulk(s, &self_pkt);
					}
					hw_buf_free(&self_pkt);
					if (n_others > 0) {
						hw_buf peer_pkt = {0};
						if (build_tcs_chat_replicate_packet(inst_ref, 5945u, chat_text, chat_meta, chat_mid, prefix,
						                                    chan_ref, 0u, ts_sec, &peer_pkt) > 0) {
							for (size_t oi = 0; oi < n_others; oi++) {
								session_send_bulk(others[oi], &peer_pkt);
							}
						}
						hw_buf_free(&peer_pkt);
						// Also fire Chat.Chatted (1334) on peer Head so other players see the overhead bubble.
						uint32_t chat_svc = find_svc_id(&s->st->template_svc, &s->st->schema, "Chat");
						if (chat_svc) {
							hw_buf bbl = {0};
							uint8_t ev_le[2] = {(uint8_t)1334u, (uint8_t)(1334u >> 8)};
							int brc = put_u8(&bbl, 0xba) | put_u8(&bbl, 0xf6) | put_ref(&bbl, chat_svc) |
							          put_bytes(&bbl, ev_le, 2) | put_ref(&bbl, peer_base_id(my_slot) + 4u) |
							          put_str(&bbl, chat_text, strlen(chat_text)) | put_varint(&bbl, 2u) |
							          put_u8(&bbl, 0x00);
							if (brc == 0) {
								for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &bbl);
							}
							hw_buf_free(&bbl);
						}
					}
				}
			} else if (ev_id == 6067u) {
				uint64_t now_m = now_us(CLOCK_MONOTONIC);
				uint8_t act_kind = RCC_TOOL_NONE;
				if (s->equipped_tool_id == inst_ref) {
					act_kind = s->equipped_tool_kind;
				} else {
					for (uint8_t ti = 0; ti < s->tool_count; ti++) {
						if (s->tool_ids[ti] == inst_ref) {
							act_kind = s->tool_kinds[ti];
							break;
						}
					}
				}
				if (act_kind == RCC_TOOL_NONE) {
					HW_INFO("rcc",
					        "#%u Tool.Activated oid=%u ignored (no server-side behavior; tool may rely on client Lua)",
					        s->id, inst_ref);
				} else if ((now_m - s->last_tool_switch_us) >= 120000ULL) {
					session_activate_tool(s, act_kind, 0.0f, 0.0f);
				}
				if (s->st->engine_ready && s->room && s->room->lobby_id && s->account_id != 0) {
					engine_enqueue_evt(s->st, 5u, s->room->lobby_id, (uint64_t)s->account_id, (int32_t)inst_ref, 0.0f,
					                   0.0f, 0.0f, 0.0f, NULL);
				}
			} else if (s->room->place_tpl && s->room->place_tpl->remote_count > 0) {
				// Route registered RemoteEvent (1), UnreliableRemoteEvent (2), and RemoteFunction (3) 0xf6 packets.
				const rcc_remote_entry *matched = NULL;
				for (size_t ri = 0; ri < s->room->place_tpl->remote_count; ri++) {
					if (s->room->place_tpl->remotes[ri].net_id == inst_ref) {
						matched = &s->room->place_tpl->remotes[ri];
						break;
					}
				}
				if (matched) {
					if (matched->server_only) {
						pthread_mutex_lock(&s->st->mu);
						s->room->remote_blocked_count++;
						room_console_push_locked(s->room, 1u, "blocked 0xf6 to server-only remote oid=%u from #%u",
						                         inst_ref, s->id);
						pthread_mutex_unlock(&s->st->mu);
						HW_INFO("rcc", "#%u blocked 0xf6 to server-only remote oid=%u", s->id, inst_ref);
					} else {
						rcc_session *others[RCC_PEER_MAX_BCAST];
						size_t n_others = 0;
						uint64_t now_m = now_us(CLOCK_MONOTONIC);
						uint32_t rf_req_id = 0;
						int is_remote_func = (matched->kind == 3u);
						pthread_mutex_lock(&s->st->mu);
						if (!is_remote_func) {
							n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
							s->room->remote_events_routed++;
						} else {
							s->room->remote_funcs_routed++;
							rf_req_id = ++s->room->next_invoke_id;
							for (size_t pi = 0; pi < RCC_MAX_PENDING_INVOKE; pi++) {
								if (!s->room->pending_invokes[pi].used) {
									s->room->pending_invokes[pi].used = 1u;
									s->room->pending_invokes[pi].req_id = rf_req_id;
									s->room->pending_invokes[pi].remote_id = inst_ref;
									s->room->pending_invokes[pi].caller_slot = s->player_slot;
									s->room->pending_invokes[pi].expire_us = now_m + RCC_INVOKE_TIMEOUT_US;
									break;
								}
							}
						}
						uint64_t r_lobby = s->room->lobby_id;
						uint64_t r_uid = (uint64_t)s->account_id;
						uint32_t r_slot = s->player_slot;
						pthread_mutex_unlock(&s->st->mu);
						if (s->st->engine_ready && r_lobby && r_uid != 0) {
							if (is_remote_func) {
								engine_enqueue_evt_full(s->st, 6u, r_lobby, r_uid, (int32_t)inst_ref, rf_req_id,
								                        r_slot, 0.0f, 0.0f, 0.0f, 0.0f, NULL);
							} else {
								engine_enqueue_evt(s->st, 4u, r_lobby, r_uid, (int32_t)inst_ref, 0.0f, 0.0f, 0.0f, 0.0f,
								                   NULL);
							}
						}
						if (!is_remote_func && n_others > 0) {
							hw_buf fwd = {0};
							if (put_bytes(&fwd, body, len) == 0) {
								for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &fwd);
							}
							hw_buf_free(&fwd);
						}
					}
				} else {
					pthread_mutex_lock(&s->st->mu);
					s->room->events_unknown_count++;
					pthread_mutex_unlock(&s->st->mu);
					HW_DEBUG("rcc", "#%u unhandled 0xf6 event oid=%u ev=%u len=%zu", s->id, inst_ref, (unsigned)ev_id,
					         len);
				}
			} else {
				pthread_mutex_lock(&s->st->mu);
				s->room->events_unknown_count++;
				pthread_mutex_unlock(&s->st->mu);
				HW_DEBUG("rcc", "#%u unhandled 0xf6 event oid=%u ev=%u len=%zu", s->id, inst_ref, (unsigned)ev_id, len);
			}
		}
	}
	// Server-authoritative DeleteInstanceItem (0xba 0xb4 <u32 LE count> <ref>...).
	if (s->room && body && len >= 7 && body[0] == 0xba && body[1] == 0xb4) {
		uint32_t dcnt = 0;
		memcpy(&dcnt, body + 2, 4);
		if (dcnt > 64u) dcnt = 64u;
		size_t dp_off = 6;
		uint32_t destroyed[64];
		size_t n_destroyed = 0;
		rcc_session *others[RCC_PEER_MAX_BCAST];
		size_t n_others = 0;
		pthread_mutex_lock(&s->st->mu);
		for (uint32_t di = 0; di < dcnt && dp_off < len; di++) {
			uint32_t target_id = 0;
			if (rd_ref_at(body, len, &dp_off, &target_id) != 0 || target_id == 0) break;
			int owned = 0;
			for (size_t ri = 0; ri < RCC_DYN_PARTS_MAX; ri++) {
				if (s->room->dyn_parts[ri].used && s->room->dyn_parts[ri].id == target_id &&
				    s->room->dyn_parts[ri].owner_session_id == s->id) {
					s->room->dyn_parts[ri].used = 0u;
					room_clear_instance_meta_locked(s->room, target_id);
					owned = 1;
					break;
				}
			}
			if (owned) {
				s->room->deletes_accepted++;
				if (n_destroyed < 64u) destroyed[n_destroyed++] = target_id;
			} else {
				s->room->deletes_rejected++;
				room_console_push_locked(s->room, 1u, "rejected 0xb4 delete for non-owned oid=%u from #%u", target_id,
				                         s->id);
				HW_INFO("rcc", "#%u rejected client 0xb4 delete for non-owned oid=%u", s->id, target_id);
			}
		}
		if (n_destroyed > 0) {
			n_others = room_collect_other_sessions_locked(s->room, s, others, RCC_PEER_MAX_BCAST);
		}
		pthread_mutex_unlock(&s->st->mu);
		for (size_t di = 0; di < n_destroyed; di++) {
			hw_buf dpkt = {0};
			if (build_dyn_part_destroy(destroyed[di], &dpkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi], &dpkt);
			}
			hw_buf_free(&dpkt);
		}
	}
	// Structurally track tool equip/unequip via 0xc6 (Parent) and 0xdd property writes from opcode boundaries.
	if (s->tool_count > 0 && body && len >= 4 && body[0] == 0xba) {
		int has_par_prop = (s->st && s->st->template_has_parent_prop) ? 1 : 0;
		uint16_t par_prop_id = has_par_prop ? s->st->template_parent_prop_id : 0u;
		if (!has_par_prop && s->st && s->st->schema_loaded) {
			int tool_cid = hw_rcc_schema_class_id(&s->st->schema, "Tool");
			if (tool_cid >= 0) {
				int par_pi = hw_rcc_schema_prop_index(&s->st->schema, tool_cid, "Parent");
				if (par_pi >= 0) {
					par_prop_id = s->st->schema.classes[tool_cid].props[par_pi].id;
					has_par_prop = 1;
				}
			}
		}
		uint32_t bp_id = s->st ? s->st->template_backpack_id : 0u;
		size_t pos = 1;
		while (pos < len) {
			uint8_t op = body[pos];
			if (op == 0x00) break;
			if (op == 0xc6) {
				size_t cp = pos + 1;
				uint32_t oid = 0, new_parent = 0;
				if (rd_ref_at(body, len, &cp, &oid) != 0 || rd_ref_at(body, len, &cp, &new_parent) != 0) break;
				for (uint8_t ti = 0; ti < s->tool_count; ti++) {
					if (s->tool_ids[ti] == oid) {
						if (new_parent == bp_id || new_parent == 0u) {
							session_set_equipped_tool(s, oid, RCC_TOOL_NONE, 0);
						} else {
							session_set_equipped_tool(s, oid, s->tool_kinds[ti], 1);
						}
						break;
					}
				}
				pos = cp;
			} else if (op == 0xdd) {
				size_t cp = pos + 1;
				uint32_t oid = 0;
				if (rd_ref_at(body, len, &cp, &oid) != 0 || cp + 3 > len) break;
				uint16_t prop_id = (uint16_t)((uint16_t)body[cp] | ((uint16_t)body[cp + 1] << 8));
				cp += 2;
				uint8_t val_flag = body[cp++];
				uint32_t new_parent = 0;
				if (has_par_prop && prop_id == par_prop_id) {
					if (val_flag == 0x01 && rd_ref_at(body, len, &cp, &new_parent) != 0) break;
					for (uint8_t ti = 0; ti < s->tool_count; ti++) {
						if (s->tool_ids[ti] == oid) {
							int act = hw_rcc_tool_dd_classify(has_par_prop, par_prop_id, prop_id, val_flag, new_parent,
							                                  bp_id);
							if (act == 1) {
								session_set_equipped_tool(s, oid, RCC_TOOL_NONE, 0);
							} else if (act == 2) {
								session_set_equipped_tool(s, oid, s->tool_kinds[ti], 1);
							}
							break;
						}
					}
					pos = cp;
				} else if (prop_id == 0x0f04u && cp - 1 + 12 <= len) {
					pos = (cp - 1) + 12;
				} else if (prop_id == 0x0f07u && cp - 1 + 2 <= len) {
					pos = (cp - 1) + 2;
				} else {
					break;
				}
			} else {
				break;
			}
		}
	}
}

static const uint8_t *ev_body(const hw_rcc_replay_event *e, size_t *len) {
	if (e->kind != 1 || e->len < 4) {
		*len = 0;
		return NULL;
	}
	*len = e->len - 4;
	return e->data + 4;
}

static int is_bulk_event(const hw_rcc_replay_event *e) {
	return e->kind == 1 && memcmp(e->hdr, K_BULK_HDR, HW_RCC_STREAM_HDR_LEN) == 0;
}

static void session_send_bulk(rcc_session *s, const hw_buf *body) {
	hw_buf msg = {0};
	if (hw_rcc_stream_msg_encode(&msg, 1, hw_buf_head(body), hw_buf_avail(body)) == 0) {
		(void)session_send_frame(s, HW_RCC_T_DATA, session_channel_stream(s, K_BULK_HDR), hw_buf_head(&msg),
		                         hw_buf_avail(&msg));
	}
	hw_buf_free(&msg);
}

static void session_send_world(rcc_session *s, const hw_rcc_service_ids *svc) {
	if (!s->room) return;
	const rcc_place_template *tpl = s->room->place_tpl;
	if (tpl && tpl->join_baked && s->st->template_has_inject && svc && svc->count == s->st->template_svc.count &&
	    memcmp(svc->class_id, s->st->template_svc.class_id, svc->count * sizeof(int)) == 0 &&
	    memcmp(svc->id, s->st->template_svc.id, svc->count * sizeof(uint32_t)) == 0) {
		if (hw_buf_avail(&tpl->join_ps_dict_buf) > 0) session_send_bulk(s, &tpl->join_ps_dict_buf);
		if (hw_buf_avail(&tpl->join_batch_buf) > 0) session_send_bulk(s, &tpl->join_batch_buf);
		if (hw_buf_avail(&tpl->service_props_buf) > 0) session_send_bulk(s, &tpl->service_props_buf);
		HW_INFO("rcc", "#%u room=%s sent cached place %s: %zu instances (%zu bytes), %zu service props", s->id,
		        s->room->id, s->room->place_name, tpl->join_instances, hw_buf_avail(&tpl->join_batch_buf),
		        tpl->join_service_props);
		return;
	}
	if (!s->room->replicator) return;
	hw_buf ps_dict = {0};
	hw_buf batch = {0};
	hw_buf props = {0};
	size_t n = 0;
	size_t np = 0;
	int ps_lim = rcc_protected_string_limit_from_env();
	if (rcc_replicator_join_batch_ex(s->room->replicator, svc, s->st->template_backpack_id, &ps_dict, ps_lim, &batch,
	                                 &n) != 0 ||
	    hw_rcc_replicator_service_props(s->room->replicator, svc, &props, &np) != 0) {
		HW_ERROR("rcc", "#%u room=%s failed to build place world", s->id, s->room->id);
	} else {
		if (hw_buf_avail(&ps_dict) > 0) session_send_bulk(s, &ps_dict);
		if (hw_buf_avail(&batch) > 0) session_send_bulk(s, &batch);
		if (hw_buf_avail(&props) > 0) session_send_bulk(s, &props);
		HW_INFO("rcc", "#%u room=%s sent place %s: %zu instances (%zu bytes), %zu service props, ps_dict=%zu bytes",
		        s->id, s->room->id, s->room->place_name, n, hw_buf_avail(&batch), np, hw_buf_avail(&ps_dict));
	}
	hw_buf_free(&ps_dict);
	hw_buf_free(&batch);
	hw_buf_free(&props);
}

static int build_hrp_cframe_packet(const rcc_rooms_state *st, uint32_t hrp_id, const float pos[3], hw_buf *out) {
	if (!st || !hrp_id || !st->template_has_cframe_prop) return 0;
	int rc = put_u8(out, 0xba);
	uint8_t cf_id_le[2] = {(uint8_t)st->template_cframe_prop_id, (uint8_t)(st->template_cframe_prop_id >> 8)};
	// Rotation ID 2 is the identity matrix in K_AXES / hw_rcc_rot_from_id.
	rc |= put_u8(out, 0xdd) | put_ref(out, hrp_id) | put_bytes(out, cf_id_le, 2) | put_u8(out, 1) |
	      put_f32(out, pos[0]) | put_f32(out, pos[1]) | put_f32(out, pos[2]) | put_u8(out, 2);
	if (st->template_has_vel_prop) {
		uint8_t vel_id_le[2] = {(uint8_t)st->template_vel_prop_id, (uint8_t)(st->template_vel_prop_id >> 8)};
		rc |= put_u8(out, 0xdd) | put_ref(out, hrp_id) | put_bytes(out, vel_id_le, 2) | put_u8(out, 1) |
		      put_f32(out, 0.0f) | put_f32(out, 0.0f) | put_f32(out, 0.0f);
	}
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static void session_send_spawn_cframe(rcc_session *s, const float pos[3]) {
	if (!s || !s->st || !s->ws) return;
	uint32_t hrp_id = s->active_hrp_id ? s->active_hrp_id : (s->st->template_has_hrp ? s->st->template_hrp_id : 0u);
	if (!hrp_id) return;
	hw_buf pkt = {0};
	if (build_hrp_cframe_packet(s->st, hrp_id, pos, &pkt) > 0) {
		session_send_bulk(s, &pkt);
	}
	hw_buf_free(&pkt);
}

// ---- Multi-peer replication (unique instance ID block per session slot) -----------------------

static const struct {
	const char *name;
	uint32_t off;
	float sx, sy, sz;
	float dx, dy, dz;
	uint8_t rgb[3];
} K_PEER_PARTS[] = {
    {"HumanoidRootPart", 3u, 2.0f, 2.0f, 1.0f, 0.0f, 0.0f, 0.0f, {163, 162, 165}},
    {"Head", 4u, 2.0f, 1.0f, 1.0f, 0.0f, 1.5f, 0.0f, {163, 162, 165}},
    {"Torso", 5u, 2.0f, 2.0f, 1.0f, 0.0f, 0.0f, 0.0f, {13, 105, 172}},
    {"Left Arm", 6u, 1.0f, 2.0f, 1.0f, -1.5f, 0.0f, 0.0f, {163, 162, 165}},
    {"Right Arm", 7u, 1.0f, 2.0f, 1.0f, 1.5f, 0.0f, 0.0f, {163, 162, 165}},
    {"Left Leg", 8u, 1.0f, 2.0f, 1.0f, -0.5f, -2.0f, 0.0f, {99, 95, 98}},
    {"Right Leg", 9u, 1.0f, 2.0f, 1.0f, 0.5f, -2.0f, 0.0f, {99, 95, 98}},
};

static void put_rot_yx_cframe(hw_buf *out, const float pos[3], float dx, float dy, float dz, float yaw, float swing_x,
                              float pivot_y) {
	float lx = dx;
	float ly = dy;
	float lz = dz;
	float cx = 1.0f, sx = 0.0f;
	if (fabsf(swing_x) > 1e-4f) {
		cx = cosf(swing_x);
		sx = sinf(swing_x);
		float ry = dy - pivot_y;
		float rz = dz;
		ly = pivot_y + ry * cx - rz * sx;
		lz = ry * sx + rz * cx;
	}
	float cy = cosf(yaw);
	float sy = sinf(yaw);
	float wx = pos[0] + lx * cy + lz * sy;
	float wy = pos[1] + ly;
	float wz = pos[2] - lx * sy + lz * cy;
	(void)put_f32(out, wx);
	(void)put_f32(out, wy);
	(void)put_f32(out, wz);
	if (fabsf(yaw) < 1e-4f && fabsf(swing_x) < 1e-4f) {
		(void)put_u8(out, 2);
	} else {
		// R = Ry(yaw) * Rx(swing_x)
		float r[9] = {cy, sy * sx, sy * cx, 0.0f, cx, -sx, -sy, cy * sx, cy * cx};
		(void)put_u8(out, 0);
		(void)put_quat(out, r);
	}
}

static void put_rot_y_cframe(hw_buf *out, const float pos[3], float dx, float dy, float dz, float yaw) {
	put_rot_yx_cframe(out, pos, dx, dy, dz, yaw, 0.0f, 0.0f);
}

static int build_peer_spawn_packet(const rcc_rooms_state *st, uint32_t slot, int64_t uid, const char *uname,
                                   const char *dname, const char *char_app, int64_t shirt_tex_id, int64_t pants_tex_id,
                                   int64_t hair_asset_id, const uint16_t body_colors[6], int has_appearance,
                                   const float pos[3], float yaw, hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	const hw_rcc_schema *sc_all = &st->schema;
	int cid_player = hw_rcc_schema_class_id(sc_all, "Player");
	int cid_model = hw_rcc_schema_class_id(sc_all, "Model");
	int cid_part = hw_rcc_schema_class_id(sc_all, "Part");
	int cid_hum = hw_rcc_schema_class_id(sc_all, "Humanoid");
	uint32_t svc_players = find_svc_id(&st->template_svc, sc_all, "Players");
	uint32_t svc_ws = find_svc_id(&st->template_svc, sc_all, "Workspace");
	if (cid_player < 0 || cid_model < 0 || cid_part < 0 || cid_hum < 0 || !svc_players || !svc_ws) return 0;

	uint32_t base = peer_base_id(slot);
	uint32_t player_id = base + 1u;
	uint32_t char_id = base + 2u;
	uint32_t hrp_id = base + 3u;
	uint32_t head_id = base + 4u;
	uint32_t hum_id = base + 10u;
	const char *nm = (uname && uname[0]) ? uname : "Player";
	const char *dn = (dname && dname[0]) ? dname : nm;

	// Post-join new-instance wire format (local-rcc/tools/items.js:30 + joindata_decode.js:115):
	// 0xba [0xbf <ref> <u16 cid> (ref-props)* 0xff (props)* 0xff <parent_ref>]* 0x00
	int rc = put_u8(out, 0xba);
	uint8_t cls_le[2];

	// 1. Player instance under Players service.
	const hw_rcc_schema_class *sc_p = &sc_all->classes[cid_player];
	cls_le[0] = (uint8_t)cid_player;
	cls_le[1] = (uint8_t)(cid_player >> 8);
	rc |= put_u8(out, 0xbf) | put_ref(out, player_id) | put_bytes(out, cls_le, 2);
	// ref-props section: empty (Player.Character is linked via 0xdd after Character is created).
	rc |= put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc_p->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc_p->props[pi].name;
		if (strcmp(pn, "CharacterAppearance") == 0 && char_app && char_app[0] && sc_p->props[pi].type == 2) {
			rc |= put_u8(out, (uint8_t)pi) | put_str(out, char_app, strlen(char_app));
		} else if (strcmp(pn, "DisplayName") == 0 && sc_p->props[pi].type == 2) {
			rc |= put_u8(out, (uint8_t)pi) | put_str(out, dn, strlen(dn));
		} else if (strcmp(pn, "Name") == 0) {
			if (sc_p->props[pi].type == 49) {
				size_t nl = strlen(nm);
				if (nl > 127) nl = 127;
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)nl) | put_bytes(out, nm, nl);
			} else if (sc_p->props[pi].type == 2 || sc_p->props[pi].type == 8) {
				rc |= put_u8(out, (uint8_t)pi) | put_str(out, nm, strlen(nm));
			}
		} else if (strcmp(pn, "HasVerifiedBadge") == 0 && (uid == 1 || uid == 156 || strcasecmp(nm, "darcy") == 0) &&
		           sc_p->props[pi].type == 9) {
			rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
		} else if (strcmp(pn, "MembershipType") == 0 && (uid == 1 || uid == 156 || strcasecmp(nm, "darcy") == 0) &&
		           sc_p->props[pi].type == 7) {
			rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 4u); // Premium
		} else if (strcmp(pn, "UserId") == 0 && uid != 0 &&
		           (sc_p->props[pi].type == 44 || sc_p->props[pi].type == 10)) {
			uint64_t zz = ((uint64_t)uid << 1) ^ (uint64_t)(uid >> 63);
			rc |= put_u8(out, (uint8_t)pi) | put_varint(out, zz);
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, svc_players);

	// 2. Character Model under Workspace.
	const hw_rcc_schema_class *sc_m = &sc_all->classes[cid_model];
	cls_le[0] = (uint8_t)cid_model;
	cls_le[1] = (uint8_t)(cid_model >> 8);
	rc |= put_u8(out, 0xbf) | put_ref(out, char_id) | put_bytes(out, cls_le, 2);
	rc |= put_u8(out, 0xff);
	for (size_t pi = 0; pi < sc_m->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = sc_m->props[pi].name;
		if (strcmp(pn, "Name") == 0) {
			if (sc_m->props[pi].type == 49) {
				size_t nl = strlen(nm);
				if (nl > 127) nl = 127;
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)nl) | put_bytes(out, nm, nl);
			} else if (sc_m->props[pi].type == 2 || sc_m->props[pi].type == 8) {
				rc |= put_u8(out, (uint8_t)pi) | put_str(out, nm, strlen(nm));
			}
		}
	}
	rc |= put_u8(out, 0xff) | put_ref(out, svc_ws);

	// 3. R6-proportioned Character Parts under Character Model (strict ascending property index order).
	int is_guest_peer = (uid < 0 || strncmp(nm, "Guest ", 6) == 0);
	const uint8_t guest_head[3] = {242, 243, 243};
	const uint8_t guest_body[3] = {27, 42, 53};
	const hw_rcc_schema_class *sc_pt = &sc_all->classes[cid_part];
	cls_le[0] = (uint8_t)cid_part;
	cls_le[1] = (uint8_t)(cid_part >> 8);
	for (size_t i = 0; i < HW_ARRAY_LEN(K_PEER_PARTS) && rc == 0; i++) {
		uint8_t bc_rgb[3];
		const uint8_t *part_rgb = K_PEER_PARTS[i].rgb;
		if (is_guest_peer) {
			part_rgb = (strcmp(K_PEER_PARTS[i].name, "Head") == 0) ? guest_head : guest_body;
		} else {
			uint8_t bc_slot = 0u;
			if (strcmp(K_PEER_PARTS[i].name, "Head") == 0)
				bc_slot = 0u;
			else if (strcmp(K_PEER_PARTS[i].name, "Torso") == 0 ||
			         strcmp(K_PEER_PARTS[i].name, "HumanoidRootPart") == 0)
				bc_slot = 1u;
			else if (strcmp(K_PEER_PARTS[i].name, "Left Arm") == 0)
				bc_slot = 2u;
			else if (strcmp(K_PEER_PARTS[i].name, "Right Arm") == 0)
				bc_slot = 3u;
			else if (strcmp(K_PEER_PARTS[i].name, "Left Leg") == 0)
				bc_slot = 4u;
			else if (strcmp(K_PEER_PARTS[i].name, "Right Leg") == 0)
				bc_slot = 5u;
			static const uint16_t K_DEFAULT_BC[6] = {24u, 23u, 24u, 24u, 119u, 119u};
			uint16_t bc_val = (has_appearance && body_colors) ? body_colors[bc_slot] : K_DEFAULT_BC[bc_slot];
			brickcolor_rgb((int32_t)bc_val, bc_rgb);
			part_rgb = bc_rgb;
		}
		rc |= put_u8(out, 0xbf) | put_ref(out, base + K_PEER_PARTS[i].off) | put_bytes(out, cls_le, 2);
		rc |= put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_pt->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_pt->props[pi].name;
			if (strcmp(pn, "shape") == 0 && sc_pt->props[pi].type == 7) {
				rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 1u);
			} else if (strcmp(pn, "Anchored") == 0 && sc_pt->props[pi].type == 9) {
				// Leave peer HRP and limbs unanchored so relayed 0xa1 physics and Motor6D joints animate smoothly.
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
			} else if (strcmp(pn, "CFrame") == 0 && sc_pt->props[pi].type == 27) {
				rc |= put_u8(out, (uint8_t)pi);
				put_rot_y_cframe(out, pos, K_PEER_PARTS[i].dx, K_PEER_PARTS[i].dy, K_PEER_PARTS[i].dz, yaw);
			} else if (strcmp(pn, "CanCollide") == 0 && sc_pt->props[pi].type == 9) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
			} else if (strcmp(pn, "Color3uint8") == 0 && sc_pt->props[pi].type == 20) {
				rc |= put_u8(out, (uint8_t)pi) | put_bytes(out, part_rgb, 3);
			} else if (strcmp(pn, "Transparency") == 0 && sc_pt->props[pi].type == 11 &&
			           strcmp(K_PEER_PARTS[i].name, "HumanoidRootPart") == 0) {
				// Hide HumanoidRootPart so it never Z-fights with Torso at the same (2,2,1) bounds.
				rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 1.0f);
			} else if (strcmp(pn, "size") == 0 && sc_pt->props[pi].type == 22) {
				rc |= put_u8(out, (uint8_t)pi) | put_f32(out, K_PEER_PARTS[i].sx) | put_f32(out, K_PEER_PARTS[i].sy) |
				      put_f32(out, K_PEER_PARTS[i].sz);
			} else if (strcmp(pn, "Name") == 0) {
				if (sc_pt->props[pi].type == 49) {
					size_t nl = strlen(K_PEER_PARTS[i].name);
					if (nl > 127) nl = 127;
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)nl) |
					      put_bytes(out, K_PEER_PARTS[i].name, nl);
				} else if (sc_pt->props[pi].type == 2 || sc_pt->props[pi].type == 8) {
					rc |= put_u8(out, (uint8_t)pi) | put_str(out, K_PEER_PARTS[i].name, strlen(K_PEER_PARTS[i].name));
				}
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, char_id);
	}

	// 4. Humanoid under Character Model + Animator (base + 23u) so relayed animation tracks play on peers.
	const hw_rcc_schema_class *sc_h = &sc_all->classes[cid_hum];
	cls_le[0] = (uint8_t)cid_hum;
	cls_le[1] = (uint8_t)(cid_hum >> 8);
	rc |= put_u8(out, 0xbf) | put_ref(out, hum_id) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
	rc |= put_schema_prop_str(out, sc_h, "Name", "Humanoid");
	rc |= put_u8(out, 0xff) | put_ref(out, char_id);

	int cid_anim = hw_rcc_schema_class_id(sc_all, "Animator");
	if (cid_anim >= 0 && rc == 0) {
		const hw_rcc_schema_class *sc_an = &sc_all->classes[cid_anim];
		cls_le[0] = (uint8_t)cid_anim;
		cls_le[1] = (uint8_t)(cid_anim >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 23u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		rc |= put_schema_prop_str(out, sc_an, "Name", "Animator");
		rc |= put_u8(out, 0xff) | put_ref(out, hum_id);
	}

	// 4a. Canonical R6 Motor6D chain (base + 24u..29u) parented to HRP/Torso so limbs articulate cleanly.
	int cid_m6d = hw_rcc_schema_class_id(sc_all, "Motor6D");
	if (cid_m6d >= 0 && rc == 0) {
		static const struct {
			const char *name;
			uint32_t j_off;
			uint32_t parent_off;
			uint32_t p0_off;
			uint32_t p1_off;
			float c0_pos[3];
			float c0_rot[9];
			float c1_pos[3];
			float c1_rot[9];
		} K_R6_JOINTS[6] = {
		    {"RootJoint",
		     24u,
		     3u,
		     3u,
		     5u,
		     {0.0f, 0.0f, 0.0f},
		     {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
		     {0.0f, 0.0f, 0.0f},
		     {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f}},
		    {"Neck",
		     25u,
		     5u,
		     5u,
		     4u,
		     {0.0f, 1.0f, 0.0f},
		     {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
		     {0.0f, -0.5f, 0.0f},
		     {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f}},
		    {"Left Shoulder",
		     26u,
		     5u,
		     5u,
		     6u,
		     {-1.0f, 0.5f, 0.0f},
		     {0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f},
		     {0.5f, 0.5f, 0.0f},
		     {0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f}},
		    {"Right Shoulder",
		     27u,
		     5u,
		     5u,
		     7u,
		     {1.0f, 0.5f, 0.0f},
		     {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f},
		     {-0.5f, 0.5f, 0.0f},
		     {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f}},
		    {"Left Hip",
		     28u,
		     5u,
		     5u,
		     8u,
		     {-1.0f, -1.0f, 0.0f},
		     {0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f},
		     {-0.5f, 1.0f, 0.0f},
		     {0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f}},
		    {"Right Hip",
		     29u,
		     5u,
		     5u,
		     9u,
		     {1.0f, -1.0f, 0.0f},
		     {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f},
		     {0.5f, 1.0f, 0.0f},
		     {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f}},
		};
		const hw_rcc_schema_class *sc_m6 = &sc_all->classes[cid_m6d];
		cls_le[0] = (uint8_t)cid_m6d;
		cls_le[1] = (uint8_t)(cid_m6d >> 8);
		for (size_t ji = 0; ji < HW_ARRAY_LEN(K_R6_JOINTS) && rc == 0; ji++) {
			uint32_t jid = base + K_R6_JOINTS[ji].j_off;
			rc |= put_u8(out, 0xbf) | put_ref(out, jid) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_m6->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_m6->props[pi].name;
				if (strcmp(pn, "C0") == 0 && sc_m6->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, K_R6_JOINTS[ji].c0_pos[0]) |
					      put_f32(out, K_R6_JOINTS[ji].c0_pos[1]) | put_f32(out, K_R6_JOINTS[ji].c0_pos[2]) |
					      put_u8(out, 0u) | put_quat(out, K_R6_JOINTS[ji].c0_rot);
				} else if (strcmp(pn, "C1") == 0 && sc_m6->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, K_R6_JOINTS[ji].c1_pos[0]) |
					      put_f32(out, K_R6_JOINTS[ji].c1_pos[1]) | put_f32(out, K_R6_JOINTS[ji].c1_pos[2]) |
					      put_u8(out, 0u) | put_quat(out, K_R6_JOINTS[ji].c1_rot);
				} else if (strcmp(pn, "Enabled") == 0 && sc_m6->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
				} else if (strcmp(pn, "Name") == 0) {
					if (sc_m6->props[pi].type == 49) {
						size_t nl = strlen(K_R6_JOINTS[ji].name);
						rc |= put_u8(out, (uint8_t)pi) | put_u8(out, (uint8_t)nl) |
						      put_bytes(out, K_R6_JOINTS[ji].name, nl);
					} else if (sc_m6->props[pi].type == 2 || sc_m6->props[pi].type == 8) {
						rc |= put_u8(out, (uint8_t)pi) |
						      put_str(out, K_R6_JOINTS[ji].name, strlen(K_R6_JOINTS[ji].name));
					}
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, base + K_R6_JOINTS[ji].parent_off);
			for (size_t pi = 0; pi < sc_m6->prop_count && rc == 0; pi++) {
				const char *pn = sc_m6->props[pi].name;
				if (sc_m6->props[pi].type == 28 && strcmp(pn, "Part0") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_m6->props[pi].id, (uint8_t)(sc_m6->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, jid) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, base + K_R6_JOINTS[ji].p0_off);
				} else if (sc_m6->props[pi].type == 28 && strcmp(pn, "Part1") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_m6->props[pi].id, (uint8_t)(sc_m6->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, jid) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, base + K_R6_JOINTS[ji].p1_off);
				}
			}
		}
	}

	// 4b. Classic SpecialMesh (MeshType=Head=0, Scale 1.25) + face Decal under Head so peers never look like block
	// heads.
	int cid_sm = hw_rcc_schema_class_id(sc_all, "SpecialMesh");
	if (cid_sm >= 0 && rc == 0) {
		const hw_rcc_schema_class *sc_sm = &sc_all->classes[cid_sm];
		cls_le[0] = (uint8_t)cid_sm;
		cls_le[1] = (uint8_t)(cid_sm >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 11u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_sm->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_sm->props[pi].name;
			if (strcmp(pn, "MeshType") == 0 && sc_sm->props[pi].type == 7) {
				rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 0u); // Head
			} else if (strcmp(pn, "Scale") == 0 && sc_sm->props[pi].type == 22) {
				rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 1.25f) | put_f32(out, 1.25f) | put_f32(out, 1.25f);
			} else if (strcmp(pn, "Name") == 0 && sc_sm->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "Mesh", 4u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, head_id);
	}
	int cid_decal = hw_rcc_schema_class_id(sc_all, "Decal");
	if (cid_decal >= 0 && rc == 0) {
		static const char K_FACE_URI[] = "rbxasset://textures/face.png";
		const hw_rcc_schema_class *sc_dc = &sc_all->classes[cid_decal];
		cls_le[0] = (uint8_t)cid_decal;
		cls_le[1] = (uint8_t)(cid_decal >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 12u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_dc->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_dc->props[pi].name;
			if (strcmp(pn, "Face") == 0 && sc_dc->props[pi].type == 7) {
				rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u); // Front
			} else if (strcmp(pn, "TextureContent") == 0 && sc_dc->props[pi].type == 61) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, K_FACE_URI, sizeof(K_FACE_URI) - 1u);
			} else if (strcmp(pn, "Name") == 0 && sc_dc->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "face", 4u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, head_id);
	}

	// 4c. Shirt, Pants, and BodyColors under Character Model (using real appearance when available).
	int cid_shirt = hw_rcc_schema_class_id(sc_all, "Shirt");
	if (cid_shirt >= 0 && rc == 0) {
		char shirt_buf[96];
		const char *shirt_uri = "http://www.roblox.com/asset/?id=144076357";
		if (is_guest_peer) {
			shirt_uri = "http://www.roblox.com/asset/?id=8561740";
		} else if (has_appearance && shirt_tex_id > 0) {
			snprintf(shirt_buf, sizeof(shirt_buf), "http://www.roblox.com/asset/?id=%lld", (long long)shirt_tex_id);
			shirt_uri = shirt_buf;
		}
		const hw_rcc_schema_class *sc_sh = &sc_all->classes[cid_shirt];
		cls_le[0] = (uint8_t)cid_shirt;
		cls_le[1] = (uint8_t)(cid_shirt >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 13u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_sh->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_sh->props[pi].name;
			if (strcmp(pn, "ShirtTemplateContent") == 0 && sc_sh->props[pi].type == 61) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, shirt_uri, strlen(shirt_uri));
			} else if (strcmp(pn, "Name") == 0 && sc_sh->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 5u) | put_bytes(out, "Shirt", 5u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, char_id);
	}
	int cid_pants = hw_rcc_schema_class_id(sc_all, "Pants");
	if (cid_pants >= 0 && rc == 0) {
		char pants_buf[96];
		const char *pants_uri = "http://www.roblox.com/asset/?id=129459076";
		if (!is_guest_peer && has_appearance && pants_tex_id > 0) {
			snprintf(pants_buf, sizeof(pants_buf), "http://www.roblox.com/asset/?id=%lld", (long long)pants_tex_id);
			pants_uri = pants_buf;
		}
		const hw_rcc_schema_class *sc_pa = &sc_all->classes[cid_pants];
		cls_le[0] = (uint8_t)cid_pants;
		cls_le[1] = (uint8_t)(cid_pants >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 14u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_pa->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_pa->props[pi].name;
			if (strcmp(pn, "PantsTemplateContent") == 0 && sc_pa->props[pi].type == 61) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, pants_uri, strlen(pants_uri));
			} else if (strcmp(pn, "Name") == 0 && sc_pa->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 5u) | put_bytes(out, "Pants", 5u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, char_id);
	}
	int cid_bc = hw_rcc_schema_class_id(sc_all, "BodyColors");
	if (cid_bc >= 0 && rc == 0) {
		const hw_rcc_schema_class *sc_bc = &sc_all->classes[cid_bc];
		cls_le[0] = (uint8_t)cid_bc;
		cls_le[1] = (uint8_t)(cid_bc >> 8);
		rc |= put_u8(out, 0xbf) | put_ref(out, base + 15u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
		for (size_t pi = 0; pi < sc_bc->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = sc_bc->props[pi].name;
			if (sc_bc->props[pi].type == 18 || sc_bc->props[pi].type == 19) {
				uint16_t bc = 0;
				if (strcmp(pn, "HeadColor") == 0 || strcmp(pn, "HeadColor3") == 0) {
					bc = is_guest_peer ? 1u : ((has_appearance && body_colors) ? body_colors[0] : 24u);
				} else if (strcmp(pn, "TorsoColor") == 0 || strcmp(pn, "TorsoColor3") == 0) {
					bc = is_guest_peer ? 26u : ((has_appearance && body_colors) ? body_colors[1] : 23u);
				} else if (strcmp(pn, "LeftArmColor") == 0 || strcmp(pn, "LeftArmColor3") == 0) {
					bc = is_guest_peer ? 26u : ((has_appearance && body_colors) ? body_colors[2] : 24u);
				} else if (strcmp(pn, "RightArmColor") == 0 || strcmp(pn, "RightArmColor3") == 0) {
					bc = is_guest_peer ? 26u : ((has_appearance && body_colors) ? body_colors[3] : 24u);
				} else if (strcmp(pn, "LeftLegColor") == 0 || strcmp(pn, "LeftLegColor3") == 0) {
					bc = is_guest_peer ? 26u : ((has_appearance && body_colors) ? body_colors[4] : 119u);
				} else if (strcmp(pn, "RightLegColor") == 0 || strcmp(pn, "RightLegColor3") == 0) {
					bc = is_guest_peer ? 26u : ((has_appearance && body_colors) ? body_colors[5] : 119u);
				} else {
					continue;
				}
				if (sc_bc->props[pi].type == 18) {
					uint8_t bc_le[2] = {(uint8_t)bc, (uint8_t)(bc >> 8)};
					rc |= put_u8(out, (uint8_t)pi) | put_bytes(out, bc_le, 2);
				} else {
					uint8_t rgb[3];
					brickcolor_rgb((int32_t)bc, rgb);
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, (float)rgb[0] / 255.0f) |
					      put_f32(out, (float)rgb[1] / 255.0f) | put_f32(out, (float)rgb[2] / 255.0f);
				}
			} else if (strcmp(pn, "Name") == 0 && sc_bc->props[pi].type == 49) {
				rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 11u) | put_bytes(out, "Body Colors", 11u);
			}
		}
		rc |= put_u8(out, 0xff) | put_ref(out, char_id);
	}

	// 4d. Equipped Hair welded to peer Head (base + 17..19).
	if (!is_guest_peer && hair_asset_id > 0 && rc == 0) {
		int64_t hmesh = 0, htex = 0;
		float hoff[3] = {0.0f, 0.16f, 0.08f};
		float hscale[3] = {1.0f, 1.0f, 1.0f};
		int cid_weld = hw_rcc_schema_class_id(sc_all, "Weld");
		if (resolve_hair_info(hair_asset_id, &hmesh, &htex, hoff, hscale) && cid_sm >= 0 && cid_weld >= 0) {
			const hw_rcc_schema_class *sc_sm = &sc_all->classes[cid_sm];
			const hw_rcc_schema_class *sc_wd = &sc_all->classes[cid_weld];
			cls_le[0] = (uint8_t)cid_part;
			cls_le[1] = (uint8_t)(cid_part >> 8);
			rc |= put_u8(out, 0xbf) | put_ref(out, base + 17u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_pt->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_pt->props[pi].name;
				if (strcmp(pn, "Anchored") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
				} else if (strcmp(pn, "CanCollide") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
				} else if (strcmp(pn, "Massless") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
				} else if ((strcmp(pn, "size") == 0 || strcmp(pn, "Size") == 0) && sc_pt->props[pi].type == 22) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 1.0f) | put_f32(out, 1.0f) | put_f32(out, 1.0f);
				} else if (strcmp(pn, "Name") == 0 && sc_pt->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 6u) | put_bytes(out, "Handle", 6u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, head_id);

			char muri[96], turi[96];
			int mn = snprintf(muri, sizeof(muri), "http://www.roblox.com/asset/?id=%lld", (long long)hmesh);
			int tn = snprintf(turi, sizeof(turi), "http://www.roblox.com/asset/?id=%lld", (long long)htex);
			cls_le[0] = (uint8_t)cid_sm;
			cls_le[1] = (uint8_t)(cid_sm >> 8);
			rc |= put_u8(out, 0xbf) | put_ref(out, base + 18u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_sm->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_sm->props[pi].name;
				if (strcmp(pn, "MeshType") == 0 && sc_sm->props[pi].type == 7) {
					rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u);
				} else if (strcmp(pn, "MeshContent") == 0 && sc_sm->props[pi].type == 61 && mn > 0) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, muri, (size_t)mn);
				} else if (strcmp(pn, "TextureContent") == 0 && sc_sm->props[pi].type == 61 && tn > 0) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, turi, (size_t)tn);
				} else if (strcmp(pn, "Scale") == 0 && sc_sm->props[pi].type == 22) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, hscale[0]) | put_f32(out, hscale[1]) |
					      put_f32(out, hscale[2]);
				} else if (strcmp(pn, "Name") == 0 && sc_sm->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "Mesh", 4u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, base + 17u);

			cls_le[0] = (uint8_t)cid_weld;
			cls_le[1] = (uint8_t)(cid_weld >> 8);
			rc |= put_u8(out, 0xbf) | put_ref(out, base + 19u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_wd->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (strcmp(pn, "C0") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, hoff[0]) | put_f32(out, hoff[1]) |
					      put_f32(out, hoff[2]) | put_u8(out, 2u);
				} else if (strcmp(pn, "C1") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 0.0f) | put_f32(out, 0.0f) | put_f32(out, 0.0f) |
					      put_u8(out, 2u);
				} else if (strcmp(pn, "Name") == 0 && sc_wd->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 8u) | put_bytes(out, "HairWeld", 8u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, base + 17u);
			for (size_t pi = 0; pi < sc_wd->prop_count && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part0") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, base + 19u) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, head_id);
				} else if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part1") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, base + 19u) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, base + 17u);
				}
			}
		}
	}

	// 5. Set Model.PrimaryPart = HumanoidRootPart and Player.Character = Character via 0xdd.
	for (size_t pi = 0; pi < sc_m->prop_count && rc == 0; pi++) {
		if (strcmp(sc_m->props[pi].name, "PrimaryPart") == 0 && sc_m->props[pi].type == 28) {
			uint8_t id_le[2] = {(uint8_t)sc_m->props[pi].id, (uint8_t)(sc_m->props[pi].id >> 8)};
			rc |= put_u8(out, 0xdd) | put_ref(out, char_id) | put_bytes(out, id_le, 2) | put_u8(out, 1) |
			      put_ref(out, hrp_id);
			break;
		}
	}
	for (size_t pi = 0; pi < sc_p->prop_count && rc == 0; pi++) {
		if (strcmp(sc_p->props[pi].name, "Character") == 0 && sc_p->props[pi].type == 28) {
			uint8_t id_le[2] = {(uint8_t)sc_p->props[pi].id, (uint8_t)(sc_p->props[pi].id >> 8)};
			rc |= put_u8(out, 0xdd) | put_ref(out, player_id) | put_bytes(out, id_le, 2) | put_u8(out, 1) |
			      put_ref(out, char_id);
			break;
		}
	}
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_peer_cframe_packet(const rcc_rooms_state *st, uint32_t slot, const float pos[3], float yaw,
                                    float walk_phase, const hw_rcc_arms *arms, hw_buf *out) {
	if (!st || !st->template_has_cframe_prop || !out) return 0;
	uint32_t base = peer_base_id(slot);
	uint8_t cf_id_le[2] = {(uint8_t)st->template_cframe_prop_id, (uint8_t)(st->template_cframe_prop_id >> 8)};
	float amp = sinf(walk_phase) * 0.65f;
	// Server-authoritative arm pose: each Arm part is posed from the session's hw_rcc_arms (the slewed
	// shoulder angle of the arm that holds a tool or was set explicitly, blended with the walk swing
	// for an arm at rest). Both arms are driven from the same state, so every peer sees the same pose.
	int rc = put_u8(out, 0xba);
	for (size_t i = 0; i < HW_ARRAY_LEN(K_PEER_PARTS) && rc == 0; i++) {
		float swing = 0.0f;
		float pivot_y = 0.0f;
		if (strcmp(K_PEER_PARTS[i].name, "Left Arm") == 0) {
			swing = arms ? hw_rcc_arm_pose_angle(arms, HW_RCC_ARM_LEFT) : amp;
			pivot_y = 0.5f;
		} else if (strcmp(K_PEER_PARTS[i].name, "Right Arm") == 0) {
			swing = arms ? hw_rcc_arm_pose_angle(arms, HW_RCC_ARM_RIGHT) : -amp;
			pivot_y = 0.5f;
		} else if (strcmp(K_PEER_PARTS[i].name, "Left Leg") == 0) {
			swing = -amp;
			pivot_y = -1.0f;
		} else if (strcmp(K_PEER_PARTS[i].name, "Right Leg") == 0) {
			swing = amp;
			pivot_y = -1.0f;
		}
		rc |= put_u8(out, 0xdd) | put_ref(out, base + K_PEER_PARTS[i].off) | put_bytes(out, cf_id_le, 2) |
		      put_u8(out, 1);
		put_rot_yx_cframe(out, pos, K_PEER_PARTS[i].dx, K_PEER_PARTS[i].dy, K_PEER_PARTS[i].dz, yaw, swing, pivot_y);
	}
	rc |= put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int build_peer_delete_packet(uint32_t slot, hw_buf *out) {
	if (!out) return 0;
	uint32_t base = peer_base_id(slot);
	// 0xb4 is ItemTypeBatchDelete: 0xb4 <u32 LE count> <ref_0> ... <ref_{count-1}>.
	int rc = put_u8(out, 0xba) | put_u8(out, 0xb4) | put_u32le(out, 2u) | put_ref(out, base + 2u) |
	         put_ref(out, base + 1u) | put_u8(out, 0x00);
	return rc ? -1 : 1;
}

static int emit_single_tool(const rcc_rooms_state *st, const hw_rcc_schema_class *tsc, int tool_cid,
                            const hw_rcc_schema_class *psc, int part_cid, uint32_t backpack_id, rcc_session *sess,
                            uint32_t *next_id, const char *tname, size_t tlen, uint8_t tool_kind, const char *icon_uri,
                            const char *mesh_uri, const char *tex_uri, const float mesh_scale[3],
                            const float grip_pos[3], const float grip_rot[9], int has_grip_rot, uint8_t handle_shape,
                            const uint8_t handle_rgb[3], const float handle_sz[3], hw_buf *pkt) {
	uint8_t tcls_le[2] = {(uint8_t)tool_cid, (uint8_t)(tool_cid >> 8)};
	uint8_t pcls_le[2] = {(uint8_t)(part_cid >= 0 ? part_cid : 0), (uint8_t)(part_cid >= 0 ? (part_cid >> 8) : 0)};
	uint32_t tool_id = (*next_id)++;
	if (sess && sess->tool_count < 16u) {
		sess->tool_ids[sess->tool_count] = tool_id;
		sess->tool_kinds[sess->tool_count] = tool_kind;
		sess->tool_count++;
	}
	int rc = put_u8(pkt, 0xbf) | put_ref(pkt, tool_id) | put_bytes(pkt, tcls_le, 2) | put_u8(pkt, 0xff);
	for (size_t pi = 0; pi < tsc->prop_count && pi < 0xff && rc == 0; pi++) {
		const char *pn = tsc->props[pi].name;
		if (strcmp(pn, "CanBeDropped") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 0);
		} else if (strcmp(pn, "Enabled") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 1);
		} else if (strcmp(pn, "RequiresHandle") == 0 && tsc->props[pi].type == 9) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, psc ? 1 : 0);
		} else if (strcmp(pn, "Grip") == 0 && tsc->props[pi].type == 27) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_f32(pkt, grip_pos[0]) | put_f32(pkt, grip_pos[1]) |
			      put_f32(pkt, grip_pos[2]);
			if (has_grip_rot) {
				rc |= put_u8(pkt, 0) | put_quat(pkt, grip_rot);
			} else {
				rc |= put_u8(pkt, 2);
			}
		} else if (strcmp(pn, "ToolTip") == 0 && tsc->props[pi].type == 2) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_str(pkt, tname, tlen);
		} else if (strcmp(pn, "TextureContent") == 0 && tsc->props[pi].type == 61 && icon_uri[0]) {
			rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 1) | put_str(pkt, icon_uri, strlen(icon_uri));
		} else if (strcmp(pn, "Name") == 0 && tsc->props[pi].type == 49) {
			size_t nl = tlen > 127 ? 127 : tlen;
			rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, (uint8_t)nl) | put_bytes(pkt, tname, nl);
		}
	}
	rc |= put_u8(pkt, 0xff) | put_ref(pkt, backpack_id);
	if (psc) {
		uint32_t handle_id = (*next_id)++;
		rc |= put_u8(pkt, 0xbf) | put_ref(pkt, handle_id) | put_bytes(pkt, pcls_le, 2) | put_u8(pkt, 0xff);
		for (size_t pi = 0; pi < psc->prop_count && pi < 0xff && rc == 0; pi++) {
			const char *pn = psc->props[pi].name;
			if (strcmp(pn, "shape") == 0 && psc->props[pi].type == 7) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_varint(pkt, handle_shape);
			} else if (strcmp(pn, "Anchored") == 0 && psc->props[pi].type == 9) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 0u);
			} else if (strcmp(pn, "CanCollide") == 0 && psc->props[pi].type == 9) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 0u);
			} else if (strcmp(pn, "Color3uint8") == 0 && psc->props[pi].type == 20) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_bytes(pkt, handle_rgb, 3);
			} else if (strcmp(pn, "size") == 0 && psc->props[pi].type == 22) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_f32(pkt, handle_sz[0]) | put_f32(pkt, handle_sz[1]) |
				      put_f32(pkt, handle_sz[2]);
			} else if (strcmp(pn, "Name") == 0 && psc->props[pi].type == 49) {
				rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 6u) | put_bytes(pkt, "Handle", 6u);
			}
		}
		rc |= put_u8(pkt, 0xff) | put_ref(pkt, tool_id);
		int sm_cid = mesh_uri[0] ? hw_rcc_schema_class_id(&st->schema, "SpecialMesh") : -1;
		if (sm_cid >= 0) {
			const hw_rcc_schema_class *smsc = &st->schema.classes[sm_cid];
			uint8_t smcls_le[2] = {(uint8_t)sm_cid, (uint8_t)(sm_cid >> 8)};
			uint32_t sm_id = (*next_id)++;
			rc |= put_u8(pkt, 0xbf) | put_ref(pkt, sm_id) | put_bytes(pkt, smcls_le, 2) | put_u8(pkt, 0xff);
			for (size_t pi = 0; pi < smsc->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = smsc->props[pi].name;
				if (strcmp(pn, "MeshType") == 0 && smsc->props[pi].type == 7) {
					rc |= put_u8(pkt, (uint8_t)pi) | put_varint(&(*pkt), 5u);
				} else if (strcmp(pn, "MeshContent") == 0 && smsc->props[pi].type == 61) {
					rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 1) | put_str(pkt, mesh_uri, strlen(mesh_uri));
				} else if (strcmp(pn, "TextureContent") == 0 && smsc->props[pi].type == 61 && tex_uri[0]) {
					rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 1) | put_str(pkt, tex_uri, strlen(tex_uri));
				} else if (strcmp(pn, "Scale") == 0 && smsc->props[pi].type == 22) {
					rc |= put_u8(pkt, (uint8_t)pi) | put_f32(pkt, mesh_scale[0]) | put_f32(pkt, mesh_scale[1]) |
					      put_f32(pkt, mesh_scale[2]);
				} else if (strcmp(pn, "Name") == 0 && smsc->props[pi].type == 49) {
					rc |= put_u8(pkt, (uint8_t)pi) | put_u8(pkt, 4u) | put_bytes(pkt, "Mesh", 4u);
				}
			}
			rc |= put_u8(pkt, 0xff) | put_ref(pkt, handle_id);
		}
	}
	return rc;
}

static int prop_name_contains_ci(const char *s, size_t len, const char *needle) {
	size_t nlen = strlen(needle);
	if (!s || nlen == 0 || len < nlen) return 0;
	for (size_t i = 0; i + nlen <= len; i++) {
		size_t j = 0;
		for (; j < nlen; j++) {
			unsigned char a = (unsigned char)s[i + j];
			unsigned char b = (unsigned char)needle[j];
			if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
			if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
			if (a != b) break;
		}
		if (j == nlen) return 1;
	}
	return 0;
}

static int build_place_backpack_tools_packet(const rcc_rooms_state *st, const hw_rcc_place *place, uint32_t backpack_id,
                                             rcc_session *sess, hw_buf *out) {
	if (!st || !st->schema_loaded || !place || !backpack_id || !out) return 0;
	int tool_cid = hw_rcc_schema_class_id(&st->schema, "Tool");
	int part_cid = hw_rcc_schema_class_id(&st->schema, "Part");
	if (tool_cid < 0) return 0;
	const hw_rcc_schema_class *tsc = &st->schema.classes[tool_cid];
	const hw_rcc_schema_class *psc = part_cid >= 0 ? &st->schema.classes[part_cid] : NULL;
	hw_buf pkt = {0};
	int rc = put_u8(&pkt, 0xba);
	size_t n = 0;
	uint32_t next_id = 0x50000001u;
	uint32_t kind_mask = 0u;
	for (size_t i = 0; i < place->instance_count && rc == 0 && n < 16; i++) {
		const hw_rcc_instance *in = &place->instances[i];
		if (in->ref < 0 || in->parent < 0) continue;
		const hw_rcc_class *c = hw_rcc_place_class(place, in->class_id);
		const hw_rcc_class *pc = hw_rcc_place_class(place, place->instances[in->parent].class_id);
		if (!c || !pc || !c->name || !pc->name) continue;
		if (place->instances[in->parent].parent != -1) continue;
		int match = (strcmp(pc->name, "Hopper") == 0 && strcmp(c->name, "HopperBin") == 0) ||
		            (strcmp(pc->name, "StarterPack") == 0 &&
		             (strcmp(c->name, "HopperBin") == 0 || strcmp(c->name, "Tool") == 0));
		if (!match) continue;
		const char *raw_name = "Tool";
		size_t raw_len = 4;
		for (size_t j = 0; j < in->prop_count; j++) {
			if (strcmp(in->props[j].name, "Name") == 0 && in->props[j].type == HW_RCC_PT_STRING &&
			    in->props[j].raw_len > 0) {
				raw_name = (const char *)in->props[j].raw;
				raw_len = in->props[j].raw_len;
				break;
			}
		}
		const char *tname = raw_name;
		size_t tlen = raw_len;
		uint8_t tool_kind = RCC_TOOL_NONE;
		const char *icon_uri = "";
		const char *mesh_uri = "";
		const char *tex_uri = "";
		float mesh_scale[3] = {1.0f, 1.0f, 1.0f};
		float grip_pos[3] = {0.0f, 0.0f, 0.0f};
		float grip_rot[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
		int has_grip_rot = 0;
		uint8_t handle_shape = 1u;
		uint8_t handle_rgb[3] = {163, 162, 165};
		float handle_sz[3] = {0.6f, 0.6f, 1.8f};
		if ((raw_len == 8 && memcmp(raw_name, "GameTool", 8) == 0) ||
		    (raw_len == 11 && memcmp(raw_name, "LinkedSword", 11) == 0) ||
		    (raw_len == 5 && memcmp(raw_name, "Sword", 5) == 0) ||
		    (raw_len == 9 && memcmp(raw_name, "Darkheart", 9) == 0) ||
		    (raw_len == 10 && memcmp(raw_name, "Venomshank", 10) == 0) ||
		    (raw_len == 8 && memcmp(raw_name, "Illumina", 8) == 0) ||
		    (raw_len == 9 && memcmp(raw_name, "Windforce", 9) == 0) ||
		    (raw_len == 9 && memcmp(raw_name, "Firebrand", 9) == 0) ||
		    (raw_len == 11 && memcmp(raw_name, "Ghostwalker", 11) == 0) ||
		    (raw_len == 9 && memcmp(raw_name, "IceDagger", 9) == 0)) {
			if (raw_len == 8 && memcmp(raw_name, "GameTool", 8) == 0) {
				tname = "Classic Sword";
				tlen = 13;
			}
			icon_uri = "rbxasset://Textures/Sword128.png";
			mesh_uri = "http://www.roblox.com/asset/?id=12221720";
			tex_uri = "http://www.roblox.com/asset/?id=12224218";
			handle_rgb[0] = 163;
			handle_rgb[1] = 162;
			handle_rgb[2] = 165;
			handle_sz[0] = 1.0f;
			handle_sz[1] = 0.8f;
			handle_sz[2] = 4.0f;
			grip_pos[0] = 0.0f;
			grip_pos[1] = 0.0f;
			grip_pos[2] = -1.5f;
			// Upright LinkedSword grip: Right=(0,1,0), Up=(0,0,1), Back=(1,0,0).
			grip_rot[0] = 0.0f;
			grip_rot[1] = 0.0f;
			grip_rot[2] = 1.0f;
			grip_rot[3] = 1.0f;
			grip_rot[4] = 0.0f;
			grip_rot[5] = 0.0f;
			grip_rot[6] = 0.0f;
			grip_rot[7] = 1.0f;
			grip_rot[8] = 0.0f;
			has_grip_rot = 1;
			tool_kind = RCC_TOOL_SWORD;
		} else if ((raw_len == 9 && memcmp(raw_name, "Slingshot", 9) == 0) ||
		           (raw_len == 15 && memcmp(raw_name, "LinkedSlingshot", 15) == 0)) {
			tname = "Slingshot";
			tlen = 9;
			icon_uri = "rbxasset://Textures/Slingshot.png";
			mesh_uri = "http://www.roblox.com/asset/?id=12221626";
			mesh_scale[0] = 0.5f;
			mesh_scale[1] = 0.5f;
			mesh_scale[2] = 0.5f;
			handle_rgb[0] = 105;
			handle_rgb[1] = 64;
			handle_rgb[2] = 40;
			handle_sz[0] = 2.0f;
			handle_sz[1] = 2.4f;
			handle_sz[2] = 1.0f;
			grip_pos[0] = 0.0f;
			grip_pos[1] = -0.7f;
			grip_pos[2] = 0.0f;
			tool_kind = RCC_TOOL_SLINGSHOT;
		} else if ((raw_len == 6 && memcmp(raw_name, "Rocket", 6) == 0) ||
		           (raw_len == 14 && memcmp(raw_name, "RocketLauncher", 14) == 0) ||
		           (raw_len == 20 && memcmp(raw_name, "LinkedRocketLauncher", 20) == 0)) {
			tname = "Rocket Launcher";
			tlen = 15;
			icon_uri = "rbxasset://Textures/Rocket.png";
			mesh_uri = "http://www.roblox.com/asset/?id=168894022";
			tex_uri = "http://www.roblox.com/asset/?id=168893936";
			mesh_scale[0] = 0.75f;
			mesh_scale[1] = 0.75f;
			mesh_scale[2] = 0.75f;
			handle_rgb[0] = 99;
			handle_rgb[1] = 95;
			handle_rgb[2] = 98;
			handle_sz[0] = 1.0f;
			handle_sz[1] = 1.0f;
			handle_sz[2] = 4.0f;
			grip_pos[0] = 0.05f;
			grip_pos[1] = -0.55f;
			grip_pos[2] = -0.70f;
			has_grip_rot = 0;
			tool_kind = RCC_TOOL_ROCKET;
		} else if ((raw_len == 18 && memcmp(raw_name, "LinkedPaintballGun", 18) == 0) ||
		           (raw_len == 12 && memcmp(raw_name, "PaintballGun", 12) == 0)) {
			tname = "Paintball Gun";
			tlen = 13;
			icon_uri = "rbxasset://Textures/PaintballIcon.png";
			mesh_uri = "http://www.roblox.com/asset/?id=998137795";
			mesh_scale[0] = 0.75f;
			mesh_scale[1] = 0.75f;
			mesh_scale[2] = 0.75f;
			handle_rgb[0] = 27;
			handle_rgb[1] = 42;
			handle_rgb[2] = 53;
			handle_sz[0] = 3.0f;
			handle_sz[1] = 2.0f;
			handle_sz[2] = 1.0f;
			grip_pos[0] = -0.4f;
			grip_pos[1] = -0.5f;
			grip_pos[2] = -0.07f;
			tool_kind = RCC_TOOL_PAINTBALL;
		} else if ((raw_len == 12 && memcmp(raw_name, "LinkedTrowel", 12) == 0) ||
		           (raw_len == 6 && memcmp(raw_name, "Trowel", 6) == 0)) {
			tname = "Trowel";
			tlen = 6;
			icon_uri = "rbxasset://Textures/Wall.png";
			mesh_uri = "http://www.roblox.com/asset/?id=12221793";
			tex_uri = "http://www.roblox.com/asset/?id=12229499";
			mesh_scale[0] = 1.0f;
			mesh_scale[1] = 1.0f;
			mesh_scale[2] = 1.0f;
			handle_rgb[0] = 163;
			handle_rgb[1] = 162;
			handle_rgb[2] = 165;
			handle_sz[0] = 1.0f;
			handle_sz[1] = 4.4f;
			handle_sz[2] = 1.0f;
			grip_pos[0] = 0.0f;
			grip_pos[1] = -1.3f;
			grip_pos[2] = 0.0f;
			has_grip_rot = 0;
			tool_kind = RCC_TOOL_TROWEL;
		} else if ((raw_len == 14 && memcmp(raw_name, "LinkedTimebomb", 14) == 0) ||
		           (raw_len == 8 && memcmp(raw_name, "Timebomb", 8) == 0) ||
		           (raw_len == 4 && strncasecmp(raw_name, "Bomb", 4) == 0)) {
			tname = "Timebomb";
			tlen = 8;
			icon_uri = "rbxasset://Textures/Bomb.png";
			mesh_uri = "http://www.roblox.com/asset/?id=11563093";
			tex_uri = "http://www.roblox.com/asset/?id=11563076";
			mesh_scale[0] = 0.8f;
			mesh_scale[1] = 0.8f;
			mesh_scale[2] = 0.8f;
			handle_shape = 0u;
			handle_rgb[0] = 27;
			handle_rgb[1] = 42;
			handle_rgb[2] = 53;
			handle_sz[0] = 1.6f;
			handle_sz[1] = 1.6f;
			handle_sz[2] = 1.6f;
			tool_kind = RCC_TOOL_TIMEBOMB;
		} else if ((raw_len == 15 && memcmp(raw_name, "LinkedSuperball", 15) == 0) ||
		           (raw_len == 9 && memcmp(raw_name, "Superball", 9) == 0)) {
			tname = "Superball";
			tlen = 9;
			icon_uri = "rbxasset://Textures/Superball.png";
			handle_shape = 0u;
			handle_rgb[0] = 196;
			handle_rgb[1] = 40;
			handle_rgb[2] = 28;
			handle_sz[0] = 1.4f;
			handle_sz[1] = 1.4f;
			handle_sz[2] = 1.4f;
			tool_kind = RCC_TOOL_SUPERBALL;
		} else if (raw_len == 12 && memcmp(raw_name, "ClassicSword", 12) == 0) {
			tname = "Sword";
			tlen = 5;
			icon_uri = "rbxasset://Textures/Sword128.png";
			mesh_uri = "http://www.roblox.com/asset/?id=12221720";
			tex_uri = "http://www.roblox.com/asset/?id=12224218";
			handle_sz[0] = 1.0f;
			handle_sz[1] = 0.4f;
			handle_sz[2] = 3.5f;
			grip_pos[2] = -1.5f;
			grip_rot[0] = 0.0f;
			grip_rot[1] = 0.0f;
			grip_rot[2] = 1.0f;
			grip_rot[3] = 1.0f;
			grip_rot[4] = 0.0f;
			grip_rot[5] = 0.0f;
			grip_rot[6] = 0.0f;
			grip_rot[7] = 1.0f;
			grip_rot[8] = 0.0f;
			has_grip_rot = 1;
			tool_kind = RCC_TOOL_SWORD;
		} else if (prop_name_contains_ci(raw_name, raw_len, "snowball")) {
			handle_shape = 0u;
			handle_rgb[0] = 242;
			handle_rgb[1] = 243;
			handle_rgb[2] = 243;
			handle_sz[0] = 1.0f;
			handle_sz[1] = 1.0f;
			handle_sz[2] = 1.0f;
			tool_kind = RCC_TOOL_SNOWBALL;
		} else if (prop_name_contains_ci(raw_name, raw_len, "superjump")) {
			handle_rgb[0] = 13;
			handle_rgb[1] = 105;
			handle_rgb[2] = 172;
			handle_sz[0] = 1.0f;
			handle_sz[1] = 1.0f;
			handle_sz[2] = 1.5f;
			tool_kind = RCC_TOOL_SUPERJUMP;
		} else if (prop_name_contains_ci(raw_name, raw_len, "teleport")) {
			handle_rgb[0] = 107;
			handle_rgb[1] = 50;
			handle_rgb[2] = 124;
			handle_sz[0] = 0.8f;
			handle_sz[1] = 1.2f;
			handle_sz[2] = 0.8f;
			tool_kind = RCC_TOOL_TELEPORT;
		} else if (prop_name_contains_ci(raw_name, raw_len, "torch")) {
			handle_rgb[0] = 105;
			handle_rgb[1] = 64;
			handle_rgb[2] = 40;
			handle_sz[0] = 0.5f;
			handle_sz[1] = 2.6f;
			handle_sz[2] = 0.5f;
			tool_kind = RCC_TOOL_TORCH;
		} else if (prop_name_contains_ci(raw_name, raw_len, "sled")) {
			handle_rgb[0] = 196;
			handle_rgb[1] = 40;
			handle_rgb[2] = 28;
			handle_sz[0] = 1.8f;
			handle_sz[1] = 0.4f;
			handle_sz[2] = 3.2f;
			tool_kind = RCC_TOOL_SLED;
		} else {
			HW_INFO("rcc", "backpack tool '%.*s' has no server-side handler (may rely on client-side Lua scripts)",
			        (int)raw_len, raw_name);
			tool_kind = RCC_TOOL_NONE;
		}
		// Keep SFOTH/custom sword visuals intact when the place defines its own Handle/SpecialMesh assets.
		if (tool_kind == RCC_TOOL_SWORD && raw_len != 8 && raw_len != 11 && raw_len != 5) {
			for (size_t ci = 0; ci < place->instance_count; ci++) {
				const hw_rcc_instance *ch = &place->instances[ci];
				if (ch->ref < 0 || ch->parent != in->ref) continue;
				const hw_rcc_class *chc = hw_rcc_place_class(place, ch->class_id);
				if (!chc || !chc->name || strcmp(chc->name, "Part") != 0) continue;
				for (size_t mi = 0; mi < place->instance_count; mi++) {
					const hw_rcc_instance *ms = &place->instances[mi];
					if (ms->ref < 0 || ms->parent != ch->ref) continue;
					const hw_rcc_class *msc = hw_rcc_place_class(place, ms->class_id);
					if (!msc || !msc->name || strcmp(msc->name, "SpecialMesh") != 0) continue;
					for (size_t pj = 0; pj < ms->prop_count; pj++) {
						if (strcmp(ms->props[pj].name, "MeshId") == 0 && ms->props[pj].type == HW_RCC_PT_STRING &&
						    ms->props[pj].raw_len > 0) {
							mesh_uri = (const char *)ms->props[pj].raw;
						} else if (strcmp(ms->props[pj].name, "TextureId") == 0 &&
						           ms->props[pj].type == HW_RCC_PT_STRING && ms->props[pj].raw_len > 0) {
							tex_uri = (const char *)ms->props[pj].raw;
						}
					}
					break;
				}
				break;
			}
		}
		kind_mask |= (1u << tool_kind);
		rc |= emit_single_tool(st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, tname, tlen, tool_kind,
		                       icon_uri, mesh_uri, tex_uri, mesh_scale, grip_pos, grip_rot, has_grip_rot, handle_shape,
		                       handle_rgb, handle_sz, &pkt);
		n++;
	}
	// Guarantee all 6 classic Brickbattle tools in Crossroads (1818) and Doomspire Brickbattle (1215581239).
	int is_crossroads = (sess && sess->room &&
	                     (strcmp(sess->room->place_name, "1818") == 0 ||
	                      strcmp(sess->room->place_name, "1215581239") == 0 ||
	                      strcasestr(sess->room->place_name, "crossroads") != NULL ||
	                      strcasestr(sess->room->title, "crossroads") != NULL ||
	                      strcasestr(sess->room->place_name, "doomspire") != NULL ||
	                      strcasestr(sess->room->title, "doomspire") != NULL));
	if (is_crossroads && rc == 0) {
		static const float id_rot[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
		static const float sw_rot[9] = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
		static const float one_sc[3] = {1.0f, 1.0f, 1.0f};
		if (!(kind_mask & (1u << RCC_TOOL_SWORD)) && n < 16) {
			static const float gp[3] = {0.0f, 0.0f, -1.5f};
			static const uint8_t rgb[3] = {163, 162, 165};
			static const float sz[3] = {1.0f, 0.8f, 4.0f};
			rc |= emit_single_tool(
			    st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Classic Sword", 13, RCC_TOOL_SWORD,
			    "rbxasset://Textures/Sword128.png", "http://www.roblox.com/asset/?id=12221720",
			    "http://www.roblox.com/asset/?id=12224218", one_sc, gp, sw_rot, 1, 1u, rgb, sz, &pkt);
			n++;
		}
		if (!(kind_mask & (1u << RCC_TOOL_SLINGSHOT)) && n < 16) {
			static const float gp[3] = {0.0f, -0.7f, 0.0f};
			static const float sling_sc[3] = {0.5f, 0.5f, 0.5f};
			static const uint8_t rgb[3] = {105, 64, 40};
			static const float sz[3] = {2.0f, 2.4f, 1.0f};
			rc |= emit_single_tool(st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Slingshot", 9,
			                       RCC_TOOL_SLINGSHOT, "rbxasset://Textures/Slingshot.png",
			                       "http://www.roblox.com/asset/?id=12221626", "", sling_sc, gp, id_rot, 0, 1u, rgb, sz,
			                       &pkt);
			n++;
		}
		if (!(kind_mask & (1u << RCC_TOOL_ROCKET)) && n < 16) {
			static const float gp[3] = {0.05f, -0.55f, -0.70f};
			static const float rl_sc[3] = {0.75f, 0.75f, 0.75f};
			static const uint8_t rgb[3] = {99, 95, 98};
			static const float sz[3] = {1.0f, 1.0f, 4.0f};
			rc |= emit_single_tool(
			    st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Rocket Launcher", 15, RCC_TOOL_ROCKET,
			    "rbxasset://Textures/Rocket.png", "http://www.roblox.com/asset/?id=168894022",
			    "http://www.roblox.com/asset/?id=168893936", rl_sc, gp, id_rot, 0, 1u, rgb, sz, &pkt);
			n++;
		}
		if (!(kind_mask & (1u << RCC_TOOL_SUPERBALL)) && n < 16) {
			static const float gp[3] = {0.0f, 0.0f, 0.0f};
			static const uint8_t rgb[3] = {196, 40, 28};
			static const float sz[3] = {1.4f, 1.4f, 1.4f};
			rc |= emit_single_tool(st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Superball", 9,
			                       RCC_TOOL_SUPERBALL, "rbxasset://Textures/Superball.png", "", "", one_sc, gp, id_rot,
			                       0, 0u, rgb, sz, &pkt);
			n++;
		}
		if (!(kind_mask & (1u << RCC_TOOL_TIMEBOMB)) && n < 16) {
			static const float gp[3] = {0.0f, 0.0f, 0.0f};
			static const float tb_sc[3] = {0.8f, 0.8f, 0.8f};
			static const uint8_t rgb[3] = {27, 42, 53};
			static const float sz[3] = {1.6f, 1.6f, 1.6f};
			rc |= emit_single_tool(st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Timebomb", 8,
			                       RCC_TOOL_TIMEBOMB, "rbxasset://Textures/Bomb.png",
			                       "http://www.roblox.com/asset/?id=11563093",
			                       "http://www.roblox.com/asset/?id=11563076", tb_sc, gp, id_rot, 0, 0u, rgb, sz, &pkt);
			n++;
		}
		if (!(kind_mask & (1u << RCC_TOOL_TROWEL)) && n < 16) {
			static const float gp[3] = {0.0f, -1.3f, 0.0f};
			static const float tr_sc[3] = {1.0f, 1.0f, 1.0f};
			static const uint8_t rgb[3] = {163, 162, 165};
			static const float sz[3] = {1.0f, 4.4f, 1.0f};
			rc |= emit_single_tool(st, tsc, tool_cid, psc, part_cid, backpack_id, sess, &next_id, "Trowel", 6,
			                       RCC_TOOL_TROWEL, "rbxasset://Textures/Wall.png",
			                       "http://www.roblox.com/asset/?id=12221793",
			                       "http://www.roblox.com/asset/?id=12229499", tr_sc, gp, id_rot, 0, 1u, rgb, sz, &pkt);
			n++;
		}
	}
	rc |= put_u8(&pkt, 0x00);
	if (rc == 0 && n > 0) {
		rc = put_bytes(out, hw_buf_head(&pkt), hw_buf_avail(&pkt));
	}
	hw_buf_free(&pkt);
	return rc ? -1 : (int)n;
}

static int64_t resolve_clothing_texture_id(int64_t asset_id) {
	switch (asset_id) {
	case 144076436LL:
		return 144076435LL;
	case 144076358LL:
		return 144076357LL;
	case 144076511LL:
	case 144076512LL:
		return 144076511LL;
	case 144076760LL:
		return 144076759LL;
	default:
		return asset_id;
	}
}

static void rcc_pg_result_free(hw_app_pg_result *res) {
	if (!res) return;
	for (size_t i = 0; i < res->row_count; i++) {
		for (size_t j = 0; j < res->rows[i].col_count; j++) free(res->rows[i].cols[j]);
		free(res->rows[i].cols);
	}
	free(res->rows);
	memset(res, 0, sizeof(*res));
}

static uint16_t parse_json_u16_key(const char *json, const char *key, uint16_t fallback) {
	if (!json || !key) return fallback;
	const char *p = strstr(json, key);
	if (!p) return fallback;
	p += strlen(key);
	while (*p == ' ' || *p == '\t' || *p == ':' || *p == '"') p++;
	if (*p < '0' || *p > '9') return fallback;
	long v = strtol(p, NULL, 10);
	return (v > 0 && v < 65535) ? (uint16_t)v : fallback;
}

static int64_t parse_wearing_clothing_id(const char *json, const char *type_token, int64_t fallback) {
	if (!json || !type_token) return fallback;
	const char *hit = strstr(json, type_token);
	if (!hit) return fallback;
	// Find the nearest preceding "id": inside the same JSON object.
	const char *obj_start = hit;
	while (obj_start > json && *obj_start != '{') obj_start--;
	const char *idp = strstr(obj_start, "\"id\"");
	if (!idp || idp > hit) return fallback;
	idp += 4;
	while (*idp == ' ' || *idp == '\t' || *idp == ':' || *idp == '"') idp++;
	if (*idp < '0' || *idp > '9') return fallback;
	long long id = strtoll(idp, NULL, 10);
	return (id > 0) ? resolve_clothing_texture_id((int64_t)id) : fallback;
}

static int put_f64(hw_buf *b, double x) {
	uint64_t u;
	memcpy(&u, &x, sizeof(u));
	uint8_t le[8] = {(uint8_t)u,         (uint8_t)(u >> 8),  (uint8_t)(u >> 16), (uint8_t)(u >> 24),
	                 (uint8_t)(u >> 32), (uint8_t)(u >> 40), (uint8_t)(u >> 48), (uint8_t)(u >> 56)};
	return put_bytes(b, le, 8);
}

static int64_t parse_wearing_hair_id(const char *json, int64_t fallback) {
	if (!json || !json[0]) return fallback;
	const char *hit = strstr(json, "\"HairAccessory\"");
	if (!hit) hit = strstr(json, "\"hair\"");
	if (hit) {
		const char *obj_start = hit;
		while (obj_start > json && *obj_start != '{') obj_start--;
		const char *idp = strstr(obj_start, "\"id\"");
		if (idp && idp < hit) {
			idp += 4;
			while (*idp == ' ' || *idp == '\t' || *idp == ':' || *idp == '"') idp++;
			if (*idp >= '0' && *idp <= '9') {
				long long id = strtoll(idp, NULL, 10);
				if (id > 0) return (int64_t)id;
			}
		}
	}
	if (strstr(json, "62724852")) return 62724852LL;
	if (strstr(json, "62234425")) return 62724852LL;
	if (strstr(json, "63690008")) return 63690008LL;
	return fallback;
}

static int resolve_hair_info(int64_t hair_asset_id, int64_t *hmesh, int64_t *htex, float offset[3], float scale[3]) {
	if (!hmesh || !htex || !offset || !scale) return 0;
	if (hair_asset_id == 62724852LL || hair_asset_id == 62234425LL) {
		// Real Chestnut Bun (Kate Hair) asset 62724852 verified from roblox.in.net/asset/?id=62724852.
		// Raised to R15 head crown delta (C0 Head.HairAttachment Y=0.60, centered Z).
		*hmesh = 81642452LL;
		*htex = 6858317942LL;
		offset[0] = 0.0f;
		offset[1] = 0.46f;
		offset[2] = 0.0f;
		scale[0] = 1.0f;
		scale[1] = 1.0f;
		scale[2] = 1.0f;
		return 1;
	}
	if (hair_asset_id == 63690008LL) {
		*hmesh = 83293901LL;
		*htex = 6858317867LL;
		offset[0] = 0.0f;
		offset[1] = 0.48f;
		offset[2] = -0.02f;
		scale[0] = 1.0f;
		scale[1] = 1.0f;
		scale[2] = 1.0f;
		return 1;
	}
	return 0;
}

static int build_local_appearance_packet(const rcc_rooms_state *st, int is_guest, int64_t shirt_tex_id,
                                         int64_t pants_tex_id, int64_t hair_asset_id, const uint16_t body_colors[6],
                                         hw_buf *out) {
	if (!st || !st->schema_loaded || !out) return 0;
	int rc = put_u8(out, 0xba);
	size_t n = 0;

	// Destroy any rounded R15/Woman/Man CharacterMesh instances (0xb4 count=1 per ref).
	for (uint8_t cm = 0; cm < st->template_charmesh_count; cm++) {
		if (st->template_charmesh_ids[cm] != 0) {
			rc |= put_u8(out, 0xb4) | put_u32le(out, 1u) | put_ref(out, st->template_charmesh_ids[cm]);
			n++;
		}
	}

	// template.replay (R15 "johncoinbase") baked instance IDs verified from event 52/55/56:
	//   Always remove Accessory(21056) (private mesh redirected to a giant head blob -> 2 heads!),
	//   ShirtGraphic(21273), and FaceControls(21068) for both guests and signed-in users.
	rc |= put_u8(out, 0xb4) | put_u32le(out, 3u) | put_ref(out, 21056u) | put_ref(out, 21273u) | put_ref(out, 21068u);
	n += 3;

	// Replace #Head(21069) private MeshContent (115222697710464 -> 401) with bundled head.mesh,
	// clear its baked tan TextureContent (id=5055), and attach the classic smile Decal.
	{
		static const uint8_t K_MP_MESH_ID[2] = {(uint8_t)5051u, (uint8_t)(5051u >> 8)};
		static const char K_HEAD_MESH_URI[] = "rbxasset://avatar/heads/head.mesh";
		rc |= put_u8(out, 0xdd) | put_ref(out, 21069u) | put_bytes(out, K_MP_MESH_ID, 2) | put_u8(out, 1u) |
		      put_u8(out, 1u) | put_u8(out, 0u) | put_str(out, K_HEAD_MESH_URI, sizeof(K_HEAD_MESH_URI) - 1u);
		n++;

		static const uint8_t K_MP_TEX_ID[2] = {(uint8_t)5055u, (uint8_t)(5055u >> 8)};
		rc |= put_u8(out, 0xdd) | put_ref(out, 21069u) | put_bytes(out, K_MP_TEX_ID, 2) | put_u8(out, 1u) |
		      put_u8(out, 0u);
		n++;

		// Attach classic smile Decal to #Head(21069) via 0xbf (Decal cid=180).
		int decal_cid = hw_rcc_schema_class_id(&st->schema, "Decal");
		if (decal_cid >= 0) {
			static const char K_FACE_URI[] = "rbxasset://textures/face.png";
			const hw_rcc_schema_class *dsc = &st->schema.classes[decal_cid];
			uint8_t dcls_le[2] = {(uint8_t)decal_cid, (uint8_t)(decal_cid >> 8)};
			// Use a dedicated ID well above RCC_PEER_ID_BASE (0x40000000) so it never collides with peer 0 Player.
			rc |= put_u8(out, 0xbf) | put_ref(out, 0x4f000001u) | put_bytes(out, dcls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < dsc->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = dsc->props[pi].name;
				if (strcmp(pn, "TextureContent") == 0 && dsc->props[pi].type == 61) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) |
					      put_str(out, K_FACE_URI, sizeof(K_FACE_URI) - 1u);
				} else if (strcmp(pn, "Face") == 0 && dsc->props[pi].type == 7) {
					rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u);
				} else if (strcmp(pn, "Name") == 0 && dsc->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "face", 4u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, 21069u);
			n++;
		}
	}

	// Attach equipped Hair (Chestnut Bun 62724852 / Pal Hair 63690008) welded to #Head(21069).
	if (!is_guest && hair_asset_id > 0) {
		int64_t hmesh = 0, htex = 0;
		float hoff[3] = {0.0f, 0.16f, 0.08f};
		float hscale[3] = {1.0f, 1.0f, 1.0f};
		(void)resolve_hair_info(hair_asset_id, &hmesh, &htex, hoff, hscale);
		float hox = hoff[0], hoy = hoff[1], hoz = hoff[2];
		float hsx = hscale[0], hsy = hscale[1], hsz = hscale[2];
		int cid_part = hw_rcc_schema_class_id(&st->schema, "Part");
		int cid_sm = hw_rcc_schema_class_id(&st->schema, "SpecialMesh");
		int cid_weld = hw_rcc_schema_class_id(&st->schema, "Weld");
		if (hmesh > 0 && cid_part >= 0 && cid_sm >= 0 && cid_weld >= 0 && rc == 0) {
			const hw_rcc_schema_class *sc_pt = &st->schema.classes[cid_part];
			const hw_rcc_schema_class *sc_sm = &st->schema.classes[cid_sm];
			const hw_rcc_schema_class *sc_wd = &st->schema.classes[cid_weld];
			uint8_t cls_le[2] = {(uint8_t)cid_part, (uint8_t)(cid_part >> 8)};
			rc |= put_u8(out, 0xbf) | put_ref(out, 0x4f000010u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_pt->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_pt->props[pi].name;
				if (strcmp(pn, "Anchored") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
				} else if (strcmp(pn, "CanCollide") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 0u);
				} else if (strcmp(pn, "Massless") == 0 && sc_pt->props[pi].type == 9) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u);
				} else if ((strcmp(pn, "size") == 0 || strcmp(pn, "Size") == 0) && sc_pt->props[pi].type == 22) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 1.0f) | put_f32(out, 1.0f) | put_f32(out, 1.0f);
				} else if (strcmp(pn, "Name") == 0 && sc_pt->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 6u) | put_bytes(out, "Handle", 6u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, 21069u);
			n++;

			char muri[96], turi[96];
			int mn = snprintf(muri, sizeof(muri), "http://www.roblox.com/asset/?id=%lld", (long long)hmesh);
			int tn = snprintf(turi, sizeof(turi), "http://www.roblox.com/asset/?id=%lld", (long long)htex);
			cls_le[0] = (uint8_t)cid_sm;
			cls_le[1] = (uint8_t)(cid_sm >> 8);
			rc |= put_u8(out, 0xbf) | put_ref(out, 0x4f000011u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_sm->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_sm->props[pi].name;
				if (strcmp(pn, "MeshType") == 0 && sc_sm->props[pi].type == 7) {
					rc |= put_u8(out, (uint8_t)pi) | put_varint(out, 5u); // FileMesh
				} else if (strcmp(pn, "MeshContent") == 0 && sc_sm->props[pi].type == 61 && mn > 0) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, muri, (size_t)mn);
				} else if (strcmp(pn, "TextureContent") == 0 && sc_sm->props[pi].type == 61 && tn > 0) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 1u) | put_str(out, turi, (size_t)tn);
				} else if (strcmp(pn, "Scale") == 0 && sc_sm->props[pi].type == 22) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, hsx) | put_f32(out, hsy) | put_f32(out, hsz);
				} else if (strcmp(pn, "Name") == 0 && sc_sm->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 4u) | put_bytes(out, "Mesh", 4u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, 0x4f000010u);
			n++;

			cls_le[0] = (uint8_t)cid_weld;
			cls_le[1] = (uint8_t)(cid_weld >> 8);
			rc |= put_u8(out, 0xbf) | put_ref(out, 0x4f000012u) | put_bytes(out, cls_le, 2) | put_u8(out, 0xff);
			for (size_t pi = 0; pi < sc_wd->prop_count && pi < 0xff && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (strcmp(pn, "C0") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, hox) | put_f32(out, hoy) | put_f32(out, hoz) |
					      put_u8(out, 2u);
				} else if (strcmp(pn, "C1") == 0 && sc_wd->props[pi].type == 27) {
					rc |= put_u8(out, (uint8_t)pi) | put_f32(out, 0.0f) | put_f32(out, 0.0f) | put_f32(out, 0.0f) |
					      put_u8(out, 2u);
				} else if (strcmp(pn, "Name") == 0 && sc_wd->props[pi].type == 49) {
					rc |= put_u8(out, (uint8_t)pi) | put_u8(out, 8u) | put_bytes(out, "HairWeld", 8u);
				}
			}
			rc |= put_u8(out, 0xff) | put_ref(out, 0x4f000010u);
			n++;

			for (size_t pi = 0; pi < sc_wd->prop_count && rc == 0; pi++) {
				const char *pn = sc_wd->props[pi].name;
				if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part0") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, 0x4f000012u) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, 21069u);
					n++;
				} else if (sc_wd->props[pi].type == 28 && strcmp(pn, "Part1") == 0) {
					uint8_t pid_le[2] = {(uint8_t)sc_wd->props[pi].id, (uint8_t)(sc_wd->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, 0x4f000012u) | put_bytes(out, pid_le, 2) | put_u8(out, 1u) |
					      put_ref(out, 0x4f000010u);
					n++;
				}
			}
		}
	}

	// Recolor all 15 R15 MeshParts directly (MeshPart.Color3uint8 id=5081, type=20).
	static const struct {
		uint32_t id;
		uint8_t slot;
	} K_TEMPLATE_PARTS[15] = {
	    {21069u, 0u}, {21164u, 1u}, {21165u, 1u}, {21090u, 2u}, {21091u, 2u}, {21092u, 2u}, {21233u, 3u}, {21234u, 3u},
	    {21235u, 3u}, {20580u, 4u}, {20578u, 4u}, {20577u, 4u}, {20584u, 5u}, {20582u, 5u}, {20581u, 5u},
	};
	if (body_colors) {
		static const uint8_t K_MP_COL_ID[2] = {(uint8_t)5081u, (uint8_t)(5081u >> 8)};
		for (size_t i = 0; i < HW_ARRAY_LEN(K_TEMPLATE_PARTS); i++) {
			uint8_t rgb[3];
			if (is_guest) {
				if (K_TEMPLATE_PARTS[i].slot == 0u) {
					rgb[0] = 242;
					rgb[1] = 243;
					rgb[2] = 243;
				} else {
					rgb[0] = 27;
					rgb[1] = 42;
					rgb[2] = 53;
				}
			} else {
				brickcolor_rgb((int32_t)body_colors[K_TEMPLATE_PARTS[i].slot], rgb);
			}
			rc |= put_u8(out, 0xdd) | put_ref(out, K_TEMPLATE_PARTS[i].id) | put_bytes(out, K_MP_COL_ID, 2) |
			      put_u8(out, 1u) | put_bytes(out, rgb, 3);
			n++;
		}
	}

	// Reset all 6 R15 NumberValue scales (NumberValue.Value id=5439, type=12 double) + blocky MeshPart.size (id=5117).
	if (is_guest) {
		static const struct {
			uint32_t id;
			double val;
		} K_GUEST_SCALES[6] = {
		    {21274u, 0.0}, {21275u, 0.0}, {21276u, 1.0}, {21277u, 1.0}, {21278u, 1.0}, {21279u, 1.0},
		};
		static const uint8_t K_NV_VAL_ID[2] = {(uint8_t)5439u, (uint8_t)(5439u >> 8)};
		for (size_t i = 0; i < HW_ARRAY_LEN(K_GUEST_SCALES); i++) {
			rc |= put_u8(out, 0xdd) | put_ref(out, K_GUEST_SCALES[i].id) | put_bytes(out, K_NV_VAL_ID, 2) |
			      put_u8(out, 1u) | put_f64(out, K_GUEST_SCALES[i].val);
			n++;
		}
		// Replace template.replay's sculpted R15 meshes with official blocky R15 meshes from characterR15.rbxm.
		static const struct {
			uint32_t id;
			const char *uri;
		} K_GUEST_BLOCKY_MESHES[14] = {
		    {21164u, "http://www.roblox.com/asset/?id=1699715593"},
		    {21165u, "http://www.roblox.com/asset/?id=1699715652"},
		    {21090u, "http://www.roblox.com/asset/?id=1699715550"},
		    {21091u, "http://www.roblox.com/asset/?id=1699715541"},
		    {21092u, "http://www.roblox.com/asset/?id=1699715537"},
		    {21233u, "http://www.roblox.com/asset/?id=1699715576"},
		    {21234u, "http://www.roblox.com/asset/?id=1699715562"},
		    {21235u, "http://www.roblox.com/asset/?id=1699715557"},
		    {20580u, "http://www.roblox.com/asset/?id=1699715616"},
		    {20578u, "http://www.roblox.com/asset/?id=1699715610"},
		    {20577u, "http://www.roblox.com/asset/?id=1699715602"},
		    {20584u, "http://www.roblox.com/asset/?id=1699715641"},
		    {20582u, "http://www.roblox.com/asset/?id=1699715632"},
		    {20581u, "http://www.roblox.com/asset/?id=1699715627"},
		};
		static const uint8_t K_MP_BODY_MESH_ID[2] = {(uint8_t)5051u, (uint8_t)(5051u >> 8)};
		for (size_t i = 0; i < HW_ARRAY_LEN(K_GUEST_BLOCKY_MESHES); i++) {
			size_t ulen = strlen(K_GUEST_BLOCKY_MESHES[i].uri);
			rc |= put_u8(out, 0xdd) | put_ref(out, K_GUEST_BLOCKY_MESHES[i].id) | put_bytes(out, K_MP_BODY_MESH_ID, 2) |
			      put_u8(out, 1u) | put_u8(out, 1u) | put_u8(out, 0u) |
			      put_str(out, K_GUEST_BLOCKY_MESHES[i].uri, ulen);
			n++;
		}
		static const struct {
			uint32_t id;
			float sx, sy, sz;
		} K_GUEST_SIZES[15] = {
		    {21164u, 2.0f, 1.6f, 1.0f},   {21165u, 2.0f, 0.4f, 1.0f}, {21090u, 1.0f, 1.169f, 1.0f},
		    {21091u, 1.0f, 1.052f, 1.0f}, {21092u, 1.0f, 0.3f, 1.0f}, {21233u, 1.0f, 1.169f, 1.0f},
		    {21234u, 1.0f, 1.052f, 1.0f}, {21235u, 1.0f, 0.3f, 1.0f}, {20580u, 1.0f, 1.217f, 1.0f},
		    {20578u, 1.0f, 1.193f, 1.0f}, {20577u, 1.0f, 0.3f, 1.0f}, {20584u, 1.0f, 1.217f, 1.0f},
		    {20582u, 1.0f, 1.193f, 1.0f}, {20581u, 1.0f, 0.3f, 1.0f}, {21069u, 1.2f, 1.2f, 1.2f},
		};
		static const uint8_t K_MP_INIT_SZ_ID[2] = {(uint8_t)5049u, (uint8_t)(5049u >> 8)};
		static const uint8_t K_MP_SZ_ID[2] = {(uint8_t)5117u, (uint8_t)(5117u >> 8)};
		for (size_t i = 0; i < HW_ARRAY_LEN(K_GUEST_SIZES); i++) {
			rc |= put_u8(out, 0xdd) | put_ref(out, K_GUEST_SIZES[i].id) | put_bytes(out, K_MP_INIT_SZ_ID, 2) |
			      put_u8(out, 1u) | put_f32(out, K_GUEST_SIZES[i].sx) | put_f32(out, K_GUEST_SIZES[i].sy) |
			      put_f32(out, K_GUEST_SIZES[i].sz);
			n++;
			rc |= put_u8(out, 0xdd) | put_ref(out, K_GUEST_SIZES[i].id) | put_bytes(out, K_MP_SZ_ID, 2) |
			      put_u8(out, 1u) | put_f32(out, K_GUEST_SIZES[i].sx) | put_f32(out, K_GUEST_SIZES[i].sy) |
			      put_f32(out, K_GUEST_SIZES[i].sz);
			n++;
		}
		// Canonical blocky R15 RigAttachment CFrames (Attachment.CFrame id=618, type=27) are ONLY for blocky
		// guests; signed-in accounts keep the Woman/bundle package's native RigAttachment pivots so arms/torso connect.
		static const struct {
			uint32_t id;
			float x, y, z;
		} K_R15_RIG_ATTS[16] = {
		    {21131u, -1.000f, +0.563f, 0.0f}, {21072u, +0.500f, +0.394f, 0.0f}, {21130u, +1.000f, +0.563f, 0.0f},
		    {21215u, -0.500f, +0.394f, 0.0f}, {21073u, 0.0f, -0.334f, 0.0f},    {21075u, 0.0f, +0.259f, 0.0f},
		    {21216u, 0.0f, -0.334f, 0.0f},    {21218u, 0.0f, +0.259f, 0.0f},    {21076u, 0.0f, -0.501f, 0.0f},
		    {21077u, 0.0f, +0.125f, 0.0f},    {21219u, 0.0f, -0.501f, 0.0f},    {21220u, 0.0f, +0.125f, 0.0f},
		    {21139u, 0.0f, +0.200f, 0.0f},    {21128u, 0.0f, -0.800f, 0.0f},    {21129u, 0.0f, +0.800f, 0.0f},
		    {21067u, 0.0f, -0.500f, 0.0f},
		};
		static const uint8_t K_ATT_CF_ID[2] = {(uint8_t)618u, (uint8_t)(618u >> 8)};
		for (size_t i = 0; i < HW_ARRAY_LEN(K_R15_RIG_ATTS); i++) {
			rc |= put_u8(out, 0xdd) | put_ref(out, K_R15_RIG_ATTS[i].id) | put_bytes(out, K_ATT_CF_ID, 2) |
			      put_u8(out, 1u) | put_f32(out, K_R15_RIG_ATTS[i].x) | put_f32(out, K_R15_RIG_ATTS[i].y) |
			      put_f32(out, K_R15_RIG_ATTS[i].z) | put_u8(out, 2u);
			n++;
		}
	}

	if (st->template_shirt_id && shirt_tex_id > 0) {
		int scid = hw_rcc_schema_class_id(&st->schema, "Shirt");
		if (scid >= 0) {
			const hw_rcc_schema_class *sc = &st->schema.classes[scid];
			for (size_t pi = 0; pi < sc->prop_count; pi++) {
				if (strcmp(sc->props[pi].name, "ShirtTemplateContent") == 0 && sc->props[pi].type == 61) {
					char shirt_uri[96];
					int un = snprintf(shirt_uri, sizeof(shirt_uri), "http://www.roblox.com/asset/?id=%lld",
					                  (long long)shirt_tex_id);
					if (un > 0 && un < (int)sizeof(shirt_uri)) {
						uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
						rc |= put_u8(out, 0xdd) | put_ref(out, st->template_shirt_id) | put_bytes(out, id_le, 2) |
						      put_u8(out, 1) | put_u8(out, 1) | put_u8(out, 0) | put_str(out, shirt_uri, (size_t)un);
						n++;
					}
					break;
				}
			}
		}
	}
	if (st->template_pants_id && pants_tex_id > 0) {
		int pcid = hw_rcc_schema_class_id(&st->schema, "Pants");
		if (pcid >= 0) {
			const hw_rcc_schema_class *sc = &st->schema.classes[pcid];
			for (size_t pi = 0; pi < sc->prop_count; pi++) {
				if (strcmp(sc->props[pi].name, "PantsTemplateContent") == 0 && sc->props[pi].type == 61) {
					char pants_uri[96];
					int un = snprintf(pants_uri, sizeof(pants_uri), "http://www.roblox.com/asset/?id=%lld",
					                  (long long)pants_tex_id);
					if (un > 0 && un < (int)sizeof(pants_uri)) {
						uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
						rc |= put_u8(out, 0xdd) | put_ref(out, st->template_pants_id) | put_bytes(out, id_le, 2) |
						      put_u8(out, 1) | put_u8(out, 1) | put_u8(out, 0) | put_str(out, pants_uri, (size_t)un);
						n++;
					}
					break;
				}
			}
		}
	}
	if (st->template_bodycolors_id && body_colors) {
		int bcid = hw_rcc_schema_class_id(&st->schema, "BodyColors");
		if (bcid >= 0) {
			const hw_rcc_schema_class *sc = &st->schema.classes[bcid];
			for (size_t pi = 0; pi < sc->prop_count; pi++) {
				const char *pn = sc->props[pi].name;
				uint16_t bc = 0;
				int slot = -1;
				if (strcmp(pn, "HeadColor") == 0 || strcmp(pn, "HeadColor3") == 0) {
					slot = 0;
				} else if (strcmp(pn, "TorsoColor") == 0 || strcmp(pn, "TorsoColor3") == 0) {
					slot = 1;
				} else if (strcmp(pn, "LeftArmColor") == 0 || strcmp(pn, "LeftArmColor3") == 0) {
					slot = 2;
				} else if (strcmp(pn, "RightArmColor") == 0 || strcmp(pn, "RightArmColor3") == 0) {
					slot = 3;
				} else if (strcmp(pn, "LeftLegColor") == 0 || strcmp(pn, "LeftLegColor3") == 0) {
					slot = 4;
				} else if (strcmp(pn, "RightLegColor") == 0 || strcmp(pn, "RightLegColor3") == 0) {
					slot = 5;
				} else {
					continue;
				}
				bc = body_colors[slot];
				if (sc->props[pi].type == 18) {
					uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
					uint8_t bc_le[2] = {(uint8_t)bc, (uint8_t)(bc >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, st->template_bodycolors_id) | put_bytes(out, id_le, 2) |
					      put_u8(out, 1) | put_bytes(out, bc_le, 2);
					n++;
				} else if (sc->props[pi].type == 19) {
					uint8_t rgb[3];
					brickcolor_rgb((int32_t)bc, rgb);
					uint8_t id_le[2] = {(uint8_t)sc->props[pi].id, (uint8_t)(sc->props[pi].id >> 8)};
					rc |= put_u8(out, 0xdd) | put_ref(out, st->template_bodycolors_id) | put_bytes(out, id_le, 2) |
					      put_u8(out, 1) | put_f32(out, (float)rgb[0] / 255.0f) | put_f32(out, (float)rgb[1] / 255.0f) |
					      put_f32(out, (float)rgb[2] / 255.0f);
					n++;
				}
			}
		}
	}
	rc |= put_u8(out, 0x00);
	return (rc == 0 && n > 0) ? 1 : (rc ? -1 : 0);
}

typedef struct rcc_peer_snap {
	rcc_session *sess;
	uint32_t slot;
	int64_t uid;
	char uname[64];
	char dname[64];
	char char_app[192];
	int64_t shirt_tex_id;
	int64_t pants_tex_id;
	int64_t hair_asset_id;
	uint16_t body_colors[6];
	uint8_t has_appearance;
	uint8_t has_forcefield;
	uint8_t equipped_tool_kind;
	float pos[3];
	float yaw;
	float walk_phase;
	hw_rcc_arms arms;
} rcc_peer_snap;

static rcc_session *slab_at(const rcc_player_slab *slab, size_t slot);
static int player_cache_get_locked(const rcc_rooms_state *st, int64_t account_id, char uname[64], char dname[64],
                                   char host[128]);
static int player_cache_get_appearance_locked(const rcc_rooms_state *st, int64_t account_id, int64_t *shirt_tex_id,
                                              int64_t *pants_tex_id, int64_t *hair_asset_id, uint16_t body_colors[6]);

static size_t room_collect_other_peers_locked(rcc_rooms_state *st, rcc_room *room, const rcc_session *self,
                                              rcc_peer_snap *out, size_t max_out) {
	if (!room || !out || max_out == 0) return 0;
	size_t n = 0;
	for (uint32_t i = 0; i < room->max_players && n < max_out; i++) {
		rcc_session *peer = slab_at(&room->slab, i);
		if (!peer || peer == self || !peer->ws || !peer->peers_synced) continue;
		out[n].sess = peer;
		out[n].slot = peer->player_slot;
		out[n].uid = peer->account_id;
		snprintf(out[n].uname, sizeof(out[n].uname), "Guest %u", (unsigned)(peer->id ? peer->id : peer->player_slot));
		snprintf(out[n].dname, sizeof(out[n].dname), "%s", out[n].uname);
		char host[128] = "";
		if (st && peer->account_id != 0) {
			(void)player_cache_get_locked(st, peer->account_id, out[n].uname, out[n].dname, host);
		}
		if (host[0] && peer->account_id != 0) {
			if (peer->account_id < 0) {
				snprintf(out[n].char_app, sizeof(out[n].char_app), "https://%s/v1/avatar-fetch/?userId=%lld&gender=%u",
				         host, (long long)peer->account_id, (unsigned)peer->guest_gender);
			} else {
				snprintf(out[n].char_app, sizeof(out[n].char_app), "https://%s/v1/avatar-fetch/?userId=%lld", host,
				         (long long)peer->account_id);
			}
		} else {
			out[n].char_app[0] = '\0';
		}
		out[n].shirt_tex_id = 0;
		out[n].pants_tex_id = 0;
		out[n].hair_asset_id = 0;
		out[n].has_appearance = 0;
		memset(out[n].body_colors, 0, sizeof(out[n].body_colors));
		if (st && peer->account_id > 0) {
			out[n].has_appearance = (uint8_t)(player_cache_get_appearance_locked(
			                                      st, peer->account_id, &out[n].shirt_tex_id, &out[n].pants_tex_id,
			                                      &out[n].hair_asset_id, out[n].body_colors)
			                                      ? 1
			                                      : 0);
		}
		out[n].walk_phase = peer->walk_phase;
		out[n].equipped_tool_kind = peer->equipped_tool_kind;
		out[n].arms = peer->arms;
		uint64_t now_ff = now_us(CLOCK_MONOTONIC);
		out[n].has_forcefield = (uint8_t)((peer->has_forcefield && now_ff < peer->forcefield_until_us) ? 1 : 0);
		if (peer->has_pos) {
			memcpy(out[n].pos, peer->last_pos, sizeof(out[n].pos));
			out[n].yaw = peer->last_yaw;
		} else if (room->has_custom_spawn || room->place_tpl) {
			float base_sp[3];
			room_spawn_base(room, base_sp);
			rcc_slot_spawn_pos(base_sp, peer->player_slot, out[n].pos);
			if (!room->has_custom_spawn && room->place_tpl) {
				out[n].pos[1] = room->place_tpl->spawn_surface_y + 3.0f;
			}
			out[n].yaw = room->has_custom_spawn ? room->custom_spawn_yaw : 0.0f;
		} else {
			out[n].pos[0] = 0.0f;
			out[n].pos[1] = 5.0f;
			out[n].pos[2] = 0.0f;
			out[n].yaw = 0.0f;
		}
		n++;
	}
	return n;
}

static void session_grant_forcefield(rcc_session *s) {
	if (!s || !s->st || !s->ws || !s->room) return;
	uint64_t now = now_us(CLOCK_MONOTONIC);
	pthread_mutex_lock(&s->st->mu);
	int had_ff = s->has_forcefield;
	s->forcefield_until_us = now + 10000000ULL;
	s->has_forcefield = 1;
	uint32_t my_slot = s->player_slot;
	rcc_peer_snap others[RCC_PEER_MAX_BCAST];
	size_t n_others = room_collect_other_peers_locked(s->st, s->room, s, others, RCC_PEER_MAX_BCAST);
	pthread_mutex_unlock(&s->st->mu);

	if (had_ff) {
		hw_buf dff = {0};
		if (build_dyn_part_destroy(0x4f000002u, &dff) > 0) session_send_bulk(s, &dff);
		hw_buf_free(&dff);
		if (n_others > 0) {
			hw_buf dpff = {0};
			if (build_dyn_part_destroy(peer_base_id(my_slot) + 16u, &dpff) > 0) {
				for (size_t i = 0; i < n_others; i++) session_send_bulk(others[i].sess, &dpff);
			}
			hw_buf_free(&dpff);
		}
	}

	hw_buf local_ff = {0};
	if (build_forcefield_spawn(s->st, 0x4f000002u, 20586u, &local_ff) > 0) {
		session_send_bulk(s, &local_ff);
	}
	hw_buf_free(&local_ff);

	if (n_others > 0) {
		hw_buf peer_ff = {0};
		if (build_forcefield_spawn(s->st, peer_base_id(my_slot) + 16u, peer_base_id(my_slot) + 2u, &peer_ff) > 0) {
			for (size_t i = 0; i < n_others; i++) {
				session_send_bulk(others[i].sess, &peer_ff);
			}
		}
		hw_buf_free(&peer_ff);
	}
}

static size_t encode_zigzag_varint(int64_t v, uint8_t out[16]) {
	uint64_t uv = ((uint64_t)v << 1) ^ (uint64_t)(v >> 63);
	size_t n = 0;
	do {
		uint8_t b = (uint8_t)(uv & 0x7fu);
		uv >>= 7;
		if (uv) b |= 0x80u;
		out[n++] = b;
	} while (uv && n < 16u);
	return n;
}

static int decode_zigzag_varint(const uint8_t *p, size_t avail, int64_t *out, size_t *consumed) {
	uint64_t uv = 0;
	unsigned shift = 0;
	for (size_t i = 0; i < avail && i < 10u; i++) {
		uint8_t b = p[i];
		uv |= (uint64_t)(b & 0x7fu) << shift;
		if ((b & 0x80u) == 0) {
			int64_t v = (int64_t)((uv >> 1) ^ (~(uv & 1u) + 1u));
			if (out) *out = v;
			if (consumed) *consumed = i + 1u;
			return 0;
		}
		shift += 7u;
	}
	return -1;
}

static void player_cache_put_locked(rcc_rooms_state *st, int64_t account_id, const char *username,
                                    const char *display_name, const char *host) {
	if (!st || account_id == 0) return;
	size_t idx = st->player_cache_next;
	for (size_t i = 0; i < 64u; i++) {
		if (st->player_cache[i].account_id == account_id) {
			idx = i;
			break;
		}
	}
	st->player_cache[idx].account_id = account_id;
	snprintf(st->player_cache[idx].username, sizeof(st->player_cache[idx].username), "%s",
	         (username && username[0]) ? username : "Guest");
	snprintf(st->player_cache[idx].display_name, sizeof(st->player_cache[idx].display_name), "%s",
	         (display_name && display_name[0]) ? display_name : st->player_cache[idx].username);
	snprintf(st->player_cache[idx].host, sizeof(st->player_cache[idx].host), "%s", host ? host : "");
	if (idx == st->player_cache_next) st->player_cache_next = (st->player_cache_next + 1u) & 63u;
}

static void player_cache_put_appearance_locked(rcc_rooms_state *st, int64_t account_id, int64_t shirt_tex_id,
                                               int64_t pants_tex_id, int64_t hair_asset_id,
                                               const uint16_t body_colors[6]) {
	if (!st || account_id == 0 || !body_colors) return;
	for (size_t i = 0; i < 64u; i++) {
		if (st->player_cache[i].account_id == account_id) {
			st->player_cache[i].shirt_tex_id = shirt_tex_id;
			st->player_cache[i].pants_tex_id = pants_tex_id;
			st->player_cache[i].hair_asset_id = hair_asset_id;
			memcpy(st->player_cache[i].body_colors, body_colors, sizeof(st->player_cache[i].body_colors));
			st->player_cache[i].has_appearance = 1;
			return;
		}
	}
}

static int player_cache_get_appearance_locked(const rcc_rooms_state *st, int64_t account_id, int64_t *shirt_tex_id,
                                              int64_t *pants_tex_id, int64_t *hair_asset_id, uint16_t body_colors[6]) {
	if (!st || account_id == 0) return 0;
	for (size_t i = 0; i < 64u; i++) {
		if (st->player_cache[i].account_id == account_id && st->player_cache[i].has_appearance) {
			if (shirt_tex_id) *shirt_tex_id = st->player_cache[i].shirt_tex_id;
			if (pants_tex_id) *pants_tex_id = st->player_cache[i].pants_tex_id;
			if (hair_asset_id) *hair_asset_id = st->player_cache[i].hair_asset_id;
			if (body_colors)
				memcpy(body_colors, st->player_cache[i].body_colors, sizeof(st->player_cache[i].body_colors));
			return 1;
		}
	}
	return 0;
}

static int player_cache_get_locked(const rcc_rooms_state *st, int64_t account_id, char uname[64], char dname[64],
                                   char host[128]) {
	if (!st || account_id == 0) return 0;
	for (size_t i = 0; i < 64u; i++) {
		if (st->player_cache[i].account_id == account_id) {
			snprintf(uname, 64, "%s", st->player_cache[i].username);
			snprintf(dname, 64, "%s", st->player_cache[i].display_name);
			snprintf(host, 128, "%s", st->player_cache[i].host);
			return 1;
		}
	}
	return 0;
}

static int rewrite_replay_player_event(const rcc_rooms_state *st, int64_t target_uid, const char *target_name,
                                       const char *target_host, const uint8_t *data, size_t len, hw_buf *out) {
	if (!st || !st->template_has_player || target_uid == 0 || target_uid == st->template_player_uid) return 0;
	if (!data || len < 5) return 0;
	uint32_t w = ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
	int flag = (w >> 31) != 0;
	uint32_t mlen = w & 0x7fffffffu;
	if ((size_t)mlen + 4u != len) return 0;

	const uint8_t *body = data + 4;
	int hit = 0;
	if (st->template_player_uid_varint_len > 0 && mlen >= st->template_player_uid_varint_len) {
		for (size_t i = 0; i + st->template_player_uid_varint_len <= mlen; i++) {
			if (memcmp(body + i, st->template_player_uid_varint, st->template_player_uid_varint_len) == 0) {
				hit = 1;
				break;
			}
		}
	}
	if (!hit && st->template_player_name_len > 0 && mlen > st->template_player_name_len) {
		for (size_t i = 0; i + 1u + st->template_player_name_len <= mlen; i++) {
			if (body[i] == (uint8_t)st->template_player_name_len &&
			    memcmp(body + i + 1u, st->template_player_name, st->template_player_name_len) == 0) {
				hit = 1;
				break;
			}
		}
	}
	if (!hit && st->template_player_uid_str_len > 0 && mlen > st->template_player_uid_str_len) {
		for (size_t i = 0; i + 1u + st->template_player_uid_str_len <= mlen; i++) {
			if (body[i] == (uint8_t)st->template_player_uid_str_len &&
			    memcmp(body + i + 1u, st->template_player_uid_str, st->template_player_uid_str_len) == 0) {
				hit = 1;
				break;
			}
		}
	}
	if (!hit && st->template_player_charapp_len > 0 && mlen > st->template_player_charapp_len) {
		for (size_t i = 0; i + 1u + st->template_player_charapp_len <= mlen; i++) {
			if (body[i] == (uint8_t)st->template_player_charapp_len &&
			    memcmp(body + i + 1u, st->template_player_charapp, st->template_player_charapp_len) == 0) {
				hit = 1;
				break;
			}
		}
	}
	if (!hit) return 0;

	uint8_t new_varint[16];
	size_t new_varint_len = encode_zigzag_varint(target_uid, new_varint);
	char new_uid_str[32];
	int new_uid_str_n = snprintf(new_uid_str, sizeof(new_uid_str), "%lld", (long long)target_uid);
	size_t new_uid_str_len = (new_uid_str_n > 0 && new_uid_str_n < (int)sizeof(new_uid_str)) ? (size_t)new_uid_str_n
	                                                                                         : 0;

	const char *nm = (target_name && target_name[0]) ? target_name : "Guest";
	size_t new_name_len = strlen(nm);
	if (new_name_len > 63u) new_name_len = 63u;

	char new_charapp[128] = "";
	size_t new_charapp_len = 0;
	if (target_host && target_host[0]) {
		int cn = target_uid < 0 ? snprintf(new_charapp, sizeof(new_charapp),
		                                   "https://%s/v1/avatar-fetch/?placeId=1818&userId=%lld&gender=0", target_host,
		                                   (long long)target_uid)
		                        : snprintf(new_charapp, sizeof(new_charapp),
		                                   "https://%s/v1/avatar-fetch/?placeId=1818&userId=%lld", target_host,
		                                   (long long)target_uid);
		if (cn > 0 && cn < 127) new_charapp_len = (size_t)cn;
	}

	hw_buf nb = {0};
	size_t p = 0;
	size_t run = 0;
	int err = 0;
	while (p < mlen && !err) {
		if (st->template_player_charapp_len > 0 && p + 1u + st->template_player_charapp_len <= mlen &&
		    body[p] == (uint8_t)st->template_player_charapp_len &&
		    memcmp(body + p + 1u, st->template_player_charapp, st->template_player_charapp_len) == 0) {
			if (p > run) err |= hw_buf_append(&nb, body + run, p - run);
			err |= hw_buf_append_u8(&nb, (uint8_t)new_charapp_len);
			if (new_charapp_len > 0) err |= hw_buf_append(&nb, new_charapp, new_charapp_len);
			p += 1u + st->template_player_charapp_len;
			run = p;
			continue;
		}
		if (st->template_player_name_len > 0 && p + 1u + st->template_player_name_len <= mlen &&
		    body[p] == (uint8_t)st->template_player_name_len &&
		    memcmp(body + p + 1u, st->template_player_name, st->template_player_name_len) == 0) {
			if (p > run) err |= hw_buf_append(&nb, body + run, p - run);
			err |= hw_buf_append_u8(&nb, (uint8_t)new_name_len);
			err |= hw_buf_append(&nb, nm, new_name_len);
			p += 1u + st->template_player_name_len;
			run = p;
			continue;
		}
		if (st->template_player_uid_str_len > 0 && p + 1u + st->template_player_uid_str_len <= mlen &&
		    body[p] == (uint8_t)st->template_player_uid_str_len &&
		    memcmp(body + p + 1u, st->template_player_uid_str, st->template_player_uid_str_len) == 0) {
			if (p > run) err |= hw_buf_append(&nb, body + run, p - run);
			err |= hw_buf_append_u8(&nb, (uint8_t)new_uid_str_len);
			err |= hw_buf_append(&nb, new_uid_str, new_uid_str_len);
			p += 1u + st->template_player_uid_str_len;
			run = p;
			continue;
		}
		if (st->template_player_uid_varint_len > 0 && p + st->template_player_uid_varint_len <= mlen &&
		    memcmp(body + p, st->template_player_uid_varint, st->template_player_uid_varint_len) == 0) {
			if (p > run) err |= hw_buf_append(&nb, body + run, p - run);
			err |= hw_buf_append(&nb, new_varint, new_varint_len);
			p += st->template_player_uid_varint_len;
			run = p;
			continue;
		}
		p++;
	}
	if (!err && mlen > run) err |= hw_buf_append(&nb, body + run, mlen - run);
	if (!err) {
		err = hw_rcc_stream_msg_encode(out, flag, hw_buf_head(&nb), hw_buf_avail(&nb));
	}
	hw_buf_free(&nb);
	return err ? -1 : 1;
}

static void session_send_replay(rcc_session *s) {
	const hw_rcc_replay *r = &s->st->replay;
	if (!s->st->replay_loaded || r->count == 0) {
		HW_ERROR("rcc", "#%u no template.replay loaded; nothing to send", s->id);
		return;
	}
	int inject = s->room && s->room->replicator != NULL && s->st->template_has_inject;
	size_t last_batch = s->st->template_last_batch;
	if (s->room && s->room->replicator != NULL && !s->st->template_has_inject) {
		HW_WARN("rcc", "#%u template has no service list/join batch; sending unmodified", s->id);
	}
	char target_uname[64] = "Guest";
	char target_dname[64] = "Guest";
	char target_host[128] = "";
	int do_rewrite = 0;
	if (s->st->template_has_player && s->account_id != 0 && s->account_id != s->st->template_player_uid) {
		pthread_mutex_lock(&s->st->mu);
		(void)player_cache_get_locked(s->st, s->account_id, target_uname, target_dname, target_host);
		pthread_mutex_unlock(&s->st->mu);
		do_rewrite = 1;
	}
	size_t msgs = 0;
	size_t dgrams = 0;
	size_t bytes = 0;
	size_t rewritten = 0;
	for (size_t i = 0; i < r->count; i++) {
		const hw_rcc_replay_event *e = &r->events[i];
		if (e->kind == 2) {
			(void)session_send_frame(s, HW_RCC_T_DGRAM, 0, e->data, e->len);
			dgrams++;
			bytes += e->len;
		} else {
			hw_buf rw = {0};
			if (do_rewrite && rewrite_replay_player_event(s->st, s->account_id, target_uname, target_host, e->data,
			                                              e->len, &rw) > 0) {
				(void)session_send_frame(s, HW_RCC_T_DATA, session_channel_stream(s, e->hdr), hw_buf_head(&rw),
				                         hw_buf_avail(&rw));
				bytes += hw_buf_avail(&rw);
				rewritten++;
				hw_buf_free(&rw);
			} else {
				hw_buf_free(&rw);
				(void)session_send_frame(s, HW_RCC_T_DATA, session_channel_stream(s, e->hdr), e->data, e->len);
				bytes += e->len;
			}
			msgs++;
		}
		if (inject && i == last_batch) session_send_world(s, &s->st->template_svc);
	}
	if (s->room) {
		// Late-joiner replication: replay synced Edit parts (RCC_TOOL_PART) and generated Terrain blocks.
		size_t max_replay = RCC_DYN_PARTS_MAX + RCC_TERRAIN_PARTS_MAX;
		rcc_dyn_part *replay_snap = calloc(max_replay, sizeof(*replay_snap));
		size_t n_replay = 0;
		if (replay_snap) {
			pthread_mutex_lock(&s->st->mu);
			for (size_t di = 0; di < RCC_DYN_PARTS_MAX && n_replay < max_replay; di++) {
				if (s->room->dyn_parts[di].used && s->room->dyn_parts[di].kind == RCC_TOOL_PART) {
					replay_snap[n_replay++] = s->room->dyn_parts[di];
				}
			}
			if (s->room->terrain_parts) {
				for (size_t ti = 0; ti < RCC_TERRAIN_PARTS_MAX && n_replay < max_replay; ti++) {
					if (s->room->terrain_parts[ti].used) {
						replay_snap[n_replay++] = s->room->terrain_parts[ti];
					}
				}
			}
			pthread_mutex_unlock(&s->st->mu);
			if (n_replay > 0) {
				send_or_bcast_dyn_parts_chunked(s->st, NULL, s, replay_snap, n_replay);
				HW_INFO("rcc", "#%u room=%s replayed %zu dyn/terrain parts to late joiner", s->id, s->room->id,
				        n_replay);
			}
			free(replay_snap);
		}
	}
	if (s->room && (s->room->has_custom_spawn || s->room->place_tpl) && s->st->template_has_hrp &&
	    s->st->template_has_cframe_prop) {
		float sp[3];
		if (s->has_pos) {
			memcpy(sp, s->last_pos, sizeof(sp));
		} else {
			float base_sp[3];
			room_spawn_base(s->room, base_sp);
			rcc_slot_spawn_pos(base_sp, s->player_slot, sp);
			if (s->room->has_custom_spawn) s->last_yaw = s->room->custom_spawn_yaw;
		}
		s->join_us = now_us(CLOCK_MONOTONIC);
		s->settle_spawn_sent = 0;
		session_send_spawn_cframe(s, sp);
		HW_INFO("rcc", "#%u room=%s sent initial spawn CFrame (%.2f, %.2f, %.2f) to HRP id=%u (resume=%d)", s->id,
		        s->room->id, sp[0], sp[1], sp[2], s->st->template_hrp_id, s->has_pos ? 1 : 0);
	}
	if (s->room && s->room->place_tpl && s->st->template_backpack_id != 0) {
		// Emit StarterPack/Hopper Tools post-join after template.replay has created Player.Backpack.
		hw_buf tool_pkt = {0};
		int nt = build_place_backpack_tools_packet(s->st, &s->room->place_tpl->place, s->st->template_backpack_id, s,
		                                           &tool_pkt);
		if (nt > 0 && hw_buf_avail(&tool_pkt) > 0) {
			session_send_bulk(s, &tool_pkt);
			HW_INFO("rcc", "#%u room=%s sent %d post-join Backpack Tools (bp=%u)", s->id, s->room->id, nt,
			        s->st->template_backpack_id);
		}
		hw_buf_free(&tool_pkt);
	}
	s->last_keepalive_us = now_us(CLOCK_MONOTONIC);
	if (s->equipped_tool_kind != RCC_TOOL_NONE) {
		for (uint8_t ti = 0; ti < s->tool_count; ti++) {
			if (s->tool_kinds[ti] == s->equipped_tool_kind) {
				session_set_equipped_tool(s, s->tool_ids[ti], s->tool_kinds[ti], 1);
				break;
			}
		}
	}
	if (s->account_id < 0 || strncmp(target_uname, "Guest ", 6) == 0) {
		// Override template.replay's R15 Woman/tan avatar with Classic Guest outfit (pure white head, black limbs,
		// Shirt 8561740, black jeans 129459076, neutral blocky scales).
		static const uint16_t K_GUEST_BC[6] = {1u, 26u, 26u, 26u, 26u, 26u};
		hw_buf gapp = {0};
		if (build_local_appearance_packet(s->st, 1, 8561740LL, 129459076LL, 0LL, K_GUEST_BC, &gapp) > 0 &&
		    hw_buf_avail(&gapp) > 0) {
			session_send_bulk(s, &gapp);
		}
		hw_buf_free(&gapp);
	} else if (s->account_id > 0) {
		int64_t shirt_tex = 144076435LL;
		int64_t pants_tex = 144076511LL;
		int64_t hair_id = 0LL;
		uint16_t bc[6] = {194u, 194u, 194u, 194u, 194u, 194u};
		pthread_mutex_lock(&s->st->mu);
		(void)player_cache_get_appearance_locked(s->st, s->account_id, &shirt_tex, &pants_tex, &hair_id, bc);
		pthread_mutex_unlock(&s->st->mu);
		hw_buf uapp = {0};
		if (build_local_appearance_packet(s->st, 0, shirt_tex, pants_tex, hair_id, bc, &uapp) > 0 &&
		    hw_buf_avail(&uapp) > 0) {
			session_send_bulk(s, &uapp);
		}
		hw_buf_free(&uapp);
	}
	if (s->room) {
		rcc_peer_snap others[RCC_PEER_MAX_BCAST];
		size_t n_others = 0;
		float my_pos[3] = {0.0f, 5.0f, 0.0f};
		char my_char_app[192] = "";
		if (target_host[0] && s->account_id != 0) {
			if (s->account_id < 0) {
				snprintf(my_char_app, sizeof(my_char_app), "https://%s/v1/avatar-fetch/?userId=%lld&gender=%u",
				         target_host, (long long)s->account_id, (unsigned)s->guest_gender);
			} else {
				snprintf(my_char_app, sizeof(my_char_app), "https://%s/v1/avatar-fetch/?userId=%lld", target_host,
				         (long long)s->account_id);
			}
		}
		pthread_mutex_lock(&s->st->mu);
		s->peers_synced = 1;
		n_others = room_collect_other_peers_locked(s->st, s->room, s, others, RCC_PEER_MAX_BCAST);
		if (s->has_pos) {
			memcpy(my_pos, s->last_pos, sizeof(my_pos));
		} else if (s->room && (s->room->has_custom_spawn || s->room->place_tpl)) {
			float base_sp[3];
			room_spawn_base(s->room, base_sp);
			rcc_slot_spawn_pos(base_sp, s->player_slot, my_pos);
			if (!s->room->has_custom_spawn && s->room->place_tpl) {
				// Use standing torso Y (spawn_surface_y + 3.0f) so Left/Right Leg (dy=-2, sy=2) rest flush on surf_y.
				my_pos[1] = s->room->place_tpl->spawn_surface_y + 3.0f;
			}
		}
		pthread_mutex_unlock(&s->st->mu);
		if (n_others > 0) {
			int64_t my_shirt = 0, my_pants = 0, my_hair = 0;
			uint16_t my_bc[6] = {194u, 194u, 194u, 194u, 194u, 194u};
			int my_has_app = 0;
			if (s->account_id > 0) {
				pthread_mutex_lock(&s->st->mu);
				my_has_app = player_cache_get_appearance_locked(s->st, s->account_id, &my_shirt, &my_pants, &my_hair,
				                                                my_bc);
				pthread_mutex_unlock(&s->st->mu);
			}
			hw_buf my_pkt = {0};
			int my_ok = build_peer_spawn_packet(s->st, s->player_slot, s->account_id, target_uname, target_dname,
			                                    my_char_app, my_shirt, my_pants, my_hair, my_bc, my_has_app, my_pos,
			                                    s->last_yaw, &my_pkt);
			for (size_t i = 0; i < n_others; i++) {
				hw_buf peer_pkt = {0};
				if (build_peer_spawn_packet(s->st, others[i].slot, others[i].uid, others[i].uname, others[i].dname,
				                            others[i].char_app, others[i].shirt_tex_id, others[i].pants_tex_id,
				                            others[i].hair_asset_id, others[i].body_colors, others[i].has_appearance,
				                            others[i].pos, others[i].yaw, &peer_pkt) > 0) {
					session_send_bulk(s, &peer_pkt);
					if (others[i].has_forcefield) {
						hw_buf pff = {0};
						if (build_forcefield_spawn(s->st, peer_base_id(others[i].slot) + 16u,
						                           peer_base_id(others[i].slot) + 2u, &pff) > 0) {
							session_send_bulk(s, &pff);
						}
						hw_buf_free(&pff);
					}
					if (others[i].equipped_tool_kind != RCC_TOOL_NONE) {
						hw_buf pt = {0};
						if (build_peer_tool_spawn_packet(s->st, others[i].slot, others[i].equipped_tool_kind,
						                                 others[i].arms.hand, &pt) > 0) {
							session_send_bulk(s, &pt);
						}
						hw_buf_free(&pt);
						if (others[i].equipped_tool_kind == RCC_TOOL_SWORD) {
							hw_buf gp = {0};
							if (build_tool_grip_update(s->st, peer_base_id(others[i].slot) + 20u, 0, &gp) > 0) {
								session_send_bulk(s, &gp);
							}
							hw_buf_free(&gp);
						}
						hw_buf ps = {0};
						if (build_peer_arms_pose(s->st, others[i].slot, &others[i].arms, &ps) > 0) {
							session_send_bulk(s, &ps);
						}
						hw_buf_free(&ps);
						hw_buf pcf = {0};
						if (build_peer_cframe_packet(s->st, others[i].slot, others[i].pos, others[i].yaw,
						                             others[i].walk_phase, &others[i].arms, &pcf) > 0) {
							session_send_bulk(s, &pcf);
						}
						hw_buf_free(&pcf);
					}
				}
				hw_buf_free(&peer_pkt);
				if (my_ok > 0) {
					session_send_bulk(others[i].sess, &my_pkt);
					if (s->equipped_tool_kind != RCC_TOOL_NONE) {
						hw_buf mpt = {0};
						if (build_peer_tool_spawn_packet(s->st, s->player_slot, s->equipped_tool_kind, s->arms.hand,
						                                 &mpt) > 0) {
							session_send_bulk(others[i].sess, &mpt);
						}
						hw_buf_free(&mpt);
						if (s->equipped_tool_kind == RCC_TOOL_SWORD) {
							hw_buf mgp = {0};
							if (build_tool_grip_update(s->st, peer_base_id(s->player_slot) + 20u, 0, &mgp) > 0) {
								session_send_bulk(others[i].sess, &mgp);
							}
							hw_buf_free(&mgp);
						}
						hw_buf mps = {0};
						if (build_peer_arms_pose(s->st, s->player_slot, &s->arms, &mps) > 0) {
							session_send_bulk(others[i].sess, &mps);
						}
						hw_buf_free(&mps);
						hw_buf mcf = {0};
						if (build_peer_cframe_packet(s->st, s->player_slot, my_pos, s->last_yaw, s->walk_phase,
						                             &s->arms, &mcf) > 0) {
							session_send_bulk(others[i].sess, &mcf);
						}
						hw_buf_free(&mcf);
					}
				}
			}
			hw_buf_free(&my_pkt);
		}
		// Grant ForceField after peer character models exist on both sides.
		session_grant_forcefield(s);
	}
	HW_INFO("rcc", "#%u replayed %zu stream msgs + %zu dgrams (%zu bytes, rewritten=%zu, uid=%lld)", s->id, msgs,
	        dgrams, bytes, rewritten, (long long)s->account_id);
}

static void session_send_dgram(rcc_session *s, uint8_t kind, const uint8_t *bodyp, size_t len) {
	uint8_t buf[128];
	if (len + 3 > sizeof(buf)) return;
	buf[0] = kind;
	put_le(buf + 1, ++s->dgram_seq[kind], 2);
	memcpy(buf + 3, bodyp, len);
	(void)session_send_frame(s, HW_RCC_T_DGRAM, 0, buf, len + 3);
	s->dgrams_out++;
}

static size_t rcc_encode_quic_varint(uint64_t v, uint8_t *out, size_t cap) {
	if (v < 64u) {
		if (cap < 1u) return 0u;
		out[0] = (uint8_t)v;
		return 1u;
	}
	if (v < 16384u) {
		if (cap < 2u) return 0u;
		out[0] = (uint8_t)(0x40u | ((v >> 8) & 0x3fu));
		out[1] = (uint8_t)(v & 0xffu);
		return 2u;
	}
	if (v < (UINT64_C(1) << 30)) {
		if (cap < 4u) return 0u;
		out[0] = (uint8_t)(0x80u | ((v >> 24) & 0x3fu));
		out[1] = (uint8_t)((v >> 16) & 0xffu);
		out[2] = (uint8_t)((v >> 8) & 0xffu);
		out[3] = (uint8_t)(v & 0xffu);
		return 4u;
	}
	if (cap < 8u) return 0u;
	out[0] = (uint8_t)(0xc0u | ((v >> 56) & 0x3fu));
	out[1] = (uint8_t)((v >> 48) & 0xffu);
	out[2] = (uint8_t)((v >> 40) & 0xffu);
	out[3] = (uint8_t)((v >> 32) & 0xffu);
	out[4] = (uint8_t)((v >> 24) & 0xffu);
	out[5] = (uint8_t)((v >> 16) & 0xffu);
	out[6] = (uint8_t)((v >> 8) & 0xffu);
	out[7] = (uint8_t)(v & 0xffu);
	return 8u;
}

int hw_rcc_physics_dgram_parse_hdr(const uint8_t *p, size_t len, hw_rcc_physics_dgram_hdr *out) {
	if (!p || !out || len < 17u) return 0;
	size_t a1_off = 0u;
	uint64_t seq = 0u;
	uint8_t has_kind_hdr = 0u;
	if (p[0] == 0x04u) {
		uint8_t tag = (uint8_t)(p[1] >> 6);
		size_t vlen = (size_t)1u << tag;
		// [0x04][varint seq (vlen B)][u8 sub][0xa1][u32 tick][u32 hdr][u32 subhdr]
		a1_off = 1u + vlen + 1u;
		if (a1_off + 17u > len || p[a1_off] != 0xa1u) return 0;
		seq = (uint64_t)(p[1] & 0x3fu);
		for (size_t i = 1u; i < vlen; i++) {
			seq = (seq << 8) | (uint64_t)p[1u + i];
		}
		has_kind_hdr = 1u;
	} else if (p[0] == 0xa1u) {
		a1_off = 0u;
		if (len < 35u) return 0;
	} else {
		return 0;
	}
	size_t blocks_off = a1_off + 13u;
	if (blocks_off + 4u > len) return 0;
	uint32_t first_cnt = 0u;
	memcpy(&first_cnt, p + blocks_off, 4u);
	if (first_cnt == 0u || first_cnt > 256u) return 0;
	uint32_t tick = 0u;
	memcpy(&tick, p + a1_off + 1u, 4u);
	out->a1_off = a1_off;
	out->blocks_off = blocks_off;
	out->seq = seq;
	out->tick = tick;
	out->has_kind_hdr = has_kind_hdr;
	return 1;
}

int hw_rcc_physics_dgram_remap_hrp(const uint8_t *in, size_t in_len, uint32_t src_hrp_id, uint32_t dst_hrp_id,
                                   uint64_t out_seq, uint8_t *out, size_t out_cap) {
	if (!in || !out || src_hrp_id == 0u || dst_hrp_id == 0u) return 0;
	hw_rcc_physics_dgram_hdr phdr;
	if (!hw_rcc_physics_dgram_parse_hdr(in, in_len, &phdr)) return 0;

	const uint8_t *entry_meta = NULL;
	const uint8_t *entry_pay = NULL;
	uint16_t entry_plen = 0u;
	size_t off = phdr.blocks_off;
	while (off + 4u <= in_len) {
		uint32_t cnt = 0u;
		memcpy(&cnt, in + off, 4u);
		off += 4u;
		if (cnt == 0u || cnt > 256u) break;
		for (uint32_t i = 0u; i < cnt && off + 19u <= in_len; i++) {
			uint8_t peer = in[off++];
			uint32_t id = 0u;
			if (peer != 0u) {
				if (off + 4u > in_len) {
					off = in_len;
					break;
				}
				memcpy(&id, in + off, 4u);
				off += 4u;
			}
			if (off + 14u > in_len) {
				off = in_len;
				break;
			}
			const uint8_t *meta = in + off;
			uint16_t plen = (uint16_t)((uint16_t)meta[12] | ((uint16_t)meta[13] << 8));
			off += 14u;
			if (off + plen > in_len) {
				off = in_len;
				break;
			}
			const uint8_t *pay = in + off;
			off += plen;
			if (peer != 0u && id == src_hrp_id && plen >= 6u) {
				entry_meta = meta;
				entry_pay = pay;
				entry_plen = plen;
				off = in_len;
				break;
			}
		}
	}
	if (!entry_meta || !entry_pay) return 0;

	// Build outgoing kind=0x04 datagram: [0x04][varint out_seq][0x00][13B 0xa1 hdr][u32 cnt=1][0x01][dst_hrp_id][14B
	// meta][pay].
	uint8_t varint_buf[8];
	size_t vlen = rcc_encode_quic_varint(out_seq, varint_buf, sizeof(varint_buf));
	if (vlen == 0u) return -1;
	size_t total = 1u + vlen + 1u + 13u + 4u + 1u + 4u + 14u + (size_t)entry_plen;
	if (total > out_cap) return -1;

	size_t pos = 0u;
	out[pos++] = 0x04u;
	memcpy(out + pos, varint_buf, vlen);
	pos += vlen;
	out[pos++] = 0x00u;
	memcpy(out + pos, in + phdr.a1_off, 13u);
	pos += 13u;
	uint32_t one = 1u;
	memcpy(out + pos, &one, 4u);
	pos += 4u;
	out[pos++] = 0x01u;
	memcpy(out + pos, &dst_hrp_id, 4u);
	pos += 4u;
	memcpy(out + pos, entry_meta, 14u);
	pos += 14u;
	memcpy(out + pos, entry_pay, entry_plen);
	pos += entry_plen;
	return (int)pos;
}

static void session_on_dgram(rcc_session *s, const uint8_t *p, size_t len) {
	if (len < 3) return;
	const uint8_t *b = p + 3;
	size_t n = len - 3;
	if (p[0] == 0x0c && n >= 9) {
		uint8_t r[33] = {0};
		memcpy(r, b, 9);
		r[9] = 1;
		put_le(r + 17, now_us(CLOCK_REALTIME), 8);
		put_le(r + 25, now_us(CLOCK_MONOTONIC), 8);
		session_send_dgram(s, 0x05, r, sizeof(r));
	} else if (p[0] == 0x02 && n >= 15 && b[0] == 0xba && b[1] == 0x10 && b[2] == 0x16) {
		uint8_t r[49] = {0xba, 0xb9, 0x01};
		memcpy(r + 3, b + 3, 12);
		uint32_t ms = (uint32_t)(now_us(CLOCK_MONOTONIC) / 1000u);
		for (int i = 0; i < 3; i++) put_le(r + 15 + 4 * i, ms, 4);
		r[47] = 1;
		session_send_dgram(s, 0x07, r, sizeof(r));
	} else if (p[0] == HW_RCC_TOOL_DGRAM_KIND && s->room) {
		uint8_t slot = (n >= 1) ? b[0] : 0u;
		int8_t aim_x = (n >= 2) ? (int8_t)b[1] : 0;
		int8_t aim_y = (n >= 3) ? (int8_t)b[2] : 0;
		float aim_yaw_off = 0.0f;
		float aim_pitch = 0.0f;
		rcc_aim_to_angles((float)aim_x, (float)aim_y, &aim_yaw_off, &aim_pitch);
		uint8_t kind = s->equipped_tool_kind;
		if (kind == RCC_TOOL_NONE && slot >= 1u && slot <= s->tool_count) {
			kind = s->tool_kinds[slot - 1u];
		}
		uint64_t now_m = now_us(CLOCK_MONOTONIC);
		if (kind == RCC_TOOL_NONE) {
			HW_INFO("rcc", "#%u tool activate slot=%u ignored (no server-side handler; may rely on client Lua)", s->id,
			        (unsigned)slot);
		} else if ((now_m - s->last_tool_switch_us) >= 120000ULL) {
			HW_INFO("rcc", "#%u tool activate slot=%u kind=%u aim=(%d,%d) pos=(%.1f,%.1f,%.1f) yaw=%.2f", s->id,
			        (unsigned)slot, (unsigned)kind, (int)aim_x, (int)aim_y, s->last_pos[0], s->last_pos[1],
			        s->last_pos[2], s->last_yaw);
			session_activate_tool(s, kind, aim_yaw_off, aim_pitch);
		}
	} else if (p[0] == HW_RCC_TOOL_EQUIP_DGRAM_KIND && s->room) {
		uint8_t slot = (n >= 1) ? b[0] : 0u;
		if (slot == 0u) {
			session_set_equipped_tool(s, 0u, RCC_TOOL_NONE, 0);
		} else if (slot >= 1u && slot <= s->tool_count) {
			session_set_equipped_tool(s, s->tool_ids[slot - 1u], s->tool_kinds[slot - 1u], 1);
		}
	} else if (p[0] == HW_RCC_AOI_DGRAM_KIND && n >= 16 && s->room) {
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
		memcpy(&x, b, 4);
		memcpy(&y, b + 4, 4);
		memcpy(&z, b + 8, 4);
		if (!rcc_is_finite_f32(x) || !rcc_is_finite_f32(y) || !rcc_is_finite_f32(z)) return;
		if (rcc_fabsf(x) > 100000.0f || rcc_fabsf(y) > 100000.0f || rcc_fabsf(z) > 100000.0f) return;
		uint16_t yaw = (uint16_t)((uint16_t)b[12] | ((uint16_t)b[13] << 8));
		float yaw_rad = (float)yaw * (6.28318530718f / 65536.0f);
		uint16_t flags = (uint16_t)((uint16_t)b[14] | ((uint16_t)b[15] << 8));
		uint64_t now_m = now_us(CLOCK_MONOTONIC);
		int do_respawn = 0;
		int do_bcast = 0;
		float spawn_pos[3] = {0.0f, 5.0f, 0.0f};
		float fall_h = -500.0f;
		char room_id[33] = "-";
		pthread_mutex_lock(&s->st->mu);
		if (s->room) {
			snprintf(room_id, sizeof(room_id), "%s", s->room->id);
			fall_h = place_fall_height(s->room);
			if (s->room->has_custom_spawn || s->room->place_tpl) {
				room_spawn_base(s->room, spawn_pos);
				if (rcc_is_finite_f32(y) && y < fall_h) {
					x = spawn_pos[0];
					y = spawn_pos[1];
					z = spawn_pos[2];
					do_respawn = 1;
					s->void_respawns++;
				}
			}
			if (s->has_pos) {
				float ddx = x - s->last_pos[0];
				float ddz = z - s->last_pos[2];
				float dist = hypotf(ddx, ddz);
				if (dist > 0.02f && dist < 20.0f) {
					s->walk_phase += dist * 1.15f;
					s->last_move_us = now_m;
				} else {
					s->walk_phase *= 0.5f;
					if (fabsf(s->walk_phase) < 0.02f) s->walk_phase = 0.0f;
				}
			}
			s->last_pos[0] = x;
			s->last_pos[1] = y;
			s->last_pos[2] = z;
			s->last_yaw = yaw_rad;
			s->has_pos = 1;
			s->pos_dirty = 1;
			session_motion_push(s, now_m, do_respawn);
			(void)hw_rcc_aoi_player_move(&s->room->aoi, s->player_slot, s->id, x, y, z, yaw, flags, s);
			// Peers are sent the interpolated pose by hw_rcc_rooms_tick; only a teleport goes out at once.
			if (do_respawn) {
				s->last_bcast_us = now_m;
				s->pos_dirty = 0;
				do_bcast = 1;
			}
		}
		rcc_peer_snap bcast_peers[RCC_PEER_MAX_BCAST];
		size_t n_bcast = 0;
		float bcast_pos[3] = {x, y, z};
		float bcast_walk = s->walk_phase;
		hw_rcc_arms bcast_arms = s->arms;
		uint32_t my_slot = s->player_slot;
		if (do_bcast && s->room && s->peers_synced) {
			n_bcast = room_collect_other_peers_locked(s->st, s->room, s, bcast_peers, RCC_PEER_MAX_BCAST);
		}
		pthread_mutex_unlock(&s->st->mu);
		if (do_respawn) {
			HW_INFO("rcc", "#%u room=%s void-fall respawn (fall_h=%.2f) -> (%.2f, %.2f, %.2f)", s->id, room_id, fall_h,
			        spawn_pos[0], spawn_pos[1], spawn_pos[2]);
			session_send_respawn(s);
			memcpy(bcast_pos, spawn_pos, sizeof(bcast_pos));
		}
		if (n_bcast > 0) {
			hw_buf cf_pkt = {0};
			if (build_peer_cframe_packet(s->st, my_slot, bcast_pos, yaw_rad, bcast_walk, &bcast_arms, &cf_pkt) > 0) {
				for (size_t i = 0; i < n_bcast; i++) {
					session_send_bulk(bcast_peers[i].sess, &cf_pkt);
				}
			}
			hw_buf_free(&cf_pkt);
		}
	} else if (s->st && s->room && s->st->template_has_hrp) {
		hw_rcc_physics_dgram_hdr phdr;
		if (hw_rcc_physics_dgram_parse_hdr(p, len, &phdr)) {
			// Exact 0.745 ID_PHYSICS (0xa1) block walker using RFC 9000 varint datagram framing.
			// Walk blocks and pick the highest-priority HRP candidate:
			//   Tier 3: id == target_hrp (template_hrp_id)
			//   Tier 2: active_hrp_id != 0 && id == active_hrp_id
			//   Tier 1: !active_hrp_id && id < 0x4f000000u within max_d of ref_pos (closest wins)
			uint32_t target_hrp = s->st->template_hrp_id;
			size_t off = phdr.blocks_off;
			int best_tier = 0;
			uint32_t best_id = 0;
			float best_pos[3] = {0.0f, 0.0f, 0.0f};
			float best_dist_sq = 1e30f;
			while (off + 4 <= len) {
				uint32_t cnt = 0;
				memcpy(&cnt, p + off, 4);
				off += 4;
				if (cnt == 0 || cnt > 256u) break;
				for (uint32_t i = 0; i < cnt && off + 19 <= len; i++) {
					uint8_t peer = p[off++];
					uint32_t id = 0;
					if (peer != 0) {
						if (off + 4 > len) {
							off = len;
							break;
						}
						memcpy(&id, p + off, 4);
						off += 4;
					}
					if (off + 14 > len) {
						off = len;
						break;
					}
					uint16_t plen = (uint16_t)((uint16_t)p[off + 12] | ((uint16_t)p[off + 13] << 8));
					off += 14;
					if (off + plen > len) {
						off = len;
						break;
					}
					const uint8_t *pay = p + off;
					off += plen;
					if (peer == 0 || plen < 6) continue;
					int tier = 0;
					if (id == target_hrp) {
						tier = 3;
					} else if (s->active_hrp_id && id == s->active_hrp_id) {
						tier = 2;
					} else if (!s->active_hrp_id && id < 0x4f000000u) {
						tier = 1;
					} else {
						continue;
					}
					if (tier < best_tier) continue;
					// Position is ALWAYS present at pay[1..] (bit 0x10 in pay[0] is orientation-changed, not
					// position-present). exp<=4 uses compact 5-byte (12-bit signed) packing; exp>=5 uses 8-byte
					// (20-bit signed) packing.
					int exp = (int)(pay[1] & 0x0fu);
					float x = 0.0f;
					float y = 0.0f;
					float z = 0.0f;
					if (exp <= 4) {
						uint64_t v = 0;
						for (int bi = 0; bi < 5; bi++) v |= ((uint64_t)pay[1 + bi]) << (bi * 8);
						int32_t ix = (int32_t)((v >> 4) & 0xfffu);
						int32_t iy = (int32_t)((v >> 16) & 0xfffu);
						int32_t iz = (int32_t)((v >> 28) & 0xfffu);
						if (ix & 0x800) ix |= (int32_t)0xfffff000u;
						if (iy & 0x800) iy |= (int32_t)0xfffff000u;
						if (iz & 0x800) iz |= (int32_t)0xfffff000u;
						uint32_t sbits = (uint32_t)((exp - 11) + 127) << 23;
						float sc = 1.0f;
						memcpy(&sc, &sbits, 4);
						x = (float)ix * sc;
						y = (float)iy * sc;
						z = (float)iz * sc;
					} else {
						if (plen < 9) continue;
						uint64_t v = 0;
						memcpy(&v, pay + 1, 8);
						int32_t ix = (int32_t)((v >> 4) & 0xfffffu);
						int32_t iy = (int32_t)((v >> 24) & 0xfffffu);
						int32_t iz = (int32_t)((v >> 44) & 0xfffffu);
						if (ix & 0x80000) ix |= (int32_t)0xfff00000u;
						if (iy & 0x80000) iy |= (int32_t)0xfff00000u;
						if (iz & 0x80000) iz |= (int32_t)0xfff00000u;
						uint32_t sbits = (uint32_t)((exp - 19) + 127) << 23;
						float sc = 1.0f;
						memcpy(&sc, &sbits, 4);
						x = (float)ix * sc;
						y = (float)iy * sc;
						z = (float)iz * sc;
					}
					if (!rcc_is_finite_f32(x) || !rcc_is_finite_f32(y) || !rcc_is_finite_f32(z)) continue;
					if (fabsf(x) > 4000.0f || fabsf(y) > 4000.0f || fabsf(z) > 4000.0f) continue;
					float dsq = 0.0f;
					if (tier == 1) {
						float ref_pos[3] = {0.0f, 5.0f, 0.0f};
						float max_d = 64.0f;
						pthread_mutex_lock(&s->st->mu);
						if (s->has_pos) {
							memcpy(ref_pos, s->last_pos, sizeof(ref_pos));
							max_d = (y < ref_pos[1]) ? 128.0f : 32.0f;
						} else if (s->room && (s->room->has_custom_spawn || s->room->place_tpl)) {
							room_spawn_base(s->room, ref_pos);
						}
						pthread_mutex_unlock(&s->st->mu);
						float ddx = x - ref_pos[0];
						float ddy = y - ref_pos[1];
						float ddz = z - ref_pos[2];
						dsq = ddx * ddx + ddy * ddy + ddz * ddz;
						if (dsq > max_d * max_d) continue;
						if (best_tier == 1 && dsq >= best_dist_sq) continue;
					}
					best_tier = tier;
					best_id = id;
					best_pos[0] = x;
					best_pos[1] = y;
					best_pos[2] = z;
					best_dist_sq = dsq;
					if (best_tier == 3) {
						off = len;
						break;
					}
				}
			}
			if (best_tier > 0) {
				float x = best_pos[0];
				float y = best_pos[1];
				float z = best_pos[2];
				if (!s->active_hrp_id || best_id == target_hrp) s->active_hrp_id = best_id;
				int do_respawn = 0;
				int do_bcast = 0;
				float fall_h = -500.0f;
				float spawn_pos[3] = {0.0f, 5.0f, 0.0f};
				uint64_t now_m = now_us(CLOCK_MONOTONIC);
				rcc_peer_snap bcast_peers[RCC_PEER_MAX_BCAST];
				size_t n_bcast = 0;
				uint32_t my_slot = s->player_slot;
				pthread_mutex_lock(&s->st->mu);
				fall_h = place_fall_height(s->room);
				if (s->room && (s->room->has_custom_spawn || s->room->place_tpl)) {
					room_spawn_base(s->room, spawn_pos);
				}
				if (s->has_pos) {
					float ddx = x - s->last_pos[0];
					float ddz = z - s->last_pos[2];
					float dist = rcc_sqrtf(ddx * ddx + ddz * ddz);
					if (dist > 0.02f && dist < 20.0f) {
						s->walk_phase += dist * 1.4f;
						if (s->walk_phase > 628.3185f) s->walk_phase -= 628.3185f;
						s->last_yaw = atan2f(-ddx, -ddz);
					} else if (dist <= 0.02f) {
						s->walk_phase = 0.0f;
					}
				}
				s->last_pos[0] = x;
				s->last_pos[1] = y;
				s->last_pos[2] = z;
				s->has_pos = 1;
				s->last_move_us = now_m;
				s->native_phys_us = now_m;
				// Do not mark pos_dirty for native 0xa1 updates so hw_rcc_rooms_tick does not overwrite
				// client physics interpolation with 0xdd BasePart.CFrame snaps.
				s->pos_dirty = 0;
				(void)hw_rcc_aoi_player_move(&s->room->aoi, s->player_slot, s->id, x, y, z, 0u, 0u, s);
				uint32_t new_cell = hw_rcc_aoi_cell_for_pos(&s->room->aoi, x, z);
				uint32_t prev_cell = new_cell;
				int cell_changed = 0;
				if (!s->room->phys_state) {
					s->room->phys_state = calloc(s->room->max_players ? s->room->max_players : 1u,
					                             sizeof(*s->room->phys_state));
				}
				if (s->room->phys_state && s->player_slot < s->room->max_players) {
					if (!s->room->phys_state[s->player_slot].has_aoi_cell ||
					    s->room->phys_state[s->player_slot].last_aoi_cell != new_cell) {
						prev_cell = s->room->phys_state[s->player_slot].has_aoi_cell
						                ? s->room->phys_state[s->player_slot].last_aoi_cell
						                : new_cell;
						cell_changed = s->room->phys_state[s->player_slot].has_aoi_cell ? 1 : 0;
						s->room->phys_state[s->player_slot].last_aoi_cell = new_cell;
						s->room->phys_state[s->player_slot].has_aoi_cell = 1u;
						if (cell_changed) {
							s->room->stream_cell_transitions++;
							s->room->stream_updates_sent++;
						}
					}
				}
				uint32_t aoi_r_snap = s->room->aoi_radius ? s->room->aoi_radius : 1u;
				if (y < fall_h) {
					do_respawn = 1;
					s->void_respawns++;
					memcpy(s->last_pos, spawn_pos, sizeof(s->last_pos));
				}
				if (do_respawn || now_m - s->last_bcast_us >= 20000u) {
					s->last_bcast_us = now_m;
					do_bcast = 1;
				}
				if (do_bcast && s->room && s->peers_synced) {
					n_bcast = room_collect_other_peers_locked(s->st, s->room, s, bcast_peers, RCC_PEER_MAX_BCAST);
				}
				uint64_t mv_lobby = s->room ? s->room->lobby_id : 0;
				uint64_t mv_uid = (uint64_t)s->account_id;
				float mv_yaw = s->last_yaw;
				pthread_mutex_unlock(&s->st->mu);
				if (s->st->engine_ready && mv_lobby && mv_uid != 0) {
					engine_enqueue_evt(s->st, 3u, mv_lobby, mv_uid, 0, x, y, z, mv_yaw, NULL);
				}
				if (do_respawn) {
					if (s->st->template_has_humanoid && s->st->template_has_health_prop) {
						hw_buf hp_pkt = {0};
						uint8_t hp_id_le[2] = {(uint8_t)s->st->template_health_prop_id,
						                       (uint8_t)(s->st->template_health_prop_id >> 8)};
						int hrc = put_u8(&hp_pkt, 0xba) | put_u8(&hp_pkt, 0xdd) |
						          put_ref(&hp_pkt, s->st->template_humanoid_id) | put_bytes(&hp_pkt, hp_id_le, 2) |
						          put_u8(&hp_pkt, 1) | put_f32(&hp_pkt, 0.0f) | put_u8(&hp_pkt, 0x00);
						if (hrc == 0) session_send_bulk(s, &hp_pkt);
						hw_buf_free(&hp_pkt);
					}
					session_send_respawn(s);
				} else if (n_bcast > 0) {
					if (cell_changed) {
						char su[128];
						snprintf(su, sizeof(su), "{\"t\":\"stream_update\",\"cell\":%u,\"prevCell\":%u,\"radius\":%u}",
						         new_cell, prev_cell, aoi_r_snap);
						session_send_control(s, su);
					}
					// Relay native ID_PHYSICS (0xa1) datagram with HRP ref remapped to peer_base_id(slot) + 3,
					// preserving tick, orientation quaternion, and linear/angular velocity verbatim.
					uint32_t peer_hrp_id = peer_base_id(my_slot) + 3u;
					uint8_t relay_buf[1280];
					for (size_t bi = 0; bi < n_bcast; bi++) {
						rcc_session *dst = bcast_peers[bi].sess;
						if (!dst || !dst->ws) continue;
						uint64_t out_seq = (uint64_t)(++dst->dgram_seq[0x04u]);
						int rlen = hw_rcc_physics_dgram_remap_hrp(p, len, best_id, peer_hrp_id, out_seq, relay_buf,
						                                          sizeof(relay_buf));
						if (rlen > 0 && rcc_phys_budget_consume(s->room, dst->player_slot, now_m, (size_t)rlen)) {
							(void)session_send_frame(dst, HW_RCC_T_DGRAM, 0, relay_buf, (size_t)rlen);
							dst->dgrams_out++;
						}
					}
				}
			}
		} else if (p[0] != 0x05 && p[0] != 0x07 && s->logged_unknown_dgrams < 5u) {
			s->logged_unknown_dgrams++;
			uint8_t b0 = len > 0 ? p[0] : 0, b1 = len > 1 ? p[1] : 0, b2 = len > 2 ? p[2] : 0, b3 = len > 3 ? p[3] : 0;
			uint8_t b4 = len > 4 ? p[4] : 0, b5 = len > 5 ? p[5] : 0, b6 = len > 6 ? p[6] : 0, b7 = len > 7 ? p[7] : 0;
			HW_INFO("rcc", "#%u unhandled dgram len=%zu head=%02x%02x%02x%02x%02x%02x%02x%02x", s->id, len, b0, b1, b2,
			        b3, b4, b5, b6, b7);
		}
	} else if (p[0] != 0x05 && p[0] != 0x07 && s->logged_unknown_dgrams < 5u) {
		s->logged_unknown_dgrams++;
		uint8_t b0 = len > 0 ? p[0] : 0, b1 = len > 1 ? p[1] : 0, b2 = len > 2 ? p[2] : 0, b3 = len > 3 ? p[3] : 0;
		uint8_t b4 = len > 4 ? p[4] : 0, b5 = len > 5 ? p[5] : 0, b6 = len > 6 ? p[6] : 0, b7 = len > 7 ? p[7] : 0;
		HW_INFO("rcc", "#%u unhandled dgram len=%zu head=%02x%02x%02x%02x%02x%02x%02x%02x", s->id, len, b0, b1, b2, b3,
		        b4, b5, b6, b7);
	}
}

static void room_console_push_locked(rcc_room *r, uint8_t level, const char *fmt, ...) {
	if (!r || !fmt) return;
	if (!r->console_ring) {
		r->console_ring = calloc(RCC_CONSOLE_RING_SIZE, sizeof(*r->console_ring));
		if (!r->console_ring) return;
	}
	uint64_t seq = ++r->console_next_seq;
	size_t idx = (size_t)((seq - 1u) % RCC_CONSOLE_RING_SIZE);
	rcc_console_line *ln = &r->console_ring[idx];
	ln->seq = seq;
	ln->ts_ms = (int64_t)(now_us(CLOCK_REALTIME) / 1000ULL);
	ln->level = level;
	va_list ap;
	va_start(ap, fmt);
	(void)vsnprintf(ln->msg, sizeof(ln->msg), fmt, ap);
	va_end(ap);
}

static void room_console_append_json_locked(hw_buf *b, const rcc_room *r, uint64_t since_seq) {
	if (!b || !r) return;
	(void)json_append(b, "{\"ok\":true,\"roomId\":");
	(void)json_append_escaped(b, r->id);
	char seq_buf[64];
	int sn = snprintf(seq_buf, sizeof(seq_buf), ",\"nextSeq\":%llu,\"lines\":[",
	                  (unsigned long long)r->console_next_seq);
	if (sn > 0) (void)put_bytes(b, seq_buf, (size_t)sn);
	int first = 1;
	if (r->console_ring && r->console_next_seq > 0 && since_seq < r->console_next_seq) {
		uint64_t total = r->console_next_seq;
		uint64_t start = (total > RCC_CONSOLE_RING_SIZE) ? (total - RCC_CONSOLE_RING_SIZE + 1u) : 1u;
		if (since_seq >= start) start = since_seq + 1u;
		for (uint64_t q = start; q <= total; q++) {
			const rcc_console_line *ln = &r->console_ring[(size_t)((q - 1u) % RCC_CONSOLE_RING_SIZE)];
			if (ln->seq != q) continue;
			const char *lvl = (ln->level == 1u)   ? "warn"
			                  : (ln->level == 2u) ? "error"
			                  : (ln->level == 3u) ? "output"
			                                      : "info";
			char lhdr[128];
			int lhn = snprintf(lhdr, sizeof(lhdr),
			                   "%s{\"seq\":%llu,\"tsMs\":%lld,\"level\":\"%s\",\"msg\":", first ? "" : ",",
			                   (unsigned long long)ln->seq, (long long)ln->ts_ms, lvl);
			if (lhn > 0) (void)put_bytes(b, lhdr, (size_t)lhn);
			(void)json_append_escaped(b, ln->msg);
			(void)put_u8(b, '}');
			first = 0;
		}
	}
	(void)put_bytes(b, "]}\n", 3);
	(void)put_u8(b, '\0');
}

static size_t rcc_phys_batch_init(uint8_t *out, size_t cap, uint64_t seq, uint32_t tick, size_t *cnt_off_out) {
	if (!out || cap < 24u || !cnt_off_out) return 0u;
	uint8_t vbuf[8];
	size_t vlen = rcc_encode_quic_varint(seq, vbuf, sizeof(vbuf));
	if (vlen == 0u || 1u + vlen + 1u + 13u + 4u > cap) return 0u;
	size_t wp = 0u;
	out[wp++] = 0x04u;
	memcpy(out + wp, vbuf, vlen);
	wp += vlen;
	out[wp++] = 0x00u;
	out[wp++] = 0xa1u;
	memcpy(out + wp, &tick, 4u);
	wp += 4u;
	memset(out + wp, 0, 8u);
	wp += 8u;
	*cnt_off_out = wp;
	uint32_t zero_cnt = 0u;
	memcpy(out + wp, &zero_cnt, 4u);
	wp += 4u;
	return wp;
}

static int rcc_phys_batch_append_pos(uint8_t *buf, size_t *len_io, size_t cap, size_t cnt_off, uint32_t hrp_id,
                                     const float pos[3]) {
	// Entry layout: [0x01][u32 hrp_id][14B meta (plen=12)][f32 x, y, z]. Keeps datagram <= 1200 B MTU.
	const size_t entry_len = 1u + 4u + 14u + 12u;
	if (!buf || !len_io || !pos || *len_io + entry_len > cap || cnt_off + 4u > *len_io) return 0;
	uint32_t cnt = 0u;
	memcpy(&cnt, buf + cnt_off, 4u);
	if (cnt >= 256u) return 0;
	size_t wp = *len_io;
	buf[wp++] = 0x01u;
	memcpy(buf + wp, &hrp_id, 4u);
	wp += 4u;
	memset(buf + wp, 0, 14u);
	buf[wp + 12u] = 12u;
	buf[wp + 13u] = 0u;
	wp += 14u;
	memcpy(buf + wp, pos, 12u);
	wp += 12u;
	cnt++;
	memcpy(buf + cnt_off, &cnt, 4u);
	*len_io = wp;
	return 1;
}

static void rcc_room_aoi_send_cb(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len,
                                 void *ctx) {
	(void)recipient_slot;
	rcc_room *room = ctx;
	rcc_session *dst = recipient_ud;
	if (!dst || !dst->ws || !buf || len == 0) return;
	(void)session_send_frame(dst, HW_RCC_T_DGRAM, 0, buf, len);
	dst->dgrams_out++;
	if (room) room->stream_updates_sent++;
}

static rcc_presence_snap presence_collect_locked(const rcc_rooms_state *st, const char *place_name);
static void presence_enqueue(rcc_rooms_state *st, rcc_presence_snap snap);

size_t hw_rcc_rooms_tick(void *state) {
	rcc_rooms_state *st = state;
	if (!st) return 0;
	size_t total_pkts = 0;
	uint64_t now = now_us(CLOCK_MONOTONIC);
	typedef struct dyn_evt {
		rcc_room *room;
		uint32_t id;
		uint32_t owner_id;
		uint8_t kind;
		uint8_t action; // 1=move, 2=destroy, 3=explode
		float pos[3];
		float vel[3];
		float yaw;
	} dyn_evt;
	typedef struct settle_evt {
		rcc_session *sess;
		float pos[3];
	} settle_evt;
	typedef struct peer_sync_evt {
		rcc_session *src;
		uint32_t slot;
		float pos[3];
		float yaw;
		float walk_phase;
		hw_rcc_arms arms;
		uint8_t send_shoulders;
		rcc_session *dsts[RCC_PEER_MAX_BCAST];
		size_t n_dsts;
	} peer_sync_evt;
	typedef struct reap_evt {
		hw_app_ws_conn *ws;
		uint32_t gone_slot;
		rcc_session *dsts[RCC_PEER_MAX_BCAST];
		size_t n_dsts;
		rcc_room_deferred def;
		rcc_presence_snap psnap;
		int has_psnap;
	} reap_evt;
	reap_evt reaps[16];
	size_t nreaps = 0;
	settle_evt settles[16];
	size_t nsettles = 0;
	peer_sync_evt peer_syncs[32];
	size_t npeer_syncs = 0;
	rcc_session *keepalives[64];
	size_t nkeepalives = 0;
	dyn_evt evts[128];
	size_t nevts = 0;
	typedef struct {
		rcc_room *room;
		rcc_session *peers[64];
		size_t n_peers;
		uint32_t tick;
		uint32_t active;
		uint32_t avg_rtt_us;
		uint64_t phys_suppressed;
	} stats_emit_evt;
	stats_emit_evt stats_evts[16];
	size_t nstats_evts = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->max_rooms; i++) {
		rcc_room *room = &st->rooms[i];
		if (!room->used) continue;
		if (room->active_players == 0) {
			uint64_t grace = room->ever_joined ? RCC_EMPTY_ROOM_GRACE_US : RCC_NEVER_JOINED_REAP_US;
			if (nreaps < HW_ARRAY_LEN(reaps) && room->empty_since_us > 0 && now >= room->empty_since_us &&
			    (now - room->empty_since_us) >= grace) {
				reap_evt *re = &reaps[nreaps++];
				memset(re, 0, sizeof(*re));
				char place_copy[128];
				snprintf(place_copy, sizeof(place_copy), "%s", room->place_name);
				HW_INFO("rcc", "reaping empty room %s (ever_joined=%u, grace_s=%llu)", room->id,
				        (unsigned)room->ever_joined, (unsigned long long)(grace / 1000000ULL));
				room_clear_locked(st, room, 1, &re->def);
				re->psnap = presence_collect_locked(st, place_copy);
				re->has_psnap = 1;
			}
			continue;
		}
		if (room->active_players > 0) {
			for (uint32_t si = 0; si < room->max_players; si++) {
				rcc_session *ss = slab_at(&room->slab, si);
				if (!ss || !ss->ws) continue;
				if (nreaps < HW_ARRAY_LEN(reaps) && ss->peers_synced && ss->last_rx_us != 0 && now >= ss->last_rx_us &&
				    (now - ss->last_rx_us) >= RCC_INACTIVITY_REAP_US) {
					reap_evt *re = &reaps[nreaps++];
					memset(re, 0, sizeof(*re));
					re->ws = ss->ws;
					re->gone_slot = ss->player_slot;
					re->ws->app_ud = NULL;
					ss->ws = NULL;
					ss->peers_synced = 0;
					int was_ready = ss->ready;
					unsigned rsid = ss->id;
					char place_copy[128];
					snprintf(place_copy, sizeof(place_copy), "%s", room->place_name);
					re->n_dsts = room_collect_other_sessions_locked(room, ss, re->dsts, RCC_PEER_MAX_BCAST);
					(void)hw_rcc_aoi_player_remove(&room->aoi, ss->player_slot);
					if (slab_release(room, ss) == 0) {
						if (room->active_players > 0) room->active_players--;
						if (was_ready && room->ready_players > 0) room->ready_players--;
					}
					if (room->active_players == 0) {
						room->empty_since_us = now_us(CLOCK_MONOTONIC);
						HW_INFO("rcc", "#%u reaped after %llus inactivity; room %s empty, grace=%llus", rsid,
						        (unsigned long long)(RCC_INACTIVITY_REAP_US / 1000000ULL), room->id,
						        (unsigned long long)((room->ever_joined ? RCC_EMPTY_ROOM_GRACE_US
						                                                : RCC_NEVER_JOINED_REAP_US) /
						                             1000000ULL));
					} else {
						HW_INFO("rcc", "#%u reaped after %llus inactivity from room %s (%zu/%zu remaining)", rsid,
						        (unsigned long long)(RCC_INACTIVITY_REAP_US / 1000000ULL), room->id,
						        room->active_players, room->max_players);
					}
					re->psnap = presence_collect_locked(st, place_copy);
					re->has_psnap = 1;
					continue;
				}
				if (nkeepalives < HW_ARRAY_LEN(keepalives) &&
				    (ss->last_keepalive_us == 0 || now - ss->last_keepalive_us >= RCC_KEEPALIVE_INTERVAL_US)) {
					ss->last_keepalive_us = now;
					if (room->phys_state && ss->player_slot < room->max_players) {
						room->phys_state[ss->player_slot].ping_sent_us = now;
					}
					keepalives[nkeepalives++] = ss;
				}
				if (room->paused) continue;
				hw_rcc_arms_set_walk(&ss->arms, sinf(ss->walk_phase) * 0.65f);
				(void)hw_rcc_arms_step(&ss->arms, now);
				if (ss->peers_synced && ss->has_pos) {
					if (ss->walk_phase != 0.0f && ss->last_move_us != 0 && now >= ss->last_move_us &&
					    (now - ss->last_move_us) >= 150000u) {
						ss->walk_phase = 0.0f;
						ss->pos_dirty = 1;
					}
					int arms_busy = hw_rcc_arms_moving(&ss->arms);
					if (arms_busy || !ss->sent_shoulder_valid || ss->sent_shoulder[0] != ss->arms.shoulder[0] ||
					    ss->sent_shoulder[1] != ss->arms.shoulder[1]) {
						ss->pos_dirty = 1;
					}
					if (npeer_syncs < HW_ARRAY_LEN(peer_syncs) && ss->pos_dirty &&
					    (now - ss->last_bcast_us) >= 20000u) {
						peer_sync_evt *pe = &peer_syncs[npeer_syncs];
						float out_pos[3];
						float out_yaw = ss->last_yaw;
						int mstate = HW_RCC_MOTION_EMPTY;
						memcpy(out_pos, ss->last_pos, sizeof(out_pos));
						if (ss->native_phys_us == 0 || now < ss->native_phys_us || now - ss->native_phys_us > 500000u) {
							// Server-authored stream: send the pose a fixed delay in the past, interpolated.
							hw_rcc_motion_sample smp;
							uint64_t render = hw_rcc_motion_advance(&ss->motion, now);
							mstate = hw_rcc_motion_sample_at(&ss->motion, render, &smp);
							if (mstate != HW_RCC_MOTION_EMPTY) {
								memcpy(out_pos, smp.pos, sizeof(out_pos));
								out_yaw = smp.yaw;
								session_motion_note_sent(ss, now, out_pos, &smp);
							}
						}
						int keep = (mstate == HW_RCC_MOTION_INTERP || mstate == HW_RCC_MOTION_EXTRAP) || arms_busy;
						ss->pos_dirty = keep ? 1 : 0;
						ss->last_bcast_us = now;
						if (!arms_busy && rcc_phys_sleep_check(room, ss->player_slot, now, out_pos)) {
							continue;
						}
						size_t nd = room_collect_other_sessions_locked(room, ss, pe->dsts, RCC_PEER_MAX_BCAST);
						if (nd > 0) {
							pe->src = ss;
							pe->slot = ss->player_slot;
							memcpy(pe->pos, out_pos, sizeof(pe->pos));
							pe->yaw = out_yaw;
							pe->walk_phase = ss->walk_phase;
							pe->arms = ss->arms;
							pe->send_shoulders = (uint8_t)(!ss->sent_shoulder_valid ||
							                               ss->sent_shoulder[0] != ss->arms.shoulder[0] ||
							                               ss->sent_shoulder[1] != ss->arms.shoulder[1]);
							ss->sent_shoulder[0] = ss->arms.shoulder[0];
							ss->sent_shoulder[1] = ss->arms.shoulder[1];
							ss->sent_shoulder_valid = 1;
							pe->n_dsts = nd;
							npeer_syncs++;
						}
					}
				}
				if (nevts < 128u && ss->sword_swing_tool_id && now >= ss->sword_swing_until_us) {
					evts[nevts].room = room;
					evts[nevts].id = ss->sword_swing_tool_id;
					evts[nevts].owner_id = ss->id;
					evts[nevts].kind = 0u;
					evts[nevts].action = 5u; // restore upright Sword grip
					nevts++;
					ss->sword_swing_tool_id = 0;
				}
				if (nevts < 128u && ss->has_forcefield && now >= ss->forcefield_until_us) {
					ss->has_forcefield = 0;
					evts[nevts].room = room;
					evts[nevts].id = 0x4f000002u;
					evts[nevts].owner_id = ss->id;
					evts[nevts].kind = ss->player_slot;
					evts[nevts].action = 4u; // expire ForceField
					nevts++;
				}
			}
		}
		if (room->paused) continue;
		if ((room->has_custom_spawn || room->place_tpl) && st->template_has_hrp && st->template_has_cframe_prop) {
			for (uint32_t si = 0; si < room->max_players && nsettles < 16u; si++) {
				rcc_session *ss = slab_at(&room->slab, si);
				if (!ss || !ss->ws || ss->settle_spawn_sent || ss->has_pos || ss->join_us == 0) continue;
				if (now >= ss->join_us && now - ss->join_us >= 1200000u) {
					ss->settle_spawn_sent = 1;
					settles[nsettles].sess = ss;
					float base_sp[3];
					room_spawn_base(room, base_sp);
					rcc_slot_spawn_pos(base_sp, ss->player_slot, settles[nsettles].pos);
					nsettles++;
				}
			}
		}
		hw_rcc_aoi_tick_stats ts;
		memset(&ts, 0, sizeof(ts));
		room->tick_count++;
		for (size_t pi = 0; pi < RCC_MAX_PENDING_INVOKE; pi++) {
			if (room->pending_invokes[pi].used && now >= room->pending_invokes[pi].expire_us) {
				room->pending_invokes[pi].used = 0u;
			}
		}
		uint32_t aoi_r = room->aoi_radius ? room->aoi_radius : 1u;
		if (hw_rcc_aoi_flush_tick(&room->aoi, room->tick++, aoi_r, rcc_room_aoi_send_cb, room, &ts) == 0) {
			total_pkts += (size_t)ts.packets_sent;
		}
		if (nstats_evts < HW_ARRAY_LEN(stats_evts) && room->active_players > 0 && !room->paused &&
		    (room->last_stats_emit_us == 0 ||
		     (now >= room->last_stats_emit_us && now - room->last_stats_emit_us >= 5000000ULL))) {
			room->last_stats_emit_us = now;
			stats_emit_evt *se = &stats_evts[nstats_evts++];
			memset(se, 0, sizeof(*se));
			se->room = room;
			se->tick = room->tick;
			se->active = (uint32_t)room->active_players;
			se->phys_suppressed = room->phys_suppressed_total;
			uint64_t rsum = 0, rcnt = 0;
			for (uint32_t si = 0; si < room->max_players && se->n_peers < HW_ARRAY_LEN(se->peers); si++) {
				rcc_session *ss = slab_at(&room->slab, si);
				if (ss && ss->ws && ss->ready) se->peers[se->n_peers++] = ss;
				if (room->phys_state && si < room->max_players && room->phys_state[si].rtt_us > 0) {
					rsum += room->phys_state[si].rtt_us;
					rcnt++;
				}
			}
			se->avg_rtt_us = rcnt ? (uint32_t)(rsum / rcnt) : 0u;
			if (se->n_peers > 0) room->stats_packets_sent++;
		}
		float surf_y = room->place_tpl ? room->place_tpl->spawn_surface_y : 0.0f;
		for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
			rcc_dyn_part *dp = &room->dyn_parts[di];
			if (!dp->used) continue;
			if (now >= dp->exp_us) {
				if (nevts < 128u) {
					evts[nevts].room = room;
					evts[nevts].id = dp->id;
					evts[nevts].owner_id = dp->owner_session_id;
					evts[nevts].kind = dp->kind;
					evts[nevts].action = (dp->kind == RCC_TOOL_TIMEBOMB || dp->kind == RCC_TOOL_ROCKET) ? 3u : 2u;
					memcpy(evts[nevts].pos, dp->pos, 12);
					nevts++;
				}
				dp->used = 0;
				room_clear_instance_meta_locked(room, dp->id);
				continue;
			}
			if (dp->kind == RCC_TOOL_TIMEBOMB && now >= dp->next_flash_us) {
				dp->flash_state ^= 1u;
				uint64_t rem = dp->exp_us - now;
				dp->next_flash_us = now + (rem < 1000000u ? 100000u : 250000u);
				if (nevts < 128u) {
					evts[nevts].room = room;
					evts[nevts].id = dp->id;
					evts[nevts].owner_id = dp->owner_session_id;
					evts[nevts].kind = dp->flash_state;
					evts[nevts].action = 6u; // flash Timebomb Color3uint8
					nevts++;
				}
			}
			if (dp->kind == RCC_TOOL_ROCKET || dp->kind == RCC_TOOL_SLINGSHOT || dp->kind == RCC_TOOL_PAINTBALL ||
			    dp->kind == RCC_TOOL_SUPERBALL || dp->kind == RCC_TOOL_SNOWBALL) {
				if (dp->kind == RCC_TOOL_SLINGSHOT || dp->kind == RCC_TOOL_SUPERBALL ||
				    dp->kind == RCC_TOOL_PAINTBALL || dp->kind == RCC_TOOL_SNOWBALL) {
					dp->vel[1] -= 0.06f;
				}
				dp->pos[0] += dp->vel[0];
				dp->pos[1] += dp->vel[1];
				dp->pos[2] += dp->vel[2];
				if (dp->kind == RCC_TOOL_SUPERBALL && dp->pos[1] < surf_y + 0.8f && dp->vel[1] < 0.0f) {
					dp->pos[1] = surf_y + 0.8f;
					dp->vel[1] = -dp->vel[1] * 0.8f;
				} else if (dp->kind == RCC_TOOL_ROCKET && dp->pos[1] <= surf_y + 0.5f) {
					if (nevts < 128u) {
						evts[nevts].room = room;
						evts[nevts].id = dp->id;
						evts[nevts].owner_id = dp->owner_session_id;
						evts[nevts].kind = dp->kind;
						evts[nevts].action = 3u;
						memcpy(evts[nevts].pos, dp->pos, 12);
						nevts++;
					}
					dp->used = 0;
					room_clear_instance_meta_locked(room, dp->id);
					continue;
				} else if ((dp->kind == RCC_TOOL_SLINGSHOT || dp->kind == RCC_TOOL_PAINTBALL ||
				            dp->kind == RCC_TOOL_SNOWBALL) &&
				           dp->pos[1] <= surf_y + 0.25f) {
					if (nevts < 128u) {
						evts[nevts].room = room;
						evts[nevts].id = dp->id;
						evts[nevts].owner_id = dp->owner_session_id;
						evts[nevts].kind = dp->kind;
						evts[nevts].action = 2u;
						nevts++;
					}
					dp->used = 0;
					room_clear_instance_meta_locked(room, dp->id);
					continue;
				}
				if (nevts < 128u) {
					evts[nevts].room = room;
					evts[nevts].id = dp->id;
					evts[nevts].owner_id = dp->owner_session_id;
					evts[nevts].kind = dp->kind;
					evts[nevts].action = 1u;
					memcpy(evts[nevts].pos, dp->pos, 12);
					memcpy(evts[nevts].vel, dp->vel, 12);
					evts[nevts].yaw = dp->yaw;
					nevts++;
				}
			}
		}
	}
	pthread_mutex_unlock(&st->mu);
	for (size_t i = 0; i < nreaps; i++) {
		if (reaps[i].n_dsts > 0) {
			hw_buf del_pkt = {0};
			if (build_peer_delete_packet(reaps[i].gone_slot, &del_pkt) > 0) {
				for (size_t j = 0; j < reaps[i].n_dsts; j++) {
					session_send_bulk(reaps[i].dsts[j], &del_pkt);
				}
			}
			hw_buf_free(&del_pkt);
		}
		if (reaps[i].ws && reaps[i].ws->close) {
			(reaps[i].ws->close)(reaps[i].ws, 4008, "inactivity timeout");
		}
		engine_detach_room(st, reaps[i].def.destroy_lobby_id);
		room_deferred_flush(&reaps[i].def);
		if (reaps[i].has_psnap) presence_enqueue(st, reaps[i].psnap);
	}
	for (size_t i = 0; i < nsettles; i++) {
		session_send_spawn_cframe(settles[i].sess, settles[i].pos);
	}
	for (size_t i = 0; i < npeer_syncs; i++) {
		hw_buf cf_pkt = {0};
		if (build_peer_cframe_packet(st, peer_syncs[i].slot, peer_syncs[i].pos, peer_syncs[i].yaw,
		                             peer_syncs[i].walk_phase, &peer_syncs[i].arms, &cf_pkt) > 0) {
			for (size_t j = 0; j < peer_syncs[i].n_dsts; j++) {
				session_send_bulk(peer_syncs[i].dsts[j], &cf_pkt);
			}
			total_pkts += peer_syncs[i].n_dsts;
		}
		hw_buf_free(&cf_pkt);
		if (peer_syncs[i].send_shoulders) {
			hw_buf sh_pkt = {0};
			if (build_peer_arms_pose(st, peer_syncs[i].slot, &peer_syncs[i].arms, &sh_pkt) > 0) {
				for (size_t j = 0; j < peer_syncs[i].n_dsts; j++) {
					session_send_bulk(peer_syncs[i].dsts[j], &sh_pkt);
				}
				total_pkts += peer_syncs[i].n_dsts;
			}
			hw_buf_free(&sh_pkt);
		}
	}
	if (nkeepalives > 0) {
		static const uint8_t K_EMPTY_ITEM_BATCH[2] = {0xba, 0x00};
		hw_buf ka_msg = {0};
		int ka_ok = (hw_rcc_stream_msg_encode(&ka_msg, 1, K_EMPTY_ITEM_BATCH, sizeof(K_EMPTY_ITEM_BATCH)) == 0);
		for (size_t i = 0; i < nkeepalives; i++) {
			rcc_session *ks = keepalives[i];
			if (!ks || !ks->ws) continue;
			if (ka_ok) {
				(void)session_send_frame(ks, HW_RCC_T_DATA, session_channel_stream(ks, K_KEEPALIVE_HDR),
				                         hw_buf_head(&ka_msg), hw_buf_avail(&ka_msg));
				total_pkts++;
			}
			session_send_control(ks, "{\"t\":\"ping\"}");
			if (ks->ws->send) {
				(void)(ks->ws->send)(ks->ws, HW_APP_WS_PING, NULL, 0);
			}
		}
		hw_buf_free(&ka_msg);
	}
	if (npeer_syncs > 1) {
		// Pack multiple peer HRP updates into a single <= 1200 B ID_PHYSICS (0xa1) batch datagram (cnt > 1).
		uint8_t batch_buf[1200];
		size_t cnt_off = 0u;
		size_t batch_len = rcc_phys_batch_init(batch_buf, sizeof(batch_buf), 1u, (uint32_t)(now / 1000u), &cnt_off);
		size_t packed = 0u;
		if (batch_len > 0u) {
			for (size_t pi = 0; pi < npeer_syncs; pi++) {
				if (rcc_phys_batch_append_pos(batch_buf, &batch_len, sizeof(batch_buf), cnt_off,
				                              peer_base_id(peer_syncs[pi].slot) + 3u, peer_syncs[pi].pos)) {
					packed++;
				}
			}
			if (packed > 1u && peer_syncs[0].src && peer_syncs[0].src->room) {
				pthread_mutex_lock(&st->mu);
				peer_syncs[0].src->room->phys_batches_sent++;
				peer_syncs[0].src->room->phys_batched_entries += (uint64_t)packed;
				pthread_mutex_unlock(&st->mu);
			}
		}
	}
	for (size_t i = 0; i < nstats_evts; i++) {
		stats_emit_evt *se = &stats_evts[i];
		if (se->n_peers == 0) continue;
		char smsg[192];
		snprintf(smsg, sizeof(smsg),
		         "{\"t\":\"server_stats\",\"tick\":%u,\"activePlayers\":%u,\"avgRttMs\":%.2f,\"physSuppressed\":%llu}",
		         se->tick, se->active, (double)se->avg_rtt_us / 1000.0, (unsigned long long)se->phys_suppressed);
		for (size_t pi = 0; pi < se->n_peers; pi++) {
			session_send_control(se->peers[pi], smsg);
		}
	}
	for (size_t i = 0; i < nevts; i++) {
		hw_buf pkt = {0};
		if (evts[i].action == 1u) {
			if (build_dyn_part_move(st, evts[i].id, evts[i].pos, (evts[i].kind == RCC_TOOL_ROCKET) ? evts[i].vel : NULL,
			                        evts[i].yaw, &pkt) > 0)
				room_bcast_bulk(st, evts[i].room, &pkt);
			if (session_damage_peers_near(st, evts[i].room, evts[i].owner_id, evts[i].pos, 3.0f,
			                              (evts[i].kind == RCC_TOOL_ROCKET) ? 60.0f : 25.0f) > 0) {
				hw_buf dpkt = {0};
				if (evts[i].kind == RCC_TOOL_ROCKET) {
					room_spawn_explosion(st, evts[i].room, evts[i].owner_id, evts[i].pos, 12.0f);
					session_damage_peers_near(st, evts[i].room, evts[i].owner_id, evts[i].pos, 12.0f, 60.0f);
				}
				if (build_dyn_part_destroy(evts[i].id, &dpkt) > 0) room_bcast_bulk(st, evts[i].room, &dpkt);
				hw_buf_free(&dpkt);
				pthread_mutex_lock(&st->mu);
				for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
					if (evts[i].room->dyn_parts[di].used && evts[i].room->dyn_parts[di].id == evts[i].id) {
						evts[i].room->dyn_parts[di].used = 0;
						room_clear_instance_meta_locked(evts[i].room, evts[i].id);
						break;
					}
				}
				pthread_mutex_unlock(&st->mu);
			}
		} else if (evts[i].action == 3u) {
			float rad = (evts[i].kind == RCC_TOOL_ROCKET) ? 12.0f : 14.0f;
			float dmg = (evts[i].kind == RCC_TOOL_ROCKET) ? 75.0f : 100.0f;
			room_spawn_explosion(st, evts[i].room, evts[i].owner_id, evts[i].pos, rad);
			session_damage_peers_near(st, evts[i].room, evts[i].owner_id, evts[i].pos, rad, dmg);
			if (build_dyn_part_destroy(evts[i].id, &pkt) > 0) room_bcast_bulk(st, evts[i].room, &pkt);
		} else if (evts[i].action == 5u) {
			rcc_session *owner = NULL;
			rcc_peer_snap others[RCC_PEER_MAX_BCAST];
			size_t n_others = 0;
			uint32_t owner_slot = 0;
			hw_rcc_arms rest_arms;
			memset(&rest_arms, 0, sizeof(rest_arms));
			pthread_mutex_lock(&st->mu);
			for (uint32_t si = 0; si < evts[i].room->max_players; si++) {
				rcc_session *ss = slab_at(&evts[i].room->slab, si);
				if (ss && ss->id == evts[i].owner_id) {
					owner = ss;
					owner_slot = ss->player_slot;
					hw_rcc_arms_clear_override(&owner->arms, HW_RCC_ARM_RIGHT);
					owner->pos_dirty = 1;
					rest_arms = owner->arms;
					break;
				}
			}
			if (owner && owner->peers_synced) {
				n_others = room_collect_other_peers_locked(st, evts[i].room, owner, others, RCC_PEER_MAX_BCAST);
			}
			pthread_mutex_unlock(&st->mu);
			if (owner && build_tool_grip_update(st, evts[i].id, 0, &pkt) > 0) {
				session_send_bulk(owner, &pkt);
			}
			hw_buf_free(&pkt);
			if (owner && build_local_right_shoulder_c0_update(st, 0.0f, &pkt) > 0) {
				session_send_bulk(owner, &pkt);
			}
			hw_buf_free(&pkt);
			if (n_others > 0 && build_tool_grip_update(st, peer_base_id(owner_slot) + 20u, 0, &pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi].sess, &pkt);
			}
			hw_buf_free(&pkt);
			if (n_others > 0 && build_peer_arms_pose(st, owner_slot, &rest_arms, &pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi].sess, &pkt);
			}
		} else if (evts[i].action == 4u) {
			// Expire ForceField locally (0x4f000002) and on all peers (peer_base_id(slot) + 16).
			rcc_session *owner = NULL;
			rcc_peer_snap others[RCC_PEER_MAX_BCAST];
			size_t n_others = 0;
			pthread_mutex_lock(&st->mu);
			for (uint32_t si = 0; si < evts[i].room->max_players; si++) {
				rcc_session *ss = slab_at(&evts[i].room->slab, si);
				if (ss && ss->id == evts[i].owner_id) {
					owner = ss;
					break;
				}
			}
			if (owner) n_others = room_collect_other_peers_locked(st, evts[i].room, owner, others, RCC_PEER_MAX_BCAST);
			pthread_mutex_unlock(&st->mu);
			if (owner && build_dyn_part_destroy(0x4f000002u, &pkt) > 0) {
				session_send_bulk(owner, &pkt);
			}
			hw_buf_free(&pkt);
			if (n_others > 0 && build_dyn_part_destroy(peer_base_id(evts[i].kind) + 16u, &pkt) > 0) {
				for (size_t oi = 0; oi < n_others; oi++) session_send_bulk(others[oi].sess, &pkt);
			}
		} else if (evts[i].action == 6u) {
			// Flash Timebomb Color3uint8 between bright red and dark charcoal.
			int part_cid = hw_rcc_schema_class_id(&st->schema, "Part");
			if (part_cid >= 0) {
				const hw_rcc_schema_class *psc = &st->schema.classes[part_cid];
				for (size_t pi = 0; pi < psc->prop_count; pi++) {
					if (strcmp(psc->props[pi].name, "Color3uint8") == 0 && psc->props[pi].type == 20) {
						uint8_t pid_le[2] = {(uint8_t)psc->props[pi].id, (uint8_t)(psc->props[pi].id >> 8)};
						uint8_t rgb[3] = {evts[i].kind ? 255u : 27u, evts[i].kind ? 0u : 42u, evts[i].kind ? 0u : 53u};
						if ((put_u8(&pkt, 0xba) | put_u8(&pkt, 0xdd) | put_ref(&pkt, evts[i].id) |
						     put_bytes(&pkt, pid_le, 2) | put_u8(&pkt, 1) | put_bytes(&pkt, rgb, 3) |
						     put_u8(&pkt, 0x00)) == 0) {
							room_bcast_bulk(st, evts[i].room, &pkt);
						}
						break;
					}
				}
			}
		} else {
			if (build_dyn_part_destroy(evts[i].id, &pkt) > 0) room_bcast_bulk(st, evts[i].room, &pkt);
		}
		hw_buf_free(&pkt);
	}
	return total_pkts;
}

static int build_tag_ctrl_json(hw_buf *out, const char *kind, uint32_t oid, const char *tag) {
	char head[96];
	int n = snprintf(head, sizeof(head), "{\"t\":\"%s\",\"oid\":%u,\"tag\":", kind, oid);
	if (n <= 0 || (size_t)n >= sizeof(head)) return -1;
	if (hw_buf_append(out, head, (size_t)n) != 0) return -1;
	if (json_append_escaped(out, tag) != 0) return -1;
	if (hw_buf_append(out, "}", 2u) != 0) return -1; // includes trailing NUL
	return 0;
}

static int build_attr_ctrl_json(hw_buf *out, const char *kind, uint32_t oid, const char *key, const char *val) {
	char head[96];
	int n = snprintf(head, sizeof(head), "{\"t\":\"%s\",\"oid\":%u,\"key\":", kind, oid);
	if (n <= 0 || (size_t)n >= sizeof(head)) return -1;
	if (hw_buf_append(out, head, (size_t)n) != 0) return -1;
	if (json_append_escaped(out, key) != 0) return -1;
	if (val) {
		if (json_append(out, ",\"val\":") != 0 || json_append_escaped(out, val) != 0) return -1;
	}
	if (hw_buf_append(out, "}", 2u) != 0) return -1; // includes trailing NUL
	return 0;
}

static void session_handle_text(rcc_session *s, const uint8_t *data, size_t len) {
	if (!s->ready) {
		char url[256] = "(none)";
		if (data && len > 0 && len <= HW_RCC_MAX_HTTP_BODY) {
			(void)j_object_get_str((const char *)data, len, "url", url, sizeof(url));
		}
		HW_INFO("rcc", "#%u room=%s hello url=%s", s->id, s->room ? s->room->id : "-", url);
		session_send_control(s, "{\"t\":\"ready\",\"maxDatagramSize\":1200}");
		uint64_t now_m = now_us(CLOCK_MONOTONIC);
		uint32_t marker_id = 0;
		uint64_t srv_time_us = now_m;
		int is_paused = 0;
		rcc_tag_entry *replay_tags = NULL;
		size_t n_replay_tags = 0;
		rcc_attr_entry *replay_attrs = NULL;
		size_t n_replay_attrs = 0;
		pthread_mutex_lock(&s->st->mu);
		if (!s->ready) {
			s->ready = 1;
			if (s->room) {
				s->room->ready_players++;
				if (s->room->initial_server_time_us == 0) s->room->initial_server_time_us = now_m;
				srv_time_us = s->room->initial_server_time_us;
				marker_id = ++s->room->markers_sent;
				is_paused = s->room->paused ? 1 : 0;
				if (s->room->tags) {
					size_t cnt = 0;
					for (size_t ti = 0; ti < RCC_MAX_TAGS; ti++) {
						if (s->room->tags[ti].used) cnt++;
					}
					if (cnt > 0) {
						replay_tags = malloc(cnt * sizeof(*replay_tags));
						if (replay_tags) {
							for (size_t ti = 0; ti < RCC_MAX_TAGS && n_replay_tags < cnt; ti++) {
								if (s->room->tags[ti].used) replay_tags[n_replay_tags++] = s->room->tags[ti];
							}
						}
					}
				}
				if (s->room->attrs) {
					size_t cnt = 0;
					for (size_t ai = 0; ai < RCC_MAX_ATTRS; ai++) {
						if (s->room->attrs[ai].used) cnt++;
					}
					if (cnt > 0) {
						replay_attrs = malloc(cnt * sizeof(*replay_attrs));
						if (replay_attrs) {
							for (size_t ai = 0; ai < RCC_MAX_ATTRS && n_replay_attrs < cnt; ai++) {
								if (s->room->attrs[ai].used) replay_attrs[n_replay_attrs++] = s->room->attrs[ai];
							}
						}
					}
				}
			}
		}
		pthread_mutex_unlock(&s->st->mu);
		if (marker_id > 0) {
			char st_msg[128], mk_msg[96];
			snprintf(st_msg, sizeof(st_msg), "{\"t\":\"server_time\",\"serverTimeSec\":%.3f}",
			         (double)(now_m - srv_time_us) / 1000000.0);
			snprintf(mk_msg, sizeof(mk_msg), "{\"t\":\"marker\",\"id\":%u}", marker_id);
			session_send_control(s, st_msg);
			session_send_control(s, mk_msg);
			if (is_paused) session_send_control(s, "{\"t\":\"paused\",\"paused\":true}");
			for (size_t ti = 0; ti < n_replay_tags; ti++) {
				hw_buf tb = {0};
				if (build_tag_ctrl_json(&tb, "tag_add", replay_tags[ti].net_id, replay_tags[ti].tag) == 0) {
					session_send_control(s, (const char *)hw_buf_head(&tb));
				}
				hw_buf_free(&tb);
			}
			for (size_t ai = 0; ai < n_replay_attrs; ai++) {
				hw_buf ab = {0};
				if (build_attr_ctrl_json(&ab, "attr_set", replay_attrs[ai].net_id, replay_attrs[ai].key,
				                         replay_attrs[ai].val) == 0) {
					session_send_control(s, (const char *)hw_buf_head(&ab));
				}
				hw_buf_free(&ab);
			}
		}
		free(replay_tags);
		free(replay_attrs);
		return;
	}
	char kind[32] = "";
	if (data && len > 0 && len <= HW_RCC_MAX_HTTP_BODY &&
	    j_object_get_str((const char *)data, len, "t", kind, sizeof(kind)) == 0) {
		if (strcmp(kind, "close") == 0) {
			(s->ws->close)(s->ws, 1000, "client close");
		} else if (strcmp(kind, "ping") == 0) {
			s->last_keepalive_us = now_us(CLOCK_MONOTONIC);
			session_send_control(s, "{\"t\":\"pong\"}");
		} else if (strcmp(kind, "request_character") == 0) {
			int allow = 0;
			uint64_t now_m = now_us(CLOCK_MONOTONIC);
			pthread_mutex_lock(&s->st->mu);
			if (s->room && !s->room->paused) {
				if (!s->room->phys_state) {
					s->room->phys_state = calloc(s->room->max_players ? s->room->max_players : 1u,
					                             sizeof(*s->room->phys_state));
				}
				if (s->player_slot < s->room->max_players && s->room->phys_state) {
					uint64_t prev = s->room->phys_state[s->player_slot].last_char_req_us;
					if (prev == 0 || (now_m >= prev && now_m - prev >= 1000000ULL)) {
						s->room->phys_state[s->player_slot].last_char_req_us = now_m;
						s->room->request_char_count++;
						allow = 1;
					}
				}
			}
			pthread_mutex_unlock(&s->st->mu);
			if (allow) {
				session_send_respawn(s);
				session_send_control(s, "{\"t\":\"character_respawned\"}");
			}
		} else if (strcmp(kind, "tag_add") == 0 || strcmp(kind, "tag_remove") == 0) {
			int is_add = (strcmp(kind, "tag_add") == 0);
			int64_t oid = 0;
			char tag[48] = "";
			if (j_object_get_i64((const char *)data, len, "oid", &oid) == 0 && oid > 0 && oid <= 0xffffffffLL &&
			    j_object_get_str((const char *)data, len, "tag", tag, sizeof(tag)) == 0 && tag[0]) {
				uint32_t oid_u32 = (uint32_t)oid;
				rcc_session *peers[RCC_PEER_MAX_BCAST];
				size_t n_peers = 0;
				pthread_mutex_lock(&s->st->mu);
				if (s->room) {
					if (!s->room->tags) s->room->tags = calloc(RCC_MAX_TAGS, sizeof(*s->room->tags));
					if (s->room->tags) {
						if (is_add) {
							size_t free_idx = RCC_MAX_TAGS;
							int exists = 0;
							for (size_t ti = 0; ti < RCC_MAX_TAGS; ti++) {
								if (s->room->tags[ti].used && s->room->tags[ti].net_id == oid_u32 &&
								    strcmp(s->room->tags[ti].tag, tag) == 0) {
									exists = 1;
									break;
								}
								if (!s->room->tags[ti].used && free_idx == RCC_MAX_TAGS) free_idx = ti;
							}
							if (!exists && free_idx < RCC_MAX_TAGS) {
								s->room->tags[free_idx].used = 1u;
								s->room->tags[free_idx].net_id = oid_u32;
								snprintf(s->room->tags[free_idx].tag, sizeof(s->room->tags[free_idx].tag), "%s", tag);
							}
						} else {
							for (size_t ti = 0; ti < RCC_MAX_TAGS; ti++) {
								if (s->room->tags[ti].used && s->room->tags[ti].net_id == oid_u32 &&
								    strcmp(s->room->tags[ti].tag, tag) == 0) {
									s->room->tags[ti].used = 0u;
								}
							}
						}
					}
					s->room->tags_routed++;
					n_peers = room_collect_ready_sessions_locked(s->room, s, peers, RCC_PEER_MAX_BCAST);
				}
				pthread_mutex_unlock(&s->st->mu);
				if (n_peers > 0) {
					hw_buf tb = {0};
					if (build_tag_ctrl_json(&tb, kind, oid_u32, tag) == 0) {
						for (size_t pi = 0; pi < n_peers; pi++) {
							session_send_control(peers[pi], (const char *)hw_buf_head(&tb));
						}
					}
					hw_buf_free(&tb);
				}
			}
		} else if (strcmp(kind, "attr_set") == 0) {
			int64_t oid = 0;
			char key[32] = "", val[64] = "";
			if (j_object_get_i64((const char *)data, len, "oid", &oid) == 0 && oid > 0 && oid <= 0xffffffffLL &&
			    j_object_get_str((const char *)data, len, "key", key, sizeof(key)) == 0 && key[0] &&
			    j_object_get_str((const char *)data, len, "val", val, sizeof(val)) == 0) {
				uint32_t oid_u32 = (uint32_t)oid;
				rcc_session *peers[RCC_PEER_MAX_BCAST];
				size_t n_peers = 0;
				pthread_mutex_lock(&s->st->mu);
				if (s->room) {
					if (!s->room->attrs) s->room->attrs = calloc(RCC_MAX_ATTRS, sizeof(*s->room->attrs));
					if (s->room->attrs) {
						size_t free_idx = RCC_MAX_ATTRS;
						int updated = 0;
						for (size_t ai = 0; ai < RCC_MAX_ATTRS; ai++) {
							if (s->room->attrs[ai].used && s->room->attrs[ai].net_id == oid_u32 &&
							    strcmp(s->room->attrs[ai].key, key) == 0) {
								snprintf(s->room->attrs[ai].val, sizeof(s->room->attrs[ai].val), "%s", val);
								updated = 1;
								break;
							}
							if (!s->room->attrs[ai].used && free_idx == RCC_MAX_ATTRS) free_idx = ai;
						}
						if (!updated && free_idx < RCC_MAX_ATTRS) {
							s->room->attrs[free_idx].used = 1u;
							s->room->attrs[free_idx].net_id = oid_u32;
							snprintf(s->room->attrs[free_idx].key, sizeof(s->room->attrs[free_idx].key), "%s", key);
							snprintf(s->room->attrs[free_idx].val, sizeof(s->room->attrs[free_idx].val), "%s", val);
						}
					}
					s->room->attrs_routed++;
					n_peers = room_collect_ready_sessions_locked(s->room, s, peers, RCC_PEER_MAX_BCAST);
				}
				pthread_mutex_unlock(&s->st->mu);
				if (n_peers > 0) {
					hw_buf ab = {0};
					if (build_attr_ctrl_json(&ab, "attr_set", oid_u32, key, val) == 0) {
						for (size_t pi = 0; pi < n_peers; pi++) {
							session_send_control(peers[pi], (const char *)hw_buf_head(&ab));
						}
					}
					hw_buf_free(&ab);
				}
			}
		} else if (strcmp(kind, "attr_remove") == 0) {
			int64_t oid = 0;
			char key[32] = "";
			if (j_object_get_i64((const char *)data, len, "oid", &oid) == 0 && oid > 0 && oid <= 0xffffffffLL &&
			    j_object_get_str((const char *)data, len, "key", key, sizeof(key)) == 0 && key[0]) {
				uint32_t oid_u32 = (uint32_t)oid;
				rcc_session *peers[RCC_PEER_MAX_BCAST];
				size_t n_peers = 0;
				pthread_mutex_lock(&s->st->mu);
				if (s->room) {
					if (s->room->attrs) {
						for (size_t ai = 0; ai < RCC_MAX_ATTRS; ai++) {
							if (s->room->attrs[ai].used && s->room->attrs[ai].net_id == oid_u32 &&
							    strcmp(s->room->attrs[ai].key, key) == 0) {
								s->room->attrs[ai].used = 0u;
							}
						}
					}
					s->room->attrs_routed++;
					n_peers = room_collect_ready_sessions_locked(s->room, s, peers, RCC_PEER_MAX_BCAST);
				}
				pthread_mutex_unlock(&s->st->mu);
				if (n_peers > 0) {
					hw_buf ab = {0};
					if (build_attr_ctrl_json(&ab, "attr_remove", oid_u32, key, NULL) == 0) {
						for (size_t pi = 0; pi < n_peers; pi++) {
							session_send_control(peers[pi], (const char *)hw_buf_head(&ab));
						}
					}
					hw_buf_free(&ab);
				}
			}
		} else if (strcmp(kind, "tool_equip") == 0) {
			int64_t slot = 0;
			char hand_s[16] = "";
			(void)j_object_get_i64((const char *)data, len, "slot", &slot);
			// Optional "hand":"left"|"right": the hand that holds the tool. Setting it before the equip
			// makes a re-equip of the held tool move the weld to the other hand on every peer's wire.
			if (j_object_get_str((const char *)data, len, "hand", hand_s, sizeof(hand_s)) == 0) {
				int hv = strcasecmp(hand_s, "left") == 0
				             ? (int)HW_RCC_HAND_LEFT
				             : (strcasecmp(hand_s, "right") == 0 ? (int)HW_RCC_HAND_RIGHT : -1);
				if (hv >= 0) {
					pthread_mutex_lock(&s->st->mu);
					s->arms.hand = (uint8_t)hv;
					pthread_mutex_unlock(&s->st->mu);
				}
			}
			if (slot <= 0) {
				session_set_equipped_tool(s, 0u, RCC_TOOL_NONE, 0);
			} else if ((uint64_t)slot <= s->tool_count) {
				session_set_equipped_tool(s, s->tool_ids[slot - 1], s->tool_kinds[slot - 1], 1);
			}
		} else if (strcmp(kind, "tool_activate") == 0 && s->room) {
			int64_t slot = 0;
			int64_t aim_x = 0;
			int64_t aim_y = 0;
			(void)j_object_get_i64((const char *)data, len, "slot", &slot);
			(void)j_object_get_i64((const char *)data, len, "aimX", &aim_x);
			(void)j_object_get_i64((const char *)data, len, "aimY", &aim_y);
			if (aim_x < -127) aim_x = -127;
			if (aim_x > 127) aim_x = 127;
			if (aim_y < -127) aim_y = -127;
			if (aim_y > 127) aim_y = 127;
			float aim_yaw_off = 0.0f;
			float aim_pitch = 0.0f;
			rcc_aim_to_angles((float)aim_x, (float)aim_y, &aim_yaw_off, &aim_pitch);
			uint8_t tool_kind = s->equipped_tool_kind;
			if (tool_kind == RCC_TOOL_NONE && slot >= 1 && (uint64_t)slot <= s->tool_count) {
				tool_kind = s->tool_kinds[slot - 1];
			}
			uint64_t now_m = now_us(CLOCK_MONOTONIC);
			if (tool_kind == RCC_TOOL_NONE) {
				HW_INFO("rcc",
				        "#%u tool activate (ctrl) slot=%lld ignored (no server-side handler; may rely on client Lua)",
				        s->id, (long long)slot);
			} else if ((now_m - s->last_tool_switch_us) >= 120000ULL) {
				HW_INFO("rcc",
				        "#%u tool activate (ctrl) slot=%lld kind=%u aim=(%lld,%lld) pos=(%.1f,%.1f,%.1f) yaw=%.2f",
				        s->id, (long long)slot, (unsigned)tool_kind, (long long)aim_x, (long long)aim_y, s->last_pos[0],
				        s->last_pos[1], s->last_pos[2], s->last_yaw);
				session_activate_tool(s, tool_kind, aim_yaw_off, aim_pitch);
			}
		} else if ((strcmp(kind, "click_detector") == 0 || strcmp(kind, "proximity_prompt") == 0 ||
		            strcmp(kind, "prompt_trigger") == 0 || strcmp(kind, "prompt_hold_begin") == 0 ||
		            strcmp(kind, "prompt_hold_end") == 0) &&
		           s->room) {
			int64_t oid = 0;
			char tname[64] = "";
			if (j_object_get_i64((const char *)data, len, "oid", &oid) != 0 || oid <= 0) {
				(void)j_object_get_i64((const char *)data, len, "ref", &oid);
			}
			(void)j_object_get_str((const char *)data, len, "name", tname, sizeof(tname));
			if ((oid > 0 && oid <= 0x7fffffffLL) || tname[0]) {
				uint8_t ekind = 8u;
				if (strcmp(kind, "click_detector") == 0) {
					ekind = 7u;
				} else if (strcmp(kind, "prompt_hold_begin") == 0) {
					ekind = 12u;
				} else if (strcmp(kind, "prompt_hold_end") == 0) {
					ekind = 13u;
				}
				int32_t iref = (oid > 0 && oid <= 0x7fffffffLL) ? (int32_t)oid : -1;
				pthread_mutex_lock(&s->st->mu);
				uint64_t lid = s->room ? s->room->lobby_id : 0;
				uint64_t uid = (uint64_t)s->account_id;
				pthread_mutex_unlock(&s->st->mu);
				if (s->st->engine_ready && lid && uid != 0) {
					engine_enqueue_evt(s->st, ekind, lid, uid, iref, 0.0f, 0.0f, 0.0f, 0.0f,
					                   tname[0] ? tname : NULL);
				}
			}
		} else if (strcmp(kind, "chat") == 0 && s->room) {
			char msg[256] = "";
			(void)j_object_get_str((const char *)data, len, "msg", msg, sizeof(msg));
			if (!msg[0]) (void)j_object_get_str((const char *)data, len, "message", msg, sizeof(msg));
			if (!msg[0]) (void)j_object_get_str((const char *)data, len, "text", msg, sizeof(msg));
			if (msg[0]) {
				pthread_mutex_lock(&s->st->mu);
				uint64_t lid = s->room ? s->room->lobby_id : 0;
				uint64_t uid = (uint64_t)s->account_id;
				pthread_mutex_unlock(&s->st->mu);
				if (s->st->engine_ready && lid && uid != 0) {
					engine_enqueue_evt(s->st, 9u, lid, uid, -1, 0.0f, 0.0f, 0.0f, 0.0f, msg);
				}
			}
		} else if (strcmp(kind, "remote") == 0 && s->room) {
			char rname[128] = "";
			char args_raw[512];
			(void)j_object_get_str((const char *)data, len, "name", rname, sizeof(rname));
			json_extract_args_array((const char *)data, len, args_raw, sizeof(args_raw));
			if (rname[0]) {
				pthread_mutex_lock(&s->st->mu);
				uint64_t lid = s->room ? s->room->lobby_id : 0;
				uint64_t uid = (uint64_t)s->account_id;
				pthread_mutex_unlock(&s->st->mu);
				if (s->st->engine_ready && lid && uid != 0) {
					engine_enqueue_remote_evt(s->st, lid, uid, rname, args_raw);
				}
			}
		} else if (strcmp(kind, "remote_invoke") == 0 && s->room) {
			char req_key[64] = "";
			char rname[128] = "";
			char args_raw[512];
			if (j_object_get_str((const char *)data, len, "id", req_key, sizeof(req_key)) != 0 || !req_key[0]) {
				int64_t id_num = 0;
				if (j_object_get_i64((const char *)data, len, "id", &id_num) == 0) {
					snprintf(req_key, sizeof(req_key), "%lld", (long long)id_num);
				}
			}
			(void)j_object_get_str((const char *)data, len, "name", rname, sizeof(rname));
			json_extract_args_array((const char *)data, len, args_raw, sizeof(args_raw));
			if (rname[0] && req_key[0]) {
				pthread_mutex_lock(&s->st->mu);
				uint64_t lid = s->room ? s->room->lobby_id : 0;
				uint64_t uid = (uint64_t)s->account_id;
				uint32_t cslot = s->player_slot;
				pthread_mutex_unlock(&s->st->mu);
				if (s->st->engine_ready && lid && uid != 0) {
					engine_enqueue_remote_invoke_evt(s->st, lid, uid, cslot, req_key, rname, args_raw);
				}
			}
		}
	}
}

static void session_handle_binary(rcc_session *s, const uint8_t *data, size_t len) {
	hw_rcc_frame f;
	if (hw_rcc_frame_parse(data, len, &f) != 0) return;

	switch (f.type) {
	case HW_RCC_T_DGRAM:
		s->dgrams_in++;
		session_on_dgram(s, f.payload, f.len);
		break;
	case HW_RCC_T_OPEN:
		if (f.id >= HW_RCC_MAX_STREAMS) {
			static const uint8_t zero[4] = {0, 0, 0, 0};
			(void)session_send_frame(s, HW_RCC_T_RESET, f.id, zero, 4);
			break;
		}
		HW_DEBUG("rcc", "#%u client opened stream %u", s->id, f.id);
		break;
	case HW_RCC_T_DATA: {
		hw_rcc_stream_rx *rx = session_rx_get(s, f.id, 1);
		if (!rx) break;
		int had_hdr = rx->have_hdr;
		if (hw_rcc_stream_feed(rx, f.id, f.payload, f.len, session_on_client_msg, s) < 0) {
			HW_WARN("rcc", "#%u stream %u framing error", s->id, f.id);
			break;
		}
		if (!had_hdr && rx->have_hdr) {
			(void)session_channel_stream(s, rx->hdr);
			if (rx->hdr[2] == 0x04 && rx->hdr[6] == 0x01) {
				session_send_replay(s);
			}
		}
		break;
	}
	case HW_RCC_T_FIN:
	case HW_RCC_T_RESET:
	case HW_RCC_T_CANCEL:
		HW_DEBUG("rcc", "#%u stream %u type=%u", s->id, f.id, (unsigned)f.type);
		session_rx_release(s, f.id);
		break;
	default:
		break;
	}
}

// ---- HTTP helpers & room management -----------------------------------------------------------

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static int json_append(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int json_append_escaped(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == 0x7fu || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			uint8_t esc[2] = {'\\', c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, esc, 6) != 0) return -1;
		}
	}
	return hw_buf_append_u8(b, '"');
}

static int64_t state_now_sec(const rcc_rooms_state *st) {
	return (st && st->wall_sec) ? st->wall_sec(st->clock_ud) : (int64_t)time(NULL);
}

static const char *room_state_str(const rcc_room *r) {
	if (r->active_players == 0) return "empty";
	return r->ready_players > 0 ? "live" : "starting";
}

static int room_append_json(hw_buf *b, const rcc_room *r, int include_secret) {
	char tmp[256];
	if (json_append(b, "{\"id\":") != 0 || json_append_escaped(b, r->id) != 0) return -1;
	if (json_append(b, ",\"place\":") != 0 || json_append_escaped(b, r->place_name) != 0) return -1;
	if (json_append(b, ",\"title\":") != 0 || json_append_escaped(b, r->title) != 0) return -1;
	snprintf(tmp, sizeof(tmp), ",\"state\":\"%s\",\"players\":%zu,\"maxPlayers\":%zu,\"isPrivate\":%s",
	         room_state_str(r), r->active_players, r->max_players, r->is_private ? "true" : "false");
	if (json_append(b, tmp) != 0) return -1;
	if (r->owner_account_id != 0) {
		snprintf(tmp, sizeof(tmp), ",\"ownerAccountId\":%lld", (long long)r->owner_account_id);
		if (json_append(b, tmp) != 0) return -1;
	}
	if (r->is_private && include_secret && r->access_code[0]) {
		if (json_append(b, ",\"accessCode\":") != 0 || json_append_escaped(b, r->access_code) != 0) return -1;
		snprintf(tmp, sizeof(tmp), ",\"inviteUrl\":\"/rcc/rooms/%s/join?accessCode=%s\"", r->id, r->access_code);
		if (json_append(b, tmp) != 0) return -1;
	}
	snprintf(tmp, sizeof(tmp), ",\"join\":\"/rcc/rooms/%s/join\",\"ws\":\"/rcc/rooms/%s/ws\"}", r->id, r->id);
	return json_append(b, tmp);
}

static int query_get_param(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !key || !out || cap < 2) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			size_t vlen = seg_len - klen - 1;
			if (vlen + 1 > cap) return -1;
			memcpy(out, p + klen + 1, vlen);
			out[vlen] = '\0';
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

static int valid_room_id(const char *id) {
	if (!id || !*id) return 0;
	size_t n = strlen(id);
	if (n < 4 || n > 32) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)id[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
	}
	return 1;
}

static rcc_room *find_room_locked(rcc_rooms_state *st, const char *id) {
	if (!valid_room_id(id)) return NULL;
	for (size_t i = 0; i < st->max_rooms; i++) {
		if (st->rooms[i].used && strcmp(st->rooms[i].id, id) == 0) return &st->rooms[i];
	}
	return NULL;
}

static int skip_net_value(const uint8_t *p, size_t len, size_t *pos, uint8_t net, const uint8_t **str_out,
                          size_t *str_len_out) {
	if (str_out) *str_out = NULL;
	if (str_len_out) *str_len_out = 0;
	switch (net) {
	case 2:
	case 8: {
		uint64_t n = 0;
		if (rd_varint(p, len, pos, &n) != 0 || n > len - *pos) return -1;
		if (str_out) *str_out = p + *pos;
		if (str_len_out) *str_len_out = (size_t)n;
		*pos += (size_t)n;
		return 0;
	}
	case 49: {
		if (*pos >= len) return -1;
		size_t n = p[(*pos)++];
		if (n > len - *pos) return -1;
		if (str_out) *str_out = p + *pos;
		if (str_len_out) *str_len_out = n;
		*pos += n;
		return 0;
	}
	case 47: {
		// ProtectedString in join/replication prop stream is a 16-byte hash (joindata_decode.js:55).
		if (*pos + 16 > len) return -1;
		if (str_out) *str_out = p + *pos;
		if (str_len_out) *str_len_out = 16;
		*pos += 16;
		return 0;
	}
	case 7:
	case 10: {
		uint64_t dummy = 0;
		return rd_varint(p, len, pos, &dummy);
	}
	case 9:
	case 34:
		if (*pos + 1 > len) return -1;
		*pos += 1;
		return 0;
	case 11:
		if (*pos + 4 > len) return -1;
		*pos += 4;
		return 0;
	case 19:
	case 22:
		if (*pos + 12 > len) return -1;
		*pos += 12;
		return 0;
	case 20:
		if (*pos + 3 > len) return -1;
		*pos += 3;
		return 0;
	case 21:
		if (*pos + 8 > len) return -1;
		*pos += 8;
		return 0;
	case 27: {
		if (*pos + 13 > len) return -1;
		uint8_t rot_id = p[*pos + 12];
		*pos += 13;
		if (rot_id == 0) {
			if (*pos + 6 > len) return -1;
			*pos += 6;
		}
		return 0;
	}
	case 28: {
		if (*pos + 1 > len) return -1;
		uint8_t tag = p[(*pos)++];
		if (tag != 0) {
			if (*pos + 4 > len) return -1;
			*pos += 4;
		}
		return 0;
	}
	default:
		return -1;
	}
}

static int rd_u32le_at(const uint8_t *p, size_t len, size_t pos, uint32_t *out) {
	if (pos + 4 > len) return -1;
	*out = (uint32_t)p[pos] | ((uint32_t)p[pos + 1] << 8) | ((uint32_t)p[pos + 2] << 16) | ((uint32_t)p[pos + 3] << 24);
	return 0;
}

// Best-effort scan of a 0xba 0x16 0x04 compressed join batch for a Part named "HumanoidRootPart".
// Returns 1 when found, 0 when absent or skipped due to an unknown schema wire type.
static int scan_batch_for_named_class(const hw_rcc_schema *s, const uint8_t *b, size_t len, const char *cls_name,
                                      const char *inst_name, uint32_t *id_out) {
	if (!s || len < 17 || b[0] != 0xba || b[1] != 0x16 || b[2] != 0x04) return 0;
	uint32_t zlen = 0;
	uint32_t raw_len = 0;
	if (rd_u32le_at(b, len, 3, &zlen) != 0 || rd_u32le_at(b, len, 7, &raw_len) != 0) return 0;
	if (raw_len == 0 || raw_len > RCC_MAX_FILE_BYTES || 11u + (size_t)zlen > len) return 0;
	const rcc_zstd_api *zs = rcc_zstd();
	if (!zs) return 0;
	uint8_t *raw = malloc(raw_len);
	if (!raw) return 0;
	size_t got = zs->decompress(raw, raw_len, b + 11, zlen);
	if (zs->is_error(got) || got == 0) {
		free(raw);
		return 0;
	}
	int found = 0;
	size_t want_len = strlen(inst_name);
	size_t pos = 0;
	while (pos < got) {
		if (pos + 1 > got) break;
		uint8_t ref_tag = raw[pos++];
		uint32_t inst_id = 0;
		if (ref_tag != 0) {
			if (rd_u32le_at(raw, got, pos, &inst_id) != 0) break;
			pos += 4;
		}
		if (pos + 2 > got) break;
		uint16_t cid = (uint16_t)((uint16_t)raw[pos] | ((uint16_t)raw[pos + 1] << 8));
		pos += 2;
		if (cid >= s->class_count) break;
		const hw_rcc_schema_class *sc = &s->classes[cid];
		int is_cls = (strcmp(sc->name, cls_name) == 0);
		int is_match = 0;
		int parse_ok = 1;
		while (pos < got) {
			uint8_t pidx = raw[pos++];
			if (pidx == 0xff) break;
			if (pidx >= sc->prop_count) {
				parse_ok = 0;
				break;
			}
			const hw_rcc_schema_prop *sp = &sc->props[pidx];
			const uint8_t *sval = NULL;
			size_t slen = 0;
			if (skip_net_value(raw, got, &pos, sp->type, &sval, &slen) != 0) {
				parse_ok = 0;
				break;
			}
			if (is_cls && sval && strcmp(sp->name, "Name") == 0 && slen == want_len &&
			    memcmp(sval, inst_name, want_len) == 0) {
				is_match = 1;
			}
		}
		if (!parse_ok) break;
		if (pos + 1 > got) break;
		uint8_t ptag = raw[pos++];
		if (ptag != 0) {
			if (pos + 4 > got) break;
			pos += 4;
		}
		if (is_match && inst_id != 0) {
			*id_out = inst_id;
			found = 1;
			break;
		}
	}
	free(raw);
	return found;
}

static int scan_batch_for_hrp(const hw_rcc_schema *s, const uint8_t *b, size_t len, uint32_t *id_out) {
	return scan_batch_for_named_class(s, b, len, "Part", "HumanoidRootPart", id_out);
}

static void template_index_services(rcc_rooms_state *st) {
	memset(&st->template_svc, 0, sizeof(st->template_svc));
	st->template_last_batch = (size_t)-1;
	st->template_has_inject = 0;
	st->template_hrp_id = 0;
	st->template_cframe_prop_id = 0;
	st->template_vel_prop_id = 0;
	st->template_has_hrp = 0;
	st->template_has_cframe_prop = 0;
	st->template_has_vel_prop = 0;
	st->template_right_shoulder_id = 0;
	st->template_motor_c0_prop_id = 0;
	st->template_has_right_shoulder = 0;
	st->template_parent_prop_id = 0;
	st->template_has_parent_prop = 0;
	st->template_humanoid_id = 0;
	st->template_health_prop_id = 0;
	st->template_has_humanoid = 0;
	st->template_has_health_prop = 0;
	st->template_backpack_id = 0;
	st->template_has_backpack = 0;
	st->template_shirt_id = 0;
	st->template_pants_id = 0;
	st->template_bodycolors_id = 0;
	st->template_has_player = 0;
	st->template_player_uid = 0;
	st->template_player_uid_varint_len = 0;
	st->template_player_uid_str[0] = '\0';
	st->template_player_uid_str_len = 0;
	st->template_player_name[0] = '\0';
	st->template_player_name_len = 0;
	st->template_player_charapp[0] = '\0';
	st->template_player_charapp_len = 0;
	if (!st->replay_loaded) return;

	int player_cid = -1;
	int player_uid_prop = -1;
	int player_name_prop = -1;
	int player_charapp_prop = -1;
	uint16_t player_char_prop_id = 0;
	int have_player_char_prop_id = 0;
	int model_cid = -1;
	int model_primary_part_prop = -1;
	if (st->schema_loaded) {
		player_cid = hw_rcc_schema_class_id(&st->schema, "Player");
		if (player_cid >= 0) {
			player_uid_prop = hw_rcc_schema_prop_index(&st->schema, player_cid, "UserId");
			player_name_prop = hw_rcc_schema_prop_index(&st->schema, player_cid, "Name");
			player_charapp_prop = hw_rcc_schema_prop_index(&st->schema, player_cid, "CharacterAppearance");
			int char_pi = hw_rcc_schema_prop_index(&st->schema, player_cid, "Character");
			if (char_pi >= 0) {
				player_char_prop_id = st->schema.classes[player_cid].props[char_pi].id;
				have_player_char_prop_id = 1;
			}
		}
		model_cid = hw_rcc_schema_class_id(&st->schema, "Model");
		if (model_cid >= 0) {
			model_primary_part_prop = hw_rcc_schema_prop_index(&st->schema, model_cid, "PrimaryPart");
		}
		int hum_cid = hw_rcc_schema_class_id(&st->schema, "Humanoid");
		if (hum_cid >= 0) {
			const hw_rcc_schema_class *hc = &st->schema.classes[hum_cid];
			int hp_pi = hw_rcc_schema_prop_index(&st->schema, hum_cid, "Health_XML");
			if (hp_pi < 0) hp_pi = hw_rcc_schema_prop_index(&st->schema, hum_cid, "Health");
			if (hp_pi >= 0 && hc->props[hp_pi].type == 11) {
				st->template_health_prop_id = hc->props[hp_pi].id;
				st->template_has_health_prop = 1;
			}
		}
		int m6d_cid = hw_rcc_schema_class_id(&st->schema, "Motor6D");
		if (m6d_cid >= 0) {
			const hw_rcc_schema_class *mc = &st->schema.classes[m6d_cid];
			int c0_pi = hw_rcc_schema_prop_index(&st->schema, m6d_cid, "C0");
			if (c0_pi >= 0 && mc->props[c0_pi].type == 27) {
				st->template_motor_c0_prop_id = mc->props[c0_pi].id;
			}
		}
		int tool_cid = hw_rcc_schema_class_id(&st->schema, "Tool");
		if (tool_cid >= 0) {
			int par_pi = hw_rcc_schema_prop_index(&st->schema, tool_cid, "Parent");
			if (par_pi >= 0) {
				st->template_parent_prop_id = st->schema.classes[tool_cid].props[par_pi].id;
				st->template_has_parent_prop = 1;
			}
		}
		int part_cid = hw_rcc_schema_class_id(&st->schema, "Part");
		if (part_cid >= 0) {
			const hw_rcc_schema_class *sc = &st->schema.classes[part_cid];
			int cf_pi = hw_rcc_schema_prop_index(&st->schema, part_cid, "CFrame");
			if (cf_pi >= 0 && sc->props[cf_pi].type == 27) {
				st->template_cframe_prop_id = sc->props[cf_pi].id;
				st->template_has_cframe_prop = 1;
			}
			int vel_pi = hw_rcc_schema_prop_index(&st->schema, part_cid, "AssemblyLinearVelocity");
			if (vel_pi < 0) vel_pi = hw_rcc_schema_prop_index(&st->schema, part_cid, "Velocity");
			if (vel_pi >= 0 && sc->props[vel_pi].type == 22) {
				st->template_vel_prop_id = sc->props[vel_pi].id;
				st->template_has_vel_prop = 1;
			}
		}
	}

	int saw_batch = 0;
	for (size_t i = 0; i < st->replay.count; i++) {
		size_t len = 0;
		const uint8_t *b = ev_body(&st->replay.events[i], &len);
		if (!b || !is_bulk_event(&st->replay.events[i])) continue;
		if (len >= 3 && b[0] == 0xba && b[1] == 0x16) {
			saw_batch = 1;
			st->template_last_batch = i;
			if (!st->template_has_hrp && st->schema_loaded && st->template_has_cframe_prop) {
				uint32_t hrp_id = 0;
				if (scan_batch_for_hrp(&st->schema, b, len, &hrp_id)) {
					st->template_hrp_id = hrp_id;
					st->template_has_hrp = 1;
				}
			}
			if (!st->template_has_right_shoulder && st->schema_loaded && st->template_motor_c0_prop_id != 0) {
				uint32_t rs_id = 0;
				if (scan_batch_for_named_class(&st->schema, b, len, "Motor6D", "RightShoulder", &rs_id) ||
				    scan_batch_for_named_class(&st->schema, b, len, "Motor6D", "Right Shoulder", &rs_id)) {
					st->template_right_shoulder_id = rs_id;
					st->template_has_right_shoulder = 1;
					HW_INFO("rcc", "template indexed RightShoulder Motor6D id=%u (C0 prop=%u)", rs_id,
					        (unsigned)st->template_motor_c0_prop_id);
				}
			}
		}
		if (len >= 1 && b[0] == 0x81 && st->template_svc.count == 0) {
			(void)hw_rcc_services_parse(b, len, &st->template_svc);
		}
		if (st->schema_loaded && len >= 10 && b[0] == 0xba) {
			int bp_cid = hw_rcc_schema_class_id(&st->schema, "Backpack");
			int sh_cid = hw_rcc_schema_class_id(&st->schema, "Shirt");
			int pa_cid = hw_rcc_schema_class_id(&st->schema, "Pants");
			int bc_cid = hw_rcc_schema_class_id(&st->schema, "BodyColors");
			int cm_cid = hw_rcc_schema_class_id(&st->schema, "CharacterMesh");
			int m6_cid = hw_rcc_schema_class_id(&st->schema, "Motor6D");
			if (bp_cid >= 0 || sh_cid >= 0 || pa_cid >= 0 || bc_cid >= 0 || cm_cid >= 0 || m6_cid >= 0) {
				for (size_t k = 1; k + 8 <= len; k++) {
					if (b[k] != 0xbf || b[k + 1] != 0x01) continue;
					uint16_t cid_k = (uint16_t)((uint16_t)b[k + 6] | ((uint16_t)b[k + 7] << 8));
					uint32_t iid = 0;
					if (rd_u32le_at(b, len, k + 2, &iid) != 0 || iid == 0) continue;
					if (bp_cid >= 0 && cid_k == (uint16_t)bp_cid) {
						// Always keep the LAST Backpack created (earlier ones are destroyed on respawn).
						st->template_backpack_id = iid;
						st->template_has_backpack = 1;
					} else if (sh_cid >= 0 && cid_k == (uint16_t)sh_cid) {
						st->template_shirt_id = iid;
					} else if (pa_cid >= 0 && cid_k == (uint16_t)pa_cid) {
						st->template_pants_id = iid;
					} else if (bc_cid >= 0 && cid_k == (uint16_t)bc_cid) {
						st->template_bodycolors_id = iid;
					} else if (cm_cid >= 0 && cid_k == (uint16_t)cm_cid && st->template_charmesh_count < 8u) {
						st->template_charmesh_ids[st->template_charmesh_count++] = iid;
					} else if (!st->template_has_right_shoulder && st->template_motor_c0_prop_id != 0 && m6_cid >= 0 &&
					           cid_k == (uint16_t)m6_cid) {
						size_t scan_end = k + 256u < len ? k + 256u : len;
						for (size_t sk = k + 8u; sk + 13u <= scan_end; sk++) {
							if (b[sk] == 0xbf && b[sk + 1] == 0x01) break;
							if (memcmp(b + sk, "RightShoulder", 13) == 0 ||
							    (sk + 14u <= scan_end && memcmp(b + sk, "Right Shoulder", 14) == 0)) {
								st->template_right_shoulder_id = iid;
								st->template_has_right_shoulder = 1;
								HW_INFO("rcc", "template RightShoulder Motor6D id=%u C0_prop=%u", iid,
								        (unsigned)st->template_motor_c0_prop_id);
								break;
							}
						}
					}
				}
			}
		}
		if (!st->template_has_humanoid && st->schema_loaded && st->template_has_health_prop && len >= 10 &&
		    b[0] == 0xba) {
			int hum_cid = hw_rcc_schema_class_id(&st->schema, "Humanoid");
			if (hum_cid >= 0) {
				uint8_t hc0 = (uint8_t)hum_cid;
				uint8_t hc1 = (uint8_t)(hum_cid >> 8);
				for (size_t k = 1; k + 8 <= len; k++) {
					if (b[k] == 0xbf && b[k + 1] == 0x01 && b[k + 6] == hc0 && b[k + 7] == hc1) {
						uint32_t hid = 0;
						if (rd_u32le_at(b, len, k + 2, &hid) == 0 && hid != 0) {
							st->template_humanoid_id = hid;
							st->template_has_humanoid = 1;
							HW_INFO("rcc", "template Humanoid id=%u health_prop=%u", hid,
							        (unsigned)st->template_health_prop_id);
							break;
						}
					}
				}
			}
		}
		if (!st->template_has_hrp && st->schema_loaded && st->template_has_cframe_prop && have_player_char_prop_id &&
		    model_cid >= 0 && model_primary_part_prop >= 0 && model_primary_part_prop < 128 && len >= 24 &&
		    b[0] == 0xba && b[1] == 0xdd) {
			// Match Player.Character property assignment: 0xba 0xdd 0x01 <player_ref:4> <char_prop_id:2> 0x01 0x01
			// <char_ref:4>
			uint8_t cp0 = (uint8_t)player_char_prop_id;
			uint8_t cp1 = (uint8_t)(player_char_prop_id >> 8);
			if (b[2] == 0x01 && b[7] == cp0 && b[8] == cp1 && b[9] == 0x01 && b[10] == 0x01) {
				uint32_t char_ref = 0;
				if (rd_u32le_at(b, len, 11, &char_ref) == 0 && char_ref != 0) {
					uint8_t mc0 = (uint8_t)model_cid;
					uint8_t mc1 = (uint8_t)(model_cid >> 8);
					for (size_t k = 15; k + 15 <= len; k++) {
						if (b[k] == 0xbf && b[k + 1] == 0x01 && b[k + 6] == mc0 && b[k + 7] == mc1) {
							uint32_t mref = 0;
							if (rd_u32le_at(b, len, k + 2, &mref) == 0 && mref == char_ref &&
							    b[k + 8] == (uint8_t)model_primary_part_prop && b[k + 9] == 0x01) {
								uint32_t hrp_id = 0;
								if (rd_u32le_at(b, len, k + 10, &hrp_id) == 0 && hrp_id != 0) {
									st->template_hrp_id = hrp_id;
									st->template_has_hrp = 1;
									break;
								}
							}
						}
					}
				}
			}
		}
		if (!st->template_has_player && player_cid >= 0 && player_uid_prop >= 0 && player_uid_prop < 128 && len >= 16 &&
		    b[0] == 0xba && b[1] == 0xbf && b[2] == 0x01) {
			int cid = (int)((uint16_t)b[7] | ((uint16_t)b[8] << 8));
			if (cid == player_cid) {
				int64_t found_uid = 0;
				uint8_t found_var[16];
				size_t found_var_len = 0;
				char found_name[64] = "";
				size_t found_name_len = 0;
				char found_charapp[128] = "";
				size_t found_charapp_len = 0;
				if (player_charapp_prop >= 0 && player_charapp_prop < 128) {
					for (size_t k = 9; k + 6 < len; k++) {
						if (b[k] == (uint8_t)player_charapp_prop) {
							size_t clen = b[k + 1];
							if (clen >= 8 && clen < sizeof(found_charapp) && k + 2 + clen <= len &&
							    memcmp(b + k + 2, "http", 4) == 0) {
								memcpy(found_charapp, b + k + 2, clen);
								found_charapp[clen] = '\0';
								found_charapp_len = clen;
								break;
							}
						}
					}
				}
				if (player_name_prop >= 0 && player_name_prop < 128) {
					for (size_t k = 9; k + 3 < len; k++) {
						if (b[k] == (uint8_t)player_name_prop) {
							size_t nlen = b[k + 1];
							if (nlen >= 2 && nlen < sizeof(found_name) && k + 2 + nlen <= len) {
								int printable = 1;
								for (size_t c = 0; c < nlen; c++) {
									unsigned char ch = b[k + 2 + c];
									if (ch < 0x20 || ch > 0x7e) {
										printable = 0;
										break;
									}
								}
								if (printable) {
									memcpy(found_name, b + k + 2, nlen);
									found_name[nlen] = '\0';
									found_name_len = nlen;
								}
							}
						}
					}
				}
				for (size_t k = 9; k + 2 < len; k++) {
					if (b[k] == (uint8_t)player_uid_prop) {
						int64_t v = 0;
						size_t used = 0;
						if (decode_zigzag_varint(b + k + 1, len - (k + 1), &v, &used) == 0 && v > 1000 && used > 0 &&
						    used <= sizeof(found_var)) {
							// Confirm the same zigzag varint also appears in CharacterAppearanceId or userId.
							int dup = 0;
							for (size_t j = 9; j + used <= len; j++) {
								if (j == k + 1) continue;
								if (memcmp(b + j, b + k + 1, used) == 0) {
									dup = 1;
									break;
								}
							}
							if (dup) {
								found_uid = v;
								memcpy(found_var, b + k + 1, used);
								found_var_len = used;
								break;
							}
						}
					}
				}
				if (found_uid > 0 && found_var_len > 0) {
					st->template_has_player = 1;
					st->template_player_uid = found_uid;
					memcpy(st->template_player_uid_varint, found_var, found_var_len);
					st->template_player_uid_varint_len = found_var_len;
					int un = snprintf(st->template_player_uid_str, sizeof(st->template_player_uid_str), "%lld",
					                  (long long)found_uid);
					st->template_player_uid_str_len = (un > 0 && un < (int)sizeof(st->template_player_uid_str))
					                                      ? (size_t)un
					                                      : 0;
					if (found_name_len > 0) {
						memcpy(st->template_player_name, found_name, found_name_len + 1u);
						st->template_player_name_len = found_name_len;
					}
					if (found_charapp_len > 0) {
						memcpy(st->template_player_charapp, found_charapp, found_charapp_len + 1u);
						st->template_player_charapp_len = found_charapp_len;
					}
					HW_INFO("rcc", "template Player uid=%lld name=%s charapp_len=%zu", (long long)found_uid,
					        found_name_len ? found_name : "-", found_charapp_len);
				}
			}
		}
	}
	if (st->template_svc.count > 0 && st->template_last_batch != (size_t)-1) {
		st->template_has_inject = 1;
	}
	if (st->template_has_hrp) {
		HW_INFO("rcc", "template HRP id=%u cframe_prop=%u vel_prop=%u", st->template_hrp_id,
		        (unsigned)st->template_cframe_prop_id,
		        st->template_has_vel_prop ? (unsigned)st->template_vel_prop_id : 0u);
	} else if (saw_batch) {
		HW_INFO("rcc", "template has no parseable HumanoidRootPart in join batches (spawn CFrame inject disabled)");
	}
}

static void strip_place_ext(const char *src, char *out, size_t cap) {
	snprintf(out, cap, "%s", src ? src : "");
	size_t plen = strlen(out);
	if (plen > 6 && (strcasecmp(out + plen - 6, ".rbxlx") == 0 || strcasecmp(out + plen - 6, ".rbxmx") == 0)) {
		out[plen - 6] = '\0';
	} else if (plen > 5 && (strcasecmp(out + plen - 5, ".rbxl") == 0 || strcasecmp(out + plen - 5, ".rbxm") == 0)) {
		out[plen - 5] = '\0';
	}
}

static rcc_presence_snap presence_collect_locked(const rcc_rooms_state *st, const char *place_name) {
	rcc_presence_snap snap = {0, 0, 0};
	if (!st || !st->pg || !place_name || !place_name[0]) return snap;
	char *end = NULL;
	errno = 0;
	long long pid = strtoll(place_name, &end, 10);
	if (errno != 0 || !end || end == place_name || *end != '\0' || pid <= 0) return snap;
	snap.place_id = (int64_t)pid;
	for (size_t i = 0; i < st->max_rooms; i++) {
		const rcc_room *r = &st->rooms[i];
		if (!r->used || strcasecmp(r->place_name, place_name) != 0) continue;
		snap.active_rooms++;
		snap.active_players += (int)r->active_players;
	}
	return snap;
}

static void *presence_worker_main(void *arg) {
	rcc_rooms_state *st = arg;
	pthread_mutex_lock(&st->presence_mu);
	for (;;) {
		while (st->presence_count == 0 && !st->presence_stop) {
			pthread_cond_wait(&st->presence_cv, &st->presence_mu);
		}
		if (st->presence_stop) break;
		rcc_presence_snap snap = st->presence_q[st->presence_head];
		st->presence_head = (st->presence_head + 1u) % RCC_PRESENCE_QUEUE_MAX;
		st->presence_count--;
		pthread_mutex_unlock(&st->presence_mu);

		(void)hw_roblox_catalog_sync_presence(st->pg, snap.place_id, snap.active_players, snap.active_rooms);

		pthread_mutex_lock(&st->presence_mu);
	}
	pthread_mutex_unlock(&st->presence_mu);
	return NULL;
}

// Non-blocking coalesced presence enqueue: never performs DB I/O on HTTP/WS worker threads.
static void presence_enqueue(rcc_rooms_state *st, rcc_presence_snap snap) {
	if (!st || !st->pg || snap.place_id <= 0 || !st->presence_running) return;
	pthread_mutex_lock(&st->presence_mu);
	int coalesced = 0;
	for (size_t i = 0; i < st->presence_count; i++) {
		size_t idx = (st->presence_head + i) % RCC_PRESENCE_QUEUE_MAX;
		if (st->presence_q[idx].place_id == snap.place_id) {
			st->presence_q[idx].active_players = snap.active_players;
			st->presence_q[idx].active_rooms = snap.active_rooms;
			coalesced = 1;
			break;
		}
	}
	if (!coalesced) {
		if (st->presence_count == RCC_PRESENCE_QUEUE_MAX) {
			// Drop oldest entry so callers never block under sustained DB stalls.
			st->presence_head = (st->presence_head + 1u) % RCC_PRESENCE_QUEUE_MAX;
			st->presence_count--;
		}
		size_t tail = (st->presence_head + st->presence_count) % RCC_PRESENCE_QUEUE_MAX;
		st->presence_q[tail] = snap;
		st->presence_count++;
	}
	pthread_cond_signal(&st->presence_cv);
	pthread_mutex_unlock(&st->presence_mu);
}

static void luau_log_cb(void *ctx, int is_warn, const char *msg) {
	rcc_rooms_state *st = ctx;
	if (!msg || !msg[0]) return;
	if (is_warn) {
		HW_WARN_LIMITED("luau", "%s", msg);
	} else {
		HW_DEBUG("luau", "%s", msg);
	}
	if (st) {
		pthread_mutex_lock(&st->mu);
		for (size_t i = 0; i < st->max_rooms; i++) {
			if (st->rooms[i].used && st->rooms[i].active_players > 0) {
				room_console_push_locked(&st->rooms[i], is_warn ? 1u : 3u, "[luau] %s", msg);
			}
		}
		pthread_mutex_unlock(&st->mu);
	}
}

static void engine_enqueue_evt_full(rcc_rooms_state *st, uint8_t kind, uint64_t lobby_id, uint64_t user_id,
                                    int32_t inst_ref, uint32_t req_id, uint32_t caller_slot, float x, float y, float z,
                                    float yaw, const char *name) {
	if (!st || !st->engine_ready || !lobby_id || !user_id) return;
	pthread_mutex_lock(&st->engine_q_mu);
	// Coalesce pending move events per (lobby_id, user_id) so rapid physics updates cannot starve
	// join/leave/remote/tool events in the ring buffer.
	if (kind == 3u) {
		for (size_t i = 0; i < st->engine_evt_count; i++) {
			size_t idx = (st->engine_evt_head + i) % HW_ARRAY_LEN(st->engine_evts);
			if (st->engine_evts[idx].kind == 3u && st->engine_evts[idx].lobby_id == lobby_id &&
			    st->engine_evts[idx].user_id == user_id) {
				st->engine_evts[idx].pos[0] = x;
				st->engine_evts[idx].pos[1] = y;
				st->engine_evts[idx].pos[2] = z;
				st->engine_evts[idx].yaw = yaw;
				pthread_cond_signal(&st->engine_cv);
				pthread_mutex_unlock(&st->engine_q_mu);
				return;
			}
		}
	}
	if (st->engine_evt_count < HW_ARRAY_LEN(st->engine_evts)) {
		size_t idx = (st->engine_evt_head + st->engine_evt_count) % HW_ARRAY_LEN(st->engine_evts);
		st->engine_evts[idx].kind = kind;
		st->engine_evts[idx].lobby_id = lobby_id;
		st->engine_evts[idx].user_id = user_id;
		st->engine_evts[idx].inst_ref = inst_ref;
		st->engine_evts[idx].req_id = req_id;
		st->engine_evts[idx].caller_slot = caller_slot;
		st->engine_evts[idx].pos[0] = x;
		st->engine_evts[idx].pos[1] = y;
		st->engine_evts[idx].pos[2] = z;
		st->engine_evts[idx].yaw = yaw;
		if (name && name[0]) {
			snprintf(st->engine_evts[idx].name, sizeof(st->engine_evts[idx].name), "%s", name);
		} else {
			st->engine_evts[idx].name[0] = '\0';
		}
		st->engine_evts[idx].payload[0] = '\0';
		st->engine_evt_count++;
		pthread_cond_signal(&st->engine_cv);
	}
	pthread_mutex_unlock(&st->engine_q_mu);
}

static void engine_enqueue_evt(rcc_rooms_state *st, uint8_t kind, uint64_t lobby_id, uint64_t user_id, int32_t inst_ref,
                               float x, float y, float z, float yaw, const char *name) {
	engine_enqueue_evt_full(st, kind, lobby_id, user_id, inst_ref, 0u, 0u, x, y, z, yaw, name);
}

static void engine_enqueue_remote_evt(rcc_rooms_state *st, uint64_t lobby_id, uint64_t user_id, const char *name,
                                      const char *args_json) {
	if (!st || !st->engine_ready || !lobby_id || !user_id || !name || !name[0]) return;
	pthread_mutex_lock(&st->engine_q_mu);
	if (st->engine_evt_count < HW_ARRAY_LEN(st->engine_evts)) {
		size_t idx = (st->engine_evt_head + st->engine_evt_count) % HW_ARRAY_LEN(st->engine_evts);
		st->engine_evts[idx].kind = 10u;
		st->engine_evts[idx].lobby_id = lobby_id;
		st->engine_evts[idx].user_id = user_id;
		st->engine_evts[idx].inst_ref = -1;
		st->engine_evts[idx].req_id = 0u;
		st->engine_evts[idx].caller_slot = 0u;
		st->engine_evts[idx].pos[0] = 0.0f;
		st->engine_evts[idx].pos[1] = 0.0f;
		st->engine_evts[idx].pos[2] = 0.0f;
		st->engine_evts[idx].yaw = 0.0f;
		st->engine_evts[idx].req_key[0] = '\0';
		snprintf(st->engine_evts[idx].name, sizeof(st->engine_evts[idx].name), "%s", name);
		if (args_json && args_json[0]) {
			snprintf(st->engine_evts[idx].payload, sizeof(st->engine_evts[idx].payload), "%s", args_json);
		} else {
			st->engine_evts[idx].payload[0] = '\0';
		}
		st->engine_evt_count++;
		pthread_cond_signal(&st->engine_cv);
	}
	pthread_mutex_unlock(&st->engine_q_mu);
}

static void engine_enqueue_remote_invoke_evt(rcc_rooms_state *st, uint64_t lobby_id, uint64_t user_id,
                                             uint32_t caller_slot, const char *req_key, const char *name,
                                             const char *args_json) {
	if (!st || !st->engine_ready || !lobby_id || !user_id || !name || !name[0] || !req_key || !req_key[0]) return;
	pthread_mutex_lock(&st->engine_q_mu);
	if (st->engine_evt_count < HW_ARRAY_LEN(st->engine_evts)) {
		size_t idx = (st->engine_evt_head + st->engine_evt_count) % HW_ARRAY_LEN(st->engine_evts);
		st->engine_evts[idx].kind = 11u;
		st->engine_evts[idx].lobby_id = lobby_id;
		st->engine_evts[idx].user_id = user_id;
		st->engine_evts[idx].inst_ref = -1;
		st->engine_evts[idx].req_id = 0u;
		st->engine_evts[idx].caller_slot = caller_slot;
		st->engine_evts[idx].pos[0] = 0.0f;
		st->engine_evts[idx].pos[1] = 0.0f;
		st->engine_evts[idx].pos[2] = 0.0f;
		st->engine_evts[idx].yaw = 0.0f;
		snprintf(st->engine_evts[idx].req_key, sizeof(st->engine_evts[idx].req_key), "%s", req_key);
		snprintf(st->engine_evts[idx].name, sizeof(st->engine_evts[idx].name), "%s", name);
		if (args_json && args_json[0]) {
			snprintf(st->engine_evts[idx].payload, sizeof(st->engine_evts[idx].payload), "%s", args_json);
		} else {
			st->engine_evts[idx].payload[0] = '\0';
		}
		st->engine_evt_count++;
		pthread_cond_signal(&st->engine_cv);
	}
	pthread_mutex_unlock(&st->engine_q_mu);
}

static float clamp_f32(double v, float lo, float hi, float fallback);
static float safe_json_f32(float v);

static void engine_mutation_cb(void *ctx, uint64_t lobby_id, const char *kind, int32_t instance_ref,
                               const char *class_name, const char *name, const char *prop_name,
                               const char *value_str);

static void *engine_worker_main(void *arg) {
	rcc_rooms_state *st = arg;
	for (;;) {
		pthread_mutex_lock(&st->engine_q_mu);
		int stop = st->engine_stop;
		pthread_mutex_unlock(&st->engine_q_mu);
		if (stop) break;

		for (;;) {
			uint64_t alid = 0;
			uint32_t amax = 0;
			char apath[PATH_MAX];
			char aname[128];
			pthread_mutex_lock(&st->engine_q_mu);
			if (st->engine_stop || st->engine_attach_count == 0) {
				pthread_mutex_unlock(&st->engine_q_mu);
				break;
			}
			size_t aidx = st->engine_attach_head;
			alid = st->engine_attach_q[aidx].lobby_id;
			amax = st->engine_attach_q[aidx].max_players;
			memcpy(apath, st->engine_attach_q[aidx].place_path, sizeof(apath));
			memcpy(aname, st->engine_attach_q[aidx].place_name, sizeof(aname));
			st->engine_attach_head = (st->engine_attach_head + 1u) % HW_ARRAY_LEN(st->engine_attach_q);
			st->engine_attach_count--;
			pthread_mutex_unlock(&st->engine_q_mu);
			if (!alid) continue;
			pthread_mutex_lock(&st->engine_mu);
			if (!hw_lobby_orch_find(&st->orch, alid)) {
				uint64_t gid = 0;
				if (aname[0]) {
					char *end = NULL;
					errno = 0;
					unsigned long long pid = strtoull(aname, &end, 10);
					if (errno == 0 && end && end != aname && *end == '\0' && pid > 0) gid = (uint64_t)pid;
				}
				if (!gid) {
					for (const unsigned char *p = (const unsigned char *)apath; *p; p++) gid = gid * 131u + *p;
				}
				if (!gid) gid = alid;
				char lerr[128] = "";
				if (hw_lobby_orch_create_lobby(&st->orch, alid, gid, apath, amax, 0, NULL, lerr, sizeof(lerr)) !=
				    NULL) {
					(void)hw_lobby_orch_set_mutation_cb(&st->orch, alid, engine_mutation_cb, st);
				}
			}
			pthread_mutex_unlock(&st->engine_mu);
		}

		for (;;) {
			uint8_t kind = 0;
			uint64_t lid = 0, uid = 0;
			int32_t iref = 0;
			uint32_t req_id = 0, caller_slot = 0;
			float px = 0.0f, py = 0.0f, pz = 0.0f, yaw = 0.0f;
			char req_key[64];
			char name[256];
			char payload[512];
			pthread_mutex_lock(&st->engine_q_mu);
			if (st->engine_stop || st->engine_evt_count == 0) {
				pthread_mutex_unlock(&st->engine_q_mu);
				break;
			}
			size_t idx = st->engine_evt_head;
			kind = st->engine_evts[idx].kind;
			lid = st->engine_evts[idx].lobby_id;
			uid = st->engine_evts[idx].user_id;
			iref = st->engine_evts[idx].inst_ref;
			req_id = st->engine_evts[idx].req_id;
			caller_slot = st->engine_evts[idx].caller_slot;
			px = st->engine_evts[idx].pos[0];
			py = st->engine_evts[idx].pos[1];
			pz = st->engine_evts[idx].pos[2];
			yaw = st->engine_evts[idx].yaw;
			memcpy(req_key, st->engine_evts[idx].req_key, sizeof(req_key));
			memcpy(name, st->engine_evts[idx].name, sizeof(name));
			memcpy(payload, st->engine_evts[idx].payload, sizeof(payload));
			st->engine_evt_head = (st->engine_evt_head + 1u) % HW_ARRAY_LEN(st->engine_evts);
			st->engine_evt_count--;
			pthread_mutex_unlock(&st->engine_q_mu);

			char reply_json[1024] = "null";
			int inv_rc = -1;
			pthread_mutex_lock(&st->engine_mu);
			if (kind == 1u) {
				(void)hw_lobby_orch_player_join(&st->orch, lid, uid, name[0] ? name : NULL);
			} else if (kind == 2u) {
				(void)hw_lobby_orch_player_leave(&st->orch, lid, uid);
			} else if (kind == 3u) {
				(void)hw_lobby_orch_player_move(&st->orch, lid, uid, px, py, pz, yaw);
			} else if (kind == 4u) {
				(void)hw_lobby_orch_fire_remote(&st->orch, lid, uid, iref, NULL, NULL);
			} else if (kind == 5u) {
				(void)hw_lobby_orch_fire_tool_activated(&st->orch, lid, uid, iref, NULL);
			} else if (kind == 7u) {
				(void)hw_lobby_orch_fire_click_detector(&st->orch, lid, uid, iref, name[0] ? name : NULL);
			} else if (kind == 8u || kind == 12u) {
				(void)hw_lobby_orch_fire_proximity_prompt(&st->orch, lid, uid, iref, name[0] ? name : NULL);
			} else if (kind == 13u) {
				// prompt_hold_end acknowledged; no-op until lobby_orch exposes dedicated hold-end hook.
			} else if (kind == 9u && name[0]) {
				(void)hw_lobby_orch_player_chat(&st->orch, lid, uid, name);
			} else if (kind == 10u && name[0]) {
				(void)hw_lobby_orch_remote_event(&st->orch, lid, uid, name, payload[0] ? payload : "[]");
			} else if (kind == 11u && name[0]) {
				inv_rc = hw_lobby_orch_invoke_remote(&st->orch, lid, uid, name, payload[0] ? payload : "[]", reply_json,
				                                     sizeof(reply_json));
			} else if (kind == 6u) {
				(void)hw_lobby_orch_invoke_remote_func(&st->orch, lid, uid, iref, NULL, NULL, reply_json,
				                                       sizeof(reply_json));
			}
			pthread_mutex_unlock(&st->engine_mu);
			if (kind == 11u) {
				rcc_session *caller = NULL;
				pthread_mutex_lock(&st->mu);
				for (size_t ri = 0; ri < st->max_rooms; ri++) {
					rcc_room *r = &st->rooms[ri];
					if (!r->used || r->lobby_id != lid) continue;
					rcc_session *ss = slab_at(&r->slab, caller_slot);
					if (ss && ss->ws && ss->ready && (uint64_t)ss->account_id == uid) caller = ss;
					break;
				}
				pthread_mutex_unlock(&st->mu);
				if (caller) {
					hw_buf rb = {0};
					(void)json_append(&rb, "{\"t\":\"remote_result\",\"id\":");
					(void)json_append_escaped(&rb, req_key);
					if (inv_rc == 0) {
						(void)json_append(&rb, ",\"ok\":true,\"result\":");
						(void)json_append(&rb, reply_json[0] ? reply_json : "null");
					} else {
						(void)json_append(&rb, ",\"ok\":false,\"error\":\"invoke failed\"");
					}
					(void)put_u8(&rb, '}');
					(void)put_u8(&rb, '\0');
					session_send_control(caller, (const char *)hw_buf_head(&rb));
					hw_buf_free(&rb);
				}
			}
			if (kind == 6u) {
				rcc_session *caller = NULL;
				pthread_mutex_lock(&st->mu);
				for (size_t ri = 0; ri < st->max_rooms; ri++) {
					rcc_room *r = &st->rooms[ri];
					if (!r->used || r->lobby_id != lid) continue;
					for (size_t pi = 0; pi < RCC_MAX_PENDING_INVOKE; pi++) {
						if (r->pending_invokes[pi].used && r->pending_invokes[pi].req_id == req_id) {
							r->pending_invokes[pi].used = 0u;
							break;
						}
					}
					rcc_session *ss = slab_at(&r->slab, caller_slot);
					if (ss && ss->ws && ss->ready) caller = ss;
					break;
				}
				pthread_mutex_unlock(&st->mu);
				if (caller) {
					hw_buf rb = {0};
					char hdr[96];
					snprintf(hdr, sizeof(hdr), "{\"t\":\"rf_reply\",\"oid\":%d,\"reqId\":%u,\"result\":", (int)iref,
					         req_id);
					(void)json_append(&rb, hdr);
					(void)json_append_escaped(&rb, reply_json[0] ? reply_json : "null");
					(void)put_u8(&rb, '}');
					(void)put_u8(&rb, '\0');
					session_send_control(caller, (const char *)hw_buf_head(&rb));
					hw_buf_free(&rb);
				}
			}
		}

		pthread_mutex_lock(&st->engine_mu);
		if (st->orch.active_count > 0) {
			(void)hw_lobby_orch_tick(&st->orch, 0);
		}
		pthread_mutex_unlock(&st->engine_mu);
		(void)hw_rcc_rooms_tick(st);

		pthread_mutex_lock(&st->engine_q_mu);
		if (st->engine_stop) {
			pthread_mutex_unlock(&st->engine_q_mu);
			break;
		}
		if (st->engine_attach_count == 0 && st->engine_evt_count == 0) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 33333000L;
			if (ts.tv_nsec >= 1000000000L) {
				ts.tv_sec += 1;
				ts.tv_nsec -= 1000000000L;
			}
			(void)pthread_cond_timedwait(&st->engine_cv, &st->engine_q_mu, &ts);
		}
		pthread_mutex_unlock(&st->engine_q_mu);
	}
	return NULL;
}

static float clamp_f32(double v, float lo, float hi, float fallback);
static float safe_json_f32(float v);

static void engine_mutation_cb(void *ctx, uint64_t lobby_id, const char *kind, int32_t instance_ref,
                               const char *class_name, const char *name, const char *prop_name,
                               const char *value_str) {
	rcc_rooms_state *st = ctx;
	if (!st || !lobby_id || !kind) return;
	rcc_room *target_room = NULL;
	int has_players = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->max_rooms; i++) {
		if (st->rooms[i].used && st->rooms[i].lobby_id == lobby_id) {
			target_room = &st->rooms[i];
			has_players = (target_room->active_players > 0);
			room_console_push_locked(target_room, 0u, "[lua-mut] %s ref=%d %s.%s %s=%s", kind, (int)instance_ref,
			                         class_name ? class_name : "", name ? name : "", prop_name ? prop_name : "",
			                         value_str ? value_str : "");
			break;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (!target_room || !has_players) return;

	if (strcmp(kind, "teleport_place") == 0 && value_str && value_str[0]) {
		char *endp = NULL;
		errno = 0;
		unsigned long long place_id = strtoull(value_str, &endp, 10);
		if (errno == 0 && endp != value_str && place_id > 0) {
			uint64_t target_uid = 0;
			if (name && name[0]) {
				char *uend = NULL;
				errno = 0;
				unsigned long long uv = strtoull(name, &uend, 10);
				if (errno == 0 && uend != name && *uend == '\0' && uv > 0) target_uid = (uint64_t)uv;
			}
			if (!target_uid && instance_ref > 0) target_uid = (uint64_t)instance_ref;
			rcc_session *tpeers[RCC_PEER_MAX_BCAST];
			size_t n_tpeers = 0;
			pthread_mutex_lock(&st->mu);
			if (target_room->used && target_room->lobby_id == lobby_id) {
				if (target_uid) {
					for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_tpeers == 0; ci++) {
						if (!target_room->slab.chunks[ci]) continue;
						for (uint32_t bi = 0; bi < 64u && n_tpeers == 0; bi++) {
							if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
								rcc_session *ss = &target_room->slab.chunks[ci][bi];
								if (ss->ws && ss->ready && (uint64_t)ss->account_id == target_uid) {
									tpeers[n_tpeers++] = ss;
								}
							}
						}
					}
				}
				if (n_tpeers == 0) {
					for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_tpeers < RCC_PEER_MAX_BCAST; ci++) {
						if (!target_room->slab.chunks[ci]) continue;
						for (uint32_t bi = 0; bi < 64u && n_tpeers < RCC_PEER_MAX_BCAST; bi++) {
							if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
								rcc_session *ss = &target_room->slab.chunks[ci][bi];
								if (ss->ws && ss->ready) tpeers[n_tpeers++] = ss;
							}
						}
					}
				}
			}
			pthread_mutex_unlock(&st->mu);
			if (n_tpeers > 0) {
				char tp_msg[128];
				snprintf(tp_msg, sizeof(tp_msg), "{\"t\":\"teleport_place\",\"placeId\":%llu}", place_id);
				for (size_t ti = 0; ti < n_tpeers; ti++) {
					session_send_control(tpeers[ti], tp_msg);
				}
			}
		}
		return;
	}

	if (strcmp(kind, "explosion") == 0 && value_str && value_str[0]) {
		float ex = 0.0f, ey = 0.0f, ez = 0.0f, er = 4.0f;
		if (sscanf(value_str, "%f , %f , %f , %f", &ex, &ey, &ez, &er) >= 3 && isfinite(ex) && isfinite(ey) &&
		    isfinite(ez) && isfinite(er)) {
			er = clamp_f32(er, 0.0f, 512.0f, 4.0f);
			rcc_session *epeers[RCC_PEER_MAX_BCAST];
			size_t n_epeers = 0;
			pthread_mutex_lock(&st->mu);
			if (target_room->used && target_room->lobby_id == lobby_id) {
				for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_epeers < RCC_PEER_MAX_BCAST; ci++) {
					if (!target_room->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u && n_epeers < RCC_PEER_MAX_BCAST; bi++) {
						if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *ss = &target_room->slab.chunks[ci][bi];
							if (ss->ws && ss->ready) epeers[n_epeers++] = ss;
						}
					}
				}
			}
			pthread_mutex_unlock(&st->mu);
			if (n_epeers > 0) {
				char emsg[160];
				snprintf(emsg, sizeof(emsg), "{\"t\":\"explosion\",\"pos\":[%.3f,%.3f,%.3f],\"radius\":%.3f}",
				         (double)safe_json_f32(ex), (double)safe_json_f32(ey), (double)safe_json_f32(ez),
				         (double)safe_json_f32(er));
				for (size_t ei = 0; ei < n_epeers; ei++) {
					session_send_control(epeers[ei], emsg);
				}
			}
		}
		return;
	}

	if (strcmp(kind, "kick_player") == 0) {
		const char *reason = (value_str && value_str[0]) ? value_str : "Kicked";
		uint64_t target_uid = 0;
		if (name && name[0]) {
			char *uend = NULL;
			errno = 0;
			unsigned long long uv = strtoull(name, &uend, 10);
			if (errno == 0 && uend != name && *uend == '\0' && uv > 0) target_uid = (uint64_t)uv;
		}
		if (!target_uid && instance_ref > 0) target_uid = (uint64_t)instance_ref;
		rcc_session *kpeers[RCC_PEER_MAX_BCAST];
		size_t n_kpeers = 0;
		pthread_mutex_lock(&st->mu);
		if (target_room->used && target_room->lobby_id == lobby_id) {
			if (target_uid) {
				for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_kpeers == 0; ci++) {
					if (!target_room->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u && n_kpeers == 0; bi++) {
						if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *ss = &target_room->slab.chunks[ci][bi];
							if (ss->ws && ss->ready && (uint64_t)ss->account_id == target_uid) {
								kpeers[n_kpeers++] = ss;
							}
						}
					}
				}
			}
			if (n_kpeers == 0) {
				for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_kpeers < RCC_PEER_MAX_BCAST; ci++) {
					if (!target_room->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u && n_kpeers < RCC_PEER_MAX_BCAST; bi++) {
						if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *ss = &target_room->slab.chunks[ci][bi];
							if (ss->ws && ss->ready) kpeers[n_kpeers++] = ss;
						}
					}
				}
			}
		}
		pthread_mutex_unlock(&st->mu);
		if (n_kpeers > 0) {
			hw_buf km = {0};
			(void)json_append(&km, "{\"t\":\"kick\",\"reason\":");
			(void)json_append_escaped(&km, reason);
			(void)put_u8(&km, '}');
			(void)put_u8(&km, '\0');
			const char *kmsg = (const char *)hw_buf_head(&km);
			for (size_t ki = 0; ki < n_kpeers; ki++) {
				session_send_control(kpeers[ki], kmsg);
			}
			hw_buf_free(&km);
		}
		return;
	}

	if (instance_ref <= 0) return;

	if (strcmp(kind, "prop") == 0 && name && strcmp(name, "HumanoidRootPart") == 0 && prop_name &&
	    (strcmp(prop_name, "CFrame") == 0 || strcmp(prop_name, "Position") == 0) && value_str && value_str[0]) {
		float tx = 0.0f, ty = 0.0f, tz = 0.0f;
		if (sscanf(value_str, "%f , %f , %f", &tx, &ty, &tz) == 3 && isfinite(tx) && isfinite(ty) && isfinite(tz)) {
			rcc_session *tpeers[RCC_PEER_MAX_BCAST];
			size_t n_tpeers = 0;
			pthread_mutex_lock(&st->mu);
			if (target_room->used && target_room->lobby_id == lobby_id) {
				for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_tpeers < RCC_PEER_MAX_BCAST; ci++) {
					if (!target_room->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u && n_tpeers < RCC_PEER_MAX_BCAST; bi++) {
						if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *ss = &target_room->slab.chunks[ci][bi];
							if (!ss->ws) continue;
							if (n_tpeers == 0) {
								ss->last_pos[0] = clamp_f32(tx, -2048.0f, 2048.0f, ss->last_pos[0]);
								ss->last_pos[1] = clamp_f32(ty, -512.0f, 2048.0f, ss->last_pos[1]);
								ss->last_pos[2] = clamp_f32(tz, -2048.0f, 2048.0f, ss->last_pos[2]);
								ss->has_pos = 1;
								ss->pos_dirty = 1;
							}
							if (ss->ready) tpeers[n_tpeers++] = ss;
						}
					}
				}
			}
			pthread_mutex_unlock(&st->mu);
			if (n_tpeers > 0) {
				char tp_msg[160];
				snprintf(tp_msg, sizeof(tp_msg), "{\"t\":\"teleport\",\"oid\":%d,\"pos\":[%.3f,%.3f,%.3f]}",
				         (int)instance_ref, (double)safe_json_f32(tx), (double)safe_json_f32(ty),
				         (double)safe_json_f32(tz));
				for (size_t ti = 0; ti < n_tpeers; ti++) {
					session_send_control(tpeers[ti], tp_msg);
				}
			}
		}
	}

	uint32_t oid = (uint32_t)instance_ref;
	hw_buf pkt = {0};
	if (strcmp(kind, "destroy") == 0) {
		if (build_dyn_part_destroy(oid, &pkt) > 0) room_bcast_bulk(st, target_room, &pkt);
	} else if (strcmp(kind, "create") == 0 && st->schema_loaded) {
		const hw_rcc_schema *sc_all = &st->schema;
		const char *cname = (class_name && class_name[0]) ? class_name : "Part";
		int cid = hw_rcc_schema_class_id(sc_all, cname);
		if (cid < 0) cid = hw_rcc_schema_class_id(sc_all, "Part");
		uint32_t svc_ws = find_svc_id(&st->template_svc, sc_all, "Workspace");
		if (cid >= 0 && svc_ws) {
			uint8_t cls_le[2] = {(uint8_t)cid, (uint8_t)(cid >> 8)};
			int wrote = 0;
			int rc = put_u8(&pkt, 0xba) | put_u8(&pkt, 0xbf) | put_ref(&pkt, oid) | put_bytes(&pkt, cls_le, 2) |
			         put_u8(&pkt, 0xff);
			if (name && name[0] && rc == 0) {
				int pi = hw_rcc_schema_prop_index(sc_all, cid, "Name");
				if (pi >= 0 && sc_all->classes[cid].props[pi].type == 49u) {
					size_t nlen = strlen(name);
					if (nlen > 63u) nlen = 63u;
					rc |= put_u8(&pkt, (uint8_t)pi) | put_u8(&pkt, (uint8_t)nlen) | put_bytes(&pkt, name, nlen);
					wrote = 1;
				}
			}
			rc |= put_u8(&pkt, 0xff) | put_ref(&pkt, svc_ws) | put_u8(&pkt, 0x00);
			(void)wrote;
			if (rc == 0) room_bcast_bulk(st, target_room, &pkt);
		}
	} else if (strcmp(kind, "prop") == 0 && st->schema_loaded && prop_name && prop_name[0]) {
		const hw_rcc_schema *sc_all = &st->schema;
		const char *cname = (class_name && class_name[0]) ? class_name : "Part";
		int cid = hw_rcc_schema_class_id(sc_all, cname);
		if (cid < 0) cid = hw_rcc_schema_class_id(sc_all, "Part");
		if (cid >= 0) {
			const char *mapped = net_prop_name(cname, prop_name);
			int pi = hw_rcc_schema_prop_index(sc_all, cid, mapped);
			if (pi < 0) pi = hw_rcc_schema_prop_index(sc_all, cid, prop_name);
			if (pi >= 0) {
				uint8_t ptype = sc_all->classes[cid].props[pi].type;
				const char *vs = value_str ? value_str : "";
				int wrote = 0;
				int rc = put_u8(&pkt, 0xba);
				if (ptype == 9u) {
					uint8_t bv = (strcasecmp(vs, "true") == 0 || strcmp(vs, "1") == 0) ? 1u : 0u;
					rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 9u, &wrote,
					                       NULL, 0.0f, NULL, NULL, bv, 0.0f, NULL, 0u);
				} else if (ptype == 11u) {
					char *endp = NULL;
					float fv = strtof(vs, &endp);
					if (endp != vs && isfinite(fv)) {
						rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 11u, &wrote,
						                       NULL, 0.0f, NULL, NULL, 0u, fv, NULL, 0u);
					}
				} else if (ptype == 49u) {
					rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 49u, &wrote,
					                       NULL, 0.0f, NULL, NULL, 0u, 0.0f, vs, 0u);
				} else if (ptype == 2u || ptype == 8u) {
					uint16_t pid = sc_all->classes[cid].props[pi].id;
					uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
					size_t slen = strlen(vs);
					if (slen > 1024u) slen = 1024u;
					rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u) |
					      put_str(&pkt, vs, slen);
					wrote = 1;
				} else if (ptype == 22u) {
					float v3[3] = {0.0f, 0.0f, 0.0f};
					if (sscanf(vs, "%f , %f , %f", &v3[0], &v3[1], &v3[2]) == 3 && isfinite(v3[0]) &&
					    isfinite(v3[1]) && isfinite(v3[2])) {
						rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 22u, &wrote,
						                       NULL, 0.0f, v3, NULL, 0u, 0.0f, NULL, 0u);
					}
				} else if (ptype == 27u) {
					float p3[3] = {0.0f, 0.0f, 0.0f};
					if (sscanf(vs, "%f , %f , %f", &p3[0], &p3[1], &p3[2]) == 3 && isfinite(p3[0]) &&
					    isfinite(p3[1]) && isfinite(p3[2])) {
						rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 27u, &wrote,
						                       p3, 0.0f, NULL, NULL, 0u, 0.0f, NULL, 0u);
					}
				} else if (ptype == 20u) {
					unsigned r0 = 0, g0 = 0, b0 = 0;
					if (sscanf(vs, "%u , %u , %u", &r0, &g0, &b0) == 3) {
						uint8_t rgb[3] = {(uint8_t)(r0 > 255u ? 255u : r0), (uint8_t)(g0 > 255u ? 255u : g0),
						                  (uint8_t)(b0 > 255u ? 255u : b0)};
						rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 20u, &wrote,
						                       NULL, 0.0f, NULL, rgb, 0u, 0.0f, NULL, 0u);
					}
				} else if (ptype == 10u) {
					char *endp = NULL;
					long iv_l = strtol(vs, &endp, 10);
					if (endp != vs) {
						int32_t iv = (int32_t)iv_l;
						uint16_t pid = sc_all->classes[cid].props[pi].id;
						uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
						uint32_t zz = ((uint32_t)iv << 1) ^ (uint32_t)(iv >> 31);
						rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u) |
						      put_varint(&pkt, zz);
						wrote = 1;
					}
				} else if (ptype == 44u) {
					char *endp = NULL;
					long long iv64 = strtoll(vs, &endp, 10);
					if (endp != vs) {
						int64_t iv = (int64_t)iv64;
						uint16_t pid = sc_all->classes[cid].props[pi].id;
						uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
						uint64_t zz = ((uint64_t)iv << 1) ^ (uint64_t)(iv >> 63);
						rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u) |
						      put_varint(&pkt, zz);
						wrote = 1;
					}
				} else if (ptype == 12u) {
					char *endp = NULL;
					double dv = strtod(vs, &endp);
					if (endp != vs && isfinite(dv)) {
						uint64_t u = 0;
						memcpy(&u, &dv, 8);
						uint8_t le[8] = {(uint8_t)u,         (uint8_t)(u >> 8),  (uint8_t)(u >> 16),
						                 (uint8_t)(u >> 24), (uint8_t)(u >> 32), (uint8_t)(u >> 40),
						                 (uint8_t)(u >> 48), (uint8_t)(u >> 56)};
						uint16_t pid = sc_all->classes[cid].props[pi].id;
						uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
						rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u) |
						      put_bytes(&pkt, le, 8);
						wrote = 1;
					}
				} else if (ptype == 19u) {
					float c3[3] = {0.0f, 0.0f, 0.0f};
					if (sscanf(vs, "%f , %f , %f", &c3[0], &c3[1], &c3[2]) == 3 && isfinite(c3[0]) &&
					    isfinite(c3[1]) && isfinite(c3[2])) {
						uint16_t pid = sc_all->classes[cid].props[pi].id;
						uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
						rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u) |
						      put_f32(&pkt, c3[0]) | put_f32(&pkt, c3[1]) | put_f32(&pkt, c3[2]);
						wrote = 1;
					}
				} else if (ptype == 61u) {
					uint16_t pid = sc_all->classes[cid].props[pi].id;
					uint8_t id_le[2] = {(uint8_t)pid, (uint8_t)(pid >> 8)};
					size_t slen = strlen(vs);
					if (slen > 1024u) slen = 1024u;
					rc |= put_u8(&pkt, 0xdd) | put_ref(&pkt, oid) | put_bytes(&pkt, id_le, 2) | put_u8(&pkt, 1u);
					rc |= slen ? (put_u8(&pkt, 1u) | put_str(&pkt, vs, slen)) : put_u8(&pkt, 0u);
					wrote = 1;
				} else if (ptype == 7u) {
					char *endp = NULL;
					unsigned long ev = strtoul(vs, &endp, 10);
					if (endp != vs) {
						rc |= put_part_prop_dd(&pkt, sc_all, cid, oid, sc_all->classes[cid].props[pi].name, 7u, &wrote,
						                       NULL, 0.0f, NULL, NULL, 0u, 0.0f, NULL, (uint32_t)ev);
					}
				}
				rc |= put_u8(&pkt, 0x00);
				if (rc == 0 && wrote > 0) room_bcast_bulk(st, target_room, &pkt);
			}
		}
	} else if (strcmp(kind, "remote_client") == 0 || strcmp(kind, "remote_all") == 0) {
		int rc = put_u8(&pkt, 0xba) | put_u8(&pkt, 0xf6) | put_ref(&pkt, oid) | put_u8(&pkt, 0x00) | put_u8(&pkt, 0x00);
		if (rc == 0) room_bcast_bulk(st, target_room, &pkt);
		if (name && name[0]) {
			rcc_session *rpeers[RCC_PEER_MAX_BCAST];
			size_t n_rpeers = 0;
			pthread_mutex_lock(&st->mu);
			if (target_room->used && target_room->lobby_id == lobby_id) {
				for (uint32_t ci = 0; ci < target_room->slab.max_chunks && n_rpeers < RCC_PEER_MAX_BCAST; ci++) {
					if (!target_room->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u && n_rpeers < RCC_PEER_MAX_BCAST; bi++) {
						if (!(target_room->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *ss = &target_room->slab.chunks[ci][bi];
							if (ss->ws && ss->ready) rpeers[n_rpeers++] = ss;
						}
					}
				}
			}
			pthread_mutex_unlock(&st->mu);
			if (n_rpeers > 0) {
				hw_buf rm = {0};
				(void)json_append(&rm, "{\"t\":\"remote\",\"name\":");
				(void)json_append_escaped(&rm, name);
				if (value_str && value_str[0] == '[') {
					(void)json_append(&rm, ",\"args\":");
					(void)json_append(&rm, value_str);
				} else if (value_str && value_str[0]) {
					(void)json_append(&rm, ",\"args\":[");
					(void)json_append_escaped(&rm, value_str);
					(void)put_u8(&rm, ']');
				} else {
					(void)json_append(&rm, ",\"args\":[]");
				}
				(void)put_u8(&rm, '}');
				(void)put_u8(&rm, '\0');
				const char *rmsg = (const char *)hw_buf_head(&rm);
				for (size_t ri = 0; ri < n_rpeers; ri++) {
					session_send_control(rpeers[ri], rmsg);
				}
				hw_buf_free(&rm);
			}
		}
	}
	hw_buf_free(&pkt);
}

static void engine_attach_room_sync(rcc_rooms_state *st, uint64_t lobby_id, const char *place_path,
                                    const char *place_name, uint32_t max_players) {
	if (!st || !st->engine_ready || !lobby_id || !place_path || !place_path[0]) return;
	uint64_t game_id = 0;
	if (place_name && place_name[0]) {
		char *end = NULL;
		errno = 0;
		unsigned long long pid = strtoull(place_name, &end, 10);
		if (errno == 0 && end && end != place_name && *end == '\0' && pid > 0) game_id = (uint64_t)pid;
	}
	if (!game_id) {
		for (const unsigned char *p = (const unsigned char *)place_path; *p; p++) {
			game_id = game_id * 131u + *p;
		}
	}
	if (!game_id) game_id = lobby_id;
	pthread_mutex_lock(&st->engine_q_mu);
	for (size_t i = 0; i < st->engine_attach_count; i++) {
		size_t idx = (st->engine_attach_head + i) % HW_ARRAY_LEN(st->engine_attach_q);
		if (st->engine_attach_q[idx].lobby_id == lobby_id) {
			st->engine_attach_q[idx].lobby_id = 0;
		}
	}
	pthread_mutex_unlock(&st->engine_q_mu);
	pthread_mutex_lock(&st->engine_mu);
	if (!hw_lobby_orch_find(&st->orch, lobby_id)) {
		char lerr[128] = "";
		if (hw_lobby_orch_create_lobby(&st->orch, lobby_id, game_id, place_path, max_players, 0, NULL, lerr,
		                               sizeof(lerr)) != NULL) {
			(void)hw_lobby_orch_set_mutation_cb(&st->orch, lobby_id, engine_mutation_cb, st);
			pthread_cond_signal(&st->engine_cv);
		} else {
			HW_WARN("rcc", "engine lobby attach skipped for %s: %s", place_path, lerr[0] ? lerr : "error");
		}
	}
	pthread_mutex_unlock(&st->engine_mu);
}

static void engine_attach_room_async(rcc_rooms_state *st, uint64_t lobby_id, const char *place_path,
                                     const char *place_name, uint32_t max_players) {
	if (!st || !st->engine_ready || !lobby_id || !place_path || !place_path[0]) return;
	pthread_mutex_lock(&st->engine_q_mu);
	if (st->engine_attach_count < HW_ARRAY_LEN(st->engine_attach_q)) {
		size_t idx = (st->engine_attach_head + st->engine_attach_count) % HW_ARRAY_LEN(st->engine_attach_q);
		st->engine_attach_q[idx].lobby_id = lobby_id;
		st->engine_attach_q[idx].max_players = max_players;
		snprintf(st->engine_attach_q[idx].place_path, sizeof(st->engine_attach_q[idx].place_path), "%s", place_path);
		snprintf(st->engine_attach_q[idx].place_name, sizeof(st->engine_attach_q[idx].place_name), "%s",
		         place_name ? place_name : "");
		st->engine_attach_count++;
		pthread_cond_signal(&st->engine_cv);
	}
	pthread_mutex_unlock(&st->engine_q_mu);
}

static void engine_attach_room(rcc_rooms_state *st, uint64_t lobby_id, const char *place_path, const char *place_name,
                               uint32_t max_players) {
	engine_attach_room_sync(st, lobby_id, place_path, place_name, max_players);
}

typedef struct rcc_create_result {
	char room_id[33];
	char place_name[128];
	size_t join_instances;
	int place_cache_hit;
	int slab_warm_hit;
	rcc_presence_snap psnap;
} rcc_create_result;

// Lock-minimized room creation: path resolution, stat, CSPRNG, cold place parsing/baking, and
// cold slab/AOI allocation all run outside st->mu. Warm hits execute in one brief O(1) lock.
static void room_seed_default_spawn_locked(rcc_room *slot) {
	if (!slot || !slot->place_tpl || slot->place_tpl->has_spawn_location) return;
	if (!strcasestr(slot->place_name, "baseplate") && !strcasestr(slot->title, "baseplate") &&
	    !strcasestr(slot->place_name, "place")) {
		return;
	}
	float pos[3] = {0.0f, 0.5f, 0.0f};
	float zero[3] = {0.0f, 0.0f, 0.0f};
	uint32_t sid = room_alloc_dyn_locked(slot, RCC_TOOL_PART, 0, pos, zero, 0.0f, 0);
	if (!sid) return;
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (slot->dyn_parts[i].used && slot->dyn_parts[i].id == sid) {
			rcc_dyn_part *dp = &slot->dyn_parts[i];
			snprintf(dp->name, sizeof(dp->name), "SpawnLocation");
			snprintf(dp->class_name, sizeof(dp->class_name), "SpawnLocation");
			snprintf(dp->material, sizeof(dp->material), "Plastic");
			dp->size[0] = 12.0f;
			dp->size[1] = 1.0f;
			dp->size[2] = 12.0f;
			dp->rgb[0] = 163u;
			dp->rgb[1] = 162u;
			dp->rgb[2] = 165u;
			dp->anchored = 1u;
			dp->can_collide = 1u;
			dp->shape = 1u;
			dp->transparency = 0.0f;
			break;
		}
	}
}

static int create_room(rcc_rooms_state *st, const char *place_req, const char *title_req, size_t max_players,
                       int is_private, int64_t owner_account_id, hw_buf *json_out, rcc_create_result *res_out,
                       char *err, size_t err_cap) {
	if (res_out) memset(res_out, 0, sizeof(*res_out));
	if (!st->schema_loaded || !st->replay_loaded) {
		set_err(err, err_cap, "schema or template replay not loaded");
		return -1;
	}

	char resolved[PATH_MAX];
	if (hw_rcc_resolve_place_path(st->places_dir, place_req, resolved, sizeof(resolved), err, err_cap) != 0) {
		return -1;
	}
	struct stat sb;
	if (stat(resolved, &sb) != 0 || !S_ISREG(sb.st_mode)) {
		set_err(err, err_cap, "cannot stat place file");
		return -1;
	}

	uint8_t rnd[8];
	uint8_t code_rnd[16];
	if (hw_sys_random(rnd, sizeof(rnd)) != 0 || (is_private && hw_sys_random(code_rnd, sizeof(code_rnd)) != 0)) {
		set_err(err, err_cap, "CSPRNG failed");
		return -1;
	}

	if (max_players == 0) max_players = st->default_max_players ? st->default_max_players : HW_RCC_DEFAULT_MAX_PLAYERS;
	if (max_players > HW_RCC_MAX_PLAYERS) max_players = HW_RCC_MAX_PLAYERS;

	char room_id[33];
	hex_encode_lower(rnd, sizeof(rnd), room_id);
	char access_code[65] = "";
	if (is_private) hex_encode_lower(code_rnd, sizeof(code_rnd), access_code);
	char place_name[128];
	strip_place_ext(place_req, place_name, sizeof(place_name));
	char title[128];
	snprintf(title, sizeof(title), "%s", (title_req && title_req[0]) ? title_req : place_name);
	int64_t created_sec = state_now_sec(st);

	// Fast path: single short lock for warm place cache hit + warm slab pool pop + O(1) slot alloc.
	rcc_place_template *tpl = NULL;
	rcc_place_template *stale_free = NULL;
	rcc_warm_res wres;
	memset(&wres, 0, sizeof(wres));
	int have_wres = 0;
	int place_hit = 0;
	int slab_warm = 0;
	rcc_room *slot = NULL;
	rcc_presence_snap psnap = {0, 0, 0};

	pthread_mutex_lock(&st->mu);
	if (st->room_avail_bits[0] == 0 && st->room_avail_bits[1] == 0) {
		pthread_mutex_unlock(&st->mu);
		set_err(err, err_cap, "room limit reached");
		return -2;
	}
	tpl = place_cache_lookup_locked(st, resolved, &sb, &stale_free);
	if (tpl) place_hit = 1;
	have_wres = warm_pool_pop_locked(st, max_players, &wres);
	if (have_wres) slab_warm = 1;
	if (tpl && have_wres) {
		slot = room_slot_alloc_locked(st);
		if (slot) {
			slab_configure_window(&wres.slab, max_players);
			memset(slot, 0, sizeof(*slot));
			slot->used = 1;
			memcpy(slot->id, room_id, sizeof(slot->id));
			snprintf(slot->place_name, sizeof(slot->place_name), "%s", place_name);
			snprintf(slot->title, sizeof(slot->title), "%s", title);
			slot->is_private = is_private ? 1 : 0;
			slot->owner_account_id = owner_account_id;
			if (slot->is_private) memcpy(slot->access_code, access_code, sizeof(slot->access_code));
			slot->created_sec = created_sec;
			slot->empty_since_us = now_us(CLOCK_MONOTONIC);
			slot->ever_joined = 0;
			slot->max_players = max_players;
			slot->slab_capacity = wres.capacity_players;
			slot->slab = wres.slab;
			slot->aoi = wres.aoi;
			slot->next_jti = 1;
			slot->replay_min_jti = 1;
			slot->replay_max_word = 0;
			slot->place_tpl = tpl;
			slot->replicator = tpl->replicator;
			slot->join_instances = tpl->join_instances;
			slot->join_service_props = tpl->join_service_props;
			room_seed_default_spawn_locked(slot);
			room_console_push_locked(slot, 0u, "room %s created (place=%s maxPlayers=%zu)", slot->id, slot->place_name,
			                         slot->max_players);
			uint64_t lobby_id = ++st->engine_next_lobby_id;
			slot->lobby_id = lobby_id;
			if (json_out) {
				(void)room_append_json(json_out, slot, is_private);
				(void)hw_buf_append_u8(json_out, '\n');
			}
			psnap = presence_collect_locked(st, slot->place_name);
			pthread_mutex_unlock(&st->mu);
			place_free_list(stale_free);
			engine_attach_room_async(st, lobby_id, resolved, place_name, (uint32_t)max_players);
			if (res_out) {
				memcpy(res_out->room_id, room_id, sizeof(res_out->room_id));
				snprintf(res_out->place_name, sizeof(res_out->place_name), "%s", place_name);
				res_out->join_instances = tpl->join_instances;
				res_out->place_cache_hit = 1;
				res_out->slab_warm_hit = 1;
				res_out->psnap = psnap;
			}
			return 0;
		}
	}
	pthread_mutex_unlock(&st->mu);
	place_free_list(stale_free);
	stale_free = NULL;

	// Cold path: build missing parsed place and/or allocate slab+AOI completely outside st->mu.
	rcc_place_template *built_tpl = NULL;
	if (!tpl) {
		built_tpl = place_template_build(st, resolved, &sb, err, err_cap);
		if (!built_tpl) {
			if (have_wres) warm_res_free(&wres);
			return -1;
		}
	}
	if (!have_wres) {
		size_t alloc_cap = max_players;
		if (alloc_cap < st->default_max_players) alloc_cap = st->default_max_players;
		if (warm_res_alloc(&wres, alloc_cap) != 0) {
			if (built_tpl) place_template_free(built_tpl);
			if (tpl) {
				pthread_mutex_lock(&st->mu);
				place_cache_release_locked(st, tpl, &stale_free);
				pthread_mutex_unlock(&st->mu);
				place_free_list(stale_free);
			}
			set_err(err, err_cap, "oom");
			return -1;
		}
		have_wres = 1;
	}

	// Commit room under a single short lock acquisition.
	pthread_mutex_lock(&st->mu);
	if (built_tpl) {
		tpl = place_cache_insert_locked(st, built_tpl, &stale_free);
	}
	slot = room_slot_alloc_locked(st);
	if (!slot) {
		place_cache_release_locked(st, tpl, &stale_free);
		pthread_mutex_unlock(&st->mu);
		warm_res_free(&wres);
		place_free_list(stale_free);
		set_err(err, err_cap, "room limit reached");
		return -2;
	}

	slab_configure_window(&wres.slab, max_players);
	memset(slot, 0, sizeof(*slot));
	slot->used = 1;
	memcpy(slot->id, room_id, sizeof(slot->id));
	snprintf(slot->place_name, sizeof(slot->place_name), "%s", place_name);
	snprintf(slot->title, sizeof(slot->title), "%s", title);
	slot->is_private = is_private ? 1 : 0;
	slot->owner_account_id = owner_account_id;
	if (slot->is_private) memcpy(slot->access_code, access_code, sizeof(slot->access_code));
	slot->created_sec = created_sec;
	slot->empty_since_us = now_us(CLOCK_MONOTONIC);
	slot->ever_joined = 0;
	slot->max_players = max_players;
	slot->slab_capacity = wres.capacity_players;
	slot->slab = wres.slab;
	slot->aoi = wres.aoi;
	slot->next_jti = 1;
	slot->replay_min_jti = 1;
	slot->replay_max_word = 0;
	slot->place_tpl = tpl;
	slot->replicator = tpl->replicator;
	slot->join_instances = tpl->join_instances;
	slot->join_service_props = tpl->join_service_props;
	room_seed_default_spawn_locked(slot);
	room_console_push_locked(slot, 0u, "room %s created (place=%s maxPlayers=%zu)", slot->id, slot->place_name,
	                         slot->max_players);
	uint64_t lobby_id = ++st->engine_next_lobby_id;
	slot->lobby_id = lobby_id;
	if (json_out) {
		(void)room_append_json(json_out, slot, is_private);
		(void)hw_buf_append_u8(json_out, '\n');
	}
	psnap = presence_collect_locked(st, slot->place_name);
	size_t join_inst = slot->join_instances;
	pthread_mutex_unlock(&st->mu);

	engine_attach_room(st, lobby_id, resolved, place_name, (uint32_t)max_players);
	place_free_list(stale_free);
	if (res_out) {
		memcpy(res_out->room_id, room_id, sizeof(res_out->room_id));
		snprintf(res_out->place_name, sizeof(res_out->place_name), "%s", place_name);
		res_out->join_instances = join_inst;
		res_out->place_cache_hit = place_hit;
		res_out->slab_warm_hit = slab_warm;
		res_out->psnap = psnap;
	}
	return 0;
}

// ---- HTTP route dispatcher --------------------------------------------------------------------

static int lookup_caller_session(const rcc_rooms_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                                 char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	if (!st->pg) return 0;
	hw_roblox_session_lookup_fn lookup = hw_roblox_account_session_lookup();
	return lookup ? lookup(req, st->pg, out, err, err_cap) : 0;
}

static int handle_list_rooms(rcc_rooms_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char place_filter[128] = "";
	char place_norm[128] = "";
	int have_place = req->query && query_get_param(req->query, "place", place_filter, sizeof(place_filter)) == 0 &&
	                 place_filter[0] != '\0';
	if (have_place) strip_place_ext(place_filter, place_norm, sizeof(place_norm));

	char excl_s[16] = "";
	int exclude_full = req->query && query_get_param(req->query, "excludeFullGames", excl_s, sizeof(excl_s)) == 0 &&
	                   (strcasecmp(excl_s, "true") == 0 || strcmp(excl_s, "1") == 0);

	char sort_s[16] = "";
	int sort_asc = req->query && query_get_param(req->query, "sortOrder", sort_s, sizeof(sort_s)) == 0 &&
	               strcasecmp(sort_s, "Asc") == 0;

	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;

	hw_buf out = {0};
	if (json_append(&out, "{\"rooms\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	pthread_mutex_lock(&st->mu);
	const rcc_room *matched[HW_RCC_MAX_ROOMS];
	size_t mcount = 0;
	for (size_t i = 0; i < st->max_rooms; i++) {
		const rcc_room *r = &st->rooms[i];
		if (!r->used) continue;
		if (r->is_private && (!authed || (!caller.is_admin && caller.account_id != r->owner_account_id))) continue;
		if (have_place && strcasecmp(r->place_name, place_norm) != 0) continue;
		if (exclude_full && r->active_players >= r->max_players) continue;
		matched[mcount++] = r;
	}

	// Insertion sort by active_players (tie-break by created_sec).
	for (size_t i = 1; i < mcount; i++) {
		const rcc_room *key = matched[i];
		size_t j = i;
		while (j > 0) {
			const rcc_room *prev = matched[j - 1];
			int swap = 0;
			if (sort_asc) {
				swap = (prev->active_players > key->active_players) ||
				       (prev->active_players == key->active_players && prev->created_sec > key->created_sec);
			} else {
				swap = (prev->active_players < key->active_players) ||
				       (prev->active_players == key->active_players && prev->created_sec < key->created_sec);
			}
			if (!swap) break;
			matched[j] = prev;
			j--;
		}
		matched[j] = key;
	}

	for (size_t i = 0; i < mcount; i++) {
		if (i > 0 && hw_buf_append_u8(&out, ',') != 0) {
			pthread_mutex_unlock(&st->mu);
			hw_buf_free(&out);
			return -1;
		}
		int is_owner = authed && (caller.is_admin || caller.account_id == matched[i]->owner_account_id);
		if (room_append_json(&out, matched[i], is_owner) != 0) {
			pthread_mutex_unlock(&st->mu);
			hw_buf_free(&out);
			return -1;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (json_append(&out, "]}\n") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static float clamp_f32(double v, float lo, float hi, float fallback);

static int handle_create_room(rcc_rooms_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (!req->body || req->body_len == 0 || req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid request body\"}\n");
		return 1;
	}
	char place_req[128] = "";
	char title_req[128] = "";
	if (j_object_get_str((const char *)req->body, req->body_len, "place", place_req, sizeof(place_req)) != 0 ||
	    !place_req[0]) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing place\"}\n");
		return 1;
	}
	(void)j_object_get_str((const char *)req->body, req->body_len, "title", title_req, sizeof(title_req));

	int is_private = 0;
	(void)j_object_get_bool((const char *)req->body, req->body_len, "isPrivate", &is_private);

	int64_t req_max = (int64_t)(st->default_max_players ? st->default_max_players : HW_RCC_DEFAULT_MAX_PLAYERS);
	(void)j_object_get_i64((const char *)req->body, req->body_len, "maxPlayers", &req_max);
	if (req_max < 1) req_max = 1;
	if (req_max > HW_RCC_MAX_PLAYERS) req_max = HW_RCC_MAX_PLAYERS;

	int64_t owner_id = 0;
	if (is_private) {
		hw_roblox_account_session acct;
		char serr[128] = "";
		int sret = lookup_caller_session(st, req, &acct, serr, sizeof(serr));
		if (sret < 0) {
			HW_WARN("rcc", "session lookup failed on private room create: %s", serr[0] ? serr : "error");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session lookup failed\"}\n");
			return 1;
		}
		if (sret == 0 || acct.is_guest) {
			hw_app_http_resp_set_json(
			    resp, 403,
			    "{\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
			    "\"message\":\"Claim your Guest account by signing up to create private servers "
			    "or upload places.\"}\n");
			return 1;
		}
		owner_id = acct.account_id;
	}

	char err[128] = "";
	hw_buf out = {0};
	rcc_create_result cres;
	int rc = create_room(st, place_req, title_req, (size_t)req_max, is_private, owner_id, &out, &cres, err,
	                     sizeof(err));
	if (rc != 0) {
		hw_buf_free(&out);
		hw_buf eb = {0};
		(void)json_append(&eb, "{\"error\":");
		(void)json_append_escaped(&eb, err[0] ? err : "failed to create room");
		(void)json_append(&eb, "}\n");
		resp->status = (rc == -2) ? 503 : 400;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&eb), hw_buf_avail(&eb));
		hw_buf_free(&eb);
		return 1;
	}
	// Optional Play Here custom spawn position & yaw.
	{
		float sp_pos[3] = {0.0f, 5.0f, 0.0f};
		int has_sp = 0;
		const char *body = (const char *)req->body;
		size_t blen = req->body_len;
		jcur c = {body, body + blen};
		if (j_expect(&c, '{') == 0) {
			j_ws(&c);
			while (c.p < c.end && *c.p != '}') {
				char key[64];
				if (j_parse_str(&c, key, sizeof(key)) != 0 || j_expect(&c, ':') != 0) break;
				if (strcmp(key, "spawnPos") == 0) {
					if (j_expect(&c, '[') == 0) {
						int ok = 1;
						for (int k = 0; k < 3; k++) {
							j_ws(&c);
							char nb[40];
							size_t n = 0;
							while (c.p + n < c.end && n + 1 < sizeof(nb) && strchr("+-0123456789.eE", c.p[n]) != NULL) {
								nb[n] = c.p[n];
								n++;
							}
							if (n == 0) {
								ok = 0;
								break;
							}
							nb[n] = '\0';
							char *endp = NULL;
							double v = strtod(nb, &endp);
							if (endp != nb + n || !isfinite(v)) {
								ok = 0;
								break;
							}
							c.p += n;
							sp_pos[k] = (float)v;
							if (k < 2 && j_expect(&c, ',') != 0) {
								ok = 0;
								break;
							}
						}
						if (ok && j_expect(&c, ']') == 0) has_sp = 1;
					}
					break;
				}
				if (j_skip_value(&c, 0) != 0) break;
				j_ws(&c);
				if (c.p < c.end && *c.p == ',') {
					c.p++;
					continue;
				}
				break;
			}
		}
		double sp_yaw = 0.0;
		int has_yaw = j_object_get_f64(body, blen, "spawnYaw", &sp_yaw) == 0 && isfinite(sp_yaw);
		if (has_sp) {
			sp_pos[0] = clamp_f32((double)sp_pos[0], -2048.0f, 2048.0f, 0.0f);
			sp_pos[1] = clamp_f32((double)sp_pos[1], -512.0f, 2048.0f, 5.0f);
			sp_pos[2] = clamp_f32((double)sp_pos[2], -2048.0f, 2048.0f, 0.0f);
			pthread_mutex_lock(&st->mu);
			rcc_room *nr = find_room_locked(st, cres.room_id);
			if (nr) {
				nr->has_custom_spawn = 1u;
				memcpy(nr->custom_spawn_pos, sp_pos, sizeof(nr->custom_spawn_pos));
				nr->custom_spawn_yaw = has_yaw ? (float)sp_yaw : 0.0f;
			}
			pthread_mutex_unlock(&st->mu);
		}
	}
	presence_enqueue(st, cres.psnap);

	add_hdr(resp, cres.place_cache_hit ? "X-RCC-Place-Cache: hit" : "X-RCC-Place-Cache: miss");
	add_hdr(resp, cres.slab_warm_hit ? "X-RCC-Slab-Pool: warm" : "X-RCC-Slab-Pool: cold");
	resp->status = 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static const char *rcc_tool_kind_name(uint8_t kind);

static float safe_json_f32(float v) {
	return isfinite(v) ? v : 0.0f;
}

static float clamp_f32(double v, float lo, float hi, float fallback) {
	if (!isfinite(v)) return fallback;
	if (v < (double)lo) return lo;
	if (v > (double)hi) return hi;
	return (float)v;
}

static uint8_t clamp_u8_i64(int64_t v) {
	if (v < 0) return 0u;
	if (v > 255) return 255u;
	return (uint8_t)v;
}

static void sanitize_part_name(const char *in, char out[64]) {
	size_t n = 0;
	if (in) {
		for (const unsigned char *p = (const unsigned char *)in; *p && n < 63u; p++) {
			unsigned char c = *p;
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
			    c == '-' || c == '.') {
				out[n++] = (char)c;
			}
		}
	}
	while (n > 0 && out[n - 1] == ' ') n--;
	if (n == 0) {
		memcpy(out, "Part", 5u);
		return;
	}
	out[n] = '\0';
}

static int room_append_detail_json(const rcc_rooms_state *st, hw_buf *b, const rcc_room *r, int include_secret) {
	char tmp[256];
	if (json_append(b, "{\"id\":") != 0 || json_append_escaped(b, r->id) != 0) return -1;
	if (json_append(b, ",\"place\":") != 0 || json_append_escaped(b, r->place_name) != 0) return -1;
	if (json_append(b, ",\"title\":") != 0 || json_append_escaped(b, r->title) != 0) return -1;
	snprintf(tmp, sizeof(tmp), ",\"state\":\"%s\",\"playerCount\":%zu,\"maxPlayers\":%zu,\"isPrivate\":%s",
	         room_state_str(r), r->active_players, r->max_players, r->is_private ? "true" : "false");
	if (json_append(b, tmp) != 0) return -1;
	if (r->owner_account_id != 0) {
		snprintf(tmp, sizeof(tmp), ",\"ownerAccountId\":%lld", (long long)r->owner_account_id);
		if (json_append(b, tmp) != 0) return -1;
	}
	if (r->is_private && include_secret && r->access_code[0]) {
		if (json_append(b, ",\"accessCode\":") != 0 || json_append_escaped(b, r->access_code) != 0) return -1;
		snprintf(tmp, sizeof(tmp), ",\"inviteUrl\":\"/rcc/rooms/%s/join?accessCode=%s\"", r->id, r->access_code);
		if (json_append(b, tmp) != 0) return -1;
	}
	if (json_append(b, ",\"players\":[") != 0) return -1;
	uint64_t now_m = now_us(CLOCK_MONOTONIC);
	int first = 1;
	for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				const rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				char uname[64];
				char dname[64];
				char host[128];
				snprintf(uname, sizeof(uname), "Guest %u", (unsigned)(s->id ? s->id : s->player_slot));
				if (st && s->account_id != 0) {
					(void)player_cache_get_locked(st, s->account_id, uname, dname, host);
				}
				const char *tname = rcc_tool_kind_name(s->equipped_tool_kind);
				int moving = (s->last_move_us > 0 && now_m >= s->last_move_us && (now_m - s->last_move_us) < 250000ULL)
				                 ? 1
				                 : 0;
				int forcefield = (s->has_forcefield && now_m < s->forcefield_until_us) ? 1 : 0;
				int sword_swing = (now_m < s->sword_swing_until_us) ? 1 : 0;
				if (!first && hw_buf_append_u8(b, ',') != 0) return -1;
				snprintf(tmp, sizeof(tmp), "{\"userId\":%lld,\"username\":", (long long)s->account_id);
				if (json_append(b, tmp) != 0 || json_append_escaped(b, uname) != 0) return -1;
				snprintf(tmp, sizeof(tmp),
				         ",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"yaw\":%.4f,\"walkPhase\":%.4f,"
				         "\"moving\":%s,\"forceField\":%s,\"swordSwing\":%s,\"health\":%.2f,\"equippedTool\":",
				         (double)safe_json_f32(s->last_pos[0]), (double)safe_json_f32(s->last_pos[1]),
				         (double)safe_json_f32(s->last_pos[2]), (double)safe_json_f32(s->last_yaw),
				         (double)safe_json_f32(s->walk_phase), moving ? "true" : "false", forcefield ? "true" : "false",
				         sword_swing ? "true" : "false", (double)safe_json_f32(s->health));
				if (json_append(b, tmp) != 0 || json_append_escaped(b, tname) != 0) return -1;
				if (hw_buf_append_u8(b, '}') != 0) return -1;
				first = 0;
			}
		}
	}
	if (json_append(b, "],\"dynParts\":[") != 0) return -1;
	first = 1;
	for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
		const rcc_dyn_part *dp = &r->dyn_parts[di];
		if (!dp->used) continue;
		const char *pname = dp->name[0] ? dp->name : "ToolPart";
		if (!first && hw_buf_append_u8(b, ',') != 0) return -1;
		snprintf(tmp, sizeof(tmp), "{\"id\":%u,\"name\":", dp->id);
		if (json_append(b, tmp) != 0 || json_append_escaped(b, pname) != 0) return -1;
		const char *pmat = dp->material[0] ? dp->material : "Plastic";
		const char *pcls = dp->class_name[0] ? dp->class_name : "Part";
		snprintf(tmp, sizeof(tmp),
		         ",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"sx\":%.3f,\"sy\":%.3f,\"sz\":%.3f,\"yaw\":%.3f,"
		         "\"transparency\":%.3f,\"rgb\":[%u,%u,%u],\"anchored\":%s,\"shape\":%u,\"canCollide\":%s,"
		         "\"className\":",
		         (double)safe_json_f32(dp->pos[0]), (double)safe_json_f32(dp->pos[1]),
		         (double)safe_json_f32(dp->pos[2]), (double)safe_json_f32(dp->size[0]),
		         (double)safe_json_f32(dp->size[1]), (double)safe_json_f32(dp->size[2]), (double)safe_json_f32(dp->yaw),
		         (double)safe_json_f32(dp->transparency), (unsigned)dp->rgb[0], (unsigned)dp->rgb[1],
		         (unsigned)dp->rgb[2], dp->anchored ? "true" : "false", (unsigned)dp->shape,
		         dp->can_collide ? "true" : "false");
		if (json_append(b, tmp) != 0 || json_append_escaped(b, pcls) != 0 || json_append(b, ",\"material\":") != 0 ||
		    json_append_escaped(b, pmat) != 0 || hw_buf_append_u8(b, '}') != 0)
			return -1;
		first = 0;
	}
	snprintf(tmp, sizeof(tmp),
	         "],\"paused\":%s,\"tick\":%u,\"join\":\"/rcc/rooms/%s/join\",\"ws\":\"/rcc/rooms/%s/ws\"}",
	         r->paused ? "true" : "false", r->tick, r->id, r->id);
	return json_append(b, tmp);
}

static int req_extract_access_code(const hw_app_http_req *req, int allow_body, char *out, size_t cap);
static int room_private_access_ok_locked(const rcc_room *r, int authed, const hw_roblox_account_session *caller,
                                         int have_code, const char *code);

static void room_clear_instance_meta_locked(rcc_room *r, uint32_t net_id) {
	if (!r || net_id == 0u) return;
	if (r->tags) {
		for (size_t i = 0; i < RCC_MAX_TAGS; i++) {
			if (r->tags[i].used && r->tags[i].net_id == net_id) r->tags[i].used = 0u;
		}
	}
	if (r->attrs) {
		for (size_t i = 0; i < RCC_MAX_ATTRS; i++) {
			if (r->attrs[i].used && r->attrs[i].net_id == net_id) r->attrs[i].used = 0u;
		}
	}
}

static int handle_get_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                           hw_app_http_resp *resp) {
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;

	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 0, qcode, sizeof(qcode));

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	int is_owner = authed && (caller.is_admin || caller.account_id == r->owner_account_id);
	hw_buf out = {0};
	(void)room_append_detail_json(st, &out, r, is_owner);
	(void)hw_buf_append_u8(&out, '\n');
	pthread_mutex_unlock(&st->mu);

	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_spawn_part(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                             hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid request body\"}\n");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char raw_name[64] = "";
	char part_name[64];
	char raw_class[32] = "";
	char class_name[32] = "Part";
	if (body && body_len > 0) {
		(void)j_object_get_str(body, body_len, "name", raw_name, sizeof(raw_name));
		(void)j_object_get_str(body, body_len, "className", raw_class, sizeof(raw_class));
	}
	sanitize_part_name(raw_name, part_name);
	if (raw_class[0]) {
		char tmp_cls[64];
		sanitize_part_name(raw_class, tmp_cls);
		snprintf(class_name, sizeof(class_name), "%.31s", tmp_cls);
	}

	double dx = 0.0, dy = 8.0, dz = 0.0, dyaw = 0.0, dtrans = 0.0;
	double dsx = 4.0, dsy = 1.0, dsz = 2.0;
	int64_t ir = 163, ig = 162, ib = 165;
	int64_t ishape = 1;
	int b_anchored = 1;
	int b_can_collide = 1;
	int b_near_player = 0;
	char material[32] = "Plastic";
	if (body && body_len > 0) {
		(void)j_object_get_f64(body, body_len, "x", &dx);
		(void)j_object_get_f64(body, body_len, "y", &dy);
		(void)j_object_get_f64(body, body_len, "z", &dz);
		(void)j_object_get_f64(body, body_len, "yaw", &dyaw);
		(void)j_object_get_f64(body, body_len, "sx", &dsx);
		(void)j_object_get_f64(body, body_len, "sy", &dsy);
		(void)j_object_get_f64(body, body_len, "sz", &dsz);
		(void)j_object_get_f64(body, body_len, "transparency", &dtrans);
		(void)j_object_get_i64(body, body_len, "r", &ir);
		(void)j_object_get_i64(body, body_len, "g", &ig);
		(void)j_object_get_i64(body, body_len, "b", &ib);
		(void)j_object_get_i64(body, body_len, "shape", &ishape);
		(void)j_object_get_bool(body, body_len, "anchored", &b_anchored);
		(void)j_object_get_bool(body, body_len, "canCollide", &b_can_collide);
		(void)j_object_get_bool(body, body_len, "nearPlayer", &b_near_player);
		(void)j_object_get_str(body, body_len, "material", material, sizeof(material));
	}
	if (!material[0]) snprintf(material, sizeof(material), "Plastic");

	uint8_t shape = (ishape < 0) ? 0u : (ishape > 5) ? 5u : (uint8_t)ishape;
	uint8_t anchored = b_anchored ? 1u : 0u;
	uint8_t can_collide = b_can_collide ? 1u : 0u;
	float yaw = isfinite(dyaw) ? (float)dyaw : 0.0f;
	float transparency = clamp_f32(dtrans, 0.0f, 1.0f, 0.0f);
	float pos[3] = {
	    clamp_f32(dx, -2048.0f, 2048.0f, 0.0f),
	    clamp_f32(dy, -512.0f, 2048.0f, 8.0f),
	    clamp_f32(dz, -2048.0f, 2048.0f, 0.0f),
	};
	float sz[3] = {
	    clamp_f32(dsx, 0.1f, 256.0f, 4.0f),
	    clamp_f32(dsy, 0.1f, 256.0f, 1.0f),
	    clamp_f32(dsz, 0.1f, 256.0f, 2.0f),
	};
	uint8_t rgb[3] = {clamp_u8_i64(ir), clamp_u8_i64(ig), clamp_u8_i64(ib)};
	float zero[3] = {0.0f, 0.0f, 0.0f};

	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 1, qcode, sizeof(qcode));

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	if (b_near_player) {
		int found = 0;
		for (uint32_t ci = 0; ci < r->slab.max_chunks && !found; ci++) {
			if (!r->slab.chunks[ci]) continue;
			for (uint32_t bi = 0; bi < 64u; bi++) {
				if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
					const rcc_session *s = &r->slab.chunks[ci][bi];
					if (!s->ws) continue;
					float base_p[3];
					if (s->has_pos) {
						memcpy(base_p, s->last_pos, sizeof(base_p));
					} else {
						room_spawn_base(r, base_p);
					}
					float pyaw = isfinite(s->last_yaw) ? s->last_yaw : 0.0f;
					float fx = -sinf(pyaw);
					float fz = -cosf(pyaw);
					pos[0] = clamp_f32((double)base_p[0] + (double)fx * 8.0, -2048.0f, 2048.0f, 0.0f);
					pos[1] = clamp_f32((double)base_p[1], -512.0f, 2048.0f, 8.0f);
					pos[2] = clamp_f32((double)base_p[2] + (double)fz * 8.0, -2048.0f, 2048.0f, 0.0f);
					found = 1;
					break;
				}
			}
		}
	}
	uint32_t id = room_alloc_dyn_locked(r, RCC_TOOL_PART, 0u, pos, zero, yaw, 0u);
	if (!id) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 507, "{\"error\":\"dyn_parts full\"}\n");
		return 1;
	}
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (r->dyn_parts[i].used && r->dyn_parts[i].id == id) {
			snprintf(r->dyn_parts[i].name, sizeof(r->dyn_parts[i].name), "%s", part_name);
			snprintf(r->dyn_parts[i].class_name, sizeof(r->dyn_parts[i].class_name), "%s", class_name);
			memcpy(r->dyn_parts[i].size, sz, sizeof(sz));
			memcpy(r->dyn_parts[i].rgb, rgb, sizeof(rgb));
			r->dyn_parts[i].yaw = yaw;
			r->dyn_parts[i].transparency = transparency;
			snprintf(r->dyn_parts[i].material, sizeof(r->dyn_parts[i].material), "%s", material);
			r->dyn_parts[i].shape = shape;
			r->dyn_parts[i].anchored = anchored;
			r->dyn_parts[i].can_collide = can_collide;
			break;
		}
	}
	pthread_mutex_unlock(&st->mu);

	hw_buf pkt = {0};
	if (build_dyn_part_spawn_named(st, id, shape, pos, NULL, yaw, sz, rgb, anchored, can_collide, transparency, NULL,
	                               NULL, part_name, class_name, material, &pkt) > 0) {
		room_bcast_bulk(st, r, &pkt);
	}
	hw_buf_free(&pkt);

	hw_buf out = {0};
	char head[64];
	snprintf(head, sizeof(head), "{\"ok\":true,\"id\":%u,\"name\":", id);
	(void)json_append(&out, head);
	(void)json_append_escaped(&out, part_name);
	(void)json_append(&out, "}\n");
	resp->status = 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int parse_part_id_u32(const char *s, uint32_t *out) {
	if (!s || !*s) return -1;
	char *endp = NULL;
	unsigned long v = strtoul(s, &endp, 10);
	if (!endp || *endp != '\0' || v == 0ul || v > 0xfffffffful) return -1;
	*out = (uint32_t)v;
	return 0;
}

static int handle_update_part(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id, uint32_t part_id,
                              hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid request body\"}\n");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char raw_name[64] = "";
	int has_name = body && body_len > 0 && j_object_get_str(body, body_len, "name", raw_name, sizeof(raw_name)) == 0;
	double dx = 0.0, dy = 0.0, dz = 0.0, dyaw = 0.0;
	int has_x = body && body_len > 0 && j_object_get_f64(body, body_len, "x", &dx) == 0;
	int has_y = body && body_len > 0 && j_object_get_f64(body, body_len, "y", &dy) == 0;
	int has_z = body && body_len > 0 && j_object_get_f64(body, body_len, "z", &dz) == 0;
	int has_yaw = body && body_len > 0 && j_object_get_f64(body, body_len, "yaw", &dyaw) == 0;
	double dsx = 0.0, dsy = 0.0, dsz = 0.0;
	int has_sx = body && body_len > 0 && j_object_get_f64(body, body_len, "sx", &dsx) == 0;
	int has_sy = body && body_len > 0 && j_object_get_f64(body, body_len, "sy", &dsy) == 0;
	int has_sz = body && body_len > 0 && j_object_get_f64(body, body_len, "sz", &dsz) == 0;
	int64_t ir = 0, ig = 0, ib = 0;
	int has_r = body && body_len > 0 && j_object_get_i64(body, body_len, "r", &ir) == 0;
	int has_g = body && body_len > 0 && j_object_get_i64(body, body_len, "g", &ig) == 0;
	int has_b = body && body_len > 0 && j_object_get_i64(body, body_len, "b", &ib) == 0;
	int b_anch = 1, b_col = 1;
	int has_anch = body && body_len > 0 && j_object_get_bool(body, body_len, "anchored", &b_anch) == 0;
	int has_col = body && body_len > 0 && j_object_get_bool(body, body_len, "canCollide", &b_col) == 0;
	double dtrans = 0.0;
	int has_trans = body && body_len > 0 && j_object_get_f64(body, body_len, "transparency", &dtrans) == 0;
	int64_t ishape = 1;
	int has_shape = body && body_len > 0 && j_object_get_i64(body, body_len, "shape", &ishape) == 0;
	char raw_class[32] = "";
	int has_class =
	    body && body_len > 0 && j_object_get_str(body, body_len, "className", raw_class, sizeof(raw_class)) == 0;
	char raw_mat[32] = "";
	int has_mat = body && body_len > 0 && j_object_get_str(body, body_len, "material", raw_mat, sizeof(raw_mat)) == 0;

	int upd_cf = has_x || has_y || has_z || has_yaw;
	int upd_sz = has_sx || has_sy || has_sz;
	int upd_rgb = has_r || has_g || has_b;
	int upd_anch = has_anch;
	int upd_col = has_col;
	int upd_trans = has_trans;
	int upd_name = has_name;

	float pos[3] = {0.0f, 0.0f, 0.0f};
	float yaw = 0.0f;
	float sz[3] = {4.0f, 1.0f, 2.0f};
	uint8_t rgb[3] = {163u, 162u, 165u};
	uint8_t anchored = 1u;
	uint8_t can_collide = 1u;
	uint8_t shape = 1u;
	float transparency = 0.0f;
	char part_name[64] = "";
	char class_name[32] = "";
	char material[32] = "";

	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 1, qcode, sizeof(qcode));

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	rcc_dyn_part *dp = NULL;
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (r->dyn_parts[i].used && r->dyn_parts[i].id == part_id) {
			dp = &r->dyn_parts[i];
			break;
		}
	}
	if (!dp) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such part\"}\n");
		return 1;
	}
	if (has_name) {
		sanitize_part_name(raw_name, dp->name);
	}
	if (has_class && raw_class[0]) {
		char tmp_cls[64];
		sanitize_part_name(raw_class, tmp_cls);
		snprintf(dp->class_name, sizeof(dp->class_name), "%.31s", tmp_cls);
	}
	if (has_x) dp->pos[0] = clamp_f32(dx, -2048.0f, 2048.0f, dp->pos[0]);
	if (has_y) dp->pos[1] = clamp_f32(dy, -512.0f, 2048.0f, dp->pos[1]);
	if (has_z) dp->pos[2] = clamp_f32(dz, -2048.0f, 2048.0f, dp->pos[2]);
	if (has_yaw && isfinite(dyaw)) dp->yaw = (float)dyaw;
	if (has_sx) dp->size[0] = clamp_f32(dsx, 0.1f, 256.0f, dp->size[0]);
	if (has_sy) dp->size[1] = clamp_f32(dsy, 0.1f, 256.0f, dp->size[1]);
	if (has_sz) dp->size[2] = clamp_f32(dsz, 0.1f, 256.0f, dp->size[2]);
	if (has_r) dp->rgb[0] = clamp_u8_i64(ir);
	if (has_g) dp->rgb[1] = clamp_u8_i64(ig);
	if (has_b) dp->rgb[2] = clamp_u8_i64(ib);
	if (has_anch) dp->anchored = b_anch ? 1u : 0u;
	if (has_col) dp->can_collide = b_col ? 1u : 0u;
	if (has_trans) dp->transparency = clamp_f32(dtrans, 0.0f, 1.0f, dp->transparency);
	if (has_shape) dp->shape = (ishape < 0) ? 0u : (ishape > 5) ? 5u : (uint8_t)ishape;
	if (has_mat && raw_mat[0]) snprintf(dp->material, sizeof(dp->material), "%s", raw_mat);

	memcpy(pos, dp->pos, sizeof(pos));
	yaw = dp->yaw;
	memcpy(sz, dp->size, sizeof(sz));
	memcpy(rgb, dp->rgb, sizeof(rgb));
	anchored = dp->anchored;
	can_collide = dp->can_collide;
	shape = dp->shape;
	transparency = dp->transparency;
	snprintf(part_name, sizeof(part_name), "%s", dp->name);
	snprintf(class_name, sizeof(class_name), "%s", dp->class_name);
	snprintf(material, sizeof(material), "%s", dp->material);
	pthread_mutex_unlock(&st->mu);

	hw_buf pkt = {0};
	if (build_dyn_part_props_update(st, part_id, upd_cf, pos, yaw, upd_sz, sz, upd_rgb, rgb, upd_anch, anchored,
	                                upd_col, can_collide, upd_trans, transparency, upd_name, part_name, class_name,
	                                has_mat, material, has_shape, shape, &pkt) > 0) {
		room_bcast_bulk(st, r, &pkt);
	}
	hw_buf_free(&pkt);

	char out[64];
	snprintf(out, sizeof(out), "{\"ok\":true,\"id\":%u}\n", part_id);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_delete_part(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id, uint32_t part_id,
                              hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 1, qcode, sizeof(qcode));

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	int found = 0;
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (r->dyn_parts[i].used && r->dyn_parts[i].id == part_id) {
			r->dyn_parts[i].used = 0;
			room_clear_instance_meta_locked(r, part_id);
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (!found) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such part\"}\n");
		return 1;
	}
	hw_buf pkt = {0};
	if (build_dyn_part_destroy(part_id, &pkt) > 0) {
		room_bcast_bulk(st, r, &pkt);
	}
	hw_buf_free(&pkt);

	char out[64];
	snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%u}\n", part_id);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int parse_terrain_blocks(const char *body, size_t body_len, rcc_dyn_part *out_parts, size_t max_parts,
                                size_t *out_count) {
	if (out_count) *out_count = 0;
	if (!body || body_len == 0 || !out_parts || max_parts == 0) return -1;
	jcur c = {body, body + body_len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return 0;
	size_t count = 0;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0 || j_expect(&c, ':') != 0) return -1;
		if (strcmp(key, "blocks") == 0) {
			if (j_expect(&c, '[') != 0) return -1;
			j_ws(&c);
			if (c.p < c.end && *c.p == ']') {
				if (out_count) *out_count = 0;
				return 0;
			}
			for (;;) {
				j_ws(&c);
				const char *obj_start = c.p;
				if (j_skip_object(&c, 0) != 0) return -1;
				size_t obj_len = (size_t)(c.p - obj_start);
				if (count < max_parts) {
					double dx = 0.0, dy = 0.0, dz = 0.0;
					double dsx = 4.0, dsy = 4.0, dsz = 4.0;
					double dtrans = 0.0;
					int64_t ir = 91, ig = 148, ib = 84;
					int b_col = 1;
					char mat[32] = "Grass";
					(void)j_object_get_f64(obj_start, obj_len, "x", &dx);
					(void)j_object_get_f64(obj_start, obj_len, "y", &dy);
					(void)j_object_get_f64(obj_start, obj_len, "z", &dz);
					(void)j_object_get_f64(obj_start, obj_len, "sx", &dsx);
					(void)j_object_get_f64(obj_start, obj_len, "sy", &dsy);
					(void)j_object_get_f64(obj_start, obj_len, "sz", &dsz);
					(void)j_object_get_f64(obj_start, obj_len, "transparency", &dtrans);
					(void)j_object_get_i64(obj_start, obj_len, "r", &ir);
					(void)j_object_get_i64(obj_start, obj_len, "g", &ig);
					(void)j_object_get_i64(obj_start, obj_len, "b", &ib);
					(void)j_object_get_bool(obj_start, obj_len, "canCollide", &b_col);
					(void)j_object_get_str(obj_start, obj_len, "material", mat, sizeof(mat));
					rcc_dyn_part *dp = &out_parts[count];
					memset(dp, 0, sizeof(*dp));
					dp->used = 1;
					dp->id = 0x70000000u + (uint32_t)count;
					dp->kind = RCC_TOOL_PART;
					snprintf(dp->name, sizeof(dp->name), "TerrainBlock");
					dp->pos[0] = clamp_f32(dx, -2048.0f, 2048.0f, 0.0f);
					dp->pos[1] = clamp_f32(dy, -512.0f, 2048.0f, 0.0f);
					dp->pos[2] = clamp_f32(dz, -2048.0f, 2048.0f, 0.0f);
					dp->size[0] = clamp_f32(dsx, 0.1f, 256.0f, 4.0f);
					dp->size[1] = clamp_f32(dsy, 0.1f, 256.0f, 4.0f);
					dp->size[2] = clamp_f32(dsz, 0.1f, 256.0f, 4.0f);
					dp->transparency = clamp_f32(dtrans, 0.0f, 1.0f, 0.0f);
					snprintf(dp->material, sizeof(dp->material), "%s", mat[0] ? mat : "Grass");
					dp->rgb[0] = clamp_u8_i64(ir);
					dp->rgb[1] = clamp_u8_i64(ig);
					dp->rgb[2] = clamp_u8_i64(ib);
					dp->shape = 1u;
					dp->anchored = 1u;
					dp->can_collide = b_col ? 1u : 0u;
					dp->exp_us = UINT64_MAX;
					count++;
				}
				j_ws(&c);
				if (c.p < c.end && *c.p == ',') {
					c.p++;
					continue;
				}
				if (j_expect(&c, ']') != 0) return -1;
				break;
			}
			if (out_count) *out_count = count;
			return 0;
		}
		if (j_skip_value(&c, 0) != 0) return -1;
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

static int handle_put_terrain(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                              hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (!req->body || req->body_len == 0 || req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid request body\"}\n");
		return 1;
	}
	rcc_dyn_part *parsed = calloc(RCC_TERRAIN_PARTS_MAX, sizeof(*parsed));
	if (!parsed) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"oom\"}\n");
		return 1;
	}
	size_t count = 0;
	if (parse_terrain_blocks((const char *)req->body, req->body_len, parsed, RCC_TERRAIN_PARTS_MAX, &count) != 0) {
		free(parsed);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid terrain blocks\"}\n");
		return 1;
	}

	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 1, qcode, sizeof(qcode));

	uint32_t *old_ids = calloc(RCC_TERRAIN_PARTS_MAX, sizeof(*old_ids));
	size_t old_count = 0;

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		free(old_ids);
		free(parsed);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	if (!r->terrain_parts) {
		r->terrain_parts = calloc(RCC_TERRAIN_PARTS_MAX, sizeof(rcc_dyn_part));
		if (!r->terrain_parts) {
			pthread_mutex_unlock(&st->mu);
			free(old_ids);
			free(parsed);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"oom\"}\n");
			return 1;
		}
	} else {
		for (size_t i = 0; i < RCC_TERRAIN_PARTS_MAX; i++) {
			if (r->terrain_parts[i].used && old_ids) {
				old_ids[old_count++] = r->terrain_parts[i].id;
			}
		}
	}
	memset(r->terrain_parts, 0, RCC_TERRAIN_PARTS_MAX * sizeof(rcc_dyn_part));
	if (count > 0) {
		memcpy(r->terrain_parts, parsed, count * sizeof(rcc_dyn_part));
	}
	int has_sessions = r->active_players > 0;
	pthread_mutex_unlock(&st->mu);

	if (has_sessions && old_ids && old_count > 0) {
		hw_buf del_pkt = {0};
		if (build_dyn_parts_batch_destroy(old_ids, old_count, &del_pkt) > 0) {
			room_bcast_bulk(st, r, &del_pkt);
		}
		hw_buf_free(&del_pkt);
	}
	free(old_ids);

	if (has_sessions && count > 0) {
		send_or_bcast_dyn_parts_chunked(st, r, NULL, parsed, count);
	}
	free(parsed);

	char out[64];
	snprintf(out, sizeof(out), "{\"ok\":true,\"count\":%zu}\n", count);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_delete_terrain(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                 hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char qcode[80] = "";
	int have_qcode = req_extract_access_code(req, 1, qcode, sizeof(qcode));

	uint32_t *old_ids = calloc(RCC_TERRAIN_PARTS_MAX, sizeof(*old_ids));
	size_t old_count = 0;

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_qcode, qcode)) {
		pthread_mutex_unlock(&st->mu);
		free(old_ids);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	if (r->terrain_parts) {
		for (size_t i = 0; i < RCC_TERRAIN_PARTS_MAX; i++) {
			if (r->terrain_parts[i].used && old_ids) {
				old_ids[old_count++] = r->terrain_parts[i].id;
			}
		}
		memset(r->terrain_parts, 0, RCC_TERRAIN_PARTS_MAX * sizeof(rcc_dyn_part));
	}
	int has_sessions = r->active_players > 0;
	pthread_mutex_unlock(&st->mu);

	if (has_sessions && old_ids && old_count > 0) {
		hw_buf del_pkt = {0};
		if (build_dyn_parts_batch_destroy(old_ids, old_count, &del_pkt) > 0) {
			room_bcast_bulk(st, r, &del_pkt);
		}
		hw_buf_free(&del_pkt);
	}
	free(old_ids);

	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

static int handle_join_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session acct;
	char serr[128] = "";
	int sret = lookup_caller_session(st, req, &acct, serr, sizeof(serr));
	if (sret < 0) {
		HW_WARN("rcc", "session lookup failed on join: %s", serr[0] ? serr : "error");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session lookup failed\"}\n");
		return 1;
	}
	if (sret == 0) {
		uint16_t rnd = 0;
		if (hw_sys_random(&rnd, sizeof(rnd)) != 0) rnd = (uint16_t)(state_now_sec(st) & 0xffff);
		unsigned guest_num = 1000u + ((unsigned)rnd % 9000u);
		memset(&acct, 0, sizeof(acct));
		acct.account_id = -(int64_t)guest_num;
		snprintf(acct.username, sizeof(acct.username), "Guest %u", guest_num);
		snprintf(acct.display_name, sizeof(acct.display_name), "Guest %u", guest_num);
		acct.is_guest = 1;
		acct.guest_gender = 0;
	}

	char access_code[80] = "";
	int have_code = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_RCC_MAX_HTTP_BODY &&
	    j_object_get_str((const char *)req->body, req->body_len, "accessCode", access_code, sizeof(access_code)) == 0) {
		have_code = 1;
	} else if (req->query && query_get_param(req->query, "accessCode", access_code, sizeof(access_code)) == 0) {
		have_code = 1;
	}

	int64_t avatar_shirt_tex = 144076435LL;
	int64_t avatar_pants_tex = 144076511LL;
	int64_t avatar_hair_id = 0LL;
	uint16_t avatar_bc[6] = {194u, 194u, 194u, 194u, 194u, 194u};
	int have_avatar = 0;
	if (!acct.is_guest && acct.account_id > 0 && st->pg && st->pg->ops && st->pg->ops->exec_params) {
		char uid_buf[32];
		snprintf(uid_buf, sizeof(uid_buf), "%lld", (long long)acct.account_id);
		const char *params[1] = {uid_buf};
		hw_app_pg_result ares = {0};
		if (st->pg->ops->exec_params(st->pg->impl,
		                             "SELECT COALESCE(body_colors_json,''), COALESCE(wearing_json,'') "
		                             "FROM roblox_avatars WHERE account_id = $1::bigint LIMIT 1",
		                             1, params, &ares) == 0 &&
		    ares.row_count == 1 && ares.rows[0].col_count >= 2) {
			const char *bc_json = ares.rows[0].cols[0] ? ares.rows[0].cols[0] : "";
			const char *w_json = ares.rows[0].cols[1] ? ares.rows[0].cols[1] : "";
			avatar_shirt_tex = parse_wearing_clothing_id(w_json, "\"Shirt\"", avatar_shirt_tex);
			avatar_pants_tex = parse_wearing_clothing_id(w_json, "\"Pants\"", avatar_pants_tex);
			avatar_hair_id = parse_wearing_hair_id(w_json, 0LL);
			avatar_bc[0] = parse_json_u16_key(bc_json, "\"headColorId\"", 194u);
			avatar_bc[1] = parse_json_u16_key(bc_json, "\"torsoColorId\"", 194u);
			avatar_bc[2] = parse_json_u16_key(bc_json, "\"leftArmColorId\"", 194u);
			avatar_bc[3] = parse_json_u16_key(bc_json, "\"rightArmColorId\"", 194u);
			avatar_bc[4] = parse_json_u16_key(bc_json, "\"leftLegColorId\"", 194u);
			avatar_bc[5] = parse_json_u16_key(bc_json, "\"rightLegColorId\"", 194u);
			have_avatar = 1;
		}
		rcc_pg_result_free(&ares);
	}

	int64_t now_s = state_now_sec(st);
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	if (r->is_private && !acct.is_admin && acct.account_id != r->owner_account_id) {
		if (!have_code || strlen(access_code) != 32 || strlen(r->access_code) != 32 ||
		    !hw_ct_equal(r->access_code, access_code, 32)) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"invalid access code\"}\n");
			return 1;
		}
	}
	if (r->active_players >= r->max_players) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 409, "{\"error\":\"room is full\"}\n");
		return 1;
	}

	char token[RCC_TICKET_HEX_LEN + 1];
	player_cache_put_locked(st, acct.account_id, acct.username, acct.display_name, req->host);
	if (have_avatar) {
		player_cache_put_appearance_locked(st, acct.account_id, avatar_shirt_tex, avatar_pants_tex, avatar_hair_id,
		                                   avatar_bc);
	}
	ticket_mint_locked(st, r, acct.account_id, now_s, token);

	char join_url[256];
	snprintf(join_url, sizeof(join_url), "/rcc/rooms/%s/ws?ticket=%s", r->id, token);

	hw_buf out = {0};
	char nums[240];
	(void)json_append(&out, "{\"roomId\":");
	(void)json_append_escaped(&out, r->id);
	(void)json_append(&out, ",\"placeId\":");
	(void)json_append_escaped(&out, r->place_name);
	(void)json_append(&out, ",\"joinUrl\":");
	(void)json_append_escaped(&out, join_url);
	(void)json_append(&out, ",\"ws\":");
	(void)json_append_escaped(&out, join_url);
	(void)json_append(&out, ",\"ticket\":");
	(void)json_append_escaped(&out, token);
	(void)json_append(&out, ",\"isGuest\":");
	(void)json_append(&out, acct.is_guest ? "true" : "false");
	(void)json_append(&out, ",\"username\":");
	(void)json_append_escaped(&out, acct.username);
	snprintf(nums, sizeof(nums),
	         ",\"userId\":%lld,\"players\":%zu,\"maxPlayers\":%zu,\"instanceCount\":%zu,\"servicePropCount\":%zu,"
	         "\"replayEvents\":%zu}\n",
	         (long long)acct.account_id, r->active_players, r->max_players, r->join_instances, r->join_service_props,
	         st->replay.count);
	(void)json_append(&out, nums);
	pthread_mutex_unlock(&st->mu);

	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_delete_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                              hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;

	char qforce[16] = "";
	int force = req->query && query_get_param(req->query, "force", qforce, sizeof(qforce)) == 0 &&
	            strcmp(qforce, "1") == 0;

	hw_app_ws_conn *close_ws[RCC_PEER_MAX_BCAST];
	size_t n_close_ws = 0;

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	int is_owner = authed && (caller.is_admin || caller.account_id == r->owner_account_id);
	if (r->is_private && !is_owner) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"forbidden\"}\n");
		return 1;
	}
	if (r->active_players > 0) {
		if (!force) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 409, "{\"error\":\"room has active session\"}\n");
			return 1;
		}
		if (!is_owner) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"forbidden\"}\n");
			return 1;
		}
		for (uint32_t si = 0; si < r->max_players; si++) {
			rcc_session *ss = slab_at(&r->slab, si);
			if (!ss || !ss->ws) continue;
			if (n_close_ws < RCC_PEER_MAX_BCAST) {
				close_ws[n_close_ws++] = ss->ws;
			}
			ss->ws->app_ud = NULL;
			ss->ws = NULL;
			ss->peers_synced = 0;
			int was_ready = ss->ready;
			(void)hw_rcc_aoi_player_remove(&r->aoi, ss->player_slot);
			if (slab_release(r, ss) == 0) {
				if (r->active_players > 0) r->active_players--;
				if (was_ready && r->ready_players > 0) r->ready_players--;
			}
		}
	}
	char id_copy[33];
	char place_copy[128];
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	snprintf(place_copy, sizeof(place_copy), "%s", r->place_name);
	rcc_room_deferred def;
	memset(&def, 0, sizeof(def));
	room_clear_locked(st, r, 1, &def);
	rcc_presence_snap psnap = presence_collect_locked(st, place_copy);
	pthread_mutex_unlock(&st->mu);
	for (size_t i = 0; i < n_close_ws; i++) {
		if (close_ws[i] && close_ws[i]->close) {
			(close_ws[i]->close)(close_ws[i], 1000, "room deleted");
		}
	}
	engine_detach_room(st, def.destroy_lobby_id);
	room_deferred_flush(&def);
	presence_enqueue(st, psnap);

	char ok[96];
	snprintf(ok, sizeof(ok), "{\"deleted\":true,\"id\":\"%s\"}\n", id_copy);
	hw_app_http_resp_set_json(resp, 200, ok);
	return 1;
}

static int handle_list_places(rcc_rooms_state *st, hw_app_http_resp *resp) {
	if (!st->places_dir[0]) {
		hw_app_http_resp_set_json(resp, 200, "{\"places\":[]}\n");
		return 1;
	}
	char base_real[PATH_MAX];
	if (!hw_sys_realpath(st->places_dir, base_real, sizeof(base_real))) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"places directory unavailable\"}\n");
		return 1;
	}
	size_t blen = strlen(base_real);
	while (blen > 1 && base_real[blen - 1] == '/') base_real[--blen] = '\0';

	DIR *dir = opendir(base_real);
	if (!dir) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"cannot open places directory\"}\n");
		return 1;
	}
	hw_buf out = {0};
	if (json_append(&out, "{\"places\":[") != 0) {
		closedir(dir);
		hw_buf_free(&out);
		return -1;
	}
	int first = 1;
	struct dirent *ent;
	while ((ent = readdir(dir)) != NULL) {
		const char *fn = ent->d_name;
		if (!valid_place_token(fn)) continue;
		size_t flen = strlen(fn);
		int is_place =
		    (flen > 5 && (strcasecmp(fn + flen - 5, ".rbxl") == 0 || strcasecmp(fn + flen - 5, ".rbxm") == 0)) ||
		    (flen > 6 && (strcasecmp(fn + flen - 6, ".rbxlx") == 0 || strcasecmp(fn + flen - 6, ".rbxmx") == 0));
		if (!is_place) continue;
		char full[PATH_MAX + 256];
		int n = snprintf(full, sizeof(full), "%s/%s", base_real, fn);
		if (n <= 0 || (size_t)n >= sizeof(full)) continue;
		char resolved[PATH_MAX];
		if (!hw_sys_realpath(full, resolved, sizeof(resolved))) continue;
		if (strncmp(resolved, base_real, blen) != 0 || resolved[blen] != '/') continue;
		struct stat sb;
		if (stat(resolved, &sb) != 0 || !S_ISREG(sb.st_mode)) continue;

		char display[128];
		strip_place_ext(fn, display, sizeof(display));
		char tail[96];
		snprintf(tail, sizeof(tail), ",\"size\":%llu,\"mtime\":%lld}", (unsigned long long)sb.st_size,
		         (long long)sb.st_mtime);
		if ((!first && hw_buf_append_u8(&out, ',') != 0) || json_append(&out, "{\"name\":") != 0 ||
		    json_append_escaped(&out, display) != 0 || json_append(&out, ",\"file\":") != 0 ||
		    json_append_escaped(&out, fn) != 0 || json_append(&out, tail) != 0) {
			closedir(dir);
			hw_buf_free(&out);
			return -1;
		}
		first = 0;
	}
	closedir(dir);
	if (json_append(&out, "]}\n") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int write_all_fd(int fd, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, buf + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

static int handle_upload_place(rcc_rooms_state *st, const hw_app_http_req *req, const char *path_name,
                               hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session acct;
	char serr[128] = "";
	int sret = lookup_caller_session(st, req, &acct, serr, sizeof(serr));
	if (sret < 0) {
		HW_WARN("rcc", "session lookup failed on place upload: %s", serr[0] ? serr : "error");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session lookup failed\"}\n");
		return 1;
	}
	if (sret == 0 || acct.is_guest) {
		hw_app_http_resp_set_json(
		    resp, 403,
		    "{\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
		    "\"message\":\"Claim your Guest account by signing up to create private servers or upload places.\"}\n");
		return 1;
	}
	if (!st->places_dir[0]) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"places directory not configured\"}\n");
		return 1;
	}

	char raw_name[160] = "";
	if (path_name && path_name[0]) {
		snprintf(raw_name, sizeof(raw_name), "%s", path_name);
	} else if (req->query && query_get_param(req->query, "name", raw_name, sizeof(raw_name)) == 0) {
		// parsed from query
	} else {
		const char *hdr_name = req_hdr(req, "X-Place-Name");
		if (hdr_name) snprintf(raw_name, sizeof(raw_name), "%s", hdr_name);
	}
	if (!valid_place_token(raw_name)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid place name\"}\n");
		return 1;
	}
	if (!req->body || req->body_len < 32) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"place payload too small\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_UPLOAD_BODY) {
		hw_app_http_resp_set_json(resp, 413, "{\"error\":\"place payload exceeds 64 MiB limit\"}\n");
		return 1;
	}

	char base_real[PATH_MAX];
	if (!hw_sys_realpath(st->places_dir, base_real, sizeof(base_real))) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"places directory unavailable\"}\n");
		return 1;
	}
	size_t blen = strlen(base_real);
	while (blen > 1 && base_real[blen - 1] == '/') base_real[--blen] = '\0';

	size_t nlen = strlen(raw_name);
	int has_ext = (nlen > 5 && strcasecmp(raw_name + nlen - 5, ".rbxl") == 0) ||
	              (nlen > 5 && strcasecmp(raw_name + nlen - 5, ".rbxm") == 0) ||
	              (nlen > 6 && strcasecmp(raw_name + nlen - 6, ".rbxlx") == 0) ||
	              (nlen > 6 && strcasecmp(raw_name + nlen - 6, ".rbxmx") == 0);
	char filename[160];
	int fn = has_ext ? snprintf(filename, sizeof(filename), "%s", raw_name)
	                 : snprintf(filename, sizeof(filename), "%s%s", raw_name,
	                            hw_rcc_place_is_xml(req->body, req->body_len) ? ".rbxlx" : ".rbxl");
	if (fn <= 0 || (size_t)fn >= sizeof(filename)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"place name too long\"}\n");
		return 1;
	}

	char dst_path[PATH_MAX + 256];
	int dn = snprintf(dst_path, sizeof(dst_path), "%s/%s", base_real, filename);
	if (dn <= 0 || (size_t)dn >= sizeof(dst_path)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"place path too long\"}\n");
		return 1;
	}

	// Refuse overwriting a symlink at the target path.
	struct stat dst_st;
	if (lstat(dst_path, &dst_st) == 0 && !S_ISREG(dst_st.st_mode)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"target is not a regular file\"}\n");
		return 1;
	}

	uint8_t rnd[8];
	if (hw_sys_random(rnd, sizeof(rnd)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"CSPRNG failed\"}\n");
		return 1;
	}
	char rhex[17];
	hex_encode_lower(rnd, sizeof(rnd), rhex);
	char tmp_path[PATH_MAX + 256];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s/.upload-%s.tmp", base_real, rhex);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"temp path too long\"}\n");
		return 1;
	}

	int fd = open(tmp_path, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0644);
	if (fd < 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"cannot create temp file\"}\n");
		return 1;
	}
	int wrc = write_all_fd(fd, req->body, req->body_len);
	if (close(fd) != 0 || wrc != 0) {
		unlink(tmp_path);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"failed writing place file\"}\n");
		return 1;
	}

	hw_rcc_place probe;
	char perr[128] = "";
	if (hw_rcc_place_load(tmp_path, &probe, perr, sizeof(perr)) != 0) {
		unlink(tmp_path);
		hw_buf eb = {0};
		(void)json_append(&eb, "{\"error\":");
		(void)json_append_escaped(&eb, perr[0] ? perr : "invalid rbxl place");
		(void)json_append(&eb, "}\n");
		resp->status = 400;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&eb), hw_buf_avail(&eb));
		hw_buf_free(&eb);
		return 1;
	}
	size_t classes = probe.class_count;
	size_t instances = probe.instance_count;
	hw_rcc_place_free(&probe);

	if (rename(tmp_path, dst_path) != 0) {
		unlink(tmp_path);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"failed to publish place file\"}\n");
		return 1;
	}
	rcc_place_template *stale_free = NULL;
	pthread_mutex_lock(&st->mu);
	place_cache_invalidate_path_locked(st, dst_path, &stale_free);
	pthread_mutex_unlock(&st->mu);
	place_free_list(stale_free);

	char display[128];
	strip_place_ext(filename, display, sizeof(display));
	hw_buf out = {0};
	char nums[160];
	(void)json_append(&out, "{\"name\":");
	(void)json_append_escaped(&out, display);
	(void)json_append(&out, ",\"file\":");
	(void)json_append_escaped(&out, filename);
	snprintf(nums, sizeof(nums), ",\"size\":%zu,\"classes\":%zu,\"instances\":%zu}\n", req->body_len, classes,
	         instances);
	(void)json_append(&out, nums);

	HW_INFO("rcc", "account=%lld uploaded place %s (%zu bytes, %zu classes, %zu instances)", (long long)acct.account_id,
	        filename, req->body_len, classes, instances);

	resp->status = 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int is_loopback_ip(const char *ip) {
	if (!ip || !ip[0]) return 0;
	return strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0 || strcmp(ip, "::ffff:127.0.0.1") == 0;
}

static size_t rcc_find_json_end(const char *s, size_t len, size_t start, char open_ch, char close_ch) {
	int depth = 0;
	int in_str = 0;
	for (size_t i = start; i < len; i++) {
		char c = s[i];
		if (in_str) {
			if (c == '\\' && i + 1 < len) {
				i++;
				continue;
			}
			if (c == '"') in_str = 0;
			continue;
		}
		if (c == '"') {
			in_str = 1;
		} else if (c == open_ch) {
			depth++;
		} else if (c == close_ch) {
			depth--;
			if (depth == 0) return i + 1;
		}
	}
	return 0;
}

static const char *rcc_json_find_array(const char *json, size_t len, const char *key, size_t *arr_len_out) {
	size_t klen = strlen(key);
	char needle[64];
	if (klen + 4 > sizeof(needle)) return NULL;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	memcpy(needle + 1 + klen, "\":[", 3);
	size_t n = klen + 4;
	if (len < n) return NULL;
	const char *p = NULL;
	const char *cur = json;
	const char *limit = json + len - n + 1;
	while (cur < limit) {
		const char *hit = memchr(cur, '"', (size_t)(limit - cur));
		if (!hit) break;
		if (hit[n - 1] == '[' && memcmp(hit, needle, n) == 0) {
			p = hit + n - 1;
			break;
		}
		cur = hit + 1;
	}
	if (!p) return NULL;
	size_t start = (size_t)(p - json);
	size_t end = rcc_find_json_end(json, len, start, '[', ']');
	if (end <= start + 1) return NULL;
	*arr_len_out = end - start;
	return json + start;
}

static void rcc_checkpoint_path(const rcc_rooms_state *st, char *out, size_t cap) {
	if (st && st->data_dir[0]) {
		snprintf(out, cap, "%s/rcc_rooms_checkpoint.json", st->data_dir);
	} else {
		snprintf(out, cap, "/var/lib/holywisp/rcc_rooms_checkpoint.json");
	}
}

static rcc_session *slab_at(const rcc_player_slab *slab, size_t slot) {
	if (!slab || !slab->chunks || !slab->avail_bits) return NULL;
	uint32_t w = (uint32_t)(slot >> RCC_SLAB_CHUNK_SHIFT);
	uint32_t b = (uint32_t)(slot & ((1u << RCC_SLAB_CHUNK_SHIFT) - 1u));
	if (w >= slab->alloc_chunks || !slab->chunks[w]) return NULL;
	if ((slab->avail_bits[w] & (1ULL << b)) != 0) return NULL;
	return &slab->chunks[w][b];
}

static int rcc_checkpoint_save(rcc_rooms_state *st, int send_restart_close, size_t *rooms_out, size_t *players_out) {
	if (!st) return -1;
	char final_path[PATH_MAX + 64];
	char tmp_path[PATH_MAX + 96];
	rcc_checkpoint_path(st, final_path, sizeof(final_path));
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", final_path, (long)getpid());

	int64_t now_s = state_now_sec(st);
	hw_buf out = {0};
	char key_hex[HW_SHA256_LEN * 2u + 1u];
	typedef struct rcc_restart_notice {
		hw_app_ws_conn *ws;
		char room_id[33];
		char resume_token[33];
	} rcc_restart_notice;
	size_t close_cap = send_restart_close ? (HW_RCC_MAX_ROOMS * 8u) : 0u;
	rcc_restart_notice *to_close = close_cap ? calloc(close_cap, sizeof(*to_close)) : NULL;
	size_t close_count = 0;
	size_t room_count = 0;
	size_t player_count = 0;

	pthread_mutex_lock(&st->mu);
	hex_encode_lower(st->ticket_key, sizeof(st->ticket_key), key_hex);
	char hdr[256];
	snprintf(hdr, sizeof(hdr), "{\"savedAt\":%lld,\"ticketKeyHex\":\"%s\",\"playerCache\":[", (long long)now_s,
	         key_hex);
	int rc = json_append(&out, hdr);
	size_t pc_written = 0;
	for (size_t i = 0; i < 64u && rc == 0; i++) {
		if (st->player_cache[i].account_id == 0) continue;
		if (pc_written++ > 0) rc |= hw_buf_append_u8(&out, ',');
		char pnum[64];
		snprintf(pnum, sizeof(pnum), "{\"accountId\":%lld,\"username\":", (long long)st->player_cache[i].account_id);
		rc |= json_append(&out, pnum);
		rc |= json_append_escaped(&out, st->player_cache[i].username);
		rc |= json_append(&out, ",\"displayName\":");
		rc |= json_append_escaped(&out, st->player_cache[i].display_name);
		rc |= json_append(&out, ",\"host\":");
		rc |= json_append_escaped(&out, st->player_cache[i].host);
		rc |= hw_buf_append_u8(&out, '}');
	}
	rc |= json_append(&out, "],\"rooms\":[");
	for (size_t i = 0; i < st->max_rooms && rc == 0; i++) {
		rcc_room *r = &st->rooms[i];
		if (!r->used) continue;
		if (room_count++ > 0) rc |= hw_buf_append_u8(&out, ',');
		rc |= json_append(&out, "{\"id\":");
		rc |= json_append_escaped(&out, r->id);
		rc |= json_append(&out, ",\"place\":");
		rc |= json_append_escaped(&out, r->place_name);
		rc |= json_append(&out, ",\"title\":");
		rc |= json_append_escaped(&out, r->title);
		rc |= json_append(&out, ",\"accessCode\":");
		rc |= json_append_escaped(&out, r->access_code);
		char nums[448];
		int64_t place_id = strtoll(r->place_name, NULL, 10);
		snprintf(nums, sizeof(nums),
		         ",\"placeId\":%lld,\"isPrivate\":%s,\"paused\":%s,\"ownerAccountId\":%lld,\"createdSec\":%lld,"
		         "\"maxPlayers\":%zu,\"nextJti\":%llu,\"tick\":%u,\"tickCount\":%llu,\"nextDynId\":%u",
		         (long long)place_id, r->is_private ? "true" : "false", r->paused ? "true" : "false",
		         (long long)r->owner_account_id, (long long)r->created_sec, r->max_players,
		         (unsigned long long)r->next_jti, r->tick, (unsigned long long)r->tick_count, r->next_dyn_id);
		rc |= json_append(&out, nums);
		if (r->has_custom_spawn) {
			char spb[160];
			snprintf(spb, sizeof(spb),
			         ",\"customSpawnX\":%.3f,\"customSpawnY\":%.3f,\"customSpawnZ\":%.3f,\"customSpawnYaw\":%.4f",
			         (double)safe_json_f32(r->custom_spawn_pos[0]), (double)safe_json_f32(r->custom_spawn_pos[1]),
			         (double)safe_json_f32(r->custom_spawn_pos[2]), (double)safe_json_f32(r->custom_spawn_yaw));
			rc |= json_append(&out, spb);
		}
		rc |= json_append(&out, ",\"players\":[");
		size_t rp_written = 0;
		for (size_t j = 0; j < r->slab_capacity && rc == 0; j++) {
			rcc_session *s = slab_at(&r->slab, j);
			if (!s || !s->ws || s->room != r) continue;
			char uname[64] = "Guest";
			char dname[64] = "Guest";
			char host[128] = "";
			(void)player_cache_get_locked(st, s->account_id, uname, dname, host);
			float px = s->has_pos ? s->last_pos[0] : (r->place_tpl ? r->place_tpl->spawn_pos[0] : 0.0f);
			float py = s->has_pos ? s->last_pos[1] : (r->place_tpl ? r->place_tpl->spawn_pos[1] : 5.0f);
			float pz = s->has_pos ? s->last_pos[2] : (r->place_tpl ? r->place_tpl->spawn_pos[2] : 0.0f);
			if (rp_written++ > 0) rc |= hw_buf_append_u8(&out, ',');
			char phead[128];
			snprintf(phead, sizeof(phead),
			         "{\"accountId\":%lld,\"playerSlot\":%u,\"username\":", (long long)s->account_id, s->player_slot);
			rc |= json_append(&out, phead);
			rc |= json_append_escaped(&out, uname);
			rc |= json_append(&out, ",\"displayName\":");
			rc |= json_append_escaped(&out, dname);
			float hp = (s->health > 0.0f && s->health <= 100.0f) ? s->health : 100.0f;
			char ptail[288];
			snprintf(ptail, sizeof(ptail),
			         ",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"yaw\":%.4f,\"health\":%.2f,\"equippedToolKind\":%u,"
			         "\"resumeToken\":",
			         (double)safe_json_f32(px), (double)safe_json_f32(py), (double)safe_json_f32(pz),
			         (double)safe_json_f32(s->last_yaw), (double)safe_json_f32(hp),
			         (unsigned)s->equipped_tool_kind);
			rc |= json_append(&out, ptail);
			rc |= json_append_escaped(&out, s->resume_token);
			char pexp[64];
			snprintf(pexp, sizeof(pexp), ",\"resumeExpSec\":%lld}", (long long)(now_s + RCC_RESUME_TTL_SEC));
			rc |= json_append(&out, pexp);
			player_count++;
			if (send_restart_close && to_close && close_count < close_cap) {
				to_close[close_count].ws = s->ws;
				snprintf(to_close[close_count].room_id, sizeof(to_close[close_count].room_id), "%s", r->id);
				snprintf(to_close[close_count].resume_token, sizeof(to_close[close_count].resume_token), "%s",
				         s->resume_token);
				close_count++;
			}
		}
		rc |= json_append(&out, "]}");
	}
	rc |= json_append(&out, "]}\n");
	pthread_mutex_unlock(&st->mu);

	if (rc == 0) {
		int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
		if (fd >= 0) {
			if (write_all_fd(fd, hw_buf_head(&out), hw_buf_avail(&out)) != 0) rc = -1;
			if (close(fd) != 0) rc = -1;
			if (rc == 0 && rename(tmp_path, final_path) != 0) rc = -1;
		} else {
			rc = -1;
		}
		if (rc != 0) unlink(tmp_path);
	}
	hw_buf_free(&out);

	if (send_restart_close && to_close) {
		for (size_t i = 0; i < close_count; i++) {
			hw_app_ws_conn *ws = to_close[i].ws;
			if (!ws) continue;
			if (ws->send) {
				char sig[160];
				int sl = snprintf(sig, sizeof(sig), "{\"t\":\"server_restart\",\"room\":\"%s\",\"resume\":\"%s\"}",
				                  to_close[i].room_id, to_close[i].resume_token);
				if (sl > 0) {
					(void)ws->send(ws, HW_APP_WS_TEXT, (const uint8_t *)sig, (size_t)sl);
				}
			}
			if (ws->close) {
				(ws->close)(ws, 1012, "server restart");
			}
		}
	}
	free(to_close);
	if (rooms_out) *rooms_out = room_count;
	if (players_out) *players_out = player_count;
	return rc;
}

static void rcc_checkpoint_load(rcc_rooms_state *st) {
	if (!st || !st->schema_loaded || !st->replay_loaded || !st->places_dir[0]) return;
	char path[PATH_MAX + 64];
	rcc_checkpoint_path(st, path, sizeof(path));
	FILE *f = fopen(path, "rb");
	if (!f) return;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return;
	}
	long sz = ftell(f);
	if (sz <= 0 || (size_t)sz > 4u * 1024u * 1024u || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return;
	}
	char *buf = malloc((size_t)sz + 1u);
	if (!buf) {
		fclose(f);
		return;
	}
	size_t got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[got] = '\0';

	int64_t now_s = state_now_sec(st);
	int64_t saved_at = 0;
	if (j_object_get_i64(buf, got, "savedAt", &saved_at) != 0 || saved_at <= 0 ||
	    now_s - saved_at > RCC_CHECKPOINT_TTL_S) {
		free(buf);
		return;
	}

	char key_hex[HW_SHA256_LEN * 2u + 8u] = "";
	if (j_object_get_str(buf, got, "ticketKeyHex", key_hex, sizeof(key_hex)) == 0 &&
	    strlen(key_hex) == HW_SHA256_LEN * 2u) {
		uint8_t ktmp[HW_SHA256_LEN];
		if (hex_decode_lower(key_hex, HW_SHA256_LEN * 2u, ktmp, sizeof(ktmp)) == 0) {
			pthread_mutex_lock(&st->mu);
			memcpy(st->ticket_key, ktmp, sizeof(st->ticket_key));
			pthread_mutex_unlock(&st->mu);
		}
	}

	size_t pc_len = 0;
	const char *pc_arr = rcc_json_find_array(buf, got, "playerCache", &pc_len);
	if (pc_arr) {
		size_t pos = 1;
		while (pos < pc_len) {
			while (pos < pc_len && (pc_arr[pos] == ' ' || pc_arr[pos] == ',' || pc_arr[pos] == '\n')) pos++;
			if (pos >= pc_len || pc_arr[pos] != '{') break;
			size_t end = rcc_find_json_end(pc_arr, pc_len, pos, '{', '}');
			if (end == 0) break;
			const char *obj = pc_arr + pos;
			size_t olen = end - pos;
			int64_t aid = 0;
			char uname[64] = "";
			char dname[64] = "";
			char host[128] = "";
			if (j_object_get_i64(obj, olen, "accountId", &aid) == 0 && aid != 0) {
				(void)j_object_get_str(obj, olen, "username", uname, sizeof(uname));
				(void)j_object_get_str(obj, olen, "displayName", dname, sizeof(dname));
				(void)j_object_get_str(obj, olen, "host", host, sizeof(host));
				pthread_mutex_lock(&st->mu);
				player_cache_put_locked(st, aid, uname, dname, host);
				pthread_mutex_unlock(&st->mu);
			}
			pos = end;
		}
	}

	size_t restored = 0;
	size_t r_len = 0;
	const char *r_arr = rcc_json_find_array(buf, got, "rooms", &r_len);
	if (r_arr) {
		size_t pos = 1;
		while (pos < r_len) {
			while (pos < r_len && (r_arr[pos] == ' ' || r_arr[pos] == ',' || r_arr[pos] == '\n')) pos++;
			if (pos >= r_len || r_arr[pos] != '{') break;
			size_t end = rcc_find_json_end(r_arr, r_len, pos, '{', '}');
			if (end == 0) break;
			const char *obj = r_arr + pos;
			size_t olen = end - pos;
			char rid[33] = "";
			char pname[128] = "";
			char title[128] = "";
			char acode[65] = "";
			int is_priv = 0;
			int is_paused = 0;
			int64_t owner_id = 0;
			int64_t created_sec = now_s;
			int64_t max_p = (int64_t)st->default_max_players;
			int64_t next_jti = 1;
			int64_t tick = 0;
			int64_t tick_count = 0;
			int64_t next_dyn_id = 0;
			if (j_object_get_str(obj, olen, "id", rid, sizeof(rid)) == 0 && valid_room_id(rid) &&
			    j_object_get_str(obj, olen, "place", pname, sizeof(pname)) == 0 && pname[0]) {
				(void)j_object_get_str(obj, olen, "title", title, sizeof(title));
				(void)j_object_get_str(obj, olen, "accessCode", acode, sizeof(acode));
				(void)j_object_get_bool(obj, olen, "isPrivate", &is_priv);
				(void)j_object_get_bool(obj, olen, "paused", &is_paused);
				(void)j_object_get_i64(obj, olen, "ownerAccountId", &owner_id);
				(void)j_object_get_i64(obj, olen, "createdSec", &created_sec);
				(void)j_object_get_i64(obj, olen, "maxPlayers", &max_p);
				(void)j_object_get_i64(obj, olen, "nextJti", &next_jti);
				(void)j_object_get_i64(obj, olen, "tick", &tick);
				if (j_object_get_i64(obj, olen, "tickCount", &tick_count) != 0) {
					tick_count = tick;
				} else if (tick == 0 && tick_count > 0) {
					tick = tick_count;
				}
				(void)j_object_get_i64(obj, olen, "nextDynId", &next_dyn_id);
				if (max_p < 1) max_p = 1;
				if (max_p > HW_RCC_MAX_PLAYERS) max_p = HW_RCC_MAX_PLAYERS;
				char perr[128] = "";
				rcc_create_result cres;
				pthread_mutex_lock(&st->mu);
				int dup_rid = (find_room_locked(st, rid) != NULL);
				pthread_mutex_unlock(&st->mu);
				if (dup_rid) {
					pos = end;
					continue;
				}
				if (create_room(st, pname, title[0] ? title : NULL, (size_t)max_p, is_priv, owner_id, NULL, &cres, perr,
				                sizeof(perr)) == 0) {
					pthread_mutex_lock(&st->mu);
					rcc_room *room = find_room_locked(st, cres.room_id);
					if (room) {
						snprintf(room->id, sizeof(room->id), "%s", rid);
						snprintf(room->access_code, sizeof(room->access_code), "%s", acode);
						room->paused = is_paused ? 1u : 0u;
						room->created_sec = created_sec;
						if (next_jti > 0) {
							room->next_jti = (uint64_t)next_jti;
							room->replay_min_jti = (uint64_t)next_jti;
						}
						if (tick >= 0) room->tick = (uint32_t)tick;
						if (tick_count >= 0) room->tick_count = (uint64_t)tick_count;
						if (next_dyn_id > 0) room->next_dyn_id = (uint32_t)next_dyn_id;
						{
							double csx = 0.0, csy = 0.0, csz = 0.0, csyaw = 0.0;
							if (j_object_get_f64(obj, olen, "customSpawnX", &csx) == 0 &&
							    j_object_get_f64(obj, olen, "customSpawnY", &csy) == 0 &&
							    j_object_get_f64(obj, olen, "customSpawnZ", &csz) == 0) {
								room->has_custom_spawn = 1u;
								room->custom_spawn_pos[0] = clamp_f32(csx, -2048.0f, 2048.0f, 0.0f);
								room->custom_spawn_pos[1] = clamp_f32(csy, -512.0f, 2048.0f, 5.0f);
								room->custom_spawn_pos[2] = clamp_f32(csz, -2048.0f, 2048.0f, 0.0f);
								if (j_object_get_f64(obj, olen, "customSpawnYaw", &csyaw) == 0 && isfinite(csyaw)) {
									room->custom_spawn_yaw = (float)csyaw;
								}
							}
						}
						size_t p_len = 0;
						const char *p_arr = rcc_json_find_array(obj, olen, "players", &p_len);
						if (p_arr) {
							size_t pp = 1;
							size_t rs = 0;
							while (pp < p_len && rs < RCC_RESUME_SLOTS_MAX) {
								while (pp < p_len && (p_arr[pp] == ' ' || p_arr[pp] == ',' || p_arr[pp] == '\n')) pp++;
								if (pp >= p_len || p_arr[pp] != '{') break;
								size_t pend = rcc_find_json_end(p_arr, p_len, pp, '{', '}');
								if (pend == 0) break;
								const char *pobj = p_arr + pp;
								size_t polen = pend - pp;
								int64_t aid = 0;
								int64_t exp_s = 0;
								char rtok[33] = "";
								(void)j_object_get_i64(pobj, polen, "accountId", &aid);
								(void)j_object_get_str(pobj, polen, "resumeToken", rtok, sizeof(rtok));
								if ((aid != 0 || rtok[0] != '\0') &&
								    j_object_get_i64(pobj, polen, "resumeExpSec", &exp_s) == 0 && exp_s >= now_s) {
									rcc_resume_slot *slot = &room->resume_slots[rs++];
									memset(slot, 0, sizeof(*slot));
									slot->used = 1;
									slot->account_id = aid;
									slot->health = 100.0f;
									slot->exp_sec = exp_s;
									snprintf(slot->resume_token, sizeof(slot->resume_token), "%s", rtok);
									int64_t pslot = 0, eq_kind = 0;
									if (j_object_get_i64(pobj, polen, "playerSlot", &pslot) == 0 && pslot >= 0) {
										slot->player_slot = (uint32_t)pslot;
									}
									if (j_object_get_i64(pobj, polen, "equippedToolKind", &eq_kind) == 0 &&
									    eq_kind >= 0 && eq_kind <= 255) {
										slot->equipped_tool_kind = (uint8_t)eq_kind;
									}
									(void)j_object_get_str(pobj, polen, "username", slot->username,
									                       sizeof(slot->username));
									(void)j_object_get_str(pobj, polen, "displayName", slot->display_name,
									                       sizeof(slot->display_name));
									double dv = 0.0;
									if (j_object_get_f64(pobj, polen, "x", &dv) == 0) slot->pos[0] = (float)dv;
									if (j_object_get_f64(pobj, polen, "y", &dv) == 0) slot->pos[1] = (float)dv;
									if (j_object_get_f64(pobj, polen, "z", &dv) == 0) slot->pos[2] = (float)dv;
									if (j_object_get_f64(pobj, polen, "yaw", &dv) == 0) slot->yaw = (float)dv;
									if (j_object_get_f64(pobj, polen, "health", &dv) == 0 && dv > 0.0 && dv <= 100.0) {
										slot->health = (float)dv;
									}
								}
								pp = pend;
							}
						}
						restored++;
					}
					pthread_mutex_unlock(&st->mu);
				}
			}
			pos = end;
		}
	}
	free(buf);
	if (restored > 0) {
		HW_INFO("rcc", "restored %zu room(s) from checkpoint %s", restored, path);
	}
}

static const char *rcc_tool_kind_name(uint8_t kind) {
	switch (kind) {
	case RCC_TOOL_SWORD:
		return "Sword";
	case RCC_TOOL_ROCKET:
		return "RocketLauncher";
	case RCC_TOOL_SLINGSHOT:
		return "Slingshot";
	case RCC_TOOL_PAINTBALL:
		return "PaintballGun";
	case RCC_TOOL_TROWEL:
		return "Trowel";
	case RCC_TOOL_TIMEBOMB:
		return "Timebomb";
	case RCC_TOOL_SUPERBALL:
		return "Superball";
	case RCC_TOOL_SNOWBALL:
		return "Snowball";
	case RCC_TOOL_SUPERJUMP:
		return "SuperJump";
	case RCC_TOOL_TELEPORT:
		return "Teleport";
	case RCC_TOOL_TORCH:
		return "Torch";
	case RCC_TOOL_SLED:
		return "WinterSled";
	default:
		return "";
	}
}

static int rcc_debug_auth_ok(const hw_app_http_req *req) {
	const char *env_tok = getenv("HW_RCC_DEBUG_TOKEN");
	if (!env_tok) return 0;
	size_t env_len = strlen(env_tok);
	if (env_len < 24u) return 0; // Fail closed if token is unset or too short.
	const char *auth = req_hdr(req, "Authorization");
	if (auth && strncasecmp(auth, "Bearer ", 7) == 0) {
		const char *cand = auth + 7;
		if (strlen(cand) == env_len && hw_ct_equal(cand, env_tok, env_len)) return 1;
	}
	const char *xhdr = req_hdr(req, "X-RCC-Debug-Token");
	if (xhdr && strlen(xhdr) == env_len && hw_ct_equal(xhdr, env_tok, env_len)) return 1;
	return 0;
}

static void rcc_debug_append_player_json(hw_buf *b, const rcc_session *s) {
	const char *tname = rcc_tool_kind_name(s->equipped_tool_kind);
	char tmp[640];
	int n = snprintf(tmp, sizeof(tmp),
	                 "{\"sessionId\":%u,\"slot\":%u,\"accountId\":%lld,\"ready\":%s,"
	                 "\"pos\":[%.3f,%.3f,%.3f],\"yaw\":%.4f,\"health\":%.2f,"
	                 "\"hasForcefield\":%s,\"voidRespawns\":%u,"
	                 "\"equippedToolId\":%u,\"equippedToolKind\":%u,\"equippedToolName\":\"%s\","
	                 "\"toolCount\":%u,\"tools\":[",
	                 s->id, s->player_slot, (long long)s->account_id, s->ready ? "true" : "false", s->last_pos[0],
	                 s->last_pos[1], s->last_pos[2], s->last_yaw, s->health, s->has_forcefield ? "true" : "false",
	                 s->void_respawns, s->equipped_tool_id, (unsigned)s->equipped_tool_kind, tname,
	                 (unsigned)s->tool_count);
	if (n > 0) (void)put_bytes(b, tmp, (size_t)n);
	for (uint8_t ti = 0; ti < s->tool_count; ti++) {
		char ti_buf[96];
		int tn = snprintf(ti_buf, sizeof(ti_buf), "%s{\"id\":%u,\"kind\":%u,\"name\":\"%s\"}", ti ? "," : "",
		                  s->tool_ids[ti], (unsigned)s->tool_kinds[ti], rcc_tool_kind_name(s->tool_kinds[ti]));
		if (tn > 0) (void)put_bytes(b, ti_buf, (size_t)tn);
	}
	(void)put_bytes(b, "]", 1);
	{
		const hw_rcc_arms *a = &s->arms;
		const int lh = a->hand == HW_RCC_HAND_LEFT;
		hw_rcc_motion_sample smp;
		uint64_t now = now_us(CLOCK_MONOTONIC);
		int mstate = hw_rcc_motion_sample_at(&s->motion, s->motion.render_us, &smp);
		const rcc_motion_stats *m = &s->mstat;
		char ex[1800];
		int en = snprintf(
		    ex, sizeof(ex),
		    ",\"arms\":{\"left\":{\"shoulder\":%.4f,\"elbow\":%.4f,\"shoulderTarget\":%.4f,\"elbowTarget\":%.4f},"
		    "\"right\":{\"shoulder\":%.4f,\"elbow\":%.4f,\"shoulderTarget\":%.4f,\"elbowTarget\":%.4f},"
		    "\"grip\":%u,\"holding\":%s,\"moving\":%s,\"overrideMask\":%u,"
		    "\"shoulderRateRadPerSec\":%.1f,\"elbowJoint\":false,"
		    "\"source\":\"server hw_rcc_arms slewed state; Motor6D C0 and Part CFrame replicated to peers\"},"
		    "\"toolHold\":{\"held\":%s,\"hand\":\"%s\",\"handPart\":\"%s\",\"weld\":\"%s\","
		    "\"weldC0Pos\":[%.2f,%.2f,%.2f],\"toolGrip\":\"Tool.Grip replicated by build_tool_grip_update\","
		    "\"toolId\":%u,\"toolKind\":%u},"
		    "\"motion\":{\"ring\":%u,\"delayMs\":%u,\"extrapMaxMs\":%u,\"teleportStuds\":%.1f,"
		    "\"nativePhysics\":%s,\"state\":%d,\"samplePos\":[%.3f,%.3f,%.3f],\"sampleVel\":[%.3f,%.3f,%.3f],"
		    "\"sampleYaw\":%.4f,\"sampleYawRate\":%.4f,\"angularVelocity\":[0.0,%.4f,0.0],\"extrapMs\":%.1f,"
		    "\"rawSnapshots\":%llu,\"rawMaxStep\":%.4f,\"rawMaxSpeed\":%.3f,\"rawJumps\":%llu,"
		    "\"sentUpdates\":%llu,\"sentMaxStep\":%.4f,\"sentMaxSpeed\":%.3f,\"sentJumps\":%llu,"
		    "\"sentMaxVelErr\":%.4f,\"sentExtrap\":%llu,\"jumpStuds\":%.1f,\"sentYawJumps\":%u,\"jumpDeg\":%.1f}",
		    (double)a->shoulder[0], (double)a->elbow[0], (double)a->shoulder_target[0], (double)a->elbow_target[0],
		    (double)a->shoulder[1], (double)a->elbow[1], (double)a->shoulder_target[1], (double)a->elbow_target[1],
		    (unsigned)a->grip, a->holding ? "true" : "false", hw_rcc_arms_moving(a) ? "true" : "false",
		    (unsigned)a->override_mask, (double)HW_RCC_ARM_SHOULDER_RATE, a->holding ? "true" : "false",
		    lh ? "left" : "right", lh ? "Left Arm" : "Right Arm", lh ? "LeftGrip" : "RightGrip",
		    (double)HW_RCC_GRIP_C0_X, (double)HW_RCC_GRIP_C0_Y, (double)HW_RCC_GRIP_C0_Z, s->equipped_tool_id,
		    (unsigned)s->equipped_tool_kind, (unsigned)s->motion.count, (unsigned)(HW_RCC_MOTION_DELAY_US / 1000u),
		    (unsigned)(HW_RCC_MOTION_EXTRAP_MAX_US / 1000u), (double)HW_RCC_MOTION_TELEPORT_DIST,
		    (s->native_phys_us != 0 && now >= s->native_phys_us && now - s->native_phys_us <= 500000u) ? "true"
		                                                                                               : "false",
		    mstate, (double)smp.pos[0], (double)smp.pos[1], (double)smp.pos[2], (double)smp.vel[0], (double)smp.vel[1],
		    (double)smp.vel[2], (double)smp.yaw, (double)smp.yaw_rate, (double)smp.yaw_rate,
		    (double)smp.extrap_us / 1000.0, (unsigned long long)m->raw_n, (double)m->raw_max_step,
		    (double)m->raw_max_speed, (unsigned long long)m->raw_jumps, (unsigned long long)m->sent_n,
		    (double)m->sent_max_step, (double)m->sent_max_speed, (unsigned long long)m->sent_jumps,
		    (double)m->max_vel_err, (unsigned long long)m->extrap_n, (double)RCC_MOTION_JUMP_STUDS,
		    (unsigned)m->sent_yaw_jumps, (double)RCC_MOTION_JUMP_DEG);
		if (en > 0 && (size_t)en < sizeof(ex)) (void)put_bytes(b, ex, (size_t)en);
	}
	(void)put_bytes(b, "}", 1);
}

static int handle_debug_rooms(rcc_rooms_state *st, hw_app_http_resp *resp) {
	hw_buf b = {0};
	(void)put_bytes(&b, "{\"ok\":true,\"rooms\":[", 20);
	int first = 1;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->max_rooms; i++) {
		rcc_room *r = &st->rooms[i];
		if (!r->used) continue;
		size_t dyn_n = 0;
		for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
			if (r->dyn_parts[di].used) dyn_n++;
		}
		size_t script_n = r->place_tpl ? r->place_tpl->script_count : 0;
		if (!first) (void)put_u8(&b, ',');
		(void)json_append(&b, "{\"id\":");
		(void)json_append_escaped(&b, r->id);
		(void)json_append(&b, ",\"place\":");
		(void)json_append_escaped(&b, r->place_name);
		(void)json_append(&b, ",\"title\":");
		(void)json_append_escaped(&b, r->title);
		char tmp[160];
		int n = snprintf(tmp, sizeof(tmp),
		                 ",\"players\":%zu,\"readyPlayers\":%zu,\"dynParts\":%zu,"
		                 "\"scripts\":%zu,\"tick\":%u}",
		                 r->active_players, r->ready_players, dyn_n, script_n, r->tick);
		if (n > 0) (void)put_bytes(&b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u);
		first = 0;
	}
	pthread_mutex_unlock(&st->mu);
	(void)put_bytes(&b, "]}\n", 3);
	(void)put_u8(&b, '\0');
	hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 1;
}

static void rcc_dyn_part_append_json(hw_buf *b, const rcc_dyn_part *dp) {
	const char *pname = dp->name[0] ? dp->name : "Part";
	const char *pcls = dp->class_name[0] ? dp->class_name : "Part";
	const char *pmat = dp->material[0] ? dp->material : "Plastic";
	char tmp[384];
	int n = snprintf(tmp, sizeof(tmp), "{\"id\":%u,\"name\":", dp->id);
	if (n > 0) (void)put_bytes(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u);
	(void)json_append_escaped(b, pname);
	(void)json_append(b, ",\"className\":");
	(void)json_append_escaped(b, pcls);
	(void)json_append(b, ",\"material\":");
	(void)json_append_escaped(b, pmat);
	n = snprintf(tmp, sizeof(tmp),
	             ",\"kind\":%u,\"pos\":[%.3f,%.3f,%.3f],\"size\":[%.3f,%.3f,%.3f],"
	             "\"vel\":[%.3f,%.3f,%.3f],\"yaw\":%.3f,\"transparency\":%.3f,\"shape\":%u,"
	             "\"rgb\":[%u,%u,%u],\"anchored\":%s,\"canCollide\":%s}",
	             (unsigned)dp->kind, (double)safe_json_f32(dp->pos[0]), (double)safe_json_f32(dp->pos[1]),
	             (double)safe_json_f32(dp->pos[2]), (double)safe_json_f32(dp->size[0]),
	             (double)safe_json_f32(dp->size[1]), (double)safe_json_f32(dp->size[2]),
	             (double)safe_json_f32(dp->vel[0]), (double)safe_json_f32(dp->vel[1]),
	             (double)safe_json_f32(dp->vel[2]), (double)safe_json_f32(dp->yaw),
	             (double)safe_json_f32(dp->transparency), (unsigned)dp->shape, (unsigned)dp->rgb[0],
	             (unsigned)dp->rgb[1], (unsigned)dp->rgb[2], dp->anchored ? "true" : "false",
	             dp->can_collide ? "true" : "false");
	if (n > 0) (void)put_bytes(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u);
}

static void rcc_room_serialize_datamodel_locked(const rcc_room *r, hw_buf *b) {
	(void)json_append(b, "{\"ok\":true,\"roomId\":");
	(void)json_append_escaped(b, r->id);
	(void)json_append(b, ",\"place\":");
	(void)json_append_escaped(b, r->place_name);
	char tmp[512];
	int n = snprintf(
	    tmp, sizeof(tmp),
	    ",\"tick\":%u,\"paused\":%s,\"physicsRateHz\":30,"
	    "\"consoleSeq\":%llu,\"remoteCount\":%zu,"
	    "\"services\":[\"Workspace\",\"Players\",\"Lighting\",\"MaterialService\",\"ReplicatedFirst\","
	    "\"ReplicatedStorage\",\"ServerScriptService\",\"ServerStorage\",\"StarterGui\",\"StarterPack\","
	    "\"StarterPlayer\",\"Teams\",\"SoundService\",\"TextChatService\"],\"players\":[",
	    r->tick, r->paused ? "true" : "false", (unsigned long long)r->console_next_seq,
	    r->place_tpl ? r->place_tpl->remote_count : 0u);
	if (n > 0) (void)put_bytes(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u);
	int first = 1;
	for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				if (!first) (void)put_u8(b, ',');
				rcc_debug_append_player_json(b, s);
				first = 0;
			}
		}
	}
	(void)put_bytes(b, "],\"dynParts\":[", 14);
	first = 1;
	for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
		if (!r->dyn_parts[di].used) continue;
		if (!first) (void)put_u8(b, ',');
		rcc_dyn_part_append_json(b, &r->dyn_parts[di]);
		first = 0;
	}
	(void)put_bytes(b, "],\"tags\":[", 10);
	first = 1;
	if (r->tags) {
		for (size_t ti = 0; ti < RCC_MAX_TAGS; ti++) {
			if (!r->tags[ti].used) continue;
			char tb[64];
			int tn = snprintf(tb, sizeof(tb), "%s{\"oid\":%u,\"tag\":", first ? "" : ",", r->tags[ti].net_id);
			if (tn > 0) (void)put_bytes(b, tb, (size_t)tn);
			(void)json_append_escaped(b, r->tags[ti].tag);
			(void)put_u8(b, '}');
			first = 0;
		}
	}
	(void)put_bytes(b, "],\"attrs\":[", 11);
	first = 1;
	if (r->attrs) {
		for (size_t ai = 0; ai < RCC_MAX_ATTRS; ai++) {
			if (!r->attrs[ai].used) continue;
			char ab[64];
			int an = snprintf(ab, sizeof(ab), "%s{\"oid\":%u,\"key\":", first ? "" : ",", r->attrs[ai].net_id);
			if (an > 0) (void)put_bytes(b, ab, (size_t)an);
			(void)json_append_escaped(b, r->attrs[ai].key);
			(void)json_append(b, ",\"val\":");
			(void)json_append_escaped(b, r->attrs[ai].val);
			(void)put_u8(b, '}');
			first = 0;
		}
	}
	size_t script_n = r->place_tpl ? r->place_tpl->script_count : 0;
	char end_buf[64];
	int en = snprintf(end_buf, sizeof(end_buf), "],\"scriptCount\":%zu}\n", script_n);
	if (en > 0) (void)put_bytes(b, end_buf, (size_t)en);
	(void)put_u8(b, '\0');
}

static int handle_debug_room_sub(rcc_rooms_state *st, const char *room_id, const char *sub, const hw_app_http_req *req,
                                 hw_app_http_resp *resp) {
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (strcmp(sub, "players") == 0 && strcmp(req->method, "GET") == 0) {
		hw_buf b = {0};
		(void)json_append(&b, "{\"ok\":true,\"roomId\":");
		(void)json_append_escaped(&b, r->id);
		(void)json_append(&b, ",\"players\":[");
		int first = 1;
		for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
			if (!r->slab.chunks[ci]) continue;
			for (uint32_t bi = 0; bi < 64u; bi++) {
				if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
					rcc_session *s = &r->slab.chunks[ci][bi];
					if (!s->ws) continue;
					if (!first) (void)put_u8(&b, ',');
					rcc_debug_append_player_json(&b, s);
					first = 0;
				}
			}
		}
		pthread_mutex_unlock(&st->mu);
		(void)put_bytes(&b, "]}\n", 3);
		(void)put_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	if (strcmp(sub, "datamodel") == 0 && strcmp(req->method, "GET") == 0) {
		hw_buf b = {0};
		rcc_room_serialize_datamodel_locked(r, &b);
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	if (strcmp(sub, "equip") == 0 && strcmp(req->method, "POST") == 0) {
		if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
			return 1;
		}
		int64_t sid = 0, slot = 0;
		(void)j_object_get_i64((const char *)req->body, req->body_len, "sessionId", &sid);
		if (j_object_get_i64((const char *)req->body, req->body_len, "slot", &slot) != 0) slot = -1;
		rcc_session *target = NULL;
		for (uint32_t ci = 0; ci < r->slab.max_chunks && !target; ci++) {
			if (!r->slab.chunks[ci]) continue;
			for (uint32_t bi = 0; bi < 64u; bi++) {
				if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
					rcc_session *s = &r->slab.chunks[ci][bi];
					if (s->ws && (sid <= 0 || (int64_t)s->id == sid)) {
						target = s;
						break;
					}
				}
			}
		}
		if (!target) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no matching player\"}\n");
			return 1;
		}
		uint32_t target_sid = target->id;
		uint8_t cur_hand = target->arms.hand;
		uint32_t cur_id = target->equipped_tool_id;
		uint8_t cur_kind = target->equipped_tool_kind;
		uint32_t slot_tool_id = 0u;
		uint8_t slot_tool_kind = RCC_TOOL_NONE;
		int slot_in_range = (slot > 0 && (uint64_t)slot <= target->tool_count);
		if (slot_in_range) {
			slot_tool_id = target->tool_ids[slot - 1];
			slot_tool_kind = target->tool_kinds[slot - 1];
		}
		int64_t hand = -1;
		char hand_s[16] = "";
		if (j_object_get_str((const char *)req->body, req->body_len, "hand", hand_s, sizeof(hand_s)) == 0) {
			if (strcasecmp(hand_s, "left") == 0) hand = HW_RCC_HAND_LEFT;
			if (strcasecmp(hand_s, "right") == 0) hand = HW_RCC_HAND_RIGHT;
		}
		// session_set_equipped_tool takes st->mu itself: release it for the call, as the websocket path does.
		pthread_mutex_unlock(&st->mu);
		if (hand >= 0 && (uint8_t)hand != cur_hand) {
			// A hand change while a tool is held re-attaches it: the tool is destroyed and spawned again on the
			// new hand, so every peer sees the weld move with the hold state.
			pthread_mutex_lock(&st->mu);
			rcc_room *r2 = find_room_locked(st, room_id);
			rcc_session *t2 = NULL;
			if (r2) {
				for (uint32_t ci = 0; ci < r2->slab.max_chunks && !t2; ci++) {
					if (!r2->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u; bi++) {
						if (!(r2->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *cs = &r2->slab.chunks[ci][bi];
							if (cs->ws && cs->id == target_sid) {
								t2 = cs;
								break;
							}
						}
					}
				}
			}
			if (t2) t2->arms.hand = (uint8_t)hand;
			pthread_mutex_unlock(&st->mu);
			if (t2 && cur_kind != RCC_TOOL_NONE && slot < 0) {
				session_set_equipped_tool(t2, 0u, RCC_TOOL_NONE, 0);
				pthread_mutex_lock(&st->mu);
				hw_rcc_arms_set_hold(&t2->arms, 0, (uint8_t)hand);
				pthread_mutex_unlock(&st->mu);
				session_set_equipped_tool(t2, cur_id, cur_kind, 1);
			}
		}
		if (slot == 0 || slot_in_range) {
			pthread_mutex_lock(&st->mu);
			rcc_room *r_eq = find_room_locked(st, room_id);
			rcc_session *t_eq = NULL;
			if (r_eq) {
				for (uint32_t ci = 0; ci < r_eq->slab.max_chunks && !t_eq; ci++) {
					if (!r_eq->slab.chunks[ci]) continue;
					for (uint32_t bi = 0; bi < 64u; bi++) {
						if (!(r_eq->slab.avail_bits[ci] & (1ULL << bi))) {
							rcc_session *cs = &r_eq->slab.chunks[ci][bi];
							if (cs->ws && cs->id == target_sid) {
								t_eq = cs;
								break;
							}
						}
					}
				}
			}
			if (t_eq && slot_in_range && hand >= 0) t_eq->arms.hand = (uint8_t)hand;
			pthread_mutex_unlock(&st->mu);
			if (t_eq) {
				if (slot == 0) {
					session_set_equipped_tool(t_eq, 0u, RCC_TOOL_NONE, 0);
				} else {
					session_set_equipped_tool(t_eq, slot_tool_id, slot_tool_kind, 1);
				}
			}
		}
		pthread_mutex_lock(&st->mu);
		rcc_room *r3 = find_room_locked(st, room_id);
		rcc_session *t3 = NULL;
		if (r3) {
			for (uint32_t ci = 0; ci < r3->slab.max_chunks && !t3; ci++) {
				if (!r3->slab.chunks[ci]) continue;
				for (uint32_t bi = 0; bi < 64u; bi++) {
					if (!(r3->slab.avail_bits[ci] & (1ULL << bi))) {
						rcc_session *cs = &r3->slab.chunks[ci][bi];
						if (cs->ws && cs->id == target_sid) {
							t3 = cs;
							break;
						}
					}
				}
			}
		}
		if (!t3) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"player disconnected\"}\n");
			return 1;
		}
		hw_buf b = {0};
		(void)put_bytes(&b, "{\"ok\":true,\"player\":", 20);
		rcc_debug_append_player_json(&b, t3);
		pthread_mutex_unlock(&st->mu);
		(void)put_bytes(&b, "}\n", 2);
		(void)put_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	if (strcmp(sub, "arms") == 0 && strcmp(req->method, "POST") == 0) {
		if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
			return 1;
		}
		// Set explicit arm targets on a live session: {"sessionId":N,"arm":"left"|"right","shoulder":rad,
		// "elbow":rad} or {"sessionId":N,"arm":"left","clear":true}. The state slews at the arm rate and the
		// tick replicates it to every peer.
		int64_t sid = 0;
		(void)j_object_get_i64((const char *)req->body, req->body_len, "sessionId", &sid);
		char arm_s[16] = "";
		int have_arm = j_object_get_str((const char *)req->body, req->body_len, "arm", arm_s, sizeof(arm_s)) == 0;
		int clear = 0;
		(void)j_object_get_bool((const char *)req->body, req->body_len, "clear", &clear);
		double sh = 0.0, el = 0.0;
		(void)j_object_get_f64((const char *)req->body, req->body_len, "shoulder", &sh);
		(void)j_object_get_f64((const char *)req->body, req->body_len, "elbow", &el);
		rcc_session *target = NULL;
		for (uint32_t ci = 0; ci < r->slab.max_chunks && !target; ci++) {
			if (!r->slab.chunks[ci]) continue;
			for (uint32_t bi = 0; bi < 64u; bi++) {
				if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
					rcc_session *cs = &r->slab.chunks[ci][bi];
					if (cs->ws && (sid <= 0 || (int64_t)cs->id == sid)) {
						target = cs;
						break;
					}
				}
			}
		}
		if (!target || !have_arm || (strcasecmp(arm_s, "left") != 0 && strcasecmp(arm_s, "right") != 0)) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, target ? 400 : 404,
			                          "{\"ok\":false,\"error\":\"need a live sessionId and arm left or right\"}\n");
			return 1;
		}
		uint8_t ai = strcasecmp(arm_s, "left") == 0 ? HW_RCC_ARM_LEFT : HW_RCC_ARM_RIGHT;
		if (clear) {
			hw_rcc_arms_clear_override(&target->arms, ai);
		} else if (hw_rcc_arms_set_target(&target->arms, ai, (float)sh, (float)el) != 0) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 400,
			                          "{\"ok\":false,\"error\":\"shoulder and elbow must be finite radians\"}\n");
			return 1;
		}
		target->pos_dirty = 1;
		hw_buf b = {0};
		(void)put_bytes(&b, "{\"ok\":true,\"player\":", 20);
		rcc_debug_append_player_json(&b, target);
		pthread_mutex_unlock(&st->mu);
		(void)put_bytes(&b, "}\n", 2);
		(void)put_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	if (strcmp(sub, "console") == 0 && strcmp(req->method, "GET") == 0) {
		uint64_t since_seq = 0;
		char since_s[32] = "";
		if (req->query && query_get_param(req->query, "since", since_s, sizeof(since_s)) == 0 && since_s[0] >= '0' &&
		    since_s[0] <= '9') {
			since_seq = strtoull(since_s, NULL, 10);
		}
		hw_buf b = {0};
		room_console_append_json_locked(&b, r, since_seq);
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	pthread_mutex_unlock(&st->mu);
	hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"unknown debug endpoint\"}\n");
	return 1;
}

// ---- In-process WebRTC Voice Chat (VC) signaling + ICE/TURN config ----------------------------

#define RCC_VOICE_MAX_PEERS    32u
#define RCC_VOICE_RING_SIZE    128u
#define RCC_VOICE_PEER_TTL_SEC 30
#define RCC_VOICE_ID_MAX       64u
#define RCC_VOICE_NAME_MAX     64u
#define RCC_VOICE_KIND_MAX     24u
#define RCC_VOICE_PAYLOAD_MAX  4096u

typedef struct rcc_voice_peer {
	int used;
	char peer_id[RCC_VOICE_ID_MAX];
	char display_name[RCC_VOICE_NAME_MAX];
	int muted;
	int64_t last_seen;
} rcc_voice_peer;

typedef struct rcc_voice_signal {
	uint64_t seq;
	char from[RCC_VOICE_ID_MAX];
	char to[RCC_VOICE_ID_MAX];
	char kind[RCC_VOICE_KIND_MAX];
	char payload[RCC_VOICE_PAYLOAD_MAX];
	size_t payload_len;
} rcc_voice_signal;

typedef struct rcc_voice_room {
	int used;
	char room_id[64];
	uint64_t next_seq;
	rcc_voice_peer peers[RCC_VOICE_MAX_PEERS];
	rcc_voice_signal ring[RCC_VOICE_RING_SIZE];
	size_t ring_head;
	size_t ring_count;
} rcc_voice_room;

static int64_t rcc_voice_now(const rcc_rooms_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static int rcc_voice_valid_id(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = 0;
	for (; s[n]; n++) {
		unsigned char c = (unsigned char)s[n];
		if (n >= RCC_VOICE_ID_MAX - 1u) return 0;
		if (!isalnum(c) && c != '-' && c != '_' && c != '.') return 0;
	}
	return n > 0;
}

static void rcc_voice_buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	(void)hw_buf_append_u8(b, '"');
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			uint8_t esc[2] = {'\\', c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\n') {
			(void)hw_buf_append(b, "\\n", 2);
		} else if (c == '\r') {
			(void)hw_buf_append(b, "\\r", 2);
		} else if (c == '\t') {
			(void)hw_buf_append(b, "\\t", 2);
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			(void)hw_buf_append(b, esc, 6);
		}
	}
	(void)hw_buf_append_u8(b, '"');
}

static int rcc_voice_extract_raw_field(const char *json, size_t len, const char *want_key, char *out, size_t cap,
                                       size_t *out_len) {
	jcur c = {json, json + len};
	if (j_expect(&c, '{') != 0) return -1;
	j_ws(&c);
	if (c.p < c.end && *c.p == '}') return -1;
	for (;;) {
		char key[64];
		if (j_parse_str(&c, key, sizeof(key)) != 0 || j_expect(&c, ':') != 0) return -1;
		j_ws(&c);
		const char *val_start = c.p;
		if (j_skip_value(&c, 0) != 0) return -1;
		const char *val_end = c.p;
		if (strcmp(key, want_key) == 0) {
			size_t n = (size_t)(val_end - val_start);
			if (n == 0 || n >= cap) return -1;
			memcpy(out, val_start, n);
			out[n] = '\0';
			if (out_len) *out_len = n;
			return 0;
		}
		j_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		return -1;
	}
}

static void rcc_voice_drop_room_locked(rcc_rooms_state *st, const char *room_id) {
	if (!st || !room_id || !room_id[0]) return;
	for (size_t i = 0; i < HW_RCC_MAX_ROOMS; i++) {
		rcc_voice_room *vr = (rcc_voice_room *)st->voice_rooms[i];
		if (vr && vr->used && strcmp(vr->room_id, room_id) == 0) {
			free(vr);
			st->voice_rooms[i] = NULL;
			return;
		}
	}
}

static rcc_voice_room *rcc_voice_find_room_locked(rcc_rooms_state *st, const char *room_id, int create) {
	size_t free_idx = HW_RCC_MAX_ROOMS;
	size_t empty_idx = HW_RCC_MAX_ROOMS;
	for (size_t i = 0; i < HW_RCC_MAX_ROOMS; i++) {
		rcc_voice_room *vr = (rcc_voice_room *)st->voice_rooms[i];
		if (vr && vr->used && strcmp(vr->room_id, room_id) == 0) return vr;
		if (!vr && free_idx == HW_RCC_MAX_ROOMS) {
			free_idx = i;
		} else if (vr && empty_idx == HW_RCC_MAX_ROOMS) {
			int has_peer = 0;
			for (size_t pi = 0; pi < RCC_VOICE_MAX_PEERS; pi++) {
				if (vr->peers[pi].used) {
					has_peer = 1;
					break;
				}
			}
			if (!has_peer) empty_idx = i;
		}
	}
	if (!create) return NULL;
	if (free_idx == HW_RCC_MAX_ROOMS) {
		if (empty_idx == HW_RCC_MAX_ROOMS) return NULL;
		free(st->voice_rooms[empty_idx]);
		st->voice_rooms[empty_idx] = NULL;
		free_idx = empty_idx;
	}
	rcc_voice_room *vr = calloc(1, sizeof(*vr));
	if (!vr) return NULL;
	vr->used = 1;
	vr->next_seq = 1u;
	snprintf(vr->room_id, sizeof(vr->room_id), "%s", room_id);
	st->voice_rooms[free_idx] = vr;
	return vr;
}

static uint64_t rcc_voice_push_signal_locked(rcc_voice_room *vr, const char *from, const char *to, const char *kind,
                                             const char *payload, size_t payload_len) {
	size_t idx = (vr->ring_head + vr->ring_count) % RCC_VOICE_RING_SIZE;
	if (vr->ring_count == RCC_VOICE_RING_SIZE) {
		idx = vr->ring_head;
		vr->ring_head = (vr->ring_head + 1u) % RCC_VOICE_RING_SIZE;
	} else {
		vr->ring_count++;
	}
	rcc_voice_signal *sig = &vr->ring[idx];
	sig->seq = vr->next_seq++;
	snprintf(sig->from, sizeof(sig->from), "%s", from ? from : "");
	snprintf(sig->to, sizeof(sig->to), "%s", to ? to : "");
	snprintf(sig->kind, sizeof(sig->kind), "%s", kind ? kind : "");
	if (payload && payload_len > 0 && payload_len < RCC_VOICE_PAYLOAD_MAX) {
		memcpy(sig->payload, payload, payload_len);
		sig->payload[payload_len] = '\0';
		sig->payload_len = payload_len;
	} else {
		memcpy(sig->payload, "null", 5);
		sig->payload_len = 4;
	}
	return sig->seq;
}

static void rcc_voice_prune_peers_locked(rcc_voice_room *vr, int64_t now) {
	for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
		rcc_voice_peer *p = &vr->peers[i];
		if (p->used && now - p->last_seen > RCC_VOICE_PEER_TTL_SEC) {
			char left_id[RCC_VOICE_ID_MAX];
			snprintf(left_id, sizeof(left_id), "%s", p->peer_id);
			memset(p, 0, sizeof(*p));
			rcc_voice_push_signal_locked(vr, left_id, "", "leave", "null", 4);
		}
	}
}

static void rcc_voice_append_peers_json_locked(hw_buf *b, const rcc_voice_room *vr) {
	(void)hw_buf_append_u8(b, '[');
	int first = 1;
	for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
		const rcc_voice_peer *p = &vr->peers[i];
		if (!p->used) continue;
		if (!first) (void)hw_buf_append_u8(b, ',');
		first = 0;
		(void)hw_buf_append(b, "{\"peerId\":", 10);
		rcc_voice_buf_json_str(b, p->peer_id);
		(void)hw_buf_append(b, ",\"displayName\":", 15);
		rcc_voice_buf_json_str(b, p->display_name);
		(void)hw_buf_append(b, p->muted ? ",\"muted\":true}" : ",\"muted\":false}", p->muted ? 14 : 15);
	}
	(void)hw_buf_append_u8(b, ']');
}

static int handle_voice_config(hw_app_http_resp *resp) {
	const char *env_enabled = getenv("HOLYWISP_VOICE_ENABLED");
	int enabled = 1;
	if (env_enabled && (strcmp(env_enabled, "0") == 0 || strcasecmp(env_enabled, "false") == 0)) {
		enabled = 0;
	}
	const char *stun_url = getenv("HOLYWISP_VOICE_STUN_URL");
	if (!stun_url || !stun_url[0]) stun_url = "stun:stun.cloudflare.com:3478";
	const char *turn_url = getenv("HOLYWISP_VOICE_TURN_URL");
	const char *turn_user = getenv("HOLYWISP_VOICE_TURN_USER");
	const char *turn_cred = getenv("HOLYWISP_VOICE_TURN_CRED");
	int have_turn = turn_url && turn_url[0] && turn_user && turn_user[0] && turn_cred && turn_cred[0];

	hw_buf b = {0};
	const char *prefix = enabled ? "{\"ok\":true,\"enabled\":true,\"iceServers\":[{\"urls\":["
	                             : "{\"ok\":true,\"enabled\":false,\"iceServers\":[{\"urls\":[";
	(void)hw_buf_append(&b, prefix, strlen(prefix));
	rcc_voice_buf_json_str(&b, stun_url);
	(void)hw_buf_append(&b, "]}", 2);
	if (have_turn) {
		(void)hw_buf_append(&b, ",{\"urls\":[", 10);
		rcc_voice_buf_json_str(&b, turn_url);
		(void)hw_buf_append(&b, "],\"username\":", 13);
		rcc_voice_buf_json_str(&b, turn_user);
		(void)hw_buf_append(&b, ",\"credential\":", 14);
		rcc_voice_buf_json_str(&b, turn_cred);
		(void)hw_buf_append_u8(&b, '}');
	}
	(void)hw_buf_append(&b, "]}\n", 3);
	(void)hw_buf_append_u8(&b, '\0');
	hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_voice_room(rcc_rooms_state *st, const char *room_id, const char *sub, const hw_app_http_req *req,
                             hw_app_http_resp *resp) {
	if (!rcc_voice_valid_id(room_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid room id\"}\n");
		return 1;
	}
	int is_mutating = (strcmp(sub, "join") == 0 || strcmp(sub, "leave") == 0 || strcmp(sub, "signal") == 0);
	if (is_mutating) {
		const char *origin = req_hdr(req, "Origin");
		if (origin && !hw_rcc_same_origin(origin, req->host)) {
			hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"origin not allowed\"}\n");
			return 1;
		}
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, is_mutating, acode, sizeof(acode));
	pthread_mutex_lock(&st->mu);
	rcc_room *priv_check = find_room_locked(st, room_id);
	int access_ok = (!priv_check || room_private_access_ok_locked(priv_check, authed, &caller, have_code, acode));
	pthread_mutex_unlock(&st->mu);
	if (!access_ok) {
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (strcmp(sub, "join") == 0) {
		if (strcmp(req->method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		char peer_id[RCC_VOICE_ID_MAX] = "";
		char display_name[RCC_VOICE_NAME_MAX] = "Player";
		int muted = 1;
		if (req->body && req->body_len > 0 && req->body_len <= HW_RCC_MAX_HTTP_BODY) {
			(void)j_object_get_str((const char *)req->body, req->body_len, "peerId", peer_id, sizeof(peer_id));
			(void)j_object_get_str((const char *)req->body, req->body_len, "displayName", display_name,
			                       sizeof(display_name));
			(void)j_object_get_bool((const char *)req->body, req->body_len, "muted", &muted);
		}
		if (!rcc_voice_valid_id(peer_id)) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid peerId\"}\n");
			return 1;
		}
		int64_t now = rcc_voice_now(st);
		pthread_mutex_lock(&st->mu);
		rcc_voice_room *vr = rcc_voice_find_room_locked(st, room_id, 1);
		if (!vr) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"voice room limit reached\"}\n");
			return 1;
		}
		rcc_voice_prune_peers_locked(vr, now);
		rcc_voice_peer *slot = NULL;
		for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
			if (vr->peers[i].used && strcmp(vr->peers[i].peer_id, peer_id) == 0) {
				slot = &vr->peers[i];
				break;
			}
			if (!slot && !vr->peers[i].used) slot = &vr->peers[i];
		}
		if (!slot) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 429, "{\"ok\":false,\"error\":\"voice room full\"}\n");
			return 1;
		}
		int is_new = !slot->used;
		slot->used = 1;
		snprintf(slot->peer_id, sizeof(slot->peer_id), "%s", peer_id);
		snprintf(slot->display_name, sizeof(slot->display_name), "%s", display_name[0] ? display_name : "Player");
		slot->muted = muted ? 1 : 0;
		slot->last_seen = now;
		uint64_t seq = vr->next_seq - 1u;
		if (is_new) {
			hw_buf pbuf = {0};
			(void)hw_buf_append(&pbuf, "{\"displayName\":", 15);
			rcc_voice_buf_json_str(&pbuf, slot->display_name);
			(void)hw_buf_append(&pbuf, slot->muted ? ",\"muted\":true}" : ",\"muted\":false}",
			                    slot->muted ? 14 : 15);
			seq = rcc_voice_push_signal_locked(vr, peer_id, "", "join", (const char *)hw_buf_head(&pbuf),
			                                   hw_buf_avail(&pbuf));
			hw_buf_free(&pbuf);
		}
		hw_buf b = {0};
		char hdr[96];
		snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"seq\":%llu,\"peers\":", (unsigned long long)seq);
		(void)hw_buf_append(&b, hdr, strlen(hdr));
		rcc_voice_append_peers_json_locked(&b, vr);
		pthread_mutex_unlock(&st->mu);
		(void)hw_buf_append(&b, "}\n", 2);
		(void)hw_buf_append_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	if (strcmp(sub, "leave") == 0) {
		if (strcmp(req->method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		char peer_id[RCC_VOICE_ID_MAX] = "";
		if (req->body && req->body_len > 0 && req->body_len <= HW_RCC_MAX_HTTP_BODY) {
			(void)j_object_get_str((const char *)req->body, req->body_len, "peerId", peer_id, sizeof(peer_id));
		}
		if (!rcc_voice_valid_id(peer_id)) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid peerId\"}\n");
			return 1;
		}
		uint64_t seq = 0;
		pthread_mutex_lock(&st->mu);
		rcc_voice_room *vr = rcc_voice_find_room_locked(st, room_id, 0);
		if (vr) {
			for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
				if (vr->peers[i].used && strcmp(vr->peers[i].peer_id, peer_id) == 0) {
					memset(&vr->peers[i], 0, sizeof(vr->peers[i]));
					seq = rcc_voice_push_signal_locked(vr, peer_id, "", "leave", "null", 4);
					break;
				}
			}
		}
		pthread_mutex_unlock(&st->mu);
		char out[96];
		snprintf(out, sizeof(out), "{\"ok\":true,\"seq\":%llu}\n", (unsigned long long)seq);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}
	if (strcmp(sub, "signal") == 0) {
		if (strcmp(req->method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (!req->body || req->body_len == 0 || req->body_len > HW_RCC_MAX_HTTP_BODY) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid signal body\"}\n");
			return 1;
		}
		char from[RCC_VOICE_ID_MAX] = "";
		char to[RCC_VOICE_ID_MAX] = "";
		char kind[RCC_VOICE_KIND_MAX] = "";
		char payload[RCC_VOICE_PAYLOAD_MAX] = "null";
		size_t payload_len = 4;
		if (j_object_get_str((const char *)req->body, req->body_len, "from", from, sizeof(from)) != 0 ||
		    !rcc_voice_valid_id(from)) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid from peerId\"}\n");
			return 1;
		}
		(void)j_object_get_str((const char *)req->body, req->body_len, "to", to, sizeof(to));
		if (to[0] && !rcc_voice_valid_id(to)) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid to peerId\"}\n");
			return 1;
		}
		if (j_object_get_str((const char *)req->body, req->body_len, "kind", kind, sizeof(kind)) != 0 ||
		    (strcmp(kind, "offer") != 0 && strcmp(kind, "answer") != 0 && strcmp(kind, "candidate") != 0 &&
		     strcmp(kind, "mute") != 0)) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid signal kind\"}\n");
			return 1;
		}
		(void)rcc_voice_extract_raw_field((const char *)req->body, req->body_len, "payload", payload, sizeof(payload),
		                                  &payload_len);
		int64_t now = rcc_voice_now(st);
		pthread_mutex_lock(&st->mu);
		rcc_voice_room *vr = rcc_voice_find_room_locked(st, room_id, 1);
		if (!vr) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"voice room limit reached\"}\n");
			return 1;
		}
		rcc_voice_prune_peers_locked(vr, now);
		for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
			if (vr->peers[i].used && strcmp(vr->peers[i].peer_id, from) == 0) {
				vr->peers[i].last_seen = now;
				if (strcmp(kind, "mute") == 0) {
					int m = 0;
					if (j_object_get_bool(payload, payload_len, "muted", &m) == 0) {
						vr->peers[i].muted = m ? 1 : 0;
					}
				}
				break;
			}
		}
		uint64_t seq = rcc_voice_push_signal_locked(vr, from, to, kind, payload, payload_len);
		pthread_mutex_unlock(&st->mu);
		char out[96];
		snprintf(out, sizeof(out), "{\"ok\":true,\"seq\":%llu}\n", (unsigned long long)seq);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}
	if (strcmp(sub, "poll") == 0) {
		if (strcmp(req->method, "GET") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		char since_s[32] = "0";
		char peer_id[RCC_VOICE_ID_MAX] = "";
		if (req->query) {
			(void)query_get_param(req->query, "since", since_s, sizeof(since_s));
			(void)query_get_param(req->query, "peerId", peer_id, sizeof(peer_id));
		}
		uint64_t since = (since_s[0] >= '0' && since_s[0] <= '9') ? strtoull(since_s, NULL, 10) : 0u;
		int64_t now = rcc_voice_now(st);
		pthread_mutex_lock(&st->mu);
		rcc_voice_room *vr = rcc_voice_find_room_locked(st, room_id, 0);
		hw_buf b = {0};
		if (!vr) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"seq\":0,\"peers\":[],\"signals\":[]}\n");
			return 1;
		}
		if (peer_id[0]) {
			for (size_t i = 0; i < RCC_VOICE_MAX_PEERS; i++) {
				if (vr->peers[i].used && strcmp(vr->peers[i].peer_id, peer_id) == 0) {
					vr->peers[i].last_seen = now;
					break;
				}
			}
		}
		rcc_voice_prune_peers_locked(vr, now);
		uint64_t latest = vr->next_seq > 0 ? vr->next_seq - 1u : 0u;
		char hdr[96];
		snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"seq\":%llu,\"peers\":", (unsigned long long)latest);
		(void)hw_buf_append(&b, hdr, strlen(hdr));
		rcc_voice_append_peers_json_locked(&b, vr);
		(void)hw_buf_append(&b, ",\"signals\":[", 12);
		int first = 1;
		for (size_t i = 0; i < vr->ring_count; i++) {
			size_t idx = (vr->ring_head + i) % RCC_VOICE_RING_SIZE;
			const rcc_voice_signal *sig = &vr->ring[idx];
			if (sig->seq <= since) continue;
			if (peer_id[0] && strcmp(sig->from, peer_id) == 0) continue;
			if (sig->to[0] && (!peer_id[0] || strcmp(sig->to, peer_id) != 0)) continue;
			if (!first) (void)hw_buf_append_u8(&b, ',');
			first = 0;
			char sh[64];
			snprintf(sh, sizeof(sh), "{\"seq\":%llu,\"from\":", (unsigned long long)sig->seq);
			(void)hw_buf_append(&b, sh, strlen(sh));
			rcc_voice_buf_json_str(&b, sig->from);
			(void)hw_buf_append(&b, ",\"to\":", 6);
			rcc_voice_buf_json_str(&b, sig->to);
			(void)hw_buf_append(&b, ",\"kind\":", 8);
			rcc_voice_buf_json_str(&b, sig->kind);
			(void)hw_buf_append(&b, ",\"payload\":", 11);
			(void)hw_buf_append(&b, sig->payload, sig->payload_len);
			(void)hw_buf_append_u8(&b, '}');
		}
		pthread_mutex_unlock(&st->mu);
		(void)hw_buf_append(&b, "]}\n", 3);
		(void)hw_buf_append_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"unknown voice endpoint\"}\n");
	return 1;
}

static int handle_pause_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id, int paused,
                             hw_app_http_resp *resp);
static int handle_step_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp);
static int handle_room_datamodel(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                 hw_app_http_resp *resp);
static int handle_upsert_room_instance(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                       hw_app_http_resp *resp);
static int handle_delete_room_instance(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                       uint32_t part_id, hw_app_http_resp *resp);
static int handle_room_stats(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                             hw_app_http_resp *resp);
static int handle_respawn_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp);
static int handle_kick_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp);
static int handle_room_console(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp);
static int handle_clear_room_console(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                     hw_app_http_resp *resp);
static int handle_cleanup_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp);
static int handle_exec_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp);

static int rcc_rooms_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	rcc_rooms_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	add_hdr(resp, "Cache-Control: no-store");

	if (strcmp(req->path, "/rcc/voice/config") == 0) {
		if (strcmp(req->method, "GET") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		return handle_voice_config(resp);
	}
	if (strncmp(req->path, "/rcc/voice/rooms/", 17) == 0) {
		const char *rest = req->path + 17;
		const char *slash = strchr(rest, '/');
		if (!slash || slash == rest || (size_t)(slash - rest) >= 64u) {
			hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"invalid voice room path\"}\n");
			return 1;
		}
		char rid[64];
		memcpy(rid, rest, (size_t)(slash - rest));
		rid[slash - rest] = '\0';
		return handle_voice_room(st, rid, slash + 1, req, resp);
	}

	if (strcmp(req->path, "/rcc/internal/debug/rooms") == 0) {
		if (!rcc_debug_auth_ok(req)) {
			hw_app_http_resp_set_json(resp, 401, "{\"ok\":false,\"error\":\"unauthorized\"}\n");
			return 1;
		}
		if (strcmp(req->method, "GET") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		return handle_debug_rooms(st, resp);
	}
	if (strncmp(req->path, "/rcc/internal/debug/rooms/", 26) == 0) {
		if (!rcc_debug_auth_ok(req)) {
			hw_app_http_resp_set_json(resp, 401, "{\"ok\":false,\"error\":\"unauthorized\"}\n");
			return 1;
		}
		const char *rest = req->path + 26;
		const char *slash = strchr(rest, '/');
		if (!slash || slash == rest || (size_t)(slash - rest) >= 64u) {
			hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"invalid debug path\"}\n");
			return 1;
		}
		char rid[64];
		memcpy(rid, rest, (size_t)(slash - rest));
		rid[slash - rest] = '\0';
		return handle_debug_room_sub(st, rid, slash + 1, req, resp);
	}

	if (strcmp(req->path, "/rcc/internal/checkpoint") == 0 || strcmp(req->path, "/rcc/internal/drain") == 0) {
		if (!is_loopback_ip(req->client_ip)) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"loopback only\"}\n");
			return 1;
		}
		if (strcmp(req->method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		int do_drain = (strcmp(req->path, "/rcc/internal/drain") == 0);
		size_t nr = 0;
		size_t np = 0;
		if (rcc_checkpoint_save(st, do_drain, &nr, &np) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"checkpoint failed\"}\n");
			return 1;
		}
		char body[128];
		snprintf(body, sizeof(body), "{\"ok\":true,\"rooms\":%zu,\"players\":%zu}\n", nr, np);
		hw_app_http_resp_set_json(resp, 200, body);
		return 1;
	}

	if (strcmp(req->path, "/wt-relay") == 0) {
		if (!hw_rcc_same_origin(req_hdr(req, "Origin"), req->host)) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
			return 1;
		}
		hw_app_http_resp_set_json(resp, 426, "{\"error\":\"websocket upgrade required\"}\n");
		return 1;
	}

	if (strcmp(req->path, "/rcc/places") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_places(st, resp);
		if (strcmp(req->method, "POST") == 0) return handle_upload_place(st, req, NULL, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strncmp(req->path, "/rcc/places/", 12) == 0) {
		const char *pname = req->path + 12;
		if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
			return handle_upload_place(st, req, pname, resp);
		}
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}

	if (strcmp(req->path, "/rcc/rooms") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_rooms(st, req, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_room(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}

	if (strncmp(req->path, "/rcc/rooms/", 11) != 0) return 0;

	const char *rest = req->path + 11;
	const char *slash = strchr(rest, '/');
	char room_id[64];
	if (!slash) {
		if (strlen(rest) >= sizeof(room_id)) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
			return 1;
		}
		snprintf(room_id, sizeof(room_id), "%s", rest);
		if (strcmp(req->method, "GET") == 0) return handle_get_room(st, req, room_id, resp);
		if (strcmp(req->method, "DELETE") == 0) return handle_delete_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}

	size_t id_len = (size_t)(slash - rest);
	if (id_len == 0 || id_len >= sizeof(room_id)) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"no such room\"}\n");
		return 1;
	}
	memcpy(room_id, rest, id_len);
	room_id[id_len] = '\0';
	const char *sub = slash + 1;

	if (strcmp(sub, "join") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_join_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "spawn") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_spawn_part(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "terrain") == 0) {
		if (strcmp(req->method, "PUT") == 0) return handle_put_terrain(st, req, room_id, resp);
		if (strcmp(req->method, "DELETE") == 0) return handle_delete_terrain(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strncmp(sub, "parts/", 6) == 0) {
		uint32_t part_id = 0;
		if (parse_part_id_u32(sub + 6, &part_id) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid part id\"}\n");
			return 1;
		}
		if (strcmp(req->method, "POST") == 0) return handle_update_part(st, req, room_id, part_id, resp);
		if (strcmp(req->method, "DELETE") == 0) return handle_delete_part(st, req, room_id, part_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "pause") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_pause_room(st, req, room_id, 1, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "resume") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_pause_room(st, req, room_id, 0, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "step") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_step_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "datamodel") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_room_datamodel(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "instances") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_upsert_room_instance(st, req, room_id, resp);
		if (strcmp(req->method, "DELETE") == 0) {
			char id_s[32] = "";
			uint32_t part_id = 0;
			if (!req->query || query_get_param(req->query, "id", id_s, sizeof(id_s)) != 0 ||
			    parse_part_id_u32(id_s, &part_id) != 0) {
				hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid part id\"}\n");
				return 1;
			}
			return handle_delete_room_instance(st, req, room_id, part_id, resp);
		}
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strncmp(sub, "instances/", 10) == 0) {
		if (strcmp(req->method, "DELETE") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		uint32_t part_id = 0;
		if (parse_part_id_u32(sub + 10, &part_id) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid part id\"}\n");
			return 1;
		}
		return handle_delete_room_instance(st, req, room_id, part_id, resp);
	}
	if (strcmp(sub, "stats") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_room_stats(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "respawn") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_respawn_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "kick") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_kick_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "console") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_room_console(st, req, room_id, resp);
		if (strcmp(req->method, "DELETE") == 0) return handle_clear_room_console(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "cleanup") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_cleanup_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "exec") == 0) {
		if (strcmp(req->method, "POST") == 0) return handle_exec_room(st, req, room_id, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(sub, "ws") == 0) {
		if (!hw_rcc_same_origin(req_hdr(req, "Origin"), req->host)) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
			return 1;
		}
		hw_app_http_resp_set_json(resp, 426, "{\"error\":\"websocket upgrade required\"}\n");
		return 1;
	}

	hw_app_http_resp_set_json(resp, 404, "{\"error\":\"not found\"}\n");
	return 1;
}

static int req_extract_access_code(const hw_app_http_req *req, int allow_body, char *out, size_t cap) {
	if (!req || !out || cap == 0) return 0;
	out[0] = '\0';
	if (req->query && query_get_param(req->query, "accessCode", out, cap) == 0 && out[0] != '\0') return 1;
	if (allow_body && req->body && req->body_len > 0 &&
	    j_object_get_str((const char *)req->body, req->body_len, "accessCode", out, cap) == 0 && out[0] != '\0') {
		return 1;
	}
	return 0;
}

static int room_private_access_ok_locked(const rcc_room *r, int authed, const hw_roblox_account_session *caller,
                                         int have_code, const char *code) {
	if (!r->is_private) return 1;
	if (authed && caller && (caller->is_admin || caller->account_id == r->owner_account_id)) return 1;
	return have_code && code && strlen(code) == 32 && strlen(r->access_code) == 32 &&
	       hw_ct_equal(r->access_code, code, 32);
}

static int handle_pause_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id, int paused,
                             hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	hw_app_ws_conn *peers_ws[RCC_PEER_MAX_BCAST];
	size_t n_peers = 0;
	uint32_t tick_snap = 0;
	char id_copy[33];
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	r->paused = paused ? 1u : 0u;
	tick_snap = r->tick;
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	room_console_push_locked(r, 0u, paused ? "server paused at tick %u" : "server resumed at tick %u", tick_snap);
	for (uint32_t si = 0; si < r->max_players && n_peers < RCC_PEER_MAX_BCAST; si++) {
		rcc_session *ss = slab_at(&r->slab, si);
		if (ss && ss->ws) peers_ws[n_peers++] = ss->ws;
	}
	pthread_mutex_unlock(&st->mu);

	const char *ctrl = paused ? "{\"t\":\"paused\",\"paused\":true}" : "{\"t\":\"paused\",\"paused\":false}";
	for (size_t i = 0; i < n_peers; i++) {
		if (peers_ws[i] && peers_ws[i]->send) {
			(void)(peers_ws[i]->send)(peers_ws[i], HW_APP_WS_TEXT, (const uint8_t *)ctrl, strlen(ctrl));
		}
	}
	char out[192];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"paused\":%s,\"tick\":%u}\n", id_copy,
	         paused ? "true" : "false", tick_snap);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_step_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
		return 1;
	}
	int64_t steps_i64 = 1;
	int have_steps = 0;
	if (req->body && req->body_len > 0 &&
	    j_object_get_i64((const char *)req->body, req->body_len, "steps", &steps_i64) == 0) {
		have_steps = 1;
	}
	if (!have_steps && req->query) {
		char steps_s[32] = "";
		if (query_get_param(req->query, "steps", steps_s, sizeof(steps_s)) == 0 && steps_s[0] != '\0') {
			char *end = NULL;
			long long v = strtoll(steps_s, &end, 10);
			if (end && end != steps_s && *end == '\0') steps_i64 = (int64_t)v;
		}
	}
	if (steps_i64 < 1) steps_i64 = 1;
	if (steps_i64 > 60) steps_i64 = 60;
	int steps = (int)steps_i64;
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	uint32_t tick_snap = 0;
	char id_copy[33];
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (!r->paused) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 409, "{\"ok\":false,\"error\":\"room is not paused\"}\n");
		return 1;
	}
	uint32_t aoi_r = r->aoi_radius ? r->aoi_radius : 1u;
	for (int i = 0; i < steps; i++) {
		hw_rcc_aoi_tick_stats ts;
		memset(&ts, 0, sizeof(ts));
		r->tick_count++;
		(void)hw_rcc_aoi_flush_tick(&r->aoi, r->tick++, aoi_r, rcc_room_aoi_send_cb, r, &ts);
	}
	tick_snap = r->tick;
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	room_console_push_locked(r, 0u, "server stepped %d tick%s to %u", steps, steps == 1 ? "" : "s", tick_snap);
	pthread_mutex_unlock(&st->mu);
	char out[224];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"paused\":true,\"tick\":%u,\"steps\":%d}\n", id_copy,
	         tick_snap, steps);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_room_datamodel(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                 hw_app_http_resp *resp) {
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 0, acode, sizeof(acode));
	hw_buf b = {0};
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	rcc_room_serialize_datamodel_locked(r, &b);
	pthread_mutex_unlock(&st->mu);
	hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_upsert_room_instance(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                       hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	int64_t req_id_i64 = 0;
	int has_id = body && body_len > 0 && j_object_get_i64(body, body_len, "id", &req_id_i64) == 0;
	uint32_t target_id = 0;
	if (has_id) {
		if (req_id_i64 <= 0 || req_id_i64 > 0xffffffffLL) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid part id\"}\n");
			return 1;
		}
		target_id = (uint32_t)req_id_i64;
	}

	char raw_name[64] = "";
	char raw_class[32] = "";
	char raw_mat[32] = "";
	int has_name = body && body_len > 0 && j_object_get_str(body, body_len, "name", raw_name, sizeof(raw_name)) == 0;
	int has_class =
	    body && body_len > 0 && j_object_get_str(body, body_len, "className", raw_class, sizeof(raw_class)) == 0;
	int has_mat = body && body_len > 0 && j_object_get_str(body, body_len, "material", raw_mat, sizeof(raw_mat)) == 0;

	double dx = 0.0, dy = 8.0, dz = 0.0, dyaw = 0.0, dtrans = 0.0;
	double dsx = 4.0, dsy = 1.0, dsz = 2.0;
	int64_t ir = 163, ig = 162, ib = 165, ishape = 1;
	int b_anch = 1, b_col = 1;
	int has_x = body && body_len > 0 && j_object_get_f64(body, body_len, "x", &dx) == 0;
	int has_y = body && body_len > 0 && j_object_get_f64(body, body_len, "y", &dy) == 0;
	int has_z = body && body_len > 0 && j_object_get_f64(body, body_len, "z", &dz) == 0;
	int has_yaw = body && body_len > 0 && j_object_get_f64(body, body_len, "yaw", &dyaw) == 0;
	int has_sx = body && body_len > 0 && j_object_get_f64(body, body_len, "sx", &dsx) == 0;
	int has_sy = body && body_len > 0 && j_object_get_f64(body, body_len, "sy", &dsy) == 0;
	int has_sz = body && body_len > 0 && j_object_get_f64(body, body_len, "sz", &dsz) == 0;
	int has_r = body && body_len > 0 && j_object_get_i64(body, body_len, "r", &ir) == 0;
	int has_g = body && body_len > 0 && j_object_get_i64(body, body_len, "g", &ig) == 0;
	int has_b = body && body_len > 0 && j_object_get_i64(body, body_len, "b", &ib) == 0;
	int has_anch = body && body_len > 0 && j_object_get_bool(body, body_len, "anchored", &b_anch) == 0;
	int has_col = body && body_len > 0 && j_object_get_bool(body, body_len, "canCollide", &b_col) == 0;
	int has_trans = body && body_len > 0 && j_object_get_f64(body, body_len, "transparency", &dtrans) == 0;
	int has_shape = body && body_len > 0 && j_object_get_i64(body, body_len, "shape", &ishape) == 0;

	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));

	char id_copy[33];
	rcc_dyn_part snap;
	memset(&snap, 0, sizeof(snap));

	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);

	if (has_id) {
		rcc_dyn_part *dp = NULL;
		for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
			if (r->dyn_parts[i].used && r->dyn_parts[i].id == target_id) {
				dp = &r->dyn_parts[i];
				break;
			}
		}
		if (!dp) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such part\"}\n");
			return 1;
		}
		if (has_name) sanitize_part_name(raw_name, dp->name);
		if (has_class && raw_class[0]) {
			char tmp_cls[64];
			sanitize_part_name(raw_class, tmp_cls);
			snprintf(dp->class_name, sizeof(dp->class_name), "%.31s", tmp_cls);
		}
		if (has_x) dp->pos[0] = clamp_f32(dx, -2048.0f, 2048.0f, dp->pos[0]);
		if (has_y) dp->pos[1] = clamp_f32(dy, -512.0f, 2048.0f, dp->pos[1]);
		if (has_z) dp->pos[2] = clamp_f32(dz, -2048.0f, 2048.0f, dp->pos[2]);
		if (has_yaw && isfinite(dyaw)) dp->yaw = (float)dyaw;
		if (has_sx) dp->size[0] = clamp_f32(dsx, 0.1f, 256.0f, dp->size[0]);
		if (has_sy) dp->size[1] = clamp_f32(dsy, 0.1f, 256.0f, dp->size[1]);
		if (has_sz) dp->size[2] = clamp_f32(dsz, 0.1f, 256.0f, dp->size[2]);
		if (has_r) dp->rgb[0] = clamp_u8_i64(ir);
		if (has_g) dp->rgb[1] = clamp_u8_i64(ig);
		if (has_b) dp->rgb[2] = clamp_u8_i64(ib);
		if (has_anch) dp->anchored = b_anch ? 1u : 0u;
		if (has_col) dp->can_collide = b_col ? 1u : 0u;
		if (has_trans) dp->transparency = clamp_f32(dtrans, 0.0f, 1.0f, dp->transparency);
		if (has_shape) dp->shape = (ishape < 0) ? 0u : (ishape > 5) ? 5u : (uint8_t)ishape;
		if (has_mat && raw_mat[0]) snprintf(dp->material, sizeof(dp->material), "%s", raw_mat);
		snap = *dp;
		pthread_mutex_unlock(&st->mu);

		int upd_cf = has_x || has_y || has_z || has_yaw;
		int upd_sz = has_sx || has_sy || has_sz;
		int upd_rgb = has_r || has_g || has_b;
		hw_buf pkt = {0};
		if (build_dyn_part_props_update(st, snap.id, upd_cf, snap.pos, snap.yaw, upd_sz, snap.size, upd_rgb, snap.rgb,
		                                has_anch, snap.anchored, has_col, snap.can_collide, has_trans,
		                                snap.transparency, has_name, snap.name, snap.class_name, has_mat, snap.material,
		                                has_shape, snap.shape, &pkt) > 0) {
			room_bcast_bulk(st, r, &pkt);
		}
		hw_buf_free(&pkt);
	} else {
		char part_name[64];
		char class_name[32] = "Part";
		char material[32] = "Plastic";
		sanitize_part_name(raw_name, part_name);
		if (has_class && raw_class[0]) {
			char tmp_cls[64];
			sanitize_part_name(raw_class, tmp_cls);
			snprintf(class_name, sizeof(class_name), "%.31s", tmp_cls);
		}
		if (has_mat && raw_mat[0]) snprintf(material, sizeof(material), "%s", raw_mat);

		uint8_t shape = (ishape < 0) ? 0u : (ishape > 5) ? 5u : (uint8_t)ishape;
		uint8_t anchored = b_anch ? 1u : 0u;
		uint8_t can_collide = b_col ? 1u : 0u;
		float yaw = isfinite(dyaw) ? (float)dyaw : 0.0f;
		float transparency = clamp_f32(dtrans, 0.0f, 1.0f, 0.0f);
		float pos[3] = {
		    clamp_f32(dx, -2048.0f, 2048.0f, 0.0f),
		    clamp_f32(dy, -512.0f, 2048.0f, 8.0f),
		    clamp_f32(dz, -2048.0f, 2048.0f, 0.0f),
		};
		float sz[3] = {
		    clamp_f32(dsx, 0.1f, 256.0f, 4.0f),
		    clamp_f32(dsy, 0.1f, 256.0f, 1.0f),
		    clamp_f32(dsz, 0.1f, 256.0f, 2.0f),
		};
		uint8_t rgb[3] = {clamp_u8_i64(ir), clamp_u8_i64(ig), clamp_u8_i64(ib)};
		float zero[3] = {0.0f, 0.0f, 0.0f};

		uint32_t id = room_alloc_dyn_locked(r, RCC_TOOL_PART, 0u, pos, zero, yaw, 0u);
		if (!id) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 507, "{\"ok\":false,\"error\":\"dyn_parts full\"}\n");
			return 1;
		}
		for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
			if (r->dyn_parts[i].used && r->dyn_parts[i].id == id) {
				snprintf(r->dyn_parts[i].name, sizeof(r->dyn_parts[i].name), "%s", part_name);
				snprintf(r->dyn_parts[i].class_name, sizeof(r->dyn_parts[i].class_name), "%s", class_name);
				memcpy(r->dyn_parts[i].size, sz, sizeof(sz));
				memcpy(r->dyn_parts[i].rgb, rgb, sizeof(rgb));
				r->dyn_parts[i].yaw = yaw;
				r->dyn_parts[i].transparency = transparency;
				snprintf(r->dyn_parts[i].material, sizeof(r->dyn_parts[i].material), "%s", material);
				r->dyn_parts[i].shape = shape;
				r->dyn_parts[i].anchored = anchored;
				r->dyn_parts[i].can_collide = can_collide;
				snap = r->dyn_parts[i];
				break;
			}
		}
		pthread_mutex_unlock(&st->mu);

		hw_buf pkt = {0};
		if (build_dyn_part_spawn_named(st, snap.id, snap.shape, snap.pos, NULL, snap.yaw, snap.size, snap.rgb,
		                               snap.anchored, snap.can_collide, snap.transparency, NULL, NULL, snap.name,
		                               snap.class_name, snap.material, &pkt) > 0) {
			room_bcast_bulk(st, r, &pkt);
		}
		hw_buf_free(&pkt);
	}

	hw_buf out = {0};
	char head[96];
	snprintf(head, sizeof(head), "{\"ok\":true,\"roomId\":\"%s\",\"part\":", id_copy);
	(void)json_append(&out, head);
	rcc_dyn_part_append_json(&out, &snap);
	(void)json_append(&out, "}\n");
	resp->status = has_id ? 200 : 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_delete_room_instance(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                       uint32_t part_id, hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));

	char id_copy[33];
	int found = 0;
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	for (size_t i = 0; i < RCC_DYN_PARTS_MAX; i++) {
		if (r->dyn_parts[i].used && r->dyn_parts[i].id == part_id) {
			r->dyn_parts[i].used = 0;
			room_clear_instance_meta_locked(r, part_id);
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (!found) {
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such part\"}\n");
		return 1;
	}
	hw_buf pkt = {0};
	if (build_dyn_part_destroy(part_id, &pkt) > 0) {
		room_bcast_bulk(st, r, &pkt);
	}
	hw_buf_free(&pkt);

	char out[160];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"deletedId\":%u}\n", id_copy, part_id);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_room_stats(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                             hw_app_http_resp *resp) {
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 0, acode, sizeof(acode));
	int64_t now_s = rcc_voice_now(st);
	hw_buf b = {0};
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	size_t dyn_count = 0;
	for (size_t di = 0; di < RCC_DYN_PARTS_MAX; di++) {
		if (r->dyn_parts[di].used) dyn_count++;
	}
	uint64_t phys_suppressed = r->phys_suppressed_total;
	uint64_t rtt_sum_us = 0, rtt_cnt = 0;
	if (r->phys_state) {
		for (uint32_t si = 0; si < r->max_players; si++) {
			if (r->phys_state[si].rtt_us > 0) {
				rtt_sum_us += r->phys_state[si].rtt_us;
				rtt_cnt++;
			}
		}
	}
	double avg_rtt_ms = rtt_cnt ? ((double)rtt_sum_us / ((double)rtt_cnt * 1000.0)) : 0.0;
	uint64_t now_m_stats = now_us(CLOCK_MONOTONIC);
	double srv_time_s = (r->initial_server_time_us && now_m_stats >= r->initial_server_time_us)
	                        ? ((double)(now_m_stats - r->initial_server_time_us) / 1000000.0)
	                        : 0.0;
	int64_t uptime_s = (now_s >= r->created_sec) ? (now_s - r->created_sec) : 0;
	(void)json_append(&b, "{\"ok\":true,\"roomId\":");
	(void)json_append_escaped(&b, r->id);
	(void)json_append(&b, ",\"place\":");
	(void)json_append_escaped(&b, r->place_name);
	char hdr[1024];
	int hn = snprintf(hdr, sizeof(hdr),
	                  ",\"paused\":%s,"
	                  "\"uptimeSec\":%lld,\"serverTimeSec\":%.3f,\"tick\":%u,\"tickCount\":%llu,\"physicsRateHz\":30,"
	                  "\"consoleSeq\":%llu,\"remoteCount\":%zu,"
	                  "\"aoiRadius\":%u,\"physMaxBandwidthBps\":%u,\"physSuppressed\":%llu,"
	                  "\"physBatchesSent\":%llu,\"physBatchedEntries\":%llu,\"statsPacketsSent\":%llu,"
	                  "\"avgRttMs\":%.2f,\"streamUpdatesSent\":%llu,\"streamCellTransitions\":%llu,"
	                  "\"requestCharCount\":%llu,\"markersSent\":%u,\"tagsRouted\":%llu,\"attrsRouted\":%llu,"
	                  "\"eventsUnknown\":%llu,\"deletesAccepted\":%llu,\"deletesRejected\":%llu,"
	                  "\"remoteEventsRouted\":%llu,\"remoteFuncsRouted\":%llu,\"remoteBlocked\":%llu,"
	                  "\"maxPlayers\":%zu,\"activePlayers\":%zu,\"readyPlayers\":%zu,"
	                  "\"dynParts\":%zu,\"joinInstances\":%zu,\"peers\":[",
	                  r->paused ? "true" : "false", (long long)uptime_s, srv_time_s, r->tick,
	                  (unsigned long long)r->tick_count, (unsigned long long)r->console_next_seq,
	                  r->place_tpl ? r->place_tpl->remote_count : 0u, r->aoi_radius ? r->aoi_radius : 1u,
	                  RCC_PHYS_MAX_BW_BPS, (unsigned long long)phys_suppressed,
	                  (unsigned long long)r->phys_batches_sent, (unsigned long long)r->phys_batched_entries,
	                  (unsigned long long)r->stats_packets_sent, avg_rtt_ms, (unsigned long long)r->stream_updates_sent,
	                  (unsigned long long)r->stream_cell_transitions, (unsigned long long)r->request_char_count,
	                  r->markers_sent, (unsigned long long)r->tags_routed, (unsigned long long)r->attrs_routed,
	                  (unsigned long long)r->events_unknown_count, (unsigned long long)r->deletes_accepted,
	                  (unsigned long long)r->deletes_rejected, (unsigned long long)r->remote_events_routed,
	                  (unsigned long long)r->remote_funcs_routed, (unsigned long long)r->remote_blocked_count,
	                  r->max_players, r->active_players, r->ready_players, dyn_count, r->join_instances);
	if (hn > 0) (void)put_bytes(&b, hdr, (size_t)hn < sizeof(hdr) ? (size_t)hn : sizeof(hdr) - 1u);
	int first = 1;
	for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				if (!first) (void)put_u8(&b, ',');
				rcc_debug_append_player_json(&b, s);
				first = 0;
			}
		}
	}
	pthread_mutex_unlock(&st->mu);
	(void)put_bytes(&b, "]}\n", 3);
	(void)put_u8(&b, '\0');
	hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_respawn_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
		return 1;
	}
	int64_t sid = -1, slot = -1;
	if (req->body && req->body_len > 0) {
		(void)j_object_get_i64((const char *)req->body, req->body_len, "sessionId", &sid);
		(void)j_object_get_i64((const char *)req->body, req->body_len, "slot", &slot);
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	rcc_session *targets[RCC_PEER_MAX_BCAST];
	size_t n_targets = 0;
	char id_copy[33];
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				if (sid >= 0 && (int64_t)s->id != sid) continue;
				if (slot >= 0 && (int64_t)s->player_slot != slot) continue;
				if (n_targets < RCC_PEER_MAX_BCAST) targets[n_targets++] = s;
			}
		}
	}
	if (n_targets > 0) room_console_push_locked(r, 0u, "respawn requested for %zu player(s)", n_targets);
	pthread_mutex_unlock(&st->mu);

	// session_send_respawn acquires st->mu internally.
	for (size_t i = 0; i < n_targets; i++) {
		session_send_respawn(targets[i]);
	}
	char out[192];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"respawned\":%zu}\n", id_copy, n_targets);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_kick_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
		return 1;
	}
	int64_t sid = -1, slot = -1;
	char reason[128] = "Kicked by server";
	if (req->body && req->body_len > 0) {
		(void)j_object_get_i64((const char *)req->body, req->body_len, "sessionId", &sid);
		(void)j_object_get_i64((const char *)req->body, req->body_len, "slot", &slot);
		(void)j_object_get_str((const char *)req->body, req->body_len, "reason", reason, sizeof(reason));
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	hw_app_ws_conn *kicked_ws = NULL;
	uint32_t kicked_slot = 0;
	rcc_session *dsts[RCC_PEER_MAX_BCAST];
	size_t n_dsts = 0;
	rcc_presence_snap psnap;
	int has_psnap = 0;
	char id_copy[33];
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (sid < 0 && slot < 0) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"sessionId or slot required\"}\n");
		return 1;
	}
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	rcc_session *target = NULL;
	for (uint32_t ci = 0; ci < r->slab.max_chunks && !target; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				if (sid >= 0 && (int64_t)s->id != sid) continue;
				if (slot >= 0 && (int64_t)s->player_slot != slot) continue;
				target = s;
				break;
			}
		}
	}
	if (!target) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no matching player\"}\n");
		return 1;
	}
	kicked_ws = target->ws;
	kicked_slot = target->player_slot;
	target->ws->app_ud = NULL;
	target->ws = NULL;
	target->peers_synced = 0;
	int was_ready = target->ready;
	char place_copy[128];
	snprintf(place_copy, sizeof(place_copy), "%s", r->place_name);
	n_dsts = room_collect_other_sessions_locked(r, target, dsts, RCC_PEER_MAX_BCAST);
	(void)hw_rcc_aoi_player_remove(&r->aoi, kicked_slot);
	if (slab_release(r, target) == 0) {
		if (r->active_players > 0) r->active_players--;
		if (was_ready && r->ready_players > 0) r->ready_players--;
	}
	if (r->active_players == 0) r->empty_since_us = now_us(CLOCK_MONOTONIC);
	psnap = presence_collect_locked(st, place_copy);
	has_psnap = 1;
	room_console_push_locked(r, 1u, "kicked slot=%u reason=%s", kicked_slot, reason);
	pthread_mutex_unlock(&st->mu);

	if (n_dsts > 0) {
		hw_buf del_pkt = {0};
		if (build_peer_delete_packet(kicked_slot, &del_pkt) > 0) {
			for (size_t i = 0; i < n_dsts; i++) {
				session_send_bulk(dsts[i], &del_pkt);
			}
		}
		hw_buf_free(&del_pkt);
	}
	if (kicked_ws) {
		if (kicked_ws->send) {
			hw_buf kb = {0};
			(void)json_append(&kb, "{\"t\":\"kick\",\"reason\":");
			(void)json_append_escaped(&kb, reason);
			(void)hw_buf_append_u8(&kb, '}');
			(void)(kicked_ws->send)(kicked_ws, HW_APP_WS_TEXT, hw_buf_head(&kb), hw_buf_avail(&kb));
			hw_buf_free(&kb);
		}
		if (kicked_ws->close) {
			(kicked_ws->close)(kicked_ws, 4009, reason);
		}
	}
	if (has_psnap) presence_enqueue(st, psnap);
	char out[192];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"kickedSlot\":%u}\n", id_copy, kicked_slot);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_room_console(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp) {
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 0, acode, sizeof(acode));
	uint64_t since_seq = 0;
	char since_s[32] = "";
	if (req->query && query_get_param(req->query, "since", since_s, sizeof(since_s)) == 0 && since_s[0] >= '0' &&
	    since_s[0] <= '9') {
		since_seq = strtoull(since_s, NULL, 10);
	}
	hw_buf b = {0};
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	room_console_append_json_locked(&b, r, since_seq);
	pthread_mutex_unlock(&st->mu);
	hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_clear_room_console(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                                     hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	char id_copy[33];
	uint64_t next_seq = 0;
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (r->console_ring) {
		memset(r->console_ring, 0, RCC_CONSOLE_RING_SIZE * sizeof(*r->console_ring));
	}
	next_seq = r->console_next_seq;
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	pthread_mutex_unlock(&st->mu);
	char out[192];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"cleared\":true,\"nextSeq\":%llu}\n", id_copy,
	         (unsigned long long)next_seq);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_cleanup_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                               hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	hw_app_ws_conn *kicked_ws[RCC_PEER_MAX_BCAST];
	size_t n_kicked = 0;
	char id_copy[33];
	char place_copy[128];
	rcc_room_deferred def;
	memset(&def, 0, sizeof(def));
	rcc_presence_snap psnap;
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	snprintf(id_copy, sizeof(id_copy), "%s", r->id);
	snprintf(place_copy, sizeof(place_copy), "%s", r->place_name);
	for (uint32_t ci = 0; ci < r->slab.max_chunks; ci++) {
		if (!r->slab.chunks[ci]) continue;
		for (uint32_t bi = 0; bi < 64u; bi++) {
			if (!(r->slab.avail_bits[ci] & (1ULL << bi))) {
				rcc_session *s = &r->slab.chunks[ci][bi];
				if (!s->ws) continue;
				if (n_kicked < RCC_PEER_MAX_BCAST) kicked_ws[n_kicked++] = s->ws;
				s->ws->app_ud = NULL;
				s->ws = NULL;
				s->peers_synced = 0;
				(void)hw_rcc_aoi_player_remove(&r->aoi, s->player_slot);
				(void)slab_release(r, s);
			}
		}
	}
	r->active_players = 0;
	r->ready_players = 0;
	room_clear_locked(st, r, 1, &def);
	psnap = presence_collect_locked(st, place_copy);
	pthread_mutex_unlock(&st->mu);

	room_deferred_flush(&def);
	engine_detach_room(st, def.destroy_lobby_id);
	for (size_t i = 0; i < n_kicked; i++) {
		if (kicked_ws[i] && kicked_ws[i]->send) {
			static const char msg[] = "{\"t\":\"kick\",\"reason\":\"Server shutting down\"}";
			(void)(kicked_ws[i]->send)(kicked_ws[i], HW_APP_WS_TEXT, (const uint8_t *)msg, sizeof(msg) - 1u);
		}
		if (kicked_ws[i] && kicked_ws[i]->close) {
			(kicked_ws[i]->close)(kicked_ws[i], 4009, "Server shutting down");
		}
	}
	presence_enqueue(st, psnap);
	char out[192];
	snprintf(out, sizeof(out), "{\"ok\":true,\"roomId\":\"%s\",\"kicked\":%zu}\n", id_copy, n_kicked);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_exec_room(rcc_rooms_state *st, const hw_app_http_req *req, const char *room_id,
                            hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (origin && !hw_rcc_same_origin(origin, req->host)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"origin not allowed\"}\n");
		return 1;
	}
	if (req->body_len > HW_RCC_MAX_HTTP_BODY) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid request body\"}\n");
		return 1;
	}
	char code[4096] = "";
	if (req->body && req->body_len > 0) {
		(void)j_object_get_str((const char *)req->body, req->body_len, "code", code, sizeof(code));
	}
	hw_roblox_account_session caller;
	char serr[64] = "";
	int authed = lookup_caller_session(st, req, &caller, serr, sizeof(serr)) == 1;
	char acode[80] = "";
	int have_code = req_extract_access_code(req, 1, acode, sizeof(acode));
	uint64_t lobby_id = 0;
	int need_attach = 0;
	char attach_path[PATH_MAX] = "";
	char attach_place[128] = "";
	uint32_t attach_max_p = 0;
	pthread_mutex_lock(&st->mu);
	rcc_room *r = find_room_locked(st, room_id);
	if (!r || !room_private_access_ok_locked(r, authed, &caller, have_code, acode)) {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"no such room\"}\n");
		return 1;
	}
	if (code[0] == '\0') {
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"code required\"}\n");
		return 1;
	}
	if (st->engine_ready && r->place_tpl && r->place_tpl->path[0]) {
		if (r->lobby_id == 0) r->lobby_id = ++st->engine_next_lobby_id;
		need_attach = 1;
		snprintf(attach_path, sizeof(attach_path), "%s", r->place_tpl->path);
		snprintf(attach_place, sizeof(attach_place), "%s", r->place_name);
		attach_max_p = (uint32_t)r->max_players;
	}
	lobby_id = r->lobby_id;
	pthread_mutex_unlock(&st->mu);

	if (need_attach) {
		engine_attach_room_sync(st, lobby_id, attach_path, attach_place, attach_max_p);
	}
	if (!st->engine_ready || lobby_id == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"room Luau VM unavailable\"}\n");
		return 1;
	}
	char out_buf[2048] = "";
	char err_buf[512] = "";
	pthread_mutex_lock(&st->engine_mu);
	int rc = hw_lobby_orch_exec_lua(&st->orch, lobby_id, code, strlen(code), out_buf, sizeof(out_buf), err_buf,
	                                sizeof(err_buf));
	pthread_mutex_unlock(&st->engine_mu);

	pthread_mutex_lock(&st->mu);
	rcc_room *r2 = find_room_locked(st, room_id);
	if (r2) {
		if (rc == 0) {
			room_console_push_locked(r2, 3u, "%s", out_buf[0] ? out_buf : "(ok)");
		} else {
			room_console_push_locked(r2, 2u, "%s", err_buf[0] ? err_buf : "Luau execution error");
		}
	}
	pthread_mutex_unlock(&st->mu);

	hw_buf b = {0};
	if (rc == 0) {
		(void)json_append(&b, "{\"ok\":true,\"output\":");
		(void)json_append_escaped(&b, out_buf);
		(void)put_bytes(&b, "}\n", 2);
		(void)put_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 200, (const char *)hw_buf_head(&b));
	} else {
		(void)json_append(&b, "{\"ok\":false,\"error\":");
		(void)json_append_escaped(&b, err_buf[0] ? err_buf : "Luau execution error");
		(void)put_bytes(&b, "}\n", 2);
		(void)put_u8(&b, '\0');
		hw_app_http_resp_set_json(resp, 400, (const char *)hw_buf_head(&b));
	}
	hw_buf_free(&b);
	return 1;
}

// ---- WebSocket lifecycle handler --------------------------------------------------------------

static int parse_ws_room_id(const hw_app_ws_conn *conn, char *out, size_t cap) {
	if (!conn || !conn->path) return -1;
	if (strncmp(conn->path, "/rcc/rooms/", 11) == 0) {
		const char *p = conn->path + 11;
		const char *slash = strchr(p, '/');
		if (!slash || strcmp(slash, "/ws") != 0) return -1;
		size_t n = (size_t)(slash - p);
		if (n == 0 || n >= cap) return -1;
		memcpy(out, p, n);
		out[n] = '\0';
		return 0;
	}
	if (strcmp(conn->path, "/wt-relay") == 0) {
		if (conn->query && query_get_param(conn->query, "room", out, cap) == 0) return 0;
		out[0] = '\0';
		return 1; // attach to first room with capacity
	}
	return -1;
}

static int rcc_rooms_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	rcc_rooms_state *st = state;
	if (!st || !conn || !frame) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		char room_id[64] = "";
		int mode = parse_ws_room_id(conn, room_id, sizeof(room_id));
		if (mode < 0) return 0;

		char qticket[RCC_TICKET_HEX_LEN + 16] = "";
		int have_qticket = conn->query && query_get_param(conn->query, "ticket", qticket, sizeof(qticket)) == 0;
		char qresume[64] = "";
		int have_qresume = conn->query && query_get_param(conn->query, "resume", qresume, sizeof(qresume)) == 0 &&
		                   qresume[0] != '\0';
		int is_resume = have_qresume;
		int resume_is_token = have_qresume && strcmp(qresume, "1") != 0 && strcasecmp(qresume, "true") != 0;
		int64_t now_s = state_now_sec(st);

		pthread_mutex_lock(&st->mu);
		rcc_room *room = NULL;
		if (mode == 0) {
			room = find_room_locked(st, room_id);
		} else {
			for (size_t i = 0; i < st->max_rooms; i++) {
				if (st->rooms[i].used && !st->rooms[i].is_private &&
				    st->rooms[i].active_players < st->rooms[i].max_players) {
					room = &st->rooms[i];
					break;
				}
			}
		}
		if (!room) {
			pthread_mutex_unlock(&st->mu);
			(conn->close)(conn, 4004, "no such room");
			return 1;
		}
		if (room->active_players >= room->max_players) {
			pthread_mutex_unlock(&st->mu);
			(conn->close)(conn, 4009, "room full");
			return 1;
		}

		int64_t acct_id = 0;
		int matched_rs_idx = -1;
		if (resume_is_token) {
			size_t qr_len = strlen(qresume);
			for (size_t ri = 0; ri < RCC_RESUME_SLOTS_MAX; ri++) {
				rcc_resume_slot *rs = &room->resume_slots[ri];
				if (rs->used && rs->exp_sec >= now_s && rs->resume_token[0] != '\0' && qr_len == 32u &&
				    strlen(rs->resume_token) == 32u && hw_ct_equal(rs->resume_token, qresume, 32u)) {
					matched_rs_idx = (int)ri;
					acct_id = rs->account_id;
					break;
				}
			}
		}
		int tv = -1;
		if (have_qticket && matched_rs_idx < 0) {
			if (is_resume) {
				int64_t cand_acct = 0;
				if (ticket_verify_resume_locked(st, room, qticket, now_s, &cand_acct) == 0) {
					for (size_t ri = 0; ri < RCC_RESUME_SLOTS_MAX; ri++) {
						rcc_resume_slot *cand = &room->resume_slots[ri];
						if (cand->used && cand->account_id == cand_acct && cand->exp_sec >= now_s) {
							matched_rs_idx = (int)ri;
							acct_id = cand_acct;
							tv = 0;
							break;
						}
					}
					if (matched_rs_idx < 0) {
						// No pending resume slot: require a fresh (unconsumed) ticket so ?resume=1 cannot bypass
						// one-time jti replay protection.
						tv = ticket_verify_and_consume_locked(st, room, qticket, now_s, &acct_id);
					}
				}
			} else {
				tv = ticket_verify_and_consume_locked(st, room, qticket, now_s, &acct_id);
			}
		}
		if (tv != 0 && matched_rs_idx < 0) {
			pthread_mutex_unlock(&st->mu);
			(conn->close)(conn, 4003, "invalid join ticket");
			return 1;
		}

		rcc_session *s = slab_alloc(room);
		if (!s) {
			pthread_mutex_unlock(&st->mu);
			(conn->close)(conn, 1011, "oom");
			return 1;
		}
		s->st = st;
		s->room = room;
		s->ws = conn;
		s->id = ++st->next_session_id;
		s->account_id = acct_id;
		s->health = 100.0f;
		s->last_keepalive_us = now_us(CLOCK_MONOTONIC);
		{
			uint8_t tok_rnd[16];
			if (hw_sys_random(tok_rnd, sizeof(tok_rnd)) == 0) {
				hex_encode_lower(tok_rnd, sizeof(tok_rnd), s->resume_token);
			}
		}
		if (is_resume) {
			rcc_resume_slot *rs = NULL;
			if (matched_rs_idx >= 0) {
				rs = &room->resume_slots[matched_rs_idx];
			} else {
				for (size_t ri = 0; ri < RCC_RESUME_SLOTS_MAX; ri++) {
					rcc_resume_slot *cand = &room->resume_slots[ri];
					if (cand->used && cand->account_id == acct_id && cand->exp_sec >= now_s) {
						rs = cand;
						break;
					}
				}
			}
			if (rs) {
				memcpy(s->last_pos, rs->pos, sizeof(s->last_pos));
				s->last_yaw = rs->yaw;
				s->health = (rs->health > 0.0f && rs->health <= 100.0f) ? rs->health : 100.0f;
				s->equipped_tool_kind = rs->equipped_tool_kind;
				hw_rcc_arms_set_hold(&s->arms, rs->equipped_tool_kind != RCC_TOOL_NONE, HW_RCC_HAND_RIGHT);
				memcpy(s->arms.shoulder, s->arms.shoulder_target, sizeof(s->arms.shoulder)); // restored, not slewed
				s->has_pos = 1;
				player_cache_put_locked(st, acct_id, rs->username, rs->display_name, "");
				rs->used = 0;
			}
		}
		s->last_rx_us = now_us(CLOCK_MONOTONIC);
		room->active_players++;
		room->empty_since_us = 0;
		room->ever_joined = 1;
		conn->app_ud = s;
		room_console_push_locked(room, 0u, "player #%u joined (slot=%u, active=%zu/%zu)", s->id, s->player_slot,
		                         room->active_players, room->max_players);
		unsigned sid = s->id;
		uint64_t join_lobby_id = room->lobby_id;
		int64_t join_acct_id = acct_id;
		char join_uname[64] = "";
		if (join_acct_id != 0) {
			char dtmp[64] = "", htmp[128] = "";
			(void)player_cache_get_locked(st, join_acct_id, join_uname, dtmp, htmp);
		}
		size_t cur_players = room->active_players;
		size_t max_players = room->max_players;
		char rid_log[33];
		char place_log[128];
		snprintf(rid_log, sizeof(rid_log), "%s", room->id);
		snprintf(place_log, sizeof(place_log), "%s", room->place_name);
		rcc_presence_snap psnap = presence_collect_locked(st, room->place_name);
		pthread_mutex_unlock(&st->mu);
		if (st->engine_ready && join_lobby_id && join_acct_id != 0) {
			engine_enqueue_evt(st, 1u, join_lobby_id, (uint64_t)join_acct_id, 0, 0.0f, 0.0f, 0.0f, 0.0f, join_uname);
		}
		presence_enqueue(st, psnap);

		HW_INFO("rcc", "#%u attached to room %s (place=%s, players=%zu/%zu, ip=%s)", sid, rid_log, place_log,
		        cur_players, max_players, conn->client_ip ? conn->client_ip : "-");
		return 1;
	}

	rcc_session *s = conn->app_ud;
	if (!s) return 0;

	if (frame->opcode == HW_APP_WS_TEXT || frame->opcode == HW_APP_WS_BINARY || frame->opcode == HW_APP_WS_PONG) {
		s->last_rx_us = now_us(CLOCK_MONOTONIC);
	}
	if (frame->opcode == HW_APP_WS_TEXT) {
		session_handle_text(s, frame->data, frame->len);
		return 1;
	}
	if (frame->opcode == HW_APP_WS_BINARY) {
		session_handle_binary(s, frame->data, frame->len);
		return 1;
	}
	if (frame->opcode == HW_APP_WS_CLOSE) {
		conn->app_ud = NULL;
		pthread_mutex_lock(&st->mu);
		rcc_room *room = s->room;
		unsigned sid = s->id;
		uint64_t leave_lobby_id = room ? room->lobby_id : 0;
		int64_t leave_acct_id = s->account_id;
		int was_ready = s->ready;
		rcc_presence_snap psnap = {0, 0, 0};
		rcc_room_deferred def;
		memset(&def, 0, sizeof(def));
		rcc_peer_snap bcast_peers[RCC_PEER_MAX_BCAST];
		size_t n_bcast = 0;
		uint32_t gone_slot = s->player_slot;
		int was_synced = s->peers_synced;
		s->peers_synced = 0;
		if (room) {
			char place_copy[128];
			snprintf(place_copy, sizeof(place_copy), "%s", room->place_name);
			if (was_synced) {
				n_bcast = room_collect_other_peers_locked(st, room, s, bcast_peers, RCC_PEER_MAX_BCAST);
			}
			(void)hw_rcc_aoi_player_remove(&room->aoi, s->player_slot);
			if (slab_release(room, s) == 0) {
				if (room->active_players > 0) room->active_players--;
				if (was_ready && room->ready_players > 0) room->ready_players--;
			}
			room_console_push_locked(room, 0u, "player #%u left (slot=%u, active=%zu/%zu)", sid, gone_slot,
			                         room->active_players, room->max_players);
			if (room->active_players == 0) {
				room->empty_since_us = now_us(CLOCK_MONOTONIC);
				HW_INFO("rcc", "#%u disconnected; room %s empty, grace=%llus", sid, room->id,
				        (unsigned long long)((room->ever_joined ? RCC_EMPTY_ROOM_GRACE_US : RCC_NEVER_JOINED_REAP_US) /
				                             1000000ULL));
			} else {
				HW_INFO("rcc", "#%u disconnected from room %s (%zu/%zu remaining)", sid, room->id, room->active_players,
				        room->max_players);
			}
			psnap = presence_collect_locked(st, place_copy);
		}
		pthread_mutex_unlock(&st->mu);
		if (st->engine_ready && leave_lobby_id && leave_acct_id != 0) {
			engine_enqueue_evt(st, 2u, leave_lobby_id, (uint64_t)leave_acct_id, 0, 0.0f, 0.0f, 0.0f, 0.0f, NULL);
		}
		if (n_bcast > 0) {
			hw_buf del_pkt = {0};
			if (build_peer_delete_packet(gone_slot, &del_pkt) > 0) {
				for (size_t i = 0; i < n_bcast; i++) {
					session_send_bulk(bcast_peers[i].sess, &del_pkt);
				}
			}
			hw_buf_free(&del_pkt);
		}
		engine_detach_room(st, def.destroy_lobby_id);
		room_deferred_flush(&def);
		presence_enqueue(st, psnap);
		return 1;
	}
	return 1;
}

// ---- Module init & config parsing -------------------------------------------------------------

static void parse_arg_kv(rcc_rooms_state *st, const char *arg) {
	if (!arg || !*arg) return;
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == ',' || *p == ';') p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		if (!eq) break;
		size_t klen = (size_t)(eq - p);
		const char *vstart = eq + 1;
		const char *vend = vstart;
		while (*vend && *vend != ',' && *vend != ';') vend++;
		size_t vlen = (size_t)(vend - vstart);
		if (klen == 10 && strncmp(p, "places_dir", 10) == 0 && vlen > 0 && vlen < sizeof(st->places_dir)) {
			memcpy(st->places_dir, vstart, vlen);
			st->places_dir[vlen] = '\0';
		} else if (klen == 8 && strncmp(p, "data_dir", 8) == 0 && vlen > 0 && vlen < sizeof(st->data_dir)) {
			memcpy(st->data_dir, vstart, vlen);
			st->data_dir[vlen] = '\0';
		} else if (klen == 6 && strncmp(p, "schema", 6) == 0 && vlen > 0 && vlen < sizeof(st->schema_path)) {
			memcpy(st->schema_path, vstart, vlen);
			st->schema_path[vlen] = '\0';
		} else if (klen == 8 && strncmp(p, "template", 8) == 0 && vlen > 0 && vlen < sizeof(st->template_path)) {
			memcpy(st->template_path, vstart, vlen);
			st->template_path[vlen] = '\0';
		} else if (klen == 13 && strncmp(p, "default_place", 13) == 0 && vlen > 0 && vlen < sizeof(st->default_place)) {
			memcpy(st->default_place, vstart, vlen);
			st->default_place[vlen] = '\0';
		} else if (klen == 9 && strncmp(p, "max_rooms", 9) == 0 && vlen > 0) {
			long v = strtol(vstart, NULL, 10);
			if (v > 0 && v <= HW_RCC_MAX_ROOMS) st->max_rooms = (size_t)v;
		} else if (klen == 11 && strncmp(p, "max_players", 11) == 0 && vlen > 0) {
			long v = strtol(vstart, NULL, 10);
			if (v > 0 && v <= HW_RCC_MAX_PLAYERS) st->default_max_players = (size_t)v;
		} else if (klen == 15 && strncmp(p, "place_cache_max", 15) == 0 && vlen > 0) {
			long v = strtol(vstart, NULL, 10);
			if (v > 0 && v <= (long)RCC_PLACE_CACHE_HARD_MAX) st->place_cache_max = (size_t)v;
		} else if (klen == 13 && strncmp(p, "prewarm_rooms", 13) == 0 && vlen > 0) {
			long v = strtol(vstart, NULL, 10);
			if (v >= 0 && v <= (long)RCC_WARM_POOL_MAX) st->prewarm_rooms = (size_t)v;
		}
		p = *vend ? vend + 1 : vend;
	}
}

static void *rcc_rooms_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	rcc_rooms_state *st = calloc(1, sizeof(*st));
	if (!st) {
		set_err(err, err_cap, "oom");
		return NULL;
	}
	pthread_mutex_init(&st->mu, NULL);
	pthread_mutex_init(&st->presence_mu, NULL);
	pthread_cond_init(&st->presence_cv, NULL);
	pthread_mutex_init(&st->engine_mu, NULL);
	pthread_mutex_init(&st->engine_q_mu, NULL);
	pthread_cond_init(&st->engine_cv, NULL);
	st->max_rooms = RCC_DEFAULT_MAX_ROOM;
	st->place_cache_max = RCC_PLACE_CACHE_DEFAULT_MAX;
	st->prewarm_rooms = RCC_PREWARM_DEFAULT_ROOMS;
	if (hw_sys_random(st->ticket_key, sizeof(st->ticket_key)) != 0) {
		pthread_cond_destroy(&st->engine_cv);
		pthread_mutex_destroy(&st->engine_q_mu);
		pthread_mutex_destroy(&st->engine_mu);
		pthread_cond_destroy(&st->presence_cv);
		pthread_mutex_destroy(&st->presence_mu);
		pthread_mutex_destroy(&st->mu);
		free(st);
		set_err(err, err_cap, "CSPRNG failed");
		return NULL;
	}
	if (host) {
		st->pg = host->pg;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
		parse_arg_kv(st, host->arg);
	}

	const char *env_places = getenv("HOLYWISP_RCC_PLACES_DIR");
	const char *env_data = getenv("HOLYWISP_RCC_DATA_DIR");
	const char *env_schema = getenv("HOLYWISP_RCC_SCHEMA");
	const char *env_template = getenv("HOLYWISP_RCC_TEMPLATE");
	const char *env_max = getenv("HOLYWISP_RCC_MAX_ROOMS");
	const char *env_max_players = getenv("HOLYWISP_RCC_MAX_PLAYERS");
	const char *env_def = getenv("HOLYWISP_RCC_DEFAULT_PLACE");
	const char *env_cache_max = getenv("HOLYWISP_RCC_PLACE_CACHE_MAX");
	const char *env_prewarm = getenv("HOLYWISP_RCC_PREWARM_ROOMS");

	if (!st->places_dir[0] && env_places && env_places[0]) {
		snprintf(st->places_dir, sizeof(st->places_dir), "%s", env_places);
	}
	if (!st->data_dir[0] && env_data && env_data[0]) {
		snprintf(st->data_dir, sizeof(st->data_dir), "%s", env_data);
	}
	if (!st->schema_path[0] && env_schema && env_schema[0]) {
		snprintf(st->schema_path, sizeof(st->schema_path), "%s", env_schema);
	}
	if (!st->template_path[0] && env_template && env_template[0]) {
		snprintf(st->template_path, sizeof(st->template_path), "%s", env_template);
	}
	if (!st->default_place[0] && env_def && env_def[0]) {
		snprintf(st->default_place, sizeof(st->default_place), "%s", env_def);
	}
	if (env_max && env_max[0]) {
		long v = strtol(env_max, NULL, 10);
		if (v > 0 && v <= HW_RCC_MAX_ROOMS) st->max_rooms = (size_t)v;
	}
	if (st->default_max_players == 0 && env_max_players && env_max_players[0]) {
		long v = strtol(env_max_players, NULL, 10);
		if (v > 0 && v <= HW_RCC_MAX_PLAYERS) st->default_max_players = (size_t)v;
	}
	if (env_cache_max && env_cache_max[0]) {
		long v = strtol(env_cache_max, NULL, 10);
		if (v > 0 && v <= (long)RCC_PLACE_CACHE_HARD_MAX) st->place_cache_max = (size_t)v;
	}
	if (env_prewarm && env_prewarm[0]) {
		long v = strtol(env_prewarm, NULL, 10);
		if (v >= 0 && v <= (long)RCC_WARM_POOL_MAX) st->prewarm_rooms = (size_t)v;
	}
	if (st->default_max_players == 0) st->default_max_players = HW_RCC_DEFAULT_MAX_PLAYERS;
	if (st->prewarm_rooms > st->max_rooms) st->prewarm_rooms = st->max_rooms;

	st->room_avail_bits[0] = (st->max_rooms >= 64u) ? ~0ULL : ((1ULL << st->max_rooms) - 1ULL);
	st->room_avail_bits[1] = (st->max_rooms > 64u)
	                             ? ((st->max_rooms >= 128u) ? ~0ULL : ((1ULL << (st->max_rooms - 64u)) - 1ULL))
	                             : 0ULL;

	// Pre-warm room slab + AOI pool so early POST /rcc/rooms requests avoid heap churn.
	for (size_t i = 0; i < st->prewarm_rooms; i++) {
		if (warm_res_alloc(&st->warm_pool[st->warm_pool_count], st->default_max_players) != 0) break;
		st->warm_pool_count++;
	}

	if (!st->schema_path[0] && st->data_dir[0]) {
		snprintf(st->schema_path, sizeof(st->schema_path), "%s/schema.json", st->data_dir);
	}
	if (!st->template_path[0] && st->data_dir[0]) {
		snprintf(st->template_path, sizeof(st->template_path), "%s/template.replay", st->data_dir);
	}

	if (st->schema_path[0]) {
		char serr[128] = "";
		if (hw_rcc_schema_load(st->schema_path, &st->schema, serr, sizeof(serr)) == 0) {
			st->schema_loaded = 1;
			HW_INFO("rcc", "loaded schema %s (%zu classes)", st->schema_path, st->schema.class_count);
		} else {
			HW_WARN("rcc", "schema load failed (%s): %s", st->schema_path, serr);
		}
	}
	if (st->template_path[0]) {
		char terr[128] = "";
		if (hw_rcc_replay_load(st->template_path, &st->replay, terr, sizeof(terr)) == 0) {
			st->replay_loaded = 1;
			template_index_services(st);
			HW_INFO("rcc", "loaded template %s (%zu events)", st->template_path, st->replay.count);
		} else {
			HW_WARN("rcc", "template load failed (%s): %s", st->template_path, terr);
		}
	}
	if (st->pg) {
		if (pthread_create(&st->presence_thread, NULL, presence_worker_main, st) == 0) {
			st->presence_running = 1;
		} else {
			HW_WARN("rcc", "failed to start async presence sync thread");
		}
	}
	st->engine_luau_cfg.step_budget = 1000000u;
	st->engine_luau_cfg.mem_limit = 16u * 1024u * 1024u;
	st->engine_luau_cfg.print_cb = luau_log_cb;
	st->engine_luau_cfg.print_ctx = st;
	if (hw_lobby_template_cache_init(&st->lobby_templates, st->places_dir, NULL, NULL, NULL, NULL) == 0) {
		hw_lobby_orch_config ocfg;
		hw_lobby_orch_config_default(&ocfg);
		ocfg.tick_hz = 30u;
		ocfg.tick_budget_us = 16000u;
		ocfg.per_lobby_budget_us = 2000u;
		ocfg.max_lobbies = (uint32_t)(st->max_rooms > 0 ? st->max_rooms : RCC_DEFAULT_MAX_ROOM);
		hw_lobby_script_ops sops = hw_lobby_script_default_ops(&st->engine_luau_cfg);
		hw_lobby_physics_ops pops = hw_lobby_physics_default_ops(NULL);
		if (hw_lobby_orch_init(&st->orch, &ocfg, &st->lobby_templates, &sops, &pops, NULL) == 0) {
			st->engine_ready = 1;
			if (pthread_create(&st->engine_thread, NULL, engine_worker_main, st) == 0) {
				st->engine_running = 1;
			} else {
				HW_WARN("rcc", "failed to start background Luau lobby engine thread");
			}
		} else {
			hw_lobby_template_cache_free(&st->lobby_templates);
			HW_WARN("rcc", "failed to initialize hw_lobby_orch");
		}
	}
	rcc_checkpoint_load(st);
	if (st->default_place[0] && st->places_dir[0] && st->schema_loaded && st->replay_loaded) {
		char rerr[128] = "";
		rcc_create_result cres;
		if (create_room(st, st->default_place, NULL, st->default_max_players, 0, 0, NULL, &cres, rerr, sizeof(rerr)) ==
		    0) {
			HW_INFO("rcc", "pre-created room %s for place %s (%zu instances)", cres.room_id, cres.place_name,
			        cres.join_instances);
		} else {
			HW_WARN("rcc", "default_place %s failed: %s", st->default_place, rerr);
		}
	}
	return st;
}

static void rcc_rooms_destroy(void *state) {
	rcc_rooms_state *st = state;
	if (!st) return;
	if (st->data_dir[0]) {
		(void)rcc_checkpoint_save(st, 1, NULL, NULL);
	} else {
		int any_used = 0;
		pthread_mutex_lock(&st->mu);
		for (size_t i = 0; i < st->max_rooms; i++) {
			if (st->rooms[i].used) {
				any_used = 1;
				break;
			}
		}
		pthread_mutex_unlock(&st->mu);
		if (any_used) (void)rcc_checkpoint_save(st, 1, NULL, NULL);
	}
	if (st->presence_running) {
		pthread_mutex_lock(&st->presence_mu);
		st->presence_stop = 1;
		pthread_cond_signal(&st->presence_cv);
		pthread_mutex_unlock(&st->presence_mu);
		pthread_join(st->presence_thread, NULL);
		st->presence_running = 0;
	}
	if (st->engine_running) {
		pthread_mutex_lock(&st->engine_q_mu);
		st->engine_stop = 1;
		pthread_cond_signal(&st->engine_cv);
		pthread_mutex_unlock(&st->engine_q_mu);
		pthread_join(st->engine_thread, NULL);
		st->engine_running = 0;
	}
	if (st->engine_ready) {
		hw_lobby_orch_free(&st->orch);
		hw_lobby_template_cache_free(&st->lobby_templates);
		st->engine_ready = 0;
	}
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->max_rooms; i++) {
		if (st->rooms[i].used) {
			room_clear_locked(st, &st->rooms[i], 0, NULL);
		}
	}
	for (size_t i = 0; i < HW_RCC_MAX_ROOMS; i++) {
		free(st->voice_rooms[i]);
		st->voice_rooms[i] = NULL;
	}
	for (size_t i = 0; i < st->warm_pool_count; i++) {
		warm_res_free(&st->warm_pool[i]);
	}
	st->warm_pool_count = 0;
	rcc_place_template *cur = st->place_lru_head;
	st->place_lru_head = NULL;
	st->place_lru_tail = NULL;
	st->place_cache_count = 0;
	pthread_mutex_unlock(&st->mu);
	while (cur) {
		rcc_place_template *next = cur->lru_next;
		place_template_free(cur);
		cur = next;
	}
	hw_rcc_replay_free(&st->replay);
	hw_rcc_schema_free(&st->schema);
	pthread_cond_destroy(&st->engine_cv);
	pthread_mutex_destroy(&st->engine_q_mu);
	pthread_mutex_destroy(&st->engine_mu);
	pthread_cond_destroy(&st->presence_cv);
	pthread_mutex_destroy(&st->presence_mu);
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module K_RCC_ROOMS_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "rcc_rooms",
    .default_mounts = {"/rcc/rooms", "/rcc/places", "/rcc/internal", "/rcc/voice", "/wt-relay"},
    .default_mount_count = 5,
    .init = rcc_rooms_init,
    .on_http = rcc_rooms_on_http,
    .on_ws = rcc_rooms_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = rcc_rooms_destroy,
};

const hw_app_module *hw_app_rcc_rooms_v1(void) {
	return &K_RCC_ROOMS_MODULE;
}
