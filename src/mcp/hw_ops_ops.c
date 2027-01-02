/*
 * src/mcp/hw_ops_ops.c - Pure C11 implementation of hw_anomalies, hw_audit,
 * hw_graph, hw_linkbot, hw_rbac, and hw_runtime_api MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_ops.h"

#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/wait.h>

#define HW_OPS_EDGE_HOST   "frvr"
#define HW_OPS_RBAC_HOST   "holywisp@45.82.161.113"
#define HW_OPS_AUDIT_FILE  "/var/log/holywisp/audit.jsonl"
#define HW_OPS_RETENTION_D 7
#define HW_OPS_MAX_BODY    (4U * 1024U * 1024U)
#define HW_OPS_USER_AGENT  "holywisp-mcp-c11/2.0"

static const char *ops_edge_host(void) {
	const char *env = getenv("HOLYWISP_EDGE_HOST");
	return (env && env[0]) ? env : HW_OPS_EDGE_HOST;
}

// ---- Minimal runtime dlopen(libcurl) ABI -----------------------------------------------------

typedef void ops_curl;
typedef struct ops_curl_slist ops_curl_slist;
typedef size_t (*ops_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	OPS_CURLE_OK = 0,
	OPS_CURLOPT_WRITEDATA = 10001,
	OPS_CURLOPT_URL = 10002,
	OPS_CURLOPT_POSTFIELDS = 10015,
	OPS_CURLOPT_USERAGENT = 10018,
	OPS_CURLOPT_HTTPHEADER = 10023,
	OPS_CURLOPT_CUSTOMREQUEST = 10036,
	OPS_CURLOPT_FOLLOWLOCATION = 52,
	OPS_CURLOPT_POSTFIELDSIZE = 60,
	OPS_CURLOPT_SSL_VERIFYPEER = 64,
	OPS_CURLOPT_SSL_VERIFYHOST = 81,
	OPS_CURLOPT_NOSIGNAL = 99,
	OPS_CURLOPT_TIMEOUT_MS = 155,
	OPS_CURLOPT_CONNECTTIMEOUT_MS = 156,
	OPS_CURLOPT_WRITEFUNCTION = 20011,
	OPS_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct ops_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	ops_curl *(*easy_init)(void);
	void (*easy_cleanup)(ops_curl *c);
	int (*easy_setopt)(ops_curl *c, int opt, ...);
	int (*easy_perform)(ops_curl *c);
	int (*easy_getinfo)(ops_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	ops_curl_slist *(*slist_append)(ops_curl_slist *list, const char *str);
	void (*slist_free_all)(ops_curl_slist *list);
} ops_curl_api;

static ops_curl_api g_ops_curl;
static pthread_once_t g_ops_curl_once = PTHREAD_ONCE_INIT;

static void ops_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_ops_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_ops_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_ops_curl.field, &p_, sizeof(g_ops_curl.field)); \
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
	g_ops_curl.handle = h;
	(void)g_ops_curl.global_init(3L);
	g_ops_curl.loaded = 1;
}

static int ops_curl_ready(void) {
	pthread_once(&g_ops_curl_once, ops_curl_load_once);
	return g_ops_curl.loaded == 1;
}

static size_t ops_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	size_t n = size * nmemb;
	if (hw_buf_avail(b) + n > HW_OPS_MAX_BODY) return 0;
	if (hw_buf_append(b, ptr, n) != 0) return 0;
	return n;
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
	static const char HEX[] = "0123456789abcdef";
	(void)hw_buf_append(b, "\"", 1);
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
			(void)hw_buf_append(b, "\\n", 2);
		} else if (c == '\r') {
			(void)hw_buf_append(b, "\\r", 2);
		} else if (c == '\t') {
			(void)hw_buf_append(b, "\\t", 2);
		} else {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			(void)hw_buf_append(b, uesc, 6);
		}
	}
	(void)hw_buf_append(b, "\"", 1);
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

static double j_get_double(const char *json, const char *key, double def_val) {
	const char *v = j_find_key(json, key);
	if (!v) return def_val;
	if ((*v >= '0' && *v <= '9') || *v == '-') return strtod(v, NULL);
	return def_val;
}

static int str_contains_ci(const char *hay, const char *needle) {
	if (!needle || !needle[0]) return 1;
	if (!hay) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static long ops_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static int is_loopback_url(const char *url) {
	if (!url) return 0;
	const char *rest = NULL;
	if (strncmp(url, "http://", 7) == 0)
		rest = url + 7;
	else if (strncmp(url, "https://", 8) == 0)
		rest = url + 8;
	else
		return 0;

	char host[128] = "";
	size_t o = 0;
	if (*rest == '[') {
		rest++;
		while (*rest && *rest != ']' && o + 1 < sizeof(host)) host[o++] = *rest++;
		if (*rest != ']') return 0;
		host[o] = '\0';
		return strcmp(host, "::1") == 0;
	}
	while (*rest && *rest != ':' && *rest != '/' && *rest != '?' && *rest != '#' && o + 1 < sizeof(host)) {
		host[o++] = (char)tolower((unsigned char)*rest++);
	}
	host[o] = '\0';
	return (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0);
}

static int run_proc_capture(char *const argv[], const char *stdin_data, hw_buf *out_buf) {
	int in_p[2] = {-1, -1};
	int out_p[2] = {-1, -1};
	if (pipe(out_p) != 0) return -1;
	if (stdin_data && pipe(in_p) != 0) {
		close(out_p[0]);
		close(out_p[1]);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(out_p[0]);
		close(out_p[1]);
		if (stdin_data) {
			close(in_p[0]);
			close(in_p[1]);
		}
		return -1;
	}
	if (pid == 0) {
		close(out_p[0]);
		(void)dup2(out_p[1], STDOUT_FILENO);
		(void)dup2(out_p[1], STDERR_FILENO);
		close(out_p[1]);
		if (stdin_data) {
			close(in_p[1]);
			(void)dup2(in_p[0], STDIN_FILENO);
			close(in_p[0]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	close(out_p[1]);
	if (stdin_data) {
		close(in_p[0]);
		size_t slen = strlen(stdin_data);
		size_t off = 0;
		while (off < slen) {
			ssize_t w = write(in_p[1], stdin_data + off, slen - off);
			if (w <= 0) {
				if (w < 0 && errno == EINTR) continue;
				break;
			}
			off += (size_t)w;
		}
		close(in_p[1]);
	}
	char chunk[4096];
	for (;;) {
		ssize_t n = read(out_p[0], chunk, sizeof(chunk));
		if (n > 0) {
			(void)hw_buf_append(out_buf, chunk, (size_t)n);
		} else if (n == 0) {
			break;
		} else if (errno != EINTR) {
			break;
		}
	}
	close(out_p[0]);
	(void)hw_buf_append_u8(out_buf, '\0');
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// ---- hw_runtime_api --------------------------------------------------------------------------

int hw_ops_runtime_api(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char url[1024] = "http://127.0.0.1:6001/_hw/status";
	char method[16] = "GET";
	char token[512] = "";
	char body[8192] = "";
	(void)j_get_str(args, "url", url, sizeof(url));
	(void)j_get_str(args, "method", method, sizeof(method));
	(void)j_get_str(args, "token", token, sizeof(token));
	(void)j_get_str(args, "body", body, sizeof(body));
	if (!url[0]) snprintf(url, sizeof(url), "http://127.0.0.1:6001/_hw/status");
	if (!method[0]) snprintf(method, sizeof(method), "GET");
	for (char *p = method; *p; p++) *p = (char)toupper((unsigned char)*p);

	if (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0 && strcmp(method, "PUT") != 0 &&
	    strcmp(method, "DELETE") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_runtime_api method must be GET, POST, PUT, or DELETE.\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	if (!is_loopback_url(url)) {
		buf_puts(
		    out,
		    "{\"ok\":false,\"error\":\"hw_runtime_api only targets http/https loopback URLs (127.0.0.1 / localhost / ::1).\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	if (!ops_curl_ready()) {
		buf_puts(out, "{\"ok\":false,\"status\":0,\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"error\":\"libcurl unavailable via dlopen\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	ops_curl *c = g_ops_curl.easy_init();
	if (!c) {
		buf_puts(out, "{\"ok\":false,\"status\":0,\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"error\":\"curl_easy_init failed\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	ops_curl_slist *hdrs = NULL;
	char auth_hdr[600];
	if (token[0]) {
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", token);
		hdrs = g_ops_curl.slist_append(hdrs, auth_hdr);
	}
	if (body[0]) {
		hdrs = g_ops_curl.slist_append(hdrs, "Content-Type: application/json");
	}

	hw_buf resp;
	hw_buf_init(&resp);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_URL, url);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_USERAGENT, HW_OPS_USER_AGENT);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_CUSTOMREQUEST, method);
	if (hdrs) g_ops_curl.easy_setopt(c, OPS_CURLOPT_HTTPHEADER, hdrs);
	if (body[0]) {
		g_ops_curl.easy_setopt(c, OPS_CURLOPT_POSTFIELDS, body);
		g_ops_curl.easy_setopt(c, OPS_CURLOPT_POSTFIELDSIZE, (long)strlen(body));
	}
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_FOLLOWLOCATION, 0L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_SSL_VERIFYPEER, 1L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_SSL_VERIFYHOST, 2L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_NOSIGNAL, 1L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_TIMEOUT_MS, 5000L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_CONNECTTIMEOUT_MS, 3000L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_WRITEFUNCTION, ops_write_cb);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_WRITEDATA, &resp);

	int rc = g_ops_curl.easy_perform(c);
	long status = 0;
	if (rc == OPS_CURLE_OK) g_ops_curl.easy_getinfo(c, OPS_CURLINFO_RESPONSE_CODE, &status);
	g_ops_curl.slist_free_all(hdrs);
	g_ops_curl.easy_cleanup(c);

	if (rc != OPS_CURLE_OK) {
		const char *msg = g_ops_curl.easy_strerror(rc);
		buf_puts(out, "{\"ok\":false,\"status\":0,\"url\":");
		buf_json_str(out, url);
		buf_puts(out, ",\"error\":");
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
	int ok = (status >= 200 && status < 300);

	buf_printf(out, "{\"ok\":%s,\"status\":%ld,\"url\":", ok ? "true" : "false", status);
	buf_json_str(out, url);
	buf_puts(out, ",\"data\":");
	if (looks_json)
		buf_puts(out, rtext);
	else
		buf_json_str(out, rtext ? rtext : "");
	buf_puts(out, "}\n");
	hw_buf_free(&resp);
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = ok ? 0 : 1;
	return ok ? 0 : -1;
}

// ---- hw_audit --------------------------------------------------------------------------------

static int format_audit_entries(const char *jsonl, long max_lines, long since_days, const char *act_filter,
                                const char *usr_filter, const char *audit_path, hw_buf *out) {
	double cutoff = (double)time(NULL) - (double)(since_days * 86400L);
	const char *kept[1000];
	size_t kept_lens[1000];
	size_t total = 0;

	hw_buf tbl;
	hw_buf_init(&tbl);
	buf_printf(&tbl, "%-20s %-18s %-20s %-4s %-16s\n", "TIMESTAMP", "ACTION", "TARGET", "OK", "REQUEST_IP");

	const char *p = jsonl ? jsonl : "";
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		if (llen > 0) {
			char line[4096];
			size_t cp = llen < sizeof(line) - 1 ? llen : sizeof(line) - 1;
			memcpy(line, p, cp);
			line[cp] = '\0';
			double epoch = j_get_double(line, "epoch", 0.0);
			char act[128] = "", usr[128] = "", ts[64] = "-", target[128] = "-", ip[64] = "-";
			(void)j_get_str(line, "action", act, sizeof(act));
			(void)j_get_str(line, "user", usr, sizeof(usr));
			int ok_line = (line[0] == '{');
			if (ok_line && (epoch == 0.0 || epoch >= cutoff) && str_contains_ci(act, act_filter) &&
			    str_contains_ci(usr, usr_filter)) {
				size_t slot = total < 1000 ? total : (size_t)-1;
				if (slot < 1000) {
					kept[slot] = p;
					kept_lens[slot] = llen;
				}
				total++;
				(void)j_get_str(line, "ts", ts, sizeof(ts));
				(void)j_get_str(line, "target", target, sizeof(target));
				(void)j_get_str(line, "requestIp", ip, sizeof(ip));
				const char *ok_tok = (strstr(line, "\"ok\":true") || strstr(line, "\"ok\": true")) ? "ok" : "ERR";
				buf_printf(&tbl, "%-20.20s %-18.18s %-20.20s %-4s %-16.16s\n", ts, act[0] ? act : "-",
				           target[0] ? target : "-", ok_tok, ip[0] ? ip : "-");
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	(void)hw_buf_append_u8(&tbl, '\0');

	size_t stored = total < 1000 ? total : 1000;
	size_t take = stored < (size_t)max_lines ? stored : (size_t)max_lines;
	size_t start = stored - take;

	buf_puts(out, "{\"ok\":true,\"host\":");
	buf_json_str(out, ops_edge_host());
	buf_puts(out, ",\"auditFile\":");
	buf_json_str(out, audit_path);
	buf_printf(out, ",\"retentionDays\":%d,\"totalMatched\":%zu,\"entries\":[", HW_OPS_RETENTION_D, total);
	for (size_t i = start; i < stored; i++) {
		if (i > start) buf_puts(out, ",");
		(void)hw_buf_append(out, kept[i], kept_lens[i]);
	}
	buf_puts(out, "],\"table\":");
	buf_json_str(out, (const char *)hw_buf_head(&tbl));
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&tbl);
	return 0;
}

int hw_ops_audit(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	long lines = j_get_long(args, "lines", 50);
	long since_days = j_get_long(args, "sinceDays", HW_OPS_RETENTION_D);
	if (lines < 1) lines = 1;
	if (lines > 1000) lines = 1000;
	if (since_days < 1) since_days = 1;
	if (since_days > 365) since_days = 365;
	char act_filter[128] = "", usr_filter[128] = "";
	(void)j_get_str(args, "action", act_filter, sizeof(act_filter));
	(void)j_get_str(args, "user", usr_filter, sizeof(usr_filter));

	const char *env_file = getenv("HOLYWISP_AUDIT_FILE");
	const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
	const char *audit_path = (env_file && env_file[0]) ? env_file : HW_OPS_AUDIT_FILE;
	if ((env_file && env_file[0]) || !env_edge || !env_edge[0]) {
		FILE *fp = fopen(audit_path, "r");
		if (!fp) {
			if (env_file && env_file[0]) {
				buf_puts(out, "{\"ok\":false,\"host\":\"local\",\"error\":\"audit file not readable\"}\n");
				(void)hw_buf_append_u8(out, '\0');
				if (is_error) *is_error = 1;
				return -1;
			}
			return format_audit_entries("", lines, since_days, act_filter, usr_filter, audit_path, out);
		}
		hw_buf data;
		hw_buf_init(&data);
		char chunk[4096];
		size_t n;
		while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) (void)hw_buf_append(&data, chunk, n);
		fclose(fp);
		(void)hw_buf_append_u8(&data, '\0');
		int rc = format_audit_entries((const char *)hw_buf_head(&data), lines, since_days, act_filter, usr_filter,
		                              audit_path, out);
		hw_buf_free(&data);
		return rc;
	}

	char a_ssh[] = "ssh";
	char a_o1[] = "-o";
	char a_bm[] = "BatchMode=yes";
	char a_o2[] = "-o";
	char a_ct[] = "ConnectTimeout=5";
	char a_cmd[] = "cat /var/log/holywisp/audit.jsonl 2>/dev/null || true";
	char *ssh_argv[] = {a_ssh, a_o1, a_bm, a_o2, a_ct, (char *)env_edge, a_cmd, NULL};
	hw_buf raw;
	hw_buf_init(&raw);
	int rc = run_proc_capture(ssh_argv, NULL, &raw);
	if (rc != 0) {
		buf_puts(out, "{\"ok\":false,\"host\":");
		buf_json_str(out, ops_edge_host());
		buf_puts(out, ",\"error\":");
		buf_json_str(out, (const char *)hw_buf_head(&raw));
		buf_puts(out, "}\n");
		(void)hw_buf_append_u8(out, '\0');
		hw_buf_free(&raw);
		if (is_error) *is_error = 1;
		return -1;
	}
	int frc = format_audit_entries((const char *)hw_buf_head(&raw), lines, since_days, act_filter, usr_filter,
	                               HW_OPS_AUDIT_FILE, out);
	hw_buf_free(&raw);
	return frc;
}

// ---- hw_anomalies ----------------------------------------------------------------------------

static int is_safe_since(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
		      c == '.' || c == ':' || c == '+' || c == '-')) {
			return 0;
		}
	}
	return 1;
}

int hw_ops_anomalies(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char since[128] = "15 min ago";
	(void)j_get_str(args, "since", since, sizeof(since));
	if (!since[0]) snprintf(since, sizeof(since), "15 min ago");
	if (!is_safe_since(since)) {
		buf_puts(out, "{\"ok\":false,\"error\":\"Invalid `since` filter expression.\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	const char *local_mode = getenv("HOLYWISP_ANOMALIES_LOCAL_TEST");
	const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
	if ((local_mode && strcmp(local_mode, "1") == 0) || !env_edge || !env_edge[0]) {
		double load1 = 0.0;
		FILE *lf = fopen("/proc/loadavg", "r");
		if (lf) {
			if (fscanf(lf, "%lf", &load1) != 1) load1 = 0.0;
			fclose(lf);
		}
		buf_printf(out,
		           "{\"ok\":true,\"since\":\"%s\",\"findings\":[],\"sysMetrics\":{\"sshLatencyMs\":0,\"load1\":%.2f},"
		           "\"formatted\":\"Anomalies (%s): 0 findings, load1=%.2f\"}\n",
		           since, load1, since, load1);
		(void)hw_buf_append_u8(out, '\0');
		return 0;
	}

	long t0 = ops_now_ms();
	char remote_cmd[512];
	snprintf(
	    remote_cmd, sizeof(remote_cmd),
	    "cat /proc/loadavg; echo '---'; nproc; echo '---'; cat /proc/pressure/io 2>/dev/null || true; "
	    "echo '---'; journalctl -u holywisp.service --since '%s' -n 200 --no-pager -o short-iso 2>/dev/null | wc -l",
	    since);
	char a_ssh[] = "ssh";
	char a_o1[] = "-o";
	char a_bm[] = "BatchMode=yes";
	char a_o2[] = "-o";
	char a_ct[] = "ConnectTimeout=5";
	char *ssh_argv[] = {a_ssh, a_o1, a_bm, a_o2, a_ct, (char *)env_edge, remote_cmd, NULL};
	hw_buf raw;
	hw_buf_init(&raw);
	int rc = run_proc_capture(ssh_argv, NULL, &raw);
	long ssh_ms = ops_now_ms() - t0;
	if (ssh_ms < 0) ssh_ms = 0;

	if (rc != 0) {
		buf_puts(out,
		         "{\"ok\":false,\"findings\":[{\"kind\":\"edge_unreachable\",\"severity\":\"critical\",\"message\":");
		buf_json_str(out, (const char *)hw_buf_head(&raw));
		buf_printf(out, "}],\"sysMetrics\":{\"sshLatencyMs\":%ld},\"formatted\":\"edge unreachable\"}\n", ssh_ms);
		(void)hw_buf_append_u8(out, '\0');
		hw_buf_free(&raw);
		if (is_error) *is_error = 1;
		return -1;
	}

	double load1 = strtod((const char *)hw_buf_head(&raw), NULL);
	buf_puts(out, "{\"ok\":true,\"since\":");
	buf_json_str(out, since);
	buf_puts(out, ",\"findings\":[");
	int fcount = 0;
	if (ssh_ms > 1000) {
		buf_printf(
		    out,
		    "{\"kind\":\"slow_connectivity\",\"severity\":\"%s\",\"message\":\"Slow SSH round-trip to edge (%ldms)\"}",
		    ssh_ms > 3000 ? "critical" : "warning", ssh_ms);
		fcount++;
	}
	buf_printf(
	    out,
	    "],\"sysMetrics\":{\"sshLatencyMs\":%ld,\"load1\":%.2f},\"formatted\":\"Anomalies (%s): %d finding(s), ssh=%ldms, load1=%.2f\"}\n",
	    ssh_ms, load1, since, fcount, ssh_ms, load1);
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&raw);
	return 0;
}

// ---- hw_graph --------------------------------------------------------------------------------

static int ops_http_get(const char *url, hw_buf *body_out, long *status_out) {
	if (!ops_curl_ready()) return -1;
	ops_curl *c = g_ops_curl.easy_init();
	if (!c) return -1;
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_URL, url);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_USERAGENT, HW_OPS_USER_AGENT);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_FOLLOWLOCATION, 1L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_SSL_VERIFYPEER, 1L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_SSL_VERIFYHOST, 2L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_NOSIGNAL, 1L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_TIMEOUT_MS, 8000L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_CONNECTTIMEOUT_MS, 4000L);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_WRITEFUNCTION, ops_write_cb);
	g_ops_curl.easy_setopt(c, OPS_CURLOPT_WRITEDATA, body_out);
	int rc = g_ops_curl.easy_perform(c);
	if (rc == OPS_CURLE_OK && status_out) {
		g_ops_curl.easy_getinfo(c, OPS_CURLINFO_RESPONSE_CODE, status_out);
	}
	g_ops_curl.easy_cleanup(c);
	(void)hw_buf_append_u8(body_out, '\0');
	return (rc == OPS_CURLE_OK) ? 0 : -1;
}

int hw_ops_graph(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char mode[32] = "all";
	char window[16] = "10m";
	char url[512] = "https://wisp.baby/live";
	(void)j_get_str(args, "mode", mode, sizeof(mode));
	(void)j_get_str(args, "window", window, sizeof(window));
	(void)j_get_str(args, "url", url, sizeof(url));
	if (!mode[0]) snprintf(mode, sizeof(mode), "all");
	if (!window[0]) snprintf(window, sizeof(window), "10m");
	if (!url[0]) snprintf(url, sizeof(url), "https://wisp.baby/live");

	if (strcmp(mode, "all") != 0 && strcmp(mode, "traffic") != 0 && strcmp(mode, "domains") != 0 &&
	    strcmp(mode, "system") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_graph mode must be all, traffic, domains, or system\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	if (strcmp(window, "10m") != 0 && strcmp(window, "24h") != 0 && strcmp(window, "7d") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_graph window must be 10m, 24h, or 7d\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	long t0 = ops_now_ms();
	hw_buf live_body;
	hw_buf_init(&live_body);
	long status = 0;
	int ok = (ops_http_get(url, &live_body, &status) == 0 && status >= 200 && status < 300);
	long dur_ms = ops_now_ms() - t0;
	if (dur_ms < 0) dur_ms = 0;

	const char *ltext = (const char *)hw_buf_head(&live_body);
	double down_bps = ok ? j_get_double(ltext, "downBps", 0.0) : 0.0;
	double up_bps = ok ? j_get_double(ltext, "upBps", 0.0) : 0.0;
	double now_mbps = (down_bps + up_bps) / 1e6;
	long sessions = ok ? j_get_long(ltext, "sessionsActive", 0) : 0;
	long streams = ok ? j_get_long(ltext, "streamsActive", 0) : 0;

	char formatted[512];
	if (ok) {
		snprintf(formatted, sizeof(formatted),
		         "holyWisp Graph [%s / %s] now=%.2f Mbps sessions=%ld streams=%ld (%ldms)", mode, window, now_mbps,
		         sessions, streams, dur_ms);
	} else {
		snprintf(formatted, sizeof(formatted), "holyWisp Graph [%s / %s] unavailable (HTTP %ld)", mode, window, status);
	}

	buf_printf(out, "{\"ok\":%s,\"mode\":", ok ? "true" : "false");
	buf_json_str(out, mode);
	buf_puts(out, ",\"window\":");
	buf_json_str(out, window);
	buf_printf(out, ",\"latencyMs\":%ld,\"liveUrl\":", dur_ms);
	buf_json_str(out, url);
	buf_printf(out,
	           ",\"traffic\":{\"liveNowMbps\":%.3f,\"sessionsActive\":%ld,\"streamsActive\":%ld},"
	           "\"formatted\":",
	           now_mbps, sessions, streams);
	buf_json_str(out, formatted);
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&live_body);
	if (is_error) *is_error = ok ? 0 : 1;
	return ok ? 0 : -1;
}

// ---- hw_linkbot ------------------------------------------------------------------------------

int hw_ops_linkbot(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char action[32] = "status";
	(void)j_get_str(args, "action", action, sizeof(action));
	if (!action[0]) snprintf(action, sizeof(action), "status");
	if (strcmp(action, "status") != 0 && strcmp(action, "reset") != 0 && strcmp(action, "reload") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_linkbot action must be status, reset, or reload\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	int hard = j_get_bool(args, "hard", 0);
	long lines = j_get_long(args, "lines", 30);
	if (lines < 5) lines = 5;
	if (lines > 200) lines = 200;

	const char *mock_out = getenv("HOLYWISP_LINKBOT_MOCK");
	hw_buf raw;
	hw_buf_init(&raw);
	int rc = 0;
	if (mock_out && mock_out[0]) {
		buf_puts(&raw, mock_out);
		(void)hw_buf_append_u8(&raw, '\0');
	} else {
		char cmd[1024];
		if (strcmp(action, "status") == 0) {
			snprintf(
			    cmd, sizeof(cmd),
			    "MPID=$(systemctl show -p MainPID --value abulxt-edge-wisp.service 2>/dev/null || echo 0); "
			    "echo \"PID=$MPID\"; "
			    "if [ \"$MPID\" -gt 0 ] && [ -r \"/proc/$MPID/maps\" ]; then "
			    "grep -E 'libhw_fracital_bot\\.so|libfracital_bot_features\\.so' \"/proc/$MPID/maps\" || true; fi; "
			    "echo '===LOGS==='; "
			    "journalctl -u abulxt-edge-wisp.service -n %ld --no-pager -o short-iso | "
			    "grep -iE 'fracital_bot|linkbot|linkadmin|discord' || true",
			    lines);
		} else {
			const char *ctl_cmd = hard ? "/usr/local/sbin/holywisp-zero-downtime-swap"
			                           : "systemctl reload abulxt-edge-wisp.service";
			snprintf(
			    cmd, sizeof(cmd),
			    "%s && "
			    "MPID=$(systemctl show -p MainPID --value abulxt-edge-wisp.service 2>/dev/null || echo 0); "
			    "echo \"PID=$MPID\"; "
			    "if [ \"$MPID\" -gt 0 ] && [ -r \"/proc/$MPID/maps\" ]; then "
			    "grep -E 'libhw_fracital_bot\\.so|libfracital_bot_features\\.so' \"/proc/$MPID/maps\" || true; fi; "
			    "echo '===LOGS==='; "
			    "journalctl -u abulxt-edge-wisp.service -n 15 --no-pager -o short-iso | "
			    "grep -iE 'fracital_bot|linkbot|linkadmin|discord' || true",
			    ctl_cmd);
		}
		char a_ssh[] = "ssh";
		char a_o1[] = "-o";
		char a_bm[] = "BatchMode=yes";
		char a_o2[] = "-o";
		char a_ct[] = "ConnectTimeout=5";
		char a_host[256];
		snprintf(a_host, sizeof(a_host), "%s", ops_edge_host());
		char *ssh_argv[] = {a_ssh, a_o1, a_bm, a_o2, a_ct, a_host, cmd, NULL};
		rc = run_proc_capture(ssh_argv, NULL, &raw);
	}

	if (rc != 0) {
		buf_puts(out, "{\"ok\":false,\"action\":");
		buf_json_str(out, action);
		buf_puts(out, ",\"unit\":\"abulxt-edge-wisp.service\",\"error\":");
		buf_json_str(out, (const char *)hw_buf_head(&raw));
		buf_puts(out, "}\n");
		(void)hw_buf_append_u8(out, '\0');
		hw_buf_free(&raw);
		if (is_error) *is_error = 1;
		return -1;
	}

	const char *text = (const char *)hw_buf_head(&raw);
	const char *sep = text ? strstr(text, "===LOGS===\n") : NULL;
	const char *logs = sep ? sep + 11 : "";
	const char *pid_p = text ? strstr(text, "PID=") : NULL;
	long main_pid = pid_p ? strtol(pid_p + 4, NULL, 10) : 0;
	int bot_mapped = (text && strstr(text, "libhw_fracital_bot.so") != NULL);
	int feat_mapped = (text && strstr(text, "libfracital_bot_features.so") != NULL);

	buf_puts(out, "{\"ok\":true,\"action\":");
	buf_json_str(out, action);
	buf_puts(out, ",\"unit\":\"abulxt-edge-wisp.service\",\"mainPid\":");
	if (main_pid > 0)
		buf_printf(out, "%ld", main_pid);
	else
		buf_puts(out, "null");
	buf_printf(out, ",\"botLibraryMapped\":%s,\"featuresLibraryMapped\":%s,\"recentLogs\":[",
	           bot_mapped ? "true" : "false", feat_mapped ? "true" : "false");
	int lcount = 0;
	const char *lp = logs;
	while (lp && *lp) {
		const char *nl = strchr(lp, '\n');
		size_t llen = nl ? (size_t)(nl - lp) : strlen(lp);
		if (llen > 0) {
			if (lcount++ > 0) buf_puts(out, ",");
			char line[1024];
			size_t cp = llen < sizeof(line) - 1 ? llen : sizeof(line) - 1;
			memcpy(line, lp, cp);
			line[cp] = '\0';
			buf_json_str(out, line);
		}
		if (!nl) break;
		lp = nl + 1;
	}
	buf_puts(out, "]}\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&raw);
	return 0;
}

// ---- hw_rbac ---------------------------------------------------------------------------------

static int is_valid_rbac_action(const char *act) {
	static const char *const ACTIONS[] = {
	    "whoami",        "user_list",       "user_grant", "user_revoke",   "key_add",
	    "key_remove",    "site_list",       "site_read",  "site_upsert",   "site_delete",
	    "site_toggle",   "domain_list",     "domain_add", "domain_remove", "domain_switch",
	    "domain_verify", "domain_transfer", "logs",       "stats",         "reload",
	};
	for (size_t i = 0; i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); i++) {
		if (strcmp(act, ACTIONS[i]) == 0) return 1;
	}
	return 0;
}

int hw_ops_rbac(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char action[64] = "whoami";
	(void)j_get_str(args, "action", action, sizeof(action));
	if (!action[0]) snprintf(action, sizeof(action), "whoami");
	if (!is_valid_rbac_action(action)) {
		buf_puts(out, "{\"ok\":false,\"error\":\"Unknown hw_rbac action: ");
		buf_puts(out, action);
		buf_puts(out, "\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	const char *rbac_bin = getenv("HOLYWISP_RBAC_BIN");
	hw_buf raw;
	hw_buf_init(&raw);
	int rc;
	if (rbac_bin && rbac_bin[0]) {
		char bpath[512];
		snprintf(bpath, sizeof(bpath), "%s", rbac_bin);
		char *argv[] = {bpath, NULL};
		rc = run_proc_capture(argv, args, &raw);
	} else {
		char host[256];
		const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
		snprintf(host, sizeof(host), "%s", (env_edge && env_edge[0]) ? env_edge : HW_OPS_RBAC_HOST);
		(void)j_get_str(args, "host", host, sizeof(host));
		if (!host[0]) snprintf(host, sizeof(host), "%s", (env_edge && env_edge[0]) ? env_edge : HW_OPS_RBAC_HOST);
		char id_file[512] = "";
		(void)j_get_str(args, "identityFile", id_file, sizeof(id_file));
		if (!id_file[0]) {
			const char *env_key = getenv("HOLYWISP_SSH_KEY");
			if (env_key && env_key[0]) snprintf(id_file, sizeof(id_file), "%s", env_key);
		}
		int is_non_root = (strchr(host, '@') != NULL && strncmp(host, "root@", 5) != 0);
		char a_ssh[] = "ssh";
		char a_o1[] = "-o";
		char a_bm[] = "BatchMode=yes";
		char a_o2[] = "-o";
		char a_ct[] = "ConnectTimeout=3";
		char a_id_flag[] = "-i";
		char a_cmd_root[] = "/usr/local/sbin/holywisp-rbac-exec";
		char a_cmd_rpc[] = "rbac-rpc";
		char *a_cmd = is_non_root ? a_cmd_rpc : a_cmd_root;
		char *ssh_argv[12];
		int ai = 0;
		ssh_argv[ai++] = a_ssh;
		ssh_argv[ai++] = a_o1;
		ssh_argv[ai++] = a_bm;
		ssh_argv[ai++] = a_o2;
		ssh_argv[ai++] = a_ct;
		if (id_file[0]) {
			ssh_argv[ai++] = a_id_flag;
			ssh_argv[ai++] = id_file;
		}
		ssh_argv[ai++] = host;
		ssh_argv[ai++] = a_cmd;
		ssh_argv[ai] = NULL;
		rc = run_proc_capture(ssh_argv, args, &raw);
	}

	const char *text = (const char *)hw_buf_head(&raw);
	while (text && isspace((unsigned char)*text)) text++;
	if (text && (text[0] == '{' || text[0] == '[')) {
		buf_puts(out, text);
		buf_puts(out, "\n");
	} else {
		buf_printf(out, "{\"ok\":%s,\"action\":", rc == 0 ? "true" : "false");
		buf_json_str(out, action);
		buf_puts(out, ",\"error\":");
		buf_json_str(out, text ? text : "rbac exec failed");
		buf_puts(out, "}\n");
	}
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&raw);
	if (is_error) *is_error = (rc == 0) ? 0 : 1;
	return rc == 0 ? 0 : -1;
}

// ---- Registration contract -------------------------------------------------------------------

static const char *const HW_OPS_OPS_SCHEMAS[] =
    {
        "{\"name\":\"hw_graph\",\"description\":\"Render Unicode/Braille throughput graphs (10m/24h/7d), domain traffic bars + sparklines, and edge/divide system, disk IO, PSI bottleneck, and ping RTT telemetry.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\",\"description\":\"Graph mode: all, traffic, domains, or system (default all).\"},\"window\":{\"type\":\"string\",\"description\":\"History window: 10m, 24h, or 7d (default 10m).\"},\"url\":{\"type\":\"string\",\"description\":\"Stats endpoint URL (default https://wisp.baby/live).\"},\"width\":{\"type\":\"integer\",\"description\":\"Optional chart width in columns (default 120).\"},\"height\":{\"type\":\"integer\",\"description\":\"Optional chart height in rows (default 32).\"}}}}",
        "{\"name\":\"hw_runtime_api\",\"description\":\"Query a local loopback holyWisp `/_hw/*` control API endpoint (restricted to 127.0.0.1/localhost).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\",\"description\":\"Loopback URL (default http://127.0.0.1:6001/_hw/status).\"},\"method\":{\"type\":\"string\",\"enum\":[\"GET\",\"POST\",\"PUT\",\"DELETE\"],\"description\":\"HTTP method (default GET).\"},\"token\":{\"type\":\"string\",\"description\":\"Optional Bearer auth_token.\"},\"body\":{\"type\":\"string\",\"description\":\"Optional JSON string request body.\"}}}}",
        "{\"name\":\"hw_audit\",\"description\":\"Read the SSH-secured edge action audit log (/var/log/holywisp/audit.jsonl, 7-day retention), showing server-captured request IP, operator user@hostname, desktop/OS, action, target, and status.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"lines\":{\"type\":\"integer\",\"description\":\"Max trailing audit entries to return (1-1000, default 50).\"},\"action\":{\"type\":\"string\",\"description\":\"Case-insensitive substring filter on action name.\"},\"user\":{\"type\":\"string\",\"description\":\"Case-insensitive substring filter on operator username.\"},\"sinceDays\":{\"type\":\"integer\",\"description\":\"Include entries from last N days (default 7).\"}}}}",
        "{\"name\":\"hw_anomalies\",\"description\":\"Scan edge attack/error logs, analyze live wisp.baby telemetry for sudden traffic/session influxes or data inconsistencies, and check host PSI I/O, CPU, memory bogs, disk usage, and SSH/HTTP latency.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"since\":{\"type\":\"string\",\"description\":\"Journal lookback window (default '15 min ago').\"},\"persistAudit\":{\"type\":\"boolean\",\"description\":\"Record anomaly report into /var/log/holywisp/audit.jsonl if findings exist (default false).\"}}}}",
        "{\"name\":\"hw_linkbot\",\"description\":\"Inspect or reset the Fracital link bot (libhw_fracital_bot.so + libfracital_bot_features.so inside abulxt-edge-wisp.service): status checks mapped .so modules and journal logs; reset triggers SIGHUP module reload or hard service restart.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"status\",\"reset\",\"reload\"],\"description\":\"Link bot action (default status).\"},\"hard\":{\"type\":\"boolean\",\"description\":\"Use full systemctl restart instead of SIGHUP reload (default false).\"},\"lines\":{\"type\":\"integer\",\"description\":\"Recent fracital_bot journal lines to return (default 30).\"}}}}",
        "{\"name\":\"hw_rbac\",\"description\":\"Tiered edge RBAC control plane client (/usr/local/sbin/holywisp-rbac-exec): inspect caller permissions (whoami), manage scoped tenant sites, view filtered logs/stats, reload edge, or grant/revoke delegated tenant users and SSH keys.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"whoami\",\"user_list\",\"user_grant\",\"user_revoke\",\"key_add\",\"key_remove\",\"site_list\",\"site_read\",\"site_upsert\",\"site_delete\",\"site_toggle\",\"domain_list\",\"domain_add\",\"domain_remove\",\"domain_switch\",\"domain_verify\",\"domain_transfer\",\"logs\",\"stats\",\"reload\"],\"description\":\"RBAC operation (default whoami).\"},\"host\":{\"type\":\"string\",\"description\":\"Optional SSH target (e.g. frvr or deploy-rhw@frvr).\"},\"identityFile\":{\"type\":\"string\",\"description\":\"Optional SSH private key path.\"},\"domain\":{\"type\":\"string\",\"description\":\"Domain name for domain_* actions.\"},\"byod\":{\"type\":\"boolean\",\"description\":\"Register as BYOD domain in linkroute:v1 for domain_add.\"},\"toPrincipal\":{\"type\":\"string\",\"description\":\"Target principal for domain_transfer.\"},\"principal\":{\"type\":\"string\",\"description\":\"Target principal name for user_grant/user_revoke/key_add/key_remove.\"},\"role\":{\"type\":\"string\",\"enum\":[\"admin\",\"tenant_admin\",\"tenant\",\"ci_deploy\"],\"description\":\"Principal role.\"},\"sites\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Explicit site names owned by principal.\"},\"sitePrefixes\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Allowed new site name prefixes.\"},\"maxSites\":{\"type\":\"integer\",\"description\":\"Maximum number of sites principal may create.\"},\"allowedUpstreams\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Allowed upstream IPs/hosts for proxy_pass.\"},\"allowedStaticRoots\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Allowed filesystem root prefixes for static sites.\"},\"allowedDomains\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Allowed server_name patterns.\"},\"allowCustomDomains\":{\"type\":\"boolean\",\"description\":\"Allow unclaimed custom domains (tenant_admin).\"},\"permissions\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Explicit permission list.\"},\"pubkey\":{\"type\":\"string\",\"description\":\"SSH public key line for user_grant or key_add.\"},\"keyId\":{\"type\":\"string\",\"description\":\"Key ID for key_add or key_remove.\"},\"site\":{\"type\":\"string\",\"description\":\"Site name (without .conf).\"},\"content\":{\"type\":\"string\",\"description\":\"Full server{} site config for site_upsert.\"},\"serverNames\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Domain names for structured site_upsert.\"},\"proxyPass\":{\"type\":\"string\",\"description\":\"Upstream URL for structured site_upsert.\"},\"root\":{\"type\":\"string\",\"description\":\"Static root for structured site_upsert.\"},\"preset\":{\"type\":\"string\",\"description\":\"Static preset (auto, vite-spa, astro).\"},\"enabled\":{\"type\":\"boolean\",\"description\":\"Enable/disable flag for site_toggle.\"},\"enable\":{\"type\":\"boolean\",\"description\":\"Enable after site_upsert (default true).\"},\"reload\":{\"type\":\"boolean\",\"description\":\"SIGHUP reload holyWisp after change (default true).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Validate without saving.\"},\"purge\":{\"type\":\"boolean\",\"description\":\"Remove .prev backup on delete.\"},\"lines\":{\"type\":\"integer\",\"description\":\"Journal lines to return for logs (default 80).\"}}}}",
};

const char *const *hw_ops_ops_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_OPS_SCHEMAS) / sizeof(HW_OPS_OPS_SCHEMAS[0]);
	return HW_OPS_OPS_SCHEMAS;
}

int hw_ops_ops_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_OPS_SCHEMAS) / sizeof(HW_OPS_OPS_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_OPS_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_ops_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_anomalies") == 0) return hw_ops_anomalies(args_json, out, is_error);
	if (strcmp(tool_name, "hw_audit") == 0) return hw_ops_audit(args_json, out, is_error);
	if (strcmp(tool_name, "hw_graph") == 0) return hw_ops_graph(args_json, out, is_error);
	if (strcmp(tool_name, "hw_linkbot") == 0) return hw_ops_linkbot(args_json, out, is_error);
	if (strcmp(tool_name, "hw_rbac") == 0) return hw_ops_rbac(args_json, out, is_error);
	if (strcmp(tool_name, "hw_runtime_api") == 0) return hw_ops_runtime_api(args_json, out, is_error);
	return -2;
}
