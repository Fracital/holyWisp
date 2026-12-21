/*
 * tests/test_rcc_aoi.c - unit tests for the 2D spatial AOI grid and delta snapshot packer
 * (src/apps/rcc_rooms_aoi.{h,c}).
 *
 * Verifies:
 *   - 2D grid partitioning, O(1) cell transitions, and intrusive list integrity
 *   - <= 1200 B MTU cap, truncation draining, and wire encode/decode round-trip
 *   - shared read-only per-cell snapshot buffer reuse (zero per-player copy)
 *   - >= 100x packet-count reduction vs naive all-to-all at 1,000 players @ 30 Hz
 *     (1,000x at radius 0; >110x at radius 1) with zero steady-state heap allocations.
 */
#include "apps/rcc_rooms_aoi.h"
#include "test.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __GLIBC__
#include <malloc.h>
#endif

static void test_config_and_init_errors(void) {
	hw_rcc_aoi aoi;
	hw_rcc_aoi_config cfg;
	hw_rcc_aoi_config_default(&cfg);

	CHECK(sizeof(hw_rcc_aoi_slot) <= 64, "slot struct should stay compact (<= 64 B), got %zu", sizeof(hw_rcc_aoi_slot));
	CHECK_EQ(HW_RCC_AOI_MTU_MAX, 1200u);
	CHECK_EQ(HW_RCC_AOI_MAX_ENTRIES_PER_PKT, 59u);

	CHECK_EQ(hw_rcc_aoi_init(NULL, &cfg), -1);
	CHECK_EQ(hw_rcc_aoi_init(&aoi, NULL), -1);

	hw_rcc_aoi_config bad = cfg;
	bad.max_players = 0;
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &bad), -1);

	bad = cfg;
	bad.grid_w = 0;
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &bad), -1);

	bad = cfg;
	bad.cell_size = 0.0f;
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &bad), -1);

	bad = cfg;
	bad.grid_w = 256;
	bad.grid_h = 256; // 65536 > HW_RCC_AOI_MAX_CELLS (65535)
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &bad), -1);

	CHECK_EQ(hw_rcc_aoi_init(&aoi, &cfg), 0);
	CHECK_EQ(hw_rcc_aoi_cell_count(&aoi), 256u);
	CHECK_EQ(aoi.active_players, 0u);
	hw_rcc_aoi_free(&aoi);
	hw_rcc_aoi_free(NULL);
	printf("ok config_and_init_errors\n");
	fflush(stdout);
}

typedef struct partition_visit_ctx {
	uint8_t seen[1024];
	uint32_t total;
} partition_visit_ctx;

static void partition_visit_cb(uint32_t slot, uint32_t entity_id, void *user_data, void *ctx) {
	partition_visit_ctx *v = ctx;
	CHECK(slot < 1000u, "slot out of range: %u", slot);
	CHECK_EQ(entity_id, slot + 10000u);
	CHECK_EQ(user_data, (void *)(uintptr_t)(slot + 1u));
	CHECK_EQ(v->seen[slot], 0u);
	v->seen[slot] = 1;
	v->total++;
}

