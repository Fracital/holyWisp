/*
 * tests/test_js_host.c - Tests for hw_js_host_v1 (SSRF-hardened fetch/XHR backend,
 * native C11 CSPRNG/SHA-256/HMAC-SHA256, and same-address-space KrunkNative RPC dispatch).
 */
#include "holywisp/js_runtime.h"

#include "server/js_host.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static int mock_krunk_lobby_handler(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                                    size_t *out_len, char *err, size_t err_cap, void *ud) {
	(void)arg;
	(void)arg_len;
	(void)err;
	(void)err_cap;
	const char *tag = (const char *)ud;
	int n = snprintf((char *)out, out_cap, "{\"op\":\"%s\",\"tag\":\"%s\",\"players\":12}", op, tag);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	*out_len = (size_t)n;
	return 0;
}

static void test_krunk_same_address_space_rpc(void) {
	hw_js_host_ctx *h = hw_js_host_new(NULL, NULL, 0);
	CHECK(h != NULL, "hw_js_host_new");
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);
	CHECK(vt != NULL && vt->abi_version == HW_JS_RUNTIME_ABI_VERSION, "valid vtable");

	CHECK_EQ(hw_krunk_host_register("lobby.", mock_krunk_lobby_handler, (void *)"in-mem"), 0);

	uint8_t out[256] = {0};
	size_t out_len = 0;
	char err[128] = "";
	CHECK_EQ(vt->krunk_call(vt->host_ctx, "lobby.list", NULL, 0, out, sizeof(out), &out_len, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out, "\"op\":\"lobby.list\"") != NULL, "krunk_call matched prefix");
	CHECK(strstr((const char *)out, "\"tag\":\"in-mem\"") != NULL, "krunk_call passed userdata");

	CHECK_EQ(vt->krunk_call(vt->host_ctx, "unknown.op", NULL, 0, out, sizeof(out), &out_len, err, sizeof(err)), -1);
	// Simulate SIGHUP reload: new instance registers the same fn with new ud before old instance unregisters.
	CHECK_EQ(hw_krunk_host_register("lobby.", mock_krunk_lobby_handler, (void *)"reloaded"), 0);
	CHECK_EQ(hw_krunk_host_unregister("lobby.", mock_krunk_lobby_handler), 1);
	out_len = 0;
	memset(out, 0, sizeof(out));
	CHECK_EQ(vt->krunk_call(vt->host_ctx, "lobby.list", NULL, 0, out, sizeof(out), &out_len, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out, "\"tag\":\"reloaded\"") != NULL, "krunk_call kept reloaded slot after old destroy");
	CHECK_EQ(hw_krunk_host_unregister("lobby.", mock_krunk_lobby_handler), 1);
	CHECK_EQ(hw_krunk_host_unregister("lobby.", mock_krunk_lobby_handler), 0);
	CHECK_EQ(vt->krunk_call(vt->host_ctx, "lobby.list", NULL, 0, out, sizeof(out), &out_len, err, sizeof(err)), -1);
	// Repeated register/unregister cycles must reuse slots instead of exhausting HW_KRUNK_MAX_RPC (32).
	for (int i = 0; i < 40; i++) {
		CHECK_EQ(hw_krunk_host_register("lobby.", mock_krunk_lobby_handler, (void *)"reloaded"), 0);
		CHECK_EQ(hw_krunk_host_unregister("lobby.", mock_krunk_lobby_handler), 1);
	}
	hw_js_host_free(h);
}

