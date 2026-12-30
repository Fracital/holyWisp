/*
 * tests/test_studio_parity.c - Unit and real staged-asset parity tests for RobloxStudioBeta.exe
 * contracts (GraphicsMode, auth dialog sizing, OAuth named-pipe envelope, Crossroads.rbxl,
 * all 57 built-in .rbxm plugins, and RobloxStudioRibbon.xml).
 */
#include "holywisp/studio_parity.h"

#include "apps/rcc_rooms.h"
#include "test.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STAGE_ROOT "/home/dev/.cache/vibeos-roblox-studio/stage"
#define STAGE64_DEFAULT_ROOT "/home/user/.cache/vibeos-roblox-studio64/stage"

static const char *studio64_stage_root(void) {
	const char *env = getenv("HW_STUDIO64_STAGE_ROOT");
	return (env && env[0]) ? env : STAGE64_DEFAULT_ROOT;
}

static void test_graphics_mode_and_dialog_size(void) {
	hw_studio_graphics_mode out[4];
	memset(out, 0, sizeof(out));

	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_NO_GRAPHICS, 0, out, 4), 0u);
	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_AUTOMATIC, 0, out, 4), 2u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_D3D11);
	CHECK_EQ(out[1], HW_STUDIO_GFX_OPENGL);

	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_AUTOMATIC, 1, out, 4), 1u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_D3D11);

	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_VULKAN, 0, out, 4), 1u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_VULKAN);

	// 0x00bf67af: OpenGL with GraphicsGLDisableOnWindows=1 rewrites to Automatic -> D3D11 only.
	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_OPENGL, 0, out, 4), 1u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_OPENGL);
	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_OPENGL, 1, out, 4), 1u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_D3D11);

	// 0x00bf67f9: Metal falls into Win32 default arm (D3D11 [, OpenGL]).
	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_METAL, 0, out, 4), 2u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_D3D11);
	CHECK_EQ(out[1], HW_STUDIO_GFX_OPENGL);
	CHECK_EQ(hw_studio_select_graphics_backends(HW_STUDIO_GFX_METAL, 1, out, 4), 1u);
	CHECK_EQ(out[0], HW_STUDIO_GFX_D3D11);

	// 0x03f93630 GraphicsMode -> Device::API translation table.
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(2), 2);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(3), 2);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(4), 0);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(5), 3);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(6), 4);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(7), 5);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(8), 6);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(1), -1);
	CHECK_EQ(hw_studio_graphics_mode_to_device_api(9), -1);

	int w = 0, h = 0;
	hw_studio_embedded_auth_dialog_size(1024, 708, &w, &h);
	CHECK_EQ(w, 500);
	CHECK_EQ(h, 614);

	hw_studio_embedded_auth_dialog_size(1920, 1080, &w, &h);
	CHECK_EQ(h, 864);
	CHECK_EQ(w, 516);

	char buf[128] = "";
	CHECK_EQ(hw_studio_oauth_pipe_name(4242, 0, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "RBX_STUDIO_NS-4242");
	CHECK_EQ(hw_studio_oauth_pipe_name(4242, 1, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "\\\\.\\pipe\\RBX_STUDIO_NS-4242");
	CHECK_EQ(hw_studio_oauth_pipe_name(0, 0, buf, sizeof(buf)), -1);

	CHECK_EQ(hw_studio_dock_layout_key(0, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "LayoutSettings/Docking/0/edit_");
	CHECK_EQ(hw_studio_dock_layout_key(1, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "LayoutSettings/Docking/0/play_");
	CHECK_EQ(hw_studio_dock_layout_key(2, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "LayoutSettings/Docking/0/pserv_");
	CHECK_EQ(hw_studio_dock_layout_key(3, buf, sizeof(buf)), -1);

	CHECK_EQ(hw_studio_cookie_cred_target("https://roblox.in.net", ".ROBLOSECURITY", buf, sizeof(buf)), 0);
	CHECK_STR(buf, "https://roblox.in.net:RobloxStudioAuth.ROBLOSECURITY");
	CHECK_EQ(hw_studio_cookie_cred_target("https://roblox.in.net", "Cookies", buf, sizeof(buf)), 0);
	CHECK_STR(buf, "https://roblox.in.net:RobloxStudioAuthCookies");
	CHECK_EQ(hw_studio_cookie_cred_target("", "Cookies", buf, sizeof(buf)), -1);

	CHECK_EQ(hw_studio_app_settings_plugin_dir("content", 0, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "BuiltInPlugins");
	CHECK_EQ(hw_studio_app_settings_plugin_dir("content", 1, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "BuiltInStandalonePlugins");
	CHECK_EQ(hw_studio_app_settings_plugin_dir("/opt/studio/content", 0, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "/opt/studio/BuiltInPlugins");
	CHECK_EQ(hw_studio_app_settings_plugin_dir("other", 0, buf, sizeof(buf)), -1);

	// UpdateUIManager::initDockWidgetActions (0x00d9cc70).
	CHECK_STR(hw_studio_dock_action_name(1), "toggleObjectExplorerDockAction");
	CHECK_STR(hw_studio_dock_action_name(2), "togglePropertiesDockAction");
	CHECK_STR(hw_studio_dock_action_name(3), "toggleOutputWindowDockAction");
	CHECK_STR(hw_studio_dock_action_name(14), "toggleChatDockAction");
	CHECK(hw_studio_dock_action_name(8) == NULL, "unmapped dock 8");

	// Place-open file type tables (0x05bc97f0 / 0x05bc97f8) and .rbxp project check.
	CHECK_STR(hw_studio_file_type_glob(2), "*.rbxl *.rbxlx");
	CHECK_STR(hw_studio_file_type_glob(5), "*.rbxl");
	CHECK_STR(hw_studio_file_type_glob(6), "*.rbxlx");
	CHECK_STR(hw_studio_file_type_glob(10), "*.rbxp");
	CHECK_STR(hw_studio_file_type_key(1), "Studio.App.FileType.RobloxAllFiles");
	CHECK_STR(hw_studio_file_type_key(11), "Studio.App.FileType.RobloxWorkspaceFiles");
	CHECK(hw_studio_file_type_glob(99) == NULL, "unknown file type");
	CHECK_EQ(hw_studio_is_project_path("/tmp/game.rbxp"), 1);
	CHECK_EQ(hw_studio_is_project_path("GAME.RBXP"), 1);
	CHECK_EQ(hw_studio_is_project_path("game.rbxl"), 0);
	CHECK_EQ(hw_studio_is_project_path(NULL), 0);

	// QTextDocumentPrivate undo/redo steps (0x1000f680 / 0x1000f660) & inactive viewport throttle.
	CHECK_EQ(hw_studio_textdoc_available_undo_steps(0, 5), 0);
	CHECK_EQ(hw_studio_textdoc_available_undo_steps(1, 5), 5);
	CHECK_EQ(hw_studio_textdoc_available_redo_steps(1, 10, 5), 4);
	CHECK_EQ(hw_studio_textdoc_available_redo_steps(1, 5, 5), 0);
	CHECK_EQ(hw_studio_textdoc_available_redo_steps(0, 10, 5), 0);
	CHECK_EQ(hw_studio_inactive_viewport_should_render(0), 0);
	CHECK_EQ(hw_studio_inactive_viewport_should_render(2), 0);
	CHECK_EQ(hw_studio_inactive_viewport_should_render(3), 1);
	CHECK_EQ(hw_studio_inactive_viewport_should_render(7), 1);

	// StudioDockPanelManager::setDockWidgetVisible (0x00da8f40) relative sibling area & Office2016 theme IDs.
	CHECK_EQ(hw_studio_dock_relative_area(2, 0), 2);
	CHECK_EQ(hw_studio_dock_relative_area(2, 1), 8);
	CHECK_EQ(hw_studio_dock_relative_area(1, 1), 8);
	CHECK_EQ(hw_studio_dock_relative_area(4, 1), 2);
	CHECK_EQ(hw_studio_dock_relative_area(8, 1), 2);
	CHECK_EQ(hw_studio_office_theme_valid(1), 1);
	CHECK_EQ(hw_studio_office_theme_valid(3), 1);
	CHECK_EQ(hw_studio_office_theme_valid(0), 0);
	CHECK_EQ(hw_studio_office_theme_valid(2), 0);

	// Wave 4 Studio 0.751 Open Cloud / runtime API route classification.
	CHECK_STR(hw_studio_api_route_classify("/oauth/.well-known/openid-configuration"), "oauth2");
	CHECK_STR(hw_studio_api_route_classify("/datastores/v1/universes/1/standard-datastores"), "datastores");
	CHECK_STR(hw_studio_api_route_classify("/messaging-service/v1/universes/1/topics/news"), "messaging");
	CHECK_STR(hw_studio_api_route_classify("/badges/v1/universes/1/badges"), "badges");
	CHECK_STR(hw_studio_api_route_classify("/game-passes/v1/universes/1/game-passes"), "marketplace");
	CHECK_STR(hw_studio_api_route_classify("/v2/text/filter"), "text_filter");
	CHECK_STR(hw_studio_api_route_classify("/v1/assets/batch"), "asset_delivery");
	CHECK_STR(hw_studio_api_route_classify("/game-join-api/v1/join-game"), "gamejoin");
	CHECK_STR(hw_studio_api_route_classify("/toolbox-service/v1/marketplace/10"), "toolbox");
	CHECK_STR(hw_studio_api_route_classify("/develop/v2/universes/1/configuration"), "develop");
	CHECK_STR(hw_studio_api_route_classify("/team-create-api/v1/universes/1/collaborators"), "team_create");
	CHECK_STR(hw_studio_api_route_classify("/v1/presence/users"), "presence");
	CHECK_STR(hw_studio_api_route_classify("/v1/avatar/metadata"), "avatar");
	CHECK(hw_studio_api_route_classify("/nonexistent/route") == NULL, "unknown API route");
}

static void test_oauth_pipe_contract(void) {
	hw_buf env;
	hw_buf_init(&env);
	char err[256] = "";
	char code[128] = "";

	CHECK_EQ(hw_studio_oauth_build_envelope("https://roblox.int.eli.gift", "Studio", 4242, "hw_code_1_1797991276",
	                                        "st+abc/123==", &env, err, sizeof(err)),
	         0);
	CHECK_EQ(hw_studio_oauth_validate_envelope((const char *)hw_buf_head(&env), hw_buf_avail(&env),
	                                           "https://roblox.int.eli.gift-Studio", "st+abc/123==", code, sizeof(code),
	                                           err, sizeof(err)),
	         0);
	CHECK_STR(code, "hw_code_1_1797991276");
	hw_buf_free(&env);

	// JSON-escape round-trip with quotes, backslashes, tabs, and newlines in code/state.
	hw_buf esc_env;
	hw_buf_init(&esc_env);
	const char *tricky_code = "c\"a\\b\tc\nd";
	const char *tricky_state = "s\"1\\2\t3";
	CHECK_EQ(hw_studio_oauth_build_envelope("https://roblox.in.net", "Studio", 99, tricky_code, tricky_state, &esc_env,
	                                        err, sizeof(err)),
	         0);
	CHECK_EQ(hw_studio_oauth_validate_envelope((const char *)hw_buf_head(&esc_env), hw_buf_avail(&esc_env),
	                                           "https://roblox.in.net-Studio", tricky_state, code, sizeof(code), err,
	                                           sizeof(err)),
	         0);
	CHECK_STR(code, tricky_code);
	hw_buf_free(&esc_env);

	// Mismatch 1: userid combined with code + state must be rejected.
	const char *m1 = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                 "\"Event\":\"ExternalLoginFlow\","
	                 "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\",\\\"userid\\\":\\\"42\\\"}\","
	                 "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(m1, strlen(m1), "https://roblox.int.eli.gift-Studio", "s1", code,
	                                           sizeof(code), err, sizeof(err)),
	         -1);

	// Mismatch 2: missing state must be rejected.
	const char *m2 = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                 "\"Event\":\"ExternalLoginFlow\","
	                 "\"Message\":\"{\\\"code\\\":\\\"c1\\\"}\","
	                 "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(m2, strlen(m2), "https://roblox.int.eli.gift-Studio", "s1", code,
	                                           sizeof(code), err, sizeof(err)),
	         -1);

	// Mismatch 3: wrong BuildIdentifier must be rejected.
	const char *m3 = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://other.example-Studio\","
	                 "\"Event\":\"ExternalLoginFlow\","
	                 "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\"}\","
	                 "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(m3, strlen(m3), "https://roblox.int.eli.gift-Studio", "s1", code,
	                                           sizeof(code), err, sizeof(err)),
	         -1);

	// Wrong SchemaVersion must be rejected.
	const char *bad_ver = "{\"SchemaVersion\":2,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                      "\"Event\":\"ExternalLoginFlow\","
	                      "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\"}\","
	                      "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(bad_ver, strlen(bad_ver), "https://roblox.int.eli.gift-Studio", "s1",
	                                           code, sizeof(code), err, sizeof(err)),
	         -1);

	// State mismatch must be rejected.
	const char *bad_state = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                        "\"Event\":\"ExternalLoginFlow\","
	                        "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"wrong\\\"}\","
	                        "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(bad_state, strlen(bad_state), "https://roblox.int.eli.gift-Studio", "s1",
	                                           code, sizeof(code), err, sizeof(err)),
	         -1);

	// Unknown inner key must be rejected.
	const char *bad_key = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                      "\"Event\":\"ExternalLoginFlow\","
	                      "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\",\\\"extra\\\":\\\"x\\\"}\","
	                      "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(bad_key, strlen(bad_key), "https://roblox.int.eli.gift-Studio", "s1",
	                                           code, sizeof(code), err, sizeof(err)),
	         -1);

	// Non-numeric ProcessId must be rejected.
	const char *bad_pid = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                      "\"Event\":\"ExternalLoginFlow\","
	                      "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\"}\","
	                      "\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":\"abc\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(bad_pid, strlen(bad_pid), "https://roblox.int.eli.gift-Studio", "s1",
	                                           code, sizeof(code), err, sizeof(err)),
	         -1);

	// Channel exceeding uint32_t must be rejected.
	const char *bad_chan = "{\"SchemaVersion\":1,\"BuildIdentifier\":\"https://roblox.int.eli.gift-Studio\","
	                       "\"Event\":\"ExternalLoginFlow\","
	                       "\"Message\":\"{\\\"code\\\":\\\"c1\\\",\\\"state\\\":\\\"s1\\\"}\","
	                       "\"ProcessContext\":2,\"Channel\":4294967296,\"ProcessId\":\"4242\"}";
	CHECK_EQ(hw_studio_oauth_validate_envelope(bad_chan, strlen(bad_chan), "https://roblox.int.eli.gift-Studio", "s1",
	                                           code, sizeof(code), err, sizeof(err)),
	         -1);

	// Mode 1 (WebLaunchUserId, 0x00fccfbf): decimal userid only.
	int64_t uid = 0;
	const char *mode1_ok = "{\"userid\":\"1234567890\"}";
	CHECK_EQ(hw_studio_oauth_validate_launch_mode1(mode1_ok, strlen(mode1_ok), &uid, err, sizeof(err)), 0);
	CHECK_EQ(uid, 1234567890LL);

	const char *mode1_mix = "{\"userid\":\"42\",\"code\":\"c1\"}";
	CHECK_EQ(hw_studio_oauth_validate_launch_mode1(mode1_mix, strlen(mode1_mix), &uid, err, sizeof(err)), -1);

	const char *mode1_bad_uid = "{\"userid\":\"notanumber\"}";
	CHECK_EQ(hw_studio_oauth_validate_launch_mode1(mode1_bad_uid, strlen(mode1_bad_uid), &uid, err, sizeof(err)), -1);

	const char *mode1_empty = "{}";
	CHECK_EQ(hw_studio_oauth_validate_launch_mode1(mode1_empty, strlen(mode1_empty), &uid, err, sizeof(err)), -1);
}

