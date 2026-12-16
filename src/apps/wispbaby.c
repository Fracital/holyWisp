/*
 * apps/wispbaby.c - Fused C11 wisp.baby backend (`use wispbaby;`).
 *
 * Replaces OpenResty's wispstats.lua and external speedtest endpoints in the exact same
 * address space as holyWisp with zero external process, zero Lua, and zero proxy hop:
 *   - GET /live           (cached Redis `wispbaby:live` / `wispstats:live`, or local live stats)
 *   - GET /live/history   (cached Redis `wispbaby:history` / `wispstats:history`, or local m10/h24/d7 rings)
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
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WB_MAX_DOWN_BYTES     (16u * 1024u * 1024u)
#define WB_DEF_DOWN_BYTES     (1024u * 1024u)
#define WB_YOU_SLOTS          4096
#define WB_M10_SLOTS          300u     // 10 min at 2s step
#define WB_H24_SLOTS          288u     // 24 h at 5m step
#define WB_D7_SLOTS           168u     // 7 d at 1h step
#define WB_M10_STEP_MS        2000LL   // 2 seconds
#define WB_H24_STEP_MS        300000LL // 5 minutes
#define WB_D7_STEP_MS         3600000LL
#define WB_H24_ACCUM_TICKS    150u    // 150 x 2s = 5 min
#define WB_D7_ACCUM_BUCKETS   12u     // 12 x 5m = 1 hour
#define WB_HISTORY_EVERY      15u     // 15 x 2s = 30s
#define WB_SNAPSHOT_EVERY     30u     // 30 x 2s = 60s
#define WB_REDIS_STALE_MS     10000LL // 10s staleness threshold for /live
#define WB_SNAP_MAGIC         0x57424831U
#define WB_SNAP_VERSION       1U
#define WB_DEFAULT_STATE_FILE "/var/lib/holywisp/wispbaby-history.bin"

typedef struct wb_you_entry {
	uint8_t hash[16];
	int64_t hour;
	uint64_t bytes;
	uint64_t sessions;
	int used;
} wb_you_entry;

typedef struct wb_snapshot {
	uint32_t magic;
	uint32_t version;
	int64_t saved_ms;
	int64_t started_sec;
	uint64_t total_down_bytes;
	uint64_t total_up_bytes;
	uint64_t total_http_requests;
	uint64_t cur_down_bps;
	uint64_t cur_up_bps;
	int64_t m10_t0_ms;
	uint32_t m10_head;
	uint32_t m10_count;
	int64_t h24_t0_ms;
	uint32_t h24_head;
	uint32_t h24_count;
	int64_t d7_t0_ms;
	uint32_t d7_head;
	uint32_t d7_count;
	uint64_t h24_accum_sum;
	uint32_t h24_accum_n;
	uint32_t d7_accum_n;
	uint64_t d7_accum_sum;
	uint64_t m10_bps[WB_M10_SLOTS];
	uint64_t h24_bps[WB_H24_SLOTS];
	uint64_t d7_bps[WB_D7_SLOTS];
} wb_snapshot;

typedef struct wb_state {
	char site[64];
	char salt[128];
	size_t salt_len;
	char state_file[512];
	int64_t started_sec;
	const hw_app_redis *redis;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	_Atomic uint64_t http_requests;
	_Atomic uint64_t speedtest_down_bytes;
	_Atomic uint64_t speedtest_up_bytes;

	pthread_mutex_t you_mu;
	wb_you_entry you_table[WB_YOU_SLOTS];

	// Protected by stats_mu: multi-resolution rings and cached Redis blobs.
	pthread_mutex_t stats_mu;
	int64_t last_tick_ms;
	uint64_t last_down_bytes;
	uint64_t last_up_bytes;
	uint64_t cur_down_bps;
	uint64_t cur_up_bps;

	int64_t m10_t0_ms;
	uint32_t m10_head;
	uint32_t m10_count;
	uint64_t m10_bps[WB_M10_SLOTS];

	int64_t h24_t0_ms;
	uint32_t h24_head;
	uint32_t h24_count;
	uint64_t h24_bps[WB_H24_SLOTS];
	uint64_t h24_accum_sum;
	uint32_t h24_accum_n;

	int64_t d7_t0_ms;
	uint32_t d7_head;
	uint32_t d7_count;
	uint64_t d7_bps[WB_D7_SLOTS];
	uint64_t d7_accum_sum;
	uint32_t d7_accum_n;

	char *last_redis_live;
	size_t last_redis_live_len;
	int64_t last_redis_live_ms;
	char *last_redis_history;
	size_t last_redis_history_len;

	// Background sampler thread lifecycle.
	pthread_mutex_t stop_mu;
	pthread_cond_t stop_cv;
	_Atomic int stop;
	int sampler_started;
	pthread_t sampler_thread;
} wb_state;

typedef struct wb_buf {
	char *data;
	size_t len;
	size_t cap;
	int oom;
} wb_buf;

static void wb_buf_init(wb_buf *b, size_t initial_cap) {
	b->data = malloc(initial_cap);
	b->len = 0;
	b->cap = b->data ? initial_cap : 0;
	b->oom = b->data ? 0 : 1;
	if (b->data) b->data[0] = '\0';
}

static void wb_buf_free(wb_buf *b) {
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static int wb_buf_reserve(wb_buf *b, size_t extra) {
	if (b->oom) return -1;
	if (b->len + extra + 1 <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap * 2 : 1024;
	while (ncap < b->len + extra + 1) ncap *= 2;
	char *nd = realloc(b->data, ncap);
	if (!nd) {
		b->oom = 1;
		return -1;
	}
	b->data = nd;
	b->cap = ncap;
	return 0;
}

static void wb_buf_appendf(wb_buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void wb_buf_appendf(wb_buf *b, const char *fmt, ...) {
	if (b->oom) return;
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return;
	}
	if (wb_buf_reserve(b, (size_t)n) != 0) {
		va_end(ap2);
		return;
	}
	vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
	va_end(ap2);
	b->len += (size_t)n;
}

static int64_t wb_now_sec(const wb_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static int64_t wb_mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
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

static void wb_ring_push(uint64_t *buf, uint32_t cap, int64_t step_ms, int64_t *t0_ms, uint32_t *head, uint32_t *count,
                         int64_t sample_ms, uint64_t bps) {
	int64_t aligned_ms = (sample_ms / step_ms) * step_ms;
	if (*count == 0) {
		*t0_ms = aligned_ms;
		*head = 0;
		buf[0] = bps;
		*count = 1;
		return;
	}
	uint32_t idx = (*head + *count) % cap;
	buf[idx] = bps;
	if (*count < cap) {
		(*count)++;
	} else {
		*head = (*head + 1) % cap;
		*t0_ms += step_ms;
	}
}

static void wb_ring_gap_fill(uint64_t *buf, uint32_t cap, int64_t step_ms, int64_t *t0_ms, uint32_t *head,
                             uint32_t *count, int64_t elapsed_ms, int64_t now_ms) {
	if (*count == 0 || elapsed_ms < step_ms) return;
	int64_t missed = elapsed_ms / step_ms;
	if (missed >= (int64_t)cap) {
		*count = 0;
		*head = 0;
		*t0_ms = (now_ms / step_ms) * step_ms;
		return;
	}
	for (int64_t i = 0; i < missed; i++) {
		wb_ring_push(buf, cap, step_ms, t0_ms, head, count, now_ms, 0);
	}
}

static void wb_record_sample_locked(wb_state *st, int64_t now_ms, uint64_t down_bps, uint64_t up_bps) {
	st->cur_down_bps = down_bps;
	st->cur_up_bps = up_bps;
	uint64_t total_bps = down_bps + up_bps;

	wb_ring_push(st->m10_bps, WB_M10_SLOTS, WB_M10_STEP_MS, &st->m10_t0_ms, &st->m10_head, &st->m10_count, now_ms,
	             total_bps);

	st->h24_accum_sum += total_bps;
	st->h24_accum_n++;
	if (st->h24_accum_n >= WB_H24_ACCUM_TICKS) {
		uint64_t avg_5m = st->h24_accum_sum / st->h24_accum_n;
		st->h24_accum_sum = 0;
		st->h24_accum_n = 0;
		wb_ring_push(st->h24_bps, WB_H24_SLOTS, WB_H24_STEP_MS, &st->h24_t0_ms, &st->h24_head, &st->h24_count, now_ms,
		             avg_5m);

		st->d7_accum_sum += avg_5m;
		st->d7_accum_n++;
		if (st->d7_accum_n >= WB_D7_ACCUM_BUCKETS) {
			uint64_t avg_1h = st->d7_accum_sum / st->d7_accum_n;
			st->d7_accum_sum = 0;
			st->d7_accum_n = 0;
			wb_ring_push(st->d7_bps, WB_D7_SLOTS, WB_D7_STEP_MS, &st->d7_t0_ms, &st->d7_head, &st->d7_count, now_ms,
			             avg_1h);
		}
	}
}

static void wb_sample_tick(wb_state *st, int64_t dt_ms) {
	if (dt_ms < 1) dt_ms = WB_M10_STEP_MS;
	int64_t now_ms = wb_now_sec(st) * 1000LL;
	uint64_t down_b = atomic_load(&st->speedtest_down_bytes);
	uint64_t up_b = atomic_load(&st->speedtest_up_bytes);

	pthread_mutex_lock(&st->stats_mu);
	uint64_t dd = down_b >= st->last_down_bytes ? (down_b - st->last_down_bytes) : 0;
	uint64_t du = up_b >= st->last_up_bytes ? (up_b - st->last_up_bytes) : 0;
	uint64_t down_bps = (dd * 8000ULL) / (uint64_t)dt_ms;
	uint64_t up_bps = (du * 8000ULL) / (uint64_t)dt_ms;
	st->last_tick_ms = now_ms;
	st->last_down_bytes = down_b;
	st->last_up_bytes = up_b;
	wb_record_sample_locked(st, now_ms, down_bps, up_bps);
	pthread_mutex_unlock(&st->stats_mu);
}

static int wb_redis_get_fallback(const hw_app_redis *redis, const char *primary, const char *fallback, char **val_out,
                                 size_t *len_out) {
	*val_out = NULL;
	*len_out = 0;
	if (!redis || !redis->ops || !redis->ops->get) return -1;
	char *blob = NULL;
	size_t blen = 0;
	int rc = redis->ops->get(redis->impl, primary, &blob, &blen);
	if (rc == 1 && blob && blen > 0) {
		*val_out = blob;
		*len_out = blen;
		return 1;
	}
	free(blob);
	blob = NULL;
	blen = 0;
	if (rc == 0 && fallback) {
		rc = redis->ops->get(redis->impl, fallback, &blob, &blen);
		if (rc == 1 && blob && blen > 0) {
			*val_out = blob;
			*len_out = blen;
			return 1;
		}
		free(blob);
	}
	return rc;
}

static void wb_refresh_redis(wb_state *st, int want_history) {
	if (!st->redis || !st->redis->ops || !st->redis->ops->get) return;

	char *blob = NULL;
	size_t blen = 0;
	if (wb_redis_get_fallback(st->redis, "wispbaby:live", "wispstats:live", &blob, &blen) == 1 && blob && blen > 2 &&
	    blob[0] == '{') {
		int64_t now_ms = wb_now_sec(st) * 1000LL;
		pthread_mutex_lock(&st->stats_mu);
		char *old = st->last_redis_live;
		st->last_redis_live = blob;
		st->last_redis_live_len = blen;
		st->last_redis_live_ms = now_ms;
		pthread_mutex_unlock(&st->stats_mu);
		free(old);
		blob = NULL;
	}
	free(blob);

	if (!want_history) {
		pthread_mutex_lock(&st->stats_mu);
		want_history = (st->last_redis_history == NULL);
		pthread_mutex_unlock(&st->stats_mu);
	}
	if (want_history) {
		char *hblob = NULL;
		size_t hlen = 0;
		if (wb_redis_get_fallback(st->redis, "wispbaby:history", "wispstats:history", &hblob, &hlen) == 1 && hblob &&
		    hlen > 1 && hblob[0] == '{') {
			pthread_mutex_lock(&st->stats_mu);
			char *old = st->last_redis_history;
			st->last_redis_history = hblob;
			st->last_redis_history_len = hlen;
			pthread_mutex_unlock(&st->stats_mu);
			free(old);
			hblob = NULL;
		}
		free(hblob);
	}
}

static void wb_snapshot_save(wb_state *st) {
	if (!st->state_file[0]) return;

	wb_snapshot *snap = calloc(1, sizeof(*snap));
	if (!snap) return;

	snap->magic = WB_SNAP_MAGIC;
	snap->version = WB_SNAP_VERSION;
	snap->saved_ms = wb_now_sec(st) * 1000LL;
	snap->started_sec = st->started_sec;
	snap->total_down_bytes = atomic_load(&st->speedtest_down_bytes);
	snap->total_up_bytes = atomic_load(&st->speedtest_up_bytes);
	snap->total_http_requests = atomic_load(&st->http_requests);

	pthread_mutex_lock(&st->stats_mu);
	snap->cur_down_bps = st->cur_down_bps;
	snap->cur_up_bps = st->cur_up_bps;
	snap->m10_t0_ms = st->m10_t0_ms;
	snap->m10_head = st->m10_head;
	snap->m10_count = st->m10_count;
	snap->h24_t0_ms = st->h24_t0_ms;
	snap->h24_head = st->h24_head;
	snap->h24_count = st->h24_count;
	snap->d7_t0_ms = st->d7_t0_ms;
	snap->d7_head = st->d7_head;
	snap->d7_count = st->d7_count;
	snap->h24_accum_sum = st->h24_accum_sum;
	snap->h24_accum_n = st->h24_accum_n;
	snap->d7_accum_sum = st->d7_accum_sum;
	snap->d7_accum_n = st->d7_accum_n;
	memcpy(snap->m10_bps, st->m10_bps, sizeof(snap->m10_bps));
	memcpy(snap->h24_bps, st->h24_bps, sizeof(snap->h24_bps));
	memcpy(snap->d7_bps, st->d7_bps, sizeof(snap->d7_bps));
	pthread_mutex_unlock(&st->stats_mu);

	char tmp_path[528];
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", st->state_file);
	FILE *f = fopen(tmp_path, "wb");
	if (!f) {
		free(snap);
		return;
	}
	size_t wrote = fwrite(snap, sizeof(*snap), 1, f);
	int rc = fclose(f);
	free(snap);
	if (wrote == 1 && rc == 0) {
		if (rename(tmp_path, st->state_file) != 0) {
			(void)remove(tmp_path);
		}
	} else {
		(void)remove(tmp_path);
	}
}

static void wb_snapshot_load(wb_state *st) {
	if (!st->state_file[0]) return;
	FILE *f = fopen(st->state_file, "rb");
	if (!f) return;

	wb_snapshot *snap = calloc(1, sizeof(*snap));
	if (!snap) {
		fclose(f);
		return;
	}
	size_t nread = fread(snap, sizeof(*snap), 1, f);
	fclose(f);
	if (nread != 1 || snap->magic != WB_SNAP_MAGIC || snap->version != WB_SNAP_VERSION ||
	    snap->m10_count > WB_M10_SLOTS || snap->m10_head >= WB_M10_SLOTS || snap->h24_count > WB_H24_SLOTS ||
	    snap->h24_head >= WB_H24_SLOTS || snap->d7_count > WB_D7_SLOTS || snap->d7_head >= WB_D7_SLOTS ||
	    snap->h24_accum_n >= WB_H24_ACCUM_TICKS || snap->d7_accum_n >= WB_D7_ACCUM_BUCKETS) {
		free(snap);
		return;
	}

	int64_t now_ms = wb_now_sec(st) * 1000LL;
	int64_t elapsed_ms = now_ms > snap->saved_ms ? (now_ms - snap->saved_ms) : 0;

	if (snap->started_sec > 0 && snap->started_sec <= wb_now_sec(st)) {
		st->started_sec = snap->started_sec;
	}
	atomic_store(&st->speedtest_down_bytes, snap->total_down_bytes);
	atomic_store(&st->speedtest_up_bytes, snap->total_up_bytes);
	atomic_store(&st->http_requests, snap->total_http_requests);

	pthread_mutex_lock(&st->stats_mu);
	st->last_tick_ms = now_ms;
	st->last_down_bytes = snap->total_down_bytes;
	st->last_up_bytes = snap->total_up_bytes;
	st->cur_down_bps = elapsed_ms >= WB_M10_STEP_MS ? 0 : snap->cur_down_bps;
	st->cur_up_bps = elapsed_ms >= WB_M10_STEP_MS ? 0 : snap->cur_up_bps;

	st->m10_t0_ms = snap->m10_t0_ms;
	st->m10_head = snap->m10_head;
	st->m10_count = snap->m10_count;
	memcpy(st->m10_bps, snap->m10_bps, sizeof(st->m10_bps));

	st->h24_t0_ms = snap->h24_t0_ms;
	st->h24_head = snap->h24_head;
	st->h24_count = snap->h24_count;
	memcpy(st->h24_bps, snap->h24_bps, sizeof(st->h24_bps));
	st->h24_accum_sum = snap->h24_accum_sum;
	st->h24_accum_n = snap->h24_accum_n;

	st->d7_t0_ms = snap->d7_t0_ms;
	st->d7_head = snap->d7_head;
	st->d7_count = snap->d7_count;
	memcpy(st->d7_bps, snap->d7_bps, sizeof(st->d7_bps));
	st->d7_accum_sum = snap->d7_accum_sum;
	st->d7_accum_n = snap->d7_accum_n;

	if (elapsed_ms >= WB_M10_STEP_MS) {
		wb_ring_gap_fill(st->m10_bps, WB_M10_SLOTS, WB_M10_STEP_MS, &st->m10_t0_ms, &st->m10_head, &st->m10_count,
		                 elapsed_ms, now_ms);
	}
	if (elapsed_ms >= WB_H24_STEP_MS) {
		wb_ring_gap_fill(st->h24_bps, WB_H24_SLOTS, WB_H24_STEP_MS, &st->h24_t0_ms, &st->h24_head, &st->h24_count,
		                 elapsed_ms, now_ms);
		st->h24_accum_sum = 0;
		st->h24_accum_n = 0;
	}
	if (elapsed_ms >= WB_D7_STEP_MS) {
		wb_ring_gap_fill(st->d7_bps, WB_D7_SLOTS, WB_D7_STEP_MS, &st->d7_t0_ms, &st->d7_head, &st->d7_count, elapsed_ms,
		                 now_ms);
		st->d7_accum_sum = 0;
		st->d7_accum_n = 0;
	}
	pthread_mutex_unlock(&st->stats_mu);
	free(snap);
}

static void *wb_sampler_main(void *arg) {
	wb_state *st = arg;
	void *stack = hw_sys_thread_begin("hw-wispbaby");

	// Warm the Redis cache immediately on startup without blocking wb_init or workers.
	if (!atomic_load(&st->stop) && st->redis) {
		wb_refresh_redis(st, 1);
	}

	int64_t prev_mono_ms = wb_mono_ms();
	int64_t next_tick_mono_ms = prev_mono_ms + WB_M10_STEP_MS;
	uint32_t ticks = 0;

	for (;;) {
		pthread_mutex_lock(&st->stop_mu);
		while (!atomic_load(&st->stop)) {
			int64_t rem_ms = next_tick_mono_ms - wb_mono_ms();
			if (rem_ms <= 0) break;
			if (rem_ms > WB_M10_STEP_MS) rem_ms = WB_M10_STEP_MS;
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += (time_t)(rem_ms / 1000LL);
			ts.tv_nsec += (long)((rem_ms % 1000LL) * 1000000LL);
			if (ts.tv_nsec >= 1000000000L) {
				ts.tv_sec += 1;
				ts.tv_nsec -= 1000000000L;
			}
			pthread_cond_timedwait(&st->stop_cv, &st->stop_mu, &ts);
		}
		int stopping = atomic_load(&st->stop);
		pthread_mutex_unlock(&st->stop_mu);
		if (stopping) break;

		int64_t now_mono_ms = wb_mono_ms();
		int64_t dt_ms = now_mono_ms - prev_mono_ms;
		prev_mono_ms = now_mono_ms;
		next_tick_mono_ms += WB_M10_STEP_MS;
		if (now_mono_ms > next_tick_mono_ms + WB_M10_STEP_MS * 2) {
			next_tick_mono_ms = now_mono_ms + WB_M10_STEP_MS;
		}
		ticks++;

		wb_sample_tick(st, dt_ms);

		if (!atomic_load(&st->stop) && st->redis) {
			wb_refresh_redis(st, (ticks % WB_HISTORY_EVERY) == 0);
		}
		if (!atomic_load(&st->stop) && (ticks % WB_SNAPSHOT_EVERY) == 0) {
			wb_snapshot_save(st);
		}
	}

	hw_sys_thread_end(stack);
	return NULL;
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

static void wb_copy_ring(const uint64_t *src, uint32_t cap, uint32_t head, uint32_t count, uint64_t *dst) {
	for (uint32_t i = 0; i < count; i++) {
		dst[i] = src[(head + i) % cap];
	}
}

static void wb_buf_append_ring_block(wb_buf *b, const char *site_esc, int64_t step_ms, int64_t t0_ms,
                                     const uint64_t *vals, uint32_t count, int64_t now_ms) {
	int64_t block_t0 = count > 0 ? t0_ms : (now_ms / step_ms) * step_ms;
	wb_buf_appendf(b, "{\"step\":%lld,\"t0\":%lld,\"sites\":{\"%s\":[", (long long)step_ms, (long long)block_t0,
	               site_esc);
	if (count == 0) {
		wb_buf_appendf(b, "0");
	} else {
		for (uint32_t i = 0; i < count; i++) {
			wb_buf_appendf(b, "%s%llu", i ? "," : "", (unsigned long long)vals[i]);
		}
	}
	wb_buf_appendf(b, "]}}");
}

static void *wb_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	wb_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->you_mu, NULL);
	pthread_mutex_init(&st->stats_mu, NULL);
	pthread_mutex_init(&st->stop_mu, NULL);
	pthread_cond_init(&st->stop_cv, NULL);
	atomic_init(&st->stop, 0);

	if (host) {
		st->redis = host->redis;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	const char *site = (host && host->arg && host->arg[0]) ? host->arg : getenv("WISPBABY_SITE");
	snprintf(st->site, sizeof(st->site), "%s", (site && *site) ? site : "edge");

	const char *sf = getenv("WISPBABY_STATE_FILE");
	snprintf(st->state_file, sizeof(st->state_file), "%s", (sf && *sf) ? sf : WB_DEFAULT_STATE_FILE);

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
	st->last_tick_ms = st->started_sec * 1000LL;
	st->m10_t0_ms = (st->last_tick_ms / WB_M10_STEP_MS) * WB_M10_STEP_MS;
	st->h24_t0_ms = (st->last_tick_ms / WB_H24_STEP_MS) * WB_H24_STEP_MS;
	st->d7_t0_ms = (st->last_tick_ms / WB_D7_STEP_MS) * WB_D7_STEP_MS;

	wb_snapshot_load(st);

	if (pthread_create(&st->sampler_thread, NULL, wb_sampler_main, st) == 0) {
		st->sampler_started = 1;
	}
	return st;
}

static int wb_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	wb_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/live") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: public, max-age=1");
		int64_t now_ms = wb_now_sec(st) * 1000LL;

		// Serve directly from in-memory Redis cache (refreshed on the background thread).
		char *cached = NULL;
		size_t cached_len = 0;
		int64_t cached_ms = 0;
		pthread_mutex_lock(&st->stats_mu);
		if (st->last_redis_live && st->last_redis_live_len > 2 && st->last_redis_live[0] == '{') {
			cached = malloc(st->last_redis_live_len + 1);
			if (cached) {
				memcpy(cached, st->last_redis_live, st->last_redis_live_len + 1);
				cached_len = st->last_redis_live_len;
				cached_ms = st->last_redis_live_ms;
			}
		}
		pthread_mutex_unlock(&st->stats_mu);

		if (cached) {
			int stale = (now_ms - cached_ms) > WB_REDIS_STALE_MS;
			char prefix[128];
			int plen = snprintf(prefix, sizeof(prefix), "{\"served\":%lld,\"stale\":%s,", (long long)now_ms,
			                    stale ? "true" : "false");
			size_t total = (size_t)plen + (cached_len - 1);
			char *out = malloc(total + 1);
			if (out) {
				memcpy(out, prefix, (size_t)plen);
				memcpy(out + plen, cached + 1, cached_len - 1);
				out[total] = '\0';
				hw_app_http_resp_set_json(resp, 200, out);
				free(out);
				free(cached);
				return 1;
			}
			free(cached);
		}

		char site_esc[128], city_esc[128], cc_esc[32];
		const char *city_env = getenv("WISPBABY_CITY");
		const char *cc_env = getenv("WISPBABY_COUNTRY");
		json_escape(st->site, site_esc, sizeof(site_esc));
		json_escape((city_env && *city_env) ? city_env : "Ashburn", city_esc, sizeof(city_esc));
		json_escape((cc_env && *cc_env) ? cc_env : "US", cc_esc, sizeof(cc_esc));

		uint64_t down_b = atomic_load(&st->speedtest_down_bytes);
		uint64_t up_b = atomic_load(&st->speedtest_up_bytes);
		uint64_t total_b = down_b + up_b;
		uint64_t reqs = atomic_load(&st->http_requests);

		uint64_t down_bps, up_bps;
		int64_t t0_ms;
		uint64_t tail_copy[WB_M10_SLOTS];
		uint32_t tail_n = 0;
		pthread_mutex_lock(&st->stats_mu);
		down_bps = st->cur_down_bps;
		up_bps = st->cur_up_bps;
		t0_ms = st->m10_t0_ms;
		tail_n = st->m10_count;
		wb_copy_ring(st->m10_bps, WB_M10_SLOTS, st->m10_head, tail_n, tail_copy);
		pthread_mutex_unlock(&st->stats_mu);

		wb_buf b;
		wb_buf_init(&b, 2048);
		wb_buf_appendf(&b,
		               "{\"v\":1,\"ts\":%lld,\"served\":%lld,\"stale\":false,"
		               "\"now\":{\"downBps\":%llu,\"upBps\":%llu,\"sessions\":%llu,\"streams\":0},"
		               "\"sites\":[{\"site\":\"%s\",\"city\":\"%s\",\"country\":\"%s\",\"up\":true,"
		               "\"downBps\":%llu,\"upBps\":%llu,\"sessions\":%llu,\"streams\":0}],"
		               "\"totals\":{\"all\":{\"bytes\":%llu,\"sessions\":%llu,\"since\":%lld}},"
		               "\"speedtestBytes\":%llu,\"tail\":",
		               (long long)now_ms, (long long)now_ms, (unsigned long long)down_bps, (unsigned long long)up_bps,
		               (unsigned long long)reqs, site_esc, city_esc, cc_esc, (unsigned long long)down_bps,
		               (unsigned long long)up_bps, (unsigned long long)reqs, (unsigned long long)total_b,
		               (unsigned long long)reqs, (long long)(st->started_sec * 1000LL), (unsigned long long)total_b);
		wb_buf_append_ring_block(&b, site_esc, WB_M10_STEP_MS, t0_ms, tail_copy, tail_n, now_ms);
		wb_buf_appendf(&b, "}\n");
		if (!b.oom && b.data) {
			hw_app_http_resp_set_json(resp, 200, b.data);
		} else {
			hw_app_http_resp_set_json(resp, 503, "{\"v\":1,\"stale\":true}\n");
		}
		wb_buf_free(&b);
		return 1;
	}

	if (strcmp(req->path, "/live/history") == 0) {
		atomic_fetch_add(&st->http_requests, 1);
		add_hdr(resp, "Cache-Control: public, max-age=30");

		// Serve directly from in-memory Redis cache when available.
		pthread_mutex_lock(&st->stats_mu);
		if (st->last_redis_history && st->last_redis_history_len > 1) {
			resp->status = 200;
			snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
			hw_app_http_resp_set_body(resp, st->last_redis_history, st->last_redis_history_len);
			pthread_mutex_unlock(&st->stats_mu);
			return 1;
		}
		int64_t m10_t0 = st->m10_t0_ms;
		uint32_t m10_n = st->m10_count;
		int64_t h24_t0 = st->h24_t0_ms;
		uint32_t h24_n = st->h24_count;
		int64_t d7_t0 = st->d7_t0_ms;
		uint32_t d7_n = st->d7_count;
		uint64_t m10_copy[WB_M10_SLOTS];
		uint64_t h24_copy[WB_H24_SLOTS];
		uint64_t d7_copy[WB_D7_SLOTS];
		wb_copy_ring(st->m10_bps, WB_M10_SLOTS, st->m10_head, m10_n, m10_copy);
		wb_copy_ring(st->h24_bps, WB_H24_SLOTS, st->h24_head, h24_n, h24_copy);
		wb_copy_ring(st->d7_bps, WB_D7_SLOTS, st->d7_head, d7_n, d7_copy);
		pthread_mutex_unlock(&st->stats_mu);

		int64_t now_ms = wb_now_sec(st) * 1000LL;
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));

		wb_buf b;
		wb_buf_init(&b, 4096);
		wb_buf_appendf(&b, "{\"v\":1,\"ts\":%lld,\"m10\":", (long long)now_ms);
		wb_buf_append_ring_block(&b, site_esc, WB_M10_STEP_MS, m10_t0, m10_copy, m10_n, now_ms);
		wb_buf_appendf(&b, ",\"h24\":");
		wb_buf_append_ring_block(&b, site_esc, WB_H24_STEP_MS, h24_t0, h24_copy, h24_n, now_ms);
		wb_buf_appendf(&b, ",\"d7\":");
		wb_buf_append_ring_block(&b, site_esc, WB_D7_STEP_MS, d7_t0, d7_copy, d7_n, now_ms);
		wb_buf_appendf(&b, ",\"domainLabels\":[]}\n");
		if (!b.oom && b.data) {
			hw_app_http_resp_set_json(resp, 200, b.data);
		} else {
			hw_app_http_resp_set_json(resp, 503, "{\"v\":1}\n");
		}
		wb_buf_free(&b);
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
		char json[768];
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

	pthread_mutex_lock(&st->stop_mu);
	atomic_store(&st->stop, 1);
	pthread_cond_broadcast(&st->stop_cv);
	pthread_mutex_unlock(&st->stop_mu);
	if (st->sampler_started) {
		pthread_join(st->sampler_thread, NULL);
	}

	// Flush pending byte delta into m10 before persisting so short-lived runs keep their sample.
	uint64_t down_b = atomic_load(&st->speedtest_down_bytes);
	uint64_t up_b = atomic_load(&st->speedtest_up_bytes);
	if (down_b > st->last_down_bytes || up_b > st->last_up_bytes) {
		wb_sample_tick(st, WB_M10_STEP_MS);
	}
	wb_snapshot_save(st);

	free(st->last_redis_live);
	free(st->last_redis_history);
	pthread_cond_destroy(&st->stop_cv);
	pthread_mutex_destroy(&st->stop_mu);
	pthread_mutex_destroy(&st->stats_mu);
	pthread_mutex_destroy(&st->you_mu);
	free(st);
}

static const hw_app_module K_WISPBABY_MODULE = {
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

const hw_app_module *hw_app_wispbaby_v1(void) {
	return &K_WISPBABY_MODULE;
}
