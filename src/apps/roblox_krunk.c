/*
 * apps/roblox_krunk.c - KrunkNative web client hosting and bounded relay URL rewriter
 * (`use roblox_krunk [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 */
#include "roblox_krunk.h"

#include "holywisp/app.h"
#include "holywisp/sys.h"

#include "rcc_rooms.h"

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

#define RK_DEFAULT_CLIENT_DIR  "/home/dev/src/KrunkNative/dist/web"
#define RK_DEFAULT_PRIVATE_URL "/krunk"
#define RK_DEFAULT_PLAY_URL    "https://play.krunk.io/"
#define RK_DEFAULT_RELAY_URL   "/krunk/relay"
#define RK_DEFAULT_WISP_URL    "wss://play.krunk.io/wisp/"
#define RK_DEFAULT_REVIQ_HOST  HW_ROBLOX_KRUNK_DEFAULT_REVIQ
#define RK_REVIQ_TIMEOUT_MS    10000L
#define RK_MAX_HOST_LEN        128
#define RK_MAX_URL_LEN         256

// ---- Explicit bounded host->path rewrite table ------------------------------------------------
// Longest/most-specific prefixes first so JS expressions rewrite to valid JS loading
// `https://js.rev.iq/<reviq_host>` (default `fracit.al`).

static const hw_roblox_krunk_rule K_KRUNK_REWRITE_RULES[] = {
    {"wisp", "wss://play.krunk.io/wisp/", "/wisp/", 1},
    {"native", "wss://play.krunk.io/native", "/native", 1},
    {"knet", "https://play.krunk.io/knet/", "/knet/", 0},
    {"rtc", "https://play.krunk.io/rtc", "/rtc", 0},
    {"wt", "https://wt.krunk.io:8443/native", "/wt/native", 0},
    {"assets", "https://assets.krunk.io/", "/assets/", 0},
    {"reviq_canonical", "'https://js.rev.iq/' + CANONICAL_HOST", NULL, 0},
    {"reviq_host_expr", "https://js.rev.iq/' + host + '", NULL, 0},
    {"reviq_krunk", "https://js.rev.iq/krunk.io", NULL, 0},
    {"reviq_slash", "https://js.rev.iq/", NULL, 0},
};

#define RK_RULE_COUNT (sizeof(K_KRUNK_REWRITE_RULES) / sizeof(K_KRUNK_REWRITE_RULES[0]))
_Static_assert(RK_RULE_COUNT <= HW_ROBLOX_KRUNK_MAX_RULES, "RK_RULE_COUNT exceeds HW_ROBLOX_KRUNK_MAX_RULES");

const hw_roblox_krunk_rule *hw_roblox_krunk_rules(size_t *count_out) {
	if (count_out) *count_out = RK_RULE_COUNT;
	return K_KRUNK_REWRITE_RULES;
}

// ---- Runtime dlopen(libcurl.so.4) ABI for bounded /reviq/* proxy ------------------------------

typedef void rk_curl;
typedef struct rk_curl_slist rk_curl_slist;
typedef size_t (*rk_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	RK_CURLE_OK = 0,
	RK_CURLE_OPERATION_TIMEDOUT = 28,
	RK_CURLOPT_WRITEDATA = 10001,
	RK_CURLOPT_URL = 10002,
	RK_CURLOPT_HTTPHEADER = 10023,
	RK_CURLOPT_HEADERDATA = 10029,
	RK_CURLOPT_NOBODY = 44,
	RK_CURLOPT_FOLLOWLOCATION = 52,
	RK_CURLOPT_SSL_VERIFYPEER = 64,
	RK_CURLOPT_SSL_VERIFYHOST = 81,
	RK_CURLOPT_NOSIGNAL = 99,
	RK_CURLOPT_TIMEOUT_MS = 155,
	RK_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RK_CURLOPT_WRITEFUNCTION = 20011,
	RK_CURLOPT_HEADERFUNCTION = 20079,
	RK_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rk_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	rk_curl *(*easy_init)(void);
	void (*easy_cleanup)(rk_curl *c);
	int (*easy_setopt)(rk_curl *c, int opt, ...);
	int (*easy_perform)(rk_curl *c);
	int (*easy_getinfo)(rk_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	rk_curl_slist *(*slist_append)(rk_curl_slist *list, const char *str);
	void (*slist_free_all)(rk_curl_slist *list);
} rk_curl_api;

static rk_curl_api g_rk_curl;
static pthread_once_t g_rk_curl_once = PTHREAD_ONCE_INIT;

static void rk_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rk_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define RK_LOAD_SYM(field, sym)                                 \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_rk_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_rk_curl.field, &p_, sizeof(g_rk_curl.field)); \
	} while (0)
	RK_LOAD_SYM(global_init, curl_global_init);
	RK_LOAD_SYM(easy_init, curl_easy_init);
	RK_LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	RK_LOAD_SYM(easy_setopt, curl_easy_setopt);
	RK_LOAD_SYM(easy_perform, curl_easy_perform);
	RK_LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	RK_LOAD_SYM(easy_strerror, curl_easy_strerror);
	RK_LOAD_SYM(slist_append, curl_slist_append);
	RK_LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef RK_LOAD_SYM
	g_rk_curl.handle = h;
	(void)g_rk_curl.global_init(3L);
	g_rk_curl.loaded = 1;
}

static int rk_curl_ready(void) {
	pthread_once(&g_rk_curl_once, rk_curl_load_once);
	return g_rk_curl.loaded == 1;
}

