/*
 * apps/estrogen_email.c - Native C11 port of the estrogen-email anti-spam daemon
 * (`use estrogen_email;`).
 *
 * Implements HW_APP_ABI_VERSION 1 (include/holywisp/app.h) with 1:1 parity to
 * /opt/estrogen-email/{run.mjs,server.js,score.js}:
 *   - Fail-closed startup: requires loopback ESTROGEN_EMAIL_HOST (127.0.0.1 or ::1)
 *     and non-empty ESTROGEN_EMAIL_AUTH_TOKEN (via env or host->arg key=value pairs).
 *   - GET /healthz -> 200 {"ok":true}
 *   - POST /api/email/check (configurable path) -> Bearer auth (constant-time),
 *     64 KiB body cap, strict JSON object parsing, exact spam scoring engine, and
 *     sliding-window per-IP rate limiter (FIFO evicted at 4096 tracked IPs).
 *   - Always sets Cache-Control: no-store and content-type: application/json; charset=utf-8.
 */
#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/hw.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define EE_DEFAULT_PATH          "/api/email/check"
#define EE_DEFAULT_MAX_BODY      65536u
#define EE_DEFAULT_QUARANTINE    35
#define EE_DEFAULT_REJECT        70
#define EE_DEFAULT_TTL_SEC       300
#define EE_DEFAULT_RATE_LIMIT    20
#define EE_DEFAULT_RATE_WINDOW_S 600
#define EE_DEFAULT_RATE_PENALTY  25
#define EE_MAX_RATE_TRACKED_IPS  4096u
#define EE_RATE_BUCKETS          8192u
#define EE_MAX_ALLOW_LIST        64
#define EE_MAX_REASONS           32
#define EE_MAX_EXCERPT_LEN       4000u

/* ---- Rate limiter state -------------------------------------------------------------------- */

typedef struct ee_ip_entry {
	char ip[128];
	uint32_t hash;
	int64_t *hits_ms;
	size_t count;
	size_t cap;
	uint64_t order;
	int used;
} ee_ip_entry;

typedef struct ee_state {
	char auth_token[512];
	size_t auth_token_len;
	char check_path[256];
	size_t max_body_bytes;
	int quarantine_threshold;
	int reject_threshold;
	int ttl_sec;
	int rate_limit_per_window;
	int64_t rate_window_ms;
	int rate_limit_penalty;
	char allow_senders[EE_MAX_ALLOW_LIST][256];
	size_t allow_sender_count;
	char allow_domains[EE_MAX_ALLOW_LIST][256];
	size_t allow_domain_count;
	uint64_t (*now_ms_fn)(void *ud);
	int64_t (*wall_sec_fn)(void *ud);
	void *clock_ud;
	pthread_mutex_t mu;
	ee_ip_entry ip_table[EE_MAX_RATE_TRACKED_IPS];
	int32_t ip_buckets[EE_RATE_BUCKETS];
	size_t ip_tombstones;
	uint64_t next_order;
	int64_t started_ms;
	_Atomic uint64_t requests_total;
	_Atomic uint64_t allowed_total;
	_Atomic uint64_t blocked_total;
	_Atomic uint64_t rate_limited_total;
	_Atomic uint64_t auth_failed_total;
} ee_state;

static int64_t ee_now_ms(const ee_state *st) {
	if (st && st->now_ms_fn) return (int64_t)st->now_ms_fn(st->clock_ud);
	if (st && st->wall_sec_fn) return st->wall_sec_fn(st->clock_ud) * 1000LL;
	return (int64_t)hw_now_ms();
}

/* ---- String helpers ------------------------------------------------------------------------ */

static void trim_copy(const char *src, size_t len, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	size_t s = 0, e = len;
	while (s < e && isspace((unsigned char)src[s])) s++;
	while (e > s && isspace((unsigned char)src[e - 1])) e--;
	size_t n = e - s;
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(dst, src + s, n);
	dst[n] = '\0';
}

static const unsigned char EE_LOWER_LUT[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12,
    0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
    0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',
    'l',  'm',  'n',  'o',  'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e,
    0x5f, 0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',  'p',  'q',
    'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f, 0x80, 0x81, 0x82, 0x83, 0x84,
    0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
    0xab, 0xac, 0xad, 0xae, 0xaf, 0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd,
    0xbe, 0xbf, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf, 0xd0,
    0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe0, 0xe1, 0xe2, 0xe3,
    0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef, 0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6,
    0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

static const unsigned char EE_WORD_LUT[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,
};

static void lower_str(char *s) {
	for (; s && *s; s++) *s = (char)EE_LOWER_LUT[(unsigned char)*s];
}

static int ci_eq(const char *a, const char *b) {
	if (!a || !b) return 0;
	return strcasecmp(a, b) == 0;
}

static int is_word_char(unsigned char c) {
	return EE_WORD_LUT[c];
}

static int is_word_boundary(const char *start, const char *pos) {
	if (pos == start) return 1;
	return !EE_WORD_LUT[(unsigned char)pos[-1]];
}

static int is_word_end(const char *pos) {
	return !EE_WORD_LUT[(unsigned char)*pos];
}

static int ci_starts_with_at(const char *p, const char *lit) {
	while (*lit) {
		if (EE_LOWER_LUT[(unsigned char)*p] != EE_LOWER_LUT[(unsigned char)*lit]) return 0;
		p++;
		lit++;
	}
	return 1;
}

static int ci_match_word_phrase(const char *text, const char *phrase) {
	if (!text || !phrase) return 0;
	size_t plen = strlen(phrase);
	if (plen == 0) return 0;
	unsigned char p0 = EE_LOWER_LUT[(unsigned char)phrase[0]];
	for (const char *p = text; *p; p++) {
		if (EE_LOWER_LUT[(unsigned char)*p] != p0) continue;
		if (!is_word_boundary(text, p)) continue;
		if (ci_starts_with_at(p + 1, phrase + 1) && is_word_end(p + plen)) return 1;
	}
	return 0;
}

static void parse_csv_list(const char *csv, char out[EE_MAX_ALLOW_LIST][256], size_t *out_count) {
	*out_count = 0;
	if (!csv || !*csv) return;
	const char *p = csv;
	while (*p && *out_count < EE_MAX_ALLOW_LIST) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		char *dst = out[*out_count];
		trim_copy(p, len, dst, sizeof(out[0]));
		if (dst[0]) {
			lower_str(dst);
			(*out_count)++;
		}
		if (!comma) break;
		p = comma + 1;
	}
}

/* ---- Minimal strict JSON parser (C11, zero deps) ------------------------------------------- */