static void test_crypto_hmac_and_random(void) {
	hw_js_host_ctx *h = hw_js_host_new(NULL, NULL, 0);
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);

	uint8_t rnd[32] = {0};
	CHECK_EQ(vt->crypto_random(rnd, sizeof(rnd)), 0);
	int nonzero = 0;
	for (size_t i = 0; i < sizeof(rnd); i++) {
		if (rnd[i] != 0) nonzero = 1;
	}
	CHECK_EQ(nonzero, 1);

	// RFC 4231 test vector #2: HMAC-SHA256("Jefe", "what do ya want for nothing?")
	uint8_t mac[32] = {0};
	vt->crypto_hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, mac);
	char hex[65];
	static const char hx[] = "0123456789abcdef";
	for (int i = 0; i < 32; i++) {
		hex[i * 2] = hx[(mac[i] >> 4) & 0xf];
		hex[i * 2 + 1] = hx[mac[i] & 0xf];
	}
	hex[64] = '\0';
	CHECK_STR(hex, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

	// AES-256-GCM round-trip + tag tamper rejection (used by admin-mfa-crypto.ts & coinflip seed sealing).
	uint8_t key32[32], iv12[12], ct[32], pt_out[32], tag[16];
	memset(key32, 0x42, sizeof(key32));
	memset(iv12, 0x11, sizeof(iv12));
	const char *secret_seed = "coinflip-server-seed-v1";
	size_t slen = strlen(secret_seed);
	CHECK_EQ(vt->crypto_aes_256_gcm_encrypt(key32, iv12, (const uint8_t *)"aad", 3, (const uint8_t *)secret_seed, slen,
	                                        ct, tag),
	         0);
	CHECK_EQ(vt->crypto_aes_256_gcm_decrypt(key32, iv12, (const uint8_t *)"aad", 3, ct, slen, tag, pt_out), 0);
	CHECK_EQ(vt->crypto_timing_safe_equal(pt_out, secret_seed, slen), 1);
	tag[0] ^= 0xffu;
	CHECK_EQ(vt->crypto_aes_256_gcm_decrypt(key32, iv12, (const uint8_t *)"aad", 3, ct, slen, tag, pt_out), -1);

	// HMAC-SHA1 (TURN credentials) & SHA-512 / HMAC-SHA512 (BIP32 / gateway).
	uint8_t h1[20], h512[64];
	vt->crypto_hmac_sha1("key", 3, "turn-user", 9, h1);
	CHECK_EQ(vt->crypto_sha512("abc", 3, h512), 0);
	CHECK_EQ(vt->crypto_hmac_sha512("key", 3, "msg", 3, h512), 0);

	hw_js_host_free(h);
}

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	(void)nparams;
	(void)params;
	const char *role = (const char *)impl;
	out->row_count = 1;
	out->col_count = 2;
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	out->rows[0].col_count = 2;
	out->rows[0].cols = calloc(2, sizeof(char *));
	out->rows[0].cols[0] = strdup(role);
	out->rows[0].cols[1] = strdup(sql);
	return 0;
}

static void test_pg_role_isolation_and_pinned_tx(void) {
	hw_app_pg_ops ops;
	memset(&ops, 0, sizeof(ops));
	ops.exec_params = mock_pg_exec;
	hw_app_pg_pool api_pool = {.impl = (void *)"api", .ops = &ops, .owns_impl = 0};
	hw_app_pg_pool fair_pool = {.impl = (void *)"fairness", .ops = &ops, .owns_impl = 0};

	hw_js_host_ctx *h = hw_js_host_new(NULL, &api_pool, 0);
	CHECK_EQ(hw_js_host_add_pg_pool(h, "api", &api_pool), 0);
	CHECK_EQ(hw_js_host_add_pg_pool(h, "fairness", &fair_pool), 0);
	// Pin isolate strictly to "api" role: queries to "fairness" MUST fail closed!
	hw_js_host_set_allowed_pg_role(h, "api");

	const hw_js_host_v1 *vt = hw_js_host_vtable(h);
	char json[256] = "", err[128] = "";
	size_t jlen = 0;
	CHECK_EQ(vt->pg_query_role_json(vt->host_ctx, "fairness", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err,
	                                sizeof(err)),
	         -1);
	CHECK_EQ(
	    vt->pg_query_role_json(vt->host_ctx, "api", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)),
	    0);
	CHECK(strstr(json, "\"api\"") != NULL, "api pool queried");

	// Pinned transaction lifecycle (BEGIN SERIALIZABLE -> SAVEPOINT -> COMMIT)
	uint64_t tx_id = 0;
	CHECK_EQ(vt->pg_tx_begin(vt->host_ctx, "api", "serializable", &tx_id, err, sizeof(err)), 0);
	CHECK(tx_id > 0, "tx_id assigned");
	CHECK_EQ(vt->pg_tx_query_json(vt->host_ctx, tx_id, "SAVEPOINT sp1", 0, NULL, json, sizeof(json), &jlen, err,
	                              sizeof(err)),
	         0);
	CHECK_EQ(vt->pg_tx_commit(vt->host_ctx, tx_id, err, sizeof(err)), 0);
	// Re-using a committed tx_id fails cleanly.
	CHECK_EQ(
	    vt->pg_tx_query_json(vt->host_ctx, tx_id, "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)),
	    -1);

	hw_js_host_free(h);
}

