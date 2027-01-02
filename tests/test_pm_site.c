/*
 * tests/test_pm_site.c - Unit tests for pm.eli.gift icon, favicon, and CSS rules
 *   in src/npm/pm_site.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/sha512.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const char *hw_pm_site_default_favicon_src(void);
extern const char *hw_pm_site_resolve_icon_src_buf(const char *pkg_name, char *out, size_t cap);
extern const char *hw_pm_site_resolve_icon_src(const char *pkg_name);
extern int hw_pm_site_icon_has_white_bg(const char *pkg_name);
extern const char *hw_pm_site_icon_css_override(void);
extern int hw_pm_site_resolve_cache_dir(char *out, size_t cap);
extern int hw_pm_site_cas_extract_hex(const char *tkey, char out_hex[129]);
extern int hw_pm_site_file_matches_sha512(const char *path, const char expected_hex[129], size_t *out_size);

static char *read_all_file(const char *path, size_t *out_len) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[n] = '\0';
	if (out_len) *out_len = n;
	return buf;
}

static void test_favicon_and_vibeos_asset(void) {
	const char *fav = hw_pm_site_default_favicon_src();
	CHECK(fav != NULL, "default favicon source must be non-NULL");
	CHECK(strstr(fav, "brand/holywisp.png") != NULL, "default favicon must point at brand/holywisp.png");

	size_t flen = 0;
	char *fbuf = read_all_file(fav, &flen);
	CHECK(fbuf != NULL && flen >= 8, "holywisp.png must be readable");
	static const uint8_t PNG_SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	CHECK(memcmp(fbuf, PNG_SIG, 8) == 0, "holywisp.png must have valid PNG signature");
	free(fbuf);

	/* Unscoped vibeOS/vibeDOS packages keep the computer logo. */
	const char *vibe = hw_pm_site_resolve_icon_src("vibeos");
	CHECK(vibe != NULL && strstr(vibe, "src/npm/assets/vibeos-computer.png") != NULL,
	      "vibeos must still use vibeos-computer.png");
	CHECK_STR(hw_pm_site_resolve_icon_src("vibedos"), vibe);
	CHECK_STR(hw_pm_site_resolve_icon_src("vibebox"), vibe);
	printf("ok favicon_and_vibeos_asset\n");
}

static void test_sysce_scope_and_holywisp_icon(void) {
	const char *stomp = hw_pm_site_resolve_icon_src("@sysce/stomp");
	const char *hw = hw_pm_site_resolve_icon_src("holywisp");
	const char *est = hw_pm_site_resolve_icon_src("@sysce/estrogen");
	const char *vos = hw_pm_site_resolve_icon_src("@sysce/vibeos");
	const char *vbox = hw_pm_site_resolve_icon_src("@sysce/vibebox");
	const char *future = hw_pm_site_resolve_icon_src("@sysce/future-pkg");

	CHECK(stomp != NULL, "@sysce/stomp icon must be non-NULL");
	CHECK(strstr(stomp, "src/npm/assets/systemya-blue.svg") != NULL,
	      "@sysce/stomp must use src/npm/assets/systemya-blue.svg");
	CHECK(hw != NULL && strstr(hw, "brand/holywisp.png") != NULL, "holywisp must use brand/holywisp.png");
	CHECK(strstr(hw_pm_site_default_favicon_src(), "brand/holywisp.png") != NULL,
	      "pm.eli.gift default favicon must use brand/holywisp.png");
	CHECK(est != NULL && strcmp(est, stomp) != 0, "@sysce/estrogen must not share the SystemYA icon");
	CHECK(strstr(est, "brand/estrogen.png") != NULL, "@sysce/estrogen must use its own estrogen.png");
	CHECK_STR(hw_pm_site_resolve_icon_src("@sysce/js2wasm"), hw_pm_site_resolve_icon_src("js2wasm"));
	CHECK(hw_pm_site_resolve_icon_src("js2wasm") != NULL &&
	          strstr(hw_pm_site_resolve_icon_src("js2wasm"), "brand/js2wasm.svg") != NULL,
	      "js2wasm must declare its own icon");
	CHECK(stomp != hw && est != hw && est != stomp, "distinct icon paths must not alias");
	CHECK_STR(vos, stomp);
	CHECK_STR(vbox, stomp);
	CHECK_STR(future, stomp);

	char b1[4096], b2[4096];
	const char *r1 = hw_pm_site_resolve_icon_src_buf("holywisp", b1, sizeof(b1));
	const char *r2 = hw_pm_site_resolve_icon_src_buf("@sysce/stomp", b2, sizeof(b2));
	CHECK(r1 == b1 && r2 == b2, "resolve_icon_src_buf must write into caller buffers");
	CHECK(strstr(r1, "brand/holywisp.png") != NULL && strstr(r2, "src/npm/assets/systemya-blue.svg") != NULL,
	      "resolve_icon_src_buf results must remain independent");

	size_t slen = 0;
	char *svg = read_all_file(stomp, &slen);
	CHECK(svg != NULL && slen > 0, "systemya-blue.svg must be readable");
	CHECK(strstr(svg, "#000099") != NULL, "systemya-blue.svg must include primary blue #000099");
	CHECK(strstr(svg, "#4444cc") != NULL, "systemya-blue.svg must include secondary blue #4444cc");
	CHECK(strstr(svg, "#555555") == NULL, "systemya-blue.svg must not use dimmed grey");
	CHECK(strstr(svg, "#ffffff") == NULL, "systemya-blue.svg must not bake in a white background");
	free(svg);
	printf("ok sysce_scope_and_holywisp_icon\n");
}