static void test_staged_crossroads_rbxl(void) {
	const char *path = STAGE_ROOT "/Places/Crossroads.rbxl";
	if (access(path, R_OK) != 0) {
		printf("skip test_staged_crossroads_rbxl (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_rcc_place place;
	memset(&place, 0, sizeof(place));
	char err[256] = "";
	int rc = hw_rcc_place_load(path, &place, err, sizeof(err));
	CHECK_EQ(rc, 0);
	CHECK_EQ(place.class_count, 102u);
	CHECK_EQ(place.instance_count, 4617u);
	hw_rcc_place_free(&place);
}

static size_t load_rbxm_dir(const char *dir_path) {
	DIR *d = opendir(dir_path);
	CHECK(d != NULL, "opendir plugin dir");
	size_t loaded = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		size_t nlen = strlen(de->d_name);
		if (nlen < 6 || strcmp(de->d_name + nlen - 5, ".rbxm") != 0) continue;
		char full[1024];
		snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
		hw_rcc_place place;
		memset(&place, 0, sizeof(place));
		char err[256] = "";
		int rc = hw_rcc_place_load(full, &place, err, sizeof(err));
		if (rc != 0) {
			fprintf(stderr, "plugin load failed: %s: %s\n", de->d_name, err);
		}
		CHECK_EQ(rc, 0);
		hw_rcc_place_free(&place);
		loaded++;
	}
	closedir(d);
	return loaded;
}

static void test_staged_builtin_plugins_rbxm(void) {
	const char *p1 = STAGE_ROOT "/BuiltInPlugins/Optimized_Embedded_Signature";
	const char *p2 = STAGE_ROOT "/BuiltInStandalonePlugins/Optimized_Embedded_Signature";
	if (access(p1, R_OK) != 0 || access(p2, R_OK) != 0) {
		printf("skip test_staged_builtin_plugins_rbxm (%s not present)\n", STAGE_ROOT);
		fflush(stdout);
		g_checks++;
		return;
	}

	size_t n1 = load_rbxm_dir(p1);
	size_t n2 = load_rbxm_dir(p2);
	CHECK_EQ(n1, 51u);
	CHECK_EQ(n2, 6u);
	CHECK_EQ(n1 + n2, 57u);
}

static void test_staged_ribbon_xml(void) {
	const char *path = STAGE_ROOT "/RobloxStudioRibbon.xml";
	if (access(path, R_OK) != 0) {
		printf("skip test_staged_ribbon_xml (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_ribbon_stats st;
	char err[256] = "";
	CHECK_EQ(hw_studio_ribbon_inspect_xml(path, &st, err, sizeof(err)), 0);
	CHECK_EQ(st.tabs, 9u);
	CHECK_EQ(st.groups, 48u);
	CHECK_EQ(st.quick_access_items, 12u);
	CHECK_EQ(st.system_button_items, 20u);
}

static void test_staged64_system_menu_xml(void) {
	const char *root = studio64_stage_root();
	char sys_path[1024];
	char start_path[1024];
	snprintf(sys_path, sizeof(sys_path), "%s/SystemMenu.xml", root);
	snprintf(start_path, sizeof(start_path), "%s/StartPageSystemMenu.xml", root);
	if (access(sys_path, R_OK) != 0 || access(start_path, R_OK) != 0) {
		printf("skip test_staged64_system_menu_xml (%s not present)\n", root);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_system_menu_stats sys_st;
	char err[256] = "";
	CHECK_EQ(hw_studio_system_menu_inspect_xml(sys_path, &sys_st, err, sizeof(err)), 0);
	CHECK_EQ(sys_st.menus, 7u);
	CHECK_EQ(sys_st.submenus, 17u);
	CHECK_EQ(sys_st.actions, 168u);
	CHECK_EQ(sys_st.separators, 33u);
	CHECK_EQ(sys_st.expansions, 2u);
	CHECK_EQ(sys_st.action_groups, 2u);
	CHECK_EQ(sys_st.fflag_gated, 15u);
	CHECK_EQ(sys_st.internal_items, 3u);
	CHECK_EQ(sys_st.windows_only, 3u);
	CHECK_EQ(sys_st.debug_only, 1u);

	hw_studio_system_menu_action_info act;
	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "exportPlaceAsGltfAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "File");
	CHECK_STR(act.submenu_name, "");
	CHECK_STR(act.fflag, "DevAssetExport");
	CHECK_EQ(act.windows_only, 0);

	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "simulationPlayAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "Test");
	CHECK_STR(act.submenu_name, "StartTestSession");
	CHECK_STR(act.fflag, "");

	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "fileExitAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "File");
	CHECK_EQ(act.windows_only, 1);

	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "toggleStudioInternalDebuggerDockAction", &act, err,
	                                               sizeof(err)),
	         0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "Window");
	CHECK_STR(act.submenu_name, "Debug");
	CHECK_EQ(act.internal_only, 1);

	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "undoAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "Edit");
	CHECK_STR(act.menu_enabled_if, "place");
	CHECK_STR(act.menu_visible_if, "place");

	CHECK_EQ(hw_studio_system_menu_find_action_xml(sys_path, "toggle3DGridAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	CHECK_STR(act.menu_name, "View");
	CHECK_STR(act.submenu_name, "Show Grid");
	CHECK_STR(act.menu_enabled_if, "doc:ide;gst:edit");
	CHECK_STR(act.menu_visible_if, "place");

	hw_studio_system_menu_stats start_st;
	CHECK_EQ(hw_studio_system_menu_inspect_xml(start_path, &start_st, err, sizeof(err)), 0);
	CHECK_EQ(start_st.menus, 3u);
	CHECK_EQ(start_st.submenus, 1u);
	CHECK_EQ(start_st.actions, 21u);
	CHECK_EQ(start_st.separators, 7u);
	CHECK_EQ(start_st.expansions, 1u);
	CHECK_EQ(start_st.action_groups, 0u);
	CHECK_EQ(start_st.fflag_gated, 3u);
	CHECK_EQ(start_st.internal_items, 1u);
	CHECK_EQ(start_st.windows_only, 2u);
	CHECK_EQ(start_st.debug_only, 0u);
}

static void test_staged64_oauth2_config_json(void) {
	const char *root = studio64_stage_root();
	char path[1024];
	snprintf(path, sizeof(path), "%s/ApplicationConfig/OAuth2Config.json", root);
	if (access(path, R_OK) != 0) {
		printf("skip test_staged64_oauth2_config_json (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_oauth2_config cfg;
	char err[256] = "";
	CHECK_EQ(hw_studio_oauth2_config_inspect_json(path, &cfg, err, sizeof(err)), 0);
	CHECK_EQ(cfg.distributor_count, 2u);
	CHECK_STR(cfg.client_id, "7968549422692352298");
	CHECK_STR(cfg.metadata_url, "https://apis.roblox.com/oauth/.well-known/openid-configuration");
	CHECK_STR(cfg.china_client_id, "6154550030602747221");
	CHECK_STR(cfg.china_metadata_url, "https://apis.api.robloxdev.cn/oauth/.well-known/openid-configuration");
}

static void test_staged64_app_settings_xml(void) {
	const char *root = studio64_stage_root();
	char path[1024];
	snprintf(path, sizeof(path), "%s/AppSettings.xml", root);
	if (access(path, R_OK) != 0) {
		printf("skip test_staged64_app_settings_xml (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_app_settings settings;
	char err[256] = "";
	CHECK_EQ(hw_studio_app_settings_inspect_xml(path, &settings, err, sizeof(err)), 0);
	CHECK_STR(settings.content_folder, "content");
	CHECK_STR(settings.base_url, "http://www.roblox.com");
}

static void test_staged64_component_types_luau(void) {
	const char *root = studio64_stage_root();
	char path[1024];
	snprintf(path, sizeof(path), "%s/ComponentTypes.d.luau", root);
	if (access(path, R_OK) != 0) {
		printf("skip test_staged64_component_types_luau (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_component_types_stats st;
	char err[256] = "";
	CHECK_EQ(hw_studio_component_types_inspect_luau(path, &st, err, sizeof(err)), 0);
	CHECK_EQ(st.export_types, 68u);
	CHECK_EQ(st.extern_types, 71u);
	CHECK_EQ(st.methods, 314u);
	CHECK_EQ(st.signals, 75u);

	hw_studio_component_extern_info info;
	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "Actions", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 10u);
	CHECK_EQ(info.signals, 0u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "Settings", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 10u);
	CHECK_EQ(info.signals, 0u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "StudioDeviceEmulator", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 32u);
	CHECK_EQ(info.signals, 9u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "SystemMenuController", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 2u);
	CHECK_EQ(info.signals, 1u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "WebBrowserManager", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 9u);
	CHECK_EQ(info.signals, 0u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "Widgets", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 5u);
	CHECK_EQ(info.signals, 0u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "WindowChromeController", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 1);
	CHECK_EQ(info.methods, 5u);
	CHECK_EQ(info.signals, 2u);

	CHECK_EQ(hw_studio_component_types_find_extern_luau(path, "NonExistentComponent", &info, err, sizeof(err)), 0);
	CHECK_EQ(info.found, 0);
	CHECK_EQ(info.methods, 0u);
	CHECK_EQ(info.signals, 0u);

	hw_studio_component_export_info exp;
	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "ActionUpdateInfo", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 1);
	CHECK_EQ(exp.fields, 10u);
	CHECK_EQ(exp.optional_fields, 8u);

	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "AssetMetadata", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 1);
	CHECK_EQ(exp.fields, 5u);
	CHECK_EQ(exp.optional_fields, 0u);

	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "DialogProperties", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 1);
	CHECK_EQ(exp.fields, 12u);
	CHECK_EQ(exp.optional_fields, 10u);

	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "EmulatedDeviceInfo", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 1);
	CHECK_EQ(exp.fields, 13u);
	CHECK_EQ(exp.optional_fields, 1u);

	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "PlayTestConfig", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 1);
	CHECK_EQ(exp.fields, 8u);
	CHECK_EQ(exp.optional_fields, 0u);

	CHECK_EQ(hw_studio_component_types_find_export_luau(path, "NoSuchExportType", &exp, err, sizeof(err)), 0);
	CHECK_EQ(exp.found, 0);

	char sig[256] = "";
	int mfound = 0;
	CHECK_EQ(hw_studio_component_types_find_method_luau(path, "SystemMenuController", "GetSystemMenuAsync", sig,
	                                                    sizeof(sig), &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "(self): {[number]: SystemMenuDefinition}");

	CHECK_EQ(hw_studio_component_types_find_method_luau(path, "WindowChromeController", "GetWindowTitleAsync", sig,
	                                                    sizeof(sig), &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "(self): string");

	CHECK_EQ(hw_studio_component_types_find_method_luau(path, "WebBrowserManager", "IsAvailableAsync", sig, sizeof(sig),
	                                                    &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "(self): boolean");

	CHECK_EQ(hw_studio_component_types_find_method_luau(path, "Widgets", "NoSuchMethod", sig, sizeof(sig), &mfound, err,
	                                                    sizeof(err)),
	         0);
	CHECK_EQ(mfound, 0);

	CHECK_EQ(hw_studio_component_types_find_signal_luau(path, "SystemMenuController", "OnSystemMenuChanged", sig,
	                                                    sizeof(sig), &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "ComponentScriptSignal<{[number]: SystemMenuDefinition}>");

	CHECK_EQ(hw_studio_component_types_find_signal_luau(path, "WindowChromeController", "WindowTitleChanged", sig,
	                                                    sizeof(sig), &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "ComponentScriptSignal<string>");

	CHECK_EQ(hw_studio_component_types_find_signal_luau(path, "StudioDeviceEmulator", "EmulatedDeviceChanged", sig,
	                                                    sizeof(sig), &mfound, err, sizeof(err)),
	         0);
	CHECK_EQ(mfound, 1);
	CHECK_STR(sig, "ComponentScriptSignal<EmulatedDeviceInfo>");

	CHECK_EQ(hw_studio_component_types_find_signal_luau(path, "Widgets", "NoSuchSignal", sig, sizeof(sig), &mfound, err,
	                                                    sizeof(err)),
	         0);
	CHECK_EQ(mfound, 0);
}

static void test_staged64_reflection_metadata_xml(void) {
	const char *root = studio64_stage_root();
	char path[1024];
	snprintf(path, sizeof(path), "%s/ReflectionMetadata.xml", root);
	if (access(path, R_OK) != 0) {
		printf("skip test_staged64_reflection_metadata_xml (%s not present)\n", path);
		fflush(stdout);
		g_checks++;
		return;
	}

	hw_studio_reflection_stats st;
	char err[256] = "";
	CHECK_EQ(hw_studio_reflection_metadata_inspect_xml(path, &st, err, sizeof(err)), 0);
	CHECK_EQ(st.classes, 430u);
	CHECK_EQ(st.explorer_image_indices, 308u);
	CHECK_EQ(st.preferred_parents, 167u);
	CHECK_EQ(st.members, 1238u);
	CHECK_EQ(st.enums, 13u);
	CHECK_EQ(st.enum_items, 39u);
	CHECK_EQ(st.property_containers, 162u);
	CHECK_EQ(st.function_containers, 41u);
	CHECK_EQ(st.event_containers, 21u);
	CHECK_EQ(st.yield_function_containers, 11u);
	CHECK_EQ(st.callback_containers, 4u);
	CHECK_EQ(st.non_browsable_classes, 35u);

	hw_studio_reflection_class_info cls;
	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "Workspace", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.has_explorer_image_index, 1);
	CHECK_EQ(cls.explorer_image_index, 19);
	CHECK_EQ(cls.has_explorer_order, 1);
	CHECK_EQ(cls.explorer_order, 5);

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "Part", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.explorer_image_index, 1);
	CHECK_EQ(cls.explorer_order, 110);
	CHECK_STR(cls.class_category, "Parts");
	CHECK_STR(cls.preferred_parent, "Workspace");

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "MeshPart", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.explorer_image_index, 73);
	CHECK_EQ(cls.explorer_order, 105);
	CHECK_EQ(cls.browsable, 1);
	CHECK_EQ(cls.insertable, 1);
	CHECK_STR(cls.class_category, "Parts");
	CHECK_STR(cls.preferred_parent, "Model");

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "Terrain", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.explorer_image_index, 65);
	CHECK_EQ(cls.explorer_order, 5);
	CHECK_EQ(cls.browsable, 1);
	CHECK_EQ(cls.insertable, 0);

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "TouchTransmitter", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.browsable, 0);
	CHECK_EQ(cls.explorer_image_index, 37);

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "Glue", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_EQ(cls.deprecated, 1);
	CHECK_STR(cls.preferred_parent, "BasePart");

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "CanvasGroup", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_STR(cls.preferred_parents, "GuiBase2d");

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "WrapTarget", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 1);
	CHECK_STR(cls.preferred_parents, "Model");

	CHECK_EQ(hw_studio_reflection_find_class_xml(path, "NoSuchStudioClass", &cls, err, sizeof(err)), 0);
	CHECK_EQ(cls.found, 0);

	hw_studio_reflection_enum_info en;
	CHECK_EQ(hw_studio_reflection_find_enum_xml(path, "PartType", &en, err, sizeof(err)), 0);
	CHECK_EQ(en.found, 1);
	CHECK_EQ(en.item_count, 6u);
	CHECK_STR(en.first_item, "Ball");
	CHECK_STR(en.last_item, "Capsule");

	CHECK_EQ(hw_studio_reflection_find_enum_xml(path, "Material", &en, err, sizeof(err)), 0);
	CHECK_EQ(en.found, 1);
	CHECK_EQ(en.item_count, 15u);
	CHECK_STR(en.first_item, "Air");
	CHECK_STR(en.last_item, "Pavement");

	CHECK_EQ(hw_studio_reflection_find_enum_xml(path, "ScaleType", &en, err, sizeof(err)), 0);
	CHECK_EQ(en.found, 1);
	CHECK_EQ(en.item_count, 5u);
	CHECK_STR(en.first_item, "Stretch");
	CHECK_STR(en.last_item, "Crop");

	CHECK_EQ(hw_studio_reflection_find_enum_xml(path, "SaveFilter", &en, err, sizeof(err)), 0);
	CHECK_EQ(en.found, 1);
	CHECK_EQ(en.item_count, 0u);

	CHECK_EQ(hw_studio_reflection_find_enum_xml(path, "NoSuchEnum", &en, err, sizeof(err)), 0);
	CHECK_EQ(en.found, 0);

	hw_studio_reflection_member_info mem;
	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "Size", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.has_property_order, 1);
	CHECK_EQ(mem.property_order, 50);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "CanCollide", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.property_order, 1000);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "CanQuery", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.property_order, 1001);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "CanTouch", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.property_order, 1002);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "makeJoints", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.deprecated, 1);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "TeleportService", "CustomizedTeleportUI", &mem, err,
	                                              sizeof(err)),
	         0);
	CHECK_EQ(mem.found, 1);
	CHECK_EQ(mem.deprecated, 1);

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "Sound", "Volume", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_STR(mem.slider_scaling, "Square");

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "ServiceProvider", "GetService", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_STR(mem.constraint, "Instance:isService:0");

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "Instance", "IsA", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 1);
	CHECK_STR(mem.constraint, "Instance:Any:0");

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "RigidConstraint", "DestructionEnabled", &mem, err, sizeof(err)),
	         0);
	CHECK_EQ(mem.found, 1);
	CHECK_STR(mem.fflag, "SimSolverEnableDestruction");

	CHECK_EQ(hw_studio_reflection_find_member_xml(path, "BasePart", "NoSuchProp", &mem, err, sizeof(err)), 0);
	CHECK_EQ(mem.found, 0);
}

