/*
 * tests/test_legacy_client.c - Unit and sandbox tests for engine/legacy_client.
 *
 * Verifies:
 *   1. Version parsing and era mapping for 2007-2013+ builds.
 *   2. Recursive build discovery (hw_legacy_client_find_build) and ascending version ordering.
 *   3. Client build asset enumeration (*.dll, *.pak, *.xml, *.dat) with size and mtime.
 *   4. Real binary .rbxl loading + era validation (exact match vs 2007-on-2013 mismatch).
 *   5. Script/LocalScript/ModuleScript Source extraction and Luau VM handoff.
 *   6. Isolated offline sandbox launch under /tmp/holywisp-legacy-<pid>-*, AppSettings.xml,
 *      AppData/Local/Roblox layout, join-stage detection, no-network isolation, and cleanup.
 */
#include "holywisp/hw.h"

#include "engine/legacy_client.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Minimal binary .rbxl writer for real hw_rcc_place_load() tests ---------------------------

typedef struct rbxl_buf {
	uint8_t *data;
	size_t len;
	size_t cap;
} rbxl_buf;

static void rb_push(rbxl_buf *b, const void *p, size_t n) {
	if (b->len + n > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 256;
		while (ncap < b->len + n) ncap *= 2;
		uint8_t *nd = realloc(b->data, ncap);
		CHECK(nd != NULL, "oom");
		b->data = nd;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

static void rb_u8(rbxl_buf *b, uint8_t v) {
	rb_push(b, &v, 1);
}

static void rb_u32_le(rbxl_buf *b, uint32_t v) {
	rb_push(b, &v, 4);
}

static void rb_str(rbxl_buf *b, const char *s) {
	uint32_t l = (uint32_t)strlen(s);
	rb_u32_le(b, l);
	if (l > 0) rb_push(b, s, l);
}

static uint32_t zig32(int32_t v) {
	return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31);
}

static void rb_i32_interleaved(rbxl_buf *b, const int32_t *vals, size_t n) {
	uint8_t *tmp = malloc(n * 4 + 1);
	CHECK(tmp != NULL, "oom");
	for (size_t i = 0; i < n; i++) {
		uint32_t z = zig32(vals[i]);
		tmp[0 * n + i] = (uint8_t)(z >> 24);
		tmp[1 * n + i] = (uint8_t)(z >> 16);
		tmp[2 * n + i] = (uint8_t)(z >> 8);
		tmp[3 * n + i] = (uint8_t)(z & 0xFFu);
	}
	rb_push(b, tmp, n * 4);
	free(tmp);
}

static void rb_refs(rbxl_buf *b, const int32_t *refs, size_t n) {
	int32_t *deltas = malloc((n + 1) * sizeof(int32_t));
	CHECK(deltas != NULL, "oom");
	for (size_t i = 0; i < n; i++) deltas[i] = i == 0 ? refs[0] : (refs[i] - refs[i - 1]);
	rb_i32_interleaved(b, deltas, n);
	free(deltas);
}

static void rb_chunk(rbxl_buf *out, const char name[4], const rbxl_buf *payload) {
	rb_push(out, name, 4);
	rb_u32_le(out, 0); // uncompressed
	rb_u32_le(out, (uint32_t)payload->len);
	rb_u32_le(out, 0);
	if (payload->len > 0) rb_push(out, payload->data, payload->len);
}

static void rb_write_header(rbxl_buf *out, int32_t n_classes, int32_t n_inst) {
	static const uint8_t magic[16] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xFF, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0};
	rb_push(out, magic, 16);
	rb_u32_le(out, (uint32_t)n_classes);
	rb_u32_le(out, (uint32_t)n_inst);
	rb_u32_le(out, 0);
	rb_u32_le(out, 0);
}

static void rb_write_end(rbxl_buf *out) {
	rbxl_buf payload = {0};
	rb_push(&payload, "</roblox>", 9);
	rb_chunk(out, "END\0", &payload);
	free(payload.data);
}

