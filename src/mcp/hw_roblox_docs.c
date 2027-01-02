/*
 * src/mcp/hw_roblox_docs.c - Pure C11 Roblox Creator Docs, Engine API-Dump, and Community Wiki
 * client, atomic SHA-256 disk cache, MCP tool backend, and `holywisp roblox` CLI dispatcher.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "holywisp/buf.h"
#include "holywisp/roblox_docs.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define RBX_USER_AGENT     "holywisp-roblox-docs/1.0 (+https://holywisp.fracit.al)"
#define RBX_MAX_RESP_BYTES (24U * 1024U * 1024U)
#define RBX_DOC_BODY_CAP   12000U
#define RBX_WIKI_TEXT_CAP  10000U
#define RBX_WIKI_RAW_CAP   16000U
#define RBX_JSON_MAX_DEPTH 64
#define RBX_CACHE_MAGIC    "HWRC1"

// ---- Runtime dlopen(libcurl) (same pattern as src/apps/roblox_web.c) --------------------------

typedef void rbx_curl;
typedef struct rbx_curl_slist rbx_curl_slist;

enum {
	RBX_CURLOPT_WRITEDATA = 10001,
	RBX_CURLOPT_URL = 10002,
	RBX_CURLOPT_USERAGENT = 10018,
	RBX_CURLOPT_HTTPHEADER = 10023,
	RBX_CURLOPT_ACCEPT_ENCODING = 10102,
	RBX_CURLOPT_FOLLOWLOCATION = 52,
	RBX_CURLOPT_MAXREDIRS = 68,
	RBX_CURLOPT_NOSIGNAL = 99,
	RBX_CURLOPT_TIMEOUT_MS = 155,
	RBX_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RBX_CURLOPT_WRITEFUNCTION = 20011,
	RBX_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rbx_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	rbx_curl *(*easy_init)(void);
	void (*easy_cleanup)(rbx_curl *c);
	int (*easy_setopt)(rbx_curl *c, int opt, ...);
	int (*easy_perform)(rbx_curl *c);
	int (*easy_getinfo)(rbx_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	rbx_curl_slist *(*slist_append)(rbx_curl_slist *list, const char *str);
	void (*slist_free_all)(rbx_curl_slist *list);
} rbx_curl_api;

static rbx_curl_api g_rbx_curl;
static pthread_once_t g_rbx_curl_once = PTHREAD_ONCE_INIT;

static void rbx_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rbx_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_rbx_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_rbx_curl.field, &p_, sizeof(g_rbx_curl.field)); \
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
	g_rbx_curl.handle = h;
	(void)g_rbx_curl.global_init(3L);
	g_rbx_curl.loaded = 1;
}

static int rbx_curl_ready(void) {
	pthread_once(&g_rbx_curl_once, rbx_curl_load_once);
	return g_rbx_curl.loaded == 1;
}

// ---- Buffer and string helpers ----------------------------------------------------------------

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

static int buf_puts(hw_buf *b, const char *s) {
	if (!s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static int buf_putc(hw_buf *b, char c) {
	return hw_buf_append_u8(b, (uint8_t)c);
}

static int buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) return -1;
	if ((size_t)n < sizeof(tmp)) {
		return hw_buf_append(b, tmp, (size_t)n);
	}
	char *dyn = malloc((size_t)n + 1);
	if (!dyn) return -1;
	va_start(ap, fmt);
	vsnprintf(dyn, (size_t)n + 1, fmt, ap);
	va_end(ap);
	int rc = hw_buf_append(b, dyn, (size_t)n);
	free(dyn);
	return rc;
}

static const char RBX_HEX_LOWER[] = "0123456789abcdef";
static const char RBX_HEX_UPPER[] = "0123456789ABCDEF";

static const uint8_t RBX_URL_SAFE_LUT[256] = {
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

static int buf_json_str(hw_buf *b, const char *s) {
	if (buf_putc(b, '"') != 0) return -1;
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
				char u[6] = {'\\', 'u', '0', '0', RBX_HEX_LOWER[(c >> 4) & 0x0F], RBX_HEX_LOWER[c & 0x0F]};
				if (hw_buf_append(b, u, 6) != 0) return -1;
			}
		}
	}
	return buf_putc(b, '"');
}

static int buf_nul_terminate(hw_buf *b) {
	if (hw_buf_reserve(b, 1) != 0) return -1;
	b->data[b->len] = '\0';
	return 0;
}

static int ascii_casecmp(const char *a, const char *b) {
	if (!a && !b) return 0;
	if (!a) return -1;
	if (!b) return 1;
	while (*a && *b) {
		int ca = tolower((unsigned char)*a);
		int cb = tolower((unsigned char)*b);
		if (ca != cb) return ca - cb;
		a++;
		b++;
	}
	return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int ascii_ncasecmp(const char *a, const char *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		int ca = tolower((unsigned char)a[i]);
		int cb = tolower((unsigned char)b[i]);
		if (ca != cb) return ca - cb;
		if (ca == 0) return 0;
	}
	return 0;
}

static int url_encode(const char *src, char *out, size_t cap) {
	if (!src || !out || cap == 0) return -1;
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
		unsigned char c = *p;
		if (RBX_URL_SAFE_LUT[c]) {
			if (o + 1 >= cap) return -1;
			out[o++] = (char)c;
		} else {
			if (o + 3 >= cap) return -1;
			out[o++] = '%';
			out[o++] = RBX_HEX_UPPER[(c >> 4) & 0x0F];
			out[o++] = RBX_HEX_UPPER[c & 0x0F];
		}
	}
	out[o] = '\0';
	return 0;
}

static int is_valid_ident(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
			return 0;
		}
	}
	return 1;
}

static void sha256_hex(const void *data, size_t len, char out[65]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out[i * 2] = RBX_HEX_LOWER[(digest[i] >> 4) & 0x0F];
		out[i * 2 + 1] = RBX_HEX_LOWER[digest[i] & 0x0F];
	}
	out[64] = '\0';
}

// ---- Options and URL builders -----------------------------------------------------------------

void hw_rbx_docs_opts_defaults(hw_rbx_docs_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->timeout_ms = HW_RBX_DOCS_TIMEOUT_MS;
}

int hw_rbx_docs_build_doc_url(const char *url_or_slug, char *out, size_t cap) {
	if (!url_or_slug || !url_or_slug[0] || !out || cap == 0) return -1;
	while (*url_or_slug == ' ' || *url_or_slug == '\t') url_or_slug++;
	if (!url_or_slug[0]) return -1;

	const char *slug = url_or_slug;
	const char *prefix_https = "https://create.roblox.com/docs/";
	const char *prefix_http = "http://create.roblox.com/docs/";
	const char *prefix_path = "/docs/";

	if (strncmp(slug, prefix_https, strlen(prefix_https)) == 0) {
		slug += strlen(prefix_https);
	} else if (strncmp(slug, prefix_http, strlen(prefix_http)) == 0) {
		slug += strlen(prefix_http);
	} else if (strncmp(slug, prefix_path, strlen(prefix_path)) == 0) {
		slug += strlen(prefix_path);
	} else if (strncmp(slug, "http://", 7) == 0 || strncmp(slug, "https://", 8) == 0) {
		// Reject unrelated hosts so doc fetches stay scoped to create.roblox.com/docs.
		return -1;
	}

	while (*slug == '/') slug++;
	if (!slug[0]) return -1;

	// Strip query string and fragment, validate characters and reject path traversal.
	char clean[512];
	size_t n = 0;
	for (const char *p = slug; *p && *p != '?' && *p != '#'; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20 || c >= 0x7F || c == '\\') return -1;
		if (n + 1 >= sizeof(clean)) return -1;
		clean[n++] = (char)c;
	}
	while (n > 0 && clean[n - 1] == '/') n--;
	clean[n] = '\0';
	if (n == 0 || strstr(clean, "..") != NULL) return -1;

	// Strip optional leading en-us/ locale prefix; create.roblox.com serves canonical .md without it too.
	const char *final_slug = clean;
	if (n > 6 && ascii_ncasecmp(clean, "en-us/", 6) == 0) {
		final_slug = clean + 6;
		n -= 6;
	}
	if (n == 0) return -1;

	int has_md = (n >= 3 && strcmp(final_slug + n - 3, ".md") == 0);
	int w = snprintf(out, cap, "%s/%s%s", HW_RBX_DOCS_BASE_URL, final_slug, has_md ? "" : ".md");
	if (w < 0 || (size_t)w >= cap) return -1;
	return 0;
}

int hw_rbx_docs_build_class_doc_url(const char *class_name, char *out, size_t cap) {
	if (!is_valid_ident(class_name) || !out || cap == 0) return -1;
	int w = snprintf(out, cap, "%s/reference/engine/classes/%s.md", HW_RBX_DOCS_BASE_URL, class_name);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

int hw_rbx_docs_build_datatype_doc_url(const char *type_name, char *out, size_t cap) {
	if (!is_valid_ident(type_name) || !out || cap == 0) return -1;
	int w = snprintf(out, cap, "%s/reference/engine/datatypes/%s.md", HW_RBX_DOCS_BASE_URL, type_name);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

int hw_rbx_docs_build_enum_doc_url(const char *enum_name, char *out, size_t cap) {
	if (!enum_name || !out || cap == 0) return -1;
	if (ascii_ncasecmp(enum_name, "Enum.", 5) == 0) enum_name += 5;
	if (!is_valid_ident(enum_name)) return -1;
	int w = snprintf(out, cap, "%s/reference/engine/enums/%s.md", HW_RBX_DOCS_BASE_URL, enum_name);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

int hw_rbx_docs_build_wiki_search_url(const char *query, int limit, char *out, size_t cap) {
	if (!query || !query[0] || !out || cap == 0) return -1;
	if (limit <= 0) limit = HW_RBX_DOCS_DEFAULT_LIMIT;
	if (limit > HW_RBX_DOCS_MAX_LIMIT) limit = HW_RBX_DOCS_MAX_LIMIT;
	char enc[512];
	if (url_encode(query, enc, sizeof(enc)) != 0) return -1;
	int w = snprintf(out, cap, "%s?action=query&list=search&srsearch=%s&srlimit=%d&format=json&formatversion=2",
	                 HW_RBX_DOCS_WIKI_API, enc, limit);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

int hw_rbx_docs_build_wiki_parse_url(const char *title, char *out, size_t cap) {
	if (!title || !title[0] || !out || cap == 0) return -1;
	char enc[512];
	if (url_encode(title, enc, sizeof(enc)) != 0) return -1;
	int w = snprintf(out, cap,
	                 "%s?action=parse&page=%s&prop=wikitext%%7Ccategories%%7Cdisplaytitle&redirects=1&format=json&"
	                 "formatversion=2",
	                 HW_RBX_DOCS_WIKI_API, enc);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

// ---- Resilient SHA-256 disk cache -------------------------------------------------------------

int hw_rbx_docs_cache_key(const char *prefix, const char *key, char *out, size_t cap) {
	if (!prefix || !prefix[0] || !key || !key[0] || !out || cap == 0) return -1;
	char safe_prefix[24];
	size_t pn = 0;
	for (const char *p = prefix; *p && pn + 1 < sizeof(safe_prefix); p++) {
		unsigned char c = (unsigned char)*p;
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			safe_prefix[pn++] = (char)c;
		} else if (c >= 'A' && c <= 'Z') {
			safe_prefix[pn++] = (char)tolower(c);
		}
	}
	if (pn == 0) return -1;
	safe_prefix[pn] = '\0';

	char hex[65];
	sha256_hex(key, strlen(key), hex);
	int w = snprintf(out, cap, "%s_%s.cache", safe_prefix, hex);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

int hw_rbx_docs_resolve_cache_dir(const hw_rbx_docs_opts *opts, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	if (opts && opts->cache_dir && opts->cache_dir[0]) {
		int w = snprintf(out, cap, "%s", opts->cache_dir);
		return (w > 0 && (size_t)w < cap) ? 0 : -1;
	}
	const char *env = getenv("HOLYWISP_ROBLOX_DOCS_CACHE_DIR");
	if (env && env[0]) {
		int w = snprintf(out, cap, "%s", env);
		return (w > 0 && (size_t)w < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) home = "/tmp";
	int w = snprintf(out, cap, "%s/.cache/holywisp/roblox-docs", home);
	return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

static int mkdir_p(const char *path) {
	char tmp[PATH_MAX];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, path, len + 1);
	for (size_t i = 1; i < len; i++) {
		if (tmp[i] == '/') {
			tmp[i] = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			tmp[i] = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int is_safe_cache_filename(const char *name) {
	if (!name || !name[0]) return 0;
	if (strstr(name, "..") != NULL) return 0;
	for (const char *p = name; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '/' || c == '\\' || c <= 0x20 || c >= 0x7F) return 0;
	}
	return 1;
}

int hw_rbx_docs_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len, uint64_t now_s) {
	if (!cache_dir || !cache_dir[0] || !is_safe_cache_filename(filename) || (!data && len > 0)) return -1;
	if (mkdir_p(cache_dir) != 0) return -1;

	static _Atomic uint64_t seq = 0;
	uint64_t id = ++seq;

	char final_path[PATH_MAX];
	char tmp_path[PATH_MAX];
	int w1 = snprintf(final_path, sizeof(final_path), "%s/%s", cache_dir, filename);
	int w2 = snprintf(tmp_path, sizeof(tmp_path), "%s/.%s.tmp.%ld.%llu", cache_dir, filename, (long)getpid(),
	                  (unsigned long long)id);
	if (w1 <= 0 || (size_t)w1 >= sizeof(final_path) || w2 <= 0 || (size_t)w2 >= sizeof(tmp_path)) return -1;

	char hex[65];
	sha256_hex(data ? data : "", len, hex);

	char hdr[160];
	int hn = snprintf(hdr, sizeof(hdr), "%s %llu %zu %s\n", RBX_CACHE_MAGIC, (unsigned long long)now_s, len, hex);
	if (hn <= 0 || (size_t)hn >= sizeof(hdr)) return -1;

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return -1;

	size_t off = 0;
	while (off < (size_t)hn) {
		ssize_t r = write(fd, hdr + off, (size_t)hn - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR) continue;
			goto fail;
		}
		off += (size_t)r;
	}
	off = 0;
	while (off < len) {
		ssize_t r = write(fd, data + off, len - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR) continue;
			goto fail;
		}
		off += (size_t)r;
	}
	if (fsync(fd) != 0) goto fail;
	if (close(fd) != 0) {
		fd = -1;
		goto fail;
	}
	fd = -1;

	if (rename(tmp_path, final_path) != 0) goto fail;
	return 0;

fail:
	if (fd >= 0) close(fd);
	(void)unlink(tmp_path);
	return -1;
}

int hw_rbx_docs_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out) {
	if (!cache_dir || !cache_dir[0] || !is_safe_cache_filename(filename) || !out) return -1;

	char path[PATH_MAX];
	int w = snprintf(path, sizeof(path), "%s/%s", cache_dir, filename);
	if (w <= 0 || (size_t)w >= sizeof(path)) return -1;

	FILE *fp = fopen(path, "rb");
	if (!fp) return 0;

	char hdr[192];
	if (!fgets(hdr, sizeof(hdr), fp)) {
		fclose(fp);
		return 0;
	}

	char magic[16] = "";
	unsigned long long ts = 0;
	unsigned long long expected_len = 0;
	char expected_hex[65] = "";
	if (sscanf(hdr, "%15s %llu %llu %64s", magic, &ts, &expected_len, expected_hex) != 4 ||
	    strcmp(magic, RBX_CACHE_MAGIC) != 0 || strlen(expected_hex) != 64 || expected_len > RBX_MAX_RESP_BYTES) {
		fclose(fp);
		return 0;
	}

	if (ttl_s != UINT64_MAX && now_s > ts && (now_s - ts) > ttl_s) {
		fclose(fp);
		return 0;
	}

	size_t payload_len = (size_t)expected_len;
	char *payload = malloc(payload_len + 1);
	if (!payload) {
		fclose(fp);
		return 0;
	}
	size_t got = payload_len > 0 ? fread(payload, 1, payload_len, fp) : 0;
	int extra = fgetc(fp);
	fclose(fp);

	if (got != payload_len || extra != EOF) {
		free(payload);
		return 0;
	}
	payload[payload_len] = '\0';

	char actual_hex[65];
	sha256_hex(payload, payload_len, actual_hex);
	if (strcmp(actual_hex, expected_hex) != 0) {
		free(payload);
		return 0;
	}

	hw_buf_clear(out);
	if (hw_buf_append(out, payload, payload_len) != 0 || buf_nul_terminate(out) != 0) {
		free(payload);
		return 0;
	}
	free(payload);
	return 1;
}

// ---- HTTP fetch with cache --------------------------------------------------------------------

typedef struct rbx_write_ctx {
	hw_buf *buf;
	int overflow;
} rbx_write_ctx;

static size_t rbx_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	rbx_write_ctx *ctx = (rbx_write_ctx *)userdata;
	size_t n = size * nmemb;
	if (n == 0) return 0;
	if (ctx->buf->len + n > RBX_MAX_RESP_BYTES) {
		ctx->overflow = 1;
		return 0;
	}
	if (hw_buf_append(ctx->buf, ptr, n) != 0) {
		ctx->overflow = 1;
		return 0;
	}
	return n;
}

static int rbx_http_get_cached(const hw_rbx_docs_opts *opts, const char *prefix, const char *url, uint64_t default_ttl,
                               long default_timeout, hw_buf *out, long *out_status, char *err, size_t err_cap) {
	if (out_status) *out_status = 0;
	char cache_dir[PATH_MAX];
	char cache_file[HW_RBX_DOCS_CACHE_KEY_LEN];
	int have_cache = (hw_rbx_docs_resolve_cache_dir(opts, cache_dir, sizeof(cache_dir)) == 0 &&
	                  hw_rbx_docs_cache_key(prefix, url, cache_file, sizeof(cache_file)) == 0);

	uint64_t now_s = (uint64_t)time(NULL);
	uint64_t ttl_s = (opts && opts->ttl_s > 0) ? opts->ttl_s : default_ttl;
	int no_cache = (opts && opts->no_cache);

	if (have_cache && !no_cache) {
		int hit = hw_rbx_docs_cache_read(cache_dir, cache_file, ttl_s, now_s, out);
		if (hit == 1) {
			if (out_status) *out_status = 200;
			return 0;
		}
	}

	if (!rbx_curl_ready()) {
		set_err(err, err_cap, "libcurl could not be loaded via dlopen");
		return -1;
	}

	rbx_curl *c = g_rbx_curl.easy_init();
	if (!c) {
		set_err(err, err_cap, "curl_easy_init failed");
		return -1;
	}

	hw_buf_clear(out);
	rbx_write_ctx wctx = {.buf = out, .overflow = 0};
	long timeout_ms = (opts && opts->timeout_ms > 0) ? opts->timeout_ms : default_timeout;

	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_URL, url);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_USERAGENT, RBX_USER_AGENT);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_ACCEPT_ENCODING, "");
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_FOLLOWLOCATION, 1L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_MAXREDIRS, 5L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_NOSIGNAL, 1L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_CONNECTTIMEOUT_MS, 10000L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_TIMEOUT_MS, timeout_ms);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_WRITEFUNCTION, rbx_curl_write_cb);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_WRITEDATA, &wctx);

	int rc = g_rbx_curl.easy_perform(c);
	long status = 0;
	if (rc == 0) {
		(void)g_rbx_curl.easy_getinfo(c, RBX_CURLINFO_RESPONSE_CODE, &status);
	}
	g_rbx_curl.easy_cleanup(c);

	if (out_status) *out_status = status;

	if (rc != 0) {
		if (wctx.overflow) {
			set_err(err, err_cap, "response from %s exceeded %u bytes", url, RBX_MAX_RESP_BYTES);
		} else {
			set_err(err, err_cap, "HTTP request failed for %s: %s", url, g_rbx_curl.easy_strerror(rc));
		}
		return -1;
	}
	if (status < 200 || status >= 300) {
		set_err(err, err_cap, "HTTP %ld from %s", status, url);
		return -1;
	}
	if (buf_nul_terminate(out) != 0) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (have_cache) {
		(void)hw_rbx_docs_cache_write(cache_dir, cache_file, (const char *)out->data, out->len, now_s);
	}
	return 0;
}

// ---- Minimal zero-dependency JSON scanner -----------------------------------------------------

static const char *json_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *json_skip_str(const char *p) {
	if (!p || *p != '"') return NULL;
	p++;
	while (*p) {
		if (*p == '\\') {
			p++;
			if (!*p) return NULL;
			p++;
			continue;
		}
		if (*p == '"') return p + 1;
		p++;
	}
	return NULL;
}

static const char *json_skip_val(const char *p, int depth) {
	if (!p || depth > RBX_JSON_MAX_DEPTH) return NULL;
	p = json_ws(p);
	if (!*p) return NULL;
	if (*p == '"') return json_skip_str(p);
	if (*p == '{') {
		p = json_ws(p + 1);
		if (*p == '}') return p + 1;
		while (*p) {
			p = json_skip_str(p);
			if (!p) return NULL;
			p = json_ws(p);
			if (*p != ':') return NULL;
			p = json_skip_val(p + 1, depth + 1);
			if (!p) return NULL;
			p = json_ws(p);
			if (*p == ',') {
				p = json_ws(p + 1);
				continue;
			}
			if (*p == '}') return p + 1;
			return NULL;
		}
		return NULL;
	}
	if (*p == '[') {
		p = json_ws(p + 1);
		if (*p == ']') return p + 1;
		while (*p) {
			p = json_skip_val(p, depth + 1);
			if (!p) return NULL;
			p = json_ws(p);
			if (*p == ',') {
				p = json_ws(p + 1);
				continue;
			}
			if (*p == ']') return p + 1;
			return NULL;
		}
		return NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int json_read_str(const char *p, char *out, size_t cap) {
	if (!p || !out || cap == 0) return -1;
	p = json_ws(p);
	if (*p != '"') return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			if (!*p) return -1;
			char ch = *p++;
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
			else if (ch == 'u') {
				int h0 = p[0] ? hex_val(p[0]) : -1;
				int h1 = p[1] ? hex_val(p[1]) : -1;
				int h2 = p[2] ? hex_val(p[2]) : -1;
				int h3 = p[3] ? hex_val(p[3]) : -1;
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return -1;
				unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				p += 4;
				if (cp < 0x80) {
					if (o + 1 < cap) out[o++] = (char)cp;
				} else if (cp < 0x800) {
					if (o + 2 < cap) {
						out[o++] = (char)(0xC0 | (cp >> 6));
						out[o++] = (char)(0x80 | (cp & 0x3F));
					}
				} else {
					if (o + 3 < cap) {
						out[o++] = (char)(0xE0 | (cp >> 12));
						out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
						out[o++] = (char)(0x80 | (cp & 0x3F));
					}
				}
				continue;
			}
			if (o + 1 < cap) out[o++] = ch;
		} else {
			if (o + 1 < cap) out[o++] = *p;
			p++;
		}
	}
	if (*p != '"') return -1;
	out[o] = '\0';
	return 0;
}

static int json_read_str_buf(const char *p, hw_buf *out) {
	if (!p || !out) return -1;
	p = json_ws(p);
	if (*p != '"') return -1;
	p++;
	hw_buf_clear(out);
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			if (!*p) return -1;
			char ch = *p++;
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
			else if (ch == 'u') {
				int h0 = p[0] ? hex_val(p[0]) : -1;
				int h1 = p[1] ? hex_val(p[1]) : -1;
				int h2 = p[2] ? hex_val(p[2]) : -1;
				int h3 = p[3] ? hex_val(p[3]) : -1;
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return -1;
				unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				p += 4;
				if (cp < 0x80) {
					if (buf_putc(out, (char)cp) != 0) return -1;
				} else if (cp < 0x800) {
					if (buf_putc(out, (char)(0xC0 | (cp >> 6))) != 0 || buf_putc(out, (char)(0x80 | (cp & 0x3F))) != 0)
						return -1;
				} else {
					if (buf_putc(out, (char)(0xE0 | (cp >> 12))) != 0 ||
					    buf_putc(out, (char)(0x80 | ((cp >> 6) & 0x3F))) != 0 ||
					    buf_putc(out, (char)(0x80 | (cp & 0x3F))) != 0)
						return -1;
				}
				continue;
			}
			if (buf_putc(out, ch) != 0) return -1;
		} else {
			if (buf_putc(out, *p++) != 0) return -1;
		}
	}
	if (*p != '"') return -1;
	return buf_nul_terminate(out);
}

// Find a top-level key in the JSON object starting at `obj` ('{') and return pointer to its value.
static const char *json_obj_get(const char *obj, const char *key) {
	if (!obj || !key) return NULL;
	const char *p = json_ws(obj);
	if (*p != '{') return NULL;
	p = json_ws(p + 1);
	if (*p == '}') return NULL;
	char kbuf[128];
	while (*p) {
		if (*p != '"') return NULL;
		const char *kend = json_skip_str(p);
		if (!kend) return NULL;
		int match = (json_read_str(p, kbuf, sizeof(kbuf)) == 0 && strcmp(kbuf, key) == 0);
		p = json_ws(kend);
		if (*p != ':') return NULL;
		const char *val = json_ws(p + 1);
		if (match) return val;
		p = json_skip_val(val, 0);
		if (!p) return NULL;
		p = json_ws(p);
		if (*p == ',') {
			p = json_ws(p + 1);
			continue;
		}
		break;
	}
	return NULL;
}

static int json_obj_get_str(const char *obj, const char *key, char *out, size_t cap) {
	const char *v = json_obj_get(obj, key);
	if (!v) return -1;
	return json_read_str(v, out, cap);
}

static int json_obj_get_int(const char *obj, const char *key, long long *out) {
	const char *v = json_obj_get(obj, key);
	if (!v || !out) return -1;
	char *end = NULL;
	long long n = strtoll(v, &end, 10);
	if (end == v) return -1;
	*out = n;
	return 0;
}

static int json_obj_get_bool(const char *obj, const char *key, int *out) {
	const char *v = json_obj_get(obj, key);
	if (!v || !out) return -1;
	if (strncmp(v, "true", 4) == 0) {
		*out = 1;
		return 0;
	}
	if (strncmp(v, "false", 5) == 0) {
		*out = 0;
		return 0;
	}
	return -1;
}

// ---- Markdown frontmatter and section helpers -------------------------------------------------

static void md_extract_frontmatter_field(const char *md, const char *key, char *out, size_t cap) {
	if (!md || !key || !out || cap == 0) return;
	out[0] = '\0';
	if (strncmp(md, "---\n", 4) != 0 && strncmp(md, "---\r\n", 5) != 0) return;
	const char *p = strchr(md, '\n');
	if (!p) return;
	p++;
	size_t klen = strlen(key);
	while (*p) {
		if (strncmp(p, "---", 3) == 0 && (p[3] == '\n' || p[3] == '\r' || p[3] == '\0')) break;
		const char *eol = strchr(p, '\n');
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		if (llen > 0 && p[llen - 1] == '\r') llen--;
		if (llen > klen + 1 && strncmp(p, key, klen) == 0 && p[klen] == ':') {
			const char *v = p + klen + 1;
			size_t vlen = llen - (klen + 1);
			while (vlen > 0 && (*v == ' ' || *v == '\t')) {
				v++;
				vlen--;
			}
			if (vlen >= 2 && ((v[0] == '"' && v[vlen - 1] == '"') || (v[0] == '\'' && v[vlen - 1] == '\''))) {
				v++;
				vlen -= 2;
			}
			if (vlen >= cap) vlen = cap - 1;
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return;
		}
		if (!eol) break;
		p = eol + 1;
	}
}

static const char *md_skip_frontmatter(const char *md) {
	if (!md) return "";
	if (strncmp(md, "---\n", 4) != 0 && strncmp(md, "---\r\n", 5) != 0) return md;
	const char *p = strchr(md, '\n');
	if (!p) return md;
	p++;
	while (*p) {
		if (strncmp(p, "---", 3) == 0 && (p[3] == '\n' || p[3] == '\r' || p[3] == '\0')) {
			const char *eol = strchr(p, '\n');
			return eol ? eol + 1 : p + 3;
		}
		const char *eol = strchr(p, '\n');
		if (!eol) break;
		p = eol + 1;
	}
	return md;
}

static void md_extract_description(const char *md, char *out, size_t cap) {
	if (!md || !out || cap == 0) return;
	out[0] = '\0';
	const char *body = md_skip_frontmatter(md);
	const char *hdr = strstr(body, "\n## Description");
	if (!hdr && strncmp(body, "## Description", 14) == 0) hdr = body;
	if (!hdr) return;
	const char *p = strchr(hdr + 1, '\n');
	if (!p) return;
	p++;
	while (*p == '\n' || *p == '\r' || *p == ' ') p++;
	size_t o = 0;
	while (*p && o + 1 < cap) {
		if (*p == '\n' && (p[1] == '#' || (p[1] == '\n' && o > 0))) break;
		if (*p == '\r') {
			p++;
			continue;
		}
		out[o++] = (*p == '\n') ? ' ' : *p;
		p++;
	}
	while (o > 0 && out[o - 1] == ' ') o--;
	out[o] = '\0';
}

// Look up "| `ItemName` | value | Description |" in a Roblox enum Markdown page.
static void md_find_enum_item_desc(const char *md, const char *item_name, char *out, size_t cap) {
	if (!md || !item_name || !out || cap == 0) return;
	out[0] = '\0';
	char needle[160];
	snprintf(needle, sizeof(needle), "| `%s` |", item_name);
	const char *p = strstr(md, needle);
	if (!p) return;
	p += strlen(needle);
	// Skip the Value column up to the next '|'.
	const char *bar = strchr(p, '|');
	if (!bar) return;
	p = bar + 1;
	while (*p == ' ' || *p == '\t') p++;
	size_t o = 0;
	while (*p && *p != '|' && *p != '\n' && *p != '\r' && o + 1 < cap) {
		out[o++] = *p++;
	}
	while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t')) o--;
	out[o] = '\0';
}

// ---- Sitemap search (Creator Docs) ------------------------------------------------------------

typedef struct rbx_search_hit {
	char url[256];
	char slug[200];
	char title[128];
	char category[32];
	int score;
} rbx_search_hit;

static int is_locale_prefixed_doc(const char *slug) {
	// Match "xx-xx/" such as "id-id/", "ja-jp/", "zh-cn/" (skip non-English locales).
	return (strlen(slug) >= 6 && islower((unsigned char)slug[0]) && islower((unsigned char)slug[1]) && slug[2] == '-' &&
	        islower((unsigned char)slug[3]) && islower((unsigned char)slug[4]) && slug[5] == '/');
}

static void slug_to_title(const char *slug, char *title, size_t cap) {
	const char *base = strrchr(slug, '/');
	base = base ? base + 1 : slug;
	size_t o = 0;
	int cap_next = 1;
	for (const char *p = base; *p && o + 1 < cap; p++) {
		if (*p == '-' || *p == '_') {
			title[o++] = ' ';
			cap_next = 1;
		} else {
			title[o++] = cap_next ? (char)toupper((unsigned char)*p) : *p;
			cap_next = 0;
		}
	}
	title[o] = '\0';
}

static void slug_category(const char *slug, char *cat, size_t cap) {
	if (strncmp(slug, "reference/engine/classes/", 25) == 0) {
		snprintf(cat, cap, "class");
	} else if (strncmp(slug, "reference/engine/enums/", 23) == 0) {
		snprintf(cat, cap, "enum");
	} else if (strncmp(slug, "reference/engine/datatypes/", 27) == 0) {
		snprintf(cat, cap, "datatype");
	} else if (strncmp(slug, "reference/engine/libraries/", 27) == 0) {
		snprintf(cat, cap, "library");
	} else if (strncmp(slug, "reference/engine/", 17) == 0) {
		snprintf(cat, cap, "reference");
	} else if (strncmp(slug, "reference/cloud/", 16) == 0) {
		snprintf(cat, cap, "cloud");
	} else {
		snprintf(cat, cap, "guide");
	}
}

static int cmp_search_hits(const void *a, const void *b) {
	const rbx_search_hit *ha = (const rbx_search_hit *)a;
	const rbx_search_hit *hb = (const rbx_search_hit *)b;
	if (hb->score != ha->score) return hb->score - ha->score;
	size_t la = strlen(ha->slug);
	size_t lb = strlen(hb->slug);
	if (la != lb) return (la < lb) ? -1 : 1;
	return strcmp(ha->slug, hb->slug);
}

static int contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (ascii_ncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static int collect_sitemap_hits(const char *xml, const char *query, int limit, rbx_search_hit **out_hits,
                                size_t *out_count) {
	*out_hits = NULL;
	*out_count = 0;
	if (!xml || !query || !query[0]) return -1;
	if (limit <= 0) limit = HW_RBX_DOCS_DEFAULT_LIMIT;
	if (limit > HW_RBX_DOCS_MAX_LIMIT) limit = HW_RBX_DOCS_MAX_LIMIT;

	// Tokenize query into up to 8 lowercase words.
	char tokens[8][64];
	int ntok = 0;
	const char *qp = query;
	while (*qp && ntok < 8) {
		while (*qp && !isalnum((unsigned char)*qp)) qp++;
		if (!*qp) break;
		size_t tl = 0;
		while (*qp && isalnum((unsigned char)*qp) && tl + 1 < sizeof(tokens[0])) {
			tokens[ntok][tl++] = (char)tolower((unsigned char)*qp++);
		}
		tokens[ntok][tl] = '\0';
		if (tl > 0) ntok++;
	}
	if (ntok == 0) return -1;

	size_t cap = 64;
	size_t count = 0;
	rbx_search_hit *hits = calloc(cap, sizeof(*hits));
	if (!hits) return -1;

	const char *prefix = "https://create.roblox.com/docs/";
	size_t plen = strlen(prefix);
	const char *p = xml;

	while ((p = strstr(p, "<loc>")) != NULL) {
		p += 5;
		const char *end = strstr(p, "</loc>");
		if (!end) break;
		size_t ulen = (size_t)(end - p);
		if (ulen > plen && ulen < sizeof(hits[0].url) && strncmp(p, prefix, plen) == 0) {
			char slug[200];
			size_t slen = ulen - plen;
			if (slen < sizeof(slug)) {
				memcpy(slug, p + plen, slen);
				slug[slen] = '\0';
				if (!is_locale_prefixed_doc(slug)) {
					const char *base = strrchr(slug, '/');
					base = base ? base + 1 : slug;
					int matched = 0;
					int score = 0;
					for (int i = 0; i < ntok; i++) {
						if (ascii_casecmp(base, tokens[i]) == 0) {
							matched++;
							score += 100;
						} else if (contains_ci(base, tokens[i])) {
							matched++;
							score += 40;
						} else if (contains_ci(slug, tokens[i])) {
							matched++;
							score += 15;
						}
					}
					if (matched == ntok) {
						score += 50;
						if (strncmp(slug, "reference/engine/classes/", 25) == 0) score += 10;
						if (count == cap) {
							size_t ncap = cap * 2;
							rbx_search_hit *tmp = realloc(hits, ncap * sizeof(*hits));
							if (!tmp) {
								free(hits);
								return -1;
							}
							hits = tmp;
							cap = ncap;
						}
						rbx_search_hit *h = &hits[count++];
						memcpy(h->url, p, ulen);
						h->url[ulen] = '\0';
						memcpy(h->slug, slug, slen + 1);
						slug_to_title(slug, h->title, sizeof(h->title));
						slug_category(slug, h->category, sizeof(h->category));
						h->score = score;
					}
				}
			}
		}
		p = end + 6;
	}

	if (count > 1) qsort(hits, count, sizeof(*hits), cmp_search_hits);
	if (count > (size_t)limit) count = (size_t)limit;
	*out_hits = hits;
	*out_count = count;
	return 0;
}

int hw_rbx_docs_parse_sitemap_search(const char *xml, const char *query, int limit, int as_json, hw_buf *out, char *err,
                                     size_t err_cap) {
	if (!xml || !query || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	rbx_search_hit *hits = NULL;
	size_t count = 0;
	if (collect_sitemap_hits(xml, query, limit, &hits, &count) != 0) {
		set_err(err, err_cap, "failed to search sitemap");
		return -1;
	}

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"source\":\"creator\",\"query\":");
		buf_json_str(out, query);
		buf_printf(out, ",\"count\":%zu,\"results\":[", count);
		for (size_t i = 0; i < count; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_puts(out, "{\"title\":");
			buf_json_str(out, hits[i].title);
			buf_puts(out, ",\"category\":");
			buf_json_str(out, hits[i].category);
			buf_puts(out, ",\"slug\":");
			buf_json_str(out, hits[i].slug);
			buf_puts(out, ",\"url\":");
			buf_json_str(out, hits[i].url);
			buf_puts(out, ",\"source\":\"creator\"}");
		}
		buf_puts(out, "]}\n");
	} else {
		buf_printf(out, "Creator Docs search for \"%s\" (%zu results):\n", query, count);
		for (size_t i = 0; i < count; i++) {
			buf_printf(out, "  %zu. [%s] %s\n     %s\n", i + 1, hits[i].category, hits[i].title, hits[i].url);
		}
		if (count == 0) buf_puts(out, "  (no matches)\n");
	}
	free(hits);
	return buf_nul_terminate(out);
}

// ---- API-Dump.json class parser ---------------------------------------------------------------

typedef struct rbx_class_index {
	char name[96];
	char superclass[96];
	const char *obj;
} rbx_class_index;

typedef struct rbx_member_info {
	char name[96];
	char defined_in[96];
	char member_type[24];
	char category[48];
	char value_type[96];
	char return_type[96];
	char params[256];
	char security[96];
	char serialization[64];
	char thread_safety[32];
	char tags[192];
	int deprecated;
} rbx_member_info;

static void parse_tags_array(const char *arr, char *out, size_t cap, int *deprecated) {
	out[0] = '\0';
	if (deprecated) *deprecated = 0;
	if (!arr) return;
	const char *p = json_ws(arr);
	if (*p != '[') return;
	p = json_ws(p + 1);
	size_t o = 0;
	while (*p && *p != ']') {
		/* 80 bytes holds "Preferred:" (10) + pref (up to 63) + NUL without truncating. */
		char tag[80] = "";
		if (*p == '"') {
			(void)json_read_str(p, tag, sizeof(tag));
		} else if (*p == '{') {
			char pref[64] = "";
			if (json_obj_get_str(p, "PreferredDescriptorName", pref, sizeof(pref)) == 0) {
				snprintf(tag, sizeof(tag), "Preferred:%s", pref);
			}
		}
		if (tag[0]) {
			if (strcmp(tag, "Deprecated") == 0 && deprecated) *deprecated = 1;
			if (o > 0 && o + 2 < cap) {
				out[o++] = ',';
				out[o++] = ' ';
			}
			size_t tl = strlen(tag);
			if (o + tl < cap) {
				memcpy(out + o, tag, tl);
				o += tl;
			}
			out[o] = '\0';
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}
}

