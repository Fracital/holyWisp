/*
 * src/mcp/hw_node_docs.c - Pure C11 version-aware Node.js documentation client,
 * SHA-256 keyed per-version disk cache, search indexer, API section extractor,
 * cross-version diff engine, MCP backend, and `holywisp node-docs` CLI dispatcher.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_node_docs.h"

#include "holywisp/buf.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <dirent.h>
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

#define ND_MAX_BODY_BYTES  (8U * 1024U * 1024U)
#define ND_USER_AGENT      "holywisp-node-docs/1.0 (+https://github.com/Fracital/holyWisp)"
#define ND_CACHE_MAGIC     "HWNODE1 "
#define ND_DIST_INDEX_URL  "https://nodejs.org/dist/index.json"
#define ND_MAX_RELEASES    2048
#define ND_MAX_HEADINGS    64
#define ND_MAX_CLASSES     64
#define ND_MAX_METHODS     320
#define ND_MAX_PROPS       160
#define ND_MAX_EVENTS      96
#define ND_MAX_SUBMODS     64
#define ND_MAX_TOC_PAGES   128
#define ND_MAX_SEARCH_HITS 128
#define ND_MAX_SEARCH_VERS 4
#define ND_MAX_CACHED_VERS 64

// ---- Runtime dlopen(libcurl) ABI (zero compile-time third-party header dependency) -----------

typedef void nd_curl;
typedef struct nd_curl_slist nd_curl_slist;
typedef size_t (*nd_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	ND_CURLE_OK = 0,
	ND_CURLE_OPERATION_TIMEDOUT = 28,
	ND_CURLOPT_WRITEDATA = 10001,
	ND_CURLOPT_URL = 10002,
	ND_CURLOPT_USERAGENT = 10018,
	ND_CURLOPT_HTTPHEADER = 10023,
	ND_CURLOPT_ACCEPT_ENCODING = 10102,
	ND_CURLOPT_FOLLOWLOCATION = 52,
	ND_CURLOPT_SSL_VERIFYPEER = 64,
	ND_CURLOPT_MAXREDIRS = 68,
	ND_CURLOPT_SSL_VERIFYHOST = 81,
	ND_CURLOPT_NOSIGNAL = 99,
	ND_CURLOPT_TIMEOUT_MS = 155,
	ND_CURLOPT_CONNECTTIMEOUT_MS = 156,
	ND_CURLOPT_WRITEFUNCTION = 20011,
	ND_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct nd_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	nd_curl *(*easy_init)(void);
	void (*easy_cleanup)(nd_curl *c);
	int (*easy_setopt)(nd_curl *c, int opt, ...);
	int (*easy_perform)(nd_curl *c);
	int (*easy_getinfo)(nd_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	nd_curl_slist *(*slist_append)(nd_curl_slist *list, const char *str);
	void (*slist_free_all)(nd_curl_slist *list);
} nd_curl_api;

static nd_curl_api g_nd_curl;
static pthread_once_t g_nd_curl_once = PTHREAD_ONCE_INIT;

static void nd_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_nd_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                    \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_nd_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_nd_curl.field, &p_, sizeof(g_nd_curl.field)); \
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
	g_nd_curl.handle = h;
	(void)g_nd_curl.global_init(3L);
	g_nd_curl.loaded = 1;
}

static int nd_curl_ready(void) {
	pthread_once(&g_nd_curl_once, nd_curl_load_once);
	return g_nd_curl.loaded == 1;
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

static const char ND_HEX_LOWER[] = "0123456789abcdef";

static const uint8_t ND_VER_LUT[256] = {
	['-'] = 1, ['.'] = 1,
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

static int buf_append_fmt_int(hw_buf *b, long long v) {
	char rev[24];
	size_t n = 0;
	uint64_t u;
	int neg = 0;
	if (v < 0) {
		neg = 1;
		u = (uint64_t)(-(v + 1)) + 1u;
	} else {
		u = (uint64_t)v;
	}
	do {
		rev[n++] = (char)('0' + (u % 10u));
		u /= 10u;
	} while (u > 0);
	char tmp[25];
	size_t o = 0;
	if (neg) tmp[o++] = '-';
	for (size_t i = 0; i < n; i++) tmp[o++] = rev[n - 1 - i];
	return hw_buf_append(b, tmp, o);
}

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
				char u[6] = {'\\', 'u', '0', '0', ND_HEX_LOWER[(c >> 4) & 0x0f], ND_HEX_LOWER[c & 0x0f]};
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
		out[i * 2] = ND_HEX_LOWER[(digest[i] >> 4) & 0x0f];
		out[i * 2 + 1] = ND_HEX_LOWER[digest[i] & 0x0f];
	}
	out[64] = '\0';
}

static int ascii_casecmp(const char *a, const char *b) {
	if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
	while (*a && *b) {
		int ca = tolower((unsigned char)*a++);
		int cb = tolower((unsigned char)*b++);
		if (ca != cb) return ca - cb;
	}
	return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int ascii_ncasecmp(const char *a, const char *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		unsigned char ca = (unsigned char)a[i];
		unsigned char cb = (unsigned char)b[i];
		int da = tolower(ca);
		int db = tolower(cb);
		if (da != db) return da - db;
		if (ca == '\0') return 0;
	}
	return 0;
}

static const char *ascii_strcasestr(const char *haystack, const char *needle) {
	if (!haystack || !needle) return NULL;
	size_t nlen = strlen(needle);
	if (nlen == 0) return haystack;
	int first = tolower((unsigned char)needle[0]);
	for (const char *p = haystack; *p; p++) {
		if (tolower((unsigned char)*p) == first && ascii_ncasecmp(p, needle, nlen) == 0) {
			return p;
		}
	}
	return NULL;
}

static int has_path_traversal(const char *s) {
	if (!s) return 1;
	if (strstr(s, "..") != NULL) return 1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p == '\\' || *p == 0x7f) return 1;
	}
	return 0;
}

static int is_safe_version_dir(const char *v) {
	if (!v || v[0] != 'v' || (unsigned)(v[1] - '0') > 9u) return 0;
	size_t i = 0;
	for (; v[i]; i++) {
		if (i >= 47 || !ND_VER_LUT[(unsigned char)v[i]]) return 0;
	}
	return i >= 3 && strstr(v, "..") == NULL;
}

// ---- Public options & path/URL builders ------------------------------------------------------

void hw_node_docs_opts_defaults(hw_node_docs_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->ttl_s = HW_NODE_DOCS_DEFAULT_TTL_S;
	opts->timeout_ms = HW_NODE_DOCS_DEFAULT_TIMEOUT_MS;
}

int hw_node_docs_normalize_path(const char *raw_path, char *out, size_t cap) {
	if (!raw_path || !*raw_path || !out || cap == 0) return -1;
	const char *s = raw_path;
	while (*s == ' ' || *s == '\t') s++;
	if (!*s) return -1;

	// Reject arbitrary external URLs; strip nodejs.org docs prefix if supplied.
	if (strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0) {
		const char *host = strstr(s, "://") + 3;
		if (strncmp(host, "nodejs.org/", 11) != 0) return -1;
		const char *after = host + 11;
		if (strncmp(after, "docs/", 5) == 0) {
			after += 5;
			const char *slash = strchr(after, '/');
			if (!slash || !slash[1]) return -1;
			s = slash + 1;
		} else if (strncmp(after, "api/", 4) == 0) {
			s = after;
		} else {
			return -1;
		}
	}

	while (*s == '/') s++;
	if (!*s) return -1;

	char clean[512];
	size_t clen = 0;
	while (s[clen] && s[clen] != '?' && s[clen] != '#' && s[clen] != ' ' && s[clen] != '\t' && s[clen] != '\r' &&
	       s[clen] != '\n') {
		if (clen + 1 >= sizeof(clean)) return -1;
		clean[clen] = s[clen];
		clen++;
	}
	clean[clen] = '\0';
	while (clen > 0 && clean[clen - 1] == '/') clean[--clen] = '\0';
	if (clen == 0 || has_path_traversal(clean)) return -1;

	for (const unsigned char *q = (const unsigned char *)clean; *q; q++) {
		if (!((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '/' ||
		      *q == '.' || *q == '_' || *q == '-')) {
			return -1;
		}
	}

	// Bare module name (e.g. "fs", "child_process") maps to "api/<name>.html".
	// Bare filename (e.g. "fs.html" or "fs.json") maps to "api/<file>".
	int n;
	if (strchr(clean, '/') == NULL) {
		if ((clen >= 5 && strcmp(clean + clen - 5, ".html") == 0) ||
		    (clen >= 5 && strcmp(clean + clen - 5, ".json") == 0)) {
			n = snprintf(out, cap, "api/%s", clean);
		} else {
			n = snprintf(out, cap, "api/%s.html", clean);
		}
	} else {
		n = snprintf(out, cap, "%s", clean);
	}
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_node_docs_normalize_module(const char *raw_module, char *out, size_t cap) {
	if (!raw_module || !*raw_module || !out || cap == 0) return -1;
	const char *s = raw_module;
	while (*s == ' ' || *s == '\t' || *s == '/') s++;
	if (strncmp(s, "node:", 5) == 0) s += 5;
	if (strncmp(s, "api/", 4) == 0) s += 4;
	if (!*s) return -1;

	char clean[128];
	size_t clen = 0;
	while (s[clen] && s[clen] != '?' && s[clen] != '#' && s[clen] != ' ' && s[clen] != '\t') {
		if (clen + 1 >= sizeof(clean)) return -1;
		clean[clen] = (char)tolower((unsigned char)s[clen]);
		clen++;
	}
	clean[clen] = '\0';

	if (clen >= 5 && (strcmp(clean + clen - 5, ".html") == 0 || strcmp(clean + clen - 5, ".json") == 0)) {
		clen -= 5;
		clean[clen] = '\0';
	}
	// Map subpath imports like fs/promises -> fs, stream/web -> webstreams.
	if (strcmp(clean, "fs/promises") == 0) {
		snprintf(clean, sizeof(clean), "fs");
		clen = 2;
	} else if (strcmp(clean, "stream/promises") == 0 || strcmp(clean, "stream/consumers") == 0) {
		snprintf(clean, sizeof(clean), "stream");
		clen = 6;
	} else if (strcmp(clean, "stream/web") == 0) {
		snprintf(clean, sizeof(clean), "webstreams");
		clen = 10;
	} else if (strcmp(clean, "timers/promises") == 0) {
		snprintf(clean, sizeof(clean), "timers");
		clen = 6;
	} else if (strcmp(clean, "dns/promises") == 0) {
		snprintf(clean, sizeof(clean), "dns");
		clen = 3;
	} else if (strcmp(clean, "readline/promises") == 0) {
		snprintf(clean, sizeof(clean), "readline");
		clen = 8;
	} else if (strcmp(clean, "assert/strict") == 0) {
		snprintf(clean, sizeof(clean), "assert");
		clen = 6;
	} else if (strcmp(clean, "path/posix") == 0 || strcmp(clean, "path/win32") == 0) {
		snprintf(clean, sizeof(clean), "path");
		clen = 4;
	} else if (strcmp(clean, "util/types") == 0) {
		snprintf(clean, sizeof(clean), "util");
		clen = 4;
	}

	if (clen == 0 || has_path_traversal(clean)) return -1;
	for (size_t i = 0; i < clen; i++) {
		unsigned char c = (unsigned char)clean[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
			return -1;
		}
	}

	int n = snprintf(out, cap, "%s", clean);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_node_docs_build_doc_url(const char *concrete_version, const char *norm_path, char *out, size_t cap) {
	if (!is_safe_version_dir(concrete_version) || !norm_path || !*norm_path || !out || cap == 0) return -1;
	if (has_path_traversal(norm_path)) return -1;
	int n = snprintf(out, cap, "https://nodejs.org/docs/%s/%s", concrete_version, norm_path);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_node_docs_build_api_json_url(const char *concrete_version, const char *module_name, char *out, size_t cap) {
	char mod[128];
	if (!is_safe_version_dir(concrete_version) || hw_node_docs_normalize_module(module_name, mod, sizeof(mod)) != 0) {
		return -1;
	}
	int n = snprintf(out, cap, "https://nodejs.org/docs/%s/api/%s.json", concrete_version, mod);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

// ---- Disk cache (SHA-256 safe keys, per-version dir, atomic write, TTL & integrity) ----------

int hw_node_docs_cache_key(const char *prefix, const char *key, char *out, size_t cap) {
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

int hw_node_docs_resolve_cache_dir(const hw_node_docs_opts *opts, const char *version, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	char root[PATH_MAX];
	const char *dir = (opts && opts->cache_dir && *opts->cache_dir) ? opts->cache_dir
	                                                                : getenv("HOLYWISP_NODE_DOCS_CACHE_DIR");
	int n;
	if (dir && *dir) {
		n = snprintf(root, sizeof(root), "%s", dir);
	} else {
		const char *home = getenv("HOME");
		n = snprintf(root, sizeof(root), "%s/.cache/holywisp/node-docs", (home && *home) ? home : "/tmp");
	}
	if (n <= 0 || (size_t)n >= sizeof(root)) return -1;

	if (version && *version) {
		if (!is_safe_version_dir(version)) return -1;
		int m = snprintf(out, cap, "%s/%s", root, version);
		return (m > 0 && (size_t)m < cap) ? 0 : -1;
	}
	int m = snprintf(out, cap, "%s", root);
	return (m > 0 && (size_t)m < cap) ? 0 : -1;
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

int hw_node_docs_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len,
                             uint64_t now_s) {
	if (!cache_dir || !*cache_dir || !is_safe_cache_filename(filename) || (!data && len > 0)) return -1;
	if (len > ND_MAX_BODY_BYTES) return -1;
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
	if (fprintf(fp, "%s%llu %zu %s\n", ND_CACHE_MAGIC, (unsigned long long)now_s, len, hex) < 0) {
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

int hw_node_docs_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out) {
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
	if (hlen == 0 || hdr[hlen - 1] != '\n' || strncmp(hdr, ND_CACHE_MAGIC, strlen(ND_CACHE_MAGIC)) != 0) {
		fclose(fp);
		return 0;
	}

	unsigned long long ts = 0;
	size_t body_len = 0;
	char expected_hex[65];
	expected_hex[0] = '\0';
	if (sscanf(hdr + strlen(ND_CACHE_MAGIC), "%llu %zu %64s", &ts, &body_len, expected_hex) != 3) {
		fclose(fp);
		return 0;
	}
	if (strlen(expected_hex) != 64 || body_len > ND_MAX_BODY_BYTES) {
		fclose(fp);
		return 0;
	}

	uint64_t eff_ttl = (ttl_s == 0) ? HW_NODE_DOCS_DEFAULT_TTL_S : ttl_s;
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

	if (got != body_len || extra != EOF) {
		free(body);
		return 0;
	}
	body[body_len] = '\0';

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

typedef struct nd_fetch_ctx {
	hw_buf *body;
	int overflow;
} nd_fetch_ctx;

static size_t nd_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	nd_fetch_ctx *ctx = (nd_fetch_ctx *)userdata;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		ctx->overflow = 1;
		return 0;
	}
	size_t n = size * nmemb;
	if (ctx->body->len + n > ND_MAX_BODY_BYTES) {
		ctx->overflow = 1;
		return 0;
	}
	if (hw_buf_append(ctx->body, ptr, n) != 0) {
		ctx->overflow = 1;
		return 0;
	}
	return n;
}

static int nd_http_get(const char *url, const char *accept_hdr, long timeout_ms, long *http_status_out, hw_buf *out,
                       char *err, size_t err_cap) {
	if (http_status_out) *http_status_out = 0;
	if (!nd_curl_ready()) {
		set_err(err, err_cap, "libcurl.so.4 could not be loaded via dlopen");
		return -1;
	}
	nd_curl *c = g_nd_curl.easy_init();
	if (!c) {
		set_err(err, err_cap, "curl_easy_init failed");
		return -1;
	}

	long tms = (timeout_ms > 0) ? timeout_ms : HW_NODE_DOCS_DEFAULT_TIMEOUT_MS;
	long ctms = (tms < 8000L) ? tms : 8000L;
	hw_buf_clear(out);
	nd_fetch_ctx ctx = {.body = out, .overflow = 0};

	nd_curl_slist *hdrs = NULL;
	if (accept_hdr && *accept_hdr) {
		hdrs = g_nd_curl.slist_append(hdrs, accept_hdr);
	}

	g_nd_curl.easy_setopt(c, ND_CURLOPT_URL, url);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_USERAGENT, ND_USER_AGENT);
	if (hdrs) g_nd_curl.easy_setopt(c, ND_CURLOPT_HTTPHEADER, hdrs);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_ACCEPT_ENCODING, "");
	g_nd_curl.easy_setopt(c, ND_CURLOPT_FOLLOWLOCATION, 1L);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_MAXREDIRS, 5L);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_SSL_VERIFYPEER, 1L);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_SSL_VERIFYHOST, 2L);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_NOSIGNAL, 1L);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_TIMEOUT_MS, tms);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_CONNECTTIMEOUT_MS, ctms);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_WRITEFUNCTION, (nd_curl_write_fn)nd_write_cb);
	g_nd_curl.easy_setopt(c, ND_CURLOPT_WRITEDATA, &ctx);

	int rc = g_nd_curl.easy_perform(c);
	long code = 0;
	if (rc == ND_CURLE_OK) {
		(void)g_nd_curl.easy_getinfo(c, ND_CURLINFO_RESPONSE_CODE, &code);
	}
	if (hdrs) g_nd_curl.slist_free_all(hdrs);
	g_nd_curl.easy_cleanup(c);

	if (http_status_out) *http_status_out = code;

	if (ctx.overflow) {
		set_err(err, err_cap, "response exceeded 8 MiB safety limit");
		return -1;
	}
	if (rc != ND_CURLE_OK) {
		if (rc == ND_CURLE_OPERATION_TIMEDOUT) {
			snprintf(err, err_cap, "request timed out after %ld ms: %s", tms, url);
		} else {
			const char *se = g_nd_curl.easy_strerror ? g_nd_curl.easy_strerror(rc) : "curl error";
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
		snprintf(err, err_cap, "HTTP 429 Too Many Requests: %s", url);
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

static int nd_fetch_cached(const hw_node_docs_opts *opts, const char *version_subdir, const char *prefix,
                           const char *url, const char *accept_hdr, uint64_t default_ttl_s, long *http_status_out,
                           int *was_cached_out, char *cache_file_out, size_t cache_file_cap, hw_buf *out, char *err,
                           size_t err_cap) {
	hw_node_docs_opts def;
	if (!opts) {
		hw_node_docs_opts_defaults(&def);
		opts = &def;
	}
	if (was_cached_out) *was_cached_out = 0;
	if (cache_file_out && cache_file_cap > 0) cache_file_out[0] = '\0';

	char cache_dir[PATH_MAX];
	char filename[HW_NODE_DOCS_CACHE_KEY_LEN];
	int have_cache = (hw_node_docs_resolve_cache_dir(opts, version_subdir, cache_dir, sizeof(cache_dir)) == 0 &&
	                  hw_node_docs_cache_key(prefix, url, filename, sizeof(filename)) == 0);
	uint64_t now_s = (uint64_t)time(NULL);
	uint64_t ttl = (opts->ttl_s > 0) ? opts->ttl_s : default_ttl_s;

	if (have_cache && cache_file_out && cache_file_cap > 0) {
		snprintf(cache_file_out, cache_file_cap, "%s", filename);
	}

	if (have_cache && !opts->no_cache) {
		int hit = hw_node_docs_cache_read(cache_dir, filename, ttl, now_s, out);
		if (hit == 1) {
			if (http_status_out) *http_status_out = 200;
			if (was_cached_out) *was_cached_out = 1;
			return 0;
		}
	}

	if (nd_http_get(url, accept_hdr, opts->timeout_ms, http_status_out, out, err, err_cap) != 0) {
		return -1;
	}

	if (have_cache && out->len > 0) {
		(void)hw_node_docs_cache_write(cache_dir, filename, (const char *)hw_buf_head(out), hw_buf_avail(out), now_s);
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
			if (*p != '"') return NULL;
			p = j_skip_string(p);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p != ':') return NULL;
			p = j_skip_value(p + 1, depth + 1);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p == ',') {
				p = j_skip_ws(p + 1);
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
				p = j_skip_ws(p + 1);
				continue;
			}
			if (*p == ']') return p + 1;
			return NULL;
		}
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

static int j_decode_str(const char *p, char *out, size_t cap) {
	if (!p || *p != '"' || !out || cap == 0) return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			if (!*p) break;
			char c = *p++;
			if (c == 'n') {
				if (o + 1 < cap) out[o++] = '\n';
			} else if (c == 'r') {
				if (o + 1 < cap) out[o++] = '\r';
			} else if (c == 't') {
				if (o + 1 < cap) out[o++] = '\t';
			} else if (c == 'u') {
				unsigned code = 0;
				int ok = 1;
				for (int i = 0; i < 4; i++) {
					if (!isxdigit((unsigned char)p[i])) {
						ok = 0;
						break;
					}
					char h = p[i];
					unsigned d = (h >= '0' && h <= '9')   ? (unsigned)(h - '0')
					             : (h >= 'a' && h <= 'f') ? (unsigned)(h - 'a' + 10)
					                                      : (unsigned)(h - 'A' + 10);
					code = (code << 4) | d;
				}
				if (ok) {
					p += 4;
					if (code < 0x80) {
						if (o + 1 < cap) out[o++] = (char)code;
					} else if (code < 0x800) {
						if (o + 2 < cap) {
							out[o++] = (char)(0xc0 | (code >> 6));
							out[o++] = (char)(0x80 | (code & 0x3f));
						}
					} else {
						if (o + 3 < cap) {
							out[o++] = (char)(0xe0 | (code >> 12));
							out[o++] = (char)(0x80 | ((code >> 6) & 0x3f));
							out[o++] = (char)(0x80 | (code & 0x3f));
						}
					}
				}
			} else {
				if (o + 1 < cap) out[o++] = c;
			}
		} else {
			if (o + 1 < cap) out[o++] = *p;
			p++;
		}
	}
	out[o] = '\0';
	return 0;
}

static int j_obj_find(const char *obj, const char *key, jspan *val) {
	if (!obj || !key || !val) return 0;
	const char *p = j_skip_ws(obj);
	if (*p != '{') return 0;
	p = j_skip_ws(p + 1);
	if (*p == '}') return 0;
	size_t klen = strlen(key);
	for (;;) {
		if (*p != '"') return 0;
		const char *kstart = p + 1;
		const char *kend = j_skip_string(p);
		if (!kend) return 0;
		size_t cur_klen = (size_t)((kend - 1) - kstart);
		p = j_skip_ws(kend);
		if (*p != ':') return 0;
		const char *vstart = j_skip_ws(p + 1);
		const char *vend = j_skip_value(vstart, 0);
		if (!vend) return 0;
		if (cur_klen == klen && memcmp(kstart, key, klen) == 0) {
			val->start = vstart;
			val->len = (size_t)(vend - vstart);
			return 1;
		}
		p = j_skip_ws(vend);
		if (*p == ',') {
			p = j_skip_ws(p + 1);
			continue;
		}
		return 0;
	}
}

static int j_obj_get_str(const char *obj, const char *key, char *out, size_t cap) {
	jspan v;
	if (!j_obj_find(obj, key, &v) || !v.start || v.start[0] != '"') return 0;
	return j_decode_str(v.start, out, cap) == 0;
}

static int j_obj_get_int(const char *obj, const char *key, int *out) {
	jspan v;
	if (!j_obj_find(obj, key, &v) || !v.start) return 0;
	if (v.start[0] != '-' && !isdigit((unsigned char)v.start[0])) return 0;
	*out = atoi(v.start);
	return 1;
}

static int j_obj_get_bool(const char *obj, const char *key, int *out) {
	jspan v;
	if (!j_obj_find(obj, key, &v) || !v.start) return 0;
	if (v.len == 4 && memcmp(v.start, "true", 4) == 0) {
		*out = 1;
		return 1;
	}
	if (v.len == 5 && memcmp(v.start, "false", 5) == 0) {
		*out = 0;
		return 1;
	}
	return 0;
}

static int j_arr_next(const char **cursor, jspan *elem) {
	if (!cursor || !*cursor || !elem) return 0;
	const char *p = j_skip_ws(*cursor);
	if (*p == '[') p = j_skip_ws(p + 1);
	if (*p == ',') p = j_skip_ws(p + 1);
	if (!*p || *p == ']') {
		*cursor = p;
		return 0;
	}
	const char *end = j_skip_value(p, 0);
	if (!end) return 0;
	elem->start = p;
	elem->len = (size_t)(end - p);
	*cursor = end;
	return 1;
}

// ---- HTML text and heading extractor ---------------------------------------------------------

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
	} else if (strncmp(p, "&#39;", 5) == 0 || strncmp(p, "&apos;", 6) == 0) {
		(void)hw_buf_append_u8(out, '\'');
		*pp = p + (p[1] == '#' ? 5 : 6);
	} else if (strncmp(p, "&nbsp;", 6) == 0) {
		(void)hw_buf_append_u8(out, ' ');
		*pp = p + 6;
	} else if (p[1] == '#') {
		const char *semi = strchr(p + 2, ';');
		if (semi && semi - p <= 10) {
			unsigned long val = 0;
			if (p[2] == 'x' || p[2] == 'X') {
				val = strtoul(p + 3, NULL, 16);
			} else {
				val = strtoul(p + 2, NULL, 10);
			}
			if (val >= 0x20 && val < 0x7f) {
				(void)hw_buf_append_u8(out, (uint8_t)val);
			} else if (val == 0xa0) {
				(void)hw_buf_append_u8(out, ' ');
			}
			*pp = semi + 1;
		} else {
			(void)hw_buf_append_u8(out, '&');
			*pp = p + 1;
		}
	} else {
		(void)hw_buf_append_u8(out, '&');
		*pp = p + 1;
	}
}

static void strip_html_fragment(const char *html, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!html || !*html) return;
	hw_buf b;
	hw_buf_init(&b);
	int in_tag = 0;
	int prev_ws = 1;
	for (const char *p = html; *p && b.len + 2 < cap;) {
		if (*p == '<') {
			in_tag = 1;
			if (!prev_ws && (ascii_ncasecmp(p, "<br", 3) == 0 || ascii_ncasecmp(p, "</p", 3) == 0 ||
			                 ascii_ncasecmp(p, "</li", 4) == 0 || ascii_ncasecmp(p, "</div", 5) == 0)) {
				(void)hw_buf_append_u8(&b, ' ');
				prev_ws = 1;
			}
			p++;
			continue;
		}
		if (in_tag) {
			if (*p == '>') in_tag = 0;
			p++;
			continue;
		}
		if (*p == '&') {
			size_t before = b.len;
			decode_html_entity(&p, &b);
			if (b.len > before) {
				char last = (char)b.data[b.len - 1];
				prev_ws = (last == ' ' || last == '\n' || last == '\t');
			}
			continue;
		}
		if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
			if (!prev_ws) {
				(void)hw_buf_append_u8(&b, ' ');
				prev_ws = 1;
			}
			p++;
			continue;
		}
		const char *run = p;
		size_t rem = cap - b.len - 1;
		while (*p && (size_t)(p - run) < rem && *p != '<' && *p != '&' && *p != ' ' && *p != '\t' && *p != '\r' &&
		       *p != '\n') {
			p++;
		}
		if (p > run) {
			(void)hw_buf_append(&b, run, (size_t)(p - run));
			prev_ws = 0;
		}
	}
	size_t n = hw_buf_avail(&b);
	if (n >= cap) n = cap - 1;
	while (n > 0 && b.data[n - 1] == ' ') n--;
	if (n > 0) memcpy(out, hw_buf_head(&b), n);
	out[n] = '\0';
	hw_buf_free(&b);
}

static size_t extract_html_headings(const char *html, char headings[][160], size_t max_headings) {
	size_t count = 0;
	if (!html || max_headings == 0) return 0;
	// Prefer starting inside <div id="apicontent"> if present to skip sidebar nav headings.
	const char *start = strstr(html, "id=\"apicontent\"");
	const char *p = start ? start : html;
	while (*p && count < max_headings) {
		const char *lt = strchr(p, '<');
		if (!lt) break;
		if ((lt[1] == 'h' || lt[1] == 'H') && lt[2] >= '1' && lt[2] <= '4' &&
		    (lt[3] == '>' || lt[3] == ' ' || lt[3] == '\t' || lt[3] == '\n')) {
			char level = lt[2];
			const char *gt = strchr(lt, '>');
			if (!gt) break;
			char close_tag[6];
			snprintf(close_tag, sizeof(close_tag), "</h%c>", level);
			const char *end = ascii_strcasestr(gt + 1, close_tag);
			if (!end) {
				p = gt + 1;
				continue;
			}
			size_t slen = (size_t)(end - (gt + 1));
			char raw[512];
			if (slen >= sizeof(raw)) slen = sizeof(raw) - 1;
			memcpy(raw, gt + 1, slen);
			raw[slen] = '\0';
			char clean[160];
			strip_html_fragment(raw, clean, sizeof(clean));
			// Trim trailing "#" anchor marker used in Node.js docs headings.
			size_t clen = strlen(clean);
			while (clen > 0 && (clean[clen - 1] == '#' || clean[clen - 1] == ' ')) {
				clean[--clen] = '\0';
			}
			if (clen > 0) {
				snprintf(headings[count], 160, "%s", clean);
				count++;
			}
			p = end + 5;
		} else {
			p = lt + 1;
		}
	}
	return count;
}

int hw_node_docs_extract_html_text(const char *html, char *title_out, size_t title_cap, hw_buf *text_out) {
	if (!html || !text_out) return -1;
	if (title_out && title_cap > 0) title_out[0] = '\0';

	// Extract <title>...</title>.
	const char *ts = ascii_strcasestr(html, "<title");
	if (ts && title_out && title_cap > 0) {
		const char *gt = strchr(ts, '>');
		const char *te = gt ? ascii_strcasestr(gt + 1, "</title>") : NULL;
		if (gt && te && te > gt + 1) {
			size_t tlen = (size_t)(te - (gt + 1));
			char raw_title[256];
			if (tlen >= sizeof(raw_title)) tlen = sizeof(raw_title) - 1;
			memcpy(raw_title, gt + 1, tlen);
			raw_title[tlen] = '\0';
			strip_html_fragment(raw_title, title_out, title_cap);
		}
	}

	// Narrow to <div id="apicontent"> when available so extracted text focuses on doc body.
	const char *body_start = strstr(html, "id=\"apicontent\"");
	const char *p = body_start ? strchr(body_start, '>') : html;
	if (!p) p = html;
	if (*p == '>') p++;

	hw_buf_clear(text_out);
	int prev_ws = 1;
	int prev_nl = 1;

	while (*p) {
		if (*p == '<') {
			// Skip <script>, <style>, <nav>, <svg> blocks completely.
			if (ascii_ncasecmp(p, "<script", 7) == 0) {
				const char *end = ascii_strcasestr(p + 7, "</script>");
				p = end ? end + 9 : p + 7;
				continue;
			}
			if (ascii_ncasecmp(p, "<style", 6) == 0) {
				const char *end = ascii_strcasestr(p + 6, "</style>");
				p = end ? end + 8 : p + 6;
				continue;
			}
			if (ascii_ncasecmp(p, "<nav", 4) == 0 && (p[4] == '>' || p[4] == ' ')) {
				const char *end = ascii_strcasestr(p + 4, "</nav>");
				p = end ? end + 6 : p + 4;
				continue;
			}
			if (ascii_ncasecmp(p, "<svg", 4) == 0 && (p[4] == '>' || p[4] == ' ')) {
				const char *end = ascii_strcasestr(p + 4, "</svg>");
				p = end ? end + 6 : p + 4;
				continue;
			}
			if (ascii_ncasecmp(p, "<!--", 4) == 0) {
				const char *end = strstr(p + 4, "-->");
				p = end ? end + 3 : p + 4;
				continue;
			}
			// Insert newline on block boundaries for readable extracted text.
			if (ascii_ncasecmp(p, "</p", 3) == 0 || ascii_ncasecmp(p, "</div", 5) == 0 ||
			    ascii_ncasecmp(p, "</li", 4) == 0 || ascii_ncasecmp(p, "</pre", 5) == 0 ||
			    ascii_ncasecmp(p, "</h1", 4) == 0 || ascii_ncasecmp(p, "</h2", 4) == 0 ||
			    ascii_ncasecmp(p, "</h3", 4) == 0 || ascii_ncasecmp(p, "</h4", 4) == 0 ||
			    ascii_ncasecmp(p, "<br", 3) == 0 || ascii_ncasecmp(p, "</tr", 4) == 0) {
				if (!prev_nl) {
					(void)hw_buf_append_u8(text_out, '\n');
					prev_nl = 1;
					prev_ws = 1;
				}
			}
			const char *gt = strchr(p, '>');
			p = gt ? gt + 1 : p + 1;
			continue;
		}
		if (*p == '&') {
			size_t before = text_out->len;
			decode_html_entity(&p, text_out);
			if (text_out->len > before) {
				char last = (char)text_out->data[text_out->len - 1];
				prev_ws = (last == ' ' || last == '\n' || last == '\t');
				prev_nl = (last == '\n');
			}
			continue;
		}
		if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') {
			if (!prev_ws) {
				(void)hw_buf_append_u8(text_out, ' ');
				prev_ws = 1;
			}
			p++;
			continue;
		}
		const char *run = p;
		while (*p && *p != '<' && *p != '&' && *p != '\r' && *p != '\n' && *p != ' ' && *p != '\t') p++;
		if (p > run) {
			(void)hw_buf_append(text_out, run, (size_t)(p - run));
			prev_ws = 0;
			prev_nl = 0;
		}
	}

	if (hw_buf_append_u8(text_out, 0) != 0) return -1;
	text_out->len--;
	return 0;
}

// ---- dist/index.json parser and version resolver ---------------------------------------------

static int parse_semver_triplet(const char *ver, int *maj, int *min, int *pat, int *is_pre) {
	if (!ver || ver[0] != 'v') return -1;
	int a = 0, b = 0, c = 0;
	const char *p = ver + 1;
	if (!isdigit((unsigned char)*p)) return -1;
	while (isdigit((unsigned char)*p)) {
		a = a * 10 + (*p - '0');
		p++;
	}
	if (*p != '.') return -1;
	p++;
	if (!isdigit((unsigned char)*p)) return -1;
	while (isdigit((unsigned char)*p)) {
		b = b * 10 + (*p - '0');
		p++;
	}
	if (*p != '.') return -1;
	p++;
	if (!isdigit((unsigned char)*p)) return -1;
	while (isdigit((unsigned char)*p)) {
		c = c * 10 + (*p - '0');
		p++;
	}
	if (maj) *maj = a;
	if (min) *min = b;
	if (pat) *pat = c;
	if (is_pre) *is_pre = (*p == '-');
	return 0;
}

int hw_node_docs_parse_dist_index(const char *json, hw_node_release *out, size_t max_items, size_t *count_out) {
	if (!json || !out || max_items == 0 || !count_out) return -1;
	*count_out = 0;
	const char *p = j_skip_ws(json);
	if (*p != '[') return -1;

	size_t n = 0;
	jspan el;
	while (n < max_items && j_arr_next(&p, &el)) {
		if (!el.start || el.start[0] != '{') continue;
		hw_node_release r;
		memset(&r, 0, sizeof(r));
		if (!j_obj_get_str(el.start, "version", r.version, sizeof(r.version))) continue;
		if (parse_semver_triplet(r.version, &r.major, &r.minor, &r.patch, &r.is_prerelease) != 0) continue;
		(void)j_obj_get_str(el.start, "date", r.date, sizeof(r.date));
		(void)j_obj_get_str(el.start, "v8", r.v8, sizeof(r.v8));
		(void)j_obj_get_str(el.start, "npm", r.npm, sizeof(r.npm));
		(void)j_obj_get_bool(el.start, "security", &r.security);
		if (j_obj_get_str(el.start, "lts", r.lts, sizeof(r.lts)) && r.lts[0] != '\0') {
			r.is_lts = 1;
		}
		out[n++] = r;
	}
	*count_out = n;
	return (n > 0) ? 0 : -1;
}

int hw_node_docs_resolve_version_from_list(const hw_node_release *list, size_t count, const char *spec,
                                           hw_node_release *matched, char *err, size_t err_cap) {
	if (!list || count == 0 || !spec || !*spec || !matched) {
		set_err(err, err_cap, "missing version specifier or empty release index");
		return -1;
	}

	// Trim surrounding whitespace.
	while (*spec == ' ' || *spec == '\t') spec++;
	char norm[64];
	size_t len = 0;
	while (spec[len] && spec[len] != ' ' && spec[len] != '\t' && spec[len] != '\r' && spec[len] != '\n') {
		if (len + 1 >= sizeof(norm)) {
			set_err(err, err_cap, "version specifier too long");
			return -1;
		}
		norm[len] = spec[len];
		len++;
	}
	norm[len] = '\0';
	if (len == 0) {
		set_err(err, err_cap, "empty version specifier");
		return -1;
	}

	// "latest" or "current" -> newest non-prerelease version in dist/index.json.
	if (ascii_casecmp(norm, "latest") == 0 || ascii_casecmp(norm, "current") == 0) {
		for (size_t i = 0; i < count; i++) {
			if (!list[i].is_prerelease) {
				*matched = list[i];
				return 0;
			}
		}
		*matched = list[0];
		return 0;
	}

	// "lts" or "lts/*" -> newest LTS release.
	if (ascii_casecmp(norm, "lts") == 0 || ascii_casecmp(norm, "lts/*") == 0) {
		for (size_t i = 0; i < count; i++) {
			if (list[i].is_lts && !list[i].is_prerelease) {
				*matched = list[i];
				return 0;
			}
		}
		set_err(err, err_cap, "no LTS release found in nodejs.org/dist/index.json");
		return -1;
	}

	// "lts/<codename>" -> newest release matching LTS codename.
	if (ascii_ncasecmp(norm, "lts/", 4) == 0 && norm[4] != '\0') {
		const char *codename = norm + 4;
		for (size_t i = 0; i < count; i++) {
			if (list[i].is_lts && ascii_casecmp(list[i].lts, codename) == 0) {
				*matched = list[i];
				return 0;
			}
		}
		snprintf(err, err_cap, "no Node.js LTS release matching '%s' found in %s", norm, ND_DIST_INDEX_URL);
		return -1;
	}

	// Numeric forms: "22", "v22", "22.11", "v22.11", "22.11.0", "v22.11.0".
	const char *p = (norm[0] == 'v' || norm[0] == 'V') ? norm + 1 : norm;
	if (!isdigit((unsigned char)*p)) {
		snprintf(err, err_cap, "invalid Node.js version specifier '%s'", norm);
		return -1;
	}

	int dots = 0;
	int parts[3] = {0, 0, 0};
	int has_dash = 0;
	const char *q = p;
	while (*q && *q != '-') {
		if (*q == '.') {
			dots++;
			if (dots > 2) {
				snprintf(err, err_cap, "invalid Node.js version specifier '%s'", norm);
				return -1;
			}
			q++;
			if (!isdigit((unsigned char)*q)) {
				snprintf(err, err_cap, "invalid Node.js version specifier '%s'", norm);
				return -1;
			}
			continue;
		}
		if (!isdigit((unsigned char)*q)) {
			snprintf(err, err_cap, "invalid Node.js version specifier '%s'", norm);
			return -1;
		}
		parts[dots] = parts[dots] * 10 + (*q - '0');
		q++;
	}
	if (*q == '-') has_dash = 1;

	if (dots == 2) {
		char exact[72];
		snprintf(exact, sizeof(exact), "v%.63s", p);
		for (size_t i = 0; i < count; i++) {
			if (strcmp(list[i].version, exact) == 0) {
				*matched = list[i];
				return 0;
			}
		}
		snprintf(err, err_cap, "Node.js version '%s' does not exist in %s", exact, ND_DIST_INDEX_URL);
		return -1;
	}

	if (has_dash) {
		snprintf(err, err_cap, "invalid partial prerelease specifier '%s'", norm);
		return -1;
	}

	if (dots == 1) {
		for (size_t i = 0; i < count; i++) {
			if (!list[i].is_prerelease && list[i].major == parts[0] && list[i].minor == parts[1]) {
				*matched = list[i];
				return 0;
			}
		}
		snprintf(err, err_cap, "no Node.js v%d.%d.x release found in %s", parts[0], parts[1], ND_DIST_INDEX_URL);
		return -1;
	}

	// Major-only (e.g. "v22" or "22").
	for (size_t i = 0; i < count; i++) {
		if (!list[i].is_prerelease && list[i].major == parts[0]) {
			*matched = list[i];
			return 0;
		}
	}
	snprintf(err, err_cap, "no Node.js v%d.x release found in %s", parts[0], ND_DIST_INDEX_URL);
	return -1;
}

static int nd_load_dist_index(const hw_node_docs_opts *opts, hw_node_release **list_out, size_t *count_out,
                              int *was_cached_out, char *err, size_t err_cap) {
	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	if (nd_fetch_cached(opts, NULL, "index", ND_DIST_INDEX_URL, "Accept: application/json", HW_NODE_DOCS_INDEX_TTL_S,
	                    &status, was_cached_out, NULL, 0, &raw, err, err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}

	hw_node_release *list = calloc(ND_MAX_RELEASES, sizeof(*list));
	if (!list) {
		hw_buf_free(&raw);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	size_t count = 0;
	if (hw_node_docs_parse_dist_index((const char *)hw_buf_head(&raw), list, ND_MAX_RELEASES, &count) != 0) {
		free(list);
		hw_buf_free(&raw);
		set_err(err, err_cap, "failed to parse nodejs.org/dist/index.json");
		return -1;
	}
	hw_buf_free(&raw);
	*list_out = list;
	*count_out = count;
	return 0;
}

// Resolve a version specifier against dist/index.json, verifying doc availability for partial specs.
static int nd_resolve_version_live(const hw_node_docs_opts *opts, const char *spec, hw_node_release *matched, char *err,
                                   size_t err_cap) {
	hw_node_release *list = NULL;
	size_t count = 0;
	if (nd_load_dist_index(opts, &list, &count, NULL, err, err_cap) != 0) {
		return -1;
	}

	if (hw_node_docs_resolve_version_from_list(list, count, spec, matched, err, err_cap) != 0) {
		free(list);
		return -1;
	}

	// For non-exact specs (v22, latest, lts/*), verify api/index.html exists; if the newest patch
	// lacks published docs yet, try up to 2 older patches in the same major line.
	const char *p = (spec[0] == 'v' || spec[0] == 'V') ? spec + 1 : spec;
	int dot_count = 0;
	for (const char *q = p; *q; q++) {
		if (*q == '.') dot_count++;
	}
	int is_exact = (isdigit((unsigned char)p[0]) && dot_count == 2);

	if (!is_exact) {
		char toc_url[256];
		hw_buf toc_buf;
		hw_buf_init(&toc_buf);
		long st = 0;
		char toc_err[256] = "";
		if (hw_node_docs_build_doc_url(matched->version, "api/index.html", toc_url, sizeof(toc_url)) == 0 &&
		    nd_fetch_cached(opts, matched->version, "toc", toc_url, "Accept: text/html", HW_NODE_DOCS_DEFAULT_TTL_S,
		                    &st, NULL, NULL, 0, &toc_buf, toc_err, sizeof(toc_err)) != 0) {
			// Fallback: try up to 2 previous patches in the same major line.
			int found_fallback = 0;
			int tried = 0;
			for (size_t i = 0; i < count && tried < 2; i++) {
				if (list[i].is_prerelease || list[i].major != matched->major) continue;
				if (strcmp(list[i].version, matched->version) == 0) continue;
				tried++;
				char fb_url[256];
				if (hw_node_docs_build_doc_url(list[i].version, "api/index.html", fb_url, sizeof(fb_url)) == 0 &&
				    nd_fetch_cached(opts, list[i].version, "toc", fb_url, "Accept: text/html",
				                    HW_NODE_DOCS_DEFAULT_TTL_S, &st, NULL, NULL, 0, &toc_buf, toc_err,
				                    sizeof(toc_err)) == 0) {
					*matched = list[i];
					found_fallback = 1;
					break;
				}
			}
			if (!found_fallback) {
				snprintf(err, err_cap, "Node.js docs unavailable for resolved version %s (%s)", matched->version,
				         toc_err[0] ? toc_err : "not found");
				hw_buf_free(&toc_buf);
				free(list);
				return -1;
			}
		}
		hw_buf_free(&toc_buf);
	}

	free(list);
	return 0;
}

// Scan ~/.cache/holywisp/node-docs/ for cached v* version directories, sorted newest-first.
static size_t nd_list_cached_versions(const hw_node_docs_opts *opts, char vers[][48], size_t max_vers) {
	char root[PATH_MAX];
	if (hw_node_docs_resolve_cache_dir(opts, NULL, root, sizeof(root)) != 0) return 0;
	DIR *d = opendir(root);
	if (!d) return 0;

	size_t n = 0;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL && n < max_vers) {
		if (!is_safe_version_dir(ent->d_name)) continue;
		char full[PATH_MAX + 64];
		snprintf(full, sizeof(full), "%s/%.47s", root, ent->d_name);
		struct stat st;
		if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
			snprintf(vers[n], 48, "%.47s", ent->d_name);
			n++;
		}
	}
	closedir(d);

	// Sort descending by (major, minor, patch).
	for (size_t i = 0; i < n; i++) {
		for (size_t j = i + 1; j < n; j++) {
			int a1 = 0, b1 = 0, c1 = 0, a2 = 0, b2 = 0, c2 = 0;
			(void)parse_semver_triplet(vers[i], &a1, &b1, &c1, NULL);
			(void)parse_semver_triplet(vers[j], &a2, &b2, &c2, NULL);
			if (a2 > a1 || (a2 == a1 && b2 > b1) || (a2 == a1 && b2 == b1 && c2 > c1)) {
				char tmp[48];
				memcpy(tmp, vers[i], sizeof(tmp));
				memcpy(vers[i], vers[j], sizeof(tmp));
				memcpy(vers[j], tmp, sizeof(tmp));
			}
		}
	}
	return n;
}

// ---- API JSON extractor (classes, methods, properties, events, submodules) -------------------

typedef struct nd_api_symbol {
	char name[128];
	char signature[192];
	char section[64];
	char added[48];
	char deprecated[48];
	int stability;
} nd_api_symbol;

typedef struct nd_api_surface {
	char title[128];
	char name[64];
	char source[128];
	char introduced_in[32];
	char stability_text[96];
	int stability;
	char summary[512];

	nd_api_symbol *classes;
	size_t class_count;
	nd_api_symbol *methods;
	size_t method_count;
	nd_api_symbol *props;
	size_t prop_count;
	nd_api_symbol *events;
	size_t event_count;
	char submodules[ND_MAX_SUBMODS][96];
	size_t submod_count;
} nd_api_surface;

static int nd_api_surface_init(nd_api_surface *s) {
	memset(s, 0, sizeof(*s));
	s->stability = -1;
	s->classes = calloc(ND_MAX_CLASSES, sizeof(nd_api_symbol));
	s->methods = calloc(ND_MAX_METHODS, sizeof(nd_api_symbol));
	s->props = calloc(ND_MAX_PROPS, sizeof(nd_api_symbol));
	s->events = calloc(ND_MAX_EVENTS, sizeof(nd_api_symbol));
	if (!s->classes || !s->methods || !s->props || !s->events) {
		free(s->classes);
		free(s->methods);
		free(s->props);
		free(s->events);
		memset(s, 0, sizeof(*s));
		return -1;
	}
	return 0;
}

static void nd_api_surface_free(nd_api_surface *s) {
	free(s->classes);
	free(s->methods);
	free(s->props);
	free(s->events);
	memset(s, 0, sizeof(*s));
}

static void extract_meta_version(const char *obj, const char *field, char *out, size_t cap) {
	out[0] = '\0';
	jspan meta;
	if (!j_obj_find(obj, "meta", &meta) || !meta.start || meta.start[0] != '{') return;
	jspan f;
	if (!j_obj_find(meta.start, field, &f) || !f.start) return;
	if (f.start[0] == '"') {
		(void)j_decode_str(f.start, out, cap);
	} else if (f.start[0] == '[') {
		const char *cur = f.start;
		jspan el;
		if (j_arr_next(&cur, &el) && el.start && el.start[0] == '"') {
			(void)j_decode_str(el.start, out, cap);
		}
	}
}

static void clean_backticks(const char *src, char *dst, size_t cap) {
	size_t o = 0;
	for (const char *p = src; *p && o + 1 < cap; p++) {
		if (*p == '`') continue;
		dst[o++] = *p;
	}
	dst[o] = '\0';
}

static void add_symbol_unique(nd_api_symbol *arr, size_t *count, size_t max_n, const nd_api_symbol *sym) {
	if (*count >= max_n || !sym->name[0]) return;
	for (size_t i = 0; i < *count; i++) {
		if (strcmp(arr[i].name, sym->name) == 0 && strcmp(arr[i].section, sym->section) == 0) {
			return;
		}
	}
	arr[(*count)++] = *sym;
}

static void walk_api_node(const char *obj, const char *section, nd_api_surface *surf, int depth) {
	if (!obj || obj[0] != '{' || depth > 8) return;

	// Capture top-level metadata from the first module/misc node encountered.
	if (!surf->title[0]) {
		char traw[160] = "";
		if (j_obj_get_str(obj, "displayName", traw, sizeof(traw)) ||
		    j_obj_get_str(obj, "textRaw", traw, sizeof(traw))) {
			clean_backticks(traw, surf->title, sizeof(surf->title));
		}
	}
	if (!surf->name[0]) {
		(void)j_obj_get_str(obj, "name", surf->name, sizeof(surf->name));
	}
	if (!surf->introduced_in[0]) {
		(void)j_obj_get_str(obj, "introduced_in", surf->introduced_in, sizeof(surf->introduced_in));
	}
	if (surf->stability < 0) {
		(void)j_obj_get_int(obj, "stability", &surf->stability);
	}
	if (!surf->stability_text[0]) {
		char st[128] = "";
		if (j_obj_get_str(obj, "stabilityText", st, sizeof(st))) {
			strip_html_fragment(st, surf->stability_text, sizeof(surf->stability_text));
		}
	}
	if (!surf->summary[0]) {
		char desc_raw[1024] = "";
		if (j_obj_get_str(obj, "desc", desc_raw, sizeof(desc_raw))) {
			strip_html_fragment(desc_raw, surf->summary, sizeof(surf->summary));
		}
	}

	// Collect classes.
	jspan arr;
	if (j_obj_find(obj, "classes", &arr) && arr.start && arr.start[0] == '[') {
		const char *cur = arr.start;
		jspan el;
		while (j_arr_next(&cur, &el)) {
			if (!el.start || el.start[0] != '{') continue;
			nd_api_symbol sym;
			memset(&sym, 0, sizeof(sym));
			sym.stability = -1;
			char raw_name[160] = "";
			if (!j_obj_get_str(el.start, "name", raw_name, sizeof(raw_name))) {
				(void)j_obj_get_str(el.start, "textRaw", raw_name, sizeof(raw_name));
			}
			clean_backticks(raw_name, sym.name, sizeof(sym.name));
			snprintf(sym.section, sizeof(sym.section), "%s", section ? section : "");
			extract_meta_version(el.start, "added", sym.added, sizeof(sym.added));
			extract_meta_version(el.start, "deprecated", sym.deprecated, sizeof(sym.deprecated));
			(void)j_obj_get_int(el.start, "stability", &sym.stability);
			add_symbol_unique(surf->classes, &surf->class_count, ND_MAX_CLASSES, &sym);

			// Walk class methods/properties/events under the class name as section.
			walk_api_node(el.start, sym.name[0] ? sym.name : section, surf, depth + 1);
		}
	}

	// Collect methods (including classMethods).
	static const char *const method_keys[] = {"methods", "classMethods"};
	for (size_t mk = 0; mk < 2; mk++) {
		if (j_obj_find(obj, method_keys[mk], &arr) && arr.start && arr.start[0] == '[') {
			const char *cur = arr.start;
			jspan el;
			while (j_arr_next(&cur, &el)) {
				if (!el.start || el.start[0] != '{') continue;
				nd_api_symbol sym;
				memset(&sym, 0, sizeof(sym));
				sym.stability = -1;
				char raw_sig[256] = "";
				char raw_name[128] = "";
				(void)j_obj_get_str(el.start, "textRaw", raw_sig, sizeof(raw_sig));
				(void)j_obj_get_str(el.start, "name", raw_name, sizeof(raw_name));
				clean_backticks(raw_sig, sym.signature, sizeof(sym.signature));
				if (raw_name[0]) {
					snprintf(sym.name, sizeof(sym.name), "%.127s", raw_name);
				} else {
					snprintf(sym.name, sizeof(sym.name), "%.127s", sym.signature);
				}
				snprintf(sym.section, sizeof(sym.section), "%s", section ? section : "");
				extract_meta_version(el.start, "added", sym.added, sizeof(sym.added));
				extract_meta_version(el.start, "deprecated", sym.deprecated, sizeof(sym.deprecated));
				(void)j_obj_get_int(el.start, "stability", &sym.stability);
				add_symbol_unique(surf->methods, &surf->method_count, ND_MAX_METHODS, &sym);
			}
		}
	}

	// Collect properties.
	if (j_obj_find(obj, "properties", &arr) && arr.start && arr.start[0] == '[') {
		const char *cur = arr.start;
		jspan el;
		while (j_arr_next(&cur, &el)) {
			if (!el.start || el.start[0] != '{') continue;
			nd_api_symbol sym;
			memset(&sym, 0, sizeof(sym));
			sym.stability = -1;
			char raw_sig[256] = "";
			char raw_name[128] = "";
			(void)j_obj_get_str(el.start, "textRaw", raw_sig, sizeof(raw_sig));
			(void)j_obj_get_str(el.start, "name", raw_name, sizeof(raw_name));
			clean_backticks(raw_sig, sym.signature, sizeof(sym.signature));
			if (raw_name[0] && strcmp(raw_name, "Type") != 0) {
				snprintf(sym.name, sizeof(sym.name), "%.127s", raw_name);
			} else if (raw_sig[0] == '`') {
				const char *bt = strchr(raw_sig + 1, '`');
				size_t blen = bt ? (size_t)(bt - (raw_sig + 1)) : strlen(raw_sig + 1);
				if (blen >= sizeof(sym.name)) blen = sizeof(sym.name) - 1;
				memcpy(sym.name, raw_sig + 1, blen);
				sym.name[blen] = '\0';
			} else {
				snprintf(sym.name, sizeof(sym.name), "%.127s", sym.signature);
			}
			snprintf(sym.section, sizeof(sym.section), "%s", section ? section : "");
			extract_meta_version(el.start, "added", sym.added, sizeof(sym.added));
			extract_meta_version(el.start, "deprecated", sym.deprecated, sizeof(sym.deprecated));
			(void)j_obj_get_int(el.start, "stability", &sym.stability);
			add_symbol_unique(surf->props, &surf->prop_count, ND_MAX_PROPS, &sym);
		}
	}

	// Collect events.
	if (j_obj_find(obj, "events", &arr) && arr.start && arr.start[0] == '[') {
		const char *cur = arr.start;
		jspan el;
		while (j_arr_next(&cur, &el)) {
			if (!el.start || el.start[0] != '{') continue;
			nd_api_symbol sym;
			memset(&sym, 0, sizeof(sym));
			sym.stability = -1;
			char raw_sig[256] = "";
			char raw_name[128] = "";
			(void)j_obj_get_str(el.start, "textRaw", raw_sig, sizeof(raw_sig));
			(void)j_obj_get_str(el.start, "name", raw_name, sizeof(raw_name));
			clean_backticks(raw_sig, sym.signature, sizeof(sym.signature));
			if (raw_name[0] && strcmp(raw_name, "Type") != 0) {
				snprintf(sym.name, sizeof(sym.name), "%.127s", raw_name);
			} else if (raw_sig[0] == '`') {
				const char *bt = strchr(raw_sig + 1, '`');
				size_t blen = bt ? (size_t)(bt - (raw_sig + 1)) : strlen(raw_sig + 1);
				if (blen >= sizeof(sym.name)) blen = sizeof(sym.name) - 1;
				memcpy(sym.name, raw_sig + 1, blen);
				sym.name[blen] = '\0';
			} else {
				snprintf(sym.name, sizeof(sym.name), "%.127s", sym.signature);
			}
			snprintf(sym.section, sizeof(sym.section), "%s", section ? section : "");
			extract_meta_version(el.start, "added", sym.added, sizeof(sym.added));
			extract_meta_version(el.start, "deprecated", sym.deprecated, sizeof(sym.deprecated));
			(void)j_obj_get_int(el.start, "stability", &sym.stability);
			add_symbol_unique(surf->events, &surf->event_count, ND_MAX_EVENTS, &sym);
		}
	}

	// Recurse into nested modules / miscs / globals.
	static const char *const child_keys[] = {"modules", "miscs", "globals"};
	for (size_t ck = 0; ck < 3; ck++) {
		if (j_obj_find(obj, child_keys[ck], &arr) && arr.start && arr.start[0] == '[') {
			const char *cur = arr.start;
			jspan el;
			while (j_arr_next(&cur, &el)) {
				if (!el.start || el.start[0] != '{') continue;
				char sub_name[96] = "";
				char sub_raw[96] = "";
				(void)j_obj_get_str(el.start, "name", sub_name, sizeof(sub_name));
				(void)j_obj_get_str(el.start, "textRaw", sub_raw, sizeof(sub_raw));
				if (depth >= 1 && sub_raw[0] && surf->submod_count < ND_MAX_SUBMODS) {
					clean_backticks(sub_raw, surf->submodules[surf->submod_count], 96);
					surf->submod_count++;
				}
				const char *next_sec = sub_name[0] ? sub_name : section;
				walk_api_node(el.start, next_sec, surf, depth + 1);
			}
		}
	}
}

static int parse_api_surface(const char *json, nd_api_surface *surf, char *err, size_t err_cap) {
	const char *p = j_skip_ws(json);
	if (!p || *p != '{') {
		set_err(err, err_cap, "invalid Node.js API JSON document");
		return -1;
	}
	(void)j_obj_get_str(p, "source", surf->source, sizeof(surf->source));
	walk_api_node(p, "", surf, 0);
	return 0;
}

static void append_sym_array_json(hw_buf *out, const nd_api_symbol *arr, size_t count) {
	(void)buf_append_str(out, "[");
	for (size_t i = 0; i < count; i++) {
		if (i > 0) (void)buf_append_str(out, ",");
		(void)buf_append_str(out, "{\"name\":");
		(void)buf_append_json_str(out, arr[i].name);
		if (arr[i].signature[0]) {
			(void)buf_append_str(out, ",\"signature\":");
			(void)buf_append_json_str(out, arr[i].signature);
		}
		if (arr[i].section[0]) {
			(void)buf_append_str(out, ",\"section\":");
			(void)buf_append_json_str(out, arr[i].section);
		}
		if (arr[i].added[0]) {
			(void)buf_append_str(out, ",\"added\":");
			(void)buf_append_json_str(out, arr[i].added);
		}
		if (arr[i].deprecated[0]) {
			(void)buf_append_str(out, ",\"deprecated\":");
			(void)buf_append_json_str(out, arr[i].deprecated);
		}
		(void)buf_append_str(out, "}");
	}
	(void)buf_append_str(out, "]");
}

int hw_node_docs_parse_api_json_summary(const char *json, const char *version, const char *module_name, const char *url,
                                        int cached, int as_json, hw_buf *out, char *err, size_t err_cap) {
	nd_api_surface surf;
	if (nd_api_surface_init(&surf) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (parse_api_surface(json, &surf, err, err_cap) != 0) {
		nd_api_surface_free(&surf);
		return -1;
	}

	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"version\":");
		(void)buf_append_json_str(out, version ? version : "");
		(void)buf_append_str(out, ",\"module\":");
		(void)buf_append_json_str(out, module_name ? module_name : surf.name);
		(void)buf_append_str(out, ",\"title\":");
		(void)buf_append_json_str(out, surf.title[0] ? surf.title : (module_name ? module_name : ""));
		(void)buf_append_str(out, ",\"source\":");
		(void)buf_append_json_str(out, surf.source);
		(void)buf_append_str(out, ",\"url\":");
		(void)buf_append_json_str(out, url ? url : "");
		(void)buf_append_str(out, ",\"cached\":");
		(void)buf_append_str(out, cached ? "true" : "false");
		(void)buf_append_str(out, ",\"introducedIn\":");
		(void)buf_append_json_str(out, surf.introduced_in);
		(void)buf_append_str(out, ",\"stability\":");
		(void)buf_append_fmt_int(out, surf.stability);
		(void)buf_append_str(out, ",\"stabilityText\":");
		(void)buf_append_json_str(out, surf.stability_text);
		(void)buf_append_str(out, ",\"summary\":");
		(void)buf_append_json_str(out, surf.summary);
		(void)buf_append_str(out, ",\"submodules\":[");
		for (size_t i = 0; i < surf.submod_count; i++) {
			if (i > 0) (void)buf_append_str(out, ",");
			(void)buf_append_json_str(out, surf.submodules[i]);
		}
		(void)buf_append_str(out, "],\"counts\":{\"classes\":");
		(void)buf_append_fmt_int(out, (long long)surf.class_count);
		(void)buf_append_str(out, ",\"methods\":");
		(void)buf_append_fmt_int(out, (long long)surf.method_count);
		(void)buf_append_str(out, ",\"properties\":");
		(void)buf_append_fmt_int(out, (long long)surf.prop_count);
		(void)buf_append_str(out, ",\"events\":");
		(void)buf_append_fmt_int(out, (long long)surf.event_count);
		(void)buf_append_str(out, "},\"classes\":");
		append_sym_array_json(out, surf.classes, surf.class_count);
		(void)buf_append_str(out, ",\"methods\":");
		append_sym_array_json(out, surf.methods, surf.method_count);
		(void)buf_append_str(out, ",\"properties\":");
		append_sym_array_json(out, surf.props, surf.prop_count);
		(void)buf_append_str(out, ",\"events\":");
		append_sym_array_json(out, surf.events, surf.event_count);
		(void)buf_append_str(out, "}\n");
	} else {
		char hdr[512];
		snprintf(hdr, sizeof(hdr), "%s (%s) - Node.js %s\nURL: %s (cached: %s)\n",
		         surf.title[0] ? surf.title : (module_name ? module_name : ""), module_name ? module_name : surf.name,
		         version ? version : "", url ? url : "", cached ? "yes" : "no");
		(void)buf_append_str(out, hdr);
		if (surf.stability >= 0 || surf.introduced_in[0]) {
			snprintf(hdr, sizeof(hdr), "Stability: %d (%s)  Introduced: %s\n", surf.stability, surf.stability_text,
			         surf.introduced_in[0] ? surf.introduced_in : "n/a");
			(void)buf_append_str(out, hdr);
		}
		if (surf.summary[0]) {
			(void)buf_append_str(out, "\n");
			(void)buf_append_str(out, surf.summary);
			(void)buf_append_str(out, "\n");
		}
		snprintf(hdr, sizeof(hdr), "\nSurface: %zu classes, %zu methods, %zu properties, %zu events\n",
		         surf.class_count, surf.method_count, surf.prop_count, surf.event_count);
		(void)buf_append_str(out, hdr);
		if (surf.class_count > 0) {
			(void)buf_append_str(out, "\nClasses:\n");
			for (size_t i = 0; i < surf.class_count; i++) {
				(void)buf_append_str(out, "  - ");
				(void)buf_append_str(out, surf.classes[i].name);
				(void)buf_append_str(out, "\n");
			}
		}
		if (surf.method_count > 0) {
			(void)buf_append_str(out, "\nMethods (first 40):\n");
			size_t lim = surf.method_count < 40 ? surf.method_count : 40;
			for (size_t i = 0; i < lim; i++) {
				(void)buf_append_str(out, "  - ");
				(void)buf_append_str(out,
				                     surf.methods[i].signature[0] ? surf.methods[i].signature : surf.methods[i].name);
				if (surf.methods[i].section[0]) {
					(void)buf_append_str(out, " [");
					(void)buf_append_str(out, surf.methods[i].section);
					(void)buf_append_str(out, "]");
				}
				(void)buf_append_str(out, "\n");
			}
		}
	}

	if (hw_buf_append_u8(out, 0) != 0) {
		nd_api_surface_free(&surf);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	nd_api_surface_free(&surf);
	return 0;
}

// ---- Cross-version diff engine ---------------------------------------------------------------

static int sym_list_contains(const nd_api_symbol *arr, size_t count, const nd_api_symbol *needle) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(arr[i].name, needle->name) == 0 && strcmp(arr[i].section, needle->section) == 0) {
			return 1;
		}
	}
	return 0;
}

static void format_sym_label(const nd_api_symbol *s, char *out, size_t cap) {
	if (s->section[0]) {
		size_t slen = strlen(s->section);
		if (strncmp(s->name, s->section, slen) == 0 && (s->name[slen] == '.' || s->name[slen] == '\0')) {
			snprintf(out, cap, "%s", s->name);
		} else {
			snprintf(out, cap, "%s.%s", s->section, s->name);
		}
	} else {
		snprintf(out, cap, "%s", s->name);
	}
}

static void append_diff_list_json(hw_buf *out, const nd_api_symbol *a, size_t na, const nd_api_symbol *b, size_t nb,
                                  int want_added, size_t *count_out) {
	const nd_api_symbol *src = want_added ? b : a;
	size_t nsrc = want_added ? nb : na;
	const nd_api_symbol *other = want_added ? a : b;
	size_t nother = want_added ? na : nb;

	size_t written = 0;
	(void)buf_append_str(out, "[");
	for (size_t i = 0; i < nsrc; i++) {
		if (!sym_list_contains(other, nother, &src[i])) {
			if (written > 0) (void)buf_append_str(out, ",");
			char label[220];
			format_sym_label(&src[i], label, sizeof(label));
			(void)buf_append_json_str(out, label);
			written++;
		}
	}
	(void)buf_append_str(out, "]");
	if (count_out) *count_out = written;
}

int hw_node_docs_diff_api_json(const char *json_a, const char *ver_a, const char *json_b, const char *ver_b,
                               const char *module_name, int as_json, hw_buf *out, char *err, size_t err_cap) {
	nd_api_surface sa, sb;
	if (nd_api_surface_init(&sa) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (nd_api_surface_init(&sb) != 0) {
		nd_api_surface_free(&sa);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (parse_api_surface(json_a, &sa, err, err_cap) != 0 || parse_api_surface(json_b, &sb, err, err_cap) != 0) {
		nd_api_surface_free(&sa);
		nd_api_surface_free(&sb);
		return -1;
	}

	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"mode\":\"api_json\",\"module\":");
		(void)buf_append_json_str(out, module_name ? module_name : "");
		(void)buf_append_str(out, ",\"versionA\":");
		(void)buf_append_json_str(out, ver_a ? ver_a : "");
		(void)buf_append_str(out, ",\"versionB\":");
		(void)buf_append_json_str(out, ver_b ? ver_b : "");
		(void)buf_append_str(out, ",\"stabilityA\":");
		(void)buf_append_fmt_int(out, sa.stability);
		(void)buf_append_str(out, ",\"stabilityB\":");
		(void)buf_append_fmt_int(out, sb.stability);

		size_t c_add = 0, c_rem = 0, m_add = 0, m_rem = 0, p_add = 0, p_rem = 0, e_add = 0, e_rem = 0;
		(void)buf_append_str(out, ",\"classesAdded\":");
		append_diff_list_json(out, sa.classes, sa.class_count, sb.classes, sb.class_count, 1, &c_add);
		(void)buf_append_str(out, ",\"classesRemoved\":");
		append_diff_list_json(out, sa.classes, sa.class_count, sb.classes, sb.class_count, 0, &c_rem);
		(void)buf_append_str(out, ",\"methodsAdded\":");
		append_diff_list_json(out, sa.methods, sa.method_count, sb.methods, sb.method_count, 1, &m_add);
		(void)buf_append_str(out, ",\"methodsRemoved\":");
		append_diff_list_json(out, sa.methods, sa.method_count, sb.methods, sb.method_count, 0, &m_rem);
		(void)buf_append_str(out, ",\"propertiesAdded\":");
		append_diff_list_json(out, sa.props, sa.prop_count, sb.props, sb.prop_count, 1, &p_add);
		(void)buf_append_str(out, ",\"propertiesRemoved\":");
		append_diff_list_json(out, sa.props, sa.prop_count, sb.props, sb.prop_count, 0, &p_rem);
		(void)buf_append_str(out, ",\"eventsAdded\":");
		append_diff_list_json(out, sa.events, sa.event_count, sb.events, sb.event_count, 1, &e_add);
		(void)buf_append_str(out, ",\"eventsRemoved\":");
		append_diff_list_json(out, sa.events, sa.event_count, sb.events, sb.event_count, 0, &e_rem);

		// Newly deprecated methods in B that were not deprecated in A.
		(void)buf_append_str(out, ",\"newlyDeprecated\":[");
		size_t dep_n = 0;
		for (size_t i = 0; i < sb.method_count; i++) {
			if (!sb.methods[i].deprecated[0]) continue;
			int was_dep = 0;
			for (size_t j = 0; j < sa.method_count; j++) {
				if (strcmp(sa.methods[j].name, sb.methods[i].name) == 0 &&
				    strcmp(sa.methods[j].section, sb.methods[i].section) == 0 && sa.methods[j].deprecated[0]) {
					was_dep = 1;
					break;
				}
			}
			if (!was_dep) {
				if (dep_n > 0) (void)buf_append_str(out, ",");
				char label[220];
				format_sym_label(&sb.methods[i], label, sizeof(label));
				(void)buf_append_json_str(out, label);
				dep_n++;
			}
		}
		(void)buf_append_str(out, "],\"summary\":{\"classesAdded\":");
		(void)buf_append_fmt_int(out, (long long)c_add);
		(void)buf_append_str(out, ",\"classesRemoved\":");
		(void)buf_append_fmt_int(out, (long long)c_rem);
		(void)buf_append_str(out, ",\"methodsAdded\":");
		(void)buf_append_fmt_int(out, (long long)m_add);
		(void)buf_append_str(out, ",\"methodsRemoved\":");
		(void)buf_append_fmt_int(out, (long long)m_rem);
		(void)buf_append_str(out, ",\"propertiesAdded\":");
		(void)buf_append_fmt_int(out, (long long)p_add);
		(void)buf_append_str(out, ",\"propertiesRemoved\":");
		(void)buf_append_fmt_int(out, (long long)p_rem);
		(void)buf_append_str(out, ",\"eventsAdded\":");
		(void)buf_append_fmt_int(out, (long long)e_add);
		(void)buf_append_str(out, ",\"eventsRemoved\":");
		(void)buf_append_fmt_int(out, (long long)e_rem);
		(void)buf_append_str(out, ",\"newlyDeprecated\":");
		(void)buf_append_fmt_int(out, (long long)dep_n);
		(void)buf_append_str(out, "}}\n");
	} else {
		char hdr[256];
		snprintf(hdr, sizeof(hdr), "Node.js API diff for '%s': %s -> %s\n", module_name ? module_name : "",
		         ver_a ? ver_a : "", ver_b ? ver_b : "");
		(void)buf_append_str(out, hdr);
		if (sa.stability != sb.stability) {
			snprintf(hdr, sizeof(hdr), "Stability changed: %d -> %d\n", sa.stability, sb.stability);
			(void)buf_append_str(out, hdr);
		}
		(void)buf_append_str(out, "\nMethods added:\n");
		size_t ma = 0;
		for (size_t i = 0; i < sb.method_count; i++) {
			if (!sym_list_contains(sa.methods, sa.method_count, &sb.methods[i])) {
				char label[220];
				format_sym_label(&sb.methods[i], label, sizeof(label));
				(void)buf_append_str(out, "  + ");
				(void)buf_append_str(out, label);
				(void)buf_append_str(out, "\n");
				ma++;
			}
		}
		if (ma == 0) (void)buf_append_str(out, "  (none)\n");

		(void)buf_append_str(out, "\nMethods removed:\n");
		size_t mr = 0;
		for (size_t i = 0; i < sa.method_count; i++) {
			if (!sym_list_contains(sb.methods, sb.method_count, &sa.methods[i])) {
				char label[220];
				format_sym_label(&sa.methods[i], label, sizeof(label));
				(void)buf_append_str(out, "  - ");
				(void)buf_append_str(out, label);
				(void)buf_append_str(out, "\n");
				mr++;
			}
		}
		if (mr == 0) (void)buf_append_str(out, "  (none)\n");

		(void)buf_append_str(out, "\nClasses added:\n");
		size_t ca = 0;
		for (size_t i = 0; i < sb.class_count; i++) {
			if (!sym_list_contains(sa.classes, sa.class_count, &sb.classes[i])) {
				(void)buf_append_str(out, "  + ");
				(void)buf_append_str(out, sb.classes[i].name);
				(void)buf_append_str(out, "\n");
				ca++;
			}
		}
		if (ca == 0) (void)buf_append_str(out, "  (none)\n");
	}

	if (hw_buf_append_u8(out, 0) != 0) {
		nd_api_surface_free(&sa);
		nd_api_surface_free(&sb);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	nd_api_surface_free(&sa);
	nd_api_surface_free(&sb);
	return 0;
}

// ---- High-level operations -------------------------------------------------------------------

int hw_node_docs_versions(const hw_node_docs_opts *opts, int major_filter, int lts_only, int limit, int as_json,
                          hw_buf *out, char *err, size_t err_cap) {
	if (limit <= 0) limit = 30;
	if (limit > 200) limit = 200;

	hw_node_release *list = NULL;
	size_t count = 0;
	int dist_cached = 0;
	if (nd_load_dist_index(opts, &list, &count, &dist_cached, err, err_cap) != 0) {
		return -1;
	}

	char cached_vers[ND_MAX_CACHED_VERS][48];
	size_t cached_n = nd_list_cached_versions(opts, cached_vers, ND_MAX_CACHED_VERS);

	// Identify latest stable and latest LTS.
	const hw_node_release *latest = NULL;
	const hw_node_release *latest_lts = NULL;
	for (size_t i = 0; i < count; i++) {
		if (!latest && !list[i].is_prerelease) latest = &list[i];
		if (!latest_lts && list[i].is_lts && !list[i].is_prerelease) latest_lts = &list[i];
		if (latest && latest_lts) break;
	}

	// Build major-line summary (newest release per major, up to 24 majors).
	typedef struct major_line {
		int major;
		char newest[48];
		char date[24];
		char lts[48];
		int count;
	} major_line;
	major_line majors[32];
	size_t major_n = 0;
	for (size_t i = 0; i < count; i++) {
		if (list[i].is_prerelease) continue;
		size_t found = major_n;
		for (size_t m = 0; m < major_n; m++) {
			if (majors[m].major == list[i].major) {
				found = m;
				break;
			}
		}
		if (found == major_n) {
			if (major_n < 32) {
				memset(&majors[major_n], 0, sizeof(majors[major_n]));
				majors[major_n].major = list[i].major;
				snprintf(majors[major_n].newest, sizeof(majors[major_n].newest), "%s", list[i].version);
				snprintf(majors[major_n].date, sizeof(majors[major_n].date), "%s", list[i].date);
				if (list[i].is_lts) snprintf(majors[major_n].lts, sizeof(majors[major_n].lts), "%s", list[i].lts);
				majors[major_n].count = 1;
				major_n++;
			}
		} else {
			majors[found].count++;
			if (!majors[found].lts[0] && list[i].is_lts) {
				snprintf(majors[found].lts, sizeof(majors[found].lts), "%s", list[i].lts);
			}
		}
	}

	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"source\":");
		(void)buf_append_json_str(out, ND_DIST_INDEX_URL);
		(void)buf_append_str(out, ",\"cached\":");
		(void)buf_append_str(out, dist_cached ? "true" : "false");
		(void)buf_append_str(out, ",\"totalReleases\":");
		(void)buf_append_fmt_int(out, (long long)count);
		(void)buf_append_str(out, ",\"latest\":");
		(void)buf_append_json_str(out, latest ? latest->version : "");
		(void)buf_append_str(out, ",\"latestLts\":");
		(void)buf_append_json_str(out, latest_lts ? latest_lts->version : "");
		(void)buf_append_str(out, ",\"latestLtsCodename\":");
		(void)buf_append_json_str(out, latest_lts ? latest_lts->lts : "");
		(void)buf_append_str(out, ",\"cachedVersions\":[");
		for (size_t i = 0; i < cached_n; i++) {
			if (i > 0) (void)buf_append_str(out, ",");
			(void)buf_append_json_str(out, cached_vers[i]);
		}
		(void)buf_append_str(out, "],\"majorLines\":[");
		for (size_t m = 0; m < major_n; m++) {
			if (m > 0) (void)buf_append_str(out, ",");
			(void)buf_append_str(out, "{\"major\":");
			(void)buf_append_fmt_int(out, majors[m].major);
			(void)buf_append_str(out, ",\"latest\":");
			(void)buf_append_json_str(out, majors[m].newest);
			(void)buf_append_str(out, ",\"date\":");
			(void)buf_append_json_str(out, majors[m].date);
			(void)buf_append_str(out, ",\"lts\":");
			if (majors[m].lts[0])
				(void)buf_append_json_str(out, majors[m].lts);
			else
				(void)buf_append_str(out, "false");
			(void)buf_append_str(out, ",\"releases\":");
			(void)buf_append_fmt_int(out, majors[m].count);
			(void)buf_append_str(out, "}");
		}
		(void)buf_append_str(out, "],\"versions\":[");
		int emitted = 0;
		for (size_t i = 0; i < count && emitted < limit; i++) {
			if (major_filter >= 0 && list[i].major != major_filter) continue;
			if (lts_only && !list[i].is_lts) continue;
			int is_cached = 0;
			for (size_t c = 0; c < cached_n; c++) {
				if (strcmp(cached_vers[c], list[i].version) == 0) {
					is_cached = 1;
					break;
				}
			}
			if (emitted > 0) (void)buf_append_str(out, ",");
			(void)buf_append_str(out, "{\"version\":");
			(void)buf_append_json_str(out, list[i].version);
			(void)buf_append_str(out, ",\"date\":");
			(void)buf_append_json_str(out, list[i].date);
			(void)buf_append_str(out, ",\"lts\":");
			if (list[i].is_lts)
				(void)buf_append_json_str(out, list[i].lts);
			else
				(void)buf_append_str(out, "false");
			(void)buf_append_str(out, ",\"v8\":");
			(void)buf_append_json_str(out, list[i].v8);
			(void)buf_append_str(out, ",\"cachedLocally\":");
			(void)buf_append_str(out, is_cached ? "true" : "false");
			(void)buf_append_str(out, "}");
			emitted++;
		}
		(void)buf_append_str(out, "]}\n");
	} else {
		char line[256];
		snprintf(line, sizeof(line), "Node.js releases (%zu total, index cached: %s)\n", count,
		         dist_cached ? "yes" : "no");
		(void)buf_append_str(out, line);
		if (latest) {
			snprintf(line, sizeof(line), "Latest stable: %s (%s)\n", latest->version, latest->date);
			(void)buf_append_str(out, line);
		}
		if (latest_lts) {
			snprintf(line, sizeof(line), "Latest LTS:    %s (%s, %s)\n", latest_lts->version, latest_lts->lts,
			         latest_lts->date);
			(void)buf_append_str(out, line);
		}
		if (cached_n > 0) {
			(void)buf_append_str(out, "Cached locally:");
			for (size_t i = 0; i < cached_n; i++) {
				(void)buf_append_str(out, " ");
				(void)buf_append_str(out, cached_vers[i]);
			}
			(void)buf_append_str(out, "\n");
		}
		(void)buf_append_str(out, "\nMajor lines:\n");
		for (size_t m = 0; m < major_n && m < 16; m++) {
			snprintf(line, sizeof(line), "  v%-2d -> %-12s (%s) %s [%d releases]\n", majors[m].major, majors[m].newest,
			         majors[m].date, majors[m].lts[0] ? majors[m].lts : "-", majors[m].count);
			(void)buf_append_str(out, line);
		}
	}

	free(list);
	if (hw_buf_append_u8(out, 0) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	return 0;
}

int hw_node_docs_get(const hw_node_docs_opts *opts, const char *version_spec, const char *path, int max_chars,
                     int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!version_spec || !*version_spec) {
		set_err(err, err_cap, "missing required version");
		return -1;
	}
	if (!path || !*path) {
		set_err(err, err_cap, "missing required path");
		return -1;
	}
	if (max_chars <= 0) max_chars = HW_NODE_DOCS_DEFAULT_MAX_CHARS;
	if (max_chars > HW_NODE_DOCS_MAX_CHARS) max_chars = HW_NODE_DOCS_MAX_CHARS;

	char norm_path[512];
	if (hw_node_docs_normalize_path(path, norm_path, sizeof(norm_path)) != 0) {
		snprintf(err, err_cap, "invalid Node.js documentation path '%s'", path);
		return -1;
	}

	hw_node_release rel;
	if (nd_resolve_version_live(opts, version_spec, &rel, err, err_cap) != 0) {
		return -1;
	}

	char url[1024];
	if (hw_node_docs_build_doc_url(rel.version, norm_path, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "failed to construct documentation URL");
		return -1;
	}

	int is_json_path = (strlen(norm_path) >= 5 && strcmp(norm_path + strlen(norm_path) - 5, ".json") == 0);
	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	int was_cached = 0;
	char cache_file[HW_NODE_DOCS_CACHE_KEY_LEN] = "";
	if (nd_fetch_cached(opts, rel.version, "page", url, is_json_path ? "Accept: application/json" : "Accept: text/html",
	                    HW_NODE_DOCS_DEFAULT_TTL_S, &status, &was_cached, cache_file, sizeof(cache_file), &raw, err,
	                    err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}

	char title[256] = "";
	char headings[ND_MAX_HEADINGS][160];
	size_t heading_n = 0;
	hw_buf text;
	hw_buf_init(&text);

	if (is_json_path) {
		snprintf(title, sizeof(title), "%.190s (%.47s)", norm_path, rel.version);
		(void)hw_buf_append(&text, hw_buf_head(&raw), hw_buf_avail(&raw));
		(void)hw_buf_append_u8(&text, 0);
		text.len--;
	} else {
		const char *html = (const char *)hw_buf_head(&raw);
		heading_n = extract_html_headings(html, headings, ND_MAX_HEADINGS);
		(void)hw_node_docs_extract_html_text(html, title, sizeof(title), &text);

		// Cache extracted plain text alongside the raw HTML page for future searches.
		char ver_dir[PATH_MAX];
		char text_file[HW_NODE_DOCS_CACHE_KEY_LEN];
		if (hw_node_docs_resolve_cache_dir(opts, rel.version, ver_dir, sizeof(ver_dir)) == 0 &&
		    hw_node_docs_cache_key("text", url, text_file, sizeof(text_file)) == 0 && text.len > 0) {
			(void)hw_node_docs_cache_write(ver_dir, text_file, (const char *)hw_buf_head(&text), hw_buf_avail(&text),
			                               (uint64_t)time(NULL));
		}
	}

	size_t total_chars = hw_buf_avail(&text);
	int truncated = 0;
	size_t emit_chars = total_chars;
	if (emit_chars > (size_t)max_chars) {
		emit_chars = (size_t)max_chars;
		truncated = 1;
	}
	char *snippet_buf = malloc(emit_chars + 1);
	if (!snippet_buf) {
		hw_buf_free(&raw);
		hw_buf_free(&text);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (emit_chars > 0) memcpy(snippet_buf, hw_buf_head(&text), emit_chars);
	snippet_buf[emit_chars] = '\0';

	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"version\":");
		(void)buf_append_json_str(out, rel.version);
		(void)buf_append_str(out, ",\"requestedVersion\":");
		(void)buf_append_json_str(out, version_spec);
		(void)buf_append_str(out, ",\"path\":");
		(void)buf_append_json_str(out, norm_path);
		(void)buf_append_str(out, ",\"url\":");
		(void)buf_append_json_str(out, url);
		(void)buf_append_str(out, ",\"cached\":");
		(void)buf_append_str(out, was_cached ? "true" : "false");
		(void)buf_append_str(out, ",\"cacheFile\":");
		(void)buf_append_json_str(out, cache_file);
		(void)buf_append_str(out, ",\"title\":");
		(void)buf_append_json_str(out, title);
		(void)buf_append_str(out, ",\"totalChars\":");
		(void)buf_append_fmt_int(out, (long long)total_chars);
		(void)buf_append_str(out, ",\"truncated\":");
		(void)buf_append_str(out, truncated ? "true" : "false");
		(void)buf_append_str(out, ",\"headings\":[");
		for (size_t i = 0; i < heading_n; i++) {
			if (i > 0) (void)buf_append_str(out, ",");
			(void)buf_append_json_str(out, headings[i]);
		}
		(void)buf_append_str(out, "],\"content\":");
		(void)buf_append_json_str(out, snippet_buf);
		(void)buf_append_str(out, "}\n");
	} else {
		char hdr[1600];
		snprintf(hdr, sizeof(hdr), "%.255s\nVersion: %.47s (requested: %.63s)\nURL: %.1023s (cached: %s)\n\n",
		         title[0] ? title : norm_path, rel.version, version_spec, url, was_cached ? "yes" : "no");
		(void)buf_append_str(out, hdr);
		(void)buf_append_str(out, snippet_buf);
		if (truncated) {
			snprintf(hdr, sizeof(hdr), "\n\n[truncated at %zu of %zu chars]\n", emit_chars, total_chars);
			(void)buf_append_str(out, hdr);
		} else {
			(void)buf_append_str(out, "\n");
		}
	}

	free(snippet_buf);
	hw_buf_free(&raw);
	hw_buf_free(&text);
	if (hw_buf_append_u8(out, 0) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	return 0;
}

int hw_node_docs_api_section(const hw_node_docs_opts *opts, const char *version_spec, const char *module_name,
                             int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!version_spec || !*version_spec) {
		set_err(err, err_cap, "missing required version");
		return -1;
	}
	if (!module_name || !*module_name) {
		set_err(err, err_cap, "missing required module");
		return -1;
	}

	char mod[128];
	if (hw_node_docs_normalize_module(module_name, mod, sizeof(mod)) != 0) {
		snprintf(err, err_cap, "invalid Node.js module name '%s'", module_name);
		return -1;
	}

	hw_node_release rel;
	if (nd_resolve_version_live(opts, version_spec, &rel, err, err_cap) != 0) {
		return -1;
	}

	char url[512];
	if (hw_node_docs_build_api_json_url(rel.version, mod, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "failed to construct API JSON URL");
		return -1;
	}

	hw_buf raw;
	hw_buf_init(&raw);
	long status = 0;
	int was_cached = 0;
	if (nd_fetch_cached(opts, rel.version, "api", url, "Accept: application/json", HW_NODE_DOCS_DEFAULT_TTL_S, &status,
	                    &was_cached, NULL, 0, &raw, err, err_cap) != 0) {
		hw_buf_free(&raw);
		return -1;
	}

	int rc = hw_node_docs_parse_api_json_summary((const char *)hw_buf_head(&raw), rel.version, mod, url, was_cached,
	                                             as_json, out, err, err_cap);
	hw_buf_free(&raw);
	return rc;
}

int hw_node_docs_diff(const hw_node_docs_opts *opts, const char *version_a, const char *version_b, const char *path,
                      int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!version_a || !*version_a || !version_b || !*version_b || !path || !*path) {
		set_err(err, err_cap, "versionA, versionB, and path are required");
		return -1;
	}

	hw_node_release rel_a, rel_b;
	if (nd_resolve_version_live(opts, version_a, &rel_a, err, err_cap) != 0) return -1;
	if (nd_resolve_version_live(opts, version_b, &rel_b, err, err_cap) != 0) return -1;

	// Prefer structured API JSON diff when path maps to an API module.
	char mod[128];
	if (hw_node_docs_normalize_module(path, mod, sizeof(mod)) == 0) {
		char url_a[512], url_b[512];
		if (hw_node_docs_build_api_json_url(rel_a.version, mod, url_a, sizeof(url_a)) == 0 &&
		    hw_node_docs_build_api_json_url(rel_b.version, mod, url_b, sizeof(url_b)) == 0) {
			hw_buf raw_a, raw_b;
			hw_buf_init(&raw_a);
			hw_buf_init(&raw_b);
			long st_a = 0, st_b = 0;
			char err_a[256] = "", err_b[256] = "";
			int ok_a = nd_fetch_cached(opts, rel_a.version, "api", url_a, "Accept: application/json",
			                           HW_NODE_DOCS_DEFAULT_TTL_S, &st_a, NULL, NULL, 0, &raw_a, err_a, sizeof(err_a));
			int ok_b = nd_fetch_cached(opts, rel_b.version, "api", url_b, "Accept: application/json",
			                           HW_NODE_DOCS_DEFAULT_TTL_S, &st_b, NULL, NULL, 0, &raw_b, err_b, sizeof(err_b));
			if (ok_a == 0 && ok_b == 0) {
				int rc = hw_node_docs_diff_api_json((const char *)hw_buf_head(&raw_a), rel_a.version,
				                                    (const char *)hw_buf_head(&raw_b), rel_b.version, mod, as_json, out,
				                                    err, err_cap);
				hw_buf_free(&raw_a);
				hw_buf_free(&raw_b);
				return rc;
			}
			hw_buf_free(&raw_a);
			hw_buf_free(&raw_b);
			if (ok_a != 0) {
				snprintf(err, err_cap, "failed to fetch %s for %s: %s", mod, rel_a.version, err_a);
				return -1;
			}
			snprintf(err, err_cap, "failed to fetch %s for %s: %s", mod, rel_b.version, err_b);
			return -1;
		}
	}

	// Fallback: HTML heading diff for non-module paths.
	char norm_path[512];
	if (hw_node_docs_normalize_path(path, norm_path, sizeof(norm_path)) != 0) {
		snprintf(err, err_cap, "invalid Node.js documentation path '%s'", path);
		return -1;
	}
	char url_a[1024], url_b[1024];
	if (hw_node_docs_build_doc_url(rel_a.version, norm_path, url_a, sizeof(url_a)) != 0 ||
	    hw_node_docs_build_doc_url(rel_b.version, norm_path, url_b, sizeof(url_b)) != 0) {
		set_err(err, err_cap, "failed to construct diff URLs");
		return -1;
	}

	hw_buf raw_a, raw_b;
	hw_buf_init(&raw_a);
	hw_buf_init(&raw_b);
	long st_a = 0, st_b = 0;
	if (nd_fetch_cached(opts, rel_a.version, "page", url_a, "Accept: text/html", HW_NODE_DOCS_DEFAULT_TTL_S, &st_a,
	                    NULL, NULL, 0, &raw_a, err, err_cap) != 0) {
		hw_buf_free(&raw_a);
		hw_buf_free(&raw_b);
		return -1;
	}
	if (nd_fetch_cached(opts, rel_b.version, "page", url_b, "Accept: text/html", HW_NODE_DOCS_DEFAULT_TTL_S, &st_b,
	                    NULL, NULL, 0, &raw_b, err, err_cap) != 0) {
		hw_buf_free(&raw_a);
		hw_buf_free(&raw_b);
		return -1;
	}

	char ha[ND_MAX_HEADINGS][160];
	char hb[ND_MAX_HEADINGS][160];
	size_t na = extract_html_headings((const char *)hw_buf_head(&raw_a), ha, ND_MAX_HEADINGS);
	size_t nb = extract_html_headings((const char *)hw_buf_head(&raw_b), hb, ND_MAX_HEADINGS);

	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"mode\":\"html_headings\",\"path\":");
		(void)buf_append_json_str(out, norm_path);
		(void)buf_append_str(out, ",\"versionA\":");
		(void)buf_append_json_str(out, rel_a.version);
		(void)buf_append_str(out, ",\"versionB\":");
		(void)buf_append_json_str(out, rel_b.version);
		(void)buf_append_str(out, ",\"headingsAdded\":[");
		size_t wa = 0;
		for (size_t i = 0; i < nb; i++) {
			int found = 0;
			for (size_t j = 0; j < na; j++) {
				if (strcmp(hb[i], ha[j]) == 0) {
					found = 1;
					break;
				}
			}
			if (!found) {
				if (wa++ > 0) (void)buf_append_str(out, ",");
				(void)buf_append_json_str(out, hb[i]);
			}
		}
		(void)buf_append_str(out, "],\"headingsRemoved\":[");
		size_t wr = 0;
		for (size_t i = 0; i < na; i++) {
			int found = 0;
			for (size_t j = 0; j < nb; j++) {
				if (strcmp(ha[i], hb[j]) == 0) {
					found = 1;
					break;
				}
			}
			if (!found) {
				if (wr++ > 0) (void)buf_append_str(out, ",");
				(void)buf_append_json_str(out, ha[i]);
			}
		}
		(void)buf_append_str(out, "]}\n");
	} else {
		char hdr[768];
		snprintf(hdr, sizeof(hdr), "Node.js doc heading diff for '%.511s': %.47s -> %.47s\n", norm_path, rel_a.version,
		         rel_b.version);
		(void)buf_append_str(out, hdr);
	}

	hw_buf_free(&raw_a);
	hw_buf_free(&raw_b);
	if (hw_buf_append_u8(out, 0) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	return 0;
}

// ---- Bounded per-version full-text search ----------------------------------------------------

typedef struct nd_toc_entry {
	char slug[64]; // e.g. "fs"
	char path[96]; // e.g. "api/fs.html"
	int priority;
	int has_cached_text;
} nd_toc_entry;

typedef struct nd_search_hit {
	char version[48];
	char path[96];
	char url[256];
	char title[160];
	char snippet[280];
	int score;
	int from_cache;
} nd_search_hit;

static size_t parse_api_toc_html(const char *html, nd_toc_entry *entries, size_t max_entries) {
	size_t n = 0;
	const char *p = html;
	while (p && *p && n < max_entries) {
		const char *href = strstr(p, "href=\"");
		if (!href) break;
		href += 6;
		const char *end = strchr(href, '"');
		if (!end) break;
		size_t len = (size_t)(end - href);
		if (len > 5 && len < 60 && memcmp(end - 5, ".html", 5) == 0) {
			size_t slen = len - 5;
			int ok = 1;
			for (size_t i = 0; i < slen; i++) {
				unsigned char c = (unsigned char)href[i];
				if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
					ok = 0;
					break;
				}
			}
			if (ok && !(slen == 3 && memcmp(href, "all", 3) == 0) && !(slen == 5 && memcmp(href, "index", 5) == 0)) {
				char slug[64];
				memcpy(slug, href, slen);
				slug[slen] = '\0';
				int dup = 0;
				for (size_t j = 0; j < n; j++) {
					if (strcmp(entries[j].slug, slug) == 0) {
						dup = 1;
						break;
					}
				}
				if (!dup) {
					memset(&entries[n], 0, sizeof(entries[n]));
					snprintf(entries[n].slug, sizeof(entries[n].slug), "%s", slug);
					snprintf(entries[n].path, sizeof(entries[n].path), "api/%s.html", slug);
					n++;
				}
			}
		}
		p = end + 1;
	}
	return n;
}

static size_t tokenize_query(const char *query, char tokens[][48], size_t max_tokens) {
	size_t n = 0;
	const char *p = query;
	while (*p && n < max_tokens) {
		while (*p && !isalnum((unsigned char)*p) && *p != '_') p++;
		if (!*p) break;
		size_t o = 0;
		while (*p && (isalnum((unsigned char)*p) || *p == '_')) {
			if (o + 1 < 48) tokens[n][o++] = (char)tolower((unsigned char)*p);
			p++;
		}
		tokens[n][o] = '\0';
		if (o >= 2) n++;
	}
	return n;
}

// Heuristic boost so bounded search fetches the most relevant Node.js modules first.
static int score_toc_candidate(const char *slug, const char *query, char tokens[][48], size_t ntok) {
	int score = 0;
	if (ascii_strcasestr(query, slug) != NULL) score += 100;
	for (size_t i = 0; i < ntok; i++) {
		if (strcmp(slug, tokens[i]) == 0)
			score += 120;
		else if (ascii_strcasestr(tokens[i], slug) != NULL || ascii_strcasestr(slug, tokens[i]) != NULL)
			score += 40;
	}
	// Common API-to-module hints (e.g. readFileSync -> fs, spawn -> child_process, Script -> vm).
	struct hint {
		const char *kw;
		const char *mod;
	};
	static const struct hint hints[] = {
	    {"file", "fs"},
	    {"readfile", "fs"},
	    {"writefile", "fs"},
	    {"readdir", "fs"},
	    {"mkdir", "fs"},
	    {"stat", "fs"},
	    {"unlink", "fs"},
	    {"watch", "fs"},
	    {"dirent", "fs"},
	    {"open", "fs"},
	    {"spawn", "child_process"},
	    {"exec", "child_process"},
	    {"fork", "child_process"},
	    {"script", "vm"},
	    {"context", "vm"},
	    {"runin", "vm"},
	    {"heap", "v8"},
	    {"serializer", "v8"},
	    {"server", "http"},
	    {"request", "http"},
	    {"fetch", "globals"},
	    {"abort", "globals"},
	    {"buffer", "buffer"},
	    {"hash", "crypto"},
	    {"cipher", "crypto"},
	    {"hmac", "crypto"},
	    {"sign", "crypto"},
	    {"socket", "net"},
	    {"tls", "tls"},
	    {"cert", "tls"},
	    {"gzip", "zlib"},
	    {"deflate", "zlib"},
	    {"brotli", "zlib"},
	    {"pipe", "stream"},
	    {"readable", "stream"},
	    {"writable", "stream"},
	    {"transform", "stream"},
	    {"emitter", "events"},
	    {"worker", "worker_threads"},
	    {"thread", "worker_threads"},
	    {"sqlite", "sqlite"},
	    {"test", "test"},
	    {"mock", "test"},
	    {"resolve", "path"},
	    {"join", "path"},
	    {"dirname", "path"},
	    {"basename", "path"},
	    {"env", "process"},
	    {"argv", "process"},
	    {"exit", "process"},
	    {"cwd", "process"},
	    {"url", "url"},
	    {"promisify", "util"},
	    {"inspect", "util"},
	    {"parseargs", "util"},
	    {"lookup", "dns"},
	};
	for (size_t i = 0; i < sizeof(hints) / sizeof(hints[0]); i++) {
		if (strcmp(slug, hints[i].mod) == 0 && ascii_strcasestr(query, hints[i].kw) != NULL) {
			score += 80;
		}
	}
	// Core modules get a modest baseline priority.
	static const char *const core[] = {"fs",     "path", "process", "http",          "stream", "events",
	                                   "buffer", "util", "crypto",  "child_process", "vm",     "v8",
	                                   "net",    "url",  "os",      "globals"};
	for (size_t i = 0; i < sizeof(core) / sizeof(core[0]); i++) {
		if (strcmp(slug, core[i]) == 0) {
			score += 10;
			break;
		}
	}
	return score;
}

static int score_and_snippet(const char *text, const char *query, char tokens[][48], size_t ntok, char *snippet_out,
                             size_t snippet_cap) {
	if (!text || !*text || !query || !*query) return 0;
	int score = 0;
	const char *best_pos = NULL;

	// Exact phrase match carries highest weight.
	const char *exact = ascii_strcasestr(text, query);
	if (exact) {
		best_pos = exact;
		score += 100;
		// Count up to 10 additional occurrences.
		const char *p = exact + strlen(query);
		int extra = 0;
		while (extra < 10 && (p = ascii_strcasestr(p, query)) != NULL) {
			score += 8;
			extra++;
			p += strlen(query);
		}
	}

	// Token matches.
	size_t matched_toks = 0;
	for (size_t i = 0; i < ntok; i++) {
		const char *pos = ascii_strcasestr(text, tokens[i]);
		if (pos) {
			matched_toks++;
			score += 15;
			if (!best_pos) best_pos = pos;
		}
	}
	if (!exact && ntok > 1 && matched_toks < ntok) {
		// Require all tokens if phrase did not match verbatim.
		return 0;
	}
	if (score == 0 || !best_pos) return 0;

	// Build a clean ~200-char context snippet around best_pos.
	size_t offset = (size_t)(best_pos - text);
	size_t start = (offset > 80) ? offset - 80 : 0;
	while (start > 0 && start < offset && text[start] != ' ' && text[start] != '\n') start++;
	if (start < offset && (text[start] == ' ' || text[start] == '\n')) start++;

	size_t o = 0;
	int prev_ws = 0;
	for (size_t i = start; text[i] && o + 4 < snippet_cap && o < 220; i++) {
		char c = text[i];
		if (c == '\n' || c == '\r' || c == '\t') c = ' ';
		if (c == ' ') {
			if (prev_ws) continue;
			prev_ws = 1;
		} else {
			prev_ws = 0;
		}
		snippet_out[o++] = c;
	}
	while (o > 0 && snippet_out[o - 1] == ' ') o--;
	snippet_out[o] = '\0';
	return score;
}

int hw_node_docs_search(const hw_node_docs_opts *opts, const char *query, const char *version_spec, int limit,
                        int max_pages, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!query || !*query) {
		set_err(err, err_cap, "missing required search query");
		return -1;
	}
	if (limit <= 0) limit = HW_NODE_DOCS_DEFAULT_LIMIT;
	if (limit > HW_NODE_DOCS_MAX_LIMIT) limit = HW_NODE_DOCS_MAX_LIMIT;
	if (max_pages <= 0) max_pages = HW_NODE_DOCS_DEFAULT_MAX_PAGES;
	if (max_pages > HW_NODE_DOCS_MAX_PAGES) max_pages = HW_NODE_DOCS_MAX_PAGES;

	// Determine concrete versions to search.
	char target_vers[ND_MAX_SEARCH_VERS][48];
	size_t ver_count = 0;

	if (version_spec && *version_spec) {
		hw_node_release rel;
		if (nd_resolve_version_live(opts, version_spec, &rel, err, err_cap) != 0) {
			return -1;
		}
		snprintf(target_vers[0], sizeof(target_vers[0]), "%.*s", (int)(sizeof(target_vers[0]) - 1), rel.version);
		ver_count = 1;
	} else {
		// Prefer already-cached versions (up to 3 newest); if none cached yet, use latest LTS + previous LTS.
		char cached_vers[ND_MAX_CACHED_VERS][48];
		size_t cn = nd_list_cached_versions(opts, cached_vers, ND_MAX_CACHED_VERS);
		if (cn > 0) {
			ver_count = cn < 3 ? cn : 3;
			for (size_t i = 0; i < ver_count; i++) {
				snprintf(target_vers[i], sizeof(target_vers[i]), "%.*s", (int)(sizeof(target_vers[i]) - 1),
				         cached_vers[i]);
			}
		} else {
			hw_node_release *list = NULL;
			size_t rcount = 0;
			if (nd_load_dist_index(opts, &list, &rcount, NULL, err, err_cap) != 0) {
				return -1;
			}
			int seen_majors[2] = {-1, -1};
			for (size_t i = 0; i < rcount && ver_count < 2; i++) {
				if (!list[i].is_lts || list[i].is_prerelease) continue;
				if (list[i].major == seen_majors[0] || list[i].major == seen_majors[1]) continue;
				seen_majors[ver_count] = list[i].major;
				snprintf(target_vers[ver_count], sizeof(target_vers[ver_count]), "%.*s",
				         (int)(sizeof(target_vers[ver_count]) - 1), list[i].version);
				ver_count++;
			}
			free(list);
			if (ver_count == 0) {
				set_err(err, err_cap, "no Node.js versions available to search");
				return -1;
			}
		}
	}

	char tokens[12][48];
	size_t ntok = tokenize_query(query, tokens, 12);

	nd_search_hit *hits = calloc(ND_MAX_SEARCH_HITS, sizeof(*hits));
	if (!hits) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	size_t hit_count = 0;
	int total_scanned = 0;
	int total_from_cache = 0;
	int total_fetched = 0;

	hw_node_docs_opts eff_opts;
	if (opts)
		eff_opts = *opts;
	else
		hw_node_docs_opts_defaults(&eff_opts);

	uint64_t now_s = (uint64_t)time(NULL);
	uint64_t ttl = (eff_opts.ttl_s > 0) ? eff_opts.ttl_s : HW_NODE_DOCS_DEFAULT_TTL_S;

	for (size_t vi = 0; vi < ver_count; vi++) {
		const char *ver = target_vers[vi];
		char toc_url[256];
		if (hw_node_docs_build_doc_url(ver, "api/index.html", toc_url, sizeof(toc_url)) != 0) continue;

		hw_buf toc_raw;
		hw_buf_init(&toc_raw);
		long st = 0;
		char toc_err[256] = "";
		if (nd_fetch_cached(&eff_opts, ver, "toc", toc_url, "Accept: text/html", HW_NODE_DOCS_DEFAULT_TTL_S, &st, NULL,
		                    NULL, 0, &toc_raw, toc_err, sizeof(toc_err)) != 0) {
			hw_buf_free(&toc_raw);
			if (ver_count == 1) {
				set_err(err, err_cap, toc_err[0] ? toc_err : "failed to fetch version API index");
				free(hits);
				return -1;
			}
			continue;
		}

		nd_toc_entry entries[ND_MAX_TOC_PAGES];
		size_t en = parse_api_toc_html((const char *)hw_buf_head(&toc_raw), entries, ND_MAX_TOC_PAGES);
		hw_buf_free(&toc_raw);

		char ver_dir[PATH_MAX];
		int have_vdir = (hw_node_docs_resolve_cache_dir(&eff_opts, ver, ver_dir, sizeof(ver_dir)) == 0);

		for (size_t i = 0; i < en; i++) {
			entries[i].priority = score_toc_candidate(entries[i].slug, query, tokens, ntok);
			if (have_vdir && !eff_opts.no_cache) {
				char purl[256], tfile[HW_NODE_DOCS_CACHE_KEY_LEN], full[PATH_MAX + 96];
				if (hw_node_docs_build_doc_url(ver, entries[i].path, purl, sizeof(purl)) == 0 &&
				    hw_node_docs_cache_key("text", purl, tfile, sizeof(tfile)) == 0) {
					snprintf(full, sizeof(full), "%s/%.79s", ver_dir, tfile);
					struct stat sb;
					if (stat(full, &sb) == 0 && S_ISREG(sb.st_mode)) {
						entries[i].has_cached_text = 1;
					}
				}
			}
		}

		// Sort entries by priority descending (cached text breaks ties first).
		for (size_t i = 0; i < en; i++) {
			for (size_t j = i + 1; j < en; j++) {
				if (entries[j].priority > entries[i].priority ||
				    (entries[j].priority == entries[i].priority &&
				     entries[j].has_cached_text > entries[i].has_cached_text)) {
					nd_toc_entry tmp = entries[i];
					entries[i] = entries[j];
					entries[j] = tmp;
				}
			}
		}

		int fetches_this_ver = 0;
		hw_buf page_text;
		hw_buf_init(&page_text);

		for (size_t i = 0; i < en; i++) {
			// Scan all locally cached text pages for free, plus up to max_pages network fetches.
			if (!entries[i].has_cached_text && fetches_this_ver >= max_pages) continue;

			char purl[256];
			if (hw_node_docs_build_doc_url(ver, entries[i].path, purl, sizeof(purl)) != 0) continue;

			char tfile[HW_NODE_DOCS_CACHE_KEY_LEN] = "";
			int text_cached = 0;
			char title[160] = "";

			if (have_vdir && !eff_opts.no_cache && hw_node_docs_cache_key("text", purl, tfile, sizeof(tfile)) == 0 &&
			    hw_node_docs_cache_read(ver_dir, tfile, ttl, now_s, &page_text) == 1) {
				text_cached = 1;
				total_from_cache++;
				snprintf(title, sizeof(title), "%.80s | Node.js %.32s Documentation", entries[i].slug, ver);
			} else {
				if (fetches_this_ver >= max_pages) continue;
				fetches_this_ver++;
				hw_buf raw_html;
				hw_buf_init(&raw_html);
				int page_cached = 0;
				char perr[256] = "";
				if (nd_fetch_cached(&eff_opts, ver, "page", purl, "Accept: text/html", HW_NODE_DOCS_DEFAULT_TTL_S, &st,
				                    &page_cached, NULL, 0, &raw_html, perr, sizeof(perr)) != 0) {
					hw_buf_free(&raw_html);
					continue;
				}
				if (page_cached)
					total_from_cache++;
				else
					total_fetched++;
				(void)hw_node_docs_extract_html_text((const char *)hw_buf_head(&raw_html), title, sizeof(title),
				                                     &page_text);
				hw_buf_free(&raw_html);
				if (have_vdir && hw_node_docs_cache_key("text", purl, tfile, sizeof(tfile)) == 0 && page_text.len > 0) {
					(void)hw_node_docs_cache_write(ver_dir, tfile, (const char *)hw_buf_head(&page_text),
					                               hw_buf_avail(&page_text), now_s);
				}
			}

			total_scanned++;
			char snippet[280] = "";
			int sc = score_and_snippet((const char *)hw_buf_head(&page_text), query, tokens, ntok, snippet,
			                           sizeof(snippet));
			if (sc > 0 && hit_count < ND_MAX_SEARCH_HITS) {
				// Boost hits where slug matches query.
				sc += entries[i].priority / 4;
				nd_search_hit *h = &hits[hit_count++];
				memset(h, 0, sizeof(*h));
				snprintf(h->version, sizeof(h->version), "%.*s", (int)(sizeof(h->version) - 1), ver);
				snprintf(h->path, sizeof(h->path), "%.*s", (int)(sizeof(h->path) - 1), entries[i].path);
				snprintf(h->url, sizeof(h->url), "%.*s", (int)(sizeof(h->url) - 1), purl);
				snprintf(h->title, sizeof(h->title), "%.*s", (int)(sizeof(h->title) - 1),
				         title[0] ? title : entries[i].slug);
				snprintf(h->snippet, sizeof(h->snippet), "%s", snippet);
				h->score = sc;
				h->from_cache = text_cached;
			}
		}
		hw_buf_free(&page_text);
	}

	// Sort hits by score descending.
	for (size_t i = 0; i < hit_count; i++) {
		for (size_t j = i + 1; j < hit_count; j++) {
			if (hits[j].score > hits[i].score) {
				nd_search_hit tmp = hits[i];
				hits[i] = hits[j];
				hits[j] = tmp;
			}
		}
	}

	size_t emit_n = hit_count < (size_t)limit ? hit_count : (size_t)limit;
	hw_buf_clear(out);
	if (as_json) {
		(void)buf_append_str(out, "{\"ok\":true,\"query\":");
		(void)buf_append_json_str(out, query);
		(void)buf_append_str(out, ",\"searchedVersions\":[");
		for (size_t i = 0; i < ver_count; i++) {
			if (i > 0) (void)buf_append_str(out, ",");
			(void)buf_append_json_str(out, target_vers[i]);
		}
		(void)buf_append_str(out, "],\"pagesScanned\":");
		(void)buf_append_fmt_int(out, total_scanned);
		(void)buf_append_str(out, ",\"pagesFromCache\":");
		(void)buf_append_fmt_int(out, total_from_cache);
		(void)buf_append_str(out, ",\"pagesFetched\":");
		(void)buf_append_fmt_int(out, total_fetched);
		(void)buf_append_str(out, ",\"totalHits\":");
		(void)buf_append_fmt_int(out, (long long)hit_count);
		(void)buf_append_str(out, ",\"results\":[");
		for (size_t i = 0; i < emit_n; i++) {
			if (i > 0) (void)buf_append_str(out, ",");
			(void)buf_append_str(out, "{\"version\":");
			(void)buf_append_json_str(out, hits[i].version);
			(void)buf_append_str(out, ",\"path\":");
			(void)buf_append_json_str(out, hits[i].path);
			(void)buf_append_str(out, ",\"url\":");
			(void)buf_append_json_str(out, hits[i].url);
			(void)buf_append_str(out, ",\"title\":");
			(void)buf_append_json_str(out, hits[i].title);
			(void)buf_append_str(out, ",\"score\":");
			(void)buf_append_fmt_int(out, hits[i].score);
			(void)buf_append_str(out, ",\"fromCache\":");
			(void)buf_append_str(out, hits[i].from_cache ? "true" : "false");
			(void)buf_append_str(out, ",\"snippet\":");
			(void)buf_append_json_str(out, hits[i].snippet);
			(void)buf_append_str(out, "}");
		}
		(void)buf_append_str(out, "]}\n");
	} else {
		char hdr[256];
		snprintf(hdr, sizeof(hdr), "Search '%s' across", query);
		(void)buf_append_str(out, hdr);
		for (size_t i = 0; i < ver_count; i++) {
			(void)buf_append_str(out, " ");
			(void)buf_append_str(out, target_vers[i]);
		}
		snprintf(hdr, sizeof(hdr), " (%d pages scanned: %d cached, %d fetched, %zu hits)\n", total_scanned,
		         total_from_cache, total_fetched, hit_count);
		(void)buf_append_str(out, hdr);
		for (size_t i = 0; i < emit_n; i++) {
			char hit_hdr[1024];
			snprintf(hit_hdr, sizeof(hit_hdr), "\n%zu. [%.47s] %.95s (score %d)\n   %.255s\n   %.279s\n", i + 1,
			         hits[i].version, hits[i].path, hits[i].score, hits[i].url, hits[i].snippet);
			(void)buf_append_str(out, hit_hdr);
		}
	}

	free(hits);
	if (hw_buf_append_u8(out, 0) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	out->len--;
	return 0;
}

// ---- CLI dispatcher: `holywisp node-docs <search|get|versions|api-section|diff> ...` ---------

static void nd_print_usage(FILE *fp) {
	fprintf(fp, "Usage: holywisp node-docs <command> [args] [options]\n"
	            "\n"
	            "Commands:\n"
	            "  search <query> [--version <ver>]       Full-text search across Node.js docs\n"
	            "  get <version> <path>                   Fetch a doc page for a Node.js version\n"
	            "  versions [--major <n>] [--lts]         List Node.js versions from dist/index.json\n"
	            "  api-section <version> <module>         Structured API summary for one module\n"
	            "  diff <versionA> <versionB> <path>      Diff a module or doc page between versions\n"
	            "\n"
	            "Options:\n"
	            "  --json                                 Machine-readable JSON output\n"
	            "  --no-cache                             Bypass local disk cache for this request\n"
	            "  --cache-dir <dir>                      Override cache dir (default ~/.cache/holywisp/node-docs)\n"
	            "  --ttl <seconds>                        Cache TTL in seconds (default 86400)\n"
	            "  --version <ver>                        Pin search to a version (v22, 20, v18.20.4, latest, lts/*)\n"
	            "  --limit <n>                            Max search/version results (default 10)\n"
	            "  --max-pages <n>                        Max pages fetched per version during search (default 12)\n"
	            "  --max-chars <n>                        Max content chars returned by get (default 16000)\n"
	            "  --major <n>                            Filter versions by major release line\n"
	            "  --lts                                  Filter versions to LTS releases only\n"
	            "  --timeout-ms <ms>                      HTTP timeout in milliseconds (default 15000)\n");
}

int hw_node_docs_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "node-docs") != 0) return -1;
	if (argc < 3 || strcmp(argv[2], "-h") == 0 || strcmp(argv[2], "--help") == 0) {
		nd_print_usage(stdout);
		return 0;
	}

	const char *cmd = argv[2];
	hw_node_docs_opts opts;
	hw_node_docs_opts_defaults(&opts);
	int as_json = 0;
	int limit = 0;
	int max_pages = HW_NODE_DOCS_DEFAULT_MAX_PAGES;
	int max_chars = HW_NODE_DOCS_DEFAULT_MAX_CHARS;
	int major_filter = -1;
	int lts_only = 0;
	const char *version_flag = NULL;
	const char *pos[4] = {NULL, NULL, NULL, NULL};
	int pos_n = 0;

	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (strcmp(argv[i], "--no-cache") == 0) {
			opts.no_cache = 1;
		} else if (strcmp(argv[i], "--cache-dir") == 0 && i + 1 < argc) {
			opts.cache_dir = argv[++i];
		} else if (strcmp(argv[i], "--ttl") == 0 && i + 1 < argc) {
			opts.ttl_s = (uint64_t)strtoull(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--version") == 0 && i + 1 < argc) {
			version_flag = argv[++i];
		} else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
			limit = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--max-pages") == 0 && i + 1 < argc) {
			max_pages = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--max-chars") == 0 && i + 1 < argc) {
			max_chars = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--major") == 0 && i + 1 < argc) {
			major_filter = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--lts") == 0) {
			lts_only = 1;
		} else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
			opts.timeout_ms = strtol(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			nd_print_usage(stdout);
			return 0;
		} else if (argv[i][0] != '-' && pos_n < 4) {
			pos[pos_n++] = argv[i];
		}
	}

	hw_buf out;
	hw_buf_init(&out);
	char err[512] = "";
	int rc = -1;

	if (strcmp(cmd, "versions") == 0) {
		rc = hw_node_docs_versions(&opts, major_filter, lts_only, limit > 0 ? limit : 30, as_json, &out, err,
		                           sizeof(err));
	} else if (strcmp(cmd, "search") == 0) {
		if (pos_n < 1) {
			set_err(err, sizeof(err), "missing required <query>");
		} else {
			rc = hw_node_docs_search(&opts, pos[0], version_flag, limit > 0 ? limit : HW_NODE_DOCS_DEFAULT_LIMIT,
			                         max_pages, as_json, &out, err, sizeof(err));
		}
	} else if (strcmp(cmd, "get") == 0) {
		if (pos_n < 2) {
			set_err(err, sizeof(err), "usage: holywisp node-docs get <version> <path>");
		} else {
			rc = hw_node_docs_get(&opts, pos[0], pos[1], max_chars, as_json, &out, err, sizeof(err));
		}
	} else if (strcmp(cmd, "api-section") == 0 || strcmp(cmd, "api_section") == 0 || strcmp(cmd, "section") == 0) {
		if (pos_n < 2) {
			set_err(err, sizeof(err), "usage: holywisp node-docs api-section <version> <module>");
		} else {
			rc = hw_node_docs_api_section(&opts, pos[0], pos[1], as_json, &out, err, sizeof(err));
		}
	} else if (strcmp(cmd, "diff") == 0) {
		if (pos_n < 3) {
			set_err(err, sizeof(err), "usage: holywisp node-docs diff <versionA> <versionB> <path>");
		} else {
			rc = hw_node_docs_diff(&opts, pos[0], pos[1], pos[2], as_json, &out, err, sizeof(err));
		}
	} else {
		fprintf(stderr, "holywisp node-docs: unknown subcommand '%s'\n", cmd);
		nd_print_usage(stderr);
		hw_buf_free(&out);
		return 1;
	}

	if (rc != 0) {
		if (as_json) {
			hw_buf ebuf;
			hw_buf_init(&ebuf);
			(void)buf_append_str(&ebuf, "{\"ok\":false,\"error\":");
			(void)buf_append_json_str(&ebuf, err[0] ? err : "node-docs operation failed");
			(void)buf_append_str(&ebuf, "}\n");
			fwrite(hw_buf_head(&ebuf), 1, hw_buf_avail(&ebuf), stdout);
			hw_buf_free(&ebuf);
		} else {
			fprintf(stderr, "holywisp node-docs %s: %s\n", cmd, err[0] ? err : "failed");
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