typedef struct ee_json_cursor {
	const char *p;
	const char *end;
} ee_json_cursor;

static void jskip(ee_json_cursor *c) {
	while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static int jhex(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static int jparse_hex4(ee_json_cursor *c, uint32_t *out) {
	if (c->end - c->p < 4) return -1;
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		int d = jhex(c->p[i]);
		if (d < 0) return -1;
		v = (v << 4) | (uint32_t)d;
	}
	c->p += 4;
	*out = v;
	return 0;
}

static int utf8_append(char *out, size_t cap, size_t *len, uint32_t cp) {
	char tmp[4];
	size_t n = 0;
	if (cp <= 0x7fu) {
		tmp[0] = (char)cp;
		n = 1;
	} else if (cp <= 0x7ffu) {
		tmp[0] = (char)(0xc0u | (cp >> 6));
		tmp[1] = (char)(0x80u | (cp & 0x3fu));
		n = 2;
	} else if (cp <= 0xffffu) {
		tmp[0] = (char)(0xe0u | (cp >> 12));
		tmp[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		tmp[2] = (char)(0x80u | (cp & 0x3fu));
		n = 3;
	} else if (cp <= 0x10ffffu) {
		tmp[0] = (char)(0xf0u | (cp >> 18));
		tmp[1] = (char)(0x80u | ((cp >> 12) & 0x3fu));
		tmp[2] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		tmp[3] = (char)(0x80u | (cp & 0x3fu));
		n = 4;
	} else {
		return -1;
	}
	if (out && cap > 0) {
		if (*len + n < cap) {
			memcpy(out + *len, tmp, n);
			*len += n;
			out[*len] = '\0';
		} else {
			/* Truncate cleanly if buffer is full; keep parsing to validate JSON syntax. */
		}
	}
	return 0;
}

/* Parse a JSON string; if out is NULL, only validates syntax. */
static int jparse_string(ee_json_cursor *c, char *out, size_t cap) {
	jskip(c);
	if (c->p >= c->end || *c->p != '"') return -1;
	c->p++;
	size_t len = 0;
	while (c->p < c->end) {
		const char *run = c->p;
		while (c->p < c->end) {
			unsigned char ch = (unsigned char)*c->p;
			if (ch == '"' || ch == '\\') break;
			if (ch < 0x20u) return -1; /* unescaped control character */
			c->p++;
		}
		if (out && cap > 0 && c->p > run && len + 1 < cap) {
			size_t avail = cap - 1 - len;
			size_t take = (size_t)(c->p - run);
			if (take > avail) take = avail;
			memcpy(out + len, run, take);
			len += take;
		}
		if (c->p >= c->end) return -1;
		unsigned char ch = (unsigned char)*c->p++;
		if (ch == '"') {
			if (out && cap > 0) out[len] = '\0';
			return 0;
		}
		if (c->p >= c->end) return -1;
		char esc = *c->p++;
		switch (esc) {
		case '"':
		case '\\':
		case '/':
			utf8_append(out, cap, &len, (uint32_t)(unsigned char)esc);
			break;
		case 'b':
			utf8_append(out, cap, &len, '\b');
			break;
		case 'f':
			utf8_append(out, cap, &len, '\f');
			break;
		case 'n':
			utf8_append(out, cap, &len, '\n');
			break;
		case 'r':
			utf8_append(out, cap, &len, '\r');
			break;
		case 't':
			utf8_append(out, cap, &len, '\t');
			break;
		case 'u': {
			uint32_t cp = 0;
			if (jparse_hex4(c, &cp) != 0) return -1;
			if (cp >= 0xd800u && cp <= 0xdbffu) {
				if (c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u') {
					c->p += 2;
					uint32_t lo = 0;
					if (jparse_hex4(c, &lo) != 0 || lo < 0xdc00u || lo > 0xdfffu) return -1;
					cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
				}
			}
			if (utf8_append(out, cap, &len, cp) != 0) return -1;
			break;
		}
		default:
			return -1;
		}
	}
	return -1;
}

static int jskip_number(ee_json_cursor *c) {
	if (c->p < c->end && *c->p == '-') c->p++;
	if (c->p >= c->end) return -1;
	if (*c->p == '0') {
		c->p++;
	} else if (*c->p >= '1' && *c->p <= '9') {
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
	} else {
		return -1;
	}
	if (c->p < c->end && *c->p == '.') {
		c->p++;
		if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
	}
	if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
		c->p++;
		if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
		if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
	}
	return 0;
}

static int jskip_value(ee_json_cursor *c, int depth) {
	if (depth > 32) return -1;
	jskip(c);
	if (c->p >= c->end) return -1;
	char ch = *c->p;
	if (ch == '"') return jparse_string(c, NULL, 0);
	if (ch == '{') {
		c->p++;
		jskip(c);
		if (c->p < c->end && *c->p == '}') {
			c->p++;
			return 0;
		}
		for (;;) {
			if (jparse_string(c, NULL, 0) != 0) return -1;
			jskip(c);
			if (c->p >= c->end || *c->p != ':') return -1;
			c->p++;
			if (jskip_value(c, depth + 1) != 0) return -1;
			jskip(c);
			if (c->p >= c->end) return -1;
			if (*c->p == '}') {
				c->p++;
				return 0;
			}
			if (*c->p != ',') return -1;
			c->p++;
		}
	}
	if (ch == '[') {
		c->p++;
		jskip(c);
		if (c->p < c->end && *c->p == ']') {
			c->p++;
			return 0;
		}
		for (;;) {
			if (jskip_value(c, depth + 1) != 0) return -1;
			jskip(c);
			if (c->p >= c->end) return -1;
			if (*c->p == ']') {
				c->p++;
				return 0;
			}
			if (*c->p != ',') return -1;
			c->p++;
		}
	}
	if (ch == 't' && c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (ch == 'f' && c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
		c->p += 5;
		return 0;
	}
	if (ch == 'n' && c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (ch == '-' || isdigit((unsigned char)ch)) return jskip_number(c);
	return -1;
}

typedef struct ee_input {
	char mail_from[512];
	char helo[256];
	char remote_ip[128];
	char subject[2048];
	char *text_excerpt;
	char spf[32];
	char dkim[32];
	char dmarc[32];
	char hdr_from[512];
	char hdr_reply_to[512];
	char hdr_auth_results[1024];
} ee_input;

static int parse_headers_obj(ee_json_cursor *c, ee_input *in) {
	jskip(c);
	if (c->p >= c->end || *c->p != '{') return jskip_value(c, 1);
	c->p++;
	jskip(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		char key[128];
		if (jparse_string(c, key, sizeof(key)) != 0) return -1;
		jskip(c);
		if (c->p >= c->end || *c->p != ':') return -1;
		c->p++;
		jskip(c);
		char *dst = NULL;
		size_t dcap = 0;
		if (ci_eq(key, "from")) {
			dst = in->hdr_from;
			dcap = sizeof(in->hdr_from);
		} else if (ci_eq(key, "reply-to")) {
			dst = in->hdr_reply_to;
			dcap = sizeof(in->hdr_reply_to);
		} else if (ci_eq(key, "authentication-results")) {
			dst = in->hdr_auth_results;
			dcap = sizeof(in->hdr_auth_results);
		}
		if (dst && c->p < c->end && *c->p == '"') {
			if (jparse_string(c, dst, dcap) != 0) return -1;
			char tmp[1024];
			trim_copy(dst, strlen(dst), tmp, dcap);
			memcpy(dst, tmp, strlen(tmp) + 1);
		} else if (jskip_value(c, 2) != 0) {
			return -1;
		}
		jskip(c);
		if (c->p >= c->end) return -1;
		if (*c->p == '}') {
			c->p++;
			return 0;
		}
		if (*c->p != ',') return -1;
		c->p++;
	}
}

/* Returns: 0 = ok, -1 = invalid json, -2 = expected json object. */
static int parse_email_input(const uint8_t *body, size_t body_len, ee_input *in) {
	memset(in, 0, sizeof(*in));
	snprintf(in->spf, sizeof(in->spf), "none");
	snprintf(in->dkim, sizeof(in->dkim), "none");
	snprintf(in->dmarc, sizeof(in->dmarc), "none");
	if (body_len == 0) return 0;

	ee_json_cursor c = {(const char *)body, (const char *)body + body_len};
	jskip(&c);
	if (c.p >= c.end) return 0; /* empty whitespace treated as {} */
	if (*c.p != '{') {
		if (jskip_value(&c, 0) != 0) return -1;
		jskip(&c);
		if (c.p != c.end) return -1;
		return -2;
	}
	c.p++;
	jskip(&c);
	if (c.p < c.end && *c.p == '}') {
		c.p++;
		jskip(&c);
		return (c.p == c.end) ? 0 : -1;
	}
	for (;;) {
		char key[128];
		if (jparse_string(&c, key, sizeof(key)) != 0) return -1;
		jskip(&c);
		if (c.p >= c.end || *c.p != ':') return -1;
		c.p++;
		jskip(&c);
		if (strcmp(key, "headers") == 0) {
			if (parse_headers_obj(&c, in) != 0) return -1;
		} else if (c.p < c.end && *c.p == '"') {
			if (strcmp(key, "mailFrom") == 0) {
				if (jparse_string(&c, in->mail_from, sizeof(in->mail_from)) != 0) return -1;
			} else if (strcmp(key, "helo") == 0) {
				if (jparse_string(&c, in->helo, sizeof(in->helo)) != 0) return -1;
			} else if (strcmp(key, "remoteIp") == 0) {
				if (jparse_string(&c, in->remote_ip, sizeof(in->remote_ip)) != 0) return -1;
			} else if (strcmp(key, "subject") == 0) {
				if (jparse_string(&c, in->subject, sizeof(in->subject)) != 0) return -1;
			} else if (strcmp(key, "textExcerpt") == 0) {
				if (!in->text_excerpt) in->text_excerpt = calloc(1, EE_MAX_EXCERPT_LEN + 1);
				if (!in->text_excerpt) return -1;
				if (jparse_string(&c, in->text_excerpt, EE_MAX_EXCERPT_LEN + 1) != 0) return -1;
			} else if (strcmp(key, "spfResult") == 0) {
				if (jparse_string(&c, in->spf, sizeof(in->spf)) != 0) return -1;
			} else if (strcmp(key, "dkimResult") == 0) {
				if (jparse_string(&c, in->dkim, sizeof(in->dkim)) != 0) return -1;
			} else if (strcmp(key, "dmarcResult") == 0) {
				if (jparse_string(&c, in->dmarc, sizeof(in->dmarc)) != 0) return -1;
			} else {
				if (jparse_string(&c, NULL, 0) != 0) return -1;
			}
		} else {
			if (jskip_value(&c, 1) != 0) return -1;
		}
		jskip(&c);
		if (c.p >= c.end) return -1;
		if (*c.p == '}') {
			c.p++;
			break;
		}
		if (*c.p != ',') return -1;
		c.p++;
	}
	jskip(&c);
	return (c.p == c.end) ? 0 : -1;
}

/* ---- Scoring helpers (1:1 parity with score.js) -------------------------------------------- */

static void extract_email(const char *raw, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!raw || !*raw) return;
	const char *lt = strchr(raw, '<');
	if (lt) {
		const char *gt = strchr(lt + 1, '>');
		if (gt && gt > lt + 1) {
			int valid = 1;
			for (const char *p = lt + 1; p < gt; p++) {
				if (*p == '<' || *p == '>') {
					valid = 0;
					break;
				}
			}
			if (valid) {
				trim_copy(lt + 1, (size_t)(gt - (lt + 1)), out, cap);
				lower_str(out);
				return;
			}
		}
	}
	trim_copy(raw, strlen(raw), out, cap);
	lower_str(out);
}

static void extract_domain(const char *raw, char *out, size_t cap) {
	char email[512];
	extract_email(raw, email, sizeof(email));
	const char *at = strrchr(email, '@');
	if (!at) {
		out[0] = '\0';
		return;
	}
	size_t len = strlen(at + 1);
	if (len > 0 && at[len] == '.') len--;
	if (len >= cap) len = cap - 1;
	memcpy(out, at + 1, len);
	out[len] = '\0';
}

static int is_ipv4_literal(const char *s) {
	if (!s || !*s) return 0;
	const char *p = s;
	for (int octet = 0; octet < 4; octet++) {
		int digits = 0;
		while (*p && isdigit((unsigned char)*p)) {
			digits++;
			p++;
		}
		if (digits < 1 || digits > 3) return 0;
		if (octet < 3) {
			if (*p != '.') return 0;
			p++;
		}
	}
	return *p == '\0';
}

static int is_bad_helo(const char *helo) {
	if (!helo) return 1;
	char trimmed[256];
	trim_copy(helo, strlen(helo), trimmed, sizeof(trimmed));
	lower_str(trimmed);
	if (!trimmed[0]) return 1;
	if (strcmp(trimmed, "localhost") == 0 || strcmp(trimmed, "localhost.localdomain") == 0) return 1;
	if (is_ipv4_literal(trimmed)) return 1;
	if (!strchr(trimmed, '.') && trimmed[0] != '[') return 1;
	return 0;
}

static int is_suspicious_tld(const char *domain) {
	static const struct {
		const char *s;
		size_t len;
	} k_tlds[] = {
	    {".xyz", 4}, {".top", 4},  {".click", 6}, {".zip", 4},  {".tk", 3},   {".ml", 3},   {".ga", 3},  {".cf", 3},
	    {".gq", 3},  {".rest", 5}, {".icu", 4},   {".buzz", 5}, {".work", 5}, {".loan", 5}, {".cfd", 4},
	};
	size_t dlen = strlen(domain);
	for (size_t i = 0; i < HW_ARRAY_LEN(k_tlds); i++) {
		size_t tlen = k_tlds[i].len;
		if (dlen >= tlen && strcasecmp(domain + dlen - tlen, k_tlds[i].s) == 0) return 1;
	}
	return 0;
}

static int has_auth_header_fail(const char *hdr) {
	if (!hdr || !*hdr) return 0;
	static const char *const k_pats[] = {"spf=fail", "dkim=fail", "dmarc=fail"};
	for (size_t i = 0; i < HW_ARRAY_LEN(k_pats); i++) {
		if (ci_match_word_phrase(hdr, k_pats[i])) return 1;
	}
	return 0;
}

static int match_congratulations_won(const char *text) {
	const char *kw = "congratulations";
	size_t klen = 15;
	for (const char *p = text; *p; p++) {
		if (!is_word_boundary(text, p)) continue;
		if (!ci_starts_with_at(p, kw)) continue;
		const char *after = p + klen;
		for (size_t gap = 0; gap <= 20 && after[gap]; gap++) {
			if (after[gap] == '\n' || after[gap] == '\r') break;
			if (ci_starts_with_at(after + gap, "won") && is_word_end(after + gap + 3)) return 1;
		}
	}
	return 0;
}

static int match_content_pattern(const char *combined, int idx) {
	switch (idx) {
	case 0: /* content-credential-urgency */
		return ci_match_word_phrase(combined, "verify your account") ||
		       ci_match_word_phrase(combined, "account suspended") ||
		       ci_match_word_phrase(combined, "account locked") || ci_match_word_phrase(combined, "account disabled") ||
		       ci_match_word_phrase(combined, "confirm your password") ||
		       ci_match_word_phrase(combined, "reset your password immediately") ||
		       ci_match_word_phrase(combined, "unusual sign-in") || ci_match_word_phrase(combined, "unusual sign in");
	case 1: /* content-payment-scam */
		return ci_match_word_phrase(combined, "wire transfer") || ci_match_word_phrase(combined, "gift card") ||
		       ci_match_word_phrase(combined, "crypto giveaway") ||
		       ci_match_word_phrase(combined, "cryptocurrency giveaway") ||
		       ci_match_word_phrase(combined, "bitcoin wallet") || ci_match_word_phrase(combined, "urgent invoice") ||
		       ci_match_word_phrase(combined, "overdue payment");
	case 2: /* content-bulk-seo */
		return ci_match_word_phrase(combined, "seo services") || ci_match_word_phrase(combined, "rank #1 on google") ||
		       ci_match_word_phrase(combined, "guest post opportunity") || ci_match_word_phrase(combined, "backlink") ||
		       ci_match_word_phrase(combined, "backlinks") || ci_match_word_phrase(combined, "b2b leads") ||
		       ci_match_word_phrase(combined, "grow your business fast");
	case 3: /* content-lottery-prize */
		return match_congratulations_won(combined) || ci_match_word_phrase(combined, "claim your prize") ||
		       ci_match_word_phrase(combined, "lottery winner") || ci_match_word_phrase(combined, "jackpot") ||
		       ci_match_word_phrase(combined, "unclaimed funds");
	case 4: /* content-unsubscribe-bulk */
		return ci_match_word_phrase(combined, "click here to unsubscribe") ||
		       ci_match_word_phrase(combined, "opt out of future emails") ||
		       ci_match_word_phrase(combined, "you are receiving this because");
	default:
		return 0;
	}
}

static int count_urls(const char *excerpt) {
	int count = 0;
	const char *p = excerpt;
	while (*p) {
		if (ci_starts_with_at(p, "http://") || ci_starts_with_at(p, "https://")) {
			size_t slen = ci_starts_with_at(p, "https://") ? 8 : 7;
			const char *q = p + slen;
			size_t body = 0;
			while (*q && !isspace((unsigned char)*q) && *q != '<' && *q != '>' && *q != '"' && *q != '\'' &&
			       *q != ')') {
				q++;
				body++;
			}
			if (body > 0) {
				count++;
				p = q;
				continue;
			}
		}
		p++;
	}
	return count;
}

static int has_shortener_url(const char *excerpt) {
	static const char *const k_hosts[] = {
	    "bit.ly/", "tinyurl.com/", "t.co/", "goo.gl/", "rb.gy/", "is.gd/", "cutt.ly/", "ow.ly/",
	};
	for (const char *p = excerpt; *p; p++) {
		size_t slen = 0;
		if (ci_starts_with_at(p, "https://"))
			slen = 8;
		else if (ci_starts_with_at(p, "http://"))
			slen = 7;
		if (slen > 0) {
			for (size_t i = 0; i < HW_ARRAY_LEN(k_hosts); i++) {
				if (ci_starts_with_at(p + slen, k_hosts[i])) return 1;
			}
		}
	}
	return 0;
}

static int has_raw_ip_url(const char *excerpt) {
	for (const char *p = excerpt; *p; p++) {
		size_t slen = 0;
		if (strncmp(p, "https://", 8) == 0)
			slen = 8;
		else if (strncmp(p, "http://", 7) == 0)
			slen = 7;
		if (slen == 0) continue;
		const char *q = p + slen;
		int ok = 1;
		for (int oct = 0; oct < 4; oct++) {
			int digits = 0;
			while (*q && isdigit((unsigned char)*q)) {
				digits++;
				q++;
			}
			if (digits < 1 || digits > 3) {
				ok = 0;
				break;
			}
			if (oct < 3) {
				if (*q != '.') {
					ok = 0;
					break;
				}
				q++;
			}
		}
		if (!ok) continue;
		if (*q == ':') {
			q++;
			int pd = 0;
			while (*q && isdigit((unsigned char)*q)) {
				pd++;
				q++;
			}
			if (pd == 0) continue;
		}
		if (*q == '/' || *q == '\0' || !is_word_char((unsigned char)*q)) return 1;
	}
	return 0;
}

static int subject_looks_spammy(const char *subject) {
	if (!subject || !*subject) return 0;
	char trimmed[2048];
	trim_copy(subject, strlen(subject), trimmed, sizeof(trimmed));
	if (strlen(trimmed) < 8) return 0;
	int bangs = 0;
	int letters = 0;
	int upper = 0;
	for (const char *p = trimmed; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '!') bangs++;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
			letters++;
			if (c >= 'A' && c <= 'Z') upper++;
		}
	}
	if (bangs >= 3) return 1;
	if (letters >= 10 && (double)upper / (double)letters >= 0.75) return 1;
	return 0;
}

