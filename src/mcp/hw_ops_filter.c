/*
 * src/mcp/hw_ops_filter.c - Pure C11 implementation of hw_filter_check and
 * hw_filter_bulkcheck MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_filter.h"

#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HW_FILTER_DEFAULT_BASE "https://fracit.al/_holt/api/filter"
#define HW_FILTER_MAX_BODY     (4U * 1024U * 1024U)
#define HW_FILTER_USER_AGENT   "holywisp-mcp-c11/2.0"

// ---- Minimal runtime dlopen(libcurl) ABI -----------------------------------------------------

typedef void flt_curl;
typedef struct flt_curl_slist flt_curl_slist;
typedef size_t (*flt_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	FLT_CURLE_OK = 0,
	FLT_CURLOPT_WRITEDATA = 10001,
	FLT_CURLOPT_URL = 10002,
	FLT_CURLOPT_POSTFIELDS = 10015,
	FLT_CURLOPT_USERAGENT = 10018,
	FLT_CURLOPT_HTTPHEADER = 10023,
	FLT_CURLOPT_POST = 47,
	FLT_CURLOPT_FOLLOWLOCATION = 52,
	FLT_CURLOPT_SSL_VERIFYPEER = 64,
	FLT_CURLOPT_MAXREDIRS = 68,
	FLT_CURLOPT_SSL_VERIFYHOST = 81,
	FLT_CURLOPT_NOSIGNAL = 99,
	FLT_CURLOPT_TIMEOUT_MS = 155,
	FLT_CURLOPT_CONNECTTIMEOUT_MS = 156,
	FLT_CURLOPT_POSTFIELDSIZE = 60,
	FLT_CURLOPT_WRITEFUNCTION = 20011,
	FLT_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct flt_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	flt_curl *(*easy_init)(void);
	void (*easy_cleanup)(flt_curl *c);
	int (*easy_setopt)(flt_curl *c, int opt, ...);
	int (*easy_perform)(flt_curl *c);
	int (*easy_getinfo)(flt_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	flt_curl_slist *(*slist_append)(flt_curl_slist *list, const char *str);
	void (*slist_free_all)(flt_curl_slist *list);
} flt_curl_api;

static flt_curl_api g_flt_curl;
static pthread_once_t g_flt_curl_once = PTHREAD_ONCE_INIT;

static void flt_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_flt_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_flt_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_flt_curl.field, &p_, sizeof(g_flt_curl.field)); \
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
	g_flt_curl.handle = h;
	(void)g_flt_curl.global_init(3L);
	g_flt_curl.loaded = 1;
}

static int flt_curl_ready(void) {
	pthread_once(&g_flt_curl_once, flt_curl_load_once);
	return g_flt_curl.loaded == 1;
}

static size_t flt_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	size_t n = size * nmemb;
	if (n > HW_FILTER_MAX_BODY || hw_buf_avail(b) > HW_FILTER_MAX_BODY - n) return 0;
	if (hw_buf_append(b, ptr, n) != 0) return 0;
	return n;
}

static long flt_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

// ---- Minimal JSON helpers --------------------------------------------------------------------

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

static void buf_json_str(hw_buf *b, const char *s) {
	static const char hex[] = "0123456789abcdef";
	(void)hw_buf_append_u8(b, '"');
	const char *p = s ? s : "";
	const char *start = p;
	for (; *p; p++) {
		unsigned char c = (unsigned char)*p;
		const char *esc = NULL;
		size_t elen = 0;
		char ubuf[7];
		if (c == '"') {
			esc = "\\\"";
			elen = 2;
		} else if (c == '\\') {
			esc = "\\\\";
			elen = 2;
		} else if (c == '\n') {
			esc = "\\n";
			elen = 2;
		} else if (c == '\r') {
			esc = "\\r";
			elen = 2;
		} else if (c == '\t') {
			esc = "\\t";
			elen = 2;
		} else if (c < 0x20) {
			ubuf[0] = '\\';
			ubuf[1] = 'u';
			ubuf[2] = '0';
			ubuf[3] = '0';
			ubuf[4] = hex[c >> 4];
			ubuf[5] = hex[c & 0x0f];
			esc = ubuf;
			elen = 6;
		}
		if (esc) {
			if (p > start) (void)hw_buf_append(b, start, (size_t)(p - start));
			(void)hw_buf_append(b, esc, elen);
			start = p + 1;
		}
	}
	if (p > start) (void)hw_buf_append(b, start, (size_t)(p - start));
	(void)hw_buf_append_u8(b, '"');
}

static const char *j_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *j_find_key(const char *json, const char *key) {
	if (!json || !key) return NULL;
	size_t klen = strlen(key);
	if (klen + 3 > 128) return NULL;
	char needle[128];
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[klen + 1] = '"';
	needle[klen + 2] = '\0';
	size_t n = klen + 2;
	const char *p = json;
	while ((p = strstr(p, needle)) != NULL) {
		const char *after = j_ws(p + n);
		if (*after == ':') return j_ws(after + 1);
		p += n;
	}
	return NULL;
}

static int j_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = j_find_key(json, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		if (*v == '\\' && v[1]) {
			v++;
			if (*v == 'n')
				out[o++] = '\n';
			else if (*v == 'r')
				out[o++] = '\r';
			else if (*v == 't')
				out[o++] = '\t';
			else
				out[o++] = *v;
			v++;
		} else {
			out[o++] = *v++;
		}
	}
	out[o] = '\0';
	return 1;
}

static int j_get_bool(const char *json, const char *key, int def_val) {
	const char *v = j_find_key(json, key);
	if (!v) return def_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return def_val;
}

static long j_get_long(const char *json, const char *key, long def_val) {
	const char *v = j_find_key(json, key);
	if (!v) return def_val;
	if ((*v >= '0' && *v <= '9') || *v == '-') return strtol(v, NULL, 10);
	return def_val;
}

static void trim_inplace(char *s) {
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, len - start + 1);
}

static void strtolower_inplace(char *s) {
	for (; s && *s; s++) *s = (char)tolower((unsigned char)*s);
}

static void resolve_base_url(char *out, size_t cap) {
	const char *env = getenv("HOLYWISP_FILTER_API_BASE");
	const char *base = (env && env[0]) ? env : HW_FILTER_DEFAULT_BASE;
	snprintf(out, cap, "%s", base);
	size_t len = strlen(out);
	while (len > 0 && out[len - 1] == '/') out[--len] = '\0';
}

static int filter_http_post_json(const char *url, const char *body, size_t body_len, long timeout_ms, hw_buf *out,
                                 int *is_error) {
	long t0 = flt_now_ms();
	if (!flt_curl_ready()) {
		buf_puts(out, "{\"ok\":false,\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"status\":0,\"latencyMs\":0,\"error\":\"libcurl unavailable via dlopen\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	flt_curl *c = g_flt_curl.easy_init();
	if (!c) {
		buf_puts(out, "{\"ok\":false,\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"status\":0,\"latencyMs\":0,\"error\":\"curl_easy_init failed\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	hw_buf resp;
	hw_buf_init(&resp);
	flt_curl_slist *hdrs = NULL;
	hdrs = g_flt_curl.slist_append(hdrs, "Accept: application/json");
	hdrs = g_flt_curl.slist_append(hdrs, "Content-Type: application/json");

	g_flt_curl.easy_setopt(c, FLT_CURLOPT_URL, url);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_USERAGENT, HW_FILTER_USER_AGENT);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_HTTPHEADER, hdrs);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_POST, 1L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_POSTFIELDS, body);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_POSTFIELDSIZE, (long)body_len);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_FOLLOWLOCATION, 1L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_MAXREDIRS, 5L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_SSL_VERIFYPEER, 1L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_SSL_VERIFYHOST, 2L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_NOSIGNAL, 1L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_TIMEOUT_MS, timeout_ms);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_CONNECTTIMEOUT_MS, 8000L);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_WRITEFUNCTION, flt_write_cb);
	g_flt_curl.easy_setopt(c, FLT_CURLOPT_WRITEDATA, &resp);

	int rc = g_flt_curl.easy_perform(c);
	long status = 0;
	if (rc == FLT_CURLE_OK) {
		g_flt_curl.easy_getinfo(c, FLT_CURLINFO_RESPONSE_CODE, &status);
	}
	long latency_ms = flt_now_ms() - t0;
	if (latency_ms < 0) latency_ms = 0;

	g_flt_curl.slist_free_all(hdrs);
	g_flt_curl.easy_cleanup(c);

	if (rc != FLT_CURLE_OK) {
		const char *msg = g_flt_curl.easy_strerror(rc);
		buf_puts(out, "{\"ok\":false,\"url\":");
		buf_json_str(out, url);
		buf_printf(out, ",\"status\":0,\"latencyMs\":%ld,\"error\":", latency_ms);
		buf_json_str(out, msg ? msg : "request failed");
		buf_puts(out, "}\n");
		hw_buf_free(&resp);
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	(void)hw_buf_append_u8(&resp, '\0');
	const char *rtext = (const char *)hw_buf_head(&resp);
	while (rtext && isspace((unsigned char)*rtext)) rtext++;
	int looks_json = (rtext && (rtext[0] == '{' || rtext[0] == '['));

	if (status < 200 || status >= 300) {
		char err_msg[256] = "";
		if (!looks_json || !j_get_str(rtext, "error", err_msg, sizeof(err_msg))) {
			snprintf(err_msg, sizeof(err_msg), "HTTP %ld: %.180s", status, rtext ? rtext : "");
		}
		buf_puts(out, "{\"ok\":false,\"url\":");
		buf_json_str(out, url);
		buf_printf(out, ",\"status\":%ld,\"latencyMs\":%ld,\"error\":", status, latency_ms);
		buf_json_str(out, err_msg);
		buf_puts(out, "}\n");
		hw_buf_free(&resp);
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	buf_puts(out, "{\"ok\":true,\"url\":");
	buf_json_str(out, url);
	buf_printf(out, ",\"status\":%ld,\"latencyMs\":%ld,\"data\":", status, latency_ms);
	if (looks_json) {
		buf_puts(out, rtext);
	} else {
		buf_json_str(out, rtext ? rtext : "");
	}
	buf_puts(out, "}\n");
	hw_buf_free(&resp);
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 0;
	return 0;
}

// ---- Tool handlers ---------------------------------------------------------------------------

int hw_ops_filter_check(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	char url_val[2048] = "";
	(void)j_get_str(args_json ? args_json : "{}", "url", url_val, sizeof(url_val));
	trim_inplace(url_val);
	if (!url_val[0]) {
		buf_puts(out, "{\"ok\":false,\"error\":\"`url` is required for filter check.\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	char vendor[128] = "all";
	char format[32] = "json";
	(void)j_get_str(args_json ? args_json : "{}", "vendor", vendor, sizeof(vendor));
	trim_inplace(vendor);
	strtolower_inplace(vendor);
	if (!vendor[0]) snprintf(vendor, sizeof(vendor), "all");
	(void)j_get_str(args_json ? args_json : "{}", "format", format, sizeof(format));
	if (!format[0]) snprintf(format, sizeof(format), "json");

	int nocache = j_get_bool(args_json, "nocache", 0);
	int showms = j_get_bool(args_json, "showms", 1);
	int expanded = j_get_bool(args_json, "expanded", 0);

	char base[512];
	resolve_base_url(base, sizeof(base));
	char endpoint[640];
	snprintf(endpoint, sizeof(endpoint), "%s/check", base);

	hw_buf body;
	hw_buf_init(&body);
	buf_puts(&body, "{\"url\":");
	buf_json_str(&body, url_val);
	buf_puts(&body, ",\"vendor\":");
	buf_json_str(&body, vendor);
	buf_printf(&body,
	           ",\"nocache\":%s,\"showms\":%s,\"expanded\":%s,\"hidden\":false,\"format\":", nocache ? "true" : "false",
	           showms ? "true" : "false", expanded ? "true" : "false");
	buf_json_str(&body, format);
	buf_puts(&body, "}");

	int rc = filter_http_post_json(endpoint, (const char *)hw_buf_head(&body), hw_buf_avail(&body), 20000L, out,
	                               is_error);
	hw_buf_free(&body);
	return rc;
}

int hw_ops_filter_bulkcheck(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	char urls_val[8192] = "";
	(void)j_get_str(args_json ? args_json : "{}", "urls", urls_val, sizeof(urls_val));
	trim_inplace(urls_val);
	if (!urls_val[0]) {
		buf_puts(out, "{\"ok\":false,\"error\":\"`urls` is required for filter bulkcheck.\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	long page = j_get_long(args_json, "page", 1);
	long page_size = j_get_long(args_json, "pageSize", 5);
	if (page < 1) page = 1;
	if (page_size < 1) page_size = 5;
	int nocache = j_get_bool(args_json, "nocache", 0);
	int showms = j_get_bool(args_json, "showms", 1);
	int expanded = j_get_bool(args_json, "expanded", 0);
	char format[32] = "json";
	(void)j_get_str(args_json ? args_json : "{}", "format", format, sizeof(format));
	if (!format[0]) snprintf(format, sizeof(format), "json");

	char base[512];
	resolve_base_url(base, sizeof(base));
	char endpoint[640];
	snprintf(endpoint, sizeof(endpoint), "%s/bulkcheck", base);

	hw_buf body;
	hw_buf_init(&body);
	buf_puts(&body, "{\"urls\":");
	buf_json_str(&body, urls_val);
	buf_printf(&body, ",\"page\":%ld,\"pageSize\":%ld,\"nocache\":%s,\"showms\":%s,\"expanded\":%s,\"format\":", page,
	           page_size, nocache ? "true" : "false", showms ? "true" : "false", expanded ? "true" : "false");
	buf_json_str(&body, format);
	buf_puts(&body, ",\"messageId\":\"0\"}");

	int rc = filter_http_post_json(endpoint, (const char *)hw_buf_head(&body), hw_buf_avail(&body), 30000L, out,
	                               is_error);
	hw_buf_free(&body);
	return rc;
}

// ---- Registration contract -------------------------------------------------------------------

static const char *const HW_OPS_FILTER_SCHEMAS[] = {
    "{\"name\":\"hw_filter_check\",\"description\":\"Check a URL against one or all 43 web filter vendors via Holt's public REST API (https://fracit.al/_holt/api/filter/check). For full Discord API v10 and Holt admin/extension control, use holt-mcp.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\",\"description\":\"Domain or URL to check (e.g. example.org).\"},\"vendor\":{\"type\":\"string\",\"description\":\"Vendor slug or 'all' (default 'all').\"},\"nocache\":{\"type\":\"boolean\",\"description\":\"Bypass L1/L2 caches (default false).\"},\"showms\":{\"type\":\"boolean\",\"description\":\"Include elapsedMs per vendor (default true).\"},\"expanded\":{\"type\":\"boolean\",\"description\":\"Include source and roleWeight per vendor (default false).\"},\"format\":{\"type\":\"string\",\"description\":\"Output format: 'json' or 'discord' (default 'json').\"}},\"required\":[\"url\"]}}",
    "{\"name\":\"hw_filter_bulkcheck\",\"description\":\"Check multiple comma/newline-separated URLs against Holt's 43 web filter vendors with pagination (https://fracit.al/_holt/api/filter/bulkcheck). For full Discord API v10 and Holt admin control, use holt-mcp.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"urls\":{\"type\":\"string\",\"description\":\"Comma, space, or newline-separated URLs.\"},\"page\":{\"type\":\"integer\",\"description\":\"1-based page number (default 1).\"},\"pageSize\":{\"type\":\"integer\",\"description\":\"URLs per page (default 5).\"},\"nocache\":{\"type\":\"boolean\",\"description\":\"Bypass L1/L2 caches (default false).\"},\"showms\":{\"type\":\"boolean\",\"description\":\"Include elapsedMs per vendor (default true).\"},\"expanded\":{\"type\":\"boolean\",\"description\":\"Include source and roleWeight per vendor (default false).\"},\"format\":{\"type\":\"string\",\"description\":\"Output format: 'json' or 'discord' (default 'json').\"}},\"required\":[\"urls\"]}}",
};

const char *const *hw_ops_filter_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_FILTER_SCHEMAS) / sizeof(HW_OPS_FILTER_SCHEMAS[0]);
	return HW_OPS_FILTER_SCHEMAS;
}

int hw_ops_filter_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_FILTER_SCHEMAS) / sizeof(HW_OPS_FILTER_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_FILTER_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_filter_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_filter_check") == 0) return hw_ops_filter_check(args_json, out, is_error);
	if (strcmp(tool_name, "hw_filter_bulkcheck") == 0) return hw_ops_filter_bulkcheck(args_json, out, is_error);
	return -2;
}
