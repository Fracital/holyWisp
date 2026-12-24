/*
 * ribbon_main_window.c: Line-by-line C11 port of RobloxRibbonMainWindow:
 *   - parseAndCreateQuickAccessBar (RobloxRibbonMainWindow.cpp:218-277)
 *   - updateRecentFile             (RobloxRibbonMainWindow.cpp:344-370)
 *   - parseAndCreateSystemButton   (RobloxRibbonMainWindow.cpp:387-443)
 *   - RibbonBar TabPage table      (RobloxStudioRibbon.xml:52-623)
 *
 * Compiles cleanly as freestanding wasm32 and native C11 under -Wall -Wextra -Werror.
 */
#include "ribbon_main_window.h"

static size_t rbx_rmw_strlen(const char *s) {
	size_t n = 0u;
	if (!s) {
		return 0u;
	}
	while (s[n] != '\0') {
		n++;
	}
	return n;
}

static int rbx_rmw_ascii_lower(int c) {
	if (c >= 'A' && c <= 'Z') {
		return c + ('a' - 'A');
	}
	return c;
}

static int rbx_rmw_streq(const char *a, const char *b) {
	size_t i = 0u;
	if (!a || !b) {
		return 0;
	}
	while (a[i] != '\0' && b[i] != '\0') {
		if (a[i] != b[i]) {
			return 0;
		}
		i++;
	}
	return a[i] == b[i];
}

static int rbx_rmw_ends_with_ci(const char *s, const char *suffix) {
	size_t slen = rbx_rmw_strlen(s);
	size_t flen = rbx_rmw_strlen(suffix);
	if (slen < flen) {
		return 0;
	}
	size_t off = slen - flen;
	for (size_t i = 0u; i < flen; i++) {
		if (rbx_rmw_ascii_lower((unsigned char)s[off + i]) != rbx_rmw_ascii_lower((unsigned char)suffix[i])) {
			return 0;
		}
	}
	return 1;
}

static int rbx_rmw_ends_with_cs(const char *s, const char *suffix) {
	size_t slen = rbx_rmw_strlen(s);
	size_t flen = rbx_rmw_strlen(suffix);
	if (slen < flen) {
		return 0;
	}
	size_t off = slen - flen;
	for (size_t i = 0u; i < flen; i++) {
		if (s[off + i] != suffix[i]) {
			return 0;
		}
	}
	return 1;
}

static void rbx_rmw_copy(char *dst, size_t dst_cap, const char *src) {
	if (!dst || dst_cap == 0u) {
		return;
	}
	size_t i = 0u;
	if (src) {
		while (src[i] != '\0' && i + 1u < dst_cap) {
			dst[i] = src[i];
			i++;
		}
	}
	dst[i] = '\0';
}

static uint32_t rbx_rmw_fnv1a(const char *s) {
	uint32_t h = 2166136261u;
	if (!s) {
		return 0u;
	}
	for (size_t i = 0u; s[i] != '\0'; i++) {
		h ^= (uint32_t)(unsigned char)s[i];
		h *= 16777619u;
	}
	return h;
}

/* Exact QuickAccessBar entries from RobloxStudioRibbon.xml:3-16. */
static const struct {
	const char *name;
	uint8_t visible;
} k_qab_defaults[] = {
    {"fileNewAction", 1u}, {"fileOpenAction", 0u}, {"fileOpenRecentAction", 0u}, {"fileSaveAction", 0u},
    {"undoAction", 1u},    {"redoAction", 1u},     {"simulationPlayAction", 1u}, {"simulationResetAction", 1u},
    {"cutAction", 0u},     {"copyAction", 0u},     {"pasteAction", 0u},          {"duplicateSelectionAction", 0u},
};

