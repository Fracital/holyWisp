/*
 * engine/lobby_orch.h - Per-worker budget-driven Roblox lobby orchestrator.
 *
 * Manages up to hundreds of thousands of concurrent game lobbies per worker at a fixed
 * tick rate (default 30 Hz = 33.333 ms period) under a strict per-worker CPU budget
 * (default 16 ms) with round-robin fairness and skip-on-overrun isolation so a single
 * heavy place can never starve the rest of the fleet.
 *
 * Key invariants:
 *   - Shared read-only place templates: N lobbies of the same game share ONE refcounted
 *     hw_lobby_template (parsed hw_rcc_place + compiled scripts), parsed once per distinct game.
 *   - Compact per-lobby mutable state: sizeof(hw_lobby) <= 2 KiB (actual: 128 B + ~40 B
 *     registry index overhead). Heavy subsystems (hw_rcc_aoi, script VM, physics world) are
 *     lazy-attached on demand so idle/warm lobbies stay well under the 2 KiB budget.
 *   - Allocation-free tick hot path: round-robin scheduling, AOI snapshot fan-out, and
 *     sendmmsg() UDP batching reuse per-worker scratch buffers with zero heap allocations.
 *
 * Threading:
 *   - hw_lobby_template_cache is thread-safe (internal mutex) and shared across workers.
 *   - hw_lobby_orch is owned by a single worker thread (and its hw_loop when attached).
 */
#ifndef HOLYWISP_ENGINE_LOBBY_ORCH_H
#define HOLYWISP_ENGINE_LOBBY_ORCH_H

#include "holywisp/loop.h"

#include "../apps/rcc_rooms.h"
#include "../apps/rcc_rooms_aoi.h"
#include "../server/knet_bridge.h"
#include "luau_roblox_api.h"
#include "luau_vm.h"
#include "physics.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Defaults & limits ------------------------------------------------------------------------

#define HW_LOBBY_DEFAULT_TICK_HZ             30u
#define HW_LOBBY_DEFAULT_BUDGET_MS           16u
#define HW_LOBBY_DEFAULT_PER_LOBBY_BUDGET_US 2000u
#define HW_LOBBY_DEFAULT_MAX_PER_WORKER      65536u
#define HW_LOBBY_DEFAULT_AOI_RADIUS          1u
#define HW_LOBBY_DEFAULT_MAX_SKIP_TICKS      8u
#define HW_LOBBY_MUTABLE_BUDGET_BYTES        2048u
#define HW_LOBBY_TEMPLATE_PATH_MAX           512u
#define HW_LOBBY_TX_BATCH_CAP                256u

enum hw_lobby_script_kind {
	HW_LOBBY_SCRIPT_SERVER = 0,
	HW_LOBBY_SCRIPT_LOCAL = 1,
	HW_LOBBY_SCRIPT_MODULE = 2
};

enum hw_lobby_flags {
	HW_LOBBY_F_ACTIVE = 1u << 0,
	HW_LOBBY_F_SCRIPTS = 1u << 1,
	HW_LOBBY_F_PHYSICS = 1u << 2,
	HW_LOBBY_F_AOI = 1u << 3
};

enum hw_lobby_state {
	HW_LOBBY_STATE_FREE = 0,
	HW_LOBBY_STATE_ACTIVE = 1,
	HW_LOBBY_STATE_BACKOFF = 2
};

// ---- Shared read-only place template cache ----------------------------------------------------

typedef struct hw_lobby_script_blob {
	char *name;
	uint8_t *bytecode;
	size_t len;
	int32_t instance_ref;
	int32_t parent_ref;
	uint8_t kind;
	uint8_t disabled;
	uint8_t auto_run;
} hw_lobby_script_blob;

// Immutable after load; refcount is guarded by the owning hw_lobby_template_cache mutex.
typedef struct hw_lobby_template {
	uint64_t game_id;
	char path[HW_LOBBY_TEMPLATE_PATH_MAX];
	hw_rcc_place place;
	int has_place;
	hw_lobby_script_blob *scripts;
	size_t script_count;
	size_t template_bytes;
	uint64_t parse_us;
	uint32_t refcount;
} hw_lobby_template;

