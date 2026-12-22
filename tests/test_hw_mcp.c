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

	run_rpc(
	    "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"hw_ci\",\"arguments\":{\"action\":\"targets\"}}}",
	    out, sizeof(out));
	CHECK(strstr(out, "linux-x64") != NULL, "hw_ci targets returns linux-x64");
	CHECK(strstr(out, "windows-x64") != NULL, "hw_ci targets returns windows-x64");
	CHECK(strstr(out, "\"isError\":false") != NULL, "hw_ci targets succeeds");
}

int main(void) {
	RUN(test_initialize_and_tools_list);
	return 0;
}