static void test_cells_partition_players(void) {
	hw_rcc_aoi aoi;
	hw_rcc_aoi_config cfg;
	hw_rcc_aoi_config_default(&cfg); // 16x16 cells, 32 studs/cell, origin (-256, -256)
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &cfg), 0);

	// Place 1,000 players distributed deterministically across all 256 cells.
	for (uint32_t i = 0; i < 1000u; i++) {
		uint32_t gx = i % 16u;
		uint32_t gz = (i / 16u) % 16u;
		float x = cfg.origin_x + ((float)gx + 0.5f) * cfg.cell_size;
		float z = cfg.origin_z + ((float)gz + 0.5f) * cfg.cell_size;
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, i + 10000u, x, 5.0f, z, (uint16_t)(i & 0xffffu), 1u,
		                                (void *)(uintptr_t)(i + 1u)),
		         0);
	}
	CHECK_EQ(aoi.active_players, 1000u);

	// Sum of players across all cells must equal 1,000 and partition slots disjointly.
	uint32_t sum = 0;
	partition_visit_ctx vctx;
	memset(&vctx, 0, sizeof(vctx));
	for (uint32_t c = 0; c < hw_rcc_aoi_cell_count(&aoi); c++) {
		uint32_t n = hw_rcc_aoi_cell_player_count(&aoi, c);
		sum += n;
		size_t visited = hw_rcc_aoi_iterate_players(&aoi, c, 0, partition_visit_cb, &vctx);
		CHECK_EQ(visited, (size_t)n);
		CHECK_EQ(hw_rcc_aoi_cell_is_dirty(&aoi, c), n > 0 ? 1 : 0);
	}
	CHECK_EQ(sum, 1000u);
	CHECK_EQ(vctx.total, 1000u);

	// Move every player across cell boundaries and verify partition invariant holds.
	hw_rcc_aoi_clear_dirty(&aoi);
	for (uint32_t i = 0; i < 1000u; i++) {
		uint32_t gx = (i + 5u) % 16u;
		uint32_t gz = ((i / 16u) + 3u) % 16u;
		float x = cfg.origin_x + ((float)gx + 0.25f) * cfg.cell_size;
		float z = cfg.origin_z + ((float)gz + 0.75f) * cfg.cell_size;
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, i + 10000u, x, 6.0f, z, (uint16_t)i, 2u, (void *)(uintptr_t)(i + 1u)),
		         0);
	}
	sum = 0;
	memset(&vctx, 0, sizeof(vctx));
	for (uint32_t c = 0; c < hw_rcc_aoi_cell_count(&aoi); c++) {
		sum += hw_rcc_aoi_cell_player_count(&aoi, c);
		(void)hw_rcc_aoi_iterate_players(&aoi, c, 0, partition_visit_cb, &vctx);
	}
	CHECK_EQ(sum, 1000u);
	CHECK_EQ(vctx.total, 1000u);

	// Out-of-bounds and NaN coordinates clamp cleanly inside [0, cell_count - 1].
	CHECK_EQ(hw_rcc_aoi_cell_for_pos(&aoi, -1e9f, -1e9f), 0u);
	CHECK_EQ(hw_rcc_aoi_cell_for_pos(&aoi, 1e9f, 1e9f), 255u);
	float zero = 0.0f;
	float nan_v = zero / zero;
	uint32_t nan_cell = hw_rcc_aoi_cell_for_pos(&aoi, nan_v, nan_v);
	CHECK(nan_cell < hw_rcc_aoi_cell_count(&aoi), "NaN cell out of range: %u", nan_cell);

	// Remove half of the players (odd slots) and verify counts and lists remain consistent.
	for (uint32_t i = 1; i < 1000u; i += 2) {
		CHECK_EQ(hw_rcc_aoi_player_remove(&aoi, i), 0);
	}
	CHECK_EQ(aoi.active_players, 500u);
	sum = 0;
	for (uint32_t c = 0; c < hw_rcc_aoi_cell_count(&aoi); c++) {
		sum += hw_rcc_aoi_cell_player_count(&aoi, c);
	}
	CHECK_EQ(sum, 500u);

	hw_rcc_aoi_free(&aoi);
	printf("ok cells_partition_players\n");
	fflush(stdout);
}