static void parse_type_field(const char *val, char *out, size_t cap) {
	out[0] = '\0';
	if (!val) return;
	val = json_ws(val);
	if (*val == '{') {
		(void)json_obj_get_str(val, "Name", out, cap);
	} else if (*val == '[') {
		const char *p = json_ws(val + 1);
		size_t o = 0;
		while (*p && *p != ']') {
			char tname[64] = "";
			if (*p == '{') (void)json_obj_get_str(p, "Name", tname, sizeof(tname));
			if (tname[0]) {
				if (o > 0 && o + 2 < cap) {
					out[o++] = ',';
					out[o++] = ' ';
				}
				size_t tl = strlen(tname);
				if (o + tl < cap) {
					memcpy(out + o, tname, tl);
					o += tl;
				}
				out[o] = '\0';
			}
			p = json_skip_val(p, 0);
			if (!p) break;
			p = json_ws(p);
			if (*p == ',') p = json_ws(p + 1);
		}
	}
}

static void parse_params_array(const char *arr, char *out, size_t cap) {
	out[0] = '\0';
	if (!arr) return;
	const char *p = json_ws(arr);
	if (*p != '[') return;
	p = json_ws(p + 1);
	size_t o = 0;
	while (*p && *p != ']') {
		if (*p == '{') {
			char pname[64] = "";
			char ptype[64] = "";
			(void)json_obj_get_str(p, "Name", pname, sizeof(pname));
			parse_type_field(json_obj_get(p, "Type"), ptype, sizeof(ptype));
			char item[140];
			if (pname[0] && ptype[0]) {
				snprintf(item, sizeof(item), "%s: %s", pname, ptype);
			} else if (pname[0]) {
				snprintf(item, sizeof(item), "%s", pname);
			} else {
				snprintf(item, sizeof(item), "%s", ptype);
			}
			if (item[0]) {
				if (o > 0 && o + 2 < cap) {
					out[o++] = ',';
					out[o++] = ' ';
				}
				size_t il = strlen(item);
				if (o + il < cap) {
					memcpy(out + o, item, il);
					o += il;
				}
				out[o] = '\0';
			}
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}
}

static void parse_security_field(const char *val, char *out, size_t cap) {
	out[0] = '\0';
	if (!val) return;
	val = json_ws(val);
	if (*val == '"') {
		(void)json_read_str(val, out, cap);
	} else if (*val == '{') {
		char rd[48] = "";
		char wr[48] = "";
		(void)json_obj_get_str(val, "Read", rd, sizeof(rd));
		(void)json_obj_get_str(val, "Write", wr, sizeof(wr));
		if (rd[0] && wr[0]) {
			snprintf(out, cap, "Read:%s, Write:%s", rd, wr);
		} else if (rd[0]) {
			snprintf(out, cap, "Read:%s", rd);
		} else if (wr[0]) {
			snprintf(out, cap, "Write:%s", wr);
		}
	}
}

static void parse_serialization_field(const char *val, char *out, size_t cap) {
	out[0] = '\0';
	if (!val) return;
	val = json_ws(val);
	if (*val != '{') return;
	int can_load = 0;
	int can_save = 0;
	int has_l = (json_obj_get_bool(val, "CanLoad", &can_load) == 0);
	int has_s = (json_obj_get_bool(val, "CanSave", &can_save) == 0);
	if (has_l || has_s) {
		snprintf(out, cap, "CanLoad:%s, CanSave:%s", can_load ? "true" : "false", can_save ? "true" : "false");
	}
}

static int collect_class_members(const char *class_obj, const char *defined_in, rbx_member_info **list, size_t *count,
                                 size_t *cap) {
	const char *marr = json_obj_get(class_obj, "Members");
	if (!marr) return 0;
	const char *p = json_ws(marr);
	if (*p != '[') return 0;
	p = json_ws(p + 1);
	while (*p && *p != ']') {
		if (*p == '{') {
			if (*count == *cap) {
				size_t ncap = (*cap == 0) ? 32 : (*cap * 2);
				rbx_member_info *tmp = realloc(*list, ncap * sizeof(*tmp));
				if (!tmp) return -1;
				*list = tmp;
				*cap = ncap;
			}
			rbx_member_info *m = &(*list)[(*count)++];
			memset(m, 0, sizeof(*m));
			snprintf(m->defined_in, sizeof(m->defined_in), "%s", defined_in);
			(void)json_obj_get_str(p, "Name", m->name, sizeof(m->name));
			(void)json_obj_get_str(p, "MemberType", m->member_type, sizeof(m->member_type));
			(void)json_obj_get_str(p, "Category", m->category, sizeof(m->category));
			(void)json_obj_get_str(p, "ThreadSafety", m->thread_safety, sizeof(m->thread_safety));
			parse_type_field(json_obj_get(p, "ValueType"), m->value_type, sizeof(m->value_type));
			parse_type_field(json_obj_get(p, "ReturnType"), m->return_type, sizeof(m->return_type));
			parse_params_array(json_obj_get(p, "Parameters"), m->params, sizeof(m->params));
			parse_security_field(json_obj_get(p, "Security"), m->security, sizeof(m->security));
			parse_serialization_field(json_obj_get(p, "Serialization"), m->serialization, sizeof(m->serialization));
			parse_tags_array(json_obj_get(p, "Tags"), m->tags, sizeof(m->tags), &m->deprecated);
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}
	return 0;
}

static void emit_members_json(hw_buf *out, const rbx_member_info *members, size_t count, const char *member_type) {
	buf_putc(out, '[');
	int first = 1;
	for (size_t i = 0; i < count; i++) {
		if (strcmp(members[i].member_type, member_type) != 0) continue;
		if (!first) buf_putc(out, ',');
		first = 0;
		buf_puts(out, "{\"name\":");
		buf_json_str(out, members[i].name);
		buf_puts(out, ",\"definedIn\":");
		buf_json_str(out, members[i].defined_in);
		if (members[i].value_type[0]) {
			buf_puts(out, ",\"valueType\":");
			buf_json_str(out, members[i].value_type);
		}
		if (members[i].category[0]) {
			buf_puts(out, ",\"category\":");
			buf_json_str(out, members[i].category);
		}
		if (members[i].params[0]) {
			buf_puts(out, ",\"parameters\":");
			buf_json_str(out, members[i].params);
		}
		if (members[i].return_type[0]) {
			buf_puts(out, ",\"returnType\":");
			buf_json_str(out, members[i].return_type);
		}
		if (members[i].security[0]) {
			buf_puts(out, ",\"security\":");
			buf_json_str(out, members[i].security);
		}
		if (members[i].serialization[0]) {
			buf_puts(out, ",\"serialization\":");
			buf_json_str(out, members[i].serialization);
		}
		if (members[i].thread_safety[0]) {
			buf_puts(out, ",\"threadSafety\":");
			buf_json_str(out, members[i].thread_safety);
		}
		if (members[i].tags[0]) {
			buf_puts(out, ",\"tags\":");
			buf_json_str(out, members[i].tags);
		}
		buf_printf(out, ",\"deprecated\":%s}", members[i].deprecated ? "true" : "false");
	}
	buf_putc(out, ']');
}

static void emit_members_text(hw_buf *out, const char *heading, const rbx_member_info *members, size_t count,
                              const char *member_type) {
	size_t n = 0;
	for (size_t i = 0; i < count; i++) {
		if (strcmp(members[i].member_type, member_type) == 0) n++;
	}
	if (n == 0) return;
	buf_printf(out, "\n%s (%zu):\n", heading, n);
	for (size_t i = 0; i < count; i++) {
		const rbx_member_info *m = &members[i];
		if (strcmp(m->member_type, member_type) != 0) continue;
		if (strcmp(member_type, "Property") == 0) {
			buf_printf(out, "  - %s: %s", m->name, m->value_type[0] ? m->value_type : "any");
		} else if (strcmp(member_type, "Event") == 0) {
			buf_printf(out, "  - %s(%s)", m->name, m->params);
		} else {
			buf_printf(out, "  - %s(%s) -> %s", m->name, m->params, m->return_type[0] ? m->return_type : "void");
		}
		if (m->security[0] && strcmp(m->security, "None") != 0 && strcmp(m->security, "Read:None, Write:None") != 0) {
			buf_printf(out, " [sec: %s]", m->security);
		}
		if (m->serialization[0]) {
			buf_printf(out, " [%s]", m->serialization);
		}
		if (m->tags[0]) {
			buf_printf(out, " [tags: %s]", m->tags);
		}
		buf_putc(out, '\n');
	}
}

int hw_rbx_docs_parse_class_dump(const char *dump_json, const char *class_name, const char *doc_md,
                                 int include_inherited, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!dump_json || !class_name || !class_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	const char *classes = json_obj_get(dump_json, "Classes");
	if (!classes || *json_ws(classes) != '[') {
		set_err(err, err_cap, "API-Dump.json missing Classes array");
		return -1;
	}

	// Index all classes for fast lookup and superclass chain resolution.
	size_t idx_cap = 128;
	size_t idx_len = 0;
	rbx_class_index *idx = calloc(idx_cap, sizeof(*idx));
	if (!idx) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	const char *p = json_ws(classes + 1);
	while (*p && *p != ']') {
		if (*p == '{') {
			if (idx_len == idx_cap) {
				size_t ncap = idx_cap * 2;
				rbx_class_index *tmp = realloc(idx, ncap * sizeof(*idx));
				if (!tmp) {
					free(idx);
					set_err(err, err_cap, "out of memory");
					return -1;
				}
				idx = tmp;
				idx_cap = ncap;
			}
			rbx_class_index *ci = &idx[idx_len];
			ci->name[0] = '\0';
			ci->superclass[0] = '\0';
			ci->obj = p;
			(void)json_obj_get_str(p, "Name", ci->name, sizeof(ci->name));
			(void)json_obj_get_str(p, "Superclass", ci->superclass, sizeof(ci->superclass));
			if (ci->name[0]) idx_len++;
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}

	ssize_t found = -1;
	for (size_t i = 0; i < idx_len; i++) {
		if (strcmp(idx[i].name, class_name) == 0) {
			found = (ssize_t)i;
			break;
		}
	}
	if (found < 0) {
		for (size_t i = 0; i < idx_len; i++) {
			if (ascii_casecmp(idx[i].name, class_name) == 0) {
				found = (ssize_t)i;
				break;
			}
		}
	}
	if (found < 0) {
		free(idx);
		set_err(err, err_cap, "class not found in API-Dump.json: %s", class_name);
		return -1;
	}

	// Build inheritance chain from target up to root.
	size_t chain[32];
	size_t chain_len = 0;
	ssize_t cur = found;
	while (cur >= 0 && chain_len < 32) {
		int cycle = 0;
		for (size_t j = 0; j < chain_len; j++) {
			if (chain[j] == (size_t)cur) {
				cycle = 1;
				break;
			}
		}
		if (cycle) break;
		chain[chain_len++] = (size_t)cur;
		const char *sup = idx[cur].superclass;
		if (!sup[0] || strcmp(sup, "<<<ROOT>>>") == 0) break;
		cur = -1;
		for (size_t i = 0; i < idx_len; i++) {
			if (strcmp(idx[i].name, sup) == 0) {
				cur = (ssize_t)i;
				break;
			}
		}
	}

	const rbx_class_index *target = &idx[found];
	char mem_cat[64] = "";
	char class_tags[192] = "";
	int class_deprecated = 0;
	(void)json_obj_get_str(target->obj, "MemoryCategory", mem_cat, sizeof(mem_cat));
	parse_tags_array(json_obj_get(target->obj, "Tags"), class_tags, sizeof(class_tags), &class_deprecated);

	char summary[512] = "";
	char description[1024] = "";
	if (doc_md && doc_md[0]) {
		md_extract_frontmatter_field(doc_md, "summary", summary, sizeof(summary));
		md_extract_description(doc_md, description, sizeof(description));
	}

	rbx_member_info *members = NULL;
	size_t m_count = 0;
	size_t m_cap = 0;
	size_t limit_chain = include_inherited ? chain_len : 1;
	for (size_t i = 0; i < limit_chain; i++) {
		if (collect_class_members(idx[chain[i]].obj, idx[chain[i]].name, &members, &m_count, &m_cap) != 0) {
			free(members);
			free(idx);
			set_err(err, err_cap, "out of memory collecting members");
			return -1;
		}
	}

	char doc_url[256] = "";
	(void)hw_rbx_docs_build_class_doc_url(target->name, doc_url, sizeof(doc_url));

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"name\":");
		buf_json_str(out, target->name);
		buf_puts(out, ",\"apiVersion\":");
		buf_json_str(out, HW_RBX_DOCS_API_DUMP_VERSION);
		buf_puts(out, ",\"superclass\":");
		buf_json_str(out, target->superclass);
		buf_puts(out, ",\"memoryCategory\":");
		buf_json_str(out, mem_cat);
		buf_puts(out, ",\"tags\":");
		buf_json_str(out, class_tags);
		buf_printf(out, ",\"deprecated\":%s", class_deprecated ? "true" : "false");
		buf_puts(out, ",\"summary\":");
		buf_json_str(out, summary);
		buf_puts(out, ",\"description\":");
		buf_json_str(out, description);
		buf_puts(out, ",\"docUrl\":");
		buf_json_str(out, doc_url);
		buf_puts(out, ",\"inheritance\":[");
		for (size_t i = 0; i < chain_len; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_json_str(out, idx[chain[i]].name);
		}
		buf_puts(out, "],\"properties\":");
		emit_members_json(out, members, m_count, "Property");
		buf_puts(out, ",\"methods\":");
		emit_members_json(out, members, m_count, "Function");
		buf_puts(out, ",\"events\":");
		emit_members_json(out, members, m_count, "Event");
		buf_puts(out, ",\"callbacks\":");
		emit_members_json(out, members, m_count, "Callback");
		buf_puts(out, "}\n");
	} else {
		buf_printf(out, "Class: %s (API %s)\n", target->name, HW_RBX_DOCS_API_DUMP_VERSION);
		if (summary[0]) buf_printf(out, "Summary: %s\n", summary);
		if (description[0]) buf_printf(out, "Description: %s\n", description);
		buf_puts(out, "Inheritance: ");
		for (size_t i = 0; i < chain_len; i++) {
			if (i > 0) buf_puts(out, " -> ");
			buf_puts(out, idx[chain[i]].name);
		}
		buf_putc(out, '\n');
		if (mem_cat[0]) buf_printf(out, "MemoryCategory: %s\n", mem_cat);
		if (class_tags[0]) buf_printf(out, "Tags: %s\n", class_tags);
		if (class_deprecated) buf_puts(out, "Deprecated: true\n");
		if (doc_url[0]) buf_printf(out, "Docs: %s\n", doc_url);
		emit_members_text(out, "Properties", members, m_count, "Property");
		emit_members_text(out, "Methods", members, m_count, "Function");
		emit_members_text(out, "Events", members, m_count, "Event");
		emit_members_text(out, "Callbacks", members, m_count, "Callback");
	}

	free(members);
	free(idx);
	return buf_nul_terminate(out);
}

// ---- API-Dump.json enum parser ----------------------------------------------------------------

typedef struct rbx_enum_item {
	char name[96];
	long long value;
	char tags[128];
	int deprecated;
	char desc[256];
} rbx_enum_item;

int hw_rbx_docs_parse_enum_dump(const char *dump_json, const char *enum_name, const char *doc_md, int as_json,
                                hw_buf *out, char *err, size_t err_cap) {
	if (!dump_json || !enum_name || !enum_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	const char *clean_name = enum_name;
	if (ascii_ncasecmp(clean_name, "Enum.", 5) == 0) clean_name += 5;
	if (!clean_name[0]) {
		set_err(err, err_cap, "empty enum name");
		return -1;
	}

	const char *enums = json_obj_get(dump_json, "Enums");
	if (!enums || *json_ws(enums) != '[') {
		set_err(err, err_cap, "API-Dump.json missing Enums array");
		return -1;
	}

	const char *exact = NULL;
	const char *ci_match = NULL;
	char matched_name[96] = "";
	const char *p = json_ws(enums + 1);
	while (*p && *p != ']') {
		if (*p == '{') {
			char nm[96] = "";
			if (json_obj_get_str(p, "Name", nm, sizeof(nm)) == 0) {
				if (strcmp(nm, clean_name) == 0) {
					exact = p;
					snprintf(matched_name, sizeof(matched_name), "%s", nm);
					break;
				}
				if (!ci_match && ascii_casecmp(nm, clean_name) == 0) {
					ci_match = p;
					snprintf(matched_name, sizeof(matched_name), "%s", nm);
				}
			}
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}

	const char *target = exact ? exact : ci_match;
	if (!target) {
		set_err(err, err_cap, "enum not found in API-Dump.json: %s", clean_name);
		return -1;
	}

	const char *items_arr = json_obj_get(target, "Items");
	if (!items_arr || *json_ws(items_arr) != '[') {
		set_err(err, err_cap, "enum %s missing Items array", matched_name);
		return -1;
	}

	size_t cap = 32;
	size_t count = 0;
	rbx_enum_item *items = calloc(cap, sizeof(*items));
	if (!items) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	p = json_ws(items_arr + 1);
	while (*p && *p != ']') {
		if (*p == '{') {
			if (count == cap) {
				size_t ncap = cap * 2;
				rbx_enum_item *tmp = realloc(items, ncap * sizeof(*items));
				if (!tmp) {
					free(items);
					set_err(err, err_cap, "out of memory");
					return -1;
				}
				items = tmp;
				cap = ncap;
			}
			rbx_enum_item *it = &items[count++];
			memset(it, 0, sizeof(*it));
			(void)json_obj_get_str(p, "Name", it->name, sizeof(it->name));
			(void)json_obj_get_int(p, "Value", &it->value);
			parse_tags_array(json_obj_get(p, "Tags"), it->tags, sizeof(it->tags), &it->deprecated);
			if (doc_md && doc_md[0] && it->name[0]) {
				md_find_enum_item_desc(doc_md, it->name, it->desc, sizeof(it->desc));
			}
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}

	char summary[512] = "";
	char description[1024] = "";
	if (doc_md && doc_md[0]) {
		md_extract_frontmatter_field(doc_md, "summary", summary, sizeof(summary));
		md_extract_description(doc_md, description, sizeof(description));
	}
	char doc_url[256] = "";
	(void)hw_rbx_docs_build_enum_doc_url(matched_name, doc_url, sizeof(doc_url));

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"name\":");
		buf_json_str(out, matched_name);
		buf_puts(out, ",\"apiVersion\":");
		buf_json_str(out, HW_RBX_DOCS_API_DUMP_VERSION);
		buf_puts(out, ",\"summary\":");
		buf_json_str(out, summary);
		buf_puts(out, ",\"description\":");
		buf_json_str(out, description);
		buf_puts(out, ",\"docUrl\":");
		buf_json_str(out, doc_url);
		buf_printf(out, ",\"count\":%zu,\"items\":[", count);
		for (size_t i = 0; i < count; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_puts(out, "{\"name\":");
			buf_json_str(out, items[i].name);
			buf_printf(out, ",\"value\":%lld", items[i].value);
			if (items[i].desc[0]) {
				buf_puts(out, ",\"description\":");
				buf_json_str(out, items[i].desc);
			}
			if (items[i].tags[0]) {
				buf_puts(out, ",\"tags\":");
				buf_json_str(out, items[i].tags);
			}
			buf_printf(out, ",\"deprecated\":%s}", items[i].deprecated ? "true" : "false");
		}
		buf_puts(out, "]}\n");
	} else {
		buf_printf(out, "Enum.%s (%zu items, API %s)\n", matched_name, count, HW_RBX_DOCS_API_DUMP_VERSION);
		if (summary[0]) buf_printf(out, "Summary: %s\n", summary);
		if (description[0]) buf_printf(out, "Description: %s\n", description);
		if (doc_url[0]) buf_printf(out, "Docs: %s\n", doc_url);
		buf_puts(out, "\nItems:\n");
		for (size_t i = 0; i < count; i++) {
			buf_printf(out, "  - %s = %lld", items[i].name, items[i].value);
			if (items[i].desc[0]) buf_printf(out, ": %s", items[i].desc);
			if (items[i].tags[0]) buf_printf(out, " [%s]", items[i].tags);
			buf_putc(out, '\n');
		}
	}

	free(items);
	return buf_nul_terminate(out);
}

// ---- Creator Docs Markdown page parser --------------------------------------------------------

int hw_rbx_docs_parse_doc_md(const char *md, const char *url, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!md || !md[0] || !out) {
		set_err(err, err_cap, "empty documentation content");
		return -1;
	}
	char title[256] = "";
	char summary[512] = "";
	char doc_type[64] = "";
	char updated[64] = "";

	md_extract_frontmatter_field(md, "title", title, sizeof(title));
	if (!title[0]) md_extract_frontmatter_field(md, "name", title, sizeof(title));
	md_extract_frontmatter_field(md, "summary", summary, sizeof(summary));
	if (!summary[0]) md_extract_frontmatter_field(md, "description", summary, sizeof(summary));
	md_extract_frontmatter_field(md, "type", doc_type, sizeof(doc_type));
	md_extract_frontmatter_field(md, "last_updated", updated, sizeof(updated));

	const char *body = md_skip_frontmatter(md);
	while (*body == '\n' || *body == '\r') body++;

	// Collect headings (# .. ####).
	char headings[64][128];
	int h_count = 0;
	const char *p = body;
	int in_code = 0;
	while (*p) {
		const char *eol = strchr(p, '\n');
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		if (llen > 0 && p[llen - 1] == '\r') llen--;
		if (llen >= 3 && strncmp(p, "```", 3) == 0) {
			in_code = !in_code;
		} else if (!in_code && llen > 2 && p[0] == '#') {
			size_t hashes = 0;
			while (hashes < llen && p[hashes] == '#') hashes++;
			if (hashes >= 1 && hashes <= 4 && hashes < llen && p[hashes] == ' ') {
				const char *ht = p + hashes + 1;
				size_t hlen = llen - (hashes + 1);
				if (!title[0] && hashes == 1) {
					size_t cp = hlen < sizeof(title) - 1 ? hlen : sizeof(title) - 1;
					memcpy(title, ht, cp);
					title[cp] = '\0';
				}
				if (h_count < 64) {
					size_t cp = hlen < sizeof(headings[0]) - 1 ? hlen : sizeof(headings[0]) - 1;
					memcpy(headings[h_count], ht, cp);
					headings[h_count][cp] = '\0';
					h_count++;
				}
			}
		}
		if (!eol) break;
		p = eol + 1;
	}

	size_t blen = strlen(body);
	int truncated = 0;
	size_t emit_len = blen;
	if (emit_len > RBX_DOC_BODY_CAP) {
		emit_len = RBX_DOC_BODY_CAP;
		while (emit_len > 0 && body[emit_len] != '\n') emit_len--;
		if (emit_len == 0) emit_len = RBX_DOC_BODY_CAP;
		truncated = 1;
	}
	char *trimmed = malloc(emit_len + 1);
	if (!trimmed) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	memcpy(trimmed, body, emit_len);
	trimmed[emit_len] = '\0';

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"title\":");
		buf_json_str(out, title);
		buf_puts(out, ",\"url\":");
		buf_json_str(out, url ? url : "");
		buf_puts(out, ",\"type\":");
		buf_json_str(out, doc_type);
		buf_puts(out, ",\"lastUpdated\":");
		buf_json_str(out, updated);
		buf_puts(out, ",\"summary\":");
		buf_json_str(out, summary);
		buf_puts(out, ",\"headings\":[");
		for (int i = 0; i < h_count; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_json_str(out, headings[i]);
		}
		buf_printf(out, "],\"truncated\":%s,\"body\":", truncated ? "true" : "false");
		buf_json_str(out, trimmed);
		buf_puts(out, "}\n");
	} else {
		buf_printf(out, "Title: %s\n", title[0] ? title : "(untitled)");
		if (url && url[0]) buf_printf(out, "URL: %s\n", url);
		if (doc_type[0]) buf_printf(out, "Type: %s\n", doc_type);
		if (updated[0]) buf_printf(out, "Updated: %s\n", updated);
		if (summary[0]) buf_printf(out, "Summary: %s\n", summary);
		if (h_count > 0) {
			buf_puts(out, "\nHeadings:\n");
			for (int i = 0; i < h_count; i++) {
				buf_printf(out, "  - %s\n", headings[i]);
			}
		}
		buf_puts(out, "\nContent:\n");
		buf_puts(out, trimmed);
		if (truncated)
			buf_puts(out, "\n... (truncated)\n");
		else
			buf_putc(out, '\n');
	}

	free(trimmed);
	return buf_nul_terminate(out);
}

