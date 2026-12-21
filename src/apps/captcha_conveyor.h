/*
 * src/apps/captcha_conveyor.h - passive, rate-controlled background conveyor belt for private
 * captcha tiles and challenges.
 *
 * The conveyor pre-generates tiles on a paced background schedule into a process-private bounded
 * ring buffer with low/high watermarks. Callers pop ready tiles on demand (never triggering
 * on-demand generation), addressed only by single-use opaque random handles whose underlying seeds
 * are never exposed.
 *
 * Thread safety: every public function is safe to call from any thread once hw_captcha_conveyor_new
 * returns and before hw_captcha_conveyor_free is called.
 */
#ifndef HOLYWISP_APPS_CAPTCHA_CONVEYOR_H
#define HOLYWISP_APPS_CAPTCHA_CONVEYOR_H

#include <stddef.h>
#include <stdint.h>

#define HW_CAPTCHA_HANDLE_BYTES           16
#define HW_CAPTCHA_HANDLE_HEX_LEN         (HW_CAPTCHA_HANDLE_BYTES * 2)
#define HW_CAPTCHA_DEFAULT_CAPACITY       512
#define HW_CAPTCHA_DEFAULT_HIGH_WATERMARK 384
#define HW_CAPTCHA_DEFAULT_LOW_WATERMARK  128
#define HW_CAPTCHA_DEFAULT_RATE_PER_CORE  200.0
#define HW_CAPTCHA_DEFAULT_IDLE_RATE      4.0
#define HW_CAPTCHA_DEFAULT_IDLE_DECAY_MS  2000
#define HW_CAPTCHA_DEFAULT_TTL_MS         120000
#define HW_CAPTCHA_DEFAULT_TILE_DIM       16
#define HW_CAPTCHA_MAX_RAM_BYTES          (128u * 1024u * 1024u)
#define HW_CAPTCHA_DEFAULT_MAX_RAM_BYTES  (96u * 1024u * 1024u)
#define HW_CAPTCHA_MAX_THREADS            1

typedef struct hw_captcha_conveyor hw_captcha_conveyor;

typedef struct hw_captcha_handle {
	uint8_t bytes[HW_CAPTCHA_HANDLE_BYTES];
} hw_captcha_handle;

typedef enum hw_captcha_conveyor_mode {
	HW_CAPTCHA_MODE_IDLE = 0,
	HW_CAPTCHA_MODE_RAMPING = 1,
	HW_CAPTCHA_MODE_ACTIVE = 2
} hw_captcha_conveyor_mode;

// Client/service-safe tile payload popped from the conveyor. The tile's generation seed and
// internal ring slot are never stored here or exposed outside the conveyor.
typedef struct hw_captcha_tile {
	hw_captcha_handle handle;
	uint8_t *data;
	size_t len;
	uint16_t width;
	uint16_t height;
	uint8_t class_id;
	uint8_t difficulty;
	uint64_t created_ms;
	uint64_t expires_ms;
} hw_captcha_tile;

// Optional custom producer callback. Given an internal 64-bit seed (never exposed to clients),
// fills out->data (malloc'd), out->len, out->width, out->height, out->class_id, and
// out->difficulty. Returns 0 on success or -1 on failure.
typedef int (*hw_captcha_produce_fn)(uint64_t seed, void *ctx, hw_captcha_tile *out);

typedef struct hw_captcha_conveyor_cfg {
	size_t capacity;
	size_t high_watermark;
	size_t low_watermark;
	size_t max_ram_bytes; // hard-clamped to <= HW_CAPTCHA_MAX_RAM_BYTES (128 MiB)
	double rate_per_core;
	int cores; // hard-clamped to 1 (single-thread / single-core invariant)
	double idle_rate;
	uint64_t idle_decay_ms;
	uint64_t ttl_ms;
	int start_idle;
	int use_seed;
	uint64_t seed;
	hw_captcha_produce_fn produce_fn;
	void *produce_ctx;
} hw_captcha_conveyor_cfg;

typedef struct hw_captcha_conveyor_stats_t {
	size_t pool_depth;
	size_t pool_capacity;
	size_t low_watermark;
	size_t high_watermark;
	size_t ram_bytes;
	size_t max_ram_bytes;
	int worker_threads;
	uint64_t generated_total;
	uint64_t served_total;
	uint64_t dropped_total;
	uint64_t expired_total;
	double current_rate;
	double measured_rate;
	double serve_rate;
	hw_captcha_conveyor_mode mode;
	int sleeping;
	int deterministic;
} hw_captcha_conveyor_stats_t;

// Populate cfg with the default watermarks, rates, and TTL.
void hw_captcha_conveyor_cfg_default(hw_captcha_conveyor_cfg *cfg);

// Create and start a background conveyor belt. If cfg is NULL, defaults are used.
// Reads HW_CAPTCHA_SEED from the environment when cfg->use_seed is 0.
// Returns NULL with errno set on failure.
hw_captcha_conveyor *hw_captcha_conveyor_new(const hw_captcha_conveyor_cfg *cfg);

// Stop the background worker, zeroize all private memory and secrets, and free the conveyor.
void hw_captcha_conveyor_free(hw_captcha_conveyor *c);

// Pop the next unexpired tile directly from the pre-generated pool. Never generates on demand.
// Returns 0 on success (caller owns out and must call hw_captcha_tile_clear), or -1 with errno
// set (EAGAIN when the pool is empty).
int hw_captcha_conveyor_pop(hw_captcha_conveyor *c, hw_captcha_tile *out);

// Reserve the next unexpired tile from the pool under a single-use opaque random handle.
// Returns 0 on success with *out_handle set, or -1 with errno set (EAGAIN when empty).
int hw_captcha_conveyor_reserve(hw_captcha_conveyor *c, hw_captcha_handle *out_handle);

// Claim and consume a single-use handle returned by hw_captcha_conveyor_reserve.
// The handle is immediately invalidated and zeroized; a second claim fails with ENOENT.
// Returns 0 on success (caller must call hw_captcha_tile_clear), or -1 with errno set.
int hw_captcha_conveyor_claim(hw_captcha_conveyor *c, hw_captcha_handle handle, hw_captcha_tile *out);

// Hint idle mode (1 = idle trickle unless demand appears, 0 = active demand-driven pacing).
void hw_captcha_conveyor_set_idle(hw_captcha_conveyor *c, int idle);

// Snapshot current conveyor statistics into out.
void hw_captcha_conveyor_stats(hw_captcha_conveyor *c, hw_captcha_conveyor_stats_t *out);

// Zeroize and release a tile returned by pop or claim.
void hw_captcha_tile_clear(hw_captcha_tile *tile);

// Format an opaque handle as lowercase hex (32 hex chars + NUL).
void hw_captcha_handle_hex(hw_captcha_handle h, char out[HW_CAPTCHA_HANDLE_HEX_LEN + 1]);

// Human-readable name for a conveyor mode ("idle", "ramping", "active").
const char *hw_captcha_mode_name(hw_captcha_conveyor_mode mode);

#endif
