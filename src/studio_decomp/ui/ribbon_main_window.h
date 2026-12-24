/*
 * ribbon_main_window.h: Line-by-line C11 port of RobloxRibbonMainWindow
 * (SystemButton, QuickAccessBar, recent files, and RibbonBar tab/group layout)
 * grounded in kiemfp-Roblox/RobloxStudio/RobloxRibbonMainWindow.cpp and
 * RobloxStudioRibbon.xml (0.578.0.5780566).
 */
#ifndef STUDIO_DECOMP_RIBBON_MAIN_WINDOW_H
#define STUDIO_DECOMP_RIBBON_MAIN_WINDOW_H

#include "../studio_abi.h"

#include <stddef.h>
#include <stdint.h>

#define RBX_RIBBON_MAX_RECENT_FILES 6u
#define RBX_RIBBON_MAX_PATH_LEN     260u
#define RBX_RIBBON_MAX_QAB_ACTIONS  16u
#define RBX_RIBBON_MAX_SYS_ITEMS    24u
#define RBX_RIBBON_MAX_TABS         10u

typedef enum RbxSysItemKind {
	RBX_SYS_ITEM_ACTION = 0,
	RBX_SYS_ITEM_SEPARATOR = 1,
	RBX_SYS_ITEM_SUBMENU_BEGIN = 2,
	RBX_SYS_ITEM_SUBMENU_ACTION = 3,
	RBX_SYS_ITEM_SUBMENU_END = 4
} RbxSysItemKind;

typedef struct RbxQuickAccessEntry {
	const char *action_name;
	uint8_t default_visible;
	uint8_t visible;
	uint8_t enabled;
	uint8_t checked;
} RbxQuickAccessEntry;

typedef struct RbxSystemMenuEntry {
	const char *action_name;
	const char *text_key;
	RbxSysItemKind kind;
	uint8_t enabled;
} RbxSystemMenuEntry;

typedef struct RbxRibbonTabEntry {
	const char *name;
	const char *text_key;
	const char *fflag;
	uint8_t default_visible;
	uint8_t visible;
	uint8_t context_color;
	uint8_t group_count;
} RbxRibbonTabEntry;

typedef struct RbxRibbonMainWindowState {
	uint8_t initialized;
	uint8_t qab_visible;
	uint8_t ribbon_minimized;
	uint8_t active_tab;
	uint32_t qab_count;
	RbxQuickAccessEntry qab[RBX_RIBBON_MAX_QAB_ACTIONS];
	uint32_t sys_count;
	RbxSystemMenuEntry sys_menu[RBX_RIBBON_MAX_SYS_ITEMS];
	uint32_t tab_count;
	RbxRibbonTabEntry tabs[RBX_RIBBON_MAX_TABS];
	uint32_t recent_count;
	char recent_files[RBX_RIBBON_MAX_RECENT_FILES][RBX_RIBBON_MAX_PATH_LEN];
	const char *system_button_name;
	const char *system_button_tooltip;
	uint32_t last_triggered_action_hash;
	uint32_t trigger_count;
} RbxRibbonMainWindowState;

void rbx_ribbon_mw_init(RbxRibbonMainWindowState *st);
int rbx_ribbon_mw_set_qab_visible(RbxRibbonMainWindowState *st, uint32_t index, int visible);
int rbx_ribbon_mw_restore_qab_defaults(RbxRibbonMainWindowState *st);
int rbx_ribbon_mw_update_recent_file(RbxRibbonMainWindowState *st, const char *file_name, int file_exists);
uint32_t rbx_ribbon_mw_recent_count(const RbxRibbonMainWindowState *st);
const char *rbx_ribbon_mw_recent_at(const RbxRibbonMainWindowState *st, uint32_t index);
int rbx_ribbon_mw_select_tab(RbxRibbonMainWindowState *st, uint32_t index);
int rbx_ribbon_mw_set_minimized(RbxRibbonMainWindowState *st, int minimized);
int rbx_ribbon_mw_trigger_action(RbxRibbonMainWindowState *st, const char *action_name);

uint32_t rbx_ribbon_mw_qab_count(const RbxRibbonMainWindowState *st);
uint32_t rbx_ribbon_mw_sys_count(const RbxRibbonMainWindowState *st);
uint32_t rbx_ribbon_mw_tab_count(const RbxRibbonMainWindowState *st);
const char *rbx_ribbon_mw_tab_name(const RbxRibbonMainWindowState *st, uint32_t index);
const char *rbx_ribbon_mw_sys_action_name(const RbxRibbonMainWindowState *st, uint32_t index);

#endif /* STUDIO_DECOMP_RIBBON_MAIN_WINDOW_H */