static void write_file_bytes(const char *path, const void *data, size_t len, mode_t mode) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
	CHECK(fd >= 0, "open %s: %s", path, strerror(errno));
	if (len > 0) {
		ssize_t w = write(fd, data, len);
		CHECK_EQ((size_t)w, len);
	}
	CHECK_EQ(close(fd), 0);
}

static void rm_tree(const char *path) {
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", path);
	int rc = system(cmd);
	(void)rc;
}

static void build_classic_2007_rbxl(const char *path) {
	// Classes: 0=Workspace(ref 0), 1=HopperBin(ref 1), 2=Script(ref 2,3), 3=LocalScript(ref 4), 4=ModuleScript(ref 5)
	rbxl_buf f = {0};
	rb_write_header(&f, 5, 6);

	// INST Workspace
	{
		rbxl_buf c = {0};
		int32_t refs[1] = {0};
		rb_u32_le(&c, 0);
		rb_str(&c, "Workspace");
		rb_u8(&c, 1);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	// INST HopperBin
	{
		rbxl_buf c = {0};
		int32_t refs[1] = {1};
		rb_u32_le(&c, 1);
		rb_str(&c, "HopperBin");
		rb_u8(&c, 0);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	// INST Script (refs 2, 3)
	{
		rbxl_buf c = {0};
		int32_t refs[2] = {2, 3};
		rb_u32_le(&c, 2);
		rb_str(&c, "Script");
		rb_u8(&c, 0);
		rb_u32_le(&c, 2);
		rb_refs(&c, refs, 2);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	// INST LocalScript (ref 4)
	{
		rbxl_buf c = {0};
		int32_t refs[1] = {4};
		rb_u32_le(&c, 3);
		rb_str(&c, "LocalScript");
		rb_u8(&c, 0);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	// INST ModuleScript (ref 5)
	{
		rbxl_buf c = {0};
		int32_t refs[1] = {5};
		rb_u32_le(&c, 4);
		rb_str(&c, "ModuleScript");
		rb_u8(&c, 0);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}

	// PROP Workspace.PlaceVersion = 2007
	{
		rbxl_buf c = {0};
		int32_t v[1] = {2007};
		rb_u32_le(&c, 0);
		rb_str(&c, "PlaceVersion");
		rb_u8(&c, HW_RCC_PT_INT32);
		rb_i32_interleaved(&c, v, 1);
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP Workspace.RobloxPlaceId = 1818 (Crossroads)
	{
		rbxl_buf c = {0};
		int32_t v[1] = {1818};
		rb_u32_le(&c, 0);
		rb_str(&c, "RobloxPlaceId");
		rb_u8(&c, HW_RCC_PT_INT32);
		rb_i32_interleaved(&c, v, 1);
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP Script.Name
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 2);
		rb_str(&c, "Name");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "MainGame");
		rb_str(&c, "OldDisabled");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP Script.Disabled
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 2);
		rb_str(&c, "Disabled");
		rb_u8(&c, HW_RCC_PT_BOOL);
		rb_u8(&c, 0);
		rb_u8(&c, 1);
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP Script.Source
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 2);
		rb_str(&c, "Source");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "local h = \"HopperBin\"\nLEGACY_MAIN = 42\nprint(\"main=\" .. tostring(LEGACY_MAIN))");
		rb_str(&c, "LEGACY_DISABLED = 1");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP LocalScript.Name + Source
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 3);
		rb_str(&c, "Name");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "HudClient");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 3);
		rb_str(&c, "Source");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "LEGACY_HUD = 7 * 6\nprint(\"hud=\" .. tostring(LEGACY_HUD))");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	// PROP ModuleScript.Name + Source
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 4);
		rb_str(&c, "Name");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "SharedLib");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	{
		rbxl_buf c = {0};
		rb_u32_le(&c, 4);
		rb_str(&c, "Source");
		rb_u8(&c, HW_RCC_PT_STRING);
		rb_str(&c, "return { era = 2007 }");
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}

	rb_write_end(&f);
	write_file_bytes(path, f.data, f.len, 0644);
	free(f.data);
}

