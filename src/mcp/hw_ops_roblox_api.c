/*
 * src/mcp/hw_ops_roblox_api.c - Pure C11 port of the 5 roblox_api_* MCP tools
 * from mcp/roblox-api/server.mjs.
 *
 * Implements:
 *   - API-Dump.json live fetch (runtime dlopen(libcurl)), 24h disk cache,
 *     stale-cache fallback, and in-memory index.
 *   - 52-entry 2006-2026 LEGACY_APIS table matching lib/api_dump.mjs.
 *   - roblox_api_class, roblox_api_search, roblox_api_enum reflection tools.
 *   - roblox_api_wiki with Creator Docs HTML parser, Fandom MediaWiki API
 *     client, SHA-256 disk cache, and API-Dump context.
 *   - roblox_api_compat_diff Lua/Luau static scanner cross-referenced against
 *     API-Dump.json and src/engine/luau_roblox_api.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_roblox_api.h"

#include "holywisp/buf.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

#define RBX_DEFAULT_API_DUMP_URL \
	"https://raw.githubusercontent.com/MaximumADHD/Roblox-Client-Tracker/roblox/API-Dump.json"
#define RBX_DEFAULT_CACHE_DIR    "/tmp/holywisp-roblox-api-cache"
#define RBX_DEFAULT_CACHE_TTL_S  (24L * 60L * 60L)
#define RBX_DEFAULT_FANDOM_BASE  "https://roblox.fandom.com/api.php"
#define RBX_DEFAULT_CREATOR_BASE "https://create.roblox.com/docs/reference/engine"
#define RBX_DEFAULT_ENGINE_C     "src/engine/luau_roblox_api.c"
#define RBX_MAX_HTTP_BODY        (24U * 1024U * 1024U)
#define RBX_USER_AGENT           "holyWisp-roblox-api-mcp/1.0 (+https://github.com/holywisp)"
#define RBX_WIKI_USER_AGENT      "holyWisp-roblox-api-mcp/1.0 (+https://github.com/holywisp)"

// ---- Minimal runtime dlopen(libcurl) ABI -----------------------------------------------------

typedef void rbx_curl;
typedef struct rbx_curl_slist rbx_curl_slist;
typedef size_t (*rbx_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	RBX_CURLE_OK = 0,
	RBX_CURLOPT_WRITEDATA = 10001,
	RBX_CURLOPT_URL = 10002,
	RBX_CURLOPT_USERAGENT = 10018,
	RBX_CURLOPT_HTTPHEADER = 10023,
	RBX_CURLOPT_FOLLOWLOCATION = 52,
	RBX_CURLOPT_SSL_VERIFYPEER = 64,
	RBX_CURLOPT_MAXREDIRS = 68,
	RBX_CURLOPT_SSL_VERIFYHOST = 81,
	RBX_CURLOPT_NOSIGNAL = 99,
	RBX_CURLOPT_TIMEOUT_MS = 155,
	RBX_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RBX_CURLOPT_WRITEFUNCTION = 20011,
	RBX_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rbx_curl_api {
	void *handle;
	int loaded;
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

static const signed char RBX_HEX_VAL[256] = {
    ['0'] = 0,  ['1'] = 1,  ['2'] = 2,  ['3'] = 3,  ['4'] = 4,  ['5'] = 5,  ['6'] = 6,  ['7'] = 7,  ['8'] = 8,
    ['9'] = 9,  ['A'] = 10, ['B'] = 11, ['C'] = 12, ['D'] = 13, ['E'] = 14, ['F'] = 15, ['a'] = 10, ['b'] = 11,
    ['c'] = 12, ['d'] = 13, ['e'] = 14, ['f'] = 15,
};

static int j_hex_val(char c) {
	unsigned char u = (unsigned char)c;
	if (u == '0') return 0;
	int v = RBX_HEX_VAL[u];
	return v ? v : -1;
}

static size_t rbx_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	if (!b || (size != 0 && nmemb > SIZE_MAX / size)) return 0;
	size_t n = size * nmemb;
	if (n == 0) return 0;
	size_t avail = hw_buf_avail(b);
	if (avail > RBX_MAX_HTTP_BODY || n > RBX_MAX_HTTP_BODY - avail) return 0;
	if (hw_buf_append(b, ptr, n) != 0) return 0;
	return n;
}

static int rbx_http_get(const char *url, const char *accept, long timeout_ms, hw_buf *out, long *status_out,
                        char *err_out, size_t err_cap) {
	if (status_out) *status_out = 0;
	if (err_out && err_cap > 0) err_out[0] = '\0';
	if (!rbx_curl_ready()) {
		if (err_out && err_cap > 0) snprintf(err_out, err_cap, "libcurl unavailable via dlopen");
		return -1;
	}
	rbx_curl *c = g_rbx_curl.easy_init();
	if (!c) {
		if (err_out && err_cap > 0) snprintf(err_out, err_cap, "curl_easy_init failed");
		return -1;
	}
	rbx_curl_slist *hdrs = NULL;
	if (accept && accept[0]) {
		char ahdr[256];
		snprintf(ahdr, sizeof(ahdr), "Accept: %s", accept);
		hdrs = g_rbx_curl.slist_append(hdrs, ahdr);
	}
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_URL, url);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_USERAGENT, RBX_WIKI_USER_AGENT);
	if (hdrs) g_rbx_curl.easy_setopt(c, RBX_CURLOPT_HTTPHEADER, hdrs);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_FOLLOWLOCATION, 1L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_MAXREDIRS, 5L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_SSL_VERIFYPEER, 1L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_SSL_VERIFYHOST, 2L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_NOSIGNAL, 1L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_TIMEOUT_MS, timeout_ms);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_CONNECTTIMEOUT_MS, timeout_ms < 8000L ? timeout_ms : 8000L);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_WRITEFUNCTION, rbx_curl_write_cb);
	g_rbx_curl.easy_setopt(c, RBX_CURLOPT_WRITEDATA, out);

	int rc = g_rbx_curl.easy_perform(c);
	long status = 0;
	if (rc == RBX_CURLE_OK) {
		g_rbx_curl.easy_getinfo(c, RBX_CURLINFO_RESPONSE_CODE, &status);
		if (status_out) *status_out = status;
	}
	g_rbx_curl.slist_free_all(hdrs);
	g_rbx_curl.easy_cleanup(c);
	if (rc != RBX_CURLE_OK) {
		const char *msg = g_rbx_curl.easy_strerror(rc);
		if (err_out && err_cap > 0) snprintf(err_out, err_cap, "%s", msg ? msg : "request failed");
		return -1;
	}
	(void)hw_buf_append_u8(out, '\0');
	return 0;
}

// ---- Buffer and JSON output helpers ----------------------------------------------------------

static void buf_puts(hw_buf *b, const char *s) {
	if (s) (void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
		(void)hw_buf_append(b, tmp, len);
	}
}

#define RBX_LIT(b, s) ((void)hw_buf_append((b), (s), sizeof(s) - 1))

static void buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	RBX_LIT(b, "\"");
	const char *p = s ? s : "";
	while (*p) {
		const char *run = p;
		while (*p) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = (unsigned char)*p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\n') {
			RBX_LIT(b, "\\n");
		} else if (c == '\r') {
			RBX_LIT(b, "\\r");
		} else if (c == '\t') {
			RBX_LIT(b, "\\t");
		} else {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			(void)hw_buf_append(b, uesc, 6);
		}
	}
	RBX_LIT(b, "\"");
}

static void buf_json_str_or_null(hw_buf *b, const char *s) {
	if (s && s[0])
		buf_json_str(b, s);
	else
		buf_puts(b, "null");
}

static void buf_json_str_array(hw_buf *b, const char *const *arr, size_t count) {
	buf_puts(b, "[");
	for (size_t i = 0; i < count; i++) {
		if (i > 0) buf_puts(b, ",");
		buf_json_str(b, arr[i]);
	}
	buf_puts(b, "]");
}

static void buf_json_str_array_mut(hw_buf *b, char **arr, size_t count) {
	buf_puts(b, "[");
	for (size_t i = 0; i < count; i++) {
		if (i > 0) buf_puts(b, ",");
		buf_json_str(b, arr[i]);
	}
	buf_puts(b, "]");
}

static void copy_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	size_t len = src ? strlen(src) : 0;
	if (len >= cap) len = cap - 1;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
}

static void join3_trunc(char *dst, size_t cap, const char *a, const char *b, const char *c) {
	if (!dst || cap == 0) return;
	size_t pos = 0;
	const char *parts[3] = {a, b, c};
	for (size_t i = 0; i < 3 && pos + 1 < cap; i++) {
		if (!parts[i]) continue;
		size_t n = strlen(parts[i]);
		if (n > cap - 1 - pos) n = cap - 1 - pos;
		if (n > 0) memcpy(dst + pos, parts[i], n);
		pos += n;
	}
	dst[pos] = '\0';
}

static void finish_err(hw_buf *out, int *is_error, const char *msg) {
	buf_puts(out, "{\"ok\":false,\"error\":");
	buf_json_str(out, msg ? msg : "Unknown error");
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 1;
}

static void trim_inplace(char *s) {
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, len - start + 1);
}

static void strtolower_copy(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	size_t i = 0;
	for (; src && src[i] && i + 1 < cap; i++) {
		dst[i] = (char)tolower((unsigned char)src[i]);
	}
	dst[i] = '\0';
}

static int str_contains_ci(const char *hay, const char *needle_lower) {
	if (!hay || !needle_lower || !needle_lower[0]) return 0;
	size_t nlen = strlen(needle_lower);
	for (const char *p = hay; *p; p++) {
		if (tolower((unsigned char)*p) == (unsigned char)needle_lower[0]) {
			size_t i = 1;
			while (i < nlen && p[i] && tolower((unsigned char)p[i]) == (unsigned char)needle_lower[i]) i++;
			if (i == nlen) return 1;
		}
	}
	return 0;
}

static int str_index_ci(const char *hay, const char *needle_lower) {
	if (!hay || !needle_lower || !needle_lower[0]) return -1;
	size_t nlen = strlen(needle_lower);
	for (size_t pos = 0; hay[pos]; pos++) {
		if (tolower((unsigned char)hay[pos]) == (unsigned char)needle_lower[0]) {
			size_t i = 1;
			while (i < nlen && hay[pos + i] && tolower((unsigned char)hay[pos + i]) == (unsigned char)needle_lower[i]) {
				i++;
			}
			if (i == nlen) return (int)pos;
		}
	}
	return -1;
}

static void url_encode_component(const char *src, char *dst, size_t cap) {
	static const unsigned char UNRESERVED[256] = {
	    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1,
	    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1,
	    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1,
	    ['y'] = 1, ['z'] = 1, ['-'] = 1, ['_'] = 1, ['.'] = 1, ['~'] = 1,
	};
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const char *p = src ? src : ""; *p && o + 4 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (UNRESERVED[c]) {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[(c >> 4) & 0x0F];
			dst[o++] = hex[c & 0x0F];
		}
	}
	dst[o] = '\0';
}

static void mkdir_p(const char *dir) {
	if (!dir || !dir[0]) return;
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", dir);
	size_t len = strlen(tmp);
	if (len == 0) return;
	if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

static char *read_file_all(const char *path, size_t *len_out) {
	if (len_out) *len_out = 0;
	FILE *fp = fopen(path, "rb");
	if (!fp) return NULL;
	hw_buf b;
	hw_buf_init(&b);
	char chunk[8192];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
		if (hw_buf_append(&b, chunk, n) != 0) {
			fclose(fp);
			hw_buf_free(&b);
			return NULL;
		}
	}
	fclose(fp);
	if (len_out) *len_out = hw_buf_avail(&b);
	(void)hw_buf_append_u8(&b, '\0');
	return (char *)b.data;
}

static int write_file_atomic(const char *path, const char *data, size_t len) {
	char tmp[1152];
	snprintf(tmp, sizeof(tmp), "%s.%ld.%ld.tmp", path, (long)getpid(), (long)time(NULL));
	FILE *fp = fopen(tmp, "wb");
	if (!fp) return -1;
	size_t w = fwrite(data, 1, len, fp);
	int frc = fclose(fp);
	if (w != len || frc != 0) {
		(void)unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		(void)unlink(tmp);
		return -1;
	}
	return 0;
}

static void rbx_put2(char *dst, int v) {
	dst[0] = (char)('0' + (v / 10) % 10);
	dst[1] = (char)('0' + (v % 10));
}

static void format_iso_utc(time_t t, char *out, size_t cap) {
	if (!out || cap == 0) return;
	struct tm tmv;
	gmtime_r(&t, &tmv);
	int yr = tmv.tm_year + 1900;
	char buf[25];
	rbx_put2(buf + 0, yr / 100);
	rbx_put2(buf + 2, yr % 100);
	buf[4] = '-';
	rbx_put2(buf + 5, tmv.tm_mon + 1);
	buf[7] = '-';
	rbx_put2(buf + 8, tmv.tm_mday);
	buf[10] = 'T';
	rbx_put2(buf + 11, tmv.tm_hour);
	buf[13] = ':';
	rbx_put2(buf + 14, tmv.tm_min);
	buf[16] = ':';
	rbx_put2(buf + 17, tmv.tm_sec);
	memcpy(buf + 19, ".000Z", 6);
	size_t n = (cap > 24) ? 24 : (cap - 1);
	memcpy(out, buf, n);
	out[n] = '\0';
}

static void resolve_cache_dir(char *out, size_t cap) {
	const char *env = getenv("HW_ROBLOX_API_CACHE_DIR");
	snprintf(out, cap, "%s", (env && env[0]) ? env : RBX_DEFAULT_CACHE_DIR);
}

static void resolve_api_dump_url(char *out, size_t cap) {
	const char *env = getenv("HW_ROBLOX_API_DUMP_URL");
	snprintf(out, cap, "%s", (env && env[0]) ? env : RBX_DEFAULT_API_DUMP_URL);
}

static void resolve_fandom_base(char *out, size_t cap) {
	const char *env = getenv("HW_ROBLOX_FANDOM_API_BASE");
	snprintf(out, cap, "%s", (env && env[0]) ? env : RBX_DEFAULT_FANDOM_BASE);
}

static void resolve_creator_base(char *out, size_t cap) {
	const char *env = getenv("HW_ROBLOX_CREATOR_DOCS_BASE");
	snprintf(out, cap, "%s", (env && env[0]) ? env : RBX_DEFAULT_CREATOR_BASE);
	size_t len = strlen(out);
	while (len > 0 && out[len - 1] == '/') out[--len] = '\0';
}

// ---- Minimal JSON scanner helpers (for tool args & Fandom responses) -------------------------

static const char *j_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static void j_append_utf8(hw_buf *b, unsigned cp) {
	if (cp <= 0x7F) {
		(void)hw_buf_append_u8(b, (uint8_t)cp);
	} else if (cp <= 0x7FF) {
		(void)hw_buf_append_u8(b, (uint8_t)(0xC0 | (cp >> 6)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
	} else if (cp <= 0xFFFF) {
		(void)hw_buf_append_u8(b, (uint8_t)(0xE0 | (cp >> 12)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
	} else if (cp <= 0x10FFFF) {
		(void)hw_buf_append_u8(b, (uint8_t)(0xF0 | (cp >> 18)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | ((cp >> 12) & 0x3F)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
	}
}

static const char *j_parse_str_buf(const char *p, hw_buf *out) {
	p = j_ws(p);
	if (!p || *p != '"') return NULL;
	p++;
	while (*p && *p != '"') {
		const char *run = p;
		while (*p && *p != '"' && *p != '\\') p++;
		if (p > run) (void)hw_buf_append(out, run, (size_t)(p - run));
		if (*p == '\\' && p[1]) {
			p++;
			switch (*p) {
			case '"':
			case '\\':
			case '/':
				(void)hw_buf_append_u8(out, (uint8_t)*p);
				p++;
				break;
			case 'b':
				(void)hw_buf_append_u8(out, '\b');
				p++;
				break;
			case 'f':
				(void)hw_buf_append_u8(out, '\f');
				p++;
				break;
			case 'n':
				(void)hw_buf_append_u8(out, '\n');
				p++;
				break;
			case 'r':
				(void)hw_buf_append_u8(out, '\r');
				p++;
				break;
			case 't':
				(void)hw_buf_append_u8(out, '\t');
				p++;
				break;
			case 'u': {
				if (p[1] && p[2] && p[3] && p[4]) {
					int h0 = j_hex_val(p[1]), h1 = j_hex_val(p[2]), h2 = j_hex_val(p[3]), h3 = j_hex_val(p[4]);
					if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
						unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
						p += 5;
						if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u' && p[2] && p[3] && p[4] &&
						    p[5]) {
							int l0 = j_hex_val(p[2]), l1 = j_hex_val(p[3]), l2 = j_hex_val(p[4]), l3 = j_hex_val(p[5]);
							if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
								unsigned lo = (unsigned)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
								if (lo >= 0xDC00 && lo <= 0xDFFF) {
									cp = 0x10000U + (((cp - 0xD800U) << 10) | (lo - 0xDC00U));
									p += 6;
								}
							}
						}
						j_append_utf8(out, cp);
						break;
					}
				}
				(void)hw_buf_append_u8(out, 'u');
				p++;
				break;
			}
			default:
				(void)hw_buf_append_u8(out, (uint8_t)*p);
				p++;
				break;
			}
		} else {
			break;
		}
	}
	if (*p == '"') p++;
	return p;
}

// Fast stack-buffer JSON key parser (avoids malloc/free per key in API-Dump.json).
static const char *j_parse_key_buf(const char *p, char *kbuf, size_t kcap) {
	p = j_ws(p);
	if (!p || *p != '"' || !kbuf || kcap == 0) return NULL;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1]) {
			p++;
			if (o + 1 < kcap) kbuf[o++] = *p;
			p++;
		} else {
			if (o + 1 < kcap) kbuf[o++] = *p;
			p++;
		}
	}
	if (*p != '"') return NULL;
	kbuf[o] = '\0';
	return p + 1;
}

static const char *j_skip_val(const char *p) {
	p = j_ws(p);
	if (!p || !*p) return p;
	if (*p == '"') {
		p++;
		while (*p) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"') return p + 1;
			p++;
		}
		return p;
	}
	if (*p == '{' || *p == '[') {
		char open = *p;
		char close = (open == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = j_skip_val(p);
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close)
				depth--;
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

static const char *j_find_key_obj(const char *obj, const char *key) {
	const char *p = j_ws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *ks = p + 1;
		const char *ke = j_skip_val(p);
		size_t cur_len = (ke > ks && *(ke - 1) == '"') ? (size_t)(ke - 1 - ks) : 0;
		p = j_ws(ke);
		if (*p != ':') return NULL;
		const char *val = j_ws(p + 1);
		if (cur_len == klen && strncmp(ks, key, klen) == 0) return val;
		p = j_skip_val(val);
	}
}

static int j_get_str_obj(const char *obj, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') return 0;
	hw_buf b;
	hw_buf_init(&b);
	if (!j_parse_str_buf(v, &b)) {
		hw_buf_free(&b);
		return 0;
	}
	size_t n = hw_buf_avail(&b);
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(out, hw_buf_head(&b), n);
	out[n] = '\0';
	hw_buf_free(&b);
	return 1;
}

static char *j_get_str_alloc(const char *obj, const char *key) {
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') return NULL;
	hw_buf b;
	hw_buf_init(&b);
	if (!j_parse_str_buf(v, &b)) {
		hw_buf_free(&b);
		return NULL;
	}
	(void)hw_buf_append_u8(&b, '\0');
	return (char *)b.data;
}

static int j_get_bool_obj(const char *obj, const char *key, int def_val) {
	const char *v = j_find_key_obj(obj, key);
	if (!v) return def_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return def_val;
}

static long j_get_long_obj(const char *obj, const char *key, long def_val) {
	const char *v = j_find_key_obj(obj, key);
	if (!v) return def_val;
	if ((*v >= '0' && *v <= '9') || *v == '-') return strtol(v, NULL, 10);
	return def_val;
}

// ---- Chunked string pool ---------------------------------------------------------------------

typedef struct str_slab {
	struct str_slab *next;
	size_t used;
	size_t cap;
	char data[];
} str_slab;

typedef struct {
	str_slab *head;
} str_pool;

static void pool_free(str_pool *p) {
	str_slab *s = p->head;
	while (s) {
		str_slab *next = s->next;
		free(s);
		s = next;
	}
	p->head = NULL;
}

static char *pool_dup_n(str_pool *p, const char *src, size_t len) {
	size_t need = len + 1;
	if (!p->head || p->head->cap - p->head->used < need) {
		size_t cap = need > (256U * 1024U) ? need + 4096U : (256U * 1024U);
		str_slab *s = malloc(sizeof(str_slab) + cap);
		if (!s) return NULL;
		s->next = p->head;
		s->used = 0;
		s->cap = cap;
		p->head = s;
	}
	char *dst = p->head->data + p->head->used;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
	p->head->used += need;
	return dst;
}

static char *pool_dup(str_pool *p, const char *src) {
	if (!src) return NULL;
	return pool_dup_n(p, src, strlen(src));
}

static char *pool_sprintf(str_pool *p, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) return NULL;
	return pool_dup_n(p, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

// ---- LEGACY_APIS table (52 entries, exact transcription of lib/api_dump.mjs) ----------------

typedef struct {
	const char *name;
	const char *type;
} legacy_param;

typedef struct {
	const char *name;
	const char *kind;
	const char *value_type;
	const char *const *tags;
	size_t tag_count;
	const legacy_param *params;
	size_t param_count;
} legacy_member;

typedef struct {
	const char *name;
	const char *kind;
	const char *owner;
	const char *superclass;
	const char *era;
	const char *status;
	const char *replacement;
	const char *summary;
	const char *const *notes;
	size_t note_count;
	const legacy_member *members;
	size_t member_count;
} legacy_entry;

static const char *const LTAGS_DEP[] = {"Deprecated"};
static const char *const LTAGS_DEP_NR[] = {"Deprecated", "NotReplicated"};
static const legacy_param LPARAMS_MOUSE[] = {{"mouse", "Mouse"}};

static const legacy_member LMEM_HOPPERBIN[] = {
    {"Active", "Property", "bool", LTAGS_DEP_NR, 2, NULL, 0},
    {"BinType", "Property", "Enum.BinType", LTAGS_DEP, 1, NULL, 0},
    {"Selected", "Event", NULL, LTAGS_DEP, 1, LPARAMS_MOUSE, 1},
    {"Deselected", "Event", NULL, LTAGS_DEP, 1, NULL, 0},
};
static const legacy_member LMEM_HINT[] = {
    {"Text", "Property", "string", LTAGS_DEP, 1, NULL, 0},
};
static const legacy_member LMEM_MESSAGE[] = {
    {"Text", "Property", "string", LTAGS_DEP, 1, NULL, 0},
};

static const char *const LN_LOADLIB[] = {
    "LoadLibrary('RbxUtility').Create was widely used to construct Instances with property tables.",
    "LoadLibrary('RbxGui') provided CreateSlider, CreateDropDownMenu, CreateHelpDialog, and CreateScrollingFrame.",
    "LoadLibrary('RbxStamper') powered Stamp Tool / Welcome to Roblox Building stamper logic.",
};
static const char *const LN_YPCALL[] = {"In Luau, pcall supports yielding natively; ypcall is a legacy alias."};
static const char *const LN_GAME[] = {"Common in 2006-2013 free models and classic scripts."};
static const char *const LN_WS[] = {"Modern Luau scripts use lowercase `workspace` or `game:GetService('Workspace')`."};
static const char *const LN_WAIT[] = {
    "Replaced by task.wait() which resumes on the next Heartbeat without 30Hz throttling."};
static const char *const LN_SPAWN[] = {"task.spawn runs immediately; task.defer runs at the next resumption point."};
static const char *const LN_DELAY[] = {"Replaced by task.delay(duration, fn, ...)."};
static const char *const LN_TICK[] = {
    "Replaced by os.clock() for benchmarking and DateTime.now() / GetServerTimeNow() for wall time."};
static const char *const LN_ELAPSED[] = {"Deprecated in favor of os.clock()."};
static const char *const LN_STATS[] = {"Also existed as lowercase `stats()`."};
static const char *const LN_HOPPER[] = {
    "BinType enum selected built-in classic building tools (Script=0, GameTool=1, Grab=2, Clone=3, Hammer=4).",
    "Selected(mouse) and Deselected() events received a legacy Mouse object.",
    "Deprecated in favor of Tool with LocalScript + UserInputService.",
};
static const char *const LN_HINT[] = {"Widely used in 2006-2013 obbies, minigames, and admin scripts."};
static const char *const LN_MSG[] = {
    "Parenting to Workspace showed it to all players; parenting to PlayerGui showed it locally."};
static const char *const LN_BV[] = {
    "Properties: Velocity (Vector3), MaxForce (Vector3), P (float). Superseded by LinearVelocity constraint."};
static const char *const LN_BG[] = {
    "Properties: CFrame, MaxTorque (Vector3), P (float), D (float). Superseded by AlignOrientation."};
static const char *const LN_BP[] = {
    "Properties: Position (Vector3), MaxForce (Vector3), P (float), D (float). Superseded by AlignPosition."};
static const char *const LN_BF[] = {"Superseded by VectorForce with RelativeTo = World."};
static const char *const LN_BT[] = {"Superseded by VectorForce attached to an Attachment."};
static const char *const LN_BAV[] = {"Superseded by AngularVelocity constraint."};
static const char *const LN_RP[] = {"Included Fire(), Abort(), and ReachedTarget event."};
static const char *const LN_HAT[] = {"Still exists for backwards compatibility with older catalog items."};
static const char *const LN_GUIMAIN[] = {"Replaced by ScreenGui."};
static const char *const LN_MANWELD[] = {"Replaced by WeldConstraint."};
static const char *const LN_POINTS[] = {"Player Points feature was retired in 2019."};
static const char *const LN_CHILDREN[] = {"Very common in 2006-2014 scripts."};
static const char *const LN_remove[] = {
    "Unlike Destroy(), Remove() did not disconnect RBXScriptConnections, causing memory leaks."};
static const char *const LN_Remove[] = {"Use Instance:Destroy() instead."};
static const char *const LN_CONNECT[] = {"Also `disconnect()` -> `Disconnect()` and `wait()` -> `Wait()`."};
static const char *const LN_MAKEJOINTS[] = {"Also existed on BasePart as BasePart:MakeJoints()."};
static const char *const LN_BREAKJOINTS[] = {
    "Classic kill-brick scripts called `character:BreakJoints()` or `hit.Parent:breakJoints()`."};
static const char *const LN_SPPCF[] = {
    "Accumulated floating-point drift on repeated calls; superseded by Model:PivotTo(cframe)."};
static const char *const LN_GPPCF[] = {"Superseded by Model:GetPivot()."};
static const char *const LN_GMCF[] = {"Replaced by Model:GetBoundingBox()."};
static const char *const LN_FPOR[] = {
    "Along with FindPartOnRayWithIgnoreList and FindPartOnRayWithWhitelist; superseded by workspace:Raycast(origin, dir, RaycastParams)."};
static const char *const LN_LOADANIM[] = {
    "Deprecated in favor of calling LoadAnimation on the Humanoid's child Animator instance."};
static const char *const LN_FE[] = {
    "Pre-2018 (FilteringEnabled = false / Experimental Mode): LocalScripts could directly mutate Workspace parts, Humanoids, and values and changes replicated to the server and other clients.",
    "Post-2018: Workspace.FilteringEnabled is always true; clients must use RemoteEvent/RemoteFunction to ask the server to mutate game state.",
};
static const char *const LN_VEL[] = {
    "Replaced by AssemblyLinearVelocity in 2021; still widely used in classic scripts and conveyors."};
static const char *const LN_ROTVEL[] = {"Replaced by AssemblyAngularVelocity."};

static const legacy_entry LEGACY_APIS[] = {
    {"LoadLibrary", "global", NULL, NULL, "2011-2020", "removed", "ModuleScript / ReplicatedStorage modules",
     "Loaded built-in Roblox utility libraries ('RbxGui', 'RbxUtility', 'RbxStamper'). Removed in February 2020.",
     LN_LOADLIB, 3, NULL, 0},
    {"ypcall", "global", NULL, NULL, "2011-2021", "deprecated", "pcall",
     "Yielding protected call. Historically required instead of pcall when calling yielding APIs; pcall has supported yielding since 2016.",
     LN_YPCALL, 1, NULL, 0},
    {"Game", "global", NULL, NULL, "2006-present", "legacy-alias", "game",
     "Deprecated PascalCase alias for the DataModel global `game`.", LN_GAME, 1, NULL, 0},
    {"Workspace", "global", NULL, NULL, "2006-present", "legacy-alias", "workspace",
     "Deprecated PascalCase alias for the `workspace` global referencing the Workspace service.", LN_WS, 1, NULL, 0},
    {"wait", "global", NULL, NULL, "2006-present", "deprecated", "task.wait", "Legacy 30Hz throttled yield function.",
     LN_WAIT, 1, NULL, 0},
    {"spawn", "global", NULL, NULL, "2011-present", "deprecated", "task.spawn / task.defer",
     "Legacy coroutine scheduler with an implicit ~1/30s delay before starting.", LN_SPAWN, 1, NULL, 0},
    {"delay", "global", NULL, NULL, "2008-present", "deprecated", "task.delay",
     "Legacy delayed callback scheduler subject to 30Hz throttling.", LN_DELAY, 1, NULL, 0},
    {"tick", "global", NULL, NULL, "2008-present", "deprecated", "os.clock / workspace:GetServerTimeNow / DateTime.now",
     "Returns local machine UNIX timestamp in seconds (timezone/clock-skew sensitive).", LN_TICK, 1, NULL, 0},
    {"elapsedTime", "global", NULL, NULL, "2008-present", "deprecated", "os.clock",
     "Returns seconds since the Roblox instance started.", LN_ELAPSED, 1, NULL, 0},
    {"Version", "global", NULL, NULL, "2006-present", "legacy-alias", "version",
     "Deprecated PascalCase alias for version() returning the client/server version string.", NULL, 0, NULL, 0},
    {"Stats", "global", NULL, NULL, "2008-present", "legacy-alias", "game:GetService('Stats')",
     "Deprecated global function returning the Stats service.", LN_STATS, 1, NULL, 0},
    {"HopperBin", "class", NULL, "BackpackItem", "2006-2016", "deprecated", "Tool",
     "Classic Roblox inventory item (Grab, Clone, Hammer, GameTool, Script) used before Tool replaced it.", LN_HOPPER,
     3, LMEM_HOPPERBIN, 4},
    {"Hint", "class", NULL, "Message", "2006-2014", "deprecated", "ScreenGui + TextLabel",
     "Classic black banner bar at the top of the screen displaying its Text property to all players (or one player when parented to PlayerGui).",
     LN_HINT, 1, LMEM_HINT, 1},
    {"Message", "class", NULL, "Instance", "2006-2014", "deprecated", "ScreenGui + TextLabel",
     "Classic full-screen translucent grey overlay displaying centered Text across the viewport.", LN_MSG, 1,
     LMEM_MESSAGE, 1},
    {"BodyVelocity", "class", NULL, "BodyMover", "2006-2022", "deprecated", "LinearVelocity",
     "Legacy BodyMover that applies a force to maintain a constant linear Velocity up to MaxForce.", LN_BV, 1, NULL, 0},
    {"BodyGyro", "class", NULL, "BodyMover", "2006-2022", "deprecated", "AlignOrientation",
     "Legacy BodyMover that applies torque to match a target CFrame orientation.", LN_BG, 1, NULL, 0},
    {"BodyPosition", "class", NULL, "BodyMover", "2006-2022", "deprecated", "AlignPosition",
     "Legacy BodyMover that applies force to move a part toward a target Position.", LN_BP, 1, NULL, 0},
    {"BodyForce", "class", NULL, "BodyMover", "2006-2022", "deprecated", "VectorForce",
     "Legacy BodyMover applying a constant world-space Force (Vector3) to its parent BasePart.", LN_BF, 1, NULL, 0},
    {"BodyThrust", "class", NULL, "BodyMover", "2006-2022", "deprecated", "VectorForce",
     "Legacy BodyMover applying an object-space Force at an offset Location.", LN_BT, 1, NULL, 0},
    {"BodyAngularVelocity", "class", NULL, "BodyMover", "2007-2022", "deprecated", "AngularVelocity",
     "Legacy BodyMover maintaining constant AngularVelocity up to MaxTorque.", LN_BAV, 1, NULL, 0},
    {"RocketPropulsion", "class", NULL, "BodyMover", "2008-2022", "deprecated",
     "AlignPosition + AlignOrientation / LineForce",
     "Legacy homing BodyMover that steered a part toward a Target BasePart or TargetOffset.", LN_RP, 1, NULL, 0},
    {"Hat", "class", NULL, "Accoutrement", "2007-2016", "deprecated", "Accessory",
     "Classic character headwear class superseded by Accessory (which uses Attachments instead of AttachmentPos/Forward/Right/Up).",
     LN_HAT, 1, NULL, 0},
    {"GuiMain", "class", NULL, "ScreenGui", "2009-2012", "deprecated", "ScreenGui", "Early predecessor to ScreenGui.",
     LN_GUIMAIN, 1, NULL, 0},
    {"ManualWeld", "class", NULL, "ManualSurfaceJointInstance", "2010-2020", "deprecated", "WeldConstraint",
     "Legacy surface weld created by Studio dragging/Join Surfaces.", LN_MANWELD, 1, NULL, 0},
    {"Glue", "class", NULL, "JointInstance", "2006-2019", "deprecated", "WeldConstraint",
     "Classic breakable surface joint corresponding to Enum.SurfaceType.Glue.", NULL, 0, NULL, 0},
    {"Snap", "class", NULL, "JointInstance", "2006-2019", "deprecated", "WeldConstraint",
     "Classic stud-to-inlet rigid surface joint created by MakeJoints.", NULL, 0, NULL, 0},
    {"Flag", "class", NULL, "Tool", "2007-2014", "deprecated", "Custom Tool + Script",
     "Classic Capture-The-Flag built-in tool paired with FlagStand.", NULL, 0, NULL, 0},
    {"FlagStand", "class", NULL, "Part", "2007-2014", "deprecated", "Custom Part + Script",
     "Classic Capture-The-Flag stand paired with Flag and Teams.", NULL, 0, NULL, 0},
    {"PointsService", "class", NULL, "Instance", "2014-2019", "deprecated", "DataStoreService / OrderedDataStore",
     "Deprecated Player Points leaderboard service (AwardPoints, GetGamePointBalance).", LN_POINTS, 1, NULL, 0},
    {"GamePassService", "class", NULL, "Instance", "2012-2018", "deprecated",
     "MarketplaceService:UserOwnsGamePassAsync", "Legacy service with PlayerHasPass; replaced by MarketplaceService.",
     NULL, 0, NULL, 0},
    {"children", "method", "Instance", NULL, "2006-present", "legacy-alias", "Instance:GetChildren",
     "Deprecated lowercase alias for Instance:GetChildren().", LN_CHILDREN, 1, NULL, 0},
    {"getChildren", "method", "Instance", NULL, "2006-present", "legacy-alias", "Instance:GetChildren",
     "Deprecated camelCase alias for Instance:GetChildren().", NULL, 0, NULL, 0},
    {"remove", "method", "Instance", NULL, "2006-present", "deprecated", "Instance:Destroy",
     "Deprecated alias for Instance:Remove(). Sets Parent to nil without disconnecting events or locking Parent.",
     LN_remove, 1, NULL, 0},
    {"Remove", "method", "Instance", NULL, "2006-present", "deprecated", "Instance:Destroy",
     "Sets Instance.Parent to nil recursively without locking Parent or disconnecting events.", LN_Remove, 1, NULL, 0},
    {"clone", "method", "Instance", NULL, "2006-present", "legacy-alias", "Instance:Clone",
     "Deprecated lowercase alias for Instance:Clone().", NULL, 0, NULL, 0},
    {"findFirstChild", "method", "Instance", NULL, "2006-present", "legacy-alias", "Instance:FindFirstChild",
     "Deprecated camelCase alias for Instance:FindFirstChild().", NULL, 0, NULL, 0},
    {"isA", "method", "Instance", NULL, "2006-present", "legacy-alias", "Instance:IsA",
     "Deprecated camelCase alias for Instance:IsA().", NULL, 0, NULL, 0},
    {"isDescendantOf", "method", "Instance", NULL, "2008-present", "legacy-alias", "Instance:IsDescendantOf",
     "Deprecated camelCase alias for Instance:IsDescendantOf().", NULL, 0, NULL, 0},
    {"connect", "method", "RBXScriptSignal", NULL, "2006-present", "legacy-alias", "RBXScriptSignal:Connect",
     "Deprecated lowercase alias for RBXScriptSignal:Connect().", LN_CONNECT, 1, NULL, 0},
    {"disconnect", "method", "RBXScriptConnection", NULL, "2006-present", "legacy-alias",
     "RBXScriptConnection:Disconnect", "Deprecated lowercase alias for RBXScriptConnection:Disconnect().", NULL, 0,
     NULL, 0},
    {"service", "method", "ServiceProvider", NULL, "2007-present", "legacy-alias", "ServiceProvider:GetService",
     "Deprecated lowercase alias for game:GetService().", NULL, 0, NULL, 0},
    {"makeJoints", "method", "Model", NULL, "2006-2020", "deprecated", "WeldConstraint / JointInstance",
     "Deprecated lowercase alias for Model:MakeJoints(). Created Snap/Weld/Glue joints on touching surfaces.",
     LN_MAKEJOINTS, 1, NULL, 0},
    {"breakJoints", "method", "Model", NULL, "2006-present", "deprecated", "Manual joint removal",
     "Deprecated lowercase alias for Model:BreakJoints(). Broke all joints connected to parts in the Model (and killed Humanoids).",
     LN_BREAKJOINTS, 1, NULL, 0},
    {"SetPrimaryPartCFrame", "method", "Model", NULL, "2014-2021", "deprecated", "PVInstance:PivotTo",
     "Moved a Model by setting its PrimaryPart CFrame and offsetting all other parts relative to it.", LN_SPPCF, 1,
     NULL, 0},
    {"GetPrimaryPartCFrame", "method", "Model", NULL, "2014-2021", "deprecated", "PVInstance:GetPivot",
     "Returned the CFrame of Model.PrimaryPart (errored if PrimaryPart was nil).", LN_GPPCF, 1, NULL, 0},
    {"GetModelCFrame", "method", "Model", NULL, "2008-2016", "deprecated", "Model:GetBoundingBox / PVInstance:GetPivot",
     "Returned the bounding-box center CFrame of a Model.", LN_GMCF, 1, NULL, 0},
    {"GetModelSize", "method", "Model", NULL, "2008-2016", "deprecated", "Model:GetExtentsSize / Model:GetBoundingBox",
     "Returned the Vector3 size of a Model's bounding box.", NULL, 0, NULL, 0},
    {"FindPartOnRay", "method", "Workspace", NULL, "2010-2020", "deprecated", "WorldRoot:Raycast",
     "Legacy raycasting method taking a Ray object and returning (hitPart, hitPos, surfaceNormal, material).", LN_FPOR,
     1, NULL, 0},
    {"LoadAnimation", "method", "Humanoid", NULL, "2013-2020", "deprecated", "Animator:LoadAnimation",
     "Loaded an Animation onto a Humanoid directly.", LN_LOADANIM, 1, NULL, 0},
    {"FilteringEnabled", "property", "Workspace", NULL, "2014-present", "legacy-behavior",
     "Always enabled (RemoteEvent / RemoteFunction for client-server replication)",
     "Boolean property on Workspace that historically toggled client-to-server replication filtering. Forced permanently true for all games in 2018 (Experimental Mode removed).",
     LN_FE, 2, NULL, 0},
    {"Velocity", "property", "BasePart", NULL, "2006-2021", "deprecated", "BasePart.AssemblyLinearVelocity",
     "Legacy linear velocity vector of a BasePart (also used for conveyor belts when Anchored = true).", LN_VEL, 1,
     NULL, 0},
    {"RotVelocity", "property", "BasePart", NULL, "2006-2021", "deprecated", "BasePart.AssemblyAngularVelocity",
     "Legacy angular velocity vector of a BasePart.", LN_ROTVEL, 1, NULL, 0},
};
static const size_t LEGACY_API_COUNT = sizeof(LEGACY_APIS) / sizeof(LEGACY_APIS[0]);

static void write_legacy_entry_json(hw_buf *b, const legacy_entry *e) {
	buf_puts(b, "{\"name\":");
	buf_json_str(b, e->name);
	buf_puts(b, ",\"kind\":");
	buf_json_str(b, e->kind);
	buf_puts(b, ",\"owner\":");
	buf_json_str_or_null(b, e->owner);
	if (e->superclass) {
		buf_puts(b, ",\"superclass\":");
		buf_json_str(b, e->superclass);
	}
	buf_puts(b, ",\"era\":");
	buf_json_str(b, e->era);
	buf_puts(b, ",\"status\":");
	buf_json_str(b, e->status);
	buf_puts(b, ",\"replacement\":");
	buf_json_str(b, e->replacement);
	buf_puts(b, ",\"summary\":");
	buf_json_str(b, e->summary);
	buf_puts(b, ",\"notes\":");
	buf_json_str_array(b, e->notes, e->note_count);
	if (e->member_count > 0) {
		buf_puts(b, ",\"members\":[");
		for (size_t i = 0; i < e->member_count; i++) {
			const legacy_member *m = &e->members[i];
			if (i > 0) buf_puts(b, ",");
			buf_puts(b, "{\"name\":");
			buf_json_str(b, m->name);
			buf_puts(b, ",\"kind\":");
			buf_json_str(b, m->kind);
			if (m->value_type) {
				buf_puts(b, ",\"valueType\":");
				buf_json_str(b, m->value_type);
			}
			if (m->params || strcmp(m->kind, "Event") == 0) {
				buf_puts(b, ",\"parameters\":[");
				for (size_t pi = 0; pi < m->param_count; pi++) {
					if (pi > 0) buf_puts(b, ",");
					buf_puts(b, "{\"name\":");
					buf_json_str(b, m->params[pi].name);
					buf_puts(b, ",\"type\":");
					buf_json_str(b, m->params[pi].type);
					buf_puts(b, "}");
				}
				buf_puts(b, "]");
			}
			buf_puts(b, ",\"tags\":");
			buf_json_str_array(b, m->tags, m->tag_count);
			buf_puts(b, "}");
		}
		buf_puts(b, "]");
	}
	buf_puts(b, "}");
}

static void write_legacy_member_json(hw_buf *b, const legacy_member *m) {
	buf_puts(b, "{\"name\":");
	buf_json_str(b, m->name);
	buf_puts(b, ",\"kind\":");
	buf_json_str(b, m->kind);
	if (m->value_type) {
		buf_puts(b, ",\"valueType\":");
		buf_json_str(b, m->value_type);
	}
	if (m->params || strcmp(m->kind, "Event") == 0) {
		buf_puts(b, ",\"parameters\":[");
		for (size_t pi = 0; pi < m->param_count; pi++) {
			if (pi > 0) buf_puts(b, ",");
			buf_puts(b, "{\"name\":");
			buf_json_str(b, m->params[pi].name);
			buf_puts(b, ",\"type\":");
			buf_json_str(b, m->params[pi].type);
			buf_puts(b, "}");
		}
		buf_puts(b, "]");
	}
	buf_puts(b, ",\"tags\":");
	buf_json_str_array(b, m->tags, m->tag_count);
	buf_puts(b, "}");
}

// ---- API-Dump data model and streaming parser ------------------------------------------------

typedef struct {
	char *name;
	char *type;
	char *def_val; // NULL if absent
} rbx_param;

typedef struct {
	char *name;
	char *member_type; // Property, Function, Event, Callback
	char *owner;
	char **tags;
	size_t tag_count;
	int deprecated;
	char *security_json; // raw JSON value, e.g. "\"None\"" or "{\"Read\":...}"
	char *thread_safety;
	// Property
	char *category;
	char *value_type;
	char *value_type_category;
	char *serialization_json;
	int read_only;
	int not_scriptable;
	int hidden;
	// Function / Callback / Event
	rbx_param *params;
	size_t param_count;
	char *return_type;
} rbx_member;

typedef struct {
	char *name;
	char *superclass;
	char *memory_category;
	char **tags;
	size_t tag_count;
	int deprecated;
	rbx_member *members;
	size_t member_count;
} rbx_class;

typedef struct {
	char *name;
	long value;
	char **legacy_names;
	size_t legacy_name_count;
	char **tags;
	size_t tag_count;
	int deprecated;
} rbx_enum_item;

typedef struct {
	char *name;
	char **tags;
	size_t tag_count;
	int deprecated;
	rbx_enum_item *items;
	size_t item_count;
} rbx_enum;

typedef struct {
	str_pool pool;
	int has_version;
	long version;
	rbx_class *classes;
	size_t class_count;
	size_t class_cap;
	rbx_enum *enums;
	size_t enum_count;
	size_t enum_cap;
	uint32_t *class_buckets; // 1-based indices into classes[], hashed case-insensitively
	size_t class_mask;
	uint32_t *enum_buckets; // 1-based indices into enums[], hashed case-insensitively
	size_t enum_mask;
	char source[64];
	char cache_path[1024];
	char fetched_at[64];
	time_t loaded_at;
} rbx_dump_index;

static uint64_t rbx_hash_ci(const char *s) {
	uint64_t h = 14695981039346656037ULL;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint64_t)(unsigned char)tolower(*p);
		h *= 1099511628211ULL;
	}
	return h;
}

static uint64_t rbx_hash_pair(const char *a, const char *b) {
	uint64_t h = 14695981039346656037ULL;
	for (const unsigned char *p = (const unsigned char *)a; *p; p++) {
		h ^= (uint64_t)*p;
		h *= 1099511628211ULL;
	}
	h ^= 0x1fULL;
	h *= 1099511628211ULL;
	for (const unsigned char *p = (const unsigned char *)b; *p; p++) {
		h ^= (uint64_t)*p;
		h *= 1099511628211ULL;
	}
	return h;
}

static size_t rbx_next_pow2(size_t n) {
	size_t p = 16;
	while (p < n) {
		if (p > SIZE_MAX / 2) return 0;
		p *= 2;
	}
	return p;
}

static void rbx_index_build_maps(rbx_dump_index *idx) {
	if (idx->class_count > 0) {
		size_t nb = rbx_next_pow2(idx->class_count * 2);
		if (nb > 0) {
			idx->class_buckets = calloc(nb, sizeof(uint32_t));
			if (idx->class_buckets) {
				idx->class_mask = nb - 1;
				for (size_t i = 0; i < idx->class_count; i++) {
					size_t slot = (size_t)rbx_hash_ci(idx->classes[i].name) & idx->class_mask;
					while (idx->class_buckets[slot] != 0) slot = (slot + 1) & idx->class_mask;
					idx->class_buckets[slot] = (uint32_t)(i + 1);
				}
			}
		}
	}
	if (idx->enum_count > 0) {
		size_t nb = rbx_next_pow2(idx->enum_count * 2);
		if (nb > 0) {
			idx->enum_buckets = calloc(nb, sizeof(uint32_t));
			if (idx->enum_buckets) {
				idx->enum_mask = nb - 1;
				for (size_t i = 0; i < idx->enum_count; i++) {
					size_t slot = (size_t)rbx_hash_ci(idx->enums[i].name) & idx->enum_mask;
					while (idx->enum_buckets[slot] != 0) slot = (slot + 1) & idx->enum_mask;
					idx->enum_buckets[slot] = (uint32_t)(i + 1);
				}
			}
		}
	}
}

static void rbx_index_free(rbx_dump_index *idx) {
	if (!idx) return;
	free(idx->class_buckets);
	free(idx->enum_buckets);
	for (size_t i = 0; i < idx->class_count; i++) {
		rbx_class *c = &idx->classes[i];
		free(c->tags);
		for (size_t j = 0; j < c->member_count; j++) {
			free(c->members[j].tags);
			free(c->members[j].params);
		}
		free(c->members);
	}
	free(idx->classes);
	for (size_t i = 0; i < idx->enum_count; i++) {
		rbx_enum *e = &idx->enums[i];
		free(e->tags);
		for (size_t j = 0; j < e->item_count; j++) {
			free(e->items[j].legacy_names);
			free(e->items[j].tags);
		}
		free(e->items);
	}
	free(idx->enums);
	pool_free(&idx->pool);
	free(idx);
}

static char *parse_json_str_pool(const char **pp, str_pool *pool) {
	const char *p = j_ws(*pp);
	if (!p || *p != '"') return NULL;
	hw_buf b;
	hw_buf_init(&b);
	const char *end = j_parse_str_buf(p, &b);
	if (!end) {
		hw_buf_free(&b);
		return NULL;
	}
	char *out = pool_dup_n(pool, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	*pp = end;
	return out;
}

static char **parse_tags_array(const char **pp, str_pool *pool, size_t *count_out, int *dep_out) {
	*count_out = 0;
	if (dep_out) *dep_out = 0;
	const char *p = j_ws(*pp);
	if (!p || *p != '[') {
		*pp = j_skip_val(p);
		return NULL;
	}
	p++;
	char **arr = NULL;
	size_t n = 0, cap = 0;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == ']') {
			if (*p == ']') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		char *tag = NULL;
		if (*p == '"') {
			tag = parse_json_str_pool(&p, pool);
		} else if (*p == '{') {
			const char *end = j_skip_val(p);
			char tmp[256];
			if (j_get_str_obj(p, "PreferredDescriptorName", tmp, sizeof(tmp)) && tmp[0]) {
				tag = pool_sprintf(pool, "PreferredDescriptor:%s", tmp);
			} else if (j_get_str_obj(p, "ThreadSafety", tmp, sizeof(tmp)) && tmp[0]) {
				tag = pool_sprintf(pool, "ThreadSafety:%s", tmp);
			}
			p = end;
		} else {
			p = j_skip_val(p);
		}
		if (tag) {
			if (n == cap) {
				size_t nc = cap ? cap * 2 : 4;
				char **na = realloc(arr, nc * sizeof(char *));
				if (!na) break;
				arr = na;
				cap = nc;
			}
			if (dep_out && strcmp(tag, "Deprecated") == 0) *dep_out = 1;
			arr[n++] = tag;
		}
	}
	*pp = p;
	*count_out = n;
	return arr;
}

static char **parse_str_list_array(const char **pp, str_pool *pool, size_t *count_out) {
	*count_out = 0;
	const char *p = j_ws(*pp);
	if (!p || *p != '[') {
		*pp = j_skip_val(p);
		return NULL;
	}
	p++;
	char **arr = NULL;
	size_t n = 0, cap = 0;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == ']') {
			if (*p == ']') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '"') {
			char *s = parse_json_str_pool(&p, pool);
			if (s) {
				if (n == cap) {
					size_t nc = cap ? cap * 2 : 4;
					char **na = realloc(arr, nc * sizeof(char *));
					if (!na) break;
					arr = na;
					cap = nc;
				}
				arr[n++] = s;
			}
		} else {
			p = j_skip_val(p);
		}
	}
	*pp = p;
	*count_out = n;
	return arr;
}

static int tags_contain(char **tags, size_t count, const char *needle) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(tags[i], needle) == 0) return 1;
	}
	return 0;
}

static char *parse_type_obj(const char **pp, str_pool *pool, char **cat_out) {
	if (cat_out) *cat_out = NULL;
	const char *p = j_ws(*pp);
	if (!p || *p == 'n') {
		*pp = j_skip_val(p);
		return pool_dup(pool, "void");
	}
	if (*p == '"') {
		return parse_json_str_pool(pp, pool);
	}
	if (*p == '{') {
		const char *end = j_skip_val(p);
		char name[128] = "";
		char cat[64] = "";
		(void)j_get_str_obj(p, "Name", name, sizeof(name));
		(void)j_get_str_obj(p, "Category", cat, sizeof(cat));
		if (cat_out && cat[0]) *cat_out = pool_dup(pool, cat);
		*pp = end;
		if (strcmp(cat, "Enum") == 0 && name[0]) return pool_sprintf(pool, "Enum.%s", name);
		return pool_dup(pool, name[0] ? name : "any");
	}
	*pp = j_skip_val(p);
	return pool_dup(pool, "void");
}

static rbx_param *parse_params_array(const char **pp, str_pool *pool, size_t *count_out, int with_default) {
	*count_out = 0;
	const char *p = j_ws(*pp);
	if (!p || *p != '[') {
		*pp = j_skip_val(p);
		return NULL;
	}
	p++;
	rbx_param *arr = NULL;
	size_t n = 0, cap = 0;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == ']') {
			if (*p == ']') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '{') {
			p = j_skip_val(p);
			continue;
		}
		p++;
		rbx_param pr;
		memset(&pr, 0, sizeof(pr));
		for (;;) {
			p = j_ws(p);
			if (!*p || *p == '}') {
				if (*p == '}') p++;
				break;
			}
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p != '"') {
				p = j_skip_val(p);
				continue;
			}
			char kbuf[64] = "";
			const char *kend = j_parse_key_buf(p, kbuf, sizeof(kbuf));
			if (!kend) break;
			p = j_ws(kend);
			if (*p == ':') p = j_ws(p + 1);
			if (strcmp(kbuf, "Name") == 0) {
				pr.name = parse_json_str_pool(&p, pool);
			} else if (strcmp(kbuf, "Type") == 0) {
				pr.type = parse_type_obj(&p, pool, NULL);
			} else if (with_default && strcmp(kbuf, "Default") == 0) {
				pr.def_val = (*p == '"') ? parse_json_str_pool(&p, pool) : NULL;
				if (!pr.def_val) {
					const char *vs = p;
					const char *ve = j_skip_val(p);
					pr.def_val = pool_dup_n(pool, vs, (size_t)(ve - vs));
					p = ve;
				}
			} else {
				p = j_skip_val(p);
			}
		}
		if (n == cap) {
			size_t nc = cap ? cap * 2 : 4;
			rbx_param *na = realloc(arr, nc * sizeof(rbx_param));
			if (!na) break;
			arr = na;
			cap = nc;
		}
		arr[n++] = pr;
	}
	*pp = p;
	*count_out = n;
	return arr;
}

static int parse_member_obj(const char **pp, str_pool *pool, char *owner, rbx_member *m) {
	memset(m, 0, sizeof(*m));
	m->owner = owner;
	const char *p = j_ws(*pp);
	if (!p || *p != '{') {
		*pp = j_skip_val(p);
		return -1;
	}
	p++;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') {
			if (*p == '}') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') {
			p = j_skip_val(p);
			continue;
		}
		char kbuf[64];
		const char *kend = j_parse_key_buf(p, kbuf, sizeof(kbuf));
		if (!kend) break;
		p = j_ws(kend);
		if (*p == ':') p = j_ws(p + 1);

		if (strcmp(kbuf, "Name") == 0) {
			m->name = parse_json_str_pool(&p, pool);
		} else if (strcmp(kbuf, "MemberType") == 0) {
			m->member_type = parse_json_str_pool(&p, pool);
		} else if (strcmp(kbuf, "Tags") == 0) {
			m->tags = parse_tags_array(&p, pool, &m->tag_count, &m->deprecated);
		} else if (strcmp(kbuf, "Security") == 0) {
			const char *vs = p;
			const char *ve = j_skip_val(p);
			m->security_json = pool_dup_n(pool, vs, (size_t)(ve - vs));
			p = ve;
		} else if (strcmp(kbuf, "ThreadSafety") == 0) {
			if (*p == '"')
				m->thread_safety = parse_json_str_pool(&p, pool);
			else
				p = j_skip_val(p);
		} else if (strcmp(kbuf, "Category") == 0) {
			if (*p == '"')
				m->category = parse_json_str_pool(&p, pool);
			else
				p = j_skip_val(p);
		} else if (strcmp(kbuf, "ValueType") == 0) {
			m->value_type = parse_type_obj(&p, pool, &m->value_type_category);
		} else if (strcmp(kbuf, "Serialization") == 0) {
			const char *vs = p;
			const char *ve = j_skip_val(p);
			m->serialization_json = pool_dup_n(pool, vs, (size_t)(ve - vs));
			p = ve;
		} else if (strcmp(kbuf, "ReturnType") == 0) {
			m->return_type = parse_type_obj(&p, pool, NULL);
		} else if (strcmp(kbuf, "Parameters") == 0) {
			m->params = parse_params_array(&p, pool, &m->param_count, 1);
		} else {
			p = j_skip_val(p);
		}
	}
	if (m->tags) {
		m->read_only = tags_contain(m->tags, m->tag_count, "ReadOnly");
		m->not_scriptable = tags_contain(m->tags, m->tag_count, "NotScriptable");
		m->hidden = tags_contain(m->tags, m->tag_count, "Hidden");
	}
	*pp = p;
	return m->name && m->member_type ? 0 : -1;
}

static int parse_class_obj(const char **pp, str_pool *pool, rbx_class *c) {
	memset(c, 0, sizeof(*c));
	const char *p = j_ws(*pp);
	if (!p || *p != '{') {
		*pp = j_skip_val(p);
		return -1;
	}
	p++;
	const char *members_pos = NULL;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') {
			if (*p == '}') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') {
			p = j_skip_val(p);
			continue;
		}
		char kbuf[64];
		const char *kend = j_parse_key_buf(p, kbuf, sizeof(kbuf));
		if (!kend) break;
		p = j_ws(kend);
		if (*p == ':') p = j_ws(p + 1);

		if (strcmp(kbuf, "Name") == 0) {
			c->name = parse_json_str_pool(&p, pool);
		} else if (strcmp(kbuf, "Superclass") == 0) {
			char *sc = parse_json_str_pool(&p, pool);
			c->superclass = (sc && strcmp(sc, "<<<ROOT>>>") != 0 && sc[0]) ? sc : NULL;
		} else if (strcmp(kbuf, "MemoryCategory") == 0) {
			if (*p == '"')
				c->memory_category = parse_json_str_pool(&p, pool);
			else
				p = j_skip_val(p);
		} else if (strcmp(kbuf, "Tags") == 0) {
			c->tags = parse_tags_array(&p, pool, &c->tag_count, &c->deprecated);
		} else if (strcmp(kbuf, "Members") == 0 && *p == '[') {
			members_pos = p;
			p = j_skip_val(p);
		} else {
			p = j_skip_val(p);
		}
	}
	if (c->name && members_pos) {
		const char *mp = members_pos + 1;
		size_t cap = 0;
		for (;;) {
			mp = j_ws(mp);
			if (!*mp || *mp == ']') break;
			if (*mp == ',') {
				mp++;
				continue;
			}
			rbx_member m;
			if (parse_member_obj(&mp, pool, c->name, &m) == 0) {
				if (c->member_count == cap) {
					size_t nc = cap ? cap * 2 : 8;
					rbx_member *na = realloc(c->members, nc * sizeof(rbx_member));
					if (!na) break;
					c->members = na;
					cap = nc;
				}
				c->members[c->member_count++] = m;
			} else {
				free(m.tags);
				free(m.params);
			}
		}
	}
	*pp = p;
	return c->name ? 0 : -1;
}

static int parse_enum_obj(const char **pp, str_pool *pool, rbx_enum *e) {
	memset(e, 0, sizeof(*e));
	const char *p = j_ws(*pp);
	if (!p || *p != '{') {
		*pp = j_skip_val(p);
		return -1;
	}
	p++;
	size_t icap = 0;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') {
			if (*p == '}') p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') {
			p = j_skip_val(p);
			continue;
		}
		char kbuf[64];
		const char *kend = j_parse_key_buf(p, kbuf, sizeof(kbuf));
		if (!kend) break;
		p = j_ws(kend);
		if (*p == ':') p = j_ws(p + 1);

		if (strcmp(kbuf, "Name") == 0) {
			e->name = parse_json_str_pool(&p, pool);
		} else if (strcmp(kbuf, "Tags") == 0) {
			e->tags = parse_tags_array(&p, pool, &e->tag_count, &e->deprecated);
		} else if (strcmp(kbuf, "Items") == 0 && *p == '[') {
			p++;
			for (;;) {
				p = j_ws(p);
				if (!*p || *p == ']') {
					if (*p == ']') p++;
					break;
				}
				if (*p == ',') {
					p++;
					continue;
				}
				if (*p != '{') {
					p = j_skip_val(p);
					continue;
				}
				p++;
				rbx_enum_item it;
				memset(&it, 0, sizeof(it));
				for (;;) {
					p = j_ws(p);
					if (!*p || *p == '}') {
						if (*p == '}') p++;
						break;
					}
					if (*p == ',') {
						p++;
						continue;
					}
					if (*p != '"') {
						p = j_skip_val(p);
						continue;
					}
					char ikbuf[64];
					const char *ikend = j_parse_key_buf(p, ikbuf, sizeof(ikbuf));
					if (!ikend) break;
					p = j_ws(ikend);
					if (*p == ':') p = j_ws(p + 1);
					if (strcmp(ikbuf, "Name") == 0) {
						it.name = parse_json_str_pool(&p, pool);
					} else if (strcmp(ikbuf, "Value") == 0) {
						it.value = strtol(p, NULL, 10);
						p = j_skip_val(p);
					} else if (strcmp(ikbuf, "LegacyNames") == 0) {
						it.legacy_names = parse_str_list_array(&p, pool, &it.legacy_name_count);
					} else if (strcmp(ikbuf, "Tags") == 0) {
						it.tags = parse_tags_array(&p, pool, &it.tag_count, &it.deprecated);
					} else {
						p = j_skip_val(p);
					}
				}
				if (it.name) {
					if (e->item_count == icap) {
						size_t nc = icap ? icap * 2 : 8;
						rbx_enum_item *na = realloc(e->items, nc * sizeof(rbx_enum_item));
						if (!na) break;
						e->items = na;
						icap = nc;
					}
					e->items[e->item_count++] = it;
				}
			}
		} else {
			p = j_skip_val(p);
		}
	}
	*pp = p;
	return e->name ? 0 : -1;
}

static rbx_dump_index *parse_api_dump_json(const char *json, const char *source, const char *cache_path,
                                           const char *fetched_at) {
	const char *p = j_ws(json);
	if (!p || *p != '{') return NULL;
	rbx_dump_index *idx = calloc(1, sizeof(*idx));
	if (!idx) return NULL;
	snprintf(idx->source, sizeof(idx->source), "%s", source ? source : "unknown");
	snprintf(idx->cache_path, sizeof(idx->cache_path), "%s", cache_path ? cache_path : "");
	snprintf(idx->fetched_at, sizeof(idx->fetched_at), "%s", fetched_at ? fetched_at : "");
	idx->loaded_at = time(NULL);

	p++;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') break;
		char kbuf[64];
		const char *kend = j_parse_key_buf(p, kbuf, sizeof(kbuf));
		if (!kend) {
			rbx_index_free(idx);
			return NULL;
		}
		p = j_ws(kend);
		if (*p != ':') {
			rbx_index_free(idx);
			return NULL;
		}
		p = j_ws(p + 1);

		if (strcmp(kbuf, "Version") == 0) {
			idx->has_version = 1;
			idx->version = strtol(p, NULL, 10);
			p = j_skip_val(p);
		} else if (strcmp(kbuf, "Classes") == 0 && *p == '[') {
			p++;
			for (;;) {
				p = j_ws(p);
				if (!*p || *p == ']') {
					if (*p == ']') p++;
					break;
				}
				if (*p == ',') {
					p++;
					continue;
				}
				rbx_class c;
				if (parse_class_obj(&p, &idx->pool, &c) == 0) {
					if (idx->class_count == idx->class_cap) {
						size_t nc = idx->class_cap ? idx->class_cap * 2 : 512;
						rbx_class *na = realloc(idx->classes, nc * sizeof(rbx_class));
						if (!na) break;
						idx->classes = na;
						idx->class_cap = nc;
					}
					idx->classes[idx->class_count++] = c;
				}
			}
		} else if (strcmp(kbuf, "Enums") == 0 && *p == '[') {
			p++;
			for (;;) {
				p = j_ws(p);
				if (!*p || *p == ']') {
					if (*p == ']') p++;
					break;
				}
				if (*p == ',') {
					p++;
					continue;
				}
				rbx_enum e;
				if (parse_enum_obj(&p, &idx->pool, &e) == 0) {
					if (idx->enum_count == idx->enum_cap) {
						size_t nc = idx->enum_cap ? idx->enum_cap * 2 : 256;
						rbx_enum *na = realloc(idx->enums, nc * sizeof(rbx_enum));
						if (!na) break;
						idx->enums = na;
						idx->enum_cap = nc;
					}
					idx->enums[idx->enum_count++] = e;
				}
			}
		} else {
			p = j_skip_val(p);
		}
	}
	rbx_index_build_maps(idx);
	return idx;
}

static pthread_mutex_t g_idx_mu = PTHREAD_MUTEX_INITIALIZER;
static rbx_dump_index *g_idx = NULL;

static rbx_dump_index *rbx_get_index(char *err_out, size_t err_cap) {
	char cache_dir[768];
	char cache_path[1024];
	char url[512];
	resolve_cache_dir(cache_dir, sizeof(cache_dir));
	resolve_api_dump_url(url, sizeof(url));
	snprintf(cache_path, sizeof(cache_path), "%s/API-Dump.json", cache_dir);
	time_t now = time(NULL);

	pthread_mutex_lock(&g_idx_mu);
	if (g_idx && strcmp(g_idx->cache_path, cache_path) == 0 && (now - g_idx->loaded_at) < RBX_DEFAULT_CACHE_TTL_S) {
		rbx_dump_index *ret = g_idx;
		pthread_mutex_unlock(&g_idx_mu);
		return ret;
	}

	struct stat st;
	int have_disk = (stat(cache_path, &st) == 0 && st.st_size > 1000);
	if (have_disk && (now - st.st_mtime) < RBX_DEFAULT_CACHE_TTL_S) {
		char *raw = read_file_all(cache_path, NULL);
		if (raw) {
			char ts[64];
			format_iso_utc(st.st_mtime, ts, sizeof(ts));
			rbx_dump_index *idx = parse_api_dump_json(raw, "disk-cache", cache_path, ts);
			free(raw);
			if (idx) {
				rbx_index_free(g_idx);
				g_idx = idx;
				pthread_mutex_unlock(&g_idx_mu);
				return g_idx;
			}
		}
	}

	hw_buf resp;
	hw_buf_init(&resp);
	long status = 0;
	char http_err[256] = "";
	int rc = rbx_http_get(url, "application/json", 20000L, &resp, &status, http_err, sizeof(http_err));
	if (rc == 0 && status >= 200 && status < 300 && hw_buf_avail(&resp) > 0) {
		const char *text = (const char *)hw_buf_head(&resp);
		size_t avail = hw_buf_avail(&resp);
		size_t tlen = (avail > 0 && text[avail - 1] == '\0') ? (avail - 1) : avail;
		char ts[64];
		format_iso_utc(now, ts, sizeof(ts));
		rbx_dump_index *idx = parse_api_dump_json(text, "live-fetch", cache_path, ts);
		if (idx) {
			mkdir_p(cache_dir);
			(void)write_file_atomic(cache_path, text, tlen);
			hw_buf_free(&resp);
			rbx_index_free(g_idx);
			g_idx = idx;
			pthread_mutex_unlock(&g_idx_mu);
			return g_idx;
		}
	}
	hw_buf_free(&resp);

	// Fall back to stale disk cache if live fetch failed.
	if (have_disk) {
		char *raw = read_file_all(cache_path, NULL);
		if (raw) {
			char ts[64];
			format_iso_utc(st.st_mtime, ts, sizeof(ts));
			rbx_dump_index *idx = parse_api_dump_json(raw, "stale-disk-cache", cache_path, ts);
			free(raw);
			if (idx) {
				rbx_index_free(g_idx);
				g_idx = idx;
				pthread_mutex_unlock(&g_idx_mu);
				return g_idx;
			}
		}
	}

	pthread_mutex_unlock(&g_idx_mu);
	if (err_out && err_cap > 0) {
		if (status > 0)
			snprintf(err_out, err_cap, "HTTP %ld fetching %.300s", status, url);
		else if (http_err[0])
			snprintf(err_out, err_cap, "%.*s", (int)(err_cap - 1), http_err);
		else
			snprintf(err_out, err_cap, "Failed to load API-Dump.json from %.300s", url);
	}
	return NULL;
}

// ---- Lookup helpers --------------------------------------------------------------------------

static const rbx_class *find_class_exact(const rbx_dump_index *idx, const char *name) {
	if (!idx || !name) return NULL;
	if (idx->class_buckets) {
		size_t slot = (size_t)rbx_hash_ci(name) & idx->class_mask;
		while (idx->class_buckets[slot] != 0) {
			const rbx_class *c = &idx->classes[idx->class_buckets[slot] - 1];
			if (strcmp(c->name, name) == 0) return c;
			slot = (slot + 1) & idx->class_mask;
		}
		return NULL;
	}
	for (size_t i = 0; i < idx->class_count; i++) {
		if (strcmp(idx->classes[i].name, name) == 0) return &idx->classes[i];
	}
	return NULL;
}

static const rbx_class *find_class_ci(const rbx_dump_index *idx, const char *name) {
	if (!idx || !name) return NULL;
	if (idx->class_buckets) {
		const rbx_class *ci_hit = NULL;
		size_t slot = (size_t)rbx_hash_ci(name) & idx->class_mask;
		while (idx->class_buckets[slot] != 0) {
			const rbx_class *c = &idx->classes[idx->class_buckets[slot] - 1];
			if (strcmp(c->name, name) == 0) return c;
			if (!ci_hit && strcasecmp(c->name, name) == 0) ci_hit = c;
			slot = (slot + 1) & idx->class_mask;
		}
		return ci_hit;
	}
	const rbx_class *exact = find_class_exact(idx, name);
	if (exact) return exact;
	for (size_t i = 0; i < idx->class_count; i++) {
		if (strcasecmp(idx->classes[i].name, name) == 0) return &idx->classes[i];
	}
	return NULL;
}

static const rbx_enum *find_enum_ci(const rbx_dump_index *idx, const char *name) {
	if (!idx || !name) return NULL;
	if (idx->enum_buckets) {
		const rbx_enum *ci_hit = NULL;
		size_t slot = (size_t)rbx_hash_ci(name) & idx->enum_mask;
		while (idx->enum_buckets[slot] != 0) {
			const rbx_enum *e = &idx->enums[idx->enum_buckets[slot] - 1];
			if (strcmp(e->name, name) == 0) return e;
			if (!ci_hit && strcasecmp(e->name, name) == 0) ci_hit = e;
			slot = (slot + 1) & idx->enum_mask;
		}
		return ci_hit;
	}
	for (size_t i = 0; i < idx->enum_count; i++) {
		if (strcmp(idx->enums[i].name, name) == 0) return &idx->enums[i];
	}
	for (size_t i = 0; i < idx->enum_count; i++) {
		if (strcasecmp(idx->enums[i].name, name) == 0) return &idx->enums[i];
	}
	return NULL;
}

static void write_member_json(hw_buf *b, const rbx_member *m, const char *inherited_from) {
	buf_puts(b, "{\"name\":");
	buf_json_str(b, m->name);
	buf_puts(b, ",\"memberType\":");
	buf_json_str(b, m->member_type);
	buf_puts(b, ",\"owner\":");
	buf_json_str(b, m->owner);
	buf_puts(b, ",\"tags\":");
	buf_json_str_array_mut(b, m->tags, m->tag_count);
	buf_printf(b, ",\"deprecated\":%s,\"security\":", m->deprecated ? "true" : "false");
	buf_puts(b, m->security_json ? m->security_json : "\"None\"");
	buf_puts(b, ",\"threadSafety\":");
	buf_json_str_or_null(b, m->thread_safety);
	if (strcmp(m->member_type, "Property") == 0) {
		buf_puts(b, ",\"category\":");
		buf_json_str_or_null(b, m->category);
		buf_puts(b, ",\"valueType\":");
		buf_json_str(b, m->value_type ? m->value_type : "void");
		buf_puts(b, ",\"valueTypeCategory\":");
		buf_json_str_or_null(b, m->value_type_category);
		buf_puts(b, ",\"serialization\":");
		buf_puts(b, m->serialization_json ? m->serialization_json : "null");
		buf_printf(b, ",\"readOnly\":%s,\"notScriptable\":%s,\"hidden\":%s", m->read_only ? "true" : "false",
		           m->not_scriptable ? "true" : "false", m->hidden ? "true" : "false");
	} else if (strcmp(m->member_type, "Function") == 0 || strcmp(m->member_type, "Callback") == 0) {
		buf_puts(b, ",\"parameters\":[");
		for (size_t i = 0; i < m->param_count; i++) {
			if (i > 0) buf_puts(b, ",");
			buf_puts(b, "{\"name\":");
			buf_json_str(b, m->params[i].name);
			buf_puts(b, ",\"type\":");
			buf_json_str(b, m->params[i].type ? m->params[i].type : "any");
			if (m->params[i].def_val) {
				buf_puts(b, ",\"default\":");
				buf_json_str(b, m->params[i].def_val);
			}
			buf_puts(b, "}");
		}
		buf_puts(b, "],\"returnType\":");
		buf_json_str(b, m->return_type ? m->return_type : "void");
	} else if (strcmp(m->member_type, "Event") == 0) {
		buf_puts(b, ",\"parameters\":[");
		for (size_t i = 0; i < m->param_count; i++) {
			if (i > 0) buf_puts(b, ",");
			buf_puts(b, "{\"name\":");
			buf_json_str(b, m->params[i].name);
			buf_puts(b, ",\"type\":");
			buf_json_str(b, m->params[i].type ? m->params[i].type : "any");
			buf_puts(b, "}");
		}
		buf_puts(b, "]");
	}
	if (inherited_from) {
		buf_puts(b, ",\"inheritedFrom\":");
		buf_json_str(b, inherited_from);
	}
	buf_puts(b, "}");
}

static int cmp_cstr_ptr(const void *a, const void *b) {
	const char *sa = *(const char *const *)a;
	const char *sb = *(const char *const *)b;
	return strcmp(sa, sb);
}

// ---- Tool 1: roblox_api_class ----------------------------------------------------------------

typedef struct {
	const rbx_member *m;
	const char *inherited_from;
} refl_mem_item;

static void write_class_reflection_json(const rbx_dump_index *idx, const char *name, int include_inherited,
                                        int include_deprecated, hw_buf *out, int *is_error) {
	char query[256];
	snprintf(query, sizeof(query), "%s", name);
	trim_inplace(query);
	if (!query[0]) {
		finish_err(out, is_error, "Class name must be a non-empty string.");
		return;
	}

	const rbx_class *cls = find_class_ci(idx, query);
	const legacy_entry *leg_matches[16];
	size_t leg_count = 0;
	const legacy_entry *leg_cls = NULL;
	for (size_t i = 0; i < LEGACY_API_COUNT; i++) {
		if (strcasecmp(LEGACY_APIS[i].name, query) == 0) {
			if (leg_count < 16) leg_matches[leg_count++] = &LEGACY_APIS[i];
			if (!leg_cls && strcmp(LEGACY_APIS[i].kind, "class") == 0) leg_cls = &LEGACY_APIS[i];
		}
	}

	if (!cls && !leg_cls) {
		if (leg_count > 0) {
			buf_puts(out, "{\"ok\":true,\"foundInApiDump\":false,\"legacyOnly\":true,\"name\":");
			buf_json_str(out, leg_matches[0]->name);
			buf_puts(out, ",\"legacyEntries\":[");
			for (size_t i = 0; i < leg_count; i++) {
				if (i > 0) buf_puts(out, ",");
				write_legacy_entry_json(out, leg_matches[i]);
			}
			char note[384];
			snprintf(note, sizeof(note), "'%s' is a historical/legacy Roblox %s rather than an API-Dump class.", query,
			         leg_matches[0]->kind);
			buf_puts(out, "],\"note\":");
			buf_json_str(out, note);
			buf_puts(out, "}\n");
			(void)hw_buf_append_u8(out, '\0');
			if (is_error) *is_error = 0;
			return;
		}
		char emsg[384];
		snprintf(emsg, sizeof(emsg), "Roblox class '%s' not found in API-Dump (%zu classes) or legacy table.", query,
		         idx->class_count);
		finish_err(out, is_error, emsg);
		return;
	}

	if (!cls && leg_cls) {
		buf_puts(out, "{\"ok\":true,\"foundInApiDump\":false,\"legacyOnly\":true,\"name\":");
		buf_json_str(out, leg_cls->name);
		buf_puts(out, ",\"superclass\":");
		buf_json_str(out, leg_cls->superclass ? leg_cls->superclass : "Instance");
		buf_puts(out, ",\"superclassChain\":[");
		if (leg_cls->superclass) {
			buf_json_str(out, leg_cls->superclass);
			buf_puts(out, ",\"Instance\",\"Object\"");
		} else {
			buf_puts(out, "\"Instance\",\"Object\"");
		}
		buf_puts(out, "],\"tags\":[\"Deprecated\",\"Legacy\"],\"deprecated\":true");
		static const char *const groups[] = {"properties", "methods", "events", "callbacks"};
		for (size_t gi = 0; gi < 4; gi++) {
			buf_printf(out, ",\"%s\":[", groups[gi]);
			int first = 1;
			for (size_t mi = 0; mi < leg_cls->member_count; mi++) {
				const legacy_member *m = &leg_cls->members[mi];
				int match = 0;
				if (gi == 0 && strcmp(m->kind, "Property") == 0) match = 1;
				if (gi == 1 && (strcmp(m->kind, "Function") == 0 || strcmp(m->kind, "Method") == 0)) match = 1;
				if (gi == 2 && strcmp(m->kind, "Event") == 0) match = 1;
				if (gi == 3 && strcmp(m->kind, "Callback") == 0) match = 1;
				if (match) {
					if (!first) buf_puts(out, ",");
					first = 0;
					write_legacy_member_json(out, m);
				}
			}
			buf_puts(out, "]");
		}
		buf_puts(out, ",\"legacyNotes\":[");
		write_legacy_entry_json(out, leg_cls);
		buf_puts(out, "]}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 0;
		return;
	}

	// Build superclass chain with cycle protection.
	const rbx_class *chain[64];
	size_t chain_len = 0;
	const rbx_class *cur = cls;
	while (cur && chain_len < 64) {
		int seen = 0;
		for (size_t i = 0; i < chain_len; i++) {
			if (chain[i] == cur) {
				seen = 1;
				break;
			}
		}
		if (seen) break;
		chain[chain_len++] = cur;
		cur = cur->superclass ? find_class_exact(idx, cur->superclass) : NULL;
	}

	size_t inspect_len = include_inherited ? chain_len : 1;
	hw_buf props_b, meths_b, evts_b, cbs_b;
	hw_buf_init(&props_b);
	hw_buf_init(&meths_b);
	hw_buf_init(&evts_b);
	hw_buf_init(&cbs_b);
	size_t n_props = 0, n_meths = 0, n_evts = 0, n_cbs = 0;

	// Track seen (member_type, name) entries in an O(1) open-addressing hash set for inheritance dedup.
	size_t seen_cap = 512, seen_len = 0;
	const rbx_member **seen = calloc(seen_cap, sizeof(*seen));

	for (size_t ci = 0; ci < inspect_len; ci++) {
		const rbx_class *c = chain[ci];
		const char *inh = (c == cls) ? NULL : c->name;
		for (size_t mi = 0; mi < c->member_count; mi++) {
			const rbx_member *m = &c->members[mi];
			if (!include_deprecated && m->deprecated) continue;
			if (seen) {
				if ((seen_len + 1) * 2 >= seen_cap) {
					size_t ncap = seen_cap * 2;
					const rbx_member **ns = calloc(ncap, sizeof(*ns));
					if (ns) {
						size_t nmask = ncap - 1;
						for (size_t si = 0; si < seen_cap; si++) {
							if (!seen[si]) continue;
							size_t s = (size_t)rbx_hash_pair(seen[si]->member_type, seen[si]->name) & nmask;
							while (ns[s]) s = (s + 1) & nmask;
							ns[s] = seen[si];
						}
						free(seen);
						seen = ns;
						seen_cap = ncap;
					}
				}
				size_t mask = seen_cap - 1;
				size_t slot = (size_t)rbx_hash_pair(m->member_type, m->name) & mask;
				int dup = 0;
				while (seen[slot]) {
					if (strcmp(seen[slot]->member_type, m->member_type) == 0 && strcmp(seen[slot]->name, m->name) == 0) {
						dup = 1;
						break;
					}
					slot = (slot + 1) & mask;
				}
				if (dup) continue;
				if (seen_len + 1 < seen_cap) {
					seen[slot] = m;
					seen_len++;
				}
			}

			if (strcmp(m->member_type, "Property") == 0) {
				if (n_props++ > 0) buf_puts(&props_b, ",");
				write_member_json(&props_b, m, inh);
			} else if (strcmp(m->member_type, "Function") == 0) {
				if (n_meths++ > 0) buf_puts(&meths_b, ",");
				write_member_json(&meths_b, m, inh);
			} else if (strcmp(m->member_type, "Event") == 0) {
				if (n_evts++ > 0) buf_puts(&evts_b, ",");
				write_member_json(&evts_b, m, inh);
			} else if (strcmp(m->member_type, "Callback") == 0) {
				if (n_cbs++ > 0) buf_puts(&cbs_b, ",");
				write_member_json(&cbs_b, m, inh);
			}
		}
	}
	free(seen);

	// Subclasses sorted alphabetically.
	const char **subs = NULL;
	size_t sub_count = 0, sub_cap = 0;
	for (size_t i = 0; i < idx->class_count; i++) {
		if (idx->classes[i].superclass && strcmp(idx->classes[i].superclass, cls->name) == 0) {
			if (sub_count == sub_cap) {
				size_t nc = sub_cap ? sub_cap * 2 : 16;
				const char **ns = realloc(subs, nc * sizeof(*ns));
				if (!ns) break;
				subs = ns;
				sub_cap = nc;
			}
			subs[sub_count++] = idx->classes[i].name;
		}
	}
	if (sub_count > 1) qsort(subs, sub_count, sizeof(*subs), cmp_cstr_ptr);

	// Legacy notes for class and inspected chain.
	const legacy_entry *lnotes[64];
	size_t ln_count = 0;
	for (size_t ci = 0; ci < inspect_len; ci++) {
		const rbx_class *c = chain[ci];
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			const legacy_entry *e = &LEGACY_APIS[li];
			if (strcasecmp(e->name, c->name) == 0 || (e->owner && strcasecmp(e->owner, c->name) == 0)) {
				int dup = 0;
				for (size_t k = 0; k < ln_count; k++) {
					if (lnotes[k] == e) {
						dup = 1;
						break;
					}
				}
				if (!dup && ln_count < 64) lnotes[ln_count++] = e;
			}
		}
	}

	buf_puts(out, "{\"ok\":true,\"foundInApiDump\":true,\"name\":");
	buf_json_str(out, cls->name);
	buf_puts(out, ",\"superclass\":");
	buf_json_str_or_null(out, cls->superclass);
	buf_puts(out, ",\"superclassChain\":[");
	for (size_t i = 1; i < chain_len; i++) {
		if (i > 1) buf_puts(out, ",");
		buf_json_str(out, chain[i]->name);
	}
	buf_puts(out, "],\"subclasses\":");
	buf_json_str_array(out, subs, sub_count);
	free(subs);
	buf_puts(out, ",\"memoryCategory\":");
	buf_json_str_or_null(out, cls->memory_category);
	buf_puts(out, ",\"tags\":");
	buf_json_str_array_mut(out, cls->tags, cls->tag_count);
	buf_printf(out, ",\"deprecated\":%s", cls->deprecated ? "true" : "false");
	buf_printf(out, ",\"counts\":{\"properties\":%zu,\"methods\":%zu,\"events\":%zu,\"callbacks\":%zu,\"total\":%zu}",
	           n_props, n_meths, n_evts, n_cbs, n_props + n_meths + n_evts + n_cbs);
	buf_puts(out, ",\"properties\":[");
	(void)hw_buf_append(out, hw_buf_head(&props_b), hw_buf_avail(&props_b));
	buf_puts(out, "],\"methods\":[");
	(void)hw_buf_append(out, hw_buf_head(&meths_b), hw_buf_avail(&meths_b));
	buf_puts(out, "],\"events\":[");
	(void)hw_buf_append(out, hw_buf_head(&evts_b), hw_buf_avail(&evts_b));
	buf_puts(out, "],\"callbacks\":[");
	(void)hw_buf_append(out, hw_buf_head(&cbs_b), hw_buf_avail(&cbs_b));
	buf_puts(out, "],\"legacyNotes\":[");
	for (size_t i = 0; i < ln_count; i++) {
		if (i > 0) buf_puts(out, ",");
		write_legacy_entry_json(out, lnotes[i]);
	}
	buf_printf(out, "],\"meta\":{\"apiDumpClasses\":%zu,\"apiDumpEnums\":%zu,\"source\":", idx->class_count,
	           idx->enum_count);
	buf_json_str(out, idx->source);
	buf_puts(out, "}}\n");

	hw_buf_free(&props_b);
	hw_buf_free(&meths_b);
	hw_buf_free(&evts_b);
	hw_buf_free(&cbs_b);
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 0;
}

int hw_ops_roblox_api_class(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	char name[256] = "";
	int has_name = j_get_str_obj(args, "name", name, sizeof(name));
	trim_inplace(name);
	if (!has_name || !name[0]) {
		finish_err(out, is_error, "Class name must be a non-empty string.");
		return 0;
	}
	int inc_inh = j_get_bool_obj(args, "includeInherited", 1);
	int inc_dep = j_get_bool_obj(args, "includeDeprecated", 1);

	char err[384] = "";
	rbx_dump_index *idx = rbx_get_index(err, sizeof(err));
	if (!idx) {
		finish_err(out, is_error, err);
		return 0;
	}
	write_class_reflection_json(idx, name, inc_inh, inc_dep, out, is_error);
	return 0;
}

// ---- Tool 2: roblox_api_search ---------------------------------------------------------------

typedef struct {
	int score;
	int hit_type; // 0=class, 1=member, 2=enum, 3=enumItem, 4=legacy
	const char *name;
	const char *kind;
	const rbx_class *cls;
	const rbx_member *mem;
	const rbx_enum *en;
	const rbx_enum_item *ei;
	const legacy_entry *leg;
} search_hit;

static int score_match(const char *text, const char *q_lower) {
	if (!text || !q_lower || !q_lower[0]) return 0;
	if (strcasecmp(text, q_lower) == 0) return 100;
	size_t qlen = strlen(q_lower);
	if (strncasecmp(text, q_lower, qlen) == 0) return 80;
	int pos = str_index_ci(text, q_lower);
	if (pos >= 0) return 50 - (pos > 30 ? 30 : pos);
	return 0;
}

static int cmp_search_hit(const void *a, const void *b) {
	const search_hit *ha = (const search_hit *)a;
	const search_hit *hb = (const search_hit *)b;
	if (hb->score != ha->score) return hb->score - ha->score;
	return strcasecmp(ha->name, hb->name);
}

static void push_hit(search_hit **arr, size_t *len, size_t *cap, const search_hit *h) {
	if (*len == *cap) {
		size_t nc = *cap ? (*cap * 2) : 64;
		search_hit *na = realloc(*arr, nc * sizeof(search_hit));
		if (!na) return;
		*arr = na;
		*cap = nc;
	}
	(*arr)[(*len)++] = *h;
}

static void run_search_json(const rbx_dump_index *idx, const char *query_raw, const char *kind, int include_deprecated,
                            long limit_in, hw_buf *out, int *is_error) {
	char query[256];
	snprintf(query, sizeof(query), "%s", query_raw ? query_raw : "");
	trim_inplace(query);
	if (!query[0]) {
		finish_err(out, is_error, "Search query must be a non-empty string.");
		return;
	}
	char q_lower[256];
	strtolower_copy(query, q_lower, sizeof(q_lower));
	const char *k = (kind && kind[0]) ? kind : "all";
	long max_results = limit_in > 0 ? limit_in : 25;
	if (max_results < 1) max_results = 1;
	if (max_results > 200) max_results = 200;

	int want_all = (strcmp(k, "all") == 0);
	search_hit *hits = NULL;
	size_t n_hits = 0, cap_hits = 0;

	if (want_all || strcmp(k, "class") == 0) {
		for (size_t i = 0; i < idx->class_count; i++) {
			const rbx_class *cls = &idx->classes[i];
			if (!include_deprecated && cls->deprecated) continue;
			int s = score_match(cls->name, q_lower);
			if (s > 0) {
				search_hit h = {s + 10, 0, cls->name, "class", cls, NULL, NULL, NULL, NULL};
				push_hit(&hits, &n_hits, &cap_hits, &h);
			}
		}
	}

	if (want_all || strcmp(k, "member") == 0 || strcmp(k, "property") == 0 || strcmp(k, "method") == 0 ||
	    strcmp(k, "event") == 0 || strcmp(k, "callback") == 0) {
		for (size_t i = 0; i < idx->class_count; i++) {
			const rbx_class *cls = &idx->classes[i];
			for (size_t j = 0; j < cls->member_count; j++) {
				const rbx_member *m = &cls->members[j];
				if (!include_deprecated && m->deprecated) continue;
				const char *mk = "property";
				if (strcmp(m->member_type, "Function") == 0)
					mk = "method";
				else if (strcmp(m->member_type, "Event") == 0)
					mk = "event";
				else if (strcmp(m->member_type, "Callback") == 0)
					mk = "callback";
				if (!want_all && strcmp(k, "member") != 0 && strcmp(k, mk) != 0) continue;
				char qual[384];
				snprintf(qual, sizeof(qual), "%s.%s", cls->name, m->name);
				int s1 = score_match(m->name, q_lower);
				int s2 = score_match(qual, q_lower) - 15;
				int s = s1 > s2 ? s1 : s2;
				if (s > 0) {
					search_hit h = {s, 1, m->name, mk, cls, m, NULL, NULL, NULL};
					push_hit(&hits, &n_hits, &cap_hits, &h);
				}
			}
		}
	}

	if (want_all || strcmp(k, "enum") == 0) {
		for (size_t i = 0; i < idx->enum_count; i++) {
			const rbx_enum *en = &idx->enums[i];
			if (!include_deprecated && en->deprecated) continue;
			int s = score_match(en->name, q_lower);
			if (s > 0) {
				search_hit h = {s + 8, 2, en->name, "enum", NULL, NULL, en, NULL, NULL};
				push_hit(&hits, &n_hits, &cap_hits, &h);
			}
			for (size_t j = 0; j < en->item_count; j++) {
				const rbx_enum_item *it = &en->items[j];
				if (!include_deprecated && it->deprecated) continue;
				char qual[384];
				snprintf(qual, sizeof(qual), "%s.%s", en->name, it->name);
				int s1 = score_match(it->name, q_lower);
				int s2 = score_match(qual, q_lower) - 10;
				int its = s1 > s2 ? s1 : s2;
				if (its > 0) {
					search_hit h = {its - 5, 3, it->name, "enumItem", NULL, NULL, en, it, NULL};
					push_hit(&hits, &n_hits, &cap_hits, &h);
				}
			}
		}
	}

	if (want_all || strcmp(k, "legacy") == 0 || strcmp(k, "global") == 0) {
		for (size_t i = 0; i < LEGACY_API_COUNT; i++) {
			const legacy_entry *leg = &LEGACY_APIS[i];
			if (strcmp(k, "global") == 0 && strcmp(leg->kind, "global") != 0) continue;
			int s1 = score_match(leg->name, q_lower);
			int s2 = 0;
			if (leg->owner) {
				char qual[384];
				snprintf(qual, sizeof(qual), "%s.%s", leg->owner, leg->name);
				s2 = score_match(qual, q_lower) - 10;
			}
			int s3 = str_contains_ci(leg->summary, q_lower) ? 25 : 0;
			int s = s1 > s2 ? s1 : s2;
			if (s3 > s) s = s3;
			if (s > 0) {
				search_hit h = {s + 12, 4, leg->name, "legacy", NULL, NULL, NULL, NULL, leg};
				push_hit(&hits, &n_hits, &cap_hits, &h);
			}
		}
	}

	if (n_hits > 1) qsort(hits, n_hits, sizeof(search_hit), cmp_search_hit);
	size_t returned = n_hits < (size_t)max_results ? n_hits : (size_t)max_results;

	buf_puts(out, "{\"ok\":true,\"query\":");
	buf_json_str(out, query);
	buf_puts(out, ",\"kind\":");
	buf_json_str(out, k);
	buf_printf(out, ",\"totalMatches\":%zu,\"returned\":%zu,\"results\":[", n_hits, returned);
	for (size_t i = 0; i < returned; i++) {
		const search_hit *h = &hits[i];
		if (i > 0) buf_puts(out, ",");
		if (h->hit_type == 0) {
			buf_puts(out, "{\"kind\":\"class\",\"name\":");
			buf_json_str(out, h->cls->name);
			buf_puts(out, ",\"superclass\":");
			buf_json_str_or_null(out, h->cls->superclass);
			buf_puts(out, ",\"tags\":");
			buf_json_str_array_mut(out, h->cls->tags, h->cls->tag_count);
			buf_printf(out, ",\"deprecated\":%s,\"memberCount\":%zu}", h->cls->deprecated ? "true" : "false",
			           h->cls->member_count);
		} else if (h->hit_type == 1) {
			char qual[384];
			snprintf(qual, sizeof(qual), "%s.%s", h->cls->name, h->mem->name);
			const char *vt = h->mem->value_type ? h->mem->value_type : h->mem->return_type;
			buf_puts(out, "{\"kind\":");
			buf_json_str(out, h->kind);
			buf_puts(out, ",\"name\":");
			buf_json_str(out, h->mem->name);
			buf_puts(out, ",\"owner\":");
			buf_json_str(out, h->cls->name);
			buf_puts(out, ",\"qualifiedName\":");
			buf_json_str(out, qual);
			buf_puts(out, ",\"valueType\":");
			buf_json_str_or_null(out, vt);
			buf_puts(out, ",\"tags\":");
			buf_json_str_array_mut(out, h->mem->tags, h->mem->tag_count);
			buf_printf(out, ",\"deprecated\":%s}", h->mem->deprecated ? "true" : "false");
		} else if (h->hit_type == 2) {
			buf_puts(out, "{\"kind\":\"enum\",\"name\":");
			buf_json_str(out, h->en->name);
			buf_printf(out, ",\"itemCount\":%zu,\"deprecated\":%s}", h->en->item_count,
			           h->en->deprecated ? "true" : "false");
		} else if (h->hit_type == 3) {
			char qual[384];
			snprintf(qual, sizeof(qual), "Enum.%s.%s", h->en->name, h->ei->name);
			buf_puts(out, "{\"kind\":\"enumItem\",\"name\":");
			buf_json_str(out, h->ei->name);
			buf_puts(out, ",\"owner\":");
			buf_json_str(out, h->en->name);
			buf_puts(out, ",\"qualifiedName\":");
			buf_json_str(out, qual);
			buf_printf(out, ",\"value\":%ld,\"legacyNames\":", h->ei->value);
			buf_json_str_array_mut(out, h->ei->legacy_names, h->ei->legacy_name_count);
			buf_printf(out, ",\"deprecated\":%s}", h->ei->deprecated ? "true" : "false");
		} else {
			buf_puts(out, "{\"kind\":\"legacy\",\"legacyKind\":");
			buf_json_str(out, h->leg->kind);
			buf_puts(out, ",\"name\":");
			buf_json_str(out, h->leg->name);
			buf_puts(out, ",\"owner\":");
			buf_json_str_or_null(out, h->leg->owner);
			buf_puts(out, ",\"era\":");
			buf_json_str(out, h->leg->era);
			buf_puts(out, ",\"status\":");
			buf_json_str(out, h->leg->status);
			buf_puts(out, ",\"replacement\":");
			buf_json_str(out, h->leg->replacement);
			buf_puts(out, ",\"summary\":");
			buf_json_str(out, h->leg->summary);
			buf_puts(out, ",\"deprecated\":true}");
		}
	}
	buf_puts(out, "]}\n");
	free(hits);
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 0;
}

int hw_ops_roblox_api_search(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	char query[256] = "";
	int has_q = j_get_str_obj(args, "query", query, sizeof(query));
	trim_inplace(query);
	if (!has_q || !query[0]) {
		finish_err(out, is_error, "Search query must be a non-empty string.");
		return 0;
	}
	char kind[32] = "all";
	(void)j_get_str_obj(args, "kind", kind, sizeof(kind));
	if (!kind[0]) snprintf(kind, sizeof(kind), "all");
	int inc_dep = j_get_bool_obj(args, "includeDeprecated", 1);
	long limit = j_get_long_obj(args, "limit", 25);

	char err[384] = "";
	rbx_dump_index *idx = rbx_get_index(err, sizeof(err));
	if (!idx) {
		finish_err(out, is_error, err);
		return 0;
	}
	run_search_json(idx, query, kind, inc_dep, limit, out, is_error);
	return 0;
}

// ---- Tool 3: roblox_api_enum -----------------------------------------------------------------

static const char *strip_enum_prefix(const char *s) {
	if (strncasecmp(s, "Enum.", 5) == 0) return s + 5;
	return s;
}

int hw_ops_roblox_api_enum(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	char name[256] = "";
	int has_name = j_get_str_obj(args, "name", name, sizeof(name));
	trim_inplace(name);
	if (!has_name || !name[0]) {
		finish_err(out, is_error, "Enum name must be a non-empty string.");
		return 0;
	}

	char err[384] = "";
	rbx_dump_index *idx = rbx_get_index(err, sizeof(err));
	if (!idx) {
		finish_err(out, is_error, err);
		return 0;
	}

	const char *cleaned = strip_enum_prefix(name);
	const rbx_enum *en = find_enum_ci(idx, cleaned);
	if (!en) {
		char emsg[384];
		snprintf(emsg, sizeof(emsg), "Roblox Enum '%s' not found in API-Dump (%zu enums).", cleaned, idx->enum_count);
		finish_err(out, is_error, emsg);
		return 0;
	}

	char qual[320];
	snprintf(qual, sizeof(qual), "Enum.%s", en->name);
	buf_puts(out, "{\"ok\":true,\"name\":");
	buf_json_str(out, en->name);
	buf_puts(out, ",\"qualifiedName\":");
	buf_json_str(out, qual);
	buf_puts(out, ",\"tags\":");
	buf_json_str_array_mut(out, en->tags, en->tag_count);
	buf_printf(out, ",\"deprecated\":%s,\"itemCount\":%zu,\"items\":[", en->deprecated ? "true" : "false",
	           en->item_count);
	for (size_t i = 0; i < en->item_count; i++) {
		const rbx_enum_item *it = &en->items[i];
		if (i > 0) buf_puts(out, ",");
		buf_puts(out, "{\"name\":");
		buf_json_str(out, it->name);
		buf_printf(out, ",\"value\":%ld,\"legacyNames\":", it->value);
		buf_json_str_array_mut(out, it->legacy_names, it->legacy_name_count);
		buf_puts(out, ",\"tags\":");
		buf_json_str_array_mut(out, it->tags, it->tag_count);
		buf_printf(out, ",\"deprecated\":%s}", it->deprecated ? "true" : "false");
	}
	buf_puts(out, "]}\n");
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 0;
	return 0;
}

// ---- Tool 4: roblox_api_wiki -----------------------------------------------------------------

static void wiki_cache_filename(const char *mode, const char *topic, char *out, size_t cap) {
	char lower[512];
	strtolower_copy(topic, lower, sizeof(lower));
	char key_in[600];
	snprintf(key_in, sizeof(key_in), "%s:%s", mode, lower);
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(key_in, strlen(key_in), digest);
	static const char hex[] = "0123456789abcdef";
	char h24[25];
	for (int i = 0; i < 12; i++) {
		h24[i * 2] = hex[(digest[i] >> 4) & 0x0F];
		h24[i * 2 + 1] = hex[digest[i] & 0x0F];
	}
	h24[24] = '\0';
	snprintf(out, cap, "%s-%s.json", mode, h24);
}

static void decode_html_entities(const char *src, hw_buf *out) {
	const char *p = src;
	while (*p) {
		const char *amp = strchr(p, '&');
		if (!amp) {
			(void)hw_buf_append(out, p, strlen(p));
			break;
		}
		if (amp > p) (void)hw_buf_append(out, p, (size_t)(amp - p));
		p = amp;
		if (strncmp(p, "&nbsp;", 6) == 0) {
			(void)hw_buf_append_u8(out, ' ');
			p += 6;
		} else if (strncmp(p, "&amp;", 5) == 0) {
			(void)hw_buf_append_u8(out, '&');
			p += 5;
		} else if (strncmp(p, "&lt;", 4) == 0) {
			(void)hw_buf_append_u8(out, '<');
			p += 4;
		} else if (strncmp(p, "&gt;", 4) == 0) {
			(void)hw_buf_append_u8(out, '>');
			p += 4;
		} else if (strncmp(p, "&quot;", 6) == 0) {
			(void)hw_buf_append_u8(out, '"');
			p += 6;
		} else if (strncmp(p, "&#39;", 5) == 0) {
			(void)hw_buf_append_u8(out, '\'');
			p += 5;
		} else if (strncmp(p, "&#x27;", 6) == 0) {
			(void)hw_buf_append_u8(out, '\'');
			p += 6;
		} else if (p[1] == '#' && isdigit((unsigned char)p[2])) {
			char *ep = NULL;
			unsigned long cp = strtoul(p + 2, &ep, 10);
			if (ep && *ep == ';' && cp > 0 && cp <= 0x10FFFF) {
				j_append_utf8(out, (unsigned)cp);
				p = ep + 1;
			} else {
				(void)hw_buf_append_u8(out, '&');
				p++;
			}
		} else {
			(void)hw_buf_append_u8(out, '&');
			p++;
		}
	}
}

static const char *find_tag_ci(const char *hay, const char *tag_open) {
	if (!hay || !tag_open) return NULL;
	size_t tlen = strlen(tag_open);
	const char *p = hay;
	while ((p = strchr(p, '<')) != NULL) {
		if (strncasecmp(p, tag_open, tlen) == 0) {
			char next = p[tlen];
			if (next == '>' || next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '/') return p;
		}
		p++;
	}
	return NULL;
}

static const char *find_str_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return NULL;
	int n0 = tolower((unsigned char)needle[0]);
	size_t rest_len = strlen(needle + 1);
	for (const char *p = hay; *p; p++) {
		if (tolower((unsigned char)*p) == n0 && (rest_len == 0 || strncasecmp(p + 1, needle + 1, rest_len) == 0)) {
			return p;
		}
	}
	return NULL;
}

static void strip_html_block(const char *src, size_t len, const char *tag_name, hw_buf *out) {
	char open[32], close[32];
	size_t tlen = strlen(tag_name);
	if (tlen + 4u > sizeof(close)) return;
	open[0] = '<';
	memcpy(open + 1, tag_name, tlen);
	open[tlen + 1] = '\0';
	close[0] = '<';
	close[1] = '/';
	memcpy(close + 2, tag_name, tlen);
	close[tlen + 2] = '>';
	close[tlen + 3] = '\0';
	size_t olen = tlen + 1u, clen = tlen + 3u;
	size_t i = 0;
	while (i < len) {
		const char *lt = memchr(src + i, '<', len - i);
		if (!lt) {
			(void)hw_buf_append(out, src + i, len - i);
			break;
		}
		size_t pos = (size_t)(lt - src);
		if (pos > i) (void)hw_buf_append(out, src + i, pos - i);
		if (pos + olen <= len && strncasecmp(lt, open, olen) == 0 &&
		    (pos + olen == len || lt[olen] == '>' || isspace((unsigned char)lt[olen]))) {
			size_t j = pos + olen;
			while (j < len) {
				const char *cl = memchr(src + j, '<', len - j);
				if (!cl) {
					j = len;
					break;
				}
				size_t cpos = (size_t)(cl - src);
				if (cpos + clen <= len && strncasecmp(cl, close, clen) == 0) {
					j = cpos + clen;
					break;
				}
				j = cpos + 1;
			}
			(void)hw_buf_append_u8(out, ' ');
			i = j;
		} else {
			(void)hw_buf_append_u8(out, '<');
			i = pos + 1;
		}
	}
}

static void html_to_plain_text(const char *src, size_t len, hw_buf *out) {
	hw_buf raw;
	hw_buf_init(&raw);
	size_t i = 0;
	while (i < len) {
		const char *lt = memchr(src + i, '<', len - i);
		if (!lt) {
			(void)hw_buf_append(&raw, src + i, len - i);
			break;
		}
		size_t pos = (size_t)(lt - src);
		if (pos > i) (void)hw_buf_append(&raw, src + i, pos - i);
		const char *gt = memchr(lt + 1, '>', len - pos - 1);
		if (!gt) break;
		const char *t = lt + 1;
		size_t tlen = (size_t)(gt - t);
		uint8_t sep = ' ';
		if (tlen >= 1) {
			switch ((unsigned char)t[0] | 0x20u) {
			case 'p':
				if (tlen == 1 || isspace((unsigned char)t[1])) {
					sep = '\n';
				} else if (tlen >= 3 && strncasecmp(t, "pre", 3) == 0 && (tlen == 3 || isspace((unsigned char)t[3]))) {
					sep = '\n';
				}
				break;
			case 'd':
				if (tlen >= 3 && strncasecmp(t, "div", 3) == 0 && (tlen == 3 || isspace((unsigned char)t[3]))) {
					sep = '\n';
				}
				break;
			case 'l':
				if (tlen >= 2 && ((unsigned char)t[1] | 0x20u) == 'i' &&
				    (tlen == 2 || t[2] == '/' || isspace((unsigned char)t[2]))) {
					sep = '\n';
				}
				break;
			case 'b':
				if (tlen >= 2 && ((unsigned char)t[1] | 0x20u) == 'r' &&
				    (tlen == 2 || t[2] == '/' || isspace((unsigned char)t[2]))) {
					sep = '\n';
				}
				break;
			case 't':
				if (tlen >= 2 && ((unsigned char)t[1] | 0x20u) == 'r' &&
				    (tlen == 2 || t[2] == '/' || isspace((unsigned char)t[2]))) {
					sep = '\n';
				}
				break;
			default:
				break;
			}
		}
		(void)hw_buf_append_u8(&raw, sep);
		i = (size_t)(gt - src) + 1;
	}
	(void)hw_buf_append_u8(&raw, '\0');
	hw_buf dec;
	hw_buf_init(&dec);
	decode_html_entities((const char *)hw_buf_head(&raw), &dec);
	hw_buf_free(&raw);
	(void)hw_buf_append_u8(&dec, '\0');

	// Collapse horizontal spaces and 3+ newlines.
	const char *p = (const char *)hw_buf_head(&dec);
	while (*p && isspace((unsigned char)*p)) p++;
	int sp = 0, nl = 0;
	while (*p) {
		if (*p == '\n' || *p == '\r') {
			if (*p == '\r' && p[1] == '\n') p++;
			p++;
			sp = 0;
			if (++nl <= 2) (void)hw_buf_append_u8(out, '\n');
		} else if (*p == ' ' || *p == '\t') {
			sp = 1;
			p++;
		} else {
			if (sp && nl == 0) (void)hw_buf_append_u8(out, ' ');
			sp = 0;
			nl = 0;
			const char *run = p;
			while (*p && *p != '\n' && *p != '\r' && *p != ' ' && *p != '\t') p++;
			(void)hw_buf_append(out, run, (size_t)(p - run));
		}
	}
	while (hw_buf_avail(out) > 0) {
		uint8_t last = out->data[out->len - 1];
		if (last == '\n' || last == ' ')
			out->len--;
		else
			break;
	}
	hw_buf_free(&dec);
}

static int parse_creator_docs_html_json(const char *html, const char *url, hw_buf *out) {
	// Title
	char *title = NULL;
	const char *ts = find_tag_ci(html, "<title");
	if (ts) {
		const char *gt = strchr(ts, '>');
		const char *te = gt ? find_str_ci(gt + 1, "</title>") : NULL;
		if (gt && te) {
			hw_buf tb;
			hw_buf_init(&tb);
			html_to_plain_text(gt + 1, (size_t)(te - (gt + 1)), &tb);
			(void)hw_buf_append_u8(&tb, '\0');
			title = (char *)tb.data;
		}
	}
	// Meta description
	char *meta_desc = NULL;
	const char *mp = html;
	while ((mp = find_tag_ci(mp, "<meta")) != NULL) {
		const char *gt = strchr(mp, '>');
		if (!gt) break;
		size_t tlen = (size_t)(gt - mp + 1);
		char *tag = malloc(tlen + 1);
		if (!tag) break;
		memcpy(tag, mp, tlen);
		tag[tlen] = '\0';
		if (find_str_ci(tag, "name=\"description\"") || find_str_ci(tag, "name='description'")) {
			const char *cp = find_str_ci(tag, "content=");
			if (cp) {
				cp += 8;
				char q = (*cp == '"' || *cp == '\'') ? *cp++ : '"';
				const char *ce = strchr(cp, q);
				if (ce) {
					hw_buf db;
					hw_buf_init(&db);
					char *raw = malloc((size_t)(ce - cp) + 1);
					if (raw) {
						memcpy(raw, cp, (size_t)(ce - cp));
						raw[ce - cp] = '\0';
						decode_html_entities(raw, &db);
						free(raw);
						(void)hw_buf_append_u8(&db, '\0');
						meta_desc = (char *)db.data;
					} else {
						hw_buf_free(&db);
					}
				}
			}
		}
		free(tag);
		if (meta_desc) break;
		mp = gt + 1;
	}

	// Body slice: prefer <main> or <article>
	const char *body = html;
	size_t body_len = strlen(html);
	const char *ms = find_tag_ci(html, "<main");
	const char *me = ms ? find_str_ci(ms, "</main>") : NULL;
	if (ms && me) {
		const char *gt = strchr(ms, '>');
		if (gt && gt < me) {
			body = gt + 1;
			body_len = (size_t)(me - body);
		}
	} else {
		const char *as = find_tag_ci(html, "<article");
		const char *ae = as ? find_str_ci(as, "</article>") : NULL;
		if (as && ae) {
			const char *gt = strchr(as, '>');
			if (gt && gt < ae) {
				body = gt + 1;
				body_len = (size_t)(ae - body);
			}
		}
	}

	hw_buf b1, b2, b3, b4;
	hw_buf_init(&b1);
	hw_buf_init(&b2);
	hw_buf_init(&b3);
	hw_buf_init(&b4);
	strip_html_block(body, body_len, "script", &b1);
	strip_html_block((const char *)hw_buf_head(&b1), hw_buf_avail(&b1), "style", &b2);
	hw_buf_free(&b1);
	strip_html_block((const char *)hw_buf_head(&b2), hw_buf_avail(&b2), "svg", &b3);
	hw_buf_free(&b2);
	strip_html_block((const char *)hw_buf_head(&b3), hw_buf_avail(&b3), "nav", &b4);
	hw_buf_free(&b3);
	(void)hw_buf_append_u8(&b4, '\0');

	// Split by <h1..h3>
	hw_buf secs_json;
	hw_buf_init(&secs_json);
	char *first_summary = NULL;
	size_t sec_count = 0;
	const char *cur = (const char *)hw_buf_head(&b4);
	while (*cur && sec_count < 8) {
		// Find next <h1, <h2, or <h3
		const char *nh = NULL;
		int hlevel = 0;
		for (const char *p = cur; *p; p++) {
			if (*p == '<' && (p[1] == 'h' || p[1] == 'H') && (p[2] == '1' || p[2] == '2' || p[2] == '3') &&
			    (p[3] == '>' || isspace((unsigned char)p[3]))) {
				nh = p;
				hlevel = p[2] - '0';
				break;
			}
		}
		if (nh && nh > cur) {
			// Overview section before first heading.
			hw_buf txt;
			hw_buf_init(&txt);
			html_to_plain_text(cur, (size_t)(nh - cur), &txt);
			size_t tl = hw_buf_avail(&txt);
			if (tl >= 20) {
				if (tl > 2000) tl = 2000;
				(void)hw_buf_append_u8(&txt, '\0');
				txt.data[tl] = '\0';
				if (!first_summary) {
					size_t sl = tl > 500 ? 500 : tl;
					first_summary = malloc(sl + 1);
					if (first_summary) {
						memcpy(first_summary, hw_buf_head(&txt), sl);
						first_summary[sl] = '\0';
					}
				}
				if (sec_count++ > 0) buf_puts(&secs_json, ",");
				buf_puts(&secs_json, "{\"heading\":\"Overview\",\"content\":");
				buf_json_str(&secs_json, (const char *)hw_buf_head(&txt));
				buf_puts(&secs_json, "}");
			}
			hw_buf_free(&txt);
			cur = nh;
			continue;
		}
		if (nh == cur) {
			char close_h[16];
			char hdigit[2] = {(char)('0' + (hlevel >= 1 && hlevel <= 3 ? hlevel : 1)), '\0'};
			join3_trunc(close_h, sizeof(close_h), "</h", hdigit, ">");
			const char *gt = strchr(cur, '>');
			const char *he = gt ? find_str_ci(gt + 1, close_h) : NULL;
			char heading[256] = "Overview";
			const char *after = cur + 4;
			if (gt && he) {
				hw_buf hb;
				hw_buf_init(&hb);
				html_to_plain_text(gt + 1, (size_t)(he - (gt + 1)), &hb);
				size_t hl = hw_buf_avail(&hb);
				if (hl >= sizeof(heading)) hl = sizeof(heading) - 1;
				if (hl > 0) {
					memcpy(heading, hw_buf_head(&hb), hl);
					heading[hl] = '\0';
				}
				hw_buf_free(&hb);
				after = he + strlen(close_h);
			}
			// Content runs until next <h1..h3> or end.
			const char *next_h = after;
			while (*next_h) {
				if (*next_h == '<' && (next_h[1] == 'h' || next_h[1] == 'H') &&
				    (next_h[2] == '1' || next_h[2] == '2' || next_h[2] == '3') &&
				    (next_h[3] == '>' || isspace((unsigned char)next_h[3]))) {
					break;
				}
				next_h++;
			}
			hw_buf txt;
			hw_buf_init(&txt);
			html_to_plain_text(after, (size_t)(next_h - after), &txt);
			size_t tl = hw_buf_avail(&txt);
			if (tl >= 20) {
				if (tl > 2000) tl = 2000;
				(void)hw_buf_append_u8(&txt, '\0');
				txt.data[tl] = '\0';
				if (!first_summary) {
					size_t sl = tl > 500 ? 500 : tl;
					first_summary = malloc(sl + 1);
					if (first_summary) {
						memcpy(first_summary, hw_buf_head(&txt), sl);
						first_summary[sl] = '\0';
					}
				}
				if (sec_count++ > 0) buf_puts(&secs_json, ",");
				buf_puts(&secs_json, "{\"heading\":");
				buf_json_str(&secs_json, heading);
				buf_puts(&secs_json, ",\"content\":");
				buf_json_str(&secs_json, (const char *)hw_buf_head(&txt));
				buf_puts(&secs_json, "}");
			}
			hw_buf_free(&txt);
			cur = next_h;
		} else {
			hw_buf txt;
			hw_buf_init(&txt);
			html_to_plain_text(cur, strlen(cur), &txt);
			size_t tl = hw_buf_avail(&txt);
			if (tl >= 20) {
				if (tl > 2000) tl = 2000;
				(void)hw_buf_append_u8(&txt, '\0');
				txt.data[tl] = '\0';
				if (!first_summary) {
					size_t sl = tl > 500 ? 500 : tl;
					first_summary = malloc(sl + 1);
					if (first_summary) {
						memcpy(first_summary, hw_buf_head(&txt), sl);
						first_summary[sl] = '\0';
					}
				}
				if (sec_count++ > 0) buf_puts(&secs_json, ",");
				buf_puts(&secs_json, "{\"heading\":\"Overview\",\"content\":");
				buf_json_str(&secs_json, (const char *)hw_buf_head(&txt));
				buf_puts(&secs_json, "}");
			}
			hw_buf_free(&txt);
			break;
		}
	}
	hw_buf_free(&b4);

	const char *summary = (meta_desc && meta_desc[0]) ? meta_desc : first_summary;
	int ok = (summary && summary[0]) || sec_count > 0;
	if (ok) {
		buf_puts(out, "{\"source\":\"creator-docs\",\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"title\":");
		buf_json_str_or_null(out, title);
		buf_puts(out, ",\"summary\":");
		buf_json_str_or_null(out, summary);
		buf_puts(out, ",\"sections\":[");
		(void)hw_buf_append(out, hw_buf_head(&secs_json), hw_buf_avail(&secs_json));
		buf_puts(out, "]}");
	}
	hw_buf_free(&secs_json);
	free(title);
	free(meta_desc);
	free(first_summary);
	return ok ? 0 : -1;
}

static int parse_mediawiki_sections_json(const char *extract, hw_buf *out, char **first_content_out) {
	if (first_content_out) *first_content_out = NULL;
	if (!extract || !extract[0]) return 0;
	char cur_heading[256] = "Overview";
	hw_buf acc;
	hw_buf_init(&acc);
	int sec_count = 0;

	const char *p = extract;
	for (;;) {
		const char *nl = strchr(p, '\n');
		size_t ll = nl ? (size_t)(nl - p) : strlen(p);
		size_t rll = ll;
		if (rll > 0 && p[rll - 1] == '\r') rll--;

		// Check ^={2,4}\s*(.+?)\s*={2,4}\s*$
		size_t eq_l = 0;
		while (eq_l < rll && eq_l < 4 && p[eq_l] == '=') eq_l++;
		size_t r_end = rll;
		while (r_end > eq_l && (p[r_end - 1] == ' ' || p[r_end - 1] == '\t')) r_end--;
		size_t eq_r = 0;
		while (r_end > eq_l && eq_r < 4 && p[r_end - 1] == '=') {
			eq_r++;
			r_end--;
		}
		if (eq_l >= 2 && eq_r >= 2 && r_end > eq_l) {
			// Flush accumulated section.
			(void)hw_buf_append_u8(&acc, '\0');
			trim_inplace((char *)hw_buf_head(&acc));
			size_t al = strlen((const char *)hw_buf_head(&acc));
			if (al > 0 && sec_count < 10) {
				if (al > 2000) acc.data[2000] = '\0';
				if (first_content_out && !*first_content_out) {
					size_t sl = al > 600 ? 600 : al;
					*first_content_out = malloc(sl + 1);
					if (*first_content_out) {
						memcpy(*first_content_out, hw_buf_head(&acc), sl);
						(*first_content_out)[sl] = '\0';
					}
				}
				if (sec_count++ > 0) buf_puts(out, ",");
				buf_puts(out, "{\"heading\":");
				buf_json_str(out, cur_heading);
				buf_puts(out, ",\"content\":");
				buf_json_str(out, (const char *)hw_buf_head(&acc));
				buf_puts(out, "}");
			}
			hw_buf_clear(&acc);

			size_t hs = eq_l;
			while (hs < r_end && (p[hs] == ' ' || p[hs] == '\t')) hs++;
			size_t he = r_end;
			while (he > hs && (p[he - 1] == ' ' || p[he - 1] == '\t')) he--;
			size_t hl = he - hs;
			if (hl >= sizeof(cur_heading)) hl = sizeof(cur_heading) - 1;
			memcpy(cur_heading, p + hs, hl);
			cur_heading[hl] = '\0';
		} else {
			if (hw_buf_avail(&acc) > 0) (void)hw_buf_append_u8(&acc, '\n');
			(void)hw_buf_append(&acc, p, rll);
		}
		if (!nl) break;
		p = nl + 1;
	}
	// Final flush.
	(void)hw_buf_append_u8(&acc, '\0');
	trim_inplace((char *)hw_buf_head(&acc));
	size_t al = strlen((const char *)hw_buf_head(&acc));
	if (al > 0 && sec_count < 10) {
		if (al > 2000) acc.data[2000] = '\0';
		if (first_content_out && !*first_content_out) {
			size_t sl = al > 600 ? 600 : al;
			*first_content_out = malloc(sl + 1);
			if (*first_content_out) {
				memcpy(*first_content_out, hw_buf_head(&acc), sl);
				(*first_content_out)[sl] = '\0';
			}
		}
		if (sec_count++ > 0) buf_puts(out, ",");
		buf_puts(out, "{\"heading\":");
		buf_json_str(out, cur_heading);
		buf_puts(out, ",\"content\":");
		buf_json_str(out, (const char *)hw_buf_head(&acc));
		buf_puts(out, "}");
	}
	hw_buf_free(&acc);
	return sec_count;
}

static int fetch_creator_docs_json(const char *topic, const rbx_dump_index *idx, hw_buf *article_out) {
	char base[512];
	resolve_creator_base(base, sizeof(base));
	char cands[4][1024];
	size_t n_cands = 0;

	const rbx_class *cls = find_class_ci(idx, topic);
	const char *enum_clean = strip_enum_prefix(topic);
	const rbx_enum *en = !cls ? find_enum_ci(idx, enum_clean) : NULL;
	if (cls) {
		char enc[256];
		url_encode_component(cls->name, enc, sizeof(enc));
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/classes/", enc);
	} else if (en) {
		char enc[256];
		url_encode_component(en->name, enc, sizeof(enc));
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/enums/", enc);
	} else {
		char enc[256], enc_en[256];
		url_encode_component(topic, enc, sizeof(enc));
		url_encode_component(enum_clean, enc_en, sizeof(enc_en));
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/classes/", enc);
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/datatypes/", enc);
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/enums/", enc_en);
		join3_trunc(cands[n_cands++], sizeof(cands[0]), base, "/libraries/", enc);
	}

	for (size_t i = 0; i < n_cands; i++) {
		hw_buf resp;
		hw_buf_init(&resp);
		long status = 0;
		char err[128] = "";
		int rc = rbx_http_get(cands[i], "text/html,application/xhtml+xml,*/*;q=0.8", 10000L, &resp, &status, err,
		                      sizeof(err));
		if (rc == 0 && status >= 200 && status < 300 && hw_buf_avail(&resp) >= 200) {
			if (parse_creator_docs_html_json((const char *)hw_buf_head(&resp), cands[i], article_out) == 0) {
				hw_buf_free(&resp);
				return 0;
			}
		}
		hw_buf_free(&resp);
	}
	return -1;
}

