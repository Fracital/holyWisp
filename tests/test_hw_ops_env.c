/*
 * tests/test_hw_ops_env.c - Pure C11 unit tests for the 8 hw_env_* MCP tools
 * in src/mcp/hw_ops_env.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "holywisp/buf.h"

#include "mcp/hw_ops_env.h"
#include "test.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static char g_state_dir[256];

static void rm_rf_dir(const char *path) {
	if (!path || !path[0]) return;
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		(void)unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (d) {
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL) {
			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
			char child[1024];
			snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
			rm_rf_dir(child);
		}
		closedir(d);
	}
	(void)rmdir(path);
}

static void cleanup_state_dir(void) {
	if (g_state_dir[0]) rm_rf_dir(g_state_dir);
}

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || !hw_test_json_valid(schema_json)) return -1;
	(*cnt)++;
	return 0;
}

static void test_schemas_register_and_unknown(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_env_schemas(&n);
	CHECK_EQ(n, (size_t)8);
	CHECK(schemas != NULL, "schemas non-null");
	for (size_t i = 0; i < n; i++) {
		CHECK(schemas[i] != NULL && hw_test_json_valid(schemas[i]), "schema %zu valid JSON", i);
	}

	int reg_cnt = 0;
	CHECK_EQ(hw_ops_env_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 8);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_env_exec("hw_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_env_tool_lifecycle(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	const char *r = NULL;

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_create",
	                         "{\"id\":\"mcp-e2e-1\",\"owner\":\"vida\",\"device\":\"devbox\",\"os\":\"linux\"}", &out,
	                         &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "create ok");
	CHECK(strstr(r, "\"id\":\"mcp-e2e-1\"") != NULL, "create id");
	CHECK(strstr(r, "\"sshdConfigPath\"") != NULL, "create sshdConfigPath");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_list", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"count\":1") != NULL, "list count 1");
	CHECK(strstr(r, "\"id\":\"mcp-e2e-1\"") != NULL, "list contains mcp-e2e-1");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_url", "{\"id\":\"mcp-e2e-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"intUrl\":\"https://mcp-e2e-1.env.int.eli.gift/\"") != NULL, "intUrl");
	CHECK(strstr(r, "\"vibeosUrl\":\"https://vibeos.fracit.al/env/mcp-e2e-1\"") != NULL, "vibeosUrl");
	CHECK(strstr(r, "\"privateIp\":\"127.0.10.") != NULL, "privateIp");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_ssh", "{\"id\":\"mcp-e2e-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"localCmd\"") != NULL, "localCmd");
	CHECK(strstr(r, "\"jumpCmd\"") != NULL, "jumpCmd");
	CHECK(strstr(r, "-J dev@172.16.5.217") != NULL, "ProxyJump");
	CHECK(strstr(r, "\"sshdConfigPath\"") != NULL, "sshdConfigPath");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_exec",
	                         "{\"id\":\"mcp-e2e-1\",\"cmd\":\"echo MCP_ENV_OK\",\"workKind\":\"interactive\"}", &out,
	                         &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"exitCode\":0") != NULL, "exitCode 0");
	CHECK(strstr(r, "MCP_ENV_OK") != NULL, "output contains MCP_ENV_OK");
	CHECK(strstr(r, "\"capacity\"") != NULL, "capacity present");
	CHECK(strstr(r, "\"target_host\":\"devbox\"") != NULL, "interactive routed to devbox");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_start_dev", "{\"id\":\"mcp-e2e-1\",\"dryRun\":true}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"dryRun\":true") != NULL, "dryRun true");
	CHECK(strstr(r, "\"pid\":0") != NULL, "dryRun pid 0");
	CHECK(strstr(r, "\"logPath\"") != NULL, "logPath");
	CHECK(strstr(r, "\"intUrl\"") != NULL, "intUrl");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_snapshot", "{\"id\":\"mcp-e2e-1\",\"action\":\"create\",\"name\":\"s1\"}", &out,
	                         &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"action\":\"create\"") != NULL, "snapshot create");
	CHECK(strstr(r, ".tar.zst") != NULL, "snapshot tar.zst");
	CHECK(strstr(r, "\"bytes\"") != NULL, "snapshot bytes");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_snapshot", "{\"id\":\"mcp-e2e-1\",\"action\":\"restore\",\"name\":\"s1\"}", &out,
	                         &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"action\":\"restore\"") != NULL, "snapshot restore");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_destroy", "{\"id\":\"mcp-e2e-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "destroy ok");
	CHECK(strstr(r, "\"destroyed\":true") != NULL, "destroyed true");

	hw_buf_free(&out);
}

static void test_fail_closed_vibeos_token(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	unsetenv("HOLYWISP_VIBEOS_TOKEN");
	int rc = hw_ops_env_exec("hw_env_create", "{\"id\":\"win-fail-1\",\"os\":\"windows\",\"remote\":true}", &out,
	                         &is_err);
	CHECK_EQ(rc, -1);
	CHECK_EQ(is_err, 1);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":false") != NULL, "fail-closed ok false");
	CHECK(strstr(r, "fail-closed") != NULL, "fail-closed reason");

	hw_buf_clear(&out);
	is_err = 0;
	const char *short_tok = "tok_too_short12";
	CHECK_EQ(setenv("HOLYWISP_VIBEOS_TOKEN", short_tok, 1), 0);
	rc = hw_ops_env_exec("hw_env_create", "{\"id\":\"win-fail-2\",\"os\":\"windows\",\"remote\":true}", &out, &is_err);
	CHECK_EQ(rc, -1);
	CHECK_EQ(is_err, 1);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, short_tok) == NULL, "token never leaked in error output");

	unsetenv("HOLYWISP_VIBEOS_TOKEN");
	hw_buf_free(&out);
}

static void test_env_create_repo_profile_and_url(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	const char *r = NULL;

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_create", "{\"id\":\"mcp-vibe-1\",\"repo\":\"vibeos\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "repo create ok");
	CHECK(strstr(r, "\"id\":\"mcp-vibe-1\"") != NULL, "repo create id");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_url", "{\"id\":\"mcp-vibe-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"vibeSessUrl\"") != NULL, "url includes vibeSessUrl");
	CHECK(strstr(r, "\"repo\":\"vibeos\"") != NULL, "url includes repo vibeos");
	CHECK(strstr(r, "\"toolchain\"") != NULL, "url includes toolchain");

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_env_exec("hw_env_destroy", "{\"id\":\"mcp-vibe-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	hw_buf_free(&out);
}

int main(void) {
	snprintf(g_state_dir, sizeof(g_state_dir), "/tmp/hw_ops_env_test_%ld", (long)getpid());
	rm_rf_dir(g_state_dir);
	CHECK_EQ(mkdir(g_state_dir, 0700), 0);
	CHECK_EQ(setenv("HOLYWISP_ENV_STATE_DIR", g_state_dir, 1), 0);
	atexit(cleanup_state_dir);

	RUN(test_schemas_register_and_unknown);
	RUN(test_env_tool_lifecycle);
	RUN(test_fail_closed_vibeos_token);
	RUN(test_env_create_repo_profile_and_url);
	return 0;
}
