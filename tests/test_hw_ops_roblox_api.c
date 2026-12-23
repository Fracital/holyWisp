/*
 * tests/test_hw_ops_roblox_api.c - Unit and parity tests for
 * src/mcp/hw_ops_roblox_api.c (all 5 roblox_api_* MCP tools).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_roblox_api.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

// The API dump the tools read is a fixed fixture, never the live dump and never a machine-local
// cache. The live dump changes with every Roblox release (its class count was 978 when this test was
// first written) and an on-disk cache older than 24 h makes the tool fetch it again, so a test that
// depended on either failed in any sandbox without the network and on any day after the cache aged.
// tests/fixtures/roblox-api-dump-mini.json holds the real definitions of 34 classes (the whole
// Part, Tool, Motor6D and Humanoid inheritance chains and the services the compat test names) and
// 7 enums, copied unchanged from API-Dump.json, so per-class and per-enum numbers equal the real
// ones while the dump-wide totals are the fixture's own.
#define FIXTURE_CLASSES 34
#define FIXTURE_ENUMS   7
#define STR_(x)         #x
#define STR(x)          STR_(x)

static char g_cache_dir[128];

static void copy_file_or_die(const char *from, const char *to) {
	FILE *in = fopen(from, "rb");
	CHECK(in != NULL, "open fixture %s", from);
	FILE *out = fopen(to, "wb");
	CHECK(out != NULL, "create %s", to);
	char buf[8192];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		CHECK_EQ(fwrite(buf, 1, n, out), n);
	}
	fclose(in);
	fclose(out);
}

static void setup_cache_env(void) {
	if (g_cache_dir[0]) return;
	snprintf(g_cache_dir, sizeof(g_cache_dir), "/tmp/hw_rbxapi_test_XXXXXX");
	CHECK(mkdtemp(g_cache_dir) != NULL, "mkdtemp");
	char dst[192];
	snprintf(dst, sizeof(dst), "%s/API-Dump.json", g_cache_dir);
#ifdef HW_CMAKE_SOURCE_DIR
	const char *root = HW_CMAKE_SOURCE_DIR;
#else
	const char *root = "..";
#endif
	char src[512];
	snprintf(src, sizeof(src), "%s/tests/fixtures/roblox-api-dump-mini.json", root);
	copy_file_or_die(src, dst); // mtime is now: inside the 24 h freshness window, so no refetch
	setenv("HW_ROBLOX_API_CACHE_DIR", g_cache_dir, 1);
	// Even if the cache were judged stale, the fetch goes to a closed loopback port, never the internet.
	setenv("HW_ROBLOX_API_DUMP_URL", "http://127.0.0.1:9/API-Dump.json", 1);
	snprintf(src, sizeof(src), "%s/src/engine/luau_roblox_api.c", root);
	setenv("HW_ROBLOX_ENGINE_API_C", src, 1);
}

static void cleanup_cache_env(void) {
	if (!g_cache_dir[0]) return;
	char cmd[256];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_cache_dir);
	if (system(cmd) != 0) fprintf(stderr, "warning: could not remove %s\n", g_cache_dir);
}

static void test_schemas_and_register(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_roblox_api_schemas(&n);
	CHECK_EQ(n, (size_t)5);
	CHECK(schemas != NULL, "schemas non-null");

	static const char *const want_names[5] = {
	    "roblox_api_class", "roblox_api_search", "roblox_api_enum", "roblox_api_wiki", "roblox_api_compat_diff",
	};
	for (size_t i = 0; i < 5; i++) {
		char needle[64];
		snprintf(needle, sizeof(needle), "\"name\":\"%s\"", want_names[i]);
		CHECK(strstr(schemas[i], needle) != NULL, "schema name matches expected order");
	}

	int reg_cnt = 0;
	CHECK_EQ(hw_ops_roblox_api_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 5);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_roblox_api_class(void) {
	setup_cache_env();
	hw_buf out;
	int is_err = 0;

	// Missing name error string parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_class", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Class name must be a non-empty string.") != NULL,
	      "missing class name error");
	hw_buf_free(&out);

	// Part reflection parity.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_class", "{\"name\":\"Part\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "Part ok true");
	CHECK(strstr(r, "\"foundInApiDump\":true") != NULL, "Part foundInApiDump");
	CHECK(strstr(r, "\"name\":\"Part\"") != NULL, "Part name");
	CHECK(strstr(r, "\"superclass\":\"FormFactorPart\"") != NULL, "Part superclass");
	CHECK(strstr(r, "\"superclassChain\":[") != NULL, "Part superclassChain");
	CHECK(strstr(r, "\"subclasses\":[") != NULL, "Part subclasses");
	CHECK(strstr(r, "\"counts\":{\"properties\":88,\"methods\":77,\"events\":15,\"callbacks\":0,\"total\":180}") !=
	          NULL,
	      "Part counts match baseline");
	CHECK(strstr(r, "\"meta\":{\"apiDumpClasses\":" STR(FIXTURE_CLASSES) ",\"apiDumpEnums\":" STR(FIXTURE_ENUMS) ",") !=
	          NULL,
	      "Part meta matches baseline");
	hw_buf_free(&out);

	// Legacy-only global (LoadLibrary).
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_class", "{\"name\":\"LoadLibrary\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"legacyOnly\":true") != NULL, "LoadLibrary legacyOnly");
	CHECK(strstr(r, "\"foundInApiDump\":false") != NULL, "LoadLibrary not in dump");
	CHECK(strstr(r, "historical/legacy Roblox global") != NULL, "LoadLibrary note");
	hw_buf_free(&out);

	// Unknown class error parity.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_class", "{\"name\":\"NoSuchRobloxClassXYZ\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out),
	             "not found in API-Dump (" STR(FIXTURE_CLASSES) " classes) or legacy table.") != NULL,
	      "unknown class error");
	hw_buf_free(&out);
}

static void test_roblox_api_search(void) {
	setup_cache_env();
	hw_buf out;
	int is_err = 0;

	// Empty query error string parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_search", "{\"query\":\"   \"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Search query must be a non-empty string.") != NULL,
	      "empty query error");
	hw_buf_free(&out);

	// Parity with baseline: {query: "Part", limit: 2}.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_search", "{\"query\":\"Part\",\"limit\":2}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "search ok true");
	CHECK(strstr(r, "\"query\":\"Part\"") != NULL, "search query");
	CHECK(strstr(r, "\"kind\":\"all\"") != NULL, "search kind");
	// 160 = 151 dump hits (class, member and enum-item names or Class.Member names containing "part",
	// deprecated ones included) + 9 legacy-table hits, recounted outside the tool from the fixture.
	CHECK(strstr(r, "\"totalMatches\":160") != NULL, "search totalMatches matches the fixture recount");
	CHECK(strstr(r, "\"returned\":2") != NULL, "search returned 2");
	CHECK(strstr(r, "{\"kind\":\"class\",\"name\":\"Part\",\"superclass\":\"FormFactorPart\"") != NULL,
	      "search top result Part");
	hw_buf_free(&out);

	// Legacy search for LoadLibrary.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(
	    hw_ops_roblox_api_exec("roblox_api_search", "{\"query\":\"LoadLibrary\",\"kind\":\"legacy\"}", &out, &is_err),
	    0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"status\":\"removed\"") != NULL, "LoadLibrary status removed");
	hw_buf_free(&out);
}

static void test_roblox_api_enum(void) {
	setup_cache_env();
	hw_buf out;
	int is_err = 0;

	// Missing name error string parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_enum", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Enum name must be a non-empty string.") != NULL,
	      "missing enum name error");
	hw_buf_free(&out);

	// Material enum parity with baseline.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_enum", "{\"name\":\"Material\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "enum ok true");
	CHECK(strstr(r, "\"name\":\"Material\"") != NULL, "enum name");
	CHECK(strstr(r, "\"qualifiedName\":\"Enum.Material\"") != NULL, "enum qualifiedName");
	CHECK(strstr(r, "\"itemCount\":45") != NULL, "enum itemCount matches baseline");
	CHECK(strstr(r, "{\"name\":\"Plastic\",\"value\":256,\"legacyNames\":[],\"tags\":[],\"deprecated\":false}") != NULL,
	      "Plastic item matches baseline");
	hw_buf_free(&out);

	// Enum. prefix stripping.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_enum", "{\"name\":\"Enum.PartType\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"name\":\"PartType\"") != NULL, "Enum. prefix stripped");
	hw_buf_free(&out);

	// Unknown enum error parity.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_enum", "{\"name\":\"NoSuchEnumXYZ\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out),
	             "Roblox Enum 'NoSuchEnumXYZ' not found in API-Dump (" STR(FIXTURE_ENUMS) " enums).") != NULL,
	      "unknown enum error");
	hw_buf_free(&out);
}

static void test_roblox_api_wiki(void) {
	setup_cache_env();
	hw_buf out;
	int is_err = 0;

	// Missing topic error string parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_wiki", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Topic must be a non-empty string.") != NULL,
	      "missing wiki topic error");
	hw_buf_free(&out);

	// api-dump mode (no network dependency) returns structured response + apiContext.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_wiki", "{\"topic\":\"Part\",\"source\":\"api-dump\"}", &out, &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "wiki ok true");
	CHECK(strstr(r, "\"topic\":\"Part\"") != NULL, "wiki topic");
	CHECK(strstr(r, "\"source\":\"api-dump\"") != NULL, "wiki source");
	CHECK(strstr(r, "\"articles\":[") != NULL, "wiki articles");
	CHECK(strstr(r, "\"apiContext\":{\"kind\":\"class\",\"name\":\"Part\"") != NULL, "wiki apiContext");
	hw_buf_free(&out);

	// Second call hits SHA-256 disk cache.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_wiki", "{\"topic\":\"Part\",\"source\":\"api-dump\"}", &out, &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"cached\":true") != NULL, "wiki second call cached");
	hw_buf_free(&out);
}

static void test_roblox_api_compat_diff(void) {
	setup_cache_env();
	hw_buf out;
	int is_err = 0;

	// Missing scriptSource error string parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_compat_diff", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "scriptSource must be a non-empty string.") != NULL,
	      "missing scriptSource error");
	hw_buf_free(&out);

	// Parity with baseline: {scriptSource: "local p = Instance.new('Part')"}.
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_compat_diff", "{\"scriptSource\":\"local p = Instance.new('Part')\"}",
	                                &out, &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "compat ok true");
	CHECK(strstr(r, "\"totalChecked\":3") != NULL, "compat totalChecked matches baseline");
	CHECK(strstr(r, "\"supportedCount\":3") != NULL, "compat supportedCount matches baseline");
	CHECK(strstr(r, "\"missingCount\":0") != NULL, "compat missingCount matches baseline");
	CHECK(strstr(r, "\"deprecatedOrLegacyCount\":0") != NULL, "compat deprecatedOrLegacyCount matches baseline");
	CHECK(strstr(r, "\"compatibilityPct\":100") != NULL, "compat pct matches baseline");
	CHECK(strstr(r, "\"engineSourceLoaded\":true") != NULL, "compat engineSourceLoaded");
	CHECK(strstr(r, "\"used\":{\"services\":") != NULL, "compat used key");
	CHECK(strstr(r, "\"supportedInEngine\":{\"services\":") != NULL, "compat supportedInEngine key");
	CHECK(strstr(r, "\"missingInEngine\":{\"services\":") != NULL, "compat missingInEngine key");
	CHECK(strstr(r, "\"deprecatedOrLegacy\":[") != NULL, "compat deprecatedOrLegacy key");
	CHECK(strstr(r, "\"engineSurface\":{\"sourcePath\":") != NULL, "compat engineSurface key");
	hw_buf_free(&out);

	// Mixed legacy + modern script detects legacy APIs.
	hw_buf_init(&out);
	is_err = 0;
	const char *mixed = "{\"scriptSource\":\"local svc = game:GetService('Players')\\n"
	                    "local rbx = LoadLibrary('RbxUtility')\\n"
	                    "local p = Instance.new('HopperBin')\\n"
	                    "p.Material = Enum.Material.Neon\\n"
	                    "ypcall(function() p:remove() end)\"}";
	CHECK_EQ(hw_ops_roblox_api_exec("roblox_api_compat_diff", mixed, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "LoadLibrary") != NULL, "detects LoadLibrary");
	CHECK(strstr(r, "HopperBin") != NULL, "detects HopperBin");
	CHECK(strstr(r, "ypcall") != NULL, "detects ypcall");
	CHECK(strstr(r, "Enum.Material.Neon") != NULL, "detects Enum.Material.Neon");
	hw_buf_free(&out);
}

int main(int argc, char **argv) {
	if (argc > 1) {
		const char *which = argv[1];
		if (strcmp(which, "class") == 0) {
			test_roblox_api_class();
			printf("ok roblox_api_class\n");
			cleanup_cache_env();
			return 0;
		}
		if (strcmp(which, "search") == 0) {
			test_roblox_api_search();
			printf("ok roblox_api_search\n");
			cleanup_cache_env();
			return 0;
		}
		if (strcmp(which, "enum") == 0) {
			test_roblox_api_enum();
			printf("ok roblox_api_enum\n");
			cleanup_cache_env();
			return 0;
		}
		if (strcmp(which, "wiki") == 0) {
			test_roblox_api_wiki();
			printf("ok roblox_api_wiki\n");
			cleanup_cache_env();
			return 0;
		}
		if (strcmp(which, "compat_diff") == 0) {
			test_roblox_api_compat_diff();
			printf("ok roblox_api_compat_diff\n");
			cleanup_cache_env();
			return 0;
		}
		fprintf(stderr, "unknown test selector: %s\n", which);
		return 1;
	}
	test_schemas_and_register();
	test_roblox_api_class();
	test_roblox_api_search();
	test_roblox_api_enum();
	test_roblox_api_wiki();
	test_roblox_api_compat_diff();
	cleanup_cache_env();
	printf("ok test_hw_ops_roblox_api\n");
	return 0;
}
