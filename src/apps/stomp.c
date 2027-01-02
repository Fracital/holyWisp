/*
 * apps/stomp.c - Native C11 STomp backend (`use stomp;`) retiring Node /opt/stomp on terp.
 *
 * Implements 1:1 wire parity with powerMouse's `demo/syncRelay.js` plus health/status and
 * Page Bundle / handoff endpoints:
 *   - GET  /stomp/health, /api/status
 *   - POST /stomp/pb, /_pb
 *   - GET/HEAD /stomp/handoff/<kind>/<token>, /_ho/<kind>/<token>
 *   - POST /stomp/sync-relay (16 MiB limit, gzip/deflate/br/zstd decode, per-hop Set-Cookie,
 *                             redirect semantics, holyWisp WARP egress hook)
 *   - POST /stomp/sync-relay/held/<token>  (stores script body + Content-Type, 30s TTL, 409/503/204)
 *   - GET/HEAD /stomp/sync-relay/held/<token> (returns body + Content-Type + no-store, or 404/405)
 */
#include "holywisp/app.h"
#include "holywisp/base64.h"
#include "holywisp/net.h"
#include "holywisp/sys.h"

#include "../server/stomp_edge.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#define STOMP_HELD_MAX      512
#define STOMP_HELD_TTL_SEC  30
#define STOMP_MAX_PAYLOAD   (16u * 1024u * 1024u)
#define STOMP_MAX_HDR_BYTES (256u * 1024u)
#define STOMP_RELAY_TIMEOUT 25000
#define STOMP_MAX_REDIRECTS 20
#define STOMP_MAX_REQ_HDRS  256

typedef struct stomp_held_slot {
	char token[65];
	char content_type[128];
	uint8_t *body;
	size_t body_len;
	int64_t expires_sec;
	int used;
} stomp_held_slot;

typedef struct stomp_state {
	int64_t started_sec;
	_Atomic uint64_t requests;
	pthread_mutex_t mu;
	stomp_held_slot held[STOMP_HELD_MAX];
	stomp_held_slot held_tor[STOMP_HELD_MAX];
	int (*warp_mark_socket)(void *warp_ud, int fd, int v6, const char *host);
	void *warp_ud;
} stomp_state;

/* ---- Growable byte buffer ---- */

typedef struct stomp_sb {
	uint8_t *data;
	size_t len;
	size_t cap;
	int err;
} stomp_sb;

static void sb_free(stomp_sb *sb) {
	free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
	sb->err = 0;
}

static int sb_reserve(stomp_sb *sb, size_t extra, size_t limit) {
	if (sb->err) return -1;
	if (extra > limit || sb->len > limit - extra) {
		sb->err = 1;
		return -1;
	}
	size_t need = sb->len + extra;
	if (need <= sb->cap) return 0;
	size_t ncap = sb->cap ? sb->cap * 2 : 1024;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
	if (ncap > limit) ncap = limit;
	uint8_t *nb = realloc(sb->data, ncap);
	if (!nb) {
		sb->err = 1;
		return -1;
	}
	sb->data = nb;
	sb->cap = ncap;
	return 0;
}

static int sb_append(stomp_sb *sb, const void *src, size_t n, size_t limit) {
	if (n == 0) return sb->err ? -1 : 0;
	if (sb_reserve(sb, n, limit) != 0) return -1;
	memcpy(sb->data + sb->len, src, n);
	sb->len += n;
	return 0;
}

static int sb_append_str(stomp_sb *sb, const char *s, size_t limit) {
	return sb_append(sb, s, strlen(s), limit);
}

static int sb_append_ch(stomp_sb *sb, char c, size_t limit) {
	return sb_append(sb, &c, 1, limit);
}

static int sb_append_json_str(stomp_sb *sb, const char *s, size_t n, size_t limit) {
	if (sb_append_ch(sb, '"', limit) != 0) return -1;
	size_t start = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		const char *esc = NULL;
		size_t elen = 0;
		char ubuf[7];
		switch (c) {
		case '"':
			esc = "\\\"";
			elen = 2;
			break;
		case '\\':
			esc = "\\\\";
			elen = 2;
			break;
		case '\b':
			esc = "\\b";
			elen = 2;
			break;
		case '\f':
			esc = "\\f";
			elen = 2;
			break;
		case '\n':
			esc = "\\n";
			elen = 2;
			break;
		case '\r':
			esc = "\\r";
			elen = 2;
			break;
		case '\t':
			esc = "\\t";
			elen = 2;
			break;
		default:
			if (c < 0x20) {
				static const char hex[] = "0123456789abcdef";
				ubuf[0] = '\\';
				ubuf[1] = 'u';
				ubuf[2] = '0';
				ubuf[3] = '0';
				ubuf[4] = hex[c >> 4];
				ubuf[5] = hex[c & 0x0f];
				esc = ubuf;
				elen = 6;
			}
			break;
		}
		if (esc) {
			if (i > start && sb_append(sb, s + start, i - start, limit) != 0) return -1;
			if (sb_append(sb, esc, elen, limit) != 0) return -1;
			start = i + 1;
		}
	}
	if (n > start && sb_append(sb, s + start, n - start, limit) != 0) return -1;
	return sb_append_ch(sb, '"', limit);
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		size_t n = strlen(line);
		if (n >= HW_APP_MAX_HDR_LINE) n = HW_APP_MAX_HDR_LINE - 1;
		char *dst = resp->extra_headers[resp->extra_header_count++];
		memcpy(dst, line, n);
		dst[n] = '\0';
	}
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int64_t now_mono_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static int valid_held_token(const char *tok) {
	if (!tok) return 0;
	size_t n = strlen(tok);
	if (n < 8 || n > 64) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = tok[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return 0;
	}
	return 1;
}

typedef struct stomp_lit {
	const char *s;
	size_t len;
} stomp_lit;

#define STOMP_LIT(x) {x, sizeof(x) - 1}

// Restrict stored Content-Type to a safe allowlist to prevent stored XSS (e.g. text/html, image/svg+xml).
static const char *sanitize_held_content_type(const char *ct) {
	if (!ct || !*ct) return "application/octet-stream";
	while (*ct == ' ' || *ct == '\t') ct++;
	const char *semi = strchr(ct, ';');
	size_t len = semi ? (size_t)(semi - ct) : strlen(ct);
	while (len > 0 && (ct[len - 1] == ' ' || ct[len - 1] == '\t')) len--;
	static const stomp_lit allowed[] = {
	    STOMP_LIT("text/javascript"),
	    STOMP_LIT("application/javascript"),
	    STOMP_LIT("text/plain"),
	    STOMP_LIT("application/octet-stream"),
	};
	for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		if (len == allowed[i].len && strncasecmp(ct, allowed[i].s, len) == 0) return allowed[i].s;
	}
	return "application/octet-stream";
}

// Safe allowlist for HTTP handoff Content-Type (prevents stored XSS like text/html or image/svg+xml).
static const char *sanitize_handoff_ct(const char *ct, uint32_t kind) {
	if (ct && *ct) {
		while (*ct == ' ' || *ct == '\t') ct++;
		const char *semi = strchr(ct, ';');
		size_t len = semi ? (size_t)(semi - ct) : strlen(ct);
		while (len > 0 && (ct[len - 1] == ' ' || ct[len - 1] == '\t')) len--;
		if ((len > 6 && strncasecmp(ct, "video/", 6) == 0) || (len > 6 && strncasecmp(ct, "audio/", 6) == 0)) {
			// Verify no CR/LF/control chars anywhere in header value (including parameters after ';').
			int ok = 1;
			for (size_t i = 0; i < len; i++) {
				unsigned char ch = (unsigned char)ct[i];
				if (ch < 0x21 || ch > 0x7e) {
					ok = 0;
					break;
				}
			}
			for (const unsigned char *p = (const unsigned char *)ct; ok && *p; p++) {
				if (*p < 0x20 || *p == 0x7f) ok = 0;
			}
			if (ok) return ct;
		}
		static const stomp_lit allowed[] = {
		    STOMP_LIT("application/wasm"),         STOMP_LIT("application/javascript"),        STOMP_LIT("text/javascript"),
		    STOMP_LIT("application/octet-stream"), STOMP_LIT("application/vnd.apple.mpegurl"), STOMP_LIT("application/dash+xml"),
		};
		for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
			if (len == allowed[i].len && strncasecmp(ct, allowed[i].s, len) == 0) return allowed[i].s;
		}
	}
	switch (kind) {
	case HW_STOMP_HANDOFF_WASM:
		return "application/wasm";
	case HW_STOMP_HANDOFF_WORKER:
		return "application/javascript; charset=utf-8";
	default:
		return "application/octet-stream";
	}
}

// Extract a flat JSON string field `"key":"value"` from small handoff metadata JSON.
static int meta_json_str(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !*json || !key || !out || cap < 2) return 0;
	size_t klen = strlen(key);
	char pat[64];
	if (klen + 3 > sizeof(pat)) return 0;
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[klen + 1] = '"';
	pat[klen + 2] = '\0';
	int pn = (int)(klen + 2);
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p += pn;
	while (*p == ' ' || *p == '\t' || *p == ':') p++;
	if (*p != '"') return 0;
	p++;
	size_t n = 0;
	while (*p && *p != '"' && n + 1 < cap) {
		if (*p == '\\' && p[1]) p++;
		unsigned char ch = (unsigned char)*p++;
		if (ch < 0x20 || ch == 0x7f) return 0; // reject header-injection chars
		out[n++] = (char)ch;
	}
	if (*p != '"') return 0;
	out[n] = '\0';
	return n > 0;
}

static int drain_handoff_fd(int fd, uint8_t **out_buf, size_t *out_len) {
	*out_buf = NULL;
	*out_len = 0;
	uint8_t *buf = NULL;
	size_t len = 0, cap = 0;
	int64_t t0 = now_mono_ms();
	for (;;) {
		uint8_t tmp[16384];
		ssize_t n = read(fd, tmp, sizeof(tmp));
		if (n > 0) {
			if (len + (size_t)n > STOMP_MAX_PAYLOAD) {
				free(buf);
				return -1;
			}
			if (len + (size_t)n > cap) {
				size_t ncap = cap ? cap * 2 : 32768;
				while (ncap < len + (size_t)n) ncap *= 2;
				if (ncap > STOMP_MAX_PAYLOAD) ncap = STOMP_MAX_PAYLOAD;
				uint8_t *nb = realloc(buf, ncap);
				if (!nb) {
					free(buf);
					return -1;
				}
				buf = nb;
				cap = ncap;
			}
			memcpy(buf + len, tmp, (size_t)n);
			len += (size_t)n;
			continue;
		}
		if (n == 0) break;
		if (errno == EINTR) continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			int64_t elapsed_ms = now_mono_ms() - t0;
			if (elapsed_ms >= 5000) {
				free(buf);
				return -1;
			}
			struct pollfd pfd = {.fd = fd, .events = POLLIN};
			int pr = poll(&pfd, 1, (int)(5000 - elapsed_ms));
			if (pr <= 0) {
				free(buf);
				return -1;
			}
			continue;
		}
		free(buf);
		return -1;
	}
	*out_buf = buf;
	*out_len = len;
	return 0;
}

static void expire_held_slots_locked(stomp_held_slot *slots, int64_t now) {
	for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
		if (slots[i].used && slots[i].expires_sec <= now) {
			free(slots[i].body);
			memset(&slots[i], 0, sizeof(slots[i]));
		}
	}
}

static void expire_held_locked(stomp_state *st, int64_t now) {
	expire_held_slots_locked(st->held, now);
	expire_held_slots_locked(st->held_tor, now);
}

