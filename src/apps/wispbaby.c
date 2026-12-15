/*
 * apps/wispbaby.c - Fused C11 wisp.baby backend (`use wispbaby;`).
 *
 * Replaces OpenResty's wispstats.lua and external speedtest endpoints in the exact same
 * address space as holyWisp with zero external process, zero Lua, and zero proxy hop:
 *   - GET /live           (collector blob from shared Redis `wispstats:live`, or local live stats)
 *   - GET /live/history   (shared Redis `wispstats:history`, or empty history fallback)
 *   - GET /you            (verified client IP, site tag, 24h per-salted-HMAC usage, no-store)
 *   - GET /where          (edge site identity JSON)
 *   - GET /stats.json     (live box-level relay + speedtest counters)
 *   - GET /speedtest/ping (204 No Content latency probe)
 *   - GET /speedtest/down (?bytes=N up to 16 MiB pseudo-random payload)
 *   - POST /speedtest/up  (upload sink returning {"ok":true,"bytes":N})
 */
#include "holywisp/app.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WB_MAX_DOWN_BYTES (16u * 1024u * 1024u)
#define WB_DEF_DOWN_BYTES (1024u * 1024u)
#define WB_YOU_SLOTS      4096

typedef struct wb_you_entry {
	uint8_t hash[16];
	int64_t hour;
	uint64_t bytes;
	uint64_t sessions;
	int used;
} wb_you_entry;

typedef struct wb_state {
	char site[64];
	char salt[128];
	size_t salt_len;
	int64_t started_sec;
	const hw_app_redis *redis;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	_Atomic uint64_t http_requests;
	_Atomic uint64_t speedtest_down_bytes;
	_Atomic uint64_t speedtest_up_bytes;
	pthread_mutex_t you_mu;
	wb_you_entry you_table[WB_YOU_SLOTS];
} wb_state;

static int64_t wb_now_sec(const wb_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void json_escape(const char *in, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
		if (*p == '"' || *p == '\\') {
			if (o + 2 >= cap) break;
			out[o++] = '\\';
			out[o++] = *p;
		} else if ((unsigned char)*p >= 0x20) {
			out[o++] = *p;
		}
	}
	out[o] = '\0';
}

static void wb_client_hash(const wb_state *st, const char *ip, uint8_t out16[16]) {
	uint8_t mac[HW_SHA256_LEN];
	const char *addr = ip ? ip : "";
	hw_hmac_sha256((const uint8_t *)st->salt, st->salt_len, addr, strlen(addr), mac);
	memcpy(out16, mac, 16);
}

static void wb_you_record(wb_state *st, const char *ip, uint64_t bytes, uint64_t sessions) {
	uint8_t h[16];
	wb_client_hash(st, ip, h);
	int64_t hr = wb_now_sec(st) / 3600;
	uint32_t idx = ((uint32_t)h[0] | ((uint32_t)h[1] << 8)) & (WB_YOU_SLOTS - 1);
	pthread_mutex_lock(&st->you_mu);
	wb_you_entry *e = &st->you_table[idx];
	if (!e->used || memcmp(e->hash, h, 16) != 0 || hr - e->hour >= 24) {
		memcpy(e->hash, h, 16);
		e->hour = hr;
		e->bytes = bytes;
		e->sessions = sessions;
		e->used = 1;
	} else {
		e->bytes += bytes;
		e->sessions += sessions;
	}
	pthread_mutex_unlock(&st->you_mu);
}

static void wb_you_read(wb_state *st, const char *ip, uint64_t *bytes_out, uint64_t *sessions_out) {
	*bytes_out = 0;
	*sessions_out = 0;
	uint8_t h[16];
	wb_client_hash(st, ip, h);
	int64_t hr = wb_now_sec(st) / 3600;
	uint32_t idx = ((uint32_t)h[0] | ((uint32_t)h[1] << 8)) & (WB_YOU_SLOTS - 1);
	pthread_mutex_lock(&st->you_mu);
	const wb_you_entry *e = &st->you_table[idx];
	if (e->used && memcmp(e->hash, h, 16) == 0 && hr - e->hour < 24) {
		*bytes_out = e->bytes;
		*sessions_out = e->sessions;
	}
	pthread_mutex_unlock(&st->you_mu);
}

static size_t parse_down_bytes(const char *query) {
	if (!query || !*query) return WB_DEF_DOWN_BYTES;
	const char *p = strstr(query, "bytes=");
	if (!p) return WB_DEF_DOWN_BYTES;
	p += 6;
	unsigned long long v = strtoull(p, NULL, 10);
	if (v == 0) return WB_DEF_DOWN_BYTES;
	if (v > WB_MAX_DOWN_BYTES) return WB_MAX_DOWN_BYTES;
	return (size_t)v;
}

