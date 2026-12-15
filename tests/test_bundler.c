/*
 * tests/test_bundler.c - Unit tests for native C11 `holywisp build` minifier & content-hasher.
 */
#include "server/bake.h"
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

static void test_minify_js_regex_and_html(void) {
	// JS regex literals with escaped slashes and character classes must survive untouched.
	const char *js = "// header comment\n"
	                 "const re = /https?:\\/\\/example\\.com\\/[a-z/]+/gi; // trailing\n"
	                 "const div = a / b;\n"
	                 "function check(s) { return /foo\\/\\/bar/.test(s); }\n"
	                 "const tpl = `keep // inside template`;\n";
	uint8_t out[1024];
	size_t out_len = 0;
	CHECK_EQ(hw_minify_js((const uint8_t *)js, strlen(js), out, sizeof(out) - 1, &out_len), 0);
	out[out_len] = '\0';
	CHECK(strstr((const char *)out, "header comment") == NULL, "js comment stripped");
	CHECK(strstr((const char *)out, "trailing") == NULL, "js trailing comment stripped");
	CHECK(strstr((const char *)out, "/https?:\\/\\/example\\.com\\/[a-z/]+/gi") != NULL, "js regex preserved");
	CHECK(strstr((const char *)out, "return /foo\\/\\/bar/.test(s);") != NULL, "js return regex preserved");
	CHECK(strstr((const char *)out, "`keep // inside template`") != NULL, "js template preserved");
	CHECK(strstr((const char *)out, "const div = a / b;") != NULL, "js division preserved");

	// HTML minification: comments stripped, inter-tag newlines dropped, <pre>/<textarea> preserved,
	// inline <style>/<script> minified, application/ld+json preserved.
	const char *html = "<!DOCTYPE html>\n"
	                   "<!-- secret dev comment -->\n"
	                   "<html>\n"
	                   "  <head>\n"
	                   "    <style>\n"
	                   "      /* css note */\n"
	                   "      body {  color : red ; }\n"
	                   "    </style>\n"
	                   "    <script type=\"application/ld+json\">\n"
	                   "      { \"@type\": \"WebSite\", \"url\": \"https://wisp.baby\" }\n"
	                   "    </script>\n"
	                   "  </head>\n"
	                   "  <body>\n"
	                   "    <p><b>Hello</b> <i>World</i></p>\n"
	                   "    <pre>  keep   exact\n    spaces  </pre>\n"
	                   "    <textarea>  line1\n  line2  </textarea>\n"
	                   "    <script>\n"
	                   "      // inline js note\n"
	                   "      const ok = /a\\/\\/b/.test('a//b');\n"
	                   "    </script>\n"
	                   "  </body>\n"
	                   "</html>\n";
	out_len = 0;
	CHECK_EQ(hw_minify_html((const uint8_t *)html, strlen(html), out, sizeof(out) - 1, &out_len), 0);
	out[out_len] = '\0';
	CHECK(out_len < strlen(html), "html shrunk");
	CHECK(strstr((const char *)out, "secret dev comment") == NULL, "html comment stripped");
	CHECK(strstr((const char *)out, "css note") == NULL, "inline css comment stripped");
	CHECK(strstr((const char *)out, "body{color:red;}") != NULL, "inline css minified");
	CHECK(strstr((const char *)out, "inline js note") == NULL, "inline js comment stripped");
	CHECK(strstr((const char *)out, "/a\\/\\/b/.test('a//b');") != NULL, "inline js regex preserved");
	CHECK(strstr((const char *)out, "\"@type\": \"WebSite\"") != NULL, "ld+json preserved");
	CHECK(strstr((const char *)out, "<b>Hello</b> <i>World</i>") != NULL, "inline space preserved");
	CHECK(strstr((const char *)out, "<pre>  keep   exact\n    spaces  </pre>") != NULL, "pre whitespace preserved");
	CHECK(strstr((const char *)out, "<textarea>  line1\n  line2  </textarea>") != NULL,
	      "textarea whitespace preserved");
}

