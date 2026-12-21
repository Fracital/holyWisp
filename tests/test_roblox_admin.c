/*
 * tests/test_roblox_admin.c - Unit & security tests for the Roblox CS / Moderation Admin Panel.
 */
#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include "apps/roblox_admin.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct mock_session_ctx {
	int authed;
	int is_admin;
	int64_t account_id;
	const char *username;
} mock_session_ctx;

static mock_session_ctx g_mock_sess;

static int mock_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                               char *err, size_t err_cap) {
	(void)req;
	(void)pg;
	(void)err;
	(void)err_cap;
	if (!g_mock_sess.authed) return 0;
	memset(out, 0, sizeof(*out));
	out->account_id = g_mock_sess.account_id;
	out->is_admin = g_mock_sess.is_admin;
	if (g_mock_sess.username) snprintf(out->username, sizeof(out->username), "%s", g_mock_sess.username);
	return 1;
}

typedef struct hook_log {
	int kicks;
	int64_t last_kicked_uid;
	int shutdowns;
	char last_room[64];
} hook_log;

static int test_kick_hook(const char *room_id, int64_t user_id, const char *reason, void *ud) {
	hook_log *hl = ud;
	(void)reason;
	hl->kicks++;
	hl->last_kicked_uid = user_id;
	snprintf(hl->last_room, sizeof(hl->last_room), "%s", room_id);
	return 0;
}

static int test_shutdown_hook(const char *room_id, const char *reason, void *ud) {
	hook_log *hl = ud;
	(void)reason;
	hl->shutdowns++;
	snprintf(hl->last_room, sizeof(hl->last_room), "%s", room_id);
	return 0;
}

static int64_t fixed_clock(void *ud) {
	(void)ud;
	return 1700000000LL;
}

