/*
 * tests/test_lobby_orch.c - Unit and scale tests for the lobby orchestrator.
 *
 * Verifies:
 *   1. Environment variable configuration defaults and overrides.
 *   2. Shared read-only place template invariant (parse_count == distinct games, not lobbies).
 *   3. 10,000 concurrent simulated lobbies in one process: <= 2 KiB/lobby mutable state,
 *      real VmRSS measurement, and 30 Hz tick loop keeping up inside 16 ms budget.
 *   4. Skip-on-overrun isolation: one deliberately heavy lobby cannot starve its neighbors,
 *      with measured per-lobby latency spread.
 *   5. Deterministic round-robin fairness under sustained worker budget overload.
 *   6. AOI snapshot fan-out over real UDP sendmmsg() + hw_loop timer attachment.
 */
#include "holywisp/hw.h"
#include "holywisp/loop.h"
#include "holywisp/sys.h"

#include "engine/lobby_orch.h"
#include "test.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Helpers ----------------------------------------------------------------------------------

static uint64_t read_vm_rss_kb(void) {
	FILE *f = fopen("/proc/self/status", "r");
	if (!f) return 0;
	char line[256];
	uint64_t rss_kb = 0;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "VmRSS:", 6) == 0) {
			unsigned long long v = 0;
			if (sscanf(line + 6, "%llu", &v) == 1) rss_kb = (uint64_t)v;
			break;
		}
	}
	fclose(f);
	return rss_kb;
}

static int cmp_u32(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a;
	uint32_t y = *(const uint32_t *)b;
	return (x > y) - (x < y);
}

// Synthetic template loader that mimics parsing a 64 KiB .rbxl place + 2 compiled scripts.
typedef struct fake_loader_ctx {
	uint64_t loads;
	size_t script_bytes;
} fake_loader_ctx;

static int fake_template_loader(uint64_t game_id, const char *path, hw_lobby_template *out, void *ud) {
	fake_loader_ctx *ctx = (fake_loader_ctx *)ud;
	(void)path;
	ctx->loads++;
	out->scripts = calloc(2, sizeof(hw_lobby_script_blob));
	if (!out->scripts) return -1;
	out->script_count = 2;
	for (size_t i = 0; i < 2; i++) {
		char name[64];
		snprintf(name, sizeof(name), "Game%llu_Script%zu", (unsigned long long)game_id, i);
		out->scripts[i].name = strdup(name);
		out->scripts[i].len = ctx->script_bytes ? ctx->script_bytes : 256u;
		out->scripts[i].bytecode = calloc(1, out->scripts[i].len);
		if (!out->scripts[i].name || !out->scripts[i].bytecode) return -1;
		out->scripts[i].kind = HW_LOBBY_SCRIPT_SERVER;
	}
	out->template_bytes = 65536u + out->script_count * out->scripts[0].len;
	return 0;
}

// ---- Test 1: Env var configuration ------------------------------------------------------------

static void test_env_config(void) {
	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	CHECK_EQ(cfg.tick_hz, 30u);
	CHECK_EQ(cfg.tick_budget_us, 16000u);
	CHECK_EQ(cfg.per_lobby_budget_us, 2000u);
	CHECK_EQ(cfg.max_lobbies, 65536u);
	CHECK_EQ(cfg.aoi_radius, 1u);

	setenv("HW_LOBBY_TICK_HZ", "60", 1);
	setenv("HW_LOBBY_BUDGET_MS", "12.5", 1);
	setenv("HW_LOBBY_PER_LOBBY_BUDGET_US", "1500", 1);
	setenv("HW_LOBBY_MAX_PER_WORKER", "120000", 1);
	setenv("HW_LOBBY_TEMPLATE_CACHE_DIR", "/var/cache/holywisp/places", 1);
	setenv("HW_LOBBY_AOI_RADIUS", "2", 1);

	hw_lobby_orch_config_from_env(&cfg);
	CHECK_EQ(cfg.tick_hz, 60u);
	CHECK_EQ(cfg.tick_budget_us, 12500u);
	CHECK_EQ(cfg.per_lobby_budget_us, 1500u);
	CHECK_EQ(cfg.max_lobbies, 120000u);
	CHECK_STR(cfg.template_cache_dir, "/var/cache/holywisp/places");
	CHECK_EQ(cfg.aoi_radius, 2u);

	unsetenv("HW_LOBBY_TICK_HZ");
	unsetenv("HW_LOBBY_BUDGET_MS");
	unsetenv("HW_LOBBY_PER_LOBBY_BUDGET_US");
	unsetenv("HW_LOBBY_MAX_PER_WORKER");
	unsetenv("HW_LOBBY_TEMPLATE_CACHE_DIR");
	unsetenv("HW_LOBBY_AOI_RADIUS");
}

