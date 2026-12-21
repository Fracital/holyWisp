/*
 * tests/test_captcha_conveyor.c - unit and timing tests for the passive captcha tile conveyor belt.
 */
#include "holywisp/hw.h"

#include "apps/captcha_conveyor.h"
#include "test.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void sleep_ms(uint64_t ms) {
	struct timespec ts;
	ts.tv_sec = (time_t)(ms / 1000u);
	ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
	nanosleep(&ts, NULL);
}

static int wait_for_depth(hw_captcha_conveyor *c, size_t target, uint64_t timeout_ms) {
	uint64_t deadline = hw_now_ms() + timeout_ms;
	while (hw_now_ms() < deadline) {
		hw_captcha_conveyor_stats_t st;
		hw_captcha_conveyor_stats(c, &st);
		if (st.pool_depth >= target) return 1;
		sleep_ms(5);
	}
	return 0;
}

static int wait_for_sleeping(hw_captcha_conveyor *c, uint64_t timeout_ms) {
	uint64_t deadline = hw_now_ms() + timeout_ms;
	while (hw_now_ms() < deadline) {
		hw_captcha_conveyor_stats_t st;
		hw_captcha_conveyor_stats(c, &st);
		if (st.sleeping) return 1;
		sleep_ms(5);
	}
	return 0;
}

static void test_watermark_fill_and_sleep(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 64;
	cfg.high_watermark = 48;
	cfg.low_watermark = 16;
	cfg.rate_per_core = 2000.0;
	cfg.cores = 1;
	cfg.idle_rate = 10.0;
	cfg.idle_decay_ms = 500;
	cfg.ttl_ms = 60000;
	cfg.use_seed = 1;
	cfg.seed = 42;

	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");

	CHECK(wait_for_sleeping(c, 2000), "generator did not reach high watermark and sleep");

	hw_captcha_conveyor_stats_t st1;
	hw_captcha_conveyor_stats(c, &st1);
	CHECK_EQ(st1.pool_depth, 48);
	CHECK_EQ(st1.sleeping, 1);
	CHECK_EQ(st1.generated_total, 48);
	CHECK_EQ(st1.served_total, 0);
	CHECK_EQ(st1.deterministic, 1);

	// Wait 60ms while parked and confirm no extra tiles are generated.
	sleep_ms(60);
	hw_captcha_conveyor_stats_t st2;
	hw_captcha_conveyor_stats(c, &st2);
	CHECK_EQ(st2.sleeping, 1);
	CHECK_EQ(st2.generated_total, st1.generated_total);
	CHECK_EQ(st2.pool_depth, st1.pool_depth);

	hw_captcha_conveyor_free(c);
}

static void test_low_watermark_refill(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 64;
	cfg.high_watermark = 48;
	cfg.low_watermark = 16;
	cfg.rate_per_core = 2000.0;
	cfg.cores = 1;
	cfg.idle_rate = 20.0;
	cfg.idle_decay_ms = 500;
	cfg.ttl_ms = 60000;
	cfg.use_seed = 1;
	cfg.seed = 7;

	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");
	CHECK(wait_for_sleeping(c, 2000), "initial fill failed");

	// Pop 20 tiles: depth drops from 48 to 28, still >= low_watermark (16), so generator stays asleep.
	for (int i = 0; i < 20; i++) {
		hw_captcha_tile t;
		CHECK(hw_captcha_conveyor_pop(c, &t) == 0, "pop %d failed", i);
		CHECK(t.data != NULL && t.len > 0, "empty tile payload");
		hw_captcha_tile_clear(&t);
	}

	sleep_ms(40);
	hw_captcha_conveyor_stats_t mid;
	hw_captcha_conveyor_stats(c, &mid);
	CHECK_EQ(mid.pool_depth, 28);
	CHECK_EQ(mid.sleeping, 1);
	CHECK_EQ(mid.generated_total, 48);
	CHECK_EQ(mid.served_total, 20);

	// Pop 13 more tiles: depth drops to 15 (< low_watermark 16), waking the generator to refill to 48.
	for (int i = 0; i < 13; i++) {
		hw_captcha_tile t;
		CHECK(hw_captcha_conveyor_pop(c, &t) == 0, "pop %d failed", i);
		hw_captcha_tile_clear(&t);
	}

	CHECK(wait_for_sleeping(c, 2000), "refill did not return to high watermark");
	hw_captcha_conveyor_stats_t after;
	hw_captcha_conveyor_stats(c, &after);
	CHECK_EQ(after.pool_depth, 48);
	CHECK_EQ(after.sleeping, 1);
	CHECK_EQ(after.served_total, 33);
	CHECK_EQ(after.generated_total, 81); // 48 initial + 33 refilled

	hw_captcha_conveyor_free(c);
}

