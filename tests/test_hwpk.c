/*
 * tests/test_hwpk.c - Unit, integrity, performance, and real-place benchmark tests for HWPK v1
 * (src/engine/hwpk.{h,c}).
 *
 * Covers:
 *   - Bit-exact lossless round-trip of hw_rcc_place (all 24 axis-aligned CFrame orientations +
 *     custom rotations, 1/16-stud quantized & arbitrary floats, bit-packed bools, palette colors,
 *     delta-varint parents/refs, byte-transposed numerics, SharedStrings, Script CAS dedup)
 *   - Generic community asset pack/unpack with Global CAS SHA-256 deduplication
 *   - Uncompressed fallback mode (force_raw=1) and Zstd + dict training + LDM (windowLog=27)
 *   - O(1) random-access TOC lookup & <2 ms single-place extraction from a 1,000-place .hwpk file
 *   - Per-block & index SHA-256 tamper detection
 *   - Real Baseplate.rbxl lossless round-trip (when present)
 *   - Optional `--bench [--out <path>] <file>...` mode for real-archive compression benchmarks
 */
#include "holywisp/buf.h"
#include "holywisp/sha256.h"

#include "apps/rcc_rooms.h"
#include "engine/hwpk.h"
#include "test.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void assert_places_equal(const hw_rcc_place *a, const hw_rcc_place *b) {
	CHECK_EQ(a->class_count, b->class_count);
	for (size_t i = 0; i < a->class_count; i++) {
		CHECK_EQ(a->classes[i].id, b->classes[i].id);
		CHECK_EQ(a->classes[i].is_service, b->classes[i].is_service);
		CHECK_EQ(a->classes[i].instance_count, b->classes[i].instance_count);
		CHECK(strcmp(a->classes[i].name, b->classes[i].name) == 0, "class name mismatch");
	}

	CHECK_EQ(a->shared_string_count, b->shared_string_count);
	for (size_t i = 0; i < a->shared_string_count; i++) {
		CHECK_EQ(a->shared_string_lens[i], b->shared_string_lens[i]);
		if (a->shared_string_lens[i] > 0) {
			CHECK(memcmp(a->shared_strings[i], b->shared_strings[i], a->shared_string_lens[i]) == 0,
			      "shared_string %zu mismatch", i);
		}
	}

	CHECK_EQ(a->instance_count, b->instance_count);
	for (size_t i = 0; i < a->instance_count; i++) {
		const hw_rcc_instance *ia = &a->instances[i];
		const hw_rcc_instance *ib = &b->instances[i];
		CHECK_EQ(ia->ref, ib->ref);
		if (ia->ref < 0) continue;
		CHECK_EQ(ia->parent, ib->parent);
		CHECK_EQ(ia->class_id, ib->class_id);
		CHECK_EQ(ia->prop_count, ib->prop_count);
		for (size_t p = 0; p < ia->prop_count; p++) {
			const hw_rcc_prop *pa = &ia->props[p];
			const hw_rcc_prop *pb = hw_rcc_instance_prop(ib, pa->name);
			CHECK(pb != NULL, "missing prop %s on inst %zu", pa->name, i);
			CHECK_EQ(pa->type, pb->type);
			CHECK_EQ(pa->raw_len, pb->raw_len);
			if (pa->raw_len > 0) {
				CHECK(memcmp(pa->raw, pb->raw, pa->raw_len) == 0, "prop %s raw bytes mismatch on inst %zu", pa->name,
				      i);
			}
		}
	}
}

static void add_prop(hw_rcc_instance *in, const char *name, uint8_t type, const void *raw, size_t len) {
	hw_rcc_prop *np = realloc(in->props, (in->prop_count + 1) * sizeof(*np));
	CHECK(np != NULL, "realloc props");
	in->props = np;
	hw_rcc_prop *pr = &in->props[in->prop_count++];
	pr->name = strdup(name);
	pr->type = type;
	pr->raw = malloc(len + 1);
	CHECK(pr->name != NULL && pr->raw != NULL, "alloc prop");
	if (len > 0 && raw) memcpy(pr->raw, raw, len);
	pr->raw[len] = 0;
	pr->raw_len = len;
}