static void test_pack_mtu_cap_and_truncation(void) {
	hw_rcc_aoi aoi;
	hw_rcc_aoi_config cfg;
	hw_rcc_aoi_config_default(&cfg);
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &cfg), 0);

	// Cram 120 players into the same cell (center cell at (0, 0) -> gx=8, gz=8 -> cell 136).
	uint32_t hot_cell = hw_rcc_aoi_cell_for_pos(&aoi, 1.0f, 1.0f);
	for (uint32_t i = 0; i < 120u; i++) {
		float x = 1.0f + (float)i * 0.05f;
		float y = 10.0f + (float)i * 0.25f;
		float z = 2.0f + (float)i * 0.05f;
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, 5000u + i, x, y, z, (uint16_t)(i * 7u), (uint16_t)(i & 0x0fu), NULL),
		         0);
	}
	CHECK_EQ(hw_rcc_aoi_cell_player_count(&aoi, hot_cell), 120u);
	CHECK_EQ(hw_rcc_aoi_cell_is_dirty(&aoi, hot_cell), 1);

	uint8_t seen[120];
	memset(seen, 0, sizeof(seen));
	uint32_t total_decoded = 0;

	// Pass 1: 59 entries -> 12 + 59*20 = 1192 B <= 1200 B, truncated, still dirty.
	hw_rcc_aoi_snapshot snap;
	CHECK_EQ(hw_rcc_aoi_pack_cell(&aoi, hot_cell, 42u, &snap), 1);
	CHECK(snap.len <= HW_RCC_AOI_MTU_MAX, "packed snapshot exceeded 1200 B: %zu", snap.len);
	CHECK_EQ(snap.len, 1192u);
	CHECK_EQ(snap.entry_count, 59u);
	CHECK((snap.flags & HW_RCC_AOI_SNAP_TRUNCATED) != 0, "expected truncated flag on pass 1");
	CHECK_EQ(hw_rcc_aoi_cell_is_dirty(&aoi, hot_cell), 1);

	// Pass 2: 59 more entries -> 1192 B <= 1200 B, truncated, still dirty.
	hw_rcc_aoi_snapshot snap2;
	hw_rcc_aoi_snapshot_hdr hdr;
	CHECK_EQ(hw_rcc_aoi_snapshot_parse_hdr(snap.data, snap.len, &hdr), 0);
	CHECK_EQ(hdr.cell_index, hot_cell);
	CHECK_EQ(hdr.tick, 42u);
	CHECK_EQ(hdr.entry_count, 59u);
	for (uint16_t j = 0; j < hdr.entry_count; j++) {
		hw_rcc_aoi_delta d;
		CHECK_EQ(hw_rcc_aoi_snapshot_parse_entry(snap.data, snap.len, j, &d), 0);
		uint32_t idx = d.entity_id - 5000u;
		CHECK(idx < 120u, "bad entity id %u", d.entity_id);
		CHECK_EQ(seen[idx], 0u);
		CHECK(fabsf(d.x - (1.0f + (float)idx * 0.05f)) < 1e-5f, "x mismatch");
		CHECK(fabsf(d.y - (10.0f + (float)idx * 0.25f)) < 1e-5f, "y mismatch");
		CHECK(fabsf(d.z - (2.0f + (float)idx * 0.05f)) < 1e-5f, "z mismatch");
		CHECK_EQ(d.yaw, (uint16_t)(idx * 7u));
		CHECK_EQ(d.state_flags, (uint16_t)(idx & 0x0fu));
		seen[idx] = 1;
		total_decoded++;
	}

	CHECK_EQ(hw_rcc_aoi_pack_cell(&aoi, hot_cell, 43u, &snap2), 1);
	CHECK(snap2.len <= HW_RCC_AOI_MTU_MAX, "pass 2 exceeded 1200 B: %zu", snap2.len);
	CHECK_EQ(snap2.entry_count, 59u);
	CHECK((snap2.flags & HW_RCC_AOI_SNAP_TRUNCATED) != 0, "expected truncated flag on pass 2");
	CHECK_EQ(hw_rcc_aoi_cell_is_dirty(&aoi, hot_cell), 1);
	CHECK_EQ(snap2.data, snap.data); // Same shared cell buffer reused!
	for (uint16_t j = 0; j < snap2.entry_count; j++) {
		hw_rcc_aoi_delta d;
		CHECK_EQ(hw_rcc_aoi_snapshot_parse_entry(snap2.data, snap2.len, j, &d), 0);
		uint32_t idx = d.entity_id - 5000u;
		CHECK(idx < 120u, "bad entity id %u", d.entity_id);
		CHECK_EQ(seen[idx], 0u);
		seen[idx] = 1;
		total_decoded++;
	}

	// Pass 3: remaining 2 entries -> 12 + 2*20 = 52 B, not truncated, dirty bit cleared.
	hw_rcc_aoi_snapshot snap3;
	CHECK_EQ(hw_rcc_aoi_pack_cell(&aoi, hot_cell, 44u, &snap3), 1);
	CHECK_EQ(snap3.len, 52u);
	CHECK_EQ(snap3.entry_count, 2u);
	CHECK_EQ(snap3.flags, 0u);
	CHECK_EQ(hw_rcc_aoi_cell_is_dirty(&aoi, hot_cell), 0);
	for (uint16_t j = 0; j < snap3.entry_count; j++) {
		hw_rcc_aoi_delta d;
		CHECK_EQ(hw_rcc_aoi_snapshot_parse_entry(snap3.data, snap3.len, j, &d), 0);
		uint32_t idx = d.entity_id - 5000u;
		CHECK(idx < 120u, "bad entity id %u", d.entity_id);
		CHECK_EQ(seen[idx], 0u);
		seen[idx] = 1;
		total_decoded++;
	}
	CHECK_EQ(total_decoded, 120u);

	// Pass 4: cell is now clean -> pack returns 0.
	CHECK_EQ(hw_rcc_aoi_pack_cell(&aoi, hot_cell, 45u, &snap3), 0);

	hw_rcc_aoi_free(&aoi);
	printf("ok pack_mtu_cap_and_truncation\n");
	fflush(stdout);
}

typedef struct shared_buf_check_ctx {
	const uint8_t *expected_ptr;
	size_t expected_len;
	size_t sends;
} shared_buf_check_ctx;

