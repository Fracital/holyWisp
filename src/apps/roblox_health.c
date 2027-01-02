/*
 * apps/roblox_health.c - Deep readiness probe and Prometheus metrics for the Roblox stack.
 *
 * Implements `GET /roblox/healthz` (deep readiness JSON with 200/503 semantics and zero secret
 * leakage) and `GET /roblox/metrics` (Prometheus text exposition v0.0.4).
 */
#include "roblox_health.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define HEALTH_PATH_CAP      1024
#define HEALTH_WASM_PATH_CAP (HEALTH_PATH_CAP + 32)
#define HEALTH_URL_CAP       512
#define HEALTH_WASM_MIN      8

// Process-wide lock-free Roblox stack metrics shared across all worker threads.
static _Atomic uint64_t g_active_rooms = 0;
static _Atomic uint64_t g_active_players = 0;
static _Atomic uint64_t g_place_cache_hits = 0;
static _Atomic uint64_t g_place_cache_misses = 0;
static _Atomic uint64_t g_auth_rejects = 0;
static _Atomic uint64_t g_captcha_rejects = 0;
static _Atomic uint64_t g_http_5xx = 0;

// Optional live subsystem probe callbacks guarded by a single rwlock.
static pthread_rwlock_t g_probe_lock = PTHREAD_RWLOCK_INITIALIZER;
static hw_roblox_rcc_probe_fn g_rcc_probe = NULL;
static void *g_rcc_probe_ud = NULL;
static hw_roblox_archive_probe_fn g_archive_probe = NULL;
static void *g_archive_probe_ud = NULL;

typedef struct health_state {
	pthread_rwlock_t lock;
	hw_app_pg_pool *pg;
	uint64_t (*now_ms)(void *clock_ud);
	void *clock_ud;
	uint64_t start_ms;

	uint64_t max_rooms;
	int arg_has_max_rooms;
	char arg_wasm_path[HEALTH_PATH_CAP];
	char arg_cdn_dir[HEALTH_PATH_CAP];
	char arg_archive_games[HEALTH_PATH_CAP];
	char arg_archive_manifest[HEALTH_PATH_CAP];
	char arg_hwpk_remote[HEALTH_URL_CAP];

	char wasm_path[HEALTH_WASM_PATH_CAP];
	char archive_games_path[HEALTH_PATH_CAP];
	char archive_manifest_path[HEALTH_PATH_CAP];
	char hwpk_remote[HEALTH_URL_CAP];
} health_state;

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t state_now_ms(const health_state *st) {
	if (st && st->now_ms) return st->now_ms(st->clock_ud);
	return monotonic_ms();
}

static uint64_t state_uptime_seconds(const health_state *st) {
	uint64_t now = state_now_ms(st);
	if (now <= st->start_ms) return 0;
	return (now - st->start_ms) / 1000u;
}

static void add_extra_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
}

static void add_security_headers(hw_app_http_resp *resp) {
	add_extra_header(resp, "Cache-Control: no-store");
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	add_extra_header(resp, "Referrer-Policy: no-referrer");
}

static int buf_appendf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) return -1;
	if ((size_t)n < sizeof(tmp)) return hw_buf_append(b, tmp, (size_t)n);

	size_t need = (size_t)n + 1u;
	char *dyn = malloc(need);
	if (!dyn) return -1;
	va_start(ap, fmt);
	int n2 = vsnprintf(dyn, need, fmt, ap);
	va_end(ap);
	if (n2 < 0 || (size_t)n2 >= need) {
		free(dyn);
		return -1;
	}
	int rc = hw_buf_append(b, dyn, (size_t)n2);
	free(dyn);
	return rc;
}

static void pg_result_clear(hw_app_pg_result *res) {
	if (!res || !res->rows) return;
	for (size_t r = 0; r < res->row_count; r++) {
		if (res->rows[r].cols) {
			for (size_t c = 0; c < res->rows[r].col_count; c++) free(res->rows[r].cols[c]);
			free(res->rows[r].cols);
		}
	}
	free(res->rows);
	res->rows = NULL;
	res->row_count = 0;
	res->col_count = 0;
}

