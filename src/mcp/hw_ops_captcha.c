/*
 * src/mcp/hw_ops_captcha.c - Pure C11 implementation of the 6 captcha_* MCP tools
 * ported from mcp/captcha/server.mjs, lib/conveyor.mjs, and lib/store.mjs.
 *
 * Talks only to the local holyWisp C captcha service over loopback HTTP/1.1 or
 * a local Unix domain socket. Never reads corpus files off disk and enforces the
 * recursive forbidden-key privacy invariant before emitting any tool response.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_captcha.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>

#define HW_CAPTCHA_DEFAULT_URL   "http://127.0.0.1:6080"
#define HW_CAPTCHA_MAX_TILES     1000
#define HW_CAPTCHA_MIN_DIFF      1
#define HW_CAPTCHA_MAX_DIFF      10
#define HW_CAPTCHA_TIMEOUT_MS    10000
#define HW_CAPTCHA_MAX_RESP      (16U * 1024U * 1024U)
#define HW_CAPTCHA_JSON_MAXDEPTH 32
#define HW_CAPTCHA_MAX_PENDING   512
#define HW_CAPTCHA_MAX_SAMPLES   64
#define HW_CAPTCHA_MAX_POOL_TS   4096
#define HW_CAPTCHA_RATE_MAX      5
#define HW_CAPTCHA_RATE_WIN_MS   60000LL

static const char *const CAP_CHALLENGE_FAMILIES[] = {
    "grid-select", "dot-target", "count", "odd-one-out", "sequence",
};
static const size_t CAP_CHALLENGE_FAMILIES_N = sizeof(CAP_CHALLENGE_FAMILIES) / sizeof(CAP_CHALLENGE_FAMILIES[0]);

static const char *const CAP_KNOWN_CLASSES[] = {
    "circle", "ring", "square", "triangle", "cross", "arc", "bar", "dot",
};
static const size_t CAP_KNOWN_CLASSES_N = sizeof(CAP_KNOWN_CLASSES) / sizeof(CAP_KNOWN_CLASSES[0]);

static const char *const CAP_FORBIDDEN_KEYS[] = {
    "answer",         "answers",         "answerset",     "answer_set",      "solution",
    "solutions",      "solutionhash",    "solution_hash", "matchingindices", "matching_indices",
    "correctindices", "correct_indices", "groundtruth",   "ground_truth",    "seed",
    "tileseed",       "tile_seed",       "rngseed",       "rng_seed",        "corpusseed",
    "corpus_seed",    "hw_captcha_seed", "corpuspath",    "corpus_path",     "tilepath",
    "tile_path",      "tileurl",         "tile_url",      "corpusurl",       "corpus_url",
    "filepath",       "file_path",
};
static const size_t CAP_FORBIDDEN_KEYS_N = sizeof(CAP_FORBIDDEN_KEYS) / sizeof(CAP_FORBIDDEN_KEYS[0]);

static const char *const CAP_CHALLENGE_FORBIDDEN_KEYS[] = {
    "tilelabels",      "tile_labels",     "labels",           "tileclasses",   "tile_classes",   "classes",
    "matches",         "targetindex",     "target_index",     "targetindices", "target_indices", "expectedanswer",
    "expected_answer", "expectedanswers", "expected_answers", "sequence",
};
static const size_t CAP_CHALLENGE_FORBIDDEN_KEYS_N = sizeof(CAP_CHALLENGE_FORBIDDEN_KEYS) /
                                                     sizeof(CAP_CHALLENGE_FORBIDDEN_KEYS[0]);

static const char *const CAP_WEB_SERVABLE_PREFIXES[] = {
    "/var/www", "/srv/www", "/srv/http", "/usr/share/nginx", "/etc/holywisp", "/opt/cloaks-fracital",
};
static const size_t CAP_WEB_SERVABLE_PREFIXES_N = sizeof(CAP_WEB_SERVABLE_PREFIXES) /
                                                  sizeof(CAP_WEB_SERVABLE_PREFIXES[0]);

// ---- Buffer and string helpers ---------------------------------------------------------------

static void cap_buf_puts(hw_buf *b, const char *s) {
	if (s && s[0]) (void)hw_buf_append(b, s, strlen(s));
}

static void cap_buf_printf(hw_buf *b, const char *fmt, ...) {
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

static const char CAP_HEX_LOWER[] = "0123456789abcdef";

static void cap_buf_json_str(hw_buf *b, const char *s) {
	cap_buf_puts(b, "\"");
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p >= 0x20 && *p != '"' && *p != '\\') p++;
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\b') {
			cap_buf_puts(b, "\\b");
		} else if (c == '\f') {
			cap_buf_puts(b, "\\f");
		} else if (c == '\n') {
			cap_buf_puts(b, "\\n");
		} else if (c == '\r') {
			cap_buf_puts(b, "\\r");
		} else if (c == '\t') {
			cap_buf_puts(b, "\\t");
		} else {
			char esc[6] = {'\\', 'u', '0', '0', CAP_HEX_LOWER[(c >> 4) & 0x0f], CAP_HEX_LOWER[c & 0x0f]};
			(void)hw_buf_append(b, esc, sizeof(esc));
		}
	}
	cap_buf_puts(b, "\"");
}

static char *cap_strdup(const char *s) {
	if (!s) return NULL;
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

static char *cap_strndup(const char *s, size_t n) {
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	if (n > 0) memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

static int cap_is_blank(const char *s) {
	if (!s) return 1;
	while (*s) {
		if (!isspace((unsigned char)*s)) return 0;
		s++;
	}
	return 1;
}

static void cap_trim_inplace(char *s) {
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, len - start + 1);
}

static void cap_normalize_key(const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return;
	size_t o = 0;
	for (const char *p = key ? key : ""; *p && o + 1 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '_') {
			out[o++] = (char)tolower(c);
		}
	}
	out[o] = '\0';
}

static int64_t cap_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
	return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static int cap_finalize(hw_buf *out, int *is_error, int err) {
	if (is_error) *is_error = err ? 1 : 0;
	(void)hw_buf_append_u8(out, '\0');
	return 0;
}

static int cap_emit_error(hw_buf *out, int *is_error, const char *code, const char *msg) {
	cap_buf_puts(out, "{\"ok\":false,\"code\":");
	cap_buf_json_str(out, code);
	cap_buf_puts(out, ",\"error\":");
	cap_buf_json_str(out, msg);
	cap_buf_puts(out, "}");
	return cap_finalize(out, is_error, 1);
}

static int cap_emit_upstream_error(hw_buf *out, int *is_error, int status, const char *err_msg) {
	cap_buf_puts(out, "{\"ok\":false,\"code\":\"UPSTREAM_ERROR\"");
	cap_buf_printf(out, ",\"status\":%d,\"error\":", status);
	cap_buf_json_str(out, err_msg);
	cap_buf_puts(out, "}");
	return cap_finalize(out, is_error, 1);
}

static int cap_emit_service_unavailable(hw_buf *out, int *is_error, const char *endpoint_display, const char *detail) {
	char msg[512];
	snprintf(msg, sizeof(msg),
	         "Captcha service not running at %s. Start it with: build/release/holywisp --host 127.0.0.1 --port 6080 "
	         "(or set HW_CAPTCHA_URL / HW_CAPTCHA_SOCKET).",
	         endpoint_display);
	cap_buf_puts(out, "{\"ok\":false,\"code\":\"SERVICE_UNAVAILABLE\",\"endpoint\":");
	cap_buf_json_str(out, endpoint_display);
	cap_buf_puts(out, ",\"error\":");
	cap_buf_json_str(out, msg);
	if (detail && detail[0]) {
		cap_buf_puts(out, ",\"detail\":");
		cap_buf_json_str(out, detail);
	}
	cap_buf_puts(out, "}");
	return cap_finalize(out, is_error, 1);
}

static int cap_emit_transport_error(hw_buf *out, int *is_error, const char *endpoint_display, const char *detail) {
	char msg[512];
	snprintf(msg, sizeof(msg), "Captcha service request failed at %s: %s", endpoint_display,
	         (detail && detail[0]) ? detail : "transport error");
	cap_buf_puts(out, "{\"ok\":false,\"code\":\"TRANSPORT_ERROR\",\"endpoint\":");
	cap_buf_json_str(out, endpoint_display);
	cap_buf_puts(out, ",\"error\":");
	cap_buf_json_str(out, msg);
	cap_buf_puts(out, "}");
	return cap_finalize(out, is_error, 1);
}

// ---- Minimal recursive JSON AST --------------------------------------------------------------

typedef enum {
	CAP_J_NULL = 0,
	CAP_J_BOOL,
	CAP_J_NUM,
	CAP_J_STR,
	CAP_J_ARR,
	CAP_J_OBJ
} cap_jtype;

typedef struct cap_jval cap_jval;

typedef struct {
	char *key;
	cap_jval *val;
} cap_jkv;

struct cap_jval {
	cap_jtype type;
	int b;
	double num;
	int is_int;
	int64_t ival;
	char *str;
	cap_jval **arr;
	size_t arr_len;
	size_t arr_cap;
	cap_jkv *obj;
	size_t obj_len;
	size_t obj_cap;
};

static cap_jval *cap_jnew(cap_jtype t) {
	cap_jval *v = (cap_jval *)calloc(1, sizeof(*v));
	if (v) v->type = t;
	return v;
}

static void cap_jfree(cap_jval *v) {
	if (!v) return;
	if (v->type == CAP_J_STR) {
		free(v->str);
	} else if (v->type == CAP_J_ARR) {
		for (size_t i = 0; i < v->arr_len; i++) cap_jfree(v->arr[i]);
		free(v->arr);
	} else if (v->type == CAP_J_OBJ) {
		for (size_t i = 0; i < v->obj_len; i++) {
			free(v->obj[i].key);
			cap_jfree(v->obj[i].val);
		}
		free(v->obj);
	}
	free(v);
}

static int cap_jobj_set(cap_jval *obj, const char *key, cap_jval *val) {
	if (!obj || obj->type != CAP_J_OBJ || !key || !val) {
		cap_jfree(val);
		return -1;
	}
	for (size_t i = 0; i < obj->obj_len; i++) {
		if (strcmp(obj->obj[i].key, key) == 0) {
			cap_jfree(obj->obj[i].val);
			obj->obj[i].val = val;
			return 0;
		}
	}
	if (obj->obj_len == obj->obj_cap) {
		size_t ncap = obj->obj_cap ? obj->obj_cap * 2 : 8;
		cap_jkv *nobj = (cap_jkv *)realloc(obj->obj, ncap * sizeof(*nobj));
		if (!nobj) {
			cap_jfree(val);
			return -1;
		}
		obj->obj = nobj;
		obj->obj_cap = ncap;
	}
	obj->obj[obj->obj_len].key = cap_strdup(key);
	if (!obj->obj[obj->obj_len].key) {
		cap_jfree(val);
		return -1;
	}
	obj->obj[obj->obj_len].val = val;
	obj->obj_len++;
	return 0;
}

static int cap_jarr_push(cap_jval *arr, cap_jval *val) {
	if (!arr || arr->type != CAP_J_ARR || !val) {
		cap_jfree(val);
		return -1;
	}
	if (arr->arr_len == arr->arr_cap) {
		size_t ncap = arr->arr_cap ? arr->arr_cap * 2 : 8;
		cap_jval **narr = (cap_jval **)realloc(arr->arr, ncap * sizeof(*narr));
		if (!narr) {
			cap_jfree(val);
			return -1;
		}
		arr->arr = narr;
		arr->arr_cap = ncap;
	}
	arr->arr[arr->arr_len++] = val;
	return 0;
}

static cap_jval *cap_jget(const cap_jval *obj, const char *key) {
	if (!obj || obj->type != CAP_J_OBJ || !key) return NULL;
	for (size_t i = 0; i < obj->obj_len; i++) {
		if (strcmp(obj->obj[i].key, key) == 0) return obj->obj[i].val;
	}
	return NULL;
}

static cap_jval *cap_jclone(const cap_jval *v) {
	if (!v) return cap_jnew(CAP_J_NULL);
	cap_jval *c = cap_jnew(v->type);
	if (!c) return NULL;
	switch (v->type) {
	case CAP_J_NULL:
		break;
	case CAP_J_BOOL:
		c->b = v->b;
		break;
	case CAP_J_NUM:
		c->num = v->num;
		c->is_int = v->is_int;
		c->ival = v->ival;
		break;
	case CAP_J_STR:
		c->str = cap_strdup(v->str ? v->str : "");
		break;
	case CAP_J_ARR:
		for (size_t i = 0; i < v->arr_len; i++) {
			(void)cap_jarr_push(c, cap_jclone(v->arr[i]));
		}
		break;
	case CAP_J_OBJ:
		for (size_t i = 0; i < v->obj_len; i++) {
			(void)cap_jobj_set(c, v->obj[i].key, cap_jclone(v->obj[i].val));
		}
		break;
	}
	return c;
}

static void cap_jwrite_num(hw_buf *b, const cap_jval *v) {
	if (v->is_int) {
		cap_buf_printf(b, "%lld", (long long)v->ival);
	} else {
		double d = v->num;
		if (!isfinite(d)) {
			cap_buf_puts(b, "0");
		} else if (floor(d) == d && fabs(d) < 1e15) {
			cap_buf_printf(b, "%.0f", d);
		} else {
			cap_buf_printf(b, "%.15g", d);
		}
	}
}

static void cap_jwrite(hw_buf *b, const cap_jval *v) {
	if (!v) {
		cap_buf_puts(b, "null");
		return;
	}
	switch (v->type) {
	case CAP_J_NULL:
		cap_buf_puts(b, "null");
		break;
	case CAP_J_BOOL:
		cap_buf_puts(b, v->b ? "true" : "false");
		break;
	case CAP_J_NUM:
		cap_jwrite_num(b, v);
		break;
	case CAP_J_STR:
		cap_buf_json_str(b, v->str ? v->str : "");
		break;
	case CAP_J_ARR:
		cap_buf_puts(b, "[");
		for (size_t i = 0; i < v->arr_len; i++) {
			if (i > 0) cap_buf_puts(b, ",");
			cap_jwrite(b, v->arr[i]);
		}
		cap_buf_puts(b, "]");
		break;
	case CAP_J_OBJ:
		cap_buf_puts(b, "{");
		for (size_t i = 0; i < v->obj_len; i++) {
			if (i > 0) cap_buf_puts(b, ",");
			cap_buf_json_str(b, v->obj[i].key);
			cap_buf_puts(b, ":");
			cap_jwrite(b, v->obj[i].val);
		}
		cap_buf_puts(b, "}");
		break;
	}
}

typedef struct {
	const char *p;
	const char *end;
	int depth;
} cap_jparser;

static void cap_jp_ws(cap_jparser *jp) {
	while (jp->p < jp->end && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\r' || *jp->p == '\n')) {
		jp->p++;
	}
}

static int cap_hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void cap_append_utf8(hw_buf *b, uint32_t cp) {
	if (cp < 0x80) {
		(void)hw_buf_append_u8(b, (uint8_t)cp);
	} else if (cp < 0x800) {
		(void)hw_buf_append_u8(b, (uint8_t)(0xC0 | (cp >> 6)));
		(void)hw_buf_append_u8(b, (uint8_t)(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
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

static char *cap_jp_string(cap_jparser *jp) {
	if (jp->p >= jp->end || *jp->p != '"') return NULL;
	jp->p++;
	hw_buf b;
	hw_buf_init(&b);
	while (jp->p < jp->end && *jp->p != '"') {
		unsigned char c = (unsigned char)*jp->p++;
		if (c == '\\') {
			if (jp->p >= jp->end) {
				hw_buf_free(&b);
				return NULL;
			}
			char e = *jp->p++;
			switch (e) {
			case '"':
			case '\\':
			case '/':
				(void)hw_buf_append_u8(&b, (uint8_t)e);
				break;
			case 'b':
				(void)hw_buf_append_u8(&b, '\b');
				break;
			case 'f':
				(void)hw_buf_append_u8(&b, '\f');
				break;
			case 'n':
				(void)hw_buf_append_u8(&b, '\n');
				break;
			case 'r':
				(void)hw_buf_append_u8(&b, '\r');
				break;
			case 't':
				(void)hw_buf_append_u8(&b, '\t');
				break;
			case 'u': {
				if (jp->end - jp->p < 4) {
					hw_buf_free(&b);
					return NULL;
				}
				uint32_t u = 0;
				for (int i = 0; i < 4; i++) {
					int h = cap_hex_val(jp->p[i]);
					if (h < 0) {
						hw_buf_free(&b);
						return NULL;
					}
					u = (u << 4) | (uint32_t)h;
				}
				jp->p += 4;
				cap_append_utf8(&b, u);
				break;
			}
			default:
				hw_buf_free(&b);
				return NULL;
			}
		} else {
			(void)hw_buf_append_u8(&b, c);
		}
	}
	if (jp->p >= jp->end || *jp->p != '"') {
		hw_buf_free(&b);
		return NULL;
	}
	jp->p++;
	(void)hw_buf_append_u8(&b, '\0');
	char *out = cap_strdup((const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return out;
}

static cap_jval *cap_jp_val(cap_jparser *jp);

static cap_jval *cap_jp_number(cap_jparser *jp) {
	const char *start = jp->p;
	int has_dot_or_exp = 0;
	if (jp->p < jp->end && *jp->p == '-') jp->p++;
	if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) return NULL;
	while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
	if (jp->p < jp->end && *jp->p == '.') {
		has_dot_or_exp = 1;
		jp->p++;
		if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) return NULL;
		while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
	}
	if (jp->p < jp->end && (*jp->p == 'e' || *jp->p == 'E')) {
		has_dot_or_exp = 1;
		jp->p++;
		if (jp->p < jp->end && (*jp->p == '+' || *jp->p == '-')) jp->p++;
		if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) return NULL;
		while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
	}
	size_t len = (size_t)(jp->p - start);
	char *tmp = cap_strndup(start, len);
	if (!tmp) return NULL;
	cap_jval *v = cap_jnew(CAP_J_NUM);
	if (!v) {
		free(tmp);
		return NULL;
	}
	errno = 0;
	v->num = strtod(tmp, NULL);
	if (!has_dot_or_exp) {
		char *endp = NULL;
		errno = 0;
		long long iv = strtoll(tmp, &endp, 10);
		if (errno == 0 && endp && *endp == '\0') {
			v->is_int = 1;
			v->ival = (int64_t)iv;
		}
	}
	free(tmp);
	return v;
}

static cap_jval *cap_jp_val(cap_jparser *jp) {
	if (jp->depth >= HW_CAPTCHA_JSON_MAXDEPTH) return NULL;
	cap_jp_ws(jp);
	if (jp->p >= jp->end) return NULL;
	char c = *jp->p;
	if (c == 'n' && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
		jp->p += 4;
		return cap_jnew(CAP_J_NULL);
	}
	if (c == 't' && jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
		jp->p += 4;
		cap_jval *v = cap_jnew(CAP_J_BOOL);
		if (v) v->b = 1;
		return v;
	}
	if (c == 'f' && jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
		jp->p += 5;
		cap_jval *v = cap_jnew(CAP_J_BOOL);
		if (v) v->b = 0;
		return v;
	}
	if (c == '"') {
		char *s = cap_jp_string(jp);
		if (!s) return NULL;
		cap_jval *v = cap_jnew(CAP_J_STR);
		if (!v) {
			free(s);
			return NULL;
		}
		v->str = s;
		return v;
	}
	if (c == '-' || isdigit((unsigned char)c)) {
		return cap_jp_number(jp);
	}
	if (c == '[') {
		jp->depth++;
		jp->p++;
		cap_jval *arr = cap_jnew(CAP_J_ARR);
		if (!arr) {
			jp->depth--;
			return NULL;
		}
		cap_jp_ws(jp);
		if (jp->p < jp->end && *jp->p == ']') {
			jp->p++;
			jp->depth--;
			return arr;
		}
		for (;;) {
			cap_jval *elem = cap_jp_val(jp);
			if (!elem) {
				cap_jfree(arr);
				jp->depth--;
				return NULL;
			}
			(void)cap_jarr_push(arr, elem);
			cap_jp_ws(jp);
			if (jp->p < jp->end && *jp->p == ',') {
				jp->p++;
				continue;
			}
			if (jp->p < jp->end && *jp->p == ']') {
				jp->p++;
				jp->depth--;
				return arr;
			}
			cap_jfree(arr);
			jp->depth--;
			return NULL;
		}
	}
	if (c == '{') {
		jp->depth++;
		jp->p++;
		cap_jval *obj = cap_jnew(CAP_J_OBJ);
		if (!obj) {
			jp->depth--;
			return NULL;
		}
		cap_jp_ws(jp);
		if (jp->p < jp->end && *jp->p == '}') {
			jp->p++;
			jp->depth--;
			return obj;
		}
		for (;;) {
			cap_jp_ws(jp);
			char *k = cap_jp_string(jp);
			if (!k) {
				cap_jfree(obj);
				jp->depth--;
				return NULL;
			}
			cap_jp_ws(jp);
			if (jp->p >= jp->end || *jp->p != ':') {
				free(k);
				cap_jfree(obj);
				jp->depth--;
				return NULL;
			}
			jp->p++;
			cap_jval *val = cap_jp_val(jp);
			if (!val) {
				free(k);
				cap_jfree(obj);
				jp->depth--;
				return NULL;
			}
			(void)cap_jobj_set(obj, k, val);
			free(k);
			cap_jp_ws(jp);
			if (jp->p < jp->end && *jp->p == ',') {
				jp->p++;
				continue;
			}
			if (jp->p < jp->end && *jp->p == '}') {
				jp->p++;
				jp->depth--;
				return obj;
			}
			cap_jfree(obj);
			jp->depth--;
			return NULL;
		}
	}
	return NULL;
}

static cap_jval *cap_jparse(const char *s, size_t len) {
	if (!s) return NULL;
	cap_jparser jp = {s, s + len, 0};
	cap_jval *v = cap_jp_val(&jp);
	if (!v) return NULL;
	cap_jp_ws(&jp);
	if (jp.p != jp.end) {
		cap_jfree(v);
		return NULL;
	}
	return v;
}

static cap_jval *cap_jparse_cstr(const char *s) {
	if (!s || !s[0]) return cap_jnew(CAP_J_OBJ);
	return cap_jparse(s, strlen(s));
}

static int cap_j_is_safe_int(const cap_jval *v, int64_t *out) {
	if (!v || v->type != CAP_J_NUM) return 0;
	if (v->is_int) {
		if (v->ival < -9007199254740991LL || v->ival > 9007199254740991LL) return 0;
		if (out) *out = v->ival;
		return 1;
	}
	if (!isfinite(v->num) || floor(v->num) != v->num) return 0;
	if (fabs(v->num) > 9007199254740991.0) return 0;
	if (out) *out = (int64_t)v->num;
	return 1;
}

static double cap_j_to_double(const cap_jval *v, double def_val) {
	if (!v) return def_val;
	if (v->type == CAP_J_NUM && isfinite(v->num)) return v->num;
	if (v->type == CAP_J_STR && v->str) {
		char *endp = NULL;
		double d = strtod(v->str, &endp);
		if (endp && endp != v->str && isfinite(d)) return d;
	}
	return def_val;
}

static const char *cap_j_to_cstr(const cap_jval *v, const char *def_val) {
	if (v && v->type == CAP_J_STR && v->str) return v->str;
	return def_val;
}

// ---- Privacy invariant -----------------------------------------------------------------------

static int cap_key_in_list(const char *norm, const char *const *list, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (strcmp(norm, list[i]) == 0) return 1;
	}
	return 0;
}

static int cap_is_forbidden_key(const char *key, int challenge_mode) {
	char norm[128];
	cap_normalize_key(key, norm, sizeof(norm));
	if (cap_key_in_list(norm, CAP_FORBIDDEN_KEYS, CAP_FORBIDDEN_KEYS_N)) return 1;
	if (challenge_mode && cap_key_in_list(norm, CAP_CHALLENGE_FORBIDDEN_KEYS, CAP_CHALLENGE_FORBIDDEN_KEYS_N)) return 1;
	return 0;
}

static void cap_strip_forbidden_inplace(cap_jval *v, int challenge_mode) {
	if (!v) return;
	if (v->type == CAP_J_ARR) {
		for (size_t i = 0; i < v->arr_len; i++) cap_strip_forbidden_inplace(v->arr[i], challenge_mode);
		return;
	}
	if (v->type != CAP_J_OBJ) return;
	size_t w = 0;
	for (size_t i = 0; i < v->obj_len; i++) {
		if (cap_is_forbidden_key(v->obj[i].key, challenge_mode)) {
			free(v->obj[i].key);
			cap_jfree(v->obj[i].val);
			continue;
		}
		cap_strip_forbidden_inplace(v->obj[i].val, challenge_mode);
		v->obj[w++] = v->obj[i];
	}
	v->obj_len = w;
}

static int cap_assert_privacy_walk_impl(const cap_jval *v, int challenge_mode, const char *forbidden_secret) {
	if (!v) return 0;
	if (v->type == CAP_J_STR) {
		if (forbidden_secret && v->str && strstr(v->str, forbidden_secret)) {
			return -1;
		}
		return 0;
	}
	if (v->type == CAP_J_ARR) {
		for (size_t i = 0; i < v->arr_len; i++) {
			if (cap_assert_privacy_walk_impl(v->arr[i], challenge_mode, forbidden_secret) != 0) return -1;
		}
		return 0;
	}
	if (v->type == CAP_J_OBJ) {
		for (size_t i = 0; i < v->obj_len; i++) {
			if (cap_is_forbidden_key(v->obj[i].key, challenge_mode)) return -1;
			if (cap_assert_privacy_walk_impl(v->obj[i].val, challenge_mode, forbidden_secret) != 0) return -1;
		}
	}
	return 0;
}

static int cap_assert_privacy_walk(const cap_jval *v, int challenge_mode, const char *forbidden_secret) {
	const char *needle = (forbidden_secret && strlen(forbidden_secret) >= 6) ? forbidden_secret : NULL;
	return cap_assert_privacy_walk_impl(v, challenge_mode, needle);
}

// ---- Loopback HTTP / Unix socket client ------------------------------------------------------

typedef struct {
	int is_unix;
	char socket_path[256];
	char host[128];
	char port[16];
	char base_path[256];
	char display[320];
} cap_endpoint;

static int cap_is_loopback_host(const char *host) {
	if (!host || !host[0]) return 0;
	char lo[128];
	size_t n = strlen(host);
	if (n >= sizeof(lo)) return 0;
	for (size_t i = 0; i < n; i++) lo[i] = (char)tolower((unsigned char)host[i]);
	lo[n] = '\0';
	return strcmp(lo, "127.0.0.1") == 0 || strcmp(lo, "localhost") == 0 || strcmp(lo, "::1") == 0 ||
	       strcmp(lo, "[::1]") == 0;
}

static int cap_resolve_endpoint(cap_endpoint *ep, char *err_buf, size_t err_cap) {
	memset(ep, 0, sizeof(*ep));
	const char *sock_env = getenv("HW_CAPTCHA_SOCKET");
	if (sock_env && sock_env[0]) {
		char tmp[256];
		snprintf(tmp, sizeof(tmp), "%s", sock_env);
		cap_trim_inplace(tmp);
		if (!tmp[0]) {
			snprintf(err_buf, err_cap, "Invalid unix socket path");
			return -1;
		}
		ep->is_unix = 1;
		snprintf(ep->socket_path, sizeof(ep->socket_path), "%s", tmp);
		snprintf(ep->display, sizeof(ep->display), "unix://%s", tmp);
		return 0;
	}

	const char *url_env = getenv("HW_CAPTCHA_URL");
	char raw[512];
	snprintf(raw, sizeof(raw), "%s", (url_env && url_env[0]) ? url_env : HW_CAPTCHA_DEFAULT_URL);
	cap_trim_inplace(raw);

	const char *scheme_end = strstr(raw, "://");
	if (!scheme_end) {
		snprintf(err_buf, err_cap, "Invalid captcha service URL '%.120s': expected loopback http://127.0.0.1:<port>",
		         raw);
		return -1;
	}
	size_t scheme_len = (size_t)(scheme_end - raw);
	if (scheme_len != 4 || strncasecmp(raw, "http", 4) != 0) {
		snprintf(err_buf, err_cap,
		         "Refusing non-HTTP captcha service URL '%.120s': only loopback http:// or unix socket is allowed",
		         raw);
		return -1;
	}

	const char *auth = scheme_end + 3;
	const char *path_start = strchr(auth, '/');
	size_t auth_len = path_start ? (size_t)(path_start - auth) : strlen(auth);
	if (auth_len == 0 || auth_len >= 160) {
		snprintf(err_buf, err_cap, "Invalid captcha service URL '%.120s': expected loopback http://127.0.0.1:<port>",
		         raw);
		return -1;
	}

	char authority[160];
	memcpy(authority, auth, auth_len);
	authority[auth_len] = '\0';

	if (authority[0] == '[') {
		char *rb = strchr(authority, ']');
		if (!rb) {
			snprintf(err_buf, err_cap,
			         "Invalid captcha service URL '%.120s': expected loopback http://127.0.0.1:<port>", raw);
			return -1;
		}
		size_t hlen = (size_t)(rb - authority + 1);
		if (hlen >= sizeof(ep->host)) hlen = sizeof(ep->host) - 1;
		memcpy(ep->host, authority, hlen);
		ep->host[hlen] = '\0';
		if (rb[1] == ':') {
			snprintf(ep->port, sizeof(ep->port), "%.15s", rb + 2);
		} else {
			snprintf(ep->port, sizeof(ep->port), "80");
		}
	} else {
		char *colon = strchr(authority, ':');
		if (colon) {
			*colon = '\0';
			snprintf(ep->host, sizeof(ep->host), "%.127s", authority);
			snprintf(ep->port, sizeof(ep->port), "%.15s", colon + 1);
		} else {
			snprintf(ep->host, sizeof(ep->host), "%.127s", authority);
			snprintf(ep->port, sizeof(ep->port), "80");
		}
	}

	if (!cap_is_loopback_host(ep->host)) {
		snprintf(err_buf, err_cap,
		         "Refusing non-loopback captcha service host '%.127s': corpus control must stay on 127.0.0.1/localhost",
		         ep->host);
		return -1;
	}

	if (path_start) {
		snprintf(ep->base_path, sizeof(ep->base_path), "%.255s", path_start);
		size_t blen = strlen(ep->base_path);
		while (blen > 0 && ep->base_path[blen - 1] == '/') ep->base_path[--blen] = '\0';
	}

	snprintf(ep->display, sizeof(ep->display), "%.319s", raw);
	size_t dlen = strlen(ep->display);
	while (dlen > 0 && ep->display[dlen - 1] == '/') ep->display[--dlen] = '\0';
	return 0;
}

typedef struct {
	int status;
	char content_type[128];
	uint8_t *body;
	size_t body_len;
	cap_jval *json;
} cap_http_resp;

static void cap_http_resp_free(cap_http_resp *r) {
	free(r->body);
	r->body = NULL;
	r->body_len = 0;
	cap_jfree(r->json);
	r->json = NULL;
}

static int cap_wait_fd(int fd, short events, int timeout_ms) {
	struct pollfd pfd;
	pfd.fd = fd;
	pfd.events = events;
	pfd.revents = 0;
	for (;;) {
		int rc = poll(&pfd, 1, timeout_ms);
		if (rc < 0 && errno == EINTR) continue;
		if (rc == 0) {
			errno = ETIMEDOUT;
			return -1;
		}
		return rc;
	}
}

static int cap_connect_endpoint(const cap_endpoint *ep, int timeout_ms, int *is_conn_err, char *err_buf,
                                size_t err_cap) {
	*is_conn_err = 0;
	if (ep->is_unix) {
		int fd = socket(AF_UNIX, SOCK_STREAM, 0);
		if (fd < 0) {
			*is_conn_err = 1;
			snprintf(err_buf, err_cap, "%s", strerror(errno));
			return -1;
		}
		struct sockaddr_un addr;
		memset(&addr, 0, sizeof(addr));
		addr.sun_family = AF_UNIX;
		size_t sp_len = strlen(ep->socket_path);
		if (sp_len >= sizeof(addr.sun_path)) {
			close(fd);
			snprintf(err_buf, err_cap, "unix socket path too long");
			return -1;
		}
		// Checked length above guarantees fail-closed behavior instead of silent truncation.
		memcpy(addr.sun_path, ep->socket_path, sp_len + 1);
		if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
			int e = errno;
			close(fd);
			*is_conn_err = (e == ECONNREFUSED || e == ENOENT || e == ETIMEDOUT || e == ECONNRESET);
			snprintf(err_buf, err_cap, "%s",
			         e == ECONNREFUSED ? "ECONNREFUSED" : (e == ENOENT ? "ENOENT" : strerror(e)));
			return -1;
		}
		return fd;
	}

	char clean_host[128];
	if (ep->host[0] == '[') {
		size_t n = strlen(ep->host);
		if (n >= 2) {
			memcpy(clean_host, ep->host + 1, n - 2);
			clean_host[n - 2] = '\0';
		} else {
			clean_host[0] = '\0';
		}
	} else {
		snprintf(clean_host, sizeof(clean_host), "%s", ep->host);
	}

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;

	struct addrinfo *res = NULL;
	int gai = getaddrinfo(clean_host, ep->port, &hints, &res);
	if (gai != 0) {
		*is_conn_err = 1;
		snprintf(err_buf, err_cap, "%s", gai_strerror(gai));
		return -1;
	}

	int last_errno = ECONNREFUSED;
	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (s < 0) {
			last_errno = errno;
			continue;
		}
		int fl = fcntl(s, F_GETFL, 0);
		if (fl >= 0) (void)fcntl(s, F_SETFL, fl | O_NONBLOCK);
		int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
		if (rc == 0) {
			fd = s;
			break;
		}
		if (errno == EINPROGRESS) {
			if (cap_wait_fd(s, POLLOUT, timeout_ms) > 0) {
				int so_err = 0;
				socklen_t so_len = sizeof(so_err);
				if (getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &so_len) == 0 && so_err == 0) {
					fd = s;
					break;
				}
				last_errno = so_err ? so_err : ECONNREFUSED;
			} else {
				last_errno = errno;
			}
		} else {
			last_errno = errno;
		}
		close(s);
	}
	freeaddrinfo(res);
	if (fd < 0) {
		*is_conn_err = (last_errno == ECONNREFUSED || last_errno == ENOENT || last_errno == ECONNRESET ||
		                last_errno == ETIMEDOUT || last_errno == EHOSTUNREACH || last_errno == ENETUNREACH);
		snprintf(err_buf, err_cap, "%s",
		         last_errno == ECONNREFUSED ? "ECONNREFUSED"
		                                    : (last_errno == ETIMEDOUT ? "ETIMEDOUT" : strerror(last_errno)));
	}
	return fd;
}

static int cap_send_all(int fd, const void *buf, size_t len, int timeout_ms) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		if (cap_wait_fd(fd, POLLOUT, timeout_ms) <= 0) return -1;
		ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
			return -1;
		}
		if (n == 0) return -1;
		off += (size_t)n;
	}
	return 0;
}

static int cap_decode_chunked(const uint8_t *in, size_t len, uint8_t **out_buf, size_t *out_len) {
	hw_buf b;
	hw_buf_init(&b);
	size_t pos = 0;
	while (pos < len) {
		const uint8_t *nl = (const uint8_t *)memchr(in + pos, '\n', len - pos);
		if (!nl) {
			hw_buf_free(&b);
			return -1;
		}
		size_t line_len = (size_t)(nl - (in + pos));
		char line[64];
		if (line_len >= sizeof(line)) {
			hw_buf_free(&b);
			return -1;
		}
		memcpy(line, in + pos, line_len);
		line[line_len] = '\0';
		char *semi = strchr(line, ';');
		if (semi) *semi = '\0';
		unsigned long chunk_sz = strtoul(line, NULL, 16);
		pos = (size_t)(nl - in) + 1;
		if (chunk_sz == 0) break;
		if (pos + chunk_sz > len || hw_buf_avail(&b) + chunk_sz > HW_CAPTCHA_MAX_RESP) {
			hw_buf_free(&b);
			return -1;
		}
		if (hw_buf_append(&b, in + pos, chunk_sz) != 0) {
			hw_buf_free(&b);
			return -1;
		}
		pos += chunk_sz;
		if (pos < len && in[pos] == '\r') pos++;
		if (pos < len && in[pos] == '\n') pos++;
	}
	size_t n = hw_buf_avail(&b);
	uint8_t *buf = (uint8_t *)malloc(n + 1);
	if (!buf) {
		hw_buf_free(&b);
		return -1;
	}
	if (n > 0) memcpy(buf, hw_buf_head(&b), n);
	buf[n] = '\0';
	hw_buf_free(&b);
	*out_buf = buf;
	*out_len = n;
	return 0;
}

static int cap_http_call(const cap_endpoint *ep, const char *method, const char *req_path, const char *json_body,
                         cap_http_resp *resp, int *is_conn_err, char *err_buf, size_t err_cap) {
	memset(resp, 0, sizeof(*resp));
	*is_conn_err = 0;

	int fd = cap_connect_endpoint(ep, HW_CAPTCHA_TIMEOUT_MS, is_conn_err, err_buf, err_cap);
	if (fd < 0) return -1;

	hw_buf req;
	hw_buf_init(&req);
	size_t body_len = json_body ? strlen(json_body) : 0;
	char full_path[512];
	snprintf(full_path, sizeof(full_path), "%s%s", ep->base_path, req_path);
	char host_hdr[192];
	if (ep->is_unix) {
		snprintf(host_hdr, sizeof(host_hdr), "localhost");
	} else {
		snprintf(host_hdr, sizeof(host_hdr), "%s:%s", ep->host, ep->port);
	}
	cap_buf_printf(&req,
	               "%s %s HTTP/1.1\r\n"
	               "Host: %s\r\n"
	               "Accept: application/json, image/png;q=0.9\r\n"
	               "User-Agent: holywisp-captcha-mcp/1.0\r\n"
	               "Connection: close\r\n",
	               method, full_path, host_hdr);
	if (json_body) {
		cap_buf_printf(&req, "Content-Type: application/json\r\nContent-Length: %zu\r\n", body_len);
	}
	cap_buf_puts(&req, "\r\n");
	if (body_len > 0) {
		(void)hw_buf_append(&req, json_body, body_len);
	}

	if (cap_send_all(fd, hw_buf_head(&req), hw_buf_avail(&req), HW_CAPTCHA_TIMEOUT_MS) != 0) {
		int e = errno;
		hw_buf_free(&req);
		close(fd);
		*is_conn_err = (e == ECONNRESET || e == EPIPE || e == ETIMEDOUT);
		snprintf(err_buf, err_cap, "%s", e == ETIMEDOUT ? "ETIMEDOUT" : strerror(e));
		return -1;
	}
	hw_buf_free(&req);

	hw_buf raw;
	hw_buf_init(&raw);
	uint8_t tmp[16384];
	for (;;) {
		int pr = cap_wait_fd(fd, POLLIN, HW_CAPTCHA_TIMEOUT_MS);
		if (pr <= 0) {
			int e = errno;
			hw_buf_free(&raw);
			close(fd);
			*is_conn_err = (e == ETIMEDOUT || e == ECONNRESET);
			snprintf(err_buf, err_cap, "%s", e == ETIMEDOUT ? "ETIMEDOUT" : strerror(e));
			return -1;
		}
		ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
		if (n < 0) {
			if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
			int e = errno;
			hw_buf_free(&raw);
			close(fd);
			*is_conn_err = (e == ECONNRESET || e == ETIMEDOUT);
			snprintf(err_buf, err_cap, "%s", strerror(e));
			return -1;
		}
		if (n == 0) break;
		if (hw_buf_avail(&raw) + (size_t)n > HW_CAPTCHA_MAX_RESP) {
			hw_buf_free(&raw);
			close(fd);
			snprintf(err_buf, err_cap, "response exceeded max size");
			return -1;
		}
		if (hw_buf_append(&raw, tmp, (size_t)n) != 0) {
			hw_buf_free(&raw);
			close(fd);
			snprintf(err_buf, err_cap, "out of memory");
			return -1;
		}
	}
	close(fd);

	const uint8_t *data = hw_buf_head(&raw);
	size_t dlen = hw_buf_avail(&raw);
	const uint8_t *hdr_end = NULL;
	size_t sep_len = 0;
	for (size_t i = 0; i + 3 < dlen; i++) {
		if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
			hdr_end = data + i;
			sep_len = 4;
			break;
		}
	}
	if (!hdr_end) {
		hw_buf_free(&raw);
		snprintf(err_buf, err_cap, "malformed HTTP response");
		return -1;
	}

	size_t hdr_len = (size_t)(hdr_end - data);
	char *hdr = cap_strndup((const char *)data, hdr_len);
	if (!hdr) {
		hw_buf_free(&raw);
		snprintf(err_buf, err_cap, "out of memory");
		return -1;
	}

	// Parse status line.
	const char *sp = strchr(hdr, ' ');
	if (sp) resp->status = (int)strtol(sp + 1, NULL, 10);

	int is_chunked = 0;
	char *line = hdr;
	while (line && *line) {
		char *nl = strstr(line, "\r\n");
		if (nl) *nl = '\0';
		if (strncasecmp(line, "Content-Type:", 13) == 0) {
			char *val = line + 13;
			while (*val == ' ' || *val == '\t') val++;
			snprintf(resp->content_type, sizeof(resp->content_type), "%s", val);
		} else if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
			if (strstr(line + 18, "chunked") || strstr(line + 18, "CHUNKED")) {
				is_chunked = 1;
			}
		}
		line = nl ? nl + 2 : NULL;
	}
	free(hdr);

	const uint8_t *body_start = hdr_end + sep_len;
	size_t raw_body_len = dlen - (size_t)(body_start - data);
	if (is_chunked) {
		if (cap_decode_chunked(body_start, raw_body_len, &resp->body, &resp->body_len) != 0) {
			hw_buf_free(&raw);
			snprintf(err_buf, err_cap, "invalid chunked response");
			return -1;
		}
	} else {
		resp->body = (uint8_t *)malloc(raw_body_len + 1);
		if (!resp->body) {
			hw_buf_free(&raw);
			snprintf(err_buf, err_cap, "out of memory");
			return -1;
		}
		if (raw_body_len > 0) memcpy(resp->body, body_start, raw_body_len);
		resp->body[raw_body_len] = '\0';
		resp->body_len = raw_body_len;
	}
	hw_buf_free(&raw);

	int is_png_ct = strstr(resp->content_type, "image/png") != NULL;
	int is_json_ct = strstr(resp->content_type, "application/json") != NULL;
	if (is_json_ct || (!is_png_ct && resp->body_len > 0 && resp->body[0] == '{')) {
		resp->json = cap_jparse((const char *)resp->body, resp->body_len);
	}
	return 0;
}

// ---- Audit store & export rate limiter -------------------------------------------------------

typedef struct {
	char key[64];
	int64_t count;
} cap_kv_count;

typedef struct {
	char id[128];
	char family[32];
	int difficulty;
	int64_t created_ms;
	int64_t expires_ms;
} cap_pending_rec;

typedef struct {
	int64_t ts;
	int64_t pool_depth;
	int64_t low_watermark;
	double rate;
	char mode[32];
} cap_status_sample;

typedef struct {
	pthread_mutex_t mu;
	int initialized;
	cap_kv_count class_counts[64];
	size_t class_counts_n;
	cap_kv_count diff_counts[32];
	size_t diff_counts_n;
	cap_pending_rec pending[HW_CAPTCHA_MAX_PENDING];
	size_t pending_n;
	cap_status_sample samples[HW_CAPTCHA_MAX_SAMPLES];
	size_t samples_n;
	int64_t pool_ts[HW_CAPTCHA_MAX_POOL_TS];
	size_t pool_ts_n;
	int64_t export_ts[HW_CAPTCHA_RATE_MAX * 2];
	size_t export_ts_n;
} cap_state;

static cap_state g_cap = {.mu = PTHREAD_MUTEX_INITIALIZER};

static void cap_state_init_locked(void) {
	if (g_cap.initialized) return;
	g_cap.class_counts_n = 0;
	for (size_t i = 0; i < CAP_KNOWN_CLASSES_N; i++) {
		snprintf(g_cap.class_counts[g_cap.class_counts_n].key, sizeof(g_cap.class_counts[0].key), "%s",
		         CAP_KNOWN_CLASSES[i]);
		g_cap.class_counts[g_cap.class_counts_n].count = 0;
		g_cap.class_counts_n++;
	}
	g_cap.diff_counts_n = 0;
	g_cap.pending_n = 0;
	g_cap.samples_n = 0;
	g_cap.pool_ts_n = 0;
	g_cap.export_ts_n = 0;
	g_cap.initialized = 1;
}

void hw_ops_captcha_reset_state(void) {
	pthread_mutex_lock(&g_cap.mu);
	g_cap.initialized = 0;
	cap_state_init_locked();
	pthread_mutex_unlock(&g_cap.mu);
}

static void cap_inc_kv(cap_kv_count *arr, size_t *n, size_t max_n, const char *key) {
	for (size_t i = 0; i < *n; i++) {
		if (strcmp(arr[i].key, key) == 0) {
			arr[i].count++;
			return;
		}
	}
	if (*n < max_n) {
		snprintf(arr[*n].key, sizeof(arr[0].key), "%s", key);
		arr[*n].count = 1;
		(*n)++;
	}
}

static void cap_prune_pending_locked(int64_t now) {
	size_t w = 0;
	for (size_t i = 0; i < g_cap.pending_n; i++) {
		if (g_cap.pending[i].expires_ms > now) {
			g_cap.pending[w++] = g_cap.pending[i];
		}
	}
	g_cap.pending_n = w;
}

static void cap_record_status_sample(int64_t pool_depth, int64_t low_wm, double rate, const char *mode) {
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	if (g_cap.samples_n == HW_CAPTCHA_MAX_SAMPLES) {
		memmove(&g_cap.samples[0], &g_cap.samples[1], (HW_CAPTCHA_MAX_SAMPLES - 1) * sizeof(g_cap.samples[0]));
		g_cap.samples_n--;
	}
	cap_status_sample *s = &g_cap.samples[g_cap.samples_n++];
	s->ts = cap_now_ms();
	s->pool_depth = pool_depth;
	s->low_watermark = low_wm;
	s->rate = rate;
	snprintf(s->mode, sizeof(s->mode), "%s", (mode && mode[0]) ? mode : "unknown");
	pthread_mutex_unlock(&g_cap.mu);
}

static void cap_record_generated_tile(const char *cls, int64_t diff) {
	int64_t now = cap_now_ms();
	char diff_key[32];
	snprintf(diff_key, sizeof(diff_key), "%lld", (long long)diff);
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	cap_inc_kv(g_cap.class_counts, &g_cap.class_counts_n, 64, (cls && cls[0]) ? cls : "unknown");
	cap_inc_kv(g_cap.diff_counts, &g_cap.diff_counts_n, 32, diff_key);
	if (g_cap.pool_ts_n == HW_CAPTCHA_MAX_POOL_TS) {
		memmove(&g_cap.pool_ts[0], &g_cap.pool_ts[1], (HW_CAPTCHA_MAX_POOL_TS - 1) * sizeof(g_cap.pool_ts[0]));
		g_cap.pool_ts_n--;
	}
	g_cap.pool_ts[g_cap.pool_ts_n++] = now;
	pthread_mutex_unlock(&g_cap.mu);
}

static void cap_record_challenge_created(const char *id, const char *family, int difficulty, int64_t expires_ms) {
	if (!id || !id[0]) return;
	int64_t now = cap_now_ms();
	if (expires_ms <= 0) expires_ms = now + 120000LL;
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	cap_prune_pending_locked(now);
	int found = 0;
	for (size_t i = 0; i < g_cap.pending_n; i++) {
		if (strcmp(g_cap.pending[i].id, id) == 0) {
			snprintf(g_cap.pending[i].family, sizeof(g_cap.pending[i].family), "%s", family ? family : "unknown");
			g_cap.pending[i].difficulty = difficulty;
			g_cap.pending[i].created_ms = now;
			g_cap.pending[i].expires_ms = expires_ms;
			found = 1;
			break;
		}
	}
	if (!found) {
		if (g_cap.pending_n == HW_CAPTCHA_MAX_PENDING) {
			memmove(&g_cap.pending[0], &g_cap.pending[1], (HW_CAPTCHA_MAX_PENDING - 1) * sizeof(g_cap.pending[0]));
			g_cap.pending_n--;
		}
		cap_pending_rec *r = &g_cap.pending[g_cap.pending_n++];
		snprintf(r->id, sizeof(r->id), "%s", id);
		snprintf(r->family, sizeof(r->family), "%s", family ? family : "unknown");
		r->difficulty = difficulty;
		r->created_ms = now;
		r->expires_ms = expires_ms;
	}
	pthread_mutex_unlock(&g_cap.mu);
}

static void cap_record_challenge_resolved(const char *id) {
	if (!id || !id[0]) return;
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	for (size_t i = 0; i < g_cap.pending_n; i++) {
		if (strcmp(g_cap.pending[i].id, id) == 0) {
			g_cap.pending[i] = g_cap.pending[g_cap.pending_n - 1];
			g_cap.pending_n--;
			break;
		}
	}
	pthread_mutex_unlock(&g_cap.mu);
}

static int cap_rate_check_and_consume(int *remaining_out, int64_t *retry_after_out) {
	int64_t now = cap_now_ms();
	int64_t cutoff = now - HW_CAPTCHA_RATE_WIN_MS;
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	size_t w = 0;
	for (size_t i = 0; i < g_cap.export_ts_n; i++) {
		if (g_cap.export_ts[i] > cutoff) {
			g_cap.export_ts[w++] = g_cap.export_ts[i];
		}
	}
	g_cap.export_ts_n = w;
	if ((int)g_cap.export_ts_n >= HW_CAPTCHA_RATE_MAX) {
		int64_t oldest = g_cap.export_ts[0];
		int64_t retry = oldest + HW_CAPTCHA_RATE_WIN_MS - now;
		if (retry < 1) retry = 1;
		if (remaining_out) *remaining_out = 0;
		if (retry_after_out) *retry_after_out = retry;
		pthread_mutex_unlock(&g_cap.mu);
		return 0;
	}
	g_cap.export_ts[g_cap.export_ts_n++] = now;
	if (remaining_out) *remaining_out = HW_CAPTCHA_RATE_MAX - (int)g_cap.export_ts_n;
	if (retry_after_out) *retry_after_out = 0;
	pthread_mutex_unlock(&g_cap.mu);
	return 1;
}

// ---- Minimal Base64 decoder & uncompressed PNG encoder ---------------------------------------

static int cap_b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static uint8_t *cap_b64_decode(const char *s, size_t *out_len) {
	if (!s) return NULL;
	size_t slen = strlen(s);
	uint8_t *buf = (uint8_t *)malloc((slen * 3) / 4 + 4);
	if (!buf) return NULL;
	size_t o = 0;
	int val = 0;
	int valb = -8;
	for (size_t i = 0; i < slen; i++) {
		unsigned char c = (unsigned char)s[i];
		if (isspace(c)) continue;
		if (c == '=') break;
		int d = cap_b64_val(c);
		if (d < 0) continue;
		val = (val << 6) + d;
		valb += 6;
		if (valb >= 0) {
			buf[o++] = (uint8_t)((val >> valb) & 0xFF);
			valb -= 8;
		}
	}
	*out_len = o;
	return buf;
}

static int cap_is_png(const uint8_t *buf, size_t len) {
	static const uint8_t sig[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
	return buf && len >= 8 && memcmp(buf, sig, 8) == 0;
}

static uint32_t cap_crc32(const uint8_t *data, size_t len) {
	uint32_t crc = 0xFFFFFFFFU;
	for (size_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int k = 0; k < 8; k++) {
			crc = (crc & 1U) ? (0xEDB88320U ^ (crc >> 1)) : (crc >> 1);
		}
	}
	return crc ^ 0xFFFFFFFFU;
}

static uint32_t cap_adler32(const uint8_t *data, size_t len) {
	uint32_t s1 = 1U;
	uint32_t s2 = 0U;
	for (size_t i = 0; i < len; i++) {
		s1 = (s1 + data[i]) % 65521U;
		s2 = (s2 + s1) % 65521U;
	}
	return (s2 << 16) | s1;
}

static void cap_put_be32(hw_buf *b, uint32_t v) {
	uint8_t tmp[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
	(void)hw_buf_append(b, tmp, 4);
}

static void cap_png_chunk(hw_buf *b, const char type[4], const uint8_t *data, size_t len) {
	cap_put_be32(b, (uint32_t)len);
	size_t type_off = hw_buf_avail(b);
	(void)hw_buf_append(b, type, 4);
	if (len > 0) (void)hw_buf_append(b, data, len);
	uint32_t crc = cap_crc32(hw_buf_head(b) + type_off, 4 + len);
	cap_put_be32(b, crc);
}

static uint8_t *cap_encode_rgba_png(const uint8_t *rgba, size_t rgba_len, int width, int height, size_t *out_len) {
	if (width <= 0 || height <= 0) return NULL;
	size_t stride = (size_t)width * 4U;
	if (rgba_len < stride * (size_t)height) return NULL;
	size_t raw_len = (stride + 1U) * (size_t)height;
	uint8_t *raw = (uint8_t *)malloc(raw_len);
	if (!raw) return NULL;
	for (int y = 0; y < height; y++) {
		raw[(size_t)y * (stride + 1U)] = 0;
		memcpy(raw + (size_t)y * (stride + 1U) + 1U, rgba + (size_t)y * stride, stride);
	}

	// Build stored-block zlib stream (no external zlib dependency required).
	hw_buf zbuf;
	hw_buf_init(&zbuf);
	uint8_t zhdr[2] = {0x78, 0x01};
	(void)hw_buf_append(&zbuf, zhdr, 2);
	size_t pos = 0;
	while (pos < raw_len) {
		size_t chunk = raw_len - pos;
		if (chunk > 65535U) chunk = 65535U;
		uint8_t final_b = (pos + chunk == raw_len) ? 0x01 : 0x00;
		uint16_t clen = (uint16_t)chunk;
		uint16_t nlen = (uint16_t)(~clen);
		uint8_t bhdr[5] = {final_b, (uint8_t)(clen & 0xFF), (uint8_t)(clen >> 8), (uint8_t)(nlen & 0xFF),
		                   (uint8_t)(nlen >> 8)};
		(void)hw_buf_append(&zbuf, bhdr, 5);
		(void)hw_buf_append(&zbuf, raw + pos, chunk);
		pos += chunk;
	}
	cap_put_be32(&zbuf, cap_adler32(raw, raw_len));
	free(raw);

	hw_buf png;
	hw_buf_init(&png);
	static const uint8_t sig[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
	(void)hw_buf_append(&png, sig, 8);
	uint8_t ihdr[13] = {(uint8_t)(width >> 24),
	                    (uint8_t)(width >> 16),
	                    (uint8_t)(width >> 8),
	                    (uint8_t)width,
	                    (uint8_t)(height >> 24),
	                    (uint8_t)(height >> 16),
	                    (uint8_t)(height >> 8),
	                    (uint8_t)height,
	                    8,
	                    6,
	                    0,
	                    0,
	                    0};
	cap_png_chunk(&png, "IHDR", ihdr, sizeof(ihdr));
	cap_png_chunk(&png, "IDAT", hw_buf_head(&zbuf), hw_buf_avail(&zbuf));
	cap_png_chunk(&png, "IEND", NULL, 0);
	hw_buf_free(&zbuf);

	size_t plen = hw_buf_avail(&png);
	uint8_t *out = (uint8_t *)malloc(plen);
	if (!out) {
		hw_buf_free(&png);
		return NULL;
	}
	memcpy(out, hw_buf_head(&png), plen);
	hw_buf_free(&png);
	*out_len = plen;
	return out;
}

static int cap_write_private_sheet(const uint8_t *png, size_t len, char *path_out, size_t path_cap, char *err_buf,
                                   size_t err_cap) {
	if (!cap_is_png(png, len)) {
		snprintf(err_buf, err_cap, "Refusing to write non-PNG buffer as review sheet");
		return -1;
	}
	const char *tmpdir = getenv("TMPDIR");
	if (!tmpdir || !tmpdir[0]) tmpdir = "/tmp";
	char root[256];
	snprintf(root, sizeof(root), "%s", tmpdir);
	size_t rlen = strlen(root);
	while (rlen > 1 && root[rlen - 1] == '/') root[--rlen] = '\0';

	for (size_t i = 0; i < CAP_WEB_SERVABLE_PREFIXES_N; i++) {
		const char *p = CAP_WEB_SERVABLE_PREFIXES[i];
		size_t plen = strlen(p);
		if (strcmp(root, p) == 0 || (strncmp(root, p, plen) == 0 && root[plen] == '/')) {
			snprintf(err_buf, err_cap, "Refusing to write review sheet inside web-servable path: %s", root);
			return -1;
		}
	}

	char priv_dir[320];
	snprintf(priv_dir, sizeof(priv_dir), "%s/holywisp-captcha-review-%lu", root, (unsigned long)getpid());
	if (mkdir(priv_dir, 0700) != 0 && errno != EEXIST) {
		snprintf(err_buf, err_cap, "Failed to create private review dir: %s", strerror(errno));
		return -1;
	}
	(void)chmod(priv_dir, 0700);

	unsigned int nonce[2] = {0, 0};
	int urnd = open("/dev/urandom", O_RDONLY);
	if (urnd < 0) {
		snprintf(err_buf, err_cap, "Failed to open /dev/urandom for review sheet nonce: %s", strerror(errno));
		return -1;
	}
	uint8_t *nbuf = (uint8_t *)nonce;
	size_t nread = 0;
	while (nread < sizeof(nonce)) {
		ssize_t nr = read(urnd, nbuf + nread, sizeof(nonce) - nread);
		if (nr < 0) {
			if (errno == EINTR) continue;
			snprintf(err_buf, err_cap, "Failed to read /dev/urandom for review sheet nonce: %s", strerror(errno));
			close(urnd);
			return -1;
		}
		if (nr == 0) {
			snprintf(err_buf, err_cap, "Short read from /dev/urandom for review sheet nonce");
			close(urnd);
			return -1;
		}
		nread += (size_t)nr;
	}
	close(urnd);
	snprintf(path_out, path_cap, "%s/sheet-%lld-%08x%08x.png", priv_dir, (long long)cap_now_ms(), nonce[0], nonce[1]);

	int fd = open(path_out, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		snprintf(err_buf, err_cap, "Failed to create review sheet file: %s", strerror(errno));
		return -1;
	}
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, png + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			snprintf(err_buf, err_cap, "Failed to write review sheet file: %s", strerror(errno));
			close(fd);
			return -1;
		}
		off += (size_t)n;
	}
	close(fd);
	return 0;
}

// ---- Tool 1: captcha_status ------------------------------------------------------------------

int hw_ops_captcha_status(const char *args_json, hw_buf *out, int *is_error) {
	(void)args_json;
	if (!out) return -1;
	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}
	cap_http_resp resp;
	int is_conn = 0;
	if (cap_http_call(&ep, "GET", "/_captcha/status", NULL, &resp, &is_conn, err, sizeof(err)) != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}
	if (resp.status < 200 || resp.status >= 300 || !resp.json) {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/status", resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	cap_strip_forbidden_inplace(resp.json, 0);
	cap_jval *wm = cap_jget(resp.json, "watermarks");
	double wm_low = cap_j_to_double(
	    cap_jget(wm, "low"),
	    cap_j_to_double(cap_jget(resp.json, "lowWatermark"), cap_j_to_double(cap_jget(resp.json, "low_watermark"), 0)));
	double wm_high = cap_j_to_double(cap_jget(wm, "high"),
	                                 cap_j_to_double(cap_jget(resp.json, "highWatermark"),
	                                                 cap_j_to_double(cap_jget(resp.json, "high_watermark"), 0)));
	double wm_target = cap_j_to_double(
	    cap_jget(wm, "target"),
	    cap_j_to_double(cap_jget(resp.json, "targetSize"), cap_j_to_double(cap_jget(resp.json, "target_size"), 0)));
	double pool_depth = cap_j_to_double(cap_jget(resp.json, "poolDepth"),
	                                    cap_j_to_double(cap_jget(resp.json, "pool_depth"), 0));
	double generated = cap_j_to_double(cap_jget(resp.json, "generatedTotal"),
	                                   cap_j_to_double(cap_jget(resp.json, "generated_total"), 0));
	double served = cap_j_to_double(cap_jget(resp.json, "servedTotal"),
	                                cap_j_to_double(cap_jget(resp.json, "served_total"), 0));
	double dropped = cap_j_to_double(cap_jget(resp.json, "droppedTotal"),
	                                 cap_j_to_double(cap_jget(resp.json, "dropped_total"), 0));
	double rate = cap_j_to_double(
	    cap_jget(resp.json, "rate"),
	    cap_j_to_double(cap_jget(resp.json, "currentRate"), cap_j_to_double(cap_jget(resp.json, "current_rate"), 0)));
	const char *mode = cap_j_to_cstr(cap_jget(resp.json, "mode"), "idle");

	cap_record_status_sample((int64_t)pool_depth, (int64_t)wm_low, rate, mode);

	cap_buf_printf(out,
	               "{\"ok\":true,\"poolDepth\":%.0f,\"generatedTotal\":%.0f,\"servedTotal\":%.0f,"
	               "\"droppedTotal\":%.0f,\"rate\":%.15g,\"mode\":",
	               pool_depth, generated, served, dropped, rate);
	cap_buf_json_str(out, mode);
	cap_buf_printf(out, ",\"watermarks\":{\"low\":%.0f,\"high\":%.0f,\"target\":%.0f}}", wm_low, wm_high, wm_target);
	cap_http_resp_free(&resp);
	return cap_finalize(out, is_error, 0);
}

// ---- Tool 2: captcha_generate_tiles ----------------------------------------------------------

int hw_ops_captcha_generate_tiles(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	cap_jval *args = cap_jparse_cstr(args_json);
	if (!args || args->type != CAP_J_OBJ) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT", "Invalid JSON arguments object");
	}

	int64_t count = 10;
	cap_jval *count_v = cap_jget(args, "count");
	if (count_v) {
		if (!cap_j_is_safe_int(count_v, &count) || count < 1 || count > HW_CAPTCHA_MAX_TILES) {
			hw_buf got;
			hw_buf_init(&got);
			cap_jwrite(&got, count_v);
			(void)hw_buf_append_u8(&got, '\0');
			char msg[256];
			snprintf(msg, sizeof(msg), "count must be an integer between 1 and %d (got %s)", HW_CAPTCHA_MAX_TILES,
			         (const char *)hw_buf_head(&got));
			hw_buf_free(&got);
			cap_jfree(args);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}

	char seed_str[256] = "";
	int valid_seed = 0;
	cap_jval *seed_v = cap_jget(args, "seed");
	if (seed_v && seed_v->type == CAP_J_STR && !cap_is_blank(seed_v->str)) {
		snprintf(seed_str, sizeof(seed_str), "%s", seed_v->str);
		valid_seed = 1;
	} else if (seed_v) {
		int64_t siv = 0;
		if (cap_j_is_safe_int(seed_v, &siv) && siv >= 0) {
			snprintf(seed_str, sizeof(seed_str), "%lld", (long long)siv);
			valid_seed = 1;
		}
	}
	if (!valid_seed) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT",
		                      "seed is required (non-empty string or non-negative safe integer) for reproducible "
		                      "generation");
	}

	int64_t difficulty = 5;
	cap_jval *diff_v = cap_jget(args, "difficulty");
	if (diff_v) {
		if (!cap_j_is_safe_int(diff_v, &difficulty) || difficulty < HW_CAPTCHA_MIN_DIFF ||
		    difficulty > HW_CAPTCHA_MAX_DIFF) {
			cap_jfree(args);
			char msg[128];
			snprintf(msg, sizeof(msg), "difficulty must be an integer between %d and %d", HW_CAPTCHA_MIN_DIFF,
			         HW_CAPTCHA_MAX_DIFF);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}
	cap_jfree(args);

	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}

	hw_buf req_body;
	hw_buf_init(&req_body);
	cap_buf_printf(&req_body, "{\"count\":%lld,\"seed\":", (long long)count);
	cap_buf_json_str(&req_body, seed_str);
	cap_buf_printf(&req_body, ",\"difficulty\":%lld}", (long long)difficulty);
	(void)hw_buf_append_u8(&req_body, '\0');

	cap_http_resp resp;
	int is_conn = 0;
	int hrc = cap_http_call(&ep, "POST", "/_captcha/tiles/generate", (const char *)hw_buf_head(&req_body), &resp,
	                        &is_conn, err, sizeof(err));
	hw_buf_free(&req_body);
	if (hrc != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}
	if (resp.status < 200 || resp.status >= 300 || !resp.json) {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/tiles/generate",
		         resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	cap_jval *raw_tiles = cap_jget(resp.json, "tiles");
	cap_jval *result = cap_jnew(CAP_J_OBJ);
	cap_jval *ok_v = cap_jnew(CAP_J_BOOL);
	ok_v->b = 1;
	(void)cap_jobj_set(result, "ok", ok_v);
	cap_jval *safe_tiles = cap_jnew(CAP_J_ARR);
	cap_jval *by_class = cap_jnew(CAP_J_OBJ);
	double total_bytes = 0;
	double diff_sum = 0;
	size_t tile_n = (raw_tiles && raw_tiles->type == CAP_J_ARR) ? raw_tiles->arr_len : 0;

	for (size_t i = 0; i < tile_n; i++) {
		cap_jval *t = raw_tiles->arr[i];
		const char *cls = cap_j_to_cstr(cap_jget(t, "class"), cap_j_to_cstr(cap_jget(t, "label"), "unknown"));
		double tdiff = cap_j_to_double(cap_jget(t, "difficulty"), (double)difficulty);
		double tbytes = cap_j_to_double(cap_jget(t, "bytes"), cap_j_to_double(cap_jget(t, "size"), 0));

		cap_jval *st = cap_jnew(CAP_J_OBJ);
		cap_jval *sv_cls = cap_jnew(CAP_J_STR);
		sv_cls->str = cap_strdup(cls);
		cap_jval *sv_diff = cap_jnew(CAP_J_NUM);
		sv_diff->num = tdiff;
		cap_jval *sv_bytes = cap_jnew(CAP_J_NUM);
		sv_bytes->num = tbytes;
		(void)cap_jobj_set(st, "class", sv_cls);
		(void)cap_jobj_set(st, "difficulty", sv_diff);
		(void)cap_jobj_set(st, "bytes", sv_bytes);
		(void)cap_jarr_push(safe_tiles, st);

		cap_jval *existing = cap_jget(by_class, cls);
		cap_jval *nv = cap_jnew(CAP_J_NUM);
		nv->is_int = 1;
		nv->ival = existing ? existing->ival + 1 : 1;
		nv->num = (double)nv->ival;
		(void)cap_jobj_set(by_class, cls, nv);

		total_bytes += tbytes;
		diff_sum += tdiff;
		cap_record_generated_tile(cls, (int64_t)tdiff);
	}

	cap_jval *cnt_v = cap_jnew(CAP_J_NUM);
	cnt_v->is_int = 1;
	cnt_v->ival = (int64_t)tile_n;
	cnt_v->num = (double)tile_n;
	(void)cap_jobj_set(result, "count", cnt_v);

	cap_jval *tb_v = cap_jnew(CAP_J_NUM);
	tb_v->num = total_bytes;
	(void)cap_jobj_set(result, "totalBytes", tb_v);
	(void)cap_jobj_set(result, "tiles", safe_tiles);

	cap_jval *summary = cap_jnew(CAP_J_OBJ);
	(void)cap_jobj_set(summary, "byClass", by_class);
	cap_jval *avg_v = cap_jnew(CAP_J_NUM);
	avg_v->num = tile_n > 0 ? floor((diff_sum / (double)tile_n) * 100.0 + 0.5) / 100.0 : 0.0;
	(void)cap_jobj_set(summary, "avgDifficulty", avg_v);
	(void)cap_jobj_set(result, "summary", summary);

	cap_http_resp_free(&resp);
	if (cap_assert_privacy_walk(result, 0, seed_str) != 0) {
		cap_jfree(result);
		return cap_emit_error(out, is_error, "PRIVACY_VIOLATION",
		                      "Privacy invariant violated in captcha_generate_tiles");
	}
	cap_jwrite(out, result);
	cap_jfree(result);
	return cap_finalize(out, is_error, 0);
}

// ---- Tool 3: captcha_make_challenge ----------------------------------------------------------

int hw_ops_captcha_make_challenge(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	cap_jval *args = cap_jparse_cstr(args_json);
	if (!args || args->type != CAP_J_OBJ) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT", "Invalid JSON arguments object");
	}

	const char *family = cap_j_to_cstr(cap_jget(args, "family"), NULL);
	int valid_fam = 0;
	if (family) {
		for (size_t i = 0; i < CAP_CHALLENGE_FAMILIES_N; i++) {
			if (strcmp(family, CAP_CHALLENGE_FAMILIES[i]) == 0) {
				valid_fam = 1;
				break;
			}
		}
	}
	if (!valid_fam) {
		cap_jval *fam_v = cap_jget(args, "family");
		hw_buf got;
		hw_buf_init(&got);
		if (fam_v) {
			cap_jwrite(&got, fam_v);
		} else {
			cap_buf_puts(&got, "undefined");
		}
		(void)hw_buf_append_u8(&got, '\0');
		char msg[320];
		snprintf(msg, sizeof(msg),
		         "family must be one of: grid-select, dot-target, count, odd-one-out, sequence (got %s)",
		         (const char *)hw_buf_head(&got));
		hw_buf_free(&got);
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
	}

	int64_t difficulty = 5;
	cap_jval *diff_v = cap_jget(args, "difficulty");
	if (diff_v) {
		if (!cap_j_is_safe_int(diff_v, &difficulty) || difficulty < HW_CAPTCHA_MIN_DIFF ||
		    difficulty > HW_CAPTCHA_MAX_DIFF) {
			cap_jfree(args);
			char msg[128];
			snprintf(msg, sizeof(msg), "difficulty must be an integer between %d and %d", HW_CAPTCHA_MIN_DIFF,
			         HW_CAPTCHA_MAX_DIFF);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}
	char family_copy[32];
	snprintf(family_copy, sizeof(family_copy), "%s", family);
	cap_jfree(args);

	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}

	hw_buf req_body;
	hw_buf_init(&req_body);
	cap_buf_puts(&req_body, "{\"family\":");
	cap_buf_json_str(&req_body, family_copy);
	cap_buf_printf(&req_body, ",\"difficulty\":%lld}", (long long)difficulty);
	(void)hw_buf_append_u8(&req_body, '\0');

	cap_http_resp resp;
	int is_conn = 0;
	int hrc = cap_http_call(&ep, "POST", "/_captcha/challenge", (const char *)hw_buf_head(&req_body), &resp, &is_conn,
	                        err, sizeof(err));
	hw_buf_free(&req_body);
	if (hrc != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}
	if (resp.status < 200 || resp.status >= 300 || !resp.json) {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/challenge", resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	cap_strip_forbidden_inplace(resp.json, 1);
	cap_jval *payload = cap_jget(resp.json, "payload");
	const char *cid = cap_j_to_cstr(
	    cap_jget(resp.json, "challengeId"),
	    cap_j_to_cstr(cap_jget(resp.json, "challenge_id"), cap_j_to_cstr(cap_jget(resp.json, "id"), "")));
	const char *out_fam = cap_j_to_cstr(cap_jget(resp.json, "family"), family_copy);
	double out_diff = cap_j_to_double(cap_jget(resp.json, "difficulty"), (double)difficulty);
	const char *image_ref = cap_j_to_cstr(
	    cap_jget(resp.json, "imageRef"),
	    cap_j_to_cstr(cap_jget(resp.json, "image_ref"),
	                  cap_j_to_cstr(cap_jget(payload, "imageRef"), cap_j_to_cstr(cap_jget(payload, "image_ref"), ""))));
	const char *query = cap_j_to_cstr(
	    cap_jget(resp.json, "query"),
	    cap_j_to_cstr(cap_jget(resp.json, "prompt"), cap_j_to_cstr(cap_jget(payload, "query"), "")));
	double expected_count = cap_j_to_double(
	    cap_jget(resp.json, "expectedCount"),
	    cap_j_to_double(cap_jget(resp.json, "expected_count"),
	                    cap_j_to_double(cap_jget(payload, "expectedCount"),
	                                    cap_j_to_double(cap_jget(payload, "expected_count"), 0))));
	cap_jval *grid_v = cap_jget(resp.json, "gridSize");
	if (!grid_v) grid_v = cap_jget(resp.json, "grid_size");
	if (!grid_v) grid_v = cap_jget(payload, "gridSize");
	if (!grid_v) grid_v = cap_jget(payload, "grid_size");
	cap_jval *exp_v = cap_jget(resp.json, "expiresAt");
	if (!exp_v) exp_v = cap_jget(resp.json, "expires_at");

	int64_t exp_ms = 0;
	if (exp_v && exp_v->type == CAP_J_NUM) exp_ms = (int64_t)exp_v->num;
	cap_record_challenge_created(cid, out_fam, (int)out_diff, exp_ms);

	cap_jval *result = cap_jnew(CAP_J_OBJ);
	cap_jval *ok_v = cap_jnew(CAP_J_BOOL);
	ok_v->b = 1;
	(void)cap_jobj_set(result, "ok", ok_v);
	cap_jval *j_cid = cap_jnew(CAP_J_STR);
	j_cid->str = cap_strdup(cid);
	(void)cap_jobj_set(result, "challengeId", j_cid);
	cap_jval *j_fam = cap_jnew(CAP_J_STR);
	j_fam->str = cap_strdup(out_fam);
	(void)cap_jobj_set(result, "family", j_fam);
	cap_jval *j_diff = cap_jnew(CAP_J_NUM);
	j_diff->num = out_diff;
	(void)cap_jobj_set(result, "difficulty", j_diff);
	cap_jval *j_img = cap_jnew(CAP_J_STR);
	j_img->str = cap_strdup(image_ref);
	(void)cap_jobj_set(result, "imageRef", j_img);
	cap_jval *j_q = cap_jnew(CAP_J_STR);
	j_q->str = cap_strdup(query);
	(void)cap_jobj_set(result, "query", j_q);
	cap_jval *j_ec = cap_jnew(CAP_J_NUM);
	j_ec->num = expected_count;
	(void)cap_jobj_set(result, "expectedCount", j_ec);
	if (grid_v) {
		cap_jval *j_gs = cap_jnew(CAP_J_NUM);
		j_gs->num = cap_j_to_double(grid_v, 0);
		(void)cap_jobj_set(result, "gridSize", j_gs);
	}
	(void)cap_jobj_set(result, "expiresAt", exp_v ? cap_jclone(exp_v) : cap_jnew(CAP_J_NULL));

	cap_http_resp_free(&resp);
	if (cap_assert_privacy_walk(result, 1, NULL) != 0) {
		cap_jfree(result);
		return cap_emit_error(out, is_error, "PRIVACY_VIOLATION",
		                      "Privacy invariant violated in captcha_make_challenge");
	}
	cap_jwrite(out, result);
	cap_jfree(result);
	return cap_finalize(out, is_error, 0);
}

// ---- Tool 4: captcha_verify ------------------------------------------------------------------

int hw_ops_captcha_verify(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	cap_jval *args = cap_jparse_cstr(args_json);
	if (!args || args->type != CAP_J_OBJ) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT", "Invalid JSON arguments object");
	}

	const char *cid_raw = cap_j_to_cstr(cap_jget(args, "challengeId"),
	                                    cap_j_to_cstr(cap_jget(args, "challenge_id"), NULL));
	if (!cid_raw || cap_is_blank(cid_raw)) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT",
		                      "challengeId is required and must be a non-empty string");
	}
	char cid[256];
	snprintf(cid, sizeof(cid), "%s", cid_raw);
	cap_trim_inplace(cid);

	cap_jval *ans_v = cap_jget(args, "answer");
	if (!ans_v || ans_v->type == CAP_J_NULL) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT",
		                      "answer is required (array of tile indices, integer index, or sequence payload)");
	}

	hw_buf req_body;
	hw_buf_init(&req_body);
	cap_buf_puts(&req_body, "{\"challengeId\":");
	cap_buf_json_str(&req_body, cid);
	cap_buf_puts(&req_body, ",\"answer\":");
	cap_jwrite(&req_body, ans_v);
	cap_buf_puts(&req_body, "}");
	(void)hw_buf_append_u8(&req_body, '\0');
	cap_jfree(args);

	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		hw_buf_free(&req_body);
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}

	cap_http_resp resp;
	int is_conn = 0;
	int hrc = cap_http_call(&ep, "POST", "/_captcha/verify", (const char *)hw_buf_head(&req_body), &resp, &is_conn, err,
	                        sizeof(err));
	hw_buf_free(&req_body);
	if (hrc != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}
	if (resp.status < 200 || resp.status >= 300 || !resp.json) {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/verify", resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	cap_strip_forbidden_inplace(resp.json, 1);
	cap_jval *acc_v = cap_jget(resp.json, "accepted");
	cap_jval *ver_v = cap_jget(resp.json, "verdict");
	cap_jval *val_v = cap_jget(resp.json, "valid");
	int accepted = 0;
	if (acc_v) {
		accepted = (acc_v->type == CAP_J_BOOL) ? acc_v->b : (acc_v->type == CAP_J_NUM ? acc_v->num != 0 : 0);
	} else if (ver_v && ver_v->type == CAP_J_STR && ver_v->str && strcmp(ver_v->str, "accept") == 0) {
		accepted = 1;
	} else if (val_v) {
		accepted = (val_v->type == CAP_J_BOOL) ? val_v->b : (val_v->type == CAP_J_NUM ? val_v->num != 0 : 0);
	}

	const char *reason = cap_j_to_cstr(
	    cap_jget(resp.json, "reasonCode"),
	    cap_j_to_cstr(cap_jget(resp.json, "reason_code"),
	                  cap_j_to_cstr(cap_jget(resp.json, "reason"), accepted ? "OK" : "WRONG_ANSWER")));
	if (accepted || strcmp(reason, "EXPIRED") == 0 || strcmp(reason, "REPLAY") == 0 ||
	    strcmp(reason, "ATTEMPTS_EXHAUSTED") == 0) {
		cap_record_challenge_resolved(cid);
	}

	cap_buf_puts(out, "{\"ok\":true,\"challengeId\":");
	cap_buf_json_str(out, cid);
	cap_buf_printf(out, ",\"accepted\":%s,\"verdict\":\"%s\",\"reasonCode\":", accepted ? "true" : "false",
	               accepted ? "accept" : "reject");
	cap_buf_json_str(out, reason);
	cap_buf_puts(out, "}");
	cap_http_resp_free(&resp);
	return cap_finalize(out, is_error, 0);
}

// ---- Tool 5: captcha_audit -------------------------------------------------------------------

int hw_ops_captcha_audit(const char *args_json, hw_buf *out, int *is_error) {
	(void)args_json;
	if (!out) return -1;
	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}

	cap_http_resp resp;
	int is_conn = 0;
	if (cap_http_call(&ep, "GET", "/_captcha/audit", NULL, &resp, &is_conn, err, sizeof(err)) != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}

	cap_jval *svc_audit = NULL;
	cap_jval *svc_status = NULL;
	if (resp.status >= 200 && resp.status < 300 && resp.json) {
		cap_strip_forbidden_inplace(resp.json, 0);
		svc_audit = resp.json;
		resp.json = NULL;
		cap_jval *wm = cap_jget(svc_audit, "watermarks");
		cap_record_status_sample((int64_t)cap_j_to_double(cap_jget(svc_audit, "poolDepth"), 0),
		                         (int64_t)cap_j_to_double(cap_jget(wm, "low"), 0),
		                         cap_j_to_double(cap_jget(svc_audit, "rate"), 0),
		                         cap_j_to_cstr(cap_jget(svc_audit, "mode"), "unknown"));
		cap_http_resp_free(&resp);
	} else if (resp.status == 404) {
		cap_http_resp_free(&resp);
		hw_buf sbuf;
		hw_buf_init(&sbuf);
		int serr = 0;
		(void)hw_ops_captcha_status("{}", &sbuf, &serr);
		if (serr) {
			(void)hw_buf_append(out, hw_buf_head(&sbuf), hw_buf_avail(&sbuf));
			hw_buf_free(&sbuf);
			if (is_error) *is_error = 1;
			return 0;
		}
		svc_status = cap_jparse((const char *)hw_buf_head(&sbuf), strlen((const char *)hw_buf_head(&sbuf)));
		hw_buf_free(&sbuf);
	} else {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/audit", resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	int64_t now = cap_now_ms();
	pthread_mutex_lock(&g_cap.mu);
	cap_state_init_locked();
	cap_prune_pending_locked(now);

	cap_jval *tiles_per_class = cap_jnew(CAP_J_OBJ);
	for (size_t i = 0; i < g_cap.class_counts_n; i++) {
		cap_jval *n = cap_jnew(CAP_J_NUM);
		n->is_int = 1;
		n->ival = g_cap.class_counts[i].count;
		n->num = (double)n->ival;
		(void)cap_jobj_set(tiles_per_class, g_cap.class_counts[i].key, n);
	}
	cap_jval *svc_tpc = cap_jget(svc_audit, "tilesPerClass");
	if (svc_tpc && svc_tpc->type == CAP_J_OBJ) {
		for (size_t i = 0; i < svc_tpc->obj_len; i++) {
			(void)cap_jobj_set(tiles_per_class, svc_tpc->obj[i].key, cap_jclone(svc_tpc->obj[i].val));
		}
	}

	cap_jval *diff_dist = cap_jnew(CAP_J_OBJ);
	for (size_t i = 0; i < g_cap.diff_counts_n; i++) {
		cap_jval *n = cap_jnew(CAP_J_NUM);
		n->is_int = 1;
		n->ival = g_cap.diff_counts[i].count;
		n->num = (double)n->ival;
		(void)cap_jobj_set(diff_dist, g_cap.diff_counts[i].key, n);
	}
	cap_jval *svc_dd = cap_jget(svc_audit, "difficultyDistribution");
	if (svc_dd && svc_dd->type == CAP_J_OBJ) {
		for (size_t i = 0; i < svc_dd->obj_len; i++) {
			(void)cap_jobj_set(diff_dist, svc_dd->obj[i].key, cap_jclone(svc_dd->obj[i].val));
		}
	}

	cap_jval *svc_pc = cap_jget(svc_audit, "pendingChallenges");
	int64_t pending_count = (svc_pc && svc_pc->type == CAP_J_NUM) ? (int64_t)svc_pc->num : (int64_t)g_cap.pending_n;

	int64_t lt10 = 0, s10_60 = 0, s60_300 = 0, gt300 = 0;
	for (size_t i = 0; i < g_cap.pool_ts_n; i++) {
		double age_s = (double)(now - g_cap.pool_ts[i]) / 1000.0;
		if (age_s < 0) age_s = 0;
		if (age_s < 10.0)
			lt10++;
		else if (age_s < 60.0)
			s10_60++;
		else if (age_s < 300.0)
			s60_300++;
		else
			gt300++;
	}

	size_t samples_n = g_cap.samples_n;
	cap_status_sample recent[3];
	if (samples_n >= 3) {
		recent[0] = g_cap.samples[samples_n - 3];
		recent[1] = g_cap.samples[samples_n - 2];
		recent[2] = g_cap.samples[samples_n - 1];
	}
	pthread_mutex_unlock(&g_cap.mu);

	cap_jval *pool_age = cap_jget(svc_audit, "poolAgeDistribution");
	if (pool_age && pool_age->type == CAP_J_OBJ) {
		pool_age = cap_jclone(pool_age);
		lt10 = (int64_t)cap_j_to_double(cap_jget(pool_age, "lt10s"), 0);
		s10_60 = (int64_t)cap_j_to_double(cap_jget(pool_age, "s10To60"), 0);
		s60_300 = (int64_t)cap_j_to_double(cap_jget(pool_age, "s60To300"), 0);
		gt300 = (int64_t)cap_j_to_double(cap_jget(pool_age, "gt300s"), 0);
	} else {
		pool_age = cap_jnew(CAP_J_OBJ);
		cap_jval *a1 = cap_jnew(CAP_J_NUM);
		a1->is_int = 1;
		a1->ival = lt10;
		a1->num = (double)lt10;
		cap_jval *a2 = cap_jnew(CAP_J_NUM);
		a2->is_int = 1;
		a2->ival = s10_60;
		a2->num = (double)s10_60;
		cap_jval *a3 = cap_jnew(CAP_J_NUM);
		a3->is_int = 1;
		a3->ival = s60_300;
		a3->num = (double)s60_300;
		cap_jval *a4 = cap_jnew(CAP_J_NUM);
		a4->is_int = 1;
		a4->ival = gt300;
		a4->num = (double)gt300;
		(void)cap_jobj_set(pool_age, "lt10s", a1);
		(void)cap_jobj_set(pool_age, "s10To60", a2);
		(void)cap_jobj_set(pool_age, "s60To300", a3);
		(void)cap_jobj_set(pool_age, "gt300s", a4);
	}

	cap_jval *anomalies = cap_jnew(CAP_J_ARR);
	cap_jval *svc_anom = cap_jget(svc_audit, "anomalies");
	if (svc_anom && svc_anom->type == CAP_J_ARR) {
		for (size_t i = 0; i < svc_anom->arr_len; i++) {
			(void)cap_jarr_push(anomalies, cap_jclone(svc_anom->arr[i]));
		}
	}

	double total_class_tiles = 0;
	for (size_t i = 0; i < tiles_per_class->obj_len; i++) {
		total_class_tiles += cap_j_to_double(tiles_per_class->obj[i].val, 0);
	}
	if (total_class_tiles > 0) {
		cap_jval *missing = cap_jnew(CAP_J_ARR);
		char joined[256] = "";
		for (size_t i = 0; i < CAP_KNOWN_CLASSES_N; i++) {
			double v = cap_j_to_double(cap_jget(tiles_per_class, CAP_KNOWN_CLASSES[i]), 0);
			if (!(v > 0)) {
				cap_jval *s = cap_jnew(CAP_J_STR);
				s->str = cap_strdup(CAP_KNOWN_CLASSES[i]);
				(void)cap_jarr_push(missing, s);
				if (joined[0]) strncat(joined, ", ", sizeof(joined) - strlen(joined) - 1);
				strncat(joined, CAP_KNOWN_CLASSES[i], sizeof(joined) - strlen(joined) - 1);
			}
		}
		if (missing->arr_len > 0) {
			cap_jval *a = cap_jnew(CAP_J_OBJ);
			cap_jval *c = cap_jnew(CAP_J_STR);
			c->str = cap_strdup("MISSING_TILE_CLASSES");
			cap_jval *sev = cap_jnew(CAP_J_STR);
			sev->str = cap_strdup("warning");
			char det[320];
			snprintf(det, sizeof(det), "Classes with zero generated tiles: %s", joined);
			cap_jval *d = cap_jnew(CAP_J_STR);
			d->str = cap_strdup(det);
			(void)cap_jobj_set(a, "code", c);
			(void)cap_jobj_set(a, "severity", sev);
			(void)cap_jobj_set(a, "detail", d);
			(void)cap_jobj_set(a, "classes", missing);
			(void)cap_jarr_push(anomalies, a);
		} else {
			cap_jfree(missing);
		}
	}

	cap_jval *src = svc_audit ? svc_audit : svc_status;
	double pool_depth = cap_j_to_double(cap_jget(src, "poolDepth"), 0);
	cap_jval *wm = cap_jget(src, "watermarks");
	double low_wm = cap_j_to_double(cap_jget(wm, "low"), 0);
	double rate = cap_j_to_double(cap_jget(src, "rate"), 0);
	const char *mode = cap_j_to_cstr(cap_jget(src, "mode"), "unknown");

	if (low_wm > 0 && pool_depth < low_wm && rate <= 0) {
		cap_jval *a = cap_jnew(CAP_J_OBJ);
		cap_jval *c = cap_jnew(CAP_J_STR);
		c->str = cap_strdup("POOL_NOT_REFILLING");
		cap_jval *sev = cap_jnew(CAP_J_STR);
		sev->str = cap_strdup("error");
		char det[256];
		snprintf(det, sizeof(det), "Pool depth (%.0f) is below low watermark (%.0f) while generation rate is %.15g/s.",
		         pool_depth, low_wm, rate);
		cap_jval *d = cap_jnew(CAP_J_STR);
		d->str = cap_strdup(det);
		(void)cap_jobj_set(a, "code", c);
		(void)cap_jobj_set(a, "severity", sev);
		(void)cap_jobj_set(a, "detail", d);
		(void)cap_jarr_push(anomalies, a);
	} else if (samples_n >= 3) {
		int stuck = 1;
		for (int i = 0; i < 3; i++) {
			if (!(recent[i].low_watermark > 0 && recent[i].pool_depth < recent[i].low_watermark)) {
				stuck = 0;
				break;
			}
		}
		if (stuck && recent[2].pool_depth <= recent[0].pool_depth) {
			cap_jval *a = cap_jnew(CAP_J_OBJ);
			cap_jval *c = cap_jnew(CAP_J_STR);
			c->str = cap_strdup("POOL_REFILL_STALLED");
			cap_jval *sev = cap_jnew(CAP_J_STR);
			sev->str = cap_strdup("warning");
			char det[256];
			snprintf(det, sizeof(det),
			         "Pool remained below low watermark (%lld) across 3 consecutive samples without increasing.",
			         (long long)recent[2].low_watermark);
			cap_jval *d = cap_jnew(CAP_J_STR);
			d->str = cap_strdup(det);
			(void)cap_jobj_set(a, "code", c);
			(void)cap_jobj_set(a, "severity", sev);
			(void)cap_jobj_set(a, "detail", d);
			(void)cap_jarr_push(anomalies, a);
		}
	}

	if (gt300 > 0 && lt10 == 0 && s10_60 == 0) {
		cap_jval *a = cap_jnew(CAP_J_OBJ);
		cap_jval *c = cap_jnew(CAP_J_STR);
		c->str = cap_strdup("STALE_POOL");
		cap_jval *sev = cap_jnew(CAP_J_STR);
		sev->str = cap_strdup("warning");
		char det[192];
		snprintf(det, sizeof(det), "All observed pool entries (%lld) are older than 300s.", (long long)gt300);
		cap_jval *d = cap_jnew(CAP_J_STR);
		d->str = cap_strdup(det);
		(void)cap_jobj_set(a, "code", c);
		(void)cap_jobj_set(a, "severity", sev);
		(void)cap_jobj_set(a, "detail", d);
		(void)cap_jarr_push(anomalies, a);
	}

	cap_jval *result = cap_jnew(CAP_J_OBJ);
	cap_jval *ok_v = cap_jnew(CAP_J_BOOL);
	ok_v->b = 1;
	(void)cap_jobj_set(result, "ok", ok_v);
	cap_jval *j_pd = cap_jnew(CAP_J_NUM);
	j_pd->num = pool_depth;
	(void)cap_jobj_set(result, "poolDepth", j_pd);
	cap_jval *j_r = cap_jnew(CAP_J_NUM);
	j_r->num = rate;
	(void)cap_jobj_set(result, "rate", j_r);
	cap_jval *j_m = cap_jnew(CAP_J_STR);
	j_m->str = cap_strdup(mode);
	(void)cap_jobj_set(result, "mode", j_m);
	(void)cap_jobj_set(result, "watermarks", wm ? cap_jclone(wm) : cap_jnew(CAP_J_NULL));
	(void)cap_jobj_set(result, "tilesPerClass", tiles_per_class);
	(void)cap_jobj_set(result, "difficultyDistribution", diff_dist);
	cap_jval *j_pc = cap_jnew(CAP_J_NUM);
	j_pc->is_int = 1;
	j_pc->ival = pending_count;
	j_pc->num = (double)pending_count;
	(void)cap_jobj_set(result, "pendingChallenges", j_pc);
	(void)cap_jobj_set(result, "poolAgeDistribution", pool_age);
	(void)cap_jobj_set(result, "anomalies", anomalies);

	cap_jfree(svc_audit);
	cap_jfree(svc_status);
	if (cap_assert_privacy_walk(result, 0, NULL) != 0) {
		cap_jfree(result);
		return cap_emit_error(out, is_error, "PRIVACY_VIOLATION", "Privacy invariant violated in captcha_audit");
	}
	cap_jwrite(out, result);
	cap_jfree(result);
	return cap_finalize(out, is_error, 0);
}

// ---- Tool 6: captcha_export_sheet ------------------------------------------------------------

int hw_ops_captcha_export_sheet(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	cap_jval *args = cap_jparse_cstr(args_json);
	if (!args || args->type != CAP_J_OBJ) {
		cap_jfree(args);
		return cap_emit_error(out, is_error, "INVALID_ARGUMENT", "Invalid JSON arguments object");
	}

	cap_jval *hr = cap_jget(args, "human_review");
	if (!hr || hr->type != CAP_J_BOOL || !hr->b) {
		cap_jfree(args);
		return cap_emit_error(
		    out, is_error, "HUMAN_REVIEW_REQUIRED",
		    "captcha_export_sheet requires explicit human_review: true. This tool is for human visual debugging only "
		    "and must not be used for automated scraping.");
	}

	int64_t count = 9;
	cap_jval *count_v = cap_jget(args, "count");
	if (count_v) {
		if (!cap_j_is_safe_int(count_v, &count) || count < 1 || count > 100) {
			hw_buf got;
			hw_buf_init(&got);
			cap_jwrite(&got, count_v);
			(void)hw_buf_append_u8(&got, '\0');
			char msg[256];
			snprintf(msg, sizeof(msg), "count must be an integer between 1 and 100 for review sheets (got %s)",
			         (const char *)hw_buf_head(&got));
			hw_buf_free(&got);
			cap_jfree(args);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}

	int64_t columns = (int64_t)ceil(sqrt((double)count));
	cap_jval *cols_v = cap_jget(args, "columns");
	if (cols_v) {
		if (!cap_j_is_safe_int(cols_v, &columns) || columns < 1 || columns > 16) {
			hw_buf got;
			hw_buf_init(&got);
			cap_jwrite(&got, cols_v);
			(void)hw_buf_append_u8(&got, '\0');
			char msg[256];
			snprintf(msg, sizeof(msg), "columns must be an integer between 1 and 16 (got %s)",
			         (const char *)hw_buf_head(&got));
			hw_buf_free(&got);
			cap_jfree(args);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}

	int64_t difficulty = 5;
	cap_jval *diff_v = cap_jget(args, "difficulty");
	if (diff_v) {
		if (!cap_j_is_safe_int(diff_v, &difficulty) || difficulty < HW_CAPTCHA_MIN_DIFF ||
		    difficulty > HW_CAPTCHA_MAX_DIFF) {
			cap_jfree(args);
			char msg[128];
			snprintf(msg, sizeof(msg), "difficulty must be an integer between %d and %d", HW_CAPTCHA_MIN_DIFF,
			         HW_CAPTCHA_MAX_DIFF);
			return cap_emit_error(out, is_error, "INVALID_ARGUMENT", msg);
		}
	}

	char seed_str[256] = "";
	int has_seed = 0;
	cap_jval *seed_v = cap_jget(args, "seed");
	if (seed_v && seed_v->type == CAP_J_STR && !cap_is_blank(seed_v->str)) {
		snprintf(seed_str, sizeof(seed_str), "%s", seed_v->str);
		has_seed = 1;
	} else if (seed_v && seed_v->type == CAP_J_NUM) {
		int64_t siv = 0;
		if (cap_j_is_safe_int(seed_v, &siv)) {
			snprintf(seed_str, sizeof(seed_str), "%lld", (long long)siv);
			has_seed = 1;
		}
	}
	cap_jfree(args);

	int remaining = 0;
	int64_t retry_ms = 0;
	if (!cap_rate_check_and_consume(&remaining, &retry_ms)) {
		char msg[192];
		snprintf(msg, sizeof(msg), "captcha_export_sheet rate limit exceeded (%d per %llds); retry after %lldms.",
		         HW_CAPTCHA_RATE_MAX, (long long)(HW_CAPTCHA_RATE_WIN_MS / 1000LL), (long long)retry_ms);
		cap_buf_printf(out,
		               "{\"ok\":false,\"code\":\"RATE_LIMITED\",\"retryAfterMs\":%lld,"
		               "\"limit\":%d,\"windowMs\":%lld,\"error\":",
		               (long long)retry_ms, HW_CAPTCHA_RATE_MAX, (long long)HW_CAPTCHA_RATE_WIN_MS);
		cap_buf_json_str(out, msg);
		cap_buf_puts(out, "}");
		return cap_finalize(out, is_error, 1);
	}

	cap_endpoint ep;
	char err[256] = "";
	if (cap_resolve_endpoint(&ep, err, sizeof(err)) != 0) {
		return cap_emit_error(out, is_error, "INVALID_ENDPOINT", err);
	}

	hw_buf req_body;
	hw_buf_init(&req_body);
	cap_buf_printf(&req_body, "{\"count\":%lld,\"columns\":%lld,\"difficulty\":%lld,\"human_review\":true",
	               (long long)count, (long long)columns, (long long)difficulty);
	if (has_seed) {
		cap_buf_puts(&req_body, ",\"seed\":");
		cap_buf_json_str(&req_body, seed_str);
	}
	cap_buf_puts(&req_body, "}");
	(void)hw_buf_append_u8(&req_body, '\0');

	cap_http_resp resp;
	int is_conn = 0;
	int hrc = cap_http_call(&ep, "POST", "/_captcha/sheet", (const char *)hw_buf_head(&req_body), &resp, &is_conn, err,
	                        sizeof(err));
	hw_buf_free(&req_body);
	if (hrc != 0) {
		return is_conn ? cap_emit_service_unavailable(out, is_error, ep.display, err)
		               : cap_emit_transport_error(out, is_error, ep.display, err);
	}
	if (resp.status < 200 || resp.status >= 300) {
		const char *em = cap_j_to_cstr(cap_jget(resp.json, "error"), NULL);
		char fallback[160];
		snprintf(fallback, sizeof(fallback), "Captcha service returned HTTP %d on /_captcha/sheet", resp.status);
		int rc = cap_emit_upstream_error(out, is_error, resp.status, em ? em : fallback);
		cap_http_resp_free(&resp);
		return rc;
	}

	uint8_t *png_buf = NULL;
	size_t png_len = 0;
	int has_w = 0, has_h = 0;
	int width = 0, height = 0;
	int64_t tile_count = count;

	if (cap_is_png(resp.body, resp.body_len)) {
		png_buf = (uint8_t *)malloc(resp.body_len);
		if (png_buf) {
			memcpy(png_buf, resp.body, resp.body_len);
			png_len = resp.body_len;
		}
	} else if (resp.json) {
		cap_jval *wv = cap_jget(resp.json, "width");
		cap_jval *hv = cap_jget(resp.json, "height");
		int64_t iw = 0, ih = 0;
		if (cap_j_is_safe_int(wv, &iw) && iw > 0) {
			width = (int)iw;
			has_w = 1;
		}
		if (cap_j_is_safe_int(hv, &ih) && ih > 0) {
			height = (int)ih;
			has_h = 1;
		}
		tile_count = (int64_t)cap_j_to_double(cap_jget(resp.json, "tileCount"),
		                                      cap_j_to_double(cap_jget(resp.json, "tile_count"), (double)count));
		const char *png_b64 = cap_j_to_cstr(cap_jget(resp.json, "pngBase64"), NULL);
		const char *rgba_b64 = cap_j_to_cstr(cap_jget(resp.json, "rgbaBase64"), NULL);
		if (png_b64) {
			png_buf = cap_b64_decode(png_b64, &png_len);
		} else if (rgba_b64 && has_w && has_h) {
			size_t rgba_len = 0;
			uint8_t *rgba = cap_b64_decode(rgba_b64, &rgba_len);
			if (rgba) {
				png_buf = cap_encode_rgba_png(rgba, rgba_len, width, height, &png_len);
				free(rgba);
			}
		}
	}
	cap_http_resp_free(&resp);

	if (!png_buf || !cap_is_png(png_buf, png_len)) {
		free(png_buf);
		return cap_emit_error(out, is_error, "INVALID_SHEET_PAYLOAD",
		                      "Captcha service did not return valid PNG or RGBA sheet data");
	}

	char sheet_path[512] = "";
	if (cap_write_private_sheet(png_buf, png_len, sheet_path, sizeof(sheet_path), err, sizeof(err)) != 0) {
		free(png_buf);
		return cap_emit_error(out, is_error, "SHEET_WRITE_FAILED", err);
	}
	free(png_buf);

	cap_buf_puts(out, "{\"ok\":true,\"sheetPath\":");
	cap_buf_json_str(out, sheet_path);
	cap_buf_printf(out, ",\"bytes\":%zu,\"tileCount\":%lld", png_len, (long long)tile_count);
	if (has_w) cap_buf_printf(out, ",\"width\":%d", width);
	if (has_h) cap_buf_printf(out, ",\"height\":%d", height);
	cap_buf_printf(out,
	               ",\"notWebServable\":true,\"rateLimitRemaining\":%d,"
	               "\"warning\":\"Local temporary PNG for human visual inspection only; not web-servable and "
	               "rate-limited.\"}",
	               remaining);
	if (has_seed && strlen(seed_str) >= 6) {
		size_t slen = strlen(seed_str);
		const uint8_t *hay = hw_buf_head(out);
		size_t hlen = hw_buf_avail(out);
		for (size_t i = 0; i + slen <= hlen; i++) {
			if (memcmp(hay + i, seed_str, slen) == 0) {
				hw_buf_clear(out);
				return cap_emit_error(out, is_error, "PRIVACY_VIOLATION",
				                      "Privacy invariant violated in captcha_export_sheet");
			}
		}
	}
	return cap_finalize(out, is_error, 0);
}

// ---- Registration contract -------------------------------------------------------------------

// The \u2014 escapes in captcha_generate_tiles and captcha_make_challenge are preserved verbatim from
// tests/parity/captcha.json so tools/list descriptions match the baseline character-for-character.
static const char
    *const HW_OPS_CAPTCHA_SCHEMAS[] =
        {
            "{\"name\":\"captcha_status\",\"description\":\"Read-only conveyor belt stats from the local holyWisp captcha service: pool depth, generated total, served total, dropped total, current generation rate, mode (idle/ramping/active), and configured watermarks.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
            "{\"name\":\"captcha_generate_tiles\",\"description\":\"Generate N procedural tiles (bounded, 1..1000) using an explicit seed for reproducibility. Returns tile metadata (class, difficulty, bytes) only \\u2014 never corpus paths, URLs, or the seed.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"seed\"],\"properties\":{\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":1000,\"description\":\"Number of tiles to generate (1..1000, default 10).\"},\"seed\":{\"oneOf\":[{\"type\":\"string\"},{\"type\":\"integer\"}],\"description\":\"Explicit deterministic seed for reproducibility (never echoed in response).\"},\"difficulty\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":10,\"description\":\"Target difficulty (1..10, default 5).\"}}}}",
            "{\"name\":\"captcha_make_challenge\",\"description\":\"Build one captcha challenge of a given family (grid-select, dot-target, count, odd-one-out, sequence) at a chosen difficulty. Returns ONLY the client-safe payload (challengeId, imageRef, query, expectedCount, expiresAt) \\u2014 NEVER the answer set, seed, or tile labels.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"family\"],\"properties\":{\"family\":{\"type\":\"string\",\"enum\":[\"grid-select\",\"dot-target\",\"count\",\"odd-one-out\",\"sequence\"],\"description\":\"Challenge family: grid-select, dot-target, count, odd-one-out, sequence.\"},\"difficulty\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":10,\"description\":\"Challenge difficulty (1..10, default 5).\"}}}}",
            "{\"name\":\"captcha_verify\",\"description\":\"Verify a proposed answer against a challengeId via the local holyWisp C captcha service over loopback HTTP. Returns accept/reject verdict and reasonCode only.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"challengeId\",\"answer\"],\"properties\":{\"challengeId\":{\"type\":\"string\",\"description\":\"Opaque challenge identifier returned by captcha_make_challenge.\"},\"answer\":{\"description\":\"Proposed answer (array of tile indices, integer target index, or ordered sequence).\"}}}}",
            "{\"name\":\"captcha_audit\",\"description\":\"Health and quality audit report for the captcha conveyor: tiles generated per class, difficulty distribution, pending challenge count, pool age distribution, and detected anomalies (e.g. missing classes, stalled refill).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
            "{\"name\":\"captcha_export_sheet\",\"description\":\"Render a PNG tile contact sheet for HUMAN visual inspection (debugging/eyeball tool). Requires explicit human_review: true, is strictly rate-limited, and writes to a private non-web-servable temp path.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"human_review\"],\"properties\":{\"human_review\":{\"type\":\"boolean\",\"const\":true,\"description\":\"Explicit human review gate; MUST be boolean true.\"},\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":100,\"description\":\"Number of tiles to include in the review sheet (1..100, default 9).\"},\"columns\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":16,\"description\":\"Grid columns for the sheet (1..16, default ceil(sqrt(count))).\"},\"difficulty\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":10,\"description\":\"Difficulty for rendered sample tiles (1..10, default 5).\"},\"seed\":{\"oneOf\":[{\"type\":\"string\"},{\"type\":\"integer\"}],\"description\":\"Optional deterministic seed for reproducing a visual bug (never echoed in response).\"}}}}",
};

const char *const *hw_ops_captcha_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_CAPTCHA_SCHEMAS) / sizeof(HW_OPS_CAPTCHA_SCHEMAS[0]);
	return HW_OPS_CAPTCHA_SCHEMAS;
}

int hw_ops_captcha_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_CAPTCHA_SCHEMAS) / sizeof(HW_OPS_CAPTCHA_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_CAPTCHA_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_captcha_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "captcha_status") == 0) return hw_ops_captcha_status(args_json, out, is_error);
	if (strcmp(tool_name, "captcha_generate_tiles") == 0)
		return hw_ops_captcha_generate_tiles(args_json, out, is_error);
	if (strcmp(tool_name, "captcha_make_challenge") == 0)
		return hw_ops_captcha_make_challenge(args_json, out, is_error);
	if (strcmp(tool_name, "captcha_verify") == 0) return hw_ops_captcha_verify(args_json, out, is_error);
	if (strcmp(tool_name, "captcha_audit") == 0) return hw_ops_captcha_audit(args_json, out, is_error);
	if (strcmp(tool_name, "captcha_export_sheet") == 0) return hw_ops_captcha_export_sheet(args_json, out, is_error);
	return -2;
}
