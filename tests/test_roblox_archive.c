/*
 * tests/test_roblox_archive.c - Unit tests for the Roblox archive catalog app module.
 */
#include "holywisp/app.h"

#include "apps/roblox_archive.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>

#include <sys/stat.h>

static void write_file_str(const char *path, const char *content) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen %s failed", path);
	size_t n = strlen(content);
	CHECK(fwrite(content, 1, n, fp) == n, "fwrite %s failed", path);
	fclose(fp);
}

static void dispatch_get(const hw_app_registry *reg, const char *path, const char *query, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = path;
	req.query = query;
	hw_app_http_resp_init(resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, resp), 1);
	CHECK(resp->body != NULL, "response body non-null");
	CHECK(hw_test_json_valid((const char *)resp->body), "invalid JSON for %s?%s: %s", path, query ? query : "",
	      (const char *)resp->body);
}

static void test_absent_files_tolerated(void) {
	setenv(HW_ARCHIVE_ENV_MANIFEST, "/tmp/hw_archive_does_not_exist_manifest.jsonl", 1);
	setenv(HW_ARCHIVE_ENV_GAMES, "/tmp/hw_archive_does_not_exist_games.json", 1);
	setenv(HW_ARCHIVE_ENV_METADATA, "/tmp/hw_archive_does_not_exist_metadata.jsonl", 1);
	setenv(HW_ARCHIVE_ENV_MODERN, "/tmp/hw_archive_does_not_exist_modern.json", 1);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_archive_v1(), &host, err, sizeof(err)) == 0,
	      "register failed: %s", err);

	hw_app_http_resp resp;
	dispatch_get(reg, "/roblox/archive/health", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"backend\":\"file\"") != NULL, "file backend");
	CHECK(strstr((const char *)resp.body, "\"games\":0") != NULL, "0 games");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"total\":0") != NULL, "total 0");
	CHECK(strstr((const char *)resp.body, "\"games\":[]") != NULL, "empty games array");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/place/1818", NULL, &resp);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void test_catalog_pagination_filters_views_and_hot_reload(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-rbx-archive");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char p_manifest[256];
	char p_games[256];
	char p_meta[256];
	char p_modern[256];
	snprintf(p_manifest, sizeof(p_manifest), "%s/manifest.jsonl", dir);
	snprintf(p_games, sizeof(p_games), "%s/games.json", dir);
	snprintf(p_meta, sizeof(p_meta), "%s/metadata.jsonl", dir);
	snprintf(p_modern, sizeof(p_modern), "%s/modern.json", dir);

	write_file_str(
	    p_manifest,
	    "{\"item\":\"rbx-2008\",\"item_path\":\"places/Crossroads_2008.rbxl\",\"name\":\"Crossroads_2008.rbxl\","
	    "\"bytes\":41200,\"kind\":\"rbxl\",\"year\":2008,\"version_tag\":\"2008-q2\",\"place_id_guess\":1818,"
	    "\"url\":\"https://archive.org/download/rbx-2008/places/Crossroads_2008.rbxl\",\"sha256\":\"aaaa1111\"}\n"
	    "{\"item\":\"rbx-2009\",\"item_path\":\"places/Crossroads_2009.rbxl\",\"name\":\"Crossroads_2009.rbxl\","
	    "\"bytes\":45000,\"kind\":\"rbxl\",\"year\":2009,\"version_tag\":\"2009-q1\",\"place_id_guess\":1818,"
	    "\"url\":\"https://archive.org/download/rbx-2009/places/Crossroads_2009.rbxl\",\"sha256\":\"aaaa2222\"}\n"
	    "{\"item\":\"rbx-2008\",\"item_path\":\"places/SFOTH_2008.rbxl\",\"name\":\"SFOTH_2008.rbxl\","
	    "\"bytes\":62000,\"kind\":\"rbxl\",\"year\":2008,\"version_tag\":\"2008-q3\",\"place_id_guess\":47324,"
	    "\"url\":\"https://archive.org/download/rbx-2008/places/SFOTH_2008.rbxl\",\"sha256\":\"bbbb1111\"}\n"
	    "{\"item\":\"rbx-2011\",\"item_path\":\"places/NDS_2011.rbxl\",\"name\":\"NDS_2011.rbxl\","
	    "\"bytes\":98000,\"kind\":\"rbxl\",\"year\":2011,\"version_tag\":\"2011-q4\",\"place_id_guess\":189707,"
	    "\"url\":\"https://archive.org/download/rbx-2011/places/NDS_2011.rbxl\",\"sha256\":\"cccc1111\"}\n");

	write_file_str(
	    p_games,
	    "[\n"
	    "  {\"canonical_title\":\"Crossroads\",\"era\":\"2008\",\"place_ids\":[1818],\"has_uncopylocked\":true,"
	    "   \"variant_count\":2,\"primary\":\"aaaa1111\","
	    "   \"variants\":[{\"sha256\":\"aaaa1111\"},{\"sha256\":\"aaaa2222\"}]},\n"
	    "  {\"canonical_title\":\"Sword Fights on the Heights IV\",\"era\":\"2008\",\"place_ids\":[47324],"
	    "   \"has_uncopylocked\":false,\"variant_count\":1,\"primary\":\"bbbb1111\","
	    "   \"variants\":[\"bbbb1111\"]},\n"
	    "  {\"canonical_title\":\"Natural Disaster Survival\",\"era\":\"2011\",\"place_ids\":[189707],"
	    "   \"has_uncopylocked\":false,\"variant_count\":3,\"primary\":\"cccc1111\","
	    "   \"variants\":[{\"name\":\"NDS_2011.rbxl\",\"sha256\":\"cccc1111\"}]},\n"
	    "  {\"canonical_title\":\"Happy Home in Robloxia\",\"era\":\"2007\",\"place_ids\":[2000],"
	    "   \"has_uncopylocked\":true,\"variant_count\":1,\"primary\":null,\"variants\":[]},\n"
	    "  {\"canonical_title\":\"Work at a Pizza Place\",\"era\":\"2008\",\"place_ids\":[192800],"
	    "   \"has_uncopylocked\":false,\"variant_count\":4,\"primary\":null,\"variants\":[]}\n"
	    "]\n");

	write_file_str(
	    p_meta, "{\"canonical_title\":\"Crossroads\",\"place_id\":1818,\"epoch\":\"2008\","
	            "\"capture_timestamp\":\"20080615120000\","
	            "\"url\":\"https://web.archive.org/web/20080615/http://www.roblox.com/Item.aspx?ID=1818\","
	            "\"fields\":{\"title\":\"Crossroads\",\"visits\":145000,\"description\":\"Classic 2008 battleground\","
	            "\"screenshots\":[\"https://web.archive.org/web/20080615/crossroads_shot1.png\"]}}\n");

	write_file_str(p_modern,
	               "{\"Crossroads\":{\"place_id\":1818,\"visits\":99999999,\"title\":\"Crossroads [MODERN LIVE]\","
	               "\"updated\":\"2026-01-01\"}}\n");

	setenv(HW_ARCHIVE_ENV_MANIFEST, p_manifest, 1);
	setenv(HW_ARCHIVE_ENV_GAMES, p_games, 1);
	setenv(HW_ARCHIVE_ENV_METADATA, p_meta, 1);
	setenv(HW_ARCHIVE_ENV_MODERN, p_modern, 1);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_archive_v1(), &host, err, sizeof(err)) == 0,
	      "register failed: %s", err);

	// 1. Pagination correctness: 5 games, limit=2 -> 3 pages.
	hw_app_http_resp resp;
	dispatch_get(reg, "/roblox/archive/games", "page=1&limit=2&sort=title", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"page\":1,\"limit\":2,\"total\":5,\"total_pages\":3") != NULL,
	      "page 1 header: %s", (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"canonical_title\":\"Crossroads\"") != NULL, "page 1 has Crossroads");
	CHECK(strstr((const char *)resp.body, "\"canonical_title\":\"Happy Home in Robloxia\"") != NULL,
	      "page 1 has Happy Home");
	CHECK(strstr((const char *)resp.body, "Natural Disaster Survival") == NULL, "page 1 excludes page 2 item");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", "page=2&limit=2&sort=title", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "Natural Disaster Survival") != NULL, "page 2 has NDS");
	CHECK(strstr((const char *)resp.body, "Sword Fights on the Heights IV") != NULL, "page 2 has SFOTH");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", "page=3&limit=2&sort=title", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "Work at a Pizza Place") != NULL, "page 3 has Pizza Place");
	hw_app_http_resp_free(&resp);

	// Sort by year ascending: 2007 (Happy Home) must come first.
	dispatch_get(reg, "/roblox/archive/games", "page=1&limit=1&sort=year", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "Happy Home in Robloxia") != NULL, "earliest year first");
	hw_app_http_resp_free(&resp);

	// Sort by variant_count descending: Work at a Pizza Place (4) must come first.
	dispatch_get(reg, "/roblox/archive/games", "page=1&limit=1&sort=variant_count", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "Work at a Pizza Place") != NULL, "highest variant_count first");
	hw_app_http_resp_free(&resp);

	// 2. Era, uncopylocked, and substring q filters.
	dispatch_get(reg, "/roblox/archive/games", "era=2008", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"total\":3") != NULL, "3 games in era 2008: %s", (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "Natural Disaster Survival") == NULL, "2011 excluded");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", "era=2008&uncopylocked=1", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"total\":1") != NULL, "1 uncopylocked game in 2008");
	CHECK(strstr((const char *)resp.body, "\"canonical_id\":\"crossroads\"") != NULL, "Crossroads matched");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", "q=pizza", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"total\":1") != NULL, "substring q match");
	CHECK(strstr((const char *)resp.body, "Work at a Pizza Place") != NULL, "Pizza Place matched");
	hw_app_http_resp_free(&resp);

	// Invalid query params return 400.
	dispatch_get(reg, "/roblox/archive/games", "sort=bogus", &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games", "page=0", &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 3. Era-accurate default vs ?view=modern.
	dispatch_get(reg, "/roblox/archive/games/crossroads", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"view\":\"era\"") != NULL, "default view is era");
	CHECK(strstr((const char *)resp.body, "\"visits\":145000") != NULL, "era visits served by default");
	CHECK(strstr((const char *)resp.body, "Classic 2008 battleground") != NULL, "era description served");
	CHECK(strstr((const char *)resp.body, "crossroads_shot1.png") != NULL, "era screenshot present");
	CHECK(strstr((const char *)resp.body, "\"name\":\"Crossroads_2008.rbxl\"") != NULL,
	      "variant enriched from manifest");
	CHECK(strstr((const char *)resp.body, "\"bytes\":41200") != NULL, "variant bytes enriched");
	CHECK(strstr((const char *)resp.body, "99999999") == NULL, "modern visits MUST NOT leak by default");
	CHECK(strstr((const char *)resp.body, "MODERN LIVE") == NULL, "modern title MUST NOT leak by default");
	CHECK(strstr((const char *)resp.body, "\"modern_diff\"") == NULL, "modern_diff hidden by default");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games/crossroads", "view=modern", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"view\":\"modern\"") != NULL, "modern view active");
	CHECK(strstr((const char *)resp.body, "\"visits\":99999999") != NULL, "modern visits included");
	CHECK(strstr((const char *)resp.body, "\"modern_diff\":{\"era\":") != NULL, "modern_diff included");
	hw_app_http_resp_free(&resp);

	// 4. Variants-only endpoint.
	dispatch_get(reg, "/roblox/archive/games/crossroads/variants", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"variant_count\":2") != NULL, "2 variants");
	CHECK(strstr((const char *)resp.body, "\"sha256\":\"aaaa1111\"") != NULL, "variant 1 sha256");
	CHECK(strstr((const char *)resp.body, "\"sha256\":\"aaaa2222\"") != NULL, "variant 2 sha256");
	CHECK(strstr((const char *)resp.body, "\"metadata\"") == NULL, "variants endpoint excludes metadata");
	hw_app_http_resp_free(&resp);

	// 5. Place manifest lookup.
	dispatch_get(reg, "/roblox/archive/place/47324", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"name\":\"SFOTH_2008.rbxl\"") != NULL, "place name");
	CHECK(strstr((const char *)resp.body, "\"bytes\":62000") != NULL, "place bytes");
	CHECK(strstr((const char *)resp.body, "\"item\":\"rbx-2008\"") != NULL, "place item");
	CHECK(strstr((const char *)resp.body, "\"sha256\":\"bbbb1111\"") != NULL, "place sha256");
	CHECK(strstr((const char *)resp.body, "\"version_tag\":\"2008-q3\"") != NULL, "place version_tag");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/place/999999999", NULL, &resp);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 6. Hot-reload on mtime/size change.
	write_file_str(
	    p_manifest,
	    "{\"item\":\"rbx-2010\",\"item_path\":\"places/ChaosWashers_2010.rbxl\",\"name\":\"ChaosWashers_2010.rbxl\","
	    "\"bytes\":55555,\"kind\":\"rbxl\",\"year\":2010,\"version_tag\":\"2010-q2\",\"place_id_guess\":77777,"
	    "\"url\":\"https://archive.org/download/rbx-2010/ChaosWashers_2010.rbxl\",\"sha256\":\"dddd9999\"}\n");
	struct stat st_after;
	CHECK_EQ(stat(p_manifest, &st_after), 0);
	struct utimbuf ut = {.actime = st_after.st_atime + 5, .modtime = st_after.st_mtime + 5};
	CHECK_EQ(utime(p_manifest, &ut), 0);

	dispatch_get(reg, "/roblox/archive/place/77777", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"name\":\"ChaosWashers_2010.rbxl\"") != NULL,
	      "hot-reloaded manifest visible: %s", (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(p_manifest);
	unlink(p_games);
	unlink(p_meta);
	unlink(p_modern);
	rmdir(dir);
}