typedef struct roblox_krunk_state {
	char client_dir[PATH_MAX];
	char private_url[128];
	size_t private_url_len;
	char play_url[RK_MAX_URL_LEN];
	char relay_url[RK_MAX_URL_LEN];
	char wisp_url[RK_MAX_URL_LEN];
	char reviq_host[RK_MAX_HOST_LEN];
	char frontend_host[RK_MAX_HOST_LEN];
	int enforce_host;
	int64_t started_sec;
	_Atomic uint64_t requests;
	_Atomic uint64_t static_hits;
	_Atomic uint64_t rewritten_hits;
	_Atomic uint64_t reviq_proxied;
	_Atomic uint64_t not_modified;
	_Atomic uint64_t errors;
} roblox_krunk_state;

// ---- Helpers ----------------------------------------------------------------------------------

static inline void rk_inc(_Atomic uint64_t *p) {
	atomic_fetch_add_explicit(p, 1, memory_order_relaxed);
}

static inline uint64_t rk_load(const _Atomic uint64_t *p) {
	return atomic_load_explicit(p, memory_order_relaxed);
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	size_t len = 0;
	while (line[len] != '\0') {
		char c = line[len];
		if (c == '\r' || c == '\n') return;
		len++;
	}
	if (len >= HW_APP_MAX_HDR_LINE) len = HW_APP_MAX_HDR_LINE - 1;
	char *dst = resp->extra_headers[resp->extra_header_count++];
	memcpy(dst, line, len);
	dst[len] = '\0';
}

static void add_security_headers(hw_app_http_resp *resp, int is_html) {
	add_hdr(resp, "X-Content-Type-Options: nosniff");
	add_hdr(resp, "Referrer-Policy: no-referrer");
	add_hdr(resp, "Cross-Origin-Resource-Policy: same-origin");
	if (is_html) {
		add_hdr(resp, "Cross-Origin-Opener-Policy: same-origin-allow-popups");
	}
}

static void json_escape(const char *in, char *out, size_t cap) {
	if (!out || cap == 0) return;
	size_t o = 0;
	const char *p = in ? in : "";
	while (*p && o + 1 < cap) {
		const char *run = p;
		while (*p) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) {
			size_t rlen = (size_t)(p - run);
			size_t avail = cap - 1 - o;
			if (rlen > avail) rlen = avail;
			memcpy(out + o, run, rlen);
			o += rlen;
			if (o + 1 >= cap) break;
		}
		if (!*p || o + 2 >= cap) break;
		unsigned char c = (unsigned char)*p++;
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

static int valid_url_or_path(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n >= RK_MAX_URL_LEN) return 0;
	if (!(s[0] == '/' || strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0 ||
	      strncmp(s, "wss://", 6) == 0 || strncmp(s, "ws://", 5) == 0)) {
		return 0;
	}
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c <= 0x20 || c == 0x7f || c == '"' || c == '\'' || c == '<' || c == '>') return 0;
	}
	return 1;
}

static int valid_host_str(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n >= RK_MAX_HOST_LEN) return 0;
	int seen_colon = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == ':') {
			if (seen_colon || i == 0 || i + 1 == n) return 0;
			seen_colon = 1;
			continue;
		}
		if (seen_colon) {
			if (!(c >= '0' && c <= '9')) return 0;
		} else {
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
				return 0;
			}
			if (c == '.' && i > 0 && s[i - 1] == '.') return 0;
		}
	}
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

static int contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	int n0 = tolower((unsigned char)needle[0]);
	size_t rest_len = strlen(needle + 1);
	for (const char *p = hay; *p; p++) {
		if (tolower((unsigned char)*p) == n0 && (rest_len == 0 || strncasecmp(p + 1, needle + 1, rest_len) == 0)) {
			return 1;
		}
	}
	return 0;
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
		if (tlen == elen && strncasecmp(tok, enc, elen) == 0) return 1;
		while (*p && *p != ',') p++;
	}
	return 0;
}

static int etag_matches(const char *if_none_match, const char *etag) {
	if (!if_none_match || !*if_none_match || !etag || !*etag) return 0;
	const char *target = (strncmp(etag, "W/", 2) == 0) ? etag + 2 : etag;
	size_t tlen = strlen(target);
	const char *p = if_none_match;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t len = (size_t)(end - start);
		if (len == 1 && start[0] == '*') return 1;
		if (len >= 2 && start[0] == 'W' && start[1] == '/') {
			start += 2;
			len -= 2;
		}
		if (len == tlen && memcmp(start, target, tlen) == 0) return 1;
	}
	return 0;
}

static const char *mime_for_path(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot) return "application/octet-stream";
	if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
	if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
	if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
	if (strcasecmp(dot, ".json") == 0) return "application/json; charset=utf-8";
	if (strcasecmp(dot, ".webmanifest") == 0) return "application/manifest+json; charset=utf-8";
	if (strcasecmp(dot, ".wasm") == 0) return "application/wasm";
	if (strcasecmp(dot, ".data") == 0) return "application/octet-stream";
	if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
	if (strcasecmp(dot, ".png") == 0) return "image/png";
	if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
	if (strcasecmp(dot, ".webp") == 0) return "image/webp";
	if (strcasecmp(dot, ".gif") == 0) return "image/gif";
	if (strcasecmp(dot, ".ico") == 0) return "image/x-icon";
	if (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".xml") == 0) return "text/plain; charset=utf-8";
	if (strcasecmp(dot, ".ttf") == 0) return "font/ttf";
	if (strcasecmp(dot, ".otf") == 0) return "font/otf";
	if (strcasecmp(dot, ".woff") == 0) return "font/woff";
	if (strcasecmp(dot, ".woff2") == 0) return "font/woff2";
	if (strcasecmp(dot, ".mp3") == 0) return "audio/mpeg";
	if (strcasecmp(dot, ".ogg") == 0) return "audio/ogg";
	if (strcasecmp(dot, ".wav") == 0) return "audio/wav";
	return "application/octet-stream";
}