// ---- Test 2: Shared read-only template invariant ----------------------------------------------

static void test_shared_template_invariant(void) {
	fake_loader_ctx loader = {0, 512u};
	hw_lobby_template_cache cache;
	CHECK_EQ(hw_lobby_template_cache_init(&cache, NULL, fake_template_loader, &loader, NULL, NULL), 0);

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.max_lobbies = 1024u;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, &cache, NULL, NULL, NULL), 0);

	const hw_lobby_template *first[5] = {NULL};
	for (uint32_t i = 0; i < 1000u; i++) {
		uint64_t game_id = (uint64_t)(i % 5u) + 100u;
		char err[128] = {0};
		hw_lobby *l = hw_lobby_orch_create_lobby(&orch, (uint64_t)(i + 1u), game_id, NULL, 32u, 0, NULL, err,
		                                         sizeof(err));
		CHECK(l != NULL, "create lobby %u failed: %s", i, err);
		CHECK(l->tmpl != NULL, "template should be attached");
		if (!first[i % 5u]) {
			first[i % 5u] = l->tmpl;
		} else {
			CHECK(l->tmpl == first[i % 5u], "lobby %u got distinct template pointer for same game", i);
		}
	}

	hw_lobby_template_cache_stats st;
	hw_lobby_template_cache_stats_get(&cache, &st);
	CHECK_EQ(st.parse_count, 5u);
	CHECK_EQ(loader.loads, 5u);
	CHECK_EQ(st.cache_misses, 5u);
	CHECK_EQ(st.cache_hits, 995u);
	CHECK_EQ(st.active_templates, 5u);
	for (size_t g = 0; g < 5; g++) CHECK_EQ(first[g]->refcount, 200u);

	for (uint32_t i = 0; i < 1000u; i++) {
		CHECK_EQ(hw_lobby_orch_destroy_lobby(&orch, (uint64_t)(i + 1u)), 0);
	}
	for (size_t g = 0; g < 5; g++) CHECK_EQ(first[g]->refcount, 0u);

	hw_lobby_orch_free(&orch);
	hw_lobby_template_cache_free(&cache);
}

// ---- Test 3: 10,000 simulated lobbies (memory budget + 30 Hz tick loop) -----------------------

typedef struct sim_counter_ctx {
	_Atomic uint64_t script_steps;
	_Atomic uint64_t physics_steps;
} sim_counter_ctx;

static int sim_script_step(void *state, const hw_lobby_template *tmpl, uint64_t tick, uint64_t dt_us,
                           uint64_t budget_us, void *ud) {
	sim_counter_ctx *ctx = (sim_counter_ctx *)ud;
	(void)state;
	(void)tmpl;
	(void)tick;
	(void)dt_us;
	(void)budget_us;
	atomic_fetch_add_explicit(&ctx->script_steps, 1, memory_order_relaxed);
	return 0;
}

static int sim_physics_step(void *state, uint64_t tick, uint64_t dt_us, void *ud) {
	sim_counter_ctx *ctx = (sim_counter_ctx *)ud;
	(void)state;
	(void)tick;
	(void)dt_us;
	atomic_fetch_add_explicit(&ctx->physics_steps, 1, memory_order_relaxed);
	return 0;
}

