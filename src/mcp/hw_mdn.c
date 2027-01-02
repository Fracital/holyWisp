/*
 * src/mcp/hw_mdn.c - Pure C11 MDN Web Docs & Browser Compatibility Data client, disk cache,
 * MCP tool backend, and `holywisp mdn` CLI dispatcher.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_mdn.h"

#include "holywisp/buf.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define MDN_MAX_BODY_BYTES (4U * 1024U * 1024U)
#define MDN_USER_AGENT     "holywisp-mdn/1.0 (+https://github.com/Fracital/holyWisp)"
#define MDN_CACHE_MAGIC    "HWMDN1 "
#define MDN_MAX_ITEMS      48
#define MDN_MAX_INHERIT    16
#define MDN_MAX_EXAMPLES   6

// ---- Runtime dlopen(libcurl) ABI (zero compile-time third-party header dependency) -----------

typedef void mdn_curl;
typedef struct mdn_curl_slist mdn_curl_slist;
typedef size_t (*mdn_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	MDN_CURLE_OK = 0,
	MDN_CURLE_OPERATION_TIMEDOUT = 28,
	MDN_CURLOPT_WRITEDATA = 10001,
	MDN_CURLOPT_URL = 10002,
	MDN_CURLOPT_USERAGENT = 10018,
	MDN_CURLOPT_HTTPHEADER = 10023,
	MDN_CURLOPT_ACCEPT_ENCODING = 10102,
	MDN_CURLOPT_FOLLOWLOCATION = 52,
	MDN_CURLOPT_SSL_VERIFYPEER = 64,
	MDN_CURLOPT_MAXREDIRS = 68,
	MDN_CURLOPT_SSL_VERIFYHOST = 81,
	MDN_CURLOPT_NOSIGNAL = 99,
	MDN_CURLOPT_TIMEOUT_MS = 155,
	MDN_CURLOPT_CONNECTTIMEOUT_MS = 156,
	MDN_CURLOPT_WRITEFUNCTION = 20011,
	MDN_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct mdn_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	mdn_curl *(*easy_init)(void);
	void (*easy_cleanup)(mdn_curl *c);
	int (*easy_setopt)(mdn_curl *c, int opt, ...);
	int (*easy_perform)(mdn_curl *c);
	int (*easy_getinfo)(mdn_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	mdn_curl_slist *(*slist_append)(mdn_curl_slist *list, const char *str);
	void (*slist_free_all)(mdn_curl_slist *list);
} mdn_curl_api;

static mdn_curl_api g_mdn_curl;
static pthread_once_t g_mdn_curl_once = PTHREAD_ONCE_INIT;

static void mdn_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_mdn_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_mdn_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_mdn_curl.field, &p_, sizeof(g_mdn_curl.field)); \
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
	g_mdn_curl.handle = h;
	(void)g_mdn_curl.global_init(3L); // CURL_GLOBAL_DEFAULT
	g_mdn_curl.loaded = 1;
}

static int mdn_curl_ready(void) {
	pthread_once(&g_mdn_curl_once, mdn_curl_load_once);
	return g_mdn_curl.loaded == 1;
}

// ---- Small buffer & string helpers -----------------------------------------------------------

static void set_err(char *err, size_t cap, const char *msg) {
	if (!err || cap == 0) return;
	snprintf(err, cap, "%s", msg ? msg : "unknown error");
}

static int buf_append_str(hw_buf *b, const char *s) {
	if (!s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static const char MDN_HEX_LOWER[] = "0123456789abcdef";
static const char MDN_HEX_UPPER[] = "0123456789ABCDEF";

static const uint8_t MDN_LOCALE_LUT[256] = {
	['-'] = 1, ['_'] = 1,
	['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1,
	['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1,
	['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
	['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1,
	['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
	['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1,
	['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
	['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static const uint8_t MDN_URL_SAFE_LUT[256] = {
	['-'] = 1, ['.'] = 1, ['_'] = 1, ['~'] = 1,
	['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
	['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1,
	['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1,
	['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
	['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1,
	['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
	['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1,
	['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
	['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static int buf_append_json_str(hw_buf *b, const char *s) {
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p >= 0x20 && *p != '"' && *p != '\\') p++;
			if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
			if (!*p) break;
			unsigned char c = *p++;
			if (c == '"' || c == '\\') {
				char esc[2] = {'\\', (char)c};
				if (hw_buf_append(b, esc, 2) != 0) return -1;
			} else if (c == '\n') {
				if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			} else if (c == '\r') {
				if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			} else if (c == '\t') {
				if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			} else {
				char u[6] = {'\\', 'u', '0', '0', MDN_HEX_LOWER[(c >> 4) & 0x0f], MDN_HEX_LOWER[c & 0x0f]};
				if (hw_buf_append(b, u, 6) != 0) return -1;
			}
		}
	}
	return hw_buf_append_u8(b, '"');
}

static void sha256_hex(const void *data, size_t len, char out[65]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out[i * 2] = MDN_HEX_LOWER[(digest[i] >> 4) & 0x0f];
		out[i * 2 + 1] = MDN_HEX_LOWER[digest[i] & 0x0f];
	}
	out[64] = '\0';
}

static int is_valid_locale(const char *loc) {
	if (!loc || !*loc) return 0;
	size_t i = 0;
	for (; loc[i]; i++) {
		if (i >= 16 || !MDN_LOCALE_LUT[(unsigned char)loc[i]]) return 0;
	}
	return 1;
}

static int url_encode(const char *src, char *dst, size_t cap) {
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
		unsigned char c = *p;
		if (MDN_URL_SAFE_LUT[c]) {
			if (o + 1 >= cap) return -1;
			dst[o++] = (char)c;
		} else {
			if (o + 3 >= cap) return -1;
			dst[o++] = '%';
			dst[o++] = MDN_HEX_UPPER[(c >> 4) & 0x0f];
			dst[o++] = MDN_HEX_UPPER[c & 0x0f];
		}
	}
	if (o >= cap) return -1;
	dst[o] = '\0';
	return 0;
}

static int has_path_traversal(const char *s) {
	if (!s) return 1;
	if (strstr(s, "..") != NULL) return 1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p == '\\' || *p == 0x7f) return 1;
	}
	return 0;
}

// ---- Public options & URL builders -----------------------------------------------------------

void hw_mdn_opts_defaults(hw_mdn_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->ttl_s = HW_MDN_DEFAULT_TTL_S;
	opts->timeout_ms = HW_MDN_DEFAULT_TIMEOUT_MS;
}

int hw_mdn_build_search_url(const char *query, int limit, const char *locale, char *out, size_t cap) {
	if (!query || !*query || !out || cap == 0) return -1;
	const char *loc = (locale && *locale) ? locale : "en-US";
	if (!is_valid_locale(loc)) return -1;
	if (limit <= 0) limit = HW_MDN_DEFAULT_LIMIT;
	if (limit > HW_MDN_MAX_LIMIT) limit = HW_MDN_MAX_LIMIT;
	char enc[1024];
	if (url_encode(query, enc, sizeof(enc)) != 0) return -1;
	int n = snprintf(out, cap, "https://developer.mozilla.org/api/v1/search?locale=%s&q=%s&size=%d", loc, enc, limit);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_mdn_build_doc_url(const char *url_or_slug, const char *locale, char *out, size_t cap) {
	if (!url_or_slug || !*url_or_slug || !out || cap == 0) return -1;
	const char *loc = (locale && *locale) ? locale : "en-US";
	if (!is_valid_locale(loc)) return -1;

	const char *s = url_or_slug;
	while (*s == ' ' || *s == '\t') s++;
	if (!*s) return -1;

	// Strip optional MDN origin prefix, rejecting arbitrary external hosts.
	if (strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0) {
		const char *host = strstr(s, "://") + 3;
		if (strncmp(host, "developer.mozilla.org/", 22) != 0) return -1;
		s = host + 21; // starts at '/'
	}

	// Copy up to '?' or '#' or whitespace.
	char clean[1024];
	size_t clen = 0;
	while (s[clen] && s[clen] != '?' && s[clen] != '#' && s[clen] != ' ' && s[clen] != '\t' && s[clen] != '\r' &&
	       s[clen] != '\n') {
		if (clen + 1 >= sizeof(clean)) return -1;
		clean[clen] = s[clen];
		clen++;
	}
	clean[clen] = '\0';

	// Trim trailing slashes and optional /index.json suffix.
	while (clen > 0 && clean[clen - 1] == '/') clean[--clen] = '\0';
	if (clen >= 11 && strcmp(clean + clen - 11, "/index.json") == 0) {
		clen -= 11;
		clean[clen] = '\0';
	}
	if (clen == 0 || has_path_traversal(clean)) return -1;

	// Check if clean already starts with /<locale>/docs/ or /docs/ or <locale>/docs/.
	const char *p = clean;
	while (*p == '/') p++;
	if (!*p) return -1;

	char parsed_loc[32] = "";
	const char *slug = NULL;

	if (strncmp(p, "docs/", 5) == 0) {
		snprintf(parsed_loc, sizeof(parsed_loc), "%s", loc);
		slug = p + 5;
	} else {
		const char *slash = strchr(p, '/');
		if (slash && strncmp(slash, "/docs/", 6) == 0 && (size_t)(slash - p) < sizeof(parsed_loc)) {
			memcpy(parsed_loc, p, (size_t)(slash - p));
			parsed_loc[slash - p] = '\0';
			if (!is_valid_locale(parsed_loc)) return -1;
			slug = slash + 6;
		} else {
			snprintf(parsed_loc, sizeof(parsed_loc), "%s", loc);
			slug = p;
		}
	}

	if (!slug || !*slug || has_path_traversal(slug)) return -1;
	// Validate slug characters (no whitespace or control chars).
	for (const unsigned char *q = (const unsigned char *)slug; *q; q++) {
		if (*q <= 0x20 || *q == '"' || *q == '\'' || *q == '<' || *q == '>') return -1;
	}

	int n = snprintf(out, cap, "https://developer.mozilla.org/%s/docs/%s/index.json", parsed_loc, slug);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_mdn_build_interface_url(const char *api_name, const char *locale, char *out, size_t cap) {
	if (!api_name || !*api_name || !out || cap == 0) return -1;
	const char *s = api_name;
	while (*s == ' ' || *s == '\t') s++;
	if (!*s || has_path_traversal(s)) return -1;

	// Allow full MDN URL or Web/API/<Name> or bare interface name like "WebSocket".
	if (strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0 || strncmp(s, "/en-US/", 7) == 0 ||
	    strncmp(s, "Web/API/", 8) == 0 || strncmp(s, "/docs/", 6) == 0) {
		return hw_mdn_build_doc_url(s, locale, out, cap);
	}

	char slug[512];
	int n = snprintf(slug, sizeof(slug), "Web/API/%s", s);
	if (n <= 0 || (size_t)n >= sizeof(slug)) return -1;
	return hw_mdn_build_doc_url(slug, locale, out, cap);
}

static int is_bcd_root_category(const char *tok, size_t len) {
	static const char *const CATS[] = {
	    "api", "css",         "html",      "http",          "javascript", "mathml",
	    "svg", "webassembly", "webdriver", "webextensions", "manifests",
	};
	for (size_t i = 0; i < sizeof(CATS) / sizeof(CATS[0]); i++) {
		if (strlen(CATS[i]) == len && memcmp(CATS[i], tok, len) == 0) return 1;
	}
	return 0;
}

int hw_mdn_build_bcd_urls(const char *feature, char *norm_key, size_t norm_cap, char *primary_url, size_t primary_cap,
                          char *raw_url, size_t raw_cap, char *member_path, size_t member_cap) {
	if (!feature || !*feature) return -1;
	const char *s = feature;
	while (*s == ' ' || *s == '\t') s++;
	size_t slen = strlen(s);
	while (slen > 0 && (s[slen - 1] == ' ' || s[slen - 1] == '\t' || s[slen - 1] == '\r' || s[slen - 1] == '\n')) {
		slen--;
	}
	if (slen == 0 || slen >= 256) return -1;

	char clean[256];
	for (size_t i = 0; i < slen; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '/' || c == ':') {
			clean[i] = '.';
		} else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
		           c == '-') {
			clean[i] = (char)c;
		} else {
			return -1;
		}
	}
	clean[slen] = '\0';
	if (strstr(clean, "..") != NULL || clean[0] == '.' || clean[slen - 1] == '.') return -1;

	// Split into dot-separated segments (max 8).
	const char *segs[8];
	size_t seg_lens[8];
	size_t nseg = 0;
	const char *p = clean;
	while (*p && nseg < 8) {
		const char *dot = strchr(p, '.');
		segs[nseg] = p;
		seg_lens[nseg] = dot ? (size_t)(dot - p) : strlen(p);
		if (seg_lens[nseg] == 0) return -1;
		nseg++;
		if (!dot) break;
		p = dot + 1;
	}
	if (nseg == 0) return -1;

	// Normalize key: if first segment is not a BCD root category, default to "api.<feature>".
	char key_buf[300];
	int has_cat = is_bcd_root_category(segs[0], seg_lens[0]);
	if (has_cat) {
		snprintf(key_buf, sizeof(key_buf), "%s", clean);
	} else {
		snprintf(key_buf, sizeof(key_buf), "api.%s", clean);
	}
	if (norm_key && norm_cap > 0) {
		int n = snprintf(norm_key, norm_cap, "%s", key_buf);
		if (n <= 0 || (size_t)n >= norm_cap) return -1;
	}

	// Primary URL: MDN BCD per-feature JSON API (tiny per-feature payload, mirrors resolved).
	if (primary_url && primary_cap > 0) {
		int n = snprintf(primary_url, primary_cap, "https://bcd.developer.mozilla.org/bcd/api/v0/current/%s.json",
		                 key_buf);
		if (n <= 0 || (size_t)n >= primary_cap) return -1;
	}

	// Re-split normalized key for per-API / per-feature raw GitHub fallback (never data.json).
	const char *ksegs[8];
	size_t klens[8];
	size_t kn = 0;
	p = key_buf;
	while (*p && kn < 8) {
		const char *dot = strchr(p, '.');
		ksegs[kn] = p;
		klens[kn] = dot ? (size_t)(dot - p) : strlen(p);
		kn++;
		if (!dot) break;
		p = dot + 1;
	}

	if (raw_url && raw_cap > 0) {
		int n = -1;
		if (kn >= 2 && klens[0] == 3 && memcmp(ksegs[0], "api", 3) == 0) {
			// api/<Interface>.json for PascalCase interfaces, api/_globals/<fn>.json for lowercase globals.
			if (ksegs[1][0] >= 'a' && ksegs[1][0] <= 'z') {
				n = snprintf(raw_url, raw_cap,
				             "https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/_globals/%.*s.json",
				             (int)klens[1], ksegs[1]);
			} else {
				n = snprintf(raw_url, raw_cap,
				             "https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/%.*s.json",
				             (int)klens[1], ksegs[1]);
			}
		} else if (kn >= 3) {
			// Feature-level path: <cat>/<subcat>/<feature>.json (e.g. css/properties/grid.json,
			// javascript/builtins/Promise.json, html/elements/dialog.json).
			n = snprintf(raw_url, raw_cap,
			             "https://raw.githubusercontent.com/mdn/browser-compat-data/main/%.*s/%.*s/%.*s.json",
			             (int)klens[0], ksegs[0], (int)klens[1], ksegs[1], (int)klens[2], ksegs[2]);
		} else if (kn == 2) {
			n = snprintf(raw_url, raw_cap,
			             "https://raw.githubusercontent.com/mdn/browser-compat-data/main/%.*s/%.*s.json", (int)klens[0],
			             ksegs[0], (int)klens[1], ksegs[1]);
		} else {
			raw_url[0] = '\0';
			n = 1;
		}
		if (n < 0 || (size_t)n >= raw_cap) return -1;
	}

	// Member path inside the raw GitHub JSON (full dotted key, e.g. "api.Response.json").
	if (member_path && member_cap > 0) {
		int n = snprintf(member_path, member_cap, "%s", key_buf);
		if (n <= 0 || (size_t)n >= member_cap) return -1;
	}

	return 0;
}

// ---- Disk cache (SHA-256 safe keys, atomic write, TTL & corruption checks) -------------------

int hw_mdn_cache_key(const char *prefix, const char *key, char *out, size_t cap) {
	if (!prefix || !*prefix || !key || !*key || !out || cap == 0) return -1;
	for (const char *p = prefix; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return -1;
	}
	char hex[65];
	sha256_hex(key, strlen(key), hex);
	int n = snprintf(out, cap, "%s_%s.cache", prefix, hex);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_mdn_resolve_cache_dir(const hw_mdn_opts *opts, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	const char *dir = (opts && opts->cache_dir && *opts->cache_dir) ? opts->cache_dir
	                                                                : getenv("HOLYWISP_MDN_CACHE_DIR");
	if (dir && *dir) {
		int n = snprintf(out, cap, "%s", dir);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	int n = snprintf(out, cap, "%s/.cache/holywisp/mdn", (home && *home) ? home : "/tmp");
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int mkdir_p(const char *dir) {
	char tmp[PATH_MAX];
	int n = snprintf(tmp, sizeof(tmp), "%s", dir);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int is_safe_cache_filename(const char *filename) {
	if (!filename || !*filename) return 0;
	if (strstr(filename, "..") != NULL) return 0;
	for (const char *p = filename; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.')) {
			return 0;
		}
	}
	return 1;
}

int hw_mdn_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len, uint64_t now_s) {
	if (!cache_dir || !*cache_dir || !is_safe_cache_filename(filename) || (!data && len > 0)) return -1;
	if (len > MDN_MAX_BODY_BYTES) return -1;
	if (mkdir_p(cache_dir) != 0) return -1;

	char path[PATH_MAX];
	char tmp_path[PATH_MAX];
	int n1 = snprintf(path, sizeof(path), "%s/%s", cache_dir, filename);
	int n2 = snprintf(tmp_path, sizeof(tmp_path), "%s/.%s.tmp.%ld", cache_dir, filename, (long)getpid());
	if (n1 <= 0 || (size_t)n1 >= sizeof(path) || n2 <= 0 || (size_t)n2 >= sizeof(tmp_path)) return -1;

	char hex[65];
	sha256_hex(data ? data : "", len, hex);

	FILE *fp = fopen(tmp_path, "wb");
	if (!fp) return -1;
	if (fprintf(fp, "%s%llu %zu %s\n", MDN_CACHE_MAGIC, (unsigned long long)now_s, len, hex) < 0) {
		fclose(fp);
		unlink(tmp_path);
		return -1;
	}
	if (len > 0 && fwrite(data, 1, len, fp) != len) {
		fclose(fp);
		unlink(tmp_path);
		return -1;
	}
	if (fclose(fp) != 0) {
		unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, path) != 0) {
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

int hw_mdn_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out) {
	if (!cache_dir || !*cache_dir || !is_safe_cache_filename(filename) || !out) return -1;

	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/%s", cache_dir, filename);
	if (n <= 0 || (size_t)n >= sizeof(path)) return -1;

	FILE *fp = fopen(path, "rb");
	if (!fp) return 0;

	char hdr[256];
	if (!fgets(hdr, sizeof(hdr), fp)) {
		fclose(fp);
		return 0;
	}
	size_t hlen = strlen(hdr);
	if (hlen == 0 || hdr[hlen - 1] != '\n' || strncmp(hdr, MDN_CACHE_MAGIC, strlen(MDN_CACHE_MAGIC)) != 0) {
		fclose(fp);
		return 0;
	}

	unsigned long long ts = 0;
	size_t body_len = 0;
	char expected_hex[65];
	expected_hex[0] = '\0';
	if (sscanf(hdr + strlen(MDN_CACHE_MAGIC), "%llu %zu %64s", &ts, &body_len, expected_hex) != 3) {
		fclose(fp);
		return 0;
	}
	if (strlen(expected_hex) != 64 || body_len > MDN_MAX_BODY_BYTES) {
		fclose(fp);
		return 0;
	}

	// TTL check (UINT64_MAX disables expiry; 0 uses default TTL).
	uint64_t eff_ttl = (ttl_s == 0) ? HW_MDN_DEFAULT_TTL_S : ttl_s;
	if (eff_ttl != UINT64_MAX) {
		if (now_s < (uint64_t)ts || (now_s - (uint64_t)ts) > eff_ttl) {
			fclose(fp);
			return 0;
		}
	}

	char *body = malloc(body_len + 1);
	if (!body) {
		fclose(fp);
		return 0;
	}
	size_t got = (body_len > 0) ? fread(body, 1, body_len, fp) : 0;
	int extra = fgetc(fp);
	fclose(fp);

	// Detect truncation or trailing garbage.
	if (got != body_len || extra != EOF) {
		free(body);
		return 0;
	}
	body[body_len] = '\0';

	// Verify content integrity.
	char actual_hex[65];
	sha256_hex(body, body_len, actual_hex);
	if (strcmp(actual_hex, expected_hex) != 0) {
		free(body);
		return 0;
	}

	hw_buf_clear(out);
	if (hw_buf_append(out, body, body_len) != 0 || hw_buf_append_u8(out, 0) != 0) {
		free(body);
		return 0;
	}
	out->len--; // keep NUL terminator outside logical len
	free(body);
	return 1;
}

// ---- HTTP fetch via dlopen(libcurl) ----------------------------------------------------------

typedef struct mdn_fetch_ctx {
	hw_buf *body;
	int overflow;
} mdn_fetch_ctx;

static size_t mdn_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	mdn_fetch_ctx *ctx = (mdn_fetch_ctx *)userdata;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		ctx->overflow = 1;
		return 0;
	}
	size_t n = size * nmemb;
	if (ctx->body->len + n > MDN_MAX_BODY_BYTES) {
		ctx->overflow = 1;
		return 0;
	}
	if (hw_buf_append(ctx->body, ptr, n) != 0) {
		ctx->overflow = 1;
		return 0;
	}
	return n;
}

static int mdn_http_get(const char *url, long timeout_ms, long *http_status_out, hw_buf *out, char *err,
                        size_t err_cap) {
	if (http_status_out) *http_status_out = 0;
	if (!mdn_curl_ready()) {
		set_err(err, err_cap, "libcurl.so.4 could not be loaded via dlopen");
		return -1;
	}
	mdn_curl *c = g_mdn_curl.easy_init();
	if (!c) {
		set_err(err, err_cap, "curl_easy_init failed");
		return -1;
	}

	long tms = (timeout_ms > 0) ? timeout_ms : HW_MDN_DEFAULT_TIMEOUT_MS;
	long ctms = (tms < 8000L) ? tms : 8000L;
	hw_buf_clear(out);
	mdn_fetch_ctx ctx = {.body = out, .overflow = 0};

	mdn_curl_slist *hdrs = NULL;
	hdrs = g_mdn_curl.slist_append(hdrs, "Accept: application/json");

	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_URL, url);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_USERAGENT, MDN_USER_AGENT);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_HTTPHEADER, hdrs);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_ACCEPT_ENCODING, "");
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_FOLLOWLOCATION, 1L);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_MAXREDIRS, 5L);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_SSL_VERIFYPEER, 1L);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_SSL_VERIFYHOST, 2L);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_NOSIGNAL, 1L);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_TIMEOUT_MS, tms);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_CONNECTTIMEOUT_MS, ctms);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_WRITEFUNCTION, (mdn_curl_write_fn)mdn_write_cb);
	g_mdn_curl.easy_setopt(c, MDN_CURLOPT_WRITEDATA, &ctx);

	int rc = g_mdn_curl.easy_perform(c);
	long code = 0;
	if (rc == MDN_CURLE_OK) {
		(void)g_mdn_curl.easy_getinfo(c, MDN_CURLINFO_RESPONSE_CODE, &code);
	}
	if (hdrs) g_mdn_curl.slist_free_all(hdrs);
	g_mdn_curl.easy_cleanup(c);

	if (http_status_out) *http_status_out = code;

	if (ctx.overflow) {
		set_err(err, err_cap, "response exceeded 4 MiB safety limit");
		return -1;
	}
	if (rc != MDN_CURLE_OK) {
		if (rc == MDN_CURLE_OPERATION_TIMEDOUT) {
			snprintf(err, err_cap, "request timed out after %ld ms: %s", tms, url);
		} else {
			const char *se = g_mdn_curl.easy_strerror ? g_mdn_curl.easy_strerror(rc) : "curl error";
			snprintf(err, err_cap, "HTTP request failed (%s): %s", se, url);
		}
		return -1;
	}
	if (code == 404) {
		snprintf(err, err_cap, "HTTP 404 Not Found: %s", url);
		return -1;
	}
	if (code == 403) {
		snprintf(err, err_cap, "HTTP 403 Forbidden: %s", url);
		return -1;
	}
	if (code == 429) {
		snprintf(err, err_cap, "HTTP 429 Too Many Requests (rate limited): %s", url);
		return -1;
	}
	if (code >= 500) {
		snprintf(err, err_cap, "HTTP %ld upstream server error: %s", code, url);
		return -1;
	}
	if (code < 200 || code >= 300) {
		snprintf(err, err_cap, "HTTP %ld unexpected status: %s", code, url);
		return -1;
	}

	if (hw_buf_append_u8(out, 0) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	return 0;
}

static int mdn_fetch_cached(const hw_mdn_opts *opts, const char *prefix, const char *url, long *http_status_out,
                            hw_buf *out, char *err, size_t err_cap) {
	hw_mdn_opts def;
	if (!opts) {
		hw_mdn_opts_defaults(&def);
		opts = &def;
	}

	char cache_dir[PATH_MAX];
	char filename[HW_MDN_CACHE_KEY_LEN];
	int have_cache = (hw_mdn_resolve_cache_dir(opts, cache_dir, sizeof(cache_dir)) == 0 &&
	                  hw_mdn_cache_key(prefix, url, filename, sizeof(filename)) == 0);
	uint64_t now_s = (uint64_t)time(NULL);

	if (have_cache && !opts->no_cache) {
		int hit = hw_mdn_cache_read(cache_dir, filename, opts->ttl_s, now_s, out);
		if (hit == 1) {
			if (http_status_out) *http_status_out = 200;
			return 0;
		}
	}

	if (mdn_http_get(url, opts->timeout_ms, http_status_out, out, err, err_cap) != 0) {
		return -1;
	}

	if (have_cache && out->len > 0) {
		(void)hw_mdn_cache_write(cache_dir, filename, (const char *)hw_buf_head(out), hw_buf_avail(out), now_s);
	}
	return 0;
}

// ---- Minimal pure-C11 JSON navigator (zero dependencies) -------------------------------------

typedef struct jspan {
	const char *start;
	size_t len;
} jspan;

static const char *j_skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *j_skip_value(const char *p, int depth);

static const char *j_skip_string(const char *p) {
	if (!p || *p != '"') return NULL;
	p++;
	while (*p) {
		if (*p == '\\') {
			p++;
			if (!*p) return NULL;
			p++;
		} else if (*p == '"') {
			return p + 1;
		} else {
			p++;
		}
	}
	return NULL;
}

static const char *j_skip_value(const char *p, int depth) {
	if (!p || depth > 64) return NULL;
	p = j_skip_ws(p);
	if (!*p) return NULL;
	if (*p == '"') return j_skip_string(p);
	if (*p == '{') {
		p = j_skip_ws(p + 1);
		if (*p == '}') return p + 1;
		for (;;) {
			p = j_skip_ws(p);
			p = j_skip_string(p);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p != ':') return NULL;
			p = j_skip_value(p + 1, depth + 1);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == '}') return p + 1;
			return NULL;
		}
	}
	if (*p == '[') {
		p = j_skip_ws(p + 1);
		if (*p == ']') return p + 1;
		for (;;) {
			p = j_skip_value(p, depth + 1);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == ']') return p + 1;
			return NULL;
		}
	}
	if (strncmp(p, "true", 4) == 0) return p + 4;
	if (strncmp(p, "false", 5) == 0) return p + 5;
	if (strncmp(p, "null", 4) == 0) return p + 4;
	if (*p == '-' || (*p >= '0' && *p <= '9')) {
		if (*p == '-') p++;
		while (*p >= '0' && *p <= '9') p++;
		if (*p == '.') {
			p++;
			while (*p >= '0' && *p <= '9') p++;
		}
		if (*p == 'e' || *p == 'E') {
			p++;
			if (*p == '+' || *p == '-') p++;
			while (*p >= '0' && *p <= '9') p++;
		}
		return p;
	}
	return NULL;
}

static int j_unescape_str(const char *s, hw_buf *out) {
	static const int8_t hexv[256] = {
	    ['0'] = 0,  ['1'] = 1,  ['2'] = 2,  ['3'] = 3,  ['4'] = 4,  ['5'] = 5,  ['6'] = 6,  ['7'] = 7,
	    ['8'] = 8,  ['9'] = 9,  ['a'] = 10, ['b'] = 11, ['c'] = 12, ['d'] = 13, ['e'] = 14, ['f'] = 15,
	    ['A'] = 10, ['B'] = 11, ['C'] = 12, ['D'] = 13, ['E'] = 14, ['F'] = 15,
	};
	if (!s || *s != '"' || !out) return -1;
	hw_buf_clear(out);
	const char *p = s + 1;
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			if (!*p) return -1;
			switch (*p) {
			case '"':
			case '\\':
			case '/':
				if (hw_buf_append_u8(out, (uint8_t)*p) != 0) return -1;
				p++;
				break;
			case 'b':
				if (hw_buf_append_u8(out, '\b') != 0) return -1;
				p++;
				break;
			case 'f':
				if (hw_buf_append_u8(out, '\f') != 0) return -1;
				p++;
				break;
			case 'n':
				if (hw_buf_append_u8(out, '\n') != 0) return -1;
				p++;
				break;
			case 'r':
				if (hw_buf_append_u8(out, '\r') != 0) return -1;
				p++;
				break;
			case 't':
				if (hw_buf_append_u8(out, '\t') != 0) return -1;
				p++;
				break;
			case 'u': {
				unsigned cp = 0;
				p++;
				for (int i = 0; i < 4; i++) {
					unsigned char ch = (unsigned char)p[i];
					if (ch != '0' && hexv[ch] == 0) return -1;
					cp = (cp << 4) | (unsigned)hexv[ch];
				}
				p += 4;
				if (cp < 0x80) {
					if (hw_buf_append_u8(out, (uint8_t)cp) != 0) return -1;
				} else if (cp < 0x800) {
					uint8_t u2[2] = {(uint8_t)(0xC0 | (cp >> 6)), (uint8_t)(0x80 | (cp & 0x3F))};
					if (hw_buf_append(out, u2, 2) != 0) return -1;
				} else {
					uint8_t u3[3] = {(uint8_t)(0xE0 | (cp >> 12)), (uint8_t)(0x80 | ((cp >> 6) & 0x3F)),
					                 (uint8_t)(0x80 | (cp & 0x3F))};
					if (hw_buf_append(out, u3, 3) != 0) return -1;
				}
				break;
			}
			default:
				if (hw_buf_append_u8(out, (uint8_t)*p) != 0) return -1;
				p++;
				break;
			}
		} else {
			const char *run = p;
			while (*p && *p != '"' && *p != '\\') p++;
			if (hw_buf_append(out, run, (size_t)(p - run)) != 0) return -1;
		}
	}
	if (*p != '"') return -1;
	if (hw_buf_append_u8(out, 0) != 0) return -1;
	out->len--;
	return 0;
}

static int j_unescape_fixed(const char *s, char *dst, size_t cap) {
	if (!dst || cap == 0) return -1;
	dst[0] = '\0';
	hw_buf b;
	hw_buf_init(&b);
	if (j_unescape_str(s, &b) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	size_t n = hw_buf_avail(&b);
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(dst, hw_buf_head(&b), n);
	dst[n] = '\0';
	hw_buf_free(&b);
	return 0;
}

// Find direct member `key` in a JSON object starting at `obj` (pointing to '{').
static int j_obj_get(const char *obj, const char *key, jspan *out) {
	if (!obj || !key || !out) return 0;
	const char *p = j_skip_ws(obj);
	if (*p != '{') return 0;
	p = j_skip_ws(p + 1);
	if (*p == '}') return 0;
	size_t klen = strlen(key);
	for (;;) {
		p = j_skip_ws(p);
		if (*p != '"') return 0;
		const char *kend = j_skip_string(p);
		if (!kend) return 0;
		// Compare key (fast path when no backslash escapes).
		int match = 0;
		if ((size_t)(kend - p - 2) == klen && memcmp(p + 1, key, klen) == 0) {
			match = 1;
		} else if (memchr(p + 1, '\\', (size_t)(kend - p - 2)) != NULL) {
			char kbuf[128];
			if (j_unescape_fixed(p, kbuf, sizeof(kbuf)) == 0 && strcmp(kbuf, key) == 0) match = 1;
		}
		p = j_skip_ws(kend);
		if (*p != ':') return 0;
		const char *vstart = j_skip_ws(p + 1);
		const char *vend = j_skip_value(vstart, 0);
		if (!vend) return 0;
		if (match) {
			out->start = vstart;
			out->len = (size_t)(vend - vstart);
			return 1;
		}
		p = j_skip_ws(vend);
		if (*p == ',') {
			p++;
			continue;
		}
		return 0;
	}
}

static int j_obj_get_str(const char *obj, const char *key, char *dst, size_t cap) {
	jspan sp;
	if (!j_obj_get(obj, key, &sp) || *sp.start != '"') return 0;
	return j_unescape_fixed(sp.start, dst, cap) == 0;
}

static int j_obj_get_bool(const char *obj, const char *key, int *val) {
	jspan sp;
	if (!j_obj_get(obj, key, &sp)) return 0;
	if (sp.len == 4 && memcmp(sp.start, "true", 4) == 0) {
		*val = 1;
		return 1;
	}
	if (sp.len == 5 && memcmp(sp.start, "false", 5) == 0) {
		*val = 0;
		return 1;
	}
	return 0;
}

static int j_obj_get_double(const char *obj, const char *key, double *val) {
	jspan sp;
	if (!j_obj_get(obj, key, &sp)) return 0;
	if (*sp.start != '-' && (*sp.start < '0' || *sp.start > '9')) return 0;
	char tmp[64];
	size_t n = sp.len < sizeof(tmp) - 1 ? sp.len : sizeof(tmp) - 1;
	memcpy(tmp, sp.start, n);
	tmp[n] = '\0';
	*val = strtod(tmp, NULL);
	return 1;
}

// Iterate array elements: pass *cursor = arr + 1 initially (after '['). Returns 1 per element.
static int j_arr_next(const char **cursor, jspan *elem) {
	const char *p = j_skip_ws(*cursor);
	if (!p || *p == ']' || !*p) return 0;
	const char *vend = j_skip_value(p, 0);
	if (!vend) return 0;
	elem->start = p;
	elem->len = (size_t)(vend - p);
	p = j_skip_ws(vend);
	if (*p == ',') p++;
	*cursor = p;
	return 1;
}

// Iterate object members: pass *cursor = obj + 1 initially (after '{'). Returns 1 per entry.
static int j_obj_next(const char **cursor, char *key_out, size_t key_cap, jspan *val) {
	const char *p = j_skip_ws(*cursor);
	if (!p || *p == '}' || !*p) return 0;
	if (*p != '"') return 0;
	if (j_unescape_fixed(p, key_out, key_cap) != 0) return 0;
	p = j_skip_string(p);
	if (!p) return 0;
	p = j_skip_ws(p);
	if (*p != ':') return 0;
	const char *vstart = j_skip_ws(p + 1);
	const char *vend = j_skip_value(vstart, 0);
	if (!vend) return 0;
	val->start = vstart;
	val->len = (size_t)(vend - vstart);
	p = j_skip_ws(vend);
	if (*p == ',') p++;
	*cursor = p;
	return 1;
}

// ---- HTML text/list/code/SVG extractors ------------------------------------------------------

static void decode_html_entity(const char **pp, hw_buf *out) {
	const char *p = *pp;
	if (strncmp(p, "&amp;", 5) == 0) {
		(void)hw_buf_append_u8(out, '&');
		*pp = p + 5;
	} else if (strncmp(p, "&lt;", 4) == 0) {
		(void)hw_buf_append_u8(out, '<');
		*pp = p + 4;
	} else if (strncmp(p, "&gt;", 4) == 0) {
		(void)hw_buf_append_u8(out, '>');
		*pp = p + 4;
	} else if (strncmp(p, "&quot;", 6) == 0) {
		(void)hw_buf_append_u8(out, '"');
		*pp = p + 6;
	} else if (strncmp(p, "&#39;", 5) == 0) {
		(void)hw_buf_append_u8(out, '\'');
		*pp = p + 5;
	} else if (strncmp(p, "&apos;", 6) == 0) {
		(void)hw_buf_append_u8(out, '\'');
		*pp = p + 6;
	} else if (strncmp(p, "&nbsp;", 6) == 0) {
		(void)hw_buf_append_u8(out, ' ');
		*pp = p + 6;
	} else {
		(void)hw_buf_append_u8(out, (uint8_t)*p);
		*pp = p + 1;
	}
}

static void html_to_text(const char *html, size_t max_chars, hw_buf *out) {
	hw_buf_clear(out);
	if (!html) return;
	const char *p = html;
	int prev_space = 1;
	int newline_run = 0;

	while (*p && out->len < max_chars) {
		if (*p == '<') {
			// Skip entire <svg>, <script>, <style> blocks.
			if (strncmp(p, "<svg", 4) == 0) {
				const char *end = strstr(p, "</svg>");
				p = end ? end + 6 : p + 4;
				continue;
			}
			if (strncmp(p, "<script", 7) == 0) {
				const char *end = strstr(p, "</script>");
				p = end ? end + 9 : p + 7;
				continue;
			}
			if (strncmp(p, "<style", 6) == 0) {
				const char *end = strstr(p, "</style>");
				p = end ? end + 8 : p + 6;
				continue;
			}
			int is_break = (strncmp(p, "<br", 3) == 0 || strncmp(p, "</p>", 4) == 0 || strncmp(p, "</li>", 5) == 0 ||
			                strncmp(p, "</pre>", 6) == 0 || strncmp(p, "</dt>", 5) == 0 ||
			                strncmp(p, "</dd>", 5) == 0 || strncmp(p, "</div>", 6) == 0);
			const char *gt = strchr(p, '>');
			p = gt ? gt + 1 : p + 1;
			if (is_break && out->len > 0 && newline_run < 2) {
				(void)hw_buf_append_u8(out, '\n');
				prev_space = 1;
				newline_run++;
			}
			continue;
		}
		if (*p == '&') {
			decode_html_entity(&p, out);
			prev_space = 0;
			newline_run = 0;
			continue;
		}
		unsigned char c = (unsigned char)*p++;
		if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
			if (!prev_space) {
				(void)hw_buf_append_u8(out, ' ');
				prev_space = 1;
			}
		} else {
			(void)hw_buf_append_u8(out, c);
			prev_space = 0;
			newline_run = 0;
		}
	}
	// Trim trailing whitespace.
	while (out->len > 0 && (out->data[out->len - 1] == ' ' || out->data[out->len - 1] == '\n')) {
		out->len--;
	}
	if (hw_buf_append_u8(out, 0) == 0) out->len--;
}

typedef struct mdn_member_item {
	char name[160];
	char summary[320];
} mdn_member_item;

static void html_extract_dl_items(const char *html, mdn_member_item *items, size_t *count, size_t max_items) {
	if (!html || !items || !count) return;
	const char *p = html;
	hw_buf tmp;
	hw_buf_init(&tmp);
	while (*count < max_items) {
		const char *dt = strstr(p, "<dt");
		if (!dt) break;
		const char *dt_gt = strchr(dt, '>');
		if (!dt_gt) break;
		const char *dt_end = strstr(dt_gt + 1, "</dt>");
		if (!dt_end) break;

		size_t dt_len = (size_t)(dt_end - (dt_gt + 1));
		char *dt_slice = malloc(dt_len + 1);
		if (!dt_slice) break;
		memcpy(dt_slice, dt_gt + 1, dt_len);
		dt_slice[dt_len] = '\0';
		html_to_text(dt_slice, 150, &tmp);
		free(dt_slice);

		mdn_member_item *it = &items[*count];
		memset(it, 0, sizeof(*it));
		if (tmp.len > 0) {
			size_t cp = tmp.len < sizeof(it->name) - 1 ? tmp.len : sizeof(it->name) - 1;
			memcpy(it->name, hw_buf_head(&tmp), cp);
			it->name[cp] = '\0';
		}

		// Optional immediately following <dd>...</dd> before the next <dt>.
		const char *next_dt = strstr(dt_end + 5, "<dt");
		const char *dd = strstr(dt_end + 5, "<dd");
		if (dd && (!next_dt || dd < next_dt)) {
			const char *dd_gt = strchr(dd, '>');
			const char *dd_end = dd_gt ? strstr(dd_gt + 1, "</dd>") : NULL;
			if (dd_gt && dd_end) {
				size_t dd_len = (size_t)(dd_end - (dd_gt + 1));
				char *dd_slice = malloc(dd_len + 1);
				if (dd_slice) {
					memcpy(dd_slice, dd_gt + 1, dd_len);
					dd_slice[dd_len] = '\0';
					html_to_text(dd_slice, 300, &tmp);
					free(dd_slice);
					if (tmp.len > 0) {
						size_t cp = tmp.len < sizeof(it->summary) - 1 ? tmp.len : sizeof(it->summary) - 1;
						memcpy(it->summary, hw_buf_head(&tmp), cp);
						it->summary[cp] = '\0';
					}
				}
				p = dd_end + 5;
			} else {
				p = dt_end + 5;
			}
		} else {
			p = dt_end + 5;
		}

		if (it->name[0]) (*count)++;
	}
	hw_buf_free(&tmp);
}

static size_t html_extract_svg_inheritance(const char *html, char names[][64], size_t max_names) {
	if (!html || !names || max_names == 0) return 0;
	const char *svg = strstr(html, "<svg");
	if (!svg) return 0;
	const char *svg_end = strstr(svg, "</svg>");
	if (!svg_end) return 0;

	size_t count = 0;
	const char *p = svg;
	while (p < svg_end && count < max_names) {
		const char *t = strstr(p, "<text");
		if (!t || t >= svg_end) break;
		const char *gt = strchr(t, '>');
		if (!gt || gt >= svg_end) break;
		const char *te = strstr(gt + 1, "</text>");
		if (!te || te >= svg_end) break;

		const char *s = gt + 1;
		const char *e = te;
		while (s < e && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) s++;
		while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
		size_t len = (size_t)(e - s);
		if (len > 0) {
			if (len >= 64) len = 63;
			memcpy(names[count], s, len);
			names[count][len] = '\0';
			count++;
		}
		p = te + 7;
	}
	return count;
}

static void html_extract_pre_blocks(const char *html, char blocks[][1024], size_t *count, size_t max_blocks) {
	if (!html || !blocks || !count) return;
	const char *p = html;
	hw_buf tmp;
	hw_buf_init(&tmp);
	while (*count < max_blocks) {
		const char *pre = strstr(p, "<pre");
		if (!pre) break;
		const char *gt = strchr(pre, '>');
		if (!gt) break;
		const char *end = strstr(gt + 1, "</pre>");
		if (!end) break;

		// Preserve newlines inside <pre>, only strip inner <span>/<code> tags and decode entities.
		hw_buf_clear(&tmp);
		const char *q = gt + 1;
		while (q < end && tmp.len < 1000) {
			if (*q == '<') {
				const char *cg = strchr(q, '>');
				q = (cg && cg < end) ? cg + 1 : end;
				continue;
			}
			if (*q == '&') {
				decode_html_entity(&q, &tmp);
				continue;
			}
			const char *run = q;
			size_t rem = 1000u - tmp.len;
			while (q < end && (size_t)(q - run) < rem && *q != '<' && *q != '&') q++;
			if (q > run) (void)hw_buf_append(&tmp, run, (size_t)(q - run));
		}
		while (tmp.len > 0 &&
		       (tmp.data[tmp.len - 1] == '\n' || tmp.data[tmp.len - 1] == '\r' || tmp.data[tmp.len - 1] == ' ')) {
			tmp.len--;
		}
		if (tmp.len > 0) {
			size_t cp = tmp.len < 1023 ? tmp.len : 1023;
			memcpy(blocks[*count], hw_buf_head(&tmp), cp);
			blocks[*count][cp] = '\0';
			(*count)++;
		}
		p = end + 6;
	}
	hw_buf_free(&tmp);
}

// ---- Parsers for the 4 MDN tools -------------------------------------------------------------

int hw_mdn_parse_search_json(const char *json, int limit, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	jspan docs;
	if (!j_obj_get(json, "documents", &docs) || *docs.start != '[') {
		set_err(err, err_cap, "MDN search response missing 'documents' array");
		return -1;
	}
	if (limit <= 0) limit = HW_MDN_DEFAULT_LIMIT;
	if (limit > HW_MDN_MAX_LIMIT) limit = HW_MDN_MAX_LIMIT;

	hw_buf_clear(out);
	if (as_json) buf_append_str(out, "{\"results\":[");

	const char *cur = docs.start + 1;
	jspan el;
	int count = 0;
	while (count < limit && j_arr_next(&cur, &el)) {
		if (*el.start != '{') continue;
		char title[256] = "";
		char mdn_url[256] = "";
		char slug[256] = "";
		char summary[512] = "";
		double score = 0.0;
		(void)j_obj_get_str(el.start, "title", title, sizeof(title));
		(void)j_obj_get_str(el.start, "mdn_url", mdn_url, sizeof(mdn_url));
		(void)j_obj_get_str(el.start, "slug", slug, sizeof(slug));
		(void)j_obj_get_str(el.start, "summary", summary, sizeof(summary));
		(void)j_obj_get_double(el.start, "score", &score);

		char full_url[320];
		if (mdn_url[0] == '/') {
			snprintf(full_url, sizeof(full_url), "https://developer.mozilla.org%s", mdn_url);
		} else {
			snprintf(full_url, sizeof(full_url), "%s", mdn_url);
		}

		if (as_json) {
			if (count > 0) buf_append_str(out, ",");
			buf_append_str(out, "{\"title\":");
			buf_append_json_str(out, title);
			buf_append_str(out, ",\"url\":");
			buf_append_json_str(out, full_url);
			buf_append_str(out, ",\"slug\":");
			buf_append_json_str(out, slug);
			buf_append_str(out, ",\"summary\":");
			buf_append_json_str(out, summary);
			char sbuf[64];
			snprintf(sbuf, sizeof(sbuf), ",\"score\":%.2f}", score);
			buf_append_str(out, sbuf);
		} else {
			char line[1280];
			snprintf(line, sizeof(line), "%d. %s\n   %s\n   %s\n", count + 1, title, full_url, summary);
			buf_append_str(out, line);
		}
		count++;
	}

	if (as_json) {
		char tail[64];
		snprintf(tail, sizeof(tail), "],\"count\":%d}\n", count);
		buf_append_str(out, tail);
	} else if (count == 0) {
		buf_append_str(out, "No MDN results found.\n");
	}
	if (hw_buf_append_u8(out, 0) == 0) out->len--;
	return 0;
}

static void append_member_array_json(hw_buf *out, const mdn_member_item *items, size_t count) {
	buf_append_str(out, "[");
	for (size_t i = 0; i < count; i++) {
		if (i > 0) buf_append_str(out, ",");
		buf_append_str(out, "{\"name\":");
		buf_append_json_str(out, items[i].name);
		buf_append_str(out, ",\"summary\":");
		buf_append_json_str(out, items[i].summary);
		buf_append_str(out, "}");
	}
	buf_append_str(out, "]");
}

static void append_baseline_json_and_text(const char *doc_obj, int as_json, hw_buf *out) {
	jspan base;
	int has_base = j_obj_get(doc_obj, "baseline", &base) && *base.start == '{';
	char b_level[32] = "";
	char b_low[32] = "";
	jspan b_sup = {NULL, 0};
	int has_sup = 0;
	if (has_base) {
		(void)j_obj_get_str(base.start, "baseline", b_level, sizeof(b_level));
		(void)j_obj_get_str(base.start, "baseline_low_date", b_low, sizeof(b_low));
		has_sup = j_obj_get(base.start, "support", &b_sup) && *b_sup.start == '{';
	}

	if (as_json) {
		buf_append_str(out, ",\"compat\":{\"baseline\":");
		buf_append_json_str(out, b_level[0] ? b_level : "unknown");
		if (b_low[0]) {
			buf_append_str(out, ",\"baseline_low_date\":");
			buf_append_json_str(out, b_low);
		}
		buf_append_str(out, ",\"support\":{");
		if (has_sup) {
			const char *cur = b_sup.start + 1;
			char bname[64];
			jspan bval;
			int bi = 0;
			while (j_obj_next(&cur, bname, sizeof(bname), &bval)) {
				char ver[64] = "";
				if (*bval.start == '"') (void)j_unescape_fixed(bval.start, ver, sizeof(ver));
				if (bi > 0) buf_append_str(out, ",");
				buf_append_json_str(out, bname);
				buf_append_str(out, ":");
				buf_append_json_str(out, ver);
				bi++;
			}
		}
		buf_append_str(out, "}}");
	} else if (has_base) {
		char hdr[160];
		snprintf(hdr, sizeof(hdr), "\nBrowser compatibility (baseline: %s%s%s):\n", b_level[0] ? b_level : "unknown",
		         b_low[0] ? ", since " : "", b_low[0] ? b_low : "");
		buf_append_str(out, hdr);
		if (has_sup) {
			const char *cur = b_sup.start + 1;
			char bname[64];
			jspan bval;
			while (j_obj_next(&cur, bname, sizeof(bname), &bval)) {
				char ver[64] = "";
				if (*bval.start == '"') (void)j_unescape_fixed(bval.start, ver, sizeof(ver));
				char line[160];
				snprintf(line, sizeof(line), "  %-16s %s\n", bname, ver[0] ? ver : "n/a");
				buf_append_str(out, line);
			}
		}
	}
}

int hw_mdn_parse_doc_json(const char *json, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	jspan doc;
	if (!j_obj_get(json, "doc", &doc) || *doc.start != '{') {
		set_err(err, err_cap, "MDN doc response missing 'doc' object");
		return -1;
	}

	char title[256] = "";
	char mdn_url[256] = "";
	char summary[1024] = "";
	(void)j_obj_get_str(doc.start, "title", title, sizeof(title));
	(void)j_obj_get_str(doc.start, "mdn_url", mdn_url, sizeof(mdn_url));
	(void)j_obj_get_str(doc.start, "summary", summary, sizeof(summary));

	char full_url[320];
	if (mdn_url[0] == '/') {
		snprintf(full_url, sizeof(full_url), "https://developer.mozilla.org%s", mdn_url);
	} else {
		snprintf(full_url, sizeof(full_url), "%s", mdn_url);
	}

	hw_buf description;
	hw_buf syntax;
	hw_buf_init(&description);
	hw_buf_init(&syntax);

	mdn_member_item *methods = calloc(MDN_MAX_ITEMS, sizeof(*methods));
	mdn_member_item *props = calloc(MDN_MAX_ITEMS, sizeof(*props));
	char(*examples)[1024] = calloc(MDN_MAX_EXAMPLES, sizeof(*examples));
	size_t n_methods = 0, n_props = 0, n_examples = 0;

	if (!methods || !props || !examples) {
		free(methods);
		free(props);
		free(examples);
		hw_buf_free(&description);
		hw_buf_free(&syntax);
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	jspan body;
	if (j_obj_get(doc.start, "body", &body) && *body.start == '[') {
		const char *cur = body.start + 1;
		jspan sec;
		hw_buf content_html;
		hw_buf_init(&content_html);
		while (j_arr_next(&cur, &sec)) {
			if (*sec.start != '{') continue;
			char stype[64] = "";
			(void)j_obj_get_str(sec.start, "type", stype, sizeof(stype));
			jspan val;
			if (!j_obj_get(sec.start, "value", &val) || *val.start != '{') continue;
			if (strcmp(stype, "prose") != 0) continue;

			char sid[128] = "";
			(void)j_obj_get_str(val.start, "id", sid, sizeof(sid));
			jspan cspan;
			if (!j_obj_get(val.start, "content", &cspan) || *cspan.start != '"') continue;
			if (j_unescape_str(cspan.start, &content_html) != 0) continue;
			const char *html = (const char *)hw_buf_head(&content_html);

			if (!sid[0] && description.len == 0) {
				html_to_text(html, 2048, &description);
			} else if (strcmp(sid, "syntax") == 0) {
				html_to_text(html, 1536, &syntax);
			} else if (strcmp(sid, "instance_methods") == 0 || strcmp(sid, "static_methods") == 0 ||
			           strcmp(sid, "methods") == 0) {
				html_extract_dl_items(html, methods, &n_methods, MDN_MAX_ITEMS);
			} else if (strcmp(sid, "instance_properties") == 0 || strcmp(sid, "static_properties") == 0 ||
			           strcmp(sid, "properties") == 0) {
				html_extract_dl_items(html, props, &n_props, MDN_MAX_ITEMS);
			} else if (strcmp(sid, "examples") == 0 || strstr(sid, "example") != NULL) {
				html_extract_pre_blocks(html, examples, &n_examples, MDN_MAX_EXAMPLES);
			} else if (n_examples < 2 && strstr(html, "<pre") != NULL && strcmp(sid, "syntax") != 0) {
				html_extract_pre_blocks(html, examples, &n_examples, 2);
			}
		}
		hw_buf_free(&content_html);
	}

	hw_buf_clear(out);
	if (as_json) {
		buf_append_str(out, "{\"title\":");
		buf_append_json_str(out, title);
		buf_append_str(out, ",\"url\":");
		buf_append_json_str(out, full_url);
		buf_append_str(out, ",\"summary\":");
		buf_append_json_str(out, summary);
		buf_append_str(out, ",\"description\":");
		buf_append_json_str(out, description.len > 0 ? (const char *)hw_buf_head(&description) : summary);
		buf_append_str(out, ",\"syntax\":");
		buf_append_json_str(out, syntax.len > 0 ? (const char *)hw_buf_head(&syntax) : "");
		buf_append_str(out, ",\"properties\":");
		append_member_array_json(out, props, n_props);
		buf_append_str(out, ",\"methods\":");
		append_member_array_json(out, methods, n_methods);
		buf_append_str(out, ",\"examples\":[");
		for (size_t i = 0; i < n_examples; i++) {
			if (i > 0) buf_append_str(out, ",");
			buf_append_json_str(out, examples[i]);
		}
		buf_append_str(out, "]");
		append_baseline_json_and_text(doc.start, 1, out);
		buf_append_str(out, "}\n");
	} else {
		buf_append_str(out, title);
		buf_append_str(out, "\n");
		buf_append_str(out, full_url);
		buf_append_str(out, "\n\n");
		if (description.len > 0) {
			buf_append_str(out, (const char *)hw_buf_head(&description));
			buf_append_str(out, "\n");
		} else if (summary[0]) {
			buf_append_str(out, summary);
			buf_append_str(out, "\n");
		}
		if (syntax.len > 0) {
			buf_append_str(out, "\nSyntax:\n");
			buf_append_str(out, (const char *)hw_buf_head(&syntax));
			buf_append_str(out, "\n");
		}
		if (n_props > 0) {
			buf_append_str(out, "\nProperties:\n");
			for (size_t i = 0; i < n_props; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, props[i].name);
				if (props[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, props[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		if (n_methods > 0) {
			buf_append_str(out, "\nMethods:\n");
			for (size_t i = 0; i < n_methods; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, methods[i].name);
				if (methods[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, methods[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		if (n_examples > 0) {
			buf_append_str(out, "\nExamples:\n");
			for (size_t i = 0; i < n_examples; i++) {
				buf_append_str(out, "---\n");
				buf_append_str(out, examples[i]);
				buf_append_str(out, "\n");
			}
		}
		append_baseline_json_and_text(doc.start, 0, out);
	}

	free(methods);
	free(props);
	free(examples);
	hw_buf_free(&description);
	hw_buf_free(&syntax);
	if (hw_buf_append_u8(out, 0) == 0) out->len--;
	return 0;
}

static void format_support_entry(const char *val, char *out, size_t cap) {
	if (!val || !out || cap == 0) return;
	out[0] = '\0';
	const char *p = j_skip_ws(val);
	if (*p == '"') {
		(void)j_unescape_fixed(p, out, cap);
		return;
	}
	if (*p == '[') {
		// Take first statement in array (canonical current support in BCD).
		const char *cur = p + 1;
		jspan first;
		if (j_arr_next(&cur, &first)) {
			format_support_entry(first.start, out, cap);
		}
		return;
	}
	if (*p != '{') return;

	jspan va;
	char ver[64] = "unknown";
	if (j_obj_get(p, "version_added", &va)) {
		if (*va.start == '"') {
			(void)j_unescape_fixed(va.start, ver, sizeof(ver));
		} else if (va.len == 4 && memcmp(va.start, "true", 4) == 0) {
			snprintf(ver, sizeof(ver), "yes");
		} else if (va.len == 5 && memcmp(va.start, "false", 5) == 0) {
			snprintf(ver, sizeof(ver), "no");
		} else if (va.len == 4 && memcmp(va.start, "null", 4) == 0) {
			snprintf(ver, sizeof(ver), "unknown");
		}
	}
	int partial = 0;
	(void)j_obj_get_bool(p, "partial_implementation", &partial);
	char vr[32] = "";
	(void)j_obj_get_str(p, "version_removed", vr, sizeof(vr));
	char pref[32] = "";
	(void)j_obj_get_str(p, "prefix", pref, sizeof(pref));

	int n = snprintf(out, cap, "%s", ver);
	if (n > 0 && (size_t)n < cap && vr[0]) {
		n += snprintf(out + n, cap - (size_t)n, " (removed %s)", vr);
	}
	if (n > 0 && (size_t)n < cap && partial) {
		n += snprintf(out + n, cap - (size_t)n, " [partial]");
	}
	if (n > 0 && (size_t)n < cap && pref[0]) {
		(void)snprintf(out + n, cap - (size_t)n, " [prefix %s]", pref);
	}
}

int hw_mdn_parse_compat_json(const char *json, const char *query, const char *member_path, int as_json, hw_buf *out,
                             char *err, size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}

	jspan compat = {NULL, 0};
	jspan data_node;

	// Shape 1: bcd.developer.mozilla.org/bcd/api/v0/current/<query>.json -> { "data": { "__compat": ... } }
	if (j_obj_get(json, "data", &data_node) && *data_node.start == '{') {
		if (!j_obj_get(data_node.start, "__compat", &compat)) {
			// Some queries return { "data": { "<Name>": { "__compat": ... } } }.
			const char *cur = data_node.start + 1;
			char k[128];
			jspan v;
			while (j_obj_next(&cur, k, sizeof(k), &v)) {
				if (*v.start == '{' && j_obj_get(v.start, "__compat", &compat)) break;
			}
		}
	}

	// Shape 2: raw GitHub per-API / per-feature BCD JSON -> walk dotted member_path to __compat.
	if (!compat.start && member_path && *member_path) {
		const char *cur_obj = json;
		char path_copy[256];
		snprintf(path_copy, sizeof(path_copy), "%s", member_path);
		char *p = path_copy;
		while (*p) {
			char *dot = strchr(p, '.');
			if (dot) *dot = '\0';
			jspan next;
			if (!j_obj_get(cur_obj, p, &next) || *next.start != '{') {
				cur_obj = NULL;
				break;
			}
			cur_obj = next.start;
			if (!dot) break;
			p = dot + 1;
		}
		if (cur_obj) (void)j_obj_get(cur_obj, "__compat", &compat);
	}

	// Shape 3: MDN page index.json fallback -> { "doc": { "baseline": { "support": ... } } }
	if (!compat.start) {
		jspan doc;
		if (j_obj_get(json, "doc", &doc) && *doc.start == '{') {
			char title[256] = "";
			char mdn_url[256] = "";
			(void)j_obj_get_str(doc.start, "title", title, sizeof(title));
			(void)j_obj_get_str(doc.start, "mdn_url", mdn_url, sizeof(mdn_url));
			hw_buf_clear(out);
			if (as_json) {
				buf_append_str(out, "{\"query\":");
				buf_append_json_str(out, query ? query : title);
				buf_append_str(out, ",\"source\":\"mdn-page\",\"mdn_url\":");
				buf_append_json_str(out, mdn_url);
				append_baseline_json_and_text(doc.start, 1, out);
				buf_append_str(out, "}\n");
			} else {
				buf_append_str(out, "Compatibility for ");
				buf_append_str(out, query ? query : title);
				buf_append_str(out, " (from MDN page):\n");
				append_baseline_json_and_text(doc.start, 0, out);
			}
			if (hw_buf_append_u8(out, 0) == 0) out->len--;
			return 0;
		}
		set_err(err, err_cap, "no __compat data found for requested feature");
		return -1;
	}

	char raw_mdn_url[256] = "";
	char mdn_url[320] = "";
	char spec_url[320] = "";
	char src_file[160] = "";
	(void)j_obj_get_str(compat.start, "mdn_url", raw_mdn_url, sizeof(raw_mdn_url));
	(void)j_obj_get_str(compat.start, "spec_url", spec_url, sizeof(spec_url));
	(void)j_obj_get_str(compat.start, "source_file", src_file, sizeof(src_file));
	if (raw_mdn_url[0] == '/') {
		snprintf(mdn_url, sizeof(mdn_url), "https://developer.mozilla.org%s", raw_mdn_url);
	} else {
		snprintf(mdn_url, sizeof(mdn_url), "%s", raw_mdn_url);
	}

	int standard_track = 0, deprecated = 0, experimental = 0;
	jspan st;
	if (j_obj_get(compat.start, "status", &st) && *st.start == '{') {
		(void)j_obj_get_bool(st.start, "standard_track", &standard_track);
		(void)j_obj_get_bool(st.start, "deprecated", &deprecated);
		(void)j_obj_get_bool(st.start, "experimental", &experimental);
	}

	jspan sup;
	int has_sup = j_obj_get(compat.start, "support", &sup) && *sup.start == '{';

	hw_buf_clear(out);
	if (as_json) {
		buf_append_str(out, "{\"query\":");
		buf_append_json_str(out, query ? query : "");
		buf_append_str(out, ",\"mdn_url\":");
		buf_append_json_str(out, mdn_url);
		buf_append_str(out, ",\"spec_url\":");
		buf_append_json_str(out, spec_url);
		buf_append_str(out, ",\"source_file\":");
		buf_append_json_str(out, src_file);
		char stbuf[160];
		snprintf(stbuf, sizeof(stbuf), ",\"status\":{\"standard_track\":%s,\"deprecated\":%s,\"experimental\":%s}",
		         standard_track ? "true" : "false", deprecated ? "true" : "false", experimental ? "true" : "false");
		buf_append_str(out, stbuf);
		buf_append_str(out, ",\"support\":{");
		if (has_sup) {
			const char *cur = sup.start + 1;
			char bname[64];
			jspan bval;
			int bi = 0;
			while (j_obj_next(&cur, bname, sizeof(bname), &bval)) {
				char fmt[128];
				format_support_entry(bval.start, fmt, sizeof(fmt));
				if (bi > 0) buf_append_str(out, ",");
				buf_append_json_str(out, bname);
				buf_append_str(out, ":");
				buf_append_json_str(out, fmt);
				bi++;
			}
		}
		buf_append_str(out, "}}\n");
	} else {
		buf_append_str(out, "BCD Compatibility: ");
		buf_append_str(out, query ? query : "");
		buf_append_str(out, "\n");
		if (mdn_url[0]) {
			buf_append_str(out, "MDN:    ");
			buf_append_str(out, mdn_url);
			buf_append_str(out, "\n");
		}
		if (spec_url[0]) {
			buf_append_str(out, "Spec:   ");
			buf_append_str(out, spec_url);
			buf_append_str(out, "\n");
		}
		if (src_file[0]) {
			buf_append_str(out, "Source: ");
			buf_append_str(out, src_file);
			buf_append_str(out, "\n");
		}
		char stline[160];
		snprintf(stline, sizeof(stline), "Status: standard_track=%s deprecated=%s experimental=%s\n\nSupport:\n",
		         standard_track ? "yes" : "no", deprecated ? "yes" : "no", experimental ? "yes" : "no");
		buf_append_str(out, stline);
		if (has_sup) {
			const char *cur = sup.start + 1;
			char bname[64];
			jspan bval;
			while (j_obj_next(&cur, bname, sizeof(bname), &bval)) {
				char fmt[128];
				format_support_entry(bval.start, fmt, sizeof(fmt));
				char line[220];
				snprintf(line, sizeof(line), "  %-18s %s\n", bname, fmt[0] ? fmt : "unknown");
				buf_append_str(out, line);
			}
		}
	}

	if (hw_buf_append_u8(out, 0) == 0) out->len--;
	return 0;
}

int hw_mdn_parse_interface_json(const char *json, const char *api_name, int as_json, hw_buf *out, char *err,
                                size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	jspan doc;
	if (!j_obj_get(json, "doc", &doc) || *doc.start != '{') {
		set_err(err, err_cap, "MDN interface response missing 'doc' object");
		return -1;
	}

	char title[256] = "";
	char mdn_url[256] = "";
	char summary[1024] = "";
	(void)j_obj_get_str(doc.start, "title", title, sizeof(title));
	(void)j_obj_get_str(doc.start, "mdn_url", mdn_url, sizeof(mdn_url));
	(void)j_obj_get_str(doc.start, "summary", summary, sizeof(summary));

	char full_url[320];
	if (mdn_url[0] == '/') {
		snprintf(full_url, sizeof(full_url), "https://developer.mozilla.org%s", mdn_url);
	} else {
		snprintf(full_url, sizeof(full_url), "%s", mdn_url);
	}

	char inheritance[MDN_MAX_INHERIT][64];
	size_t n_inherit = 0;

	mdn_member_item *ctors = calloc(MDN_MAX_ITEMS, sizeof(*ctors));
	mdn_member_item *props = calloc(MDN_MAX_ITEMS, sizeof(*props));
	mdn_member_item *methods = calloc(MDN_MAX_ITEMS, sizeof(*methods));
	mdn_member_item *events = calloc(MDN_MAX_ITEMS, sizeof(*events));
	size_t n_ctors = 0, n_props = 0, n_methods = 0, n_events = 0;

	if (!ctors || !props || !methods || !events) {
		free(ctors);
		free(props);
		free(methods);
		free(events);
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	jspan body;
	if (j_obj_get(doc.start, "body", &body) && *body.start == '[') {
		const char *cur = body.start + 1;
		jspan sec;
		hw_buf content_html;
		hw_buf_init(&content_html);
		while (j_arr_next(&cur, &sec)) {
			if (*sec.start != '{') continue;
			char stype[64] = "";
			(void)j_obj_get_str(sec.start, "type", stype, sizeof(stype));
			jspan val;
			if (!j_obj_get(sec.start, "value", &val) || *val.start != '{') continue;
			if (strcmp(stype, "prose") != 0) continue;

			char sid[128] = "";
			(void)j_obj_get_str(val.start, "id", sid, sizeof(sid));
			jspan cspan;
			if (!j_obj_get(val.start, "content", &cspan) || *cspan.start != '"') continue;
			if (j_unescape_str(cspan.start, &content_html) != 0) continue;
			const char *html = (const char *)hw_buf_head(&content_html);

			if (!sid[0] && n_inherit == 0) {
				n_inherit = html_extract_svg_inheritance(html, inheritance, MDN_MAX_INHERIT);
			} else if (strcmp(sid, "constructor") == 0 || strcmp(sid, "constructors") == 0) {
				html_extract_dl_items(html, ctors, &n_ctors, MDN_MAX_ITEMS);
			} else if (strcmp(sid, "instance_properties") == 0 || strcmp(sid, "static_properties") == 0 ||
			           strcmp(sid, "properties") == 0) {
				html_extract_dl_items(html, props, &n_props, MDN_MAX_ITEMS);
			} else if (strcmp(sid, "instance_methods") == 0 || strcmp(sid, "static_methods") == 0 ||
			           strcmp(sid, "methods") == 0) {
				html_extract_dl_items(html, methods, &n_methods, MDN_MAX_ITEMS);
			} else if (strcmp(sid, "events") == 0) {
				html_extract_dl_items(html, events, &n_events, MDN_MAX_ITEMS);
			}
		}
		hw_buf_free(&content_html);
	}

	hw_buf_clear(out);
	if (as_json) {
		buf_append_str(out, "{\"interface\":");
		buf_append_json_str(out, title[0] ? title : (api_name ? api_name : ""));
		buf_append_str(out, ",\"url\":");
		buf_append_json_str(out, full_url);
		buf_append_str(out, ",\"summary\":");
		buf_append_json_str(out, summary);
		buf_append_str(out, ",\"inheritance\":[");
		for (size_t i = 0; i < n_inherit; i++) {
			if (i > 0) buf_append_str(out, ",");
			buf_append_json_str(out, inheritance[i]);
		}
		buf_append_str(out, "],\"constructors\":");
		append_member_array_json(out, ctors, n_ctors);
		buf_append_str(out, ",\"properties\":");
		append_member_array_json(out, props, n_props);
		buf_append_str(out, ",\"methods\":");
		append_member_array_json(out, methods, n_methods);
		buf_append_str(out, ",\"events\":");
		append_member_array_json(out, events, n_events);
		append_baseline_json_and_text(doc.start, 1, out);
		buf_append_str(out, "}\n");
	} else {
		buf_append_str(out, "Interface: ");
		buf_append_str(out, title[0] ? title : (api_name ? api_name : ""));
		buf_append_str(out, "\n");
		buf_append_str(out, full_url);
		buf_append_str(out, "\n\n");
		if (summary[0]) {
			buf_append_str(out, summary);
			buf_append_str(out, "\n");
		}
		if (n_inherit > 0) {
			buf_append_str(out, "\nInheritance: ");
			for (size_t i = 0; i < n_inherit; i++) {
				if (i > 0) buf_append_str(out, " -> ");
				buf_append_str(out, inheritance[i]);
			}
			buf_append_str(out, "\n");
		}
		if (n_ctors > 0) {
			buf_append_str(out, "\nConstructors:\n");
			for (size_t i = 0; i < n_ctors; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, ctors[i].name);
				if (ctors[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, ctors[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		if (n_props > 0) {
			buf_append_str(out, "\nProperties:\n");
			for (size_t i = 0; i < n_props; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, props[i].name);
				if (props[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, props[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		if (n_methods > 0) {
			buf_append_str(out, "\nMethods:\n");
			for (size_t i = 0; i < n_methods; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, methods[i].name);
				if (methods[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, methods[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		if (n_events > 0) {
			buf_append_str(out, "\nEvents:\n");
			for (size_t i = 0; i < n_events; i++) {
				buf_append_str(out, "  - ");
				buf_append_str(out, events[i].name);
				if (events[i].summary[0]) {
					buf_append_str(out, ": ");
					buf_append_str(out, events[i].summary);
				}
				buf_append_str(out, "\n");
			}
		}
		append_baseline_json_and_text(doc.start, 0, out);
	}

	free(ctors);
	free(props);
	free(methods);
	free(events);
	if (hw_buf_append_u8(out, 0) == 0) out->len--;
	return 0;
}

// ---- High-level network + cache + parse operations -------------------------------------------

int hw_mdn_search(const hw_mdn_opts *opts, const char *query, int limit, const char *locale, int as_json, hw_buf *out,
                  char *err, size_t err_cap) {
	char url[1536];
	if (hw_mdn_build_search_url(query, limit, locale, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "invalid search query or locale");
		return -1;
	}
	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	if (mdn_fetch_cached(opts, "search", url, &status, &raw, err, err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}
	int rc = hw_mdn_parse_search_json((const char *)hw_buf_head(&raw), limit, as_json, out, err, err_cap);
	hw_buf_free(&raw);
	return rc;
}

int hw_mdn_doc(const hw_mdn_opts *opts, const char *url_or_slug, const char *locale, int as_json, hw_buf *out,
               char *err, size_t err_cap) {
	char url[1536];
	if (hw_mdn_build_doc_url(url_or_slug, locale, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "invalid MDN URL or slug");
		return -1;
	}
	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	if (mdn_fetch_cached(opts, "doc", url, &status, &raw, err, err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}
	int rc = hw_mdn_parse_doc_json((const char *)hw_buf_head(&raw), as_json, out, err, err_cap);
	hw_buf_free(&raw);
	return rc;
}

int hw_mdn_compat(const hw_mdn_opts *opts, const char *feature, int as_json, hw_buf *out, char *err, size_t err_cap) {
	char norm_key[300];
	char primary_url[512];
	char raw_url[512];
	char member_path[300];
	if (hw_mdn_build_bcd_urls(feature, norm_key, sizeof(norm_key), primary_url, sizeof(primary_url), raw_url,
	                          sizeof(raw_url), member_path, sizeof(member_path)) != 0) {
		set_err(err, err_cap, "invalid BCD feature key");
		return -1;
	}

	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	char err1[256] = "";

	// 1. Primary: MDN BCD per-feature JSON API.
	if (mdn_fetch_cached(opts, "bcd", primary_url, &status, &raw, err1, sizeof(err1)) == 0) {
		int rc = hw_mdn_parse_compat_json((const char *)hw_buf_head(&raw), norm_key, member_path, as_json, out, err,
		                                  err_cap);
		hw_buf_free(&raw);
		return rc;
	}

	// 2. Fallback: raw GitHub per-API / per-feature JSON (never data.json).
	if (raw_url[0]) {
		char err2[256] = "";
		if (mdn_fetch_cached(opts, "bcdraw", raw_url, &status, &raw, err2, sizeof(err2)) == 0) {
			int rc = hw_mdn_parse_compat_json((const char *)hw_buf_head(&raw), norm_key, member_path, as_json, out, err,
			                                  err_cap);
			hw_buf_free(&raw);
			return rc;
		}
	}

	// 3. Fallback: MDN Web/API/<Interface>/index.json baseline table.
	if (strncmp(norm_key, "api.", 4) == 0) {
		char api_only[160];
		const char *ap = norm_key + 4;
		const char *dot = strchr(ap, '.');
		size_t alen = dot ? (size_t)(dot - ap) : strlen(ap);
		if (alen > 0 && alen < sizeof(api_only)) {
			memcpy(api_only, ap, alen);
			api_only[alen] = '\0';
			char doc_url[512];
			char err3[256] = "";
			if (hw_mdn_build_interface_url(api_only, "en-US", doc_url, sizeof(doc_url)) == 0 &&
			    mdn_fetch_cached(opts, "doc", doc_url, &status, &raw, err3, sizeof(err3)) == 0) {
				int rc = hw_mdn_parse_compat_json((const char *)hw_buf_head(&raw), norm_key, member_path, as_json, out,
				                                  err, err_cap);
				hw_buf_free(&raw);
				return rc;
			}
		}
	}

	hw_buf_free(&raw);
	set_err(err, err_cap, err1[0] ? err1 : "BCD feature not found");
	return -1;
}

int hw_mdn_interface(const hw_mdn_opts *opts, const char *api_name, const char *locale, int as_json, hw_buf *out,
                     char *err, size_t err_cap) {
	char url[1536];
	if (hw_mdn_build_interface_url(api_name, locale, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "invalid Web API interface name");
		return -1;
	}
	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	if (mdn_fetch_cached(opts, "doc", url, &status, &raw, err, err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}
	int rc = hw_mdn_parse_interface_json((const char *)hw_buf_head(&raw), api_name, as_json, out, err, err_cap);
	hw_buf_free(&raw);
	return rc;
}

// ---- CLI dispatcher: `holywisp mdn <search|doc|compat|interface> ...` ------------------------

static void mdn_print_usage(FILE *fp) {
	fprintf(fp, "Usage: holywisp mdn <command> <arg> [options]\n"
	            "\n"
	            "Commands:\n"
	            "  search <query>          Search MDN Web Docs\n"
	            "  doc <url-or-slug>       Fetch and summarize an MDN page\n"
	            "  compat <feature>        Lookup Browser Compatibility Data (BCD)\n"
	            "  interface <api>         Overview of a Web API interface\n"
	            "\n"
	            "Options:\n"
	            "  --json                  Machine-readable JSON output\n"
	            "  --no-cache              Bypass local disk cache for this request\n"
	            "  --cache-dir <dir>       Override cache directory (default ~/.cache/holywisp/mdn)\n"
	            "  --ttl <seconds>         Cache TTL in seconds (default 86400)\n"
	            "  --limit <n>             Max search results (default 10, max 50)\n"
	            "  --locale <loc>          MDN locale (default en-US)\n"
	            "  --timeout-ms <ms>       HTTP timeout in milliseconds (default 15000)\n");
}

int hw_mdn_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "mdn") != 0) return -1;
	if (argc < 3 || strcmp(argv[2], "-h") == 0 || strcmp(argv[2], "--help") == 0) {
		mdn_print_usage(stdout);
		return 0;
	}

	const char *cmd = argv[2];
	hw_mdn_opts opts;
	hw_mdn_opts_defaults(&opts);
	int as_json = 0;
	int limit = HW_MDN_DEFAULT_LIMIT;
	const char *locale = "en-US";
	const char *target = NULL;

	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (strcmp(argv[i], "--no-cache") == 0) {
			opts.no_cache = 1;
		} else if (strcmp(argv[i], "--cache-dir") == 0 && i + 1 < argc) {
			opts.cache_dir = argv[++i];
		} else if (strcmp(argv[i], "--ttl") == 0 && i + 1 < argc) {
			opts.ttl_s = (uint64_t)strtoull(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
			limit = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--locale") == 0 && i + 1 < argc) {
			locale = argv[++i];
		} else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
			opts.timeout_ms = strtol(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			mdn_print_usage(stdout);
			return 0;
		} else if (argv[i][0] != '-' && !target) {
			target = argv[i];
		}
	}

	if (!target || !*target) {
		fprintf(stderr, "holywisp mdn %s: missing required argument\n", cmd);
		mdn_print_usage(stderr);
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	char err[512] = "";
	int rc = -1;

	if (strcmp(cmd, "search") == 0) {
		rc = hw_mdn_search(&opts, target, limit, locale, as_json, &out, err, sizeof(err));
	} else if (strcmp(cmd, "doc") == 0) {
		rc = hw_mdn_doc(&opts, target, locale, as_json, &out, err, sizeof(err));
	} else if (strcmp(cmd, "compat") == 0) {
		rc = hw_mdn_compat(&opts, target, as_json, &out, err, sizeof(err));
	} else if (strcmp(cmd, "interface") == 0) {
		rc = hw_mdn_interface(&opts, target, locale, as_json, &out, err, sizeof(err));
	} else {
		fprintf(stderr, "holywisp mdn: unknown subcommand '%s'\n", cmd);
		mdn_print_usage(stderr);
		hw_buf_free(&out);
		return 1;
	}

	if (rc != 0) {
		if (as_json) {
			hw_buf ebuf;
			hw_buf_init(&ebuf);
			buf_append_str(&ebuf, "{\"ok\":false,\"error\":");
			buf_append_json_str(&ebuf, err);
			buf_append_str(&ebuf, "}\n");
			fwrite(hw_buf_head(&ebuf), 1, hw_buf_avail(&ebuf), stdout);
			hw_buf_free(&ebuf);
		} else {
			fprintf(stderr, "holywisp mdn %s: %s\n", cmd, err);
		}
		hw_buf_free(&out);
		return 1;
	}

	if (hw_buf_avail(&out) > 0) {
		fwrite(hw_buf_head(&out), 1, hw_buf_avail(&out), stdout);
	}
	hw_buf_free(&out);
	return 0;
}