// ---- Community Wiki (roblox.fandom.com MediaWiki API) parsers ---------------------------------

typedef struct rbx_wiki_hit {
	char title[192];
	char url[256];
	char snippet[256];
	long long pageid;
	long long wordcount;
} rbx_wiki_hit;

static void strip_html_tags(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	dst[0] = '\0';
	if (!src) return;
	size_t o = 0;
	int in_tag = 0;
	for (const char *p = src; *p && o + 1 < cap; p++) {
		if (*p == '<') {
			in_tag = 1;
			continue;
		}
		if (*p == '>') {
			in_tag = 0;
			continue;
		}
		if (!in_tag) dst[o++] = *p;
	}
	dst[o] = '\0';
}

static void build_wiki_article_url(const char *title, char *out, size_t cap) {
	char slug[192];
	size_t o = 0;
	for (const char *p = title; *p && o + 1 < sizeof(slug); p++) {
		slug[o++] = (*p == ' ') ? '_' : *p;
	}
	slug[o] = '\0';
	snprintf(out, cap, "https://roblox.fandom.com/wiki/%s", slug);
}

static int collect_wiki_hits(const char *json, int limit, rbx_wiki_hit **out_hits, size_t *out_count) {
	*out_hits = NULL;
	*out_count = 0;
	if (!json) return -1;
	if (limit <= 0) limit = HW_RBX_DOCS_DEFAULT_LIMIT;
	if (limit > HW_RBX_DOCS_MAX_LIMIT) limit = HW_RBX_DOCS_MAX_LIMIT;

	const char *q = json_obj_get(json, "query");
	if (!q) return -1;
	const char *arr = json_obj_get(q, "search");
	if (!arr || *json_ws(arr) != '[') return -1;

	rbx_wiki_hit *hits = calloc((size_t)limit, sizeof(*hits));
	if (!hits) return -1;
	size_t count = 0;

	const char *p = json_ws(arr + 1);
	while (*p && *p != ']' && count < (size_t)limit) {
		if (*p == '{') {
			rbx_wiki_hit *h = &hits[count];
			char raw_snip[320] = "";
			(void)json_obj_get_str(p, "title", h->title, sizeof(h->title));
			(void)json_obj_get_int(p, "pageid", &h->pageid);
			(void)json_obj_get_int(p, "wordcount", &h->wordcount);
			(void)json_obj_get_str(p, "snippet", raw_snip, sizeof(raw_snip));
			strip_html_tags(raw_snip, h->snippet, sizeof(h->snippet));
			build_wiki_article_url(h->title, h->url, sizeof(h->url));
			if (h->title[0]) count++;
		}
		p = json_skip_val(p, 0);
		if (!p) break;
		p = json_ws(p);
		if (*p == ',') p = json_ws(p + 1);
	}
	*out_hits = hits;
	*out_count = count;
	return 0;
}

