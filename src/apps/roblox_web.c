/*
 * apps/roblox_web.c - Private-URL Roblox web frontend and bounded STomp rewrite proxy
 * (`use roblox_web [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Serves the single-origin Roblox web shell on the private vhost (default `roblox.int.eli.gift`),
 * handles SPA deep-link routes, locally blackholes telemetry hosts, and rewrites allowlisted
 * backend calls through fixed upstream rules. No open proxy, no user-supplied target host, and
 * no outbound cookie forwarding.
 */
#include "roblox_web.h"

#include "holywisp/app.h"
#include "holywisp/npm_core.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sys.h"

#include "../server/stomp_edge.h"
#include "roblox_archive_seed.h"
#include "roblox_asset_auth.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define RW_DEFAULT_PRIVATE_URL   "/rbx"
#define RW_DEFAULT_FRONTEND_HOST "roblox.int.eli.gift"
#define RW_DEFAULT_STATIC_DIR    "tools/roblox-web"
#define RW_DEFAULT_ROOMS_API     "/rcc/rooms"
#define RW_DEFAULT_ACCOUNTS_API  "/roblox/account"
#define RW_DEFAULT_STOMP_URL     "/_pb"
#define RW_DEFAULT_STOMP_HEALTH  "/stomp/health"
#define RW_DEFAULT_SCHEME        "https"
#define RW_DEFAULT_TIMEOUT_MS    10000L
#define RW_MIN_TIMEOUT_MS        500L
#define RW_MAX_TIMEOUT_MS        30000L
#define RW_MAX_HOST_LEN          128
#define RW_MAX_URL_LEN           4096

#define RW_M_RO   (HW_ROBLOX_WEB_METHOD_GET | HW_ROBLOX_WEB_METHOD_HEAD)
#define RW_M_RW   (HW_ROBLOX_WEB_METHOD_GET | HW_ROBLOX_WEB_METHOD_POST | HW_ROBLOX_WEB_METHOD_HEAD)
#define RW_M_RWP  (RW_M_RW | HW_ROBLOX_WEB_METHOD_PATCH)
#define RW_M_RWD  (RW_M_RW | HW_ROBLOX_WEB_METHOD_DELETE)
#define RW_M_FULL (RW_M_RW | HW_ROBLOX_WEB_METHOD_PATCH | HW_ROBLOX_WEB_METHOD_PUT | HW_ROBLOX_WEB_METHOD_DELETE)

// ---- Explicit bounded 37-rule rewrite table ---------------------------------------------------

static const hw_roblox_web_rule K_REWRITE_RULES[] = {
    {"auth", "auth", "stomp auth", "roblox-accounts", "auth.roblox.com", "upstream_auth", RW_M_RW, 0, 0},
    {"users", "auth", "stomp auth", "roblox-accounts", "users.roblox.com", "upstream_users", RW_M_RW, 0, 0},
    {"accountsettings", "auth", "stomp auth", "roblox-accounts", "accountsettings.roblox.com",
     "upstream_accountsettings", RW_M_RWP, 0, 0},
    {"api", "api", "stomp api", "roblox-web", "apis.roblox.com", "upstream_api", RW_M_FULL, 0, 0},
    {"legacyapi", "api", "stomp api", "roblox-web", "api.roblox.com", "upstream_legacyapi", RW_M_RO, 0, 0},
    {"games", "api", "stomp api", "roblox-web", "games.roblox.com", "upstream_games", RW_M_RWP, 0, 0},
    {"clientsettings", "api", "stomp api", "roblox-web", "clientsettings.roblox.com", "upstream_clientsettings",
     RW_M_RO, 0, 0},
    {"clientsettingscdn", "cdn", "stomp cdn", "roblox-web", "clientsettingscdn.roblox.com",
     "upstream_clientsettingscdn", RW_M_RO, 1, 0},
    {"locale", "api", "stomp api", "roblox-web", "locale.roblox.com", "upstream_locale", RW_M_RO, 0, 0},
    {"gameinternationalization", "api", "stomp api", "roblox-web", "gameinternationalization.roblox.com",
     "upstream_gameinternationalization", RW_M_RO, 0, 0},
    {"cdn", "cdn", "stomp cdn", "roblox-web", "setup.rbxcdn.com", "upstream_cdn", RW_M_RO, 1, 0},
    {"rbxcdn", "cdn", "stomp cdn", "roblox-web", "cdn.rbxcdn.com", "upstream_rbxcdn", RW_M_RO, 1, 0},
    {"fts", "cdn", "stomp cdn", "roblox-web", "fts.rbxcdn.com", "upstream_fts", RW_M_RO, 1, 0},
    {"assetdelivery", "cdn", "stomp cdn", "roblox-web", "assetdelivery.roblox.com", "upstream_assetdelivery", RW_M_RW,
     0, 0},
    {"contentdelivery", "cdn", "stomp cdn", "roblox-web", "contentdelivery.roblox.com", "upstream_contentdelivery",
     RW_M_RO, 0, 0},
    {"thumb", "thumb", "stomp thumb", "roblox-web", "thumbnails.rbxcdn.com", "upstream_thumb", RW_M_RO, 0, 0},
    {"thumbnails", "thumb", "stomp thumb", "roblox-web", "thumbnails.roblox.com", "upstream_thumbnails", RW_M_RW, 0, 0},
    {"tr", "thumb", "stomp thumb", "roblox-web", "tr.rbxcdn.com", "upstream_tr", RW_M_RO, 0, 0},
    {"join", "join", "stomp join", "rcc-rooms", "gamejoin.roblox.com", "upstream_join",
     HW_ROBLOX_WEB_METHOD_POST | HW_ROBLOX_WEB_METHOD_GET, 0, 0},
    {"avatar", "api", "stomp api", "roblox-web", "avatar.roblox.com", "upstream_avatar", RW_M_FULL, 0, 0},
    {"catalog", "api", "stomp api", "roblox-web", "catalog.roblox.com", "upstream_catalog", RW_M_RW, 0, 0},
    {"develop", "api", "stomp api", "roblox-web", "develop.roblox.com", "upstream_develop", RW_M_FULL, 0, 0},
    {"economy", "api", "stomp api", "roblox-web", "economy.roblox.com", "upstream_economy", RW_M_RW, 0, 0},
    {"friends", "api", "stomp api", "roblox-accounts", "friends.roblox.com", "upstream_friends", RW_M_RWD, 0, 0},
    {"groups", "api", "stomp api", "roblox-web", "groups.roblox.com", "upstream_groups",
     RW_M_RWP | HW_ROBLOX_WEB_METHOD_DELETE, 0, 0},
    {"voice", "api", "stomp api", "roblox-web", "voice.roblox.com", "upstream_voice", RW_M_RW, 0, 0},
    {"inventory", "api", "stomp api", "roblox-web", "inventory.roblox.com", "upstream_inventory", RW_M_RO, 0, 0},
    {"trades", "api", "stomp api", "roblox-web", "trades.roblox.com", "upstream_trades", RW_M_RW, 0, 0},
    {"presence", "api", "stomp api", "roblox-accounts", "presence.roblox.com", "upstream_presence", RW_M_RW, 0, 0},
    {"chat", "api", "stomp api", "roblox-web", "chat.roblox.com", "upstream_chat", RW_M_RW, 0, 0},
    {"privatemessages", "api", "stomp api", "roblox-accounts", "privatemessages.roblox.com", "upstream_privatemessages",
     RW_M_RWP, 0, 0},
    {"notifications", "api", "stomp api", "roblox-accounts", "notifications.roblox.com", "upstream_notifications",
     RW_M_RW, 0, 0},
    {"badges", "api", "stomp api", "roblox-web", "badges.roblox.com", "upstream_badges", RW_M_RO, 0, 0},
    {"publish", "api", "stomp api", "roblox-web", "publish.roblox.com", "upstream_publish", RW_M_RW, 0, 0},
    {"ecsv2", "telemetry", "stomp telemetry", "roblox-web", "ecsv2.roblox.com", "upstream_ecsv2", RW_M_RW, 0, 1},
    {"ephemeralcounters", "telemetry", "stomp telemetry", "roblox-web", "ephemeralcounters.api.roblox.com",
     "upstream_ephemeralcounters", RW_M_RW, 0, 1},
    {"tracing", "telemetry", "stomp telemetry", "roblox-web", "tracing.roblox.com", "upstream_tracing", RW_M_RW, 0, 1},
};

#define RW_RULE_COUNT (sizeof(K_REWRITE_RULES) / sizeof(K_REWRITE_RULES[0]))
_Static_assert(RW_RULE_COUNT <= HW_ROBLOX_WEB_MAX_RULES, "RW_RULE_COUNT exceeds HW_ROBLOX_WEB_MAX_RULES");

const hw_roblox_web_rule *hw_roblox_web_rules(size_t *count_out) {
	if (count_out) *count_out = RW_RULE_COUNT;
	return K_REWRITE_RULES;
}

const hw_roblox_web_rule *hw_roblox_web_find_rule(const char *name, size_t name_len) {
	if (!name || name_len == 0) return NULL;
	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		if (strlen(K_REWRITE_RULES[i].name) == name_len && memcmp(K_REWRITE_RULES[i].name, name, name_len) == 0) {
			return &K_REWRITE_RULES[i];
		}
	}
	return NULL;
}

// ---- Runtime dlopen(libcurl.so.4) ABI (zero compile-time third-party header dependency) -------

typedef void rw_curl;
typedef struct rw_curl_slist rw_curl_slist;
typedef size_t (*rw_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	RW_CURLE_OK = 0,
	RW_CURLE_OPERATION_TIMEDOUT = 28,
	RW_CURLOPT_WRITEDATA = 10001,
	RW_CURLOPT_URL = 10002,
	RW_CURLOPT_POSTFIELDS = 10015,
	RW_CURLOPT_USERAGENT = 10018,
	RW_CURLOPT_HTTPHEADER = 10023,
	RW_CURLOPT_HEADERDATA = 10029,
	RW_CURLOPT_CUSTOMREQUEST = 10036,
	RW_CURLOPT_ACCEPT_ENCODING = 10102,
	RW_CURLOPT_NOBODY = 44,
	RW_CURLOPT_FOLLOWLOCATION = 52,
	RW_CURLOPT_SSL_VERIFYPEER = 64,
	RW_CURLOPT_SSL_VERIFYHOST = 81,
	RW_CURLOPT_NOSIGNAL = 99,
	RW_CURLOPT_TIMEOUT_MS = 155,
	RW_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RW_CURLOPT_WRITEFUNCTION = 20011,
	RW_CURLOPT_HEADERFUNCTION = 20079,
	RW_CURLOPT_POSTFIELDSIZE_LARGE = 30120,
	RW_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rw_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	rw_curl *(*easy_init)(void);
	void (*easy_cleanup)(rw_curl *c);
	int (*easy_setopt)(rw_curl *c, int opt, ...);
	int (*easy_perform)(rw_curl *c);
	int (*easy_getinfo)(rw_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	rw_curl_slist *(*slist_append)(rw_curl_slist *list, const char *str);
	void (*slist_free_all)(rw_curl_slist *list);
} rw_curl_api;

static rw_curl_api g_rw_curl;
static pthread_once_t g_rw_curl_once = PTHREAD_ONCE_INIT;

static void rw_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rw_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                    \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_rw_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_rw_curl.field, &p_, sizeof(g_rw_curl.field)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	LOAD_SYM(easy_strerror, curl_easy_strerror);
	LOAD_SYM(slist_append, curl_slist_append);
	LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef LOAD_SYM
	g_rw_curl.handle = h;
	(void)g_rw_curl.global_init(3L);
	g_rw_curl.loaded = 1;
}

static int rw_curl_ready(void) {
	pthread_once(&g_rw_curl_once, rw_curl_load_once);
	return g_rw_curl.loaded == 1;
}

static pthread_once_t g_rw_asset_auth_once = PTHREAD_ONCE_INIT;
static int g_rw_asset_auth_ready = 0;

static void rw_asset_auth_init_once(void) {
	g_rw_asset_auth_ready = (hw_roblox_asset_session_load(NULL) == 0) ? 1 : 0;
}

static int rw_asset_auth_ready(void) {
	pthread_once(&g_rw_asset_auth_once, rw_asset_auth_init_once);
	return g_rw_asset_auth_ready;
}

static void rw_secure_zero(void *ptr, size_t len) {
	volatile unsigned char *p = (volatile unsigned char *)ptr;
	for (size_t i = 0; i < len; i++) p[i] = 0;
}

static int rw_url_is_roblox_asset_origin(const char *u) {
	return u && (strncasecmp(u, "https://assetdelivery.roblox.com/", 33) == 0 ||
	             strncasecmp(u, "https://contentdelivery.roblox.com/", 35) == 0 ||
	             strncasecmp(u, "https://thumbnails.roblox.com/", 30) == 0);
}

static rw_curl_slist *rw_append_asset_auth_cookie(rw_curl_slist *hdrs, int without_dot) {
	if (!rw_asset_auth_ready()) return hdrs;
	char cookie_hdr[8192];
	if (hw_roblox_asset_cookie_header(cookie_hdr, sizeof(cookie_hdr)) != 0) {
		rw_secure_zero(cookie_hdr, sizeof(cookie_hdr));
		return hdrs;
	}
	if (without_dot && strncmp(cookie_hdr, "Cookie: .ROBLOSECURITY=", 23) == 0) {
		memmove(cookie_hdr + 8, cookie_hdr + 9, strlen(cookie_hdr + 9) + 1);
	}
	hdrs = g_rw_curl.slist_append(hdrs, cookie_hdr);
	rw_secure_zero(cookie_hdr, sizeof(cookie_hdr));
	return hdrs;
}

// ---- Module state -----------------------------------------------------------------------------

typedef struct roblox_web_state {
	char private_url[128];
	size_t private_url_len;
	char frontend_host[RW_MAX_HOST_LEN];
	int enforce_host;
	char static_dir[PATH_MAX];
	char cdn_dir[PATH_MAX];
	char rooms_api[128];
	char accounts_api[128];
	char stomp_url[128];
	char stomp_health[128];
	char upstream_scheme[8];
	long upstream_timeout_ms;
	char rule_hosts[RW_RULE_COUNT][RW_MAX_HOST_LEN];
	int64_t started_sec;
	hw_app_pg_pool *pg;
	_Atomic uint64_t requests;
	_Atomic uint64_t proxied;
	_Atomic uint64_t telemetry_dropped;
	_Atomic uint64_t errors;
} roblox_web_state;

// ---- Helpers ----------------------------------------------------------------------------------

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || strchr(line, '\r') || strchr(line, '\n')) return;
	if (strlen(line) >= HW_APP_MAX_HDR_LINE) return;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void add_security_headers(hw_app_http_resp *resp, int is_html) {
	add_hdr(resp, "X-Content-Type-Options: nosniff");
	add_hdr(resp, "Referrer-Policy: no-referrer");
	add_hdr(resp, "Cross-Origin-Resource-Policy: same-origin");
	if (is_html) {
		add_hdr(resp, "Cross-Origin-Opener-Policy: same-origin");
		add_hdr(resp, "Cross-Origin-Embedder-Policy: require-corp");
		add_hdr(resp, "Cache-Control: no-store");
	}
}

static void json_escape(const char *in, char *out, size_t cap) {
	if (!out || cap == 0) return;
	size_t o = 0;
	for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = (char)c;
		} else if (c == '\n') {
			out[o++] = '\\';
			out[o++] = 'n';
		} else if (c == '\r') {
			out[o++] = '\\';
			out[o++] = 'r';
		} else if (c == '\t') {
			out[o++] = '\\';
			out[o++] = 't';
		} else if (c >= 0x20 && c != 0x7f) {
			out[o++] = (char)c;
		}
	}
	out[o] = '\0';
}

static int valid_prefix(const char *s) {
	if (!s || s[0] != '/') return 0;
	size_t n = strlen(s);
	if (n < 2 || n >= 120) return 0;
	if (s[n - 1] == '/') return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '_' ||
		      c == '-')) {
			return 0;
		}
		if (c == '/' && i > 0 && s[i - 1] == '/') return 0;
	}
	return 1;
}

static int valid_host_str(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n >= RW_MAX_HOST_LEN) return 0;
	int seen_colon = 0;
	size_t host_len = 0;
	unsigned long port = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == ':') {
			if (seen_colon || i == 0 || i + 1 == n) return 0;
			seen_colon = 1;
			host_len = i;
			continue;
		}
		if (seen_colon) {
			if (!(c >= '0' && c <= '9')) return 0;
			port = port * 10UL + (unsigned long)(c - '0');
			if (port > 65535UL) return 0;
		} else {
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
				return 0;
			}
			if (c == '.' && i > 0 && s[i - 1] == '.') return 0;
		}
	}
	if (!seen_colon) host_len = n;
	if (host_len == 0) return 0;
	if (s[0] == '.' || s[0] == '-' || s[host_len - 1] == '.' || s[host_len - 1] == '-') return 0;
	if (seen_colon && port == 0) return 0;
	return 1;
}

