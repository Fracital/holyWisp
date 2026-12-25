/*
 * tests/test_hw_cli_tui.c - Pure C11 tests for hw_cli_tui dispatch and edge_tui indicator parity.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "mcp/hw_cli_tui.h"
#include "npm/edge_tui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define CHECK(cond)                                                                                                    \
	do {                                                                                                           \
		if (!(cond)) {                                                                                         \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static void read_tmpfile_all(FILE *fp, char *buf, size_t cap) {
	fflush(fp);
	rewind(fp);
	size_t n = fread(buf, 1, cap - 1, fp);
	buf[n] = '\0';
}

static void test_help_parity(void) {
	FILE *fp = tmpfile();
	CHECK(fp != NULL);
	char *argv_plain[] = {(char *)"holywisp", (char *)"help", (char *)"--no-color", NULL};
	CHECK(hw_cli_cmd_help(3, argv_plain, fp) == 0);
	char out[16384];
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);

	CHECK(strstr(out, "\x1b[") == NULL);
	const char *expected[] = {
	    "holywisp list",          "holywisp stats",    "holywisp graph",         "holywisp links",
	    "holywisp filter",        "holywisp audit",    "holywisp anomalies",     "holywisp libs",
	    "holywisp test",          "holywisp auth",     "holywisp whoami",        "holywisp site",
	    "holywisp domain",        "holywisp deploy-static", "holywisp rbac",     "holywisp backup",
	    "holywisp cold",          "holywisp pm",       "holywisp npm",           "holywisp cf",
	    "holywisp ci",            "holywisp env",      "holywisp doctor|setup",  "holywisp update",
	    "holywisp version",       "holywisp completion", "holywisp mcp",         "holywisp help",
	    "NO_COLOR=1 / FORCE_COLOR=1",
	};
	for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
		CHECK(strstr(out, expected[i]) != NULL);
	}

	/* Forced color emits exact tui.mjs accent (1;38;5;51) and cyan (38;5;45). */
	fp = tmpfile();
	CHECK(fp != NULL);
	char *argv_color[] = {(char *)"holywisp", (char *)"help", (char *)"--color", NULL};
	CHECK(hw_cli_cmd_help(3, argv_color, fp) == 0);
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	CHECK(strstr(out, "\x1b[1;38;5;51m") != NULL);
	CHECK(strstr(out, "\x1b[38;5;45m") != NULL);
}

static void test_site_name_safety(void) {
	CHECK(hw_cli_is_safe_site_name("my-site.example") == 1);
	CHECK(hw_cli_is_safe_site_name("app_1") == 1);
	CHECK(hw_cli_is_safe_site_name("") == 0);
	CHECK(hw_cli_is_safe_site_name("../etc") == 0);
	CHECK(hw_cli_is_safe_site_name("foo..bar") == 0);
	CHECK(hw_cli_is_safe_site_name("foo/bar") == 0);
	CHECK(hw_cli_is_safe_site_name("-leading") == 0);
}

static void test_auth_missing_key(void) {
	FILE *fp = tmpfile();
	CHECK(fp != NULL);
	char *argv[] = {
	    (char *)"holywisp", (char *)"auth", (char *)"-i", (char *)"/tmp/does-not-exist-hw-key-9999",
	    (char *)"--json",   NULL,
	};
	CHECK(hw_cli_cmd_auth(5, argv, fp) == 1);
	char out[1024];
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	CHECK(strstr(out, "\"ok\":false") != NULL);
	CHECK(strstr(out, "SSH private key not found") != NULL);
}

static void test_deploy_static_validation(void) {
	char out[1024];

	/* Missing args. */
	FILE *fp = tmpfile();
	CHECK(fp != NULL);
	char *argv_usage[] = {(char *)"holywisp", (char *)"deploy-static", (char *)"--json", NULL};
	CHECK(hw_cli_cmd_deploy_static(3, argv_usage, fp) == 1);
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	CHECK(strstr(out, "Usage: holywisp deploy-static") != NULL);

	/* Unsafe site name. */
	fp = tmpfile();
	CHECK(fp != NULL);
	char *argv_bad[] = {(char *)"holywisp", (char *)"deploy-static", (char *)"../bad", (char *)"/tmp",
	                    (char *)"--json", NULL};
	CHECK(hw_cli_cmd_deploy_static(5, argv_bad, fp) == 1);
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	CHECK(strstr(out, "Invalid site name") != NULL);

	/* Missing index.html in valid temp dir. */
	char tmpl[] = "/tmp/hw_deploy_test_XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	fp = tmpfile();
	CHECK(fp != NULL);
	char *argv_no_idx[] = {(char *)"holywisp", (char *)"deploy-static", (char *)"demo-site", dir, (char *)"--json",
	                       NULL};
	CHECK(hw_cli_cmd_deploy_static(5, argv_no_idx, fp) == 1);
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	(void)rmdir(dir);
	CHECK(strstr(out, "missing index.html") != NULL);
}