static int handle_held_load(stomp_state *st, stomp_held_slot *slots, const char *token, const hw_app_http_req *req,
                            hw_app_http_resp *resp) {
	atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
	add_hdr(resp, "Cache-Control: no-store");
	add_hdr(resp, "X-Content-Type-Options: nosniff");
	if (!valid_held_token(token)) {
		resp->status = 404;
		return 1;
	}
	int64_t now = (int64_t)time(NULL);
	if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
		if (!req->body || req->body_len == 0) {
			resp->status = 400;
			return 1;
		}
		if (req->body_len > STOMP_MAX_PAYLOAD) {
			resp->status = 413;
			return 1;
		}
		pthread_mutex_lock(&st->mu);
		expire_held_slots_locked(slots, now);
		stomp_held_slot *empty = NULL;
		for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
			if (slots[i].used && strcmp(slots[i].token, token) == 0) {
				pthread_mutex_unlock(&st->mu);
				resp->status = 409;
				return 1;
			}
			if (!slots[i].used && !empty) empty = &slots[i];
		}
		if (!empty) {
			pthread_mutex_unlock(&st->mu);
			resp->status = 503;
			return 1;
		}
		uint8_t *copy = malloc(req->body_len);
		if (!copy) {
			pthread_mutex_unlock(&st->mu);
			resp->status = 503;
			return 1;
		}
		memcpy(copy, req->body, req->body_len);
		snprintf(empty->token, sizeof(empty->token), "%s", token);
		const char *ct = sanitize_held_content_type(req_hdr(req, "Content-Type"));
		snprintf(empty->content_type, sizeof(empty->content_type), "%s", ct);
		empty->body = copy;
		empty->body_len = req->body_len;
		empty->expires_sec = now + STOMP_HELD_TTL_SEC;
		empty->used = 1;
		pthread_mutex_unlock(&st->mu);
		resp->status = 204;
		return 1;
	}
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		resp->status = 405;
		return 1;
	}
	pthread_mutex_lock(&st->mu);
	expire_held_slots_locked(slots, now);
	for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
		if (slots[i].used && strcmp(slots[i].token, token) == 0) {
			if (!slots[i].body || slots[i].body_len == 0) {
				pthread_mutex_unlock(&st->mu);
				resp->status = 404;
				return 1;
			}
			resp->status = 200;
			snprintf(resp->content_type, sizeof(resp->content_type), "%s", slots[i].content_type);
			if (strcmp(req->method, "HEAD") == 0) {
				resp->has_head_len = 1;
				resp->head_content_length = slots[i].body_len;
				pthread_mutex_unlock(&st->mu);
				return 1;
			}
			if (hw_app_http_resp_set_body(resp, slots[i].body, slots[i].body_len) != 0) {
				pthread_mutex_unlock(&st->mu);
				hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
				return 1;
			}
			pthread_mutex_unlock(&st->mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&st->mu);
	resp->status = 404;
	return 1;
}

/* ---- Sync relay helpers: base64 decode, JSON parser, URL parser, decompressors ---- */

static const int8_t STOMP_B64_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, -1, -1, -1, -1, -1, -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
    45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static const int8_t STOMP_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static uint8_t *b64_decode(const char *s, size_t len, size_t *out_len) {
	*out_len = 0;
	size_t max_out = (len / 4 + 1) * 3;
	if (max_out > STOMP_MAX_PAYLOAD + 3) max_out = STOMP_MAX_PAYLOAD + 3;
	uint8_t *out = malloc(max_out ? max_out : 1);
	if (!out) return NULL;
	uint32_t acc = 0;
	int bits = 0;
	size_t n = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '=') break;
		int v = STOMP_B64_VAL[c];
		if (v < 0) continue;
		acc = (acc << 6) | (uint32_t)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= STOMP_MAX_PAYLOAD) {
				free(out);
				return NULL;
			}
			out[n++] = (uint8_t)((acc >> bits) & 0xffu);
		}
	}
	*out_len = n;
	return out;
}

static void json_skip_ws(const char **pp, const char *end) {
	const char *p = *pp;
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	*pp = p;
}

static int hex4(const char *p, const char *end, uint32_t *out) {
	if (end - p < 4) return -1;
	int d0 = STOMP_HEX_VAL[(unsigned char)p[0]];
	int d1 = STOMP_HEX_VAL[(unsigned char)p[1]];
	int d2 = STOMP_HEX_VAL[(unsigned char)p[2]];
	int d3 = STOMP_HEX_VAL[(unsigned char)p[3]];
	if ((d0 | d1 | d2 | d3) < 0) return -1;
	*out = ((uint32_t)d0 << 12) | ((uint32_t)d1 << 8) | ((uint32_t)d2 << 4) | (uint32_t)d3;
	return 0;
}

static int append_utf8(stomp_sb *sb, uint32_t cp, size_t limit) {
	if (cp < 0x80) {
		return sb_append_ch(sb, (char)cp, limit);
	}
	if (cp < 0x800) {
		uint8_t b[2] = {(uint8_t)(0xc0u | (cp >> 6)), (uint8_t)(0x80u | (cp & 0x3fu))};
		return sb_append(sb, b, 2, limit);
	}
	if (cp < 0x10000) {
		uint8_t b[3] = {(uint8_t)(0xe0u | (cp >> 12)), (uint8_t)(0x80u | ((cp >> 6) & 0x3fu)),
		                (uint8_t)(0x80u | (cp & 0x3fu))};
		return sb_append(sb, b, 3, limit);
	}
	uint8_t b[4] = {(uint8_t)(0xf0u | (cp >> 18)), (uint8_t)(0x80u | ((cp >> 12) & 0x3fu)),
	                (uint8_t)(0x80u | ((cp >> 6) & 0x3fu)), (uint8_t)(0x80u | (cp & 0x3fu))};
	return sb_append(sb, b, 4, limit);
}

static int json_parse_string(const char **pp, const char *end, stomp_sb *out, size_t limit) {
	json_skip_ws(pp, end);
	const char *p = *pp;
	if (p >= end || *p != '"') return -1;
	p++;
	const char *run = p;
	while (p < end && *p != '"') {
		unsigned char c = (unsigned char)*p;
		if (c == '\\') {
			if (p > run && sb_append(out, run, (size_t)(p - run), limit) != 0) return -1;
			p++;
			if (p >= end) return -1;
			char esc = *p++;
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				if (sb_append_ch(out, esc, limit) != 0) return -1;
				break;
			case 'b':
				if (sb_append_ch(out, '\b', limit) != 0) return -1;
				break;
			case 'f':
				if (sb_append_ch(out, '\f', limit) != 0) return -1;
				break;
			case 'n':
				if (sb_append_ch(out, '\n', limit) != 0) return -1;
				break;
			case 'r':
				if (sb_append_ch(out, '\r', limit) != 0) return -1;
				break;
			case 't':
				if (sb_append_ch(out, '\t', limit) != 0) return -1;
				break;
			case 'u': {
				uint32_t cp = 0;
				if (hex4(p, end, &cp) != 0) return -1;
				p += 4;
				if (cp >= 0xd800u && cp <= 0xdbffu && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
					uint32_t lo = 0;
					if (hex4(p + 2, end, &lo) == 0 && lo >= 0xdc00u && lo <= 0xdfffu) {
						cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
						p += 6;
					}
				}
				if (append_utf8(out, cp, limit) != 0) return -1;
				break;
			}
			default:
				return -1;
			}
			run = p;
		} else if (c < 0x20) {
			return -1;
		} else {
			p++;
		}
	}
	if (p >= end || *p != '"') return -1;
	if (p > run && sb_append(out, run, (size_t)(p - run), limit) != 0) return -1;
	*pp = p + 1;
	return 0;
}