static int host_matches_frontend(const char *req_host, const char *configured) {
	if (!req_host || !req_host[0] || !configured || !configured[0]) return 0;
	const char *colon = strchr(req_host, ':');
	size_t rlen = colon ? (size_t)(colon - req_host) : strlen(req_host);
	const char *ccolon = strchr(configured, ':');
	size_t clen = ccolon ? (size_t)(ccolon - configured) : strlen(configured);
	return rlen == clen && strncasecmp(req_host, configured, rlen) == 0;
}

static int is_loopback_host(const char *req_host) {
	if (!req_host || !req_host[0]) return 0;
	if (host_matches_frontend(req_host, "localhost") || host_matches_frontend(req_host, "127.0.0.1")) {
		return 1;
	}
	const char *colon = strchr(req_host, ':');
	size_t hlen = colon ? (size_t)(colon - req_host) : strlen(req_host);
	if (hlen < 7 || hlen > 15 || strncmp(req_host, "127.", 4) != 0) return 0;
	int dots = 1;
	for (size_t i = 4; i < hlen; i++) {
		char c = req_host[i];
		if (c == '.') {
			dots++;
		} else if (c < '0' || c > '9') {
			return 0;
		}
	}
	return dots == 3;
}

static int contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (strncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static int safe_upstream_target(const char *path, const char *query) {
	if (!path || path[0] != '/') return 0;
	if (strstr(path, "..") || strstr(path, "//") || strchr(path, '\\') || strchr(path, '@') || strchr(path, '#') ||
	    strstr(path, "://")) {
		return 0;
	}
	if (contains_ci(path, "%2e") || contains_ci(path, "%2f") || contains_ci(path, "%5c") ||
	    contains_ci(path, "%00") || contains_ci(path, "%0a") || contains_ci(path, "%0d") ||
	    contains_ci(path, ".roblosecurity") || contains_ci(path, "hw_roblox_sid") ||
	    contains_ci(path, "__estrogen_fw")) {
		return 0;
	}
	for (const char *p = path; *p; p++) {
		unsigned char c = (unsigned char)*p;
		// Allow ASCII space (0x20) so decoded Roblox texture paths serve locally.
		if (c < 0x20 || c == 0x7f) return 0;
	}
	if (query && query[0]) {
		if (contains_ci(query, "%00") || contains_ci(query, "%0a") || contains_ci(query, "%0d") ||
		    contains_ci(query, ".roblosecurity") || contains_ci(query, "hw_roblox_sid") ||
		    contains_ci(query, "__estrogen_fw")) {
			return 0;
		}
		for (const char *p = query; *p; p++) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x21 || c == 0x7f) return 0;
		}
	}
	return 1;
}

static uint32_t method_bit(const char *method) {
	if (!method) return 0;
	if (strcmp(method, "GET") == 0) return HW_ROBLOX_WEB_METHOD_GET;
	if (strcmp(method, "HEAD") == 0) return HW_ROBLOX_WEB_METHOD_HEAD;
	if (strcmp(method, "POST") == 0) return HW_ROBLOX_WEB_METHOD_POST;
	if (strcmp(method, "PATCH") == 0) return HW_ROBLOX_WEB_METHOD_PATCH;
	if (strcmp(method, "PUT") == 0) return HW_ROBLOX_WEB_METHOD_PUT;
	if (strcmp(method, "DELETE") == 0) return HW_ROBLOX_WEB_METHOD_DELETE;
	return 0;
}

static void format_method_list(uint32_t mask, int include_options, char *out, size_t cap) {
	static const struct {
		uint32_t bit;
		const char *name;
	} map[] = {
	    {HW_ROBLOX_WEB_METHOD_GET, "GET"},       {HW_ROBLOX_WEB_METHOD_HEAD, "HEAD"},
	    {HW_ROBLOX_WEB_METHOD_POST, "POST"},     {HW_ROBLOX_WEB_METHOD_PATCH, "PATCH"},
	    {HW_ROBLOX_WEB_METHOD_PUT, "PUT"},       {HW_ROBLOX_WEB_METHOD_DELETE, "DELETE"},
	};
	if (!out || cap == 0) return;
	out[0] = '\0';
	int pos = 0;
	int first = 1;
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if ((mask & map[i].bit) == 0) continue;
		int n = snprintf(out + pos, cap - (size_t)pos, "%s%s", first ? "" : ", ", map[i].name);
		if (n <= 0 || (size_t)(pos + n) >= cap) break;
		pos += n;
		first = 0;
	}
	if (include_options) {
		(void)snprintf(out + pos, cap - (size_t)pos, "%sOPTIONS", first ? "" : ", ");
	}
}

static void format_allow_methods(uint32_t mask, char *out, size_t cap) {
	char list[80];
	format_method_list(mask, 0, list, sizeof(list));
	snprintf(out, cap, "Allow: %s", list);
}

static void respond_method_not_allowed(hw_app_http_resp *resp, const char *allow_hdr, const char *json_body) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	if (allow_hdr && allow_hdr[0]) add_hdr(resp, allow_hdr);
	hw_app_http_resp_set_json(resp, 405, json_body);
}

static const char *mime_for_path(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot) return "application/octet-stream";
	if (strcasecmp(dot, ".html") == 0) return "text/html; charset=utf-8";
	if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
	if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
	if (strcasecmp(dot, ".json") == 0 || strcasecmp(dot, ".map") == 0) return "application/json; charset=utf-8";
	if (strcasecmp(dot, ".wasm") == 0) return "application/wasm";
	if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
	if (strcasecmp(dot, ".png") == 0) return "image/png";
	if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
	if (strcasecmp(dot, ".webp") == 0) return "image/webp";
	if (strcasecmp(dot, ".gif") == 0) return "image/gif";
	if (strcasecmp(dot, ".ico") == 0) return "image/x-icon";
	if (strcasecmp(dot, ".ttf") == 0) return "font/ttf";
	if (strcasecmp(dot, ".otf") == 0) return "font/otf";
	if (strcasecmp(dot, ".woff") == 0) return "font/woff";
	if (strcasecmp(dot, ".woff2") == 0) return "font/woff2";
	if (strcasecmp(dot, ".xml") == 0) return "application/xml; charset=utf-8";
	if (strcasecmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
	if (strcasecmp(dot, ".mp3") == 0) return "audio/mpeg";
	if (strcasecmp(dot, ".ogg") == 0) return "audio/ogg";
	if (strcasecmp(dot, ".wav") == 0) return "audio/wav";
	if (strcasecmp(dot, ".mp4") == 0) return "video/mp4";
	if (strcasecmp(dot, ".webm") == 0) return "video/webm";
	return "application/octet-stream";
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int rw_origin_is_allowed(const roblox_web_state *st, const hw_app_http_req *req, const char *origin) {
	if (!st || !origin || !origin[0]) return 0;
	const char *host = NULL;
	if (strncasecmp(origin, "https://", 8) == 0) {
		host = origin + 8;
	} else if (strncasecmp(origin, "http://", 7) == 0) {
		host = origin + 7;
	} else {
		return 0;
	}
	if (!valid_host_str(host)) return 0;
	if (host_matches_frontend(host, st->frontend_host)) return 1;
	if (!st->enforce_host) {
		if (req && req->host && host_matches_frontend(host, req->host)) return 1;
		if (host_matches_frontend(host, "127.0.0.1") || host_matches_frontend(host, "localhost")) return 1;
	}
	return 0;
}

static void add_cors_headers_if_allowed(const roblox_web_state *st, const hw_app_http_req *req,
                                        hw_app_http_resp *resp) {
	const char *origin = req_hdr(req, "Origin");
	if (!origin || !origin[0]) return;
	add_hdr(resp, "Vary: Origin");
	if (!rw_origin_is_allowed(st, req, origin)) return;
	char acao[256];
	int n = snprintf(acao, sizeof(acao), "Access-Control-Allow-Origin: %s", origin);
	if (n > 0 && (size_t)n < sizeof(acao)) {
		add_hdr(resp, acao);
		add_hdr(resp, "Access-Control-Allow-Credentials: true");
		add_hdr(resp, "Access-Control-Expose-Headers: X-CSRF-Token, Retry-After, "
		              "X-Roblox-Upstream-Rule, X-Roblox-Upstream-Status");
	}
}

static int rw_hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int rw_url_decode(const char *src, size_t src_len, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	size_t o = 0;
	for (size_t i = 0; i < src_len; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '+') {
			c = ' ';
		} else if (c == '%') {
			if (i + 2 >= src_len) return -1;
			int hi = rw_hex_val(src[i + 1]);
			int lo = rw_hex_val(src[i + 2]);
			if (hi < 0 || lo < 0) return -1;
			c = (unsigned char)((hi << 4) | lo);
			i += 2;
		}
		if (c < 0x20 || c == 0x7f) return -1;
		if (o + 1 >= out_cap) return -1;
		out[o++] = (char)c;
	}
	out[o] = '\0';
	return 0;
}

static int rw_cookie_get(const hw_app_http_req *req, const char *name, char *out, size_t cap) {
	if (!req || !name || !out || cap == 0) return 0;
	const char *cookie = req_hdr(req, "Cookie");
	if (!cookie || !cookie[0]) return 0;
	size_t nlen = strlen(name);
	const char *p = cookie;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *semi = strchr(p, ';');
		size_t plen = semi ? (size_t)(semi - p) : strlen(p);
		if (plen > nlen && strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			size_t vlen = plen - nlen - 1;
			const char *val = p + nlen + 1;
			while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) vlen--;
			if (vlen >= cap) return 0;
			memcpy(out, val, vlen);
			out[vlen] = '\0';
			return 1;
		}
		p = semi ? semi + 1 : p + plen;
	}
	return 0;
}

static int rw_form_kv_get(const char *s, const char *key, char *out, size_t cap) {
	if (!s || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = s;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			if (rw_url_decode(p + klen + 1, plen - klen - 1, out, cap) == 0) return 1;
			return 0;
		}
		p = amp ? amp + 1 : p + plen;
	}
	return 0;
}

static int rw_form_kv_get_ci(const char *s, const char *key, char *out, size_t cap) {
	if (!s || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = s;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncasecmp(p, key, klen) == 0 && p[klen] == '=') {
			if (rw_url_decode(p + klen + 1, plen - klen - 1, out, cap) == 0) return 1;
			return 0;
		}
		p = amp ? amp + 1 : p + plen;
	}
	return 0;
}

static int rw_valid_id_token(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
			return 0;
		}
	}
	return 1;
}

static int rw_valid_ticket_token(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.')) {
			return 0;
		}
	}
	return 1;
}

static int rw_valid_username(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.' || c == ' ')) {
			return 0;
		}
	}
	return 1;
}

static unsigned long long rw_json_get_u64(const char *json, const char *k1, const char *k2) {
	const char *p = json ? strstr(json, k1) : NULL;
	if (!p && json && k2) p = strstr(json, k2);
	if (!p) return 0;
	const char *colon = strchr(p, ':');
	if (!colon) return 0;
	colon++;
	while (*colon == ' ' || *colon == '\t' || *colon == '\r' || *colon == '\n' || *colon == '"') colon++;
	if (*colon < '0' || *colon > '9') return 0;
	char *endp = NULL;
	errno = 0;
	unsigned long long v = strtoull(colon, &endp, 10);
	return (errno == 0 && endp != colon) ? v : 0;
}

static void rw_json_get_id_token(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return;
	const char *p = strstr(json, key);
	if (!p) return;
	const char *colon = strchr(p, ':');
	if (!colon) return;
	const char *vp = colon + 1;
	while (*vp == ' ' || *vp == '\t' || *vp == '\r' || *vp == '\n') vp++;
	if (*vp != '"') return;
	const char *q1 = vp + 1;
	size_t j = 0;
	while (q1[j] && q1[j] != '"' && j + 1 < cap) {
		unsigned char c = (unsigned char)q1[j];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
			return;
		}
		out[j] = (char)c;
		j++;
	}
	if (q1[j] != '"') return;
	out[j] = '\0';
}

static int rw_parse_i64_strict(const char *s, long long *out) {
	if (!s || !s[0] || !out) return 0;
	const char *p = s;
	if (*p == '-') p++;
	if (*p < '0' || *p > '9') return 0;
	for (const char *q = p; *q; q++) {
		if (*q < '0' || *q > '9') return 0;
	}
	char *endp = NULL;
	errno = 0;
	long long v = strtoll(s, &endp, 10);
	if (errno != 0 || endp == s || *endp != '\0' || v == 0) return 0;
	*out = v;
	return 1;
}

static int accept_encoding_has(const char *ae, const char *enc) {
	if (!ae || !*ae || !enc || !*enc) return 0;
	size_t elen = strlen(enc);
	const char *p = ae;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ',' && *p != ';' && *p != ' ' && *p != '\t') p++;
		size_t tlen = (size_t)(p - tok);
		int matched = (tlen == elen && strncasecmp(tok, enc, elen) == 0);
		int rejected = 0;
		while (*p && *p != ',') {
			if (*p == ';') {
				p++;
				while (*p == ' ' || *p == '\t') p++;
				if ((*p == 'q' || *p == 'Q') && p[1] == '=') {
					p += 2;
					while (*p == ' ' || *p == '\t') p++;
					if (*p == '0') {
						const char *q = p + 1;
						if (*q == '.') {
							q++;
							while (*q == '0') q++;
						}
						if (*q == '\0' || *q == ',' || *q == ';' || *q == ' ' || *q == '\t') {
							rejected = 1;
						}
					}
				}
			} else {
				p++;
			}
		}
		if (matched && !rejected) return 1;
	}
	return 0;
}

// Serve a regular file contained strictly under `root_dir` via sendfile (`resp->file_fd`).
// When `immutable_cdn` is nonzero, prefers precompressed `.zst`/`.br`/`.gz` sidecars matching
// `Accept-Encoding` and sets `Cache-Control: public, max-age=31536000, immutable`.
static int serve_contained_file(const char *root_dir, const char *rel_path, const hw_app_http_req *req,
                                hw_app_http_resp *resp, int is_html, int immutable_cdn) {
	if (!root_dir || !root_dir[0] || !rel_path || !rel_path[0] || !req || !req->method) return 0;
	if (rel_path[0] == '/' || strstr(rel_path, "..") || strchr(rel_path, '\\')) return -1;
	if (contains_ci(rel_path, ".roblosecurity")) return -1;

	char real_root[PATH_MAX];
	if (!hw_sys_realpath(root_dir, real_root, sizeof(real_root))) return 0;

	char candidate[PATH_MAX];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", real_root, rel_path);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) return -1;

	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) return 0;

	size_t rlen = strlen(real_root);
	if (strncmp(real_file, real_root, rlen) != 0 || real_file[rlen] != '/') return -1;

	const char *mime = mime_for_path(real_file);
	const char *serve_path = real_file;
	const char *chosen_enc = NULL;
	char sidecar_cand[PATH_MAX];
	char sidecar_real[PATH_MAX];

	if (immutable_cdn) {
		const char *ae = req_hdr(req, "Accept-Encoding");
		static const struct {
			const char *enc;
			const char *ext;
		} sidecars[] = {
		    {"zstd", ".zst"},
		    {"br", ".br"},
		    {"gzip", ".gz"},
		};
		for (size_t i = 0; i < sizeof(sidecars) / sizeof(sidecars[0]); i++) {
			if (!accept_encoding_has(ae, sidecars[i].enc)) continue;
			int sn = snprintf(sidecar_cand, sizeof(sidecar_cand), "%s%s", real_file, sidecars[i].ext);
			if (sn <= 0 || (size_t)sn >= sizeof(sidecar_cand)) continue;
			if (!hw_sys_realpath(sidecar_cand, sidecar_real, sizeof(sidecar_real))) continue;
			if (strncmp(sidecar_real, real_root, rlen) != 0 || sidecar_real[rlen] != '/') continue;
			struct stat sst;
			if (stat(sidecar_real, &sst) == 0 && S_ISREG(sst.st_mode)) {
				serve_path = sidecar_real;
				chosen_enc = sidecars[i].enc;
				break;
			}
		}
	}

	int fd = open(serve_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;

	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return 0;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
	add_security_headers(resp, is_html);
	if (immutable_cdn) {
		const char *base_name = strrchr(real_file, '/');
		base_name = base_name ? base_name + 1 : real_file;
		int mutable_shim = strcmp(base_name, "WasmLoader.js") == 0 || strcmp(base_name, "WasmPlayer.js") == 0 ||
		                   strcmp(base_name, "WebClient.js") == 0 || strcmp(base_name, "stub.js") == 0 ||
		                   strcmp(base_name, "ClientSettings.json") == 0;
		add_hdr(resp, mutable_shim ? "Cache-Control: public, max-age=60"
		                           : "Cache-Control: public, max-age=31536000, immutable");
		add_hdr(resp, "Vary: Accept-Encoding");
		if (chosen_enc) {
			char ce[64];
			snprintf(ce, sizeof(ce), "Content-Encoding: %s", chosen_enc);
			add_hdr(resp, ce);
		}
	}
	resp->file_size = (uint64_t)st.st_size;
	if (strcmp(req->method, "HEAD") == 0) {
		close(fd);
		resp->file_fd = -1;
		resp->head_content_length = (uint64_t)st.st_size;
		resp->has_head_len = 1;
	} else {
		resp->file_fd = fd;
	}
	return 1;
}

