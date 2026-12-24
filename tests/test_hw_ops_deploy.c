/*
 * tests/test_hw_ops_deploy.c - Unit tests for hw_deploy, hw_deploy_status,
 * hw_deploy_list, hw_deploy_rollback, and hw_pm_deploy.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "mcp/hw_ops_deploy.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fake_rc = 0;
static const char *g_fake_stdout = "rel-001";
static const char *g_fake_stderr = "";

static int fake_ssh(const char *host, const char *remote_cmd, const char *stdin_data, int timeout_ms,
                    hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms, void *ud) {
	(void)host;
	(void)remote_cmd;
	(void)stdin_data;
	(void)timeout_ms;
	(void)ud;
	if (stdout_out && g_fake_stdout) hw_ops_buf_append_str(stdout_out, g_fake_stdout);
	if (stderr_out && g_fake_stderr) hw_ops_buf_append_str(stderr_out, g_fake_stderr);
	if (exit_code) *exit_code = g_fake_rc;
	if (duration_ms) *duration_ms = 5;
	return 0;
}

static int g_reg_count = 0;
static void reg_cb(const char *name, const char *schema, hw_ops_deploy_tool_fn fn, void *ud) {
	(void)ud;
	CHECK(name != NULL && name[0] != '\0', "tool name non-empty");
	CHECK(schema != NULL && strstr(schema, name) != NULL, "schema contains tool name");
	CHECK(fn != NULL, "handler non-null");
	g_reg_count++;
}

static void test_deploy_tools(void) {
	char state_dir[128];
	snprintf(state_dir, sizeof(state_dir), "/tmp/hw-ops-deploy-test-%ld", (long)getpid());
	setenv("HOLYWISP_MCP_STATE_DIR", state_dir, 1);

	g_reg_count = 0;
	CHECK_EQ(hw_ops_deploy_register(reg_cb, NULL), 7);
	CHECK_EQ(g_reg_count, 7);

	hw_ops_config_set_ssh_runner(fake_ssh, NULL);

	hw_buf out;
	char err[256];

	/* hw_deploy dryRun happy path */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy("{\"target\":\"holywisp\",\"dryRun\":true}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":true") != NULL, "deploy dryRun ok");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"jobId\":") != NULL, "deploy returns jobId");
	char *job_id = NULL;
	hw_ops_json_get_str_alloc((const char *)hw_buf_head(&out), "jobId", &job_id);
	CHECK(job_id != NULL && job_id[0] != '\0', "jobId extracted");
	hw_buf_free(&out);

	/* hw_deploy unknown target error path */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy("{\"target\":\"nonexistent\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "deploy rejects unknown target");
	hw_buf_free(&out);

	/* hw_deploy_status happy + error */
	char status_req[256];
	snprintf(status_req, sizeof(status_req), "{\"jobId\":\"%s\",\"logLines\":10}", job_id);
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy_status(status_req, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"logTail\":[") != NULL, "deploy_status has logTail");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"status\": \"succeeded\"") != NULL, "deploy_status succeeded");
	hw_buf_free(&out);
	free(job_id);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy_status("{\"jobId\":\"does-not-exist\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "deploy_status unknown job error");
	hw_buf_free(&out);

	/* hw_deploy_list */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy_list("{\"limit\":5}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"jobs\":[") != NULL, "deploy_list has jobs");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"target\":\"holywisp\"") != NULL, "deploy_list lists job");
	hw_buf_free(&out);

	/* hw_deploy_rollback happy + unsupported target */
	hw_buf_init(&out);
	g_fake_rc = 0;
	CHECK_EQ(hw_tool_deploy_rollback("{\"target\":\"holywisp\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"restoredFrom\":\"/opt/abulxt-wisp/holywisp.prev\"") != NULL,
	      "deploy_rollback restores .prev");
	hw_buf_free(&out);

	/* holt target resolves to build-c/libhw_holt.so and /usr/lib/holywisp/apps/libhw_holt.so */
	hw_buf_init(&out);
	g_fake_rc = 0;
	CHECK_EQ(hw_tool_deploy_rollback("{\"target\":\"holt\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"restoredFrom\":\"/usr/lib/holywisp/apps/libhw_holt.so.prev\"") !=
	          NULL,
	      "holt deploy_rollback uses /usr/lib/holywisp/apps/libhw_holt.so.prev");
	hw_buf_free(&out);

	{
		char holt_req[256];
		snprintf(holt_req, sizeof(holt_req), "{\"target\":\"holt\",\"mode\":\"so\",\"worktreePath\":\"%s\"}",
		         state_dir);
		hw_buf_init(&out);
		CHECK_EQ(hw_tool_deploy(holt_req, &out, err, sizeof(err)), 1);
		CHECK(strstr((const char *)hw_buf_head(&out), "build-c/libhw_holt.so") != NULL,
		      "holt deploy looks for build-c/libhw_holt.so");
		CHECK(strstr((const char *)hw_buf_head(&out), "target/release/libholt.so") == NULL,
		      "holt deploy does not look for legacy target/release/libholt.so");
		hw_buf_free(&out);
	}

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_deploy_rollback("{\"target\":\"fracital\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "deploy_rollback rejects rsync target");
	hw_buf_free(&out);

	/* krunker-frontend omits --delete to preserve edge-only assets; other rsync targets keep --delete */
	{
		const char *argv[10];
		int n = hw_ops_deploy_rsync_argv("krunker-frontend", "/src/dist/", "edge:/var/www/krunker-frontend/", argv, 10);
		CHECK_EQ(n, 7);
		int has_delete = 0;
		for (int i = 0; i < n; i++) {
			if (strcmp(argv[i], "--delete") == 0) has_delete = 1;
		}
		CHECK_EQ(has_delete, 0);

		n = hw_ops_deploy_rsync_argv("fracital", "/src/dist/", "edge:/var/www/fracital/", argv, 10);
		CHECK_EQ(n, 8);
		has_delete = 0;
		for (int i = 0; i < n; i++) {
			if (strcmp(argv[i], "--delete") == 0) has_delete = 1;
		}
		CHECK_EQ(has_delete, 1);

		CHECK_EQ(hw_ops_deploy_rsync_argv("holywisp", "/src/", "edge:/opt/", argv, 10), -1);

		hw_buf_init(&out);
		CHECK_EQ(hw_tool_deploy("{\"target\":\"krunker-frontend\",\"dryRun\":true}", &out, err, sizeof(err)), 0);
		CHECK(strstr((const char *)hw_buf_head(&out), "\"delete\":false") != NULL,
		      "krunker-frontend dryRun reports delete:false");
		hw_buf_free(&out);

		hw_buf_init(&out);
		CHECK_EQ(hw_tool_deploy("{\"target\":\"fracital\",\"dryRun\":true}", &out, err, sizeof(err)), 0);
		CHECK(strstr((const char *)hw_buf_head(&out), "\"delete\":true") != NULL,
		      "fracital dryRun reports delete:true");
		hw_buf_free(&out);
	}

	/* hw_pm_deploy error path with unsafe outDir */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_pm_deploy("{\"outDir\":\"/tmp/bad;dir\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "pm_deploy rejects unsafe outDir");
	hw_buf_free(&out);

	/* hw_pm_deploy_status and hw_pm_deploy_list argument validation & dispatch */
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_deploy_dispatch("hw_pm_deploy_status", "{\"deploymentId\":\"../bad\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "pm_deploy_status rejects unsafe id");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_deploy_dispatch("hw_pm_deploy_list", "{\"project\":\"bad/proj\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "pm_deploy_list rejects unsafe project");
	hw_buf_free(&out);

	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_deploy_exec("unknown_tool", "{}", &out, &is_err), -2);
	CHECK_EQ(hw_ops_deploy_dispatch("unknown_tool", "{}", &out, err, sizeof(err)), -1);
	size_t scount = 0;
	const char *const *schemas = hw_ops_deploy_schemas(&scount);
	CHECK(schemas != NULL && scount == 7, "deploy schemas count is 7");
	int saw_pm_status = 0, saw_pm_list = 0;
	for (size_t i = 0; i < scount; i++) {
		if (strstr(schemas[i], "\"hw_pm_deploy_status\"") != NULL) saw_pm_status = 1;
		if (strstr(schemas[i], "\"hw_pm_deploy_list\"") != NULL) saw_pm_list = 1;
	}
	CHECK(saw_pm_status && saw_pm_list, "pm_deploy_status and pm_deploy_list schemas present");
	hw_buf_free(&out);

	hw_ops_config_set_ssh_runner(NULL, NULL);
	char rm_cmd[256];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", state_dir);
	int rm_rc = system(rm_cmd);
	(void)rm_rc;
	unsetenv("HOLYWISP_MCP_STATE_DIR");
}

int main(void) {
	RUN(test_deploy_tools);
	return 0;
}