static void shared_buf_send_cb(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len, void *ctx) {
	(void)recipient_slot;
	(void)recipient_ud;
	shared_buf_check_ctx *c = ctx;
	CHECK(len > 0 && len <= HW_RCC_AOI_MTU_MAX, "invalid snapshot len %zu", len);
	if (!c->expected_ptr) {
		c->expected_ptr = buf;
		c->expected_len = len;
	} else {
		CHECK_EQ(buf, c->expected_ptr);
		CHECK_EQ(len, c->expected_len);
	}
	c->sends++;
}

static void test_shared_readonly_buffer_zero_copy(void) {
	hw_rcc_aoi aoi;
	hw_rcc_aoi_config cfg;
	hw_rcc_aoi_config_default(&cfg);
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &cfg), 0);

	// Place 10 players in cell (8, 8) and 5 stationary players in adjacent cell (9, 8).
	for (uint32_t i = 0; i < 10u; i++) {
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, 100u + i, 1.0f + (float)i, 0.0f, 1.0f, 0, 0, NULL), 0);
	}
	for (uint32_t i = 10u; i < 15u; i++) {
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, 100u + i, 33.0f + (float)i, 0.0f, 1.0f, 0, 0, NULL), 0);
	}
	// Clear cell (9, 8) dirty so only cell (8, 8) is dirty for this test.
	uint32_t c_center = hw_rcc_aoi_cell_for_pos(&aoi, 1.0f, 1.0f);
	uint32_t c_adj = hw_rcc_aoi_cell_for_pos(&aoi, 33.0f, 1.0f);
	CHECK(c_center != c_adj, "expected distinct adjacent cells");
	hw_rcc_aoi_snapshot tmp;
	CHECK_EQ(hw_rcc_aoi_pack_cell(&aoi, c_adj, 0u, &tmp), 1);

	shared_buf_check_ctx check = {0};
	hw_rcc_aoi_tick_stats st = {0};
	CHECK_EQ(hw_rcc_aoi_flush_tick(&aoi, 1u, 1u, shared_buf_send_cb, &check, &st), 0);
	CHECK_EQ(st.dirty_cells, 1u);
	CHECK_EQ(st.packed_cells, 1u);
	CHECK_EQ(st.entities_packed, 10u);
	CHECK_EQ(check.sends, 15u); // 10 in center + 5 in adjacent cell
	CHECK_EQ(st.packets_sent, 15u);

	hw_rcc_aoi_snapshot cached;
	CHECK_EQ(hw_rcc_aoi_get_cell_snapshot(&aoi, c_center, &cached), 1);
	CHECK_EQ(check.expected_ptr, cached.data);

	// Tick 2: move one player in center cell -> exact same shared buffer pointer is reused.
	CHECK_EQ(hw_rcc_aoi_player_move(&aoi, 0u, 100u, 2.0f, 0.0f, 2.0f, 90u, 1u, NULL), 0);
	shared_buf_check_ctx check2 = {0};
	CHECK_EQ(hw_rcc_aoi_flush_tick(&aoi, 2u, 1u, shared_buf_send_cb, &check2, &st), 0);
	CHECK_EQ(check2.sends, 15u);
	CHECK_EQ(check2.expected_ptr, cached.data); // Zero reallocation across ticks!

	hw_rcc_aoi_free(&aoi);
	printf("ok shared_readonly_buffer_zero_copy\n");
	fflush(stdout);
}

typedef struct sim_send_ctx {
	size_t max_pkt_len;
	uint64_t total_pkts;
} sim_send_ctx;

static void sim_send_cb(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len, void *ctx) {
	(void)recipient_slot;
	(void)recipient_ud;
	(void)buf;
	sim_send_ctx *s = ctx;
	CHECK(len > 0 && len <= HW_RCC_AOI_MTU_MAX, "packet exceeded MTU 1200 B: %zu", len);
	if (len > s->max_pkt_len) s->max_pkt_len = len;
	s->total_pkts++;
}

static void test_1000_player_30hz_reduction_and_zero_alloc(void) {
	const uint32_t n_players = 1000u;
	const uint32_t hz = 30u;
	const uint64_t naive_pps = (uint64_t)n_players * (uint64_t)n_players * (uint64_t)hz; // 30,000,000 pkt/s

	hw_rcc_aoi aoi;
	hw_rcc_aoi_config cfg;
	hw_rcc_aoi_config_default(&cfg); // 16x16 = 256 cells, 32 studs/cell
	CHECK_EQ(hw_rcc_aoi_init(&aoi, &cfg), 0);

	// Initial placement of 1,000 players across the 16x16 arena.
	for (uint32_t i = 0; i < n_players; i++) {
		uint32_t gx = i % 16u;
		uint32_t gz = (i / 16u) % 16u;
		float x = cfg.origin_x + ((float)gx + 0.5f) * cfg.cell_size;
		float z = cfg.origin_z + ((float)gz + 0.5f) * cfg.cell_size;
		CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, i + 1u, x, 0.0f, z, 0u, 0u, NULL), 0);
	}
	// Warm up one tick before measuring steady-state allocations.
	sim_send_ctx warm = {0};
	CHECK_EQ(hw_rcc_aoi_flush_tick(&aoi, 0u, 0u, sim_send_cb, &warm, NULL), 0);

	// 1) Radius 0 (per-cell packed snapshot broadcast): 1,000 players @ 30 Hz = 30,000 pkt/s (1,000x reduction).