static int json_skip_value(const char **pp, const char *end, int depth) {
	if (depth > 32) return -1;
	json_skip_ws(pp, end);
	const char *p = *pp;
	if (p >= end) return -1;
	if (*p == '"') {
		stomp_sb tmp = {0};
		int rc = json_parse_string(&p, end, &tmp, STOMP_MAX_PAYLOAD);
		sb_free(&tmp);
		*pp = p;
		return rc;
	}
	if (*p == '{') {
		p++;
		json_skip_ws(&p, end);
		if (p < end && *p == '}') {
			*pp = p + 1;
			return 0;
		}
		for (;;) {
			stomp_sb k = {0};
			if (json_parse_string(&p, end, &k, STOMP_MAX_PAYLOAD) != 0) {
				sb_free(&k);
				return -1;
			}
			sb_free(&k);
			json_skip_ws(&p, end);
			if (p >= end || *p != ':') return -1;
			p++;
			if (json_skip_value(&p, end, depth + 1) != 0) return -1;
			json_skip_ws(&p, end);
			if (p >= end) return -1;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == '}') {
				*pp = p + 1;
				return 0;
			}
			return -1;
		}
	}
	if (*p == '[') {
		p++;
		json_skip_ws(&p, end);
		if (p < end && *p == ']') {
			*pp = p + 1;
			return 0;
		}
		for (;;) {
			if (json_skip_value(&p, end, depth + 1) != 0) return -1;
			json_skip_ws(&p, end);
			if (p >= end) return -1;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == ']') {
				*pp = p + 1;
				return 0;
			}
			return -1;
		}
	}
	if (end - p >= 4 && strncmp(p, "true", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	if (end - p >= 5 && strncmp(p, "false", 5) == 0) {
		*pp = p + 5;
		return 0;
	}
	if (end - p >= 4 && strncmp(p, "null", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	// Number
	if (*p == '-') p++;
	if (p >= end || !isdigit((unsigned char)*p)) return -1;
	while (p < end && isdigit((unsigned char)*p)) p++;
	if (p < end && *p == '.') {
		p++;
		if (p >= end || !isdigit((unsigned char)*p)) return -1;
		while (p < end && isdigit((unsigned char)*p)) p++;
	}
	if (p < end && (*p == 'e' || *p == 'E')) {
		p++;
		if (p < end && (*p == '+' || *p == '-')) p++;
		if (p >= end || !isdigit((unsigned char)*p)) return -1;
		while (p < end && isdigit((unsigned char)*p)) p++;
	}
	*pp = p;
	return 0;
}

typedef struct sr_header {
	char *name;
	char *value;
} sr_header;

typedef struct sr_hdr_list {
	sr_header *items;
	size_t count;
	size_t cap;
} sr_hdr_list;

static void hdr_list_free(sr_hdr_list *hl) {
	for (size_t i = 0; i < hl->count; i++) {
		free(hl->items[i].name);
		free(hl->items[i].value);
	}
	free(hl->items);
	hl->items = NULL;
	hl->count = 0;
	hl->cap = 0;
}

static int hdr_list_add(sr_hdr_list *hl, const char *name, size_t nlen, const char *val, size_t vlen) {
	if (hl->count == hl->cap) {
		size_t ncap = hl->cap ? hl->cap * 2 : 16;
		sr_header *ni = realloc(hl->items, ncap * sizeof(*ni));
		if (!ni) return -1;
		hl->items = ni;
		hl->cap = ncap;
	}
	char *kn = malloc(nlen + 1);
	char *kv = malloc(vlen + 1);
	if (!kn || !kv) {
		free(kn);
		free(kv);
		return -1;
	}
	memcpy(kn, name, nlen);
	kn[nlen] = '\0';
	memcpy(kv, val, vlen);
	kv[vlen] = '\0';
	hl->items[hl->count].name = kn;
	hl->items[hl->count].value = kv;
	hl->count++;
	return 0;
}

static int hdr_is_dropped(const char *name) {
	static const stomp_lit dropped[] = {
	    STOMP_LIT("connection"), STOMP_LIT("keep-alive"), STOMP_LIT("transfer-encoding"), STOMP_LIT("upgrade"),
	    STOMP_LIT("te"),         STOMP_LIT("trailer"),    STOMP_LIT("host"),              STOMP_LIT("content-length"),
	};
	size_t n = strlen(name);
	for (size_t i = 0; i < sizeof(dropped) / sizeof(dropped[0]); i++) {
		if (n == dropped[i].len && strncasecmp(name, dropped[i].s, n) == 0) return 1;
	}
	return n >= 6 && strncasecmp(name, "proxy-", 6) == 0;
}

static int hdr_is_body_header(const char *name) {
	return strcasecmp(name, "content-type") == 0 || strcasecmp(name, "content-encoding") == 0 ||
	       strcasecmp(name, "content-language") == 0 || strcasecmp(name, "content-location") == 0;
}

static const unsigned char STOMP_TCHAR_LUT[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 1, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1, 0,
};

static int valid_http_token(const char *s) {
	if (!s || !*s) return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (!STOMP_TCHAR_LUT[*p]) return 0;
	}
	return 1;
}

static int has_crlf(const char *s) {
	for (; *s; s++) {
		if (*s == '\r' || *s == '\n' || *s == '\0') return 1;
	}
	return 0;
}

#ifdef HW_HAVE_OPENSSL
static int is_ip_literal(const char *host) {
	struct in_addr a4;
	struct in6_addr a6;
	return inet_pton(AF_INET, host, &a4) == 1 || inet_pton(AF_INET6, host, &a6) == 1;
}
#endif

typedef struct stomp_url {
	int secure;
	char host[256];
	char host_hdr[272];
	char origin[300];
	uint16_t port;
	char path_query[4096];
	char href[4400];
} stomp_url;

static void url_build_strings(stomp_url *u) {
	int def_port = u->secure ? 443 : 80;
	int v6 = strchr(u->host, ':') != NULL;
	if (u->port == def_port) {
		snprintf(u->host_hdr, sizeof(u->host_hdr), v6 ? "[%s]" : "%s", u->host);
	} else {
		snprintf(u->host_hdr, sizeof(u->host_hdr), v6 ? "[%s]:%u" : "%s:%u", u->host, (unsigned)u->port);
	}
	snprintf(u->origin, sizeof(u->origin), "%s://%s", u->secure ? "https" : "http", u->host_hdr);
	if (!u->path_query[0]) snprintf(u->path_query, sizeof(u->path_query), "/");
	snprintf(u->href, sizeof(u->href), "%s%s", u->origin, u->path_query);
}

static int url_parse(const char *raw, stomp_url *out, char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	const char *p = raw;
	while (*p == ' ' || *p == '\t') p++;
	if (strncasecmp(p, "https://", 8) == 0) {
		out->secure = 1;
		out->port = 443;
		p += 8;
	} else if (strncasecmp(p, "http://", 7) == 0) {
		out->secure = 0;
		out->port = 80;
		p += 7;
	} else {
		snprintf(err, err_cap, "not an http: or https: URL");
		return -1;
	}
	const char *auth_end = p;
	while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') auth_end++;
	// Strip userinfo if present (host starts after last '@')
	const char *at = NULL;
	for (const char *q = p; q < auth_end; q++) {
		if (*q == '@') at = q;
	}
	const char *hstart = at ? at + 1 : p;
	if (hstart >= auth_end) {
		snprintf(err, err_cap, "invalid URL host");
		return -1;
	}
	if (*hstart == '[') {
		const char *rb = memchr(hstart, ']', (size_t)(auth_end - hstart));
		if (!rb || rb == hstart + 1) {
			snprintf(err, err_cap, "invalid IPv6 host");
			return -1;
		}
		size_t hlen = (size_t)(rb - (hstart + 1));
		if (hlen >= sizeof(out->host)) {
			snprintf(err, err_cap, "host too long");
			return -1;
		}
		memcpy(out->host, hstart + 1, hlen);
		out->host[hlen] = '\0';
		const char *after = rb + 1;
		if (after < auth_end) {
			if (*after != ':') {
				snprintf(err, err_cap, "invalid URL port");
				return -1;
			}
			char pbuf[16];
			size_t plen = (size_t)(auth_end - (after + 1));
			if (plen == 0 || plen >= sizeof(pbuf)) {
				snprintf(err, err_cap, "invalid URL port");
				return -1;
			}
			memcpy(pbuf, after + 1, plen);
			pbuf[plen] = '\0';
			long pv = strtol(pbuf, NULL, 10);
			if (pv <= 0 || pv > 65535) {
				snprintf(err, err_cap, "invalid URL port");
				return -1;
			}
			out->port = (uint16_t)pv;
		}
	} else {
		const char *colon = memchr(hstart, ':', (size_t)(auth_end - hstart));
		size_t hlen = colon ? (size_t)(colon - hstart) : (size_t)(auth_end - hstart);
		if (hlen == 0 || hlen >= sizeof(out->host)) {
			snprintf(err, err_cap, "invalid URL host");
			return -1;
		}
		for (size_t i = 0; i < hlen; i++) out->host[i] = (char)tolower((unsigned char)hstart[i]);
		out->host[hlen] = '\0';
		if (colon) {
			char pbuf[16];
			size_t plen = (size_t)(auth_end - (colon + 1));
			if (plen == 0 || plen >= sizeof(pbuf)) {
				snprintf(err, err_cap, "invalid URL port");
				return -1;
			}
			memcpy(pbuf, colon + 1, plen);
			pbuf[plen] = '\0';
			for (size_t i = 0; i < plen; i++) {
				if (!isdigit((unsigned char)pbuf[i])) {
					snprintf(err, err_cap, "invalid URL port");
					return -1;
				}
			}
			long pv = strtol(pbuf, NULL, 10);
			if (pv <= 0 || pv > 65535) {
				snprintf(err, err_cap, "invalid URL port");
				return -1;
			}
			out->port = (uint16_t)pv;
		}
	}
	const char *hash = strchr(auth_end, '#');
	size_t pq_len = hash ? (size_t)(hash - auth_end) : strlen(auth_end);
	if (pq_len == 0) {
		snprintf(out->path_query, sizeof(out->path_query), "/");
	} else if (*auth_end == '?') {
		if (pq_len + 2 > sizeof(out->path_query)) {
			snprintf(err, err_cap, "URL path too long");
			return -1;
		}
		out->path_query[0] = '/';
		memcpy(out->path_query + 1, auth_end, pq_len);
		out->path_query[pq_len + 1] = '\0';
	} else {
		if (pq_len >= sizeof(out->path_query)) {
			snprintf(err, err_cap, "URL path too long");
			return -1;
		}
		memcpy(out->path_query, auth_end, pq_len);
		out->path_query[pq_len] = '\0';
	}
	url_build_strings(out);
	return 0;
}

static int url_resolve(const stomp_url *base, const char *loc, stomp_url *out, char *err, size_t err_cap) {
	if (!loc || !*loc) {
		snprintf(err, err_cap, "a redirect to an invalid URL");
		return -1;
	}
	while (*loc == ' ' || *loc == '\t') loc++;
	if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
		return url_parse(loc, out, err, err_cap);
	}
	if (strstr(loc, "://") != NULL) {
		snprintf(err, err_cap, "a redirect to a non-http URL");
		return -1;
	}
	if (loc[0] == '/' && loc[1] == '/') {
		char full[4600];
		int n = snprintf(full, sizeof(full), "%s:%s", base->secure ? "https" : "http", loc);
		if (n <= 0 || (size_t)n >= sizeof(full)) {
			snprintf(err, err_cap, "redirect URL too long");
			return -1;
		}
		return url_parse(full, out, err, err_cap);
	}
	*out = *base;
	const char *hash = strchr(loc, '#');
	size_t llen = hash ? (size_t)(hash - loc) : strlen(loc);
	if (loc[0] == '/') {
		if (llen >= sizeof(out->path_query)) {
			snprintf(err, err_cap, "redirect URL too long");
			return -1;
		}
		memcpy(out->path_query, loc, llen);
		out->path_query[llen] = '\0';
	} else if (loc[0] == '?') {
		const char *bq = strchr(base->path_query, '?');
		size_t plen = bq ? (size_t)(bq - base->path_query) : strlen(base->path_query);
		if (plen + llen >= sizeof(out->path_query)) {
			snprintf(err, err_cap, "redirect URL too long");
			return -1;
		}
		memcpy(out->path_query, base->path_query, plen);
		memcpy(out->path_query + plen, loc, llen);
		out->path_query[plen + llen] = '\0';
	} else {
		const char *bq = strchr(base->path_query, '?');
		size_t bplen = bq ? (size_t)(bq - base->path_query) : strlen(base->path_query);
		size_t dir_len = 1;
		for (size_t i = 0; i < bplen; i++) {
			if (base->path_query[i] == '/') dir_len = i + 1;
		}
		if (dir_len + llen >= sizeof(out->path_query)) {
			snprintf(err, err_cap, "redirect URL too long");
			return -1;
		}
		memcpy(out->path_query, base->path_query, dir_len);
		memcpy(out->path_query + dir_len, loc, llen);
		out->path_query[dir_len + llen] = '\0';
	}
	url_build_strings(out);
	return 0;
}

/* ---- Dynamic decompression (zlib, brotli, zstd via dlopen) ---- */

typedef struct stomp_z_stream {
	const unsigned char *next_in;
	unsigned int avail_in;
	unsigned long total_in;
	unsigned char *next_out;
	unsigned int avail_out;
	unsigned long total_out;
	const char *msg;
	void *state;
	void *(*zalloc)(void *, unsigned int, unsigned int);
	void (*zfree)(void *, void *);
	void *opaque;
	int data_type;
	unsigned long adler;
	unsigned long reserved;
} stomp_z_stream;

typedef int (*zlib_inflate_init2_fn)(stomp_z_stream *, int, const char *, int);
typedef int (*zlib_inflate_fn)(stomp_z_stream *, int);
typedef int (*zlib_inflate_end_fn)(stomp_z_stream *);

typedef int (*brotli_decompress_fn)(size_t encoded_size, const uint8_t *encoded_buffer, size_t *decoded_size,
                                    uint8_t *decoded_buffer);
typedef void *(*brotli_create_fn)(void *, void *, void *);
typedef void (*brotli_destroy_fn)(void *);
typedef int (*brotli_stream_fn)(void *, size_t *, const uint8_t **, size_t *, uint8_t **, size_t *);

typedef struct zstd_in_buf {
	const void *src;
	size_t size;
	size_t pos;
} zstd_in_buf;

typedef struct zstd_out_buf {
	void *dst;
	size_t size;
	size_t pos;
} zstd_out_buf;

typedef void *(*zstd_create_dctx_fn)(void);
typedef size_t (*zstd_free_dctx_fn)(void *);
typedef size_t (*zstd_decomp_stream_fn)(void *, zstd_out_buf *, zstd_in_buf *);
typedef unsigned (*zstd_is_error_fn)(size_t);

typedef struct stomp_codecs {
	pthread_once_t once;
	zlib_inflate_init2_fn z_init2;
	zlib_inflate_fn z_inflate;
	zlib_inflate_end_fn z_end;
	brotli_create_fn br_create;
	brotli_destroy_fn br_destroy;
	brotli_stream_fn br_stream;
	zstd_create_dctx_fn zstd_create;
	zstd_free_dctx_fn zstd_free;
	zstd_decomp_stream_fn zstd_decomp;
	zstd_is_error_fn zstd_is_err;
} stomp_codecs;

static stomp_codecs g_codecs = {.once = PTHREAD_ONCE_INIT};

static void load_codecs(void) {
	void *lz = dlopen("libz.so.1", RTLD_LAZY | RTLD_LOCAL);
	if (!lz) lz = dlopen("libz.so", RTLD_LAZY | RTLD_LOCAL);
	if (lz) {
		void *s1 = dlsym(lz, "inflateInit2_");
		void *s2 = dlsym(lz, "inflate");
		void *s3 = dlsym(lz, "inflateEnd");
		if (s1 && s2 && s3) {
			memcpy(&g_codecs.z_init2, &s1, sizeof(s1));
			memcpy(&g_codecs.z_inflate, &s2, sizeof(s2));
			memcpy(&g_codecs.z_end, &s3, sizeof(s3));
		}
	}
	void *lb = dlopen("libbrotlidec.so.1", RTLD_LAZY | RTLD_LOCAL);
	if (!lb) lb = dlopen("libbrotlidec.so", RTLD_LAZY | RTLD_LOCAL);
	if (lb) {
		void *s1 = dlsym(lb, "BrotliDecoderCreateInstance");
		void *s2 = dlsym(lb, "BrotliDecoderDestroyInstance");
		void *s3 = dlsym(lb, "BrotliDecoderDecompressStream");
		if (s1 && s2 && s3) {
			memcpy(&g_codecs.br_create, &s1, sizeof(s1));
			memcpy(&g_codecs.br_destroy, &s2, sizeof(s2));
			memcpy(&g_codecs.br_stream, &s3, sizeof(s3));
		}
	}
	void *ls = dlopen("libzstd.so.1", RTLD_LAZY | RTLD_LOCAL);
	if (!ls) ls = dlopen("libzstd.so", RTLD_LAZY | RTLD_LOCAL);
	if (ls) {
		void *s1 = dlsym(ls, "ZSTD_createDCtx");
		void *s2 = dlsym(ls, "ZSTD_freeDCtx");
		void *s3 = dlsym(ls, "ZSTD_decompressStream");
		void *s4 = dlsym(ls, "ZSTD_isError");
		if (s1 && s2 && s3 && s4) {
			memcpy(&g_codecs.zstd_create, &s1, sizeof(s1));
			memcpy(&g_codecs.zstd_free, &s2, sizeof(s2));
			memcpy(&g_codecs.zstd_decomp, &s3, sizeof(s3));
			memcpy(&g_codecs.zstd_is_err, &s4, sizeof(s4));
		}
	}
}

static int decode_zlib(const uint8_t *in, size_t in_len, int wbits, uint8_t **out, size_t *out_len) {
	if (!g_codecs.z_init2) return -1;
	stomp_z_stream zs;
	memset(&zs, 0, sizeof(zs));
	zs.next_in = in;
	zs.avail_in = in_len > UINT_MAX ? UINT_MAX : (unsigned int)in_len;
	if (g_codecs.z_init2(&zs, wbits, "1.2.11", (int)sizeof(zs)) != 0) return -1;
	stomp_sb sb = {0};
	uint8_t chunk[32768];
	int ret = 0;
	for (;;) {
		zs.next_out = chunk;
		zs.avail_out = sizeof(chunk);
		ret = g_codecs.z_inflate(&zs, 2 /* Z_SYNC_FLUSH */);
		size_t produced = sizeof(chunk) - zs.avail_out;
		if (produced > 0 && sb_append(&sb, chunk, produced, STOMP_MAX_PAYLOAD) != 0) {
			g_codecs.z_end(&zs);
			sb_free(&sb);
			return -1;
		}
		if (ret == 1 /* Z_STREAM_END */) break;
		if (ret == 0 /* Z_OK */) {
			if (produced == 0 && zs.avail_in == 0) break;
			continue;
		}
		if (ret == -5 /* Z_BUF_ERROR */ && zs.avail_in == 0) break;
		g_codecs.z_end(&zs);
		sb_free(&sb);
		return -1;
	}
	g_codecs.z_end(&zs);
	*out = sb.data;
	*out_len = sb.len;
	return 0;
}

static int decode_brotli(const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len) {
	if (!g_codecs.br_create) return -1;
	void *state = g_codecs.br_create(NULL, NULL, NULL);
	if (!state) return -1;
	stomp_sb sb = {0};
	uint8_t chunk[32768];
	size_t avail_in = in_len;
	const uint8_t *next_in = in;
	int res = 2; /* BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT */
	for (;;) {
		size_t avail_out = sizeof(chunk);
		uint8_t *next_out = chunk;
		size_t total_out = 0;
		res = g_codecs.br_stream(state, &avail_in, &next_in, &avail_out, &next_out, &total_out);
		size_t produced = sizeof(chunk) - avail_out;
		if (produced > 0 && sb_append(&sb, chunk, produced, STOMP_MAX_PAYLOAD) != 0) {
			g_codecs.br_destroy(state);
			sb_free(&sb);
			return -1;
		}
		if (res == 1 /* SUCCESS */) break;
		if (res == 3 /* NEEDS_MORE_OUTPUT */) continue;
		g_codecs.br_destroy(state);
		sb_free(&sb);
		return -1;
	}
	g_codecs.br_destroy(state);
	*out = sb.data;
	*out_len = sb.len;
	return 0;
}

static int decode_zstd(const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len) {
	if (!g_codecs.zstd_create) return -1;
	void *dctx = g_codecs.zstd_create();
	if (!dctx) return -1;
	stomp_sb sb = {0};
	uint8_t chunk[32768];
	zstd_in_buf zin = {.src = in, .size = in_len, .pos = 0};
	for (;;) {
		zstd_out_buf zout = {.dst = chunk, .size = sizeof(chunk), .pos = 0};
		size_t ret = g_codecs.zstd_decomp(dctx, &zout, &zin);
		if (g_codecs.zstd_is_err(ret)) {
			g_codecs.zstd_free(dctx);
			sb_free(&sb);
			return -1;
		}
		if (zout.pos > 0 && sb_append(&sb, chunk, zout.pos, STOMP_MAX_PAYLOAD) != 0) {
			g_codecs.zstd_free(dctx);
			sb_free(&sb);
			return -1;
		}
		if (ret == 0 && zin.pos == zin.size) break;
		if (zout.pos == 0 && zin.pos == zin.size) break;
	}
	g_codecs.zstd_free(dctx);
	*out = sb.data;
	*out_len = sb.len;
	return 0;
}

static int decode_content_encoding(uint8_t **body, size_t *body_len, const char *encoding, char *err, size_t err_cap) {
	if (!encoding || !*encoding || !*body_len) return 0;
	pthread_once(&g_codecs.once, load_codecs);
	// Collect comma-separated codings (last applied first).
	char codings[8][32];
	size_t ncodings = 0;
	const char *p = encoding;
	while (*p && ncodings < 8) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != ',') p++;
		size_t l = (size_t)(p - s);
		while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t')) l--;
		if (l == 0 || l >= 32) continue;
		char name[32];
		for (size_t i = 0; i < l; i++) name[i] = (char)tolower((unsigned char)s[i]);
		name[l] = '\0';
		if (strcmp(name, "identity") == 0) continue;
		snprintf(codings[ncodings++], 32, "%s", name);
	}
	for (size_t i = ncodings; i > 0; i--) {
		const char *name = codings[i - 1];
		uint8_t *nb = NULL;
		size_t nlen = 0;
		int rc = -1;
		if (strcmp(name, "gzip") == 0 || strcmp(name, "x-gzip") == 0) {
			rc = decode_zlib(*body, *body_len, 16 + 15, &nb, &nlen);
		} else if (strcmp(name, "deflate") == 0) {
			rc = decode_zlib(*body, *body_len, 15, &nb, &nlen);
			if (rc != 0) rc = decode_zlib(*body, *body_len, -15, &nb, &nlen);
		} else if (strcmp(name, "br") == 0) {
			rc = decode_brotli(*body, *body_len, &nb, &nlen);
		} else if (strcmp(name, "zstd") == 0) {
			rc = decode_zstd(*body, *body_len, &nb, &nlen);
		} else {
			// Unknown coding is handed on as it came, matching fetch / syncRelay.js.
			return 0;
		}
		if (rc != 0) {
			free(nb);
			snprintf(err, err_cap, "failed to decode %s body", name);
			return -1;
		}
		free(*body);
		*body = nb;
		*body_len = nlen;
	}
	return 0;
}

