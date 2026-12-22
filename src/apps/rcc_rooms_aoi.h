/*
 * apps/rcc_rooms_aoi.h - 2D spatial Area-of-Interest (AOI) grid and delta snapshot packer
 * for 1,000+ player RCC game lobbies.
 *
 * Replaces O(N^2) all-to-all entity broadcast (1,000 players x 30 Hz x 1,000 = 30M pkt/s) with
 * per-cell delta snapshot packing into ONE shared read-only <= 1200 B MTU buffer per dirty cell
 * per tick (~30k pkt/s at radius 0, or <= 270k pkt/s at radius 1: 110x-1,000x reduction).
 *
 * Memory & allocation contract:
 *   - All slab arrays (player slots, intrusive per-cell lists, dirty cell bitset, and per-cell
 *     shared 1200 B snapshot buffers) are allocated ONCE in hw_rcc_aoi_init() and freed in
 *     hw_rcc_aoi_free().
 *   - Steady-state operations (move, remove, pack, iterate, flush_tick) perform ZERO heap
 *     allocations and ZERO per-player snapshot copies.
 *
 * Transport note (sendmmsg vs UDP_SEGMENT / GSO):
 *   - hw_rcc_aoi_flush_tick() hands the same read-only (buf, len) pointer to send_cb for every
 *     recipient in the cell's AOI neighborhood. For multi-destination fan-out across 1,000
 *     distinct client IP/ports, send_cb MUST batch into sendmmsg() (one struct mmsghdr per
 *     recipient). Do NOT use UDP_SEGMENT (GSO) for multi-peer fan-out: GSO only segments
 *     identical-size trailing-short packets to a SINGLE destination sockaddr (reserve GSO for
 *     multi-packet bursts to one upstream game server or a single-peer jumbo sender).
 *
 * Threading: owned by a single room's tick/worker thread, or guarded by the caller's room lock.
 */
#ifndef HOLYWISP_RCC_ROOMS_AOI_H
#define HOLYWISP_RCC_ROOMS_AOI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Maximum packed snapshot datagram size (matches RCC maxDatagramSize=1200 & QUIC MTU budget).
#define HW_RCC_AOI_MTU_MAX 1200u

// Sentinel index for an empty intrusive list link or unplaced player slot.
#define HW_RCC_AOI_NONE UINT32_MAX

// Wire format constants for packed cell delta snapshots (all integers little-endian).
// Header (12 bytes):
//   [0]      uint8_t  kind        (HW_RCC_AOI_DGRAM_KIND = 0x5D)
//   [1]      uint8_t  version     (HW_RCC_AOI_WIRE_VERSION = 1)
//   [2..3]   uint16_t cell_index
//   [4..7]   uint32_t tick
//   [8..9]   uint16_t entry_count
//   [10..11] uint16_t flags       (bit 0: HW_RCC_AOI_SNAP_TRUNCATED)
// Entry (20 bytes each, up to 59 entries per 1200 B MTU datagram = 1192 B):
//   [0..3]   uint32_t entity_id
//   [4..7]   float    x (IEEE-754 LE)
//   [8..11]  float    y (IEEE-754 LE)
//   [12..15] float    z (IEEE-754 LE)
//   [16..17] uint16_t yaw
//   [18..19] uint16_t state_flags
#define HW_RCC_AOI_DGRAM_KIND          0x5Du
#define HW_RCC_AOI_WIRE_VERSION        1u
#define HW_RCC_AOI_SNAP_HDR_BYTES      12u
#define HW_RCC_AOI_SNAP_ENTRY_BYTES    20u
#define HW_RCC_AOI_MAX_ENTRIES_PER_PKT ((HW_RCC_AOI_MTU_MAX - HW_RCC_AOI_SNAP_HDR_BYTES) / HW_RCC_AOI_SNAP_ENTRY_BYTES)

// Snapshot flags.
#define HW_RCC_AOI_SNAP_TRUNCATED 0x0001u

// Default grid configuration (16x16 = 256 cells, 32 studs/cell, centered at origin).
#define HW_RCC_AOI_DEFAULT_MAX_PLAYERS 1024u
#define HW_RCC_AOI_DEFAULT_GRID_W      16u
#define HW_RCC_AOI_DEFAULT_GRID_H      16u
#define HW_RCC_AOI_DEFAULT_CELL_SIZE   32.0f
#define HW_RCC_AOI_DEFAULT_ORIGIN_X    (-256.0f)
#define HW_RCC_AOI_DEFAULT_ORIGIN_Z    (-256.0f)

