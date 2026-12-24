/*
 * tests/test_roblox_toolbox.c - Unit tests for roblox_toolbox module routes and
 * roblox_catalog_seed CLI dispatch / static JSON export.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/app.h"

#include "../src/apps/roblox_catalog_seed.h"
#include "../src/apps/roblox_toolbox.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define CHECK(cond)                                                         \
	do {                                                                    \
		if (!(cond)) {                                                      \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			exit(1);                                                        \
		}                                                                   \
	} while (0)

static char *dup_str(const char *s) {
	size_t n = strlen(s);
	char *p = malloc(n + 1u);
	CHECK(p != NULL);
	memcpy(p, s, n + 1u);
	return p;
}

static void fill_single_row(hw_app_pg_result *out, int ncols, const char *const *vals) {
	out->row_count = 1;
	out->col_count = (size_t)ncols;
	out->rows = calloc(1, sizeof(*out->rows));
	CHECK(out->rows != NULL);
	out->rows[0].col_count = (size_t)ncols;
	out->rows[0].cols = calloc((size_t)ncols, sizeof(char *));
	CHECK(out->rows[0].cols != NULL);
	for (int i = 0; i < ncols; i++) out->rows[0].cols[i] = dup_str(vals[i]);
}

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	(void)impl;
	(void)nparams;
	memset(out, 0, sizeof(*out));
	if (strstr(sql, "CREATE TABLE") || strstr(sql, "CREATE INDEX")) return 0;

	if (strstr(sql, "GROUP BY asset_type_id")) {
		const char *row[2] = {"10", "90"};
		fill_single_row(out, 2, row);
		return 0;
	}
	if (strstr(sql, "SELECT count(*)")) {
		const char *row[1] = {"1"};
		fill_single_row(out, 1, row);
		return 0;
	}
	if (strstr(sql, "SELECT asset_id::text FROM roblox_toolbox_items")) {
		const char *row[1] = {"10498769556"};
		fill_single_row(out, 1, row);
		return 0;
	}
	if (strstr(sql, "WHERE asset_id = $1::bigint")) {
		if (params && params[0] && strcmp(params[0], "999999999") == 0) {
			return 0; // 0 rows -> 404
		}
		const char *row[14] = {
		    "10498769556",
		    "10",
		    "Model",
		    "Spawn Point",
		    "Classic spawn location",
		    "742526021",
		    "agentphilip07",
		    "User",
		    "true",
		    "false",
		    "2640",
		    "360",
		    "https://tr.rbxcdn.com/example.png",
		    "{}",
		};
		fill_single_row(out, 14, row);
		return 0;
	}
	if (strstr(sql, "raw_json::text")) {
		const char *row[14] = {
		    "4607457995",
		    "10",
		    "Model",
		    "Realistic Sky",
		    "Skybox",
		    "430575373",
		    "Xeksworld08",
		    "User",
		    "true",
		    "false",
		    "9600",
		    "400",
		    "https://tr.rbxcdn.com/sky.png",
		    "{\"asset\":{\"id\":4607457995,\"name\":\"Realistic Sky\",\"typeId\":10}}",
		};
		fill_single_row(out, 14, row);
		return 0;
	}
	if (strstr(sql, "CASE WHEN creator_verified THEN '1'")) {
		const char *row[9] = {
		    "10498769556",
		    "10",
		    "Model",
		    "Spawn Point <v2>",
		    "agentphilip07",
		    "1",
		    "2640",
		    "360",
		    "https://tr.rbxcdn.com/spawn.png",
		};
		fill_single_row(out, 9, row);
		return 0;
	}
	return 0;
}

static const hw_app_pg_ops K_MOCK_PG_OPS = {
    .exec_params = mock_pg_exec,
};

static void test_toolbox_routes(void) {
	const hw_app_module *mod = hw_app_roblox_toolbox_v1();
	CHECK(mod != NULL);
	CHECK(strcmp(mod->name, "roblox_toolbox") == 0);

	// 1. Without PG pool -> 503 on owned routes, 0 on unrelated paths.
	hw_app_host_ctx host_no_pg;
	memset(&host_no_pg, 0, sizeof(host_no_pg));
	char err[128] = "";
	void *st0 = mod->init(&host_no_pg, err, sizeof(err));
	CHECK(st0 != NULL);

	hw_app_http_req req;
	hw_app_http_resp resp;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/unrelated/path";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st0, &req, &resp) == 0);
	hw_app_http_resp_free(&resp);

	req.path = "/toolbox-service/v1/marketplace/10";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st0, &req, &resp) == 1);
	CHECK(resp.status == 503);
	hw_app_http_resp_free(&resp);
	mod->destroy(st0);

	// 2. With mock PG pool -> test all 5 endpoints.
	hw_app_pg_pool pool;
	memset(&pool, 0, sizeof(pool));
	pool.ops = &K_MOCK_PG_OPS;
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.pg = &pool;
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);

	// Marketplace
	req.method = "GET";
	req.path = "/toolbox-service/v1/marketplace/10";
	req.query = "limit=10";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "10498769556") != NULL);
	CHECK(strstr((const char *)resp.body, "LexicalWithSort") != NULL);
	hw_app_http_resp_free(&resp);

	// Items details
	req.path = "/toolbox-service/v1/items/details";
	req.query = "assetIds=4607457995";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "Realistic Sky") != NULL);
	CHECK(strstr((const char *)resp.body, "https://tr.rbxcdn.com/sky.png") != NULL);
	hw_app_http_resp_free(&resp);

	// Single item by id (200 and 404)
	req.path = "/toolbox-service/v1/items/10498769556";
	req.query = "";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "Spawn Point") != NULL);
	hw_app_http_resp_free(&resp);

	req.path = "/toolbox-service/v1/items/999999999";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 404);
	hw_app_http_resp_free(&resp);

	// Search items details
	req.path = "/toolbox-service/v1/search/items/details";
	req.query = "assetTypeId=10&keyword=Sky";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "Realistic Sky") != NULL);
	hw_app_http_resp_free(&resp);

	// ClientToolbox.aspx HTML UI (verifies HTML escaping + real item rendering)
	req.path = "/ide/ClientToolbox.aspx";
	req.query = "assetTypeId=10&q=Spawn";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr(resp.content_type, "text/html") != NULL);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "Spawn Point &lt;v2&gt;") != NULL);
	CHECK(strstr((const char *)resp.body, "agentphilip07") != NULL);
	CHECK(strstr((const char *)resp.body, "https://tr.rbxcdn.com/spawn.png") != NULL);
	hw_app_http_resp_free(&resp);

	// Method not allowed
	req.method = "POST";
	req.path = "/ide/ClientToolbox.aspx";
	hw_app_http_resp_init(&resp);
	CHECK(mod->on_http(st, &req, &resp) == 1);
	CHECK(resp.status == 405);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
}

static void test_seed_dispatch_help(void) {
	char a0[] = "holywisp";
	char a1[] = "other";
	char *argv_other[] = {a0, a1};
	CHECK(hw_rbx_seed_dispatch(2, argv_other) == -1);

	char b1[] = "roblox-seed";
	char b2[] = "--help";
	char *argv_help[] = {a0, b1, b2};
	CHECK(hw_rbx_seed_dispatch(3, argv_help) == 0);
}

int main(void) {
	test_toolbox_routes();
	test_seed_dispatch_help();
	printf("test_roblox_toolbox: PASS\n");
	return 0;
}