#define RW_LOCAL_PLACES_DIR "/var/www/roblox/places"

typedef struct {
	int64_t place_id;
	const char *local_file;
	const char *fallback;
} rw_template_entry;

static const rw_template_entry K_OFFICIAL_TEMPLATES[] = {
    {95206881LL, "95206881.rbxlx", "baseplate.rbxlx"},     // Baseplate
    {6560363541LL, "6560363541.rbxlx", "baseplate.rbxlx"}, // Classic Baseplate
    {95206192LL, "95206192.rbxlx", NULL},                  // Flat Terrain
    {18636963376LL, "18636963376.rbxlx", NULL},            // Platformer
    {17823019220LL, "17823019220.rbxlx", NULL},            // Laser Tag
    {84442400172515LL, "84442400172515.rbxlx", NULL},      // [Studio Beta] Boneheads
    {110446511895848LL, "110446511895848.rbxlx", NULL},    // UGC Homestore
    {17823017290LL, "17823017290.rbxlx", NULL},            // FPS System
    {16078915506LL, "16078915506.rbxlx", NULL},            // Racing
    {203812057LL, "203812057.rbxlx", NULL},                // Classic Obby
    {520390648LL, "520390648.rbxlx", NULL},                // Village
    {203810088LL, "203810088.rbxlx", NULL},                // Castle
    {366130569LL, "366130569.rbxlx", NULL},                // Suburban
    {264719325LL, "264719325.rbxlx", NULL},                // Pirate Island
    {379736082LL, "379736082.rbxlx", "baseplate.rbxlx"},   // Starting Place
    {13165709401LL, "13165709401.rbxlx", NULL},            // Modern City
};

static const rw_template_entry *rw_find_official_template(int64_t id) {
	for (size_t i = 0; i < sizeof(K_OFFICIAL_TEMPLATES) / sizeof(K_OFFICIAL_TEMPLATES[0]); i++) {
		if (K_OFFICIAL_TEMPLATES[i].place_id == id) return &K_OFFICIAL_TEMPLATES[i];
	}
	return NULL;
}

static const char *rw_find_archive_seed_file(int64_t id) {
	for (size_t i = 0; i < HW_ARCHIVE_SEED_REAL_COUNT; i++) {
		if (HW_ARCHIVE_SEED_REAL[i].place_id == id) return HW_ARCHIVE_SEED_REAL[i].place_file;
	}
	for (size_t i = 0; i < HW_ARCHIVE_SEED_SYNTH_COUNT; i++) {
		if (HW_ARCHIVE_SEED_SYNTH[i].place_id == id) return HW_ARCHIVE_SEED_SYNTH[i].place_file;
	}
	return NULL;
}

static const char K_BUILTIN_BASEPLATE_RBXLX[] =
    "<roblox xmlns:xmime=\"http://www.w3.org/2005/05/xmlmime\" "
    "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
    "xsi:noNamespaceSchemaLocation=\"http://www.roblox.com/roblox.xsd\" version=\"4\">\n"
    "  <External>null</External>\n"
    "  <External>nil</External>\n"
    "  <Item class=\"Workspace\" referent=\"RBX0\">\n"
    "    <Properties>\n"
    "      <string name=\"Name\">Workspace</string>\n"
    "    </Properties>\n"
    "    <Item class=\"Part\" referent=\"RBX1\">\n"
    "      <Properties>\n"
    "        <string name=\"Name\">Baseplate</string>\n"
    "        <bool name=\"Anchored\">true</bool>\n"
    "        <CoordinateFrame name=\"CFrame\">"
    "<X>0</X><Y>-8</Y><Z>0</Z>"
    "<R00>1</R00><R01>0</R01><R02>0</R02>"
    "<R10>0</R10><R11>1</R11><R12>0</R12>"
    "<R20>0</R20><R21>0</R21><R22>1</R22>"
    "</CoordinateFrame>\n"
    "        <Vector3 name=\"size\"><X>2048</X><Y>16</Y><Z>2048</Z></Vector3>\n"
    "        <Color3uint8 name=\"Color3uint8\">4284770156</Color3uint8>\n"
    "      </Properties>\n"
    "    </Item>\n"
    "    <Item class=\"SpawnLocation\" referent=\"RBX2\">\n"
    "      <Properties>\n"
    "        <string name=\"Name\">SpawnLocation</string>\n"
    "        <bool name=\"Anchored\">true</bool>\n"
    "        <CoordinateFrame name=\"CFrame\">"
    "<X>0</X><Y>0.5</Y><Z>0</Z>"
    "<R00>1</R00><R01>0</R01><R02>0</R02>"
    "<R10>0</R10><R11>1</R11><R12>0</R12>"
    "<R20>0</R20><R21>0</R21><R22>1</R22>"
    "</CoordinateFrame>\n"
    "        <Vector3 name=\"size\"><X>12</X><Y>1</Y><Z>12</Z></Vector3>\n"
    "        <Color3uint8 name=\"Color3uint8\">4291349198</Color3uint8>\n"
    "      </Properties>\n"
    "    </Item>\n"
    "  </Item>\n"
    "</roblox>\n";

static const char K_BUILTIN_CLASSIC_BASEPLATE_RBXLX[] =
    "<roblox xmlns:xmime=\"http://www.w3.org/2005/05/xmlmime\" "
    "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
    "xsi:noNamespaceSchemaLocation=\"http://www.roblox.com/roblox.xsd\" version=\"4\">\n"
    "  <External>null</External>\n"
    "  <External>nil</External>\n"
    "  <Item class=\"Workspace\" referent=\"RBX0\">\n"
    "    <Properties>\n"
    "      <string name=\"Name\">Workspace</string>\n"
    "    </Properties>\n"
    "    <Item class=\"Part\" referent=\"RBX1\">\n"
    "      <Properties>\n"
    "        <string name=\"Name\">Baseplate</string>\n"
    "        <bool name=\"Anchored\">true</bool>\n"
    "        <CoordinateFrame name=\"CFrame\">"
    "<X>0</X><Y>-10</Y><Z>0</Z>"
    "<R00>1</R00><R01>0</R01><R02>0</R02>"
    "<R10>0</R10><R11>1</R11><R12>0</R12>"
    "<R20>0</R20><R21>0</R21><R22>1</R22>"
    "</CoordinateFrame>\n"
    "        <Vector3 name=\"size\"><X>512</X><Y>20</Y><Z>512</Z></Vector3>\n"
    "        <Color3uint8 name=\"Color3uint8\">4288914085</Color3uint8>\n"
    "      </Properties>\n"
    "    </Item>\n"
    "    <Item class=\"SpawnLocation\" referent=\"RBX2\">\n"
    "      <Properties>\n"
    "        <string name=\"Name\">SpawnLocation</string>\n"
    "        <bool name=\"Anchored\">true</bool>\n"
    "        <CoordinateFrame name=\"CFrame\">"
    "<X>0</X><Y>0.5</Y><Z>0</Z>"
    "<R00>1</R00><R01>0</R01><R02>0</R02>"
    "<R10>0</R10><R11>1</R11><R12>0</R12>"
    "<R20>0</R20><R21>0</R21><R22>1</R22>"
    "</CoordinateFrame>\n"
    "        <Vector3 name=\"size\"><X>12</X><Y>1</Y><Z>12</Z></Vector3>\n"
    "        <Color3uint8 name=\"Color3uint8\">4291349198</Color3uint8>\n"
    "      </Properties>\n"
    "    </Item>\n"
    "  </Item>\n"
    "</roblox>\n";

static int serve_local_template_place(int64_t asset_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      const char *rule_name) {
	const rw_template_entry *entry = rw_find_official_template(asset_id);
	int rc = 0;
	const char *cache_hdr = "X-Roblox-Cache: local-template";

	if (entry) {
		rc = serve_contained_file(RW_LOCAL_PLACES_DIR, entry->local_file, req, resp, 0, 0);
		if (rc != 1) {
			char rel[64];
			snprintf(rel, sizeof(rel), "%lld.rbxl", (long long)asset_id);
			rc = serve_contained_file(RW_LOCAL_PLACES_DIR, rel, req, resp, 0, 0);
		}
		if (rc != 1 && (asset_id == 95206881LL || asset_id == 379736082LL)) {
			size_t blen = sizeof(K_BUILTIN_BASEPLATE_RBXLX) - 1;
			if (strcmp(req->method, "HEAD") == 0) {
				resp->status = 200;
				resp->head_content_length = (uint64_t)blen;
				resp->has_head_len = 1;
				add_security_headers(resp, 0);
				cache_hdr = "X-Roblox-Cache: builtin-baseplate";
				rc = 1;
			} else if (hw_app_http_resp_set_body(resp, K_BUILTIN_BASEPLATE_RBXLX, blen) == 0) {
				resp->status = 200;
				add_security_headers(resp, 0);
				cache_hdr = "X-Roblox-Cache: builtin-baseplate";
				rc = 1;
			}
		} else if (rc != 1 && asset_id == 6560363541LL) {
			size_t blen = sizeof(K_BUILTIN_CLASSIC_BASEPLATE_RBXLX) - 1;
			if (strcmp(req->method, "HEAD") == 0) {
				resp->status = 200;
				resp->head_content_length = (uint64_t)blen;
				resp->has_head_len = 1;
				add_security_headers(resp, 0);
				cache_hdr = "X-Roblox-Cache: builtin-baseplate";
				rc = 1;
			} else if (hw_app_http_resp_set_body(resp, K_BUILTIN_CLASSIC_BASEPLATE_RBXLX, blen) == 0) {
				resp->status = 200;
				add_security_headers(resp, 0);
				cache_hdr = "X-Roblox-Cache: builtin-baseplate";
				rc = 1;
			}
		} else if (rc != 1 && entry->fallback) {
			rc = serve_contained_file(RW_LOCAL_PLACES_DIR, entry->fallback, req, resp, 0, 0);
		}
	} else {
		cache_hdr = "X-Roblox-Cache: local-place";
		char rel[64];
		snprintf(rel, sizeof(rel), "%lld.rbxl", (long long)asset_id);
		rc = serve_contained_file(RW_LOCAL_PLACES_DIR, rel, req, resp, 0, 0);
		if (rc != 1) {
			const char *seed_file = rw_find_archive_seed_file(asset_id);
			if (seed_file && *seed_file) {
				rc = serve_contained_file(RW_LOCAL_PLACES_DIR, seed_file, req, resp, 0, 0);
			}
		}
	}

	if (rc != 1) {
		// Fall through to the authenticated assetdelivery.roblox.com proxy when not staged locally.
		return 0;
	}

	char hdr_rule[128];
	snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule_name);
	memcpy(resp->content_type, "application/octet-stream", sizeof("application/octet-stream"));
	add_hdr(resp, "Cache-Control: no-store");
	add_hdr(resp, hdr_rule);
	add_hdr(resp, cache_hdr);
	return 1;
}

// ---- Config parsing ---------------------------------------------------------------------------

static void apply_kv(roblox_web_state *st, const char *k, const char *v) {
	if (!k || !v || !*k) return;
	if (strcmp(k, "private_url") == 0) {
		if (valid_prefix(v)) {
			snprintf(st->private_url, sizeof(st->private_url), "%.*s", (int)(sizeof(st->private_url) - 1), v);
			st->private_url_len = strlen(st->private_url);
		}
	} else if (strcmp(k, "frontend_host") == 0) {
		if (valid_host_str(v))
			snprintf(st->frontend_host, sizeof(st->frontend_host), "%.*s", (int)(sizeof(st->frontend_host) - 1), v);
	} else if (strcmp(k, "enforce_host") == 0) {
		st->enforce_host = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "on") == 0) ? 1 : 0;
	} else if (strcmp(k, "static_dir") == 0) {
		if (*v) snprintf(st->static_dir, sizeof(st->static_dir), "%.*s", (int)(sizeof(st->static_dir) - 1), v);
	} else if (strcmp(k, "cdn_dir") == 0) {
		snprintf(st->cdn_dir, sizeof(st->cdn_dir), "%.*s", (int)(sizeof(st->cdn_dir) - 1), v);
	} else if (strcmp(k, "rooms_api") == 0) {
		if (valid_prefix(v))
			snprintf(st->rooms_api, sizeof(st->rooms_api), "%.*s", (int)(sizeof(st->rooms_api) - 1), v);
	} else if (strcmp(k, "accounts_api") == 0) {
		if (valid_prefix(v)) snprintf(st->accounts_api, sizeof(st->accounts_api), "%s", v);
	} else if (strcmp(k, "stomp_url") == 0) {
		if (valid_prefix(v)) snprintf(st->stomp_url, sizeof(st->stomp_url), "%s", v);
	} else if (strcmp(k, "stomp_health") == 0) {
		if (valid_prefix(v)) snprintf(st->stomp_health, sizeof(st->stomp_health), "%s", v);
	} else if (strcmp(k, "upstream_scheme") == 0) {
		if (strcasecmp(v, "https") == 0) {
			snprintf(st->upstream_scheme, sizeof(st->upstream_scheme), "https");
		} else if (strcasecmp(v, "http") == 0) {
			snprintf(st->upstream_scheme, sizeof(st->upstream_scheme), "http");
		}
	} else if (strcmp(k, "upstream_timeout_ms") == 0) {
		char *end = NULL;
		long ms = strtol(v, &end, 10);
		if (end && *end == '\0' && ms >= RW_MIN_TIMEOUT_MS && ms <= RW_MAX_TIMEOUT_MS) {
			st->upstream_timeout_ms = ms;
		}
	} else {
		for (size_t i = 0; i < RW_RULE_COUNT; i++) {
			if (strcmp(k, K_REWRITE_RULES[i].config_key) == 0 && valid_host_str(v)) {
				snprintf(st->rule_hosts[i], sizeof(st->rule_hosts[i]), "%s", v);
			}
		}
	}
}

static void load_env_overrides(roblox_web_state *st) {
	static const struct {
		const char *env;
		const char *key;
	} env_map[] = {
	    {"HW_ROBLOX_WEB_PRIVATE_URL", "private_url"},
	    {"HW_ROBLOX_WEB_FRONTEND_HOST", "frontend_host"},
	    {"HW_ROBLOX_WEB_ENFORCE_HOST", "enforce_host"},
	    {"HW_ROBLOX_WEB_STATIC_DIR", "static_dir"},
	    {"HW_ROBLOX_WEB_CDN_DIR", "cdn_dir"},
	    {"HW_ROBLOX_WEB_ROOMS_API", "rooms_api"},
	    {"HW_ROBLOX_WEB_ACCOUNTS_API", "accounts_api"},
	    {"HW_ROBLOX_WEB_STOMP_URL", "stomp_url"},
	    {"HW_ROBLOX_WEB_STOMP_HEALTH", "stomp_health"},
	    {"HW_ROBLOX_WEB_UPSTREAM_SCHEME", "upstream_scheme"},
	    {"HW_ROBLOX_WEB_UPSTREAM_TIMEOUT_MS", "upstream_timeout_ms"},
	};
	for (size_t i = 0; i < sizeof(env_map) / sizeof(env_map[0]); i++) {
		const char *val = getenv(env_map[i].env);
		if (val && val[0]) apply_kv(st, env_map[i].key, val);
	}
	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		char env_name[96];
		size_t klen = strlen(K_REWRITE_RULES[i].config_key);
		if (klen + 16 >= sizeof(env_name)) continue;
		memcpy(env_name, "HW_ROBLOX_WEB_", 14);
		for (size_t j = 0; j < klen; j++) {
			env_name[14 + j] = (char)toupper((unsigned char)K_REWRITE_RULES[i].config_key[j]);
		}
		env_name[14 + klen] = '\0';
		const char *val = getenv(env_name);
		if (val && val[0]) apply_kv(st, K_REWRITE_RULES[i].config_key, val);
	}
}