// Maximum grid cell count (cell_index is u16 on the wire).
#define HW_RCC_AOI_MAX_CELLS 65535u

typedef struct hw_rcc_aoi_config {
	uint32_t max_players; // Slab capacity for player slots (e.g. 1024+).
	uint32_t grid_w;      // Number of cells along X (>= 1).
	uint32_t grid_h;      // Number of cells along Z (>= 1); grid_w * grid_h <= HW_RCC_AOI_MAX_CELLS.
	float cell_size;      // World units per cell (> 0.0f).
	float origin_x;       // World X coordinate of cell (0, 0) min corner.
	float origin_z;       // World Z coordinate of cell (0, 0) min corner.
} hw_rcc_aoi_config;

// Intrusive per-player slot stored in a flat pre-allocated slab (48 bytes/slot).
typedef struct hw_rcc_aoi_slot {
	void *user_data;
	uint32_t entity_id;
	float x;
	float y;
	float z;
	uint32_t cell_idx;
	uint32_t prev_slot;
	uint32_t next_slot;
	uint16_t yaw;
	uint16_t state_flags;
	uint8_t active;
	uint8_t dirty;
} hw_rcc_aoi_slot;

// Pre-allocated shared read-only broadcast buffer owned per cell, reused across ticks.
typedef struct hw_rcc_aoi_cell_buf {
	uint8_t data[HW_RCC_AOI_MTU_MAX];
	uint32_t tick;
	uint16_t len;
	uint16_t entry_count;
	uint16_t flags;
} hw_rcc_aoi_cell_buf;

// Spatial AOI grid instance. Zero-initialize before hw_rcc_aoi_init().
typedef struct hw_rcc_aoi {
	uint32_t max_players;
	uint32_t active_players;
	uint32_t grid_w;
	uint32_t grid_h;
	uint32_t cell_count;
	uint32_t dirty_words;
	float cell_size;
	float inv_cell_size;
	float origin_x;
	float origin_z;
	hw_rcc_aoi_slot *slots;
	uint32_t *cell_head;
	uint32_t *cell_players;
	uint64_t *dirty_bits;
	hw_rcc_aoi_cell_buf *cell_bufs;
} hw_rcc_aoi;

// Read-only view of a packed cell snapshot (points directly into cell_bufs[cell_idx].data).
typedef struct hw_rcc_aoi_snapshot {
	const uint8_t *data;
	size_t len;
	uint32_t cell_idx;
	uint32_t tick;
	uint16_t entry_count;
	uint16_t flags;
} hw_rcc_aoi_snapshot;

// Decoded wire header and entry structs for receivers and tests.
typedef struct hw_rcc_aoi_snapshot_hdr {
	uint8_t kind;
	uint8_t version;
	uint16_t cell_index;
	uint32_t tick;
	uint16_t entry_count;
	uint16_t flags;
} hw_rcc_aoi_snapshot_hdr;

typedef struct hw_rcc_aoi_delta {
	uint32_t entity_id;
	float x;
	float y;
	float z;
	uint16_t yaw;
	uint16_t state_flags;
} hw_rcc_aoi_delta;

// Per-tick fan-out summary counters.
typedef struct hw_rcc_aoi_tick_stats {
	uint32_t dirty_cells;
	uint32_t packed_cells;
	uint32_t entities_packed;
	uint32_t truncated_cells;
	uint64_t packets_sent;
	uint64_t bytes_sent;
} hw_rcc_aoi_tick_stats;

// Callback invoked by hw_rcc_aoi_iterate_players() for each active player in the queried AOI.
typedef void (*hw_rcc_aoi_player_cb)(uint32_t slot, uint32_t entity_id, void *user_data, void *ctx);

// Callback invoked by hw_rcc_aoi_flush_tick() to fan out a shared read-only cell snapshot.
// buf/len remain valid until the next hw_rcc_aoi_pack_cell() on the same cell; callers should
// enqueue (recipient_ud, buf, len) into a sendmmsg() batch without copying per player.
typedef void (*hw_rcc_aoi_send_cb)(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len,
                                   void *ctx);

// Populate cfg with default 16x16 grid / 1024-player slab settings.
void hw_rcc_aoi_config_default(hw_rcc_aoi_config *cfg);

// Allocate all slab arrays once for a room's AOI grid. Returns 0 on success, -1 on error (errno).
int hw_rcc_aoi_init(hw_rcc_aoi *aoi, const hw_rcc_aoi_config *cfg);