static void test_single_use_handle_and_privacy(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 32;
	cfg.high_watermark = 24;
	cfg.low_watermark = 8;
	cfg.rate_per_core = 2000.0;
	cfg.cores = 1;
	cfg.ttl_ms = 60000;

	// Ensure production mode (no HW_CAPTCHA_SEED).
	unsetenv("HW_CAPTCHA_SEED");
	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");
	CHECK(wait_for_depth(c, 8, 2000), "pool did not fill");

	hw_captcha_conveyor_stats_t st;
	hw_captcha_conveyor_stats(c, &st);
	CHECK_EQ(st.deterministic, 0);

	// Reserve a single-use handle, claim it once, then verify a second claim fails with ENOENT.
	hw_captcha_handle h1;
	CHECK(hw_captcha_conveyor_reserve(c, &h1) == 0, "reserve 1 failed");
	char hex1[HW_CAPTCHA_HANDLE_HEX_LEN + 1];
	hw_captcha_handle_hex(h1, hex1);
	CHECK_EQ(strlen(hex1), HW_CAPTCHA_HANDLE_HEX_LEN);

	hw_captcha_tile t1;
	CHECK(hw_captcha_conveyor_claim(c, h1, &t1) == 0, "first claim failed");
	CHECK(t1.data != NULL && t1.len == HW_CAPTCHA_DEFAULT_TILE_DIM * HW_CAPTCHA_DEFAULT_TILE_DIM * 4u,
	      "unexpected tile length %zu", t1.len);
	CHECK(memcmp(t1.handle.bytes, h1.bytes, HW_CAPTCHA_HANDLE_BYTES) == 0, "handle mismatch");

	hw_captcha_tile t1_dup;
	errno = 0;
	CHECK(hw_captcha_conveyor_claim(c, h1, &t1_dup) == -1, "second claim of same handle must fail");
	CHECK_EQ(errno, ENOENT);
	CHECK(t1_dup.data == NULL, "failed claim must not return data");

	// A directly popped tile's handle must also not be claimable again.
	hw_captcha_tile t2;
	CHECK(hw_captcha_conveyor_pop(c, &t2) == 0, "direct pop failed");
	CHECK(memcmp(t2.handle.bytes, h1.bytes, HW_CAPTCHA_HANDLE_BYTES) != 0, "handles must be distinct");
	errno = 0;
	CHECK(hw_captcha_conveyor_claim(c, t2.handle, &t1_dup) == -1, "popped handle must not be claimable");
	CHECK_EQ(errno, ENOENT);

	hw_captcha_tile_clear(&t1);
	hw_captcha_tile_clear(&t2);
	hw_captcha_conveyor_free(c);
}

static void test_no_ondemand_generation(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 16;
	cfg.high_watermark = 8;
	cfg.low_watermark = 4;
	cfg.rate_per_core = 10.0;
	cfg.cores = 1;
	cfg.idle_rate = 1.0;
	cfg.start_idle = 1;
	cfg.use_seed = 1;
	cfg.seed = 99;

	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");

	// Drain any tile already produced, then confirm pop returns EAGAIN immediately (no on-demand gen).
	hw_captcha_tile t;
	while (hw_captcha_conveyor_pop(c, &t) == 0) hw_captcha_tile_clear(&t);

	uint64_t t0 = hw_now_ms();
	errno = 0;
	CHECK(hw_captcha_conveyor_pop(c, &t) == -1, "empty pool pop must fail");
	CHECK_EQ(errno, EAGAIN);
	uint64_t elapsed = hw_now_ms() - t0;
	CHECK(elapsed < 50, "empty pool pop blocked (%llu ms) instead of returning EAGAIN", (unsigned long long)elapsed);

	hw_captcha_conveyor_free(c);
}