static int is_rewritable_text(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot) return 0;
	return strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0 || strcasecmp(dot, ".js") == 0 ||
	       strcasecmp(dot, ".mjs") == 0;
}

static int is_immutable_asset(const char *rel_path) {
	if (!rel_path) return 0;
	if (strncmp(rel_path, "css/", 4) == 0 || strncmp(rel_path, "img/", 4) == 0 || strncmp(rel_path, "i18n/", 5) == 0 ||
	    strncmp(rel_path, "libs/", 5) == 0 || strncmp(rel_path, "textures/", 9) == 0 ||
	    strncmp(rel_path, "vendor/", 7) == 0) {
		return 1;
	}
	const char *dot = strrchr(rel_path, '.');
	if (!dot) return 0;
	return strcasecmp(dot, ".wasm") == 0 || strcasecmp(dot, ".data") == 0 || strcasecmp(dot, ".woff2") == 0 ||
	       strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".webp") == 0;
}

// ---- Bounded HTML/JS endpoint rewriter --------------------------------------------------------

static void format_rule_target(const roblox_krunk_state *st, const hw_roblox_krunk_rule *rule, char *out, size_t cap) {
	// Rev.IQ rules always lock to `https://js.rev.iq/<reviq_host>` (default `fracit.al`).
	if (strcmp(rule->name, "reviq_canonical") == 0) {
		snprintf(out, cap, "'https://js.rev.iq/%s'", st->reviq_host);
		return;
	}
	if (!rule->relay_suffix) {
		snprintf(out, cap, "https://js.rev.iq/%s", st->reviq_host);
		return;
	}
	// If wisp_url was explicitly overridden away from upstream default, honour it for the wisp rule.
	if (strcmp(rule->name, "wisp") == 0 && strcmp(st->wisp_url, RK_DEFAULT_WISP_URL) != 0) {
		snprintf(out, cap, "%s", st->wisp_url);
		return;
	}
	char base[RK_MAX_URL_LEN];
	snprintf(base, sizeof(base), "%s", st->relay_url);
	size_t blen = strlen(base);
	while (blen > 1 && base[blen - 1] == '/') {
		base[--blen] = '\0';
	}
	if (rule->is_ws) {
		if (strncmp(base, "https://", 8) == 0) {
			snprintf(out, cap, "wss://%s%s", base + 8, rule->relay_suffix);
			return;
		}
		if (strncmp(base, "http://", 7) == 0) {
			snprintf(out, cap, "ws://%s%s", base + 7, rule->relay_suffix);
			return;
		}
	}
	snprintf(out, cap, "%s%s", base, rule->relay_suffix);
}

static int rk_buf_append(uint8_t **buf, size_t *len, size_t *cap, const uint8_t *src, size_t slen) {
	if (slen == 0) return 0;
	if (slen > HW_ROBLOX_KRUNK_MAX_REWRITE_BODY - *len) return -1;
	size_t need = *len + slen;
	if (need > *cap) {
		size_t ncap = *cap * 2;
		if (ncap < need) ncap = need;
		if (ncap > HW_ROBLOX_KRUNK_MAX_REWRITE_BODY) ncap = HW_ROBLOX_KRUNK_MAX_REWRITE_BODY;
		uint8_t *nb = realloc(*buf, ncap);
		if (!nb) return -1;
		*buf = nb;
		*cap = ncap;
	}
	memcpy(*buf + *len, src, slen);
	*len = need;
	return 0;
}

// Rewrite upstream krunk.io / rev.iq URLs in `in` into a newly allocated buffer (capped at
// HW_ROBLOX_KRUNK_MAX_REWRITE_BODY). Returns 0 on success, -1 on overflow or allocation failure.
static int rewrite_text_body(const roblox_krunk_state *st, const uint8_t *in, size_t in_len, uint8_t **out_buf,
                             size_t *out_len, size_t *replacements_out) {
	char targets[RK_RULE_COUNT][RK_MAX_URL_LEN + 64];
	size_t target_lens[RK_RULE_COUNT];
	size_t prefix_lens[RK_RULE_COUNT];
	for (size_t i = 0; i < RK_RULE_COUNT; i++) {
		format_rule_target(st, &K_KRUNK_REWRITE_RULES[i], targets[i], sizeof(targets[i]));
		target_lens[i] = strlen(targets[i]);
		prefix_lens[i] = strlen(K_KRUNK_REWRITE_RULES[i].upstream_prefix);
	}

	size_t cap = in_len + 4096;
	if (cap > HW_ROBLOX_KRUNK_MAX_REWRITE_BODY) cap = HW_ROBLOX_KRUNK_MAX_REWRITE_BODY;
	uint8_t *buf = malloc(cap);
	if (!buf) return -1;

	size_t o = 0;
	size_t i = 0;
	size_t run_start = 0;
	size_t reps = 0;
	while (i < in_len) {
		int matched = -1;
		// Fast-path: upstream prefixes start with 'h' ("https://"), 'w' ("wss://"), or '\'' ("'https://").
		uint8_t c = in[i];
		if (c == 'h' || c == 'w' || c == '\'') {
			for (size_t r = 0; r < RK_RULE_COUNT; r++) {
				size_t plen = prefix_lens[r];
				if (i + plen <= in_len && memcmp(in + i, K_KRUNK_REWRITE_RULES[r].upstream_prefix, plen) == 0) {
					matched = (int)r;
					break;
				}
			}
		}

		if (matched >= 0) {
			if (i > run_start && rk_buf_append(&buf, &o, &cap, in + run_start, i - run_start) != 0) {
				free(buf);
				return -1;
			}
			if (rk_buf_append(&buf, &o, &cap, (const uint8_t *)targets[matched], target_lens[matched]) != 0) {
				free(buf);
				return -1;
			}
			i += prefix_lens[matched];
			run_start = i;
			reps++;
		} else {
			i++;
		}
	}

	if (in_len > run_start && rk_buf_append(&buf, &o, &cap, in + run_start, in_len - run_start) != 0) {
		free(buf);
		return -1;
	}

	*out_buf = buf;
	*out_len = o;
	if (replacements_out) *replacements_out = reps;
	return 0;
}