// Release all slab arrays and zero the struct. Safe on NULL or already-freed aoi.
void hw_rcc_aoi_free(hw_rcc_aoi *aoi);

// Map world horizontal coordinates (x, z) to a clamped cell index in [0, cell_count - 1].
uint32_t hw_rcc_aoi_cell_for_pos(const hw_rcc_aoi *aoi, float x, float z);

// Return total cell count (grid_w * grid_h), or 0 if uninitialized.
uint32_t hw_rcc_aoi_cell_count(const hw_rcc_aoi *aoi);

// Return active player count currently partitioned into cell_idx (0 if out of range).
uint32_t hw_rcc_aoi_cell_player_count(const hw_rcc_aoi *aoi, uint32_t cell_idx);

// Return 1 if cell_idx has its dirty bit set for the current tick, else 0.
int hw_rcc_aoi_cell_is_dirty(const hw_rcc_aoi *aoi, uint32_t cell_idx);

// Place or move player `slot` to (x, y, z, yaw, state_flags) in O(1) with zero heap allocation.
// Automatically updates intrusive cell lists on cell transitions and marks dirty bitset.
// Returns 0 on success, -1 on invalid arguments.
int hw_rcc_aoi_player_move(hw_rcc_aoi *aoi, uint32_t slot, uint32_t entity_id, float x, float y, float z, uint16_t yaw,
                           uint16_t state_flags, void *user_data);

// Remove player `slot` from the grid in O(1) with zero heap allocation. Returns 0 or -1.
int hw_rcc_aoi_player_remove(hw_rcc_aoi *aoi, uint32_t slot);

// Return the next dirty cell index >= start_cell using bitset scan, or HW_RCC_AOI_NONE.
uint32_t hw_rcc_aoi_next_dirty_cell(const hw_rcc_aoi *aoi, uint32_t start_cell);

// Clear the entire dirty cell bitset (O(cell_count / 64)).
void hw_rcc_aoi_clear_dirty(hw_rcc_aoi *aoi);

// Pack dirty entities in cell_idx into cell_bufs[cell_idx] (shared read-only <= 1200 B buffer).
// Zero heap allocations. Clears packed slots' dirty flags; if all dirty slots fit, clears
// cell_idx's dirty bit, otherwise sets HW_RCC_AOI_SNAP_TRUNCATED and leaves the cell dirty.
// Returns 1 if a non-empty snapshot was packed into *out, 0 if no dirty entities, -1 on error.
int hw_rcc_aoi_pack_cell(hw_rcc_aoi *aoi, uint32_t cell_idx, uint32_t tick, hw_rcc_aoi_snapshot *out);

// Return the last packed read-only snapshot for cell_idx without repacking.
// Returns 1 if a non-empty snapshot exists, 0 if empty, -1 on invalid arguments.
int hw_rcc_aoi_get_cell_snapshot(const hw_rcc_aoi *aoi, uint32_t cell_idx, hw_rcc_aoi_snapshot *out);

// Iterate all active players in cell_idx and its (2*radius + 1) x (2*radius + 1) neighborhood.
// radius == 0 visits only cell_idx; radius == 1 visits the 3x3 Moore neighborhood.
// Returns the number of players visited.
size_t hw_rcc_aoi_iterate_players(const hw_rcc_aoi *aoi, uint32_t cell_idx, uint32_t radius, hw_rcc_aoi_player_cb cb,
                                  void *ctx);

// Single-call tick hook for rcc_rooms: walks all dirty cells, packs each into its shared
// read-only <= 1200 B buffer, and fans out the buffer pointer to all players in `radius` via
// send_cb (zero per-player copy, zero heap allocs). Returns 0 on success, -1 on error.
int hw_rcc_aoi_flush_tick(hw_rcc_aoi *aoi, uint32_t tick, uint32_t radius, hw_rcc_aoi_send_cb send_cb, void *send_ctx,
                          hw_rcc_aoi_tick_stats *stats_out);

// Wire decoding helpers for packed snapshots (bounds-checked, alignment-safe).
int hw_rcc_aoi_snapshot_parse_hdr(const uint8_t *buf, size_t len, hw_rcc_aoi_snapshot_hdr *out);
int hw_rcc_aoi_snapshot_parse_entry(const uint8_t *buf, size_t len, uint16_t index, hw_rcc_aoi_delta *out);

#ifdef __cplusplus
}
#endif

#endif // HOLYWISP_RCC_ROOMS_AOI_H
