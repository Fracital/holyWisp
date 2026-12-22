/*
 * tests/test_hw_node_docs.c - Unit tests for pure C11 Node.js documentation client:
 * path/module/URL normalization, per-version SHA-256 disk cache, TTL expiry,
 * corrupt-cache recovery, dist/index.json version resolution, HTML text extraction,
 * API JSON summary parsing, cross-version API diff, and MCP tool registration.
 */
#include "mcp/hw_mcp.h"
#include "mcp/hw_node_docs.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_path_module_and_url_normalization(void) {
	char out[512];

	CHECK_EQ(hw_node_docs_normalize_path("api/fs.html", out, sizeof(out)), 0);
	CHECK(strcmp(out, "api/fs.html") == 0, "api/fs.html normalized: %s", out);

	CHECK_EQ(hw_node_docs_normalize_path("/api/vm.html#vm_script", out, sizeof(out)), 0);
	CHECK(strcmp(out, "api/vm.html") == 0, "fragment stripped: %s", out);

	CHECK_EQ(hw_node_docs_normalize_path("vm", out, sizeof(out)), 0);
	CHECK(strcmp(out, "api/vm.html") == 0, "bare module maps to api/vm.html: %s", out);

	CHECK_EQ(hw_node_docs_normalize_path("fs.json", out, sizeof(out)), 0);
	CHECK(strcmp(out, "api/fs.json") == 0, "bare json maps to api/fs.json: %s", out);

	CHECK_EQ(hw_node_docs_normalize_path("https://nodejs.org/docs/v22.24.0/api/path.html", out, sizeof(out)), 0);
	CHECK(strcmp(out, "api/path.html") == 0, "full nodejs.org URL normalized: %s", out);

	// Reject external origins and path traversal.
	CHECK_EQ(hw_node_docs_normalize_path("https://evil.example/api/fs.html", out, sizeof(out)), -1);
	CHECK_EQ(hw_node_docs_normalize_path("api/../../etc/passwd", out, sizeof(out)), -1);
	CHECK_EQ(hw_node_docs_normalize_path("", out, sizeof(out)), -1);

	CHECK_EQ(hw_node_docs_normalize_module("node:fs/promises", out, sizeof(out)), 0);
	CHECK(strcmp(out, "fs") == 0, "node:fs/promises -> fs: %s", out);

	CHECK_EQ(hw_node_docs_normalize_module("api/child_process.html", out, sizeof(out)), 0);
	CHECK(strcmp(out, "child_process") == 0, "api/child_process.html -> child_process: %s", out);

	CHECK_EQ(hw_node_docs_normalize_module("stream/web", out, sizeof(out)), 0);
	CHECK(strcmp(out, "webstreams") == 0, "stream/web -> webstreams: %s", out);

	CHECK_EQ(hw_node_docs_normalize_module("../bad", out, sizeof(out)), -1);

	CHECK_EQ(hw_node_docs_build_doc_url("v22.24.0", "api/vm.html", out, sizeof(out)), 0);
	CHECK(strcmp(out, "https://nodejs.org/docs/v22.24.0/api/vm.html") == 0, "doc URL: %s", out);

	CHECK_EQ(hw_node_docs_build_api_json_url("v18.20.8", "fs", out, sizeof(out)), 0);
	CHECK(strcmp(out, "https://nodejs.org/docs/v18.20.8/api/fs.json") == 0, "api json URL: %s", out);

	CHECK_EQ(hw_node_docs_build_doc_url("../v22", "api/vm.html", out, sizeof(out)), -1);
}

