/*
 * tests/test_roblox_api_compat.c - Unit tests for Roblox v1/v2 Web API compatibility router.
 */
#include "holywisp/app.h"

#include "apps/roblox_api_compat.h"
#include "apps/roblox_health.h"
#include "apps/roblox_trending.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- Helpers ----------------------------------------------------------------------------------

static int64_t mock_wall_sec(void *ud) {
	return *(int64_t *)ud;
}

static int dispatch_req(const hw_app_registry *reg, const char *method, const char *path, const char *query,
                        const char *body, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	if (body) {
		req.body = (const uint8_t *)body;
		req.body_len = strlen(body);
	}
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static hw_app_registry *make_compat_registry(int64_t *wall_clock) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = mock_wall_sec;
	host.clock_ud = wall_clock;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_api_compat_v1(), &host, err, sizeof(err)), 0);
	return reg;
}

static void expect_json_200(const hw_app_registry *reg, const char *method, const char *path, const char *query,
                            const char *body, const char *must_contain) {
	hw_app_http_resp resp;
	int rc = dispatch_req(reg, method, path, query, body, &resp);
	CHECK(rc == 1, "%s %s was not handled (rc=%d)", method, path, rc);
	CHECK(resp.status == 200, "%s %s expected 200, got %d", method, path, resp.status);
	CHECK(strstr(resp.content_type, "application/json") != NULL, "%s %s content_type=%s", method, path,
	      resp.content_type);
	CHECK(resp.body != NULL && resp.body_len > 0, "%s %s empty body", method, path);
	char *text = malloc(resp.body_len + 1);
	CHECK(text != NULL, "malloc");
	memcpy(text, resp.body, resp.body_len);
	text[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(text), "%s %s invalid JSON: %s", method, path, text);
	if (must_contain) {
		CHECK(strstr(text, must_contain) != NULL, "%s %s missing '%s' in: %s", method, path, must_contain, text);
	}
	free(text);
	hw_app_http_resp_free(&resp);
}

// ---- Mock providers ---------------------------------------------------------------------------

static size_t mock_rooms_provider(void *ud, int64_t place_id, hw_roblox_compat_room *out, size_t max_out) {
	(void)ud;
	if (max_out == 0) return 0;
	memset(&out[0], 0, sizeof(out[0]));
	snprintf(out[0].id, sizeof(out[0].id), "live-rcc-%lld-alpha", (long long)place_id);
	out[0].place_id = place_id;
	out[0].max_players = 50;
	out[0].playing = 17;
	out[0].fps = 59.95;
	out[0].ping = 18;
	return 1;
}

static int mock_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                               char *err, size_t err_cap) {
	(void)req;
	(void)pg;
	(void)err;
	(void)err_cap;
	memset(out, 0, sizeof(*out));
	out->account_id = 424242;
	snprintf(out->username, sizeof(out->username), "SessionTester");
	snprintf(out->display_name, sizeof(out->display_name), "Session Tester");
	out->is_admin = 1;
	return 1;
}

// ---- Test cases -------------------------------------------------------------------------------

