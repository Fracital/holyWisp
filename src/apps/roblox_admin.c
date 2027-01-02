/*
 * apps/roblox_admin.c - Roblox CS / Moderation Admin Panel module (`use roblox_admin;`).
 *
 * Implements the Customer Service & Moderation Workbench API mounted at `/roblox/admin`:
 *   - User lookup & moderation (warn, 1d/3d/7d/14d ban, poison/terminate, unban, mod notes)
 *   - Asset / catalog moderation queue (approve, reject, delete + note)
 *   - Live game server (`rcc_rooms`) inspector (list rooms/players, kick player, shutdown room)
 *   - Economy / Robux grant & rollback (mandatory reason, strict integer bounds)
 *   - Site-wide alert banner & feature kill-switches (signups, uploads, market, play)
 *   - Immutable append-only admin audit log (in-memory ring + optional JSONL file)
 *
 * Threading: all mutable state is guarded by `st->mu`. No locks are held across external
 * session lookups or optional `rcc_rooms` callbacks.
 */
#include "roblox_admin.h"

#include "holywisp/buf.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sha256.h"

#include "rcc_rooms.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

// ---- Internal data structures -----------------------------------------------------------------

typedef struct admin_mod_event {
	int64_t ts;
	char action[24];
	char actor[64];
	char reason[256];
	int64_t expires_at;
} admin_mod_event;

typedef struct admin_mod_note {
	int64_t ts;
	char author[64];
	char text[256];
} admin_mod_note;

typedef struct admin_user_record {
	int64_t user_id;
	char username[64];
	char display_name[64];
	char email[128];
	char status[24]; // "active", "warned", "banned", "terminated"
	int poisoned;
	int64_t ban_expires_at;
	int64_t created_at;
	int64_t last_seen_at;
	int64_t robux_balance;
	char last_ip[64];
	admin_mod_note notes[HW_ROBLOX_ADMIN_MAX_NOTES];
	size_t note_count;
	admin_mod_event history[HW_ROBLOX_ADMIN_MAX_HISTORY];
	size_t history_count;
} admin_user_record;

typedef struct admin_asset_record {
	int64_t asset_id;
	char title[96];
	char asset_type[32]; // "decal", "shirt", "hat", "audio", "place", "mesh"
	int64_t creator_id;
	char creator_name[64];
	char status[24]; // "pending", "flagged", "approved", "rejected", "deleted"
	int report_count;
	int64_t submitted_at;
	char mod_note[256];
	char reviewed_by[64];
	int64_t reviewed_at;
} admin_asset_record;

typedef struct admin_room_player {
	int64_t user_id;
	char username[64];
	char ip[64];
	int64_t joined_at;
} admin_room_player;

typedef struct admin_room_record {
	char room_id[64];
	int64_t place_id;
	char place_title[96];
	char region[24];
	char status[16]; // "active", "shutdown"
	int64_t created_at;
	admin_room_player players[HW_ROBLOX_ADMIN_MAX_ROOM_PLR];
	size_t player_count;
} admin_room_record;

typedef struct admin_ledger_entry {
	uint64_t entry_id;
	int64_t ts;
	int64_t user_id;
	char username[64];
	int64_t delta;
	int64_t balance_after;
	char actor[64];
	char reason[256];
} admin_ledger_entry;

typedef struct admin_audit_entry {
	uint64_t seq;
	int64_t ts;
	char actor[64];
	char action[48];
	char target[96];
	char reason[256];
	char ip[64];
	char detail[192];
} admin_audit_entry;

typedef struct admin_site_state {
	char banner_text[256];
	char banner_level[16]; // "none", "info", "warning", "critical"
	int signups_enabled;
	int uploads_enabled;
	int market_enabled;
	int play_enabled;
	int64_t updated_at;
	char updated_by[64];
} admin_site_state;

typedef struct admin_auth_ctx {
	char actor[64];
	char method[16]; // "token" or "session"
	int64_t account_id;
} admin_auth_ctx;

typedef struct roblox_admin_state {
	pthread_mutex_t mu;
	const hw_app_host_ctx *host;
	char admin_token[256];
	char audit_path[512];
	hw_roblox_admin_room_kick_fn room_kick_fn;
	hw_roblox_admin_room_shutdown_fn room_shutdown_fn;
	void *room_hook_ud;

	admin_user_record users[HW_ROBLOX_ADMIN_MAX_USERS];
	size_t user_count;

	admin_asset_record assets[HW_ROBLOX_ADMIN_MAX_ASSETS];
	size_t asset_count;

	admin_room_record rooms[HW_ROBLOX_ADMIN_MAX_ROOMS];
	size_t room_count;

	admin_ledger_entry ledger[HW_ROBLOX_ADMIN_MAX_LEDGER];
	size_t ledger_count;
	uint64_t next_ledger_id;

	admin_site_state site;

	admin_audit_entry audit[HW_ROBLOX_ADMIN_AUDIT_RING_CAP];
	size_t audit_head;  // Next write index
	size_t audit_count; // Valid entries (<= CAP)
	uint64_t next_audit_seq;

	int pg_schema_ready;
} roblox_admin_state;

static hw_roblox_session_lookup_fn g_session_lookup = NULL;

// ---- Helpers ----------------------------------------------------------------------------------

int hw_roblox_admin_const_time_eq(const char *a, size_t a_len, const char *b, size_t b_len) {
	if (!a || !b) return 0;
	size_t max_len = a_len > b_len ? a_len : b_len;
	unsigned char diff = (unsigned char)(a_len != b_len);
	for (size_t i = 0; i < max_len; i++) {
		unsigned char ca = i < a_len ? (unsigned char)a[i] : 0u;
		unsigned char cb = i < b_len ? (unsigned char)b[i] : 0u;
		diff |= (unsigned char)(ca ^ cb);
	}
	return diff == 0u;
}

static void copy_str(char *dst, size_t cap, const char *src) {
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

static int64_t now_sec(const roblox_admin_state *st) {
	if (st && st->host && st->host->wall_sec) return st->host->wall_sec(st->host->clock_ud);
	return (int64_t)time(NULL);
}

static hw_app_pg_pool *admin_pg(const roblox_admin_state *st) {
	if (!st || !st->host || !st->host->pg || !st->host->pg->ops || !st->host->pg->ops->exec_params) return NULL;
	return st->host->pg;
}

static void admin_pg_free(hw_app_pg_result *res) {
	if (!res || !res->rows) return;
	for (size_t r = 0; r < res->row_count; r++) {
		if (res->rows[r].cols) {
			for (size_t c = 0; c < res->rows[r].col_count; c++) free(res->rows[r].cols[c]);
			free(res->rows[r].cols);
		}
	}
	free(res->rows);
	res->rows = NULL;
	res->row_count = 0;
	res->col_count = 0;
}

static int admin_pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params,
                         hw_app_pg_result *out) {
	if (out) memset(out, 0, sizeof(*out));
	if (!pg || !pg->ops || !pg->ops->exec_params || !out) return -1;
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static int64_t pg_col_i64(const hw_app_pg_result *res, size_t r, size_t c) {
	if (!res || r >= res->row_count || !res->rows[r].cols || c >= res->rows[r].col_count) return 0;
	const char *s = res->rows[r].cols[c];
	if (!s || !s[0]) return 0;
	return (int64_t)strtoll(s, NULL, 10);
}

static const char *pg_col_str(const hw_app_pg_result *res, size_t r, size_t c) {
	if (!res || r >= res->row_count || !res->rows[r].cols || c >= res->rows[r].col_count) return "";
	return res->rows[r].cols[c] ? res->rows[r].cols[c] : "";
}

static int pg_col_bool(const hw_app_pg_result *res, size_t r, size_t c) {
	const char *s = pg_col_str(res, r, c);
	return (s[0] == 't' || s[0] == 'T' || s[0] == '1');
}

static int admin_ensure_pg_schema(roblox_admin_state *st) {
	hw_app_pg_pool *pg = admin_pg(st);
	if (!pg) return -1;
	pthread_mutex_lock(&st->mu);
	if (st->pg_schema_ready) {
		pthread_mutex_unlock(&st->mu);
		return 0;
	}
	pthread_mutex_unlock(&st->mu);

	static const char *const STMTS[] = {
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS mod_status TEXT NOT NULL DEFAULT 'active'",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS is_poisoned BOOLEAN NOT NULL DEFAULT FALSE",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS ban_expires_at BIGINT NOT NULL DEFAULT 0",
	    "CREATE TABLE IF NOT EXISTS roblox_admin_mod_actions ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL,"
	    "action TEXT NOT NULL,"
	    "actor TEXT NOT NULL,"
	    "reason TEXT NOT NULL,"
	    "expires_at BIGINT NOT NULL DEFAULT 0,"
	    "created_at BIGINT NOT NULL)",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_admin_mod_actions_acc ON roblox_admin_mod_actions(account_id, created_at DESC)",
	    "CREATE TABLE IF NOT EXISTS roblox_admin_mod_notes ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL,"
	    "author TEXT NOT NULL,"
	    "text TEXT NOT NULL,"
	    "created_at BIGINT NOT NULL)",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_admin_mod_notes_acc ON roblox_admin_mod_notes(account_id, created_at DESC)",
	    "DO $$ BEGIN "
	    "IF to_regclass('public.roblox_creator_assets') IS NOT NULL THEN "
	    "ALTER TABLE roblox_creator_assets ADD COLUMN IF NOT EXISTS mod_status TEXT NOT NULL DEFAULT 'pending'; "
	    "ALTER TABLE roblox_creator_assets ADD COLUMN IF NOT EXISTS mod_note TEXT NOT NULL DEFAULT ''; "
	    "ALTER TABLE roblox_creator_assets ADD COLUMN IF NOT EXISTS reviewed_by TEXT NOT NULL DEFAULT ''; "
	    "ALTER TABLE roblox_creator_assets ADD COLUMN IF NOT EXISTS reviewed_at BIGINT NOT NULL DEFAULT 0; "
	    "END IF; END $$",
	};
	int ok = 1;
	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		if (admin_pg_exec(pg, STMTS[i], 0, NULL, &res) != 0) ok = 0;
		admin_pg_free(&res);
		if (!ok) break;
	}
	if (ok) {
		pthread_mutex_lock(&st->mu);
		st->pg_schema_ready = 1;
		pthread_mutex_unlock(&st->mu);
	}
	return ok ? 0 : -1;
}

static const char *find_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) {
			return req->headers[i].value ? req->headers[i].value : "";
		}
	}
	return NULL;
}

static void set_sec_headers(hw_app_http_resp *resp) {
	if (!resp) return;
	static const char K_XCTO[] = "X-Content-Type-Options: nosniff";
	static const char K_CC[] = "Cache-Control: no-store";
	if (resp->extra_header_count + 2 <= HW_APP_MAX_HEADERS) {
		memcpy(resp->extra_headers[resp->extra_header_count++], K_XCTO, sizeof(K_XCTO));
		memcpy(resp->extra_headers[resp->extra_header_count++], K_CC, sizeof(K_CC));
	}
}

static int resp_json(hw_app_http_resp *resp, int status, const char *json) {
	set_sec_headers(resp);
	return hw_app_http_resp_set_json(resp, status, json);
}

static int resp_json_buf(hw_app_http_resp *resp, int status, const hw_buf *b) {
	set_sec_headers(resp);
	resp->status = status;
	copy_str(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	return hw_app_http_resp_set_body(resp, hw_buf_head(b), hw_buf_avail(b));
}

static int buf_append_str(hw_buf *b, const char *s);
static int buf_append_json_str(hw_buf *b, const char *s);

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_append_str(&b, "{\"error\":") != 0 || buf_append_json_str(&b, msg ? msg : "error") != 0 ||
	    buf_append_str(&b, "}") != 0) {
		hw_buf_free(&b);
		return resp_json(resp, status, "{\"error\":\"error\"}");
	}
	int rc = resp_json_buf(resp, status, &b);
	hw_buf_free(&b);
	return rc;
}

static int buf_append_str(hw_buf *b, const char *s) {
	if (!s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static int buf_append_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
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
			switch (c) {
			case '"':
				if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
				break;
			case '\\':
				if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
				break;
			case '\b':
				if (hw_buf_append(b, "\\b", 2) != 0) return -1;
				break;
			case '\f':
				if (hw_buf_append(b, "\\f", 2) != 0) return -1;
				break;
			case '\n':
				if (hw_buf_append(b, "\\n", 2) != 0) return -1;
				break;
			case '\r':
				if (hw_buf_append(b, "\\r", 2) != 0) return -1;
				break;
			case '\t':
				if (hw_buf_append(b, "\\t", 2) != 0) return -1;
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				if (hw_buf_append(b, esc, 6) != 0) return -1;
				break;
			}
			}
		}
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_append_u64(hw_buf *b, uint64_t v) {
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	do {
		*--p = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	return hw_buf_append(b, p, (size_t)(tmp + sizeof(tmp) - p));
}

static int buf_append_i64(hw_buf *b, int64_t v) {
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	int neg = v < 0;
	uint64_t u = neg ? ((uint64_t)(-(v + 1)) + 1u) : (uint64_t)v;
	do {
		*--p = (char)('0' + (u % 10u));
		u /= 10u;
	} while (u != 0);
	if (neg) *--p = '-';
	return hw_buf_append(b, p, (size_t)(tmp + sizeof(tmp) - p));
}

static void trim_inplace(char *s) {
	if (!s) return;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1])) {
		s[--n] = '\0';
	}
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) {
		start++;
	}
	if (start > 0) memmove(s, s + start, n - start + 1);
}

static int str_contains_ci(const char *hay, const char *needle) {
	if (!needle || !needle[0]) return 1;
	if (!hay) return 0;
	size_t nlen = strlen(needle);
	unsigned char n0 = (unsigned char)needle[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (const char *p = hay; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if (c == nl && strncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static int query_get_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return 0;
	out[0] = '\0';
	if (!query || !key || !key[0]) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (*p == '&') {
			p++;
			continue;
		}
		if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
			p += klen + 1;
			size_t i = 0;
			while (*p && *p != '&' && i + 1 < out_cap) {
				if (*p == '+') {
					out[i++] = ' ';
					p++;
				} else if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
					char hx[3] = {p[1], p[2], '\0'};
					long ch = strtol(hx, NULL, 16);
					if (ch == 0) {
						out[0] = '\0';
						return 0;
					}
					out[i++] = (char)ch;
					p += 3;
				} else {
					out[i++] = *p++;
				}
			}
			out[i] = '\0';
			return 1;
		}
		while (*p && *p != '&') {
			p++;
		}
	}
	return 0;
}

// ---- Minimal JSON field extractors ------------------------------------------------------------

static const char *json_skip_ws(const char *p, const char *end) {
	while (p < end && isspace((unsigned char)*p)) {
		p++;
	}
	return p;
}

static const char *json_find_key(const char *body, size_t len, const char *key) {
	if (!body || len == 0 || !key) return NULL;
	const char *p = body;
	const char *end = body + len;
	size_t klen = strlen(key);
	while (p < end) {
		if (*p == '"') {
			p++;
			const char *kstart = p;
			while (p < end && *p != '"') {
				if (*p == '\\' && p + 1 < end) p++;
				p++;
			}
			size_t flen = (size_t)(p - kstart);
			if (p < end && *p == '"') p++;
			const char *after = json_skip_ws(p, end);
			if (after < end && *after == ':' && flen == klen && memcmp(kstart, key, klen) == 0) {
				return json_skip_ws(after + 1, end);
			}
		} else {
			p++;
		}
	}
	return NULL;
}

