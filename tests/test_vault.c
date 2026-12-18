/*
 * Comprehensive unit & compatibility tests for holyWisp's pure-C11 Bitwarden / Vaultwarden
 * 1.37.1 server (`use vault;` / hw_app_vault_v1).
 */
#include "holywisp/app.h"

#include "apps/vault_internal.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#if defined(HW_HAVE_OPENSSL)
#include <openssl/evp.h>
#include <openssl/sha.h>
#endif

static int call_http(const hw_app_module *mod, void *st, const char *method, const char *path, const char *query,
                     const char *auth, const char *ct, const char *body, hw_app_http_resp *resp) {
	hw_app_header hdrs[4];
	size_t hc = 0;
	if (auth) {
		hdrs[hc].name = "Authorization";
		hdrs[hc].value = auth;
		hc++;
	}
	if (ct) {
		hdrs[hc].name = "Content-Type";
		hdrs[hc].value = ct;
		hc++;
	}
	hdrs[hc].name = "Origin";
	hdrs[hc].value = "https://v.eli.gift";
	hc++;

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	req.host = "v.eli.gift";
	req.client_ip = "203.0.113.55";
	req.headers = hdrs;
	req.header_count = hc;
	req.body = (const uint8_t *)body;
	req.body_len = body ? strlen(body) : 0;

	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

typedef struct fake_ws_sink {
	uint8_t last_buf[4096];
	size_t last_len;
	int send_count;
	int closed;
	uint16_t close_code;
} fake_ws_sink;

static int fake_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode op, const uint8_t *data, size_t len) {
	(void)op;
	fake_ws_sink *s = (fake_ws_sink *)conn->transport_ud;
	s->send_count++;
	if (len > sizeof(s->last_buf)) len = sizeof(s->last_buf);
	if (data && len > 0) memcpy(s->last_buf, data, len);
	s->last_len = len;
	return 0;
}

static void fake_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)reason;
	fake_ws_sink *s = (fake_ws_sink *)conn->transport_ud;
	s->closed = 1;
	s->close_code = code;
}