static int parse_u64_strict(const char *s, uint64_t *out) {
	if (!s || !isdigit((unsigned char)*s)) return -1;
	errno = 0;
	char *end = NULL;
	unsigned long long v = strtoull(s, &end, 10);
	if (errno != 0 || !end || *end != '\0') return -1;
	*out = (uint64_t)v;
	return 0;
}

static void parse_arg_kv(health_state *st, const char *arg) {
	if (!arg || !*arg) return;
	const char *p = arg;
	while (*p) {
		while (*p && isspace((unsigned char)*p)) p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && !isspace((unsigned char)*p)) p++;
		size_t tok_len = (size_t)(p - tok);
		const char *eq = memchr(tok, '=', tok_len);
		if (!eq || eq == tok) continue;
		size_t klen = (size_t)(eq - tok);
		const char *val = eq + 1;
		size_t vlen = tok_len - klen - 1u;

		if (klen == 9 && memcmp(tok, "max_rooms", 9) == 0) {
			if (vlen > 0 && vlen < 32u) {
				char vbuf[32];
				memcpy(vbuf, val, vlen);
				vbuf[vlen] = '\0';
				uint64_t v = 0;
				if (parse_u64_strict(vbuf, &v) == 0) {
					st->max_rooms = v;
					st->arg_has_max_rooms = 1;
				}
			}
		} else if (klen == 9 && memcmp(tok, "wasm_path", 9) == 0) {
			if (vlen < sizeof(st->arg_wasm_path)) {
				memcpy(st->arg_wasm_path, val, vlen);
				st->arg_wasm_path[vlen] = '\0';
			} else {
				st->arg_wasm_path[0] = '\0';
			}
		} else if (klen == 7 && memcmp(tok, "cdn_dir", 7) == 0) {
			if (vlen < sizeof(st->arg_cdn_dir)) {
				memcpy(st->arg_cdn_dir, val, vlen);
				st->arg_cdn_dir[vlen] = '\0';
			} else {
				st->arg_cdn_dir[0] = '\0';
			}
		} else if (klen == 13 && memcmp(tok, "archive_games", 13) == 0) {
			if (vlen < sizeof(st->arg_archive_games)) {
				memcpy(st->arg_archive_games, val, vlen);
				st->arg_archive_games[vlen] = '\0';
			} else {
				st->arg_archive_games[0] = '\0';
			}
		} else if (klen == 16 && memcmp(tok, "archive_manifest", 16) == 0) {
			if (vlen < sizeof(st->arg_archive_manifest)) {
				memcpy(st->arg_archive_manifest, val, vlen);
				st->arg_archive_manifest[vlen] = '\0';
			} else {
				st->arg_archive_manifest[0] = '\0';
			}
		} else if (klen == 11 && memcmp(tok, "hwpk_remote", 11) == 0) {
			if (vlen < sizeof(st->arg_hwpk_remote)) {
				memcpy(st->arg_hwpk_remote, val, vlen);
				st->arg_hwpk_remote[vlen] = '\0';
			} else {
				st->arg_hwpk_remote[0] = '\0';
			}
		}
	}
}

static void copy_no_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t len = strlen(src);
	if (len >= cap) {
		dst[0] = '\0';
		return;
	}
	memcpy(dst, src, len + 1u);
}

