/*
 * apps/ci.c - First-party in-process C11 CI app module (`use ci [ui_dir];`).
 *
 * Mounts the holyWisp CI engine directly onto a holyWisp server/vhost so API endpoints,
 * webhooks, GitHub App callbacks, /runs/<id> validation, and WebSocket live updates run
 * inside the main holyWisp event loop while static Astro assets are served by `site`.
 */
#include "holywisp/app.h"

#include "../mcp/hw_ci.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>

#define CI_APP_MAX_WS_PEERS 128

typedef struct ci_ws_peer {
	int active;
	uint64_t conn_id;
	hw_app_ws_conn *conn;
} ci_ws_peer;

typedef struct ci_app_state {
	char ui_dir[512];
	char runs_dir[512];
	int concurrency;
	int public_mount;
	int public_read;
	int listener_id;
	pthread_mutex_t ws_mu;
	ci_ws_peer ws_peers[CI_APP_MAX_WS_PEERS];
} ci_app_state;

static const char *find_req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) {
			return req->headers[i].value ? req->headers[i].value : "";
		}
	}
	return NULL;
}

static int is_logs_path(const char *path) {
	if (!path || strncmp(path, "/api/runs/", 10) != 0) return 0;
	const char *rest = path + 10;
	size_t rlen = strlen(rest);
	if (rlen >= 5 && memcmp(rest + rlen - 5, "/logs", 5) == 0) return 1;
	if (rlen >= 9 && memcmp(rest + rlen - 9, "/logs/raw", 9) == 0) return 1;
	return 0;
}

static int is_bearer_only_get(const char *path) {
	if (!path) return 0;
	if (is_logs_path(path)) return 1;
	return strcmp(path, "/api/repos") == 0 || strcmp(path, "/api/targets") == 0;
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!line) return;
	size_t n = 0;
	for (; line[n]; n++) {
		if (line[n] == '\r' || line[n] == '\n') return;
	}
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		if (n >= HW_APP_MAX_HDR_LINE) n = HW_APP_MAX_HDR_LINE - 1;
		char *dst = resp->extra_headers[resp->extra_header_count++];
		memcpy(dst, line, n);
		dst[n] = '\0';
	}
}

static void ci_ws_broadcast(const char *event_name, const char *json_data, void *ud) {
	ci_app_state *st = ud;
	if (!st || !event_name || !json_data) return;
	size_t elen = strlen(event_name);
	size_t jlen = strlen(json_data);
	size_t total = 10 + elen + 9 + jlen + 1;
	char *msg = malloc(total + 1);
	if (!msg) return;
	char *w = msg;
	memcpy(w, "{\"event\":\"", 10);
	w += 10;
	memcpy(w, event_name, elen);
	w += elen;
	memcpy(w, "\",\"data\":", 9);
	w += 9;
	memcpy(w, json_data, jlen);
	w += jlen;
	*w++ = '}';
	*w = '\0';
	hw_app_ws_conn *targets[CI_APP_MAX_WS_PEERS];
	int ntargets = 0;
	pthread_mutex_lock(&st->ws_mu);
	for (int i = 0; i < CI_APP_MAX_WS_PEERS; i++) {
		if (st->ws_peers[i].active && st->ws_peers[i].conn && st->ws_peers[i].conn->send) {
			targets[ntargets++] = st->ws_peers[i].conn;
		}
	}
	pthread_mutex_unlock(&st->ws_mu);
	for (int i = 0; i < ntargets; i++) {
		(void)targets[i]->send(targets[i], HW_APP_WS_TEXT, (const uint8_t *)msg, total);
	}
	free(msg);
}

static void parse_app_arg(const char *arg, ci_app_state *st) {
	if (!arg || !arg[0]) return;
	// Support either a bare ui_dir path or space-separated key=value options.
	if (strchr(arg, '=') == NULL && strchr(arg, ' ') == NULL) {
		snprintf(st->ui_dir, sizeof(st->ui_dir), "%s", arg);
		return;
	}
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != ' ' && *p != '\t') p++;
		size_t tok_len = (size_t)(p - s);
		char tok[512];
		if (tok_len >= sizeof(tok)) tok_len = sizeof(tok) - 1;
		memcpy(tok, s, tok_len);
		tok[tok_len] = '\0';
		if (strncmp(tok, "ui_dir=", 7) == 0) {
			snprintf(st->ui_dir, sizeof(st->ui_dir), "%s", tok + 7);
		} else if (strncmp(tok, "runs_dir=", 9) == 0) {
			snprintf(st->runs_dir, sizeof(st->runs_dir), "%s", tok + 9);
		} else if (strncmp(tok, "concurrency=", 12) == 0) {
			int c = atoi(tok + 12);
			if (c > 0) st->concurrency = c > HW_CI_MAX_CONCURRENCY ? HW_CI_MAX_CONCURRENCY : c;
		} else if (strcmp(tok, "public=1") == 0 || strcmp(tok, "public") == 0) {
			st->public_mount = 1;
		} else if (strcmp(tok, "public_read=1") == 0 || strcmp(tok, "public_read") == 0) {
			st->public_read = 1;
		} else if (tok[0] == '/' && !st->ui_dir[0]) {
			snprintf(st->ui_dir, sizeof(st->ui_dir), "%s", tok);
		}
	}
}