int hw_rbx_docs_parse_wiki_search(const char *json, int limit, int as_json, hw_buf *out, char *err, size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	rbx_wiki_hit *hits = NULL;
	size_t count = 0;
	if (collect_wiki_hits(json, limit, &hits, &count) != 0) {
		set_err(err, err_cap, "invalid MediaWiki search response");
		return -1;
	}

	hw_buf_clear(out);
	if (as_json) {
		buf_printf(out, "{\"source\":\"wiki\",\"count\":%zu,\"results\":[", count);
		for (size_t i = 0; i < count; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_puts(out, "{\"title\":");
			buf_json_str(out, hits[i].title);
			buf_printf(out, ",\"pageid\":%lld,\"wordcount\":%lld,\"snippet\":", hits[i].pageid, hits[i].wordcount);
			buf_json_str(out, hits[i].snippet);
			buf_puts(out, ",\"url\":");
			buf_json_str(out, hits[i].url);
			buf_puts(out, ",\"source\":\"wiki\"}");
		}
		buf_puts(out, "]}\n");
	} else {
		buf_printf(out, "Roblox Community Wiki search (%zu results):\n", count);
		for (size_t i = 0; i < count; i++) {
			buf_printf(out, "  %zu. %s (%lld words)\n     %s\n", i + 1, hits[i].title, hits[i].wordcount, hits[i].url);
			if (hits[i].snippet[0]) buf_printf(out, "     %s\n", hits[i].snippet);
		}
		if (count == 0) buf_puts(out, "  (no matches)\n");
	}
	free(hits);
	return buf_nul_terminate(out);
}