static void parse_arg_string(roblox_web_state *st, const char *arg) {
	if (!arg || !*arg) return;
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ' ' && *p != '\t' && *p != ';' && *p != ',') p++;
		size_t tlen = (size_t)(p - tok);
		const char *eq = memchr(tok, '=', tlen);
		if (!eq || eq == tok) continue;
		size_t klen = (size_t)(eq - tok);
		size_t vlen = tlen - klen - 1;
		if (klen >= 64 || vlen >= PATH_MAX) continue;
		char key[64];
		char val[PATH_MAX];
		memcpy(key, tok, klen);
		key[klen] = '\0';
		memcpy(val, eq + 1, vlen);
		val[vlen] = '\0';
		apply_kv(st, key, val);
	}
}

// ---- Upstream HTTP/S proxy through libcurl (bounded, cookie-safe) -----------------------------

typedef struct rw_proxy_acc {
	uint8_t *buf;
	size_t len;
	size_t cap;
	int overflow;
	char content_type[128];
	char location[RW_MAX_URL_LEN];
	char csrf_token[192];
	char retry_after[64];
	uint64_t content_length;
	int has_content_length;
	char set_cookies[4][HW_APP_MAX_HDR_LINE];
	size_t set_cookie_count;
} rw_proxy_acc;

static size_t rw_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	rw_proxy_acc *acc = ud;
	if (!acc) return 0;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		acc->overflow = 1;
		return 0;
	}
	size_t n = size * nmemb;
	if (n == 0) return 0;
	if (acc->len > HW_ROBLOX_WEB_MAX_RESP_BODY || n > HW_ROBLOX_WEB_MAX_RESP_BODY - acc->len) {
		acc->overflow = 1;
		return 0;
	}
	if (acc->len + n > acc->cap) {
		size_t ncap = acc->cap ? acc->cap * 2 : 16384;
		while (ncap < acc->len + n) ncap *= 2;
		if (ncap > HW_ROBLOX_WEB_MAX_RESP_BODY) ncap = HW_ROBLOX_WEB_MAX_RESP_BODY;
		uint8_t *nb = realloc(acc->buf, ncap);
		if (!nb) {
			acc->overflow = 1;
			return 0;
		}
		acc->buf = nb;
		acc->cap = ncap;
	}
	memcpy(acc->buf + acc->len, ptr, n);
	acc->len += n;
	return n;
}

static int sanitize_set_cookie(const char *raw, char *out, size_t cap) {
	if (!raw || !*raw || cap < 64) return -1;
	while (*raw == ' ' || *raw == '\t') raw++;
	const char *semi = strchr(raw, ';');
	size_t nv_len = semi ? (size_t)(semi - raw) : strlen(raw);
	while (nv_len > 0 &&
	       (raw[nv_len - 1] == ' ' || raw[nv_len - 1] == '\t' || raw[nv_len - 1] == '\r' || raw[nv_len - 1] == '\n')) {
		nv_len--;
	}
	const char *eq = memchr(raw, '=', nv_len);
	if (nv_len == 0 || !eq || eq == raw) return -1;
	for (const char *p = raw; p < eq; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20 || c == 0x7f || c == ';') return -1;
	}
	for (size_t i = 0; i < nv_len; i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c < 0x20 || c == 0x7f) return -1;
	}
	int n = snprintf(out, cap, "Set-Cookie: %.*s; Path=/; HttpOnly; SameSite=Lax; Secure", (int)nv_len, raw);
	if (n <= 0 || (size_t)n >= cap) return -1;
	return 0;
}

static int64_t rw_query_get_i64(const char *query, const char *key) {
	if (!query || !key || !key[0]) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (strncasecmp(p, key, klen) == 0 && p[klen] == '=') {
			const char *v = p + klen + 1;
			if (*v >= '0' && *v <= '9') {
				char *endp = NULL;
				errno = 0;
				long long parsed = strtoll(v, &endp, 10);
				if (errno == 0 && endp != v && (*endp == '\0' || *endp == '&') && parsed > 0) {
					return (int64_t)parsed;
				}
			}
		}
		const char *amp = strchr(p, '&');
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static int rw_query_has_key(const char *query, const char *key) {
	if (!query || !key || !key[0]) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (strncasecmp(p, key, klen) == 0 && p[klen] == '=') return 1;
		const char *amp = strchr(p, '&');
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static const char *find_ci_in_range(const char *start, const char *end, const char *needle) {
	if (!start || !needle || !*needle) return NULL;
	size_t nlen = strlen(needle);
	for (const char *p = start; *p && (!end || p + nlen <= end); p++) {
		if (strncasecmp(p, needle, nlen) == 0) return p;
	}
	return NULL;
}

static int64_t extract_xml_texture_id(const uint8_t *buf, size_t len) {
	if (!buf || len < 32 || len > 65536) return 0;
	const uint8_t *p = buf;
	size_t rem = len;
	if (rem >= 3 && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf) {
		p += 3;
		rem -= 3;
	}
	while (rem > 0 && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
		p++;
		rem--;
	}
	if (rem >= 5 && memcmp(p, "<?xml", 5) == 0) {
		const uint8_t *end = memchr(p, '>', rem);
		if (!end) return 0;
		rem -= (size_t)(end + 1 - p);
		p = end + 1;
		while (rem > 0 && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
			p++;
			rem--;
		}
	}
	if (rem < 32 || memcmp(p, "<roblox", 7) != 0) return 0;
	char *tmp = malloc(rem + 1);
	if (!tmp) return 0;
	memcpy(tmp, p, rem);
	tmp[rem] = '\0';
	// Never unwrap Models, Tools, Accessories, Hats, Parts, Folders, or Scripts into raw image bytes.
	int is_complex = strstr(tmp, "<Item class=\"Model\"") != NULL || strstr(tmp, "<Item class=\"Tool\"") != NULL ||
	                 strstr(tmp, "<Item class=\"Accessory\"") != NULL || strstr(tmp, "<Item class=\"Hat\"") != NULL ||
	                 strstr(tmp, "<Item class=\"Part\"") != NULL || strstr(tmp, "<Item class=\"MeshPart\"") != NULL ||
	                 strstr(tmp, "<Item class=\"Folder\"") != NULL || strstr(tmp, "<Item class=\"Script\"") != NULL ||
	                 strstr(tmp, "<Item class=\"LocalScript\"") != NULL ||
	                 strstr(tmp, "<Item class=\"ScreenGui\"") != NULL;
	int64_t out_id = 0;
	if (!is_complex) {
		static const char *const k_content_tags[] = {
		    "<Content name=\"Texture\"",
		    "<Content name=\"ShirtTemplate\"",
		    "<Content name=\"PantsTemplate\"",
		    "<Content name=\"Graphic\"",
		};
		const char *scope = NULL;
		const char *scope_end = NULL;
		for (size_t i = 0; i < sizeof(k_content_tags) / sizeof(k_content_tags[0]); i++) {
			const char *cpos = strstr(tmp, k_content_tags[i]);
			if (cpos) {
				scope = cpos;
				scope_end = strstr(cpos, "</Content>");
				break;
			}
		}
		if (scope) {
			const char *u = strstr(scope, "<url>");
			const char *u_end = (u && (!scope_end || u < scope_end)) ? strstr(u + 5, "</url>") : NULL;
			if (u && (!scope_end || u < scope_end)) {
				const char *scan = u + 5;
				while (scan && (!u_end || scan < u_end)) {
					const char *idp = find_ci_in_range(scan, u_end, "id=");
					if (!idp) break;
					if (idp > u + 5 && (idp[-1] == '?' || idp[-1] == '&')) {
						const char *val = idp + 3;
						if (*val >= '0' && *val <= '9') {
							long long v = strtoll(val, NULL, 10);
							if (v > 0) {
								out_id = (int64_t)v;
								break;
							}
						}
					}
					scan = idp + 3;
				}
				if (out_id == 0) {
					const char *ra = find_ci_in_range(u + 5, u_end, "rbxassetid://");
					if (ra && (!u_end || ra < u_end)) {
						ra += 13;
						if (*ra >= '0' && *ra <= '9') {
							long long v = strtoll(ra, NULL, 10);
							if (v > 0) out_id = (int64_t)v;
						}
					}
				}
			}
		}
	}
	free(tmp);
	return out_id;
}

static int is_allowed_asset_redirect_url(const char *url) {
	if (!url || strncasecmp(url, "https://", 8) != 0) return 0;
	const char *h = url + 8;
	const char *end = h;
	const char *colon = NULL;
	while (*end && *end != '/' && *end != '?' && *end != '#') {
		unsigned char c = (unsigned char)*end;
		if (c == '@' || c <= 0x20 || c >= 0x7f) return 0;
		if (c == ':') {
			if (colon) return 0;
			colon = end;
		}
		end++;
	}
	const char *host_end = colon ? colon : end;
	if (colon) {
		size_t plen = (size_t)(end - (colon + 1));
		if (plen != 3 || memcmp(colon + 1, "443", 3) != 0) return 0;
	}
	size_t hlen = (size_t)(host_end - h);
	if (hlen == 0 || hlen >= RW_MAX_HOST_LEN) return 0;
	char host[RW_MAX_HOST_LEN];
	for (size_t i = 0; i < hlen; i++) {
		unsigned char c = (unsigned char)h[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
			return 0;
		}
		host[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 32) : c);
	}
	host[hlen] = '\0';
	for (const char *p = end; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20 || c >= 0x7f) return 0;
	}
	if (strcmp(host, "rbxcdn.com") == 0 || strcmp(host, "roblox.com") == 0) return 1;
	if (hlen > 11 && strcmp(host + hlen - 11, ".rbxcdn.com") == 0) return 1;
	if (hlen > 11 && strcmp(host + hlen - 11, ".roblox.com") == 0) return 1;
	return 0;
}

static size_t rw_curl_header_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	rw_proxy_acc *acc = ud;
	if (!acc) return 0;
	if (size != 0 && nmemb > SIZE_MAX / size) return 0;
	size_t n = size * nmemb;
	if (n == 0) return n;

	size_t len = n;
	while (len > 0 && (ptr[len - 1] == '\r' || ptr[len - 1] == '\n')) len--;
	if (len == 0) return n;

	if (len >= 5 && strncasecmp(ptr, "HTTP/", 5) == 0) {
		acc->content_type[0] = '\0';
		acc->location[0] = '\0';
		acc->csrf_token[0] = '\0';
		acc->retry_after[0] = '\0';
		acc->content_length = 0;
		acc->has_content_length = 0;
		acc->set_cookie_count = 0;
		return n;
	}

	if (len > 9 && strncasecmp(ptr, "Location:", 9) == 0) {
		const char *v = ptr + 9;
		size_t vlen = len - 9;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		if (vlen > 0 && vlen < sizeof(acc->location)) {
			memcpy(acc->location, v, vlen);
			acc->location[vlen] = '\0';
		}
		return n;
	}
	if (len > 13 && strncasecmp(ptr, "Content-Type:", 13) == 0) {
		const char *v = ptr + 13;
		size_t vlen = len - 13;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		if (vlen >= sizeof(acc->content_type)) vlen = sizeof(acc->content_type) - 1;
		memcpy(acc->content_type, v, vlen);
		acc->content_type[vlen] = '\0';
	} else if (len > 15 && strncasecmp(ptr, "Content-Length:", 15) == 0) {
		const char *v = ptr + 15;
		size_t vlen = len - 15;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
		if (vlen > 0 && vlen < 32) {
			char cl_buf[32];
			memcpy(cl_buf, v, vlen);
			cl_buf[vlen] = '\0';
			char *endp = NULL;
			errno = 0;
			unsigned long long parsed = strtoull(cl_buf, &endp, 10);
			if (errno == 0 && endp != cl_buf && *endp == '\0') {
				acc->content_length = (uint64_t)parsed;
				acc->has_content_length = 1;
			}
		}
	} else if (len > 12 && strncasecmp(ptr, "Retry-After:", 12) == 0) {
		const char *v = ptr + 12;
		size_t vlen = len - 12;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
		if (vlen > 0 && vlen < sizeof(acc->retry_after)) {
			memcpy(acc->retry_after, v, vlen);
			acc->retry_after[vlen] = '\0';
		}
	} else if (len > 13 && strncasecmp(ptr, "X-CSRF-Token:", 13) == 0) {
		const char *v = ptr + 13;
		size_t vlen = len - 13;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
		if (vlen > 0 && vlen < sizeof(acc->csrf_token)) {
			memcpy(acc->csrf_token, v, vlen);
			acc->csrf_token[vlen] = '\0';
		}
	} else if (len > 11 && strncasecmp(ptr, "Set-Cookie:", 11) == 0 && acc->set_cookie_count < 4) {
		char raw[HW_APP_MAX_HDR_LINE];
		size_t vlen = len - 11;
		if (vlen < sizeof(raw)) {
			memcpy(raw, ptr + 11, vlen);
			raw[vlen] = '\0';
			if (sanitize_set_cookie(raw, acc->set_cookies[acc->set_cookie_count], HW_APP_MAX_HDR_LINE) == 0) {
				acc->set_cookie_count++;
			}
		}
	}
	return n;
}

static int outbound_header_stripped(const char *name) {
	if (!name || !*name) return 1;
	static const char *const blocked[] = {
	    "Cookie",
	    "Authorization",
	    "Proxy-Authorization",
	    "Host",
	    "Connection",
	    "Keep-Alive",
	    "Proxy-Connection",
	    "Transfer-Encoding",
	    "Upgrade",
	    "TE",
	    "Content-Length",
	    "Accept-Encoding",
	    "Origin",
	    "Referer",
	    "X-Forwarded-For",
	    "X-Forwarded-Host",
	    "X-Forwarded-Proto",
	    "X-Forwarded-Port",
	    "X-Forwarded-Server",
	    "X-Real-IP",
	    "CF-Connecting-IP",
	    "True-Client-IP",
	    "Forwarded",
	    "X-Client-IP",
	};
	for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
		if (strcasecmp(name, blocked[i]) == 0) return 1;
	}
	return 0;
}

static rw_curl_slist *rw_build_outbound_headers(const hw_app_http_req *req, int include_client_hdrs,
                                                int add_asset_cookie, int without_dot) {
	rw_curl_slist *hdrs = NULL;
	hdrs = g_rw_curl.slist_append(hdrs, "Origin: https://www.roblox.com");
	hdrs = g_rw_curl.slist_append(hdrs, "Referer: https://www.roblox.com/");
	hdrs = g_rw_curl.slist_append(hdrs, "X-Roblox-Web-Transport: stomp");
	if (include_client_hdrs && req && req->headers) {
		for (size_t i = 0; i < req->header_count; i++) {
			const char *hn = req->headers[i].name;
			const char *hv = req->headers[i].value;
			if (!hn || !hv || outbound_header_stripped(hn)) continue;
			if (strchr(hn, '\r') || strchr(hn, '\n') || strchr(hv, '\r') || strchr(hv, '\n')) continue;
			char line[HW_APP_MAX_HDR_LINE];
			int ln = snprintf(line, sizeof(line), "%s: %s", hn, hv);
			if (ln > 0 && (size_t)ln < sizeof(line)) {
				hdrs = g_rw_curl.slist_append(hdrs, line);
			}
		}
	}
	if (add_asset_cookie) {
		hdrs = rw_append_asset_auth_cookie(hdrs, without_dot);
	}
	return hdrs;
}

static void respond_upstream_error(roblox_web_state *st, hw_app_http_resp *resp, int http_status, const char *rule_name,
                                   const char *host, const char *msg, int curl_code) {
	atomic_fetch_add_explicit(&st->errors, 1, memory_order_relaxed);
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	char hdr_rule[128];
	snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule_name ? rule_name : "unknown");
	add_hdr(resp, hdr_rule);

	char esc_msg[256];
	char esc_host[256];
	json_escape(msg ? msg : "upstream request failed", esc_msg, sizeof(esc_msg));
	json_escape(host ? host : "", esc_host, sizeof(esc_host));
	char json[768];
	snprintf(json, sizeof(json),
	         "{\"ok\":false,\"error\":\"%s\",\"rule\":\"%s\",\"upstream\":\"%s\",\"status\":%d,\"curlCode\":%d}\n",
	         esc_msg, rule_name ? rule_name : "", esc_host, http_status, curl_code);
	hw_app_http_resp_set_json(resp, http_status, json);
}

