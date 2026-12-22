/*
 * tests/test_hw_mdn.c - Unit tests for pure C11 MDN client URL construction, disk cache,
 * TTL expiry, corrupt-cache recovery, JSON fixture parsing, and MCP tool registration.
 */
#include "mcp/hw_mcp.h"
#include "mcp/hw_mdn.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_url_construction(void) {
	char url[512];

	CHECK_EQ(hw_mdn_build_search_url("fetch api", 5, "en-US", url, sizeof(url)), 0);
	CHECK(strcmp(url, "https://developer.mozilla.org/api/v1/search?locale=en-US&q=fetch%20api&size=5") == 0,
	      "search URL encoded: %s", url);
	CHECK_EQ(hw_mdn_build_search_url("", 5, "en-US", url, sizeof(url)), -1);
	CHECK_EQ(hw_mdn_build_search_url("fetch", 5, "../bad", url, sizeof(url)), -1);

	CHECK_EQ(hw_mdn_build_doc_url("Web/API/Response", "en-US", url, sizeof(url)), 0);
	CHECK(strcmp(url, "https://developer.mozilla.org/en-US/docs/Web/API/Response/index.json") == 0, "doc slug URL: %s",
	      url);

	CHECK_EQ(hw_mdn_build_doc_url("https://developer.mozilla.org/en-US/docs/Web/API/Response#methods", "en-US", url,
	                              sizeof(url)),
	         0);
	CHECK(strcmp(url, "https://developer.mozilla.org/en-US/docs/Web/API/Response/index.json") == 0,
	      "doc full URL stripped fragment: %s", url);

	// Reject non-MDN hosts and path traversal.
	CHECK_EQ(hw_mdn_build_doc_url("https://evil.example/en-US/docs/Web/API/Response", "en-US", url, sizeof(url)), -1);
	CHECK_EQ(hw_mdn_build_doc_url("Web/API/../../etc/passwd", "en-US", url, sizeof(url)), -1);

	CHECK_EQ(hw_mdn_build_interface_url("WebSocket", "en-US", url, sizeof(url)), 0);
	CHECK(strcmp(url, "https://developer.mozilla.org/en-US/docs/Web/API/WebSocket/index.json") == 0,
	      "interface URL: %s", url);

	// BCD URLs: API level, feature level, member level. Must never reference data.json.
	char norm[256], primary[512], raw[512], member[256];

	CHECK_EQ(hw_mdn_build_bcd_urls("Response", norm, sizeof(norm), primary, sizeof(primary), raw, sizeof(raw), member,
	                               sizeof(member)),
	         0);
	CHECK(strcmp(norm, "api.Response") == 0, "api level norm: %s", norm);
	CHECK(strcmp(primary, "https://bcd.developer.mozilla.org/bcd/api/v0/current/api.Response.json") == 0,
	      "api level primary: %s", primary);
	CHECK(strcmp(raw, "https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/Response.json") == 0,
	      "api level raw: %s", raw);
	CHECK(strstr(raw, "data.json") == NULL, "never uses monolithic data.json");

	CHECK_EQ(hw_mdn_build_bcd_urls("css.properties.grid", norm, sizeof(norm), primary, sizeof(primary), raw,
	                               sizeof(raw), member, sizeof(member)),
	         0);
	CHECK(strcmp(norm, "css.properties.grid") == 0, "feature level norm: %s", norm);
	CHECK(strcmp(primary, "https://bcd.developer.mozilla.org/bcd/api/v0/current/css.properties.grid.json") == 0,
	      "feature level primary: %s", primary);
	CHECK(strcmp(raw, "https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/grid.json") == 0,
	      "feature level raw: %s", raw);

	CHECK_EQ(hw_mdn_build_bcd_urls("Response.json", norm, sizeof(norm), primary, sizeof(primary), raw, sizeof(raw),
	                               member, sizeof(member)),
	         0);
	CHECK(strcmp(norm, "api.Response.json") == 0, "member level norm: %s", norm);
	CHECK(strcmp(primary, "https://bcd.developer.mozilla.org/bcd/api/v0/current/api.Response.json.json") == 0,
	      "member level primary: %s", primary);
	CHECK(strcmp(raw, "https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/Response.json") == 0,
	      "member level raw: %s", raw);
	CHECK(strcmp(member, "api.Response.json") == 0, "member path: %s", member);

	// Reject traversal in BCD feature key.
	CHECK_EQ(hw_mdn_build_bcd_urls("api..Response", norm, sizeof(norm), primary, sizeof(primary), raw, sizeof(raw),
	                               member, sizeof(member)),
	         -1);
}