static void test_10k_lobbies_memory_and_tick_rate(void) {
	const uint32_t n_lobbies = 10000u;
	const uint32_t n_games = 20u;
	const uint32_t n_ticks = 30u;

	CHECK(hw_lobby_sizeof() <= HW_LOBBY_MUTABLE_BUDGET_BYTES, "sizeof(hw_lobby) = %zu > %u", hw_lobby_sizeof(),
	      HW_LOBBY_MUTABLE_BUDGET_BYTES);

	fake_loader_ctx loader = {0, 256u};
	hw_lobby_template_cache cache;
	CHECK_EQ(hw_lobby_template_cache_init(&cache, NULL, fake_template_loader, &loader, NULL, NULL), 0);

	sim_counter_ctx sim = {0, 0};
	hw_lobby_script_ops sops = {.step = sim_script_step, .ud = &sim};
	hw_lobby_physics_ops pops = {.step = sim_physics_step, .ud = &sim};

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_hz = 30u;
	cfg.tick_budget_us = 16000u;
	cfg.per_lobby_budget_us = 16000u;
	cfg.max_lobbies = n_lobbies;

	uint64_t rss_before_kb = read_vm_rss_kb();
	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, &cache, &sops, &pops, NULL), 0);

	for (uint32_t i = 0; i < n_lobbies; i++) {
		uint64_t game_id = (uint64_t)(i % n_games) + 1u;
		hw_lobby *l = hw_lobby_orch_create_lobby(&orch, (uint64_t)(i + 1u), game_id, NULL, 32u, 0, NULL, NULL, 0);
		CHECK(l != NULL, "failed to create lobby %u", i);
	}

	uint64_t rss_after_kb = read_vm_rss_kb();
	size_t mutable_bytes = hw_lobby_orch_mutable_bytes(&orch);
	size_t bytes_per_lobby = mutable_bytes / n_lobbies;
	size_t slot_overhead = hw_lobby_slot_overhead_bytes(&orch);

	CHECK(slot_overhead <= HW_LOBBY_MUTABLE_BUDGET_BYTES, "slot overhead %zu > 2048", slot_overhead);
	CHECK(bytes_per_lobby <= HW_LOBBY_MUTABLE_BUDGET_BYTES, "mutable bytes/lobby %zu > 2048", bytes_per_lobby);

	hw_lobby_template_cache_stats tst;
	hw_lobby_template_cache_stats_get(&cache, &tst);
	CHECK_EQ(tst.parse_count, n_games);
	CHECK_EQ(tst.cache_hits, n_lobbies - n_games);

	uint64_t total_tick_us = 0;
	for (uint32_t t = 0; t < n_ticks; t++) {
		uint32_t stepped = hw_lobby_orch_tick(&orch, 0);
		CHECK(stepped > 0u, "tick %u stepped 0 lobbies", t);
		total_tick_us += orch.stats.last_tick_us;
	}

	hw_lobby_orch_stats st;
	hw_lobby_orch_stats_get(&orch, &st);
	CHECK_EQ(st.ticks_total, n_ticks);
	CHECK(st.lobbies_stepped >= ((uint64_t)n_lobbies * n_ticks) * 8u / 10u,
	      "too few lobby steps under 16ms budget: %llu / %llu", (unsigned long long)st.lobbies_stepped,
	      (unsigned long long)n_lobbies * n_ticks);
	CHECK_EQ(atomic_load_explicit(&sim.script_steps, memory_order_relaxed), st.lobbies_stepped);
	CHECK_EQ(atomic_load_explicit(&sim.physics_steps, memory_order_relaxed), st.lobbies_stepped);

	double avg_tick_ms = (double)total_tick_us / (double)n_ticks / 1000.0;
	double rss_delta_b = (rss_after_kb > rss_before_kb)
	                         ? ((double)(rss_after_kb - rss_before_kb) * 1024.0 / (double)n_lobbies)
	                         : 0.0;
	printf("  [10k lobbies] sizeof(hw_lobby)=%zu B, slot_overhead=%zu B, mutable=%zu B/lobby, "
	       "VmRSS_delta=%.1f B/lobby, avg_tick=%.2f ms, max_tick=%.2f ms (budget=16.0 ms), parses=%llu/%u\n",
	       hw_lobby_sizeof(), slot_overhead, bytes_per_lobby, rss_delta_b, avg_tick_ms, (double)st.max_tick_us / 1000.0,
	       (unsigned long long)tst.parse_count, n_games);
	CHECK(avg_tick_ms < 16.0, "10k lobbies average tick %.2f ms exceeded 16 ms budget", avg_tick_ms);

	hw_lobby_orch_free(&orch);
	hw_lobby_template_cache_free(&cache);
}