static void resolve_config_locked(health_state *st) {
	if (!st->arg_has_max_rooms) {
		const char *env = getenv(HW_ROBLOX_HEALTH_ENV_MAX_ROOMS);
		uint64_t v = 0;
		if (env && *env && parse_u64_strict(env, &v) == 0) {
			st->max_rooms = v;
		} else {
			st->max_rooms = HW_ROBLOX_HEALTH_DEFAULT_MAX_ROOMS;
		}
	}

	if (st->arg_wasm_path[0]) {
		copy_no_trunc(st->wasm_path, sizeof(st->wasm_path), st->arg_wasm_path);
	} else {
		const char *env_wasm = getenv(HW_ROBLOX_HEALTH_ENV_WASM_PATH);
		const char *cdn = st->arg_cdn_dir[0] ? st->arg_cdn_dir : getenv(HW_ROBLOX_HEALTH_ENV_CDN_DIR);
		if (env_wasm && *env_wasm) {
			copy_no_trunc(st->wasm_path, sizeof(st->wasm_path), env_wasm);
		} else if (cdn && *cdn) {
			size_t clen = strlen(cdn);
			const char *fmt = (clen > 0 && cdn[clen - 1] == '/') ? "%sWebClient.wasm" : "%s/WebClient.wasm";
			int n = snprintf(st->wasm_path, sizeof(st->wasm_path), fmt, cdn);
			if (n < 0 || (size_t)n >= sizeof(st->wasm_path)) st->wasm_path[0] = '\0';
		} else {
			copy_no_trunc(st->wasm_path, sizeof(st->wasm_path), "WebClient.wasm");
		}
	}

	if (st->arg_archive_games[0]) {
		copy_no_trunc(st->archive_games_path, sizeof(st->archive_games_path), st->arg_archive_games);
	} else {
		const char *env = getenv(HW_ROBLOX_HEALTH_ENV_ARCHIVE_GAMES);
		copy_no_trunc(st->archive_games_path, sizeof(st->archive_games_path),
		              (env && *env) ? env : "tools/rbx-archive/games.json");
	}

	if (st->arg_archive_manifest[0]) {
		copy_no_trunc(st->archive_manifest_path, sizeof(st->archive_manifest_path), st->arg_archive_manifest);
	} else {
		const char *env = getenv(HW_ROBLOX_HEALTH_ENV_ARCHIVE_MANIFEST);
		copy_no_trunc(st->archive_manifest_path, sizeof(st->archive_manifest_path),
		              (env && *env) ? env : "tools/rbx-archive/manifest.jsonl");
	}

	if (st->arg_hwpk_remote[0]) {
		copy_no_trunc(st->hwpk_remote, sizeof(st->hwpk_remote), st->arg_hwpk_remote);
	} else {
		const char *env = getenv(HW_ROBLOX_HEALTH_ENV_HWPK_REMOTE);
		copy_no_trunc(st->hwpk_remote, sizeof(st->hwpk_remote), (env && *env) ? env : "");
	}
}

// ---- Subsystem probes (zero secret leaks) -----------------------------------------------------

typedef struct pg_probe_res {
	int ok;
	const char *reason;
	int has_pool_stats;
	size_t pool_active;
	size_t pool_idle;
	size_t pool_max;
} pg_probe_res;

static void probe_postgres(hw_app_pg_pool *pg, pg_probe_res *out) {
	memset(out, 0, sizeof(*out));
	if (!pg || !pg->ops || !pg->ops->exec_params) {
		out->ok = 0;
		out->reason = "not_configured";
		return;
	}
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc = pg->ops->exec_params(pg->impl, "SELECT 1", 0, NULL, &res);
	pg_result_clear(&res);
	// Never propagate `res.err` into HTTP output: libpq errors may contain DSN/credentials.
	if (rc != 0) {
		out->ok = 0;
		out->reason = "query_failed";
		return;
	}
	out->ok = 1;
	if (pg->ops->stats) {
		pg->ops->stats(pg->impl, &out->pool_active, &out->pool_idle, &out->pool_max);
		out->has_pool_stats = 1;
	}
}

typedef struct rcc_probe_res {
	int ok;
	const char *reason;
	uint64_t active_rooms;
	uint64_t capacity;
	uint64_t available;
	uint64_t active_players;
} rcc_probe_res;

static void probe_rcc_rooms(uint64_t default_capacity, rcc_probe_res *out) {
	memset(out, 0, sizeof(*out));
	pthread_rwlock_rdlock(&g_probe_lock);
	hw_roblox_rcc_probe_fn fn = g_rcc_probe;
	void *ud = g_rcc_probe_ud;
	pthread_rwlock_unlock(&g_probe_lock);

	if (fn) {
		hw_roblox_rcc_status s;
		memset(&s, 0, sizeof(s));
		if (fn(ud, &s) != 0) {
			out->ok = 0;
			out->reason = "probe_failed";
			return;
		}
		out->active_rooms = s.active_rooms;
		out->capacity = s.max_rooms;
		out->active_players = s.active_players;
	} else {
		out->active_rooms = atomic_load_explicit(&g_active_rooms, memory_order_relaxed);
		out->active_players = atomic_load_explicit(&g_active_players, memory_order_relaxed);
		out->capacity = default_capacity;
	}

	if (out->capacity == 0) {
		out->ok = 0;
		out->reason = "zero_capacity";
		return;
	}
	if (out->active_rooms >= out->capacity) {
		out->ok = 0;
		out->available = 0;
		out->reason = "at_capacity";
		return;
	}
	out->available = out->capacity - out->active_rooms;
	out->ok = 1;
}