static void test_deterministic_env_seed(void) {
	CHECK(setenv("HW_CAPTCHA_SEED", "0x5a17cafe12345678", 1) == 0, "setenv failed");

	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 32;
	cfg.high_watermark = 16;
	cfg.low_watermark = 4;
	cfg.rate_per_core = 2000.0;
	cfg.cores = 1;
	cfg.ttl_ms = 60000;
	cfg.use_seed = 0; // must pick up HW_CAPTCHA_SEED

	hw_captcha_conveyor *c1 = hw_captcha_conveyor_new(&cfg);
	hw_captcha_conveyor *c2 = hw_captcha_conveyor_new(&cfg);
	CHECK(c1 != NULL && c2 != NULL, "conveyor_new failed");
	CHECK(wait_for_depth(c1, 8, 2000), "c1 did not fill");
	CHECK(wait_for_depth(c2, 8, 2000), "c2 did not fill");

	hw_captcha_conveyor_stats_t s1, s2;
	hw_captcha_conveyor_stats(c1, &s1);
	hw_captcha_conveyor_stats(c2, &s2);
	CHECK_EQ(s1.deterministic, 1);
	CHECK_EQ(s2.deterministic, 1);

	for (int i = 0; i < 8; i++) {
		hw_captcha_tile a, b;
		CHECK(hw_captcha_conveyor_pop(c1, &a) == 0, "c1 pop %d failed", i);
		CHECK(hw_captcha_conveyor_pop(c2, &b) == 0, "c2 pop %d failed", i);
		CHECK_EQ(a.len, b.len);
		CHECK_EQ(a.class_id, b.class_id);
		CHECK_EQ(a.difficulty, b.difficulty);
		CHECK(memcmp(a.data, b.data, a.len) == 0, "tile %d bytes differ for same HW_CAPTCHA_SEED", i);
		CHECK(memcmp(a.handle.bytes, b.handle.bytes, HW_CAPTCHA_HANDLE_BYTES) == 0,
		      "tile %d handle differs for same HW_CAPTCHA_SEED", i);
		hw_captcha_tile_clear(&a);
		hw_captcha_tile_clear(&b);
	}

	hw_captcha_conveyor_free(c1);
	hw_captcha_conveyor_free(c2);

	// Different seed must produce different tiles.
	CHECK(setenv("HW_CAPTCHA_SEED", "different-seed-phrase", 1) == 0, "setenv 2 failed");
	hw_captcha_conveyor *c3 = hw_captcha_conveyor_new(&cfg);
	CHECK(c3 != NULL, "c3 new failed");
	CHECK(wait_for_depth(c3, 2, 2000), "c3 did not fill");

	CHECK(setenv("HW_CAPTCHA_SEED", "0x5a17cafe12345678", 1) == 0, "setenv 3 failed");
	hw_captcha_conveyor *c4 = hw_captcha_conveyor_new(&cfg);
	CHECK(c4 != NULL, "c4 new failed");
	CHECK(wait_for_depth(c4, 2, 2000), "c4 did not fill");

	hw_captcha_tile ta, tb;
	CHECK(hw_captcha_conveyor_pop(c3, &ta) == 0, "c3 pop failed");
	CHECK(hw_captcha_conveyor_pop(c4, &tb) == 0, "c4 pop failed");
	CHECK(memcmp(ta.data, tb.data, ta.len) != 0, "different seeds produced identical tile");
	hw_captcha_tile_clear(&ta);
	hw_captcha_tile_clear(&tb);

	hw_captcha_conveyor_free(c3);
	hw_captcha_conveyor_free(c4);
	unsetenv("HW_CAPTCHA_SEED");
}