// ---- Mock Postgres backend test ---------------------------------------------------------------

static char *dup_str(const char *s) {
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

static void fill_single_row(hw_app_pg_result *out, size_t ncols, const char *const *vals) {
	out->rows = calloc(1, sizeof(*out->rows));
	out->row_count = 1;
	out->col_count = ncols;
	out->rows[0].col_count = ncols;
	out->rows[0].cols = calloc(ncols, sizeof(char *));
	for (size_t i = 0; i < ncols; i++) out->rows[0].cols[i] = dup_str(vals[i]);
}

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	(void)impl;
	(void)nparams;
	(void)params;
	memset(out, 0, sizeof(*out));
	if (strncmp(sql, "CREATE TABLE", 12) == 0) return 0;
	if (strstr(sql, "FROM roblox_archive_games") != NULL && strstr(sql, "COUNT(*) OVER()") != NULL) {
		const char *vals[10] = {"crossroads", "Crossroads", "2008",         "2008", "[1818]",
		                        "t",          "2",          "\"aaaa1111\"", "1",    "{\"visits\":99999}"};
		fill_single_row(out, 10, vals);
		return 0;
	}
	if (strstr(sql, "FROM roblox_archive_games") != NULL) {
		const char *vals[9] = {"crossroads", "Crossroads", "2008", "2008", "[1818]", "t", "2", "\"aaaa1111\"", "[]"};
		fill_single_row(out, 9, vals);
		return 0;
	}
	if (strstr(sql, "FROM roblox_archive_metadata") != NULL) {
		const char *vals[6] = {"2008", "20080615", "https://web.archive.org/1818", "1818", "{\"visits\":145000}", "[]"};
		fill_single_row(out, 6, vals);
		return 0;
	}
	if (strstr(sql, "FROM roblox_archive_modern") != NULL) {
		const char *vals[1] = {"{\"visits\":99999999}"};
		fill_single_row(out, 1, vals);
		return 0;
	}
	if (strstr(sql, "FROM roblox_archive_places") != NULL) {
		const char *vals[10] = {"1818",
		                        "Crossroads_2008.rbxl",
		                        "41200",
		                        "rbx-2008",
		                        "places/Crossroads_2008.rbxl",
		                        "aaaa1111",
		                        "2008",
		                        "2008-q2",
		                        "rbxl",
		                        "https://archive.org/1818"};
		fill_single_row(out, 10, vals);
		return 0;
	}
	return 0;
}