static void build_modern_2013_rbxl(const char *path) {
	rbxl_buf f = {0};
	rb_write_header(&f, 2, 2);

	{
		rbxl_buf c = {0};
		int32_t refs[1] = {0};
		rb_u32_le(&c, 0);
		rb_str(&c, "Workspace");
		rb_u8(&c, 1);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	{
		rbxl_buf c = {0};
		int32_t refs[1] = {1};
		rb_u32_le(&c, 1);
		rb_str(&c, "RemoteEvent");
		rb_u8(&c, 0);
		rb_u32_le(&c, 1);
		rb_refs(&c, refs, 1);
		rb_chunk(&f, "INST", &c);
		free(c.data);
	}
	{
		rbxl_buf c = {0};
		int32_t v[1] = {2013};
		rb_u32_le(&c, 0);
		rb_str(&c, "PlaceVersion");
		rb_u8(&c, HW_RCC_PT_INT32);
		rb_i32_interleaved(&c, v, 1);
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}
	{
		rbxl_buf c = {0};
		int32_t v[1] = {120000000};
		rb_u32_le(&c, 0);
		rb_str(&c, "RobloxPlaceId");
		rb_u8(&c, HW_RCC_PT_INT32);
		rb_i32_interleaved(&c, v, 1);
		rb_chunk(&f, "PROP", &c);
		free(c.data);
	}

	rb_write_end(&f);
	write_file_bytes(path, f.data, f.len, 0644);
	free(f.data);
}

// ---- Test 1: Version parsing & era mapping ----------------------------------------------------

static void test_version_and_era(void) {
	hw_legacy_version v;

	CHECK_EQ(hw_legacy_version_parse("August 18 2007 (0.3.488.0).zip", &v), 0);
	CHECK_EQ(v.major, 0u);
	CHECK_EQ(v.minor, 3u);
	CHECK_EQ(v.patch, 488u);
	CHECK_EQ(v.build, 0u);
	CHECK_EQ(v.year, 2007u);
	CHECK_EQ(hw_legacy_era_from_version(&v), HW_LEGACY_ERA_2006_2007);

	CHECK_EQ(hw_legacy_version_parse("0.3.503.0-whole.elling.7z", &v), 0);
	CHECK_EQ(v.patch, 503u);
	CHECK_EQ(hw_legacy_era_from_version(&v), HW_LEGACY_ERA_2006_2007);

	CHECK_EQ(hw_legacy_version_parse("RobloxPlayerBeta-0.130.0.0", &v), 0);
	CHECK_EQ(v.minor, 130u);
	CHECK_EQ(hw_legacy_era_from_version(&v), HW_LEGACY_ERA_2012_2013);

	CHECK_EQ(hw_legacy_version_parse("unversioned-folder", &v), -1);
	CHECK_STR(hw_legacy_era_name(HW_LEGACY_ERA_2006_2007), "2006-2007");
	CHECK_STR(hw_legacy_era_name(HW_LEGACY_ERA_2012_2013), "2012-2013");
}

// ---- Test 2: Build discovery ordering ---------------------------------------------------------

static void test_build_discovery_ordering(void) {
	char root[256];
	hw_test_tmp(root, sizeof(root), "hw-legacy-builds");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");

	// Create unsorted archives and extracted build dirs.
	char p[512];
	snprintf(p, sizeof(p), "%s/ROBLOX-2013-0.130.0.0.zip", root);
	write_file_bytes(p, "zip2013", 7, 0644);

	snprintf(p, sizeof(p), "%s/August 18 2007 (0.3.488.0).zip", root);
	write_file_bytes(p, "zip2007a", 8, 0644);

	snprintf(p, sizeof(p), "%s/0.3.503.0-whole.elling.7z", root);
	write_file_bytes(p, "7z2007b", 7, 0644);

	// Extracted 2010 build directory inside a nested subdir.
	snprintf(p, sizeof(p), "%s/extracted", root);
	CHECK_EQ(mkdir(p, 0755), 0);
	snprintf(p, sizeof(p), "%s/extracted/2010-client-0.45.0.0", root);
	CHECK_EQ(mkdir(p, 0755), 0);
	snprintf(p, sizeof(p), "%s/extracted/2010-client-0.45.0.0/RobloxPlayer.exe", root);
	write_file_bytes(p, "MZ", 2, 0644);

	// Extracted 2008 build directory.
	snprintf(p, sizeof(p), "%s/extracted/2008-client-0.3.712.0", root);
	CHECK_EQ(mkdir(p, 0755), 0);
	snprintf(p, sizeof(p), "%s/extracted/2008-client-0.3.712.0/AppSettings.xml", root);
	write_file_bytes(p, "<Settings/>", 11, 0644);

	hw_legacy_build_list *list = hw_legacy_client_find_build(root);
	CHECK(list != NULL, "find_build returned NULL");
	CHECK_EQ(list->count, 5u);

	// Verify strict ascending version ordering: 0.3.488.0 < 0.3.503.0 < 0.3.712.0 < 0.45.0.0 < 0.130.0.0
	CHECK_EQ(list->builds[0].ver.patch, 488u);
	CHECK_EQ(list->builds[0].is_archive, 1);
	CHECK_EQ(list->builds[1].ver.patch, 503u);
	CHECK_EQ(list->builds[1].is_archive, 1);
	CHECK_EQ(list->builds[2].ver.patch, 712u);
	CHECK_EQ(list->builds[2].is_archive, 0);
	CHECK_EQ(list->builds[3].ver.minor, 45u);
	CHECK_EQ(list->builds[3].is_archive, 0);
	CHECK_EQ(list->builds[4].ver.minor, 130u);
	CHECK_EQ(list->builds[4].is_archive, 1);

	for (size_t i = 1; i < list->count; i++) {
		CHECK(hw_legacy_version_cmp(&list->builds[i - 1].ver, &list->builds[i].ver) <= 0, "builds not sorted");
	}

	const hw_legacy_build *pick2010 = hw_legacy_build_list_pick_for_era(list, HW_LEGACY_ERA_2010_2011);
	CHECK(pick2010 != NULL, "pick2010 NULL");
	CHECK_EQ(pick2010->ver.minor, 45u);
	CHECK_EQ(pick2010->is_archive, 0);

	const hw_legacy_build *pick2007 = hw_legacy_build_list_pick_for_era(list, HW_LEGACY_ERA_2006_2007);
	CHECK(pick2007 != NULL, "pick2007 NULL");
	CHECK_EQ(pick2007->era, HW_LEGACY_ERA_2006_2007);

	hw_legacy_build_list_free(list);
	rm_tree(root);
}

// ---- Test 3: Asset enumeration (*.dll, *.pak, *.xml, *.dat) -----------------------------------

static void test_asset_enumeration(void) {
	char dir[256];
	hw_test_tmp(dir, sizeof(dir), "hw-legacy-assets");
	CHECK(mkdtemp(dir) != NULL, "mkdtemp failed");

	char p[512];
	snprintf(p, sizeof(p), "%s/content", dir);
	CHECK_EQ(mkdir(p, 0755), 0);
	snprintf(p, sizeof(p), "%s/RobloxProxy.dll", dir);
	write_file_bytes(p, "DLLDATA123", 10, 0644);
	snprintf(p, sizeof(p), "%s/AppSettings.xml", dir);
	write_file_bytes(p, "<Settings/>", 11, 0644);
	snprintf(p, sizeof(p), "%s/content/shaders.pak", dir);
	write_file_bytes(p, "PAK!", 4, 0644);
	snprintf(p, sizeof(p), "%s/content/font.dat", dir);
	write_file_bytes(p, "DAT00", 5, 0644);
	snprintf(p, sizeof(p), "%s/readme.txt", dir);
	write_file_bytes(p, "ignored", 7, 0644);

	hw_legacy_client c;
	char err[128] = {0};
	CHECK_EQ(hw_legacy_client_init(&c, NULL, dir, err, sizeof(err)), 0);
	CHECK_EQ(hw_legacy_client_scan_assets(&c), 0);
	CHECK_EQ(c.assets.count, 4u);
	CHECK_EQ(c.assets.total_bytes, 30u);

	const hw_legacy_asset *dll = hw_legacy_asset_index_find(&c.assets, "RobloxProxy.dll");
	CHECK(dll != NULL, "RobloxProxy.dll not indexed");
	CHECK_EQ(dll->kind, HW_LEGACY_ASSET_DLL);
	CHECK_EQ(dll->size, 10u);
	CHECK(dll->mtime > 0, "mtime should be positive");

	const hw_legacy_asset *pak = hw_legacy_asset_index_find(&c.assets, "shaders.pak");
	CHECK(pak != NULL, "shaders.pak not indexed");
	CHECK_EQ(pak->kind, HW_LEGACY_ASSET_PAK);
	CHECK_STR(pak->rel_path, "content/shaders.pak");

	CHECK(hw_legacy_asset_index_find(&c.assets, "readme.txt") == NULL, "txt must not be indexed");

	hw_legacy_client_free(&c);
	rm_tree(dir);
}

// ---- Test 4: Era mismatch detection (2007 place vs 2013 client) -------------------------------

static void test_era_mismatch_detection(void) {
	char root[256];
	hw_test_tmp(root, sizeof(root), "hw-legacy-era");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");

	char place_2007[512];
	char place_2013[512];
	char dir_2007[512];
	char dir_2013[512];
	snprintf(place_2007, sizeof(place_2007), "%s/crossroads.rbxl", root);
	snprintf(place_2013, sizeof(place_2013), "%s/modern2013.rbxl", root);
	snprintf(dir_2007, sizeof(dir_2007), "%s/August 18 2007 (0.3.488.0)", root);
	snprintf(dir_2013, sizeof(dir_2013), "%s/RobloxClient-2013-0.130.0.0", root);
	CHECK_EQ(mkdir(dir_2007, 0755), 0);
	CHECK_EQ(mkdir(dir_2013, 0755), 0);

	build_classic_2007_rbxl(place_2007);
	build_modern_2013_rbxl(place_2013);

	char err[128] = {0};
	hw_legacy_client c;
	hw_legacy_validation val;

	// 2007 place on 2007 client -> exact match.
	CHECK_EQ(hw_legacy_client_init(&c, place_2007, dir_2007, err, sizeof(err)), 0);
	CHECK_EQ(c.has_place, 1);
	CHECK_EQ(hw_legacy_client_validate_place(&c, &val), 0);
	CHECK_EQ(val.compat, HW_LEGACY_COMPAT_EXACT);
	CHECK_EQ(val.place_era, HW_LEGACY_ERA_2006_2007);
	CHECK_EQ(val.client_era, HW_LEGACY_ERA_2006_2007);
	CHECK_EQ(val.place_info.place_version, 2007);
	CHECK_EQ(val.place_info.roblox_place_id, 1818);
	hw_legacy_client_free(&c);

	// 2007 place on 2013 client -> era mismatch + launch refused with fallback recommended.
	CHECK_EQ(hw_legacy_client_init(&c, place_2007, dir_2013, err, sizeof(err)), 0);
	CHECK_EQ(hw_legacy_client_validate_place(&c, &val), 0);
	CHECK_EQ(val.compat, HW_LEGACY_COMPAT_MISMATCH);
	CHECK_EQ(val.place_era, HW_LEGACY_ERA_2006_2007);
	CHECK_EQ(val.client_era, HW_LEGACY_ERA_2012_2013);
	CHECK(strstr(val.reason, "era mismatch") != NULL, "missing era mismatch text: %s", val.reason);

	hw_legacy_launch_result lres;
	CHECK_EQ(hw_legacy_client_launch(&c, NULL, &lres), -1);
	CHECK_EQ(lres.launched, 0);
	CHECK_EQ(lres.fallback_recommended, 1);
	CHECK(strstr(lres.error, "era mismatch") != NULL, "launch error should mention era mismatch: %s", lres.error);
	hw_legacy_client_free(&c);

	// 2013 place on 2007 client -> era mismatch.
	CHECK_EQ(hw_legacy_client_init(&c, place_2013, dir_2007, err, sizeof(err)), 0);
	CHECK_EQ(hw_legacy_client_validate_place(&c, &val), 0);
	CHECK_EQ(val.compat, HW_LEGACY_COMPAT_MISMATCH);
	CHECK_EQ(val.place_era, HW_LEGACY_ERA_2012_2013);
	CHECK_EQ(val.client_era, HW_LEGACY_ERA_2006_2007);
	hw_legacy_client_free(&c);

	// 2013 place on 2013 client -> exact match.
	CHECK_EQ(hw_legacy_client_init(&c, place_2013, dir_2013, err, sizeof(err)), 0);
	CHECK_EQ(hw_legacy_client_validate_place(&c, &val), 0);
	CHECK_EQ(val.compat, HW_LEGACY_COMPAT_EXACT);
	hw_legacy_client_free(&c);

	rm_tree(root);
}

// ---- Test 5: Script source extraction & Luau VM handoff ---------------------------------------

typedef struct mock_luau_state {
	size_t call_count;
	size_t total_bytes;
	char joined[512];
} mock_luau_state;

static hw_luau_err mock_luau_exec(hw_luau_vm *vm, const char *src, size_t len) {
	mock_luau_state *st = (mock_luau_state *)vm;
	st->call_count++;
	st->total_bytes += len;
	size_t cur = strlen(st->joined);
	if (cur + len + 2 < sizeof(st->joined)) {
		if (cur > 0) st->joined[cur++] = '|';
		memcpy(st->joined + cur, src, len);
		st->joined[cur + len] = '\0';
	}
	return HW_LUAU_OK;
}

static void test_script_extraction_and_handoff(void) {
	char root[256];
	hw_test_tmp(root, sizeof(root), "hw-legacy-scripts");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");

	char place_path[512];
	snprintf(place_path, sizeof(place_path), "%s/scripts_place.rbxl", root);
	build_classic_2007_rbxl(place_path);

	hw_rcc_place place;
	char err[128] = {0};
	CHECK_EQ(hw_rcc_place_load(place_path, &place, err, sizeof(err)), 0);

	hw_legacy_script_list slist;
	CHECK_EQ(hw_legacy_client_extract_scripts(&place, &slist), 0);
	CHECK_EQ(slist.count, 4u);
	CHECK_STR(slist.scripts[0].name, "MainGame");
	CHECK_EQ(slist.scripts[0].kind, HW_LEGACY_SCRIPT_SERVER);
	CHECK_EQ(slist.scripts[0].disabled, 0);
	CHECK(strstr(slist.scripts[0].source, "LEGACY_MAIN = 42") != NULL, "bad MainGame source");

	CHECK_STR(slist.scripts[1].name, "OldDisabled");
	CHECK_EQ(slist.scripts[1].disabled, 1);

	CHECK_STR(slist.scripts[2].name, "HudClient");
	CHECK_EQ(slist.scripts[2].kind, HW_LEGACY_SCRIPT_LOCAL);

	CHECK_STR(slist.scripts[3].name, "SharedLib");
	CHECK_EQ(slist.scripts[3].kind, HW_LEGACY_SCRIPT_MODULE);
	hw_legacy_script_list_free(&slist);

	// 1. Hand extracted scripts to the REAL sandboxed Luau VM (engine/luau_vm.h).
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "hw_luau_vm_new failed");
	hw_legacy_script_run_result rres;
	CHECK_EQ(hw_legacy_client_exec_in_luau(&place, vm, HW_LEGACY_RUN_DEFAULT, &rres), 0);
	CHECK_EQ(rres.extracted, 4u);
	CHECK_EQ(rres.executed, 2u);
	CHECK_EQ(rres.skipped_disabled, 1u);
	CHECK_EQ(rres.skipped_kind, 1u);
	CHECK_EQ(rres.failed, 0u);
	CHECK_EQ(rres.first_err, HW_LUAU_OK);

	hw_luau_val v_main = hw_luau_vm_get_global(vm, "LEGACY_MAIN");
	hw_luau_val v_hud = hw_luau_vm_get_global(vm, "LEGACY_HUD");
	hw_luau_val v_dis = hw_luau_vm_get_global(vm, "LEGACY_DISABLED");
	CHECK_EQ(v_main.type, HW_LUAU_NUM);
	CHECK_EQ((int)v_main.as.n, 42);
	CHECK_EQ(v_hud.type, HW_LUAU_NUM);
	CHECK_EQ((int)v_hud.as.n, 42);
	CHECK_EQ(v_dis.type, HW_LUAU_NIL);
	CHECK(strstr(hw_luau_vm_output(vm), "main=42") != NULL, "missing main=42 in Luau output: %s",
	      hw_luau_vm_output(vm));
	CHECK(strstr(hw_luau_vm_output(vm), "hud=42") != NULL, "missing hud=42 in Luau output: %s", hw_luau_vm_output(vm));
	hw_luau_vm_free(vm);

	// 2. Also verify custom callback + ModuleScript inclusion flag.
	mock_luau_state st;
	memset(&st, 0, sizeof(st));
	CHECK_EQ(hw_legacy_client_run_scripts(
	             &place, (hw_luau_vm *)&st, mock_luau_exec,
	             HW_LEGACY_RUN_SERVER_SCRIPTS | HW_LEGACY_RUN_LOCAL_SCRIPTS | HW_LEGACY_RUN_MODULE_SCRIPTS, &rres),
	         0);
	CHECK_EQ(rres.executed, 3u);
	CHECK_EQ(rres.skipped_disabled, 1u);
	CHECK_EQ(rres.skipped_kind, 0u);
	CHECK(strstr(st.joined, "era = 2007") != NULL, "SharedLib not executed");

	hw_rcc_place_free(&place);
	rm_tree(root);
}