/* Exact SystemButton("File") popup from RobloxStudioRibbon.xml:17-47. */
static const struct {
	const char *action;
	const char *text_key;
	RbxSysItemKind kind;
} k_sys_menu_defaults[] = {
    {"fileNewAction", "Studio.Common.Action.New", RBX_SYS_ITEM_ACTION},
    {"fileOpenAction", "Studio.Common.Action.OpenFromFile", RBX_SYS_ITEM_ACTION},
    {"fileOpenRecentAction", "Studio.Common.Action.OpenRecent", RBX_SYS_ITEM_ACTION},
    {"placeCloseAction", "Studio.Common.Action.ClosePlace", RBX_SYS_ITEM_ACTION},
    {NULL, NULL, RBX_SYS_ITEM_SEPARATOR},
    {"fileSaveAction", "Studio.Common.Action.SaveToFile", RBX_SYS_ITEM_ACTION},
    {"fileSaveAsAction", "Studio.Common.Action.SaveToFileAs", RBX_SYS_ITEM_ACTION},
    {"savePlaceToRobloxAction", "Studio.Common.Action.SaveToRoblox", RBX_SYS_ITEM_ACTION},
    {"savePlaceToRobloxAsAction", "Studio.Common.Action.SaveToRobloxAs", RBX_SYS_ITEM_ACTION},
    {"publishToRobloxAction", "Studio.Common.Action.PublishToRoblox", RBX_SYS_ITEM_ACTION},
    {"publishToRobloxAsAction", "Studio.Common.Action.PublishToRobloxAs", RBX_SYS_ITEM_ACTION},
    {"downloadPlaceCopyAction", "Studio.Common.Action.DownloadACopy", RBX_SYS_ITEM_ACTION},
    {NULL, NULL, RBX_SYS_ITEM_SEPARATOR},
    {"Advanced", "Studio.App.RobloxRibbonMainWindow.Advanced", RBX_SYS_ITEM_SUBMENU_BEGIN},
    {"fileOpenAutoSavesAction", "Studio.Common.Action.OpenAutoSaves", RBX_SYS_ITEM_SUBMENU_ACTION},
    {"exportPlaceAction", "Studio.Common.Action.ExportPlace", RBX_SYS_ITEM_SUBMENU_ACTION},
    {"shortcutHelpAction", "Studio.Common.Action.CustomizeShortcuts", RBX_SYS_ITEM_SUBMENU_ACTION},
    {"managePluginsAction", "Studio.Common.Action.ManagePlugins", RBX_SYS_ITEM_SUBMENU_ACTION},
    {"flagEditorAction", "Studio.Common.Action.FastFlagEditor", RBX_SYS_ITEM_SUBMENU_ACTION},
    {NULL, NULL, RBX_SYS_ITEM_SUBMENU_END},
    {NULL, NULL, RBX_SYS_ITEM_SEPARATOR},
    {"gameSettingsAction", "Studio.Common.Action.GameSettings", RBX_SYS_ITEM_ACTION},
    {"settingsAction", "Studio.Common.Action.StudioSettings", RBX_SYS_ITEM_ACTION},
    {"betaFeaturesAction", "Studio.Common.Action.BetaFeatures", RBX_SYS_ITEM_ACTION},
};

/* Exact RibbonBar TabPage entries from RobloxStudioRibbon.xml:52-623. */
static const struct {
	const char *name;
	const char *text_key;
	const char *fflag;
	uint8_t visible;
	uint8_t context_color;
	uint8_t group_count;
} k_ribbon_tabs[] = {
    {"Home", "Studio.Common.Action.Home", NULL, 1u, 0u, 9u},
    {"Model", "Studio.App.RobloxRibbonMainWindow.Model", NULL, 1u, 0u, 10u},
    {"Avatar", "Studio.App.RobloxRibbonMainWindow.Avatar", "AvatarPluginsTab3", 1u, 0u, 7u},
    {"Test", "Studio.App.RobloxRibbonMainWindow.Test", NULL, 1u, 0u, 4u},
    {"View", "Studio.App.RobloxRibbonMainWindow.View", NULL, 1u, 0u, 5u},
    {"Plugins", "Studio.App.RobloxRibbonMainWindow.Plugins", NULL, 1u, 0u, 1u},
    {"UI", "Studio.App.RBXMainWindow.UI", NULL, 0u, 4u, 2u},
    {"scriptMenu", "Studio.App.RobloxRibbonMainWindow.Script", NULL, 0u, 4u, 8u},
    {"diffMenu", "Studio.App.RobloxRibbonMainWindow.DiffMenu", NULL, 0u, 4u, 1u},
};