static void test_postgres_backend(void) {
	static const hw_app_pg_ops MOCK_OPS = {
	    .exec_params = mock_pg_exec,
	    .stats = NULL,
	    .destroy = NULL,
	    .acquire_conn = NULL,
	    .exec_params_conn = NULL,
	    .release_conn = NULL,
	};
	hw_app_pg_pool pool = {.impl = NULL, .ops = &MOCK_OPS, .owns_impl = 0};

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pool;

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_archive_v1(), &host, err, sizeof(err)) == 0,
	      "pg register failed: %s", err);

	hw_app_http_resp resp;
	dispatch_get(reg, "/roblox/archive/health", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"backend\":\"postgres\"") != NULL, "pg backend reported");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games/crossroads", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"visits\":145000") != NULL, "pg era visits default");
	CHECK(strstr((const char *)resp.body, "99999999") == NULL, "pg modern hidden by default");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/games/crossroads", "view=modern", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "99999999") != NULL, "pg modern visible with ?view=modern");
	hw_app_http_resp_free(&resp);

	dispatch_get(reg, "/roblox/archive/place/1818", NULL, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"name\":\"Crossroads_2008.rbxl\"") != NULL, "pg place lookup");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

int main(void) {
	RUN(test_absent_files_tolerated);
	RUN(test_catalog_pagination_filters_views_and_hot_reload);
	RUN(test_postgres_backend);
	return 0;
}
