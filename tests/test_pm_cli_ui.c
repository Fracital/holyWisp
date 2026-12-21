/*
 * tests/test_pm_cli_ui.c - Unit tests for src/npm/term_ui.h and the upgraded
 *   holywisp pm CLI formatters (list, info, search, status, help).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "npm/term_ui.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern int hw_hnpm_format_pm_list(const char *catalog_json, size_t len, const hw_tui_ctx *ctx, time_t now);
extern int hw_hnpm_format_pm_info(const char *packument_json, size_t len, const char *registry, const hw_tui_ctx *ctx,
                                  time_t now);
extern int hw_hnpm_format_pm_search(const char *json, size_t len, const char *query, const hw_tui_ctx *ctx, time_t now);
extern int hw_hnpm_format_pm_status(const char *catalog_json, size_t len, const char *registry, int has_token,
                                    const char *cas_dir, long latency_ms, long http_status, const hw_tui_ctx *ctx,
                                    time_t now);
extern int hw_hnpm_format_help(const hw_tui_ctx *ctx, int pm_only);

static FILE *open_mem_tmp(char path_out[128]) {
	hw_test_tmp(path_out, 128, "pm-cli-ui");
	int fd = mkstemp(path_out);
	CHECK(fd >= 0, "mkstemp");
	FILE *f = fdopen(fd, "w+");
	CHECK(f != NULL, "fdopen");
	return f;
}

static size_t read_and_close_tmp(FILE *f, const char *path, char *buf, size_t cap) {
	fflush(f);
	rewind(f);
	size_t n = fread(buf, 1, cap - 1, f);
	buf[n] = '\0';
	fclose(f);
	unlink(path);
	return n;
}

static time_t make_utc(int Y, int M, int D, int h, int m, int s) {
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	tm_utc.tm_year = Y - 1900;
	tm_utc.tm_mon = M - 1;
	tm_utc.tm_mday = D;
	tm_utc.tm_hour = h;
	tm_utc.tm_min = m;
	tm_utc.tm_sec = s;
	return timegm(&tm_utc);
}

static void test_term_ui_primitives(void) {
	/* Non-TTY file auto-detects color=0, links=0. */
	char path[128];
	FILE *f = open_mem_tmp(path);
	hw_tui_ctx auto_ctx;
	hw_tui_init(&auto_ctx, f);
	CHECK_EQ(auto_ctx.is_tty, 0);
	CHECK_EQ(auto_ctx.color, 0);
	CHECK_EQ(auto_ctx.links, 0);

	/* NO_COLOR="" (empty string) and NO_COLOR="1" both disable color per no-color.org. */
	setenv("NO_COLOR", "", 1);
	hw_tui_init(&auto_ctx, f);
	CHECK_EQ(auto_ctx.color, 0);
	CHECK_EQ(auto_ctx.links, 0);
	setenv("NO_COLOR", "1", 1);
	hw_tui_init(&auto_ctx, f);
	CHECK_EQ(auto_ctx.color, 0);
	unsetenv("NO_COLOR");
	fclose(f);
	unlink(path);

	/* Visible width ignores CSI SGR and OSC 8 sequences. */
	hw_tui_ctx tty_ctx;
	hw_tui_init_forced(&tty_ctx, stdout, 1, 1);

	char pill[128];
	hw_tui_fmt_pill(&tty_ctx, HW_TUI_PILL_VERIFIED, "VERIFIED", pill, sizeof(pill));
	CHECK(strstr(pill, "\x1b[") != NULL, "TTY pill should emit ANSI SGR");
	CHECK_EQ(hw_tui_visible_len(pill), strlen("[VERIFIED]"));

	char link[256];
	hw_tui_fmt_maintainer(&tty_ctx, 0, link, sizeof(link));
	CHECK(strstr(link, "\x1b]8;;https://pm.eli.gift/e9x\x1b\\") != NULL, "TTY maintainer must use OSC 8");
	CHECK_EQ(hw_tui_visible_len(link), strlen("@e9x"));

	/* Plain mode omits all ESC sequences and includes URL when requested. */
	hw_tui_ctx plain_ctx;
	hw_tui_init_forced(&plain_ctx, stdout, 0, 0);
	hw_tui_fmt_maintainer(&plain_ctx, 1, link, sizeof(link));
	CHECK(strchr(link, 0x1b) == NULL, "plain maintainer must have zero ESC bytes");
	CHECK_STR(link, "@e9x (https://pm.eli.gift/e9x)");

	/* Byte, duration, relative+ISO age, and capacity bar formatters. */
	char buf[128];
	hw_tui_fmt_bytes(512, buf, sizeof(buf));
	CHECK_STR(buf, "512 B");
	hw_tui_fmt_bytes(2048, buf, sizeof(buf));
	CHECK_STR(buf, "2.0 KB");
	hw_tui_fmt_bytes(1103679, buf, sizeof(buf));
	CHECK_STR(buf, "1.05 MB");

	time_t now = make_utc(2026, 12, 20, 4, 30, 0);
	hw_tui_fmt_iso_age("2026-12-20T02:15:00Z", now, buf, sizeof(buf));
	CHECK_STR(buf, "2h 15m ago (2026-12-20)");

	hw_tui_fmt_bar(&plain_ctx, 0.75, 8, buf, sizeof(buf));
	CHECK_STR(buf, "[######..] 75%");

	printf("ok term_ui_primitives\n");
}