static int dispatch_req(const hw_app_module *mod, void *st, const char *method, const char *path, const char *query,
                        const hw_app_header *hdrs, size_t hdr_count, const char *body, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	req.host = "roblox.fracit.al";
	req.client_ip = "203.0.113.99";
	req.headers = hdrs;
	req.header_count = hdr_count;
	req.body = (const uint8_t *)body;
	req.body_len = body ? strlen(body) : 0;
	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

static const char *resp_body_str(const hw_app_http_resp *resp) {
	static char buf[65536];
	size_t n = resp->body_len < sizeof(buf) - 1 ? resp->body_len : sizeof(buf) - 1;
	if (n > 0 && resp->body) memcpy(buf, resp->body, n);
	buf[n] = '\0';
	return buf;
}

static void test_const_time_eq(void) {
	CHECK(hw_roblox_admin_const_time_eq("secret-token", 12, "secret-token", 12) == 1, "equal tokens");
	CHECK(hw_roblox_admin_const_time_eq("secret-token", 12, "secret-tokeN", 12) == 0, "1-byte mismatch");
	CHECK(hw_roblox_admin_const_time_eq("secret", 6, "secret-token", 12) == 0, "length mismatch");
	CHECK(hw_roblox_admin_const_time_eq(NULL, 0, "abc", 3) == 0, "NULL rejected");
	printf("ok test_const_time_eq\n");
}

static void test_rbac_and_csrf(const hw_app_module *mod, void *st) {
	hw_app_http_resp resp;

	// 1. Public site-status allowed without auth.
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/site-status", NULL, NULL, 0, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 200, "public site-status 200");
	hw_app_http_resp_free(&resp);

	// 2. Unauthenticated -> 401.
	memset(&g_mock_sess, 0, sizeof(g_mock_sess));
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/overview", NULL, NULL, 0, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 401, "unauth -> 401");
	hw_app_http_resp_free(&resp);

	// 3. Invalid admin token -> 401.
	hw_app_header bad_tok[] = {{"X-Admin-Token", "wrong-token"}};
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/overview", NULL, bad_tok, 1, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 401, "bad token -> 401");
	hw_app_http_resp_free(&resp);

	// 4. Authenticated non-admin session -> 403.
	g_mock_sess = (mock_session_ctx){.authed = 1, .is_admin = 0, .account_id = 4096, .username = "BloxTester99"};
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/overview", NULL, NULL, 0, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 403, "non-admin -> 403");
	hw_app_http_resp_free(&resp);

	// 5. Admin session GET -> 200.
	g_mock_sess = (mock_session_ctx){.authed = 1, .is_admin = 1, .account_id = 1, .username = "ROBLOX"};
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/me", NULL, NULL, 0, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 200, "admin me -> 200");
	CHECK(strstr(resp_body_str(&resp), "\"actor\":\"ROBLOX\"") != NULL, "actor matches");
	hw_app_http_resp_free(&resp);

	// 6. Session mutation without Origin or X-Requested-With -> 403 CSRF.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/site/banner", NULL, NULL, 0,
	                   "{\"text\":\"hi\",\"level\":\"info\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 403, "missing CSRF header -> 403");
	hw_app_http_resp_free(&resp);

	// 7. Cross-origin mutation -> 403 CSRF.
	hw_app_header evil_origin[] = {{"Origin", "https://evil.example"}};
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/site/banner", NULL, evil_origin, 1,
	                   "{\"text\":\"hi\",\"level\":\"info\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 403, "evil origin -> 403");
	hw_app_http_resp_free(&resp);

	// 8. Sec-Fetch-Site: cross-site -> 403 CSRF.
	hw_app_header cross_site[] = {{"Sec-Fetch-Site", "cross-site"}, {"X-Admin-Token", "unit-test-secret"}};
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/site/banner", NULL, cross_site, 2,
	                   "{\"text\":\"hi\",\"level\":\"info\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 403, "cross-site fetch -> 403");
	hw_app_http_resp_free(&resp);

	// 9. Same-origin admin session mutation -> 200.
	hw_app_header good_origin[] = {{"Origin", "https://roblox.fracit.al"}};
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/site/banner", NULL, good_origin, 1,
	                   "{\"text\":\"Scheduled maintenance\",\"level\":\"warning\",\"reason\":\"planned\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200, "same-origin banner -> 200");
	CHECK(strstr(resp_body_str(&resp), "Scheduled maintenance") != NULL, "banner saved");
	hw_app_http_resp_free(&resp);

	printf("ok test_rbac_and_csrf\n");
}

static void test_user_moderation_flow(const hw_app_module *mod, void *st) {
	hw_app_http_resp resp;
	hw_app_header tok[] = {{"X-Admin-Token", "unit-test-secret"}, {"X-Admin-Actor", "mod-alice"}};

	// Search by username.
	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/users", "q=bloxtester", tok, 2, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "BloxTester99") != NULL, "found BloxTester99");
	hw_app_http_resp_free(&resp);

	// Warn.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/users/4096/moderate", NULL, tok, 2,
	                   "{\"action\":\"warn\",\"reason\":\"Spamming links\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"warned\"") != NULL, "warned");
	hw_app_http_resp_free(&resp);

	// 7d Ban.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/users/4096/moderate", NULL, tok, 2,
	                   "{\"action\":\"ban_7d\",\"reason\":\"Repeated harassment\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"banned\"") != NULL, "7d banned");
	CHECK(strstr(resp_body_str(&resp), "\"banExpiresAt\":1700604800") != NULL, "expiry = now + 7d");
	hw_app_http_resp_free(&resp);

	// Poison / Terminate.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/users/4096/moderate", NULL, tok, 2,
	                   "{\"action\":\"poison\",\"reason\":\"Payment fraud / alt evasion\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"terminated\"") != NULL, "terminated");
	CHECK(strstr(resp_body_str(&resp), "\"poisoned\":true") != NULL, "poisoned true");
	hw_app_http_resp_free(&resp);

	// Mod note.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/users/4096/moderate", NULL, tok, 2,
	                   "{\"action\":\"mod_note\",\"note\":\"Confirmed linked alt account\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "Confirmed linked alt account") != NULL, "note added");
	hw_app_http_resp_free(&resp);

	// Unban.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/users/4096/moderate", NULL, tok, 2,
	                   "{\"action\":\"unban\",\"reason\":\"Appeal accepted\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"active\"") != NULL, "unbanned");
	CHECK(strstr(resp_body_str(&resp), "\"poisoned\":false") != NULL, "poison cleared");
	hw_app_http_resp_free(&resp);

	printf("ok test_user_moderation_flow\n");
}

