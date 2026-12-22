/*
 * tests/test_hw_ops_service.c - Unit tests for hw_services_list, hw_service_add,
 * hw_service_delete, hw_site_toggle, hw_cloak, and hw_domain.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "mcp/hw_ops_service.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fake_rc = 0;
static const char *g_fake_stdout = "ok";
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
static void reg_cb(const char *name, const char *schema, hw_ops_svc_tool_fn fn, void *ud) {
	(void)ud;
	CHECK(name != NULL && name[0] != '\0', "tool name non-empty");
	CHECK(schema != NULL && strstr(schema, name) != NULL, "schema contains tool name");
	CHECK(fn != NULL, "handler non-null");
	g_reg_count++;
}

static void test_service_helpers(void) {
	CHECK_EQ(hw_ops_is_safe_site_name("demo-site.1"), 1);
	CHECK_EQ(hw_ops_is_safe_site_name("../bad"), 0);
	CHECK_EQ(hw_ops_is_safe_unit_name("demo.service"), 1);
	CHECK_EQ(hw_ops_is_safe_unit_name("demo"), 0);
	CHECK_EQ(hw_ops_is_safe_domain("play.example.com"), 1);
	CHECK_EQ(hw_ops_is_safe_domain("bad;domain"), 0);

	hw_buf tpl;
	hw_buf_init(&tpl);
	char err[256];
	CHECK_EQ(hw_ops_build_site_config_template("demo", NULL, "/srv/demo", NULL, "auto", 1, 443, NULL, &tpl, err,
	                                           sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&tpl), "demo.int.eli.gift") != NULL, "defaults to int.eli.gift");
	CHECK(strstr((const char *)hw_buf_head(&tpl), "deny all;") != NULL, "private ACL included");
	CHECK(strstr((const char *)hw_buf_head(&tpl), "Cross-Origin-Opener-Policy") != NULL, "COOP header included");
	hw_buf_free(&tpl);

	hw_buf unit;
	hw_buf_init(&unit);
	CHECK_EQ(hw_ops_build_systemd_unit("demo.service", "Demo svc", "/usr/bin/demo", "/srv/demo", "demo", "always", NULL,
	                                   &unit, err, sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&unit), "ExecStart=/usr/bin/demo") != NULL, "systemd ExecStart");
	hw_buf_free(&unit);
}

static void test_service_tools(void) {
	char svc_file[128];
	snprintf(svc_file, sizeof(svc_file), "/tmp/hw-ops-svc-%ld.json", (long)getpid());
	setenv("HOLYWISP_MCP_SERVICES_FILE", svc_file, 1);

	g_reg_count = 0;
	CHECK_EQ(hw_ops_service_register(reg_cb, NULL), 6);
	CHECK_EQ(g_reg_count, 6);

	hw_ops_config_set_ssh_runner(fake_ssh, NULL);
	hw_buf out;
	char err[256];

	/* hw_services_list */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_services_list("{}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"projects\":[") != NULL, "services_list has projects");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"coreUnits\":[") != NULL, "services_list has coreUnits");
	hw_buf_free(&out);

	/* hw_service_add (site dryRun + registry + error) */
	hw_buf_init(&out);
	g_fake_rc = 0;
	g_fake_stdout = "ok";
	CHECK_EQ(hw_tool_service_add("{\"kind\":\"site\",\"name\":\"demo\",\"root\":\"/srv/demo\",\"dryRun\":true}", &out,
	                             err, sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"liveUrl\":\"https://demo.int.eli.gift/\"") != NULL,
	      "service_add returns liveUrl");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"visibility\":\"private\"") != NULL,
	      "service_add defaults private");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_service_add("{\"kind\":\"registry\",\"name\":\"my-app\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":true") != NULL, "service_add registry ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_service_add("{\"kind\":\"site\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "service_add requires name");
	hw_buf_free(&out);

	/* hw_service_delete (protected core site + happy) */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_service_delete("{\"kind\":\"site\",\"name\":\"fracital\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "core site") != NULL, "service_delete protects core site");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_service_delete("{\"kind\":\"site\",\"name\":\"demo\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"deleted\":true") != NULL, "service_delete ok");
	hw_buf_free(&out);

	/* hw_site_toggle happy + error */
	hw_buf_init(&out);
	CHECK_EQ(hw_tool_site_toggle("{\"site\":\"demo\",\"enabled\":true}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"enabled\":true") != NULL, "site_toggle ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_site_toggle("{\"site\":\"../bad\",\"enabled\":true}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "site_toggle rejects traversal");
	hw_buf_free(&out);

	/* hw_cloak list + invalid action */
	hw_buf_init(&out);
	g_fake_stdout = "example.org\n===SITES===\ncloak-example.org.conf\n";
	CHECK_EQ(hw_tool_cloak("{\"action\":\"list\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"domain\":\"example.org\"") != NULL, "cloak list ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_cloak("{\"action\":\"bogus\",\"domain\":\"example.org\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "cloak rejects bogus action");
	hw_buf_free(&out);

	/* hw_domain list + switch_frontend + error */
	hw_buf_init(&out);
	g_fake_stdout = "fracital.conf|server_name fracit.al;\n";
	CHECK_EQ(hw_tool_domain("{\"action\":\"list\"}", &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"file\":\"fracital.conf\"") != NULL, "domain list ok");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_domain("{\"action\":\"switch_frontend\",\"site\":\"demo\",\"frontend\":\"vibeos\"}", &out, err,
	                        sizeof(err)),
	         0);
	CHECK(strstr((const char *)hw_buf_head(&out), "/var/cache/holywisp/vibeos/current") != NULL,
	      "domain switch_frontend resolves vibeos");
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_tool_domain("{\"action\":\"add\",\"domain\":\"bad\"}", &out, err, sizeof(err)), 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false") != NULL, "domain rejects invalid domain");
	hw_buf_free(&out);

	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_service_exec("unknown_tool", "{}", &out, &is_err), -2);
	CHECK_EQ(hw_ops_service_dispatch("unknown_tool", "{}", &out, err, sizeof(err)), -1);
	size_t scount = 0;
	CHECK(hw_ops_service_schemas(&scount) != NULL && scount == 6, "service schemas count is 6");
	hw_buf_free(&out);

	hw_ops_config_set_ssh_runner(NULL, NULL);
	unlink(svc_file);
	unsetenv("HOLYWISP_MCP_SERVICES_FILE");
}

int main(void) {
	RUN(test_service_helpers);
	RUN(test_service_tools);
	return 0;
}