/* ---- HTTP/1.1 client over TCP (+ OpenSSL TLS) routed via WARP egress ---- */

typedef struct sr_conn {
	int fd;
#ifdef HW_HAVE_OPENSSL
	SSL_CTX *ctx;
	SSL *ssl;
#endif
	int64_t deadline_ms;
} sr_conn;

static void sr_conn_close(sr_conn *c) {
#ifdef HW_HAVE_OPENSSL
	if (c->ssl) {
		SSL_free(c->ssl);
		c->ssl = NULL;
	}
	if (c->ctx) {
		SSL_CTX_free(c->ctx);
		c->ctx = NULL;
	}
#endif
	if (c->fd >= 0) {
		close(c->fd);
		c->fd = -1;
	}
}

static int sr_wait(sr_conn *c, short events) {
	int64_t rem = c->deadline_ms - now_mono_ms();
	if (rem <= 0) return -1;
	struct pollfd pfd = {.fd = c->fd, .events = events};
	for (;;) {
		int r = poll(&pfd, 1, (int)rem);
		if (r > 0) return 0;
		if (r < 0 && errno == EINTR) {
			rem = c->deadline_ms - now_mono_ms();
			if (rem <= 0) return -1;
			continue;
		}
		return -1;
	}
}

static int sr_write_all(sr_conn *c, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n;
#ifdef HW_HAVE_OPENSSL
		if (c->ssl) {
			int wr = SSL_write(c->ssl, p + off, (int)(len - off > INT_MAX ? INT_MAX : len - off));
			if (wr > 0) {
				off += (size_t)wr;
				continue;
			}
			int se = SSL_get_error(c->ssl, wr);
			if (se == SSL_ERROR_WANT_READ && sr_wait(c, POLLIN) == 0) continue;
			if (se == SSL_ERROR_WANT_WRITE && sr_wait(c, POLLOUT) == 0) continue;
			return -1;
		}
#endif
		n = send(c->fd, p + off, len - off, MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && sr_wait(c, POLLOUT) == 0) continue;
		return -1;
	}
	return 0;
}

static ssize_t sr_read_some(sr_conn *c, uint8_t *buf, size_t cap) {
	for (;;) {
#ifdef HW_HAVE_OPENSSL
		if (c->ssl) {
			int rd = SSL_read(c->ssl, buf, (int)(cap > INT_MAX ? INT_MAX : cap));
			if (rd > 0) return rd;
			int se = SSL_get_error(c->ssl, rd);
			if (se == SSL_ERROR_ZERO_RETURN) return 0;
			if (se == SSL_ERROR_WANT_READ && sr_wait(c, POLLIN) == 0) continue;
			if (se == SSL_ERROR_WANT_WRITE && sr_wait(c, POLLOUT) == 0) continue;
			return -1;
		}
#endif
		ssize_t n = recv(c->fd, buf, cap, 0);
		if (n >= 0) return n;
		if (errno == EINTR) continue;
		if ((errno == EAGAIN || errno == EWOULDBLOCK) && sr_wait(c, POLLIN) == 0) continue;
		return -1;
	}
}

