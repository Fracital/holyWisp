/*
 * tests/test_hw_mcp.c - Unit tests for pure C11 JSON-RPC 2.0 MCP server.
 */
#include "mcp/hw_mcp.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

static void run_rpc(const char *req, char *out_buf, size_t cap) {
	FILE *f = tmpfile();
	CHECK(f != NULL, "tmpfile");
	CHECK_EQ(hw_mcp_handle_line(req, f), 0);
	fflush(f);
	rewind(f);
	size_t n = fread(out_buf, 1, cap - 1, f);
	out_buf[n] = '\0';
	fclose(f);
}

static void test_initialize_and_tools_list(void) {
	char out[16384];
	run_rpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}", out, sizeof(out));
	CHECK(strstr(out, "\"serverInfo\":{\"name\":\"holywisp-mcp\",\"version\":\"2.0.0-c11\"}") != NULL,
	      "initialize returns c11 serverInfo");

	run_rpc("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\",\"params\":{}}", out, sizeof(out));
	CHECK(strstr(out, "\"hw_ci\"") != NULL, "tools/list includes hw_ci");
	CHECK(strstr(out, "\"hw_verify\"") != NULL, "tools/list includes hw_verify");
	CHECK(strstr(out, "\"hw_ship\"") != NULL, "tools/list includes hw_ship");
	CHECK(strstr(out, "\"hw_npm_browse\"") != NULL, "tools/list includes hw_npm_browse");
	CHECK(strstr(out, "\"hw_npm_info\"") != NULL, "tools/list includes hw_npm_info");
	CHECK(strstr(out, "\"hw_npm_search\"") != NULL, "tools/list includes hw_npm_search");
	CHECK(strstr(out, "\"hw_npm_publish\"") != NULL, "tools/list includes hw_npm_publish");
	CHECK(strstr(out, "\"hw_npm_whoami\"") != NULL, "tools/list includes hw_npm_whoami");
	CHECK(strstr(out, "\"hw_npm_logout\"") != NULL, "tools/list includes hw_npm_logout");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_ci\",\"arguments\":{\"action\":\"targets\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "linux-x64") != NULL, "hw_ci targets returns linux-x64");
	CHECK(strstr(out, "windows-x64") != NULL, "hw_ci targets returns windows-x64");
	CHECK(strstr(out, "\"isError\":false") != NULL, "hw_ci targets succeeds");
}

static void test_honest_errors_and_surface(void) {
	char out[16384];
	run_rpc("{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/list\",\"params\":{}}", out, sizeof(out));
	CHECK(strstr(out, "\"hw_cf_dns\"") == NULL, "unimplemented hw_cf_dns is not advertised");
	CHECK(strstr(out, "\"hw_filter_check\"") == NULL, "unimplemented hw_filter_check is not advertised");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_ci\",\"arguments\":{\"action\":\"latest\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "hw_ci latest without repo fails instead of returning status");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_ci\",\"arguments\":{\"action\":\"hooks\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "unknown hw_ci action fails instead of returning status");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_service_control\",\"arguments\":{\"unit\":\"abulxt-edge-wisp.service\",\"action\":\"mask\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "hw_service_control rejects disallowed action");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_npm_info\",\"arguments\":{}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "hw_npm_info without name returns isError");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_npm_search\",\"arguments\":{}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "hw_npm_search without query returns isError");

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":16,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_npm_publish\",\"arguments\":{\"dir\":\";rm -rf /\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "\"isError\":true") != NULL, "hw_npm_publish rejects unsafe shell chars in dir");
}

int main(void) {
	RUN(test_initialize_and_tools_list);
	RUN(test_honest_errors_and_surface);
	return 0;
}