static void test_per_version_cache_ttl_and_corruption(void) {
	char key[HW_NODE_DOCS_CACHE_KEY_LEN];
	CHECK_EQ(hw_node_docs_cache_key("page", "https://nodejs.org/docs/v22.24.0/api/vm.html", key, sizeof(key)), 0);
	CHECK(strncmp(key, "page_", 5) == 0, "key has prefix");
	CHECK(strstr(key, "..") == NULL && strchr(key, '/') == NULL, "key is traversal-free: %s", key);
	CHECK_EQ(hw_node_docs_cache_key("../bad", "x", key, sizeof(key)), -1);

	char dir_tmpl[] = "/tmp/hw_nd_test_XXXXXX";
	char *root = mkdtemp(dir_tmpl);
	CHECK(root != NULL, "mkdtemp");

	hw_node_docs_opts opts;
	hw_node_docs_opts_defaults(&opts);
	opts.cache_dir = root;

	char ver_dir[512];
	CHECK_EQ(hw_node_docs_resolve_cache_dir(&opts, "v22.24.0", ver_dir, sizeof(ver_dir)), 0);
	CHECK(strstr(ver_dir, "/v22.24.0") != NULL, "per-version subdir: %s", ver_dir);
	CHECK_EQ(hw_node_docs_resolve_cache_dir(&opts, "../escape", ver_dir, sizeof(ver_dir)), -1);

	const char *payload = "<html><title>VM</title><body><div id=\"apicontent\">vm.Script</div></body></html>";
	CHECK_EQ(hw_node_docs_cache_write(ver_dir, key, payload, strlen(payload), 2000), 0);

	hw_buf out;
	hw_buf_init(&out);

	// Fresh read within TTL -> hit.
	CHECK_EQ(hw_node_docs_cache_read(ver_dir, key, 60, 2030, &out), 1);
	CHECK(strcmp((const char *)hw_buf_head(&out), payload) == 0, "cache payload roundtrip");

	// Expired read past TTL -> miss.
	CHECK_EQ(hw_node_docs_cache_read(ver_dir, key, 60, 2061, &out), 0);

	// Corrupt cache: tampered byte (SHA-256 mismatch) -> miss.
	char full_path[640];
	snprintf(full_path, sizeof(full_path), "%s/%s", ver_dir, key);
	FILE *fp = fopen(full_path, "r+b");
	CHECK(fp != NULL, "open tamper");
	fseek(fp, -2, SEEK_END);
	fputc('X', fp);
	fclose(fp);
	CHECK_EQ(hw_node_docs_cache_read(ver_dir, key, 3600, 2010, &out), 0);

	unlink(full_path);
	rmdir(ver_dir);
	rmdir(root);
	hw_buf_free(&out);
}