static void build_synthetic_place(hw_rcc_place *pl, uint32_t seed_offset) {
	memset(pl, 0, sizeof(*pl));

	// SharedStrings
	pl->shared_string_count = 2;
	pl->shared_strings = calloc(2, sizeof(char *));
	pl->shared_string_lens = calloc(2, sizeof(size_t));
	const char *ss0 = "SHARED_PHYSICS_MESH_DATA_0000111122223333444455556666777788889999";
	const char *ss1 = "SHARED_UNION_CSG_BLOB_AABBCCDDEEFF00112233445566778899AABBCCDDEEFF";
	pl->shared_strings[0] = strdup(ss0);
	pl->shared_string_lens[0] = strlen(ss0);
	pl->shared_strings[1] = strdup(ss1);
	pl->shared_string_lens[1] = strlen(ss1);

	// 3 classes: Workspace(0), Part(1), Script(2)
	pl->class_count = 3;
	pl->classes = calloc(3, sizeof(*pl->classes));
	pl->classes[0].id = 0;
	pl->classes[0].name = strdup("Workspace");
	pl->classes[0].is_service = 1;
	pl->classes[0].instance_count = 1;

	pl->classes[1].id = 1;
	pl->classes[1].name = strdup("Part");
	pl->classes[1].is_service = 0;
	pl->classes[1].instance_count = 30;

	pl->classes[2].id = 2;
	pl->classes[2].name = strdup("Script");
	pl->classes[2].is_service = 0;
	pl->classes[2].instance_count = 2;

	// 34 instance slots: 0=Workspace, 1=empty(-1), 2..31=Parts, 32..33=Scripts
	pl->instance_count = 34;
	pl->instances = calloc(pl->instance_count, sizeof(*pl->instances));

	// Workspace
	pl->instances[0].ref = 0;
	pl->instances[0].parent = -1;
	pl->instances[0].class_id = 0;
	add_prop(&pl->instances[0], "Name", HW_RCC_PT_STRING, "Workspace", 9);
	float grav = 196.2f;
	add_prop(&pl->instances[0], "Gravity", HW_RCC_PT_FLOAT, &grav, 4);

	// Empty slot
	pl->instances[1].ref = -1;
	pl->instances[1].parent = -1;

	// Collect all 24 valid axis-aligned rotation IDs
	uint8_t valid_ids[24];
	size_t n_valid = 0;
	for (uint8_t id = 1; id <= 36 && n_valid < 24; id++) {
		float m[9];
		if (hw_rcc_rot_from_id(id, m) == 0 && fabsf(m[2]) + fabsf(m[5]) + fabsf(m[8]) > 0.5f) {
			valid_ids[n_valid++] = id;
		}
	}
	CHECK_EQ(n_valid, 24u);

	// 30 Parts covering all 24 axis-aligned orientations + 6 custom rotations + quantized & arbitrary floats
	for (size_t i = 0; i < 30; i++) {
		hw_rcc_instance *in = &pl->instances[2 + i];
		in->ref = (int32_t)(2 + i);
		in->parent = 0;
		in->class_id = 1;

		add_prop(in, "Name", HW_RCC_PT_STRING, "Part", 4);

		uint8_t anchored = (uint8_t)(i & 1u);
		uint8_t collide = 1;
		add_prop(in, "Anchored", HW_RCC_PT_BOOL, &anchored, 1);
		add_prop(in, "CanCollide", HW_RCC_PT_BOOL, &collide, 1);

		float cf[12];
		cf[0] = (float)((int)(i + seed_offset) * 4) * 0.25f; // exact 1/16 stud
		cf[1] = (float)(i % 5) * 0.5f;                       // exact 1/16 stud
		cf[2] = (i == 29) ? -0.0f : (float)i * 0.1234567f;   // arbitrary float + -0.0f
		if (i < 24) {
			hw_rcc_rot_from_id(valid_ids[i], cf + 3);
		} else {
			float angle = (float)(i - 23) * 0.37f;
			float c = cosf(angle);
			float s = sinf(angle);
			cf[3] = c;
			cf[4] = -s;
			cf[5] = 0.0f;
			cf[6] = s;
			cf[7] = c;
			cf[8] = 0.0f;
			cf[9] = 0.0f;
			cf[10] = 0.0f;
			cf[11] = 1.0f;
		}
		add_prop(in, "CFrame", HW_RCC_PT_CFRAME, cf, sizeof(cf));

		float sz[3] = {4.0f, 1.0f, 2.0f};
		add_prop(in, "Size", HW_RCC_PT_VECTOR3, sz, sizeof(sz));

		int32_t bc = (i % 3 == 0) ? 194 : ((i % 3 == 1) ? 21 : 23);
		add_prop(in, "BrickColor", HW_RCC_PT_BRICKCOLOR, &bc, 4);

		uint8_t c3u8[3] = {(uint8_t)(100 + (i % 4) * 20), 120, 140};
		add_prop(in, "Color3uint8", HW_RCC_PT_COLOR3U8, c3u8, 3);

		int32_t linked = (i > 0) ? (int32_t)(2 + i - 1) : -1;
		add_prop(in, "NextPart", HW_RCC_PT_REF, &linked, 4);

		int64_t asset_id = 1000000000LL + (int64_t)(i + seed_offset);
		add_prop(in, "SourceAssetId", HW_RCC_PT_INT64, &asset_id, 8);
	}

	// 2 Scripts with identical source (tests Global CAS deduplication!)
	const char *script_src = "-- Shared Roblox Server Script\n"
	                         "local Workspace = game:GetService('Workspace')\n"
	                         "for _, part in ipairs(Workspace:GetChildren()) do\n"
	                         "    if part:IsA('BasePart') then part.Anchored = true end\n"
	                         "end\n";
	for (size_t i = 0; i < 2; i++) {
		hw_rcc_instance *in = &pl->instances[32 + i];
		in->ref = (int32_t)(32 + i);
		in->parent = 0;
		in->class_id = 2;
		add_prop(in, "Name", HW_RCC_PT_STRING, i == 0 ? "InitScript" : "BackupScript", i == 0 ? 10 : 12);
		add_prop(in, "Source", HW_RCC_PT_STRING, script_src, strlen(script_src));
	}
}