static void test_cache_key_ttl_and_corruption(void) {
	char key[HW_MDN_CACHE_KEY_LEN];
	CHECK_EQ(hw_mdn_cache_key("doc", "../../etc/passwd?foo=bar", key, sizeof(key)), 0);
	CHECK(strncmp(key, "doc_", 4) == 0, "key has prefix");
	CHECK(strstr(key, "..") == NULL && strchr(key, '/') == NULL, "key is traversal-free: %s", key);
	CHECK_EQ(hw_mdn_cache_key("../bad", "x", key, sizeof(key)), -1);

	char dir_tmpl[] = "/tmp/hw_mdn_test_XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp");

	const char *payload = "{\"documents\":[{\"title\":\"Fetch\"}]}";
	CHECK_EQ(hw_mdn_cache_write(dir, key, payload, strlen(payload), 1000), 0);

	hw_buf out;
	hw_buf_init(&out);

	// Fresh read within TTL -> hit.
	CHECK_EQ(hw_mdn_cache_read(dir, key, 60, 1030, &out), 1);
	CHECK(strcmp((const char *)hw_buf_head(&out), payload) == 0, "cache payload roundtrip");

	// Expired read past TTL -> miss.
	CHECK_EQ(hw_mdn_cache_read(dir, key, 60, 1061, &out), 0);

	// Corrupt cache: truncated body -> miss (no crash).
	char full_path[512];
	snprintf(full_path, sizeof(full_path), "%s/%s", dir, key);
	FILE *fp = fopen(full_path, "wb");
	CHECK(fp != NULL, "open corrupt 1");
	fprintf(fp, "HWMDN1 1000 50 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\nshort");
	fclose(fp);
	CHECK_EQ(hw_mdn_cache_read(dir, key, 3600, 1010, &out), 0);

	// Corrupt cache: valid length, tampered content (SHA-256 mismatch) -> miss.
	CHECK_EQ(hw_mdn_cache_write(dir, key, payload, strlen(payload), 1000), 0);
	fp = fopen(full_path, "r+b");
	CHECK(fp != NULL, "open tamper");
	fseek(fp, -2, SEEK_END);
	fputc('X', fp);
	fclose(fp);
	CHECK_EQ(hw_mdn_cache_read(dir, key, 3600, 1010, &out), 0);

	// Corrupt cache: garbage header -> miss.
	fp = fopen(full_path, "wb");
	CHECK(fp != NULL, "open garbage");
	fprintf(fp, "NOT_A_VALID_CACHE_FILE");
	fclose(fp);
	CHECK_EQ(hw_mdn_cache_read(dir, key, 3600, 1010, &out), 0);

	unlink(full_path);
	rmdir(dir);
	hw_buf_free(&out);
}

