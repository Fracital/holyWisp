/*
 * tests/test_roblox_auth.c - Unit tests for Roblox auth/session/guest/claim parity in roblox_accounts.
 */
#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include "apps/roblox_accounts.h"
#include "test.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// ---- Minimal in-memory mock Postgres pool for auth/guest/claim/logout flows --------------------

typedef struct mock_account {
	int64_t id;
	char name[64];
	char display[64];
	char salt[64];
	char hash[128];
	int is_guest;
	int guest_gender;
	int enabled;
} mock_account;

typedef struct mock_session {
	char sid[128];
	int64_t account_id;
	char username[64];
	char display[64];
	char token_hash[128];
	char ua_hash[32];
	int64_t expires_at;
	int64_t last_refreshed_at;
	int revoked;
} mock_session;

typedef struct mock_pg {
	mock_account accounts[32];
	size_t account_count;
	mock_session sessions[32];
	size_t session_count;
	int64_t next_id;
} mock_pg;

static char *dup_str(const char *s) {
	if (!s) return NULL;
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

static void add_row(hw_app_pg_result *res, size_t ncols, const char *const *vals) {
	hw_app_pg_row *nr = realloc(res->rows, (res->row_count + 1) * sizeof(*nr));
	if (!nr) return;
	res->rows = nr;
	hw_app_pg_row *row = &res->rows[res->row_count++];
	row->col_count = ncols;
	row->cols = calloc(ncols, sizeof(char *));
	for (size_t i = 0; i < ncols; i++) row->cols[i] = dup_str(vals[i] ? vals[i] : "");
	res->col_count = ncols;
}

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	mock_pg *db = (mock_pg *)impl;
	memset(out, 0, sizeof(*out));
	if (!sql) return -1;

	// DDL / transactions / audit inserts: succeed cleanly.
	if (strncmp(sql, "CREATE ", 7) == 0 || strncmp(sql, "ALTER ", 6) == 0 || strcmp(sql, "BEGIN") == 0 ||
	    strcmp(sql, "COMMIT") == 0 || strcmp(sql, "ROLLBACK") == 0 || strstr(sql, "roblox_account_audit") != NULL) {
		return 0;
	}

	// Credential pepper meta table
	if (strstr(sql, "INSERT INTO roblox_accounts_meta") != NULL) {
		return 0;
	}
	if (strstr(sql, "SELECT val FROM roblox_accounts_meta") != NULL) {
		const char *vals[1] = {"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
		add_row(out, 1, vals);
		return 0;
	}

	// INSERT INTO roblox_accounts ... (signup or guest_create)
	if (strstr(sql, "INSERT INTO roblox_accounts") != NULL) {
		const char *name = (nparams >= 1 && params[0]) ? params[0] : "";
		for (size_t i = 0; i < db->account_count; i++) {
			if (strcmp(db->accounts[i].name, name) == 0) {
				// ON CONFLICT DO NOTHING -> 0 rows returned.
				return 0;
			}
		}
		mock_account *a = &db->accounts[db->account_count++];
		memset(a, 0, sizeof(*a));
		a->id = ++db->next_id;
		snprintf(a->name, sizeof(a->name), "%s", name);
		snprintf(a->salt, sizeof(a->salt), "%s", nparams >= 2 && params[1] ? params[1] : "");
		snprintf(a->hash, sizeof(a->hash), "%s", nparams >= 3 && params[2] ? params[2] : "");
		snprintf(a->display, sizeof(a->display), "%s", nparams >= 4 && params[3] ? params[3] : name);
		a->enabled = 1;
		if (strstr(sql, "is_guest, guest_gender") != NULL) {
			a->is_guest = 1;
			a->guest_gender = (nparams >= 5 && params[4]) ? (int)strtol(params[4], NULL, 10) : 0;
		}
		char id_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, a->id);
		const char *vals[1] = {id_s};
		add_row(out, 1, vals);
		return 0;
	}

	// INSERT INTO roblox_sessions ...
	if (strstr(sql, "INSERT INTO roblox_sessions") != NULL && nparams >= 12) {
		mock_session *s = &db->sessions[db->session_count++];
		memset(s, 0, sizeof(*s));
		snprintf(s->sid, sizeof(s->sid), "%s", params[0]);
		s->account_id = strtoll(params[1], NULL, 10);
		snprintf(s->username, sizeof(s->username), "%s", params[2]);
		snprintf(s->display, sizeof(s->display), "%s", params[3]);
		snprintf(s->token_hash, sizeof(s->token_hash), "%s", params[6]);
		snprintf(s->ua_hash, sizeof(s->ua_hash), "%s", params[8]);
		s->last_refreshed_at = strtoll(params[10], NULL, 10);
		s->expires_at = strtoll(params[11], NULL, 10);
		s->revoked = 0;
		return 0;
	}

	// Session lookup (both handle_get_session and hw_roblox_accounts_lookup_session).
	if (strstr(sql, "FROM roblox_sessions s") != NULL && nparams >= 2) {
		const char *th = params[0];
		int64_t now = strtoll(params[1], NULL, 10);
		for (size_t i = 0; i < db->session_count; i++) {
			mock_session *s = &db->sessions[i];
			if (s->revoked || s->expires_at <= now || strcmp(s->token_hash, th) != 0) continue;
			mock_account *a = NULL;
			for (size_t j = 0; j < db->account_count; j++) {
				if (db->accounts[j].id == s->account_id) {
					a = &db->accounts[j];
					break;
				}
			}
			char aid_s[32], exp_s[32], ref_s[32], gg_s[16];
			snprintf(aid_s, sizeof(aid_s), "%" PRId64, s->account_id);
			snprintf(exp_s, sizeof(exp_s), "%" PRId64, s->expires_at);
			snprintf(ref_s, sizeof(ref_s), "%" PRId64, s->last_refreshed_at);
			snprintf(gg_s, sizeof(gg_s), "%d", a ? a->guest_gender : 0);
			const char *isg = (a && a->is_guest) ? "t" : "f";

			if (strstr(sql, "s.roblox_user_id") != NULL) {
				// handle_get_session: 12 columns
				const char *vals[12] = {s->sid, aid_s, aid_s,      s->username, s->display, "",
				                        exp_s,  ref_s, s->ua_hash, isg,         gg_s,       "f"};
				add_row(out, 12, vals);
			} else {
				// hw_roblox_accounts_lookup_session: 12 columns
				// session_id, account_id, username, display_name, avatar_url, created_at, expires_at, is_admin,
				// ua_hash, is_guest, guest_gender, acct_is_admin
				const char *vals[12] = {s->sid, aid_s, s->username, s->display, "",   ref_s,
				                        exp_s,  "f",   s->ua_hash,  isg,        gg_s, "f"};
				add_row(out, 12, vals);
			}
			return 0;
		}
		return 0;
	}

	// SELECT account for login
	if (strstr(sql, "SELECT account_id, cred_salt, cred_hash") != NULL && nparams >= 1) {
		for (size_t i = 0; i < db->account_count; i++) {
			mock_account *a = &db->accounts[i];
			if (strcmp(a->name, params[0]) == 0) {
				char aid_s[32];
				snprintf(aid_s, sizeof(aid_s), "%" PRId64, a->id);
				const char *vals[10] = {aid_s,   a->salt,
				                        a->hash, "",
				                        "f",     a->enabled ? "t" : "f",
				                        "t",     a->display,
				                        "",      a->is_guest ? "t" : "f"};
				add_row(out, 10, vals);
				return 0;
			}
		}
		return 0;
	}

	// Claim username conflict check
	if (strstr(sql, "SELECT 1 FROM roblox_accounts WHERE account_name = $1 AND account_id <> $2") != NULL &&
	    nparams >= 2) {
		int64_t self_id = strtoll(params[1], NULL, 10);
		for (size_t i = 0; i < db->account_count; i++) {
			if (strcmp(db->accounts[i].name, params[0]) == 0 && db->accounts[i].id != self_id) {
				const char *vals[1] = {"1"};
				add_row(out, 1, vals);
				return 0;
			}
		}
		return 0;
	}

	// Claim UPDATE roblox_accounts SET account_name = $1 ... WHERE account_id = $6 AND is_guest = TRUE
	if (strstr(sql, "UPDATE roblox_accounts SET account_name = $1") != NULL ||
	    (strstr(sql, "UPDATE roblox_accounts") != NULL && strstr(sql, "is_guest = FALSE") != NULL)) {
		int64_t aid = strtoll(params[5], NULL, 10);
		for (size_t i = 0; i < db->account_count; i++) {
			mock_account *a = &db->accounts[i];
			if (a->id == aid && a->is_guest) {
				snprintf(a->name, sizeof(a->name), "%s", params[0]);
				snprintf(a->salt, sizeof(a->salt), "%s", params[1]);
				snprintf(a->hash, sizeof(a->hash), "%s", params[2]);
				snprintf(a->display, sizeof(a->display), "%s", params[3]);
				a->is_guest = 0;
				char aid_s[32];
				snprintf(aid_s, sizeof(aid_s), "%" PRId64, a->id);
				const char *vals[1] = {aid_s};
				add_row(out, 1, vals);
				return 0;
			}
		}
		return 0;
	}

	// Claim UPDATE roblox_sessions SET username = $1, display_name = $2 ...
	if (strstr(sql, "UPDATE roblox_sessions") != NULL && strstr(sql, "SET username = $1") != NULL && nparams >= 4) {
		int64_t aid = strtoll(params[3], NULL, 10);
		for (size_t i = 0; i < db->session_count; i++) {
			if (db->sessions[i].account_id == aid && !db->sessions[i].revoked) {
				snprintf(db->sessions[i].username, sizeof(db->sessions[i].username), "%s", params[0]);
				snprintf(db->sessions[i].display, sizeof(db->sessions[i].display), "%s", params[1]);
			}
		}
		return 0;
	}

	// Logout UPDATE roblox_sessions SET revoked_at = $1 WHERE token_hash = $2
	if (strstr(sql, "UPDATE roblox_sessions SET revoked_at") != NULL && nparams >= 2) {
		for (size_t i = 0; i < db->session_count; i++) {
			if (!db->sessions[i].revoked && strcmp(db->sessions[i].token_hash, params[1]) == 0) {
				db->sessions[i].revoked = 1;
				char aid_s[32];
				snprintf(aid_s, sizeof(aid_s), "%" PRId64, db->sessions[i].account_id);
				const char *vals[2] = {aid_s, db->sessions[i].sid};
				add_row(out, 2, vals);
				return 0;
			}
		}
		return 0;
	}

	return 0;
}

