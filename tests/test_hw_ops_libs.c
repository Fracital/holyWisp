/*
 * tests/test_hw_ops_libs.c - Unit tests for pure C11 hw_libs_health MCP tool.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_libs.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static int g_reg_count = 0;

static int count_schema_cb(const char *schema_json, void *ud) {
	(void)ud;
	if (!schema_json || !strstr(schema_json, "\"name\":\"hw_libs_health\"")) return -1;
	g_reg_count++;
	return 0;
}

static void test_libs_register_and_errors(void) {
	g_reg_count = 0;
	CHECK_EQ(hw_ops_libs_register(count_schema_cb, NULL), 0);
	CHECK_EQ(g_reg_count, 1);
	size_t n = 0;
	const char *const *schemas = hw_ops_libs_schemas(&n);
	CHECK(schemas != NULL, "schemas non-null");
	CHECK_EQ((int)n, 1);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	// Reject unsafe host string.
	CHECK_EQ(setenv("HOLYWISP_EDGE_HOST", "bad;host", 1), 0);
	CHECK(hw_ops_libs_health("{\"checkEndpoints\":false}", &out, &is_err) != 0, "rejects unsafe host");
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)out.data, "\"ok\":false") != NULL, "returns ok:false on unsafe host");

	// Unreachable host returns structured JSON error instead of crash/hang.
	CHECK_EQ(setenv("HOLYWISP_EDGE_HOST", "127.0.0.1.invalid", 1), 0);
	hw_buf_clear(&out);
	CHECK(hw_ops_libs_health("{\"checkEndpoints\":false}", &out, &is_err) != 0, "unreachable host fails cleanly");
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)out.data, "\"stage\":\"libs-health\"") != NULL, "includes stage field");

	// Dispatch test.
	CHECK_EQ(hw_ops_libs_exec("hw_libs_health", "{\"checkEndpoints\":false}", &out, &is_err), 1);
	CHECK_EQ(hw_ops_libs_exec("hw_other", "{}", &out, &is_err), 0);

	unsetenv("HOLYWISP_EDGE_HOST");
	hw_buf_free(&out);
}

int main(void) {
	RUN(test_libs_register_and_errors);
	return 0;
}