typedef struct archive_probe_res {
	int ok;
	const char *reason;
	int has_game_count;
	uint64_t games;
	uint64_t size_bytes;
} archive_probe_res;

static int file_nonempty_regular(const char *path, uint64_t *size_out) {
	if (!path || !*path) return 0;
	struct stat sb;
	if (stat(path, &sb) != 0) return 0;
	if (!S_ISREG(sb.st_mode)) return 0;
	if (sb.st_size <= 2) return 0; // Reject empty files or bare "[]" / "{}"
	if (size_out) *size_out = (uint64_t)sb.st_size;
	return 1;
}

static void probe_archive(const char *games_path, const char *manifest_path, archive_probe_res *out) {
	memset(out, 0, sizeof(*out));
	pthread_rwlock_rdlock(&g_probe_lock);
	hw_roblox_archive_probe_fn fn = g_archive_probe;
	void *ud = g_archive_probe_ud;
	pthread_rwlock_unlock(&g_probe_lock);

	if (fn) {
		uint64_t count = 0;
		int rc = fn(ud, &count);
		if (rc < 0) {
			out->ok = 0;
			out->reason = "probe_failed";
			return;
		}
		out->has_game_count = 1;
		out->games = count;
		if (rc == 0) {
			out->ok = 0;
			out->reason = "catalog_not_loaded";
			return;
		}
		out->ok = 1;
		return;
	}

	uint64_t sz = 0;
	if (file_nonempty_regular(games_path, &sz) || file_nonempty_regular(manifest_path, &sz)) {
		out->ok = 1;
		out->size_bytes = sz;
		return;
	}
	out->ok = 0;
	out->reason = "catalog_not_loaded";
}

typedef struct wasm_probe_res {
	int ok;
	int present;
	int valid_magic;
	uint64_t size_bytes;
	const char *reason;
} wasm_probe_res;

static void probe_webclient_wasm(const char *wasm_path, wasm_probe_res *out) {
	memset(out, 0, sizeof(*out));
	if (!wasm_path || !*wasm_path) {
		out->reason = "not_configured";
		return;
	}
	struct stat sb;
	if (stat(wasm_path, &sb) != 0 || !S_ISREG(sb.st_mode)) {
		out->reason = "missing";
		return;
	}
	out->present = 1;
	out->size_bytes = (uint64_t)sb.st_size;
	if (out->size_bytes < HEALTH_WASM_MIN) {
		out->reason = "invalid_wasm";
		return;
	}

	int fd = open(wasm_path, O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		out->reason = "unreadable";
		return;
	}
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode)) {
		close(fd);
		out->present = 0;
		out->size_bytes = 0;
		out->reason = "missing";
		return;
	}
	out->size_bytes = (uint64_t)sb.st_size;
	if (out->size_bytes < HEALTH_WASM_MIN) {
		close(fd);
		out->reason = "invalid_wasm";
		return;
	}
	uint8_t magic[4] = {0, 0, 0, 0};
	size_t got = 0;
	while (got < sizeof(magic)) {
		ssize_t n = read(fd, magic + got, sizeof(magic) - got);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			out->reason = "unreadable";
			return;
		}
		if (n == 0) break;
		got += (size_t)n;
	}
	close(fd);
	if (got != 4 || magic[0] != 0x00u || magic[1] != 'a' || magic[2] != 's' || magic[3] != 'm') {
		out->reason = "invalid_wasm";
		return;
	}
	out->valid_magic = 1;
	out->ok = 1;
}

typedef struct hwpk_probe_res {
	int ok;
	int configured;
	const char *scheme;
	const char *reason;
} hwpk_probe_res;

