/*
 * src/mcp/hw_ops_libs.c - Pure C11 implementation of hw_libs_health MCP tool.
 *
 * Uses runtime hw_sys_dlopen(libcurl) for optional endpoint probing with zero
 * build-time third-party dependency.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_libs.h"

#include "holywisp/sys.h"

#include "hw_ops_test.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Runtime dlopen(libcurl) ABI -------------------------------------------------------------

typedef void libs_curl;
typedef size_t (*libs_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	LIBS_CURLE_OK = 0,
	LIBS_CURLOPT_URL = 10002,
	LIBS_CURLOPT_USERAGENT = 10018,
	LIBS_CURLOPT_FOLLOWLOCATION = 52,
	LIBS_CURLOPT_MAXREDIRS = 68,
	LIBS_CURLOPT_SSL_VERIFYPEER = 64,
	LIBS_CURLOPT_SSL_VERIFYHOST = 81,
	LIBS_CURLOPT_NOSIGNAL = 99,
	LIBS_CURLOPT_TIMEOUT_MS = 155,
	LIBS_CURLOPT_CONNECTTIMEOUT_MS = 156,
	LIBS_CURLOPT_WRITEFUNCTION = 20011,
	LIBS_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct libs_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	libs_curl *(*easy_init)(void);
	void (*easy_cleanup)(libs_curl *c);
	int (*easy_setopt)(libs_curl *c, int opt, ...);
	int (*easy_perform)(libs_curl *c);
	int (*easy_getinfo)(libs_curl *c, int info, ...);
} libs_curl_api;

static libs_curl_api g_libs_curl;
static pthread_once_t g_libs_curl_once = PTHREAD_ONCE_INIT;

static void libs_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_libs_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                        \
	do {                                                            \
		void *p_ = hw_sys_dlsym(h, #sym);                           \
		if (!p_) {                                                  \
			hw_sys_dlclose(h);                                      \
			g_libs_curl.loaded = -1;                                \
			return;                                                 \
		}                                                           \
		memcpy(&g_libs_curl.field, &p_, sizeof(g_libs_curl.field)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
#undef LOAD_SYM
	g_libs_curl.handle = h;
	(void)g_libs_curl.global_init(3L);
	g_libs_curl.loaded = 1;
}

static size_t discard_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	(void)ptr;
	(void)ud;
	return size * nmemb;
}

static int probe_endpoint_http(const char *url, long *status_out, uint64_t *latency_ms_out) {
	if (status_out) *status_out = 0;
	if (latency_ms_out) *latency_ms_out = 0;
	pthread_once(&g_libs_curl_once, libs_curl_load_once);
	if (g_libs_curl.loaded != 1) return -1;
	libs_curl *c = g_libs_curl.easy_init();
	if (!c) return -1;

	uint64_t t0 = hw_dt_now_ms();
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_URL, url);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_USERAGENT, "holywisp-mcp/2.0-c11");
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_FOLLOWLOCATION, 1L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_MAXREDIRS, 3L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_SSL_VERIFYPEER, 1L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_SSL_VERIFYHOST, 2L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_NOSIGNAL, 1L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_TIMEOUT_MS, 5000L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_CONNECTTIMEOUT_MS, 3000L);
	g_libs_curl.easy_setopt(c, LIBS_CURLOPT_WRITEFUNCTION, (libs_curl_write_fn)discard_write_cb);

	int rc = g_libs_curl.easy_perform(c);
	long code = 0;
	if (rc == LIBS_CURLE_OK) (void)g_libs_curl.easy_getinfo(c, LIBS_CURLINFO_RESPONSE_CODE, &code);
	g_libs_curl.easy_cleanup(c);
	if (status_out) *status_out = code;
	if (latency_ms_out) *latency_ms_out = hw_dt_now_ms() - t0;
	return rc == LIBS_CURLE_OK ? 0 : -1;
}

// ---- Known library probe table (matches mcp/lib/backbone_ops.mjs) ----------------------------

typedef struct lib_probe_def {
	const char *stem;
	const char *url;
	const char *mount;
	int accept_403;
} lib_probe_def;

static const lib_probe_def g_known_probes[] = {
    {"libstomp_edge", "https://stomp.fracit.al/api/status", "/stomp/sync-relay/", 0},
    {"libhw_holt", "https://fracit.al/_holt/health", "/_holt/", 1},
    {"libhw_flyinggorilla", "https://pages.eli.gift/fg/", "/_fg/", 0},
    {"libhw_kewl", "https://k.eli.gift/_kewl/health", "/_kewl/", 0},
    {"libhw_v8", "https://k.eli.gift/_kewl/health", "v8", 0},
    {"libhw_krunknative", "https://coordinator.krunk.io/health", "/knet/", 0},
};

static const lib_probe_def *find_probe(const char *file) {
	if (!file) return NULL;
	char stem[128];
	snprintf(stem, sizeof(stem), "%s", file);
	size_t n = strlen(stem);
	if (n > 3 && strcmp(stem + n - 3, ".so") == 0) stem[n - 3] = '\0';
	for (size_t i = 0; i < sizeof(g_known_probes) / sizeof(g_known_probes[0]); i++) {
		if (strcmp(g_known_probes[i].stem, stem) == 0) return &g_known_probes[i];
	}
	return NULL;
}

static void buf_puts(hw_buf *b, const char *s) {
	if (!b || !s) return;
	(void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	if (!b || !fmt) return;
	char stack[1024];
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(stack, sizeof(stack), fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return;
	}
	if ((size_t)n < sizeof(stack)) {
		(void)hw_buf_append(b, stack, (size_t)n);
		va_end(ap2);
		return;
	}
	char *heap = malloc((size_t)n + 1);
	if (heap) {
		vsnprintf(heap, (size_t)n + 1, fmt, ap2);
		(void)hw_buf_append(b, heap, (size_t)n);
		free(heap);
	}
	va_end(ap2);
}

static void buf_nul(hw_buf *b) {
	if (!b) return;
	if (hw_buf_reserve(b, 1) == 0) b->data[b->len] = '\0';
}

// Remote POSIX sh script that outputs TSV lines:
//   PID\t<pid>
//   LIB\t<file>\t<path>\t<size>\t<mtime>\t<prev>\t<abi>\t<health>\t<loaded>\t<stale>
static const char *REMOTE_LIBS_SCRIPT =
    "mpid=\"\";"
    "for u in holywisp.service abulxt-edge-wisp.service abulxt-edge-wisp-green.service abulxt-edge-wisp-blue.service; do "
    "  if [ \"$(systemctl is-active \"$u\" 2>/dev/null)\" = \"active\" ]; then "
    "    p=\"$(systemctl show -p MainPID --value \"$u\" 2>/dev/null)\"; "
    "    case \"$p\" in [1-9]*) mpid=\"$p\"; break;; esac; "
    "  fi; "
    "done; "
    "if [ -z \"$mpid\" ]; then mpid=\"$(pidof holywisp 2>/dev/null | awk '{print $1}')\"; fi; "
    "printf 'PID\\t%s\\n' \"$mpid\"; "
    "maps=\"\"; [ -n \"$mpid\" ] && [ -r \"/proc/$mpid/maps\" ] && maps=\"$(cat \"/proc/$mpid/maps\" 2>/dev/null)\"; "
    "for p in /usr/lib/holywisp/apps/*.so; do "
    "  [ -e \"$p\" ] || continue; "
    "  name=\"$(basename \"$p\")\"; "
    "  sz=\"$(stat -c %s \"$p\" 2>/dev/null || echo 0)\"; "
    "  mt=\"$(stat -c %Y \"$p\" 2>/dev/null || echo 0)\"; "
    "  prev=0; [ -e \"$p.prev\" ] && prev=1; "
    "  nm_out=\"$(nm -D --defined-only \"$p\" 2>/dev/null)\"; "
    "  abi=0; echo \"$nm_out\" | grep -q hw_app_module_v1 && abi=1; "
    "  hlth=0; echo \"$nm_out\" | grep -q hw_app_health_v1 && hlth=1; "
    "  ld=0; st=0; "
    "  if [ -n \"$maps\" ] && echo \"$maps\" | grep -Fq \"$p\"; then "
    "    ld=1; "
    "    echo \"$maps\" | grep -F \"$p\" | grep -q '(deleted)' && st=1; "
    "  fi; "
    "  printf 'LIB\\t%s\\t%s\\t%s\\t%s\\t%s\\t%s\\t%s\\t%s\\t%s\\n' \"$name\" \"$p\" \"$sz\" \"$mt\" \"$prev\" \"$abi\" \"$hlth\" \"$ld\" \"$st\"; "
    "done";

int hw_ops_libs_health(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	int check_endpoints = hw_dt_json_get_bool(args_json, "checkEndpoints", 1);
	const char *env_host = getenv("HOLYWISP_EDGE_HOST");
	int use_ssh = (env_host && env_host[0]);
	const char *host = use_ssh ? env_host : "local";

	if (use_ssh && !hw_dt_is_safe_id(host)) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Invalid HOLYWISP_EDGE_HOST\"}");
		buf_nul(out);
		return -1;
	}

	const char *ssh_argv[] = {"ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", host, REMOTE_LIBS_SCRIPT, NULL};
	const char *local_argv[] = {"sh", "-c", REMOTE_LIBS_SCRIPT, NULL};
	const char *const *argv = use_ssh ? ssh_argv : local_argv;
	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int ec = -1, sig = 0;
	uint64_t dur = 0;
	int rc = hw_dt_run_argv(argv, NULL, NULL, 15000ULL, &so, &se, &ec, &sig, &dur);
	if (rc != 0) {
		if (is_error) *is_error = 1;
		const char *emsg = (se.data && se.len) ? (const char *)se.data : "ssh inspection failed";
		buf_puts(out, "{\"ok\":false,\"stage\":\"libs-health\",\"host\":");
		hw_dt_buf_append_json_str(out, host);
		buf_printf(out, ",\"exitCode\":%d,\"durationMs\":%llu,\"error\":", ec, (unsigned long long)dur);
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&so);
		hw_buf_free(&se);
		return -1;
	}

	int main_pid = 0;
	int lib_count = 0;
	int unhealthy_count = 0;
	hw_buf libs_json, table_buf;
	hw_buf_init(&libs_json);
	hw_buf_init(&table_buf);
	buf_puts(&libs_json, "[");
	buf_puts(&table_buf, "library               mapped  abi        status               http  size\n");

	const char *p = so.data ? (const char *)so.data : "";
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len > 0) {
			char line[1024];
			size_t cl = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
			memcpy(line, p, cl);
			line[cl] = '\0';
			if (strncmp(line, "PID\t", 4) == 0) {
				main_pid = atoi(line + 4);
			} else if (strncmp(line, "LIB\t", 4) == 0) {
				char *toks[10] = {0};
				int nt = 0;
				char *save = NULL;
				for (char *t = strtok_r(line + 4, "\t", &save); t && nt < 9; t = strtok_r(NULL, "\t", &save)) {
					toks[nt++] = t;
				}
				if (nt >= 9) {
					const char *file = toks[0];
					const char *path = toks[1];
					long long sz = atoll(toks[2]);
					long long mt = atoll(toks[3]);
					int has_prev = atoi(toks[4]);
					int has_abi = atoi(toks[5]);
					int has_health = atoi(toks[6]);
					int loaded = atoi(toks[7]);
					int stale = atoi(toks[8]);

					int has_ep = 0, ep_ok = 1;
					long http_status = 0;
					uint64_t lat_ms = 0;
					const lib_probe_def *pd = check_endpoints ? find_probe(file) : NULL;
					if (pd) {
						has_ep = 1;
						int prc = probe_endpoint_http(pd->url, &http_status, &lat_ms);
						if (prc == 0) {
							ep_ok = (http_status >= 200 && http_status < 400) || (pd->accept_403 && http_status == 403);
						} else {
							ep_ok = 0;
						}
					}

					const char *status = stale                           ? "stale-reload-needed"
					                     : (has_ep && !ep_ok)            ? "unhealthy"
					                     : (loaded || (has_ep && ep_ok)) ? "healthy"
					                                                     : "on-disk";
					if (strcmp(status, "unhealthy") == 0 || strcmp(status, "stale-reload-needed") == 0) {
						unhealthy_count++;
					}

					if (lib_count > 0) buf_puts(&libs_json, ",");
					buf_puts(&libs_json, "{\"file\":");
					hw_dt_buf_append_json_str(&libs_json, file);
					buf_puts(&libs_json, ",\"path\":");
					hw_dt_buf_append_json_str(&libs_json, path);
					buf_printf(
					    &libs_json,
					    ",\"sizeBytes\":%lld,\"mtime\":%lld,\"hasPrevBackup\":%s,\"hasAbiV1\":%s,\"hasHealthV1\":%s,\"loadedInProcess\":%s,\"staleDeletedMapping\":%s",
					    sz, mt, has_prev ? "true" : "false", has_abi ? "true" : "false", has_health ? "true" : "false",
					    loaded ? "true" : "false", stale ? "true" : "false");
					if (has_ep) {
						buf_puts(&libs_json, ",\"healthEndpoint\":");
						hw_dt_buf_append_json_str(&libs_json, pd->url);
						buf_puts(&libs_json, ",\"mount\":");
						hw_dt_buf_append_json_str(&libs_json, pd->mount);
						buf_printf(&libs_json, ",\"endpointOk\":%s,\"httpStatus\":%ld,\"latencyMs\":%llu",
						           ep_ok ? "true" : "false", http_status, (unsigned long long)lat_ms);
					}
					buf_puts(&libs_json, ",\"status\":");
					hw_dt_buf_append_json_str(&libs_json, status);
					buf_puts(&libs_json, "}");

					buf_printf(&table_buf, "%-21s %-7s %-10s %-20s %4ld  %lld KB\n", file,
					           loaded ? (stale ? "STALE" : "yes") : "no",
					           has_health ? "v1+health" : (has_abi ? "v1" : "aux"), status, http_status, sz / 1024);
					lib_count++;
				}
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	buf_puts(&libs_json, "]");
	buf_nul(&libs_json);
	buf_nul(&table_buf);

	buf_puts(out, "{\"ok\":true,\"host\":");
	hw_dt_buf_append_json_str(out, host);
	buf_puts(out, ",\"mainPid\":");
	if (main_pid > 0)
		buf_printf(out, "%d", main_pid);
	else
		buf_puts(out, "null");
	buf_printf(out, ",\"count\":%d,\"unhealthyCount\":%d,\"libs\":%s,\"table\":", lib_count, unhealthy_count,
	           libs_json.data ? (const char *)libs_json.data : "[]");
	hw_dt_buf_append_json_str(out, table_buf.data ? (const char *)table_buf.data : "");
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&libs_json);
	hw_buf_free(&table_buf);
	hw_buf_free(&so);
	hw_buf_free(&se);
	return 0;
}

// ---- Registration table (schema copied verbatim from mcp/server.mjs) -------------------------

static const char *const LIBS_TOOL_SCHEMAS[] = {
    "{\"name\":\"hw_libs_health\",\"description\":\"Inspect every .so module in edge /usr/lib/holywisp/apps/, check ABI symbols (hw_app_module_v1 / hw_app_health_v1), verify live /proc/<pid>/maps loaded/stale state, and probe per-library HTTP health endpoints.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"checkEndpoints\":{\"type\":\"boolean\",\"description\":\"Probe live HTTP health endpoints for mapped libraries (default true).\"}}}}",
};

const char *const *hw_ops_libs_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(LIBS_TOOL_SCHEMAS) / sizeof(LIBS_TOOL_SCHEMAS[0]);
	return LIBS_TOOL_SCHEMAS;
}

int hw_ops_libs_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	return add_tool(LIBS_TOOL_SCHEMAS[0], ud);
}

int hw_ops_libs_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name || strcmp(tool_name, "hw_libs_health") != 0) return 0;
	(void)hw_ops_libs_health(args_json, out, is_error);
	return 1;
}