static void test_assets_rooms_economy_flags_audit(const hw_app_module *mod, void *st, hook_log *hl,
                                                  const char *audit_path) {
	hw_app_http_resp resp;
	hw_app_header tok[] = {{"X-Admin-Token", "unit-test-secret"}, {"X-Admin-Actor", "cs-bob"}};

	// Asset reject requires note.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/assets/900102/review", NULL, tok, 2,
	                   "{\"decision\":\"reject\",\"note\":\"\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 400, "reject without note -> 400");
	hw_app_http_resp_free(&resp);

	// Asset approve & reject.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/assets/900101/review", NULL, tok, 2,
	                   "{\"decision\":\"approve\",\"note\":\"Looks good\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"approved\"") != NULL, "approved");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/assets/900102/review", NULL, tok, 2,
	                   "{\"decision\":\"reject\",\"note\":\"Copyrighted mesh\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"status\":\"rejected\"") != NULL, "rejected");
	hw_app_http_resp_free(&resp);

	// Room kick & shutdown invoke hooks.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/rooms/rcc-us-east-01/kick", NULL, tok, 2,
	                   "{\"userId\":4096,\"reason\":\"Exploit speedhack\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && hl->kicks == 1 && hl->last_kicked_uid == 4096, "kick hook called");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/rooms/rcc-eu-west-02/shutdown", NULL, tok, 2,
	                   "{\"reason\":\"Emergency patch\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && hl->shutdowns == 1 && strcmp(hl->last_room, "rcc-eu-west-02") == 0,
	      "shutdown hook called");
	hw_app_http_resp_free(&resp);

	// Economy bounds & mandatory reason.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/economy/adjust", NULL, tok, 2,
	                   "{\"userId\":4096,\"delta\":500,\"reason\":\"\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 400, "missing reason -> 400");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/economy/adjust", NULL, tok, 2,
	                   "{\"userId\":4096,\"delta\":99999999,\"reason\":\"overflow test\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 400, "out of bounds -> 400");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/economy/adjust", NULL, tok, 2,
	                   "{\"userId\":4096,\"delta\":250.5,\"reason\":\"float test\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 400, "non-integer delta -> 400");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/economy/adjust", NULL, tok, 2,
	                   "{\"userId\":4096,\"delta\":500,\"reason\":\"CS ticket #4412 refund\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"balanceAfter\":1750") != NULL, "grant applied");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/economy/adjust", NULL, tok, 2,
	                   "{\"userId\":4096,\"delta\":-250,\"reason\":\"Rollback duped sale\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"balanceAfter\":1500") != NULL, "rollback applied");
	hw_app_http_resp_free(&resp);

	// Kill-switch flags.
	CHECK(dispatch_req(mod, st, "POST", "/roblox/admin/site/flags", NULL, tok, 2,
	                   "{\"uploads_enabled\":false,\"market_enabled\":false,\"reason\":\"incident 19\"}", &resp) == 1,
	      "handled");
	CHECK(resp.status == 200 && strstr(resp_body_str(&resp), "\"uploads_enabled\":false") != NULL, "flag toggled");
	hw_app_http_resp_free(&resp);

	// Immutable audit log rejects DELETE/PUT/PATCH.
	CHECK(dispatch_req(mod, st, "DELETE", "/roblox/admin/audit", NULL, tok, 2, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 405, "audit DELETE -> 405");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "PATCH", "/roblox/admin/audit/1", NULL, tok, 2, "{}", &resp) == 1, "handled");
	CHECK(resp.status == 405, "audit PATCH -> 405");
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_req(mod, st, "GET", "/roblox/admin/audit", "limit=20", tok, 2, NULL, &resp) == 1, "handled");
	CHECK(resp.status == 200, "audit GET -> 200");
	CHECK(strstr(resp_body_str(&resp), "\"immutable\":true") != NULL, "immutable flag");
	CHECK(strstr(resp_body_str(&resp), "economy.rollback") != NULL, "rollback logged");
	CHECK(strstr(resp_body_str(&resp), "room.shutdown") != NULL, "shutdown logged");
	CHECK(strstr(resp_body_str(&resp), "user.poison") != NULL, "poison logged");
	hw_app_http_resp_free(&resp);

	// JSONL audit file exists and contains appended records.
	FILE *f = fopen(audit_path, "r");
	CHECK(f != NULL, "audit jsonl opened");
	char line[1024];
	int lines = 0;
	while (fgets(line, sizeof(line), f)) {
		lines++;
	}
	fclose(f);
	CHECK(lines >= 10, "audit jsonl appended");

	printf("ok test_assets_rooms_economy_flags_audit\n");
}

int main(void) {
	const hw_app_module *mod = hw_app_roblox_admin_v1();
	CHECK(mod != NULL, "module exists");

	char audit_path[] = "/tmp/hw_roblox_admin_audit_XXXXXX";
	int fd = mkstemp(audit_path);
	CHECK(fd >= 0, "mkstemp audit path");
	close(fd);

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = fixed_clock;

	char err[128] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init succeeded");

	hw_roblox_admin_set_session_lookup(mock_session_lookup);
	hw_roblox_admin_set_token(st, "unit-test-secret");
	hw_roblox_admin_set_audit_path(st, audit_path);

	hook_log hl;
	memset(&hl, 0, sizeof(hl));
	hw_roblox_admin_set_room_hooks(st, test_kick_hook, test_shutdown_hook, &hl);

	test_const_time_eq();
	test_rbac_and_csrf(mod, st);
	test_user_moderation_flow(mod, st);
	test_assets_rooms_economy_flags_audit(mod, st, &hl, audit_path);

	mod->destroy(st);
	unlink(audit_path);
	printf("all roblox_admin tests passed\n");
	return 0;
}
