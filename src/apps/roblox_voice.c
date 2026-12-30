/*
 * apps/roblox_voice.c - Pure-C11 Cloudflare Realtime SFU + TURN voice backend for Roblox.
 *
 * Uses lazy dlopen("libcurl.so.4") with zero compile-time third-party dependencies so the
 * core holyWisp binary builds cleanly everywhere. Falls back cleanly to Cloudflare STUN
 * (`stun:stun.cloudflare.com:3478`) when TURN credentials are unset or unreachable.
 */
#include "roblox_voice.h"

#include "holywisp/sys.h"

#include "roblox_party.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define RV_DEFAULT_CF_CREDS_FILE   "/home/dev/.config/kewl/voice-cloudflare.env"
#define RV_DEFAULT_TURN_CREDS_FILE "/home/dev/.config/kewl/voice-turn.env"
#define RV_CF_BASE_URL             "https://rtc.live.cloudflare.com/v1"
#define RV_HTTP_TIMEOUT_MS         8000L
#define RV_TURN_TIMEOUT_MS         3500L
#define RV_MAX_RESP_BYTES       (256u * 1024u)
#define RV_PEER_TTL_SEC         300
#define RV_CALL_RINGING_TTL_SEC 300
#define RV_CALL_ACTIVE_TTL_SEC  3600

// ---- Runtime dlopen(libcurl) ABI (zero compile-time third-party header dependency) ------------

typedef void rv_curl;
typedef struct rv_curl_slist rv_curl_slist;
typedef size_t (*rv_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	RV_CURLE_OK = 0,
	RV_CURLOPT_WRITEDATA = 10001,
	RV_CURLOPT_URL = 10002,
	RV_CURLOPT_POSTFIELDS = 10015,
	RV_CURLOPT_HTTPHEADER = 10023,
	RV_CURLOPT_CUSTOMREQUEST = 10036,
	RV_CURLOPT_FOLLOWLOCATION = 52,
	RV_CURLOPT_SSL_VERIFYPEER = 64,
	RV_CURLOPT_SSL_VERIFYHOST = 81,
	RV_CURLOPT_NOSIGNAL = 99,
	RV_CURLOPT_TIMEOUT_MS = 155,
	RV_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RV_CURLOPT_WRITEFUNCTION = 20011,
	RV_CURLOPT_POSTFIELDSIZE_LARGE = 30120,
	RV_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rv_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	rv_curl *(*easy_init)(void);
	void (*easy_cleanup)(rv_curl *c);
	int (*easy_setopt)(rv_curl *c, int opt, ...);
	int (*easy_perform)(rv_curl *c);
	int (*easy_getinfo)(rv_curl *c, int info, ...);
	rv_curl_slist *(*slist_append)(rv_curl_slist *list, const char *str);
	void (*slist_free_all)(rv_curl_slist *list);
} rv_curl_api;

static rv_curl_api g_rv_curl;
static pthread_once_t g_rv_curl_once = PTHREAD_ONCE_INIT;

static void rv_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rv_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                    \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_rv_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_rv_curl.field, &p_, sizeof(g_rv_curl.field)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	LOAD_SYM(slist_append, curl_slist_append);
	LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef LOAD_SYM
	g_rv_curl.handle = h;
	(void)g_rv_curl.global_init(3L);
	g_rv_curl.loaded = 1;
}

static int rv_curl_ready(void) {
	pthread_once(&g_rv_curl_once, rv_curl_load_once);
	return g_rv_curl.loaded == 1;
}

static size_t rv_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	hw_buf *b = (hw_buf *)userdata;
	if (!b || !ptr) return 0;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t add = size * nmemb;
	if (add > RV_MAX_RESP_BYTES || b->len > RV_MAX_RESP_BYTES - add) return 0;
	if (hw_buf_append(b, ptr, add) != 0) return 0;
	return add;
}

// ---- Credentials & room state -----------------------------------------------------------------

typedef struct rv_creds {
	int loaded;
	int override_active;
	char app_id[128];
	char app_secret[512];
	char turn_key_id[128];
	char turn_api_token[512];
} rv_creds;

typedef struct rv_peer {
	int active;
	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	int64_t user_id;
	char display_name[64];
	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	char track_name[HW_ROBLOX_VOICE_TRACK_LEN];
	char mid[HW_ROBLOX_VOICE_MID_LEN];
	int muted;
	int deafened;
	int speaking;
	int has_pos;
	double x;
	double y;
	double z;
	double volume;
	int64_t last_seen_sec;
} rv_peer;

typedef enum rv_call_status {
	RV_CALL_RINGING = 0,
	RV_CALL_ACTIVE = 1
} rv_call_status;

typedef struct rv_call_participant {
	int64_t user_id;
	char display_name[64];
	int joined;
} rv_call_participant;

typedef struct rv_call_session {
	int active;
	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	int64_t caller_user_id;
	int is_group;
	rv_call_status status;
	rv_call_participant participants[HW_ROBLOX_VOICE_MAX_CALL_PARTICIPANTS];
	size_t participant_count;
	int64_t created_at_sec;
	int64_t updated_at_sec;
} rv_call_session;

static pthread_mutex_t g_rv_mu = PTHREAD_MUTEX_INITIALIZER;
static rv_creds g_rv_creds;
static rv_peer g_rv_peers[HW_ROBLOX_VOICE_MAX_PEERS];
static rv_call_session g_rv_calls[HW_ROBLOX_VOICE_MAX_CALLS];
static uint64_t g_rv_call_seq = 0;
static hw_roblox_voice_http_fn g_rv_http_hook = NULL;
static void *g_rv_http_hook_ud = NULL;

static int64_t rv_now_sec(void) {
	return (int64_t)time(NULL);
}

static void rv_copy_trimmed(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	dst[0] = '\0';
	if (!src) return;
	while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
	size_t n = strlen(src);
	while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t' || src[n - 1] == '\r' || src[n - 1] == '\n')) n--;
	if (n >= 2 && ((src[0] == '"' && src[n - 1] == '"') || (src[0] == '\'' && src[n - 1] == '\''))) {
		src++;
		n -= 2;
	}
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void rv_load_env_file(const char *path, const char *k1, char *v1, size_t c1, const char *k2, char *v2,
                             size_t c2) {
	if (!path || !path[0]) return;
	FILE *fp = fopen(path, "r");
	if (!fp) return;
	char line[1024];
	while (fgets(line, sizeof(line), fp)) {
		size_t llen = strlen(line);
		if (llen > 0 && line[llen - 1] != '\n' && !feof(fp)) {
			int ch;
			while ((ch = fgetc(fp)) != EOF && ch != '\n') {
			}
			continue;
		}
		char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		if (*p == '#' || *p == '\0' || *p == '\r' || *p == '\n') continue;
		char *eq = strchr(p, '=');
		if (!eq) continue;
		*eq = '\0';
		char key[128];
		rv_copy_trimmed(p, key, sizeof(key));
		if (k1 && v1 && !v1[0] && strcmp(key, k1) == 0) {
			rv_copy_trimmed(eq + 1, v1, c1);
		} else if (k2 && v2 && !v2[0] && strcmp(key, k2) == 0) {
			rv_copy_trimmed(eq + 1, v2, c2);
		}
	}
	fclose(fp);
}

static void rv_load_creds_locked(void) {
	if (g_rv_creds.loaded) return;
	g_rv_creds.loaded = 1;
	if (g_rv_creds.override_active) return;

	const char *app_id = getenv("ROBLOX_CF_CALLS_APP_ID");
	const char *app_secret = getenv("ROBLOX_CF_CALLS_APP_SECRET");
	const char *turn_key_id = getenv("ROBLOX_CF_TURN_KEY_ID");
	const char *turn_token = getenv("ROBLOX_CF_TURN_API_TOKEN");

	if (app_id && app_id[0]) rv_copy_trimmed(app_id, g_rv_creds.app_id, sizeof(g_rv_creds.app_id));
	if (app_secret && app_secret[0]) rv_copy_trimmed(app_secret, g_rv_creds.app_secret, sizeof(g_rv_creds.app_secret));
	if (turn_key_id && turn_key_id[0])
		rv_copy_trimmed(turn_key_id, g_rv_creds.turn_key_id, sizeof(g_rv_creds.turn_key_id));
	if (turn_token && turn_token[0])
		rv_copy_trimmed(turn_token, g_rv_creds.turn_api_token, sizeof(g_rv_creds.turn_api_token));

	if (!g_rv_creds.app_id[0] || !g_rv_creds.app_secret[0]) {
		const char *cf_file = getenv("ROBLOX_CF_CREDS_FILE");
		if (!cf_file || !cf_file[0]) cf_file = RV_DEFAULT_CF_CREDS_FILE;
		rv_load_env_file(cf_file, "APP_ID", g_rv_creds.app_id, sizeof(g_rv_creds.app_id), "APP_SECRET",
		                 g_rv_creds.app_secret, sizeof(g_rv_creds.app_secret));
	}
	if (!g_rv_creds.turn_key_id[0] || !g_rv_creds.turn_api_token[0]) {
		const char *turn_file = getenv("ROBLOX_CF_TURN_CREDS_FILE");
		if (!turn_file || !turn_file[0]) turn_file = RV_DEFAULT_TURN_CREDS_FILE;
		rv_load_env_file(turn_file, "TURN_KEY_ID", g_rv_creds.turn_key_id, sizeof(g_rv_creds.turn_key_id),
		                 "TURN_KEY_API_TOKEN", g_rv_creds.turn_api_token, sizeof(g_rv_creds.turn_api_token));
	}
}

static void rv_get_creds(rv_creds *out) {
	pthread_mutex_lock(&g_rv_mu);
	rv_load_creds_locked();
	*out = g_rv_creds;
	pthread_mutex_unlock(&g_rv_mu);
}

static int rv_is_safe_token(const char *s, size_t max_len) {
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

// ---- Outgoing HTTPS helper (test hook or lazy libcurl) ----------------------------------------

static int rv_http_request(const char *method, const char *url, const char *bearer_token, const char *json_body,
                           size_t body_len, long timeout_ms, long *status_out, hw_buf *resp_out) {
	if (status_out) *status_out = 0;
	if (!method || !url || !resp_out) return -1;

	pthread_mutex_lock(&g_rv_mu);
	hw_roblox_voice_http_fn hook = g_rv_http_hook;
	void *hook_ud = g_rv_http_hook_ud;
	pthread_mutex_unlock(&g_rv_mu);

	if (hook) {
		return hook(hook_ud, method, url, bearer_token, json_body, body_len, status_out, resp_out);
	}
	if (!rv_curl_ready()) return -1;

	rv_curl *c = g_rv_curl.easy_init();
	if (!c) return -1;

	rv_curl_slist *hdrs = NULL;
	hdrs = g_rv_curl.slist_append(hdrs, "Content-Type: application/json");
	hdrs = g_rv_curl.slist_append(hdrs, "User-Agent: holywisp-roblox-voice/1.0");
	if (bearer_token && bearer_token[0]) {
		for (const char *bp = bearer_token; *bp; bp++) {
			if (*bp == '\r' || *bp == '\n') {
				if (hdrs) g_rv_curl.slist_free_all(hdrs);
				g_rv_curl.easy_cleanup(c);
				return -1;
			}
		}
		char auth[640];
		int an = snprintf(auth, sizeof(auth), "Authorization: Bearer %s", bearer_token);
		if (an <= 0 || (size_t)an >= sizeof(auth)) {
			if (hdrs) g_rv_curl.slist_free_all(hdrs);
			g_rv_curl.easy_cleanup(c);
			return -1;
		}
		hdrs = g_rv_curl.slist_append(hdrs, auth);
	}

	g_rv_curl.easy_setopt(c, RV_CURLOPT_URL, url);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_CUSTOMREQUEST, method);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_HTTPHEADER, hdrs);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_WRITEFUNCTION, rv_curl_write_cb);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_WRITEDATA, resp_out);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_FOLLOWLOCATION, 0L);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_NOSIGNAL, 1L);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_SSL_VERIFYPEER, 1L);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_SSL_VERIFYHOST, 2L);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_CONNECTTIMEOUT_MS, timeout_ms);
	g_rv_curl.easy_setopt(c, RV_CURLOPT_TIMEOUT_MS, timeout_ms);
	if (json_body && body_len > 0) {
		g_rv_curl.easy_setopt(c, RV_CURLOPT_POSTFIELDS, json_body);
		g_rv_curl.easy_setopt(c, RV_CURLOPT_POSTFIELDSIZE_LARGE, (long long)body_len);
	}

	int rc = g_rv_curl.easy_perform(c);
	long code = 0;
	if (rc == RV_CURLE_OK) {
		(void)g_rv_curl.easy_getinfo(c, RV_CURLINFO_RESPONSE_CODE, &code);
	}
	if (status_out) *status_out = code;
	if (hdrs) g_rv_curl.slist_free_all(hdrs);
	g_rv_curl.easy_cleanup(c);
	return (rc == RV_CURLE_OK) ? 0 : -1;
}

// ---- Minimal JSON & query helpers -------------------------------------------------------------