// Optional custom place loader for tests or in-memory place sources.
// Must populate `out->place` (setting `out->has_place = 1`) and/or `out->scripts` and
// `out->template_bytes`. Return 0 on success, -1 on failure.
typedef int (*hw_lobby_template_loader_fn)(uint64_t game_id, const char *path, hw_lobby_template *out, void *ud);

// Optional script compiler hook invoked ONCE per script when a template is loaded.
// Allocates `*bc_out` via malloc() (owned by the template) and sets `*bc_len_out`.
// Return 0 on success, -1 on failure.
typedef int (*hw_lobby_script_compile_fn)(const char *name, const uint8_t *src, size_t src_len, uint8_t **bc_out,
                                          size_t *bc_len_out, void *ud);

typedef struct hw_lobby_template_cache_stats {
	uint64_t parse_count;
	uint64_t cache_hits;
	uint64_t cache_misses;
	size_t active_templates;
	size_t total_template_bytes;
} hw_lobby_template_cache_stats;

typedef struct hw_lobby_template_cache {
	pthread_mutex_t mu;
	char cache_dir[HW_LOBBY_TEMPLATE_PATH_MAX];
	hw_lobby_template **entries;
	size_t count;
	size_t cap;
	hw_lobby_template_loader_fn loader_fn;
	void *loader_ud;
	hw_lobby_script_compile_fn compile_fn;
	void *compile_ud;
	int evict_on_zero;
	uint64_t parse_count;
	uint64_t cache_hits;
	uint64_t cache_misses;
} hw_lobby_template_cache;

// Initialize a thread-safe shared place template cache. Returns 0 on success, -1 on error.
int hw_lobby_template_cache_init(hw_lobby_template_cache *cache, const char *cache_dir,
                                 hw_lobby_template_loader_fn loader_fn, void *loader_ud,
                                 hw_lobby_script_compile_fn compile_fn, void *compile_ud);

// Release all cached templates and destroy the mutex.
void hw_lobby_template_cache_free(hw_lobby_template_cache *cache);

// Acquire a refcounted read-only template for (game_id, path).
// Parses the place at most ONCE across all concurrent lobbies of the same game_id.
// Returns the shared read-only template pointer, or NULL on error (details in err).
const hw_lobby_template *hw_lobby_template_acquire(hw_lobby_template_cache *cache, uint64_t game_id, const char *path,
                                                   char *err, size_t err_cap);

// Release one reference acquired via hw_lobby_template_acquire().
void hw_lobby_template_release(hw_lobby_template_cache *cache, const hw_lobby_template *tmpl);

// Snapshot cache counters (thread-safe).
void hw_lobby_template_cache_stats_get(hw_lobby_template_cache *cache, hw_lobby_template_cache_stats *out);

// ---- Pluggable per-lobby engine drivers -------------------------------------------------------

typedef struct hw_lobby_script_ops {
	void *(*init)(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud);
	// Step scripts for `tick` with a per-lobby CPU budget `budget_us`.
	// Return 0 on normal completion, 1 if script budget was exceeded (triggers overrun backoff),
	// or -1 on non-fatal script error.
	int (*step)(void *state, const hw_lobby_template *tmpl, uint64_t tick, uint64_t dt_us, uint64_t budget_us,
	            void *ud);
	void (*destroy)(void *state, void *ud);
	size_t (*mem_bytes)(const void *state, void *ud);
	void *ud;
} hw_lobby_script_ops;

// Built-in sandboxed Luau script driver backed by src/engine/luau_vm.{h,c} and
// src/engine/luau_roblox_api.{h,c}. `cfg` (optional, non-owning) may point to a caller-owned
// hw_luau_config; pass NULL for defaults.
hw_lobby_script_ops hw_lobby_script_default_ops(const hw_luau_config *cfg);