static const hw_app_pg_ops k_mock_pg_ops = {
    .exec_params = mock_pg_exec,
};

static int64_t mock_wall_sec(void *ud) {
	return *(int64_t *)ud;
}

static int dispatch(const hw_app_registry *reg, const char *method, const char *path, const char *body,
                    const char *cookie_hdr, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.client_ip = "127.0.0.1";
	hw_app_header hdrs[2];
	size_t nh = 0;
	hdrs[nh].name = "User-Agent";
	hdrs[nh].value = "RobloxAuthTest/1.0";
	nh++;
	if (cookie_hdr && cookie_hdr[0]) {
		hdrs[nh].name = "Cookie";
		hdrs[nh].value = cookie_hdr;
		nh++;
	}
	req.headers = hdrs;
	req.header_count = nh;
	if (body) {
		req.body = (const uint8_t *)body;
		req.body_len = strlen(body);
	}
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static int extract_set_cookie_token(const hw_app_http_resp *resp, char *out, size_t cap) {
	const char *prefix = "Set-Cookie: " HW_ROBLOX_SESSION_COOKIE "=";
	size_t plen = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncmp(resp->extra_headers[i], prefix, plen) == 0) {
			const char *v = resp->extra_headers[i] + plen;
			const char *semi = strchr(v, ';');
			size_t len = semi ? (size_t)(semi - v) : strlen(v);
			if (len >= cap) return 0;
			memcpy(out, v, len);
			out[len] = '\0';
			return 1;
		}
	}
	return 0;
}