static int rv_buf_printf(hw_buf *b, const char *fmt, ...) {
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

static int rv_buf_push(hw_buf *b, char ch) {
	return hw_buf_append_u8(b, (uint8_t)ch);
}

static int rv_buf_json_str(hw_buf *b, const char *s) {
	if (rv_buf_push(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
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
		} else if (c < 0x20 || c == 0x7Fu) {
			char esc[8];
			snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
			if (hw_buf_append(b, esc, 6) != 0) return -1;
		} else {
			if (rv_buf_push(b, (char)c) != 0) return -1;
		}
	}
	return rv_buf_push(b, '"');
}

static void rv_add_cors_headers(hw_app_http_resp *resp) {
	if (!resp) return;
	static const char *const k_hdrs[] = {
	    "Access-Control-Allow-Origin: *",
	    "Access-Control-Allow-Methods: GET, HEAD, POST, PUT, OPTIONS",
	    "Access-Control-Allow-Headers: Content-Type, Authorization",
	    "Cache-Control: no-store",
	};
	for (size_t i = 0; i < sizeof(k_hdrs) / sizeof(k_hdrs[0]); i++) {
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", k_hdrs[i]);
		}
	}
}

static int rv_send_json(hw_app_http_resp *resp, int status, const char *data, size_t len, int is_head) {
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	rv_add_cors_headers(resp);
	if (is_head) {
		resp->head_content_length = (uint64_t)len;
		return 1;
	}
	if (len > 0 && hw_app_http_resp_set_body(resp, data, len) != 0) return -1;
	return 1;
}

static int rv_send_static_json(hw_app_http_resp *resp, int status, const char *json, int is_head) {
	return rv_send_json(resp, status, json, json ? strlen(json) : 0, is_head);
}

static int rv_send_405(hw_app_http_resp *resp, const char *allow_methods, int is_head) {
	if (resp && allow_methods && resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Allow: %s", allow_methods);
	}
	return rv_send_static_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}", is_head);
}

static void rv_sanitize_display_name(char *s) {
	if (!s) return;
	for (char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20u || c == 0x7Fu) *p = ' ';
	}
}

static int rv_send_options(hw_app_http_resp *resp) {
	resp->status = 204;
	rv_add_cors_headers(resp);
	return 1;
}

static const char *rv_json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int rv_json_find_key(const char *json, size_t len, const char *key, const char **val_out) {
	if (!json || len == 0 || !key || !val_out) return 0;
	const char *p = json;
	const char *end = json + len;
	p = rv_json_skip_ws(p, end);
	if (p >= end || *p != '{') return 0;
	p++;
	size_t klen = strlen(key);
	int depth = 0;
	while (p < end) {
		p = rv_json_skip_ws(p, end);
		if (p >= end) break;
		if (*p == '}') return 0;
		if (*p != '"') {
			p++;
			continue;
		}
		const char *ks = p + 1;
		p = ks;
		while (p < end && *p != '"') {
			if (*p == '\\' && p + 1 < end) p++;
			p++;
		}
		if (p >= end) return 0;
		size_t cur_klen = (size_t)(p - ks);
		p++;
		p = rv_json_skip_ws(p, end);
		if (p >= end || *p != ':') continue;
		p++;
		p = rv_json_skip_ws(p, end);
		if (depth == 0 && cur_klen == klen && memcmp(ks, key, klen) == 0) {
			*val_out = p;
			return 1;
		}
		// Skip value to next top-level sibling.
		if (p < end && (*p == '{' || *p == '[')) {
			int sub = 1;
			p++;
			while (p < end && sub > 0) {
				if (*p == '"') {
					p++;
					while (p < end && *p != '"') {
						if (*p == '\\' && p + 1 < end) p++;
						p++;
					}
					if (p < end) p++;
				} else if (*p == '{' || *p == '[') {
					sub++;
					p++;
				} else if (*p == '}' || *p == ']') {
					sub--;
					p++;
				} else {
					p++;
				}
			}
		} else if (p < end && *p == '"') {
			p++;
			while (p < end && *p != '"') {
				if (*p == '\\' && p + 1 < end) p++;
				p++;
			}
			if (p < end) p++;
		} else {
			while (p < end && *p != ',' && *p != '}') p++;
		}
		p = rv_json_skip_ws(p, end);
		if (p < end && *p == ',') p++;
	}
	return 0;
}

static int rv_hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

static int rv_json_get_str_impl(const char *json, size_t len, const char *key, char *out, size_t cap,
                                int reject_trunc) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v >= end || *v != '"') return 0;
	v++;
	size_t o = 0;
	int truncated = 0;
	while (v < end && *v != '"') {
		if (*v == '\\') {
			if (v + 1 >= end) return 0;
			v++;
			char ch = *v;
			if (ch == 'u' && v + 4 < end) {
				int h0 = rv_hex_val(v[1]);
				int h1 = rv_hex_val(v[2]);
				int h2 = rv_hex_val(v[3]);
				int h3 = rv_hex_val(v[4]);
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return 0;
				unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				v += 5;
				if (cp == 0) return 0;
				if (cp < 0x80u) {
					if (o + 1 < cap)
						out[o++] = (char)cp;
					else
						truncated = 1;
				} else if (cp < 0x800u) {
					if (o + 2 < cap) {
						out[o++] = (char)(0xC0u | (cp >> 6));
						out[o++] = (char)(0x80u | (cp & 0x3Fu));
					} else {
						truncated = 1;
					}
				} else {
					if (o + 3 < cap) {
						out[o++] = (char)(0xE0u | (cp >> 12));
						out[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
						out[o++] = (char)(0x80u | (cp & 0x3Fu));
					} else {
						truncated = 1;
					}
				}
				continue;
			}
			if (ch == 'n')
				ch = '\n';
			else if (ch == 'r')
				ch = '\r';
			else if (ch == 't')
				ch = '\t';
			else if (ch == 'b')
				ch = '\b';
			else if (ch == 'f')
				ch = '\f';
			if (o + 1 < cap)
				out[o++] = ch;
			else
				truncated = 1;
			v++;
			continue;
		}
		if (o + 1 < cap)
			out[o++] = *v;
		else
			truncated = 1;
		v++;
	}
	if (v >= end) return 0;
	if (reject_trunc && truncated) {
		out[0] = '\0';
		return 0;
	}
	out[o] = '\0';
	return 1;
}

static int rv_json_get_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	return rv_json_get_str_impl(json, len, key, out, cap, 0);
}

static int rv_json_get_str_exact(const char *json, size_t len, const char *key, char *out, size_t cap) {
	return rv_json_get_str_impl(json, len, key, out, cap, 1);
}

static int rv_json_get_raw_obj(const char *json, size_t len, const char *key, const char **start_out, size_t *len_out) {
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v >= end || *v != '{') return 0;
	const char *s = v++;
	int depth = 1;
	while (v < end && depth > 0) {
		if (*v == '"') {
			v++;
			while (v < end && *v != '"') {
				if (*v == '\\' && v + 1 < end) v++;
				v++;
			}
			if (v < end) v++;
		} else if (*v == '{' || *v == '[') {
			depth++;
			v++;
		} else if (*v == '}' || *v == ']') {
			depth--;
			v++;
		} else {
			v++;
		}
	}
	if (depth != 0 || *(v - 1) != '}') return 0;
	*start_out = s;
	*len_out = (size_t)(v - s);
	return 1;
}

static int rv_json_get_raw_array(const char *json, size_t len, const char *key, const char **start_out,
                                 size_t *len_out) {
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	const char *end = json + len;
	if (v >= end || *v != '[') return 0;
	const char *s = v++;
	int depth = 1;
	while (v < end && depth > 0) {
		if (*v == '"') {
			v++;
			while (v < end && *v != '"') {
				if (*v == '\\' && v + 1 < end) v++;
				v++;
			}
			if (v < end) v++;
		} else if (*v == '[' || *v == '{') {
			depth++;
			v++;
		} else if (*v == ']' || *v == '}') {
			depth--;
			v++;
		} else {
			v++;
		}
	}
	if (depth != 0 || *(v - 1) != ']') return 0;
	*start_out = s;
	*len_out = (size_t)(v - s);
	return 1;
}

static int rv_json_is_delim(char c) {
	return c == '\0' || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == '}' || c == ']';
}

static int rv_json_get_bool(const char *json, size_t len, const char *key, int *out) {
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	size_t rem = (size_t)((json + len) - v);
	if (rem >= 4 && memcmp(v, "true", 4) == 0 && (rem == 4 || rv_json_is_delim(v[4]))) {
		if (out) *out = 1;
		return 1;
	}
	if (rem >= 5 && memcmp(v, "false", 5) == 0 && (rem == 5 || rv_json_is_delim(v[5]))) {
		if (out) *out = 0;
		return 1;
	}
	return 0;
}

static int rv_json_get_double(const char *json, size_t len, const char *key, double *out) {
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	char buf[64];
	size_t rem = (size_t)((json + len) - v);
	if (rem >= sizeof(buf)) rem = sizeof(buf) - 1;
	memcpy(buf, v, rem);
	buf[rem] = '\0';
	char *endp = NULL;
	double d = strtod(buf, &endp);
	if (endp == buf || !rv_json_is_delim(*endp) || !isfinite(d)) return 0;
	if (out) *out = d;
	return 1;
}

static int rv_json_get_i64(const char *json, size_t len, const char *key, int64_t *out) {
	const char *v = NULL;
	if (!rv_json_find_key(json, len, key, &v)) return 0;
	char buf[64];
	size_t rem = (size_t)((json + len) - v);
	if (rem >= sizeof(buf)) rem = sizeof(buf) - 1;
	memcpy(buf, v, rem);
	buf[rem] = '\0';
	char *endp = NULL;
	long long n = strtoll(buf, &endp, 10);
	if (endp == buf || !rv_json_is_delim(*endp)) return 0;
	if (out) *out = (int64_t)n;
	return 1;
}

static int rv_validate_sdp_obj(const char *sdp_obj, size_t sdp_len, int expect_offer) {
	if (!sdp_obj || sdp_len < 2 || sdp_len > 65536u) return 0;
	char sdp_type[24];
	if (!rv_json_get_str(sdp_obj, sdp_len, "type", sdp_type, sizeof(sdp_type))) return 0;
	if (expect_offer) {
		if (strcmp(sdp_type, "offer") != 0) return 0;
	} else {
		if (strcmp(sdp_type, "answer") != 0 && strcmp(sdp_type, "pranswer") != 0) return 0;
	}
	const char *v = NULL;
	if (!rv_json_find_key(sdp_obj, sdp_len, "sdp", &v)) return 0;
	const char *end = sdp_obj + sdp_len;
	if (v >= end || *v != '"') return 0;
	v++;
	char head[4] = {0, 0, 0, 0};
	size_t head_n = 0;
	size_t raw_n = 0;
	while (v < end && *v != '"') {
		unsigned char ch = (unsigned char)*v;
		if (ch < 0x20u || ch == 0x7Fu) return 0;
		if (ch == '\\') {
			if (v + 1 >= end) return 0;
			v++;
			char esc = *v;
			char dec = esc;
			if (esc == 'n')
				dec = '\n';
			else if (esc == 'r')
				dec = '\r';
			else if (esc == 't')
				dec = '\t';
			else if (esc == 'u') {
				if (v + 4 >= end) return 0;
				int h0 = rv_hex_val(v[1]);
				int h1 = rv_hex_val(v[2]);
				int h2 = rv_hex_val(v[3]);
				int h3 = rv_hex_val(v[4]);
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return 0;
				unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				if (cp == 0 || (cp < 0x20u && cp != '\r' && cp != '\n' && cp != '\t') || cp == 0x7Fu) return 0;
				dec = (cp < 0x80u) ? (char)cp : '?';
				v += 4;
			} else if (esc != '"' && esc != '\\' && esc != '/') {
				return 0;
			}
			if (head_n < 4) head[head_n++] = dec;
			raw_n++;
			v++;
			continue;
		}
		if (head_n < 4) head[head_n++] = (char)ch;
		raw_n++;
		v++;
	}
	if (v >= end || raw_n < 3 || raw_n > 65536u) return 0;
	if (head[0] != 'v' || head[1] != '=' || head[2] != '0') return 0;
	if (head_n >= 4 && head[3] != '\r' && head[3] != '\n') return 0;
	return 1;
}

static int rv_query_get(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !key || !out || cap == 0) return 0;
	out[0] = '\0';
	size_t klen = strlen(key);
	const char *p = query;
	while (*p == '?') p++;
	while (*p) {
		if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
			p += klen + 1;
			size_t o = 0;
			while (*p && *p != '&' && o + 1 < cap) {
				if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
					char hx[3] = {p[1], p[2], '\0'};
					long ch = strtol(hx, NULL, 16);
					if (ch <= 0) {
						out[0] = '\0';
						return 0;
					}
					out[o++] = (char)ch;
					p += 3;
				} else if (*p == '+') {
					out[o++] = ' ';
					p++;
				} else {
					out[o++] = *p++;
				}
			}
			if (*p && *p != '&') {
				out[0] = '\0';
				return 0;
			}
			out[o] = '\0';
			return 1;
		}
		p = strchr(p, '&');
		if (!p) break;
		p++;
	}
	return 0;
}

static void rv_normalize_place_room(char *out, size_t cap) {
	if (!out || !out[0] || cap < 8) return;
	char *endp = NULL;
	long long v = strtoll(out, &endp, 10);
	if (endp && endp != out && *endp == '\0' && v > 0) {
		snprintf(out, cap, "place-%" PRId64, (int64_t)v);
	}
}

