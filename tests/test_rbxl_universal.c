/*
 * tests/test_rbxl_universal.c - Unit and real-world compatibility tests for the universal
 * Roblox place/model loader (src/apps/rcc_place_xml.{h,c} + src/apps/rcc_rooms.c).
 *
 * Covers:
 *   - Auto-detection of XML (.rbxlx/.rbxmx/legacy XML .rbxl) vs binary (<roblox!)
 *   - Streaming XML parsing of all Roblox property types, nested Items, CDATA, entity unescaping,
 *     forward <Ref> resolution, <SharedStrings> resolution, and script extraction
 *   - Binary .rbxl/.rbxm loading with uncompressed, LZ4, and Zstd chunks + property types 0x01..0x22
 *   - Real-world /home/dev/src/roblox/Baseplate.rbxl loading (when present)
 *   - Optional CLI batch mode (`--scan <file>...`) for real-archive stress testing
 */
#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include "apps/rcc_place_xml.h"
#include "apps/rcc_rooms.h"
#include "engine/legacy_client.h"
#include "test.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int approx(float a, float b) {
	return fabsf(a - b) < 1e-4f;
}

static void write_tmp_file(char *path_buf, size_t path_cap, const char *suffix, const void *data, size_t len) {
	snprintf(path_buf, path_cap, "/tmp/hw_rbxl_univ_%ld_%s", (long)getpid(), suffix);
	FILE *f = fopen(path_buf, "wb");
	CHECK(f != NULL, "fopen %s failed", path_buf);
	CHECK_EQ(fwrite(data, 1, len, f), len);
	int frc = fclose(f);
	CHECK_EQ(frc, 0);
}

static void test_xml_detection(void) {
	const char *plain = "<roblox version=\"4\"></roblox>";
	CHECK_EQ(hw_rcc_place_is_xml((const uint8_t *)plain, strlen(plain)), 1);

	const char *bom_decl = "\xEF\xBB\xBF  <?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
	                       "<!-- Saved by UniversalSynSaveInstance --><roblox version=\"4\">";
	CHECK_EQ(hw_rcc_place_is_xml((const uint8_t *)bom_decl, strlen(bom_decl)), 1);

	const uint8_t bin_magic[16] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n', 0, 0};
	CHECK_EQ(hw_rcc_place_is_xml(bin_magic, sizeof(bin_magic)), 0);

	const char *junk = "not a roblox file at all";
	CHECK_EQ(hw_rcc_place_is_xml((const uint8_t *)junk, strlen(junk)), 0);

	CHECK_EQ(hw_rcc_place_is_xml(NULL, 0), 0);
	printf("ok xml_detection\n");
	fflush(stdout);
}