/* ---- Sliding-window per-IP rate limiter ---------------------------------------------------- */

static uint32_t ee_hash_ip(const char *s) {
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= *p;
		h *= 16777619u;
	}
	return h;
}

static void ee_rehash_ip_buckets_locked(ee_state *st) {
	for (size_t i = 0; i < EE_RATE_BUCKETS; i++) st->ip_buckets[i] = -1;
	st->ip_tombstones = 0;
	for (size_t i = 0; i < EE_MAX_RATE_TRACKED_IPS; i++) {
		if (!st->ip_table[i].used) continue;
		size_t idx = st->ip_table[i].hash & (EE_RATE_BUCKETS - 1u);
		while (st->ip_buckets[idx] != -1) idx = (idx + 1u) & (EE_RATE_BUCKETS - 1u);
		st->ip_buckets[idx] = (int32_t)i;
	}
}

static int check_rate_limit(ee_state *st, const char *raw_ip, int64_t now_ms) {
	if (!raw_ip || !*raw_ip || st->rate_limit_per_window <= 0 || st->rate_window_ms <= 0) return 0;
	char ip[128];
	trim_copy(raw_ip, strlen(raw_ip), ip, sizeof(ip));
	if (!ip[0]) return 0;

	uint32_t h = ee_hash_ip(ip);
	int exceeded = 0;
	int64_t cutoff = now_ms - st->rate_window_ms;

	pthread_mutex_lock(&st->mu);
	ee_ip_entry *slot = NULL;
	size_t bidx = h & (EE_RATE_BUCKETS - 1u);
	size_t first_tomb = EE_RATE_BUCKETS;
	for (size_t step = 0; step < EE_RATE_BUCKETS; step++) {
		size_t pos = (bidx + step) & (EE_RATE_BUCKETS - 1u);
		int32_t ent = st->ip_buckets[pos];
		if (ent == -1) {
			if (first_tomb < EE_RATE_BUCKETS) bidx = first_tomb;
			else bidx = pos;
			break;
		}
		if (ent == -2) {
			if (first_tomb == EE_RATE_BUCKETS) first_tomb = pos;
			continue;
		}
		ee_ip_entry *e = &st->ip_table[ent];
		if (e->used && e->hash == h && strcmp(e->ip, ip) == 0) {
			slot = e;
			break;
		}
	}
	if (!slot) {
		size_t sidx = 0;
		int found_free = 0;
		for (size_t i = 0; i < EE_MAX_RATE_TRACKED_IPS; i++) {
			if (!st->ip_table[i].used) {
				sidx = i;
				found_free = 1;
				break;
			}
		}
		if (!found_free) {
			for (size_t i = 1; i < EE_MAX_RATE_TRACKED_IPS; i++) {
				if (st->ip_table[i].order < st->ip_table[sidx].order) sidx = i;
			}
			// Mark evicted entry as tombstone in bucket map.
			size_t eb = st->ip_table[sidx].hash & (EE_RATE_BUCKETS - 1u);
			for (size_t step = 0; step < EE_RATE_BUCKETS; step++) {
				size_t pos = (eb + step) & (EE_RATE_BUCKETS - 1u);
				if (st->ip_buckets[pos] == (int32_t)sidx) {
					st->ip_buckets[pos] = -2;
					st->ip_tombstones++;
					break;
				}
				if (st->ip_buckets[pos] == -1) break;
			}
			free(st->ip_table[sidx].hits_ms);
			st->ip_table[sidx].hits_ms = NULL;
			st->ip_table[sidx].count = 0;
			st->ip_table[sidx].cap = 0;
		}
		slot = &st->ip_table[sidx];
		size_t iplen = strlen(ip);
		memcpy(slot->ip, ip, iplen + 1);
		slot->hash = h;
		slot->used = 1;
		slot->order = ++st->next_order;
		if (st->ip_tombstones >= EE_RATE_BUCKETS / 4u) {
			ee_rehash_ip_buckets_locked(st);
		} else {
			if (st->ip_buckets[bidx] == -2 && st->ip_tombstones > 0) st->ip_tombstones--;
			st->ip_buckets[bidx] = (int32_t)sidx;
		}
	}

	/* Compact expired hits */
	size_t keep = 0;
	for (size_t i = 0; i < slot->count; i++) {
		if (slot->hits_ms[i] >= cutoff) slot->hits_ms[keep++] = slot->hits_ms[i];
	}
	slot->count = keep;

	if (slot->count >= slot->cap) {
		size_t ncap = slot->cap ? slot->cap * 2 : 32;
		int64_t *nh = realloc(slot->hits_ms, ncap * sizeof(int64_t));
		if (nh) {
			slot->hits_ms = nh;
			slot->cap = ncap;
		}
	}
	if (slot->count < slot->cap) {
		slot->hits_ms[slot->count++] = now_ms;
	}
	exceeded = (int)slot->count > st->rate_limit_per_window;
	pthread_mutex_unlock(&st->mu);
	return exceeded;
}

