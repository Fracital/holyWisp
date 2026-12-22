/*
 * tests/test_hw_ops_dev.c - Unit tests for pure C11 hw_dev_* MCP tools.
 * Uses a scratch state directory under /tmp and cleans up all processes and files.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_dev.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static int g_reg_count = 0;

static int count_schema_cb(const char *schema_json, void *ud) {
	(void)ud;
	if (!schema_json || !strstr(schema_json, "\"name\":\"hw_dev_")) return -1;
	g_reg_count++;
	return 0;
}

static void test_dev_register(void) {
	g_reg_count = 0;
	CHECK_EQ(hw_ops_dev_register(count_schema_cb, NULL), 0);
	CHECK_EQ(g_reg_count, 5);
	size_t n = 0;
	const char *const *schemas = hw_ops_dev_schemas(&n);
	CHECK(schemas != NULL, "schemas non-null");
	CHECK_EQ((int)n, 5);
}

static void test_dev_lifecycle_and_errors(void) {
	char state_dir[128];
	snprintf(state_dir, sizeof(state_dir), "/tmp/hw_ops_dev_test_%ld", (long)getpid());
	CHECK_EQ(setenv("HOLYWISP_MCP_STATE_DIR", state_dir, 1), 0);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	// Error paths first.
	CHECK(hw_ops_dev_stop("{\"id\":\"does-not-exist\"}", &out, &is_err) != 0, "stop unknown fails");
	CHECK(is_err == 1, "stop unknown sets is_error");
	CHECK(strstr((const char *)out.data, "\"ok\":false") != NULL, "stop unknown returns ok:false");

	hw_buf_clear(&out);
	CHECK(hw_ops_dev_logs("{\"id\":\"does-not-exist\"}", &out, &is_err) != 0, "logs unknown fails");
	CHECK(is_err == 1, "logs unknown sets is_error");

	hw_buf_clear(&out);
	CHECK(hw_ops_dev_restart("{\"id\":\"does-not-exist\"}", &out, &is_err) != 0, "restart unknown fails");
	CHECK(is_err == 1, "restart unknown sets is_error");

	hw_buf_clear(&out);
	CHECK(hw_ops_dev_start("{\"project\":\"no-such-project-xyz\"}", &out, &is_err) != 0, "start unknown project fails");
	CHECK(is_err == 1, "start unknown project sets is_error");

	// Valid lifecycle using a harmless custom sleep command (no external repo touched).
	hw_buf_clear(&out);
	const char *start_args =
	    "{\"id\":\"unit-dev-1\",\"command\":\"sleep\",\"args\":[\"30\"],\"readyPath\":\"\",\"readyTimeoutMs\":200}";
	int rc = hw_ops_dev_start(start_args, &out, &is_err);
	CHECK_EQ(rc, 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"ok\":true") != NULL, "start returns ok:true");
	CHECK(strstr((const char *)out.data, "\"id\":\"unit-dev-1\"") != NULL, "start returns id");
	CHECK(strstr((const char *)out.data, "\"running\":true") != NULL, "start returns running:true");

	// List running.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_dev_list("{\"includeStopped\":false}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"unit-dev-1\"") != NULL, "list includes running unit-dev-1");

	// Logs.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_dev_logs("{\"id\":\"unit-dev-1\",\"lines\":20,\"parseErrors\":true}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"diagnostics\":") != NULL, "logs includes diagnostics");
	CHECK(strstr((const char *)out.data, "\"lines\":[") != NULL, "logs includes lines array");

	// Stop.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_dev_stop("{\"id\":\"unit-dev-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"stopped\":true") != NULL, "stop reports stopped:true");

	// List excludes stopped by default.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_dev_list("{\"includeStopped\":false}", &out, &is_err), 0);
	CHECK(strstr((const char *)out.data, "\"unit-dev-1\"") == NULL, "list excludes stopped server");

	// Dispatch test.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_dev_exec("hw_dev_list", "{}", &out, &is_err), 1);
	CHECK_EQ(hw_ops_dev_exec("hw_not_a_dev_tool", "{}", &out, &is_err), 0);

	// Clean up scratch dir.
	char cmd[256];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", state_dir);
	CHECK_EQ(system(cmd), 0);
	hw_buf_free(&out);
}

int main(void) {
	RUN(test_dev_register);
	RUN(test_dev_lifecycle_and_errors);
	return 0;
}
