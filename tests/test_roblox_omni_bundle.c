/*
 * tests/test_roblox_omni_bundle.c - Unit tests for single-round-trip omni-bundle & telemetry blackhole.
 */
#include "holywisp/app.h"

#include "apps/roblox_omni_bundle.h"
#include "apps/roblox_trending.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- Helpers ----------------------------------------------------------------------------------

static int64_t mock_wall_sec(void *ud) {
	return *(int64_t *)ud;
}

static int dispatch_req(const hw_app_registry *reg, const char *method, const char *path, const hw_app_header *headers,
                        size_t header_count, const char *body, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.headers = headers;
	req.header_count = header_count;
	if (body) {
		req.body = (const uint8_t *)body;
		req.body_len = strlen(body);
	}
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static const char *find_resp_header(const hw_app_http_resp *resp, const char *prefix) {
	size_t plen = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncmp(resp->extra_headers[i], prefix, plen) == 0) {
			return resp->extra_headers[i] + plen;
		}
	}
	return NULL;
}

static hw_app_registry *make_omni_registry(int64_t *wall_clock) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = mock_wall_sec;
	host.clock_ud = wall_clock;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_omni_bundle_v1(), &host, err, sizeof(err)), 0);
	return reg;
}

// ---- Mock providers ---------------------------------------------------------------------------

static size_t mock_rooms_provider(void *ud, hw_roblox_omni_room *out, size_t max_out) {
	(void)ud;
	if (max_out == 0) return 0;
	memset(&out[0], 0, sizeof(out[0]));
	snprintf(out[0].id, sizeof(out[0].id), "room-omni-74232401");
	out[0].place_id = 74232401;
	snprintf(out[0].place, sizeof(out[0].place), "Murder_Mystery.rbxlx");
	snprintf(out[0].title, sizeof(out[0].title), "Murder");
	out[0].players = 9;
	out[0].max_players = 16;
	out[0].is_private = 0;
	return 1;
}

static int mock_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                               char *err, size_t err_cap) {
	(void)req;
	(void)pg;
	(void)err;
	(void)err_cap;
	memset(out, 0, sizeof(*out));
	out->account_id = 9001;
	snprintf(out->username, sizeof(out->username), "OmniPlayer");
	snprintf(out->display_name, sizeof(out->display_name), "Omni Player");
	out->is_admin = 0;
	return 1;
}

// ---- Test cases -------------------------------------------------------------------------------