static int parse_fandom_page_obj(const char *json, const char *related_json, int require_extract, hw_buf *article_out) {
	const char *q = j_find_key_obj(json, "query");
	const char *pages = q ? j_find_key_obj(q, "pages") : NULL;
	if (!pages || *pages != '{') return -1;
	const char *p = pages + 1;
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') break;
		p = j_skip_val(p); // page id key
		p = j_ws(p);
		if (*p != ':') break;
		p = j_ws(p + 1);
		const char *val = p;
		p = j_skip_val(val);
		if (*val != '{') continue;
		if (j_find_key_obj(val, "missing")) continue;
		char *extract = j_get_str_alloc(val, "extract");
		if (require_extract && (!extract || !extract[0])) {
			free(extract);
			continue;
		}
		char title[256] = "";
		char fullurl[1024] = "";
		(void)j_get_str_obj(val, "title", title, sizeof(title));
		(void)j_get_str_obj(val, "fullurl", fullurl, sizeof(fullurl));
		if (!fullurl[0] && title[0]) {
			char under[256];
			copy_trunc(under, sizeof(under), title);
			for (char *u = under; *u; u++) {
				if (*u == ' ') *u = '_';
			}
			char enc[512];
			url_encode_component(under, enc, sizeof(enc));
			join3_trunc(fullurl, sizeof(fullurl), "https://roblox.fandom.com/wiki/", enc, NULL);
		}
		hw_buf secs;
		hw_buf_init(&secs);
		char *first_sec = NULL;
		(void)parse_mediawiki_sections_json(extract ? extract : "", &secs, &first_sec);
		char summary[601];
		if (first_sec && first_sec[0]) {
			snprintf(summary, sizeof(summary), "%s", first_sec);
		} else if (extract && extract[0]) {
			snprintf(summary, sizeof(summary), "%.600s", extract);
		} else {
			summary[0] = '\0';
		}
		buf_puts(article_out, "{\"source\":\"fandom\",\"title\":");
		buf_json_str(article_out, title);
		buf_puts(article_out, ",\"url\":");
		buf_json_str(article_out, fullurl);
		buf_puts(article_out, ",\"summary\":");
		buf_json_str(article_out, summary);
		buf_puts(article_out, ",\"sections\":[");
		(void)hw_buf_append(article_out, hw_buf_head(&secs), hw_buf_avail(&secs));
		buf_puts(article_out, "]");
		if (related_json && related_json[0]) {
			buf_puts(article_out, ",\"relatedTitles\":");
			buf_puts(article_out, related_json);
		}
		buf_puts(article_out, "}");
		hw_buf_free(&secs);
		free(first_sec);
		free(extract);
		return 0;
	}
	return -1;
}