static void rv_extract_room_id(const char *body, size_t body_len, const char *query, char *out, size_t cap) {
	out[0] = '\0';
	if (body && body_len > 0) {
		if (rv_json_get_str_exact(body, body_len, "roomId", out, cap) && out[0]) return;
		if (rv_json_get_str_exact(body, body_len, "jobId", out, cap) && out[0]) return;
		if (rv_json_get_str_exact(body, body_len, "placeId", out, cap) && out[0]) {
			rv_normalize_place_room(out, cap);
			return;
		}
		int64_t pid = 0;
		if (rv_json_get_i64(body, body_len, "placeId", &pid) && pid > 0) {
			snprintf(out, cap, "place-%" PRId64, pid);
			return;
		}
	}
	if (query && query[0]) {
		if (rv_query_get(query, "roomId", out, cap) && out[0]) return;
		if (rv_query_get(query, "jobId", out, cap) && out[0]) return;
		if (rv_query_get(query, "placeId", out, cap) && out[0]) {
			rv_normalize_place_room(out, cap);
			return;
		}
	}
	snprintf(out, cap, "default");
}

// ---- Pure Cloudflare SFU request serializers (matching kewl/apps/voice/src/cloudflare.ts) -----

int hw_roblox_voice_serialize_publish_req(hw_buf *out, const char *mid, const char *track_name,
                                          const char *sdp_obj_json, size_t sdp_obj_len) {
	if (!out || !mid || !mid[0] || !track_name || !track_name[0] || !sdp_obj_json || sdp_obj_len == 0) return -1;
	if (hw_buf_append(out, "{\"sessionDescription\":", 22) != 0) return -1;
	if (hw_buf_append(out, sdp_obj_json, sdp_obj_len) != 0) return -1;
	if (hw_buf_append(out, ",\"tracks\":[{\"location\":\"local\",\"mid\":", 37) != 0) return -1;
	if (rv_buf_json_str(out, mid) != 0) return -1;
	if (hw_buf_append(out, ",\"trackName\":", 13) != 0) return -1;
	if (rv_buf_json_str(out, track_name) != 0) return -1;
	if (hw_buf_append(out, "}]}", 3) != 0) return -1;
	return 0;
}

int hw_roblox_voice_serialize_subscribe_req(hw_buf *out, const hw_roblox_voice_sub_source *sources, size_t count) {
	if (!out || !sources || count == 0 || count > 64) return -1;
	if (hw_buf_append(out, "{\"tracks\":[", 11) != 0) return -1;
	for (size_t i = 0; i < count; i++) {
		if (!sources[i].session_id || !sources[i].session_id[0] || !sources[i].track_name ||
		    !sources[i].track_name[0]) {
			return -1;
		}
		if (i > 0 && rv_buf_push(out, ',') != 0) return -1;
		if (hw_buf_append(out, "{\"location\":\"remote\",\"sessionId\":", 33) != 0) return -1;
		if (rv_buf_json_str(out, sources[i].session_id) != 0) return -1;
		if (hw_buf_append(out, ",\"trackName\":", 13) != 0) return -1;
		if (rv_buf_json_str(out, sources[i].track_name) != 0) return -1;
		if (rv_buf_push(out, '}') != 0) return -1;
	}
	return hw_buf_append(out, "]}", 2);
}

int hw_roblox_voice_serialize_answer_req(hw_buf *out, const char *sdp_obj_json, size_t sdp_obj_len) {
	if (!out || !sdp_obj_json || sdp_obj_len == 0) return -1;
	if (hw_buf_append(out, "{\"sessionDescription\":", 22) != 0) return -1;
	if (hw_buf_append(out, sdp_obj_json, sdp_obj_len) != 0) return -1;
	return rv_buf_push(out, '}');
}

int hw_roblox_voice_serialize_close_req(hw_buf *out, const char *const *mids, size_t count) {
	if (!out || !mids || count == 0 || count > 64) return -1;
	if (hw_buf_append(out, "{\"force\":true,\"tracks\":[", 24) != 0) return -1;
	for (size_t i = 0; i < count; i++) {
		if (!mids[i] || !mids[i][0]) return -1;
		if (i > 0 && rv_buf_push(out, ',') != 0) return -1;
		if (hw_buf_append(out, "{\"mid\":", 7) != 0) return -1;
		if (rv_buf_json_str(out, mids[i]) != 0) return -1;
		if (rv_buf_push(out, '}') != 0) return -1;
	}
	return hw_buf_append(out, "]}", 2);
}

// ---- Room registry ----------------------------------------------------------------------------

static void rv_prune_stale_locked(int64_t now_sec) {
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		if (g_rv_peers[i].active && g_rv_peers[i].last_seen_sec > 0 &&
		    now_sec - g_rv_peers[i].last_seen_sec > RV_PEER_TTL_SEC) {
			memset(&g_rv_peers[i], 0, sizeof(g_rv_peers[i]));
		}
	}
}

static rv_peer *rv_find_peer_locked(const char *room_id, const char *peer_id) {
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		rv_peer *p = &g_rv_peers[i];
		if (p->active && strcmp(p->room_id, room_id) == 0 && strcmp(p->peer_id, peer_id) == 0) {
			return p;
		}
	}
	return NULL;
}

static rv_peer *rv_upsert_peer_locked(const char *room_id, const char *peer_id, int64_t now_sec) {
	rv_peer *p = rv_find_peer_locked(room_id, peer_id);
	if (p) {
		p->last_seen_sec = now_sec;
		return p;
	}
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		if (!g_rv_peers[i].active) {
			p = &g_rv_peers[i];
			memset(p, 0, sizeof(*p));
			p->active = 1;
			snprintf(p->room_id, sizeof(p->room_id), "%s", room_id);
			snprintf(p->peer_id, sizeof(p->peer_id), "%s", peer_id);
			p->muted = 1;
			p->volume = 1.0;
			p->last_seen_sec = now_sec;
			return p;
		}
	}
	return NULL;
}

static int rv_append_peers_json_locked(hw_buf *out, const char *room_id, size_t *count_out) {
	size_t count = 0;
	if (rv_buf_push(out, '[') != 0) return -1;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		const rv_peer *p = &g_rv_peers[i];
		if (!p->active || strcmp(p->room_id, room_id) != 0) continue;
		if (count > 0 && rv_buf_push(out, ',') != 0) return -1;
		if (hw_buf_append(out, "{\"peerId\":", 10) != 0) return -1;
		if (rv_buf_json_str(out, p->peer_id) != 0) return -1;
		if (rv_buf_printf(out, ",\"userId\":%" PRId64 ",\"displayName\":", p->user_id) != 0) return -1;
		if (rv_buf_json_str(out, p->display_name[0] ? p->display_name : "Player") != 0) return -1;
		if (hw_buf_append(out, ",\"sessionId\":", 13) != 0) return -1;
		if (rv_buf_json_str(out, p->session_id) != 0) return -1;
		if (hw_buf_append(out, ",\"trackName\":", 13) != 0) return -1;
		if (rv_buf_json_str(out, p->track_name) != 0) return -1;
		if (hw_buf_append(out, ",\"mid\":", 7) != 0) return -1;
		if (rv_buf_json_str(out, p->mid) != 0) return -1;
		if (rv_buf_printf(out,
		                  ",\"muted\":%s,\"deafened\":%s,\"speaking\":%s,\"volume\":%.3f,"
		                  "\"hasPos\":%s,\"x\":%.3f,\"y\":%.3f,\"z\":%.3f}",
		                  p->muted ? "true" : "false", p->deafened ? "true" : "false", p->speaking ? "true" : "false",
		                  p->volume, p->has_pos ? "true" : "false", p->x, p->y, p->z) != 0) {
			return -1;
		}
		count++;
	}
	if (rv_buf_push(out, ']') != 0) return -1;
	if (count_out) *count_out = count;
	return 0;
}

// ---- Call session registry --------------------------------------------------------------------

static void rv_clear_room_peers_locked(const char *room_id) {
	if (!room_id || !room_id[0]) return;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		if (g_rv_peers[i].active && strcmp(g_rv_peers[i].room_id, room_id) == 0) {
			memset(&g_rv_peers[i], 0, sizeof(g_rv_peers[i]));
		}
	}
}

static void rv_remove_user_peers_locked(const char *room_id, int64_t user_id) {
	if (!room_id || !room_id[0] || user_id <= 0) return;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		if (g_rv_peers[i].active && strcmp(g_rv_peers[i].room_id, room_id) == 0 && g_rv_peers[i].user_id == user_id) {
			memset(&g_rv_peers[i], 0, sizeof(g_rv_peers[i]));
		}
	}
}

static void rv_prune_stale_calls_locked(int64_t now_sec) {
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_CALLS; i++) {
		rv_call_session *c = &g_rv_calls[i];
		if (!c->active) continue;
		int64_t ttl = (c->status == RV_CALL_RINGING) ? RV_CALL_RINGING_TTL_SEC : RV_CALL_ACTIVE_TTL_SEC;
		if (c->updated_at_sec > 0 && now_sec - c->updated_at_sec > ttl) {
			rv_clear_room_peers_locked(c->room_id);
			memset(c, 0, sizeof(*c));
		}
	}
}

static rv_call_session *rv_find_call_by_id_locked(const char *call_id) {
	if (!call_id || !call_id[0]) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_CALLS; i++) {
		if (g_rv_calls[i].active && strcmp(g_rv_calls[i].call_id, call_id) == 0) {
			return &g_rv_calls[i];
		}
	}
	return NULL;
}

static rv_call_session *rv_find_call_by_room_locked(const char *room_id) {
	if (!room_id || !room_id[0]) return NULL;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_CALLS; i++) {
		if (g_rv_calls[i].active && strcmp(g_rv_calls[i].room_id, room_id) == 0) {
			return &g_rv_calls[i];
		}
	}
	return NULL;
}

static int rv_call_find_participant_idx(const rv_call_session *c, int64_t user_id) {
	if (!c || user_id <= 0) return -1;
	for (size_t i = 0; i < c->participant_count; i++) {
		if (c->participants[i].user_id == user_id) return (int)i;
	}
	return -1;
}

static int rv_call_add_participant(rv_call_session *c, int64_t user_id, const char *display_name, int joined) {
	if (!c || user_id <= 0) return 0;
	int existing = rv_call_find_participant_idx(c, user_id);
	if (existing >= 0) {
		if (joined) c->participants[existing].joined = 1;
		if (display_name && display_name[0]) {
			snprintf(c->participants[existing].display_name, sizeof(c->participants[existing].display_name), "%s",
			         display_name);
			rv_sanitize_display_name(c->participants[existing].display_name);
		}
		return 1;
	}
	if (c->participant_count >= HW_ROBLOX_VOICE_MAX_CALL_PARTICIPANTS) return 0;
	rv_call_participant *pt = &c->participants[c->participant_count++];
	memset(pt, 0, sizeof(*pt));
	pt->user_id = user_id;
	pt->joined = joined ? 1 : 0;
	if (display_name && display_name[0]) {
		snprintf(pt->display_name, sizeof(pt->display_name), "%s", display_name);
		rv_sanitize_display_name(pt->display_name);
	}
	return 1;
}

static const char *rv_call_status_str(rv_call_status st) {
	return (st == RV_CALL_ACTIVE) ? "active" : "ringing";
}

static int rv_append_call_fields_locked(hw_buf *out, const rv_call_session *c) {
	if (hw_buf_append(out, "\"callId\":", 9) != 0) return -1;
	if (rv_buf_json_str(out, c->call_id) != 0) return -1;
	if (hw_buf_append(out, ",\"roomId\":", 10) != 0) return -1;
	if (rv_buf_json_str(out, c->room_id) != 0) return -1;
	if (hw_buf_append(out, ",\"status\":", 10) != 0) return -1;
	if (rv_buf_json_str(out, rv_call_status_str(c->status)) != 0) return -1;
	if (rv_buf_printf(out,
	                  ",\"isGroup\":%s,\"callerUserId\":%" PRId64 ",\"createdAt\":%" PRId64 ",\"updatedAt\":%" PRId64
	                  ",\"participants\":[",
	                  c->is_group ? "true" : "false", c->caller_user_id, c->created_at_sec, c->updated_at_sec) != 0) {
		return -1;
	}
	for (size_t i = 0; i < c->participant_count; i++) {
		const rv_call_participant *pt = &c->participants[i];
		if (i > 0 && rv_buf_push(out, ',') != 0) return -1;
		if (rv_buf_printf(out, "{\"userId\":%" PRId64 ",\"displayName\":", pt->user_id) != 0) return -1;
		if (rv_buf_json_str(out, pt->display_name[0] ? pt->display_name : "Player") != 0) return -1;
		if (rv_buf_printf(out, ",\"joined\":%s}", pt->joined ? "true" : "false") != 0) return -1;
	}
	return rv_buf_push(out, ']');
}

static int rv_extract_call_id(const char *body, size_t body_len, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	if (!body || body_len == 0) return 0;
	if (rv_json_get_str_exact(body, body_len, "callId", out, cap) && out[0]) {
		return rv_is_safe_token(out, 58);
	}
	char room_buf[HW_ROBLOX_VOICE_ID_LEN];
	if (rv_json_get_str_exact(body, body_len, "roomId", room_buf, sizeof(room_buf)) &&
	    strncmp(room_buf, "call:", 5) == 0 && room_buf[5] != '\0') {
		snprintf(out, cap, "%s", room_buf + 5);
		return rv_is_safe_token(out, 58);
	}
	return 0;
}

