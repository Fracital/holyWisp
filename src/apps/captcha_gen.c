/*
 * apps/captcha_gen.c - Procedural 3x3 captcha tile generator, atlas packer, and PNG encoder.
 */
#include "captcha_gen.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define CAPTCHA_DEFAULT_SECRET 0x484f4c5957495350ULL // "HOLYWISP"
#define CAPTCHA_PNG_MAX_BLOCK  65535u
#define CAPTCHA_MAX_ATLAS_DIM  4096u

struct hw_captcha_gen {
	uint64_t secret;
	_Atomic uint64_t counter;
	uint32_t tile_size;
	uint32_t grid_gap;
	int match_count;
	uint8_t decoy_similarity;
	uint8_t contrast;
	uint8_t noise_level;
	uint8_t blur_passes;
};

static const char *const CLASS_NAMES[HW_CAPTCHA_CLASS_COUNT] = {
    "circle", "ring", "square", "triangle", "cross", "arc", "bar", "dot",
};

// Visually similar decoy classes per target class (3 neighbors each).
static const hw_captcha_class SIMILAR_DECOYS[HW_CAPTCHA_CLASS_COUNT][3] = {
    [HW_CAPTCHA_CLASS_CIRCLE] = {HW_CAPTCHA_CLASS_RING, HW_CAPTCHA_CLASS_DOT, HW_CAPTCHA_CLASS_ARC},
    [HW_CAPTCHA_CLASS_RING] = {HW_CAPTCHA_CLASS_CIRCLE, HW_CAPTCHA_CLASS_ARC, HW_CAPTCHA_CLASS_DOT},
    [HW_CAPTCHA_CLASS_SQUARE] = {HW_CAPTCHA_CLASS_BAR, HW_CAPTCHA_CLASS_TRIANGLE, HW_CAPTCHA_CLASS_CROSS},
    [HW_CAPTCHA_CLASS_TRIANGLE] = {HW_CAPTCHA_CLASS_SQUARE, HW_CAPTCHA_CLASS_ARC, HW_CAPTCHA_CLASS_CROSS},
    [HW_CAPTCHA_CLASS_CROSS] = {HW_CAPTCHA_CLASS_BAR, HW_CAPTCHA_CLASS_SQUARE, HW_CAPTCHA_CLASS_TRIANGLE},
    [HW_CAPTCHA_CLASS_ARC] = {HW_CAPTCHA_CLASS_RING, HW_CAPTCHA_CLASS_CIRCLE, HW_CAPTCHA_CLASS_BAR},
    [HW_CAPTCHA_CLASS_BAR] = {HW_CAPTCHA_CLASS_CROSS, HW_CAPTCHA_CLASS_SQUARE, HW_CAPTCHA_CLASS_ARC},
    [HW_CAPTCHA_CLASS_DOT] = {HW_CAPTCHA_CLASS_CIRCLE, HW_CAPTCHA_CLASS_RING, HW_CAPTCHA_CLASS_SQUARE},
};

// 64-entry Q14 sine table: round(16384 * sin(2 * pi * i / 64)).
static const int16_t SIN_Q14[64] = {
    0,      1606,   3196,   4756,   6270,   7723,   9102,   10394,  11585,  12665,  13623,  14449,  15137,
    15679,  16069,  16305,  16384,  16305,  16069,  15679,  15137,  14449,  13623,  12665,  11585,  10394,
    9102,   7723,   6270,   4756,   3196,   1606,   0,      -1606,  -3196,  -4756,  -6270,  -7723,  -9102,
    -10394, -11585, -12665, -13623, -14449, -15137, -15679, -16069, -16305, -16384, -16305, -16069, -15679,
    -15137, -14449, -13623, -12665, -11585, -10394, -9102,  -7723,  -6270,  -4756,  -3196,  -1606,
};

