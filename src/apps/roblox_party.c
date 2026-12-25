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
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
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
} rp_caller;

static pthread_mutex_t g_rp_mu = PTHREAD_MUTEX_INITIALIZER;
static rp_party g_rp_parties[HW_ROBLOX_PARTY_MAX_PARTIES];
static uint64_t g_rp_next_seq = 1u;
static hw_roblox_party_session_fn g_rp_session_fn = NULL;
static void *g_rp_session_ud = NULL;

// ---- Time & token helpers ---------------------------------------------------------------------

static int64_t rp_now_sec(void) {
	return (int64_t)time(NULL);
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
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void rp_gen_party_id_locked(char *out, size_t cap) {
	uint64_t seq = g_rp_next_seq++;
	uint64_t ts = (uint64_t)rp_now_sec();
	uint64_t mix = (ts * 2654435761ULL) ^ (seq * 11400714819323198485ULL);
	snprintf(out, cap, "p%" PRIu64 "-%08" PRIx32, seq, (uint32_t)(mix & 0xffffffffULL));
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
	if (rp_buf_push(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else if (c < 0x20) {
			char esc[8];
			snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
			if (hw_buf_append(b, esc, 6) != 0) return -1;
		} else {
			if (rp_buf_push(b, (char)c) != 0) return -1;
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
	    "Access-Control-Allow-Headers: Content-Type, Authorization, X-Roblox-User-Id",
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
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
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

static int rp_send_options(hw_app_http_resp *resp) {
	resp->status = 204;
	rp_add_cors_headers(resp);
	return 1;
}

// ---- Minimal JSON & query/header parsers ------------------------------------------------------

static const char *rp_json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *rp_json_skip_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return p;
	p++;
	while (p < end) {
		if (*p == '\\') {
			p += 2;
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
		char open = *p++;
		char close = (open == '{') ? '}' : ']';
		int depth = 1;
		while (p < end && depth > 0) {
			if (*p == '"') {
				p = rp_json_skip_string(p, end);
			} else if (*p == open) {
				depth++;
				p++;
			} else if (*p == close) {
				depth--;
				p++;
			} else {
				p++;
			}
		}
		return p;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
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
		if (kend <= kstart) break;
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
		if (ch == '\\' && v < end) {
			char esc = *v++;
			if (esc == 'n')
				ch = '\n';
			else if (esc == 'r')
				ch = '\r';
			else if (esc == 't')
				ch = '\t';
			else
				ch = esc;
		}
		if (o + 1 < cap) out[o++] = ch;
	}
	out[o] = '\0';
	return (v < end && *v == '"') ? 1 : 0;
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
	if (quoted && (v >= end || *v != '"')) return 0;
	num[o] = '\0';
	char *endp = NULL;
	long long val = strtoll(num, &endp, 10);
	if (!endp || *endp != '\0') return 0;
	*out = (int64_t)val;
	return 1;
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
		if (o > 0 && !(o == 1 && num[0] == '-') && (!quoted || (v < end && *v == '"'))) {
			num[o] = '\0';
			long long val = strtoll(num, NULL, 10);
			if (val > 0) out[count++] = (int64_t)val;
		}
		if (quoted && v < end && *v == '"') v++;
		while (v < end && *v != ',' && *v != ']') v++;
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
						out[o++] = (char)strtol(hx, NULL, 16);
						i += 2;
					} else if (v[i] == '+') {
						out[o++] = ' ';
					} else {
						out[o++] = v[i];
					}
				}
				out[o] = '\0';
				return 1;
			}
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static const char *rp_get_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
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
		while (*p == ',' || *p == ' ') p++;
		if (!*p) break;
		char *endp = NULL;
		long long val = strtoll(p, &endp, 10);
		if (endp == p) break;
		if (val > 0) out[count++] = (int64_t)val;
		p = endp;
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
		if (fn(ud, req, &uid, dname, sizeof(dname)) == 1 && uid > 0) {
			out->user_id = uid;
			rp_copy_str(out->display_name, sizeof(out->display_name), dname);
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
			long long val = strtoll(hdr, NULL, 10);
			if (val > 0) uid = (int64_t)val;
		}
	}
	if (uid <= 0 && req->query) {
		char qbuf[64];
		if (rp_query_get_param(req->query, "userId", qbuf, sizeof(qbuf)) && qbuf[0]) {
			long long val = strtoll(qbuf, NULL, 10);
			if (val > 0) uid = (int64_t)val;
		}
	}
	if (uid <= 0) return 0;
	out->user_id = uid;
	if (!out->display_name[0]) {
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

static rp_party *rp_alloc_party_locked(void) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_PARTIES; i++) {
		if (!g_rp_parties[i].active) {
			memset(&g_rp_parties[i], 0, sizeof(g_rp_parties[i]));
			g_rp_parties[i].active = 1;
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

static int rp_any_member_in_voice_locked(const rp_party *p) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		if (p->members[i].active && p->members[i].in_voice) return 1;
	}
	return 0;
}

static rp_member *rp_add_member_locked(rp_party *p, int64_t user_id, const char *display_name, int64_t now) {
	rp_member *existing = rp_find_member_locked(p, user_id);
	if (existing) {
		if (display_name && display_name[0]) {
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
			p->members[i].joined_at = now;
			p->updated_at = now;
			return &p->members[i];
		}
	}
	return NULL;
}

static int rp_has_invite_locked(const rp_party *p, int64_t user_id) {
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		if (p->invites[i].active && p->invites[i].user_id == user_id) return 1;
	}
	return 0;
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
	rc |= rp_buf_printf(b, ",\"leaderUserId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"roomId\":", p->leader_user_id,
	                    p->place_id);
	rc |= rp_buf_json_str(b, p->room_id);
	rc |= rp_buf_printf(b, ",\"voiceActive\":%s,\"voiceRoomId\":", p->voice_active ? "true" : "false");
	rc |= rp_buf_json_str(b, p->voice_room_id);
	rc |= rp_buf_printf(b, ",\"memberCount\":%zu,\"maxMembers\":%u,\"createdAt\":%" PRId64 ",\"updatedAt\":%" PRId64,
	                    member_count, HW_ROBLOX_PARTY_MAX_MEMBERS, p->created_at, p->updated_at);
	rc |= hw_buf_append(b, ",\"members\":[", 12);
	size_t emitted = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		const rp_member *m = &p->members[i];
		if (!m->active) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
		rc |= rp_buf_json_str(b, m->display_name);
		rc |= rp_buf_printf(b, ",\"isLeader\":%s,\"inVoice\":%s,\"joinedAt\":%" PRId64 "}",
		                    m->user_id == p->leader_user_id ? "true" : "false", m->in_voice ? "true" : "false",
		                    m->joined_at);
	}
	rc |= hw_buf_append(b, "],\"invites\":[", 13);
	emitted = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_INVITES; i++) {
		const rp_invite *inv = &p->invites[i];
		if (!inv->active) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "{\"userId\":%" PRId64 ",\"invitedBy\":%" PRId64 ",\"createdAt\":%" PRId64 "}",
		                    inv->user_id, inv->invited_by, inv->created_at);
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
	    b, ",\"leaderUserId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"gameInstanceId\":", p->leader_user_id, p->place_id);
	rc |= rp_buf_json_str(b, p->room_id);
	rc |= rp_buf_printf(b, ",\"voiceActive\":%s,\"voiceRoomId\":", p->voice_active ? "true" : "false");
	rc |= rp_buf_json_str(b, p->voice_room_id);
	rc |= hw_buf_append(b, ",\"members\":[", 12);
	size_t emitted = 0;
	for (size_t i = 0; i < HW_ROBLOX_PARTY_MAX_MEMBERS; i++) {
		const rp_member *m = &p->members[i];
		if (!m->active) continue;
		if (emitted++ > 0) rc |= rp_buf_push(b, ',');
		rc |= rp_buf_printf(b, "{\"userId\":%" PRId64 ",\"displayName\":", m->user_id);
		rc |= rp_buf_json_str(b, m->display_name);
		rc |= rp_buf_printf(b, ",\"state\":\"Joined\",\"inVoice\":%s}", m->in_voice ? "true" : "false");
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
			rp_copy_str(action_out, action_cap, slash + 1);
		} else {
			action_out[0] = '\0';
		}
	}
	return 1;
}