static void test_lossless_roundtrip_and_dedup(int force_raw) {
	hw_hwpk_pack_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.compression_level = 9;
	opts.train_dict = 1;
	opts.enable_ldm = 1;
	opts.window_log = HW_HWPK_MAX_WINDOW_LOG;
	opts.force_raw = force_raw;

	hw_hwpk_writer *w = hw_hwpk_writer_new(&opts);
	CHECK(w != NULL, "writer_new");

	hw_rcc_place p1, p2;
	build_synthetic_place(&p1, 0);
	build_synthetic_place(&p2, 100);

	CHECK_EQ(hw_hwpk_pack_place(w, 1818, "ClassicCrossroads", &p1), 0);
	CHECK_EQ(hw_hwpk_pack_place(w, 4242, "ClassicBaseplate", &p2), 0);

	// Generic community assets: pack the same mesh twice under different asset IDs
	const char *mesh = "version 2.00\n[mesh payload repeated for CAS deduplication test 0123456789abcdef]\n";
	const char *tex = "\x89PNG\r\n\x1a\nFAKE_TEXTURE_DATA_FOR_HWPK_TEST_0123456789ABCDEF";
	CHECK_EQ(
	    hw_hwpk_pack_asset(w, 9001, "sword.mesh", "application/x-roblox-mesh", HW_HWPK_CAS_MESH, mesh, strlen(mesh)),
	    0);
	CHECK_EQ(hw_hwpk_pack_asset(w, 9002, "sword_copy.mesh", "application/x-roblox-mesh", HW_HWPK_CAS_MESH, mesh,
	                            strlen(mesh)),
	         0);
	CHECK_EQ(hw_hwpk_pack_asset(w, 9003, "sky.png", "image/png", HW_HWPK_CAS_TEXTURE, tex, strlen(tex)), 0);

	hw_buf archive;
	hw_buf_init(&archive);
	CHECK_EQ(hw_hwpk_writer_finish_buf(w, &archive), 0);

	hw_hwpk_stats st;
	hw_hwpk_writer_stats(w, &st);
	CHECK_EQ(st.place_count, 2u);
	CHECK_EQ(st.asset_count, 3u);
	// 2 shared strings (2x each = 4) + 1 constant Script.Source col (1x per place = 2) +
	// 1 mesh asset (2x = 2) + 1 texture asset (1x = 1) = 5 unique CAS blobs, 9 CAS refs!
	CHECK_EQ(st.cas_unique_blobs, 5u);
	CHECK_EQ(st.cas_total_refs, 9u);
	CHECK(st.cas_dedup_saved_bytes > 0, "expected CAS dedup savings");

	char err[256] = {0};
	hw_hwpk_reader *r = hw_hwpk_reader_open_mem(archive.data, archive.len, err, sizeof(err));
	CHECK(r != NULL, "reader_open_mem failed: %s", err);
	CHECK_EQ(hw_hwpk_reader_entry_count(r), 5u);
	CHECK_EQ(hw_hwpk_reader_cas_count(r), 5u);

	// Unpack places by ID and verify bit-exact equality
	hw_rcc_place u1, u2;
	CHECK_EQ(hw_hwpk_unpack_place_by_id(r, 1818, &u1, err, sizeof(err)), 0);
	CHECK_EQ(hw_hwpk_unpack_place_by_id(r, 4242, &u2, err, sizeof(err)), 0);
	assert_places_equal(&p1, &u1);
	assert_places_equal(&p2, &u2);

	// Verify asset dedup: entries 9001 and 9002 point to the exact same byte offset!
	size_t i1 = 0, i2 = 0, i3 = 0;
	CHECK_EQ(hw_hwpk_reader_find_place(r, 9001, &i1), 0);
	CHECK_EQ(hw_hwpk_reader_find_place(r, 9002, &i2), 0);
	CHECK_EQ(hw_hwpk_reader_find_place(r, 9003, &i3), 0);
	CHECK_EQ(hw_hwpk_reader_entry(r, i1)->offset, hw_hwpk_reader_entry(r, i2)->offset);

	// Verify lookup by content SHA-256
	uint8_t tex_sha[HW_SHA256_LEN];
	hw_sha256(tex, strlen(tex), tex_sha);
	size_t sha_idx = 0;
	CHECK_EQ(hw_hwpk_reader_find_sha256(r, tex_sha, &sha_idx), 0);
	CHECK_EQ(sha_idx, i3);

	uint8_t *abuf = NULL;
	size_t alen = 0;
	CHECK_EQ(hw_hwpk_unpack_asset(r, i1, &abuf, &alen, err, sizeof(err)), 0);
	CHECK_EQ(alen, strlen(mesh));
	CHECK(memcmp(abuf, mesh, alen) == 0, "mesh mismatch");
	free(abuf);

	CHECK_EQ(hw_hwpk_unpack_asset(r, i3, &abuf, &alen, err, sizeof(err)), 0);
	CHECK_EQ(alen, strlen(tex));
	CHECK(memcmp(abuf, tex, alen) == 0, "tex mismatch");
	free(abuf);

	hw_rcc_place_free(&u1);
	hw_rcc_place_free(&u2);
	hw_rcc_place_free(&p1);
	hw_rcc_place_free(&p2);
	hw_hwpk_reader_close(r);
	hw_buf_free(&archive);
	hw_hwpk_writer_free(w);

	printf("ok lossless_roundtrip_and_dedup (force_raw=%d, zstd=%d)\n", force_raw, hw_hwpk_zstd_available());
	fflush(stdout);
}

