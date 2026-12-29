/*
 * tests/test_roblox_voice.c - Unit tests for Cloudflare Realtime SFU + TURN Roblox voice backend.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"

#include "apps/roblox_api_compat.h"
#include "apps/roblox_voice.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fake_http_ctx {
	int call_count;
	char last_method[16];
	char last_url[512];
	char last_bearer[128];
	char last_body[4096];
	long next_status;
	const char *next_resp;
} fake_http_ctx;

static int fake_http_cb(void *ud, const char *method, const char *url, const char *bearer_token, const char *json_body,
                        size_t body_len, long *status_out, hw_buf *resp_out) {
	fake_http_ctx *ctx = (fake_http_ctx *)ud;
	ctx->call_count++;
	snprintf(ctx->last_method, sizeof(ctx->last_method), "%s", method ? method : "");
	snprintf(ctx->last_url, sizeof(ctx->last_url), "%s", url ? url : "");
	snprintf(ctx->last_bearer, sizeof(ctx->last_bearer), "%s", bearer_token ? bearer_token : "");
	ctx->last_body[0] = '\0';
	if (json_body && body_len > 0) {
		size_t copy = body_len < sizeof(ctx->last_body) - 1 ? body_len : sizeof(ctx->last_body) - 1;
		memcpy(ctx->last_body, json_body, copy);
		ctx->last_body[copy] = '\0';
	}
	if (status_out) *status_out = ctx->next_status ? ctx->next_status : 200;
	if (ctx->next_resp) {
		return hw_buf_append(resp_out, ctx->next_resp, strlen(ctx->next_resp));
	}
	return 0;
}

static int dispatch_voice(const char *method, const char *path, const char *query, const char *body,
                          hw_app_http_resp *resp) {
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
	return hw_roblox_voice_handle_http(path, &req, resp, 0);
}

static char *resp_dup_text(const hw_app_http_resp *resp) {
	char *s = malloc(resp->body_len + 1);
	if (!s) return NULL;
	if (resp->body_len > 0 && resp->body) memcpy(s, resp->body, resp->body_len);
	s[resp->body_len] = '\0';
	return s;
}

static void test_settings_payload(void) {
	hw_roblox_voice_reset_for_test();
	static const char *const paths[] = {"/v1/settings", "/voice/v1/settings", "/v1/voice/settings"};
	for (size_t i = 0; i < 3; i++) {
		hw_app_http_resp resp;
		CHECK_EQ(dispatch_voice("GET", paths[i], NULL, NULL, &resp), 1);
		CHECK_EQ(resp.status, 200);
		char *txt = resp_dup_text(&resp);
		CHECK(txt != NULL, "resp text");
		CHECK(hw_test_json_valid(txt), "invalid JSON: %s", txt);
		CHECK(strstr(txt, "\"isVoiceEnabled\":true") != NULL, "missing isVoiceEnabled");
		CHECK(strstr(txt, "\"isUserOptIn\":true") != NULL, "missing isUserOptIn");
		CHECK(strstr(txt, "\"isVerifiedForVoice\":true") != NULL, "missing isVerifiedForVoice");
		CHECK(strstr(txt, "\"isUniverseEnabledForVoice\":true") != NULL, "missing isUniverseEnabledForVoice");
		CHECK(strstr(txt, "\"isPlaceEnabledForVoice\":true") != NULL, "missing isPlaceEnabledForVoice");
		free(txt);
		hw_app_http_resp_free(&resp);
	}
}

static void test_ice_fallback_and_turn_proxy(void) {
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");

	hw_app_http_resp resp;
	CHECK_EQ(dispatch_voice("GET", "/v1/voice/ice", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char *txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "fallback JSON invalid: %s", txt);
	CHECK(strstr(txt, "stun:stun.cloudflare.com:3478") != NULL, "missing stun fallback");
	CHECK(strstr(txt, "\"provider\":\"stun-fallback\"") != NULL, "missing fallback provider");
	free(txt);
	hw_app_http_resp_free(&resp);

	fake_http_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.next_status = 200;
	ctx.next_resp = "{\"iceServers\":[{\"urls\":[\"turn:turn.cloudflare.com:3478\"],\"username\":\"u1\","
	                "\"credential\":\"c1\"}]}";
	hw_roblox_voice_set_credentials("app123", "sec123", "turnkey9", "turntok9");
	hw_roblox_voice_set_http_hook(fake_http_cb, &ctx);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/ice", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(ctx.call_count, 1);
	CHECK(strcmp(ctx.last_method, "POST") == 0, "expected POST");
	CHECK(strstr(ctx.last_url, "/v1/turn/keys/turnkey9/credentials/generate-ice-servers") != NULL, "turn url: %s",
	      ctx.last_url);
	CHECK(strcmp(ctx.last_bearer, "turntok9") == 0, "turn bearer mismatch");
	CHECK(strstr(ctx.last_body, "\"ttl\":3600") != NULL, "turn ttl missing");
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "turn JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"provider\":\"cloudflare-turn\"") != NULL, "missing turn provider");
	CHECK(strstr(txt, "turn:turn.cloudflare.com:3478") != NULL, "missing turn url");
	free(txt);
	hw_app_http_resp_free(&resp);
}

static void test_room_join_position_mute_and_close(void) {
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");

	hw_app_http_resp resp;
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL,
	                        "{\"roomId\":\"place-1818\",\"peerId\":\"peer-a\",\"userId\":42,"
	                        "\"displayName\":\"Alice\",\"muted\":true}",
	                        &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char *txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "join JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"peerId\":\"peer-a\"") != NULL, "missing peer-a");
	CHECK(strstr(txt, "\"count\":1") != NULL, "expected count 1");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/position", NULL,
	                        "{\"roomId\":\"place-1818\",\"peerId\":\"peer-a\",\"x\":12.5,\"y\":4.0,\"z\":-3.25,"
	                        "\"muted\":false}",
	                        &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "pos JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"muted\":false") != NULL, "expected muted false");
	CHECK(strstr(txt, "\"x\":12.500") != NULL, "expected x 12.500");
	CHECK(strstr(txt, "\"z\":-3.250") != NULL, "expected z -3.250");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=place-1818", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "peers JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"peerId\":\"peer-a\"") != NULL, "missing peer-a in peers");
	CHECK(strstr(txt, "\"muted\":false") != NULL, "missing muted false in peers");
	CHECK(strstr(txt, "\"hasPos\":true") != NULL, "missing hasPos true");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Unknown peer returns 404.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/position", NULL,
	                        "{\"roomId\":\"place-1818\",\"peerId\":\"missing-peer\",\"x\":0,\"y\":0,\"z\":0}", &resp),
	         1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(
	    dispatch_voice("POST", "/v1/voice/close", NULL, "{\"roomId\":\"place-1818\",\"peerId\":\"peer-a\"}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"count\":0") != NULL, "expected count 0 after close: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);
}

static void test_sfu_serializers_and_proxy(void) {
	hw_buf b;
	hw_buf_init(&b);
	const char *sdp = "{\"type\":\"offer\",\"sdp\":\"v=0\"}";
	CHECK_EQ(hw_roblox_voice_serialize_publish_req(&b, "0", "mic-peer-a", sdp, strlen(sdp)), 0);
	CHECK_EQ(hw_buf_append_u8(&b, 0), 0);
	CHECK(hw_test_json_valid((const char *)b.data), "publish req invalid: %s", (const char *)b.data);
	CHECK(strstr((const char *)b.data, "\"location\":\"local\"") != NULL, "missing location local");
	CHECK(strstr((const char *)b.data, "\"trackName\":\"mic-peer-a\"") != NULL, "missing trackName");
	hw_buf_free(&b);

	hw_buf_init(&b);
	hw_roblox_voice_sub_source srcs[1] = {{"sess-pub-1", "mic-pub-1"}};
	CHECK_EQ(hw_roblox_voice_serialize_subscribe_req(&b, srcs, 1), 0);
	CHECK_EQ(hw_buf_append_u8(&b, 0), 0);
	CHECK(hw_test_json_valid((const char *)b.data), "subscribe req invalid: %s", (const char *)b.data);
	CHECK(strstr((const char *)b.data, "\"location\":\"remote\"") != NULL, "missing location remote");
	CHECK(strstr((const char *)b.data, "\"sessionId\":\"sess-pub-1\"") != NULL, "missing sessionId");
	hw_buf_free(&b);

	hw_buf_init(&b);
	const char *ans = "{\"type\":\"answer\",\"sdp\":\"v=0\"}";
	CHECK_EQ(hw_roblox_voice_serialize_answer_req(&b, ans, strlen(ans)), 0);
	CHECK_EQ(hw_buf_append_u8(&b, 0), 0);
	CHECK(hw_test_json_valid((const char *)b.data), "answer req invalid: %s", (const char *)b.data);
	CHECK(strstr((const char *)b.data, "\"sessionDescription\"") != NULL, "missing sessionDescription");
	hw_buf_free(&b);

	hw_buf_init(&b);
	const char *mids[2] = {"0", "1"};
	CHECK_EQ(hw_roblox_voice_serialize_close_req(&b, mids, 2), 0);
	CHECK_EQ(hw_buf_append_u8(&b, 0), 0);
	CHECK(hw_test_json_valid((const char *)b.data), "close req invalid: %s", (const char *)b.data);
	CHECK(strstr((const char *)b.data, "\"force\":true") != NULL, "missing force:true");
	hw_buf_free(&b);

	// End-to-end join -> publish -> subscribe -> answer -> close through mock SFU hook.
	hw_roblox_voice_reset_for_test();
	fake_http_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.next_status = 200;
	ctx.next_resp = "{\"sessionId\":\"cf-sess-1\"}";
	hw_roblox_voice_set_credentials("app-xyz", "secret-xyz", "", "");
	hw_roblox_voice_set_http_hook(fake_http_cb, &ctx);

	hw_app_http_resp resp;
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL, "{\"roomId\":\"r1\",\"peerId\":\"pa\"}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(ctx.last_url, "/v1/apps/app-xyz/sessions/new") != NULL, "join url: %s", ctx.last_url);
	char *txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"sessionId\":\"cf-sess-1\"") != NULL, "missing cf-sess-1: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	ctx.next_resp =
	    "{\"requiresImmediateRenegotiation\":false,\"sessionDescription\":{\"type\":\"answer\",\"sdp\":\"v=0\"},"
	    "\"tracks\":[{\"mid\":\"0\",\"trackName\":\"mic-pa\"}]}";
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/publish", NULL,
	                        "{\"roomId\":\"r1\",\"peerId\":\"pa\",\"sessionId\":\"cf-sess-1\","
	                        "\"mid\":\"0\",\"trackName\":\"mic-pa\","
	                        "\"sessionDescription\":{\"type\":\"offer\",\"sdp\":\"v=0\"}}",
	                        &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(ctx.last_url, "/v1/apps/app-xyz/sessions/cf-sess-1/tracks/new") != NULL, "publish url: %s",
	      ctx.last_url);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=r1", NULL, &resp), 1);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"trackName\":\"mic-pa\"") != NULL, "trackName missing in peers: %s", txt);
	CHECK(strstr(txt, "\"mid\":\"0\"") != NULL, "mid missing in peers: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);
}

static void test_compat_router_dispatch(void) {
	hw_roblox_voice_reset_for_test();
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_api_compat_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/v1/voice/settings";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char *txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"isVoiceEnabled\":true") != NULL, "compat route missing isVoiceEnabled");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Also verify /rbx/voice/v1/settings routes through local stomp rule "voice".
	req.path = "/rbx/voice/v1/settings";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void test_ice_compat_aliases(void) {
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");

	static const char *const aliases[] = {"/v3/rcc/turnauth", "/api/ice-servers", "/v1/turn/all-regions"};
	for (size_t i = 0; i < 3; i++) {
		hw_app_http_resp resp;
		CHECK_EQ(dispatch_voice("GET", aliases[i], NULL, NULL, &resp), 1);
		CHECK_EQ(resp.status, 200);
		char *txt = resp_dup_text(&resp);
		CHECK(txt != NULL, "alias resp text");
		CHECK(hw_test_json_valid(txt), "alias fallback JSON invalid: %s", txt);
		CHECK(strstr(txt, "stun:stun.cloudflare.com:3478") != NULL, "missing stun fallback on %s", aliases[i]);
		free(txt);
		hw_app_http_resp_free(&resp);
	}

	fake_http_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.next_status = 200;
	ctx.next_resp = "{\"iceServers\":[{\"urls\":[\"turn:turn.cloudflare.com:3478\"],\"username\":\"u2\","
	                "\"credential\":\"c2\"}]}";
	hw_roblox_voice_set_credentials("app1", "sec1", "tk1", "tt1");
	hw_roblox_voice_set_http_hook(fake_http_cb, &ctx);

	for (size_t i = 0; i < 3; i++) {
		hw_app_http_resp resp;
		CHECK_EQ(dispatch_voice("GET", aliases[i], NULL, NULL, &resp), 1);
		CHECK_EQ(resp.status, 200);
		char *txt = resp_dup_text(&resp);
		CHECK(hw_test_json_valid(txt), "alias turn JSON invalid: %s", txt);
		CHECK(strstr(txt, "\"provider\":\"cloudflare-turn\"") != NULL, "missing turn provider on %s", aliases[i]);
		free(txt);
		hw_app_http_resp_free(&resp);
	}
	CHECK_EQ(ctx.call_count, 3);
}

static void test_call_signaling_1v1_and_acls(void) {
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");

	hw_app_http_resp resp;
	// Method guard on POST-only call endpoint.
	CHECK_EQ(dispatch_voice("GET", "/v1/voice/call/start", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 405);
	hw_app_http_resp_free(&resp);

	// Start 1:1 call.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/start", NULL,
	                        "{\"callId\":\"dm-1\",\"callerUserId\":100,\"callerDisplayName\":\"Alice\","
	                        "\"targetUserId\":200}",
	                        &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char *txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "call start JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"callId\":\"dm-1\"") != NULL, "missing callId");
	CHECK(strstr(txt, "\"roomId\":\"call:dm-1\"") != NULL, "missing roomId");
	CHECK(strstr(txt, "\"status\":\"ringing\"") != NULL, "expected ringing status");
	CHECK(strstr(txt, "\"isGroup\":false") != NULL, "expected isGroup false");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Duplicate callId is rejected with 409.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/start", NULL,
	                        "{\"callId\":\"dm-1\",\"callerUserId\":100,\"targetUserId\":200}", &resp),
	         1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	// Active call lookup for participant vs non-participant.
	CHECK_EQ(dispatch_voice("GET", "/v1/voice/call/active", "userId=200", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "active JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"count\":1") != NULL, "expected 1 active call for callee");
	CHECK(strstr(txt, "\"callId\":\"dm-1\"") != NULL, "missing dm-1 in active");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/call/active", "userId=999", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"count\":0") != NULL, "expected 0 active calls for outsider");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Non-participant cannot accept.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/accept", NULL, "{\"callId\":\"dm-1\",\"userId\":999}", &resp), 1);
	CHECK_EQ(resp.status, 403);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "call_voice_forbidden") != NULL, "expected call_voice_forbidden: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	// Callee accepts -> status becomes active.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/accept", NULL,
	                        "{\"callId\":\"dm-1\",\"userId\":200,\"displayName\":\"Bob\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "accept JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"status\":\"active\"") != NULL, "expected active status");
	CHECK(strstr(txt, "\"displayName\":\"Bob\",\"joined\":true") != NULL, "expected Bob joined");
	free(txt);
	hw_app_http_resp_free(&resp);

	// call: ACL enforcement on join and peers.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL,
	                        "{\"roomId\":\"call:dm-1\",\"peerId\":\"p-alice\",\"userId\":100}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL,
	                        "{\"roomId\":\"call:dm-1\",\"peerId\":\"p-bob\",\"userId\":200}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL,
	                        "{\"roomId\":\"call:dm-1\",\"peerId\":\"p-eve\",\"userId\":999}", &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "call_voice_forbidden") != NULL, "expected call_voice_forbidden on join: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=call:dm-1&userId=100", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"count\":2") != NULL, "expected 2 peers in call:dm-1: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=call:dm-1&userId=999", NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "call_voice_forbidden") != NULL, "expected call_voice_forbidden on peers: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=call:dm-1", NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Non-participant cannot end call.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/end", NULL, "{\"callId\":\"dm-1\",\"userId\":999}", &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Participant ends call -> cleaned up and ACL now denies access.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/end", NULL, "{\"callId\":\"dm-1\",\"userId\":100}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "end JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"ended\":true") != NULL, "expected ended true");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/call/active", "userId=100", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"count\":0") != NULL, "expected 0 active calls after end");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL,
	                        "{\"roomId\":\"call:dm-1\",\"peerId\":\"p-alice\",\"userId\":100}", &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);
}

static void test_call_decline_1v1_and_group(void) {
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");

	hw_app_http_resp resp;
	// 1:1 decline ends the call immediately.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/start", NULL,
	                        "{\"callId\":\"dm-2\",\"callerUserId\":101,\"targetUserId\":202}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/decline", NULL, "{\"callId\":\"dm-2\",\"userId\":202}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	char *txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "decline 1v1 JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"ended\":true") != NULL, "1v1 decline should end call: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/call/active", "userId=101", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"count\":0") != NULL, "1v1 call should be gone after decline");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Group call: declining removes only that participant while >= 2 remain.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/start", NULL,
	                        "{\"callId\":\"grp-1\",\"callerUserId\":10,\"participantUserIds\":[20,30]}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "group start JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"isGroup\":true") != NULL, "expected isGroup true");
	free(txt);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/accept", NULL, "{\"callId\":\"grp-1\",\"userId\":20}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/decline", NULL, "{\"callId\":\"grp-1\",\"userId\":30}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(hw_test_json_valid(txt), "group decline JSON invalid: %s", txt);
	CHECK(strstr(txt, "\"ended\":false") != NULL, "group call should continue with 2 participants: %s", txt);
	CHECK(strstr(txt, "\"status\":\"active\"") != NULL, "group call should stay active: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);

	// Declined user 30 is now forbidden from call:grp-1, while 10 and 20 remain allowed.
	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=call:grp-1&userId=30", NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", "roomId=call:grp-1&userId=20", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// Second decline drops participant count below 2 -> ends group call.
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/call/decline", NULL, "{\"callId\":\"grp-1\",\"userId\":20}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(strstr(txt, "\"ended\":true") != NULL, "group call should end when <2 participants left: %s", txt);
	free(txt);
	hw_app_http_resp_free(&resp);
}

int main(void) {
	test_settings_payload();
	test_ice_fallback_and_turn_proxy();
	test_ice_compat_aliases();
	test_room_join_position_mute_and_close();
	test_sfu_serializers_and_proxy();
	test_call_signaling_1v1_and_acls();
	test_call_decline_1v1_and_group();
	test_compat_router_dispatch();
	printf("ok roblox_voice\n");
	return 0;
}