static int allow_loopback_egress(void) {
	const char *a = getenv("STOMP_ALLOW_LOOPBACK");
	const char *b = getenv("WISP_ALLOW_LOOPBACK");
	return (a && strcmp(a, "1") == 0) || (b && strcmp(b, "1") == 0);
}

static int sr_connect(const stomp_state *st, const stomp_url *u, int64_t deadline_ms, sr_conn *out, char *err,
                      size_t err_cap) {
	memset(out, 0, sizeof(*out));
	out->fd = -1;
	out->deadline_ms = deadline_ms;

	char port_str[8];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)u->port);
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(u->host, port_str, &hints, &res) != 0 || !res) {
		snprintf(err, err_cap, "unreachable host");
		return -1;
	}
	int allow_local = allow_loopback_egress();
	int fd = -1;
	int connected_v6 = 0;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		if (!allow_local) {
			enum hw_addr_class cls = hw_addr_classify(ai->ai_addr);
			if (cls != HW_ADDR_PUBLIC) continue;
		}
		fd = hw_sys_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol, 1);
		if (fd < 0) continue;
		int is_v6 = (ai->ai_family == AF_INET6);
		if (st->warp_mark_socket) {
			(void)st->warp_mark_socket(st->warp_ud, fd, is_v6, u->host);
		}
		int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (rc == 0) {
			connected_v6 = is_v6;
			break;
		}
		if (errno == EINPROGRESS) {
			int64_t rem = deadline_ms - now_mono_ms();
			if (rem > 0) {
				struct pollfd pfd = {.fd = fd, .events = POLLOUT};
				if (poll(&pfd, 1, (int)rem) > 0) {
					int so_err = 0;
					socklen_t sl = sizeof(so_err);
					if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &sl) == 0 && so_err == 0) {
						connected_v6 = is_v6;
						break;
					}
				}
			}
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	(void)connected_v6;
	if (fd < 0) {
		snprintf(err, err_cap, allow_local ? "connection refused" : "blocked or unreachable destination");
		return -1;
	}
	out->fd = fd;

	if (u->secure) {
#ifdef HW_HAVE_OPENSSL
		out->ctx = SSL_CTX_new(TLS_client_method());
		if (!out->ctx || SSL_CTX_set_default_verify_paths(out->ctx) != 1) {
			snprintf(err, err_cap, "TLS init failed");
			sr_conn_close(out);
			return -1;
		}
		SSL_CTX_set_verify(out->ctx, SSL_VERIFY_PEER, NULL);
		out->ssl = SSL_new(out->ctx);
		if (!out->ssl) {
			snprintf(err, err_cap, "TLS init failed");
			sr_conn_close(out);
			return -1;
		}
		static const unsigned char alpn[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
		(void)SSL_set_alpn_protos(out->ssl, alpn, sizeof(alpn));
		if (!is_ip_literal(u->host)) {
			(void)SSL_set_tlsext_host_name(out->ssl, u->host);
			X509_VERIFY_PARAM *vp = SSL_get0_param(out->ssl);
			if (vp) X509_VERIFY_PARAM_set1_host(vp, u->host, strlen(u->host));
		} else {
			X509_VERIFY_PARAM *vp = SSL_get0_param(out->ssl);
			if (vp) X509_VERIFY_PARAM_set1_ip_asc(vp, u->host);
		}
		SSL_set_fd(out->ssl, out->fd);
		for (;;) {
			int hr = SSL_connect(out->ssl);
			if (hr == 1) break;
			int se = SSL_get_error(out->ssl, hr);
			if (se == SSL_ERROR_WANT_READ && sr_wait(out, POLLIN) == 0) continue;
			if (se == SSL_ERROR_WANT_WRITE && sr_wait(out, POLLOUT) == 0) continue;
			snprintf(err, err_cap, "TLS handshake failed");
			sr_conn_close(out);
			return -1;
		}
#else
		snprintf(err, err_cap, "TLS not available in this build");
		sr_conn_close(out);
		return -1;
#endif
	}
	return 0;
}

typedef struct sr_parsed_req {
	char url[4400];
	char method[64];
	sr_hdr_list headers;
	uint8_t *body;
	size_t body_len;
	int redirect_mode; // 0 = follow, 1 = manual, 2 = error
} sr_parsed_req;

static void sr_req_free(sr_parsed_req *r) {
	hdr_list_free(&r->headers);
	free(r->body);
	memset(r, 0, sizeof(*r));
}