// Validate remote URL syntax without ever returning or logging the URL or embedded credentials.
static void probe_hwpk_remote(const char *remote_url, hwpk_probe_res *out) {
	memset(out, 0, sizeof(*out));
	out->scheme = "none";
	if (!remote_url || !*remote_url) {
		out->reason = "not_configured";
		return;
	}
	const char *rest = NULL;
	if (strncmp(remote_url, "http://", 7) == 0) {
		out->scheme = "http";
		rest = remote_url + 7;
	} else if (strncmp(remote_url, "https://", 8) == 0) {
		out->scheme = "https";
		rest = remote_url + 8;
	} else {
		out->reason = "invalid_url";
		return;
	}
	if (!*rest || *rest == '/' || *rest == '?' || *rest == '#') {
		out->scheme = "none";
		out->reason = "invalid_url";
		return;
	}
	const char *auth_end = rest;
	for (const char *p = rest; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20u || c == 0x7fu) {
			out->scheme = "none";
			out->reason = "invalid_url";
			return;
		}
		if (auth_end == rest && (*p == '/' || *p == '?' || *p == '#')) auth_end = p;
	}
	if (auth_end == rest) auth_end = rest + strlen(rest);
	const char *host = rest;
	for (const char *p = rest; p < auth_end; p++) {
		if (*p == '@') host = p + 1;
	}
	if (host >= auth_end || *host == ':') {
		out->scheme = "none";
		out->reason = "invalid_url";
		return;
	}
	const char *port_sep = NULL;
	if (*host == '[') {
		const char *rb = memchr(host + 1, ']', (size_t)(auth_end - (host + 1)));
		if (!rb || rb == host + 1) {
			out->scheme = "none";
			out->reason = "invalid_url";
			return;
		}
		if (rb + 1 < auth_end) {
			if (rb[1] != ':') {
				out->scheme = "none";
				out->reason = "invalid_url";
				return;
			}
			port_sep = rb + 1;
		}
	} else {
		port_sep = memchr(host, ':', (size_t)(auth_end - host));
	}
	if (port_sep) {
		const char *pp = port_sep + 1;
		if (pp >= auth_end) {
			out->scheme = "none";
			out->reason = "invalid_url";
			return;
		}
		uint64_t port = 0;
		for (const char *p = pp; p < auth_end; p++) {
			if (!isdigit((unsigned char)*p)) {
				out->scheme = "none";
				out->reason = "invalid_url";
				return;
			}
			port = port * 10u + (uint64_t)(*p - '0');
			if (port > 65535u) {
				out->scheme = "none";
				out->reason = "invalid_url";
				return;
			}
		}
		if (port == 0) {
			out->scheme = "none";
			out->reason = "invalid_url";
			return;
		}
	}
	out->configured = 1;
	out->ok = 1;
}

// ---- HTTP handlers ----------------------------------------------------------------------------