static void rv_parse_call_participant_array(const char *arr, size_t arr_len, rv_call_session *c) {
	if (!arr || arr_len <= 2 || !c) return;
	const char *p = arr + 1;
	const char *end = arr + arr_len - 1;
	while (p < end && c->participant_count < HW_ROBLOX_VOICE_MAX_CALL_PARTICIPANTS) {
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
		if (p >= end) break;
		if (*p == '{') {
			const char *os = p++;
			int depth = 1;
			while (p < end && depth > 0) {
				if (*p == '"') {
					p++;
					while (p < end && *p != '"') {
						if (*p == '\\' && p + 1 < end) p++;
						p++;
					}
					if (p < end) p++;
				} else if (*p == '{') {
					depth++;
					p++;
				} else if (*p == '}') {
					depth--;
					p++;
				} else {
					p++;
				}
			}
			size_t olen = (size_t)(p - os);
			int64_t uid = 0;
			char dname[64];
			dname[0] = '\0';
			if (rv_json_get_i64(os, olen, "userId", &uid) && uid > 0) {
				(void)rv_json_get_str(os, olen, "displayName", dname, sizeof(dname));
				(void)rv_call_add_participant(c, uid, dname, 0);
			}
		} else if (*p == '"') {
			p++;
			char num_buf[32];
			size_t n = 0;
			int bad = 0;
			while (p < end && *p != '"') {
				if (*p == '\\') {
					bad = 1;
					if (p + 1 < end) p++;
					p++;
					continue;
				}
				if (n + 1 < sizeof(num_buf)) {
					num_buf[n++] = *p;
				} else {
					bad = 1;
				}
				p++;
			}
			if (p < end) p++;
			num_buf[n] = '\0';
			char *endp = NULL;
			long long v = strtoll(num_buf, &endp, 10);
			if (!bad && endp && endp != num_buf && *endp == '\0' && v > 0) {
				(void)rv_call_add_participant(c, (int64_t)v, NULL, 0);
			}
		} else if (isdigit((unsigned char)*p) || *p == '-') {
			char num_buf[32];
			size_t n = 0;
			int bad = 0;
			while (p < end && (isdigit((unsigned char)*p) || *p == '-')) {
				if (n + 1 < sizeof(num_buf)) {
					num_buf[n++] = *p;
				} else {
					bad = 1;
				}
				p++;
			}
			if (p < end && !rv_json_is_delim(*p)) {
				bad = 1;
				while (p < end && !rv_json_is_delim(*p)) p++;
			}
			num_buf[n] = '\0';
			char *endp = NULL;
			long long v = strtoll(num_buf, &endp, 10);
			if (!bad && endp && endp != num_buf && *endp == '\0' && v > 0) {
				(void)rv_call_add_participant(c, (int64_t)v, NULL, 0);
			}
		} else {
			p++;
		}
	}
}

int hw_roblox_voice_user_can_access_call_room(const char *room_id, int64_t user_id) {
	if (!room_id || strncmp(room_id, "call:", 5) != 0) return 1;
	if (user_id <= 0) return 0;
	int64_t now = rv_now_sec();
	int allowed = 0;
	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_room_locked(room_id);
	if (c && rv_call_find_participant_idx(c, user_id) >= 0) {
		allowed = 1;
	}
	pthread_mutex_unlock(&g_rv_mu);
	return allowed;
}

// ---- Endpoint handlers ------------------------------------------------------------------------

static int rv_handle_settings(hw_app_http_resp *resp, int is_head) {
	static const char SETTINGS_JSON[] =
	    "{\"isVoiceEnabled\":true,\"isUserOptIn\":true,\"isVerifiedForVoice\":true,"
	    "\"isUniverseEnabledForVoice\":true,\"isPlaceEnabledForVoice\":true,"
	    "\"isVoiceEnabledForUser\":true,\"isVoiceOn\":true,\"isBanned\":false,\"bannedUntil\":null,"
	    "\"canVerifyAgeForVoice\":false,\"isUserEligible\":true,\"isOptInDisabled\":false,"
	    "\"isAvatarVideoOptIn\":false,\"isAvatarVideoOptInDisabled\":true,\"isAvatarVideoEligible\":false,"
	    "\"voiceEnabled\":true,\"voiceMode\":\"cloudflare-sfu\",\"spatialAudio\":true}";
	return rv_send_static_json(resp, 200, SETTINGS_JSON, is_head);
}

static int rv_handle_user_voice_settings(const char *uid_str, hw_app_http_resp *resp, int is_head) {
	if (!uid_str || !uid_str[0]) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}
	char *endp = NULL;
	long long uid = strtoll(uid_str, &endp, 10);
	if (!endp || endp == uid_str || *endp != '\0' || uid <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}
	char buf[512];
	int n = snprintf(buf, sizeof(buf),
	                 "{\"userId\":%" PRId64 ",\"isVoiceEnabled\":true,\"isUserOptIn\":true,"
	                 "\"isVerifiedForVoice\":true,\"isUniverseEnabledForVoice\":true,"
	                 "\"isPlaceEnabledForVoice\":true,\"isVoiceEnabledForUser\":true,\"isVoiceOn\":true,"
	                 "\"isBanned\":false,\"bannedUntil\":null,\"canVerifyAgeForVoice\":false,"
	                 "\"isUserEligible\":true,\"isOptInDisabled\":false,\"isAvatarVideoOptIn\":false,"
	                 "\"isAvatarVideoOptInDisabled\":true,\"isAvatarVideoEligible\":false}",
	                 (int64_t)uid);
	if (n <= 0 || (size_t)n >= sizeof(buf)) {
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}
	return rv_send_json(resp, 200, buf, (size_t)n, is_head);
}

static uint64_t rv_fnv1a_update(uint64_t h, const char *s) {
	if (!s) return h;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint64_t)*p;
		h *= 1099511628211ULL;
	}
	h ^= 0xFFu;
	h *= 1099511628211ULL;
	return h;
}

static int rv_handle_token(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (req->body && req->body_len > 0) ? (const char *)req->body : NULL;
	size_t body_len = body ? req->body_len : 0;
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	int64_t user_id = 0;
	peer_id[0] = '\0';

	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	if (!rv_is_safe_token(room_id, 63)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_room_id\"}", is_head);
	}
	if (body) {
		const char *pv = NULL;
		if (rv_json_find_key(body, body_len, "peerId", &pv) &&
		    (!rv_json_get_str_exact(body, body_len, "peerId", peer_id, sizeof(peer_id)) ||
		     !rv_is_safe_token(peer_id, 63))) {
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_peer_id\"}", is_head);
		}
		(void)rv_json_get_i64(body, body_len, "userId", &user_id);
	}
	if (!peer_id[0] && req->query && rv_query_get(req->query, "peerId", peer_id, sizeof(peer_id))) {
		if (!rv_is_safe_token(peer_id, 63)) {
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_peer_id\"}", is_head);
		}
	}
	if (user_id <= 0 && req->query) {
		char uid_buf[32];
		if (rv_query_get(req->query, "userId", uid_buf, sizeof(uid_buf))) {
			char *endp = NULL;
			long long v = strtoll(uid_buf, &endp, 10);
			if (endp && endp != uid_buf && *endp == '\0' && v > 0) user_id = (int64_t)v;
		}
	}

	if (!hw_roblox_party_user_can_access_voice_room(room_id, user_id)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, user_id)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	rv_creds creds;
	rv_get_creds(&creds);
	int sfu_configured = (creds.app_id[0] && creds.app_secret[0] && rv_is_safe_token(creds.app_id, 127)) ? 1 : 0;
	int64_t now = rv_now_sec();
	int64_t expires_at = now + HW_ROBLOX_VOICE_TURN_TTL_SEC;

	char num_buf[64];
	snprintf(num_buf, sizeof(num_buf), "%" PRId64 ":%" PRId64, user_id, expires_at);
	uint64_t h1 = 14695981039346656037ULL;
	h1 = rv_fnv1a_update(h1, creds.app_secret);
	h1 = rv_fnv1a_update(h1, room_id);
	h1 = rv_fnv1a_update(h1, peer_id);
	h1 = rv_fnv1a_update(h1, num_buf);
	uint64_t h2 = rv_fnv1a_update(h1 ^ 0x9E3779B97F4A7C15ULL, room_id);

	char token[192];
	snprintf(token, sizeof(token), "hwv1.%s.%" PRId64 ".%016" PRIx64 "%016" PRIx64, room_id, expires_at, h1, h2);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"token\":", 19) == 0 && rv_buf_json_str(&out, token) == 0 &&
	          hw_buf_append(&out, ",\"roomId\":", 10) == 0 && rv_buf_json_str(&out, room_id) == 0 &&
	          hw_buf_append(&out, ",\"peerId\":", 10) == 0 && rv_buf_json_str(&out, peer_id) == 0 &&
	          rv_buf_printf(&out,
	                        ",\"userId\":%" PRId64 ",\"expiresIn\":%d,\"expiresAt\":%" PRId64
	                        ",\"voiceMode\":\"cloudflare-sfu\",\"sfuConfigured\":%s"
	                        ",\"iceUrl\":\"/v1/voice/ice\",\"joinUrl\":\"/v1/voice/join\"}",
	                        user_id, HW_ROBLOX_VOICE_TURN_TTL_SEC, expires_at, sfu_configured ? "true" : "false") == 0);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_ice_servers_have_valid_url(const char *json, size_t len) {
	if (!json || len < 4) return 0;
	const char *p = json;
	const char *end = json + len;
	while (p < end) {
		if (*p != '"') {
			p++;
			continue;
		}
		const char *s = ++p;
		while (p < end && *p != '"') {
			if (*p == '\\' && p + 1 < end) p++;
			p++;
		}
		if (p >= end) return 0;
		size_t slen = (size_t)(p - s);
		if ((slen > 5 && memcmp(s, "stun:", 5) == 0) || (slen > 6 && memcmp(s, "stuns:", 6) == 0) ||
		    (slen > 5 && memcmp(s, "turn:", 5) == 0) || (slen > 6 && memcmp(s, "turns:", 6) == 0)) {
			return 1;
		}
		p++;
	}
	return 0;
}

static int rv_handle_ice(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int ttl = HW_ROBLOX_VOICE_TURN_TTL_SEC;
	if (req && req->query && req->query[0]) {
		char ttl_buf[16];
		if (rv_query_get(req->query, "ttl", ttl_buf, sizeof(ttl_buf))) {
			char *endp = NULL;
			long long v = strtoll(ttl_buf, &endp, 10);
			if (endp && *endp == '\0' && v >= 60 && v <= 86400) {
				ttl = (int)v;
			}
		}
	}
	if (req && req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_VOICE_MAX_BODY) {
		int64_t bv = 0;
		if (rv_json_get_i64((const char *)req->body, req->body_len, "ttl", &bv) && bv >= 60 && bv <= 86400) {
			ttl = (int)bv;
		}
	}

	rv_creds creds;
	rv_get_creds(&creds);

	if (creds.turn_key_id[0] && creds.turn_api_token[0] && rv_is_safe_token(creds.turn_key_id, 127)) {
		char url[384];
		int un = snprintf(url, sizeof(url), "%s/turn/keys/%s/credentials/generate-ice-servers", RV_CF_BASE_URL,
		                  creds.turn_key_id);
		if (un > 0 && (size_t)un < sizeof(url)) {
			char body[48];
			int bn = snprintf(body, sizeof(body), "{\"ttl\":%d}", ttl);
			if (bn <= 0 || (size_t)bn >= sizeof(body)) bn = 0;
			hw_buf cf_resp;
			hw_buf_init(&cf_resp);
			long status = 0;
			int rc = bn > 0 ? rv_http_request("POST", url, creds.turn_api_token, body, (size_t)bn, RV_TURN_TIMEOUT_MS,
			                                  &status, &cf_resp)
			                : -1;
			if (rc == 0 && status >= 200 && status < 300 && cf_resp.len > 0) {
				const char *arr = NULL;
				size_t arr_len = 0;
				const char *obj = NULL;
				size_t obj_len = 0;
				if (rv_json_get_raw_array((const char *)cf_resp.data, cf_resp.len, "iceServers", &arr, &arr_len)) {
					const char *inner = rv_json_skip_ws(arr + 1, arr + arr_len - 1);
					if (inner < arr + arr_len - 1 && rv_ice_servers_have_valid_url(arr, arr_len)) {
						hw_buf out;
						hw_buf_init(&out);
						int ok = (hw_buf_append(&out, "{\"iceServers\":", 14) == 0 &&
						          hw_buf_append(&out, arr, arr_len) == 0 &&
						          rv_buf_printf(&out, ",\"provider\":\"cloudflare-turn\",\"ttl\":%d}", ttl) == 0);
						int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
						hw_buf_free(&out);
						hw_buf_free(&cf_resp);
						return send_rc;
					}
				} else if (rv_json_get_raw_obj((const char *)cf_resp.data, cf_resp.len, "iceServers", &obj, &obj_len) &&
				           rv_ice_servers_have_valid_url(obj, obj_len)) {
					hw_buf out;
					hw_buf_init(&out);
					int ok = (hw_buf_append(&out, "{\"iceServers\":[", 15) == 0 &&
					          hw_buf_append(&out, obj, obj_len) == 0 &&
					          rv_buf_printf(&out, "],\"provider\":\"cloudflare-turn\",\"ttl\":%d}", ttl) == 0);
					int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
					hw_buf_free(&out);
					hw_buf_free(&cf_resp);
					return send_rc;
				}
			}
			hw_buf_free(&cf_resp);
		}
	}

	char fallback[192];
	int fn = snprintf(fallback, sizeof(fallback),
	                  "{\"iceServers\":[{\"urls\":[\"" HW_ROBLOX_VOICE_DEFAULT_STUN "\"]}],"
	                  "\"provider\":\"stun-fallback\",\"ttl\":%d}",
	                  ttl);
	if (fn <= 0 || (size_t)fn >= sizeof(fallback)) {
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}
	return rv_send_json(resp, 200, fallback, (size_t)fn, is_head);
}