static int fetch_fandom_wiki_json(const char *topic, hw_buf *article_out) {
	char base[512];
	resolve_fandom_base(base, sizeof(base));
	char enc[256];
	url_encode_component(topic, enc, sizeof(enc));

	// Step 1: exact title lookup with redirects.
	char url[1024];
	snprintf(url, sizeof(url),
	         "%s?action=query&format=json&redirects=1&prop=extracts|info&explaintext=1&exintro=0&inprop=url&titles=%s",
	         base, enc);
	hw_buf resp;
	hw_buf_init(&resp);
	long status = 0;
	char err[128] = "";
	if (rbx_http_get(url, "application/json", 10000L, &resp, &status, err, sizeof(err)) == 0 && status >= 200 &&
	    status < 300 && hw_buf_avail(&resp) > 0) {
		if (parse_fandom_page_obj((const char *)hw_buf_head(&resp), NULL, 1, article_out) == 0) {
			hw_buf_free(&resp);
			return 0;
		}
	}
	hw_buf_free(&resp);

	// Step 2: MediaWiki search fallback.
	snprintf(url, sizeof(url), "%s?action=query&format=json&list=search&srlimit=3&srsearch=%s", base, enc);
	hw_buf_init(&resp);
	if (rbx_http_get(url, "application/json", 10000L, &resp, &status, err, sizeof(err)) != 0 || status < 200 ||
	    status >= 300 || hw_buf_avail(&resp) == 0) {
		hw_buf_free(&resp);
		return -1;
	}
	const char *q = j_find_key_obj((const char *)hw_buf_head(&resp), "query");
	const char *sarr = q ? j_find_key_obj(q, "search") : NULL;
	char top_title[256] = "";
	hw_buf rel_b;
	hw_buf_init(&rel_b);
	buf_puts(&rel_b, "[");
	int rel_count = 0;
	if (sarr && *sarr == '[') {
		const char *p = sarr + 1;
		for (;;) {
			p = j_ws(p);
			if (!*p || *p == ']') break;
			if (*p == ',') {
				p++;
				continue;
			}
			const char *elem = p;
			p = j_skip_val(elem);
			if (*elem == '{') {
				char t[256] = "";
				if (j_get_str_obj(elem, "title", t, sizeof(t)) && t[0]) {
					if (!top_title[0]) snprintf(top_title, sizeof(top_title), "%s", t);
					if (rel_count++ > 0) buf_puts(&rel_b, ",");
					buf_json_str(&rel_b, t);
				}
			}
		}
	}
	buf_puts(&rel_b, "]");
	(void)hw_buf_append_u8(&rel_b, '\0');
	hw_buf_free(&resp);
	if (!top_title[0]) {
		hw_buf_free(&rel_b);
		return -1;
	}

	char enc_top[256];
	url_encode_component(top_title, enc_top, sizeof(enc_top));
	snprintf(url, sizeof(url),
	         "%s?action=query&format=json&redirects=1&prop=extracts|info&explaintext=1&exintro=0&inprop=url&titles=%s",
	         base, enc_top);
	hw_buf_init(&resp);
	int ok = -1;
	if (rbx_http_get(url, "application/json", 10000L, &resp, &status, err, sizeof(err)) == 0 && status >= 200 &&
	    status < 300 && hw_buf_avail(&resp) > 0) {
		ok = parse_fandom_page_obj((const char *)hw_buf_head(&resp), (const char *)hw_buf_head(&rel_b), 0, article_out);
	}
	hw_buf_free(&resp);
	hw_buf_free(&rel_b);
	return ok;
}

