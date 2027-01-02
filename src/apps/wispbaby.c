/*
 * apps/wispbaby.c - Fused C11 wisp.baby backend (`use wispbaby;`).
 *
 * Replaces OpenResty's wispstats.lua and external speedtest endpoints in the exact same
 * address space as holyWisp with zero external process, zero Lua, and zero proxy hop:
 *   - GET /live           (cached Redis `wispbaby:live` / `wispstats:live`, or live local relay stats)
 *   - GET /live/history   (cached Redis `wispbaby:history` / `wispstats:history`, or local m10/h24/d7 rings)
 *   - GET /you            (verified client IP, site tag, open sessions, 24h per-salted-HMAC usage, no-store)
 *   - GET /where          (edge site identity JSON)
 *   - GET /stats.json     (live box-level relay + speedtest counters)
 *   - GET /speedtest/ping (204 No Content latency probe)
 *   - GET /speedtest/down (?bytes=N up to 16 MiB pseudo-random payload)
 *   - POST /speedtest/up  (upload sink returning {"ok":true,"bytes":N})
 */
#include "holywisp/app.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "../server/internal.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WB_MAX_DOWN_BYTES      (16u * 1024u * 1024u)
#define WB_DEF_DOWN_BYTES      (1024u * 1024u)
#define WB_YOU_SLOTS           4096
#define WB_BYOD_SLOTS          2048
#define WB_M10_SLOTS           300u     // 10 min at 2s step
#define WB_M10_TAIL_SLOTS      30u      // last 60s in /live tail
#define WB_H24_SLOTS           288u     // 24 h at 5m step
#define WB_D7_SLOTS            168u     // 7 d at 1h step
#define WB_HOUR_BUCKETS        720u     // 30 d at 1h step
#define WB_HLL_DAYS            30u      // 30 d unique-client HyperLogLog
#define WB_HLL_REGS            128u     // p = 7 (128 registers per day)
#define WB_M10_STEP_MS         2000LL   // 2 seconds
#define WB_H24_STEP_MS         300000LL // 5 minutes
#define WB_D7_STEP_MS          3600000LL
#define WB_H24_ACCUM_TICKS     150u           // 150 x 2s = 5 min
#define WB_D7_ACCUM_BUCKETS    12u            // 12 x 5m = 1 hour
#define WB_HISTORY_EVERY       15u            // 15 x 2s = 30s
#define WB_SNAPSHOT_EVERY      30u            // 30 x 2s = 60s
#define WB_REDIS_STALE_MS      10000LL        // 10s staleness threshold for /live
#define WB_MAX_PLAUSIBLE_BPS   25000000000ULL // 25 Gbps ceiling filters counter-baseline spikes
#define WB_SNAP_MAGIC          0x57424832U
#define WB_SNAP_VERSION        2U
#define WB_DEFAULT_STATE_FILE  "/var/lib/holywisp/wispbaby-history.bin"
#define WB_FALLBACK_STATE_FILE "/var/cache/holywisp/wispbaby-history.bin"

// Order matches enum hw_wb_domain in src/server/internal.h ("other" MUST be last).
static const char *const WB_DOM_KEYS[HW_WBDOM_COUNT] = {
    "wispbaby", "abstract", "fracital", "stomp", "holyunb", "other",
};
static const char *const WB_DOM_LABELS[HW_WBDOM_COUNT] = {
    "wisp.baby", "Abstract", "Fracital", "STomp", "Holy Unblocker", "Other",
};

typedef struct wb_you_entry {
	uint8_t hash[16];
	int64_t hour;
	uint64_t bytes;
	uint64_t sessions;
	uint64_t open_sessions;
	int used;
} wb_you_entry;

typedef struct wb_byod_entry {
	uint64_t hash;
	int64_t day;
	int used;
} wb_byod_entry;

typedef struct wb_hour_bucket {
	int64_t hour;
	uint64_t bytes;
	uint64_t sessions;
	uint64_t speedtest_bytes;
	uint64_t dom_bytes[HW_WBDOM_COUNT];
} wb_hour_bucket;

typedef struct wb_hll_day {
	int64_t day;
	uint8_t regs[WB_HLL_REGS];
} wb_hll_day;

typedef struct wb_snapshot {
	uint32_t magic;
	uint32_t version;
	int64_t saved_ms;
	int64_t started_sec;
	uint64_t total_down_bytes;
	uint64_t total_up_bytes;
	uint64_t total_http_requests;
	uint64_t all_bytes;
	uint64_t all_sessions;
	uint64_t all_speedtest_bytes;
	uint64_t all_dom_bytes[HW_WBDOM_COUNT];
	uint64_t cur_down_bps;
	uint64_t cur_up_bps;
	uint64_t cur_dom_down_bps[HW_WBDOM_COUNT];
	uint64_t cur_dom_up_bps[HW_WBDOM_COUNT];
	uint64_t peak24h_bps;
	int64_t peak24h_at_ms;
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
	uint64_t h24_dom_accum_sum[HW_WBDOM_COUNT];
	uint64_t d7_dom_accum_sum[HW_WBDOM_COUNT];
	uint64_t m10_bps[WB_M10_SLOTS];
	uint64_t h24_bps[WB_H24_SLOTS];
	uint64_t d7_bps[WB_D7_SLOTS];
	uint64_t m10_dom_bps[HW_WBDOM_COUNT][WB_M10_SLOTS];
	uint64_t h24_dom_bps[HW_WBDOM_COUNT][WB_H24_SLOTS];
	uint64_t d7_dom_bps[HW_WBDOM_COUNT][WB_D7_SLOTS];
	wb_hour_bucket hours[WB_HOUR_BUCKETS];
	wb_hll_day hll[WB_HLL_DAYS];
} wb_snapshot;