static hw_app_registry *make_accounts_registry(mock_pg *db, hw_app_pg_pool *pool, int64_t *clock_s) {
	memset(db, 0, sizeof(*db));
	db->next_id = 1000;
	pool->ops = &k_mock_pg_ops;
	pool->impl = db;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = pool;
	host.wall_sec = mock_wall_sec;
	host.clock_ud = clock_s;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_accounts_v1(), &host, err, sizeof(err)), 0);
	return reg;
}

// ---- Tests ------------------------------------------------------------------------------------

static void guest_create_me_write_gate_claim_and_logout(void) {
	mock_pg db;
	hw_app_pg_pool pool;
	int64_t now = (int64_t)time(NULL);
	hw_app_registry *reg = make_accounts_registry(&db, &pool, &now);

	// 1. Unauthenticated GET /roblox/account/me -> 401 with Roblox errors[] envelope.
	hw_app_http_resp resp;
	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	CHECK(hw_test_json_valid((const char *)resp.body), "401 JSON valid");
	CHECK(strstr((const char *)resp.body, "\"errors\":[{\"code\":0") != NULL, "401 has Roblox errors[] envelope");
	hw_app_http_resp_free(&resp);

	// 2. POST /roblox/account/guest -> 200, sets hw_roblox_sid cookie, returns guest shape.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/guest", "{\"gender\":\"boy\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "guest JSON valid");
	CHECK(strstr((const char *)resp.body, "\"authenticated\":false") != NULL, "guest authenticated=false");
	CHECK(strstr((const char *)resp.body, "\"isGuest\":true") != NULL, "guest isGuest=true");
	CHECK(strstr((const char *)resp.body, "\"username\":\"Guest ") != NULL, "guest username");
	CHECK(strstr((const char *)resp.body, "\"userId\":\"") != NULL, "guest userId");
	CHECK(strstr((const char *)resp.body, "\"avatar\":{") != NULL, "guest avatar object");
	char token[128] = "";
	CHECK(extract_set_cookie_token(&resp, token, sizeof(token)) && token[0] != '\0', "hw_roblox_sid issued");
	hw_app_http_resp_free(&resp);

	char cookie[192];
	snprintf(cookie, sizeof(cookie), "%s=%s", HW_ROBLOX_SESSION_COOKIE, token);

	// 3. GET /roblox/account/me with guest cookie -> 200 guest shape.
	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, cookie, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"isGuest\":true") != NULL, "me isGuest=true");
	CHECK(strstr((const char *)resp.body, "\"canTransact\":false") != NULL, "me canTransact=false");
	hw_app_http_resp_free(&resp);

	// 4. Guest write to PATCH /roblox/account/me -> 403 claim_required.
	CHECK_EQ(dispatch(reg, "PATCH", "/roblox/account/me", "{\"bio\":\"hi\"}", cookie, &resp), 1);
	CHECK_EQ(resp.status, 403);
	CHECK(strstr((const char *)resp.body, "\"error\":\"claim_required\"") != NULL,
	      "guest write blocked claim_required");
	CHECK(strstr((const char *)resp.body, "\"code\":\"GUEST_ACCOUNT_UNCLAIMED\"") != NULL, "guest write error code");
	hw_app_http_resp_free(&resp);

	// 5. Claim with invalid username (leading underscore) -> 400 with exact Roblox rule message.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/claim", "{\"username\":\"_bad\",\"password\":\"StrongPass99\"}",
	                  cookie, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	CHECK(strstr((const char *)resp.body, "Cannot start or end with _") != NULL, "leading underscore rejected");
	hw_app_http_resp_free(&resp);

	// 6. Claim with weak password -> 400.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/claim", "{\"username\":\"TestPlayer_1\",\"password\":\"password\"}",
	                  cookie, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	CHECK(strstr((const char *)resp.body, "more complex password") != NULL, "weak password rejected");
	hw_app_http_resp_free(&resp);

	// 7. Claim with valid username/password -> 200 authenticated=true, isGuest=false.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/claim",
	                  "{\"username\":\"TestPlayer_1\",\"password\":\"StrongPass99!\"}", cookie, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "claim JSON valid");
	CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "claimed authenticated=true");
	CHECK(strstr((const char *)resp.body, "\"isGuest\":false") != NULL, "claimed isGuest=false");
	CHECK(strstr((const char *)resp.body, "\"username\":\"TestPlayer_1\"") != NULL, "claimed username");
	CHECK(strstr((const char *)resp.body, "\"avatar\":{\"thumbnailUrl\":\"\"}") != NULL, "claimed avatar field");
	hw_app_http_resp_free(&resp);

	// 8. Refresh GET /roblox/account/me after claim -> returns claimed account.
	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, cookie, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "me after claim authenticated=true");
	CHECK(strstr((const char *)resp.body, "\"isGuest\":false") != NULL, "me after claim isGuest=false");
	CHECK(strstr((const char *)resp.body, "\"username\":\"TestPlayer_1\"") != NULL, "me after claim username");
	hw_app_http_resp_free(&resp);

	// 9. POST /roblox/account/logout -> 204, clears cookie, subsequent /me -> 401.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/logout", NULL, cookie, &resp), 1);
	CHECK_EQ(resp.status, 204);
	char cleared[32] = "nonempty";
	CHECK(extract_set_cookie_token(&resp, cleared, sizeof(cleared)) && cleared[0] == '\0', "cookie cleared");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, cookie, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void signup_and_login_validation_rules(void) {
	mock_pg db;
	hw_app_pg_pool pool;
	int64_t now = (int64_t)time(NULL);
	hw_app_registry *reg = make_accounts_registry(&db, &pool, &now);

	hw_app_http_resp resp;
	// Username too short (< 3)
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup", "{\"username\":\"ab\",\"password\":\"ValidPass123\"}",
	                  NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	CHECK(strstr((const char *)resp.body, "3 to 20 characters") != NULL, "short username error");
	hw_app_http_resp_free(&resp);

	// Username with two underscores
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup", "{\"username\":\"a_b_c\",\"password\":\"ValidPass123\"}",
	                  NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	CHECK(strstr((const char *)resp.body, "at most one _") != NULL, "multi underscore error");
	hw_app_http_resp_free(&resp);

	// Password same as username
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup",
	                  "{\"username\":\"SameName99\",\"password\":\"SameName99\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 400);
	CHECK(strstr((const char *)resp.body, "same as your username") != NULL, "password==username rejected");
	hw_app_http_resp_free(&resp);

	// Valid signup -> 201
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup",
	                  "{\"username\":\"Builder_99\",\"password\":\"BuildPass!42\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "signup authenticated=true");
	CHECK(strstr((const char *)resp.body, "\"username\":\"Builder_99\"") != NULL, "signup username");
	hw_app_http_resp_free(&resp);

	// Duplicate signup -> 409
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup",
	                  "{\"username\":\"Builder_99\",\"password\":\"BuildPass!42\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 409);
	CHECK(strstr((const char *)resp.body, "already in use") != NULL, "duplicate username 409");
	hw_app_http_resp_free(&resp);

	// Wrong password login -> 401 with Roblox message + errors[]
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/login",
	                  "{\"username\":\"Builder_99\",\"password\":\"WrongPass!99\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 401);
	CHECK(strstr((const char *)resp.body, "Incorrect username or password") != NULL, "wrong pw message");
	CHECK(strstr((const char *)resp.body, "\"errors\":[{\"code\":1") != NULL, "wrong pw errors[]");
	hw_app_http_resp_free(&resp);

	// Valid login using username/password keys -> 200
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/login",
	                  "{\"username\":\"Builder_99\",\"password\":\"BuildPass!42\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "login authenticated=true");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static int extract_json_field(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return 0;
	char pat[64];
	int pn = snprintf(pat, sizeof(pat), "\"%s\":\"", key);
	if (pn <= 0 || (size_t)pn >= sizeof(pat)) return 0;
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p += pn;
	size_t n = 0;
	while (*p && *p != '"' && n + 1 < cap) out[n++] = *p++;
	if (*p != '"') return 0;
	out[n] = '\0';
	return 1;
}

static void quick_signin_create_approve_redeem_and_edge_cases(void) {
	mock_pg db;
	hw_app_pg_pool pool;
	int64_t now = (int64_t)time(NULL);
	hw_app_registry *reg = make_accounts_registry(&db, &pool, &now);

	// Sign up a real claimed account and create a guest account.
	hw_app_http_resp resp;
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup",
	                  "{\"username\":\"QuickUser_1\",\"password\":\"StrongPass!42\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	char user_tok[128] = "";
	CHECK(extract_set_cookie_token(&resp, user_tok, sizeof(user_tok)) && user_tok[0] != '\0', "user token issued");
	hw_app_http_resp_free(&resp);
	char user_cookie[192];
	snprintf(user_cookie, sizeof(user_cookie), "%s=%s", HW_ROBLOX_SESSION_COOKIE, user_tok);

	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/guest", "{\"gender\":\"classic\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char guest_tok[128] = "";
	CHECK(extract_set_cookie_token(&resp, guest_tok, sizeof(guest_tok)) && guest_tok[0] != '\0', "guest token issued");
	hw_app_http_resp_free(&resp);
	char guest_cookie[192];
	snprintf(guest_cookie, sizeof(guest_cookie), "%s=%s", HW_ROBLOX_SESSION_COOKIE, guest_tok);

	// 1. Create pairing code
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/create", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "create JSON valid");
	CHECK(strstr((const char *)resp.body, "\"status\":\"Created\"") != NULL, "status Created");
	CHECK(strstr((const char *)resp.body, "\"ttlSeconds\":300") != NULL, "ttl 300");
	char code[16] = "", display_code[16] = "", priv_key[64] = "";
	CHECK(extract_json_field((const char *)resp.body, "code", code, sizeof(code)) && strlen(code) == 6, "6-char code");
	CHECK(extract_json_field((const char *)resp.body, "displayCode", display_code, sizeof(display_code)) &&
	          display_code[3] == '-',
	      "displayCode formatted XXX-XXX");
	CHECK(extract_json_field((const char *)resp.body, "privateKey", priv_key, sizeof(priv_key)) &&
	          strlen(priv_key) == 32,
	      "32-hex privateKey");
	hw_app_http_resp_free(&resp);

	char status_body[256];
	snprintf(status_body, sizeof(status_body), "{\"code\":\"%s\",\"privateKey\":\"%s\"}", code, priv_key);
	char approve_body[128];
	snprintf(approve_body, sizeof(approve_body), "{\"code\":\"%s\"}", display_code);

	// 2. Status is Created
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/status", status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"Created\"") != NULL, "status poll Created");
	hw_app_http_resp_free(&resp);

	// 3. Status with wrong privateKey -> CodeInvalid
	char bad_status_body[256];
	snprintf(bad_status_body, sizeof(bad_status_body), "{\"code\":\"%s\",\"privateKey\":\"deadbeef\"}", code);
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/status", bad_status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"CodeInvalid\"") != NULL, "bad key CodeInvalid");
	hw_app_http_resp_free(&resp);

	// 4. Redeem before approval -> 409
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/redeem", status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	// 5. Approve unauthenticated -> 401; guest -> 403
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/approve", approve_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/approve", approve_body, guest_cookie, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// 6. Approve with signed-in account (using display code with dash) -> 200 Validated
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/approve", approve_body, user_cookie, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"Validated\"") != NULL, "approve Validated");
	hw_app_http_resp_free(&resp);

	// 7. Status poll -> Validated
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/status", status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"Validated\"") != NULL, "status poll Validated");
	hw_app_http_resp_free(&resp);

	// 8. Redeem -> 200, sets hw_roblox_sid, returns user
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/redeem", status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "redeem JSON valid");
	CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "redeem ok:true");
	CHECK(strstr((const char *)resp.body, "\"username\":\"QuickUser_1\"") != NULL, "redeem username");
	char new_tok[128] = "";
	CHECK(extract_set_cookie_token(&resp, new_tok, sizeof(new_tok)) && new_tok[0] != '\0', "redeem cookie issued");
	hw_app_http_resp_free(&resp);

	// 9. New cookie works on /roblox/account/me
	char new_cookie[192];
	snprintf(new_cookie, sizeof(new_cookie), "%s=%s", HW_ROBLOX_SESSION_COOKIE, new_tok);
	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, new_cookie, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"username\":\"QuickUser_1\"") != NULL, "redeemed session valid");
	hw_app_http_resp_free(&resp);

	// 10. Second redeem rejected (single-use)
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/redeem", status_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 11. Expiration test + /v1/login/* aliases
	CHECK_EQ(dispatch(reg, "POST", "/v1/login/create", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char code2[16] = "", priv2[64] = "";
	CHECK(extract_json_field((const char *)resp.body, "code", code2, sizeof(code2)), "v1 code");
	CHECK(extract_json_field((const char *)resp.body, "privateKey", priv2, sizeof(priv2)), "v1 priv");
	hw_app_http_resp_free(&resp);

	char body2[256];
	snprintf(body2, sizeof(body2), "{\"code\":\"%s\",\"privateKey\":\"%s\"}", code2, priv2);
	now += 301;
	CHECK_EQ(dispatch(reg, "POST", "/v1/login/status", body2, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"CodeExpired\"") != NULL, "expired status");
	hw_app_http_resp_free(&resp);

	// 12. Cancel flow + enterCode/confirm alias
	CHECK_EQ(dispatch(reg, "POST", "/v1/login/create", NULL, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char code3[16] = "", priv3[64] = "";
	CHECK(extract_json_field((const char *)resp.body, "code", code3, sizeof(code3)), "code3");
	CHECK(extract_json_field((const char *)resp.body, "privateKey", priv3, sizeof(priv3)), "priv3");
	hw_app_http_resp_free(&resp);

	char body3[256];
	snprintf(body3, sizeof(body3), "{\"code\":\"%s\",\"privateKey\":\"%s\"}", code3, priv3);
	CHECK_EQ(dispatch(reg, "POST", "/v1/login/cancel", body3, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"Cancelled\"") != NULL, "cancel ok");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "POST", "/v1/login/enterCode", body3, user_cookie, &resp), 1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "POST", "/v1/login/redeem", body3, NULL, &resp), 1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	// 13. Invalid code lookup
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/quick-login/status",
	                  "{\"code\":\"ZZZZZZ\",\"privateKey\":\"00000000000000000000000000000000\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"status\":\"CodeInvalid\"") != NULL, "unknown CodeInvalid");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void otp_send_validate_resend_and_edge_cases(void) {
	mock_pg db;
	hw_app_pg_pool pool;
	int64_t now = (int64_t)time(NULL);
	hw_app_registry *reg = make_accounts_registry(&db, &pool, &now);

	hw_app_http_resp resp;
	// Create a real account and a guest account.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/signup",
	                  "{\"username\":\"OtpPlayer_1\",\"password\":\"StrongPass!42\"}", NULL, &resp),
	         1);
	CHECK_EQ(resp.status, 201);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/guest", "{\"gender\":\"classic\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char guest_user[64] = "";
	CHECK(extract_json_field((const char *)resp.body, "username", guest_user, sizeof(guest_user)), "guest username");
	hw_app_http_resp_free(&resp);

	// 1. Metadata path must pass through (return 0) so roblox_api_compat serves it.
	CHECK_EQ(dispatch(reg, "GET", "/otp-service/v1/metadata", NULL, NULL, &resp), 0);
	hw_app_http_resp_free(&resp);

	// 2. Empty identifier -> 400.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/send", "{\"contactValue\":\"   \"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 3. Unknown account -> 404.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/send", "{\"contactValue\":\"nobody_here\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 4. Guest account cannot use OTP -> 404.
	char guest_send[128];
	snprintf(guest_send, sizeof(guest_send), "{\"username\":\"%s\"}", guest_user);
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/send", guest_send, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 5. Valid send -> 200, local delivery, 6-digit numeric code, 32-hex otpSessionToken.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/send", "{\"contactValue\":\"OtpPlayer_1\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "otp send JSON valid");
	CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "otp send ok:true");
	CHECK(strstr((const char *)resp.body, "\"delivery\":\"local\"") != NULL, "otp delivery local");
	CHECK(strstr((const char *)resp.body, "\"ttlSeconds\":300") != NULL, "otp ttl 300");
	char tok[64] = "", code[16] = "";
	CHECK(extract_json_field((const char *)resp.body, "otpSessionToken", tok, sizeof(tok)) && strlen(tok) == 32,
	      "otpSessionToken 32 hex");
	CHECK(extract_json_field((const char *)resp.body, "code", code, sizeof(code)) && strlen(code) == 6,
	      "otp 6-digit code");
	hw_app_http_resp_free(&resp);

	// 6. Resend rotates code and keeps token valid.
	char resend_body[128];
	snprintf(resend_body, sizeof(resend_body), "{\"otpSessionToken\":\"%s\"}", tok);
	CHECK_EQ(dispatch(reg, "POST", "/otp-service/v1/resendCode", resend_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char code2[16] = "";
	CHECK(extract_json_field((const char *)resp.body, "code", code2, sizeof(code2)) && strlen(code2) == 6,
	      "resent 6-digit code");
	hw_app_http_resp_free(&resp);

	// 7. Wrong code -> 401 with remaining attempts.
	char wrong_body[192];
	snprintf(wrong_body, sizeof(wrong_body), "{\"otpSessionToken\":\"%s\",\"passCode\":\"%s\"}", tok,
	         strcmp(code2, "000000") == 0 ? "111111" : "000000");
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", wrong_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 401);
	CHECK(strstr((const char *)resp.body, "4 attempts remaining") != NULL, "4 attempts left");
	hw_app_http_resp_free(&resp);

	// 8. Correct code -> 200, sets hw_roblox_sid cookie, returns user.
	char ok_body[192];
	snprintf(ok_body, sizeof(ok_body), "{\"otpSessionToken\":\"%s\",\"code\":\"%s\"}", tok, code2);
	CHECK_EQ(dispatch(reg, "POST", "/otp-service/v1/validateCode", ok_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "otp validate JSON valid");
	CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "otp authenticated:true");
	CHECK(strstr((const char *)resp.body, "\"username\":\"OtpPlayer_1\"") != NULL, "otp username");
	char sid_tok[128] = "";
	CHECK(extract_set_cookie_token(&resp, sid_tok, sizeof(sid_tok)) && sid_tok[0] != '\0', "otp cookie issued");
	hw_app_http_resp_free(&resp);

	// 9. Issued cookie authenticates /roblox/account/me.
	char cookie[192];
	snprintf(cookie, sizeof(cookie), "%s=%s", HW_ROBLOX_SESSION_COOKIE, sid_tok);
	CHECK_EQ(dispatch(reg, "GET", "/roblox/account/me", NULL, cookie, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"username\":\"OtpPlayer_1\"") != NULL, "otp session /me valid");
	hw_app_http_resp_free(&resp);

	// 10. Single-use consume: replay returns 404.
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", ok_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 11. 5 failed attempts locks out / invalidates token (429 then 404).
	CHECK_EQ(dispatch(reg, "POST", "/otp-service/v1/sendCodeForUser", "{\"email\":\"OtpPlayer_1\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char tok2[64] = "", code3[16] = "";
	CHECK(extract_json_field((const char *)resp.body, "otpSessionToken", tok2, sizeof(tok2)), "tok2");
	CHECK(extract_json_field((const char *)resp.body, "code", code3, sizeof(code3)), "code3");
	hw_app_http_resp_free(&resp);

	snprintf(wrong_body, sizeof(wrong_body), "{\"otpSessionToken\":\"%s\",\"passCode\":\"%s\"}", tok2,
	         strcmp(code3, "000000") == 0 ? "111111" : "000000");
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", wrong_body, NULL, &resp), 1);
		CHECK_EQ(resp.status, 401);
		hw_app_http_resp_free(&resp);
	}
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", wrong_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 429);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", wrong_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 12. Expiration test (> 300s).
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/send", "{\"username\":\"OtpPlayer_1\"}", NULL, &resp), 1);
	CHECK_EQ(resp.status, 200);
	char tok3[64] = "", code4[16] = "";
	CHECK(extract_json_field((const char *)resp.body, "otpSessionToken", tok3, sizeof(tok3)), "tok3");
	CHECK(extract_json_field((const char *)resp.body, "code", code4, sizeof(code4)), "code4");
	hw_app_http_resp_free(&resp);

	now += 301;
	char exp_body[192];
	snprintf(exp_body, sizeof(exp_body), "{\"otpSessionToken\":\"%s\",\"passCode\":\"%s\"}", tok3, code4);
	CHECK_EQ(dispatch(reg, "POST", "/roblox/account/otp/validate", exp_body, NULL, &resp), 1);
	CHECK_EQ(resp.status, 410);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

int main(void) {
	RUN(guest_create_me_write_gate_claim_and_logout);
	RUN(signup_and_login_validation_rules);
	RUN(quick_signin_create_approve_redeem_and_edge_cases);
	RUN(otp_send_validate_resend_and_edge_cases);
	return 0;
}
