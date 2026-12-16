/*
 * tests/test_bundler.c - Unit tests for native C11 `holywisp build` minifier & content-hasher.
 */
#include "server/bake.h"
#include "server/bundler.h"
#include "server/tsx.h"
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

static void test_tsx_automatic_and_classic_jsx(void) {
	// 1. Automatic runtime + 'use client' directive preservation + key extraction + spread + SVG/Math namespaces.
	const char *src = "'use client';\n"
	                  "export function Card({ title, ...rest }) {\n"
	                  "  return (\n"
	                  "    <>\n"
	                  "      <div key=\"k1\" aria-label=\"card\" disabled {...rest}>\n"
	                  "        <span>{title} &amp; more</span>\n"
	                  "        <svg:path xlink:href=\"#icon\" />\n"
	                  "      </div>\n"
	                  "    </>\n"
	                  "  );\n"
	                  "}\n";
	hw_tsx_opts opts;
	hw_tsx_opts_defaults(&opts);
	opts.filename = "Card.jsx";
	opts.is_ts = 0;
	char *out = NULL;
	size_t out_len = 0;
	char err[256] = "";
	CHECK_EQ(hw_tsx_transform(src, strlen(src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(out != NULL && out_len > 0, "tsx automatic output");
	// 'use client' must appear BEFORE the injected react/jsx-runtime import.
	const char *p_dir = strstr(out, "'use client';");
	const char *p_imp = strstr(out, "from \"react/jsx-runtime\";");
	CHECK(p_dir != NULL && p_imp != NULL && p_dir < p_imp, "'use client' precedes jsx-runtime import");
	CHECK(strstr(out, "_jsx(_Fragment") != NULL, "Fragment emitted");
	CHECK(strstr(out, "_jsxs(\"div\"") != NULL, "jsxs emitted for multi-child div");
	CHECK(strstr(out, "\"aria-label\": \"card\"") != NULL, "hyphenated attr quoted");
	CHECK(strstr(out, "disabled: true") != NULL, "boolean attr emitted");
	CHECK(strstr(out, "...rest") != NULL, "spread props preserved");
	CHECK(strstr(out, ", \"k1\")") != NULL, "key extracted as 3rd arg");
	CHECK(strstr(out, "\" & more\"") != NULL, "HTML entity &amp; decoded");
	CHECK(strstr(out, "\"svg:path\"") != NULL && strstr(out, "\"xlink:href\": \"#icon\"") != NULL,
	      "SVG namespace tag and attr preserved");
	free(out);

	// 2. Classic @jsx / @jsxFrag pragma support.
	const char *classic_src = "/** @jsx h */\n"
	                          "/** @jsxFrag Frag */\n"
	                          "const el = <><section id=\"s\">Hi</section></>;\n";
	hw_tsx_opts_defaults(&opts);
	opts.is_ts = 0;
	out = NULL;
	CHECK_EQ(hw_tsx_transform(classic_src, strlen(classic_src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(strstr(out, "from \"react/jsx-runtime\"") == NULL, "classic runtime injects no automatic import");
	CHECK(strstr(out, "h(Frag, null, h(\"section\", { id: \"s\" }, \"Hi\"))") != NULL, "classic pragma emitted");
	free(out);
}

static void test_tsx_typescript_and_generic_disambiguation(void) {
	const char *src = "import type { FC } from 'react';\n"
	                  "import { useState, type ReactNode } from 'react';\n"
	                  "export interface Props { label: string; count?: number; }\n"
	                  "export type ID = string | number;\n"
	                  "declare const __DEV__: boolean;\n"
	                  "export enum Dir { Up = 1, Down, Left = \"L\" }\n"
	                  "export const enum Flags { A = 1, B = 2 }\n"
	                  "export namespace Util { export const factor: number = 7; }\n"
	                  "const id = <T extends object>(x: T): T => x;\n"
	                  "const pair = <T,>(a: T) => [a, a] as const;\n"
	                  "@sealed\n"
	                  "class Box<T> {\n"
	                  "  public readonly tag: string = 'box';\n"
	                  "  constructor(public readonly name: string, private count: number = 0) {}\n"
	                  "  get(k: string): T { return (this.name as unknown as T); }\n"
	                  "}\n"
	                  "export function App(p: Props): ReactNode {\n"
	                  "  const [n, setN] = useState<number | null>(null);\n"
	                  "  const cfg = { ok: true } satisfies Record<string, boolean>;\n"
	                  "  const len = p.label!.length;\n"
	                  "  return <div data-n={n}>{id({ a: len }).a}</div>;\n"
	                  "}\n";
	hw_tsx_opts opts;
	hw_tsx_opts_defaults(&opts);
	opts.filename = "App.tsx";
	char *out = NULL;
	size_t out_len = 0;
	char err[256] = "";
	CHECK_EQ(hw_tsx_transform(src, strlen(src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(strstr(out, "import type") == NULL, "import type stripped");
	CHECK(strstr(out, "import { useState } from 'react';") != NULL, "inline type specifier stripped");
	CHECK(strstr(out, "interface Props") == NULL, "interface stripped");
	CHECK(strstr(out, "type ID") == NULL, "type alias stripped");
	CHECK(strstr(out, "declare const") == NULL, "declare stripped");
	CHECK(strstr(out, "export var Dir =") != NULL && strstr(out, "_e[\"Left\"] = \"L\"") != NULL, "enum lowered");
	CHECK(strstr(out, "export var Flags =") != NULL, "const enum lowered");
	CHECK(strstr(out, "export var Util = ((Util) =>") != NULL && strstr(out, "Util.factor = factor;") != NULL,
	      "namespace lowered");
	CHECK(strstr(out, "const id = (x) => x;") != NULL, "generic arrow <T extends object> disambiguated from JSX");
	CHECK(strstr(out, "const pair = (a) => [a, a]") != NULL, "generic arrow <T,> disambiguated from JSX");
	CHECK(strstr(out, "as const") == NULL && strstr(out, "satisfies") == NULL, "as/satisfies stripped");
	CHECK(strstr(out, "@sealed") == NULL, "decorator stripped");
	CHECK(strstr(out, "this.name = name; this.count = count;") != NULL, "constructor parameter properties injected");
	CHECK(strstr(out, "useState(null)") != NULL, "generic call type args stripped");
	CHECK(strstr(out, "p.label.length") != NULL, "non-null assertion ! stripped");
	CHECK(strstr(out, "_jsx(\"div\", { \"data-n\": n, children: id({ a: len }).a })") != NULL, "JSX still lowered");
	free(out);
}

static void test_tsx_react19_exotic_and_fast_refresh(void) {
	const char *src = "'use client';\n"
	                  "import React, { use, useOptimistic, useActionState, Suspense, startTransition } from 'react';\n"
	                  "import { createPortal } from 'react-dom';\n"
	                  "const Heavy = React.lazy(() => import('./Heavy.tsx'));\n"
	                  "export class ErrorBoundary extends React.Component<{ children: any }, { err: boolean }> {\n"
	                  "  static getDerivedStateFromError(_e: Error) { return { err: true }; }\n"
	                  "  render() { return this.state.err ? <p>Fail</p> : this.props.children; }\n"
	                  "}\n"
	                  "export function Widget({ dataPromise }: { dataPromise: Promise<string> }) {\n"
	                  "  const val = use(dataPromise);\n"
	                  "  const [opt, addOpt] = useOptimistic<string, string>(val, (_s, n) => n);\n"
	                  "  const [st, act] = useActionState(async (prev: number) => prev + 1, 0);\n"
	                  "  return (\n"
	                  "    <ErrorBoundary>\n"
	                  "      <Suspense fallback={<span>Loading</span>}>\n"
	                  "        <Heavy onClick={() => startTransition(() => addOpt('next'))} />\n"
	                  "        {createPortal(<div>{opt}:{st}</div>, document.body)}\n"
	                  "      </Suspense>\n"
	                  "    </ErrorBoundary>\n"
	                  "  );\n"
	                  "}\n";
	hw_tsx_opts opts;
	hw_tsx_opts_defaults(&opts);
	opts.filename = "Widget.tsx";
	opts.dev_mode = 1;
	char *out = NULL;
	size_t out_len = 0;
	char err[256] = "";
	CHECK_EQ(hw_tsx_transform(src, strlen(src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(strstr(out, "from \"react/jsx-dev-runtime\";") != NULL, "dev mode imports jsx-dev-runtime");
	CHECK(strstr(out, "_jsxDEV(") != NULL && strstr(out, "fileName: \"Widget.tsx\"") != NULL,
	      "jsxDEV metadata emitted");
	CHECK(strstr(out, "$RefreshReg$(Widget, \"Widget\")") != NULL, "Fast Refresh registers Widget");
	CHECK(strstr(out, "$RefreshReg$(ErrorBoundary, \"ErrorBoundary\")") != NULL,
	      "Fast Refresh registers ErrorBoundary");
	CHECK(strstr(out, "$RefreshSig$()") != NULL, "Fast Refresh hooks signature emitted");
	CHECK(strstr(out, "window.__HW_FAST_REFRESH__") != NULL, "Fast Refresh epilogue emitted");
	CHECK(strstr(out, "use(dataPromise)") != NULL && strstr(out, "useOptimistic(val,") != NULL,
	      "React 19 hooks preserved");
	CHECK(strstr(out, "createPortal(_jsxs") != NULL || strstr(out, "createPortal(_jsxDEV") != NULL,
	      "createPortal JSX lowered");
	free(out);
}

static void test_css_modules_and_tsx_bundle_build(void) {
	// 1. Unit test hw_css_module_compile
	const char *css = ".btn { color: red; } :global(.reset) { margin: 0; } .btn:hover { opacity: 0.8; }\n";
	char *out_css = NULL, *out_js = NULL;
	size_t css_len = 0, js_len = 0;
	CHECK_EQ(hw_css_module_compile("Button.module.css", css, strlen(css), &out_css, &css_len, &out_js, &js_len), 0);
	CHECK(strstr(out_css, ".btn_") != NULL, "local class scoped");
	CHECK(strstr(out_css, ".reset") != NULL && strstr(out_css, ".reset_") == NULL, ":global class preserved");
	CHECK(strstr(out_js, "export default {\"btn\": \"btn_") != NULL, "CSS module JS exports class map");
	free(out_css);
	free(out_js);

	// 2. End-to-end hw_bundle_build on React + TSX + React.lazy + CSS Modules
	char tmp[] = "/tmp/hw_react_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp react");
	char src_dir[256], out_dir[256], path[512];
	snprintf(src_dir, sizeof(src_dir), "%s/src", tmp);
	snprintf(out_dir, sizeof(out_dir), "%s/dist", tmp);
	CHECK_EQ(mkdir(src_dir, 0755), 0);

	snprintf(path, sizeof(path), "%s/Button.module.css", src_dir);
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "write Button.module.css");
	fputs(".primary { background: purple; }\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/Heavy.tsx", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write Heavy.tsx");
	fputs("export default function Heavy({ n }: { n: number }) { return <b>{n}</b>; }\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/App.tsx", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write App.tsx");
	fputs("import React from 'react';\n"
	      "import styles from './Button.module.css';\n"
	      "const Heavy = React.lazy(() => import('./Heavy.tsx'));\n"
	      "export function App() { return <button className={styles.primary}><Heavy n={1} /></button>; }\n",
	      f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/index.html", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write index.html");
	fputs("<script type=\"module\" src=\"/App.tsx\"></script>\n", f);
	fclose(f);

	hw_bundle_opts opts;
	hw_bundle_opts_defaults(&opts);
	opts.src_dir = src_dir;
	opts.out_dir = out_dir;
	hw_bundle_result res;
	char err[256] = "";
	CHECK_EQ(hw_bundle_build(&opts, &res, err, sizeof(err)), 0);
	CHECK_EQ(res.files_hashed, 3u);

	snprintf(path, sizeof(path), "%s/manifest.json", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "react manifest.json");
	char mbuf[4096] = "";
	size_t mr = fread(mbuf, 1, sizeof(mbuf) - 1, f);
	fclose(f);
	mbuf[mr] = '\0';

	// Locate hashed App.tsx -> App.<h>.js and verify React.lazy + CSS module imports were rewritten
	const char *ap = strstr(mbuf, "\"App.tsx\":\"");
	CHECK(ap != NULL, "App.tsx in manifest");
	ap += strlen("\"App.tsx\":\"");
	const char *aq = strchr(ap, '"');
	CHECK(aq != NULL, "App.tsx closing quote");
	char app_h[128];
	snprintf(app_h, sizeof(app_h), "%.*s", (int)(aq - ap), ap);
	CHECK(strstr(app_h, ".js") != NULL, "App.tsx emitted as .js");

	snprintf(path, sizeof(path), "%s/%s", out_dir, app_h);
	f = fopen(path, "rb");
	CHECK(f != NULL, "emitted App.<h>.js exists");
	char jbuf[2048] = "";
	size_t jr = fread(jbuf, 1, sizeof(jbuf) - 1, f);
	fclose(f);
	jbuf[jr] = '\0';
	CHECK(strstr(jbuf, "'./Heavy.tsx'") == NULL, "React.lazy Heavy.tsx rewritten");
	CHECK(strstr(jbuf, "./Heavy.") != NULL && strstr(jbuf, ".js'") != NULL, "React.lazy points to hashed Heavy.<h>.js");
	CHECK(strstr(jbuf, "'./Button.module.css'") == NULL, "CSS module import rewritten");
	CHECK(strstr(jbuf, "./Button.module.css.") != NULL, "CSS module points to hashed .js wrapper");
	CHECK(strstr(jbuf, "_jsx(\"button\"") != NULL, "JSX compiled inside App.<h>.js");
}

static void test_nm_cache_live_reuse(void) {
	char tmp[] = "/tmp/hw_nmcache_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp nmcache");

	char cache_root[256], proj1[256], proj2[256], path[512];
	snprintf(cache_root, sizeof(cache_root), "%s/cache", tmp);
	snprintf(proj1, sizeof(proj1), "%s/proj1", tmp);
	snprintf(proj2, sizeof(proj2), "%s/proj2", tmp);
	CHECK_EQ(mkdir(cache_root, 0755), 0);
	CHECK_EQ(mkdir(proj1, 0755), 0);
	CHECK_EQ(mkdir(proj2, 0755), 0);

	// Write identical lockfile to proj1 and proj2.
	snprintf(path, sizeof(path), "%s/package-lock.json", proj1);
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "write lock1");
	fputs("{\"name\":\"snooty\",\"lockfileVersion\":3}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/package-lock.json", proj2);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write lock2");
	fputs("{\"name\":\"snooty\",\"lockfileVersion\":3}\n", f);
	fclose(f);

	// First call computes the deterministic 16-hex SHA-256 key (allow_install=0 so no npm call in unit test).
	char key1[17] = "", err[256] = "";
	int hit = 0;
	CHECK_EQ(hw_nm_cache_ensure(proj1, cache_root, 0, key1, sizeof(key1), &hit, err, sizeof(err)), 0);
	CHECK_EQ((int)strlen(key1), 16);
	CHECK_EQ(hit, 0);

	// Populate the cache slot manually as if npm ci finished.
	snprintf(path, sizeof(path), "%s/%s", cache_root, key1);
	CHECK_EQ(mkdir(path, 0755), 0);
	snprintf(path, sizeof(path), "%s/%s/node_modules", cache_root, key1);
	CHECK_EQ(mkdir(path, 0755), 0);

	// Second project with identical lockfile gets an instant <1ms symlink cache HIT!
	char key2[17] = "";
	CHECK_EQ(hw_nm_cache_ensure(proj2, cache_root, 0, key2, sizeof(key2), &hit, err, sizeof(err)), 0);
	CHECK_STR(key1, key2);
	CHECK_EQ(hit, 1);

	char link_target[512];
	snprintf(path, sizeof(path), "%s/node_modules", proj2);
	ssize_t rl = readlink(path, link_target, sizeof(link_target) - 1);
	CHECK(rl > 0, "proj2/node_modules is a symlink");
	link_target[rl] = '\0';
	CHECK(strstr(link_target, key1) != NULL, "symlink points to cached key slot");
}

static void test_tsx_abstract_v2_constructs(void) {
	const char *src = "import { useRef } from 'react'\n"
	                  "type Model = { id: string; name: string }\n"
	                  "export function onChange(cb: () => void): () => void {\n"
	                  "  const cleanups: Array<() => void> = [];\n"
	                  "  const save = async (val: number): Promise<void> => { cleanups.push(cb); void val; };\n"
	                  "  const id = ('a-b') as `${string}-${string}`;\n"
	                  "  const schema = { mode: { type: 'string', enum: ['sync', 'async'], class: 'x' } };\n"
	                  "  const m = useRef(new Map<number, string>(id ? [[1, id]] : []));\n"
	                  "  const api = { query(x: number): number { return x + 1; } };\n"
	                  "  void save; void schema; void m; void api;\n"
	                  "  return () => {};\n"
	                  "}\n"
	                  "export class Player {\n"
	                  "  stop() { if (true) { return; } }\n"
	                  "  playList(tracks: string[], start = 0) { return tracks[start]; }\n"
	                  "}\n";
	hw_tsx_opts opts;
	hw_tsx_opts_defaults(&opts);
	opts.filename = "abstract_v2.tsx";
	char *out = NULL;
	size_t out_len = 0;
	char err[256] = "";
	CHECK_EQ(hw_tsx_transform(src, strlen(src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(strstr(out, "type Model") == NULL, "semicolon-less unexported type alias stripped");
	CHECK(strstr(out, "export function onChange(cb)") != NULL && strstr(out, "=> void") == NULL,
	      "function return type () => void stripped");
	CHECK(strstr(out, "const cleanups") != NULL && strstr(out, "Array<") == NULL,
	      "Array<() => void> arrow inside angle type stripped");
	CHECK(strstr(out, "const save = async (val)") != NULL && strstr(out, "Promise<void>") == NULL,
	      "async arrow param and return type stripped");
	CHECK(strstr(out, "as `") == NULL, "template literal type after as stripped");
	CHECK(strstr(out, "enum: ['sync', 'async'], class: 'x'") != NULL, "enum and class object keys preserved");
	CHECK(strstr(out, "new Map(id ? [[1, id]] : [])") != NULL, "generic constructor with ternary preserved");
	CHECK(strstr(out, "query(x)") != NULL && strstr(out, "x: number") == NULL,
	      "object shorthand method param and return type stripped");
	CHECK(strstr(out, "playList(tracks, start = 0)") != NULL && strstr(out, "string[]") == NULL,
	      "second class method param types stripped");
	free(out);
}

static void test_tsx_edge_cases_and_100pct_abulxt(void) {
	const char *src = "import type {\n"
	                  "  Alpha,\n"
	                  "  Beta,\n"
	                  "} from 'discord.js'\n"
	                  "// Comment ending with a period.\n"
	                  "type Usage = { plan: string; used: number }\n"
	                  "type Ctor = new (opts: Record<string, unknown>) => Usage\n"
	                  "export type Decision<T = Usage> =\n"
	                  "  | { kind: 'new'; val: T }\n"
	                  "  | { kind: 'old' }\n"
	                  "declare const __BUILD_VER__: string | undefined\n"
	                  "const VER = __BUILD_VER__ ?? 'dev'\n"
	                  "function sendJson(res: import('node:http').ServerResponse, seen = new Set<string>()) {\n"
	                  "  const d = VER ? JSON.parse(VER) as Record<string, unknown> : {}\n"
	                  "  const fn = (d.function as Record<string, unknown>) || {}\n"
	                  "  const asn = d.as\n"
	                  "  const loader = fn.load as () => Promise<{ default: unknown }>\n"
	                  "  const mod = import('./dyn.js') as Promise<{ default?: unknown }>\n"
	                  "  const row = fn as\n"
	                  "    | { id: string }\n"
	                  "    | undefined\n"
	                  "  void res; void seen; void asn; void loader; void mod; void row;\n"
	                  "}\n"
	                  "class Cache<T> {\n"
	                  "  private map = new Map<string, T>()\n"
	                  "  private readonly ttlMs: number\n"
	                  "  constructor(ttl: number) { this.ttlMs = ttl }\n"
	                  "  first() { return this.map.size }\n"
	                  "  private async refresh(): Promise<void> {\n"
	                  "    for await (const x of ([] as AsyncGenerator<T>)) { void x }\n"
	                  "  }\n"
	                  "}\n"
	                  "export function View({ ok }: { ok: boolean }) {\n"
	                  "  return (\n"
	                  "    <div>\n"
	                  "      {ok ? (\n"
	                  "        // Comment before JSX element.\n"
	                  "        <span>hi</span>\n"
	                  "      ) : (\n"
	                  "        <Select<string> value=\"a\" />\n"
	                  "      )}\n"
	                  "    </div>\n"
	                  "  )\n"
	                  "}\n";
	hw_tsx_opts opts;
	hw_tsx_opts_defaults(&opts);
	opts.filename = "edge_cases.tsx";
	char *out = NULL;
	size_t out_len = 0;
	char err[256] = "";
	CHECK_EQ(hw_tsx_transform(src, strlen(src), &opts, &out, &out_len, err, sizeof(err)), 0);
	CHECK(strstr(out, "discord.js") == NULL, "multiline import type stripped");
	CHECK(strstr(out, "type Usage") == NULL, "type after period-ending comment stripped");
	CHECK(strstr(out, "type Ctor") == NULL && strstr(out, "opts: Record") == NULL, "new (...) => ... type stripped");
	CHECK(strstr(out, "Decision") == NULL && strstr(out, "kind: 'new'") == NULL,
	      "generic type with default param stripped");
	CHECK(strstr(out, "declare const") == NULL, "semicolon-less declare const stripped");
	CHECK(strstr(out, "const VER = __BUILD_VER__ ?? 'dev'") != NULL, "nullish coalescing preserved");
	CHECK(strstr(out, "function sendJson(res, seen = new Set())") != NULL,
	      "import() param type and generic default arg stripped");
	CHECK(strstr(out, "JSON.parse(VER)  : {}") != NULL || strstr(out, "JSON.parse(VER) : {}") != NULL,
	      "ternary as-cast preserves else branch");
	CHECK(strstr(out, "d.function") != NULL && strstr(out, "as Record") == NULL,
	      "property .function followed by as-cast stripped");
	CHECK(strstr(out, "const asn = d.as") != NULL, "property .as preserved");
	CHECK(strstr(out, "as () =>") == NULL, "as function-type stripped");
	CHECK(strstr(out, "import('./dyn.js')") != NULL && strstr(out, "as Promise") == NULL,
	      "dynamic import() followed by as-cast preserved");
	CHECK(strstr(out, "ttlMs: number") == NULL, "class field type after ?? stripped");
	CHECK(strstr(out, "private async") == NULL && strstr(out, "async refresh()") != NULL,
	      "private modifier after first class method stripped");
	CHECK(strstr(out, "AsyncGenerator") == NULL, "for await as-cast stripped");
	CHECK(strstr(out, "<span>") == NULL && strstr(out, "_jsx(\"span\"") != NULL, "JSX after line comment transformed");
	CHECK(strstr(out, "<Select") == NULL && strstr(out, "_jsx(Select, { value: \"a\" })") != NULL,
	      "generic JSX tag <Select<string>> transformed");
	free(out);
}

static void test_bundle_css_esm_and_importmap(void) {
	char tmp[] = "/tmp/hw_css_im_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp css_im");
	char src_dir[256], out_dir[256], path[512];
	snprintf(src_dir, sizeof(src_dir), "%s/src", tmp);
	snprintf(out_dir, sizeof(out_dir), "%s/dist", tmp);
	CHECK_EQ(mkdir(src_dir, 0755), 0);

	snprintf(path, sizeof(path), "%s/app.css", src_dir);
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "write app.css");
	fputs("body { color: #eee; }\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/main.tsx", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write main.tsx");
	fputs("import React from 'react';\nimport './app.css';\nexport const App = () => <div>{React.version}</div>;\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/importmap.json", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write importmap.json");
	fputs("{\"imports\":{\"react\":\"/vendor/react.js\"}}", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/index.html", src_dir);
	f = fopen(path, "wb");
	CHECK(f != NULL, "write index.html");
	fputs("<!doctype html><html><head><title>App</title></head><body><script type=\"module\" "
	      "src=\"/main.tsx\"></script></body></html>\n",
	      f);
	fclose(f);

	hw_bundle_opts opts;
	hw_bundle_opts_defaults(&opts);
	opts.src_dir = src_dir;
	opts.out_dir = out_dir;
	hw_bundle_result res;
	char err[256] = "";
	CHECK_EQ(hw_bundle_build(&opts, &res, err, sizeof(err)), 0);
	CHECK_EQ(res.css_imports_rewritten, 1u);
	CHECK(res.bare_specifiers >= 1u, "bare specifier 'react' detected");
	CHECK_EQ(res.importmap_injected, 1);

	snprintf(path, sizeof(path), "%s/index.html", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "read built index.html");
	char hbuf[2048] = "";
	size_t hn = fread(hbuf, 1, sizeof(hbuf) - 1, f);
	fclose(f);
	hbuf[hn] = '\0';
	CHECK(strstr(hbuf, "<script type=\"importmap\">{\"imports\":{\"react\":\"/vendor/react.js\"}}</script>") != NULL,
	      "importmap injected into index.html");

	snprintf(path, sizeof(path), "%s/manifest.json", out_dir);
	f = fopen(path, "rb");
	CHECK(f != NULL, "read manifest.json");
	char mbuf[4096] = "";
	size_t mn = fread(mbuf, 1, sizeof(mbuf) - 1, f);
	fclose(f);
	mbuf[mn] = '\0';
	CHECK(strstr(mbuf, "\"bare_specifiers\":[") != NULL && strstr(mbuf, "\"react\"") != NULL,
	      "manifest lists bare_specifiers");

	// Verify emitted main.<hash>.js replaced `import './app.css'` with a DOM stylesheet loader.
	const char *mp = strstr(mbuf, "\"main.tsx\":\"");
	CHECK(mp != NULL, "main.tsx in manifest");
	mp += strlen("\"main.tsx\":\"");
	const char *mq = strchr(mp, '"');
	CHECK(mq != NULL, "main.tsx closing quote");
	char main_hashed[128];
	snprintf(main_hashed, sizeof(main_hashed), "%.*s", (int)(mq - mp), mp);
	snprintf(path, sizeof(path), "%s/%s", out_dir, main_hashed);
	f = fopen(path, "rb");
	CHECK(f != NULL, "read built main.js");
	char jbuf[4096] = "";
	size_t jn = fread(jbuf, 1, sizeof(jbuf) - 1, f);
	fclose(f);
	jbuf[jn] = '\0';
	CHECK(strstr(jbuf, "import './app.css'") == NULL, "raw CSS ESM import removed");
	CHECK(strstr(jbuf, "link[rel=\"stylesheet\"]") != NULL && strstr(jbuf, "import.meta.url") != NULL,
	      "DOM stylesheet loader injected for CSS ESM import");
}

static void test_bake_missing_root_before_prebake(void) {
	char tmp[] = "/tmp/hw_bake_noroot_XXXXXX";
	CHECK(mkdtemp(tmp) != NULL, "mkdtemp bake noroot");
	char src_dir[256], out_dir[256], cur_dir[280], conf_path[256], fpath[320];
	snprintf(src_dir, sizeof(src_dir), "%s/src", tmp);
	snprintf(out_dir, sizeof(out_dir), "%s/out", tmp);
	snprintf(cur_dir, sizeof(cur_dir), "%s/current", out_dir);
	snprintf(conf_path, sizeof(conf_path), "%s/site.conf", tmp);
	CHECK_EQ(mkdir(src_dir, 0755), 0);

	// `cur_dir` (`<prebake-out>/current`) does NOT exist on disk yet!
	snprintf(fpath, sizeof(fpath), "%s/index.html", src_dir);
	FILE *f = fopen(fpath, "wb");
	CHECK(f != NULL, "write index.html");
	fputs("<h1>baked</h1>\n", f);
	fclose(f);

	f = fopen(conf_path, "wb");
	CHECK(f != NULL, "write site.conf");
	fprintf(f,
	        "name = bake-missing-root\n"
	        "host = fresh.local\n"
	        "root = %s\n"
	        "prebake-src = %s\n"
	        "prebake-out = %s\n"
	        "prebake-lightningcss = off\n"
	        "prebake-compress = off\n",
	        cur_dir, src_dir, out_dir);
	fclose(f);

	char err[256] = "";
	int brc = hw_bake_run(conf_path, err, sizeof(err));
	CHECK(brc == 0, "hw_bake_run with non-existent root/current succeeded: %s", err);

	snprintf(fpath, sizeof(fpath), "%s/index.html", cur_dir);
	f = fopen(fpath, "rb");
	CHECK(f != NULL, "current/index.html created after bake");
	fclose(f);
}

int main(void) {
	RUN(test_minify_css_and_js);
	RUN(test_minify_js_regex_and_html);
	RUN(test_bundle_build_hashed_and_manifest);
	RUN(test_bundle_es_module_import_rewriting);
	RUN(test_bake_default_minify);
	RUN(test_tsx_automatic_and_classic_jsx);
	RUN(test_tsx_typescript_and_generic_disambiguation);
	RUN(test_tsx_react19_exotic_and_fast_refresh);
	RUN(test_css_modules_and_tsx_bundle_build);
	RUN(test_nm_cache_live_reuse);
	RUN(test_tsx_abstract_v2_constructs);
	RUN(test_tsx_edge_cases_and_100pct_abulxt);
	RUN(test_bundle_css_esm_and_importmap);
	RUN(test_bake_missing_root_before_prebake);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