static int json_get_str(const char *body, size_t len, const char *key, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return 0;
	out[0] = '\0';
	const char *p = json_find_key(body, len, key);
	const char *end = body + len;
	if (!p || p >= end || *p != '"') return 0;
	p++;
	size_t i = 0;
	while (p < end && *p != '"') {
		unsigned char c = (unsigned char)*p++;
		if (c == '\\' && p < end) {
			unsigned char e = (unsigned char)*p++;
			switch (e) {
			case '"':
			case '\\':
			case '/':
				c = e;
				break;
			case 'b':
				c = '\b';
				break;
			case 'f':
				c = '\f';
				break;
			case 'n':
				c = '\n';
				break;
			case 'r':
				c = '\r';
				break;
			case 't':
				c = '\t';
				break;
			case 'u': {
				if (end - p < 4) {
					out[0] = '\0';
					return 0;
				}
				unsigned int cp = 0;
				for (int k = 0; k < 4; k++) {
					unsigned char h = (unsigned char)p[k];
					unsigned int d;
					if (h >= '0' && h <= '9') {
						d = (unsigned int)(h - '0');
					} else if (h >= 'a' && h <= 'f') {
						d = (unsigned int)(h - 'a' + 10);
					} else if (h >= 'A' && h <= 'F') {
						d = (unsigned int)(h - 'A' + 10);
					} else {
						out[0] = '\0';
						return 0;
					}
					cp = (cp << 4) | d;
				}
				p += 4;
				if (cp == 0 || (cp >= 0xD800u && cp <= 0xDFFFu)) {
					out[0] = '\0';
					return 0;
				}
				if (cp < 0x80u) {
					if (i + 1 < out_cap) out[i++] = (char)cp;
				} else if (cp < 0x800u) {
					if (i + 2 < out_cap) {
						out[i++] = (char)(0xC0u | (cp >> 6));
						out[i++] = (char)(0x80u | (cp & 0x3Fu));
					}
				} else {
					if (i + 3 < out_cap) {
						out[i++] = (char)(0xE0u | (cp >> 12));
						out[i++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
						out[i++] = (char)(0x80u | (cp & 0x3Fu));
					}
				}
				continue;
			}
			default:
				c = e;
				break;
			}
		}
		if (i + 1 < out_cap) out[i++] = (char)c;
	}
	out[i] = '\0';
	return (p < end && *p == '"');
}

static int is_json_delim(unsigned char c) {
	return c == ',' || c == '}' || c == ']' || isspace(c);
}

static int json_get_i64(const char *body, size_t len, const char *key, int64_t *out) {
	const char *p = json_find_key(body, len, key);
	const char *end = body + len;
	if (!p || p >= end) return 0;
	if (*p != '-' && !isdigit((unsigned char)*p)) return 0;
	char tmp[32];
	size_t i = 0;
	if (*p == '-') tmp[i++] = *p++;
	while (p < end && isdigit((unsigned char)*p)) {
		if (i + 1 >= sizeof(tmp)) return 0;
		tmp[i++] = *p++;
	}
	if (i == 0 || (i == 1 && tmp[0] == '-')) return 0;
	if ((i > 1 && tmp[0] == '0') || (i > 2 && tmp[0] == '-' && tmp[1] == '0')) return 0;
	// Require a valid JSON delimiter after the integer token.
	if (p < end && !is_json_delim((unsigned char)*p)) return 0;
	tmp[i] = '\0';
	errno = 0;
	char *endp = NULL;
	long long v = strtoll(tmp, &endp, 10);
	if (errno != 0 || !endp || *endp != '\0') return 0;
	*out = (int64_t)v;
	return 1;
}

static int json_get_bool(const char *body, size_t len, const char *key, int *out) {
	const char *p = json_find_key(body, len, key);
	const char *end = body + len;
	if (!p || p >= end) return 0;
	size_t rem = (size_t)(end - p);
	if (rem >= 4 && memcmp(p, "true", 4) == 0 && (rem == 4 || is_json_delim((unsigned char)p[4]))) {
		*out = 1;
		return 1;
	}
	if (rem >= 5 && memcmp(p, "false", 5) == 0 && (rem == 5 || is_json_delim((unsigned char)p[5]))) {
		*out = 0;
		return 1;
	}
	return 0;
}

static int parse_i64_strict(const char *s, int64_t *out) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		if (!isdigit((unsigned char)*p)) return 0;
	}
	errno = 0;
	char *endp = NULL;
	long long v = strtoll(s, &endp, 10);
	if (errno != 0 || !endp || *endp != '\0' || v <= 0) return 0;
	*out = (int64_t)v;
	return 1;
}

// ---- Audit log (append-only, immutable) -------------------------------------------------------