static int parse_sync_relay_req(const uint8_t *raw, size_t raw_len, sr_parsed_req *out, char *err, size_t err_cap) {
	memset(out, 0, sizeof(*out));
	snprintf(out->method, sizeof(out->method), "GET");
	out->redirect_mode = 0;

	const char *p = (const char *)raw;
	const char *end = p + raw_len;
	json_skip_ws(&p, end);
	if (p >= end || *p != '{') {
		snprintf(err, err_cap, "a bad request: invalid JSON object");
		return -1;
	}
	p++;
	int has_url = 0;
	int has_ae = 0;
	stomp_sb body_b64 = {0};
	int has_body = 0;

	json_skip_ws(&p, end);
	if (p < end && *p == '}') {
		snprintf(err, err_cap, "a bad request: missing url");
		return -1;
	}
	for (;;) {
		stomp_sb key = {0};
		if (json_parse_string(&p, end, &key, 128) != 0) {
			sb_free(&key);
			sb_free(&body_b64);
			sr_req_free(out);
			snprintf(err, err_cap, "a bad request: malformed key");
			return -1;
		}
		if (sb_append_ch(&key, '\0', 129) != 0) {
			sb_free(&key);
			sb_free(&body_b64);
			sr_req_free(out);
			snprintf(err, err_cap, "a bad request: key too long");
			return -1;
		}
		json_skip_ws(&p, end);
		if (p >= end || *p != ':') {
			sb_free(&key);
			sb_free(&body_b64);
			sr_req_free(out);
			snprintf(err, err_cap, "a bad request: expected ':'");
			return -1;
		}
		p++;
		json_skip_ws(&p, end);
		const char *k = (const char *)key.data;
		if (strcmp(k, "url") == 0) {
			stomp_sb val = {0};
			if (json_parse_string(&p, end, &val, sizeof(out->url) - 1) != 0 ||
			    sb_append_ch(&val, '\0', sizeof(out->url)) != 0) {
				sb_free(&val);
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: invalid url");
				return -1;
			}
			snprintf(out->url, sizeof(out->url), "%s", (const char *)val.data);
			sb_free(&val);
			has_url = 1;
		} else if (strcmp(k, "method") == 0) {
			if (p < end && *p == '"') {
				stomp_sb val = {0};
				if (json_parse_string(&p, end, &val, sizeof(out->method) - 1) != 0 ||
				    sb_append_ch(&val, '\0', sizeof(out->method)) != 0) {
					sb_free(&val);
					sb_free(&key);
					sb_free(&body_b64);
					sr_req_free(out);
					snprintf(err, err_cap, "a bad request: invalid method");
					return -1;
				}
				snprintf(out->method, sizeof(out->method), "%s", (const char *)val.data);
				sb_free(&val);
			} else if (json_skip_value(&p, end, 1) != 0) {
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: invalid method");
				return -1;
			}
		} else if (strcmp(k, "body") == 0) {
			if (p < end && *p == '"') {
				sb_free(&body_b64);
				if (json_parse_string(&p, end, &body_b64, STOMP_MAX_PAYLOAD * 2) != 0) {
					sb_free(&key);
					sb_free(&body_b64);
					sr_req_free(out);
					snprintf(err, err_cap, "a bad request: invalid body");
					return -1;
				}
				has_body = 1;
			} else if (json_skip_value(&p, end, 1) != 0) {
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: invalid body");
				return -1;
			}
		} else if (strcmp(k, "redirect") == 0) {
			if (p < end && *p == '"') {
				stomp_sb val = {0};
				if (json_parse_string(&p, end, &val, 32) != 0 || sb_append_ch(&val, '\0', 33) != 0) {
					sb_free(&val);
					sb_free(&key);
					sb_free(&body_b64);
					sr_req_free(out);
					snprintf(err, err_cap, "a bad request: invalid redirect");
					return -1;
				}
				if (strcmp((const char *)val.data, "manual") == 0)
					out->redirect_mode = 1;
				else if (strcmp((const char *)val.data, "error") == 0)
					out->redirect_mode = 2;
				else
					out->redirect_mode = 0;
				sb_free(&val);
			} else if (json_skip_value(&p, end, 1) != 0) {
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: invalid redirect");
				return -1;
			}
		} else if (strcmp(k, "headers") == 0) {
			if (p < end && *p == '[') {
				p++;
				json_skip_ws(&p, end);
				if (p < end && *p == ']') {
					p++;
				} else {
					for (;;) {
						json_skip_ws(&p, end);
						if (p >= end || *p != '[') {
							sb_free(&key);
							sb_free(&body_b64);
							sr_req_free(out);
							snprintf(err, err_cap, "a bad request: a header is not a pair of strings");
							return -1;
						}
						p++;
						stomp_sb hn = {0}, hv = {0};
						if (json_parse_string(&p, end, &hn, 4096) != 0 || sb_append_ch(&hn, '\0', 4097) != 0) {
							sb_free(&hn);
							sb_free(&hv);
							sb_free(&key);
							sb_free(&body_b64);
							sr_req_free(out);
							snprintf(err, err_cap, "a bad request: a header is not a pair of strings");
							return -1;
						}
						json_skip_ws(&p, end);
						if (p >= end || *p != ',') {
							sb_free(&hn);
							sb_free(&hv);
							sb_free(&key);
							sb_free(&body_b64);
							sr_req_free(out);
							snprintf(err, err_cap, "a bad request: a header is not a pair of strings");
							return -1;
						}
						p++;
						if (json_parse_string(&p, end, &hv, 65536) != 0 || sb_append_ch(&hv, '\0', 65537) != 0) {
							sb_free(&hn);
							sb_free(&hv);
							sb_free(&key);
							sb_free(&body_b64);
							sr_req_free(out);
							snprintf(err, err_cap, "a bad request: a header is not a pair of strings");
							return -1;
						}
						json_skip_ws(&p, end);
						if (p >= end || *p != ']') {
							sb_free(&hn);
							sb_free(&hv);
							sb_free(&key);
							sb_free(&body_b64);
							sr_req_free(out);
							snprintf(err, err_cap, "a bad request: a header is not a pair of strings");
							return -1;
						}
						p++;
						const char *hname = (const char *)hn.data;
						const char *hval = (const char *)hv.data;
						if (out->headers.count < STOMP_MAX_REQ_HDRS && !hdr_is_dropped(hname) &&
						    valid_http_token(hname) && !has_crlf(hval)) {
							if (strcasecmp(hname, "accept-encoding") == 0) has_ae = 1;
							if (hdr_list_add(&out->headers, hname, hn.len - 1, hval, hv.len - 1) != 0) {
								sb_free(&hn);
								sb_free(&hv);
								sb_free(&key);
								sb_free(&body_b64);
								sr_req_free(out);
								snprintf(err, err_cap, "out of memory");
								return -1;
							}
						}
						sb_free(&hn);
						sb_free(&hv);
						json_skip_ws(&p, end);
						if (p < end && *p == ',') {
							p++;
							continue;
						}
						if (p < end && *p == ']') {
							p++;
							break;
						}
						sb_free(&key);
						sb_free(&body_b64);
						sr_req_free(out);
						snprintf(err, err_cap, "a bad request: malformed headers list");
						return -1;
					}
				}
			} else if (end - p >= 4 && strncmp(p, "null", 4) == 0) {
				p += 4;
			} else {
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: headers is not a list");
				return -1;
			}
		} else {
			if (json_skip_value(&p, end, 1) != 0) {
				sb_free(&key);
				sb_free(&body_b64);
				sr_req_free(out);
				snprintf(err, err_cap, "a bad request: malformed JSON value");
				return -1;
			}
		}
		sb_free(&key);
		json_skip_ws(&p, end);
		if (p < end && *p == ',') {
			p++;
			continue;
		}
		if (p < end && *p == '}') {
			p++;
			break;
		}
		sb_free(&body_b64);
		sr_req_free(out);
		snprintf(err, err_cap, "a bad request: malformed JSON object");
		return -1;
	}

	if (!has_url) {
		sb_free(&body_b64);
		sr_req_free(out);
		snprintf(err, err_cap, "a bad request: missing url");
		return -1;
	}
	stomp_url check_u;
	char uerr[128] = "";
	if (url_parse(out->url, &check_u, uerr, sizeof(uerr)) != 0) {
		sb_free(&body_b64);
		sr_req_free(out);
		snprintf(err, err_cap, "a bad request: %s", uerr);
		return -1;
	}
	snprintf(out->url, sizeof(out->url), "%s", check_u.href);

	static const char *const norm_methods[] = {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"};
	for (size_t i = 0; i < sizeof(norm_methods) / sizeof(norm_methods[0]); i++) {
		if (strcasecmp(out->method, norm_methods[i]) == 0) {
			snprintf(out->method, sizeof(out->method), "%s", norm_methods[i]);
			break;
		}
	}
	if (!valid_http_token(out->method)) {
		sb_free(&body_b64);
		sr_req_free(out);
		snprintf(err, err_cap, "a bad request: an invalid method");
		return -1;
	}
	if (!has_ae) {
		(void)hdr_list_add(&out->headers, "accept-encoding", 15, "gzip, deflate, br", 17);
	}
	if (has_body && strcmp(out->method, "GET") != 0 && strcmp(out->method, "HEAD") != 0) {
		out->body = b64_decode((const char *)body_b64.data, body_b64.len, &out->body_len);
		if (!out->body) {
			sb_free(&body_b64);
			sr_req_free(out);
			snprintf(err, err_cap, "a bad request: body too large");
			return -1;
		}
	}
	sb_free(&body_b64);
	return 0;
}

typedef struct sr_response {
	int status;
	char status_text[128];
	sr_hdr_list headers;
	uint8_t *body;
	size_t body_len;
	int chunked;
	int has_cl;
	size_t content_length;
	char location[4400];
	char content_encoding[128];
} sr_response;

static void sr_resp_free(sr_response *r) {
	hdr_list_free(&r->headers);
	free(r->body);
	memset(r, 0, sizeof(*r));
}

static int parse_chunked_body(const uint8_t *in, size_t in_len, stomp_sb *out, int *done) {
	*done = 0;
	size_t pos = 0;
	for (;;) {
		const uint8_t *nl = memchr(in + pos, '\n', in_len - pos);
		if (!nl) return 0; // need more data
		size_t line_end = (size_t)(nl - in);
		size_t line_len = line_end - pos;
		if (line_len > 0 && in[pos + line_len - 1] == '\r') line_len--;
		char csz[32];
		size_t csz_len = 0;
		for (size_t i = 0; i < line_len && csz_len + 1 < sizeof(csz); i++) {
			char ch = (char)in[pos + i];
			if (ch == ';' || ch == ' ' || ch == '\t') break;
			if (!isxdigit((unsigned char)ch)) return -1;
			csz[csz_len++] = ch;
		}
		if (csz_len == 0) return -1;
		csz[csz_len] = '\0';
		char *endptr = NULL;
		unsigned long chunk_len = strtoul(csz, &endptr, 16);
		if (!endptr || *endptr != '\0') return -1;
		size_t data_start = line_end + 1;
		if (chunk_len == 0) {
			*done = 1;
			return 0;
		}
		if (chunk_len > STOMP_MAX_PAYLOAD || in_len - data_start < chunk_len + 2) {
			if (chunk_len > STOMP_MAX_PAYLOAD) return -1;
			return 0; // need more data
		}
		if (sb_append(out, in + data_start, chunk_len, STOMP_MAX_PAYLOAD) != 0) return -1;
		pos = data_start + chunk_len;
		if (in[pos] == '\r' && in[pos + 1] == '\n')
			pos += 2;
		else if (in[pos] == '\n')
			pos += 1;
		else
			return -1;
	}
}

static int sr_exchange(const stomp_state *st, const stomp_url *u, const char *method, const sr_hdr_list *req_hdrs,
                       const uint8_t *req_body, size_t req_body_len, int64_t deadline_ms, sr_response *resp, char *err,
                       size_t err_cap) {
	memset(resp, 0, sizeof(*resp));
	sr_conn conn;
	if (sr_connect(st, u, deadline_ms, &conn, err, err_cap) != 0) return -1;

	stomp_sb wire = {0};
	if (sb_append_str(&wire, method, STOMP_MAX_HDR_BYTES) != 0 || sb_append_ch(&wire, ' ', STOMP_MAX_HDR_BYTES) != 0 ||
	    sb_append_str(&wire, u->path_query, STOMP_MAX_HDR_BYTES) != 0 ||
	    sb_append_str(&wire, " HTTP/1.1\r\nHost: ", STOMP_MAX_HDR_BYTES) != 0 ||
	    sb_append_str(&wire, u->host_hdr, STOMP_MAX_HDR_BYTES) != 0 ||
	    sb_append_str(&wire, "\r\nConnection: close\r\n", STOMP_MAX_HDR_BYTES) != 0) {
		sb_free(&wire);
		sr_conn_close(&conn);
		snprintf(err, err_cap, "request headers too large");
		return -1;
	}
	for (size_t i = 0; i < req_hdrs->count; i++) {
		if (sb_append_str(&wire, req_hdrs->items[i].name, STOMP_MAX_HDR_BYTES) != 0 ||
		    sb_append(&wire, ": ", 2, STOMP_MAX_HDR_BYTES) != 0 ||
		    sb_append_str(&wire, req_hdrs->items[i].value, STOMP_MAX_HDR_BYTES) != 0 ||
		    sb_append(&wire, "\r\n", 2, STOMP_MAX_HDR_BYTES) != 0) {
			sb_free(&wire);
			sr_conn_close(&conn);
			snprintf(err, err_cap, "request headers too large");
			return -1;
		}
	}
	if (req_body_len > 0 || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0) {
		char cl[64];
		snprintf(cl, sizeof(cl), "Content-Length: %zu\r\n", req_body_len);
		if (sb_append_str(&wire, cl, STOMP_MAX_HDR_BYTES) != 0) {
			sb_free(&wire);
			sr_conn_close(&conn);
			snprintf(err, err_cap, "request headers too large");
			return -1;
		}
	}
	if (sb_append(&wire, "\r\n", 2, STOMP_MAX_HDR_BYTES) != 0) {
		sb_free(&wire);
		sr_conn_close(&conn);
		snprintf(err, err_cap, "request headers too large");
		return -1;
	}

	if (sr_write_all(&conn, wire.data, wire.len) != 0 ||
	    (req_body_len > 0 && sr_write_all(&conn, req_body, req_body_len) != 0)) {
		sb_free(&wire);
		sr_conn_close(&conn);
		snprintf(err, err_cap, "failed sending request");
		return -1;
	}
	sb_free(&wire);

	stomp_sb raw = {0};
	size_t hdr_end = 0;
	size_t scan_pos = 0;
	uint8_t tmp[16384];
	while (hdr_end == 0) {
		ssize_t n = sr_read_some(&conn, tmp, sizeof(tmp));
		if (n < 0) {
			sb_free(&raw);
			sr_conn_close(&conn);
			snprintf(err, err_cap, "timed out or network error");
			return -1;
		}
		if (n == 0) {
			sb_free(&raw);
			sr_conn_close(&conn);
			snprintf(err, err_cap, "empty response");
			return -1;
		}
		if (sb_append(&raw, tmp, (size_t)n, STOMP_MAX_HDR_BYTES + STOMP_MAX_PAYLOAD) != 0) {
			sb_free(&raw);
			sr_conn_close(&conn);
			snprintf(err, err_cap, "response headers too large");
			return -1;
		}
		for (size_t i = scan_pos; i + 3 < raw.len; i++) {
			if (raw.data[i] == '\r' && raw.data[i + 1] == '\n' && raw.data[i + 2] == '\r' && raw.data[i + 3] == '\n') {
				hdr_end = i + 4;
				break;
			}
		}
		if (hdr_end == 0) {
			scan_pos = raw.len > 3 ? raw.len - 3 : 0;
			if (raw.len > STOMP_MAX_HDR_BYTES) {
				sb_free(&raw);
				sr_conn_close(&conn);
				snprintf(err, err_cap, "response headers too large");
				return -1;
			}
		}
	}

	// Parse status line + headers.
	const char *hp = (const char *)raw.data;
	const char *hend = (const char *)raw.data + hdr_end;
	const char *line_end = memchr(hp, '\n', (size_t)(hend - hp));
	if (!line_end) {
		sb_free(&raw);
		sr_conn_close(&conn);
		snprintf(err, err_cap, "malformed HTTP status line");
		return -1;
	}
	const char *sp = memchr(hp, ' ', (size_t)(line_end - hp));
	if (!sp || sp + 1 >= line_end) {
		sb_free(&raw);
		sr_conn_close(&conn);
		snprintf(err, err_cap, "malformed HTTP status line");
		return -1;
	}
	resp->status = (int)strtol(sp + 1, NULL, 10);
	const char *st_start = sp + 1;
	while (st_start < line_end && isdigit((unsigned char)*st_start)) st_start++;
	while (st_start < line_end && *st_start == ' ') st_start++;
	size_t st_len = (size_t)(line_end - st_start);
	while (st_len > 0 && st_start[st_len - 1] == '\r') st_len--;
	if (st_len >= sizeof(resp->status_text)) st_len = sizeof(resp->status_text) - 1;
	memcpy(resp->status_text, st_start, st_len);
	resp->status_text[st_len] = '\0';

	hp = line_end + 1;
	while (hp < hend) {
		const char *le = memchr(hp, '\n', (size_t)(hend - hp));
		if (!le) break;
		size_t ll = (size_t)(le - hp);
		if (ll > 0 && hp[ll - 1] == '\r') ll--;
		if (ll == 0) break;
		const char *colon = memchr(hp, ':', ll);
		if (colon && colon > hp) {
			size_t nlen = (size_t)(colon - hp);
			char lname[256];
			size_t ln = nlen < sizeof(lname) - 1 ? nlen : sizeof(lname) - 1;
			for (size_t i = 0; i < ln; i++) lname[i] = (char)tolower((unsigned char)hp[i]);
			lname[ln] = '\0';
			const char *vs = colon + 1;
			size_t vlen = ll - (size_t)(vs - hp);
			while (vlen > 0 && (*vs == ' ' || *vs == '\t')) {
				vs++;
				vlen--;
			}
			while (vlen > 0 && (vs[vlen - 1] == ' ' || vs[vlen - 1] == '\t')) vlen--;
			(void)hdr_list_add(&resp->headers, lname, ln, vs, vlen);
			if (strcmp(lname, "transfer-encoding") == 0 && vlen >= 7 && strncasecmp(vs + vlen - 7, "chunked", 7) == 0) {
				resp->chunked = 1;
			} else if (strcmp(lname, "content-length") == 0 && vlen > 0) {
				char clbuf[32];
				size_t cll = vlen < sizeof(clbuf) - 1 ? vlen : sizeof(clbuf) - 1;
				memcpy(clbuf, vs, cll);
				clbuf[cll] = '\0';
				resp->has_cl = 1;
				resp->content_length = (size_t)strtoull(clbuf, NULL, 10);
			} else if (strcmp(lname, "location") == 0 && !resp->location[0]) {
				size_t lcl = vlen < sizeof(resp->location) - 1 ? vlen : sizeof(resp->location) - 1;
				memcpy(resp->location, vs, lcl);
				resp->location[lcl] = '\0';
			} else if (strcmp(lname, "content-encoding") == 0 && vlen > 0) {
				size_t ecl = vlen < sizeof(resp->content_encoding) - 1 ? vlen : sizeof(resp->content_encoding) - 1;
				memcpy(resp->content_encoding, vs, ecl);
				resp->content_encoding[ecl] = '\0';
			}
		}
		hp = le + 1;
	}

	// Read body (HEAD, 204, 304, 1xx have no body).
	int no_body = strcmp(method, "HEAD") == 0 || resp->status == 204 || resp->status == 304 ||
	              (resp->status >= 100 && resp->status < 200);
	if (!no_body) {
		stomp_sb body_raw = {0};
		size_t leftover = raw.len - hdr_end;
		if (leftover > 0) {
			if (sb_append(&body_raw, raw.data + hdr_end, leftover, STOMP_MAX_PAYLOAD + 1) != 0) {
				sb_free(&body_raw);
				sb_free(&raw);
				sr_conn_close(&conn);
				sr_resp_free(resp);
				snprintf(err, err_cap, "the response is over 16 MiB");
				return -1;
			}
		}
		sb_free(&raw);
		if (resp->has_cl && resp->content_length > STOMP_MAX_PAYLOAD) {
			sb_free(&body_raw);
			sr_conn_close(&conn);
			sr_resp_free(resp);
			snprintf(err, err_cap, "the response is over 16 MiB");
			return -1;
		}
		if (resp->chunked) {
			for (;;) {
				stomp_sb decoded = {0};
				int done = 0;
				if (parse_chunked_body(body_raw.data, body_raw.len, &decoded, &done) != 0) {
					sb_free(&decoded);
					sb_free(&body_raw);
					sr_conn_close(&conn);
					sr_resp_free(resp);
					snprintf(err, err_cap, "malformed chunked response");
					return -1;
				}
				if (done) {
					sb_free(&body_raw);
					resp->body = decoded.data;
					resp->body_len = decoded.len;
					break;
				}
				sb_free(&decoded);
				ssize_t n = sr_read_some(&conn, tmp, sizeof(tmp));
				if (n <= 0) {
					sb_free(&body_raw);
					sr_conn_close(&conn);
					sr_resp_free(resp);
					snprintf(err, err_cap, "incomplete chunked response");
					return -1;
				}
				if (sb_append(&body_raw, tmp, (size_t)n, STOMP_MAX_PAYLOAD * 2) != 0) {
					sb_free(&body_raw);
					sr_conn_close(&conn);
					sr_resp_free(resp);
					snprintf(err, err_cap, "the response is over 16 MiB");
					return -1;
				}
			}
		} else {
			while (!resp->has_cl || body_raw.len < resp->content_length) {
				ssize_t n = sr_read_some(&conn, tmp, sizeof(tmp));
				if (n < 0) {
					sb_free(&body_raw);
					sr_conn_close(&conn);
					sr_resp_free(resp);
					snprintf(err, err_cap, "network error reading response");
					return -1;
				}
				if (n == 0) break;
				if (sb_append(&body_raw, tmp, (size_t)n, STOMP_MAX_PAYLOAD) != 0) {
					sb_free(&body_raw);
					sr_conn_close(&conn);
					sr_resp_free(resp);
					snprintf(err, err_cap, "the response is over 16 MiB");
					return -1;
				}
			}
			if (resp->has_cl && body_raw.len > resp->content_length) body_raw.len = resp->content_length;
			resp->body = body_raw.data;
			resp->body_len = body_raw.len;
		}
	} else {
		sb_free(&raw);
	}
	sr_conn_close(&conn);
	return 0;
}

static int sync_relay_error_resp(hw_app_http_resp *resp, const char *msg) {
	stomp_sb sb = {0};
	if (sb_append_str(&sb, "{\"error\":", 8192) != 0 || sb_append_json_str(&sb, msg, strlen(msg), 8192) != 0 ||
	    sb_append_str(&sb, "}\n", 8192) != 0) {
		sb_free(&sb);
		return hw_app_http_resp_set_json(resp, 200, "{\"error\":\"internal error\"}\n");
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	int rc = hw_app_http_resp_set_body(resp, sb.data, sb.len);
	sb_free(&sb);
	return rc;
}

static int handle_sync_relay(const stomp_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_hdr(resp, "Cache-Control: no-store");
	add_hdr(resp, "X-Content-Type-Options: nosniff");
	if (strcmp(req->method, "POST") != 0) {
		resp->status = 405;
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		sync_relay_error_resp(resp, "a bad request: empty body");
		return 1;
	}
	if (req->body_len > STOMP_MAX_PAYLOAD) {
		sync_relay_error_resp(resp, "a bad request: request entity too large");
		return 1;
	}
	sr_parsed_req asked;
	char err[256] = "";
	if (parse_sync_relay_req(req->body, req->body_len, &asked, err, sizeof(err)) != 0) {
		sync_relay_error_resp(resp, err);
		return 1;
	}

	stomp_url cur_url;
	if (url_parse(asked.url, &cur_url, err, sizeof(err)) != 0) {
		sr_req_free(&asked);
		sync_relay_error_resp(resp, err);
		return 1;
	}

	int64_t deadline_ms = now_mono_ms() + STOMP_RELAY_TIMEOUT;
	char method[64];
	snprintf(method, sizeof(method), "%s", asked.method);
	uint8_t *cur_body = asked.body;
	size_t cur_body_len = asked.body_len;
	asked.body = NULL; // ownership moved
	sr_hdr_list cookies = {0};
	int hops = 0;

	for (;;) {
		sr_response sresp;
		if (sr_exchange(st, &cur_url, method, &asked.headers, cur_body, cur_body_len, deadline_ms, &sresp, err,
		                sizeof(err)) != 0) {
			hdr_list_free(&cookies);
			free(cur_body);
			sr_req_free(&asked);
			sync_relay_error_resp(resp, err);
			return 1;
		}
		for (size_t i = 0; i < sresp.headers.count; i++) {
			if (strcmp(sresp.headers.items[i].name, "set-cookie") == 0) {
				(void)hdr_list_add(&cookies, cur_url.href, strlen(cur_url.href), sresp.headers.items[i].value,
				                   strlen(sresp.headers.items[i].value));
			}
		}
		int stcode = sresp.status;
		int is_redir = (stcode == 301 || stcode == 302 || stcode == 303 || stcode == 307 || stcode == 308);
		if (is_redir) {
			if (asked.redirect_mode == 2) {
				sr_resp_free(&sresp);
				hdr_list_free(&cookies);
				free(cur_body);
				sr_req_free(&asked);
				sync_relay_error_resp(resp, "a redirect, which the request refuses");
				return 1;
			}
			if (asked.redirect_mode == 0 && sresp.location[0]) {
				stomp_url next_url;
				if (url_resolve(&cur_url, sresp.location, &next_url, err, sizeof(err)) != 0) {
					sr_resp_free(&sresp);
					hdr_list_free(&cookies);
					free(cur_body);
					sr_req_free(&asked);
					sync_relay_error_resp(resp, err);
					return 1;
				}
				if (hops >= STOMP_MAX_REDIRECTS) {
					sr_resp_free(&sresp);
					hdr_list_free(&cookies);
					free(cur_body);
					sr_req_free(&asked);
					sync_relay_error_resp(resp, "too many redirects");
					return 1;
				}
				// A POST on 301/302, or any non-GET/HEAD on 303, becomes GET.
				if (((stcode == 301 || stcode == 302) && strcmp(method, "POST") == 0) ||
				    (stcode == 303 && strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0)) {
					snprintf(method, sizeof(method), "GET");
					free(cur_body);
					cur_body = NULL;
					cur_body_len = 0;
					size_t w = 0;
					for (size_t i = 0; i < asked.headers.count; i++) {
						if (hdr_is_body_header(asked.headers.items[i].name)) {
							free(asked.headers.items[i].name);
							free(asked.headers.items[i].value);
						} else {
							asked.headers.items[w++] = asked.headers.items[i];
						}
					}
					asked.headers.count = w;
				}
				// Strip cookie & authorization when crossing origins.
				if (strcmp(next_url.origin, cur_url.origin) != 0) {
					size_t w = 0;
					for (size_t i = 0; i < asked.headers.count; i++) {
						if (strcasecmp(asked.headers.items[i].name, "cookie") == 0 ||
						    strcasecmp(asked.headers.items[i].name, "authorization") == 0) {
							free(asked.headers.items[i].name);
							free(asked.headers.items[i].value);
						} else {
							asked.headers.items[w++] = asked.headers.items[i];
						}
					}
					asked.headers.count = w;
				}
				cur_url = next_url;
				hops++;
				sr_resp_free(&sresp);
				continue;
			}
		}

		// Final response: decode content encoding and base64-encode body.
		if (sresp.content_encoding[0] && sresp.body_len > 0) {
			if (decode_content_encoding(&sresp.body, &sresp.body_len, sresp.content_encoding, err, sizeof(err)) != 0) {
				sr_resp_free(&sresp);
				hdr_list_free(&cookies);
				free(cur_body);
				sr_req_free(&asked);
				sync_relay_error_resp(resp, err);
				return 1;
			}
		}
		size_t b64_cap = HW_BASE64_LEN(sresp.body_len);
		char *b64 = malloc(b64_cap);
		if (!b64) {
			sr_resp_free(&sresp);
			hdr_list_free(&cookies);
			free(cur_body);
			sr_req_free(&asked);
			sync_relay_error_resp(resp, "out of memory");
			return 1;
		}
		size_t b64_len = sresp.body_len ? hw_base64_encode(sresp.body, sresp.body_len, b64, b64_cap) : 0;
		b64[b64_len] = '\0';

		size_t out_limit = STOMP_MAX_PAYLOAD * 2 + 1024 * 1024;
		stomp_sb json = {0};
		char head[128];
		snprintf(head, sizeof(head), "{\"status\":%d,\"statusText\":", stcode);
		(void)sb_append_str(&json, head, out_limit);
		(void)sb_append_json_str(&json, sresp.status_text, strlen(sresp.status_text), out_limit);
		(void)sb_append_str(&json, ",\"url\":", out_limit);
		(void)sb_append_json_str(&json, cur_url.href, strlen(cur_url.href), out_limit);
		(void)sb_append_str(
		    &json, hops > 0 ? ",\"redirected\":true,\"headers\":[" : ",\"redirected\":false,\"headers\":[", out_limit);
		for (size_t i = 0; i < sresp.headers.count; i++) {
			if (i > 0) (void)sb_append_ch(&json, ',', out_limit);
			(void)sb_append_ch(&json, '[', out_limit);
			(void)sb_append_json_str(&json, sresp.headers.items[i].name, strlen(sresp.headers.items[i].name),
			                         out_limit);
			(void)sb_append_ch(&json, ',', out_limit);
			(void)sb_append_json_str(&json, sresp.headers.items[i].value, strlen(sresp.headers.items[i].value),
			                         out_limit);
			(void)sb_append_ch(&json, ']', out_limit);
		}
		(void)sb_append_str(&json, "],\"body\":\"", out_limit);
		(void)sb_append(&json, b64, b64_len, out_limit);
		(void)sb_append_str(&json, "\",\"cookies\":[", out_limit);
		for (size_t i = 0; i < cookies.count; i++) {
			if (i > 0) (void)sb_append_ch(&json, ',', out_limit);
			(void)sb_append_ch(&json, '[', out_limit);
			(void)sb_append_json_str(&json, cookies.items[i].name, strlen(cookies.items[i].name), out_limit);
			(void)sb_append_ch(&json, ',', out_limit);
			(void)sb_append_json_str(&json, cookies.items[i].value, strlen(cookies.items[i].value), out_limit);
			(void)sb_append_ch(&json, ']', out_limit);
		}
		(void)sb_append_str(&json, "]}\n", out_limit);

		free(b64);
		sr_resp_free(&sresp);
		hdr_list_free(&cookies);
		free(cur_body);
		sr_req_free(&asked);

		if (json.err) {
			sb_free(&json);
			sync_relay_error_resp(resp, "response too large");
			return 1;
		}
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		if (hw_app_http_resp_set_body(resp, json.data, json.len) != 0) {
			sb_free(&json);
			sync_relay_error_resp(resp, "out of memory");
			return 1;
		}
		sb_free(&json);
		return 1;
	}
}

static void *stomp_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	stomp_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->mu, NULL);
	st->started_sec = (int64_t)time(NULL);
	if (host) {
		st->warp_mark_socket = host->warp_mark_socket;
		st->warp_ud = host->warp_ud;
	}
	return st;
}