static void *mini_http_server(void *arg) {
	int lfd = *(int *)arg;
	int cfd = accept(lfd, NULL, NULL);
	if (cfd >= 0) {
		char buf[1024];
		(void)recv(cfd, buf, sizeof(buf), 0);
		const char *resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\n"
		                   "Connection: close\r\n\r\n{\"ok\":true}";
		(void)send(cfd, resp, strlen(resp), 0);
		close(cfd);
	}
	return NULL;
}

static void test_http_fetch_and_ssrf_block(void) {
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket");
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = 0;
	CHECK_EQ(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)), 0);
	socklen_t sl = sizeof(sa);
	CHECK_EQ(getsockname(lfd, (struct sockaddr *)&sa, &sl), 0);
	CHECK_EQ(listen(lfd, 4), 0);
	uint16_t port = ntohs(sa.sin_port);

	char url[128];
	snprintf(url, sizeof(url), "http://127.0.0.1:%u/ping", (unsigned)port);

	// 1. Default production host blocks loopback (SSRF defense).
	hw_js_host_ctx *h_prod = hw_js_host_new(NULL, NULL, 0);
	const hw_js_host_v1 *vt_prod = hw_js_host_vtable(h_prod);
	hw_js_fetch_req freq;
	memset(&freq, 0, sizeof(freq));
	freq.method = "GET";
	freq.url = url;
	hw_js_response resp;
	hw_js_response_init(&resp);
	char err[128] = "";
	CHECK_EQ(vt_prod->http_fetch(vt_prod->host_ctx, &freq, &resp, err, sizeof(err)), -1);
	hw_js_response_free(&resp);
	hw_js_host_free(h_prod);

	// 2. Loopback-allowed dev host succeeds and reads response body.
	pthread_t thr;
	CHECK_EQ(pthread_create(&thr, NULL, mini_http_server, &lfd), 0);
	hw_js_host_ctx *h_dev = hw_js_host_new(NULL, NULL, 1);
	const hw_js_host_v1 *vt_dev = hw_js_host_vtable(h_dev);
	hw_js_response_init(&resp);
	CHECK_EQ(vt_dev->http_fetch(vt_dev->host_ctx, &freq, &resp, err, sizeof(err)), 0);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body_len == 11 && memcmp(resp.body, "{\"ok\":true}", 11) == 0, "fetch body matches");
	hw_js_response_free(&resp);
	hw_js_host_free(h_dev);
	pthread_join(thr, NULL);
	close(lfd);
}

static int mock_redis_cmd_json(void *impl, int argc, const char *const *argv, const size_t *lens, char *out_json,
                               size_t out_cap, size_t *out_len) {
	(void)impl;
	(void)lens;
	if (argc >= 1 && strcmp(argv[0], "SET") == 0) {
		int n = snprintf(out_json, out_cap, "\"OK\"");
		if (out_len) *out_len = (size_t)n;
		return 0;
	}
	if (argc >= 1 && strcmp(argv[0], "INCR") == 0) {
		int n = snprintf(out_json, out_cap, "7");
		if (out_len) *out_len = (size_t)n;
		return 0;
	}
	if (argc >= 1 && strcmp(argv[0], "EVAL") == 0) {
		int n = snprintf(out_json, out_cap, "[\"lua-ok\",\"%s\"]", argc >= 4 ? argv[3] : "");
		if (out_len) *out_len = (size_t)n;
		return 0;
	}
	int n = snprintf(out_json, out_cap, "[\"%s\"]", argc >= 1 ? argv[0] : "");
	if (out_len) *out_len = (size_t)n;
	return 0;
}