/* ---- Response builder ---------------------------------------------------------------------- */

static int send_json(hw_app_http_resp *resp, int status, const char *json) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		static const char cc[] = "Cache-Control: no-store";
		memcpy(resp->extra_headers[resp->extra_header_count++], cc, sizeof(cc));
	}
	return hw_app_http_resp_set_json(resp, status, json);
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
		if (h0 == nl && strcasecmp(hn, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static int is_authorized(const ee_state *st, const hw_app_http_req *req) {
	const char *auth = req_hdr(req, "Authorization");
	if (!auth || strncmp(auth, "Bearer ", 7) != 0) return 0;
	char supplied[512];
	trim_copy(auth + 7, strlen(auth + 7), supplied, sizeof(supplied));
	size_t slen = strlen(supplied);
	if (slen != st->auth_token_len) return 0;
	return hw_ct_equal(supplied, st->auth_token, st->auth_token_len);
}

static int ee_is_loopback_ip(const char *ip) {
	if (!ip || !ip[0]) return 0;
	if (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0 || strcmp(ip, "localhost") == 0) return 1;
	if (strncmp(ip, "127.", 4) == 0) return 1;
	if (strcmp(ip, "::ffff:127.0.0.1") == 0 || strncmp(ip, "::ffff:127.", 11) == 0) return 1;
	return 0;
}

static int score_and_format(ee_state *st, const ee_input *in, int rate_exceeded, char *out, size_t cap,
                            int *out_blocked) {
	if (out_blocked) *out_blocked = 0;
	static const struct {
		const char *id;
		int weight;
	} k_patterns[5] = {
	    {"content-credential-urgency", 25}, {"content-payment-scam", 25},    {"content-bulk-seo", 18},
	    {"content-lottery-prize", 25},      {"content-unsubscribe-bulk", 8},
	};

	const char *reasons[EE_MAX_REASONS];
	size_t rc = 0;
	int score = 0;

	char mail_from_email[512], mail_from_domain[256];
	char from_domain[256], reply_to_domain[256];
	extract_email(in->mail_from, mail_from_email, sizeof(mail_from_email));
	extract_domain(in->mail_from, mail_from_domain, sizeof(mail_from_domain));
	extract_domain(in->hdr_from, from_domain, sizeof(from_domain));
	extract_domain(in->hdr_reply_to, reply_to_domain, sizeof(reply_to_domain));

	const char *spf = in->spf[0] ? in->spf : "none";
	const char *dkim = in->dkim[0] ? in->dkim : "none";
	const char *dmarc = in->dmarc[0] ? in->dmarc : "none";

	int allowlisted = 0;
	for (size_t i = 0; i < st->allow_sender_count; i++) {
		if (strcmp(st->allow_senders[i], mail_from_email) == 0) {
			allowlisted = 1;
			break;
		}
	}
	if (!allowlisted && mail_from_domain[0]) {
		for (size_t i = 0; i < st->allow_domain_count; i++) {
			if (strcmp(st->allow_domains[i], mail_from_domain) == 0) {
				allowlisted = 1;
				break;
			}
		}
	}
	if (allowlisted && strcmp(spf, "fail") != 0 && strcmp(dmarc, "fail") != 0) {
		return snprintf(out, cap, "{\"verdict\":\"allow\",\"score\":0,\"reasons\":[\"allowlisted\"],\"ttlSec\":%d}",
		                st->ttl_sec);
	}

	if (strcmp(dmarc, "fail") == 0) {
		score += 45;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "dmarc-fail";
	} else if (strcmp(dmarc, "none") == 0) {
		score += 10;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "dmarc-none";
	}

	if (strcmp(spf, "fail") == 0) {
		score += 35;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "spf-fail";
	} else if (strcmp(spf, "softfail") == 0) {
		score += 20;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "spf-softfail";
	} else if (strcmp(spf, "none") == 0) {
		score += 8;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "spf-none";
	}

	if (strcmp(dkim, "fail") == 0) {
		score += 30;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "dkim-fail";
	} else if (strcmp(dkim, "none") == 0) {
		score += 5;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "dkim-none";
	}

	if (strcmp(spf, "pass") == 0 && strcmp(dkim, "pass") == 0 && strcmp(dmarc, "pass") == 0) {
		score -= 20;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "auth-all-pass";
	}

	if (in->hdr_auth_results[0] && has_auth_header_fail(in->hdr_auth_results) && strcmp(spf, "fail") != 0 &&
	    strcmp(dkim, "fail") != 0 && strcmp(dmarc, "fail") != 0) {
		score += 15;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "auth-header-fail";
	}

	if (is_bad_helo(in->helo)) {
		score += 20;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "invalid-helo";
	}

	if (mail_from_email[0] && !mail_from_domain[0]) {
		score += 15;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "malformed-mail-from";
	}

	if (mail_from_domain[0] && is_suspicious_tld(mail_from_domain)) {
		score += 15;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "suspicious-sender-tld";
	}

	if (from_domain[0] && reply_to_domain[0] && strcmp(from_domain, reply_to_domain) != 0) {
		score += 20;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "reply-to-domain-mismatch";
	}

	if (from_domain[0] && mail_from_domain[0] && strcmp(from_domain, mail_from_domain) != 0) {
		score += 20;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "from-mailfrom-mismatch";
	}

	const char *excerpt = in->text_excerpt ? in->text_excerpt : "";
	size_t slen = strlen(in->subject);
	size_t elen = strlen(excerpt);
	size_t clen = slen + 1 + elen + 1;
	char *combined = malloc(clen);
	if (combined) {
		memcpy(combined, in->subject, slen);
		combined[slen] = '\n';
		memcpy(combined + slen + 1, excerpt, elen);
		combined[slen + 1 + elen] = '\0';

		int content_score = 0;
		for (int i = 0; i < 5; i++) {
			if (match_content_pattern(combined, i)) {
				int remaining = 45 - content_score;
				if (remaining <= 0) break;
				int w = k_patterns[i].weight;
				content_score += (w < remaining) ? w : remaining;
				if (rc < EE_MAX_REASONS) reasons[rc++] = k_patterns[i].id;
			}
		}
		score += content_score;
		free(combined);
	}

	int urls = count_urls(excerpt);
	if (urls >= 10) {
		score += 25;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "many-urls";
	} else if (urls >= 5) {
		score += 15;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "several-urls";
	}

	if (has_shortener_url(excerpt)) {
		score += 15;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "url-shortener";
	}

	if (has_raw_ip_url(excerpt)) {
		score += 25;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "raw-ip-url";
	}

	if (subject_looks_spammy(in->subject)) {
		score += 10;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "spammy-subject-style";
	}

	if (rate_exceeded) {
		score = (score > 0 ? score : 0) + st->rate_limit_penalty;
		if (rc < EE_MAX_REASONS) reasons[rc++] = "rate-limit-exceeded";
	}

	if (score < 0) score = 0;
	if (score > 100) score = 100;

	const char *verdict = (score >= st->reject_threshold)       ? "reject"
	                      : (score >= st->quarantine_threshold) ? "quarantine"
	                                                            : "allow";
	if (out_blocked) *out_blocked = (strcmp(verdict, "allow") != 0);

	int off = snprintf(out, cap, "{\"verdict\":\"%s\",\"score\":%d,\"reasons\":[", verdict, score);
	if (off < 0 || (size_t)off >= cap) return -1;
	for (size_t i = 0; i < rc; i++) {
		int n = snprintf(out + off, cap - (size_t)off, "%s\"%s\"", i > 0 ? "," : "", reasons[i]);
		if (n < 0 || (size_t)off + (size_t)n >= cap) return -1;
		off += n;
	}
	int n = snprintf(out + off, cap - (size_t)off, "],\"ttlSec\":%d}", st->ttl_sec);
	if (n < 0 || (size_t)off + (size_t)n >= cap) return -1;
	return off + n;
}

/* ---- Config parsing ------------------------------------------------------------------------ */

static void parse_arg_kv(const char *arg, const char *key, char *out, size_t cap) {
	if (!arg || !key || !out || cap == 0) return;
	size_t klen = strlen(key);
	const char *p = arg;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ';' || *p == ',')) p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		const char *end = p;
		while (*end && !isspace((unsigned char)*end) && *end != ';') end++;
		if (eq && eq < end && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			trim_copy(eq + 1, (size_t)(end - (eq + 1)), out, cap);
			return;
		}
		p = end;
	}
}