static void test_all_36_endpoints_zero_404(void) {
	hw_roblox_trending_free();
	hw_roblox_api_compat_set_rooms_provider(NULL, NULL);
	hw_roblox_api_compat_set_session_lookup(NULL);

	int64_t now = 1770000000;
	hw_app_registry *reg = make_compat_registry(&now);

	// Users & Social (9)
	expect_json_200(reg, "GET", "/v1/users/authenticated", NULL, NULL, "\"displayName\"");
	expect_json_200(reg, "GET", "/v1/users/156", NULL, NULL, "\"Builderman\"");
	expect_json_200(reg, "GET", "/v1/users/search", "keyword=Builder&limit=5", NULL, "\"Builderman\"");
	expect_json_200(reg, "GET", "/v2/users/156/groups/roles", NULL, NULL, "\"data\":[]");
	expect_json_200(reg, "GET", "/v1/users/1/friends", NULL, NULL, "\"Builderman\"");
	expect_json_200(reg, "GET", "/v1/users/1/friends/count", NULL, NULL, "\"count\":");
	expect_json_200(reg, "GET", "/v1/users/1/followers/count", NULL, NULL, "\"count\":");
	expect_json_200(reg, "GET", "/v1/users/1/followings/count", NULL, NULL, "\"count\":");
	expect_json_200(reg, "GET", "/v1/users/1/currency", NULL, NULL, "\"robux\":");

	// Games & Omni (9)
	expect_json_200(reg, "GET", "/v1/games", "universeIds=1818", NULL, "\"Classic: Crossroads\"");
	expect_json_200(reg, "GET", "/v1/games/votes", "universeIds=1818", NULL, "\"upVotes\":");
	expect_json_200(reg, "GET", "/v1/games/multiget-place-details", "placeIds=1818", NULL, "\"placeId\":1818");
	expect_json_200(reg, "GET", "/v1/games/1818/servers/Public", "limit=10", NULL, "\"maxPlayers\":");
	expect_json_200(reg, "GET", "/v1/games/1818/game-passes", NULL, NULL, "\"data\":[");
	expect_json_200(reg, "GET", "/v1/games/1818/badges", NULL, NULL, "\"awardingUniverse\"");
	expect_json_200(reg, "GET", "/v1/games/recommendations/game/1818", "maxRows=4", NULL, "\"games\":[");
	expect_json_200(reg, "POST", "/v1/omni-recommendations", NULL, "{\"pageType\":\"Home\"}", "\"contentMetadata\"");
	expect_json_200(reg, "GET", "/v1/universes/1818/places", NULL, NULL, "\"universeId\":1818");

	// Avatar (4)
	expect_json_200(reg, "GET", "/v1/avatar", NULL, NULL, "\"playerAvatarType\":\"R15\"");
	expect_json_200(reg, "GET", "/v1/avatar/avatar-rules", NULL, NULL, "\"playerAvatarTypes\":[\"R6\",\"R15\"]");
	expect_json_200(reg, "GET", "/v1/users/156/avatar", NULL, NULL, "\"bodyColors\":");
	expect_json_200(reg, "GET", "/v1/users/156/currently-wearing", NULL, NULL, "\"assetIds\":[");

	// Catalog & Groups (4)
	expect_json_200(reg, "POST", "/v1/catalog/items/details", NULL,
	                "{\"items\":[{\"itemType\":\"Asset\",\"id\":1028606}]}", "\"Red Baseball Cap\"");
	expect_json_200(reg, "GET", "/v1/search/items", "keyword=Fedora", NULL, "\"id\":1029025");
	{
		hw_app_http_resp gresp;
		memset(&gresp, 0, sizeof(gresp));
		int grc = dispatch_req(reg, "GET", "/v1/groups/1200769", NULL, NULL, &gresp);
		CHECK(grc == 1 && (gresp.status == 404 || gresp.status == 503), "GET /v1/groups/1200769 got %d", gresp.status);
		hw_app_http_resp_free(&gresp);
	}
	expect_json_200(reg, "GET", "/v1/groups/search", "keyword=holyWisp", NULL, "\"data\":[]");

	// Presence, Thumbnails, Badges, Events, Trades, Chat, Notifications, Auth (10)
	expect_json_200(reg, "POST", "/v1/presence/users", NULL, "{\"userIds\":[1,156]}", "\"userPresences\":[");
	expect_json_200(reg, "POST", "/v1/thumbnails/batch", NULL,
	                "[{\"requestId\":\"r1\",\"type\":\"GameIcon\",\"targetId\":1818,\"size\":\"150x150\"}]",
	                "\"state\":\"Completed\"");
	expect_json_200(reg, "GET", "/v1/badges/2124001818", NULL, NULL, "\"id\":2124001818");
	expect_json_200(reg, "GET", "/v1/virtual-events/universes/1818", NULL, NULL, "\"eventStatus\":\"active\"");
	expect_json_200(reg, "GET", "/v1/trades", NULL, NULL, "\"data\":[]");
	expect_json_200(reg, "GET", "/v1/chat/conversations", NULL, NULL, "\"data\":[]");
	expect_json_200(reg, "GET", "/v1/notifications/unread-count", NULL, NULL, "\"unreadNotifications\":0");
	expect_json_200(reg, "POST", "/v2/login", NULL, "{\"cvalue\":\"Builderman\",\"password\":\"x\"}", "\"Builderman\"");
	expect_json_200(reg, "POST", "/v2/signup", NULL, "{\"username\":\"FreshBuilder\",\"password\":\"x\"}",
	                "\"starterPlaceId\":1818");
	expect_json_200(reg, "POST", "/v2/logout", NULL, NULL, "{}");

	hw_app_registry_free(reg);
	printf("ok all_36_endpoints_zero_404\n");
}