static const char K_FALLBACK_WASM_LOADER_JS[] =
    "\"use strict\";\n"
    "(() => {\n"
    "  const PLAYER_SCRIPT = \"WasmPlayer.js\";\n"
    "  const loaderBase = (() => {\n"
    "    const tag = document.currentScript;\n"
    "    if (tag instanceof HTMLScriptElement && tag.src) {\n"
    "      return new URL(\".\", tag.src).href.replace(/\\/$/, \"\");\n"
    "    }\n"
    "    return new URL(\"/stomp/up/cdn\", location.href).href.replace(/\\/$/, \"\");\n"
    "  })();\n"
    "  const host = window.robloxWasmHostConfig || { server: \"prod\", useCdnBinary: false };\n"
    "  const server = typeof host.server === \"string\" && host.server ? host.server : \"prod\";\n"
    "  const context = {\n"
    "    engineBase: loaderBase,\n"
    "    channel: null,\n"
    "    server,\n"
    "    ...(host.workerStubUrl !== void 0\n"
    "      ? { workerStubUrl: new URL(host.workerStubUrl, location.href).href } : {}),\n"
    "  };\n"
    "  window.__wasmLoaderContext = context;\n"
    "  const playerUrl = `${context.engineBase}/${PLAYER_SCRIPT}`;\n"
    "  const script = document.createElement(\"script\");\n"
    "  script.crossOrigin = \"anonymous\";\n"
    "  script.src = playerUrl;\n"
    "  script.onerror = () => {\n"
    "    console.error(`[WasmLoader] Failed to load ${playerUrl}`);\n"
    "  };\n"
    "  (document.body || document.head || document.documentElement).appendChild(script);\n"
    "})();\n";

static int is_wasm_loader_rel(const char *rel) {
	if (!rel) return 0;
	if (strcmp(rel, "WasmLoader.js") == 0) return 1;
	size_t n = strlen(rel);
	return n > 14 && strcmp(rel + n - 14, "/WasmLoader.js") == 0;
}

static int serve_fallback_wasm_loader(const hw_app_http_req *req, hw_app_http_resp *resp, const char *rule_name) {
	if (resp->file_fd >= 0) {
		close(resp->file_fd);
		resp->file_fd = -1;
	}
	resp->file_size = 0;
	resp->extra_header_count = 0;
	resp->status = 200;
	memcpy(resp->content_type, "application/javascript; charset=utf-8",
	       sizeof("application/javascript; charset=utf-8"));
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: public, max-age=300");
	char hdr_rule[128];
	snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule_name);
	add_hdr(resp, hdr_rule);
	add_hdr(resp, "X-Roblox-Cache: builtin-wasm-loader");
	if (strcmp(req->method, "HEAD") == 0) {
		resp->head_content_length = (uint64_t)(sizeof(K_FALLBACK_WASM_LOADER_JS) - 1);
		resp->has_head_len = 1;
	} else if (strcmp(req->method, "GET") == 0) {
		(void)hw_app_http_resp_set_body(resp, K_FALLBACK_WASM_LOADER_JS, sizeof(K_FALLBACK_WASM_LOADER_JS) - 1);
	}
	return 1;
}