typedef struct hw_lobby_physics_ops {
	void *(*init)(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud);
	// Step deterministic physics for `tick` with fixed `dt_us`. Return 0 on ok, -1 on error.
	int (*step)(void *state, uint64_t tick, uint64_t dt_us, void *ud);
	void (*destroy)(void *state, void *ud);
	size_t (*mem_bytes)(const void *state, void *ud);
	void *ud;
} hw_lobby_physics_ops;

// Built-in deterministic physics driver backed by src/engine/physics.{h,c}.
// `cfg` (optional, non-owning) may point to a caller-owned hw_physics_config; pass NULL for
// compact per-lobby defaults (64 bodies, 256 hash buckets, 1/60 s fixed dt).
hw_lobby_physics_ops hw_lobby_physics_default_ops(const hw_physics_config *cfg);

// Peer descriptor optionally passed as `user_data` to hw_lobby_orch_lobby_move_player()
// when using the built-in knet_bridge or sendmmsg() UDP fan-out path.
typedef struct hw_lobby_peer_target {
	uint64_t conn_id;
	uint32_t stream_id;
	const struct sockaddr *addr;
	size_t addr_len;
} hw_lobby_peer_target;

typedef struct hw_lobby_transport_ops {
	int udp_fd;                        // >= 0: fan out via hw_knet_send_multi_peer_batch()
	hw_knet_bridge *bridge;            // non-NULL: fan out via hw_knet_bridge_send_to_conn()
	hw_rcc_aoi_send_cb custom_send_cb; // optional override (e.g. custom router or test sink)
	void *custom_send_ud;
} hw_lobby_transport_ops;

// ---- Mutable per-lobby state (strictly <= 2 KiB; 128 B flat slab slot) ------------------------

typedef struct hw_lobby {
	uint64_t lobby_id;
	uint64_t game_id;
	const hw_lobby_template *tmpl; // shared read-only, refcounted in template cache
	void *script_state;            // lazy; NULL when scripts disabled or idle
	void *physics_state;           // lazy; NULL when physics disabled or idle
	hw_rcc_aoi *aoi;               // lazy; NULL when 0 players
	void *user_data;
	uint64_t tick;
	uint64_t last_tick_us;
	uint64_t total_step_us;
	uint32_t last_step_us;
	uint32_t max_step_us;
	uint32_t overrun_count;
	uint32_t deferred_count;
	uint32_t ticks_run;
	uint32_t player_count;
	uint32_t max_players;
	uint32_t slot_index;
	uint32_t active_pos;
	uint16_t skip_ticks;
	uint16_t aoi_radius;
	uint16_t udp_port;
	uint8_t flags;
	uint8_t state;
} hw_lobby;

// ---- Orchestrator config, stats, and handle ---------------------------------------------------

typedef uint64_t (*hw_lobby_now_us_fn)(void *ud);

typedef struct hw_lobby_orch_config {
	uint32_t tick_hz;
	uint64_t tick_budget_us;
	uint64_t per_lobby_budget_us;
	uint32_t max_lobbies;
	uint32_t aoi_radius;
	uint16_t max_skip_ticks;
	char template_cache_dir[HW_LOBBY_TEMPLATE_PATH_MAX];
	hw_lobby_now_us_fn now_us_fn; // NULL -> hw_now_us()
	void *now_us_ud;
} hw_lobby_orch_config;

typedef struct hw_lobby_orch_stats {
	uint64_t ticks_total;
	uint64_t lobbies_stepped;
	uint64_t lobbies_deferred_budget;
	uint64_t lobbies_skipped_overrun;
	uint64_t lobby_overruns;
	uint64_t worker_budget_overruns;
	uint64_t last_tick_us;
	uint64_t max_tick_us;
	uint64_t aoi_packets_sent;
	uint64_t aoi_bytes_sent;
	uint32_t active_lobbies;
	uint32_t max_lobbies;
} hw_lobby_orch_stats;