// ---- Test 4: Deliberately heavy lobby cannot starve neighbors ---------------------------------

typedef struct heavy_test_ctx {
	uint64_t heavy_lobby_id;
	uint64_t heavy_spin_us;
	uint64_t normal_step_us;
	uint64_t now_us;
	uint64_t heavy_physics_runs;
} heavy_test_ctx;

static uint64_t heavy_now_us(void *ud) {
	return ((heavy_test_ctx *)ud)->now_us;
}

static void *heavy_script_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud) {
	(void)tmpl;
	(void)ud;
	// Store lobby_id directly as opaque tag (never dereferenced).
	return (void *)(uintptr_t)lobby_id;
}

static int heavy_script_step(void *state, const hw_lobby_template *tmpl, uint64_t tick, uint64_t dt_us,
                             uint64_t budget_us, void *ud) {
	heavy_test_ctx *ctx = (heavy_test_ctx *)ud;
	uint64_t id = (uint64_t)(uintptr_t)state;
	(void)tmpl;
	(void)tick;
	(void)dt_us;
	(void)budget_us;
	if (id == ctx->heavy_lobby_id) {
		// Advance deterministic clock past per-lobby cap to simulate a runaway archived script
		// without wall-clock scheduler jitter flaking normal neighbors on loaded hosts.
		ctx->now_us += ctx->heavy_spin_us;
		return 1; // signal budget overrun
	}
	ctx->now_us += ctx->normal_step_us;
	return 0;
}

static void *heavy_physics_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud) {
	(void)tmpl;
	(void)ud;
	return (void *)(uintptr_t)lobby_id;
}

static int heavy_physics_step(void *state, uint64_t tick, uint64_t dt_us, void *ud) {
	heavy_test_ctx *ctx = (heavy_test_ctx *)ud;
	uint64_t id = (uint64_t)(uintptr_t)state;
	(void)tick;
	(void)dt_us;
	if (id == ctx->heavy_lobby_id) ctx->heavy_physics_runs++;
	return 0;
}