static void test_redis_extensions_and_ws_ssrf(void) {
	hw_app_redis_ops rops;
	memset(&rops, 0, sizeof(rops));
	rops.cmd_json = mock_redis_cmd_json;
	hw_app_redis rpool = {.impl = NULL, .ops = &rops, .owns_impl = 0};

	hw_js_host_ctx *h = hw_js_host_new(&rpool, NULL, 0);
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);
	char out[256] = "";
	size_t olen = 0;

	const char *keys[1] = {"world:session:u1"};
	const char *args[1] = {"seq42"};
	// Shared Redis hard-denies Lua eval and global scan for cross-site isolation.
	CHECK_EQ(vt->redis_eval(vt->host_ctx, "return {KEYS[1]}", 1, keys, 1, args, out, sizeof(out), &olen), -1);
	CHECK_EQ(vt->redis_set_nx(vt->host_ctx, "lock:roulette", "n1", 2, 5000), 1);
	CHECK_EQ(vt->redis_getdel(vt->host_ctx, "jti:123", out, sizeof(out), &olen), 0);
	CHECK_EQ(vt->redis_mget(vt->host_ctx, 1, keys, out, sizeof(out), &olen), 0);
	CHECK_EQ(vt->redis_scan(vt->host_ctx, "0", "world:position:*", 50, out, sizeof(out), &olen), -1);
	int64_t iv = 0;
	CHECK_EQ(vt->redis_incr(vt->host_ctx, "rl:u1", &iv), 0);
	CHECK_EQ(iv, 7);
	CHECK_EQ(vt->redis_expire(vt->host_ctx, "rl:u1", 60), 0);

	// Outbound ws_connect blocks loopback when allow_loopback_fetch == 0 (SSRF defense).
	uint64_t wsid = 0;
	char err[128] = "";
	CHECK_EQ(vt->ws_connect(vt->host_ctx, "ws://127.0.0.1:9999/ws", NULL, 0, NULL, NULL, &wsid, err, sizeof(err)), -1);
	hw_js_host_free(h);
}

typedef struct pinned_pg_mock {
	int acquired;
	int released;
	int conn_queries;
	int last_had_rollback;
	void *expected_conn;
} pinned_pg_mock;

static void *mock_acquire_conn(void *impl) {
	pinned_pg_mock *m = (pinned_pg_mock *)impl;
	m->acquired++;
	return m->expected_conn;
}

static void mock_release_conn(void *impl, void *conn) {
	pinned_pg_mock *m = (pinned_pg_mock *)impl;
	if (conn == m->expected_conn) m->released++;
}

static int mock_exec_params_conn(void *impl, void *conn, const char *sql, int nparams, const char *const *params,
                                 hw_app_pg_result *out) {
	(void)nparams;
	(void)params;
	pinned_pg_mock *m = (pinned_pg_mock *)impl;
	if (conn != m->expected_conn) return -1;
	m->conn_queries++;
	if (sql && strstr(sql, "ROLLBACK")) m->last_had_rollback = 1;
	out->row_count = 1;
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	out->rows[0].col_count = 1;
	out->rows[0].cols = calloc(1, sizeof(char *));
	out->rows[0].cols[0] = strdup("ctrl\x01ok");
	return 0;
}

static int mock_exec_params_unpinned(void *impl, const char *sql, int nparams, const char *const *params,
                                     hw_app_pg_result *out) {
	(void)impl;
	(void)sql;
	(void)nparams;
	(void)params;
	(void)out;
	return -1; // Should never be called when acquire_conn/exec_params_conn are present
}