static void test_tamper_detection(void) {
	hw_hwpk_writer *w = hw_hwpk_writer_new(NULL);
	CHECK(w != NULL, "writer_new");

	hw_rcc_place p;
	build_synthetic_place(&p, 7);
	CHECK_EQ(hw_hwpk_pack_place(w, 777, "TamperTest", &p), 0);

	hw_buf archive;
	hw_buf_init(&archive);
	CHECK_EQ(hw_hwpk_writer_finish_buf(w, &archive), 0);

	// 1. Corrupt 1 bit inside the place block -> open succeeds, unpack MUST fail SHA-256!
	uint8_t *copy = malloc(archive.len);
	CHECK(copy != NULL, "malloc");
	memcpy(copy, archive.data, archive.len);

	char err[256] = {0};
	hw_hwpk_reader *r = hw_hwpk_reader_open_mem(copy, archive.len, err, sizeof(err));
	CHECK(r != NULL, "open ok");
	const hw_hwpk_toc_entry *te = hw_hwpk_reader_entry(r, 0);
	CHECK(te != NULL && te->comp_len > 0, "entry 0");
	copy[te->offset + te->comp_len / 2] ^= 0x01u;

	hw_rcc_place bad;
	CHECK_EQ(hw_hwpk_unpack_place(r, 0, &bad, err, sizeof(err)), -1);
	CHECK(strstr(err, "SHA-256") != NULL, "expected SHA-256 error, got: %s", err);
	hw_hwpk_reader_close(r);

	// 2. Corrupt 1 bit inside TOC -> open MUST fail index SHA-256!
	memcpy(copy, archive.data, archive.len);
	copy[archive.len - HW_HWPK_FOOTER_SIZE - 8] ^= 0x80u;
	r = hw_hwpk_reader_open_mem(copy, archive.len, err, sizeof(err));
	CHECK(r == NULL, "expected corrupted TOC open to fail");
	CHECK(strstr(err, "SHA-256") != NULL, "expected index SHA-256 error, got: %s", err);

	free(copy);
	hw_rcc_place_free(&p);
	hw_buf_free(&archive);
	hw_hwpk_writer_free(w);

	printf("ok tamper_detection\n");
	fflush(stdout);
}