static void *ci_app_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	ci_app_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->concurrency = 1;
	st->listener_id = -1;
	pthread_mutex_init(&st->ws_mu, NULL);
	if (host && host->arg) parse_app_arg(host->arg, st);

	if (hw_ci_engine_start(st->concurrency, st->ui_dir[0] ? st->ui_dir : NULL, st->runs_dir[0] ? st->runs_dir : NULL) !=
	    0) {
		pthread_mutex_destroy(&st->ws_mu);
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "failed to start CI engine");
		return NULL;
	}
	// Fail closed: refuse to mount on a declared public vhost unless an API Bearer token is configured.
	if (st->public_mount && !hw_ci_engine_has_api_auth()) {
		hw_ci_engine_stop();
		pthread_mutex_destroy(&st->ws_mu);
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "ci refuses public mount without api_token (>=16 bytes) configured");
		return NULL;
	}
	st->listener_id = hw_ci_engine_add_listener(ci_ws_broadcast, st);
	return st;
}

static int serve_file_fd(const char *filepath, hw_app_http_resp *resp) {
	int fd = open(filepath, O_RDONLY);
	if (fd < 0) return 0;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return 0;
	}
	resp->status = 200;
	memcpy(resp->content_type, "text/html; charset=utf-8", 25);
	add_hdr(resp, "Cache-Control: no-cache");
	resp->file_fd = fd;
	resp->file_size = (uint64_t)st.st_size;
	return 1;
}

static int ci_app_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	ci_app_state *st = state;
	if (!st || !req || !req->method || !req->path || !resp) return 0;

	const char *auth = find_req_hdr(req, "Authorization");
	const char *cookie = find_req_hdr(req, "Cookie");
	{
		int ostatus = 0, ncookies = 0;
		char oct[128] = "", oloc[768] = "";
		char ocookies[3][512];
		char *obody = NULL;
		size_t obody_len = 0;
		int ohr = hw_ci_engine_handle_oauth(req->method, req->path, req->query, cookie, auth, &ostatus, oct,
		                                    sizeof(oct), oloc, sizeof(oloc), ocookies, &ncookies, &obody, &obody_len);
		if (ohr == 1) {
			resp->status = ostatus;
			if (oct[0]) snprintf(resp->content_type, sizeof(resp->content_type), "%s", oct);
			add_hdr(resp, "Cache-Control: no-store");
			if (oloc[0]) {
				char lhdr[800];
				snprintf(lhdr, sizeof(lhdr), "Location: %s", oloc);
				add_hdr(resp, lhdr);
			}
			for (int i = 0; i < ncookies; i++) {
				char chdr[540];
				snprintf(chdr, sizeof(chdr), "Set-Cookie: %s", ocookies[i]);
				add_hdr(resp, chdr);
			}
			int rc = 0;
			if (obody && obody_len > 0) rc = hw_app_http_resp_set_body(resp, obody, obody_len);
			free(obody);
			return rc == 0 ? 1 : -1;
		}
	}

	// Fail closed unconditionally: raw CI logs and /api/repos + /api/targets require Bearer auth
	// or a valid GitHub OAuth session cookie regardless of peer IP or proxy headers.
	if (strcmp(req->method, "GET") == 0 && is_bearer_only_get(req->path)) {
		if (!hw_ci_engine_check_auth(auth, cookie)) {
			add_hdr(resp, "Cache-Control: no-store");
			hw_app_http_resp_set_json(resp, 401, "{\"ok\":false,\"error\":\"unauthorized: bearer auth required\"}\n");
			return 1;
		}
	}

	// Single-shot SSE snapshot for EventSource('/api/events') compatibility inside hw_app_module.
	// Persistent live push inside the app surface uses WebSocket on /api/ws.
	if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/events") == 0) {
		char *snap = NULL;
		size_t snap_len = 0;
		if (hw_ci_engine_snapshot_json(&snap, &snap_len) != 0 || !snap) return -1;
		static const char prefix[] = "retry: 2000\nevent: snapshot\ndata: ";
		size_t plen = sizeof(prefix) - 1;
		size_t total = plen + snap_len + 2;
		char *ev = malloc(total + 1);
		if (!ev) {
			free(snap);
			return -1;
		}
		memcpy(ev, prefix, plen);
		memcpy(ev + plen, snap, snap_len);
		ev[plen + snap_len] = '\n';
		ev[plen + snap_len + 1] = '\n';
		ev[total] = '\0';
		free(snap);
		resp->status = 200;
		memcpy(resp->content_type, "text/event-stream; charset=utf-8", sizeof("text/event-stream; charset=utf-8"));
		add_hdr(resp, "Cache-Control: no-cache, no-transform");
		add_hdr(resp, "X-Accel-Buffering: no");
		int rc = hw_app_http_resp_set_body(resp, ev, total);
		free(ev);
		return rc == 0 ? 1 : -1;
	}

	const char *sig = find_req_hdr(req, "X-Hub-Signature-256");
	const char *evt = find_req_hdr(req, "X-GitHub-Event");

	int status = 0;
	char ct[128] = "", loc[256] = "";
	char *body = NULL;
	size_t body_len = 0;
	int hr = hw_ci_engine_handle_http_ex(req->method, req->path, req->query, auth, cookie, sig, evt, req->body,
	                                     req->body_len, &status, ct, sizeof(ct), loc, sizeof(loc), &body, &body_len);
	if (hr == 1) {
		resp->status = status;
		if (ct[0]) snprintf(resp->content_type, sizeof(resp->content_type), "%s", ct);
		add_hdr(resp, "Cache-Control: no-store");
		if (loc[0]) {
			char lhdr[320];
			snprintf(lhdr, sizeof(lhdr), "Location: %s", loc);
			add_hdr(resp, lhdr);
		}
		int rc = 0;
		if (body && body_len > 0) rc = hw_app_http_resp_set_body(resp, body, body_len);
		free(body);
		return rc == 0 ? 1 : -1;
	}
	if (hr == 2) {
		const char *ui = st->ui_dir[0] ? st->ui_dir : hw_ci_engine_ui_dir();
		char rp[640];
		snprintf(rp, sizeof(rp), "%s/runs/index.html", ui);
		if (serve_file_fd(rp, resp)) return 1;
		snprintf(rp, sizeof(rp), "%s/index.html", ui);
		if (serve_file_fd(rp, resp)) return 1;
		hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"ci ui not built\"}\n");
		return 1;
	}
	return hr;
}