static void audit_append_jsonl_file(const char *path, const admin_audit_entry *e) {
	if (!path || !path[0] || !e) return;
	hw_buf b;
	hw_buf_init(&b);
	if (buf_append_str(&b, "{\"seq\":") != 0 || buf_append_u64(&b, e->seq) != 0 ||
	    buf_append_str(&b, ",\"ts\":") != 0 || buf_append_i64(&b, e->ts) != 0 ||
	    buf_append_str(&b, ",\"actor\":") != 0 || buf_append_json_str(&b, e->actor) != 0 ||
	    buf_append_str(&b, ",\"action\":") != 0 || buf_append_json_str(&b, e->action) != 0 ||
	    buf_append_str(&b, ",\"target\":") != 0 || buf_append_json_str(&b, e->target) != 0 ||
	    buf_append_str(&b, ",\"reason\":") != 0 || buf_append_json_str(&b, e->reason) != 0 ||
	    buf_append_str(&b, ",\"ip\":") != 0 || buf_append_json_str(&b, e->ip) != 0 ||
	    buf_append_str(&b, ",\"detail\":") != 0 || buf_append_json_str(&b, e->detail) != 0 ||
	    buf_append_str(&b, "}\n") != 0) {
		hw_buf_free(&b);
		return;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
	if (fd >= 0) {
		const uint8_t *p = hw_buf_head(&b);
		size_t rem = hw_buf_avail(&b);
		while (rem > 0) {
			ssize_t w = write(fd, p, rem);
			if (w < 0) {
				if (errno == EINTR) continue;
				break;
			}
			p += (size_t)w;
			rem -= (size_t)w;
		}
		close(fd);
	}
	hw_buf_free(&b);
}

static void audit_record_locked(roblox_admin_state *st, const char *actor, const char *action, const char *target,
                                const char *reason, const char *ip, const char *detail) {
	admin_audit_entry *e = &st->audit[st->audit_head];
	memset(e, 0, sizeof(*e));
	e->seq = st->next_audit_seq++;
	e->ts = now_sec(st);
	copy_str(e->actor, sizeof(e->actor), actor && actor[0] ? actor : "system");
	copy_str(e->action, sizeof(e->action), action);
	copy_str(e->target, sizeof(e->target), target);
	copy_str(e->reason, sizeof(e->reason), reason);
	copy_str(e->ip, sizeof(e->ip), ip && ip[0] ? ip : "unknown");
	copy_str(e->detail, sizeof(e->detail), detail);

	st->audit_head = (st->audit_head + 1) % HW_ROBLOX_ADMIN_AUDIT_RING_CAP;
	if (st->audit_count < HW_ROBLOX_ADMIN_AUDIT_RING_CAP) st->audit_count++;
	if (st->audit_path[0]) audit_append_jsonl_file(st->audit_path, e);
}

// ---- Security: RBAC + CSRF/Same-Origin --------------------------------------------------------

static int extract_bearer_token(const hw_app_http_req *req, char *out, size_t out_cap) {
	const char *val = NULL;
	const char *hdr = find_header(req, "X-Admin-Token");
	if (hdr && hdr[0]) {
		val = hdr;
	} else {
		const char *auth = find_header(req, "Authorization");
		if (auth && strlen(auth) >= 7U && strncasecmp(auth, "Bearer ", 7) == 0) {
			val = auth + 7;
		}
	}
	if (!val) return 0;
	while (*val && isspace((unsigned char)*val)) val++;
	size_t len = strlen(val);
	while (len > 0 && isspace((unsigned char)val[len - 1])) len--;
	if (len == 0) return 0;
	// Reject oversized tokens rather than truncating to out_cap - 1 before comparison.
	if (len >= out_cap) return -1;
	memcpy(out, val, len);
	out[len] = '\0';
	return 1;
}

static int check_admin_auth(roblox_admin_state *st, const hw_app_http_req *req, admin_auth_ctx *out,
                            hw_app_http_resp *resp) {
	memset(out, 0, sizeof(*out));
	char tok[256];
	int has_tok = extract_bearer_token(req, tok, sizeof(tok));
	if (has_tok < 0) {
		resp_err(resp, 401, "invalid admin token");
		return 0;
	}
	if (has_tok > 0) {
		char expected[256];
		pthread_mutex_lock(&st->mu);
		copy_str(expected, sizeof(expected), st->admin_token);
		pthread_mutex_unlock(&st->mu);

		if (expected[0] && hw_roblox_admin_const_time_eq(tok, strlen(tok), expected, strlen(expected))) {
			copy_str(out->actor, sizeof(out->actor), "token-admin");
			copy_str(out->method, sizeof(out->method), "token");
			const char *actor_hdr = find_header(req, "X-Admin-Actor");
			if (actor_hdr && actor_hdr[0]) {
				copy_str(out->actor, sizeof(out->actor), actor_hdr);
				trim_inplace(out->actor);
			}
			return 1;
		}
		resp_err(resp, 401, "invalid admin token");
		return 0;
	}

	hw_roblox_session_lookup_fn lookup = g_session_lookup ? g_session_lookup : hw_roblox_account_session_lookup();
	if (lookup) {
		hw_roblox_account_session sess;
		memset(&sess, 0, sizeof(sess));
		char err[128] = {0};
		int rc = lookup(req, st->host ? st->host->pg : NULL, &sess, err, sizeof(err));
		if (rc < 0) {
			resp_err(resp, 503, "session service unavailable");
			return 0;
		}
		if (rc == 1) {
			if (!sess.is_admin) {
				resp_err(resp, 403, "admin role required");
				return 0;
			}
			copy_str(out->actor, sizeof(out->actor), sess.username[0] ? sess.username : "admin");
			copy_str(out->method, sizeof(out->method), "session");
			out->account_id = sess.account_id;
			return 1;
		}
	}

	resp_err(resp, 401, "admin authentication required");
	return 0;
}

static int referer_origin_matches(const char *referer, const char *host) {
	if (!referer || !referer[0] || !host || !host[0]) return 0;
	const char *p = strstr(referer, "://");
	if (!p) return 0;
	p += 3;
	const char *slash = strchr(p, '/');
	size_t origin_len = slash ? (size_t)(slash - referer) : strlen(referer);
	if (origin_len >= 256) return 0;
	char origin[256];
	memcpy(origin, referer, origin_len);
	origin[origin_len] = '\0';
	return hw_rcc_same_origin(origin, host);
}

static int check_csrf_same_origin(const hw_app_http_req *req, const admin_auth_ctx *auth, hw_app_http_resp *resp) {
	const char *sec_fetch = find_header(req, "Sec-Fetch-Site");
	if (sec_fetch && strcasecmp(sec_fetch, "cross-site") == 0) {
		resp_err(resp, 403, "cross-site request blocked");
		return 0;
	}

	const char *origin = find_header(req, "Origin");
	const char *referer = find_header(req, "Referer");
	int origin_ok = 0;

	if (origin && origin[0]) {
		if (!req->host || !hw_rcc_same_origin(origin, req->host)) {
			resp_err(resp, 403, "origin mismatch (CSRF protection)");
			return 0;
		}
		origin_ok = 1;
	} else if (referer && referer[0]) {
		if (!req->host || !referer_origin_matches(referer, req->host)) {
			resp_err(resp, 403, "referer mismatch (CSRF protection)");
			return 0;
		}
		origin_ok = 1;
	}

	// Cookie-authenticated mutations must carry a verified same-origin header or X-Requested-With.
	if (strcmp(auth->method, "session") == 0 && !origin_ok) {
		const char *xrw = find_header(req, "X-Requested-With");
		if (!xrw || strcasecmp(xrw, "XMLHttpRequest") != 0) {
			resp_err(resp, 403, "CSRF header required for session mutation");
			return 0;
		}
	}
	return 1;
}

static void derive_csrf_token(roblox_admin_state *st, const admin_auth_ctx *auth, char out[33]) {
	char tok[256];
	pthread_mutex_lock(&st->mu);
	copy_str(tok, sizeof(tok), st->admin_token);
	pthread_mutex_unlock(&st->mu);

	char material[512];
	int n = snprintf(material, sizeof(material), "hw-roblox-admin-csrf:%s:%s:%s", auth->actor, auth->method,
	                 tok[0] ? tok : "session");
	size_t mlen = (n > 0 && (size_t)n < sizeof(material)) ? (size_t)n : strlen(material);
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(material, mlen, digest);
	static const char HEX[16] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
	for (size_t i = 0; i < 16; i++) {
		out[i * 2] = HEX[(digest[i] >> 4) & 0x0Fu];
		out[i * 2 + 1] = HEX[digest[i] & 0x0Fu];
	}
	out[32] = '\0';
}

// ---- Seed data (authentic CS workbench baseline) ----------------------------------------------

static void init_site_defaults(roblox_admin_state *st) {
	int64_t now = now_sec(st);
	st->next_audit_seq = 1;
	st->next_ledger_id = 1;

	st->site.banner_text[0] = '\0';
	copy_str(st->site.banner_level, sizeof(st->site.banner_level), "none");
	st->site.signups_enabled = 1;
	st->site.uploads_enabled = 1;
	st->site.market_enabled = 1;
	st->site.play_enabled = 1;
	st->site.updated_at = now;
	copy_str(st->site.updated_by, sizeof(st->site.updated_by), "system");
}

// Seed data for standalone in-memory unit tests (pg == NULL) only.
static void seed_initial_state(roblox_admin_state *st) {
	int64_t now = now_sec(st);
	init_site_defaults(st);

	// Sample users
	admin_user_record *u;
	u = &st->users[st->user_count++];
	u->user_id = 1;
	copy_str(u->username, sizeof(u->username), "ROBLOX");
	copy_str(u->display_name, sizeof(u->display_name), "Roblox");
	copy_str(u->email, sizeof(u->email), "info@roblox.example");
	copy_str(u->status, sizeof(u->status), "active");
	u->created_at = now - 86400 * 3650;
	u->last_seen_at = now - 120;
	u->robux_balance = 1000000;
	copy_str(u->last_ip, sizeof(u->last_ip), "198.51.100.1");

	u = &st->users[st->user_count++];
	u->user_id = 1001;
	copy_str(u->username, sizeof(u->username), "Builderman");
	copy_str(u->display_name, sizeof(u->display_name), "Builderman");
	copy_str(u->email, sizeof(u->email), "builder@roblox.example");
	copy_str(u->status, sizeof(u->status), "active");
	u->created_at = now - 86400 * 3200;
	u->last_seen_at = now - 300;
	u->robux_balance = 52400;
	copy_str(u->last_ip, sizeof(u->last_ip), "198.51.100.10");

	u = &st->users[st->user_count++];
	u->user_id = 2048;
	copy_str(u->username, sizeof(u->username), "Shedletsky");
	copy_str(u->display_name, sizeof(u->display_name), "Telamon");
	copy_str(u->email, sizeof(u->email), "telamon@roblox.example");
	copy_str(u->status, sizeof(u->status), "warned");
	u->created_at = now - 86400 * 3000;
	u->last_seen_at = now - 900;
	u->robux_balance = 18500;
	copy_str(u->last_ip, sizeof(u->last_ip), "198.51.100.24");
	u->notes[u->note_count].ts = now - 3600;
	copy_str(u->notes[u->note_count].author, sizeof(u->notes[u->note_count].author), "cs-lead");
	copy_str(u->notes[u->note_count].text, sizeof(u->notes[u->note_count].text),
	         "Reviewed prior spam report in Sword Fight comments.");
	u->note_count++;

	u = &st->users[st->user_count++];
	u->user_id = 4096;
	copy_str(u->username, sizeof(u->username), "BloxTester99");
	copy_str(u->display_name, sizeof(u->display_name), "BloxTester");
	copy_str(u->email, sizeof(u->email), "tester99@roblox.example");
	copy_str(u->status, sizeof(u->status), "active");
	u->created_at = now - 86400 * 420;
	u->last_seen_at = now - 60;
	u->robux_balance = 1250;
	copy_str(u->last_ip, sizeof(u->last_ip), "203.0.113.42");

	// Sample pending/flagged assets
	admin_asset_record *a;
	a = &st->assets[st->asset_count++];
	a->asset_id = 900101;
	copy_str(a->title, sizeof(a->title), "Classic Crossroads Decal");
	copy_str(a->asset_type, sizeof(a->asset_type), "decal");
	a->creator_id = 4096;
	copy_str(a->creator_name, sizeof(a->creator_name), "BloxTester99");
	copy_str(a->status, sizeof(a->status), "pending");
	a->report_count = 0;
	a->submitted_at = now - 1800;

	a = &st->assets[st->asset_count++];
	a->asset_id = 900102;
	copy_str(a->title, sizeof(a->title), "Neon Dominus Remesh");
	copy_str(a->asset_type, sizeof(a->asset_type), "hat");
	a->creator_id = 2048;
	copy_str(a->creator_name, sizeof(a->creator_name), "Shedletsky");
	copy_str(a->status, sizeof(a->status), "flagged");
	a->report_count = 3;
	a->submitted_at = now - 5400;

	a = &st->assets[st->asset_count++];
	a->asset_id = 900103;
	copy_str(a->title, sizeof(a->title), "SFOTH Classic Lobby");
	copy_str(a->asset_type, sizeof(a->asset_type), "place");
	a->creator_id = 1001;
	copy_str(a->creator_name, sizeof(a->creator_name), "Builderman");
	copy_str(a->status, sizeof(a->status), "pending");
	a->report_count = 1;
	a->submitted_at = now - 900;

	// Sample live RCC rooms
	admin_room_record *r;
	r = &st->rooms[st->room_count++];
	copy_str(r->room_id, sizeof(r->room_id), "rcc-us-east-01");
	r->place_id = 1818;
	copy_str(r->place_title, sizeof(r->place_title), "Classic: Crossroads");
	copy_str(r->region, sizeof(r->region), "us-east");
	copy_str(r->status, sizeof(r->status), "active");
	r->created_at = now - 3600;
	r->players[0].user_id = 1001;
	copy_str(r->players[0].username, sizeof(r->players[0].username), "Builderman");
	copy_str(r->players[0].ip, sizeof(r->players[0].ip), "198.51.100.10");
	r->players[0].joined_at = now - 1200;
	r->players[1].user_id = 4096;
	copy_str(r->players[1].username, sizeof(r->players[1].username), "BloxTester99");
	copy_str(r->players[1].ip, sizeof(r->players[1].ip), "203.0.113.42");
	r->players[1].joined_at = now - 400;
	r->player_count = 2;

	r = &st->rooms[st->room_count++];
	copy_str(r->room_id, sizeof(r->room_id), "rcc-eu-west-02");
	r->place_id = 47324;
	copy_str(r->place_title, sizeof(r->place_title), "Sword Fights on the Heights IV");
	copy_str(r->region, sizeof(r->region), "eu-west");
	copy_str(r->status, sizeof(r->status), "active");
	r->created_at = now - 2400;
	r->players[0].user_id = 2048;
	copy_str(r->players[0].username, sizeof(r->players[0].username), "Shedletsky");
	copy_str(r->players[0].ip, sizeof(r->players[0].ip), "198.51.100.24");
	r->players[0].joined_at = now - 600;
	r->player_count = 1;

	audit_record_locked(st, "system", "admin.init", "roblox_admin", "CS workbench initialized", "127.0.0.1",
	                    "seed loaded");
}

// ---- Lookup helpers (caller holds st->mu) -----------------------------------------------------

static admin_user_record *find_user_locked(roblox_admin_state *st, int64_t user_id) {
	for (size_t i = 0; i < st->user_count; i++) {
		if (st->users[i].user_id == user_id) return &st->users[i];
	}
	return NULL;
}

static admin_asset_record *find_asset_locked(roblox_admin_state *st, int64_t asset_id) {
	for (size_t i = 0; i < st->asset_count; i++) {
		if (st->assets[i].asset_id == asset_id) return &st->assets[i];
	}
	return NULL;
}

static admin_room_record *find_room_locked(roblox_admin_state *st, const char *room_id) {
	for (size_t i = 0; i < st->room_count; i++) {
		if (strcmp(st->rooms[i].room_id, room_id) == 0) return &st->rooms[i];
	}
	return NULL;
}

// ---- JSON serializers (caller holds st->mu) ---------------------------------------------------

static int append_user_summary(hw_buf *b, const admin_user_record *u) {
	if (buf_append_str(b, "{\"userId\":") != 0 || buf_append_i64(b, u->user_id) != 0 ||
	    buf_append_str(b, ",\"username\":") != 0 || buf_append_json_str(b, u->username) != 0 ||
	    buf_append_str(b, ",\"displayName\":") != 0 || buf_append_json_str(b, u->display_name) != 0 ||
	    buf_append_str(b, ",\"email\":") != 0 || buf_append_json_str(b, u->email) != 0 ||
	    buf_append_str(b, ",\"status\":") != 0 || buf_append_json_str(b, u->status) != 0 ||
	    buf_append_str(b, ",\"poisoned\":") != 0 || buf_append_str(b, u->poisoned ? "true" : "false") != 0 ||
	    buf_append_str(b, ",\"banExpiresAt\":") != 0 || buf_append_i64(b, u->ban_expires_at) != 0 ||
	    buf_append_str(b, ",\"createdAt\":") != 0 || buf_append_i64(b, u->created_at) != 0 ||
	    buf_append_str(b, ",\"lastSeenAt\":") != 0 || buf_append_i64(b, u->last_seen_at) != 0 ||
	    buf_append_str(b, ",\"robuxBalance\":") != 0 || buf_append_i64(b, u->robux_balance) != 0 ||
	    buf_append_str(b, ",\"lastIp\":") != 0 || buf_append_json_str(b, u->last_ip) != 0 ||
	    buf_append_str(b, ",\"noteCount\":") != 0 || buf_append_u64(b, (uint64_t)u->note_count) != 0 ||
	    buf_append_str(b, ",\"historyCount\":") != 0 || buf_append_u64(b, (uint64_t)u->history_count) != 0 ||
	    buf_append_str(b, "}") != 0) {
		return -1;
	}
	return 0;
}

static int append_user_detail(hw_buf *b, const admin_user_record *u) {
	if (buf_append_str(b, "{\"user\":") != 0 || append_user_summary(b, u) != 0 ||
	    buf_append_str(b, ",\"notes\":[") != 0) {
		return -1;
	}
	for (size_t i = 0; i < u->note_count; i++) {
		size_t idx = u->note_count - 1 - i;
		const admin_mod_note *n = &u->notes[idx];
		if (i > 0 && hw_buf_append_u8(b, ',') != 0) return -1;
		if (buf_append_str(b, "{\"ts\":") != 0 || buf_append_i64(b, n->ts) != 0 ||
		    buf_append_str(b, ",\"author\":") != 0 || buf_append_json_str(b, n->author) != 0 ||
		    buf_append_str(b, ",\"text\":") != 0 || buf_append_json_str(b, n->text) != 0 ||
		    buf_append_str(b, "}") != 0) {
			return -1;
		}
	}
	if (buf_append_str(b, "],\"history\":[") != 0) return -1;
	for (size_t i = 0; i < u->history_count; i++) {
		size_t idx = u->history_count - 1 - i;
		const admin_mod_event *h = &u->history[idx];
		if (i > 0 && hw_buf_append_u8(b, ',') != 0) return -1;
		if (buf_append_str(b, "{\"ts\":") != 0 || buf_append_i64(b, h->ts) != 0 ||
		    buf_append_str(b, ",\"action\":") != 0 || buf_append_json_str(b, h->action) != 0 ||
		    buf_append_str(b, ",\"actor\":") != 0 || buf_append_json_str(b, h->actor) != 0 ||
		    buf_append_str(b, ",\"reason\":") != 0 || buf_append_json_str(b, h->reason) != 0 ||
		    buf_append_str(b, ",\"expiresAt\":") != 0 || buf_append_i64(b, h->expires_at) != 0 ||
		    buf_append_str(b, "}") != 0) {
			return -1;
		}
	}
	return buf_append_str(b, "]}");
}

static int append_asset_json(hw_buf *b, const admin_asset_record *a) {
	if (buf_append_str(b, "{\"assetId\":") != 0 || buf_append_i64(b, a->asset_id) != 0 ||
	    buf_append_str(b, ",\"title\":") != 0 || buf_append_json_str(b, a->title) != 0 ||
	    buf_append_str(b, ",\"assetType\":") != 0 || buf_append_json_str(b, a->asset_type) != 0 ||
	    buf_append_str(b, ",\"creatorId\":") != 0 || buf_append_i64(b, a->creator_id) != 0 ||
	    buf_append_str(b, ",\"creatorName\":") != 0 || buf_append_json_str(b, a->creator_name) != 0 ||
	    buf_append_str(b, ",\"status\":") != 0 || buf_append_json_str(b, a->status) != 0 ||
	    buf_append_str(b, ",\"reportCount\":") != 0 || buf_append_i64(b, a->report_count) != 0 ||
	    buf_append_str(b, ",\"submittedAt\":") != 0 || buf_append_i64(b, a->submitted_at) != 0 ||
	    buf_append_str(b, ",\"modNote\":") != 0 || buf_append_json_str(b, a->mod_note) != 0 ||
	    buf_append_str(b, ",\"reviewedBy\":") != 0 || buf_append_json_str(b, a->reviewed_by) != 0 ||
	    buf_append_str(b, ",\"reviewedAt\":") != 0 || buf_append_i64(b, a->reviewed_at) != 0 ||
	    buf_append_str(b, "}") != 0) {
		return -1;
	}
	return 0;
}

static int append_site_json(hw_buf *b, const admin_site_state *s) {
	if (buf_append_str(b, "{\"bannerText\":") != 0 || buf_append_json_str(b, s->banner_text) != 0 ||
	    buf_append_str(b, ",\"bannerLevel\":") != 0 || buf_append_json_str(b, s->banner_level) != 0 ||
	    buf_append_str(b, ",\"signups_enabled\":") != 0 ||
	    buf_append_str(b, s->signups_enabled ? "true" : "false") != 0 ||
	    buf_append_str(b, ",\"uploads_enabled\":") != 0 ||
	    buf_append_str(b, s->uploads_enabled ? "true" : "false") != 0 ||
	    buf_append_str(b, ",\"market_enabled\":") != 0 ||
	    buf_append_str(b, s->market_enabled ? "true" : "false") != 0 || buf_append_str(b, ",\"play_enabled\":") != 0 ||
	    buf_append_str(b, s->play_enabled ? "true" : "false") != 0 || buf_append_str(b, ",\"updatedAt\":") != 0 ||
	    buf_append_i64(b, s->updated_at) != 0 || buf_append_str(b, ",\"updatedBy\":") != 0 ||
	    buf_append_json_str(b, s->updated_by) != 0 || buf_append_str(b, "}") != 0) {
		return -1;
	}
	return 0;
}

// ---- HTTP route handlers ----------------------------------------------------------------------

static int handle_me(roblox_admin_state *st, const admin_auth_ctx *auth, hw_app_http_resp *resp) {
	char csrf[33];
	derive_csrf_token(st, auth, csrf);
	hw_buf b;
	hw_buf_init(&b);
	if (buf_append_str(&b, "{\"actor\":") != 0 || buf_append_json_str(&b, auth->actor) != 0 ||
	    buf_append_str(&b, ",\"method\":") != 0 || buf_append_json_str(&b, auth->method) != 0 ||
	    buf_append_str(&b, ",\"accountId\":") != 0 || buf_append_i64(&b, auth->account_id) != 0 ||
	    buf_append_str(&b, ",\"csrfToken\":") != 0 || buf_append_json_str(&b, csrf) != 0 ||
	    buf_append_str(&b, "}") != 0) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_overview(roblox_admin_state *st, hw_app_http_resp *resp) {
	hw_app_pg_pool *pg = admin_pg(st);
	hw_buf b;
	hw_buf_init(&b);

	int64_t total_users = 0;
	int64_t banned = 0;
	int64_t poisoned = 0;
	int64_t admins = 0;
	int64_t guests = 0;
	int64_t active_sessions = 0;
	int64_t robux_circ = 0;
	int64_t tix_circ = 0;
	int64_t active_giveaways = 0;
	int64_t active_vip = 0;
	int64_t pending_assets_pg = 0;
	int used_pg = 0;

	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			hw_buf_free(&b);
			return resp_err(resp, 503, "database unavailable");
		}
		used_pg = 1;
		hw_app_pg_result res;
		if (admin_pg_exec(pg,
		                  "SELECT COUNT(*)::text,"
		                  " COUNT(*) FILTER (WHERE mod_status IN ('banned','terminated'))::text,"
		                  " COUNT(*) FILTER (WHERE is_poisoned)::text,"
		                  " COUNT(*) FILTER (WHERE is_admin)::text,"
		                  " COUNT(*) FILTER (WHERE is_guest)::text"
		                  " FROM roblox_accounts",
		                  0, NULL, &res) != 0) {
			admin_pg_free(&res);
			hw_buf_free(&b);
			return resp_err(resp, 503, "database unavailable");
		}
		if (res.row_count > 0) {
			total_users = pg_col_i64(&res, 0, 0);
			banned = pg_col_i64(&res, 0, 1);
			poisoned = pg_col_i64(&res, 0, 2);
			admins = pg_col_i64(&res, 0, 3);
			guests = pg_col_i64(&res, 0, 4);
		}
		admin_pg_free(&res);

		char now_s[32];
		snprintf(now_s, sizeof(now_s), "%" PRId64, now_sec(st));
		const char *p_now[1] = {now_s};
		if (admin_pg_exec(pg,
		                  "SELECT COUNT(*)::text FROM roblox_sessions"
		                  " WHERE revoked_at IS NULL AND expires_at > $1::bigint",
		                  1, p_now, &res) == 0 &&
		    res.row_count > 0) {
			active_sessions = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);

		if (admin_pg_exec(pg, "SELECT COALESCE(SUM(balance_units),0)::text FROM roblox_market_balances", 0, NULL,
		                  &res) == 0 &&
		    res.row_count > 0) {
			robux_circ = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);

		if (admin_pg_exec(pg, "SELECT COALESCE(SUM(tix_units),0)::text FROM roblox_tix_wallets", 0, NULL, &res) == 0 &&
		    res.row_count > 0) {
			tix_circ = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);

		if (admin_pg_exec(pg, "SELECT COUNT(*)::text FROM roblox_giveaways WHERE status = 'active'", 0, NULL, &res) ==
		        0 &&
		    res.row_count > 0) {
			active_giveaways = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);

		if (admin_pg_exec(pg, "SELECT COUNT(*)::text FROM roblox_vip_servers WHERE active = TRUE", 0, NULL, &res) ==
		        0 &&
		    res.row_count > 0) {
			active_vip = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);

		if (admin_pg_exec(pg,
		                  "SELECT COUNT(*)::text FROM roblox_creator_assets"
		                  " WHERE COALESCE(mod_status, 'pending') IN ('pending', 'flagged')",
		                  0, NULL, &res) == 0 &&
		    res.row_count > 0) {
			pending_assets_pg = pg_col_i64(&res, 0, 0);
		}
		admin_pg_free(&res);
	}

	pthread_mutex_lock(&st->mu);
	if (!used_pg) {
		total_users = (int64_t)st->user_count;
		for (size_t i = 0; i < st->user_count; i++) {
			if (strcmp(st->users[i].status, "banned") == 0 || strcmp(st->users[i].status, "terminated") == 0) banned++;
			if (st->users[i].poisoned) poisoned++;
			robux_circ += st->users[i].robux_balance;
		}
	}
	int64_t pending_assets = 0;
	if (used_pg) {
		pending_assets = pending_assets_pg;
	} else {
		for (size_t i = 0; i < st->asset_count; i++) {
			if (strcmp(st->assets[i].status, "pending") == 0 || strcmp(st->assets[i].status, "flagged") == 0) {
				pending_assets++;
			}
		}
	}
	size_t active_rooms = 0;
	size_t active_players = 0;
	if (!used_pg) {
		for (size_t i = 0; i < st->room_count; i++) {
			if (strcmp(st->rooms[i].status, "active") == 0) {
				active_rooms++;
				active_players += st->rooms[i].player_count;
			}
		}
	}
	int ok = (buf_append_str(&b, "{\"users\":") == 0 && buf_append_i64(&b, total_users) == 0 &&
	          buf_append_str(&b, ",\"bannedUsers\":") == 0 && buf_append_i64(&b, banned) == 0 &&
	          buf_append_str(&b, ",\"poisonedUsers\":") == 0 && buf_append_i64(&b, poisoned) == 0 &&
	          buf_append_str(&b, ",\"adminUsers\":") == 0 && buf_append_i64(&b, admins) == 0 &&
	          buf_append_str(&b, ",\"guestUsers\":") == 0 && buf_append_i64(&b, guests) == 0 &&
	          buf_append_str(&b, ",\"activeSessions\":") == 0 && buf_append_i64(&b, active_sessions) == 0 &&
	          buf_append_str(&b, ",\"robuxCirculation\":") == 0 && buf_append_i64(&b, robux_circ) == 0 &&
	          buf_append_str(&b, ",\"tixCirculation\":") == 0 && buf_append_i64(&b, tix_circ) == 0 &&
	          buf_append_str(&b, ",\"activeGiveaways\":") == 0 && buf_append_i64(&b, active_giveaways) == 0 &&
	          buf_append_str(&b, ",\"activeVipServers\":") == 0 && buf_append_i64(&b, active_vip) == 0 &&
	          buf_append_str(&b, ",\"pendingAssets\":") == 0 && buf_append_i64(&b, pending_assets) == 0 &&
	          buf_append_str(&b, ",\"activeRooms\":") == 0 && buf_append_u64(&b, (uint64_t)active_rooms) == 0 &&
	          buf_append_str(&b, ",\"activePlayers\":") == 0 && buf_append_u64(&b, (uint64_t)active_players) == 0 &&
	          buf_append_str(&b, ",\"auditCount\":") == 0 && buf_append_u64(&b, (uint64_t)st->audit_count) == 0 &&
	          buf_append_str(&b, ",\"pgBacked\":") == 0 && buf_append_str(&b, used_pg ? "true" : "false") == 0 &&
	          buf_append_str(&b, ",\"site\":") == 0 && append_site_json(&b, &st->site) == 0 &&
	          buf_append_str(&b, "}") == 0);
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int append_pg_user_row(hw_buf *b, const hw_app_pg_result *res, size_t r) {
	int64_t uid = pg_col_i64(res, r, 0);
	const char *uname = pg_col_str(res, r, 1);
	const char *dname = pg_col_str(res, r, 2);
	const char *email = pg_col_str(res, r, 3);
	int email_ver = pg_col_bool(res, r, 4);
	int is_admin = pg_col_bool(res, r, 5);
	int is_guest = pg_col_bool(res, r, 6);
	int email_2fa = pg_col_bool(res, r, 7);
	int totp_en = pg_col_bool(res, r, 8);
	int frac_linked = pg_col_str(res, r, 9)[0] != '\0';
	int disc_linked = pg_col_str(res, r, 10)[0] != '\0';
	const char *status = pg_col_str(res, r, 11);
	int poisoned = pg_col_bool(res, r, 12);
	int64_t ban_exp = pg_col_i64(res, r, 13);
	int64_t created_at = pg_col_i64(res, r, 14);
	int64_t updated_at = pg_col_i64(res, r, 15);
	int64_t robux = pg_col_i64(res, r, 16);
	int64_t tix = pg_col_i64(res, r, 17);
	int64_t note_cnt = pg_col_i64(res, r, 18);
	int64_t hist_cnt = pg_col_i64(res, r, 19);
	if (!status[0]) status = "active";
	if (!dname[0]) dname = uname;
	return (buf_append_str(b, "{\"userId\":") == 0 && buf_append_i64(b, uid) == 0 &&
	        buf_append_str(b, ",\"username\":") == 0 && buf_append_json_str(b, uname) == 0 &&
	        buf_append_str(b, ",\"displayName\":") == 0 && buf_append_json_str(b, dname) == 0 &&
	        buf_append_str(b, ",\"email\":") == 0 && buf_append_json_str(b, email) == 0 &&
	        buf_append_str(b, ",\"emailVerified\":") == 0 && buf_append_str(b, email_ver ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"isAdmin\":") == 0 && buf_append_str(b, is_admin ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"isGuest\":") == 0 && buf_append_str(b, is_guest ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"email2faEnabled\":") == 0 && buf_append_str(b, email_2fa ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"totpEnabled\":") == 0 && buf_append_str(b, totp_en ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"fracitalLinked\":") == 0 && buf_append_str(b, frac_linked ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"discordLinked\":") == 0 && buf_append_str(b, disc_linked ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"status\":") == 0 && buf_append_json_str(b, status) == 0 &&
	        buf_append_str(b, ",\"poisoned\":") == 0 && buf_append_str(b, poisoned ? "true" : "false") == 0 &&
	        buf_append_str(b, ",\"banExpiresAt\":") == 0 && buf_append_i64(b, ban_exp) == 0 &&
	        buf_append_str(b, ",\"createdAt\":") == 0 && buf_append_i64(b, created_at) == 0 &&
	        buf_append_str(b, ",\"lastSeenAt\":") == 0 && buf_append_i64(b, updated_at) == 0 &&
	        buf_append_str(b, ",\"robuxBalance\":") == 0 && buf_append_i64(b, robux) == 0 &&
	        buf_append_str(b, ",\"tixBalance\":") == 0 && buf_append_i64(b, tix) == 0 &&
	        buf_append_str(b, ",\"lastIp\":\"\"") == 0 && buf_append_str(b, ",\"noteCount\":") == 0 &&
	        buf_append_i64(b, note_cnt) == 0 && buf_append_str(b, ",\"historyCount\":") == 0 &&
	        buf_append_i64(b, hist_cnt) == 0 && buf_append_str(b, "}") == 0)
	           ? 0
	           : -1;
}

static void build_ilike_pattern(const char *q, char *out, size_t out_cap) {
	if (!out || out_cap < 3) return;
	size_t pos = 0;
	out[pos++] = '%';
	for (const char *p = q ? q : ""; *p && pos + 3 < out_cap; p++) {
		if (*p == '\\' || *p == '%' || *p == '_') out[pos++] = '\\';
		out[pos++] = *p;
	}
	out[pos++] = '%';
	out[pos] = '\0';
}

static int handle_users_search(roblox_admin_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char q[128];
	char lim_s[16];
	query_get_param(req->query, "q", q, sizeof(q));
	trim_inplace(q);
	int limit = 50;
	if (query_get_param(req->query, "limit", lim_s, sizeof(lim_s))) {
		int64_t v = 0;
		if (parse_i64_strict(lim_s, &v) && v <= 200) limit = (int)v;
	}
	int64_t q_id = 0;
	int is_id = parse_i64_strict(q, &q_id);

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		char lim_param[16];
		char like_param[260];
		char id_param[32];
		snprintf(lim_param, sizeof(lim_param), "%d", limit);
		build_ilike_pattern(q, like_param, sizeof(like_param));
		snprintf(id_param, sizeof(id_param), "%" PRId64, q_id);

		static const char *const SQL_ALL =
		    "SELECT a.account_id::text, a.account_name, a.display_name, COALESCE(a.email,''),"
		    " a.email_verified, a.is_admin, a.is_guest, a.email_2fa_enabled, a.totp_enabled,"
		    " COALESCE(a.fracital_user_id,''), COALESCE(a.discord_user_id,''),"
		    " COALESCE(a.mod_status,'active'), a.is_poisoned, a.ban_expires_at::text,"
		    " a.created_at::text, a.updated_at::text,"
		    " COALESCE(mb.balance_units,0)::text, COALESCE(tw.tix_units,0)::text,"
		    " (SELECT COUNT(*)::text FROM roblox_admin_mod_notes n WHERE n.account_id = a.account_id),"
		    " (SELECT COUNT(*)::text FROM roblox_admin_mod_actions m WHERE m.account_id = a.account_id)"
		    " FROM roblox_accounts a"
		    " LEFT JOIN roblox_market_balances mb ON mb.account_id = a.account_id"
		    " LEFT JOIN roblox_tix_wallets tw ON tw.account_id = a.account_id"
		    " ORDER BY a.is_admin DESC, a.updated_at DESC, a.account_id DESC LIMIT $1::int";

		static const char *const SQL_FILTER =
		    "SELECT a.account_id::text, a.account_name, a.display_name, COALESCE(a.email,''),"
		    " a.email_verified, a.is_admin, a.is_guest, a.email_2fa_enabled, a.totp_enabled,"
		    " COALESCE(a.fracital_user_id,''), COALESCE(a.discord_user_id,''),"
		    " COALESCE(a.mod_status,'active'), a.is_poisoned, a.ban_expires_at::text,"
		    " a.created_at::text, a.updated_at::text,"
		    " COALESCE(mb.balance_units,0)::text, COALESCE(tw.tix_units,0)::text,"
		    " (SELECT COUNT(*)::text FROM roblox_admin_mod_notes n WHERE n.account_id = a.account_id),"
		    " (SELECT COUNT(*)::text FROM roblox_admin_mod_actions m WHERE m.account_id = a.account_id)"
		    " FROM roblox_accounts a"
		    " LEFT JOIN roblox_market_balances mb ON mb.account_id = a.account_id"
		    " LEFT JOIN roblox_tix_wallets tw ON tw.account_id = a.account_id"
		    " WHERE ($1::bigint > 0 AND a.account_id = $1::bigint)"
		    " OR a.account_name ILIKE $2 ESCAPE '\\' OR a.display_name ILIKE $2 ESCAPE '\\'"
		    " OR COALESCE(a.email,'') ILIKE $2 ESCAPE '\\'"
		    " ORDER BY a.is_admin DESC, a.updated_at DESC, a.account_id DESC LIMIT $3::int";

		hw_app_pg_result res;
		int qrc;
		if (q[0]) {
			const char *params[3] = {is_id ? id_param : "0", like_param, lim_param};
			qrc = admin_pg_exec(pg, SQL_FILTER, 3, params, &res);
		} else {
			const char *params[1] = {lim_param};
			qrc = admin_pg_exec(pg, SQL_ALL, 1, params, &res);
		}
		if (qrc != 0) {
			admin_pg_free(&res);
			return resp_err(resp, 503, "user search unavailable");
		}
		hw_buf b;
		hw_buf_init(&b);
		int ok = buf_append_str(&b, "{\"users\":[") == 0;
		for (size_t i = 0; i < res.row_count && ok; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			if (append_pg_user_row(&b, &res, i) != 0) ok = 0;
		}
		admin_pg_free(&res);
		ok = ok && buf_append_str(&b, "]}") == 0;
		if (!ok) {
			hw_buf_free(&b);
			return resp_err(resp, 500, "out of memory");
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"users\":[") == 0;
	int emitted = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->user_count && ok && emitted < limit; i++) {
		const admin_user_record *u = &st->users[i];
		int match = !q[0] || (is_id && u->user_id == q_id) || str_contains_ci(u->username, q) ||
		            str_contains_ci(u->display_name, q);
		if (!match) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		if (append_user_summary(&b, u) != 0) {
			ok = 0;
			break;
		}
		emitted++;
	}
	pthread_mutex_unlock(&st->mu);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_pg_user_detail(roblox_admin_state *st, hw_app_pg_pool *pg, int64_t user_id, hw_app_http_resp *resp) {
	char id_s[32];
	char now_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, user_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now_sec(st));
	const char *p1[1] = {id_s};

	hw_app_pg_result ures;
	if (admin_pg_exec(pg,
	                  "SELECT a.account_id::text, a.account_name, a.display_name, COALESCE(a.email,''),"
	                  " a.email_verified, a.is_admin, a.is_guest, a.email_2fa_enabled, a.totp_enabled,"
	                  " COALESCE(a.fracital_user_id,''), COALESCE(a.discord_user_id,''),"
	                  " COALESCE(a.mod_status,'active'), a.is_poisoned, a.ban_expires_at::text,"
	                  " a.created_at::text, a.updated_at::text,"
	                  " COALESCE(mb.balance_units,0)::text, COALESCE(tw.tix_units,0)::text,"
	                  " (SELECT COUNT(*)::text FROM roblox_admin_mod_notes n WHERE n.account_id = a.account_id),"
	                  " (SELECT COUNT(*)::text FROM roblox_admin_mod_actions m WHERE m.account_id = a.account_id)"
	                  " FROM roblox_accounts a"
	                  " LEFT JOIN roblox_market_balances mb ON mb.account_id = a.account_id"
	                  " LEFT JOIN roblox_tix_wallets tw ON tw.account_id = a.account_id"
	                  " WHERE a.account_id = $1::bigint",
	                  1, p1, &ures) != 0) {
		admin_pg_free(&ures);
		return resp_err(resp, 503, "user query unavailable");
	}
	if (ures.row_count == 0) {
		admin_pg_free(&ures);
		return resp_err(resp, 404, "user not found");
	}

	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"user\":") == 0 && append_pg_user_row(&b, &ures, 0) == 0;
	admin_pg_free(&ures);

	ok = ok && buf_append_str(&b, ",\"notes\":[") == 0;
	hw_app_pg_result nres;
	if (ok) {
		if (admin_pg_exec(pg,
		                  "SELECT created_at::text, author, text FROM roblox_admin_mod_notes"
		                  " WHERE account_id = $1::bigint ORDER BY created_at DESC, id DESC LIMIT 50",
		                  1, p1, &nres) != 0) {
			admin_pg_free(&nres);
			hw_buf_free(&b);
			return resp_err(resp, 503, "moderation notes unavailable");
		}
		for (size_t i = 0; i < nres.row_count && ok; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			ok = (buf_append_str(&b, "{\"ts\":") == 0 && buf_append_i64(&b, pg_col_i64(&nres, i, 0)) == 0 &&
			      buf_append_str(&b, ",\"author\":") == 0 && buf_append_json_str(&b, pg_col_str(&nres, i, 1)) == 0 &&
			      buf_append_str(&b, ",\"text\":") == 0 && buf_append_json_str(&b, pg_col_str(&nres, i, 2)) == 0 &&
			      buf_append_str(&b, "}") == 0);
		}
		admin_pg_free(&nres);
	}

	ok = ok && buf_append_str(&b, "],\"history\":[") == 0;
	hw_app_pg_result hres;
	if (ok) {
		if (admin_pg_exec(pg,
		                  "SELECT created_at::text, action, actor, reason, expires_at::text"
		                  " FROM roblox_admin_mod_actions"
		                  " WHERE account_id = $1::bigint ORDER BY created_at DESC, id DESC LIMIT 50",
		                  1, p1, &hres) != 0) {
			admin_pg_free(&hres);
			hw_buf_free(&b);
			return resp_err(resp, 503, "moderation history unavailable");
		}
		for (size_t i = 0; i < hres.row_count && ok; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			ok = (buf_append_str(&b, "{\"ts\":") == 0 && buf_append_i64(&b, pg_col_i64(&hres, i, 0)) == 0 &&
			      buf_append_str(&b, ",\"action\":") == 0 && buf_append_json_str(&b, pg_col_str(&hres, i, 1)) == 0 &&
			      buf_append_str(&b, ",\"actor\":") == 0 && buf_append_json_str(&b, pg_col_str(&hres, i, 2)) == 0 &&
			      buf_append_str(&b, ",\"reason\":") == 0 && buf_append_json_str(&b, pg_col_str(&hres, i, 3)) == 0 &&
			      buf_append_str(&b, ",\"expiresAt\":") == 0 && buf_append_i64(&b, pg_col_i64(&hres, i, 4)) == 0 &&
			      buf_append_str(&b, "}") == 0);
		}
		admin_pg_free(&hres);
	}

	int64_t active_sess = 0;
	const char *p2[2] = {id_s, now_s};
	hw_app_pg_result sres;
	if (admin_pg_exec(pg,
	                  "SELECT COUNT(*)::text FROM roblox_sessions"
	                  " WHERE account_id = $1::bigint AND revoked_at IS NULL AND expires_at > $2::bigint",
	                  2, p2, &sres) != 0) {
		admin_pg_free(&sres);
		hw_buf_free(&b);
		return resp_err(resp, 503, "session count unavailable");
	}
	if (sres.row_count > 0) active_sess = pg_col_i64(&sres, 0, 0);
	admin_pg_free(&sres);

	ok = ok && buf_append_str(&b, "],\"activeSessions\":") == 0 && buf_append_i64(&b, active_sess) == 0 &&
	     buf_append_str(&b, "}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_user_detail(roblox_admin_state *st, int64_t user_id, hw_app_http_resp *resp) {
	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		return handle_pg_user_detail(st, pg, user_id, resp);
	}
	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	const admin_user_record *u = find_user_locked(st, user_id);
	if (!u) {
		pthread_mutex_unlock(&st->mu);
		hw_buf_free(&b);
		return resp_err(resp, 404, "user not found");
	}
	int ok = append_user_detail(&b, u) == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_user_moderate(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                                int64_t user_id, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	char action[32];
	char reason[256];
	char note[256];
	if (!json_get_str(body, req->body_len, "action", action, sizeof(action))) {
		return resp_err(resp, 400, "missing action");
	}
	json_get_str(body, req->body_len, "reason", reason, sizeof(reason));
	json_get_str(body, req->body_len, "note", note, sizeof(note));
	trim_inplace(action);
	trim_inplace(reason);
	trim_inplace(note);

	if (!reason[0] && !note[0]) return resp_err(resp, 400, "reason or note required");
	const char *effective_reason = reason[0] ? reason : note;

	int64_t ban_days = 0;
	int is_poison = 0;
	int is_unban = 0;
	int is_warn = 0;
	int is_note = 0;
	int is_force_logout = 0;
	int is_grant_admin = 0;
	int is_revoke_admin = 0;
	if (strcmp(action, "warn") == 0) {
		is_warn = 1;
	} else if (strcmp(action, "ban_1d") == 0) {
		ban_days = 1;
	} else if (strcmp(action, "ban_3d") == 0) {
		ban_days = 3;
	} else if (strcmp(action, "ban_7d") == 0) {
		ban_days = 7;
	} else if (strcmp(action, "ban_14d") == 0) {
		ban_days = 14;
	} else if (strcmp(action, "poison") == 0 || strcmp(action, "terminate") == 0) {
		is_poison = 1;
	} else if (strcmp(action, "unban") == 0) {
		is_unban = 1;
	} else if (strcmp(action, "mod_note") == 0) {
		is_note = 1;
	} else if (strcmp(action, "force_logout") == 0) {
		is_force_logout = 1;
	} else if (strcmp(action, "grant_admin") == 0) {
		is_grant_admin = 1;
	} else if (strcmp(action, "revoke_admin") == 0) {
		is_revoke_admin = 1;
	} else {
		return resp_err(resp, 400, "unsupported moderation action");
	}

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		int64_t now = now_sec(st);
		int64_t expires_at = ban_days > 0 ? now + ban_days * 86400LL : 0;
		char id_s[32], now_s[32], exp_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, user_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, now);
		snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

		hw_app_pg_result chk;
		const char *pchk[1] = {id_s};
		if (admin_pg_exec(pg, "SELECT account_name FROM roblox_accounts WHERE account_id = $1::bigint", 1, pchk,
		                  &chk) != 0) {
			admin_pg_free(&chk);
			return resp_err(resp, 503, "account lookup unavailable");
		}
		if (chk.row_count == 0) {
			admin_pg_free(&chk);
			return resp_err(resp, 404, "user not found");
		}
		char uname[64];
		copy_str(uname, sizeof(uname), pg_col_str(&chk, 0, 0));
		admin_pg_free(&chk);

		hw_app_pg_result res;
		int qrc = 0;
		if (is_warn) {
			const char *p[2] = {now_s, id_s};
			qrc = admin_pg_exec(
			    pg,
			    "UPDATE roblox_accounts SET mod_status='warned', ban_expires_at=0, updated_at=$1::bigint"
			    " WHERE account_id=$2::bigint",
			    2, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "moderation update unavailable");
		} else if (ban_days > 0) {
			const char *p[3] = {exp_s, now_s, id_s};
			qrc = admin_pg_exec(pg,
			                    "UPDATE roblox_accounts SET mod_status='banned', is_poisoned=FALSE,"
			                    " ban_expires_at=$1::bigint, updated_at=$2::bigint WHERE account_id=$3::bigint",
			                    3, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "moderation update unavailable");
			const char *pl[2] = {now_s, id_s};
			qrc = admin_pg_exec(
			    pg,
			    "UPDATE roblox_sessions SET revoked_at=$1::bigint WHERE account_id=$2::bigint AND revoked_at IS NULL",
			    2, pl, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "session revoke unavailable");
		} else if (is_poison) {
			const char *p[2] = {now_s, id_s};
			qrc = admin_pg_exec(pg,
			                    "UPDATE roblox_accounts SET mod_status='terminated', is_poisoned=TRUE,"
			                    " ban_expires_at=0, enabled=FALSE, updated_at=$1::bigint WHERE account_id=$2::bigint",
			                    2, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "moderation update unavailable");
			qrc = admin_pg_exec(
			    pg,
			    "UPDATE roblox_sessions SET revoked_at=$1::bigint WHERE account_id=$2::bigint AND revoked_at IS NULL",
			    2, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "session revoke unavailable");
		} else if (is_unban) {
			const char *p[2] = {now_s, id_s};
			qrc = admin_pg_exec(pg,
			                    "UPDATE roblox_accounts SET mod_status='active', is_poisoned=FALSE,"
			                    " ban_expires_at=0, enabled=TRUE, updated_at=$1::bigint WHERE account_id=$2::bigint",
			                    2, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "moderation update unavailable");
		} else if (is_force_logout) {
			const char *p[2] = {now_s, id_s};
			qrc = admin_pg_exec(
			    pg,
			    "UPDATE roblox_sessions SET revoked_at=$1::bigint WHERE account_id=$2::bigint AND revoked_at IS NULL",
			    2, p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "session revoke unavailable");
		} else if (is_grant_admin || is_revoke_admin) {
			const char *flag = is_grant_admin ? "true" : "false";
			const char *p[3] = {flag, now_s, id_s};
			qrc = admin_pg_exec(
			    pg,
			    "UPDATE roblox_accounts SET is_admin=$1::boolean, updated_at=$2::bigint WHERE account_id=$3::bigint", 3,
			    p, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "role update unavailable");
			const char *ps[2] = {flag, id_s};
			qrc = admin_pg_exec(pg, "UPDATE roblox_sessions SET is_admin=$1::boolean WHERE account_id=$2::bigint", 2,
			                    ps, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "session role sync unavailable");
		}

		if (is_note || note[0]) {
			const char *nt = note[0] ? note : effective_reason;
			const char *pn[4] = {id_s, auth->actor, nt, now_s};
			qrc = admin_pg_exec(pg,
			                    "INSERT INTO roblox_admin_mod_notes (account_id, author, text, created_at)"
			                    " VALUES ($1::bigint, $2, $3, $4::bigint)",
			                    4, pn, &res);
			admin_pg_free(&res);
			if (qrc != 0) return resp_err(resp, 503, "moderation note write unavailable");
		}
		const char *ph[6] = {id_s, action, auth->actor, effective_reason, exp_s, now_s};
		qrc = admin_pg_exec(
		    pg,
		    "INSERT INTO roblox_admin_mod_actions (account_id, action, actor, reason, expires_at, created_at)"
		    " VALUES ($1::bigint, $2, $3, $4, $5::bigint, $6::bigint)",
		    6, ph, &res);
		admin_pg_free(&res);
		if (qrc != 0) return resp_err(resp, 503, "moderation action log unavailable");

		char target[96], audit_action[48], detail[192];
		snprintf(target, sizeof(target), "user:%" PRId64 ":%s", user_id, uname);
		snprintf(audit_action, sizeof(audit_action), "user.%s", action);
		snprintf(detail, sizeof(detail), "pg=1 expires=%" PRId64, expires_at);
		pthread_mutex_lock(&st->mu);
		audit_record_locked(st, auth->actor, audit_action, target, effective_reason, req->client_ip, detail);
		pthread_mutex_unlock(&st->mu);

		return handle_pg_user_detail(st, pg, user_id, resp);
	}

	if (is_force_logout || is_grant_admin || is_revoke_admin) {
		return resp_err(resp, 501, "action requires database");
	}

	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	admin_user_record *u = find_user_locked(st, user_id);
	if (!u) {
		pthread_mutex_unlock(&st->mu);
		hw_buf_free(&b);
		return resp_err(resp, 404, "user not found");
	}
	int64_t now = now_sec(st);
	int64_t expires_at = 0;
	if (is_warn) {
		copy_str(u->status, sizeof(u->status), "warned");
		u->ban_expires_at = 0;
	} else if (ban_days > 0) {
		copy_str(u->status, sizeof(u->status), "banned");
		u->poisoned = 0;
		expires_at = now + ban_days * 86400LL;
		u->ban_expires_at = expires_at;
	} else if (is_poison) {
		copy_str(u->status, sizeof(u->status), "terminated");
		u->poisoned = 1;
		u->ban_expires_at = 0;
	} else if (is_unban) {
		copy_str(u->status, sizeof(u->status), "active");
		u->poisoned = 0;
		u->ban_expires_at = 0;
	}

	if (is_note || note[0]) {
		const char *nt = note[0] ? note : effective_reason;
		if (u->note_count < HW_ROBLOX_ADMIN_MAX_NOTES) {
			admin_mod_note *mn = &u->notes[u->note_count++];
			mn->ts = now;
			copy_str(mn->author, sizeof(mn->author), auth->actor);
			copy_str(mn->text, sizeof(mn->text), nt);
		}
	}
	if (u->history_count < HW_ROBLOX_ADMIN_MAX_HISTORY) {
		admin_mod_event *ev = &u->history[u->history_count++];
		ev->ts = now;
		copy_str(ev->action, sizeof(ev->action), action);
		copy_str(ev->actor, sizeof(ev->actor), auth->actor);
		copy_str(ev->reason, sizeof(ev->reason), effective_reason);
		ev->expires_at = expires_at;
	}

	char target[96];
	char audit_action[48];
	char detail[192];
	snprintf(target, sizeof(target), "user:%" PRId64 ":%s", u->user_id, u->username);
	snprintf(audit_action, sizeof(audit_action), "user.%s", action);
	snprintf(detail, sizeof(detail), "status=%s poisoned=%d expires=%" PRId64, u->status, u->poisoned,
	         u->ban_expires_at);
	audit_record_locked(st, auth->actor, audit_action, target, effective_reason, req->client_ip, detail);

	int ok = append_user_detail(&b, u) == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int append_pg_asset_row(hw_buf *b, const hw_app_pg_result *res, size_t r) {
	int64_t aid = pg_col_i64(res, r, 0);
	const char *title = pg_col_str(res, r, 1);
	const char *atype = pg_col_str(res, r, 2);
	int64_t cid = pg_col_i64(res, r, 3);
	const char *cname = pg_col_str(res, r, 4);
	const char *status = pg_col_str(res, r, 5);
	int64_t sub_at = pg_col_i64(res, r, 6);
	const char *note = pg_col_str(res, r, 7);
	const char *rev_by = pg_col_str(res, r, 8);
	int64_t rev_at = pg_col_i64(res, r, 9);
	const char *file_url = pg_col_str(res, r, 10);
	if (!status[0]) status = "pending";
	return (buf_append_str(b, "{\"assetId\":") == 0 && buf_append_i64(b, aid) == 0 &&
	        buf_append_str(b, ",\"title\":") == 0 && buf_append_json_str(b, title) == 0 &&
	        buf_append_str(b, ",\"assetType\":") == 0 && buf_append_json_str(b, atype) == 0 &&
	        buf_append_str(b, ",\"creatorId\":") == 0 && buf_append_i64(b, cid) == 0 &&
	        buf_append_str(b, ",\"creatorName\":") == 0 && buf_append_json_str(b, cname) == 0 &&
	        buf_append_str(b, ",\"status\":") == 0 && buf_append_json_str(b, status) == 0 &&
	        buf_append_str(b, ",\"reportCount\":0") == 0 && buf_append_str(b, ",\"submittedAt\":") == 0 &&
	        buf_append_i64(b, sub_at) == 0 && buf_append_str(b, ",\"modNote\":") == 0 &&
	        buf_append_json_str(b, note) == 0 && buf_append_str(b, ",\"reviewedBy\":") == 0 &&
	        buf_append_json_str(b, rev_by) == 0 && buf_append_str(b, ",\"reviewedAt\":") == 0 &&
	        buf_append_i64(b, rev_at) == 0 && buf_append_str(b, ",\"fileUrl\":") == 0 &&
	        buf_append_json_str(b, file_url) == 0 && buf_append_str(b, "}") == 0)
	           ? 0
	           : -1;
}

