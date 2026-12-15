/*
 * tests/test_bundler.c - Unit tests for native C11 `holywisp build` minifier & content-hasher.
 */
#include "server/bundler.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void test_minify_css_and_js(void) {
	const char *css = "/* comment */\nbody {\n  color: #fff;\n  content: \"/* keep */\";\n}\n";
	uint8_t out[256];
	size_t out_len = 0;
	CHECK_EQ(hw_minify_css((const uint8_t *)css, strlen(css), out, sizeof(out), &out_len), 0);
	out[out_len] = '\0';
	CHECK(strstr((const char *)out, "/* comment */") == NULL, "css comment stripped");
	CHECK(strstr((const char *)out, "/* keep */") != NULL, "css string preserved");
	CHECK(strstr((const char *)out, "body{color:#fff;content:\"/* keep */\";}") != NULL, "css minified: %s",
	      (const char *)out);

	const char *js = "// header comment\nconst url = \"https://wisp.baby/\";\n/* block */\n  return url;\n";
	CHECK_EQ(hw_minify_js((const uint8_t *)js, strlen(js), out, sizeof(out), &out_len), 0);
	out[out_len] = '\0';
	CHECK(strstr((const char *)out, "header comment") == NULL, "js line comment stripped");
	CHECK(strstr((const char *)out, "/* block */") == NULL, "js block comment stripped");
	CHECK(strstr((const char *)out, "https://wisp.baby/") != NULL, "js url preserved");
	CHECK(strstr((const char *)out, "return url;") != NULL, "js code preserved");
}

static void test_bundle_build_hashed_and_manifest(void) {
	char src_dir[] = "/tmp/hw-bundle-src-XXXXXX";
	char out_dir[] = "/tmp/hw-bundle-out-XXXXXX";
	CHECK(mkdtemp(src_dir) != NULL, "mkdtemp src");
	CHECK(mkdtemp(out_dir) != NULL, "mkdtemp out");

	char path[512];
	snprintf(path, sizeof(path), "%s/app.css", src_dir);
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "open css");
	fputs("/* banner */ body { background: #000; }\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/app.js", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "open js");
	fputs("// hi\nconsole.log('ok');\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/index.html", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "open html");
	fputs("<!doctype html><link rel=\"stylesheet\" href=\"/app.css\"><script src=\"/app.js\"></script>\n", f);
	fclose(f);

	hw_bundle_opts opts;
	hw_bundle_opts_defaults(&opts);
	opts.src_dir = src_dir;
	opts.out_dir = out_dir;
	hw_bundle_result res;
	char err[256] = "";
	CHECK_EQ(hw_bundle_build(&opts, &res, err, sizeof(err)), 0);
	CHECK_EQ(res.files_processed, 3u);
	CHECK_EQ(res.files_hashed, 2u);
	CHECK(res.bytes_out < res.bytes_in, "minified output smaller than input");

	// Verify manifest.json and rewritten index.html.
	snprintf(path, sizeof(path), "%s/manifest.json", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "manifest.json exists");
	char mbuf[2048] = "";
	size_t mr = fread(mbuf, 1, sizeof(mbuf) - 1, f);
	fclose(f);
	mbuf[mr] = '\0';
	CHECK(strstr(mbuf, "\"app.css\":\"app.") != NULL, "manifest hashes app.css");
	CHECK(strstr(mbuf, "\"app.js\":\"app.") != NULL, "manifest hashes app.js");

	snprintf(path, sizeof(path), "%s/index.html", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "index.html exists");
	char hbuf[1024] = "";
	size_t hr = fread(hbuf, 1, sizeof(hbuf) - 1, f);
	fclose(f);
	hbuf[hr] = '\0';
	CHECK(strstr(hbuf, "/app.css\"") == NULL, "index.html rewrote app.css");
	CHECK(strstr(hbuf, "/app.js\"") == NULL, "index.html rewrote app.js");
}

int main(void) {
	RUN(test_minify_css_and_js);
	RUN(test_bundle_build_hashed_and_manifest);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