static void test_heavy_lobby_cannot_starve_neighbors(void) {
	const uint32_t n_lobbies = 200u;
	const uint32_t n_ticks = 40u;

	heavy_test_ctx hctx = {
	    .heavy_lobby_id = 1u,
	    .heavy_spin_us = 2500u,
	    .normal_step_us = 20u,
	    .now_us = 1000000u,
	    .heavy_physics_runs = 0,
	};
	hw_lobby_script_ops sops = {.init = heavy_script_init, .step = heavy_script_step, .ud = &hctx};
	hw_lobby_physics_ops pops = {.init = heavy_physics_init, .step = heavy_physics_step, .ud = &hctx};

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_hz = 30u;
	cfg.tick_budget_us = 16000u;
	cfg.per_lobby_budget_us = 1000u; // 1 ms per-lobby cap; heavy takes 2.5 ms -> skip_ticks = 2
	cfg.max_lobbies = n_lobbies;
	cfg.now_us_fn = heavy_now_us;
	cfg.now_us_ud = &hctx;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, NULL, &sops, &pops, NULL), 0);

	for (uint32_t i = 0; i < n_lobbies; i++) {
		hw_lobby *l = hw_lobby_orch_create_lobby(&orch, (uint64_t)(i + 1u), 1u, NULL, 16u, 0, NULL, NULL, 0);
		CHECK(l != NULL, "create lobby %u", i);
	}

	for (uint32_t t = 0; t < n_ticks; t++) (void)hw_lobby_orch_tick(&orch, 0);

	hw_lobby *heavy = hw_lobby_orch_find(&orch, 1u);
	CHECK(heavy != NULL, "heavy lobby missing");
	CHECK(heavy->overrun_count > 0, "heavy lobby should record overruns");
	CHECK(heavy->deferred_count > 0, "heavy lobby should be deferred via skip-on-overrun");
	CHECK(heavy->ticks_run < n_ticks, "heavy lobby should run fewer ticks (%u) than %u", heavy->ticks_run, n_ticks);
	CHECK_EQ(hctx.heavy_physics_runs, 0u); // script overran -> physics skipped for that lobby

	uint32_t normal_max_us[199];
	for (uint32_t i = 1; i < n_lobbies; i++) {
		hw_lobby *l = hw_lobby_orch_find(&orch, (uint64_t)(i + 1u));
		CHECK(l != NULL, "normal lobby %u missing", i + 1u);
		CHECK_EQ(l->ticks_run, n_ticks);
		CHECK_EQ(l->overrun_count, 0u);
		normal_max_us[i - 1u] = l->max_step_us;
	}

	qsort(normal_max_us, 199, sizeof(uint32_t), cmp_u32);
	uint32_t p50 = normal_max_us[99];
	uint32_t p99 = normal_max_us[197];
	uint32_t pmax = normal_max_us[198];
	printf("  [isolation] heavy: ticks=%u/%u overruns=%u deferred=%u max=%u us | "
	       "199 normal lobbies: ticks=%u/%u p50=%u us p99=%u us max=%u us\n",
	       heavy->ticks_run, n_ticks, heavy->overrun_count, heavy->deferred_count, heavy->max_step_us, n_ticks, n_ticks,
	       p50, p99, pmax);
	CHECK(p99 < 1000u, "normal lobby p99 (%u us) should stay well under 1000 us", p99);

	hw_lobby_orch_free(&orch);
}

// ---- Test 5: Deterministic round-robin fairness under worker budget overload ------------------

typedef struct fake_clock_ctx {
	uint64_t now_us;
	uint64_t step_cost_us;
} fake_clock_ctx;

static uint64_t fake_now_us(void *ud) {
	return ((fake_clock_ctx *)ud)->now_us;
}

static int fake_cost_script_step(void *state, const hw_lobby_template *tmpl, uint64_t tick, uint64_t dt_us,
                                 uint64_t budget_us, void *ud) {
	fake_clock_ctx *clk = (fake_clock_ctx *)ud;
	(void)state;
	(void)tmpl;
	(void)tick;
	(void)dt_us;
	(void)budget_us;
	clk->now_us += clk->step_cost_us;
	return 0;
}

static void test_round_robin_worker_budget_fairness(void) {
	fake_clock_ctx clk = {.now_us = 1000000u, .step_cost_us = 500u};
	hw_lobby_script_ops sops = {.step = fake_cost_script_step, .ud = &clk};

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_budget_us = 2000u; // fits exactly 4 lobbies x 500 us per tick
	cfg.per_lobby_budget_us = 1000u;
	cfg.max_lobbies = 16u;
	cfg.now_us_fn = fake_now_us;
	cfg.now_us_ud = &clk;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, NULL, &sops, NULL, NULL), 0);

	for (uint32_t i = 0; i < 10u; i++) {
		CHECK(hw_lobby_orch_create_lobby(&orch, i + 1u, 1u, NULL, 16u, 0, NULL, NULL, 0) != NULL, "create %u", i);
	}

	// 5 ticks x 4 lobbies/tick = 20 steps -> every one of the 10 lobbies runs exactly 2 times.
	for (uint32_t t = 0; t < 5u; t++) {
		uint32_t stepped = hw_lobby_orch_tick(&orch, 0);
		CHECK_EQ(stepped, 4u);
	}
	for (uint32_t i = 0; i < 10u; i++) {
		hw_lobby *l = hw_lobby_orch_find(&orch, i + 1u);
		CHECK(l != NULL, "find %u", i + 1u);
		CHECK_EQ(l->ticks_run, 2u);
	}
	CHECK_EQ(orch.stats.worker_budget_overruns, 5u);
	CHECK_EQ(orch.stats.lobbies_deferred_budget, 30u);

	hw_lobby_orch_free(&orch);
}