static int read_fd_bounded(int fd, size_t max_bytes, uint8_t **out_buf, size_t *out_len) {
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
	if (st.st_size < 0 || (uint64_t)st.st_size > max_bytes) return -2;
	size_t need = (size_t)st.st_size;
	uint8_t *buf = malloc(need ? need : 1);
	if (!buf) return -1;
	size_t got = 0;
	while (got < need) {
		ssize_t r = read(fd, buf + got, need - got);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			return -1;
		}
		if (r == 0) break;
		got += (size_t)r;
	}
	*out_buf = buf;
	*out_len = got;
	return 0;
}

// Serve a file strictly contained under `st->client_dir`.
// HTML/JS text files are rewritten in memory (hard-capped); binary files use sendfile (`resp->file_fd`).
// Returns 1 if served (200/304/502), 0 if not found, -1 if path rejected as unsafe.
static int serve_krunk_file(roblox_krunk_state *st, const char *rel_path, const hw_app_http_req *req,
                            hw_app_http_resp *resp, int is_html) {
	if (!st->client_dir[0] || !rel_path || !rel_path[0] || !req || !req->method) return 0;
	if (rel_path[0] == '/' || strstr(rel_path, "..") || strchr(rel_path, '\\')) return -1;
	if (contains_ci(rel_path, "%2e") || contains_ci(rel_path, "%2f") || contains_ci(rel_path, "%5c")) return -1;
	for (const char *p = rel_path; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20 || c == 0x7f) return -1;
	}

	char real_root[PATH_MAX];
	if (!hw_sys_realpath(st->client_dir, real_root, sizeof(real_root))) return 0;

	char candidate[PATH_MAX];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", real_root, rel_path);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) return -1;

	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) return 0;

	size_t rlen = strlen(real_root);
	const char *allowed_root = real_root;
	size_t alen = rlen;
	char real_assets_root[PATH_MAX];
	if (strncmp(real_file, real_root, rlen) != 0 || real_file[rlen] != '/') {
		int in_assets = 0;
		if (strncmp(rel_path, "assets/", 7) == 0) {
			char assets_link[PATH_MAX];
			int an = snprintf(assets_link, sizeof(assets_link), "%s/assets", real_root);
			if (an > 0 && (size_t)an < sizeof(assets_link) &&
			    hw_sys_realpath(assets_link, real_assets_root, sizeof(real_assets_root))) {
				size_t arlen = strlen(real_assets_root);
				if (strncmp(real_file, real_assets_root, arlen) == 0 && real_file[arlen] == '/') {
					allowed_root = real_assets_root;
					alen = arlen;
					in_assets = 1;
				}
			}
		}
		if (!in_assets) return -1;
	}

	const char *mime = mime_for_path(real_file);
	int rewrite_text = is_rewritable_text(real_file);
	int immutable = !is_html && is_immutable_asset(rel_path);
	const char *cache_hdr = immutable ? "Cache-Control: public, max-age=31536000, immutable"
	                                  : (is_html ? "Cache-Control: no-cache" : "Cache-Control: public, max-age=300");

	// Text responses (HTML/JS) go through the bounded endpoint rewriter; binary files use sendfile + sidecars.
	if (rewrite_text) {
		int fd = open(real_file, O_RDONLY | O_CLOEXEC);
		if (fd < 0) return 0;

		struct stat fst;
		if (fstat(fd, &fst) != 0 || !S_ISREG(fst.st_mode)) {
			close(fd);
			return 0;
		}

		char etag[96];
		snprintf(etag, sizeof(etag), "W/\"%llx-%llx-rw\"", (unsigned long long)fst.st_mtime,
		         (unsigned long long)fst.st_size);
		char etag_hdr[128];
		snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", etag);

		if (etag_matches(req_hdr(req, "If-None-Match"), etag)) {
			close(fd);
			rk_inc(&st->not_modified);
			resp->status = 304;
			add_security_headers(resp, is_html);
			add_hdr(resp, etag_hdr);
			add_hdr(resp, cache_hdr);
			return 1;
		}

		uint8_t *raw = NULL;
		size_t raw_len = 0;
		int rrc = read_fd_bounded(fd, HW_ROBLOX_KRUNK_MAX_REWRITE_BODY, &raw, &raw_len);
		if (rrc != 0) {
			close(fd);
			rk_inc(&st->errors);
			add_security_headers(resp, 0);
			hw_app_http_resp_set_json(resp, rrc == -2 ? 413 : 502,
			                          rrc == -2 ? "{\"ok\":false,\"error\":\"text asset exceeds rewrite cap\"}\n"
			                                    : "{\"ok\":false,\"error\":\"failed to read krunk text asset\"}\n");
			return 1;
		}

		uint8_t *rewritten = NULL;
		size_t rewritten_len = 0;
		size_t reps = 0;
		int wrc = rewrite_text_body(st, raw, raw_len, &rewritten, &rewritten_len, &reps);
		free(raw);
		if (wrc != 0) {
			close(fd);
			rk_inc(&st->errors);
			add_security_headers(resp, 0);
			hw_app_http_resp_set_json(resp, 502, "{\"ok\":false,\"error\":\"rewritten body exceeds size limit\"}\n");
			return 1;
		}

		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
		add_security_headers(resp, is_html);
		add_hdr(resp, etag_hdr);
		add_hdr(resp, cache_hdr);
		if (reps > 0) {
			char rwh[64];
			snprintf(rwh, sizeof(rwh), "X-Krunk-Rewritten: %zu", reps);
			add_hdr(resp, rwh);
			rk_inc(&st->rewritten_hits);
		} else {
			rk_inc(&st->static_hits);
		}
		if (strcmp(req->method, "HEAD") == 0) {
			resp->file_fd = fd;
			resp->file_size = (uint64_t)rewritten_len;
		} else {
			close(fd);
			(void)hw_app_http_resp_set_body(resp, rewritten, rewritten_len);
		}
		free(rewritten);
		return 1;
	}

	// Binary / non-JS/HTML static asset: zero-copy sendfile with optional precompressed `.br`/`.gz`.
	const char *serve_path = real_file;
	const char *chosen_enc = NULL;
	char sidecar_cand[PATH_MAX];
	char sidecar_real[PATH_MAX];
	const char *ae = req_hdr(req, "Accept-Encoding");
	static const struct {
		const char *enc;
		const char *ext;
	} sidecars[] = {
	    {"br", ".br"},
	    {"gzip", ".gz"},
	};
	for (size_t i = 0; i < sizeof(sidecars) / sizeof(sidecars[0]); i++) {
		if (!accept_encoding_has(ae, sidecars[i].enc)) continue;
		int sn = snprintf(sidecar_cand, sizeof(sidecar_cand), "%s%s", real_file, sidecars[i].ext);
		if (sn <= 0 || (size_t)sn >= sizeof(sidecar_cand)) continue;
		if (!hw_sys_realpath(sidecar_cand, sidecar_real, sizeof(sidecar_real))) continue;
		if (strncmp(sidecar_real, allowed_root, alen) != 0 || sidecar_real[alen] != '/') continue;
		struct stat sst;
		if (stat(sidecar_real, &sst) == 0 && S_ISREG(sst.st_mode)) {
			serve_path = sidecar_real;
			chosen_enc = sidecars[i].enc;
			break;
		}
	}

	int fd = open(serve_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;

	struct stat fst;
	if (fstat(fd, &fst) != 0 || !S_ISREG(fst.st_mode)) {
		close(fd);
		return 0;
	}

	char etag[96];
	if (chosen_enc) {
		snprintf(etag, sizeof(etag), "W/\"%llx-%llx-%s\"", (unsigned long long)fst.st_mtime,
		         (unsigned long long)fst.st_size, chosen_enc);
	} else {
		snprintf(etag, sizeof(etag), "W/\"%llx-%llx\"", (unsigned long long)fst.st_mtime,
		         (unsigned long long)fst.st_size);
	}
	char etag_hdr[128];
	snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", etag);

	if (etag_matches(req_hdr(req, "If-None-Match"), etag)) {
		close(fd);
		rk_inc(&st->not_modified);
		resp->status = 304;
		add_security_headers(resp, 0);
		add_hdr(resp, etag_hdr);
		add_hdr(resp, cache_hdr);
		add_hdr(resp, "Vary: Accept-Encoding");
		return 1;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
	add_security_headers(resp, 0);
	add_hdr(resp, etag_hdr);
	add_hdr(resp, cache_hdr);
	add_hdr(resp, "Vary: Accept-Encoding");
	if (chosen_enc) {
		char ce[64];
		snprintf(ce, sizeof(ce), "Content-Encoding: %s", chosen_enc);
		add_hdr(resp, ce);
	}
	rk_inc(&st->static_hits);
	resp->file_fd = fd;
	resp->file_size = (uint64_t)fst.st_size;
	return 1;
}

// ---- Bounded /reviq/* proxy locked to https://js.rev.iq/<reviq_host> --------------------------

typedef struct rk_proxy_acc {
	uint8_t *buf;
	size_t len;
	size_t cap;
	int overflow;
	char content_type[128];
} rk_proxy_acc;

static size_t rk_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	rk_proxy_acc *acc = ud;
	if (!acc) return 0;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		acc->overflow = 1;
		return 0;
	}
	size_t n = size * nmemb;
	if (n == 0) return 0;
	if (acc->len + n > HW_ROBLOX_KRUNK_MAX_REWRITE_BODY) {
		acc->overflow = 1;
		return 0;
	}
	if (acc->len + n > acc->cap) {
		size_t ncap = acc->cap ? acc->cap * 2 : 16384;
		while (ncap < acc->len + n) ncap *= 2;
		if (ncap > HW_ROBLOX_KRUNK_MAX_REWRITE_BODY) ncap = HW_ROBLOX_KRUNK_MAX_REWRITE_BODY;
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

static size_t rk_curl_header_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	rk_proxy_acc *acc = ud;
	size_t n = size * nmemb;
	if (!acc || n == 0) return n;
	size_t len = n;
	while (len > 0 && (ptr[len - 1] == '\r' || ptr[len - 1] == '\n')) len--;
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
	}
	return n;
}