static int rv_session_room_acl_check(const char *session_id, int64_t user_id, const char **err_out) {
	if (!session_id || !session_id[0]) return 1;
	char rooms[8][HW_ROBLOX_VOICE_ID_LEN];
	size_t room_count = 0;
	int overflow = 0;
	int64_t now = rv_now_sec();
	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(now);
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
		if (!g_rv_peers[i].active || !g_rv_peers[i].session_id[0] ||
		    strcmp(g_rv_peers[i].session_id, session_id) != 0) {
			continue;
		}
		const char *rid = g_rv_peers[i].room_id;
		if (strncmp(rid, "party:", 6) != 0 && strncmp(rid, "call:", 5) != 0) continue;
		int dup = 0;
		for (size_t j = 0; j < room_count; j++) {
			if (strcmp(rooms[j], rid) == 0) {
				dup = 1;
				break;
			}
		}
		if (dup) continue;
		if (room_count < 8) {
			snprintf(rooms[room_count++], HW_ROBLOX_VOICE_ID_LEN, "%s", rid);
		} else {
			overflow = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_rv_mu);
	if (overflow) {
		if (err_out) *err_out = "{\"ok\":false,\"error\":\"call_voice_forbidden\"}";
		return 0;
	}
	for (size_t i = 0; i < room_count; i++) {
		if (!hw_roblox_party_user_can_access_voice_room(rooms[i], user_id)) {
			if (err_out) *err_out = "{\"ok\":false,\"error\":\"party_voice_forbidden\"}";
			return 0;
		}
		if (!hw_roblox_voice_user_can_access_call_room(rooms[i], user_id)) {
			if (err_out) *err_out = "{\"ok\":false,\"error\":\"call_voice_forbidden\"}";
			return 0;
		}
	}
	return 1;
}

static int rv_handle_join(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	char display_name[64];
	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	int64_t user_id = 0;
	int muted = 1;
	int deafened = 0;
	int has_deafened = 0;
	double volume = 1.0;
	int has_volume = 0;

	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	if (!rv_json_get_str_exact(body, body_len, "peerId", peer_id, sizeof(peer_id)) || !rv_is_safe_token(peer_id, 63)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_peer_id\"}", is_head);
	}
	if (!rv_is_safe_token(room_id, 63)) {
		snprintf(room_id, sizeof(room_id), "default");
	}
	rv_json_get_str(body, body_len, "displayName", display_name, sizeof(display_name));
	rv_sanitize_display_name(display_name);
	rv_json_get_str(body, body_len, "sessionId", session_id, sizeof(session_id));
	if (session_id[0] && !rv_is_safe_token(session_id, 127)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_session_id\"}", is_head);
	}
	(void)rv_json_get_i64(body, body_len, "userId", &user_id);
	(void)rv_json_get_bool(body, body_len, "muted", &muted);
	has_deafened = rv_json_get_bool(body, body_len, "deafened", &deafened);
	has_volume = rv_json_get_double(body, body_len, "volume", &volume);
	if (has_volume && (volume < 0.0 || volume > 2.0)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_volume\"}", is_head);
	}
	if (!hw_roblox_party_user_can_access_voice_room(room_id, user_id)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, user_id)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}
	if (session_id[0]) {
		const char *acl_err = NULL;
		if (!rv_session_room_acl_check(session_id, user_id, &acl_err)) {
			return rv_send_static_json(resp, 403, acl_err, is_head);
		}
	}

	rv_creds creds;
	rv_get_creds(&creds);
	int sfu_configured = (creds.app_id[0] && creds.app_secret[0] && rv_is_safe_token(creds.app_id, 127)) ? 1 : 0;
	const char *provider = "local-pending";

	if (!session_id[0] && sfu_configured) {
		char url[384];
		int un = snprintf(url, sizeof(url), "%s/apps/%s/sessions/new", RV_CF_BASE_URL, creds.app_id);
		if (un > 0 && (size_t)un < sizeof(url)) {
			hw_buf cf_resp;
			hw_buf_init(&cf_resp);
			long status = 0;
			int rc = rv_http_request("POST", url, creds.app_secret, NULL, 0, RV_HTTP_TIMEOUT_MS, &status, &cf_resp);
			if (rc == 0 && status >= 200 && status < 300 && cf_resp.len > 0) {
				if (rv_json_get_str((const char *)cf_resp.data, cf_resp.len, "sessionId", session_id,
				                    sizeof(session_id)) &&
				    rv_is_safe_token(session_id, 127)) {
					provider = "cloudflare-sfu";
				} else {
					session_id[0] = '\0';
				}
			}
			hw_buf_free(&cf_resp);
		}
	} else if (session_id[0]) {
		provider = sfu_configured ? "cloudflare-sfu" : "client-session";
	}

	int64_t now = rv_now_sec();
	hw_buf peers_json;
	hw_buf_init(&peers_json);
	size_t peer_count = 0;

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(now);
	rv_prune_stale_calls_locked(now);
	if (strncmp(room_id, "call:", 5) == 0) {
		rv_call_session *call = rv_find_call_by_room_locked(room_id);
		if (!call || rv_call_find_participant_idx(call, user_id) < 0) {
			pthread_mutex_unlock(&g_rv_mu);
			hw_buf_free(&peers_json);
			return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
		}
		call->updated_at_sec = now;
	}
	rv_peer *existing = rv_find_peer_locked(room_id, peer_id);
	if (existing && existing->user_id > 0 && user_id != existing->user_id) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&peers_json);
		return rv_send_static_json(resp, 409, "{\"ok\":false,\"error\":\"peer_id_in_use\"}", is_head);
	}
	if (session_id[0]) {
		for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_PEERS; i++) {
			const rv_peer *op = &g_rv_peers[i];
			if (op->active && op != existing && op->session_id[0] && strcmp(op->session_id, session_id) == 0 &&
			    op->user_id > 0 && user_id != op->user_id) {
				pthread_mutex_unlock(&g_rv_mu);
				hw_buf_free(&peers_json);
				return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"session_forbidden\"}", is_head);
			}
		}
	}
	rv_peer *p = rv_upsert_peer_locked(room_id, peer_id, now);
	if (!p) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&peers_json);
		return rv_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"room_full\"}", is_head);
	}
	p->user_id = user_id;
	p->muted = muted ? 1 : 0;
	if (has_deafened) p->deafened = deafened ? 1 : 0;
	if (has_volume) p->volume = volume;
	if (display_name[0]) snprintf(p->display_name, sizeof(p->display_name), "%s", display_name);
	if (session_id[0]) snprintf(p->session_id, sizeof(p->session_id), "%s", session_id);
	int list_rc = rv_append_peers_json_locked(&peers_json, room_id, &peer_count);
	pthread_mutex_unlock(&g_rv_mu);

	if (list_rc != 0) {
		hw_buf_free(&peers_json);
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"roomId\":", 20) == 0 && rv_buf_json_str(&out, room_id) == 0 &&
	          hw_buf_append(&out, ",\"peerId\":", 10) == 0 && rv_buf_json_str(&out, peer_id) == 0 &&
	          hw_buf_append(&out, ",\"sessionId\":", 13) == 0 && rv_buf_json_str(&out, session_id) == 0 &&
	          hw_buf_append(&out, ",\"provider\":", 12) == 0 && rv_buf_json_str(&out, provider) == 0 &&
	          rv_buf_printf(&out, ",\"sfuConfigured\":%s,\"count\":%zu,\"peers\":", sfu_configured ? "true" : "false",
	                        peer_count) == 0 &&
	          hw_buf_append(&out, peers_json.data, peers_json.len) == 0 && rv_buf_push(&out, '}') == 0);
	hw_buf_free(&peers_json);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_publish(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	char mid[HW_ROBLOX_VOICE_MID_LEN];
	char track_name[HW_ROBLOX_VOICE_TRACK_LEN];
	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	if (!rv_is_safe_token(room_id, 63)) {
		snprintf(room_id, sizeof(room_id), "default");
	}
	rv_json_get_str(body, body_len, "peerId", peer_id, sizeof(peer_id));
	rv_json_get_str(body, body_len, "sessionId", session_id, sizeof(session_id));
	int64_t pub_uid = 0;
	(void)rv_json_get_i64(body, body_len, "userId", &pub_uid);
	if (!hw_roblox_party_user_can_access_voice_room(room_id, pub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, pub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}
	if (!rv_json_get_str(body, body_len, "mid", mid, sizeof(mid)) || !mid[0]) {
		snprintf(mid, sizeof(mid), "0");
	}
	if (!rv_json_get_str(body, body_len, "trackName", track_name, sizeof(track_name)) || !track_name[0]) {
		snprintf(track_name, sizeof(track_name), "mic-%s", peer_id[0] ? peer_id : "local");
	}

	if (!rv_is_safe_token(session_id, 127)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_session_id\"}", is_head);
	}
	const char *acl_err = NULL;
	if (!rv_session_room_acl_check(session_id, pub_uid, &acl_err)) {
		return rv_send_static_json(resp, 403, acl_err, is_head);
	}
	if (!rv_is_safe_token(mid, 63)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_mid\"}", is_head);
	}
	if (!rv_is_safe_token(track_name, 127)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_track_name\"}", is_head);
	}

	if (peer_id[0]) {
		pthread_mutex_lock(&g_rv_mu);
		rv_peer *p = rv_find_peer_locked(room_id, peer_id);
		int forbidden = (p && p->user_id > 0 && pub_uid > 0 && p->user_id != pub_uid);
		pthread_mutex_unlock(&g_rv_mu);
		if (forbidden) {
			return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"peer_forbidden\"}", is_head);
		}
	}

	const char *sdp_obj = NULL;
	size_t sdp_len = 0;
	if (!rv_json_get_raw_obj(body, body_len, "sessionDescription", &sdp_obj, &sdp_len) &&
	    !rv_json_get_raw_obj(body, body_len, "offer", &sdp_obj, &sdp_len)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_offer\"}", is_head);
	}
	if (!rv_validate_sdp_obj(sdp_obj, sdp_len, 1)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_sdp\"}", is_head);
	}

	rv_creds creds;
	rv_get_creds(&creds);
	if (!creds.app_id[0] || !creds.app_secret[0] || !rv_is_safe_token(creds.app_id, 127)) {
		return rv_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"sfu_not_configured\"}", is_head);
	}

	hw_buf payload;
	hw_buf_init(&payload);
	if (hw_roblox_voice_serialize_publish_req(&payload, mid, track_name, sdp_obj, sdp_len) != 0) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"serialize_failed\"}", is_head);
	}

	char url[512];
	int un = snprintf(url, sizeof(url), "%s/apps/%s/sessions/%s/tracks/new", RV_CF_BASE_URL, creds.app_id, session_id);
	if (un <= 0 || (size_t)un >= sizeof(url)) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_url\"}", is_head);
	}
	hw_buf cf_resp;
	hw_buf_init(&cf_resp);
	long status = 0;
	int rc = rv_http_request("POST", url, creds.app_secret, (const char *)payload.data, payload.len, RV_HTTP_TIMEOUT_MS,
	                         &status, &cf_resp);
	hw_buf_free(&payload);

	if (rc != 0 || status < 200 || status >= 300) {
		hw_buf_free(&cf_resp);
		return rv_send_static_json(resp, status >= 400 && status < 600 ? (int)status : 502,
		                           "{\"ok\":false,\"error\":\"sfu_publish_failed\"}", is_head);
	}

	if (peer_id[0]) {
		int64_t now = rv_now_sec();
		pthread_mutex_lock(&g_rv_mu);
		if (strncmp(room_id, "call:", 5) == 0) {
			rv_call_session *call = rv_find_call_by_room_locked(room_id);
			if (call && call->status == RV_CALL_ACTIVE) call->updated_at_sec = now;
		}
		rv_peer *p = rv_find_peer_locked(room_id, peer_id);
		if (p && !(p->user_id > 0 && pub_uid > 0 && p->user_id != pub_uid)) {
			snprintf(p->session_id, sizeof(p->session_id), "%s", session_id);
			snprintf(p->track_name, sizeof(p->track_name), "%s", track_name);
			snprintf(p->mid, sizeof(p->mid), "%s", mid);
			p->last_seen_sec = now;
		}
		pthread_mutex_unlock(&g_rv_mu);
	}

	int send_rc = cf_resp.len > 0 ? rv_send_json(resp, 200, (const char *)cf_resp.data, cf_resp.len, is_head)
	                              : rv_send_static_json(resp, 200, "{\"ok\":true}", is_head);
	hw_buf_free(&cf_resp);
	return send_rc;
}