// Reflected IEEE 802.3 CRC-32 nibble table (polynomial 0xEDB88320).
static const uint32_t CRC32_NIBBLE[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

static inline uint64_t splitmix64(uint64_t x) {
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

static inline uint64_t rng_u64(uint64_t *state) {
	*state += 0x9e3779b97f4a7c15ULL;
	uint64_t z = *state;
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

static inline uint32_t rng_range(uint64_t *state, uint32_t bound) {
	if (bound <= 1u) return 0u;
	return (uint32_t)(rng_u64(state) % (uint64_t)bound);
}

static inline uint32_t xorshift32(uint32_t *s) {
	uint32_t x = *s;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}

static inline int clamp_u8(int v) {
	if (v < 0) return 0;
	if (v > 255) return 255;
	return v;
}

static inline int iabs32(int v) {
	return v < 0 ? -v : v;
}

static uint32_t clamp_tile_size(uint32_t size) {
	if (size == 0u) return HW_CAPTCHA_DEFAULT_TILE_SIZE;
	if (size < HW_CAPTCHA_MIN_TILE_SIZE) return HW_CAPTCHA_MIN_TILE_SIZE;
	if (size > HW_CAPTCHA_MAX_TILE_SIZE) return HW_CAPTCHA_MAX_TILE_SIZE;
	return size;
}

static uint32_t clamp_grid_gap(uint32_t gap) {
	if (gap > HW_CAPTCHA_MAX_GRID_GAP) return HW_CAPTCHA_MAX_GRID_GAP;
	return gap;
}

static uint8_t clamp_pct(uint8_t v) {
	return v > 100u ? 100u : v;
}

const char *hw_captcha_class_name(hw_captcha_class cls) {
	if ((unsigned)cls >= (unsigned)HW_CAPTCHA_CLASS_COUNT) return "unknown";
	return CLASS_NAMES[cls];
}

hw_captcha_gen_cfg hw_captcha_gen_cfg_default(void) {
	hw_captcha_gen_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.secret = CAPTCHA_DEFAULT_SECRET;
	cfg.counter_start = 0u;
	cfg.tile_size = HW_CAPTCHA_DEFAULT_TILE_SIZE;
	cfg.grid_gap = HW_CAPTCHA_DEFAULT_GRID_GAP;
	cfg.match_count = HW_CAPTCHA_MATCH_AUTO;
	cfg.decoy_similarity = 45u;
	cfg.contrast = 70u;
	cfg.noise_level = 25u;
	cfg.blur_passes = 1u;
	cfg.blur_disable = 0u;
	return cfg;
}

hw_captcha_gen *hw_captcha_gen_init(const hw_captcha_gen_cfg *cfg) {
	hw_captcha_gen_cfg c = cfg ? *cfg : hw_captcha_gen_cfg_default();
	hw_captcha_gen *gen = calloc(1, sizeof(*gen));
	if (!gen) {
		errno = ENOMEM;
		return NULL;
	}
	gen->secret = c.secret ? c.secret : CAPTCHA_DEFAULT_SECRET;
	atomic_init(&gen->counter, c.counter_start);
	gen->tile_size = clamp_tile_size(c.tile_size);
	gen->grid_gap = clamp_grid_gap(c.grid_gap);
	if (c.match_count < 0) {
		gen->match_count = HW_CAPTCHA_MATCH_AUTO;
	} else if (c.match_count > (int)HW_CAPTCHA_GRID_TILES) {
		gen->match_count = (int)HW_CAPTCHA_GRID_TILES;
	} else {
		gen->match_count = c.match_count;
	}
	gen->decoy_similarity = clamp_pct(c.decoy_similarity);
	gen->contrast = c.contrast == 0u ? 70u : clamp_pct(c.contrast);
	gen->noise_level = clamp_pct(c.noise_level);
	if (c.blur_disable) {
		gen->blur_passes = 0u;
	} else if (c.blur_passes == 0u) {
		gen->blur_passes = 1u;
	} else if (c.blur_passes > 3u) {
		gen->blur_passes = 3u;
	} else {
		gen->blur_passes = c.blur_passes;
	}
	return gen;
}

void hw_captcha_gen_free(hw_captcha_gen *gen) {
	free(gen);
}

uint64_t hw_captcha_gen_next_seed(hw_captcha_gen *gen) {
	if (!gen) return 0u;
	uint64_t ctr = atomic_fetch_add_explicit(&gen->counter, 1ULL, memory_order_relaxed);
	return splitmix64(gen->secret ^ splitmix64(ctr));
}

void hw_captcha_gen_set_match_count(hw_captcha_gen *gen, int match_count) {
	if (!gen) return;
	if (match_count < 0) {
		gen->match_count = HW_CAPTCHA_MATCH_AUTO;
	} else if (match_count > (int)HW_CAPTCHA_GRID_TILES) {
		gen->match_count = (int)HW_CAPTCHA_GRID_TILES;
	} else {
		gen->match_count = match_count;
	}
}

void hw_captcha_gen_set_knobs(hw_captcha_gen *gen, uint8_t decoy_similarity, uint8_t contrast, uint8_t noise_level) {
	if (!gen) return;
	gen->decoy_similarity = clamp_pct(decoy_similarity);
	gen->contrast = contrast == 0u ? 70u : clamp_pct(contrast);
	gen->noise_level = clamp_pct(noise_level);
}

// Fast separable 3-tap [1, 2, 1] >> 2 box blur over a tile region inside a strided RGBA buffer.
// Uses only 3 KiB of stack scratch (tile_size <= 256) and zero heap allocations.
static void tile_blur_pass(uint8_t *dst, uint32_t stride_bytes, uint32_t size) {
	uint8_t tmp[HW_CAPTCHA_MAX_TILE_SIZE * 4u];
	uint8_t prev[HW_CAPTCHA_MAX_TILE_SIZE * 4u];
	uint8_t curr[HW_CAPTCHA_MAX_TILE_SIZE * 4u];
	uint32_t row_bytes = size * 4u;

	// Horizontal pass.
	for (uint32_t y = 0; y < size; y++) {
		uint8_t *row = dst + (size_t)y * stride_bytes;
		memcpy(tmp, row, 4u);
		for (uint32_t x = 1; x + 1u < size; x++) {
			uint32_t o = x * 4u;
			tmp[o + 0u] = (uint8_t)((row[o - 4u] + 2u * row[o + 0u] + row[o + 4u] + 2u) >> 2);
			tmp[o + 1u] = (uint8_t)((row[o - 3u] + 2u * row[o + 1u] + row[o + 5u] + 2u) >> 2);
			tmp[o + 2u] = (uint8_t)((row[o - 2u] + 2u * row[o + 2u] + row[o + 6u] + 2u) >> 2);
			tmp[o + 3u] = 255u;
		}
		memcpy(tmp + (size - 1u) * 4u, row + (size - 1u) * 4u, 4u);
		memcpy(row, tmp, row_bytes);
	}

	// Vertical pass.
	if (size < 3u) return;
	memcpy(prev, dst, row_bytes);
	memcpy(curr, dst + stride_bytes, row_bytes);
	for (uint32_t y = 1; y + 1u < size; y++) {
		uint8_t *row = dst + (size_t)y * stride_bytes;
		uint8_t *next = dst + (size_t)(y + 1u) * stride_bytes;
		for (uint32_t i = 0; i < row_bytes; i += 4u) {
			row[i + 0u] = (uint8_t)((prev[i + 0u] + 2u * curr[i + 0u] + next[i + 0u] + 2u) >> 2);
			row[i + 1u] = (uint8_t)((prev[i + 1u] + 2u * curr[i + 1u] + next[i + 1u] + 2u) >> 2);
			row[i + 2u] = (uint8_t)((prev[i + 2u] + 2u * curr[i + 2u] + next[i + 2u] + 2u) >> 2);
			row[i + 3u] = 255u;
		}
		memcpy(prev, curr, row_bytes);
		memcpy(curr, next, row_bytes);
	}
}

// Render one procedural tile directly into `dst` (row stride `stride_bytes`, dimensions size x size).
// Returns the estimated difficulty score (0..100).
static uint8_t render_tile_into(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_class cls, uint8_t *dst,
                                uint32_t stride_bytes) {
	uint32_t size = gen->tile_size;
	uint64_t rng = splitmix64(seed ^ ((uint64_t)cls * 0x517cc1b727220a95ULL));

	// Per-tile random palette with contrast-controlled separation between background and shape.
	int dark_bg = (int)(rng_u64(&rng) & 1ULL);
	int contrast = (int)gen->contrast; // 1..100
	int bg_base = dark_bg ? (24 + (int)rng_range(&rng, 52u)) : (170 + (int)rng_range(&rng, 58u));
	int bg_r0 = clamp_u8(bg_base + (int)rng_range(&rng, 41u) - 20);
	int bg_g0 = clamp_u8(bg_base + (int)rng_range(&rng, 41u) - 20);
	int bg_b0 = clamp_u8(bg_base + (int)rng_range(&rng, 41u) - 20);
	int bg_r1 = clamp_u8(bg_r0 + (int)rng_range(&rng, 65u) - 32);
	int bg_g1 = clamp_u8(bg_g0 + (int)rng_range(&rng, 65u) - 32);
	int bg_b1 = clamp_u8(bg_b0 + (int)rng_range(&rng, 65u) - 32);

	int sep = 36 + (contrast * 155) / 100;
	int fg_base = dark_bg ? clamp_u8(bg_base + sep) : clamp_u8(bg_base - sep);
	int fg_r = clamp_u8(fg_base + (int)rng_range(&rng, 71u) - 35);
	int fg_g = clamp_u8(fg_base + (int)rng_range(&rng, 71u) - 35);
	int fg_b = clamp_u8(fg_base + (int)rng_range(&rng, 71u) - 35);
	// Slight secondary tint across the shape for shading.
	int fg_dr = (int)rng_range(&rng, 49u) - 24;
	int fg_dg = (int)rng_range(&rng, 49u) - 24;
	int fg_db = (int)rng_range(&rng, 49u) - 24;

	// Faint background clutter stripe parameters.
	int clut_ang = (int)rng_range(&rng, 64u);
	int clut_c = SIN_Q14[(clut_ang + 16) & 63];
	int clut_s = SIN_Q14[clut_ang & 63];
	int clut_off = (int)rng_range(&rng, size) - (int)(size / 2u);
	int clut_w = 1 + (int)(size / 32u);
	int clut_r = clamp_u8((bg_r0 + fg_r) / 2);
	int clut_g = clamp_u8((bg_g0 + fg_g) / 2);
	int clut_b = clamp_u8((bg_b0 + fg_b) / 2);

	// Primary shape transform.
	int jitter_max = (int)(cls == HW_CAPTCHA_CLASS_DOT ? (size / 5u) : (size / 10u));
	if (jitter_max < 2) jitter_max = 2;
	int cx = (int)(size / 2u) + (int)rng_range(&rng, (uint32_t)(jitter_max * 2 + 1)) - jitter_max;
	int cy = (int)(size / 2u) + (int)rng_range(&rng, (uint32_t)(jitter_max * 2 + 1)) - jitter_max;
	int ang = (int)rng_range(&rng, 64u);
	int cos_a = SIN_Q14[(ang + 16) & 63];
	int sin_a = SIN_Q14[ang & 63];

	// Shape-specific integer geometry parameters.
	int s_i = (int)size;
	int p1 = 0;
	int p2 = 0;
	int p3 = 0;
	int scale_pct = 100;
	switch (cls) {
	case HW_CAPTCHA_CLASS_CIRCLE:
		p1 = (s_i * (27 + (int)rng_range(&rng, 11u))) / 100; // radius
		p2 = p1 * p1;
		scale_pct = (p1 * 100) / (s_i > 0 ? s_i : 1);
		break;
	case HW_CAPTCHA_CLASS_RING:
		p1 = (s_i * (31 + (int)rng_range(&rng, 10u))) / 100; // r_out
		p2 = (p1 * (52 + (int)rng_range(&rng, 13u))) / 100;  // r_in
		if (p1 - p2 < 3) p2 = p1 - 3;
		p1 = p1 * p1;
		p2 = p2 * p2;
		scale_pct = 32;
		break;
	case HW_CAPTCHA_CLASS_SQUARE:
		p1 = (s_i * (23 + (int)rng_range(&rng, 10u))) / 100; // half-side
		scale_pct = (p1 * 100) / (s_i > 0 ? s_i : 1);
		break;
	case HW_CAPTCHA_CLASS_TRIANGLE:
		p1 = (s_i * (30 + (int)rng_range(&rng, 10u))) / 100; // h_top
		p2 = (s_i * (24 + (int)rng_range(&rng, 8u))) / 100;  // h_bot
		p3 = (s_i * (28 + (int)rng_range(&rng, 10u))) / 100; // w_base
		scale_pct = 30;
		break;
	case HW_CAPTCHA_CLASS_CROSS:
		p1 = (s_i * (31 + (int)rng_range(&rng, 10u))) / 100; // arm_l
		p2 = (s_i * (8 + (int)rng_range(&rng, 6u))) / 100;   // arm_w
		if (p2 < 2) p2 = 2;
		scale_pct = 30;
		break;
	case HW_CAPTCHA_CLASS_ARC:
		p1 = (s_i * (31 + (int)rng_range(&rng, 10u))) / 100; // r_out
		p2 = (p1 * (54 + (int)rng_range(&rng, 12u))) / 100;  // r_in
		if (p1 - p2 < 3) p2 = p1 - 3;
		p3 = (int)rng_range(&rng, 3u); // 0: 180 deg, 1: ~140 deg, 2: ~210 deg
		p1 = p1 * p1;
		p2 = p2 * p2;
		scale_pct = 26;
		break;
	case HW_CAPTCHA_CLASS_BAR:
		p1 = (s_i * (33 + (int)rng_range(&rng, 10u))) / 100; // bar_l
		p2 = (s_i * (6 + (int)rng_range(&rng, 5u))) / 100;   // bar_w
		if (p2 < 2) p2 = 2;
		scale_pct = 24;
		break;
	case HW_CAPTCHA_CLASS_DOT:
	default:
		p1 = (s_i * (11 + (int)rng_range(&rng, 6u))) / 100; // small radius
		if (p1 < 3) p1 = 3;
		p2 = p1 * p1;
		scale_pct = 14;
		break;
	}

	// Gradient direction (0: horiz, 1: vert, 2: diag+, 3: diag-).
	uint32_t grad_mode = rng_range(&rng, 4u);
	int noise_amp = ((int)gen->noise_level * 48) / 100;
	uint32_t px_rng = (uint32_t)(rng_u64(&rng) | 1ULL);
	int half_s = s_i / 2;
	int grad_denom = (grad_mode >= 2u ? (s_i * 2 - 2) : (s_i - 1));
	if (grad_denom <= 0) grad_denom = 1;

	// Precompute exact background gradient ramp (eliminates 3 integer divisions per pixel).
	uint8_t bg_r_lut[HW_CAPTCHA_MAX_TILE_SIZE * 2];
	uint8_t bg_g_lut[HW_CAPTCHA_MAX_TILE_SIZE * 2];
	uint8_t bg_b_lut[HW_CAPTCHA_MAX_TILE_SIZE * 2];
	for (int t = 0; t <= grad_denom; t++) {
		bg_r_lut[t] = (uint8_t)(bg_r0 + ((bg_r1 - bg_r0) * t) / grad_denom);
		bg_g_lut[t] = (uint8_t)(bg_g0 + ((bg_g1 - bg_g0) * t) / grad_denom);
		bg_b_lut[t] = (uint8_t)(bg_b0 + ((bg_b1 - bg_b0) * t) / grad_denom);
	}

	// Single fused pixel loop: background gradient + clutter + shape + grain.
	for (int y = 0; y < s_i; y++) {
		uint8_t *row = dst + (size_t)y * stride_bytes;
		int dy = y - cy;
		int y_off = y - half_s;
		int t_base = (grad_mode == 1u) ? y : (grad_mode == 2u) ? y : (grad_mode == 3u) ? (s_i - 1 - y) : 0;
		for (int x = 0; x < s_i; x++) {
			int t = (grad_mode == 1u) ? t_base : (t_base + x);
			int r = bg_r_lut[t];
			int g = bg_g_lut[t];
			int b = bg_b_lut[t];

			// Faint background distractor line.
			int x_off = x - half_s;
			int cd = ((x_off * clut_c + y_off * clut_s) >> 14) - clut_off;
			if (iabs32(cd) <= clut_w) {
				r = (r * 3 + clut_r) >> 2;
				g = (g * 3 + clut_g) >> 2;
				b = (b * 3 + clut_b) >> 2;
			}

			int dx = x - cx;
			int inside = 0;
			switch (cls) {
			case HW_CAPTCHA_CLASS_CIRCLE:
			case HW_CAPTCHA_CLASS_DOT:
				inside = (dx * dx + dy * dy <= p2);
				break;
			case HW_CAPTCHA_CLASS_RING: {
				int d2 = dx * dx + dy * dy;
				inside = (d2 <= p1 && d2 >= p2);
				break;
			}
			case HW_CAPTCHA_CLASS_SQUARE: {
				int lx = (dx * cos_a + dy * sin_a) >> 14;
				int ly = (-dx * sin_a + dy * cos_a) >> 14;
				inside = (iabs32(lx) <= p1 && iabs32(ly) <= p1);
				break;
			}
			case HW_CAPTCHA_CLASS_TRIANGLE: {
				int lx = (dx * cos_a + dy * sin_a) >> 14;
				int ly = (-dx * sin_a + dy * cos_a) >> 14;
				int h_tot = p1 + p2;
				inside = (ly <= p2 && h_tot * lx + p3 * (ly + p1) >= 0 && -h_tot * lx + p3 * (ly + p1) >= 0);
				break;
			}
			case HW_CAPTCHA_CLASS_CROSS: {
				int lx = iabs32((dx * cos_a + dy * sin_a) >> 14);
				int ly = iabs32((-dx * sin_a + dy * cos_a) >> 14);
				inside = ((lx <= p2 && ly <= p1) || (ly <= p2 && lx <= p1));
				break;
			}
			case HW_CAPTCHA_CLASS_ARC: {
				int d2 = dx * dx + dy * dy;
				if (d2 <= p1 && d2 >= p2) {
					int lx = (dx * cos_a + dy * sin_a) >> 14;
					int ly = iabs32((-dx * sin_a + dy * cos_a) >> 14);
					if (p3 == 0) {
						inside = (lx >= 0);
					} else if (p3 == 1) {
						inside = (lx * 3 >= ly);
					} else {
						inside = (lx * 3 >= -ly);
					}
				}
				break;
			}
			case HW_CAPTCHA_CLASS_BAR: {
				int lx = iabs32((dx * cos_a + dy * sin_a) >> 14);
				int ly = iabs32((-dx * sin_a + dy * cos_a) >> 14);
				inside = (lx <= p1 && ly <= p2);
				break;
			}
			default:
				break;
			}

			if (inside) {
				int shade = (dx + dy + s_i);
				r = fg_r + (fg_dr * shade) / (s_i * 2);
				g = fg_g + (fg_dg * shade) / (s_i * 2);
				b = fg_b + (fg_db * shade) / (s_i * 2);
			}

			if (noise_amp > 0) {
				uint32_t n = xorshift32(&px_rng);
				int nr = (int)(n & 0xFFu) - 128;
				int ng = (int)((n >> 8) & 0xFFu) - 128;
				int nb = (int)((n >> 16) & 0xFFu) - 128;
				r += (nr * noise_amp) >> 7;
				g += (ng * noise_amp) >> 7;
				b += (nb * noise_amp) >> 7;
			}

			uint8_t *px = row + (size_t)x * 4u;
			px[0] = (uint8_t)clamp_u8(r);
			px[1] = (uint8_t)clamp_u8(g);
			px[2] = (uint8_t)clamp_u8(b);
			px[3] = 255u;
		}
	}

	for (uint8_t p = 0; p < gen->blur_passes; p++) {
		tile_blur_pass(dst, stride_bytes, size);
	}

	// Deterministic difficulty score in [0, 100]: lower contrast, higher noise, more blur,
	// and smaller shapes raise difficulty.
	int diff = ((100 - contrast) * 45) / 100 + ((int)gen->noise_level * 30) / 100 + (int)gen->blur_passes * 7 +
	           (scale_pct < 25 ? (25 - scale_pct) : 0);
	if (diff < 1) diff = 1;
	if (diff > 100) diff = 100;
	return (uint8_t)diff;
}

static int ensure_rgba_buf(uint8_t **buf, size_t *cap, uint8_t *owns, size_t need) {
	if (*buf && *cap >= need) return 0;
	if (*owns && *buf) {
		free(*buf);
		*buf = NULL;
		*cap = 0;
		*owns = 0;
	}
	uint8_t *p = malloc(need);
	if (!p) {
		errno = ENOMEM;
		return -1;
	}
	*buf = p;
	*cap = need;
	*owns = 1;
	return 0;
}

int hw_captcha_gen_tile_class(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_class forced_class,
                              hw_captcha_tile *out_tile) {
	if (!gen || !out_tile || (unsigned)forced_class >= (unsigned)HW_CAPTCHA_CLASS_COUNT) {
		errno = EINVAL;
		return -1;
	}
	uint32_t size = gen->tile_size;
	size_t need = (size_t)size * (size_t)size * 4u;
	if (ensure_rgba_buf(&out_tile->rgba, &out_tile->rgba_cap, &out_tile->owns_rgba, need) != 0) return -1;

	out_tile->seed = seed;
	out_tile->label = forced_class;
	out_tile->width = size;
	out_tile->height = size;
	out_tile->difficulty = render_tile_into(gen, seed, forced_class, out_tile->rgba, size * 4u);
	return 0;
}

int hw_captcha_gen_tile(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_tile *out_tile) {
	if (!gen || !out_tile) {
		errno = EINVAL;
		return -1;
	}
	hw_captcha_class cls = (hw_captcha_class)(splitmix64(seed) % (uint64_t)HW_CAPTCHA_CLASS_COUNT);
	return hw_captcha_gen_tile_class(gen, seed, cls, out_tile);
}

void hw_captcha_tile_free(hw_captcha_tile *tile) {
	if (!tile) return;
	if (tile->owns_rgba) free(tile->rgba);
	memset(tile, 0, sizeof(*tile));
}

static hw_captcha_class pick_decoy_class(hw_captcha_class query_class, uint8_t similarity, uint64_t *rng) {
	if (rng_range(rng, 100u) < (uint32_t)similarity) {
		return SIMILAR_DECOYS[query_class][rng_range(rng, 3u)];
	}
	uint32_t pick = rng_range(rng, (uint32_t)(HW_CAPTCHA_CLASS_COUNT - 1));
	if (pick >= (uint32_t)query_class) pick++;
	return (hw_captcha_class)pick;
}

int hw_captcha_gen_challenge(const hw_captcha_gen *gen, uint64_t seed, hw_captcha_class query_class,
                             hw_captcha_grid *out_challenge) {
	if (!gen || !out_challenge || (unsigned)query_class >= (unsigned)HW_CAPTCHA_CLASS_COUNT) {
		errno = EINVAL;
		return -1;
	}

	uint32_t tile_size = gen->tile_size;
	uint32_t gap = gen->grid_gap;
	uint32_t img_w = tile_size * HW_CAPTCHA_GRID_DIM + gap * (HW_CAPTCHA_GRID_DIM - 1u);
	uint32_t img_h = img_w;
	size_t stride = (size_t)img_w * 4u;
	size_t need = stride * (size_t)img_h;
	if (ensure_rgba_buf(&out_challenge->rgba, &out_challenge->rgba_cap, &out_challenge->owns_rgba, need) != 0) {
		return -1;
	}

	// Fill gutter background with a neutral dark slate when gap > 0.
	if (gap > 0u) {
		uint32_t bg_px;
		const uint8_t bg_bytes[4] = {28u, 30u, 36u, 255u};
		memcpy(&bg_px, bg_bytes, sizeof(bg_px));
		uint32_t *px = (uint32_t *)out_challenge->rgba;
		size_t n_px = need / 4u;
		for (size_t i = 0; i < n_px; i++) px[i] = bg_px;
	}

	uint64_t rng = splitmix64(seed ^ ((uint64_t)query_class << 32) ^ 0x243f6a8885a308d3ULL);

	int target_matches = gen->match_count;
	if (target_matches == HW_CAPTCHA_MATCH_AUTO) {
		target_matches = 1 + (int)rng_range(&rng, 6u); // 1..6 matches by default
	}

	// Fisher-Yates shuffle of indices 0..8 to pick exact matching slots.
	uint8_t order[HW_CAPTCHA_GRID_TILES];
	for (uint8_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) order[i] = i;
	for (uint8_t i = HW_CAPTCHA_GRID_TILES - 1u; i > 0u; i--) {
		uint8_t j = (uint8_t)rng_range(&rng, (uint32_t)i + 1u);
		uint8_t tmp = order[i];
		order[i] = order[j];
		order[j] = tmp;
	}

	uint8_t is_match[HW_CAPTCHA_GRID_TILES];
	memset(is_match, 0, sizeof(is_match));
	for (int i = 0; i < target_matches; i++) is_match[order[i]] = 1u;

	uint16_t mask = 0u;
	uint8_t count = 0u;
	uint32_t diff_sum = 0u;

	for (uint32_t idx = 0; idx < HW_CAPTCHA_GRID_TILES; idx++) {
		uint64_t tile_seed = splitmix64(seed ^ ((uint64_t)(idx + 1u) * 0x9e3779b97f4a7c15ULL));
		hw_captcha_class cls = is_match[idx] ? query_class : pick_decoy_class(query_class, gen->decoy_similarity, &rng);

		uint32_t row = idx / HW_CAPTCHA_GRID_DIM;
		uint32_t col = idx % HW_CAPTCHA_GRID_DIM;
		uint32_t px_x = col * (tile_size + gap);
		uint32_t px_y = row * (tile_size + gap);
		uint8_t *slot = out_challenge->rgba + (size_t)px_y * stride + (size_t)px_x * 4u;

		uint8_t tdiff = render_tile_into(gen, tile_seed, cls, slot, (uint32_t)stride);
		out_challenge->labels[idx] = cls;
		out_challenge->difficulties[idx] = tdiff;
		out_challenge->tile_seeds[idx] = tile_seed;
		diff_sum += tdiff;

		if (cls == query_class) {
			mask |= (uint16_t)(1u << idx);
			out_challenge->match_indices[count++] = (uint8_t)idx;
		}
	}

	out_challenge->seed = seed;
	out_challenge->query_class = query_class;
	out_challenge->width = img_w;
	out_challenge->height = img_h;
	out_challenge->tile_size = tile_size;
	out_challenge->grid_gap = gap;
	out_challenge->match_mask = mask;
	out_challenge->match_count = count;
	uint32_t avg_diff = diff_sum / HW_CAPTCHA_GRID_TILES + ((uint32_t)gen->decoy_similarity / 5u);
	if (avg_diff > 100u) avg_diff = 100u;
	out_challenge->difficulty = (uint8_t)avg_diff;
	return 0;
}

void hw_captcha_grid_free(hw_captcha_grid *grid) {
	if (!grid) return;
	if (grid->owns_rgba) free(grid->rgba);
	memset(grid, 0, sizeof(*grid));
}

int hw_captcha_gen_atlas(hw_captcha_gen *gen, uint32_t w, uint32_t h, hw_captcha_atlas *out_atlas) {
	if (!gen || !out_atlas || w == 0u || h == 0u || w > CAPTCHA_MAX_ATLAS_DIM || h > CAPTCHA_MAX_ATLAS_DIM) {
		errno = EINVAL;
		return -1;
	}
	uint64_t count64 = (uint64_t)w * (uint64_t)h;
	uint64_t img_w64 = (uint64_t)w * (uint64_t)gen->tile_size;
	uint64_t img_h64 = (uint64_t)h * (uint64_t)gen->tile_size;
	if (count64 > 1000000ULL || img_w64 > 32768ULL || img_h64 > 32768ULL) {
		errno = EOVERFLOW;
		return -1;
	}

	uint32_t tile_size = gen->tile_size;
	uint32_t img_w = (uint32_t)img_w64;
	uint32_t img_h = (uint32_t)img_h64;
	uint32_t tile_count = (uint32_t)count64;
	size_t stride = (size_t)img_w * 4u;
	size_t rgba_bytes = stride * (size_t)img_h;

	uint8_t *rgba = malloc(rgba_bytes);
	hw_captcha_atlas_entry *entries = malloc((size_t)tile_count * sizeof(*entries));
	if (!rgba || !entries) {
		free(rgba);
		free(entries);
		errno = ENOMEM;
		return -1;
	}

	for (uint32_t row = 0; row < h; row++) {
		for (uint32_t col = 0; col < w; col++) {
			uint32_t idx = row * w + col;
			uint64_t seed = hw_captcha_gen_next_seed(gen);
			hw_captcha_class cls = (hw_captcha_class)(splitmix64(seed) % (uint64_t)HW_CAPTCHA_CLASS_COUNT);
			uint32_t px_x = col * tile_size;
			uint32_t px_y = row * tile_size;
			uint8_t *slot = rgba + (size_t)px_y * stride + (size_t)px_x * 4u;

			uint8_t diff = render_tile_into(gen, seed, cls, slot, (uint32_t)stride);
			entries[idx].seed = seed;
			entries[idx].label = cls;
			entries[idx].difficulty = diff;
			entries[idx].x = px_x;
			entries[idx].y = px_y;
		}
	}

	out_atlas->cols = w;
	out_atlas->rows = h;
	out_atlas->tile_size = tile_size;
	out_atlas->width = img_w;
	out_atlas->height = img_h;
	out_atlas->tile_count = tile_count;
	out_atlas->rgba = rgba;
	out_atlas->entries = entries;
	return 0;
}

void hw_captcha_atlas_free(hw_captcha_atlas *atlas) {
	if (!atlas) return;
	free(atlas->rgba);
	free(atlas->entries);
	memset(atlas, 0, sizeof(*atlas));
}

static inline void put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)(v & 0xFFu);
}

static inline void put_le16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)(v >> 8);
}

