/*
 * tests/test_roblox_creator.c - Unit tests for Roblox Creator Hub backend module.
 */
#include "holywisp/app.h"
#include "holywisp/base64.h"

#include "apps/roblox_creator.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Mock Postgres & Session helpers ----------------------------------------------------------

typedef struct mock_pg_state {
	int insert_asset_calls;
	int insert_listing_calls;
	int update_listing_calls;
	int insert_ownership_calls;
	int insert_exp_calls;
	int update_exp_calls;
	int insert_pass_calls;
	int insert_prod_calls;
	int insert_badge_calls;
	char last_sql[512];
} mock_pg_state;

static int alloc_single_row(hw_app_pg_result *out, size_t ncols, const char *const *vals) {
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	if (!out->rows) return -1;
	out->row_count = 1;
	out->col_count = ncols;
	out->rows[0].col_count = ncols;
	out->rows[0].cols = calloc(ncols, sizeof(char *));
	if (!out->rows[0].cols) return -1;
	for (size_t i = 0; i < ncols; i++) {
		out->rows[0].cols[i] = strdup(vals[i] ? vals[i] : "");
	}
	return 0;
}

static int mock_pg_exec_params(void *impl, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	mock_pg_state *m = (mock_pg_state *)impl;
	(void)nparams;
	memset(out, 0, sizeof(*out));
	snprintf(m->last_sql, sizeof(m->last_sql), "%s", sql);

	if (strstr(sql, "CREATE TABLE") || strstr(sql, "CREATE INDEX") || strstr(sql, "DO $$") ||
	    strstr(sql, "roblox_schema_migrations")) {
		return 0;
	}
	if (strstr(sql, "INSERT INTO roblox_creator_assets")) {
		m->insert_asset_calls++;
		const char *vals[16] = {"42",
		                        params[0],
		                        params[1],
		                        params[2],
		                        params[3],
		                        params[4],
		                        params[5],
		                        params[6],
		                        params[8],
		                        params[9],
		                        params[10],
		                        params[11],
		                        "0",
		                        "published",
		                        "2026-12-20T00:00:00Z",
		                        "2026-12-20T00:00:00Z"};
		return alloc_single_row(out, 16, vals);
	}
	if (strstr(sql, "INSERT INTO roblox_market_listings")) {
		m->insert_listing_calls++;
		const char *vals[1] = {"901"};
		return alloc_single_row(out, 1, vals);
	}
	if (strstr(sql, "UPDATE roblox_market_listings")) {
		m->update_listing_calls++;
		return 0;
	}
	if (strstr(sql, "INSERT INTO roblox_market_ownership")) {
		m->insert_ownership_calls++;
		return 0;
	}
	if (strstr(sql, "UPDATE roblox_creator_assets SET listing_id")) {
		return 0;
	}
	if (strstr(sql, "SELECT creator_account_id::text, asset_type")) {
		const char *vals[9] = {"777", "shirt", "Classic Tee", "Desc",     "/uploads/assets/test.png",
		                       "t",   "75",    "901",         "published"};
		return alloc_single_row(out, 9, vals);
	}
	if (strstr(sql, "UPDATE roblox_creator_assets ")) {
		const char *vals[16] = {"42",
		                        "777",
		                        "Builder",
		                        params[1],
		                        params[2],
		                        "shirt",
		                        "avatar",
		                        "image/png",
		                        "/uploads/assets/test.png",
		                        "16",
		                        params[3],
		                        params[4],
		                        "901",
		                        params[5],
		                        "2026-12-20T00:00:00Z",
		                        "2026-12-20T00:00:01Z"};
		return alloc_single_row(out, 16, vals);
	}
	if (strstr(sql, "INSERT INTO roblox_catalog_entries")) {
		m->insert_exp_calls++;
		const char *vals[18] = {params[0],
		                        params[1],
		                        params[2],
		                        params[3],
		                        params[4],
		                        params[5],
		                        params[8],
		                        params[9],
		                        params[10],
		                        params[11],
		                        "0",
		                        "0",
		                        "0",
		                        "0",
		                        "0",
		                        "2026-12-20T00:00:00Z",
		                        "2026-12-20T00:00:00Z",
		                        params[7]};
		return alloc_single_row(out, 18, vals);
	}
	if (strstr(sql, "SELECT author_account_id::text FROM roblox_catalog_entries")) {
		const char *vals[1] = {"777"};
		return alloc_single_row(out, 1, vals);
	}
	if (strstr(sql, "SELECT author_account_id::text, title, description")) {
		const char *vals[9] = {"777", "Old Title", "Old Desc", "all", "12", "t", "0", "baseplate", ""};
		return alloc_single_row(out, 9, vals);
	}
	if (strstr(sql, "UPDATE roblox_catalog_entries")) {
		m->update_exp_calls++;
		const char *pfile = (nparams >= 2 && params[1] && params[1][0]) ? params[1] : "place-1001.rbxlx";
		const char *turl = (nparams >= 3 && params[2] && params[2][0]) ? params[2] : "/uploads/assets/thumb.png";
		const char *vals[18] = {"1001",
		                        "my-place-1001",
		                        pfile,
		                        "Updated Title",
		                        "Updated Desc",
		                        turl,
		                        "adventure",
		                        "24",
		                        "t",
		                        "100",
		                        "5",
		                        "2",
		                        "0",
		                        "1",
		                        "0",
		                        "2026-12-20T00:00:00Z",
		                        "2026-12-20T00:00:02Z",
		                        "Builder"};
		return alloc_single_row(out, 18, vals);
	}
	if (strstr(sql, "INSERT INTO roblox_catalog_passes")) {
		m->insert_pass_calls++;
		const char *vals[9] = {"11",
		                       params[0],
		                       params[2],
		                       params[3],
		                       params[4],
		                       params[5],
		                       params[6],
		                       "2026-12-20T00:00:00Z",
		                       "2026-12-20T00:00:00Z"};
		return alloc_single_row(out, 9, vals);
	}
	if (strstr(sql, "INSERT INTO roblox_catalog_dev_products")) {
		m->insert_prod_calls++;
		const char *vals[9] = {"22",
		                       params[0],
		                       params[2],
		                       params[3],
		                       params[4],
		                       params[5],
		                       params[6],
		                       "2026-12-20T00:00:00Z",
		                       "2026-12-20T00:00:00Z"};
		return alloc_single_row(out, 9, vals);
	}
	if (strstr(sql, "INSERT INTO roblox_catalog_badges")) {
		m->insert_badge_calls++;
		const char *vals[9] = {"33",
		                       params[0],
		                       params[2],
		                       params[3],
		                       params[4],
		                       "0",
		                       params[5],
		                       "2026-12-20T00:00:00Z",
		                       "2026-12-20T00:00:00Z"};
		return alloc_single_row(out, 9, vals);
	}
	if (strstr(sql, "SELECT balance_units::text")) {
		const char *vals[1] = {"500"};
		return alloc_single_row(out, 1, vals);
	}
	return 0;
}