static void test_security_audit_regressions(void) {
	hw_js_host_ctx *h = hw_js_host_new(NULL, NULL, 1);
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);

	// 1. AES-256-GCM with aad_len > 0 and pt_len == 0 (regression for OOB write).
	uint8_t key[32] = {1}, iv[12] = {2}, tag[16] = {0};
	const uint8_t aad[] = "header-only-aad";
	CHECK_EQ(vt->crypto_aes_256_gcm_encrypt(key, iv, aad, sizeof(aad) - 1, NULL, 0, NULL, tag), 0);
	CHECK_EQ(vt->crypto_aes_256_gcm_decrypt(key, iv, aad, sizeof(aad) - 1, NULL, 0, tag, NULL), 0);

	// 2. HTTP fetch rejects invalid method tokens and spaces in URL.
	hw_js_fetch_req req;
	memset(&req, 0, sizeof(req));
	req.url = "http://127.0.0.1:1/bad path";
	req.method = "GET";
	hw_js_response resp;
	char err[128] = "";
	CHECK_EQ(vt->http_fetch(vt->host_ctx, &req, &resp, err, sizeof(err)), -1);
	req.url = "http://127.0.0.1:1/ok";
	req.method = "GET /evil HTTP/1.1\r\n";
	CHECK_EQ(vt->http_fetch(vt->host_ctx, &req, &resp, err, sizeof(err)), -1);

	// 3. redis_eval rejects integer overflow and NULL arrays.
	char out[64] = "";
	CHECK_EQ(vt->redis_eval(vt->host_ctx, "return 1", 100, NULL, 100, NULL, out, sizeof(out), NULL), -1);
	CHECK_EQ(vt->redis_eval(vt->host_ctx, "return 1", 1, NULL, 0, NULL, out, sizeof(out), NULL), -1);

	// 4. Pinned Postgres connection + control-char JSON escaping + truncation error + auto-rollback on free.
	pinned_pg_mock pm;
	memset(&pm, 0, sizeof(pm));
	int sentinel = 42;
	pm.expected_conn = &sentinel;
	hw_app_pg_ops pops;
	memset(&pops, 0, sizeof(pops));
	pops.exec_params = mock_exec_params_unpinned;
	pops.acquire_conn = mock_acquire_conn;
	pops.exec_params_conn = mock_exec_params_conn;
	pops.release_conn = mock_release_conn;
	hw_app_pg_pool pool = {.ops = &pops, .impl = &pm};
	CHECK_EQ(hw_js_host_add_pg_pool(h, "ledger", &pool), 0);
	hw_js_host_set_allowed_pg_role(h, "ledger");

	uint64_t tx1 = 0;
	CHECK_EQ(vt->pg_tx_begin(vt->host_ctx, "ledger", "serializable", &tx1, err, sizeof(err)), 0);
	CHECK_EQ(pm.acquired, 1);
	size_t olen = 0;
	CHECK_EQ(vt->pg_tx_query_json(vt->host_ctx, tx1, "SELECT 1", 0, NULL, out, sizeof(out), &olen, err, sizeof(err)),
	         0);
	CHECK(strstr(out, "\\u0001") != NULL, "control char escaped as \\u0001");
	// Small buffer returns -1 instead of silently truncating JSON.
	char tiny[8] = "";
	CHECK_EQ(vt->pg_tx_query_json(vt->host_ctx, tx1, "SELECT 1", 0, NULL, tiny, sizeof(tiny), &olen, err, sizeof(err)),
	         -1);
	CHECK_EQ(vt->pg_tx_commit(vt->host_ctx, tx1, err, sizeof(err)), 0);
	CHECK_EQ(pm.released, 1);

	// Unclosed tx is rolled back and its pinned connection is released on hw_js_host_free().
	uint64_t tx2 = 0;
	CHECK_EQ(vt->pg_tx_begin(vt->host_ctx, "ledger", NULL, &tx2, err, sizeof(err)), 0);
	CHECK_EQ(pm.acquired, 2);
	hw_js_host_free(h);
	CHECK_EQ(pm.last_had_rollback, 1);
	CHECK_EQ(pm.released, 2);
}

int main(void) {
	RUN(test_krunk_same_address_space_rpc);
	RUN(test_crypto_hmac_and_random);
	RUN(test_pg_role_isolation_and_pinned_tx);
	RUN(test_redis_extensions_and_ws_ssrf);
	RUN(test_http_fetch_and_ssrf_block);
	RUN(test_security_audit_regressions);
	return 0;
}