// ---- Test 6: Sandbox creation, offline isolation, join detection & cleanup --------------------

static void test_sandbox_launch_and_cleanup(void) {
	char root[256];
	hw_test_tmp(root, sizeof(root), "hw-legacy-sbtest");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");

	char place_path[512];
	char client_dir[512];
	snprintf(place_path, sizeof(place_path), "%s/crossroads.rbxl", root);
	snprintf(client_dir, sizeof(client_dir), "%s/August 18 2007 (0.3.488.0)", root);
	CHECK_EQ(mkdir(client_dir, 0755), 0);
	build_classic_2007_rbxl(place_path);

	// Install a stub native runner inside client_dir that verifies the sandbox contract
	// (AppSettings.xml offline mode, AppData/Local/Roblox layout, isolated HOME, no-network env,
	// and if netns is active, no default route in /proc/net/route).
	char runner[640];
	snprintf(runner, sizeof(runner), "%s/roblox-client", client_dir);
	static const char stub_script[] =
	    "#!/bin/sh\n"
	    "set -eu\n"
	    "grep -q '<OfflineMode>true</OfflineMode>' AppSettings.xml\n"
	    "grep -q '<DisableNetwork>true</DisableNetwork>' AppSettings.xml\n"
	    "grep -q '<BaseUrl>http://127.0.0.1:0/</BaseUrl>' AppSettings.xml\n"
	    "test -d \"$LOCALAPPDATA/Roblox/logs\"\n"
	    "test -f \"$LOCALAPPDATA/Roblox/GlobalBasicSettings_13.xml\"\n"
	    "test -f \"$HW_LEGACY_PLACE_FILE\"\n"
	    "test \"$ROBLOX_OFFLINE\" = '1'\n"
	    "test \"$http_proxy\" = 'http://127.0.0.1:0'\n"
	    "case \"$HOME\" in\n"
	    "  /tmp/holywisp-legacy-*) ;;\n"
	    "  *) echo 'HOME escaped sandbox' >&2; exit 9 ;;\n"
	    "esac\n"
	    "echo 'NetworkClient: Connection accepted (offline local)' > \"$LOCALAPPDATA/Roblox/logs/run.log\"\n"
	    "echo 'offline_verified=1 stage=join Loading place ok'\n"
	    "exit 0\n";
	write_file_bytes(runner, stub_script, strlen(stub_script), 0755);

	hw_legacy_client c;
	char err[128] = {0};
	CHECK_EQ(hw_legacy_client_init(&c, place_path, client_dir, err, sizeof(err)), 0);

	hw_legacy_launch_opts opts;
	hw_legacy_launch_opts_default(&opts);
	opts.timeout_ms = 5000u;

	hw_legacy_launch_result res;
	CHECK_EQ(hw_legacy_client_launch(&c, &opts, &res), 0);
	CHECK_EQ(res.launched, 1);
	CHECK_EQ(res.exit_code, 0);
	CHECK_EQ(res.timed_out, 0);
	CHECK_EQ(res.reached_join, 1);
	CHECK_EQ(res.sandbox_cleaned, 1);
	CHECK(strncmp(res.sandbox_path, HW_LEGACY_SANDBOX_PREFIX, strlen(HW_LEGACY_SANDBOX_PREFIX)) == 0,
	      "unexpected sandbox_path: %s", res.sandbox_path);
	CHECK(strstr(res.stdout_tail, "offline_verified=1") != NULL, "missing offline_verified: %s", res.stdout_tail);

	// Verify sandbox directory is genuinely gone from /tmp after launch.
	struct stat st;
	CHECK(stat(res.sandbox_path, &st) != 0 && errno == ENOENT, "sandbox dir was not cleaned up: %s", res.sandbox_path);

	hw_legacy_client_free(&c);

	// Also verify missing-executable build cleans up sandbox and recommends Luau fallback.
	char empty_dir[512];
	snprintf(empty_dir, sizeof(empty_dir), "%s/2007-no-bin (0.3.488.0)", root);
	CHECK_EQ(mkdir(empty_dir, 0755), 0);
	CHECK_EQ(hw_legacy_client_init(&c, place_path, empty_dir, err, sizeof(err)), 0);
	CHECK_EQ(hw_legacy_client_launch(&c, &opts, &res), -1);
	CHECK_EQ(res.launched, 0);
	CHECK_EQ(res.fallback_recommended, 1);
	CHECK_EQ(res.sandbox_cleaned, 1);
	CHECK(stat(res.sandbox_path, &st) != 0 && errno == ENOENT, "fallback sandbox dir not cleaned up");
	hw_legacy_client_free(&c);

	rm_tree(root);
}

int main(void) {
	RUN(test_version_and_era);
	RUN(test_build_discovery_ordering);
	RUN(test_asset_enumeration);
	RUN(test_era_mismatch_detection);
	RUN(test_script_extraction_and_handoff);
	RUN(test_sandbox_launch_and_cleanup);
	return 0;
}
