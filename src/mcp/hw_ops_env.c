/*
 * src/mcp/hw_ops_env.c - Pure C11 MCP tool family for holyWisp development environments.
 *
 * Implements the 8 hw_env_* tools backed by include/holywisp/env.h and runtime
 * dlopen(libcurl) for remote Windows/macOS vibeOS HTTP session routing.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_env.h"

#include "holywisp/buf.h"
#include "holywisp/env.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define HW_ENV_VIBEOS_TOKEN_MIN 16U
#define HW_ENV_MAX_BODY         (4U * 1024U * 1024U)
#define HW_ENV_HTTP_TIMEOUT_MS  10000L
#define HW_ENV_USER_AGENT       "holywisp-env-mcp/1.0"

// ---- Minimal runtime dlopen(libcurl) ABI -----------------------------------------------------

typedef void env_curl;
typedef struct env_curl_slist env_curl_slist;
typedef size_t (*env_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	ENV_CURLE_OK = 0,
	ENV_CURLOPT_WRITEDATA = 10001,
	ENV_CURLOPT_URL = 10002,
	ENV_CURLOPT_POSTFIELDS = 10015,
	ENV_CURLOPT_USERAGENT = 10018,
	ENV_CURLOPT_HTTPHEADER = 10023,
	ENV_CURLOPT_POST = 47,
	ENV_CURLOPT_FOLLOWLOCATION = 52,
	ENV_CURLOPT_POSTFIELDSIZE = 60,
	ENV_CURLOPT_SSL_VERIFYPEER = 64,
	ENV_CURLOPT_SSL_VERIFYHOST = 81,
	ENV_CURLOPT_NOSIGNAL = 99,
	ENV_CURLOPT_TIMEOUT_MS = 155,
	ENV_CURLOPT_CONNECTTIMEOUT_MS = 156,
	ENV_CURLOPT_WRITEFUNCTION = 20011,
	ENV_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct env_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	env_curl *(*easy_init)(void);
	void (*easy_cleanup)(env_curl *c);
	int (*easy_setopt)(env_curl *c, int opt, ...);
	int (*easy_perform)(env_curl *c);
	int (*easy_getinfo)(env_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	env_curl_slist *(*slist_append)(env_curl_slist *list, const char *str);
	void (*slist_free_all)(env_curl_slist *list);
} env_curl_api;

static env_curl_api g_env_curl;
static pthread_once_t g_env_curl_once = PTHREAD_ONCE_INIT;

static void env_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_env_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_env_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_env_curl.field, &p_, sizeof(g_env_curl.field)); \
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
	g_env_curl.handle = h;
	(void)g_env_curl.global_init(3L);
	g_env_curl.loaded = 1;
}

static int env_curl_ready(void) {
	pthread_once(&g_env_curl_once, env_curl_load_once);
	return g_env_curl.loaded == 1;
}

static size_t env_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	size_t n = size * nmemb;
	if (n > HW_ENV_MAX_BODY || hw_buf_avail(b) > HW_ENV_MAX_BODY - n) return 0;
	if (hw_buf_append(b, ptr, n) != 0) return 0;
	return n;
}

static void env_secure_zero(void *ptr, size_t len) {
	volatile unsigned char *p = (volatile unsigned char *)ptr;
	while (len--) *p++ = 0;
}

// ---- Buffer and JSON helpers -----------------------------------------------------------------

static void buf_puts(hw_buf *b, const char *s) {
	if (s) (void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
		(void)hw_buf_append(b, tmp, len);
	}
}

static void buf_nul_terminate_view(hw_buf *b) {
	if (!b) return;
	if (hw_buf_reserve(b, 1) == 0) {
		uint8_t *t = hw_buf_tail(b);
		if (t) *t = '\0';
	}
}

static void buf_json_str_len(hw_buf *b, const char *s, size_t len) {
	static const char hex[] = "0123456789abcdef";
	(void)hw_buf_append_u8(b, '"');
	size_t start = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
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
			if (i > start) (void)hw_buf_append(b, s + start, i - start);
			(void)hw_buf_append(b, esc, elen);
			start = i + 1;
		}
	}
	if (len > start) (void)hw_buf_append(b, s + start, len - start);
	(void)hw_buf_append_u8(b, '"');
}

static void buf_json_str(hw_buf *b, const char *s) {
	if (!s) s = "";
	buf_json_str_len(b, s, strlen(s));
}

static const char *j_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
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
		char open = *p, close = (*p == '{') ? '}' : ']';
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

static const int8_t ENV_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int j_unescape_str_buf(const char *v, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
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
			else if (*v == 'b')
				out[o++] = '\b';
			else if (*v == 'f')
				out[o++] = '\f';
			else if (*v == 'u') {
				int h0 = ENV_HEX_VAL[(unsigned char)v[1]];
				int h1 = h0 >= 0 ? ENV_HEX_VAL[(unsigned char)v[2]] : -1;
				int h2 = h1 >= 0 ? ENV_HEX_VAL[(unsigned char)v[3]] : -1;
				int h3 = h2 >= 0 ? ENV_HEX_VAL[(unsigned char)v[4]] : -1;
				if ((h0 | h1 | h2 | h3) >= 0) {
					unsigned int cp = ((unsigned)h0 << 12) | ((unsigned)h1 << 8) | ((unsigned)h2 << 4) | (unsigned)h3;
					out[o++] = (cp < 0x80u) ? (char)cp : '?';
					v += 4;
				} else {
					out[o++] = *v;
				}
			} else
				out[o++] = *v;
			v++;
		} else {
			const char *run = v;
			while (*v && *v != '"' && *v != '\\') v++;
			size_t avail = cap - 1 - o;
			size_t take = (size_t)(v - run);
			if (take > avail) take = avail;
			memcpy(out + o, run, take);
			o += take;
		}
	}
	out[o] = '\0';
	return 1;
}

static int j_get_str_obj(const char *obj, const char *key, char *out, size_t cap) {
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') {
		if (out && cap > 0) out[0] = '\0';
		return 0;
	}
	return j_unescape_str_buf(v, out, cap);
}

static int j_get_bool_obj(const char *obj, const char *key, int default_val) {
	const char *v = j_find_key_obj(obj, key);
	if (!v) return default_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return default_val;
}

static int j_get_int_obj(const char *obj, const char *key, int default_val) {
	const char *v = j_find_key_obj(obj, key);
	if (!v) return default_val;
	v = j_ws(v);
	if (*v != '-' && !isdigit((unsigned char)*v)) return default_val;
	char *end = NULL;
	long val = strtol(v, &end, 10);
	if (end == v) return default_val;
	return (int)val;
}

static void url_encode_component(const char *src, char *dst, size_t cap) {
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const char *p = src ? src : ""; *p && o + 4 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[(c >> 4) & 0xFU];
			dst[o++] = hex[c & 0xFU];
		}
	}
	if (cap > 0) dst[o] = '\0';
}

static int env_write_error(hw_buf *out, int *is_error, const char *msg) {
	hw_buf_clear(out);
	buf_puts(out, "{\"ok\":false,\"error\":");
	buf_json_str(out, msg ? msg : "unknown error");
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 1;
	return -1;
}

// ---- vibeOS HTTP session helper (runtime dlopen libcurl) -------------------------------------

static int env_vibeos_config(const char *args_json, int require_token, char *base_out, size_t base_cap, char *tok_out,
                             size_t tok_cap, char *err_out, size_t err_cap) {
	char arg_base[512] = "";
	(void)j_get_str_obj(args_json, "baseUrl", arg_base, sizeof(arg_base));
	const char *sess_base = getenv("HOLYWISP_VIBE_SESS_URL");
	const char *env_base = getenv("HOLYWISP_VIBEOS_URL");
	const char *chosen = arg_base[0] ? arg_base
	                                 : ((sess_base && sess_base[0])
	                                        ? sess_base
	                                        : ((env_base && env_base[0]) ? env_base : HW_ENV_DEFAULT_VIBE_SESS_URL));
	snprintf(base_out, base_cap, "%s", chosen);
	size_t blen = strlen(base_out);
	while (blen > 0 && base_out[blen - 1] == '/') base_out[--blen] = '\0';

	if (strncmp(base_out, "http://", 7) != 0 && strncmp(base_out, "https://", 8) != 0) {
		snprintf(err_out, err_cap, "Invalid vibeOS URL (must start with http:// or https://).");
		return -1;
	}

	const char *env_tok = getenv("HOLYWISP_VIBEOS_TOKEN");
	snprintf(tok_out, tok_cap, "%s", env_tok ? env_tok : "");
	if (require_token && strlen(tok_out) < HW_ENV_VIBEOS_TOKEN_MIN) {
		env_secure_zero(tok_out, tok_cap);
		snprintf(err_out, err_cap, "HOLYWISP_VIBEOS_TOKEN is unset or shorter than 16 characters (fail-closed).");
		return -1;
	}
	return 0;
}

static int env_http_post_json(const char *url, const char *body, const char *bearer_token, const char *route_label,
                              hw_buf *resp_out, char *err_out, size_t err_cap) {
	if (!env_curl_ready()) {
		snprintf(err_out, err_cap, "libcurl unavailable via dlopen");
		return -1;
	}
	env_curl *c = g_env_curl.easy_init();
	if (!c) {
		snprintf(err_out, err_cap, "curl_easy_init failed");
		return -1;
	}

	char auth_hdr[600];
	memset(auth_hdr, 0, sizeof(auth_hdr));
	env_curl_slist *hdrs = NULL;
	if (bearer_token && bearer_token[0]) {
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", bearer_token);
		hdrs = g_env_curl.slist_append(hdrs, auth_hdr);
	}
	hdrs = g_env_curl.slist_append(hdrs, "Accept: application/json");
	hdrs = g_env_curl.slist_append(hdrs, "Content-Type: application/json");

	hw_buf raw;
	hw_buf_init(&raw);
	const char *pbody = body ? body : "{}";

	g_env_curl.easy_setopt(c, ENV_CURLOPT_URL, url);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_USERAGENT, HW_ENV_USER_AGENT);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_HTTPHEADER, hdrs);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_FOLLOWLOCATION, 0L);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_SSL_VERIFYPEER, 1L);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_SSL_VERIFYHOST, 2L);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_NOSIGNAL, 1L);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_TIMEOUT_MS, HW_ENV_HTTP_TIMEOUT_MS);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_CONNECTTIMEOUT_MS, HW_ENV_HTTP_TIMEOUT_MS);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_WRITEFUNCTION, env_write_cb);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_WRITEDATA, &raw);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_POST, 1L);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_POSTFIELDS, pbody);
	g_env_curl.easy_setopt(c, ENV_CURLOPT_POSTFIELDSIZE, (long)strlen(pbody));

	int rc = g_env_curl.easy_perform(c);
	long status = 0;
	if (rc == ENV_CURLE_OK) {
		g_env_curl.easy_getinfo(c, ENV_CURLINFO_RESPONSE_CODE, &status);
	}
	env_secure_zero(auth_hdr, sizeof(auth_hdr));
	g_env_curl.slist_free_all(hdrs);
	g_env_curl.easy_cleanup(c);

	if (rc != ENV_CURLE_OK) {
		const char *msg = g_env_curl.easy_strerror(rc);
		snprintf(err_out, err_cap, "vibeOS request failed: %s", msg ? msg : "transport error");
		hw_buf_free(&raw);
		return -1;
	}

	buf_nul_terminate_view(&raw);
	const char *rtext = raw.data ? (const char *)hw_buf_head(&raw) : "";
	if (status < 200 || status >= 300) {
		snprintf(err_out, err_cap, "HTTP %ld from %s: %.240s", status, route_label ? route_label : url, rtext);
		hw_buf_free(&raw);
		return -1;
	}

	const char *trimmed = j_ws(rtext);
	if (trimmed && (*trimmed == '{' || *trimmed == '[')) {
		buf_puts(resp_out, trimmed);
	} else {
		buf_puts(resp_out, "{\"ok\":true,\"raw\":");
		buf_json_str(resp_out, rtext);
		buf_puts(resp_out, "}");
	}
	buf_nul_terminate_view(resp_out);
	hw_buf_free(&raw);
	return 0;
}

static void append_capacity_json(hw_buf *out, const hw_env_capacity_decision *cap) {
	buf_puts(out, "{\"target_host\":");
	buf_json_str(out, cap->target_host);
	buf_puts(out, ",\"bench_state\":");
	buf_json_str(out, hw_ci_bench_state_name(cap->bench_state));
	buf_printf(out, ",\"bench_load1\":%.2f,\"bench_mem_avail_gib\":%.2f,\"bench_disk_free_gib\":%.2f", cap->bench_load1,
	           cap->bench_mem_avail_gib, cap->bench_disk_free_gib);
	buf_printf(out, ",\"devbox_saturated\":%s,\"deferred\":%s,\"reason\":", cap->devbox_saturated ? "true" : "false",
	           cap->deferred ? "true" : "false");
	buf_json_str(out, cap->reason);
	buf_puts(out, "}");
}

// ---- Tool handlers ---------------------------------------------------------------------------

static int tool_hw_env_create(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char owner[HW_ENV_USER_MAX] = "";
	char device[HW_ENV_DEVICE_MAX] = "";
	char os_str[HW_ENV_OS_MAX] = "";
	char arch[HW_ENV_ARCH_MAX] = "";
	char preset[64] = "";
	char rootfs_dir[HW_ENV_PATH_MAX] = "";
	char repo[HW_ENV_REPO_MAX] = "";
	char repo_path[HW_ENV_PATH_MAX] = "";
	char toolchain[HW_ENV_TOOLCHAIN_MAX] = "";

	(void)j_get_str_obj(args, "id", id, sizeof(id));
	(void)j_get_str_obj(args, "owner", owner, sizeof(owner));
	(void)j_get_str_obj(args, "device", device, sizeof(device));
	(void)j_get_str_obj(args, "os", os_str, sizeof(os_str));
	(void)j_get_str_obj(args, "arch", arch, sizeof(arch));
	(void)j_get_str_obj(args, "preset", preset, sizeof(preset));
	(void)j_get_str_obj(args, "rootfsDir", rootfs_dir, sizeof(rootfs_dir));
	(void)j_get_str_obj(args, "repo", repo, sizeof(repo));
	(void)j_get_str_obj(args, "repoPath", repo_path, sizeof(repo_path));
	(void)j_get_str_obj(args, "toolchain", toolchain, sizeof(toolchain));
	int isolated_net = j_get_bool_obj(args, "isolatedNet", 0);
	int remote = j_get_bool_obj(args, "remote", 0);

	hw_env_os os_kind = HW_ENV_OS_LINUX;
	if (os_str[0] && hw_env_parse_os(os_str, &os_kind) != 0) {
		return env_write_error(out, is_error, "Invalid os (expected 'linux', 'windows', or 'macos').");
	}

	char base[512] = "";
	char token[512] = "";
	char err[512] = "";
	int do_remote = remote && (os_kind == HW_ENV_OS_WINDOWS || os_kind == HW_ENV_OS_MACOS);
	if (do_remote) {
		if (env_vibeos_config(args, 1, base, sizeof(base), token, sizeof(token), err, sizeof(err)) != 0) {
			env_secure_zero(token, sizeof(token));
			return env_write_error(out, is_error, err);
		}
	}

	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = id[0] ? id : NULL;
	req.owner = owner[0] ? owner : NULL;
	req.device = device[0] ? device : NULL;
	req.os = os_str[0] ? os_str : NULL;
	req.arch = arch[0] ? arch : NULL;
	req.preset = preset[0] ? preset : NULL;
	req.rootfs_dir = rootfs_dir[0] ? rootfs_dir : NULL;
	req.repo = repo[0] ? repo : NULL;
	req.repo_path = repo_path[0] ? repo_path : NULL;
	req.toolchain = toolchain[0] ? toolchain : NULL;
	req.isolated_net = isolated_net;

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_create(&req, &rec, err, sizeof(err)) != 0) {
		env_secure_zero(token, sizeof(token));
		return env_write_error(out, is_error, err);
	}

	if (hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)) != 0) {
		env_secure_zero(token, sizeof(token));
		(void)hw_env_registry_delete(rec.id, NULL, 0);
		return env_write_error(out, is_error, err);
	}

	char sshd_cfg[HW_ENV_PATH_MAX + HW_ENV_ID_MAX + 32] = "";
	if (hw_env_ssh_write_config(&rec, sshd_cfg, sizeof(sshd_cfg), err, sizeof(err)) != 0) {
		env_secure_zero(token, sizeof(token));
		(void)hw_env_registry_delete(rec.id, NULL, 0);
		return env_write_error(out, is_error, err);
	}

	hw_buf remote_resp;
	hw_buf_init(&remote_resp);
	if (do_remote) {
		hw_buf body;
		hw_buf_init(&body);
		buf_puts(&body, "{\"id\":");
		buf_json_str(&body, rec.id);
		buf_puts(&body, ",\"os\":");
		buf_json_str(&body, rec.os);
		buf_puts(&body, ",\"arch\":");
		buf_json_str(&body, rec.arch);
		buf_puts(&body, ",\"preset\":");
		buf_json_str(&body, rec.preset);
		buf_puts(&body, ",\"owner\":");
		buf_json_str(&body, rec.owner);
		buf_puts(&body, ",\"device\":");
		buf_json_str(&body, rec.device);
		buf_puts(&body, "}");
		buf_nul_terminate_view(&body);

		char url[768];
		snprintf(url, sizeof(url), "%s/v1/sessions", base);
		int rc = env_http_post_json(url, body.data ? (const char *)hw_buf_head(&body) : "{}", token, "/v1/sessions",
		                            &remote_resp, err, sizeof(err));
		env_secure_zero(token, sizeof(token));
		hw_buf_free(&body);
		if (rc != 0) {
			hw_buf_free(&remote_resp);
			(void)hw_env_registry_delete(rec.id, NULL, 0);
			return env_write_error(out, is_error, err);
		}

		const char *rtext = remote_resp.data ? (const char *)hw_buf_head(&remote_resp) : "";
		char rsid[sizeof(rec.remote_session_id)] = "";
		if (!j_get_str_obj(rtext, "sessionId", rsid, sizeof(rsid)) || !rsid[0]) {
			(void)j_get_str_obj(rtext, "id", rsid, sizeof(rsid));
		}
		if (rsid[0]) {
			snprintf(rec.remote_session_id, sizeof(rec.remote_session_id), "%s", rsid);
			rec.updated_at = (int64_t)time(NULL);
			(void)hw_env_registry_save(&rec, err, sizeof(err));
		}
	} else {
		env_secure_zero(token, sizeof(token));
	}

	buf_puts(out, "{\"ok\":true,\"env\":");
	hw_env_record_to_json(&rec, out);
	buf_puts(out, ",\"sshdConfigPath\":");
	buf_json_str(out, sshd_cfg);
	if (do_remote && hw_buf_avail(&remote_resp) > 0) {
		buf_puts(out, ",\"remoteSession\":");
		buf_puts(out, (const char *)hw_buf_head(&remote_resp));
	}
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	hw_buf_free(&remote_resp);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_list(const char *args, hw_buf *out, int *is_error) {
	(void)args;
	hw_env_record *recs = calloc(HW_ENV_MAX_RECORDS, sizeof(*recs));
	if (!recs) return env_write_error(out, is_error, "out of memory");

	size_t count = 0;
	int rc = hw_env_registry_list(recs, HW_ENV_MAX_RECORDS, &count);
	if (rc != 0) {
		free(recs);
		return env_write_error(out, is_error, "failed to list environments");
	}

	buf_printf(out, "{\"ok\":true,\"count\":%zu,\"envs\":[", count);
	for (size_t i = 0; i < count; i++) {
		if (i > 0) buf_puts(out, ",");
		hw_env_record_to_json(&recs[i], out);
	}
	buf_puts(out, "]}");
	buf_nul_terminate_view(out);
	free(recs);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_exec(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char cmd[4096] = "";
	char work_kind_str[32] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}
	if (!j_get_str_obj(args, "cmd", cmd, sizeof(cmd)) || !cmd[0]) {
		if (!j_get_str_obj(args, "command", cmd, sizeof(cmd)) || !cmd[0]) {
			return env_write_error(out, is_error, "Missing required 'cmd'.");
		}
	}
	(void)j_get_str_obj(args, "workKind", work_kind_str, sizeof(work_kind_str));
	int timeout_ms = j_get_int_obj(args, "timeoutMs", 30000);
	if (timeout_ms <= 0) timeout_ms = 30000;

	hw_env_work_kind work_kind = HW_ENV_WORK_INTERACTIVE;
	const char *work_kind_label = "interactive";
	if (work_kind_str[0]) {
		if (strcasecmp(work_kind_str, "interactive") == 0) {
			work_kind = HW_ENV_WORK_INTERACTIVE;
			work_kind_label = "interactive";
		} else if (strcasecmp(work_kind_str, "compile") == 0) {
			work_kind = HW_ENV_WORK_COMPILE;
			work_kind_label = "compile";
		} else if (strcasecmp(work_kind_str, "test") == 0) {
			work_kind = HW_ENV_WORK_TEST;
			work_kind_label = "test";
		} else {
			return env_write_error(out, is_error, "Invalid workKind (expected 'interactive', 'compile', or 'test').");
		}
	}

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	hw_env_capacity_decision cap;
	memset(&cap, 0, sizeof(cap));
	hw_env_capacity_route(work_kind, 0, &cap);

	hw_env_os os_kind = HW_ENV_OS_LINUX;
	if (hw_env_parse_os(rec.os, &os_kind) != 0) {
		return env_write_error(out, is_error, "Unsupported environment OS.");
	}

	if (os_kind == HW_ENV_OS_WINDOWS || os_kind == HW_ENV_OS_MACOS) {
		char base[512] = "";
		char token[512] = "";
		if (env_vibeos_config(args, 1, base, sizeof(base), token, sizeof(token), err, sizeof(err)) != 0) {
			env_secure_zero(token, sizeof(token));
			return env_write_error(out, is_error, err);
		}

		const char *sid = rec.remote_session_id[0] ? rec.remote_session_id : rec.id;
		char enc_sid[384] = "";
		url_encode_component(sid, enc_sid, sizeof(enc_sid));

		char route[512];
		char url[1088];
		snprintf(route, sizeof(route), "/v1/sessions/%s/action", enc_sid);
		snprintf(url, sizeof(url), "%s%s", base, route);

		hw_buf body;
		hw_buf_init(&body);
		buf_puts(&body, "{\"action\":\"exec\",\"cmd\":");
		buf_json_str(&body, cmd);
		buf_puts(&body, ",\"workKind\":");
		buf_json_str(&body, work_kind_label);
		buf_printf(&body, ",\"timeoutMs\":%d}", timeout_ms);
		buf_nul_terminate_view(&body);

		hw_buf resp;
		hw_buf_init(&resp);
		int rc = env_http_post_json(url, body.data ? (const char *)hw_buf_head(&body) : "{}", token, route, &resp, err,
		                            sizeof(err));
		env_secure_zero(token, sizeof(token));
		hw_buf_free(&body);
		if (rc != 0) {
			hw_buf_free(&resp);
			return env_write_error(out, is_error, err);
		}

		buf_puts(out, "{\"ok\":true,\"id\":");
		buf_json_str(out, rec.id);
		buf_puts(out, ",\"os\":");
		buf_json_str(out, rec.os);
		buf_puts(out, ",\"workKind\":");
		buf_json_str(out, work_kind_label);
		buf_puts(out, ",\"capacity\":");
		append_capacity_json(out, &cap);
		buf_puts(out, ",\"remoteResult\":");
		buf_puts(out, resp.data ? (const char *)hw_buf_head(&resp) : "{}");
		buf_puts(out, "}");
		buf_nul_terminate_view(out);
		hw_buf_free(&resp);
		if (is_error) *is_error = 0;
		return 0;
	}

	hw_buf cmd_out;
	hw_buf_init(&cmd_out);
	hw_env_exec_result res;
	memset(&res, 0, sizeof(res));
	if (hw_env_sandbox_exec(&rec, cmd, timeout_ms, &cmd_out, &res, err, sizeof(err)) != 0) {
		hw_buf_free(&cmd_out);
		return env_write_error(out, is_error, err);
	}
	if ((work_kind == HW_ENV_WORK_COMPILE || work_kind == HW_ENV_WORK_TEST) && res.exit_code != 0) {
		hw_env_firehose_emit_failure(&rec, work_kind_label, res.exit_code, "hw_env_exec failed");
	}
	buf_nul_terminate_view(&cmd_out);

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, rec.id);
	buf_puts(out, ",\"os\":");
	buf_json_str(out, rec.os);
	buf_puts(out, ",\"workKind\":");
	buf_json_str(out, work_kind_label);
	buf_printf(out, ",\"exitCode\":%d,\"runnerHost\":", res.exit_code);
	buf_json_str(out, res.runner_host);
	buf_puts(out, ",\"routeReason\":");
	buf_json_str(out, res.route_reason);
	buf_printf(out, ",\"durationMs\":%ld,\"truncated\":%s,\"output\":", res.duration_ms,
	           res.truncated ? "true" : "false");
	buf_json_str_len(out, cmd_out.data ? (const char *)hw_buf_head(&cmd_out) : "", hw_buf_avail(&cmd_out));
	buf_puts(out, ",\"capacity\":");
	append_capacity_json(out, &cap);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	hw_buf_free(&cmd_out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_ssh(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char remote_cmd[512] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}
	(void)j_get_str_obj(args, "remoteCmd", remote_cmd, sizeof(remote_cmd));

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	char local_cmd[1024] = "";
	char jump_cmd[1024] = "";
	const char *rcmd = remote_cmd[0] ? remote_cmd : NULL;
	if (hw_env_ssh_format_cmd(&rec, 0, rcmd, local_cmd, sizeof(local_cmd)) != 0 ||
	    hw_env_ssh_format_cmd(&rec, 1, rcmd, jump_cmd, sizeof(jump_cmd)) != 0) {
		return env_write_error(out, is_error, "Failed to format SSH command.");
	}

	char sshd_cfg[HW_ENV_PATH_MAX + HW_ENV_ID_MAX + 32] = "";
	if (hw_env_ssh_write_config(&rec, sshd_cfg, sizeof(sshd_cfg), err, sizeof(err)) != 0) {
		char sdir[HW_ENV_PATH_MAX] = "";
		hw_env_state_dir(sdir, sizeof(sdir));
		snprintf(sshd_cfg, sizeof(sshd_cfg), "%s/%s/sshd_config", sdir, rec.id);
	}

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, rec.id);
	buf_puts(out, ",\"localCmd\":");
	buf_json_str(out, local_cmd);
	buf_puts(out, ",\"jumpCmd\":");
	buf_json_str(out, jump_cmd);
	buf_puts(out, ",\"privateIp\":");
	buf_json_str(out, rec.private_ip);
	buf_printf(out, ",\"sshPort\":%u,\"sshdConfigPath\":", (unsigned)rec.ssh_port);
	buf_json_str(out, sshd_cfg);
	buf_puts(out, ",\"owner\":");
	buf_json_str(out, rec.owner);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_start_dev(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char cmd[1024] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}
	(void)j_get_str_obj(args, "cmd", cmd, sizeof(cmd));
	int dry_run = j_get_bool_obj(args, "dryRun", 0);

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	char state_dir[HW_ENV_PATH_MAX] = "";
	hw_env_state_dir(state_dir, sizeof(state_dir));
	char log_path[HW_ENV_PATH_MAX + 128];
	snprintf(log_path, sizeof(log_path), "%s/%s/dev.log", state_dir, rec.id);

	if (!cmd[0]) {
		snprintf(cmd, sizeof(cmd), "python3 -m http.server %u --bind %s", (unsigned)rec.dev_port, rec.private_ip);
	}

	int pid = 0;
	if (!dry_run) {
		int logfd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0600);
		if (logfd < 0) {
			snprintf(err, sizeof(err), "Failed to open dev server log: %s", strerror(errno));
			return env_write_error(out, is_error, err);
		}

		pid_t child = fork();
		if (child < 0) {
			close(logfd);
			snprintf(err, sizeof(err), "fork failed: %s", strerror(errno));
			return env_write_error(out, is_error, err);
		}
		if (child == 0) {
			(void)setsid();
			int devnull = open("/dev/null", O_RDONLY);
			if (devnull >= 0) {
				(void)dup2(devnull, STDIN_FILENO);
				if (devnull > 2) close(devnull);
			}
			(void)dup2(logfd, STDOUT_FILENO);
			(void)dup2(logfd, STDERR_FILENO);
			if (logfd > 2) close(logfd);
			char port_s[16];
			snprintf(port_s, sizeof(port_s), "%u", (unsigned)rec.dev_port);
			setenv("HOST", rec.private_ip, 1);
			setenv("PORT", port_s, 1);
			execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
			_exit(127);
		}
		close(logfd);
		pid = (int)child;
		rec.dev_pid = pid;
		snprintf(rec.state, sizeof(rec.state), "running");
		rec.updated_at = (int64_t)time(NULL);
		(void)hw_env_registry_save(&rec, err, sizeof(err));
	}

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, rec.id);
	buf_printf(out, ",\"dryRun\":%s,\"intUrl\":", dry_run ? "true" : "false");
	buf_json_str(out, rec.int_url);
	buf_puts(out, ",\"vibeosUrl\":");
	buf_json_str(out, rec.vibeos_url);
	buf_puts(out, ",\"privateIp\":");
	buf_json_str(out, rec.private_ip);
	buf_printf(out, ",\"devPort\":%u,\"pid\":%d,\"logPath\":", (unsigned)rec.dev_port, pid);
	buf_json_str(out, log_path);
	buf_puts(out, ",\"cmd\":");
	buf_json_str(out, cmd);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_url(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, rec.id);
	buf_puts(out, ",\"intUrl\":");
	buf_json_str(out, rec.int_url);
	buf_puts(out, ",\"vibeosUrl\":");
	buf_json_str(out, rec.vibeos_url);
	buf_puts(out, ",\"privateIp\":");
	buf_json_str(out, rec.private_ip);
	buf_printf(out, ",\"sshPort\":%u,\"devPort\":%u,\"owner\":", (unsigned)rec.ssh_port, (unsigned)rec.dev_port);
	buf_json_str(out, rec.owner);
	buf_puts(out, ",\"device\":");
	buf_json_str(out, rec.device);
	buf_puts(out, ",\"os\":");
	buf_json_str(out, rec.os);
	buf_puts(out, ",\"arch\":");
	buf_json_str(out, rec.arch);
	buf_puts(out, ",\"repo\":");
	buf_json_str(out, rec.repo);
	buf_puts(out, ",\"repoPath\":");
	buf_json_str(out, rec.repo_path);
	buf_puts(out, ",\"toolchain\":");
	buf_json_str(out, rec.toolchain);
	buf_puts(out, ",\"vibeSessUrl\":");
	buf_json_str(out, rec.vibe_sess_url);
	buf_puts(out, ",\"agyHostUrl\":");
	buf_json_str(out, rec.agy_host_url);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_destroy(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	if (rec.dev_pid > 1) {
		(void)kill(-(pid_t)rec.dev_pid, SIGTERM);
	}
	char uerr[256] = "";
	(void)hw_env_overlay_unmount(&rec, uerr, sizeof(uerr));

	if (hw_env_registry_delete(id, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, id);
	buf_puts(out, ",\"destroyed\":true}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_hw_env_snapshot(const char *args, hw_buf *out, int *is_error) {
	char id[HW_ENV_ID_MAX] = "";
	char action[32] = "create";
	char name[HW_ENV_MAX_SNAPSHOT] = "";
	char err[512] = "";

	if (!j_get_str_obj(args, "id", id, sizeof(id)) || !id[0]) {
		return env_write_error(out, is_error, "Missing required 'id'.");
	}
	if (j_get_str_obj(args, "action", action, sizeof(action)) && !action[0]) {
		snprintf(action, sizeof(action), "create");
	}
	(void)j_get_str_obj(args, "name", name, sizeof(name));

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		return env_write_error(out, is_error, err);
	}

	char snap_path[HW_ENV_PATH_MAX + HW_ENV_MAX_SNAPSHOT + 32] = "";
	uint64_t bytes = 0;

	if (strcasecmp(action, "create") == 0) {
		if (!name[0]) {
			snprintf(name, sizeof(name), "snap-%lld", (long long)time(NULL));
		}
		if (hw_env_overlay_snapshot_create(&rec, name, snap_path, sizeof(snap_path), &bytes, err, sizeof(err)) != 0) {
			return env_write_error(out, is_error, err);
		}
	} else if (strcasecmp(action, "restore") == 0) {
		if (!name[0]) {
			return env_write_error(out, is_error, "Missing required 'name' for snapshot restore.");
		}
		if (hw_env_overlay_snapshot_restore(&rec, name, err, sizeof(err)) != 0) {
			return env_write_error(out, is_error, err);
		}
		snprintf(snap_path, sizeof(snap_path), "%s/%s.tar.zst", rec.snapshots_dir, name);
		struct stat st;
		if (stat(snap_path, &st) == 0 && st.st_size > 0) {
			bytes = (uint64_t)st.st_size;
		}
	} else {
		return env_write_error(out, is_error, "Invalid action (expected 'create' or 'restore').");
	}

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, rec.id);
	buf_puts(out, ",\"action\":");
	buf_json_str(out, strcasecmp(action, "restore") == 0 ? "restore" : "create");
	buf_puts(out, ",\"name\":");
	buf_json_str(out, name);
	buf_puts(out, ",\"snapshotPath\":");
	buf_json_str(out, snap_path);
	buf_printf(out, ",\"bytes\":%llu}", (unsigned long long)bytes);
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

// ---- Registration contract -------------------------------------------------------------------

static const char *const HW_OPS_ENV_SCHEMAS[] = {
    "{\"name\":\"hw_env_create\",\"description\":\"Create a persistent holyWisp development environment (Linux bwrap+overlayfs or Windows/macOS vibeOS session), prepare overlay directories, and generate per-env sshd_config.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Optional environment ID; generated if omitted.\"},\"owner\":{\"type\":\"string\",\"description\":\"Owner username (default: vida).\"},\"device\":{\"type\":\"string\",\"description\":\"Device label (default: devbox).\"},\"os\":{\"type\":\"string\",\"enum\":[\"linux\",\"windows\",\"macos\"],\"description\":\"Target OS (default: linux).\"},\"arch\":{\"type\":\"string\",\"description\":\"Target architecture (default: x86_64).\"},\"preset\":{\"type\":\"string\",\"description\":\"Optional vibeOS preset name.\"},\"rootfsDir\":{\"type\":\"string\",\"description\":\"Optional override for the shared read-only Debian 13 rootfs.\"},\"repo\":{\"type\":\"string\",\"description\":\"Optional pinned repo slug (auto-applies project profile).\"},\"repoPath\":{\"type\":\"string\",\"description\":\"Optional explicit host checkout path.\"},\"toolchain\":{\"type\":\"string\",\"description\":\"Optional comma-separated toolchain override.\"},\"isolatedNet\":{\"type\":\"boolean\",\"description\":\"Pass --unshare-net to bubblewrap when true.\"},\"remote\":{\"type\":\"boolean\",\"description\":\"For windows/macos, create a remote vibeOS HTTP session (requires HOLYWISP_VIBEOS_TOKEN >= 16 chars).\"},\"baseUrl\":{\"type\":\"string\",\"description\":\"Optional vibeOS session service URL override (default: http://127.0.0.1:8798).\"}}}}",
    "{\"name\":\"hw_env_list\",\"description\":\"List all persistent holyWisp development environments.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
    "{\"name\":\"hw_env_exec\",\"description\":\"Execute a command inside a development environment with capacity routing (Linux via bubblewrap sandbox; Windows/macOS via vibeOS HTTP session service).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\",\"cmd\"],\"properties\":{\"id\":{\"type\":\"string\"},\"cmd\":{\"type\":\"string\"},\"workKind\":{\"type\":\"string\",\"enum\":[\"interactive\",\"compile\",\"test\"],\"description\":\"Workload class for capacity routing (default: interactive).\"},\"timeoutMs\":{\"type\":\"integer\",\"description\":\"Command timeout in milliseconds (default: 30000).\"},\"baseUrl\":{\"type\":\"string\",\"description\":\"Optional vibeOS session service URL override.\"}}}}",
    "{\"name\":\"hw_env_ssh\",\"description\":\"Return one-command local and ProxyJump SSH invocations, private IP, port, and sshd_config path for an environment.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"},\"remoteCmd\":{\"type\":\"string\",\"description\":\"Optional remote command appended to the SSH invocation.\"}}}}",
    "{\"name\":\"hw_env_start_dev\",\"description\":\"Start or dry-run a lightweight dev server bound to the environment private IP and dev port.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"},\"cmd\":{\"type\":\"string\",\"description\":\"Optional dev server shell command.\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"When true, return URLs and log path without spawning a process.\"}}}}",
    "{\"name\":\"hw_env_url\",\"description\":\"Return the .int.eli.gift and vibeOS URLs, private IP, ports, and metadata for an environment.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"}}}}",
    "{\"name\":\"hw_env_destroy\",\"description\":\"Unmount overlayfs, stop any recorded dev server, and delete the persistent environment record.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"}}}}",
    "{\"name\":\"hw_env_snapshot\",\"description\":\"Create or restore a differential upper-layer .tar.zst snapshot for an environment.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"},\"action\":{\"type\":\"string\",\"enum\":[\"create\",\"restore\"],\"description\":\"Snapshot action (default: create).\"},\"name\":{\"type\":\"string\",\"description\":\"Snapshot name (auto-generated for create if omitted; required for restore).\"}}}}",
};

const char *const *hw_ops_env_schemas(size_t *count_out) {
	if (count_out) {
		*count_out = sizeof(HW_OPS_ENV_SCHEMAS) / sizeof(HW_OPS_ENV_SCHEMAS[0]);
	}
	return HW_OPS_ENV_SCHEMAS;
}

int hw_ops_env_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_ENV_SCHEMAS) / sizeof(HW_OPS_ENV_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_ENV_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_env_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name || !out) return -2;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	if (is_error) *is_error = 0;

	if (strcmp(tool_name, "hw_env_create") == 0) return tool_hw_env_create(args, out, is_error);
	if (strcmp(tool_name, "hw_env_list") == 0) return tool_hw_env_list(args, out, is_error);
	if (strcmp(tool_name, "hw_env_exec") == 0) return tool_hw_env_exec(args, out, is_error);
	if (strcmp(tool_name, "hw_env_ssh") == 0) return tool_hw_env_ssh(args, out, is_error);
	if (strcmp(tool_name, "hw_env_start_dev") == 0) return tool_hw_env_start_dev(args, out, is_error);
	if (strcmp(tool_name, "hw_env_url") == 0) return tool_hw_env_url(args, out, is_error);
	if (strcmp(tool_name, "hw_env_destroy") == 0) return tool_hw_env_destroy(args, out, is_error);
	if (strcmp(tool_name, "hw_env_snapshot") == 0) return tool_hw_env_snapshot(args, out, is_error);
	return -2;
}