// ---- Test 6: AOI fan-out over real UDP sendmmsg() + hw_loop timer -----------------------------

static void test_aoi_udp_fanout_and_loop_attach(void) {
	int rx_fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 1);
	int tx_fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 1);
	CHECK(rx_fd >= 0 && tx_fd >= 0, "create udp sockets");

	struct sockaddr_in rx_addr;
	memset(&rx_addr, 0, sizeof(rx_addr));
	rx_addr.sin_family = AF_INET;
	rx_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	rx_addr.sin_port = 0;
	CHECK_EQ(bind(rx_fd, (struct sockaddr *)&rx_addr, sizeof(rx_addr)), 0);
	socklen_t alen = sizeof(rx_addr);
	CHECK_EQ(getsockname(rx_fd, (struct sockaddr *)&rx_addr, &alen), 0);

	hw_lobby_transport_ops tops = {.udp_fd = tx_fd};
	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_hz = 100u; // 10 ms tick for quick hw_loop test
	cfg.max_lobbies = 16u;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, NULL, NULL, NULL, &tops), 0);

	hw_lobby *l = hw_lobby_orch_create_lobby(&orch, 42u, 7u, NULL, 16u, 7000u, NULL, NULL, 0);
	CHECK(l != NULL, "create lobby");
	CHECK(l->aoi == NULL, "AOI should be lazy (NULL until first player)");

	hw_lobby_peer_target peer0 = {.conn_id = 0, .addr = (const struct sockaddr *)&rx_addr, .addr_len = alen};
	hw_lobby_peer_target peer1 = {.conn_id = 0, .addr = (const struct sockaddr *)&rx_addr, .addr_len = alen};
	CHECK_EQ(hw_lobby_orch_lobby_move_player(&orch, l, 0, 1001u, 10.0f, 5.0f, 10.0f, 0, 1u, &peer0), 0);
	CHECK_EQ(hw_lobby_orch_lobby_move_player(&orch, l, 1, 1002u, 12.0f, 5.0f, 10.0f, 90u, 1u, &peer1), 0);
	CHECK(l->aoi != NULL, "AOI should auto-init on first player");
	CHECK_EQ(l->player_count, 2u);

	CHECK_EQ(hw_lobby_orch_tick(&orch, 0), 1u);
	CHECK_EQ(orch.stats.aoi_packets_sent, 2u);

	// Verify real UDP datagrams arrived on loopback with valid AOI snapshot header.
	uint8_t buf[HW_RCC_AOI_MTU_MAX];
	int got = 0;
	for (int i = 0; i < 4; i++) {
		ssize_t n = recv(rx_fd, buf, sizeof(buf), 0);
		if (n > 0) {
			hw_rcc_aoi_snapshot_hdr hdr;
			CHECK_EQ(hw_rcc_aoi_snapshot_parse_hdr(buf, (size_t)n, &hdr), 0);
			CHECK_EQ(hdr.kind, HW_RCC_AOI_DGRAM_KIND);
			CHECK_EQ(hdr.entry_count, 2u);
			got++;
		}
	}
	CHECK_EQ(got, 2);

	// Attach to real hw_loop and verify timer drives ticks.
	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "hw_loop_new");
	CHECK_EQ(hw_lobby_orch_attach_loop(&orch, loop), 0);
	uint64_t ticks_before = l->tick;
	for (int i = 0; i < 5 && l->tick == ticks_before; i++) {
		CHECK_EQ(hw_loop_run_once(loop, 25), 0);
	}
	CHECK(l->tick > ticks_before, "hw_loop timer should advance lobby tick");

	hw_lobby_orch_detach_loop(&orch);
	hw_lobby_orch_free(&orch);
	hw_loop_free(loop);
	close(rx_fd);
	close(tx_fd);
}