static void test_dist_index_and_version_resolution(void) {
	const char *fixture =
	    "["
	    "{\"version\":\"v27.0.0-alpha.1\",\"date\":\"2026-12-17\",\"lts\":false,\"v8\":\"15.6\",\"npm\":\"12.2\",\"security\":false},"
	    "{\"version\":\"v26.15.1\",\"date\":\"2026-12-17\",\"lts\":\"Lithium\",\"v8\":\"14.6\",\"npm\":\"11.21\",\"security\":false},"
	    "{\"version\":\"v22.24.0\",\"date\":\"2026-11-10\",\"lts\":\"Jod\",\"v8\":\"12.4\",\"npm\":\"10.9\",\"security\":false},"
	    "{\"version\":\"v22.11.0\",\"date\":\"2024-10-29\",\"lts\":\"Jod\",\"v8\":\"12.4\",\"npm\":\"10.9\",\"security\":false},"
	    "{\"version\":\"v20.20.2\",\"date\":\"2026-04-01\",\"lts\":\"Iron\",\"v8\":\"11.3\",\"npm\":\"10.8\",\"security\":true},"
	    "{\"version\":\"v18.20.8\",\"date\":\"2025-03-27\",\"lts\":\"Hydrogen\",\"v8\":\"10.2\",\"npm\":\"10.8\",\"security\":false}"
	    "]";

	hw_node_release list[16];
	size_t count = 0;
	CHECK_EQ(hw_node_docs_parse_dist_index(fixture, list, 16, &count), 0);
	CHECK_EQ(count, (size_t)6);
	CHECK_EQ(list[0].is_prerelease, 1);
	CHECK_EQ(list[1].is_lts, 1);
	CHECK(strcmp(list[1].lts, "Lithium") == 0, "lts codename");

	hw_node_release m;
	char err[256] = "";

	// latest skips prerelease v27.0.0-alpha.1 and picks v26.15.1.
	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "latest", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v26.15.1") == 0, "latest -> v26.15.1, got %s", m.version);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "lts/*", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v26.15.1") == 0, "lts/* -> v26.15.1, got %s", m.version);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "lts/iron", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v20.20.2") == 0, "lts/iron -> v20.20.2, got %s", m.version);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "v22", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v22.24.0") == 0, "v22 -> v22.24.0, got %s", m.version);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "22.11", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v22.11.0") == 0, "22.11 -> v22.11.0, got %s", m.version);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "v18.20.8", &m, err, sizeof(err)), 0);
	CHECK(strcmp(m.version, "v18.20.8") == 0, "exact match v18.20.8");

	// Missing versions must fail honestly with clear error message.
	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "v22.11.1", &m, err, sizeof(err)), -1);
	CHECK(strstr(err, "does not exist") != NULL, "missing patch error: %s", err);

	CHECK_EQ(hw_node_docs_resolve_version_from_list(list, count, "v99", &m, err, sizeof(err)), -1);
	CHECK(strstr(err, "no Node.js v99.x release") != NULL, "missing major error: %s", err);
}

static void test_html_extraction_api_summary_and_diff(void) {
	const char *html = "<html><head><title>VM | Node.js v22.24.0 Documentation</title></head>"
	                   "<body><nav>Sidebar Noise</nav>"
	                   "<div id=\"apicontent\"><h1>VM (executing JavaScript)</h1>"
	                   "<p>The <code>node:vm</code> module enables compiling &amp; running code.</p>"
	                   "<script>var ignored = 1;</script></div></body></html>";
	char title[128] = "";
	hw_buf text;
	hw_buf_init(&text);
	CHECK_EQ(hw_node_docs_extract_html_text(html, title, sizeof(title), &text), 0);
	CHECK(strcmp(title, "VM | Node.js v22.24.0 Documentation") == 0, "title extracted: %s", title);
	const char *body = (const char *)hw_buf_head(&text);
	CHECK(strstr(body, "compiling & running code") != NULL, "entity decoded: %s", body);
	CHECK(strstr(body, "Sidebar Noise") == NULL, "nav excluded");
	CHECK(strstr(body, "ignored") == NULL, "script excluded");
	hw_buf_free(&text);

	const char *fs_v18 =
	    "{\"type\":\"module\",\"source\":\"doc/api/fs.md\",\"modules\":[{\"textRaw\":\"File system\",\"name\":\"fs\","
	    "\"introduced_in\":\"v0.10.0\",\"stability\":2,\"stabilityText\":\"Stable\","
	    "\"desc\":\"<p>The <code>node:fs</code> module.</p>\","
	    "\"modules\":[{\"textRaw\":\"Synchronous API\",\"name\":\"synchronous_api\","
	    "\"methods\":[{\"textRaw\":\"`fs.readFileSync(path[, options])`\",\"name\":\"readFileSync\","
	    "\"meta\":{\"added\":[\"v0.1.8\"]}},{\"textRaw\":\"`fs.existsSync(path)`\",\"name\":\"existsSync\","
	    "\"meta\":{\"added\":[\"v0.1.21\"]}}]}]}]}";

	const char *fs_v22 =
	    "{\"type\":\"module\",\"source\":\"doc/api/fs.md\",\"modules\":[{\"textRaw\":\"File system\",\"name\":\"fs\","
	    "\"introduced_in\":\"v0.10.0\",\"stability\":2,\"stabilityText\":\"Stable\","
	    "\"desc\":\"<p>The <code>node:fs</code> module.</p>\","
	    "\"classes\":[{\"name\":\"fs.StatFs\",\"meta\":{\"added\":[\"v19.6.0\"]}}],"
	    "\"modules\":[{\"textRaw\":\"Synchronous API\",\"name\":\"synchronous_api\","
	    "\"methods\":[{\"textRaw\":\"`fs.readFileSync(path[, options])`\",\"name\":\"readFileSync\","
	    "\"meta\":{\"added\":[\"v0.1.8\"]}},{\"textRaw\":\"`fs.globSync(pattern)`\",\"name\":\"globSync\","
	    "\"meta\":{\"added\":[\"v22.0.0\"]}},{\"textRaw\":\"`fs.existsSync(path)`\",\"name\":\"existsSync\","
	    "\"meta\":{\"added\":[\"v0.1.21\"],\"deprecated\":[\"v22.0.0\"]}}]}]}]}";

	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";

	CHECK_EQ(hw_node_docs_parse_api_json_summary(fs_v22, "v22.24.0", "fs",
	                                             "https://nodejs.org/docs/v22.24.0/api/fs.json", 1, 1, &out, err,
	                                             sizeof(err)),
	         0);
	const char *js = (const char *)hw_buf_head(&out);
	CHECK(strstr(js, "\"ok\":true") != NULL, "api summary ok");
	CHECK(strstr(js, "\"fs.StatFs\"") != NULL, "class extracted");
	CHECK(strstr(js, "\"globSync\"") != NULL, "method extracted");

	CHECK_EQ(hw_node_docs_diff_api_json(fs_v18, "v18.20.8", fs_v22, "v22.24.0", "fs", 1, &out, err, sizeof(err)), 0);
	const char *diff = (const char *)hw_buf_head(&out);
	CHECK(strstr(diff, "\"classesAdded\":[\"fs.StatFs\"]") != NULL, "diff classesAdded: %s", diff);
	CHECK(strstr(diff, "\"methodsAdded\":[\"synchronous_api.globSync\"]") != NULL, "diff methodsAdded: %s", diff);
	CHECK(strstr(diff, "\"newlyDeprecated\":[\"synchronous_api.existsSync\"]") != NULL, "diff newlyDeprecated: %s",
	      diff);
	hw_buf_free(&out);
}

static void test_mcp_tool_registration_and_errors(void) {
	char out[32768];
	FILE *f = tmpfile();
	CHECK(f != NULL, "tmpfile");
	CHECK_EQ(hw_mcp_handle_line("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}", f), 0);
	fflush(f);
	rewind(f);
	size_t n = fread(out, 1, sizeof(out) - 1, f);
	out[n] = '\0';
	fclose(f);

	CHECK(strstr(out, "\"node_doc_search\"") != NULL, "tools/list has node_doc_search");
	CHECK(strstr(out, "\"node_doc_get\"") != NULL, "tools/list has node_doc_get");
	CHECK(strstr(out, "\"node_doc_versions\"") != NULL, "tools/list has node_doc_versions");
	CHECK(strstr(out, "\"node_doc_api_section\"") != NULL, "tools/list has node_doc_api_section");
	CHECK(strstr(out, "\"node_doc_diff\"") != NULL, "tools/list has node_doc_diff");

	// Missing required arguments return isError:true without hitting network.
	f = tmpfile();
	CHECK(f != NULL, "tmpfile 2");
	CHECK_EQ(
	    hw_mcp_handle_line(
	        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"node_doc_get\",\"arguments\":{\"version\":\"v22\"}}}",
	        f),
	    0);
	fflush(f);
	rewind(f);
	n = fread(out, 1, sizeof(out) - 1, f);
	out[n] = '\0';
	fclose(f);
	CHECK(strstr(out, "\"isError\":true") != NULL, "node_doc_get missing path returns isError");
}

int main(void) {
	RUN(test_path_module_and_url_normalization);
	RUN(test_per_version_cache_ttl_and_corruption);
	RUN(test_dist_index_and_version_resolution);
	RUN(test_html_extraction_api_summary_and_diff);
	RUN(test_mcp_tool_registration_and_errors);
	return 0;
}