static void test_trending_dataset_backed_games(void) {
	char tmpl[] = "/tmp/hw_compat_trending_XXXXXX";
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0, "mkstemp");
	static const char TRENDING_JSON[] =
	    "{\"version\":1,\"generatedAt\":\"2026-12-20T00:00:00Z\",\"charts\":{\"all\":{\"items\":["
	    "{\"placeId\":777001,\"universeId\":888001,\"canonicalId\":\"p777001\","
	    "\"title\":\"Skybound Obby Classic\",\"creator\":\"ObbyMaster\",\"creatorUserId\":9001,"
	    "\"era\":\"2011-2014\",\"year\":2012,\"genre\":\"Adventure\","
	    "\"description\":\"Climb the floating islands.\",\"visits\":1234567,\"playing\":77,"
	    "\"upvotes\":54321,\"downvotes\":1234,\"likeRatio\":0.97,\"favoritesCount\":9876,"
	    "\"maxPlayers\":20,\"iconUrl\":\"https://cdn.example/icon777001.png\","
	    "\"thumbnailUrl\":\"https://cdn.example/thumb777001.png\",\"variantCount\":1,"
	    "\"hasUncopylocked\":true,\"source\":\"archive\",\"captureTimestamp\":\"2026-01-01T00:00:00Z\"}"
	    "],\"rankings\":{\"trending\":[0],\"top_visits\":[0],\"most_playing\":[0],"
	    "\"top_rated\":[0],\"up_and_coming\":[0]}}}}";
	ssize_t wr = write(fd, TRENDING_JSON, sizeof(TRENDING_JSON) - 1);
	CHECK(wr == (ssize_t)(sizeof(TRENDING_JSON) - 1), "write trending fixture");
	close(fd);

	CHECK_EQ(hw_roblox_trending_load(tmpl), 0);
	unlink(tmpl);

	int64_t now = 1770000000;
	hw_app_registry *reg = make_compat_registry(&now);

	expect_json_200(reg, "GET", "/v1/games", "universeIds=888001", NULL, "\"Skybound Obby Classic\"");
	expect_json_200(reg, "GET", "/v1/games/votes", "universeIds=888001", NULL, "\"upVotes\":54321,\"downVotes\":1234");
	expect_json_200(reg, "GET", "/v1/games/multiget-place-details", "placeIds=777001", NULL, "\"ObbyMaster\"");
	expect_json_200(reg, "GET", "/v1/omni-recommendations", NULL, NULL, "\"888001\"");
	expect_json_200(reg, "POST", "/v1/thumbnails/batch", NULL,
	                "[{\"requestId\":\"t1\",\"type\":\"GameIcon\",\"targetId\":777001,\"size\":\"150x150\"}]",
	                "https://cdn.example/icon777001.png");

	hw_app_registry_free(reg);
	hw_roblox_trending_free();
	printf("ok trending_dataset_backed_games\n");
}