static int build_api_dump_context_json(const rbx_dump_index *idx, const char *topic, hw_buf *ctx_out,
                                       int *is_legacy_out) {
	if (is_legacy_out) *is_legacy_out = 0;
	if (!idx) return 0;

	hw_buf tmp;
	hw_buf_init(&tmp);
	int tmp_err = 0;
	write_class_reflection_json(idx, topic, 0, 1, &tmp, &tmp_err);
	if (!tmp_err && hw_buf_avail(&tmp) > 0) {
		const char *j = (const char *)hw_buf_head(&tmp);
		int leg_only = j_get_bool_obj(j, "legacyOnly", 0);
		if (is_legacy_out) *is_legacy_out = leg_only;
		char name[256] = "";
		(void)j_get_str_obj(j, "name", name, sizeof(name));
		const char *sc_v = j_find_key_obj(j, "superclass");
		int dep = j_get_bool_obj(j, "deprecated", 0);
		const char *tags_v = j_find_key_obj(j, "tags");
		const char *cnts_v = j_find_key_obj(j, "counts");
		const char *ln_v = j_find_key_obj(j, "legacyNotes");
		if (!ln_v) ln_v = j_find_key_obj(j, "legacyEntries");

		buf_puts(ctx_out, "{\"kind\":");
		buf_json_str(ctx_out, leg_only ? "legacy" : "class");
		buf_puts(ctx_out, ",\"name\":");
		buf_json_str(ctx_out, name);
		buf_puts(ctx_out, ",\"superclass\":");
		if (sc_v) {
			const char *se = j_skip_val(sc_v);
			(void)hw_buf_append(ctx_out, sc_v, (size_t)(se - sc_v));
		} else {
			buf_puts(ctx_out, "null");
		}
		buf_printf(ctx_out, ",\"deprecated\":%s,\"tags\":", dep ? "true" : "false");
		if (tags_v) {
			const char *te = j_skip_val(tags_v);
			(void)hw_buf_append(ctx_out, tags_v, (size_t)(te - tags_v));
		} else {
			buf_puts(ctx_out, "[]");
		}
		buf_puts(ctx_out, ",\"memberCounts\":");
		if (cnts_v) {
			const char *ce = j_skip_val(cnts_v);
			(void)hw_buf_append(ctx_out, cnts_v, (size_t)(ce - cnts_v));
		} else {
			buf_puts(ctx_out, "null");
		}
		buf_puts(ctx_out, ",\"legacyNotes\":");
		if (ln_v) {
			const char *le = j_skip_val(ln_v);
			(void)hw_buf_append(ctx_out, ln_v, (size_t)(le - ln_v));
		} else {
			buf_puts(ctx_out, "[]");
		}
		buf_puts(ctx_out, "}");
		hw_buf_free(&tmp);
		return 1;
	}
	hw_buf_free(&tmp);

	const char *en_clean = strip_enum_prefix(topic);
	const rbx_enum *en = find_enum_ci(idx, en_clean);
	if (en) {
		buf_puts(ctx_out, "{\"kind\":\"enum\",\"name\":");
		buf_json_str(ctx_out, en->name);
		buf_printf(ctx_out, ",\"itemCount\":%zu,\"sampleItems\":[", en->item_count);
		size_t n = en->item_count < 15 ? en->item_count : 15;
		for (size_t i = 0; i < n; i++) {
			if (i > 0) buf_puts(ctx_out, ",");
			char sample[256];
			snprintf(sample, sizeof(sample), "%s=%ld", en->items[i].name, en->items[i].value);
			buf_json_str(ctx_out, sample);
		}
		buf_puts(ctx_out, "]}");
		return 1;
	}

	hw_buf sb;
	hw_buf_init(&sb);
	int serr = 0;
	run_search_json(idx, topic, "all", 1, 8, &sb, &serr);
	if (!serr && hw_buf_avail(&sb) > 0) {
		const char *sj = (const char *)hw_buf_head(&sb);
		const char *rv = j_find_key_obj(sj, "results");
		if (rv && *rv == '[' && rv[1] != ']') {
			const char *re = j_skip_val(rv);
			buf_puts(ctx_out, "{\"kind\":\"searchMatches\",\"matches\":");
			(void)hw_buf_append(ctx_out, rv, (size_t)(re - rv));
			buf_puts(ctx_out, "}");
			hw_buf_free(&sb);
			return 1;
		}
	}
	hw_buf_free(&sb);
	return 0;
}

