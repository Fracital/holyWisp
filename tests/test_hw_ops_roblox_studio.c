/*
 * tests/test_hw_ops_roblox_studio.c - Unit and parity tests for the 18 Roblox
 * Studio MCP tools in src/mcp/hw_ops_roblox_studio.c.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_roblox_studio.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

static void run_tool(const char *name, const char *args, hw_buf *out, int *is_err) {
	hw_buf_clear(out);
	*is_err = 0;
	int rc = hw_ops_roblox_studio_exec(name, args, out, is_err);
	CHECK_EQ(rc, 0);
	CHECK(hw_buf_avail(out) > 0, "%s", name);
}

static void test_register_and_unknown(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_roblox_studio_schemas(&n);
	CHECK_EQ(n, (size_t)18);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_roblox_studio_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 18);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_roblox_studio_exec("not_a_studio_tool", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_search_game_tree(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("search_game_tree", "{\"query\":\"Workspace\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true,\"count\":1") != NULL, "count 1");
	CHECK(strstr(r, "\"id\":\"workspace\"") != NULL, "workspace id");
	CHECK(strstr(r, "\"parentId\":null") != NULL, "parentId null");

	run_tool("search_game_tree", "{\"className\":\"script\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"count\":1") != NULL, "className filter count");
	CHECK(strstr(r, "\"id\":\"mainscript\"") != NULL, "mainscript found");
	hw_buf_free(&out);
}

static void test_get_instance_properties(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("get_instance_properties", "{\"id\":\"nonexistent-parity-id\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Instance not found: nonexistent-parity-id\"}") == 0,
	      "exact missing error");

	run_tool("get_instance_properties", "{\"id\":\"baseplate\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"color\":\"#4a7c59\"") != NULL, "baseplate color");
	CHECK(strstr(r, "\"anchored\":true") != NULL, "baseplate anchored");
	hw_buf_free(&out);
}

static void test_set_instance_property(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("set_instance_property", "{\"id\":\"nonexistent-parity-id\",\"property\":\"Name\",\"value\":\"Test\"}",
	         &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Instance not found: nonexistent-parity-id\"}") == 0,
	      "missing inst error");

	run_tool("set_instance_property", "{\"id\":\"baseplate\",\"property\":\"__proto__\",\"value\":1}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":false,\"error\":\"Invalid property name.\"}") == 0,
	      "proto rejected");

	run_tool("set_instance_property", "{\"id\":\"baseplate\",\"property\":\"color\",\"value\":\"#ff0000\"}", &out,
	         &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"color\":\"#ff0000\"") != NULL, "updated color");

	run_tool("set_instance_property", "{\"id\":\"baseplate\",\"property\":\"customFlag\",\"value\":42}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"customFlag\":42") != NULL, "added custom prop");
	hw_buf_free(&out);
}

static void test_set_cframe(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("set_cframe", "{\"id\":\"nonexistent-parity-id\",\"position\":[0,0,0]}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Instance not found: nonexistent-parity-id\"}") == 0,
	      "missing inst");

	run_tool("set_cframe", "{\"id\":\"baseplate\",\"position\":[1,2]}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":false,\"error\":\"position must be [x, y, z]\"}") == 0,
	      "bad position len");

	run_tool("set_cframe", "{\"id\":\"baseplate\",\"position\":[1,2,3],\"rotation\":[10,20,30]}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"position\":[1,2,3]") != NULL, "position set");
	CHECK(strstr(r, "\"rotation\":[10,20,30]") != NULL, "rotation set");
	hw_buf_free(&out);
}

static void test_insert_model(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("insert_model", "{\"name\":\"ParityProbePart\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"id\":\"inst_") != NULL, "generated id");
	CHECK(strstr(r, "\"name\":\"ParityProbePart\"") != NULL, "name set");
	CHECK(strstr(r, "\"className\":\"Part\"") != NULL, "default className");
	CHECK(strstr(r, "\"parentId\":\"workspace\"") != NULL, "default parentId");
	CHECK(strstr(r, "\"position\":[0,3,0]") != NULL, "default position");
	CHECK(strstr(r, "\"size\":[4,2,4]") != NULL, "default size");
	CHECK(strstr(r, "\"color\":\"#3b82f6\"") != NULL, "default color");
	CHECK(strstr(r, "\"anchored\":true,\"canCollide\":true,\"transparency\":0") != NULL, "default flags");
	hw_buf_free(&out);
}

static void test_script_read(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("script_read", "{\"id\":\"nonexistent-parity-id\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Script not found: nonexistent-parity-id\"}") == 0,
	      "exact missing script error");

	run_tool("script_read", "{\"id\":\"mainscript\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"id\":\"mainscript\"") != NULL, "id");
	CHECK(strstr(r, "\"name\":\"MainGameLoop\"") != NULL, "name");
	CHECK(strstr(r, "Studio room initialized") != NULL, "source");
	hw_buf_free(&out);
}

static void test_multi_edit(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("multi_edit", "{\"id\":\"nonexistent-parity-id\",\"edits\":[]}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Script not found: nonexistent-parity-id\"}") == 0,
	      "missing script");

	run_tool("multi_edit", "{\"id\":\"mainscript\",\"edits\":[{\"oldText\":\"NOPE\",\"newText\":\"YEP\"}]}", &out,
	         &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"oldText not found in MainGameLoop: NOPE\"}") == 0,
	      "missing oldText");

	run_tool("multi_edit", "{\"id\":\"mainscript\",\"edits\":[{\"oldText\":\"initialized\",\"newText\":\"ready\"}]}",
	         &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"applied\":1") != NULL, "applied 1");
	CHECK(strstr(r, "Studio room ready") != NULL, "edited source");
	hw_buf_free(&out);
}

static void test_run_code(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("run_code", "{\"code\":\"return 1\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"output\":[],\"consoleLength\":1}") == 0, "no prints");

	run_tool("run_code", "{\"code\":\"print('hi')\\nprint(\\\"there\\\")\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"output\":[\"hi\",\"there\"],\"consoleLength\":3}") ==
	          0,
	      "captured prints");
	hw_buf_free(&out);
}

static void test_execute_luau(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("execute_luau", "{\"code\":\"return 1\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"output\":[],\"consoleLength\":1}") == 0,
	      "alias matches run_code");
	hw_buf_free(&out);
}

static void test_get_console_output(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("insert_model", "{\"name\":\"LogTest\"}", &out, &is_err);
	run_tool("run_code", "{\"code\":\"return 1\"}", &out, &is_err);
	run_tool("execute_luau", "{\"code\":\"return 1\"}", &out, &is_err);
	run_tool("get_console_output", "{\"limit\":2}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "Executed snippet (8 chars)") != NULL, "snippet msg");
	CHECK(strstr(r, "LogTest") == NULL, "limit respected");
	CHECK(strstr(r, "\"ts\":\"") != NULL, "ts present");
	CHECK(strstr(r, "\"level\":\"info\"") != NULL, "level present");
	hw_buf_free(&out);
}

static void test_start_stop_play(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("start_stop_play", "{\"mode\":\"play\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"mode\":\"play\"}") == 0, "play mode");

	run_tool("start_stop_play", "{\"mode\":\"stop\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"mode\":\"edit\"}") == 0, "edit mode");
	hw_buf_free(&out);
}

static void test_get_studio_mode(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	run_tool("get_studio_mode", "{}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strcmp((const char *)hw_buf_head(&out), "{\"ok\":true,\"mode\":\"edit\"}") == 0, "default edit");
	hw_buf_free(&out);
}

static void check_fail_closed(const char *tool, const char *args) {
	unsetenv("HW_RCC_DEBUG_TOKEN");
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	run_tool(tool, args, &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(
	    strcmp(
	        (const char *)hw_buf_head(&out),
	        "{\"ok\":false,\"error\":\"HW_RCC_DEBUG_TOKEN is unset or shorter than 24 characters (fail-closed).\"}") ==
	        0,
	    "%s", tool);
	hw_buf_free(&out);
}

static void test_list_live_rooms(void) {
	check_fail_closed("list_live_rooms", "{}");
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	run_tool("list_live_rooms", "{\"baseUrl\":\"ftp://bad\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strcmp((const char *)hw_buf_head(&out),
	             "{\"ok\":false,\"error\":\"Invalid baseUrl (must start with http:// or https://).\"}") == 0,
	      "invalid baseUrl");
	hw_buf_free(&out);
}

static void test_list_live_players(void) {
	check_fail_closed("list_live_players", "{\"roomId\":\"nonexistent-parity-room\"}");
}

static void test_inspect_live_room(void) {
	check_fail_closed("inspect_live_room", "{\"roomId\":\"nonexistent-parity-room\"}");
}

static void test_verify_player_tool(void) {
	check_fail_closed("verify_player_tool", "{\"roomId\":\"nonexistent-parity-room\",\"toolName\":\"TestTool\"}");
}

static void test_live_set_arms(void) {
	check_fail_closed("live_set_arms", "{\"roomId\":\"nonexistent-parity-room\",\"arm\":\"left\",\"shoulder\":1.5}");
}

static void test_live_equip_tool(void) {
	check_fail_closed("live_equip_tool", "{\"roomId\":\"nonexistent-parity-room\",\"slot\":1}");
}

static void test_live_unreachable_with_token(void) {
	setenv("HW_RCC_DEBUG_TOKEN", "01234567890123456789012345678901", 1);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	run_tool("list_live_rooms", "{\"baseUrl\":\"http://127.0.0.1:1\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false,\"error\":") != NULL, "unreachable ok false");
	hw_buf_free(&out);
	unsetenv("HW_RCC_DEBUG_TOKEN");
}

typedef struct mac_mock_srv {
	int listen_fd;
	int port;
	int expected_reqs;
	char last_req[2048];
	char req_lines[8][256];
	int req_count;
} mac_mock_srv;

static void *mac_mock_thread(void *arg) {
	mac_mock_srv *s = (mac_mock_srv *)arg;
	for (int i = 0; i < s->expected_reqs; i++) {
		int cfd = accept(s->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		char buf[4096];
		ssize_t n = recv(cfd, buf, sizeof(buf) - 1, 0);
		if (n > 0) {
			buf[n] = '\0';
			size_t copy_n = (size_t)n;
			if (copy_n >= sizeof(s->last_req)) copy_n = sizeof(s->last_req) - 1;
			memcpy(s->last_req, buf, copy_n);
			s->last_req[copy_n] = '\0';
			if (s->req_count < 8) {
				char *eol = strstr(buf, "\r\n");
				size_t len = eol ? (size_t)(eol - buf) : strlen(buf);
				if (len >= sizeof(s->req_lines[0])) len = sizeof(s->req_lines[0]) - 1;
				memcpy(s->req_lines[s->req_count], buf, len);
				s->req_lines[s->req_count][len] = '\0';
				s->req_count++;
			}
			const char *body = "{\"ok\":true,\"backend\":\"mac\",\"mode\":\"play\"}";
			char resp[512];
			int rlen = snprintf(resp, sizeof(resp),
			                    "HTTP/1.1 200 OK\r\n"
			                    "Content-Type: application/json\r\n"
			                    "Content-Length: %zu\r\n"
			                    "Connection: close\r\n\r\n%s",
			                    strlen(body), body);
			if (rlen > 0) (void)send(cfd, resp, (size_t)rlen, 0);
		}
		close(cfd);
	}
	return NULL;
}

static void test_mac_backend_routing(void) {
	hw_ops_roblox_studio_reset_state();
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	/* Unknown target/backend must fail explicitly. */
	run_tool("get_studio_mode", "{\"target\":\"bogus\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Invalid target/backend 'bogus'") != NULL, "bad target error");

	/* Invalid baseUrl scheme must fail explicitly. */
	run_tool("get_studio_mode", "{\"target\":\"mac\",\"baseUrl\":\"ftp://127.0.0.1:8794\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Invalid macOS Studio bridge URL") != NULL, "bad mac url");

	/* Start loopback test server for the 6 routed calls (5 tools + run_code alias). */
	mac_mock_srv srv;
	memset(&srv, 0, sizeof(srv));
	srv.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(srv.listen_fd >= 0, "socket");
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(srv.listen_fd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(srv.listen_fd, (struct sockaddr *)&addr, &alen), 0);
	srv.port = ntohs(addr.sin_port);
	CHECK_EQ(listen(srv.listen_fd, 8), 0);
	srv.expected_reqs = 6;

	pthread_t th;
	CHECK_EQ(pthread_create(&th, NULL, mac_mock_thread, &srv), 0);

	char env_url[128];
	snprintf(env_url, sizeof(env_url), "http://127.0.0.1:%d", srv.port);
	setenv("HOLYWISP_MAC_STUDIO_URL", env_url, 1);
	unsetenv("HOLYWISP_MAC_STUDIO_TOKEN");

	run_tool("get_studio_mode", "{\"target\":\"mac\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "get_studio_mode mac");

	run_tool("search_game_tree", "{\"backend\":\"mac\",\"query\":\"Baseplate\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "search_game_tree mac");

	run_tool("get_console_output", "{\"target\":\"mac\",\"limit\":10}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "get_console_output mac");

	run_tool("execute_luau", "{\"target\":\"mac\",\"code\":\"print('hi')\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "execute_luau mac");

	run_tool("run_code", "{\"backend\":\"mac\",\"code\":\"return 1\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "run_code mac");

	setenv("HOLYWISP_MAC_STUDIO_TOKEN", "mac-test-bearer-token", 1);
	run_tool("start_stop_play", "{\"target\":\"mac\",\"mode\":\"play\"}", &out, &is_err);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"backend\":\"mac\"") != NULL, "start_stop_play mac");

	pthread_join(th, NULL);
	close(srv.listen_fd);
	unsetenv("HOLYWISP_MAC_STUDIO_URL");
	unsetenv("HOLYWISP_MAC_STUDIO_TOKEN");

	CHECK_EQ(srv.req_count, 6);
	CHECK(strncmp(srv.req_lines[0], "GET /api/studio/mode ", 21) == 0, "route mode");
	CHECK(strncmp(srv.req_lines[1], "POST /api/studio/search_game_tree ", 34) == 0, "route search");
	CHECK(strncmp(srv.req_lines[2], "POST /api/studio/get_console_output ", 36) == 0, "route console");
	CHECK(strncmp(srv.req_lines[3], "POST /api/studio/execute_luau ", 30) == 0, "route execute_luau");
	CHECK(strncmp(srv.req_lines[4], "POST /api/studio/execute_luau ", 30) == 0, "route run_code");
	CHECK(strncmp(srv.req_lines[5], "POST /api/studio/start_stop_play ", 33) == 0, "route play");
	CHECK(strstr(srv.last_req, "Authorization: Bearer mac-test-bearer-token") != NULL, "mac bearer sent");

	/* Unreachable macOS bridge returns clean error. */
	run_tool("get_studio_mode", "{\"target\":\"mac\",\"baseUrl\":\"http://127.0.0.1:1\"}", &out, &is_err);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"ok\":false,\"error\":") != NULL, "mac unreachable");
	hw_buf_free(&out);
}

int main(void) {
	test_register_and_unknown();
	test_search_game_tree();
	test_get_instance_properties();
	test_set_instance_property();
	test_set_cframe();
	test_insert_model();
	test_script_read();
	test_multi_edit();
	test_run_code();
	test_execute_luau();
	test_get_console_output();
	test_start_stop_play();
	test_get_studio_mode();
	test_list_live_rooms();
	test_list_live_players();
	test_inspect_live_room();
	test_verify_player_tool();
	test_live_equip_tool();
	test_live_set_arms();
	test_live_unreachable_with_token();
	test_mac_backend_routing();
	printf("ok test_hw_ops_roblox_studio\n");
	return 0;
}