typedef struct wb_state {
	char site[64];
	char salt[128];
	size_t salt_len;
	char state_file[512];
	int64_t started_sec;
	const hw_app_redis *redis;
	const hw_server *bound_server;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	_Atomic uint64_t http_requests;
	_Atomic uint64_t speedtest_down_bytes;
	_Atomic uint64_t speedtest_up_bytes;

	pthread_mutex_t you_mu;
	wb_you_entry you_table[WB_YOU_SLOTS];
	wb_hll_day hll[WB_HLL_DAYS];
	wb_byod_entry byod_table[WB_BYOD_SLOTS];

	// Protected by stats_mu: multi-resolution rings, rolling totals, and cached Redis blobs.
	pthread_mutex_t stats_mu;
	int has_baseline;
	int64_t last_tick_ms;
	uint64_t last_down_bytes;
	uint64_t last_up_bytes;
	uint64_t last_speedtest_bytes;
	uint64_t last_sessions_total;
	uint64_t last_dom_down_bytes[HW_WBDOM_COUNT];
	uint64_t last_dom_up_bytes[HW_WBDOM_COUNT];
	uint64_t cur_down_bps;
	uint64_t cur_up_bps;
	uint64_t cur_dom_down_bps[HW_WBDOM_COUNT];
	uint64_t cur_dom_up_bps[HW_WBDOM_COUNT];
	uint64_t cur_sessions_active;
	uint64_t cur_streams_active;
	uint64_t cur_dom_sessions_active[HW_WBDOM_COUNT];
	uint64_t peak24h_bps;
	int64_t peak24h_at_ms;

	uint64_t all_bytes;
	uint64_t all_sessions;
	uint64_t all_speedtest_bytes;
	uint64_t all_dom_bytes[HW_WBDOM_COUNT];
	wb_hour_bucket hours[WB_HOUR_BUCKETS];

	int64_t m10_t0_ms;
	uint32_t m10_head;
	uint32_t m10_count;
	uint64_t m10_bps[WB_M10_SLOTS];
	uint64_t m10_dom_bps[HW_WBDOM_COUNT][WB_M10_SLOTS];

	int64_t h24_t0_ms;
	uint32_t h24_head;
	uint32_t h24_count;
	uint64_t h24_bps[WB_H24_SLOTS];
	uint64_t h24_dom_bps[HW_WBDOM_COUNT][WB_H24_SLOTS];
	uint64_t h24_accum_sum;
	uint64_t h24_dom_accum_sum[HW_WBDOM_COUNT];
	uint32_t h24_accum_n;

	int64_t d7_t0_ms;
	uint32_t d7_head;
	uint32_t d7_count;
	uint64_t d7_bps[WB_D7_SLOTS];
	uint64_t d7_dom_bps[HW_WBDOM_COUNT][WB_D7_SLOTS];
	uint64_t d7_accum_sum;
	uint64_t d7_dom_accum_sum[HW_WBDOM_COUNT];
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

static pthread_mutex_t g_wb_mu = PTHREAD_MUTEX_INITIALIZER;
static wb_state *g_wb_active = NULL;
static const hw_server *g_wb_server = NULL;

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

static void wb_buf_append_n(wb_buf *b, const char *s, size_t n) {
	if (b->oom || !s || n == 0) return;
	if (wb_buf_reserve(b, n) != 0) return;
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

#define WB_BUF_LIT(b, lit) wb_buf_append_n((b), (lit), sizeof(lit) - 1u)

static void wb_buf_append_u64(wb_buf *b, uint64_t v) {
	if (b->oom) return;
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	do {
		*--p = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	wb_buf_append_n(b, p, (size_t)(tmp + sizeof(tmp) - p));
}

static void wb_buf_append_i64(wb_buf *b, int64_t v) {
	if (v < 0) {
		wb_buf_append_n(b, "-", 1);
		wb_buf_append_u64(b, (uint64_t)(-(v + 1)) + 1u);
	} else {
		wb_buf_append_u64(b, (uint64_t)v);
	}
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

static void wb_ring_push_all(uint64_t *site_buf, uint64_t (*dom_buf)[WB_M10_SLOTS], uint32_t cap, int64_t step_ms,
                             int64_t *t0_ms, uint32_t *head, uint32_t *count, int64_t sample_ms, uint64_t site_bps,
                             const uint64_t dom_bps[HW_WBDOM_COUNT], size_t dom_stride) {
	int64_t aligned_ms = (sample_ms / step_ms) * step_ms;
	uint64_t *dom_flat = (uint64_t *)dom_buf;
	if (*count == 0) {
		*t0_ms = aligned_ms;
		*head = 0;
		site_buf[0] = site_bps;
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			dom_flat[(size_t)d * dom_stride] = dom_bps[d];
		}
		*count = 1;
		return;
	}
	uint32_t idx = (*head + *count) % cap;
	site_buf[idx] = site_bps;
	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		dom_flat[(size_t)d * dom_stride + idx] = dom_bps[d];
	}
	if (*count < cap) {
		(*count)++;
	} else {
		*head = (*head + 1) % cap;
		*t0_ms += step_ms;
	}
}

static void wb_ring_gap_fill_all(uint64_t *site_buf, uint64_t *dom_flat, size_t dom_stride, uint32_t cap,
                                 int64_t step_ms, int64_t *t0_ms, uint32_t *head, uint32_t *count, int64_t elapsed_ms,
                                 int64_t now_ms) {
	if (*count == 0 || elapsed_ms < step_ms) return;
	int64_t missed = elapsed_ms / step_ms;
	if (missed >= (int64_t)cap) {
		*count = 0;
		*head = 0;
		*t0_ms = (now_ms / step_ms) * step_ms;
		return;
	}
	uint64_t zeros[HW_WBDOM_COUNT] = {0};
	for (int64_t i = 0; i < missed; i++) {
		wb_ring_push_all(site_buf, (uint64_t(*)[WB_M10_SLOTS])dom_flat, cap, step_ms, t0_ms, head, count, now_ms, 0,
		                 zeros, dom_stride);
	}
}

static void wb_record_sample_locked(wb_state *st, int64_t now_ms, uint64_t down_bps, uint64_t up_bps,
                                    const uint64_t dom_down_bps[HW_WBDOM_COUNT],
                                    const uint64_t dom_up_bps[HW_WBDOM_COUNT]) {
	st->cur_down_bps = down_bps;
	st->cur_up_bps = up_bps;
	uint64_t total_bps = down_bps + up_bps;
	uint64_t dom_total_bps[HW_WBDOM_COUNT];
	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		st->cur_dom_down_bps[d] = dom_down_bps[d];
		st->cur_dom_up_bps[d] = dom_up_bps[d];
		dom_total_bps[d] = dom_down_bps[d] + dom_up_bps[d];
	}

	if (total_bps >= st->peak24h_bps || (now_ms - st->peak24h_at_ms) > 86400000LL) {
		st->peak24h_bps = total_bps;
		st->peak24h_at_ms = now_ms;
	}

	wb_ring_push_all(st->m10_bps, st->m10_dom_bps, WB_M10_SLOTS, WB_M10_STEP_MS, &st->m10_t0_ms, &st->m10_head,
	                 &st->m10_count, now_ms, total_bps, dom_total_bps, WB_M10_SLOTS);

	st->h24_accum_sum += total_bps;
	for (int d = 0; d < HW_WBDOM_COUNT; d++) st->h24_dom_accum_sum[d] += dom_total_bps[d];
	st->h24_accum_n++;
	if (st->h24_accum_n >= WB_H24_ACCUM_TICKS) {
		uint64_t avg_5m = st->h24_accum_sum / st->h24_accum_n;
		uint64_t dom_avg_5m[HW_WBDOM_COUNT];
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			dom_avg_5m[d] = st->h24_dom_accum_sum[d] / st->h24_accum_n;
			st->h24_dom_accum_sum[d] = 0;
		}
		st->h24_accum_sum = 0;
		st->h24_accum_n = 0;
		wb_ring_push_all(st->h24_bps, (uint64_t(*)[WB_M10_SLOTS])st->h24_dom_bps, WB_H24_SLOTS, WB_H24_STEP_MS,
		                 &st->h24_t0_ms, &st->h24_head, &st->h24_count, now_ms, avg_5m, dom_avg_5m, WB_H24_SLOTS);

		st->d7_accum_sum += avg_5m;
		for (int d = 0; d < HW_WBDOM_COUNT; d++) st->d7_dom_accum_sum[d] += dom_avg_5m[d];
		st->d7_accum_n++;
		if (st->d7_accum_n >= WB_D7_ACCUM_BUCKETS) {
			uint64_t avg_1h = st->d7_accum_sum / st->d7_accum_n;
			uint64_t dom_avg_1h[HW_WBDOM_COUNT];
			for (int d = 0; d < HW_WBDOM_COUNT; d++) {
				dom_avg_1h[d] = st->d7_dom_accum_sum[d] / st->d7_accum_n;
				st->d7_dom_accum_sum[d] = 0;
			}
			st->d7_accum_sum = 0;
			st->d7_accum_n = 0;
			wb_ring_push_all(st->d7_bps, (uint64_t(*)[WB_M10_SLOTS])st->d7_dom_bps, WB_D7_SLOTS, WB_D7_STEP_MS,
			                 &st->d7_t0_ms, &st->d7_head, &st->d7_count, now_ms, avg_1h, dom_avg_1h, WB_D7_SLOTS);
		}
	}
}

typedef struct wb_raw_counters {
	uint64_t down_bytes;
	uint64_t up_bytes;
	uint64_t speedtest_bytes;
	uint64_t sessions_total;
	uint64_t sessions_active;
	uint64_t streams_active;
	uint64_t dom_down_bytes[HW_WBDOM_COUNT];
	uint64_t dom_up_bytes[HW_WBDOM_COUNT];
	uint64_t dom_sessions_active[HW_WBDOM_COUNT];
} wb_raw_counters;

static void wb_read_counters(const wb_state *st, wb_raw_counters *out) {
	memset(out, 0, sizeof(*out));
	uint64_t st_down = atomic_load_explicit(&st->speedtest_down_bytes, memory_order_relaxed);
	uint64_t st_up = atomic_load_explicit(&st->speedtest_up_bytes, memory_order_relaxed);
	out->speedtest_bytes = st_down + st_up;

	pthread_mutex_lock(&g_wb_mu);
	const hw_server *srv = st->bound_server;
	if (srv && srv->workers && srv->nworkers > 0) {
		uint64_t streams_opened = 0;
		uint64_t streams_closed = 0;
		for (int i = 0; i < srv->nworkers; i++) {
			const hw_worker *w = &srv->workers[i];
			out->down_bytes += atomic_load_explicit(&w->bytes_out, memory_order_relaxed);
			out->up_bytes += atomic_load_explicit(&w->bytes_in, memory_order_relaxed);
			streams_opened += atomic_load_explicit(&w->st.streams_opened, memory_order_relaxed);
			streams_closed += atomic_load_explicit(&w->st.streams_closed, memory_order_relaxed);
			for (int d = 0; d < HW_WBDOM_COUNT; d++) {
				out->dom_down_bytes[d] += atomic_load_explicit(&w->st.wb_dom_bytes_out[d], memory_order_relaxed);
				out->dom_up_bytes[d] += atomic_load_explicit(&w->st.wb_dom_bytes_in[d], memory_order_relaxed);
				uint64_t op = atomic_load_explicit(&w->st.wb_dom_sessions_opened[d], memory_order_relaxed);
				uint64_t cl = atomic_load_explicit(&w->st.wb_dom_sessions_closed[d], memory_order_relaxed);
				out->sessions_total += op;
				if (op > cl) out->dom_sessions_active[d] += (op - cl);
			}
		}
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			out->sessions_active += out->dom_sessions_active[d];
		}
		out->streams_active = streams_opened > streams_closed ? (streams_opened - streams_closed) : 0;
		pthread_mutex_unlock(&g_wb_mu);
		return;
	}
	pthread_mutex_unlock(&g_wb_mu);

	// Standalone unit-test fallback when no hw_server is bound.
	out->down_bytes = st_down;
	out->up_bytes = st_up;
	out->dom_down_bytes[HW_WBDOM_WISPBABY] = st_down;
	out->dom_up_bytes[HW_WBDOM_WISPBABY] = st_up;
	out->sessions_total = atomic_load_explicit(&st->http_requests, memory_order_relaxed);
}