// Convert MediaWiki wikitext into clean plain text.
static void wikitext_to_plain(const char *wt, hw_buf *out, size_t max_bytes) {
	hw_buf_clear(out);
	if (!wt) return;
	const char *p = wt;
	int tpl_depth = 0;
	int table_depth = 0;
	int nl_run = 0;

	while (*p && out->len < max_bytes) {
		// HTML comments <!-- ... -->
		if (strncmp(p, "<!--", 4) == 0) {
			const char *e = strstr(p + 4, "-->");
			p = e ? e + 3 : p + strlen(p);
			continue;
		}
		// Wiki tables {| ... |}
		if (p[0] == '{' && p[1] == '|') {
			table_depth++;
			p += 2;
			continue;
		}
		if (p[0] == '|' && p[1] == '}' && table_depth > 0) {
			table_depth--;
			p += 2;
			continue;
		}
		// Templates {{ ... }}
		if (p[0] == '{' && p[1] == '{') {
			tpl_depth++;
			p += 2;
			continue;
		}
		if (p[0] == '}' && p[1] == '}' && tpl_depth > 0) {
			tpl_depth--;
			p += 2;
			continue;
		}
		if (tpl_depth > 0 || table_depth > 0) {
			p++;
			continue;
		}
		// <ref ...>...</ref> or <ref .../>
		if (ascii_ncasecmp(p, "<ref", 4) == 0 && (p[4] == ' ' || p[4] == '>' || p[4] == '/')) {
			const char *gt = strchr(p, '>');
			if (!gt) break;
			if (gt > p && gt[-1] == '/') {
				p = gt + 1;
			} else {
				const char *endref = strstr(gt + 1, "</ref>");
				p = endref ? endref + 6 : gt + 1;
			}
			continue;
		}
		// Strip other HTML tags
		if (*p == '<') {
			const char *gt = strchr(p, '>');
			if (gt) {
				p = gt + 1;
				continue;
			}
		}
		// Links [[...]]
		if (p[0] == '[' && p[1] == '[') {
			const char *end = strstr(p + 2, "]]");
			if (end) {
				const char *inner = p + 2;
				size_t ilen = (size_t)(end - inner);
				if (ascii_ncasecmp(inner, "File:", 5) == 0 || ascii_ncasecmp(inner, "Image:", 6) == 0 ||
				    ascii_ncasecmp(inner, "Category:", 9) == 0) {
					p = end + 2;
					continue;
				}
				const char *bar = memchr(inner, '|', ilen);
				const char *label = bar ? bar + 1 : inner;
				size_t llen = (size_t)(end - label);
				if (llen > 0 && out->len + llen < max_bytes) {
					(void)hw_buf_append(out, label, llen);
					nl_run = 0;
				}
				p = end + 2;
				continue;
			}
		}
		// External links [https://... label]
		if (p[0] == '[' && (strncmp(p + 1, "http://", 7) == 0 || strncmp(p + 1, "https://", 8) == 0)) {
			const char *end = strchr(p + 1, ']');
			if (end) {
				const char *sp = memchr(p + 1, ' ', (size_t)(end - (p + 1)));
				if (sp && sp + 1 < end) {
					size_t llen = (size_t)(end - (sp + 1));
					if (out->len + llen < max_bytes) (void)hw_buf_append(out, sp + 1, llen);
					nl_run = 0;
				}
				p = end + 1;
				continue;
			}
		}
		// Bold/italic quotes ''' / ''
		if (p[0] == '\'' && p[1] == '\'') {
			while (*p == '\'') p++;
			continue;
		}
		if (*p == '\r') {
			p++;
			continue;
		}
		if (*p == '\n') {
			nl_run++;
			if (nl_run <= 2 && out->len > 0) (void)buf_putc(out, '\n');
			p++;
			continue;
		}
		// Skip leading colon indentation lines left over from stripped templates.
		if (nl_run > 0 && *p == ':') {
			p++;
			continue;
		}
		nl_run = 0;
		(void)buf_putc(out, *p++);
	}
	(void)buf_nul_terminate(out);
}

