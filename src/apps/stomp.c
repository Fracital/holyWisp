/*
 * apps/stomp.c - Native C11 STomp backend (`use stomp;`) retiring Node /opt/stomp on terp.
 *
 * Serves:
 *   - GET  /health, /api/status             (health & live room stats JSON)
 *   - GET  /stomp/sync-relay[/:room]        (read room sync state JSON, no-store)
 *   - POST /stomp/sync-relay[/:room]        (update room sync state JSON, bumps version)
 */
#include "holywisp/app.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define STOMP_MAX_ROOMS   256
#define STOMP_MAX_PAYLOAD 65536

typedef struct stomp_room {
	char id[64];
	char *payload;
	size_t payload_len;
	uint64_t version;
	int64_t updated_sec;
	int used;
} stomp_room;

typedef struct stomp_state {
	int64_t started_sec;
	_Atomic uint64_t requests;
	pthread_mutex_t mu;
	stomp_room rooms[STOMP_MAX_ROOMS];
} stomp_state;

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void *stomp_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	(void)err;
	(void)err_cap;
	stomp_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->mu, NULL);
	st->started_sec = (int64_t)time(NULL);
	return st;
}

static stomp_room *find_or_alloc_room(stomp_state *st, const char *room_id, int create) {
	stomp_room *empty = NULL;
	stomp_room *oldest = NULL;
	for (size_t i = 0; i < STOMP_MAX_ROOMS; i++) {
		stomp_room *r = &st->rooms[i];
		if (r->used && strcmp(r->id, room_id) == 0) return r;
		if (!r->used && !empty) empty = r;
		if (r->used && (!oldest || r->updated_sec < oldest->updated_sec)) oldest = r;
	}
	if (!create) return NULL;
	stomp_room *dst = empty ? empty : oldest;
	if (!dst) return NULL;
	free(dst->payload);
	memset(dst, 0, sizeof(*dst));
	snprintf(dst->id, sizeof(dst->id), "%s", room_id);
	dst->used = 1;
	dst->updated_sec = (int64_t)time(NULL);
	return dst;
}

static int stomp_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	stomp_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/api/status") == 0 || strcmp(req->path, "/stomp/health") == 0) {
		atomic_fetch_add(&st->requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		size_t active = 0;
		pthread_mutex_lock(&st->mu);
		for (size_t i = 0; i < STOMP_MAX_ROOMS; i++) {
			if (st->rooms[i].used) active++;
		}
		pthread_mutex_unlock(&st->mu);
		int64_t up = (int64_t)time(NULL) - st->started_sec;
		char json[256];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"app\":\"stomp\",\"engine\":\"holywisp-c11\",\"rooms\":%zu,\"uptime\":%lld,"
		         "\"requests\":%llu}\n",
		         active, (long long)(up > 0 ? up : 0), (unsigned long long)atomic_load(&st->requests));
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strncmp(req->path, "/stomp/sync-relay", 17) == 0) {
		atomic_fetch_add(&st->requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		const char *sub = req->path + 17;
		if (*sub == '/') sub++;
		const char *room_id = (*sub) ? sub : "default";

		if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
			if (req->body_len > STOMP_MAX_PAYLOAD) {
				hw_app_http_resp_set_json(resp, 413, "{\"ok\":false,\"error\":\"payload too large\"}\n");
				return 1;
			}
			pthread_mutex_lock(&st->mu);
			stomp_room *r = find_or_alloc_room(st, room_id, 1);
			if (!r) {
				pthread_mutex_unlock(&st->mu);
				hw_app_http_resp_set_json(resp, 503, "{\"ok\":false}\n");
				return 1;
			}
			char *copy = malloc(req->body_len + 1);
			if (!copy) {
				pthread_mutex_unlock(&st->mu);
				hw_app_http_resp_set_json(resp, 503, "{\"ok\":false}\n");
				return 1;
			}
			if (req->body_len > 0 && req->body) memcpy(copy, req->body, req->body_len);
			copy[req->body_len] = '\0';
			free(r->payload);
			r->payload = copy;
			r->payload_len = req->body_len;
			r->version++;
			r->updated_sec = (int64_t)time(NULL);
			uint64_t ver = r->version;
			pthread_mutex_unlock(&st->mu);
			char json[128];
			snprintf(json, sizeof(json), "{\"ok\":true,\"version\":%llu}\n", (unsigned long long)ver);
			hw_app_http_resp_set_json(resp, 200, json);
			return 1;
		}

		pthread_mutex_lock(&st->mu);
		stomp_room *r = find_or_alloc_room(st, room_id, 0);
		if (!r || !r->payload) {
			pthread_mutex_unlock(&st->mu);
			hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"version\":0,\"data\":null}\n");
			return 1;
		}
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
		hw_app_http_resp_set_body(resp, r->payload, r->payload_len);
		pthread_mutex_unlock(&st->mu);
		return 1;
	}

	return 0;
}

static void stomp_destroy(void *state) {
	stomp_state *st = state;
	if (!st) return;
	for (size_t i = 0; i < STOMP_MAX_ROOMS; i++) free(st->rooms[i].payload);
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module K_STOMP_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "stomp",
    .default_mounts = {"/stomp/sync-relay", "/stomp/health", "/api/status"},
    .default_mount_count = 3,
    .init = stomp_init,
    .on_http = stomp_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = stomp_destroy,
};

const hw_app_module *hw_app_stomp_v1(void);

const hw_app_module *hw_app_stomp_v1(void) {
	return &K_STOMP_MODULE;
}