static int proxy_reviq_request(roblox_krunk_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!rk_curl_ready()) {
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 503,
		                          "{\"ok\":false,\"error\":\"libcurl runtime unavailable for reviq proxy\"}\n");
		return 1;
	}

	char url[512];
	int un = snprintf(url, sizeof(url), "https://js.rev.iq/%s", st->reviq_host);
	if (un <= 0 || (size_t)un >= sizeof(url)) {
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"invalid reviq_host\"}\n");
		return 1;
	}

	rk_curl *easy = g_rk_curl.easy_init();
	if (!easy) {
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"failed to allocate curl handle\"}\n");
		return 1;
	}

	char origin_hdr[256];
	char referer_hdr[256];
	snprintf(origin_hdr, sizeof(origin_hdr), "Origin: https://%s", st->reviq_host);
	snprintf(referer_hdr, sizeof(referer_hdr), "Referer: https://%s/", st->reviq_host);

	rk_curl_slist *hdrs = NULL;
	hdrs = g_rk_curl.slist_append(hdrs, origin_hdr);
	hdrs = g_rk_curl.slist_append(hdrs, referer_hdr);

	rk_proxy_acc acc;
	memset(&acc, 0, sizeof(acc));

	g_rk_curl.easy_setopt(easy, RK_CURLOPT_URL, url);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_HTTPHEADER, hdrs);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_FOLLOWLOCATION, 0L);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_NOSIGNAL, 1L);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_TIMEOUT_MS, RK_REVIQ_TIMEOUT_MS);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_CONNECTTIMEOUT_MS, RK_REVIQ_TIMEOUT_MS / 2);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_SSL_VERIFYPEER, 1L);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_SSL_VERIFYHOST, 2L);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_WRITEFUNCTION, rk_curl_write_cb);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_WRITEDATA, &acc);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_HEADERFUNCTION, rk_curl_header_cb);
	g_rk_curl.easy_setopt(easy, RK_CURLOPT_HEADERDATA, &acc);
	if (strcmp(req->method, "HEAD") == 0) {
		g_rk_curl.easy_setopt(easy, RK_CURLOPT_NOBODY, 1L);
	}

	rk_inc(&st->reviq_proxied);
	int cres = g_rk_curl.easy_perform(easy);
	long up_status = 0;
	if (cres == RK_CURLE_OK) {
		(void)g_rk_curl.easy_getinfo(easy, RK_CURLINFO_RESPONSE_CODE, &up_status);
	}
	g_rk_curl.slist_free_all(hdrs);
	g_rk_curl.easy_cleanup(easy);

	if (acc.overflow) {
		free(acc.buf);
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 502, "{\"ok\":false,\"error\":\"reviq response exceeded 4 MiB cap\"}\n");
		return 1;
	}
	if (cres != RK_CURLE_OK) {
		free(acc.buf);
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		int code = (cres == RK_CURLE_OPERATION_TIMEDOUT) ? 504 : 502;
		hw_app_http_resp_set_json(resp, code, "{\"ok\":false,\"error\":\"reviq upstream request failed\"}\n");
		return 1;
	}

	int final_status = (up_status >= 100 && up_status <= 599) ? (int)up_status : 502;
	resp->status = final_status;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s",
	         acc.content_type[0] ? acc.content_type : "application/javascript; charset=utf-8");
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: public, max-age=300");
	char rvh[256];
	snprintf(rvh, sizeof(rvh), "X-Krunk-Reviq-Host: %s", st->reviq_host);
	add_hdr(resp, rvh);
	if (strcmp(req->method, "HEAD") != 0 && acc.buf && acc.len > 0) {
		(void)hw_app_http_resp_set_body(resp, acc.buf, acc.len);
	}
	free(acc.buf);
	return 1;
}