static void extract_first_paragraph(const char *text, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!text) return;
	const char *p = text;
	while (*p == '\n' || *p == ' ' || *p == '\t') p++;
	// Skip leading heading line if present.
	while (*p == '=') {
		const char *eol = strchr(p, '\n');
		if (!eol) return;
		p = eol + 1;
		while (*p == '\n' || *p == ' ' || *p == '\t') p++;
	}
	size_t o = 0;
	while (*p && o + 1 < cap) {
		if (*p == '\n' && (p[1] == '\n' || p[1] == '=')) break;
		out[o++] = (*p == '\n') ? ' ' : *p;
		p++;
	}
	while (o > 0 && out[o - 1] == ' ') o--;
	out[o] = '\0';
}

int hw_rbx_docs_parse_wiki_page(const char *json, int include_raw, int as_json, hw_buf *out, char *err,
                                size_t err_cap) {
	if (!json || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	const char *mw_err = json_obj_get(json, "error");
	if (mw_err) {
		char code[64] = "";
		char info[192] = "";
		(void)json_obj_get_str(mw_err, "code", code, sizeof(code));
		(void)json_obj_get_str(mw_err, "info", info, sizeof(info));
		set_err(err, err_cap, "wiki error (%s): %s", code[0] ? code : "unknown", info[0] ? info : "page not found");
		return -1;
	}

	const char *parse = json_obj_get(json, "parse");
	if (!parse) {
		set_err(err, err_cap, "invalid MediaWiki parse response");
		return -1;
	}

	char title[192] = "";
	long long pageid = 0;
	(void)json_obj_get_str(parse, "title", title, sizeof(title));
	(void)json_obj_get_int(parse, "pageid", &pageid);

	char cats[32][96];
	int cat_count = 0;
	const char *carr = json_obj_get(parse, "categories");
	if (carr && *json_ws(carr) == '[') {
		const char *p = json_ws(carr + 1);
		while (*p && *p != ']' && cat_count < 32) {
			if (*p == '{') {
				int hidden = 0;
				(void)json_obj_get_bool(p, "hidden", &hidden);
				if (!hidden) {
					char cname[96] = "";
					if (json_obj_get_str(p, "category", cname, sizeof(cname)) == 0 && cname[0]) {
						for (char *q = cname; *q; q++) {
							if (*q == '_') *q = ' ';
						}
						snprintf(cats[cat_count++], sizeof(cats[0]), "%s", cname);
					}
				}
			}
			p = json_skip_val(p, 0);
			if (!p) break;
			p = json_ws(p);
			if (*p == ',') p = json_ws(p + 1);
		}
	}

	hw_buf wt;
	hw_buf_init(&wt);
	const char *wt_val = json_obj_get(parse, "wikitext");
	if (wt_val) {
		(void)json_read_str_buf(wt_val, &wt);
	}
	const char *wt_str = (wt.data && wt.len > 0) ? (const char *)wt.data : "";

	hw_buf plain;
	hw_buf_init(&plain);
	wikitext_to_plain(wt_str, &plain, RBX_WIKI_TEXT_CAP);
	const char *plain_str = (plain.data && plain.len > 0) ? (const char *)plain.data : "";

	char summary[512] = "";
	extract_first_paragraph(plain_str, summary, sizeof(summary));

	char url[256] = "";
	build_wiki_article_url(title, url, sizeof(url));

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"title\":");
		buf_json_str(out, title);
		buf_printf(out, ",\"pageid\":%lld,\"url\":", pageid);
		buf_json_str(out, url);
		buf_puts(out, ",\"summary\":");
		buf_json_str(out, summary);
		buf_puts(out, ",\"categories\":[");
		for (int i = 0; i < cat_count; i++) {
			if (i > 0) buf_putc(out, ',');
			buf_json_str(out, cats[i]);
		}
		buf_puts(out, "],\"text\":");
		buf_json_str(out, plain_str);
		if (include_raw) {
			size_t rlen = strlen(wt_str);
			if (rlen > RBX_WIKI_RAW_CAP) rlen = RBX_WIKI_RAW_CAP;
			char *raw_cap = malloc(rlen + 1);
			if (raw_cap) {
				memcpy(raw_cap, wt_str, rlen);
				raw_cap[rlen] = '\0';
				buf_puts(out, ",\"wikitext\":");
				buf_json_str(out, raw_cap);
				free(raw_cap);
			}
		}
		buf_puts(out, "}\n");
	} else {
		buf_printf(out, "Wiki: %s\nURL: %s\n", title, url);
		if (summary[0]) buf_printf(out, "Summary: %s\n", summary);
		if (cat_count > 0) {
			buf_puts(out, "Categories: ");
			for (int i = 0; i < cat_count; i++) {
				if (i > 0) buf_puts(out, ", ");
				buf_puts(out, cats[i]);
			}
			buf_putc(out, '\n');
		}
		buf_puts(out, "\nContent:\n");
		buf_puts(out, plain_str);
		buf_putc(out, '\n');
		if (include_raw) {
			buf_puts(out, "\nRaw Wikitext:\n");
			size_t rlen = strlen(wt_str);
			if (rlen > RBX_WIKI_RAW_CAP) rlen = RBX_WIKI_RAW_CAP;
			(void)hw_buf_append(out, wt_str, rlen);
			buf_putc(out, '\n');
		}
	}

	hw_buf_free(&plain);
	hw_buf_free(&wt);
	return buf_nul_terminate(out);
}