// ---- Test 7: Built-in physics.h integration (falling part settles inside orchestrated lobby) --

static void test_real_physics_world_integration(void) {
	hw_physics_config pcfg;
	hw_physics_config_default(&pcfg);
	pcfg.max_bodies = 16u;
	pcfg.hash_buckets = 64u;
	hw_lobby_physics_ops pops = hw_lobby_physics_default_ops(&pcfg);

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_hz = 30u;
	cfg.max_lobbies = 8u;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, NULL, NULL, &pops, NULL), 0);

	hw_lobby *l = hw_lobby_orch_create_lobby(&orch, 77u, 1u, NULL, 16u, 0, NULL, NULL, 0);
	CHECK(l != NULL && l->physics_state != NULL, "lobby with real physics world");

	hw_physics_world *w = (hw_physics_world *)l->physics_state;
	hw_physics_body_desc floor_desc;
	hw_physics_body_desc_default(&floor_desc);
	floor_desc.type = HW_PHYSICS_BODY_STATIC;
	floor_desc.pos = (hw_vec3){0.0f, -1.0f, 0.0f};
	floor_desc.half_extents = (hw_vec3){50.0f, 1.0f, 50.0f};
	uint32_t floor_id = 0;
	CHECK_EQ(hw_physics_world_add_body(w, &floor_desc, &floor_id), 0);

	hw_physics_body_desc box_desc;
	hw_physics_body_desc_default(&box_desc);
	box_desc.type = HW_PHYSICS_BODY_DYNAMIC;
	box_desc.pos = (hw_vec3){0.0f, 5.0f, 0.0f};
	box_desc.half_extents = (hw_vec3){0.5f, 0.5f, 0.5f};
	box_desc.restitution = 0.0f;
	uint32_t box_id = 0;
	CHECK_EQ(hw_physics_world_add_body(w, &box_desc, &box_id), 0);

	// Run 60 orchestrator ticks (2.0 s @ 30 Hz -> 120 physics substeps @ 60 Hz).
	for (int t = 0; t < 60; t++) CHECK_EQ(hw_lobby_orch_tick(&orch, 0), 1u);

	const hw_physics_body *box = hw_physics_world_get_body_const(w, box_id);
	CHECK(box != NULL, "box body present");
	CHECK(box->pos.y > 0.45f && box->pos.y < 0.55f, "box should settle near y=0.5, got %.3f", (double)box->pos.y);

	hw_lobby_orch_free(&orch);
}

// ---- Test 8: Built-in luau_vm.h integration (Heartbeat + runaway loop overrun isolation) ------

static int luau_template_loader(uint64_t game_id, const char *path, hw_lobby_template *out, void *ud) {
	(void)path;
	(void)ud;
	const char *src = (game_id == 9001u) ? "local rs = game:GetService('RunService')\n"
	                                       "ticks = 0\n"
	                                       "rs.Heartbeat:Connect(function(dt)\n"
	                                       "  ticks = ticks + 1\n"
	                                       "end)\n"
	                                     : "while true do end\n";
	out->scripts = calloc(1, sizeof(hw_lobby_script_blob));
	if (!out->scripts) return -1;
	out->script_count = 1;
	out->scripts[0].name = strdup(game_id == 9001u ? "HeartbeatScript" : "RunawayScript");
	out->scripts[0].len = strlen(src);
	out->scripts[0].bytecode = malloc(out->scripts[0].len);
	if (!out->scripts[0].name || !out->scripts[0].bytecode) return -1;
	memcpy(out->scripts[0].bytecode, src, out->scripts[0].len);
	out->scripts[0].kind = HW_LOBBY_SCRIPT_SERVER;
	return 0;
}

