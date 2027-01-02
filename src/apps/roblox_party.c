/*
 * apps/roblox_party.c - Pure-C11 Party / Squads & Party Voice backend for Roblox.
 *
 * Thread-safe in-memory party registry protected by a mutex. Allocates deterministic
 * Cloudflare Realtime SFU voice room IDs (`party:<id>`) designed to be used directly
 * with `src/apps/roblox_voice.c`'s `/v1/voice/` endpoints.
 */
#include "roblox_party.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

// ---- Internal state types ---------------------------------------------------------------------

typedef struct rp_member {
	int active;
	int64_t user_id;
	char display_name[HW_ROBLOX_PARTY_NAME_LEN];
	int in_voice;
	int voice_muted;
	int voice_deafened;
	int64_t joined_at;
} rp_member;

typedef struct rp_invite {
	int active;
	int64_t user_id;
	int64_t invited_by;
	int64_t created_at;
} rp_invite;

typedef struct rp_party {
	int active;
	char id[HW_ROBLOX_PARTY_ID_LEN];
	char channel_id[HW_ROBLOX_PARTY_ID_LEN];
	char name[HW_ROBLOX_PARTY_NAME_LEN];
	int64_t leader_user_id;
	int64_t place_id;
	int64_t universe_id;
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
	char access_code[HW_ROBLOX_PARTY_ROOM_LEN];
	int is_open;
	size_t max_members;
	int voice_active;
	char voice_room_id[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	int64_t created_at;
	int64_t updated_at;
	rp_member members[HW_ROBLOX_PARTY_MAX_MEMBERS];
	rp_invite invites[HW_ROBLOX_PARTY_MAX_INVITES];
} rp_party;

typedef struct rp_caller {
	int64_t user_id;
	char display_name[HW_ROBLOX_PARTY_NAME_LEN];
	int has_explicit_name;
} rp_caller;

static pthread_mutex_t g_rp_mu = PTHREAD_MUTEX_INITIALIZER;
static rp_party g_rp_parties[HW_ROBLOX_PARTY_MAX_PARTIES];
static uint64_t g_rp_next_seq = 1u;
static hw_roblox_party_session_fn g_rp_session_fn = NULL;
static void *g_rp_session_ud = NULL;

// ---- Time & token helpers ---------------------------------------------------------------------

#define RP_INVITE_TTL_SEC     3600
#define RP_PARTY_IDLE_TTL_SEC (6 * 3600)
#define RP_MAX_PRESENCE_USERS 100u

static int64_t rp_now_sec(void) {
	return (int64_t)time(NULL);
}

static size_t rp_utf8_truncate_len(const char *s, size_t len) {
	if (!s || len == 0) return 0;
	size_t i = len;
	while (i > 0 && (((unsigned char)s[i - 1] & 0xc0u) == 0x80u)) {
		i--;
	}
	if (i == 0) return 0;
	unsigned char lead = (unsigned char)s[i - 1];
	size_t expected = 1;
	if ((lead & 0x80u) == 0u) {
		expected = 1;
	} else if ((lead & 0xe0u) == 0xc0u) {
		expected = 2;
	} else if ((lead & 0xf0u) == 0xe0u) {
		expected = 3;
	} else if ((lead & 0xf8u) == 0xf0u) {
		expected = 4;
	} else {
		return i - 1;
	}
	size_t actual = len - (i - 1);
	return (actual < expected) ? (i - 1) : len;
}

static void rp_sanitize_label(char *s) {
	if (!s || !s[0]) return;
	size_t r = 0;
	size_t w = 0;
	while (s[r] && ((unsigned char)s[r] <= 0x20 || (unsigned char)s[r] == 0x7f)) r++;
	for (; s[r]; r++) {
		unsigned char c = (unsigned char)s[r];
		if (c < 0x20 || c == 0x7f) continue;
		s[w++] = (char)c;
	}
	while (w > 0 && (unsigned char)s[w - 1] <= 0x20) w--;
	s[w] = '\0';
}

static int rp_is_safe_token(const char *s, size_t max_len) {
	if (!s || !s[0]) return 0;
	size_t n = 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.' || c == ':')) {
			return 0;
		}
		if (++n > max_len) return 0;
	}
	return 1;
}

static void rp_copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) {
		n = rp_utf8_truncate_len(src, cap - 1);
	}
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void rp_gen_party_id_locked(char *out, size_t cap) {
	uint64_t seq = g_rp_next_seq++;
	uint64_t ts = (uint64_t)rp_now_sec();
	uint64_t mix = (ts * 2654435761ULL) ^ (seq * 11400714819323198485ULL);
	snprintf(out, cap, "p%" PRIu64 "-%08" PRIx32, seq, (uint32_t)(mix & 0xffffffffULL));
}

static void rp_gen_access_code_locked(const char *party_id, int64_t place_id, char *out, size_t cap) {
	if (!out || cap == 0) return;
	uint64_t seq = g_rp_next_seq++;
	uint64_t ts = (uint64_t)rp_now_sec();
	uint64_t mix = (ts * 2654435761ULL) ^ (seq * 11400714819323198485ULL) ^ ((uint64_t)place_id * 0x9e3779b97f4a7c15ULL);
	char hex[16];
	snprintf(hex, sizeof(hex), "%08" PRIx32, (uint32_t)(mix & 0xffffffffULL));
	if (cap <= 14) {
		char short_code[16];
		snprintf(short_code, sizeof(short_code), "rsv-%s", hex);
		rp_copy_str(out, cap, short_code);
		return;
	}
	char id_copy[HW_ROBLOX_PARTY_ID_LEN];
	rp_copy_str(id_copy, sizeof(id_copy), party_id);
	size_t id_len = strlen(id_copy);
	size_t max_id = cap - 14;
	if (id_len > max_id) id_len = rp_utf8_truncate_len(id_copy, max_id);
	memcpy(out, "rsv-", 4);
	memcpy(out + 4, id_copy, id_len);
	out[4 + id_len] = '-';
	memcpy(out + 5 + id_len, hex, 8);
	out[13 + id_len] = '\0';
}

static void rp_format_voice_room_id(const char *party_id, char *out, size_t cap) {
	char id_copy[HW_ROBLOX_PARTY_ID_LEN];
	rp_copy_str(id_copy, sizeof(id_copy), party_id);
	snprintf(out, cap, "party:%s", id_copy);
}

// ---- Dynamic buffer & JSON serialization helpers ----------------------------------------------

static int rp_buf_push(hw_buf *b, char ch) {
	return hw_buf_append_u8(b, (uint8_t)ch);
}

static int rp_buf_printf(hw_buf *b, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	va_list ap2;
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return -1;
	}
	char stack[512];
	if ((size_t)n < sizeof(stack)) {
		vsnprintf(stack, sizeof(stack), fmt, ap2);
		va_end(ap2);
		return hw_buf_append(b, stack, (size_t)n);
	}
	char *tmp = malloc((size_t)n + 1);
	if (!tmp) {
		va_end(ap2);
		return -1;
	}
	vsnprintf(tmp, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	int rc = hw_buf_append(b, tmp, (size_t)n);
	free(tmp);
	return rc;
}

static int rp_buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (rp_buf_push(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\b') {
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
		} else if (c == '\f') {
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, esc, 6) != 0) return -1;
		}
	}
	return rp_buf_push(b, '"');
}

// ---- HTTP response helpers --------------------------------------------------------------------

static void rp_add_cors_headers(hw_app_http_resp *resp) {
	if (!resp) return;
	static const char *const k_hdrs[] = {
	    "Access-Control-Allow-Origin: *",
	    "Access-Control-Allow-Methods: GET, HEAD, POST, OPTIONS",
	    "Access-Control-Allow-Headers: Content-Type, Authorization, X-Roblox-User-Id, X-CSRF-Token",
	    "Cache-Control: no-store",
	};
	for (size_t i = 0; i < sizeof(k_hdrs) / sizeof(k_hdrs[0]); i++) {
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", k_hdrs[i]);
		}
	}
}

static int rp_send_json(hw_app_http_resp *resp, int status, const char *data, size_t len, int is_head) {
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	rp_add_cors_headers(resp);
	if (is_head) {
		resp->head_content_length = (uint64_t)len;
		resp->has_head_len = 1;
		return 1;
	}
	if (len > 0 && hw_app_http_resp_set_body(resp, data, len) != 0) return -1;
	return 1;
}

static int rp_send_static_json(hw_app_http_resp *resp, int status, const char *json, int is_head) {
	return rp_send_json(resp, status, json, json ? strlen(json) : 0, is_head);
}

static int rp_send_405(hw_app_http_resp *resp, const char *allow, int is_head) {
	if (resp && allow && allow[0] && resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Allow: %s", allow);
	}
	return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
}

static int rp_send_options(hw_app_http_resp *resp) {
	resp->status = 204;
	rp_add_cors_headers(resp);
	return 1;
}

// ---- Minimal JSON & query/header parsers ------------------------------------------------------

static int rp_parse_i64_strict(const char *s, int64_t *out) {
	if (!s || !s[0] || !out) return 0;
	while (*s == ' ' || *s == '\t') s++;
	if (!*s) return 0;
	const char *p = s;
	if (*p == '-') p++;
	if (!isdigit((unsigned char)*p)) return 0;
	errno = 0;
	char *endp = NULL;
	long long val = strtoll(s, &endp, 10);
	if (errno == ERANGE || !endp || endp == s) return 0;
	while (*endp == ' ' || *endp == '\t') endp++;
	if (*endp != '\0') return 0;
	*out = (int64_t)val;
	return 1;
}