// ---- High-level network + cache operations ----------------------------------------------------

static const char *resolve_api_dump_url(const hw_rbx_docs_opts *opts) {
	if (opts && opts->api_dump_url && opts->api_dump_url[0]) return opts->api_dump_url;
	const char *env = getenv("HOLYWISP_ROBLOX_API_DUMP_URL");
	if (env && env[0]) return env;
	return HW_RBX_DOCS_API_DUMP_URL;
}

int hw_rbx_docs_search(const hw_rbx_docs_opts *opts, const char *query, const char *source, int limit, int as_json,
                       hw_buf *out, char *err, size_t err_cap) {
	if (!query || !query[0] || !out) {
		set_err(err, err_cap, "query is required");
		return -1;
	}
	if (!source || !source[0]) source = "all";
	int want_creator = (strcmp(source, "all") == 0 || strcmp(source, "creator") == 0);
	int want_wiki = (strcmp(source, "all") == 0 || strcmp(source, "wiki") == 0);
	if (!want_creator && !want_wiki) {
		set_err(err, err_cap, "invalid source '%s' (expected 'all', 'creator', or 'wiki')", source);
		return -1;
	}
	if (limit <= 0) limit = HW_RBX_DOCS_DEFAULT_LIMIT;
	if (limit > HW_RBX_DOCS_MAX_LIMIT) limit = HW_RBX_DOCS_MAX_LIMIT;

	rbx_search_hit *c_hits = NULL;
	size_t c_count = 0;
	char c_err[256] = "";
	if (want_creator) {
		hw_buf xml;
		hw_buf_init(&xml);
		if (rbx_http_get_cached(opts, "sitemap", HW_RBX_DOCS_SITEMAP_URL, HW_RBX_DOCS_TTL_CREATOR_S,
		                        HW_RBX_DOCS_TIMEOUT_MS, &xml, NULL, c_err, sizeof(c_err)) == 0) {
			(void)collect_sitemap_hits((const char *)xml.data, query, limit, &c_hits, &c_count);
		}
		hw_buf_free(&xml);
	}

	rbx_wiki_hit *w_hits = NULL;
	size_t w_count = 0;
	char w_err[256] = "";
	if (want_wiki) {
		char wurl[768];
		if (hw_rbx_docs_build_wiki_search_url(query, limit, wurl, sizeof(wurl)) == 0) {
			hw_buf wjson;
			hw_buf_init(&wjson);
			if (rbx_http_get_cached(opts, "wikisearch", wurl, HW_RBX_DOCS_TTL_WIKI_S, HW_RBX_DOCS_TIMEOUT_MS, &wjson,
			                        NULL, w_err, sizeof(w_err)) == 0) {
				(void)collect_wiki_hits((const char *)wjson.data, limit, &w_hits, &w_count);
			}
			hw_buf_free(&wjson);
		}
	}

	if (want_creator && !want_wiki && c_err[0]) {
		free(c_hits);
		free(w_hits);
		set_err(err, err_cap, "%s", c_err);
		return -1;
	}
	if (want_wiki && !want_creator && w_err[0]) {
		free(c_hits);
		free(w_hits);
		set_err(err, err_cap, "%s", w_err);
		return -1;
	}
	if (want_creator && want_wiki && c_err[0] && w_err[0]) {
		free(c_hits);
		free(w_hits);
		set_err(err, err_cap, "creator: %s; wiki: %s", c_err, w_err);
		return -1;
	}

	hw_buf_clear(out);
	if (as_json) {
		buf_puts(out, "{\"query\":");
		buf_json_str(out, query);
		buf_puts(out, ",\"source\":");
		buf_json_str(out, source);
		buf_printf(out, ",\"count\":%zu,\"results\":[", c_count + w_count);
		int first = 1;
		for (size_t i = 0; i < c_count; i++) {
			if (!first) buf_putc(out, ',');
			first = 0;
			buf_puts(out, "{\"source\":\"creator\",\"category\":");
			buf_json_str(out, c_hits[i].category);
			buf_puts(out, ",\"title\":");
			buf_json_str(out, c_hits[i].title);
			buf_puts(out, ",\"slug\":");
			buf_json_str(out, c_hits[i].slug);
			buf_puts(out, ",\"url\":");
			buf_json_str(out, c_hits[i].url);
			buf_putc(out, '}');
		}
		for (size_t i = 0; i < w_count; i++) {
			if (!first) buf_putc(out, ',');
			first = 0;
			buf_puts(out, "{\"source\":\"wiki\",\"title\":");
			buf_json_str(out, w_hits[i].title);
			buf_puts(out, ",\"url\":");
			buf_json_str(out, w_hits[i].url);
			buf_puts(out, ",\"snippet\":");
			buf_json_str(out, w_hits[i].snippet);
			buf_putc(out, '}');
		}
		buf_puts(out, "]");
		if (c_err[0]) {
			buf_puts(out, ",\"creatorError\":");
			buf_json_str(out, c_err);
		}
		if (w_err[0]) {
			buf_puts(out, ",\"wikiError\":");
			buf_json_str(out, w_err);
		}
		buf_puts(out, "}\n");
	} else {
		buf_printf(out, "Roblox docs search for \"%s\" (source: %s):\n", query, source);
		if (want_creator) {
			buf_printf(out, "\nCreator Docs (%zu):\n", c_count);
			for (size_t i = 0; i < c_count; i++) {
				buf_printf(out, "  %zu. [%s] %s\n     %s\n", i + 1, c_hits[i].category, c_hits[i].title, c_hits[i].url);
			}
			if (c_count == 0) buf_printf(out, "  (%s)\n", c_err[0] ? c_err : "no matches");
		}
		if (want_wiki) {
			buf_printf(out, "\nCommunity Wiki (%zu):\n", w_count);
			for (size_t i = 0; i < w_count; i++) {
				buf_printf(out, "  %zu. %s (%lld words)\n     %s\n", i + 1, w_hits[i].title, w_hits[i].wordcount,
				           w_hits[i].url);
			}
			if (w_count == 0) buf_printf(out, "  (%s)\n", w_err[0] ? w_err : "no matches");
		}
	}

	free(c_hits);
	free(w_hits);
	return buf_nul_terminate(out);
}

