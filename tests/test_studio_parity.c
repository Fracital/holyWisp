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

	int w = 0, h = 0;
	hw_studio_embedded_auth_dialog_size(1024, 708, &w, &h);
	CHECK_EQ(w, 500);
	CHECK_EQ(h, 614);

	hw_studio_embedded_auth_dialog_size(1920, 1080, &w, &h);
	CHECK_EQ(h, 864);
	CHECK_EQ(w, 516);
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

	hw_studio_system_menu_stats start_st;
	CHECK_EQ(hw_studio_system_menu_inspect_xml(start_path, &start_st, err, sizeof(err)), 0);
	CHECK_EQ(start_st.menus, 3u);
	CHECK_EQ(start_st.submenus, 1u);
	CHECK_EQ(start_st.actions, 21u);
	CHECK_EQ(start_st.separators, 7u);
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
	CHECK_STR(cfg.client_id, "7968549422692352298");
	CHECK_STR(cfg.metadata_url, "https://apis.roblox.com/oauth/.well-known/openid-configuration");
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
}

int main(void) {
	RUN(test_graphics_mode_and_dialog_size);
	RUN(test_oauth_pipe_contract);
	RUN(test_staged_crossroads_rbxl);
	RUN(test_staged_builtin_plugins_rbxm);
	RUN(test_staged_ribbon_xml);
	RUN(test_staged64_system_menu_xml);
	RUN(test_staged64_oauth2_config_json);
	RUN(test_staged64_reflection_metadata_xml);
	return 0;
}