static int rp_is_json_delim(char c) {
	return c == ',' || c == '}' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int rp_hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

static size_t rp_utf8_encode(uint32_t cp, char out[4]) {
	if (cp >= 0xd800u && cp <= 0xdfffu) {
		cp = 0xfffdu;
	}
	if (cp <= 0x7fu) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp <= 0x7ffu) {
		out[0] = (char)(0xc0u | (cp >> 6));
		out[1] = (char)(0x80u | (cp & 0x3fu));
		return 2;
	}
	if (cp <= 0xffffu) {
		out[0] = (char)(0xe0u | (cp >> 12));
		out[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		out[2] = (char)(0x80u | (cp & 0x3fu));
		return 3;
	}
	if (cp <= 0x10ffffu) {
		out[0] = (char)(0xf0u | (cp >> 18));
		out[1] = (char)(0x80u | ((cp >> 12) & 0x3fu));
		out[2] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		out[3] = (char)(0x80u | (cp & 0x3fu));
		return 4;
	}
	return 0;
}

static int rp_body_is_json_object_or_empty(const hw_app_http_req *req) {
	if (!req || req->body_len == 0) return 1;
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) return 0;
	if (!req->body) return 0;
	const char *p = (const char *)req->body;
	const char *end = p + req->body_len;
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	if (p == end) return 1;
	const char *q = end;
	while (q > p && (q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\r' || q[-1] == '\n')) q--;
	return (*p == '{' && q[-1] == '}');
}

static const char *rp_json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *rp_json_skip_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return p;
	p++;
	while (p < end) {
		if (*p == '\\') {
			p += (p + 1 < end) ? 2 : 1;
			continue;
		}
		if (*p == '"') return p + 1;
		p++;
	}
	return end;
}

static const char *rp_json_skip_value(const char *p, const char *end) {
	p = rp_json_skip_ws(p, end);
	if (p >= end) return end;
	if (*p == '"') return rp_json_skip_string(p, end);
	if (*p == '{' || *p == '[') {
		char stack[64];
		size_t depth = 0;
		stack[depth++] = (*p == '{') ? '}' : ']';
		p++;
		while (p < end && depth > 0) {
			if (*p == '"') {
				p = rp_json_skip_string(p, end);
			} else if (*p == '{' || *p == '[') {
				if (depth < sizeof(stack)) {
					stack[depth++] = (*p == '{') ? '}' : ']';
				} else {
					return end;
				}
				p++;
			} else if (*p == '}' || *p == ']') {
				if (*p != stack[depth - 1]) return end;
				depth--;
				p++;
			} else {
				p++;
			}
		}
		return p;
	}
	while (p < end && !rp_is_json_delim(*p)) p++;
	return p;
}

static int rp_json_find_key(const char *json, size_t len, const char *key, const char **val_out) {
	if (!json || len == 0 || !key || !val_out) return 0;
	const char *p = json;
	const char *end = json + len;
	p = rp_json_skip_ws(p, end);
	if (p >= end || *p != '{') return 0;
	p++;
	size_t klen = strlen(key);
	while (p < end) {
		p = rp_json_skip_ws(p, end);
		if (p >= end || *p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') break;
		const char *kstart = p + 1;
		const char *kend = rp_json_skip_string(p, end);
		if (kend <= kstart || kend[-1] != '"') break;
		size_t cur_klen = (size_t)((kend - 1) - kstart);
		p = rp_json_skip_ws(kend, end);
		if (p >= end || *p != ':') break;
		p = rp_json_skip_ws(p + 1, end);
		if (cur_klen == klen && memcmp(kstart, key, klen) == 0) {
			*val_out = p;
			return 1;
		}
		p = rp_json_skip_value(p, end);
	}
	return 0;
}

static int rp_json_get_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = NULL;
	if (!rp_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v >= end || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (v < end && *v != '"') {
		char ch = *v++;
		if (ch == '\\') {
			if (v >= end) {
				out[0] = '\0';
				return 0;
			}
			char esc = *v++;
			if (esc == 'n') {
				ch = '\n';
			} else if (esc == 'r') {
				ch = '\r';
			} else if (esc == 't') {
				ch = '\t';
			} else if (esc == 'b') {
				ch = '\b';
			} else if (esc == 'f') {
				ch = '\f';
			} else if (esc == '"' || esc == '\\' || esc == '/') {
				ch = esc;
			} else if (esc == 'u' && v + 4 <= end) {
				int h0 = rp_hex_val(v[0]);
				int h1 = rp_hex_val(v[1]);
				int h2 = rp_hex_val(v[2]);
				int h3 = rp_hex_val(v[3]);
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
					out[0] = '\0';
					return 0;
				}
				uint32_t cp = (uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				v += 4;
				if (cp >= 0xd800u && cp <= 0xdbffu && v + 6 <= end && v[0] == '\\' && v[1] == 'u') {
					int l0 = rp_hex_val(v[2]);
					int l1 = rp_hex_val(v[3]);
					int l2 = rp_hex_val(v[4]);
					int l3 = rp_hex_val(v[5]);
					if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
						uint32_t lo = (uint32_t)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
						if (lo >= 0xdc00u && lo <= 0xdfffu) {
							cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
							v += 6;
						}
					}
				}
				if (cp == 0) {
					out[0] = '\0';
					return 0;
				}
				char utf8[4];
				size_t ulen = rp_utf8_encode(cp, utf8);
				if (ulen > 0 && o + ulen < cap) {
					memcpy(out + o, utf8, ulen);
					o += ulen;
				}
				continue;
			} else {
				ch = esc;
			}
		}
		if (o + 1 < cap) out[o++] = ch;
	}
	o = rp_utf8_truncate_len(out, o);
	out[o] = '\0';
	return (v < end && *v == '"') ? 1 : 0;
}

static int rp_json_get_bool(const char *json, size_t len, const char *key, int *out) {
	if (!out) return 0;
	const char *v = NULL;
	if (!rp_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v + 4 <= end && memcmp(v, "true", 4) == 0 && (v + 4 == end || rp_is_json_delim(v[4]))) {
		*out = 1;
		return 1;
	}
	if (v + 5 <= end && memcmp(v, "false", 5) == 0 && (v + 5 == end || rp_is_json_delim(v[5]))) {
		*out = 0;
		return 1;
	}
	return 0;
}

static int rp_json_get_i64(const char *json, size_t len, const char *key, int64_t *out) {
	if (!out) return 0;
	const char *v = NULL;
	if (!rp_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	int quoted = 0;
	if (v < end && *v == '"') {
		quoted = 1;
		v++;
	}
	char num[64];
	size_t o = 0;
	if (v < end && *v == '-') num[o++] = *v++;
	while (v < end && isdigit((unsigned char)*v) && o + 1 < sizeof(num)) {
		num[o++] = *v++;
	}
	if (o == 0 || (o == 1 && num[0] == '-')) return 0;
	if (quoted) {
		if (v >= end || *v != '"') return 0;
	} else {
		if (v < end && !rp_is_json_delim(*v)) return 0;
	}
	num[o] = '\0';
	return rp_parse_i64_strict(num, out);
}

static size_t rp_json_get_i64_array(const char *json, size_t len, const char *key, int64_t *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	const char *v = NULL;
	if (!rp_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v >= end || *v != '[') return 0;
	v++;
	size_t count = 0;
	while (v < end && count < max_out) {
		v = rp_json_skip_ws(v, end);
		if (v >= end || *v == ']') break;
		if (*v == ',') {
			v++;
			continue;
		}
		const char *elem_start = v;
		int quoted = 0;
		if (*v == '"') {
			quoted = 1;
			v++;
		}
		char num[64];
		size_t o = 0;
		if (v < end && *v == '-') num[o++] = *v++;
		while (v < end && isdigit((unsigned char)*v) && o + 1 < sizeof(num)) {
			num[o++] = *v++;
		}
		int valid_tok = (o > 0 && !(o == 1 && num[0] == '-'));
		if (valid_tok && quoted) {
			valid_tok = (v < end && *v == '"');
			if (valid_tok) v++;
		} else if (valid_tok) {
			valid_tok = (v >= end || rp_is_json_delim(*v));
		}
		if (valid_tok) {
			num[o] = '\0';
			int64_t val = 0;
			if (rp_parse_i64_strict(num, &val) && val > 0) {
				out[count++] = val;
			}
		} else {
			v = rp_json_skip_value(elem_start, end);
		}
		v = rp_json_skip_ws(v, end);
		if (v < end && *v == ',') {
			v++;
		} else if (v < end && *v == ']') {
			break;
		} else {
			v = rp_json_skip_value(v, end);
		}
	}
	return count;
}

static int rp_query_get_param(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !key || !out || cap == 0) return 0;
	out[0] = '\0';
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		if (eq) {
			size_t cur_klen = (size_t)(eq - p);
			if (cur_klen == klen && memcmp(p, key, klen) == 0) {
				const char *v = eq + 1;
				size_t vlen = seg_len - cur_klen - 1;
				size_t o = 0;
				for (size_t i = 0; i < vlen && o + 1 < cap; i++) {
					if (v[i] == '%' && i + 2 < vlen && isxdigit((unsigned char)v[i + 1]) &&
					    isxdigit((unsigned char)v[i + 2])) {
						char hx[3] = {v[i + 1], v[i + 2], '\0'};
						long ch = strtol(hx, NULL, 16);
						if (ch == 0) {
							out[0] = '\0';
							return 0;
						}
						out[o++] = (char)ch;
						i += 2;
					} else if (v[i] == '+') {
						out[o++] = ' ';
					} else {
						out[o++] = v[i];
					}
				}
				o = rp_utf8_truncate_len(out, o);
				out[o] = '\0';
				return 1;
			}
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static size_t rp_query_get_limit(const char *query, size_t def_limit, size_t max_limit) {
	if (!query) return def_limit;
	char qbuf[32];
	if (!rp_query_get_param(query, "limit", qbuf, sizeof(qbuf)) || !qbuf[0]) {
		return def_limit;
	}
	int64_t val = 0;
	if (!rp_parse_i64_strict(qbuf, &val) || val < 1) return def_limit;
	return ((size_t)val > max_limit) ? max_limit : (size_t)val;
}

static const char *rp_get_header(const hw_app_http_req *req, const char *name) {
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

static size_t rp_query_get_i64_csv(const char *query, const char *key, int64_t *out, size_t max_out) {
	char raw[1024];
	if (!rp_query_get_param(query, key, raw, sizeof(raw)) || !raw[0]) return 0;
	size_t count = 0;
	const char *p = raw;
	while (*p && count < max_out) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *comma = strchr(p, ',');
		size_t seg_len = comma ? (size_t)(comma - p) : strlen(p);
		if (seg_len > 0 && seg_len < 64) {
			char tok[64];
			memcpy(tok, p, seg_len);
			tok[seg_len] = '\0';
			int64_t val = 0;
			if (rp_parse_i64_strict(tok, &val) && val > 0) {
				out[count++] = val;
			}
		}
		if (!comma) break;
		p = comma + 1;
	}
	return count;
}

// ---- Caller resolution ------------------------------------------------------------------------

static int rp_resolve_caller(const hw_app_http_req *req, rp_caller *out) {
	memset(out, 0, sizeof(*out));
	if (!req) return 0;

	pthread_mutex_lock(&g_rp_mu);
	hw_roblox_party_session_fn fn = g_rp_session_fn;
	void *ud = g_rp_session_ud;
	pthread_mutex_unlock(&g_rp_mu);

	if (fn) {
		int64_t uid = 0;
		char dname[HW_ROBLOX_PARTY_NAME_LEN];
		memset(dname, 0, sizeof(dname));
		int fn_rc = fn(ud, req, &uid, dname, sizeof(dname));
		if (fn_rc < 0) return -1;
		if (fn_rc == 1 && uid > 0) {
			out->user_id = uid;
			rp_copy_str(out->display_name, sizeof(out->display_name), dname);
			rp_sanitize_label(out->display_name);
			if (out->display_name[0]) {
				out->has_explicit_name = 1;
			} else {
				snprintf(out->display_name, sizeof(out->display_name), "User %" PRId64, uid);
			}
			return 1;
		}
	}

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	int64_t uid = 0;
	if (body && body_len > 0) {
		if (!rp_json_get_i64(body, body_len, "userId", &uid)) {
			if (!rp_json_get_i64(body, body_len, "creatorUserId", &uid)) {
				(void)rp_json_get_i64(body, body_len, "requesterUserId", &uid);
			}
		}
		if (!rp_json_get_str(body, body_len, "displayName", out->display_name, sizeof(out->display_name))) {
			(void)rp_json_get_str(body, body_len, "username", out->display_name, sizeof(out->display_name));
		}
	}
	if (uid <= 0) {
		const char *hdr = rp_get_header(req, "X-Roblox-User-Id");
		if (hdr && hdr[0]) {
			int64_t val = 0;
			if (rp_parse_i64_strict(hdr, &val) && val > 0) uid = val;
		}
	}
	if (uid <= 0 && req->query) {
		char qbuf[64];
		if (rp_query_get_param(req->query, "userId", qbuf, sizeof(qbuf)) && qbuf[0]) {
			int64_t val = 0;
			if (rp_parse_i64_strict(qbuf, &val) && val > 0) uid = val;
		}
	}
	if (uid <= 0) return 0;
	out->user_id = uid;
	rp_sanitize_label(out->display_name);
	if (out->display_name[0]) {
		out->has_explicit_name = 1;
	} else {
		snprintf(out->display_name, sizeof(out->display_name), "User %" PRId64, uid);
	}
	return 1;
}

// ---- Locked party registry helpers ------------------------------------------------------------

static rp_party *rp_find_party_by_id_locked(const char *id) {
	if (!id || !id[0]) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (g_rp_parties[i].active && strcmp(g_rp_parties[i].id, id) == 0) {
			return &g_rp_parties[i];
		}
	}
	return NULL;
}

static rp_party *rp_find_party_by_channel_locked(const char *channel_id) {
	if (!channel_id || !channel_id[0]) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (g_rp_parties[i].active && g_rp_parties[i].channel_id[0] &&
		    strcmp(g_rp_parties[i].channel_id, channel_id) == 0) {
			return &g_rp_parties[i];
		}
	}
	return NULL;
}

static rp_party *rp_find_party_by_access_code_locked(const char *access_code) {
	if (!access_code || !access_code[0]) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (g_rp_parties[i].active && g_rp_parties[i].access_code[0] &&
		    strcmp(g_rp_parties[i].access_code, access_code) == 0) {
			return &g_rp_parties[i];
		}
	}
	return NULL;
}

static rp_party *rp_find_party_by_id_or_channel_locked(const char *id_or_channel) {
	rp_party *p = rp_find_party_by_id_locked(id_or_channel);
	if (p) return p;
	return rp_find_party_by_channel_locked(id_or_channel);
}

static rp_party *rp_find_party_for_user_locked(int64_t user_id) {
	if (user_id <= 0) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (!g_rp_parties[i].active) continue;
		for (size_t j = 0; j < HW_ROBLOX_PARTY_MAX_MEMBERS; j++) {
			if (g_rp_parties[i].members[j].active && g_rp_parties[i].members[j].user_id == user_id) {
				return &g_rp_parties[i];
			}
		}
	}
	return NULL;
}

static size_t rp_party_max_members(const rp_party *p) {
	if (!p || p->max_members < 2u || p->max_members > HW_ROBLOX_PARTY_MAX_MEMBERS) {
		return HW_ROBLOX_PARTY_MAX_MEMBERS;
	}
	return p->max_members;
}

static size_t rp_clamp_max_members(int64_t val) {
	if (val < 2) return 2u;
	if (val > (int64_t)HW_ROBLOX_PARTY_MAX_MEMBERS) return HW_ROBLOX_PARTY_MAX_MEMBERS;
	return (size_t)val;
}

static int rp_json_get_privacy(const char *json, size_t len, int *is_open_out) {
	if (!json || len == 0 || !is_open_out) return 0;
	int bval = 0;
	if (rp_json_get_bool(json, len, "isOpen", &bval)) {
		*is_open_out = bval ? 1 : 0;
		return 1;
	}
	char pstr[32];
	if (rp_json_get_str(json, len, "privacy", pstr, sizeof(pstr))) {
		if (strcasecmp(pstr, "open") == 0 || strcasecmp(pstr, "public") == 0) {
			*is_open_out = 1;
			return 1;
		}
		if (strcasecmp(pstr, "invite_only") == 0 || strcasecmp(pstr, "invite-only") == 0 ||
		    strcasecmp(pstr, "private") == 0) {
			*is_open_out = 0;
			return 1;
		}
	}
	return 0;
}