static int parse_int_or(const char *s, int def) {
	if (!s || !*s) return def;
	char *end = NULL;
	long v = strtol(s, &end, 10);
	if (end == s || *end != '\0') return def;
	return (int)v;
}

/* ---- ABI callbacks ------------------------------------------------------------------------- */

static void *ee_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	const char *arg = (host && host->arg) ? host->arg : NULL;

	char bind_host[128] = "";
	const char *env_host = getenv("ESTROGEN_EMAIL_HOST");
	if (env_host) trim_copy(env_host, strlen(env_host), bind_host, sizeof(bind_host));
	parse_arg_kv(arg, "host", bind_host, sizeof(bind_host));
	if (strcmp(bind_host, "127.0.0.1") != 0 && strcmp(bind_host, "::1") != 0) {
		if (err && err_cap) {
			snprintf(err, err_cap, "Refusing to start without loopback ESTROGEN_EMAIL_HOST");
		}
		return NULL;
	}

	char token[512] = "";
	const char *env_tok = getenv("ESTROGEN_EMAIL_AUTH_TOKEN");
	if (env_tok) trim_copy(env_tok, strlen(env_tok), token, sizeof(token));
	parse_arg_kv(arg, "token", token, sizeof(token));
	parse_arg_kv(arg, "auth_token", token, sizeof(token));
	if (!token[0]) {
		if (err && err_cap) {
			snprintf(err, err_cap, "Refusing to start without ESTROGEN_EMAIL_AUTH_TOKEN");
		}
		return NULL;
	}

	ee_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->mu, NULL);
	for (size_t i = 0; i < EE_RATE_BUCKETS; i++) st->ip_buckets[i] = -1;
	snprintf(st->auth_token, sizeof(st->auth_token), "%s", token);
	st->auth_token_len = strlen(st->auth_token);

	snprintf(st->check_path, sizeof(st->check_path), "%s", EE_DEFAULT_PATH);
	const char *env_path = getenv("ESTROGEN_EMAIL_CHECK_PATH");
	if (env_path && *env_path) trim_copy(env_path, strlen(env_path), st->check_path, sizeof(st->check_path));
	parse_arg_kv(arg, "path", st->check_path, sizeof(st->check_path));

	st->max_body_bytes = EE_DEFAULT_MAX_BODY;
	st->quarantine_threshold = EE_DEFAULT_QUARANTINE;
	st->reject_threshold = EE_DEFAULT_REJECT;
	st->ttl_sec = EE_DEFAULT_TTL_SEC;
	st->rate_limit_per_window = EE_DEFAULT_RATE_LIMIT;
	st->rate_window_ms = (int64_t)EE_DEFAULT_RATE_WINDOW_S * 1000LL;
	st->rate_limit_penalty = EE_DEFAULT_RATE_PENALTY;

	char buf[1024] = "";
	parse_arg_kv(arg, "max_body", buf, sizeof(buf));
	if (buf[0]) {
		int v = parse_int_or(buf, (int)EE_DEFAULT_MAX_BODY);
		if (v > 0) st->max_body_bytes = (size_t)v;
	}
	buf[0] = '\0';
	parse_arg_kv(arg, "quarantine", buf, sizeof(buf));
	if (buf[0]) st->quarantine_threshold = parse_int_or(buf, EE_DEFAULT_QUARANTINE);
	buf[0] = '\0';
	parse_arg_kv(arg, "reject", buf, sizeof(buf));
	if (buf[0]) st->reject_threshold = parse_int_or(buf, EE_DEFAULT_REJECT);
	buf[0] = '\0';
	parse_arg_kv(arg, "ttl", buf, sizeof(buf));
	if (buf[0]) st->ttl_sec = parse_int_or(buf, EE_DEFAULT_TTL_SEC);
	buf[0] = '\0';
	parse_arg_kv(arg, "rate_limit", buf, sizeof(buf));
	if (buf[0]) st->rate_limit_per_window = parse_int_or(buf, EE_DEFAULT_RATE_LIMIT);
	buf[0] = '\0';
	parse_arg_kv(arg, "rate_window", buf, sizeof(buf));
	if (buf[0]) st->rate_window_ms = (int64_t)parse_int_or(buf, EE_DEFAULT_RATE_WINDOW_S) * 1000LL;
	buf[0] = '\0';
	parse_arg_kv(arg, "rate_penalty", buf, sizeof(buf));
	if (buf[0]) st->rate_limit_penalty = parse_int_or(buf, EE_DEFAULT_RATE_PENALTY);

	const char *env_senders = getenv("ESTROGEN_EMAIL_ALLOW_SENDERS");
	char senders[1024] = "";
	if (env_senders) trim_copy(env_senders, strlen(env_senders), senders, sizeof(senders));
	parse_arg_kv(arg, "allow_senders", senders, sizeof(senders));
	parse_csv_list(senders, st->allow_senders, &st->allow_sender_count);

	const char *env_domains = getenv("ESTROGEN_EMAIL_ALLOW_DOMAINS");
	char domains[1024] = "";
	if (env_domains) trim_copy(env_domains, strlen(env_domains), domains, sizeof(domains));
	parse_arg_kv(arg, "allow_domains", domains, sizeof(domains));
	parse_csv_list(domains, st->allow_domains, &st->allow_domain_count);

	if (host) {
		st->now_ms_fn = host->now_ms;
		st->wall_sec_fn = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	st->started_ms = ee_now_ms(st);
	atomic_init(&st->requests_total, 0);
	atomic_init(&st->allowed_total, 0);
	atomic_init(&st->blocked_total, 0);
	atomic_init(&st->rate_limited_total, 0);
	atomic_init(&st->auth_failed_total, 0);
	return st;
}