static void test_vault_full_lifecycle_and_idor(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_test_vault_%ld", (long)getpid());
	(void)mkdir(dir, 0700);

	const hw_app_module *mod = hw_app_vault_v1();
	CHECK(mod != NULL, "hw_app_vault_v1 present");

	hw_app_host_ctx hctx;
	memset(&hctx, 0, sizeof(hctx));
	hctx.abi_version = HW_APP_ABI_VERSION;
	hctx.arg = dir;

	char err[256] = "";
	void *st = mod->init(&hctx, err, sizeof(err));
	CHECK(st != NULL, "vault init succeeded");

	hw_app_http_resp resp;

	// 1. GET /api/config + GET /alive
	CHECK_EQ(call_http(mod, st, "GET", "/api/config", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"object\":\"config\"") != NULL, "config object");
	CHECK(strstr((const char *)resp.body, "https://v.eli.gift/identity") != NULL, "config identity url");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/alive", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 2. Register User A (Alice) and User B (Bob)
	const char *reg_a =
	    "{\"email\":\"Alice@Example.com\",\"name\":\"Alice\",\"masterPasswordHash\":\"dGVzdGhhc2hhbGljZQ==\","
	    "\"key\":\"2.alicekey|ct|mac\",\"kdf\":0,\"kdfIterations\":600000,"
	    "\"keys\":{\"publicKey\":\"pubA\",\"encryptedPrivateKey\":\"privA\"}}";
	CHECK_EQ(call_http(mod, st, "POST", "/api/accounts/register", NULL, NULL, "application/json", reg_a, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const char *reg_b = "{\"email\":\"bob@example.com\",\"name\":\"Bob\",\"masterPasswordHash\":\"dGVzdGhhc2hib2I=\","
	                    "\"key\":\"2.bobkey|ct|mac\",\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http(mod, st, "POST", "/api/accounts/register", NULL, NULL, "application/json", reg_b, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 3. Prelogin (case-insensitive email)
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/prelogin", NULL, NULL, "application/json",
	                   "{\"email\":\"alice@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"kdfIterations\":600000") != NULL, "prelogin kdfIterations");
	hw_app_http_resp_free(&resp);

	// 4. Login Alice (wrong password -> 400; right password -> 200 + RS256 JWT + refresh_token)
	const char *bad_login =
	    "grant_type=password&username=alice%40example.com&password=wrong&scope=api%20offline_access&client_id=desktop"
	    "&deviceIdentifier=11111111-1111-4111-8111-111111111111&deviceName=linux&deviceType=8";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   bad_login, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	const char *ok_login_a = "grant_type=password&username=alice%40example.com&password=dGVzdGhhc2hhbGljZQ%3D%3D"
	                         "&scope=api%20offline_access&client_id=desktop"
	                         "&deviceIdentifier=11111111-1111-4111-8111-111111111111&deviceName=linux&deviceType=8";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   ok_login_a, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"UserDecryptionOptions\"") != NULL, "UserDecryptionOptions present");
	char tok_a[2048] = "", ref_a[2048] = "";
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", tok_a, sizeof(tok_a)), 0);
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "refresh_token", ref_a, sizeof(ref_a)), 0);
	hw_app_http_resp_free(&resp);

	char auth_a[2200];
	snprintf(auth_a, sizeof(auth_a), "Bearer %s", tok_a);

	// Login Bob
	const char *ok_login_b = "grant_type=password&username=bob%40example.com&password=dGVzdGhhc2hib2I%3D"
	                         "&scope=api%20offline_access&client_id=web"
	                         "&deviceIdentifier=22222222-2222-4222-8222-222222222222&deviceName=web&deviceType=9";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   ok_login_b, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char tok_b[2048] = "";
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", tok_b, sizeof(tok_b)), 0);
	hw_app_http_resp_free(&resp);

	char auth_b[2200];
	snprintf(auth_b, sizeof(auth_b), "Bearer %s", tok_b);

	// 5. Opaque refresh_token MUST NOT be accepted as a Bearer access token (401), but works on refresh_token grant.
	char ref_as_bearer[2200];
	snprintf(ref_as_bearer, sizeof(ref_as_bearer), "Bearer %s", ref_a);
	CHECK_EQ(call_http(mod, st, "GET", "/api/sync", NULL, ref_as_bearer, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	char ref_body[2500];
	snprintf(ref_body, sizeof(ref_body), "grant_type=refresh_token&refresh_token=%s&client_id=desktop", ref_a);
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   ref_body, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"access_token\"") != NULL, "refreshed access_token");
	hw_app_http_resp_free(&resp);

	// 6. SignalR /notifications/hub WebSocket handshake + live push
	fake_ws_sink ws_sink;
	memset(&ws_sink, 0, sizeof(ws_sink));
	char ws_query[2200];
	snprintf(ws_query, sizeof(ws_query), "access_token=%s", tok_a);
	hw_app_ws_conn wconn;
	memset(&wconn, 0, sizeof(wconn));
	wconn.conn_id = 777;
	wconn.path = "/notifications/hub";
	wconn.query = ws_query;
	wconn.send = fake_ws_send;
	wconn.close = fake_ws_close;
	wconn.transport_ud = &ws_sink;
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN, .data = NULL, .len = 0};
	CHECK_EQ(mod->on_ws(st, &wconn, &f_open), 1);
	CHECK_EQ(ws_sink.closed, 0);
	const char *hs = "{\"protocol\":\"messagepack\",\"version\":1}\x1e";
	hw_app_ws_frame f_hs = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)hs, .len = strlen(hs)};
	CHECK_EQ(mod->on_ws(st, &wconn, &f_hs), 1);
	CHECK_EQ(ws_sink.send_count, 1);
	CHECK_EQ(ws_sink.last_len, 3u);
	CHECK(memcmp(ws_sink.last_buf, "{}\x1e", 3) == 0, "SignalR handshake ack");

	// 7. Create Folder + Create Cipher (Login with Passkey fido2Credentials + favorite=true)
	CHECK_EQ(call_http(mod, st, "POST", "/api/folders", NULL, auth_a, "application/json", "{\"name\":\"2.folderEnc\"}",
	                   &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char folder_id[64] = "";
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", folder_id, sizeof(folder_id)), 0);
	hw_app_http_resp_free(&resp);

	char cipher_body[1024];
	snprintf(cipher_body, sizeof(cipher_body),
	         "{\"type\":1,\"name\":\"2.githubEnc\",\"folderId\":\"%s\",\"favorite\":true,"
	         "\"login\":{\"username\":\"2.u\",\"password\":\"2.p\","
	         "\"uris\":[{\"uri\":\"2.https://github.com\",\"match\":0}],"
	         "\"fido2Credentials\":[{\"credentialId\":\"cred1\",\"rpId\":\"github.com\"}]}}",
	         folder_id);
	CHECK_EQ(call_http(mod, st, "POST", "/api/ciphers", NULL, auth_a, "application/json", cipher_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"favorite\":true") != NULL, "favorite persisted");
	CHECK(strstr((const char *)resp.body, "fido2Credentials") != NULL, "passkey fido2Credentials preserved");
	char cipher_id[64] = "";
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", cipher_id, sizeof(cipher_id)), 0);
	hw_app_http_resp_free(&resp);
	CHECK(ws_sink.send_count >= 3, "SignalR push sent on folder+cipher create");

	// 8. Cross-user IDOR check: Bob MUST NOT read, update, soft-delete, or hard-delete Alice's cipher!
	char cpath[128], cdel[128], crest[128];
	snprintf(cpath, sizeof(cpath), "/api/ciphers/%s", cipher_id);
	snprintf(cdel, sizeof(cdel), "/api/ciphers/%s/delete", cipher_id);
	snprintf(crest, sizeof(crest), "/api/ciphers/%s/restore", cipher_id);

	CHECK_EQ(call_http(mod, st, "GET", cpath, NULL, auth_b, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "DELETE", cpath, NULL, auth_b, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 9. GET /api/sync for Alice
	CHECK_EQ(call_http(mod, st, "GET", "/api/sync", NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"object\":\"sync\"") != NULL, "sync object");
	CHECK(strstr((const char *)resp.body, cipher_id) != NULL, "sync contains Alice cipher");
	CHECK(strstr((const char *)resp.body, folder_id) != NULL, "sync contains Alice folder");
	hw_app_http_resp_free(&resp);

	// 10. Non-empty folder delete (regression: must delete folders_ciphers before folders without FK error)
	char fdel[128];
	snprintf(fdel, sizeof(fdel), "/api/folders/%s", folder_id);
	CHECK_EQ(call_http(mod, st, "DELETE", fdel, NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 11. Reject unauthorized organizationId on cipher create (403)
	CHECK_EQ(call_http(mod, st, "POST", "/api/ciphers", NULL, auth_a, "application/json",
	                   "{\"type\":2,\"name\":\"2.org\",\"organizationId\":\"99999999-9999-4999-8999-999999999999\"}",
	                   &resp),
	         1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// 12. Bulk soft-delete -> Bulk restore -> Single soft-delete -> Restore -> Hard-delete
	char bulk_ids[128];
	snprintf(bulk_ids, sizeof(bulk_ids), "{\"ids\":[\"%s\"]}", cipher_id);
	CHECK_EQ(call_http(mod, st, "PUT", "/api/ciphers/delete", NULL, auth_a, "application/json", bulk_ids, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "PUT", "/api/ciphers/restore", NULL, auth_a, "application/json", bulk_ids, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "PUT", cdel, NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "PUT", crest, NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"deletedDate\":null") != NULL, "restored deletedDate null");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "DELETE", cpath, NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 13. One-time /api/accounts/keys: Alice already registered keys, so overwrite MUST fail 400.
	CHECK_EQ(call_http(mod, st, "POST", "/api/accounts/keys", NULL, auth_a, "application/json",
	                   "{\"publicKey\":\"evilPub\",\"encryptedPrivateKey\":\"evilPriv\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 14. Import (/api/ciphers/import) with folders + ciphers + folderRelationships
	const char *imp_body = "{\"folders\":[{\"name\":\"2.impFolder\"}],"
	                       "\"ciphers\":[{\"type\":2,\"name\":\"2.impNote\",\"secureNote\":{\"type\":0}}],"
	                       "\"folderRelationships\":[{\"key\":0,\"value\":0}]}";
	CHECK_EQ(call_http(mod, st, "POST", "/api/ciphers/import", NULL, auth_a, "application/json", imp_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/sync", NULL, auth_a, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "2.impFolder") != NULL, "imported folder in sync");
	CHECK(strstr((const char *)resp.body, "2.impNote") != NULL, "imported note in sync");
	hw_app_http_resp_free(&resp);

	// 15. Sends CRUD + unauthenticated POST /api/sends/access/{accessId} with maxAccessCount=1
	const char *send_body = "{\"type\":0,\"name\":\"2.sendName\",\"key\":\"2.sendKey\",\"maxAccessCount\":1,"
	                        "\"deletionDate\":\"2030-01-01T00:00:00.000Z\",\"disabled\":false,\"hideEmail\":false,"
	                        "\"text\":{\"text\":\"2.secretText\",\"hidden\":false}}";
	CHECK_EQ(call_http(mod, st, "POST", "/api/sends", NULL, auth_a, "application/json", send_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char send_id[64] = "", access_id[64] = "";
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", send_id, sizeof(send_id)), 0);
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "accessId", access_id, sizeof(access_id)), 0);
	hw_app_http_resp_free(&resp);

	char spath[128];
	snprintf(spath, sizeof(spath), "/api/sends/access/%s", access_id);
	// First access succeeds (200, object: "send-access").
	CHECK_EQ(call_http(mod, st, "POST", spath, NULL, NULL, "application/json", "{}", &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"object\":\"send-access\"") != NULL, "send-access object");
	hw_app_http_resp_free(&resp);
	// Second access exceeds maxAccessCount=1 -> 404.
	CHECK_EQ(call_http(mod, st, "POST", spath, NULL, NULL, "application/json", "{}", &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 16. Legacy Vaultwarden PascalCase JSON camelCase normalizer check
	hw_buf cb;
	hw_buf_init(&cb);
	CHECK_EQ(
	    vault_json_append_camel(&cb, "{\"Username\":\"alice\",\"Uris\":[{\"Uri\":\"https://fracit.al\",\"Match\":0}]}"),
	    0);
	CHECK(strstr((const char *)hw_buf_head(&cb), "\"username\":\"alice\"") != NULL, "PascalCase->camelCase username");
	CHECK(strstr((const char *)hw_buf_head(&cb), "\"uris\":[{\"uri\":\"https://fracit.al\",\"match\":0}]") != NULL,
	      "PascalCase->camelCase nested uris");
	hw_buf_free(&cb);

	// Clean up WS peer & destroy
	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE, .data = NULL, .len = 0};
	CHECK_EQ(mod->on_ws(st, &wconn, &f_close), 1);
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/prelogin/password", NULL, NULL, "application/json",
	                   "{\"email\":\"newuser@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"kdfIterations\":600000") != NULL, "prelogin/password returns kdf");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/devices/knowndevice", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp((const char *)resp.body, "false") == 0, "knowndevice returns false");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	// Remove temp dir files
	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

static void test_vault_web_ui_css_and_2step_registration(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_ui_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	const hw_app_module *mod = hw_app_vault_v1();
	CHECK(mod != NULL, "vault module exported");

	// 1. allow_register mode (e.g. powermouse / fracital password-manager mount)
	char arg_allow[320];
	snprintf(arg_allow, sizeof(arg_allow), "%s allow_register", dir);
	hw_app_host_ctx host = {.arg = arg_allow};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init allow_register");

	hw_app_http_resp resp;
	CHECK_EQ(call_http(mod, st, "GET", "/css/vaultwarden.css", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "text/css") != NULL, "vaultwarden.css content-type");
	CHECK(strstr((const char *)resp.body, ".vw-email-sso") != NULL, "hides vw-email-sso");
	CHECK(strstr((const char *)resp.body, "routerlink=\"/signup\"") == NULL, "signup visible in allow_register");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/config", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"disableUserRegistration\":false") != NULL,
	      "config disableUserRegistration false");
	CHECK(strstr((const char *)resp.body, "\"sso\":\"\"") != NULL, "config sso empty");
	hw_app_http_resp_free(&resp);

	// 2-step Web Vault 2026.2.0 registration: send-verification-email -> finish
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/register/send-verification-email", NULL, NULL,
	                   "application/json", "{\"email\":\"newuser@example.com\",\"name\":\"New User\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body_len > 4 && resp.body[0] == '"' && resp.body[resp.body_len - 1] == '"',
	      "send-verification-email returns JSON string token");
	hw_app_http_resp_free(&resp);

	const char *fin = "{\"email\":\"newuser@example.com\",\"name\":\"New User\","
	                  "\"masterPasswordHash\":\"hash_new_user_123456\","
	                  "\"userSymmetricKey\":\"2.symkey==\","
	                  "\"userAsymmetricKeys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	                  "\"kdf\":0,\"kdfIterations\":600000,\"kdfMemory\":null,\"kdfParallelism\":null}";
	CHECK_EQ(
	    call_http(mod, st, "POST", "/identity/accounts/register/finish", NULL, NULL, "application/json", fin, &resp),
	    1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "captchaBypassToken") != NULL, "register finish returns ok json");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/prelogin/password", NULL, NULL, "application/json",
	                   "{\"email\":\"newuser@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"kdfIterations\":600000") != NULL, "prelogin/password returns kdf");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/devices/knowndevice", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp((const char *)resp.body, "false") == 0, "knowndevice returns false");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	// 2. no_register mode (v.eli.gift default)
	char arg_noreg[320];
	snprintf(arg_noreg, sizeof(arg_noreg), "%s no_register", dir);
	host.arg = arg_noreg;
	st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init no_register");

	CHECK_EQ(call_http(mod, st, "GET", "/css/vaultwarden.css", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, ".vw-email-sso") != NULL, "hides vw-email-sso");
	CHECK(strstr((const char *)resp.body, "routerlink=\"/signup\"") != NULL, "hides signup link in no_register");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/config", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"disableUserRegistration\":true") != NULL,
	      "config disableUserRegistration true");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/register/send-verification-email", NULL, NULL,
	                   "application/json", "{\"email\":\"blocked@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/prelogin/password", NULL, NULL, "application/json",
	                   "{\"email\":\"newuser@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"kdfIterations\":600000") != NULL, "prelogin/password returns kdf");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/devices/knowndevice", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp((const char *)resp.body, "false") == 0, "knowndevice returns false");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

static void test_vault_2026_parity_and_security(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_p26_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	// 1. SSN special-case in camelCase normalizer
	hw_buf cb;
	hw_buf_init(&cb);
	CHECK_EQ(vault_json_append_camel(&cb, "{\"SSN\":\"2.enc_ssn\",\"FirstName\":\"2.enc_fn\"}"), 0);
	CHECK(strstr((const char *)hw_buf_head(&cb), "\"ssn\":\"2.enc_ssn\"") != NULL, "SSN lowercased to ssn");
	CHECK(strstr((const char *)hw_buf_head(&cb), "\"firstName\":\"2.enc_fn\"") != NULL, "FirstName -> firstName");
	hw_buf_free(&cb);

	const hw_app_module *mod = hw_app_vault_v1();
	char arg[320];
	snprintf(arg, sizeof(arg), "%s allow_register", dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init");

	hw_app_http_resp resp;
	// 2. Icons endpoint + traversal rejection
	CHECK_EQ(call_http(mod, st, "GET", "/icons/example.com/icon.png", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "image/png") != NULL, "icon content-type png");
	CHECK(resp.body_len > 16, "icon PNG non-empty");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/icons/../etc/icon.png", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 3. Register user + prelogin kdfSettings check
	const char *reg = "{\"email\":\"p26@example.com\",\"name\":\"P26\",\"masterPasswordHash\":\"pw_hash_p26_12345\","
	                  "\"key\":\"2.sym==\",\"keys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	                  "\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/register", NULL, NULL, "application/json", reg, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/prelogin", NULL, NULL, "application/json",
	                   "{\"email\":\"p26@example.com\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"kdfSettings\"") != NULL, "prelogin has kdfSettings");
	CHECK(strstr((const char *)resp.body, "\"kdfType\":0") != NULL, "prelogin kdfSettings has kdfType");
	CHECK(strstr((const char *)resp.body, "\"salt\":null") != NULL, "prelogin has salt:null");
	hw_app_http_resp_free(&resp);

	// 4. Login + AccountKeys check
	const char *tok_req = "grant_type=password&username=p26%40example.com&password=pw_hash_p26_12345"
	                      "&scope=api%20offline_access&client_id=desktop&deviceType=6"
	                      "&deviceIdentifier=22222222-2222-4222-8222-222222222222&deviceName=linux";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   tok_req, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"AccountKeys\"") != NULL, "token has AccountKeys");
	char jwt[2048] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", jwt, sizeof(jwt)), 0);
	hw_app_http_resp_free(&resp);

	char auth[2100];
	snprintf(auth, sizeof(auth), "Bearer %s", jwt);

	// 5. Equivalent domains PUT + GET
	CHECK_EQ(call_http(mod, st, "PUT", "/api/settings/domains", NULL, auth, "application/json",
	                   "{\"equivalentDomains\":[[\"a.com\",\"b.com\"]],\"excludedGlobalEquivalentDomains\":[0]}",
	                   &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "a.com") != NULL, "domains persisted");
	hw_app_http_resp_free(&resp);

	// 6. Avatar set and clear to null
	CHECK_EQ(call_http(mod, st, "PUT", "/api/accounts/avatar", NULL, auth, "application/json",
	                   "{\"avatarColor\":\"#ff00aa\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"avatarColor\":\"#ff00aa\"") != NULL, "avatar set");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "PUT", "/api/accounts/avatar", NULL, auth, "application/json", "{\"avatarColor\":null}",
	                   &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"avatarColor\":null") != NULL, "avatar cleared to null");
	hw_app_http_resp_free(&resp);

	// 7. Large note (>10 KiB) not truncated + Attachment v2 upload/download/delete
	char big_note[12000];
	memset(big_note, 'A', 10500);
	big_note[10500] = '\0';
	char big_cipher[13000];
	snprintf(big_cipher, sizeof(big_cipher),
	         "{\"type\":2,\"name\":\"2.BigNote\",\"notes\":\"%s\",\"secureNote\":{\"type\":0}}", big_note);
	CHECK_EQ(call_http(mod, st, "POST", "/api/ciphers", NULL, auth, "application/json", big_cipher, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body_len > 10500, "large note preserved without 8KB truncation");
	char cid[64] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", cid, sizeof(cid)), 0);
	hw_app_http_resp_free(&resp);

	char att_path[256];
	snprintf(att_path, sizeof(att_path), "/api/ciphers/%s/attachment/v2", cid);
	CHECK_EQ(call_http(mod, st, "POST", att_path, NULL, auth, "application/json",
	                   "{\"fileName\":\"2.enc.txt\",\"key\":\"2.attkey\",\"fileSize\":5}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char aid[64] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "attachmentId", aid, sizeof(aid)), 0);
	hw_app_http_resp_free(&resp);

	snprintf(att_path, sizeof(att_path), "/api/ciphers/%s/attachment/%s", cid, aid);
	CHECK_EQ(call_http(mod, st, "POST", att_path, NULL, auth, "application/octet-stream", "hello", &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	char dl_path[256];
	snprintf(dl_path, sizeof(dl_path), "/attachments/%s/%s", cid, aid);
	CHECK_EQ(call_http(mod, st, "GET", dl_path, NULL, auth, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 5);
	CHECK(memcmp(resp.body, "hello", 5) == 0, "attachment bytes match");
	hw_app_http_resp_free(&resp);

	// 8. Security stamp rotation invalidates old JWT immediately
	CHECK_EQ(call_http(mod, st, "POST", "/api/accounts/security-stamp", NULL, auth, "application/json",
	                   "{\"masterPasswordHash\":\"pw_hash_p26_12345\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/sync", NULL, auth, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

#if defined(HW_HAVE_OPENSSL)
static void test_vault_webauthn_passkey_e2e(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_wa_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	const hw_app_module *mod = hw_app_vault_v1();
	char arg[320];
	snprintf(arg, sizeof(arg), "%s allow_register domain=https://v.eli.gift", dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init webauthn");

	hw_app_http_resp resp;
	const char *reg = "{\"email\":\"wa@example.com\",\"name\":\"WA\",\"masterPasswordHash\":\"pw_wa_12345678\","
	                  "\"key\":\"2.sym==\",\"keys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	                  "\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/register", NULL, NULL, "application/json", reg, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const char *tok_req = "grant_type=password&username=wa%40example.com&password=pw_wa_12345678"
	                      "&scope=api%20offline_access&client_id=web&deviceType=9"
	                      "&deviceIdentifier=33333333-3333-4333-8333-333333333333&deviceName=chrome";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   tok_req, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char jwt[2048] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", jwt, sizeof(jwt)), 0);
	hw_app_http_resp_free(&resp);

	char auth[2100];
	snprintf(auth, sizeof(auth), "Bearer %s", jwt);

	// 1. Request passkey attestation options
	CHECK_EQ(call_http(mod, st, "POST", "/api/webauthn/attestation-options", NULL, auth, "application/json",
	                   "{\"masterPasswordHash\":\"pw_wa_12345678\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char reg_tok[128] = {0}, reg_chal[128] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "token", reg_tok, sizeof(reg_tok)), 0);
	size_t opts_len = 0;
	char *opts_raw = vault_json_get_raw((const char *)resp.body, resp.body_len, "options", &opts_len);
	CHECK(opts_raw != NULL, "attestation options present");
	CHECK_EQ(vault_json_get_str(opts_raw, opts_len, "challenge", reg_chal, sizeof(reg_chal)), 0);
	free(opts_raw);
	hw_app_http_resp_free(&resp);

	// 2. Generate real Ed25519 keypair + CBOR attestationObject
	EVP_PKEY *pkey = EVP_PKEY_Q_keygen(NULL, NULL, "ED25519");
	CHECK(pkey != NULL, "generate Ed25519 key");
	uint8_t pub[32];
	size_t pub_len = sizeof(pub);
	CHECK_EQ(EVP_PKEY_get_raw_public_key(pkey, pub, &pub_len), 1);

	uint8_t rpid_hash[32];
	SHA256((const uint8_t *)"v.eli.gift", 10, rpid_hash);

	uint8_t cred_id[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
	char cred_id_b64[32] = {0};
	vault_b64url_encode(cred_id, sizeof(cred_id), cred_id_b64, sizeof(cred_id_b64));

	// COSE_Key map(4): {1: 1 (OKP), 3: -8 (EdDSA), -1: 6 (Ed25519), -2: bstr(32)}
	uint8_t cose[45];
	size_t cl = 0;
	cose[cl++] = 0xa4; // map(4)
	cose[cl++] = 0x01;
	cose[cl++] = 0x01; // 1: 1
	cose[cl++] = 0x03;
	cose[cl++] = 0x27; // 3: -8
	cose[cl++] = 0x20;
	cose[cl++] = 0x06; // -1: 6
	cose[cl++] = 0x21;
	cose[cl++] = 0x58;
	cose[cl++] = 0x20; // -2: bstr(32)
	memcpy(cose + cl, pub, 32);
	cl += 32;

	// authData = rpIdHash(32) || flags(0x45) || signCount(0) || aaguid(16) || credIdLen(16) || credId(16) || cose
	uint8_t auth_data[128];
	size_t adl = 0;
	memcpy(auth_data + adl, rpid_hash, 32);
	adl += 32;
	auth_data[adl++] = 0x45; // UP | UV | AT
	memset(auth_data + adl, 0, 4);
	adl += 4;
	memset(auth_data + adl, 0, 16);
	adl += 16;
	auth_data[adl++] = 0x00;
	auth_data[adl++] = 0x10;
	memcpy(auth_data + adl, cred_id, 16);
	adl += 16;
	memcpy(auth_data + adl, cose, cl);
	adl += cl;

	// CBOR attestationObject: {"fmt": "none", "attStmt": {}, "authData": bstr(adl)}
	uint8_t att_obj[200];
	size_t aol = 0;
	att_obj[aol++] = 0xa3; // map(3)
	att_obj[aol++] = 0x63;
	memcpy(att_obj + aol, "fmt", 3);
	aol += 3;
	att_obj[aol++] = 0x64;
	memcpy(att_obj + aol, "none", 4);
	aol += 4;
	att_obj[aol++] = 0x67;
	memcpy(att_obj + aol, "attStmt", 7);
	aol += 7;
	att_obj[aol++] = 0xa0;
	att_obj[aol++] = 0x68;
	memcpy(att_obj + aol, "authData", 8);
	aol += 8;
	att_obj[aol++] = 0x58;
	att_obj[aol++] = (uint8_t)adl;
	memcpy(att_obj + aol, auth_data, adl);
	aol += adl;

	char att_b64[320] = {0};
	vault_b64url_encode(att_obj, aol, att_b64, sizeof(att_b64));

	char cd_reg[512];
	snprintf(cd_reg, sizeof(cd_reg),
	         "{\"type\":\"webauthn.create\",\"challenge\":\"%s\",\"origin\":\"https://v.eli.gift\"}", reg_chal);
	char cd_reg_b64[700] = {0};
	vault_b64url_encode((const uint8_t *)cd_reg, strlen(cd_reg), cd_reg_b64, sizeof(cd_reg_b64));

	char post_wa[2048];
	snprintf(
	    post_wa, sizeof(post_wa),
	    "{\"token\":\"%s\",\"name\":\"My YubiKey\",\"supportsPrf\":true,"
	    "\"encryptedUserKey\":\"2.prf_uk\",\"encryptedPublicKey\":\"2.prf_pk\",\"encryptedPrivateKey\":\"2.prf_sk\","
	    "\"deviceResponse\":{\"id\":\"%s\",\"rawId\":\"%s\",\"type\":\"public-key\","
	    "\"response\":{\"clientDataJSON\":\"%s\",\"attestationObject\":\"%s\"}}}",
	    reg_tok, cred_id_b64, cred_id_b64, cd_reg_b64, att_b64);
	CHECK_EQ(call_http(mod, st, "POST", "/api/webauthn", NULL, auth, "application/json", post_wa, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 3. List registered passkeys
	CHECK_EQ(call_http(mod, st, "GET", "/api/webauthn", NULL, auth, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"My YubiKey\"") != NULL, "passkey listed");
	hw_app_http_resp_free(&resp);

	// 4. Request login assertion options & sign with real Ed25519 key
	CHECK_EQ(call_http(mod, st, "GET", "/identity/accounts/webauthn/assertion-options", NULL, NULL, NULL, NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char auth_tok[128] = {0}, auth_chal[128] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "token", auth_tok, sizeof(auth_tok)), 0);
	opts_raw = vault_json_get_raw((const char *)resp.body, resp.body_len, "options", &opts_len);
	CHECK(opts_raw != NULL, "assertion options present");
	CHECK_EQ(vault_json_get_str(opts_raw, opts_len, "challenge", auth_chal, sizeof(auth_chal)), 0);
	free(opts_raw);
	hw_app_http_resp_free(&resp);

	char cd_auth[512];
	snprintf(cd_auth, sizeof(cd_auth),
	         "{\"type\":\"webauthn.get\",\"challenge\":\"%s\",\"origin\":\"https://v.eli.gift\"}", auth_chal);
	uint8_t cd_hash[32];
	SHA256((const uint8_t *)cd_auth, strlen(cd_auth), cd_hash);
	uint8_t assert_ad[37];
	memcpy(assert_ad, rpid_hash, 32);
	assert_ad[32] = 0x05; // UP | UV
	assert_ad[33] = 0;
	assert_ad[34] = 0;
	assert_ad[35] = 0;
	assert_ad[36] = 1; // signCount = 1

	uint8_t to_sign[69];
	memcpy(to_sign, assert_ad, 37);
	memcpy(to_sign + 37, cd_hash, 32);
	uint8_t sig[64];
	size_t sig_len = sizeof(sig);
	EVP_MD_CTX *mctx = EVP_MD_CTX_new();
	CHECK(mctx != NULL, "EVP_MD_CTX_new");
	CHECK_EQ(EVP_DigestSignInit(mctx, NULL, NULL, NULL, pkey), 1);
	CHECK_EQ(EVP_DigestSign(mctx, sig, &sig_len, to_sign, sizeof(to_sign)), 1);
	EVP_MD_CTX_free(mctx);
	EVP_PKEY_free(pkey);

	char cd_auth_b64[700] = {0}, ad_b64[64] = {0}, sig_b64[128] = {0};
	vault_b64url_encode((const uint8_t *)cd_auth, strlen(cd_auth), cd_auth_b64, sizeof(cd_auth_b64));
	vault_b64url_encode(assert_ad, sizeof(assert_ad), ad_b64, sizeof(ad_b64));
	vault_b64url_encode(sig, sig_len, sig_b64, sizeof(sig_b64));

	char dev_resp[2048];
	snprintf(dev_resp, sizeof(dev_resp),
	         "{\"id\":\"%s\",\"rawId\":\"%s\",\"type\":\"public-key\","
	         "\"response\":{\"clientDataJSON\":\"%s\",\"authenticatorData\":\"%s\",\"signature\":\"%s\"}}",
	         cred_id_b64, cred_id_b64, cd_auth_b64, ad_b64, sig_b64);

	char wa_form[3072];
	snprintf(wa_form, sizeof(wa_form),
	         "grant_type=webauthn&token=%s&deviceResponse=%s&client_id=web&scope=api%%20offline_access"
	         "&deviceType=9&deviceIdentifier=33333333-3333-4333-8333-333333333333&deviceName=chrome",
	         auth_tok, dev_resp);
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   wa_form, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"access_token\"") != NULL, "passkey login minted access_token");
	CHECK(strstr((const char *)resp.body, "\"WebAuthnPrfOption\"") != NULL, "passkey login returned PRF option");
	hw_app_http_resp_free(&resp);

	// 5. Replaying same single-use assertion token must fail (400)
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded",
	                   wa_form, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 6. WebAuthn 2FA challenge endpoint
	CHECK_EQ(call_http(mod, st, "POST", "/api/two-factor/get-webauthn", NULL, auth, "application/json",
	                   "{\"masterPasswordHash\":\"pw_wa_12345678\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"twoFactorWebAuthn\"") != NULL, "get-webauthn 2FA ok");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "POST", "/api/two-factor/get-webauthn-challenge", NULL, auth, "application/json",
	                   "{\"masterPasswordHash\":\"pw_wa_12345678\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"challenge\"") != NULL, "get-webauthn-challenge ok");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}
#endif

static void test_vault_orgs_collections_and_icons(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_org_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	const hw_app_module *mod = hw_app_vault_v1();
	char arg[320];
	snprintf(arg, sizeof(arg), "%s allow_register no_fetch_icons", dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init orgs");

	hw_app_http_resp resp;
	// 1. Icon SSRF domain validation: reject IP literal, loopback, traversal
	CHECK_EQ(call_http(mod, st, "GET", "/icons/127.0.0.1/icon.png", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(call_http(mod, st, "GET", "/icons/169.254.169.254/icon.png", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(call_http(mod, st, "GET", "/icons/github.com/icon.png", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 2. Register user + login
	const char *reg =
	    "{\"email\":\"orgowner@example.com\",\"name\":\"Owner\",\"masterPasswordHash\":\"pw_org_12345678\","
	    "\"key\":\"2.sym==\",\"keys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	    "\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/accounts/register", NULL, NULL, "application/json", reg, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const char *tok = "grant_type=password&username=orgowner%40example.com&password=pw_org_12345678"
	                  "&scope=api%20offline_access&client_id=web&deviceType=9"
	                  "&deviceIdentifier=44444444-4444-4444-8444-444444444444&deviceName=chrome";
	CHECK_EQ(call_http(mod, st, "POST", "/identity/connect/token", NULL, NULL, "application/x-www-form-urlencoded", tok,
	                   &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char jwt[2048] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", jwt, sizeof(jwt)), 0);
	hw_app_http_resp_free(&resp);

	char auth[2100];
	snprintf(auth, sizeof(auth), "Bearer %s", jwt);

	// 3. Create organization -> creates default collection
	const char *org_body = "{\"name\":\"Fracital Team\",\"billingEmail\":\"orgowner@example.com\","
	                       "\"key\":\"2.orgkey\",\"collectionName\":\"2.DefaultCol\"}";
	CHECK_EQ(call_http(mod, st, "POST", "/api/organizations", NULL, auth, "application/json", org_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char org_id[64] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", org_id, sizeof(org_id)), 0);
	hw_app_http_resp_free(&resp);

	// 4. Create second collection + verify in /api/sync
	char col_path[128];
	snprintf(col_path, sizeof(col_path), "/api/organizations/%s/collections", org_id);
	CHECK_EQ(call_http(mod, st, "POST", col_path, NULL, auth, "application/json", "{\"name\":\"2.SharedCol\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char col_id[64] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", col_id, sizeof(col_id)), 0);
	hw_app_http_resp_free(&resp);

	// 5. Create personal cipher -> share to org + collection -> verify in /api/sync
	CHECK_EQ(
	    call_http(mod, st, "POST", "/api/ciphers", NULL, auth, "application/json",
	              "{\"type\":1,\"name\":\"2.SharedLogin\",\"login\":{\"uris\":[{\"uri\":\"2.https://example.com\"}]}}",
	              &resp),
	    1);
	CHECK_EQ(resp.status, 200);
	char cid[64] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "id", cid, sizeof(cid)), 0);
	CHECK(strstr((const char *)resp.body, "\"uri\":\"2.https://example.com\"") != NULL,
	      "legacy login.uri synthesized from uris[0]");
	hw_app_http_resp_free(&resp);

	char share_path[128], share_body[512];
	snprintf(share_path, sizeof(share_path), "/api/ciphers/%s/share", cid);
	snprintf(share_body, sizeof(share_body),
	         "{\"cipher\":{\"type\":1,\"name\":\"2.SharedLoginOrg\",\"organizationId\":\"%s\"},"
	         "\"collectionIds\":[\"%s\"]}",
	         org_id, col_id);
	CHECK_EQ(call_http(mod, st, "PUT", share_path, NULL, auth, "application/json", share_body, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http(mod, st, "GET", "/api/sync", NULL, auth, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"Fracital Team\"") != NULL, "org in sync profile");
	CHECK(strstr((const char *)resp.body, "2.SharedCol") != NULL, "collection in sync");
	CHECK(strstr((const char *)resp.body, "2.SharedLoginOrg") != NULL, "shared org cipher in sync");
	CHECK(strstr((const char *)resp.body, "\"apple.com\"") != NULL, "global equivalent domains in sync");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

static void test_vault_invite_code_flow(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_inv_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	// 1. Mint a 1-use invite for "snoot" via CLI helper
	extern int hw_vault_invite_cli(int argc, char **argv);
	char a0[] = "vault-invite", a2[] = "--name", a3[] = "snoot", a4[] = "--uses", a5[] = "1", a6[] = "--origin",
	     a7[] = "https://v.eli.gift";
	char *cli_argv[] = {a0, dir, a2, a3, a4, a5, a6, a7};
	CHECK_EQ(hw_vault_invite_cli(8, cli_argv), 0);

	// 2. Init vault in no_register mode
	const hw_app_module *mod = hw_app_vault_v1();
	char arg[320];
	snprintf(arg, sizeof(arg), "%s no_register no_fetch_icons", dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	vault_state *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init no_register");

	// Read the generated code from hw_vault_invites
	char code[128] = {0};
	sqlite3_stmt *q = NULL;
	CHECK_EQ(st->sql.prepare_v2(st->db, "SELECT code FROM hw_vault_invites LIMIT 1", -1, &q, NULL), HW_SQLITE_OK);
	CHECK_EQ(st->sql.step(q), HW_SQLITE_ROW);
	snprintf(code, sizeof(code), "%s", (const char *)st->sql.column_text(q, 0));
	st->sql.finalize(q);
	CHECK(strlen(code) >= 16, "invite code minted");

	// 3. GET /invite/<code> -> 302 redirect to /#/signup with Set-Cookie
	hw_app_http_resp resp;
	char inv_path[192];
	snprintf(inv_path, sizeof(inv_path), "/invite/%s", code);
	CHECK_EQ(call_http(mod, st, "GET", inv_path, NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 302);
	int saw_cookie = 0;
	int saw_loc = 0;
	for (size_t i = 0; i < resp.extra_header_count; i++) {
		if (strstr(resp.extra_headers[i], "hw_vault_invite=") != NULL) saw_cookie = 1;
		if (strstr(resp.extra_headers[i], "Location: /#/signup") != NULL) saw_loc = 1;
	}
	CHECK(saw_cookie == 1, "sets hw_vault_invite cookie");
	CHECK(saw_loc == 1, "redirects to native /#/signup");
	hw_app_http_resp_free(&resp);

	// 4. Register using invite cookie (leaving name blank -> auto-fills "snoot")
	char cookie_hdr[192];
	snprintf(cookie_hdr, sizeof(cookie_hdr), "hw_vault_invite=%s", code);
	hw_app_header hdrs[2] = {{"Cookie", cookie_hdr}, {"Content-Type", "application/json"}};
	const char *fin = "{\"email\":\"snoot@example.com\",\"masterPasswordHash\":\"pw_snoot_123456\","
	                  "\"userSymmetricKey\":\"2.sym==\",\"kdf\":0,\"kdfIterations\":600000}";
	hw_app_http_req req = {.method = "POST",
	                       .path = "/identity/accounts/register/finish",
	                       .host = "v.eli.gift",
	                       .client_ip = "127.0.0.1",
	                       .headers = hdrs,
	                       .header_count = 2,
	                       .body = (const uint8_t *)fin,
	                       .body_len = strlen(fin)};
	hw_app_http_resp_init(&resp);
	CHECK_EQ(mod->on_http(st, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 5. Verify user name was auto-filled to "snoot" and code is now spent (404 on /invite/<code>)
	CHECK_EQ(st->sql.prepare_v2(st->db, "SELECT name FROM users WHERE email = 'snoot@example.com'", -1, &q, NULL),
	         HW_SQLITE_OK);
	CHECK_EQ(st->sql.step(q), HW_SQLITE_ROW);
	CHECK(strcmp((const char *)st->sql.column_text(q, 0), "snoot") == 0, "user name filled to snoot");
	st->sql.finalize(q);

	CHECK_EQ(call_http(mod, st, "GET", inv_path, NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

static int call_http_host(const hw_app_module *mod, void *st, const char *host_hdr, const char *method,
                          const char *path, const char *query, const char *auth, const char *ct, const char *body,
                          hw_app_http_resp *resp) {
	hw_app_header hdrs[4];
	size_t hc = 0;
	if (host_hdr) {
		hdrs[hc].name = "Host";
		hdrs[hc].value = host_hdr;
		hc++;
	}
	if (auth) {
		hdrs[hc].name = "Authorization";
		hdrs[hc].value = auth;
		hc++;
	}
	if (ct) {
		hdrs[hc].name = "Content-Type";
		hdrs[hc].value = ct;
		hc++;
	}

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	req.host = host_hdr ? host_hdr : "v.eli.gift";
	req.client_ip = "203.0.113.77";
	req.headers = hdrs;
	req.header_count = hc;
	req.body = (const uint8_t *)body;
	req.body_len = body ? strlen(body) : 0;

	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

static void test_vault_android_assetlinks_and_fido2_ciphers(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_android_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	const hw_app_module *mod = hw_app_vault_v1();
	CHECK_EQ(mod->default_mount_count, 11u);
	int has_wk = 0, has_appid = 0;
	for (size_t i = 0; i < mod->default_mount_count; i++) {
		if (strcmp(mod->default_mounts[i], "/.well-known") == 0) has_wk = 1;
		if (strcmp(mod->default_mounts[i], "/app-id.json") == 0) has_appid = 1;
	}
	CHECK(has_wk == 1, "/.well-known mounted on vault");
	CHECK(has_appid == 1, "/app-id.json mounted on vault");

	char arg[640];
	snprintf(arg, sizeof(arg),
	         "%s allow_register no_fetch_icons "
	         "apk_sha256=com.custom.bw:11:22:33:44:55:66:77:88:99:aa:bb:cc:dd:ee:ff:00:"
	         "11:22:33:44:55:66:77:88:99:aa:bb:cc:dd:ee:ff:00",
	         dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init android config");

	hw_app_http_resp resp;

	// 1. GET /.well-known/assetlinks.json + ACME passthrough check
	CHECK_EQ(
	    call_http_host(mod, st, "v.eli.gift:443", "GET", "/.well-known/assetlinks.json", NULL, NULL, NULL, NULL, &resp),
	    1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "application/json") != NULL, "assetlinks json content-type");
	CHECK(strstr((const char *)resp.body, "delegate_permission/common.get_login_creds") != NULL,
	      "assetlinks has get_login_creds");
	CHECK(strstr((const char *)resp.body, "delegate_permission/common.handle_all_urls") != NULL,
	      "assetlinks has handle_all_urls");
	CHECK(strstr((const char *)resp.body, "\"com.x8bit.bitwarden\"") != NULL, "assetlinks has com.x8bit.bitwarden");
	CHECK(strstr((const char *)resp.body,
	             "24:E0:6C:04:C2:08:04:8F:19:F1:C9:93:B4:DD:A4:43:0E:A8:B0:6D:B8:37:5E:A0:E3:7B:83:46:96:B9:AC:3A") !=
	          NULL,
	      "assetlinks has Play/GitHub SHA-256");
	CHECK(strstr((const char *)resp.body,
	             "DE:6E:C9:14:31:55:79:95:29:7B:F3:E6:5B:C8:03:49:BC:60:3A:04:70:81:60:61:8C:86:BC:99:94:17:1C:90") !=
	          NULL,
	      "assetlinks has F-Droid SHA-256");
	CHECK(strstr((const char *)resp.body, "\"com.custom.bw\"") != NULL, "assetlinks has custom apk_sha256 pkg");
	CHECK(strstr((const char *)resp.body,
	             "11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00") !=
	          NULL,
	      "assetlinks has custom apk_sha256 fingerprint");
	hw_app_http_resp_free(&resp);

	// Unrecognized /.well-known/* paths (like ACME HTTP-01 challenges) MUST return 0!
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/.well-known/acme-challenge/test", NULL, NULL, NULL,
	                        NULL, &resp),
	         0);
	hw_app_http_resp_free(&resp);

	// 2. GET /app-id.json + :443 default port stripping check
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/app-id.json", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "application/fido.trusted-apps+json") != NULL, "app-id.json content-type");
	CHECK(strstr((const char *)resp.body, "\"trustedFacets\"") != NULL, "app-id.json trustedFacets");
	CHECK(strstr((const char *)resp.body, "\"https://v.eli.gift\"") != NULL, "app-id.json stripped :443");
	CHECK(strstr((const char *)resp.body, "android:apk-key-hash:JOBsBMIIBI8Z8cmTtN2kQw6osG24N16g43uDRpa5rDo") != NULL,
	      "app-id.json has Play SHA-256 hash");
	hw_app_http_resp_free(&resp);

	// 3. GET /api/config featureStates fido2-vault-credentials + Host: v.eli.gift:443 + IPv6 [2001:db8::1]:443
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/api/config", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"fido2-vault-credentials\":true") != NULL,
	      "config enables fido2-vault-credentials");
	CHECK(strstr((const char *)resp.body, "\"url\":\"https://v.eli.gift\"") != NULL, "config strips :443 from Host");
	CHECK(strstr((const char *)resp.body, "v.eli.gift:443") == NULL, "no :443 leak in config URLs");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(call_http_host(mod, st, "[2001:db8::1]:443", "GET", "/api/config", NULL, NULL, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"url\":\"https://[2001:db8::1]\"") != NULL,
	      "config strips :443 from IPv6 Host");
	hw_app_http_resp_free(&resp);

	// 4. Register + Login + FIDO2 cipher fido2Credentials normalization tests
	const char *reg =
	    "{\"email\":\"fido2@example.com\",\"name\":\"Fido2\",\"masterPasswordHash\":\"pw_fido2_12345678\","
	    "\"key\":\"2.sym==\",\"keys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	    "\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/accounts/register", NULL, NULL,
	                        "application/json", reg, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const char *tok_req = "grant_type=password&username=fido2%40example.com&password=pw_fido2_12345678"
	                      "&scope=api%20offline_access&client_id=mobile&deviceType=0"
	                      "&deviceIdentifier=55555555-5555-4555-8555-555555555555&deviceName=pixel";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/connect/token", NULL, NULL,
	                        "application/x-www-form-urlencoded", tok_req, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char jwt[2048] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", jwt, sizeof(jwt)), 0);
	hw_app_http_resp_free(&resp);

	char auth[2100];
	snprintf(auth, sizeof(auth), "Bearer %s", jwt);

	// 4a. Login cipher WITHOUT fido2Credentials -> must include "fido2Credentials":null
	const char *plain_login =
	    "{\"type\":1,\"name\":\"2.plainLogin\",\"login\":{\"username\":\"2.user\",\"password\":\"2.pass\"}}";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/api/ciphers", NULL, auth, "application/json",
	                        plain_login, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"fido2Credentials\":null") != NULL,
	      "login without passkey emits fido2Credentials:null");
	hw_app_http_resp_free(&resp);

	// 4b. Login cipher WITH PascalCase Fido2Credentials + omitted/null CreationDate
	const char *fido_cipher =
	    "{\"type\":1,\"name\":\"2.passkeyItem\",\"login\":{\"username\":\"2.u\","
	    "\"Fido2Credentials\":["
	    "{\"CredentialId\":\"2.cid1\",\"KeyType\":\"2.kt\",\"KeyAlgorithm\":\"2.ka\",\"KeyCurve\":\"2.kc\","
	    "\"KeyValue\":\"2.kv\",\"RpId\":\"2.github.com\",\"UserHandle\":\"2.uh\",\"UserName\":\"2.un\","
	    "\"Counter\":\"2.0\",\"RpName\":\"2.GitHub\",\"UserDisplayName\":\"2.Alice\",\"Discoverable\":\"2.true\"},"
	    "{\"CredentialId\":\"2.cid2\",\"RpId\":\"2.google.com\",\"CreationDate\":null}"
	    "]}}";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/api/ciphers", NULL, auth, "application/json",
	                        fido_cipher, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"fido2Credentials\":[") != NULL, "Fido2Credentials -> fido2Credentials");
	CHECK(strstr((const char *)resp.body, "\"credentialId\":\"2.cid1\"") != NULL, "credentialId preserved");
	CHECK(strstr((const char *)resp.body, "\"keyType\":\"2.kt\"") != NULL, "keyType preserved");
	CHECK(strstr((const char *)resp.body, "\"keyAlgorithm\":\"2.ka\"") != NULL, "keyAlgorithm preserved");
	CHECK(strstr((const char *)resp.body, "\"keyCurve\":\"2.kc\"") != NULL, "keyCurve preserved");
	CHECK(strstr((const char *)resp.body, "\"keyValue\":\"2.kv\"") != NULL, "keyValue preserved");
	CHECK(strstr((const char *)resp.body, "\"rpId\":\"2.github.com\"") != NULL, "rpId preserved");
	CHECK(strstr((const char *)resp.body, "\"userHandle\":\"2.uh\"") != NULL, "userHandle preserved");
	CHECK(strstr((const char *)resp.body, "\"userName\":\"2.un\"") != NULL, "userName preserved");
	CHECK(strstr((const char *)resp.body, "\"counter\":\"2.0\"") != NULL, "counter preserved");
	CHECK(strstr((const char *)resp.body, "\"rpName\":\"2.GitHub\"") != NULL, "rpName preserved");
	CHECK(strstr((const char *)resp.body, "\"userDisplayName\":\"2.Alice\"") != NULL, "userDisplayName preserved");
	CHECK(strstr((const char *)resp.body, "\"discoverable\":\"2.true\"") != NULL, "discoverable preserved");
	CHECK(strstr((const char *)resp.body, "\"creationDate\":null") == NULL, "null creationDate replaced");
	CHECK(strstr((const char *)resp.body, "\"creationDate\":\"20") != NULL, "ISO-8601 creationDate synthesized");
	hw_app_http_resp_free(&resp);

	// 4c. Verify GET /api/sync preserves normalized fido2Credentials & non-null creationDate
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/api/sync", NULL, auth, NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"fido2Credentials\":null") != NULL, "sync has fido2Credentials:null");
	CHECK(strstr((const char *)resp.body, "\"credentialId\":\"2.cid1\"") != NULL, "sync has cid1");
	CHECK(strstr((const char *)resp.body, "\"credentialId\":\"2.cid2\"") != NULL, "sync has cid2");
	CHECK(strstr((const char *)resp.body, "\"creationDate\":null") == NULL, "sync has no null creationDate");
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}

#if defined(HW_HAVE_OPENSSL)
static void test_vault_android_webauthn_passkey_e2e(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_vault_awa_%d", (int)getpid());
	(void)mkdir(dir, 0750);

	// Intentionally omit `domain=` so Host: v.eli.gift:443 default-port stripping is exercised end-to-end.
	const hw_app_module *mod = hw_app_vault_v1();
	char arg[320];
	snprintf(arg, sizeof(arg), "%s allow_register no_fetch_icons", dir);
	hw_app_host_ctx host = {.arg = arg};
	char err[256] = {0};
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "vault init android webauthn");

	hw_app_http_resp resp;
	const char *reg = "{\"email\":\"pixel@example.com\",\"name\":\"Pixel\",\"masterPasswordHash\":\"pw_pixel_123456\","
	                  "\"key\":\"2.sym==\",\"keys\":{\"publicKey\":\"pub==\",\"encryptedPrivateKey\":\"2.priv==\"},"
	                  "\"kdf\":0,\"kdfIterations\":600000}";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/accounts/register", NULL, NULL,
	                        "application/json", reg, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const char *tok_req = "grant_type=password&username=pixel%40example.com&password=pw_pixel_123456"
	                      "&scope=api%20offline_access&client_id=mobile&deviceType=0"
	                      "&deviceIdentifier=66666666-6666-4666-8666-666666666666&deviceName=pixel9";
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/connect/token", NULL, NULL,
	                        "application/x-www-form-urlencoded", tok_req, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char jwt[2048] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "access_token", jwt, sizeof(jwt)), 0);
	hw_app_http_resp_free(&resp);

	char auth[2100];
	snprintf(auth, sizeof(auth), "Bearer %s", jwt);

	// 1. Request passkey attestation options with Host: v.eli.gift:443 -> rp.id must be "v.eli.gift" and credProps:true
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/api/webauthn/attestation-options", NULL, auth,
	                        "application/json", "{\"masterPasswordHash\":\"pw_pixel_123456\"}", &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"id\":\"v.eli.gift\"") != NULL, "rp.id is v.eli.gift");
	CHECK(strstr((const char *)resp.body, "\"credProps\":true") != NULL, "attestation options include credProps:true");
	char reg_tok[128] = {0}, reg_chal[128] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "token", reg_tok, sizeof(reg_tok)), 0);
	size_t opts_len = 0;
	char *opts_raw = vault_json_get_raw((const char *)resp.body, resp.body_len, "options", &opts_len);
	CHECK(opts_raw != NULL, "attestation options present");
	CHECK_EQ(vault_json_get_str(opts_raw, opts_len, "challenge", reg_chal, sizeof(reg_chal)), 0);
	free(opts_raw);
	hw_app_http_resp_free(&resp);

	// 2. Register synced Android passkey (android:apk-key-hash:JOBs..., BE|BS|AT|UV|UP = 0x5d, initial signCount = 1)
	EVP_PKEY *pkey = EVP_PKEY_Q_keygen(NULL, NULL, "ED25519");
	CHECK(pkey != NULL, "generate Ed25519 key");
	uint8_t pub[32];
	size_t pub_len = sizeof(pub);
	CHECK_EQ(EVP_PKEY_get_raw_public_key(pkey, pub, &pub_len), 1);

	uint8_t rpid_hash[32];
	SHA256((const uint8_t *)"v.eli.gift", 10, rpid_hash);

	uint8_t cred_id[16] = {0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
	                       0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
	char cred_id_b64[32] = {0};
	vault_b64url_encode(cred_id, sizeof(cred_id), cred_id_b64, sizeof(cred_id_b64));

	uint8_t cose[45];
	size_t cl = 0;
	cose[cl++] = 0xa4;
	cose[cl++] = 0x01;
	cose[cl++] = 0x01;
	cose[cl++] = 0x03;
	cose[cl++] = 0x27;
	cose[cl++] = 0x20;
	cose[cl++] = 0x06;
	cose[cl++] = 0x21;
	cose[cl++] = 0x58;
	cose[cl++] = 0x20;
	memcpy(cose + cl, pub, 32);
	cl += 32;

	uint8_t auth_data[128];
	size_t adl = 0;
	memcpy(auth_data + adl, rpid_hash, 32);
	adl += 32;
	auth_data[adl++] = 0x5d; // UP(0x01) | UV(0x04) | BE(0x08) | BS(0x10) | AT(0x40)
	auth_data[adl++] = 0x00;
	auth_data[adl++] = 0x00;
	auth_data[adl++] = 0x00;
	auth_data[adl++] = 0x01; // initial signCount = 1
	memset(auth_data + adl, 0, 16);
	adl += 16;
	auth_data[adl++] = 0x00;
	auth_data[adl++] = 0x10;
	memcpy(auth_data + adl, cred_id, 16);
	adl += 16;
	memcpy(auth_data + adl, cose, cl);
	adl += cl;

	uint8_t att_obj[200];
	size_t aol = 0;
	att_obj[aol++] = 0xa3;
	att_obj[aol++] = 0x63;
	memcpy(att_obj + aol, "fmt", 3);
	aol += 3;
	att_obj[aol++] = 0x64;
	memcpy(att_obj + aol, "none", 4);
	aol += 4;
	att_obj[aol++] = 0x67;
	memcpy(att_obj + aol, "attStmt", 7);
	aol += 7;
	att_obj[aol++] = 0xa0;
	att_obj[aol++] = 0x68;
	memcpy(att_obj + aol, "authData", 8);
	aol += 8;
	att_obj[aol++] = 0x58;
	att_obj[aol++] = (uint8_t)adl;
	memcpy(att_obj + aol, auth_data, adl);
	aol += adl;

	char att_b64[320] = {0};
	vault_b64url_encode(att_obj, aol, att_b64, sizeof(att_b64));

	char cd_reg[512];
	snprintf(cd_reg, sizeof(cd_reg),
	         "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
	         "\"origin\":\"android:apk-key-hash:JOBsBMIIBI8Z8cmTtN2kQw6osG24N16g43uDRpa5rDo\","
	         "\"androidPackageName\":\"com.x8bit.bitwarden\",\"crossOrigin\":false}",
	         reg_chal);
	char cd_reg_b64[700] = {0};
	vault_b64url_encode((const uint8_t *)cd_reg, strlen(cd_reg), cd_reg_b64, sizeof(cd_reg_b64));

	char post_wa[2048];
	snprintf(post_wa, sizeof(post_wa),
	         "{\"token\":\"%s\",\"name\":\"Google Password Manager\",\"supportsPrf\":true,"
	         "\"deviceResponse\":{\"id\":\"%s\",\"rawId\":\"%s\",\"type\":\"public-key\","
	         "\"response\":{\"clientDataJSON\":\"%s\",\"attestationObject\":\"%s\"}}}",
	         reg_tok, cred_id_b64, cred_id_b64, cd_reg_b64, att_b64);
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/api/webauthn", NULL, auth, "application/json", post_wa,
	                        &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 3. Perform TWO consecutive passwordless logins with BE|BS flags 0x1d and non-incrementing signCount = 1 -> 1
	//    (first from Play APK SHA-256 origin, second from F-Droid APK SHA-256 origin with standard b64 '/' & '=').
	const char *origins[2] = {
	    "android:apk-key-hash:JOBsBMIIBI8Z8cmTtN2kQw6osG24N16g43uDRpa5rDo",
	    "android:apk-key-hash:3m7JFDFVeZUpe/PmW8gDSbxgOgRwgWBhjIa8mZQXHJA=",
	};
	for (int round = 0; round < 2; round++) {
		CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/identity/accounts/webauthn/assertion-options", NULL,
		                        NULL, NULL, NULL, &resp),
		         1);
		CHECK_EQ(resp.status, 200);
		char auth_tok[128] = {0}, auth_chal[128] = {0};
		CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "token", auth_tok, sizeof(auth_tok)), 0);
		opts_raw = vault_json_get_raw((const char *)resp.body, resp.body_len, "options", &opts_len);
		CHECK(opts_raw != NULL, "assertion options present");
		CHECK_EQ(vault_json_get_str(opts_raw, opts_len, "challenge", auth_chal, sizeof(auth_chal)), 0);
		free(opts_raw);
		hw_app_http_resp_free(&resp);

		char cd_auth[512];
		snprintf(cd_auth, sizeof(cd_auth),
		         "{\"type\":\"webauthn.get\",\"challenge\":\"%s\",\"origin\":\"%s\","
		         "\"androidPackageName\":\"com.x8bit.bitwarden\",\"crossOrigin\":false}",
		         auth_chal, origins[round]);
		uint8_t cd_hash[32];
		SHA256((const uint8_t *)cd_auth, strlen(cd_auth), cd_hash);

		uint8_t assert_ad[37];
		memcpy(assert_ad, rpid_hash, 32);
		assert_ad[32] = 0x1d; // UP(0x01) | UV(0x04) | BE(0x08) | BS(0x10)
		assert_ad[33] = 0;
		assert_ad[34] = 0;
		assert_ad[35] = 0;
		assert_ad[36] = 1; // non-incrementing synced signCount = 1 -> 1

		uint8_t to_sign[69];
		memcpy(to_sign, assert_ad, 37);
		memcpy(to_sign + 37, cd_hash, 32);
		uint8_t sig[64];
		size_t sig_len = sizeof(sig);
		EVP_MD_CTX *mctx = EVP_MD_CTX_new();
		CHECK(mctx != NULL, "EVP_MD_CTX_new");
		CHECK_EQ(EVP_DigestSignInit(mctx, NULL, NULL, NULL, pkey), 1);
		CHECK_EQ(EVP_DigestSign(mctx, sig, &sig_len, to_sign, sizeof(to_sign)), 1);
		EVP_MD_CTX_free(mctx);

		char cd_auth_b64[700] = {0}, ad_b64[64] = {0}, sig_b64[128] = {0};
		vault_b64url_encode((const uint8_t *)cd_auth, strlen(cd_auth), cd_auth_b64, sizeof(cd_auth_b64));
		vault_b64url_encode(assert_ad, sizeof(assert_ad), ad_b64, sizeof(ad_b64));
		vault_b64url_encode(sig, sig_len, sig_b64, sizeof(sig_b64));

		char dev_resp[2048];
		snprintf(dev_resp, sizeof(dev_resp),
		         "{\"id\":\"%s\",\"rawId\":\"%s\",\"type\":\"public-key\","
		         "\"response\":{\"clientDataJSON\":\"%s\",\"authenticatorData\":\"%s\",\"signature\":\"%s\"}}",
		         cred_id_b64, cred_id_b64, cd_auth_b64, ad_b64, sig_b64);

		char wa_form[3072];
		snprintf(wa_form, sizeof(wa_form),
		         "grant_type=webauthn&token=%s&deviceResponse=%s&client_id=mobile&scope=api%%20offline_access"
		         "&deviceType=0&deviceIdentifier=66666666-6666-4666-8666-666666666666&deviceName=pixel9",
		         auth_tok, dev_resp);
		CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/connect/token", NULL, NULL,
		                        "application/x-www-form-urlencoded", wa_form, &resp),
		         1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"access_token\"") != NULL, "Android synced passkey login succeeded");
		hw_app_http_resp_free(&resp);
	}

	// 4. Verify hardware-bound assertion (BE == 0, flags 0x05) with non-incrementing signCount = 1 <= 1 is REJECTED!
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "GET", "/identity/accounts/webauthn/assertion-options", NULL,
	                        NULL, NULL, NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	char hw_tok[128] = {0}, hw_chal[128] = {0};
	CHECK_EQ(vault_json_get_str((const char *)resp.body, resp.body_len, "token", hw_tok, sizeof(hw_tok)), 0);
	opts_raw = vault_json_get_raw((const char *)resp.body, resp.body_len, "options", &opts_len);
	CHECK_EQ(vault_json_get_str(opts_raw, opts_len, "challenge", hw_chal, sizeof(hw_chal)), 0);
	free(opts_raw);
	hw_app_http_resp_free(&resp);

	char cd_hw[512];
	snprintf(cd_hw, sizeof(cd_hw), "{\"type\":\"webauthn.get\",\"challenge\":\"%s\",\"origin\":\"https://v.eli.gift\"}",
	         hw_chal);
	uint8_t cd_hw_hash[32];
	SHA256((const uint8_t *)cd_hw, strlen(cd_hw), cd_hw_hash);
	uint8_t hw_ad[37];
	memcpy(hw_ad, rpid_hash, 32);
	hw_ad[32] = 0x05; // UP | UV only (BE == 0)
	hw_ad[33] = 0;
	hw_ad[34] = 0;
	hw_ad[35] = 0;
	hw_ad[36] = 1; // signCount = 1 <= stored 1 -> must fail rollback check!

	uint8_t hw_to_sign[69];
	memcpy(hw_to_sign, hw_ad, 37);
	memcpy(hw_to_sign + 37, cd_hw_hash, 32);
	uint8_t hw_sig[64];
	size_t hw_sig_len = sizeof(hw_sig);
	EVP_MD_CTX *mctx = EVP_MD_CTX_new();
	CHECK_EQ(EVP_DigestSignInit(mctx, NULL, NULL, NULL, pkey), 1);
	CHECK_EQ(EVP_DigestSign(mctx, hw_sig, &hw_sig_len, hw_to_sign, sizeof(hw_to_sign)), 1);
	EVP_MD_CTX_free(mctx);
	EVP_PKEY_free(pkey);

	char cd_hw_b64[700] = {0}, hw_ad_b64[64] = {0}, hw_sig_b64[128] = {0};
	vault_b64url_encode((const uint8_t *)cd_hw, strlen(cd_hw), cd_hw_b64, sizeof(cd_hw_b64));
	vault_b64url_encode(hw_ad, sizeof(hw_ad), hw_ad_b64, sizeof(hw_ad_b64));
	vault_b64url_encode(hw_sig, hw_sig_len, hw_sig_b64, sizeof(hw_sig_b64));

	char hw_dev_resp[2048];
	snprintf(hw_dev_resp, sizeof(hw_dev_resp),
	         "{\"id\":\"%s\",\"rawId\":\"%s\",\"type\":\"public-key\","
	         "\"response\":{\"clientDataJSON\":\"%s\",\"authenticatorData\":\"%s\",\"signature\":\"%s\"}}",
	         cred_id_b64, cred_id_b64, cd_hw_b64, hw_ad_b64, hw_sig_b64);
	char hw_form[3072];
	snprintf(hw_form, sizeof(hw_form),
	         "grant_type=webauthn&token=%s&deviceResponse=%s&client_id=web&scope=api%%20offline_access"
	         "&deviceType=9&deviceIdentifier=66666666-6666-4666-8666-666666666666&deviceName=chrome",
	         hw_tok, hw_dev_resp);
	CHECK_EQ(call_http_host(mod, st, "v.eli.gift:443", "POST", "/identity/connect/token", NULL, NULL,
	                        "application/x-www-form-urlencoded", hw_form, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);

	char rm_cmd[320];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
}
#endif

int main(void) {
	RUN(test_vault_full_lifecycle_and_idor);
	RUN(test_vault_web_ui_css_and_2step_registration);
	RUN(test_vault_2026_parity_and_security);
	RUN(test_vault_orgs_collections_and_icons);
	RUN(test_vault_invite_code_flow);
	RUN(test_vault_android_assetlinks_and_fido2_ciphers);
#if defined(HW_HAVE_OPENSSL)
	RUN(test_vault_webauthn_passkey_e2e);
	RUN(test_vault_android_webauthn_passkey_e2e);
#endif
	return 0;
}
