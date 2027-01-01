/*
 * tests/test_js_host_isolation.c - Fail-closed cross-site isolation tests for js_host.c:
 *   - allowed_pg_role defaults to fail-closed (deny all unless "*" or matching role)
 *   - fetch() / ws_connect() block loopback, RFC1918, CGNAT, and link-local/IMDS addresses
 *   - shared Redis ops enforce distinct per-site key/channel prefixes and hard-deny dangerous commands
 */
#include "holywisp/js_runtime.h"

#include "server/js_host.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct mock_pg_state {
	int calls;
	char last_role[64];
} mock_pg_state;

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	(void)sql;
	(void)nparams;
	(void)params;
	mock_pg_state *st = (mock_pg_state *)impl;
	st->calls++;
	out->row_count = 1;
	out->col_count = 1;
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	if (!out->rows) return -1;
	out->rows[0].col_count = 1;
	out->rows[0].cols = calloc(1, sizeof(char *));
	if (!out->rows[0].cols) return -1;
	out->rows[0].cols[0] = strdup(st->last_role);
	return out->rows[0].cols[0] ? 0 : -1;
}

static void test_pg_fail_closed(void) {
	mock_pg_state st_def = {.calls = 0, .last_role = "default"};
	mock_pg_state st_api = {.calls = 0, .last_role = "api"};
	mock_pg_state st_fair = {.calls = 0, .last_role = "fairness"};
	hw_app_pg_ops ops;
	memset(&ops, 0, sizeof(ops));
	ops.exec_params = mock_pg_exec;

	hw_app_pg_pool def_pool = {.impl = &st_def, .ops = &ops, .owns_impl = 0};
	hw_app_pg_pool api_pool = {.impl = &st_api, .ops = &ops, .owns_impl = 0};
	hw_app_pg_pool fair_pool = {.impl = &st_fair, .ops = &ops, .owns_impl = 0};

	hw_js_host_ctx *h = hw_js_host_new(NULL, &def_pool, 0);
	CHECK(h != NULL, "hw_js_host_new");
	CHECK_EQ(hw_js_host_add_pg_pool(h, "api", &api_pool), 0);
	CHECK_EQ(hw_js_host_add_pg_pool(h, "fairness", &fair_pool), 0);
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);

	char json[256] = "";
	char err[128] = "";
	size_t jlen = 0;
	uint64_t tx_id = 0;

	// 1. Empty allowed_pg_role (default) denies ALL PG access.
	CHECK_EQ(vt->pg_query_json(vt->host_ctx, "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)), -1);
	CHECK_EQ(
	    vt->pg_query_role_json(vt->host_ctx, "api", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)),
	    -1);
	CHECK_EQ(vt->pg_tx_begin(vt->host_ctx, "api", NULL, &tx_id, err, sizeof(err)), -1);
	CHECK_EQ(st_def.calls, 0);
	CHECK_EQ(st_api.calls, 0);
	CHECK_EQ(st_fair.calls, 0);

	// 2. Explicit role allows matching role only.
	hw_js_host_set_allowed_pg_role(h, "api");
	CHECK_EQ(vt->pg_query_role_json(vt->host_ctx, "fairness", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err,
	                                sizeof(err)),
	         -1);
	CHECK_EQ(vt->pg_tx_begin(vt->host_ctx, "fairness", NULL, &tx_id, err, sizeof(err)), -1);
	CHECK_EQ(
	    vt->pg_query_role_json(vt->host_ctx, "api", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)),
	    0);
	CHECK(strstr(json, "\"api\"") != NULL, "api role queried");
	CHECK_EQ(vt->pg_query_json(vt->host_ctx, "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)), 0);
	CHECK_EQ(st_api.calls, 2);
	CHECK_EQ(st_fair.calls, 0);
	CHECK_EQ(st_def.calls, 0);

	// 3. Explicit "*" allows default and named roles.
	hw_js_host_set_allowed_pg_role(h, "*");
	CHECK_EQ(vt->pg_query_json(vt->host_ctx, "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)), 0);
	CHECK(strstr(json, "\"default\"") != NULL, "default pool queried under *");
	CHECK_EQ(vt->pg_query_role_json(vt->host_ctx, "fairness", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err,
	                                sizeof(err)),
	         0);
	CHECK(strstr(json, "\"fairness\"") != NULL, "fairness pool queried under *");
	CHECK_EQ(st_def.calls, 1);
	CHECK_EQ(st_fair.calls, 1);

	// 4. Clearing allowed_pg_role reverts to fail-closed.
	hw_js_host_set_allowed_pg_role(h, "");
	CHECK_EQ(
	    vt->pg_query_role_json(vt->host_ctx, "api", "SELECT 1", 0, NULL, json, sizeof(json), &jlen, err, sizeof(err)),
	    -1);
	CHECK_EQ(st_api.calls, 2);

	hw_js_host_free(h);
}

static void test_fetch_egress_blocks_non_public(void) {
	static const char *const blocked_urls[] = {
	    "http://127.0.0.1:80/",   "http://10.0.0.1:80/",   "http://169.254.169.254/latest/meta-data/",
	    "http://192.168.1.1:80/", "http://100.64.0.1:80/",
	};

	hw_js_host_ctx *h = hw_js_host_new(NULL, NULL, 0);
	CHECK(h != NULL, "hw_js_host_new");
	const hw_js_host_v1 *vt = hw_js_host_vtable(h);

	for (size_t i = 0; i < sizeof(blocked_urls) / sizeof(blocked_urls[0]); i++) {
		hw_js_fetch_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.url = blocked_urls[i];
		hw_js_response resp;
		hw_js_response_init(&resp);
		char err[128] = "";
		CHECK_EQ(vt->http_fetch(vt->host_ctx, &req, &resp, err, sizeof(err)), -1);
		CHECK(strstr(err, "blocked by egress policy") != NULL, "egress policy error reported");
		hw_js_response_free(&resp);
	}

	// Non-loopback private/IMDS addresses stay blocked even if allow_loopback_fetch == 1.
	hw_js_host_ctx *h_lb = hw_js_host_new(NULL, NULL, 1);
	const hw_js_host_v1 *vt_lb = hw_js_host_vtable(h_lb);
	static const char *const still_blocked[] = {
	    "http://10.0.0.1:80/",
	    "http://169.254.169.254/latest/meta-data/",
	    "http://192.168.1.1:80/",
	};
	for (size_t i = 0; i < sizeof(still_blocked) / sizeof(still_blocked[0]); i++) {
		hw_js_fetch_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.url = still_blocked[i];
		hw_js_response resp;
		hw_js_response_init(&resp);
		char err[128] = "";
		CHECK_EQ(vt_lb->http_fetch(vt_lb->host_ctx, &req, &resp, err, sizeof(err)), -1);
		CHECK(strstr(err, "blocked by egress policy") != NULL, "non-loopback still blocked");
		hw_js_response_free(&resp);
	}

	hw_js_host_free(h_lb);
	hw_js_host_free(h);
}

#define MOCK_KV_MAX 32

typedef struct mock_kv_entry {
	int used;
	char key[256];
	char val[256];
	size_t val_len;
} mock_kv_entry;

typedef struct mock_redis_state {
	mock_kv_entry kv[MOCK_KV_MAX];
	char last_pub_chan[256];
	char last_sub_chan[256];
	char last_cmd_key[256];
	int denied_cmd_reached;
} mock_redis_state;

static int mock_r_get(void *impl, const char *key, char **val_out, size_t *len_out) {
	mock_redis_state *st = (mock_redis_state *)impl;
	for (int i = 0; i < MOCK_KV_MAX; i++) {
		if (st->kv[i].used && strcmp(st->kv[i].key, key) == 0) {
			char *copy = malloc(st->kv[i].val_len + 1);
			if (!copy) return -1;
			memcpy(copy, st->kv[i].val, st->kv[i].val_len);
			copy[st->kv[i].val_len] = '\0';
			*val_out = copy;
			if (len_out) *len_out = st->kv[i].val_len;
			return 0;
		}
	}
	*val_out = NULL;
	if (len_out) *len_out = 0;
	return -1;
}

static int mock_r_set(void *impl, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	(void)ttl_ms;
	mock_redis_state *st = (mock_redis_state *)impl;
	if (strlen(key) >= sizeof(st->kv[0].key) || len >= sizeof(st->kv[0].val)) return -1;
	int slot = -1;
	for (int i = 0; i < MOCK_KV_MAX; i++) {
		if (st->kv[i].used && strcmp(st->kv[i].key, key) == 0) {
			slot = i;
			break;
		}
		if (!st->kv[i].used && slot < 0) slot = i;
	}
	if (slot < 0) return -1;
	st->kv[slot].used = 1;
	snprintf(st->kv[slot].key, sizeof(st->kv[slot].key), "%s", key);
	memcpy(st->kv[slot].val, val, len);
	st->kv[slot].val[len] = '\0';
	st->kv[slot].val_len = len;
	return 0;
}

static int mock_r_del(void *impl, const char *key) {
	mock_redis_state *st = (mock_redis_state *)impl;
	for (int i = 0; i < MOCK_KV_MAX; i++) {
		if (st->kv[i].used && strcmp(st->kv[i].key, key) == 0) {
			st->kv[i].used = 0;
			return 0;
		}
	}
	return 0;
}

static int mock_r_publish(void *impl, const char *channel, const void *msg, size_t len) {
	(void)msg;
	(void)len;
	mock_redis_state *st = (mock_redis_state *)impl;
	snprintf(st->last_pub_chan, sizeof(st->last_pub_chan), "%s", channel);
	return 0;
}

static int mock_r_subscribe(void *impl, const char *channel, hw_app_redis_pubsub_cb cb, void *ud, void **sub_out) {
	(void)cb;
	(void)ud;
	mock_redis_state *st = (mock_redis_state *)impl;
	snprintf(st->last_sub_chan, sizeof(st->last_sub_chan), "%s", channel);
	if (sub_out) *sub_out = (void *)0x1;
	return 0;
}

static int mock_r_cmd_json(void *impl, int argc, const char *const *argv, const size_t *lens, char *out_json,
                           size_t out_cap, size_t *out_len) {
	(void)lens;
	mock_redis_state *st = (mock_redis_state *)impl;
	if (argc >= 1 && argv[0]) {
		static const char *const forbidden[] = {"EVAL",    "EVALSHA",  "KEYS",   "SCAN",
		                                        "FLUSHDB", "FLUSHALL", "CONFIG", "SCRIPT"};
		for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
			if (strcasecmp(argv[0], forbidden[i]) == 0) {
				st->denied_cmd_reached = 1;
				return -1;
			}
		}
	}
	if (argc >= 2 && argv[1]) snprintf(st->last_cmd_key, sizeof(st->last_cmd_key), "%s", argv[1]);
	int n = snprintf(out_json, out_cap, "\"OK\"");
	if (out_len && n > 0) *out_len = (size_t)n;
	return 0;
}

static void test_redis_prefix_isolation_and_denylist(void) {
	mock_redis_state st;
	memset(&st, 0, sizeof(st));
	hw_app_redis_ops rops;
	memset(&rops, 0, sizeof(rops));
	rops.get = mock_r_get;
	rops.set = mock_r_set;
	rops.del = mock_r_del;
	rops.publish = mock_r_publish;
	rops.subscribe = mock_r_subscribe;
	rops.cmd_json = mock_r_cmd_json;
	hw_app_redis shared = {.impl = &st, .ops = &rops, .owns_impl = 0};

	hw_js_host_ctx *t1 = hw_js_host_new(&shared, NULL, 0);
	hw_js_host_ctx *t2 = hw_js_host_new(&shared, NULL, 0);
	CHECK(t1 != NULL && t2 != NULL, "created two tenant host contexts");
	const hw_js_host_v1 *vt1 = hw_js_host_vtable(t1);
	const hw_js_host_v1 *vt2 = hw_js_host_vtable(t2);

	// 1. Key prefix isolation across get/set/del.
	CHECK_EQ(vt1->redis_set(vt1->host_ctx, "session", "alice", 5, 0), 0);
	CHECK_EQ(vt2->redis_set(vt2->host_ctx, "session", "bob", 3, 0), 0);
	char *v1 = NULL;
	char *v2 = NULL;
	size_t l1 = 0;
	size_t l2 = 0;
	CHECK_EQ(vt1->redis_get(vt1->host_ctx, "session", &v1, &l1), 0);
	CHECK_EQ(vt2->redis_get(vt2->host_ctx, "session", &v2, &l2), 0);
	CHECK(v1 && strcmp(v1, "alice") == 0, "tenant 1 sees own value");
	CHECK(v2 && strcmp(v2, "bob") == 0, "tenant 2 sees own value");
	free(v1);
	free(v2);

	// Deleting tenant 1's key must not affect tenant 2's key.
	CHECK_EQ(vt1->redis_del(vt1->host_ctx, "session"), 0);
	CHECK_EQ(vt1->redis_get(vt1->host_ctx, "session", &v1, &l1), -1);
	CHECK_EQ(vt2->redis_get(vt2->host_ctx, "session", &v2, &l2), 0);
	CHECK(v2 && strcmp(v2, "bob") == 0, "tenant 2 key intact after tenant 1 del");
	free(v2);

	// 2. Pub/sub channels are prefixed distinctly per tenant.
	char pub1[256] = "";
	char sub1[256] = "";
	void *sub_h = NULL;
	CHECK_EQ(vt1->redis_publish(vt1->host_ctx, "events", "hi", 2), 0);
	snprintf(pub1, sizeof(pub1), "%s", st.last_pub_chan);
	CHECK(strstr(pub1, "events") != NULL && strcmp(pub1, "events") != 0, "pub channel prefixed");
	CHECK_EQ(vt2->redis_publish(vt2->host_ctx, "events", "hi", 2), 0);
	CHECK(strcmp(pub1, st.last_pub_chan) != 0, "tenants have distinct pub prefixes");

	CHECK_EQ(vt1->redis_subscribe(vt1->host_ctx, "events", NULL, NULL, &sub_h), 0);
	snprintf(sub1, sizeof(sub1), "%s", st.last_sub_chan);
	CHECK(strstr(sub1, "events") != NULL && strcmp(sub1, "events") != 0, "sub channel prefixed");
	CHECK_EQ(vt2->redis_subscribe(vt2->host_ctx, "events", NULL, NULL, &sub_h), 0);
	CHECK(strcmp(sub1, st.last_sub_chan) != 0, "tenants have distinct sub prefixes");

	// 3. Hard-deny dangerous commands on shared Redis isolates.
	char out[128] = "";
	size_t olen = 0;
	const char *keys[1] = {"k1"};
	CHECK_EQ(vt1->redis_eval(vt1->host_ctx, "return 1", 1, keys, 0, NULL, out, sizeof(out), &olen), -1);
	CHECK_EQ(vt1->redis_scan(vt1->host_ctx, "0", "*", 10, out, sizeof(out), &olen), -1);

	static const char *const denied_cmds[] = {
	    "EVAL", "eval", "EVALSHA", "KEYS", "keys", "SCAN", "FLUSHDB", "FLUSHALL", "CONFIG", "SCRIPT",
	};
	for (size_t i = 0; i < sizeof(denied_cmds) / sizeof(denied_cmds[0]); i++) {
		const char *argv[2] = {denied_cmds[i], "arg"};
		CHECK_EQ(vt1->redis_cmd_json(vt1->host_ctx, 2, argv, NULL, out, sizeof(out), &olen), -1);
	}
	CHECK_EQ(st.denied_cmd_reached, 0);

	// 4. Allowed typed helper still works and receives prefixed key.
	CHECK_EQ(vt1->redis_getdel(vt1->host_ctx, "jti:1", out, sizeof(out), &olen), 0);
	CHECK(strstr(st.last_cmd_key, "jti:1") != NULL && strcmp(st.last_cmd_key, "jti:1") != 0, "getdel key prefixed");

	// 5. Deterministic slug prefix + raw cmd_json allowlist & key prefixing.
	hw_js_host_set_redis_prefix(t1, "abstract.lat");
	const char *get_argv[2] = {"GET", "desk:state"};
	CHECK_EQ(vt1->redis_cmd_json(vt1->host_ctx, 2, get_argv, NULL, out, sizeof(out), &olen), 0);
	CHECK_STR(st.last_cmd_key, "hw:site:abstract.lat:desk:state");
	const char *acl_argv[2] = {"ACL", "WHOAMI"};
	CHECK_EQ(vt1->redis_cmd_json(vt1->host_ctx, 2, acl_argv, NULL, out, sizeof(out), &olen), -1);
	const char *ping_argv[1] = {"PING"};
	CHECK_EQ(vt1->redis_cmd_json(vt1->host_ctx, 1, ping_argv, NULL, out, sizeof(out), &olen), 0);

	hw_js_host_free(t2);
	hw_js_host_free(t1);
}

static int g_sws_send_calls = 0;
static char g_sws_last_msg[128];
static int g_sws_close_calls = 0;
static uint16_t g_sws_close_code = 0;

static int mock_sws_send(void *ud, int is_binary, const uint8_t *data, size_t len) {
	(void)ud;
	(void)is_binary;
	g_sws_send_calls++;
	if (len >= sizeof(g_sws_last_msg)) len = sizeof(g_sws_last_msg) - 1;
	memcpy(g_sws_last_msg, data, len);
	g_sws_last_msg[len] = '\0';
	return 0;
}

static void mock_sws_close(void *ud, uint16_t code, const char *reason) {
	(void)ud;
	(void)reason;
	g_sws_close_calls++;
	g_sws_close_code = code;
}

static void test_secrets_env_and_server_ws_registry(void) {
	hw_js_host_ctx *t1 = hw_js_host_new(NULL, NULL, 0);
	hw_js_host_ctx *t2 = hw_js_host_new(NULL, NULL, 0);
	CHECK(t1 != NULL && t2 != NULL, "created host contexts");

	char path[128];
	snprintf(path, sizeof(path), "/tmp/hw-test-secrets-%d.env", (int)getpid());
	FILE *f = fopen(path, "w");
	CHECK(f != NULL, "create temp env file");
	fprintf(f, "# comment\nexport AI_KEY=\"sk-secret-123\"\nOWNER_PW='hunter2'\n");
	fclose(f);

	char err[128] = "";
	// World-readable file (0644) must fail closed when enforce_perms=1.
	CHECK_EQ(chmod(path, 0644), 0);
	CHECK_EQ(hw_js_host_load_env_file(t1, path, 1, err, sizeof(err)), -1);

	// Symlink must be rejected even with strict perms.
	char linkp[128];
	snprintf(linkp, sizeof(linkp), "/tmp/hw-test-secrets-link-%d.env", (int)getpid());
	unlink(linkp);
	CHECK_EQ(symlink(path, linkp), 0);
	CHECK_EQ(hw_js_host_load_env_file(t1, linkp, 0, err, sizeof(err)), -1);
	unlink(linkp);

	// 0640 file loads cleanly and stays isolated to t1.
	CHECK_EQ(chmod(path, 0640), 0);
	CHECK_EQ(hw_js_host_load_env_file(t1, path, 1, err, sizeof(err)), 0);
	unlink(path);

	char val[128] = "";
	CHECK_EQ(hw_js_host_vtable(t1)->env_get(t1, "AI_KEY", val, sizeof(val)), 0);
	CHECK_STR(val, "sk-secret-123");
	CHECK_EQ(hw_js_host_get_env(t1, "OWNER_PW", val, sizeof(val)), 0);
	CHECK_STR(val, "hunter2");
	CHECK_EQ(hw_js_host_get_env(t2, "AI_KEY", val, sizeof(val)), -1);

	char *cfg = NULL;
	size_t clen = 0;
	CHECK_EQ(hw_js_host_format_config_json(t1, "abstract.lat", 45000, &cfg, &clen), 0);
	CHECK(cfg && strstr(cfg, "\"execTimeoutMs\":45000") != NULL, "config_json has execTimeoutMs");
	CHECK(strstr(cfg, "\"AI_KEY\":\"sk-secret-123\"") != NULL, "config_json has AI_KEY");
	free(cfg);

	// Server WS registry routes push/close cleanly and stops after unregister.
	g_sws_send_calls = 0;
	g_sws_close_calls = 0;
	CHECK_EQ(hw_js_host_register_server_ws(t1, 42, mock_sws_send, mock_sws_close, NULL), 0);
	const hw_js_host_v1 *vt1 = hw_js_host_vtable(t1);
	CHECK_EQ(vt1->ws_server_send(t1, 42, 0, (const uint8_t *)"hi-desk", 7), 0);
	CHECK_EQ(g_sws_send_calls, 1);
	CHECK_STR(g_sws_last_msg, "hi-desk");
	vt1->ws_server_close(t1, 42, 1000, "bye");
	CHECK_EQ(g_sws_close_calls, 1);
	CHECK_EQ(g_sws_close_code, 1000);
	hw_js_host_unregister_server_ws(t1, 42);
	CHECK_EQ(vt1->ws_server_send(t1, 42, 0, (const uint8_t *)"gone", 4), -1);

	hw_js_host_free(t2);
	hw_js_host_free(t1);
}

int main(void) {
	RUN(test_pg_fail_closed);
	RUN(test_fetch_egress_blocks_non_public);
	RUN(test_redis_prefix_isolation_and_denylist);
	RUN(test_secrets_env_and_server_ws_registry);
	return 0;
}