int hw_ops_roblox_api_wiki(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	char topic[256] = "";
	int has_t = j_get_str_obj(args, "topic", topic, sizeof(topic));
	trim_inplace(topic);
	if (!has_t || !topic[0]) {
		finish_err(out, is_error, "Topic must be a non-empty string.");
		return 0;
	}

	char source[32] = "auto";
	(void)j_get_str_obj(args, "source", source, sizeof(source));
	const char *mode = "auto";
	if (strcmp(source, "creator-docs") == 0)
		mode = "creator-docs";
	else if (strcmp(source, "fandom") == 0)
		mode = "fandom";
	else if (strcmp(source, "api-dump") == 0)
		mode = "api-dump";

	char cache_dir[768], wiki_dir[832], key_file[128], full_cache[1024];
	resolve_cache_dir(cache_dir, sizeof(cache_dir));
	wiki_cache_filename(mode, topic, key_file, sizeof(key_file));
	snprintf(wiki_dir, sizeof(wiki_dir), "%s/wiki", cache_dir);
	snprintf(full_cache, sizeof(full_cache), "%s/%s", wiki_dir, key_file);

	// Check disk cache.
	struct stat st;
	if (stat(full_cache, &st) == 0 && (time(NULL) - st.st_mtime) < RBX_DEFAULT_CACHE_TTL_S) {
		char *cached = read_file_all(full_cache, NULL);
		if (cached && cached[0] == '{') {
			const char *cf = strstr(cached, "\"cached\":false");
			if (cf) {
				size_t prefix = (size_t)(cf - cached);
				(void)hw_buf_append(out, cached, prefix);
				buf_puts(out, "\"cached\":true");
				buf_puts(out, cf + strlen("\"cached\":false"));
			} else {
				buf_puts(out, cached);
			}
			buf_puts(out, "\n");
			(void)hw_buf_append_u8(out, '\0');
			free(cached);
			if (is_error) *is_error = 0;
			return 0;
		}
		free(cached);
	}

	char idx_err[128] = "";
	rbx_dump_index *idx = rbx_get_index(idx_err, sizeof(idx_err));

	hw_buf api_ctx;
	hw_buf_init(&api_ctx);
	int is_legacy = 0;
	int have_ctx = build_api_dump_context_json(idx, topic, &api_ctx, &is_legacy);

	hw_buf articles;
	hw_buf_init(&articles);
	size_t n_articles = 0;

	if (strcmp(mode, "creator-docs") == 0 || strcmp(mode, "auto") == 0) {
		hw_buf cd;
		hw_buf_init(&cd);
		if (fetch_creator_docs_json(topic, idx, &cd) == 0 && hw_buf_avail(&cd) > 0) {
			if (n_articles++ > 0) buf_puts(&articles, ",");
			(void)hw_buf_append(&articles, hw_buf_head(&cd), hw_buf_avail(&cd));
		}
		hw_buf_free(&cd);
	}

	if (strcmp(mode, "fandom") == 0 || (strcmp(mode, "auto") == 0 && (n_articles == 0 || is_legacy))) {
		hw_buf fw;
		hw_buf_init(&fw);
		if (fetch_fandom_wiki_json(topic, &fw) == 0 && hw_buf_avail(&fw) > 0) {
			if (n_articles++ > 0) buf_puts(&articles, ",");
			(void)hw_buf_append(&articles, hw_buf_head(&fw), hw_buf_avail(&fw));
		}
		hw_buf_free(&fw);
	}

	int ok = (n_articles > 0 || have_ctx);
	hw_buf result;
	hw_buf_init(&result);
	buf_printf(&result, "{\"ok\":%s,\"topic\":", ok ? "true" : "false");
	buf_json_str(&result, topic);
	buf_puts(&result, ",\"source\":");
	buf_json_str(&result, mode);
	buf_puts(&result, ",\"cached\":false,\"articles\":[");
	(void)hw_buf_append(&result, hw_buf_head(&articles), hw_buf_avail(&articles));
	buf_puts(&result, "],\"apiContext\":");
	if (have_ctx) {
		(void)hw_buf_append(&result, hw_buf_head(&api_ctx), hw_buf_avail(&api_ctx));
	} else {
		buf_puts(&result, "null");
	}
	buf_puts(&result, "}");

	if (ok) {
		mkdir_p(wiki_dir);
		(void)write_file_atomic(full_cache, (const char *)hw_buf_head(&result), hw_buf_avail(&result));
	}

	(void)hw_buf_append(out, hw_buf_head(&result), hw_buf_avail(&result));
	buf_puts(out, "\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&result);
	hw_buf_free(&articles);
	hw_buf_free(&api_ctx);
	if (is_error) *is_error = ok ? 0 : 1;
	return 0;
}

// ---- Tool 5: roblox_api_compat_diff ----------------------------------------------------------

static const char *const KNOWN_ROBLOX_GLOBALS[] = {
    "game",
    "Game",
    "workspace",
    "Workspace",
    "script",
    "shared",
    "_G",
    "Instance",
    "Vector3",
    "Vector2",
    "Vector3int16",
    "Vector2int16",
    "CFrame",
    "Color3",
    "BrickColor",
    "UDim2",
    "UDim",
    "Rect",
    "Ray",
    "Region3",
    "Region3int16",
    "RaycastParams",
    "OverlapParams",
    "TweenInfo",
    "NumberSequence",
    "NumberSequenceKeypoint",
    "ColorSequence",
    "ColorSequenceKeypoint",
    "NumberRange",
    "PhysicalProperties",
    "Faces",
    "Axes",
    "Random",
    "DateTime",
    "Font",
    "PathWaypoint",
    "Enum",
    "task",
    "wait",
    "spawn",
    "delay",
    "tick",
    "time",
    "elapsedTime",
    "typeof",
    "warn",
    "ypcall",
    "LoadLibrary",
    "settings",
    "UserSettings",
    "version",
    "Version",
    "stats",
    "Stats",
    "PluginManager",
    "printidentity",
    "DebuggerManager",
};
static const size_t KNOWN_GLOBALS_COUNT = sizeof(KNOWN_ROBLOX_GLOBALS) / sizeof(KNOWN_ROBLOX_GLOBALS[0]);

static const char *const KNOWN_ROBLOX_DATATYPES[] = {
    "Vector3",
    "Vector2",
    "Vector3int16",
    "Vector2int16",
    "CFrame",
    "Color3",
    "BrickColor",
    "UDim2",
    "UDim",
    "Rect",
    "Ray",
    "Region3",
    "Region3int16",
    "RaycastParams",
    "OverlapParams",
    "TweenInfo",
    "NumberSequence",
    "NumberSequenceKeypoint",
    "ColorSequence",
    "ColorSequenceKeypoint",
    "NumberRange",
    "PhysicalProperties",
    "Faces",
    "Axes",
    "Random",
    "DateTime",
    "Font",
    "PathWaypoint",
    "Instance",
};
static const size_t KNOWN_DATATYPES_COUNT = sizeof(KNOWN_ROBLOX_DATATYPES) / sizeof(KNOWN_ROBLOX_DATATYPES[0]);

static const char *const KNOWN_ROBLOX_SERVICES[] = {
    "Workspace",
    "Players",
    "Lighting",
    "ReplicatedFirst",
    "ReplicatedStorage",
    "ServerScriptService",
    "ServerStorage",
    "StarterGui",
    "StarterPack",
    "StarterPlayer",
    "Teams",
    "SoundService",
    "Chat",
    "TextChatService",
    "RunService",
    "TweenService",
    "UserInputService",
    "ContextActionService",
    "GuiService",
    "HttpService",
    "DataStoreService",
    "MemoryStoreService",
    "MessagingService",
    "MarketplaceService",
    "BadgeService",
    "GamePassService",
    "PointsService",
    "TeleportService",
    "CollectionService",
    "PhysicsService",
    "PathfindingService",
    "ProximityPromptService",
    "Debris",
    "InsertService",
    "ContentProvider",
    "LocalizationService",
    "PolicyService",
    "SocialService",
    "GroupService",
    "VoiceChatService",
    "AvatarEditorService",
    "VRService",
    "HapticService",
    "Stats",
    "LogService",
    "TestService",
    "ChangeHistoryService",
    "Selection",
    "StudioService",
    "AssetService",
    "KeyframeSequenceProvider",
    "AnimationClipProvider",
};
static const size_t KNOWN_SERVICES_COUNT = sizeof(KNOWN_ROBLOX_SERVICES) / sizeof(KNOWN_ROBLOX_SERVICES[0]);

static int in_str_list(const char *const *list, size_t count, const char *s) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(list[i], s) == 0) return 1;
	}
	return 0;
}

