/*
 * tests/test_hw_ops_config.c - Unit tests for hw_config_read, hw_config_apply,
 * hw_config_edit, and hw_config_delete.
 */
#include "mcp/hw_ops_config.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *g_fake_stdout = "";
static const char *g_fake_stderr = "";
static int g_fake_rc = 0;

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
static void reg_cb(const char *name, const char *schema, hw_ops_cfg_tool_fn fn, void *ud) {
	(void)ud;
	CHECK(name != NULL && name[0] != '\0', "tool name non-empty");
	CHECK(schema != NULL && strstr(schema, name) != NULL, "schema contains tool name");
	CHECK(fn != NULL, "handler non-null");
	g_reg_count++;
}

static void test_config_helpers(void) {
	char out[256], err[256];
	CHECK_EQ(hw_ops_validate_edge_rel_path("sites-available/test.conf", out, sizeof(out), err, sizeof(err)), 0);
	CHECK(strcmp(out, "sites-available/test.conf") == 0, "rel path preserved");
	CHECK_EQ(hw_ops_validate_edge_rel_path("../etc/passwd", out, sizeof(out), err, sizeof(err)), -1);
	CHECK_EQ(hw_ops_validate_edge_rel_path("/etc/holywisp/a.conf", out, sizeof(out), err, sizeof(err)), -1);
	CHECK_EQ(hw_ops_validate_edge_rel_path("notes.txt", out, sizeof(out), err, sizeof(err)), -1);

	CHECK_EQ(hw_ops_is_secret_env_key("API_TOKEN"), 1);
	CHECK_EQ(hw_ops_is_secret_env_key("DB_PASSWORD"), 1);
	CHECK_EQ(hw_ops_is_secret_env_key("PUBLIC_HOST"), 0);

	hw_buf red, keys;
	hw_buf_init(&red);
	hw_buf_init(&keys);
	int rcount = 0;
	CHECK_EQ(hw_ops_redact_env_content("PORT=8080\nSECRET_KEY=supersecret\n", &red, &rcount, &keys), 0);
	CHECK_EQ(rcount, 1);
	CHECK(strstr((const char *)hw_buf_head(&red), "SECRET_KEY=[REDACTED]") != NULL, "secret redacted");
	CHECK(strstr((const char *)hw_buf_head(&red), "supersecret") == NULL, "secret stripped");
	CHECK(strstr((const char *)hw_buf_head(&red), "PORT=8080") != NULL, "non-secret kept");
	hw_buf_free(&red);
	hw_buf_free(&keys);

	CHECK_EQ(hw_ops_validate_env_content("FOO=bar\n# comment\nBAZ=qux\n", err, sizeof(err)), 0);
	CHECK_EQ(hw_ops_validate_env_content("BROKEN_LINE\n", err, sizeof(err)), -1);
	CHECK_EQ(hw_ops_is_protected_core_config("holywisp.conf"), 1);
	CHECK_EQ(hw_ops_is_protected_core_site("wisp.baby"), 1);
	CHECK_EQ(hw_ops_is_protected_core_site("custom-site"), 0);

	hw_buf edited;
	hw_buf_init(&edited);
	CHECK_EQ(hw_ops_apply_config_edits("SECRET_KEY=oldval\nPORT=80\n",
	                                   "[{\"target\":\"SECRET_KEY=[REDACTED]\",\"replacement\":\"SECRET_KEY=newval\"}]",
	                                   1, "test.env", &edited, err, sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&edited), "SECRET_KEY=newval") != NULL, "redacted env edit matched");
	hw_buf_free(&edited);
}

static void test_config_tools(void) {
	g_reg_count = 0;
	CHECK_EQ(hw_ops_config_register(reg_cb, NULL), 4);
	CHECK_EQ(g_reg_count, 4);

	hw_ops_config_set_ssh_runner(fake_ssh, NULL);
	hw_buf out;
	char err[256];

	/* hw_config_read (list) */
	hw_buf_init(&out);
	g_fake_stdout = "/etc/holywisp/holywisp.conf\n===MAIN===\nlisten = 443\n";
	g_fake_stderr = "";
	g_fake_rc = 0;
	CHECK_EQ(hw_tool_config_read("{}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":true") != NULL, "config_read list ok");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"files\":[") != NULL, "config_read has files");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"mainPreview\":") != NULL, "config_read has mainPreview");
	hw_buf_free(&out);

	/* hw_config_read (.env redaction) */
	hw_buf_init(&out);
	g_fake_stdout = "APP_TOKEN=abc123\nHOST=edge\n";
	CHECK_EQ(hw_tool_config_read("{\"file\":\"app.env\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"redacted\":true") != NULL, "config_read env redacted");
	CHECK(strstr((const char *)hw_buf_head(&out), "abc123") == NULL, "config_read strips token");
	hw_buf_free(&out);

	/* hw_config_read error path */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_config_read("{\"file\":\"../secret.env\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "config_read rejects traversal");
	hw_buf_free(&out);

	/* hw_config_apply happy + error */
	hw_buf_init(&out);
	g_fake_stdout = "configuration ok";
	CHECK_EQ(hw_tool_config_apply("{\"file\":\"sites-available/demo.conf\",\"content\":\"server {}\",\"dryRun\":true}",
	                              &out, err, sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"dryRun\":true") != NULL, "config_apply dryRun ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_config_apply("{\"file\":\"sites-available/demo.conf\",\"content\":\"\"}", &out, err, sizeof(err)),
	         1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "config_apply rejects empty content");
	hw_buf_free(&out);

	/* hw_config_edit happy + error */
	hw_buf_init(&out);
	g_fake_stdout = "server { listen 80; }";
	CHECK_EQ(
	    hw_tool_config_edit(
	        "{\"file\":\"sites-available/demo.conf\",\"edits\":[{\"target\":\"listen 80;\",\"replacement\":\"listen 443;\"}],\"dryRun\":true}",
	        &out, err, sizeof(err)),
	    0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":true") != NULL, "config_edit ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_config_edit("{}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "config_edit requires file");
	hw_buf_free(&out);

	/* hw_config_delete protected + happy */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_config_delete("{\"file\":\"holywisp.conf\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "protected core config") != NULL, "config_delete protects core");
	hw_buf_free(&out);

	hw_buf_init(&out);
	g_fake_stdout = "ok";
	CHECK_EQ(hw_tool_config_delete("{\"file\":\"sites-available/demo.conf\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"deleted\":true") != NULL, "config_delete ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_config_exec("unknown_tool", "{}", &out, &is_err), -2);
	CHECK_EQ(hw_ops_config_dispatch("unknown_tool", "{}", &out, err, sizeof(err)), -1);
	size_t scount = 0;
	CHECK(hw_ops_config_schemas(&scount) != NULL && scount == 4, "config schemas count is 4");
	hw_buf_free(&out);
	hw_ops_config_set_ssh_runner(NULL, NULL);
}

int main(void) {
	RUN(test_config_helpers);
	RUN(test_config_tools);
	return 0;
}