int hw_rbx_docs_class(const hw_rbx_docs_opts *opts, const char *class_name, int include_inherited, int as_json,
                      hw_buf *out, char *err, size_t err_cap) {
	if (!class_name || !class_name[0] || !out) {
		set_err(err, err_cap, "class name is required");
		return -1;
	}
	hw_buf dump;
	hw_buf_init(&dump);
	const char *dump_url = resolve_api_dump_url(opts);
	if (rbx_http_get_cached(opts, "apidump", dump_url, HW_RBX_DOCS_TTL_API_DUMP_S, HW_RBX_DOCS_DUMP_TIMEOUT, &dump,
	                        NULL, err, err_cap) != 0) {
		hw_buf_free(&dump);
		return -1;
	}

	// Optional enrichment from create.roblox.com/docs/reference/engine/classes/<Name>.md.
	hw_buf doc_md;
	hw_buf_init(&doc_md);
	char doc_url[256];
	char ignore_err[128] = "";
	if (hw_rbx_docs_build_class_doc_url(class_name, doc_url, sizeof(doc_url)) == 0) {
		(void)rbx_http_get_cached(opts, "classmd", doc_url, HW_RBX_DOCS_TTL_CREATOR_S, HW_RBX_DOCS_TIMEOUT_MS, &doc_md,
		                          NULL, ignore_err, sizeof(ignore_err));
	}

	int rc = hw_rbx_docs_parse_class_dump((const char *)dump.data, class_name,
	                                      (doc_md.data && doc_md.len > 0) ? (const char *)doc_md.data : NULL,
	                                      include_inherited, as_json, out, err, err_cap);
	hw_buf_free(&doc_md);
	hw_buf_free(&dump);

	if (rc == 0) return 0;

	// Fallback for Engine datatypes (e.g. Vector3, CFrame, Color3) which live under datatypes/<Name>.md.
	char dt_url[256];
	if (hw_rbx_docs_build_datatype_doc_url(class_name, dt_url, sizeof(dt_url)) == 0) {
		hw_buf dt_md;
		hw_buf_init(&dt_md);
		char dt_err[256] = "";
		if (rbx_http_get_cached(opts, "doc", dt_url, HW_RBX_DOCS_TTL_CREATOR_S, HW_RBX_DOCS_TIMEOUT_MS, &dt_md, NULL,
		                        dt_err, sizeof(dt_err)) == 0) {
			rc = hw_rbx_docs_parse_doc_md((const char *)dt_md.data, dt_url, as_json, out, err, err_cap);
			hw_buf_free(&dt_md);
			return rc;
		}
		hw_buf_free(&dt_md);
	}
	return -1;
}

int hw_rbx_docs_doc(const hw_rbx_docs_opts *opts, const char *url_or_slug, int as_json, hw_buf *out, char *err,
                    size_t err_cap) {
	if (!url_or_slug || !url_or_slug[0] || !out) {
		set_err(err, err_cap, "url or slug is required");
		return -1;
	}
	char url[600];
	if (hw_rbx_docs_build_doc_url(url_or_slug, url, sizeof(url)) != 0) {
		set_err(err, err_cap, "invalid Roblox documentation URL or slug: %s", url_or_slug);
		return -1;
	}
	hw_buf md;
	hw_buf_init(&md);
	if (rbx_http_get_cached(opts, "doc", url, HW_RBX_DOCS_TTL_CREATOR_S, HW_RBX_DOCS_TIMEOUT_MS, &md, NULL, err,
	                        err_cap) != 0) {
		hw_buf_free(&md);
		return -1;
	}
	int rc = hw_rbx_docs_parse_doc_md((const char *)md.data, url, as_json, out, err, err_cap);
	hw_buf_free(&md);
	return rc;
}

int hw_rbx_docs_wiki(const hw_rbx_docs_opts *opts, const char *topic, int include_raw, int limit, int as_json,
                     hw_buf *out, char *err, size_t err_cap) {
	if (!topic || !topic[0] || !out) {
		set_err(err, err_cap, "topic is required");
		return -1;
	}
	char purl[768];
	if (hw_rbx_docs_build_wiki_parse_url(topic, purl, sizeof(purl)) != 0) {
		set_err(err, err_cap, "invalid wiki topic");
		return -1;
	}

	hw_buf pjson;
	hw_buf_init(&pjson);
	char perr[256] = "";
	if (rbx_http_get_cached(opts, "wikipage", purl, HW_RBX_DOCS_TTL_WIKI_S, HW_RBX_DOCS_TIMEOUT_MS, &pjson, NULL, perr,
	                        sizeof(perr)) == 0) {
		if (hw_rbx_docs_parse_wiki_page((const char *)pjson.data, include_raw, as_json, out, perr, sizeof(perr)) == 0) {
			hw_buf_free(&pjson);
			return 0;
		}
	}
	hw_buf_free(&pjson);

	// Direct title did not exist: search wiki and fetch the top hit.
	char surl[768];
	if (hw_rbx_docs_build_wiki_search_url(topic, limit > 0 ? limit : 5, surl, sizeof(surl)) != 0) {
		set_err(err, err_cap, "%s", perr[0] ? perr : "invalid wiki query");
		return -1;
	}
	hw_buf sjson;
	hw_buf_init(&sjson);
	if (rbx_http_get_cached(opts, "wikisearch", surl, HW_RBX_DOCS_TTL_WIKI_S, HW_RBX_DOCS_TIMEOUT_MS, &sjson, NULL, err,
	                        err_cap) != 0) {
		hw_buf_free(&sjson);
		return -1;
	}

	rbx_wiki_hit *hits = NULL;
	size_t count = 0;
	if (collect_wiki_hits((const char *)sjson.data, 1, &hits, &count) != 0 || count == 0) {
		free(hits);
		hw_buf_free(&sjson);
		set_err(err, err_cap, "no Roblox Wiki page found for '%s'", topic);
		return -1;
	}
	char top_title[192];
	snprintf(top_title, sizeof(top_title), "%s", hits[0].title);
	free(hits);
	hw_buf_free(&sjson);

	if (hw_rbx_docs_build_wiki_parse_url(top_title, purl, sizeof(purl)) != 0) {
		set_err(err, err_cap, "failed to encode resolved wiki title");
		return -1;
	}
	hw_buf pjson2;
	hw_buf_init(&pjson2);
	if (rbx_http_get_cached(opts, "wikipage", purl, HW_RBX_DOCS_TTL_WIKI_S, HW_RBX_DOCS_TIMEOUT_MS, &pjson2, NULL, err,
	                        err_cap) != 0) {
		hw_buf_free(&pjson2);
		return -1;
	}
	int rc = hw_rbx_docs_parse_wiki_page((const char *)pjson2.data, include_raw, as_json, out, err, err_cap);
	hw_buf_free(&pjson2);
	return rc;
}

int hw_rbx_docs_enum(const hw_rbx_docs_opts *opts, const char *enum_name, int as_json, hw_buf *out, char *err,
                     size_t err_cap) {
	if (!enum_name || !enum_name[0] || !out) {
		set_err(err, err_cap, "enum name is required");
		return -1;
	}
	hw_buf dump;
	hw_buf_init(&dump);
	const char *dump_url = resolve_api_dump_url(opts);
	if (rbx_http_get_cached(opts, "apidump", dump_url, HW_RBX_DOCS_TTL_API_DUMP_S, HW_RBX_DOCS_DUMP_TIMEOUT, &dump,
	                        NULL, err, err_cap) != 0) {
		hw_buf_free(&dump);
		return -1;
	}

	// Optional enrichment from create.roblox.com/docs/reference/engine/enums/<Name>.md.
	hw_buf doc_md;
	hw_buf_init(&doc_md);
	char doc_url[256];
	char ignore_err[128] = "";
	if (hw_rbx_docs_build_enum_doc_url(enum_name, doc_url, sizeof(doc_url)) == 0) {
		(void)rbx_http_get_cached(opts, "enummd", doc_url, HW_RBX_DOCS_TTL_CREATOR_S, HW_RBX_DOCS_TIMEOUT_MS, &doc_md,
		                          NULL, ignore_err, sizeof(ignore_err));
	}

	int rc = hw_rbx_docs_parse_enum_dump((const char *)dump.data, enum_name,
	                                     (doc_md.data && doc_md.len > 0) ? (const char *)doc_md.data : NULL, as_json,
	                                     out, err, err_cap);
	hw_buf_free(&doc_md);
	hw_buf_free(&dump);
	return rc;
}

// ---- CLI dispatcher: `holywisp roblox <search|class|doc|wiki|enum>` ---------------------------

static void rbx_cli_usage(FILE *fp) {
	fprintf(fp, "Usage: holywisp roblox <subcommand> [args] [flags]\n"
	            "\n"
	            "Subcommands:\n"
	            "  search <query>       Search Creator Docs and Community Wiki\n"
	            "  class <ClassName>    Look up an Engine class or datatype reference\n"
	            "  doc <url-or-slug>    Fetch and summarize a Creator Docs page\n"
	            "  wiki <topic>         Search and read a Roblox Community Wiki article\n"
	            "  enum <EnumName>      Look up an Engine enum and its values\n"
	            "\n"
	            "Flags:\n"
	            "  --json               Output machine-readable JSON\n"
	            "  --source <src>       Filter search source: all, creator, wiki (default: all)\n"
	            "  --limit <n>          Maximum search results (default: 10, max: 50)\n"
	            "  --inherited          Include inherited members for class lookups\n"
	            "  --raw                Include raw wikitext for wiki lookups\n"
	            "  --no-cache           Bypass disk cache read (still updates cache)\n"
	            "  --cache-dir <dir>    Override disk cache directory\n");
}

int hw_rbx_docs_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "roblox") != 0) return -1;
	if (argc < 3 || strcmp(argv[2], "-h") == 0 || strcmp(argv[2], "--help") == 0) {
		rbx_cli_usage(argc < 3 ? stderr : stdout);
		return argc < 3 ? 1 : 0;
	}

	const char *sub = argv[2];
	const char *target = NULL;
	const char *source = "all";
	int limit = HW_RBX_DOCS_DEFAULT_LIMIT;
	int as_json = 0;
	int include_inherited = 0;
	int include_raw = 0;

	hw_rbx_docs_opts opts;
	hw_rbx_docs_opts_defaults(&opts);

	char joined[512] = "";
	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (strcmp(argv[i], "--no-cache") == 0) {
			opts.no_cache = 1;
		} else if (strcmp(argv[i], "--inherited") == 0) {
			include_inherited = 1;
		} else if (strcmp(argv[i], "--raw") == 0) {
			include_raw = 1;
		} else if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
			source = argv[++i];
		} else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
			limit = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--cache-dir") == 0 && i + 1 < argc) {
			opts.cache_dir = argv[++i];
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			rbx_cli_usage(stdout);
			return 0;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "holywisp roblox: unknown flag '%s'\n", argv[i]);
			return 1;
		} else {
			if (joined[0]) {
				size_t cur = strlen(joined);
				if (cur + 1 < sizeof(joined)) {
					joined[cur] = ' ';
					joined[cur + 1] = '\0';
				}
			}
			size_t cur = strlen(joined);
			snprintf(joined + cur, sizeof(joined) - cur, "%s", argv[i]);
			target = joined;
		}
	}

	if (!target || !target[0]) {
		fprintf(stderr, "holywisp roblox %s: missing argument\n", sub);
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	char err[512] = "";
	int rc = -1;

	if (strcmp(sub, "search") == 0) {
		rc = hw_rbx_docs_search(&opts, target, source, limit, as_json, &out, err, sizeof(err));
	} else if (strcmp(sub, "class") == 0) {
		rc = hw_rbx_docs_class(&opts, target, include_inherited, as_json, &out, err, sizeof(err));
	} else if (strcmp(sub, "doc") == 0) {
		rc = hw_rbx_docs_doc(&opts, target, as_json, &out, err, sizeof(err));
	} else if (strcmp(sub, "wiki") == 0) {
		rc = hw_rbx_docs_wiki(&opts, target, include_raw, limit, as_json, &out, err, sizeof(err));
	} else if (strcmp(sub, "enum") == 0) {
		rc = hw_rbx_docs_enum(&opts, target, as_json, &out, err, sizeof(err));
	} else {
		fprintf(stderr, "holywisp roblox: unknown subcommand '%s'\n", sub);
		rbx_cli_usage(stderr);
		hw_buf_free(&out);
		return 1;
	}

	if (rc != 0) {
		if (as_json) {
			hw_buf ebuf;
			hw_buf_init(&ebuf);
			buf_puts(&ebuf, "{\"ok\":false,\"error\":");
			buf_json_str(&ebuf, err[0] ? err : "request failed");
			buf_puts(&ebuf, "}\n");
			fwrite(ebuf.data, 1, ebuf.len, stdout);
			hw_buf_free(&ebuf);
		} else {
			fprintf(stderr, "holywisp roblox %s: %s\n", sub, err[0] ? err : "request failed");
		}
		hw_buf_free(&out);
		return 1;
	}

	if (out.data && out.len > 0) {
		fwrite(out.data, 1, out.len, stdout);
	}
	hw_buf_free(&out);
	return 0;
}