typedef struct hw_lobby_id_entry hw_lobby_id_entry;

// Single-worker lobby orchestrator. Owned by one worker thread.
typedef struct hw_lobby_orch {
	hw_lobby_orch_config cfg;
	uint64_t tick_period_us;
	hw_lobby_template_cache *templates;
	hw_lobby_script_ops script_ops;
	hw_lobby_physics_ops physics_ops;
	hw_lobby_transport_ops transport_ops;

	// Flat pre-allocated lobby slab + dense active list + free stack + O(1) id hash map.
	hw_lobby *slots;
	uint32_t *active_slots;
	uint32_t *free_slots;
	hw_lobby_id_entry *id_map;
	uint32_t id_map_cap;
	uint32_t active_count;
	uint32_t free_top;
	uint32_t rr_cursor;

	// Reusable per-worker multi-peer sendmmsg() scratch buffer (zero per-tick allocs).
	hw_knet_peer_dgram tx_batch[HW_LOBBY_TX_BATCH_CAP];
	size_t tx_batch_len;

	// Optional hw_loop timer attachment.
	hw_loop *loop;
	hw_timer *tick_timer;

	hw_lobby_orch_stats stats;
} hw_lobby_orch;

// Populate `cfg` with defaults (30 Hz, 16 ms worker budget, 2 ms per-lobby budget, 65,536 max).
void hw_lobby_orch_config_default(hw_lobby_orch_config *cfg);

// Apply environment variable overrides to `cfg`:
//   HW_LOBBY_TICK_HZ             - fixed tick rate in Hz (1..240)
//   HW_LOBBY_BUDGET_MS           - per-worker tick budget in ms (integer or decimal)
//   HW_LOBBY_PER_LOBBY_BUDGET_US - per-lobby overrun budget in microseconds
//   HW_LOBBY_MAX_PER_WORKER      - max concurrent lobbies per worker
//   HW_LOBBY_TEMPLATE_CACHE_DIR  - template cache directory (alias: HW_LOBBY_TEMPLATE_CACHE_PATH)
//   HW_LOBBY_AOI_RADIUS          - default AOI cell fan-out radius (0..4)
void hw_lobby_orch_config_from_env(hw_lobby_orch_config *cfg);

// Initialize a worker's lobby orchestrator. Returns 0 on success, -1 on error (errno).
int hw_lobby_orch_init(hw_lobby_orch *orch, const hw_lobby_orch_config *cfg, hw_lobby_template_cache *templates,
                       const hw_lobby_script_ops *script_ops, const hw_lobby_physics_ops *physics_ops,
                       const hw_lobby_transport_ops *transport_ops);

// Destroy all active lobbies and release orchestrator buffers.
void hw_lobby_orch_free(hw_lobby_orch *orch);

// Attach/detach a repeating fixed-tick timer on `loop` at `cfg.tick_hz`.
int hw_lobby_orch_attach_loop(hw_lobby_orch *orch, hw_loop *loop);
void hw_lobby_orch_detach_loop(hw_lobby_orch *orch);

// Create a lobby on this worker, acquiring its shared read-only template for (game_id, place_path).
// Returns the lobby pointer or NULL on failure (full, duplicate lobby_id, or template load error).
hw_lobby *hw_lobby_orch_create_lobby(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t game_id, const char *place_path,
                                     uint32_t max_players, uint16_t udp_port, void *user_data, char *err,
                                     size_t err_cap);

// Destroy a lobby by id, freeing its lazy subsystems and releasing its template refcount.
// Returns 0 on success, -1 if not found.
int hw_lobby_orch_destroy_lobby(hw_lobby_orch *orch, uint64_t lobby_id);

// Execute a Luau snippet inside a live lobby's VM (lazy-initializing script_state if needed).
// Captures printed output into `out` and last error into `err`. Caller must serialize access
// with hw_lobby_orch_tick(). Returns 0 on success, -1 on error.
int hw_lobby_orch_exec_lua(hw_lobby_orch *orch, uint64_t lobby_id, const char *code, size_t code_len, char *out,
                           size_t out_cap, char *err, size_t err_cap);