void rbx_ribbon_mw_init(RbxRibbonMainWindowState *st) {
	if (!st) {
		return;
	}

	st->initialized = 1u;
	st->qab_visible = 1u;
	st->ribbon_minimized = 0u;
	st->active_tab = 0u;
	st->system_button_name = "File";
	st->system_button_tooltip = "Studio.App.RobloxRibbonMainWindow.OpenSaveManageDoc";
	st->last_triggered_action_hash = 0u;
	st->trigger_count = 0u;
	st->recent_count = 0u;

	for (uint32_t i = 0u; i < RBX_RIBBON_MAX_RECENT_FILES; i++) {
		st->recent_files[i][0] = '\0';
	}

	uint32_t qab_n = (uint32_t)(sizeof(k_qab_defaults) / sizeof(k_qab_defaults[0]));
	if (qab_n > RBX_RIBBON_MAX_QAB_ACTIONS) {
		qab_n = RBX_RIBBON_MAX_QAB_ACTIONS;
	}
	st->qab_count = qab_n;
	for (uint32_t i = 0u; i < qab_n; i++) {
		st->qab[i].action_name = k_qab_defaults[i].name;
		st->qab[i].default_visible = k_qab_defaults[i].visible;
		st->qab[i].visible = k_qab_defaults[i].visible;
		st->qab[i].enabled = 1u;
		st->qab[i].checked = 0u;
	}

	uint32_t sys_n = (uint32_t)(sizeof(k_sys_menu_defaults) / sizeof(k_sys_menu_defaults[0]));
	if (sys_n > RBX_RIBBON_MAX_SYS_ITEMS) {
		sys_n = RBX_RIBBON_MAX_SYS_ITEMS;
	}
	st->sys_count = sys_n;
	for (uint32_t i = 0u; i < sys_n; i++) {
		st->sys_menu[i].action_name = k_sys_menu_defaults[i].action;
		st->sys_menu[i].text_key = k_sys_menu_defaults[i].text_key;
		st->sys_menu[i].kind = k_sys_menu_defaults[i].kind;
		st->sys_menu[i].enabled = 1u;
	}

	uint32_t tab_n = (uint32_t)(sizeof(k_ribbon_tabs) / sizeof(k_ribbon_tabs[0]));
	if (tab_n > RBX_RIBBON_MAX_TABS) {
		tab_n = RBX_RIBBON_MAX_TABS;
	}
	st->tab_count = tab_n;
	for (uint32_t i = 0u; i < tab_n; i++) {
		st->tabs[i].name = k_ribbon_tabs[i].name;
		st->tabs[i].text_key = k_ribbon_tabs[i].text_key;
		st->tabs[i].fflag = k_ribbon_tabs[i].fflag;
		st->tabs[i].default_visible = k_ribbon_tabs[i].visible;
		st->tabs[i].visible = k_ribbon_tabs[i].visible;
		st->tabs[i].context_color = k_ribbon_tabs[i].context_color;
		st->tabs[i].group_count = k_ribbon_tabs[i].group_count;
	}
}

int rbx_ribbon_mw_set_qab_visible(RbxRibbonMainWindowState *st, uint32_t index, int visible) {
	if (!st || index >= st->qab_count) {
		return -1;
	}
	st->qab[index].visible = visible ? 1u : 0u;
	return 0;
}

int rbx_ribbon_mw_restore_qab_defaults(RbxRibbonMainWindowState *st) {
	if (!st) {
		return -1;
	}
	for (uint32_t i = 0u; i < st->qab_count; i++) {
		st->qab[i].visible = st->qab[i].default_visible;
	}
	return 0;
}