static int rv_handle_subscribe(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	int64_t sub_uid = 0;
	(void)rv_json_get_i64(body, body_len, "userId", &sub_uid);
	if (!hw_roblox_party_user_can_access_voice_room(room_id, sub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, sub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	if (!rv_json_get_str_exact(body, body_len, "sessionId", session_id, sizeof(session_id)) ||
	    !rv_is_safe_token(session_id, 127)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_session_id\"}", is_head);
	}
	const char *acl_err = NULL;
	if (!rv_session_room_acl_check(session_id, sub_uid, &acl_err)) {
		return rv_send_static_json(resp, 403, acl_err, is_head);
	}

	char target_sess[HW_ROBLOX_VOICE_SESSION_LEN];
	char track_name[HW_ROBLOX_VOICE_TRACK_LEN];
	const char *arr = NULL;
	size_t arr_len = 0;

	hw_buf payload;
	hw_buf_init(&payload);

	if (rv_json_get_raw_array(body, body_len, "sources", &arr, &arr_len) && arr_len > 2) {
		// Parse array of {sessionId, trackName} objects safely (string-aware).
		char s_ids[64][HW_ROBLOX_VOICE_SESSION_LEN];
		char t_names[64][HW_ROBLOX_VOICE_TRACK_LEN];
		hw_roblox_voice_sub_source srcs[64];
		size_t count = 0;
		const char *p = arr + 1;
		const char *end = arr + arr_len - 1;
		while (p < end && count < 64) {
			while (p < end && *p != '{') p++;
			if (p >= end) break;
			const char *os = p;
			int depth = 1;
			p++;
			while (p < end && depth > 0) {
				if (*p == '"') {
					p++;
					while (p < end && *p != '"') {
						if (*p == '\\' && p + 1 < end) p++;
						p++;
					}
					if (p < end) p++;
				} else if (*p == '{' || *p == '[') {
					depth++;
					p++;
				} else if (*p == '}' || *p == ']') {
					depth--;
					p++;
				} else {
					p++;
				}
			}
			if (depth != 0 || *(p - 1) != '}') break;
			size_t olen = (size_t)(p - os);
			if (rv_json_get_str_exact(os, olen, "sessionId", s_ids[count], sizeof(s_ids[count])) &&
			    rv_json_get_str_exact(os, olen, "trackName", t_names[count], sizeof(t_names[count])) &&
			    rv_is_safe_token(s_ids[count], 127) && rv_is_safe_token(t_names[count], 127)) {
				if (strcmp(s_ids[count], session_id) == 0) {
					continue;
				}
				int dup = 0;
				for (size_t k = 0; k < count; k++) {
					if (strcmp(s_ids[k], s_ids[count]) == 0 && strcmp(t_names[k], t_names[count]) == 0) {
						dup = 1;
						break;
					}
				}
				if (dup) continue;
				if (!rv_session_room_acl_check(s_ids[count], sub_uid, &acl_err)) {
					hw_buf_free(&payload);
					return rv_send_static_json(resp, 403, acl_err, is_head);
				}
				srcs[count].session_id = s_ids[count];
				srcs[count].track_name = t_names[count];
				count++;
			}
		}
		if (count == 0 || hw_roblox_voice_serialize_subscribe_req(&payload, srcs, count) != 0) {
			hw_buf_free(&payload);
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_sources\"}", is_head);
		}
	} else if (rv_json_get_str_exact(body, body_len, "targetSessionId", target_sess, sizeof(target_sess)) &&
	           rv_json_get_str_exact(body, body_len, "trackName", track_name, sizeof(track_name)) &&
	           rv_is_safe_token(target_sess, 127) && rv_is_safe_token(track_name, 127)) {
		if (strcmp(target_sess, session_id) == 0) {
			hw_buf_free(&payload);
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"self_subscribe_forbidden\"}", is_head);
		}
		if (!rv_session_room_acl_check(target_sess, sub_uid, &acl_err)) {
			hw_buf_free(&payload);
			return rv_send_static_json(resp, 403, acl_err, is_head);
		}
		hw_roblox_voice_sub_source src = {target_sess, track_name};
		if (hw_roblox_voice_serialize_subscribe_req(&payload, &src, 1) != 0) {
			hw_buf_free(&payload);
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"serialize_failed\"}", is_head);
		}
	} else {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_sources\"}", is_head);
	}

	rv_creds creds;
	rv_get_creds(&creds);
	if (!creds.app_id[0] || !creds.app_secret[0] || !rv_is_safe_token(creds.app_id, 127)) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"sfu_not_configured\"}", is_head);
	}

	char url[512];
	int un = snprintf(url, sizeof(url), "%s/apps/%s/sessions/%s/tracks/new", RV_CF_BASE_URL, creds.app_id, session_id);
	if (un <= 0 || (size_t)un >= sizeof(url)) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_url\"}", is_head);
	}
	hw_buf cf_resp;
	hw_buf_init(&cf_resp);
	long status = 0;
	int rc = rv_http_request("POST", url, creds.app_secret, (const char *)payload.data, payload.len, RV_HTTP_TIMEOUT_MS,
	                         &status, &cf_resp);
	hw_buf_free(&payload);

	if (rc != 0 || status < 200 || status >= 300) {
		hw_buf_free(&cf_resp);
		return rv_send_static_json(resp, status >= 400 && status < 600 ? (int)status : 502,
		                           "{\"ok\":false,\"error\":\"sfu_subscribe_failed\"}", is_head);
	}
	int send_rc = cf_resp.len > 0 ? rv_send_json(resp, 200, (const char *)cf_resp.data, cf_resp.len, is_head)
	                              : rv_send_static_json(resp, 200, "{\"ok\":true}", is_head);
	hw_buf_free(&cf_resp);
	return send_rc;
}

static int rv_handle_answer(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	int64_t ans_uid = 0;
	(void)rv_json_get_i64(body, body_len, "userId", &ans_uid);
	if (!hw_roblox_party_user_can_access_voice_room(room_id, ans_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, ans_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	if (!rv_json_get_str_exact(body, body_len, "sessionId", session_id, sizeof(session_id)) ||
	    !rv_is_safe_token(session_id, 127)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_session_id\"}", is_head);
	}
	const char *acl_err = NULL;
	if (!rv_session_room_acl_check(session_id, ans_uid, &acl_err)) {
		return rv_send_static_json(resp, 403, acl_err, is_head);
	}

	const char *sdp_obj = NULL;
	size_t sdp_len = 0;
	if (!rv_json_get_raw_obj(body, body_len, "sessionDescription", &sdp_obj, &sdp_len) &&
	    !rv_json_get_raw_obj(body, body_len, "answer", &sdp_obj, &sdp_len)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_answer\"}", is_head);
	}
	if (!rv_validate_sdp_obj(sdp_obj, sdp_len, 0)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_sdp\"}", is_head);
	}

	rv_creds creds;
	rv_get_creds(&creds);
	if (!creds.app_id[0] || !creds.app_secret[0] || !rv_is_safe_token(creds.app_id, 127)) {
		return rv_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"sfu_not_configured\"}", is_head);
	}

	hw_buf payload;
	hw_buf_init(&payload);
	if (hw_roblox_voice_serialize_answer_req(&payload, sdp_obj, sdp_len) != 0) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"serialize_failed\"}", is_head);
	}

	char url[512];
	int un =
	    snprintf(url, sizeof(url), "%s/apps/%s/sessions/%s/renegotiate", RV_CF_BASE_URL, creds.app_id, session_id);
	if (un <= 0 || (size_t)un >= sizeof(url)) {
		hw_buf_free(&payload);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_url\"}", is_head);
	}
	hw_buf cf_resp;
	hw_buf_init(&cf_resp);
	long status = 0;
	int rc = rv_http_request("PUT", url, creds.app_secret, (const char *)payload.data, payload.len, RV_HTTP_TIMEOUT_MS,
	                         &status, &cf_resp);
	hw_buf_free(&payload);

	if (rc != 0 || status < 200 || status >= 300) {
		hw_buf_free(&cf_resp);
		return rv_send_static_json(resp, status >= 400 && status < 600 ? (int)status : 502,
		                           "{\"ok\":false,\"error\":\"sfu_answer_failed\"}", is_head);
	}
	int send_rc = cf_resp.len > 0 ? rv_send_json(resp, 200, (const char *)cf_resp.data, cf_resp.len, is_head)
	                              : rv_send_static_json(resp, 200, "{\"ok\":true}", is_head);
	hw_buf_free(&cf_resp);
	return send_rc;
}

static int rv_handle_close(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	char session_id[HW_ROBLOX_VOICE_SESSION_LEN];
	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	if (!rv_is_safe_token(room_id, 63)) {
		snprintf(room_id, sizeof(room_id), "default");
	}
	rv_json_get_str(body, body_len, "peerId", peer_id, sizeof(peer_id));
	rv_json_get_str(body, body_len, "sessionId", session_id, sizeof(session_id));
	int64_t pub_uid = 0;
	(void)rv_json_get_i64(body, body_len, "userId", &pub_uid);
	if (!hw_roblox_party_user_can_access_voice_room(room_id, pub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, pub_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	if (peer_id[0]) {
		pthread_mutex_lock(&g_rv_mu);
		rv_peer *p = rv_find_peer_locked(room_id, peer_id);
		int forbidden = (p && p->user_id > 0 && pub_uid > 0 && p->user_id != pub_uid);
		pthread_mutex_unlock(&g_rv_mu);
		if (forbidden) {
			return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"peer_forbidden\"}", is_head);
		}
	}

	const char *mids_arr = NULL;
	size_t mids_len = 0;
	char mid_bufs[64][HW_ROBLOX_VOICE_MID_LEN];
	const char *mid_ptrs[64];
	size_t mid_count = 0;
	if (body && body_len > 0 && rv_json_get_raw_array(body, body_len, "mids", &mids_arr, &mids_len)) {
		const char *p = mids_arr + 1;
		const char *end = mids_arr + mids_len - 1;
		while (p < end && mid_count < 64) {
			while (p < end && *p != '"') p++;
			if (p >= end) break;
			p++;
			size_t o = 0;
			int bad = 0;
			while (p < end && *p != '"') {
				if (*p == '\\') {
					bad = 1;
					if (p + 1 < end) p++;
					p++;
					continue;
				}
				if (o + 1 < HW_ROBLOX_VOICE_MID_LEN) {
					mid_bufs[mid_count][o++] = *p;
				} else {
					bad = 1;
				}
				p++;
			}
			mid_bufs[mid_count][o] = '\0';
			if (p < end) p++;
			if (!bad && o > 0 && rv_is_safe_token(mid_bufs[mid_count], 63)) {
				int dup = 0;
				for (size_t k = 0; k < mid_count; k++) {
					if (strcmp(mid_bufs[k], mid_bufs[mid_count]) == 0) {
						dup = 1;
						break;
					}
				}
				if (!dup) {
					mid_ptrs[mid_count] = mid_bufs[mid_count];
					mid_count++;
				}
			}
		}
	}

	rv_creds creds;
	rv_get_creds(&creds);
	int remote_closed = 0;
	if (mid_count > 0 && session_id[0] && rv_is_safe_token(session_id, 127) && creds.app_id[0] && creds.app_secret[0] &&
	    rv_is_safe_token(creds.app_id, 127)) {
		const char *acl_err = NULL;
		if (!rv_session_room_acl_check(session_id, pub_uid, &acl_err)) {
			return rv_send_static_json(resp, 403, acl_err, is_head);
		}
		hw_buf payload;
		hw_buf_init(&payload);
		if (hw_roblox_voice_serialize_close_req(&payload, mid_ptrs, mid_count) == 0) {
			char url[512];
			int un = snprintf(url, sizeof(url), "%s/apps/%s/sessions/%s/tracks/close", RV_CF_BASE_URL, creds.app_id,
			                  session_id);
			if (un > 0 && (size_t)un < sizeof(url)) {
				hw_buf cf_resp;
				hw_buf_init(&cf_resp);
				long status = 0;
				if (rv_http_request("PUT", url, creds.app_secret, (const char *)payload.data, payload.len,
				                    RV_HTTP_TIMEOUT_MS, &status, &cf_resp) == 0 &&
				    status >= 200 && status < 300) {
					remote_closed = 1;
				}
				hw_buf_free(&cf_resp);
			}
		}
		hw_buf_free(&payload);
	}

	hw_buf peers_json;
	hw_buf_init(&peers_json);
	size_t peer_count = 0;

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(rv_now_sec());
	if (peer_id[0]) {
		rv_peer *p = rv_find_peer_locked(room_id, peer_id);
		if (p && !(p->user_id > 0 && pub_uid > 0 && p->user_id != pub_uid)) memset(p, 0, sizeof(*p));
	}
	int list_rc = rv_append_peers_json_locked(&peers_json, room_id, &peer_count);
	pthread_mutex_unlock(&g_rv_mu);

	if (list_rc != 0) {
		hw_buf_free(&peers_json);
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (rv_buf_printf(&out, "{\"ok\":true,\"closed\":true,\"remoteClosed\":%s,\"count\":%zu,\"peers\":",
	                        remote_closed ? "true" : "false", peer_count) == 0 &&
	          hw_buf_append(&out, peers_json.data, peers_json.len) == 0 && rv_buf_push(&out, '}') == 0);
	hw_buf_free(&peers_json);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_position(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	char peer_id[HW_ROBLOX_VOICE_ID_LEN];
	rv_extract_room_id(body, body_len, req->query, room_id, sizeof(room_id));
	if (!rv_is_safe_token(room_id, 63)) {
		snprintf(room_id, sizeof(room_id), "default");
	}
	if (!rv_json_get_str_exact(body, body_len, "peerId", peer_id, sizeof(peer_id)) || !rv_is_safe_token(peer_id, 63)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_peer_id\"}", is_head);
	}

	int64_t pos_uid = 0;
	int has_uid = rv_json_get_i64(body, body_len, "userId", &pos_uid);
	if (!hw_roblox_party_user_can_access_voice_room(room_id, pos_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
	}
	if (!hw_roblox_voice_user_can_access_call_room(room_id, pos_uid)) {
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	double x = 0.0, y = 0.0, z = 0.0;
	int has_x = rv_json_get_double(body, body_len, "x", &x);
	int has_y = rv_json_get_double(body, body_len, "y", &y);
	int has_z = rv_json_get_double(body, body_len, "z", &z);
	if ((has_x || has_y || has_z) && !(has_x && has_y && has_z)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_position\"}", is_head);
	}
	if ((has_x && fabs(x) > 1e7) || (has_y && fabs(y) > 1e7) || (has_z && fabs(z) > 1e7)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_position\"}", is_head);
	}
	int muted = 0;
	int has_muted = rv_json_get_bool(body, body_len, "muted", &muted);
	int deafened = 0;
	int has_deafened = rv_json_get_bool(body, body_len, "deafened", &deafened);
	int speaking = 0;
	int has_speaking = rv_json_get_bool(body, body_len, "speaking", &speaking);
	double volume = 1.0;
	int has_volume = rv_json_get_double(body, body_len, "volume", &volume);
	if (has_volume && (volume < 0.0 || volume > 2.0)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_volume\"}", is_head);
	}
	int64_t now = rv_now_sec();

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(now);
	rv_peer *p = rv_find_peer_locked(room_id, peer_id);
	if (!p) {
		pthread_mutex_unlock(&g_rv_mu);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"peer_not_found\"}", is_head);
	}
	if (has_uid && pos_uid > 0 && p->user_id > 0 && pos_uid != p->user_id) {
		pthread_mutex_unlock(&g_rv_mu);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"peer_forbidden\"}", is_head);
	}
	if (strncmp(room_id, "call:", 5) == 0) {
		rv_call_session *call = rv_find_call_by_room_locked(room_id);
		if (call && call->status == RV_CALL_ACTIVE) call->updated_at_sec = now;
	}
	if (has_x && has_y && has_z) {
		p->x = x;
		p->y = y;
		p->z = z;
		p->has_pos = 1;
	}
	if (has_muted) p->muted = muted ? 1 : 0;
	if (has_deafened) p->deafened = deafened ? 1 : 0;
	if (has_speaking) p->speaking = speaking ? 1 : 0;
	if (has_volume) p->volume = volume;
	p->last_seen_sec = now;
	int cur_muted = p->muted;
	int cur_deafened = p->deafened;
	int cur_speaking = p->speaking;
	double cur_volume = p->volume;
	int cur_has_pos = p->has_pos;
	double cx = p->x, cy = p->y, cz = p->z;
	pthread_mutex_unlock(&g_rv_mu);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"peerId\":", 20) == 0 && rv_buf_json_str(&out, peer_id) == 0 &&
	          rv_buf_printf(&out,
	                        ",\"muted\":%s,\"deafened\":%s,\"speaking\":%s,\"volume\":%.3f,"
	                        "\"hasPos\":%s,\"x\":%.3f,\"y\":%.3f,\"z\":%.3f}",
	                        cur_muted ? "true" : "false", cur_deafened ? "true" : "false",
	                        cur_speaking ? "true" : "false", cur_volume, cur_has_pos ? "true" : "false", cx, cy, cz) ==
	              0);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_peers(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char room_id[HW_ROBLOX_VOICE_ID_LEN];
	rv_extract_room_id(NULL, 0, req->query, room_id, sizeof(room_id));
	if (strncmp(room_id, "party:", 6) == 0) {
		char uid_buf[32];
		int64_t q_uid = 0;
		if (rv_query_get(req->query, "userId", uid_buf, sizeof(uid_buf))) {
			char *endp = NULL;
			long long v = strtoll(uid_buf, &endp, 10);
			if (endp && *endp == '\0' && v > 0) q_uid = (int64_t)v;
		}
		if (!hw_roblox_party_user_can_access_voice_room(room_id, q_uid)) {
			return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"party_voice_forbidden\"}", is_head);
		}
	}
	if (strncmp(room_id, "call:", 5) == 0) {
		char uid_buf[32];
		int64_t q_uid = 0;
		if (rv_query_get(req->query, "userId", uid_buf, sizeof(uid_buf))) {
			char *endp = NULL;
			long long v = strtoll(uid_buf, &endp, 10);
			if (endp && *endp == '\0' && v > 0) q_uid = (int64_t)v;
		}
		if (!hw_roblox_voice_user_can_access_call_room(room_id, q_uid)) {
			return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
		}
	}
	if (!rv_is_safe_token(room_id, 63)) {
		snprintf(room_id, sizeof(room_id), "default");
	}

	rv_creds creds;
	rv_get_creds(&creds);
	int sfu_configured = (creds.app_id[0] && creds.app_secret[0] && rv_is_safe_token(creds.app_id, 127)) ? 1 : 0;

	int64_t now = rv_now_sec();
	hw_buf peers_json;
	hw_buf_init(&peers_json);
	size_t peer_count = 0;

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(now);
	rv_prune_stale_calls_locked(now);
	int list_rc = rv_append_peers_json_locked(&peers_json, room_id, &peer_count);
	pthread_mutex_unlock(&g_rv_mu);

	if (list_rc != 0) {
		hw_buf_free(&peers_json);
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"roomId\":", 20) == 0 && rv_buf_json_str(&out, room_id) == 0 &&
	          rv_buf_printf(&out, ",\"sfuConfigured\":%s,\"count\":%zu,\"peers\":", sfu_configured ? "true" : "false",
	                        peer_count) == 0 &&
	          hw_buf_append(&out, peers_json.data, peers_json.len) == 0 && rv_buf_push(&out, '}') == 0);
	hw_buf_free(&peers_json);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