static void test_omni_bundle_basic_and_etag(void) {
	int64_t now = 1734700000;
	hw_roblox_omni_bundle_set_rooms_provider(NULL, NULL);
	hw_roblox_omni_bundle_set_session_lookup(NULL);
	hw_roblox_omni_bundle_invalidate_cache();

	hw_app_registry *reg = make_omni_registry(&now);
	hw_app_http_resp resp;
	int rc = dispatch_req(reg, "GET", "/roblox/omni-bundle", NULL, 0, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "application/json") != NULL, "content_type=%s", resp.content_type);
	CHECK(resp.body != NULL && resp.body_len > 0, "empty body");

	const char *etag = find_resp_header(&resp, "ETag: ");
	const char *cc = find_resp_header(&resp, "Cache-Control: ");
	CHECK(etag != NULL && etag[0] == '"', "missing ETag");
	CHECK(cc != NULL && strstr(cc, "public") != NULL, "missing public Cache-Control: %s", cc ? cc : "(null)");

	char *body_str = malloc(resp.body_len + 1);
	CHECK(body_str != NULL, "malloc");
	memcpy(body_str, resp.body, resp.body_len);
	body_str[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(body_str), "invalid JSON: %s", body_str);
	CHECK(strstr(body_str, "\"sorts\":[") != NULL, "missing sorts");
	CHECK(strstr(body_str, "\"contentMetadata\":{\"Game\":{") != NULL, "missing contentMetadata.Game");
	CHECK(strstr(body_str, "\"activeRooms\":[]") != NULL, "missing activeRooms");
	CHECK(strstr(body_str, "\"user\":null") != NULL, "missing user");
	CHECK(strstr(body_str, "\"topicId\":\"continue\"") != NULL, "missing continue sort");
	CHECK(strstr(body_str, "\"topicId\":\"recommended\"") != NULL, "missing recommended sort");
	CHECK(strstr(body_str, "\"topicId\":\"top_playing\"") != NULL, "missing top_playing sort");
	CHECK(strstr(body_str, "\"topicId\":\"top_rated\"") != NULL, "missing top_rated sort");
	CHECK(strstr(body_str, "\"topicId\":\"classic_2006_2010\"") != NULL, "missing classic_2006_2010 sort");
	CHECK(strstr(body_str, "\"topicId\":\"classic_2011_2014\"") != NULL, "missing classic_2011_2014 sort");
	CHECK(strstr(body_str, "\"topicId\":\"up_and_coming\"") != NULL, "missing up_and_coming sort");
	free(body_str);

	char saved_etag[64];
	snprintf(saved_etag, sizeof(saved_etag), "%s", etag);
	hw_app_http_resp_free(&resp);

	// If-None-Match -> 304 Not Modified
	hw_app_header inm = {.name = "If-None-Match", .value = saved_etag};
	rc = dispatch_req(reg, "GET", "/roblox/omni-bundle", &inm, 1, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 304);
	CHECK_EQ(resp.body_len, (size_t)0);
	hw_app_http_resp_free(&resp);

	// HEAD -> 200 with empty body and matching ETag
	rc = dispatch_req(reg, "HEAD", "/roblox/omni-bundle", NULL, 0, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, (size_t)0);
	const char *head_etag = find_resp_header(&resp, "ETag: ");
	CHECK(head_etag != NULL && strcmp(head_etag, saved_etag) == 0, "HEAD ETag mismatch");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void test_omni_bundle_with_trending_rooms_and_user(void) {
	// Write a minimal trending fixture file to verify trending integration.
	char tmpl[] = "/tmp/hw_omni_trending_XXXXXX";
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0, "mkstemp");
	const char *fixture =
	    "{\"version\":1,\"generatedAt\":\"2026-12-20T00:00:00Z\",\"charts\":{"
	    "\"all\":{\"items\":[{\"placeId\":1818,\"universeId\":1818,\"canonicalId\":\"crossroads\","
	    "\"title\":\"Classic Crossroads\",\"creator\":\"Roblox\",\"creatorUserId\":1,\"era\":\"2006-2010\","
	    "\"year\":2006,\"genre\":\"Fighting\",\"description\":\"Classic arena\",\"visits\":12000000,"
	    "\"playing\":320,\"upvotes\":5000,\"downvotes\":100,\"likeRatio\":0.9804,\"favoritesCount\":9000,"
	    "\"maxPlayers\":12,\"iconUrl\":\"/thumbs/1818-icon.png\",\"thumbnailUrl\":\"/thumbs/1818-thumb.png\","
	    "\"variantCount\":1,\"hasUncopylocked\":true,\"source\":\"archive\",\"captureTimestamp\":\"2026-01-01\"}],"
	    "\"rankings\":{\"trending\":[0],\"top_visits\":[0],\"most_playing\":[0],\"top_rated\":[0],\"up_and_coming\":[0]}},"
	    "\"2006-2010\":{\"items\":[{\"placeId\":1818,\"universeId\":1818,\"canonicalId\":\"crossroads\","
	    "\"title\":\"Classic Crossroads\",\"creator\":\"Roblox\",\"creatorUserId\":1,\"era\":\"2006-2010\","
	    "\"year\":2006,\"genre\":\"Fighting\",\"description\":\"Classic arena\",\"visits\":12000000,"
	    "\"playing\":320,\"upvotes\":5000,\"downvotes\":100,\"likeRatio\":0.9804,\"favoritesCount\":9000,"
	    "\"maxPlayers\":12,\"iconUrl\":\"/thumbs/1818-icon.png\",\"thumbnailUrl\":\"/thumbs/1818-thumb.png\","
	    "\"variantCount\":1,\"hasUncopylocked\":true,\"source\":\"archive\",\"captureTimestamp\":\"2026-01-01\"}],"
	    "\"rankings\":{\"trending\":[0],\"top_visits\":[0],\"most_playing\":[0],\"top_rated\":[0],\"up_and_coming\":[0]}}}}";
	ssize_t wr = write(fd, fixture, strlen(fixture));
	CHECK(wr == (ssize_t)strlen(fixture), "write fixture");
	close(fd);

	CHECK_EQ(hw_roblox_trending_load(tmpl), 0);
	unlink(tmpl);

	int64_t now = 1734700100;
	hw_roblox_omni_bundle_set_rooms_provider(mock_rooms_provider, NULL);
	hw_roblox_omni_bundle_set_session_lookup(mock_session_lookup);
	hw_roblox_omni_bundle_invalidate_cache();

	hw_app_registry *reg = make_omni_registry(&now);
	hw_app_http_resp resp;
	int rc = dispatch_req(reg, "GET", "/roblox/omni-bundle", NULL, 0, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 200);

	const char *cc = find_resp_header(&resp, "Cache-Control: ");
	CHECK(cc != NULL && strstr(cc, "private") != NULL, "expected private Cache-Control for authed user");

	char *body_str = malloc(resp.body_len + 1);
	CHECK(body_str != NULL, "malloc");
	memcpy(body_str, resp.body, resp.body_len);
	body_str[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(body_str), "invalid JSON: %s", body_str);
	CHECK(strstr(body_str, "\"Classic Crossroads\"") != NULL, "missing trending game");
	CHECK(strstr(body_str, "\"room-omni-74232401\"") != NULL, "missing active room");
	CHECK(strstr(body_str, "\"OmniPlayer\"") != NULL, "missing user summary");
	CHECK(strstr(body_str, "\"isAuthenticated\":true") != NULL, "missing isAuthenticated");
	free(body_str);
	hw_app_http_resp_free(&resp);

	// Reload clears cache cleanly
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_reload_all(reg, err, sizeof(err)), 0);

	hw_roblox_omni_bundle_set_rooms_provider(NULL, NULL);
	hw_roblox_omni_bundle_set_session_lookup(NULL);
	hw_roblox_trending_free();
	hw_app_registry_free(reg);
}