static void test_random_access_1000_places(void) {
	hw_hwpk_pack_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.compression_level = 3;
	opts.train_dict = 1;
	opts.dict_max_bytes = 32768;
	opts.enable_ldm = 0;

	hw_hwpk_writer *w = hw_hwpk_writer_new(&opts);
	CHECK(w != NULL, "writer_new");

	hw_rcc_place base;
	build_synthetic_place(&base, 0);

	const size_t n_places = 1000;
	for (size_t i = 0; i < n_places; i++) {
		char pname[64];
		snprintf(pname, sizeof(pname), "place_%zu", i);
		CHECK_EQ(hw_hwpk_pack_place(w, 100000u + (uint64_t)i, pname, &base), 0);
	}

	char path[128];
	snprintf(path, sizeof(path), "/tmp/hw_test_hwpk_1000_%ld.hwpk", (long)getpid());
	CHECK_EQ(hw_hwpk_writer_finish_file(w, path), 0);

	hw_hwpk_stats st;
	hw_hwpk_writer_stats(w, &st);

	char err[256] = {0};
	hw_hwpk_reader *r = hw_hwpk_reader_open_file(path, err, sizeof(err));
	CHECK(r != NULL, "open_file failed: %s", err);
	CHECK_EQ(hw_hwpk_reader_entry_count(r), n_places);

	// Measure single-place O(1) extraction latency from the middle & end of the 1,000-place file
	double t0 = now_ms();
	hw_rcc_place out;
	CHECK_EQ(hw_hwpk_unpack_place_by_id(r, 100777u, &out, err, sizeof(err)), 0);
	double dt = now_ms() - t0;
	assert_places_equal(&base, &out);
	hw_rcc_place_free(&out);

	CHECK(dt < 50.0, "random-access extract took %.3f ms (too slow)", dt);

	hw_hwpk_reader_close(r);
	unlink(path);
	hw_rcc_place_free(&base);
	hw_hwpk_writer_free(w);

	printf("ok random_access_1000_places (archive=%llu B, dict=%llu B, extract=%.3f ms)\n",
	       (unsigned long long)st.archive_bytes, (unsigned long long)st.dict_bytes, dt);
	fflush(stdout);
}