static int handle_healthz(health_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int is_head = (req->method && strcmp(req->method, "HEAD") == 0);
	int is_get = (!req->method || strcmp(req->method, "GET") == 0);
	if (!is_get && !is_head) {
		add_security_headers(resp);
		add_extra_header(resp, "Allow: GET, HEAD");
		return hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method_not_allowed\"}") == 0 ? 1 : -1;
	}

	uint64_t max_rooms = 0;
	char wasm_path[HEALTH_WASM_PATH_CAP];
	char archive_games[HEALTH_PATH_CAP];
	char archive_manifest[HEALTH_PATH_CAP];
	char hwpk_remote[HEALTH_URL_CAP];

	pthread_rwlock_rdlock(&st->lock);
	max_rooms = st->max_rooms;
	copy_no_trunc(wasm_path, sizeof(wasm_path), st->wasm_path);
	copy_no_trunc(archive_games, sizeof(archive_games), st->archive_games_path);
	copy_no_trunc(archive_manifest, sizeof(archive_manifest), st->archive_manifest_path);
	copy_no_trunc(hwpk_remote, sizeof(hwpk_remote), st->hwpk_remote);
	pthread_rwlock_unlock(&st->lock);

	pg_probe_res pg;
	rcc_probe_res rcc;
	archive_probe_res arch;
	wasm_probe_res wasm;
	hwpk_probe_res hwpk;

	probe_postgres(st->pg, &pg);
	probe_rcc_rooms(max_rooms, &rcc);
	probe_archive(archive_games, archive_manifest, &arch);
	probe_webclient_wasm(wasm_path, &wasm);
	probe_hwpk_remote(hwpk_remote, &hwpk);

	const char *failing[5];
	size_t fail_count = 0;
	if (!pg.ok) failing[fail_count++] = "postgres";
	if (!rcc.ok) failing[fail_count++] = "rcc_rooms";
	if (!arch.ok) failing[fail_count++] = "roblox_archive";
	if (!wasm.ok) failing[fail_count++] = "webclient_wasm";
	if (!hwpk.ok) failing[fail_count++] = "hwpk_remote";

	int ready = (fail_count == 0);
	uint64_t uptime = state_uptime_seconds(st);

	hw_buf b;
	hw_buf_init(&b);
	int err = 0;
	err |= buf_appendf(&b, "{\"status\":\"%s\",\"ready\":%s,\"uptime_seconds\":%" PRIu64 ",\"failing\":[",
	                   ready ? "ready" : "degraded", ready ? "true" : "false", uptime);
	for (size_t i = 0; i < fail_count; i++) {
		err |= buf_appendf(&b, "%s\"%s\"", i ? "," : "", failing[i]);
	}
	err |= buf_appendf(&b, "],\"subsystems\":{");

	// postgres
	err |= buf_appendf(&b, "\"postgres\":{\"ok\":%s", pg.ok ? "true" : "false");
	if (pg.reason) err |= buf_appendf(&b, ",\"reason\":\"%s\"", pg.reason);
	if (pg.has_pool_stats) {
		err |= buf_appendf(&b, ",\"pool_active\":%zu,\"pool_idle\":%zu,\"pool_max\":%zu", pg.pool_active, pg.pool_idle,
		                   pg.pool_max);
	}
	err |= buf_appendf(&b, "},");

	// rcc_rooms
	err |= buf_appendf(&b,
	                   "\"rcc_rooms\":{\"ok\":%s,\"active\":%" PRIu64 ",\"capacity\":%" PRIu64 ",\"available\":%" PRIu64
	                   ",\"players\":%" PRIu64,
	                   rcc.ok ? "true" : "false", rcc.active_rooms, rcc.capacity, rcc.available, rcc.active_players);
	if (rcc.reason) err |= buf_appendf(&b, ",\"reason\":\"%s\"", rcc.reason);
	err |= buf_appendf(&b, "},");

	// roblox_archive
	err |= buf_appendf(&b, "\"roblox_archive\":{\"ok\":%s,\"loaded\":%s", arch.ok ? "true" : "false",
	                   arch.ok ? "true" : "false");
	if (arch.has_game_count) err |= buf_appendf(&b, ",\"games\":%" PRIu64, arch.games);
	if (arch.size_bytes > 0) err |= buf_appendf(&b, ",\"size_bytes\":%" PRIu64, arch.size_bytes);
	if (arch.reason) err |= buf_appendf(&b, ",\"reason\":\"%s\"", arch.reason);
	err |= buf_appendf(&b, "},");

	// webclient_wasm
	err |= buf_appendf(&b, "\"webclient_wasm\":{\"ok\":%s,\"present\":%s,\"valid_magic\":%s,\"size_bytes\":%" PRIu64,
	                   wasm.ok ? "true" : "false", wasm.present ? "true" : "false", wasm.valid_magic ? "true" : "false",
	                   wasm.size_bytes);
	if (wasm.reason) err |= buf_appendf(&b, ",\"reason\":\"%s\"", wasm.reason);
	err |= buf_appendf(&b, "},");

	// hwpk_remote
	err |= buf_appendf(&b, "\"hwpk_remote\":{\"ok\":%s,\"configured\":%s,\"scheme\":\"%s\"", hwpk.ok ? "true" : "false",
	                   hwpk.configured ? "true" : "false", hwpk.scheme);
	if (hwpk.reason) err |= buf_appendf(&b, ",\"reason\":\"%s\"", hwpk.reason);
	err |= buf_appendf(&b, "}}}");

	if (err != 0) {
		hw_buf_free(&b);
		return -1;
	}

	resp->status = ready ? 200 : 503;
	memcpy(resp->content_type, "application/json", sizeof("application/json"));
	add_security_headers(resp);
	int rc = is_head ? hw_app_http_resp_set_body(resp, "", 0) : hw_app_http_resp_set_body(resp, b.data, b.len);
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int handle_metrics(health_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int is_head = (req->method && strcmp(req->method, "HEAD") == 0);
	int is_get = (!req->method || strcmp(req->method, "GET") == 0);
	if (!is_get && !is_head) {
		add_security_headers(resp);
		add_extra_header(resp, "Allow: GET, HEAD");
		return hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method_not_allowed\"}") == 0 ? 1 : -1;
	}

	hw_roblox_metrics_snapshot snap;
	hw_roblox_metrics_snapshot_get(&snap, state_uptime_seconds(st));

	// If a live RCC probe is registered, prefer its live room/player counts.
	pthread_rwlock_rdlock(&g_probe_lock);
	hw_roblox_rcc_probe_fn fn = g_rcc_probe;
	void *ud = g_rcc_probe_ud;
	pthread_rwlock_unlock(&g_probe_lock);
	if (fn) {
		hw_roblox_rcc_status rcc;
		memset(&rcc, 0, sizeof(rcc));
		if (fn(ud, &rcc) == 0) {
			snap.active_rooms = rcc.active_rooms;
			snap.active_players = rcc.active_players;
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int err = 0;
	err |= buf_appendf(&b,
	                   "# HELP roblox_active_rooms Current number of active RCC game rooms.\n"
	                   "# TYPE roblox_active_rooms gauge\n"
	                   "roblox_active_rooms %" PRIu64 "\n"
	                   "# HELP roblox_active_players Current number of connected players across all rooms.\n"
	                   "# TYPE roblox_active_players gauge\n"
	                   "roblox_active_players %" PRIu64 "\n"
	                   "# HELP roblox_place_cache_hits_total Total NVMe/memory place cache hits.\n"
	                   "# TYPE roblox_place_cache_hits_total counter\n"
	                   "roblox_place_cache_hits_total %" PRIu64 "\n"
	                   "# HELP roblox_place_cache_misses_total Total NVMe/memory place cache misses.\n"
	                   "# TYPE roblox_place_cache_misses_total counter\n"
	                   "roblox_place_cache_misses_total %" PRIu64 "\n"
	                   "# HELP roblox_auth_rejects_total Total rejected Roblox authentication attempts.\n"
	                   "# TYPE roblox_auth_rejects_total counter\n"
	                   "roblox_auth_rejects_total %" PRIu64 "\n"
	                   "# HELP roblox_captcha_rejects_total Total rejected Roblox captcha challenges.\n"
	                   "# TYPE roblox_captcha_rejects_total counter\n"
	                   "roblox_captcha_rejects_total %" PRIu64 "\n"
	                   "# HELP roblox_http_5xx_total Total HTTP 5xx responses emitted by the Roblox stack.\n"
	                   "# TYPE roblox_http_5xx_total counter\n"
	                   "roblox_http_5xx_total %" PRIu64 "\n"
	                   "# HELP roblox_uptime_seconds Seconds since the Roblox health module initialized.\n"
	                   "# TYPE roblox_uptime_seconds gauge\n"
	                   "roblox_uptime_seconds %" PRIu64 "\n",
	                   snap.active_rooms, snap.active_players, snap.place_cache_hits_total,
	                   snap.place_cache_misses_total, snap.auth_rejects_total, snap.captcha_rejects_total,
	                   snap.http_5xx_total, snap.uptime_seconds);

	if (err != 0) {
		hw_buf_free(&b);
		return -1;
	}

	resp->status = 200;
	memcpy(resp->content_type, "text/plain; version=0.0.4; charset=utf-8",
	       sizeof("text/plain; version=0.0.4; charset=utf-8"));
	add_security_headers(resp);
	int rc = is_head ? hw_app_http_resp_set_body(resp, "", 0) : hw_app_http_resp_set_body(resp, b.data, b.len);
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *health_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	health_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_rwlock_init(&st->lock, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "rwlock init failed");
		return NULL;
	}
	if (host) {
		st->pg = host->pg;
		st->now_ms = host->now_ms;
		st->clock_ud = host->clock_ud;
		if (host->arg) parse_arg_kv(st, host->arg);
	}
	resolve_config_locked(st);
	st->start_ms = state_now_ms(st);
	return st;
}