static const hw_app_pg_ops MOCK_PG_OPS = {
    .exec_params = mock_pg_exec_params,
};

static int g_mock_auth_mode = 0; // 0=anon, 1=guest, 2=claimed

static int mock_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                               char *err, size_t err_cap) {
	(void)req;
	(void)pg;
	(void)err;
	(void)err_cap;
	memset(out, 0, sizeof(*out));
	if (g_mock_auth_mode == 0) return 0;
	out->account_id = 777;
	snprintf(out->username, sizeof(out->username), g_mock_auth_mode == 1 ? "Guest_777" : "Builder");
	out->is_guest = (g_mock_auth_mode == 1) ? 1 : 0;
	return 1;
}

static int dispatch_req(const hw_app_registry *reg, const char *method, const char *path, const hw_app_header *headers,
                        size_t header_count, const uint8_t *body, size_t body_len, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.headers = headers;
	req.header_count = header_count;
	req.body = body;
	req.body_len = body_len;
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static const char *find_resp_header(const hw_app_http_resp *resp, const char *prefix) {
	size_t plen = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncmp(resp->extra_headers[i], prefix, plen) == 0) return resp->extra_headers[i] + plen;
	}
	return NULL;
}

// ---- Test cases -------------------------------------------------------------------------------

static void test_magic_byte_validation(void) {
	char ext[16], mime[64], err[160];

	static const uint8_t PNG[12] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0};
	CHECK_EQ(hw_roblox_creator_validate_asset("shirt", PNG, sizeof(PNG), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "png") == 0 && strcmp(mime, "image/png") == 0, "png=%s/%s", ext, mime);

	// PNG not allowed for audio.
	CHECK_EQ(hw_roblox_creator_validate_asset("audio", PNG, sizeof(PNG), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         -1);

	static const uint8_t JPG[6] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10};
	CHECK_EQ(hw_roblox_creator_validate_asset("decal", JPG, sizeof(JPG), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "jpg") == 0 && strcmp(mime, "image/jpeg") == 0, "jpg=%s/%s", ext, mime);

	static const uint8_t OGG[8] = {'O', 'g', 'g', 'S', 0, 2, 0, 0};
	CHECK_EQ(hw_roblox_creator_validate_asset("audio", OGG, sizeof(OGG), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "ogg") == 0 && strcmp(mime, "audio/ogg") == 0, "ogg=%s/%s", ext, mime);

	static const uint8_t MP3[6] = {'I', 'D', '3', 3, 0, 0};
	CHECK_EQ(hw_roblox_creator_validate_asset("audio", MP3, sizeof(MP3), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "mp3") == 0 && strcmp(mime, "audio/mpeg") == 0, "mp3=%s/%s", ext, mime);

	static const uint8_t RBXM[10] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xFF};
	CHECK_EQ(hw_roblox_creator_validate_asset("model", RBXM, sizeof(RBXM), ext, sizeof(ext), mime, sizeof(mime), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "rbxm") == 0 && strcmp(mime, "application/octet-stream") == 0, "rbxm=%s/%s", ext, mime);

	const char *obj = "# Cube\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
	CHECK_EQ(hw_roblox_creator_validate_asset("mesh", (const uint8_t *)obj, strlen(obj), ext, sizeof(ext), mime,
	                                          sizeof(mime), err, sizeof(err)),
	         0);
	CHECK(strcmp(ext, "obj") == 0 && strcmp(mime, "application/octet-stream") == 0, "obj=%s/%s", ext, mime);

	// XSS / SVG / HTML payloads MUST be rejected for every type.
	const char *svg = "<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script></svg>";
	CHECK_EQ(hw_roblox_creator_validate_asset("decal", (const uint8_t *)svg, strlen(svg), ext, sizeof(ext), mime,
	                                          sizeof(mime), err, sizeof(err)),
	         -1);
	CHECK_EQ(hw_roblox_creator_validate_asset("mesh", (const uint8_t *)svg, strlen(svg), ext, sizeof(ext), mime,
	                                          sizeof(mime), err, sizeof(err)),
	         -1);
	const char *fake_xml = "<roblox><script>alert(1)</script></roblox>";
	CHECK_EQ(hw_roblox_creator_validate_place((const uint8_t *)fake_xml, strlen(fake_xml), ext, sizeof(ext), err,
	                                          sizeof(err)),
	         -1);

	const char *good_rbxlx = "<roblox version=\"4\"><Item class=\"Workspace\"></Item></roblox>";
	CHECK_EQ(hw_roblox_creator_validate_place((const uint8_t *)good_rbxlx, strlen(good_rbxlx), ext, sizeof(ext), err,
	                                          sizeof(err)),
	         0);
	CHECK(strcmp(ext, "rbxlx") == 0, "rbxlx=%s", ext);

	printf("ok test_magic_byte_validation\n");
}