static int proxy_rewrite_request(roblox_web_state *st, size_t rule_idx, const char *upstream_path,
                                 const hw_app_http_req *req, hw_app_http_resp *resp) {
	const hw_roblox_web_rule *rule = &K_REWRITE_RULES[rule_idx];
	const char *host = st->rule_hosts[rule_idx];

	if (strcmp(req->method, "OPTIONS") == 0) {
		char mlist[80];
		char allow_hdr[96];
		char acam_hdr[128];
		format_method_list(rule->allowed_methods, 1, mlist, sizeof(mlist));
		snprintf(allow_hdr, sizeof(allow_hdr), "Allow: %s", mlist);
		snprintf(acam_hdr, sizeof(acam_hdr), "Access-Control-Allow-Methods: %s", mlist);
		add_security_headers(resp, 0);
		add_cors_headers_if_allowed(st, req, resp);
		add_hdr(resp, allow_hdr);
		add_hdr(resp, acam_hdr);
		add_hdr(resp, "Access-Control-Allow-Headers: Content-Type, X-CSRF-Token, X-Roblox-Web-Transport, Accept");
		add_hdr(resp, "Access-Control-Max-Age: 600");
		add_hdr(resp, "Cache-Control: no-store");
		resp->status = 204;
		return 1;
	}

	uint32_t mb = method_bit(req->method);
	if ((rule->allowed_methods & mb) == 0) {
		char allow_hdr[96];
		format_allow_methods(rule->allowed_methods, allow_hdr, sizeof(allow_hdr));
		respond_method_not_allowed(resp, allow_hdr,
		                           "{\"ok\":false,\"error\":\"method not allowed for rewrite rule\"}\n");
		return 1;
	}
	add_cors_headers_if_allowed(st, req, resp);
	if (req->body_len > HW_ROBLOX_WEB_MAX_REQ_BODY) {
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 413, "{\"ok\":false,\"error\":\"request body exceeds 2 MiB limit\"}\n");
		return 1;
	}
	if (!safe_upstream_target(upstream_path, req->query)) {
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"rejected unsafe upstream path or query\"}\n");
		return 1;
	}

	// Telemetry blackhole: return 200 {} locally, never dial upstream or increment proxied.
	if (rule->telemetry_blackhole) {
		atomic_fetch_add_explicit(&st->telemetry_dropped, 1, memory_order_relaxed);
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Roblox-Telemetry: blackholed");
		if (mb == HW_ROBLOX_WEB_METHOD_HEAD) {
			resp->status = 200;
			memcpy(resp->content_type, "application/json; charset=utf-8", 32);
			resp->head_content_length = 3ULL;
			resp->has_head_len = 1;
		} else {
			hw_app_http_resp_set_json(resp, 200, "{}\n");
		}
		return 1;
	}

	// Offline policy stub: serve deterministic local safe policy JSON instead of dialing upstream.
	if (strcmp(rule->name, "api") == 0 &&
	    (strncmp(upstream_path, "/guac-v2/", 9) == 0 ||
	     strncmp(upstream_path, "/universal-app-configuration/", 29) == 0 ||
	     strncmp(upstream_path, "/player-policy", 14) == 0 || strncmp(upstream_path, "/policy-api", 11) == 0 ||
	     strcmp(upstream_path, "/v1/get-policy-details") == 0 || strstr(upstream_path, "reminder-of-norms") != NULL ||
	     strstr(upstream_path, "user-compliance") != NULL || strstr(upstream_path, "/compliance") != NULL ||
	     strstr(upstream_path, "/norms") != NULL)) {
		static const char K_POLICY_JSON[] =
		    "{\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false,"
		    "\"isLuobuServer\":false,\"IsLuobuServer\":false,"
		    "\"UseLuobuDefault\":false,\"IsChinaPolicy\":false,"
		    "\"shouldShowLuobuWarning\":false,\"ShouldShowLuobuWarning\":false,"
		    "\"showLuobuWarningToast\":false,\"ShowLuobuWarningToast\":false,"
		    "\"enableLuobu\":false,\"DisplayCheckboxUpdate\":false,"
		    "\"ShouldShowEducationalPopup\":false,\"shouldShowEducationalPopup\":false,"
		    "\"ShouldShowInGameWarning\":false,\"shouldShowInGameWarning\":false,"
		    "\"ShowInGameWarning\":false,\"showInGameWarning\":false,"
		    "\"shouldShow\":false,\"enabled\":false,\"reminderEnabled\":false,"
		    "\"showReminder\":false,\"ShouldShowVng\":false,"
		    "\"arePaidRandomItemsRestricted\":false,\"isPaidItemTradingAllowed\":true,"
		    "\"allowedExternalLinkReferences\":[\"Discord\",\"YouTube\",\"Twitch\",\"Guilded\"],"
		    "\"canUseChat\":true,\"canUseVoice\":true}\n";
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Roblox-Local-Stub: policy");
		if (mb == HW_ROBLOX_WEB_METHOD_HEAD) {
			resp->status = 200;
			memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
			resp->head_content_length = (uint64_t)(sizeof(K_POLICY_JSON) - 1);
			resp->has_head_len = 1;
		} else {
			hw_app_http_resp_set_json(resp, 200, K_POLICY_JSON);
		}
		return 1;
	}

	// Local gamejoin intercept: never proxy join-game to live gamejoin.roblox.com (returns status 12 / Error 529).
	if (strcmp(rule->name, "join") == 0 &&
	    (strcmp(upstream_path, "/v1/join-game") == 0 || strcmp(upstream_path, "/v1/join-game-instance") == 0 ||
	     strcmp(upstream_path, "/v1/join-play-together-game") == 0 ||
	     strcmp(upstream_path, "/v1/join-private-game") == 0 ||
	     strcmp(upstream_path, "/v1/join-reserved-game") == 0)) {
		unsigned long long place_id = 1818ULL;
		unsigned long long universe_id = 0ULL;
		unsigned long long follow_uid = 0ULL;
		char job_id[96];
		char private_server_id[96];
		job_id[0] = '\0';
		private_server_id[0] = '\0';

		int64_t q_place = rw_query_get_i64(req->query, "placeId");
		if (q_place > 0) place_id = (unsigned long long)q_place;
		int64_t q_univ = rw_query_get_i64(req->query, "universeId");
		if (q_univ > 0) universe_id = (unsigned long long)q_univ;
		int64_t q_follow = rw_query_get_i64(req->query, "userIdToFollow");
		if (q_follow <= 0) q_follow = rw_query_get_i64(req->query, "followUserId");
		if (q_follow > 0) follow_uid = (unsigned long long)q_follow;
		if (req->query && req->query[0]) {
			if ((!rw_form_kv_get_ci(req->query, "gameId", job_id, sizeof(job_id)) &&
			     !rw_form_kv_get_ci(req->query, "jobId", job_id, sizeof(job_id))) ||
			    !rw_valid_id_token(job_id)) {
				job_id[0] = '\0';
			}
			if ((!rw_form_kv_get_ci(req->query, "accessCode", private_server_id, sizeof(private_server_id)) &&
			     !rw_form_kv_get_ci(req->query, "linkCode", private_server_id, sizeof(private_server_id)) &&
			     !rw_form_kv_get_ci(req->query, "privateServerLinkCode", private_server_id,
			                        sizeof(private_server_id))) ||
			    !rw_valid_id_token(private_server_id)) {
				private_server_id[0] = '\0';
			}
		}

		if (req->body && req->body_len > 0) {
			char body_tmp[4096];
			size_t copy_len = req->body_len < sizeof(body_tmp) - 1 ? req->body_len : sizeof(body_tmp) - 1;
			memcpy(body_tmp, req->body, copy_len);
			body_tmp[copy_len] = '\0';

			unsigned long long bp = rw_json_get_u64(body_tmp, "\"placeId\"", "\"PlaceId\"");
			if (bp > 0) place_id = bp;
			unsigned long long bu = rw_json_get_u64(body_tmp, "\"universeId\"", "\"UniverseId\"");
			if (bu > 0) universe_id = bu;
			unsigned long long bf = rw_json_get_u64(body_tmp, "\"followUserId\"", "\"FollowUserId\"");
			if (bf == 0) bf = rw_json_get_u64(body_tmp, "\"userIdToFollow\"", NULL);
			if (bf > 0) follow_uid = bf;

			if (job_id[0] == '\0') rw_json_get_id_token(body_tmp, "\"gameId\"", job_id, sizeof(job_id));
			if (job_id[0] == '\0') rw_json_get_id_token(body_tmp, "\"GameId\"", job_id, sizeof(job_id));
			if (job_id[0] == '\0') rw_json_get_id_token(body_tmp, "\"jobId\"", job_id, sizeof(job_id));
			if (job_id[0] == '\0') rw_json_get_id_token(body_tmp, "\"JobId\"", job_id, sizeof(job_id));

			if (private_server_id[0] == '\0') {
				rw_json_get_id_token(body_tmp, "\"accessCode\"", private_server_id, sizeof(private_server_id));
			}
			if (private_server_id[0] == '\0') {
				rw_json_get_id_token(body_tmp, "\"AccessCode\"", private_server_id, sizeof(private_server_id));
			}
			if (private_server_id[0] == '\0') {
				rw_json_get_id_token(body_tmp, "\"linkCode\"", private_server_id, sizeof(private_server_id));
			}
			if (private_server_id[0] == '\0') {
				rw_json_get_id_token(body_tmp, "\"privateServerLinkCode\"", private_server_id,
				                     sizeof(private_server_id));
			}
			if (private_server_id[0] == '\0') {
				rw_json_get_id_token(body_tmp, "\"reservedServerAccessCode\"", private_server_id,
				                     sizeof(private_server_id));
			}
		}
		if (universe_id == 0) universe_id = place_id;

		char cookie_join[512];
		char cookie_room[96];
		char cookie_ticket[160];
		char cookie_uid_str[32];
		char cookie_uname[80];
		cookie_join[0] = '\0';
		cookie_room[0] = '\0';
		cookie_ticket[0] = '\0';
		cookie_uid_str[0] = '\0';
		cookie_uname[0] = '\0';
		int has_cookie_uid = 0;
		long long cookie_uid = 0;
		if (rw_cookie_get(req, "rbx_play_join", cookie_join, sizeof(cookie_join))) {
			if (!rw_form_kv_get(cookie_join, "roomId", cookie_room, sizeof(cookie_room)) ||
			    !rw_valid_id_token(cookie_room)) {
				cookie_room[0] = '\0';
			}
			if (!rw_form_kv_get(cookie_join, "ticket", cookie_ticket, sizeof(cookie_ticket)) ||
			    !rw_valid_id_token(cookie_ticket)) {
				cookie_ticket[0] = '\0';
			}
			if (rw_form_kv_get(cookie_join, "userId", cookie_uid_str, sizeof(cookie_uid_str)) &&
			    rw_parse_i64_strict(cookie_uid_str, &cookie_uid)) {
				has_cookie_uid = 1;
			}
			if (!rw_form_kv_get(cookie_join, "username", cookie_uname, sizeof(cookie_uname)) ||
			    !rw_valid_username(cookie_uname)) {
				cookie_uname[0] = '\0';
			}
		}

		if (job_id[0] == '\0') {
			if (cookie_room[0] != '\0') {
				snprintf(job_id, sizeof(job_id), "%s", cookie_room);
			} else if (private_server_id[0] != '\0') {
				snprintf(job_id, sizeof(job_id), "priv-%llu-%.24s", place_id, private_server_id);
			} else {
				snprintf(job_id, sizeof(job_id), "local-room-%llu", place_id);
			}
		}

		const char *join_ticket = cookie_ticket[0] != '\0' ? cookie_ticket : "local-ticket";

		const char *origin_host = (req->host && req->host[0] && valid_host_str(req->host)) ? req->host
		                                                                                   : st->frontend_host;
		if (!origin_host || !origin_host[0]) origin_host = "roblox.int.eli.gift";

		const char *xfp = req_hdr(req, "X-Forwarded-Proto");
		int is_https = (xfp && strcasecmp(xfp, "https") == 0);
		int local_http = !is_https && is_loopback_host(origin_host);
		const char *http_scheme = local_http ? "http" : "https";
		const char *ws_scheme = local_http ? "ws" : "wss";

		char addr_host[RW_MAX_HOST_LEN];
		const char *colon = strchr(origin_host, ':');
		size_t alen = colon ? (size_t)(colon - origin_host) : strlen(origin_host);
		if (alen >= sizeof(addr_host)) alen = sizeof(addr_host) - 1;
		memcpy(addr_host, origin_host, alen);
		addr_host[alen] = '\0';

		char esc_origin[256];
		char esc_addr[256];
		char esc_job[192];
		char esc_priv_id[192];
		char esc_ticket[320];
		char esc_uname[160];
		char esc_dname[160];
		char esc_char_app[512];
		long long join_uid = 1000001LL;
		const char *join_uname = "Guest";
		const char *join_dname = "Guest";
		hw_roblox_account_session sess;
		char serr[128] = {0};
		hw_roblox_session_lookup_fn lookup = hw_roblox_account_session_lookup();
		if (lookup && st->pg && lookup(req, st->pg, &sess, serr, sizeof(serr)) == 1 && sess.account_id > 0) {
			join_uid = (long long)sess.account_id;
			if (sess.username[0]) join_uname = sess.username;
			join_dname = sess.display_name[0] ? sess.display_name : join_uname;
		} else {
			if (has_cookie_uid) join_uid = cookie_uid;
			if (cookie_uname[0] != '\0') {
				join_uname = cookie_uname;
				join_dname = cookie_uname;
			}
		}
		char char_app_url[384];
		snprintf(char_app_url, sizeof(char_app_url), "%s://%s/v1/avatar-fetch/?placeId=%llu&userId=%lld", http_scheme,
		         origin_host, place_id, join_uid);
		json_escape(origin_host, esc_origin, sizeof(esc_origin));
		json_escape(addr_host, esc_addr, sizeof(esc_addr));
		json_escape(job_id, esc_job, sizeof(esc_job));
		json_escape(private_server_id, esc_priv_id, sizeof(esc_priv_id));
		json_escape(join_ticket, esc_ticket, sizeof(esc_ticket));
		json_escape(join_uname, esc_uname, sizeof(esc_uname));
		json_escape(join_dname, esc_dname, sizeof(esc_dname));
		json_escape(char_app_url, esc_char_app, sizeof(esc_char_app));

		char join_json[4096];
		int jn = snprintf(
		    join_json, sizeof(join_json),
		    "{\"jobId\":\"%s\",\"status\":2,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":\"%s://%s/\",\"authenticationTicket\":\"%s\",\"message\":\"Success\","
		    "\"rand\":0,\"joinScript\":{\"ClientPort\":0,\"MachineAddress\":\"91.199.82.174\",\"ServerPort\":443,"
		    "\"ServerConnections\":[{\"Address\":\"91.199.82.174\",\"Port\":443}],"
		    "\"UdmuxEndpoints\":[{\"Address\":\"91.199.82.174\",\"Port\":443}],"
		    "\"GameFqdn\":\"%s\",\"gameFqdn\":\"%s\",\"DirectServerReturn\":false,"
		    "\"RbxTransportServerPort\":443,\"rbxTransportServerPort\":443,"
		    "\"RbxTransportTokenValue\":\"local-rupp-token\","
		    "\"NetStackPort\":443,\"NetStackTokenValue\":\"local-rupp-token\","
		    "\"RbxTransportEphemeralEarlyPublicKey\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\","
		    "\"TokenGenAlgorithm\":0,\"PepperId\":0,\"TokenValue\":\"local-rupp-token\","
		    "\"PingUrl\":\"\",\"PingInterval\":120,"
		    "\"UserName\":\"%s\",\"DisplayName\":\"%s\",\"HasVerifiedBadge\":false,\"SeleniumTestMode\":false,"
		    "\"UserId\":%lld,\"RobloxLocale\":\"en_us\",\"GameLocale\":\"en_us\",\"SuperSafeChat\":false,"
		    "\"FlexibleChatEnabled\":true,\"CharacterAppearance\":\"%s\",\"ClientTicket\":\"\",\"GameId\":\"%s\","
		    "\"PlaceId\":%llu,\"BaseUrl\":\"%s://%s/\",\"ChatStyle\":\"ClassicAndBubble\",\"CreatorId\":1,"
		    "\"CreatorTypeEnum\":\"User\",\"MembershipType\":\"None\",\"AccountAge\":365,"
		    "\"CookieStoreFirstTimePlayKey\":\"rbx_evt_ftp\",\"CookieStoreFiveMinutePlayKey\":\"rbx_evt_fmp\","
		    "\"CookieStoreEnabled\":false,\"IsUnknownOrUnder13\":false,\"GameChatType\":\"AllUsers\","
		    "\"SessionId\":\"%s\",\"AnalyticsSessionId\":\"%s\",\"DataCenterId\":1,\"UniverseId\":%llu,"
		    "\"FollowUserId\":%llu,\"characterAppearanceId\":%lld,\"CountryCode\":\"US\",\"AlternateName\":\"\","
		    "\"RandomSeed1\":\"\",\"ClientPublicKeyData\":\"\",\"RccVersion\":\"0.650.0.6500000\","
		    "\"ChannelName\":\"LIVE\",\"VerifiedAMP\":0,\"PrivateServerOwnerID\":0,\"PrivateServerID\":\"%s\","
		    "\"EventId\":\"\",\"EphemeralEarlyPubKey\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\","
		    "\"PartyId\":\"\",\"ShowRobloxTranslations\":false,"
		    "\"MatchmakingAttributes\":\"\",\"TranslationDisplayMode\":\"Original\","
		    "\"WebTransportRelayUrl\":\"%s://%s/wt-relay?room=%s&ticket=%s\","
		    "\"UseWebTransport\":true,\"IsLocalJoin\":true},"
		    "\"queuePosition\":0}\n",
		    esc_job, http_scheme, esc_origin, esc_ticket, esc_addr, esc_addr, esc_uname, esc_dname, join_uid,
		    esc_char_app, esc_job, place_id, http_scheme, esc_origin, esc_job, esc_job, universe_id, follow_uid,
		    join_uid, esc_priv_id, ws_scheme, esc_origin, esc_job, esc_ticket);
		if (jn <= 0 || (size_t)jn >= sizeof(join_json)) {
			respond_upstream_error(st, resp, 500, rule->name, host, "failed to format local join response", -1);
			return 1;
		}
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Roblox-Upstream-Rule: join");
		add_hdr(resp, "X-Roblox-Local-Stub: gamejoin");
		hw_app_http_resp_set_json(resp, 200, join_json);
		return 1;
	}

	// Local CDN fast-path via sendfile when cdn_dir is configured.
	if (rule->local_cdn_fallback && st->cdn_dir[0] &&
	    (mb == HW_ROBLOX_WEB_METHOD_GET || mb == HW_ROBLOX_WEB_METHOD_HEAD)) {
		const char *rel = upstream_path + 1;
		if (strcmp(rule->name, "clientsettingscdn") == 0) {
			rel = "ClientSettings.json";
		} else {
			const char *marker = strstr(rel, "-RobloxWebClient/");
			if (marker) rel = marker + strlen("-RobloxWebClient/");
		}
		int rc = serve_contained_file(st->cdn_dir, rel, req, resp, 0, 1);
		if (rc == 1 && is_wasm_loader_rel(rel) && resp->file_size == 0) {
			return serve_fallback_wasm_loader(req, resp, rule->name);
		}
		if (rc == 1) {
			char hdr_rule[128];
			snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule->name);
			add_hdr(resp, hdr_rule);
			add_hdr(resp, "X-Roblox-Cache: local-cdn");
			return 1;
		}
		if (rc == 0 && is_wasm_loader_rel(rel)) {
			return serve_fallback_wasm_loader(req, resp, rule->name);
		}
	}

	int64_t req_asset_id = rw_query_get_i64(req->query, "id");
	int64_t req_ver_id = rw_query_get_i64(req->query, "assetversionid");

	// Roblox ?hash= queries use 32-hex MD5 keys and upstream assetdelivery rejects them unauthenticated
	// with HTTP 403 (code 2: "invalid server request"). Only short-circuit when no session cookie is loaded.
	if (!rw_asset_auth_ready() &&
	    (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) && req->query &&
	    rw_query_has_key(req->query, "hash") && !rw_query_has_key(req->query, "id") &&
	    !rw_query_has_key(req->query, "assetversionid")) {
		char hdr_rule[128];
		snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule->name);
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, hdr_rule);
		add_hdr(resp, "X-Roblox-Cache: hash-unavailable");
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"hash asset not available in local store\"}\n");
		return 1;
	}
	// Legacy Slingshot mesh/texture ids (94689376, 94689401) return upstream 401 unauthenticated.
	// Return a local 404 only when no session cookie is loaded.
	if (!rw_asset_auth_ready() &&
	    (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) &&
	    (req_asset_id == 94689376LL || req_asset_id == 94689401LL)) {
		char hdr_rule[128];
		snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule->name);
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, hdr_rule);
		add_hdr(resp, "X-Roblox-Cache: auth-required-unavailable");
		hw_app_http_resp_set_json(
		    resp, 404,
		    "{\"ok\":false,\"error\":\"legacy asset requires upstream authentication and is not in local store\"}\n");
		return 1;
	}
	// Serve official Studio templates from local /var/www/roblox/places/ before hitting upstream
	// (upstream returns HTTP 401/403 unauthenticated for these template IDs).
	if ((strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) &&
	    (mb == HW_ROBLOX_WEB_METHOD_GET || mb == HW_ROBLOX_WEB_METHOD_HEAD) && req_asset_id > 0) {
		if (serve_local_template_place(req_asset_id, req, resp, rule->name)) {
			return 1;
		}
	}

	if (!rw_curl_ready()) {
		respond_upstream_error(st, resp, 503, rule->name, host, "libcurl runtime unavailable for upstream proxy", -1);
		return 1;
	}

	char enc_path[RW_MAX_URL_LEN];
	size_t ep = 0;
	for (const char *p = upstream_path; *p; p++) {
		if (*p == ' ') {
			if (ep + 3 >= sizeof(enc_path)) {
				add_security_headers(resp, 0);
				add_hdr(resp, "Cache-Control: no-store");
				hw_app_http_resp_set_json(resp, 414, "{\"ok\":false,\"error\":\"rewritten upstream URL too long\"}\n");
				return 1;
			}
			enc_path[ep++] = '%';
			enc_path[ep++] = '2';
			enc_path[ep++] = '0';
		} else {
			if (ep + 1 >= sizeof(enc_path)) {
				add_security_headers(resp, 0);
				add_hdr(resp, "Cache-Control: no-store");
				hw_app_http_resp_set_json(resp, 414, "{\"ok\":false,\"error\":\"rewritten upstream URL too long\"}\n");
				return 1;
			}
			enc_path[ep++] = *p;
		}
	}
	enc_path[ep] = '\0';

	char url[RW_MAX_URL_LEN];
	int un;
	if (req->query && req->query[0]) {
		un = snprintf(url, sizeof(url), "%s://%s%s?%s", st->upstream_scheme, host, enc_path, req->query);
	} else {
		un = snprintf(url, sizeof(url), "%s://%s%s", st->upstream_scheme, host, enc_path);
	}
	if (un <= 0 || (size_t)un >= sizeof(url)) {
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 414, "{\"ok\":false,\"error\":\"rewritten upstream URL too long\"}\n");
		return 1;
	}

	rw_curl *easy = g_rw_curl.easy_init();
	if (!easy) {
		respond_upstream_error(st, resp, 503, rule->name, host, "failed to allocate upstream handle", -1);
		return 1;
	}

	int is_asset_auth_rule = (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0 ||
	                          strcmp(rule->name, "thumbnails") == 0);
	int allow_asset_redir = (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) &&
	                        (mb == HW_ROBLOX_WEB_METHOD_GET || mb == HW_ROBLOX_WEB_METHOD_HEAD);
	int used_nodot_cookie = 0;
	int keep_client_hdrs = 1;
	rw_curl_slist *hdrs = rw_build_outbound_headers(
	    req, 1, is_asset_auth_rule && rw_url_is_roblox_asset_origin(url) && rw_asset_auth_ready(), 0);
	rw_proxy_acc acc;
	memset(&acc, 0, sizeof(acc));
	int cres = RW_CURLE_OK;
	long up_status = 0;
	int used_public_fallback = 0;
	int used_xml_unwrap = 0;
	int used_strip_serverplace = 0;
	int head_as_get = 0;
	char cur_url[RW_MAX_URL_LEN];
	snprintf(cur_url, sizeof(cur_url), "%s", url);

	int max_hops = allow_asset_redir ? 8 : (is_asset_auth_rule && rw_asset_auth_ready() ? 1 : 0);
	for (int hop = 0; hop <= max_hops; hop++) {
		if (hop > 0) {
			free(acc.buf);
			memset(&acc, 0, sizeof(acc));
			g_rw_curl.slist_free_all(hdrs);
			hdrs = rw_build_outbound_headers(
			    req, keep_client_hdrs,
			    is_asset_auth_rule && rw_url_is_roblox_asset_origin(cur_url) && rw_asset_auth_ready(),
			    used_nodot_cookie);
		}
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_URL, cur_url);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_HTTPHEADER, hdrs);
		if (is_asset_auth_rule && rw_url_is_roblox_asset_origin(cur_url)) {
			g_rw_curl.easy_setopt(easy, RW_CURLOPT_USERAGENT, "Roblox/WinInet");
		}
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_ACCEPT_ENCODING, "");
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_FOLLOWLOCATION, 0L);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_NOSIGNAL, 1L);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_TIMEOUT_MS, st->upstream_timeout_ms);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_CONNECTTIMEOUT_MS, st->upstream_timeout_ms / 2);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_SSL_VERIFYPEER, 1L);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_SSL_VERIFYHOST, 2L);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_WRITEFUNCTION, rw_curl_write_cb);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_WRITEDATA, &acc);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_HEADERFUNCTION, rw_curl_header_cb);
		g_rw_curl.easy_setopt(easy, RW_CURLOPT_HEADERDATA, &acc);

		if (mb == HW_ROBLOX_WEB_METHOD_HEAD && !head_as_get) {
			g_rw_curl.easy_setopt(easy, RW_CURLOPT_NOBODY, 1L);
		} else if (head_as_get) {
			g_rw_curl.easy_setopt(easy, RW_CURLOPT_NOBODY, 0L);
		} else if (hop == 0 && (mb == HW_ROBLOX_WEB_METHOD_POST || mb == HW_ROBLOX_WEB_METHOD_PATCH ||
		                        mb == HW_ROBLOX_WEB_METHOD_PUT || mb == HW_ROBLOX_WEB_METHOD_DELETE)) {
			g_rw_curl.easy_setopt(easy, RW_CURLOPT_CUSTOMREQUEST, req->method);
			if (req->body_len > 0 || mb == HW_ROBLOX_WEB_METHOD_POST || mb == HW_ROBLOX_WEB_METHOD_PUT ||
			    mb == HW_ROBLOX_WEB_METHOD_PATCH) {
				g_rw_curl.easy_setopt(easy, RW_CURLOPT_POSTFIELDS, req->body ? (const char *)req->body : "");
				g_rw_curl.easy_setopt(easy, RW_CURLOPT_POSTFIELDSIZE_LARGE, (long long)req->body_len);
			}
		}

		atomic_fetch_add_explicit(&st->proxied, 1, memory_order_relaxed);
		cres = g_rw_curl.easy_perform(easy);
		up_status = 0;
		if (cres == RW_CURLE_OK) {
			(void)g_rw_curl.easy_getinfo(easy, RW_CURLINFO_RESPONSE_CODE, &up_status);
		}
		if (cres != RW_CURLE_OK || acc.overflow) break;
		if (!used_nodot_cookie && hop < max_hops && up_status == 401 && is_asset_auth_rule &&
		    rw_url_is_roblox_asset_origin(cur_url) && rw_asset_auth_ready()) {
			used_nodot_cookie = 1;
			continue;
		}
		if (!allow_asset_redir) break;
		if ((up_status == 301 || up_status == 302 || up_status == 303 || up_status == 307 || up_status == 308) &&
		    hop < 6 && is_allowed_asset_redirect_url(acc.location)) {
			keep_client_hdrs = 0;
			if (mb == HW_ROBLOX_WEB_METHOD_HEAD) head_as_get = 1;
			snprintf(cur_url, sizeof(cur_url), "%s", acc.location);
			continue;
		}
		if (mb == HW_ROBLOX_WEB_METHOD_HEAD && !head_as_get && hop < 6 &&
		    (up_status == 403 || up_status == 404 || up_status == 405) &&
		    (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0)) {
			head_as_get = 1;
			continue;
		}
		if (!used_xml_unwrap && hop < 8 && up_status == 200 && mb == HW_ROBLOX_WEB_METHOD_GET &&
		    (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) && acc.buf &&
		    acc.len >= 32) {
			const uint8_t *xml_buf = acc.buf;
			size_t xml_len = acc.len;
			uint8_t *inflated = NULL;
			if (acc.buf[0] == 0x1f && acc.buf[1] == 0x8b && acc.buf[2] == 0x08) {
				size_t raw_len = 0;
				hw_gz_limits lim = {16u * 1024u * 1024u, 128u};
				if (hw_gz_inflate(acc.buf, acc.len, &lim, &inflated, &raw_len) == 0 && inflated && raw_len > 0) {
					xml_buf = inflated;
					xml_len = raw_len;
				}
			}
			int64_t inner_id = extract_xml_texture_id(xml_buf, xml_len);
			free(inflated);
			if (inner_id > 0 && inner_id != req_asset_id) {
				int rn = snprintf(cur_url, sizeof(cur_url), "%s://%s/v1/asset/?id=%lld", st->upstream_scheme, host,
				                  (long long)inner_id);
				if (rn > 0 && (size_t)rn < sizeof(cur_url)) {
					used_xml_unwrap = 1;
					keep_client_hdrs = 0;
					continue;
				}
			}
		}
		if (!used_strip_serverplace && hop < 6 && (up_status == 401 || up_status == 403 || up_status == 404) &&
		    (strcmp(rule->name, "assetdelivery") == 0 || strcmp(rule->name, "contentdelivery") == 0) &&
		    rw_query_has_key(req->query, "serverplaceid") && (req_asset_id > 0 || req_ver_id > 0)) {
			int rn;
			if (req_asset_id > 0) {
				rn = snprintf(cur_url, sizeof(cur_url), "%s://%s/v1/asset/?id=%lld", st->upstream_scheme, host,
				              (long long)req_asset_id);
			} else {
				rn = snprintf(cur_url, sizeof(cur_url), "%s://%s/v1/asset/?assetversionid=%lld", st->upstream_scheme,
				              host, (long long)req_ver_id);
			}
			if (rn > 0 && (size_t)rn < sizeof(cur_url)) {
				used_strip_serverplace = 1;
				keep_client_hdrs = 0;
				if (mb == HW_ROBLOX_WEB_METHOD_HEAD) head_as_get = 1;
				continue;
			}
		}
		if (!used_public_fallback && hop < 6 && (up_status == 401 || up_status == 403 || up_status == 404) &&
		    strcmp(rule->name, "assetdelivery") == 0 && req_asset_id > 0) {
			int64_t fb_id = 0;
			if (req_asset_id == 17165518166LL) {
				fb_id = 144076435LL;
			} else if (req_asset_id == 12197400310LL) {
				fb_id = 144076511LL;
			} else if (req_asset_id == 114302219876492LL) {
				fb_id = 507766666LL;
			} else if (req_asset_id == 84115930529096LL) {
				fb_id = 5591363797LL;
			}
			if (fb_id > 0) {
				int rn = snprintf(cur_url, sizeof(cur_url), "%s://%s/v1/asset/?id=%lld", st->upstream_scheme, host,
				                  (long long)fb_id);
				if (rn > 0 && (size_t)rn < sizeof(cur_url)) {
					used_public_fallback = 1;
					keep_client_hdrs = 0;
					if (mb == HW_ROBLOX_WEB_METHOD_HEAD) head_as_get = 1;
					continue;
				}
			}
		}
		break;
	}
	g_rw_curl.slist_free_all(hdrs);
	g_rw_curl.easy_cleanup(easy);

	if (acc.overflow) {
		free(acc.buf);
		respond_upstream_error(st, resp, 502, rule->name, host, "upstream response exceeded 16 MiB limit", cres);
		return 1;
	}
	if (cres != RW_CURLE_OK) {
		free(acc.buf);
		int st_code = (cres == RW_CURLE_OPERATION_TIMEDOUT) ? 504 : 502;
		const char *err_txt = g_rw_curl.easy_strerror ? g_rw_curl.easy_strerror(cres) : "upstream error";
		respond_upstream_error(st, resp, st_code, rule->name, host, err_txt, cres);
		return 1;
	}

	if ((mb != HW_ROBLOX_WEB_METHOD_HEAD || head_as_get) && acc.buf && acc.len >= 3 && acc.buf[0] == 0x1f &&
	    acc.buf[1] == 0x8b && acc.buf[2] == 0x08) {
		uint8_t *raw = NULL;
		size_t raw_len = 0;
		hw_gz_limits lim = {16u * 1024u * 1024u, 128u};
		if (hw_gz_inflate(acc.buf, acc.len, &lim, &raw, &raw_len) == 0 && raw && raw_len > 0) {
			free(acc.buf);
			acc.buf = raw;
			acc.len = raw_len;
			acc.cap = raw_len;
		}
	}

	int final_status = (up_status >= 100 && up_status <= 599) ? (int)up_status : 502;
	resp->status = final_status;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s",
	         acc.content_type[0] ? acc.content_type : "application/octet-stream");
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	if (used_xml_unwrap && final_status == 200) {
		add_hdr(resp, "X-Roblox-Cache: xml-unwrapped");
	} else if (used_strip_serverplace && final_status == 200) {
		add_hdr(resp, "X-Roblox-Cache: stripped-serverplace");
	} else if (used_public_fallback && final_status == 200) {
		add_hdr(resp, "X-Roblox-Cache: public-fallback");
	}

	char hdr_rule[128];
	snprintf(hdr_rule, sizeof(hdr_rule), "X-Roblox-Upstream-Rule: %s", rule->name);
	add_hdr(resp, hdr_rule);
	char hdr_st[64];
	snprintf(hdr_st, sizeof(hdr_st), "X-Roblox-Upstream-Status: %d", final_status);
	add_hdr(resp, hdr_st);

	if (acc.csrf_token[0]) {
		char hdr_csrf[256];
		snprintf(hdr_csrf, sizeof(hdr_csrf), "X-CSRF-Token: %s", acc.csrf_token);
		add_hdr(resp, hdr_csrf);
	}
	if (acc.retry_after[0] && (final_status == 429 || final_status == 503)) {
		char hdr_ra[96];
		snprintf(hdr_ra, sizeof(hdr_ra), "Retry-After: %s", acc.retry_after);
		add_hdr(resp, hdr_ra);
	}

	for (size_t i = 0; i < acc.set_cookie_count; i++) {
		add_hdr(resp, acc.set_cookies[i]);
	}

	if (mb == HW_ROBLOX_WEB_METHOD_HEAD) {
		if (head_as_get && acc.buf && acc.len > 0) {
			resp->head_content_length = (uint64_t)acc.len;
			resp->has_head_len = 1;
		} else if (!head_as_get && acc.has_content_length) {
			resp->head_content_length = acc.content_length;
			resp->has_head_len = 1;
		}
	} else if (final_status != 204 && final_status != 304 && acc.buf && acc.len > 0) {
		(void)hw_app_http_resp_set_body(resp, acc.buf, acc.len);
	} else if (final_status >= 400 && (!acc.buf || acc.len == 0)) {
		char json[256];
		snprintf(json, sizeof(json),
		         "{\"ok\":false,\"error\":\"upstream returned HTTP %d\",\"rule\":\"%s\",\"status\":%d}\n", final_status,
		         rule->name, final_status);
		hw_app_http_resp_set_json(resp, final_status, json);
	}

	free(acc.buf);
	return 1;
}

