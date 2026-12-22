/*
 * tests/test_hw_ops_filter.c - Unit tests for src/mcp/hw_ops_filter.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_filter.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

static void test_filter_register_and_schemas(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_filter_schemas(&n);
	CHECK_EQ(n, (size_t)2);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_filter_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 2);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_filter_exec("hw_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_filter_error_paths(void) {
	hw_buf out;
	int is_err = 0;

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_filter_check("{}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "`url` is required") != NULL, "missing url");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_filter_bulkcheck("{\"urls\":\"   \"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "`urls` is required") != NULL, "empty urls");
	hw_buf_free(&out);
}

static void test_filter_unreachable_override(void) {
	setenv("HOLYWISP_FILTER_API_BASE", "http://127.0.0.1:1", 1);
	hw_buf out;
	int is_err = 0;

	hw_buf_init(&out);
	CHECK_EQ(
	    hw_ops_filter_exec("hw_filter_check", "{\"url\":\"example.org\",\"vendor\":\"lightspeed\"}", &out, &is_err),
	    -1);
	CHECK_EQ(is_err, 1);
	const char *r1 = (const char *)hw_buf_head(&out);
	CHECK(strstr(r1, "\"ok\":false") != NULL, "check ok false");
	CHECK(strstr(r1, "\"latencyMs\":") != NULL, "check latencyMs");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(
	    hw_ops_filter_exec("hw_filter_bulkcheck", "{\"urls\":\"example.org,example.com\",\"page\":1}", &out, &is_err),
	    -1);
	CHECK_EQ(is_err, 1);
	const char *r2 = (const char *)hw_buf_head(&out);
	CHECK(strstr(r2, "\"ok\":false") != NULL, "bulkcheck ok false");
	CHECK(strstr(r2, "\"status\":0") != NULL, "bulkcheck status 0");
	hw_buf_free(&out);

	unsetenv("HOLYWISP_FILTER_API_BASE");
}

int main(void) {
	test_filter_register_and_schemas();
	test_filter_error_paths();
	test_filter_unreachable_override();
	printf("ok test_hw_ops_filter\n");
	return 0;
}