static void test_idle_mode_drains_rate(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 4096;
	cfg.high_watermark = 3500;
	cfg.low_watermark = 100;
	cfg.rate_per_core = 400.0;
	cfg.cores = 1;
	cfg.idle_rate = 10.0;
	cfg.idle_decay_ms = 60;
	cfg.ttl_ms = 60000;
	cfg.start_idle = 0;
	cfg.use_seed = 1;
	cfg.seed = 2026;

	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");

	// Phase 1 (active serving): pop steadily for ~200ms to sustain active demand.
	CHECK(wait_for_depth(c, 10, 1000), "initial seed fill failed");
	hw_captcha_conveyor_stats_t s_active_start;
	hw_captcha_conveyor_stats(c, &s_active_start);
	uint64_t t_active_start = hw_now_us();

	for (int step = 0; step < 40; step++) {
		for (int k = 0; k < 3; k++) {
			hw_captcha_tile t;
			if (hw_captcha_conveyor_pop(c, &t) == 0) hw_captcha_tile_clear(&t);
		}
		sleep_ms(5);
	}

	uint64_t t_active_end = hw_now_us();
	hw_captcha_conveyor_stats_t s_active_end;
	hw_captcha_conveyor_stats(c, &s_active_end);
	double active_sec = (double)(t_active_end - t_active_start) / 1000000.0;
	double active_tps = (double)(s_active_end.generated_total - s_active_start.generated_total) / active_sec;

	// Phase 2 (idle mode): stop serving, signal idle, let the smooth EWMA decay (~180ms),
	// then measure generation rate over ~250ms while the pool is still below high_watermark.
	hw_captcha_conveyor_set_idle(c, 1);
	sleep_ms(180);

	hw_captcha_conveyor_stats_t s_idle_start;
	hw_captcha_conveyor_stats(c, &s_idle_start);
	uint64_t t_idle_start = hw_now_us();
	sleep_ms(250);
	uint64_t t_idle_end = hw_now_us();
	hw_captcha_conveyor_stats_t s_idle_end;
	hw_captcha_conveyor_stats(c, &s_idle_end);

	double idle_sec = (double)(t_idle_end - t_idle_start) / 1000000.0;
	double idle_tps = (double)(s_idle_end.generated_total - s_idle_start.generated_total) / idle_sec;

	printf("  measured rates: active=%.1f tiles/s (%s), idle=%.1f tiles/s (%s)\n", active_tps,
	       hw_captcha_mode_name(s_active_end.mode), idle_tps, hw_captcha_mode_name(s_idle_end.mode));
	fflush(stdout);

	CHECK(active_tps > 150.0, "active rate too low: %.1f tiles/s", active_tps);
	CHECK(idle_tps < active_tps / 4.0, "idle rate (%.1f) not far lower than active rate (%.1f)", idle_tps, active_tps);
	CHECK(s_idle_end.mode == HW_CAPTCHA_MODE_IDLE || s_idle_end.mode == HW_CAPTCHA_MODE_RAMPING,
	      "expected idle/ramping mode, got %s", hw_captcha_mode_name(s_idle_end.mode));

	hw_captcha_conveyor_free(c);
}

static void test_ttl_expiry_triggers_refill(void) {
	hw_captcha_conveyor_cfg cfg;
	hw_captcha_conveyor_cfg_default(&cfg);
	cfg.capacity = 32;
	cfg.high_watermark = 16;
	cfg.low_watermark = 8;
	cfg.rate_per_core = 1000.0;
	cfg.cores = 1;
	cfg.idle_rate = 50.0;
	cfg.ttl_ms = 60;
	cfg.use_seed = 1;
	cfg.seed = 1337;

	hw_captcha_conveyor *c = hw_captcha_conveyor_new(&cfg);
	CHECK(c != NULL, "conveyor_new failed");
	CHECK(wait_for_sleeping(c, 1000), "initial fill failed");

	// Wait past TTL so housekeeping expires old tiles and refills the pool.
	sleep_ms(140);
	hw_captcha_conveyor_stats_t st;
	hw_captcha_conveyor_stats(c, &st);
	CHECK(st.expired_total > 0, "expected expired tiles, got 0");
	CHECK(st.dropped_total >= st.expired_total, "dropped_total < expired_total");
	CHECK(st.generated_total > 16, "expected refill after TTL expiry, got %llu",
	      (unsigned long long)st.generated_total);

	hw_captcha_conveyor_free(c);
}

