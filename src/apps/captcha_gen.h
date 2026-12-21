/*
 * apps/captcha_gen.h - Procedural 3x3 captcha tile generator, atlas packer, and PNG encoder.
 *
 * Generates an unbounded, deterministic, private corpus of visual challenge tiles from 64-bit
 * seeds with zero on-disk image storage and zero external dependencies (no libm, no libpng).
 * A counter-based splitmix64 seed source lets a background conveyor belt mint fresh tiles
 * indefinitely with no collisions and no stored state.
 *
 * Threading:
 *   - hw_captcha_gen_next_seed() is thread-safe (atomic counter).
 *   - hw_captcha_gen_tile(), hw_captcha_gen_tile_class(), hw_captcha_gen_challenge(), and
 *     hw_captcha_gen_png() are pure/read-only on gen and safe to call concurrently once gen is
 *     configured.
 *   - hw_captcha_gen_set_match_count() and hw_captcha_gen_set_knobs() mutate gen; synchronize
 *     externally if called concurrently with generation.
 */
#ifndef HOLYWISP_CAPTCHA_GEN_H
#define HOLYWISP_CAPTCHA_GEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_CAPTCHA_MIN_TILE_SIZE     24u
#define HW_CAPTCHA_DEFAULT_TILE_SIZE 64u
#define HW_CAPTCHA_MAX_TILE_SIZE     256u
#define HW_CAPTCHA_DEFAULT_GRID_GAP  2u
#define HW_CAPTCHA_MAX_GRID_GAP      16u
#define HW_CAPTCHA_GRID_DIM          3u
#define HW_CAPTCHA_GRID_TILES        9u
#define HW_CAPTCHA_MATCH_AUTO        (-1)

typedef enum hw_captcha_class {
	HW_CAPTCHA_CLASS_CIRCLE = 0,
	HW_CAPTCHA_CLASS_RING,
	HW_CAPTCHA_CLASS_SQUARE,
	HW_CAPTCHA_CLASS_TRIANGLE,
	HW_CAPTCHA_CLASS_CROSS,
	HW_CAPTCHA_CLASS_ARC,
	HW_CAPTCHA_CLASS_BAR,
	HW_CAPTCHA_CLASS_DOT,
	HW_CAPTCHA_CLASS_COUNT
} hw_captcha_class;

typedef struct hw_captcha_gen_cfg {
	uint64_t secret;          // Server secret mixed into counter-based seeds.
	uint64_t counter_start;   // Starting counter value for hw_captcha_gen_next_seed().
	uint32_t tile_size;       // Tile width & height in px (0 -> 64; clamped to [24, 256]).
	uint32_t grid_gap;        // Pixel gap between 3x3 challenge tiles (clamped to [0, 16]).
	int match_count;          // Matches per 3x3 challenge: HW_CAPTCHA_MATCH_AUTO (-1) or 0..9.
	uint8_t decoy_similarity; // 0..100: probability of picking visually similar decoy classes.
	uint8_t contrast;         // 0..100: foreground/background contrast (0 -> default 70).
	uint8_t noise_level;      // 0..100: per-pixel grain intensity.
	uint8_t blur_passes;      // 0..3: separable box blur passes (0 -> default 1 unless blur_disable).
	uint8_t blur_disable;     // Non-zero to render crisp tiles with 0 blur passes.
} hw_captcha_gen_cfg;

typedef struct hw_captcha_gen hw_captcha_gen;

typedef struct hw_captcha_tile {
	uint64_t seed;
	hw_captcha_class label;
	uint8_t difficulty; // 0..100 estimated difficulty score.
	uint32_t width;
	uint32_t height;
	uint8_t *rgba;     // width * height * 4 bytes. Caller may pre-supply with rgba_cap set.
	size_t rgba_cap;   // Capacity of rgba buffer in bytes.
	uint8_t owns_rgba; // 1 if allocated by hw_captcha_gen_tile*, 0 if caller-supplied.
} hw_captcha_tile;