typedef struct {
	char **items;
	size_t count;
	size_t cap;
} str_set;

static void sset_free(str_set *s) {
	for (size_t i = 0; i < s->count; i++) free(s->items[i]);
	free(s->items);
	s->items = NULL;
	s->count = 0;
	s->cap = 0;
}

static int sset_has(const str_set *s, const char *v) {
	for (size_t i = 0; i < s->count; i++) {
		if (strcmp(s->items[i], v) == 0) return 1;
	}
	return 0;
}

static void sset_add(str_set *s, const char *v) {
	if (!v || !v[0] || sset_has(s, v)) return;
	if (s->count == s->cap) {
		size_t nc = s->cap ? s->cap * 2 : 32;
		char **ni = realloc(s->items, nc * sizeof(char *));
		if (!ni) return;
		s->items = ni;
		s->cap = nc;
	}
	s->items[s->count++] = strdup(v);
}

static void sset_sort(str_set *s) {
	if (s->count > 1) qsort(s->items, s->count, sizeof(char *), cmp_cstr_ptr);
}

typedef struct {
	char source_path[1024];
	int loaded;
	str_set globals;
	str_set services;
	str_set classes;
	str_set methods;
	str_set properties;
	str_set signals;
	str_set dt_members; // stored as "Datatype.member"
} engine_surface;