static int handle_assets_list(roblox_admin_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char status_filter[32];
	query_get_param(req->query, "status", status_filter, sizeof(status_filter));
	trim_inplace(status_filter);

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		hw_app_pg_result res;
		int qrc = -1;
		static const char *const SQL_ALL =
		    "SELECT a.asset_id::text, a.name, a.asset_type, a.creator_account_id::text,"
		    " COALESCE(NULLIF(a.creator_username, ''),"
		    "          (SELECT acc.account_name FROM roblox_accounts acc WHERE acc.account_id = a.creator_account_id),"
		    "          ''),"
		    " COALESCE(a.mod_status, 'pending'),"
		    " EXTRACT(EPOCH FROM a.created_at)::bigint::text,"
		    " COALESCE(a.mod_note, ''),"
		    " COALESCE(a.reviewed_by, ''),"
		    " COALESCE(a.reviewed_at, 0)::text,"
		    " COALESCE(a.file_url, '')"
		    " FROM roblox_creator_assets a"
		    " ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 200";
		static const char *const SQL_QUEUE =
		    "SELECT a.asset_id::text, a.name, a.asset_type, a.creator_account_id::text,"
		    " COALESCE(NULLIF(a.creator_username, ''),"
		    "          (SELECT acc.account_name FROM roblox_accounts acc WHERE acc.account_id = a.creator_account_id),"
		    "          ''),"
		    " COALESCE(a.mod_status, 'pending'),"
		    " EXTRACT(EPOCH FROM a.created_at)::bigint::text,"
		    " COALESCE(a.mod_note, ''),"
		    " COALESCE(a.reviewed_by, ''),"
		    " COALESCE(a.reviewed_at, 0)::text,"
		    " COALESCE(a.file_url, '')"
		    " FROM roblox_creator_assets a"
		    " WHERE COALESCE(a.mod_status, 'pending') IN ('pending', 'flagged')"
		    " ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 200";
		static const char *const SQL_ONE =
		    "SELECT a.asset_id::text, a.name, a.asset_type, a.creator_account_id::text,"
		    " COALESCE(NULLIF(a.creator_username, ''),"
		    "          (SELECT acc.account_name FROM roblox_accounts acc WHERE acc.account_id = a.creator_account_id),"
		    "          ''),"
		    " COALESCE(a.mod_status, 'pending'),"
		    " EXTRACT(EPOCH FROM a.created_at)::bigint::text,"
		    " COALESCE(a.mod_note, ''),"
		    " COALESCE(a.reviewed_by, ''),"
		    " COALESCE(a.reviewed_at, 0)::text,"
		    " COALESCE(a.file_url, '')"
		    " FROM roblox_creator_assets a"
		    " WHERE LOWER(COALESCE(a.mod_status, 'pending')) = LOWER($1)"
		    " ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 200";

		if (strcasecmp(status_filter, "all") == 0) {
			qrc = admin_pg_exec(pg, SQL_ALL, 0, NULL, &res);
		} else if (!status_filter[0] || strcasecmp(status_filter, "queue") == 0) {
			qrc = admin_pg_exec(pg, SQL_QUEUE, 0, NULL, &res);
		} else {
			const char *p[1] = {status_filter};
			qrc = admin_pg_exec(pg, SQL_ONE, 1, p, &res);
		}
		if (qrc != 0) {
			admin_pg_free(&res);
			return resp_err(resp, 503, "asset queue unavailable");
		}
		hw_buf b;
		hw_buf_init(&b);
		int ok = buf_append_str(&b, "{\"assets\":[") == 0;
		for (size_t i = 0; i < res.row_count && ok; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			if (append_pg_asset_row(&b, &res, i) != 0) ok = 0;
		}
		admin_pg_free(&res);
		ok = ok && buf_append_str(&b, "]}") == 0;
		if (!ok) {
			hw_buf_free(&b);
			return resp_err(resp, 500, "out of memory");
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"assets\":[") == 0;
	int emitted = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->asset_count && ok; i++) {
		const admin_asset_record *a = &st->assets[i];
		int match = 1;
		if (status_filter[0] && strcasecmp(status_filter, "all") != 0) {
			if (strcasecmp(status_filter, "queue") == 0) {
				match = (strcmp(a->status, "pending") == 0 || strcmp(a->status, "flagged") == 0);
			} else {
				match = (strcasecmp(a->status, status_filter) == 0);
			}
		}
		if (!match) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		if (append_asset_json(&b, a) != 0) {
			ok = 0;
			break;
		}
		emitted++;
	}
	pthread_mutex_unlock(&st->mu);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_asset_review(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                               int64_t asset_id, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	char decision[24];
	char note[256];
	if (!json_get_str(body, req->body_len, "decision", decision, sizeof(decision))) {
		if (!json_get_str(body, req->body_len, "action", decision, sizeof(decision))) {
			return resp_err(resp, 400, "missing decision");
		}
	}
	json_get_str(body, req->body_len, "note", note, sizeof(note));
	if (!note[0]) json_get_str(body, req->body_len, "reason", note, sizeof(note));
	trim_inplace(decision);
	trim_inplace(note);

	const char *new_status = NULL;
	if (strcmp(decision, "approve") == 0) {
		new_status = "approved";
	} else if (strcmp(decision, "reject") == 0) {
		new_status = "rejected";
	} else if (strcmp(decision, "delete") == 0) {
		new_status = "deleted";
	} else {
		return resp_err(resp, 400, "decision must be approve, reject, or delete");
	}

	if ((strcmp(decision, "reject") == 0 || strcmp(decision, "delete") == 0) && !note[0]) {
		return resp_err(resp, 400, "moderation note required for reject/delete");
	}

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		int64_t now = now_sec(st);
		char id_s[32], now_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, asset_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, now);
		const char *sql =
		    strcmp(decision, "delete") == 0
		        ? "UPDATE roblox_creator_assets"
		          " SET mod_status = $1, mod_note = $2, reviewed_by = $3, reviewed_at = $4::bigint,"
		          "     status = 'archived', on_sale = FALSE, updated_at = NOW()"
		          " WHERE asset_id = $5::bigint"
		          " RETURNING asset_id::text, name, asset_type, creator_account_id::text,"
		          "           COALESCE(NULLIF(creator_username, ''),"
		          "                    (SELECT acc.account_name FROM roblox_accounts acc WHERE acc.account_id = creator_account_id),"
		          "                    ''),"
		          "           COALESCE(mod_status, 'pending'),"
		          "           EXTRACT(EPOCH FROM created_at)::bigint::text,"
		          "           COALESCE(mod_note, ''),"
		          "           COALESCE(reviewed_by, ''),"
		          "           COALESCE(reviewed_at, 0)::text,"
		          "           COALESCE(file_url, '')"
		        : "UPDATE roblox_creator_assets"
		          " SET mod_status = $1, mod_note = $2, reviewed_by = $3, reviewed_at = $4::bigint, updated_at = NOW()"
		          " WHERE asset_id = $5::bigint"
		          " RETURNING asset_id::text, name, asset_type, creator_account_id::text,"
		          "           COALESCE(NULLIF(creator_username, ''),"
		          "                    (SELECT acc.account_name FROM roblox_accounts acc WHERE acc.account_id = creator_account_id),"
		          "                    ''),"
		          "           COALESCE(mod_status, 'pending'),"
		          "           EXTRACT(EPOCH FROM created_at)::bigint::text,"
		          "           COALESCE(mod_note, ''),"
		          "           COALESCE(reviewed_by, ''),"
		          "           COALESCE(reviewed_at, 0)::text,"
		          "           COALESCE(file_url, '')";
		const char *p[5] = {new_status, note, auth->actor, now_s, id_s};
		hw_app_pg_result res;
		if (admin_pg_exec(pg, sql, 5, p, &res) != 0) {
			admin_pg_free(&res);
			return resp_err(resp, 503, "asset review unavailable");
		}
		if (res.row_count == 0) {
			admin_pg_free(&res);
			return resp_err(resp, 404, "asset not found");
		}
		char target[96];
		char action[48];
		snprintf(target, sizeof(target), "asset:%" PRId64, asset_id);
		snprintf(action, sizeof(action), "asset.%s", decision);
		char title[96];
		copy_str(title, sizeof(title), pg_col_str(&res, 0, 1));
		pthread_mutex_lock(&st->mu);
		audit_record_locked(st, auth->actor, action, target, note[0] ? note : "approved", req->client_ip, title);
		pthread_mutex_unlock(&st->mu);

		hw_buf b;
		hw_buf_init(&b);
		int ok = buf_append_str(&b, "{\"asset\":") == 0 && append_pg_asset_row(&b, &res, 0) == 0 &&
		         buf_append_str(&b, "}") == 0;
		admin_pg_free(&res);
		if (!ok) {
			hw_buf_free(&b);
			return resp_err(resp, 500, "out of memory");
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	admin_asset_record *a = find_asset_locked(st, asset_id);
	if (!a) {
		pthread_mutex_unlock(&st->mu);
		hw_buf_free(&b);
		return resp_err(resp, 404, "asset not found");
	}
	copy_str(a->status, sizeof(a->status), new_status);
	copy_str(a->mod_note, sizeof(a->mod_note), note);
	copy_str(a->reviewed_by, sizeof(a->reviewed_by), auth->actor);
	a->reviewed_at = now_sec(st);

	char target[96];
	char action[48];
	snprintf(target, sizeof(target), "asset:%" PRId64, a->asset_id);
	snprintf(action, sizeof(action), "asset.%s", decision);
	audit_record_locked(st, auth->actor, action, target, note[0] ? note : "approved", req->client_ip, a->title);

	int ok = buf_append_str(&b, "{\"asset\":") == 0 && append_asset_json(&b, a) == 0 && buf_append_str(&b, "}") == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_rooms_list(roblox_admin_state *st, hw_app_http_resp *resp) {
	if (admin_pg(st) != NULL) {
		return resp_json(resp, 200, "{\"rooms\":[]}");
	}
	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"rooms\":[") == 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->room_count && ok; i++) {
		const admin_room_record *r = &st->rooms[i];
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		ok = (buf_append_str(&b, "{\"roomId\":") == 0 && buf_append_json_str(&b, r->room_id) == 0 &&
		      buf_append_str(&b, ",\"placeId\":") == 0 && buf_append_i64(&b, r->place_id) == 0 &&
		      buf_append_str(&b, ",\"placeTitle\":") == 0 && buf_append_json_str(&b, r->place_title) == 0 &&
		      buf_append_str(&b, ",\"region\":") == 0 && buf_append_json_str(&b, r->region) == 0 &&
		      buf_append_str(&b, ",\"status\":") == 0 && buf_append_json_str(&b, r->status) == 0 &&
		      buf_append_str(&b, ",\"createdAt\":") == 0 && buf_append_i64(&b, r->created_at) == 0 &&
		      buf_append_str(&b, ",\"playerCount\":") == 0 && buf_append_u64(&b, (uint64_t)r->player_count) == 0 &&
		      buf_append_str(&b, ",\"players\":[") == 0);
		for (size_t j = 0; j < r->player_count && ok; j++) {
			const admin_room_player *p = &r->players[j];
			if (j > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			ok = (buf_append_str(&b, "{\"userId\":") == 0 && buf_append_i64(&b, p->user_id) == 0 &&
			      buf_append_str(&b, ",\"username\":") == 0 && buf_append_json_str(&b, p->username) == 0 &&
			      buf_append_str(&b, ",\"ip\":") == 0 && buf_append_json_str(&b, p->ip) == 0 &&
			      buf_append_str(&b, ",\"joinedAt\":") == 0 && buf_append_i64(&b, p->joined_at) == 0 &&
			      buf_append_str(&b, "}") == 0);
		}
		ok = ok && buf_append_str(&b, "]}") == 0;
	}
	pthread_mutex_unlock(&st->mu);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_room_kick(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                            const char *room_id, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	int64_t user_id = 0;
	char reason[256];
	if (!json_get_i64(body, req->body_len, "userId", &user_id) || user_id <= 0) {
		return resp_err(resp, 400, "missing or invalid userId");
	}
	if (!json_get_str(body, req->body_len, "reason", reason, sizeof(reason))) {
		return resp_err(resp, 400, "reason required");
	}
	trim_inplace(reason);
	if (!reason[0]) return resp_err(resp, 400, "reason required");

	hw_roblox_admin_room_kick_fn kick_fn = NULL;
	void *hook_ud = NULL;
	char kicked_name[64] = {0};

	pthread_mutex_lock(&st->mu);
	admin_room_record *r = find_room_locked(st, room_id);
	if (!r) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 404, "room not found");
	}
	int found = -1;
	for (size_t i = 0; i < r->player_count; i++) {
		if (r->players[i].user_id == user_id) {
			found = (int)i;
			copy_str(kicked_name, sizeof(kicked_name), r->players[i].username);
			break;
		}
	}
	if (found < 0) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 404, "player not found in room");
	}
	for (size_t i = (size_t)found; i + 1 < r->player_count; i++) {
		r->players[i] = r->players[i + 1];
	}
	r->player_count--;
	kick_fn = st->room_kick_fn;
	hook_ud = st->room_hook_ud;

	char target[96];
	char detail[192];
	snprintf(target, sizeof(target), "room:%s", r->room_id);
	snprintf(detail, sizeof(detail), "kicked userId=%" PRId64 " (%s)", user_id, kicked_name);
	audit_record_locked(st, auth->actor, "room.kick", target, reason, req->client_ip, detail);
	pthread_mutex_unlock(&st->mu);

	if (kick_fn) (void)kick_fn(room_id, user_id, reason, hook_ud);

	hw_buf b;
	hw_buf_init(&b);
	int ok = (buf_append_str(&b, "{\"ok\":true,\"roomId\":") == 0 && buf_append_json_str(&b, room_id) == 0 &&
	          buf_append_str(&b, ",\"kickedUserId\":") == 0 && buf_append_i64(&b, user_id) == 0 &&
	          buf_append_str(&b, "}") == 0);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_room_shutdown(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                                const char *room_id, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	char reason[256];
	if (!json_get_str(body, req->body_len, "reason", reason, sizeof(reason))) {
		return resp_err(resp, 400, "reason required");
	}
	trim_inplace(reason);
	if (!reason[0]) return resp_err(resp, 400, "reason required");

	hw_roblox_admin_room_shutdown_fn shutdown_fn = NULL;
	void *hook_ud = NULL;
	size_t evicted = 0;

	pthread_mutex_lock(&st->mu);
	admin_room_record *r = find_room_locked(st, room_id);
	if (!r) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 404, "room not found");
	}
	evicted = r->player_count;
	r->player_count = 0;
	copy_str(r->status, sizeof(r->status), "shutdown");
	shutdown_fn = st->room_shutdown_fn;
	hook_ud = st->room_hook_ud;

	char target[96];
	char detail[192];
	snprintf(target, sizeof(target), "room:%s", r->room_id);
	snprintf(detail, sizeof(detail), "shutdown evicted=%zu", evicted);
	audit_record_locked(st, auth->actor, "room.shutdown", target, reason, req->client_ip, detail);
	pthread_mutex_unlock(&st->mu);

	if (shutdown_fn) (void)shutdown_fn(room_id, reason, hook_ud);

	hw_buf b;
	hw_buf_init(&b);
	int ok = (buf_append_str(&b, "{\"ok\":true,\"roomId\":") == 0 && buf_append_json_str(&b, room_id) == 0 &&
	          buf_append_str(&b, ",\"status\":\"shutdown\",\"evictedPlayers\":") == 0 &&
	          buf_append_u64(&b, (uint64_t)evicted) == 0 && buf_append_str(&b, "}") == 0);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_economy_adjust(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                                 hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	int64_t user_id = 0;
	int64_t delta = 0;
	char reason[256];
	char currency[16];

	if (!json_get_i64(body, req->body_len, "userId", &user_id) || user_id <= 0) {
		return resp_err(resp, 400, "missing or invalid userId");
	}
	if (!json_get_i64(body, req->body_len, "delta", &delta)) {
		return resp_err(resp, 400, "missing or non-integer delta");
	}
	if (delta == 0 || delta < -HW_ROBLOX_ADMIN_MAX_ROBUX_DELTA || delta > HW_ROBLOX_ADMIN_MAX_ROBUX_DELTA) {
		return resp_err(resp, 400, "delta out of bounds (non-zero integer within +/-10000000)");
	}
	if (!json_get_str(body, req->body_len, "reason", reason, sizeof(reason))) {
		return resp_err(resp, 400, "mandatory reason required");
	}
	if (!json_get_str(body, req->body_len, "currency", currency, sizeof(currency)) || !currency[0]) {
		copy_str(currency, sizeof(currency), "robux");
	}
	trim_inplace(reason);
	trim_inplace(currency);
	if (strlen(reason) < 3) return resp_err(resp, 400, "reason must be at least 3 characters");
	int is_tix = (strcasecmp(currency, "tix") == 0);
	if (!is_tix && strcasecmp(currency, "robux") != 0) {
		return resp_err(resp, 400, "currency must be robux or tix");
	}

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		char id_s[32], delta_s[32], bal_s[32], idem_key[128];
		snprintf(id_s, sizeof(id_s), "%" PRId64, user_id);
		snprintf(delta_s, sizeof(delta_s), "%" PRId64, delta);

		hw_app_pg_result chk;
		const char *pchk[1] = {id_s};
		if (admin_pg_exec(pg, "SELECT account_name FROM roblox_accounts WHERE account_id = $1::bigint", 1, pchk,
		                  &chk) != 0) {
			admin_pg_free(&chk);
			return resp_err(resp, 503, "account lookup unavailable");
		}
		if (chk.row_count == 0) {
			admin_pg_free(&chk);
			return resp_err(resp, 404, "user not found");
		}
		char uname[64];
		copy_str(uname, sizeof(uname), pg_col_str(&chk, 0, 0));
		admin_pg_free(&chk);

		int64_t bal_after = 0;
		hw_app_pg_result wres;
		if (is_tix) {
			const char *pw[1] = {id_s};
			if (admin_pg_exec(
			        pg,
			        "INSERT INTO roblox_tix_wallets (account_id, tix_units) VALUES ($1::bigint, 0)"
			        " ON CONFLICT (account_id) DO NOTHING",
			        1, pw, &wres) != 0) {
				admin_pg_free(&wres);
				return resp_err(resp, 503, "tix wallet init unavailable");
			}
			admin_pg_free(&wres);
			const char *pu[2] = {delta_s, id_s};
			if (admin_pg_exec(
			        pg,
			        "UPDATE roblox_tix_wallets SET tix_units = tix_units + $1::bigint, updated_at = NOW()"
			        " WHERE account_id = $2::bigint AND"
			        " (CASE WHEN $1::bigint < 0 THEN tix_units >= -$1::bigint"
			        "  ELSE tix_units <= 9223372036854775807 - $1::bigint END)"
			        " RETURNING tix_units::text",
			        2, pu, &wres) != 0) {
				admin_pg_free(&wres);
				return resp_err(resp, 503, "tix wallet update unavailable");
			}
		} else {
			const char *pw[1] = {id_s};
			if (admin_pg_exec(
			        pg,
			        "INSERT INTO roblox_market_balances (account_id, balance_units) VALUES ($1::bigint, 0)"
			        " ON CONFLICT (account_id) DO NOTHING",
			        1, pw, &wres) != 0) {
				admin_pg_free(&wres);
				return resp_err(resp, 503, "robux wallet init unavailable");
			}
			admin_pg_free(&wres);
			const char *pu[2] = {delta_s, id_s};
			if (admin_pg_exec(
			        pg,
			        "UPDATE roblox_market_balances SET balance_units = balance_units + $1::bigint, updated_at = NOW()"
			        " WHERE account_id = $2::bigint AND"
			        " (CASE WHEN $1::bigint < 0 THEN balance_units >= -$1::bigint"
			        "  ELSE balance_units <= 9223372036854775807 - $1::bigint END)"
			        " RETURNING balance_units::text",
			        2, pu, &wres) != 0) {
				admin_pg_free(&wres);
				return resp_err(resp, 503, "robux balance update unavailable");
			}
		}
		if (wres.row_count == 0) {
			admin_pg_free(&wres);
			return resp_err(resp, 400, delta > 0 ? "balance overflow" : "deduction exceeds user balance");
		}
		bal_after = pg_col_i64(&wres, 0, 0);
		admin_pg_free(&wres);

		uint64_t seq_id = 0;
		pthread_mutex_lock(&st->mu);
		seq_id = st->next_ledger_id++;
		pthread_mutex_unlock(&st->mu);

		snprintf(bal_s, sizeof(bal_s), "%" PRId64, bal_after);
		snprintf(idem_key, sizeof(idem_key), "admin:%s:%" PRId64 ":%" PRId64 ":%" PRIu64, is_tix ? "tix" : "robux",
		         user_id, now_sec(st), seq_id);
		const char *pl[4] = {id_s, delta_s, bal_s, idem_key};
		hw_app_pg_result lres;
		int lrc = 0;
		if (is_tix) {
			lrc = admin_pg_exec(
			    pg,
			    "INSERT INTO roblox_tix_ledger (account_id, entry_type, delta_units, balance_after_units,"
			    " idempotency_key) VALUES ($1::bigint, 'admin_grant', $2::bigint, $3::bigint, $4)"
			    " RETURNING ledger_id::text",
			    4, pl, &lres);
		} else {
			lrc = admin_pg_exec(
			    pg,
			    "INSERT INTO roblox_market_ledger (trade_id, account_id, entry_type, delta_units,"
			    " balance_after_units, idempotency_key)"
			    " VALUES (NULL, $1::bigint, 'grant', $2::bigint, $3::bigint, $4) RETURNING ledger_id::text",
			    4, pl, &lres);
		}
		if (lrc != 0) {
			admin_pg_free(&lres);
			return resp_err(resp, 503, "economy ledger write unavailable");
		}
		if (lres.row_count > 0) seq_id = (uint64_t)pg_col_i64(&lres, 0, 0);
		admin_pg_free(&lres);

		char target[96], detail[192];
		snprintf(target, sizeof(target), "user:%" PRId64 ":%s", user_id, uname);
		snprintf(detail, sizeof(detail), "currency=%s delta=%" PRId64 " balance=%" PRId64, is_tix ? "tix" : "robux",
		         delta, bal_after);
		pthread_mutex_lock(&st->mu);
		audit_record_locked(st, auth->actor, delta > 0 ? "economy.grant" : "economy.rollback", target, reason,
		                    req->client_ip, detail);
		pthread_mutex_unlock(&st->mu);

		char out[256];
		snprintf(out, sizeof(out),
		         "{\"ok\":true,\"entryId\":%" PRIu64 ",\"userId\":%" PRId64 ",\"currency\":\"%s\",\"delta\":%" PRId64
		         ",\"balanceAfter\":%" PRId64 "}",
		         seq_id, user_id, is_tix ? "tix" : "robux", delta, bal_after);
		return resp_json(resp, 200, out);
	}

	pthread_mutex_lock(&st->mu);
	admin_user_record *u = find_user_locked(st, user_id);
	if (!u) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 404, "user not found");
	}
	if (delta > 0 && u->robux_balance > INT64_MAX - delta) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 400, "balance overflow");
	}
	if (delta < 0 && (delta == INT64_MIN || u->robux_balance < -delta)) {
		pthread_mutex_unlock(&st->mu);
		return resp_err(resp, 400, "deduction exceeds user balance");
	}
	u->robux_balance += delta;

	uint64_t entry_id = st->next_ledger_id++;
	if (st->ledger_count < HW_ROBLOX_ADMIN_MAX_LEDGER) {
		admin_ledger_entry *le = &st->ledger[st->ledger_count++];
		le->entry_id = entry_id;
		le->ts = now_sec(st);
		le->user_id = u->user_id;
		copy_str(le->username, sizeof(le->username), u->username);
		le->delta = delta;
		le->balance_after = u->robux_balance;
		copy_str(le->actor, sizeof(le->actor), auth->actor);
		copy_str(le->reason, sizeof(le->reason), reason);
	}

	char target[96];
	char detail[192];
	snprintf(target, sizeof(target), "user:%" PRId64 ":%s", u->user_id, u->username);
	snprintf(detail, sizeof(detail), "delta=%" PRId64 " balance=%" PRId64, delta, u->robux_balance);
	audit_record_locked(st, auth->actor, delta > 0 ? "economy.grant" : "economy.rollback", target, reason,
	                    req->client_ip, detail);

	int64_t balance_after = u->robux_balance;
	pthread_mutex_unlock(&st->mu);

	char out[256];
	snprintf(out, sizeof(out),
	         "{\"ok\":true,\"entryId\":%" PRIu64 ",\"userId\":%" PRId64 ",\"delta\":%" PRId64
	         ",\"balanceAfter\":%" PRId64 "}",
	         entry_id, user_id, delta, balance_after);
	return resp_json(resp, 200, out);
}