static void luau_aoi_sink(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len, void *ctx) {
	(void)recipient_slot;
	(void)recipient_ud;
	(void)buf;
	(void)len;
	(*(uint64_t *)ctx)++;
}

static void test_real_luau_vm_integration(void) {
	hw_lobby_template_cache cache;
	CHECK_EQ(hw_lobby_template_cache_init(&cache, NULL, luau_template_loader, NULL, NULL, NULL), 0);

	hw_luau_config lcfg;
	memset(&lcfg, 0, sizeof(lcfg));
	lcfg.step_budget = 2000u;
	lcfg.mem_limit = 512u * 1024u;
	hw_lobby_script_ops sops = hw_lobby_script_default_ops(&lcfg);

	hw_physics_config pcfg;
	hw_physics_config_default(&pcfg);
	pcfg.max_bodies = 16u;
	pcfg.hash_buckets = 64u;
	hw_lobby_physics_ops pops = hw_lobby_physics_default_ops(&pcfg);

	uint64_t aoi_pkts = 0;
	hw_lobby_transport_ops tops = {.udp_fd = -1, .custom_send_cb = luau_aoi_sink, .custom_send_ud = &aoi_pkts};

	hw_lobby_orch_config cfg;
	hw_lobby_orch_config_default(&cfg);
	cfg.tick_hz = 30u;
	cfg.max_lobbies = 8u;
	cfg.tick_budget_us = 250000u;
	cfg.per_lobby_budget_us = 100000u;

	hw_lobby_orch orch;
	CHECK_EQ(hw_lobby_orch_init(&orch, &cfg, &cache, &sops, &pops, &tops), 0);

	hw_lobby *good = hw_lobby_orch_create_lobby(&orch, 1u, 9001u, NULL, 16u, 0, NULL, NULL, 0);
	hw_lobby *bad = hw_lobby_orch_create_lobby(&orch, 2u, 9002u, NULL, 16u, 0, NULL, NULL, 0);
	CHECK(good != NULL && bad != NULL, "create good and runaway Luau lobbies");

	// Attach a falling physics body + AOI player to the healthy Luau lobby.
	hw_physics_world *w = (hw_physics_world *)good->physics_state;
	hw_physics_body_desc bdesc;
	hw_physics_body_desc_default(&bdesc);
	bdesc.type = HW_PHYSICS_BODY_DYNAMIC;
	bdesc.pos = (hw_vec3){0.0f, 10.0f, 0.0f};
	uint32_t bid = 0;
	CHECK_EQ(hw_physics_world_add_body(w, &bdesc, &bid), 0);
	CHECK_EQ(hw_lobby_orch_lobby_move_player(&orch, good, 0, 1u, 1.0f, 2.0f, 3.0f, 0, 1u, NULL), 0);

	for (int t = 0; t < 15; t++) (void)hw_lobby_orch_tick(&orch, 0);

	const hw_physics_body *body = hw_physics_world_get_body_const(w, bid);
	CHECK(body != NULL && body->pos.y < 10.0f, "physics body should fall under gravity (y=%.3f)", (double)body->pos.y);
	CHECK(aoi_pkts >= 1u, "AOI snapshot should fan out on healthy lobby");
	CHECK_EQ(good->ticks_run, 15u);
	CHECK_EQ(good->overrun_count, 0u);
	CHECK(bad->overrun_count >= 1u, "runaway Luau script must trigger lobby overrun");
	CHECK(bad->deferred_count >= 1u, "runaway Luau lobby must be deferred via skip-on-overrun");

	hw_lobby_orch_free(&orch);
	hw_lobby_template_cache_free(&cache);
}

int main(void) {
	RUN(test_env_config);
	RUN(test_shared_template_invariant);
	RUN(test_10k_lobbies_memory_and_tick_rate);
	RUN(test_heavy_lobby_cannot_starve_neighbors);
	RUN(test_round_robin_worker_budget_fairness);
	RUN(test_aoi_udp_fanout_and_loop_attach);
	RUN(test_real_physics_world_integration);
	RUN(test_real_luau_vm_integration);
	return 0;
}
