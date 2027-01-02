/*
 * src/mcp/hw_ops_roblox_studio.c - Pure C11 port of the 18 Roblox Studio MCP
 * tools from mcp/roblox-studio/server.mjs, plus optional routing to the
 * bare-metal macOS Studio bridge (HOLYWISP_MAC_STUDIO_URL).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_roblox_studio.h"

#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HW_RS_DEFAULT_BASE     "https://roblox.int.eli.gift"
#define HW_RS_DEFAULT_MAC_BASE "http://127.0.0.1:8794"
#define HW_RS_MAX_CONSOLE      500U
#define HW_RS_MAX_BODY         (4U * 1024U * 1024U)
#define HW_RS_TIMEOUT_MS       8000L
#define HW_RS_USER_AGENT       "holywisp-roblox-studio-mcp/1.0"

// ---- Minimal runtime dlopen(libcurl) ABI -----------------------------------------------------

typedef void rs_curl;
typedef struct rs_curl_slist rs_curl_slist;
typedef size_t (*rs_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	RS_CURLE_OK = 0,
	RS_CURLOPT_WRITEDATA = 10001,
	RS_CURLOPT_URL = 10002,
	RS_CURLOPT_POSTFIELDS = 10015,
	RS_CURLOPT_USERAGENT = 10018,
	RS_CURLOPT_HTTPHEADER = 10023,
	RS_CURLOPT_POST = 47,
	RS_CURLOPT_FOLLOWLOCATION = 52,
	RS_CURLOPT_POSTFIELDSIZE = 60,
	RS_CURLOPT_SSL_VERIFYPEER = 64,
	RS_CURLOPT_SSL_VERIFYHOST = 81,
	RS_CURLOPT_NOSIGNAL = 99,
	RS_CURLOPT_TIMEOUT_MS = 155,
	RS_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RS_CURLOPT_WRITEFUNCTION = 20011,
	RS_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct rs_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	rs_curl *(*easy_init)(void);
	void (*easy_cleanup)(rs_curl *c);
	int (*easy_setopt)(rs_curl *c, int opt, ...);
	int (*easy_perform)(rs_curl *c);
	int (*easy_getinfo)(rs_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	rs_curl_slist *(*slist_append)(rs_curl_slist *list, const char *str);
	void (*slist_free_all)(rs_curl_slist *list);
} rs_curl_api;

static rs_curl_api g_rs_curl;
static pthread_once_t g_rs_curl_once = PTHREAD_ONCE_INIT;

static void rs_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rs_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                    \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_rs_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_rs_curl.field, &p_, sizeof(g_rs_curl.field)); \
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
	g_rs_curl.handle = h;
	(void)g_rs_curl.global_init(3L);
	g_rs_curl.loaded = 1;
}

static int rs_curl_ready(void) {
	pthread_once(&g_rs_curl_once, rs_curl_load_once);
	return g_rs_curl.loaded == 1;
}

static const signed char RS_HEX_VAL[256] = {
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

static size_t rs_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	if (!b || (size != 0 && nmemb > SIZE_MAX / size)) return 0;
	size_t n = size * nmemb;
	if (n == 0) return 0;
	size_t avail = hw_buf_avail(b);
	if (avail > HW_RS_MAX_BODY || n > HW_RS_MAX_BODY - avail) return 0;
	if (hw_buf_append(b, ptr, n) != 0) return 0;
	return n;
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

#define RS_LIT(b, s) ((void)hw_buf_append((b), (s), sizeof(s) - 1))

static void buf_json_str_len(hw_buf *b, const char *s, size_t len) {
	static const char HEX[] = "0123456789abcdef";
	RS_LIT(b, "\"");
	size_t i = 0;
	while (i < len) {
		size_t run = i;
		while (i < len) {
			unsigned char c = (unsigned char)s[i];
			if (c < 0x20 || c == '"' || c == '\\') break;
			i++;
		}
		if (i > run) (void)hw_buf_append(b, s + run, i - run);
		if (i >= len) break;
		unsigned char c = (unsigned char)s[i++];
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\n') {
			RS_LIT(b, "\\n");
		} else if (c == '\r') {
			RS_LIT(b, "\\r");
		} else if (c == '\t') {
			RS_LIT(b, "\\t");
		} else {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			(void)hw_buf_append(b, uesc, 6);
		}
	}
	RS_LIT(b, "\"");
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

static int j_unescape_str_buf(const char *v, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		const char *run = v;
		while (*v && *v != '"' && *v != '\\') v++;
		if (v > run) {
			size_t rlen = (size_t)(v - run);
			size_t avail = cap - 1 - o;
			if (rlen > avail) rlen = avail;
			memcpy(out + o, run, rlen);
			o += rlen;
			if (o + 1 >= cap) break;
		}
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
				int h0 = RS_HEX_VAL[(unsigned char)v[1]];
				int h1 = (h0 >= 0) ? RS_HEX_VAL[(unsigned char)v[2]] : -1;
				int h2 = (h1 >= 0) ? RS_HEX_VAL[(unsigned char)v[3]] : -1;
				int h3 = (h2 >= 0) ? RS_HEX_VAL[(unsigned char)v[4]] : -1;
				if (h3 >= 0) {
					unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
					out[o++] = (cp < 0x80) ? (char)cp : '?';
					v += 4;
				} else {
					out[o++] = *v;
				}
			} else
				out[o++] = *v;
			v++;
		} else {
			break;
		}
	}
	out[o] = '\0';
	return 1;
}

static char *j_unescape_str_dup(const char *v) {
	if (!v || *v != '"') return NULL;
	const char *end = j_skip_val(v);
	size_t raw_len = (end > v) ? (size_t)(end - v) : 0;
	char *out = malloc(raw_len + 1);
	if (!out) return NULL;
	(void)j_unescape_str_buf(v, out, raw_len + 1);
	return out;
}

static int j_get_str_obj(const char *obj, const char *key, char *out, size_t cap) {
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') {
		if (out && cap > 0) out[0] = '\0';
		return 0;
	}
	return j_unescape_str_buf(v, out, cap);
}

static char *j_get_str_dup(const char *obj, const char *key) {
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') return NULL;
	return j_unescape_str_dup(v);
}

static int j_iter_arr(const char *arr, const char **cursor, const char **out_elem) {
	const char *p = *cursor ? *cursor : j_ws(arr);
	if (!p) return 0;
	if (!*cursor) {
		if (*p != '[') return 0;
		p++;
	}
	p = j_ws(p);
	while (*p == ',') p = j_ws(p + 1);
	if (!*p || *p == ']') return 0;
	*out_elem = p;
	*cursor = j_skip_val(p);
	return 1;
}

static int j_parse_num(const char *v, double *out) {
	if (!v) return 0;
	v = j_ws(v);
	if (*v != '-' && !isdigit((unsigned char)*v)) return 0;
	char *end = NULL;
	double d = strtod(v, &end);
	if (end == v) return 0;
	*out = d;
	return 1;
}

static int j_parse_vec3(const char *val, double out[3]) {
	if (!val || *val != '[') return 0;
	const char *cur = NULL, *elem = NULL;
	size_t n = 0;
	while (j_iter_arr(val, &cur, &elem)) {
		if (n >= 3) return 0;
		double d = 0.0;
		if (!j_parse_num(elem, &d)) return 0;
		out[n++] = d;
	}
	return n == 3;
}

static void buf_json_num(hw_buf *b, double v) {
	if (!isfinite(v)) {
		buf_puts(b, "null");
		return;
	}
	double iv = floor(v);
	if (iv == v && v >= -9007199254740992.0 && v <= 9007199254740992.0) {
		buf_printf(b, "%lld", (long long)iv);
	} else {
		buf_printf(b, "%.15g", v);
	}
}

static void buf_json_vec3(hw_buf *b, const double v[3]) {
	buf_puts(b, "[");
	buf_json_num(b, v[0]);
	buf_puts(b, ",");
	buf_json_num(b, v[1]);
	buf_puts(b, ",");
	buf_json_num(b, v[2]);
	buf_puts(b, "]");
}

static int str_contains_ci(const char *hay, const char *needle) {
	if (!needle || !needle[0]) return 1;
	if (!hay) return 0;
	int n0 = tolower((unsigned char)needle[0]);
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (tolower((unsigned char)*p) != n0) continue;
		size_t i = 1;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static char *dup_str(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

static char *dup_str_len(const char *s, size_t n) {
	char *p = malloc(n + 1);
	if (!p) return NULL;
	if (n > 0) memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

static void rs_put2(char *dst, int v) {
	dst[0] = (char)('0' + (v / 10) % 10);
	dst[1] = (char)('0' + (v % 10));
}

static void iso_now_utc(char *out, size_t cap) {
	if (!out || cap == 0) return;
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
		static const char K_EPOCH[] = "1970-01-01T00:00:00.000Z";
		size_t n = sizeof(K_EPOCH) - 1;
		if (n >= cap) n = cap - 1;
		memcpy(out, K_EPOCH, n);
		out[n] = '\0';
		return;
	}
	struct tm tmv;
	gmtime_r(&ts.tv_sec, &tmv);
	int yr = tmv.tm_year + 1900;
	long ms = ts.tv_nsec / 1000000L;
	char tbuf[25];
	rs_put2(tbuf + 0, yr / 100);
	rs_put2(tbuf + 2, yr % 100);
	tbuf[4] = '-';
	rs_put2(tbuf + 5, tmv.tm_mon + 1);
	tbuf[7] = '-';
	rs_put2(tbuf + 8, tmv.tm_mday);
	tbuf[10] = 'T';
	rs_put2(tbuf + 11, tmv.tm_hour);
	tbuf[13] = ':';
	rs_put2(tbuf + 14, tmv.tm_min);
	tbuf[16] = ':';
	rs_put2(tbuf + 17, tmv.tm_sec);
	tbuf[19] = '.';
	tbuf[20] = (char)('0' + (ms / 100) % 10);
	rs_put2(tbuf + 21, (int)(ms % 100));
	tbuf[23] = 'Z';
	tbuf[24] = '\0';
	size_t n = (cap > 24) ? 24 : (cap - 1);
	memcpy(out, tbuf, n);
	out[n] = '\0';
}

static void url_encode_component(const char *src, char *dst, size_t cap) {
	static const unsigned char UNRESERVED[256] = {
	    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1,
	    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1,
	    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1,
	    ['y'] = 1, ['z'] = 1, ['-'] = 1, ['_'] = 1, ['.'] = 1, ['!'] = 1, ['~'] = 1, ['*'] = 1, ['\''] = 1,
	    ['('] = 1, [')'] = 1,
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

static void random_inst_id(char out[16]) {
	static const char HEX[] = "0123456789abcdef";
	uint8_t b[4] = {0};
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd >= 0) {
		ssize_t r = read(fd, b, sizeof(b));
		close(fd);
		if (r != (ssize_t)sizeof(b)) {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			uint32_t v = (uint32_t)(ts.tv_nsec ^ ts.tv_sec ^ (uintptr_t)out);
			memcpy(b, &v, 4);
		}
	} else {
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		uint32_t v = (uint32_t)(ts.tv_nsec ^ ts.tv_sec ^ (uintptr_t)out);
		memcpy(b, &v, 4);
	}
	memcpy(out, "inst_", 5);
	for (int i = 0; i < 4; i++) {
		out[5 + i * 2] = HEX[(b[i] >> 4) & 0x0f];
		out[5 + i * 2 + 1] = HEX[b[i] & 0x0f];
	}
	out[13] = '\0';
}

// ---- In-process Studio DataModel state -------------------------------------------------------

typedef struct rs_prop {
	char *key;
	char *raw_json;
} rs_prop;

typedef struct rs_inst {
	char *id;
	rs_prop *props;
	size_t nprops;
	size_t cap_props;
} rs_inst;

typedef struct rs_log {
	char ts[32];
	char level[16];
	char *message;
} rs_log;

typedef struct rs_state {
	int initialized;
	char mode[8];
	rs_inst *insts;
	size_t ninsts;
	size_t cap_insts;
	rs_log *logs;
	size_t log_head;
	size_t nlogs;
	size_t cap_logs;
} rs_state;

static pthread_mutex_t g_rs_mu = PTHREAD_MUTEX_INITIALIZER;
static rs_state g_rs_state;

static void rs_inst_free(rs_inst *inst) {
	if (!inst) return;
	free(inst->id);
	for (size_t i = 0; i < inst->nprops; i++) {
		free(inst->props[i].key);
		free(inst->props[i].raw_json);
	}
	free(inst->props);
	memset(inst, 0, sizeof(*inst));
}

static void rs_state_clear_locked(rs_state *st) {
	for (size_t i = 0; i < st->ninsts; i++) rs_inst_free(&st->insts[i]);
	free(st->insts);
	for (size_t i = 0; i < st->nlogs; i++) {
		size_t idx = st->cap_logs ? ((st->log_head + i) % st->cap_logs) : i;
		free(st->logs[idx].message);
	}
	free(st->logs);
	memset(st, 0, sizeof(*st));
}

static void rs_inst_set_raw(rs_inst *inst, const char *key, const char *raw_json) {
	for (size_t i = 0; i < inst->nprops; i++) {
		if (strcmp(inst->props[i].key, key) == 0) {
			char *nj = dup_str(raw_json);
			if (!nj) return;
			free(inst->props[i].raw_json);
			inst->props[i].raw_json = nj;
			return;
		}
	}
	if (inst->nprops == inst->cap_props) {
		size_t ncap = inst->cap_props ? inst->cap_props * 2 : 12;
		rs_prop *np = realloc(inst->props, ncap * sizeof(*np));
		if (!np) return;
		inst->props = np;
		inst->cap_props = ncap;
	}
	inst->props[inst->nprops].key = dup_str(key);
	inst->props[inst->nprops].raw_json = dup_str(raw_json);
	inst->nprops++;
}

static void rs_inst_set_str(rs_inst *inst, const char *key, const char *val) {
	hw_buf b;
	hw_buf_init(&b);
	buf_json_str(&b, val ? val : "");
	buf_nul_terminate_view(&b);
	rs_inst_set_raw(inst, key, b.data ? (const char *)hw_buf_head(&b) : "\"\"");
	hw_buf_free(&b);
}

static const char *rs_inst_get_raw(const rs_inst *inst, const char *key) {
	for (size_t i = 0; i < inst->nprops; i++) {
		if (strcmp(inst->props[i].key, key) == 0) return inst->props[i].raw_json;
	}
	return NULL;
}

static char *rs_inst_get_str_dup(const rs_inst *inst, const char *key) {
	const char *raw = rs_inst_get_raw(inst, key);
	if (!raw || *raw != '"') return dup_str("");
	char *s = j_unescape_str_dup(raw);
	return s ? s : dup_str("");
}

static rs_inst *rs_state_add_inst(rs_state *st, const char *id) {
	if (st->ninsts == st->cap_insts) {
		size_t ncap = st->cap_insts ? st->cap_insts * 2 : 16;
		rs_inst *ni = realloc(st->insts, ncap * sizeof(*ni));
		if (!ni) return NULL;
		st->insts = ni;
		st->cap_insts = ncap;
	}
	rs_inst *inst = &st->insts[st->ninsts++];
	memset(inst, 0, sizeof(*inst));
	inst->id = dup_str(id);
	return inst;
}

static rs_inst *rs_state_find(rs_state *st, const char *id) {
	if (!id || !id[0]) return NULL;
	for (size_t i = 0; i < st->ninsts; i++) {
		if (st->insts[i].id && strcmp(st->insts[i].id, id) == 0) return &st->insts[i];
	}
	return NULL;
}

static void rs_inst_serialize(const rs_inst *inst, hw_buf *out) {
	RS_LIT(out, "{");
	for (size_t i = 0; i < inst->nprops; i++) {
		if (i > 0) RS_LIT(out, ",");
		buf_json_str(out, inst->props[i].key);
		RS_LIT(out, ":");
		buf_puts(out, inst->props[i].raw_json);
	}
	RS_LIT(out, "}");
}

static void rs_log_push(rs_state *st, const char *level, const char *message) {
	rs_log *e = NULL;
	if (st->nlogs < HW_RS_MAX_CONSOLE) {
		if (st->nlogs == st->cap_logs) {
			size_t ncap = st->cap_logs ? st->cap_logs * 2 : 64;
			if (ncap > HW_RS_MAX_CONSOLE) ncap = HW_RS_MAX_CONSOLE;
			rs_log *nl = realloc(st->logs, ncap * sizeof(*nl));
			if (!nl) return;
			// Linearize existing ring entries when growing (only happens while log_head == 0 here).
			st->logs = nl;
			st->cap_logs = ncap;
		}
		e = &st->logs[(st->log_head + st->nlogs) % st->cap_logs];
		st->nlogs++;
	} else {
		e = &st->logs[st->log_head];
		free(e->message);
		st->log_head = (st->log_head + 1) % st->cap_logs;
	}
	iso_now_utc(e->ts, sizeof(e->ts));
	snprintf(e->level, sizeof(e->level), "%s", level ? level : "info");
	e->message = dup_str(message ? message : "");
}

static void rs_seed_service(rs_state *st, const char *id, const char *name, const char *cls) {
	rs_inst *inst = rs_state_add_inst(st, id);
	if (!inst) return;
	rs_inst_set_str(inst, "id", id);
	rs_inst_set_str(inst, "name", name);
	rs_inst_set_str(inst, "className", cls);
	rs_inst_set_raw(inst, "parentId", "null");
}

static void rs_state_init_locked(rs_state *st) {
	rs_state_clear_locked(st);
	snprintf(st->mode, sizeof(st->mode), "edit");
	rs_seed_service(st, "workspace", "Workspace", "Workspace");
	rs_seed_service(st, "players", "Players", "Players");
	rs_seed_service(st, "lighting", "Lighting", "Lighting");
	rs_seed_service(st, "replicatedstorage", "ReplicatedStorage", "ReplicatedStorage");
	rs_seed_service(st, "starterpack", "StarterPack", "StarterPack");
	rs_seed_service(st, "startergui", "StarterGui", "StarterGui");
	rs_seed_service(st, "serverscriptservice", "ServerScriptService", "ServerScriptService");

	rs_inst *bp = rs_state_add_inst(st, "baseplate");
	if (bp) {
		rs_inst_set_str(bp, "id", "baseplate");
		rs_inst_set_str(bp, "name", "Baseplate");
		rs_inst_set_str(bp, "className", "Part");
		rs_inst_set_str(bp, "parentId", "workspace");
		rs_inst_set_raw(bp, "position", "[0,-1,0]");
		rs_inst_set_raw(bp, "rotation", "[0,0,0]");
		rs_inst_set_raw(bp, "size", "[64,2,64]");
		rs_inst_set_str(bp, "color", "#4a7c59");
		rs_inst_set_raw(bp, "anchored", "true");
		rs_inst_set_raw(bp, "canCollide", "true");
		rs_inst_set_raw(bp, "transparency", "0");
	}

	rs_inst *sp = rs_state_add_inst(st, "spawn");
	if (sp) {
		rs_inst_set_str(sp, "id", "spawn");
		rs_inst_set_str(sp, "name", "SpawnLocation");
		rs_inst_set_str(sp, "className", "SpawnLocation");
		rs_inst_set_str(sp, "parentId", "workspace");
		rs_inst_set_raw(sp, "position", "[0,0.5,0]");
		rs_inst_set_raw(sp, "rotation", "[0,0,0]");
		rs_inst_set_raw(sp, "size", "[8,1,8]");
		rs_inst_set_str(sp, "color", "#9aa5b1");
		rs_inst_set_raw(sp, "anchored", "true");
		rs_inst_set_raw(sp, "canCollide", "true");
		rs_inst_set_raw(sp, "transparency", "0");
	}

	rs_inst *ms = rs_state_add_inst(st, "mainscript");
	if (ms) {
		rs_inst_set_str(ms, "id", "mainscript");
		rs_inst_set_str(ms, "name", "MainGameLoop");
		rs_inst_set_str(ms, "className", "Script");
		rs_inst_set_str(ms, "parentId", "serverscriptservice");
		rs_inst_set_str(ms, "source", "-- Web Roblox Studio server script\nprint('Studio room initialized')\n");
	}
	st->initialized = 1;
}

static void rs_ensure_init_locked(void) {
	if (!g_rs_state.initialized) rs_state_init_locked(&g_rs_state);
}

void hw_ops_roblox_studio_reset_state(void) {
	pthread_mutex_lock(&g_rs_mu);
	rs_state_init_locked(&g_rs_state);
	pthread_mutex_unlock(&g_rs_mu);
}

// ---- Error helper ----------------------------------------------------------------------------

static int rs_write_error(hw_buf *out, int *is_error, const char *msg) {
	buf_puts(out, "{\"ok\":false,\"error\":");
	buf_json_str(out, msg ? msg : "error");
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 1;
	return 0;
}

// ---- HTTP and backend routing helpers --------------------------------------------------------

static int rs_http_fetch(const char *url, const char *method, const char *body, const char *bearer_token,
                         const char *route_label, hw_buf *resp_out, char *err_out, size_t err_cap) {
	if (!rs_curl_ready()) {
		snprintf(err_out, err_cap, "libcurl unavailable via dlopen");
		return -1;
	}
	rs_curl *c = g_rs_curl.easy_init();
	if (!c) {
		snprintf(err_out, err_cap, "curl_easy_init failed");
		return -1;
	}

	char auth_hdr[600];
	rs_curl_slist *hdrs = NULL;
	if (bearer_token && bearer_token[0]) {
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", bearer_token);
		hdrs = g_rs_curl.slist_append(hdrs, auth_hdr);
	}
	hdrs = g_rs_curl.slist_append(hdrs, "Accept: application/json");
	if (body) hdrs = g_rs_curl.slist_append(hdrs, "Content-Type: application/json");

	hw_buf raw;
	hw_buf_init(&raw);

	g_rs_curl.easy_setopt(c, RS_CURLOPT_URL, url);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_USERAGENT, HW_RS_USER_AGENT);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_HTTPHEADER, hdrs);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_FOLLOWLOCATION, 0L);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_SSL_VERIFYPEER, 1L);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_SSL_VERIFYHOST, 2L);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_NOSIGNAL, 1L);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_TIMEOUT_MS, HW_RS_TIMEOUT_MS);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_CONNECTTIMEOUT_MS, HW_RS_TIMEOUT_MS);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_WRITEFUNCTION, rs_write_cb);
	g_rs_curl.easy_setopt(c, RS_CURLOPT_WRITEDATA, &raw);
	if (strcmp(method, "POST") == 0) {
		const char *pbody = body ? body : "";
		g_rs_curl.easy_setopt(c, RS_CURLOPT_POST, 1L);
		g_rs_curl.easy_setopt(c, RS_CURLOPT_POSTFIELDS, pbody);
		g_rs_curl.easy_setopt(c, RS_CURLOPT_POSTFIELDSIZE, (long)strlen(pbody));
	}

	int rc = g_rs_curl.easy_perform(c);
	long status = 0;
	if (rc == RS_CURLE_OK) {
		g_rs_curl.easy_getinfo(c, RS_CURLINFO_RESPONSE_CODE, &status);
	}
	memset(auth_hdr, 0, sizeof(auth_hdr));
	g_rs_curl.slist_free_all(hdrs);
	g_rs_curl.easy_cleanup(c);

	if (rc != RS_CURLE_OK) {
		const char *msg = g_rs_curl.easy_strerror(rc);
		snprintf(err_out, err_cap, "%s", msg ? msg : "request failed");
		hw_buf_free(&raw);
		return -1;
	}

	buf_nul_terminate_view(&raw);
	const char *rtext = raw.data ? (const char *)hw_buf_head(&raw) : "";
	if (status < 200 || status >= 300) {
		snprintf(err_out, err_cap, "HTTP %ld from %s: %.300s", status, route_label ? route_label : url, rtext);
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

static int rs_select_backend(const char *args_json, char *err_out, size_t err_cap) {
	char val[64] = "";
	if (!j_get_str_obj(args_json, "target", val, sizeof(val)) || !val[0]) {
		(void)j_get_str_obj(args_json, "backend", val, sizeof(val));
	}
	if (!val[0] || strcasecmp(val, "local") == 0 || strcasecmp(val, "default") == 0 || strcasecmp(val, "rcc") == 0 ||
	    strcasecmp(val, "datamodel") == 0) {
		return 0;
	}
	if (strcasecmp(val, "mac") == 0 || strcasecmp(val, "macos") == 0) {
		return 1;
	}
	snprintf(err_out, err_cap, "Invalid target/backend '%s' (expected 'local', 'rcc', or 'mac').", val);
	return -1;
}

static int rs_mac_fetch(const char *args_json, const char *route_path, const char *method, const char *body,
                        hw_buf *resp_out, char *err_out, size_t err_cap) {
	char arg_base[512] = "";
	(void)j_get_str_obj(args_json, "baseUrl", arg_base, sizeof(arg_base));
	const char *env_base = getenv("HOLYWISP_MAC_STUDIO_URL");
	const char *chosen = arg_base[0] ? arg_base : ((env_base && env_base[0]) ? env_base : HW_RS_DEFAULT_MAC_BASE);
	char base[512];
	snprintf(base, sizeof(base), "%s", chosen);
	size_t blen = strlen(base);
	while (blen > 0 && base[blen - 1] == '/') base[--blen] = '\0';

	if (strncmp(base, "http://", 7) != 0 && strncmp(base, "https://", 8) != 0) {
		snprintf(err_out, err_cap, "Invalid macOS Studio bridge URL (must start with http:// or https://).");
		return -1;
	}
	char url[1280];
	snprintf(url, sizeof(url), "%s%s", base, route_path);
	const char *tok = getenv("HOLYWISP_MAC_STUDIO_TOKEN");
	return rs_http_fetch(url, method, body, (tok && tok[0]) ? tok : NULL, route_path, resp_out, err_out, err_cap);
}

static int rs_get_live_config(const char *args_json, char *base_out, size_t base_cap, char *tok_out, size_t tok_cap,
                              char *err_out, size_t err_cap) {
	char arg_base[512] = "";
	(void)j_get_str_obj(args_json, "baseUrl", arg_base, sizeof(arg_base));
	const char *env_base = getenv("HW_RCC_DEBUG_URL");
	const char *chosen = arg_base[0] ? arg_base : ((env_base && env_base[0]) ? env_base : HW_RS_DEFAULT_BASE);
	snprintf(base_out, base_cap, "%s", chosen);
	size_t blen = strlen(base_out);
	while (blen > 0 && base_out[blen - 1] == '/') base_out[--blen] = '\0';

	const char *env_tok = getenv("HW_RCC_DEBUG_TOKEN");
	snprintf(tok_out, tok_cap, "%s", env_tok ? env_tok : "");

	if (strncmp(base_out, "http://", 7) != 0 && strncmp(base_out, "https://", 8) != 0) {
		snprintf(err_out, err_cap, "Invalid baseUrl (must start with http:// or https://).");
		return -1;
	}
	if (strlen(tok_out) < 24) {
		snprintf(err_out, err_cap, "HW_RCC_DEBUG_TOKEN is unset or shorter than 24 characters (fail-closed).");
		return -1;
	}
	return 0;
}

static int rs_live_fetch(const char *args_json, const char *route_path, const char *method, const char *body,
                         hw_buf *resp_out, char *err_out, size_t err_cap) {
	char base[512], token[512];
	if (rs_get_live_config(args_json, base, sizeof(base), token, sizeof(token), err_out, err_cap) != 0) {
		return -1;
	}
	char url[1280];
	snprintf(url, sizeof(url), "%s%s", base, route_path);
	int rc = rs_http_fetch(url, method, body, token, route_path, resp_out, err_out, err_cap);
	memset(token, 0, sizeof(token));
	return rc;
}

// ---- Tool handlers ---------------------------------------------------------------------------

static int tool_search_game_tree(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	int backend = rs_select_backend(args, err, sizeof(err));
	if (backend < 0) return rs_write_error(out, is_error, err);
	if (backend == 1) {
		if (rs_mac_fetch(args, "/api/studio/search_game_tree", "POST", args, out, err, sizeof(err)) != 0) {
			return rs_write_error(out, is_error, err);
		}
		if (is_error) *is_error = 0;
		return 0;
	}

	char query[256] = "", cls[256] = "";
	(void)j_get_str_obj(args, "query", query, sizeof(query));
	(void)j_get_str_obj(args, "className", cls, sizeof(cls));

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	hw_buf items;
	hw_buf_init(&items);
	size_t count = 0;
	buf_puts(&items, "[");
	for (size_t i = 0; i < g_rs_state.ninsts; i++) {
		const rs_inst *inst = &g_rs_state.insts[i];
		int keep = 1;
		if (cls[0]) {
			char cn_buf[256] = "";
			const char *cn_raw = rs_inst_get_raw(inst, "className");
			if (cn_raw && *cn_raw == '"') (void)j_unescape_str_buf(cn_raw, cn_buf, sizeof(cn_buf));
			if (strcasecmp(cn_buf, cls) != 0) keep = 0;
			if (keep && query[0]) {
				char name_buf[256] = "";
				const char *n_raw = rs_inst_get_raw(inst, "name");
				if (n_raw && *n_raw == '"') (void)j_unescape_str_buf(n_raw, name_buf, sizeof(name_buf));
				if (!str_contains_ci(name_buf, query) && !str_contains_ci(cn_buf, query)) keep = 0;
			}
		} else if (query[0]) {
			char name_buf[256] = "", cn_buf[256] = "";
			const char *n_raw = rs_inst_get_raw(inst, "name");
			const char *cn_raw = rs_inst_get_raw(inst, "className");
			if (n_raw && *n_raw == '"') (void)j_unescape_str_buf(n_raw, name_buf, sizeof(name_buf));
			if (cn_raw && *cn_raw == '"') (void)j_unescape_str_buf(cn_raw, cn_buf, sizeof(cn_buf));
			if (!str_contains_ci(name_buf, query) && !str_contains_ci(cn_buf, query)) keep = 0;
		}
		if (!keep) continue;
		if (count++ > 0) RS_LIT(&items, ",");
		rs_inst_serialize(inst, &items);
	}
	RS_LIT(&items, "]");
	buf_nul_terminate_view(&items);
	pthread_mutex_unlock(&g_rs_mu);

	buf_printf(out, "{\"ok\":true,\"count\":%zu,\"instances\":", count);
	buf_puts(out, items.data ? (const char *)hw_buf_head(&items) : "[]");
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	hw_buf_free(&items);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_get_instance_properties(const char *args, hw_buf *out, int *is_error) {
	char id[256] = "";
	(void)j_get_str_obj(args, "id", id, sizeof(id));

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	const rs_inst *inst = rs_state_find(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		char err[320];
		snprintf(err, sizeof(err), "Instance not found: %s", id);
		return rs_write_error(out, is_error, err);
	}
	buf_puts(out, "{\"ok\":true,\"instance\":");
	rs_inst_serialize(inst, out);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	pthread_mutex_unlock(&g_rs_mu);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_set_instance_property(const char *args, hw_buf *out, int *is_error) {
	char id[256] = "", prop[256] = "";
	(void)j_get_str_obj(args, "id", id, sizeof(id));
	(void)j_get_str_obj(args, "property", prop, sizeof(prop));
	const char *val_start = j_find_key_obj(args, "value");

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	rs_inst *inst = rs_state_find(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		char err[320];
		snprintf(err, sizeof(err), "Instance not found: %s", id);
		return rs_write_error(out, is_error, err);
	}
	if (!prop[0] || strcmp(prop, "__proto__") == 0 || strcmp(prop, "constructor") == 0 ||
	    strcmp(prop, "prototype") == 0) {
		pthread_mutex_unlock(&g_rs_mu);
		return rs_write_error(out, is_error, "Invalid property name.");
	}

	char *val_json = NULL;
	if (val_start) {
		const char *val_end = j_skip_val(val_start);
		val_json = dup_str_len(val_start, (size_t)(val_end - val_start));
		rs_inst_set_raw(inst, prop, val_json ? val_json : "null");
	}
	char *name = rs_inst_get_str_dup(inst, "name");
	hw_buf msg;
	hw_buf_init(&msg);
	buf_printf(&msg, "Set %s.%s = %s", name, prop, val_json ? val_json : "undefined");
	buf_nul_terminate_view(&msg);
	rs_log_push(&g_rs_state, "info", msg.data ? (const char *)hw_buf_head(&msg) : "");
	hw_buf_free(&msg);
	free(name);
	free(val_json);

	buf_puts(out, "{\"ok\":true,\"instance\":");
	rs_inst_serialize(inst, out);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	pthread_mutex_unlock(&g_rs_mu);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_set_cframe(const char *args, hw_buf *out, int *is_error) {
	char id[256] = "";
	(void)j_get_str_obj(args, "id", id, sizeof(id));
	double pos[3] = {0}, rot[3] = {0};
	int has_pos = j_parse_vec3(j_find_key_obj(args, "position"), pos);
	int has_rot = j_parse_vec3(j_find_key_obj(args, "rotation"), rot);

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	rs_inst *inst = rs_state_find(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		char err[320];
		snprintf(err, sizeof(err), "Instance not found: %s", id);
		return rs_write_error(out, is_error, err);
	}
	if (!has_pos) {
		pthread_mutex_unlock(&g_rs_mu);
		return rs_write_error(out, is_error, "position must be [x, y, z]");
	}

	hw_buf pb;
	hw_buf_init(&pb);
	buf_json_vec3(&pb, pos);
	buf_nul_terminate_view(&pb);
	rs_inst_set_raw(inst, "position", pb.data ? (const char *)hw_buf_head(&pb) : "[0,0,0]");
	if (has_rot) {
		hw_buf rb;
		hw_buf_init(&rb);
		buf_json_vec3(&rb, rot);
		buf_nul_terminate_view(&rb);
		rs_inst_set_raw(inst, "rotation", rb.data ? (const char *)hw_buf_head(&rb) : "[0,0,0]");
		hw_buf_free(&rb);
	}

	char *name = rs_inst_get_str_dup(inst, "name");
	const char *cur_rot = rs_inst_get_raw(inst, "rotation");
	hw_buf msg;
	hw_buf_init(&msg);
	buf_printf(&msg, "CFrame %s -> pos=%s rot=%s", name, pb.data ? (const char *)hw_buf_head(&pb) : "[0,0,0]",
	           cur_rot ? cur_rot : "[0,0,0]");
	buf_nul_terminate_view(&msg);
	rs_log_push(&g_rs_state, "info", msg.data ? (const char *)hw_buf_head(&msg) : "");
	hw_buf_free(&msg);
	hw_buf_free(&pb);
	free(name);

	buf_puts(out, "{\"ok\":true,\"instance\":");
	rs_inst_serialize(inst, out);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	pthread_mutex_unlock(&g_rs_mu);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_insert_model(const char *args, hw_buf *out, int *is_error) {
	char name[256] = "", cls[128] = "", parent_id[256] = "", color[64] = "";
	(void)j_get_str_obj(args, "name", name, sizeof(name));
	(void)j_get_str_obj(args, "className", cls, sizeof(cls));
	(void)j_get_str_obj(args, "parentId", parent_id, sizeof(parent_id));
	(void)j_get_str_obj(args, "color", color, sizeof(color));
	char *source = j_get_str_dup(args, "source");

	double pos[3] = {0, 3, 0};
	double sz[3] = {4, 2, 4};
	double parsed[3];
	if (j_parse_vec3(j_find_key_obj(args, "position"), parsed)) memcpy(pos, parsed, sizeof(pos));
	if (j_parse_vec3(j_find_key_obj(args, "size"), parsed)) memcpy(sz, parsed, sizeof(sz));

	char id[16];
	random_inst_id(id);
	const char *use_name = name[0] ? name : "Part";
	const char *use_cls = cls[0] ? cls : "Part";
	const char *use_parent = parent_id[0] ? parent_id : "workspace";
	const char *use_color = color[0] ? color : "#3b82f6";

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	rs_inst *inst = rs_state_add_inst(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		free(source);
		return rs_write_error(out, is_error, "Out of memory");
	}
	rs_inst_set_str(inst, "id", id);
	rs_inst_set_str(inst, "name", use_name);
	rs_inst_set_str(inst, "className", use_cls);
	rs_inst_set_str(inst, "parentId", use_parent);

	hw_buf vb;
	hw_buf_init(&vb);
	buf_json_vec3(&vb, pos);
	buf_nul_terminate_view(&vb);
	rs_inst_set_raw(inst, "position", vb.data ? (const char *)hw_buf_head(&vb) : "[0,3,0]");
	hw_buf_free(&vb);

	rs_inst_set_raw(inst, "rotation", "[0,0,0]");

	hw_buf_init(&vb);
	buf_json_vec3(&vb, sz);
	buf_nul_terminate_view(&vb);
	rs_inst_set_raw(inst, "size", vb.data ? (const char *)hw_buf_head(&vb) : "[4,2,4]");
	hw_buf_free(&vb);

	rs_inst_set_str(inst, "color", use_color);
	rs_inst_set_raw(inst, "anchored", "true");
	rs_inst_set_raw(inst, "canCollide", "true");
	rs_inst_set_raw(inst, "transparency", "0");
	if (source) rs_inst_set_str(inst, "source", source);

	hw_buf msg;
	hw_buf_init(&msg);
	buf_printf(&msg, "Inserted %s '%s' (%s)", use_cls, use_name, id);
	buf_nul_terminate_view(&msg);
	rs_log_push(&g_rs_state, "info", msg.data ? (const char *)hw_buf_head(&msg) : "");
	hw_buf_free(&msg);

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, id);
	buf_puts(out, ",\"instance\":");
	rs_inst_serialize(inst, out);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	pthread_mutex_unlock(&g_rs_mu);
	free(source);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_script_read(const char *args, hw_buf *out, int *is_error) {
	char id[256] = "";
	(void)j_get_str_obj(args, "id", id, sizeof(id));

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	const rs_inst *inst = rs_state_find(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		char err[320];
		snprintf(err, sizeof(err), "Script not found: %s", id);
		return rs_write_error(out, is_error, err);
	}
	char *name = rs_inst_get_str_dup(inst, "name");
	char *src = rs_inst_get_str_dup(inst, "source");
	pthread_mutex_unlock(&g_rs_mu);

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, id);
	buf_puts(out, ",\"name\":");
	buf_json_str(out, name);
	buf_puts(out, ",\"source\":");
	buf_json_str(out, src);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	free(name);
	free(src);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_multi_edit(const char *args, hw_buf *out, int *is_error) {
	char id[256] = "";
	(void)j_get_str_obj(args, "id", id, sizeof(id));
	const char *edits = j_find_key_obj(args, "edits");

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	rs_inst *inst = rs_state_find(&g_rs_state, id);
	if (!inst) {
		pthread_mutex_unlock(&g_rs_mu);
		char err[320];
		snprintf(err, sizeof(err), "Script not found: %s", id);
		return rs_write_error(out, is_error, err);
	}
	char *name = rs_inst_get_str_dup(inst, "name");
	char *src = rs_inst_get_str_dup(inst, "source");
	size_t applied = 0;

	if (edits && *edits == '[') {
		const char *cur = NULL, *elem = NULL;
		while (j_iter_arr(edits, &cur, &elem)) {
			if (*elem != '{') continue;
			char *old_t = j_get_str_dup(elem, "oldText");
			char *new_t = j_get_str_dup(elem, "newText");
			if (!old_t || !new_t) {
				free(old_t);
				free(new_t);
				continue;
			}
			const char *hit = strstr(src, old_t);
			if (!hit) {
				char snippet[64];
				snprintf(snippet, sizeof(snippet), "%.60s", old_t);
				hw_buf eb;
				hw_buf_init(&eb);
				buf_printf(&eb, "oldText not found in %s: %s", name, snippet);
				buf_nul_terminate_view(&eb);
				free(old_t);
				free(new_t);
				free(src);
				free(name);
				pthread_mutex_unlock(&g_rs_mu);
				rs_write_error(out, is_error, eb.data ? (const char *)hw_buf_head(&eb) : "oldText not found");
				hw_buf_free(&eb);
				return 0;
			}
			size_t pre = (size_t)(hit - src);
			size_t olen = strlen(old_t);
			size_t nlen = strlen(new_t);
			size_t tail = strlen(hit + olen);
			char *ns = malloc(pre + nlen + tail + 1);
			if (ns) {
				memcpy(ns, src, pre);
				memcpy(ns + pre, new_t, nlen);
				memcpy(ns + pre + nlen, hit + olen, tail + 1);
				free(src);
				src = ns;
				applied++;
			}
			free(old_t);
			free(new_t);
		}
	}

	rs_inst_set_str(inst, "source", src);
	hw_buf msg;
	hw_buf_init(&msg);
	buf_printf(&msg, "Edited %s (%zu replacement(s))", name, applied);
	buf_nul_terminate_view(&msg);
	rs_log_push(&g_rs_state, "info", msg.data ? (const char *)hw_buf_head(&msg) : "");
	hw_buf_free(&msg);
	pthread_mutex_unlock(&g_rs_mu);

	buf_puts(out, "{\"ok\":true,\"id\":");
	buf_json_str(out, id);
	buf_printf(out, ",\"applied\":%zu,\"source\":", applied);
	buf_json_str(out, src);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	free(src);
	free(name);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_run_code(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	int backend = rs_select_backend(args, err, sizeof(err));
	if (backend < 0) return rs_write_error(out, is_error, err);
	if (backend == 1) {
		if (rs_mac_fetch(args, "/api/studio/execute_luau", "POST", args, out, err, sizeof(err)) != 0) {
			return rs_write_error(out, is_error, err);
		}
		if (is_error) *is_error = 0;
		return 0;
	}

	char *code = j_get_str_dup(args, "code");
	if (!code) code = dup_str("");
	size_t code_len = strlen(code);

	hw_buf printed;
	hw_buf_init(&printed);
	buf_puts(&printed, "[");
	size_t matches = 0;

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	const char *p = code;
	while ((p = strstr(p, "print")) != NULL) {
		const char *q = p + 5;
		while (*q && isspace((unsigned char)*q)) q++;
		if (*q != '(') {
			p += 5;
			continue;
		}
		q++;
		while (*q && isspace((unsigned char)*q)) q++;
		if (*q != '\'' && *q != '"') {
			p += 5;
			continue;
		}
		char quote = *q++;
		const char *start = q;
		while (*q && *q != quote && *q != '\n' && *q != '\r') q++;
		if (*q != quote) {
			p += 5;
			continue;
		}
		const char *end = q++;
		while (*q && isspace((unsigned char)*q)) q++;
		if (*q != ')') {
			p += 5;
			continue;
		}
		size_t mlen = (size_t)(end - start);
		char *line = dup_str_len(start, mlen);
		if (line) {
			rs_log_push(&g_rs_state, "output", line);
			if (matches++ > 0) buf_puts(&printed, ",");
			buf_json_str_len(&printed, line, mlen);
			free(line);
		}
		p = q + 1;
	}
	if (matches == 0) {
		char msg[128];
		snprintf(msg, sizeof(msg), "Executed snippet (%zu chars)", code_len);
		rs_log_push(&g_rs_state, "info", msg);
	}
	size_t console_len = g_rs_state.nlogs;
	pthread_mutex_unlock(&g_rs_mu);

	buf_puts(&printed, "]");
	buf_nul_terminate_view(&printed);
	buf_puts(out, "{\"ok\":true,\"output\":");
	buf_puts(out, printed.data ? (const char *)hw_buf_head(&printed) : "[]");
	buf_printf(out, ",\"consoleLength\":%zu}", console_len);
	buf_nul_terminate_view(out);
	hw_buf_free(&printed);
	free(code);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_get_console_output(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	int backend = rs_select_backend(args, err, sizeof(err));
	if (backend < 0) return rs_write_error(out, is_error, err);
	if (backend == 1) {
		if (rs_mac_fetch(args, "/api/studio/get_console_output", "POST", args, out, err, sizeof(err)) != 0) {
			return rs_write_error(out, is_error, err);
		}
		if (is_error) *is_error = 0;
		return 0;
	}

	double lim_d = 50.0;
	const char *lv = j_find_key_obj(args, "limit");
	if (lv) (void)j_parse_num(lv, &lim_d);
	if (lim_d == 0.0) lim_d = 50.0;
	if (lim_d < 1.0) lim_d = 1.0;
	if (lim_d > (double)HW_RS_MAX_CONSOLE) lim_d = (double)HW_RS_MAX_CONSOLE;
	size_t limit = (size_t)lim_d;

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	size_t start = (g_rs_state.nlogs > limit) ? (g_rs_state.nlogs - limit) : 0;
	RS_LIT(out, "{\"ok\":true,\"lines\":[");
	for (size_t i = start; i < g_rs_state.nlogs; i++) {
		if (i > start) RS_LIT(out, ",");
		const rs_log *e = &g_rs_state.logs[(g_rs_state.log_head + i) % g_rs_state.cap_logs];
		RS_LIT(out, "{\"ts\":");
		buf_json_str(out, e->ts);
		RS_LIT(out, ",\"level\":");
		buf_json_str(out, e->level);
		RS_LIT(out, ",\"message\":");
		buf_json_str(out, e->message ? e->message : "");
		RS_LIT(out, "}");
	}
	RS_LIT(out, "]}");
	buf_nul_terminate_view(out);
	pthread_mutex_unlock(&g_rs_mu);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_start_stop_play(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	int backend = rs_select_backend(args, err, sizeof(err));
	if (backend < 0) return rs_write_error(out, is_error, err);
	if (backend == 1) {
		if (rs_mac_fetch(args, "/api/studio/start_stop_play", "POST", args, out, err, sizeof(err)) != 0) {
			return rs_write_error(out, is_error, err);
		}
		if (is_error) *is_error = 0;
		return 0;
	}

	char mode[32] = "";
	(void)j_get_str_obj(args, "mode", mode, sizeof(mode));
	const char *next = (strcmp(mode, "play") == 0) ? "play" : "edit";

	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	snprintf(g_rs_state.mode, sizeof(g_rs_state.mode), "%s", next);
	char msg[64];
	snprintf(msg, sizeof(msg), "Studio mode -> %s", next);
	rs_log_push(&g_rs_state, "info", msg);
	pthread_mutex_unlock(&g_rs_mu);

	buf_puts(out, "{\"ok\":true,\"mode\":");
	buf_json_str(out, next);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_get_studio_mode(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	int backend = rs_select_backend(args, err, sizeof(err));
	if (backend < 0) return rs_write_error(out, is_error, err);
	if (backend == 1) {
		if (rs_mac_fetch(args, "/api/studio/mode", "GET", NULL, out, err, sizeof(err)) != 0) {
			return rs_write_error(out, is_error, err);
		}
		if (is_error) *is_error = 0;
		return 0;
	}

	char mode[8];
	pthread_mutex_lock(&g_rs_mu);
	rs_ensure_init_locked();
	snprintf(mode, sizeof(mode), "%s", g_rs_state.mode);
	pthread_mutex_unlock(&g_rs_mu);

	buf_puts(out, "{\"ok\":true,\"mode\":");
	buf_json_str(out, mode);
	buf_puts(out, "}");
	buf_nul_terminate_view(out);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_list_live_rooms(const char *args, hw_buf *out, int *is_error) {
	char err[512] = "";
	if (rs_live_fetch(args, "/rcc/internal/debug/rooms", "GET", NULL, out, err, sizeof(err)) != 0) {
		return rs_write_error(out, is_error, err);
	}
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_list_live_players(const char *args, hw_buf *out, int *is_error) {
	char rid[256] = "", enc[768] = "", route[900] = "", err[512] = "";
	(void)j_get_str_obj(args, "roomId", rid, sizeof(rid));
	url_encode_component(rid, enc, sizeof(enc));
	snprintf(route, sizeof(route), "/rcc/internal/debug/rooms/%s/players", enc);
	if (rs_live_fetch(args, route, "GET", NULL, out, err, sizeof(err)) != 0) {
		return rs_write_error(out, is_error, err);
	}
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_inspect_live_room(const char *args, hw_buf *out, int *is_error) {
	char rid[256] = "", enc[768] = "", route[900] = "", err[512] = "";
	(void)j_get_str_obj(args, "roomId", rid, sizeof(rid));
	url_encode_component(rid, enc, sizeof(enc));
	snprintf(route, sizeof(route), "/rcc/internal/debug/rooms/%s/datamodel", enc);
	if (rs_live_fetch(args, route, "GET", NULL, out, err, sizeof(err)) != 0) {
		return rs_write_error(out, is_error, err);
	}
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_verify_player_tool(const char *args, hw_buf *out, int *is_error) {
	char rid[256] = "", tool_name[256] = "", enc[768] = "", route[900] = "", err[512] = "";
	(void)j_get_str_obj(args, "roomId", rid, sizeof(rid));
	(void)j_get_str_obj(args, "toolName", tool_name, sizeof(tool_name));
	double want_sid = 0.0;
	const char *sid_v = j_find_key_obj(args, "sessionId");
	if (sid_v) (void)j_parse_num(sid_v, &want_sid);
	int filter_sid = (want_sid != 0.0);

	url_encode_component(rid, enc, sizeof(enc));
	snprintf(route, sizeof(route), "/rcc/internal/debug/rooms/%s/players", enc);
	hw_buf data;
	hw_buf_init(&data);
	if (rs_live_fetch(args, route, "GET", NULL, &data, err, sizeof(err)) != 0) {
		hw_buf_free(&data);
		return rs_write_error(out, is_error, err);
	}

	const char *dtext = data.data ? (const char *)hw_buf_head(&data) : "{}";
	const char *players = j_find_key_obj(dtext, "players");
	hw_buf matched;
	hw_buf_init(&matched);
	buf_puts(&matched, "[");
	size_t total = 0, match_count = 0;
	if (players && *players == '[') {
		const char *cur = NULL, *elem = NULL;
		while (j_iter_arr(players, &cur, &elem)) {
			total++;
			if (*elem != '{') continue;
			if (filter_sid) {
				double psid = 0.0;
				const char *pv = j_find_key_obj(elem, "sessionId");
				if (pv) (void)j_parse_num(pv, &psid);
				if (psid != want_sid) continue;
			}
			char eq[256] = "";
			(void)j_get_str_obj(elem, "equippedToolName", eq, sizeof(eq));
			if (strcasecmp(eq, tool_name) != 0) continue;
			if (match_count++ > 0) buf_puts(&matched, ",");
			const char *eend = j_skip_val(elem);
			(void)hw_buf_append(&matched, elem, (size_t)(eend - elem));
		}
	}
	buf_puts(&matched, "]");
	buf_nul_terminate_view(&matched);
	hw_buf_free(&data);

	buf_printf(out, "{\"ok\":true,\"holding\":%s,\"wantTool\":", match_count > 0 ? "true" : "false");
	buf_json_str(out, tool_name);
	buf_puts(out, ",\"matchedPlayers\":");
	buf_puts(out, matched.data ? (const char *)hw_buf_head(&matched) : "[]");
	buf_printf(out, ",\"totalPlayers\":%zu}", total);
	buf_nul_terminate_view(out);
	hw_buf_free(&matched);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_live_equip_tool(const char *args, hw_buf *out, int *is_error) {
	char rid[256] = "", enc[768] = "", route[900] = "", err[512] = "";
	(void)j_get_str_obj(args, "roomId", rid, sizeof(rid));
	double sid = 0.0, slot = 0.0;
	const char *v = j_find_key_obj(args, "sessionId");
	if (v) (void)j_parse_num(v, &sid);
	v = j_find_key_obj(args, "slot");
	if (v) (void)j_parse_num(v, &slot);

	url_encode_component(rid, enc, sizeof(enc));
	snprintf(route, sizeof(route), "/rcc/internal/debug/rooms/%s/equip", enc);
	hw_buf body;
	hw_buf_init(&body);
	buf_puts(&body, "{\"sessionId\":");
	buf_json_num(&body, sid);
	buf_puts(&body, ",\"slot\":");
	buf_json_num(&body, slot);
	char hand[16] = "";
	(void)j_get_str_obj(args, "hand", hand, sizeof(hand));
	if (strcmp(hand, "left") == 0 || strcmp(hand, "right") == 0) {
		buf_puts(&body, ",\"hand\":");
		buf_json_str(&body, hand);
	}
	buf_puts(&body, "}");
	buf_nul_terminate_view(&body);

	int rc = rs_live_fetch(args, route, "POST", body.data ? (const char *)hw_buf_head(&body) : "{}", out, err,
	                       sizeof(err));
	hw_buf_free(&body);
	if (rc != 0) return rs_write_error(out, is_error, err);
	if (is_error) *is_error = 0;
	return 0;
}

static int tool_live_set_arms(const char *args, hw_buf *out, int *is_error) {
	char rid[256] = "", enc[768] = "", route[900] = "", err[512] = "", arm[16] = "";
	(void)j_get_str_obj(args, "roomId", rid, sizeof(rid));
	(void)j_get_str_obj(args, "arm", arm, sizeof(arm));
	double sid = 0.0, shoulder = 0.0, elbow = 0.0;
	const char *v = j_find_key_obj(args, "sessionId");
	if (v) (void)j_parse_num(v, &sid);
	v = j_find_key_obj(args, "shoulder");
	if (v) (void)j_parse_num(v, &shoulder);
	v = j_find_key_obj(args, "elbow");
	if (v) (void)j_parse_num(v, &elbow);
	const char *cv = j_find_key_obj(args, "clear");
	int clear = cv && strncmp(cv, "true", 4) == 0;

	url_encode_component(rid, enc, sizeof(enc));
	snprintf(route, sizeof(route), "/rcc/internal/debug/rooms/%s/arms", enc);
	hw_buf body;
	hw_buf_init(&body);
	buf_puts(&body, "{\"sessionId\":");
	buf_json_num(&body, sid);
	buf_puts(&body, ",\"arm\":");
	buf_json_str(&body, arm);
	if (clear) {
		buf_puts(&body, ",\"clear\":true");
	} else {
		buf_puts(&body, ",\"shoulder\":");
		buf_json_num(&body, shoulder);
		buf_puts(&body, ",\"elbow\":");
		buf_json_num(&body, elbow);
	}
	buf_puts(&body, "}");
	buf_nul_terminate_view(&body);

	int rc = rs_live_fetch(args, route, "POST", body.data ? (const char *)hw_buf_head(&body) : "{}", out, err,
	                       sizeof(err));
	hw_buf_free(&body);
	if (rc != 0) return rs_write_error(out, is_error, err);
	if (is_error) *is_error = 0;
	return 0;
}

// ---- Registration contract -------------------------------------------------------------------

static const char
    *const
        HW_OPS_ROBLOX_STUDIO_SCHEMAS[] =
            {
                "{\"name\":\"search_game_tree\",\"description\":\"Search or list instances in the Studio DataModel (Workspace, Players, Lighting, ReplicatedStorage, StarterPack, StarterGui, ServerScriptService).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\",\"description\":\"Optional substring filter on Name or ClassName.\"},\"className\":{\"type\":\"string\",\"description\":\"Optional exact ClassName filter.\"},\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"],\"description\":\"Optional backend target ('mac' routes to HOLYWISP_MAC_STUDIO_URL).\"},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"],\"description\":\"Alias for target.\"},\"baseUrl\":{\"type\":\"string\",\"description\":\"Optional macOS Studio bridge URL override (default: http://127.0.0.1:8794).\"}}}}",
                "{\"name\":\"get_instance_properties\",\"description\":\"Read all properties (including CFrame Position/Rotation, Size, Color, Anchored, CanCollide, Source) for an instance by id or path.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"}}}}",
                "{\"name\":\"set_instance_property\",\"description\":\"Update a property on an instance in the Studio DataModel.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\",\"property\",\"value\"],\"properties\":{\"id\":{\"type\":\"string\"},\"property\":{\"type\":\"string\"},\"value\":{}}}}",
                "{\"name\":\"set_cframe\",\"description\":\"Set an instance's CFrame Position [x, y, z] and Rotation [rx, ry, rz] (degrees).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\",\"position\"],\"properties\":{\"id\":{\"type\":\"string\"},\"position\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3},\"rotation\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3}}}}",
                "{\"name\":\"insert_model\",\"description\":\"Insert a new instance/model (Part, SpawnLocation, Tool, Script, Folder, Model) into the DataModel.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],\"properties\":{\"name\":{\"type\":\"string\"},\"className\":{\"type\":\"string\",\"description\":\"Default: Part\"},\"parentId\":{\"type\":\"string\",\"description\":\"Default: workspace\"},\"position\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"size\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"color\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"}}}}",
                "{\"name\":\"script_read\",\"description\":\"Read the Luau source code of a Script or LocalScript instance.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"}}}}",
                "{\"name\":\"multi_edit\",\"description\":\"Apply search-and-replace edits to a Script or LocalScript instance.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\",\"edits\"],\"properties\":{\"id\":{\"type\":\"string\"},\"edits\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"required\":[\"oldText\",\"newText\"],\"properties\":{\"oldText\":{\"type\":\"string\"},\"newText\":{\"type\":\"string\"}}}}}}}",
                "{\"name\":\"run_code\",\"description\":\"Execute a Studio command or Luau inspection snippet against the DataModel and record output.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"code\"],\"properties\":{\"code\":{\"type\":\"string\"},\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"execute_luau\",\"description\":\"Alias for run_code matching Roblox Studio built-in MCP.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"code\"],\"properties\":{\"code\":{\"type\":\"string\"},\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"get_console_output\",\"description\":\"Return recent Studio Output console log lines.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\",\"description\":\"Default 50.\"},\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"start_stop_play\",\"description\":\"Toggle Studio playtest mode between 'edit' and 'play'.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"mode\"],\"properties\":{\"mode\":{\"type\":\"string\",\"enum\":[\"edit\",\"play\"]},\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"get_studio_mode\",\"description\":\"Return the current Studio mode ('edit' or 'play').\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"backend\":{\"type\":\"string\",\"enum\":[\"local\",\"rcc\",\"mac\"]},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"list_live_rooms\",\"description\":\"List active RCC game rooms from /rcc/internal/debug/rooms (requires HW_RCC_DEBUG_TOKEN).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"baseUrl\":{\"type\":\"string\",\"description\":\"Default: https://roblox.int.eli.gift\"}}}}",
                "{\"name\":\"list_live_players\",\"description\":\"List connected players, positions, yaws, health, and server-verified equipped tool state for a live RCC room.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"roomId\"],\"properties\":{\"roomId\":{\"type\":\"string\"},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"inspect_live_room\",\"description\":\"Dump live RCC room DataModel summary (services, players, equipped tools, dynParts, scriptCount).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"roomId\"],\"properties\":{\"roomId\":{\"type\":\"string\"},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"verify_player_tool\",\"description\":\"Verify server-side whether a player in a live RCC room is currently holding a given tool (e.g. Sword, RocketLauncher).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"roomId\",\"toolName\"],\"properties\":{\"roomId\":{\"type\":\"string\"},\"toolName\":{\"type\":\"string\"},\"sessionId\":{\"type\":\"integer\"},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"live_equip_tool\",\"description\":\"Trigger or clear a tool equip server-side on a live RCC room session and return verified player state.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"roomId\",\"slot\"],\"properties\":{\"roomId\":{\"type\":\"string\"},\"slot\":{\"type\":\"integer\"},\"hand\":{\"type\":\"string\",\"enum\":[\"left\",\"right\"],\"description\":\"Hand that holds the tool; changing it re-attaches a held tool to the other hand.\"},\"sessionId\":{\"type\":\"integer\"},\"baseUrl\":{\"type\":\"string\"}}}}",
                "{\"name\":\"live_set_arms\",\"description\":\"Set explicit shoulder and elbow targets (radians) on one arm of a live RCC session, or clear them. The server slews the angle at a bounded rate and replicates it to every peer; list_live_players returns the applied angles.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"roomId\",\"arm\"],\"properties\":{\"roomId\":{\"type\":\"string\"},\"arm\":{\"type\":\"string\",\"enum\":[\"left\",\"right\"]},\"shoulder\":{\"type\":\"number\"},\"elbow\":{\"type\":\"number\"},\"clear\":{\"type\":\"boolean\"},\"sessionId\":{\"type\":\"integer\"},\"baseUrl\":{\"type\":\"string\"}}}}",
};

const char *const *hw_ops_roblox_studio_schemas(size_t *count_out) {
	if (count_out) {
		*count_out = sizeof(HW_OPS_ROBLOX_STUDIO_SCHEMAS) / sizeof(HW_OPS_ROBLOX_STUDIO_SCHEMAS[0]);
	}
	return HW_OPS_ROBLOX_STUDIO_SCHEMAS;
}

int hw_ops_roblox_studio_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_ROBLOX_STUDIO_SCHEMAS) / sizeof(HW_OPS_ROBLOX_STUDIO_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_ROBLOX_STUDIO_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_roblox_studio_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name || !out) return -2;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";
	if (is_error) *is_error = 0;

	if (strcmp(tool_name, "search_game_tree") == 0) return tool_search_game_tree(args, out, is_error);
	if (strcmp(tool_name, "get_instance_properties") == 0) return tool_get_instance_properties(args, out, is_error);
	if (strcmp(tool_name, "set_instance_property") == 0) return tool_set_instance_property(args, out, is_error);
	if (strcmp(tool_name, "set_cframe") == 0) return tool_set_cframe(args, out, is_error);
	if (strcmp(tool_name, "insert_model") == 0) return tool_insert_model(args, out, is_error);
	if (strcmp(tool_name, "script_read") == 0) return tool_script_read(args, out, is_error);
	if (strcmp(tool_name, "multi_edit") == 0) return tool_multi_edit(args, out, is_error);
	if (strcmp(tool_name, "run_code") == 0) return tool_run_code(args, out, is_error);
	if (strcmp(tool_name, "execute_luau") == 0) return tool_run_code(args, out, is_error);
	if (strcmp(tool_name, "get_console_output") == 0) return tool_get_console_output(args, out, is_error);
	if (strcmp(tool_name, "start_stop_play") == 0) return tool_start_stop_play(args, out, is_error);
	if (strcmp(tool_name, "get_studio_mode") == 0) return tool_get_studio_mode(args, out, is_error);
	if (strcmp(tool_name, "list_live_rooms") == 0) return tool_list_live_rooms(args, out, is_error);
	if (strcmp(tool_name, "list_live_players") == 0) return tool_list_live_players(args, out, is_error);
	if (strcmp(tool_name, "inspect_live_room") == 0) return tool_inspect_live_room(args, out, is_error);
	if (strcmp(tool_name, "verify_player_tool") == 0) return tool_verify_player_tool(args, out, is_error);
	if (strcmp(tool_name, "live_equip_tool") == 0) return tool_live_equip_tool(args, out, is_error);
	if (strcmp(tool_name, "live_set_arms") == 0) return tool_live_set_arms(args, out, is_error);
	return -2;
}