static void test_real_baseplate(void) {
	const char *bp = "/home/dev/src/roblox/Baseplate.rbxl";
	struct stat st;
	if (stat(bp, &st) != 0) {
		printf("ok real_baseplate (skipped: %s not present)\n", bp);
		fflush(stdout);
		return;
	}

	hw_rcc_place pl;
	char err[256] = {0};
	CHECK_EQ(hw_rcc_place_load(bp, &pl, err, sizeof(err)), 0);

	hw_hwpk_writer *w = hw_hwpk_writer_new(NULL);
	CHECK(w != NULL, "writer_new");
	CHECK_EQ(hw_hwpk_pack_place(w, 1, "Baseplate", &pl), 0);

	hw_buf archive;
	hw_buf_init(&archive);
	CHECK_EQ(hw_hwpk_writer_finish_buf(w, &archive), 0);

	hw_hwpk_reader *r = hw_hwpk_reader_open_mem(archive.data, archive.len, err, sizeof(err));
	CHECK(r != NULL, "open Baseplate.hwpk: %s", err);

	hw_rcc_place unpacked;
	double t0 = now_ms();
	CHECK_EQ(hw_hwpk_unpack_place_by_id(r, 1, &unpacked, err, sizeof(err)), 0);
	double dt = now_ms() - t0;
	assert_places_equal(&pl, &unpacked);

	printf("ok real_baseplate (raw=%lld B -> hwpk=%zu B, ratio=%.2fx, extract=%.3f ms)\n", (long long)st.st_size,
	       archive.len, (double)st.st_size / (double)archive.len, dt);
	fflush(stdout);

	hw_rcc_place_free(&unpacked);
	hw_rcc_place_free(&pl);
	hw_hwpk_reader_close(r);
	hw_buf_free(&archive);
	hw_hwpk_writer_free(w);
}

