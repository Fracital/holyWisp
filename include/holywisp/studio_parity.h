/*
 * include/holywisp/studio_parity.h - Pure C11 parity helpers matching RobloxStudioBeta.exe
 * (0.578.0.5780566, PE32 ImageBase 0x00400000) IDA-decompiled contracts:
 *   - GraphicsMode backend selection (0x03f47868..0x03f47898, 0x00bf6660)
 *   - StudioEmbeddedAuthorizationDialog sizing (0x00908ee3..0x00908f42)
 *   - RBX_STUDIO_NS-<pid> OAuth named-pipe envelope build/validate (sub_FC8950, sub_FC7610, sub_FCCE80)
 *   - RobloxStudioRibbon.xml inspection (0x00ef6de0)
 */
#ifndef HOLYWISP_STUDIO_PARITY_H
#define HOLYWISP_STUDIO_PARITY_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

typedef enum hw_studio_graphics_mode {
	HW_STUDIO_GFX_AUTOMATIC = 1,
	HW_STUDIO_GFX_D3D11 = 2,
	HW_STUDIO_GFX_OPENGL = 4,
	HW_STUDIO_GFX_METAL = 5,
	HW_STUDIO_GFX_VULKAN = 6,
	HW_STUDIO_GFX_NO_GRAPHICS = 9,
} hw_studio_graphics_mode;

typedef struct hw_studio_ribbon_stats {
	size_t tabs;
	size_t groups;
	size_t quick_access_items;
	size_t system_button_items;
} hw_studio_ribbon_stats;

typedef struct hw_studio_system_menu_stats {
	size_t menus;
	size_t submenus;
	size_t actions;
	size_t separators;
} hw_studio_system_menu_stats;

typedef struct hw_studio_oauth2_config {
	char client_id[128];
	char metadata_url[512];
} hw_studio_oauth2_config;

typedef struct hw_studio_reflection_stats {
	size_t classes;
	size_t explorer_image_indices;
	size_t preferred_parents;
} hw_studio_reflection_stats;

// Populate `out` with the ordered graphics backends attempted by RobloxViewStudio::createView.
// Returns the number of backends written (0 for HW_STUDIO_GFX_NO_GRAPHICS or unknown modes).
size_t hw_studio_select_graphics_backends(hw_studio_graphics_mode mode, int gl_disable_on_windows,
                                          hw_studio_graphics_mode *out, size_t max_out);

// Compute StudioEmbeddedAuthorizationDialog fixed client size from main window dimensions.
void hw_studio_embedded_auth_dialog_size(int parent_w, int parent_h, int *out_w, int *out_h);

// Build the exact 7-key UTF-8 JSON envelope sent over \\.\pipe\RBX_STUDIO_NS-<pid>.
int hw_studio_oauth_build_envelope(const char *base_url, const char *app_name, uint32_t pid, const char *code,
                                   const char *state, hw_buf *out, char *err, size_t err_cap);

// Strictly validate a received RBX_STUDIO_NS-<pid> JSON envelope against sub_FC7610/sub_FCCE80 rules.
// Rejects userid combined with code/state (Mismatch 1), missing code or state (Mismatch 2),
// wrong BuildIdentifier (Mismatch 3), wrong SchemaVersion/Event/ProcessContext/ProcessId,
// unknown inner keys, and state mismatch. Writes decoded `code` to `out_code`.
int hw_studio_oauth_validate_envelope(const char *json, size_t len, const char *expected_build_id,
                                      const char *expected_state, char *out_code, size_t code_cap, char *err,
                                      size_t err_cap);

// Parse RobloxStudioRibbon.xml (skipping XML comments) and count TabPage, Group, QuickAccessBar
// addaction items, and SystemPopup direct items.
int hw_studio_ribbon_inspect_xml(const char *xml_path, hw_studio_ribbon_stats *out, char *err, size_t err_cap);

// Parse SystemMenu.xml or StartPageSystemMenu.xml (skipping XML comments) and count Menu, SubMenu,
// Action, and Separator elements.
int hw_studio_system_menu_inspect_xml(const char *path, hw_studio_system_menu_stats *out, char *err, size_t err_cap);

// Parse ApplicationConfig/OAuth2Config.json and extract distributors.Global clientId and metadataUrl.
int hw_studio_oauth2_config_inspect_json(const char *path, hw_studio_oauth2_config *out, char *err, size_t err_cap);

// Parse ReflectionMetadata.xml and count ReflectionMetadataClass Item entries, ExplorerImageIndex,
// and PreferredParent properties.
int hw_studio_reflection_metadata_inspect_xml(const char *path, hw_studio_reflection_stats *out, char *err,
                                              size_t err_cap);

#endif