static void surface_free(engine_surface *sf) {
	sset_free(&sf->globals);
	sset_free(&sf->services);
	sset_free(&sf->classes);
	sset_free(&sf->methods);
	sset_free(&sf->properties);
	sset_free(&sf->signals);
	sset_free(&sf->dt_members);
}

static const char *skip_ws_c(const char *p) {
	while (p && isspace((unsigned char)*p)) p++;
	return p;
}

static int read_c_quoted(const char *p, char *out, size_t cap, const char **end_out) {
	p = skip_ws_c(p);
	if (*p != '"') return 0;
	p++;
	size_t o = 0;
	while (*p && *p != '"' && o + 1 < cap) {
		out[o++] = *p++;
	}
	if (*p != '"') return 0;
	out[o] = '\0';
	if (end_out) *end_out = p + 1;
	return 1;
}

static void scan_table_set_str(const char *src, const char *table_expr, str_set *target, str_set *also,
                               str_set *sig_target, const char *dt_prefix) {
	const char *p = src;
	while ((p = strstr(p, "hw_luau_table_set_str")) != NULL) {
		p += strlen("hw_luau_table_set_str");
		p = skip_ws_c(p);
		if (*p != '(') continue;
		p = skip_ws_c(p + 1);
		if (strncmp(p, "vm", 2) != 0) continue;
		p = skip_ws_c(p + 2);
		if (*p != ',') continue;
		p = skip_ws_c(p + 1);
		size_t tlen = strlen(table_expr);
		if (strncmp(p, table_expr, tlen) != 0) continue;
		p = skip_ws_c(p + tlen);
		if (*p != ',') continue;
		char name[128] = "";
		const char *after = NULL;
		if (!read_c_quoted(p + 1, name, sizeof(name), &after)) continue;
		if (dt_prefix) {
			char full[256];
			snprintf(full, sizeof(full), "%s.%s", dt_prefix, name);
			sset_add(target, full);
		} else {
			if (sig_target) {
				if (name[0] >= 'A' && name[0] <= 'Z') {
					sset_add(target, name);
					const char *cp = skip_ws_c(after);
					if (*cp == ',') {
						const char *rhs = skip_ws_c(cp + 1);
						const char *rp = strchr(rhs, ')');
						if (rp) {
							const char *ms = strstr(rhs, "make_signal");
							if (ms && ms < rp) sset_add(sig_target, name);
						}
					}
				}
			} else {
				sset_add(target, name);
				if (also) sset_add(also, name);
			}
		}
	}
}

static void parse_engine_api_surface(engine_surface *sf) {
	memset(sf, 0, sizeof(*sf));
	const char *env = getenv("HW_ROBLOX_ENGINE_API_C");
	const char *cands[4];
	size_t nc = 0;
	if (env && env[0]) cands[nc++] = env;
	cands[nc++] = RBX_DEFAULT_ENGINE_C;
	cands[nc++] = "../src/engine/luau_roblox_api.c";
	cands[nc++] = "../../src/engine/luau_roblox_api.c";

	char *src = NULL;
	for (size_t i = 0; i < nc; i++) {
		src = read_file_all(cands[i], NULL);
		if (src) {
			snprintf(sf->source_path, sizeof(sf->source_path), "%s", cands[i]);
			sf->loaded = 1;
			break;
		}
	}
	if (!src) {
		snprintf(sf->source_path, sizeof(sf->source_path), "%s", env && env[0] ? env : RBX_DEFAULT_ENGINE_C);
		return;
	}

	// 1. Globals: hw_luau_vm_set_global(vm, "Name", ...)
	const char *p = src;
	while ((p = strstr(p, "hw_luau_vm_set_global")) != NULL) {
		p += strlen("hw_luau_vm_set_global");
		p = skip_ws_c(p);
		if (*p != '(') continue;
		p = skip_ws_c(p + 1);
		if (strncmp(p, "vm", 2) != 0) continue;
		p = skip_ws_c(p + 2);
		if (*p != ',') continue;
		char name[128] = "";
		if (read_c_quoted(p + 1, name, sizeof(name), NULL)) sset_add(&sf->globals, name);
	}

	// 2. Services: rc->services
	scan_table_set_str(src, "rc->services", &sf->services, &sf->classes, NULL, NULL);

	// 3. Classes: strcmp(cls_name|want|have, "Name") == 0 and make_instance(vm, "Name"
	p = src;
	while ((p = strstr(p, "strcmp")) != NULL) {
		p += 6;
		p = skip_ws_c(p);
		if (*p != '(') continue;
		p = skip_ws_c(p + 1);
		int is_cls_var = (strncmp(p, "cls_name", 8) == 0 && (p[8] == ',' || isspace((unsigned char)p[8])));
		int is_want = (strncmp(p, "want", 4) == 0 && (p[4] == ',' || isspace((unsigned char)p[4])));
		int is_have = (strncmp(p, "have", 4) == 0 && (p[4] == ',' || isspace((unsigned char)p[4])));
		int is_k = (strncmp(p, "k", 1) == 0 && (p[1] == ',' || isspace((unsigned char)p[1])));
		if (!is_cls_var && !is_want && !is_have && !is_k) continue;
		const char *comma = strchr(p, ',');
		if (!comma) continue;
		char name[128] = "";
		const char *after = NULL;
		if (read_c_quoted(comma + 1, name, sizeof(name), &after) && name[0] >= 'A' && name[0] <= 'Z') {
			const char *rp = skip_ws_c(after);
			if (*rp == ')') {
				const char *eq = skip_ws_c(rp + 1);
				if (eq[0] == '=' && eq[1] == '=') {
					if (is_k)
						sset_add(&sf->properties, name);
					else
						sset_add(&sf->classes, name);
				}
			}
		}
	}
	p = src;
	while ((p = strstr(p, "make_instance")) != NULL) {
		p += strlen("make_instance");
		p = skip_ws_c(p);
		if (*p != '(') continue;
		p = skip_ws_c(p + 1);
		if (strncmp(p, "vm", 2) != 0) continue;
		p = skip_ws_c(p + 2);
		if (*p != ',') continue;
		char name[128] = "";
		if (read_c_quoted(p + 1, name, sizeof(name), NULL) && name[0] >= 'A' && name[0] <= 'Z') {
			sset_add(&sf->classes, name);
		}
	}

	// 4. Methods
	scan_table_set_str(src, "rc->inst_methods", &sf->methods, NULL, NULL, NULL);
	scan_table_set_str(src, "sig_methods", &sf->methods, NULL, NULL, NULL);
	scan_table_set_str(src, "conn_methods", &sf->methods, NULL, NULL, NULL);
	scan_table_set_str(src, "tw_methods", &sf->methods, NULL, NULL, NULL);
	scan_table_set_str(src, "rc->tween_service", &sf->methods, NULL, NULL, NULL);

	// 5. Properties and signals
	scan_table_set_str(src, "inst", &sf->properties, NULL, &sf->signals, NULL);
	scan_table_set_str(src, "rc->run_service", &sf->properties, NULL, &sf->signals, NULL);
	scan_table_set_str(src, "tw_obj", &sf->properties, NULL, &sf->signals, NULL);
	scan_table_set_str(src, "conn", &sf->properties, NULL, &sf->signals, NULL);
	sset_add(&sf->properties, "Parent");

	// 6. Datatype library members
	scan_table_set_str(src, "vec3_lib", &sf->dt_members, NULL, NULL, "Vector3");
	scan_table_set_str(src, "cf_lib", &sf->dt_members, NULL, NULL, "CFrame");
	scan_table_set_str(src, "c3_lib", &sf->dt_members, NULL, NULL, "Color3");
	scan_table_set_str(src, "c3_methods", &sf->dt_members, NULL, NULL, "Color3");
	scan_table_set_str(src, "u2_lib", &sf->dt_members, NULL, NULL, "UDim2");
	scan_table_set_str(src, "ti_lib", &sf->dt_members, NULL, NULL, "TweenInfo");
	scan_table_set_str(src, "task_lib", &sf->dt_members, NULL, NULL, "task");
	scan_table_set_str(src, "inst_lib", &sf->dt_members, NULL, NULL, "Instance");

	free(src);
}

static void strip_lua_comments(const char *src, hw_buf *out) {
	size_t n = strlen(src);
	size_t i = 0;
	while (i < n) {
		if (src[i] == '-' && i + 1 < n && src[i + 1] == '-') {
			if (i + 2 < n && src[i + 2] == '[') {
				size_t eq = 0;
				size_t k = i + 3;
				while (k < n && src[k] == '=') {
					eq++;
					k++;
				}
				if (k < n && src[k] == '[') {
					char close[64];
					if (eq + 2 < sizeof(close)) {
						close[0] = ']';
						for (size_t e = 0; e < eq; e++) close[1 + e] = '=';
						close[1 + eq] = ']';
						close[2 + eq] = '\0';
						const char *end = strstr(src + k + 1, close);
						if (!end) break;
						(void)hw_buf_append_u8(out, ' ');
						i = (size_t)(end - src) + strlen(close);
						continue;
					}
				}
			}
			const char *nl = strchr(src + i + 2, '\n');
			if (!nl) break;
			(void)hw_buf_append_u8(out, '\n');
			i = (size_t)(nl - src) + 1;
			continue;
		}
		if (src[i] == '"' || src[i] == '\'') {
			char q = src[i];
			size_t j = i + 1;
			while (j < n) {
				if (src[j] == '\\') {
					j += 2;
					continue;
				}
				if (src[j] == q) {
					j++;
					break;
				}
				j++;
			}
			if (j > n) j = n;
			(void)hw_buf_append(out, src + i, j - i);
			i = j;
			continue;
		}
		(void)hw_buf_append_u8(out, (uint8_t)src[i++]);
	}
	(void)hw_buf_append_u8(out, '\0');
}