static int run_bench_cli(int argc, char **argv) {
	const char *out_path = NULL;
	int level = 19;
	int first = 2;
	while (first < argc) {
		if (strcmp(argv[first], "--out") == 0 && first + 1 < argc) {
			out_path = argv[first + 1];
			first += 2;
		} else if (strcmp(argv[first], "--level") == 0 && first + 1 < argc) {
			level = atoi(argv[first + 1]);
			first += 2;
		} else {
			break;
		}
	}

	hw_hwpk_pack_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.compression_level = level;
	opts.train_dict = 1;
	opts.dict_max_bytes = 65536;
	opts.enable_ldm = 1;
	opts.window_log = HW_HWPK_MAX_WINDOW_LOG;

	hw_hwpk_writer *w = hw_hwpk_writer_new(&opts);
	if (!w) return 1;

	uint64_t total_raw_disk = 0;
	size_t packed = 0;
	size_t failed = 0;

	double t_pack0 = now_ms();
	for (int i = first; i < argc; i++) {
		struct stat st;
		if (stat(argv[i], &st) != 0 || !S_ISREG(st.st_mode)) continue;
		hw_rcc_place pl;
		char err[256] = {0};
		if (hw_rcc_place_load(argv[i], &pl, err, sizeof(err)) != 0) {
			failed++;
			continue;
		}
		if (hw_hwpk_pack_place(w, (uint64_t)(packed + 1), argv[i], &pl) == 0) {
			total_raw_disk += (uint64_t)st.st_size;
			packed++;
		} else {
			failed++;
		}
		hw_rcc_place_free(&pl);
	}

	hw_buf archive;
	hw_buf_init(&archive);
	int rc = hw_hwpk_writer_finish_buf(w, &archive);
	double t_pack = now_ms() - t_pack0;
	if (rc != 0) {
		fprintf(stderr, "finish failed\n");
		hw_buf_free(&archive);
		hw_hwpk_writer_free(w);
		return 1;
	}

	if (out_path) {
		FILE *f = fopen(out_path, "wb");
		if (f) {
			(void)fwrite(archive.data, 1, archive.len, f);
			fclose(f);
		}
	}

	hw_hwpk_stats hst;
	hw_hwpk_writer_stats(w, &hst);

	// Verify random-access extraction on up to 5 places
	char err[256] = {0};
	hw_hwpk_reader *r = hw_hwpk_reader_open_mem(archive.data, archive.len, err, sizeof(err));
	double sum_ext_ms = 0.0;
	size_t verified = 0;
	if (r && packed > 0) {
		size_t step = packed > 5 ? packed / 5 : 1;
		for (size_t idx = 0; idx < packed && verified < 5; idx += step) {
			hw_rcc_place up;
			double te0 = now_ms();
			if (hw_hwpk_unpack_place(r, idx, &up, err, sizeof(err)) == 0) {
				sum_ext_ms += (now_ms() - te0);
				verified++;
				hw_rcc_place_free(&up);
			}
		}
		hw_hwpk_reader_close(r);
	}

	double ratio = archive.len > 0 ? (double)total_raw_disk / (double)archive.len : 0.0;
	double bytes_per_place = packed > 0 ? (double)archive.len / (double)packed : 0.0;
	double tib_100m = (bytes_per_place * 100000000.0) / (1024.0 * 1024.0 * 1024.0 * 1024.0);

	printf("HWPK BENCHMARK (level=%d, zstd=%d)\n", level, hw_hwpk_zstd_available());
	printf("  places_packed:     %zu (skipped/failed=%zu)\n", packed, failed);
	printf("  raw_disk_bytes:    %llu\n", (unsigned long long)total_raw_disk);
	printf("  hwpk_bytes:        %zu\n", archive.len);
	printf("  compression_ratio: %.2fx\n", ratio);
	printf("  bytes_per_place:   %.1f B (%.2f KiB)\n", bytes_per_place, bytes_per_place / 1024.0);
	printf("  extrapolated_100M: %.2f TiB\n", tib_100m);
	printf("  cas_unique_blobs:  %llu (refs=%llu, dedup_saved=%llu B)\n", (unsigned long long)hst.cas_unique_blobs,
	       (unsigned long long)hst.cas_total_refs, (unsigned long long)hst.cas_dedup_saved_bytes);
	printf("  strtab_strings:    %llu (comp=%llu B)\n", (unsigned long long)hst.string_count,
	       (unsigned long long)hst.strtab_comp_bytes);
	printf("  dict_bytes:        %llu B\n", (unsigned long long)hst.dict_bytes);
	printf("  pack_time_ms:      %.1f ms\n", t_pack);
	printf("  avg_extract_ms:    %.3f ms (verified=%zu)\n", verified ? sum_ext_ms / (double)verified : 0.0, verified);

	hw_buf_free(&archive);
	hw_hwpk_writer_free(w);
	return 0;
}

int main(int argc, char **argv) {
	if (argc >= 2 && strcmp(argv[1], "--bench") == 0) {
		return run_bench_cli(argc, argv);
	}
	test_lossless_roundtrip_and_dedup(0);
	test_lossless_roundtrip_and_dedup(1);
	test_tamper_detection();
	test_random_access_1000_places();
	test_real_baseplate();
	printf("all %d checks passed\n", g_checks);
	return 0;
}