static rp_party *rp_alloc_party_locked(void) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (!g_rp_parties[i].active) {
			memset(&g_rp_parties[i], 0, sizeof(g_rp_parties[i]));
			g_rp_parties[i].active = 1;
			g_rp_parties[i].max_members = HW_ROBLOX_PARTY_MAX_MEMBERS;
			return &g_rp_parties[i];
		}
	}
	return NULL;
}

static rp_member *rp_find_member_locked(rp_party *p, int64_t user_id) {
	if (!p || user_id <= 0) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (p->members[i].active && p->members[i].user_id == user_id) return &p->members[i];
	}
	return NULL;
}

static size_t rp_count_members_locked(const rp_party *p) {
	size_t n = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (p->members[i].active) n++;
	}
	return n;
}

static void rp_prune_stale_parties_locked(int64_t now) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		rp_party *p = &g_rp_parties[i];
		if (!p->active || p->voice_active) continue;
		if (p->updated_at > 0 && now > p->updated_at && (now - p->updated_at) >= RP_PARTY_IDLE_TTL_SEC) {
			memset(p, 0, sizeof(*p));
		}
	}
}

static int rp_has_free_party_slot_for_user_locked(int64_t user_id) {
	rp_prune_stale_parties_locked(rp_now_sec());
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (!g_rp_parties[i].active) return 1;
	}
	if (user_id > 0) {
		rp_party *cur = rp_find_party_for_user_locked(user_id);
		if (cur && rp_count_members_locked(cur) == 1) return 1;
	}
	return 0;
}

static int64_t rp_invite_expires_at(int64_t created_at) {
	if (created_at <= 0) return 0;
	if (created_at > INT64_MAX - RP_INVITE_TTL_SEC) return INT64_MAX;
	return created_at + RP_INVITE_TTL_SEC;
}

static int rp_invite_expired(const rp_invite *inv, int64_t now) {
	return inv->active && inv->created_at > 0 && now > inv->created_at && (now - inv->created_at) >= RP_INVITE_TTL_SEC;
}

static void rp_prune_expired_invites_locked(rp_party *p, int64_t now) {
	if (!p) return;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (rp_invite_expired(&p->invites[i], now)) {
			memset(&p->invites[i], 0, sizeof(p->invites[i]));
		}
	}
}

static size_t rp_count_free_invites_locked(rp_party *p, int64_t now) {
	rp_prune_expired_invites_locked(p, now);
	size_t n = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (!p->invites[i].active) n++;
	}
	return n;
}

static size_t rp_count_voice_members_locked(const rp_party *p) {
	size_t n = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (p->members[i].active && p->members[i].in_voice) n++;
	}
	return n;
}

static int rp_any_member_in_voice_locked(const rp_party *p) {
	return rp_count_voice_members_locked(p) > 0;
}

static rp_member *rp_add_member_locked(rp_party *p, int64_t user_id, const char *display_name, int explicit_name,
                                       int64_t now) {
	rp_member *existing = rp_find_member_locked(p, user_id);
	if (existing) {
		if (explicit_name && display_name && display_name[0]) {
			rp_copy_str(existing->display_name, sizeof(existing->display_name), display_name);
		}
		return existing;
	}
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (!p->members[i].active) {
			p->members[i].active = 1;
			p->members[i].user_id = user_id;
			if (display_name && display_name[0]) {
				rp_copy_str(p->members[i].display_name, sizeof(p->members[i].display_name), display_name);
			} else {
				snprintf(p->members[i].display_name, sizeof(p->members[i].display_name), "User %" PRId64, user_id);
			}
			p->members[i].in_voice = 0;
			p->members[i].voice_muted = 0;
			p->members[i].voice_deafened = 0;
			p->members[i].joined_at = now;
			p->updated_at = now;
			return &p->members[i];
		}
	}
	return NULL;
}

static int rp_has_invite_locked(rp_party *p, int64_t user_id) {
	int64_t now = rp_now_sec();
	rp_prune_expired_invites_locked(p, now);
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (p->invites[i].active && p->invites[i].user_id == user_id) return 1;
	}
	return 0;
}

static rp_invite *rp_find_invite_locked(rp_party *p, int64_t user_id, int64_t now) {
	rp_prune_expired_invites_locked(p, now);
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (p->invites[i].active && p->invites[i].user_id == user_id) return &p->invites[i];
	}
	return NULL;
}

static void rp_clear_invite_locked(rp_party *p, int64_t user_id) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (p->invites[i].active && p->invites[i].user_id == user_id) {
			memset(&p->invites[i], 0, sizeof(p->invites[i]));
		}
	}
}

static int rp_add_invite_locked(rp_party *p, int64_t target_uid, int64_t by_uid, int64_t now) {
	if (target_uid <= 0) return -1;
	if (rp_find_member_locked(p, target_uid)) return 0;
	rp_prune_expired_invites_locked(p, now);
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (p->invites[i].active && p->invites[i].user_id == target_uid) {
			p->invites[i].invited_by = by_uid;
			p->invites[i].created_at = now;
			p->updated_at = now;
			return 0;
		}
	}
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (!p->invites[i].active) {
			p->invites[i].active = 1;
			p->invites[i].user_id = target_uid;
			p->invites[i].invited_by = by_uid;
			p->invites[i].created_at = now;
			p->updated_at = now;
			return 0;
		}
	}
	return -1;
}

/* Removes `user_id` from `p`. Returns 1 if the party was dissolved (empty), 0 otherwise. */
static int rp_remove_member_locked(rp_party *p, int64_t user_id, int64_t now) {
	rp_member *m = rp_find_member_locked(p, user_id);
	if (!m) return 0;
	memset(m, 0, sizeof(*m));

	int64_t new_leader = 0;
	int64_t earliest_ts = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (!p->members[i].active) continue;
		if (new_leader == 0 || p->members[i].joined_at < earliest_ts) {
			new_leader = p->members[i].user_id;
			earliest_ts = p->members[i].joined_at;
		}
	}
	if (new_leader == 0) {
		memset(p, 0, sizeof(*p));
		return 1;
	}
	if (p->leader_user_id == user_id) {
		p->leader_user_id = new_leader;
	}
	if (p->voice_active && !rp_any_member_in_voice_locked(p)) {
		p->voice_active = 0;
	}
	p->updated_at = now;
	return 0;
}

static void rp_leave_other_party_locked(int64_t user_id, const char *keep_id, int64_t now) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (!g_rp_parties[i].active) continue;
		if (keep_id && strcmp(g_rp_parties[i].id, keep_id) == 0) continue;
		if (rp_find_member_locked(&g_rp_parties[i], user_id)) {
			(void)rp_remove_member_locked(&g_rp_parties[i], user_id, now);
		}
	}
}

// ---- JSON encoding for party & squad envelopes ------------------------------------------------

static int rp_append_lit(hw_buf *b, const char *lit, size_t len) {
	return hw_buf_append(b, lit, len);
}

#define RP_APPEND_LIT(b, lit) rp_append_lit((b), (lit), sizeof(lit) - 1)

static int rp_append_party_json_locked(hw_buf *b, const rp_party *p) {
	if (!p || !p->active) return hw_buf_append(b, "null", 4);
	size_t member_count = rp_count_members_locked(p);
	int rc = 0;
	rc |= hw_buf_append(b, "{\"partyId\":", 11);
	rc |= rp_buf_json_str(b, p->id);
	rc |= hw_buf_append(b, ",\"id\":", 6);
	rc |= rp_buf_json_str(b, p->id);
	rc |= hw_buf_append(b, ",\"channelId\":", 13);
	rc |= rp_buf_json_str(b, p->channel_id[0] ? p->channel_id : p->id);
	rc |= hw_buf_append(b, ",\"name\":", 8);
	rc |= rp_buf_json_str(b, p->name);
	rc |= rp_buf_printf(b, ",\"leaderUserId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ",\"roomId\":",
	                    p->leader_user_id, p->place_id, p->universe_id);
	rc |= rp_buf_json_str(b, p->room_id);
	rc |= RP_APPEND_LIT(b, ",\"reservedServerAccessCode\":");
	rc |= p->access_code[0] ? rp_buf_json_str(b, p->access_code) : RP_APPEND_LIT(b, "null");
	rc |= RP_APPEND_LIT(b, ",\"accessCode\":");
	rc |= p->access_code[0] ? rp_buf_json_str(b, p->access_code) : RP_APPEND_LIT(b, "null");
	rc |= rp_buf_printf(b, ",\"voiceActive\":%s,\"voiceRoomId\":", p->voice_active ? "true" : "false");
	rc |= rp_buf_json_str(b, p->voice_room_id);
	rc |= rp_buf_printf(b,
	                    ",\"isOpen\":%s,\"privacy\":\"%s\",\"memberCount\":%zu,\"maxMembers\":%zu,"
	                    "\"createdAt\":%" PRId64 ",\"updatedAt\":%" PRId64,
	                    p->is_open ? "true" : "false", p->is_open ? "open" : "invite_only", member_count,
	                    rp_party_max_members(p), p->created_at, p->updated_at);
	rc |= hw_buf_append(b, ",\"members\":[", 12);
	size_t emitted = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		const rp_member *m = &p->members[i];
		if (!m->active) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
		rc |= rp_buf_json_str(b, m->display_name);
		rc |= rp_buf_printf(
		    b, ",\"isLeader\":%s,\"inVoice\":%s,\"voiceMuted\":%s,\"voiceDeafened\":%s,\"joinedAt\":%" PRId64 "}",
		    m->user_id == p->leader_user_id ? "true" : "false", m->in_voice ? "true" : "false",
		    (m->in_voice && m->voice_muted) ? "true" : "false", (m->in_voice && m->voice_deafened) ? "true" : "false",
		    m->joined_at);
	}
	rc |= hw_buf_append(b, "],\"invites\":[", 13);
	emitted = 0;
	int64_t now = rp_now_sec();
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		const rp_invite *inv = &p->invites[i];
		if (!inv->active || rp_invite_expired(inv, now)) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b,
		                    "{\"userId\":%" PRId64 ",\"invitedBy\":%" PRId64 ",\"createdAt\":%" PRId64
		                    ",\"expiresAt\":%" PRId64 "}",
		                    inv->user_id, inv->invited_by, inv->created_at, rp_invite_expires_at(inv->created_at));
	}
	rc |= hw_buf_append(b, "]}", 2);
	return (rc == 0) ? 0 : -1;
}

static int rp_append_squad_json_locked(hw_buf *b, const rp_party *p) {
	if (!p || !p->active) return hw_buf_append(b, "null", 4);
	const char *ch_id = p->channel_id[0] ? p->channel_id : p->id;
	int rc = 0;
	rc |= hw_buf_append(b, "{\"squadId\":", 11);
	rc |= rp_buf_json_str(b, p->id);
	rc |= hw_buf_append(b, ",\"parentChannelId\":", 19);
	rc |= rp_buf_json_str(b, ch_id);
	rc |= hw_buf_append(b, ",\"channelId\":", 13);
	rc |= rp_buf_json_str(b, ch_id);
	rc |= rp_buf_printf(
	    b, ",\"leaderUserId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ",\"gameInstanceId\":",
	    p->leader_user_id, p->place_id, p->universe_id);
	rc |= rp_buf_json_str(b, p->room_id);
	rc |= RP_APPEND_LIT(b, ",\"reservedServerAccessCode\":");
	rc |= p->access_code[0] ? rp_buf_json_str(b, p->access_code) : RP_APPEND_LIT(b, "null");
	rc |= RP_APPEND_LIT(b, ",\"accessCode\":");
	rc |= p->access_code[0] ? rp_buf_json_str(b, p->access_code) : RP_APPEND_LIT(b, "null");
	rc |= rp_buf_printf(b, ",\"voiceActive\":%s,\"voiceRoomId\":", p->voice_active ? "true" : "false");
	rc |= rp_buf_json_str(b, p->voice_room_id);
	rc |= rp_buf_printf(b, ",\"isOpen\":%s,\"privacy\":\"%s\",\"maxMembers\":%zu", p->is_open ? "true" : "false",
	                    p->is_open ? "open" : "invite_only", rp_party_max_members(p));
	rc |= hw_buf_append(b, ",\"members\":[", 12);
	size_t emitted = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		const rp_member *m = &p->members[i];
		if (!m->active) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
		rc |= rp_buf_json_str(b, m->display_name);
		rc |= rp_buf_printf(b, ",\"state\":\"Joined\",\"inVoice\":%s,\"voiceMuted\":%s,\"voiceDeafened\":%s}",
		                    m->in_voice ? "true" : "false", (m->in_voice && m->voice_muted) ? "true" : "false",
		                    (m->in_voice && m->voice_deafened) ? "true" : "false");
	}
	rc |= hw_buf_append(b, "],\"invitedUserIds\":[", 20);
	emitted = 0;
	int64_t now = rp_now_sec();
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		const rp_invite *inv = &p->invites[i];
		if (!inv->active || rp_invite_expired(inv, now)) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "%" PRId64, inv->user_id);
	}
	rc |= hw_buf_append(b, "]}", 2);
	return (rc == 0) ? 0 : -1;
}