static void wb_sample_tick(wb_state *st, int64_t dt_ms) {
	if (dt_ms < 250) dt_ms = WB_M10_STEP_MS;
	int64_t now_sec = wb_now_sec(st);
	int64_t now_ms = now_sec * 1000LL;
	int64_t now_hour = now_sec / 3600;

	wb_raw_counters cur;
	wb_read_counters(st, &cur);

	pthread_mutex_lock(&st->stats_mu);
	uint64_t dd = cur.down_bytes >= st->last_down_bytes ? (cur.down_bytes - st->last_down_bytes) : 0;
	uint64_t du = cur.up_bytes >= st->last_up_bytes ? (cur.up_bytes - st->last_up_bytes) : 0;
	uint64_t dst = cur.speedtest_bytes >= st->last_speedtest_bytes ? (cur.speedtest_bytes - st->last_speedtest_bytes)
	                                                               : 0;
	uint64_t dsess = cur.sessions_total >= st->last_sessions_total ? (cur.sessions_total - st->last_sessions_total) : 0;

	uint64_t down_bps = (dd * 8000ULL) / (uint64_t)dt_ms;
	uint64_t up_bps = (du * 8000ULL) / (uint64_t)dt_ms;
	if (down_bps > WB_MAX_PLAUSIBLE_BPS || up_bps > WB_MAX_PLAUSIBLE_BPS ||
	    (down_bps + up_bps) > WB_MAX_PLAUSIBLE_BPS) {
		st->last_tick_ms = now_ms;
		st->last_down_bytes = cur.down_bytes;
		st->last_up_bytes = cur.up_bytes;
		st->last_speedtest_bytes = cur.speedtest_bytes;
		st->last_sessions_total = cur.sessions_total;
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			st->last_dom_down_bytes[d] = cur.dom_down_bytes[d];
			st->last_dom_up_bytes[d] = cur.dom_up_bytes[d];
			st->cur_dom_sessions_active[d] = cur.dom_sessions_active[d];
		}
		st->cur_sessions_active = cur.sessions_active;
		st->cur_streams_active = cur.streams_active;
		pthread_mutex_unlock(&st->stats_mu);
		return;
	}
	uint64_t dom_down_bps[HW_WBDOM_COUNT];
	uint64_t dom_up_bps[HW_WBDOM_COUNT];
	uint64_t dom_delta[HW_WBDOM_COUNT];

	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		uint64_t ddd = cur.dom_down_bytes[d] >= st->last_dom_down_bytes[d]
		                   ? (cur.dom_down_bytes[d] - st->last_dom_down_bytes[d])
		                   : 0;
		uint64_t ddu = cur.dom_up_bytes[d] >= st->last_dom_up_bytes[d]
		                   ? (cur.dom_up_bytes[d] - st->last_dom_up_bytes[d])
		                   : 0;
		dom_down_bps[d] = (ddd * 8000ULL) / (uint64_t)dt_ms;
		dom_up_bps[d] = (ddu * 8000ULL) / (uint64_t)dt_ms;
		dom_delta[d] = ddd + ddu;
		st->last_dom_down_bytes[d] = cur.dom_down_bytes[d];
		st->last_dom_up_bytes[d] = cur.dom_up_bytes[d];
		st->cur_dom_sessions_active[d] = cur.dom_sessions_active[d];
	}

	st->last_tick_ms = now_ms;
	st->last_down_bytes = cur.down_bytes;
	st->last_up_bytes = cur.up_bytes;
	st->last_speedtest_bytes = cur.speedtest_bytes;
	st->last_sessions_total = cur.sessions_total;
	st->cur_sessions_active = cur.sessions_active;
	st->cur_streams_active = cur.streams_active;

	// Accumulate into rolling 30-day hourly bucket and all-time totals.
	uint32_t hidx = (uint32_t)((uint64_t)now_hour % WB_HOUR_BUCKETS);
	wb_hour_bucket *hb = &st->hours[hidx];
	if (hb->hour != now_hour) {
		memset(hb, 0, sizeof(*hb));
		hb->hour = now_hour;
	}
	hb->bytes += dd + du;
	hb->sessions += dsess;
	hb->speedtest_bytes += dst;
	st->all_bytes += dd + du;
	st->all_sessions += dsess;
	st->all_speedtest_bytes += dst;
	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		hb->dom_bytes[d] += dom_delta[d];
		st->all_dom_bytes[d] += dom_delta[d];
	}

	wb_record_sample_locked(st, now_ms, down_bps, up_bps, dom_down_bps, dom_up_bps);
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
	int rc = wb_redis_get_fallback(st->redis, "wispbaby:live", "wispstats:live", &blob, &blen);
	if (rc == 1 && blob && blen > 2 && blob[0] == '{') {
		int64_t now_ms = wb_now_sec(st) * 1000LL;
		pthread_mutex_lock(&st->stats_mu);
		char *old = st->last_redis_live;
		st->last_redis_live = blob;
		st->last_redis_live_len = blen;
		st->last_redis_live_ms = now_ms;
		pthread_mutex_unlock(&st->stats_mu);
		free(old);
		blob = NULL;
	} else if (rc == 0) {
		// wispbaby:live is absent/expired in Redis: clear both live and orphaned history caches
		// so live local rings are served instead of stale Redis history.
		pthread_mutex_lock(&st->stats_mu);
		char *old_live = st->last_redis_live;
		char *old_hist = st->last_redis_history;
		st->last_redis_live = NULL;
		st->last_redis_live_len = 0;
		st->last_redis_live_ms = 0;
		st->last_redis_history = NULL;
		st->last_redis_history_len = 0;
		pthread_mutex_unlock(&st->stats_mu);
		free(old_live);
		free(old_hist);
		free(blob);
		return;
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

static int wb_write_snapshot_file(const char *path, const wb_snapshot *snap) {
	char tmp_path[544];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) return -1;
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)snap;
	size_t left = sizeof(*snap);
	while (left > 0) {
		ssize_t nw = write(fd, p, left);
		if (nw < 0) {
			if (errno == EINTR) continue;
			close(fd);
			(void)remove(tmp_path);
			return -1;
		}
		p += (size_t)nw;
		left -= (size_t)nw;
	}
	if (close(fd) == 0 && rename(tmp_path, path) == 0) return 0;
	(void)remove(tmp_path);
	return -1;
}

static const char *wb_fallback_state_path(const wb_state *st) {
	const char *env_fb = getenv("WISPBABY_FALLBACK_STATE_FILE");
	if (env_fb && *env_fb) return env_fb;
	if (strcmp(st->state_file, WB_DEFAULT_STATE_FILE) == 0) return WB_FALLBACK_STATE_FILE;
	return NULL;
}