static int handle_economy_ledger(roblox_admin_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char uid_s[32];
	char lim_s[16];
	int64_t filter_uid = 0;
	int has_uid = query_get_param(req->query, "userId", uid_s, sizeof(uid_s)) && parse_i64_strict(uid_s, &filter_uid);
	int limit = 100;
	if (query_get_param(req->query, "limit", lim_s, sizeof(lim_s))) {
		int64_t v = 0;
		if (parse_i64_strict(lim_s, &v) && v <= 500) limit = (int)v;
	}

	hw_app_pg_pool *pg = admin_pg(st);
	if (pg) {
		if (admin_ensure_pg_schema(st) != 0) {
			return resp_err(resp, 503, "database unavailable");
		}
		char lim_p[16], uid_p[32];
		snprintf(lim_p, sizeof(lim_p), "%d", limit);
		snprintf(uid_p, sizeof(uid_p), "%" PRId64, filter_uid);
		static const char *const SQL =
		    "SELECT ledger_id::text, EXTRACT(EPOCH FROM created_at)::bigint::text, account_id::text,"
		    " COALESCE((SELECT account_name FROM roblox_accounts a WHERE a.account_id = x.account_id), ''),"
		    " delta_units::text, balance_after_units::text, currency, entry_type, idempotency_key"
		    " FROM ("
		    "   SELECT ledger_id, created_at, account_id, delta_units, balance_after_units, 'robux' AS currency, entry_type, idempotency_key FROM roblox_market_ledger"
		    "   UNION ALL"
		    "   SELECT ledger_id, created_at, account_id, delta_units, balance_after_units, 'tix' AS currency, entry_type, idempotency_key FROM roblox_tix_ledger"
		    " ) x"
		    " WHERE ($1::bigint = 0 OR x.account_id = $1::bigint)"
		    " ORDER BY created_at DESC, ledger_id DESC LIMIT $2::int";
		const char *params[2] = {has_uid ? uid_p : "0", lim_p};
		hw_app_pg_result res;
		if (admin_pg_exec(pg, SQL, 2, params, &res) != 0) {
			admin_pg_free(&res);
			return resp_err(resp, 503, "ledger unavailable");
		}
		hw_buf b;
		hw_buf_init(&b);
		int ok = buf_append_str(&b, "{\"entries\":[") == 0;
		for (size_t i = 0; i < res.row_count && ok; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				ok = 0;
				break;
			}
			ok = (buf_append_str(&b, "{\"entryId\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 0)) == 0 &&
			      buf_append_str(&b, ",\"ts\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 1)) == 0 &&
			      buf_append_str(&b, ",\"userId\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 2)) == 0 &&
			      buf_append_str(&b, ",\"username\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 3)) == 0 &&
			      buf_append_str(&b, ",\"delta\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 4)) == 0 &&
			      buf_append_str(&b, ",\"balanceAfter\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 5)) == 0 &&
			      buf_append_str(&b, ",\"currency\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 6)) == 0 &&
			      buf_append_str(&b, ",\"actor\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 7)) == 0 &&
			      buf_append_str(&b, ",\"reason\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 8)) == 0 &&
			      buf_append_str(&b, "}") == 0);
		}
		admin_pg_free(&res);
		ok = ok && buf_append_str(&b, "]}") == 0;
		if (!ok) {
			hw_buf_free(&b);
			return resp_err(resp, 500, "out of memory");
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"entries\":[") == 0;
	int emitted = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->ledger_count && ok && emitted < limit; i++) {
		const admin_ledger_entry *le = &st->ledger[st->ledger_count - 1 - i];
		if (has_uid && le->user_id != filter_uid) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		ok = (buf_append_str(&b, "{\"entryId\":") == 0 && buf_append_u64(&b, le->entry_id) == 0 &&
		      buf_append_str(&b, ",\"ts\":") == 0 && buf_append_i64(&b, le->ts) == 0 &&
		      buf_append_str(&b, ",\"userId\":") == 0 && buf_append_i64(&b, le->user_id) == 0 &&
		      buf_append_str(&b, ",\"username\":") == 0 && buf_append_json_str(&b, le->username) == 0 &&
		      buf_append_str(&b, ",\"delta\":") == 0 && buf_append_i64(&b, le->delta) == 0 &&
		      buf_append_str(&b, ",\"balanceAfter\":") == 0 && buf_append_i64(&b, le->balance_after) == 0 &&
		      buf_append_str(&b, ",\"actor\":") == 0 && buf_append_json_str(&b, le->actor) == 0 &&
		      buf_append_str(&b, ",\"reason\":") == 0 && buf_append_json_str(&b, le->reason) == 0 &&
		      buf_append_str(&b, "}") == 0);
		emitted++;
	}
	pthread_mutex_unlock(&st->mu);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_giveaways_list(roblox_admin_state *st, hw_app_http_resp *resp) {
	hw_app_pg_pool *pg = admin_pg(st);
	if (!pg) return resp_json(resp, 200, "{\"giveaways\":[]}");
	hw_app_pg_result res;
	if (admin_pg_exec(pg,
	                  "SELECT g.id::text, g.title, g.reward_type, g.reward_amount::text, g.reward_item_name,"
	                  " g.status, COALESCE(g.winner_username,''), g.require_discord_guild,"
	                  " COALESCE(EXTRACT(EPOCH FROM g.ends_at)::bigint,0)::text,"
	                  " (SELECT COUNT(*)::text FROM roblox_giveaway_entries e WHERE e.giveaway_id = g.id)"
	                  " FROM roblox_giveaways g ORDER BY g.id DESC LIMIT 50",
	                  0, NULL, &res) != 0) {
		admin_pg_free(&res);
		return resp_err(resp, 503, "giveaways unavailable");
	}
	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"giveaways\":[") == 0;
	for (size_t i = 0; i < res.row_count && ok; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		ok = (buf_append_str(&b, "{\"id\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 0)) == 0 &&
		      buf_append_str(&b, ",\"title\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 1)) == 0 &&
		      buf_append_str(&b, ",\"rewardType\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 2)) == 0 &&
		      buf_append_str(&b, ",\"rewardAmount\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 3)) == 0 &&
		      buf_append_str(&b, ",\"rewardItemName\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 4)) == 0 &&
		      buf_append_str(&b, ",\"status\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 5)) == 0 &&
		      buf_append_str(&b, ",\"winnerUsername\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 6)) == 0 &&
		      buf_append_str(&b, ",\"requireDiscordGuild\":") == 0 &&
		      buf_append_str(&b, pg_col_bool(&res, i, 7) ? "true" : "false") == 0 &&
		      buf_append_str(&b, ",\"endsAt\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 8)) == 0 &&
		      buf_append_str(&b, ",\"entryCount\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 9)) == 0 &&
		      buf_append_str(&b, "}") == 0);
	}
	admin_pg_free(&res);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_vip_servers_list(roblox_admin_state *st, hw_app_http_resp *resp) {
	hw_app_pg_pool *pg = admin_pg(st);
	if (!pg) return resp_json(resp, 200, "{\"servers\":[]}");
	hw_app_pg_result res;
	if (admin_pg_exec(pg,
	                  "SELECT s.id::text, s.place_id::text, s.owner_id::text,"
	                  " COALESCE((SELECT a.account_name FROM roblox_accounts a WHERE a.account_id = s.owner_id),''),"
	                  " s.name, s.active, s.friends_allowed, s.subscription_price::text,"
	                  " COALESCE(EXTRACT(EPOCH FROM s.expiration_at)::bigint,0)::text"
	                  " FROM roblox_vip_servers s ORDER BY s.id DESC LIMIT 100",
	                  0, NULL, &res) != 0) {
		admin_pg_free(&res);
		return resp_err(resp, 503, "vip servers unavailable");
	}
	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"servers\":[") == 0;
	for (size_t i = 0; i < res.row_count && ok; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		ok = (buf_append_str(&b, "{\"id\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 0)) == 0 &&
		      buf_append_str(&b, ",\"placeId\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 1)) == 0 &&
		      buf_append_str(&b, ",\"ownerId\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 2)) == 0 &&
		      buf_append_str(&b, ",\"ownerName\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 3)) == 0 &&
		      buf_append_str(&b, ",\"name\":") == 0 && buf_append_json_str(&b, pg_col_str(&res, i, 4)) == 0 &&
		      buf_append_str(&b, ",\"active\":") == 0 &&
		      buf_append_str(&b, pg_col_bool(&res, i, 5) ? "true" : "false") == 0 &&
		      buf_append_str(&b, ",\"friendsAllowed\":") == 0 &&
		      buf_append_str(&b, pg_col_bool(&res, i, 6) ? "true" : "false") == 0 &&
		      buf_append_str(&b, ",\"subscriptionPrice\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 7)) == 0 &&
		      buf_append_str(&b, ",\"expirationAt\":") == 0 && buf_append_i64(&b, pg_col_i64(&res, i, 8)) == 0 &&
		      buf_append_str(&b, "}") == 0);
	}
	admin_pg_free(&res);
	ok = ok && buf_append_str(&b, "]}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_site_get(roblox_admin_state *st, hw_app_http_resp *resp) {
	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	int ok = append_site_json(&b, &st->site) == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_site_banner(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                              hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	char text[256];
	char level[16];
	char reason[256];
	json_get_str(body, req->body_len, "text", text, sizeof(text));
	if (!json_get_str(body, req->body_len, "level", level, sizeof(level))) {
		copy_str(level, sizeof(level), "info");
	}
	json_get_str(body, req->body_len, "reason", reason, sizeof(reason));
	trim_inplace(text);
	trim_inplace(level);
	trim_inplace(reason);

	if (strcmp(level, "none") != 0 && strcmp(level, "info") != 0 && strcmp(level, "warning") != 0 &&
	    strcmp(level, "critical") != 0) {
		return resp_err(resp, 400, "level must be none, info, warning, or critical");
	}
	if (strcmp(level, "none") != 0 && !text[0]) {
		return resp_err(resp, 400, "banner text required for active level");
	}

	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	copy_str(st->site.banner_text, sizeof(st->site.banner_text), strcmp(level, "none") == 0 ? "" : text);
	copy_str(st->site.banner_level, sizeof(st->site.banner_level), level);
	st->site.updated_at = now_sec(st);
	copy_str(st->site.updated_by, sizeof(st->site.updated_by), auth->actor);
	audit_record_locked(st, auth->actor, "site.banner", "site:banner", reason[0] ? reason : "banner updated",
	                    req->client_ip, level);
	int ok = append_site_json(&b, &st->site) == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_site_flags(roblox_admin_state *st, const admin_auth_ctx *auth, const hw_app_http_req *req,
                             hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_ADMIN_MAX_BODY) {
		return resp_err(resp, 400, "invalid request body");
	}
	const char *body = (const char *)req->body;
	int signups = 0;
	int uploads = 0;
	int market = 0;
	int play = 0;
	int has_signups = json_get_bool(body, req->body_len, "signups_enabled", &signups);
	int has_uploads = json_get_bool(body, req->body_len, "uploads_enabled", &uploads);
	int has_market = json_get_bool(body, req->body_len, "market_enabled", &market);
	int has_play = json_get_bool(body, req->body_len, "play_enabled", &play);
	if (!has_signups && !has_uploads && !has_market && !has_play) {
		return resp_err(resp, 400, "no kill-switch flags supplied");
	}
	char reason[256];
	json_get_str(body, req->body_len, "reason", reason, sizeof(reason));
	trim_inplace(reason);

	hw_buf b;
	hw_buf_init(&b);
	pthread_mutex_lock(&st->mu);
	if (has_signups) st->site.signups_enabled = signups;
	if (has_uploads) st->site.uploads_enabled = uploads;
	if (has_market) st->site.market_enabled = market;
	if (has_play) st->site.play_enabled = play;
	st->site.updated_at = now_sec(st);
	copy_str(st->site.updated_by, sizeof(st->site.updated_by), auth->actor);
	char detail[192];
	snprintf(detail, sizeof(detail), "signups=%d uploads=%d market=%d play=%d", st->site.signups_enabled,
	         st->site.uploads_enabled, st->site.market_enabled, st->site.play_enabled);
	audit_record_locked(st, auth->actor, "site.flags", "site:flags", reason[0] ? reason : "flags updated",
	                    req->client_ip, detail);
	int ok = append_site_json(&b, &st->site) == 0;
	pthread_mutex_unlock(&st->mu);
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_audit_get(roblox_admin_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char lim_s[16];
	char action_filter[48];
	char actor_filter[64];
	int limit = 100;
	if (query_get_param(req->query, "limit", lim_s, sizeof(lim_s))) {
		int64_t v = 0;
		if (parse_i64_strict(lim_s, &v) && v <= (int64_t)HW_ROBLOX_ADMIN_AUDIT_RING_CAP) limit = (int)v;
	}
	query_get_param(req->query, "action", action_filter, sizeof(action_filter));
	query_get_param(req->query, "actor", actor_filter, sizeof(actor_filter));
	trim_inplace(action_filter);
	trim_inplace(actor_filter);

	hw_buf b;
	hw_buf_init(&b);
	int ok = buf_append_str(&b, "{\"entries\":[") == 0;
	int emitted = 0;
	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < st->audit_count && ok && emitted < limit; i++) {
		size_t idx = (st->audit_head + HW_ROBLOX_ADMIN_AUDIT_RING_CAP - 1 - i) % HW_ROBLOX_ADMIN_AUDIT_RING_CAP;
		const admin_audit_entry *e = &st->audit[idx];
		if (action_filter[0] && !str_contains_ci(e->action, action_filter)) continue;
		if (actor_filter[0] && !str_contains_ci(e->actor, actor_filter)) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			ok = 0;
			break;
		}
		ok = (buf_append_str(&b, "{\"seq\":") == 0 && buf_append_u64(&b, e->seq) == 0 &&
		      buf_append_str(&b, ",\"ts\":") == 0 && buf_append_i64(&b, e->ts) == 0 &&
		      buf_append_str(&b, ",\"actor\":") == 0 && buf_append_json_str(&b, e->actor) == 0 &&
		      buf_append_str(&b, ",\"action\":") == 0 && buf_append_json_str(&b, e->action) == 0 &&
		      buf_append_str(&b, ",\"target\":") == 0 && buf_append_json_str(&b, e->target) == 0 &&
		      buf_append_str(&b, ",\"reason\":") == 0 && buf_append_json_str(&b, e->reason) == 0 &&
		      buf_append_str(&b, ",\"ip\":") == 0 && buf_append_json_str(&b, e->ip) == 0 &&
		      buf_append_str(&b, ",\"detail\":") == 0 && buf_append_json_str(&b, e->detail) == 0 &&
		      buf_append_str(&b, "}") == 0);
		emitted++;
	}
	pthread_mutex_unlock(&st->mu);
	ok = ok && buf_append_str(&b, "],\"immutable\":true}") == 0;
	if (!ok) {
		hw_buf_free(&b);
		return resp_err(resp, 500, "out of memory");
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Module lifecycle & dispatcher ------------------------------------------------------------

static void parse_module_arg(roblox_admin_state *st, const char *arg) {
	if (!arg || !arg[0]) return;
	const char *p = arg;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ',' || *p == ';')) {
			p++;
		}
		if (!*p) break;
		const char *start = p;
		while (*p && !isspace((unsigned char)*p) && *p != ',' && *p != ';') {
			p++;
		}
		size_t tok_len = (size_t)(p - start);
		if (tok_len > 12 && strncmp(start, "admin_token=", 12) == 0) {
			size_t vlen = tok_len - 12;
			if (vlen >= sizeof(st->admin_token)) vlen = sizeof(st->admin_token) - 1;
			memcpy(st->admin_token, start + 12, vlen);
			st->admin_token[vlen] = '\0';
		} else if (tok_len > 11 && strncmp(start, "audit_path=", 11) == 0) {
			size_t vlen = tok_len - 11;
			if (vlen >= sizeof(st->audit_path)) vlen = sizeof(st->audit_path) - 1;
			memcpy(st->audit_path, start + 11, vlen);
			st->audit_path[vlen] = '\0';
		}
	}
}

static void *roblox_admin_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	roblox_admin_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->mu, NULL);
	st->host = host;

	const char *env_tok = getenv("HOLYWISP_ROBLOX_ADMIN_TOKEN");
	if (env_tok && env_tok[0]) copy_str(st->admin_token, sizeof(st->admin_token), env_tok);
	const char *env_audit = getenv("HOLYWISP_ROBLOX_ADMIN_AUDIT");
	if (env_audit && env_audit[0]) copy_str(st->audit_path, sizeof(st->audit_path), env_audit);
	if (host && host->arg) parse_module_arg(st, host->arg);

	if (!host || !host->pg) {
		seed_initial_state(st);
	} else {
		init_site_defaults(st);
	}
	return st;
}

static void roblox_admin_destroy(void *state) {
	roblox_admin_state *st = state;
	if (!st) return;
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static int parse_id_action_path(const char *sub, const char *prefix, int64_t *id_out, char *action_out,
                                size_t action_cap) {
	size_t plen = strlen(prefix);
	if (strncmp(sub, prefix, plen) != 0) return 0;
	const char *rest = sub + plen;
	const char *slash = strchr(rest, '/');
	char id_buf[32];
	size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
	if (id_len == 0 || id_len >= sizeof(id_buf)) return 0;
	memcpy(id_buf, rest, id_len);
	id_buf[id_len] = '\0';
	if (!parse_i64_strict(id_buf, id_out)) return 0;
	if (action_out && action_cap > 0) {
		if (slash) {
			size_t alen = strlen(slash + 1);
			if (alen >= action_cap) return 0;
			memcpy(action_out, slash + 1, alen + 1);
		} else {
			action_out[0] = '\0';
		}
	}
	return 1;
}

static int parse_room_action_path(const char *sub, char *room_out, size_t room_cap, char *action_out,
                                  size_t action_cap) {
	static const char PREFIX[] = "/rooms/";
	size_t plen = sizeof(PREFIX) - 1;
	if (strncmp(sub, PREFIX, plen) != 0) return 0;
	const char *rest = sub + plen;
	const char *slash = strchr(rest, '/');
	if (!slash) return 0;
	size_t rlen = (size_t)(slash - rest);
	if (rlen == 0 || rlen >= room_cap) return 0;
	for (size_t i = 0; i < rlen; i++) {
		unsigned char c = (unsigned char)rest[i];
		if (c < 0x20u || c == 0x7fu || c == '\\') return 0;
	}
	if (strstr(rest, "..") != NULL && (size_t)(strstr(rest, "..") - rest) < rlen) return 0;
	memcpy(room_out, rest, rlen);
	room_out[rlen] = '\0';
	size_t alen = strlen(slash + 1);
	if (alen >= action_cap) return 0;
	memcpy(action_out, slash + 1, alen + 1);
	return 1;
}

static int roblox_admin_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	roblox_admin_state *st = state;
	if (!st || !req || !req->path || !req->method) return 0;

	static const char MOUNT[] = "/roblox/admin";
	size_t mlen = sizeof(MOUNT) - 1;
	if (strncmp(req->path, MOUNT, mlen) != 0) return 0;
	if (req->path[mlen] != '\0' && req->path[mlen] != '/') return 0;
	const char *sub = req->path + mlen;

	int is_get = strcmp(req->method, "GET") == 0;
	int is_post = strcmp(req->method, "POST") == 0;
	int is_mutation = (is_post || strcmp(req->method, "PUT") == 0 || strcmp(req->method, "PATCH") == 0 ||
	                   strcmp(req->method, "DELETE") == 0);

	// Public read-only site banner & kill-switch state.
	if (strcmp(sub, "/site-status") == 0) {
		if (!is_get) {
			resp_err(resp, 405, "method not allowed");
			return 1;
		}
		handle_site_get(st, resp);
		return 1;
	}

	// Immutable audit log strictly rejects PUT/PATCH/DELETE even for admins.
	if (strncmp(sub, "/audit", 6) == 0 && (sub[6] == '\0' || sub[6] == '/')) {
		admin_auth_ctx auth;
		if (!check_admin_auth(st, req, &auth, resp)) return 1;
		if (!is_get) {
			resp_err(resp, 405, "audit log is immutable and append-only");
			return 1;
		}
		handle_audit_get(st, req, resp);
		return 1;
	}

	// All other routes require strict admin RBAC.
	admin_auth_ctx auth;
	if (!check_admin_auth(st, req, &auth, resp)) return 1;

	// Every mutation requires Same-Origin / CSRF verification.
	if (is_mutation && !check_csrf_same_origin(req, &auth, resp)) return 1;

	if (strcmp(sub, "/me") == 0 && is_get) {
		handle_me(st, &auth, resp);
		return 1;
	}
	if (strcmp(sub, "/overview") == 0 && is_get) {
		handle_overview(st, resp);
		return 1;
	}
	if (strcmp(sub, "/users") == 0 && is_get) {
		handle_users_search(st, req, resp);
		return 1;
	}

	int64_t id = 0;
	char action[32];
	if (parse_id_action_path(sub, "/users/", &id, action, sizeof(action))) {
		if (action[0] == '\0' && is_get) {
			handle_user_detail(st, id, resp);
			return 1;
		}
		if (strcmp(action, "moderate") == 0 && is_post) {
			handle_user_moderate(st, &auth, req, id, resp);
			return 1;
		}
		resp_err(resp, 405, "method not allowed");
		return 1;
	}

	if (strcmp(sub, "/assets") == 0 && is_get) {
		handle_assets_list(st, req, resp);
		return 1;
	}
	if (parse_id_action_path(sub, "/assets/", &id, action, sizeof(action))) {
		if (strcmp(action, "review") == 0 && is_post) {
			handle_asset_review(st, &auth, req, id, resp);
			return 1;
		}
		resp_err(resp, 405, "method not allowed");
		return 1;
	}

	if (strcmp(sub, "/rooms") == 0 && is_get) {
		handle_rooms_list(st, resp);
		return 1;
	}
	char room_id[64];
	if (parse_room_action_path(sub, room_id, sizeof(room_id), action, sizeof(action))) {
		if (strcmp(action, "kick") == 0 && is_post) {
			handle_room_kick(st, &auth, req, room_id, resp);
			return 1;
		}
		if (strcmp(action, "shutdown") == 0 && is_post) {
			handle_room_shutdown(st, &auth, req, room_id, resp);
			return 1;
		}
		resp_err(resp, 405, "method not allowed");
		return 1;
	}

	if (strcmp(sub, "/economy/adjust") == 0 && is_post) {
		handle_economy_adjust(st, &auth, req, resp);
		return 1;
	}
	if (strcmp(sub, "/economy/ledger") == 0 && is_get) {
		handle_economy_ledger(st, req, resp);
		return 1;
	}
	if (strcmp(sub, "/giveaways") == 0 && is_get) {
		handle_giveaways_list(st, resp);
		return 1;
	}
	if (strcmp(sub, "/vip-servers") == 0 && is_get) {
		handle_vip_servers_list(st, resp);
		return 1;
	}

	if (strcmp(sub, "/site") == 0 && is_get) {
		handle_site_get(st, resp);
		return 1;
	}
	if (strcmp(sub, "/site/banner") == 0 && is_post) {
		handle_site_banner(st, &auth, req, resp);
		return 1;
	}
	if (strcmp(sub, "/site/flags") == 0 && is_post) {
		handle_site_flags(st, &auth, req, resp);
		return 1;
	}

	resp_err(resp, 404, "admin route not found");
	return 1;
}

void hw_roblox_admin_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_session_lookup = fn;
}

void hw_roblox_admin_set_room_hooks(void *state, hw_roblox_admin_room_kick_fn kick_fn,
                                    hw_roblox_admin_room_shutdown_fn shutdown_fn, void *ud) {
	roblox_admin_state *st = state;
	if (!st) return;
	pthread_mutex_lock(&st->mu);
	st->room_kick_fn = kick_fn;
	st->room_shutdown_fn = shutdown_fn;
	st->room_hook_ud = ud;
	pthread_mutex_unlock(&st->mu);
}

void hw_roblox_admin_set_token(void *state, const char *token) {
	roblox_admin_state *st = state;
	if (!st) return;
	pthread_mutex_lock(&st->mu);
	copy_str(st->admin_token, sizeof(st->admin_token), token);
	pthread_mutex_unlock(&st->mu);
}

void hw_roblox_admin_set_audit_path(void *state, const char *path) {
	roblox_admin_state *st = state;
	if (!st) return;
	pthread_mutex_lock(&st->mu);
	copy_str(st->audit_path, sizeof(st->audit_path), path);
	pthread_mutex_unlock(&st->mu);
}

static const hw_app_module ROBLOX_ADMIN_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_admin",
    .default_mounts = {"/roblox/admin"},
    .default_mount_count = 1,
    .init = roblox_admin_init,
    .on_http = roblox_admin_on_http,
    .destroy = roblox_admin_destroy,
};

const hw_app_module *hw_app_roblox_admin_v1(void) {
	return &ROBLOX_ADMIN_MOD;
}
