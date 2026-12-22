/*
 * tests/test_hw_ops_ops.c - Unit tests for src/mcp/hw_ops_ops.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_ops.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

static void test_ops_register_and_schemas(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_ops_schemas(&n);
	CHECK_EQ(n, (size_t)6);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_ops_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 6);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_ops_exec("hw_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_runtime_api_loopback_guard(void) {
	hw_buf out;
	int is_err = 0;

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_runtime_api("{\"url\":\"https://example.com/_hw/status\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "loopback") != NULL, "rejects non-loopback");
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_runtime_api("{\"url\":\"http://127.0.0.1:6001/_hw/status\",\"method\":\"TRACE\"}", &out, &is_err),
	         -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "GET, POST, PUT, or DELETE") != NULL, "rejects invalid method");
	hw_buf_free(&out);
}

static void test_audit_local_file(void) {
	char path[128];
	hw_test_tmp(path, sizeof(path), "ops-audit");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "mkstemp");
	long now = (long)time(NULL);
	char content[512];
	snprintf(content, sizeof(content),
	         "{\"ts\":\"2026-12-22T00:00:00Z\",\"epoch\":%ld,\"requestIp\":\"127.0.0.1\",\"user\":\"vida\","
	         "\"action\":\"config_edit\",\"target\":\"vibeos.conf\",\"ok\":true}\n"
	         "{\"ts\":\"2026-12-22T00:01:00Z\",\"epoch\":%ld,\"requestIp\":\"127.0.0.1\",\"user\":\"bot\","
	         "\"action\":\"reload\",\"target\":\"edge\",\"ok\":true}\n",
	         now, now);
	CHECK(write(fd, content, strlen(content)) == (ssize_t)strlen(content), "write audit");
	close(fd);

	setenv("HOLYWISP_AUDIT_FILE", path, 1);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_audit("{\"action\":\"config\",\"lines\":10}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *resp = (const char *)hw_buf_head(&out);
	CHECK(strstr(resp, "\"ok\":true") != NULL, "audit ok");
	CHECK(strstr(resp, "\"totalMatched\":1") != NULL, "audit filter matched 1");
	CHECK(strstr(resp, "config_edit") != NULL, "audit entry present");
	CHECK(strstr(resp, "\"table\":") != NULL, "audit table present");
	hw_buf_free(&out);
	unsetenv("HOLYWISP_AUDIT_FILE");
	unlink(path);
}

static void test_anomalies_and_graph_and_rbac_and_linkbot(void) {
	hw_buf out;
	int is_err = 0;

	/* hw_anomalies bad since */
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_anomalies("{\"since\":\"15m; rm -rf /\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Invalid `since`") != NULL, "anomalies bad since");
	hw_buf_free(&out);

	/* hw_anomalies local test */
	setenv("HOLYWISP_ANOMALIES_LOCAL_TEST", "1", 1);
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_anomalies("{\"since\":\"15 min ago\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"findings\":[]") != NULL, "anomalies ok");
	hw_buf_free(&out);
	unsetenv("HOLYWISP_ANOMALIES_LOCAL_TEST");

	/* hw_graph bad mode / window */
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_graph("{\"mode\":\"bogus\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	hw_buf_free(&out);

	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_graph("{\"window\":\"99y\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	hw_buf_free(&out);

	/* hw_rbac invalid action */
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_rbac("{\"action\":\"nope\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Unknown hw_rbac action") != NULL, "rbac bad action");
	hw_buf_free(&out);

	/* hw_linkbot invalid action and mock status */
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_linkbot("{\"action\":\"destroy\"}", &out, &is_err), -1);
	CHECK_EQ(is_err, 1);
	hw_buf_free(&out);

	setenv("HOLYWISP_LINKBOT_MOCK",
	       "PID=4242\n7f00 /usr/lib/holywisp/apps/libhw_fracital_bot.so\n"
	       "===LOGS===\n2026-12-22T00:00:00Z fracital_bot ready\n",
	       1);
	hw_buf_init(&out);
	is_err = 0;
	CHECK_EQ(hw_ops_ops_exec("hw_linkbot", "{\"action\":\"status\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *lr = (const char *)hw_buf_head(&out);
	CHECK(strstr(lr, "\"mainPid\":4242") != NULL, "linkbot pid");
	CHECK(strstr(lr, "\"botLibraryMapped\":true") != NULL, "linkbot mapped");
	CHECK(strstr(lr, "\"featuresLibraryMapped\":false") != NULL, "linkbot features false");
	CHECK(strstr(lr, "fracital_bot ready") != NULL, "linkbot log line");
	hw_buf_free(&out);
	unsetenv("HOLYWISP_LINKBOT_MOCK");
}

int main(void) {
	test_ops_register_and_schemas();
	test_runtime_api_loopback_guard();
	test_audit_local_file();
	test_anomalies_and_graph_and_rbac_and_linkbot();
	printf("ok test_hw_ops_ops\n");
	return 0;
}