static const char *SAMPLE_CATALOG =
    "{\"deployedAt\":\"2026-12-20T04:24:25Z\",\"packages\":["
    "{\"name\":\"holywisp\",\"latest\":\"0.5.6\",\"visibility\":\"public\",\"size\":1103679,"
    "\"updated\":\"2026-12-20T01:22:32Z\",\"publishedAt\":\"2026-12-20T01:22:32Z\"},"
    "{\"name\":\"@sysce/stomp\",\"latest\":\"4.2.0\",\"visibility\":\"public\",\"size\":17316358,"
    "\"updated\":\"2026-12-20T01:27:43Z\",\"publishedAt\":\"2026-12-20T01:27:43Z\"},"
    "{\"name\":\"unsigned-demo\",\"latest\":\"0.1.0\",\"visibility\":\"public\",\"size\":0,"
    "\"verified\":false,\"publishedAt\":\"2026-12-19T12:00:00Z\"}"
    "]}";

static void test_pm_list_plain_and_tty(void) {
	time_t now = make_utc(2026, 12, 20, 5, 0, 0);
	char path[128], out[8192];

	/* Plain / non-TTY mode: zero ESC bytes, plain @e9x + URL, pills, sizes, ISO dates. */
	FILE *f = open_mem_tmp(path);
	hw_tui_ctx plain;
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_list(SAMPLE_CATALOG, strlen(SAMPLE_CATALOG), &plain, now), 0);
	read_and_close_tmp(f, path, out, sizeof(out));

	CHECK(strchr(out, 0x1b) == NULL, "plain pm list must not emit ANSI/OSC escapes");
	CHECK(strstr(out, "holywisp") != NULL, "missing holywisp row");
	CHECK(strstr(out, "@sysce/stomp") != NULL, "missing @sysce/stomp row");
	CHECK(strstr(out, "[VERIFIED]") != NULL, "missing VERIFIED pill");
	CHECK(strstr(out, "[UNSIGNED]") != NULL, "missing UNSIGNED pill");
	CHECK(strstr(out, "@e9x") != NULL, "missing @e9x handle");
	CHECK(strstr(out, "https://pm.eli.gift/e9x") != NULL, "missing plain maintainer URL");
	CHECK(strstr(out, "2026-12-20") != NULL, "missing ISO date");
	CHECK(strstr(out, "1.05 MB") != NULL, "missing human-readable size");
	CHECK(strstr(out, "3 packages (2 verified)") != NULL, "missing summary footer counts");

	/* TTY mode: emits ANSI SGR and OSC 8 hyperlinks. */
	f = open_mem_tmp(path);
	hw_tui_ctx tty;
	hw_tui_init_forced(&tty, f, 1, 1);
	CHECK_EQ(hw_hnpm_format_pm_list(SAMPLE_CATALOG, strlen(SAMPLE_CATALOG), &tty, now), 0);
	read_and_close_tmp(f, path, out, sizeof(out));

	CHECK(strstr(out, "\x1b]8;;https://pm.eli.gift/e9x\x1b\\") != NULL, "TTY pm list must emit OSC 8 link");
	CHECK(strstr(out, "\x1b[") != NULL, "TTY pm list must emit ANSI colors");
	printf("ok pm_list_plain_and_tty\n");
}