static int is_reviq_proxy_path(const roblox_krunk_state *st, const char *path) {
	if (strcmp(path, "/reviq") == 0 || strncmp(path, "/reviq/", 7) == 0) return 1;
	if (st->relay_url[0] == '/') {
		size_t rlen = strlen(st->relay_url);
		while (rlen > 1 && st->relay_url[rlen - 1] == '/') rlen--;
		if (strncmp(path, st->relay_url, rlen) == 0) {
			const char *rest = path + rlen;
			if (strcmp(rest, "/reviq") == 0 || strncmp(rest, "/reviq/", 7) == 0) return 1;
		}
	}
	return 0;
}

// ---- Config parsing ---------------------------------------------------------------------------

static void apply_kv(roblox_krunk_state *st, const char *k, const char *v) {
	if (!k || !v || !*k) return;
	if (strcmp(k, "client_dir") == 0) {
		if (*v) snprintf(st->client_dir, sizeof(st->client_dir), "%s", v);
	} else if (strcmp(k, "private_url") == 0) {
		if (valid_prefix(v)) {
			snprintf(st->private_url, sizeof(st->private_url), "%s", v);
			st->private_url_len = strlen(st->private_url);
		}
	} else if (strcmp(k, "play_url") == 0) {
		if (valid_url_or_path(v)) snprintf(st->play_url, sizeof(st->play_url), "%s", v);
	} else if (strcmp(k, "relay_url") == 0) {
		if (valid_url_or_path(v)) snprintf(st->relay_url, sizeof(st->relay_url), "%s", v);
	} else if (strcmp(k, "wisp_url") == 0) {
		if (valid_url_or_path(v)) snprintf(st->wisp_url, sizeof(st->wisp_url), "%s", v);
	} else if (strcmp(k, "reviq_host") == 0) {
		if (valid_host_str(v)) snprintf(st->reviq_host, sizeof(st->reviq_host), "%s", v);
	} else if (strcmp(k, "frontend_host") == 0) {
		if (valid_host_str(v)) snprintf(st->frontend_host, sizeof(st->frontend_host), "%s", v);
	} else if (strcmp(k, "enforce_host") == 0) {
		st->enforce_host = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "on") == 0) ? 1 : 0;
	}
}

static void load_env_overrides(roblox_krunk_state *st) {
	static const struct {
		const char *env;
		const char *key;
	} env_map[] = {
	    {"HW_ROBLOX_KRUNK_CLIENT_DIR", "client_dir"},       {"HW_ROBLOX_KRUNK_PRIVATE_URL", "private_url"},
	    {"HW_ROBLOX_KRUNK_PLAY_URL", "play_url"},           {"HW_ROBLOX_KRUNK_RELAY_URL", "relay_url"},
	    {"HW_ROBLOX_KRUNK_WISP_URL", "wisp_url"},           {"HW_ROBLOX_KRUNK_REVIQ_HOST", "reviq_host"},
	    {"HW_ROBLOX_KRUNK_FRONTEND_HOST", "frontend_host"}, {"HW_ROBLOX_KRUNK_ENFORCE_HOST", "enforce_host"},
	};
	for (size_t i = 0; i < sizeof(env_map) / sizeof(env_map[0]); i++) {
		const char *val = getenv(env_map[i].env);
		if (val && val[0]) apply_kv(st, env_map[i].key, val);
	}
}