static void test_completion_install(void) {
	char tmpl[] = "/tmp/hw_comp_test_XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);

	FILE *fp = tmpfile();
	CHECK(fp != NULL);
	char *argv[] = {(char *)"holywisp", (char *)"completion", (char *)"install", (char *)"--dir", dir,
	                (char *)"--json", NULL};
	CHECK(hw_cli_cmd_completion_install(6, argv, fp) == 0);
	char out[1024];
	read_tmpfile_all(fp, out, sizeof(out));
	fclose(fp);
	CHECK(strstr(out, "\"installed\":true") != NULL);

	char path[512];
	snprintf(path, sizeof(path), "%s/holywisp", dir);
	FILE *cf = fopen(path, "r");
	CHECK(cf != NULL);
	char script[8192];
	size_t n = fread(script, 1, sizeof(script) - 1, cf);
	script[n] = '\0';
	fclose(cf);
	CHECK(strstr(script, "_holywisp_complete") != NULL);
	CHECK(strstr(script, "--watch") != NULL);
	CHECK(strstr(script, "--width") != NULL);
	CHECK(strstr(script, "install") != NULL);
	(void)unlink(path);
	(void)rmdir(dir);
}

static void test_tui_indicators_and_no_color(void) {
	hw_etui_theme plain = {.color = 0, .width = 80};
	hw_etui_theme color = {.color = 1, .width = 80};
	char buf[512];

	/* Badges */
	hw_etui_badge(&plain, "OK", HW_ETUI_TONE_OK, buf, sizeof(buf));
	CHECK(strcmp(buf, "[OK]") == 0);
	hw_etui_badge(&color, "OK", HW_ETUI_TONE_OK, buf, sizeof(buf));
	CHECK(strstr(buf, "\x1b[1;30;48;5;84m OK \x1b[0m") != NULL);

	/* Progress bar uses block glyphs (U+2588 / U+2591) */
	hw_etui_render_bar(&plain, 50.0, 10, 70.0, 90.0, HW_ETUI_TONE_NONE, buf, sizeof(buf));
	CHECK(strstr(buf, "\x1b[") == NULL);
	CHECK(strstr(buf, "\xe2\x96\x88") != NULL);
	CHECK(strstr(buf, "\xe2\x96\x91") != NULL);

	/* Sparkline */
	double vals[4] = {0.0, 25.0, 50.0, 100.0};
	hw_etui_render_sparkline(&plain, vals, 4, 8, 100.0, HW_ETUI_TONE_CYAN, buf, sizeof(buf));
	CHECK(strstr(buf, "\x1b[") == NULL);
	CHECK(strstr(buf, "\xe2\x96\x81") != NULL);
	CHECK(strstr(buf, "\xe2\x96\x88") != NULL);

	/* Braille chart */
	char row_storage[6][768];
	char *rows[6];
	for (int i = 0; i < 6; i++) rows[i] = row_storage[i];
	size_t n_lines = hw_etui_render_braille_chart(&plain, vals, 4, 40, 4, 0.0, 100.0, HW_ETUI_TONE_CYAN, NULL, rows, 6,
	                                              sizeof(row_storage[0]));
	CHECK(n_lines == 5);
	CHECK(strstr(rows[0], "\xe2\x94\x82") != NULL);
	CHECK(strstr(rows[4], "\xe2\x94\x94") != NULL);

	/* NO_COLOR=1 overrides FORCE_COLOR=1 */
	CHECK(setenv("FORCE_COLOR", "1", 1) == 0);
	CHECK(setenv("NO_COLOR", "1", 1) == 0);
	CHECK(hw_etui_should_color(-1, 0, NULL, stdout) == 0);
	CHECK(unsetenv("NO_COLOR") == 0);
	CHECK(hw_etui_should_color(-1, 0, NULL, stdout) == 1);
	CHECK(unsetenv("FORCE_COLOR") == 0);
}

int main(void) {
	test_help_parity();
	test_site_name_safety();
	test_auth_missing_key();
	test_deploy_static_validation();
	test_completion_install();
	test_tui_indicators_and_no_color();
	puts("test_hw_cli_tui: ok");
	return 0;
}