/* Matches RobloxRibbonMainWindow::updateRecentFile (RobloxRibbonMainWindow.cpp:344-370). */
int rbx_ribbon_mw_update_recent_file(RbxRibbonMainWindowState *st, const char *file_name, int file_exists) {
	if (!st || !file_name || file_name[0] == '\0') {
		return -1;
	}
	if (!rbx_rmw_ends_with_ci(file_name, ".rbxl") && !rbx_rmw_ends_with_ci(file_name, ".rbxlx")) {
		return -1;
	}
	if (rbx_rmw_ends_with_cs(file_name, "visit.rbxl") || rbx_rmw_ends_with_cs(file_name, "server.rbxl")) {
		return -1;
	}

	/* removeAll(fileName) */
	uint32_t write_idx = 0u;
	for (uint32_t i = 0u; i < st->recent_count; i++) {
		if (!rbx_rmw_streq(st->recent_files[i], file_name)) {
			if (write_idx != i) {
				rbx_rmw_copy(st->recent_files[write_idx], RBX_RIBBON_MAX_PATH_LEN, st->recent_files[i]);
			}
			write_idx++;
		}
	}
	st->recent_count = write_idx;

	if (file_exists) {
		uint32_t new_count = st->recent_count < RBX_RIBBON_MAX_RECENT_FILES ? st->recent_count + 1u
		                                                                    : RBX_RIBBON_MAX_RECENT_FILES;
		for (uint32_t i = new_count - 1u; i > 0u; i--) {
			rbx_rmw_copy(st->recent_files[i], RBX_RIBBON_MAX_PATH_LEN, st->recent_files[i - 1u]);
		}
		rbx_rmw_copy(st->recent_files[0], RBX_RIBBON_MAX_PATH_LEN, file_name);
		st->recent_count = new_count;
	}

	return 0;
}

uint32_t rbx_ribbon_mw_recent_count(const RbxRibbonMainWindowState *st) {
	return st ? st->recent_count : 0u;
}

const char *rbx_ribbon_mw_recent_at(const RbxRibbonMainWindowState *st, uint32_t index) {
	if (!st || index >= st->recent_count) {
		return NULL;
	}
	return st->recent_files[index];
}

int rbx_ribbon_mw_select_tab(RbxRibbonMainWindowState *st, uint32_t index) {
	if (!st || index >= st->tab_count || !st->tabs[index].visible) {
		return -1;
	}
	st->active_tab = (uint8_t)index;
	return 0;
}

int rbx_ribbon_mw_set_minimized(RbxRibbonMainWindowState *st, int minimized) {
	if (!st) {
		return -1;
	}
	st->ribbon_minimized = minimized ? 1u : 0u;
	return 0;
}

int rbx_ribbon_mw_trigger_action(RbxRibbonMainWindowState *st, const char *action_name) {
	if (!st || !action_name || action_name[0] == '\0') {
		return -1;
	}
	st->last_triggered_action_hash = rbx_rmw_fnv1a(action_name);
	st->trigger_count++;
	return 0;
}

uint32_t rbx_ribbon_mw_qab_count(const RbxRibbonMainWindowState *st) {
	return st ? st->qab_count : 0u;
}

uint32_t rbx_ribbon_mw_sys_count(const RbxRibbonMainWindowState *st) {
	return st ? st->sys_count : 0u;
}

uint32_t rbx_ribbon_mw_tab_count(const RbxRibbonMainWindowState *st) {
	return st ? st->tab_count : 0u;
}

const char *rbx_ribbon_mw_tab_name(const RbxRibbonMainWindowState *st, uint32_t index) {
	if (!st || index >= st->tab_count) {
		return NULL;
	}
	return st->tabs[index].name;
}

const char *rbx_ribbon_mw_sys_action_name(const RbxRibbonMainWindowState *st, uint32_t index) {
	if (!st || index >= st->sys_count) {
		return NULL;
	}
	return st->sys_menu[index].action_name;
}