static int wb_read_valid_snapshot(const char *path, wb_snapshot *out) {
	if (!path || !*path) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	uint8_t *p = (uint8_t *)out;
	size_t got = 0;
	while (got < sizeof(*out)) {
		ssize_t nr = read(fd, p + got, sizeof(*out) - got);
		if (nr < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (nr == 0) break;
		got += (size_t)nr;
	}
	close(fd);
	if (got != sizeof(*out) || out->magic != WB_SNAP_MAGIC || out->version != WB_SNAP_VERSION ||
	    out->m10_count > WB_M10_SLOTS || out->m10_head >= WB_M10_SLOTS || out->h24_count > WB_H24_SLOTS ||
	    out->h24_head >= WB_H24_SLOTS || out->d7_count > WB_D7_SLOTS || out->d7_head >= WB_D7_SLOTS ||
	    out->h24_accum_n >= WB_H24_ACCUM_TICKS || out->d7_accum_n >= WB_D7_ACCUM_BUCKETS) {
		return -1;
	}
	return 0;
}

static void wb_snapshot_save(wb_state *st) {
	if (!st->state_file[0]) return;

	wb_snapshot *snap = calloc(1, sizeof(*snap));
	if (!snap) return;

	snap->magic = WB_SNAP_MAGIC;
	snap->version = WB_SNAP_VERSION;
	snap->saved_ms = wb_now_sec(st) * 1000LL;
	snap->started_sec = st->started_sec;
	snap->total_down_bytes = atomic_load_explicit(&st->speedtest_down_bytes, memory_order_relaxed);
	snap->total_up_bytes = atomic_load_explicit(&st->speedtest_up_bytes, memory_order_relaxed);
	snap->total_http_requests = atomic_load_explicit(&st->http_requests, memory_order_relaxed);

	pthread_mutex_lock(&st->stats_mu);
	snap->all_bytes = st->all_bytes;
	snap->all_sessions = st->all_sessions;
	snap->all_speedtest_bytes = st->all_speedtest_bytes;
	memcpy(snap->all_dom_bytes, st->all_dom_bytes, sizeof(snap->all_dom_bytes));
	snap->cur_down_bps = st->cur_down_bps;
	snap->cur_up_bps = st->cur_up_bps;
	memcpy(snap->cur_dom_down_bps, st->cur_dom_down_bps, sizeof(snap->cur_dom_down_bps));
	memcpy(snap->cur_dom_up_bps, st->cur_dom_up_bps, sizeof(snap->cur_dom_up_bps));
	snap->peak24h_bps = st->peak24h_bps;
	snap->peak24h_at_ms = st->peak24h_at_ms;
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
	memcpy(snap->h24_dom_accum_sum, st->h24_dom_accum_sum, sizeof(snap->h24_dom_accum_sum));
	memcpy(snap->d7_dom_accum_sum, st->d7_dom_accum_sum, sizeof(snap->d7_dom_accum_sum));
	memcpy(snap->m10_bps, st->m10_bps, sizeof(snap->m10_bps));
	memcpy(snap->h24_bps, st->h24_bps, sizeof(snap->h24_bps));
	memcpy(snap->d7_bps, st->d7_bps, sizeof(snap->d7_bps));
	memcpy(snap->m10_dom_bps, st->m10_dom_bps, sizeof(snap->m10_dom_bps));
	memcpy(snap->h24_dom_bps, st->h24_dom_bps, sizeof(snap->h24_dom_bps));
	memcpy(snap->d7_dom_bps, st->d7_dom_bps, sizeof(snap->d7_dom_bps));
	memcpy(snap->hours, st->hours, sizeof(snap->hours));
	pthread_mutex_unlock(&st->stats_mu);

	pthread_mutex_lock(&st->you_mu);
	memcpy(snap->hll, st->hll, sizeof(snap->hll));
	pthread_mutex_unlock(&st->you_mu);

	if (wb_write_snapshot_file(st->state_file, snap) != 0) {
		int saved_err = errno;
		const char *fb = wb_fallback_state_path(st);
		if ((saved_err == EACCES || saved_err == ENOENT || saved_err == EROFS) && fb) {
			if (wb_write_snapshot_file(fb, snap) == 0) {
				snprintf(st->state_file, sizeof(st->state_file), "%s", fb);
			}
		}
	}
	free(snap);
}

static void wb_snapshot_load(wb_state *st) {
	if (!st->state_file[0]) return;
	wb_snapshot *snap = calloc(1, sizeof(*snap));
	wb_snapshot *cand = calloc(1, sizeof(*cand));
	if (!snap || !cand) {
		free(snap);
		free(cand);
		return;
	}

	int have_best = (wb_read_valid_snapshot(st->state_file, snap) == 0);
	const char *fb = wb_fallback_state_path(st);
	if (fb && strcmp(fb, st->state_file) != 0 && wb_read_valid_snapshot(fb, cand) == 0) {
		if (!have_best || cand->saved_ms >= snap->saved_ms) {
			memcpy(snap, cand, sizeof(*snap));
			have_best = 1;
		}
	}
	free(cand);
	if (!have_best) {
		free(snap);
		return;
	}

	int64_t now_ms = wb_now_sec(st) * 1000LL;
	int64_t elapsed_ms = now_ms > snap->saved_ms ? (now_ms - snap->saved_ms) : 0;

	if (snap->started_sec > 0 && snap->started_sec <= wb_now_sec(st)) {
		st->started_sec = snap->started_sec;
	}
	atomic_store_explicit(&st->speedtest_down_bytes, snap->total_down_bytes, memory_order_relaxed);
	atomic_store_explicit(&st->speedtest_up_bytes, snap->total_up_bytes, memory_order_relaxed);
	atomic_store_explicit(&st->http_requests, snap->total_http_requests, memory_order_relaxed);

	pthread_mutex_lock(&st->you_mu);
	memcpy(st->hll, snap->hll, sizeof(st->hll));
	pthread_mutex_unlock(&st->you_mu);

	pthread_mutex_lock(&st->stats_mu);
	st->has_baseline = st->bound_server != NULL ? 0 : 1;
	st->last_tick_ms = now_ms;
	st->last_down_bytes = st->bound_server != NULL ? 0 : snap->total_down_bytes;
	st->last_up_bytes = st->bound_server != NULL ? 0 : snap->total_up_bytes;
	st->last_speedtest_bytes = st->bound_server != NULL ? 0 : (snap->total_down_bytes + snap->total_up_bytes);
	st->all_bytes = snap->all_bytes;
	st->all_sessions = snap->all_sessions;
	st->all_speedtest_bytes = snap->all_speedtest_bytes;
	memcpy(st->all_dom_bytes, snap->all_dom_bytes, sizeof(st->all_dom_bytes));
	memcpy(st->hours, snap->hours, sizeof(st->hours));

	st->cur_down_bps = elapsed_ms >= WB_M10_STEP_MS ? 0 : snap->cur_down_bps;
	st->cur_up_bps = elapsed_ms >= WB_M10_STEP_MS ? 0 : snap->cur_up_bps;
	if (elapsed_ms < WB_M10_STEP_MS) {
		memcpy(st->cur_dom_down_bps, snap->cur_dom_down_bps, sizeof(st->cur_dom_down_bps));
		memcpy(st->cur_dom_up_bps, snap->cur_dom_up_bps, sizeof(st->cur_dom_up_bps));
	}
	if (snap->peak24h_bps <= WB_MAX_PLAUSIBLE_BPS && (now_ms - snap->peak24h_at_ms) <= 86400000LL) {
		st->peak24h_bps = snap->peak24h_bps;
		st->peak24h_at_ms = snap->peak24h_at_ms;
	} else {
		st->peak24h_bps = 0;
		st->peak24h_at_ms = 0;
	}

	st->m10_t0_ms = snap->m10_t0_ms;
	st->m10_head = snap->m10_head;
	st->m10_count = snap->m10_count;
	memcpy(st->m10_bps, snap->m10_bps, sizeof(st->m10_bps));
	memcpy(st->m10_dom_bps, snap->m10_dom_bps, sizeof(st->m10_dom_bps));
	for (uint32_t i = 0; i < WB_M10_SLOTS; i++) {
		if (st->m10_bps[i] > WB_MAX_PLAUSIBLE_BPS) st->m10_bps[i] = 0;
	}

	st->h24_t0_ms = snap->h24_t0_ms;
	st->h24_head = snap->h24_head;
	st->h24_count = snap->h24_count;
	memcpy(st->h24_bps, snap->h24_bps, sizeof(st->h24_bps));
	memcpy(st->h24_dom_bps, snap->h24_dom_bps, sizeof(st->h24_dom_bps));
	for (uint32_t i = 0; i < WB_H24_SLOTS; i++) {
		if (st->h24_bps[i] > WB_MAX_PLAUSIBLE_BPS) st->h24_bps[i] = 0;
	}
	st->h24_accum_sum = snap->h24_accum_sum;
	st->h24_accum_n = snap->h24_accum_n;
	memcpy(st->h24_dom_accum_sum, snap->h24_dom_accum_sum, sizeof(st->h24_dom_accum_sum));

	st->d7_t0_ms = snap->d7_t0_ms;
	st->d7_head = snap->d7_head;
	st->d7_count = snap->d7_count;
	memcpy(st->d7_bps, snap->d7_bps, sizeof(st->d7_bps));
	memcpy(st->d7_dom_bps, snap->d7_dom_bps, sizeof(st->d7_dom_bps));
	for (uint32_t i = 0; i < WB_D7_SLOTS; i++) {
		if (st->d7_bps[i] > WB_MAX_PLAUSIBLE_BPS) st->d7_bps[i] = 0;
	}
	st->d7_accum_sum = snap->d7_accum_sum;
	st->d7_accum_n = snap->d7_accum_n;
	memcpy(st->d7_dom_accum_sum, snap->d7_dom_accum_sum, sizeof(st->d7_dom_accum_sum));

	if (elapsed_ms >= WB_M10_STEP_MS) {
		wb_ring_gap_fill_all(st->m10_bps, &st->m10_dom_bps[0][0], WB_M10_SLOTS, WB_M10_SLOTS, WB_M10_STEP_MS,
		                     &st->m10_t0_ms, &st->m10_head, &st->m10_count, elapsed_ms, now_ms);
	}
	if (elapsed_ms >= WB_H24_STEP_MS) {
		wb_ring_gap_fill_all(st->h24_bps, &st->h24_dom_bps[0][0], WB_H24_SLOTS, WB_H24_SLOTS, WB_H24_STEP_MS,
		                     &st->h24_t0_ms, &st->h24_head, &st->h24_count, elapsed_ms, now_ms);
		st->h24_accum_sum = 0;
		st->h24_accum_n = 0;
		memset(st->h24_dom_accum_sum, 0, sizeof(st->h24_dom_accum_sum));
	}
	if (elapsed_ms >= WB_D7_STEP_MS) {
		wb_ring_gap_fill_all(st->d7_bps, &st->d7_dom_bps[0][0], WB_D7_SLOTS, WB_D7_SLOTS, WB_D7_STEP_MS, &st->d7_t0_ms,
		                     &st->d7_head, &st->d7_count, elapsed_ms, now_ms);
		st->d7_accum_sum = 0;
		st->d7_accum_n = 0;
		memset(st->d7_dom_accum_sum, 0, sizeof(st->d7_dom_accum_sum));
	}
	pthread_mutex_unlock(&st->stats_mu);
	free(snap);
}

static void *wb_sampler_main(void *arg) {
	wb_state *st = arg;
	void *stack = hw_sys_thread_begin("hw-wispbaby");

	// Warm the Redis cache immediately on startup without blocking wb_init or workers.
	if (!atomic_load_explicit(&st->stop, memory_order_relaxed) && st->redis) {
		wb_refresh_redis(st, 1);
	}

	int64_t prev_mono_ms = wb_mono_ms();
	int64_t next_tick_mono_ms = prev_mono_ms + WB_M10_STEP_MS;
	uint32_t ticks = 0;

	for (;;) {
		pthread_mutex_lock(&st->stop_mu);
		while (!atomic_load_explicit(&st->stop, memory_order_relaxed)) {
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
		int stopping = atomic_load_explicit(&st->stop, memory_order_relaxed);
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

		if (!atomic_load_explicit(&st->stop, memory_order_relaxed) && st->redis) {
			wb_refresh_redis(st, (ticks % WB_HISTORY_EVERY) == 0);
		}
		if (!atomic_load_explicit(&st->stop, memory_order_relaxed) && (ticks % WB_SNAPSHOT_EVERY) == 0) {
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

static uint8_t wb_hll_rho(uint64_t w) {
	uint64_t masked = w & ((1ULL << 57) - 1ULL);
	if (masked == 0) return 58;
	return (uint8_t)(__builtin_clzll(masked << 7) + 1);
}

static double wb_ln(double x) {
	// Range-reduce x into [0.75, 1.5] by powers of 2, then 5-term atanh series (no -lm needed).
	int k = 0;
	while (x > 1.5) {
		x *= 0.5;
		k++;
	}
	while (x < 0.75) {
		x *= 2.0;
		k--;
	}
	double t = (x - 1.0) / (x + 1.0);
	double t2 = t * t;
	double sum = t;
	double term = t;
	for (int n = 3; n <= 11; n += 2) {
		term *= t2;
		sum += term / (double)n;
	}
	return 2.0 * sum + (double)k * 0.693147180559945309417;
}

static uint64_t wb_hll_estimate(const uint8_t regs[WB_HLL_REGS]) {
	double z = 0.0;
	uint32_t zeros = 0;
	for (uint32_t i = 0; i < WB_HLL_REGS; i++) {
		if (regs[i] == 0) zeros++;
		z += 1.0 / (double)(1ULL << regs[i]);
	}
	if (zeros == WB_HLL_REGS) return 0;
	// Standard HyperLogLog alpha for m = 128 is 0.709.
	double m = (double)WB_HLL_REGS;
	double est = 0.709 * m * m / z;
	if (est <= 2.5 * m && zeros > 0) {
		est = m * wb_ln(m / (double)zeros);
	}
	if (est < 0.0) return 0;
	return (uint64_t)(est + 0.5);
}

static void wb_you_record(wb_state *st, const char *ip, uint64_t bytes, uint64_t sessions) {
	if (!ip || !ip[0]) return;
	uint8_t h[16];
	wb_client_hash(st, ip, h);
	int64_t now_s = wb_now_sec(st);
	int64_t hr = now_s / 3600;
	int64_t day = now_s / 86400;
	uint32_t idx = ((uint32_t)h[0] | ((uint32_t)h[1] << 8)) & (WB_YOU_SLOTS - 1);

	uint64_t h64 = 0;
	memcpy(&h64, h, sizeof(h64));
	uint32_t reg_idx = (uint32_t)(h64 & (WB_HLL_REGS - 1));
	uint8_t rho = wb_hll_rho(h64 >> 7);

	pthread_mutex_lock(&st->you_mu);
	wb_you_entry *e = &st->you_table[idx];
	if (!e->used || memcmp(e->hash, h, 16) != 0 || hr - e->hour >= 24) {
		memcpy(e->hash, h, 16);
		e->hour = hr;
		e->bytes = bytes;
		e->sessions = sessions;
		e->open_sessions = sessions;
		e->used = 1;
	} else {
		e->bytes += bytes;
		e->sessions += sessions;
		e->open_sessions += sessions;
	}

	uint32_t dslot = (uint32_t)((uint64_t)day % WB_HLL_DAYS);
	wb_hll_day *hd = &st->hll[dslot];
	if (hd->day != day) {
		memset(hd->regs, 0, sizeof(hd->regs));
		hd->day = day;
	}
	if (rho > hd->regs[reg_idx]) hd->regs[reg_idx] = rho;
	pthread_mutex_unlock(&st->you_mu);
}

static void wb_you_close(wb_state *st, const char *ip) {
	if (!ip || !ip[0]) return;
	uint8_t h[16];
	wb_client_hash(st, ip, h);
	uint32_t idx = ((uint32_t)h[0] | ((uint32_t)h[1] << 8)) & (WB_YOU_SLOTS - 1);
	pthread_mutex_lock(&st->you_mu);
	wb_you_entry *e = &st->you_table[idx];
	if (e->used && memcmp(e->hash, h, 16) == 0 && e->open_sessions > 0) {
		e->open_sessions--;
	}
	pthread_mutex_unlock(&st->you_mu);
}

static void wb_you_read(wb_state *st, const char *ip, uint64_t *bytes_out, uint64_t *sessions_out, uint64_t *open_out) {
	*bytes_out = 0;
	*sessions_out = 0;
	*open_out = 0;
	if (!ip || !ip[0]) return;
	uint8_t h[16];
	wb_client_hash(st, ip, h);
	int64_t hr = wb_now_sec(st) / 3600;
	uint32_t idx = ((uint32_t)h[0] | ((uint32_t)h[1] << 8)) & (WB_YOU_SLOTS - 1);
	pthread_mutex_lock(&st->you_mu);
	const wb_you_entry *e = &st->you_table[idx];
	if (e->used && memcmp(e->hash, h, 16) == 0 && hr - e->hour < 24) {
		*bytes_out = e->bytes;
		*sessions_out = e->sessions;
		*open_out = e->open_sessions;
	}
	pthread_mutex_unlock(&st->you_mu);
}

static void wb_hll_stats(wb_state *st, uint64_t *today_out, uint64_t *d30_out, uint64_t *ipdays30_out,
                         uint64_t *byod_out) {
	int64_t now_day = wb_now_sec(st) / 86400;
	uint8_t merged[WB_HLL_REGS];
	memset(merged, 0, sizeof(merged));
	uint64_t today = 0;
	uint64_t ipdays = 0;
	uint64_t byod = 0;

	pthread_mutex_lock(&st->you_mu);
	for (uint32_t i = 0; i < WB_HLL_DAYS; i++) {
		const wb_hll_day *hd = &st->hll[i];
		if (hd->day <= 0 || now_day - hd->day < 0 || now_day - hd->day >= (int64_t)WB_HLL_DAYS) continue;
		uint64_t est = wb_hll_estimate(hd->regs);
		if (hd->day == now_day) today = est;
		ipdays += est;
		for (uint32_t r = 0; r < WB_HLL_REGS; r++) {
			if (hd->regs[r] > merged[r]) merged[r] = hd->regs[r];
		}
	}
	for (uint32_t i = 0; i < WB_BYOD_SLOTS; i++) {
		if (st->byod_table[i].used && now_day - st->byod_table[i].day < 30) {
			byod++;
		}
	}
	pthread_mutex_unlock(&st->you_mu);

	*today_out = today;
	*d30_out = wb_hll_estimate(merged);
	*ipdays30_out = ipdays;
	*byod_out = byod;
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
                                     const uint64_t *site_vals, const uint64_t *dom_flat, size_t dom_stride,
                                     uint32_t count, int64_t now_ms) {
	int64_t block_t0 = count > 0 ? t0_ms : (now_ms / step_ms) * step_ms;
	WB_BUF_LIT(b, "{\"step\":");
	wb_buf_append_i64(b, step_ms);
	WB_BUF_LIT(b, ",\"t0\":");
	wb_buf_append_i64(b, block_t0);
	WB_BUF_LIT(b, ",\"sites\":{\"");
	wb_buf_append_n(b, site_esc, strlen(site_esc));
	WB_BUF_LIT(b, "\":[");
	// Reserve rough upper bound up front to avoid realloc churn while emitting rings.
	(void)wb_buf_reserve(b, (size_t)count * (HW_WBDOM_COUNT + 1u) * 8u + 256u);
	for (uint32_t i = 0; i < count; i++) {
		if (i) wb_buf_append_n(b, ",", 1);
		wb_buf_append_u64(b, site_vals[i]);
	}
	WB_BUF_LIT(b, "]},\"domains\":{");
	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		if (d) wb_buf_append_n(b, ",", 1);
		WB_BUF_LIT(b, "\"");
		wb_buf_append_n(b, WB_DOM_KEYS[d], strlen(WB_DOM_KEYS[d]));
		WB_BUF_LIT(b, "\":[");
		const uint64_t *dv = dom_flat + (size_t)d * dom_stride;
		for (uint32_t i = 0; i < count; i++) {
			if (i) wb_buf_append_n(b, ",", 1);
			wb_buf_append_u64(b, dv[i]);
		}
		WB_BUF_LIT(b, "]");
	}
	WB_BUF_LIT(b, "}}");
}

static void wb_append_partial_to_copy(uint64_t *site_copy, uint64_t *dom_flat, size_t dom_stride, uint32_t cap,
                                      int64_t step_ms, int64_t *t0_ms, uint32_t *count, uint64_t partial_site,
                                      const uint64_t partial_dom[HW_WBDOM_COUNT], int64_t now_ms) {
	if (*count == 0) *t0_ms = (now_ms / step_ms) * step_ms;
	if (*count >= cap) {
		memmove(site_copy, site_copy + 1, (cap - 1) * sizeof(uint64_t));
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			uint64_t *dv = dom_flat + (size_t)d * dom_stride;
			memmove(dv, dv + 1, (cap - 1) * sizeof(uint64_t));
		}
		*t0_ms += step_ms;
		*count = cap - 1;
	}
	site_copy[*count] = partial_site;
	for (int d = 0; d < HW_WBDOM_COUNT; d++) {
		(dom_flat + (size_t)d * dom_stride)[*count] = partial_dom[d];
	}
	(*count)++;
}

// ---------------------------------------------------------------------------------- Server hooks

void hw_wispbaby_bind_server(const hw_server *s) {
	pthread_mutex_lock(&g_wb_mu);
	g_wb_server = s;
	if (g_wb_active) g_wb_active->bound_server = s;
	pthread_mutex_unlock(&g_wb_mu);
}

void hw_wispbaby_unbind_server(const hw_server *s) {
	pthread_mutex_lock(&g_wb_mu);
	if (g_wb_server == s) g_wb_server = NULL;
	if (g_wb_active && g_wb_active->bound_server == s) g_wb_active->bound_server = NULL;
	pthread_mutex_unlock(&g_wb_mu);
}

void hw_wispbaby_record_client(const char *ip, uint64_t bytes, uint64_t sessions) {
	pthread_mutex_lock(&g_wb_mu);
	wb_state *st = g_wb_active;
	if (st) wb_you_record(st, ip, bytes, sessions);
	pthread_mutex_unlock(&g_wb_mu);
}

void hw_wispbaby_record_client_close(const char *ip) {
	pthread_mutex_lock(&g_wb_mu);
	wb_state *st = g_wb_active;
	if (st) wb_you_close(st, ip);
	pthread_mutex_unlock(&g_wb_mu);
}

void hw_wispbaby_record_byod_host(const char *host, size_t len) {
	if (!host || len == 0) return;
	// FNV-1a 64-bit hash over normalized lowercase hostname.
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)host[i];
		h *= 1099511628211ULL;
	}
	if (h == 0) h = 1;

	pthread_mutex_lock(&g_wb_mu);
	wb_state *st = g_wb_active;
	if (st) {
		int64_t day = wb_now_sec(st) / 86400;
		uint32_t start = (uint32_t)(h & (WB_BYOD_SLOTS - 1));
		pthread_mutex_lock(&st->you_mu);
		for (uint32_t probe = 0; probe < 16; probe++) {
			wb_byod_entry *e = &st->byod_table[(start + probe) & (WB_BYOD_SLOTS - 1)];
			if (!e->used || (day - e->day) >= 30) {
				e->hash = h;
				e->day = day;
				e->used = 1;
				break;
			}
			if (e->hash == h) {
				e->day = day;
				break;
			}
		}
		pthread_mutex_unlock(&st->you_mu);
	}
	pthread_mutex_unlock(&g_wb_mu);
}

void hw_wispbaby_sample_now(int64_t dt_ms) {
	pthread_mutex_lock(&g_wb_mu);
	wb_state *st = g_wb_active;
	if (st) {
		pthread_mutex_unlock(&g_wb_mu);
		wb_sample_tick(st, dt_ms);
		return;
	}
	pthread_mutex_unlock(&g_wb_mu);
}

// ---------------------------------------------------------------------------------- Module callbacks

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
		if (hw_sys_random(rnd, sizeof(rnd)) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "CSPRNG failed");
			free(st);
			return NULL;
		}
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

	pthread_mutex_lock(&g_wb_mu);
	st->bound_server = g_wb_server;
	g_wb_active = st;
	pthread_mutex_unlock(&g_wb_mu);

	if (pthread_create(&st->sampler_thread, NULL, wb_sampler_main, st) == 0) {
		st->sampler_started = 1;
	}
	return st;
}