static void test_xml_full_properties_and_scripts(void) {
	static const char xml[] =
	    "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
	    "<!-- Saved by UniversalSynSaveInstance --><roblox version=\"4\">\n"
	    "  <External>null</External>\n"
	    "  <Meta name=\"ExplicitAutoJoints\">true</Meta>\n"
	    "  <Item class=\"Workspace\" referent=\"RBX_WS\">\n"
	    "    <Properties>\n"
	    "      <string name=\"Name\">Workspace &amp; &lt;World&gt; &#65; &#x42;</string>\n"
	    "      <float name=\"Gravity\">196.2</float>\n"
	    "      <double name=\"DistributedGameTime\">12.5</double>\n"
	    "      <bool name=\"StreamingEnabled\">true</bool>\n"
	    "      <int name=\"CollisionGroupId\">7</int>\n"
	    "      <int64 name=\"SourceAssetId\">-1234567890123</int64>\n"
	    "      <token name=\"FluidForces\">2</token>\n"
	    "      <Ref name=\"CurrentCamera\">RBX_CAM</Ref>\n"
	    "      <Ref name=\"PrimaryPart\">null</Ref>\n"
	    "      <Vector3 name=\"GlobalWind\"><X>1.5</X><Y>-2.0</Y><Z>3.25</Z></Vector3>\n"
	    "      <Vector2 name=\"ScreenSize\"><X>1920</X><Y>1080</Y></Vector2>\n"
	    "      <Color3 name=\"FogColor\"><R>0.25</R><G>0.5</G><B>0.75</B></Color3>\n"
	    "      <Color3 name=\"LegacyColor\">4294901760</Color3>\n"
	    "      <Color3uint8 name=\"Color3uint8\">4288914085</Color3uint8>\n"
	    "      <UDim name=\"CornerRadius\"><S>0.5</S><O>12</O></UDim>\n"
	    "      <UDim2 name=\"Size\"><XS>1.0</XS><XO>-10</XO><YS>0.25</YS><YO>40</YO></UDim2>\n"
	    "      <CoordinateFrame name=\"CFrame\">\n"
	    "        <X>10</X><Y>20</Y><Z>30</Z>\n"
	    "        <R00>1</R00><R01>0</R01><R02>0</R02>\n"
	    "        <R10>0</R10><R11>1</R11><R12>0</R12>\n"
	    "        <R20>0</R20><R21>0</R21><R22>1</R22>\n"
	    "      </CoordinateFrame>\n"
	    "      <OptionalCoordinateFrame name=\"WorldPivotData\">\n"
	    "        <CFrame><X>1</X><Y>2</Y><Z>3</Z><R00>1</R00><R11>1</R11><R22>1</R22></CFrame>\n"
	    "      </OptionalCoordinateFrame>\n"
	    "      <OptionalCoordinateFrame name=\"EmptyPivot\"><null></null></OptionalCoordinateFrame>\n"
	    "      <Content name=\"MeshId\"><url>rbxassetid://123456</url></Content>\n"
	    "      <Content name=\"EmptyContent\"><null></null></Content>\n"
	    "      <BinaryString name=\"Tags\">SGVsbG8=</BinaryString>\n"
	    "      <SharedString name=\"PhysicsData\">MD5KEY_ONE</SharedString>\n"
	    "      <UniqueId name=\"UniqueId\">0123456789abcdef0123456789abcdef</UniqueId>\n"
	    "      <SecurityCapabilities name=\"Capabilities\">42</SecurityCapabilities>\n"
	    "      <Font name=\"FontFace\"><Family><url>rbxasset://fonts/SourceSans.json</url></Family></Font>\n"
	    "      <NumberRange name=\"Lifetime\">1.5 4.5 </NumberRange>\n"
	    "      <Vector3int16 name=\"GridPos\"><X>-5</X><Y>10</Y><Z>20</Z></Vector3int16>\n"
	    "      <Faces name=\"Faces\"><faces>63</faces></Faces>\n"
	    "      <Axes name=\"Axes\"><axes>7</axes></Axes>\n"
	    "      <FutureUnknownProp name=\"Ignored\"><Nested>123</Nested></FutureUnknownProp>\n"
	    "    </Properties>\n"
	    "    <Item class=\"Camera\" referent=\"RBX_CAM\">\n"
	    "      <Properties><string name=\"Name\">MainCamera</string></Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"Script\" referent=\"RBX_S1\">\n"
	    "      <Properties>\n"
	    "        <string name=\"Name\"><![CDATA[ServerMain]]></string>\n"
	    "        <ProtectedString name=\"Source\"><![CDATA[print(\"a < b && c\")]]]]><![CDATA[>--ok]]></ProtectedString>\n"
	    "        <bool name=\"Disabled\">false</bool>\n"
	    "      </Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"LocalScript\" referent=\"RBX_S2\">\n"
	    "      <Properties>\n"
	    "        <string name=\"Name\">ClientHUD</string>\n"
	    "        <ProtectedString name=\"Source\">local x = 1 &lt; 2 and &quot;hi&quot;</ProtectedString>\n"
	    "        <bool name=\"Disabled\">true</bool>\n"
	    "      </Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"ModuleScript\" referent=\"RBX_S3\">\n"
	    "      <Properties>\n"
	    "        <string name=\"Name\">Util</string>\n"
	    "        <ProtectedString name=\"Source\"><![CDATA[return { v = 42 }]]></ProtectedString>\n"
	    "      </Properties>\n"
	    "    </Item>\n"
	    "  </Item>\n"
	    "  <SharedStrings>\n"
	    "    <SharedString md5=\"MD5KEY_ONE\">U2hhcmVkUGF5bG9hZA==</SharedString>\n"
	    "  </SharedStrings>\n"
	    "</roblox>\n";

	// Test in-memory parser and file-based auto-detect (both .rbxlx and legacy XML .rbxl).
	char path_rbxlx[128];
	char path_legacy[128];
	write_tmp_file(path_rbxlx, sizeof(path_rbxlx), "test.rbxlx", xml, sizeof(xml) - 1);
	write_tmp_file(path_legacy, sizeof(path_legacy), "legacy.rbxl", xml, sizeof(xml) - 1);

	for (int mode = 0; mode < 3; mode++) {
		hw_rcc_place pl;
		char err[128] = "";
		int rc = -1;
		if (mode == 0)
			rc = hw_rcc_place_load_xml_mem((const uint8_t *)xml, sizeof(xml) - 1, &pl, err, sizeof(err));
		else if (mode == 1)
			rc = hw_rcc_place_load(path_rbxlx, &pl, err, sizeof(err));
		else
			rc = hw_rcc_place_load(path_legacy, &pl, err, sizeof(err));
		CHECK(rc == 0, "mode %d failed: %s", mode, err);
		CHECK_EQ(pl.instance_count, 5u);
		CHECK_EQ(pl.class_count, 5u);
		CHECK_EQ(pl.shared_string_count, 1u);
		CHECK_EQ(strcmp(pl.shared_strings[0], "SharedPayload"), 0);

		const hw_rcc_instance *ws = &pl.instances[0];
		CHECK_EQ(ws->ref, 0);
		CHECK_EQ(ws->parent, -1);

		char name[128];
		hw_rcc_instance_name(ws, name, sizeof(name));
		CHECK_EQ(strcmp(name, "Workspace & <World> A B"), 0);

		// Forward Ref resolved to Camera (ref 1)
		const hw_rcc_prop *cam_ref = hw_rcc_instance_prop(ws, "CurrentCamera");
		CHECK(cam_ref && cam_ref->type == HW_RCC_PT_REF && cam_ref->raw_len == 4, "CurrentCamera ref missing");
		int32_t cam_id = -99;
		memcpy(&cam_id, cam_ref->raw, 4);
		CHECK_EQ(cam_id, 1);

		const hw_rcc_prop *null_ref = hw_rcc_instance_prop(ws, "PrimaryPart");
		CHECK(null_ref && null_ref->type == HW_RCC_PT_REF && null_ref->raw_len == 4, "PrimaryPart ref missing");
		int32_t null_id = 99;
		memcpy(&null_id, null_ref->raw, 4);
		CHECK_EQ(null_id, -1);

		// CFrame
		const hw_rcc_prop *cf = hw_rcc_instance_prop(ws, "CFrame");
		CHECK(cf && cf->type == HW_RCC_PT_CFRAME && cf->raw_len == 48, "CFrame missing");
		float cfv[12];
		memcpy(cfv, cf->raw, sizeof(cfv));
		CHECK(approx(cfv[0], 10.0f) && approx(cfv[1], 20.0f) && approx(cfv[2], 30.0f), "CFrame pos mismatch");
		CHECK(approx(cfv[3], 1.0f) && approx(cfv[7], 1.0f) && approx(cfv[11], 1.0f), "CFrame rot mismatch");

		// OptionalCoordinateFrame (present vs null)
		CHECK(hw_rcc_instance_prop(ws, "WorldPivotData") != NULL, "WorldPivotData missing");
		CHECK(hw_rcc_instance_prop(ws, "EmptyPivot") == NULL, "EmptyPivot should be omitted");

		// Color3uint8 (0xFFA3A2A5 -> 163, 162, 165)
		const hw_rcc_prop *c8 = hw_rcc_instance_prop(ws, "Color3uint8");
		CHECK(c8 && c8->type == HW_RCC_PT_COLOR3U8 && c8->raw_len == 3, "Color3uint8 missing");
		CHECK_EQ(c8->raw[0], 163u);
		CHECK_EQ(c8->raw[1], 162u);
		CHECK_EQ(c8->raw[2], 165u);

		// Legacy uint32 Color3 (0xFFFF0000 -> R=1, G=0, B=0)
		const hw_rcc_prop *lc = hw_rcc_instance_prop(ws, "LegacyColor");
		CHECK(lc && lc->type == HW_RCC_PT_COLOR3 && lc->raw_len == 12, "LegacyColor missing");
		float lcv[3];
		memcpy(lcv, lc->raw, 12);
		CHECK(approx(lcv[0], 1.0f) && approx(lcv[1], 0.0f) && approx(lcv[2], 0.0f), "LegacyColor mismatch");

		// BinaryString base64 decoded ("SGVsbG8=" -> "Hello")
		const hw_rcc_prop *tags = hw_rcc_instance_prop(ws, "Tags");
		CHECK(tags && tags->raw_len == 5 && memcmp(tags->raw, "Hello", 5) == 0, "BinaryString decode failed");

		// Content URL
		const hw_rcc_prop *mesh = hw_rcc_instance_prop(ws, "MeshId");
		CHECK(mesh && mesh->type == HW_RCC_PT_CONTENT && mesh->raw_len == 19 &&
		          memcmp(mesh->raw, "rbxassetid://123456", 19) == 0,
		      "Content url failed");

		// SharedString index -> resolved table
		const hw_rcc_prop *ss = hw_rcc_instance_prop(ws, "PhysicsData");
		CHECK(ss && ss->type == HW_RCC_PT_SHAREDSTRING && ss->raw_len == 4, "SharedString missing");
		uint32_t sidx = 99;
		memcpy(&sidx, ss->raw, 4);
		CHECK_EQ(sidx, 0u);

		// int64
		const hw_rcc_prop *i64 = hw_rcc_instance_prop(ws, "SourceAssetId");
		CHECK(i64 && i64->type == HW_RCC_PT_INT64 && i64->raw_len == 8, "int64 missing");
		int64_t i64v = 0;
		memcpy(&i64v, i64->raw, 8);
		CHECK_EQ(i64v, -1234567890123LL);

		// Child parent pointers
		for (size_t i = 1; i < pl.instance_count; i++) {
			CHECK_EQ(pl.instances[i].parent, 0);
		}

		// Extract scripts via legacy_client
		hw_legacy_script_list slist;
		CHECK_EQ(hw_legacy_client_extract_scripts(&pl, &slist), 0);
		CHECK_EQ(slist.count, 3u);
		CHECK_EQ(strcmp(slist.scripts[0].name, "ServerMain"), 0);
		CHECK_EQ(strcmp(slist.scripts[0].source, "print(\"a < b && c\")]]>--ok"), 0);
		CHECK_EQ(slist.scripts[0].disabled, 0);
		CHECK_EQ(strcmp(slist.scripts[1].name, "ClientHUD"), 0);
		CHECK_EQ(strcmp(slist.scripts[1].source, "local x = 1 < 2 and \"hi\""), 0);
		CHECK_EQ(slist.scripts[1].disabled, 1);
		CHECK_EQ(strcmp(slist.scripts[2].name, "Util"), 0);
		CHECK_EQ(strcmp(slist.scripts[2].source, "return { v = 42 }"), 0);
		hw_legacy_script_list_free(&slist);

		hw_rcc_place_free(&pl);
	}

	unlink(path_rbxlx);
	unlink(path_legacy);
	printf("ok xml_full_properties_and_scripts\n");
	fflush(stdout);
}