// ---- Path matching helper for /roblox/party/<id>[/<action>] -----------------------------------

static int rp_parse_party_path(const char *path, char *id_out, size_t id_cap, char *action_out, size_t action_cap) {
	static const char k_prefix[] = "/roblox/party/";
	size_t plen = sizeof(k_prefix) - 1;
	if (!path || strncmp(path, k_prefix, plen) != 0) return 0;
	const char *rest = path + plen;
	if (!rest[0]) return 0;
	const char *slash = strchr(rest, '/');
	size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
	if (id_len == 0 || id_len >= id_cap) return 0;
	memcpy(id_out, rest, id_len);
	id_out[id_len] = '\0';
	if (action_out && action_cap > 0) {
		if (slash && slash[1]) {
			size_t alen = strlen(slash + 1);
			if (alen > 0 && (slash + 1)[alen - 1] == '/') alen--;
			if (alen >= action_cap) return 0;
			memcpy(action_out, slash + 1, alen);
			action_out[alen] = '\0';
		} else {
			action_out[0] = '\0';
		}
	}
	return 1;
}

// ---- Route handlers: /roblox/party/* ----------------------------------------------------------

static int rp_handle_create(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	char name[HW_ROBLOX_PARTY_NAME_LEN];
	char channel_id[HW_ROBLOX_PARTY_ID_LEN];
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
	memset(name, 0, sizeof(name));
	memset(channel_id, 0, sizeof(channel_id));
	memset(room_id, 0, sizeof(room_id));
	int64_t place_id = 0;
	int64_t universe_id = 0;
	int64_t max_members_req = 0;
	int has_max_members = 0;
	int is_open = 0;
	int is_reserved = 0;
	char access_code[HW_ROBLOX_PARTY_ROOM_LEN];
	memset(access_code, 0, sizeof(access_code));
	int64_t invited[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t invited_count = 0;

	if (body && body_len > 0) {
		(void)rp_json_get_str(body, body_len, "name", name, sizeof(name));
		rp_sanitize_label(name);
		if (!rp_json_get_str(body, body_len, "channelId", channel_id, sizeof(channel_id))) {
			(void)rp_json_get_str(body, body_len, "parentChannelId", channel_id, sizeof(channel_id));
		}
		(void)rp_json_get_i64(body, body_len, "placeId", &place_id);
		(void)rp_json_get_i64(body, body_len, "universeId", &universe_id);
		if (!rp_json_get_str(body, body_len, "roomId", room_id, sizeof(room_id))) {
			(void)rp_json_get_str(body, body_len, "gameInstanceId", room_id, sizeof(room_id));
		}
		if (!rp_json_get_str(body, body_len, "reservedServerAccessCode", access_code, sizeof(access_code))) {
			(void)rp_json_get_str(body, body_len, "accessCode", access_code, sizeof(access_code));
		}
		if (!rp_json_get_bool(body, body_len, "reserved", &is_reserved)) {
			(void)rp_json_get_bool(body, body_len, "isReserved", &is_reserved);
		}
		if (rp_json_get_i64(body, body_len, "maxMembers", &max_members_req)) {
			has_max_members = 1;
		}
		(void)rp_json_get_privacy(body, body_len, &is_open);
		invited_count = rp_json_get_i64_array(body, body_len, "invitedUserIds", invited, HW_ROBLOX_PARTY_MAX_INVITES);
	}
	if (place_id < 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_place_id\"}", is_head);
	}
	if (channel_id[0] && !rp_is_safe_token(channel_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_channel_id\"}", is_head);
	}
	if (room_id[0] && !rp_is_safe_token(room_id, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_room_id\"}", is_head);
	}
	if (access_code[0] && !rp_is_safe_token(access_code, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_access_code\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int rc = 0;

	int status = 201;
	const char *err_code = NULL;

	pthread_mutex_lock(&g_rp_mu);
	rp_prune_stale_parties_locked(now);
	if (channel_id[0] && rp_find_party_by_id_or_channel_locked(channel_id) != NULL) {
		status = 409;
		err_code = "channel_already_in_use";
	} else if (!rp_has_free_party_slot_for_user_locked(caller.user_id)) {
		status = 503;
		err_code = "party_capacity_reached";
	} else {
		rp_leave_other_party_locked(caller.user_id, NULL, now);
		rp_party *p = rp_alloc_party_locked();
		if (!p) {
			status = 503;
			err_code = "party_capacity_reached";
		} else {
			rp_gen_party_id_locked(p->id, sizeof(p->id));
			rp_copy_str(p->channel_id, sizeof(p->channel_id), channel_id[0] ? channel_id : p->id);
			rp_copy_str(p->name, sizeof(p->name), name[0] ? name : "Party");
			p->leader_user_id = caller.user_id;
			p->place_id = (place_id > 0) ? place_id : 0;
			p->universe_id = (p->place_id > 0) ? ((universe_id > 0) ? universe_id : p->place_id) : 0;
			p->is_open = is_open ? 1 : 0;
			p->max_members = has_max_members ? rp_clamp_max_members(max_members_req) : HW_ROBLOX_PARTY_MAX_MEMBERS;
			if (room_id[0]) {
				rp_copy_str(p->room_id, sizeof(p->room_id), room_id);
			} else if (p->place_id > 0) {
				char id_copy[HW_ROBLOX_PARTY_ID_LEN];
				char gen_room[HW_ROBLOX_PARTY_ID_LEN + 32];
				rp_copy_str(id_copy, sizeof(id_copy), p->id);
				snprintf(gen_room, sizeof(gen_room), "party-%s-%" PRId64, id_copy, p->place_id);
				rp_copy_str(p->room_id, sizeof(p->room_id), gen_room);
			}
			if (p->place_id > 0) {
				if (access_code[0]) {
					rp_copy_str(p->access_code, sizeof(p->access_code), access_code);
				} else if (is_reserved) {
					rp_gen_access_code_locked(p->id, p->place_id, p->access_code, sizeof(p->access_code));
				}
			}
			rp_format_voice_room_id(p->id, p->voice_room_id, sizeof(p->voice_room_id));
			p->created_at = now;
			p->updated_at = now;
			(void)rp_add_member_locked(p, caller.user_id, caller.display_name, caller.has_explicit_name, now);
			for (size_t i = 0; i < invited_count; i++) {
				if (invited[i] > 0 && invited[i] != caller.user_id) {
					(void)rp_add_invite_locked(p, invited[i], caller.user_id, now);
				}
			}
			rc = rp_append_party_json_locked(&party_json, p);
			if (rc != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 201) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"party\":", 19) == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 201, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_invites(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	size_t limit = rp_query_get_limit(req->query, HW_ROBLOX_PARTY_MAX_PARTIES, HW_ROBLOX_PARTY_MAX_PARTIES);
	hw_buf out;
	hw_buf_init(&out);
	int rc = RP_APPEND_LIT(&out, "{\"ok\":true,\"invites\":[");
	size_t emitted = 0;

	pthread_mutex_lock(&g_rp_mu);
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES && emitted < limit; i++) {
		rp_party *p = &g_rp_parties[i];
		if (!p->active) continue;
		rp_invite *inv = rp_find_invite_locked(p, caller.user_id, now);
		if (!inv) continue;
		if (emitted++ > 0) rc |= rp_buf_push(&out, ',');
		rc |= RP_APPEND_LIT(&out, "{\"partyId\":");
		rc |= rp_buf_json_str(&out, p->id);
		rc |= RP_APPEND_LIT(&out, ",\"channelId\":");
		rc |= rp_buf_json_str(&out, p->channel_id[0] ? p->channel_id : p->id);
		rc |= RP_APPEND_LIT(&out, ",\"name\":");
		rc |= rp_buf_json_str(&out, p->name);
		rc |= rp_buf_printf(&out,
		                    ",\"leaderUserId\":%" PRId64 ",\"invitedBy\":%" PRId64
		                    ",\"memberCount\":%zu,\"maxMembers\":%zu,\"placeId\":%" PRId64
		                    ",\"voiceActive\":%s,\"createdAt\":%" PRId64 ",\"expiresAt\":%" PRId64 "}",
		                    p->leader_user_id, inv->invited_by, rp_count_members_locked(p), rp_party_max_members(p),
		                    p->place_id, p->voice_active ? "true" : "false", inv->created_at,
		                    rp_invite_expires_at(inv->created_at));
	}
	pthread_mutex_unlock(&g_rp_mu);

	rc |= RP_APPEND_LIT(&out, "]}");
	int send_rc = (rc == 0) ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_me(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	hw_buf party_json;
	hw_buf_init(&party_json);
	int rc = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_for_user_locked(caller.user_id);
	rc = rp_append_party_json_locked(&party_json, p);
	pthread_mutex_unlock(&g_rp_mu);

	if (rc != 0) {
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"party\":", 19) == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_open(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t place_filter = 0;
	int64_t universe_filter = 0;
	if (req->query) {
		char qbuf[64];
		if (rp_query_get_param(req->query, "placeId", qbuf, sizeof(qbuf)) && qbuf[0]) {
			int64_t val = 0;
			if (rp_parse_i64_strict(qbuf, &val) && val > 0) place_filter = val;
		}
		if (rp_query_get_param(req->query, "universeId", qbuf, sizeof(qbuf)) && qbuf[0]) {
			int64_t val = 0;
			if (rp_parse_i64_strict(qbuf, &val) && val > 0) universe_filter = val;
		}
	}

	int64_t now = rp_now_sec();
	size_t limit = rp_query_get_limit(req->query, HW_ROBLOX_PARTY_MAX_PARTIES, HW_ROBLOX_PARTY_MAX_PARTIES);
	hw_buf out;
	hw_buf_init(&out);
	int rc = RP_APPEND_LIT(&out, "{\"ok\":true,\"parties\":[");
	size_t emitted = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_prune_stale_parties_locked(now);
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES && emitted < limit; i++) {
		const rp_party *p = &g_rp_parties[i];
		if (!p->active || !p->is_open) continue;
		if (place_filter > 0 && p->place_id != place_filter) continue;
		if (universe_filter > 0) {
			int64_t p_uni = (p->universe_id > 0) ? p->universe_id : p->place_id;
			if (p_uni != universe_filter) continue;
		}
		size_t mcount = rp_count_members_locked(p);
		if (mcount >= rp_party_max_members(p)) continue;
		if (emitted++ > 0) rc |= rp_buf_push(&out, ',');
		rc |= rp_append_party_json_locked(&out, p);
	}
	pthread_mutex_unlock(&g_rp_mu);

	rc |= RP_APPEND_LIT(&out, "]}");
	int send_rc = (rc == 0) ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_members(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	hw_buf members_json;
	hw_buf_init(&members_json);
	int status = 200;
	const char *err_code = NULL;
	int64_t leader_id = 0;
	size_t member_count = 0;
	size_t max_members = HW_ROBLOX_PARTY_MAX_MEMBERS;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!p->is_open && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		status = 403;
		err_code = "forbidden";
	} else {
		leader_id = p->leader_user_id;
		member_count = rp_count_members_locked(p);
		max_members = rp_party_max_members(p);
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		int rc = rp_buf_push(&members_json, '[');
		size_t emitted = 0;
		for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
			const rp_member *m = &p->members[i];
			if (!m->active) continue;
			if (emitted++ > 0) rc |= rp_buf_push(&members_json, ',');
			rc |= rp_buf_printf(&members_json, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
			rc |= rp_buf_json_str(&members_json, m->display_name);
			rc |= rp_buf_printf(
			    &members_json,
			    ",\"isLeader\":%s,\"inVoice\":%s,\"voiceMuted\":%s,\"voiceDeafened\":%s,\"joinedAt\":%" PRId64 "}",
			    m->user_id == p->leader_user_id ? "true" : "false", m->in_voice ? "true" : "false",
			    (m->in_voice && m->voice_muted) ? "true" : "false",
			    (m->in_voice && m->voice_deafened) ? "true" : "false", m->joined_at);
		}
		rc |= rp_buf_push(&members_json, ']');
		if (rc != 0) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&members_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"leaderUserId\":%" PRId64 ",\"memberCount\":%zu,\"maxMembers\":%zu,\"members\":",
	                        leader_id, member_count, max_members) == 0 &&
	          hw_buf_append(&out, members_json.data, members_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&members_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_get(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!p->is_open && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		status = 403;
		err_code = "forbidden";
	} else if (rp_append_party_json_locked(&party_json, p) != 0) {
		status = 500;
		err_code = "encode_failed";
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"party\":") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_invite(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                        int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	int64_t raw_targets[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t raw_count = 0;
	if (body && body_len > 0) {
		raw_count = rp_json_get_i64_array(body, body_len, "userIds", raw_targets, HW_ROBLOX_PARTY_MAX_INVITES);
		if (raw_count == 0) {
			int64_t one = 0;
			if (rp_json_get_i64(body, body_len, "targetUserId", &one) ||
			    rp_json_get_i64(body, body_len, "inviteeUserId", &one) ||
			    rp_json_get_i64(body, body_len, "invitedUserId", &one)) {
				if (one > 0) raw_targets[raw_count++] = one;
			}
		}
	}
	int64_t targets[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t target_count = 0;
	for (size_t i = 0; i < raw_count; i++) {
		if (raw_targets[i] <= 0 || raw_targets[i] == caller.user_id) continue;
		int dup = 0;
		for (size_t j = 0; j < target_count; j++) {
			if (targets[j] == raw_targets[i]) {
				dup = 1;
				break;
			}
		}
		if (!dup) targets[target_count++] = raw_targets[i];
	}
	if (target_count == 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_target_user_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';
	size_t applied_count = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else {
		size_t needed_slots = 0;
		for (size_t i = 0; i < target_count; i++) {
			if (!rp_find_member_locked(p, targets[i]) && !rp_has_invite_locked(p, targets[i])) {
				needed_slots++;
			}
		}
		if (needed_slots > 0 && rp_count_members_locked(p) >= rp_party_max_members(p)) {
			status = 409;
			err_code = "party_full";
		} else if (needed_slots > rp_count_free_invites_locked(p, now)) {
			status = 409;
			err_code = "invite_list_full";
		} else {
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			for (size_t i = 0; i < target_count; i++) {
				if (rp_find_member_locked(p, targets[i])) continue;
				if (rp_add_invite_locked(p, targets[i], caller.user_id, now) == 0) {
					applied_count++;
				}
			}
			if (rp_append_party_json_locked(&party_json, p) != 0 ||
			    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (hw_buf_append(&out, "{\"ok\":true,\"squadId\":", 21) == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      hw_buf_append(&out, ",\"squad\":", 9) == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
		      hw_buf_append(&out, ",\"party\":", 9) == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	} else {
		ok = (hw_buf_append(&out, "{\"ok\":true,\"invitedCount\":", 26) == 0 &&
		      rp_buf_printf(&out, "%zu,\"party\":", applied_count) == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_join(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                      int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else {
		int already_member = (rp_find_member_locked(p, caller.user_id) != NULL);
		int invited = rp_has_invite_locked(p, caller.user_id);
		if (!already_member && !invited && !p->is_open) {
			status = 403;
			err_code = "invite_required";
		} else if (!already_member && rp_count_members_locked(p) >= rp_party_max_members(p)) {
			status = 409;
			err_code = "party_full";
		} else {
			if (!already_member) {
				rp_leave_other_party_locked(caller.user_id, p->id, now);
			}
			if (!rp_add_member_locked(p, caller.user_id, caller.display_name, caller.has_explicit_name, now)) {
				status = 409;
				err_code = "party_full";
			} else {
				rp_clear_invite_locked(p, caller.user_id);
				rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
				if (rp_append_party_json_locked(&party_json, p) != 0 ||
				    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
					status = 500;
					err_code = "encode_failed";
				}
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (hw_buf_append(&out, "{\"ok\":true,\"squadId\":", 21) == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      hw_buf_append(&out, ",\"squad\":", 9) == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
		      hw_buf_append(&out, ",\"party\":", 9) == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	} else {
		ok = (hw_buf_append(&out, "{\"ok\":true,\"party\":", 19) == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_leave(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                       int squad_envelope) {
	if (party_id && party_id[0] && !rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int dissolved = 0;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = (party_id && party_id[0]) ? rp_find_party_by_id_or_channel_locked(party_id)
	                                        : rp_find_party_for_user_locked(caller.user_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 404;
		err_code = "not_a_member";
	} else {
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		dissolved = rp_remove_member_locked(p, caller.user_id, now);
		if (dissolved) {
			if (hw_buf_append(&party_json, "null", 4) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		} else {
			if (rp_append_party_json_locked(&party_json, p) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (rp_buf_printf(&out, "{\"ok\":true,\"left\":true,\"dissolved\":%s,\"squadId\":",
		                    dissolved ? "true" : "false") == 0 &&
		      rp_buf_json_str(&out, resolved_id) == 0 && hw_buf_append(&out, ",\"party\":", 9) == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	} else {
		ok = (rp_buf_printf(&out, "{\"ok\":true,\"left\":true,\"dissolved\":%s,\"partyId\":",
		                    dissolved ? "true" : "false") == 0 &&
		      rp_buf_json_str(&out, resolved_id) == 0 && hw_buf_append(&out, ",\"party\":", 9) == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_kick(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                      int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	int64_t target_uid = 0;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		if (!rp_json_get_i64(b, req->body_len, "targetUserId", &target_uid)) {
			if (!rp_json_get_i64(b, req->body_len, "memberUserId", &target_uid)) {
				(void)rp_json_get_i64(b, req->body_len, "kickUserId", &target_uid);
			}
		}
	}
	if (target_uid <= 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_target_user_id\"}", is_head);
	}
	if (target_uid == caller.user_id) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"cannot_kick_self\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_kick";
	} else if (!rp_find_member_locked(p, target_uid)) {
		status = 404;
		err_code = "target_not_a_member";
	} else {
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		(void)rp_remove_member_locked(p, target_uid, now);
		rp_clear_invite_locked(p, target_uid);
		if (rp_append_party_json_locked(&party_json, p) != 0 ||
		    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"kickedUserId\":") == 0 &&
		      rp_buf_printf(&out, "%" PRId64 ",\"squadId\":", target_uid) == 0 &&
		      rp_buf_json_str(&out, resolved_id) == 0 && RP_APPEND_LIT(&out, ",\"squad\":") == 0 &&
		      hw_buf_append(&out, squad_json.data, squad_json.len) == 0 && RP_APPEND_LIT(&out, ",\"party\":") == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	} else {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"kickedUserId\":") == 0 &&
		      rp_buf_printf(&out, "%" PRId64 ",\"partyId\":", target_uid) == 0 &&
		      rp_buf_json_str(&out, resolved_id) == 0 && RP_APPEND_LIT(&out, ",\"party\":") == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_transfer(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                          int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	int64_t new_leader = 0;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		if (!rp_json_get_i64(b, req->body_len, "newLeaderUserId", &new_leader)) {
			(void)rp_json_get_i64(b, req->body_len, "targetUserId", &new_leader);
		}
	}
	if (new_leader <= 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_target_user_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = squad_envelope ? rp_find_party_by_id_or_channel_locked(party_id) : rp_find_party_by_id_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_transfer";
	} else if (!rp_find_member_locked(p, new_leader)) {
		status = 404;
		err_code = "target_not_a_member";
	} else {
		p->leader_user_id = new_leader;
		p->updated_at = now;
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		if (rp_append_party_json_locked(&party_json, p) != 0 ||
		    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"squadId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      rp_buf_printf(&out, ",\"leaderUserId\":%" PRId64 ",\"squad\":", new_leader) == 0 &&
		      hw_buf_append(&out, squad_json.data, squad_json.len) == 0 && RP_APPEND_LIT(&out, ",\"party\":") == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	} else {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      rp_buf_printf(&out, ",\"leaderUserId\":%" PRId64 ",\"party\":", new_leader) == 0 &&
		      hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_decline(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                         int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t target_uid = caller.user_id;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		int64_t body_target = 0;
		if ((rp_json_get_i64(b, req->body_len, "targetUserId", &body_target) ||
		     rp_json_get_i64(b, req->body_len, "inviteeUserId", &body_target) ||
		     rp_json_get_i64(b, req->body_len, "invitedUserId", &body_target)) &&
		    body_target > 0) {
			target_uid = body_target;
		}
	}

	int64_t now = rp_now_sec();
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else {
		rp_invite *inv = rp_find_invite_locked(p, target_uid, now);
		int caller_is_member = (rp_find_member_locked(p, caller.user_id) != NULL);
		if (!inv) {
			status = 404;
			err_code = "invite_not_found";
		} else if (target_uid != caller.user_id &&
		           !(caller_is_member && (p->leader_user_id == caller.user_id || inv->invited_by == caller.user_id))) {
			status = 403;
			err_code = "forbidden";
		} else {
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			rp_clear_invite_locked(p, target_uid);
			p->updated_at = now;
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"declined\":true,") == 0 &&
	          (squad_envelope ? RP_APPEND_LIT(&out, "\"squadId\":") : RP_APPEND_LIT(&out, "\"partyId\":")) == 0 &&
	          rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"targetUserId\":%" PRId64 "}", target_uid) == 0);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_disband(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                         int squad_envelope) {
	if (party_id && party_id[0] && !rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = (party_id && party_id[0]) ? rp_find_party_by_id_or_channel_locked(party_id)
	                                        : rp_find_party_for_user_locked(caller.user_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_disband";
	} else {
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		memset(p, 0, sizeof(*p));
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"disbanded\":true,") == 0 &&
	          (squad_envelope ? RP_APPEND_LIT(&out, "\"squadId\":") : RP_APPEND_LIT(&out, "\"partyId\":")) == 0 &&
	          rp_buf_json_str(&out, resolved_id) == 0 && RP_APPEND_LIT(&out, ",\"party\":null}") == 0);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_update(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                        int squad_envelope) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	char name[HW_ROBLOX_PARTY_NAME_LEN];
	memset(name, 0, sizeof(name));
	int has_name = 0;
	int clear_launch = 0;
	int is_open = 0;
	int has_privacy = 0;
	int64_t max_members_req = 0;
	int has_max_members = 0;
	if (body && body_len > 0) {
		if (rp_json_get_str(body, body_len, "name", name, sizeof(name))) {
			rp_sanitize_label(name);
			if (name[0]) has_name = 1;
		}
		int cl = 0;
		if (rp_json_get_bool(body, body_len, "clearLaunch", &cl) && cl) {
			clear_launch = 1;
		}
		int64_t pid = -1;
		if (rp_json_get_i64(body, body_len, "placeId", &pid) && pid == 0) {
			clear_launch = 1;
		}
		has_privacy = rp_json_get_privacy(body, body_len, &is_open);
		if (rp_json_get_i64(body, body_len, "maxMembers", &max_members_req)) {
			has_max_members = 1;
		}
	}
	if (!has_name && !clear_launch && !has_privacy && !has_max_members) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"no_valid_updates\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_update";
	} else if (has_max_members && rp_clamp_max_members(max_members_req) < rp_count_members_locked(p)) {
		status = 409;
		err_code = "max_members_below_current";
	} else {
		if (has_name) rp_copy_str(p->name, sizeof(p->name), name);
		if (clear_launch) {
			p->place_id = 0;
			p->universe_id = 0;
			p->room_id[0] = '\0';
			p->access_code[0] = '\0';
		}
		if (has_privacy) p->is_open = is_open ? 1 : 0;
		if (has_max_members) p->max_members = rp_clamp_max_members(max_members_req);
		p->updated_at = now;
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		if (rp_append_party_json_locked(&party_json, p) != 0 ||
		    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"squadId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      RP_APPEND_LIT(&out, ",\"squad\":") == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
		      RP_APPEND_LIT(&out, ",\"party\":") == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	} else {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      RP_APPEND_LIT(&out, ",\"party\":") == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_launch(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                        int squad_envelope) {
	if (party_id && party_id[0] && !rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	int64_t place_id = 0;
	int64_t universe_id = 0;
	int is_reserved = 0;
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
	char access_code[HW_ROBLOX_PARTY_ROOM_LEN];
	memset(room_id, 0, sizeof(room_id));
	memset(access_code, 0, sizeof(access_code));
	if (body && body_len > 0) {
		(void)rp_json_get_i64(body, body_len, "placeId", &place_id);
		(void)rp_json_get_i64(body, body_len, "universeId", &universe_id);
		if (!rp_json_get_str(body, body_len, "roomId", room_id, sizeof(room_id))) {
			(void)rp_json_get_str(body, body_len, "gameInstanceId", room_id, sizeof(room_id));
		}
		if (!rp_json_get_str(body, body_len, "reservedServerAccessCode", access_code, sizeof(access_code))) {
			(void)rp_json_get_str(body, body_len, "accessCode", access_code, sizeof(access_code));
		}
		if (!rp_json_get_bool(body, body_len, "reserved", &is_reserved)) {
			(void)rp_json_get_bool(body, body_len, "isReserved", &is_reserved);
		}
	}
	if (place_id <= 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_place_id\"}", is_head);
	}
	if (room_id[0] && !rp_is_safe_token(room_id, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_room_id\"}", is_head);
	}
	if (access_code[0] && !rp_is_safe_token(access_code, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_access_code\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf squad_json;
	hw_buf_init(&party_json);
	hw_buf_init(&squad_json);
	int status = 200;
	const char *err_code = NULL;
	char final_room[HW_ROBLOX_PARTY_ROOM_LEN];
	char final_access[HW_ROBLOX_PARTY_ROOM_LEN];
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	final_room[0] = '\0';
	final_access[0] = '\0';
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = (party_id && party_id[0])
	                  ? (squad_envelope ? rp_find_party_by_id_or_channel_locked(party_id)
	                                    : rp_find_party_by_id_locked(party_id))
	                  : rp_find_party_for_user_locked(caller.user_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_launch";
	} else {
		p->place_id = place_id;
		p->universe_id = (universe_id > 0) ? universe_id : place_id;
		if (room_id[0]) {
			rp_copy_str(p->room_id, sizeof(p->room_id), room_id);
		} else {
			char id_copy[HW_ROBLOX_PARTY_ID_LEN];
			char gen_room[HW_ROBLOX_PARTY_ID_LEN + 32];
			rp_copy_str(id_copy, sizeof(id_copy), p->id);
			snprintf(gen_room, sizeof(gen_room), "party-%s-%" PRId64, id_copy, place_id);
			rp_copy_str(p->room_id, sizeof(p->room_id), gen_room);
		}
		if (access_code[0]) {
			rp_copy_str(p->access_code, sizeof(p->access_code), access_code);
		} else if (is_reserved) {
			rp_gen_access_code_locked(p->id, place_id, p->access_code, sizeof(p->access_code));
		} else {
			p->access_code[0] = '\0';
		}
		p->updated_at = now;
		rp_copy_str(final_room, sizeof(final_room), p->room_id);
		rp_copy_str(final_access, sizeof(final_access), p->access_code);
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		if (rp_append_party_json_locked(&party_json, p) != 0 ||
		    (squad_envelope && rp_append_squad_json_locked(&squad_json, p) != 0)) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		hw_buf_free(&squad_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	char launch_url[HW_ROBLOX_PARTY_ROOM_LEN * 2 + 96];
	if (final_access[0]) {
		snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64 "?roomId=%s&accessCode=%s", place_id, final_room,
		         final_access);
	} else {
		snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64 "?roomId=%s", place_id, final_room);
	}

	int64_t final_universe = (universe_id > 0) ? universe_id : place_id;
	hw_buf out;
	hw_buf_init(&out);
	int ok = 0;
	if (squad_envelope) {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"squadId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      rp_buf_printf(&out, ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ",\"gameInstanceId\":", place_id,
		                    final_universe) == 0 &&
		      rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"reservedServerAccessCode\":") == 0 &&
		      (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
		      RP_APPEND_LIT(&out, ",\"accessCode\":") == 0 &&
		      (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
		      RP_APPEND_LIT(&out, ",\"launchUrl\":") == 0 && rp_buf_json_str(&out, launch_url) == 0 &&
		      RP_APPEND_LIT(&out, ",\"squad\":") == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
		      RP_APPEND_LIT(&out, ",\"party\":") == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	} else {
		ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
		      rp_buf_printf(&out, ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ",\"roomId\":", place_id,
		                    final_universe) == 0 &&
		      rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"reservedServerAccessCode\":") == 0 &&
		      (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
		      RP_APPEND_LIT(&out, ",\"accessCode\":") == 0 &&
		      (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
		      RP_APPEND_LIT(&out, ",\"launchUrl\":") == 0 && rp_buf_json_str(&out, launch_url) == 0 &&
		      RP_APPEND_LIT(&out, ",\"party\":") == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
		      rp_buf_push(&out, '}') == 0);
	}
	hw_buf_free(&party_json);
	hw_buf_free(&squad_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_status(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	hw_buf voice_members;
	hw_buf_init(&voice_members);
	int status = 200;
	const char *err_code = NULL;
	int voice_active = 0;
	size_t in_voice_count = 0;
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	voice_room[0] = '\0';
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!p->is_open && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		status = 403;
		err_code = "forbidden";
	} else {
		voice_active = p->voice_active;
		in_voice_count = rp_count_voice_members_locked(p);
		rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		int rc = rp_buf_push(&voice_members, '[');
		size_t emitted = 0;
		for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
			const rp_member *m = &p->members[i];
			if (!m->active || !m->in_voice) continue;
			if (emitted++ > 0) rc |= rp_buf_push(&voice_members, ',');
			rc |= rp_buf_printf(&voice_members, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
			rc |= rp_buf_json_str(&voice_members, m->display_name);
			rc |= rp_buf_printf(&voice_members, ",\"isLeader\":%s,\"voiceMuted\":%s,\"voiceDeafened\":%s}",
			                    m->user_id == p->leader_user_id ? "true" : "false", m->voice_muted ? "true" : "false",
			                    m->voice_deafened ? "true" : "false");
		}
		rc |= rp_buf_push(&voice_members, ']');
		if (rc != 0) {
			status = 500;
			err_code = "encode_failed";
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&voice_members);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	char peers_url[HW_ROBLOX_PARTY_VOICE_ROOM_LEN + 32];
	snprintf(peers_url, sizeof(peers_url), "/v1/voice/peers?roomId=%s", voice_room);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"voiceActive\":%s,\"inVoiceCount\":%zu,\"voiceRoomId\":",
	                        voice_active ? "true" : "false", in_voice_count) == 0 &&
	          rp_buf_json_str(&out, voice_room) == 0 && RP_APPEND_LIT(&out, ",\"voiceMembers\":") == 0 &&
	          hw_buf_append(&out, voice_members.data, voice_members.len) == 0 &&
	          RP_APPEND_LIT(&out, ",\"sfu\":{\"roomId\":") == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          RP_APPEND_LIT(&out, ",\"iceUrl\":\"/v1/voice/ice\",\"joinUrl\":\"/v1/voice/join\","
	                              "\"publishUrl\":\"/v1/voice/publish\",\"subscribeUrl\":\"/v1/voice/subscribe\","
	                              "\"answerUrl\":\"/v1/voice/answer\",\"closeUrl\":\"/v1/voice/close\","
	                              "\"peersUrl\":") == 0 &&
	          rp_buf_json_str(&out, peers_url) == 0 && RP_APPEND_LIT(&out, "}}") == 0);
	hw_buf_free(&voice_members);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_do_reserve_server(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head,
                                int squad_envelope) {
	if (party_id && party_id[0] && !rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t place_id = 0;
	if (req->body && req->body_len > 0) {
		(void)rp_json_get_i64((const char *)req->body, req->body_len, "placeId", &place_id);
	}

	int64_t now = rp_now_sec();
	int status = 200;
	const char *err_code = NULL;
	int64_t final_place = 0;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	char final_room[HW_ROBLOX_PARTY_ROOM_LEN];
	char final_access[HW_ROBLOX_PARTY_ROOM_LEN];
	resolved_id[0] = '\0';
	final_room[0] = '\0';
	final_access[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = (party_id && party_id[0]) ? rp_find_party_by_id_or_channel_locked(party_id)
	                                        : rp_find_party_for_user_locked(caller.user_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_reserve";
	} else {
		final_place = (place_id > 0) ? place_id : p->place_id;
		if (final_place <= 0) {
			status = 400;
			err_code = "invalid_place_id";
		} else {
			p->place_id = final_place;
			if (p->universe_id <= 0) p->universe_id = final_place;
			if (!p->room_id[0]) {
				char id_copy[HW_ROBLOX_PARTY_ID_LEN];
				char gen_room[HW_ROBLOX_PARTY_ID_LEN + 32];
				rp_copy_str(id_copy, sizeof(id_copy), p->id);
				snprintf(gen_room, sizeof(gen_room), "party-%s-%" PRId64, id_copy, final_place);
				rp_copy_str(p->room_id, sizeof(p->room_id), gen_room);
			}
			rp_gen_access_code_locked(p->id, final_place, p->access_code, sizeof(p->access_code));
			p->updated_at = now;
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			rp_copy_str(final_room, sizeof(final_room), p->room_id);
			rp_copy_str(final_access, sizeof(final_access), p->access_code);
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	char launch_url[HW_ROBLOX_PARTY_ROOM_LEN * 2 + 96];
	snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64 "?roomId=%s&accessCode=%s", final_place, final_room,
	         final_access);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,") == 0 &&
	          (squad_envelope ? RP_APPEND_LIT(&out, "\"squadId\":") : RP_APPEND_LIT(&out, "\"partyId\":")) == 0 &&
	          rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"placeId\":%" PRId64 ",\"roomId\":", final_place) == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"jobId\":") == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"reservedServerAccessCode\":") == 0 &&
	          rp_buf_json_str(&out, final_access) == 0 && RP_APPEND_LIT(&out, ",\"accessCode\":") == 0 &&
	          rp_buf_json_str(&out, final_access) == 0 && RP_APPEND_LIT(&out, ",\"launchUrl\":") == 0 &&
	          rp_buf_json_str(&out, launch_url) == 0 && rp_buf_push(&out, '}') == 0);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_play_with_user(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t target_uid = 0;
	char target_party_id[HW_ROBLOX_PARTY_ID_LEN];
	char target_access_code[HW_ROBLOX_PARTY_ROOM_LEN];
	target_party_id[0] = '\0';
	target_access_code[0] = '\0';
	int auto_join = 0;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		if (!rp_json_get_i64(b, req->body_len, "targetUserId", &target_uid)) {
			if (!rp_json_get_i64(b, req->body_len, "followUserId", &target_uid)) {
				(void)rp_json_get_i64(b, req->body_len, "friendUserId", &target_uid);
			}
		}
		if (!rp_json_get_str(b, req->body_len, "partyId", target_party_id, sizeof(target_party_id))) {
			(void)rp_json_get_str(b, req->body_len, "squadId", target_party_id, sizeof(target_party_id));
		}
		if (!rp_json_get_str(b, req->body_len, "reservedServerAccessCode", target_access_code,
		                     sizeof(target_access_code))) {
			(void)rp_json_get_str(b, req->body_len, "accessCode", target_access_code, sizeof(target_access_code));
		}
		(void)rp_json_get_bool(b, req->body_len, "autoJoin", &auto_join);
	}
	if (target_uid <= 0 && req->query) {
		char qbuf[64];
		if (rp_query_get_param(req->query, "targetUserId", qbuf, sizeof(qbuf)) ||
		    rp_query_get_param(req->query, "followUserId", qbuf, sizeof(qbuf)) ||
		    rp_query_get_param(req->query, "friendUserId", qbuf, sizeof(qbuf))) {
			int64_t val = 0;
			if (rp_parse_i64_strict(qbuf, &val) && val > 0) target_uid = val;
		}
	}
	if (!target_party_id[0] && req->query) {
		if (!rp_query_get_param(req->query, "partyId", target_party_id, sizeof(target_party_id))) {
			(void)rp_query_get_param(req->query, "squadId", target_party_id, sizeof(target_party_id));
		}
	}
	if (!target_access_code[0] && req->query) {
		if (!rp_query_get_param(req->query, "reservedServerAccessCode", target_access_code,
		                         sizeof(target_access_code))) {
			(void)rp_query_get_param(req->query, "accessCode", target_access_code, sizeof(target_access_code));
		}
	}
	if (target_party_id[0] && !rp_is_safe_token(target_party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (target_access_code[0] && !rp_is_safe_token(target_access_code, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_access_code\"}", is_head);
	}
	if (target_uid <= 0 && !target_party_id[0] && !target_access_code[0]) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_target_user_id\"}", is_head);
	}

	int is_post = (req->method && strcasecmp(req->method, "POST") == 0);
	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int64_t place_id = 0;
	int64_t universe_id = 0;
	int voice_active = 0;
	int joined_party = 0;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	char final_room[HW_ROBLOX_PARTY_ROOM_LEN];
	char final_access[HW_ROBLOX_PARTY_ROOM_LEN];
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	resolved_id[0] = '\0';
	final_room[0] = '\0';
	final_access[0] = '\0';
	voice_room[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = NULL;
	int has_access_match = 0;
	if (target_uid > 0) {
		p = rp_find_party_for_user_locked(target_uid);
	} else if (target_party_id[0]) {
		p = rp_find_party_by_id_or_channel_locked(target_party_id);
	} else if (target_access_code[0]) {
		p = rp_find_party_by_access_code_locked(target_access_code);
		has_access_match = (p != NULL);
	}
	if (!p) {
		status = 404;
		err_code = (target_uid > 0) ? "target_not_in_party" : "party_not_found";
	} else {
		int is_member = (rp_find_member_locked(p, caller.user_id) != NULL);
		int is_invited = rp_has_invite_locked(p, caller.user_id);
		if (!is_member && !is_invited && !p->is_open && !has_access_match) {
			status = 403;
			err_code = "forbidden";
		} else if (p->place_id <= 0) {
			status = 409;
			err_code = "party_not_in_game";
		} else {
			if (!is_member && (is_invited || p->is_open || has_access_match) && is_post && auto_join) {
				if (rp_count_members_locked(p) >= rp_party_max_members(p)) {
					status = 409;
					err_code = "party_full";
				} else {
					rp_leave_other_party_locked(caller.user_id, p->id, now);
					if (rp_add_member_locked(p, caller.user_id, caller.display_name, caller.has_explicit_name, now)) {
						rp_clear_invite_locked(p, caller.user_id);
						joined_party = 1;
					}
				}
			}
			if (status == 200) {
				place_id = p->place_id;
				universe_id = (p->universe_id > 0) ? p->universe_id : p->place_id;
				voice_active = p->voice_active;
				rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
				rp_copy_str(final_room, sizeof(final_room), p->room_id);
				rp_copy_str(final_access, sizeof(final_access), p->access_code);
				rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
				if (rp_append_party_json_locked(&party_json, p) != 0) {
					status = 500;
					err_code = "encode_failed";
				}
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	char launch_url[HW_ROBLOX_PARTY_ROOM_LEN * 2 + 96];
	if (final_room[0] && final_access[0]) {
		snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64 "?roomId=%s&accessCode=%s", place_id, final_room,
		         final_access);
	} else if (final_room[0]) {
		snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64 "?roomId=%s", place_id, final_room);
	} else {
		snprintf(launch_url, sizeof(launch_url), "/games/%" PRId64, place_id);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"status\":2,\"canJoin\":true,\"joinedParty\":") == 0 &&
	          rp_buf_printf(&out, "%s,\"targetUserId\":%" PRId64 ",\"partyId\":", joined_party ? "true" : "false",
	                        target_uid) == 0 &&
	          rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ",\"roomId\":", place_id,
	                        universe_id) == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"jobId\":") == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"gameInstanceId\":") == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 && RP_APPEND_LIT(&out, ",\"reservedServerAccessCode\":") == 0 &&
	          (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
	          RP_APPEND_LIT(&out, ",\"accessCode\":") == 0 &&
	          (final_access[0] ? rp_buf_json_str(&out, final_access) : RP_APPEND_LIT(&out, "null")) == 0 &&
	          RP_APPEND_LIT(&out, ",\"launchUrl\":") == 0 && rp_buf_json_str(&out, launch_url) == 0 &&
	          RP_APPEND_LIT(&out, ",\"joinScriptUrl\":") == 0 && rp_buf_json_str(&out, launch_url) == 0 &&
	          rp_buf_printf(&out, ",\"voiceActive\":%s,\"voiceRoomId\":", voice_active ? "true" : "false") == 0 &&
	          rp_buf_json_str(&out, voice_room) == 0 && RP_APPEND_LIT(&out, ",\"party\":") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_start(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	size_t in_voice_count = 0;
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	voice_room[0] = '\0';
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else {
		rp_member *m = rp_find_member_locked(p, caller.user_id);
		if (!m) {
			status = 403;
			err_code = "not_a_member";
		} else {
			rp_format_voice_room_id(p->id, p->voice_room_id, sizeof(p->voice_room_id));
			p->voice_active = 1;
			m->in_voice = 1;
			m->voice_muted = 0;
			m->voice_deafened = 0;
			p->updated_at = now;
			in_voice_count = rp_count_voice_members_locked(p);
			rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			if (rp_append_party_json_locked(&party_json, p) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	char peers_url[HW_ROBLOX_PARTY_VOICE_ROOM_LEN + 32];
	snprintf(peers_url, sizeof(peers_url), "/v1/voice/peers?roomId=%s", voice_room);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"inVoiceCount\":%zu,\"voiceRoomId\":", in_voice_count) == 0 &&
	          rp_buf_json_str(&out, voice_room) == 0 &&
	          RP_APPEND_LIT(&out, ",\"sfu\":{\"roomId\":") == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          RP_APPEND_LIT(&out, ",\"iceUrl\":\"/v1/voice/ice\",\"joinUrl\":\"/v1/voice/join\","
	                              "\"publishUrl\":\"/v1/voice/publish\",\"subscribeUrl\":\"/v1/voice/subscribe\","
	                              "\"answerUrl\":\"/v1/voice/answer\",\"closeUrl\":\"/v1/voice/close\","
	                              "\"peersUrl\":") == 0 &&
	          rp_buf_json_str(&out, peers_url) == 0 && RP_APPEND_LIT(&out, "},\"party\":") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_leave(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int voice_active = 0;
	size_t in_voice_count = 0;
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	voice_room[0] = '\0';
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else {
		rp_member *m = rp_find_member_locked(p, caller.user_id);
		if (!m) {
			status = 403;
			err_code = "not_a_member";
		} else {
			m->in_voice = 0;
			m->voice_muted = 0;
			m->voice_deafened = 0;
			in_voice_count = rp_count_voice_members_locked(p);
			if (in_voice_count == 0) {
				p->voice_active = 0;
			}
			voice_active = p->voice_active;
			rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			p->updated_at = now;
			if (rp_append_party_json_locked(&party_json, p) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"partyId\":", 21) == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          hw_buf_append(&out, ",\"voiceRoomId\":", 15) == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          rp_buf_printf(&out, ",\"voiceActive\":%s,\"inVoiceCount\":%zu,\"party\":",
	                        voice_active ? "true" : "false", in_voice_count) == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_mute(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int muted = 0;
	int has_muted = 0;
	int deafened = 0;
	int has_deafened = 0;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		has_muted = rp_json_get_bool(b, req->body_len, "muted", &muted) ||
		            rp_json_get_bool(b, req->body_len, "voiceMuted", &muted);
		has_deafened = rp_json_get_bool(b, req->body_len, "deafened", &deafened) ||
		               rp_json_get_bool(b, req->body_len, "voiceDeafened", &deafened);
	}
	if (!has_muted && !has_deafened) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_muted_flag\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int final_muted = 0;
	int final_deafened = 0;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else {
		rp_member *m = rp_find_member_locked(p, caller.user_id);
		if (!m) {
			status = 403;
			err_code = "not_a_member";
		} else if (!m->in_voice) {
			status = 409;
			err_code = "not_in_voice";
		} else {
			if (has_muted) m->voice_muted = muted ? 1 : 0;
			if (has_deafened) {
				m->voice_deafened = deafened ? 1 : 0;
				if (m->voice_deafened) m->voice_muted = 1;
			}
			final_muted = m->voice_muted;
			final_deafened = m->voice_deafened;
			p->updated_at = now;
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			if (rp_append_party_json_locked(&party_json, p) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"muted\":%s,\"deafened\":%s,\"party\":", final_muted ? "true" : "false",
	                        final_deafened ? "true" : "false") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_kick(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t target_uid = 0;
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		if (!rp_json_get_i64(b, req->body_len, "targetUserId", &target_uid)) {
			(void)rp_json_get_i64(b, req->body_len, "memberUserId", &target_uid);
		}
	}
	if (target_uid <= 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_target_user_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int voice_active = 0;
	size_t in_voice_count = 0;
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else if (p->leader_user_id != caller.user_id) {
		status = 403;
		err_code = "only_leader_can_kick";
	} else {
		rp_member *target = rp_find_member_locked(p, target_uid);
		if (!target) {
			status = 404;
			err_code = "target_not_a_member";
		} else {
			target->in_voice = 0;
			target->voice_muted = 0;
			target->voice_deafened = 0;
			in_voice_count = rp_count_voice_members_locked(p);
			if (in_voice_count == 0) p->voice_active = 0;
			voice_active = p->voice_active;
			p->updated_at = now;
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			if (rp_append_party_json_locked(&party_json, p) != 0) {
				status = 500;
				err_code = "encode_failed";
			}
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (status != 200) {
		hw_buf_free(&party_json);
		char errbuf[128];
		snprintf(errbuf, sizeof(errbuf), "{\"ok\":false,\"error\":\"%s\"}", err_code ? err_code : "error");
		return rp_send_static_json(resp, status, errbuf, is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          rp_buf_printf(&out, ",\"removedUserId\":%" PRId64 ",\"voiceActive\":%s,\"inVoiceCount\":%zu,\"party\":",
	                        target_uid, voice_active ? "true" : "false", in_voice_count) == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

// ---- Route handlers: Official Roblox Squads compatibility -------------------------------------

static int rp_handle_squad_create_or_get(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	char channel_id[HW_ROBLOX_PARTY_ID_LEN];
	char name[HW_ROBLOX_PARTY_NAME_LEN];
	memset(channel_id, 0, sizeof(channel_id));
	memset(name, 0, sizeof(name));
	int64_t member_ids[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t member_count = 0;
	int64_t max_members_req = 0;
	int has_max_members = 0;
	int is_open = 0;

	if (body && body_len > 0) {
		if (!rp_json_get_str(body, body_len, "parentChannelId", channel_id, sizeof(channel_id))) {
			if (!rp_json_get_str(body, body_len, "channelId", channel_id, sizeof(channel_id))) {
				(void)rp_json_get_str(body, body_len, "squadId", channel_id, sizeof(channel_id));
			}
		}
		(void)rp_json_get_str(body, body_len, "name", name, sizeof(name));
		rp_sanitize_label(name);
		if (rp_json_get_i64(body, body_len, "maxMembers", &max_members_req)) {
			has_max_members = 1;
		}
		(void)rp_json_get_privacy(body, body_len, &is_open);
		member_count = rp_json_get_i64_array(body, body_len, "memberUserIds", member_ids, HW_ROBLOX_PARTY_MAX_INVITES);
		if (member_count == 0) {
			member_count =
			    rp_json_get_i64_array(body, body_len, "invitedUserIds", member_ids, HW_ROBLOX_PARTY_MAX_INVITES);
		}
	}
	if (channel_id[0] && !rp_is_safe_token(channel_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_channel_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf squad_json;
	hw_buf party_json;
	hw_buf_init(&squad_json);
	hw_buf_init(&party_json);
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	char resolved_ch[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';
	resolved_ch[0] = '\0';
	int rc = 0;
	int created = 0;

	int forbidden = 0;
	int capacity_full = 0;
	pthread_mutex_lock(&g_rp_mu);
	rp_prune_stale_parties_locked(now);
	rp_party *p = channel_id[0] ? rp_find_party_by_id_or_channel_locked(channel_id) : NULL;
	if (p && !p->is_open && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		forbidden = 1;
	} else {
		if (!p && !channel_id[0]) {
			p = rp_find_party_for_user_locked(caller.user_id);
		}
		if (!p) {
			if (!rp_has_free_party_slot_for_user_locked(caller.user_id)) {
				capacity_full = 1;
			} else {
				rp_leave_other_party_locked(caller.user_id, NULL, now);
				p = rp_alloc_party_locked();
				if (!p) {
					capacity_full = 1;
				} else {
					created = 1;
					rp_gen_party_id_locked(p->id, sizeof(p->id));
					rp_copy_str(p->channel_id, sizeof(p->channel_id), channel_id[0] ? channel_id : p->id);
					rp_copy_str(p->name, sizeof(p->name), name[0] ? name : "Squad");
					p->leader_user_id = caller.user_id;
					p->is_open = is_open ? 1 : 0;
					p->max_members =
					    has_max_members ? rp_clamp_max_members(max_members_req) : HW_ROBLOX_PARTY_MAX_MEMBERS;
					rp_format_voice_room_id(p->id, p->voice_room_id, sizeof(p->voice_room_id));
					p->created_at = now;
					p->updated_at = now;
					(void)rp_add_member_locked(p, caller.user_id, caller.display_name, caller.has_explicit_name, now);
					for (size_t i = 0; i < member_count; i++) {
						if (member_ids[i] > 0 && member_ids[i] != caller.user_id) {
							(void)rp_add_invite_locked(p, member_ids[i], caller.user_id, now);
						}
					}
				}
			}
		}
		if (p) {
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			rp_copy_str(resolved_ch, sizeof(resolved_ch), p->channel_id[0] ? p->channel_id : p->id);
			rc |= rp_append_squad_json_locked(&squad_json, p);
			rc |= rp_append_party_json_locked(&party_json, p);
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (capacity_full) {
		hw_buf_free(&squad_json);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"party_capacity_reached\"}", is_head);
	}

	if (forbidden) {
		hw_buf_free(&squad_json);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"forbidden\"}", is_head);
	}

	if (rc != 0) {
		hw_buf_free(&squad_json);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"created\":", 21) == 0 &&
	          hw_buf_append(&out, created ? "true" : "false", created ? 4 : 5) == 0 &&
	          hw_buf_append(&out, ",\"squadId\":", 11) == 0 && rp_buf_json_str(&out, resolved_id) == 0 &&
	          hw_buf_append(&out, ",\"parentChannelId\":", 19) == 0 && rp_buf_json_str(&out, resolved_ch) == 0 &&
	          hw_buf_append(&out, ",\"channelId\":", 13) == 0 && rp_buf_json_str(&out, resolved_ch) == 0 &&
	          hw_buf_append(&out, ",\"squad\":", 9) == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
	          hw_buf_append(&out, ",\"party\":", 9) == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
	          rp_buf_push(&out, '}') == 0);
	hw_buf_free(&squad_json);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, created ? 201 : 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static void rp_extract_squad_target(const hw_app_http_req *req, char *out, size_t cap) {
	out[0] = '\0';
	if (req->body && req->body_len > 0) {
		const char *b = (const char *)req->body;
		size_t bl = req->body_len;
		if (!rp_json_get_str(b, bl, "squadId", out, cap)) {
			if (!rp_json_get_str(b, bl, "partyId", out, cap)) {
				if (!rp_json_get_str(b, bl, "channelId", out, cap)) {
					(void)rp_json_get_str(b, bl, "parentChannelId", out, cap);
				}
			}
		}
	}
	if (!out[0] && req->query) {
		if (!rp_query_get_param(req->query, "squadId", out, cap)) {
			if (!rp_query_get_param(req->query, "partyId", out, cap)) {
				if (!rp_query_get_param(req->query, "channelId", out, cap)) {
					(void)rp_query_get_param(req->query, "parentChannelId", out, cap);
				}
			}
		}
	}
}

static int rp_handle_squad_from_channel(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	int auth_rc = rp_resolve_caller(req, &caller);
	if (auth_rc < 0) {
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"auth_unavailable\"}", is_head);
	}
	if (auth_rc == 0) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	char target[HW_ROBLOX_PARTY_ID_LEN];
	rp_extract_squad_target(req, target, sizeof(target));
	if (!target[0]) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_channel_id\"}", is_head);
	}
	if (!rp_is_safe_token(target, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_channel_id\"}", is_head);
	}

	hw_buf squad_json;
	hw_buf party_json;
	hw_buf_init(&squad_json);
	hw_buf_init(&party_json);
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	char resolved_ch[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';
	rp_copy_str(resolved_ch, sizeof(resolved_ch), target);
	int rc = 0;
	int forbidden = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(target);
	if (p && !p->is_open && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		forbidden = 1;
	} else {
		if (p) {
			rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
			rp_copy_str(resolved_ch, sizeof(resolved_ch), p->channel_id[0] ? p->channel_id : p->id);
		}
		rc |= rp_append_squad_json_locked(&squad_json, p);
		rc |= rp_append_party_json_locked(&party_json, p);
	}
	pthread_mutex_unlock(&g_rp_mu);

	if (forbidden) {
		hw_buf_free(&squad_json);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"forbidden\"}", is_head);
	}

	if (rc != 0) {
		hw_buf_free(&squad_json);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"channelId\":", 23) == 0 && rp_buf_json_str(&out, resolved_ch) == 0 &&
	          hw_buf_append(&out, ",\"squadId\":", 11) == 0 &&
	          (resolved_id[0] ? rp_buf_json_str(&out, resolved_id) : hw_buf_append(&out, "null", 4)) == 0 &&
	          hw_buf_append(&out, ",\"squad\":", 9) == 0 && hw_buf_append(&out, squad_json.data, squad_json.len) == 0 &&
	          hw_buf_append(&out, ",\"party\":", 9) == 0 && hw_buf_append(&out, party_json.data, party_json.len) == 0 &&
	          rp_buf_push(&out, '}') == 0);
	hw_buf_free(&squad_json);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_presence_users(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_body_is_json_object_or_empty(req)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	int64_t raw_ids[RP_MAX_PRESENCE_USERS];
	size_t raw_count = 0;
	if (req->body && req->body_len > 0) {
		raw_count = rp_json_get_i64_array((const char *)req->body, req->body_len, "userIds", raw_ids,
		                                  RP_MAX_PRESENCE_USERS);
	}
	if (raw_count == 0 && req->query) {
		raw_count = rp_query_get_i64_csv(req->query, "userIds", raw_ids, RP_MAX_PRESENCE_USERS);
	}
	int64_t user_ids[RP_MAX_PRESENCE_USERS];
	size_t count = 0;
	for (size_t i = 0; i < raw_count; i++) {
		int dup = 0;
		for (size_t j = 0; j < count; j++) {
			if (user_ids[j] == raw_ids[i]) {
				dup = 1;
				break;
			}
		}
		if (!dup) user_ids[count++] = raw_ids[i];
	}
	if (count == 0) {
		return rp_send_static_json(resp, 200, "{\"userPresences\":[]}", is_head);
	}

	int64_t now = rp_now_sec();
	struct tm tm_utc;
	time_t t = (time_t)now;
	char iso[32];
	if (gmtime_r(&t, &tm_utc) != NULL) {
		strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
	} else {
		rp_copy_str(iso, sizeof(iso), "1970-01-01T00:00:00Z");
	}

	hw_buf out;
	hw_buf_init(&out);
	int rc = hw_buf_append(&out, "{\"userPresences\":[", 18);

	pthread_mutex_lock(&g_rp_mu);
	for (size_t i = 0; i < count; i++) {
		if (i > 0) rc |= rp_buf_push(&out, ',');
		int64_t uid = user_ids[i];
		rp_party *p = rp_find_party_for_user_locked(uid);
		if (!p) {
			rc |= rp_buf_printf(&out,
			                    "{\"userPresenceType\":0,\"lastLocation\":\"Website\","
			                    "\"placeId\":null,\"rootPlaceId\":null,\"gameId\":null,"
			                    "\"universeId\":null,\"userId\":%" PRId64 ",\"lastOnline\":",
			                    uid);
			rc |= rp_buf_json_str(&out, iso);
			rc |= rp_buf_push(&out, '}');
		} else {
			rp_member *m = rp_find_member_locked(p, uid);
			int ptype = (p->place_id > 0) ? 2 : 1;
			const char *loc =
			    (p->place_id > 0) ? "Playing" : ((m && m->in_voice) ? "In Party Voice" : "In Party");
			rc |= rp_buf_printf(&out, "{\"userPresenceType\":%d,\"lastLocation\":", ptype);
			rc |= rp_buf_json_str(&out, loc);
			if (p->place_id > 0) {
				rc |= rp_buf_printf(
				    &out, ",\"placeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"gameId\":", p->place_id, p->place_id);
				if (p->room_id[0]) {
					rc |= rp_buf_json_str(&out, p->room_id);
				} else {
					rc |= RP_APPEND_LIT(&out, "null");
				}
				rc |= rp_buf_printf(&out, ",\"universeId\":%" PRId64,
				                    (p->universe_id > 0) ? p->universe_id : p->place_id);
				if (p->access_code[0]) {
					rc |= RP_APPEND_LIT(&out, ",\"reservedServerAccessCode\":");
					rc |= rp_buf_json_str(&out, p->access_code);
					rc |= RP_APPEND_LIT(&out, ",\"accessCode\":");
					rc |= rp_buf_json_str(&out, p->access_code);
				}
			} else {
				rc |= hw_buf_append(&out, ",\"placeId\":null,\"rootPlaceId\":null,\"gameId\":null,\"universeId\":null",
				                    66);
			}
			rc |= rp_buf_printf(&out, ",\"userId\":%" PRId64 ",\"lastOnline\":", uid);
			rc |= rp_buf_json_str(&out, iso);
			rc |= hw_buf_append(&out, ",\"partyId\":", 11);
			rc |= rp_buf_json_str(&out, p->id);
			rc |= rp_buf_printf(&out, ",\"inVoice\":%s", (m && m->in_voice) ? "true" : "false");
			if (p->voice_active) {
				rc |= hw_buf_append(&out, ",\"voiceRoomId\":", 15);
				rc |= rp_buf_json_str(&out, p->voice_room_id);
			}
			rc |= rp_buf_push(&out, '}');
		}
	}
	pthread_mutex_unlock(&g_rp_mu);

	rc |= hw_buf_append(&out, "]}", 2);
	int send_rc = (rc == 0) ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

// ---- Public dispatch & helpers ----------------------------------------------------------------

int hw_roblox_party_handle_http(const char *path, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!path || !req || !resp) return 0;
	int is_options = (req->method && strcasecmp(req->method, "OPTIONS") == 0);
	int is_post = (req->method && strcasecmp(req->method, "POST") == 0);
	int is_get = (!req->method || strcasecmp(req->method, "GET") == 0 || strcasecmp(req->method, "HEAD") == 0);

	if (strcmp(path, "/roblox/party/create") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		return rp_handle_create(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/me") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rp_handle_me(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/invites") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rp_handle_invites(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/open") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rp_handle_open(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/play-with-user") == 0 || strcmp(path, "/roblox/party/follow-user") == 0 ||
	    strcmp(path, "/roblox/party/join-party") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get && !is_post) return rp_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rp_handle_play_with_user(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/reserve-server") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		return rp_do_reserve_server(NULL, req, resp, is_head, 0);
	}

	char party_id[HW_ROBLOX_PARTY_ID_LEN];
	char action[64];
	if (rp_parse_party_path(path, party_id, sizeof(party_id), action, sizeof(action))) {
		if (is_options) return rp_send_options(resp);
		if (action[0] == '\0') {
			if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
			return rp_handle_get(party_id, req, resp, is_head);
		}
		if (strcmp(action, "members") == 0) {
			if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
			return rp_handle_members(party_id, req, resp, is_head);
		}
		if (strcmp(action, "invite") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_invite(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "join") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_join(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "leave") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_leave(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "launch") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_launch(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "reserve-server") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_reserve_server(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "kick") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_kick(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "transfer") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_transfer(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "decline") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_decline(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "update") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_update(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "disband") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_do_disband(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "voice") == 0) {
			if (!is_get) return rp_send_405(resp, "GET, HEAD, OPTIONS", is_head);
			return rp_handle_voice_status(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/start") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_handle_voice_start(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/leave") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_handle_voice_leave(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/mute") == 0 || strcmp(action, "voice/state") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_handle_voice_mute(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/kick") == 0) {
			if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
			return rp_handle_voice_kick(party_id, req, resp, is_head);
		}
		return 0;
	}

	if (strcmp(path, "/squads/v1/create-or-get-parent-channel") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		return rp_handle_squad_create_or_get(req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/get-squad-from-channel") == 0 || strcmp(path, "/squads/v1/get-squad") == 0 ||
	    strcmp(path, "/squads/v1/get-squad-from-id") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get && !is_post) return rp_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rp_handle_squad_from_channel(req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/join-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_join(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/leave-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		return rp_do_leave(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/disband-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		return rp_do_disband(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/invite-to-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_invite(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/decline-invite") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_decline(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/update-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_update(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/kick-member") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_kick(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/transfer-leadership") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_transfer(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/launch-experience") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		return rp_do_launch(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/voice/status") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get && !is_post) return rp_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_handle_voice_status(target, req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/voice/start") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_handle_voice_start(target, req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/voice/leave") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_handle_voice_leave(target, req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/voice/mute") == 0 || strcmp(path, "/squads/v1/voice/state") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_handle_voice_mute(target, req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/play-with-user") == 0 || strcmp(path, "/squads/v1/follow-user") == 0 ||
	    strcmp(path, "/squads/v1/join-party") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get && !is_post) return rp_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rp_handle_play_with_user(req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/reserve-server") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_405(resp, "POST, OPTIONS", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		return rp_do_reserve_server(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/v1/presence/users") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get && !is_post) return rp_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rp_handle_presence_users(req, resp, is_head);
	}

	return 0;
}

int hw_roblox_party_get_user_party(int64_t user_id, hw_roblox_party_info *out) {
	if (user_id <= 0 || !out) return 0;
	memset(out, 0, sizeof(*out));
	int found = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_for_user_locked(user_id);
	if (p) {
		found = 1;
		rp_copy_str(out->id, sizeof(out->id), p->id);
		rp_copy_str(out->channel_id, sizeof(out->channel_id), p->channel_id[0] ? p->channel_id : p->id);
		rp_copy_str(out->room_id, sizeof(out->room_id), p->room_id);
		rp_copy_str(out->voice_room_id, sizeof(out->voice_room_id), p->voice_room_id);
		out->leader_user_id = p->leader_user_id;
		out->place_id = p->place_id;
		out->voice_active = p->voice_active;
		rp_member *m = rp_find_member_locked(p, user_id);
		out->member_in_voice = m ? m->in_voice : 0;
		out->member_count = rp_count_members_locked(p);
	}
	pthread_mutex_unlock(&g_rp_mu);
	return found;
}

int hw_roblox_party_user_can_access_voice_room(const char *voice_room_id, int64_t user_id) {
	if (!voice_room_id || strncmp(voice_room_id, "party:", 6) != 0) {
		return 1;
	}
	if (user_id <= 0) {
		return 0;
	}
	const char *party_id = voice_room_id + 6;
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return 0;
	}
	int allowed = 0;
	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (p && (rp_find_member_locked(p, user_id) != NULL || rp_has_invite_locked(p, user_id))) {
		allowed = 1;
	}
	pthread_mutex_unlock(&g_rp_mu);
	return allowed;
}

void hw_roblox_party_set_session_fn(hw_roblox_party_session_fn fn, void *ud) {
	pthread_mutex_lock(&g_rp_mu);
	g_rp_session_fn = fn;
	g_rp_session_ud = fn ? ud : NULL;
	pthread_mutex_unlock(&g_rp_mu);
}

void hw_roblox_party_reset_for_test(void) {
	pthread_mutex_lock(&g_rp_mu);
	memset(g_rp_parties, 0, sizeof(g_rp_parties));
	g_rp_next_seq = 1u;
	g_rp_session_fn = NULL;
	g_rp_session_ud = NULL;
	pthread_mutex_unlock(&g_rp_mu);
}