static int wb_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	wb_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/live") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: public, max-age=1");
		int64_t now_sec = wb_now_sec(st);
		int64_t now_ms = now_sec * 1000LL;
		int64_t now_hour = now_sec / 3600;

		// Serve directly from in-memory Redis cache (single alloc, refreshed on background thread).
		char *redis_out = NULL;
		pthread_mutex_lock(&st->stats_mu);
		if (st->last_redis_live && st->last_redis_live_len > 2 && st->last_redis_live[0] == '{') {
			int stale = (now_ms - st->last_redis_live_ms) > WB_REDIS_STALE_MS;
			char prefix[128];
			int plen = snprintf(prefix, sizeof(prefix), "{\"served\":%lld,\"stale\":%s,", (long long)now_ms,
			                    stale ? "true" : "false");
			if (plen > 0) {
				size_t body_tail = st->last_redis_live_len - 1;
				size_t total = (size_t)plen + body_tail;
				redis_out = malloc(total + 1);
				if (redis_out) {
					memcpy(redis_out, prefix, (size_t)plen);
					memcpy(redis_out + plen, st->last_redis_live + 1, body_tail);
					redis_out[total] = '\0';
				}
			}
		}
		pthread_mutex_unlock(&st->stats_mu);

		if (redis_out) {
			hw_app_http_resp_set_json(resp, 200, redis_out);
			free(redis_out);
			return 1;
		}

		char site_esc[128], city_esc[128], cc_esc[32];
		const char *city_env = getenv("WISPBABY_CITY");
		const char *cc_env = getenv("WISPBABY_COUNTRY");
		json_escape(st->site, site_esc, sizeof(site_esc));
		json_escape((city_env && *city_env) ? city_env : "Ashburn", city_esc, sizeof(city_esc));
		json_escape((cc_env && *cc_env) ? cc_env : "US", cc_esc, sizeof(cc_esc));

		uint64_t st_total = atomic_load_explicit(&st->speedtest_down_bytes, memory_order_relaxed) +
		                    atomic_load_explicit(&st->speedtest_up_bytes, memory_order_relaxed);

		uint64_t down_bps, up_bps, sessions_active, streams_active;
		uint64_t dom_down_bps[HW_WBDOM_COUNT], dom_up_bps[HW_WBDOM_COUNT], dom_sess_active[HW_WBDOM_COUNT];
		uint64_t peak24h_bps;
		int64_t peak24h_at_ms;
		uint64_t h5_b = 0, h5_s = 0, h5_st = 0;
		uint64_t d7_b = 0, d7_s = 0, d7_st = 0;
		uint64_t d30_b = 0, d30_s = 0, d30_st = 0;
		uint64_t all_b, all_s, all_st;
		uint64_t dom_h5[HW_WBDOM_COUNT] = {0};
		uint64_t dom_d30[HW_WBDOM_COUNT] = {0};
		uint64_t dom_all[HW_WBDOM_COUNT];

		int64_t tail_t0_ms;
		uint32_t tail_n = 0;
		uint64_t tail_site[WB_M10_TAIL_SLOTS];
		uint64_t tail_dom[HW_WBDOM_COUNT][WB_M10_TAIL_SLOTS];

		pthread_mutex_lock(&st->stats_mu);
		down_bps = st->cur_down_bps;
		up_bps = st->cur_up_bps;
		sessions_active = st->cur_sessions_active;
		streams_active = st->cur_streams_active;
		memcpy(dom_down_bps, st->cur_dom_down_bps, sizeof(dom_down_bps));
		memcpy(dom_up_bps, st->cur_dom_up_bps, sizeof(dom_up_bps));
		memcpy(dom_sess_active, st->cur_dom_sessions_active, sizeof(dom_sess_active));
		peak24h_bps = st->peak24h_bps;
		peak24h_at_ms = st->peak24h_at_ms;
		all_b = st->all_bytes;
		all_s = st->all_sessions;
		all_st = st->all_speedtest_bytes > st_total ? st->all_speedtest_bytes : st_total;
		memcpy(dom_all, st->all_dom_bytes, sizeof(dom_all));

		for (uint32_t i = 0; i < WB_HOUR_BUCKETS; i++) {
			const wb_hour_bucket *hb = &st->hours[i];
			if (hb->hour <= 0) continue;
			int64_t age = now_hour - hb->hour;
			if (age < 0 || age >= (int64_t)WB_HOUR_BUCKETS) continue;
			d30_b += hb->bytes;
			d30_s += hb->sessions;
			d30_st += hb->speedtest_bytes;
			for (int d = 0; d < HW_WBDOM_COUNT; d++) dom_d30[d] += hb->dom_bytes[d];
			if (age < 168) {
				d7_b += hb->bytes;
				d7_s += hb->sessions;
				d7_st += hb->speedtest_bytes;
			}
			if (age < 5) {
				h5_b += hb->bytes;
				h5_s += hb->sessions;
				h5_st += hb->speedtest_bytes;
				for (int d = 0; d < HW_WBDOM_COUNT; d++) dom_h5[d] += hb->dom_bytes[d];
			}
		}

		// Extract last WB_M10_TAIL_SLOTS (30) samples from m10 ring for /live tail.
		if (st->m10_count > 0) {
			uint32_t skip = st->m10_count > WB_M10_TAIL_SLOTS ? (st->m10_count - WB_M10_TAIL_SLOTS) : 0;
			tail_n = st->m10_count - skip;
			tail_t0_ms = st->m10_t0_ms + (int64_t)skip * WB_M10_STEP_MS;
			uint32_t start_head = (st->m10_head + skip) % WB_M10_SLOTS;
			wb_copy_ring(st->m10_bps, WB_M10_SLOTS, start_head, tail_n, tail_site);
			for (int d = 0; d < HW_WBDOM_COUNT; d++) {
				wb_copy_ring(st->m10_dom_bps[d], WB_M10_SLOTS, start_head, tail_n, tail_dom[d]);
			}
		} else {
			tail_t0_ms = (now_ms / WB_M10_STEP_MS) * WB_M10_STEP_MS;
			tail_n = 0;
		}
		pthread_mutex_unlock(&st->stats_mu);

		uint64_t clients_today = 0, clients_d30 = 0, clients_ipdays30 = 0, byod_domains = 0;
		wb_hll_stats(st, &clients_today, &clients_d30, &clients_ipdays30, &byod_domains);

		wb_buf b;
		wb_buf_init(&b, 4096);
		wb_buf_appendf(&b,
		               "{\"v\":1,\"ts\":%lld,\"served\":%lld,\"stale\":false,"
		               "\"now\":{\"downBps\":%llu,\"upBps\":%llu,\"sessionsActive\":%llu,\"streamsActive\":%llu},"
		               "\"peak24h\":{\"bps\":%llu,\"at\":%lld},"
		               "\"totals\":{"
		               "\"h5\":{\"bytes\":%llu,\"sessions\":%llu},"
		               "\"d7\":{\"bytes\":%llu,\"sessions\":%llu},"
		               "\"d30\":{\"bytes\":%llu,\"sessions\":%llu},"
		               "\"all\":{\"bytes\":%llu,\"sessions\":%llu,\"since\":%lld}},"
		               "\"speedtest\":{\"h5\":%llu,\"d7\":%llu,\"d30\":%llu,\"all\":%llu},"
		               "\"speedtestBytes\":%llu,"
		               "\"clients\":{\"today\":%llu,\"d30\":%llu,\"ipDays30\":%llu},"
		               "\"byodDomains\":%llu,"
		               "\"sites\":[{\"site\":\"%s\",\"city\":\"%s\",\"country\":\"%s\",\"up\":true,"
		               "\"downBps\":%llu,\"upBps\":%llu,\"sessionsActive\":%llu,\"streamsActive\":%llu}],"
		               "\"domains\":[",
		               (long long)now_ms, (long long)now_ms, (unsigned long long)down_bps, (unsigned long long)up_bps,
		               (unsigned long long)sessions_active, (unsigned long long)streams_active,
		               (unsigned long long)peak24h_bps, (long long)peak24h_at_ms, (unsigned long long)h5_b,
		               (unsigned long long)h5_s, (unsigned long long)d7_b, (unsigned long long)d7_s,
		               (unsigned long long)d30_b, (unsigned long long)d30_s, (unsigned long long)all_b,
		               (unsigned long long)all_s, (long long)(st->started_sec * 1000LL), (unsigned long long)h5_st,
		               (unsigned long long)d7_st, (unsigned long long)d30_st, (unsigned long long)all_st,
		               (unsigned long long)st_total, (unsigned long long)clients_today, (unsigned long long)clients_d30,
		               (unsigned long long)clients_ipdays30, (unsigned long long)byod_domains, site_esc, city_esc,
		               cc_esc, (unsigned long long)down_bps, (unsigned long long)up_bps,
		               (unsigned long long)sessions_active, (unsigned long long)streams_active);
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			wb_buf_appendf(
			    &b, "%s{\"key\":\"%s\",\"label\":\"%s\",\"downBps\":%llu,\"upBps\":%llu,\"sessionsActive\":%llu}",
			    d ? "," : "", WB_DOM_KEYS[d], WB_DOM_LABELS[d], (unsigned long long)dom_down_bps[d],
			    (unsigned long long)dom_up_bps[d], (unsigned long long)dom_sess_active[d]);
		}
		wb_buf_appendf(&b, "],\"domainTotals\":{");
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			wb_buf_appendf(&b, "%s\"%s\":{\"h5\":{\"bytes\":%llu},\"d30\":{\"bytes\":%llu},\"all\":{\"bytes\":%llu}}",
			               d ? "," : "", WB_DOM_KEYS[d], (unsigned long long)dom_h5[d], (unsigned long long)dom_d30[d],
			               (unsigned long long)dom_all[d]);
		}
		wb_buf_appendf(&b, "},\"tail\":");
		wb_buf_append_ring_block(&b, site_esc, WB_M10_STEP_MS, tail_t0_ms, tail_site, &tail_dom[0][0],
		                         WB_M10_TAIL_SLOTS, tail_n, now_ms);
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
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: public, max-age=30");

		// Serve directly from in-memory Redis cache when available.
		pthread_mutex_lock(&st->stats_mu);
		if (st->last_redis_history && st->last_redis_history_len > 1) {
			resp->status = 200;
			static const char ct[] = "application/json; charset=utf-8";
			memcpy(resp->content_type, ct, sizeof(ct));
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
		uint64_t m10_dom_copy[HW_WBDOM_COUNT][WB_M10_SLOTS];
		uint64_t h24_dom_copy[HW_WBDOM_COUNT][WB_H24_SLOTS];
		uint64_t d7_dom_copy[HW_WBDOM_COUNT][WB_D7_SLOTS];
		wb_copy_ring(st->m10_bps, WB_M10_SLOTS, st->m10_head, m10_n, m10_copy);
		wb_copy_ring(st->h24_bps, WB_H24_SLOTS, st->h24_head, h24_n, h24_copy);
		wb_copy_ring(st->d7_bps, WB_D7_SLOTS, st->d7_head, d7_n, d7_copy);
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			wb_copy_ring(st->m10_dom_bps[d], WB_M10_SLOTS, st->m10_head, m10_n, m10_dom_copy[d]);
			wb_copy_ring(st->h24_dom_bps[d], WB_H24_SLOTS, st->h24_head, h24_n, h24_dom_copy[d]);
			wb_copy_ring(st->d7_dom_bps[d], WB_D7_SLOTS, st->d7_head, d7_n, d7_dom_copy[d]);
		}
		uint64_t h24_accum_sum = st->h24_accum_sum;
		uint32_t h24_accum_n = st->h24_accum_n;
		uint64_t h24_dom_accum[HW_WBDOM_COUNT];
		memcpy(h24_dom_accum, st->h24_dom_accum_sum, sizeof(h24_dom_accum));
		uint64_t d7_accum_sum = st->d7_accum_sum;
		uint32_t d7_accum_n = st->d7_accum_n;
		uint64_t d7_dom_accum[HW_WBDOM_COUNT];
		memcpy(d7_dom_accum, st->d7_dom_accum_sum, sizeof(d7_dom_accum));
		pthread_mutex_unlock(&st->stats_mu);

		int64_t now_ms = wb_now_sec(st) * 1000LL;
		if (h24_accum_n > 0) {
			uint64_t h24_part_site = h24_accum_sum / h24_accum_n;
			uint64_t h24_part_dom[HW_WBDOM_COUNT];
			for (int d = 0; d < HW_WBDOM_COUNT; d++) h24_part_dom[d] = h24_dom_accum[d] / h24_accum_n;
			wb_append_partial_to_copy(h24_copy, &h24_dom_copy[0][0], WB_H24_SLOTS, WB_H24_SLOTS, WB_H24_STEP_MS,
			                          &h24_t0, &h24_n, h24_part_site, h24_part_dom, now_ms);
		}
		if (d7_accum_n > 0 || h24_accum_n > 0) {
			uint64_t cur_5m_site = h24_accum_n > 0 ? (h24_accum_sum / h24_accum_n) : 0;
			uint64_t d7_part_site = 0;
			uint64_t d7_part_dom[HW_WBDOM_COUNT];
			if (d7_accum_n > 0) {
				uint32_t denom = d7_accum_n + (h24_accum_n > 0 ? 1u : 0u);
				d7_part_site = (d7_accum_sum + cur_5m_site) / denom;
				for (int d = 0; d < HW_WBDOM_COUNT; d++) {
					uint64_t cur_5m_dom = h24_accum_n > 0 ? (h24_dom_accum[d] / h24_accum_n) : 0;
					d7_part_dom[d] = (d7_dom_accum[d] + cur_5m_dom) / denom;
				}
			} else {
				d7_part_site = cur_5m_site;
				for (int d = 0; d < HW_WBDOM_COUNT; d++) {
					d7_part_dom[d] = h24_dom_accum[d] / h24_accum_n;
				}
			}
			wb_append_partial_to_copy(d7_copy, &d7_dom_copy[0][0], WB_D7_SLOTS, WB_D7_SLOTS, WB_D7_STEP_MS, &d7_t0,
			                          &d7_n, d7_part_site, d7_part_dom, now_ms);
		}
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));

		wb_buf b;
		wb_buf_init(&b, 8192);
		wb_buf_appendf(&b, "{\"v\":1,\"ts\":%lld,\"m10\":", (long long)now_ms);
		wb_buf_append_ring_block(&b, site_esc, WB_M10_STEP_MS, m10_t0, m10_copy, &m10_dom_copy[0][0], WB_M10_SLOTS,
		                         m10_n, now_ms);
		wb_buf_appendf(&b, ",\"h24\":");
		wb_buf_append_ring_block(&b, site_esc, WB_H24_STEP_MS, h24_t0, h24_copy, &h24_dom_copy[0][0], WB_H24_SLOTS,
		                         h24_n, now_ms);
		wb_buf_appendf(&b, ",\"d7\":");
		wb_buf_append_ring_block(&b, site_esc, WB_D7_STEP_MS, d7_t0, d7_copy, &d7_dom_copy[0][0], WB_D7_SLOTS, d7_n,
		                         now_ms);
		wb_buf_appendf(&b, ",\"domainLabels\":[");
		for (int d = 0; d < HW_WBDOM_COUNT; d++) {
			wb_buf_appendf(&b, "%s{\"key\":\"%s\",\"label\":\"%s\"}", d ? "," : "", WB_DOM_KEYS[d], WB_DOM_LABELS[d]);
		}
		wb_buf_appendf(&b, "]}\n");
		if (!b.oom && b.data) {
			hw_app_http_resp_set_json(resp, 200, b.data);
		} else {
			hw_app_http_resp_set_json(resp, 503, "{\"v\":1}\n");
		}
		wb_buf_free(&b);
		return 1;
	}

	if (strcmp(req->path, "/you") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		const char *ip = req->client_ip ? req->client_ip : "";
		uint64_t bytes = 0, sessions = 0, open_sessions = 0;
		wb_you_read(st, ip, &bytes, &sessions, &open_sessions);
		char ip_esc[128], site_esc[128];
		json_escape(ip, ip_esc, sizeof(ip_esc));
		json_escape(st->site, site_esc, sizeof(site_esc));
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"v\":1,\"ip\":\"%s\",\"city\":null,\"country\":null,\"site\":\"%s\","
		         "\"rttMs\":null,\"openSessions\":%llu,\"day\":{\"bytes\":%llu,\"sessions\":%llu}}\n",
		         ip_esc, site_esc, (unsigned long long)open_sessions, (unsigned long long)bytes,
		         (unsigned long long)sessions);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/where") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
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
		         "\"country\":\"%s\",\"speedPort\":80,\"engine\":\"holywisp-c11\"}\n",
		         site_esc, host_esc, addr_esc, city_esc, cc_esc);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/stats.json") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		char site_esc[128];
		json_escape(st->site, site_esc, sizeof(site_esc));
		int64_t up = wb_now_sec(st) - st->started_sec;
		if (up < 0) up = 0;
		wb_raw_counters cur;
		wb_read_counters(st, &cur);
		char json[640];
		snprintf(json, sizeof(json),
		         "{\"v\":1,\"site\":\"%s\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
		         "\"httpRequests\":%llu,\"speedtestBytesDown\":%llu,\"speedtestBytesUp\":%llu,"
		         "\"relayBytesDown\":%llu,\"relayBytesUp\":%llu,\"sessionsActive\":%llu,\"streamsActive\":%llu}\n",
		         site_esc, (long long)up,
		         (unsigned long long)atomic_load_explicit(&st->http_requests, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->speedtest_down_bytes, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->speedtest_up_bytes, memory_order_relaxed),
		         (unsigned long long)cur.down_bytes,
		         (unsigned long long)cur.up_bytes, (unsigned long long)cur.sessions_active,
		         (unsigned long long)cur.streams_active);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/ping") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		resp->status = 204;
		resp->content_type[0] = '\0';
		return 1;
	}

	if (strncmp(req->path, "/speedtest/range/", 17) == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		if (strcmp(req->method, "POST") == 0) {
			atomic_fetch_add_explicit(&st->speedtest_up_bytes, req->body_len, memory_order_relaxed);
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
		static const char ct[] = "application/octet-stream";
		memcpy(resp->content_type, ct, sizeof(ct));
		hw_app_http_resp_set_body(resp, buf, n);
		free(buf);
		atomic_fetch_add_explicit(&st->speedtest_down_bytes, n, memory_order_relaxed);
		wb_you_record(st, req->client_ip, n, 0);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/down") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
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
		static const char ct[] = "application/octet-stream";
		memcpy(resp->content_type, ct, sizeof(ct));
		hw_app_http_resp_set_body(resp, buf, n);
		free(buf);
		atomic_fetch_add_explicit(&st->speedtest_down_bytes, n, memory_order_relaxed);
		wb_you_record(st, req->client_ip, n, 0);
		return 1;
	}

	if (strcmp(req->path, "/speedtest/up") == 0 && strcmp(req->method, "POST") == 0) {
		atomic_fetch_add_explicit(&st->http_requests, 1, memory_order_relaxed);
		add_hdr(resp, "Cache-Control: no-store");
		atomic_fetch_add_explicit(&st->speedtest_up_bytes, req->body_len, memory_order_relaxed);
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

	pthread_mutex_lock(&g_wb_mu);
	if (g_wb_active == st) g_wb_active = NULL;
	pthread_mutex_unlock(&g_wb_mu);

	pthread_mutex_lock(&st->stop_mu);
	atomic_store_explicit(&st->stop, 1, memory_order_release);
	pthread_cond_broadcast(&st->stop_cv);
	pthread_mutex_unlock(&st->stop_mu);
	if (st->sampler_started) {
		pthread_join(st->sampler_thread, NULL);
	}

	// Flush pending byte delta into m10 before persisting so short-lived runs keep their sample.
	wb_raw_counters cur;
	wb_read_counters(st, &cur);
	if (cur.down_bytes > st->last_down_bytes || cur.up_bytes > st->last_up_bytes) {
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
