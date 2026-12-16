/*
 * apps/stomp.c - Native C11 STomp backend (`use stomp;`) retiring Node /opt/stomp on terp.
 *
 * Implements 1:1 wire parity with powerMouse's `demo/syncRelay.js` held-load endpoint plus
 * health/status:
 *   - GET  /stomp/health, /api/status
 *   - POST /stomp/sync-relay/held/<token>  (stores script body + Content-Type, 30s TTL, 409/503/204)
 *   - GET/HEAD /stomp/sync-relay/held/<token> (returns body + Content-Type + no-store, or 404/405)
 */
#include "holywisp/app.h"

#include "../server/stomp_edge.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define STOMP_HELD_MAX     512
#define STOMP_HELD_TTL_SEC 30
#define STOMP_MAX_PAYLOAD  (16u * 1024u * 1024u)

typedef struct stomp_held_slot {
	char token[65];
	char content_type[128];
	uint8_t *body;
	size_t body_len;
	int64_t expires_sec;
	int used;
} stomp_held_slot;

typedef struct stomp_state {
	int64_t started_sec;
	_Atomic uint64_t requests;
	pthread_mutex_t mu;
	stomp_held_slot held[STOMP_HELD_MAX];
} stomp_state;

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int valid_held_token(const char *tok) {
	if (!tok) return 0;
	size_t n = strlen(tok);
	if (n < 8 || n > 64) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = tok[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return 0;
	}
	return 1;
}

// Restrict stored Content-Type to a safe allowlist to prevent stored XSS (e.g. text/html, image/svg+xml).
static const char *sanitize_held_content_type(const char *ct) {
	if (!ct || !*ct) return "application/octet-stream";
	while (*ct == ' ' || *ct == '\t') ct++;
	const char *semi = strchr(ct, ';');
	size_t len = semi ? (size_t)(semi - ct) : strlen(ct);
	while (len > 0 && (ct[len - 1] == ' ' || ct[len - 1] == '\t')) len--;
	static const char *const allowed[] = {
	    "text/javascript",
	    "application/javascript",
	    "text/plain",
	    "application/octet-stream",
	};
	for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		if (len == strlen(allowed[i]) && strncasecmp(ct, allowed[i], len) == 0) return allowed[i];
	}
	return "application/octet-stream";
}

static void expire_held_locked(stomp_state *st, int64_t now) {
	for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
		if (st->held[i].used && st->held[i].expires_sec <= now) {
			free(st->held[i].body);
			memset(&st->held[i], 0, sizeof(st->held[i]));
		}
	}
}

static void *stomp_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	stomp_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->mu, NULL);
	st->started_sec = (int64_t)time(NULL);
	return st;
}

typedef struct pb_http_acc_s {
	uint8_t *buf;
	size_t len;
	size_t cap;
} pb_http_acc_s;

static int pb_http_collect_chunk(void *ud, const uint8_t *chunk, size_t len, int is_final) {
	(void)is_final;
	pb_http_acc_s *a = (pb_http_acc_s *)ud;
	if (!a) return -1;
	if (!chunk || len == 0) return 0;
	if (a->len + len > STOMP_MAX_PAYLOAD) return -1;
	if (a->len + len > a->cap) {
		size_t ncap = a->cap ? a->cap * 2 : 16384;
		while (ncap < a->len + len) ncap *= 2;
		if (ncap > STOMP_MAX_PAYLOAD) ncap = STOMP_MAX_PAYLOAD;
		uint8_t *nb = realloc(a->buf, ncap);
		if (!nb) return -1;
		a->buf = nb;
		a->cap = ncap;
	}
	memcpy(a->buf + a->len, chunk, len);
	a->len += len;
	return 0;
}