// ---- Synthetic binary .rbxl builder (uncompressed + LZ4 + Zstd + types 0x01..0x22) -------------

static void b_u32le(hw_buf *b, uint32_t v) {
	uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
	CHECK_EQ(hw_buf_append(b, x, 4), 0);
}

static void b_u32be(hw_buf *b, uint32_t v) {
	uint8_t x[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
	CHECK_EQ(hw_buf_append(b, x, 4), 0);
}

static void b_u64be(hw_buf *b, uint64_t v) {
	b_u32be(b, (uint32_t)(v >> 32));
	b_u32be(b, (uint32_t)v);
}

static void b_str(hw_buf *b, const char *s) {
	uint32_t n = (uint32_t)strlen(s);
	b_u32le(b, n);
	if (n) CHECK_EQ(hw_buf_append(b, s, n), 0);
}

static void b_chunk_raw(hw_buf *out, const char name[4], const uint8_t *payload, size_t len) {
	CHECK_EQ(hw_buf_append(out, name, 4), 0);
	b_u32le(out, 0);
	b_u32le(out, (uint32_t)len);
	b_u32le(out, 0);
	if (len) CHECK_EQ(hw_buf_append(out, payload, len), 0);
}

// Emit a minimal valid LZ4 block containing only literals (works for len < 15).
static void b_chunk_lz4_lit(hw_buf *out, const char name[4], const uint8_t *payload, size_t len) {
	hw_buf comp = {0};
	if (len < 15) {
		CHECK_EQ(hw_buf_append_u8(&comp, (uint8_t)(len << 4)), 0);
	} else {
		CHECK_EQ(hw_buf_append_u8(&comp, 0xF0), 0);
		size_t rem = len - 15;
		while (rem >= 255) {
			CHECK_EQ(hw_buf_append_u8(&comp, 255), 0);
			rem -= 255;
		}
		CHECK_EQ(hw_buf_append_u8(&comp, (uint8_t)rem), 0);
	}
	if (len) CHECK_EQ(hw_buf_append(&comp, payload, len), 0);
	CHECK_EQ(hw_buf_append(out, name, 4), 0);
	b_u32le(out, (uint32_t)hw_buf_avail(&comp));
	b_u32le(out, (uint32_t)len);
	b_u32le(out, 0);
	CHECK_EQ(hw_buf_append(out, hw_buf_head(&comp), hw_buf_avail(&comp)), 0);
	hw_buf_free(&comp);
}

typedef size_t (*zstd_compress_fn)(void *, size_t, const void *, size_t, int);
typedef size_t (*zstd_bound_fn)(size_t);
typedef unsigned (*zstd_is_err_fn)(size_t);

static int b_chunk_zstd(hw_buf *out, const char name[4], const uint8_t *payload, size_t len) {
	void *dl = hw_sys_dlopen("libzstd.so.1");
	if (!dl) dl = hw_sys_dlopen("libzstd.so");
	if (!dl) return 0;
	zstd_compress_fn zc = NULL;
	zstd_bound_fn zb = NULL;
	zstd_is_err_fn ze = NULL;
	void *s1 = hw_sys_dlsym(dl, "ZSTD_compress");
	void *s2 = hw_sys_dlsym(dl, "ZSTD_compressBound");
	void *s3 = hw_sys_dlsym(dl, "ZSTD_isError");
	if (!s1 || !s2 || !s3) {
		hw_sys_dlclose(dl);
		return 0;
	}
	memcpy(&zc, &s1, sizeof(s1));
	memcpy(&zb, &s2, sizeof(s2));
	memcpy(&ze, &s3, sizeof(s3));

	size_t cap = zb(len);
	uint8_t *cbuf = malloc(cap);
	CHECK(cbuf != NULL, "oom");
	size_t clen = zc(cbuf, cap, payload, len, 1);
	CHECK(!ze(clen), "ZSTD_compress failed");
	CHECK(clen >= 4 && cbuf[0] == 0x28 && cbuf[1] == 0xB5 && cbuf[2] == 0x2F && cbuf[3] == 0xFD, "missing zstd magic");

	CHECK_EQ(hw_buf_append(out, name, 4), 0);
	b_u32le(out, (uint32_t)clen);
	b_u32le(out, (uint32_t)len);
	b_u32le(out, 0);
	CHECK_EQ(hw_buf_append(out, cbuf, clen), 0);
	free(cbuf);
	hw_sys_dlclose(dl);
	return 1;
}

static void test_binary_zstd_lz4_and_all_props(void) {
	hw_buf file = {0};
	static const uint8_t magic[16] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n', 0, 0};
	CHECK_EQ(hw_buf_append(&file, magic, 16), 0);
	b_u32le(&file, 1); // 1 class
	b_u32le(&file, 1); // 1 instance
	b_u32le(&file, 0);
	b_u32le(&file, 0);

	// SSTR chunk (uncompressed)
	hw_buf sstr = {0};
	b_u32le(&sstr, 0); // version
	b_u32le(&sstr, 1); // count
	uint8_t md5[16] = {0};
	CHECK_EQ(hw_buf_append(&sstr, md5, 16), 0);
	b_str(&sstr, "BinSharedVal");
	b_chunk_raw(&file, "SSTR", hw_buf_head(&sstr), hw_buf_avail(&sstr));
	hw_buf_free(&sstr);

	// INST chunk (LZ4-compressed): class 0 = "Script", 1 instance ref 0
	hw_buf inst = {0};
	b_u32le(&inst, 0);
	b_str(&inst, "Script");
	CHECK_EQ(hw_buf_append_u8(&inst, 0), 0);
	b_u32le(&inst, 1);
	b_u32be(&inst, 0); // zigzag(0) = 0
	b_chunk_lz4_lit(&file, "INST", hw_buf_head(&inst), hw_buf_avail(&inst));
	hw_buf_free(&inst);

	// PROP Name (Zstd-compressed if libzstd present, else LZ4)
	hw_buf pname = {0};
	b_u32le(&pname, 0);
	b_str(&pname, "Name");
	CHECK_EQ(hw_buf_append_u8(&pname, HW_RCC_PT_STRING), 0);
	b_str(&pname, "ZstdScript");
	int used_zstd = b_chunk_zstd(&file, "PROP", hw_buf_head(&pname), hw_buf_avail(&pname));
	if (!used_zstd) b_chunk_lz4_lit(&file, "PROP", hw_buf_head(&pname), hw_buf_avail(&pname));
	hw_buf_free(&pname);

	// PROP Source (Zstd if available)
	hw_buf psrc = {0};
	b_u32le(&psrc, 0);
	b_str(&psrc, "Source");
	CHECK_EQ(hw_buf_append_u8(&psrc, HW_RCC_PT_STRING), 0);
	b_str(&psrc, "print('hello from zstd binary')");
	if (!b_chunk_zstd(&file, "PROP", hw_buf_head(&psrc), hw_buf_avail(&psrc))) {
		b_chunk_raw(&file, "PROP", hw_buf_head(&psrc), hw_buf_avail(&psrc));
	}
	hw_buf_free(&psrc);

	// PROP DOUBLE (0x05)
	hw_buf pdbl = {0};
	b_u32le(&pdbl, 0);
	b_str(&pdbl, "Stamp");
	CHECK_EQ(hw_buf_append_u8(&pdbl, HW_RCC_PT_DOUBLE), 0);
	double dval = 42.25;
	CHECK_EQ(hw_buf_append(&pdbl, &dval, 8), 0);
	b_chunk_raw(&file, "PROP", hw_buf_head(&pdbl), hw_buf_avail(&pdbl));
	hw_buf_free(&pdbl);

	// PROP INT64 (0x1B): value -7 -> zigzag64(-7) = 13
	hw_buf pi64 = {0};
	b_u32le(&pi64, 0);
	b_str(&pi64, "AssetId");
	CHECK_EQ(hw_buf_append_u8(&pi64, HW_RCC_PT_INT64), 0);
	b_u64be(&pi64, 13u);
	b_chunk_raw(&file, "PROP", hw_buf_head(&pi64), hw_buf_avail(&pi64));
	hw_buf_free(&pi64);

	// PROP SHAREDSTRING (0x1C): index 0
	hw_buf pss = {0};
	b_u32le(&pss, 0);
	b_str(&pss, "SharedProp");
	CHECK_EQ(hw_buf_append_u8(&pss, HW_RCC_PT_SHAREDSTRING), 0);
	b_u32be(&pss, 0);
	b_chunk_raw(&file, "PROP", hw_buf_head(&pss), hw_buf_avail(&pss));
	hw_buf_free(&pss);

	// PROP UNIQUEID (0x1F)
	hw_buf puid = {0};
	b_u32le(&puid, 0);
	b_str(&puid, "UniqueId");
	CHECK_EQ(hw_buf_append_u8(&puid, HW_RCC_PT_UNIQUEID), 0);
	uint8_t uid[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
	CHECK_EQ(hw_buf_append(&puid, uid, 16), 0);
	b_chunk_raw(&file, "PROP", hw_buf_head(&puid), hw_buf_avail(&puid));
	hw_buf_free(&puid);

	// PROP FONT (0x20)
	hw_buf pfnt = {0};
	b_u32le(&pfnt, 0);
	b_str(&pfnt, "FontFace");
	CHECK_EQ(hw_buf_append_u8(&pfnt, HW_RCC_PT_FONT), 0);
	b_str(&pfnt, "rbxasset://fonts/Gotham.json");
	uint8_t fmeta[3] = {0x90, 0x01, 0x00}; // weight 400, normal
	CHECK_EQ(hw_buf_append(&pfnt, fmeta, 3), 0);
	b_str(&pfnt, "");
	b_chunk_raw(&file, "PROP", hw_buf_head(&pfnt), hw_buf_avail(&pfnt));
	hw_buf_free(&pfnt);

	// PROP SECURITYCAPS (0x21)
	hw_buf pcap = {0};
	b_u32le(&pcap, 0);
	b_str(&pcap, "Capabilities");
	CHECK_EQ(hw_buf_append_u8(&pcap, HW_RCC_PT_SECURITYCAPS), 0);
	b_u64be(&pcap, 0x1234u);
	b_chunk_raw(&file, "PROP", hw_buf_head(&pcap), hw_buf_avail(&pcap));
	hw_buf_free(&pcap);

	// PROP CONTENT (0x22): modern binary Content (source_type=1 Uri)
	hw_buf pcnt = {0};
	b_u32le(&pcnt, 0);
	b_str(&pcnt, "MeshContent");
	CHECK_EQ(hw_buf_append_u8(&pcnt, HW_RCC_PT_CONTENT), 0);
	b_u32be(&pcnt, 2); // zigzag(1) = 2 (Uri)
	b_u32le(&pcnt, 1); // uri_count = 1
	b_str(&pcnt, "rbxassetid://999");
	b_u32le(&pcnt, 0); // obj_count = 0
	b_u32le(&pcnt, 0); // ext_obj_count = 0
	b_chunk_raw(&file, "PROP", hw_buf_head(&pcnt), hw_buf_avail(&pcnt));
	hw_buf_free(&pcnt);

	// PROP unknown future type 0x7F (must skip cleanly without failing load)
	hw_buf punk = {0};
	b_u32le(&punk, 0);
	b_str(&punk, "Future2027Prop");
	CHECK_EQ(hw_buf_append_u8(&punk, 0x7F), 0);
	b_u32le(&punk, 0xDEADBEEFu);
	b_chunk_raw(&file, "PROP", hw_buf_head(&punk), hw_buf_avail(&punk));
	hw_buf_free(&punk);

	// PRNT chunk: instance 0 -> parent -1
	hw_buf prnt = {0};
	CHECK_EQ(hw_buf_append_u8(&prnt, 0), 0);
	b_u32le(&prnt, 1);
	b_u32be(&prnt, 0); // kid 0
	b_u32be(&prnt, 1); // zigzag(-1) = 1
	b_chunk_raw(&file, "PRNT", hw_buf_head(&prnt), hw_buf_avail(&prnt));
	hw_buf_free(&prnt);

	// END chunk
	static const uint8_t end_body[9] = {'<', '/', 'r', 'o', 'b', 'l', 'o', 'x', '>'};
	b_chunk_raw(&file, "END\0", end_body, sizeof(end_body));

	char path[128];
	write_tmp_file(path, sizeof(path), "bin_zstd.rbxl", hw_buf_head(&file), hw_buf_avail(&file));
	hw_buf_free(&file);

	hw_rcc_place pl;
	char err[128] = "";
	CHECK_EQ(hw_rcc_place_load(path, &pl, err, sizeof(err)), 0);
	CHECK_EQ(pl.instance_count, 1u);
	CHECK_EQ(pl.shared_string_count, 1u);

	const hw_rcc_instance *in = &pl.instances[0];
	char name[64];
	hw_rcc_instance_name(in, name, sizeof(name));
	CHECK_EQ(strcmp(name, "ZstdScript"), 0);

	const hw_rcc_prop *p_dbl = hw_rcc_instance_prop(in, "Stamp");
	CHECK(p_dbl && p_dbl->type == HW_RCC_PT_DOUBLE && p_dbl->raw_len == 8, "DOUBLE prop missing");
	double dv = 0.0;
	memcpy(&dv, p_dbl->raw, 8);
	CHECK(fabs(dv - 42.25) < 1e-9, "DOUBLE mismatch");

	const hw_rcc_prop *p_i64 = hw_rcc_instance_prop(in, "AssetId");
	CHECK(p_i64 && p_i64->type == HW_RCC_PT_INT64 && p_i64->raw_len == 8, "INT64 prop missing");
	int64_t iv = 0;
	memcpy(&iv, p_i64->raw, 8);
	CHECK_EQ(iv, -7LL);

	const hw_rcc_prop *p_cnt = hw_rcc_instance_prop(in, "MeshContent");
	CHECK(p_cnt && p_cnt->type == HW_RCC_PT_CONTENT && p_cnt->raw_len == 16 &&
	          memcmp(p_cnt->raw, "rbxassetid://999", 16) == 0,
	      "0x22 Content prop mismatch");

	const hw_rcc_prop *p_cap = hw_rcc_instance_prop(in, "Capabilities");
	CHECK(p_cap && p_cap->type == HW_RCC_PT_SECURITYCAPS && p_cap->raw_len == 8, "SecurityCapabilities missing");
	uint64_t cv = 0;
	memcpy(&cv, p_cap->raw, 8);
	CHECK_EQ(cv, 0x1234u);

	hw_legacy_script_list slist;
	CHECK_EQ(hw_legacy_client_extract_scripts(&pl, &slist), 0);
	CHECK_EQ(slist.count, 1u);
	CHECK_EQ(strcmp(slist.scripts[0].source, "print('hello from zstd binary')"), 0);
	hw_legacy_script_list_free(&slist);

	hw_rcc_place_free(&pl);
	unlink(path);
	printf("ok binary_zstd_lz4_and_all_props (zstd=%d)\n", used_zstd);
	fflush(stdout);
}

static void test_real_baseplate(void) {
	const char *path = "/home/dev/src/roblox/Baseplate.rbxl";
	if (access(path, R_OK) != 0) {
		printf("skip real_baseplate (not present)\n");
		return;
	}
	hw_rcc_place pl;
	char err[128] = "";
	int rc = hw_rcc_place_load(path, &pl, err, sizeof(err));
	CHECK(rc == 0, "Baseplate.rbxl load failed: %s", err);
	CHECK(pl.instance_count > 0 && pl.class_count > 0, "Baseplate.rbxl empty");

	hw_legacy_script_list slist;
	CHECK_EQ(hw_legacy_client_extract_scripts(&pl, &slist), 0);
	printf("ok real_baseplate (classes=%zu instances=%zu scripts=%zu)\n", pl.class_count, pl.instance_count,
	       slist.count);
	hw_legacy_script_list_free(&slist);
	hw_rcc_place_free(&pl);
	fflush(stdout);
}

static int run_scan_mode(int argc, char **argv) {
	int total = 0;
	int ok = 0;
	for (int i = 2; i < argc; i++) {
		total++;
		hw_rcc_place pl;
		char err[128] = "";
		int rc = hw_rcc_place_load(argv[i], &pl, err, sizeof(err));
		if (rc != 0) {
			fprintf(stderr, "FAIL %s: %s\n", argv[i], err);
			continue;
		}
		hw_legacy_script_list slist;
		size_t scnt = 0;
		if (hw_legacy_client_extract_scripts(&pl, &slist) == 0) {
			scnt = slist.count;
			hw_legacy_script_list_free(&slist);
		}
		ok++;
		printf("OK   %s | classes=%zu instances=%zu scripts=%zu sstr=%zu\n", argv[i], pl.class_count, pl.instance_count,
		       scnt, pl.shared_string_count);
		hw_rcc_place_free(&pl);
	}
	printf("SUMMARY: %d/%d loaded (%.1f%%)\n", ok, total, total ? (100.0 * (double)ok / (double)total) : 0.0);
	return ok == total ? 0 : 1;
}

int main(int argc, char **argv) {
	if (argc >= 3 && strcmp(argv[1], "--scan") == 0) {
		return run_scan_mode(argc, argv);
	}
	test_xml_detection();
	test_xml_full_properties_and_scripts();
	test_binary_zstd_lz4_and_all_props();
	test_real_baseplate();
	return 0;
}