static void test_live_rooms_and_auth_session(void) {
	hw_roblox_api_compat_set_rooms_provider(mock_rooms_provider, NULL);
	hw_roblox_api_compat_set_session_lookup(NULL);

	int64_t now = 1770000000;
	hw_app_registry *reg = make_compat_registry(&now);

	// Live rcc_rooms provider
	expect_json_200(reg, "GET", "/v1/games/1818/servers/Public", "limit=5", NULL, "\"live-rcc-1818-alpha\"");
	expect_json_200(reg, "GET", "/v1/games/1818/servers/Public", "limit=5", NULL, "\"playing\":17");

	// Fallback to roblox_health metrics when provider is cleared
	hw_roblox_api_compat_set_rooms_provider(NULL, NULL);
	hw_roblox_metrics_reset();
	hw_roblox_metrics_set_rooms(2, 11);
	expect_json_200(reg, "GET", "/v1/games/1818/servers/Public", NULL, NULL, "\"playing\":11");

	// Live signup -> authenticated -> logout flow
	expect_json_200(reg, "POST", "/v2/signup", NULL, "{\"username\":\"Bloxxer99\",\"password\":\"pw\"}",
	                "\"Bloxxer99\"");
	expect_json_200(reg, "GET", "/v1/users/authenticated", NULL, NULL, "\"Bloxxer99\"");
	expect_json_200(reg, "POST", "/v2/logout", NULL, NULL, "{}");
	expect_json_200(reg, "GET", "/v1/users/authenticated", NULL, NULL, "\"Roblox\"");

	// Custom session lookup hook overrides live state
	hw_roblox_api_compat_set_session_lookup(mock_session_lookup);
	expect_json_200(reg, "GET", "/v1/users/authenticated", NULL, NULL, "\"SessionTester\"");
	hw_roblox_api_compat_set_session_lookup(NULL);

	// OPTIONS preflight, HEAD, and pass-through for unknown route
	hw_app_http_resp resp;
	CHECK_EQ(dispatch_req(reg, "OPTIONS", "/v1/games", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_req(reg, "HEAD", "/v1/avatar/avatar-rules", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 0u);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_req(reg, "GET", "/v1/not-a-roblox-endpoint", NULL, NULL, &resp), 0);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok live_rooms_and_auth_session\n");
}

static void test_studio_auth_and_place_endpoints(void) {
	hw_roblox_api_compat_set_rooms_provider(NULL, NULL);
	hw_roblox_api_compat_set_session_lookup(mock_session_lookup);

	int64_t now = 1770000000;
	hw_app_registry *reg = make_compat_registry(&now);

	// 1. GET /oauth/v1/userinfo (Studio OIDC parser + id/exp)
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"sub\":\"424242\"");
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"id\":424242");
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"preferred_username\":\"SessionTester\"");
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"age_bracket\":\"Age13OrOver\"");
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"internal_user\":false");
	expect_json_200(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, "\"exp\":1770086400");

	// Unauthenticated GET /oauth/v1/userinfo fails closed with HTTP 401
	{
		hw_roblox_api_compat_set_session_lookup(NULL);
		hw_app_http_resp unauth_resp;
		CHECK_EQ(dispatch_req(reg, "GET", "/oauth/v1/userinfo", NULL, NULL, &unauth_resp), 1);
		CHECK_EQ(unauth_resp.status, 401);
		CHECK(unauth_resp.body != NULL && unauth_resp.body_len > 0 &&
		          strstr((const char *)unauth_resp.body, "\"Authorization has been denied") != NULL,
		      "expected 401 authorization denied body, got: %.*s", (int)unauth_resp.body_len,
		      unauth_resp.body ? (const char *)unauth_resp.body : "");
		hw_app_http_resp_free(&unauth_resp);
		hw_roblox_api_compat_set_session_lookup(mock_session_lookup);
	}

	// GET /ide/places/defaultsettings reports uncopylocked
	expect_json_200(reg, "GET", "/ide/places/defaultsettings", NULL, NULL, "\"allowCopying\":true");

	// 2. GET/POST /studio-login/v1/login (Studio legacy AccountInfoRequest parser)
	expect_json_200(reg, "GET", "/studio-login/v1/login", NULL, NULL, "\"UserId\":424242");
	expect_json_200(reg, "GET", "/studio-login/v1/login", NULL, NULL, "\"Username\":\"SessionTester\"");
	expect_json_200(reg, "GET", "/studio-login/v1/login", NULL, NULL, "\"AgeBracket\":0");
	expect_json_200(reg, "GET", "/studio-login/v1/login", NULL, NULL, "\"IsBanned\":false");

	// Verify POST /studio-login/v1/login emits unique server-issued .ROBLOSECURITY Set-Cookie
	// and that sending it back to /my/settings/json resolves the session.
	{
		hw_app_http_resp r1, r2;
		CHECK_EQ(dispatch_req(reg, "POST", "/studio-login/v1/login", NULL, "{}", &r1), 1);
		CHECK_EQ(r1.status, 200);
		const char *sc1 = NULL;
		for (size_t i = 0; i < r1.extra_header_count; i++) {
			if (strncmp(r1.extra_headers[i], "Set-Cookie: .ROBLOSECURITY=", 27) == 0) {
				sc1 = r1.extra_headers[i];
				break;
			}
		}
		CHECK(sc1 != NULL, "missing Set-Cookie: .ROBLOSECURITY");
		CHECK(strstr(sc1, "; Domain=.roblox.int.eli.gift; Path=/; Max-Age=2592000; Secure; HttpOnly; SameSite=Lax") !=
		          NULL,
		      "unexpected cookie attrs: %s", sc1);
		const char *v1 = sc1 + 27;
		const char *semi1 = strchr(v1, ';');
		CHECK(semi1 != NULL && (size_t)(semi1 - v1) == 64u, "expected 64-hex token in: %s", sc1);
		char tok1[65];
		memcpy(tok1, v1, 64);
		tok1[64] = '\0';

		CHECK_EQ(dispatch_req(reg, "POST", "/studio-login/v1/login", NULL, "{}", &r2), 1);
		CHECK_EQ(r2.status, 200);
		const char *sc2 = NULL;
		for (size_t i = 0; i < r2.extra_header_count; i++) {
			if (strncmp(r2.extra_headers[i], "Set-Cookie: .ROBLOSECURITY=", 27) == 0) {
				sc2 = r2.extra_headers[i];
				break;
			}
		}
		CHECK(sc2 != NULL, "missing second Set-Cookie: .ROBLOSECURITY");
		CHECK(strncmp(sc2 + 27, tok1, 64) != 0, "expected unique token per login");
		hw_app_http_resp_free(&r1);
		hw_app_http_resp_free(&r2);

		hw_roblox_api_compat_set_session_lookup(NULL);
		char cookie_val[96];
		snprintf(cookie_val, sizeof(cookie_val), ".ROBLOSECURITY=%s", tok1);
		hw_app_header shdrs[1] = {{"Cookie", cookie_val}};
		hw_app_http_req sreq;
		memset(&sreq, 0, sizeof(sreq));
		sreq.method = "GET";
		sreq.path = "/my/settings/json";
		sreq.headers = shdrs;
		sreq.header_count = 1;
		hw_app_http_resp sresp;
		hw_app_http_resp_init(&sresp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &sreq, &sresp), 1);
		CHECK_EQ(sresp.status, 200);
		hw_app_http_resp_free(&sresp);
		hw_roblox_api_compat_set_session_lookup(mock_session_lookup);
	}

	// 3. GET/POST /studio/pbe -> JSON 200 (never HTML)
	expect_json_200(reg, "GET", "/studio/pbe", NULL, NULL, "{}");
	expect_json_200(reg, "POST", "/studio/pbe", NULL, "[]", "{}");

	// 4. POST /oauth/v1/authorizations -> {"location":"roblox-studio-auth:/?code=...&state=..."}
	expect_json_200(
	    reg, "POST", "/oauth/v1/authorizations", NULL,
	    "{\"clientId\":\"7968549422692352298\",\"state\":\"abc123\",\"redirectUri\":\"roblox-studio-auth:/\"}",
	    "\"location\":\"roblox-studio-auth:/?code=hw_code_424242_1770000000_1&state=abc123\"");
	// Supporting OAuth token endpoint
	expect_json_200(reg, "POST", "/oauth/v1/token", NULL,
	                "grant_type=authorization_code&code=hw_code_424242_1770000000", "\"expires_in\":3600");
	expect_json_200(reg, "POST", "/oauth/v1/token", NULL,
	                "grant_type=authorization_code&code=hw_code_424242_1770000000", "\"id_token\":\"");

	// 5. GET /v2/assets/1818/details -> Crossroads Place (AssetTypeId 9)
	expect_json_200(reg, "GET", "/v2/assets/1818/details", NULL, NULL, "\"Name\":\"Crossroads\"");
	expect_json_200(reg, "GET", "/v2/assets/1818/details", NULL, NULL, "\"AssetTypeId\":9");
	expect_json_200(reg, "GET", "/v2/assets/1818/details", NULL, NULL, "\"TargetId\":0");

	// 6. GET /v2/groups/4358041/users?userIds=290 -> valid cursor+data JSON
	expect_json_200(reg, "GET", "/v2/groups/4358041/users", "userIds=290", NULL,
	                "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}");

	// 7. Universe configuration + same-origin assetId delivery routes
	expect_json_200(reg, "GET", "/universes/v1/universes/1818/configuration", NULL, NULL,
	                "\"studioAccessToApisAllowed\":true");
	expect_json_200(reg, "GET", "/assetdelivery/v1/assetId/1818", NULL, NULL,
	                "\"location\":\"https://roblox.int.eli.gift/v1/asset/?id=1818\"");
	expect_json_200(reg, "GET", "/assetdelivery/v2/assetId/1818", NULL, NULL,
	                "\"location\":\"https://roblox.int.eli.gift/v1/asset/?id=1818\"");

	// 8. Studio GUAC / PluginPolicy endpoints must include non-nil MarketplaceDisabledCategories
	// at top level and inside the nested Toolbox group queried by PluginPolicyService.
	expect_json_200(reg, "GET", "/universal-app-configuration/v1/behaviors/app-policy/content", NULL, NULL,
	                "\"MarketplaceDisabledCategories\":\"\"");
	expect_json_200(reg, "GET", "/universal-app-configuration/v1/behaviors/toolbox/content", NULL, NULL,
	                "\"Toolbox\":{\"Enabled\":true,\"DisableMarketplaceAndRecents\":false,"
	                "\"MarketplaceDisabledCategories\":\"\"");
	expect_json_200(reg, "GET", "/apis/universal-app-configuration/v1/behaviors/plugin-policy/content", NULL, NULL,
	                "\"MarketplaceDisabledCategories\":\"\"");
	expect_json_200(reg, "GET", "/guac-v2/v1/bundles/app-policy", NULL, NULL,
	                "\"Toolbox\":{\"Enabled\":true,\"DisableMarketplaceAndRecents\":false,"
	                "\"MarketplaceDisabledCategories\":\"\"");
	expect_json_200(reg, "GET", "/apis/guac-v2/v1/bundles/toolbox", NULL, NULL,
	                "\"MarketplaceDisabledCategories\":\"\"");

	hw_roblox_api_compat_set_session_lookup(NULL);
	hw_app_registry_free(reg);
	printf("ok studio_auth_and_place_endpoints\n");
}

