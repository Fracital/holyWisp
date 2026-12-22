/*
 * tests/test_hw_ops_npm.c - Unit tests for src/mcp/hw_ops_npm.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_npm.h"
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

static void test_npm_register_and_schemas(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_npm_schemas(&n);
	CHECK_EQ(n, (size_t)3);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_npm_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 3);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_npm_exec("hw_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_npm_login_never_leaks_token(void) {
	const char *secret = "npm_SUPERSECRETTOKEN_DO_NOT_LEAK";
	char args[256];
	snprintf(args, sizeof(args), "{\"registry\":\"http://127.0.0.1:1\",\"token\":\"%s\",\"persist\":false}", secret);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_npm_login(args, &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	const char *resp = (const char *)hw_buf_head(&out);
	CHECK(strstr(resp, "\"ok\":false") != NULL, "login ok false");
	CHECK(strstr(resp, "\"mode\":\"token\"") != NULL, "login mode token");
	CHECK(strstr(resp, secret) == NULL, "token value must never appear in response");
	hw_buf_free(&out);
}

static void test_npm_sync_bad_channel_and_unreachable(void) {
	hw_buf out;
	int is_err = 0;

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_npm_sync("{\"channel\":\"invalid\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "latest") != NULL, "channel validation");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_npm_sync("{\"registry\":\"http://127.0.0.1:1\",\"dryRun\":true}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"projects\":[]") != NULL, "sync unreachable shape");
	hw_buf_free(&out);
}

static void test_pm_list_unreachable_shape(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_pm_list("{\"registry\":\"http://127.0.0.1:1\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	const char *resp = (const char *)hw_buf_head(&out);
	CHECK(strstr(resp, "\"ok\":false") != NULL, "pm_list ok false");
	CHECK(strstr(resp, "\"engine\":\"c11\"") != NULL, "pm_list engine c11");
	CHECK(strstr(resp, "\"durationMs\":") != NULL, "pm_list durationMs");
	hw_buf_free(&out);
}

int main(void) {
	test_npm_register_and_schemas();
	test_npm_login_never_leaks_token();
	test_npm_sync_bad_channel_and_unreachable();
	test_pm_list_unreachable_shape();
	printf("ok test_hw_ops_npm\n");
	return 0;
}