static void test_rbxm_header_and_security_identities(void) {
	uint8_t hdr[32] = {
	    '<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n',
	    0x00, 0x00,             // version = 0
	    0x66, 0x00, 0x00, 0x00, // class_count = 102
	    0x09, 0x12, 0x00, 0x00, // instance_count = 4617
	    0, 0, 0, 0, 0, 0, 0, 0,
	};
	hw_studio_rbxm_header parsed;
	char err[256] = "";
	CHECK_EQ(hw_studio_rbxm_classify_format(hdr, sizeof(hdr)), 1);
	CHECK_EQ(hw_studio_rbxm_classify_format((const uint8_t *)"<roblox version=\"4\">", 20), 0);
	CHECK_EQ(hw_studio_rbxm_classify_format((const uint8_t *)"<rob", 4), -1);
	CHECK_EQ(hw_studio_rbxm_classify_format((const uint8_t *)"NOT_ROBLOX", 10), -1);
	CHECK_EQ(hw_studio_rbxm_parse_header(hdr, sizeof(hdr), &parsed, err, sizeof(err)), 0);
	CHECK_EQ(parsed.version, 0u);
	CHECK_EQ(parsed.class_count, 102u);
	CHECK_EQ(parsed.instance_count, 4617u);

	// Non-zero version must be rejected (0x015875ad).
	hdr[14] = 1;
	CHECK_EQ(hw_studio_rbxm_parse_header(hdr, sizeof(hdr), &parsed, err, sizeof(err)), -1);
	hdr[14] = 0;

	// Truncated header and bad magic must be rejected.
	CHECK_EQ(hw_studio_rbxm_parse_header(hdr, 16, &parsed, err, sizeof(err)), -1);
	hdr[0] = 'X';
	CHECK_EQ(hw_studio_rbxm_parse_header(hdr, sizeof(hdr), &parsed, err, sizeof(err)), -1);

	const uint8_t zstd_magic[8] = {0x28, 0xb5, 0x2f, 0xfd, 0x00, 0x00, 0x00, 0x00};
	const uint8_t lz4_bytes[8] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};
	CHECK_EQ(hw_studio_rbxm_detect_compression(0, lz4_bytes, sizeof(lz4_bytes)), HW_STUDIO_RBXM_COMP_NONE);
	CHECK_EQ(hw_studio_rbxm_detect_compression(8, zstd_magic, sizeof(zstd_magic)), HW_STUDIO_RBXM_COMP_ZSTD);
	CHECK_EQ(hw_studio_rbxm_detect_compression(4, zstd_magic, 4), HW_STUDIO_RBXM_COMP_LZ4);
	CHECK_EQ(hw_studio_rbxm_detect_compression(8, lz4_bytes, sizeof(lz4_bytes)), HW_STUDIO_RBXM_COMP_LZ4);

	CHECK_EQ(hw_studio_security_identity_level("GameScript"), 2);
	CHECK_EQ(hw_studio_security_identity_level("CommandBar"), 4);
	CHECK_EQ(hw_studio_security_identity_level("ElevatedStudioPlugin"), 6);
	CHECK_EQ(hw_studio_security_identity_level("Unknown"), -1);

	// Interleaved BE zigzag-delta referents: target [-1, 0, 2, -1]
	// deltas: -1 (zz=1), +1 (zz=2), +2 (zz=4), -3 (zz=5)
	const uint8_t refs_in[16] = {
	    0, 0, 0, 0, // byte 3 (MSB)
	    0, 0, 0, 0, // byte 2
	    0, 0, 0, 0, // byte 1
	    1, 2, 4, 5, // byte 0 (LSB)
	};
	int32_t refs_out[4] = {0, 0, 0, 0};
	CHECK_EQ(hw_studio_rbxm_decode_referents(refs_in, sizeof(refs_in), refs_out, 4), 0);
	CHECK_EQ(refs_out[0], -1);
	CHECK_EQ(refs_out[1], 0);
	CHECK_EQ(refs_out[2], 2);
	CHECK_EQ(refs_out[3], -1);
	CHECK_EQ(hw_studio_rbxm_decode_referents(refs_in, 12, refs_out, 4), -1);
	CHECK_EQ(hw_studio_rbxm_decode_referents(NULL, 0, NULL, 0), 0);

	// Rotated IEEE-754 Float32: 0.0f -> 0x00000000, 1.0f (0x3f800000) -> rotl1 = 0x7f000000,
	// -1.0f (0xbf800000) -> rotl1 = 0x7f000001, 3.5f (0x40600000) -> rotl1 = 0x80c00000.
	const uint8_t flt_in[16] = {
	    0x00, 0x7f, 0x7f, 0x80, // MSB
	    0x00, 0x00, 0x00, 0xc0, // byte 2
	    0x00, 0x00, 0x00, 0x00, // byte 1
	    0x00, 0x00, 0x01, 0x00, // LSB
	};
	float flt_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_floats(flt_in, sizeof(flt_in), flt_out, 4), 0);
	CHECK(flt_out[0] == 0.0f, "float 0.0");
	CHECK(flt_out[1] == 1.0f, "float 1.0");
	CHECK(flt_out[2] == -1.0f, "float -1.0");
	CHECK(flt_out[3] == 3.5f, "float 3.5");
	CHECK_EQ(hw_studio_rbxm_decode_floats(flt_in, 12, flt_out, 4), -1);

	CHECK_STR(hw_studio_rbxm_prop_type_name(0x01), "String");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x04), "Float32");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x10), "CFrame");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x1c), "SharedString");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x21), "SecurityCapabilities");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x22), "Content");
	CHECK_STR(hw_studio_rbxm_prop_type_name(0x23), "ContentMap");
	CHECK(hw_studio_rbxm_prop_type_name(0x00) == NULL, "unknown prop 0x00");
	CHECK(hw_studio_rbxm_prop_type_name(0xff) == NULL, "unknown prop 0xff");

	// 16-byte chunk header parser (uncompressed END\0 + compressed INST + invalid 4CC).
	const uint8_t end_chunk[16] = {
	    'E', 'N', 'D', '\0', 0, 0, 0, 0, 9, 0, 0, 0, 0, 0, 0, 0,
	};
	hw_studio_rbxm_chunk_header ch;
	CHECK_EQ(hw_studio_rbxm_parse_chunk_header(end_chunk, sizeof(end_chunk), &ch, err, sizeof(err)), 0);
	CHECK_STR(ch.tag, "END");
	CHECK_EQ(ch.compressed_len, 0u);
	CHECK_EQ(ch.uncompressed_len, 9u);
	CHECK_EQ(ch.payload_len, 9u);

	const uint8_t inst_chunk[16] = {
	    'I', 'N', 'S', 'T', 42, 0, 0, 0, 128, 0, 0, 0, 0, 0, 0, 0,
	};
	CHECK_EQ(hw_studio_rbxm_parse_chunk_header(inst_chunk, sizeof(inst_chunk), &ch, err, sizeof(err)), 0);
	CHECK_STR(ch.tag, "INST");
	CHECK_EQ(ch.compressed_len, 42u);
	CHECK_EQ(ch.uncompressed_len, 128u);
	CHECK_EQ(ch.payload_len, 42u);

	const uint8_t bad_chunk[16] = {'B', 'A', 'D', '!', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	CHECK_EQ(hw_studio_rbxm_parse_chunk_header(bad_chunk, sizeof(bad_chunk), &ch, err, sizeof(err)), -1);
	CHECK_EQ(hw_studio_rbxm_parse_chunk_header(end_chunk, 8, &ch, err, sizeof(err)), -1);

	// Interleaved zigzag Int32: [0, -1, 1, -2] -> zz [0, 1, 2, 3].
	const uint8_t i32_in[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3};
	int32_t i32_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_int32s(i32_in, sizeof(i32_in), i32_out, 4), 0);
	CHECK_EQ(i32_out[0], 0);
	CHECK_EQ(i32_out[1], -1);
	CHECK_EQ(i32_out[2], 1);
	CHECK_EQ(i32_out[3], -2);

	// Interleaved zigzag Int64: [0, -1, 1000000000000LL] -> zz [0, 1, 2000000000000ULL = 0x1D1A94A2000].
	const uint8_t i64_in[24] = {
	    0x00, 0x00, 0x00, // b7
	    0x00, 0x00, 0x00, // b6
	    0x00, 0x00, 0x01, // b5
	    0x00, 0x00, 0xd1, // b4
	    0x00, 0x00, 0xa9, // b3
	    0x00, 0x00, 0x4a, // b2
	    0x00, 0x00, 0x20, // b1
	    0x00, 0x01, 0x00, // b0
	};
	int64_t i64_out[3] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_int64s(i64_in, sizeof(i64_in), i64_out, 3), 0);
	CHECK_EQ(i64_out[0], 0);
	CHECK_EQ(i64_out[1], -1);
	CHECK_EQ(i64_out[2], 1000000000000LL);
	CHECK_EQ(hw_studio_rbxm_decode_int64s(i64_in, 16, i64_out, 3), -1);

	// INST chunk (objectFormat=0: 2 Parts with referents [10, 12] -> deltas +10 (zz=20), +2 (zz=4)).
	const uint8_t inst_part[] = {
	    3, 0, 0, 0,             // classId = 3
	    4, 0, 0, 0,             // nameLen = 4
	    'P', 'a', 'r', 't',     // className = "Part"
	    0,                      // objectFormat = 0 (regular)
	    2, 0, 0, 0,             // instanceCount = 2
	    0, 0, 0, 0, 0, 0, 20, 4 // interleaved BE zigzag-delta referents -> [10, 12]
	};
	hw_studio_rbxm_inst_chunk inst;
	int32_t inst_refs[4] = {0};
	CHECK_EQ(hw_studio_rbxm_parse_inst(inst_part, sizeof(inst_part), &inst, inst_refs, 4, NULL, 0, err, sizeof(err)),
	         0);
	CHECK_EQ(inst.class_id, 3u);
	CHECK_STR(inst.class_name, "Part");
	CHECK_EQ(inst.object_format, 0u);
	CHECK_EQ(inst.instance_count, 2u);
	CHECK_EQ(inst_refs[0], 10);
	CHECK_EQ(inst_refs[1], 12);

	// INST chunk (objectFormat=1: service Workspace with referent [1] -> zz=2, marker=1).
	const uint8_t inst_svc[] = {
	    0, 0, 0, 0,                                       // classId = 0
	    9, 0, 0, 0,                                       // nameLen = 9
	    'W', 'o', 'r', 'k', 's', 'p', 'a', 'c', 'e',      // className
	    1,                                                // objectFormat = 1 (service)
	    1, 0, 0, 0,                                       // instanceCount = 1
	    0, 0, 0, 2,                                       // referent [1]
	    1,                                                // service marker = 1
	};
	uint8_t svc_markers[2] = {0};
	CHECK_EQ(
	    hw_studio_rbxm_parse_inst(inst_svc, sizeof(inst_svc), &inst, inst_refs, 4, svc_markers, 2, err, sizeof(err)),
	    0);
	CHECK_STR(inst.class_name, "Workspace");
	CHECK_EQ(inst.object_format, 1u);
	CHECK_EQ(inst_refs[0], 1);
	CHECK_EQ(svc_markers[0], 1u);

	// Invalid objectFormat=2 and truncated service markers must be rejected.
	uint8_t inst_bad_fmt[sizeof(inst_part)];
	memcpy(inst_bad_fmt, inst_part, sizeof(inst_part));
	inst_bad_fmt[12] = 2;
	CHECK_EQ(
	    hw_studio_rbxm_parse_inst(inst_bad_fmt, sizeof(inst_bad_fmt), &inst, inst_refs, 4, NULL, 0, err, sizeof(err)),
	    -1);
	CHECK_EQ(hw_studio_rbxm_parse_inst(inst_svc, sizeof(inst_svc) - 1, &inst, inst_refs, 4, svc_markers, 2, err,
	                                   sizeof(err)),
	         -1);

	// PRNT chunk: 3 links: child [1, 10, 12] -> parent [-1, 1, 1].
	// child deltas: +1 (zz=2), +9 (zz=18), +2 (zz=4)
	// parent deltas: -1 (zz=1), +2 (zz=4), 0 (zz=0)
	const uint8_t prnt_ok[] = {
	    0,                                     // format = 0
	    3, 0, 0, 0,                            // linkCount = 3
	    0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 18, 4,   // child refs -> [1, 10, 12]
	    0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 4, 0,    // parent refs -> [-1, 1, 1]
	};
	hw_studio_rbxm_prnt_chunk prnt;
	int32_t childs[4] = {0}, parents[4] = {0};
	CHECK_EQ(hw_studio_rbxm_parse_prnt(prnt_ok, sizeof(prnt_ok), &prnt, childs, parents, 4, err, sizeof(err)), 0);
	CHECK_EQ(prnt.format, 0u);
	CHECK_EQ(prnt.link_count, 3u);
	CHECK_EQ(childs[0], 1);
	CHECK_EQ(childs[1], 10);
	CHECK_EQ(childs[2], 12);
	CHECK_EQ(parents[0], -1);
	CHECK_EQ(parents[1], 1);
	CHECK_EQ(parents[2], 1);

	// Non-zero PRNT format and truncated PRNT must be rejected.
	uint8_t prnt_bad[sizeof(prnt_ok)];
	memcpy(prnt_bad, prnt_ok, sizeof(prnt_ok));
	prnt_bad[0] = 1;
	CHECK_EQ(hw_studio_rbxm_parse_prnt(prnt_bad, sizeof(prnt_bad), &prnt, childs, parents, 4, err, sizeof(err)), -1);
	CHECK_EQ(hw_studio_rbxm_parse_prnt(prnt_ok, sizeof(prnt_ok) - 4, &prnt, childs, parents, 4, err, sizeof(err)), -1);

	// META chunk: 1 entry ("ExplicitAutoJoints" -> "true").
	const uint8_t meta_ok[] = {
	    1, 0, 0, 0,                                                             // entryCount = 1
	    18, 0, 0, 0,                                                            // keyLen = 18
	    'E', 'x', 'p', 'l', 'i', 'c', 'i', 't', 'A', 'u', 't', 'o', 'J', 'o', 'i', 'n', 't', 's',
	    4, 0, 0, 0,                                                             // valLen = 4
	    't', 'r', 'u', 'e',
	};
	char meta_val[64] = "";
	int meta_found = 0;
	uint32_t meta_cnt = 0;
	CHECK_EQ(hw_studio_rbxm_meta_find(meta_ok, sizeof(meta_ok), "ExplicitAutoJoints", meta_val, sizeof(meta_val),
	                                  &meta_found, &meta_cnt, err, sizeof(err)),
	         0);
	CHECK_EQ(meta_cnt, 1u);
	CHECK_EQ(meta_found, 1);
	CHECK_STR(meta_val, "true");
	CHECK_EQ(hw_studio_rbxm_meta_find(meta_ok, sizeof(meta_ok), "MissingKey", meta_val, sizeof(meta_val), &meta_found,
	                                  &meta_cnt, err, sizeof(err)),
	         0);
	CHECK_EQ(meta_found, 0);
	CHECK_EQ(hw_studio_rbxm_meta_find(meta_ok, sizeof(meta_ok) - 2, "ExplicitAutoJoints", meta_val, sizeof(meta_val),
	                                  &meta_found, &meta_cnt, err, sizeof(err)),
	         -1);

	// SSTR chunk: version 0, 1 entry with 16-byte MD5 + "abc".
	const uint8_t sstr_ok[] = {
	    0, 0, 0, 0,                                                       // version = 0
	    1, 0, 0, 0,                                                       // count = 1
	    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,            // MD5
	    3, 0, 0, 0,                                                       // len = 3
	    'a', 'b', 'c',
	};
	uint32_t sstr_cnt = 0;
	uint8_t md5[16] = {0};
	const uint8_t *sdata = NULL;
	size_t slen = 0;
	CHECK_EQ(hw_studio_rbxm_sstr_inspect(sstr_ok, sizeof(sstr_ok), 0, &sstr_cnt, md5, &sdata, &slen, err, sizeof(err)),
	         0);
	CHECK_EQ(sstr_cnt, 1u);
	CHECK_EQ(md5[0], 1u);
	CHECK_EQ(md5[15], 16u);
	CHECK_EQ(slen, 3u);
	CHECK(memcmp(sdata, "abc", 3) == 0, "SSTR payload matches");
	CHECK_EQ(hw_studio_rbxm_sstr_inspect(sstr_ok, sizeof(sstr_ok) - 1, 0, &sstr_cnt, md5, &sdata, &slen, err,
	                                     sizeof(err)),
	         -1);

	// PROP header: classId=3, propName="Anchored", typeId=0x02 (Bool), 2 bools trailing.
	const uint8_t prop_ok[] = {
	    3, 0, 0, 0,                                   // classId = 3
	    8, 0, 0, 0,                                   // nameLen = 8
	    'A', 'n', 'c', 'h', 'o', 'r', 'e', 'd',       // propName
	    0x02,                                         // typeId = Bool
	    1, 0,                                         // 2 bool values
	};
	hw_studio_rbxm_prop_header ph;
	CHECK_EQ(hw_studio_rbxm_parse_prop_header(prop_ok, sizeof(prop_ok), &ph, err, sizeof(err)), 0);
	CHECK_EQ(ph.class_id, 3u);
	CHECK_STR(ph.prop_name, "Anchored");
	CHECK_EQ(ph.type_id, 0x02u);
	CHECK_EQ(ph.data_offset, 17u);
	CHECK_EQ(hw_studio_rbxm_parse_prop_header(prop_ok, 16, &ph, err, sizeof(err)), -1);
}