static int health_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!state || !req || !req->path || !resp) return 0;
	health_state *st = (health_state *)state;

	if (strcmp(req->path, "/roblox/healthz") == 0) return handle_healthz(st, req, resp);
	if (strcmp(req->path, "/roblox/metrics") == 0) return handle_metrics(st, req, resp);
	return 0;
}

static int health_on_reload(void *state, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	if (!state) return -1;
	health_state *st = (health_state *)state;
	pthread_rwlock_wrlock(&st->lock);
	resolve_config_locked(st);
	pthread_rwlock_unlock(&st->lock);
	return 0;
}

static void health_destroy(void *state) {
	if (!state) return;
	health_state *st = (health_state *)state;
	pthread_rwlock_destroy(&st->lock);
	free(st);
}

static const hw_app_module ROBLOX_HEALTH_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_health",
    .default_mounts = {"/roblox/healthz", "/roblox/metrics"},
    .default_mount_count = 2,
    .init = health_init,
    .on_http = health_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = health_on_reload,
    .destroy = health_destroy,
};

const hw_app_module *hw_app_roblox_health_v1(void) {
	return &ROBLOX_HEALTH_MOD;
}

// ---- Public lock-free metrics & probe registration API ----------------------------------------

void hw_roblox_metrics_set_rooms(uint64_t active_rooms, uint64_t active_players) {
	atomic_store_explicit(&g_active_rooms, active_rooms, memory_order_relaxed);
	atomic_store_explicit(&g_active_players, active_players, memory_order_relaxed);
}