static void *wb_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	wb_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->you_mu, NULL);
	if (host) {
		st->redis = host->redis;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	const char *site = (host && host->arg && host->arg[0]) ? host->arg : getenv("WISPBABY_SITE");
	snprintf(st->site, sizeof(st->site), "%s", (site && *site) ? site : "edge");

	const char *salt = getenv("WISPSTATS_SALT");
	if (salt && strlen(salt) >= 16) {
		snprintf(st->salt, sizeof(st->salt), "%s", salt);
		st->salt_len = strlen(st->salt);
	} else {
		uint8_t rnd[32];
		(void)hw_sys_random(rnd, sizeof(rnd));
		static const char hex[] = "0123456789abcdef";
		for (size_t i = 0; i < 32; i++) {
			st->salt[i * 2] = hex[rnd[i] >> 4];
			st->salt[i * 2 + 1] = hex[rnd[i] & 0x0f];
		}
		st->salt[64] = '\0';
		st->salt_len = 64;
	}
	st->started_sec = wb_now_sec(st);
	return st;
}

static int wb_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	wb_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/live") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: public, max-age=1");
		int64_t now_ms = wb_now_sec(st) * 1000LL;
		if (st->redis && st->redis->ops && st->redis->ops->get) {
			char *blob = NULL;
			size_t blen = 0;
			if (st->redis->ops->get(st->redis->impl, "wispstats:live", &blob, &blen) == 0 && blob && blen > 2 &&
			    blob[0] == '{') {
				char prefix[128];
				int plen = snprintf(prefix, sizeof(prefix), "{\"served\":%lld,\"stale\":false,", (long long)now_ms);
				size_t total = (size_t)plen + (blen - 1);
				char *out = malloc(total + 1);
				if (out) {
					memcpy(out, prefix, (size_t)plen);
					memcpy(out + plen, blob + 1, blen - 1);
					out[total] = '\0';
					hw_app_http_resp_set_json(resp, 200, out);
					free(out);
					free(blob);
					return 1;
				}
			}
			free(blob);
		}
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));
		int64_t up = wb_now_sec(st) - st->started_sec;
		if (up < 0) up = 0;
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"v\":1,\"served\":%lld,\"stale\":false,\"site\":\"%s\",\"engine\":\"holywisp-c11\","
		         "\"uptime\":%lld,\"speedtestBytes\":%llu}\n",
		         (long long)now_ms, site_esc, (long long)up,
		         (unsigned long long)(atomic_load(&st->speedtest_down_bytes) + atomic_load(&st->speedtest_up_bytes)));
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/live/history") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: public, max-age=30");
		if (st->redis && st->redis->ops && st->redis->ops->get) {
			char *blob = NULL;
			size_t blen = 0;
			if (st->redis->ops->get(st->redis->impl, "wispstats:history", &blob, &blen) == 0 && blob && blen > 1) {
				resp->status = 200;
				snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
				hw_app_http_resp_set_body(resp, blob, blen);
				free(blob);
				return 1;
			}
			free(blob);
		}
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));
		char json[256];
		snprintf(json, sizeof(json), "{\"v\":1,\"site\":\"%s\",\"points\":[]}\n", site_esc);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/you") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		const char *ip = req->client_ip ? req->client_ip : "";
		uint64_t bytes = 0, sessions = 0;
		wb_you_read(st, ip, &bytes, &sessions);
		char ip_esc[128], site_esc[128];
		json_escape(ip, ip_esc, sizeof(ip_esc));
		json_escape(st->site, site_esc, sizeof(site_esc));
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"v\":1,\"ip\":\"%s\",\"city\":null,\"country\":null,\"site\":\"%s\","
		         "\"rttMs\":null,\"openSessions\":0,\"day\":{\"bytes\":%llu,\"sessions\":%llu}}\n",
		         ip_esc, site_esc, (unsigned long long)bytes, (unsigned long long)sessions);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/where") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		const char *addr_env = getenv("WISPBABY_ADDR");
		const char *host_env = getenv("WISPBABY_HOST");
		const char *city_env = getenv("WISPBABY_CITY");
		const char *cc_env = getenv("WISPBABY_COUNTRY");
		char site_esc[128], addr_esc[128], host_esc[128], city_esc[128], cc_esc[32];
		json_escape(st->site, site_esc, sizeof(site_esc));
		json_escape((addr_env && *addr_env) ? addr_env : "127.0.0.1", addr_esc, sizeof(addr_esc));
		json_escape((host_env && *host_env) ? host_env : "wisp.baby", host_esc, sizeof(host_esc));
		json_escape((city_env && *city_env) ? city_env : "Ashburn", city_esc, sizeof(city_esc));
		json_escape((cc_env && *cc_env) ? cc_env : "US", cc_esc, sizeof(cc_esc));
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"site\":\"%s\",\"host\":\"%s\",\"addr\":\"%s\",\"city\":\"%s\","
		         "\"country\":\"%s\",\"engine\":\"holywisp-c11\"}\n",
		         site_esc, host_esc, addr_esc, city_esc, cc_esc);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/stats.json") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));
		int64_t up = wb_now_sec(st) - st->started_sec;
		if (up < 0) up = 0;
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"v\":1,\"site\":\"%s\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
		         "\"httpRequests\":%llu,\"speedtestBytesDown\":%llu,\"speedtestBytesUp\":%llu}\n",
		         site_esc, (long long)up, (unsigned long long)atomic_load(&st->http_requests),
		         (unsigned long long)atomic_load(&st->speedtest_down_bytes),
		         (unsigned long long)atomic_load(&st->speedtest_up_bytes));
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/ping") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		resp->status = 204;
		resp->content_type[0] = '\0';
		return 1;
	}

	if (strncmp(req->path, "/speedtest/range/", 17) == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		if (strcmp(req->method, "POST") == 0) {
			atomic_fetch_add(&st->speedtest_up_bytes, req->body_len);
			wb_you_record(st, req->client_ip, req->body_len, 0);
			hw_app_http_resp_set_json(resp, 200, "{\"ok\":true}\n");
			return 1;
		}
		const char *spec = req->path + 17;
		unsigned long long a = 0, b = 0;
		size_t n = 65536;
		const char *dash = strchr(spec, '-');
		if (dash) {
			a = strtoull(spec, NULL, 10);
			b = strtoull(dash + 1, NULL, 10);
			if (b >= a) n = (size_t)(b - a + 1);
		}
		if (n < 1) n = 1;
		if (n > 16U * 1024U * 1024U) n = 16U * 1024U * 1024U;
		uint8_t *buf = malloc(n);
		if (!buf) {
			hw_app_http_resp_set_json(resp, 503, "{\"ok\":false}\n");
			return 1;
		}
		uint64_t x = 0x9e3779b97f4a7c15ULL ^ (uint64_t)wb_now_sec(st);
		size_t i = 0;
		for (; i + 8 <= n; i += 8) {
			x ^= x << 13;
			x ^= x >> 7;
			x ^= x << 17;
			memcpy(buf + i, &x, 8);
		}
		for (; i < n; i++) buf[i] = (uint8_t)(x >> ((i & 7u) * 8u));
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/octet-stream");
		hw_app_http_resp_set_body(resp, buf, n);
		free(buf);
		atomic_fetch_add(&st->speedtest_down_bytes, n);
		wb_you_record(st, req->client_ip, n, 0);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/down") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		size_t n = parse_down_bytes(req->query);
		uint8_t *buf = malloc(n);
		if (!buf) {
			hw_app_http_resp_set_json(resp, 503, "{\"ok\":false}\n");
			return 1;
		}
		// Fast xorshift64 fill so intermediary compression cannot distort throughput readings.
		uint64_t x = 0x9e3779b97f4a7c15ULL ^ (uint64_t)wb_now_sec(st);
		size_t i = 0;
		for (; i + 8 <= n; i += 8) {
			x ^= x << 13;
			x ^= x >> 7;
			x ^= x << 17;
			memcpy(buf + i, &x, 8);
		}
		for (; i < n; i++) buf[i] = (uint8_t)(x >> ((i & 7u) * 8u));
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/octet-stream");
		hw_app_http_resp_set_body(resp, buf, n);
		free(buf);
		atomic_fetch_add(&st->speedtest_down_bytes, n);
		wb_you_record(st, req->client_ip, n, 0);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/up") == 0 && strcmp(req->method, "POST") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: no-store");
		atomic_fetch_add(&st->speedtest_up_bytes, req->body_len);
		wb_you_record(st, req->client_ip, req->body_len, 0);
		char json[128];
		snprintf(json, sizeof(json), "{\"ok\":true,\"bytes\":%zu}\n", req->body_len);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	return 0;
}

static void wb_destroy(void *state) {
	wb_state *st = state;
	if (!st) return;
	pthread_mutex_destroy(&st->you_mu);
	free(st);
}

static const hw_app_module k_wispbaby_module = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "wispbaby",
    .default_mounts = {"/live", "/you", "/where", "/stats.json", "/speedtest/"},
    .default_mount_count = 5,
    .init = wb_init,
    .on_http = wb_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = wb_destroy,
};

const hw_app_module *hw_app_wispbaby_v1(void);

const hw_app_module *hw_app_wispbaby_v1(void) {
	return &k_wispbaby_module;
}