static void test_fixture_parsers(void) {
	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";

	// 1. Search fixture
	const char *search_json =
	    "{\"documents\":[{\"title\":\"Response\",\"mdn_url\":\"/en-US/docs/Web/API/Response\","
	    "\"slug\":\"web/api/response\",\"summary\":\"Represents the response to a request.\",\"score\":46.5}]}";
	CHECK_EQ(hw_mdn_parse_search_json(search_json, 5, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"title\":\"Response\"") != NULL, "search JSON title");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"count\":1") != NULL, "search JSON count");

	// 2. Doc fixture
	const char *doc_json =
	    "{\"doc\":{\"title\":\"Window: fetch() method\",\"mdn_url\":\"/en-US/docs/Web/API/Window/fetch\","
	    "\"summary\":\"Starts fetching a resource.\",\"baseline\":{\"baseline\":\"high\","
	    "\"baseline_low_date\":\"2017-03-27\",\"support\":{\"chrome\":\"42\",\"firefox\":\"39\"}},"
	    "\"body\":["
	    "{\"type\":\"prose\",\"value\":{\"id\":null,\"content\":\"<p>The <code>fetch()</code> method fetches.</p>\"}},"
	    "{\"type\":\"prose\",\"value\":{\"id\":\"syntax\",\"content\":\"<pre>fetch(resource, options)</pre>\"}},"
	    "{\"type\":\"prose\",\"value\":{\"id\":\"examples\",\"content\":\"<pre>const r = await fetch('/api');</pre>\"}}"
	    "]}}";
	CHECK_EQ(hw_mdn_parse_doc_json(doc_json, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"title\":\"Window: fetch() method\"") != NULL, "doc title");
	CHECK(strstr((const char *)hw_buf_head(&out), "fetch(resource, options)") != NULL, "doc syntax");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"baseline\":\"high\"") != NULL, "doc baseline");

	// 3. Compat fixture (both BCD API v0 shape and raw GitHub shape)
	const char *bcd_v0 =
	    "{\"query\":\"api.Response.json\",\"data\":{\"__compat\":{\"mdn_url\":\"/en-US/docs/Web/API/Response/json\","
	    "\"source_file\":\"api/Response.json\",\"status\":{\"standard_track\":true,\"deprecated\":false,"
	    "\"experimental\":false},\"support\":{\"chrome\":[{\"version_added\":\"42\"}],\"firefox\":[{\"version_added\":\"39\"}]}}}}";
	CHECK_EQ(hw_mdn_parse_compat_json(bcd_v0, "api.Response.json", "api.Response.json", 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"chrome\":\"42\"") != NULL, "bcd v0 chrome");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"firefox\":\"39\"") != NULL, "bcd v0 firefox");

	const char *bcd_raw =
	    "{\"api\":{\"Response\":{\"json\":{\"__compat\":{\"mdn_url\":\"https://developer.mozilla.org/docs/Web/API/Response/json\","
	    "\"status\":{\"standard_track\":true,\"deprecated\":false,\"experimental\":false},"
	    "\"support\":{\"safari\":{\"version_added\":\"10.1\"}}}}}}}";
	CHECK_EQ(hw_mdn_parse_compat_json(bcd_raw, "api.Response.json", "api.Response.json", 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"safari\":\"10.1\"") != NULL, "bcd raw safari");

	// 4. Interface fixture (inheritance SVG + properties + methods + events)
	const char *iface_json =
	    "{\"doc\":{\"title\":\"WebSocket\",\"mdn_url\":\"/en-US/docs/Web/API/WebSocket\","
	    "\"summary\":\"WebSocket API.\",\"body\":["
	    "{\"type\":\"prose\",\"value\":{\"id\":null,\"content\":\"<p>Intro</p><svg><text>EventTarget</text><text>WebSocket</text></svg>\"}},"
	    "{\"type\":\"prose\",\"value\":{\"id\":\"instance_properties\",\"content\":\"<dl><dt><code>readyState</code></dt><dd><p>State.</p></dd></dl>\"}},"
	    "{\"type\":\"prose\",\"value\":{\"id\":\"instance_methods\",\"content\":\"<dl><dt><code>send()</code></dt><dd><p>Sends data.</p></dd></dl>\"}},"
	    "{\"type\":\"prose\",\"value\":{\"id\":\"events\",\"content\":\"<dl><dt><code>message</code></dt><dd><p>Message received.</p></dd></dl>\"}}"
	    "]}}";
	CHECK_EQ(hw_mdn_parse_interface_json(iface_json, "WebSocket", 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"inheritance\":[\"EventTarget\",\"WebSocket\"]") != NULL,
	      "interface inheritance");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"name\":\"readyState\"") != NULL, "interface property");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"name\":\"send()\"") != NULL, "interface method");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"name\":\"message\"") != NULL, "interface event");

	hw_buf_free(&out);
}

static void test_mcp_registration(void) {
	FILE *f = tmpfile();
	CHECK(f != NULL, "tmpfile");
	CHECK_EQ(hw_mcp_handle_line("{\"jsonrpc\":\"2.0\",\"id\":42,\"method\":\"tools/list\",\"params\":{}}", f), 0);
	fflush(f);
	rewind(f);
	char out[16384];
	size_t n = fread(out, 1, sizeof(out) - 1, f);
	out[n] = '\0';
	fclose(f);
	CHECK(strstr(out, "\"hw_mdn_search\"") != NULL, "tools/list has hw_mdn_search");
	CHECK(strstr(out, "\"hw_mdn_doc\"") != NULL, "tools/list has hw_mdn_doc");
	CHECK(strstr(out, "\"hw_mdn_compat\"") != NULL, "tools/list has hw_mdn_compat");
	CHECK(strstr(out, "\"hw_mdn_interface\"") != NULL, "tools/list has hw_mdn_interface");
}

int main(void) {
	RUN(test_url_construction);
	RUN(test_cache_key_ttl_and_corruption);
	RUN(test_fixture_parsers);
	RUN(test_mcp_registration);
	return 0;
}