static void test_ram_cap_and_single_thread_invariant(void) {
	// 1. Asking for > 128 MiB or > 1 core must be hard-clamped to 128 MiB and 1 worker thread.
	hw_captcha_conveyor_cfg big;
	hw_captcha_conveyor_cfg_default(&big);
	big.capacity = 32;
	big.high_watermark = 8;
	big.low_watermark = 4;
	big.max_ram_bytes = 512u * 1024u * 1024u;
	big.cores = 16;
	big.rate_per_core = 1000.0;
	big.use_seed = 1;
	big.seed = 77;

	hw_captcha_conveyor *c_big = hw_captcha_conveyor_new(&big);
	CHECK(c_big != NULL, "conveyor_new failed");
	CHECK(wait_for_sleeping(c_big, 1000), "c_big did not fill");
	hw_captcha_conveyor_stats_t st_big;
	hw_captcha_conveyor_stats(c_big, &st_big);
	CHECK_EQ(st_big.max_ram_bytes, HW_CAPTCHA_MAX_RAM_BYTES);
	CHECK_EQ(st_big.worker_threads, 1);
	CHECK(st_big.ram_bytes <= HW_CAPTCHA_MAX_RAM_BYTES, "ram_bytes exceeded 128 MiB");
	hw_captcha_conveyor_free(c_big);

	// 2. Tight RAM cap stops generation before high_watermark and never exceeds max_ram_bytes.
	hw_captcha_conveyor_cfg tight;
	hw_captcha_conveyor_cfg_default(&tight);
	tight.capacity = 64;
	tight.high_watermark = 64;
	tight.low_watermark = 4;
	tight.max_ram_bytes = 24u * 1024u; // ~10 KiB struct overhead -> room for ~12-14 x 1 KiB tiles
	tight.rate_per_core = 2000.0;
	tight.ttl_ms = 60000;
	tight.use_seed = 1;
	tight.seed = 88;

	hw_captcha_conveyor *c_tight = hw_captcha_conveyor_new(&tight);
	CHECK(c_tight != NULL, "tight conveyor_new failed");
	CHECK(wait_for_sleeping(c_tight, 2000), "tight conveyor did not park at RAM cap");

	hw_captcha_conveyor_stats_t st_tight;
	hw_captcha_conveyor_stats(c_tight, &st_tight);
	CHECK_EQ(st_tight.worker_threads, 1);
	CHECK(st_tight.ram_bytes <= tight.max_ram_bytes, "ram_bytes %zu > max_ram_bytes %zu", st_tight.ram_bytes,
	      tight.max_ram_bytes);
	CHECK(st_tight.pool_depth > 0 && st_tight.pool_depth < tight.high_watermark,
	      "expected pool_depth (%zu) capped below high_watermark (%zu)", st_tight.pool_depth, tight.high_watermark);
	CHECK_EQ(st_tight.sleeping, 1);

	// Popping down below low_watermark frees RAM and resumes generation safely within the cap.
	uint64_t gen_before = st_tight.generated_total;
	while (st_tight.pool_depth > 2) {
		hw_captcha_tile t;
		CHECK(hw_captcha_conveyor_pop(c_tight, &t) == 0, "tight pop failed");
		hw_captcha_tile_clear(&t);
		hw_captcha_conveyor_stats(c_tight, &st_tight);
	}
	CHECK(wait_for_sleeping(c_tight, 2000), "tight conveyor did not refill and re-park");
	hw_captcha_conveyor_stats(c_tight, &st_tight);
	CHECK(st_tight.generated_total > gen_before, "expected refill after freeing RAM");
	CHECK(st_tight.ram_bytes <= tight.max_ram_bytes, "ram_bytes exceeded cap after refill");

	hw_captcha_conveyor_free(c_tight);
}

int main(void) {
	RUN(test_watermark_fill_and_sleep);
	RUN(test_low_watermark_refill);
	RUN(test_single_use_handle_and_privacy);
	RUN(test_no_ondemand_generation);
	RUN(test_deterministic_env_seed);
	RUN(test_idle_mode_drains_rate);
	RUN(test_ttl_expiry_triggers_refill);
	RUN(test_ram_cap_and_single_thread_invariant);
	return 0;
}