static int is_ident_start(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_ident_char(char c) {
	return is_ident_start(c) || (c >= '0' && c <= '9');
}

static size_t read_ident(const char *p, char *out, size_t cap) {
	size_t n = 0;
	while (is_ident_char(p[n]) && n + 1 < cap) {
		out[n] = p[n];
		n++;
	}
	out[n] = '\0';
	return n;
}

static int read_lua_quoted(const char *p, char *out, size_t cap) {
	p = skip_ws_c(p);
	if (*p != '"' && *p != '\'') return 0;
	char q = *p++;
	size_t n = 0;
	while (is_ident_char(*p) && n + 1 < cap) {
		out[n++] = *p++;
	}
	if (*p != q || n == 0) return 0;
	out[n] = '\0';
	return 1;
}

typedef struct {
	const char *owner;
	int deprecated;
} dump_mem_ref;

static int dump_member_lookup(const rbx_dump_index *idx, const char *name, char owners[5][128], size_t *owner_count,
                              int *all_deprecated) {
	*owner_count = 0;
	*all_deprecated = 1;
	int found = 0;
	if (!idx || !name) return 0;
	for (size_t i = 0; i < idx->class_count; i++) {
		const rbx_class *c = &idx->classes[i];
		for (size_t j = 0; j < c->member_count; j++) {
			const rbx_member *m = &c->members[j];
			if (strcmp(m->name, name) == 0) {
				found = 1;
				if (!m->deprecated) *all_deprecated = 0;
				int dup = 0;
				for (size_t k = 0; k < *owner_count; k++) {
					if (strcmp(owners[k], c->name) == 0) {
						dup = 1;
						break;
					}
				}
				if (!dup && *owner_count < 5) {
					snprintf(owners[(*owner_count)++], 128, "%s", c->name);
				}
			}
		}
	}
	if (!found) *all_deprecated = 0;
	return found;
}

static void write_owners_json(hw_buf *b, char owners[5][128], size_t count) {
	buf_puts(b, "[");
	for (size_t i = 0; i < count; i++) {
		if (i > 0) buf_puts(b, ",");
		buf_json_str(b, owners[i]);
	}
	buf_puts(b, "]");
}

static void write_sset_json(hw_buf *b, const str_set *s) {
	buf_puts(b, "[");
	for (size_t i = 0; i < s->count; i++) {
		if (i > 0) buf_puts(b, ",");
		buf_json_str(b, s->items[i]);
	}
	buf_puts(b, "]");
}

static void record_legacy_dep(hw_buf *dep_b, size_t *dep_count, str_set *seen_keys, const char *name,
                              const legacy_entry *e, const char *context) {
	char key[384];
	snprintf(key, sizeof(key), "%s:%s:%s", e->kind, e->owner ? e->owner : "", e->name);
	if (sset_has(seen_keys, key)) return;
	sset_add(seen_keys, key);
	if ((*dep_count)++ > 0) buf_puts(dep_b, ",");
	buf_puts(dep_b, "{\"name\":");
	buf_json_str(dep_b, name);
	buf_puts(dep_b, ",\"kind\":");
	buf_json_str(dep_b, e->kind);
	buf_puts(dep_b, ",\"owner\":");
	buf_json_str_or_null(dep_b, e->owner);
	buf_puts(dep_b, ",\"era\":");
	buf_json_str(dep_b, e->era);
	buf_puts(dep_b, ",\"status\":");
	buf_json_str(dep_b, e->status);
	buf_puts(dep_b, ",\"replacement\":");
	buf_json_str(dep_b, e->replacement);
	buf_puts(dep_b, ",\"summary\":");
	buf_json_str(dep_b, e->summary);
	buf_puts(dep_b, ",\"context\":");
	buf_json_str(dep_b, context);
	buf_puts(dep_b, "}");
}

int hw_ops_roblox_api_compat_diff(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	char *script_src = j_get_str_alloc(args, "scriptSource");
	if (!script_src) {
		finish_err(out, is_error, "scriptSource must be a non-empty string.");
		return 0;
	}
	int only_ws = 1;
	for (const char *p = script_src; *p; p++) {
		if (!isspace((unsigned char)*p)) {
			only_ws = 0;
			break;
		}
	}
	if (only_ws) {
		free(script_src);
		finish_err(out, is_error, "scriptSource must be a non-empty string.");
		return 0;
	}

	char err[384] = "";
	rbx_dump_index *idx = rbx_get_index(err, sizeof(err));
	if (!idx) {
		free(script_src);
		finish_err(out, is_error, err);
		return 0;
	}

	engine_surface sf;
	parse_engine_api_surface(&sf);

	hw_buf code_b;
	hw_buf_init(&code_b);
	strip_lua_comments(script_src, &code_b);
	free(script_src);
	const char *code = (const char *)hw_buf_head(&code_b);

	str_set used_services = {0}, used_classes = {0}, used_methods = {0}, used_props = {0};
	str_set used_globals = {0}, used_enums = {0}, used_dts = {0}, used_dt_mems = {0};

	// Scan code tokens (skipping string literals for identifier/global checks).
	for (const char *p = code; *p; p++) {
		if (*p == '"' || *p == '\'') {
			char q = *p++;
			while (*p) {
				if (*p == '\\' && p[1]) {
					p += 2;
					continue;
				}
				if (*p == q) break;
				p++;
			}
			if (!*p) break;
			continue;
		}
		if (*p == ':') {
			const char *q = skip_ws_c(p + 1);
			if (is_ident_start(*q)) {
				char meth[128];
				size_t mlen = read_ident(q, meth, sizeof(meth));
				const char *after = skip_ws_c(q + mlen);
				if (*after == '(') {
					sset_add(&used_methods, meth);
					if (strcmp(meth, "IsA") == 0 || strcmp(meth, "isA") == 0 ||
					    strcmp(meth, "FindFirstChildOfClass") == 0 || strcmp(meth, "FindFirstChildWhichIsA") == 0 ||
					    strcmp(meth, "FindFirstAncestorOfClass") == 0 ||
					    strcmp(meth, "FindFirstAncestorWhichIsA") == 0) {
						char cls[128];
						if (read_lua_quoted(after + 1, cls, sizeof(cls))) sset_add(&used_classes, cls);
					}
				}
			}
			continue;
		}
		if (is_ident_start(*p) && (p == code || (!is_ident_char(p[-1]) && p[-1] != '.' && p[-1] != ':'))) {
			char id[128];
			size_t ilen = read_ident(p, id, sizeof(id));
			const char *after = skip_ws_c(p + ilen);

			if (in_str_list(KNOWN_ROBLOX_GLOBALS, KNOWN_GLOBALS_COUNT, id)) {
				sset_add(&used_globals, id);
				if (in_str_list(KNOWN_ROBLOX_DATATYPES, KNOWN_DATATYPES_COUNT, id)) sset_add(&used_dts, id);
			}

			// game:GetService("X") / game:FindService("X") / game:service("X")
			if ((strcmp(id, "game") == 0 || strcmp(id, "Game") == 0) && *after == ':') {
				const char *m = skip_ws_c(after + 1);
				char mn[64];
				size_t mlen = read_ident(m, mn, sizeof(mn));
				if (strcmp(mn, "GetService") == 0 || strcmp(mn, "FindService") == 0 || strcmp(mn, "service") == 0) {
					const char *lp = skip_ws_c(m + mlen);
					if (*lp == '(') {
						char svc[128];
						if (read_lua_quoted(lp + 1, svc, sizeof(svc))) sset_add(&used_services, svc);
					}
				}
			}

			// Enum.EnumName[.ItemName]
			if (strcmp(id, "Enum") == 0 && *after == '.') {
				const char *ep = skip_ws_c(after + 1);
				char en[128];
				size_t elen = read_ident(ep, en, sizeof(en));
				if (elen > 0) {
					const char *dot2 = skip_ws_c(ep + elen);
					if (*dot2 == '.') {
						const char *ip = skip_ws_c(dot2 + 1);
						char it[128];
						size_t itlen = read_ident(ip, it, sizeof(it));
						if (itlen > 0) {
							char full[260];
							snprintf(full, sizeof(full), "%s.%s", en, it);
							sset_add(&used_enums, full);
						} else {
							sset_add(&used_enums, en);
						}
					} else {
						sset_add(&used_enums, en);
					}
				}
				p += ilen - 1;
				continue;
			}

			// lhs.rhs
			if (*after == '.') {
				const char *rp = skip_ws_c(after + 1);
				char rhs[128];
				size_t rlen = read_ident(rp, rhs, sizeof(rhs));
				if (rlen > 0) {
					if ((strcmp(id, "game") == 0 || strcmp(id, "Game") == 0) && rhs[0] >= 'A' && rhs[0] <= 'Z' &&
					    (in_str_list(KNOWN_ROBLOX_SERVICES, KNOWN_SERVICES_COUNT, rhs) ||
					     find_class_exact(idx, rhs) != NULL)) {
						sset_add(&used_services, rhs);
					} else if (strcmp(id, "Instance") == 0 && strcmp(rhs, "new") == 0) {
						const char *lp = skip_ws_c(rp + rlen);
						if (*lp == '(') {
							char cls[128];
							if (read_lua_quoted(lp + 1, cls, sizeof(cls))) sset_add(&used_classes, cls);
						}
					}
					if (in_str_list(KNOWN_ROBLOX_DATATYPES, KNOWN_DATATYPES_COUNT, id) || strcmp(id, "task") == 0) {
						if (in_str_list(KNOWN_ROBLOX_DATATYPES, KNOWN_DATATYPES_COUNT, id)) sset_add(&used_dts, id);
						char full[260];
						snprintf(full, sizeof(full), "%s.%s", id, rhs);
						sset_add(&used_dt_mems, full);
					} else if (rhs[0] >= 'A' && rhs[0] <= 'Z') {
						if (!(strcmp(id, "game") == 0 || strcmp(id, "Game") == 0) || !sset_has(&used_services, rhs)) {
							sset_add(&used_props, rhs);
						}
					}
				}
			}
			p += ilen - 1;
		}
	}
	hw_buf_free(&code_b);

	sset_sort(&used_services);
	sset_sort(&used_classes);
	sset_sort(&used_methods);
	sset_sort(&used_props);
	sset_sort(&used_globals);
	sset_sort(&used_enums);
	sset_sort(&used_dts);
	sset_sort(&used_dt_mems);

	hw_buf sup_svc, sup_cls, sup_meth, sup_prop, sup_glob, sup_dtm;
	hw_buf mis_svc, mis_cls, mis_meth, mis_prop, mis_glob, mis_enum, mis_dtm;
	hw_buf dep_b;
	str_set seen_leg = {0};
	hw_buf_init(&sup_svc);
	hw_buf_init(&sup_cls);
	hw_buf_init(&sup_meth);
	hw_buf_init(&sup_prop);
	hw_buf_init(&sup_glob);
	hw_buf_init(&sup_dtm);
	hw_buf_init(&mis_svc);
	hw_buf_init(&mis_cls);
	hw_buf_init(&mis_meth);
	hw_buf_init(&mis_prop);
	hw_buf_init(&mis_glob);
	hw_buf_init(&mis_enum);
	hw_buf_init(&mis_dtm);
	hw_buf_init(&dep_b);

	size_t n_sup_svc = 0, n_sup_cls = 0, n_sup_meth = 0, n_sup_prop = 0, n_sup_glob = 0, n_sup_dtm = 0;
	size_t n_mis_svc = 0, n_mis_cls = 0, n_mis_meth = 0, n_mis_prop = 0, n_mis_glob = 0, n_mis_enum = 0, n_mis_dtm = 0;
	size_t n_dep = 0;

	// Services
	for (size_t i = 0; i < used_services.count; i++) {
		const char *svc = used_services.items[i];
		const rbx_class *cls = find_class_exact(idx, svc);
		if (cls && cls->deprecated) {
			if (n_dep++ > 0) buf_puts(&dep_b, ",");
			buf_puts(&dep_b, "{\"name\":");
			buf_json_str(&dep_b, svc);
			buf_puts(&dep_b, ",\"kind\":\"service\",\"status\":\"deprecated\",\"source\":\"api-dump\"}");
		}
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			if (strcmp(LEGACY_APIS[li].name, svc) == 0) {
				record_legacy_dep(&dep_b, &n_dep, &seen_leg, svc, &LEGACY_APIS[li], "service");
			}
		}
		if (sset_has(&sf.services, svc)) {
			if (n_sup_svc++ > 0) buf_puts(&sup_svc, ",");
			buf_json_str(&sup_svc, svc);
		} else {
			if (n_mis_svc++ > 0) buf_puts(&mis_svc, ",");
			buf_puts(&mis_svc, "{\"name\":");
			buf_json_str(&mis_svc, svc);
			buf_printf(
			    &mis_svc,
			    ",\"inApiDump\":%s,\"note\":\"luau_roblox_api.c creates a stub Instance on GetService() but has no native service methods/events for this service.\"}",
			    cls ? "true" : "false");
		}
	}

	// Classes
	for (size_t i = 0; i < used_classes.count; i++) {
		const char *cn = used_classes.items[i];
		const rbx_class *cls = find_class_exact(idx, cn);
		if (cls && cls->deprecated) {
			if (n_dep++ > 0) buf_puts(&dep_b, ",");
			buf_puts(&dep_b, "{\"name\":");
			buf_json_str(&dep_b, cn);
			buf_puts(&dep_b, ",\"kind\":\"class\",\"status\":\"deprecated\",\"source\":\"api-dump\"}");
		}
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			if (strcmp(LEGACY_APIS[li].name, cn) == 0) {
				record_legacy_dep(&dep_b, &n_dep, &seen_leg, cn, &LEGACY_APIS[li], "class");
			}
		}
		if (sset_has(&sf.classes, cn)) {
			if (n_sup_cls++ > 0) buf_puts(&sup_cls, ",");
			buf_json_str(&sup_cls, cn);
		} else {
			if (n_mis_cls++ > 0) buf_puts(&mis_cls, ",");
			buf_puts(&mis_cls, "{\"name\":");
			buf_json_str(&mis_cls, cn);
			buf_printf(&mis_cls, ",\"inApiDump\":%s,\"superclass\":", cls ? "true" : "false");
			buf_json_str_or_null(&mis_cls, cls ? cls->superclass : NULL);
			buf_printf(&mis_cls, ",\"deprecated\":%s}", (cls && cls->deprecated) ? "true" : "false");
		}
	}

	// Methods
	for (size_t i = 0; i < used_methods.count; i++) {
		const char *mn = used_methods.items[i];
		char owners[5][128];
		size_t oc = 0;
		int all_dep = 0;
		int in_dump = dump_member_lookup(idx, mn, owners, &oc, &all_dep);
		if (all_dep) {
			if (n_dep++ > 0) buf_puts(&dep_b, ",");
			buf_puts(&dep_b, "{\"name\":");
			buf_json_str(&dep_b, mn);
			buf_puts(&dep_b, ",\"kind\":\"method\",\"owners\":");
			write_owners_json(&dep_b, owners, oc);
			buf_puts(&dep_b, ",\"status\":\"deprecated\",\"source\":\"api-dump\"}");
		}
		int in_leg = 0;
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			if (strcmp(LEGACY_APIS[li].name, mn) == 0) {
				in_leg = 1;
				if (strcmp(LEGACY_APIS[li].kind, "method") == 0) {
					record_legacy_dep(&dep_b, &n_dep, &seen_leg, mn, &LEGACY_APIS[li], "method");
				}
			}
		}
		if (sset_has(&sf.methods, mn)) {
			if (n_sup_meth++ > 0) buf_puts(&sup_meth, ",");
			buf_json_str(&sup_meth, mn);
		} else if (in_dump || in_leg) {
			if (n_mis_meth++ > 0) buf_puts(&mis_meth, ",");
			buf_puts(&mis_meth, "{\"name\":");
			buf_json_str(&mis_meth, mn);
			buf_printf(&mis_meth, ",\"inApiDump\":%s,\"owners\":", in_dump ? "true" : "false");
			write_owners_json(&mis_meth, owners, oc);
			buf_puts(&mis_meth, "}");
		}
	}

	// Properties
	for (size_t i = 0; i < used_props.count; i++) {
		const char *pn = used_props.items[i];
		char owners[5][128];
		size_t oc = 0;
		int all_dep = 0;
		int in_dump = dump_member_lookup(idx, pn, owners, &oc, &all_dep);
		if (all_dep) {
			if (n_dep++ > 0) buf_puts(&dep_b, ",");
			buf_puts(&dep_b, "{\"name\":");
			buf_json_str(&dep_b, pn);
			buf_puts(&dep_b, ",\"kind\":\"property\",\"owners\":");
			write_owners_json(&dep_b, owners, oc);
			buf_puts(&dep_b, ",\"status\":\"deprecated\",\"source\":\"api-dump\"}");
		}
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			if (strcmp(LEGACY_APIS[li].name, pn) == 0 && strcmp(LEGACY_APIS[li].kind, "property") == 0) {
				record_legacy_dep(&dep_b, &n_dep, &seen_leg, pn, &LEGACY_APIS[li], "property");
			}
		}
		if (sset_has(&sf.properties, pn) || sset_has(&sf.signals, pn)) {
			if (n_sup_prop++ > 0) buf_puts(&sup_prop, ",");
			buf_json_str(&sup_prop, pn);
		} else if (in_dump) {
			if (n_mis_prop++ > 0) buf_puts(&mis_prop, ",");
			buf_puts(&mis_prop, "{\"name\":");
			buf_json_str(&mis_prop, pn);
			buf_puts(&mis_prop, ",\"inApiDump\":true,\"owners\":");
			write_owners_json(&mis_prop, owners, oc);
			buf_puts(&mis_prop, "}");
		}
	}

	// Globals
	for (size_t i = 0; i < used_globals.count; i++) {
		const char *gn = used_globals.items[i];
		int is_leg = 0;
		for (size_t li = 0; li < LEGACY_API_COUNT; li++) {
			if (strcmp(LEGACY_APIS[li].name, gn) == 0 && strcmp(LEGACY_APIS[li].kind, "global") == 0) {
				is_leg = 1;
				record_legacy_dep(&dep_b, &n_dep, &seen_leg, gn, &LEGACY_APIS[li], "global");
			}
		}
		if (sset_has(&sf.globals, gn)) {
			if (n_sup_glob++ > 0) buf_puts(&sup_glob, ",");
			buf_json_str(&sup_glob, gn);
		} else {
			if (n_mis_glob++ > 0) buf_puts(&mis_glob, ",");
			buf_puts(&mis_glob, "{\"name\":");
			buf_json_str(&mis_glob, gn);
			buf_printf(&mis_glob, ",\"legacy\":%s}", is_leg ? "true" : "false");
		}
	}

	// Enums
	for (size_t i = 0; i < used_enums.count; i++) {
		const char *ev = used_enums.items[i];
		char ename[128] = "";
		char iname[128] = "";
		const char *dot = strchr(ev, '.');
		if (dot) {
			size_t el = (size_t)(dot - ev);
			if (el >= sizeof(ename)) el = sizeof(ename) - 1;
			memcpy(ename, ev, el);
			ename[el] = '\0';
			snprintf(iname, sizeof(iname), "%s", dot + 1);
		} else {
			snprintf(ename, sizeof(ename), "%s", ev);
		}
		const rbx_enum *en = NULL;
		for (size_t k = 0; k < idx->enum_count; k++) {
			if (strcmp(idx->enums[k].name, ename) == 0) {
				en = &idx->enums[k];
				break;
			}
		}
		int valid_item = 1;
		if (en && iname[0]) {
			valid_item = 0;
			for (size_t k = 0; k < en->item_count; k++) {
				if (strcmp(en->items[k].name, iname) == 0) {
					valid_item = 1;
					break;
				}
			}
		}
		char qual[280];
		snprintf(qual, sizeof(qual), "Enum.%s", ev);
		if (n_mis_enum++ > 0) buf_puts(&mis_enum, ",");
		buf_puts(&mis_enum, "{\"name\":");
		buf_json_str(&mis_enum, qual);
		buf_printf(&mis_enum, ",\"inApiDump\":%s}", (en && valid_item) ? "true" : "false");
	}

	// Datatype / task members
	for (size_t i = 0; i < used_dt_mems.count; i++) {
		const char *dtm = used_dt_mems.items[i];
		const char *dot = strchr(dtm, '.');
		char dt[128] = "", mem[128] = "";
		if (dot) {
			size_t dl = (size_t)(dot - dtm);
			if (dl >= sizeof(dt)) dl = sizeof(dt) - 1;
			memcpy(dt, dtm, dl);
			dt[dl] = '\0';
			snprintf(mem, sizeof(mem), "%s", dot + 1);
		}
		if (sset_has(&sf.dt_members, dtm)) {
			if (n_sup_dtm++ > 0) buf_puts(&sup_dtm, ",");
			buf_json_str(&sup_dtm, dtm);
		} else {
			if (n_mis_dtm++ > 0) buf_puts(&mis_dtm, ",");
			buf_puts(&mis_dtm, "{\"name\":");
			buf_json_str(&mis_dtm, dtm);
			buf_puts(&mis_dtm, ",\"datatype\":");
			buf_json_str(&mis_dtm, dt);
			buf_puts(&mis_dtm, ",\"member\":");
			buf_json_str(&mis_dtm, mem);
			buf_puts(&mis_dtm, "}");
		}
	}

	size_t supported_count = n_sup_svc + n_sup_cls + n_sup_meth + n_sup_prop + n_sup_glob + n_sup_dtm;
	size_t missing_count = n_mis_svc + n_mis_cls + n_mis_meth + n_mis_prop + n_mis_glob + n_mis_enum + n_mis_dtm;
	size_t total_checked = supported_count + missing_count;
	long compat_pct = total_checked > 0 ? (long)(((double)supported_count / (double)total_checked) * 100.0 + 0.5)
	                                    : 100L;

	sset_sort(&sf.globals);
	sset_sort(&sf.services);
	sset_sort(&sf.classes);
	sset_sort(&sf.methods);
	sset_sort(&sf.signals);

	buf_printf(
	    out,
	    "{\"ok\":true,\"summary\":{\"totalChecked\":%zu,\"supportedCount\":%zu,\"missingCount\":%zu,"
	    "\"deprecatedOrLegacyCount\":%zu,\"compatibilityPct\":%ld,\"engineSourceLoaded\":%s},\"used\":{\"services\":",
	    total_checked, supported_count, missing_count, n_dep, compat_pct, sf.loaded ? "true" : "false");
	write_sset_json(out, &used_services);
	buf_puts(out, ",\"classes\":");
	write_sset_json(out, &used_classes);
	buf_puts(out, ",\"methods\":");
	write_sset_json(out, &used_methods);
	buf_puts(out, ",\"properties\":");
	write_sset_json(out, &used_props);
	buf_puts(out, ",\"globals\":");
	write_sset_json(out, &used_globals);
	buf_puts(out, ",\"enums\":[");
	for (size_t i = 0; i < used_enums.count; i++) {
		if (i > 0) buf_puts(out, ",");
		char qual[280];
		snprintf(qual, sizeof(qual), "Enum.%s", used_enums.items[i]);
		buf_json_str(out, qual);
	}
	buf_puts(out, "],\"datatypes\":");
	write_sset_json(out, &used_dts);
	buf_puts(out, ",\"datatypeMembers\":");
	write_sset_json(out, &used_dt_mems);

	buf_puts(out, "},\"supportedInEngine\":{\"services\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_svc), hw_buf_avail(&sup_svc));
	buf_puts(out, "],\"classes\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_cls), hw_buf_avail(&sup_cls));
	buf_puts(out, "],\"methods\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_meth), hw_buf_avail(&sup_meth));
	buf_puts(out, "],\"properties\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_prop), hw_buf_avail(&sup_prop));
	buf_puts(out, "],\"globals\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_glob), hw_buf_avail(&sup_glob));
	buf_puts(out, "],\"datatypeMembers\":[");
	(void)hw_buf_append(out, hw_buf_head(&sup_dtm), hw_buf_avail(&sup_dtm));

	buf_puts(out, "]},\"missingInEngine\":{\"services\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_svc), hw_buf_avail(&mis_svc));
	buf_puts(out, "],\"classes\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_cls), hw_buf_avail(&mis_cls));
	buf_puts(out, "],\"methods\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_meth), hw_buf_avail(&mis_meth));
	buf_puts(out, "],\"properties\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_prop), hw_buf_avail(&mis_prop));
	buf_puts(out, "],\"globals\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_glob), hw_buf_avail(&mis_glob));
	buf_puts(out, "],\"enums\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_enum), hw_buf_avail(&mis_enum));
	buf_puts(out, "],\"datatypeMembers\":[");
	(void)hw_buf_append(out, hw_buf_head(&mis_dtm), hw_buf_avail(&mis_dtm));

	buf_puts(out, "]},\"deprecatedOrLegacy\":[");
	(void)hw_buf_append(out, hw_buf_head(&dep_b), hw_buf_avail(&dep_b));
	buf_puts(out, "],\"engineSurface\":{\"sourcePath\":");
	buf_json_str(out, sf.source_path);
	buf_puts(out, ",\"globals\":");
	write_sset_json(out, &sf.globals);
	buf_puts(out, ",\"services\":");
	write_sset_json(out, &sf.services);
	buf_puts(out, ",\"classes\":");
	write_sset_json(out, &sf.classes);
	buf_puts(out, ",\"methods\":");
	write_sset_json(out, &sf.methods);
	buf_puts(out, ",\"signals\":");
	write_sset_json(out, &sf.signals);
	buf_puts(out, "}}\n");
	(void)hw_buf_append_u8(out, '\0');

	hw_buf_free(&sup_svc);
	hw_buf_free(&sup_cls);
	hw_buf_free(&sup_meth);
	hw_buf_free(&sup_prop);
	hw_buf_free(&sup_glob);
	hw_buf_free(&sup_dtm);
	hw_buf_free(&mis_svc);
	hw_buf_free(&mis_cls);
	hw_buf_free(&mis_meth);
	hw_buf_free(&mis_prop);
	hw_buf_free(&mis_glob);
	hw_buf_free(&mis_enum);
	hw_buf_free(&mis_dtm);
	hw_buf_free(&dep_b);
	sset_free(&seen_leg);
	sset_free(&used_services);
	sset_free(&used_classes);
	sset_free(&used_methods);
	sset_free(&used_props);
	sset_free(&used_globals);
	sset_free(&used_enums);
	sset_free(&used_dts);
	sset_free(&used_dt_mems);
	surface_free(&sf);
	if (is_error) *is_error = 0;
	return 0;
}

// ---- Registration contract -------------------------------------------------------------------

static const char
    *const
        HW_OPS_ROBLOX_API_SCHEMAS
            [] =
                {
                    "{\"name\":\"roblox_api_class\",\"description\":\"Full Roblox class reflection from live API-Dump.json + 2006-2026 legacy table: superclass chain, subclasses, properties, methods, events, callbacks, tags (Deprecated, ReadOnly, NotScriptable, Hidden), and historical aliases/notes.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"Roblox class name (e.g. BasePart, Workspace, Players, HopperBin, Hint, BodyVelocity).\"},\"includeInherited\":{\"type\":\"boolean\",\"description\":\"Include members inherited from superclasses (default true).\"},\"includeDeprecated\":{\"type\":\"boolean\",\"description\":\"Include Deprecated members (default true).\"}}}}",
                    "{\"name\":\"roblox_api_search\",\"description\":\"Instant search across all Roblox classes, properties, methods, events, callbacks, enums, enum items, and 2006-2026 legacy/deprecated APIs.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"query\"],\"properties\":{\"query\":{\"type\":\"string\",\"description\":\"Substring or exact API name to search for.\"},\"kind\":{\"type\":\"string\",\"enum\":[\"all\",\"class\",\"member\",\"property\",\"method\",\"event\",\"callback\",\"enum\",\"legacy\",\"global\"],\"description\":\"Filter results by API kind (default 'all').\"},\"includeDeprecated\":{\"type\":\"boolean\",\"description\":\"Include deprecated APIs in search results (default true).\"},\"limit\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":200,\"description\":\"Maximum number of results to return (default 25).\"}}}}",
                    "{\"name\":\"roblox_api_enum\",\"description\":\"Look up a Roblox Enum and all its EnumItem names, integer values, tags, and LegacyNames (e.g. Material, PartType, HumanoidStateType).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"Roblox Enum name (with or without 'Enum.' prefix).\"}}}}",
                    "{\"name\":\"roblox_api_wiki\",\"description\":\"Live read-only documentation lookup across Roblox Creator Docs, Fandom Roblox Wiki (roblox.fandom.com/api.php), and cached API-Dump context, returning clean structured text and sections.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"topic\"],\"properties\":{\"topic\":{\"type\":\"string\",\"description\":\"Roblox class, enum, legacy API, or wiki article title/topic.\"},\"source\":{\"type\":\"string\",\"enum\":[\"auto\",\"creator-docs\",\"fandom\",\"api-dump\"],\"description\":\"Preferred source: 'auto' (default), 'creator-docs', 'fandom', or 'api-dump'.\"}}}}",
                    "{\"name\":\"roblox_api_compat_diff\",\"description\":\"Static scanner over any Lua/Luau script listing every Roblox service, class, method, property, global, enum, datatype, and legacy API used, cross-referenced against API-Dump.json and holyWisp's src/engine/luau_roblox_api.c to flag missing or deprecated APIs.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"scriptSource\"],\"properties\":{\"scriptSource\":{\"type\":\"string\",\"description\":\"Raw Lua/Luau script source code to analyze.\"}}}}",
};

const char *const *hw_ops_roblox_api_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_ROBLOX_API_SCHEMAS) / sizeof(HW_OPS_ROBLOX_API_SCHEMAS[0]);
	return HW_OPS_ROBLOX_API_SCHEMAS;
}

int hw_ops_roblox_api_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_ROBLOX_API_SCHEMAS) / sizeof(HW_OPS_ROBLOX_API_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_ROBLOX_API_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_roblox_api_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "roblox_api_class") == 0) return hw_ops_roblox_api_class(args_json, out, is_error);
	if (strcmp(tool_name, "roblox_api_search") == 0) return hw_ops_roblox_api_search(args_json, out, is_error);
	if (strcmp(tool_name, "roblox_api_enum") == 0) return hw_ops_roblox_api_enum(args_json, out, is_error);
	if (strcmp(tool_name, "roblox_api_wiki") == 0) return hw_ops_roblox_api_wiki(args_json, out, is_error);
	if (strcmp(tool_name, "roblox_api_compat_diff") == 0)
		return hw_ops_roblox_api_compat_diff(args_json, out, is_error);
	return -2;
}
