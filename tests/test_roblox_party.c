/*
 * tests/test_roblox_party.c - Unit tests for Roblox Party / Squads & Party Voice backend.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"

#include "apps/roblox_party.h"
#include "apps/roblox_voice.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int dispatch_party(const char *method, const char *path, const char *query, const char *body,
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
	return hw_roblox_party_handle_http(path, &req, resp, 0);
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
	if (resp->body_len > 0) memcpy(s, resp->body, resp->body_len);
	s[resp->body_len] = '\0';
	return s;
}

static int extract_json_str(const char *json, const char *key, char *out, size_t cap) {
	char pat[128];
	snprintf(pat, sizeof(pat), "\"%s\":\"", key);
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p += strlen(pat);
	size_t o = 0;
	while (*p && *p != '"' && o + 1 < cap) {
		out[o++] = *p++;
	}
	out[o] = '\0';
	return (*p == '"') ? 1 : 0;
}

static void test_party_lifecycle_and_launch(void) {
	hw_roblox_party_reset_for_test();
	hw_app_http_resp resp;
	char *txt = NULL;

	// Create party without auth fails with 401.
	CHECK_EQ(dispatch_party("POST", "/roblox/party/create", NULL, "{\"name\":\"NoAuth\"}", &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// Create party as user 1001.
	CHECK_EQ(dispatch_party("POST", "/roblox/party/create", NULL,
	                        "{\"userId\":1001,\"displayName\":\"Alice\",\"name\":\"Weekend Squad\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL, "response body missing");
	CHECK(hw_test_json_valid(txt), "invalid json: %s", txt);
	char party_id[64] = {0};
	CHECK(extract_json_str(txt, "partyId", party_id, sizeof(party_id)), "missing partyId");
	CHECK(strstr(txt, "\"leaderUserId\":1001") != NULL, "missing leaderUserId");
	CHECK(strstr(txt, "\"name\":\"Weekend Squad\"") != NULL, "missing name");
	free(txt);
	hw_app_http_resp_free(&resp);

	// GET /roblox/party/me returns the same party.
	CHECK_EQ(dispatch_party("GET", "/roblox/party/me", "userId=1001", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, party_id) != NULL, "party/me missing partyId");
	free(txt);
	hw_app_http_resp_free(&resp);

	// GET /roblox/party/<id> requires auth and membership/invite.
	char get_path[128];
	snprintf(get_path, sizeof(get_path), "/roblox/party/%s", party_id);
	CHECK_EQ(dispatch_party("GET", get_path, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch_party("GET", get_path, "userId=9999", NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch_party("GET", get_path, "userId=1001", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// Invite user 1002.
	char path[128];
	snprintf(path, sizeof(path), "/roblox/party/%s/invite", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1001,\"targetUserId\":1002}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"invitedCount\":1") != NULL, "missing invitedCount");
	free(txt);
	hw_app_http_resp_free(&resp);

	// User 1002 joins.
	snprintf(path, sizeof(path), "/roblox/party/%s/join", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1002,\"displayName\":\"Bob\"}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"memberCount\":2") != NULL, "expected memberCount 2");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Non-leader cannot launch.
	snprintf(path, sizeof(path), "/roblox/party/%s/launch", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1002,\"placeId\":1818}", &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Leader launches into place 1818 room rcc-abc.
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1001,\"placeId\":1818,\"roomId\":\"rcc-abc\"}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL, "launch body missing");
	CHECK(strstr(txt, "\"placeId\":1818") != NULL, "missing placeId");
	CHECK(strstr(txt, "\"roomId\":\"rcc-abc\"") != NULL, "missing roomId");
	CHECK(strstr(txt, "\"launchUrl\":\"/games/1818?roomId=rcc-abc\"") != NULL, "missing launchUrl");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Presence reflects InGame (2) with shared roomId for both members.
	CHECK_EQ(dispatch_party("POST", "/v1/presence/users", NULL, "{\"userIds\":[1001,1002,9999]}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL, "presence body missing");
	CHECK(strstr(txt, "\"userPresenceType\":2") != NULL, "expected InGame presence");
	CHECK(strstr(txt, "\"gameId\":\"rcc-abc\"") != NULL, "missing gameId");
	CHECK(strstr(txt, party_id) != NULL, "missing partyId in presence");
	CHECK(strstr(txt, "\"userPresenceType\":0") != NULL, "expected offline presence for 9999");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Leader leaves -> leadership transfers to 1002.
	snprintf(path, sizeof(path), "/roblox/party/%s/leave", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1001}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL, "leave body missing");
	CHECK(strstr(txt, "\"dissolved\":false") != NULL, "expected not dissolved");
	CHECK(strstr(txt, "\"leaderUserId\":1002") != NULL, "expected leader transfer to 1002");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Last member leaves -> party dissolved.
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":1002}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"dissolved\":true") != NULL, "expected dissolved");
	free(txt);
	hw_app_http_resp_free(&resp);

	snprintf(path, sizeof(path), "/roblox/party/%s", party_id);
	CHECK_EQ(dispatch_party("GET", path, "userId=1002", NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);
}

static void test_party_voice_room_isolation(void) {
	hw_roblox_party_reset_for_test();
	hw_roblox_voice_reset_for_test();
	hw_roblox_voice_set_credentials("", "", "", "");
	hw_app_http_resp resp;
	char *txt = NULL;

	CHECK_EQ(dispatch_party("POST", "/roblox/party/create", NULL, "{\"userId\":2001,\"displayName\":\"Lead\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	txt = resp_dup_text(&resp);
	char party_id[64] = {0};
	CHECK(extract_json_str(txt, "partyId", party_id, sizeof(party_id)), "missing partyId");
	free(txt);
	hw_app_http_resp_free(&resp);

	char path[128];
	snprintf(path, sizeof(path), "/roblox/party/%s/voice/start", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":2001}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && hw_test_json_valid(txt), "invalid voice/start json: %s", txt ? txt : "(null)");
	char voice_room[80] = {0};
	CHECK(extract_json_str(txt, "voiceRoomId", voice_room, sizeof(voice_room)), "missing voiceRoomId");
	char expected_room[80];
	snprintf(expected_room, sizeof(expected_room), "party:%s", party_id);
	CHECK_STR(voice_room, expected_room);
	free(txt);
	hw_app_http_resp_free(&resp);

	// Non-member cannot join or list the party voice room.
	char bad_join[256];
	snprintf(bad_join, sizeof(bad_join), "{\"roomId\":\"%s\",\"peerId\":\"peer-9999\",\"userId\":9999}", voice_room);
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL, bad_join, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	char bad_peers_q[128];
	snprintf(bad_peers_q, sizeof(bad_peers_q), "roomId=%s&userId=9999", voice_room);
	CHECK_EQ(dispatch_voice("GET", "/v1/voice/peers", bad_peers_q, NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Verify roblox_voice preserves the colon in `party:<id>` instead of falling back to "default".
	char join_body[256];
	snprintf(join_body, sizeof(join_body), "{\"roomId\":\"%s\",\"peerId\":\"peer-2001\",\"userId\":2001}", voice_room);
	CHECK_EQ(dispatch_voice("POST", "/v1/voice/join", NULL, join_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	char actual_room[80] = {0};
	CHECK(extract_json_str(txt, "roomId", actual_room, sizeof(actual_room)), "missing roomId in voice join");
	CHECK_STR(actual_room, expected_room);
	free(txt);
	hw_app_http_resp_free(&resp);

	// Leave party voice.
	snprintf(path, sizeof(path), "/roblox/party/%s/voice/leave", party_id);
	CHECK_EQ(dispatch_party("POST", path, NULL, "{\"userId\":2001}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"voiceActive\":false") != NULL, "expected voiceActive false");
	free(txt);
	hw_app_http_resp_free(&resp);
}

static void test_squads_compat_routes(void) {
	hw_roblox_party_reset_for_test();
	hw_app_http_resp resp;
	char *txt = NULL;

	// Create-or-get parent channel creates a squad bound to ch-42.
	CHECK_EQ(dispatch_party("POST", "/squads/v1/create-or-get-parent-channel", NULL,
	                        "{\"userId\":3001,\"parentChannelId\":\"ch-42\",\"memberUserIds\":[3002]}", &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"created\":true") != NULL, "expected created:true");
	CHECK(strstr(txt, "\"parentChannelId\":\"ch-42\"") != NULL, "expected parentChannelId ch-42");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Second call returns existing squad (200, created:false).
	CHECK_EQ(dispatch_party("POST", "/squads/v1/create-or-get-parent-channel", NULL,
	                        "{\"userId\":3001,\"parentChannelId\":\"ch-42\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"created\":false") != NULL, "expected created:false");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Unauthorized access to squad by channelId must return 403.
	CHECK_EQ(dispatch_party("GET", "/squads/v1/get-squad-from-channel", "channelId=ch-42", NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_party("GET", "/squads/v1/get-squad-from-channel", "channelId=ch-42&userId=9999", NULL, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_party("POST", "/squads/v1/create-or-get-parent-channel", NULL,
	                        "{\"userId\":9999,\"parentChannelId\":\"ch-42\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Get squad from channel as member 3001.
	CHECK_EQ(dispatch_party("GET", "/squads/v1/get-squad-from-channel", "channelId=ch-42&userId=3001", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"parentChannelId\":\"ch-42\"") != NULL, "expected parentChannelId ch-42");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Uninvited user cannot join.
	CHECK_EQ(dispatch_party("POST", "/squads/v1/join-squad", NULL, "{\"userId\":9999,\"channelId\":\"ch-42\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Invite and join by channelId.
	CHECK_EQ(dispatch_party("POST", "/squads/v1/invite-to-squad", NULL,
	                        "{\"userId\":3001,\"channelId\":\"ch-42\",\"targetUserId\":3003}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch_party("POST", "/squads/v1/join-squad", NULL, "{\"userId\":3002,\"channelId\":\"ch-42\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"memberCount\":2") != NULL, "expected memberCount 2");
	free(txt);
	hw_app_http_resp_free(&resp);

	// Leave squad.
	CHECK_EQ(dispatch_party("POST", "/squads/v1/leave-squad", NULL, "{\"userId\":3002,\"channelId\":\"ch-42\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	txt = resp_dup_text(&resp);
	CHECK(txt != NULL && strstr(txt, "\"left\":true") != NULL, "expected left:true");
	free(txt);
	hw_app_http_resp_free(&resp);
}

int main(void) {
	RUN(test_party_lifecycle_and_launch);
	RUN(test_party_voice_room_isolation);
	RUN(test_squads_compat_routes);
	return 0;
}