// ---- Route handlers: /roblox/party/* ----------------------------------------------------------

static int rp_handle_create(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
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
	int64_t invited[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t invited_count = 0;

	if (body && body_len > 0) {
		(void)rp_json_get_str(body, body_len, "name", name, sizeof(name));
		if (!rp_json_get_str(body, body_len, "channelId", channel_id, sizeof(channel_id))) {
			(void)rp_json_get_str(body, body_len, "parentChannelId", channel_id, sizeof(channel_id));
		}
		(void)rp_json_get_i64(body, body_len, "placeId", &place_id);
		(void)rp_json_get_str(body, body_len, "roomId", room_id, sizeof(room_id));
		invited_count = rp_json_get_i64_array(body, body_len, "invitedUserIds", invited, HW_ROBLOX_PARTY_MAX_INVITES);
	}
	if (channel_id[0] && !rp_is_safe_token(channel_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_channel_id\"}", is_head);
	}
	if (room_id[0] && !rp_is_safe_token(room_id, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_room_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int rc = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_leave_other_party_locked(caller.user_id, NULL, now);
	rp_party *p = rp_alloc_party_locked();
	if (!p) {
		pthread_mutex_unlock(&g_rp_mu);
		hw_buf_free(&party_json);
		return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"party_capacity_reached\"}", is_head);
	}
	rp_gen_party_id_locked(p->id, sizeof(p->id));
	rp_copy_str(p->channel_id, sizeof(p->channel_id), channel_id[0] ? channel_id : p->id);
	rp_copy_str(p->name, sizeof(p->name), name[0] ? name : "Party");
	p->leader_user_id = caller.user_id;
	p->place_id = (place_id > 0) ? place_id : 0;
	if (room_id[0]) rp_copy_str(p->room_id, sizeof(p->room_id), room_id);
	rp_format_voice_room_id(p->id, p->voice_room_id, sizeof(p->voice_room_id));
	p->created_at = now;
	p->updated_at = now;
	(void)rp_add_member_locked(p, caller.user_id, caller.display_name, now);
	for (size_t i = 0; i < invited_count; i++) {
		if (invited[i] > 0 && invited[i] != caller.user_id) {
			(void)rp_add_invite_locked(p, invited[i], caller.user_id, now);
		}
	}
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
	int send_rc = ok ? rp_send_json(resp, 201, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_me(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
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

static int rp_handle_get(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!rp_is_safe_token(party_id, HW_ROBLOX_PARTY_ID_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_party_id\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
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
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	int64_t targets[HW_ROBLOX_PARTY_MAX_INVITES];
	size_t target_count = 0;
	if (body && body_len > 0) {
		target_count = rp_json_get_i64_array(body, body_len, "userIds", targets, HW_ROBLOX_PARTY_MAX_INVITES);
		if (target_count == 0) {
			int64_t one = 0;
			if (rp_json_get_i64(body, body_len, "targetUserId", &one) ||
			    rp_json_get_i64(body, body_len, "inviteeUserId", &one) ||
			    rp_json_get_i64(body, body_len, "invitedUserId", &one)) {
				if (one > 0) targets[target_count++] = one;
			}
		}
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

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(party_id);
	if (!p) {
		status = 404;
		err_code = "party_not_found";
	} else if (!rp_find_member_locked(p, caller.user_id)) {
		status = 403;
		err_code = "not_a_member";
	} else {
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		for (size_t i = 0; i < target_count; i++) {
			if (targets[i] > 0 && targets[i] != caller.user_id) {
				if (rp_add_invite_locked(p, targets[i], caller.user_id, now) != 0) {
					status = 409;
					err_code = "invite_list_full";
					break;
				}
			}
		}
		if (status == 200) {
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
		      rp_buf_printf(&out, "%zu,\"party\":", target_count) == 0 &&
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
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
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
		if (!already_member && !invited) {
			status = 403;
			err_code = "invite_required";
		} else if (!already_member && rp_count_members_locked(p) >= HW_ROBLOX_PARTY_MAX_MEMBERS) {
			status = 409;
			err_code = "party_full";
		} else {
			if (!already_member) {
				rp_leave_other_party_locked(caller.user_id, p->id, now);
			}
			if (!rp_add_member_locked(p, caller.user_id, caller.display_name, now)) {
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
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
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

static int rp_handle_launch(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	int64_t place_id = 0;
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
	memset(room_id, 0, sizeof(room_id));
	if (body && body_len > 0) {
		(void)rp_json_get_i64(body, body_len, "placeId", &place_id);
		(void)rp_json_get_str(body, body_len, "roomId", room_id, sizeof(room_id));
	}
	if (place_id <= 0) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_place_id\"}", is_head);
	}
	if (room_id[0] && !rp_is_safe_token(room_id, HW_ROBLOX_PARTY_ROOM_LEN - 1)) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_room_id\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	char final_room[HW_ROBLOX_PARTY_ROOM_LEN];
	final_room[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_locked(party_id);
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
		if (room_id[0]) {
			rp_copy_str(p->room_id, sizeof(p->room_id), room_id);
		} else {
			char id_copy[HW_ROBLOX_PARTY_ID_LEN];
			char gen_room[HW_ROBLOX_PARTY_ID_LEN + 32];
			rp_copy_str(id_copy, sizeof(id_copy), p->id);
			snprintf(gen_room, sizeof(gen_room), "party-%s-%" PRId64, id_copy, place_id);
			rp_copy_str(p->room_id, sizeof(p->room_id), gen_room);
		}
		p->updated_at = now;
		rp_copy_str(final_room, sizeof(final_room), p->room_id);
		if (rp_append_party_json_locked(&party_json, p) != 0) {
			status = 500;
			err_code = "encode_failed";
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
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"partyId\":", 21) == 0 && rp_buf_json_str(&out, party_id) == 0 &&
	          rp_buf_printf(&out, ",\"placeId\":%" PRId64 ",\"roomId\":", place_id) == 0 &&
	          rp_buf_json_str(&out, final_room) == 0 &&
	          rp_buf_printf(&out, ",\"launchUrl\":\"/games/%" PRId64 "?roomId=", place_id) == 0 &&
	          hw_buf_append(&out, final_room, strlen(final_room)) == 0 &&
	          hw_buf_append(&out, "\",\"party\":", 10) == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_start(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	voice_room[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_locked(party_id);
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
			p->updated_at = now;
			rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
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
	int ok = (RP_APPEND_LIT(&out, "{\"ok\":true,\"partyId\":") == 0 && rp_buf_json_str(&out, party_id) == 0 &&
	          RP_APPEND_LIT(&out, ",\"voiceRoomId\":") == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          RP_APPEND_LIT(&out, ",\"sfu\":{\"roomId\":") == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          RP_APPEND_LIT(&out, ",\"iceUrl\":\"/v1/voice/ice\",\"joinUrl\":\"/v1/voice/join\","
	                              "\"publishUrl\":\"/v1/voice/publish\",\"subscribeUrl\":\"/v1/voice/subscribe\","
	                              "\"answerUrl\":\"/v1/voice/answer\",\"closeUrl\":\"/v1/voice/close\","
	                              "\"peersUrl\":\"/v1/voice/peers?roomId=") == 0 &&
	          hw_buf_append(&out, voice_room, strlen(voice_room)) == 0 && RP_APPEND_LIT(&out, "\"},\"party\":") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rp_handle_voice_leave(const char *party_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}

	int64_t now = rp_now_sec();
	hw_buf party_json;
	hw_buf_init(&party_json);
	int status = 200;
	const char *err_code = NULL;
	int voice_active = 0;
	char voice_room[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	voice_room[0] = '\0';

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_locked(party_id);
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
			if (!rp_any_member_in_voice_locked(p)) {
				p->voice_active = 0;
			}
			voice_active = p->voice_active;
			rp_copy_str(voice_room, sizeof(voice_room), p->voice_room_id);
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
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"partyId\":", 21) == 0 && rp_buf_json_str(&out, party_id) == 0 &&
	          hw_buf_append(&out, ",\"voiceRoomId\":", 15) == 0 && rp_buf_json_str(&out, voice_room) == 0 &&
	          rp_buf_printf(&out, ",\"voiceActive\":%s,\"party\":", voice_active ? "true" : "false") == 0 &&
	          hw_buf_append(&out, party_json.data, party_json.len) == 0 && rp_buf_push(&out, '}') == 0);
	hw_buf_free(&party_json);
	int send_rc = ok ? rp_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

// ---- Route handlers: Official Roblox Squads compatibility -------------------------------------

static int rp_handle_squad_create_or_get(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (req->body_len > HW_ROBLOX_PARTY_MAX_BODY) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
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

	if (body && body_len > 0) {
		if (!rp_json_get_str(body, body_len, "parentChannelId", channel_id, sizeof(channel_id))) {
			if (!rp_json_get_str(body, body_len, "channelId", channel_id, sizeof(channel_id))) {
				(void)rp_json_get_str(body, body_len, "squadId", channel_id, sizeof(channel_id));
			}
		}
		(void)rp_json_get_str(body, body_len, "name", name, sizeof(name));
		member_count = rp_json_get_i64_array(body, body_len, "memberUserIds", member_ids, HW_ROBLOX_PARTY_MAX_INVITES);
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
	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = channel_id[0] ? rp_find_party_by_id_or_channel_locked(channel_id) : NULL;
	if (p && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		forbidden = 1;
	} else {
		if (!p) {
			p = rp_find_party_for_user_locked(caller.user_id);
		}
		if (!p) {
			p = rp_alloc_party_locked();
			if (!p) {
				pthread_mutex_unlock(&g_rp_mu);
				hw_buf_free(&squad_json);
				hw_buf_free(&party_json);
				return rp_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"party_capacity_reached\"}", is_head);
			}
			created = 1;
			rp_gen_party_id_locked(p->id, sizeof(p->id));
			rp_copy_str(p->channel_id, sizeof(p->channel_id), channel_id[0] ? channel_id : p->id);
			rp_copy_str(p->name, sizeof(p->name), name[0] ? name : "Squad");
			p->leader_user_id = caller.user_id;
			rp_format_voice_room_id(p->id, p->voice_room_id, sizeof(p->voice_room_id));
			p->created_at = now;
			p->updated_at = now;
			(void)rp_add_member_locked(p, caller.user_id, caller.display_name, now);
			for (size_t i = 0; i < member_count; i++) {
				if (member_ids[i] > 0 && member_ids[i] != caller.user_id) {
					(void)rp_add_invite_locked(p, member_ids[i], caller.user_id, now);
				}
			}
		}
		rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
		rp_copy_str(resolved_ch, sizeof(resolved_ch), p->channel_id[0] ? p->channel_id : p->id);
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

static int rp_handle_squad_from_channel(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	rp_caller caller;
	if (!rp_resolve_caller(req, &caller)) {
		return rp_send_static_json(resp, 401, "{\"ok\":false,\"error\":\"auth_required\"}", is_head);
	}
	char channel_id[HW_ROBLOX_PARTY_ID_LEN];
	memset(channel_id, 0, sizeof(channel_id));
	if (req->body && req->body_len > 0) {
		if (!rp_json_get_str((const char *)req->body, req->body_len, "channelId", channel_id, sizeof(channel_id))) {
			(void)rp_json_get_str((const char *)req->body, req->body_len, "parentChannelId", channel_id,
			                      sizeof(channel_id));
		}
	}
	if (!channel_id[0] && req->query) {
		if (!rp_query_get_param(req->query, "channelId", channel_id, sizeof(channel_id))) {
			(void)rp_query_get_param(req->query, "parentChannelId", channel_id, sizeof(channel_id));
		}
	}
	if (!channel_id[0]) {
		return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_channel_id\"}", is_head);
	}

	hw_buf squad_json;
	hw_buf party_json;
	hw_buf_init(&squad_json);
	hw_buf_init(&party_json);
	char resolved_id[HW_ROBLOX_PARTY_ID_LEN];
	resolved_id[0] = '\0';
	int rc = 0;
	int forbidden = 0;

	pthread_mutex_lock(&g_rp_mu);
	rp_party *p = rp_find_party_by_id_or_channel_locked(channel_id);
	if (p && !rp_find_member_locked(p, caller.user_id) && !rp_has_invite_locked(p, caller.user_id)) {
		forbidden = 1;
	} else {
		if (p) rp_copy_str(resolved_id, sizeof(resolved_id), p->id);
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
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"channelId\":", 23) == 0 && rp_buf_json_str(&out, channel_id) == 0 &&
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
				(void)rp_query_get_param(req->query, "channelId", out, cap);
			}
		}
	}
}

static int rp_handle_presence_users(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t user_ids[64];
	size_t count = 0;
	if (req->body && req->body_len > 0) {
		count = rp_json_get_i64_array((const char *)req->body, req->body_len, "userIds", user_ids, 64);
	}
	if (count == 0 && req->query) {
		count = rp_query_get_i64_csv(req->query, "userIds", user_ids, 64);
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
			int ptype = (p->place_id > 0) ? 2 : 1;
			const char *loc = (p->place_id > 0) ? "Playing" : (p->voice_active ? "In Party Voice" : "In Party");
			rc |= rp_buf_printf(&out, "{\"userPresenceType\":%d,\"lastLocation\":", ptype);
			rc |= rp_buf_json_str(&out, loc);
			if (p->place_id > 0) {
				rc |= rp_buf_printf(
				    &out, ",\"placeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"gameId\":", p->place_id, p->place_id);
				rc |= rp_buf_json_str(&out, p->room_id);
				rc |= rp_buf_printf(&out, ",\"universeId\":%" PRId64, p->place_id);
			} else {
				rc |= hw_buf_append(&out, ",\"placeId\":null,\"rootPlaceId\":null,\"gameId\":null,\"universeId\":null",
				                    66);
			}
			rc |= rp_buf_printf(&out, ",\"userId\":%" PRId64 ",\"lastOnline\":", uid);
			rc |= rp_buf_json_str(&out, iso);
			rc |= hw_buf_append(&out, ",\"partyId\":", 11);
			rc |= rp_buf_json_str(&out, p->id);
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
		if (!is_post) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		return rp_handle_create(req, resp, is_head);
	}
	if (strcmp(path, "/roblox/party/me") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_get) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		return rp_handle_me(req, resp, is_head);
	}

	char party_id[HW_ROBLOX_PARTY_ID_LEN];
	char action[64];
	if (rp_parse_party_path(path, party_id, sizeof(party_id), action, sizeof(action))) {
		if (is_options) return rp_send_options(resp);
		if (action[0] == '\0') {
			if (!is_get) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_handle_get(party_id, req, resp, is_head);
		}
		if (strcmp(action, "invite") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_do_invite(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "join") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_do_join(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "leave") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_do_leave(party_id, req, resp, is_head, 0);
		}
		if (strcmp(action, "launch") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_handle_launch(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/start") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_handle_voice_start(party_id, req, resp, is_head);
		}
		if (strcmp(action, "voice/leave") == 0) {
			if (!is_post) {
				return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
			}
			return rp_handle_voice_leave(party_id, req, resp, is_head);
		}
		return 0;
	}

	if (strcmp(path, "/squads/v1/create-or-get-parent-channel") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		return rp_handle_squad_create_or_get(req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/get-squad-from-channel") == 0) {
		if (is_options) return rp_send_options(resp);
		return rp_handle_squad_from_channel(req, resp, is_head);
	}
	if (strcmp(path, "/squads/v1/join-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_join(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/leave-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		return rp_do_leave(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/squads/v1/invite-to-squad") == 0) {
		if (is_options) return rp_send_options(resp);
		if (!is_post) return rp_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
		char target[HW_ROBLOX_PARTY_ID_LEN];
		rp_extract_squad_target(req, target, sizeof(target));
		if (!target[0]) return rp_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_squad_id\"}", is_head);
		return rp_do_invite(target, req, resp, is_head, 1);
	}
	if (strcmp(path, "/v1/presence/users") == 0) {
		if (is_options) return rp_send_options(resp);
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
	if (!party_id[0]) {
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