// ---- Embedded fallback shell HTML (synced with tools/roblox-web/index.html) -------------------

static const char K_FALLBACK_SHELL_HTML[] =
    "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<meta name=\"robots\" content=\"noindex,nofollow\">"
    "<title>Roblox</title>"
    "<script src=\"/roblox-web/rewrite.js\"></script>"
    "<link rel=\"stylesheet\" href=\"/roblox-web/app.css\"></head><body>"
    "<header id=\"rbx-titlebar\" class=\"topbar\">"
    "<a href=\"/home\" data-route=\"/home\" class=\"brand\">Roblox</a>"
    "<nav class=\"topnav\"><a href=\"/charts\" data-route=\"/charts\">Charts</a>"
    "<a href=\"/catalog\" data-route=\"/catalog\">Marketplace</a>"
    "<a href=\"/create\" data-route=\"/create\">Create</a>"
    "<a href=\"/transactions\" data-route=\"/transactions\">Robux</a></nav>"
    "<div class=\"topbar-right\"><a id=\"rbx-robux-pill\" href=\"/transactions\" data-route=\"/transactions\">0 R$</a>"
    "<span id=\"rbx-account-state\">Not signed in</span>"
    "<button id=\"rbx-signin-btn\" type=\"button\">Sign In</button></div></header>"
    "<aside id=\"rbx-sidebar\" class=\"sidebar\"></aside>"
    "<main id=\"rbx-main\" class=\"main-wrap\">"
    "<section id=\"rbx-status-panel\" role=\"status\"><span id=\"rbx-status-text\">Loading...</span>"
    "<div id=\"rbx-error-box\" role=\"alert\" hidden><pre id=\"rbx-error-detail\"></pre></div></section>"
    "<div id=\"rbx-view-root\"></div>"
    "<section id=\"rbx-canvas-stage\" hidden><canvas id=\"canvas\" width=\"1280\" height=\"720\"></canvas></section>"
    "</main>"
    "<div id=\"rbx-play-modal\" role=\"dialog\" hidden><button id=\"rbx-modal-play-btn\" type=\"button\">Play Now "
    "(holyWisp)</button></div>"
    "<div id=\"rbx-auth-modal\" role=\"dialog\" hidden></div>"
    "<aside id=\"rbx-chat-drawer\" class=\"chat-drawer\"></aside>"
    "<script src=\"/roblox-web/app.js\" defer></script></body></html>\n";

// ---- JSON endpoints ---------------------------------------------------------------------------

static int serve_config_json(const roblox_web_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");

	char esc_host[256], esc_priv[256], esc_rooms[256], esc_accts[256], esc_stomp[256], esc_health[256];
	json_escape(st->frontend_host, esc_host, sizeof(esc_host));
	json_escape(st->private_url, esc_priv, sizeof(esc_priv));
	json_escape(st->rooms_api, esc_rooms, sizeof(esc_rooms));
	json_escape(st->accounts_api, esc_accts, sizeof(esc_accts));
	json_escape(st->stomp_url, esc_stomp, sizeof(esc_stomp));
	json_escape(st->stomp_health, esc_health, sizeof(esc_health));

	hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
	int pb_on = hw_stomp_edge_is_loaded(pb_mgr);

	char buf[8192];
	int pos = snprintf(buf, sizeof(buf),
	                   "{\"ok\":true,\"frontendHost\":\"%s\",\"privateUrl\":\"%s\",\"roomsApi\":\"%s\","
	                   "\"catalogApi\":\"/roblox/catalog/entries\",\"marketApi\":\"/roblox/market\","
	                   "\"accountsApi\":\"%s\",\"socialApi\":\"/roblox/social\",\"stompUrl\":\"%s\","
	                   "\"stompHealth\":\"%s\",\"stompEdgeLoaded\":%s,\"cdnReady\":%s,\"rules\":[",
	                   esc_host, esc_priv, esc_rooms, esc_accts, esc_stomp, esc_health, pb_on ? "true" : "false",
	                   st->cdn_dir[0] ? "true" : "false");
	if (pos <= 0 || (size_t)pos >= sizeof(buf)) return -1;

	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		char esc_up[256];
		json_escape(st->rule_hosts[i], esc_up, sizeof(esc_up));
		int n = snprintf(
		    buf + pos, sizeof(buf) - (size_t)pos,
		    "%s{\"name\":\"%s\",\"category\":\"%s\",\"target\":\"%s\",\"upstream\":\"%s\",\"blackhole\":%s}",
		    i == 0 ? "" : ",", K_REWRITE_RULES[i].name, K_REWRITE_RULES[i].category, K_REWRITE_RULES[i].stomp_target,
		    esc_up, K_REWRITE_RULES[i].telemetry_blackhole ? "true" : "false");
		if (n <= 0 || (size_t)(pos + n) >= sizeof(buf) - 4) return -1;
		pos += n;
	}
	int tail = snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}\n");
	if (tail <= 0 || (size_t)(pos + tail) >= sizeof(buf)) return -1;
	size_t total = (size_t)(pos + tail);
	if (req && strcmp(req->method, "HEAD") == 0) {
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		resp->head_content_length = (uint64_t)total;
		resp->has_head_len = 1;
	} else {
		hw_app_http_resp_set_json(resp, 200, buf);
	}
	return 1;
}

static int serve_health_json(const roblox_web_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	int64_t up = (int64_t)time(NULL) - st->started_sec;
	hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
	int pb_on = hw_stomp_edge_is_loaded(pb_mgr);
	char json[512];
	int jn = snprintf(json, sizeof(json),
	                  "{\"ok\":true,\"app\":\"roblox_web\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
	                  "\"requests\":%llu,\"proxied\":%llu,\"telemetry_dropped\":%llu,\"errors\":%llu,"
	                  "\"rules\":%zu,\"stomp_edge\":%s,\"curl_ready\":%s}\n",
	                  (long long)(up > 0 ? up : 0),
	                  (unsigned long long)atomic_load_explicit(&st->requests, memory_order_relaxed),
	                  (unsigned long long)atomic_load_explicit(&st->proxied, memory_order_relaxed),
	                  (unsigned long long)atomic_load_explicit(&st->telemetry_dropped, memory_order_relaxed),
	                  (unsigned long long)atomic_load_explicit(&st->errors, memory_order_relaxed), RW_RULE_COUNT,
	                  pb_on ? "true" : "false",
	                  rw_curl_ready() ? "true" : "false");
	if (req && strcmp(req->method, "HEAD") == 0 && jn > 0 && (size_t)jn < sizeof(json)) {
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", 32);
		resp->head_content_length = (uint64_t)jn;
		resp->has_head_len = 1;
	} else {
		hw_app_http_resp_set_json(resp, 200, json);
	}
	return 1;
}

static int match_rewrite_path(const roblox_web_state *st, const char *path, size_t *rule_idx_out,
                              const char **rest_out) {
	const char *after = NULL;
	if (strcasecmp(path, "/asset") == 0 || strcasecmp(path, "/asset/") == 0 || strcasecmp(path, "/v1/asset") == 0 ||
	    strcasecmp(path, "/v1/asset/") == 0) {
		for (size_t i = 0; i < RW_RULE_COUNT; i++) {
			if (strcmp(K_REWRITE_RULES[i].name, "assetdelivery") == 0) {
				*rule_idx_out = i;
				*rest_out = "/v1/asset/";
				return 1;
			}
		}
		return 0;
	}
	if (strncasecmp(path, "/assetdelivery/", 15) == 0) {
		const char *rest = path + 14;
		if (strncasecmp(rest, "/v1/assetId/", 12) == 0 || strncasecmp(rest, "/v2/assetId/", 12) == 0) {
			return 0; // Handled by roblox_api_compat with same-origin /v1/asset/?id=... location.
		}
		if (strcasecmp(rest, "/asset") == 0 || strcasecmp(rest, "/asset/") == 0 || strcasecmp(rest, "/v1/asset") == 0 ||
		    strcasecmp(rest, "/v1/asset/") == 0) {
			rest = "/v1/asset/";
		}
		for (size_t i = 0; i < RW_RULE_COUNT; i++) {
			if (strcmp(K_REWRITE_RULES[i].name, "assetdelivery") == 0) {
				*rule_idx_out = i;
				*rest_out = rest;
				return 1;
			}
		}
		return 0;
	}
	if (st->private_url_len > 0 && strncmp(path, st->private_url, st->private_url_len) == 0 &&
	    path[st->private_url_len] == '/') {
		after = path + st->private_url_len + 1;
	} else if (strncmp(path, "/rbx/", 5) == 0) {
		after = path + 5;
	} else if (strncmp(path, "/stomp/up/", 10) == 0) {
		after = path + 10;
	} else if (strncmp(path, "/stomp/", 7) == 0) {
		after = path + 7;
	} else {
		return 0;
	}

	const char *slash = strchr(after, '/');
	if (!slash || slash == after) return 0;
	size_t rlen = (size_t)(slash - after);
	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		if (strlen(K_REWRITE_RULES[i].name) == rlen && memcmp(K_REWRITE_RULES[i].name, after, rlen) == 0) {
			*rule_idx_out = i;
			*rest_out = slash;
			return 1;
		}
	}
	return 0;
}

static int path_is_prefix_or_exact(const char *path, const char *prefix) {
	size_t n = strlen(prefix);
	return strncmp(path, prefix, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

static const uint8_t K_BEACON_1X1_PNG[70] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x60, 0x60, 0x60, 0x60, 0x00, 0x00, 0x00, 0x05, 0x00, 0x01,
    0xa5, 0xf6, 0x45, 0x40, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

static int is_telemetry_beacon_route(const char *path) {
	return strcasecmp(path, "/studio/e.png") == 0 || strcasecmp(path, "/e.png") == 0 ||
	       strcasecmp(path, "/game/e.png") == 0 || strcasecmp(path, "/analytics/e.png") == 0;
}

static int is_studio_login_ashx_route(const char *path) {
	return strcasecmp(path, "/login/negotiate.ashx") == 0 || strcasecmp(path, "/login/negotiateasync.ashx") == 0 ||
	       strcasecmp(path, "/login/requestauth.ashx") == 0 || strcasecmp(path, "/login/logout.ashx") == 0;
}

static int serve_telemetry_beacon(roblox_web_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "OPTIONS") == 0) {
		add_security_headers(resp, 0);
		add_cors_headers_if_allowed(st, req, resp);
		add_hdr(resp, "Allow: GET, HEAD, POST, OPTIONS");
		add_hdr(resp, "Access-Control-Allow-Methods: GET, HEAD, POST, OPTIONS");
		add_hdr(resp, "Access-Control-Allow-Headers: Content-Type, Accept");
		add_hdr(resp, "Access-Control-Max-Age: 600");
		add_hdr(resp, "Cache-Control: no-store");
		resp->status = 204;
		return 1;
	}
	int is_get = (strcmp(req->method, "GET") == 0);
	int is_head = (strcmp(req->method, "HEAD") == 0);
	int is_post = (strcmp(req->method, "POST") == 0);
	if (!is_get && !is_head && !is_post) {
		respond_method_not_allowed(resp, "Allow: GET, HEAD, POST", "{\"ok\":false,\"error\":\"method not allowed\"}\n");
		return 1;
	}
	atomic_fetch_add_explicit(&st->telemetry_dropped, 1, memory_order_relaxed);
	resp->status = 200;
	memcpy(resp->content_type, "image/png", 10);
	add_security_headers(resp, 0);
	add_cors_headers_if_allowed(st, req, resp);
	add_hdr(resp, "Cache-Control: no-store");
	add_hdr(resp, "X-Roblox-Telemetry: beacon");
	if (is_head) {
		resp->head_content_length = (uint64_t)sizeof(K_BEACON_1X1_PNG);
		resp->has_head_len = 1;
	} else {
		(void)hw_app_http_resp_set_body(resp, K_BEACON_1X1_PNG, sizeof(K_BEACON_1X1_PNG));
	}
	return 1;
}