static void test_pm_info_search_status_help(void) {
	time_t now = make_utc(2026, 12, 20, 5, 0, 0);
	char path[128], out[8192];

	const char *packument =
	    "{\"name\":\"holywisp\",\"visibility\":\"public\",\"dist-tags\":{\"latest\":\"0.5.6\"},"
	    "\"time\":{\"0.5.6\":1797729752},\"versions\":{\"0.5.6\":{\"name\":\"holywisp\",\"version\":\"0.5.6\","
	    "\"dist\":{\"shasum\":\"ecc2044b99c36b05bdc70a4d4346332cfe8a24bc\","
	    "\"integrity\":\"sha512-+cROAKU22rfXmnHPT0k0QblAD07dqbP6lOTaKNqLZ0==\","
	    "\"tarball\":\"https://pm.eli.gift/sha512/f9/c4/test.tgz\",\"size\":1103679}}}}";

	/* pm info */
	FILE *f = open_mem_tmp(path);
	hw_tui_ctx plain;
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_info(packument, strlen(packument), "https://pm.eli.gift/", &plain, now), 0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strchr(out, 0x1b) == NULL, "plain pm info must not emit escapes");
	CHECK(strstr(out, "[VERIFIED]") != NULL, "pm info verified pill");
	CHECK(strstr(out, "@e9x (https://pm.eli.gift/e9x)") != NULL, "pm info maintainer");
	CHECK(strstr(out, "2026-12-20") != NULL, "pm info ISO date");
	CHECK(strstr(out, "1.05 MB") != NULL, "pm info size");

	/* pm search matching & empty */
	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_search(SAMPLE_CATALOG, strlen(SAMPLE_CATALOG), "STOMP", &plain, now), 0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "@sysce/stomp") != NULL, "pm search matched @sysce/stomp");
	CHECK(strstr(out, "unsigned-demo") == NULL, "pm search filtered out non-matching unsigned-demo");
	CHECK(strstr(out, "0.5.6") == NULL, "pm search filtered out non-matching holywisp@0.5.6");
	CHECK(strstr(out, "1 matches (1 verified)") != NULL, "pm search count");
	CHECK(strstr(out, "https://pm.eli.gift/e9x") != NULL, "pm search maintainer URL");

	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_search(SAMPLE_CATALOG, strlen(SAMPLE_CATALOG), "nonexistent-xyz", &plain, now), 0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "0 matches") != NULL, "empty search count");
	CHECK(strstr(out, "hint:") != NULL, "empty search next-step hint");

	/* pm status healthy & error */
	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_status(SAMPLE_CATALOG, strlen(SAMPLE_CATALOG), "https://pm.eli.gift/", 1, "/tmp/cas", 42,
	                                  200, &plain, now),
	         0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "[UP-TO-DATE]") != NULL, "pm status UP-TO-DATE pill");
	CHECK(strstr(out, "@e9x (https://pm.eli.gift/e9x)") != NULL, "pm status maintainer");
	CHECK(strstr(out, "2026-12-20") != NULL, "pm status ISO date");
	CHECK(strstr(out, "3 total (2 verified, 1 unsigned)") != NULL, "pm status counts");
	CHECK(strstr(out, "67%") != NULL, "pm status verified bar");

	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_pm_status(NULL, 0, "https://pm.eli.gift/", 0, "/tmp/cas", 0, 503, &plain, now), 1);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "[ERROR]") != NULL, "pm status ERROR pill");
	CHECK(strstr(out, "hint:") != NULL, "pm status error hint");

	/* help & pm help */
	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_help(&plain, 0), 0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "cold status") != NULL, "holywisp help lists cold");
	CHECK(strstr(out, "pm list") != NULL, "holywisp help lists pm");
	CHECK(strstr(out, "@e9x (https://pm.eli.gift/e9x)") != NULL, "holywisp help maintainer");

	f = open_mem_tmp(path);
	hw_tui_init_forced(&plain, f, 0, 0);
	CHECK_EQ(hw_hnpm_format_help(&plain, 1), 0);
	read_and_close_tmp(f, path, out, sizeof(out));
	CHECK(strstr(out, "pm deploy") != NULL, "pm help lists pm deploy");
	CHECK(strstr(out, "NO_COLOR") != NULL, "pm help documents NO_COLOR");

	printf("ok pm_info_search_status_help\n");
}

int main(void) {
	test_term_ui_primitives();
	test_pm_list_plain_and_tty();
	test_pm_info_search_status_help();
	return 0;
}