static void parse_arg_string(roblox_krunk_state *st, const char *arg) {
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

// ---- JSON endpoints ---------------------------------------------------------------------------

static int client_dir_ready(const char *dir) {
	if (!dir || !dir[0]) return 0;
	char p[PATH_MAX];
	int n = snprintf(p, sizeof(p), "%s/index.html", dir);
	if (n <= 0 || (size_t)n >= sizeof(p)) return 0;
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int serve_config_json(const roblox_krunk_state *st, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");

	char esc_dir[512], esc_priv[256], esc_play[512], esc_relay[512], esc_wisp[512], esc_reviq[256];
	json_escape(st->client_dir, esc_dir, sizeof(esc_dir));
	json_escape(st->private_url, esc_priv, sizeof(esc_priv));
	json_escape(st->play_url, esc_play, sizeof(esc_play));
	json_escape(st->relay_url, esc_relay, sizeof(esc_relay));
	json_escape(st->wisp_url, esc_wisp, sizeof(esc_wisp));
	json_escape(st->reviq_host, esc_reviq, sizeof(esc_reviq));

	char buf[4096];
	int pos = snprintf(buf, sizeof(buf),
	                   "{\"ok\":true,\"app\":\"roblox_krunk\",\"clientDir\":\"%s\",\"privateUrl\":\"%s\","
	                   "\"playUrl\":\"%s\",\"relayUrl\":\"%s\",\"wispUrl\":\"%s\",\"reviqHost\":\"%s\","
	                   "\"reviqScriptUrl\":\"https://js.rev.iq/%s\","
	                   "\"features\":{\"sendfile\":true,\"etag\":true,\"precompressed\":true,\"urlRewrite\":true,"
	                   "\"clientReady\":%s},\"rewriteRules\":[",
	                   esc_dir, esc_priv, esc_play, esc_relay, esc_wisp, esc_reviq, esc_reviq,
	                   client_dir_ready(st->client_dir) ? "true" : "false");
	if (pos <= 0 || (size_t)pos >= sizeof(buf)) return -1;

	for (size_t i = 0; i < RK_RULE_COUNT; i++) {
		char target[RK_MAX_URL_LEN + 64];
		char esc_up[256], esc_tgt[512];
		format_rule_target(st, &K_KRUNK_REWRITE_RULES[i], target, sizeof(target));
		json_escape(K_KRUNK_REWRITE_RULES[i].upstream_prefix, esc_up, sizeof(esc_up));
		json_escape(target, esc_tgt, sizeof(esc_tgt));
		int n = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
		                 "%s{\"name\":\"%s\",\"upstream\":\"%s\",\"target\":\"%s\",\"ws\":%s}", i == 0 ? "" : ",",
		                 K_KRUNK_REWRITE_RULES[i].name, esc_up, esc_tgt,
		                 K_KRUNK_REWRITE_RULES[i].is_ws ? "true" : "false");
		if (n <= 0 || (size_t)(pos + n) >= sizeof(buf) - 4) return -1;
		pos += n;
	}
	int tail = snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}\n");
	if (tail <= 0 || (size_t)(pos + tail) >= sizeof(buf)) return -1;
	hw_app_http_resp_set_json(resp, 200, buf);
	return 1;
}

static int serve_health_json(const roblox_krunk_state *st, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	int64_t up = (int64_t)time(NULL) - st->started_sec;
	char json[512];
	snprintf(json, sizeof(json),
	         "{\"ok\":true,\"app\":\"roblox_krunk\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
	         "\"requests\":%llu,\"static_hits\":%llu,\"rewritten_hits\":%llu,\"not_modified\":%llu,"
	         "\"errors\":%llu,\"rules\":%zu,\"client_ready\":%s}\n",
	         (long long)(up > 0 ? up : 0), (unsigned long long)rk_load(&st->requests),
	         (unsigned long long)rk_load(&st->static_hits), (unsigned long long)rk_load(&st->rewritten_hits),
	         (unsigned long long)rk_load(&st->not_modified), (unsigned long long)rk_load(&st->errors), RK_RULE_COUNT,
	         client_dir_ready(st->client_dir) ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, json);
	return 1;
}

// ---- Root-level krunk client path matching ----------------------------------------------------

static int is_root_krunk_asset(const char *path) {
	if (!path || path[0] != '/') return 0;
	if (strcmp(path, "/client.js") == 0 || strcmp(path, "/client.wasm") == 0 || strcmp(path, "/client.data") == 0 ||
	    strcmp(path, "/sw.js") == 0) {
		return 1;
	}
#define RK_DIR(s) {s, sizeof(s) - 1}
	static const struct {
		const char *prefix;
		size_t len;
	} dirs[] = {
	    RK_DIR("/js/"),      RK_DIR("/css/"),    RK_DIR("/img/"),     RK_DIR("/i18n/"),   RK_DIR("/libs/"),
	    RK_DIR("/textures/"), RK_DIR("/windows/"), RK_DIR("/scares/"), RK_DIR("/strike/"), RK_DIR("/vendor/"),
	};
#undef RK_DIR
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		if (strncmp(path, dirs[i].prefix, dirs[i].len) == 0) return 1;
	}
	return 0;
}