static void test_guest_gate_and_full_flows(void) {
	char tmp_dir[] = "/tmp/hw-creator-test-XXXXXX";
	CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp");
	char uploads_dir[256], places_dir[256], arg[600];
	snprintf(uploads_dir, sizeof(uploads_dir), "%s/uploads", tmp_dir);
	snprintf(places_dir, sizeof(places_dir), "%s/places", tmp_dir);
	snprintf(arg, sizeof(arg), "uploads_dir=%s,places_dir=%s", uploads_dir, places_dir);

	mock_pg_state pg_st;
	memset(&pg_st, 0, sizeof(pg_st));
	hw_app_pg_pool pg_pool = {.impl = &pg_st, .ops = &MOCK_PG_OPS, .owns_impl = 0};

	hw_roblox_creator_set_session_lookup(mock_session_lookup);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pg_pool;
	host.arg = arg;
	char err[128] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_creator_v1(), &host, err, sizeof(err)), 0);

	// 1. Health endpoint.
	hw_app_http_resp resp;
	CHECK_EQ(dispatch_req(reg, "GET", "/roblox/creator/health", NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 2. Guest account gated with 403 claim_required on ALL writes.
	g_mock_auth_mode = 1; // guest
	const char *exp_json = "{\"title\":\"Test Obby\",\"genre\":\"adventure\",\"maxPlayers\":16}";
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences", NULL, 0, (const uint8_t *)exp_json,
	                      strlen(exp_json), &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	CHECK(strstr((const char *)resp.body, "GUEST_ACCOUNT_UNCLAIMED") != NULL, "expected GUEST_ACCOUNT_UNCLAIMED");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/assets", NULL, 0, (const uint8_t *)"{}", 2, &resp), 1);
	CHECK_EQ(resp.status, 403);
	CHECK(strstr((const char *)resp.body, "claim_required") != NULL, "expected claim_required");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences/1001/passes", NULL, 0,
	                      (const uint8_t *)"{\"name\":\"VIP\",\"priceUnits\":50}", 30, &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// 3. Claimed account: create shirt via JSON+base64 -> auto-lists into roblox_market_listings!
	g_mock_auth_mode = 2; // claimed
	static const uint8_t PNG[16] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
	                                0x00, 0x00, 0x00, 0x0D, 'I',  'H',  'D',  'R'};
	char b64[64];
	CHECK(hw_base64_encode(PNG, sizeof(PNG), b64, sizeof(b64)) > 0, "b64 encode");
	char asset_json[512];
	snprintf(asset_json, sizeof(asset_json),
	         "{\"name\":\"Classic Blue Shirt\",\"description\":\"1:1 shirt\",\"assetType\":\"shirt\","
	         "\"onSale\":true,\"priceUnits\":75,\"fileBase64\":\"%s\"}",
	         b64);
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/assets", NULL, 0, (const uint8_t *)asset_json,
	                      strlen(asset_json), &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(pg_st.insert_asset_calls, 1);
	CHECK_EQ(pg_st.insert_listing_calls, 1);
	CHECK_EQ(pg_st.insert_ownership_calls, 1);
	CHECK(strstr((const char *)resp.body, "\"listingId\":901") != NULL, "expected listingId 901: %.*s",
	      (int)resp.body_len, (const char *)resp.body);

	// Extract fileUrl and verify safe serving under /uploads/assets/<filename> with nosniff + CSP!
	const char *fu = strstr((const char *)resp.body, "\"fileUrl\":\"");
	CHECK(fu != NULL, "missing fileUrl");
	fu += 11;
	const char *fu_end = strchr(fu, '"');
	CHECK(fu_end != NULL, "unterminated fileUrl");
	char file_url[160];
	size_t fulen = (size_t)(fu_end - fu);
	CHECK(fulen < sizeof(file_url), "fileUrl len");
	memcpy(file_url, fu, fulen);
	file_url[fulen] = '\0';
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_req(reg, "GET", file_url, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "image/png") == 0, "ct=%s", resp.content_type);
	CHECK(find_resp_header(&resp, "X-Content-Type-Options: nosniff") != NULL, "missing nosniff");
	CHECK(find_resp_header(&resp, "Content-Security-Policy: default-src 'none'; sandbox") != NULL, "missing CSP");
	CHECK(resp.file_fd >= 0 && resp.file_size == sizeof(PNG), "file_fd=%d size=%llu", resp.file_fd,
	      (unsigned long long)resp.file_size);
	hw_app_http_resp_free(&resp);

	// 4. PATCH asset syncs market listing.
	const char *patch_asset = "{\"priceUnits\":120,\"onSale\":true}";
	CHECK_EQ(dispatch_req(reg, "PATCH", "/roblox/creator/assets/42", NULL, 0, (const uint8_t *)patch_asset,
	                      strlen(patch_asset), &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(pg_st.update_listing_calls, 1);
	hw_app_http_resp_free(&resp);

	// 5. Create experience, PATCH experience, upload .rbxlx + thumbnail via multipart.
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences", NULL, 0, (const uint8_t *)exp_json,
	                      strlen(exp_json), &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(pg_st.insert_exp_calls, 1);
	hw_app_http_resp_free(&resp);

	const char *patch_exp = "{\"title\":\"Updated Title\",\"privateServerPrice\":100,\"maxPlayers\":24}";
	CHECK_EQ(dispatch_req(reg, "PATCH", "/roblox/creator/experiences/1001", NULL, 0, (const uint8_t *)patch_exp,
	                      strlen(patch_exp), &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(pg_st.update_exp_calls, 1);
	hw_app_http_resp_free(&resp);

	const char *mp_body = "--BOUND123\r\n"
	                      "Content-Disposition: form-data; name=\"place\"; filename=\"world.rbxlx\"\r\n"
	                      "Content-Type: application/xml\r\n\r\n"
	                      "<roblox version=\"4\"><Item class=\"Workspace\"></Item></roblox>\r\n"
	                      "--BOUND123--\r\n";
	hw_app_header mp_hdr = {.name = "Content-Type", .value = "multipart/form-data; boundary=BOUND123"};
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences/1001/upload", &mp_hdr, 1, (const uint8_t *)mp_body,
	                      strlen(mp_body), &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "place-1001.rbxlx") != NULL, "expected place-1001.rbxlx");
	hw_app_http_resp_free(&resp);

	// 6. Passes, Dev Products, and Badges.
	const char *pass_json = "{\"name\":\"VIP Pass\",\"priceUnits\":100}";
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences/1001/passes", NULL, 0, (const uint8_t *)pass_json,
	                      strlen(pass_json), &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(pg_st.insert_pass_calls, 1);
	hw_app_http_resp_free(&resp);

	const char *prod_json = "{\"name\":\"100 Coins\",\"priceUnits\":25}";
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences/1001/dev-products", NULL, 0,
	                      (const uint8_t *)prod_json, strlen(prod_json), &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(pg_st.insert_prod_calls, 1);
	hw_app_http_resp_free(&resp);

	const char *badge_json = "{\"name\":\"Welcome!\",\"description\":\"Joined the game\"}";
	CHECK_EQ(dispatch_req(reg, "POST", "/roblox/creator/experiences/1001/badges", NULL, 0, (const uint8_t *)badge_json,
	                      strlen(badge_json), &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(pg_st.insert_badge_calls, 1);
	hw_app_http_resp_free(&resp);

	// 7. Dashboard returns valid JSON.
	CHECK_EQ(dispatch_req(reg, "GET", "/roblox/creator/dashboard", NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char *dash = malloc(resp.body_len + 1);
	CHECK(dash != NULL, "malloc");
	memcpy(dash, resp.body, resp.body_len);
	dash[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(dash), "dashboard invalid JSON: %s", dash);
	CHECK(strstr(dash, "\"balanceUnits\":500") != NULL, "missing balanceUnits");
	free(dash);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	hw_roblox_creator_set_session_lookup(NULL);
	printf("ok test_guest_gate_and_full_flows\n");
}

int main(void) {
	test_magic_byte_validation();
	test_guest_gate_and_full_flows();
	return 0;
}