typedef struct pb_http_acc_s {
	uint8_t *buf;
	size_t len;
	size_t cap;
} pb_http_acc_s;

static int pb_http_collect_chunk(void *ud, const uint8_t *chunk, size_t len, int is_final) {
	(void)is_final;
	pb_http_acc_s *a = (pb_http_acc_s *)ud;
	if (!a) return -1;
	if (!chunk || len == 0) return 0;
	if (a->len + len > STOMP_MAX_PAYLOAD) return -1;
	if (a->len + len > a->cap) {
		size_t ncap = a->cap ? a->cap * 2 : 16384;
		while (ncap < a->len + len) ncap *= 2;
		if (ncap > STOMP_MAX_PAYLOAD) ncap = STOMP_MAX_PAYLOAD;
		uint8_t *nb = realloc(a->buf, ncap);
		if (!nb) return -1;
		a->buf = nb;
		a->cap = ncap;
	}
	memcpy(a->buf + a->len, chunk, len);
	a->len += len;
	return 0;
}

static int stomp_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	stomp_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/api/status") == 0 || strcmp(req->path, "/stomp/health") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		int64_t now = (int64_t)time(NULL);
		size_t active = 0;
		pthread_mutex_lock(&st->mu);
		expire_held_locked(st, now);
		for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
			if (st->held[i].used) active++;
		}
		pthread_mutex_unlock(&st->mu);
		int64_t up = now - st->started_sec;
		hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
		int pb_on = hw_stomp_edge_is_loaded(pb_mgr);
		uint64_t pb_gen = hw_stomp_edge_generation(pb_mgr);
		char json[384];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"app\":\"stomp\",\"engine\":\"holywisp-c11\",\"held\":%zu,\"uptime\":%lld,"
		         "\"requests\":%llu,\"page_bundle\":%s,\"pb_gen\":%llu,"
		         "\"handoffs\":[\"ws\",\"media\",\"rtc\",\"wasm\",\"snap\",\"worker\"]}\n",
		         active, (long long)(up > 0 ? up : 0),
		         (unsigned long long)atomic_load_explicit(&st->requests, memory_order_relaxed),
		         pb_on ? "true" : "false", (unsigned long long)pb_gen);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	// Obscured HTTP/3 / H2 / H1.1 Page Bundle POST bridge (same binary wire format as Wisp stream 0x05).
	if (strcmp(req->path, "/stomp/pb") == 0 || strcmp(req->path, "/_pb") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Content-Type-Options: nosniff");
		if (strcmp(req->method, "POST") != 0) {
			resp->status = 405;
			return 1;
		}
		hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
		if (!hw_stomp_edge_is_loaded(pb_mgr)) {
			resp->status = 503;
			return 1;
		}
		size_t req_len = 0;
		if (!req->body || hw_stomp_edge_req_complete(req->body, req->body_len, &req_len) != 1) {
			resp->status = 400;
			return 1;
		}
		pb_http_acc_s acc = {NULL, 0, 0};
		char perr[256] = "";
		int rc = hw_stomp_edge_bundle_sync(pb_mgr, req->body, req_len, req->client_ip, pb_http_collect_chunk, &acc,
		                                   perr, sizeof(perr));
		if (rc != 0) {
			free(acc.buf);
			resp->status = 502;
			return 1;
		}
		resp->status = 200;
		memcpy(resp->content_type, "application/octet-stream", sizeof("application/octet-stream"));
		if (acc.buf && acc.len > 0 && hw_app_http_resp_set_body(resp, acc.buf, acc.len) != 0) {
			free(acc.buf);
			hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
			return 1;
		}
		free(acc.buf);
		return 1;
	}

	// Direct HTTP/3 / H2 / H1.1 handoff pull for partial media buffers (206 Range),
	// WebAssembly.compileStreaming (.wasm), V8/JS heap snapshots, and Web Worker bundles:
	//   GET/HEAD /stomp/handoff/<kind>/<32-hex-token>  (or short alias /_ho/<kind>/<token>)
	const char *ho_rest = NULL;
	if (strncmp(req->path, "/stomp/handoff/", 15) == 0) {
		ho_rest = req->path + 15;
	} else if (strncmp(req->path, "/_ho/", 5) == 0) {
		ho_rest = req->path + 5;
	}
	if (ho_rest) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: private, no-store");
		add_hdr(resp, "X-Content-Type-Options: nosniff");
		add_hdr(resp, "Cross-Origin-Resource-Policy: same-origin");
		add_hdr(resp, "Accept-Ranges: bytes");
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			resp->status = 405;
			return 1;
		}
		const char *slash = strchr(ho_rest, '/');
		if (!slash || slash == ho_rest) {
			resp->status = 404;
			return 1;
		}
		size_t klen = (size_t)(slash - ho_rest);
		uint32_t hkind = 0;
		if (klen == 5 && strncmp(ho_rest, "media", 5) == 0) {
			hkind = HW_STOMP_HANDOFF_MEDIA;
		} else if (klen == 4 && strncmp(ho_rest, "wasm", 4) == 0) {
			hkind = HW_STOMP_HANDOFF_WASM;
		} else if (klen == 4 && strncmp(ho_rest, "snap", 4) == 0) {
			hkind = HW_STOMP_HANDOFF_SNAPSHOT;
		} else if (klen == 6 && strncmp(ho_rest, "worker", 6) == 0) {
			hkind = HW_STOMP_HANDOFF_WORKER;
		} else {
			resp->status = 404;
			return 1;
		}
		const char *token = slash + 1;
		int hfd = -1;
		uint32_t hflags = 0;
		char meta[512] = "";
		void *hgen = NULL;
		const char *range_hdr = req_hdr(req, "Range");
		if (hw_stomp_edge_handoff_take(hw_stomp_edge_global(), hkind, token, range_hdr, &hfd, &hflags, meta,
		                               sizeof(meta), &hgen) != 0) {
			resp->status = 404;
			return 1;
		}
		uint8_t *body = NULL;
		size_t body_len = 0;
		int drc = drain_handoff_fd(hfd, &body, &body_len);
		close(hfd);
		hw_stomp_edge_ws_release(hgen);
		if (drc != 0) {
			free(body);
			resp->status = 502;
			return 1;
		}
		char meta_ct[128] = "";
		(void)meta_json_str(meta, "content_type", meta_ct, sizeof(meta_ct));
		const char *safe_ct = sanitize_handoff_ct(meta_ct, hkind);
		snprintf(resp->content_type, sizeof(resp->content_type), "%s", safe_ct);

		char meta_cr[128] = "";
		if ((hflags & HW_STOMP_HANDOFF_FLAG_PARTIAL) &&
		    meta_json_str(meta, "content_range", meta_cr, sizeof(meta_cr))) {
			char cr_line[160];
			snprintf(cr_line, sizeof(cr_line), "Content-Range: %s", meta_cr);
			add_hdr(resp, cr_line);
			resp->status = 206;
		} else {
			resp->status = 200;
		}
		char meta_etag[128] = "";
		if (meta_json_str(meta, "etag", meta_etag, sizeof(meta_etag))) {
			char et_line[160];
			snprintf(et_line, sizeof(et_line), "ETag: %s", meta_etag);
			add_hdr(resp, et_line);
		}
		if (strcmp(req->method, "GET") == 0 && body && body_len > 0) {
			if (hw_app_http_resp_set_body(resp, body, body_len) != 0) {
				free(body);
				hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
				return 1;
			}
		}
		free(body);
		return 1;
	}

	// Fail-closed Tor sync-relay: never relay Tor-scoped synchronous requests through the host.
	if (strcmp(req->path, "/stomp-tor/sync-relay") == 0 || strcmp(req->path, "/runtime-tor/sync-relay") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Content-Type-Options: nosniff");
		if (strcmp(req->method, "POST") != 0) {
			resp->status = 405;
			return 1;
		}
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"Tor mode has no server relay\"}");
		return 1;
	}

	// Exact 1:1 parity with powerMouse demo/syncRelay.js: POST /stomp/sync-relay and /runtime/sync-relay
	if (strcmp(req->path, "/stomp/sync-relay") == 0 || strcmp(req->path, "/runtime/sync-relay") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		return handle_sync_relay(st, req, resp);
	}

	// Held loads: ordinary namespace (/stomp/ and /runtime/)
	if (strncmp(req->path, "/stomp/sync-relay/held/", 23) == 0) {
		return handle_held_load(st, st->held, req->path + 23, req, resp);
	}
	if (strncmp(req->path, "/runtime/sync-relay/held/", 25) == 0) {
		return handle_held_load(st, st->held, req->path + 25, req, resp);
	}

	// Held loads: separate Tor namespace (/stomp-tor/ and /runtime-tor/)
	if (strncmp(req->path, "/stomp-tor/sync-relay/held/", 27) == 0) {
		return handle_held_load(st, st->held_tor, req->path + 27, req, resp);
	}
	if (strncmp(req->path, "/runtime-tor/sync-relay/held/", 29) == 0) {
		return handle_held_load(st, st->held_tor, req->path + 29, req, resp);
	}

	return 0;
}

static int stomp_on_reload(void *state, char *err, size_t err_cap) {
	(void)state;
	hw_stomp_edge_mgr *mgr = hw_stomp_edge_global();
	if (mgr && hw_stomp_edge_is_loaded(mgr)) {
		return hw_stomp_edge_reload(mgr, err, err_cap);
	}
	return 0;
}

static void stomp_destroy(void *state) {
	stomp_state *st = state;
	if (!st) return;
	for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
		free(st->held[i].body);
		free(st->held_tor[i].body);
	}
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module K_STOMP_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "stomp",
    .default_mounts = {"/stomp/sync-relay", "/runtime/sync-relay", "/stomp-tor/sync-relay", "/runtime-tor/sync-relay",
                       "/stomp/health", "/api/status", "/stomp/pb", "/_pb", "/stomp/handoff", "/_ho"},
    .default_mount_count = 10,
    .init = stomp_init,
    .on_http = stomp_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = stomp_on_reload,
    .destroy = stomp_destroy,
};

const hw_app_module *hw_app_stomp_v1(void) {
	return &K_STOMP_MODULE;
}