static uint32_t g_crc32_byte[256];
static _Atomic int g_crc32_ready = 0;

static void crc32_init_byte_table(void) {
	if (atomic_load_explicit(&g_crc32_ready, memory_order_acquire)) return;
	for (uint32_t i = 0; i < 256u; i++) {
		uint32_t c = i;
		c = (c >> 4) ^ CRC32_NIBBLE[c & 0x0Fu];
		c = (c >> 4) ^ CRC32_NIBBLE[c & 0x0Fu];
		g_crc32_byte[i] = c;
	}
	atomic_store_explicit(&g_crc32_ready, 1, memory_order_release);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
	crc32_init_byte_table();
	crc = ~crc;
	for (size_t i = 0; i < len; i++) {
		crc = (crc >> 8) ^ g_crc32_byte[(crc ^ data[i]) & 0xFFu];
	}
	return ~crc;
}

static void adler32_update(uint32_t *s1, uint32_t *s2, const uint8_t *data, size_t len) {
	uint32_t a = *s1;
	uint32_t b = *s2;
	size_t i = 0;
	while (i < len) {
		// Defer modulo for up to 5552 bytes (largest n before uint32 overflow).
		size_t chunk = len - i;
		if (chunk > 5552u) chunk = 5552u;
		for (size_t end = i + chunk; i < end; i++) {
			a += data[i];
			b += a;
		}
		a %= 65521u;
		b %= 65521u;
	}
	*s1 = a;
	*s2 = b;
}