static int stomp_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	stomp_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/api/status") == 0 || strcmp(req->path, "/stomp/health") == 0) {
		atomic_fetch_add(&st->requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		int64_t now = (int64_t)time(NULL);
		size_t active = 0;
		pthread_mutex_lock(&st->mu);
		expire_held_locked(st, now);
		for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
			if (st->held[i].used) active++;
		}
		pthread_mutex_unlock(&st->mu);
		int64_t up = now - st->started_sec;
		hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
		int pb_on = hw_stomp_edge_is_loaded(pb_mgr);
		uint64_t pb_gen = hw_stomp_edge_generation(pb_mgr);
		char json[320];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"app\":\"stomp\",\"engine\":\"holywisp-c11\",\"held\":%zu,\"uptime\":%lld,"
		         "\"requests\":%llu,\"page_bundle\":%s,\"pb_gen\":%llu}\n",
		         active, (long long)(up > 0 ? up : 0), (unsigned long long)atomic_load(&st->requests),
		         pb_on ? "true" : "false", (unsigned long long)pb_gen);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	// Obscured HTTP/3 / H2 / H1.1 Page Bundle POST bridge (same binary wire format as Wisp stream 0x05).
	if (strcmp(req->path, "/stomp/pb") == 0 || strcmp(req->path, "/_pb") == 0) {
		atomic_fetch_add(&st->requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Content-Type-Options: nosniff");
		if (strcmp(req->method, "POST") != 0) {
			resp->status = 405;
			return 1;
		}
		hw_stomp_edge_mgr *pb_mgr = hw_stomp_edge_global();
		if (!hw_stomp_edge_is_loaded(pb_mgr)) {
			resp->status = 503;
			return 1;
		}
		size_t req_len = 0;
		if (!req->body || hw_stomp_edge_req_complete(req->body, req->body_len, &req_len) != 1) {
			resp->status = 400;
			return 1;
		}
		pb_http_acc_s acc = {NULL, 0, 0};
		char perr[256] = "";
		int rc = hw_stomp_edge_bundle_sync(pb_mgr, req->body, req_len, req->client_ip, pb_http_collect_chunk, &acc,
		                                   perr, sizeof(perr));
		if (rc != 0) {
			free(acc.buf);
			resp->status = 502;
			return 1;
		}
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/octet-stream");
		if (acc.buf && acc.len > 0) (void)hw_app_http_resp_set_body(resp, acc.buf, acc.len);
		free(acc.buf);
		return 1;
	}

	// Exact 1:1 parity with powerMouse demo/syncRelay.js heldLoads(): /stomp/sync-relay/held/<token>
	if (strncmp(req->path, "/stomp/sync-relay/held/", 23) == 0) {
		atomic_fetch_add(&st->requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "X-Content-Type-Options: nosniff");
		const char *token = req->path + 23;
		if (!valid_held_token(token)) {
			resp->status = 404;
			return 1;
		}
		int64_t now = (int64_t)time(NULL);
		if (strcmp(req->method, "POST") == 0) {
			if (req->body_len > STOMP_MAX_PAYLOAD) {
				resp->status = 413;
				return 1;
			}
			pthread_mutex_lock(&st->mu);
			expire_held_locked(st, now);
			stomp_held_slot *empty = NULL;
			for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
				if (st->held[i].used && strcmp(st->held[i].token, token) == 0) {
					pthread_mutex_unlock(&st->mu);
					resp->status = 409;
					return 1;
				}
				if (!st->held[i].used && !empty) empty = &st->held[i];
			}
			if (!empty) {
				pthread_mutex_unlock(&st->mu);
				resp->status = 503;
				return 1;
			}
			uint8_t *copy = NULL;
			if (req->body_len > 0 && req->body) {
				copy = malloc(req->body_len);
				if (!copy) {
					pthread_mutex_unlock(&st->mu);
					resp->status = 503;
					return 1;
				}
				memcpy(copy, req->body, req->body_len);
			}
			snprintf(empty->token, sizeof(empty->token), "%s", token);
			const char *ct = sanitize_held_content_type(req_hdr(req, "Content-Type"));
			snprintf(empty->content_type, sizeof(empty->content_type), "%s", ct);
			empty->body = copy;
			empty->body_len = req->body_len;
			empty->expires_sec = now + STOMP_HELD_TTL_SEC;
			empty->used = 1;
			pthread_mutex_unlock(&st->mu);
			resp->status = 204;
			return 1;
		}
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			resp->status = 405;
			return 1;
		}
		pthread_mutex_lock(&st->mu);
		expire_held_locked(st, now);
		for (size_t i = 0; i < STOMP_HELD_MAX; i++) {
			if (st->held[i].used && strcmp(st->held[i].token, token) == 0) {
				if (!st->held[i].body || st->held[i].body_len == 0) {
					pthread_mutex_unlock(&st->mu);
					resp->status = 404;
					return 1;
				}
				resp->status = 200;
				snprintf(resp->content_type, sizeof(resp->content_type), "%s", st->held[i].content_type);
				hw_app_http_resp_set_body(resp, st->held[i].body, st->held[i].body_len);
				pthread_mutex_unlock(&st->mu);
				return 1;
			}
		}
		pthread_mutex_unlock(&st->mu);
		resp->status = 404;
		return 1;
	}

	return 0;
}

static int stomp_on_reload(void *state, char *err, size_t err_cap) {
	(void)state;
	hw_stomp_edge_mgr *mgr = hw_stomp_edge_global();
	if (mgr && hw_stomp_edge_is_loaded(mgr)) {
		return hw_stomp_edge_reload(mgr, err, err_cap);
	}
	return 0;
}

static void stomp_destroy(void *state) {
	stomp_state *st = state;
	if (!st) return;
	for (size_t i = 0; i < STOMP_HELD_MAX; i++) free(st->held[i].body);
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module K_STOMP_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "stomp",
    .default_mounts = {"/stomp/sync-relay", "/stomp/health", "/api/status", "/stomp/pb", "/_pb"},
    .default_mount_count = 5,
    .init = stomp_init,
    .on_http = stomp_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = stomp_on_reload,
    .destroy = stomp_destroy,
};

const hw_app_module *hw_app_stomp_v1(void) {
	return &K_STOMP_MODULE;
}
