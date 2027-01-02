/*
 * apps/roblox_accounts.c - Native C11 Roblox account session module (`use roblox_accounts;`).
 *
 * Implements HW_APP_ABI_VERSION 1 (include/holywisp/app.h):
 * - Server-side Postgres sessions (`roblox_accounts`, `roblox_sessions`, `roblox_audit_log`)
 *   via the shared `host->pg` pool with parameterized queries and atomic token rotation.
 * - Operator-supplied `.ROBLOSECURITY` loaded from disk (never accepted from browsers, never
 *   stored in Postgres, never logged, wiped on teardown).
 * - Protected by `estrogen_gate`: `/roblox/account/` is absent from the exempt list in
 *   `src/apps/estrogen_gate.c:164-178`, so registering `use estrogen_gate;` before
 *   `use roblox_accounts;` gates login, profile reads, refresh, and logout.
 * - Per-IP and per-account rate limits, progressive lockout on failed logins, constant-time
 *   HMAC-SHA256 credential verification, and full audit logging.
 */
#include "roblox_accounts.h"

#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/pem.h>
#endif

#define RA_MAX_RL_SLOTS          2048
#define RA_RL_WINDOW_SEC         60
#define RA_RL_MAX_BURST          20
#define RA_LOCKOUT_THRESHOLD     5
#define RA_LOCKOUT_BASE_SEC      300
#define RA_LOCKOUT_MAX_SEC       3600
#define RA_MAX_COOKIE_BYTES      4096
#define RA_MAX_CURL_RESP         (256u * 1024u)
#define RA_SCHEMA_VERSION        8
#define RA_TOKEN_BYTES           32
#define RA_SESSION_ID_BYTES      16
#define RA_SALT_BYTES            16
#define RA_MIN_CRED_LEN          8
#define RA_PRESENCE_TTL_SEC      120
#define RA_MAX_PRESENCE_IDS      50
#define RA_MAX_OUTFITS           50
#define RA_MAX_CHAT_WS           256
#define RA_MAX_WS_TICKETS        256
#define RA_WS_TICKET_BYTES       16
#define RA_WS_TICKET_TTL_SEC     60
#define RA_MAX_QUICK_SLOTS       256
#define RA_QUICK_CODE_LEN        6
#define RA_QUICK_KEY_BYTES       16
#define RA_QUICK_TTL_SEC         300
#define RA_MAX_OTP_SLOTS         256
#define RA_OTP_CODE_LEN          6
#define RA_OTP_TOKEN_BYTES       16
#define RA_OTP_TTL_SEC           300
#define RA_OTP_MAX_ATTEMPTS      5
#define RA_FRACITAL_CLIENT_ID    "roblox-in-net"
#define RA_MAX_THUMB_DATA_URL    160000u
#define RA_MAX_AVATAR_BODY_BYTES (192u * 1024u)

#define RA_CURLOPT_URL            10002
#define RA_CURLOPT_WRITEFUNCTION  20011
#define RA_CURLOPT_WRITEDATA      10001
#define RA_CURLOPT_HTTPHEADER     10023
#define RA_CURLOPT_FOLLOWLOCATION 52
#define RA_CURLOPT_TIMEOUT        13
#define RA_CURLOPT_SSL_VERIFYPEER 64
#define RA_CURLOPT_SSL_VERIFYHOST 81
#define RA_CURLOPT_POST           47
#define RA_CURLOPT_POSTFIELDS     10015
#define RA_CURLOPT_POSTFIELDSIZE  60
#define RA_CURLOPT_READFUNCTION   20012
#define RA_CURLOPT_READDATA       10009
#define RA_CURLOPT_UPLOAD         46
#define RA_CURLOPT_USE_SSL        119
#define RA_CURLOPT_USERNAME       10173
#define RA_CURLOPT_PASSWORD       10174
#define RA_CURLOPT_MAIL_FROM      10186
#define RA_CURLOPT_MAIL_RCPT      10187
#define RA_CURLUSESSL_ALL         3L
#define RA_CURLINFO_RESPONSE_CODE 0x200002

typedef struct ra_rl_slot {
	char key[128];
	int64_t burst_window_start;
	int burst_count;
	int64_t fail_window_start;
	int fail_count;
	int lockout_strikes;
	int64_t locked_until;
	int64_t last_seen;
} ra_rl_slot;

typedef struct ra_chat_ws_sub {
	hw_app_ws_conn *conn;
	int64_t account_id;
	int64_t conversation_id; // 0 = all conversations the user participates in
} ra_chat_ws_sub;

typedef struct ra_ws_ticket {
	char ticket[RA_WS_TICKET_BYTES * 2 + 1];
	int64_t account_id;
	int64_t expires_at;
} ra_ws_ticket;

typedef enum ra_quick_status {
	RA_QUICK_EMPTY = 0,
	RA_QUICK_CREATED = 1,
	RA_QUICK_VALIDATED = 2,
	RA_QUICK_CANCELLED = 3,
} ra_quick_status;

typedef struct ra_quick_slot {
	char code[RA_QUICK_CODE_LEN + 1];
	char private_key[RA_QUICK_KEY_BYTES * 2 + 1];
	ra_quick_status status;
	int64_t created_at;
	int64_t expires_at;
	int64_t account_id;
	char username[64];
	char display_name[64];
	char avatar_url[512];
	int is_admin;
} ra_quick_slot;

typedef struct ra_otp_slot {
	char token[RA_OTP_TOKEN_BYTES * 2 + 1];
	char code[RA_OTP_CODE_LEN + 1];
	int active;
	int attempts;
	int64_t created_at;
	int64_t expires_at;
	int64_t account_id;
	char username[64];
	char display_name[64];
	char avatar_url[512];
	int is_admin;
} ra_otp_slot;

typedef struct ra_state {
	hw_app_pg_pool *pg;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;

	uint8_t cred_pepper[HW_SHA256_LEN];
	int session_ttl_s;

	pthread_mutex_t cookie_mu;
	char cookie_path[512];
	char roblosecurity[RA_MAX_COOKIE_BYTES];
	size_t roblosecurity_len;

	pthread_mutex_t rl_mu;
	ra_rl_slot rl_slots[RA_MAX_RL_SLOTS];

	pthread_mutex_t chat_ws_mu;
	ra_chat_ws_sub chat_ws[RA_MAX_CHAT_WS];
	ra_ws_ticket ws_tickets[RA_MAX_WS_TICKETS];

	pthread_mutex_t quick_mu;
	ra_quick_slot quick_slots[RA_MAX_QUICK_SLOTS];

	pthread_mutex_t otp_mu;
	ra_otp_slot otp_slots[RA_MAX_OTP_SLOTS];

	hw_roblox_fetch_profile_fn fetch_fn;
	void *fetch_ud;
} ra_state;

// ---- Low-level crypto / string / encoding helpers ---------------------------------------------

static void ra_secure_zero(void *ptr, size_t len) {
	if (!ptr || len == 0) return;
	volatile uint8_t *p = (volatile uint8_t *)ptr;
	for (size_t i = 0; i < len; i++) p[i] = 0;
}

static int64_t ra_now_sec(const ra_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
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
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_cap) {
	if (!hex || !out || (hex_len % 2) != 0 || (hex_len / 2) > out_cap) return -1;
	for (size_t i = 0; i < hex_len / 2; i++) {
		int hi = hex_nibble(hex[i * 2]);
		int lo = hex_nibble(hex[i * 2 + 1]);
		if (hi < 0 || lo < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return 0;
}

static void sha256_hex(const void *data, size_t len, char out65[65]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	hex_encode_lower(digest, HW_SHA256_LEN, out65);
}

static void compute_ua_hash16(const char *ua, char out17[17]) {
	uint8_t digest[HW_SHA256_LEN];
	const char *u = ua ? ua : "";
	hw_sha256(u, strlen(u), digest);
	hex_encode_lower(digest, 8, out17);
}

static int ci_contains_mem(const char *hay, size_t hay_len, const char *needle) {
	if (!hay || !needle) return 0;
	size_t nlen = strlen(needle);
	if (nlen == 0 || nlen > hay_len) return 0;
	for (size_t i = 0; i + nlen <= hay_len; i++) {
		size_t j = 0;
		while (j < nlen && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
		if (j == nlen) return 1;
	}
	return 0;
}

static int parse_positive_i64(const char *s, int64_t *out) {
	if (!s || !s[0] || !out) return 0;
	if (!isdigit((unsigned char)s[0])) return 0;
	errno = 0;
	char *eptr = NULL;
	long long v = strtoll(s, &eptr, 10);
	if (eptr == s || *eptr != '\0' || errno == ERANGE || v <= 0) return 0;
	*out = (int64_t)v;
	return 1;
}

static int valid_account_name(const char *s) {
	if (!s || !s[0]) return 0;
	size_t len = strlen(s);
	if (len > 64) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '_' && c != '-' && c != '.') return 0;
	}
	return 1;
}

static int ra_valid_email(const char *s) {
	if (!s || !s[0]) return 0;
	size_t len = strlen(s);
	if (len < 6 || len > 254) return 0;
	const char *at = strchr(s, '@');
	if (!at || at == s || strchr(at + 1, '@') != NULL) return 0;
	size_t local_len = (size_t)(at - s);
	if (local_len == 0 || local_len > 64) return 0;
	for (size_t i = 0; i < local_len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '.' && c != '_' && c != '%' && c != '+' && c != '-') return 0;
	}
	const char *dom = at + 1;
	size_t dom_len = strlen(dom);
	if (dom_len < 4 || dom[0] == '.' || dom[dom_len - 1] == '.') return 0;
	const char *last_dot = NULL;
	for (size_t i = 0; i < dom_len; i++) {
		unsigned char c = (unsigned char)dom[i];
		if (c == '.') {
			if (i > 0 && dom[i - 1] == '.') return 0;
			last_dot = dom + i;
		} else if (!isalnum(c) && c != '-') {
			return 0;
		}
	}
	if (!last_dot) return 0;
	size_t tld_len = strlen(last_dot + 1);
	if (tld_len < 2) return 0;
	for (size_t i = 0; i < tld_len; i++) {
		if (!isalpha((unsigned char)last_dot[1 + i])) return 0;
	}
	return 1;
}

// Roblox signup/claim username rules: 3-20 chars, letters/numbers/_, no leading/trailing _, at most one _.
static int validate_signup_username(const char *s, const char **out_msg) {
	if (!s || !s[0]) {
		if (out_msg) *out_msg = "Must be 3 to 20 characters long.";
		return 0;
	}
	size_t len = strlen(s);
	if (len < 3 || len > 20) {
		if (out_msg) *out_msg = "Must be 3 to 20 characters long.";
		return 0;
	}
	if (s[0] == '_' || s[len - 1] == '_') {
		if (out_msg) *out_msg = "Cannot start or end with _";
		return 0;
	}
	int underscores = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '_') {
			underscores++;
			if (underscores > 1) {
				if (out_msg) *out_msg = "Can have at most one _";
				return 0;
			}
		} else if (!isalnum(c)) {
			if (out_msg) *out_msg = "Only contains letters, numbers, and _";
			return 0;
		}
	}
	return 1;
}

// Roblox signup/claim password rules: >=8 chars, not equal to username, not trivially weak.
static int validate_signup_password(const char *username, const char *pw, const char **out_msg) {
	if (!pw) {
		if (out_msg) *out_msg = "Must be at least 8 characters.";
		return 0;
	}
	size_t len = strlen(pw);
	if (len < RA_MIN_CRED_LEN) {
		if (out_msg) *out_msg = "Must be at least 8 characters.";
		return 0;
	}
	if (username && username[0] && strcasecmp(username, pw) == 0) {
		if (out_msg) *out_msg = "Password cannot be the same as your username.";
		return 0;
	}
	int all_same = 1;
	for (size_t i = 1; i < len; i++) {
		if (pw[i] != pw[0]) {
			all_same = 0;
			break;
		}
	}
	static const char *const k_weak[] = {
	    "password", "password1", "12345678", "123456789", "1234567890", "qwertyui", "roblox123", "abcdefgh",
	};
	if (all_same) {
		if (out_msg) *out_msg = "Please create a more complex password.";
		return 0;
	}
	for (size_t i = 0; i < sizeof(k_weak) / sizeof(k_weak[0]); i++) {
		if (strcasecmp(pw, k_weak[i]) == 0) {
			if (out_msg) *out_msg = "Please create a more complex password.";
			return 0;
		}
	}
	return 1;
}

// Compute credential digest: HMAC-SHA256(pepper, salt_hex ":" credential).
static void compute_cred_hash(const uint8_t pepper[HW_SHA256_LEN], const char *salt_hex, const char *credential,
                              size_t cred_len, uint8_t out32[HW_SHA256_LEN]) {
	hw_buf msg;
	hw_buf_init(&msg);
	if (hw_buf_append(&msg, salt_hex, strlen(salt_hex)) == 0 && hw_buf_append(&msg, ":", 1) == 0 &&
	    hw_buf_append(&msg, credential, cred_len) == 0) {
		hw_hmac_sha256(pepper, HW_SHA256_LEN, hw_buf_head(&msg), hw_buf_avail(&msg), out32);
	} else {
		memset(out32, 0, HW_SHA256_LEN);
	}
	if (msg.data) ra_secure_zero(msg.data, msg.cap);
	hw_buf_free(&msg);
}

// ---- HTTP request / response / JSON helpers ---------------------------------------------------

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

static const char *req_client_ip(const hw_app_http_req *req) {
	if (req && req->client_ip && req->client_ip[0]) return req->client_ip;
	return "unknown";
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line) return;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static int extract_cookie(const hw_app_http_req *req, const char *name, char *out, size_t out_cap) {
	const char *cookie = req_hdr(req, "Cookie");
	if (!cookie || !name || !out || out_cap == 0) return 0;
	size_t nlen = strlen(name);
	const char *p = cookie;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			p += nlen + 1;
			while (*p == ' ' || *p == '\t') p++;
			const char *end = strchr(p, ';');
			size_t len = end ? (size_t)(end - p) : strlen(p);
			while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
			if (len >= 2 && p[0] == '"' && p[len - 1] == '"') {
				p++;
				len -= 2;
			}
			if (len > 0 && len < out_cap) {
				memcpy(out, p, len);
				out[len] = '\0';
				return 1;
			}
			return 0;
		}
		const char *semi = strchr(p, ';');
		if (!semi) break;
		p = semi + 1;
	}
	return 0;
}

static int extract_session_token(const hw_app_http_req *req, char out[128]) {
	if (extract_cookie(req, HW_ROBLOX_SESSION_COOKIE, out, 128)) return 1;
	const char *auth = req_hdr(req, "Authorization");
	if (auth && strncasecmp(auth, "Bearer ", 7) == 0) {
		const char *tok = auth + 7;
		while (*tok == ' ') tok++;
		size_t len = strlen(tok);
		while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
		if (len > 0 && len < 128) {
			memcpy(out, tok, len);
			out[len] = '\0';
			return 1;
		}
	}
	return 0;
}

static int req_contains_roblosecurity(const hw_app_http_req *req) {
	if (!req) return 0;
	if (req->body && req->body_len > 0 && ci_contains_mem((const char *)req->body, req->body_len, "roblosecurity")) {
		return 1;
	}
	if (req->query && ci_contains_mem(req->query, strlen(req->query), "roblosecurity")) return 1;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *n = req->headers[i].name;
		const char *v = req->headers[i].value;
		if (n && ci_contains_mem(n, strlen(n), "roblosecurity")) return 1;
		if (v && ci_contains_mem(v, strlen(v), "roblosecurity")) return 1;
	}
	return 0;
}

static int json_append_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (!s) s = "";
	if (hw_buf_append(b, "\"", 1) != 0) return -1;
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
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else {
			char u[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, u, 6) != 0) return -1;
		}
	}
	return hw_buf_append(b, "\"", 1);
}

// Scan JSON text for object key `"key":`, skipping string values so keys inside string payloads cannot spoof fields.
static const char *json_find_value(const char *body, const char *key) {
	if (!body || !key || !key[0]) return NULL;
	size_t klen = strlen(key);
	const char *p = body;
	while (*p) {
		if (*p != '"') {
			p++;
			continue;
		}
		p++; // opening quote
		const char *sstart = p;
		int has_esc = 0;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) {
				has_esc = 1;
				p += 2;
				continue;
			}
			p++;
		}
		if (*p != '"') return NULL;
		size_t slen = (size_t)(p - sstart);
		p++; // closing quote
		const char *q = p;
		while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
		if (*q == ':' && !has_esc && slen == klen && memcmp(sstart, key, klen) == 0) {
			q++;
			while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
			return q;
		}
	}
	return NULL;
}

static int json_get_str(const char *body, const char *key, char *out, size_t cap) {
	if (!body || !key || !out || cap == 0) return -1;
	const char *p = json_find_value(body, key);
	if (!p || *p != '"') return -1;
	p++;
	size_t n = 0;
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			if (!*p) return -1;
			char c = *p++;
			switch (c) {
			case '"':
			case '\\':
			case '/':
				if (n + 1 >= cap) return -1;
				out[n++] = c;
				break;
			case 'b':
				if (n + 1 >= cap) return -1;
				out[n++] = '\b';
				break;
			case 'f':
				if (n + 1 >= cap) return -1;
				out[n++] = '\f';
				break;
			case 'n':
				if (n + 1 >= cap) return -1;
				out[n++] = '\n';
				break;
			case 'r':
				if (n + 1 >= cap) return -1;
				out[n++] = '\r';
				break;
			case 't':
				if (n + 1 >= cap) return -1;
				out[n++] = '\t';
				break;
			case 'u': {
				int d0 = hex_nibble(p[0]);
				int d1 = p[0] ? hex_nibble(p[1]) : -1;
				int d2 = (p[0] && p[1]) ? hex_nibble(p[2]) : -1;
				int d3 = (p[0] && p[1] && p[2]) ? hex_nibble(p[3]) : -1;
				if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0) return -1;
				p += 4;
				unsigned cp = (unsigned)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
				if (cp == 0) return -1; // reject embedded NUL
				if (cp < 0x80u) {
					if (n + 1 >= cap) return -1;
					out[n++] = (char)cp;
				} else if (cp < 0x800u) {
					if (n + 2 >= cap) return -1;
					out[n++] = (char)(0xC0u | (cp >> 6));
					out[n++] = (char)(0x80u | (cp & 0x3Fu));
				} else {
					if (n + 3 >= cap) return -1;
					out[n++] = (char)(0xE0u | (cp >> 12));
					out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
					out[n++] = (char)(0x80u | (cp & 0x3Fu));
				}
				break;
			}
			default:
				if (n + 1 >= cap) return -1;
				out[n++] = c;
				break;
			}
		} else {
			if (n + 1 >= cap) return -1;
			out[n++] = *p++;
		}
	}
	if (*p != '"') return -1;
	out[n] = '\0';
	return 0;
}

static int json_get_i64(const char *body, const char *key, int64_t *out) {
	if (!body || !key || !out) return -1;
	const char *p = json_find_value(body, key);
	if (!p) return -1;
	errno = 0;
	char *end = NULL;
	long long v = strtoll(p, &end, 10);
	if (end == p || errno == ERANGE) return -1;
	*out = (int64_t)v;
	return 0;
}

static int json_get_bool(const char *body, const char *key, int *out) {
	if (!body || !key || !out) return -1;
	const char *p = json_find_value(body, key);
	if (!p) return -1;
	if (strncmp(p, "true", 4) == 0 && !isalnum((unsigned char)p[4]) && p[4] != '_') {
		*out = 1;
		return 0;
	}
	if (strncmp(p, "false", 5) == 0 && !isalnum((unsigned char)p[5]) && p[5] != '_') {
		*out = 0;
		return 0;
	}
	return -1;
}

// Strict RFC 8259 JSON validator used before persisting raw JSON containers into Postgres.
static const char *ra_json_skip_ws(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return p;
}

static const char *ra_json_scan_str(const char *p) {
	if (*p != '"') return NULL;
	p++;
	while (*p && *p != '"') {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20u) return NULL;
		if (c == '\\') {
			p++;
			switch (*p) {
			case '"':
			case '\\':
			case '/':
			case 'b':
			case 'f':
			case 'n':
			case 'r':
			case 't':
				p++;
				break;
			case 'u':
				p++;
				for (int i = 0; i < 4; i++) {
					if (hex_nibble(p[i]) < 0) return NULL;
				}
				p += 4;
				break;
			default:
				return NULL;
			}
		} else {
			p++;
		}
	}
	return (*p == '"') ? (p + 1) : NULL;
}

static const char *ra_json_scan_value(const char *p, int depth) {
	if (!p || depth > 16) return NULL;
	p = ra_json_skip_ws(p);
	if (*p == '"') return ra_json_scan_str(p);
	if (*p == '{') {
		p = ra_json_skip_ws(p + 1);
		if (*p == '}') return p + 1;
		for (;;) {
			p = ra_json_scan_str(p);
			if (!p) return NULL;
			p = ra_json_skip_ws(p);
			if (*p != ':') return NULL;
			p = ra_json_scan_value(p + 1, depth + 1);
			if (!p) return NULL;
			p = ra_json_skip_ws(p);
			if (*p == '}') return p + 1;
			if (*p != ',') return NULL;
			p = ra_json_skip_ws(p + 1);
		}
	}
	if (*p == '[') {
		p = ra_json_skip_ws(p + 1);
		if (*p == ']') return p + 1;
		for (;;) {
			p = ra_json_scan_value(p, depth + 1);
			if (!p) return NULL;
			p = ra_json_skip_ws(p);
			if (*p == ']') return p + 1;
			if (*p != ',') return NULL;
			p = ra_json_skip_ws(p + 1);
		}
	}
	if (strncmp(p, "true", 4) == 0) return p + 4;
	if (strncmp(p, "false", 5) == 0) return p + 5;
	if (strncmp(p, "null", 4) == 0) return p + 4;
	if (*p == '-' || isdigit((unsigned char)*p)) {
		if (*p == '-') p++;
		if (*p == '0') {
			p++;
		} else if (*p >= '1' && *p <= '9') {
			while (isdigit((unsigned char)*p)) p++;
		} else {
			return NULL;
		}
		if (*p == '.') {
			p++;
			if (!isdigit((unsigned char)*p)) return NULL;
			while (isdigit((unsigned char)*p)) p++;
		}
		if (*p == 'e' || *p == 'E') {
			p++;
			if (*p == '+' || *p == '-') p++;
			if (!isdigit((unsigned char)*p)) return NULL;
			while (isdigit((unsigned char)*p)) p++;
		}
		return p;
	}
	return NULL;
}

static int ra_valid_json_text(const char *s) {
	if (!s || !s[0]) return 0;
	const char *end = ra_json_scan_value(s, 0);
	if (!end) return 0;
	end = ra_json_skip_ws(end);
	return *end == '\0';
}

static int query_get_param(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
			p += klen + 1;
			const char *amp = strchr(p, '&');
			size_t raw_len = amp ? (size_t)(amp - p) : strlen(p);
			if (raw_len == 0) return 0;
			size_t n = 0;
			for (size_t i = 0; i < raw_len; i++) {
				if (n + 1 >= cap) return 0;
				if (p[i] == '+') {
					out[n++] = ' ';
				} else if (p[i] == '%' && i + 2 < raw_len) {
					int hi = hex_nibble(p[i + 1]);
					int lo = hex_nibble(p[i + 2]);
					if (hi < 0 || lo < 0) {
						out[n++] = p[i];
					} else {
						unsigned char ch = (unsigned char)((hi << 4) | lo);
						if (ch == '\0') return 0;
						out[n++] = (char)ch;
						i += 2;
					}
				} else {
					out[n++] = p[i];
				}
			}
			out[n] = '\0';
			return n > 0 ? 1 : 0;
		}
		const char *amp = strchr(p, '&');
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

// ---- Postgres helpers, migrations, and audit log ----------------------------------------------

static void pg_result_free(hw_app_pg_result *res) {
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

static int pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	if (out) memset(out, 0, sizeof(*out));
	if (!pg || !pg->ops || !pg->ops->exec_params || !out) return -1;
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static void ra_audit(ra_state *st, const char *action, const char *outcome, int64_t account_id, const char *session_id,
                     const char *client_ip, const char *detail) {
	const char *act = action ? action : "unknown";
	const char *outc = outcome ? outcome : "error";
	const char *ip = (client_ip && client_ip[0]) ? client_ip : "unknown";
	const char *det = detail ? detail : "";
	const char *sid = (session_id && session_id[0]) ? session_id : "-";

	if (strcmp(outc, "ok") == 0) {
		HW_INFO("roblox_accounts", "audit action=%s outcome=%s account=%" PRId64 " session=%s ip=%s detail=%s", act,
		        outc, account_id, sid, ip, det);
	} else {
		HW_WARN("roblox_accounts", "audit action=%s outcome=%s account=%" PRId64 " session=%s ip=%s detail=%s", act,
		        outc, account_id, sid, ip, det);
	}

	if (!st || !st->pg) return;
	char ts_buf[32];
	char aid_buf[32];
	snprintf(ts_buf, sizeof(ts_buf), "%" PRId64, ra_now_sec(st));
	const char *aid_param = NULL;
	if (account_id > 0) {
		snprintf(aid_buf, sizeof(aid_buf), "%" PRId64, account_id);
		aid_param = aid_buf;
	}
	const char *sid_param = (session_id && session_id[0]) ? session_id : NULL;
	const char *params[7] = {ts_buf, act, outc, aid_param, sid_param, ip, det};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_audit_log (ts, action, outcome, account_id, session_id, client_ip, detail) "
	            "VALUES ($1::bigint, $2, $3, $4::bigint, $5, $6, $7)",
	            7, params, &res) == 0) {
		pg_result_free(&res);
	} else {
		HW_WARN("roblox_accounts", "audit db write failed: %s", res.err);
		pg_result_free(&res);
	}
}

static int ra_db_migrate(ra_state *st, char *err, size_t err_cap) {
	static const char *const k_stmts[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_accounts_schema_migrations ("
	    "version INTEGER PRIMARY KEY,"
	    "applied_at BIGINT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_accounts_meta ("
	    "key TEXT PRIMARY KEY,"
	    "val TEXT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_accounts ("
	    "account_id BIGSERIAL PRIMARY KEY,"
	    "account_name TEXT NOT NULL UNIQUE,"
	    "cred_salt TEXT NOT NULL,"
	    "cred_hash TEXT NOT NULL,"
	    "cookie_path TEXT,"
	    "is_admin BOOLEAN NOT NULL DEFAULT FALSE,"
	    "enabled BOOLEAN NOT NULL DEFAULT TRUE,"
	    "created_at BIGINT NOT NULL,"
	    "updated_at BIGINT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_sessions ("
	    "session_id TEXT PRIMARY KEY,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "username TEXT NOT NULL,"
	    "display_name TEXT NOT NULL,"
	    "avatar_url TEXT NOT NULL,"
	    "roblox_user_id BIGINT NOT NULL,"
	    "token_hash TEXT NOT NULL UNIQUE,"
	    "is_admin BOOLEAN NOT NULL DEFAULT FALSE,"
	    "ua_hash TEXT NOT NULL,"
	    "client_ip TEXT NOT NULL,"
	    "created_at BIGINT NOT NULL,"
	    "last_refreshed_at BIGINT NOT NULL,"
	    "expires_at BIGINT NOT NULL,"
	    "revoked_at BIGINT"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_sessions_account ON roblox_sessions(account_id)",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_sessions_expires ON roblox_sessions(expires_at)",

	    "CREATE TABLE IF NOT EXISTS roblox_audit_log ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "ts BIGINT NOT NULL,"
	    "action TEXT NOT NULL,"
	    "outcome TEXT NOT NULL,"
	    "account_id BIGINT,"
	    "session_id TEXT,"
	    "client_ip TEXT NOT NULL,"
	    "detail TEXT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_audit_log_ts ON roblox_audit_log(ts DESC)",

	    // Migration v2: self-service profile and settings columns on roblox_accounts.
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS display_name TEXT NOT NULL DEFAULT ''",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS bio TEXT NOT NULL DEFAULT ''",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS avatar_url TEXT NOT NULL DEFAULT ''",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS theme TEXT NOT NULL DEFAULT 'light'",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS is_local BOOLEAN NOT NULL DEFAULT FALSE",

	    // Migration v3: social graph (friends, follows) and live presence.
	    "CREATE TABLE IF NOT EXISTS roblox_friendships ("
	    "requester_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "addressee_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "status TEXT NOT NULL CHECK (status IN ('pending', 'accepted', 'declined')),"
	    "created_at BIGINT NOT NULL,"
	    "updated_at BIGINT NOT NULL,"
	    "PRIMARY KEY (requester_id, addressee_id),"
	    "CHECK (requester_id <> addressee_id)"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_friendships_addressee ON roblox_friendships(addressee_id, status)",

	    "CREATE TABLE IF NOT EXISTS roblox_follows ("
	    "follower_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "followee_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "created_at BIGINT NOT NULL,"
	    "PRIMARY KEY (follower_id, followee_id),"
	    "CHECK (follower_id <> followee_id)"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_follows_followee ON roblox_follows(followee_id)",

	    "CREATE TABLE IF NOT EXISTS roblox_presence ("
	    "account_id BIGINT PRIMARY KEY REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "status TEXT NOT NULL CHECK (status IN ('offline', 'online', 'in_game', 'in_studio')),"
	    "place_id BIGINT NOT NULL DEFAULT 0,"
	    "room_id TEXT NOT NULL DEFAULT '',"
	    "last_location TEXT NOT NULL DEFAULT '',"
	    "updated_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_presence_updated ON roblox_presence(updated_at DESC)",

	    // Migration v4: Avatar Editor, Groups/Communities, Platform Chat, and Private Messages.
	    "CREATE TABLE IF NOT EXISTS roblox_avatars ("
	    "account_id BIGINT PRIMARY KEY REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "rig_type TEXT NOT NULL DEFAULT 'R15' CHECK (rig_type IN ('R6', 'R15')),"
	    "body_colors_json TEXT NOT NULL DEFAULT "
	    "'{\"headColorId\":24,\"torsoColorId\":23,\"rightArmColorId\":24,\"leftArmColorId\":24,"
	    "\"rightLegColorId\":119,\"leftLegColorId\":119}',"
	    "scales_json TEXT NOT NULL DEFAULT "
	    "'{\"height\":1.0,\"width\":1.0,\"head\":1.0,\"depth\":1.0,\"proportion\":0.0,\"bodyType\":0.0}',"
	    "wearing_json TEXT NOT NULL DEFAULT '[]',"
	    "updated_at BIGINT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_avatar_outfits ("
	    "outfit_id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "name TEXT NOT NULL,"
	    "rig_type TEXT NOT NULL DEFAULT 'R15' CHECK (rig_type IN ('R6', 'R15')),"
	    "body_colors_json TEXT NOT NULL,"
	    "scales_json TEXT NOT NULL,"
	    "wearing_json TEXT NOT NULL,"
	    "created_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_avatar_outfits_account ON roblox_avatar_outfits(account_id, created_at DESC)",

	    "CREATE TABLE IF NOT EXISTS roblox_groups ("
	    "group_id BIGSERIAL PRIMARY KEY,"
	    "name TEXT NOT NULL UNIQUE,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "owner_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "emblem_url TEXT NOT NULL DEFAULT '',"
	    "shout_body TEXT NOT NULL DEFAULT '',"
	    "shout_poster_id BIGINT,"
	    "shout_updated_at BIGINT NOT NULL DEFAULT 0,"
	    "public_entry BOOLEAN NOT NULL DEFAULT TRUE,"
	    "created_at BIGINT NOT NULL,"
	    "updated_at BIGINT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_group_roles ("
	    "role_id BIGSERIAL PRIMARY KEY,"
	    "group_id BIGINT NOT NULL REFERENCES roblox_groups(group_id) ON DELETE CASCADE,"
	    "name TEXT NOT NULL,"
	    "rank INTEGER NOT NULL CHECK (rank >= 0 AND rank <= 255),"
	    "description TEXT NOT NULL DEFAULT '',"
	    "UNIQUE (group_id, rank)"
	    ")",

	    "ALTER TABLE roblox_group_roles ADD COLUMN IF NOT EXISTS description TEXT NOT NULL DEFAULT ''",

	    "CREATE TABLE IF NOT EXISTS roblox_group_members ("
	    "group_id BIGINT NOT NULL REFERENCES roblox_groups(group_id) ON DELETE CASCADE,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "role_id BIGINT NOT NULL REFERENCES roblox_group_roles(role_id) ON DELETE CASCADE,"
	    "joined_at BIGINT NOT NULL,"
	    "PRIMARY KEY (group_id, account_id)"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_group_members_account ON roblox_group_members(account_id)",

	    "CREATE TABLE IF NOT EXISTS roblox_group_wall ("
	    "post_id BIGSERIAL PRIMARY KEY,"
	    "group_id BIGINT NOT NULL REFERENCES roblox_groups(group_id) ON DELETE CASCADE,"
	    "author_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "body TEXT NOT NULL,"
	    "created_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_group_wall_group ON roblox_group_wall(group_id, created_at DESC)",

	    "CREATE TABLE IF NOT EXISTS roblox_chat_conversations ("
	    "conversation_id BIGSERIAL PRIMARY KEY,"
	    "title TEXT NOT NULL DEFAULT '',"
	    "conv_type TEXT NOT NULL DEFAULT 'one_to_one' CHECK (conv_type IN ('one_to_one', 'multi_user')),"
	    "created_by BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "created_at BIGINT NOT NULL,"
	    "updated_at BIGINT NOT NULL"
	    ")",

	    "CREATE TABLE IF NOT EXISTS roblox_chat_participants ("
	    "conversation_id BIGINT NOT NULL REFERENCES roblox_chat_conversations(conversation_id) ON DELETE CASCADE,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "joined_at BIGINT NOT NULL,"
	    "last_read_at BIGINT NOT NULL DEFAULT 0,"
	    "PRIMARY KEY (conversation_id, account_id)"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_chat_participants_account ON roblox_chat_participants(account_id)",

	    "CREATE TABLE IF NOT EXISTS roblox_chat_messages ("
	    "message_id BIGSERIAL PRIMARY KEY,"
	    "conversation_id BIGINT NOT NULL REFERENCES roblox_chat_conversations(conversation_id) ON DELETE CASCADE,"
	    "sender_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "content TEXT NOT NULL,"
	    "created_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_chat_messages_conv ON roblox_chat_messages(conversation_id, created_at DESC)",

	    "CREATE TABLE IF NOT EXISTS roblox_private_messages ("
	    "message_id BIGSERIAL PRIMARY KEY,"
	    "sender_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "recipient_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "subject TEXT NOT NULL,"
	    "body TEXT NOT NULL,"
	    "is_read BOOLEAN NOT NULL DEFAULT FALSE,"
	    "archived_by_recipient BOOLEAN NOT NULL DEFAULT FALSE,"
	    "created_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_pm_recipient ON roblox_private_messages(recipient_id, archived_by_recipient, created_at DESC)",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_pm_sender ON roblox_private_messages(sender_id, created_at DESC)",

	    // Migration v5: persistent notifications stream with read state.
	    "CREATE TABLE IF NOT EXISTS roblox_notifications ("
	    "notification_id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "kind TEXT NOT NULL,"
	    "title TEXT NOT NULL,"
	    "body TEXT NOT NULL DEFAULT '',"
	    "actor_id BIGINT,"
	    "is_read BOOLEAN NOT NULL DEFAULT FALSE,"
	    "created_at BIGINT NOT NULL"
	    ")",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_notifications_account ON roblox_notifications(account_id, is_read, created_at DESC)",

	    // Migration v6: Guest accounts and in-place account claiming.
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS is_guest BOOLEAN NOT NULL DEFAULT FALSE",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS guest_gender SMALLINT NOT NULL DEFAULT 0",

	    // Migration v7: Account security (email, 2FA TOTP, backup codes, passkeys) and Fracital SSO.
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS email TEXT",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS email_verified BOOLEAN NOT NULL DEFAULT FALSE",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS email_2fa_enabled BOOLEAN NOT NULL DEFAULT FALSE",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS totp_secret TEXT",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS totp_enabled BOOLEAN NOT NULL DEFAULT FALSE",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS fracital_user_id TEXT",
	    "ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS discord_user_id TEXT",
	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_accounts_fracital_uid "
	    "ON roblox_accounts(fracital_user_id) WHERE fracital_user_id IS NOT NULL",

	    "CREATE TABLE IF NOT EXISTS roblox_email_codes ("
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "email TEXT NOT NULL,"
	    "code_hash TEXT NOT NULL,"
	    "purpose TEXT NOT NULL,"
	    "expires_at BIGINT NOT NULL,"
	    "used BOOLEAN NOT NULL DEFAULT FALSE,"
	    "created_at BIGINT NOT NULL"
	    ")",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_email_codes_acct ON roblox_email_codes(account_id, expires_at DESC)",

	    "CREATE TABLE IF NOT EXISTS roblox_backup_codes ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "code_hash TEXT NOT NULL,"
	    "used BOOLEAN NOT NULL DEFAULT FALSE,"
	    "created_at BIGINT NOT NULL"
	    ")",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_backup_codes_acct ON roblox_backup_codes(account_id, used)",

	    "CREATE TABLE IF NOT EXISTS roblox_passkeys ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,"
	    "name TEXT NOT NULL,"
	    "credential_id TEXT UNIQUE NOT NULL,"
	    "public_key TEXT NOT NULL,"
	    "sign_count BIGINT NOT NULL DEFAULT 0,"
	    "created_at BIGINT NOT NULL"
	    ")",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_passkeys_acct ON roblox_passkeys(account_id)",

	    // Idempotent Starter Girl default outfit seed for darcy (account_id = 16) when wearing_json is empty.
	    "UPDATE roblox_accounts SET guest_gender = 2 "
	    "WHERE account_id = 16 AND LOWER(account_name) = 'darcy' AND COALESCE(guest_gender, 0) = 0",
	    "INSERT INTO roblox_avatars (account_id, rig_type, body_colors_json, scales_json, wearing_json, updated_at) "
	    "SELECT a.account_id, 'R15', "
	    "'{\"headColorId\":194,\"torsoColorId\":194,\"rightArmColorId\":194,\"leftArmColorId\":194,"
	    "\"rightLegColorId\":194,\"leftLegColorId\":194}', "
	    "'{\"height\":1.0,\"width\":0.9,\"head\":1.0,\"depth\":0.9,\"proportion\":0.0,\"bodyType\":0.0}', "
	    "'[{\"id\":62724852,\"name\":\"Chestnut Bun\",\"assetType\":\"HairAccessory\"},"
	    "{\"id\":144076436,\"name\":\"Jean Jacket with White Trim\",\"assetType\":\"Shirt\"},"
	    "{\"id\":144076511,\"name\":\"Jeans\",\"assetType\":\"Pants\"}]', "
	    "EXTRACT(EPOCH FROM NOW())::bigint "
	    "FROM roblox_accounts a WHERE a.account_id = 16 AND LOWER(a.account_name) = 'darcy' "
	    "ON CONFLICT (account_id) DO UPDATE SET "
	    "  rig_type = 'R15', "
	    "  body_colors_json = EXCLUDED.body_colors_json, "
	    "  scales_json = EXCLUDED.scales_json, "
	    "  wearing_json = EXCLUDED.wearing_json, "
	    "  updated_at = EXCLUDED.updated_at "
	    "WHERE roblox_avatars.wearing_json IS NULL OR roblox_avatars.wearing_json IN ('', '[]')",
	    "UPDATE roblox_avatars SET "
	    "  body_colors_json = '{\"headColorId\":194,\"torsoColorId\":194,\"rightArmColorId\":194,"
	    "\"leftArmColorId\":194,\"rightLegColorId\":194,\"leftLegColorId\":194}', "
	    "  updated_at = EXTRACT(EPOCH FROM NOW())::bigint "
	    "WHERE account_id = 16 AND body_colors_json LIKE '%\"torsoColorId\":221%'",
	    "UPDATE roblox_avatars SET "
	    "  wearing_json = REPLACE(wearing_json, 'Lavender/Pink Shirt', 'Jean Jacket with White Trim'), "
	    "  updated_at = EXTRACT(EPOCH FROM NOW())::bigint "
	    "WHERE account_id = 16 AND wearing_json LIKE '%Lavender/Pink Shirt%'",
	    // Migration v8: persisted equipped emotes on roblox_avatars.
	    "ALTER TABLE roblox_avatars ADD COLUMN IF NOT EXISTS emotes_json TEXT NOT NULL DEFAULT '[]'",
	};

	hw_app_pg_pool *pg = st->pg;
	int use_tx = (pg->ops->acquire_conn && pg->ops->exec_params_conn && pg->ops->release_conn);
	void *conn = use_tx ? pg->ops->acquire_conn(pg->impl) : NULL;
	if (use_tx && !conn) {
		if (err && err_cap) snprintf(err, err_cap, "failed to acquire postgres connection for migration");
		return -1;
	}

	hw_app_pg_result res = {0};
	if (conn) {
		if (pg->ops->exec_params_conn(pg->impl, conn, "BEGIN", 0, NULL, &res) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "migration BEGIN failed: %s", res.err);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
			return -1;
		}
		pg_result_free(&res);
	}

	for (size_t i = 0; i < HW_ARRAY_LEN(k_stmts); i++) {
		int rc = conn ? pg->ops->exec_params_conn(pg->impl, conn, k_stmts[i], 0, NULL, &res)
		              : pg_exec(pg, k_stmts[i], 0, NULL, &res);
		if (rc != 0) {
			if (err && err_cap) snprintf(err, err_cap, "migration step %zu failed: %s", i, res.err);
			pg_result_free(&res);
			if (conn) {
				(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
				pg_result_free(&res);
				pg->ops->release_conn(pg->impl, conn);
			}
			return -1;
		}
		pg_result_free(&res);
	}

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *msql = "INSERT INTO roblox_accounts_schema_migrations (version, applied_at) "
	                   "VALUES ($1::integer, $2::bigint) ON CONFLICT (version) DO NOTHING";
	for (int v = 1; v <= RA_SCHEMA_VERSION; v++) {
		char ver_s[16];
		snprintf(ver_s, sizeof(ver_s), "%d", v);
		const char *mparams[2] = {ver_s, now_s};
		int mrc = conn ? pg->ops->exec_params_conn(pg->impl, conn, msql, 2, mparams, &res)
		               : pg_exec(pg, msql, 2, mparams, &res);
		if (mrc != 0) {
			if (err && err_cap) snprintf(err, err_cap, "migration version %d record failed: %s", v, res.err);
			pg_result_free(&res);
			if (conn) {
				(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
				pg_result_free(&res);
				pg->ops->release_conn(pg->impl, conn);
			}
			return -1;
		}
		pg_result_free(&res);
	}

	if (conn) {
		if (pg->ops->exec_params_conn(pg->impl, conn, "COMMIT", 0, NULL, &res) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "migration COMMIT failed: %s", res.err);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
			return -1;
		}
		pg_result_free(&res);
		pg->ops->release_conn(pg->impl, conn);
	}
	return 0;
}

static int ra_bootstrap_default_account(ra_state *st, const char *credential, char *err, size_t err_cap) {
	if (!credential || !credential[0]) return 0;
	uint8_t salt_raw[RA_SALT_BYTES];
	if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "CSPRNG failed during account bootstrap");
		return -1;
	}
	char salt_hex[RA_SALT_BYTES * 2 + 1];
	hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
	ra_secure_zero(salt_raw, sizeof(salt_raw));

	uint8_t hash_raw[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, credential, strlen(credential), hash_raw);
	char hash_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(hash_raw, sizeof(hash_raw), hash_hex);
	ra_secure_zero(hash_raw, sizeof(hash_raw));

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *params[5] = {"default", salt_hex, hash_hex, now_s, now_s};
	hw_app_pg_result res = {0};
	int rc = pg_exec(st->pg,
	                 "INSERT INTO roblox_accounts "
	                 "(account_name, cred_salt, cred_hash, is_admin, enabled, created_at, updated_at) "
	                 "VALUES ($1, $2, $3, TRUE, TRUE, $4::bigint, $5::bigint) "
	                 "ON CONFLICT (account_name) DO UPDATE SET "
	                 "cred_salt = EXCLUDED.cred_salt, cred_hash = EXCLUDED.cred_hash, "
	                 "updated_at = EXCLUDED.updated_at",
	                 5, params, &res);
	ra_secure_zero(salt_hex, sizeof(salt_hex));
	ra_secure_zero(hash_hex, sizeof(hash_hex));
	if (rc != 0) {
		if (err && err_cap) snprintf(err, err_cap, "bootstrap default account failed: %s", res.err);
		pg_result_free(&res);
		return -1;
	}
	pg_result_free(&res);
	return 0;
}

// ---- Operator .ROBLOSECURITY file loader ------------------------------------------------------

static int ra_read_cookie_file(const char *path, char *out, size_t out_cap, size_t *out_len, char *err,
                               size_t err_cap) {
	if (!path || !path[0] || !out || out_cap < 2 || !out_len) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot open cookie file %s: %s", path, strerror(errno));
		return -1;
	}
	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode)) {
		close(fd);
		if (err && err_cap) snprintf(err, err_cap, "cookie path %s is not a regular file", path);
		return -1;
	}
	if (sb.st_size <= 0 || (size_t)sb.st_size >= out_cap) {
		close(fd);
		if (err && err_cap) snprintf(err, err_cap, "cookie file %s has invalid size", path);
		return -1;
	}
	size_t total = 0;
	while (total < (size_t)sb.st_size) {
		ssize_t n = read(fd, out + total, (size_t)sb.st_size - total);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			ra_secure_zero(out, out_cap);
			if (err && err_cap) snprintf(err, err_cap, "read cookie file failed");
			return -1;
		}
		if (n == 0) break;
		total += (size_t)n;
	}
	close(fd);

	while (total > 0 &&
	       (out[total - 1] == '\n' || out[total - 1] == '\r' || out[total - 1] == ' ' || out[total - 1] == '\t')) {
		out[--total] = '\0';
	}
	size_t lead = 0;
	while (lead < total && (out[lead] == ' ' || out[lead] == '\t' || out[lead] == '\r' || out[lead] == '\n')) lead++;
	if (lead > 0) {
		total -= lead;
		memmove(out, out + lead, total);
		ra_secure_zero(out + total, lead);
	}
	static const char k_pfx[] = ".ROBLOSECURITY=";
	if (total >= sizeof(k_pfx) - 1 && strncasecmp(out, k_pfx, sizeof(k_pfx) - 1) == 0) {
		total -= sizeof(k_pfx) - 1;
		memmove(out, out + sizeof(k_pfx) - 1, total);
		ra_secure_zero(out + total, sizeof(k_pfx) - 1);
	}
	out[total] = '\0';
	if (total == 0) {
		ra_secure_zero(out, out_cap);
		if (err && err_cap) snprintf(err, err_cap, "cookie file %s is empty", path);
		return -1;
	}
	for (size_t i = 0; i < total; i++) {
		unsigned char c = (unsigned char)out[i];
		if (c == '\r' || c == '\n' || c == '\0') {
			ra_secure_zero(out, out_cap);
			if (err && err_cap) snprintf(err, err_cap, "cookie file %s contains invalid control characters", path);
			return -1;
		}
	}
	*out_len = total;
	return 0;
}

static int ra_copy_operator_cookie(ra_state *st, const char *override_path, char *out, size_t out_cap, size_t *out_len,
                                   char *err, size_t err_cap) {
	if (override_path && override_path[0]) {
		return ra_read_cookie_file(override_path, out, out_cap, out_len, err, err_cap);
	}
	pthread_mutex_lock(&st->cookie_mu);
	if (st->roblosecurity_len == 0) {
		// Lazy load from st->cookie_path if not yet loaded in memory.
		if (ra_read_cookie_file(st->cookie_path, st->roblosecurity, sizeof(st->roblosecurity), &st->roblosecurity_len,
		                        err, err_cap) != 0) {
			pthread_mutex_unlock(&st->cookie_mu);
			return -1;
		}
	}
	if (st->roblosecurity_len >= out_cap) {
		pthread_mutex_unlock(&st->cookie_mu);
		if (err && err_cap) snprintf(err, err_cap, "operator cookie exceeds buffer");
		return -1;
	}
	memcpy(out, st->roblosecurity, st->roblosecurity_len + 1);
	*out_len = st->roblosecurity_len;
	pthread_mutex_unlock(&st->cookie_mu);
	return 0;
}

// ---- Rate limiter & progressive lockout -------------------------------------------------------

static ra_rl_slot *rl_find_or_alloc(ra_state *st, const char *key, int64_t now) {
	ra_rl_slot *empty = NULL;
	ra_rl_slot *oldest = &st->rl_slots[0];
	ra_rl_slot *oldest_unlocked = NULL;
	for (size_t i = 0; i < RA_MAX_RL_SLOTS; i++) {
		ra_rl_slot *s = &st->rl_slots[i];
		if (s->key[0] == '\0') {
			if (!empty) empty = s;
			continue;
		}
		if (strcmp(s->key, key) == 0) return s;
		if (s->last_seen < oldest->last_seen) oldest = s;
		if (s->locked_until <= now && (!oldest_unlocked || s->last_seen < oldest_unlocked->last_seen)) {
			oldest_unlocked = s;
		}
	}
	ra_rl_slot *slot = empty ? empty : (oldest_unlocked ? oldest_unlocked : oldest);
	memset(slot, 0, sizeof(*slot));
	snprintf(slot->key, sizeof(slot->key), "%s", key);
	slot->burst_window_start = now;
	slot->fail_window_start = now;
	slot->last_seen = now;
	return slot;
}

// Returns 1 if rate-limited (burst exceeded), 0 if allowed.
static int ra_rl_check_burst(ra_state *st, const char *key, int *retry_after_out) {
	if (retry_after_out) *retry_after_out = 0;
	int64_t now = ra_now_sec(st);
	pthread_mutex_lock(&st->rl_mu);
	ra_rl_slot *s = rl_find_or_alloc(st, key, now);
	s->last_seen = now;
	if (now - s->burst_window_start >= RA_RL_WINDOW_SEC) {
		s->burst_window_start = now;
		s->burst_count = 0;
	}
	if (s->burst_count <= RA_RL_MAX_BURST) s->burst_count++;
	if (s->burst_count > RA_RL_MAX_BURST) {
		int rem = (int)(RA_RL_WINDOW_SEC - (now - s->burst_window_start));
		if (rem < 1) rem = 1;
		if (retry_after_out) *retry_after_out = rem;
		pthread_mutex_unlock(&st->rl_mu);
		return 1;
	}
	pthread_mutex_unlock(&st->rl_mu);
	return 0;
}

// Returns 1 if currently locked out, 0 otherwise.
static int ra_rl_is_locked(ra_state *st, const char *key, int *retry_after_out) {
	if (retry_after_out) *retry_after_out = 0;
	int64_t now = ra_now_sec(st);
	pthread_mutex_lock(&st->rl_mu);
	for (size_t i = 0; i < RA_MAX_RL_SLOTS; i++) {
		ra_rl_slot *s = &st->rl_slots[i];
		if (s->key[0] && strcmp(s->key, key) == 0) {
			if (s->locked_until > now) {
				if (retry_after_out) *retry_after_out = (int)(s->locked_until - now);
				pthread_mutex_unlock(&st->rl_mu);
				return 1;
			}
			break;
		}
	}
	pthread_mutex_unlock(&st->rl_mu);
	return 0;
}

// Record a failed login; returns 1 if this failure triggered a lockout.
static int ra_rl_record_fail(ra_state *st, const char *key, int *lock_sec_out) {
	if (lock_sec_out) *lock_sec_out = 0;
	int64_t now = ra_now_sec(st);
	pthread_mutex_lock(&st->rl_mu);
	ra_rl_slot *s = rl_find_or_alloc(st, key, now);
	s->last_seen = now;
	if (now - s->fail_window_start >= RA_RL_WINDOW_SEC) {
		s->fail_window_start = now;
		s->fail_count = 0;
	}
	s->fail_count++;
	int locked = 0;
	if (s->fail_count >= RA_LOCKOUT_THRESHOLD) {
		if (s->lockout_strikes < 5) s->lockout_strikes++;
		int shift = s->lockout_strikes - 1;
		if (shift > 4) shift = 4;
		int dur = RA_LOCKOUT_BASE_SEC << shift;
		if (dur > RA_LOCKOUT_MAX_SEC) dur = RA_LOCKOUT_MAX_SEC;
		s->locked_until = now + dur;
		s->fail_count = 0;
		s->fail_window_start = now;
		locked = 1;
		if (lock_sec_out) *lock_sec_out = dur;
	}
	pthread_mutex_unlock(&st->rl_mu);
	return locked;
}

static void ra_rl_clear_fail(ra_state *st, const char *key) {
	pthread_mutex_lock(&st->rl_mu);
	for (size_t i = 0; i < RA_MAX_RL_SLOTS; i++) {
		ra_rl_slot *s = &st->rl_slots[i];
		if (s->key[0] && strcmp(s->key, key) == 0) {
			s->fail_count = 0;
			s->lockout_strikes = 0;
			s->locked_until = 0;
			break;
		}
	}
	pthread_mutex_unlock(&st->rl_mu);
}

// ---- Runtime dlopen(libcurl) Roblox profile fetcher (fixed upstream hosts only) ---------------

struct curl_slist;
typedef void ra_curl_handle;

typedef struct ra_curl_api {
	void *dl;
	ra_curl_handle *(*easy_init)(void);
	void (*easy_cleanup)(ra_curl_handle *);
	int (*easy_setopt)(ra_curl_handle *, int, ...);
	int (*easy_perform)(ra_curl_handle *);
	int (*easy_getinfo)(ra_curl_handle *, int, ...);
	struct curl_slist *(*slist_append)(struct curl_slist *, const char *);
	void (*slist_free_all)(struct curl_slist *);
} ra_curl_api;

static int load_sym_ptr(void *dl, const char *name, void *fn_out) {
	void *sym = hw_sys_dlsym(dl, name);
	if (!sym) return -1;
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

static int ra_curl_load(ra_curl_api *c) {
	memset(c, 0, sizeof(*c));
	c->dl = hw_sys_dlopen("libcurl.so.4");
	if (!c->dl) c->dl = hw_sys_dlopen("libcurl.so");
	if (!c->dl) return -1;
	if (load_sym_ptr(c->dl, "curl_easy_init", &c->easy_init) != 0 ||
	    load_sym_ptr(c->dl, "curl_easy_cleanup", &c->easy_cleanup) != 0 ||
	    load_sym_ptr(c->dl, "curl_easy_setopt", &c->easy_setopt) != 0 ||
	    load_sym_ptr(c->dl, "curl_easy_perform", &c->easy_perform) != 0 ||
	    load_sym_ptr(c->dl, "curl_easy_getinfo", &c->easy_getinfo) != 0 ||
	    load_sym_ptr(c->dl, "curl_slist_append", &c->slist_append) != 0 ||
	    load_sym_ptr(c->dl, "curl_slist_free_all", &c->slist_free_all) != 0) {
		hw_sys_dlclose(c->dl);
		memset(c, 0, sizeof(*c));
		return -1;
	}
	return 0;
}

static size_t ra_curl_write_cb(const char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t add = size * nmemb;
	if (add > RA_MAX_CURL_RESP || hw_buf_avail(b) > RA_MAX_CURL_RESP - add) return 0;
	if (hw_buf_append(b, ptr, add) != 0) return 0;
	return add;
}

static int ra_curl_get(const ra_curl_api *c, const char *url, const char *cookie_hdr, hw_buf *out, long *status_out) {
	ra_curl_handle *eh = c->easy_init();
	if (!eh) return -1;

	struct curl_slist *hdrs = NULL;
	hdrs = c->slist_append(hdrs, "Accept: application/json");
	if (cookie_hdr && cookie_hdr[0]) hdrs = c->slist_append(hdrs, cookie_hdr);

	c->easy_setopt(eh, RA_CURLOPT_URL, url);
	c->easy_setopt(eh, RA_CURLOPT_HTTPHEADER, hdrs);
	c->easy_setopt(eh, RA_CURLOPT_WRITEFUNCTION, ra_curl_write_cb);
	c->easy_setopt(eh, RA_CURLOPT_WRITEDATA, out);
	c->easy_setopt(eh, RA_CURLOPT_FOLLOWLOCATION, 0L); // never follow redirects with auth cookies
	c->easy_setopt(eh, RA_CURLOPT_TIMEOUT, 10L);
	c->easy_setopt(eh, RA_CURLOPT_SSL_VERIFYPEER, 1L);
	c->easy_setopt(eh, RA_CURLOPT_SSL_VERIFYHOST, 2L);

	int rc = c->easy_perform(eh);
	long status = 0;
	if (rc == 0) c->easy_getinfo(eh, RA_CURLINFO_RESPONSE_CODE, &status);
	if (status_out) *status_out = status;

	c->slist_free_all(hdrs);
	c->easy_cleanup(eh);
	return rc == 0 ? 0 : -1;
}

static int ra_default_fetch_profile(const char *cookie, size_t cookie_len, hw_roblox_profile *out, void *ud, char *err,
                                    size_t err_cap) {
	(void)ud;
	if (!cookie || cookie_len == 0 || !out) return -1;
	memset(out, 0, sizeof(*out));

	ra_curl_api c;
	if (ra_curl_load(&c) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "libcurl unavailable for upstream Roblox profile fetch");
		return -1;
	}

	char cookie_hdr[RA_MAX_COOKIE_BYTES + 32];
	int cn = snprintf(cookie_hdr, sizeof(cookie_hdr), "Cookie: .ROBLOSECURITY=%.*s", (int)cookie_len, cookie);
	if (cn <= 0 || (size_t)cn >= sizeof(cookie_hdr)) {
		ra_secure_zero(cookie_hdr, sizeof(cookie_hdr));
		hw_sys_dlclose(c.dl);
		if (err && err_cap) snprintf(err, err_cap, "operator cookie too large");
		return -1;
	}

	hw_buf user_buf;
	hw_buf_init(&user_buf);
	long status = 0;
	int rc = ra_curl_get(&c, "https://users.roblox.com/v1/users/authenticated", cookie_hdr, &user_buf, &status);
	ra_secure_zero(cookie_hdr, sizeof(cookie_hdr));

	if (rc != 0 || status != 200 || hw_buf_append_u8(&user_buf, 0) != 0) {
		if (err && err_cap) {
			snprintf(err, err_cap, "users.roblox.com authenticated check failed (http %ld)", status);
		}
		hw_buf_free(&user_buf);
		hw_sys_dlclose(c.dl);
		return -1;
	}

	const char *ubody = (const char *)hw_buf_head(&user_buf);
	if (json_get_i64(ubody, "id", &out->user_id) != 0 || out->user_id <= 0 ||
	    json_get_str(ubody, "name", out->username, sizeof(out->username)) != 0 || !out->username[0]) {
		if (err && err_cap) snprintf(err, err_cap, "unexpected response from users.roblox.com");
		hw_buf_free(&user_buf);
		hw_sys_dlclose(c.dl);
		return -1;
	}
	if (json_get_str(ubody, "displayName", out->display_name, sizeof(out->display_name)) != 0) {
		snprintf(out->display_name, sizeof(out->display_name), "%s", out->username);
	}
	hw_buf_free(&user_buf);

	// Public avatar headshot fetch (no cookie sent).
	char thumb_url[256];
	snprintf(thumb_url, sizeof(thumb_url),
	         "https://thumbnails.roblox.com/v1/users/avatar-headshot?userIds=%" PRId64
	         "&size=150x150&format=Png&isCircular=false",
	         out->user_id);
	hw_buf thumb_buf;
	hw_buf_init(&thumb_buf);
	long tstatus = 0;
	if (ra_curl_get(&c, thumb_url, NULL, &thumb_buf, &tstatus) == 0 && tstatus == 200 &&
	    hw_buf_append_u8(&thumb_buf, 0) == 0) {
		(void)json_get_str((const char *)hw_buf_head(&thumb_buf), "imageUrl", out->avatar_url, sizeof(out->avatar_url));
	}
	hw_buf_free(&thumb_buf);
	hw_sys_dlclose(c.dl);
	return 0;
}

// ---- Response builders ------------------------------------------------------------------------

static void set_session_cookie_hdr(hw_app_http_resp *resp, const char *token, int max_age_s) {
	char hdr[512];
	snprintf(hdr, sizeof(hdr), "Set-Cookie: %s=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Lax; Secure",
	         HW_ROBLOX_SESSION_COOKIE, token ? token : "", max_age_s);
	add_hdr(resp, hdr);
}

static void resp_auth_error(hw_app_http_resp *resp, int status, int rbx_code, const char *error_key,
                            const char *code_str, const char *user_msg) {
	const char *err = (error_key && error_key[0]) ? error_key : (user_msg ? user_msg : "error");
	const char *msg = (user_msg && user_msg[0]) ? user_msg : err;
	hw_buf b;
	hw_buf_init(&b);
	char cnum[32];
	snprintf(cnum, sizeof(cnum), "%d", rbx_code);
	int ok = (hw_buf_append(&b, "{\"error\":", 9) == 0 && json_append_str(&b, err) == 0);
	if (ok && code_str && code_str[0]) {
		ok = (hw_buf_append(&b, ",\"code\":", 8) == 0 && json_append_str(&b, code_str) == 0);
	}
	if (ok) {
		ok = (hw_buf_append(&b, ",\"message\":", 11) == 0 && json_append_str(&b, msg) == 0 &&
		      hw_buf_append(&b, ",\"errors\":[{\"code\":", 19) == 0 && hw_buf_append(&b, cnum, strlen(cnum)) == 0 &&
		      hw_buf_append(&b, ",\"message\":", 11) == 0 && json_append_str(&b, msg) == 0 &&
		      hw_buf_append(&b, ",\"userFacingMessage\":", 21) == 0 && json_append_str(&b, msg) == 0 &&
		      hw_buf_append(&b, "}]}\n", 4) == 0);
	}
	if (!ok) {
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, status, "{\"error\":\"internal error\"}\n");
		return;
	}
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
}

static int resp_session_json_ex(hw_app_http_resp *resp, int status, int64_t account_id, const char *session_id,
                                int64_t roblox_user_id, const char *username, const char *display_name,
                                const char *avatar_url, int64_t expires_at, int64_t last_refreshed_at, int is_admin) {
	hw_buf b;
	hw_buf_init(&b);
	char num[160];
	char uid_s[32];
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, roblox_user_id);

	static const char k_sess_head[] = "{\"authenticated\":true,\"isGuest\":false,\"canTransact\":true,\"userId\":";
	static const char k_sess_avatar[] = ",\"avatar\":{\"thumbnailUrl\":";
	if (hw_buf_append(&b, k_sess_head, sizeof(k_sess_head) - 1) != 0 || json_append_str(&b, uid_s) != 0 ||
	    hw_buf_append(&b, ",\"username\":", 12) != 0 || json_append_str(&b, username) != 0 ||
	    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, display_name) != 0 ||
	    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar_url) != 0 ||
	    hw_buf_append(&b, k_sess_avatar, sizeof(k_sess_avatar) - 1) != 0 || json_append_str(&b, avatar_url) != 0 ||
	    hw_buf_append(&b, "},\"sessionId\":", 14) != 0 || json_append_str(&b, session_id) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int n = snprintf(num, sizeof(num),
	                 ",\"accountId\":%" PRId64 ",\"expiresAt\":%" PRId64 ",\"lastRefreshedAt\":%" PRId64
	                 ",\"isAdmin\":%s}\n",
	                 account_id, expires_at, last_refreshed_at, is_admin ? "true" : "false");
	if (n <= 0 || (size_t)n >= sizeof(num) || hw_buf_append(&b, num, (size_t)n) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	int rc = hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc;
}

static int resp_session_json(hw_app_http_resp *resp, int status, int64_t account_id, const char *session_id,
                             int64_t roblox_user_id, const char *username, const char *display_name,
                             const char *avatar_url, int64_t expires_at, int64_t last_refreshed_at) {
	return resp_session_json_ex(resp, status, account_id, session_id, roblox_user_id, username, display_name,
	                            avatar_url, expires_at, last_refreshed_at, 0);
}

static const char *guest_gender_str(int g) {
	if (g == 1) return "boy";
	if (g == 2) return "girl";
	return "classic";
}

static int parse_guest_gender(const char *s, int *out) {
	if (!s || !s[0] || !out) return -1;
	if (strcasecmp(s, "classic") == 0 || strcasecmp(s, "neutral") == 0) {
		*out = 0;
		return 0;
	}
	if (strcasecmp(s, "boy") == 0 || strcasecmp(s, "male") == 0) {
		*out = 1;
		return 0;
	}
	if (strcasecmp(s, "girl") == 0 || strcasecmp(s, "female") == 0) {
		*out = 2;
		return 0;
	}
	return -1;
}

static int ra_has_market_ownership_table(ra_state *st) {
	if (!st || !st->pg) return 0;
	hw_app_pg_result chk = {0};
	int exists = (pg_exec(st->pg, "SELECT to_regclass('public.roblox_market_ownership')::text", 0, NULL, &chk) == 0 &&
	              chk.row_count > 0 && chk.rows[0].cols[0] && chk.rows[0].cols[0][0]);
	pg_result_free(&chk);
	return exists;
}

static void ra_grant_starter_items(ra_state *st, int64_t account_id) {
	if (!st || !st->pg || account_id <= 0 || !ra_has_market_ownership_table(st)) return;
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_market_ownership (account_id, item_type, place_id, item_key, quantity) "
	            "SELECT $1::bigint, 'room_item', v.id, v.id::text, 1 "
	            "FROM (VALUES (62724852::bigint), (144076436::bigint), (144076511::bigint), "
	            "             (63690008::bigint), (144076358::bigint), (144076760::bigint)) AS v(id) "
	            "ON CONFLICT (account_id, item_type, place_id, item_key) DO NOTHING",
	            1, params, &res) != 0) {
		HW_WARN("roblox_accounts", "failed to grant starter items for account=%" PRId64 ": %s", account_id, res.err);
	}
	pg_result_free(&res);
}

static void ra_grant_starter_items_all_existing(ra_state *st) {
	if (!st || !st->pg || !ra_has_market_ownership_table(st)) return;
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_market_ownership (account_id, item_type, place_id, item_key, quantity) "
	            "SELECT a.account_id, 'room_item', v.id, v.id::text, 1 "
	            "FROM roblox_accounts a "
	            "CROSS JOIN (VALUES (62724852::bigint), (144076436::bigint), (144076511::bigint), "
	            "                   (63690008::bigint), (144076358::bigint), (144076760::bigint)) AS v(id) "
	            "WHERE a.account_id > 0 "
	            "ON CONFLICT (account_id, item_type, place_id, item_key) DO NOTHING",
	            0, NULL, &res) != 0) {
		HW_WARN("roblox_accounts", "failed to grant starter items to existing accounts: %s", res.err);
	}
	pg_result_free(&res);
}

static void ra_seed_avatar_for_gender(ra_state *st, int64_t account_id, int gender, int64_t now) {
	if (!st || !st->pg || account_id <= 0) return;
	// Authentic Roblox starter avatar defaults for boy (male=1), girl (female=2), and classic (neutral=0).
	const char *colors = "{\"headColorId\":24,\"torsoColorId\":23,\"rightArmColorId\":24,"
	                     "\"leftArmColorId\":24,\"rightLegColorId\":119,\"leftLegColorId\":119}";
	const char *scales =
	    "{\"height\":1.0,\"width\":1.0,\"head\":1.0,\"depth\":1.0,\"proportion\":0.0,\"bodyType\":0.0}";
	const char *wearing = "[]";
	if (gender == 1) {
		colors = "{\"headColorId\":194,\"torsoColorId\":194,\"rightArmColorId\":194,"
		         "\"leftArmColorId\":194,\"rightLegColorId\":194,\"leftLegColorId\":194}";
		scales = "{\"height\":1.0,\"width\":1.0,\"head\":1.0,\"depth\":1.0,\"proportion\":0.0,\"bodyType\":0.0}";
		wearing = "[{\"id\":63690008,\"name\":\"Pal Hair\",\"assetType\":\"HairAccessory\"},"
		          "{\"id\":144076358,\"name\":\"Blue and Black Motorcycle Shirt\",\"assetType\":\"Shirt\"},"
		          "{\"id\":144076760,\"name\":\"Dark Green Jeans\",\"assetType\":\"Pants\"}]";
	} else if (gender == 2) {
		colors = "{\"headColorId\":194,\"torsoColorId\":194,\"rightArmColorId\":194,"
		         "\"leftArmColorId\":194,\"rightLegColorId\":194,\"leftLegColorId\":194}";
		scales = "{\"height\":1.0,\"width\":0.9,\"head\":1.0,\"depth\":0.9,\"proportion\":0.0,\"bodyType\":0.0}";
		wearing = "[{\"id\":62724852,\"name\":\"Chestnut Bun\",\"assetType\":\"HairAccessory\"},"
		          "{\"id\":144076436,\"name\":\"Jean Jacket with White Trim\",\"assetType\":\"Shirt\"},"
		          "{\"id\":144076511,\"name\":\"Jeans\",\"assetType\":\"Pants\"}]";
	}
	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	const char *params[5] = {aid_s, colors, scales, wearing, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_avatars "
	            "(account_id, rig_type, body_colors_json, scales_json, wearing_json, updated_at) "
	            "VALUES ($1::bigint, 'R15', $2, $3, $4, $5::bigint) "
	            "ON CONFLICT (account_id) DO NOTHING",
	            5, params, &res) != 0) {
		HW_WARN("roblox_accounts", "failed to seed default avatar for account=%" PRId64, account_id);
	}
	pg_result_free(&res);
	ra_grant_starter_items(st, account_id);
}

static int ra_valid_thumbnail_data_url(const char *s, size_t len) {
	static const char k_png[] = "data:image/png;base64,";
	static const char k_webp[] = "data:image/webp;base64,";
	if (!s || len == 0 || len > RA_MAX_THUMB_DATA_URL) return 0;
	size_t prefix_len = 0;
	if (len > sizeof(k_png) - 1 && strncmp(s, k_png, sizeof(k_png) - 1) == 0) {
		prefix_len = sizeof(k_png) - 1;
	} else if (len > sizeof(k_webp) - 1 && strncmp(s, k_webp, sizeof(k_webp) - 1) == 0) {
		prefix_len = sizeof(k_webp) - 1;
	} else {
		return 0;
	}
	if (len <= prefix_len || (len - prefix_len) % 4 != 0) return 0;
	for (size_t i = prefix_len; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '=') {
			if (i < len - 2) return 0;
			continue;
		}
		if (!isalnum(c) && c != '+' && c != '/') return 0;
	}
	return 1;
}

static int resp_guest_json(hw_app_http_resp *resp, int status, int64_t account_id, const char *username,
                           int guest_gender) {
	hw_buf b;
	hw_buf_init(&b);
	const char *uname = username ? username : "Guest";
	const char *gstr = guest_gender_str(guest_gender);
	char head[192];
	int hn = snprintf(head, sizeof(head),
	                  "{\"authenticated\":false,\"isGuest\":true,\"canTransact\":false,\"userId\":\"%" PRId64
	                  "\",\"accountId\":%" PRId64 ",\"username\":",
	                  account_id, account_id);
	char gid[64];
	int gn = snprintf(gid, sizeof(gid), "},\"guest\":{\"id\":%" PRId64 ",\"username\":", account_id);
	static const char k_thumb_avatar[] = ",\"thumbnail\":\"\",\"avatar\":{\"thumbnailUrl\":\"\",\"gender\":";
	if (hn <= 0 || (size_t)hn >= sizeof(head) || gn <= 0 || (size_t)gn >= sizeof(gid) ||
	    hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, uname) != 0 ||
	    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, uname) != 0 ||
	    hw_buf_append(&b, k_thumb_avatar, sizeof(k_thumb_avatar) - 1) != 0 || json_append_str(&b, gstr) != 0 ||
	    hw_buf_append(&b, gid, (size_t)gn) != 0 || json_append_str(&b, uname) != 0 ||
	    hw_buf_append(&b, ",\"gender\":", 10) != 0 || json_append_str(&b, gstr) != 0 ||
	    hw_buf_append(&b, "}}\n", 3) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	int rc = hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc;
}

static void resp_rate_limited(hw_app_http_resp *resp, int retry_after, const char *reason) {
	if (retry_after < 1) retry_after = 60;
	char hdr[64];
	snprintf(hdr, sizeof(hdr), "Retry-After: %d", retry_after);
	add_hdr(resp, hdr);
	char body[160];
	snprintf(body, sizeof(body), "{\"error\":\"%s\",\"retryAfter\":%d}\n", reason, retry_after);
	hw_app_http_resp_set_json(resp, 429, body);
}

// ---- Endpoint handlers ------------------------------------------------------------------------

// POST /roblox/account/session (and alias POST /roblox/account/login)
static int handle_login(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ip:%.120s", ip);

	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (ra_rl_is_locked(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "ip_locked_out");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}

	if (!req->body || req->body_len == 0) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "empty_body");
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing credentials\"}\n");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char account_name[256] = "default";
	char credential[256] = "";
	if (json_get_str(body, "account", account_name, sizeof(account_name)) != 0 &&
	    json_get_str(body, "username", account_name, sizeof(account_name)) != 0) {
		(void)json_get_str(body, "cvalue", account_name, sizeof(account_name));
	}
	if (json_get_str(body, "credential", credential, sizeof(credential)) != 0 &&
	    json_get_str(body, "password", credential, sizeof(credential)) != 0) {
		const char *auth = req_hdr(req, "Authorization");
		if (auth && strncasecmp(auth, "Bearer ", 7) == 0) {
			snprintf(credential, sizeof(credential), "%s", auth + 7);
		}
	}
	ra_secure_zero(body, sizeof(body));

	if ((!valid_account_name(account_name) && !ra_valid_email(account_name)) || !credential[0]) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", 0, NULL, ip, "invalid_login_payload");
		resp_auth_error(resp, 400, 2, "invalid account or credential", NULL, "Username and password required");
		return 1;
	}

	char acct_key[128];
	{
		char lower_acct[120];
		size_t li = 0;
		for (; account_name[li] && li + 1 < sizeof(lower_acct); li++) {
			lower_acct[li] = (char)tolower((unsigned char)account_name[li]);
		}
		lower_acct[li] = '\0';
		snprintf(acct_key, sizeof(acct_key), "acct:%s", lower_acct);
	}
	if (ra_rl_is_locked(st, acct_key, &retry_after)) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", 0, NULL, ip, "account_locked_out");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}

	const char *params[1] = {account_name};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT account_id, cred_salt, cred_hash, cookie_path, is_admin, enabled, "
	            "       is_local, display_name, avatar_url, COALESCE(is_guest, FALSE), account_name "
	            "FROM roblox_accounts "
	            "WHERE LOWER(account_name) = LOWER($1) "
	            "   OR (email IS NOT NULL AND email_verified = TRUE AND LOWER(email) = LOWER($1)) "
	            "LIMIT 1",
	            1, params, &res) != 0) {
		ra_secure_zero(credential, sizeof(credential));
		pg_result_free(&res);
		ra_audit(st, "login", "error", 0, NULL, ip, "db_query_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	// Constant-time verification even when the account row does not exist.
	static const char k_dummy_salt[] = "00000000000000000000000000000000";
	static const uint8_t k_dummy_hash[HW_SHA256_LEN] = {0};

	int found = (res.row_count == 1 && res.rows[0].col_count >= 10 && res.rows[0].cols[0] && res.rows[0].cols[1] &&
	             res.rows[0].cols[2]);
	int enabled = 0;
	int is_admin = 0;
	int is_local = 0;
	int is_guest = 0;
	int64_t account_id = 0;
	char cookie_path_override[512] = "";
	char local_name[64] = "";
	char local_display[64] = "";
	char local_avatar[512] = "";
	const char *salt_hex = k_dummy_salt;
	uint8_t want_hash[HW_SHA256_LEN];
	memcpy(want_hash, k_dummy_hash, sizeof(want_hash));

	if (found) {
		account_id = strtoll(res.rows[0].cols[0], NULL, 10);
		salt_hex = res.rows[0].cols[1];
		if (hex_decode(res.rows[0].cols[2], strlen(res.rows[0].cols[2]), want_hash, sizeof(want_hash)) != 0) {
			found = 0;
		}
		if (res.rows[0].cols[3] && res.rows[0].cols[3][0]) {
			snprintf(cookie_path_override, sizeof(cookie_path_override), "%s", res.rows[0].cols[3]);
		}
		is_admin = (res.rows[0].cols[4] && (res.rows[0].cols[4][0] == 't' || res.rows[0].cols[4][0] == '1')) ? 1 : 0;
		enabled = (res.rows[0].cols[5] && (res.rows[0].cols[5][0] == 't' || res.rows[0].cols[5][0] == '1')) ? 1 : 0;
		is_local = (res.rows[0].cols[6] && (res.rows[0].cols[6][0] == 't' || res.rows[0].cols[6][0] == '1')) ? 1 : 0;
		if (res.rows[0].cols[7] && res.rows[0].cols[7][0]) {
			snprintf(local_display, sizeof(local_display), "%s", res.rows[0].cols[7]);
		}
		if (res.rows[0].cols[8] && res.rows[0].cols[8][0]) {
			snprintf(local_avatar, sizeof(local_avatar), "%s", res.rows[0].cols[8]);
		}
		is_guest = (res.rows[0].cols[9] && (res.rows[0].cols[9][0] == 't' || res.rows[0].cols[9][0] == '1')) ? 1 : 0;
		if (res.rows[0].col_count >= 11 && res.rows[0].cols[10] && res.rows[0].cols[10][0]) {
			snprintf(local_name, sizeof(local_name), "%s", res.rows[0].cols[10]);
		}
	}

	uint8_t got_hash[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, credential, strlen(credential), got_hash);
	ra_secure_zero(credential, sizeof(credential));

	int eq = hw_ct_equal(got_hash, want_hash, HW_SHA256_LEN);
	ra_secure_zero(got_hash, sizeof(got_hash));
	ra_secure_zero(want_hash, sizeof(want_hash));
	pg_result_free(&res);

	if (!found || !enabled || is_guest || !eq) {
		int ip_lock = 0, acct_lock = 0;
		int locked_ip = ra_rl_record_fail(st, ip_key, &ip_lock);
		int locked_acct = ra_rl_record_fail(st, acct_key, &acct_lock);
		if (locked_ip || locked_acct) {
			int lock_s = ip_lock > acct_lock ? ip_lock : acct_lock;
			ra_audit(st, "denied", "denied", account_id, NULL, ip, "failed_login_lockout");
			resp_rate_limited(resp, lock_s, "locked_out");
			return 1;
		}
		ra_audit(st, "denied", "denied", account_id, NULL, ip, "invalid_credentials");
		resp_auth_error(resp, 401, 1, "Incorrect username or password. Please try again.", "INVALID_CREDENTIALS",
		                "Incorrect username or password. Please try again.");
		return 1;
	}

	hw_roblox_profile prof;
	memset(&prof, 0, sizeof(prof));
	if (is_local) {
		const char *canon_name = local_name[0] ? local_name : account_name;
		prof.user_id = account_id;
		snprintf(prof.username, sizeof(prof.username), "%.63s", canon_name);
		snprintf(prof.display_name, sizeof(prof.display_name), "%.63s", local_display[0] ? local_display : canon_name);
		snprintf(prof.avatar_url, sizeof(prof.avatar_url), "%s", local_avatar);
	} else {
		// Load operator .ROBLOSECURITY server-side and fetch authenticated Roblox profile.
		char op_cookie[RA_MAX_COOKIE_BYTES];
		size_t op_cookie_len = 0;
		char ferr[256] = "";
		if (ra_copy_operator_cookie(st, cookie_path_override, op_cookie, sizeof(op_cookie), &op_cookie_len, ferr,
		                            sizeof(ferr)) != 0) {
			ra_secure_zero(op_cookie, sizeof(op_cookie));
			ra_audit(st, "login", "error", account_id, NULL, ip, "operator_cookie_unavailable");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"operator credential unavailable\"}\n");
			return 1;
		}

		hw_roblox_fetch_profile_fn fetcher = st->fetch_fn ? st->fetch_fn : ra_default_fetch_profile;
		int frc = fetcher(op_cookie, op_cookie_len, &prof, st->fetch_ud, ferr, sizeof(ferr));
		ra_secure_zero(op_cookie, sizeof(op_cookie));
		if (frc != 0) {
			ra_audit(st, "login", "error", account_id, NULL, ip, "upstream_roblox_auth_failed");
			hw_app_http_resp_set_json(resp, 502, "{\"error\":\"upstream roblox authentication failed\"}\n");
			return 1;
		}
	}

	// Generate opaque session token and session id.
	uint8_t tok_raw[RA_TOKEN_BYTES];
	uint8_t sid_raw[RA_SESSION_ID_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || hw_sys_random(sid_raw, sizeof(sid_raw)) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_audit(st, "login", "error", account_id, NULL, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char token_hex[RA_TOKEN_BYTES * 2 + 1];
	char session_id[RA_SESSION_ID_BYTES * 2 + 1];
	char token_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), token_hex);
	hex_encode_lower(sid_raw, sizeof(sid_raw), session_id);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	ra_secure_zero(sid_raw, sizeof(sid_raw));
	sha256_hex(token_hex, strlen(token_hex), token_hash);

	char ua_hash[17];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);

	int64_t now = ra_now_sec(st);
	int64_t expires_at = now + st->session_ttl_s;

	char aid_s[32], ruid_s[32], now_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(ruid_s, sizeof(ruid_s), "%" PRId64, prof.user_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *iparams[12] = {
	    session_id,      aid_s,  prof.username, prof.display_name,
	    prof.avatar_url, ruid_s, token_hash,    is_admin ? "true" : "false",
	    ua_hash,         ip,     now_s,         exp_s,
	};
	hw_app_pg_result ires = {0};
	int irc = pg_exec(st->pg,
	                  "INSERT INTO roblox_sessions "
	                  "(session_id, account_id, username, display_name, avatar_url, roblox_user_id, "
	                  " token_hash, is_admin, ua_hash, client_ip, created_at, last_refreshed_at, expires_at) "
	                  "VALUES ($1, $2::bigint, $3, $4, $5, $6::bigint, $7, $8::boolean, $9, $10, "
	                  " $11::bigint, $11::bigint, $12::bigint)",
	                  12, iparams, &ires);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (irc != 0) {
		ra_secure_zero(token_hex, sizeof(token_hex));
		pg_result_free(&ires);
		ra_audit(st, "login", "error", account_id, session_id, ip, "session_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session storage failed\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	ra_rl_clear_fail(st, ip_key);
	ra_rl_clear_fail(st, acct_key);

	set_session_cookie_hdr(resp, token_hex, st->session_ttl_s);
	ra_secure_zero(token_hex, sizeof(token_hex));

	ra_audit(st, "login", "ok", account_id, session_id, ip, "session_created");
	if (resp_session_json_ex(resp, 200, account_id, session_id, prof.user_id, prof.username, prof.display_name,
	                         prof.avatar_url, expires_at, now, is_admin) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	return 1;
}

// GET /roblox/account/session (and alias GET /roblox/account/me)
static int handle_get_session(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char token[128];
	if (!extract_session_token(req, token)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "missing_session_cookie");
		resp_auth_error(resp, 401, 0, "not signed in", NULL, "Authorization has been denied for this request.");
		return 1;
	}
	char token_hash[65];
	sha256_hex(token, strlen(token), token_hash);

	int64_t now = ra_now_sec(st);
	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	const char *params[2] = {token_hash, now_s};
	hw_app_pg_result res = {0};
	int qrc = pg_exec(st->pg,
	                  "SELECT s.session_id, s.account_id, s.roblox_user_id, s.username, s.display_name, s.avatar_url, "
	                  "       s.expires_at, s.last_refreshed_at, s.ua_hash, "
	                  "       COALESCE(a.is_guest, FALSE), COALESCE(a.guest_gender, 0), "
	                  "       COALESCE(a.is_admin, s.is_admin, FALSE) "
	                  "FROM roblox_sessions s "
	                  "LEFT JOIN roblox_accounts a ON a.account_id = s.account_id "
	                  "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > $2::bigint "
	                  "  AND COALESCE(a.enabled, TRUE) = TRUE LIMIT 1",
	                  2, params, &res);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (qrc != 0) {
		ra_secure_zero(token, sizeof(token));
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 12) {
		ra_secure_zero(token, sizeof(token));
		pg_result_free(&res);
		ra_audit(st, "denied", "denied", 0, NULL, ip, "invalid_or_expired_session");
		resp_auth_error(resp, 401, 0, "not signed in", NULL, "Authorization has been denied for this request.");
		return 1;
	}

	const char *session_id = res.rows[0].cols[0] ? res.rows[0].cols[0] : "";
	int64_t account_id = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
	int64_t ruid = res.rows[0].cols[2] ? strtoll(res.rows[0].cols[2], NULL, 10) : 0;
	const char *username = res.rows[0].cols[3] ? res.rows[0].cols[3] : "";
	const char *display_name = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
	const char *avatar_url = res.rows[0].cols[5] ? res.rows[0].cols[5] : "";
	int64_t expires_at = res.rows[0].cols[6] ? strtoll(res.rows[0].cols[6], NULL, 10) : 0;
	int64_t last_refreshed = res.rows[0].cols[7] ? strtoll(res.rows[0].cols[7], NULL, 10) : 0;
	int is_guest = (res.rows[0].cols[9] && (res.rows[0].cols[9][0] == 't' || res.rows[0].cols[9][0] == '1')) ? 1 : 0;
	int guest_gender = res.rows[0].cols[10] ? (int)strtol(res.rows[0].cols[10], NULL, 10) : 0;
	int is_admin = (res.rows[0].cols[11] && (res.rows[0].cols[11][0] == 't' || res.rows[0].cols[11][0] == '1')) ? 1 : 0;

	// Enforce account isolation: reject explicit cross-account reads via header or query param.
	char req_acct[32] = "";
	const char *hdr_acct = req_hdr(req, "X-Account-Id");
	if (hdr_acct && hdr_acct[0]) {
		snprintf(req_acct, sizeof(req_acct), "%s", hdr_acct);
	} else {
		(void)query_get_param(req->query, "accountId", req_acct, sizeof(req_acct));
	}
	if (req_acct[0]) {
		int64_t target_id = 0;
		if (!parse_positive_i64(req_acct, &target_id) || target_id != account_id) {
			ra_secure_zero(token, sizeof(token));
			ra_audit(st, "denied", "denied", account_id, session_id, ip, "cross_account_read_denied");
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"forbidden\"}\n");
			return 1;
		}
	}

	// Sliding session renewal: automatically extend sessions with < 50% TTL remaining
	// (upgrades legacy 1-hour sessions to 30 days on the next page load).
	if (expires_at - now < (int64_t)st->session_ttl_s / 2 && session_id[0]) {
		int64_t new_exp = now + (int64_t)st->session_ttl_s;
		char exp_s[32];
		snprintf(exp_s, sizeof(exp_s), "%" PRId64, new_exp);
		const char *uparams[3] = {exp_s, now_s, session_id};
		hw_app_pg_result ures = {0};
		if (pg_exec(st->pg,
		            "UPDATE roblox_sessions SET expires_at = $1::bigint, last_refreshed_at = $2::bigint "
		            "WHERE session_id = $3 AND revoked_at IS NULL",
		            3, uparams, &ures) == 0) {
			expires_at = new_exp;
			last_refreshed = now;
			set_session_cookie_hdr(resp, token, st->session_ttl_s);
		}
		pg_result_free(&ures);
	}
	ra_secure_zero(token, sizeof(token));

	if (is_guest) {
		if (resp_guest_json(resp, 200, account_id, username, guest_gender) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		}
	} else if (resp_session_json_ex(resp, 200, account_id, session_id, ruid, username, display_name, avatar_url,
	                                expires_at, last_refreshed, is_admin) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	pg_result_free(&res);
	return 1;
}

// POST /roblox/account/refresh
static int handle_refresh(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "refresh_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char old_token[128];
	if (!extract_session_token(req, old_token)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "refresh_missing_session");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"not signed in\"}\n");
		return 1;
	}
	char old_hash[65];
	sha256_hex(old_token, strlen(old_token), old_hash);
	ra_secure_zero(old_token, sizeof(old_token));

	char now_s[32];
	int64_t now = ra_now_sec(st);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	const char *qparams[2] = {old_hash, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT s.session_id, s.account_id, s.ua_hash, a.cookie_path, a.enabled, "
	            "       a.is_local, a.account_name, a.display_name, a.avatar_url, "
	            "       COALESCE(a.is_guest, FALSE), COALESCE(a.guest_gender, 0), "
	            "       COALESCE(a.is_admin, s.is_admin, FALSE) "
	            "FROM roblox_sessions s "
	            "JOIN roblox_accounts a ON a.account_id = s.account_id "
	            "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > $2::bigint LIMIT 1",
	            2, qparams, &res) != 0) {
		pg_result_free(&res);
		ra_audit(st, "refresh", "error", 0, NULL, ip, "db_query_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 12) {
		pg_result_free(&res);
		ra_audit(st, "denied", "denied", 0, NULL, ip, "refresh_invalid_session");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"not signed in\"}\n");
		return 1;
	}

	char session_id[128];
	snprintf(session_id, sizeof(session_id), "%s", res.rows[0].cols[0] ? res.rows[0].cols[0] : "");
	int64_t account_id = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
	char cookie_override[512] = "";
	if (res.rows[0].cols[3] && res.rows[0].cols[3][0]) {
		snprintf(cookie_override, sizeof(cookie_override), "%s", res.rows[0].cols[3]);
	}
	int enabled = (res.rows[0].cols[4] && (res.rows[0].cols[4][0] == 't' || res.rows[0].cols[4][0] == '1')) ? 1 : 0;
	int is_local = (res.rows[0].cols[5] && (res.rows[0].cols[5][0] == 't' || res.rows[0].cols[5][0] == '1')) ? 1 : 0;
	char local_name[64] = "";
	char local_display[64] = "";
	char local_avatar[512] = "";
	if (res.rows[0].cols[6]) snprintf(local_name, sizeof(local_name), "%s", res.rows[0].cols[6]);
	if (res.rows[0].cols[7]) snprintf(local_display, sizeof(local_display), "%s", res.rows[0].cols[7]);
	if (res.rows[0].cols[8]) snprintf(local_avatar, sizeof(local_avatar), "%s", res.rows[0].cols[8]);
	int is_guest = (res.rows[0].cols[9] && (res.rows[0].cols[9][0] == 't' || res.rows[0].cols[9][0] == '1')) ? 1 : 0;
	int guest_gender = res.rows[0].cols[10] ? (int)strtol(res.rows[0].cols[10], NULL, 10) : 0;
	int is_admin = (res.rows[0].cols[11] && (res.rows[0].cols[11][0] == 't' || res.rows[0].cols[11][0] == '1')) ? 1 : 0;
	pg_result_free(&res);

	if (!enabled) {
		ra_audit(st, "denied", "denied", account_id, session_id, ip, "refresh_disabled");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"not signed in\"}\n");
		return 1;
	}

	hw_roblox_profile prof;
	memset(&prof, 0, sizeof(prof));
	if (is_local) {
		prof.user_id = account_id;
		snprintf(prof.username, sizeof(prof.username), "%s", local_name);
		snprintf(prof.display_name, sizeof(prof.display_name), "%s", local_display[0] ? local_display : local_name);
		snprintf(prof.avatar_url, sizeof(prof.avatar_url), "%s", local_avatar);
	} else {
		// Re-validate operator .ROBLOSECURITY against Roblox and refresh profile metadata.
		char op_cookie[RA_MAX_COOKIE_BYTES];
		size_t op_cookie_len = 0;
		char ferr[256] = "";
		if (ra_copy_operator_cookie(st, cookie_override, op_cookie, sizeof(op_cookie), &op_cookie_len, ferr,
		                            sizeof(ferr)) != 0) {
			ra_secure_zero(op_cookie, sizeof(op_cookie));
			ra_audit(st, "refresh", "error", account_id, session_id, ip, "operator_cookie_unavailable");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"operator credential unavailable\"}\n");
			return 1;
		}

		hw_roblox_fetch_profile_fn fetcher = st->fetch_fn ? st->fetch_fn : ra_default_fetch_profile;
		int frc = fetcher(op_cookie, op_cookie_len, &prof, st->fetch_ud, ferr, sizeof(ferr));
		ra_secure_zero(op_cookie, sizeof(op_cookie));
		if (frc != 0) {
			ra_audit(st, "refresh", "error", account_id, session_id, ip, "upstream_roblox_refresh_failed");
			hw_app_http_resp_set_json(resp, 502, "{\"error\":\"upstream roblox refresh failed\"}\n");
			return 1;
		}
	}

	// Rotate session token atomically (compare-and-swap on old token_hash).
	uint8_t tok_raw[RA_TOKEN_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0) {
		ra_audit(st, "refresh", "error", account_id, session_id, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char new_token[RA_TOKEN_BYTES * 2 + 1];
	char new_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), new_token);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	sha256_hex(new_token, strlen(new_token), new_hash);

	int64_t new_exp = now + st->session_ttl_s;
	char aid_s[32], ruid_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(ruid_s, sizeof(ruid_s), "%" PRId64, prof.user_id);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, new_exp);

	const char *uparams[11] = {
	    new_hash, prof.username, prof.display_name, prof.avatar_url, ruid_s,
	    now_s,    exp_s,         session_id,        aid_s,           old_hash,
	    is_admin ? "true" : "false",
	};
	hw_app_pg_result ures = {0};
	int urc = pg_exec(st->pg,
	                  "UPDATE roblox_sessions "
	                  "SET token_hash = $1, username = $2, display_name = $3, avatar_url = $4, "
	                  "    roblox_user_id = $5::bigint, last_refreshed_at = $6::bigint, expires_at = $7::bigint, "
	                  "    is_admin = $11::boolean "
	                  "WHERE session_id = $8 AND account_id = $9::bigint AND token_hash = $10 AND revoked_at IS NULL "
	                  "RETURNING session_id",
	                  11, uparams, &ures);
	ra_secure_zero(new_hash, sizeof(new_hash));
	ra_secure_zero(old_hash, sizeof(old_hash));
	if (urc != 0) {
		ra_secure_zero(new_token, sizeof(new_token));
		pg_result_free(&ures);
		ra_audit(st, "refresh", "error", account_id, session_id, ip, "rotation_update_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session rotation failed\"}\n");
		return 1;
	}
	if (ures.row_count != 1) {
		ra_secure_zero(new_token, sizeof(new_token));
		pg_result_free(&ures);
		ra_audit(st, "denied", "denied", account_id, session_id, ip, "refresh_token_replay");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"session already rotated or revoked\"}\n");
		return 1;
	}
	pg_result_free(&ures);

	set_session_cookie_hdr(resp, new_token, st->session_ttl_s);
	ra_secure_zero(new_token, sizeof(new_token));

	ra_audit(st, "refresh", "ok", account_id, session_id, ip, "session_rotated");
	if (is_guest) {
		if (resp_guest_json(resp, 200, account_id, prof.username, guest_gender) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		}
	} else if (resp_session_json_ex(resp, 200, account_id, session_id, prof.user_id, prof.username, prof.display_name,
	                                prof.avatar_url, new_exp, now, is_admin) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	return 1;
}

// POST /roblox/account/logout
static int handle_logout(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "lo_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "logout_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char token[128];
	int64_t account_id = 0;
	char session_id[128] = "";

	if (extract_session_token(req, token)) {
		char token_hash[65];
		sha256_hex(token, strlen(token), token_hash);
		ra_secure_zero(token, sizeof(token));

		char now_s[32];
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
		const char *params[2] = {now_s, token_hash};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "UPDATE roblox_sessions SET revoked_at = $1::bigint "
		            "WHERE token_hash = $2 AND revoked_at IS NULL "
		            "RETURNING account_id, session_id",
		            2, params, &res) == 0 &&
		    res.row_count == 1 && res.rows[0].col_count >= 2) {
			account_id = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
			if (res.rows[0].cols[1]) snprintf(session_id, sizeof(session_id), "%s", res.rows[0].cols[1]);
		}
		ra_secure_zero(token_hash, sizeof(token_hash));
		pg_result_free(&res);
	}

	set_session_cookie_hdr(resp, "", 0);
	ra_audit(st, "logout", "ok", account_id, session_id[0] ? session_id : NULL, ip, "session_revoked");
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// ---- Wave-1 W1-ACCT-1: signup, public profile, settings, password rotation, sessions ----------

static int valid_session_id_str(const char *s) {
	if (!s || !s[0]) return 0;
	size_t len = strlen(s);
	if (len > 64) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isxdigit(c) && c != '-' && c != '_') return 0;
	}
	return 1;
}

static int require_auth_session(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                hw_roblox_account_session *out) {
	char err[128] = "";
	int rc = hw_roblox_accounts_lookup_session(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return -1;
	}
	if (rc == 0) {
		ra_audit(st, "denied", "denied", 0, NULL, req_client_ip(req), "not_signed_in");
		resp_auth_error(resp, 401, 0, "not signed in", NULL, "Authorization has been denied for this request.");
		return 0;
	}
	return 1;
}

static int require_claimed_session(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   hw_roblox_account_session *out) {
	int rc = require_auth_session(st, req, resp, out);
	if (rc != 1) return rc;
	if (out->is_guest) {
		ra_audit(st, "denied", "denied", out->account_id, out->session_id, req_client_ip(req), "guest_claim_required");
		resp_auth_error(resp, 403, 403, "claim_required", "GUEST_ACCOUNT_UNCLAIMED",
		                "Claim your Guest account to perform this action.");
		return 0;
	}
	return 1;
}

static int create_session_and_respond(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int status,
                                      int64_t account_id, int is_admin, const hw_roblox_profile *prof,
                                      const char *audit_action) {
	const char *ip = req_client_ip(req);
	uint8_t tok_raw[RA_TOKEN_BYTES];
	uint8_t sid_raw[RA_SESSION_ID_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || hw_sys_random(sid_raw, sizeof(sid_raw)) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_audit(st, audit_action, "error", account_id, NULL, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char token_hex[RA_TOKEN_BYTES * 2 + 1];
	char session_id[RA_SESSION_ID_BYTES * 2 + 1];
	char token_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), token_hex);
	hex_encode_lower(sid_raw, sizeof(sid_raw), session_id);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	ra_secure_zero(sid_raw, sizeof(sid_raw));
	sha256_hex(token_hex, strlen(token_hex), token_hash);

	char ua_hash[17];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);

	int64_t now = ra_now_sec(st);
	int64_t expires_at = now + st->session_ttl_s;

	char aid_s[32], ruid_s[32], now_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(ruid_s, sizeof(ruid_s), "%" PRId64, prof->user_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *iparams[12] = {
	    session_id,       aid_s,  prof->username, prof->display_name,
	    prof->avatar_url, ruid_s, token_hash,     is_admin ? "true" : "false",
	    ua_hash,          ip,     now_s,          exp_s,
	};
	hw_app_pg_result ires = {0};
	int irc = pg_exec(st->pg,
	                  "INSERT INTO roblox_sessions "
	                  "(session_id, account_id, username, display_name, avatar_url, roblox_user_id, "
	                  " token_hash, is_admin, ua_hash, client_ip, created_at, last_refreshed_at, expires_at) "
	                  "VALUES ($1, $2::bigint, $3, $4, $5, $6::bigint, $7, $8::boolean, $9, $10, "
	                  " $11::bigint, $11::bigint, $12::bigint)",
	                  12, iparams, &ires);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (irc != 0) {
		ra_secure_zero(token_hex, sizeof(token_hex));
		pg_result_free(&ires);
		ra_audit(st, audit_action, "error", account_id, session_id, ip, "session_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session storage failed\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	set_session_cookie_hdr(resp, token_hex, st->session_ttl_s);
	ra_secure_zero(token_hex, sizeof(token_hex));

	ra_audit(st, audit_action, "ok", account_id, session_id, ip, "session_created");
	if (resp_session_json_ex(resp, status, account_id, session_id, prof->user_id, prof->username, prof->display_name,
	                         prof->avatar_url, expires_at, now, is_admin) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	return 1;
}

// ---- Cross-device Quick Sign-in pairing store ------------------------------------------------

static int ra_quick_normalize_code(const char *in, char out[RA_QUICK_CODE_LEN + 1]) {
	if (!in || !out) return -1;
	size_t n = 0;
	for (const char *p = in; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (!isalnum(c)) return -1;
		if (n >= RA_QUICK_CODE_LEN) return -1;
		out[n++] = (char)toupper(c);
	}
	if (n != RA_QUICK_CODE_LEN) return -1;
	out[n] = '\0';
	return 0;
}

static void ra_quick_display_code(const char code[RA_QUICK_CODE_LEN + 1], char out[8]) {
	out[0] = code[0];
	out[1] = code[1];
	out[2] = code[2];
	out[3] = '-';
	out[4] = code[3];
	out[5] = code[4];
	out[6] = code[5];
	out[7] = '\0';
}

static int ra_quick_const_eq(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la == 0 || la != lb) return 0;
	unsigned char diff = 0;
	for (size_t i = 0; i < la; i++) diff |= (unsigned char)(a[i] ^ b[i]);
	return diff == 0;
}

static void ra_quick_format_iso(int64_t epoch_s, char out[32]) {
	time_t t = (time_t)epoch_s;
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	if (gmtime_r(&t, &tm_utc) == NULL || strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm_utc) == 0) {
		snprintf(out, 32, "%" PRId64, epoch_s);
	}
}

static void ra_quick_purge_expired_locked(ra_state *st, int64_t now) {
	for (size_t i = 0; i < RA_MAX_QUICK_SLOTS; i++) {
		if (st->quick_slots[i].status != RA_QUICK_EMPTY && st->quick_slots[i].expires_at <= now) {
			ra_secure_zero(&st->quick_slots[i], sizeof(st->quick_slots[i]));
		}
	}
}

static ra_quick_slot *ra_quick_find_locked(ra_state *st, const char *code) {
	for (size_t i = 0; i < RA_MAX_QUICK_SLOTS; i++) {
		if (st->quick_slots[i].status != RA_QUICK_EMPTY && strcmp(st->quick_slots[i].code, code) == 0) {
			return &st->quick_slots[i];
		}
	}
	return NULL;
}

static int ra_quick_gen_code(char out[RA_QUICK_CODE_LEN + 1]) {
	static const char k_alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // 32 chars, unbiased mask
	uint8_t raw[RA_QUICK_CODE_LEN];
	if (hw_sys_random(raw, sizeof(raw)) != 0) return -1;
	for (size_t i = 0; i < RA_QUICK_CODE_LEN; i++) out[i] = k_alpha[raw[i] & 31u];
	out[RA_QUICK_CODE_LEN] = '\0';
	return 0;
}

// ---- Email One-Time Code (OTP) sign-in --------------------------------------------------------

static void ra_otp_purge_expired_locked(ra_state *st, int64_t now) {
	for (size_t i = 0; i < RA_MAX_OTP_SLOTS; i++) {
		if (st->otp_slots[i].active && st->otp_slots[i].expires_at <= now) {
			ra_secure_zero(&st->otp_slots[i], sizeof(st->otp_slots[i]));
		}
	}
}

static ra_otp_slot *ra_otp_find_locked(ra_state *st, const char *token) {
	ra_otp_slot *hit = NULL;
	for (size_t i = 0; i < RA_MAX_OTP_SLOTS; i++) {
		if (st->otp_slots[i].active && ra_quick_const_eq(st->otp_slots[i].token, token)) {
			hit = &st->otp_slots[i];
		}
	}
	return hit;
}

static int ra_otp_gen_code(char out[RA_OTP_CODE_LEN + 1]) {
	for (size_t i = 0; i < RA_OTP_CODE_LEN; i++) {
		uint8_t b = 0;
		do {
			if (hw_sys_random(&b, 1) != 0) return -1;
		} while (b >= 250u); // unbiased mod 10
		out[i] = (char)('0' + (b % 10u));
	}
	out[RA_OTP_CODE_LEN] = '\0';
	return 0;
}

static void ra_trim_ascii(char *s) {
	if (!s) return;
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, strlen(s + start) + 1);
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
}

static int ra_has_ctrl_chars(const char *s) {
	if (!s) return 0;
	for (size_t i = 0; s[i]; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20u || c == 0x7fu) return 1;
	}
	return 0;
}

// POST /roblox/account/otp/send (alias POST /otp-service/v1/sendCodeForUser)
static int handle_otp_send(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "otp_ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "otp_send_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Enter your username or email.");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char identifier[256] = "";
	if (json_get_str(body_str, "contactValue", identifier, sizeof(identifier)) != 0 &&
	    json_get_str(body_str, "email", identifier, sizeof(identifier)) != 0 &&
	    json_get_str(body_str, "username", identifier, sizeof(identifier)) != 0) {
		(void)json_get_str(body_str, "cvalue", identifier, sizeof(identifier));
	}
	ra_secure_zero(body_str, sizeof(body_str));
	ra_trim_ascii(identifier);
	if (!identifier[0] || (!ra_valid_email(identifier) && strlen(identifier) > 64)) {
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Enter a valid username or email.");
		return 1;
	}

	// Look up account by username or verified email (same SELECT column layout as handle_login).
	const char *params[1] = {identifier};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT account_id, cred_salt, cred_hash, cookie_path, is_admin, enabled, "
	            "       is_local, display_name, avatar_url, COALESCE(is_guest, FALSE), account_name "
	            "FROM roblox_accounts "
	            "WHERE LOWER(account_name) = LOWER($1) "
	            "   OR (email IS NOT NULL AND email_verified = TRUE AND LOWER(email) = LOWER($1)) "
	            "LIMIT 1",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		ra_audit(st, "otp_send", "error", 0, NULL, ip, "db_query_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	int found = (res.row_count == 1 && res.rows[0].col_count >= 10 && res.rows[0].cols[0]);
	int64_t account_id = 0;
	int is_admin = 0;
	int enabled = 0;
	int is_guest = 0;
	char canon_user[64] = "";
	char display_name[64] = "";
	char avatar_url[512] = "";
	if (found) {
		account_id = strtoll(res.rows[0].cols[0], NULL, 10);
		is_admin = (res.rows[0].cols[4] && (res.rows[0].cols[4][0] == 't' || res.rows[0].cols[4][0] == '1')) ? 1 : 0;
		enabled = (res.rows[0].cols[5] && (res.rows[0].cols[5][0] == 't' || res.rows[0].cols[5][0] == '1')) ? 1 : 0;
		if (res.rows[0].cols[7] && res.rows[0].cols[7][0]) {
			snprintf(display_name, sizeof(display_name), "%s", res.rows[0].cols[7]);
		}
		if (res.rows[0].cols[8] && res.rows[0].cols[8][0]) {
			snprintf(avatar_url, sizeof(avatar_url), "%s", res.rows[0].cols[8]);
		}
		is_guest = (res.rows[0].cols[9] && (res.rows[0].cols[9][0] == 't' || res.rows[0].cols[9][0] == '1')) ? 1 : 0;
		if (res.rows[0].col_count >= 11 && res.rows[0].cols[10] && res.rows[0].cols[10][0]) {
			snprintf(canon_user, sizeof(canon_user), "%s", res.rows[0].cols[10]);
		}
	}
	pg_result_free(&res);

	if (!found || !enabled || is_guest) {
		ra_audit(st, "denied", "denied", account_id, NULL, ip, "otp_account_not_found");
		resp_auth_error(resp, 404, 0, "AccountNotFound", "ACCOUNT_NOT_FOUND", "No matching account found.");
		return 1;
	}

	uint8_t tok_raw[RA_OTP_TOKEN_BYTES];
	char otp_token[RA_OTP_TOKEN_BYTES * 2 + 1];
	char code[RA_OTP_CODE_LEN + 1];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || ra_otp_gen_code(code) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_secure_zero(code, sizeof(code));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	hex_encode_lower(tok_raw, sizeof(tok_raw), otp_token);
	ra_secure_zero(tok_raw, sizeof(tok_raw));

	int64_t now = ra_now_sec(st);
	pthread_mutex_lock(&st->otp_mu);
	ra_otp_purge_expired_locked(st, now);

	size_t victim = 0;
	for (size_t i = 0; i < RA_MAX_OTP_SLOTS; i++) {
		if (!st->otp_slots[i].active) {
			victim = i;
			break;
		}
		if (st->otp_slots[i].created_at < st->otp_slots[victim].created_at) victim = i;
	}
	ra_otp_slot *slot = &st->otp_slots[victim];
	ra_secure_zero(slot, sizeof(*slot));
	memcpy(slot->token, otp_token, sizeof(otp_token));
	memcpy(slot->code, code, sizeof(code));
	slot->active = 1;
	slot->attempts = 0;
	slot->created_at = now;
	slot->expires_at = now + RA_OTP_TTL_SEC;
	slot->account_id = account_id;
	const char *slot_uname = canon_user[0] ? canon_user : identifier;
	snprintf(slot->username, sizeof(slot->username), "%.63s", slot_uname);
	snprintf(slot->display_name, sizeof(slot->display_name), "%.63s", display_name[0] ? display_name : slot_uname);
	snprintf(slot->avatar_url, sizeof(slot->avatar_url), "%s", avatar_url);
	slot->is_admin = is_admin;
	pthread_mutex_unlock(&st->otp_mu);

	ra_audit(st, "otp_send", "ok", account_id, NULL, ip, "local_delivery");

	char out[256];
	snprintf(out, sizeof(out),
	         "{\"ok\":true,\"otpSessionToken\":\"%s\",\"ttlSeconds\":%d,\"delivery\":\"local\",\"code\":\"%s\"}\n",
	         otp_token, RA_OTP_TTL_SEC, code);
	ra_secure_zero(otp_token, sizeof(otp_token));
	ra_secure_zero(code, sizeof(code));
	hw_app_http_resp_set_json(resp, 200, out);
	ra_secure_zero(out, sizeof(out));
	return 1;
}

// POST /roblox/account/otp/resend (alias POST /otp-service/v1/resendCode)
static int handle_otp_resend(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "otp_ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "otp_resend_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Missing OTP session token.");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char otp_token[128] = "";
	int parsed = (json_get_str(body_str, "otpSessionToken", otp_token, sizeof(otp_token)) == 0 && otp_token[0]);
	ra_secure_zero(body_str, sizeof(body_str));
	if (!parsed) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Missing OTP session token.");
		return 1;
	}

	char new_code[RA_OTP_CODE_LEN + 1];
	if (ra_otp_gen_code(new_code) != 0) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	int64_t account_id = 0;
	int result_code = 0; // 0=ok, 1=not_found, 2=expired
	pthread_mutex_lock(&st->otp_mu);
	ra_otp_slot *slot = ra_otp_find_locked(st, otp_token);
	if (!slot) {
		result_code = 1;
	} else if (slot->expires_at <= now) {
		ra_secure_zero(slot, sizeof(*slot));
		result_code = 2;
	} else {
		memcpy(slot->code, new_code, sizeof(new_code));
		slot->attempts = 0;
		slot->created_at = now;
		slot->expires_at = now + RA_OTP_TTL_SEC;
		account_id = slot->account_id;
	}
	pthread_mutex_unlock(&st->otp_mu);

	if (result_code == 1) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		ra_secure_zero(new_code, sizeof(new_code));
		resp_auth_error(resp, 404, 0, "OtpInvalid", "OTP_NOT_FOUND", "OTP session not found or already used.");
		return 1;
	}
	if (result_code == 2) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		ra_secure_zero(new_code, sizeof(new_code));
		resp_auth_error(resp, 410, 0, "OtpExpired", "OTP_EXPIRED", "One-time code expired. Request a new code.");
		return 1;
	}

	ra_audit(st, "otp_resend", "ok", account_id, NULL, ip, "local_delivery");

	char out[256];
	snprintf(out, sizeof(out),
	         "{\"ok\":true,\"otpSessionToken\":\"%s\",\"ttlSeconds\":%d,\"delivery\":\"local\",\"code\":\"%s\"}\n",
	         otp_token, RA_OTP_TTL_SEC, new_code);
	ra_secure_zero(otp_token, sizeof(otp_token));
	ra_secure_zero(new_code, sizeof(new_code));
	hw_app_http_resp_set_json(resp, 200, out);
	ra_secure_zero(out, sizeof(out));
	return 1;
}

// POST /roblox/account/otp/validate (alias POST /otp-service/v1/validateCode)
static int handle_otp_validate(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "otp_val_ip:%.112s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "otp_validate_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Enter the 6-digit one-time code.");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char otp_token[128] = "";
	char pass_code[32] = "";
	int has_tok = (json_get_str(body_str, "otpSessionToken", otp_token, sizeof(otp_token)) == 0 && otp_token[0]);
	if (has_tok && json_get_str(body_str, "passCode", pass_code, sizeof(pass_code)) != 0) {
		(void)json_get_str(body_str, "code", pass_code, sizeof(pass_code));
	}
	ra_secure_zero(body_str, sizeof(body_str));
	if (!has_tok) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Missing OTP session token.");
		return 1;
	}
	ra_trim_ascii(pass_code);
	if (!pass_code[0]) {
		ra_secure_zero(otp_token, sizeof(otp_token));
		resp_auth_error(resp, 400, 0, "InvalidRequest", "INVALID_REQUEST", "Enter the 6-digit one-time code.");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	int64_t account_id = 0;
	char username[64] = "";
	char display_name[64] = "";
	char avatar_url[512] = "";
	int is_admin = 0;
	int attempts_left = 0;
	int result_code = 0; // 0=ok, 1=not_found, 2=expired, 3=too_many, 4=mismatch

	pthread_mutex_lock(&st->otp_mu);
	ra_otp_slot *slot = ra_otp_find_locked(st, otp_token);
	if (!slot) {
		result_code = 1;
	} else if (slot->expires_at <= now) {
		ra_secure_zero(slot, sizeof(*slot));
		result_code = 2;
	} else if (slot->attempts >= RA_OTP_MAX_ATTEMPTS) {
		ra_secure_zero(slot, sizeof(*slot));
		result_code = 3;
	} else if (strlen(pass_code) != RA_OTP_CODE_LEN || !hw_ct_equal(slot->code, pass_code, RA_OTP_CODE_LEN)) {
		slot->attempts++;
		account_id = slot->account_id;
		if (slot->attempts >= RA_OTP_MAX_ATTEMPTS) {
			ra_secure_zero(slot, sizeof(*slot));
			result_code = 3;
		} else {
			attempts_left = RA_OTP_MAX_ATTEMPTS - slot->attempts;
			result_code = 4;
		}
	} else {
		account_id = slot->account_id;
		snprintf(username, sizeof(username), "%s", slot->username);
		snprintf(display_name, sizeof(display_name), "%s", slot->display_name);
		snprintf(avatar_url, sizeof(avatar_url), "%s", slot->avatar_url);
		is_admin = slot->is_admin;
		// Consume OTP atomically (single-use).
		ra_secure_zero(slot, sizeof(*slot));
	}
	pthread_mutex_unlock(&st->otp_mu);
	ra_secure_zero(otp_token, sizeof(otp_token));
	ra_secure_zero(pass_code, sizeof(pass_code));

	if (result_code == 1) {
		resp_auth_error(resp, 404, 0, "OtpInvalid", "OTP_NOT_FOUND", "OTP session not found or already used.");
		return 1;
	}
	if (result_code == 2) {
		resp_auth_error(resp, 410, 0, "OtpExpired", "OTP_EXPIRED", "One-time code expired. Request a new code.");
		return 1;
	}
	if (result_code == 3) {
		ra_audit(st, "denied", "denied", account_id, NULL, ip, "otp_too_many_attempts");
		resp_auth_error(resp, 429, 0, "TooManyAttempts", "OTP_LOCKED",
		                "Too many incorrect attempts. Request a new code.");
		return 1;
	}
	if (result_code == 4) {
		char msg[96];
		snprintf(msg, sizeof(msg), "Incorrect code. %d attempt%s remaining.", attempts_left,
		         attempts_left == 1 ? "" : "s");
		ra_audit(st, "denied", "denied", account_id, NULL, ip, "otp_wrong_code");
		resp_auth_error(resp, 401, 0, "CodeInvalid", "OTP_INVALID", msg);
		return 1;
	}

	uint8_t tok_raw[RA_TOKEN_BYTES];
	uint8_t sid_raw[RA_SESSION_ID_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || hw_sys_random(sid_raw, sizeof(sid_raw)) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_audit(st, "otp_validate", "error", account_id, NULL, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char token_hex[RA_TOKEN_BYTES * 2 + 1];
	char session_id[RA_SESSION_ID_BYTES * 2 + 1];
	char token_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), token_hex);
	hex_encode_lower(sid_raw, sizeof(sid_raw), session_id);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	ra_secure_zero(sid_raw, sizeof(sid_raw));
	sha256_hex(token_hex, strlen(token_hex), token_hash);

	char ua_hash[17];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);

	int64_t expires_at = now + st->session_ttl_s;
	char aid_s[32], now_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *iparams[12] = {
	    session_id, aid_s, username, display_name, avatar_url, aid_s, token_hash, is_admin ? "true" : "false",
	    ua_hash,    ip,    now_s,    exp_s,
	};
	hw_app_pg_result ires = {0};
	int irc = pg_exec(st->pg,
	                  "INSERT INTO roblox_sessions "
	                  "(session_id, account_id, username, display_name, avatar_url, roblox_user_id, "
	                  " token_hash, is_admin, ua_hash, client_ip, created_at, last_refreshed_at, expires_at) "
	                  "VALUES ($1, $2::bigint, $3, $4, $5, $6::bigint, $7, $8::boolean, $9, $10, "
	                  " $11::bigint, $11::bigint, $12::bigint)",
	                  12, iparams, &ires);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (irc != 0) {
		ra_secure_zero(token_hex, sizeof(token_hex));
		pg_result_free(&ires);
		ra_audit(st, "otp_validate", "error", account_id, session_id, ip, "session_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session storage failed\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	set_session_cookie_hdr(resp, token_hex, st->session_ttl_s);
	ra_secure_zero(token_hex, sizeof(token_hex));

	ra_audit(st, "otp_validate", "ok", account_id, session_id, ip, "session_created");

	hw_buf b;
	hw_buf_init(&b);
	char utail[128];
	int utn = snprintf(utail, sizeof(utail),
	                   ",\"isGuest\":false,\"isAdmin\":%s,\"authenticated\":true},\"expiresAt\":%" PRId64 "}\n",
	                   is_admin ? "true" : "false", expires_at);
	int ok = (utn > 0 && (size_t)utn < sizeof(utail) &&
	          hw_buf_append(&b, "{\"ok\":true,\"authenticated\":true,\"sessionId\":", 44) == 0 &&
	          json_append_str(&b, session_id) == 0 && hw_buf_append(&b, ",\"user\":{\"id\":", 14) == 0 &&
	          json_append_str(&b, aid_s) == 0 && hw_buf_append(&b, ",\"userId\":", 10) == 0 &&
	          json_append_str(&b, aid_s) == 0 && hw_buf_append(&b, ",\"username\":", 12) == 0 &&
	          json_append_str(&b, username) == 0 && hw_buf_append(&b, ",\"displayName\":", 15) == 0 &&
	          json_append_str(&b, display_name[0] ? display_name : username) == 0 &&
	          hw_buf_append(&b, ",\"avatarUrl\":", 13) == 0 && json_append_str(&b, avatar_url) == 0 &&
	          hw_buf_append(&b, utail, (size_t)utn) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

// POST /roblox/account/quick-login/create (alias POST /v1/login/create)
static int handle_quick_create(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ql_ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "quick_login_create_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	uint8_t key_raw[RA_QUICK_KEY_BYTES];
	if (hw_sys_random(key_raw, sizeof(key_raw)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char private_key[RA_QUICK_KEY_BYTES * 2 + 1];
	hex_encode_lower(key_raw, sizeof(key_raw), private_key);
	ra_secure_zero(key_raw, sizeof(key_raw));

	int64_t now = ra_now_sec(st);
	int64_t expires_at = now + RA_QUICK_TTL_SEC;
	char code[RA_QUICK_CODE_LEN + 1] = "";

	pthread_mutex_lock(&st->quick_mu);
	ra_quick_purge_expired_locked(st, now);

	int found_unique = 0;
	for (int attempt = 0; attempt < 8; attempt++) {
		if (ra_quick_gen_code(code) != 0) {
			pthread_mutex_unlock(&st->quick_mu);
			ra_secure_zero(private_key, sizeof(private_key));
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
			return 1;
		}
		if (!ra_quick_find_locked(st, code)) {
			found_unique = 1;
			break;
		}
	}
	if (!found_unique) {
		pthread_mutex_unlock(&st->quick_mu);
		ra_secure_zero(private_key, sizeof(private_key));
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"code allocation busy\"}\n");
		return 1;
	}

	size_t victim = 0;
	size_t cancelled_victim = RA_MAX_QUICK_SLOTS;
	for (size_t i = 0; i < RA_MAX_QUICK_SLOTS; i++) {
		if (st->quick_slots[i].status == RA_QUICK_EMPTY) {
			victim = i;
			cancelled_victim = RA_MAX_QUICK_SLOTS;
			break;
		}
		if (st->quick_slots[i].status == RA_QUICK_CANCELLED &&
		    (cancelled_victim == RA_MAX_QUICK_SLOTS ||
		     st->quick_slots[i].created_at < st->quick_slots[cancelled_victim].created_at)) {
			cancelled_victim = i;
		}
		if (st->quick_slots[i].created_at < st->quick_slots[victim].created_at) victim = i;
	}
	if (cancelled_victim < RA_MAX_QUICK_SLOTS) victim = cancelled_victim;
	ra_quick_slot *slot = &st->quick_slots[victim];
	ra_secure_zero(slot, sizeof(*slot));
	memcpy(slot->code, code, RA_QUICK_CODE_LEN + 1);
	memcpy(slot->private_key, private_key, sizeof(private_key));
	slot->status = RA_QUICK_CREATED;
	slot->created_at = now;
	slot->expires_at = expires_at;
	pthread_mutex_unlock(&st->quick_mu);

	char display_code[8];
	ra_quick_display_code(code, display_code);
	char exp_iso[32];
	ra_quick_format_iso(expires_at, exp_iso);

	char body[512];
	snprintf(body, sizeof(body),
	         "{\"code\":\"%s\",\"displayCode\":\"%s\",\"privateKey\":\"%s\","
	         "\"expirationTime\":\"%s\",\"status\":\"Created\",\"ttlSeconds\":%d}\n",
	         code, display_code, private_key, exp_iso, RA_QUICK_TTL_SEC);
	ra_secure_zero(private_key, sizeof(private_key));
	hw_app_http_resp_set_json(resp, 200, body);
	ra_secure_zero(body, sizeof(body));
	return 1;
}

// POST /roblox/account/quick-login/status (alias POST /v1/login/status)
static int handle_quick_status(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ql_st_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "quick_login_status_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		hw_app_http_resp_set_json(resp, 200, "{\"status\":\"CodeInvalid\"}\n");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char raw_code[64] = "";
	char private_key[128] = "";
	char code[RA_QUICK_CODE_LEN + 1] = "";
	int parsed = (json_get_str(body_str, "code", raw_code, sizeof(raw_code)) == 0 &&
	              json_get_str(body_str, "privateKey", private_key, sizeof(private_key)) == 0 &&
	              ra_quick_normalize_code(raw_code, code) == 0);
	ra_secure_zero(body_str, sizeof(body_str));
	if (!parsed) {
		ra_secure_zero(private_key, sizeof(private_key));
		hw_app_http_resp_set_json(resp, 200, "{\"status\":\"CodeInvalid\"}\n");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	const char *status_str = "CodeInvalid";
	int64_t expires_at = 0;

	pthread_mutex_lock(&st->quick_mu);
	ra_quick_slot *slot = ra_quick_find_locked(st, code);
	if (slot) {
		if (!ra_quick_const_eq(slot->private_key, private_key)) {
			status_str = "CodeInvalid";
		} else if (slot->expires_at <= now) {
			ra_secure_zero(slot, sizeof(*slot));
			status_str = "CodeExpired";
		} else {
			expires_at = slot->expires_at;
			if (slot->status == RA_QUICK_CREATED) {
				status_str = "Created";
			} else if (slot->status == RA_QUICK_VALIDATED) {
				status_str = "Validated";
			} else if (slot->status == RA_QUICK_CANCELLED) {
				status_str = "Cancelled";
			}
		}
	}
	pthread_mutex_unlock(&st->quick_mu);
	ra_secure_zero(private_key, sizeof(private_key));

	if (expires_at > 0 && (strcmp(status_str, "Created") == 0 || strcmp(status_str, "Validated") == 0)) {
		char display_code[8];
		ra_quick_display_code(code, display_code);
		char exp_iso[32];
		ra_quick_format_iso(expires_at, exp_iso);
		char out[256];
		snprintf(out, sizeof(out), "{\"status\":\"%s\",\"displayCode\":\"%s\",\"expirationTime\":\"%s\"}\n", status_str,
		         display_code, exp_iso);
		hw_app_http_resp_set_json(resp, 200, out);
	} else {
		char out[128];
		snprintf(out, sizeof(out), "{\"status\":\"%s\"}\n", status_str);
		hw_app_http_resp_set_json(resp, 200, out);
	}
	return 1;
}

// POST /roblox/account/quick-login/cancel (alias POST /v1/login/cancel)
static int handle_quick_cancel(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ql_ccl_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "quick_login_cancel_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		hw_app_http_resp_set_json(resp, 200, "{\"status\":\"CodeInvalid\"}\n");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char raw_code[64] = "";
	char private_key[128] = "";
	char code[RA_QUICK_CODE_LEN + 1] = "";
	int parsed = (json_get_str(body_str, "code", raw_code, sizeof(raw_code)) == 0 &&
	              json_get_str(body_str, "privateKey", private_key, sizeof(private_key)) == 0 &&
	              ra_quick_normalize_code(raw_code, code) == 0);
	ra_secure_zero(body_str, sizeof(body_str));
	if (!parsed) {
		ra_secure_zero(private_key, sizeof(private_key));
		hw_app_http_resp_set_json(resp, 200, "{\"status\":\"CodeInvalid\"}\n");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	int cancelled = 0;
	pthread_mutex_lock(&st->quick_mu);
	ra_quick_slot *slot = ra_quick_find_locked(st, code);
	if (slot && slot->expires_at > now && ra_quick_const_eq(slot->private_key, private_key)) {
		slot->status = RA_QUICK_CANCELLED;
		cancelled = 1;
	}
	pthread_mutex_unlock(&st->quick_mu);
	ra_secure_zero(private_key, sizeof(private_key));

	hw_app_http_resp_set_json(resp, 200, cancelled ? "{\"status\":\"Cancelled\"}\n" : "{\"status\":\"CodeInvalid\"}\n");
	return 1;
}

// POST /roblox/account/quick-login/approve (aliases POST /v1/login/enterCode, POST /v1/login/confirm)
static int handle_quick_approve(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	const char *ip = req_client_ip(req);
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "ql_app:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "quick_login_approve_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		resp_auth_error(resp, 400, 0, "CodeInvalid", "CodeInvalid", "Enter a valid 6-character Quick Sign-in code.");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char raw_code[64] = "";
	char code[RA_QUICK_CODE_LEN + 1] = "";
	int parsed = (json_get_str(body_str, "code", raw_code, sizeof(raw_code)) == 0 &&
	              ra_quick_normalize_code(raw_code, code) == 0);
	ra_secure_zero(body_str, sizeof(body_str));
	if (!parsed) {
		resp_auth_error(resp, 400, 0, "CodeInvalid", "CodeInvalid", "Enter a valid 6-character Quick Sign-in code.");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	int result_code = 0; // 0=ok, 1=not_found, 2=expired, 3=already_validated, 4=cancelled
	pthread_mutex_lock(&st->quick_mu);
	ra_quick_slot *slot = ra_quick_find_locked(st, code);
	if (!slot) {
		result_code = 1;
	} else if (slot->expires_at <= now) {
		ra_secure_zero(slot, sizeof(*slot));
		result_code = 2;
	} else if (slot->status == RA_QUICK_VALIDATED) {
		result_code = 3;
	} else if (slot->status == RA_QUICK_CANCELLED) {
		result_code = 4;
	} else {
		slot->account_id = sess.account_id;
		snprintf(slot->username, sizeof(slot->username), "%s", sess.username);
		snprintf(slot->display_name, sizeof(slot->display_name), "%s",
		         sess.display_name[0] ? sess.display_name : sess.username);
		snprintf(slot->avatar_url, sizeof(slot->avatar_url), "%s", sess.thumbnail);
		slot->is_admin = sess.is_admin;
		slot->status = RA_QUICK_VALIDATED;
	}
	pthread_mutex_unlock(&st->quick_mu);

	if (result_code == 1) {
		resp_auth_error(resp, 404, 0, "CodeInvalid", "CodeInvalid", "Quick Sign-in code not found or already used.");
		return 1;
	}
	if (result_code == 2) {
		resp_auth_error(resp, 410, 0, "CodeExpired", "CodeExpired",
		                "Quick Sign-in code has expired. Generate a new code.");
		return 1;
	}
	if (result_code == 3) {
		resp_auth_error(resp, 409, 0, "CodeAlreadyValidated", "CodeAlreadyValidated",
		                "This Quick Sign-in code has already been approved.");
		return 1;
	}
	if (result_code == 4) {
		resp_auth_error(resp, 409, 0, "Cancelled", "Cancelled", "This Quick Sign-in code was cancelled.");
		return 1;
	}

	ra_audit(st, "quick_login_approve", "ok", sess.account_id, sess.session_id, ip, code);
	char display_code[8];
	ra_quick_display_code(code, display_code);
	char out[128];
	snprintf(out, sizeof(out), "{\"ok\":true,\"status\":\"Validated\",\"displayCode\":\"%s\"}\n", display_code);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// POST /roblox/account/quick-login/redeem (alias POST /v1/login/redeem)
static int handle_quick_redeem(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ql_rdm_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "quick_login_redeem_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char body_str[1024];
	if (!req->body || req->body_len == 0 || req->body_len >= sizeof(body_str)) {
		resp_auth_error(resp, 400, 0, "CodeInvalid", "CodeInvalid", "Invalid Quick Sign-in credentials.");
		return 1;
	}
	memcpy(body_str, req->body, req->body_len);
	body_str[req->body_len] = '\0';

	char raw_code[64] = "";
	char private_key[128] = "";
	char code[RA_QUICK_CODE_LEN + 1] = "";
	int parsed = (json_get_str(body_str, "code", raw_code, sizeof(raw_code)) == 0 &&
	              json_get_str(body_str, "privateKey", private_key, sizeof(private_key)) == 0 &&
	              ra_quick_normalize_code(raw_code, code) == 0);
	ra_secure_zero(body_str, sizeof(body_str));
	if (!parsed) {
		ra_secure_zero(private_key, sizeof(private_key));
		resp_auth_error(resp, 400, 0, "CodeInvalid", "CodeInvalid", "Invalid Quick Sign-in credentials.");
		return 1;
	}

	int64_t now = ra_now_sec(st);
	int64_t account_id = 0;
	char username[64] = "";
	char display_name[64] = "";
	char avatar_url[512] = "";
	int is_admin = 0;
	int result_code = 0; // 0=ok, 1=not_found, 2=expired, 3=bad_key, 4=not_validated, 5=cancelled

	pthread_mutex_lock(&st->quick_mu);
	ra_quick_slot *slot = ra_quick_find_locked(st, code);
	if (!slot) {
		result_code = 1;
	} else if (!ra_quick_const_eq(slot->private_key, private_key)) {
		result_code = 3;
	} else if (slot->expires_at <= now) {
		ra_secure_zero(slot, sizeof(*slot));
		result_code = 2;
	} else if (slot->status == RA_QUICK_CANCELLED) {
		result_code = 5;
	} else if (slot->status != RA_QUICK_VALIDATED) {
		result_code = 4;
	} else {
		account_id = slot->account_id;
		snprintf(username, sizeof(username), "%s", slot->username);
		snprintf(display_name, sizeof(display_name), "%s", slot->display_name);
		snprintf(avatar_url, sizeof(avatar_url), "%s", slot->avatar_url);
		is_admin = slot->is_admin;
		// Consume code atomically (single-use).
		ra_secure_zero(slot, sizeof(*slot));
	}
	pthread_mutex_unlock(&st->quick_mu);
	ra_secure_zero(private_key, sizeof(private_key));

	if (result_code == 1) {
		resp_auth_error(resp, 404, 0, "CodeInvalid", "CodeInvalid", "Quick Sign-in code not found or already used.");
		return 1;
	}
	if (result_code == 2) {
		resp_auth_error(resp, 410, 0, "CodeExpired", "CodeExpired", "Quick Sign-in code has expired.");
		return 1;
	}
	if (result_code == 3) {
		resp_auth_error(resp, 403, 0, "CodeInvalid", "CodeInvalid", "Invalid Quick Sign-in private key.");
		return 1;
	}
	if (result_code == 4) {
		resp_auth_error(resp, 409, 0, "Created", "CodeNotApproved", "Quick Sign-in code has not been approved yet.");
		return 1;
	}
	if (result_code == 5) {
		resp_auth_error(resp, 409, 0, "Cancelled", "Cancelled", "Quick Sign-in code was cancelled.");
		return 1;
	}

	uint8_t tok_raw[RA_TOKEN_BYTES];
	uint8_t sid_raw[RA_SESSION_ID_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || hw_sys_random(sid_raw, sizeof(sid_raw)) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_audit(st, "quick_login_redeem", "error", account_id, NULL, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char token_hex[RA_TOKEN_BYTES * 2 + 1];
	char session_id[RA_SESSION_ID_BYTES * 2 + 1];
	char token_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), token_hex);
	hex_encode_lower(sid_raw, sizeof(sid_raw), session_id);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	ra_secure_zero(sid_raw, sizeof(sid_raw));
	sha256_hex(token_hex, strlen(token_hex), token_hash);

	char ua_hash[17];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);

	int64_t expires_at = now + st->session_ttl_s;
	char aid_s[32], now_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *iparams[12] = {
	    session_id, aid_s, username, display_name, avatar_url, aid_s, token_hash, is_admin ? "true" : "false",
	    ua_hash,    ip,    now_s,    exp_s,
	};
	hw_app_pg_result ires = {0};
	int irc = pg_exec(st->pg,
	                  "INSERT INTO roblox_sessions "
	                  "(session_id, account_id, username, display_name, avatar_url, roblox_user_id, "
	                  " token_hash, is_admin, ua_hash, client_ip, created_at, last_refreshed_at, expires_at) "
	                  "VALUES ($1, $2::bigint, $3, $4, $5, $6::bigint, $7, $8::boolean, $9, $10, "
	                  " $11::bigint, $11::bigint, $12::bigint)",
	                  12, iparams, &ires);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (irc != 0) {
		ra_secure_zero(token_hex, sizeof(token_hex));
		pg_result_free(&ires);
		ra_audit(st, "quick_login_redeem", "error", account_id, session_id, ip, "session_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session storage failed\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	set_session_cookie_hdr(resp, token_hex, st->session_ttl_s);
	ra_secure_zero(token_hex, sizeof(token_hex));

	ra_audit(st, "quick_login_redeem", "ok", account_id, session_id, ip, "session_created");

	hw_buf b;
	hw_buf_init(&b);
	char utail[128];
	int utn = snprintf(utail, sizeof(utail),
	                   ",\"isGuest\":false,\"isAdmin\":%s,\"authenticated\":true},\"expiresAt\":%" PRId64 "}\n",
	                   is_admin ? "true" : "false", expires_at);
	int ok = (utn > 0 && (size_t)utn < sizeof(utail) &&
	          hw_buf_append(&b, "{\"ok\":true,\"authenticated\":true,\"sessionId\":", 44) == 0 &&
	          json_append_str(&b, session_id) == 0 && hw_buf_append(&b, ",\"user\":{\"id\":", 14) == 0 &&
	          json_append_str(&b, aid_s) == 0 && hw_buf_append(&b, ",\"userId\":", 10) == 0 &&
	          json_append_str(&b, aid_s) == 0 && hw_buf_append(&b, ",\"username\":", 12) == 0 &&
	          json_append_str(&b, username) == 0 && hw_buf_append(&b, ",\"displayName\":", 15) == 0 &&
	          json_append_str(&b, display_name[0] ? display_name : username) == 0 &&
	          hw_buf_append(&b, ",\"avatarUrl\":", 13) == 0 && json_append_str(&b, avatar_url) == 0 &&
	          hw_buf_append(&b, utail, (size_t)utn) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

// POST /roblox/account/signup
static int handle_signup(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "signup_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing signup payload\"}\n");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char account_name[64] = "";
	char display_name[64] = "";
	char credential[256] = "";
	char gender_str[32] = "";
	if (json_get_str(body, "account", account_name, sizeof(account_name)) != 0) {
		(void)json_get_str(body, "username", account_name, sizeof(account_name));
	}
	(void)json_get_str(body, "displayName", display_name, sizeof(display_name));
	if (json_get_str(body, "credential", credential, sizeof(credential)) != 0) {
		(void)json_get_str(body, "password", credential, sizeof(credential));
	}
	(void)json_get_str(body, "gender", gender_str, sizeof(gender_str));
	ra_secure_zero(body, sizeof(body));

	int gender = 0;
	if (gender_str[0] && parse_guest_gender(gender_str, &gender) != 0) {
		gender = 0;
	}

	const char *val_msg = NULL;
	if (!validate_signup_username(account_name, &val_msg)) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", 0, NULL, ip, "invalid_signup_username");
		resp_auth_error(resp, 400, 4, val_msg, "INVALID_USERNAME", val_msg);
		return 1;
	}
	if (!validate_signup_password(account_name, credential, &val_msg)) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", 0, NULL, ip, "invalid_signup_password");
		resp_auth_error(resp, 400, 7, val_msg, "INVALID_PASSWORD", val_msg);
		return 1;
	}
	size_t cred_len = strlen(credential);
	ra_trim_ascii(display_name);
	if (!display_name[0]) {
		snprintf(display_name, sizeof(display_name), "%s", account_name);
	} else if (ra_has_ctrl_chars(display_name)) {
		ra_secure_zero(credential, sizeof(credential));
		resp_auth_error(resp, 400, 4, "Invalid characters in displayName.", "INVALID_DISPLAY_NAME",
		                "Invalid characters in displayName.");
		return 1;
	}

	// Case-insensitive username uniqueness pre-check (Roblox usernames are case-insensitive unique).
	{
		const char *chk_p[1] = {account_name};
		hw_app_pg_result cres = {0};
		if (pg_exec(st->pg, "SELECT 1 FROM roblox_accounts WHERE LOWER(account_name) = LOWER($1) LIMIT 1", 1, chk_p,
		            &cres) != 0) {
			pg_result_free(&cres);
			ra_secure_zero(credential, sizeof(credential));
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (cres.row_count > 0) {
			pg_result_free(&cres);
			ra_secure_zero(credential, sizeof(credential));
			ra_audit(st, "denied", "denied", 0, NULL, ip, "account_already_exists");
			resp_auth_error(resp, 409, 5, "This username is already in use.", "USERNAME_TAKEN",
			                "This username is already in use.");
			return 1;
		}
		pg_result_free(&cres);
	}

	uint8_t salt_raw[RA_SALT_BYTES];
	if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0) {
		ra_secure_zero(credential, sizeof(credential));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char salt_hex[RA_SALT_BYTES * 2 + 1];
	hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
	ra_secure_zero(salt_raw, sizeof(salt_raw));

	uint8_t hash_raw[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, credential, cred_len, hash_raw);
	ra_secure_zero(credential, sizeof(credential));
	char hash_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(hash_raw, sizeof(hash_raw), hash_hex);
	ra_secure_zero(hash_raw, sizeof(hash_raw));

	int64_t now = ra_now_sec(st);
	char now_s[32], g_s[16];
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(g_s, sizeof(g_s), "%d", gender);
	const char *params[6] = {account_name, salt_hex, hash_hex, display_name, g_s, now_s};
	hw_app_pg_result res = {0};
	int rc_ins = pg_exec(
	    st->pg,
	    "INSERT INTO roblox_accounts "
	    "(account_name, cred_salt, cred_hash, display_name, guest_gender, is_admin, enabled, is_local, created_at, "
	    "updated_at) "
	    "VALUES ($1, $2, $3, $4, $5::smallint, FALSE, TRUE, TRUE, $6::bigint, $6::bigint) "
	    "ON CONFLICT (account_name) DO NOTHING "
	    "RETURNING account_id",
	    6, params, &res);
	ra_secure_zero(salt_hex, sizeof(salt_hex));
	ra_secure_zero(hash_hex, sizeof(hash_hex));
	if (rc_ins != 0) {
		pg_result_free(&res);
		ra_audit(st, "signup", "error", 0, NULL, ip, "db_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
		pg_result_free(&res);
		ra_audit(st, "denied", "denied", 0, NULL, ip, "account_already_exists");
		resp_auth_error(resp, 409, 5, "This username is already in use.", "USERNAME_TAKEN",
		                "This username is already in use.");
		return 1;
	}
	int64_t account_id = strtoll(res.rows[0].cols[0], NULL, 10);
	pg_result_free(&res);

	ra_seed_avatar_for_gender(st, account_id, gender, now);

	hw_roblox_profile prof;
	memset(&prof, 0, sizeof(prof));
	prof.user_id = account_id;
	snprintf(prof.username, sizeof(prof.username), "%s", account_name);
	snprintf(prof.display_name, sizeof(prof.display_name), "%s", display_name);

	return create_session_and_respond(st, req, resp, 201, account_id, 0, &prof, "signup");
}

// POST /roblox/account/guest
static int handle_guest(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "guest_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	int gender = 0;
	int has_gender = 0;
	if (req->body && req->body_len > 0) {
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		char gstr[32] = "";
		if (json_get_str(body, "gender", gstr, sizeof(gstr)) == 0 && gstr[0]) {
			if (parse_guest_gender(gstr, &gender) != 0) {
				hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid guest gender\"}\n");
				return 1;
			}
			has_gender = 1;
		}
	}

	// If caller already holds a valid guest session cookie, update gender if requested and return it.
	hw_roblox_account_session existing;
	char serr[128] = "";
	int lrc = hw_roblox_accounts_lookup_session(req, st->pg, &existing, serr, sizeof(serr));
	if (lrc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (lrc == 1 && !existing.is_guest) {
		// Never overwrite a signed-in user's hw_roblox_sid cookie with a Guest session!
		if (resp_session_json_ex(resp, 200, existing.account_id, existing.session_id, existing.account_id,
		                         existing.username, existing.display_name, existing.thumbnail, existing.expires_at,
		                         existing.created_at, existing.is_admin) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		}
		return 1;
	}
	if (lrc == 1 && existing.is_guest) {
		int cur_gender = existing.guest_gender;
		if (has_gender && gender != cur_gender) {
			char g_s[16], now_s[32], aid_s[32];
			snprintf(g_s, sizeof(g_s), "%d", gender);
			snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
			snprintf(aid_s, sizeof(aid_s), "%" PRId64, existing.account_id);
			const char *uparams[3] = {g_s, now_s, aid_s};
			hw_app_pg_result ures = {0};
			if (pg_exec(st->pg,
			            "UPDATE roblox_accounts SET guest_gender = $1::smallint, updated_at = $2::bigint "
			            "WHERE account_id = $3::bigint AND is_guest = TRUE",
			            3, uparams, &ures) != 0) {
				pg_result_free(&ures);
				hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
				return 1;
			}
			pg_result_free(&ures);
			cur_gender = gender;
		}
		if (resp_guest_json(resp, 200, existing.account_id, existing.username, cur_gender) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		}
		return 1;
	}

	// Mint a new Guest account row with random unguessable credential hash.
	uint8_t salt_raw[RA_SALT_BYTES];
	uint8_t secret_raw[RA_TOKEN_BYTES];
	if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0 || hw_sys_random(secret_raw, sizeof(secret_raw)) != 0) {
		ra_secure_zero(secret_raw, sizeof(secret_raw));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char salt_hex[RA_SALT_BYTES * 2 + 1];
	char secret_hex[RA_TOKEN_BYTES * 2 + 1];
	hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
	ra_secure_zero(salt_raw, sizeof(salt_raw));
	hex_encode_lower(secret_raw, sizeof(secret_raw), secret_hex);
	ra_secure_zero(secret_raw, sizeof(secret_raw));

	uint8_t hash_raw[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, secret_hex, strlen(secret_hex), hash_raw);
	ra_secure_zero(secret_hex, sizeof(secret_hex));
	char hash_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(hash_raw, sizeof(hash_raw), hash_hex);
	ra_secure_zero(hash_raw, sizeof(hash_raw));

	int64_t now = ra_now_sec(st);
	char now_s[32], g_s[16];
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(g_s, sizeof(g_s), "%d", gender);

	int64_t account_id = 0;
	char guest_name[64] = "";
	for (int attempt = 0; attempt < 12; attempt++) {
		uint32_t rnd = 0;
		if (hw_sys_random(&rnd, sizeof(rnd)) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
			return 1;
		}
		if (attempt < 8) {
			unsigned num = 1000u + (rnd % 9000u);
			snprintf(guest_name, sizeof(guest_name), "Guest %u", num);
		} else {
			unsigned num = 100000u + (rnd % 900000u);
			snprintf(guest_name, sizeof(guest_name), "Guest %u", num);
		}
		const char *params[6] = {guest_name, salt_hex, hash_hex, guest_name, g_s, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_accounts "
		            "(account_name, cred_salt, cred_hash, display_name, is_admin, enabled, is_local, "
		            " is_guest, guest_gender, created_at, updated_at) "
		            "VALUES ($1, $2, $3, $4, FALSE, TRUE, TRUE, TRUE, $5::smallint, $6::bigint, $6::bigint) "
		            "ON CONFLICT (account_name) DO NOTHING "
		            "RETURNING account_id",
		            6, params, &res) != 0) {
			pg_result_free(&res);
			ra_secure_zero(salt_hex, sizeof(salt_hex));
			ra_secure_zero(hash_hex, sizeof(hash_hex));
			ra_audit(st, "guest_create", "error", 0, NULL, ip, "db_insert_failed");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
			account_id = strtoll(res.rows[0].cols[0], NULL, 10);
			pg_result_free(&res);
			break;
		}
		pg_result_free(&res);
	}
	ra_secure_zero(salt_hex, sizeof(salt_hex));
	ra_secure_zero(hash_hex, sizeof(hash_hex));
	if (account_id <= 0) {
		ra_audit(st, "guest_create", "error", 0, NULL, ip, "guest_name_exhausted");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"could not allocate guest account\"}\n");
		return 1;
	}
	ra_seed_avatar_for_gender(st, account_id, gender, now);

	uint8_t tok_raw[RA_TOKEN_BYTES];
	uint8_t sid_raw[RA_SESSION_ID_BYTES];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0 || hw_sys_random(sid_raw, sizeof(sid_raw)) != 0) {
		ra_secure_zero(tok_raw, sizeof(tok_raw));
		ra_audit(st, "guest_create", "error", account_id, NULL, ip, "csprng_failed");
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char token_hex[RA_TOKEN_BYTES * 2 + 1];
	char session_id[RA_SESSION_ID_BYTES * 2 + 1];
	char token_hash[65];
	hex_encode_lower(tok_raw, sizeof(tok_raw), token_hex);
	hex_encode_lower(sid_raw, sizeof(sid_raw), session_id);
	ra_secure_zero(tok_raw, sizeof(tok_raw));
	ra_secure_zero(sid_raw, sizeof(sid_raw));
	sha256_hex(token_hex, strlen(token_hex), token_hash);

	char ua_hash[17];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);

	int64_t expires_at = now + st->session_ttl_s;
	char aid_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *iparams[12] = {
	    session_id, aid_s, guest_name, guest_name, "", aid_s, token_hash, "false", ua_hash, ip, now_s, exp_s,
	};
	hw_app_pg_result ires = {0};
	int irc = pg_exec(st->pg,
	                  "INSERT INTO roblox_sessions "
	                  "(session_id, account_id, username, display_name, avatar_url, roblox_user_id, "
	                  " token_hash, is_admin, ua_hash, client_ip, created_at, last_refreshed_at, expires_at) "
	                  "VALUES ($1, $2::bigint, $3, $4, $5, $6::bigint, $7, $8::boolean, $9, $10, "
	                  " $11::bigint, $11::bigint, $12::bigint)",
	                  12, iparams, &ires);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (irc != 0) {
		ra_secure_zero(token_hex, sizeof(token_hex));
		pg_result_free(&ires);
		ra_audit(st, "guest_create", "error", account_id, session_id, ip, "session_insert_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"session storage failed\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	set_session_cookie_hdr(resp, token_hex, st->session_ttl_s);
	ra_secure_zero(token_hex, sizeof(token_hex));

	ra_audit(st, "guest_create", "ok", account_id, session_id, ip, "guest_session_created");
	if (resp_guest_json(resp, 200, account_id, guest_name, gender) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	return 1;
}

// POST /roblox/account/claim
static int handle_claim(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "ip:%.120s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "claim_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	if (!sess.is_guest) {
		resp_auth_error(resp, 400, 6, "account is already claimed", "ALREADY_CLAIMED", "Account is already claimed.");
		return 1;
	}

	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing claim payload\"}\n");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char account_name[64] = "";
	char display_name[64] = "";
	char credential[256] = "";
	if (json_get_str(body, "username", account_name, sizeof(account_name)) != 0) {
		(void)json_get_str(body, "account", account_name, sizeof(account_name));
	}
	(void)json_get_str(body, "displayName", display_name, sizeof(display_name));
	if (json_get_str(body, "password", credential, sizeof(credential)) != 0) {
		(void)json_get_str(body, "credential", credential, sizeof(credential));
	}
	ra_secure_zero(body, sizeof(body));

	const char *val_msg = NULL;
	if (!validate_signup_username(account_name, &val_msg)) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "invalid_claim_username");
		resp_auth_error(resp, 400, 4, val_msg, "INVALID_USERNAME", val_msg);
		return 1;
	}
	if (!validate_signup_password(account_name, credential, &val_msg)) {
		ra_secure_zero(credential, sizeof(credential));
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "invalid_claim_password");
		resp_auth_error(resp, 400, 7, val_msg, "INVALID_PASSWORD", val_msg);
		return 1;
	}
	size_t cred_len = strlen(credential);
	ra_trim_ascii(display_name);
	if (!display_name[0]) {
		snprintf(display_name, sizeof(display_name), "%s", account_name);
	} else if (ra_has_ctrl_chars(display_name)) {
		ra_secure_zero(credential, sizeof(credential));
		resp_auth_error(resp, 400, 4, "Invalid characters in displayName.", "INVALID_DISPLAY_NAME",
		                "Invalid characters in displayName.");
		return 1;
	}

	// Case-insensitive username uniqueness pre-check (Roblox usernames are case-insensitive unique).
	{
		const char *chk_p[1] = {account_name};
		hw_app_pg_result cres = {0};
		if (pg_exec(st->pg, "SELECT 1 FROM roblox_accounts WHERE LOWER(account_name) = LOWER($1) LIMIT 1", 1, chk_p,
		            &cres) != 0) {
			pg_result_free(&cres);
			ra_secure_zero(credential, sizeof(credential));
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (cres.row_count > 0) {
			pg_result_free(&cres);
			ra_secure_zero(credential, sizeof(credential));
			ra_audit(st, "denied", "denied", 0, NULL, ip, "account_already_exists");
			resp_auth_error(resp, 409, 5, "This username is already in use.", "USERNAME_TAKEN",
			                "This username is already in use.");
			return 1;
		}
		pg_result_free(&cres);
	}

	uint8_t salt_raw[RA_SALT_BYTES];
	if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0) {
		ra_secure_zero(credential, sizeof(credential));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char salt_hex[RA_SALT_BYTES * 2 + 1];
	hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
	ra_secure_zero(salt_raw, sizeof(salt_raw));

	uint8_t hash_raw[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, credential, cred_len, hash_raw);
	ra_secure_zero(credential, sizeof(credential));
	char hash_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(hash_raw, sizeof(hash_raw), hash_hex);
	ra_secure_zero(hash_raw, sizeof(hash_raw));

	int64_t now = ra_now_sec(st);
	char now_s[32], aid_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	hw_app_pg_pool *pg = st->pg;
	int use_tx = (pg->ops->acquire_conn && pg->ops->exec_params_conn && pg->ops->release_conn);
	void *conn = use_tx ? pg->ops->acquire_conn(pg->impl) : NULL;
	if (use_tx && !conn) {
		ra_secure_zero(salt_hex, sizeof(salt_hex));
		ra_secure_zero(hash_hex, sizeof(hash_hex));
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_app_pg_result res = {0};
	if (conn) {
		if (pg->ops->exec_params_conn(pg->impl, conn, "BEGIN", 0, NULL, &res) != 0) {
			ra_secure_zero(salt_hex, sizeof(salt_hex));
			ra_secure_zero(hash_hex, sizeof(hash_hex));
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&res);
	}

	// Check username availability first so we return a clean 409 on conflict.
	const char *chk_params[2] = {account_name, aid_s};
	const char *chk_sql = "SELECT 1 FROM roblox_accounts WHERE account_name = $1 AND account_id <> $2::bigint LIMIT 1";
	int crc = conn ? pg->ops->exec_params_conn(pg->impl, conn, chk_sql, 2, chk_params, &res)
	               : pg_exec(pg, chk_sql, 2, chk_params, &res);
	if (crc != 0) {
		ra_secure_zero(salt_hex, sizeof(salt_hex));
		ra_secure_zero(hash_hex, sizeof(hash_hex));
		pg_result_free(&res);
		if (conn) {
			(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
		}
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count > 0) {
		ra_secure_zero(salt_hex, sizeof(salt_hex));
		ra_secure_zero(hash_hex, sizeof(hash_hex));
		pg_result_free(&res);
		if (conn) {
			(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
		}
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "claim_username_taken");
		resp_auth_error(resp, 409, 5, "This username is already in use.", "USERNAME_TAKEN",
		                "This username is already in use.");
		return 1;
	}
	pg_result_free(&res);

	const char *uparams[6] = {account_name, salt_hex, hash_hex, display_name, now_s, aid_s};
	const char *usql = "UPDATE roblox_accounts "
	                   "SET account_name = $1, cred_salt = $2, cred_hash = $3, display_name = $4, "
	                   "    is_guest = FALSE, updated_at = $5::bigint "
	                   "WHERE account_id = $6::bigint AND is_guest = TRUE "
	                   "RETURNING account_id";
	int urc = conn ? pg->ops->exec_params_conn(pg->impl, conn, usql, 6, uparams, &res)
	               : pg_exec(pg, usql, 6, uparams, &res);
	ra_secure_zero(salt_hex, sizeof(salt_hex));
	ra_secure_zero(hash_hex, sizeof(hash_hex));
	if (urc != 0) {
		int is_dup = (ci_contains_mem(res.err, strlen(res.err), "unique") ||
		              ci_contains_mem(res.err, strlen(res.err), "duplicate"));
		pg_result_free(&res);
		if (conn) {
			(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
		}
		if (is_dup) {
			resp_auth_error(resp, 409, 5, "This username is already in use.", "USERNAME_TAKEN",
			                "This username is already in use.");
		} else {
			ra_audit(st, "guest_claim", "error", sess.account_id, sess.session_id, ip, "db_update_failed");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		}
		return 1;
	}
	if (res.row_count != 1) {
		pg_result_free(&res);
		if (conn) {
			(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
		}
		hw_app_http_resp_set_json(resp, 409, "{\"error\":\"account is already claimed\"}\n");
		return 1;
	}
	pg_result_free(&res);

	const char *sparams[4] = {account_name, display_name, now_s, aid_s};
	const char *ssql = "UPDATE roblox_sessions "
	                   "SET username = $1, display_name = $2, last_refreshed_at = $3::bigint "
	                   "WHERE account_id = $4::bigint AND revoked_at IS NULL";
	int src = conn ? pg->ops->exec_params_conn(pg->impl, conn, ssql, 4, sparams, &res)
	               : pg_exec(pg, ssql, 4, sparams, &res);
	if (src != 0) {
		pg_result_free(&res);
		if (conn) {
			(void)pg->ops->exec_params_conn(pg->impl, conn, "ROLLBACK", 0, NULL, &res);
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
		}
		ra_audit(st, "guest_claim", "error", sess.account_id, sess.session_id, ip, "session_update_failed");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);

	if (conn) {
		if (pg->ops->exec_params_conn(pg->impl, conn, "COMMIT", 0, NULL, &res) != 0) {
			pg_result_free(&res);
			pg->ops->release_conn(pg->impl, conn);
			ra_audit(st, "guest_claim", "error", sess.account_id, sess.session_id, ip, "commit_failed");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&res);
		pg->ops->release_conn(pg->impl, conn);
	}

	ra_audit(st, "guest_claim", "ok", sess.account_id, sess.session_id, ip, "guest_account_claimed");
	if (resp_session_json(resp, 200, sess.account_id, sess.session_id, sess.account_id, account_name, display_name,
	                      sess.thumbnail, sess.expires_at, now) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	}
	return 1;
}

// GET /roblox/account/users/<account_id>/badges (matches badges.roblox.com/v1/users/{id}/badges)
static int handle_user_badges(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "usr_bdg_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "user_badges_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	int64_t limit = 25;
	char lim_q[16] = "";
	if (req->query && query_get_param(req->query, "limit", lim_q, sizeof(lim_q))) {
		int64_t v = 0;
		if (parse_positive_i64(lim_q, &v)) {
			if (v > 100) v = 100;
			limit = v;
		}
	}

	hw_app_pg_result tbl = {0};
	if (pg_exec(st->pg,
	            "SELECT to_regclass('public.roblox_catalog_badge_awards')::text, "
	            "       to_regclass('public.roblox_catalog_badges')::text",
	            0, NULL, &tbl) != 0) {
		pg_result_free(&tbl);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int has_tbl = (tbl.row_count == 1 && tbl.rows[0].col_count >= 2 && tbl.rows[0].cols[0] &&
	               tbl.rows[0].cols[0][0] && tbl.rows[0].cols[1] && tbl.rows[0].cols[1][0]);
	pg_result_free(&tbl);
	if (!has_tbl) {
		hw_app_http_resp_set_json(resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}\n");
		return 1;
	}

	char tid_s[32], lim_s[16];
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
	snprintf(lim_s, sizeof(lim_s), "%" PRId64, limit);
	const char *params[2] = {tid_s, lim_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT b.badge_id, b.place_id, b.name, b.description, b.icon_url, b.enabled, "
	            "       b.awarded_count, EXTRACT(EPOCH FROM a.awarded_at)::bigint "
	            "FROM roblox_catalog_badge_awards a "
	            "JOIN roblox_catalog_badges b ON b.badge_id = a.badge_id "
	            "WHERE a.account_id = $1::bigint "
	            "ORDER BY a.awarded_at DESC LIMIT $2::int",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[", 57) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 8) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t bid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		int64_t pid = res.rows[i].cols[1] ? strtoll(res.rows[i].cols[1], NULL, 10) : 0;
		const char *bname = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
		const char *bdesc = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		const char *bicon = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
		int enabled = (res.rows[i].cols[5] && (res.rows[i].cols[5][0] == 't' || res.rows[i].cols[5][0] == '1'));
		int64_t acnt = res.rows[i].cols[6] ? strtoll(res.rows[i].cols[6], NULL, 10) : 0;
		int64_t aw_at = res.rows[i].cols[7] ? strtoll(res.rows[i].cols[7], NULL, 10) : 0;
		char aw_iso[32];
		ra_quick_format_iso(aw_at, aw_iso);

		char head[64];
		int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", bid);
		if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, bname) != 0 ||
		    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, bdesc) != 0 ||
		    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, bname) != 0 ||
		    hw_buf_append(&b, ",\"displayDescription\":", 22) != 0 || json_append_str(&b, bdesc) != 0 ||
		    hw_buf_append(&b, ",\"iconUrl\":", 11) != 0 || json_append_str(&b, bicon) != 0) {
			goto enc_fail;
		}
		char tail[256];
		int tn = snprintf(tail, sizeof(tail),
		                  ",\"enabled\":%s,\"iconImageId\":0,\"awardedDate\":\"%s\","
		                  "\"awarder\":{\"id\":%" PRId64 ",\"type\":\"Place\"},"
		                  "\"statistics\":{\"awardedCount\":%" PRId64 "}}",
		                  enabled ? "true" : "false", aw_iso, pid, acnt);
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/account/users/<account_id>/badges/awarded-dates?badgeIds=1,2,3
static int handle_user_badges_awarded_dates(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                            const char *id_str) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "usr_bad_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "user_badges_awarded_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char raw_ids[1024] = "";
	if (!req->query || !query_get_param(req->query, "badgeIds", raw_ids, sizeof(raw_ids)) || !raw_ids[0]) {
		hw_app_http_resp_set_json(resp, 200, "{\"data\":[]}\n");
		return 1;
	}
	int64_t badge_ids[100];
	size_t badge_count = 0;
	const char *p = raw_ids;
	while (*p && badge_count < 100) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *comma = strchr(p, ',');
		size_t tok_len = comma ? (size_t)(comma - p) : strlen(p);
		if (tok_len > 0 && tok_len < 32) {
			char tok[32];
			memcpy(tok, p, tok_len);
			tok[tok_len] = '\0';
			int64_t bid = 0;
			if (parse_positive_i64(tok, &bid)) {
				int dup = 0;
				for (size_t j = 0; j < badge_count; j++) {
					if (badge_ids[j] == bid) {
						dup = 1;
						break;
					}
				}
				if (!dup) badge_ids[badge_count++] = bid;
			}
		}
		if (!comma) break;
		p = comma + 1;
	}
	if (badge_count == 0) {
		hw_app_http_resp_set_json(resp, 200, "{\"data\":[]}\n");
		return 1;
	}

	hw_app_pg_result tbl = {0};
	if (pg_exec(st->pg, "SELECT to_regclass('public.roblox_catalog_badge_awards')::text", 0, NULL, &tbl) != 0) {
		pg_result_free(&tbl);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int has_tbl = (tbl.row_count == 1 && tbl.rows[0].col_count >= 1 && tbl.rows[0].cols[0] &&
	               tbl.rows[0].cols[0][0]);
	pg_result_free(&tbl);
	if (!has_tbl) {
		hw_app_http_resp_set_json(resp, 200, "{\"data\":[]}\n");
		return 1;
	}

	char tid_s[32];
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < badge_count; i++) {
		char bid_s[32];
		snprintf(bid_s, sizeof(bid_s), "%" PRId64, badge_ids[i]);
		const char *params[2] = {tid_s, bid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT EXTRACT(EPOCH FROM awarded_at)::bigint FROM roblox_catalog_badge_awards "
		            "WHERE account_id = $1::bigint AND badge_id = $2::bigint LIMIT 1",
		            2, params, &res) != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			emitted++;
			int64_t aw_at = strtoll(res.rows[0].cols[0], NULL, 10);
			char aw_iso[32];
			ra_quick_format_iso(aw_at, aw_iso);
			char item[96];
			int n = snprintf(item, sizeof(item), "{\"badgeId\":%" PRId64 ",\"awardedDate\":\"%s\"}", badge_ids[i],
			                 aw_iso);
			if (n <= 0 || hw_buf_append(&b, item, (size_t)n) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
		}
		pg_result_free(&res);
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
enc_fail:
	hw_buf_free(&b);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/account/users/<account_id>
static int handle_public_profile(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "pub_prof_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "public_profile_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char id_buf[32];
	snprintf(id_buf, sizeof(id_buf), "%" PRId64, target_id);
	const char *params[1] = {id_buf};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT account_id, account_name, display_name, bio, avatar_url, created_at, enabled, "
	            "COALESCE(is_admin, FALSE)::text "
	            "FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 8) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"user not found\"}\n");
		return 1;
	}

	const char *uname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
	const char *dname = (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : uname;
	const char *bio = res.rows[0].cols[3] ? res.rows[0].cols[3] : "";
	const char *avatar = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
	int64_t created_at = res.rows[0].cols[5] ? strtoll(res.rows[0].cols[5], NULL, 10) : 0;
	int enabled = (res.rows[0].cols[6] && (res.rows[0].cols[6][0] == 't' || res.rows[0].cols[6][0] == '1')) ? 1 : 0;
	int is_admin = (res.rows[0].cols[7] && (res.rows[0].cols[7][0] == 't' || res.rows[0].cols[7][0] == '1')) ? 1 : 0;

	hw_buf b;
	hw_buf_init(&b);
	char head[96];
	int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", target_id);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, uname) != 0 ||
	    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
	    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, bio) != 0 ||
	    hw_buf_append(&b, ",\"bio\":", 7) != 0 || json_append_str(&b, bio) != 0 ||
	    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar) != 0) {
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	char created_iso[32];
	ra_quick_format_iso(created_at, created_iso);
	char tail[256];
	int tn = snprintf(
	    tail, sizeof(tail),
	    ",\"created\":\"%s\",\"createdAt\":%" PRId64
	    ",\"isBanned\":%s,\"externalAppDisplayName\":null,\"isAdmin\":%s,\"hasVerifiedBadge\":%s}\n",
	    created_iso, created_at, enabled ? "false" : "true", is_admin ? "true" : "false", is_admin ? "true" : "false");
	if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) {
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
}

// PATCH /roblox/account/me
static int handle_patch_me(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "patch_me:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "patch_me_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing update payload\"}\n");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char display_name[64] = "";
	char bio[256] = "";
	char theme[16] = "";
	int has_display = (json_get_str(body, "displayName", display_name, sizeof(display_name)) == 0);
	int has_bio = (json_get_str(body, "bio", bio, sizeof(bio)) == 0 ||
	               json_get_str(body, "description", bio, sizeof(bio)) == 0);
	int has_theme = (json_get_str(body, "theme", theme, sizeof(theme)) == 0);
	if (!has_display && !has_bio && !has_theme) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"no updatable fields provided\"}\n");
		return 1;
	}
	if (has_display) {
		ra_trim_ascii(display_name);
		if (!display_name[0]) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"displayName cannot be empty\"}\n");
			return 1;
		}
		if (ra_has_ctrl_chars(display_name)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in displayName\"}\n");
			return 1;
		}
	}
	if (has_theme) {
		ra_trim_ascii(theme);
		if (strcmp(theme, "light") != 0 && strcmp(theme, "dark") != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"theme must be light or dark\"}\n");
			return 1;
		}
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	const char *params[5] = {
	    has_display ? display_name : NULL, has_bio ? bio : NULL, has_theme ? theme : NULL, now_s, aid_s,
	};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET "
	            "  display_name = COALESCE($1, display_name), "
	            "  bio = COALESCE($2, bio), "
	            "  theme = COALESCE($3, theme), "
	            "  updated_at = $4::bigint "
	            "WHERE account_id = $5::bigint "
	            "RETURNING account_name, display_name, bio, theme, avatar_url",
	            5, params, &res) != 0 ||
	    res.row_count != 1 || res.rows[0].col_count < 5) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"update failed\"}\n");
		return 1;
	}

	if (has_display) {
		const char *sparams[2] = {display_name, aid_s};
		hw_app_pg_result sres = {0};
		(void)pg_exec(st->pg, "UPDATE roblox_sessions SET display_name = $1 WHERE account_id = $2::bigint", 2, sparams,
		              &sres);
		pg_result_free(&sres);
	}

	ra_audit(st, "settings_update", "ok", sess.account_id, sess.session_id, req_client_ip(req), "profile_updated");

	hw_buf b;
	hw_buf_init(&b);
	char head[64];
	int hn = snprintf(head, sizeof(head), "{\"accountId\":%" PRId64 ",\"username\":", sess.account_id);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 ||
	    json_append_str(&b, res.rows[0].cols[0] ? res.rows[0].cols[0] : "") != 0 ||
	    hw_buf_append(&b, ",\"displayName\":", 15) != 0 ||
	    json_append_str(&b, res.rows[0].cols[1] ? res.rows[0].cols[1] : "") != 0 ||
	    hw_buf_append(&b, ",\"bio\":", 7) != 0 ||
	    json_append_str(&b, res.rows[0].cols[2] ? res.rows[0].cols[2] : "") != 0 ||
	    hw_buf_append(&b, ",\"description\":", 15) != 0 ||
	    json_append_str(&b, res.rows[0].cols[2] ? res.rows[0].cols[2] : "") != 0 ||
	    hw_buf_append(&b, ",\"theme\":", 9) != 0 ||
	    json_append_str(&b, res.rows[0].cols[3] ? res.rows[0].cols[3] : "light") != 0 ||
	    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 ||
	    json_append_str(&b, res.rows[0].cols[4] ? res.rows[0].cols[4] : "") != 0 || hw_buf_append(&b, "}\n", 2) != 0) {
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
}

// POST /roblox/account/password
static int handle_password_rotate(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	const char *ip = req_client_ip(req);
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing password payload\"}\n");
		return 1;
	}

	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pw_rot:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after) || ra_rl_is_locked(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "password_rotate_locked");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char current_cred[256] = "";
	char new_cred[256] = "";
	if (json_get_str(body, "currentCredential", current_cred, sizeof(current_cred)) != 0) {
		(void)json_get_str(body, "currentPassword", current_cred, sizeof(current_cred));
	}
	if (json_get_str(body, "newCredential", new_cred, sizeof(new_cred)) != 0) {
		(void)json_get_str(body, "newPassword", new_cred, sizeof(new_cred));
	}
	ra_secure_zero(body, sizeof(body));

	const char *pw_msg = NULL;
	if (!current_cred[0]) {
		ra_secure_zero(current_cred, sizeof(current_cred));
		ra_secure_zero(new_cred, sizeof(new_cred));
		resp_auth_error(resp, 400, 2, "currentCredential required", "INVALID_PASSWORD",
		                "Current password is required.");
		return 1;
	}
	if (!validate_signup_password(sess.username, new_cred, &pw_msg)) {
		ra_secure_zero(current_cred, sizeof(current_cred));
		ra_secure_zero(new_cred, sizeof(new_cred));
		resp_auth_error(resp, 400, 7, pw_msg, "INVALID_PASSWORD", pw_msg);
		return 1;
	}
	size_t new_len = strlen(new_cred);

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *qparams[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, "SELECT cred_salt, cred_hash FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1", 1,
	            qparams, &res) != 0 ||
	    res.row_count != 1 || res.rows[0].col_count < 2 || !res.rows[0].cols[0] || !res.rows[0].cols[1]) {
		ra_secure_zero(current_cred, sizeof(current_cred));
		ra_secure_zero(new_cred, sizeof(new_cred));
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	uint8_t want_hash[HW_SHA256_LEN];
	int dec_ok = (hex_decode(res.rows[0].cols[1], strlen(res.rows[0].cols[1]), want_hash, sizeof(want_hash)) == 0);
	uint8_t got_hash[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, res.rows[0].cols[0], current_cred, strlen(current_cred), got_hash);
	ra_secure_zero(current_cred, sizeof(current_cred));
	pg_result_free(&res);

	int eq = dec_ok && hw_ct_equal(got_hash, want_hash, HW_SHA256_LEN);
	ra_secure_zero(got_hash, sizeof(got_hash));
	ra_secure_zero(want_hash, sizeof(want_hash));
	if (!eq) {
		ra_secure_zero(new_cred, sizeof(new_cred));
		int lock_s = 0;
		if (ra_rl_record_fail(st, rl_key, &lock_s)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "password_rotate_lockout");
			resp_rate_limited(resp, lock_s, "locked_out");
			return 1;
		}
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "password_mismatch");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"current credential invalid\"}\n");
		return 1;
	}
	ra_rl_clear_fail(st, rl_key);

	uint8_t salt_raw[RA_SALT_BYTES];
	if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0) {
		ra_secure_zero(new_cred, sizeof(new_cred));
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char salt_hex[RA_SALT_BYTES * 2 + 1];
	hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
	ra_secure_zero(salt_raw, sizeof(salt_raw));
	uint8_t new_hash[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, salt_hex, new_cred, new_len, new_hash);
	ra_secure_zero(new_cred, sizeof(new_cred));
	char hash_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(new_hash, sizeof(new_hash), hash_hex);
	ra_secure_zero(new_hash, sizeof(new_hash));

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *uparams[4] = {salt_hex, hash_hex, now_s, aid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET cred_salt = $1, cred_hash = $2, updated_at = $3::bigint "
	            "WHERE account_id = $4::bigint",
	            4, uparams, &ures) != 0) {
		ra_secure_zero(salt_hex, sizeof(salt_hex));
		ra_secure_zero(hash_hex, sizeof(hash_hex));
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"password update failed\"}\n");
		return 1;
	}
	ra_secure_zero(salt_hex, sizeof(salt_hex));
	ra_secure_zero(hash_hex, sizeof(hash_hex));
	pg_result_free(&ures);

	// Revoke all other active sessions on password change.
	const char *rparams[3] = {now_s, aid_s, sess.session_id};
	hw_app_pg_result rres = {0};
	int revoked_others = (pg_exec(st->pg,
	                              "UPDATE roblox_sessions SET revoked_at = $1::bigint "
	                              "WHERE account_id = $2::bigint AND session_id <> $3 AND revoked_at IS NULL",
	                              3, rparams, &rres) == 0);
	pg_result_free(&rres);

	ra_audit(st, "password_rotate", "ok", sess.account_id, sess.session_id, ip, "credential_rotated");
	hw_app_http_resp_set_json(resp, 200,
	                          revoked_others ? "{\"ok\":true,\"otherSessionsRevoked\":true}\n"
	                                         : "{\"ok\":true,\"otherSessionsRevoked\":false}\n");
	return 1;
}

// GET /roblox/account/sessions
static void ra_describe_region(const char *cip, char *out, size_t cap) {
	if (!cip || !cip[0]) {
		snprintf(out, cap, "Unknown region");
	} else if (strncmp(cip, "127.", 4) == 0 || strcmp(cip, "::1") == 0) {
		snprintf(out, cap, "Local network");
	} else if (strncmp(cip, "10.", 3) == 0 || strncmp(cip, "172.16.", 7) == 0 || strncmp(cip, "192.168.", 8) == 0 ||
	           strncmp(cip, "fc", 2) == 0 || strncmp(cip, "fd", 2) == 0) {
		snprintf(out, cap, "Private network");
	} else {
		snprintf(out, cap, "Remote location");
	}
}

static void ra_describe_ua(const char *ua, const char **os_out, const char **browser_out, const char **type_out) {
	if (!ua) ua = "";
	const char *os = "Unknown OS";
	const char *br = "Web Browser";
	const char *dt = "desktop";
	if (strstr(ua, "iPhone")) {
		os = "iOS";
		dt = "mobile";
	} else if (strstr(ua, "iPad")) {
		os = "iPadOS";
		dt = "tablet";
	} else if (strstr(ua, "Android")) {
		os = "Android";
		dt = strstr(ua, "Mobile") ? "mobile" : "tablet";
	} else if (strstr(ua, "Windows")) {
		os = "Windows";
	} else if (strstr(ua, "Macintosh") || strstr(ua, "Mac OS X")) {
		os = "macOS";
	} else if (strstr(ua, "CrOS")) {
		os = "ChromeOS";
	} else if (strstr(ua, "Linux")) {
		os = "Linux";
	}
	if (strstr(ua, "Firefox/"))
		br = "Firefox";
	else if (strstr(ua, "Edg/"))
		br = "Edge";
	else if (strstr(ua, "Brave"))
		br = "Brave";
	else if (strstr(ua, "Chrome/"))
		br = "Chrome";
	else if (strstr(ua, "Safari/") && !strstr(ua, "Chrome/"))
		br = "Safari";
	if (os_out) *os_out = os;
	if (browser_out) *browser_out = br;
	if (type_out) *type_out = dt;
}

static int handle_list_sessions(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *params[2] = {aid_s, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT session_id, client_ip, created_at, last_refreshed_at, expires_at "
	            "FROM roblox_sessions "
	            "WHERE account_id = $1::bigint AND revoked_at IS NULL AND expires_at > $2::bigint "
	            "ORDER BY created_at DESC LIMIT 64",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	const char *cur_ua = req_hdr(req, "User-Agent");
	const char *cur_cf_country = req_hdr(req, "CF-IPCountry");
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"sessions\":[", 13) != 0) goto encode_err;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto encode_err;
		emitted++;
		const char *sid = res.rows[i].cols[0] ? res.rows[i].cols[0] : "";
		const char *cip = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		int64_t created = res.rows[i].cols[2] ? strtoll(res.rows[i].cols[2], NULL, 10) : 0;
		int64_t refreshed = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
		int64_t exp = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		int is_cur = (strcmp(sid, sess.session_id) == 0);
		const char *os = "Unknown OS";
		const char *br = "Web Browser";
		const char *dt = "desktop";
		if (is_cur && cur_ua && cur_ua[0]) {
			ra_describe_ua(cur_ua, &os, &br, &dt);
		}
		char dev_name[96];
		if (is_cur)
			snprintf(dev_name, sizeof(dev_name), "%s on %s", br, os);
		else
			memcpy(dev_name, "Web session", sizeof("Web session"));
		char region[64];
		if (is_cur && cur_cf_country && cur_cf_country[0] && strcasecmp(cur_cf_country, "XX") != 0) {
			snprintf(region, sizeof(region), "%s", cur_cf_country);
		} else {
			ra_describe_region(cip, region, sizeof(region));
		}
		if (hw_buf_append(&b, "{\"sessionId\":", 13) != 0 || json_append_str(&b, sid) != 0 ||
		    hw_buf_append(&b, ",\"location\":", 12) != 0 || json_append_str(&b, region) != 0 ||
		    hw_buf_append(&b, ",\"os\":", 6) != 0 || json_append_str(&b, os) != 0 ||
		    hw_buf_append(&b, ",\"browser\":", 11) != 0 || json_append_str(&b, br) != 0 ||
		    hw_buf_append(&b, ",\"deviceType\":", 14) != 0 || json_append_str(&b, dt) != 0 ||
		    hw_buf_append(&b, ",\"deviceName\":", 14) != 0 || json_append_str(&b, dev_name) != 0) {
			goto encode_err;
		}
		char nums[160];
		int nn = snprintf(nums, sizeof(nums),
		                  ",\"createdAt\":%" PRId64 ",\"lastRefreshedAt\":%" PRId64 ",\"expiresAt\":%" PRId64
		                  ",\"current\":%s}",
		                  created, refreshed, exp, is_cur ? "true" : "false");
		if (nn <= 0 || hw_buf_append(&b, nums, (size_t)nn) != 0) goto encode_err;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto encode_err;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;

encode_err:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// DELETE /roblox/account/sessions/<session_id>
static int handle_revoke_session(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *sid) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "rev_sid:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "session_revoke_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!valid_session_id_str(sid)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid session id\"}\n");
		return 1;
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *params[3] = {now_s, sid, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_sessions SET revoked_at = $1::bigint "
	            "WHERE session_id = $2 AND account_id = $3::bigint AND revoked_at IS NULL "
	            "RETURNING session_id",
	            3, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int revoked = (res.row_count == 1);
	pg_result_free(&res);
	if (!revoked) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"session not found\"}\n");
		return 1;
	}

	if (strcmp(sid, sess.session_id) == 0) set_session_cookie_hdr(resp, "", 0);
	ra_audit(st, "session_revoke", "ok", sess.account_id, sid, req_client_ip(req), "session_revoked_by_user");
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// ---- Wave-1 W1-ACCT-2: friends, follows, presence, unread counts ------------------------------

static int presence_type_code(const char *status) {
	if (!status) return 0;
	if (strcmp(status, "online") == 0) return 1;
	if (strcmp(status, "in_game") == 0) return 2;
	if (strcmp(status, "in_studio") == 0) return 3;
	return 0;
}

// GET /roblox/social/friends (and ?online=true)
static int handle_friends_list(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int online_only) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char online_q[16] = "";
	if (!online_only && query_get_param(req->query, "online", online_q, sizeof(online_q)) &&
	    (strcmp(online_q, "1") == 0 || strcmp(online_q, "true") == 0)) {
		online_only = 1;
	}

	int64_t now = ra_now_sec(st);
	char aid_s[32], cutoff_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(cutoff_s, sizeof(cutoff_s), "%" PRId64, now - RA_PRESENCE_TTL_SEC);

	const char *sql =
	    online_only ? "SELECT a.account_id, a.account_name, a.display_name, a.avatar_url, "
	                  "       p.status, p.place_id, p.room_id, p.last_location "
	                  "FROM roblox_friendships f "
	                  "JOIN roblox_accounts a ON a.account_id = "
	                  "  CASE WHEN f.requester_id = $1::bigint THEN f.addressee_id ELSE f.requester_id END "
	                  "JOIN roblox_presence p ON p.account_id = a.account_id "
	                  "WHERE (f.requester_id = $1::bigint OR f.addressee_id = $1::bigint) "
	                  "  AND f.status = 'accepted' AND a.enabled = TRUE "
	                  "  AND p.status <> 'offline' AND p.updated_at >= $2::bigint "
	                  "ORDER BY p.updated_at DESC LIMIT 200"
	                : "SELECT a.account_id, a.account_name, a.display_name, a.avatar_url, "
	                  "       CASE WHEN p.updated_at >= $2::bigint THEN p.status ELSE 'offline' END, "
	                  "       COALESCE(p.place_id, 0), COALESCE(p.room_id, ''), COALESCE(p.last_location, '') "
	                  "FROM roblox_friendships f "
	                  "JOIN roblox_accounts a ON a.account_id = "
	                  "  CASE WHEN f.requester_id = $1::bigint THEN f.addressee_id ELSE f.requester_id END "
	                  "LEFT JOIN roblox_presence p ON p.account_id = a.account_id "
	                  "WHERE (f.requester_id = $1::bigint OR f.addressee_id = $1::bigint) "
	                  "  AND f.status = 'accepted' AND a.enabled = TRUE "
	                  "ORDER BY a.account_name ASC LIMIT 200";

	const char *params[2] = {aid_s, cutoff_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 8) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t fid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *fname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *fdname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : fname;
		const char *favatar = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		const char *fstat = res.rows[i].cols[4] ? res.rows[i].cols[4] : "offline";
		int64_t place_id = res.rows[i].cols[5] ? strtoll(res.rows[i].cols[5], NULL, 10) : 0;
		const char *room_id = res.rows[i].cols[6] ? res.rows[i].cols[6] : "";
		const char *loc = res.rows[i].cols[7] ? res.rows[i].cols[7] : "";
		int is_online = (strcmp(fstat, "offline") != 0);

		char head[96];
		int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", fid);
		if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, fname) != 0 ||
		    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, fdname) != 0 ||
		    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, favatar) != 0 ||
		    hw_buf_append(&b, ",\"presence\":", 12) != 0 || json_append_str(&b, fstat) != 0 ||
		    hw_buf_append(&b, ",\"roomId\":", 10) != 0 || json_append_str(&b, room_id) != 0 ||
		    hw_buf_append(&b, ",\"lastLocation\":", 16) != 0 || json_append_str(&b, loc) != 0) {
			goto enc_fail;
		}
		char tail[128];
		int tn = snprintf(tail, sizeof(tail), ",\"isOnline\":%s,\"userPresenceType\":%d,\"placeId\":%" PRId64 "}",
		                  is_online ? "true" : "false", presence_type_code(fstat), place_id);
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;

enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/social/friends/statuses?userIds=1,2,3 (matches friends.roblox.com/v1/users/{id}/friends/statuses)
static int handle_friends_statuses(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "fr_stat:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "friends_statuses_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char raw_ids[1024] = "";
	if (!req->query || !query_get_param(req->query, "userIds", raw_ids, sizeof(raw_ids)) || !raw_ids[0]) {
		hw_app_http_resp_set_json(resp, 200, "{\"data\":[]}\n");
		return 1;
	}
	int64_t ids[RA_MAX_PRESENCE_IDS];
	size_t id_count = 0;
	const char *p = raw_ids;
	while (*p && id_count < RA_MAX_PRESENCE_IDS) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *comma = strchr(p, ',');
		size_t tok_len = comma ? (size_t)(comma - p) : strlen(p);
		if (tok_len > 0 && tok_len < 32) {
			char tok[32];
			memcpy(tok, p, tok_len);
			tok[tok_len] = '\0';
			int64_t uid = 0;
			if (parse_positive_i64(tok, &uid)) {
				int dup = 0;
				for (size_t j = 0; j < id_count; j++) {
					if (ids[j] == uid) {
						dup = 1;
						break;
					}
				}
				if (!dup) ids[id_count++] = uid;
			}
		}
		if (!comma) break;
		p = comma + 1;
	}

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	for (size_t i = 0; i < id_count; i++) {
		if (i > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		const char *status_s = "NotFriends";
		if (ids[i] != sess.account_id) {
			char tid_s[32];
			snprintf(tid_s, sizeof(tid_s), "%" PRId64, ids[i]);
			const char *params[2] = {aid_s, tid_s};
			hw_app_pg_result res = {0};
			if (pg_exec(st->pg,
			            "SELECT requester_id, status FROM roblox_friendships "
			            "WHERE (requester_id = $1::bigint AND addressee_id = $2::bigint) "
			            "   OR (requester_id = $2::bigint AND addressee_id = $1::bigint) "
			            "ORDER BY CASE WHEN status = 'accepted' THEN 0 ELSE 1 END LIMIT 1",
			            2, params, &res) != 0) {
				pg_result_free(&res);
				hw_buf_free(&b);
				hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
				return 1;
			}
			if (res.row_count == 1 && res.rows[0].col_count >= 2 && res.rows[0].cols[1]) {
				if (strcmp(res.rows[0].cols[1], "accepted") == 0) {
					status_s = "Friends";
				} else if (strcmp(res.rows[0].cols[1], "pending") == 0) {
					int64_t req_id = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
					status_s = (req_id == sess.account_id) ? "RequestSent" : "RequestReceived";
				}
			}
			pg_result_free(&res);
		}
		char item[96];
		int n = snprintf(item, sizeof(item), "{\"id\":%" PRId64 ",\"status\":\"%s\"}", ids[i], status_s);
		if (n <= 0 || hw_buf_append(&b, item, (size_t)n) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
enc_fail:
	hw_buf_free(&b);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/social/friends/count
static int handle_friends_count(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT COUNT(*) FROM roblox_friendships f "
	            "JOIN roblox_accounts a ON a.account_id = "
	            "  CASE WHEN f.requester_id = $1::bigint THEN f.addressee_id ELSE f.requester_id END "
	            "WHERE (f.requester_id = $1::bigint OR f.addressee_id = $1::bigint) "
	            "  AND f.status = 'accepted' AND a.enabled = TRUE",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int64_t count = (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0])
	                    ? strtoll(res.rows[0].cols[0], NULL, 10)
	                    : 0;
	pg_result_free(&res);
	char out[64];
	snprintf(out, sizeof(out), "{\"count\":%" PRId64 "}\n", count);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET /roblox/social/friends/requests
static int handle_friend_requests_list(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT a.account_id, a.account_name, a.display_name, a.avatar_url, f.created_at "
	            "FROM roblox_friendships f "
	            "JOIN roblox_accounts a ON a.account_id = f.requester_id "
	            "WHERE f.addressee_id = $1::bigint AND f.status = 'pending' AND a.enabled = TRUE "
	            "ORDER BY f.created_at DESC LIMIT 100",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t rid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *rname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *rdname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : rname;
		const char *ravatar = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int64_t sent_at = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		char head[96];
		int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", rid);
		if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, rname) != 0 ||
		    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, rdname) != 0 ||
		    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, ravatar) != 0) {
			goto enc_fail;
		}
		char tail[64];
		int tn = snprintf(tail, sizeof(tail), ",\"sentAt\":%" PRId64 "}", sent_at);
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;

enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// POST /roblox/social/friends/request (body: {"targetUserId": N} or {"accountId": N})
static int handle_friend_request_send(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "fr_req:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "friend_request_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing targetUserId\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int64_t target_id = 0;
	if (json_get_i64(body, "targetUserId", &target_id) != 0 && json_get_i64(body, "accountId", &target_id) != 0 &&
	    json_get_i64(body, "userId", &target_id) != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"targetUserId required\"}\n");
		return 1;
	}
	if (target_id <= 0 || target_id == sess.account_id) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid targetUserId\"}\n");
		return 1;
	}

	char aid_s[32], tid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	// Reject friend requests to missing, disabled, or unclaimed guest accounts.
	{
		const char *chk_p[1] = {tid_s};
		hw_app_pg_result chk_r = {0};
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_accounts "
		            "WHERE account_id = $1::bigint AND enabled = TRUE AND COALESCE(is_guest, FALSE) = FALSE LIMIT 1",
		            1, chk_p, &chk_r) != 0) {
			pg_result_free(&chk_r);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int t_exists = (chk_r.row_count == 1);
		pg_result_free(&chk_r);
		if (!t_exists) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"target user not found or unavailable\"}\n");
			return 1;
		}
	}

	// Check if reverse pending request exists; if so, accept it automatically.
	const char *rev_params[3] = {now_s, tid_s, aid_s};
	hw_app_pg_result rres = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_friendships SET status = 'accepted', updated_at = $1::bigint "
	            "WHERE requester_id = $2::bigint AND addressee_id = $3::bigint AND status = 'pending' "
	            "RETURNING requester_id",
	            3, rev_params, &rres) != 0) {
		pg_result_free(&rres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (rres.row_count == 1) {
		pg_result_free(&rres);
		ra_audit(st, "friend_accept", "ok", sess.account_id, sess.session_id, req_client_ip(req), "mutual_request");
		hw_app_http_resp_set_json(resp, 200, "{\"success\":true,\"status\":\"accepted\"}\n");
		return 1;
	}
	pg_result_free(&rres);

	const char *params[3] = {aid_s, tid_s, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_friendships (requester_id, addressee_id, status, created_at, updated_at) "
	            "VALUES ($1::bigint, $2::bigint, 'pending', $3::bigint, $3::bigint) "
	            "ON CONFLICT (requester_id, addressee_id) DO UPDATE SET "
	            "  status = CASE WHEN roblox_friendships.status = 'accepted' THEN 'accepted' ELSE 'pending' END, "
	            "  updated_at = $3::bigint "
	            "RETURNING status",
	            3, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	const char *st_str = (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) ? res.rows[0].cols[0]
	                                                                                               : "pending";
	char out[96];
	snprintf(out, sizeof(out), "{\"success\":true,\"status\":\"%s\"}\n", st_str);
	pg_result_free(&res);
	ra_audit(st, "friend_request", "ok", sess.account_id, sess.session_id, req_client_ip(req), "request_sent");
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// POST /roblox/social/friends/<id>/accept or /decline
static int handle_friend_respond(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str,
                                 int accept) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "fr_rsp:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "friend_respond_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t requester_id = 0;
	if (!parse_positive_i64(id_str, &requester_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}

	char aid_s[32], rid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(rid_s, sizeof(rid_s), "%" PRId64, requester_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *new_status = accept ? "accepted" : "declined";
	const char *params[4] = {new_status, now_s, rid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_friendships SET status = $1, updated_at = $2::bigint "
	            "WHERE requester_id = $3::bigint AND addressee_id = $4::bigint AND status = 'pending' "
	            "RETURNING requester_id",
	            4, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int updated = (res.row_count == 1);
	pg_result_free(&res);
	if (!updated) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"friend request not found\"}\n");
		return 1;
	}
	ra_audit(st, accept ? "friend_accept" : "friend_decline", "ok", sess.account_id, sess.session_id,
	         req_client_ip(req), new_status);
	char out[96];
	snprintf(out, sizeof(out), "{\"success\":true,\"status\":\"%s\"}\n", new_status);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// DELETE /roblox/social/friends/<id>
static int handle_unfriend(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "unfr:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "unfriend_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t other_id = 0;
	if (!parse_positive_i64(id_str, &other_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}

	char aid_s[32], oid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(oid_s, sizeof(oid_s), "%" PRId64, other_id);
	const char *params[2] = {aid_s, oid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "DELETE FROM roblox_friendships "
	            "WHERE (requester_id = $1::bigint AND addressee_id = $2::bigint) "
	            "   OR (requester_id = $2::bigint AND addressee_id = $1::bigint)",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);
	ra_audit(st, "unfriend", "ok", sess.account_id, sess.session_id, req_client_ip(req), "friendship_removed");
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// POST / DELETE / GET /roblox/social/follow/<id>
static int handle_follow(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char tid_s[32];
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);

	if (strcmp(req->method, "GET") == 0) {
		const char *ip = req_client_ip(req);
		char ip_key[128];
		snprintf(ip_key, sizeof(ip_key), "flw_cnt_ip:%.110s", ip);
		int retry_after = 0;
		if (ra_rl_check_burst(st, ip_key, &retry_after)) {
			ra_audit(st, "denied", "denied", 0, NULL, ip, "follow_count_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		const char *params[1] = {tid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT "
		            "  (SELECT COUNT(*) FROM roblox_follows f "
		            "   JOIN roblox_accounts a ON a.account_id = f.follower_id "
		            "   WHERE f.followee_id = $1::bigint AND a.enabled = TRUE), "
		            "  (SELECT COUNT(*) FROM roblox_follows f "
		            "   JOIN roblox_accounts a ON a.account_id = f.followee_id "
		            "   WHERE f.follower_id = $1::bigint AND a.enabled = TRUE)",
		            1, params, &res) != 0 ||
		    res.row_count != 1 || res.rows[0].col_count < 2) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int64_t followers = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
		int64_t following = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
		pg_result_free(&res);
		char out[128];
		snprintf(out, sizeof(out), "{\"followersCount\":%" PRId64 ",\"followingCount\":%" PRId64 "}\n", followers,
		         following);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	if (target_id == sess.account_id) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"cannot follow self\"}\n");
		return 1;
	}
	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	if (strcmp(req->method, "POST") == 0) {
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "follow:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "follow_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		const char *chk_p[1] = {tid_s};
		hw_app_pg_result chk_r = {0};
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_accounts "
		            "WHERE account_id = $1::bigint AND enabled = TRUE AND COALESCE(is_guest, FALSE) = FALSE LIMIT 1",
		            1, chk_p, &chk_r) != 0) {
			pg_result_free(&chk_r);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int t_exists = (chk_r.row_count == 1);
		pg_result_free(&chk_r);
		if (!t_exists) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"target user not found\"}\n");
			return 1;
		}
		const char *params[3] = {aid_s, tid_s, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_follows (follower_id, followee_id, created_at) "
		            "VALUES ($1::bigint, $2::bigint, $3::bigint) ON CONFLICT DO NOTHING",
		            3, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&res);
		ra_audit(st, "follow", "ok", sess.account_id, sess.session_id, req_client_ip(req), "followed");
		hw_app_http_resp_set_json(resp, 200, "{\"success\":true,\"following\":true}\n");
		return 1;
	}
	if (strcmp(req->method, "DELETE") == 0) {
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "unflw:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "unfollow_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		const char *params[2] = {aid_s, tid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg, "DELETE FROM roblox_follows WHERE follower_id = $1::bigint AND followee_id = $2::bigint", 2,
		            params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&res);
		ra_audit(st, "unfollow", "ok", sess.account_id, sess.session_id, req_client_ip(req), "unfollowed");
		resp->status = 204;
		resp->content_type[0] = '\0';
		resp->body_len = 0;
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// POST /roblox/social/presence/heartbeat
static int handle_presence_heartbeat(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pres_hb:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "presence_heartbeat_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char status[32] = "online";
	int64_t place_id = 0;
	char room_id[64] = "";
	char last_loc[128] = "";

	if (req->body && req->body_len > 0) {
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		(void)json_get_str(body, "status", status, sizeof(status));
		(void)json_get_i64(body, "placeId", &place_id);
		(void)json_get_str(body, "roomId", room_id, sizeof(room_id));
		(void)json_get_str(body, "lastLocation", last_loc, sizeof(last_loc));
	}
	ra_trim_ascii(room_id);
	ra_trim_ascii(last_loc);
	if (ra_has_ctrl_chars(room_id) || ra_has_ctrl_chars(last_loc)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid presence field\"}\n");
		return 1;
	}
	if (strcmp(status, "offline") != 0 && strcmp(status, "online") != 0 && strcmp(status, "in_game") != 0 &&
	    strcmp(status, "in_studio") != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid presence status\"}\n");
		return 1;
	}
	if (place_id < 0) place_id = 0;
	if (!last_loc[0]) {
		const char *def_loc = "Website";
		if (strcmp(status, "in_game") == 0)
			def_loc = "In Game";
		else if (strcmp(status, "in_studio") == 0)
			def_loc = "Roblox Studio";
		else if (strcmp(status, "offline") == 0)
			def_loc = "Offline";
		snprintf(last_loc, sizeof(last_loc), "%s", def_loc);
	}

	int64_t now = ra_now_sec(st);
	char aid_s[32], pid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);

	const char *params[6] = {aid_s, status, pid_s, room_id, last_loc, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_presence (account_id, status, place_id, room_id, last_location, updated_at) "
	            "VALUES ($1::bigint, $2, $3::bigint, $4, $5, $6::bigint) "
	            "ON CONFLICT (account_id) DO UPDATE SET "
	            "  status = EXCLUDED.status, place_id = EXCLUDED.place_id, room_id = EXCLUDED.room_id, "
	            "  last_location = EXCLUDED.last_location, updated_at = EXCLUDED.updated_at",
	            6, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);

	char out[128];
	snprintf(out, sizeof(out), "{\"ok\":true,\"userPresenceType\":%d,\"updatedAt\":%" PRId64 "}\n",
	         presence_type_code(status), now);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// POST /roblox/social/presence/users (compatible with presence.roblox.com/v1/presence/users)
static int handle_presence_users(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pres_usr:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "presence_users_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"userIds array required\"}\n");
		return 1;
	}

	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	// Parse integer array from "userIds":[1,2,3]
	int64_t ids[RA_MAX_PRESENCE_IDS];
	size_t id_count = 0;
	const char *p = json_find_value(body, "userIds");
	if (!p || *p != '[') {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"userIds array required\"}\n");
		return 1;
	}
	p++;
	while (*p && *p != ']' && id_count < RA_MAX_PRESENCE_IDS) {
		while (*p && (*p == ' ' || *p == '\t' || *p == ',' || *p == '\r' || *p == '\n')) p++;
		if (*p == ']') break;
		errno = 0;
		char *eptr = NULL;
		long long v = strtoll(p, &eptr, 10);
		if (eptr == p || errno == ERANGE) break;
		if (v > 0) {
			int dup = 0;
			for (size_t j = 0; j < id_count; j++) {
				if (ids[j] == (int64_t)v) {
					dup = 1;
					break;
				}
			}
			if (!dup) ids[id_count++] = (int64_t)v;
		}
		p = eptr;
	}

	int64_t cutoff = ra_now_sec(st) - RA_PRESENCE_TTL_SEC;
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"userPresences\":[", 18) != 0) goto enc_fail;

	for (size_t i = 0; i < id_count; i++) {
		if (i > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		char id_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, ids[i]);
		const char *params[1] = {id_s};
		hw_app_pg_result res = {0};
		const char *status = "offline";
		int64_t place_id = 0;
		char room_id[64] = "";
		char last_loc[128] = "Offline";
		int64_t updated_at = 0;
		if (pg_exec(st->pg,
		            "SELECT status, place_id, room_id, last_location, updated_at "
		            "FROM roblox_presence WHERE account_id = $1::bigint LIMIT 1",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 5) {
			updated_at = res.rows[0].cols[4] ? strtoll(res.rows[0].cols[4], NULL, 10) : 0;
			if (updated_at >= cutoff && res.rows[0].cols[0]) {
				status = res.rows[0].cols[0];
				place_id = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
				if (res.rows[0].cols[2]) snprintf(room_id, sizeof(room_id), "%s", res.rows[0].cols[2]);
				if (res.rows[0].cols[3] && res.rows[0].cols[3][0]) {
					snprintf(last_loc, sizeof(last_loc), "%s", res.rows[0].cols[3]);
				}
			}
		}

		char item[160];
		int in = snprintf(item, sizeof(item), "{\"userPresenceType\":%d,\"lastLocation\":", presence_type_code(status));
		if (in <= 0 || hw_buf_append(&b, item, (size_t)in) != 0 || json_append_str(&b, last_loc) != 0 ||
		    hw_buf_append(&b, ",\"roomId\":", 10) != 0 || json_append_str(&b, room_id) != 0 ||
		    hw_buf_append(&b, ",\"gameId\":", 10) != 0 || json_append_str(&b, room_id) != 0) {
			pg_result_free(&res);
			goto enc_fail;
		}
		char last_online_iso[32] = "";
		if (updated_at > 0) ra_quick_format_iso(updated_at, last_online_iso);
		char tail[224];
		int tn;
		if (place_id > 0) {
			tn = snprintf(tail, sizeof(tail),
			              ",\"placeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"userId\":%" PRId64
			              ",\"lastOnline\":\"%s\",\"updatedAt\":%" PRId64 "}",
			              place_id, place_id, ids[i], last_online_iso, updated_at);
		} else {
			tn = snprintf(tail, sizeof(tail),
			              ",\"placeId\":0,\"rootPlaceId\":null,\"userId\":%" PRId64
			              ",\"lastOnline\":\"%s\",\"updatedAt\":%" PRId64 "}",
			              ids[i], last_online_iso, updated_at);
		}
		pg_result_free(&res);
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}

	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;

enc_fail:
	hw_buf_free(&b);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/social/notifications/unread-count & /roblox/social/messages/unread-count
static int handle_unread_count(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_notifications) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	int64_t count = 0;

	if (is_notifications) {
		if (pg_exec(
		        st->pg,
		        "SELECT (SELECT COUNT(*) FROM roblox_notifications WHERE account_id = $1::bigint AND is_read = FALSE) + "
		        "       (SELECT COUNT(*) FROM roblox_friendships f "
		        "        JOIN roblox_accounts a ON a.account_id = f.requester_id "
		        "        WHERE f.addressee_id = $1::bigint AND f.status = 'pending' AND a.enabled = TRUE)",
		        1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
			count = strtoll(res.rows[0].cols[0], NULL, 10);
		}
		pg_result_free(&res);
		char out[96];
		snprintf(out, sizeof(out), "{\"unreadNotifications\":%" PRId64 ",\"statusMessage\":\"Success\"}\n", count);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}
	if (pg_exec(st->pg,
	            "SELECT COUNT(*) FROM roblox_private_messages "
	            "WHERE recipient_id = $1::bigint AND is_read = FALSE AND archived_by_recipient = FALSE",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
		count = strtoll(res.rows[0].cols[0], NULL, 10);
	}
	pg_result_free(&res);
	char out[64];
	snprintf(out, sizeof(out), "{\"count\":%" PRId64 "}\n", count);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// ---- Wave-2 W2-ACCT-1: Avatar Editor (/roblox/avatar) -----------------------------------------

// Extract a raw balanced JSON object `{...}` or array `[...]` value for `key`.
static int json_get_raw_container(const char *body, const char *key, char open_ch, char close_ch, char *out,
                                  size_t cap) {
	if (!body || !key || !out || cap < 3) return -1;
	const char *p = json_find_value(body, key);
	if (!p || *p != open_ch) return -1;
	const char *start = p;
	int depth = 0;
	int in_str = 0;
	while (*p) {
		char c = *p;
		if (in_str) {
			if (c == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (c == '"') in_str = 0;
		} else {
			if (c == '"') {
				in_str = 1;
			} else if (c == open_ch) {
				depth++;
			} else if (c == close_ch) {
				depth--;
				if (depth == 0) {
					size_t len = (size_t)(p - start + 1);
					if (len >= cap) return -1;
					memcpy(out, start, len);
					out[len] = '\0';
					return 0;
				}
			}
		}
		p++;
	}
	return -1;
}

// GET /roblox/avatar/rules (matches avatar.roblox.com/v1/avatar-rules)
static int handle_avatar_rules(hw_app_http_resp *resp) {
	static const char k_rules[] =
	    "{\"playerAvatarTypes\":[\"R6\",\"R15\"],"
	    "\"scales\":{"
	    "\"height\":{\"min\":0.9,\"max\":1.05,\"increment\":0.01},"
	    "\"width\":{\"min\":0.7,\"max\":1.0,\"increment\":0.01},"
	    "\"head\":{\"min\":0.95,\"max\":1.0,\"increment\":0.01},"
	    "\"depth\":{\"min\":0.7,\"max\":1.0,\"increment\":0.01},"
	    "\"proportion\":{\"min\":0.0,\"max\":1.0,\"increment\":0.01},"
	    "\"bodyType\":{\"min\":0.0,\"max\":1.0,\"increment\":0.01}},"
	    "\"wearableAssetTypes\":[\"Hat\",\"HairAccessory\",\"FaceAccessory\",\"NeckAccessory\","
	    "\"ShoulderAccessory\",\"FrontAccessory\",\"BackAccessory\",\"WaistAccessory\","
	    "\"Shirt\",\"Pants\",\"TShirt\",\"Face\",\"Gear\",\"Bundle\",\"EmoteAnimation\"],"
	    "\"bodyColorsPalette\":["
	    "{\"brickColorId\":1,\"hexColor\":\"#F2F3F3\",\"name\":\"White\"},"
	    "{\"brickColorId\":23,\"hexColor\":\"#0D69AC\",\"name\":\"Bright blue\"},"
	    "{\"brickColorId\":24,\"hexColor\":\"#F5CD30\",\"name\":\"Bright yellow\"},"
	    "{\"brickColorId\":21,\"hexColor\":\"#C4281C\",\"name\":\"Bright red\"},"
	    "{\"brickColorId\":26,\"hexColor\":\"#1B2A35\",\"name\":\"Black\"},"
	    "{\"brickColorId\":119,\"hexColor\":\"#A4BD47\",\"name\":\"Br. yellowish green\"},"
	    "{\"brickColorId\":199,\"hexColor\":\"#635F62\",\"name\":\"Dark stone grey\"},"
	    "{\"brickColorId\":1001,\"hexColor\":\"#F8F8F8\",\"name\":\"Institutional white\"}"
	    "],\"bundlesEnabledForUser\":true,\"emotesEnabledForUser\":true,\"maxOutfits\":50}\n";
	hw_app_http_resp_set_json(resp, 200, k_rules);
	return 1;
}

static int respond_avatar_state(ra_state *st, int64_t account_id, hw_app_http_resp *resp) {
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	const char *rig = "R15";
	const char *colors = "{\"headColorId\":24,\"torsoColorId\":23,\"rightArmColorId\":24,"
	                     "\"leftArmColorId\":24,\"rightLegColorId\":119,\"leftLegColorId\":119}";
	const char *scales =
	    "{\"height\":1.0,\"width\":1.0,\"head\":1.0,\"depth\":1.0,\"proportion\":0.0,\"bodyType\":0.0}";
	const char *wearing = "[]";
	const char *emotes = "[]";
	int64_t updated_at = 0;

	if (pg_exec(st->pg,
	            "SELECT rig_type, body_colors_json, scales_json, wearing_json, updated_at, "
	            "       COALESCE(emotes_json, '[]') "
	            "FROM roblox_avatars WHERE account_id = $1::bigint LIMIT 1",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count == 1 && res.rows[0].col_count >= 5) {
		if (res.rows[0].cols[0]) rig = res.rows[0].cols[0];
		if (res.rows[0].cols[1]) colors = res.rows[0].cols[1];
		if (res.rows[0].cols[2]) scales = res.rows[0].cols[2];
		if (res.rows[0].cols[3]) wearing = res.rows[0].cols[3];
		if (res.rows[0].cols[4]) updated_at = strtoll(res.rows[0].cols[4], NULL, 10);
		if (res.rows[0].col_count >= 6 && res.rows[0].cols[5] && res.rows[0].cols[5][0]) {
			emotes = res.rows[0].cols[5];
		}
	}

	hw_app_pg_result ares = {0};
	const char *thumb_url = "";
	if (pg_exec(st->pg, "SELECT COALESCE(avatar_url, '') FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1", 1,
	            params, &ares) != 0) {
		pg_result_free(&ares);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (ares.row_count == 1 && ares.rows[0].col_count >= 1 && ares.rows[0].cols[0]) {
		thumb_url = ares.rows[0].cols[0];
	}

	hw_buf b;
	hw_buf_init(&b);
	char head[96];
	int hn = snprintf(head, sizeof(head), "{\"accountId\":%" PRId64 ",\"playerAvatarType\":", account_id);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, rig) != 0 ||
	    hw_buf_append(&b, ",\"rigType\":", 11) != 0 || json_append_str(&b, rig) != 0 ||
	    hw_buf_append(&b, ",\"bodyColors\":", 14) != 0 || hw_buf_append(&b, colors, strlen(colors)) != 0 ||
	    hw_buf_append(&b, ",\"scales\":", 10) != 0 || hw_buf_append(&b, scales, strlen(scales)) != 0 ||
	    hw_buf_append(&b, ",\"assets\":", 10) != 0 || hw_buf_append(&b, wearing, strlen(wearing)) != 0 ||
	    hw_buf_append(&b, ",\"wearing\":", 11) != 0 || hw_buf_append(&b, wearing, strlen(wearing)) != 0 ||
	    hw_buf_append(&b, ",\"emotes\":", 10) != 0 || hw_buf_append(&b, emotes, strlen(emotes)) != 0 ||
	    hw_buf_append(&b, ",\"defaultShirtApplied\":false,\"defaultPantsApplied\":false,\"thumbnail\":", 70) != 0 ||
	    json_append_str(&b, thumb_url) != 0) {
		hw_buf_free(&b);
		pg_result_free(&ares);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	char tail[64];
	int tn = snprintf(tail, sizeof(tail), ",\"updatedAt\":%" PRId64 "}\n", updated_at);
	if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) {
		hw_buf_free(&b);
		pg_result_free(&ares);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&ares);
	pg_result_free(&res);
	return 1;
}

// GET /roblox/avatar/users/<id>/currently-wearing (matches avatar.roblox.com/v1/users/{id}/currently-wearing)
static int handle_avatar_currently_wearing(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                           const char *id_str) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "av_wear_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "avatar_wearing_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, target_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	const char *wearing = "[]";
	if (pg_exec(st->pg, "SELECT COALESCE(wearing_json, '[]') FROM roblox_avatars WHERE account_id = $1::bigint LIMIT 1",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
		wearing = res.rows[0].cols[0];
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"assetIds\":[", 13) != 0) goto enc_fail;
	size_t emitted = 0;
	if (wearing[0] == '[') {
		const char *wp = wearing + 1;
		while (*wp && *wp != ']') {
			while (*wp && (*wp == ' ' || *wp == '\t' || *wp == ',' || *wp == '\r' || *wp == '\n')) wp++;
			if (!*wp || *wp == ']') break;
			int64_t aid = 0;
			if (*wp == '{') {
				const char *os = wp;
				int d = 0, ins = 0;
				while (*wp) {
					if (ins) {
						if (*wp == '\\' && wp[1]) {
							wp += 2;
							continue;
						}
						if (*wp == '"') ins = 0;
					} else {
						if (*wp == '"')
							ins = 1;
						else if (*wp == '{')
							d++;
						else if (*wp == '}') {
							d--;
							if (d == 0) {
								wp++;
								break;
							}
						}
					}
					wp++;
				}
				size_t olen = (size_t)(wp - os);
				if (olen > 0 && olen < 512) {
					char obj[512];
					memcpy(obj, os, olen);
					obj[olen] = '\0';
					if (json_get_i64(obj, "id", &aid) != 0) (void)json_get_i64(obj, "assetId", &aid);
				}
			} else if (*wp == '"') {
				wp++;
				while (*wp && *wp != '"') {
					if (*wp == '\\' && wp[1]) wp++;
					wp++;
				}
				if (*wp == '"') wp++;
			} else {
				errno = 0;
				char *ep = NULL;
				long long v = strtoll(wp, &ep, 10);
				if (ep == wp) break;
				if (errno != ERANGE && v > 0) aid = (int64_t)v;
				wp = ep;
			}
			if (aid > 0) {
				if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
				char num[32];
				int n = snprintf(num, sizeof(num), "%" PRId64, aid);
				if (n <= 0 || hw_buf_append(&b, num, (size_t)n) != 0) goto enc_fail;
				emitted++;
			}
		}
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/avatar/me & GET /roblox/avatar/users/<id>
static int handle_avatar_get(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	int64_t target_id = 0;
	if (id_str) {
		const char *ip = req_client_ip(req);
		char ip_key[128];
		snprintf(ip_key, sizeof(ip_key), "av_get_ip:%.110s", ip);
		int retry_after = 0;
		if (ra_rl_check_burst(st, ip_key, &retry_after)) {
			ra_audit(st, "denied", "denied", 0, NULL, ip, "avatar_get_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!parse_positive_i64(id_str, &target_id)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
			return 1;
		}
	} else {
		hw_roblox_account_session sess;
		if (require_auth_session(st, req, resp, &sess) != 1) return 1;
		target_id = sess.account_id;
	}
	return respond_avatar_state(st, target_id, resp);
}

// PUT / PATCH / POST /roblox/avatar/me
static int handle_avatar_update(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "av_upd:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "avatar_update_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing avatar payload\"}\n");
		return 1;
	}
	if (req->body_len > RA_MAX_AVATAR_BODY_BYTES) {
		hw_app_http_resp_set_json(resp, 413, "{\"error\":\"request body too large\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	char *thumb_data_url = malloc(RA_MAX_THUMB_DATA_URL + 1);
	if (!body || !thumb_data_url) {
		free(body);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	thumb_data_url[0] = '\0';

	char rig[16] = "";
	int has_rig = (json_get_str(body, "playerAvatarType", rig, sizeof(rig)) == 0 ||
	               json_get_str(body, "rigType", rig, sizeof(rig)) == 0);
	if (has_rig && strcmp(rig, "R6") != 0 && strcmp(rig, "R15") != 0) {
		free(body);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"rigType must be R6 or R15\"}\n");
		return 1;
	}
	char colors[512] = "";
	char scales[512] = "";
	char wearing[2048] = "";
	char emotes[2048] = "";
	int has_colors = (json_get_raw_container(body, "bodyColors", '{', '}', colors, sizeof(colors)) == 0);
	int has_scales = (json_get_raw_container(body, "scales", '{', '}', scales, sizeof(scales)) == 0);
	int has_wearing = (json_get_raw_container(body, "assets", '[', ']', wearing, sizeof(wearing)) == 0 ||
	                   json_get_raw_container(body, "wearing", '[', ']', wearing, sizeof(wearing)) == 0);
	int has_emotes = (json_get_raw_container(body, "emotes", '[', ']', emotes, sizeof(emotes)) == 0);
	int has_thumb = 0;
	if (json_get_str(body, "thumbnailDataUrl", thumb_data_url, RA_MAX_THUMB_DATA_URL + 1) == 0 && thumb_data_url[0]) {
		size_t tlen = strlen(thumb_data_url);
		if (!ra_valid_thumbnail_data_url(thumb_data_url, tlen)) {
			free(body);
			free(thumb_data_url);
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid thumbnailDataUrl\"}\n");
			return 1;
		}
		has_thumb = 1;
	}
	free(body);
	if (!has_rig && !has_colors && !has_scales && !has_wearing && !has_emotes && !has_thumb) {
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"no avatar fields provided\"}\n");
		return 1;
	}
	if ((has_colors && !ra_valid_json_text(colors)) || (has_scales && !ra_valid_json_text(scales)) ||
	    (has_wearing && !ra_valid_json_text(wearing)) || (has_emotes && !ra_valid_json_text(emotes))) {
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid json in avatar field\"}\n");
		return 1;
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	// Enforce ownership check on every equipped item in `assets`/`wearing` when roblox_market_ownership exists.
	if (has_wearing && strcmp(wearing, "[]") != 0) {
		hw_app_pg_result tbl = {0};
		int has_market_tbl = (pg_exec(st->pg, "SELECT to_regclass('public.roblox_market_ownership')", 0, NULL, &tbl) ==
		                          0 &&
		                      tbl.row_count == 1 && tbl.rows[0].cols[0] && tbl.rows[0].cols[0][0]);
		pg_result_free(&tbl);

		if (has_market_tbl) {
			const char *wp = wearing + 1;
			while (*wp && *wp != ']') {
				while (*wp && (*wp == ' ' || *wp == '\t' || *wp == ',' || *wp == '\r' || *wp == '\n')) wp++;
				if (*wp == ']' || !*wp) break;

				char item_key[128] = "";
				int64_t item_num = 0;
				if (*wp == '"') {
					wp++;
					size_t n = 0;
					while (*wp && *wp != '"') {
						if (*wp == '\\' && wp[1]) wp++;
						if (n + 1 >= sizeof(item_key)) {
							free(thumb_data_url);
							hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid wearing item\"}\n");
							return 1;
						}
						item_key[n++] = *wp++;
					}
					item_key[n] = '\0';
					if (*wp == '"') wp++;
				} else if (*wp == '{') {
					const char *obj_s = wp;
					int d = 0, ins = 0;
					while (*wp) {
						if (ins) {
							if (*wp == '\\' && wp[1]) {
								wp += 2;
								continue;
							}
							if (*wp == '"') ins = 0;
						} else {
							if (*wp == '"')
								ins = 1;
							else if (*wp == '{')
								d++;
							else if (*wp == '}') {
								d--;
								if (d == 0) {
									wp++;
									break;
								}
							}
						}
						wp++;
					}
					size_t olen = (size_t)(wp - obj_s);
					if (olen == 0 || olen >= 512) {
						free(thumb_data_url);
						hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid wearing item\"}\n");
						return 1;
					}
					char obj[512];
					memcpy(obj, obj_s, olen);
					obj[olen] = '\0';
					if (json_get_str(obj, "itemKey", item_key, sizeof(item_key)) != 0 || !item_key[0]) {
						item_key[0] = '\0';
						if (json_get_i64(obj, "id", &item_num) != 0) {
							(void)json_get_i64(obj, "assetId", &item_num);
						}
					}
				} else {
					errno = 0;
					char *eptr = NULL;
					long long v = strtoll(wp, &eptr, 10);
					if (eptr == wp || errno == ERANGE) {
						free(thumb_data_url);
						hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid wearing item\"}\n");
						return 1;
					}
					item_num = (int64_t)v;
					wp = eptr;
				}

				if (!item_key[0] && item_num <= 0) {
					free(thumb_data_url);
					hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid wearing item\"}\n");
					return 1;
				}
				{
					char num_s[32];
					snprintf(num_s, sizeof(num_s), "%" PRId64, item_num);
					const char *op[3] = {aid_s, item_key, num_s};
					hw_app_pg_result ores = {0};
					if (pg_exec(st->pg,
					            "SELECT 1 FROM roblox_market_ownership "
					            "WHERE account_id = $1::bigint AND quantity > 0 "
					            "  AND (($2 <> '' AND item_key = $2) OR "
					            "       ($3::bigint > 0 AND (place_id = $3::bigint OR item_key = $3))) "
					            "LIMIT 1",
					            3, op, &ores) != 0) {
						pg_result_free(&ores);
						free(thumb_data_url);
						hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
						return 1;
					}
					int owned = (ores.row_count == 1);
					pg_result_free(&ores);
					if (!owned) {
						free(thumb_data_url);
						ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
						         "avatar_equip_unowned_item");
						hw_app_http_resp_set_json(resp, 403, "{\"error\":\"item not owned\"}\n");
						return 1;
					}
				}
			}
		}
	}

	// Ensure default row exists first, then patch provided columns.
	const char *init_p[2] = {aid_s, now_s};
	hw_app_pg_result ires = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_avatars (account_id, updated_at) VALUES ($1::bigint, $2::bigint) "
	            "ON CONFLICT (account_id) DO NOTHING",
	            2, init_p, &ires) != 0) {
		pg_result_free(&ires);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ires);

	const char *uparams[7] = {
	    has_rig ? rig : NULL,
	    has_colors ? colors : NULL,
	    has_scales ? scales : NULL,
	    has_wearing ? wearing : NULL,
	    now_s,
	    aid_s,
	    has_emotes ? emotes : NULL,
	};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_avatars SET "
	            "  rig_type = COALESCE($1, rig_type), "
	            "  body_colors_json = COALESCE($2, body_colors_json), "
	            "  scales_json = COALESCE($3, scales_json), "
	            "  wearing_json = COALESCE($4, wearing_json), "
	            "  emotes_json = COALESCE($7, emotes_json), "
	            "  updated_at = $5::bigint "
	            "WHERE account_id = $6::bigint",
	            7, uparams, &ures) != 0) {
		pg_result_free(&ures);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"avatar update failed\"}\n");
		return 1;
	}
	pg_result_free(&ures);

	if (has_thumb) {
		const char *ap[3] = {thumb_data_url, now_s, aid_s};
		hw_app_pg_result ares = {0};
		if (pg_exec(st->pg,
		            "UPDATE roblox_accounts SET avatar_url = $1, updated_at = $2::bigint "
		            "WHERE account_id = $3::bigint",
		            3, ap, &ares) != 0) {
			pg_result_free(&ares);
			free(thumb_data_url);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"avatar thumbnail update failed\"}\n");
			return 1;
		}
		pg_result_free(&ares);

		const char *sp[2] = {thumb_data_url, aid_s};
		hw_app_pg_result sres = {0};
		(void)pg_exec(st->pg, "UPDATE roblox_sessions SET avatar_url = $1 WHERE account_id = $2::bigint", 2, sp, &sres);
		pg_result_free(&sres);
	} else {
		// Clear stale headshot URL when avatar outfit/body/rig/scales change without a fresh snapshot.
		const char *ap[2] = {now_s, aid_s};
		hw_app_pg_result ares = {0};
		(void)pg_exec(st->pg,
		              "UPDATE roblox_accounts SET avatar_url = '', updated_at = $1::bigint "
		              "WHERE account_id = $2::bigint",
		              2, ap, &ares);
		pg_result_free(&ares);

		const char *sp[1] = {aid_s};
		hw_app_pg_result sres = {0};
		(void)pg_exec(st->pg, "UPDATE roblox_sessions SET avatar_url = '' WHERE account_id = $1::bigint", 1, sp, &sres);
		pg_result_free(&sres);
	}
	free(thumb_data_url);
	ra_audit(st, "avatar_update", "ok", sess.account_id, sess.session_id, req_client_ip(req), "avatar_saved");
	return respond_avatar_state(st, sess.account_id, resp);
}

// POST /roblox/avatar/headshot
static int handle_avatar_headshot_upload(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	static const char k_png_prefix[] = "data:image/png;base64,";
	static const size_t k_max_headshot_len = 128u * 1024u;
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "av_head:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "avatar_headshot_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing headshot payload\"}\n");
		return 1;
	}
	if (req->body_len > RA_MAX_AVATAR_BODY_BYTES) {
		hw_app_http_resp_set_json(resp, 413, "{\"error\":\"request body too large\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	char *thumb_data_url = malloc(k_max_headshot_len + 1);
	if (!body || !thumb_data_url) {
		free(body);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	thumb_data_url[0] = '\0';

	int ok_parse = (json_get_str(body, "thumbnailDataUrl", thumb_data_url, k_max_headshot_len + 1) == 0);
	free(body);
	size_t tlen = ok_parse ? strlen(thumb_data_url) : 0;
	if (!ok_parse || tlen <= sizeof(k_png_prefix) - 1 || tlen > k_max_headshot_len ||
	    !ra_valid_thumbnail_data_url(thumb_data_url, tlen)) {
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid thumbnailDataUrl\"}\n");
		return 1;
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	const char *ap[3] = {thumb_data_url, now_s, aid_s};
	hw_app_pg_result ares = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET avatar_url = $1, updated_at = $2::bigint "
	            "WHERE account_id = $3::bigint",
	            3, ap, &ares) != 0) {
		pg_result_free(&ares);
		free(thumb_data_url);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"avatar headshot update failed\"}\n");
		return 1;
	}
	pg_result_free(&ares);

	const char *sp[2] = {thumb_data_url, aid_s};
	hw_app_pg_result sres = {0};
	(void)pg_exec(st->pg, "UPDATE roblox_sessions SET avatar_url = $1 WHERE account_id = $2::bigint", 2, sp, &sres);
	pg_result_free(&sres);
	free(thumb_data_url);

	ra_audit(st, "avatar_headshot", "ok", sess.account_id, sess.session_id, req_client_ip(req), "headshot_saved");
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// GET /roblox/avatar/outfits & POST /roblox/avatar/outfits
static int handle_avatar_outfits(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (strcmp(req->method, "GET") == 0) {
		const char *params[1] = {aid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT outfit_id, name, rig_type, body_colors_json, scales_json, wearing_json, created_at "
		            "FROM roblox_avatar_outfits WHERE account_id = $1::bigint ORDER BY created_at DESC LIMIT 50",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_err;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 7) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_err;
			emitted++;
			int64_t oid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			const char *name = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
			const char *rig = res.rows[i].cols[2] ? res.rows[i].cols[2] : "R15";
			const char *colors = res.rows[i].cols[3] ? res.rows[i].cols[3] : "{}";
			const char *scales = res.rows[i].cols[4] ? res.rows[i].cols[4] : "{}";
			const char *wearing = res.rows[i].cols[5] ? res.rows[i].cols[5] : "[]";
			int64_t created = res.rows[i].cols[6] ? strtoll(res.rows[i].cols[6], NULL, 10) : 0;
			char head[64];
			int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", oid);
			if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, name) != 0 ||
			    hw_buf_append(&b, ",\"rigType\":", 11) != 0 || json_append_str(&b, rig) != 0 ||
			    hw_buf_append(&b, ",\"bodyColors\":", 14) != 0 || hw_buf_append(&b, colors, strlen(colors)) != 0 ||
			    hw_buf_append(&b, ",\"scales\":", 10) != 0 || hw_buf_append(&b, scales, strlen(scales)) != 0 ||
			    hw_buf_append(&b, ",\"wearing\":", 11) != 0 || hw_buf_append(&b, wearing, strlen(wearing)) != 0) {
				goto enc_err;
			}
			char tail[64];
			int tn = snprintf(tail, sizeof(tail), ",\"createdAt\":%" PRId64 "}", created);
			if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_err;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_err;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_err:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		if (sess.is_guest) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "guest_claim_required");
			resp_auth_error(resp, 403, 403, "claim_required", "GUEST_ACCOUNT_UNCLAIMED",
			                "Claim your Guest account to perform this action.");
			return 1;
		}
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "av_ocr:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "outfit_create_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing outfit payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		char name[64] = "";
		if (json_get_str(body, "name", name, sizeof(name)) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"outfit name required\"}\n");
			return 1;
		}
		ra_trim_ascii(name);
		if (!name[0] || ra_has_ctrl_chars(name)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid outfit name\"}\n");
			return 1;
		}
		char now_s[32];
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

		// Enforce outfit cap.
		const char *cparams[1] = {aid_s};
		hw_app_pg_result cres = {0};
		if (pg_exec(st->pg, "SELECT COUNT(*) FROM roblox_avatar_outfits WHERE account_id = $1::bigint", 1, cparams,
		            &cres) != 0) {
			pg_result_free(&cres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (cres.row_count == 1 && cres.rows[0].col_count >= 1 && cres.rows[0].cols[0] &&
		    strtoll(cres.rows[0].cols[0], NULL, 10) >= RA_MAX_OUTFITS) {
			pg_result_free(&cres);
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"outfit limit reached\"}\n");
			return 1;
		}
		pg_result_free(&cres);

		// Snapshot current avatar state (or defaults if none saved yet).
		const char *init_p[2] = {aid_s, now_s};
		hw_app_pg_result init_r = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_avatars (account_id, updated_at) VALUES ($1::bigint, $2::bigint) "
		            "ON CONFLICT (account_id) DO NOTHING",
		            2, init_p, &init_r) != 0) {
			pg_result_free(&init_r);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&init_r);

		const char *iparams[3] = {aid_s, name, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_avatar_outfits "
		            "(account_id, name, rig_type, body_colors_json, scales_json, wearing_json, created_at) "
		            "SELECT account_id, $2, rig_type, body_colors_json, scales_json, wearing_json, $3::bigint "
		            "FROM roblox_avatars WHERE account_id = $1::bigint "
		            "RETURNING outfit_id",
		            3, iparams, &res) != 0 ||
		    res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to save outfit\"}\n");
			return 1;
		}
		int64_t oid = strtoll(res.rows[0].cols[0], NULL, 10);
		pg_result_free(&res);
		char out[128];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", oid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// POST /roblox/avatar/outfits/<id>/wear & DELETE /roblox/avatar/outfits/<id>
static int handle_avatar_outfit_item(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     const char *id_str, int wear) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "av_outf:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "avatar_outfit_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t oid = 0;
	if (!parse_positive_i64(id_str, &oid)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid outfit id\"}\n");
		return 1;
	}
	char oid_s[32], aid_s[32], now_s[32];
	snprintf(oid_s, sizeof(oid_s), "%" PRId64, oid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	if (wear) {
		const char *params[3] = {now_s, oid_s, aid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_avatars "
		            "(account_id, rig_type, body_colors_json, scales_json, wearing_json, updated_at) "
		            "SELECT account_id, rig_type, body_colors_json, scales_json, wearing_json, $1::bigint "
		            "FROM roblox_avatar_outfits WHERE outfit_id = $2::bigint AND account_id = $3::bigint "
		            "ON CONFLICT (account_id) DO UPDATE SET "
		            "  rig_type = EXCLUDED.rig_type, body_colors_json = EXCLUDED.body_colors_json, "
		            "  scales_json = EXCLUDED.scales_json, wearing_json = EXCLUDED.wearing_json, "
		            "  updated_at = EXCLUDED.updated_at "
		            "RETURNING account_id",
		            3, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int ok = (res.row_count == 1);
		pg_result_free(&res);
		if (!ok) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"outfit not found\"}\n");
			return 1;
		}
		// Clear stale headshot URL when switching to a saved outfit.
		const char *ap[2] = {now_s, aid_s};
		hw_app_pg_result ares = {0};
		(void)pg_exec(st->pg,
		              "UPDATE roblox_accounts SET avatar_url = '', updated_at = $1::bigint "
		              "WHERE account_id = $2::bigint",
		              2, ap, &ares);
		pg_result_free(&ares);
		const char *sp[1] = {aid_s};
		hw_app_pg_result sres = {0};
		(void)pg_exec(st->pg, "UPDATE roblox_sessions SET avatar_url = '' WHERE account_id = $1::bigint", 1, sp, &sres);
		pg_result_free(&sres);
		return respond_avatar_state(st, sess.account_id, resp);
	}

	const char *params[2] = {oid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "DELETE FROM roblox_avatar_outfits WHERE outfit_id = $1::bigint AND account_id = $2::bigint "
	            "RETURNING outfit_id",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int deleted = (res.row_count == 1);
	pg_result_free(&res);
	if (!deleted) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"outfit not found\"}\n");
		return 1;
	}
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// ---- Wave-2 W2-ACCT-3: Groups / Communities (/roblox/groups) ----------------------------------

// GET /roblox/groups & POST /roblox/groups
static int handle_groups_collection(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "GET") == 0) {
		const char *ip = req_client_ip(req);
		char ip_key[128];
		snprintf(ip_key, sizeof(ip_key), "grp_lst_ip:%.110s", ip);
		int retry_after = 0;
		if (ra_rl_check_burst(st, ip_key, &retry_after)) {
			ra_audit(st, "denied", "denied", 0, NULL, ip, "groups_list_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		char q[64] = "";
		int has_q = query_get_param(req->query, "q", q, sizeof(q));
		if (has_q) {
			ra_trim_ascii(q);
			if (ra_has_ctrl_chars(q)) {
				hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid search query\"}\n");
				return 1;
			}
		}
		char pattern[160] = "";
		const char *params[1] = {pattern};
		hw_app_pg_result res = {0};
		int rc;
		if (has_q && q[0]) {
			size_t pn = 0;
			pattern[pn++] = '%';
			for (size_t qi = 0; q[qi] && pn + 3 < sizeof(pattern); qi++) {
				if (q[qi] == '%' || q[qi] == '_' || q[qi] == '\\') pattern[pn++] = '\\';
				pattern[pn++] = q[qi];
			}
			pattern[pn++] = '%';
			pattern[pn] = '\0';
			rc = pg_exec(st->pg,
			             "SELECT g.group_id, g.name, g.description, g.owner_id, a.account_name, g.emblem_url, "
			             "       g.shout_body, g.public_entry, "
			             "       (SELECT COUNT(*) FROM roblox_group_members m WHERE m.group_id = g.group_id) "
			             "FROM roblox_groups g JOIN roblox_accounts a ON a.account_id = g.owner_id "
			             "WHERE g.name ILIKE $1 ESCAPE '\\' ORDER BY g.group_id DESC LIMIT 50",
			             1, params, &res);
		} else {
			rc = pg_exec(st->pg,
			             "SELECT g.group_id, g.name, g.description, g.owner_id, a.account_name, g.emblem_url, "
			             "       g.shout_body, g.public_entry, "
			             "       (SELECT COUNT(*) FROM roblox_group_members m WHERE m.group_id = g.group_id) "
			             "FROM roblox_groups g JOIN roblox_accounts a ON a.account_id = g.owner_id "
			             "ORDER BY g.group_id DESC LIMIT 50",
			             0, NULL, &res);
		}
		if (rc != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 9) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t gid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			const char *gname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
			const char *gdesc = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
			int64_t owner_id = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
			const char *oname = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
			const char *emblem = res.rows[i].cols[5] ? res.rows[i].cols[5] : "";
			const char *shout = res.rows[i].cols[6] ? res.rows[i].cols[6] : "";
			int pub = (res.rows[i].cols[7] && (res.rows[i].cols[7][0] == 't' || res.rows[i].cols[7][0] == '1')) ? 1 : 0;
			int64_t mcnt = res.rows[i].cols[8] ? strtoll(res.rows[i].cols[8], NULL, 10) : 0;
			char head[64];
			int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", gid);
			if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, gname) != 0 ||
			    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, gdesc) != 0 ||
			    hw_buf_append(&b, ",\"emblemUrl\":", 13) != 0 || json_append_str(&b, emblem) != 0 ||
			    hw_buf_append(&b, ",\"shout\":{\"body\":", 17) != 0 || json_append_str(&b, shout) != 0 ||
			    hw_buf_append(&b, "},\"owner\":{\"userId\":", 20) != 0) {
				goto enc_fail;
			}
			char ohead[48];
			int ohn = snprintf(ohead, sizeof(ohead), "%" PRId64 ",\"username\":", owner_id);
			if (ohn <= 0 || hw_buf_append(&b, ohead, (size_t)ohn) != 0 || json_append_str(&b, oname) != 0) {
				goto enc_fail;
			}
			char tail[96];
			int tn = snprintf(tail, sizeof(tail), "},\"memberCount\":%" PRId64 ",\"publicEntryAllowed\":%s}", mcnt,
			                  pub ? "true" : "false");
			if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		hw_roblox_account_session sess;
		if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "grp_crt:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "group_create_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing group payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';

		char name[64] = "";
		char desc[512] = "";
		char emblem[256] = "";
		if (json_get_str(body, "name", name, sizeof(name)) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"group name (>=3 chars) required\"}\n");
			return 1;
		}
		ra_trim_ascii(name);
		if (strlen(name) < 3 || ra_has_ctrl_chars(name)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"group name (>=3 chars) required\"}\n");
			return 1;
		}
		if (json_get_str(body, "description", desc, sizeof(desc)) == 0) {
			ra_trim_ascii(desc);
			if (ra_has_ctrl_chars(desc)) {
				hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in description\"}\n");
				return 1;
			}
		}
		if (json_get_str(body, "emblemUrl", emblem, sizeof(emblem)) == 0) {
			ra_trim_ascii(emblem);
		}
		if (emblem[0] &&
		    (ra_has_ctrl_chars(emblem) || strncmp(emblem, "//", 2) == 0 ||
		     (strncmp(emblem, "/", 1) != 0 && strncasecmp(emblem, "https://", 8) != 0 &&
		      strncasecmp(emblem, "http://", 7) != 0))) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid emblemUrl scheme\"}\n");
			return 1;
		}

		char aid_s[32], now_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

		const char *gparams[5] = {name, desc, aid_s, emblem, now_s};
		hw_app_pg_result gres = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_groups (name, description, owner_id, emblem_url, created_at, updated_at) "
		            "VALUES ($1, $2, $3::bigint, $4, $5::bigint, $5::bigint) "
		            "ON CONFLICT (name) DO NOTHING RETURNING group_id",
		            5, gparams, &gres) != 0) {
			pg_result_free(&gres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (gres.row_count != 1 || gres.rows[0].col_count < 1 || !gres.rows[0].cols[0]) {
			pg_result_free(&gres);
			hw_app_http_resp_set_json(resp, 409, "{\"error\":\"group name already exists\"}\n");
			return 1;
		}
		int64_t gid = strtoll(gres.rows[0].cols[0], NULL, 10);
		pg_result_free(&gres);

		char gid_s[32];
		snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
		// Create default roles: Member (rank 1), Admin (rank 200), Owner (rank 255).
		const char *r1[1] = {gid_s};
		hw_app_pg_result rres = {0};
		(void)pg_exec(st->pg,
		              "INSERT INTO roblox_group_roles (group_id, name, rank) VALUES "
		              "($1::bigint, 'Member', 1), ($1::bigint, 'Admin', 200), ($1::bigint, 'Owner', 255) "
		              "RETURNING role_id, rank",
		              1, r1, &rres);
		int64_t owner_role_id = 0;
		for (size_t i = 0; i < rres.row_count; i++) {
			if (rres.rows[i].col_count >= 2 && rres.rows[i].cols[1] && atoi(rres.rows[i].cols[1]) == 255) {
				owner_role_id = strtoll(rres.rows[i].cols[0], NULL, 10);
			}
		}
		pg_result_free(&rres);

		if (owner_role_id > 0) {
			char rid_s[32];
			snprintf(rid_s, sizeof(rid_s), "%" PRId64, owner_role_id);
			const char *mparams[4] = {gid_s, aid_s, rid_s, now_s};
			hw_app_pg_result mres = {0};
			(void)pg_exec(st->pg,
			              "INSERT INTO roblox_group_members (group_id, account_id, role_id, joined_at) "
			              "VALUES ($1::bigint, $2::bigint, $3::bigint, $4::bigint) ON CONFLICT DO NOTHING",
			              4, mparams, &mres);
			pg_result_free(&mres);
		}

		ra_audit(st, "group_create", "ok", sess.account_id, sess.session_id, req_client_ip(req), "group_created");
		char out[128];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", gid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// GET /roblox/groups/<id>
static int handle_group_detail(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "grp_dtl_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "group_detail_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	const char *params[1] = {gid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT g.group_id, g.name, g.description, g.owner_id, a.account_name, g.emblem_url, "
	            "       g.shout_body, g.shout_updated_at, g.public_entry, g.created_at, "
	            "       (SELECT COUNT(*) FROM roblox_group_members m WHERE m.group_id = g.group_id), "
	            "       a.display_name, COALESCE(a.is_admin, FALSE)::text "
	            "FROM roblox_groups g JOIN roblox_accounts a ON a.account_id = g.owner_id "
	            "WHERE g.group_id = $1::bigint LIMIT 1",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 13) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	const char *gname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
	const char *gdesc = res.rows[0].cols[2] ? res.rows[0].cols[2] : "";
	int64_t owner_id = res.rows[0].cols[3] ? strtoll(res.rows[0].cols[3], NULL, 10) : 0;
	const char *oname = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
	const char *emblem = res.rows[0].cols[5] ? res.rows[0].cols[5] : "";
	const char *shout = res.rows[0].cols[6] ? res.rows[0].cols[6] : "";
	int64_t shout_at = res.rows[0].cols[7] ? strtoll(res.rows[0].cols[7], NULL, 10) : 0;
	int pub = (res.rows[0].cols[8] && (res.rows[0].cols[8][0] == 't' || res.rows[0].cols[8][0] == '1')) ? 1 : 0;
	int64_t created = res.rows[0].cols[9] ? strtoll(res.rows[0].cols[9], NULL, 10) : 0;
	int64_t mcnt = res.rows[0].cols[10] ? strtoll(res.rows[0].cols[10], NULL, 10) : 0;
	const char *odname = (res.rows[0].cols[11] && res.rows[0].cols[11][0]) ? res.rows[0].cols[11] : oname;
	int o_verified = (res.rows[0].cols[12] && (res.rows[0].cols[12][0] == 't' || res.rows[0].cols[12][0] == '1')) ? 1 : 0;

	hw_buf b;
	hw_buf_init(&b);
	char head[64];
	int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", gid);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, gname) != 0 ||
	    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, gdesc) != 0 ||
	    hw_buf_append(&b, ",\"emblemUrl\":", 13) != 0 || json_append_str(&b, emblem) != 0 ||
	    hw_buf_append(&b, ",\"shout\":{\"body\":", 17) != 0 || json_append_str(&b, shout) != 0) {
		goto enc_fail;
	}
	char mid[96];
	int mn = snprintf(mid, sizeof(mid),
	                  ",\"updated\":%" PRId64 "},\"owner\":{\"userId\":%" PRId64 ",\"username\":", shout_at, owner_id);
	if (mn <= 0 || hw_buf_append(&b, mid, (size_t)mn) != 0 || json_append_str(&b, oname) != 0 ||
	    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, odname) != 0) {
		goto enc_fail;
	}
	char tail[192];
	int tn = snprintf(tail, sizeof(tail),
	                  ",\"hasVerifiedBadge\":%s},\"memberCount\":%" PRId64
	                  ",\"publicEntryAllowed\":%s,\"createdAt\":%" PRId64 "}\n",
	                  o_verified ? "true" : "false", mcnt, pub ? "true" : "false", created);
	if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// Return actor's effective rank in a group (255 if owner, member rank otherwise, -1 if not a member).
// Returns 0 on success, -1 on storage error.
static int group_get_actor_rank(ra_state *st, int64_t gid, int64_t uid, int *out_rank, int *out_is_owner) {
	if (out_rank) *out_rank = -1;
	if (out_is_owner) *out_is_owner = 0;
	char gid_s[32], uid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, uid);
	const char *params[2] = {gid_s, uid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT (g.owner_id = $2::bigint)::int, COALESCE(r.rank, -1) "
	            "FROM roblox_groups g "
	            "LEFT JOIN roblox_group_members m ON m.group_id = g.group_id AND m.account_id = $2::bigint "
	            "LEFT JOIN roblox_group_roles r ON r.role_id = m.role_id "
	            "WHERE g.group_id = $1::bigint LIMIT 1",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		return -1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 2) {
		pg_result_free(&res);
		return 1; // group not found
	}
	int is_owner = (res.rows[0].cols[0] && atoi(res.rows[0].cols[0]) != 0) ? 1 : 0;
	int rank = res.rows[0].cols[1] ? atoi(res.rows[0].cols[1]) : -1;
	if (is_owner) rank = 255;
	if (out_rank) *out_rank = rank;
	if (out_is_owner) *out_is_owner = is_owner;
	pg_result_free(&res);
	return 0;
}

// POST /roblox/groups/<id>/join & /leave
static int handle_group_membership(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                   int joining) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_mem:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_membership_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char gid_s[32], aid_s[32], now_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	if (joining) {
		const char *params[3] = {gid_s, aid_s, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_group_members (group_id, account_id, role_id, joined_at) "
		            "SELECT g.group_id, $2::bigint, r.role_id, $3::bigint "
		            "FROM roblox_groups g "
		            "JOIN roblox_group_roles r ON r.group_id = g.group_id AND r.rank = 1 "
		            "WHERE g.group_id = $1::bigint AND g.public_entry = TRUE "
		            "ON CONFLICT (group_id, account_id) DO NOTHING "
		            "RETURNING group_id",
		            3, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int inserted = (res.row_count == 1);
		pg_result_free(&res);
		if (!inserted) {
			int arank = -1, is_owner = 0;
			int grc = group_get_actor_rank(st, gid, sess.account_id, &arank, &is_owner);
			if (grc < 0) {
				hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
				return 1;
			}
			if (grc == 1) {
				hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
				return 1;
			}
			if (arank < 0) {
				hw_app_http_resp_set_json(resp, 403, "{\"error\":\"group does not allow public entry\"}\n");
				return 1;
			}
		}
		hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"joined\":true}\n");
		return 1;
	}

	int arank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &arank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (is_owner) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"group owner cannot leave the group\"}\n");
		return 1;
	}

	const char *params[2] = {gid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, "DELETE FROM roblox_group_members WHERE group_id = $1::bigint AND account_id = $2::bigint", 2,
	            params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// Verify group exists; returns 1 if found, 0 if response was written (404 or 503).
static int group_exists_check(ra_state *st, int64_t gid, hw_app_http_resp *resp) {
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	const char *params[1] = {gid_s};
	hw_app_pg_result chk = {0};
	if (pg_exec(st->pg, "SELECT 1 FROM roblox_groups WHERE group_id = $1::bigint LIMIT 1", 1, params, &chk) != 0) {
		pg_result_free(&chk);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 0;
	}
	int exists = (chk.row_count == 1);
	pg_result_free(&chk);
	if (!exists) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 0;
	}
	return 1;
}

// GET /roblox/groups/<id>/roles
static int handle_group_roles(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "grp_rlg_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "group_roles_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!group_exists_check(st, gid, resp)) return 1;
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	const char *params[1] = {gid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT r.role_id, r.name, r.rank, r.description, "
	            "       (SELECT COUNT(*) FROM roblox_group_members m WHERE m.role_id = r.role_id) "
	            "FROM roblox_group_roles r WHERE r.group_id = $1::bigint ORDER BY r.rank ASC",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	hw_buf b;
	hw_buf_init(&b);
	char head[64];
	int hn = snprintf(head, sizeof(head), "{\"groupId\":%" PRId64 ",\"roles\":[", gid);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t rid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *rname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		int rank = res.rows[i].cols[2] ? atoi(res.rows[i].cols[2]) : 0;
		const char *rdesc = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int64_t mcnt = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		char rh[64];
		int rhn = snprintf(rh, sizeof(rh), "{\"id\":%" PRId64 ",\"name\":", rid);
		if (rhn <= 0 || hw_buf_append(&b, rh, (size_t)rhn) != 0 || json_append_str(&b, rname) != 0 ||
		    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, rdesc) != 0) {
			goto enc_fail;
		}
		char rt[64];
		int rtn = snprintf(rt, sizeof(rt), ",\"rank\":%d,\"memberCount\":%" PRId64 "}", rank, mcnt);
		if (rtn <= 0 || hw_buf_append(&b, rt, (size_t)rtn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// POST /roblox/groups/<id>/roles
static int handle_group_roles_create(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_rol:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_role_create_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing role payload\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char name[64] = "";
	char desc[256] = "";
	int64_t rank_i = 0;
	if (json_get_str(body, "name", name, sizeof(name)) != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"role name required\"}\n");
		return 1;
	}
	ra_trim_ascii(name);
	if (!name[0] || ra_has_ctrl_chars(name)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid role name\"}\n");
		return 1;
	}
	if (json_get_i64(body, "rank", &rank_i) != 0 || rank_i < 1 || rank_i > 254) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"rank must be between 1 and 254\"}\n");
		return 1;
	}
	if (json_get_str(body, "description", desc, sizeof(desc)) == 0) {
		ra_trim_ascii(desc);
		if (ra_has_ctrl_chars(desc)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in role description\"}\n");
			return 1;
		}
	}

	int actor_rank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (!is_owner && (actor_rank < 200 || actor_rank <= (int)rank_i)) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient rank to create this role\"}\n");
		return 1;
	}

	char gid_s[32], rank_s[16];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(rank_s, sizeof(rank_s), "%" PRId64, rank_i);
	const char *params[4] = {gid_s, name, rank_s, desc};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_group_roles (group_id, name, rank, description) "
	            "VALUES ($1::bigint, $2, $3::int, $4) "
	            "ON CONFLICT (group_id, rank) DO NOTHING RETURNING role_id",
	            4, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 409, "{\"error\":\"a role with that rank already exists\"}\n");
		return 1;
	}
	int64_t rid = strtoll(res.rows[0].cols[0], NULL, 10);
	pg_result_free(&res);

	hw_buf b;
	hw_buf_init(&b);
	char rh[64];
	int rhn = snprintf(rh, sizeof(rh), "{\"id\":%" PRId64 ",\"name\":", rid);
	if (rhn <= 0 || hw_buf_append(&b, rh, (size_t)rhn) != 0 || json_append_str(&b, name) != 0 ||
	    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, desc) != 0) {
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	char rt[64];
	int rtn = snprintf(rt, sizeof(rt), ",\"rank\":%" PRId64 ",\"memberCount\":0,\"ok\":true}\n", rank_i);
	if (rtn <= 0 || hw_buf_append(&b, rt, (size_t)rtn) != 0) {
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

// PATCH /roblox/groups/<id>/roles/<roleId>
static int handle_group_role_update(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                    int64_t role_id) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_ru:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_role_update_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing role payload\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int actor_rank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (!is_owner && actor_rank < 200) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
		return 1;
	}

	char gid_s[32], rid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(rid_s, sizeof(rid_s), "%" PRId64, role_id);
	const char *lparams[2] = {gid_s, rid_s};
	hw_app_pg_result lres = {0};
	if (pg_exec(st->pg,
	            "SELECT name, rank, description FROM roblox_group_roles "
	            "WHERE group_id = $1::bigint AND role_id = $2::bigint LIMIT 1",
	            2, lparams, &lres) != 0) {
		pg_result_free(&lres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (lres.row_count != 1 || lres.rows[0].col_count < 3) {
		pg_result_free(&lres);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"role not found\"}\n");
		return 1;
	}
	char cur_name[64] = "";
	char cur_desc[256] = "";
	int old_rank = lres.rows[0].cols[1] ? atoi(lres.rows[0].cols[1]) : 0;
	snprintf(cur_name, sizeof(cur_name), "%s", lres.rows[0].cols[0] ? lres.rows[0].cols[0] : "");
	snprintf(cur_desc, sizeof(cur_desc), "%s", lres.rows[0].cols[2] ? lres.rows[0].cols[2] : "");
	pg_result_free(&lres);

	char new_name[64];
	char new_desc[256];
	snprintf(new_name, sizeof(new_name), "%s", cur_name);
	snprintf(new_desc, sizeof(new_desc), "%s", cur_desc);
	int64_t new_rank = old_rank;

	char tmp_name[64] = "";
	if (json_get_str(body, "name", tmp_name, sizeof(tmp_name)) == 0) {
		ra_trim_ascii(tmp_name);
		if (!tmp_name[0] || ra_has_ctrl_chars(tmp_name)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid role name\"}\n");
			return 1;
		}
		snprintf(new_name, sizeof(new_name), "%s", tmp_name);
	}
	char tmp_desc[256] = "";
	if (json_get_str(body, "description", tmp_desc, sizeof(tmp_desc)) == 0) {
		ra_trim_ascii(tmp_desc);
		if (ra_has_ctrl_chars(tmp_desc)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in role description\"}\n");
			return 1;
		}
		snprintf(new_desc, sizeof(new_desc), "%s", tmp_desc);
	}
	int64_t parsed_rank = 0;
	if (json_get_i64(body, "rank", &parsed_rank) == 0) {
		new_rank = parsed_rank;
	}

	if (old_rank == 255) {
		if (!is_owner) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"only owner can edit Owner role\"}\n");
			return 1;
		}
		if (new_rank != 255) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"cannot change rank of Owner role\"}\n");
			return 1;
		}
	} else if (old_rank == 1) {
		if (new_rank != 1) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"cannot change rank of default Member role\"}\n");
			return 1;
		}
	} else {
		if (new_rank < 2 || new_rank > 254) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"custom role rank must be between 2 and 254\"}\n");
			return 1;
		}
		if (!is_owner && (actor_rank <= old_rank || actor_rank <= (int)new_rank)) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient rank to modify this role\"}\n");
			return 1;
		}
	}

	if (new_rank != old_rank) {
		char nrank_s[16];
		snprintf(nrank_s, sizeof(nrank_s), "%" PRId64, new_rank);
		const char *cparams[3] = {gid_s, nrank_s, rid_s};
		hw_app_pg_result cres = {0};
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_group_roles "
		            "WHERE group_id = $1::bigint AND rank = $2::int AND role_id <> $3::bigint LIMIT 1",
		            3, cparams, &cres) != 0) {
			pg_result_free(&cres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int conflict = (cres.row_count > 0);
		pg_result_free(&cres);
		if (conflict) {
			hw_app_http_resp_set_json(resp, 409, "{\"error\":\"a role with that rank already exists\"}\n");
			return 1;
		}
	}

	char nrank_s[16];
	snprintf(nrank_s, sizeof(nrank_s), "%" PRId64, new_rank);
	const char *uparams[5] = {new_name, nrank_s, new_desc, gid_s, rid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_group_roles SET name = $1, rank = $2::int, description = $3 "
	            "WHERE group_id = $4::bigint AND role_id = $5::bigint RETURNING role_id",
	            5, uparams, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int updated = (ures.row_count == 1);
	pg_result_free(&ures);
	if (!updated) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"role not found\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	char rh[64];
	int rhn = snprintf(rh, sizeof(rh), "{\"id\":%" PRId64 ",\"name\":", role_id);
	if (rhn <= 0 || hw_buf_append(&b, rh, (size_t)rhn) != 0 || json_append_str(&b, new_name) != 0 ||
	    hw_buf_append(&b, ",\"description\":", 15) != 0 || json_append_str(&b, new_desc) != 0) {
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	char rt[48];
	int rtn = snprintf(rt, sizeof(rt), ",\"rank\":%" PRId64 ",\"ok\":true}\n", new_rank);
	if (rtn <= 0 || hw_buf_append(&b, rt, (size_t)rtn) != 0) {
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

// DELETE /roblox/groups/<id>/roles/<roleId>
static int handle_group_role_delete(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                    int64_t role_id) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_rd:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_role_delete_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	int actor_rank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (!is_owner && actor_rank < 200) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
		return 1;
	}

	char gid_s[32], rid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(rid_s, sizeof(rid_s), "%" PRId64, role_id);
	const char *lparams[2] = {gid_s, rid_s};
	hw_app_pg_result lres = {0};
	if (pg_exec(st->pg,
	            "SELECT rank FROM roblox_group_roles WHERE group_id = $1::bigint AND role_id = $2::bigint LIMIT 1", 2,
	            lparams, &lres) != 0) {
		pg_result_free(&lres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (lres.row_count != 1 || lres.rows[0].col_count < 1 || !lres.rows[0].cols[0]) {
		pg_result_free(&lres);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"role not found\"}\n");
		return 1;
	}
	int target_rank = atoi(lres.rows[0].cols[0]);
	pg_result_free(&lres);

	if (target_rank == 1 || target_rank == 255) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"cannot delete built-in Member or Owner role\"}\n");
		return 1;
	}
	if (!is_owner && actor_rank <= target_rank) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient rank to delete this role\"}\n");
		return 1;
	}

	const char *mparams[1] = {gid_s};
	hw_app_pg_result mres = {0};
	if (pg_exec(st->pg, "SELECT role_id FROM roblox_group_roles WHERE group_id = $1::bigint AND rank = 1 LIMIT 1", 1,
	            mparams, &mres) != 0 ||
	    mres.row_count != 1 || mres.rows[0].col_count < 1 || !mres.rows[0].cols[0]) {
		pg_result_free(&mres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"default Member role missing\"}\n");
		return 1;
	}
	int64_t member_role_id = strtoll(mres.rows[0].cols[0], NULL, 10);
	pg_result_free(&mres);

	char mrid_s[32];
	snprintf(mrid_s, sizeof(mrid_s), "%" PRId64, member_role_id);
	const char *rparams[3] = {mrid_s, gid_s, rid_s};
	hw_app_pg_result rres = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_group_members SET role_id = $1::bigint "
	            "WHERE group_id = $2::bigint AND role_id = $3::bigint",
	            3, rparams, &rres) != 0) {
		pg_result_free(&rres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to reassign members\"}\n");
		return 1;
	}
	pg_result_free(&rres);

	const char *dparams[2] = {gid_s, rid_s};
	hw_app_pg_result dres = {0};
	if (pg_exec(st->pg, "DELETE FROM roblox_group_roles WHERE group_id = $1::bigint AND role_id = $2::bigint", 2,
	            dparams, &dres) != 0) {
		pg_result_free(&dres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to delete role\"}\n");
		return 1;
	}
	pg_result_free(&dres);

	char out[128];
	snprintf(out, sizeof(out), "{\"ok\":true,\"deletedRoleId\":%" PRId64 ",\"reassignedToRoleId\":%" PRId64 "}\n",
	         role_id, member_role_id);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET / POST /roblox/groups/<id>/wall
static int handle_group_wall(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);

	if (strcmp(req->method, "GET") == 0) {
		const char *ip = req_client_ip(req);
		char ip_key[128];
		snprintf(ip_key, sizeof(ip_key), "grp_wlg_ip:%.110s", ip);
		int retry_after = 0;
		if (ra_rl_check_burst(st, ip_key, &retry_after)) {
			ra_audit(st, "denied", "denied", 0, NULL, ip, "group_wall_get_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!group_exists_check(st, gid, resp)) return 1;
		const char *params[1] = {gid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT w.post_id, w.author_id, a.account_name, a.display_name, w.body, w.created_at "
		            "FROM roblox_group_wall w JOIN roblox_accounts a ON a.account_id = w.author_id "
		            "WHERE w.group_id = $1::bigint ORDER BY w.created_at DESC LIMIT 50",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 6) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t pid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			int64_t uid = res.rows[i].cols[1] ? strtoll(res.rows[i].cols[1], NULL, 10) : 0;
			const char *uname = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
			const char *dname = (res.rows[i].cols[3] && res.rows[i].cols[3][0]) ? res.rows[i].cols[3] : uname;
			const char *pbody = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
			int64_t created = res.rows[i].cols[5] ? strtoll(res.rows[i].cols[5], NULL, 10) : 0;
			char ph[96];
			int phn = snprintf(ph, sizeof(ph),
			                   "{\"id\":%" PRId64 ",\"poster\":{\"userId\":%" PRId64 ",\"username\":", pid, uid);
			if (phn <= 0 || hw_buf_append(&b, ph, (size_t)phn) != 0 || json_append_str(&b, uname) != 0 ||
			    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
			    hw_buf_append(&b, "},\"body\":", 9) != 0 || json_append_str(&b, pbody) != 0) {
				goto enc_fail;
			}
			char pt[48];
			int ptn = snprintf(pt, sizeof(pt), ",\"created\":%" PRId64 "}", created);
			if (ptn <= 0 || hw_buf_append(&b, pt, (size_t)ptn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		hw_roblox_account_session sess;
		if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "grp_wall:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "group_wall_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing wall post body\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		char text[512] = "";
		if (json_get_str(body, "body", text, sizeof(text)) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"body required\"}\n");
			return 1;
		}
		ra_trim_ascii(text);
		if (!text[0]) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"body required\"}\n");
			return 1;
		}

		char aid_s[32], now_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

		// Require group membership to post on wall.
		const char *mcheck[2] = {gid_s, aid_s};
		hw_app_pg_result mres = {0};
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_group_members WHERE group_id = $1::bigint AND account_id = $2::bigint", 2,
		            mcheck, &mres) != 0) {
			pg_result_free(&mres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int is_member = (mres.row_count == 1);
		pg_result_free(&mres);
		if (!is_member) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"group membership required\"}\n");
			return 1;
		}

		const char *params[4] = {gid_s, aid_s, text, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_group_wall (group_id, author_id, body, created_at) "
		            "VALUES ($1::bigint, $2::bigint, $3, $4::bigint) RETURNING post_id",
		            4, params, &res) != 0 ||
		    res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to post\"}\n");
			return 1;
		}
		int64_t pid = strtoll(res.rows[0].cols[0], NULL, 10);
		pg_result_free(&res);
		char out[96];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", pid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// PATCH / PUT /roblox/groups/<id>/shout (owner or rank >= 200)
static int handle_group_shout(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_sht:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_shout_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing shout payload\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	char msg[256] = "";
	if (json_get_str(body, "message", msg, sizeof(msg)) != 0 && json_get_str(body, "body", msg, sizeof(msg)) != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"message required\"}\n");
		return 1;
	}
	ra_trim_ascii(msg);
	if (ra_has_ctrl_chars(msg)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in shout message\"}\n");
		return 1;
	}

	int actor_rank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (!is_owner && actor_rank < 200) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
		return 1;
	}

	char gid_s[32], aid_s[32], now_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	const char *params[4] = {msg, aid_s, now_s, gid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(
	        st->pg,
	        "UPDATE roblox_groups g "
	        "SET shout_body = $1, shout_poster_id = $2::bigint, shout_updated_at = $3::bigint, updated_at = $3::bigint "
	        "WHERE g.group_id = $4::bigint "
	        "  AND (g.owner_id = $2::bigint OR EXISTS ("
	        "    SELECT 1 FROM roblox_group_members m JOIN roblox_group_roles r ON r.role_id = m.role_id "
	        "    WHERE m.group_id = g.group_id AND m.account_id = $2::bigint AND r.rank >= 200)) "
	        "RETURNING g.group_id",
	        4, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int ok = (res.row_count == 1);
	pg_result_free(&res);
	if (!ok) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
		return 1;
	}
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// ---- Wave-2 W2-ACCT-2: Platform Chat (/roblox/chat) & Private Messages (/roblox/messages) -----

// GET /roblox/chat/conversations & POST /roblox/chat/conversations
static int handle_chat_conversations(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (strcmp(req->method, "GET") == 0) {
		const char *params[1] = {aid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT c.conversation_id, c.title, c.conv_type, c.updated_at, "
		            "       COALESCE((SELECT m.content FROM roblox_chat_messages m "
		            "                 WHERE m.conversation_id = c.conversation_id "
		            "                 ORDER BY m.created_at DESC LIMIT 1), '') "
		            "FROM roblox_chat_conversations c "
		            "JOIN roblox_chat_participants p ON p.conversation_id = c.conversation_id "
		            "WHERE p.account_id = $1::bigint "
		            "ORDER BY c.updated_at DESC LIMIT 50",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"conversations\":[", 18) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 5) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t cid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			const char *title = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
			const char *ctype = res.rows[i].cols[2] ? res.rows[i].cols[2] : "one_to_one";
			int64_t upd = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
			const char *preview = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
			char ch[64];
			int chn = snprintf(ch, sizeof(ch), "{\"id\":%" PRId64 ",\"title\":", cid);
			if (chn <= 0 || hw_buf_append(&b, ch, (size_t)chn) != 0 || json_append_str(&b, title) != 0 ||
			    hw_buf_append(&b, ",\"type\":", 8) != 0 || json_append_str(&b, ctype) != 0 ||
			    hw_buf_append(&b, ",\"lastMessage\":", 15) != 0 || json_append_str(&b, preview) != 0) {
				goto enc_fail;
			}
			char ct[48];
			int ctn = snprintf(ct, sizeof(ct), ",\"updatedAt\":%" PRId64 "}", upd);
			if (ctn <= 0 || hw_buf_append(&b, ct, (size_t)ctn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		if (sess.is_guest) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "guest_claim_required");
			resp_auth_error(resp, 403, 403, "claim_required", "GUEST_ACCOUNT_UNCLAIMED",
			                "Claim your Guest account to perform this action.");
			return 1;
		}
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "chat_cv:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "chat_conv_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing conversation payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';

		char title[64] = "";
		(void)json_get_str(body, "title", title, sizeof(title));
		ra_trim_ascii(title);
		if (ra_has_ctrl_chars(title)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in title\"}\n");
			return 1;
		}
		int64_t participant_id = 0;
		(void)json_get_i64(body, "participantUserId", &participant_id);
		if (participant_id <= 0) (void)json_get_i64(body, "targetUserId", &participant_id);
		if (participant_id <= 0 || participant_id == sess.account_id) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"valid participantUserId required\"}\n");
			return 1;
		}

		char pid_s[32], now_s[32];
		snprintf(pid_s, sizeof(pid_s), "%" PRId64, participant_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

		// Verify target participant exists and is enabled before creating the conversation row.
		const char *chk_p[1] = {pid_s};
		hw_app_pg_result chk_r = {0};
		if (pg_exec(st->pg, "SELECT 1 FROM roblox_accounts WHERE account_id = $1::bigint AND enabled = TRUE LIMIT 1",
		            1, chk_p, &chk_r) != 0) {
			pg_result_free(&chk_r);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int p_exists = (chk_r.row_count == 1);
		pg_result_free(&chk_r);
		if (!p_exists) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"participant user not found\"}\n");
			return 1;
		}

		const char *cparams[3] = {title, aid_s, now_s};
		hw_app_pg_result cres = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_chat_conversations (title, conv_type, created_by, created_at, updated_at) "
		            "VALUES ($1, 'one_to_one', $2::bigint, $3::bigint, $3::bigint) RETURNING conversation_id",
		            3, cparams, &cres) != 0 ||
		    cres.row_count != 1 || !cres.rows[0].cols[0]) {
			pg_result_free(&cres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to create conversation\"}\n");
			return 1;
		}
		int64_t cid = strtoll(cres.rows[0].cols[0], NULL, 10);
		pg_result_free(&cres);

		char cid_s[32];
		snprintf(cid_s, sizeof(cid_s), "%" PRId64, cid);
		const char *p1[3] = {cid_s, aid_s, now_s};
		const char *p2[3] = {cid_s, pid_s, now_s};
		hw_app_pg_result pres = {0};
		(void)pg_exec(st->pg,
		              "INSERT INTO roblox_chat_participants (conversation_id, account_id, joined_at) "
		              "VALUES ($1::bigint, $2::bigint, $3::bigint) ON CONFLICT DO NOTHING",
		              3, p1, &pres);
		pg_result_free(&pres);
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_chat_participants (conversation_id, account_id, joined_at) "
		            "VALUES ($1::bigint, $2::bigint, $3::bigint) ON CONFLICT DO NOTHING",
		            3, p2, &pres) != 0) {
			pg_result_free(&pres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		pg_result_free(&pres);

		char out[96];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", cid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

static void ra_chat_broadcast(ra_state *st, int64_t cid, int64_t mid, int64_t sender_id, const char *sender_name,
                              const char *content, int64_t created_at) {
	if (!st) return;
	hw_buf b;
	hw_buf_init(&b);
	char head[128];
	int hn = snprintf(head, sizeof(head),
	                  "{\"type\":\"message\",\"conversationId\":%" PRId64 ",\"id\":%" PRId64
	                  ",\"senderUserId\":%" PRId64 ",\"senderName\":",
	                  cid, mid, sender_id);
	if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, sender_name) != 0 ||
	    hw_buf_append(&b, ",\"content\":", 11) != 0 || json_append_str(&b, content) != 0) {
		hw_buf_free(&b);
		return;
	}
	char tail[64];
	int tn = snprintf(tail, sizeof(tail), ",\"sent\":%" PRId64 "}", created_at);
	if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) {
		hw_buf_free(&b);
		return;
	}

	char cid_s[32];
	snprintf(cid_s, sizeof(cid_s), "%" PRId64, cid);
	const char *params[1] = {cid_s};
	hw_app_pg_result pres = {0};
	int64_t members[32];
	size_t nmembers = 0;
	if (pg_exec(st->pg, "SELECT account_id FROM roblox_chat_participants WHERE conversation_id = $1::bigint LIMIT 32",
	            1, params, &pres) == 0) {
		for (size_t i = 0; i < pres.row_count && nmembers < 32; i++) {
			if (pres.rows[i].col_count >= 1 && pres.rows[i].cols[0]) {
				members[nmembers++] = strtoll(pres.rows[i].cols[0], NULL, 10);
			}
		}
	}
	pg_result_free(&pres);

	pthread_mutex_lock(&st->chat_ws_mu);
	for (size_t i = 0; i < RA_MAX_CHAT_WS; i++) {
		ra_chat_ws_sub *sub = &st->chat_ws[i];
		if (!sub->conn || !sub->conn->send) continue;
		if (sub->conversation_id != 0 && sub->conversation_id != cid) continue;
		int is_member = 0;
		for (size_t m = 0; m < nmembers; m++) {
			if (members[m] == sub->account_id) {
				is_member = 1;
				break;
			}
		}
		if (!is_member) continue;
		(void)sub->conn->send(sub->conn, HW_APP_WS_TEXT, hw_buf_head(&b), hw_buf_avail(&b));
	}
	pthread_mutex_unlock(&st->chat_ws_mu);
	hw_buf_free(&b);
}

// GET / POST /roblox/chat/conversations/<id>/messages
static int handle_chat_messages(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t cid) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char cid_s[32], aid_s[32];
	snprintf(cid_s, sizeof(cid_s), "%" PRId64, cid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	// Verify caller is a participant in this conversation.
	const char *pcheck[2] = {cid_s, aid_s};
	hw_app_pg_result pres = {0};
	if (pg_exec(st->pg,
	            "SELECT 1 FROM roblox_chat_participants WHERE conversation_id = $1::bigint AND account_id = $2::bigint",
	            2, pcheck, &pres) != 0) {
		pg_result_free(&pres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int is_member = (pres.row_count == 1);
	pg_result_free(&pres);
	if (!is_member) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"not a conversation participant\"}\n");
		return 1;
	}

	if (strcmp(req->method, "GET") == 0) {
		const char *params[1] = {cid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT m.message_id, m.sender_id, a.account_name, m.content, m.created_at "
		            "FROM roblox_chat_messages m JOIN roblox_accounts a ON a.account_id = m.sender_id "
		            "WHERE m.conversation_id = $1::bigint ORDER BY m.created_at ASC LIMIT 100",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"messages\":[", 13) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 5) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t mid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			int64_t sid = res.rows[i].cols[1] ? strtoll(res.rows[i].cols[1], NULL, 10) : 0;
			const char *sname = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
			const char *content = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
			int64_t created = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
			char mh[96];
			int mhn = snprintf(mh, sizeof(mh), "{\"id\":%" PRId64 ",\"senderUserId\":%" PRId64 ",\"senderName\":", mid,
			                   sid);
			if (mhn <= 0 || hw_buf_append(&b, mh, (size_t)mhn) != 0 || json_append_str(&b, sname) != 0 ||
			    hw_buf_append(&b, ",\"content\":", 11) != 0 || json_append_str(&b, content) != 0) {
				goto enc_fail;
			}
			char mt[48];
			int mtn = snprintf(mt, sizeof(mt), ",\"sent\":%" PRId64 "}", created);
			if (mtn <= 0 || hw_buf_append(&b, mt, (size_t)mtn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		if (sess.is_guest) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "guest_claim_required");
			resp_auth_error(resp, 403, 403, "claim_required", "GUEST_ACCOUNT_UNCLAIMED",
			                "Claim your Guest account to perform this action.");
			return 1;
		}
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "chat_msg:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "chat_message_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing message content\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		char content[512] = "";
		if (json_get_str(body, "content", content, sizeof(content)) != 0 &&
		    json_get_str(body, "message", content, sizeof(content)) != 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"content required\"}\n");
			return 1;
		}
		ra_trim_ascii(content);
		if (!content[0]) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"empty message\"}\n");
			return 1;
		}
		char now_s[32];
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
		const char *params[4] = {cid_s, aid_s, content, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_chat_messages (conversation_id, sender_id, content, created_at) "
		            "VALUES ($1::bigint, $2::bigint, $3, $4::bigint) RETURNING message_id",
		            4, params, &res) != 0 ||
		    res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"failed to send message\"}\n");
			return 1;
		}
		int64_t mid = strtoll(res.rows[0].cols[0], NULL, 10);
		pg_result_free(&res);

		const char *up[2] = {now_s, cid_s};
		hw_app_pg_result ures = {0};
		(void)pg_exec(st->pg,
		              "UPDATE roblox_chat_conversations SET updated_at = $1::bigint WHERE conversation_id = $2::bigint",
		              2, up, &ures);
		pg_result_free(&ures);

		ra_chat_broadcast(st, cid, mid, sess.account_id, sess.username, content, ra_now_sec(st));

		char out[96];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", mid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// GET /roblox/messages?tab=inbox|sent|archive & POST /roblox/messages
static int handle_private_messages(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (strcmp(req->method, "GET") == 0) {
		char tab[16] = "inbox";
		(void)query_get_param(req->query, "tab", tab, sizeof(tab));
		const char *sql = strcmp(tab, "sent") == 0
		                      ? "SELECT m.message_id, m.sender_id, s.account_name, m.recipient_id, r.account_name, "
		                        "       m.subject, m.body, m.is_read, m.created_at "
		                        "FROM roblox_private_messages m "
		                        "JOIN roblox_accounts s ON s.account_id = m.sender_id "
		                        "JOIN roblox_accounts r ON r.account_id = m.recipient_id "
		                        "WHERE m.sender_id = $1::bigint ORDER BY m.created_at DESC LIMIT 50"
		                  : strcmp(tab, "archive") == 0
		                      ? "SELECT m.message_id, m.sender_id, s.account_name, m.recipient_id, r.account_name, "
		                        "       m.subject, m.body, m.is_read, m.created_at "
		                        "FROM roblox_private_messages m "
		                        "JOIN roblox_accounts s ON s.account_id = m.sender_id "
		                        "JOIN roblox_accounts r ON r.account_id = m.recipient_id "
		                        "WHERE m.recipient_id = $1::bigint AND m.archived_by_recipient = TRUE "
		                        "ORDER BY m.created_at DESC LIMIT 50"
		                      : "SELECT m.message_id, m.sender_id, s.account_name, m.recipient_id, r.account_name, "
		                        "       m.subject, m.body, m.is_read, m.created_at "
		                        "FROM roblox_private_messages m "
		                        "JOIN roblox_accounts s ON s.account_id = m.sender_id "
		                        "JOIN roblox_accounts r ON r.account_id = m.recipient_id "
		                        "WHERE m.recipient_id = $1::bigint AND m.archived_by_recipient = FALSE "
		                        "ORDER BY m.created_at DESC LIMIT 50";
		const char *params[1] = {aid_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"collection\":[", 15) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 9) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t mid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			int64_t sid = res.rows[i].cols[1] ? strtoll(res.rows[i].cols[1], NULL, 10) : 0;
			const char *sname = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
			int64_t rid = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
			const char *rname = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
			const char *subj = res.rows[i].cols[5] ? res.rows[i].cols[5] : "";
			const char *mbody = res.rows[i].cols[6] ? res.rows[i].cols[6] : "";
			int is_read = (res.rows[i].cols[7] && (res.rows[i].cols[7][0] == 't' || res.rows[i].cols[7][0] == '1')) ? 1 : 0;
			int64_t created = res.rows[i].cols[8] ? strtoll(res.rows[i].cols[8], NULL, 10) : 0;
			char mh[96];
			int mhn = snprintf(mh, sizeof(mh), "{\"id\":%" PRId64 ",\"sender\":{\"id\":%" PRId64 ",\"name\":", mid,
			                   sid);
			if (mhn <= 0 || hw_buf_append(&b, mh, (size_t)mhn) != 0 || json_append_str(&b, sname) != 0) goto enc_fail;
			char rm[64];
			int rmn = snprintf(rm, sizeof(rm), "},\"recipient\":{\"id\":%" PRId64 ",\"name\":", rid);
			if (rmn <= 0 || hw_buf_append(&b, rm, (size_t)rmn) != 0 || json_append_str(&b, rname) != 0 ||
			    hw_buf_append(&b, "},\"subject\":", 12) != 0 || json_append_str(&b, subj) != 0 ||
			    hw_buf_append(&b, ",\"body\":", 8) != 0 || json_append_str(&b, mbody) != 0) {
				goto enc_fail;
			}
			char mt[64];
			int mtn = snprintf(mt, sizeof(mt), ",\"isRead\":%s,\"created\":%" PRId64 "}", is_read ? "true" : "false",
			                   created);
			if (mtn <= 0 || hw_buf_append(&b, mt, (size_t)mtn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "POST") == 0) {
		if (sess.is_guest) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "guest_claim_required");
			resp_auth_error(resp, 403, 403, "claim_required", "GUEST_ACCOUNT_UNCLAIMED",
			                "Claim your Guest account to perform this action.");
			return 1;
		}
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "pm_send:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "pm_send_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing message payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		int64_t recipient_id = 0;
		(void)json_get_i64(body, "recipientId", &recipient_id);
		char subject[128] = "";
		char mbody[1024] = "";
		(void)json_get_str(body, "subject", subject, sizeof(subject));
		(void)json_get_str(body, "body", mbody, sizeof(mbody));
		ra_trim_ascii(subject);
		ra_trim_ascii(mbody);
		if (recipient_id <= 0 || recipient_id == sess.account_id || !subject[0] || !mbody[0]) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"recipientId, subject, and body required\"}\n");
			return 1;
		}
		if (ra_has_ctrl_chars(subject)) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid characters in subject\"}\n");
			return 1;
		}
		char rid_s[32], now_s[32];
		snprintf(rid_s, sizeof(rid_s), "%" PRId64, recipient_id);
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
		const char *chk_p[1] = {rid_s};
		hw_app_pg_result chk = {0};
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_accounts "
		            "WHERE account_id = $1::bigint AND COALESCE(enabled, TRUE) = TRUE LIMIT 1",
		            1, chk_p, &chk) != 0) {
			pg_result_free(&chk);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int r_exists = (chk.row_count == 1);
		pg_result_free(&chk);
		if (!r_exists) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"recipient not found\"}\n");
			return 1;
		}
		const char *params[5] = {aid_s, rid_s, subject, mbody, now_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "INSERT INTO roblox_private_messages (sender_id, recipient_id, subject, body, created_at) "
		            "VALUES ($1::bigint, $2::bigint, $3, $4, $5::bigint) RETURNING message_id",
		            5, params, &res) != 0 ||
		    res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int64_t mid = strtoll(res.rows[0].cols[0], NULL, 10);
		pg_result_free(&res);
		char out[96];
		snprintf(out, sizeof(out), "{\"id\":%" PRId64 ",\"ok\":true}\n", mid);
		hw_app_http_resp_set_json(resp, 201, out);
		return 1;
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// POST /roblox/messages/<id>/read & /archive
static int handle_pm_action(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t mid,
                            int archive) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pm_act:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "pm_action_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char mid_s[32], aid_s[32];
	snprintf(mid_s, sizeof(mid_s), "%" PRId64, mid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[2] = {mid_s, aid_s};
	const char *sql = archive ? "UPDATE roblox_private_messages SET archived_by_recipient = TRUE, is_read = TRUE "
	                            "WHERE message_id = $1::bigint AND recipient_id = $2::bigint RETURNING message_id"
	                          : "UPDATE roblox_private_messages SET is_read = TRUE "
	                            "WHERE message_id = $1::bigint AND recipient_id = $2::bigint RETURNING message_id";
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int ok = (res.row_count == 1);
	pg_result_free(&res);
	if (!ok) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"message not found\"}\n");
		return 1;
	}
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// ---- Wave-3: batch users, followers/following lists, notifications, group members/wall-delete, chat WS ----

// GET /roblox/account/users/search?keyword=...&limit=... (matches users.roblox.com/v1/users/search)
static int handle_users_search(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "usr_srch_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "users_search_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char kw[64] = "";
	if (!req->query ||
	    (!query_get_param(req->query, "keyword", kw, sizeof(kw)) && !query_get_param(req->query, "q", kw, sizeof(kw)))) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"keyword required\"}\n");
		return 1;
	}
	ra_trim_ascii(kw);
	if (strlen(kw) < 2 || ra_has_ctrl_chars(kw)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"keyword must be at least 2 characters\"}\n");
		return 1;
	}
	int64_t limit = 25;
	char lim_q[16] = "";
	if (query_get_param(req->query, "limit", lim_q, sizeof(lim_q))) {
		int64_t v = 0;
		if (parse_positive_i64(lim_q, &v)) {
			if (v > 100) v = 100;
			limit = v;
		}
	}

	char pattern[160];
	size_t pn = 0;
	pattern[pn++] = '%';
	for (size_t i = 0; kw[i] && pn + 3 < sizeof(pattern); i++) {
		if (kw[i] == '%' || kw[i] == '_' || kw[i] == '\\') pattern[pn++] = '\\';
		pattern[pn++] = kw[i];
	}
	pattern[pn++] = '%';
	pattern[pn] = '\0';

	char lim_s[16];
	snprintf(lim_s, sizeof(lim_s), "%" PRId64, limit);
	const char *params[2] = {pattern, lim_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT account_id, account_name, display_name, avatar_url, COALESCE(is_admin, FALSE)::text "
	            "FROM roblox_accounts "
	            "WHERE enabled = TRUE AND COALESCE(is_guest, FALSE) = FALSE "
	            "  AND (account_name ILIKE $1 ESCAPE '\\' OR display_name ILIKE $1 ESCAPE '\\') "
	            "ORDER BY account_id ASC LIMIT $2::int",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[", 57) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t uid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *uname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *dname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : uname;
		const char *avatar = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int is_admin = (res.rows[i].cols[4] && (res.rows[i].cols[4][0] == 't' || res.rows[i].cols[4][0] == '1'));
		char head[64];
		int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", uid);
		if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, uname) != 0 ||
		    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
		    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar) != 0) {
			goto enc_fail;
		}
		char tail[96];
		int tn = snprintf(tail, sizeof(tail), ",\"previousUsernames\":[],\"hasVerifiedBadge\":%s}",
		                  is_admin ? "true" : "false");
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// POST /roblox/account/users/by-usernames (matches users.roblox.com/v1/usernames/users)
static int handle_users_by_usernames(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "usr_name_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "users_by_usernames_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"usernames array required\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int exclude_banned = 0;
	(void)json_get_bool(body, "excludeBannedUsers", &exclude_banned);

	const char *p = json_find_value(body, "usernames");
	if (!p || *p != '[') {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"usernames array required\"}\n");
		return 1;
	}
	p++;
	char names[RA_MAX_PRESENCE_IDS][64];
	size_t name_count = 0;
	while (*p && *p != ']' && name_count < RA_MAX_PRESENCE_IDS) {
		while (*p && (*p == ' ' || *p == '\t' || *p == ',' || *p == '\r' || *p == '\n')) p++;
		if (*p == ']') break;
		if (*p != '"') break;
		p++;
		char tmp[64];
		size_t n = 0;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) p++;
			if (n + 1 < sizeof(tmp)) tmp[n++] = *p;
			p++;
		}
		if (*p != '"') break;
		p++;
		tmp[n] = '\0';
		ra_trim_ascii(tmp);
		if (!tmp[0] || ra_has_ctrl_chars(tmp)) continue;
		int dup = 0;
		for (size_t j = 0; j < name_count; j++) {
			if (strcasecmp(names[j], tmp) == 0) {
				dup = 1;
				break;
			}
		}
		if (!dup) snprintf(names[name_count++], sizeof(names[0]), "%s", tmp);
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < name_count; i++) {
		const char *params[1] = {names[i]};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT account_id, account_name, display_name, enabled, COALESCE(is_admin, FALSE)::text "
		            "FROM roblox_accounts WHERE LOWER(account_name) = LOWER($1) LIMIT 1",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 5) {
			int enabled = (res.rows[0].cols[3] && (res.rows[0].cols[3][0] == 't' || res.rows[0].cols[3][0] == '1'));
			if (exclude_banned && !enabled) {
				pg_result_free(&res);
				continue;
			}
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			int64_t uid = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
			const char *uname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
			const char *dname = (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : uname;
			int is_admin = (res.rows[0].cols[4] && (res.rows[0].cols[4][0] == 't' || res.rows[0].cols[4][0] == '1'));
			char mid[96];
			int mn = snprintf(mid, sizeof(mid), ",\"hasVerifiedBadge\":%s,\"id\":%" PRId64 ",\"name\":",
			                  is_admin ? "true" : "false", uid);
			if (hw_buf_append(&b, "{\"requestedUsername\":", 21) != 0 || json_append_str(&b, names[i]) != 0 ||
			    mn <= 0 || hw_buf_append(&b, mid, (size_t)mn) != 0 || json_append_str(&b, uname) != 0 ||
			    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
			    hw_buf_append(&b, "}", 1) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			emitted++;
		}
		pg_result_free(&res);
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
enc_fail:
	hw_buf_free(&b);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// POST /roblox/account/users/batch (body: {"userIds":[1,2,3]})
static int handle_users_batch(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "usr_btch_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "users_batch_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"userIds array required\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int exclude_banned = 0;
	(void)json_get_bool(body, "excludeBannedUsers", &exclude_banned);

	int64_t ids[RA_MAX_PRESENCE_IDS];
	size_t id_count = 0;
	const char *p = json_find_value(body, "userIds");
	if (!p || *p != '[') {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"userIds array required\"}\n");
		return 1;
	}
	p++;
	while (*p && *p != ']' && id_count < RA_MAX_PRESENCE_IDS) {
		while (*p && (*p == ' ' || *p == '\t' || *p == ',' || *p == '\r' || *p == '\n')) p++;
		if (*p == ']') break;
		errno = 0;
		char *eptr = NULL;
		long long v = strtoll(p, &eptr, 10);
		if (eptr == p || errno == ERANGE) break;
		if (v > 0) {
			int dup = 0;
			for (size_t j = 0; j < id_count; j++) {
				if (ids[j] == (int64_t)v) {
					dup = 1;
					break;
				}
			}
			if (!dup) ids[id_count++] = (int64_t)v;
		}
		p = eptr;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < id_count; i++) {
		char id_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, ids[i]);
		const char *params[1] = {id_s};
		hw_app_pg_result res = {0};
		if (pg_exec(st->pg,
		            "SELECT account_id, account_name, display_name, bio, avatar_url, created_at, enabled, "
		            "       COALESCE(is_admin, FALSE)::text "
		            "FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1",
		            1, params, &res) != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (res.row_count == 1 && res.rows[0].col_count >= 8) {
			int enabled = (res.rows[0].cols[6] && (res.rows[0].cols[6][0] == 't' || res.rows[0].cols[6][0] == '1'));
			if (exclude_banned && !enabled) {
				pg_result_free(&res);
				continue;
			}
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			const char *uname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
			const char *dname = (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : uname;
			const char *bio = res.rows[0].cols[3] ? res.rows[0].cols[3] : "";
			const char *avatar = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
			int64_t created = res.rows[0].cols[5] ? strtoll(res.rows[0].cols[5], NULL, 10) : 0;
			int is_admin = (res.rows[0].cols[7] && (res.rows[0].cols[7][0] == 't' || res.rows[0].cols[7][0] == '1'));
			char head[64];
			int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", ids[i]);
			if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, uname) != 0 ||
			    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
			    hw_buf_append(&b, ",\"bio\":", 7) != 0 || json_append_str(&b, bio) != 0 ||
			    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			char created_iso[32];
			ra_quick_format_iso(created, created_iso);
			char tail[224];
			int tn = snprintf(tail, sizeof(tail),
			                  ",\"created\":\"%s\",\"createdAt\":%" PRId64
			                  ",\"isBanned\":%s,\"isAdmin\":%s,\"hasVerifiedBadge\":%s}",
			                  created_iso, created, enabled ? "false" : "true", is_admin ? "true" : "false",
			                  is_admin ? "true" : "false");
			if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) {
				pg_result_free(&res);
				goto enc_fail;
			}
			emitted++;
		}
		pg_result_free(&res);
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
enc_fail:
	hw_buf_free(&b);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/social/followers/<id>/count & GET /roblox/social/following/<id>/count
static int handle_follow_count(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str,
                               int count_followers) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "flw_cng_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "follow_count_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char tid_s[32];
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
	const char *params[1] = {tid_s};
	const char *sql = count_followers ? "SELECT COUNT(*) FROM roblox_follows f "
	                                    "JOIN roblox_accounts a ON a.account_id = f.follower_id "
	                                    "WHERE f.followee_id = $1::bigint AND a.enabled = TRUE"
	                                  : "SELECT COUNT(*) FROM roblox_follows f "
	                                    "JOIN roblox_accounts a ON a.account_id = f.followee_id "
	                                    "WHERE f.follower_id = $1::bigint AND a.enabled = TRUE";
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int64_t count = (res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0])
	                    ? strtoll(res.rows[0].cols[0], NULL, 10)
	                    : 0;
	pg_result_free(&res);
	char out[64];
	snprintf(out, sizeof(out), "{\"count\":%" PRId64 "}\n", count);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET /roblox/social/followers/<id> & GET /roblox/social/following/<id>
static int handle_follow_list(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str,
                              int list_followers) {
	const char *ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "flw_lst_ip:%.110s", ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "follow_list_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t target_id = 0;
	if (!parse_positive_i64(id_str, &target_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
		return 1;
	}
	char tid_s[32];
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
	const char *params[1] = {tid_s};
	const char *sql = list_followers
	                      ? "SELECT a.account_id, a.account_name, a.display_name, a.avatar_url, f.created_at "
	                        "FROM roblox_follows f JOIN roblox_accounts a ON a.account_id = f.follower_id "
	                        "WHERE f.followee_id = $1::bigint AND a.enabled = TRUE "
	                        "ORDER BY f.created_at DESC LIMIT 100"
	                      : "SELECT a.account_id, a.account_name, a.display_name, a.avatar_url, f.created_at "
	                        "FROM roblox_follows f JOIN roblox_accounts a ON a.account_id = f.followee_id "
	                        "WHERE f.follower_id = $1::bigint AND a.enabled = TRUE "
	                        "ORDER BY f.created_at DESC LIMIT 100";
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t uid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *uname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *dname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : uname;
		const char *avatar = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int64_t since = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		char head[64];
		int hn = snprintf(head, sizeof(head), "{\"id\":%" PRId64 ",\"name\":", uid);
		if (hn <= 0 || hw_buf_append(&b, head, (size_t)hn) != 0 || json_append_str(&b, uname) != 0 ||
		    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
		    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar) != 0) {
			goto enc_fail;
		}
		char tail[48];
		int tn = snprintf(tail, sizeof(tail), ",\"createdAt\":%" PRId64 "}", since);
		if (tn <= 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// GET /roblox/social/notifications
static int handle_notifications_list(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT notification_id, kind, title, body, COALESCE(actor_id, 0), is_read, created_at "
	            "FROM roblox_notifications WHERE account_id = $1::bigint ORDER BY created_at DESC LIMIT 50",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		if (res.rows[i].col_count < 7) continue;
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
		emitted++;
		int64_t nid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *kind = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *title = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
		const char *nbody = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int64_t actor = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		int is_read = (res.rows[i].cols[5] && (res.rows[i].cols[5][0] == 't' || res.rows[i].cols[5][0] == '1')) ? 1 : 0;
		int64_t created = res.rows[i].cols[6] ? strtoll(res.rows[i].cols[6], NULL, 10) : 0;
		char nh[64];
		int nhn = snprintf(nh, sizeof(nh), "{\"id\":%" PRId64 ",\"kind\":", nid);
		if (nhn <= 0 || hw_buf_append(&b, nh, (size_t)nhn) != 0 || json_append_str(&b, kind) != 0 ||
		    hw_buf_append(&b, ",\"title\":", 9) != 0 || json_append_str(&b, title) != 0 ||
		    hw_buf_append(&b, ",\"body\":", 8) != 0 || json_append_str(&b, nbody) != 0) {
			goto enc_fail;
		}
		char nt[96];
		int ntn = snprintf(nt, sizeof(nt), ",\"actorId\":%" PRId64 ",\"isRead\":%s,\"createdAt\":%" PRId64 "}", actor,
		                   is_read ? "true" : "false", created);
		if (ntn <= 0 || hw_buf_append(&b, nt, (size_t)ntn) != 0) goto enc_fail;
	}
	if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	pg_result_free(&res);
	return 1;
enc_fail:
	hw_buf_free(&b);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
	return 1;
}

// POST /roblox/social/notifications/read-all
static int handle_notifications_read_all(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "ntf_ra:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "notifications_read_all_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_notifications SET is_read = TRUE "
	            "WHERE account_id = $1::bigint AND is_read = FALSE",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// POST /roblox/social/notifications/<id>/read
static int handle_notification_read(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                    const char *id_str) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "ntf_rd:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "notification_read_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t nid = 0;
	if (!parse_positive_i64(id_str, &nid)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid notification id\"}\n");
		return 1;
	}
	char nid_s[32], aid_s[32];
	snprintf(nid_s, sizeof(nid_s), "%" PRId64, nid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[2] = {nid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_notifications SET is_read = TRUE "
	            "WHERE notification_id = $1::bigint AND account_id = $2::bigint RETURNING notification_id",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int ok = (res.row_count == 1);
	pg_result_free(&res);
	if (!ok) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"notification not found\"}\n");
		return 1;
	}
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// Shared helper enforcing strict rank hierarchy: actor_rank > target_rank AND actor_rank > new_rank.
static int group_assign_member_role(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                    int64_t target_uid, int64_t role_id) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_ar:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_role_assign_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (target_uid <= 0 || role_id <= 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"userId and roleId required\"}\n");
		return 1;
	}

	int actor_rank = -1, is_owner = 0;
	int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
	if (grc < 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (grc == 1) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
		return 1;
	}
	if (!is_owner && actor_rank < 200) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
		return 1;
	}

	char gid_s[32], tid_s[32], rid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_uid);
	snprintf(rid_s, sizeof(rid_s), "%" PRId64, role_id);

	// Look up target member's current rank and owner status.
	const char *tparams[2] = {gid_s, tid_s};
	hw_app_pg_result tres = {0};
	if (pg_exec(st->pg,
	            "SELECT r.rank, (g.owner_id = $2::bigint)::int "
	            "FROM roblox_group_members m "
	            "JOIN roblox_groups g ON g.group_id = m.group_id "
	            "JOIN roblox_group_roles r ON r.role_id = m.role_id "
	            "WHERE m.group_id = $1::bigint AND m.account_id = $2::bigint LIMIT 1",
	            2, tparams, &tres) != 0) {
		pg_result_free(&tres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (tres.row_count != 1 || tres.rows[0].col_count < 2) {
		pg_result_free(&tres);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"member not found\"}\n");
		return 1;
	}
	int target_rank = tres.rows[0].cols[0] ? atoi(tres.rows[0].cols[0]) : 0;
	int target_is_owner = (tres.rows[0].cols[1] && atoi(tres.rows[0].cols[1]) != 0) ? 1 : 0;
	pg_result_free(&tres);

	if (target_is_owner || target_rank >= 255) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"cannot change owner role\"}\n");
		return 1;
	}
	if (actor_rank <= target_rank) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"actor rank must exceed target member rank\"}\n");
		return 1;
	}

	// Look up destination role's rank inside the same group.
	const char *rparams[2] = {gid_s, rid_s};
	hw_app_pg_result rres = {0};
	if (pg_exec(st->pg,
	            "SELECT rank FROM roblox_group_roles WHERE group_id = $1::bigint AND role_id = $2::bigint LIMIT 1", 2,
	            rparams, &rres) != 0) {
		pg_result_free(&rres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (rres.row_count != 1 || rres.rows[0].col_count < 1 || !rres.rows[0].cols[0]) {
		pg_result_free(&rres);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"role not found in this group\"}\n");
		return 1;
	}
	int new_rank = atoi(rres.rows[0].cols[0]);
	pg_result_free(&rres);

	if (new_rank >= 255 || actor_rank <= new_rank) {
		hw_app_http_resp_set_json(resp, 403, "{\"error\":\"actor rank must exceed destination role rank\"}\n");
		return 1;
	}

	const char *uparams[3] = {rid_s, gid_s, tid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_group_members SET role_id = $1::bigint "
	            "WHERE group_id = $2::bigint AND account_id = $3::bigint RETURNING account_id",
	            3, uparams, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int ok = (ures.row_count == 1);
	pg_result_free(&ures);
	if (!ok) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"member not found\"}\n");
		return 1;
	}
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

// PATCH / DELETE /roblox/groups/<id>/members/<userId>
static int handle_group_member_item(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                    int64_t target_uid) {
	if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing member role payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		int64_t role_id = 0;
		(void)json_get_i64(body, "roleId", &role_id);
		return group_assign_member_role(st, req, resp, gid, target_uid, role_id);
	}

	if (strcmp(req->method, "DELETE") == 0) {
		hw_roblox_account_session sess;
		if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
		char rl_key[64];
		snprintf(rl_key, sizeof(rl_key), "grp_ex:%" PRId64, sess.account_id);
		int retry_after = 0;
		if (ra_rl_check_burst(st, rl_key, &retry_after)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "group_exile_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		int actor_rank = -1, is_owner = 0;
		int grc = group_get_actor_rank(st, gid, sess.account_id, &actor_rank, &is_owner);
		if (grc < 0) {
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (grc == 1) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"group not found\"}\n");
			return 1;
		}
		if (!is_owner && actor_rank < 200) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"insufficient group permissions\"}\n");
			return 1;
		}

		char gid_s[32], tid_s[32];
		snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
		snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_uid);
		const char *tparams[2] = {gid_s, tid_s};
		hw_app_pg_result tres = {0};
		if (pg_exec(st->pg,
		            "SELECT r.rank, (g.owner_id = $2::bigint)::int "
		            "FROM roblox_group_members m "
		            "JOIN roblox_groups g ON g.group_id = m.group_id "
		            "JOIN roblox_group_roles r ON r.role_id = m.role_id "
		            "WHERE m.group_id = $1::bigint AND m.account_id = $2::bigint LIMIT 1",
		            2, tparams, &tres) != 0) {
			pg_result_free(&tres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (tres.row_count != 1 || tres.rows[0].col_count < 2) {
			pg_result_free(&tres);
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"member not found\"}\n");
			return 1;
		}
		int target_rank = tres.rows[0].cols[0] ? atoi(tres.rows[0].cols[0]) : 0;
		int target_is_owner = (tres.rows[0].cols[1] && atoi(tres.rows[0].cols[1]) != 0) ? 1 : 0;
		pg_result_free(&tres);

		if (target_is_owner || actor_rank <= target_rank) {
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"cannot exile member of equal or higher rank\"}\n");
			return 1;
		}

		hw_app_pg_result dres = {0};
		if (pg_exec(st->pg,
		            "DELETE FROM roblox_group_members WHERE group_id = $1::bigint AND account_id = $2::bigint "
		            "RETURNING account_id",
		            2, tparams, &dres) != 0) {
			pg_result_free(&dres);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		int ok = (dres.row_count == 1);
		pg_result_free(&dres);
		if (!ok) {
			hw_app_http_resp_set_json(resp, 404, "{\"error\":\"member not found\"}\n");
			return 1;
		}
		char out[96];
		snprintf(out, sizeof(out), "{\"ok\":true,\"exiledUserId\":%" PRId64 "}\n", target_uid);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// GET / PATCH /roblox/groups/<id>/members
static int handle_group_members(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid) {
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);

	if (strcmp(req->method, "GET") == 0) {
		const char *ip = req_client_ip(req);
		char ip_key[128];
		snprintf(ip_key, sizeof(ip_key), "grp_mbg_ip:%.110s", ip);
		int retry_after = 0;
		if (ra_rl_check_burst(st, ip_key, &retry_after)) {
			ra_audit(st, "denied", "denied", 0, NULL, ip, "group_members_get_rate_limited");
			resp_rate_limited(resp, retry_after, "rate_limited");
			return 1;
		}
		if (!group_exists_check(st, gid, resp)) return 1;
		char role_param[32] = "";
		int64_t filter_role_id = 0;
		if (query_get_param(req->query, "roleId", role_param, sizeof(role_param)) && role_param[0]) {
			if (!parse_positive_i64(role_param, &filter_role_id)) {
				hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid roleId filter\"}\n");
				return 1;
			}
		}
		hw_app_pg_result res = {0};
		int rc;
		if (filter_role_id > 0) {
			char rid_s[32];
			snprintf(rid_s, sizeof(rid_s), "%" PRId64, filter_role_id);
			const char *params[2] = {gid_s, rid_s};
			rc = pg_exec(
			    st->pg,
			    "SELECT m.account_id, a.account_name, a.display_name, a.avatar_url, r.role_id, r.name, r.rank, "
			    "       m.joined_at "
			    "FROM roblox_group_members m "
			    "JOIN roblox_accounts a ON a.account_id = m.account_id "
			    "JOIN roblox_group_roles r ON r.role_id = m.role_id "
			    "WHERE m.group_id = $1::bigint AND m.role_id = $2::bigint "
			    "ORDER BY r.rank DESC, m.joined_at ASC LIMIT 100",
			    2, params, &res);
		} else {
			const char *params[1] = {gid_s};
			rc = pg_exec(
			    st->pg,
			    "SELECT m.account_id, a.account_name, a.display_name, a.avatar_url, r.role_id, r.name, r.rank, "
			    "       m.joined_at "
			    "FROM roblox_group_members m "
			    "JOIN roblox_accounts a ON a.account_id = m.account_id "
			    "JOIN roblox_group_roles r ON r.role_id = m.role_id "
			    "WHERE m.group_id = $1::bigint ORDER BY r.rank DESC, m.joined_at ASC LIMIT 100",
			    1, params, &res);
		}
		if (rc != 0) {
			pg_result_free(&res);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		if (hw_buf_append(&b, "{\"data\":[", 9) != 0) goto enc_fail;
		size_t emitted = 0;
		for (size_t i = 0; i < res.row_count; i++) {
			if (res.rows[i].col_count < 8) continue;
			if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) goto enc_fail;
			emitted++;
			int64_t uid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			const char *uname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
			const char *dname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : uname;
			const char *avatar = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
			int64_t rid = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
			const char *rname = res.rows[i].cols[5] ? res.rows[i].cols[5] : "";
			int rank = res.rows[i].cols[6] ? atoi(res.rows[i].cols[6]) : 0;
			char uh[64];
			int uhn = snprintf(uh, sizeof(uh), "{\"user\":{\"userId\":%" PRId64 ",\"username\":", uid);
			if (uhn <= 0 || hw_buf_append(&b, uh, (size_t)uhn) != 0 || json_append_str(&b, uname) != 0 ||
			    hw_buf_append(&b, ",\"displayName\":", 15) != 0 || json_append_str(&b, dname) != 0 ||
			    hw_buf_append(&b, ",\"thumbnail\":", 13) != 0 || json_append_str(&b, avatar) != 0) {
				goto enc_fail;
			}
			char rh[64];
			int rhn = snprintf(rh, sizeof(rh), "},\"role\":{\"id\":%" PRId64 ",\"name\":", rid);
			if (rhn <= 0 || hw_buf_append(&b, rh, (size_t)rhn) != 0 || json_append_str(&b, rname) != 0) goto enc_fail;
			char rt[32];
			int rtn = snprintf(rt, sizeof(rt), ",\"rank\":%d}}", rank);
			if (rtn <= 0 || hw_buf_append(&b, rt, (size_t)rtn) != 0) goto enc_fail;
		}
		if (hw_buf_append(&b, "]}\n", 3) != 0) goto enc_fail;
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
		hw_buf_free(&b);
		pg_result_free(&res);
		return 1;
	enc_fail:
		hw_buf_free(&b);
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}

	if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
		if (!req->body || req->body_len == 0) {
			hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing member role payload\"}\n");
			return 1;
		}
		char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		int64_t target_uid = 0, role_id = 0;
		(void)json_get_i64(body, "userId", &target_uid);
		if (target_uid <= 0) (void)json_get_i64(body, "accountId", &target_uid);
		(void)json_get_i64(body, "roleId", &role_id);
		return group_assign_member_role(st, req, resp, gid, target_uid, role_id);
	}
	hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
	return 1;
}

// DELETE /roblox/groups/<id>/wall/<postId>
static int handle_group_wall_delete(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int64_t gid,
                                    int64_t post_id) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "grp_wd:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "group_wall_delete_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char gid_s[32], pid_s[32], aid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, post_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[3] = {pid_s, gid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(
	        st->pg,
	        "DELETE FROM roblox_group_wall w "
	        "WHERE w.post_id = $1::bigint AND w.group_id = $2::bigint "
	        "  AND (w.author_id = $3::bigint "
	        "       OR EXISTS (SELECT 1 FROM roblox_groups g WHERE g.group_id = $2::bigint AND g.owner_id = $3::bigint) "
	        "       OR EXISTS (SELECT 1 FROM roblox_group_members m JOIN roblox_group_roles r ON r.role_id = m.role_id "
	        "                  WHERE m.group_id = $2::bigint AND m.account_id = $3::bigint AND r.rank >= 200)) "
	        "RETURNING w.post_id",
	        3, params, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int ok = (res.row_count == 1);
	pg_result_free(&res);
	if (!ok) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"wall post not found or forbidden\"}\n");
		return 1;
	}
	resp->status = 204;
	resp->content_type[0] = '\0';
	resp->body_len = 0;
	return 1;
}

// POST / GET /roblox/chat/ws-ticket: mint a short-lived single-use WS ticket from the HttpOnly session cookie.
static int handle_chat_ws_ticket(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "ws_ticket:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "ws_ticket_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	uint8_t raw[RA_WS_TICKET_BYTES];
	if (hw_sys_random(raw, sizeof(raw)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char ticket[RA_WS_TICKET_BYTES * 2 + 1];
	hex_encode_lower(raw, sizeof(raw), ticket);
	ra_secure_zero(raw, sizeof(raw));

	int64_t now = ra_now_sec(st);
	int64_t exp = now + RA_WS_TICKET_TTL_SEC;

	pthread_mutex_lock(&st->chat_ws_mu);
	size_t slot = 0;
	int64_t oldest = INT64_MAX;
	for (size_t i = 0; i < RA_MAX_WS_TICKETS; i++) {
		if (!st->ws_tickets[i].ticket[0] || st->ws_tickets[i].expires_at <= now) {
			slot = i;
			break;
		}
		if (st->ws_tickets[i].expires_at < oldest) {
			oldest = st->ws_tickets[i].expires_at;
			slot = i;
		}
	}
	snprintf(st->ws_tickets[slot].ticket, sizeof(st->ws_tickets[slot].ticket), "%s", ticket);
	st->ws_tickets[slot].account_id = sess.account_id;
	st->ws_tickets[slot].expires_at = exp;
	pthread_mutex_unlock(&st->chat_ws_mu);

	char out[256];
	snprintf(out, sizeof(out), "{\"ticket\":\"%s\",\"expiresIn\":%d,\"wsUrl\":\"/roblox/chat/ws?ticket=%s\"}\n", ticket,
	         RA_WS_TICKET_TTL_SEC, ticket);
	ra_secure_zero(ticket, sizeof(ticket));
	hw_app_http_resp_set_json(resp, 200, out);
	ra_secure_zero(out, sizeof(out));
	return 1;
}

static int64_t ra_consume_ws_ticket(ra_state *st, const char *ticket) {
	if (!st || !ticket || !ticket[0]) return 0;
	int64_t now = ra_now_sec(st);
	int64_t found = 0;
	pthread_mutex_lock(&st->chat_ws_mu);
	for (size_t i = 0; i < RA_MAX_WS_TICKETS; i++) {
		if (st->ws_tickets[i].ticket[0] && st->ws_tickets[i].expires_at > now &&
		    ra_quick_const_eq(st->ws_tickets[i].ticket, ticket)) {
			found = st->ws_tickets[i].account_id;
			ra_secure_zero(&st->ws_tickets[i], sizeof(st->ws_tickets[i]));
		}
	}
	pthread_mutex_unlock(&st->chat_ws_mu);
	return found;
}

// WebSocket live push handler for /roblox/chat/ws (auth via ?ticket=<ws-ticket>, ?token=<sid>, or Bearer header).
static int ra_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	ra_state *st = state;
	if (!st || !conn || !frame || !conn->path) return 0;
	if (strncmp(conn->path, "/roblox/chat", 12) != 0) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		int64_t account_id = 0;
		char ticket[RA_WS_TICKET_BYTES * 2 + 16] = "";
		if (conn->query && query_get_param(conn->query, "ticket", ticket, sizeof(ticket)) && ticket[0]) {
			account_id = ra_consume_ws_ticket(st, ticket);
			ra_secure_zero(ticket, sizeof(ticket));
		}
		if (account_id <= 0) {
			char tok[128] = "";
			if (conn->bearer_token && conn->bearer_token[0]) {
				snprintf(tok, sizeof(tok), "%s", conn->bearer_token);
			} else if (conn->query) {
				(void)query_get_param(conn->query, "token", tok, sizeof(tok));
			}
			if (tok[0]) {
				char token_hash[65];
				sha256_hex(tok, strlen(tok), token_hash);
				ra_secure_zero(tok, sizeof(tok));

				char now_s[32];
				snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
				const char *params[2] = {token_hash, now_s};
				hw_app_pg_result res = {0};
				if (pg_exec(st->pg,
				            "SELECT s.account_id FROM roblox_sessions s "
				            "LEFT JOIN roblox_accounts a ON a.account_id = s.account_id "
				            "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > $2::bigint "
				            "  AND COALESCE(a.enabled, TRUE) = TRUE LIMIT 1",
				            2, params, &res) == 0 &&
				    res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
					account_id = strtoll(res.rows[0].cols[0], NULL, 10);
				}
				ra_secure_zero(token_hash, sizeof(token_hash));
				pg_result_free(&res);
			}
		}
		if (account_id <= 0) {
			if (conn->close) conn->close(conn, 4401, "unauthorized");
			return 1;
		}

		int64_t conv_filter = 0;
		char cid_q[32] = "";
		if (conn->query && query_get_param(conn->query, "conversationId", cid_q, sizeof(cid_q)) && cid_q[0]) {
			if (!parse_positive_i64(cid_q, &conv_filter)) {
				if (conn->close) conn->close(conn, 4400, "invalid conversationId");
				return 1;
			}
		}

		int placed = 0;
		pthread_mutex_lock(&st->chat_ws_mu);
		for (size_t i = 0; i < RA_MAX_CHAT_WS; i++) {
			if (!st->chat_ws[i].conn) {
				st->chat_ws[i].conn = conn;
				st->chat_ws[i].account_id = account_id;
				st->chat_ws[i].conversation_id = conv_filter;
				placed = 1;
				break;
			}
		}
		pthread_mutex_unlock(&st->chat_ws_mu);
		if (!placed) {
			if (conn->close) conn->close(conn, 1013, "chat ws capacity reached");
			return 1;
		}
		static const char k_ready[] = "{\"type\":\"ready\"}";
		if (conn->send) (void)conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)k_ready, sizeof(k_ready) - 1);
		return 1;
	}

	if (frame->opcode == HW_APP_WS_CLOSE) {
		pthread_mutex_lock(&st->chat_ws_mu);
		for (size_t i = 0; i < RA_MAX_CHAT_WS; i++) {
			if (st->chat_ws[i].conn == conn) {
				memset(&st->chat_ws[i], 0, sizeof(st->chat_ws[i]));
				break;
			}
		}
		pthread_mutex_unlock(&st->chat_ws_mu);
		return 1;
	}

	if (frame->opcode == HW_APP_WS_PING && conn->send) {
		(void)conn->send(conn, HW_APP_WS_PONG, frame->data, frame->len);
		return 1;
	}
	return 1;
}

// ---- Module lifecycle & HTTP dispatch ---------------------------------------------------------

static void parse_arg_options(ra_state *st, const char *arg) {
	if (!arg || !arg[0]) return;
	// If arg has no '=' it is a direct cookie_path.
	if (!strchr(arg, '=')) {
		snprintf(st->cookie_path, sizeof(st->cookie_path), "%s", arg);
		return;
	}
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		if (!eq) break;
		const char *val = eq + 1;
		const char *end = val;
		while (*end && *end != ' ' && *end != '\t' && *end != ';') end++;
		size_t klen = (size_t)(eq - p);
		size_t vlen = (size_t)(end - val);
		if (klen == 11 && strncmp(p, "cookie_path", 11) == 0 && vlen < sizeof(st->cookie_path)) {
			memcpy(st->cookie_path, val, vlen);
			st->cookie_path[vlen] = '\0';
		} else if (klen == 11 && strncmp(p, "session_ttl", 11) == 0 && vlen > 0 && vlen < 16) {
			char tmp[16];
			memcpy(tmp, val, vlen);
			tmp[vlen] = '\0';
			int64_t v = 0;
			if (parse_positive_i64(tmp, &v) && v >= 60 && v <= 31536000) st->session_ttl_s = (int)v;
		}
		p = end;
	}
}

static int ra_load_or_init_pepper(ra_state *st, char *err, size_t err_cap) {
	const char *env_pepper = getenv("ROBLOX_ACCOUNTS_PEPPER");
	if (env_pepper && env_pepper[0]) {
		hw_sha256(env_pepper, strlen(env_pepper), st->cred_pepper);
		return 0;
	}
	const char *env_eg = getenv("ESTROGEN_FIREWALL_SECRET");
	if (env_eg && strlen(env_eg) >= 16) {
		static const char k_label[] = "roblox-accounts-cred-pepper-v1";
		hw_hmac_sha256((const uint8_t *)env_eg, strlen(env_eg), k_label, sizeof(k_label) - 1, st->cred_pepper);
		return 0;
	}

	uint8_t rnd[HW_SHA256_LEN];
	if (hw_sys_random(rnd, sizeof(rnd)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "CSPRNG failed initializing credential pepper");
		return -1;
	}
	char rnd_hex[HW_SHA256_LEN * 2 + 1];
	hex_encode_lower(rnd, sizeof(rnd), rnd_hex);
	ra_secure_zero(rnd, sizeof(rnd));

	const char *iparams[2] = {"cred_pepper", rnd_hex};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, "INSERT INTO roblox_accounts_meta (key, val) VALUES ($1, $2) ON CONFLICT (key) DO NOTHING", 2,
	            iparams, &res) != 0) {
		ra_secure_zero(rnd_hex, sizeof(rnd_hex));
		if (err && err_cap) snprintf(err, err_cap, "failed to store credential pepper: %s", res.err);
		pg_result_free(&res);
		return -1;
	}
	pg_result_free(&res);
	ra_secure_zero(rnd_hex, sizeof(rnd_hex));

	const char *qparams[1] = {"cred_pepper"};
	if (pg_exec(st->pg, "SELECT val FROM roblox_accounts_meta WHERE key = $1 LIMIT 1", 1, qparams, &res) != 0 ||
	    res.row_count != 1 || res.rows[0].col_count < 1 || !res.rows[0].cols[0] ||
	    hex_decode(res.rows[0].cols[0], strlen(res.rows[0].cols[0]), st->cred_pepper, sizeof(st->cred_pepper)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "failed to load credential pepper from postgres");
		pg_result_free(&res);
		return -1;
	}
	pg_result_free(&res);
	return 0;
}

static void *ra_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	if (!host || !host->pg || !host->pg->ops || !host->pg->ops->exec_params) {
		if (err && err_cap) snprintf(err, err_cap, "roblox_accounts requires a configured Postgres pool (host->pg)");
		return NULL;
	}

	ra_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->cookie_mu, NULL);
	pthread_mutex_init(&st->rl_mu, NULL);
	pthread_mutex_init(&st->chat_ws_mu, NULL);
	pthread_mutex_init(&st->quick_mu, NULL);
	pthread_mutex_init(&st->otp_mu, NULL);

	st->pg = host->pg;
	st->wall_sec = host->wall_sec;
	st->clock_ud = host->clock_ud;
	st->session_ttl_s = HW_ROBLOX_DEFAULT_SESSION_TTL;
	snprintf(st->cookie_path, sizeof(st->cookie_path), "%s", HW_ROBLOX_DEFAULT_COOKIE_PATH);

	const char *env_cookie = getenv("ROBLOX_COOKIE_PATH");
	if (env_cookie && env_cookie[0]) snprintf(st->cookie_path, sizeof(st->cookie_path), "%s", env_cookie);

	const char *env_ttl = getenv("ROBLOX_ACCOUNTS_SESSION_TTL");
	if (env_ttl && env_ttl[0]) {
		int64_t v = 0;
		if (parse_positive_i64(env_ttl, &v) && v >= 60 && v <= 31536000) st->session_ttl_s = (int)v;
	}

	parse_arg_options(st, host->arg);

	if (ra_db_migrate(st, err, err_cap) != 0) goto fail;
	ra_grant_starter_items_all_existing(st);
	if (ra_load_or_init_pepper(st, err, err_cap) != 0) goto fail;

	const char *bootstrap_cred = getenv("ROBLOX_ACCOUNTS_CREDENTIAL");
	if (bootstrap_cred && bootstrap_cred[0]) {
		if (ra_bootstrap_default_account(st, bootstrap_cred, err, err_cap) != 0) goto fail;
	}

	return st;

fail:
	ra_secure_zero(st->cred_pepper, sizeof(st->cred_pepper));
	ra_secure_zero(st->roblosecurity, sizeof(st->roblosecurity));
	pthread_mutex_destroy(&st->cookie_mu);
	pthread_mutex_destroy(&st->rl_mu);
	pthread_mutex_destroy(&st->chat_ws_mu);
	pthread_mutex_destroy(&st->quick_mu);
	pthread_mutex_destroy(&st->otp_mu);
	free(st);
	return NULL;
}

// ---- Account Security (email, TOTP, backup codes, passkeys, sessions) & Fracital SSO -----------

static int ra_base32_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	static const char k_b32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	if (!in || !out || out_cap == 0) return -1;
	size_t pos = 0;
	uint32_t buf = 0;
	int bits = 0;
	for (size_t i = 0; i < len; i++) {
		buf = (buf << 8) | in[i];
		bits += 8;
		while (bits >= 5) {
			if (pos + 1 >= out_cap) return -1;
			bits -= 5;
			out[pos++] = k_b32[(buf >> bits) & 0x1fu];
		}
	}
	if (bits > 0) {
		if (pos + 1 >= out_cap) return -1;
		out[pos++] = k_b32[(buf << (5 - bits)) & 0x1fu];
	}
	out[pos] = '\0';
	return (int)pos;
}

static int ra_base32_decode(const char *in, uint8_t *out, size_t out_cap) {
	if (!in || !out || out_cap == 0) return -1;
	size_t pos = 0;
	uint32_t buf = 0;
	int bits = 0;
	for (const char *p = in; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '=' || c == ' ' || c == '-' || c == '\t' || c == '\r' || c == '\n') continue;
		uint32_t val;
		if (c >= 'A' && c <= 'Z') {
			val = (uint32_t)(c - 'A');
		} else if (c >= 'a' && c <= 'z') {
			val = (uint32_t)(c - 'a');
		} else if (c >= '2' && c <= '7') {
			val = (uint32_t)(c - '2' + 26);
		} else {
			return -1;
		}
		buf = (buf << 5) | val;
		bits += 5;
		if (bits >= 8) {
			if (pos >= out_cap) return -1;
			bits -= 8;
			out[pos++] = (uint8_t)((buf >> bits) & 0xffu);
		}
	}
	return (int)pos;
}

static int ra_base64url_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	if (!in || !out || out_cap == 0) return -1;
	size_t pos = 0;
	for (size_t i = 0; i < len; i += 3) {
		uint32_t a = in[i];
		uint32_t b = (i + 1 < len) ? in[i + 1] : 0;
		uint32_t c = (i + 2 < len) ? in[i + 2] : 0;
		uint32_t v = (a << 16) | (b << 8) | c;
		if (pos + 2 >= out_cap) return -1;
		out[pos++] = k_b64[(v >> 18) & 0x3fu];
		out[pos++] = k_b64[(v >> 12) & 0x3fu];
		if (i + 1 < len) {
			if (pos + 1 >= out_cap) return -1;
			out[pos++] = k_b64[(v >> 6) & 0x3fu];
		}
		if (i + 2 < len) {
			if (pos + 1 >= out_cap) return -1;
			out[pos++] = k_b64[v & 0x3fu];
		}
	}
	out[pos] = '\0';
	return (int)pos;
}

static int ra_totp_compute(const uint8_t *secret, size_t secret_len, int64_t step, char out7[7]) {
#ifdef HW_HAVE_OPENSSL
	uint8_t msg[8];
	uint64_t counter = (uint64_t)step;
	for (int i = 7; i >= 0; i--) {
		msg[i] = (uint8_t)(counter & 0xffu);
		counter >>= 8;
	}
	uint8_t digest[20];
	unsigned int dlen = 0;
	if (!HMAC(EVP_sha1(), secret, (int)secret_len, msg, sizeof(msg), digest, &dlen) || dlen < 20) return -1;
	size_t off = (size_t)(digest[19] & 0x0fu);
	uint32_t bin = (((uint32_t)(digest[off] & 0x7fu)) << 24) | (((uint32_t)digest[off + 1]) << 16) |
	               (((uint32_t)digest[off + 2]) << 8) | ((uint32_t)digest[off + 3]);
	uint32_t code = bin % 1000000u;
	snprintf(out7, 7, "%06" PRIu32, code);
	ra_secure_zero(digest, sizeof(digest));
	return 0;
#else
	(void)secret;
	(void)secret_len;
	(void)step;
	(void)out7;
	return -1;
#endif
}

static int ra_totp_verify(const char *secret_b32, const char *code, int64_t now_sec) {
	if (!secret_b32 || !code || strlen(code) != 6) return 0;
	for (int i = 0; i < 6; i++) {
		if (!isdigit((unsigned char)code[i])) return 0;
	}
	uint8_t secret[64];
	int slen = ra_base32_decode(secret_b32, secret, sizeof(secret));
	if (slen < 10) {
		ra_secure_zero(secret, sizeof(secret));
		return 0;
	}
	int64_t cur_step = now_sec / 30;
	int matched = 0;
	for (int delta = -1; delta <= 1; delta++) {
		char expect[7];
		if (ra_totp_compute(secret, (size_t)slen, cur_step + delta, expect) == 0) {
			if (hw_ct_equal(expect, code, 6)) matched = 1;
		}
		ra_secure_zero(expect, sizeof(expect));
	}
	ra_secure_zero(secret, sizeof(secret));
	return matched;
}

static int ra_smtp_expect(int fd, int want_prefix) {
	char buf[512];
	size_t used = 0;
	for (;;) {
		if (used >= sizeof(buf) - 1) return -1;
		ssize_t r = recv(fd, buf + used, sizeof(buf) - 1 - used, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		used += (size_t)r;
		buf[used] = '\0';
		// Wait until a complete line ending in LF where byte[3] is space (final line of SMTP reply).
		char *line = buf;
		for (;;) {
			char *nl = strchr(line, '\n');
			if (!nl) break;
			if (nl - line >= 4 && line[3] == ' ') {
				if (!isdigit((unsigned char)line[0]) || !isdigit((unsigned char)line[1]) ||
				    !isdigit((unsigned char)line[2])) {
					return -1;
				}
				int code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
				return (code / 100 == want_prefix) ? 0 : -1;
			}
			line = nl + 1;
		}
	}
}

static int ra_smtp_send_all(int fd, const char *s, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w = send(fd, s + off, len - off, 0);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return -1;
		off += (size_t)w;
	}
	return 0;
}

static int ra_smtp_cmd(int fd, const char *cmd, int want_prefix) {
	if (ra_smtp_send_all(fd, cmd, strlen(cmd)) != 0) return -1;
	return ra_smtp_expect(fd, want_prefix);
}

static const char *ra_mail_from_addr(void) {
	const char *env_from = getenv("ROBLOX_MAIL_FROM");
	if (env_from && ra_valid_email(env_from)) return env_from;
	return "accounts@roblox.int.eli.gift";
}

#ifdef HW_HAVE_OPENSSL
static int ra_dkim_b64(const unsigned char *in, size_t len, char *out, size_t out_cap) {
	if (!out || out_cap < 4) return -1;
	size_t need = 4 * ((len + 2) / 3) + 1;
	if (need > out_cap) return -1;
	int n = EVP_EncodeBlock((unsigned char *)out, in, (int)len);
	if (n < 0) return -1;
	out[n] = '\0';
	return n;
}

static int ra_dkim_build_sig_hdr(const char *from_hdr, const char *to_email, const char *subj, const char *date_hdr,
                                 const char *msgid_hdr, const char *body, size_t body_len, char *out, size_t out_cap) {
	const char *key_path = getenv("ROBLOX_DKIM_KEY_PATH");
	if (!key_path || !key_path[0]) key_path = "/etc/holywisp/roblox-dkim.pem";
	FILE *kf = fopen(key_path, "r");
	if (!kf) return 0; // Optional: skip DKIM when key file is absent.
	EVP_PKEY *pkey = PEM_read_PrivateKey(kf, NULL, NULL, NULL);
	fclose(kf);
	if (!pkey) return 0;

	unsigned char body_hash[32];
	unsigned int bh_len = 0;
	int ok = EVP_Digest(body, body_len, body_hash, &bh_len, EVP_sha256(), NULL) == 1 && bh_len == 32;
	char bh_b64[64];
	if (ok) ok = ra_dkim_b64(body_hash, 32, bh_b64, sizeof(bh_b64)) > 0;

	char dkim_prefix[512];
	int pn = 0;
	if (ok) {
		pn = snprintf(dkim_prefix, sizeof(dkim_prefix),
		              "v=1; a=rsa-sha256; c=relaxed/relaxed; d=roblox.int.eli.gift; s=rbx2fa; "
		              "h=from:to:subject:date:message-id:mime-version:content-type; bh=%s; b=",
		              bh_b64);
		ok = (pn > 0 && (size_t)pn < sizeof(dkim_prefix));
	}

	char canonical[2048];
	int cn = 0;
	if (ok) {
		cn = snprintf(canonical, sizeof(canonical),
		              "from:%s\r\n"
		              "to:%s\r\n"
		              "subject:%s\r\n"
		              "date:%s\r\n"
		              "message-id:%s\r\n"
		              "mime-version:1.0\r\n"
		              "content-type:text/plain; charset=UTF-8\r\n"
		              "dkim-signature:%s",
		              from_hdr, to_email, subj, date_hdr, msgid_hdr, dkim_prefix);
		ok = (cn > 0 && (size_t)cn < sizeof(canonical));
	}

	unsigned char sig[512];
	size_t sig_len = sizeof(sig);
	if (ok) {
		EVP_MD_CTX *mctx = EVP_MD_CTX_new();
		if (!mctx) {
			ok = 0;
		} else {
			if (EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, pkey) != 1 ||
			    EVP_DigestSignUpdate(mctx, canonical, (size_t)cn) != 1 ||
			    EVP_DigestSignFinal(mctx, sig, &sig_len) != 1) {
				ok = 0;
			}
			EVP_MD_CTX_free(mctx);
		}
	}
	EVP_PKEY_free(pkey);

	char sig_b64[768];
	if (ok) ok = ra_dkim_b64(sig, sig_len, sig_b64, sizeof(sig_b64)) > 0;
	if (!ok) return 0;

	int n = snprintf(out, out_cap, "DKIM-Signature: %s%s\r\n", dkim_prefix, sig_b64);
	return (n > 0 && (size_t)n < out_cap) ? 1 : 0;
}
#endif

static int ra_send_email_smtp_loopback(int port, const char *env_from, const char *to_email, const char *msg,
                                       size_t msg_len) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct timeval tv = {.tv_sec = 8, .tv_usec = 0};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return -1;
	}
	int ok = 0;
	char cmd[512];
	if (ra_smtp_expect(fd, 2) == 0 && ra_smtp_cmd(fd, "EHLO edge.fracit.al\r\n", 2) == 0) {
		int mf = snprintf(cmd, sizeof(cmd), "MAIL FROM:<%s>\r\n", env_from);
		if (mf > 0 && (size_t)mf < sizeof(cmd) && ra_smtp_cmd(fd, cmd, 2) == 0) {
			int n = snprintf(cmd, sizeof(cmd), "RCPT TO:<%s>\r\n", to_email);
			if (n > 0 && (size_t)n < sizeof(cmd) && ra_smtp_cmd(fd, cmd, 2) == 0 &&
			    ra_smtp_cmd(fd, "DATA\r\n", 3) == 0 && ra_smtp_send_all(fd, msg, msg_len) == 0 &&
			    ra_smtp_cmd(fd, "\r\n.\r\n", 2) == 0) {
				ok = 1;
			}
		}
		(void)ra_smtp_send_all(fd, "QUIT\r\n", 6);
	}
	close(fd);
	return ok ? 0 : -1;
}

typedef struct ra_smtp_upload_ctx {
	const char *data;
	size_t len;
	size_t off;
} ra_smtp_upload_ctx;

static size_t ra_smtp_read_cb(char *dst, size_t size, size_t nmemb, void *ud) {
	ra_smtp_upload_ctx *ctx = ud;
	if (!ctx || !ctx->data) return 0;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t max_bytes = size * nmemb;
	size_t rem = ctx->len - ctx->off;
	if (rem == 0 || max_bytes == 0) return 0;
	size_t take = (rem < max_bytes) ? rem : max_bytes;
	memcpy(dst, ctx->data + ctx->off, take);
	ctx->off += take;
	return take;
}

static int ra_send_email_curl_smtp_once(const char *url, int use_starttls, const char *smtp_user, const char *smtp_pass,
                                        const char *env_from, const char *to_email, const char *msg, size_t msg_len) {
	ra_curl_api c;
	if (ra_curl_load(&c) != 0) return -1;
	ra_curl_handle *eh = c.easy_init();
	if (!eh) {
		hw_sys_dlclose(c.dl);
		return -1;
	}
	char from_addr[256];
	char rcpt_addr[256];
	snprintf(from_addr, sizeof(from_addr), "<%s>", env_from);
	snprintf(rcpt_addr, sizeof(rcpt_addr), "<%s>", to_email);
	struct curl_slist *rcpts = c.slist_append(NULL, rcpt_addr);
	ra_smtp_upload_ctx uctx = {.data = msg, .len = msg_len, .off = 0};

	c.easy_setopt(eh, RA_CURLOPT_URL, url);
	if (use_starttls) {
		c.easy_setopt(eh, RA_CURLOPT_USE_SSL, RA_CURLUSESSL_ALL);
	}
	c.easy_setopt(eh, RA_CURLOPT_SSL_VERIFYPEER, 1L);
	c.easy_setopt(eh, RA_CURLOPT_SSL_VERIFYHOST, 2L);
	if (smtp_user && smtp_user[0]) {
		c.easy_setopt(eh, RA_CURLOPT_USERNAME, smtp_user);
	}
	if (smtp_pass && smtp_pass[0]) {
		c.easy_setopt(eh, RA_CURLOPT_PASSWORD, smtp_pass);
	}
	c.easy_setopt(eh, RA_CURLOPT_MAIL_FROM, from_addr);
	c.easy_setopt(eh, RA_CURLOPT_MAIL_RCPT, rcpts);
	c.easy_setopt(eh, RA_CURLOPT_READFUNCTION, ra_smtp_read_cb);
	c.easy_setopt(eh, RA_CURLOPT_READDATA, &uctx);
	c.easy_setopt(eh, RA_CURLOPT_UPLOAD, 1L);
	c.easy_setopt(eh, RA_CURLOPT_TIMEOUT, 12L);

	int crc = c.easy_perform(eh);
	if (rcpts) c.slist_free_all(rcpts);
	c.easy_cleanup(eh);
	hw_sys_dlclose(c.dl);
	return (crc == 0) ? 0 : -1;
}

static int ra_send_email_curl_smtp(const char *to_email, const char *msg, size_t msg_len) {
	const char *host = getenv("SMTP_HOST");
	const char *port_s = getenv("SMTP_PORT");
	const char *secure_s = getenv("SMTP_SECURE");
	const char *user = getenv("SMTP_USER");
	const char *pass = getenv("SMTP_PASS");
	const char *mail_from = getenv("MAIL_FROM");
	if (!host || !host[0]) return -1;
	int64_t port64 = 0;
	int port = (port_s && port_s[0] && parse_positive_i64(port_s, &port64) && port64 <= 65535) ? (int)port64 : 465;
	int is_smtps = (port == 465) || (secure_s && (strcasecmp(secure_s, "true") == 0 || strcmp(secure_s, "1") == 0));
	char url[320];
	int un = snprintf(url, sizeof(url), "%s://%s:%d", is_smtps ? "smtps" : "smtp", host, port);
	if (un <= 0 || (size_t)un >= sizeof(url)) return -1;

	// Prefer 2fa@roblox.int.eli.gift as envelope MAIL FROM; if the relay rejects a foreign sender, retry with
	// configured MAIL_FROM / SMTP_USER.
	if (ra_send_email_curl_smtp_once(url, !is_smtps, user, pass, "2fa@roblox.int.eli.gift", to_email, msg, msg_len) ==
	    0) {
		return 0;
	}
	const char *fallback_from = (mail_from && ra_valid_email(mail_from))
	                                ? mail_from
	                                : ((user && ra_valid_email(user)) ? user : NULL);
	if (fallback_from && strcmp(fallback_from, "2fa@roblox.int.eli.gift") != 0) {
		return ra_send_email_curl_smtp_once(url, !is_smtps, user, pass, fallback_from, to_email, msg, msg_len);
	}
	return -1;
}

static int ra_send_email_code(const char *to_email, const char *code, const char *purpose) {
	if (!ra_valid_email(to_email) || !code || strlen(code) != 6) return -1;
	const char *env_from = ra_mail_from_addr();
	const char *subj = (purpose && strcmp(purpose, "2fa") == 0) ? "Your Roblox sign-in verification code"
	                                                            : "Confirm your Roblox email address";
	char from_hdr[320];
	snprintf(from_hdr, sizeof(from_hdr), "Roblox Accounts <%s>", env_from);

	time_t now = time(NULL);
	struct tm gtm;
	gmtime_r(&now, &gtm);
	char date_hdr[80];
	strftime(date_hdr, sizeof(date_hdr), "%a, %d %b %Y %H:%M:%S +0000", &gtm);

	unsigned char rbytes[8] = {0};
	(void)hw_sys_random(rbytes, sizeof(rbytes));
	char msgid_hdr[128];
	snprintf(msgid_hdr, sizeof(msgid_hdr), "<%lld.%02x%02x%02x%02x%02x%02x%02x%02x@roblox.int.eli.gift>",
	         (long long)now, rbytes[0], rbytes[1], rbytes[2], rbytes[3], rbytes[4], rbytes[5], rbytes[6], rbytes[7]);

	char body[512];
	int bn = snprintf(body, sizeof(body),
	                  "Hi,\r\n\r\n"
	                  "Your verification code is: %s\r\n\r\n"
	                  "This code expires in 10 minutes. If you did not request it, you can ignore this message.\r\n\r\n"
	                  "- Roblox Accounts\r\n",
	                  code);
	if (bn <= 0 || (size_t)bn >= sizeof(body)) return -1;

	char dkim_hdr[1536];
	dkim_hdr[0] = '\0';
#ifdef HW_HAVE_OPENSSL
	(void)ra_dkim_build_sig_hdr(from_hdr, to_email, subj, date_hdr, msgid_hdr, body, (size_t)bn, dkim_hdr,
	                            sizeof(dkim_hdr));
#endif

	char msg[3072];
	int mn = snprintf(msg, sizeof(msg),
	                  "%s"
	                  "From: %s\r\n"
	                  "Reply-To: %s\r\n"
	                  "To: %s\r\n"
	                  "Subject: %s\r\n"
	                  "Date: %s\r\n"
	                  "Message-ID: %s\r\n"
	                  "MIME-Version: 1.0\r\n"
	                  "Content-Type: text/plain; charset=UTF-8\r\n"
	                  "\r\n"
	                  "%s",
	                  dkim_hdr, from_hdr, env_from, to_email, subj, date_hdr, msgid_hdr, body);
	if (mn <= 0 || (size_t)mn >= sizeof(msg)) return -1;

	// Primary: local Postfix outbound queue on 127.0.0.1:2587 (STARTTLS, queueing, retries, zero HTTP stall).
	int rc = ra_send_email_smtp_loopback(2587, env_from, to_email, msg, (size_t)mn);
	if (rc != 0) rc = ra_send_email_curl_smtp(to_email, msg, (size_t)mn);
	ra_secure_zero(body, sizeof(body));
	ra_secure_zero(msg, sizeof(msg));
	return rc;
}

static int ra_curl_fracital_req(const char *url, const char *bearer_tok, const char *json_post_body, hw_buf *out,
                                long *status_out) {
	ra_curl_api c;
	if (ra_curl_load(&c) != 0) return -1;
	ra_curl_handle *eh = c.easy_init();
	if (!eh) {
		hw_sys_dlclose(c.dl);
		return -1;
	}
	struct curl_slist *hdrs = NULL;
	hdrs = c.slist_append(hdrs, "Host: fracit.al");
	hdrs = c.slist_append(hdrs, "Accept: application/json");
	char auth_hdr[1024];
	if (bearer_tok && bearer_tok[0]) {
		int n = snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", bearer_tok);
		if (n > 0 && (size_t)n < sizeof(auth_hdr)) {
			hdrs = c.slist_append(hdrs, auth_hdr);
		}
	}
	if (json_post_body) {
		hdrs = c.slist_append(hdrs, "Content-Type: application/json");
		c.easy_setopt(eh, RA_CURLOPT_POST, 1L);
		c.easy_setopt(eh, RA_CURLOPT_POSTFIELDS, json_post_body);
		c.easy_setopt(eh, RA_CURLOPT_POSTFIELDSIZE, (long)strlen(json_post_body));
	}
	c.easy_setopt(eh, RA_CURLOPT_URL, url);
	c.easy_setopt(eh, RA_CURLOPT_HTTPHEADER, hdrs);
	c.easy_setopt(eh, RA_CURLOPT_WRITEFUNCTION, ra_curl_write_cb);
	c.easy_setopt(eh, RA_CURLOPT_WRITEDATA, out);
	c.easy_setopt(eh, RA_CURLOPT_FOLLOWLOCATION, 0L);
	c.easy_setopt(eh, RA_CURLOPT_TIMEOUT, 10L);
	// Hardcoded loopback target (127.0.0.1:443) with explicit Host: fracit.al header.
	c.easy_setopt(eh, RA_CURLOPT_SSL_VERIFYPEER, 0L);
	c.easy_setopt(eh, RA_CURLOPT_SSL_VERIFYHOST, 0L);

	int rc = c.easy_perform(eh);
	long status = 0;
	if (rc == 0) c.easy_getinfo(eh, RA_CURLINFO_RESPONSE_CODE, &status);
	if (status_out) *status_out = status;

	ra_secure_zero(auth_hdr, sizeof(auth_hdr));
	c.slist_free_all(hdrs);
	c.easy_cleanup(eh);
	hw_sys_dlclose(c.dl);
	return rc == 0 ? 0 : -1;
}

static void ra_award_signup_tix(ra_state *st, int64_t account_id, int64_t amount) {
	if (!st || !st->pg || account_id <= 0 || amount <= 0) return;
	hw_app_pg_result chk = {0};
	if (pg_exec(st->pg, "SELECT to_regclass('public.roblox_tix_wallets')::text", 0, NULL, &chk) != 0) {
		pg_result_free(&chk);
		return;
	}
	int exists = (chk.row_count > 0 && chk.rows[0].cols[0] && chk.rows[0].cols[0][0]);
	pg_result_free(&chk);
	if (!exists) return;

	char aid_s[32], amt_s[32], idem_s[96];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
	snprintf(amt_s, sizeof(amt_s), "%" PRId64, amount);
	snprintf(idem_s, sizeof(idem_s), "fracital_signup:%" PRId64, account_id);

	const char *p1[1] = {aid_s};
	hw_app_pg_result r = {0};
	if (pg_exec(
	        st->pg,
	        "INSERT INTO roblox_tix_wallets (account_id, tix_units) VALUES ($1::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	        1, p1, &r) != 0) {
		pg_result_free(&r);
		return;
	}
	pg_result_free(&r);

	const char *p_idem[1] = {idem_s};
	if (pg_exec(st->pg, "SELECT 1 FROM roblox_tix_ledger WHERE idempotency_key = $1", 1, p_idem, &r) != 0) {
		pg_result_free(&r);
		return;
	}
	int already = (r.row_count > 0);
	pg_result_free(&r);
	if (already) return;

	const char *p_upd[2] = {amt_s, aid_s};
	if (pg_exec(st->pg,
	            "UPDATE roblox_tix_wallets SET tix_units = tix_units + $1::bigint, updated_at = NOW() "
	            "WHERE account_id = $2::bigint RETURNING tix_units::text",
	            2, p_upd, &r) != 0 ||
	    r.row_count == 0 || !r.rows[0].cols[0]) {
		pg_result_free(&r);
		return;
	}
	char bal_s[32];
	snprintf(bal_s, sizeof(bal_s), "%s", r.rows[0].cols[0]);
	pg_result_free(&r);

	const char *p_led[4] = {aid_s, amt_s, bal_s, idem_s};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_tix_ledger "
	            "(account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	            "VALUES ($1::bigint, 'admin_grant', $2::bigint, $3::bigint, $4) "
	            "ON CONFLICT (idempotency_key) DO NOTHING",
	            4, p_led, &r) != 0) {
		pg_result_free(&r);
		return;
	}
	pg_result_free(&r);
}

static void sanitize_fracital_username(const char *raw, const char *fuid, char out[64]) {
	size_t n = 0;
	if (raw && raw[0]) {
		for (const char *p = raw; *p && n < 16; p++) {
			unsigned char c = (unsigned char)*p;
			if (isalnum(c)) out[n++] = (char)c;
		}
	}
	if (n < 3) {
		size_t fn = strlen(fuid ? fuid : "user");
		if (fn > 8) fn = 8;
		n = (size_t)snprintf(out, 64, "fc_");
		for (size_t i = 0; i < fn && n < 18; i++) {
			unsigned char c = (unsigned char)fuid[i];
			if (isalnum(c)) out[n++] = (char)c;
		}
	}
	if (n < 3) {
		snprintf(out, 64, "fcuser");
		return;
	}
	out[n] = '\0';
}

static int handle_fracital_sso(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *client_ip = req_client_ip(req);
	char ip_key[128];
	snprintf(ip_key, sizeof(ip_key), "fc_sso_ip:%.110s", client_ip);
	int retry_after = 0;
	if (ra_rl_check_burst(st, ip_key, &retry_after)) {
		ra_audit(st, "denied", "denied", 0, NULL, client_ip, "fracital_sso_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing request body\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	if (!body) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char code[512] = "";
	char code_verifier[256] = "";
	char redirect_uri[512] = "";
	char client_id[68] = "";
	char token[1024] = "";
	(void)json_get_str(body, "code", code, sizeof(code));
	if (json_get_str(body, "codeVerifier", code_verifier, sizeof(code_verifier)) != 0) {
		(void)json_get_str(body, "code_verifier", code_verifier, sizeof(code_verifier));
	}
	if (json_get_str(body, "redirectUri", redirect_uri, sizeof(redirect_uri)) != 0) {
		(void)json_get_str(body, "redirect_uri", redirect_uri, sizeof(redirect_uri));
	}
	if (json_get_str(body, "clientId", client_id, sizeof(client_id)) != 0) {
		(void)json_get_str(body, "client_id", client_id, sizeof(client_id));
	}
	if (!client_id[0]) {
		snprintf(client_id, sizeof(client_id), "%s", RA_FRACITAL_CLIENT_ID);
	}
	(void)json_get_str(body, "token", token, sizeof(token));
	ra_secure_zero(body, req->body_len);
	free(body);

	if (strcmp(client_id, RA_FRACITAL_CLIENT_ID) != 0) {
		ra_secure_zero(code, sizeof(code));
		ra_secure_zero(code_verifier, sizeof(code_verifier));
		ra_secure_zero(token, sizeof(token));
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid client_id\"}\n");
		return 1;
	}

	hw_buf resp_buf;
	hw_buf_init(&resp_buf);
	long status = 0;
	int rc = -1;

	if (code[0]) {
		hw_buf pbuf;
		hw_buf_init(&pbuf);
		int ok = (hw_buf_append(&pbuf, "{\"grant_type\":\"authorization_code\",\"client_id\":", 47) == 0 &&
		          json_append_str(&pbuf, client_id) == 0 && hw_buf_append(&pbuf, ",\"code\":", 8) == 0 &&
		          json_append_str(&pbuf, code) == 0 && hw_buf_append(&pbuf, ",\"code_verifier\":", 17) == 0 &&
		          json_append_str(&pbuf, code_verifier) == 0 && hw_buf_append(&pbuf, ",\"redirect_uri\":", 16) == 0 &&
		          json_append_str(&pbuf, redirect_uri) == 0 && hw_buf_append(&pbuf, "}", 1) == 0 &&
		          hw_buf_append_u8(&pbuf, 0) == 0);
		if (ok) {
			rc = ra_curl_fracital_req("https://127.0.0.1:443/api/auth/browser/token", NULL,
			                          (const char *)hw_buf_head(&pbuf), &resp_buf, &status);
		}
		if (pbuf.data) ra_secure_zero(pbuf.data, pbuf.cap);
		hw_buf_free(&pbuf);
	} else if (token[0]) {
		rc = ra_curl_fracital_req("https://127.0.0.1:443/api/auth/me", token, NULL, &resp_buf, &status);
	} else {
		ra_secure_zero(code, sizeof(code));
		ra_secure_zero(code_verifier, sizeof(code_verifier));
		ra_secure_zero(token, sizeof(token));
		hw_buf_free(&resp_buf);
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing code or token\"}\n");
		return 1;
	}
	ra_secure_zero(code, sizeof(code));
	ra_secure_zero(code_verifier, sizeof(code_verifier));
	ra_secure_zero(token, sizeof(token));

	if (rc != 0 || status < 200 || status >= 300 || hw_buf_append_u8(&resp_buf, 0) != 0) {
		char det[64];
		snprintf(det, sizeof(det), "upstream_verify_failed_rc_%d_http_%ld", rc, status);
		if (resp_buf.data) ra_secure_zero(resp_buf.data, resp_buf.cap);
		hw_buf_free(&resp_buf);
		ra_audit(st, "fracital_sso", "denied", 0, NULL, client_ip, det);
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"Fracital authentication failed\"}\n");
		return 1;
	}

	const char *ubody = (const char *)hw_buf_head(&resp_buf);
	char fracital_uid[128] = "";
	char discord_uid[128] = "";
	char email[256] = "";
	char display_name[64] = "";
	char raw_username[64] = "";

	if (json_get_str(ubody, "id", fracital_uid, sizeof(fracital_uid)) != 0 &&
	    json_get_str(ubody, "userId", fracital_uid, sizeof(fracital_uid)) != 0) {
		int64_t fid_num = 0;
		if ((json_get_i64(ubody, "id", &fid_num) == 0 || json_get_i64(ubody, "userId", &fid_num) == 0) &&
		    fid_num > 0) {
			snprintf(fracital_uid, sizeof(fracital_uid), "%" PRId64, fid_num);
		}
	}
	(void)json_get_str(ubody, "discordId", discord_uid, sizeof(discord_uid));
	if (!discord_uid[0]) (void)json_get_str(ubody, "discord_id", discord_uid, sizeof(discord_uid));
	(void)json_get_str(ubody, "email", email, sizeof(email));
	if (json_get_str(ubody, "displayName", display_name, sizeof(display_name)) != 0) {
		(void)json_get_str(ubody, "name", display_name, sizeof(display_name));
	}
	if (json_get_str(ubody, "username", raw_username, sizeof(raw_username)) != 0) {
		snprintf(raw_username, sizeof(raw_username), "%s", display_name);
	}
	if (resp_buf.data) ra_secure_zero(resp_buf.data, resp_buf.cap);
	hw_buf_free(&resp_buf);

	if (!fracital_uid[0]) {
		ra_audit(st, "fracital_sso", "denied", 0, NULL, req_client_ip(req), "missing_fracital_user_id");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"Invalid Fracital user profile\"}\n");
		return 1;
	}

	// Look up existing account by fracital_user_id.
	int64_t account_id = 0;
	int is_admin = 0;
	int created = 0;
	hw_roblox_profile prof;
	memset(&prof, 0, sizeof(prof));

	const char *email_p = (email[0] && ra_valid_email(email)) ? email : NULL;
	const char *disc_p = discord_uid[0] ? discord_uid : NULL;

	const char *p_find[1] = {fracital_uid};
	hw_app_pg_result fres = {0};
	if (pg_exec(st->pg,
	            "SELECT account_id::text, account_name, display_name, avatar_url, is_admin::text, enabled::text "
	            "FROM roblox_accounts WHERE fracital_user_id = $1 LIMIT 1",
	            1, p_find, &fres) != 0) {
		pg_result_free(&fres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	if (fres.row_count > 0 && fres.rows[0].col_count >= 6 && fres.rows[0].cols[0]) {
		account_id = strtoll(fres.rows[0].cols[0], NULL, 10);
		prof.user_id = account_id;
		snprintf(prof.username, sizeof(prof.username), "%s", fres.rows[0].cols[1] ? fres.rows[0].cols[1] : "");
		snprintf(prof.display_name, sizeof(prof.display_name), "%s",
		         (fres.rows[0].cols[2] && fres.rows[0].cols[2][0]) ? fres.rows[0].cols[2] : prof.username);
		snprintf(prof.avatar_url, sizeof(prof.avatar_url), "%s", fres.rows[0].cols[3] ? fres.rows[0].cols[3] : "");
		is_admin = (fres.rows[0].cols[4] && (fres.rows[0].cols[4][0] == 't' || fres.rows[0].cols[4][0] == '1'));
		int enabled = (fres.rows[0].cols[5] && (fres.rows[0].cols[5][0] == 't' || fres.rows[0].cols[5][0] == '1'));
		pg_result_free(&fres);
		if (!enabled) {
			ra_audit(st, "fracital_sso", "denied", account_id, NULL, req_client_ip(req), "account_disabled");
			hw_app_http_resp_set_json(resp, 403, "{\"error\":\"account disabled\"}\n");
			return 1;
		}
		// Refresh optional email/discord metadata if missing.
		if (email_p || disc_p) {
			char aid_s[32];
			snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
			const char *p_upd[3] = {email_p, disc_p, aid_s};
			hw_app_pg_result ures = {0};
			(void)pg_exec(st->pg,
			              "UPDATE roblox_accounts SET "
			              "email = COALESCE(NULLIF(email, ''), $1), "
			              "discord_user_id = COALESCE(NULLIF(discord_user_id, ''), $2) "
			              "WHERE account_id = $3::bigint",
			              3, p_upd, &ures);
			pg_result_free(&ures);
		}
	} else {
		pg_result_free(&fres);

		// If the caller already holds an authenticated (non-guest) session, link Fracital onto it.
		hw_roblox_account_session cur_sess;
		char serr[128] = "";
		if (hw_roblox_accounts_lookup_session(req, st->pg, &cur_sess, serr, sizeof(serr)) == 1 && !cur_sess.is_guest &&
		    cur_sess.account_id > 0) {
			account_id = cur_sess.account_id;
			is_admin = cur_sess.is_admin;
			prof.user_id = account_id;
			snprintf(prof.username, sizeof(prof.username), "%s", cur_sess.username);
			snprintf(prof.display_name, sizeof(prof.display_name), "%s",
			         cur_sess.display_name[0] ? cur_sess.display_name : cur_sess.username);
			snprintf(prof.avatar_url, sizeof(prof.avatar_url), "%s", cur_sess.thumbnail);
			char aid_s[32], now_s[32];
			snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
			snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
			const char *lp[5] = {fracital_uid, email_p, disc_p, now_s, aid_s};
			hw_app_pg_result lres = {0};
			(void)pg_exec(st->pg,
			              "UPDATE roblox_accounts SET "
			              "fracital_user_id = $1, "
			              "email = COALESCE(NULLIF(email, ''), $2), "
			              "discord_user_id = COALESCE(NULLIF(discord_user_id, ''), $3), "
			              "updated_at = $4::bigint "
			              "WHERE account_id = $5::bigint",
			              5, lp, &lres);
			pg_result_free(&lres);
			ra_audit(st, "fracital_sso", "ok", account_id, cur_sess.session_id, req_client_ip(req), "linked_existing");
			return create_session_and_respond(st, req, resp, 200, account_id, is_admin, &prof, "fracital_sso");
		}

		// If not signed in, try matching an existing local account by verified email before inserting.
		if (email_p) {
			const char *ep[1] = {email_p};
			hw_app_pg_result eres = {0};
			if (pg_exec(
			        st->pg,
			        "SELECT account_id::text, account_name, display_name, avatar_url, is_admin::text, enabled::text "
			        "FROM roblox_accounts WHERE email IS NOT NULL AND email_verified = TRUE "
			        "AND LOWER(email) = LOWER($1) AND fracital_user_id IS NULL LIMIT 1",
			        1, ep, &eres) != 0) {
				pg_result_free(&eres);
				hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
				return 1;
			}
			if (eres.row_count > 0 && eres.rows[0].col_count >= 6 && eres.rows[0].cols[0]) {
				int enabled = (eres.rows[0].cols[5] && (eres.rows[0].cols[5][0] == 't' || eres.rows[0].cols[5][0] == '1'));
				if (enabled) {
					account_id = strtoll(eres.rows[0].cols[0], NULL, 10);
					prof.user_id = account_id;
					snprintf(prof.username, sizeof(prof.username), "%s",
					         eres.rows[0].cols[1] ? eres.rows[0].cols[1] : "");
					snprintf(prof.display_name, sizeof(prof.display_name), "%s",
					         (eres.rows[0].cols[2] && eres.rows[0].cols[2][0]) ? eres.rows[0].cols[2] : prof.username);
					snprintf(prof.avatar_url, sizeof(prof.avatar_url), "%s",
					         eres.rows[0].cols[3] ? eres.rows[0].cols[3] : "");
					is_admin = (eres.rows[0].cols[4] && (eres.rows[0].cols[4][0] == 't' || eres.rows[0].cols[4][0] == '1'));
					char aid_s[32], now_s[32];
					snprintf(aid_s, sizeof(aid_s), "%" PRId64, account_id);
					snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
					const char *lp[4] = {fracital_uid, disc_p, now_s, aid_s};
					hw_app_pg_result lres = {0};
					(void)pg_exec(st->pg,
					              "UPDATE roblox_accounts SET "
					              "fracital_user_id = $1, "
					              "discord_user_id = COALESCE(NULLIF(discord_user_id, ''), $2), "
					              "updated_at = $3::bigint "
					              "WHERE account_id = $4::bigint",
					              4, lp, &lres);
					pg_result_free(&lres);
					pg_result_free(&eres);
					ra_audit(st, "fracital_sso", "ok", account_id, NULL, req_client_ip(req), "linked_by_email");
					return create_session_and_respond(st, req, resp, 200, account_id, is_admin, &prof, "fracital_sso");
				}
			}
			pg_result_free(&eres);
		}

		// Create new local account linked to fracital_user_id.
		char base_name[64];
		sanitize_fracital_username(raw_username, fracital_uid, base_name);
		char candidate[64];
		snprintf(candidate, sizeof(candidate), "%s", base_name);

		uint8_t salt_raw[RA_SALT_BYTES];
		uint8_t pw_raw[24];
		if (hw_sys_random(salt_raw, sizeof(salt_raw)) != 0 || hw_sys_random(pw_raw, sizeof(pw_raw)) != 0) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
			return 1;
		}
		char salt_hex[RA_SALT_BYTES * 2 + 1];
		char pw_hex[49];
		hex_encode_lower(salt_raw, sizeof(salt_raw), salt_hex);
		ra_secure_zero(salt_raw, sizeof(salt_raw));
		hex_encode_lower(pw_raw, sizeof(pw_raw), pw_hex);
		uint8_t cred_digest[HW_SHA256_LEN];
		compute_cred_hash(st->cred_pepper, salt_hex, pw_hex, strlen(pw_hex), cred_digest);
		ra_secure_zero(pw_raw, sizeof(pw_raw));
		ra_secure_zero(pw_hex, sizeof(pw_hex));
		char hash_hex[HW_SHA256_LEN * 2 + 1];
		hex_encode_lower(cred_digest, sizeof(cred_digest), hash_hex);
		ra_secure_zero(cred_digest, sizeof(cred_digest));

		char now_s[32];
		snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
		const char *disp = display_name[0] ? display_name : candidate;
		char last_err[256] = "";

		for (int attempt = 0; attempt < 6 && account_id == 0; attempt++) {
			if (attempt > 0) {
				uint8_t rnd[2];
				(void)hw_sys_random(rnd, sizeof(rnd));
				unsigned num = (unsigned)(((unsigned)rnd[0] << 8) | rnd[1]) % 9999u;
				snprintf(candidate, sizeof(candidate), "%.14s%u", base_name, num);
			}
			const char *ip[9] = {candidate, salt_hex, hash_hex, disp, email_p, fracital_uid, disc_p, now_s, now_s};
			hw_app_pg_result ires = {0};
			int irc = pg_exec(
			    st->pg,
			    "INSERT INTO roblox_accounts "
			    "(account_name, cred_salt, cred_hash, display_name, email, email_verified, "
			    " fracital_user_id, discord_user_id, is_local, is_admin, enabled, created_at, updated_at) "
			    "VALUES ($1, $2, $3, $4, $5::text, ($5::text IS NOT NULL), $6, $7, TRUE, FALSE, TRUE, $8::bigint, $9::bigint) "
			    "ON CONFLICT (account_name) DO NOTHING "
			    "RETURNING account_id::text",
			    9, ip, &ires);
			if (irc == 0 && ires.row_count > 0 && ires.rows[0].col_count >= 1 && ires.rows[0].cols[0]) {
				account_id = strtoll(ires.rows[0].cols[0], NULL, 10);
				created = 1;
				pg_result_free(&ires);
				break;
			}
			if (ires.err[0]) {
				snprintf(last_err, sizeof(last_err), "%s", ires.err);
			}
			pg_result_free(&ires);
		}
		ra_secure_zero(salt_hex, sizeof(salt_hex));
		ra_secure_zero(hash_hex, sizeof(hash_hex));
		if (account_id == 0) {
			char det[320];
			if (last_err[0]) {
				snprintf(det, sizeof(det), "account_create_failed:%s", last_err);
			} else {
				snprintf(det, sizeof(det), "account_create_failed");
			}
			ra_audit(st, "fracital_sso", "error", 0, NULL, req_client_ip(req), det);
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"failed to create account\"}\n");
			return 1;
		}
		prof.user_id = account_id;
		snprintf(prof.username, sizeof(prof.username), "%s", candidate);
		snprintf(prof.display_name, sizeof(prof.display_name), "%s", disp);
		prof.avatar_url[0] = '\0';

		ra_seed_avatar_for_gender(st, account_id, 0, ra_now_sec(st));
		ra_award_signup_tix(st, account_id, 500);
	}

	return create_session_and_respond(st, req, resp, created ? 201 : 200, account_id, is_admin, &prof, "fracital_sso");
}

static int handle_security_get(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT COALESCE(a.email, ''), a.email_verified::text, a.email_2fa_enabled::text, "
	            "a.totp_enabled::text, (a.fracital_user_id IS NOT NULL)::text, "
	            "(COALESCE(a.discord_user_id, '') <> '')::text, COALESCE(a.discord_user_id, ''), "
	            "(SELECT COUNT(*)::text FROM roblox_backup_codes b WHERE b.account_id = a.account_id AND NOT b.used), "
	            "(SELECT COUNT(*)::text FROM roblox_passkeys p WHERE p.account_id = a.account_id) "
	            "FROM roblox_accounts a WHERE a.account_id = $1::bigint",
	            1, p1, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 9) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	const char *email = res.rows[0].cols[0] ? res.rows[0].cols[0] : "";
	int email_verified = (res.rows[0].cols[1] && (res.rows[0].cols[1][0] == 't' || res.rows[0].cols[1][0] == '1'));
	int email_2fa = (res.rows[0].cols[2] && (res.rows[0].cols[2][0] == 't' || res.rows[0].cols[2][0] == '1'));
	int totp_enabled = (res.rows[0].cols[3] && (res.rows[0].cols[3][0] == 't' || res.rows[0].cols[3][0] == '1'));
	int fracital_linked = (res.rows[0].cols[4] && (res.rows[0].cols[4][0] == 't' || res.rows[0].cols[4][0] == '1'));
	int discord_linked = (res.rows[0].cols[5] && (res.rows[0].cols[5][0] == 't' || res.rows[0].cols[5][0] == '1'));
	const char *discord_uid = res.rows[0].cols[6] ? res.rows[0].cols[6] : "";
	int64_t backup_rem = res.rows[0].cols[7] ? strtoll(res.rows[0].cols[7], NULL, 10) : 0;
	int64_t passkey_cnt = res.rows[0].cols[8] ? strtoll(res.rows[0].cols[8], NULL, 10) : 0;

	hw_buf b;
	hw_buf_init(&b);
	char num[256];
	snprintf(num, sizeof(num),
	         ",\"emailVerified\":%s,\"email2faEnabled\":%s,\"totpEnabled\":%s,"
	         "\"backupCodesRemaining\":%" PRId64 ",\"passkeyCount\":%" PRId64
	         ",\"fracitalLinked\":%s,\"discordLinked\":%s,\"discordUserId\":",
	         email_verified ? "true" : "false", email_2fa ? "true" : "false", totp_enabled ? "true" : "false",
	         backup_rem, passkey_cnt, fracital_linked ? "true" : "false", discord_linked ? "true" : "false");

	int ok = (hw_buf_append(&b, "{\"email\":", 9) == 0 && json_append_str(&b, email) == 0 &&
	          hw_buf_append(&b, num, strlen(num)) == 0 && json_append_str(&b, discord_uid) == 0 &&
	          hw_buf_append(&b, "}\n", 2) == 0);
	pg_result_free(&res);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

// POST /roblox/account/fracital/unlink  {"provider":"fracital"|"discord","currentCredential":"..."}
static int handle_provider_unlink(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	const char *ip = req_client_ip(req);
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MAX_BODY_BYTES) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing unlink payload\"}\n");
		return 1;
	}
	char body[HW_ROBLOX_MAX_BODY_BYTES + 1];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	char provider[24] = "fracital";
	char cred[256] = "";
	(void)json_get_str(body, "provider", provider, sizeof(provider));
	ra_trim_ascii(provider);
	if (json_get_str(body, "currentCredential", cred, sizeof(cred)) != 0) {
		(void)json_get_str(body, "currentPassword", cred, sizeof(cred));
	}
	ra_secure_zero(body, sizeof(body));
	const char *col = NULL;
	if (strcmp(provider, "fracital") == 0 || strcmp(provider, "google") == 0 || strcmp(provider, "github") == 0 ||
	    strcmp(provider, "microsoft") == 0) {
		col = "fracital_user_id";
	} else if (strcmp(provider, "discord") == 0) {
		col = "discord_user_id";
	} else {
		ra_secure_zero(cred, sizeof(cred));
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"unknown provider\"}\n");
		return 1;
	}
	if (!cred[0]) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"currentCredential required\"}\n");
		return 1;
	}
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "unlink:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after) || ra_rl_is_locked(st, rl_key, &retry_after)) {
		ra_secure_zero(cred, sizeof(cred));
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "provider_unlink_locked");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *qparams[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, "SELECT cred_salt, cred_hash FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1", 1,
	            qparams, &res) != 0) {
		ra_secure_zero(cred, sizeof(cred));
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 2 || !res.rows[0].cols[0] || !res.rows[0].cols[1]) {
		ra_secure_zero(cred, sizeof(cred));
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"account not found\"}\n");
		return 1;
	}
	uint8_t want_hash[HW_SHA256_LEN];
	int dec_ok = (hex_decode(res.rows[0].cols[1], strlen(res.rows[0].cols[1]), want_hash, sizeof(want_hash)) == 0);
	uint8_t got_hash[HW_SHA256_LEN];
	compute_cred_hash(st->cred_pepper, res.rows[0].cols[0], cred, strlen(cred), got_hash);
	ra_secure_zero(cred, sizeof(cred));
	pg_result_free(&res);
	int eq = dec_ok && hw_ct_equal(got_hash, want_hash, HW_SHA256_LEN);
	ra_secure_zero(got_hash, sizeof(got_hash));
	ra_secure_zero(want_hash, sizeof(want_hash));
	if (!eq) {
		int lock_s = 0;
		if (ra_rl_record_fail(st, rl_key, &lock_s)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, ip, "provider_unlink_lockout");
			resp_rate_limited(resp, lock_s, "locked_out");
			return 1;
		}
		ra_audit(st, "provider_unlink", "denied", sess.account_id, sess.session_id, ip, "credential_mismatch");
		hw_app_http_resp_set_json(resp, 401, "{\"error\":\"current credential invalid\"}\n");
		return 1;
	}
	ra_rl_clear_fail(st, rl_key);
	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *uparams[2] = {now_s, aid_s};
	char sql[192];
	snprintf(sql, sizeof(sql),
	         "UPDATE roblox_accounts SET %s = NULL, updated_at = $1::bigint WHERE account_id = $2::bigint", col);
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg, sql, 2, uparams, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"unlink failed\"}\n");
		return 1;
	}
	pg_result_free(&ures);
	ra_audit(st, "provider_unlink", "ok", sess.account_id, sess.session_id, ip, col);
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

static int handle_email_send_code(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;

	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "email_send:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "email_send_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char email[256] = "";
	char purpose[32] = "verify";
	if (req->body && req->body_len > 0) {
		char *body = malloc(req->body_len + 1);
		if (!body) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
			return 1;
		}
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		(void)json_get_str(body, "email", email, sizeof(email));
		(void)json_get_str(body, "purpose", purpose, sizeof(purpose));
		ra_secure_zero(body, req->body_len);
		free(body);
	}
	ra_trim_ascii(email);
	if (!email[0]) {
		char aid_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		const char *p1[1] = {aid_s};
		hw_app_pg_result r = {0};
		if (pg_exec(st->pg, "SELECT COALESCE(email, '') FROM roblox_accounts WHERE account_id = $1::bigint", 1, p1,
		            &r) != 0) {
			pg_result_free(&r);
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
			return 1;
		}
		if (r.row_count > 0 && r.rows[0].col_count >= 1 && r.rows[0].cols[0]) {
			snprintf(email, sizeof(email), "%s", r.rows[0].cols[0]);
		}
		pg_result_free(&r);
	}
	if (!ra_valid_email(email)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid email address\"}\n");
		return 1;
	}
	ra_trim_ascii(purpose);
	if (strcmp(purpose, "2fa") != 0 && strcmp(purpose, "verify") != 0) {
		memcpy(purpose, "verify", sizeof("verify"));
	}

	char code[RA_OTP_CODE_LEN + 1];
	if (ra_otp_gen_code(code) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char code_hash[65];
	sha256_hex(code, RA_OTP_CODE_LEN, code_hash);

	int64_t now = ra_now_sec(st);
	int64_t expires_at = now + 600;
	char aid_s[32], now_s[32], exp_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	snprintf(exp_s, sizeof(exp_s), "%" PRId64, expires_at);

	const char *p_ins[6] = {aid_s, email, code_hash, purpose, exp_s, now_s};
	hw_app_pg_result ires = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_email_codes (account_id, email, code_hash, purpose, expires_at, used, created_at) "
	            "VALUES ($1::bigint, $2, $3, $4, $5::bigint, FALSE, $6::bigint)",
	            6, p_ins, &ires) != 0) {
		ra_secure_zero(code, sizeof(code));
		ra_secure_zero(code_hash, sizeof(code_hash));
		pg_result_free(&ires);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ires);
	ra_secure_zero(code_hash, sizeof(code_hash));

	int sent = (ra_send_email_code(email, code, purpose) == 0);
	ra_secure_zero(code, sizeof(code));
	ra_audit(st, "email_send_code", sent ? "ok" : "error", sess.account_id, sess.session_id, req_client_ip(req),
	         purpose);
	if (!sent) {
		hw_app_http_resp_set_json(resp, 502, "{\"error\":\"failed to send email\"}\n");
		return 1;
	}
	hw_buf ob;
	hw_buf_init(&ob);
	if (hw_buf_append(&ob, "{\"ok\":true,\"sent\":true,\"from\":", 30) != 0 ||
	    json_append_str(&ob, ra_mail_from_addr()) != 0 || hw_buf_append(&ob, "}\n", 2) != 0) {
		hw_buf_free(&ob);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&ob), hw_buf_avail(&ob));
	hw_buf_free(&ob);
	return 1;
}

static int handle_email_verify(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "email_val:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after) || ra_rl_is_locked(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req), "email_verify_locked");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing request body\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	if (!body) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	char code[32] = "";
	int enable_2fa = 0;
	(void)json_get_str(body, "code", code, sizeof(code));
	(void)json_get_bool(body, "enable2fa", &enable_2fa);
	ra_secure_zero(body, req->body_len);
	free(body);
	ra_trim_ascii(code);

	if (strlen(code) != 6) {
		ra_secure_zero(code, sizeof(code));
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid code\"}\n");
		return 1;
	}
	char code_hash[65];
	sha256_hex(code, 6, code_hash);
	ra_secure_zero(code, sizeof(code));

	int64_t now = ra_now_sec(st);
	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);

	const char *p_chk[3] = {aid_s, code_hash, now_s};
	hw_app_pg_result res = {0};
	int qrc = pg_exec(st->pg,
	                  "UPDATE roblox_email_codes SET used = TRUE "
	                  "WHERE ctid = ("
	                  "  SELECT ctid FROM roblox_email_codes "
	                  "  WHERE account_id = $1::bigint AND code_hash = $2 AND NOT used AND expires_at >= $3::bigint "
	                  "  ORDER BY created_at DESC LIMIT 1"
	                  ") RETURNING email",
	                  3, p_chk, &res);
	ra_secure_zero(code_hash, sizeof(code_hash));
	if (qrc != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count == 0 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
		pg_result_free(&res);
		int lock_s = 0;
		if (ra_rl_record_fail(st, rl_key, &lock_s)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "email_verify_lockout");
			resp_rate_limited(resp, lock_s, "locked_out");
			return 1;
		}
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid or expired code\"}\n");
		return 1;
	}
	ra_rl_clear_fail(st, rl_key);
	char email[256];
	snprintf(email, sizeof(email), "%s", res.rows[0].cols[0]);
	pg_result_free(&res);

	const char *p_upd[4] = {email, enable_2fa ? "true" : "false", now_s, aid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET email = $1, email_verified = TRUE, "
	            "email_2fa_enabled = (email_2fa_enabled OR $2::boolean), updated_at = $3::bigint "
	            "WHERE account_id = $4::bigint",
	            4, p_upd, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ures);

	ra_audit(st, "email_verify", "ok", sess.account_id, sess.session_id, req_client_ip(req), "verified");
	hw_app_http_resp_set_json(resp, 200,
	                          enable_2fa ? "{\"ok\":true,\"emailVerified\":true,\"email2faEnabled\":true}\n"
	                                     : "{\"ok\":true,\"emailVerified\":true}\n");
	return 1;
}

static int handle_totp_setup(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "totp_set:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "totp_setup_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	uint8_t raw[20];
	if (hw_sys_random(raw, sizeof(raw)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char secret_b32[64];
	int blen = ra_base32_encode(raw, sizeof(raw), secret_b32, sizeof(secret_b32));
	ra_secure_zero(raw, sizeof(raw));
	if (blen <= 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *p_upd[3] = {secret_b32, now_s, aid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET totp_secret = $1, totp_enabled = FALSE, updated_at = $2::bigint "
	            "WHERE account_id = $3::bigint",
	            3, p_upd, &ures) != 0) {
		ra_secure_zero(secret_b32, sizeof(secret_b32));
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ures);

	char otpauth[256];
	snprintf(otpauth, sizeof(otpauth),
	         "otpauth://totp/Roblox:%s?secret=%s&issuer=Roblox&algorithm=SHA1&digits=6&period=30", sess.username,
	         secret_b32);

	hw_buf b;
	hw_buf_init(&b);
	int ok = (hw_buf_append(&b, "{\"secret\":", 10) == 0 && json_append_str(&b, secret_b32) == 0 &&
	          hw_buf_append(&b, ",\"manualEntryKey\":", 18) == 0 && json_append_str(&b, secret_b32) == 0 &&
	          hw_buf_append(&b, ",\"otpauthUri\":", 14) == 0 && json_append_str(&b, otpauth) == 0 &&
	          hw_buf_append(&b, "}\n", 2) == 0);
	ra_secure_zero(secret_b32, sizeof(secret_b32));
	ra_secure_zero(otpauth, sizeof(otpauth));
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	if (b.data) ra_secure_zero(b.data, b.cap);
	hw_buf_free(&b);
	return 1;
}

static int handle_totp_verify(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "totp_val:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after) || ra_rl_is_locked(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req), "totp_verify_locked");
		resp_rate_limited(resp, retry_after, "locked_out");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing request body\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	if (!body) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';
	char code[32] = "";
	(void)json_get_str(body, "code", code, sizeof(code));
	ra_secure_zero(body, req->body_len);
	free(body);
	ra_trim_ascii(code);

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg, "SELECT COALESCE(totp_secret, '') FROM roblox_accounts WHERE account_id = $1::bigint", 1, p1,
	            &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 1) {
		ra_secure_zero(code, sizeof(code));
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	char secret[128];
	snprintf(secret, sizeof(secret), "%s", res.rows[0].cols[0] ? res.rows[0].cols[0] : "");
	pg_result_free(&res);

	if (!secret[0]) {
		ra_secure_zero(code, sizeof(code));
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"totp not initialized\"}\n");
		return 1;
	}
	int ok = ra_totp_verify(secret, code, ra_now_sec(st));
	ra_secure_zero(secret, sizeof(secret));
	ra_secure_zero(code, sizeof(code));
	if (!ok) {
		int lock_s = 0;
		if (ra_rl_record_fail(st, rl_key, &lock_s)) {
			ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
			         "totp_verify_lockout");
			resp_rate_limited(resp, lock_s, "locked_out");
			return 1;
		}
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid totp code\"}\n");
		return 1;
	}
	ra_rl_clear_fail(st, rl_key);

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *p_upd[2] = {now_s, aid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET totp_enabled = TRUE, updated_at = $1::bigint "
	            "WHERE account_id = $2::bigint",
	            2, p_upd, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ures);
	ra_audit(st, "totp_enable", "ok", sess.account_id, sess.session_id, req_client_ip(req), "enabled");
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"totpEnabled\":true}\n");
	return 1;
}

static int handle_totp_disable(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "totp_dis:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "totp_disable_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *p_upd[2] = {now_s, aid_s};
	hw_app_pg_result ures = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_accounts SET totp_secret = NULL, totp_enabled = FALSE, updated_at = $1::bigint "
	            "WHERE account_id = $2::bigint",
	            2, p_upd, &ures) != 0) {
		pg_result_free(&ures);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&ures);
	ra_audit(st, "totp_disable", "ok", sess.account_id, sess.session_id, req_client_ip(req), "disabled");
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"totpEnabled\":false}\n");
	return 1;
}

static int handle_backup_codes(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "bk_codes:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "backup_codes_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	char action[32] = "generate";
	if (req->body && req->body_len > 0) {
		char *body = malloc(req->body_len + 1);
		if (!body) {
			hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
			return 1;
		}
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';
		(void)json_get_str(body, "action", action, sizeof(action));
		ra_secure_zero(body, req->body_len);
		free(body);
	}
	ra_trim_ascii(action);

	if (strcmp(action, "delete") != 0 && strcmp(action, "generate") != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid backup codes action\"}\n");
		return 1;
	}

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p_del[1] = {aid_s};
	hw_app_pg_result dres = {0};
	if (pg_exec(st->pg, "DELETE FROM roblox_backup_codes WHERE account_id = $1::bigint", 1, p_del, &dres) != 0) {
		pg_result_free(&dres);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&dres);

	if (strcmp(action, "delete") == 0) {
		ra_audit(st, "backup_codes_delete", "ok", sess.account_id, sess.session_id, req_client_ip(req), "deleted");
		hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"codes\":[],\"remaining\":0}\n");
		return 1;
	}

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));

	hw_buf b;
	hw_buf_init(&b);
	int ok = (hw_buf_append(&b, "{\"ok\":true,\"codes\":[", 20) == 0);
	for (int i = 0; i < 8 && ok; i++) {
		uint8_t raw[5];
		if (hw_sys_random(raw, sizeof(raw)) != 0) {
			ok = 0;
			break;
		}
		char code_hex[11];
		hex_encode_lower(raw, sizeof(raw), code_hex);
		char hash[65];
		sha256_hex(code_hex, strlen(code_hex), hash);
		ra_secure_zero(raw, sizeof(raw));

		const char *p_ins[3] = {aid_s, hash, now_s};
		hw_app_pg_result ires = {0};
		int irc = pg_exec(st->pg,
		                  "INSERT INTO roblox_backup_codes (account_id, code_hash, used, created_at) "
		                  "VALUES ($1::bigint, $2, FALSE, $3::bigint)",
		                  3, p_ins, &ires);
		ra_secure_zero(hash, sizeof(hash));
		if (irc != 0) {
			pg_result_free(&ires);
			ra_secure_zero(code_hex, sizeof(code_hex));
			ok = 0;
			break;
		}
		pg_result_free(&ires);
		if (i > 0 && hw_buf_append(&b, ",", 1) != 0) ok = 0;
		if (ok && json_append_str(&b, code_hex) != 0) ok = 0;
		ra_secure_zero(code_hex, sizeof(code_hex));
	}
	if (ok) ok = (hw_buf_append(&b, "],\"remaining\":8}\n", 17) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"failed to generate backup codes\"}\n");
		return 1;
	}
	ra_audit(st, "backup_codes_generate", "ok", sess.account_id, sess.session_id, req_client_ip(req), "generated_8");
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	if (b.data) ra_secure_zero(b.data, b.cap);
	hw_buf_free(&b);
	return 1;
}

static int handle_passkeys_list(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;

	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "SELECT id::text, name, created_at::text FROM roblox_passkeys "
	            "WHERE account_id = $1::bigint ORDER BY created_at DESC",
	            1, p1, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int ok = (hw_buf_append(&b, "{\"passkeys\":[", 13) == 0);
	size_t emitted = 0;
	for (size_t i = 0; i < res.row_count && ok; i++) {
		if (res.rows[i].col_count < 3) continue;
		const char *id_s = res.rows[i].cols[0] ? res.rows[i].cols[0] : "0";
		const char *name = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		const char *cat_s = res.rows[i].cols[2] ? res.rows[i].cols[2] : "0";
		if (emitted > 0 && hw_buf_append(&b, ",", 1) != 0) ok = 0;
		emitted++;
		if (ok) {
			ok = (hw_buf_append(&b, "{\"id\":", 6) == 0 && hw_buf_append(&b, id_s, strlen(id_s)) == 0 &&
			      hw_buf_append(&b, ",\"name\":", 8) == 0 && json_append_str(&b, name) == 0 &&
			      hw_buf_append(&b, ",\"createdAt\":", 13) == 0 && hw_buf_append(&b, cat_s, strlen(cat_s)) == 0 &&
			      hw_buf_append(&b, "}", 1) == 0);
		}
	}
	pg_result_free(&res);
	if (ok) ok = (hw_buf_append(&b, "]}\n", 3) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_passkey_register_options(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pk_opt:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "passkey_options_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}

	uint8_t chal_raw[32];
	if (hw_sys_random(chal_raw, sizeof(chal_raw)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	char chal_b64[64];
	int clen = ra_base64url_encode(chal_raw, sizeof(chal_raw), chal_b64, sizeof(chal_b64));
	ra_secure_zero(chal_raw, sizeof(chal_raw));

	char uid_raw[32];
	int uid_len = snprintf(uid_raw, sizeof(uid_raw), "%" PRId64, sess.account_id);
	char uid_b64[64];
	int ulen = (uid_len > 0 && (size_t)uid_len < sizeof(uid_raw))
	               ? ra_base64url_encode((const uint8_t *)uid_raw, (size_t)uid_len, uid_b64, sizeof(uid_b64))
	               : -1;
	if (clen <= 0 || ulen <= 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	static const char k_tail[] =
	    "},\"pubKeyCredParams\":[{\"type\":\"public-key\",\"alg\":-7},{\"type\":\"public-key\",\"alg\":-257}],"
	    "\"timeout\":60000,\"attestation\":\"none\","
	    "\"authenticatorSelection\":{\"residentKey\":\"preferred\",\"userVerification\":\"preferred\"}}\n";
	int ok = (hw_buf_append(&b, "{\"challenge\":", 13) == 0 && json_append_str(&b, chal_b64) == 0 &&
	          hw_buf_append(&b, ",\"rp\":{\"name\":\"Roblox\",\"id\":\"roblox.int.eli.gift\"},\"user\":{\"id\":", 60) ==
	              0 &&
	          json_append_str(&b, uid_b64) == 0 && hw_buf_append(&b, ",\"name\":", 8) == 0 &&
	          json_append_str(&b, sess.username) == 0 && hw_buf_append(&b, ",\"displayName\":", 15) == 0 &&
	          json_append_str(&b, sess.display_name) == 0 && hw_buf_append(&b, k_tail, sizeof(k_tail) - 1) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_passkey_register_verify(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pk_reg:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "passkey_register_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing request body\"}\n");
		return 1;
	}
	char *body = malloc(req->body_len + 1);
	if (!body) {
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"internal error\"}\n");
		return 1;
	}
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char name[128] = "Passkey";
	char cred_id[512] = "";
	char pub_key[2048] = "";
	(void)json_get_str(body, "name", name, sizeof(name));
	if (json_get_str(body, "credentialId", cred_id, sizeof(cred_id)) != 0) {
		(void)json_get_str(body, "id", cred_id, sizeof(cred_id));
	}
	(void)json_get_str(body, "publicKey", pub_key, sizeof(pub_key));
	ra_secure_zero(body, req->body_len);
	free(body);

	ra_trim_ascii(name);
	ra_trim_ascii(cred_id);
	ra_trim_ascii(pub_key);
	if (!cred_id[0] || ra_has_ctrl_chars(cred_id)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"missing or invalid credentialId\"}\n");
		return 1;
	}
	if (!name[0]) memcpy(name, "Passkey", sizeof("Passkey"));
	if (ra_has_ctrl_chars(name)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid passkey name\"}\n");
		return 1;
	}
	if (ra_has_ctrl_chars(pub_key)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid publicKey\"}\n");
		return 1;
	}

	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *p_ins[5] = {aid_s, name, cred_id, pub_key, now_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_passkeys (account_id, name, credential_id, public_key, sign_count, created_at) "
	            "VALUES ($1::bigint, $2, $3, $4, 0, $5::bigint) RETURNING id::text",
	            5, p_ins, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	if (res.row_count == 0 || res.rows[0].col_count < 1 || !res.rows[0].cols[0]) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 409, "{\"error\":\"could not register passkey\"}\n");
		return 1;
	}
	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%s", res.rows[0].cols[0]);
	pg_result_free(&res);

	ra_audit(st, "passkey_register", "ok", sess.account_id, sess.session_id, req_client_ip(req), pid_s);
	hw_buf b;
	hw_buf_init(&b);
	int ok = (hw_buf_append(&b, "{\"ok\":true,\"id\":", 16) == 0 && hw_buf_append(&b, pid_s, strlen(pid_s)) == 0 &&
	          hw_buf_append(&b, ",\"name\":", 8) == 0 && json_append_str(&b, name) == 0 &&
	          hw_buf_append(&b, ",\"credentialId\":", 16) == 0 && json_append_str(&b, cred_id) == 0 &&
	          hw_buf_append(&b, "}\n", 2) == 0);
	if (!ok) {
		if (b.data) ra_secure_zero(b.data, b.cap);
		hw_buf_free(&b);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"encode failed\"}\n");
		return 1;
	}
	resp->status = 201;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	(void)hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return 1;
}

static int handle_passkey_delete(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str) {
	hw_roblox_account_session sess;
	if (require_claimed_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "pk_del:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "passkey_delete_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	int64_t pid = 0;
	if (!parse_positive_i64(id_str, &pid)) {
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid passkey id\"}\n");
		return 1;
	}
	char aid_s[32], pid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, pid);
	const char *p_del[2] = {pid_s, aid_s};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "DELETE FROM roblox_passkeys WHERE id = $1::bigint AND account_id = $2::bigint RETURNING id::text", 2,
	            p_del, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	int found = (res.row_count > 0);
	pg_result_free(&res);
	if (!found) {
		hw_app_http_resp_set_json(resp, 404, "{\"error\":\"passkey not found\"}\n");
		return 1;
	}
	ra_audit(st, "passkey_delete", "ok", sess.account_id, sess.session_id, req_client_ip(req), pid_s);
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

static int handle_revoke_other_sessions(ra_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	if (require_auth_session(st, req, resp, &sess) != 1) return 1;
	char rl_key[64];
	snprintf(rl_key, sizeof(rl_key), "rev_oth:%" PRId64, sess.account_id);
	int retry_after = 0;
	if (ra_rl_check_burst(st, rl_key, &retry_after)) {
		ra_audit(st, "denied", "denied", sess.account_id, sess.session_id, req_client_ip(req),
		         "sessions_revoke_others_rate_limited");
		resp_rate_limited(resp, retry_after, "rate_limited");
		return 1;
	}
	char aid_s[32], now_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, ra_now_sec(st));
	const char *p[3] = {now_s, aid_s, sess.session_id};
	hw_app_pg_result res = {0};
	if (pg_exec(st->pg,
	            "UPDATE roblox_sessions SET revoked_at = $1::bigint "
	            "WHERE account_id = $2::bigint AND session_id <> $3 AND revoked_at IS NULL",
	            3, p, &res) != 0) {
		pg_result_free(&res);
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"storage unavailable\"}\n");
		return 1;
	}
	pg_result_free(&res);
	ra_audit(st, "sessions_revoke_others", "ok", sess.account_id, sess.session_id, req_client_ip(req), "revoked");
	hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
	return 1;
}

static int ra_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	ra_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	int is_acct = (strncmp(req->path, "/roblox/account", 15) == 0 && (req->path[15] == '/' || req->path[15] == '\0'));
	int is_quick_v1 = (strncmp(req->path, "/v1/login/", 10) == 0);
	int is_otp_v1 = (strncmp(req->path, "/otp-service/", 13) == 0);
	int is_social = (strncmp(req->path, "/roblox/social", 14) == 0 && (req->path[14] == '/' || req->path[14] == '\0'));
	int is_avatar = (strncmp(req->path, "/roblox/avatar", 14) == 0 && (req->path[14] == '/' || req->path[14] == '\0'));
	int is_groups = (strncmp(req->path, "/roblox/groups", 14) == 0 && (req->path[14] == '/' || req->path[14] == '\0'));
	int is_chat = (strncmp(req->path, "/roblox/chat", 12) == 0 && (req->path[12] == '/' || req->path[12] == '\0'));
	int is_msgs = (strncmp(req->path, "/roblox/messages", 16) == 0 && (req->path[16] == '/' || req->path[16] == '\0'));
	if (!is_acct && !is_quick_v1 && !is_otp_v1 && !is_social && !is_avatar && !is_groups && !is_chat && !is_msgs) {
		return 0;
	}
	if (is_otp_v1 && strcmp(req->path, "/otp-service/v1/metadata") == 0) return 0;

	add_hdr(resp, "Cache-Control: no-store");
	const char *ip = req_client_ip(req);

	// Reject any browser request attempting to supply .ROBLOSECURITY.
	if (req_contains_roblosecurity(req)) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "browser_supplied_cookie_forbidden");
		hw_app_http_resp_set_json(resp, 400, "{\"error\":\"browser supplied credential forbidden\"}\n");
		return 1;
	}

	// Bound request body size before parsing (avatar updates allow thumbnail data URLs).
	size_t max_body = (strcmp(req->path, "/roblox/avatar/me") == 0 || strcmp(req->path, "/roblox/avatar/headshot") == 0)
	                      ? RA_MAX_AVATAR_BODY_BYTES
	                      : (size_t)HW_ROBLOX_MAX_BODY_BYTES;
	if (req->body_len > max_body) {
		ra_audit(st, "denied", "denied", 0, NULL, ip, "body_too_large");
		hw_app_http_resp_set_json(resp, 413, "{\"error\":\"request body too large\"}\n");
		return 1;
	}

	const char *p = req->path;
	const char *m = req->method;

	// Roblox cross-device Quick Sign-in aliases (/v1/login/*).
	if (is_quick_v1) {
		if (strcmp(p, "/v1/login/create") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_create(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/v1/login/status") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_status(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/v1/login/cancel") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_cancel(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/v1/login/enterCode") == 0 || strcmp(p, "/v1/login/confirm") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_approve(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/v1/login/redeem") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_redeem(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		return 0;
	}

	// Roblox Email One-Time Code (OTP) aliases (/otp-service/v1/*).
	if (is_otp_v1) {
		if (strcmp(p, "/otp-service/v1/sendCodeForUser") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_send(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/otp-service/v1/validateCode") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_validate(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/otp-service/v1/resendCode") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_resend(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		return 0;
	}

	// Account routes (absent from is_exempt_path in estrogen_gate.c:164-178).
	if (is_acct) {
		if (strcmp(p, "/roblox/account/quick-login/create") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_create(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/quick-login/status") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_status(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/quick-login/cancel") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_cancel(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/quick-login/approve") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_approve(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/quick-login/redeem") == 0) {
			if (strcmp(m, "POST") == 0) return handle_quick_redeem(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/otp/send") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_send(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/otp/validate") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_validate(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/otp/resend") == 0) {
			if (strcmp(m, "POST") == 0) return handle_otp_resend(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/session") == 0) {
			if (strcmp(m, "POST") == 0) return handle_login(st, req, resp);
			if (strcmp(m, "GET") == 0) return handle_get_session(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/login") == 0) {
			if (strcmp(m, "POST") == 0) return handle_login(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/signup") == 0) {
			if (strcmp(m, "POST") == 0) return handle_signup(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/guest") == 0) {
			if (strcmp(m, "POST") == 0) return handle_guest(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/claim") == 0) {
			if (strcmp(m, "POST") == 0) return handle_claim(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/me") == 0) {
			if (strcmp(m, "GET") == 0) return handle_get_session(st, req, resp);
			if (strcmp(m, "PATCH") == 0) return handle_patch_me(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/password") == 0) {
			if (strcmp(m, "POST") == 0) return handle_password_rotate(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/refresh") == 0) {
			if (strcmp(m, "POST") == 0) return handle_refresh(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/logout") == 0) {
			if (strcmp(m, "POST") == 0) return handle_logout(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/sessions") == 0) {
			if (strcmp(m, "GET") == 0) return handle_list_sessions(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/sessions/revoke-others") == 0) {
			if (strcmp(m, "POST") == 0) return handle_revoke_other_sessions(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/account/sessions/", 25) == 0 && p[25] && !strchr(p + 25, '/')) {
			if (strcmp(m, "DELETE") == 0) return handle_revoke_session(st, req, resp, p + 25);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/fracital/sso") == 0) {
			if (strcmp(m, "POST") == 0) return handle_fracital_sso(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/fracital/unlink") == 0) {
			if (strcmp(m, "POST") == 0) return handle_provider_unlink(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/security") == 0) {
			if (strcmp(m, "GET") == 0) return handle_security_get(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/email/send-code") == 0) {
			if (strcmp(m, "POST") == 0) return handle_email_send_code(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/email/verify") == 0) {
			if (strcmp(m, "POST") == 0) return handle_email_verify(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/2fa/totp/setup") == 0) {
			if (strcmp(m, "POST") == 0) return handle_totp_setup(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/2fa/totp/verify") == 0) {
			if (strcmp(m, "POST") == 0) return handle_totp_verify(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/2fa/totp/disable") == 0) {
			if (strcmp(m, "POST") == 0) return handle_totp_disable(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/2fa/backup-codes") == 0) {
			if (strcmp(m, "POST") == 0) return handle_backup_codes(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/passkeys") == 0) {
			if (strcmp(m, "GET") == 0) return handle_passkeys_list(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/passkey/register/options") == 0) {
			if (strcmp(m, "POST") == 0) return handle_passkey_register_options(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/passkey/register/verify") == 0) {
			if (strcmp(m, "POST") == 0) return handle_passkey_register_verify(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/account/passkeys/", 25) == 0 && p[25] && !strchr(p + 25, '/')) {
			if (strcmp(m, "DELETE") == 0) return handle_passkey_delete(st, req, resp, p + 25);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/users/batch") == 0) {
			if (strcmp(m, "POST") == 0) return handle_users_batch(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/users/by-usernames") == 0) {
			if (strcmp(m, "POST") == 0) return handle_users_by_usernames(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/account/users/search") == 0) {
			if (strcmp(m, "GET") == 0) return handle_users_search(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/account/users/", 22) == 0 && p[22]) {
			const char *rest = p + 22;
			const char *slash = strchr(rest, '/');
			if (!slash) {
				if (strcmp(m, "GET") == 0) return handle_public_profile(st, req, resp, rest);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			size_t id_len = (size_t)(slash - rest);
			if (id_len > 0 && id_len < 32) {
				char id_buf[32];
				memcpy(id_buf, rest, id_len);
				id_buf[id_len] = '\0';
				if (strcmp(slash, "/badges") == 0) {
					if (strcmp(m, "GET") == 0) return handle_user_badges(st, req, resp, id_buf);
					hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
					return 1;
				}
				if (strcmp(slash, "/badges/awarded-dates") == 0) {
					if (strcmp(m, "GET") == 0) return handle_user_badges_awarded_dates(st, req, resp, id_buf);
					hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
					return 1;
				}
			}
		}
		return 0;
	}

	// Social routes (friends, follows, presence, unread counts).
	if (strcmp(p, "/roblox/social/friends") == 0) {
		if (strcmp(m, "GET") == 0) return handle_friends_list(st, req, resp, 0);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/friends/online") == 0) {
		if (strcmp(m, "GET") == 0) return handle_friends_list(st, req, resp, 1);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/friends/count") == 0) {
		if (strcmp(m, "GET") == 0) return handle_friends_count(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/friends/statuses") == 0) {
		if (strcmp(m, "GET") == 0) return handle_friends_statuses(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/friends/requests") == 0) {
		if (strcmp(m, "GET") == 0) return handle_friend_requests_list(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/friends/request") == 0) {
		if (strcmp(m, "POST") == 0) return handle_friend_request_send(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strncmp(p, "/roblox/social/friends/", 23) == 0 && p[23]) {
		const char *rest = p + 23;
		const char *slash = strchr(rest, '/');
		if (!slash) {
			if (strcmp(m, "DELETE") == 0) return handle_unfriend(st, req, resp, rest);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		size_t id_len = (size_t)(slash - rest);
		if (id_len > 0 && id_len < 32) {
			char id_buf[32];
			memcpy(id_buf, rest, id_len);
			id_buf[id_len] = '\0';
			if (strcmp(slash, "/accept") == 0) {
				if (strcmp(m, "POST") == 0) return handle_friend_respond(st, req, resp, id_buf, 1);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/decline") == 0) {
				if (strcmp(m, "POST") == 0) return handle_friend_respond(st, req, resp, id_buf, 0);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
		}
		return 0;
	}
	if (strncmp(p, "/roblox/social/follow/", 22) == 0 && p[22] && !strchr(p + 22, '/')) {
		return handle_follow(st, req, resp, p + 22);
	}
	if (strncmp(p, "/roblox/social/followers/", 25) == 0 && p[25]) {
		const char *rest = p + 25;
		const char *slash = strchr(rest, '/');
		if (!slash) {
			if (strcmp(m, "GET") == 0) return handle_follow_list(st, req, resp, rest, 1);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		size_t id_len = (size_t)(slash - rest);
		if (id_len > 0 && id_len < 32 && strcmp(slash, "/count") == 0) {
			char id_buf[32];
			memcpy(id_buf, rest, id_len);
			id_buf[id_len] = '\0';
			if (strcmp(m, "GET") == 0) return handle_follow_count(st, req, resp, id_buf, 1);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
	}
	if (strncmp(p, "/roblox/social/following/", 25) == 0 && p[25]) {
		const char *rest = p + 25;
		const char *slash = strchr(rest, '/');
		if (!slash) {
			if (strcmp(m, "GET") == 0) return handle_follow_list(st, req, resp, rest, 0);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		size_t id_len = (size_t)(slash - rest);
		if (id_len > 0 && id_len < 32 && strcmp(slash, "/count") == 0) {
			char id_buf[32];
			memcpy(id_buf, rest, id_len);
			id_buf[id_len] = '\0';
			if (strcmp(m, "GET") == 0) return handle_follow_count(st, req, resp, id_buf, 0);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
	}
	if (strcmp(p, "/roblox/social/notifications") == 0) {
		if (strcmp(m, "GET") == 0) return handle_notifications_list(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/notifications/read-all") == 0) {
		if (strcmp(m, "POST") == 0) return handle_notifications_read_all(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strncmp(p, "/roblox/social/notifications/", 29) == 0 && p[29]) {
		const char *rest = p + 29;
		const char *slash = strchr(rest, '/');
		if (slash && strcmp(slash, "/read") == 0) {
			size_t id_len = (size_t)(slash - rest);
			if (id_len > 0 && id_len < 32) {
				char id_buf[32];
				memcpy(id_buf, rest, id_len);
				id_buf[id_len] = '\0';
				if (strcmp(m, "POST") == 0) return handle_notification_read(st, req, resp, id_buf);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
		}
	}
	if (strcmp(p, "/roblox/social/presence/heartbeat") == 0) {
		if (strcmp(m, "POST") == 0) return handle_presence_heartbeat(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/presence/users") == 0) {
		if (strcmp(m, "POST") == 0) return handle_presence_users(st, req, resp);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/notifications/unread-count") == 0) {
		if (strcmp(m, "GET") == 0) return handle_unread_count(st, req, resp, 1);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}
	if (strcmp(p, "/roblox/social/messages/unread-count") == 0) {
		if (strcmp(m, "GET") == 0) return handle_unread_count(st, req, resp, 0);
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
		return 1;
	}

	// Avatar routes (/roblox/avatar/*)
	if (is_avatar) {
		if (strcmp(p, "/roblox/avatar/rules") == 0) {
			if (strcmp(m, "GET") == 0) return handle_avatar_rules(resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/avatar/me") == 0) {
			if (strcmp(m, "GET") == 0) return handle_avatar_get(st, req, resp, NULL);
			if (strcmp(m, "PUT") == 0 || strcmp(m, "PATCH") == 0 || strcmp(m, "POST") == 0)
				return handle_avatar_update(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/avatar/headshot") == 0) {
			if (strcmp(m, "POST") == 0) return handle_avatar_headshot_upload(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/avatar/users/", 21) == 0 && p[21]) {
			const char *rest = p + 21;
			const char *slash = strchr(rest, '/');
			if (!slash) {
				if (strcmp(m, "GET") == 0) return handle_avatar_get(st, req, resp, rest);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			size_t id_len = (size_t)(slash - rest);
			if (id_len > 0 && id_len < 32 && strcmp(slash, "/currently-wearing") == 0) {
				char id_buf[32];
				memcpy(id_buf, rest, id_len);
				id_buf[id_len] = '\0';
				if (strcmp(m, "GET") == 0) return handle_avatar_currently_wearing(st, req, resp, id_buf);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
		}
		if (strcmp(p, "/roblox/avatar/outfits") == 0) {
			return handle_avatar_outfits(st, req, resp);
		}
		if (strncmp(p, "/roblox/avatar/outfits/", 23) == 0 && p[23]) {
			const char *rest = p + 23;
			const char *slash = strchr(rest, '/');
			if (!slash) {
				if (strcmp(m, "DELETE") == 0) return handle_avatar_outfit_item(st, req, resp, rest, 0);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			size_t id_len = (size_t)(slash - rest);
			if (id_len > 0 && id_len < 32 && strcmp(slash, "/wear") == 0) {
				char id_buf[32];
				memcpy(id_buf, rest, id_len);
				id_buf[id_len] = '\0';
				if (strcmp(m, "POST") == 0) return handle_avatar_outfit_item(st, req, resp, id_buf, 1);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
		}
		return 0;
	}

	// Groups routes (/roblox/groups/*)
	if (is_groups) {
		if (strcmp(p, "/roblox/groups") == 0) {
			if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) return handle_groups_collection(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/groups/", 15) == 0 && p[15]) {
			const char *rest = p + 15;
			const char *slash = strchr(rest, '/');
			char id_buf[32];
			size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
			if (id_len == 0 || id_len >= sizeof(id_buf)) return 0;
			memcpy(id_buf, rest, id_len);
			id_buf[id_len] = '\0';
			int64_t gid = 0;
			if (!parse_positive_i64(id_buf, &gid)) {
				hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid group id\"}\n");
				return 1;
			}
			if (!slash) {
				if (strcmp(m, "GET") == 0) return handle_group_detail(st, req, resp, gid);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/join") == 0) {
				if (strcmp(m, "POST") == 0) return handle_group_membership(st, req, resp, gid, 1);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/leave") == 0) {
				if (strcmp(m, "POST") == 0 || strcmp(m, "DELETE") == 0) {
					return handle_group_membership(st, req, resp, gid, 0);
				}
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/roles") == 0) {
				if (strcmp(m, "GET") == 0) return handle_group_roles(st, req, resp, gid);
				if (strcmp(m, "POST") == 0) return handle_group_roles_create(st, req, resp, gid);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strncmp(slash, "/roles/", 7) == 0 && slash[7] && !strchr(slash + 7, '/')) {
				int64_t role_id = 0;
				if (!parse_positive_i64(slash + 7, &role_id)) {
					hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid role id\"}\n");
					return 1;
				}
				if (strcmp(m, "PATCH") == 0 || strcmp(m, "PUT") == 0) {
					return handle_group_role_update(st, req, resp, gid, role_id);
				}
				if (strcmp(m, "DELETE") == 0) {
					return handle_group_role_delete(st, req, resp, gid, role_id);
				}
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/members") == 0) {
				if (strcmp(m, "GET") == 0 || strcmp(m, "PATCH") == 0) return handle_group_members(st, req, resp, gid);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strncmp(slash, "/members/", 9) == 0 && slash[9] && !strchr(slash + 9, '/')) {
				int64_t member_uid = 0;
				if (!parse_positive_i64(slash + 9, &member_uid)) {
					hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid user id\"}\n");
					return 1;
				}
				if (strcmp(m, "PATCH") == 0 || strcmp(m, "PUT") == 0 || strcmp(m, "DELETE") == 0) {
					return handle_group_member_item(st, req, resp, gid, member_uid);
				}
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/wall") == 0) {
				if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) return handle_group_wall(st, req, resp, gid);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strncmp(slash, "/wall/", 6) == 0 && slash[6] && !strchr(slash + 6, '/')) {
				int64_t post_id = 0;
				if (!parse_positive_i64(slash + 6, &post_id)) {
					hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid post id\"}\n");
					return 1;
				}
				if (strcmp(m, "DELETE") == 0) return handle_group_wall_delete(st, req, resp, gid, post_id);
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
			if (strcmp(slash, "/shout") == 0) {
				if (strcmp(m, "PATCH") == 0 || strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) {
					return handle_group_shout(st, req, resp, gid);
				}
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
			}
		}
		return 0;
	}

	// Platform Chat routes (/roblox/chat/*)
	if (is_chat) {
		if (strcmp(p, "/roblox/chat/ws-ticket") == 0) {
			if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) return handle_chat_ws_ticket(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/chat/conversations") == 0) {
			if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) return handle_chat_conversations(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/chat/conversations/", 27) == 0 && p[27]) {
			const char *rest = p + 27;
			const char *slash = strchr(rest, '/');
			if (slash && strcmp(slash, "/messages") == 0) {
				size_t id_len = (size_t)(slash - rest);
				if (id_len > 0 && id_len < 32) {
					char id_buf[32];
					memcpy(id_buf, rest, id_len);
					id_buf[id_len] = '\0';
					int64_t cid = 0;
					if (!parse_positive_i64(id_buf, &cid)) {
						hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid conversation id\"}\n");
						return 1;
					}
				if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) {
					return handle_chat_messages(st, req, resp, cid);
				}
				hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
				return 1;
				}
			}
		}
		return 0;
	}

	// Private Messages routes (/roblox/messages/*)
	if (is_msgs) {
		if (strcmp(p, "/roblox/messages") == 0) {
			if (strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) return handle_private_messages(st, req, resp);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strcmp(p, "/roblox/messages/unread/count") == 0) {
			if (strcmp(m, "GET") == 0) return handle_unread_count(st, req, resp, 0);
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (strncmp(p, "/roblox/messages/", 17) == 0 && p[17]) {
			const char *rest = p + 17;
			const char *slash = strchr(rest, '/');
			if (slash) {
				size_t id_len = (size_t)(slash - rest);
				if (id_len > 0 && id_len < 32) {
					char id_buf[32];
					memcpy(id_buf, rest, id_len);
					id_buf[id_len] = '\0';
					int64_t mid = 0;
					if (!parse_positive_i64(id_buf, &mid)) {
						hw_app_http_resp_set_json(resp, 400, "{\"error\":\"invalid message id\"}\n");
						return 1;
					}
					if (strcmp(slash, "/read") == 0) {
						if (strcmp(m, "POST") == 0) return handle_pm_action(st, req, resp, mid, 0);
						hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
						return 1;
					}
					if (strcmp(slash, "/archive") == 0) {
						if (strcmp(m, "POST") == 0) return handle_pm_action(st, req, resp, mid, 1);
						hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}\n");
						return 1;
					}
				}
			}
		}
		return 0;
	}
	return 0;
}

static int ra_on_reload(void *state, char *err, size_t err_cap) {
	ra_state *st = state;
	if (!st) return 0;
	char fresh[RA_MAX_COOKIE_BYTES];
	size_t fresh_len = 0;
	if (ra_read_cookie_file(st->cookie_path, fresh, sizeof(fresh), &fresh_len, err, err_cap) != 0) {
		ra_secure_zero(fresh, sizeof(fresh));
		return -1;
	}
	pthread_mutex_lock(&st->cookie_mu);
	ra_secure_zero(st->roblosecurity, sizeof(st->roblosecurity));
	memcpy(st->roblosecurity, fresh, fresh_len + 1);
	st->roblosecurity_len = fresh_len;
	pthread_mutex_unlock(&st->cookie_mu);
	ra_secure_zero(fresh, sizeof(fresh));
	HW_INFO("roblox_accounts", "reloaded operator cookie from %s", st->cookie_path);
	return 0;
}

static void ra_destroy(void *state) {
	ra_state *st = state;
	if (!st) return;
	pthread_mutex_lock(&st->cookie_mu);
	ra_secure_zero(st->roblosecurity, sizeof(st->roblosecurity));
	st->roblosecurity_len = 0;
	pthread_mutex_unlock(&st->cookie_mu);
	pthread_mutex_lock(&st->chat_ws_mu);
	ra_secure_zero(st->ws_tickets, sizeof(st->ws_tickets));
	memset(st->chat_ws, 0, sizeof(st->chat_ws));
	pthread_mutex_unlock(&st->chat_ws_mu);
	pthread_mutex_lock(&st->quick_mu);
	ra_secure_zero(st->quick_slots, sizeof(st->quick_slots));
	pthread_mutex_unlock(&st->quick_mu);
	pthread_mutex_lock(&st->otp_mu);
	ra_secure_zero(st->otp_slots, sizeof(st->otp_slots));
	pthread_mutex_unlock(&st->otp_mu);
	ra_secure_zero(st->cred_pepper, sizeof(st->cred_pepper));
	pthread_mutex_destroy(&st->cookie_mu);
	pthread_mutex_destroy(&st->rl_mu);
	pthread_mutex_destroy(&st->chat_ws_mu);
	pthread_mutex_destroy(&st->quick_mu);
	pthread_mutex_destroy(&st->otp_mu);
	free(st);
}

// ---- Cross-module session lookup API ----------------------------------------------------------

int hw_roblox_accounts_lookup_session(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                                      char *err, size_t err_cap) {
	if (!req || !out) return 0;
	memset(out, 0, sizeof(*out));
	if (!pg || !pg->ops || !pg->ops->exec_params) {
		if (err && err_cap) snprintf(err, err_cap, "postgres pool not configured");
		return -1;
	}

	char token[128];
	if (!extract_session_token(req, token)) return 0;
	char token_hash[65];
	sha256_hex(token, strlen(token), token_hash);
	ra_secure_zero(token, sizeof(token));

	char now_s[32];
	snprintf(now_s, sizeof(now_s), "%" PRId64, (int64_t)time(NULL));
	const char *params[2] = {token_hash, now_s};
	hw_app_pg_result res = {0};
	int qrc = pg_exec(pg,
	                  "SELECT s.session_id, s.account_id, s.username, s.display_name, s.avatar_url, "
	                  "       s.created_at, s.expires_at, s.is_admin, s.ua_hash, "
	                  "       COALESCE(a.is_guest, FALSE), COALESCE(a.guest_gender, 0), "
	                  "       COALESCE(a.is_admin, s.is_admin, FALSE) "
	                  "FROM roblox_sessions s "
	                  "LEFT JOIN roblox_accounts a ON a.account_id = s.account_id "
	                  "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > $2::bigint "
	                  "  AND COALESCE(a.enabled, TRUE) = TRUE LIMIT 1",
	                  2, params, &res);
	ra_secure_zero(token_hash, sizeof(token_hash));
	if (qrc != 0) {
		if (err && err_cap) snprintf(err, err_cap, "session lookup failed: %s", res.err);
		pg_result_free(&res);
		return -1;
	}
	if (res.row_count != 1 || res.rows[0].col_count < 12) {
		pg_result_free(&res);
		return 0;
	}

	if (res.rows[0].cols[0]) snprintf(out->session_id, sizeof(out->session_id), "%s", res.rows[0].cols[0]);
	out->account_id = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
	if (res.rows[0].cols[2]) snprintf(out->username, sizeof(out->username), "%s", res.rows[0].cols[2]);
	if (res.rows[0].cols[3]) snprintf(out->display_name, sizeof(out->display_name), "%s", res.rows[0].cols[3]);
	if (res.rows[0].cols[4]) snprintf(out->thumbnail, sizeof(out->thumbnail), "%s", res.rows[0].cols[4]);
	out->created_at = res.rows[0].cols[5] ? strtoll(res.rows[0].cols[5], NULL, 10) : 0;
	out->expires_at = res.rows[0].cols[6] ? strtoll(res.rows[0].cols[6], NULL, 10) : 0;
	const char *admin_col = (res.rows[0].cols[11] && res.rows[0].cols[11][0]) ? res.rows[0].cols[11] : res.rows[0].cols[7];
	out->is_admin = (admin_col && (admin_col[0] == 't' || admin_col[0] == '1')) ? 1 : 0;
	out->is_guest = (res.rows[0].cols[9] && (res.rows[0].cols[9][0] == 't' || res.rows[0].cols[9][0] == '1')) ? 1 : 0;
	out->guest_gender = res.rows[0].cols[10] ? (int)strtol(res.rows[0].cols[10], NULL, 10) : 0;
	pg_result_free(&res);
	return 1;
}

hw_roblox_session_lookup_fn hw_roblox_account_session_lookup(void) {
	return hw_roblox_accounts_lookup_session;
}

void hw_roblox_accounts_set_fetcher(void *state, hw_roblox_fetch_profile_fn fn, void *ud) {
	ra_state *st = state;
	if (!st) return;
	st->fetch_fn = fn;
	st->fetch_ud = ud;
}

static const hw_app_module K_ROBLOX_ACCOUNTS_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_accounts",
    .default_mounts = {"/roblox/account", "/roblox/social", "/roblox/avatar", "/roblox/groups", "/roblox/chat",
                       "/roblox/messages", "/v1/login", "/otp-service"},
    .default_mount_count = 8,
    .init = ra_init,
    .on_http = ra_on_http,
    .on_ws = ra_on_ws,
    .allow_domain = NULL,
    .on_reload = ra_on_reload,
    .destroy = ra_destroy,
};

const hw_app_module *hw_app_roblox_accounts_v1(void) {
	return &K_ROBLOX_ACCOUNTS_MODULE;
}
