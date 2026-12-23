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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
	printf("ok test_hw_ops_roblox_studio\n");
	return 0;
}