typedef struct hw_captcha_grid {
	uint64_t seed;
	hw_captcha_class query_class;
	uint32_t width;
	uint32_t height;
	uint32_t tile_size;
	uint32_t grid_gap;
	uint8_t *rgba; // width * height * 4 bytes. Caller may pre-supply with rgba_cap set.
	size_t rgba_cap;
	uint8_t owns_rgba;
	hw_captcha_class labels[HW_CAPTCHA_GRID_TILES];
	uint8_t difficulties[HW_CAPTCHA_GRID_TILES];
	uint64_t tile_seeds[HW_CAPTCHA_GRID_TILES];
	uint16_t match_mask; // Bit i (0..8) set iff labels[i] == query_class.
	uint8_t match_count; // Number of matching tiles (0..9).
	uint8_t match_indices[HW_CAPTCHA_GRID_TILES];
	uint8_t difficulty; // Aggregate challenge difficulty 0..100.
} hw_captcha_grid;

typedef struct hw_captcha_atlas_entry {
	uint64_t seed;
	hw_captcha_class label;
	uint8_t difficulty;
	uint32_t x; // Pixel X offset inside the atlas RGBA buffer.
	uint32_t y; // Pixel Y offset inside the atlas RGBA buffer.
} hw_captcha_atlas_entry;

typedef struct hw_captcha_atlas {
	uint32_t cols;
	uint32_t rows;
	uint32_t tile_size;
	uint32_t width;
	uint32_t height;
	uint32_t tile_count;
	uint8_t *rgba;                   // width * height * 4 bytes.
	hw_captcha_atlas_entry *entries; // tile_count entries in row-major order.
} hw_captcha_atlas;

// Human-readable name for a tile class ("circle", "ring", ..., or "unknown").
const char *hw_captcha_class_name(hw_captcha_class cls);

// Return a config populated with sensible defaults.
hw_captcha_gen_cfg hw_captcha_gen_cfg_default(void);

// Allocate and initialize a tile generator. cfg may be NULL for defaults.
// Returns NULL on allocation failure (errno = ENOMEM).
hw_captcha_gen *hw_captcha_gen_init(const hw_captcha_gen_cfg *cfg);

// Release a generator created by hw_captcha_gen_init().
void hw_captcha_gen_free(hw_captcha_gen *gen);

// Derive the next counter-based seed using splitmix64(secret ^ splitmix64(counter++)).
uint64_t hw_captcha_gen_next_seed(hw_captcha_gen *gen);

// Update the target match count (HW_CAPTCHA_MATCH_AUTO or 0..9).
void hw_captcha_gen_set_match_count(hw_captcha_gen *gen, int match_count);

// Update decoy similarity, contrast, and noise level (each clamped to 0..100).
void hw_captcha_gen_set_knobs(hw_captcha_gen *gen, uint8_t decoy_similarity, uint8_t contrast, uint8_t noise_level);

// Render a single procedural tile deterministically from seed.
// Returns 0 on success, -1 on error (errno set).
int hw_captcha_gen_tile(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_tile *out_tile);

// Render a single procedural tile with an explicitly chosen class.
// Returns 0 on success, -1 on error (errno set).
int hw_captcha_gen_tile_class(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_class forced_class,
                              hw_captcha_tile *out_tile);

// Free RGBA memory owned by a tile.
void hw_captcha_tile_free(hw_captcha_tile *tile);

// Compose a 3x3 grid challenge image for query_class from seed, recording exact ground truth.
// Returns 0 on success, -1 on error (errno set).
int hw_captcha_gen_challenge(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_class query_class,
                             hw_captcha_grid *out_challenge);

// Free RGBA memory owned by a 3x3 challenge grid.
void hw_captcha_grid_free(hw_captcha_grid *grid);

// Pack w * h counter-seeded tiles into a single RGBA atlas sheet.
// Returns 0 on success, -1 on error (errno set).
int hw_captcha_gen_atlas(hw_captcha_gen *gen, uint32_t w, uint32_t h, hw_captcha_atlas *out_atlas);

// Free RGBA and entry metadata owned by an atlas.
void hw_captcha_atlas_free(hw_captcha_atlas *atlas);

// Encode an RGBA8 image (w * h * 4 bytes) into a valid PNG buffer.
// Allocates *out_png (caller frees with free()) and stores its byte length in *out_len.
// Returns 0 on success, -1 on error (errno set).
int hw_captcha_gen_png(const uint8_t *rgba, uint32_t w, uint32_t h, uint8_t **out_png, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