static void append_u32_le(hw_buf *b, uint32_t v) {
	uint8_t le[4] = {(uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff), (uint8_t)((v >> 16) & 0xff),
	                 (uint8_t)((v >> 24) & 0xff)};
	CHECK_EQ(hw_buf_append(b, le, 4), 0);
}

static void append_chunk(hw_buf *b, const char tag[4], const uint8_t *payload, size_t len) {
	CHECK_EQ(hw_buf_append(b, tag, 4), 0);
	append_u32_le(b, 0u); // uncompressed
	append_u32_le(b, (uint32_t)len);
	append_u32_le(b, 0u); // reserved
	if (len > 0) CHECK_EQ(hw_buf_append(b, payload, len), 0);
}

static void test_rbxm_prop_decoders_and_stream_walk(void) {
	// Vector3: 2 vectors: (1.0, 0.0, -1.0) and (0.0, 3.5, 1.0).
	// rotl1: 0.0->0x00000000, 1.0->0x7f000000, -1.0->0x7f000001, 3.5->0x80c00000.
	const uint8_t vec3_in[24] = {
	    0x7f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // X: [1.0, 0.0]
	    0x00, 0x80, 0x00, 0xc0, 0x00, 0x00, 0x00, 0x00, // Y: [0.0, 3.5]
	    0x7f, 0x7f, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, // Z: [-1.0, 1.0]
	};
	float vout[6] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_vector3s(vec3_in, sizeof(vec3_in), vout, 2), 0);
	CHECK(vout[0] == 1.0f && vout[1] == 0.0f && vout[2] == -1.0f, "vec3[0]");
	CHECK(vout[3] == 0.0f && vout[4] == 3.5f && vout[5] == 1.0f, "vec3[1]");
	CHECK_EQ(hw_studio_rbxm_decode_vector3s(vec3_in, 20, vout, 2), -1);

	// Color3uint8: 2 colors: (255, 128, 0) and (10, 20, 30).
	const uint8_t col_in[6] = {255, 10, 128, 20, 0, 30};
	uint8_t cout[6] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_color3uint8(col_in, sizeof(col_in), cout, 2), 0);
	CHECK_EQ(cout[0], 255u);
	CHECK_EQ(cout[1], 128u);
	CHECK_EQ(cout[2], 0u);
	CHECK_EQ(cout[3], 10u);
	CHECK_EQ(cout[4], 20u);
	CHECK_EQ(cout[5], 30u);

	// String array: ["Baseplate", "Part"].
	const uint8_t strs_in[] = {
	    9, 0, 0, 0, 'B', 'a', 's', 'e', 'p', 'l', 'a', 't', 'e',
	    4, 0, 0, 0, 'P', 'a', 'r', 't',
	};
	const uint8_t *sp = NULL;
	size_t sl = 0;
	CHECK_EQ(hw_studio_rbxm_decode_string_at(strs_in, sizeof(strs_in), 2, 0, &sp, &sl), 0);
	CHECK_EQ(sl, 9u);
	CHECK(memcmp(sp, "Baseplate", 9) == 0, "str[0]");
	CHECK_EQ(hw_studio_rbxm_decode_string_at(strs_in, sizeof(strs_in), 2, 1, &sp, &sl), 0);
	CHECK_EQ(sl, 4u);
	CHECK(memcmp(sp, "Part", 4) == 0, "str[1]");
	CHECK_EQ(hw_studio_rbxm_decode_string_at(strs_in, sizeof(strs_in), 2, 2, &sp, &sl), -1);

	// End-to-end synthetic uncompressed .rbxm stream walk: header + META + INST + PROP(Name) + PRNT + END\0.
	hw_buf stream;
	hw_buf_init(&stream);
	const uint8_t hdr[32] = {
	    '<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n',
	    0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	};
	CHECK_EQ(hw_buf_append(&stream, hdr, sizeof(hdr)), 0);
	const uint8_t meta_p[] = {1, 0, 0, 0, 3, 0, 0, 0, 'V', 'e', 'r', 1, 0, 0, 0, '1'};
	append_chunk(&stream, "META", meta_p, sizeof(meta_p));
	const uint8_t inst_p[] = {0, 0, 0, 0, 4, 0, 0, 0, 'P', 'a', 'r', 't', 0, 1, 0, 0, 0, 0, 0, 0, 2};
	append_chunk(&stream, "INST", inst_p, sizeof(inst_p));
	const uint8_t prop_p[] = {0, 0, 0, 0, 4, 0, 0, 0, 'N', 'a', 'm', 'e', 0x01, 4, 0, 0, 0, 'H', 'e', 'r', 'o'};
	append_chunk(&stream, "PROP", prop_p, sizeof(prop_p));
	const uint8_t prnt_p[] = {0, 1, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1};
	append_chunk(&stream, "PRNT", prnt_p, sizeof(prnt_p));
	const uint8_t end_p[] = "</roblox>";
	append_chunk(&stream, "END\0", end_p, 9);

	const uint8_t *raw = hw_buf_head(&stream);
	size_t rlen = hw_buf_avail(&stream);
	char err[256] = "";
	CHECK_EQ(hw_studio_rbxm_classify_format(raw, rlen), 1);
	hw_studio_rbxm_header parsed_hdr;
	CHECK_EQ(hw_studio_rbxm_parse_header(raw, rlen, &parsed_hdr, err, sizeof(err)), 0);
	CHECK_EQ(parsed_hdr.class_count, 1u);
	CHECK_EQ(parsed_hdr.instance_count, 1u);

	size_t off = 32;
	size_t chunks_seen = 0;
	int saw_end = 0;
	while (off + 16 <= rlen) {
		hw_studio_rbxm_chunk_header ch;
		CHECK_EQ(hw_studio_rbxm_parse_chunk_header(raw + off, rlen - off, &ch, err, sizeof(err)), 0);
		off += 16;
		CHECK(ch.payload_len <= rlen - off, "chunk payload in bounds");
		const uint8_t *cp = raw + off;
		chunks_seen++;
		if (strcmp(ch.tag, "META") == 0) {
			char mv[16] = "";
			int mf = 0;
			CHECK_EQ(hw_studio_rbxm_meta_find(cp, ch.payload_len, "Ver", mv, sizeof(mv), &mf, NULL, err, sizeof(err)),
			         0);
			CHECK_EQ(mf, 1);
			CHECK_STR(mv, "1");
		} else if (strcmp(ch.tag, "INST") == 0) {
			hw_studio_rbxm_inst_chunk ic;
			int32_t ref = 0;
			CHECK_EQ(hw_studio_rbxm_parse_inst(cp, ch.payload_len, &ic, &ref, 1, NULL, 0, err, sizeof(err)), 0);
			CHECK_STR(ic.class_name, "Part");
			CHECK_EQ(ref, 1);
		} else if (strcmp(ch.tag, "PROP") == 0) {
			hw_studio_rbxm_prop_header ph;
			CHECK_EQ(hw_studio_rbxm_parse_prop_header(cp, ch.payload_len, &ph, err, sizeof(err)), 0);
			CHECK_STR(ph.prop_name, "Name");
			CHECK_EQ(hw_studio_rbxm_decode_string_at(cp + ph.data_offset, ch.payload_len - ph.data_offset, 1, 0, &sp,
			                                         &sl),
			         0);
			CHECK_EQ(sl, 4u);
			CHECK(memcmp(sp, "Hero", 4) == 0, "PROP Name == Hero");
		} else if (strcmp(ch.tag, "PRNT") == 0) {
			hw_studio_rbxm_prnt_chunk pc;
			int32_t cid = 0, pid = 0;
			CHECK_EQ(hw_studio_rbxm_parse_prnt(cp, ch.payload_len, &pc, &cid, &pid, 1, err, sizeof(err)), 0);
			CHECK_EQ(cid, 1);
			CHECK_EQ(pid, -1);
		} else if (strcmp(ch.tag, "END") == 0) {
			saw_end = 1;
			off += ch.payload_len;
			break;
		}
		off += ch.payload_len;
	}
	CHECK_EQ(saw_end, 1);
	CHECK_EQ(chunks_seen, 5u);
	CHECK_EQ(off, rlen);
	hw_buf_free(&stream);

	// UDim (0x06): 1 entry (scale=1.0, offset=-10 -> zz=19).
	const uint8_t udim_in[8] = {0x7f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 19};
	hw_studio_rbxm_udim udim_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_udims(udim_in, sizeof(udim_in), udim_out, 1), 0);
	CHECK(udim_out[0].scale == 1.0f, "udim scale");
	CHECK_EQ(udim_out[0].offset, -10);

	// UDim2 (0x07): 1 entry (x=(1.0, 20), y=(0.0, -5 -> zz=9)).
	const uint8_t udim2_in[16] = {
	    0x7f, 0x00, 0x00, 0x00, // scaleX = 1.0
	    0x00, 0x00, 0x00, 0x00, // scaleY = 0.0
	    0x00, 0x00, 0x00, 40,   // offsetX = 20 (zz=40)
	    0x00, 0x00, 0x00, 9,    // offsetY = -5 (zz=9)
	};
	hw_studio_rbxm_udim2 udim2_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_udim2s(udim2_in, sizeof(udim2_in), udim2_out, 1), 0);
	CHECK(udim2_out[0].x_scale == 1.0f && udim2_out[0].y_scale == 0.0f, "udim2 scales");
	CHECK_EQ(udim2_out[0].x_offset, 20);
	CHECK_EQ(udim2_out[0].y_offset, -5);

	// NumberRange (0x17): 1 entry (1.0f, 3.5f) in LE IEEE-754.
	const uint8_t nr_in[8] = {0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x60, 0x40};
	hw_studio_rbxm_number_range nr_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_number_ranges(nr_in, sizeof(nr_in), nr_out, 1), 0);
	CHECK(nr_out[0].min_val == 1.0f && nr_out[0].max_val == 3.5f, "number range");

	// PhysicalProperties (0x19): [default (0), custom (1, 1.0, 0.5, 0.5, 1.0, 1.0)].
	const uint8_t pp_in[22] = {
	    0,                      // instance 0: default
	    1,                      // instance 1: custom
	    0x00, 0x00, 0x80, 0x3f, // density = 1.0
	    0x00, 0x00, 0x00, 0x3f, // friction = 0.5
	    0x00, 0x00, 0x00, 0x3f, // elasticity = 0.5
	    0x00, 0x00, 0x80, 0x3f, // friction_weight = 1.0
	    0x00, 0x00, 0x80, 0x3f, // elasticity_weight = 1.0
	};
	hw_studio_rbxm_phys_props pp_out[2];
	CHECK_EQ(hw_studio_rbxm_decode_phys_props(pp_in, sizeof(pp_in), pp_out, 2), 0);
	CHECK_EQ(pp_out[0].custom, 0u);
	CHECK_EQ(pp_out[1].custom, 1u);
	CHECK(pp_out[1].density == 1.0f && pp_out[1].friction == 0.5f && pp_out[1].elasticity == 0.5f, "phys props");
	CHECK_EQ(hw_studio_rbxm_decode_phys_props(pp_in, 10, pp_out, 2), -1);

	// Interleaved u32 (BrickColor / Enum / SharedString): [194, 1004].
	const uint8_t u32_in[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xc2, 0xec};
	uint32_t u32_out[2] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_u32s(u32_in, sizeof(u32_in), u32_out, 2), 0);
	CHECK_EQ(u32_out[0], 194u);
	CHECK_EQ(u32_out[1], 1004u);

	// CFrame orientation ID: 0x02 = identity (+X, +Y, +Z); 0x00, 0x01 (+X,+X), 0x25 invalid.
	float rot[9] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_cframe_orient(0x02, rot), 0);
	CHECK(rot[0] == 1.0f && rot[4] == 1.0f && rot[8] == 1.0f && rot[1] == 0.0f, "cframe identity");
	CHECK_EQ(hw_studio_rbxm_decode_cframe_orient(0x00, rot), -1);
	CHECK_EQ(hw_studio_rbxm_decode_cframe_orient(0x01, rot), -1);
	CHECK_EQ(hw_studio_rbxm_decode_cframe_orient(37, rot), -1);

	// Exhaustive 1..36 CFrame orientation ID check: exactly 24 valid right-handed orthonormal matrices, 12 collinear.
	size_t valid_orients = 0;
	for (uint8_t oid = 1; oid <= 36; oid++) {
		float m[9] = {0};
		int rc = hw_studio_rbxm_decode_cframe_orient(oid, m);
		if (rc == 0) {
			valid_orients++;
			// Verify det(M) == +1 (right-handed rotation).
			float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
			            m[2] * (m[3] * m[7] - m[4] * m[6]);
			CHECK(det == 1.0f, "cframe orient det == +1");
		}
	}
	CHECK_EQ(valid_orients, 24u);

	// CFrame (0x10): 1 axis-aligned (0x02) at (1.0, 0.0, -1.0).
	const uint8_t cf_in[13] = {
	    0x02,                   // identity orient
	    0x7f, 0x00, 0x00, 0x00, // X = 1.0
	    0x00, 0x00, 0x00, 0x00, // Y = 0.0
	    0x7f, 0x00, 0x00, 0x01, // Z = -1.0
	};
	hw_studio_rbxm_cframe cf_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_cframes(cf_in, sizeof(cf_in), cf_out, 1), 0);
	CHECK(cf_out[0].rot[0] == 1.0f && cf_out[0].rot[4] == 1.0f && cf_out[0].rot[8] == 1.0f, "cf rot");
	CHECK(cf_out[0].pos[0] == 1.0f && cf_out[0].pos[1] == 0.0f && cf_out[0].pos[2] == -1.0f, "cf pos");
	CHECK_EQ(hw_studio_rbxm_decode_cframes(cf_in, 8, cf_out, 1), -1);

	// OptionalCFrame (0x1e): 1 present identity CFrame at (1.0, 0.0, -1.0).
	const uint8_t ocf_in[16] = {
	    0x10,                   // inner type = CFrame
	    0x02,                   // identity orient
	    0x7f, 0x00, 0x00, 0x00, // X = 1.0
	    0x00, 0x00, 0x00, 0x00, // Y = 0.0
	    0x7f, 0x00, 0x00, 0x01, // Z = -1.0
	    0x02,                   // presence type = Bool
	    1,                      // present = true
	};
	hw_studio_rbxm_opt_cframe ocf_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_opt_cframes(ocf_in, sizeof(ocf_in), ocf_out, 1), 0);
	CHECK_EQ(ocf_out[0].present, 1u);
	CHECK(ocf_out[0].value.pos[0] == 1.0f && ocf_out[0].value.pos[2] == -1.0f, "opt cf pos");
	CHECK_EQ(hw_studio_rbxm_decode_opt_cframes(ocf_in, 15, ocf_out, 1), -1);

	// Vector2 (0x0d): (1.0, -1.0).
	const uint8_t vec2_in[8] = {0x7f, 0x00, 0x00, 0x00, 0x7f, 0x00, 0x00, 0x01};
	float v2[2] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_vector2s(vec2_in, sizeof(vec2_in), v2, 1), 0);
	CHECK(v2[0] == 1.0f && v2[1] == -1.0f, "vec2");

	// Color3 (0x0c): reuse vec3_in (2 triples).
	float c3[6] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_color3s(vec3_in, sizeof(vec3_in), c3, 2), 0);
	CHECK(c3[0] == 1.0f && c3[4] == 3.5f, "color3");

	// SecurityCapabilities (0x21): 2 u64 bitmasks [0x01, 0x0102030405060708ULL].
	const uint8_t u64_in[16] = {
	    0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
	    0x00, 0x05, 0x00, 0x06, 0x00, 0x07, 0x01, 0x08,
	};
	uint64_t caps[2] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_u64s(u64_in, sizeof(u64_in), caps, 2), 0);
	CHECK_EQ(caps[0], 1ULL);
	CHECK_EQ(caps[1], 0x0102030405060708ULL);

	// Float64 (0x05): [1.0, -2.5] in LE IEEE-754.
	const uint8_t f64_in[16] = {
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f, // 1.0
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xc0, // -2.5
	};
	double f64_out[2] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_float64s(f64_in, sizeof(f64_in), f64_out, 2), 0);
	CHECK(f64_out[0] == 1.0 && f64_out[1] == -2.5, "float64");

	// Rect (0x18): 1 rect (0.0, 1.0, 3.5, -1.0).
	const uint8_t rect_in[16] = {
	    0x00, 0x00, 0x00, 0x00, // minX = 0.0
	    0x7f, 0x00, 0x00, 0x00, // minY = 1.0
	    0x80, 0xc0, 0x00, 0x00, // maxX = 3.5
	    0x7f, 0x00, 0x00, 0x01, // maxY = -1.0
	};
	hw_studio_rbxm_rect r_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_rects(rect_in, sizeof(rect_in), r_out, 1), 0);
	CHECK(r_out[0].min_x == 0.0f && r_out[0].min_y == 1.0f && r_out[0].max_x == 3.5f && r_out[0].max_y == -1.0f,
	      "rect");

	// UniqueId (0x1f): 2 interleaved 16-byte IDs.
	uint8_t uid_in[32];
	for (size_t b = 0; b < 16; b++) {
		uid_in[b * 2 + 0] = (uint8_t)(b + 1);
		uid_in[b * 2 + 1] = (uint8_t)(0xa0 + b);
	}
	uint8_t uid_out[2][16];
	CHECK_EQ(hw_studio_rbxm_decode_unique_ids(uid_in, sizeof(uid_in), uid_out, 2), 0);
	CHECK_EQ(uid_out[0][0], 1u);
	CHECK_EQ(uid_out[0][15], 16u);
	CHECK_EQ(uid_out[1][0], 0xa0u);
	CHECK_EQ(uid_out[1][15], 0xafu);

	// Font (0x20): 1 Font ("rbxasset://fonts/SourceSansPro.json", weight=400, style=0, cached="Regular").
	const uint8_t font_in[] = {
	    10, 0, 0, 0, 'S', 'o', 'u', 'r', 'c', 'e', 'S', 'a', 'n', 's',
	    0x90, 0x01, // weight = 400 (0x0190)
	    0,          // style = Normal
	    7, 0, 0, 0, 'R', 'e', 'g', 'u', 'l', 'a', 'r',
	};
	hw_studio_rbxm_font f_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_fonts(font_in, sizeof(font_in), f_out, 1), 0);
	CHECK_STR(f_out[0].family, "SourceSans");
	CHECK_EQ(f_out[0].weight, 400u);
	CHECK_EQ(f_out[0].style, 0u);
	CHECK_STR(f_out[0].cached_face_id, "Regular");
	CHECK_EQ(hw_studio_rbxm_decode_fonts(font_in, 15, f_out, 1), -1);

	// Ray (0x08): origin=(1.0, 0.0, 0.0), dir=(0.0, 1.0, 0.0).
	const uint8_t ray_in[24] = {
	    0x00, 0x00, 0x80, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x80, 0x3f, 0, 0, 0, 0,
	};
	hw_studio_rbxm_ray ray_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_rays(ray_in, sizeof(ray_in), ray_out, 1), 0);
	CHECK(ray_out[0].origin[0] == 1.0f && ray_out[0].direction[1] == 1.0f, "ray");

	// Vector3int16 (0x14): (-1, 256, 3).
	const uint8_t v3i16_in[6] = {0xff, 0xff, 0x00, 0x01, 0x03, 0x00};
	hw_studio_rbxm_vec3i16 v3i16_out[1];
	CHECK_EQ(hw_studio_rbxm_decode_vec3i16s(v3i16_in, sizeof(v3i16_in), v3i16_out, 1), 0);
	CHECK_EQ(v3i16_out[0].x, -1);
	CHECK_EQ(v3i16_out[0].y, 256);
	CHECK_EQ(v3i16_out[0].z, 3);

	// Content (0x22): 3 entries: [None(0), Uri(1 -> "rbx://1"), Object(2 -> ref 5)].
	const uint8_t content_in[] = {
	    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, // sourceTypes [0, 1, 2]
	    1, 0, 0, 0,                         // uriCount = 1
	    7, 0, 0, 0, 'r', 'b', 'x', ':', '/', '/', '1',
	    1, 0, 0, 0,                         // objCount = 1
	    0, 0, 0, 10,                        // ref = +5 (zz=10)
	};
	hw_studio_rbxm_content c_out[3];
	CHECK_EQ(hw_studio_rbxm_decode_contents(content_in, sizeof(content_in), c_out, 3), 0);
	CHECK_EQ(c_out[0].source_type, 0u);
	CHECK_EQ(c_out[1].source_type, 1u);
	CHECK_STR(c_out[1].uri, "rbx://1");
	CHECK_EQ(c_out[2].source_type, 2u);
	CHECK_EQ(c_out[2].object_ref, 5);

	// NumberSequence (0x15): 2 keypoints (t=0,v=1,e=0) and (t=1,v=0.5,e=0).
	const uint8_t nseq_in[28] = {
	    2, 0, 0, 0,             // kpCount = 2
	    0, 0, 0, 0,             // t=0.0
	    0x00, 0x00, 0x80, 0x3f, // v=1.0
	    0, 0, 0, 0,             // env=0.0
	    0x00, 0x00, 0x80, 0x3f, // t=1.0
	    0x00, 0x00, 0x00, 0x3f, // v=0.5
	    0, 0, 0, 0,             // env=0.0
	};
	hw_studio_rbxm_num_seq_kp nkp[2];
	size_t nkp_cnt = 0, nkp_used = 0;
	CHECK_EQ(hw_studio_rbxm_decode_number_seq(nseq_in, sizeof(nseq_in), nkp, 2, &nkp_cnt, &nkp_used), 0);
	CHECK_EQ(nkp_cnt, 2u);
	CHECK_EQ(nkp_used, 28u);
	CHECK(nkp[0].value == 1.0f && nkp[1].time == 1.0f && nkp[1].value == 0.5f, "numseq");
	CHECK_EQ(hw_studio_rbxm_decode_number_seq(nseq_in, 20, nkp, 2, &nkp_cnt, &nkp_used), -1);

	// ColorSequence (0x16): 1 keypoint (t=0, r=1, g=0.5, b=0, env=0).
	const uint8_t cseq_in[24] = {
	    1, 0, 0, 0,             // kpCount = 1
	    0, 0, 0, 0,             // t=0.0
	    0x00, 0x00, 0x80, 0x3f, // r=1.0
	    0x00, 0x00, 0x00, 0x3f, // g=0.5
	    0, 0, 0, 0,             // b=0.0
	    0, 0, 0, 0,             // env=0.0
	};
	hw_studio_rbxm_col_seq_kp ckp[1];
	size_t ckp_cnt = 0, ckp_used = 0;
	CHECK_EQ(hw_studio_rbxm_decode_color_seq(cseq_in, sizeof(cseq_in), ckp, 1, &ckp_cnt, &ckp_used), 0);
	CHECK_EQ(ckp_cnt, 1u);
	CHECK_EQ(ckp_used, 24u);
	CHECK(ckp[0].r == 1.0f && ckp[0].g == 0.5f && ckp[0].b == 0.0f, "colseq");

	// Faces (0x09, mask 0x3F) & Axes (0x0a, mask 0x07).
	const uint8_t faces_ok[2] = {0x3f, 0x05};
	const uint8_t axes_bad[1] = {0x08};
	uint8_t bm_out[2] = {0};
	CHECK_EQ(hw_studio_rbxm_decode_bitmasks(faces_ok, 2, 0x3f, bm_out, 2), 0);
	CHECK_EQ(bm_out[0], 0x3fu);
	CHECK_EQ(hw_studio_rbxm_decode_bitmasks(axes_bad, 1, 0x07, bm_out, 1), -1);

	// Round-trip encode -> decode for referents (including INT32_MIN/INT32_MAX/-1/0/1).
	const int32_t rt_refs[6] = {-1, 0, 1, INT32_MAX, INT32_MIN, -42};
	uint8_t rt_ref_buf[24];
	int32_t rt_ref_out[6] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_referents(rt_refs, 6, rt_ref_buf, sizeof(rt_ref_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_referents(rt_ref_buf, sizeof(rt_ref_buf), rt_ref_out, 6), 0);
	for (size_t i = 0; i < 6; i++) {
		CHECK_EQ(rt_ref_out[i], rt_refs[i]);
	}
	CHECK_EQ(hw_studio_rbxm_encode_referents(rt_refs, 6, rt_ref_buf, 20), -1);

	// Round-trip encode -> decode for rotated floats (0, -0, 1, -1, pi, large/small).
	const float rt_flts[6] = {0.0f, -0.0f, 1.0f, -1.0f, 3.1415925f, -123456.75f};
	uint8_t rt_flt_buf[24];
	float rt_flt_out[6] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_floats(rt_flts, 6, rt_flt_buf, sizeof(rt_flt_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_floats(rt_flt_buf, sizeof(rt_flt_buf), rt_flt_out, 6), 0);
	for (size_t i = 0; i < 6; i++) {
		CHECK(memcmp(&rt_flt_out[i], &rt_flts[i], sizeof(float)) == 0, "float bit-exact roundtrip");
	}
	CHECK_EQ(hw_studio_rbxm_encode_floats(rt_flts, 6, rt_flt_buf, 20), -1);

	// Round-trip encode -> decode for int32s, int64s, u32s, u64s.
	const int32_t rt_i32[4] = {0, -1, INT32_MAX, INT32_MIN};
	uint8_t rt_i32_buf[16];
	int32_t rt_i32_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_int32s(rt_i32, 4, rt_i32_buf, sizeof(rt_i32_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_int32s(rt_i32_buf, sizeof(rt_i32_buf), rt_i32_out, 4), 0);
	for (size_t i = 0; i < 4; i++) CHECK_EQ(rt_i32_out[i], rt_i32[i]);

	const int64_t rt_i64[4] = {0, -1, INT64_MAX, INT64_MIN};
	uint8_t rt_i64_buf[32];
	int64_t rt_i64_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_int64s(rt_i64, 4, rt_i64_buf, sizeof(rt_i64_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_int64s(rt_i64_buf, sizeof(rt_i64_buf), rt_i64_out, 4), 0);
	for (size_t i = 0; i < 4; i++) CHECK_EQ(rt_i64_out[i], rt_i64[i]);

	const uint32_t rt_u32[4] = {0u, 194u, 1004u, UINT32_MAX};
	uint8_t rt_u32_buf[16];
	uint32_t rt_u32_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_u32s(rt_u32, 4, rt_u32_buf, sizeof(rt_u32_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_u32s(rt_u32_buf, sizeof(rt_u32_buf), rt_u32_out, 4), 0);
	for (size_t i = 0; i < 4; i++) CHECK_EQ(rt_u32_out[i], rt_u32[i]);

	const uint64_t rt_u64[3] = {0ULL, 0x0102030405060708ULL, UINT64_MAX};
	uint8_t rt_u64_buf[24];
	uint64_t rt_u64_out[3] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_u64s(rt_u64, 3, rt_u64_buf, sizeof(rt_u64_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_u64s(rt_u64_buf, sizeof(rt_u64_buf), rt_u64_out, 3), 0);
	for (size_t i = 0; i < 3; i++) CHECK_EQ(rt_u64_out[i], rt_u64[i]);

	// Round-trip encode -> decode for Vector3, Color3uint8, and CFrame (raw 3x3 + pos).
	const float rt_v3[6] = {1.5f, -2.25f, 0.0f, -10.0f, 42.5f, 3.125f};
	uint8_t rt_v3_buf[24];
	float rt_v3_out[6] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_vector3s(rt_v3, 2, rt_v3_buf, sizeof(rt_v3_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_vector3s(rt_v3_buf, sizeof(rt_v3_buf), rt_v3_out, 2), 0);
	for (size_t i = 0; i < 6; i++) CHECK(rt_v3_out[i] == rt_v3[i], "vec3 roundtrip");

	const uint8_t rt_c8[6] = {12, 34, 56, 200, 150, 100};
	uint8_t rt_c8_buf[6], rt_c8_out[6] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_color3uint8(rt_c8, 2, rt_c8_buf, sizeof(rt_c8_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_color3uint8(rt_c8_buf, sizeof(rt_c8_buf), rt_c8_out, 2), 0);
	CHECK(memcmp(rt_c8_out, rt_c8, 6) == 0, "color3uint8 roundtrip");

	hw_studio_rbxm_cframe rt_cf[2] = {
	    {{1.0f, 2.0f, 3.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}},
	    {{-4.5f, 0.0f, 8.25f}, {0, -1, 0, 1, 0, 0, 0, 0, 1}},
	};
	uint8_t rt_cf_buf[98];
	hw_studio_rbxm_cframe rt_cf_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_cframes(rt_cf, 2, rt_cf_buf, sizeof(rt_cf_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_cframes(rt_cf_buf, sizeof(rt_cf_buf), rt_cf_out, 2), 0);
	CHECK(memcmp(rt_cf_out, rt_cf, sizeof(rt_cf)) == 0, "cframe roundtrip");
	CHECK_EQ(hw_studio_rbxm_encode_cframes(rt_cf, 2, rt_cf_buf, 97), -1);

	// Round-trip encode -> decode for Vector2, UDim, and UDim2.
	const float rt_v2[4] = {12.5f, -3.25f, 0.0f, 100.0f};
	uint8_t rt_v2_buf[16];
	float rt_v2_out[4] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_vector2s(rt_v2, 2, rt_v2_buf, sizeof(rt_v2_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_vector2s(rt_v2_buf, sizeof(rt_v2_buf), rt_v2_out, 2), 0);
	for (size_t i = 0; i < 4; i++) CHECK(rt_v2_out[i] == rt_v2[i], "vec2 roundtrip");

	const hw_studio_rbxm_udim rt_ud[2] = {{0.5f, -12}, {1.0f, 240}};
	uint8_t rt_ud_buf[16];
	hw_studio_rbxm_udim rt_ud_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_udims(rt_ud, 2, rt_ud_buf, sizeof(rt_ud_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_udims(rt_ud_buf, sizeof(rt_ud_buf), rt_ud_out, 2), 0);
	CHECK(memcmp(rt_ud_out, rt_ud, sizeof(rt_ud)) == 0, "udim roundtrip");

	const hw_studio_rbxm_udim2 rt_ud2[2] = {{0.25f, 10, 0.75f, -20}, {1.0f, 0, 0.0f, 48}};
	uint8_t rt_ud2_buf[32];
	hw_studio_rbxm_udim2 rt_ud2_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_udim2s(rt_ud2, 2, rt_ud2_buf, sizeof(rt_ud2_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_udim2s(rt_ud2_buf, sizeof(rt_ud2_buf), rt_ud2_out, 2), 0);
	CHECK(memcmp(rt_ud2_out, rt_ud2, sizeof(rt_ud2)) == 0, "udim2 roundtrip");

	// Round-trip encode -> decode for Float64, Rect, and UniqueId.
	const double rt_f64[3] = {0.0, -3.141592653589793, 1.0e100};
	uint8_t rt_f64_buf[24];
	double rt_f64_out[3] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_float64s(rt_f64, 3, rt_f64_buf, sizeof(rt_f64_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_float64s(rt_f64_buf, sizeof(rt_f64_buf), rt_f64_out, 3), 0);
	CHECK(memcmp(rt_f64_out, rt_f64, sizeof(rt_f64)) == 0, "float64 roundtrip");

	const hw_studio_rbxm_rect rt_rc[2] = {{0.0f, 1.0f, 10.5f, 20.25f}, {-5.0f, -2.5f, 3.0f, 4.0f}};
	uint8_t rt_rc_buf[32];
	hw_studio_rbxm_rect rt_rc_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_rects(rt_rc, 2, rt_rc_buf, sizeof(rt_rc_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_rects(rt_rc_buf, sizeof(rt_rc_buf), rt_rc_out, 2), 0);
	CHECK(memcmp(rt_rc_out, rt_rc, sizeof(rt_rc)) == 0, "rect roundtrip");

	const uint8_t rt_uid[2][16] = {
	    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
	    {0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff},
	};
	uint8_t rt_uid_buf[32];
	uint8_t rt_uid_out[2][16];
	CHECK_EQ(hw_studio_rbxm_encode_unique_ids(rt_uid, 2, rt_uid_buf, sizeof(rt_uid_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_unique_ids(rt_uid_buf, sizeof(rt_uid_buf), rt_uid_out, 2), 0);
	CHECK(memcmp(rt_uid_out, rt_uid, sizeof(rt_uid)) == 0, "unique_id roundtrip");

	// Round-trip encode -> decode for NumberRange, PhysicalProperties, Ray, and Vector3int16.
	const hw_studio_rbxm_number_range rt_nr[2] = {{0.0f, 1.0f}, {-2.5f, 10.25f}};
	uint8_t rt_nr_buf[16];
	hw_studio_rbxm_number_range rt_nr_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_number_ranges(rt_nr, 2, rt_nr_buf, sizeof(rt_nr_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_number_ranges(rt_nr_buf, sizeof(rt_nr_buf), rt_nr_out, 2), 0);
	CHECK(memcmp(rt_nr_out, rt_nr, sizeof(rt_nr)) == 0, "number_range roundtrip");

	const hw_studio_rbxm_phys_props rt_pp[2] = {
	    {0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
	    {1, 1.5f, 0.3f, 0.5f, 1.0f, 2.0f},
	};
	uint8_t rt_pp_buf[32];
	size_t rt_pp_len = 0;
	hw_studio_rbxm_phys_props rt_pp_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_phys_props(rt_pp, 2, rt_pp_buf, sizeof(rt_pp_buf), &rt_pp_len), 0);
	CHECK_EQ(rt_pp_len, 22u);
	CHECK_EQ(hw_studio_rbxm_decode_phys_props(rt_pp_buf, rt_pp_len, rt_pp_out, 2), 0);
	CHECK_EQ(rt_pp_out[0].custom, 0u);
	CHECK_EQ(rt_pp_out[1].custom, 1u);
	CHECK(rt_pp_out[1].density == 1.5f && rt_pp_out[1].friction == 0.3f && rt_pp_out[1].elasticity == 0.5f &&
	          rt_pp_out[1].friction_weight == 1.0f && rt_pp_out[1].elasticity_weight == 2.0f,
	      "phys_props roundtrip");

	const hw_studio_rbxm_ray rt_ray[1] = {{{1.0f, 2.0f, 3.0f}, {0.0f, -1.0f, 0.0f}}};
	uint8_t rt_ray_buf[24];
	hw_studio_rbxm_ray rt_ray_out[1];
	CHECK_EQ(hw_studio_rbxm_encode_rays(rt_ray, 1, rt_ray_buf, sizeof(rt_ray_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_rays(rt_ray_buf, sizeof(rt_ray_buf), rt_ray_out, 1), 0);
	CHECK(memcmp(rt_ray_out, rt_ray, sizeof(rt_ray)) == 0, "ray roundtrip");

	const hw_studio_rbxm_vec3i16 rt_v3i[2] = {{-32768, 0, 32767}, {12, -34, 56}};
	uint8_t rt_v3i_buf[12];
	hw_studio_rbxm_vec3i16 rt_v3i_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_vec3i16s(rt_v3i, 2, rt_v3i_buf, sizeof(rt_v3i_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_vec3i16s(rt_v3i_buf, sizeof(rt_v3i_buf), rt_v3i_out, 2), 0);
	CHECK(memcmp(rt_v3i_out, rt_v3i, sizeof(rt_v3i)) == 0, "vec3i16 roundtrip");

	// Round-trip encode -> decode for 32-byte header, 16-byte chunk header, OptionalCFrame, and Font.
	const hw_studio_rbxm_header rt_hdr = {0u, 102u, 4617u};
	uint8_t rt_hdr_buf[32];
	hw_studio_rbxm_header rt_hdr_out;
	CHECK_EQ(hw_studio_rbxm_encode_header(&rt_hdr, rt_hdr_buf), 0);
	CHECK_EQ(hw_studio_rbxm_parse_header(rt_hdr_buf, sizeof(rt_hdr_buf), &rt_hdr_out, err, sizeof(err)), 0);
	CHECK_EQ(rt_hdr_out.class_count, 102u);
	CHECK_EQ(rt_hdr_out.instance_count, 4617u);

	uint8_t rt_ch_buf[16];
	hw_studio_rbxm_chunk_header rt_ch_out;
	CHECK_EQ(hw_studio_rbxm_encode_chunk_header("PROP", 64u, 256u, 0u, rt_ch_buf), 0);
	CHECK_EQ(hw_studio_rbxm_parse_chunk_header(rt_ch_buf, sizeof(rt_ch_buf), &rt_ch_out, err, sizeof(err)), 0);
	CHECK_STR(rt_ch_out.tag, "PROP");
	CHECK_EQ(rt_ch_out.compressed_len, 64u);
	CHECK_EQ(rt_ch_out.uncompressed_len, 256u);
	CHECK_EQ(hw_studio_rbxm_encode_chunk_header("NOPE", 0u, 0u, 0u, rt_ch_buf), -1);

	const hw_studio_rbxm_opt_cframe rt_ocf[2] = {
	    {1, {{1.0f, 2.0f, 3.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}}},
	    {0, {{0.0f, 0.0f, 0.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}}},
	};
	uint8_t rt_ocf_buf[102];
	hw_studio_rbxm_opt_cframe rt_ocf_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_opt_cframes(rt_ocf, 2, rt_ocf_buf, sizeof(rt_ocf_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_opt_cframes(rt_ocf_buf, sizeof(rt_ocf_buf), rt_ocf_out, 2), 0);
	CHECK_EQ(rt_ocf_out[0].present, 1u);
	CHECK_EQ(rt_ocf_out[1].present, 0u);
	CHECK(memcmp(&rt_ocf_out[0].value, &rt_ocf[0].value, sizeof(hw_studio_rbxm_cframe)) == 0 &&
	          memcmp(&rt_ocf_out[1].value, &rt_ocf[1].value, sizeof(hw_studio_rbxm_cframe)) == 0,
	      "opt_cframe roundtrip");

	hw_studio_rbxm_font rt_fnt[1];
	memset(rt_fnt, 0, sizeof(rt_fnt));
	snprintf(rt_fnt[0].family, sizeof(rt_fnt[0].family), "%s", "SourceSansPro");
	rt_fnt[0].weight = 700u;
	rt_fnt[0].style = 1u;
	snprintf(rt_fnt[0].cached_face_id, sizeof(rt_fnt[0].cached_face_id), "%s", "BoldItalic");
	uint8_t rt_fnt_buf[128];
	size_t rt_fnt_len = 0;
	hw_studio_rbxm_font rt_fnt_out[1];
	CHECK_EQ(hw_studio_rbxm_encode_fonts(rt_fnt, 1, rt_fnt_buf, sizeof(rt_fnt_buf), &rt_fnt_len), 0);
	CHECK_EQ(hw_studio_rbxm_decode_fonts(rt_fnt_buf, rt_fnt_len, rt_fnt_out, 1), 0);
	CHECK_STR(rt_fnt_out[0].family, "SourceSansPro");
	CHECK_EQ(rt_fnt_out[0].weight, 700u);
	CHECK_EQ(rt_fnt_out[0].style, 1u);
	CHECK_STR(rt_fnt_out[0].cached_face_id, "BoldItalic");

	// Round-trip encode -> decode for INST (regular + service) and PRNT.
	hw_studio_rbxm_inst_chunk rt_inst;
	memset(&rt_inst, 0, sizeof(rt_inst));
	rt_inst.class_id = 7u;
	snprintf(rt_inst.class_name, sizeof(rt_inst.class_name), "%s", "Workspace");
	rt_inst.object_format = 1u;
	rt_inst.instance_count = 2u;
	const int32_t rt_irefs[2] = {1, 5};
	const uint8_t rt_imarks[2] = {1, 0};
	uint8_t rt_inst_buf[64];
	size_t rt_inst_len = 0;
	hw_studio_rbxm_inst_chunk rt_inst_out;
	int32_t rt_irefs_out[2] = {0};
	uint8_t rt_imarks_out[2] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_inst(&rt_inst, rt_irefs, rt_imarks, rt_inst_buf, sizeof(rt_inst_buf), &rt_inst_len),
	         0);
	CHECK_EQ(hw_studio_rbxm_parse_inst(rt_inst_buf, rt_inst_len, &rt_inst_out, rt_irefs_out, 2, rt_imarks_out, 2, err,
	                                   sizeof(err)),
	         0);
	CHECK_EQ(rt_inst_out.class_id, 7u);
	CHECK_STR(rt_inst_out.class_name, "Workspace");
	CHECK_EQ(rt_inst_out.object_format, 1u);
	CHECK_EQ(rt_irefs_out[0], 1);
	CHECK_EQ(rt_irefs_out[1], 5);
	CHECK_EQ(rt_imarks_out[0], 1u);
	CHECK_EQ(rt_imarks_out[1], 0u);

	const int32_t rt_c[3] = {1, 5, 9};
	const int32_t rt_p[3] = {-1, 1, 5};
	uint8_t rt_prnt_buf[64];
	size_t rt_prnt_len = 0;
	hw_studio_rbxm_prnt_chunk rt_prnt_out;
	int32_t rt_c_out[3] = {0}, rt_p_out[3] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_prnt(rt_c, rt_p, 3, rt_prnt_buf, sizeof(rt_prnt_buf), &rt_prnt_len), 0);
	CHECK_EQ(hw_studio_rbxm_parse_prnt(rt_prnt_buf, rt_prnt_len, &rt_prnt_out, rt_c_out, rt_p_out, 3, err,
	                                   sizeof(err)),
	         0);
	CHECK_EQ(rt_prnt_out.link_count, 3u);
	for (size_t i = 0; i < 3; i++) {
		CHECK_EQ(rt_c_out[i], rt_c[i]);
		CHECK_EQ(rt_p_out[i], rt_p[i]);
	}

	// Round-trip encode -> decode for PROP header, NumberSequence, and ColorSequence.
	uint8_t rt_ph_buf[64];
	size_t rt_ph_len = 0;
	hw_studio_rbxm_prop_header rt_ph_out;
	CHECK_EQ(hw_studio_rbxm_encode_prop_header(9u, "Transparency", 0x04u, rt_ph_buf, sizeof(rt_ph_buf), &rt_ph_len),
	         0);
	CHECK_EQ(hw_studio_rbxm_parse_prop_header(rt_ph_buf, rt_ph_len, &rt_ph_out, err, sizeof(err)), 0);
	CHECK_EQ(rt_ph_out.class_id, 9u);
	CHECK_STR(rt_ph_out.prop_name, "Transparency");
	CHECK_EQ(rt_ph_out.type_id, 0x04u);
	CHECK_EQ(rt_ph_out.data_offset, rt_ph_len);

	const hw_studio_rbxm_num_seq_kp rt_ns[2] = {{0.0f, 0.25f, 0.0f}, {1.0f, 0.75f, 0.1f}};
	uint8_t rt_ns_buf[64];
	size_t rt_ns_len = 0, rt_ns_cnt = 0, rt_ns_used = 0;
	hw_studio_rbxm_num_seq_kp rt_ns_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_number_seq(rt_ns, 2, rt_ns_buf, sizeof(rt_ns_buf), &rt_ns_len), 0);
	CHECK_EQ(hw_studio_rbxm_decode_number_seq(rt_ns_buf, rt_ns_len, rt_ns_out, 2, &rt_ns_cnt, &rt_ns_used), 0);
	CHECK_EQ(rt_ns_cnt, 2u);
	CHECK_EQ(rt_ns_used, rt_ns_len);
	CHECK(memcmp(rt_ns_out, rt_ns, sizeof(rt_ns)) == 0, "number_seq roundtrip");

	const hw_studio_rbxm_col_seq_kp rt_cs[2] = {{0.0f, 1.0f, 0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.5f, 1.0f, 0.0f}};
	uint8_t rt_cs_buf[64];
	size_t rt_cs_len = 0, rt_cs_cnt = 0, rt_cs_used = 0;
	hw_studio_rbxm_col_seq_kp rt_cs_out[2];
	CHECK_EQ(hw_studio_rbxm_encode_color_seq(rt_cs, 2, rt_cs_buf, sizeof(rt_cs_buf), &rt_cs_len), 0);
	CHECK_EQ(hw_studio_rbxm_decode_color_seq(rt_cs_buf, rt_cs_len, rt_cs_out, 2, &rt_cs_cnt, &rt_cs_used), 0);
	CHECK_EQ(rt_cs_cnt, 2u);
	CHECK_EQ(rt_cs_used, rt_cs_len);
	CHECK(memcmp(rt_cs_out, rt_cs, sizeof(rt_cs)) == 0, "color_seq roundtrip");

	// Round-trip encode -> decode for String array (PROP 0x01) and Content array (PROP 0x22).
	const char *rt_strs[3] = {"Baseplate", "", "SpawnLocation"};
	uint8_t rt_sbuf[64];
	size_t rt_slen = 0;
	CHECK_EQ(hw_studio_rbxm_encode_strings(rt_strs, 3, rt_sbuf, sizeof(rt_sbuf), &rt_slen), 0);
	const uint8_t *s_ptr = NULL;
	size_t s_len = 0;
	CHECK_EQ(hw_studio_rbxm_decode_string_at(rt_sbuf, rt_slen, 3, 0, &s_ptr, &s_len), 0);
	CHECK_EQ(s_len, 9u);
	CHECK(memcmp(s_ptr, "Baseplate", 9) == 0, "encode_strings[0]");
	CHECK_EQ(hw_studio_rbxm_decode_string_at(rt_sbuf, rt_slen, 3, 1, &s_ptr, &s_len), 0);
	CHECK_EQ(s_len, 0u);
	CHECK_EQ(hw_studio_rbxm_decode_string_at(rt_sbuf, rt_slen, 3, 2, &s_ptr, &s_len), 0);
	CHECK_EQ(s_len, 13u);
	CHECK(memcmp(s_ptr, "SpawnLocation", 13) == 0, "encode_strings[2]");

	hw_studio_rbxm_content rt_ct[3];
	memset(rt_ct, 0, sizeof(rt_ct));
	rt_ct[0].source_type = 0u;
	rt_ct[0].object_ref = -1;
	rt_ct[1].source_type = 1u;
	snprintf(rt_ct[1].uri, sizeof(rt_ct[1].uri), "%s", "rbxassetid://1818");
	rt_ct[1].object_ref = -1;
	rt_ct[2].source_type = 2u;
	rt_ct[2].object_ref = 42;
	uint8_t rt_ct_buf[128];
	size_t rt_ct_len = 0;
	hw_studio_rbxm_content rt_ct_out[3];
	CHECK_EQ(hw_studio_rbxm_encode_contents(rt_ct, 3, rt_ct_buf, sizeof(rt_ct_buf), &rt_ct_len), 0);
	CHECK_EQ(hw_studio_rbxm_decode_contents(rt_ct_buf, rt_ct_len, rt_ct_out, 3), 0);
	CHECK_EQ(rt_ct_out[0].source_type, 0u);
	CHECK_EQ(rt_ct_out[1].source_type, 1u);
	CHECK_STR(rt_ct_out[1].uri, "rbxassetid://1818");
	CHECK_EQ(rt_ct_out[2].source_type, 2u);
	CHECK_EQ(rt_ct_out[2].object_ref, 42);

	// Round-trip encode -> decode for Color3 (0x0c) and bitmasks (0x09/0x0a).
	const float rt_c3[6] = {1.0f, 0.5f, 0.0f, 0.25f, 0.75f, 1.0f};
	uint8_t rt_c3_buf[24];
	float rt_c3_out[6] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_color3s(rt_c3, 2, rt_c3_buf, sizeof(rt_c3_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_color3s(rt_c3_buf, sizeof(rt_c3_buf), rt_c3_out, 2), 0);
	for (size_t i = 0; i < 6; i++) CHECK(rt_c3_out[i] == rt_c3[i], "color3 roundtrip");

	const uint8_t rt_bm[2] = {0x3f, 0x05};
	uint8_t rt_bm_buf[2], rt_bm_out[2] = {0};
	CHECK_EQ(hw_studio_rbxm_encode_bitmasks(rt_bm, 2, 0x3f, rt_bm_buf, sizeof(rt_bm_buf)), 0);
	CHECK_EQ(hw_studio_rbxm_decode_bitmasks(rt_bm_buf, sizeof(rt_bm_buf), 0x3f, rt_bm_out, 2), 0);
	CHECK(memcmp(rt_bm_out, rt_bm, 2) == 0, "bitmask roundtrip");
	CHECK_EQ(hw_studio_rbxm_encode_bitmasks(rt_bm, 2, 0x07, rt_bm_buf, sizeof(rt_bm_buf)), -1);

	// Wave 4 AttributesSerialize round-trip (String, Bool, Double, Vector3, Color3, UDim2, NumberRange).
	hw_studio_attr_entry attrs[5];
	memset(attrs, 0, sizeof(attrs));
	snprintf(attrs[0].name, sizeof(attrs[0].name), "%s", "Role");
	attrs[0].type = HW_STUDIO_ATTR_STRING;
	snprintf(attrs[0].str_val, sizeof(attrs[0].str_val), "%s", "Checkpoint");
	snprintf(attrs[1].name, sizeof(attrs[1].name), "%s", "IsSafe");
	attrs[1].type = HW_STUDIO_ATTR_BOOL;
	attrs[1].bool_val = 1u;
	snprintf(attrs[2].name, sizeof(attrs[2].name), "%s", "Order");
	attrs[2].type = HW_STUDIO_ATTR_DOUBLE;
	attrs[2].double_val = 7.5;
	snprintf(attrs[3].name, sizeof(attrs[3].name), "%s", "SpawnOffset");
	attrs[3].type = HW_STUDIO_ATTR_VECTOR3;
	attrs[3].floats[0] = 0.0f;
	attrs[3].floats[1] = 3.5f;
	attrs[3].floats[2] = -1.0f;
	snprintf(attrs[4].name, sizeof(attrs[4].name), "%s", "Range");
	attrs[4].type = HW_STUDIO_ATTR_NUMBER_RANGE;
	attrs[4].floats[0] = 1.0f;
	attrs[4].floats[1] = 10.0f;

	uint8_t attr_buf[512];
	size_t attr_len = 0, attr_cnt = 0;
	hw_studio_attr_entry attrs_out[5];
	CHECK_EQ(hw_studio_encode_attributes(attrs, 5, attr_buf, sizeof(attr_buf), &attr_len, err, sizeof(err)), 0);
	CHECK_EQ(hw_studio_decode_attributes(attr_buf, attr_len, attrs_out, 5, &attr_cnt, err, sizeof(err)), 0);
	CHECK_EQ(attr_cnt, 5u);
	CHECK_STR(attrs_out[0].name, "Role");
	CHECK_STR(attrs_out[0].str_val, "Checkpoint");
	CHECK_EQ(attrs_out[1].bool_val, 1u);
	CHECK(attrs_out[2].double_val == 7.5, "attr double");
	CHECK(attrs_out[3].floats[1] == 3.5f && attrs_out[3].floats[2] == -1.0f, "attr vec3");
	CHECK(attrs_out[4].floats[0] == 1.0f && attrs_out[4].floats[1] == 10.0f, "attr range");
	CHECK_EQ(hw_studio_decode_attributes(attr_buf, attr_len - 1, attrs_out, 5, &attr_cnt, err, sizeof(err)), -1);

	// Wave 4 CollectionService Tags blob round-trip.
	const char *tags_in[3] = {"KillBrick", "Obby", "Checkpoint"};
	uint8_t tags_buf[128];
	size_t tags_len = 0, tags_cnt = 0;
	char tags_out[4][64];
	CHECK_EQ(hw_studio_encode_tags(tags_in, 3, tags_buf, sizeof(tags_buf), &tags_len), 0);
	CHECK_EQ(hw_studio_decode_tags(tags_buf, tags_len, tags_out, 4, &tags_cnt), 0);
	CHECK_EQ(tags_cnt, 3u);
	CHECK_STR(tags_out[0], "KillBrick");
	CHECK_STR(tags_out[1], "Obby");
	CHECK_STR(tags_out[2], "Checkpoint");

	// Empty and multi-NUL Tags edge cases.
	const uint8_t multi_nul_tags[] = {'\0', 'A', '\0', '\0', 'B', '\0'};
	CHECK_EQ(hw_studio_decode_tags(multi_nul_tags, sizeof(multi_nul_tags), tags_out, 4, &tags_cnt), 0);
	CHECK_EQ(tags_cnt, 2u);
	CHECK_STR(tags_out[0], "A");
	CHECK_STR(tags_out[1], "B");
	CHECK_EQ(hw_studio_decode_tags(NULL, 0, tags_out, 4, &tags_cnt), 0);
	CHECK_EQ(tags_cnt, 0u);
	CHECK_EQ(hw_studio_decode_tags(NULL, 4, tags_out, 4, &tags_cnt), -1);

	// Exhaustive AttributesSerialize remaining types (UDim, UDim2, BrickColor, Color3, Vector2, Rect).
	hw_studio_attr_entry attrs2[6];
	memset(attrs2, 0, sizeof(attrs2));
	snprintf(attrs2[0].name, sizeof(attrs2[0].name), "%s", "U");
	attrs2[0].type = HW_STUDIO_ATTR_UDIM;
	attrs2[0].floats[0] = 0.5f;
	attrs2[0].ints[0] = -8;
	snprintf(attrs2[1].name, sizeof(attrs2[1].name), "%s", "U2");
	attrs2[1].type = HW_STUDIO_ATTR_UDIM2;
	attrs2[1].floats[0] = 1.0f;
	attrs2[1].ints[0] = 12;
	attrs2[1].floats[1] = 0.25f;
	attrs2[1].ints[1] = -4;
	snprintf(attrs2[2].name, sizeof(attrs2[2].name), "%s", "BC");
	attrs2[2].type = HW_STUDIO_ATTR_BRICK_COLOR;
	attrs2[2].u32_val = 194u;
	snprintf(attrs2[3].name, sizeof(attrs2[3].name), "%s", "C3");
	attrs2[3].type = HW_STUDIO_ATTR_COLOR3;
	attrs2[3].floats[0] = 1.0f;
	attrs2[3].floats[1] = 0.5f;
	attrs2[3].floats[2] = 0.25f;
	snprintf(attrs2[4].name, sizeof(attrs2[4].name), "%s", "V2");
	attrs2[4].type = HW_STUDIO_ATTR_VECTOR2;
	attrs2[4].floats[0] = 3.0f;
	attrs2[4].floats[1] = -6.0f;
	snprintf(attrs2[5].name, sizeof(attrs2[5].name), "%s", "R");
	attrs2[5].type = HW_STUDIO_ATTR_RECT;
	attrs2[5].floats[0] = 0.0f;
	attrs2[5].floats[1] = 1.0f;
	attrs2[5].floats[2] = 2.0f;
	attrs2[5].floats[3] = 3.0f;

	hw_studio_attr_entry attrs2_out[6];
	CHECK_EQ(hw_studio_encode_attributes(attrs2, 6, attr_buf, sizeof(attr_buf), &attr_len, err, sizeof(err)), 0);
	CHECK_EQ(hw_studio_decode_attributes(attr_buf, attr_len, attrs2_out, 6, &attr_cnt, err, sizeof(err)), 0);
	CHECK_EQ(attr_cnt, 6u);
	CHECK(attrs2_out[0].floats[0] == 0.5f && attrs2_out[0].ints[0] == -8, "attr udim");
	CHECK(attrs2_out[1].floats[0] == 1.0f && attrs2_out[1].ints[0] == 12 && attrs2_out[1].floats[1] == 0.25f &&
	          attrs2_out[1].ints[1] == -4,
	      "attr udim2");
	CHECK_EQ(attrs2_out[2].u32_val, 194u);
	CHECK(attrs2_out[3].floats[0] == 1.0f && attrs2_out[3].floats[1] == 0.5f && attrs2_out[3].floats[2] == 0.25f,
	      "attr color3");
	CHECK(attrs2_out[4].floats[0] == 3.0f && attrs2_out[4].floats[1] == -6.0f, "attr vec2");
	CHECK(attrs2_out[5].floats[0] == 0.0f && attrs2_out[5].floats[1] == 1.0f && attrs2_out[5].floats[2] == 2.0f &&
	          attrs2_out[5].floats[3] == 3.0f,
	      "attr rect");
	// Every truncated prefix of a valid AttributesSerialize blob must fail cleanly without OOB.
	for (size_t trunc = 0; trunc < attr_len; trunc++) {
		CHECK_EQ(hw_studio_decode_attributes(attr_buf, trunc, attrs2_out, 6, &attr_cnt, err, sizeof(err)), -1);
	}
	// Unknown attribute type must fail cleanly.
	hw_studio_attr_entry bad_attr;
	memset(&bad_attr, 0, sizeof(bad_attr));
	snprintf(bad_attr.name, sizeof(bad_attr.name), "%s", "Bad");
	bad_attr.type = 0xfe;
	CHECK_EQ(hw_studio_encode_attributes(&bad_attr, 1, attr_buf, sizeof(attr_buf), &attr_len, err, sizeof(err)), -1);

	// Exhaustive every-byte truncation prefix checks on variable-length RBXM decoders.
	for (size_t t = 0; t < rt_ct_len; t++) {
		CHECK_EQ(hw_studio_rbxm_decode_contents(rt_ct_buf, t, rt_ct_out, 3), -1);
	}
	for (size_t t = 0; t < rt_fnt_len; t++) {
		CHECK_EQ(hw_studio_rbxm_decode_fonts(rt_fnt_buf, t, rt_fnt_out, 1), -1);
	}
	for (size_t t = 0; t < rt_pp_len; t++) {
		CHECK_EQ(hw_studio_rbxm_decode_phys_props(rt_pp_buf, t, rt_pp_out, 2), -1);
	}
	for (size_t t = 0; t < sizeof(rt_cf_buf); t++) {
		CHECK_EQ(hw_studio_rbxm_decode_cframes(rt_cf_buf, t, rt_cf_out, 2), -1);
	}
	for (size_t t = 0; t < sizeof(rt_ocf_buf); t++) {
		CHECK_EQ(hw_studio_rbxm_decode_opt_cframes(rt_ocf_buf, t, rt_ocf_out, 2), -1);
	}
	for (size_t t = 0; t < rt_ns_len; t++) {
		CHECK_EQ(hw_studio_rbxm_decode_number_seq(rt_ns_buf, t, rt_ns_out, 2, &rt_ns_cnt, &rt_ns_used), -1);
	}
	for (size_t t = 0; t < rt_cs_len; t++) {
		CHECK_EQ(hw_studio_rbxm_decode_color_seq(rt_cs_buf, t, rt_cs_out, 2, &rt_cs_cnt, &rt_cs_used), -1);
	}
	for (size_t t = 0; t < rt_inst_len; t++) {
		CHECK_EQ(hw_studio_rbxm_parse_inst(rt_inst_buf, t, &rt_inst_out, rt_irefs_out, 2, rt_imarks_out, 2, err,
		                                   sizeof(err)),
		         -1);
	}
	for (size_t t = 0; t < rt_prnt_len; t++) {
		CHECK_EQ(hw_studio_rbxm_parse_prnt(rt_prnt_buf, t, &rt_prnt_out, rt_c_out, rt_p_out, 3, err, sizeof(err)), -1);
	}

	// Wave 21: non-NUL-terminated fixed-size struct fields must fail cleanly instead of overreading.
	hw_studio_rbxm_inst_chunk bad_inst;
	memset(&bad_inst, 'A', sizeof(bad_inst.class_name));
	bad_inst.class_id = 0u;
	bad_inst.object_format = 0u;
	bad_inst.instance_count = 0u;
	CHECK_EQ(hw_studio_rbxm_encode_inst(&bad_inst, NULL, NULL, rt_inst_buf, sizeof(rt_inst_buf), &rt_inst_len), -1);

	hw_studio_attr_entry unterminated_attr;
	memset(&unterminated_attr, 'B', sizeof(unterminated_attr));
	unterminated_attr.type = HW_STUDIO_ATTR_BOOL;
	CHECK_EQ(
	    hw_studio_encode_attributes(&unterminated_attr, 1, attr_buf, sizeof(attr_buf), &attr_len, err, sizeof(err)),
	    -1);

	hw_studio_rbxm_font bad_font;
	memset(&bad_font, 'C', sizeof(bad_font));
	CHECK_EQ(hw_studio_rbxm_encode_fonts(&bad_font, 1, rt_fnt_buf, sizeof(rt_fnt_buf), &rt_fnt_len), -1);

	hw_studio_rbxm_content bad_content;
	memset(&bad_content, 0, sizeof(bad_content));
	bad_content.source_type = 1u;
	memset(bad_content.uri, 'D', sizeof(bad_content.uri));
	CHECK_EQ(hw_studio_rbxm_encode_contents(&bad_content, 1, rt_ct_buf, sizeof(rt_ct_buf), &rt_ct_len), -1);
}

static void write_tmp_file(const char *path, const char *content) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen temp file");
	fwrite(content, 1, strlen(content), f);
	fclose(f);
}

static void test_parser_negative_and_comment_edges(void) {
	char err[256] = "";
	const char *p_app = "/tmp/hw_studio_parity_bad_app.xml";
	write_tmp_file(p_app, "<Settings><ContentFolder>content</ContentFolder></Settings>");
	hw_studio_app_settings app;
	CHECK_EQ(hw_studio_app_settings_inspect_xml(p_app, &app, err, sizeof(err)), -1);
	unlink(p_app);

	const char *p_oauth = "/tmp/hw_studio_parity_bad_oauth.json";
	write_tmp_file(p_oauth, "{\"distributors\":{\"ChinaJointVenture\":{\"clientId\":\"1\",\"metadataUrl\":\"x\"}}}");
	hw_studio_oauth2_config oauth;
	CHECK_EQ(hw_studio_oauth2_config_inspect_json(p_oauth, &oauth, err, sizeof(err)), -1);
	unlink(p_oauth);

	const char *p_menu = "/tmp/hw_studio_parity_comment_menu.xml";
	write_tmp_file(p_menu, "<MenuBar><Menu name=\"File\"><!--<Action name=\"hiddenAction\"/>-->"
	                       "<Action name=\"realAction\"/></Menu></MenuBar>");
	hw_studio_system_menu_stats mst;
	CHECK_EQ(hw_studio_system_menu_inspect_xml(p_menu, &mst, err, sizeof(err)), 0);
	CHECK_EQ(mst.menus, 1u);
	CHECK_EQ(mst.actions, 1u);
	hw_studio_system_menu_action_info act;
	CHECK_EQ(hw_studio_system_menu_find_action_xml(p_menu, "hiddenAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 0);
	CHECK_EQ(hw_studio_system_menu_find_action_xml(p_menu, "realAction", &act, err, sizeof(err)), 0);
	CHECK_EQ(act.found, 1);
	unlink(p_menu);

	// Synthetic RobloxStudioRibbon.xml with XML comment, CDATA, nested SystemPopup submenu, and QuickAccessBar.
	const char *p_rib = "/tmp/hw_studio_parity_ribbon.xml";
	write_tmp_file(p_rib,
	               "<?xml version=\"1.0\"?><MainWindow>"
	               "<QuickAccessBar><addaction name=\"a1\"/><!--<addaction name=\"ignored\"/>-->"
	               "<addaction name=\"a2\"/></QuickAccessBar>"
	               "<SystemButton><SystemPopup><addaction name=\"s1\"/><addseparator/>"
	               "<submenu name=\"Adv\"><addaction name=\"nested\"/></submenu></SystemPopup></SystemButton>"
	               "<RibbonBar><TabPage name=\"Home\"><Group name=\"Tools\"/>"
	               "<![CDATA[<TabPage name=\"fake\"/><Group name=\"fake\"/>]]></TabPage>"
	               "<TabPage name=\"Model\"><Group name=\"Parts\"/><Group name=\"Snap\"/></TabPage>"
	               "</RibbonBar></MainWindow>");
	hw_studio_ribbon_stats rib;
	CHECK_EQ(hw_studio_ribbon_inspect_xml(p_rib, &rib, err, sizeof(err)), 0);
	CHECK_EQ(rib.tabs, 2u);
	CHECK_EQ(rib.groups, 3u);
	CHECK_EQ(rib.quick_access_items, 2u);
	CHECK_EQ(rib.system_button_items, 3u);
	unlink(p_rib);

	// Defensive NULL / empty argument rejection across public APIs.
	CHECK_EQ(hw_studio_app_settings_inspect_xml(NULL, &app, err, sizeof(err)), -1);
	CHECK_EQ(hw_studio_oauth2_config_inspect_json("", &oauth, err, sizeof(err)), -1);
	CHECK_EQ(hw_studio_system_menu_inspect_xml(NULL, &mst, err, sizeof(err)), -1);
	CHECK_EQ(hw_studio_system_menu_find_action_xml(p_menu, "", &act, err, sizeof(err)), -1);
	hw_studio_reflection_stats rst;
	CHECK_EQ(hw_studio_reflection_metadata_inspect_xml(NULL, &rst, err, sizeof(err)), -1);
	hw_studio_component_types_stats cst;
	CHECK_EQ(hw_studio_component_types_inspect_luau("", &cst, err, sizeof(err)), -1);
}

int main(void) {
	RUN(test_graphics_mode_and_dialog_size);
	RUN(test_oauth_pipe_contract);
	RUN(test_staged_crossroads_rbxl);
	RUN(test_staged_builtin_plugins_rbxm);
	RUN(test_staged_ribbon_xml);
	RUN(test_staged64_system_menu_xml);
	RUN(test_staged64_oauth2_config_json);
	RUN(test_staged64_app_settings_xml);
	RUN(test_staged64_component_types_luau);
	RUN(test_staged64_reflection_metadata_xml);
	RUN(test_rbxm_header_and_security_identities);
	RUN(test_rbxm_prop_decoders_and_stream_walk);
	RUN(test_parser_negative_and_comment_edges);
	return 0;
}