static void test_bake_default_minify(void) {
	char tmp[] = "/tmp/hw_bake_min_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp bake");
	char src_dir[256], out_dir[256], conf_path[256], fpath[320];
	snprintf(src_dir, sizeof(src_dir), "%s/src", tmp);
	snprintf(out_dir, sizeof(out_dir), "%s/out", tmp);
	snprintf(conf_path, sizeof(conf_path), "%s/site.conf", tmp);
	CHECK_EQ(mkdir(src_dir, 0755), 0);

	snprintf(fpath, sizeof(fpath), "%s/index.html", src_dir);
	FILE *f = fopen(fpath, "wb");
	CHECK(f != NULL, "write bake index.html");
	fputs("<!-- drop me -->\n<div>\n  <pre>  keep  </pre>\n</div>\n", f);
	fclose(f);

	snprintf(fpath, sizeof(fpath), "%s/app.js", src_dir);
	f = fopen(fpath, "wb");
	CHECK(f != NULL, "write bake app.js");
	fputs("// drop js comment\nconst u = /https?:\\/\\/wisp\\.baby/;\n", f);
	fclose(f);

	snprintf(fpath, sizeof(fpath), "%s/style.css", src_dir);
	f = fopen(fpath, "wb");
	CHECK(f != NULL, "write bake style.css");
	fputs("/* drop css comment */\nbody { margin : 0 ; }\n", f);
	fclose(f);

	f = fopen(conf_path, "wb");
	CHECK(f != NULL, "write site.conf");
	fprintf(f,
	        "name = bake-min-test\n"
	        "host = bake.local\n"
	        "root = %s\n"
	        "prebake-src = %s\n"
	        "prebake-out = %s\n"
	        "prebake-lightningcss = off\n"
	        "prebake-compress = off\n",
	        src_dir, src_dir, out_dir);
	fclose(f);

	char err[256] = "";
	int brc = hw_bake_run(conf_path, err, sizeof(err));
	CHECK(brc == 0, "hw_bake_run failed: %s", err);

	char buf[512] = "";
	snprintf(fpath, sizeof(fpath), "%s/current/index.html", out_dir);
	f = fopen(fpath, "rb");
	CHECK(f != NULL, "baked index.html exists");
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	CHECK(strstr(buf, "drop me") == NULL, "baked html comment stripped");
	CHECK(strstr(buf, "<pre>  keep  </pre>") != NULL, "baked html pre preserved");

	snprintf(fpath, sizeof(fpath), "%s/current/app.js", out_dir);
	f = fopen(fpath, "rb");
	CHECK(f != NULL, "baked app.js exists");
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	CHECK(strstr(buf, "drop js comment") == NULL, "baked js comment stripped");
	CHECK(strstr(buf, "/https?:\\/\\/wisp\\.baby/") != NULL, "baked js regex preserved");

	snprintf(fpath, sizeof(fpath), "%s/current/style.css", out_dir);
	f = fopen(fpath, "rb");
	CHECK(f != NULL, "baked style.css exists");
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	CHECK(strstr(buf, "drop css comment") == NULL, "baked css comment stripped");
	CHECK(strstr(buf, "body{margin:0;}") != NULL, "baked css minified");
}