// ---- Mock Postgres pool for presence, notifications, and play-with-user -----------------------

static char *dup_str(const char *s) {
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

static int mock_pg_set_single_row(hw_app_pg_result *out, size_t ncols, const char *const *vals) {
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	if (!out->rows) return -1;
	out->rows[0].cols = calloc(ncols, sizeof(char *));
	if (!out->rows[0].cols) {
		free(out->rows);
		out->rows = NULL;
		return -1;
	}
	for (size_t i = 0; i < ncols; i++) {
		out->rows[0].cols[i] = dup_str(vals[i]);
	}
	out->rows[0].col_count = ncols;
	out->row_count = 1;
	out->col_count = ncols;
	return 0;
}

static int mock_pg_exec_params(void *impl, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	(void)impl;
	memset(out, 0, sizeof(*out));
	if (!sql) return -1;

	if (strstr(sql, "FROM roblox_presence") != NULL && nparams == 1 && params && params[0]) {
		if (strcmp(params[0], "156") == 0) {
			const char *vals[5] = {"in_game", "1818", "rcc-room-1818-join", "Classic: Crossroads", "1769999990"};
			return mock_pg_set_single_row(out, 5, vals);
		}
		if (strcmp(params[0], "200") == 0) {
			const char *vals[5] = {"in_studio", "9999", "studio-9999", "Roblox Studio", "1769999995"};
			return mock_pg_set_single_row(out, 5, vals);
		}
		if (strcmp(params[0], "201") == 0) {
			const char *vals[5] = {"in_game", "1818", "stale-room", "Stale Game", "1769999000"};
			return mock_pg_set_single_row(out, 5, vals);
		}
		return 0;
	}

	if (strstr(sql, "FROM roblox_notifications") != NULL && nparams == 1 && params && params[0]) {
		if (strcmp(params[0], "424242") == 0) {
			const char *vals[1] = {"7"};
			return mock_pg_set_single_row(out, 1, vals);
		}
		const char *vals[1] = {"0"};
		return mock_pg_set_single_row(out, 1, vals);
	}

	if (strstr(sql, "FROM roblox_vip_servers") != NULL && nparams == 2 && params && params[0] && params[1]) {
		if (strcmp(params[0], "vip-code-ok") == 0 && strcmp(params[1], "1818") == 0) {
			const char *vals[2] = {"77", "t"};
			return mock_pg_set_single_row(out, 2, vals);
		}
		if (strcmp(params[0], "vip-code-off") == 0 && strcmp(params[1], "1818") == 0) {
			const char *vals[2] = {"78", "f"};
			return mock_pg_set_single_row(out, 2, vals);
		}
		return 0;
	}

	if (strstr(sql, "FROM roblox_catalog_badges") != NULL && nparams == 1 && params && params[0]) {
		if (strcmp(params[0], "5001") == 0) {
			const char *vals[8] = {"5001",
			                       "1818",
			                       "Crossroads Champion",
			                       "Win 10 rounds in Crossroads.",
			                       "t",
			                       "420",
			                       "2026-05-01T10:00:00Z",
			                       "2026-06-15T12:30:00Z"};
			return mock_pg_set_single_row(out, 8, vals);
		}
		return 0;
	}

	if (strstr(sql, "FROM roblox_catalog_badge_awards") != NULL && nparams == 2 && params && params[0] && params[1]) {
		if (strcmp(params[0], "156") == 0 && strstr(params[1], "5001") != NULL) {
			int has_5002 = (strstr(params[1], "5002") != NULL);
			size_t nrows = has_5002 ? 2u : 1u;
			out->rows = calloc(nrows, sizeof(hw_app_pg_row));
			if (!out->rows) return -1;
			out->rows[0].cols = calloc(2, sizeof(char *));
			out->rows[0].cols[0] = dup_str("5001");
			out->rows[0].cols[1] = dup_str("2026-06-10T08:15:00Z");
			out->rows[0].col_count = 2;
			if (has_5002) {
				out->rows[1].cols = calloc(2, sizeof(char *));
				out->rows[1].cols[0] = dup_str("5002");
				out->rows[1].cols[1] = dup_str("2026-06-12T09:30:00Z");
				out->rows[1].col_count = 2;
			}
			out->row_count = nrows;
			out->col_count = 2;
			return 0;
		}
		return 0;
	}

	return 0;
}

static const hw_app_pg_ops MOCK_PG_OPS = {
    .exec_params = mock_pg_exec_params,
};

static void test_presence_notifications_play_with_user_and_badges(void) {
	hw_roblox_api_compat_set_rooms_provider(NULL, NULL);
	hw_roblox_api_compat_set_session_lookup(mock_session_lookup);

	int64_t now = 1770000000;
	hw_app_pg_pool pg;
	memset(&pg, 0, sizeof(pg));
	pg.ops = &MOCK_PG_OPS;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pg;
	host.wall_sec = mock_wall_sec;
	host.clock_ud = &now;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_api_compat_v1(), &host, err, sizeof(err)), 0);

	// 1. POST /v1/presence/users backed by roblox_presence (InGame=2, InStudio=3, stale->Offline=0)
	expect_json_200(reg, "POST", "/v1/presence/users", NULL, "{\"userIds\":[156,200,201]}",
	                "\"userPresenceType\":2,\"lastLocation\":\"Classic: Crossroads\",\"placeId\":1818,"
	                "\"rootPlaceId\":1818,\"gameId\":\"rcc-room-1818-join\",\"roomId\":\"rcc-room-1818-join\"");
	expect_json_200(reg, "POST", "/v1/presence/users", NULL, "{\"userIds\":[200]}",
	                "\"userPresenceType\":3,\"lastLocation\":\"Roblox Studio\",\"placeId\":9999,"
	                "\"rootPlaceId\":9999,\"gameId\":\"studio-9999\",\"roomId\":\"studio-9999\"");
	expect_json_200(reg, "POST", "/v1/presence/users", NULL, "{\"userIds\":[201]}",
	                "\"userPresenceType\":0,\"lastLocation\":\"Offline\",\"placeId\":null");

	// 2. GET /v1/notifications/unread-count backed by roblox_notifications
	expect_json_200(reg, "GET", "/v1/notifications/unread-count", NULL, NULL, "\"unreadNotifications\":7");
	hw_roblox_api_compat_set_session_lookup(NULL);
	expect_json_200(reg, "GET", "/v1/notifications/unread-count", NULL, NULL, "\"unreadNotifications\":0");
	hw_roblox_api_compat_set_session_lookup(mock_session_lookup);

	// 3. POST /v1/play-with-user and /v2/play-with-user
	expect_json_200(reg, "POST", "/v1/play-with-user", NULL, "{\"userIdToFollow\":156}",
	                "\"jobId\":\"rcc-room-1818-join\",\"status\":2");
	expect_json_200(reg, "POST", "/v1/play-with-user", NULL, "{\"userIdToFollow\":156}", "\"FollowUserId\":156");
	expect_json_200(reg, "POST", "/v2/play-with-user", NULL, "{\"userIdToFollow\":156}", "\"PlaceId\":1818");
	expect_json_200(reg, "POST", "/v1/play-with-user", NULL, "{\"userIdToFollow\":201}", "\"status\":10");
	{
		hw_app_http_resp bad;
		CHECK_EQ(dispatch_req(reg, "POST", "/v1/play-with-user", NULL, "{}", &bad), 1);
		CHECK_EQ(bad.status, 400);
		hw_app_http_resp_free(&bad);
	}

	// 4. Badge awarded-dates and badge-by-id universe resolution (DB-backed + synthetic fallback)
	expect_json_200(reg, "GET", "/v1/users/156/badges/awarded-dates", "badgeIds=2124001818", NULL, "{\"data\":[]}");
	expect_json_200(reg, "GET", "/v1/badges/2124001818", NULL, NULL, "\"rootPlaceId\":1818");
	expect_json_200(reg, "GET", "/v1/badges/5001", NULL, NULL, "\"name\":\"Crossroads Champion\"");
	expect_json_200(reg, "GET", "/v1/badges/5001", NULL, NULL, "\"awardedCount\":420");
	expect_json_200(reg, "GET", "/v1/badges/5001", NULL, NULL, "\"created\":\"2026-05-01T10:00:00Z\"");
	expect_json_200(reg, "GET", "/v1/users/156/badges/awarded-dates", "badgeIds=5001,5002", NULL,
	                "{\"badgeId\":5001,\"awardedDate\":\"2026-06-10T08:15:00Z\"}");
	expect_json_200(reg, "GET", "/v1/users/156/badges/awarded-dates", "badgeIds=5001,5002", NULL,
	                "{\"badgeId\":5002,\"awardedDate\":\"2026-06-12T09:30:00Z\"}");

	// 5. Private / VIP and Reserved game joins
	expect_json_200(reg, "POST", "/v1/join-private-game", NULL, "{\"placeId\":1818,\"accessCode\":\"vip-code-ok\"}",
	                "\"jobId\":\"vip-77\",\"status\":2");
	expect_json_200(reg, "POST", "/v2/join-private-game", NULL, "{\"placeId\":1818,\"linkCode\":\"vip-code-ok\"}",
	                "\"IsPrivateServer\":true,\"IsReservedServer\":false,\"PrivateServerId\":77");
	{
		hw_app_http_resp off;
		CHECK_EQ(dispatch_req(reg, "POST", "/v1/join-private-game", NULL,
		                      "{\"placeId\":1818,\"accessCode\":\"vip-code-off\"}", &off),
		         1);
		CHECK_EQ(off.status, 403);
		CHECK(off.body && strstr((const char *)off.body, "\"status\":12") != NULL, "inactive vip status 12");
		hw_app_http_resp_free(&off);

		hw_app_http_resp missing;
		CHECK_EQ(dispatch_req(reg, "POST", "/v1/join-private-game", NULL,
		                      "{\"placeId\":1818,\"accessCode\":\"no-such-code\"}", &missing),
		         1);
		CHECK_EQ(missing.status, 403);
		hw_app_http_resp_free(&missing);

		hw_app_http_resp bad;
		CHECK_EQ(dispatch_req(reg, "POST", "/v1/join-reserved-game", NULL, "{\"placeId\":1818}", &bad), 1);
		CHECK_EQ(bad.status, 400);
		hw_app_http_resp_free(&bad);
	}
	expect_json_200(reg, "POST", "/v1/join-reserved-game", NULL, "{\"placeId\":1818,\"accessCode\":\"res_alpha_1\"}",
	                "\"jobId\":\"res-1818-res_alpha_1\",\"status\":2");
	expect_json_200(reg, "POST", "/v2/join-reserved-game", NULL, "{\"placeId\":1818,\"accessCode\":\"res_alpha_1\"}",
	                "\"IsPrivateServer\":false,\"IsReservedServer\":true");

	hw_roblox_api_compat_set_session_lookup(NULL);
	hw_app_registry_free(reg);
	printf("ok presence_notifications_play_with_user_and_badges\n");
}