static int serve_studio_login_ashx(const roblox_web_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !resp) return 0;
	if (strcmp(req->method, "OPTIONS") == 0) {
		add_security_headers(resp, 0);
		add_cors_headers_if_allowed(st, req, resp);
		add_hdr(resp, "Allow: GET, HEAD, POST, OPTIONS");
		add_hdr(resp, "Access-Control-Allow-Methods: GET, HEAD, POST, OPTIONS");
		add_hdr(resp, "Access-Control-Allow-Headers: Content-Type, X-CSRF-Token, RBX-Authentication-Ticket, Accept");
		add_hdr(resp, "Access-Control-Max-Age: 600");
		add_hdr(resp, "Cache-Control: no-store");
		resp->status = 204;
		return 1;
	}
	int is_get_head = (strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0);
	int is_post = (strcmp(req->method, "POST") == 0);
	if (!is_get_head && !is_post) {
		respond_method_not_allowed(resp, "Allow: GET, HEAD, POST", "{\"ok\":false,\"error\":\"method not allowed\"}\n");
		return 1;
	}

	const char *xfp = req_hdr(req, "X-Forwarded-Proto");
	int is_https = (xfp && strcasecmp(xfp, "https") == 0);
	const char *secure_attr = is_https ? "; Secure" : "";

	add_security_headers(resp, 0);
	add_cors_headers_if_allowed(st, req, resp);
	add_hdr(resp, "Cache-Control: no-store");
	memcpy(resp->content_type, "text/plain; charset=utf-8", sizeof("text/plain; charset=utf-8"));

	if (strcasecmp(req->path, "/login/logout.ashx") == 0) {
		char cookie_hdr[256];
		snprintf(cookie_hdr, sizeof(cookie_hdr),
		         "Set-Cookie: .ROBLOSECURITY=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax%s", secure_attr);
		add_hdr(resp, cookie_hdr);
		resp->status = 200;
		return 1;
	}

	if (strcasecmp(req->path, "/login/requestauth.ashx") == 0) {
		const char *origin_host = (req->host && req->host[0] && valid_host_str(req->host)) ? req->host
		                                                                                   : st->frontend_host;
		if (!origin_host || !origin_host[0]) origin_host = RW_DEFAULT_FRONTEND_HOST;
		int local_http = !is_https && is_loopback_host(origin_host);
		char ticket_url[384];
		int tn = snprintf(ticket_url, sizeof(ticket_url), "%s://%s/Login/Negotiate.ashx?suggest=hw_studio_local_ticket",
		                  local_http ? "http" : "https", origin_host);
		resp->status = 200;
		if (tn > 0 && (size_t)tn < sizeof(ticket_url)) {
			if (strcmp(req->method, "HEAD") == 0) {
				resp->head_content_length = (uint64_t)tn;
				resp->has_head_len = 1;
			} else {
				(void)hw_app_http_resp_set_body(resp, ticket_url, (size_t)tn);
			}
		}
		return 1;
	}

	// /login/negotiate.ashx or /login/negotiateasync.ashx
	char suggest[128];
	suggest[0] = '\0';
	if (req->query && req->query[0]) {
		if (!rw_form_kv_get_ci(req->query, "suggest", suggest, sizeof(suggest)) || !rw_valid_ticket_token(suggest)) {
			suggest[0] = '\0';
		}
	}
	if (!suggest[0] && req->body && req->body_len > 0 && req->body_len < 1024) {
		char body_str[1024];
		memcpy(body_str, req->body, req->body_len);
		body_str[req->body_len] = '\0';
		if (!rw_form_kv_get_ci(body_str, "suggest", suggest, sizeof(suggest)) || !rw_valid_ticket_token(suggest)) {
			suggest[0] = '\0';
		}
	}
	if (!suggest[0]) {
		const char *hdr_ticket = req_hdr(req, "RBX-Authentication-Ticket");
		if (hdr_ticket && hdr_ticket[0] && strlen(hdr_ticket) < sizeof(suggest) && rw_valid_ticket_token(hdr_ticket)) {
			snprintf(suggest, sizeof(suggest), "%s", hdr_ticket);
		}
	}

	char token[192];
	if (suggest[0]) {
		snprintf(token, sizeof(token), "_|WARNING:-DO-NOT-SHARE-THIS|--hw_studio_%s", suggest);
	} else {
		snprintf(token, sizeof(token), "_|WARNING:-DO-NOT-SHARE-THIS|--hw_studio_local_session");
	}
	char cookie_hdr[HW_APP_MAX_HDR_LINE];
	snprintf(cookie_hdr, sizeof(cookie_hdr), "Set-Cookie: .ROBLOSECURITY=%s; Path=/; HttpOnly; SameSite=Lax%s", token,
	         secure_attr);
	add_hdr(resp, cookie_hdr);
	resp->status = 200;
	return 1;
}

static int path_has_ci_suffix(const char *path, const char *suffix) {
	size_t plen = strlen(path);
	size_t slen = strlen(suffix);
	return plen >= slen && strcasecmp(path + plen - slen, suffix) == 0;
}

static int host_is_roblox_api_subdomain(const char *req_host) {
	if (!req_host || !req_host[0]) return 0;
	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		if (host_matches_frontend(req_host, K_REWRITE_RULES[i].default_host)) return 1;
	}
	return 0;
}

static int path_has_api_version_segment(const char *path) {
	if (!path || path[0] != '/') return 0;
	const char *seg2 = strchr(path + 1, '/');
	if (!seg2 || (seg2[1] != 'v' && seg2[1] != 'V')) return 0;
	const char *p = seg2 + 2;
	if (*p < '0' || *p > '9') return 0;
	while (*p >= '0' && *p <= '9') p++;
	return (*p == '/' || *p == '\0');
}

// Match all Roblox Web SPA deep-link routes so direct reloads serve the shell instead of 404.
// Never swallow Studio/Web API data endpoints (.ashx, .aspx, .json, /my/*/json, /users/account-info,
// or versioned REST API routes like /groups/v1/, /games/v1/, /users/v1/, /catalog/v1/).
static int is_shell_route(const roblox_web_state *st, const char *path) {
	if (path_has_ci_suffix(path, ".ashx") || path_has_ci_suffix(path, ".aspx") ||
	    path_has_ci_suffix(path, ".json") || path_has_ci_suffix(path, ".xml") || path_has_ci_suffix(path, "/json") ||
	    path_has_ci_suffix(path, "-json") || path_has_api_version_segment(path) ||
	    strcasecmp(path, "/users/account-info") == 0 || strcasecmp(path, "/my/economy-status") == 0 ||
	    strcasecmp(path, "/games/getgameinstancesjson") == 0) {
		return 0;
	}
	if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0 || strcmp(path, st->private_url) == 0 ||
	    (strncmp(path, st->private_url, st->private_url_len) == 0 && strcmp(path + st->private_url_len, "/") == 0)) {
		return 1;
	}
	static const char *const spa_routes[] = {
	    "/home",  "/charts", "/discover",    "/games",  "/catalog", "/inventory", "/trades", "/transactions",
	    "/users", "/my",     "/communities", "/groups", "/create",  "/login",     "/signup",
	};
	for (size_t i = 0; i < sizeof(spa_routes) / sizeof(spa_routes[0]); i++) {
		if (path_is_prefix_or_exact(path, spa_routes[i])) return 1;
	}
	return 0;
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *roblox_web_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	roblox_web_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	snprintf(st->private_url, sizeof(st->private_url), "%s", RW_DEFAULT_PRIVATE_URL);
	st->private_url_len = strlen(st->private_url);
	snprintf(st->frontend_host, sizeof(st->frontend_host), "%s", RW_DEFAULT_FRONTEND_HOST);
	st->enforce_host = 0;
	snprintf(st->static_dir, sizeof(st->static_dir), "%s", RW_DEFAULT_STATIC_DIR);
	st->cdn_dir[0] = '\0';
	snprintf(st->rooms_api, sizeof(st->rooms_api), "%s", RW_DEFAULT_ROOMS_API);
	snprintf(st->accounts_api, sizeof(st->accounts_api), "%s", RW_DEFAULT_ACCOUNTS_API);
	snprintf(st->stomp_url, sizeof(st->stomp_url), "%s", RW_DEFAULT_STOMP_URL);
	snprintf(st->stomp_health, sizeof(st->stomp_health), "%s", RW_DEFAULT_STOMP_HEALTH);
	snprintf(st->upstream_scheme, sizeof(st->upstream_scheme), "%s", RW_DEFAULT_SCHEME);
	st->upstream_timeout_ms = RW_DEFAULT_TIMEOUT_MS;
	for (size_t i = 0; i < RW_RULE_COUNT; i++) {
		snprintf(st->rule_hosts[i], sizeof(st->rule_hosts[i]), "%s", K_REWRITE_RULES[i].default_host);
	}
	if (host && host->arg && host->arg[0]) {
		parse_arg_string(st, host->arg);
	}
	load_env_overrides(st);
	(void)rw_asset_auth_ready();
	if (host) st->pg = host->pg;
	st->started_sec = (int64_t)time(NULL);
	return st;
}

static int roblox_web_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	roblox_web_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *path = req->path;

	// Never swallow dedicated sibling app routes.
	if (strncmp(path, "/rcc/", 5) == 0 || strcmp(path, "/rcc") == 0 || strncmp(path, "/roblox/", 8) == 0 ||
	    strncmp(path, "/__estrogen_fw", 14) == 0 || strcmp(path, "/stomp/health") == 0 ||
	    strncmp(path, "/stomp/sync-relay", 17) == 0 || strcmp(path, "/stomp/pb") == 0 ||
	    strncmp(path, "/stomp/handoff/", 15) == 0 || strcmp(path, "/_pb") == 0 || strncmp(path, "/_ho/", 5) == 0 ||
	    strcmp(path, "/api/status") == 0) {
		return 0;
	}

	size_t rule_idx = 0;
	const char *upstream_rest = NULL;
	int is_beacon = is_telemetry_beacon_route(path);
	int is_login_ashx = !is_beacon && is_studio_login_ashx_route(path);
	int is_rewrite = !is_beacon && !is_login_ashx && match_rewrite_path(st, path, &rule_idx, &upstream_rest);
	int is_shell = !is_beacon && !is_login_ashx && !is_rewrite && !host_is_roblox_api_subdomain(req->host) &&
	               is_shell_route(st, path);

	int is_config = (strcmp(path, "/roblox-web/config") == 0 ||
	                 (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                  strcmp(path + st->private_url_len, "/config") == 0));

	int is_health = (strcmp(path, "/roblox-web/health") == 0 ||
	                 (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                  strcmp(path + st->private_url_len, "/health") == 0));

	const char *asset_rel = NULL;
	if (!is_config && !is_health) {
		if (strncmp(path, "/roblox-web/", 12) == 0) {
			asset_rel = path + 12;
		} else if (strncmp(path, st->private_url, st->private_url_len) == 0 &&
		           strncmp(path + st->private_url_len, "/assets/", 8) == 0) {
			asset_rel = path + st->private_url_len + 8;
		}
	}

	int is_content_cdn = (st->cdn_dir[0] != '\0' && strncmp(path, "/content/", 9) == 0);

	if (!is_beacon && !is_login_ashx && !is_rewrite && !is_shell && !is_config && !is_health && !asset_rel &&
	    !is_content_cdn) {
		return 0;
	}

	if (st->enforce_host && !host_matches_frontend(req->host, st->frontend_host)) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"host does not match configured frontend\"}\n");
		return 1;
	}

	if (is_content_cdn) {
		if (strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0) {
			int rc = serve_contained_file(st->cdn_dir, path + 1, req, resp, 0, 1);
			if (rc == 1) {
				atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
				return 1;
			}
		}
		if (!is_beacon && !is_login_ashx && !is_rewrite && !is_shell && !is_config && !is_health && !asset_rel) {
			return 0;
		}
	}

	atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);

	if (is_beacon) {
		return serve_telemetry_beacon(st, req, resp);
	}

	if (is_login_ashx) {
		return serve_studio_login_ashx(st, req, resp);
	}

	if (is_health) {
		if (strcmp(req->method, "OPTIONS") == 0) {
			add_security_headers(resp, 0);
			add_cors_headers_if_allowed(st, req, resp);
			add_hdr(resp, "Allow: GET, HEAD, OPTIONS");
			add_hdr(resp, "Access-Control-Allow-Methods: GET, HEAD, OPTIONS");
			add_hdr(resp, "Access-Control-Allow-Headers: Accept, Content-Type");
			add_hdr(resp, "Access-Control-Max-Age: 600");
			add_hdr(resp, "Cache-Control: no-store");
			resp->status = 204;
			return 1;
		}
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			respond_method_not_allowed(resp, "Allow: GET, HEAD",
			                           "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		add_cors_headers_if_allowed(st, req, resp);
		return serve_health_json(st, req, resp);
	}

	if (is_config) {
		if (strcmp(req->method, "OPTIONS") == 0) {
			add_security_headers(resp, 0);
			add_cors_headers_if_allowed(st, req, resp);
			add_hdr(resp, "Allow: GET, HEAD, OPTIONS");
			add_hdr(resp, "Access-Control-Allow-Methods: GET, HEAD, OPTIONS");
			add_hdr(resp, "Access-Control-Allow-Headers: Accept, Content-Type");
			add_hdr(resp, "Access-Control-Max-Age: 600");
			add_hdr(resp, "Cache-Control: no-store");
			resp->status = 204;
			return 1;
		}
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			respond_method_not_allowed(resp, "Allow: GET, HEAD",
			                           "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		add_cors_headers_if_allowed(st, req, resp);
		return serve_config_json(st, req, resp);
	}

	if (is_shell) {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			respond_method_not_allowed(resp, "Allow: GET, HEAD",
			                           "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		if (st->cdn_dir[0]) {
			char link_hdr[HW_APP_MAX_HDR_LINE];
			int ln = snprintf(link_hdr, sizeof(link_hdr),
			                  "Link: <%s/clientsettingscdn/ClientSettings.json>; rel=preload; as=fetch; crossorigin, "
			                  "<%s/cdn/WasmLoader.js>; rel=preload; as=script; crossorigin, "
			                  "<%s/cdn/WasmPlayer.js>; rel=preload; as=script; crossorigin",
			                  st->private_url, st->private_url, st->private_url);
			if (ln > 0 && (size_t)ln < sizeof(link_hdr)) {
				add_hdr(resp, link_hdr);
			}
		}
		int rc = serve_contained_file(st->static_dir, "index.html", req, resp, 1, 0);
		if (rc == 1) return 1;
		resp->status = 200;
		memcpy(resp->content_type, "text/html; charset=utf-8", sizeof("text/html; charset=utf-8"));
		add_security_headers(resp, 1);
		if (strcmp(req->method, "HEAD") == 0) {
			resp->head_content_length = (uint64_t)(sizeof(K_FALLBACK_SHELL_HTML) - 1);
			resp->has_head_len = 1;
		} else if (strcmp(req->method, "GET") == 0) {
			(void)hw_app_http_resp_set_body(resp, K_FALLBACK_SHELL_HTML, sizeof(K_FALLBACK_SHELL_HTML) - 1);
		}
		return 1;
	}

	if (asset_rel) {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			respond_method_not_allowed(resp, "Allow: GET, HEAD",
			                           "{\"ok\":false,\"error\":\"method not allowed\"}\n");
			return 1;
		}
		int rc = serve_contained_file(st->static_dir, asset_rel, req, resp, 0, 0);
		if (rc == 1) {
			add_hdr(resp, "Cache-Control: public, max-age=300");
			return 1;
		}
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, rc < 0 ? 400 : 404,
		                          rc < 0 ? "{\"ok\":false,\"error\":\"invalid asset path\"}\n"
		                                 : "{\"ok\":false,\"error\":\"asset not found\"}\n");
		return 1;
	}

	return proxy_rewrite_request(st, rule_idx, upstream_rest, req, resp);
}

static void roblox_web_destroy(void *state) {
	free(state);
}

static const hw_app_module K_ROBLOX_WEB_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_web",
    .default_mounts = {NULL},
    .default_mount_count = 0, // Matches configured private_url, SPA deep links, assets, and rewrite prefixes
    .init = roblox_web_init,
    .on_http = roblox_web_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = roblox_web_destroy,
};

const hw_app_module *hw_app_roblox_web_v1(void) {
	return &K_ROBLOX_WEB_MODULE;
}
