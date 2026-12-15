/*
 * apps/powermouse.c - First-party in-process C11 powerMouse / STomp backend module
 * (`use powermouse [wisp_url];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Replaces Node/Express demo/server.js in the same address space as holyWisp:
 *   - GET /config.js         (window.BROWSER_CONFIG, Cache-Control: no-store)
 *   - GET /api/status        (uptime, version, engine, cached build info)
 *   - GET /api/tor           ({"state":"client"})
 *   - GET /api/commits       (optional Redis cached commits or {"commits":[]})
 */
#include "holywisp/app.h"
#include "holywisp/hw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct pm_state {
	uint64_t boot_ms;
	uint64_t (*now_ms)(void *ud);
	void *clock_ud;
	hw_app_redis *redis;
	char relay_url[256];
} pm_state;

static uint64_t pm_now(const pm_state *st) {
	if (st && st->now_ms) return st->now_ms(st->clock_ud);
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int safe_js_str(const char *s) {
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p >= 0x7f || *p == '"' || *p == '\\' || *p == '<' || *p == '>') return 0;
	}
	return 1;
}

static void *pm_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	pm_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	if (host) {
		st->now_ms = host->now_ms;
		st->clock_ud = host->clock_ud;
		st->redis = host->redis;
		if (host->arg && host->arg[0] && safe_js_str(host->arg)) {
			snprintf(st->relay_url, sizeof(st->relay_url), "%s", host->arg);
		}
	}
	st->boot_ms = pm_now(st);
	return st;
}

static void pm_set_no_store(hw_app_http_resp *resp) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Cache-Control: no-store");
	}
}

static int pm_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const pm_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) return 0;

	if (strcmp(req->path, "/config.js") == 0) {
		char js[1024];
		int n;
		if (st->relay_url[0]) {
			n = snprintf(js, sizeof(js),
			             "window.BROWSER_CONFIG = {\"http3\":true,\"webTransport\":true,\"shieldsDefaults\":true,"
			             "\"relay\":\"%s\",\"transports\":{\"primary\":\"/transport/\",\"secondary\":\"/fallback/\","
			             "\"holywisp\":\"/holywisp/\"}};\n",
			             st->relay_url);
		} else {
			n = snprintf(js, sizeof(js),
			             "window.BROWSER_CONFIG = {\"http3\":true,\"webTransport\":true,\"shieldsDefaults\":true,"
			             "\"transports\":{\"primary\":\"/transport/\",\"secondary\":\"/fallback/\","
			             "\"holywisp\":\"/holywisp/\"}};\n");
		}
		if (n <= 0 || (size_t)n >= sizeof(js)) return -1;
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/javascript; charset=utf-8");
		pm_set_no_store(resp);
		if (hw_app_http_resp_set_body(resp, js, (size_t)n) != 0) return -1;
		return 1;
	}

	if (strcmp(req->path, "/api/status") == 0) {
		uint64_t now = pm_now(st);
		uint64_t up_s = now >= st->boot_ms ? (now - st->boot_ms) / 1000ULL : 0;
		char json[256];
		snprintf(json, sizeof(json),
		         "{\"uptime\":%llu,\"version\":\"4.2.0\",\"engine\":\"holywisp-c11\",\"build\":null}\n",
		         (unsigned long long)up_s);
		pm_set_no_store(resp);
		if (hw_app_http_resp_set_json(resp, 200, json) != 0) return -1;
		return 1;
	}

	if (strcmp(req->path, "/api/tor") == 0) {
		pm_set_no_store(resp);
		if (hw_app_http_resp_set_json(resp, 200, "{\"state\":\"client\"}\n") != 0) return -1;
		return 1;
	}

	if (strcmp(req->path, "/api/commits") == 0) {
		pm_set_no_store(resp);
		if (st->redis && st->redis->ops && st->redis->ops->get) {
			char *val = NULL;
			size_t vlen = 0;
			if (st->redis->ops->get(st->redis->impl, "powermouse:commits", &val, &vlen) == 1 && val) {
				resp->status = 200;
				snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
				int rc = hw_app_http_resp_set_body(resp, val, vlen);
				free(val);
				return rc == 0 ? 1 : -1;
			}
			free(val);
		}
		if (hw_app_http_resp_set_json(resp, 200, "{\"commits\":[]}\n") != 0) return -1;
		return 1;
	}

	return 0;
}

static void pm_destroy(void *state) {
	free(state);
}

static const hw_app_module k_powermouse_module = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "powermouse",
    .default_mounts = {"/config.js", "/api/status", "/api/tor", "/api/commits"},
    .default_mount_count = 4,
    .init = pm_init,
    .on_http = pm_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = pm_destroy,
};

const hw_app_module *hw_app_powermouse_v1(void);

const hw_app_module *hw_app_powermouse_v1(void) {
	return &k_powermouse_module;
}