static void test_perf_collect_device_blackhole(void) {
	int64_t now = 1734700200;
	hw_app_registry *reg = make_omni_registry(&now);

	hw_app_http_resp resp;
	int rc = dispatch_req(reg, "POST", "/perf-collect/device", NULL, 0, "{\"fps\":60}", &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 204);
	CHECK_EQ(resp.body_len, (size_t)0);
	hw_app_http_resp_free(&resp);

	// OPTIONS preflight -> 204
	rc = dispatch_req(reg, "OPTIONS", "/perf-collect/device", NULL, 0, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	// GET -> 405 Method Not Allowed
	rc = dispatch_req(reg, "GET", "/perf-collect/device", NULL, 0, NULL, &resp);
	CHECK_EQ(rc, 1);
	CHECK_EQ(resp.status, 405);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

typedef struct thread_ctx {
	const hw_app_registry *reg;
	int ok;
} thread_ctx;

static void *omni_reader_thread(void *arg) {
	thread_ctx *ctx = (thread_ctx *)arg;
	ctx->ok = 1;
	for (int i = 0; i < 32; i++) {
		if ((i & 7) == 0) hw_roblox_omni_bundle_invalidate_cache();
		hw_app_http_resp resp;
		int rc = dispatch_req(ctx->reg, "GET", "/roblox/omni-bundle", NULL, 0, NULL, &resp);
		if (rc != 1 || resp.status != 200 || resp.body_len == 0) {
			ctx->ok = 0;
			hw_app_http_resp_free(&resp);
			return NULL;
		}
		hw_app_http_resp_free(&resp);
	}
	return NULL;
}

static void test_omni_bundle_thread_safety(void) {
	int64_t now = 1734700300;
	hw_roblox_omni_bundle_set_rooms_provider(NULL, NULL);
	hw_roblox_omni_bundle_set_session_lookup(NULL);
	hw_app_registry *reg = make_omni_registry(&now);

	pthread_t tids[4];
	thread_ctx ctxs[4];
	for (int i = 0; i < 4; i++) {
		ctxs[i].reg = reg;
		ctxs[i].ok = 0;
		CHECK_EQ(pthread_create(&tids[i], NULL, omni_reader_thread, &ctxs[i]), 0);
	}
	for (int i = 0; i < 4; i++) {
		pthread_join(tids[i], NULL);
		CHECK_EQ(ctxs[i].ok, 1);
	}
	hw_app_registry_free(reg);
}

int main(void) {
	test_omni_bundle_basic_and_etag();
	test_omni_bundle_with_trending_rooms_and_user();
	test_perf_collect_device_blackhole();
	test_omni_bundle_thread_safety();
	printf("test_roblox_omni_bundle: all tests passed\n");
	return 0;
}
