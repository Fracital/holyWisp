/*
 * tests/test_hw_ops_cf.c - Unit tests for src/mcp/hw_ops_cf.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_cf.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

static void test_cf_register_and_schemas(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_cf_schemas(&n);
	CHECK_EQ(n, (size_t)7);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_cf_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 7);

	int saw_pages_list = 0, saw_dep_status = 0;
	for (size_t i = 0; i < n; i++) {
		if (strstr(schemas[i], "\"hw_cf_pages_list\"") != NULL) saw_pages_list = 1;
		if (strstr(schemas[i], "\"hw_cf_deployment_status\"") != NULL) saw_dep_status = 1;
	}
	CHECK(saw_pages_list, "hw_cf_pages_list schema registered");
	CHECK(saw_dep_status, "hw_cf_deployment_status schema registered");

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_cf_exec("hw_nonexistent_tool", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_cf_error_paths(void) {
	hw_buf out;
	int is_err = 0;

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_cf_pages("{}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "requires 'dir' and 'project'") != NULL, "cf_pages error");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_dns("{\"action\":\"upsert\",\"name\":\"a.example.com\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "requires 'name' and 'content'") != NULL, "cf_dns upsert error");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_dns("{\"action\":\"bogus\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "zones, list, tunnels, or upsert") != NULL, "cf_dns bad action");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_cutover("{}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "requires 'hostname'") != NULL, "cf_cutover error");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_deploy("{\"configPath\":\"/tmp/no-such-wrangler-xyz.toml\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "not found") != NULL, "cf_deploy missing toml");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_exec("hw_cf_pages_list", "{\"accountId\":\"bad/id;rm\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "invalid 'accountId'") != NULL, "cf_pages_list invalid accountId");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_exec("hw_cf_deployment_status", "{}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "requires 'project'") != NULL,
	      "cf_deployment_status missing project");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_cf_exec("hw_cf_deployment_status", "{\"project\":\"pm-eli-gift\",\"deploymentId\":\"../bad\"}",
	                        &out, &is_err),
	         -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "invalid argument") != NULL, "cf_deployment_status invalid id");
	hw_buf_free(&out);
}

static void test_cf_deploy_dry_run(void) {
	char path[128];
	hw_test_tmp(path, sizeof(path), "cf-wrangler");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "mkstemp");
	const char *toml = "name = \"test-worker\"\n"
	                   "main = \"src/index.ts\"\n"
	                   "compatibility_date = \"2026-01-01\"\n"
	                   "[[r2_buckets]]\n"
	                   "binding = \"BUCKET\"\n"
	                   "bucket_name = \"test-bucket\"\n";
	CHECK(write(fd, toml, strlen(toml)) == (ssize_t)strlen(toml), "write toml");
	close(fd);

	char args[256];
	snprintf(args, sizeof(args), "{\"configPath\":\"%s\",\"dryRun\":true}", path);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_cf_exec("hw_cf_deploy", args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *resp = (const char *)hw_buf_head(&out);
	CHECK(strstr(resp, "\"ok\":true") != NULL, "ok true");
	CHECK(strstr(resp, "\"dryRun\":true") != NULL, "dryRun true");
	CHECK(strstr(resp, "\"name\":\"test-worker\"") != NULL, "worker name");
	CHECK(strstr(resp, "\"r2Buckets\":[\"test-bucket\"]") != NULL, "r2Buckets array");
	hw_buf_free(&out);
	unlink(path);
}

static void test_cf_pages_and_sync_creds_dispatch(void) {
	/* Without credentials/network, verify clean JSON error rather than crash or hang. */
	hw_buf out;
	int is_err = 0;
	hw_buf_init(&out);
	(void)hw_ops_cf_sync_creds("{\"dryRun\":true,\"host\":\"edge\"}", &out, &is_err);
	const char *resp = (const char *)hw_buf_head(&out);
	CHECK(resp && resp[0] == '{', "sync_creds returns JSON");
	hw_buf_free(&out);
}

int main(void) {
	test_cf_register_and_schemas();
	test_cf_error_paths();
	test_cf_deploy_dry_run();
	test_cf_pages_and_sync_creds_dispatch();
	printf("ok test_hw_ops_cf\n");
	return 0;
}