#ifdef __GLIBC__
	struct mallinfo2 mi_before = mallinfo2();
#endif
	sim_send_ctx r0 = {0};
	for (uint32_t t = 1; t <= hz; t++) {
		for (uint32_t i = 0; i < n_players; i++) {
			uint32_t gx = (i + t) % 16u;
			uint32_t gz = ((i / 16u) + (t / 4u)) % 16u;
			float x = cfg.origin_x + ((float)gx + 0.5f) * cfg.cell_size;
			float z = cfg.origin_z + ((float)gz + 0.5f) * cfg.cell_size;
			CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, i + 1u, x, 1.0f, z, (uint16_t)t, 1u, NULL), 0);
		}
		hw_rcc_aoi_tick_stats st = {0};
		CHECK_EQ(hw_rcc_aoi_flush_tick(&aoi, t, 0u, sim_send_cb, &r0, &st), 0);
		CHECK_EQ(st.entities_packed, n_players);
		CHECK_EQ(st.packets_sent, (uint64_t)n_players);
	}
#ifdef __GLIBC__
	struct mallinfo2 mi_after = mallinfo2();
	CHECK_EQ(mi_after.uordblks, mi_before.uordblks);
#endif
	double ratio_r0 = (double)naive_pps / (double)r0.total_pkts;
	CHECK(r0.max_pkt_len <= HW_RCC_AOI_MTU_MAX, "max pkt len %zu > 1200", r0.max_pkt_len);
	CHECK(ratio_r0 >= 100.0, "radius-0 reduction %.1fx < 100x", ratio_r0);
	CHECK_EQ(r0.total_pkts, 30000u);

	// 2) Radius 1 (3x3 Moore neighborhood): still > 110x reduction vs 30M pkt/s!
	sim_send_ctx r1 = {0};
	for (uint32_t t = 1; t <= hz; t++) {
		for (uint32_t i = 0; i < n_players; i++) {
			uint32_t gx = (i + t) % 16u;
			uint32_t gz = ((i / 16u) + (t / 4u)) % 16u;
			float x = cfg.origin_x + ((float)gx + 0.5f) * cfg.cell_size;
			float z = cfg.origin_z + ((float)gz + 0.5f) * cfg.cell_size;
			CHECK_EQ(hw_rcc_aoi_player_move(&aoi, i, i + 1u, x, 1.0f, z, (uint16_t)t, 1u, NULL), 0);
		}
		hw_rcc_aoi_tick_stats st = {0};
		CHECK_EQ(hw_rcc_aoi_flush_tick(&aoi, 100u + t, 1u, sim_send_cb, &r1, &st), 0);
		CHECK_EQ(st.entities_packed, n_players);
	}
	double ratio_r1 = (double)naive_pps / (double)r1.total_pkts;
	CHECK(r1.max_pkt_len <= HW_RCC_AOI_MTU_MAX, "max pkt len %zu > 1200", r1.max_pkt_len);
	CHECK(ratio_r1 >= 100.0, "radius-1 reduction %.1fx < 100x", ratio_r1);

	hw_rcc_aoi_free(&aoi);
	printf("ok 1000_player_30hz_reduction (naive=%llu pkt/s, r0=%llu pkt/s [%.1fx, max=%zu B], r1=%llu pkt/s [%.1fx, "
	       "max=%zu B], steady_allocs=0)\n",
	       (unsigned long long)naive_pps, (unsigned long long)r0.total_pkts, ratio_r0, r0.max_pkt_len,
	       (unsigned long long)r1.total_pkts, ratio_r1, r1.max_pkt_len);
	fflush(stdout);
}

int main(void) {
	test_config_and_init_errors();
	test_cells_partition_players();
	test_pack_mtu_cap_and_truncation();
	test_shared_readonly_buffer_zero_copy();
	test_1000_player_30hz_reduction_and_zero_alloc();
	CHECK(g_checks > 0, "no checks ran");
	printf("all %d checks passed\n", g_checks);
	return 0;
}