static int ci_app_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	ci_app_state *st = state;
	if (!st || !conn || !frame || !conn->path) return 0;
	if (strcmp(conn->path, "/api/ws") != 0) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		pthread_mutex_lock(&st->ws_mu);
		for (int i = 0; i < CI_APP_MAX_WS_PEERS; i++) {
			if (!st->ws_peers[i].active) {
				st->ws_peers[i].active = 1;
				st->ws_peers[i].conn_id = conn->conn_id;
				st->ws_peers[i].conn = conn;
				break;
			}
		}
		pthread_mutex_unlock(&st->ws_mu);

		char *snap = NULL;
		size_t snap_len = 0;
		if (conn->send && hw_ci_engine_snapshot_json(&snap, &snap_len) == 0 && snap) {
			static const char prefix[] = "{\"event\":\"snapshot\",\"data\":";
			size_t plen = sizeof(prefix) - 1;
			size_t total = plen + snap_len + 1;
			char *msg = malloc(total + 1);
			if (msg) {
				memcpy(msg, prefix, plen);
				memcpy(msg + plen, snap, snap_len);
				msg[plen + snap_len] = '}';
				msg[total] = '\0';
				(void)conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)msg, total);
				free(msg);
			}
			free(snap);
		}
		return 1;
	}

	if (frame->opcode == HW_APP_WS_TEXT && frame->data && frame->len > 0 && conn->send) {
		if (frame->len < 64) {
			char tmp[64];
			memcpy(tmp, frame->data, frame->len);
			tmp[frame->len] = '\0';
			if (strstr(tmp, "ping") != NULL) {
				static const char pong[] = "{\"event\":\"pong\"}";
				(void)conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)pong, sizeof(pong) - 1);
			}
		}
		return 1;
	}

	if (frame->opcode == HW_APP_WS_CLOSE) {
		pthread_mutex_lock(&st->ws_mu);
		for (int i = 0; i < CI_APP_MAX_WS_PEERS; i++) {
			if (st->ws_peers[i].active && st->ws_peers[i].conn_id == conn->conn_id) {
				memset(&st->ws_peers[i], 0, sizeof(st->ws_peers[i]));
				break;
			}
		}
		pthread_mutex_unlock(&st->ws_mu);
		return 1;
	}

	return 1;
}

static int ci_app_on_reload(void *state, char *err, size_t err_cap) {
	(void)state;
	if (hw_ci_engine_reload() != 0) {
		if (err && err_cap) snprintf(err, err_cap, "CI engine reload failed");
		return -1;
	}
	return 0;
}

static void ci_app_destroy(void *state) {
	ci_app_state *st = state;
	if (!st) return;
	if (st->listener_id >= 0) hw_ci_engine_remove_listener(st->listener_id);
	hw_ci_engine_stop();
	pthread_mutex_destroy(&st->ws_mu);
	free(st);
}

static const hw_app_module K_CI_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "ci",
    .default_mounts = {"/health", "/api", "/runs", "/github", "/webhook"},
    .default_mount_count = 5,
    .init = ci_app_init,
    .on_http = ci_app_on_http,
    .on_ws = ci_app_on_ws,
    .allow_domain = NULL,
    .on_reload = ci_app_on_reload,
    .destroy = ci_app_destroy,
};

const hw_app_module *hw_app_ci_v1(void) {
	return &K_CI_MODULE;
}