int hw_captcha_gen_png(const uint8_t *rgba, uint32_t w, uint32_t h, uint8_t **out_png, size_t *out_len) {
	if (!rgba || w == 0u || h == 0u || !out_png || !out_len) {
		errno = EINVAL;
		return -1;
	}
	if (w > 32768u || h > 32768u) {
		errno = EOVERFLOW;
		return -1;
	}

	size_t row_raw = (size_t)w * 4u;
	size_t scanline_len = 1u + row_raw;
	size_t raw_total = scanline_len * (size_t)h;
	size_t num_blocks = (raw_total + CAPTCHA_PNG_MAX_BLOCK - 1u) / CAPTCHA_PNG_MAX_BLOCK;
	if (num_blocks == 0u) num_blocks = 1u;

	// zlib stream: 2-byte header + stored blocks (5 bytes overhead each) + raw_total + 4-byte Adler-32.
	size_t zlib_len = 2u + num_blocks * 5u + raw_total + 4u;
	if (zlib_len > 0x7FFFFFFFu) {
		errno = EOVERFLOW;
		return -1;
	}

	// PNG layout: 8 sig + (12 + 13) IHDR + (12 + zlib_len) IDAT + 12 IEND.
	size_t total_len = 8u + 25u + (12u + zlib_len) + 12u;
	uint8_t *png = malloc(total_len);
	if (!png) {
		errno = ENOMEM;
		return -1;
	}

	size_t pos = 0;
	static const uint8_t png_sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
	memcpy(png + pos, png_sig, 8u);
	pos += 8u;

	// IHDR chunk (13 bytes payload).
	put_be32(png + pos, 13u);
	pos += 4u;
	size_t ihdr_start = pos;
	memcpy(png + pos, "IHDR", 4u);
	pos += 4u;
	put_be32(png + pos, w);
	pos += 4u;
	put_be32(png + pos, h);
	pos += 4u;
	png[pos++] = 8u; // bit depth: 8
	png[pos++] = 6u; // color type: RGBA
	png[pos++] = 0u; // compression: deflate
	png[pos++] = 0u; // filter: adaptive
	png[pos++] = 0u; // interlace: none
	put_be32(png + pos, crc32_update(0u, png + ihdr_start, 17u));
	pos += 4u;

	// IDAT chunk.
	put_be32(png + pos, (uint32_t)zlib_len);
	pos += 4u;
	size_t idat_start = pos;
	memcpy(png + pos, "IDAT", 4u);
	pos += 4u;

	// zlib header: CMF=0x78 (deflate, 32K window), FLG=0x01 (FCHECK makes header % 31 == 0).
	png[pos++] = 0x78u;
	png[pos++] = 0x01u;

	// Emit raw scanlines (filter byte 0x00 + RGBA row) split into RFC 1951 stored blocks.
	uint32_t adler_s1 = 1u;
	uint32_t adler_s2 = 0u;
	size_t raw_rem = raw_total;
	size_t blk_rem = 0u;

	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *src_row = rgba + (size_t)y * row_raw;
		uint8_t filter_byte = 0u;

		// Write the 1-byte filter prefix, then the row's RGBA bytes, splitting across block boundaries.
		const uint8_t *segs[2] = {&filter_byte, src_row};
		size_t seg_lens[2] = {1u, row_raw};

		for (int s = 0; s < 2; s++) {
			const uint8_t *p = segs[s];
			size_t n = seg_lens[s];
			while (n > 0u) {
				if (blk_rem == 0u) {
					size_t blk_len = raw_rem > CAPTCHA_PNG_MAX_BLOCK ? CAPTCHA_PNG_MAX_BLOCK : raw_rem;
					uint8_t bfinal = (blk_len == raw_rem) ? 1u : 0u;
					png[pos++] = bfinal;
					put_le16(png + pos, (uint16_t)blk_len);
					pos += 2u;
					put_le16(png + pos, (uint16_t)(~blk_len & 0xFFFFu));
					pos += 2u;
					blk_rem = blk_len;
				}
				size_t take = n < blk_rem ? n : blk_rem;
				memcpy(png + pos, p, take);
				adler32_update(&adler_s1, &adler_s2, p, take);
				pos += take;
				p += take;
				n -= take;
				blk_rem -= take;
				raw_rem -= take;
			}
		}
	}

	uint32_t adler = (adler_s2 << 16) | adler_s1;
	put_be32(png + pos, adler);
	pos += 4u;

	put_be32(png + pos, crc32_update(0u, png + idat_start, 4u + zlib_len));
	pos += 4u;

	// IEND chunk.
	put_be32(png + pos, 0u);
	pos += 4u;
	memcpy(png + pos, "IEND", 4u);
	pos += 4u;
	put_be32(png + pos, 0xAE426082u);
	pos += 4u;

	*out_png = png;
	*out_len = pos;
	return 0;
}
