/*
 * apps/holyunblocker.c - Native C11 Holy Unblocker backend (`use holyunblocker;`) retiring CT 205.
 *
 * Serves:
 *   - GET /api/status  (health & engine identity JSON)
 *   - GET /api/config  (Wisp / Scramjet / Epoxy runtime configuration JSON)
 */
#include "holywisp/app.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct hu_state {
	char wisp_url[256];
	int64_t started_sec;
	_Atomic uint64_t requests;
} hu_state;

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!line || strchr(line, '\r') || strchr(line, '\n')) return;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void json_escape(const char *in, char *out, size_t cap) {
	if (!cap) return;
	size_t o = 0;
	const unsigned char *p = (const unsigned char *)(in ? in : "");
	while (*p && o + 2 < cap) {
		const unsigned char *run = p;
		while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
		size_t rlen = (size_t)(p - run);
		if (rlen > 0) {
			size_t room = cap - 1 - o;
			if (rlen > room) rlen = room;
			memcpy(out + o, run, rlen);
			o += rlen;
			if (rlen < (size_t)(p - run)) break;
		}
		if (!*p || o + 2 >= cap) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = (char)c;
		}
	}
	out[o] = '\0';
}

static void *hu_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	hu_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	const char *wisp = (host && host->arg && host->arg[0]) ? host->arg : "/wisp/";
	snprintf(st->wisp_url, sizeof(st->wisp_url), "%s", wisp);
	st->started_sec = (int64_t)time(NULL);
	return st;
}

static int hu_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hu_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/api/status") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		int64_t up = (int64_t)time(NULL) - st->started_sec;
		char json[256];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"app\":\"holyunblocker\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
		         "\"requests\":%llu}\n",
		         (long long)(up > 0 ? up : 0), (unsigned long long)atomic_load_explicit(&st->requests, memory_order_relaxed));
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/api/config") == 0) {
		atomic_fetch_add_explicit(&st->requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: public, max-age=60");
		char esc_wisp[512];
		json_escape(st->wisp_url, esc_wisp, sizeof(esc_wisp));
		char json[768];
		snprintf(json, sizeof(json),
		         "{\"wisp\":\"%s\",\"transport\":\"holywisp\",\"scramjet\":\"/scram/\",\"epoxy\":\"/epoxy/\","
		         "\"engine\":\"holywisp-c11\"}\n",
		         esc_wisp);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	return 0;
}

static void hu_destroy(void *state) {
	free(state);
}

static const hw_app_module K_HOLYUNBLOCKER_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "holyunblocker",
    .default_mounts = {"/api/status", "/api/config"},
    .default_mount_count = 2,
    .init = hu_init,
    .on_http = hu_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = hu_destroy,
};

const hw_app_module *hw_app_holyunblocker_v1(void) {
	return &K_HOLYUNBLOCKER_MODULE;
}