void hw_roblox_metrics_inc_place_cache_hit(uint64_t delta) {
	atomic_fetch_add_explicit(&g_place_cache_hits, delta, memory_order_relaxed);
}

void hw_roblox_metrics_inc_place_cache_miss(uint64_t delta) {
	atomic_fetch_add_explicit(&g_place_cache_misses, delta, memory_order_relaxed);
}

void hw_roblox_metrics_inc_auth_reject(uint64_t delta) {
	atomic_fetch_add_explicit(&g_auth_rejects, delta, memory_order_relaxed);
}

void hw_roblox_metrics_inc_captcha_reject(uint64_t delta) {
	atomic_fetch_add_explicit(&g_captcha_rejects, delta, memory_order_relaxed);
}

void hw_roblox_metrics_inc_http_5xx(uint64_t delta) {
	atomic_fetch_add_explicit(&g_http_5xx, delta, memory_order_relaxed);
}

void hw_roblox_metrics_reset(void) {
	atomic_store_explicit(&g_active_rooms, 0, memory_order_relaxed);
	atomic_store_explicit(&g_active_players, 0, memory_order_relaxed);
	atomic_store_explicit(&g_place_cache_hits, 0, memory_order_relaxed);
	atomic_store_explicit(&g_place_cache_misses, 0, memory_order_relaxed);
	atomic_store_explicit(&g_auth_rejects, 0, memory_order_relaxed);
	atomic_store_explicit(&g_captcha_rejects, 0, memory_order_relaxed);
	atomic_store_explicit(&g_http_5xx, 0, memory_order_relaxed);
}

void hw_roblox_metrics_snapshot_get(hw_roblox_metrics_snapshot *out, uint64_t uptime_seconds) {
	if (!out) return;
	out->active_rooms = atomic_load_explicit(&g_active_rooms, memory_order_relaxed);
	out->active_players = atomic_load_explicit(&g_active_players, memory_order_relaxed);
	out->place_cache_hits_total = atomic_load_explicit(&g_place_cache_hits, memory_order_relaxed);
	out->place_cache_misses_total = atomic_load_explicit(&g_place_cache_misses, memory_order_relaxed);
	out->auth_rejects_total = atomic_load_explicit(&g_auth_rejects, memory_order_relaxed);
	out->captcha_rejects_total = atomic_load_explicit(&g_captcha_rejects, memory_order_relaxed);
	out->http_5xx_total = atomic_load_explicit(&g_http_5xx, memory_order_relaxed);
	out->uptime_seconds = uptime_seconds;
}

void hw_roblox_health_set_rcc_probe(hw_roblox_rcc_probe_fn fn, void *ud) {
	pthread_rwlock_wrlock(&g_probe_lock);
	g_rcc_probe = fn;
	g_rcc_probe_ud = ud;
	pthread_rwlock_unlock(&g_probe_lock);
}

void hw_roblox_health_set_archive_probe(hw_roblox_archive_probe_fn fn, void *ud) {
	pthread_rwlock_wrlock(&g_probe_lock);
	g_archive_probe = fn;
	g_archive_probe_ud = ud;
	pthread_rwlock_unlock(&g_probe_lock);
}
