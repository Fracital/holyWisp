/*
 * apps/rcc_rooms_aoi.c - 2D spatial Area-of-Interest (AOI) grid and delta snapshot packer.
 *
 * Pre-allocates flat slab arrays in hw_rcc_aoi_init() so steady-state player movement,
 * cell-boundary transitions, dirty-bitset scanning, <= 1200 B MTU snapshot packing, and
 * shared read-only fan-out perform zero heap allocations and zero per-player copies.
 */
#include "rcc_rooms_aoi.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

// ---- Little-endian & math helpers (no -lm dependency, no unaligned casts) ---------------------

static void put_u16_le(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)(v >> 8);
}

static void put_u32_le(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)(v >> 24);
}

static void put_f32_le(uint8_t *p, float v) {
	uint32_t bits = 0;
	memcpy(&bits, &v, sizeof(bits));
	put_u32_le(p, bits);
}

static uint16_t get_u16_le(const uint8_t *p) {
	return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

static uint32_t get_u32_le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float get_f32_le(const uint8_t *p) {
	uint32_t bits = get_u32_le(p);
	float v = 0.0f;
	memcpy(&v, &bits, sizeof(v));
	return v;
}

static int is_finite_f32(float v) {
	return (v - v) == 0.0f;
}

static int32_t floor_to_i32(float v) {
	if (!is_finite_f32(v)) {
		if (v > 0.0f) return INT32_MAX;
		if (v < 0.0f) return INT32_MIN;
		return 0; // NaN -> cell 0
	}
	if (v >= 2147483520.0f) return INT32_MAX;
	if (v <= -2147483648.0f) return INT32_MIN;
	int32_t i = (int32_t)v;
	return (v < (float)i) ? (i - 1) : i;
}

static uint32_t ctz64(uint64_t x) {
#if defined(__GNUC__) || defined(__clang__)
	return (uint32_t)__builtin_ctzll(x);
#else
	uint32_t n = 0;
	while ((x & 1u) == 0u) {
		x >>= 1;
		n++;
	}
	return n;
#endif
}

// ---- Dirty bitset & intrusive cell list helpers -----------------------------------------------

static void dirty_set(hw_rcc_aoi *aoi, uint32_t cell_idx) {
	aoi->dirty_bits[cell_idx >> 6] |= (UINT64_C(1) << (cell_idx & 63u));
}

static void dirty_clear(hw_rcc_aoi *aoi, uint32_t cell_idx) {
	aoi->dirty_bits[cell_idx >> 6] &= ~(UINT64_C(1) << (cell_idx & 63u));
}

static void cell_link_slot(hw_rcc_aoi *aoi, uint32_t cell_idx, uint32_t slot_idx) {
	hw_rcc_aoi_slot *s = &aoi->slots[slot_idx];
	uint32_t old_head = aoi->cell_head[cell_idx];
	s->cell_idx = cell_idx;
	s->prev_slot = HW_RCC_AOI_NONE;
	s->next_slot = old_head;
	if (old_head != HW_RCC_AOI_NONE) {
		aoi->slots[old_head].prev_slot = slot_idx;
	}
	aoi->cell_head[cell_idx] = slot_idx;
	aoi->cell_players[cell_idx]++;
}

static void cell_unlink_slot(hw_rcc_aoi *aoi, uint32_t slot_idx) {
	hw_rcc_aoi_slot *s = &aoi->slots[slot_idx];
	uint32_t cell_idx = s->cell_idx;
	if (cell_idx >= aoi->cell_count) {
		s->cell_idx = HW_RCC_AOI_NONE;
		s->prev_slot = HW_RCC_AOI_NONE;
		s->next_slot = HW_RCC_AOI_NONE;
		return;
	}

	if (s->prev_slot != HW_RCC_AOI_NONE) {
		aoi->slots[s->prev_slot].next_slot = s->next_slot;
	} else {
		aoi->cell_head[cell_idx] = s->next_slot;
	}
	if (s->next_slot != HW_RCC_AOI_NONE) {
		aoi->slots[s->next_slot].prev_slot = s->prev_slot;
	}
	if (aoi->cell_players[cell_idx] > 0) aoi->cell_players[cell_idx]--;
	s->cell_idx = HW_RCC_AOI_NONE;
	s->prev_slot = HW_RCC_AOI_NONE;
	s->next_slot = HW_RCC_AOI_NONE;
}

// ---- Public API -------------------------------------------------------------------------------

void hw_rcc_aoi_config_default(hw_rcc_aoi_config *cfg) {
	if (!cfg) return;
	cfg->max_players = HW_RCC_AOI_DEFAULT_MAX_PLAYERS;
	cfg->grid_w = HW_RCC_AOI_DEFAULT_GRID_W;
	cfg->grid_h = HW_RCC_AOI_DEFAULT_GRID_H;
	cfg->cell_size = HW_RCC_AOI_DEFAULT_CELL_SIZE;
	cfg->origin_x = HW_RCC_AOI_DEFAULT_ORIGIN_X;
	cfg->origin_z = HW_RCC_AOI_DEFAULT_ORIGIN_Z;
}

int hw_rcc_aoi_init(hw_rcc_aoi *aoi, const hw_rcc_aoi_config *cfg) {
	if (!aoi || !cfg) {
		errno = EINVAL;
		return -1;
	}
	if (cfg->max_players == 0 || cfg->grid_w == 0 || cfg->grid_h == 0 || !is_finite_f32(cfg->cell_size) ||
	    !(cfg->cell_size > 0.0f) || !is_finite_f32(cfg->origin_x) || !is_finite_f32(cfg->origin_z)) {
		errno = EINVAL;
		return -1;
	}
	float inv_cell_size = 1.0f / cfg->cell_size;
	if (!is_finite_f32(inv_cell_size) || !(inv_cell_size > 0.0f)) {
		errno = EINVAL;
		return -1;
	}
	uint64_t total_cells = (uint64_t)cfg->grid_w * (uint64_t)cfg->grid_h;
	if (total_cells == 0 || total_cells > HW_RCC_AOI_MAX_CELLS) {
		errno = EINVAL;
		return -1;
	}

	memset(aoi, 0, sizeof(*aoi));
	uint32_t cell_count = (uint32_t)total_cells;
	uint32_t dirty_words = (cell_count + 63u) >> 6;

	aoi->slots = calloc(cfg->max_players, sizeof(*aoi->slots));
	aoi->cell_head = malloc((size_t)cell_count * sizeof(*aoi->cell_head));
	aoi->cell_players = calloc(cell_count, sizeof(*aoi->cell_players));
	aoi->dirty_bits = calloc(dirty_words, sizeof(*aoi->dirty_bits));
	aoi->cell_bufs = calloc(cell_count, sizeof(*aoi->cell_bufs));

	if (!aoi->slots || !aoi->cell_head || !aoi->cell_players || !aoi->dirty_bits || !aoi->cell_bufs) {
		hw_rcc_aoi_free(aoi);
		errno = ENOMEM;
		return -1;
	}

	for (uint32_t i = 0; i < cfg->max_players; i++) {
		aoi->slots[i].cell_idx = HW_RCC_AOI_NONE;
		aoi->slots[i].prev_slot = HW_RCC_AOI_NONE;
		aoi->slots[i].next_slot = HW_RCC_AOI_NONE;
	}
	for (uint32_t i = 0; i < cell_count; i++) {
		aoi->cell_head[i] = HW_RCC_AOI_NONE;
	}

	aoi->max_players = cfg->max_players;
	aoi->grid_w = cfg->grid_w;
	aoi->grid_h = cfg->grid_h;
	aoi->cell_count = cell_count;
	aoi->dirty_words = dirty_words;
	aoi->cell_size = cfg->cell_size;
	aoi->inv_cell_size = inv_cell_size;
	aoi->origin_x = cfg->origin_x;
	aoi->origin_z = cfg->origin_z;
	return 0;
}

void hw_rcc_aoi_free(hw_rcc_aoi *aoi) {
	if (!aoi) return;
	free(aoi->slots);
	free(aoi->cell_head);
	free(aoi->cell_players);
	free(aoi->dirty_bits);
	free(aoi->cell_bufs);
	memset(aoi, 0, sizeof(*aoi));
}

uint32_t hw_rcc_aoi_cell_for_pos(const hw_rcc_aoi *aoi, float x, float z) {
	if (!aoi || aoi->cell_count == 0 || aoi->grid_w == 0 || aoi->grid_h == 0) return 0;
	// Guard against int32_t overflow when computing (x - origin_x) * inv_cell_size.
	float dx = x - aoi->origin_x;
	float dz = z - aoi->origin_z;
	int32_t cx = floor_to_i32(dx * aoi->inv_cell_size);
	int32_t cz = floor_to_i32(dz * aoi->inv_cell_size);
	if (cx < 0) cx = 0;
	if (cz < 0) cz = 0;
	if ((uint32_t)cx >= aoi->grid_w) cx = (int32_t)(aoi->grid_w - 1u);
	if ((uint32_t)cz >= aoi->grid_h) cz = (int32_t)(aoi->grid_h - 1u);
	return (uint32_t)cz * aoi->grid_w + (uint32_t)cx;
}

uint32_t hw_rcc_aoi_cell_count(const hw_rcc_aoi *aoi) {
	return aoi ? aoi->cell_count : 0;
}

uint32_t hw_rcc_aoi_cell_player_count(const hw_rcc_aoi *aoi, uint32_t cell_idx) {
	if (!aoi || !aoi->cell_players || cell_idx >= aoi->cell_count) return 0;
	return aoi->cell_players[cell_idx];
}

int hw_rcc_aoi_cell_is_dirty(const hw_rcc_aoi *aoi, uint32_t cell_idx) {
	if (!aoi || !aoi->dirty_bits || cell_idx >= aoi->cell_count) return 0;
	return (aoi->dirty_bits[cell_idx >> 6] & (UINT64_C(1) << (cell_idx & 63u))) != 0;
}

int hw_rcc_aoi_player_move(hw_rcc_aoi *aoi, uint32_t slot, uint32_t entity_id, float x, float y, float z, uint16_t yaw,
                           uint16_t state_flags, void *user_data) {
	if (!aoi || !aoi->slots || !aoi->cell_head || !aoi->cell_players || !aoi->dirty_bits || slot >= aoi->max_players ||
	    !is_finite_f32(x) || !is_finite_f32(y) || !is_finite_f32(z)) {
		errno = EINVAL;
		return -1;
	}

	uint32_t new_cell = hw_rcc_aoi_cell_for_pos(aoi, x, z);
	hw_rcc_aoi_slot *s = &aoi->slots[slot];

	if (!s->active) {
		s->active = 1;
		aoi->active_players++;
		cell_link_slot(aoi, new_cell, slot);
	} else if (s->cell_idx != new_cell) {
		uint32_t old_cell = s->cell_idx;
		cell_unlink_slot(aoi, slot);
		if (old_cell < aoi->cell_count) {
			if (aoi->cell_players[old_cell] == 0) {
				dirty_clear(aoi, old_cell);
			} else {
				dirty_set(aoi, old_cell);
			}
		}
		cell_link_slot(aoi, new_cell, slot);
	}

	s->entity_id = entity_id;
	s->x = x;
	s->y = y;
	s->z = z;
	s->yaw = yaw;
	s->state_flags = state_flags;
	s->user_data = user_data;
	s->dirty = 1;
	dirty_set(aoi, new_cell);
	return 0;
}

int hw_rcc_aoi_player_remove(hw_rcc_aoi *aoi, uint32_t slot) {
	if (!aoi || !aoi->slots || !aoi->cell_head || !aoi->cell_players || !aoi->dirty_bits || slot >= aoi->max_players) {
		errno = EINVAL;
		return -1;
	}
	hw_rcc_aoi_slot *s = &aoi->slots[slot];
	if (!s->active) return 0;

	uint32_t old_cell = s->cell_idx;
	cell_unlink_slot(aoi, slot);
	if (old_cell < aoi->cell_count) {
		if (aoi->cell_players[old_cell] == 0) {
			dirty_clear(aoi, old_cell);
		} else {
			dirty_set(aoi, old_cell);
		}
	}

	s->active = 0;
	s->dirty = 0;
	s->user_data = NULL;
	s->entity_id = 0;
	if (aoi->active_players > 0) aoi->active_players--;
	return 0;
}

uint32_t hw_rcc_aoi_next_dirty_cell(const hw_rcc_aoi *aoi, uint32_t start_cell) {
	if (!aoi || !aoi->dirty_bits || start_cell >= aoi->cell_count) return HW_RCC_AOI_NONE;

	uint32_t word_idx = start_cell >> 6;
	uint32_t bit_off = start_cell & 63u;
	uint64_t word = aoi->dirty_bits[word_idx] & (~UINT64_C(0) << bit_off);

	while (word == 0) {
		word_idx++;
		if (word_idx >= aoi->dirty_words) return HW_RCC_AOI_NONE;
		word = aoi->dirty_bits[word_idx];
	}

	uint32_t cell = (word_idx << 6) + ctz64(word);
	return (cell < aoi->cell_count) ? cell : HW_RCC_AOI_NONE;
}

void hw_rcc_aoi_clear_dirty(hw_rcc_aoi *aoi) {
	if (!aoi || !aoi->dirty_bits) return;
	memset(aoi->dirty_bits, 0, (size_t)aoi->dirty_words * sizeof(*aoi->dirty_bits));
}

int hw_rcc_aoi_pack_cell(hw_rcc_aoi *aoi, uint32_t cell_idx, uint32_t tick, hw_rcc_aoi_snapshot *out) {
	if (!aoi || !aoi->cell_bufs || !aoi->cell_head || !aoi->slots || !aoi->dirty_bits || cell_idx >= aoi->cell_count) {
		errno = EINVAL;
		return -1;
	}

	hw_rcc_aoi_cell_buf *cbuf = &aoi->cell_bufs[cell_idx];
	uint8_t *dst = cbuf->data;
	size_t off = HW_RCC_AOI_SNAP_HDR_BYTES;
	uint16_t count = 0;
	uint16_t flags = 0;
	uint32_t split_prev = HW_RCC_AOI_NONE;
	uint32_t split_head = HW_RCC_AOI_NONE;

	for (uint32_t idx = aoi->cell_head[cell_idx]; idx < aoi->max_players; idx = aoi->slots[idx].next_slot) {
		hw_rcc_aoi_slot *s = &aoi->slots[idx];
		if (!s->active || !s->dirty) continue;
		if (off + HW_RCC_AOI_SNAP_ENTRY_BYTES > HW_RCC_AOI_MTU_MAX) {
			flags |= HW_RCC_AOI_SNAP_TRUNCATED;
			split_head = idx;
			split_prev = s->prev_slot;
			break;
		}
		put_u32_le(dst + off, s->entity_id);
		put_f32_le(dst + off + 4, s->x);
		put_f32_le(dst + off + 8, s->y);
		put_f32_le(dst + off + 12, s->z);
		put_u16_le(dst + off + 16, s->yaw);
		put_u16_le(dst + off + 18, s->state_flags);
		off += HW_RCC_AOI_SNAP_ENTRY_BYTES;
		count++;
		s->dirty = 0;
	}

	// Rotate the packed prefix to the cell list tail when truncated so crowded cells drain
	// round-robin across ticks instead of starving entities near the tail forever.
	if ((flags & HW_RCC_AOI_SNAP_TRUNCATED) != 0 && split_prev != HW_RCC_AOI_NONE && split_head != HW_RCC_AOI_NONE) {
		uint32_t old_head = aoi->cell_head[cell_idx];
		if (old_head != HW_RCC_AOI_NONE && old_head != split_head) {
			uint32_t tail = split_head;
			while (aoi->slots[tail].next_slot < aoi->max_players) {
				tail = aoi->slots[tail].next_slot;
			}
			aoi->cell_head[cell_idx] = split_head;
			aoi->slots[split_head].prev_slot = HW_RCC_AOI_NONE;
			aoi->slots[split_prev].next_slot = HW_RCC_AOI_NONE;
			aoi->slots[tail].next_slot = old_head;
			aoi->slots[old_head].prev_slot = tail;
		}
	}

	if (count == 0) {
		cbuf->len = 0;
		cbuf->entry_count = 0;
		cbuf->tick = tick;
		cbuf->flags = 0;
		dirty_clear(aoi, cell_idx);
		if (out) memset(out, 0, sizeof(*out));
		return 0;
	}

	dst[0] = (uint8_t)HW_RCC_AOI_DGRAM_KIND;
	dst[1] = (uint8_t)HW_RCC_AOI_WIRE_VERSION;
	put_u16_le(dst + 2, (uint16_t)cell_idx);
	put_u32_le(dst + 4, tick);
	put_u16_le(dst + 8, count);
	put_u16_le(dst + 10, flags);

	cbuf->len = (uint16_t)off;
	cbuf->entry_count = count;
	cbuf->tick = tick;
	cbuf->flags = flags;

	// If all dirty entities in this cell fit in the 1200 B MTU buffer, clear the cell's dirty bit.
	// If truncated, keep the bit set so the remaining dirty entities drain on the next pass/tick.
	if ((flags & HW_RCC_AOI_SNAP_TRUNCATED) == 0) {
		dirty_clear(aoi, cell_idx);
	}

	if (out) {
		out->data = cbuf->data;
		out->len = cbuf->len;
		out->cell_idx = cell_idx;
		out->tick = tick;
		out->entry_count = count;
		out->flags = flags;
	}
	return 1;
}

int hw_rcc_aoi_get_cell_snapshot(const hw_rcc_aoi *aoi, uint32_t cell_idx, hw_rcc_aoi_snapshot *out) {
	if (!aoi || !aoi->cell_bufs || !out || cell_idx >= aoi->cell_count) {
		errno = EINVAL;
		return -1;
	}
	const hw_rcc_aoi_cell_buf *cbuf = &aoi->cell_bufs[cell_idx];
	if (cbuf->len == 0) {
		memset(out, 0, sizeof(*out));
		return 0;
	}
	out->data = cbuf->data;
	out->len = cbuf->len;
	out->cell_idx = cell_idx;
	out->tick = cbuf->tick;
	out->entry_count = cbuf->entry_count;
	out->flags = cbuf->flags;
	return 1;
}

size_t hw_rcc_aoi_iterate_players(const hw_rcc_aoi *aoi, uint32_t cell_idx, uint32_t radius, hw_rcc_aoi_player_cb cb,
                                  void *ctx) {
	if (!aoi || !aoi->cell_head || !aoi->slots || aoi->grid_w == 0 || aoi->grid_h == 0 ||
	    cell_idx >= aoi->cell_count) {
		return 0;
	}

	uint32_t cx = cell_idx % aoi->grid_w;
	uint32_t cz = cell_idx / aoi->grid_w;

	uint32_t x_min = (cx > radius) ? (cx - radius) : 0u;
	uint32_t x_max = (radius < (aoi->grid_w - 1u - cx)) ? (cx + radius) : (aoi->grid_w - 1u);
	uint32_t z_min = (cz > radius) ? (cz - radius) : 0u;
	uint32_t z_max = (radius < (aoi->grid_h - 1u - cz)) ? (cz + radius) : (aoi->grid_h - 1u);

	size_t visited = 0;
	for (uint32_t gz = z_min; gz <= z_max; gz++) {
		uint32_t row = gz * aoi->grid_w;
		for (uint32_t gx = x_min; gx <= x_max; gx++) {
			for (uint32_t sidx = aoi->cell_head[row + gx]; sidx < aoi->max_players;) {
				const hw_rcc_aoi_slot *s = &aoi->slots[sidx];
				uint32_t next_sidx = s->next_slot;
				if (cb) cb(sidx, s->entity_id, s->user_data, ctx);
				visited++;
				sidx = next_sidx;
			}
		}
	}
	return visited;
}

typedef struct aoi_fanout_ctx {
	hw_rcc_aoi_send_cb send_cb;
	void *send_ctx;
	const uint8_t *buf;
	size_t len;
	uint64_t packets;
	uint64_t bytes;
} aoi_fanout_ctx;

static void aoi_fanout_player_cb(uint32_t slot, uint32_t entity_id, void *user_data, void *ctx) {
	(void)entity_id;
	aoi_fanout_ctx *f = ctx;
	if (f->send_cb) f->send_cb(slot, user_data, f->buf, f->len, f->send_ctx);
	f->packets++;
	f->bytes += f->len;
}

int hw_rcc_aoi_flush_tick(hw_rcc_aoi *aoi, uint32_t tick, uint32_t radius, hw_rcc_aoi_send_cb send_cb, void *send_ctx,
                          hw_rcc_aoi_tick_stats *stats_out) {
	if (!aoi || !aoi->slots || !aoi->cell_head || !aoi->cell_bufs || !aoi->dirty_bits) {
		errno = EINVAL;
		return -1;
	}

	hw_rcc_aoi_tick_stats st;
	memset(&st, 0, sizeof(st));

	uint32_t cell = hw_rcc_aoi_next_dirty_cell(aoi, 0);
	while (cell != HW_RCC_AOI_NONE) {
		st.dirty_cells++;
		hw_rcc_aoi_snapshot snap;
		int rc = hw_rcc_aoi_pack_cell(aoi, cell, tick, &snap);
		if (rc < 0) return -1;
		if (rc > 0) {
			st.packed_cells++;
			st.entities_packed += snap.entry_count;
			if (snap.flags & HW_RCC_AOI_SNAP_TRUNCATED) st.truncated_cells++;

			aoi_fanout_ctx fctx = {
			    .send_cb = send_cb,
			    .send_ctx = send_ctx,
			    .buf = snap.data,
			    .len = snap.len,
			    .packets = 0,
			    .bytes = 0,
			};
			(void)hw_rcc_aoi_iterate_players(aoi, cell, radius, aoi_fanout_player_cb, &fctx);
			st.packets_sent += fctx.packets;
			st.bytes_sent += fctx.bytes;
		}
		if (cell >= aoi->cell_count - 1u) break;
		cell = hw_rcc_aoi_next_dirty_cell(aoi, cell + 1u);
	}

	if (stats_out) *stats_out = st;
	return 0;
}

int hw_rcc_aoi_snapshot_parse_hdr(const uint8_t *buf, size_t len, hw_rcc_aoi_snapshot_hdr *out) {
	if (!buf || !out || len < HW_RCC_AOI_SNAP_HDR_BYTES) {
		errno = EINVAL;
		return -1;
	}
	out->kind = buf[0];
	out->version = buf[1];
	out->cell_index = get_u16_le(buf + 2);
	out->tick = get_u32_le(buf + 4);
	out->entry_count = get_u16_le(buf + 8);
	out->flags = get_u16_le(buf + 10);

	if (out->kind != HW_RCC_AOI_DGRAM_KIND || out->version != HW_RCC_AOI_WIRE_VERSION) {
		errno = EPROTO;
		return -1;
	}
	size_t expected = HW_RCC_AOI_SNAP_HDR_BYTES + (size_t)out->entry_count * HW_RCC_AOI_SNAP_ENTRY_BYTES;
	if (expected > len || expected > HW_RCC_AOI_MTU_MAX) {
		errno = EPROTO;
		return -1;
	}
	return 0;
}

int hw_rcc_aoi_snapshot_parse_entry(const uint8_t *buf, size_t len, uint16_t index, hw_rcc_aoi_delta *out) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	hw_rcc_aoi_snapshot_hdr hdr;
	if (hw_rcc_aoi_snapshot_parse_hdr(buf, len, &hdr) != 0) return -1;
	if (index >= hdr.entry_count) {
		errno = EINVAL;
		return -1;
	}
	size_t off = HW_RCC_AOI_SNAP_HDR_BYTES + (size_t)index * HW_RCC_AOI_SNAP_ENTRY_BYTES;
	out->entity_id = get_u32_le(buf + off);
	out->x = get_f32_le(buf + off + 4);
	out->y = get_f32_le(buf + off + 8);
	out->z = get_f32_le(buf + off + 12);
	out->yaw = get_u16_le(buf + off + 16);
	out->state_flags = get_u16_le(buf + off + 18);
	return 0;
}