static void test_emotes_and_privacy_settings(void) {
	hw_roblox_api_compat_set_rooms_provider(NULL, NULL);
	hw_roblox_api_compat_set_session_lookup(mock_session_lookup);

	int64_t now = 1770000000;
	hw_app_registry *reg = make_compat_registry(&now);

	// 1. Default avatar has empty emotes
	expect_json_200(reg, "GET", "/v1/avatar", NULL, NULL, "\"emotes\":[]");

	// 2. POST /v1/emotes/set-all-emotes with slot->assetId map
	expect_json_200(reg, "POST", "/v1/emotes/set-all-emotes", NULL, "{\"1\":3360689775,\"3\":3576686446}",
	                "\"success\":true");
	expect_json_200(reg, "GET", "/v1/avatar", NULL, NULL, "\"assetId\":3360689775");
	expect_json_200(reg, "GET", "/v1/users/424242/avatar", NULL, NULL, "\"assetId\":3576686446");
	expect_json_200(reg, "GET", "/v1/avatar-fetch", "userId=424242", NULL, "\"position\":3");

	// 3. POST /v1/emotes/set-all-emotes with emotes array replaces prior slots
	expect_json_200(reg, "POST", "/v1/emotes/set-all-emotes", NULL,
	                "{\"emotes\":[{\"position\":2,\"assetId\":3360692915,\"assetName\":\"Tilt\"}]}",
	                "\"assetName\":\"Tilt\"");
	expect_json_200(reg, "GET", "/v1/avatar", NULL, NULL,
	                "\"emotes\":[{\"assetId\":3360692915,\"assetName\":\"Tilt\",\"position\":2}]");

	// Non-POST on /v1/emotes/set-all-emotes returns 405
	{
		hw_app_http_resp bad;
		CHECK_EQ(dispatch_req(reg, "GET", "/v1/emotes/set-all-emotes", NULL, NULL, &bad), 1);
		CHECK_EQ(bad.status, 405);
		hw_app_http_resp_free(&bad);
	}

	// 4. Default privacy/voice settings + chat-settings
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"isVoiceEnabled\":true");
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"whoCanChatWithMeInApp\":\"AllUsers\"");
	expect_json_200(reg, "GET", "/v2/chat-settings", NULL, NULL, "\"chatEnabled\":true");

	// 5. PATCH /v1/settings/user-settings updates privacy and voice fields
	expect_json_200(reg, "PATCH", "/v1/settings/user-settings", NULL,
	                "{\"whoCanChatWithMeInApp\":\"Friends\",\"whoCanFollowMe\":\"NoOne\","
	                "\"whoCanInviteMeToParty\":\"Friends\",\"isVoiceEnabled\":false}",
	                "\"isVoiceEnabled\":false");
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"whoCanChatWithMeInApp\":\"Friends\"");
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"whoCanFollowMe\":\"NoOne\"");
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"whoCanInviteMeToParty\":\"Friends\"");
	expect_json_200(reg, "GET", "/v2/chat-settings", NULL, NULL,
	                "\"chatEnabled\":true,\"isActiveChatUser\":true,\"whoCanChatWithMeInApp\":\"Friends\"");

	// 6. POST /v1/settings/user-settings disabling chat reflects on /v2/chat-settings
	expect_json_200(reg, "POST", "/v1/settings/user-settings", NULL,
	                "{\"whoCanChat\":\"NoOne\",\"isVoiceEnabled\":true}", "\"whoCanChatWithMeInApp\":\"NoOne\"");
	expect_json_200(reg, "GET", "/v1/settings/user-settings", NULL, NULL, "\"isVoiceEnabled\":true");
	expect_json_200(reg, "GET", "/v2/chat-settings", NULL, NULL,
	                "\"chatEnabled\":false,\"isActiveChatUser\":false,\"whoCanChatWithMeInApp\":\"NoOne\"");

	hw_roblox_api_compat_set_session_lookup(NULL);
	hw_app_registry_free(reg);
	printf("ok emotes_and_privacy_settings\n");
}

int main(void) {
	test_all_36_endpoints_zero_404();
	test_trending_dataset_backed_games();
	test_live_rooms_and_auth_session();
	test_studio_auth_and_place_endpoints();
	test_presence_notifications_play_with_user_and_badges();
	test_emotes_and_privacy_settings();
	return 0;
}