// ---- Call signaling endpoints -----------------------------------------------------------------

static int rv_handle_call_start(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	int64_t caller_uid = 0;
	if ((!rv_json_get_i64(body, body_len, "callerUserId", &caller_uid) || caller_uid <= 0) &&
	    (!rv_json_get_i64(body, body_len, "userId", &caller_uid) || caller_uid <= 0)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_caller_user_id\"}", is_head);
	}

	char caller_name[64];
	caller_name[0] = '\0';
	if (!rv_json_get_str(body, body_len, "callerDisplayName", caller_name, sizeof(caller_name))) {
		(void)rv_json_get_str(body, body_len, "displayName", caller_name, sizeof(caller_name));
	}
	rv_sanitize_display_name(caller_name);

	char custom_call_id[HW_ROBLOX_VOICE_ID_LEN];
	custom_call_id[0] = '\0';
	const char *cid_val = NULL;
	int has_custom_id = rv_json_find_key(body, body_len, "callId", &cid_val);
	if (has_custom_id && (!rv_json_get_str_exact(body, body_len, "callId", custom_call_id, sizeof(custom_call_id)) ||
	                      !rv_is_safe_token(custom_call_id, 58))) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}

	rv_call_session staged;
	memset(&staged, 0, sizeof(staged));
	staged.active = 1;
	staged.caller_user_id = caller_uid;
	staged.status = RV_CALL_RINGING;
	(void)rv_call_add_participant(&staged, caller_uid, caller_name, 1);

	char target_name[64];
	target_name[0] = '\0';
	if (!rv_json_get_str(body, body_len, "targetDisplayName", target_name, sizeof(target_name))) {
		(void)rv_json_get_str(body, body_len, "calleeDisplayName", target_name, sizeof(target_name));
	}
	rv_sanitize_display_name(target_name);
	int64_t target_uid = 0;
	if (rv_json_get_i64(body, body_len, "targetUserId", &target_uid) && target_uid > 0) {
		(void)rv_call_add_participant(&staged, target_uid, target_name, 0);
	}
	int64_t callee_uid = 0;
	if (rv_json_get_i64(body, body_len, "calleeUserId", &callee_uid) && callee_uid > 0) {
		(void)rv_call_add_participant(&staged, callee_uid, target_name, 0);
	}

	const char *arr = NULL;
	size_t arr_len = 0;
	if (rv_json_get_raw_array(body, body_len, "participantUserIds", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, &staged);
	}
	if (rv_json_get_raw_array(body, body_len, "targetUserIds", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, &staged);
	}
	if (rv_json_get_raw_array(body, body_len, "participants", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, &staged);
	}

	if (staged.participant_count < 2) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"missing_participants\"}", is_head);
	}

	int explicit_group = 0;
	(void)rv_json_get_bool(body, body_len, "isGroup", &explicit_group);
	staged.is_group = (staged.participant_count > 2 || explicit_group) ? 1 : 0;

	int64_t now = rv_now_sec();
	staged.created_at_sec = now;
	staged.updated_at_sec = now;

	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_locked(now);
	rv_prune_stale_calls_locked(now);

	if (has_custom_id && custom_call_id[0]) {
		if (rv_find_call_by_id_locked(custom_call_id)) {
			pthread_mutex_unlock(&g_rv_mu);
			hw_buf_free(&out);
			return rv_send_static_json(resp, 409, "{\"ok\":false,\"error\":\"call_already_exists\"}", is_head);
		}
		snprintf(staged.call_id, sizeof(staged.call_id), "%s", custom_call_id);
	} else {
		do {
			g_rv_call_seq++;
			snprintf(staged.call_id, sizeof(staged.call_id), "%" PRId64 "-%" PRIu64, now, g_rv_call_seq);
		} while (rv_find_call_by_id_locked(staged.call_id) != NULL);
	}
	snprintf(staged.room_id, sizeof(staged.room_id), "call:%.58s", staged.call_id);

	rv_call_session *slot = NULL;
	for (size_t i = 0; i < HW_ROBLOX_VOICE_MAX_CALLS; i++) {
		if (!g_rv_calls[i].active) {
			slot = &g_rv_calls[i];
			break;
		}
	}
	if (!slot) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 503, "{\"ok\":false,\"error\":\"calls_full\"}", is_head);
	}
	rv_clear_room_peers_locked(staged.room_id);
	*slot = staged;
	int ok = (hw_buf_append(&out, "{\"ok\":true,", 11) == 0 && rv_append_call_fields_locked(&out, slot) == 0 &&
	          rv_buf_push(&out, '}') == 0);
	pthread_mutex_unlock(&g_rv_mu);

	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_accept(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	if (!rv_extract_call_id(body, body_len, call_id, sizeof(call_id))) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}
	int64_t user_id = 0;
	if (!rv_json_get_i64(body, body_len, "userId", &user_id) || user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}
	char display_name[64];
	display_name[0] = '\0';
	(void)rv_json_get_str(body, body_len, "displayName", display_name, sizeof(display_name));
	rv_sanitize_display_name(display_name);

	int64_t now = rv_now_sec();
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_id_locked(call_id);
	if (!c) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"call_not_found\"}", is_head);
	}
	int idx = rv_call_find_participant_idx(c, user_id);
	if (idx < 0) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}
	c->participants[idx].joined = 1;
	if (display_name[0]) {
		snprintf(c->participants[idx].display_name, sizeof(c->participants[idx].display_name), "%s", display_name);
	}
	size_t joined_count = 0;
	for (size_t i = 0; i < c->participant_count; i++) {
		if (c->participants[i].joined) joined_count++;
	}
	if (joined_count >= 2) {
		c->status = RV_CALL_ACTIVE;
	}
	c->updated_at_sec = now;
	int ok = (hw_buf_append(&out, "{\"ok\":true,", 11) == 0 && rv_append_call_fields_locked(&out, c) == 0 &&
	          rv_buf_push(&out, '}') == 0);
	pthread_mutex_unlock(&g_rv_mu);

	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_decline(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	if (!rv_extract_call_id(body, body_len, call_id, sizeof(call_id))) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}
	int64_t user_id = 0;
	if (!rv_json_get_i64(body, body_len, "userId", &user_id) || user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}

	int64_t now = rv_now_sec();
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_id_locked(call_id);
	if (!c) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"call_not_found\"}", is_head);
	}
	int idx = rv_call_find_participant_idx(c, user_id);
	if (idx < 0) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	char saved_room[HW_ROBLOX_VOICE_ID_LEN];
	snprintf(saved_room, sizeof(saved_room), "%s", c->room_id);
	rv_remove_user_peers_locked(c->room_id, user_id);
	for (size_t i = (size_t)idx; i + 1 < c->participant_count; i++) {
		c->participants[i] = c->participants[i + 1];
	}
	c->participant_count--;

	size_t joined_count = 0;
	for (size_t i = 0; i < c->participant_count; i++) {
		if (c->participants[i].joined) joined_count++;
	}

	int ok = 0;
	if (!c->is_group || c->participant_count < 2 || joined_count == 0) {
		rv_clear_room_peers_locked(c->room_id);
		memset(c, 0, sizeof(*c));
		ok = (hw_buf_append(&out, "{\"ok\":true,\"callId\":", 20) == 0 && rv_buf_json_str(&out, call_id) == 0 &&
		      hw_buf_append(&out, ",\"roomId\":", 10) == 0 && rv_buf_json_str(&out, saved_room) == 0 &&
		      hw_buf_append(&out, ",\"status\":\"ended\",\"ended\":true,\"participants\":[]}", 49) == 0);
	} else {
		if (joined_count < 2) {
			c->status = RV_CALL_RINGING;
		}
		if (c->caller_user_id == user_id) {
			c->caller_user_id = c->participants[0].user_id;
			for (size_t i = 0; i < c->participant_count; i++) {
				if (c->participants[i].joined) {
					c->caller_user_id = c->participants[i].user_id;
					break;
				}
			}
		}
		c->updated_at_sec = now;
		ok = (hw_buf_append(&out, "{\"ok\":true,\"ended\":false,", 25) == 0 &&
		      rv_append_call_fields_locked(&out, c) == 0 && rv_buf_push(&out, '}') == 0);
	}
	pthread_mutex_unlock(&g_rv_mu);

	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_end(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	if (!rv_extract_call_id(body, body_len, call_id, sizeof(call_id))) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}
	int64_t user_id = 0;
	if (!rv_json_get_i64(body, body_len, "userId", &user_id) || user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}

	int64_t now = rv_now_sec();
	char saved_room[HW_ROBLOX_VOICE_ID_LEN];

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_id_locked(call_id);
	if (!c) {
		pthread_mutex_unlock(&g_rv_mu);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"call_not_found\"}", is_head);
	}
	if (rv_call_find_participant_idx(c, user_id) < 0) {
		pthread_mutex_unlock(&g_rv_mu);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}
	snprintf(saved_room, sizeof(saved_room), "%s", c->room_id);
	rv_clear_room_peers_locked(c->room_id);
	memset(c, 0, sizeof(*c));
	pthread_mutex_unlock(&g_rv_mu);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (hw_buf_append(&out, "{\"ok\":true,\"callId\":", 20) == 0 && rv_buf_json_str(&out, call_id) == 0 &&
	          hw_buf_append(&out, ",\"roomId\":", 10) == 0 && rv_buf_json_str(&out, saved_room) == 0 &&
	          hw_buf_append(&out, ",\"status\":\"ended\",\"ended\":true}", 31) == 0);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_active(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char uid_buf[32];
	int64_t user_id = 0;
	if (rv_query_get(req->query, "userId", uid_buf, sizeof(uid_buf))) {
		char *endp = NULL;
		long long v = strtoll(uid_buf, &endp, 10);
		if (endp && *endp == '\0' && v > 0) user_id = (int64_t)v;
	}
	if (user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}

	int64_t now = rv_now_sec();
	hw_buf calls_json;
	hw_buf_init(&calls_json);
	size_t count = 0;

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	int ok = (rv_buf_push(&calls_json, '[') == 0);
	for (size_t i = 0; ok && i < HW_ROBLOX_VOICE_MAX_CALLS; i++) {
		const rv_call_session *c = &g_rv_calls[i];
		if (!c->active || rv_call_find_participant_idx(c, user_id) < 0) continue;
		if (count > 0 && rv_buf_push(&calls_json, ',') != 0) {
			ok = 0;
			break;
		}
		if (rv_buf_push(&calls_json, '{') != 0 || rv_append_call_fields_locked(&calls_json, c) != 0 ||
		    rv_buf_push(&calls_json, '}') != 0) {
			ok = 0;
			break;
		}
		count++;
	}
	if (ok && rv_buf_push(&calls_json, ']') != 0) ok = 0;
	pthread_mutex_unlock(&g_rv_mu);

	if (!ok) {
		hw_buf_free(&calls_json);
		return rv_send_static_json(resp, 500, "{\"ok\":false,\"error\":\"encode_failed\"}", is_head);
	}

	hw_buf out;
	hw_buf_init(&out);
	ok = (rv_buf_printf(&out, "{\"ok\":true,\"userId\":%" PRId64 ",\"count\":%zu,\"calls\":", user_id, count) == 0 &&
	      hw_buf_append(&out, calls_json.data, calls_json.len) == 0 && rv_buf_push(&out, '}') == 0);
	hw_buf_free(&calls_json);
	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_status(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	char uid_buf[32];
	int64_t user_id = 0;
	if (!rv_query_get(req->query, "callId", call_id, sizeof(call_id))) {
		char room_buf[HW_ROBLOX_VOICE_ID_LEN];
		if (rv_query_get(req->query, "roomId", room_buf, sizeof(room_buf)) && strncmp(room_buf, "call:", 5) == 0 &&
		    room_buf[5] != '\0') {
			snprintf(call_id, sizeof(call_id), "%s", room_buf + 5);
		}
	}
	if (!rv_is_safe_token(call_id, 58)) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}
	if (rv_query_get(req->query, "userId", uid_buf, sizeof(uid_buf))) {
		char *endp = NULL;
		long long v = strtoll(uid_buf, &endp, 10);
		if (endp && *endp == '\0' && v > 0) user_id = (int64_t)v;
	}
	if (user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}

	int64_t now = rv_now_sec();
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_id_locked(call_id);
	if (!c) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"call_not_found\"}", is_head);
	}
	if (rv_call_find_participant_idx(c, user_id) < 0) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}
	int ok = (hw_buf_append(&out, "{\"ok\":true,", 11) == 0 && rv_append_call_fields_locked(&out, c) == 0 &&
	          rv_buf_push(&out, '}') == 0);
	pthread_mutex_unlock(&g_rv_mu);

	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