// Optional callback invoked when a lobby's server Luau VM emits a replication mutation or
// RemoteEvent FireClient/FireAllClients call.
typedef void (*hw_lobby_mutation_fn)(void *ctx, uint64_t lobby_id, const char *kind, int32_t instance_ref,
                                     const char *class_name, const char *name, const char *prop_name,
                                     const char *value_str);

// Gameplay hooks for rcc_rooms.c to forward player lifecycle, movement, remote events, and tool
// activation into a lobby's live server Luau VM. Caller must serialize access with
// hw_lobby_orch_tick(). All return 0 on success, -1 on error.
int hw_lobby_orch_player_join(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *name);
int hw_lobby_orch_player_leave(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id);
int hw_lobby_orch_player_respawn(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id);
int hw_lobby_orch_player_chat(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *message);
int hw_lobby_orch_player_move(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, float x, float y, float z,
                              float yaw);
int hw_lobby_orch_fire_remote(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t remote_ref,
                              const char *remote_name, const char *args_json);
int hw_lobby_orch_remote_event(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *remote_name,
                               const char *args_json);
int hw_lobby_orch_invoke_remote_func(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t remote_ref,
                                     const char *remote_name, const char *args_json, char *out_json, size_t out_cap);
int hw_lobby_orch_invoke_remote(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *remote_name,
                                const char *args_json, char *out_json, size_t out_cap);
int hw_lobby_orch_fire_tool_activated(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t tool_ref,
                                      const char *tool_name);
int hw_lobby_orch_fire_click_detector(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t detector_ref,
                                      const char *detector_name);
int hw_lobby_orch_fire_proximity_prompt(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t prompt_ref,
                                        const char *prompt_name);
int hw_lobby_orch_set_mutation_cb(hw_lobby_orch *orch, uint64_t lobby_id, hw_lobby_mutation_fn cb, void *ctx);

// O(1) lookup by lobby_id. Returns NULL if not found.
hw_lobby *hw_lobby_orch_find(hw_lobby_orch *orch, uint64_t lobby_id);

// Lazy-initialize AOI grid for a lobby (optional custom config; NULL uses compact default sized
// to lobby->max_players). Returns 0 on success, -1 on error.
int hw_lobby_orch_lobby_enable_aoi(hw_lobby_orch *orch, hw_lobby *lobby, const hw_rcc_aoi_config *aoi_cfg);

// Move or place a player in a lobby's AOI grid (auto-enables AOI on first player if needed).
int hw_lobby_orch_lobby_move_player(hw_lobby_orch *orch, hw_lobby *lobby, uint32_t slot, uint32_t entity_id, float x,
                                    float y, float z, uint16_t yaw, uint16_t state_flags, void *peer_ud);

// Remove a player from a lobby's AOI grid.
int hw_lobby_orch_lobby_remove_player(hw_lobby_orch *orch, hw_lobby *lobby, uint32_t slot);

// Run one worker tick at monotonic timestamp `now_us` (pass 0 to read configured clock).
// Schedules lobbies round-robin within `cfg.tick_budget_us`, skipping overrunning lobbies
// without blocking neighbors. Returns the number of lobbies stepped in this tick.
uint32_t hw_lobby_orch_tick(hw_lobby_orch *orch, uint64_t now_us);

// Copy current orchestrator statistics into `*out`.
void hw_lobby_orch_stats_get(const hw_lobby_orch *orch, hw_lobby_orch_stats *out);

// Memory accounting diagnostics (for tests and capacity planning).
size_t hw_lobby_sizeof(void);
size_t hw_lobby_slot_overhead_bytes(const hw_lobby_orch *orch);
size_t hw_lobby_orch_mutable_bytes(const hw_lobby_orch *orch);

#ifdef __cplusplus
}
#endif

#endif // HOLYWISP_ENGINE_LOBBY_ORCH_H