static void test_bundle_es_module_import_rewriting(void) {
	char tmp[] = "/tmp/hw_esm_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp esm");
	char src_dir[256], out_dir[256], sub_dir[280], path[512];
	snprintf(src_dir, sizeof(src_dir), "%s/src", tmp);
	snprintf(out_dir, sizeof(out_dir), "%s/dist", tmp);
	snprintf(sub_dir, sizeof(sub_dir), "%s/js", src_dir);
	CHECK_EQ(mkdir(src_dir, 0755), 0);
	CHECK_EQ(mkdir(sub_dir, 0755), 0);

	snprintf(path, sizeof(path), "%s/speedtest.js", src_dir);
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "write speedtest.js");
	fputs("export function runSpeed() { return 42; }\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/net.mjs", sub_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write js/net.mjs");
	fputs("import { runSpeed } from '../speedtest.js';\nexport const v = runSpeed();\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/app.js", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write app.js");
	fputs("import { runSpeed } from './speedtest.js';\nimport('./js/net.mjs?v=1');\nconsole.log(runSpeed());\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/index.html", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write index.html");
	fputs("<script type=\"module\" src=\"/app.js\"></script>\n", f);
	fclose(f);

	hw_bundle_opts opts;
	hw_bundle_opts_defaults(&opts);
	opts.src_dir = src_dir;
	opts.out_dir = out_dir;
	hw_bundle_result res;
	char err[256] = "";
	CHECK_EQ(hw_bundle_build(&opts, &res, err, sizeof(err)), 0);
	CHECK_EQ(res.files_hashed, 3u);

	// Read manifest.json to locate the hashed app.js and js/net.mjs filenames.
	snprintf(path, sizeof(path), "%s/manifest.json", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "manifest.json exists");
	char mbuf[4096] = "";
	size_t mr = fread(mbuf, 1, sizeof(mbuf) - 1, f);
	fclose(f);
	mbuf[mr] = '\0';

	// Extract hashed name for app.js
	const char *ap = strstr(mbuf, "\"app.js\":\"");
	CHECK(ap != NULL, "app.js in manifest");
	ap += strlen("\"app.js\":\"");
	const char *aq = strchr(ap, '"');
	CHECK(aq != NULL, "app.js closing quote");
	char app_hashed[128];
	snprintf(app_hashed, sizeof(app_hashed), "%.*s", (int)(aq - ap), ap);

	// Extract hashed name for speedtest.js
	const char *sp = strstr(mbuf, "\"speedtest.js\":\"");
	CHECK(sp != NULL, "speedtest.js in manifest");
	sp += strlen("\"speedtest.js\":\"");
	const char *sq = strchr(sp, '"');
	CHECK(sq != NULL, "speedtest.js closing quote");
	char speed_hashed[128];
	snprintf(speed_hashed, sizeof(speed_hashed), "%.*s", (int)(sq - sp), sp);

	// Extract hashed name for js/net.mjs
	const char *np = strstr(mbuf, "\"js/net.mjs\":\"");
	CHECK(np != NULL, "js/net.mjs in manifest");
	np += strlen("\"js/net.mjs\":\"");
	const char *nq = strchr(np, '"');
	CHECK(nq != NULL, "js/net.mjs closing quote");
	char net_hashed[128];
	snprintf(net_hashed, sizeof(net_hashed), "%.*s", (int)(nq - np), np);

	// Check app.<hash>.js rewrote './speedtest.js' and './js/net.mjs?v=1'
	snprintf(path, sizeof(path), "%s/%s", out_dir, app_hashed);
	f = fopen(path, "rb");
	CHECK(f != NULL, "hashed app.js exists");
	char jbuf[1024] = "";
	size_t jr = fread(jbuf, 1, sizeof(jbuf) - 1, f);
	fclose(f);
	jbuf[jr] = '\0';
	char expect_speed[160], expect_net[160];
	snprintf(expect_speed, sizeof(expect_speed), "'./%s'", speed_hashed);
	snprintf(expect_net, sizeof(expect_net), "'./%s?v=1'", net_hashed);
	CHECK(strstr(jbuf, "'./speedtest.js'") == NULL, "raw ./speedtest.js replaced in app.js");
	CHECK(strstr(jbuf, expect_speed) != NULL, "hashed ./speedtest.<h>.js present in app.js");
	CHECK(strstr(jbuf, expect_net) != NULL, "hashed ./js/net.<h>.mjs?v=1 present in app.js");

	// Check js/net.<hash>.mjs rewrote '../speedtest.js' -> '../speedtest.<hash>.js'
	snprintf(path, sizeof(path), "%s/%s", out_dir, net_hashed);
	f = fopen(path, "rb");
	CHECK(f != NULL, "hashed js/net.mjs exists");
	jr = fread(jbuf, 1, sizeof(jbuf) - 1, f);
	fclose(f);
	jbuf[jr] = '\0';
	snprintf(expect_speed, sizeof(expect_speed), "'../%s'", speed_hashed);
	CHECK(strstr(jbuf, "'../speedtest.js'") == NULL, "raw ../speedtest.js replaced in js/net.mjs");
	CHECK(strstr(jbuf, expect_speed) != NULL, "hashed ../speedtest.<h>.js present in js/net.mjs");
}

int main(void) {
	RUN(test_minify_css_and_js);
	RUN(test_minify_js_regex_and_html);
	RUN(test_bundle_build_hashed_and_manifest);
	RUN(test_bundle_es_module_import_rewriting);
	RUN(test_bake_default_minify);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