static int has_file_extension(const char *rel) {
	const char *slash = strrchr(rel, '/');
	const char *base = slash ? slash + 1 : rel;
	const char *dot = strrchr(base, '.');
	return dot != NULL && dot != base && dot[1] != '\0';
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *roblox_krunk_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	roblox_krunk_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	snprintf(st->client_dir, sizeof(st->client_dir), "%s", RK_DEFAULT_CLIENT_DIR);
	snprintf(st->private_url, sizeof(st->private_url), "%s", RK_DEFAULT_PRIVATE_URL);
	st->private_url_len = strlen(st->private_url);
	snprintf(st->play_url, sizeof(st->play_url), "%s", RK_DEFAULT_PLAY_URL);
	snprintf(st->relay_url, sizeof(st->relay_url), "%s", RK_DEFAULT_RELAY_URL);
	snprintf(st->wisp_url, sizeof(st->wisp_url), "%s", RK_DEFAULT_WISP_URL);
	snprintf(st->reviq_host, sizeof(st->reviq_host), "%s", RK_DEFAULT_REVIQ_HOST);
	st->frontend_host[0] = '\0';
	st->enforce_host = 0;
	if (host && host->arg && host->arg[0]) {
		parse_arg_string(st, host->arg);
	}
	load_env_overrides(st);
	st->started_sec = (int64_t)time(NULL);
	return st;
}

static int roblox_krunk_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	roblox_krunk_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *path = req->path;

	int is_config = (strcmp(path, "/krunk/config") == 0 || (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                                                        strcmp(path + st->private_url_len, "/config") == 0));

	int is_health = (strcmp(path, "/krunk/health") == 0 || (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                                                        strcmp(path + st->private_url_len, "/health") == 0));

	int is_reviq = !is_config && !is_health && is_reviq_proxy_path(st, path);
	int under_prefix = !is_reviq &&
	                   (strcmp(path, st->private_url) == 0 ||
	                    (strncmp(path, st->private_url, st->private_url_len) == 0 && path[st->private_url_len] == '/'));
	int root_asset = !is_reviq && !under_prefix && !is_config && !is_health && is_root_krunk_asset(path);

	if (!is_config && !is_health && !is_reviq && !under_prefix && !root_asset) return 0;

	if (st->enforce_host && st->frontend_host[0] && !host_matches_frontend(req->host, st->frontend_host)) {
		rk_inc(&st->requests);
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"host does not match configured frontend\"}\n");
		return 1;
	}

	const char *origin = req_hdr(req, "Origin");
	if (origin && origin[0] &&
	    ((strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) || st->enforce_host) &&
	    !hw_rcc_same_origin(origin, req->host)) {
		rk_inc(&st->requests);
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"cross-origin request rejected\"}\n");
		return 1;
	}

	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		rk_inc(&st->requests);
		add_security_headers(resp, 0);
		resp->status = 405;
		return 1;
	}

	if (is_config) {
		rk_inc(&st->requests);
		return serve_config_json(st, resp);
	}

	if (is_health) {
		rk_inc(&st->requests);
		return serve_health_json(st, resp);
	}

	if (is_reviq) {
		rk_inc(&st->requests);
		return proxy_reviq_request(st, req, resp);
	}

	if (root_asset) {
		const char *rel = path + 1;
		int rc = serve_krunk_file(st, rel, req, resp, 0);
		if (rc == 1) {
			rk_inc(&st->requests);
			return 1;
		}
		if (rc < 0) {
			rk_inc(&st->requests);
			rk_inc(&st->errors);
			add_security_headers(resp, 0);
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid krunk asset path\"}\n");
			return 1;
		}
		return 0;
	}

	// Under `<private_url>` (default `/krunk`): serve file if present, else SPA fallback to `index.html`.
	rk_inc(&st->requests);
	const char *rel = path + st->private_url_len;
	while (*rel == '/') rel++;
	if (*rel == '\0' || strcmp(rel, "index.html") == 0) {
		int rc = serve_krunk_file(st, "index.html", req, resp, 1);
		if (rc == 1) return 1;
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"krunk client index.html unavailable\"}\n");
		return 1;
	}

	int rc = serve_krunk_file(st, rel, req, resp, 0);
	if (rc == 1) return 1;
	if (rc < 0) {
		rk_inc(&st->errors);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid krunk asset path\"}\n");
		return 1;
	}

	if (strcmp(rel, "assets/version.txt") == 0) {
		static const char K_FALLBACK_VERSION[] = "holywisp-local\n";
		resp->status = 200;
		static const char K_TXT_CT[] = "text/plain; charset=utf-8";
		memcpy(resp->content_type, K_TXT_CT, sizeof(K_TXT_CT));
		add_security_headers(resp, 0);
		add_hdr(resp, "Cache-Control: no-store");
		if (strcmp(req->method, "HEAD") != 0) {
			(void)hw_app_http_resp_set_body(resp, K_FALLBACK_VERSION, sizeof(K_FALLBACK_VERSION) - 1);
		}
		rk_inc(&st->static_hits);
		return 1;
	}

	// SPA fallback to index.html for non-asset deep links under `/krunk/*`.
	if (!has_file_extension(rel)) {
		int irc = serve_krunk_file(st, "index.html", req, resp, 1);
		if (irc == 1) return 1;
	}

	add_security_headers(resp, 0);
	hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"krunk asset not found\"}\n");
	return 1;
}

static void roblox_krunk_destroy(void *state) {
	free(state);
}

static const hw_app_module K_ROBLOX_KRUNK_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_krunk",
    .default_mounts = {NULL},
    .default_mount_count = 0,
    .init = roblox_krunk_init,
    .on_http = roblox_krunk_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = roblox_krunk_destroy,
};

const hw_app_module *hw_app_roblox_krunk_v1(void) {
	return &K_ROBLOX_KRUNK_MODULE;
}
