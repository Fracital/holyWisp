/*
 * tests/test_captcha_gen.c - Unit, correctness, PNG, atlas, and throughput tests for captcha_gen.
 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "apps/captcha_gen.h"
#include "test.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void test_determinism_and_seeds(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	cfg.secret = 0x123456789ABCDEF0ULL;
	cfg.counter_start = 42u;
	hw_captcha_gen *g1 = hw_captcha_gen_init(&cfg);
	hw_captcha_gen *g2 = hw_captcha_gen_init(&cfg);
	CHECK(g1 != NULL && g2 != NULL, "init failed");

	// Same secret + counter -> identical seed sequence.
	uint64_t seeds[64];
	for (size_t i = 0; i < 64; i++) {
		uint64_t s1 = hw_captcha_gen_next_seed(g1);
		uint64_t s2 = hw_captcha_gen_next_seed(g2);
		CHECK_EQ(s1, s2);
		for (size_t j = 0; j < i; j++) {
			CHECK(s1 != seeds[j], "duplicate seed at %zu and %zu", j, i);
		}
		seeds[i] = s1;
	}

	// Different secret -> different seed sequence.
	cfg.secret = 0x0FEDCBA987654321ULL;
	hw_captcha_gen *g3 = hw_captcha_gen_init(&cfg);
	CHECK(g3 != NULL, "init g3 failed");
	CHECK(hw_captcha_gen_next_seed(g3) != seeds[0], "different secret produced same seed");

	// Same seed -> byte-identical tile.
	hw_captcha_tile t1 = {0};
	hw_captcha_tile t2 = {0};
	CHECK_EQ(hw_captcha_gen_tile(g1, seeds[0], &t1), 0);
	CHECK_EQ(hw_captcha_gen_tile(g2, seeds[0], &t2), 0);
	CHECK_EQ(t1.label, t2.label);
	CHECK_EQ(t1.difficulty, t2.difficulty);
	CHECK_EQ(t1.width, HW_CAPTCHA_DEFAULT_TILE_SIZE);
	CHECK_EQ(t1.height, HW_CAPTCHA_DEFAULT_TILE_SIZE);
	size_t bytes = (size_t)t1.width * (size_t)t1.height * 4u;
	CHECK(memcmp(t1.rgba, t2.rgba, bytes) == 0, "same seed produced different tile bytes");

	// Different seed -> different tile bytes.
	hw_captcha_tile t3 = {0};
	CHECK_EQ(hw_captcha_gen_tile(g1, seeds[1], &t3), 0);
	CHECK(memcmp(t1.rgba, t3.rgba, bytes) != 0, "different seeds produced identical tiles");

	// Same seed + query -> byte-identical 3x3 challenge.
	hw_captcha_grid c1 = {0};
	hw_captcha_grid c2 = {0};
	CHECK_EQ(hw_captcha_gen_challenge(g1, seeds[5], HW_CAPTCHA_CLASS_CIRCLE, &c1), 0);
	CHECK_EQ(hw_captcha_gen_challenge(g2, seeds[5], HW_CAPTCHA_CLASS_CIRCLE, &c2), 0);
	CHECK_EQ(c1.width, c2.width);
	CHECK_EQ(c1.height, c2.height);
	CHECK_EQ(c1.match_mask, c2.match_mask);
	CHECK_EQ(c1.match_count, c2.match_count);
	CHECK(memcmp(c1.rgba, c2.rgba, (size_t)c1.width * (size_t)c1.height * 4u) == 0,
	      "same seed produced different 3x3 challenge bytes");

	hw_captcha_tile_free(&t1);
	hw_captcha_tile_free(&t2);
	hw_captcha_tile_free(&t3);
	hw_captcha_grid_free(&c1);
	hw_captcha_grid_free(&c2);
	hw_captcha_gen_free(g1);
	hw_captcha_gen_free(g2);
	hw_captcha_gen_free(g3);
}

static void test_challenge_ground_truth_and_match_counts(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	cfg.secret = 0xCAFEBABE1337ULL;
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	hw_captcha_grid grid = {0};

	// Test every explicit match count 0..9 (including zero-match and all-match).
	for (int want = 0; want <= 9; want++) {
		hw_captcha_gen_set_match_count(gen, want);
		hw_captcha_class q = (hw_captcha_class)(want % HW_CAPTCHA_CLASS_COUNT);
		uint64_t seed = hw_captcha_gen_next_seed(gen);
		CHECK_EQ(hw_captcha_gen_challenge(gen, seed, q, &grid), 0);
		CHECK_EQ((int)grid.match_count, want);

		uint16_t recomputed_mask = 0;
		uint8_t recomputed_count = 0;
		for (uint8_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
			CHECK((unsigned)grid.labels[i] < (unsigned)HW_CAPTCHA_CLASS_COUNT, "invalid label");
			CHECK(grid.difficulties[i] >= 1u && grid.difficulties[i] <= 100u, "difficulty out of range");
			if (grid.labels[i] == q) {
				recomputed_mask |= (uint16_t)(1u << i);
				CHECK_EQ(grid.match_indices[recomputed_count], i);
				recomputed_count++;
			}
		}
		CHECK_EQ(recomputed_mask, grid.match_mask);
		CHECK_EQ(recomputed_count, grid.match_count);
	}

	// Test auto match count across all 8 classes.
	hw_captcha_gen_set_match_count(gen, HW_CAPTCHA_MATCH_AUTO);
	for (int c = 0; c < HW_CAPTCHA_CLASS_COUNT; c++) {
		CHECK(strcmp(hw_captcha_class_name((hw_captcha_class)c), "unknown") != 0, "missing class name");
		uint64_t seed = hw_captcha_gen_next_seed(gen);
		CHECK_EQ(hw_captcha_gen_challenge(gen, seed, (hw_captcha_class)c, &grid), 0);
		CHECK(grid.match_count >= 1u && grid.match_count <= 6u, "auto match_count %u out of [1,6]", grid.match_count);
		for (uint8_t i = 0; i < grid.match_count; i++) {
			uint8_t idx = grid.match_indices[i];
			CHECK(idx < HW_CAPTCHA_GRID_TILES, "index out of range");
			CHECK_EQ(grid.labels[idx], (hw_captcha_class)c);
		}
	}
	CHECK_STR(hw_captcha_class_name(HW_CAPTCHA_CLASS_COUNT), "unknown");

	hw_captcha_grid_free(&grid);
	hw_captcha_gen_free(gen);
}

static void test_nine_tiles_distinct(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	cfg.secret = 0xDEAD10CCULL;
	cfg.match_count = 9; // Even all-match challenges must have 9 visually distinct tiles.
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	hw_captcha_grid grid = {0};
	CHECK_EQ(hw_captcha_gen_challenge(gen, 0x9988776655443322ULL, HW_CAPTCHA_CLASS_SQUARE, &grid), 0);
	CHECK_EQ(grid.match_count, 9u);

	uint32_t ts = grid.tile_size;
	uint32_t gap = grid.grid_gap;
	size_t stride = (size_t)grid.width * 4u;

	for (uint32_t a = 0; a < HW_CAPTCHA_GRID_TILES; a++) {
		uint32_t ax = (a % 3u) * (ts + gap);
		uint32_t ay = (a / 3u) * (ts + gap);
		for (uint32_t b = a + 1u; b < HW_CAPTCHA_GRID_TILES; b++) {
			uint32_t bx = (b % 3u) * (ts + gap);
			uint32_t by = (b / 3u) * (ts + gap);
			uint64_t abs_diff = 0;
			for (uint32_t y = 0; y < ts; y++) {
				const uint8_t *ra = grid.rgba + (size_t)(ay + y) * stride + (size_t)ax * 4u;
				const uint8_t *rb = grid.rgba + (size_t)(by + y) * stride + (size_t)bx * 4u;
				for (uint32_t x = 0; x < ts * 4u; x += 4u) {
					abs_diff += (uint64_t)abs((int)ra[x] - (int)rb[x]);
					abs_diff += (uint64_t)abs((int)ra[x + 1u] - (int)rb[x + 1u]);
					abs_diff += (uint64_t)abs((int)ra[x + 2u] - (int)rb[x + 2u]);
				}
			}
			double mean_diff = (double)abs_diff / (double)(ts * ts * 3u);
			CHECK(mean_diff > 5.0, "tiles %u and %u too similar (mean_diff=%.2f)", a, b, mean_diff);
		}
	}

	hw_captcha_grid_free(&grid);
	hw_captcha_gen_free(gen);
}

static void test_decoy_similarity_and_knobs(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	cfg.match_count = 0; // All 9 tiles are decoys.
	cfg.decoy_similarity = 100u;
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	hw_captcha_grid grid = {0};
	// For CIRCLE, similar decoys are RING, DOT, ARC.
	for (int k = 0; k < 20; k++) {
		CHECK_EQ(hw_captcha_gen_challenge(gen, hw_captcha_gen_next_seed(gen), HW_CAPTCHA_CLASS_CIRCLE, &grid), 0);
		CHECK_EQ(grid.match_count, 0u);
		for (int i = 0; i < 9; i++) {
			hw_captcha_class l = grid.labels[i];
			CHECK(l == HW_CAPTCHA_CLASS_RING || l == HW_CAPTCHA_CLASS_DOT || l == HW_CAPTCHA_CLASS_ARC,
			      "decoy_similarity=100 picked non-similar class %s", hw_captcha_class_name(l));
		}
	}

	// Harder knobs (low contrast, high noise) must yield a higher difficulty score than easy knobs.
	hw_captcha_gen_set_knobs(gen, 10u, 95u, 5u);
	hw_captcha_tile easy_t = {0};
	CHECK_EQ(hw_captcha_gen_tile_class(gen, 0x11223344ULL, HW_CAPTCHA_CLASS_CIRCLE, &easy_t), 0);

	hw_captcha_gen_set_knobs(gen, 90u, 20u, 85u);
	hw_captcha_tile hard_t = {0};
	CHECK_EQ(hw_captcha_gen_tile_class(gen, 0x11223344ULL, HW_CAPTCHA_CLASS_CIRCLE, &hard_t), 0);
	CHECK(hard_t.difficulty > easy_t.difficulty, "expected hard(%u) > easy(%u)", hard_t.difficulty, easy_t.difficulty);

	hw_captcha_tile_free(&easy_t);
	hw_captcha_tile_free(&hard_t);
	hw_captcha_grid_free(&grid);
	hw_captcha_gen_free(gen);
}

static void test_atlas_and_1000_tiles(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	cfg.secret = 0xA71A5000ULL;
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	// Pack 1,000 tiles into a 40x25 atlas sheet.
	hw_captcha_atlas atlas = {0};
	CHECK_EQ(hw_captcha_gen_atlas(gen, 40u, 25u, &atlas), 0);
	CHECK_EQ(atlas.cols, 40u);
	CHECK_EQ(atlas.rows, 25u);
	CHECK_EQ(atlas.tile_count, 1000u);
	CHECK_EQ(atlas.width, 40u * HW_CAPTCHA_DEFAULT_TILE_SIZE);
	CHECK_EQ(atlas.height, 25u * HW_CAPTCHA_DEFAULT_TILE_SIZE);

	// Spot-check that atlas tiles match standalone deterministic rendering pixel-for-pixel.
	hw_captcha_tile check_t = {0};
	size_t stride = (size_t)atlas.width * 4u;
	uint32_t sample_ids[5] = {0u, 1u, 39u, 500u, 999u};
	for (size_t s = 0; s < 5; s++) {
		uint32_t idx = sample_ids[s];
		hw_captcha_atlas_entry e = atlas.entries[idx];
		CHECK_EQ(hw_captcha_gen_tile_class(gen, e.seed, e.label, &check_t), 0);
		CHECK_EQ(check_t.difficulty, e.difficulty);
		for (uint32_t y = 0; y < atlas.tile_size; y++) {
			const uint8_t *arow = atlas.rgba + (size_t)(e.y + y) * stride + (size_t)e.x * 4u;
			const uint8_t *trow = check_t.rgba + (size_t)y * (size_t)atlas.tile_size * 4u;
			CHECK(memcmp(arow, trow, (size_t)atlas.tile_size * 4u) == 0,
			      "atlas tile %u row %u differs from standalone tile", idx, y);
		}
	}

	uint8_t *png = NULL;
	size_t png_len = 0;
	CHECK_EQ(hw_captcha_gen_png(atlas.rgba, atlas.width, atlas.height, &png, &png_len), 0);
	size_t rgba_bytes = (size_t)atlas.width * (size_t)atlas.height * 4u;
	printf("  [atlas 1000 tiles: %ux%u px, RGBA=%zu bytes (%.2f MiB), PNG=%zu bytes (%.2f MiB)]\n", atlas.width,
	       atlas.height, rgba_bytes, (double)rgba_bytes / (1024.0 * 1024.0), png_len,
	       (double)png_len / (1024.0 * 1024.0));

	free(png);
	hw_captcha_tile_free(&check_t);
	hw_captcha_atlas_free(&atlas);
	hw_captcha_gen_free(gen);
}

static void test_png_valid_and_roundtrip(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	hw_captcha_grid grid = {0};
	CHECK_EQ(hw_captcha_gen_challenge(gen, 0x55AA55AA1234ULL, HW_CAPTCHA_CLASS_TRIANGLE, &grid), 0);

	uint8_t *png = NULL;
	size_t png_len = 0;
	CHECK_EQ(hw_captcha_gen_png(grid.rgba, grid.width, grid.height, &png, &png_len), 0);
	CHECK(png != NULL && png_len > 64u, "PNG output too small");

	// Write PNG and raw RGBA to temp files and validate with `file` and Python's zlib+CRC parser.
	char png_path[256];
	char raw_path[256];
	hw_test_tmp(png_path, sizeof(png_path), "hw-captcha-png");
	hw_test_tmp(raw_path, sizeof(raw_path), "hw-captcha-raw");
	int fd_png = mkstemp(png_path);
	int fd_raw = mkstemp(raw_path);
	CHECK(fd_png >= 0 && fd_raw >= 0, "mkstemp failed");

	FILE *fp = fdopen(fd_png, "wb");
	FILE *fr = fdopen(fd_raw, "wb");
	CHECK(fp != NULL && fr != NULL, "fdopen failed");
	CHECK_EQ(fwrite(png, 1, png_len, fp), png_len);
	size_t raw_bytes = (size_t)grid.width * (size_t)grid.height * 4u;
	CHECK_EQ(fwrite(grid.rgba, 1, raw_bytes, fr), raw_bytes);
	fclose(fp);
	fclose(fr);

	char cmd[2048];
	snprintf(cmd, sizeof(cmd),
	         "python3 -c '\n"
	         "import struct, zlib, sys\n"
	         "d = open(sys.argv[1], \"rb\").read()\n"
	         "raw_orig = open(sys.argv[2], \"rb\").read()\n"
	         "assert d[:8] == b\"\\x89PNG\\r\\n\\x1a\\n\"\n"
	         "pos = 8; idat = bytearray(); w = h = 0; saw_iend = False\n"
	         "while pos < len(d):\n"
	         "  ln, typ = struct.unpack(\">I4s\", d[pos:pos+8]); pos += 8\n"
	         "  body = d[pos:pos+ln]; pos += ln\n"
	         "  crc, = struct.unpack(\">I\", d[pos:pos+4]); pos += 4\n"
	         "  assert (zlib.crc32(typ + body) & 0xffffffff) == crc, f\"bad crc on {typ}\"\n"
	         "  if typ == b\"IHDR\":\n"
	         "    w, h, bd, ct, cm, fm, im = struct.unpack(\">IIBBBBB\", body)\n"
	         "    assert (bd, ct, cm, fm, im) == (8, 6, 0, 0, 0)\n"
	         "  elif typ == b\"IDAT\": idat.extend(body)\n"
	         "  elif typ == b\"IEND\": saw_iend = True\n"
	         "assert saw_iend and w == %u and h == %u\n"
	         "decomp = zlib.decompress(bytes(idat))\n"
	         "stride = 1 + w * 4\n"
	         "assert len(decomp) == h * stride\n"
	         "out = bytearray()\n"
	         "for y in range(h):\n"
	         "  assert decomp[y*stride] == 0\n"
	         "  out.extend(decomp[y*stride+1:(y+1)*stride])\n"
	         "assert bytes(out) == raw_orig\n"
	         "' \"%s\" \"%s\"",
	         grid.width, grid.height, png_path, raw_path);
	int rc = system(cmd);
	CHECK_EQ(rc, 0);

	// Also verify `file` recognizes it as PNG image data with exact dimensions.
	snprintf(cmd, sizeof(cmd), "file \"%s\" | grep -q \"PNG image data, %u x %u, 8-bit/color RGBA\"", png_path,
	         grid.width, grid.height);
	rc = system(cmd);
	CHECK_EQ(rc, 0);

	unlink(png_path);
	unlink(raw_path);
	free(png);
	hw_captcha_grid_free(&grid);
	hw_captcha_gen_free(gen);
}

static void test_throughput_floor(void) {
	hw_captcha_gen_cfg cfg = hw_captcha_gen_cfg_default();
	hw_captcha_gen *gen = hw_captcha_gen_init(&cfg);
	CHECK(gen != NULL, "init failed");

	// Single-tile throughput with reused buffer (conveyor-belt mode).
	hw_captcha_tile tile = {0};
	CHECK_EQ(hw_captcha_gen_tile(gen, hw_captcha_gen_next_seed(gen), &tile), 0); // warm up & allocate buffer

	// Best of several batches: scheduler noise only ever slows a batch, so the fastest one is the
	// closest to what the generator can do.
	const int n_tiles = 2000, n_batches = 5;
	uint64_t sink = 0;
	double tile_sec = 1e30;
	for (int b = 0; b < n_batches; b++) {
		uint64_t t0 = now_ns();
		for (int i = 0; i < n_tiles; i++) {
			uint64_t seed = hw_captcha_gen_next_seed(gen);
			CHECK_EQ(hw_captcha_gen_tile(gen, seed, &tile), 0);
			sink += tile.rgba[0];
		}
		double sec = (double)(now_ns() - t0) / 1e9;
		if (sec < tile_sec) tile_sec = sec;
	}
	double tiles_per_sec = (double)n_tiles / tile_sec;

	// 3x3 challenge throughput with reused buffer.
	hw_captcha_grid grid = {0};
	CHECK_EQ(hw_captcha_gen_challenge(gen, hw_captcha_gen_next_seed(gen), HW_CAPTCHA_CLASS_CIRCLE, &grid), 0);

	const int n_challenges = 1000;
	uint64_t c0 = now_ns();
	for (int i = 0; i < n_challenges; i++) {
		uint64_t seed = hw_captcha_gen_next_seed(gen);
		hw_captcha_class q = (hw_captcha_class)(i % HW_CAPTCHA_CLASS_COUNT);
		CHECK_EQ(hw_captcha_gen_challenge(gen, seed, q, &grid), 0);
		sink += grid.rgba[0];
	}
	uint64_t c1 = now_ns();
	double ch_sec = (double)(c1 - c0) / 1e9;
	double ch_per_sec = (double)n_challenges / ch_sec;
	double us_per_ch = (ch_sec * 1e6) / (double)n_challenges;

	printf(
	    "  [throughput: %.0f tiles/sec/core (%.1f us/tile), %.0f 3x3-challenges/sec (%.1f us/challenge), sink=%llu]\n",
	    tiles_per_sec, (tile_sec * 1e6) / (double)n_tiles, ch_per_sec, us_per_ch, (unsigned long long)sink);
	// The floor is 5,000 tiles/sec on an idle machine. When the 1-minute load average exceeds the
	// CPU count the number measures the machine, so the floor scales down by that ratio, never
	// below 200 tiles/sec (a real regression is orders of magnitude, not a load factor).
	double floor_tps = 5000.0, load = 0.0, ncpu = (double)sysconf(_SC_NPROCESSORS_ONLN);
	if (getloadavg(&load, 1) == 1 && ncpu > 0.0 && load > ncpu) floor_tps *= ncpu / load;
	if (floor_tps < 200.0) floor_tps = 200.0;
	CHECK(tiles_per_sec >= floor_tps,
	      "throughput %.0f tiles/sec below floor %.0f (load %.1f on %.0f cpus; idle floor 5000)", tiles_per_sec,
	      floor_tps, load, ncpu);

	hw_captcha_tile_free(&tile);
	hw_captcha_grid_free(&grid);
	hw_captcha_gen_free(gen);
}

int main(void) {
	RUN(test_determinism_and_seeds);
	RUN(test_challenge_ground_truth_and_match_counts);
	RUN(test_nine_tiles_distinct);
	RUN(test_decoy_similarity_and_knobs);
	RUN(test_atlas_and_1000_tiles);
	RUN(test_png_valid_and_roundtrip);
	RUN(test_throughput_floor);
	return 0;
}