static int ee_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	ee_state *st = (ee_state *)state;
	if (!st || !req || !resp || !req->path) return -1;
	uint64_t reqs = atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed) + 1;

	if (strcmp(req->path, "/healthz") == 0 && req->method && strcmp(req->method, "GET") == 0) {
		int64_t now = ee_now_ms(st);
		uint64_t up_s = now >= st->started_ms ? (uint64_t)(now - st->started_ms) / 1000ULL : 0ULL;
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"uptime_sec\":%llu,\"requests_total\":%llu,\"allowed_total\":%llu,"
		         "\"blocked_total\":%llu,\"rate_limited_total\":%llu,\"auth_failed_total\":%llu}",
		         (unsigned long long)up_s, (unsigned long long)reqs,
		         (unsigned long long)atomic_load_explicit(&st->allowed_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->blocked_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->rate_limited_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->auth_failed_total, memory_order_relaxed));
		send_json(resp, 200, json);
		return 1;
	}
	if (strcmp(req->path, "/metrics") == 0) {
		if (!req->method || strcmp(req->method, "GET") != 0) {
			send_json(resp, 405, "{\"error\":\"method not allowed\"}");
			return 1;
		}
		if (!ee_is_loopback_ip(req->client_ip)) {
			atomic_fetch_add_explicit(&st->auth_failed_total, 1, memory_order_relaxed);
			send_json(resp, 403, "{\"error\":\"forbidden\"}");
			return 1;
		}
		if (!is_authorized(st, req)) {
			atomic_fetch_add_explicit(&st->auth_failed_total, 1, memory_order_relaxed);
			send_json(resp, 401, "{\"error\":\"unauthorized\"}");
			return 1;
		}
		int64_t now = ee_now_ms(st);
		uint64_t up_s = now >= st->started_ms ? (uint64_t)(now - st->started_ms) / 1000ULL : 0ULL;
		char body[2048];
		int blen = snprintf(body, sizeof(body),
		                    "# HELP estrogen_email_up Whether estrogen_email module is running.\n"
		                    "# TYPE estrogen_email_up gauge\n"
		                    "estrogen_email_up 1\n"
		                    "# HELP estrogen_email_uptime_seconds Module uptime in seconds.\n"
		                    "# TYPE estrogen_email_uptime_seconds gauge\n"
		                    "estrogen_email_uptime_seconds %llu\n"
		                    "# HELP estrogen_email_requests_total Total HTTP requests handled.\n"
		                    "# TYPE estrogen_email_requests_total counter\n"
		                    "estrogen_email_requests_total %llu\n"
		                    "# HELP estrogen_email_allowed_total Total emails scored as allow.\n"
		                    "# TYPE estrogen_email_allowed_total counter\n"
		                    "estrogen_email_allowed_total %llu\n"
		                    "# HELP estrogen_email_blocked_total Total emails scored as quarantine or reject.\n"
		                    "# TYPE estrogen_email_blocked_total counter\n"
		                    "estrogen_email_blocked_total %llu\n"
		                    "# HELP estrogen_email_rate_limited_total Total requests that exceeded per-IP rate limit.\n"
		                    "# TYPE estrogen_email_rate_limited_total counter\n"
		                    "estrogen_email_rate_limited_total %llu\n"
		                    "# HELP estrogen_email_auth_failed_total Total authentication or loopback-gate failures.\n"
		                    "# TYPE estrogen_email_auth_failed_total counter\n"
		                    "estrogen_email_auth_failed_total %llu\n",
		                    (unsigned long long)up_s, (unsigned long long)reqs,
		                    (unsigned long long)atomic_load_explicit(&st->allowed_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->blocked_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->rate_limited_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->auth_failed_total, memory_order_relaxed));
		if (blen < 0 || (size_t)blen >= sizeof(body)) {
			send_json(resp, 500, "{\"error\":\"internal error\"}");
			return 1;
		}
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			static const char cc[] = "Cache-Control: no-store";
			memcpy(resp->extra_headers[resp->extra_header_count++], cc, sizeof(cc));
		}
		resp->status = 200;
		memcpy(resp->content_type, "text/plain; version=0.0.4; charset=utf-8",
		       sizeof("text/plain; version=0.0.4; charset=utf-8"));
		hw_app_http_resp_set_body(resp, body, (size_t)blen);
		return 1;
	}
	if (strcmp(req->path, st->check_path) != 0) {
		send_json(resp, 404, "{\"error\":\"not found\"}");
		return 1;
	}
	if (!req->method || strcmp(req->method, "POST") != 0) {
		send_json(resp, 405, "{\"error\":\"method not allowed\"}");
		return 1;
	}
	if (!is_authorized(st, req)) {
		atomic_fetch_add_explicit(&st->auth_failed_total, 1, memory_order_relaxed);
		send_json(resp, 401, "{\"error\":\"unauthorized\"}");
		return 1;
	}
	if (req->body_len > st->max_body_bytes) {
		send_json(resp, 413, "{\"error\":\"payload too large\"}");
		return 1;
	}

	ee_input in;
	int pr = parse_email_input(req->body, req->body_len, &in);
	if (pr == -1) {
		free(in.text_excerpt);
		send_json(resp, 400, "{\"error\":\"invalid json\"}");
		return 1;
	}
	if (pr == -2) {
		free(in.text_excerpt);
		send_json(resp, 400, "{\"error\":\"expected json object\"}");
		return 1;
	}

	int rate_exceeded = check_rate_limit(st, in.remote_ip, ee_now_ms(st));
	if (rate_exceeded) {
		atomic_fetch_add_explicit(&st->rate_limited_total, 1, memory_order_relaxed);
	}
	int blocked = 0;
	char json[2048];
	int jlen = score_and_format(st, &in, rate_exceeded, json, sizeof(json), &blocked);
	free(in.text_excerpt);
	if (jlen < 0) {
		send_json(resp, 500, "{\"error\":\"internal error\"}");
		return 1;
	}
	if (blocked)
		atomic_fetch_add_explicit(&st->blocked_total, 1, memory_order_relaxed);
	else
		atomic_fetch_add_explicit(&st->allowed_total, 1, memory_order_relaxed);
	send_json(resp, 200, json);
	return 1;
}

static void ee_destroy(void *state) {
	ee_state *st = (ee_state *)state;
	if (!st) return;
	for (size_t i = 0; i < EE_MAX_RATE_TRACKED_IPS; i++) {
		free(st->ip_table[i].hits_ms);
	}
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module k_estrogen_email_mod = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "estrogen_email",
    .default_mounts = {"/healthz", "/metrics", "/api/email/check"},
    .default_mount_count = 3,
    .init = ee_init,
    .on_http = ee_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = ee_destroy,
};

const hw_app_module *hw_app_estrogen_email_v1(void) {
	return &k_estrogen_email_mod;
}