static int rv_handle_call_invite(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;
	if (body_len == 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}", is_head);
	}
	if (body_len > HW_ROBLOX_VOICE_MAX_BODY) {
		return rv_send_static_json(resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}", is_head);
	}

	char call_id[HW_ROBLOX_VOICE_ID_LEN];
	if (!rv_extract_call_id(body, body_len, call_id, sizeof(call_id))) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_call_id\"}", is_head);
	}
	int64_t user_id = 0;
	if (!rv_json_get_i64(body, body_len, "userId", &user_id) || user_id <= 0) {
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_user_id\"}", is_head);
	}

	int64_t now = rv_now_sec();
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&g_rv_mu);
	rv_prune_stale_calls_locked(now);
	rv_call_session *c = rv_find_call_by_id_locked(call_id);
	if (!c) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 404, "{\"ok\":false,\"error\":\"call_not_found\"}", is_head);
	}
	if (rv_call_find_participant_idx(c, user_id) < 0) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 403, "{\"ok\":false,\"error\":\"call_voice_forbidden\"}", is_head);
	}

	size_t before = c->participant_count;
	char target_name[64];
	target_name[0] = '\0';
	if (!rv_json_get_str(body, body_len, "targetDisplayName", target_name, sizeof(target_name))) {
		(void)rv_json_get_str(body, body_len, "displayName", target_name, sizeof(target_name));
	}
	rv_sanitize_display_name(target_name);
	int64_t target_uid = 0;
	if (rv_json_get_i64(body, body_len, "targetUserId", &target_uid) && target_uid > 0) {
		(void)rv_call_add_participant(c, target_uid, target_name, 0);
	}
	int64_t callee_uid = 0;
	if (rv_json_get_i64(body, body_len, "calleeUserId", &callee_uid) && callee_uid > 0) {
		(void)rv_call_add_participant(c, callee_uid, target_name, 0);
	}
	const char *arr = NULL;
	size_t arr_len = 0;
	if (rv_json_get_raw_array(body, body_len, "participantUserIds", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, c);
	}
	if (rv_json_get_raw_array(body, body_len, "targetUserIds", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, c);
	}
	if (rv_json_get_raw_array(body, body_len, "participants", &arr, &arr_len)) {
		rv_parse_call_participant_array(arr, arr_len, c);
	}
	if (c->participant_count == before) {
		pthread_mutex_unlock(&g_rv_mu);
		hw_buf_free(&out);
		return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"no_new_participants\"}", is_head);
	}
	if (c->participant_count > 2) c->is_group = 1;
	c->updated_at_sec = now;
	int ok = (hw_buf_append(&out, "{\"ok\":true,", 11) == 0 && rv_append_call_fields_locked(&out, c) == 0 &&
	          rv_buf_push(&out, '}') == 0);
	pthread_mutex_unlock(&g_rv_mu);

	int send_rc = ok ? rv_send_json(resp, 200, (const char *)out.data, out.len, is_head) : -1;
	hw_buf_free(&out);
	return send_rc;
}

// ---- Public dispatch & test hooks -------------------------------------------------------------

int hw_roblox_voice_handle_http(const char *path, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!path || !req || !resp) return 0;
	char norm[128];
	size_t plen = strlen(path);
	if (plen > 1 && plen < sizeof(norm) && path[plen - 1] == '/') {
		size_t n = plen;
		memcpy(norm, path, n);
		while (n > 1 && norm[n - 1] == '/') n--;
		norm[n] = '\0';
		path = norm;
	}
	int is_options = (req->method && strcasecmp(req->method, "OPTIONS") == 0);
	int is_post = (req->method && strcasecmp(req->method, "POST") == 0);
	int is_patch = (req->method && strcasecmp(req->method, "PATCH") == 0);
	int is_get = (!req->method || strcasecmp(req->method, "GET") == 0 || strcasecmp(req->method, "HEAD") == 0);

	if (strcmp(path, "/v1/settings") == 0 || strcmp(path, "/voice/v1/settings") == 0 ||
	    strcmp(path, "/v1/voice/settings") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rv_handle_settings(resp, is_head);
	}
	if (strncmp(path, "/v1/settings/user/", 18) == 0 || strncmp(path, "/voice/v1/settings/user/", 24) == 0 ||
	    strncmp(path, "/v1/voice/settings/user/", 24) == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		const char *uid_str =
		    (strncmp(path, "/v1/settings/user/", 18) == 0) ? (path + 18) : (path + 24);
		return rv_handle_user_voice_settings(uid_str, resp, is_head);
	}
	if (strncmp(path, "/v1/voice/settings/universe/", 28) == 0 ||
	    strncmp(path, "/v1/voice/settings/place/", 25) == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		const char *id_str =
		    (strncmp(path, "/v1/voice/settings/universe/", 28) == 0) ? (path + 28) : (path + 25);
		char *endp = NULL;
		long long id = strtoll(id_str, &endp, 10);
		if (!endp || endp == id_str || *endp != '\0' || id <= 0) {
			return rv_send_static_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_id\"}", is_head);
		}
		return rv_handle_settings(resp, is_head);
	}
	if (strcmp(path, "/v1/voice/token") == 0 || strcmp(path, "/voice/v1/token") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get && !is_post) return rv_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rv_handle_token(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/ice") == 0 || strcmp(path, "/voice/v1/ice") == 0 ||
	    strcmp(path, "/v3/rcc/turnauth") == 0 || strcmp(path, "/api/ice-servers") == 0 ||
	    strcmp(path, "/v1/turn/all-regions") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get && !is_post) return rv_send_405(resp, "GET, HEAD, POST, OPTIONS", is_head);
		return rv_handle_ice(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/join") == 0 || strcmp(path, "/voice/v1/join") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_join(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/publish") == 0 || strcmp(path, "/voice/v1/publish") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_publish(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/subscribe") == 0 || strcmp(path, "/voice/v1/subscribe") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_subscribe(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/answer") == 0 || strcmp(path, "/voice/v1/answer") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_answer(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/close") == 0 || strcmp(path, "/voice/v1/close") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_close(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/position") == 0 || strcmp(path, "/voice/v1/position") == 0 ||
	    strcmp(path, "/v1/voice/state") == 0 || strcmp(path, "/voice/v1/state") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post && !is_patch) return rv_send_405(resp, "POST, PATCH, OPTIONS", is_head);
		return rv_handle_position(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/peers") == 0 || strcmp(path, "/voice/v1/peers") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rv_handle_peers(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/start") == 0 || strcmp(path, "/voice/v1/call/start") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_call_start(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/accept") == 0 || strcmp(path, "/voice/v1/call/accept") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_call_accept(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/decline") == 0 || strcmp(path, "/voice/v1/call/decline") == 0 ||
	    strcmp(path, "/v1/voice/call/leave") == 0 || strcmp(path, "/voice/v1/call/leave") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_call_decline(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/invite") == 0 || strcmp(path, "/voice/v1/call/invite") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_call_invite(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/end") == 0 || strcmp(path, "/voice/v1/call/end") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_post) return rv_send_405(resp, "POST, OPTIONS", is_head);
		return rv_handle_call_end(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/active") == 0 || strcmp(path, "/voice/v1/call/active") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rv_handle_call_active(req, resp, is_head);
	}
	if (strcmp(path, "/v1/voice/call/status") == 0 || strcmp(path, "/voice/v1/call/status") == 0) {
		if (is_options) return rv_send_options(resp);
		if (!is_get) return rv_send_405(resp, "GET, HEAD, OPTIONS", is_head);
		return rv_handle_call_status(req, resp, is_head);
	}
	return 0;
}

void hw_roblox_voice_set_credentials(const char *app_id, const char *app_secret, const char *turn_key_id,
                                     const char *turn_api_token) {
	pthread_mutex_lock(&g_rv_mu);
	memset(&g_rv_creds, 0, sizeof(g_rv_creds));
	g_rv_creds.loaded = 1;
	g_rv_creds.override_active = 1;
	if (app_id) snprintf(g_rv_creds.app_id, sizeof(g_rv_creds.app_id), "%s", app_id);
	if (app_secret) snprintf(g_rv_creds.app_secret, sizeof(g_rv_creds.app_secret), "%s", app_secret);
	if (turn_key_id) snprintf(g_rv_creds.turn_key_id, sizeof(g_rv_creds.turn_key_id), "%s", turn_key_id);
	if (turn_api_token) snprintf(g_rv_creds.turn_api_token, sizeof(g_rv_creds.turn_api_token), "%s", turn_api_token);
	pthread_mutex_unlock(&g_rv_mu);
}

void hw_roblox_voice_set_http_hook(hw_roblox_voice_http_fn fn, void *ud) {
	pthread_mutex_lock(&g_rv_mu);
	g_rv_http_hook = fn;
	g_rv_http_hook_ud = fn ? ud : NULL;
	pthread_mutex_unlock(&g_rv_mu);
}

void hw_roblox_voice_reset_for_test(void) {
	pthread_mutex_lock(&g_rv_mu);
	memset(g_rv_peers, 0, sizeof(g_rv_peers));
	memset(g_rv_calls, 0, sizeof(g_rv_calls));
	g_rv_call_seq = 0;
	memset(&g_rv_creds, 0, sizeof(g_rv_creds));
	g_rv_http_hook = NULL;
	g_rv_http_hook_ud = NULL;
	pthread_mutex_unlock(&g_rv_mu);
}