static void test_white_background_and_border_rules(void) {
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@mercuryworkshop/scramjet"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@mercuryworkshop/epoxy-transport"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@mercuryworkshop/future"), 0);

	CHECK_EQ(hw_pm_site_icon_has_white_bg("holywisp"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@sysce/stomp"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@sysce/estrogen"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("vibedos"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("krunknative"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("tor-js"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg("@holyunblocker/sdk"), 0);
	CHECK_EQ(hw_pm_site_icon_has_white_bg(NULL), 0);

	const char *css = hw_pm_site_icon_css_override();
	CHECK(css != NULL, "icon CSS override must be non-NULL");
	CHECK(strstr(css, "border: none;") != NULL, "icon CSS override must remove icon border");
	CHECK(strstr(css, "padding: 0;") != NULL, "icon CSS override must remove icon padding");
	CHECK(strstr(css, "background: transparent;") != NULL, "icon CSS override must clear default white background");
	CHECK(strstr(css, ".pkg-icon-mw") == NULL && strstr(css, "background: #fff;") == NULL,
	      "icon CSS override must not add a white background to Mercury Workshop");
	printf("ok white_background_and_border_rules\n");
}

static void test_cas_helpers(void) {
	static const uint8_t sample[] = "holywisp-pm-cas-test-payload";
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512(sample, sizeof(sample) - 1, digest);
	static const char HEX[] = "0123456789abcdef";
	char expected[129];
	for (size_t i = 0; i < HW_SHA512_LEN; i++) {
		expected[i * 2] = HEX[(digest[i] >> 4) & 0x0fu];
		expected[i * 2 + 1] = HEX[digest[i] & 0x0fu];
	}
	expected[128] = '\0';

	char tkey[256];
	snprintf(tkey, sizeof(tkey), "/sha512/%.2s/%.2s/%s.tgz", expected, expected + 2, expected);
	char got[129];
	CHECK_EQ(hw_pm_site_cas_extract_hex(tkey, got), 0);
	CHECK_STR(got, expected);

	CHECK_EQ(hw_pm_site_cas_extract_hex("/sha512/../ab/nothex.tgz", got), -1);
	CHECK_EQ(hw_pm_site_cas_extract_hex("/other/path.tgz", got), -1);

	char tmpl[128];
	hw_test_tmp(tmpl, sizeof(tmpl), "pm-cas");
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0, "mkstemp must succeed");
	CHECK_EQ(write(fd, sample, sizeof(sample) - 1), (ssize_t)(sizeof(sample) - 1));
	close(fd);

	size_t sz = 0;
	CHECK_EQ(hw_pm_site_file_matches_sha512(tmpl, expected, &sz), 1);
	CHECK_EQ(sz, sizeof(sample) - 1);

	char wrong[129];
	memcpy(wrong, expected, sizeof(wrong));
	wrong[0] = (wrong[0] == '0') ? '1' : '0';
	CHECK_EQ(hw_pm_site_file_matches_sha512(tmpl, wrong, &sz), 0);
	unlink(tmpl);

	const char *old_env = getenv("PM_CACHE_DIR");
	char saved[512] = "";
	if (old_env) snprintf(saved, sizeof(saved), "%s", old_env);
	setenv("PM_CACHE_DIR", "/tmp/hw-pm-cache-test", 1);
	char cdir[256];
	CHECK_EQ(hw_pm_site_resolve_cache_dir(cdir, sizeof(cdir)), 0);
	CHECK_STR(cdir, "/tmp/hw-pm-cache-test");
	setenv("PM_CACHE_DIR", "none", 1);
	CHECK_EQ(hw_pm_site_resolve_cache_dir(cdir, sizeof(cdir)), -1);
	if (old_env)
		setenv("PM_CACHE_DIR", saved, 1);
	else
		unsetenv("PM_CACHE_DIR");
	printf("ok cas_helpers\n");
}

int main(void) {
	test_cas_helpers();
	test_favicon_and_vibeos_asset();
	test_sysce_scope_and_holywisp_icon();
	test_white_background_and_border_rules();
	return 0;
}
