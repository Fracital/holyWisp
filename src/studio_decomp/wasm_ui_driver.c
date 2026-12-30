/*
 * wasm_ui_driver.c: Pure C11 freestanding UI state machine and JSON serializer
 * for studio_decomp.wasm. Single source of truth for the Roblox Studio 0.578
 * start page, ribbon, docks, explorer, properties, output, camera, and scene.
 *
 * Grounded in ui/ribbon_main_window.c, verbs/edit_verbs.c, and
 * docs/roblox-studio-ribbon-inventory.json (RobloxStudioRibbon.xml 0.578).
 */
#include "studio_abi.h"
#include "ui/ribbon_main_window.h"
#include "world/world_types.h"

#include <stddef.h>
#include <stdint.h>

/* ---- External bridge hooks from wasm_host_api.c ---- */
extern uint32_t rbx_studio_wasm_init(void);
extern uint32_t rbx_studio_wasm_dispatch_verb(uint32_t verb_id);
extern uint32_t rbx_studio_wasm_get_frame_count(void);
extern uint32_t rbx_studio_wasm_get_last_verb_id(void);
extern uint32_t rbx_studio_wasm_get_verb_dispatch_count(void);
extern uint32_t rbx_studio_wasm_get_run_state(void);
extern uint32_t rbx_studio_wasm_get_collision_check(void);
extern uint32_t rbx_studio_wasm_get_joint_creation(void);

extern RbxRibbonMainWindowState *rbx_wasm_host_ribbon(void);
extern rbx_camera_t *rbx_wasm_host_camera(void);
extern char *rbx_wasm_host_title(void);
extern void rbx_wasm_host_sync_camera(void);
extern void rbx_wasm_host_set_run_state(uint32_t state);
extern void rbx_wasm_host_set_scene_counts(uint32_t instance_count, uint32_t part_count);
extern uint32_t rbx_wasm_host_is_initialized(void);
extern void rbx_rbxm_reset_skybox(void);

extern uint8_t g_collision_check_enabled;
extern uint8_t g_joint_creation_enabled;
extern int32_t g_current_brick_color;

/* Freestanding libc provided by wasm_host_api.c */
extern void *memset(void *dst, int c, size_t n);
extern size_t strlen(const char *s);
extern int strcmp(const char *a, const char *b);
extern int snprintf(char *buf, size_t cap, const char *fmt, ...);

/* ---- Limits ---- */
#define UI_JSON_CAP              2097152u
#define UI_MAX_GAMES             32u
#define UI_MAX_PARTS             4096u
#define UI_MAX_OUTPUT            16u
#define UI_OUTPUT_LEN            160u
#define UI_USER_LEN              64u
#define UI_TITLE_LEN             128u
#define UI_SEARCH_LEN            96u
#define UI_GAME_NAME_LEN         64u
#define UI_GAME_DESC_LEN         128u
#define UI_PART_NAME_LEN         48u
#define UI_PART_CLASS_LEN        24u
#define UI_PART_MAT_LEN          24u
#define UI_PART_CGROUP_LEN       24u
#define UI_PART_TAGS_LEN         48u
#define UI_PART_ASSET_LEN        64u
#define UI_MODAL_LEN             32u
#define UI_CTX_TARGET_LEN        16u
#define UI_SETTING_VAL_LEN       32u
#define UI_UNDO_CAP              16u
#define UI_TEMPLATE_COUNT        16u
#define UI_TAB_COUNT             6u
#define UI_STUDIO_SETTINGS_COUNT        26u
#define UI_BETA_FEATURES_COUNT          8u
#define UI_PLUGIN_COUNT                 4u
#define UI_MAX_SHORTCUTS                32u
#define UI_SHORTCUT_ACT_LEN             48u
#define UI_SHORTCUT_CHORD_LEN           32u
#define UI_PLUGIN_PERM_SCRIPT_INJECTION 1u
#define UI_PLUGIN_PERM_HTTP_REQUESTS    2u

/* Explorer root node IDs (parts use IDs >= 100). */
#define ID_WORKSPACE      1u
#define ID_CAMERA         2u
#define ID_TERRAIN        3u
#define ID_PLAYERS        4u
#define ID_LIGHTING       5u
#define ID_MATERIAL_SVC   6u
#define ID_REPLICATED_1ST 7u
#define ID_REPLICATED_STR 8u
#define ID_SERVER_SCRIPT  9u
#define ID_SERVER_STORAGE 10u
#define ID_STARTER_GUI    11u
#define ID_STARTER_PACK   12u
#define ID_STARTER_PLAYER 13u
#define ID_TEAMS          14u
#define ID_SOUND_SERVICE  15u
#define ID_TEXT_CHAT_SVC  16u
#define ID_STARTER_CHAR_S 17u
#define ID_STARTER_PLYR_S 18u
#define ID_PART_BASE      100u

typedef struct RbxUiTemplate {
	uint32_t id;
	const char *name;
	const char *category; /* "Theme" or "Gameplay" */
	const char *desc;
	const char *accent;
} RbxUiTemplate;

typedef struct RbxUiGame {
	uint32_t place_id;
	char place_id_str[24];
	char name[UI_GAME_NAME_LEN];
	char desc[UI_GAME_DESC_LEN];
} RbxUiGame;

typedef struct RbxScenePart {
	uint32_t id;
	uint32_t parent_id;
	char name[UI_PART_NAME_LEN];
	char class_name[UI_PART_CLASS_LEN];
	char material[UI_PART_MAT_LEN];
	float x, y, z;
	float sx, sy, sz;
	float rx, ry, rz;
	float pox, poy, poz;
	uint8_t r, g, b;
	float transparency;
	float reflectance;
	uint8_t anchored;
	uint8_t can_collide;
	uint8_t locked;
	uint8_t face_idx;
	uint8_t cast_shadow;
	uint8_t massless;
	uint8_t shape_idx;
	uint8_t archivable;
	uint8_t can_touch;
	uint8_t can_query;
	uint8_t top_surface;
	uint8_t bottom_surface;
	uint8_t front_surface;
	uint8_t back_surface;
	uint8_t left_surface;
	uint8_t right_surface;
	char collision_group[UI_PART_CGROUP_LEN];
	char material_variant[UI_PART_MAT_LEN];
	char tags[UI_PART_TAGS_LEN];
	char asset_id[UI_PART_ASSET_LEN];
} RbxScenePart;

typedef struct RbxSceneSnapshot {
	uint32_t part_count;
	uint32_t next_part_id;
	uint32_t selected_id;
	uint32_t selected_id_count;
	uint32_t selected_ids[UI_MAX_PARTS];
	RbxScenePart parts[UI_MAX_PARTS];
} RbxSceneSnapshot;

typedef struct RbxContextMenuState {
	uint32_t open;
	char target[UI_CTX_TARGET_LEN];
	int32_t x;
	int32_t y;
	uint32_t target_id;
} RbxContextMenuState;

typedef struct RbxStudioSettingDef {
	const char *key;
	const char *label;
	const char *type; /* "bool", "number", "select" */
	const char *default_val;
	const char *category;
} RbxStudioSettingDef;

typedef struct RbxBetaFeatureDef {
	const char *key;
	const char *label;
	uint8_t default_enabled;
} RbxBetaFeatureDef;

typedef struct RbxPluginDef {
	const char *id;
	const char *name;
	const char *author;
	const char *version;
	uint8_t default_enabled;
} RbxPluginDef;

typedef struct RbxShortcutOverride {
	char action[UI_SHORTCUT_ACT_LEN];
	char chord[UI_SHORTCUT_CHORD_LEN];
} RbxShortcutOverride;

typedef struct RbxGameSettingsState {
	char name[UI_GAME_NAME_LEN];
	char description[UI_GAME_DESC_LEN];
	char genre[32];
	char avatar_type[16];
	char avatar_collision[24];
	char avatar_animation[24];
	char playability[24];
	uint32_t max_players;
	float gravity;
	float walk_speed;
	float jump_power;
	float jump_height;
	float max_slope_angle;
	uint8_t use_jump_power;
	uint8_t allow_private_servers;
	uint8_t allow_copying;
	uint8_t api_access;
	uint8_t third_party_sales;
	uint8_t third_party_teleports;
	uint8_t http_enabled;
	uint8_t team_create_enabled;
} RbxGameSettingsState;

typedef struct RbxRibbonBtnDef {
	const char *id;
	const char *label;
	const char *size; /* "large" or "small" */
	uint32_t verb;
	uint8_t active_kind; /* 0=none, 1=collision, 2=joints, 3=explorer, 4=props, 5=output, 6=cmdbar, 7=running */
} RbxRibbonBtnDef;

typedef struct RbxRibbonGroupDef {
	const char *name;
	const RbxRibbonBtnDef *buttons;
	uint32_t button_count;
} RbxRibbonGroupDef;

typedef struct RbxRibbonTabDef {
	const char *label;
	const RbxRibbonGroupDef *groups;
	uint32_t group_count;
} RbxRibbonTabDef;

typedef struct RbxUiState {
	uint32_t initialized;
	uint32_t screen; /* 0=START_PAGE, 1=PLACE_EDITOR */
	uint32_t dark_theme;
	uint32_t file_menu_open;
	uint32_t account_menu_open;
	uint32_t start_nav;    /* 0=New, 1=My Games, 2=Recent, 3=Archive */
	uint32_t start_subtab; /* 0=All Templates, 1=Theme, 2=Gameplay */
	char user[UI_USER_LEN];
	char search[UI_SEARCH_LEN];
	char place_title[UI_TITLE_LEN];

	uint32_t dock_explorer;
	uint32_t dock_properties;
	uint32_t dock_output;
	uint32_t dock_command_bar;

	uint32_t selected_id;
	uint32_t selected_id_count;
	uint32_t selected_ids[UI_MAX_PARTS];
	uint32_t next_part_id;
	uint32_t part_count;
	RbxScenePart parts[UI_MAX_PARTS];

	uint32_t game_count;
	RbxUiGame games[UI_MAX_GAMES];

	uint32_t output_count;
	uint32_t output_head;
	char output[UI_MAX_OUTPUT][UI_OUTPUT_LEN];

	float cam_yaw;
	float cam_pitch;
	float cam_dist;
	float cam_target_x;
	float cam_target_y;
	float cam_target_z;
	uint32_t active_tool; /* 0=Select, 1=Move, 2=Scale, 3=Rotate */
	uint32_t color_cycle;

	char active_modal[UI_MODAL_LEN];
	RbxContextMenuState context_menu;
	uint32_t dirty;

	uint32_t undo_head;
	uint32_t undo_count;
	uint32_t redo_head;
	uint32_t redo_count;
	/* Group and Ungroup emit multiple mutations; batching collapses them into one undo snapshot. */
	uint32_t undo_batch_depth;
	uint32_t undo_batch_pushed;

	char studio_settings[UI_STUDIO_SETTINGS_COUNT][UI_SETTING_VAL_LEN];
	uint8_t beta_features[UI_BETA_FEATURES_COUNT];
	uint8_t plugins_enabled[UI_PLUGIN_COUNT];
	uint8_t plugins_perms[UI_PLUGIN_COUNT];
	uint8_t plugins_uninstalled[UI_PLUGIN_COUNT];
	uint32_t custom_shortcut_count;
	RbxShortcutOverride custom_shortcuts[UI_MAX_SHORTCUTS];
	uint32_t clipboard_count;
	RbxGameSettingsState game_settings;
} RbxUiState;

static RbxUiState g_ui;
static RbxSceneSnapshot g_undo_stack[UI_UNDO_CAP];
static RbxSceneSnapshot g_redo_stack[UI_UNDO_CAP];
static RbxScenePart g_clipboard_parts[UI_MAX_PARTS];
static char g_ui_json[UI_JSON_CAP];

/* ---- All 16 official Roblox Studio templates (develop.roblox.com/v1/gametemplates) ---- */
static const RbxUiTemplate k_templates[UI_TEMPLATE_COUNT] = {
    {0u, "Baseplate", "Generic", "Empty sunlit baseplate with a SpawnLocation", "#4e8bd6"},
    {1u, "Classic Baseplate", "Generic", "Classic stud-textured grey baseplate", "#7e8794"},
    {2u, "Flat Terrain", "Generic", "Smooth grassy voxel terrain plane", "#4f9d58"},
    {3u, "Platformer", "Gameplay", "3D platformer template with coins and checkpoints", "#4a65d4"},
    {4u, "Laser Tag", "Gameplay", "First-person team laser tag arena", "#d65a4e"},
    {5u, "Boneheads", "Gameplay", "Action template", "#8957d6"},
    {6u, "UGC Homestore", "Theme", "Showcase storefront template for UGC items", "#7a4cc2"},
    {7u, "FPS System", "Gameplay", "First-person shooter system template", "#b84b44"},
    {8u, "Racing", "Gameplay", "Asphalt track with checkered start line", "#d65a4e"},
    {9u, "Classic Obby", "Gameplay", "Obstacle course with floating jump stages", "#e08a2b"},
    {10u, "Village", "Theme", "Cozy hillside village with timber cottages", "#8a6b4d"},
    {11u, "Castle", "Theme", "Stone fortress with keep, walls, and courtyard", "#6e737c"},
    {12u, "Suburban", "Theme", "Neighborhood street with houses and yards", "#5da86e"},
    {13u, "Pirate Island", "Theme", "Tropical cove with dock, palms, and ship", "#2f9aa8"},
    {14u, "Starting Place", "Theme", "Default starter template with spawn pad", "#5a82c9"},
    {15u, "Modern City", "Theme", "Downtown avenues lined with glass skyscrapers", "#486b8f"},
};

/* ---- Ribbon tables from RobloxStudioRibbon.xml (0.578) ---- */
/* HOME (9 groups) */
static const RbxRibbonBtnDef k_home_clipboard[] = {
    {"pasteAction", "Paste", "large", 30u, 0u},
    {"copyAction", "Copy", "small", 1u, 0u},
    {"cutAction", "Cut", "small", 2u, 0u},
    {"duplicateSelectionAction", "Duplicate", "small", 27u, 0u},
};
static const RbxRibbonBtnDef k_home_tools[] = {
    {"advArrowToolAction", "Select", "large", 9u, 0u},
    {"advTranslateAction", "Move", "large", 9u, 0u},
    {"resizeAction", "Scale", "large", 9u, 0u},
    {"advRotateAction", "Rotate", "large", 9u, 0u},
    {"draggerMode", "Dragger Mode", "small", 9u, 0u},
    {"toggleCollisionCheckAction", "Collisions", "small", 7u, 1u},
    {"toggleJointCreationAction", "Join Surfaces", "small", 8u, 2u},
};
static const RbxRibbonBtnDef k_home_terrain[] = {
    {"toggleTerrainToolsDockAction", "Editor", "large", 73u, 0u},
};
static const RbxRibbonBtnDef k_home_insert[] = {
    {"luaToolboxAction", "Toolbox", "large", 98u, 0u},
    {"placePartAction", "Part", "large", 3u, 0u},
    {"toggleUIMenuAction", "UI", "large", 94u, 0u},
};
static const RbxRibbonBtnDef k_home_file[] = {
    {"meshImporterAction", "Import 3D", "large", 68u, 0u},
};
static const RbxRibbonBtnDef k_home_edit[] = {
    {"materialManagerAction", "Material Manager", "large", 71u, 0u},
    {"materialGeneratorAction", "Material Generator", "large", 72u, 0u},
    {"actionColorSelector", "Color", "large", 4u, 0u},
    {"groupSelectionAction", "Group", "small", 5u, 0u},
    {"lockAction", "Lock", "small", 34u, 0u},
    {"anchorAction", "Anchor", "small", 35u, 0u},
};
static const RbxRibbonBtnDef k_home_test[] = {
    {"playGameActionGroup", "Play", "large", 24u, 7u},
    {"simulationToggleAccuratePlaySoloAction", "Current", "large", 0u, 0u},
    {"simulationResumeActionV2", "Resume", "large", 41u, 0u},
    {"simulationResetAction", "Stop", "large", 25u, 0u},
};
static const RbxRibbonBtnDef k_home_settings[] = {
    {"luaGameSettingsAction", "Game Settings", "large", 62u, 0u},
};
static const RbxRibbonBtnDef k_home_team_test[] = {
    {"startTeamTestAction", "Team Test", "large", 10u, 0u},
    {"cleanupTeamTestAction", "Exit", "large", 25u, 0u},
};
static const RbxRibbonGroupDef k_home_groups[] = {
    {"Clipboard", k_home_clipboard, sizeof(k_home_clipboard) / sizeof(k_home_clipboard[0])},
    {"Tools", k_home_tools, sizeof(k_home_tools) / sizeof(k_home_tools[0])},
    {"Terrain", k_home_terrain, sizeof(k_home_terrain) / sizeof(k_home_terrain[0])},
    {"Insert", k_home_insert, sizeof(k_home_insert) / sizeof(k_home_insert[0])},
    {"File", k_home_file, sizeof(k_home_file) / sizeof(k_home_file[0])},
    {"Edit", k_home_edit, sizeof(k_home_edit) / sizeof(k_home_edit[0])},
    {"Test", k_home_test, sizeof(k_home_test) / sizeof(k_home_test[0])},
    {"Settings", k_home_settings, sizeof(k_home_settings) / sizeof(k_home_settings[0])},
    {"Team Test", k_home_team_test, sizeof(k_home_team_test) / sizeof(k_home_team_test[0])},
};

/* MODEL (10 groups) */
static const RbxRibbonBtnDef k_model_tools[] = {
    {"advArrowToolAction", "Select", "large", 9u, 0u},
    {"advTranslateAction", "Move", "large", 9u, 0u},
    {"resizeAction", "Scale", "large", 9u, 0u},
    {"advRotateAction", "Rotate", "large", 9u, 0u},
    {"Transform", "Transform", "large", 9u, 0u},
    {"draggerMode", "Dragger Mode", "small", 9u, 0u},
    {"toggleCollisionCheckAction", "Collisions", "small", 7u, 1u},
    {"toggleJointCreationAction", "Join Surfaces", "small", 8u, 2u},
};
static const RbxRibbonBtnDef k_model_snap[] = {
    {"toggleRotateGridAction", "Rotate", "small", 55u, 16u},
    {"toggleDragGridAction", "Move", "small", 47u, 11u},
    {"setRotateIncrementAction", "Rotate Studs", "small", 88u, 0u},
    {"setDragGridIncrementAction", "Move Studs", "small", 89u, 0u},
};
static const RbxRibbonBtnDef k_model_pivot[] = {
    {"editPivotAction", "Edit Pivot", "large", 83u, 17u},
    {"togglePivotSnapAction", "Snap", "small", 77u, 17u},
    {"clearPivotAction", "Reset", "small", 78u, 0u},
};
static const RbxRibbonBtnDef k_model_alignment[] = {
    {"alignToolAction", "Align Tool", "large", 67u, 0u},
};
static const RbxRibbonBtnDef k_model_ui[] = {
    {"RobloxUIEditor", "UI Editor", "large", 0u, 0u},
};
static const RbxRibbonBtnDef k_model_parts[] = {
    {"placePartAction", "Part", "large", 3u, 0u},      {"materialManagerAction", "Material Manager", "large", 71u, 0u},
    {"actionColorSelector", "Color", "large", 4u, 0u}, {"groupSelectionAction", "Group", "small", 5u, 0u},
    {"lockAction", "Lock", "small", 34u, 0u},          {"anchorAction", "Anchor", "small", 35u, 0u},
};
static const RbxRibbonBtnDef k_model_solid[] = {
    {"unionSelectionAction", "Union", "large", 84u, 0u},
    {"intersectSelectionAction", "Intersect", "large", 85u, 0u},
    {"negateSelectionAction", "Negate", "large", 86u, 0u},
    {"separateSelectionAction", "Separate", "large", 87u, 0u},
};
static const RbxRibbonBtnDef k_model_constraints[] = {
    {"createConstraintAction", "Create", "large", 90u, 0u},
    {"showWeldsAction", "Show Welds", "small", 44u, 8u},
    {"showConstraintDetailsAction", "Details", "small", 45u, 9u},
    {"constraintDrawOnTopAction", "Draw On Top", "small", 80u, 18u},
    {"constraintGizmoScaleAction", "Scale", "small", 92u, 0u},
};
static const RbxRibbonBtnDef k_model_gameplay[] = {
    {"actionParticleEffects", "Effects", "large", 91u, 0u},
    {"insertBasicObject", "Spawn", "large", 60u, 0u},
};
static const RbxRibbonBtnDef k_model_advanced[] = {
    {"toggleBasicObjectsDockAction", "Insert Object", "large", 3u, 0u},
    {"insertModelAction", "Model", "large", 61u, 0u},
    {"insertServiceAction", "Service", "large", 64u, 0u},
    {"collisionGroupsEditorAction", "Collision Groups", "large", 66u, 0u},
    {"executeScriptAction", "Run Script", "large", 74u, 0u},
};
static const RbxRibbonGroupDef k_model_groups[] = {
    {"Tools", k_model_tools, sizeof(k_model_tools) / sizeof(k_model_tools[0])},
    {"Snap to Grid", k_model_snap, sizeof(k_model_snap) / sizeof(k_model_snap[0])},
    {"Pivot", k_model_pivot, sizeof(k_model_pivot) / sizeof(k_model_pivot[0])},
    {"Alignment", k_model_alignment, sizeof(k_model_alignment) / sizeof(k_model_alignment[0])},
    {"UI", k_model_ui, sizeof(k_model_ui) / sizeof(k_model_ui[0])},
    {"Parts", k_model_parts, sizeof(k_model_parts) / sizeof(k_model_parts[0])},
    {"Solid Modeling", k_model_solid, sizeof(k_model_solid) / sizeof(k_model_solid[0])},
    {"Constraints", k_model_constraints, sizeof(k_model_constraints) / sizeof(k_model_constraints[0])},
    {"Gameplay", k_model_gameplay, sizeof(k_model_gameplay) / sizeof(k_model_gameplay[0])},
    {"Advanced", k_model_advanced, sizeof(k_model_advanced) / sizeof(k_model_advanced[0])},
};

/* AVATAR (7 groups) */
static const RbxRibbonBtnDef k_avatar_tools[] = {
    {"advArrowToolAction", "Select", "large", 9u, 0u},
    {"advTranslateAction", "Move", "large", 9u, 0u},
    {"resizeAction", "Scale", "large", 9u, 0u},
    {"advRotateAction", "Rotate", "large", 9u, 0u},
    {"Transform", "Transform", "large", 9u, 0u},
    {"draggerMode", "Dragger Mode", "small", 9u, 0u},
    {"toggleCollisionCheckAction", "Collisions", "small", 7u, 1u},
    {"toggleJointCreationAction", "Join Surfaces", "small", 8u, 2u},
};
static const RbxRibbonBtnDef k_avatar_snap[] = {
    {"toggleRotateGridAction", "Rotate", "small", 55u, 16u},
    {"toggleDragGridAction", "Move", "small", 47u, 11u},
    {"setRotateIncrementAction", "Rotate Studs", "small", 88u, 0u},
    {"setDragGridIncrementAction", "Move Studs", "small", 89u, 0u},
};
static const RbxRibbonBtnDef k_avatar_accessory[] = {
    {"layeredClothingEditorAction", "Accessory Fitting Tool", "large", 0u, 0u},
    {"createAccessoryAction", "Accessory", "large", 93u, 0u},
};
static const RbxRibbonBtnDef k_avatar_file[] = {
    {"meshImporterAction", "Import 3D", "large", 68u, 0u},
};
static const RbxRibbonBtnDef k_avatar_rig[] = {
    {"rigBuilderAction", "Build Rig", "large", 65u, 0u},
};
static const RbxRibbonBtnDef k_avatar_animation[] = {
    {"animationEditorAction", "Animation Editor", "large", 0u, 0u},
};
static const RbxRibbonBtnDef k_avatar_unify[] = {
    {"r15migratorAction", "R15 Migrator", "large", 0u, 0u},
    {"robloxClassicAction", "Avatar Setup", "large", 0u, 0u},
};
static const RbxRibbonGroupDef k_avatar_groups[] = {
    {"Tools", k_avatar_tools, sizeof(k_avatar_tools) / sizeof(k_avatar_tools[0])},
    {"Snap to Grid", k_avatar_snap, sizeof(k_avatar_snap) / sizeof(k_avatar_snap[0])},
    {"Accessory", k_avatar_accessory, sizeof(k_avatar_accessory) / sizeof(k_avatar_accessory[0])},
    {"File", k_avatar_file, sizeof(k_avatar_file) / sizeof(k_avatar_file[0])},
    {"Rig", k_avatar_rig, sizeof(k_avatar_rig) / sizeof(k_avatar_rig[0])},
    {"Animation", k_avatar_animation, sizeof(k_avatar_animation) / sizeof(k_avatar_animation[0])},
    {"Avatar Unification", k_avatar_unify, sizeof(k_avatar_unify) / sizeof(k_avatar_unify[0])},
};

/* TEST (4 groups) */
static const RbxRibbonBtnDef k_test_sim[] = {
    {"playGameActionGroup", "Play", "large", 24u, 7u},
    {"simulationToggleAccuratePlaySoloAction", "Current", "large", 0u, 0u},
    {"simulationPauseActionV2", "Pause", "large", 40u, 0u},
    {"simulationResumeActionV2", "Resume", "large", 41u, 0u},
    {"simulationResetAction", "Stop", "large", 25u, 0u},
};
static const RbxRibbonBtnDef k_test_clients[] = {
    {"startServerAndPlayersAction", "Start", "large", 10u, 0u},
    {"serverMode", "Server", "small", 100u, 0u},
    {"playersMode", "Players", "small", 101u, 0u},
    {"cleanupServersAndPlayersAction", "Cleanup", "large", 25u, 0u},
};
static const RbxRibbonBtnDef k_test_emulation[] = {
    {"deviceEmulatorToggleAction", "Device", "large", 95u, 21u},
    {"playerEmulatorToggleAction", "Player", "large", 96u, 22u},
};
static const RbxRibbonBtnDef k_test_audio[] = {
    {"audioToggleAction", "Mute", "large", 81u, 19u},
};
static const RbxRibbonGroupDef k_test_groups[] = {
    {"Simulation", k_test_sim, sizeof(k_test_sim) / sizeof(k_test_sim[0])},
    {"Clients and Servers", k_test_clients, sizeof(k_test_clients) / sizeof(k_test_clients[0])},
    {"Emulation", k_test_emulation, sizeof(k_test_emulation) / sizeof(k_test_emulation[0])},
    {"Audio", k_test_audio, sizeof(k_test_audio) / sizeof(k_test_audio[0])},
};

/* VIEW (5 groups) */
static const RbxRibbonBtnDef k_view_show[] = {
    {"toggleObjectExplorerDockAction", "Explorer", "large", 20u, 3u},
    {"togglePropertiesDockAction", "Properties", "large", 21u, 4u},
    {"toggleAssetManagerDockAction", "Asset Manager", "small", 99u, 0u},
    {"luaToolboxAction", "Toolbox", "small", 98u, 0u},
    {"objectBrowserAction", "Object Browser", "small", 0u, 0u},
    {"toggleOutputWindowDockAction", "Output", "small", 22u, 5u},
    {"toggleScriptAnalysisDockAction", "Script Analysis", "small", 0u, 0u},
    {"toggleCodeSnippetsDockAction", "Code Snippets", "small", 0u, 0u},
    {"viewCommandBarAction", "Command Bar", "small", 23u, 6u},
    {"toggleDiagnosticsDockAction", "Diagnostics", "small", 0u, 0u},
    {"toggleTaskSchedulerDockAction", "Task Scheduler", "small", 0u, 0u},
    {"toggleScriptPerformanceDockAction", "Script Performance", "small", 0u, 0u},
    {"toggleFindReplaceWidgetAction", "Find All / Replace", "small", 0u, 0u},
    {"toggleTeamCreateDockAction", "Team Create", "small", 0u, 0u},
    {"toggleScriptRecoveryDockAction", "Script Recovery", "small", 0u, 0u},
    {"toggleTerrainToolsDockAliasAction", "Terrain Editor", "small", 73u, 0u},
    {"toggleDraftsDockAction", "Drafts", "small", 0u, 0u},
    {"toggleChatDockAction", "Chat", "small", 0u, 0u},
    {"toggleStudioInternalDebuggerDockAction", "Internal Debugger", "small", 0u, 0u},
    {"toggleTagEditorDockAction", "Tag Editor", "small", 0u, 0u},
    {"callStackDockWidgetActionV2", "Call Stack", "small", 0u, 0u},
    {"breakpointsDockWidgetActionV2", "Breakpoints", "small", 0u, 0u},
    {"watchDockWidgetActionV2", "Watch", "small", 0u, 0u},
    {"remoteDebugDockWidgetAction", "Remote Debugger", "small", 0u, 0u},
};
static const RbxRibbonBtnDef k_view_layouts[] = {
    {"layoutMenu", "Layouts", "large", 0u, 0u},
};
static const RbxRibbonBtnDef k_view_actions[] = {
    {"viewSelectorAction", "View Selector", "large", 82u, 20u},
    {"toggleGlobalWindControlDockAction", "Global Wind", "large", 97u, 23u},
    {"actionFullScreen", "Full Screen", "large", 102u, 0u},
    {"screenShotAction", "Screen Shot", "large", 103u, 0u},
    {"toggleVideoRecordAction", "Video", "large", 0u, 0u},
};
static const RbxRibbonBtnDef k_view_settings[] = {
    {"gridSizeToTwoAction", "2 Studs", "small", 48u, 0u},
    {"gridSizeToFourAction", "4 Studs", "small", 49u, 0u},
    {"gridSizeToSixteenAction", "16 Studs", "small", 50u, 0u},
    {"toggle3DGridAction", "Show Grid", "large", 46u, 10u},
    {"toggleGridMaterialAction", "Grid Material", "large", 53u, 14u},
    {"toggleWireframeRenderingAction", "Wireframe Rendering", "large", 51u, 12u},
    {"toggleUIVisibilityAction", "UI Visibility", "large", 52u, 13u},
    {"switchWindowsMenu", "Switch Windows", "large", 0u, 0u},
    {"DEPRECATED_toggleBoundingBoxVisibilityAction", "Bounding Boxes", "large", 54u, 15u},
    {"selectionRenderModeGroup", "Selection Style", "large", 0u, 0u},
};
static const RbxRibbonBtnDef k_view_stats[] = {
    {"testStatsAction", "Stats", "small", 0u, 0u},          {"testRenderStatsAction", "Render", "small", 0u, 0u},
    {"testPhysicsStatsAction", "Physics", "small", 0u, 0u}, {"testNetworkStatsAction", "Network", "small", 0u, 0u},
    {"testSummaryStatsAction", "Summary", "small", 0u, 0u}, {"testClearStatsAction", "Clear", "large", 69u, 0u},
};
static const RbxRibbonGroupDef k_view_groups[] = {
    {"Show", k_view_show, sizeof(k_view_show) / sizeof(k_view_show[0])},
    {"Layouts", k_view_layouts, sizeof(k_view_layouts) / sizeof(k_view_layouts[0])},
    {"Actions", k_view_actions, sizeof(k_view_actions) / sizeof(k_view_actions[0])},
    {"Settings", k_view_settings, sizeof(k_view_settings) / sizeof(k_view_settings[0])},
    {"Stats", k_view_stats, sizeof(k_view_stats) / sizeof(k_view_stats[0])},
};

/* PLUGINS (1 group) */
static const RbxRibbonBtnDef k_plugins_tools[] = {
    {"managePluginsAction", "Manage Plugins", "large", 63u, 0u},
    {"openPluginsFolderAction", "Plugins Folder", "large", 0u, 0u},
};
static const RbxRibbonGroupDef k_plugins_groups[] = {
    {"Tools", k_plugins_tools, sizeof(k_plugins_tools) / sizeof(k_plugins_tools[0])},
};

static const RbxRibbonTabDef k_ribbon_tabs[UI_TAB_COUNT] = {
    {"HOME", k_home_groups, sizeof(k_home_groups) / sizeof(k_home_groups[0])},
    {"MODEL", k_model_groups, sizeof(k_model_groups) / sizeof(k_model_groups[0])},
    {"AVATAR", k_avatar_groups, sizeof(k_avatar_groups) / sizeof(k_avatar_groups[0])},
    {"TEST", k_test_groups, sizeof(k_test_groups) / sizeof(k_test_groups[0])},
    {"VIEW", k_view_groups, sizeof(k_view_groups) / sizeof(k_view_groups[0])},
    {"PLUGINS", k_plugins_groups, sizeof(k_plugins_groups) / sizeof(k_plugins_groups[0])},
};

/* ---- Explorer static services ---- */
typedef struct RbxServiceDef {
	uint32_t id;
	uint32_t parent_id;
	const char *name;
	const char *class_name;
	const char *icon;
} RbxServiceDef;

static const RbxServiceDef k_services[] = {
    {ID_WORKSPACE, 0u, "Workspace", "Workspace", "workspace"},
    {ID_CAMERA, 1u, "Camera", "Camera", "camera"},
    {ID_TERRAIN, 1u, "Terrain", "Terrain", "terrain"},
    {ID_PLAYERS, 0u, "Players", "Players", "players"},
    {ID_LIGHTING, 0u, "Lighting", "Lighting", "lighting"},
    {ID_MATERIAL_SVC, 0u, "MaterialService", "MaterialService", "material"},
    {ID_REPLICATED_1ST, 0u, "ReplicatedFirst", "ReplicatedFirst", "folder"},
    {ID_REPLICATED_STR, 0u, "ReplicatedStorage", "ReplicatedStorage", "folder"},
    {ID_SERVER_SCRIPT, 0u, "ServerScriptService", "ServerScriptService", "script"},
    {ID_SERVER_STORAGE, 0u, "ServerStorage", "ServerStorage", "folder"},
    {ID_STARTER_GUI, 0u, "StarterGui", "StarterGui", "gui"},
    {ID_STARTER_PACK, 0u, "StarterPack", "StarterPack", "folder"},
    {ID_STARTER_PLAYER, 0u, "StarterPlayer", "StarterPlayer", "players"},
    {ID_STARTER_CHAR_S, ID_STARTER_PLAYER, "StarterCharacterScripts", "StarterCharacterScripts", "folder"},
    {ID_STARTER_PLYR_S, ID_STARTER_PLAYER, "StarterPlayerScripts", "StarterPlayerScripts", "folder"},
    {ID_TEAMS, 0u, "Teams", "Teams", "folder"},
    {ID_SOUND_SERVICE, 0u, "SoundService", "SoundService", "sound"},
    {ID_TEXT_CHAT_SVC, 0u, "TextChatService", "TextChatService", "chat"},
};

#define SERVICE_COUNT (uint32_t)(sizeof(k_services) / sizeof(k_services[0]))

/* ---- BrickColor-ish palette for Insert / Color cycle ---- */
static const uint8_t k_part_palette[8][3] = {
    {163u, 162u, 165u}, /* Medium stone grey */
    {13u, 105u, 172u},  /* Bright blue */
    {196u, 40u, 28u},   /* Bright red */
    {75u, 151u, 75u},   /* Bright green */
    {245u, 205u, 48u},  /* Bright yellow */
    {218u, 133u, 65u},  /* Bright orange */
    {107u, 50u, 124u},  /* Bright violet */
    {229u, 228u, 223u}, /* Institutional white */
};

/* ---- Valid modal names ---- */
static const char *const k_valid_modals[] = {
    "studio_settings",      "game_settings",        "publish_to_roblox", "open_from_roblox", "customize_shortcuts",
    "manage_plugins",       "about_studio",         "insert_object",     "color_picker",     "material_picker",
    "insert_service",       "rig_builder",          "collision_groups",  "align_tool",       "asset_importer",
    "manage_collaborators", "toolbox_category_menu", "beta_features",      "fast_flags",
    "save_to_roblox",       "export_place",          "material_manager",     "material_generator",
    "terrain_editor",
};
#define VALID_MODAL_COUNT (uint32_t)(sizeof(k_valid_modals) / sizeof(k_valid_modals[0]))

/* ---- Default Studio Settings ---- */
static const RbxStudioSettingDef k_studio_settings[UI_STUDIO_SETTINGS_COUNT] = {
    {"darkTheme", "Dark Theme", "bool", "false", "Studio"},
    {"showGrid", "Show Grid", "bool", "true", "Grid"},
    {"snapToGrid", "Snap to Grid", "bool", "true", "Grid"},
    {"moveIncrement", "Move Increment", "number", "1", "Grid"},
    {"rotateIncrement", "Rotate Increment", "number", "45", "Grid"},
    {"autoSave", "Auto-Save Enabled", "bool", "true", "Studio"},
    {"autoSaveInterval", "Auto-Save Interval (min)", "number", "5", "Studio"},
    {"showOutputTimestamps", "Show Output Timestamps", "bool", "false", "Studio"},
    {"cameraSpeed", "Camera Speed", "number", "1.5", "Camera"},
    {"collisionCheck", "Collisions", "bool", "false", "Physics"},
    {"joinSurfaces", "Join Surfaces", "bool", "true", "Physics"},
    {"showConstraintDetails", "Show Constraint Details", "bool", "false", "Physics"},
    {"showWelds", "Show Welds", "bool", "false", "Physics"},
    {"wireframeRendering", "Wireframe Rendering", "bool", "false", "Rendering"},
    {"uiVisibility", "UI Visibility", "bool", "true", "Rendering"},
    {"gridMaterial", "Grid Material", "bool", "false", "Grid"},
    {"showBoundingBoxes", "Bounding Boxes", "bool", "false", "Rendering"},
    {"snapRotate", "Snap Rotate", "bool", "true", "Grid"},
    {"showPivotIndicator", "Show Pivot Indicator", "bool", "false", "Grid"},
    {"constraintDrawOnTop", "Draw Constraints On Top", "bool", "false", "Physics"},
    {"audioMuted", "Mute Audio", "bool", "false", "Audio"},
    {"showViewSelector", "Show View Selector", "bool", "true", "Camera"},
    {"constraintGizmoScale", "Constraint Gizmo Scale", "number", "1", "Physics"},
    {"deviceEmulator", "Device Emulator", "bool", "false", "Studio"},
    {"playerEmulator", "Player Emulator", "bool", "false", "Studio"},
    {"showGlobalWind", "Global Wind", "bool", "false", "Physics"},
};

/* ---- Default Beta Features ---- */
static const RbxBetaFeatureDef k_beta_features[UI_BETA_FEATURES_COUNT] = {
    {"futureLighting", "Future Is Bright Lighting", 1u},
    {"newDraggers", "New Lua Draggers", 1u},
    {"materials2022", "Materials 2022", 1u},
    {"uiStyling", "UI Styling & Flex Layout", 1u},
    {"newTextChat", "New TextChatService", 1u},
    {"volumetricAudio", "Volumetric Audio", 1u},
    {"characterController", "Physics Character Controller", 1u},
    {"upgradeTools", "Upgraded Animation Tools", 1u},
};

/* ---- Built-in Plugins ---- */
static const RbxPluginDef k_plugins[UI_PLUGIN_COUNT] = {
    {"builtin_rig", "Rig Builder", "Roblox", "1.2.0", 1u},
    {"builtin_anim", "Animation Editor", "Roblox", "2.4.1", 1u},
    {"builtin_terrain", "Terrain Editor", "Roblox", "1.8.0", 1u},
    {"builtin_toolbox", "Toolbox", "Roblox", "3.0.4", 1u},
};

/* ---- Allowed insert object classes ---- */
static const char *const k_insert_classes[] = {
    "Part",
    "WedgePart",
    "CornerWedgePart",
    "TrussPart",
    "MeshPart",
    "Sphere",
    "Cylinder",
    "SpawnLocation",
    "Seat",
    "VehicleSeat",
    "Script",
    "LocalScript",
    "ModuleScript",
    "Folder",
    "Model",
    "Tool",
    "Accessory",
    "Humanoid",
    "Bone",
    "Motor6D",
    "Weld",
    "Snap",
    "Glue",
    "Motor",
    "ManualWeld",
    "ManualGlue",
    "Attachment",
    "WeldConstraint",
    "HingeConstraint",
    "BallSocketConstraint",
    "RopeConstraint",
    "RodConstraint",
    "SpringConstraint",
    "PrismaticConstraint",
    "CylindricalConstraint",
    "RigidConstraint",
    "AlignPosition",
    "AlignOrientation",
    "LinearVelocity",
    "AngularVelocity",
    "VectorForce",
    "Torque",
    "LineForce",
    "NoCollisionConstraint",
    "UniversalConstraint",
    "PlaneConstraint",
    "TorsionSpringConstraint",
    "PointLight",
    "SpotLight",
    "SurfaceLight",
    "ParticleEmitter",
    "Fire",
    "Smoke",
    "Sparkles",
    "Beam",
    "Trail",
    "Sound",
    "Decal",
    "Texture",
    "SurfaceAppearance",
    "Sky",
    "Clouds",
    "Atmosphere",
    "BloomEffect",
    "ColorCorrectionEffect",
    "ColorGradingEffect",
    "Highlight",
    "ForceField",
    "Explosion",
    "ClickDetector",
    "ProximityPrompt",
    "DragDetector",
    "Dialog",
    "DialogChoice",
    "Animation",
    "Animator",
    "AnimationController",
    "KeyframeSequence",
    "HumanoidDescription",
    "RemoteEvent",
    "UnreliableRemoteEvent",
    "RemoteFunction",
    "BindableEvent",
    "BindableFunction",
    "BoolValue",
    "IntValue",
    "NumberValue",
    "StringValue",
    "ObjectValue",
    "ScreenGui",
    "BillboardGui",
    "SurfaceGui",
    "Frame",
    "ScrollingFrame",
    "CanvasGroup",
    "ViewportFrame",
    "TextLabel",
    "TextButton",
    "TextBox",
    "ImageLabel",
    "ImageButton",
    "UICorner",
    "UIStroke",
    "UIPadding",
    "UIGradient",
    "UIListLayout",
    "UIGridLayout",
    "UIPageLayout",
    "UITableLayout",
    "UIAspectRatioConstraint",
    "UISizeConstraint",
    "UITextSizeConstraint",
    "UIScale",
    "UIFlexItem",
    "UIDragDetector",
    "UIBlur",
    "Path2D",
    "ParticleEmitter2D",
    "PartOperation",
    "UnionOperation",
    "IntersectOperation",
    "NegateOperation",
    "SpecialMesh",
    "FileMesh",
    "BlockMesh",
    "CylinderMesh",
    "Color3Value",
    "Vector3Value",
    "BrickColorValue",
    "CFrameValue",
    "Configuration",
    "Actor",
    "WorldModel",
    "Team",
    "SoundGroup",
    "AudioListener",
    "AudioPlayer",
    "AudioEmitter",
    "AudioDeviceInput",
    "AudioDeviceOutput",
    "AudioFader",
    "AudioFilter",
    "AudioLimiter",
    "AudioEqualizer",
    "AudioCompressor",
    "AudioReverb",
    "AudioChorus",
    "AudioDistortion",
    "AudioEcho",
    "AudioFlanger",
    "AudioPitchShifter",
    "AudioAnalyzer",
    "AudioChannelSplitter",
    "AudioChannelMixer",
    "AudioWindSynthesizer",
    "AudioGate",
    "AudioRecorder",
    "AudioTextToSpeech",
    "AudioSpeechToText",
    "Wire",
    "SelectionBox",
    "SelectionSphere",
    "SurfaceSelection",
    "Handles",
    "ArcHandles",
    "BoxHandleAdornment",
    "SphereHandleAdornment",
    "CylinderHandleAdornment",
    "ConeHandleAdornment",
    "LineHandleAdornment",
    "ImageHandleAdornment",
    "WireframeHandleAdornment",
    "Shirt",
    "Pants",
    "ShirtGraphic",
    "CharacterMesh",
    "WrapLayer",
    "WrapTarget",
    "WrapDeformer",
    "TextChatCommand",
    "TextChannel",
    "StyleSheet",
    "StyleRule",
    "StyleDerive",
    "StyleLink",
    "DepthOfFieldEffect",
    "SunRaysEffect",
    "BlurEffect",
    "MaterialVariant",
    "PathfindingModifier",
    "PathfindingLink",
    "HopperBin",
    "Backpack",
    "StarterGear",
    "IKControl",
    "ControllerManager",
    "GroundController",
    "AirController",
    "SwimController",
    "ClimbController",
    "BuoyancySensor",
    "ControllerPartSensor",
    "UIStyleSheet",
};
#define INSERT_CLASS_COUNT (uint32_t)(sizeof(k_insert_classes) / sizeof(k_insert_classes[0]))

/* ---- Optional DataModel services insertable via Insert Service (singleton, parentId=0) ---- */
static const char *const k_insert_services[] = {
    "TweenService",
    "CollectionService",
    "RunService",
    "UserInputService",
    "HttpService",
    "DataStoreService",
    "MarketplaceService",
    "PathfindingService",
    "PhysicsService",
    "ProximityPromptService",
    "TeleportService",
    "VoiceChatService",
    "BadgeService",
    "GroupService",
    "LocalizationService",
    "PolicyService",
    "MemoryStoreService",
    "MessagingService",
    "Chat",
    "Debris",
    "ContextActionService",
    "GuiService",
    "HapticService",
    "InsertService",
    "SocialService",
    "Stats",
    "TestService",
    "VRService",
};
#define INSERT_SERVICE_COUNT (uint32_t)(sizeof(k_insert_services) / sizeof(k_insert_services[0]))

/* ---- Freestanding helpers ---- */
static void ui_copy(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0u) {
		return;
	}
	size_t i = 0u;
	if (src) {
		while (src[i] != '\0' && i + 1u < cap) {
			dst[i] = src[i];
			i++;
		}
	}
	dst[i] = '\0';
}

static uint32_t ui_is_space(char c) {
	return (c == ' ' || c == '\t' || c == '\r' || c == '\n') ? 1u : 0u;
}

static const char *ui_skip_ws(const char *s) {
	while (s && ui_is_space(*s)) s++;
	return s;
}

static uint32_t ui_parse_bool(const char *s, uint32_t *out) {
	s = ui_skip_ws(s);
	if (!s || s[0] == '\0') return 0u;
	if (strcmp(s, "1") == 0 || strcmp(s, "true") == 0 || strcmp(s, "True") == 0 || strcmp(s, "on") == 0 ||
	    strcmp(s, "yes") == 0) {
		*out = 1u;
		return 1u;
	}
	if (strcmp(s, "0") == 0 || strcmp(s, "false") == 0 || strcmp(s, "False") == 0 || strcmp(s, "off") == 0 ||
	    strcmp(s, "no") == 0) {
		*out = 0u;
		return 1u;
	}
	return 0u;
}

static uint32_t ui_parse_int(const char **sp, int32_t *out) {
	const char *s = ui_skip_ws(*sp);
	if (!s || *s == '\0') return 0u;
	int64_t sign = 1;
	if (*s == '-') {
		sign = -1;
		s++;
	} else if (*s == '+') {
		s++;
	}
	if (*s < '0' || *s > '9') return 0u;
	int64_t val = 0;
	while (*s >= '0' && *s <= '9') {
		val = val * 10 + (int64_t)(*s - '0');
		if (val > 2147483648LL) return 0u;
		s++;
	}
	int64_t signed_val = val * sign;
	if (signed_val < -2147483648LL || signed_val > 2147483647LL) return 0u;
	*out = (int32_t)signed_val;
	*sp = s;
	return 1u;
}

static uint32_t ui_parse_float(const char **sp, float *out) {
	const char *s = ui_skip_ws(*sp);
	if (!s || *s == '\0') return 0u;
	float sign = 1.0f;
	if (*s == '-') {
		sign = -1.0f;
		s++;
	} else if (*s == '+') {
		s++;
	}
	uint32_t saw_digit = 0u;
	float val = 0.0f;
	while (*s >= '0' && *s <= '9') {
		val = val * 10.0f + (float)(*s - '0');
		s++;
		saw_digit = 1u;
	}
	if (*s == '.') {
		s++;
		float place = 0.1f;
		while (*s >= '0' && *s <= '9') {
			val += (float)(*s - '0') * place;
			place *= 0.1f;
			s++;
			saw_digit = 1u;
		}
	}
	if (!saw_digit) return 0u;
	if (*s == 'e' || *s == 'E') {
		const char *es = s + 1;
		int32_t esign = 1;
		if (*es == '-') {
			esign = -1;
			es++;
		} else if (*es == '+') {
			es++;
		}
		if (*es >= '0' && *es <= '9') {
			int32_t exp = 0;
			while (*es >= '0' && *es <= '9') {
				if (exp < 100) exp = exp * 10 + (int32_t)(*es - '0');
				es++;
			}
			if (esign > 0 && exp > 38 && val > 0.0f) return 0u;
			int32_t clamped_exp = (exp > 38) ? 38 : exp;
			float factor = 1.0f;
			for (int32_t k = 0; k < clamped_exp; ++k) {
				factor *= 10.0f;
			}
			if (esign < 0)
				val = (exp > 38) ? 0.0f : (val / factor);
			else
				val *= factor;
			if (val != val || val > 3.4e38f) return 0u;
			s = es;
		}
	}
	*out = val * sign;
	*sp = s;
	return 1u;
}

static uint32_t ui_parse_vec3(const char *s, float *x, float *y, float *z) {
	if (!s) return 0u;
	if (!ui_parse_float(&s, x)) return 0u;
	s = ui_skip_ws(s);
	if (*s != ',') return 0u;
	s++;
	if (!ui_parse_float(&s, y)) return 0u;
	s = ui_skip_ws(s);
	if (*s != ',') return 0u;
	s++;
	if (!ui_parse_float(&s, z)) return 0u;
	if (*ui_skip_ws(s) != '\0') return 0u;
	return 1u;
}

static uint32_t ui_parse_rgb(const char *s, uint8_t *r, uint8_t *g, uint8_t *b) {
	int32_t ir = 0, ig = 0, ib = 0;
	if (!s) return 0u;
	if (!ui_parse_int(&s, &ir)) return 0u;
	s = ui_skip_ws(s);
	if (*s != ',') return 0u;
	s++;
	if (!ui_parse_int(&s, &ig)) return 0u;
	s = ui_skip_ws(s);
	if (*s != ',') return 0u;
	s++;
	if (!ui_parse_int(&s, &ib)) return 0u;
	if (*ui_skip_ws(s) != '\0') return 0u;
	if (ir < 0) ir = 0;
	if (ir > 255) ir = 255;
	if (ig < 0) ig = 0;
	if (ig > 255) ig = 255;
	if (ib < 0) ib = 0;
	if (ib > 255) ib = 255;
	*r = (uint8_t)ir;
	*g = (uint8_t)ig;
	*b = (uint8_t)ib;
	return 1u;
}

static uint32_t ui_split_kv(const char *arg, char *key, size_t kcap, const char **val_out) {
	if (!arg || arg[0] == '\0') return 0u;
	size_t i = 0u;
	while (arg[i] != '\0' && arg[i] != '=' && i + 1u < kcap) {
		key[i] = arg[i];
		i++;
	}
	if (arg[i] != '=') return 0u;
	key[i] = '\0';
	*val_out = arg + i + 1u;
	return 1u;
}

static uint32_t ui_is_valid_modal(const char *name) {
	if (!name || name[0] == '\0') return 1u;
	for (uint32_t i = 0u; i < VALID_MODAL_COUNT; ++i) {
		if (strcmp(name, k_valid_modals[i]) == 0) return 1u;
	}
	return 0u;
}

static uint32_t ui_is_valid_insert_class(const char *name) {
	if (!name || name[0] == '\0') return 0u;
	for (uint32_t i = 0u; i < INSERT_CLASS_COUNT; ++i) {
		if (strcmp(name, k_insert_classes[i]) == 0) return 1u;
	}
	return 0u;
}

static uint32_t ui_is_valid_insert_service(const char *name) {
	if (!name || name[0] == '\0') return 0u;
	for (uint32_t i = 0u; i < INSERT_SERVICE_COUNT; ++i) {
		if (strcmp(name, k_insert_services[i]) == 0) return 1u;
	}
	return 0u;
}

static uint32_t ui_parse_face(const char *s, uint8_t *out) {
	s = ui_skip_ws(s);
	if (!s || s[0] == '\0') {
		*out = 0u;
		return 1u;
	}
	if (strcmp(s, "Front") == 0) {
		*out = 1u;
		return 1u;
	}
	if (strcmp(s, "Back") == 0) {
		*out = 2u;
		return 1u;
	}
	if (strcmp(s, "Top") == 0) {
		*out = 3u;
		return 1u;
	}
	if (strcmp(s, "Bottom") == 0) {
		*out = 4u;
		return 1u;
	}
	if (strcmp(s, "Left") == 0) {
		*out = 5u;
		return 1u;
	}
	if (strcmp(s, "Right") == 0) {
		*out = 6u;
		return 1u;
	}
	return 0u;
}

static const char *ui_face_name(uint8_t idx) {
	switch (idx) {
	case 1u:
		return "Front";
	case 2u:
		return "Back";
	case 3u:
		return "Top";
	case 4u:
		return "Bottom";
	case 5u:
		return "Left";
	case 6u:
		return "Right";
	default:
		return "";
	}
}

static uint8_t ui_default_shape_for_class(const char *cls) {
	if (!cls) return 0u;
	if (strcmp(cls, "Sphere") == 0) return 1u;
	if (strcmp(cls, "Cylinder") == 0) return 2u;
	if (strcmp(cls, "WedgePart") == 0) return 3u;
	if (strcmp(cls, "CornerWedgePart") == 0) return 4u;
	return 0u;
}

static uint32_t ui_parse_shape(const char *s, uint8_t *out) {
	s = ui_skip_ws(s);
	if (!s || s[0] == '\0') return 0u;
	if (strcmp(s, "Block") == 0) {
		*out = 0u;
		return 1u;
	}
	if (strcmp(s, "Ball") == 0 || strcmp(s, "Sphere") == 0) {
		*out = 1u;
		return 1u;
	}
	if (strcmp(s, "Cylinder") == 0) {
		*out = 2u;
		return 1u;
	}
	if (strcmp(s, "Wedge") == 0) {
		*out = 3u;
		return 1u;
	}
	if (strcmp(s, "CornerWedge") == 0) {
		*out = 4u;
		return 1u;
	}
	if (strcmp(s, "Capsule") == 0) {
		*out = 5u;
		return 1u;
	}
	return 0u;
}

static const char *ui_shape_name(uint8_t idx) {
	switch (idx) {
	case 1u:
		return "Ball";
	case 2u:
		return "Cylinder";
	case 3u:
		return "Wedge";
	case 4u:
		return "CornerWedge";
	case 5u:
		return "Capsule";
	default:
		return "Block";
	}
}

static uint32_t ui_parse_surface(const char *s, uint8_t *out) {
	s = ui_skip_ws(s);
	if (!s || s[0] == '\0') return 0u;
	if (strcmp(s, "Smooth") == 0) {
		*out = 0u;
		return 1u;
	}
	if (strcmp(s, "Studs") == 0) {
		*out = 1u;
		return 1u;
	}
	if (strcmp(s, "Inlet") == 0) {
		*out = 2u;
		return 1u;
	}
	if (strcmp(s, "Universal") == 0) {
		*out = 3u;
		return 1u;
	}
	if (strcmp(s, "Weld") == 0) {
		*out = 4u;
		return 1u;
	}
	if (strcmp(s, "Glue") == 0) {
		*out = 5u;
		return 1u;
	}
	if (strcmp(s, "Hinge") == 0) {
		*out = 6u;
		return 1u;
	}
	if (strcmp(s, "Motor") == 0) {
		*out = 7u;
		return 1u;
	}
	if (strcmp(s, "SmoothNoOutlines") == 0) {
		*out = 8u;
		return 1u;
	}
	return 0u;
}

static const char *ui_surface_name(uint8_t idx) {
	switch (idx) {
	case 1u:
		return "Studs";
	case 2u:
		return "Inlet";
	case 3u:
		return "Universal";
	case 4u:
		return "Weld";
	case 5u:
		return "Glue";
	case 6u:
		return "Hinge";
	case 7u:
		return "Motor";
	case 8u:
		return "SmoothNoOutlines";
	default:
		return "Smooth";
	}
}

static uint32_t ui_is_joint_class(const char *cls) {
	if (!cls) return 0u;
	return (strcmp(cls, "Motor6D") == 0 || strcmp(cls, "Weld") == 0 || strcmp(cls, "Snap") == 0 ||
	        strcmp(cls, "Glue") == 0 || strcmp(cls, "Motor") == 0 || strcmp(cls, "ManualWeld") == 0 ||
	        strcmp(cls, "ManualGlue") == 0 || strcmp(cls, "WeldConstraint") == 0 ||
	        strcmp(cls, "RigidConstraint") == 0 || strcmp(cls, "HingeConstraint") == 0 ||
	        strcmp(cls, "BallSocketConstraint") == 0 || strcmp(cls, "RopeConstraint") == 0 ||
	        strcmp(cls, "RodConstraint") == 0 || strcmp(cls, "SpringConstraint") == 0 ||
	        strcmp(cls, "PrismaticConstraint") == 0 || strcmp(cls, "CylindricalConstraint") == 0 ||
	        strcmp(cls, "AlignPosition") == 0 || strcmp(cls, "AlignOrientation") == 0 ||
	        strcmp(cls, "UniversalConstraint") == 0 || strcmp(cls, "PlaneConstraint") == 0 ||
	        strcmp(cls, "NoCollisionConstraint") == 0 || strcmp(cls, "TorsionSpringConstraint") == 0)
	           ? 1u
	           : 0u;
}

/* Joint Part0/Part1 names share asset_id ("Part0|Part1") so RbxScenePart size stays constant across undo snapshots. */
static void ui_get_joint_part(const char *asset_id, uint32_t is_part1, char *out, size_t cap) {
	if (!out || cap == 0u) return;
	out[0] = '\0';
	if (!asset_id || asset_id[0] == '\0') return;
	const char *sep = asset_id;
	while (*sep != '\0' && *sep != '|') sep++;
	if (!is_part1) {
		size_t n = (size_t)(sep - asset_id);
		if (n + 1u > cap) n = cap - 1u;
		for (size_t i = 0u; i < n; ++i) out[i] = asset_id[i];
		out[n] = '\0';
	} else if (*sep == '|') {
		ui_copy(out, cap, sep + 1u);
	}
}

static void ui_set_joint_part(char *asset_id, size_t cap, uint32_t is_part1, const char *val) {
	char p0[UI_PART_ASSET_LEN];
	char p1[UI_PART_ASSET_LEN];
	ui_get_joint_part(asset_id, 0u, p0, sizeof(p0));
	ui_get_joint_part(asset_id, 1u, p1, sizeof(p1));
	if (!is_part1) {
		ui_copy(p0, sizeof(p0), val ? val : "");
	} else {
		ui_copy(p1, sizeof(p1), val ? val : "");
	}
	if (p0[0] == '\0' && p1[0] == '\0') {
		asset_id[0] = '\0';
	} else {
		snprintf(asset_id, cap, "%s|%s", p0, p1);
	}
}

static void ui_set_selected_single(uint32_t id) {
	g_ui.selected_id = id;
	if (id > 0u) {
		g_ui.selected_id_count = 1u;
		g_ui.selected_ids[0] = id;
	} else {
		g_ui.selected_id_count = 0u;
	}
}

static float ui_clampf(float v, float lo, float hi) {
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static float ui_wrap_angle(float a) {
	const float pi = 3.14159265359f;
	const float two_pi = 6.28318530718f;
	while (a > pi) a -= two_pi;
	while (a < -pi) a += two_pi;
	return a;
}

static float ui_sinf(float x) {
	x = ui_wrap_angle(x);
	float x2 = x * x;
	float x3 = x2 * x;
	float x5 = x3 * x2;
	float x7 = x5 * x2;
	float x9 = x7 * x2;
	return x - x3 / 6.0f + x5 / 120.0f - x7 / 5040.0f + x9 / 362880.0f;
}

static float ui_cosf(float x) {
	return ui_sinf(x + 1.57079632679f);
}

static float ui_sqrtf(float x) {
	if (x <= 0.0f) return 0.0f;
	float g = (x >= 1.0f) ? x : 1.0f;
	for (uint32_t i = 0u; i < 16u; ++i) {
		g = 0.5f * (g + x / g);
	}
	return g;
}

static void ui_log(const char *msg) {
	if (!msg) {
		return;
	}
	uint32_t idx;
	if (g_ui.output_count < UI_MAX_OUTPUT) {
		idx = (g_ui.output_head + g_ui.output_count) % UI_MAX_OUTPUT;
		g_ui.output_count++;
	} else {
		idx = g_ui.output_head;
		g_ui.output_head = (g_ui.output_head + 1u) % UI_MAX_OUTPUT;
	}
	ui_copy(g_ui.output[idx], UI_OUTPUT_LEN, msg);
}

static void ui_sync_camera_to_host(void) {
	rbx_camera_t *cam = rbx_wasm_host_camera();
	float cp = ui_cosf(g_ui.cam_pitch);
	float sp = ui_sinf(g_ui.cam_pitch);
	float cy = ui_cosf(g_ui.cam_yaw);
	float sy = ui_sinf(g_ui.cam_yaw);

	cam->cframe.pos.x = g_ui.cam_target_x + g_ui.cam_dist * cp * sy;
	cam->cframe.pos.y = g_ui.cam_target_y + g_ui.cam_dist * sp;
	cam->cframe.pos.z = g_ui.cam_target_z + g_ui.cam_dist * cp * cy;
	rbx_wasm_host_sync_camera();
}

static void ui_sync_counts(void) {
	rbx_wasm_host_set_scene_counts(SERVICE_COUNT + g_ui.part_count, g_ui.part_count);
}

static const RbxServiceDef *ui_find_service(uint32_t id) {
	for (uint32_t i = 0u; i < SERVICE_COUNT; ++i) {
		if (k_services[i].id == id) {
			return &k_services[i];
		}
	}
	return NULL;
}

static RbxScenePart *ui_find_part(uint32_t id) {
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		if (g_ui.parts[i].id == id) {
			return &g_ui.parts[i];
		}
	}
	return NULL;
}

static void ui_snapshot_capture(RbxSceneSnapshot *dst) {
	dst->part_count = g_ui.part_count;
	dst->next_part_id = g_ui.next_part_id;
	dst->selected_id = g_ui.selected_id;
	uint32_t sc = g_ui.selected_id_count;
	if (sc > UI_MAX_PARTS) sc = UI_MAX_PARTS;
	dst->selected_id_count = sc;
	for (uint32_t i = 0u; i < sc; ++i) {
		dst->selected_ids[i] = g_ui.selected_ids[i];
	}
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		dst->parts[i] = g_ui.parts[i];
	}
}

static void ui_snapshot_restore(const RbxSceneSnapshot *src) {
	g_ui.part_count = src->part_count;
	g_ui.next_part_id = src->next_part_id;
	if (src->selected_id_count > 0u) {
		uint32_t sc = src->selected_id_count;
		if (sc > UI_MAX_PARTS) sc = UI_MAX_PARTS;
		g_ui.selected_id_count = sc;
		for (uint32_t i = 0u; i < sc; ++i) {
			g_ui.selected_ids[i] = src->selected_ids[i];
		}
		g_ui.selected_id = src->selected_id ? src->selected_id : g_ui.selected_ids[0];
	} else {
		ui_set_selected_single(src->selected_id);
	}
	for (uint32_t i = 0u; i < src->part_count; ++i) {
		g_ui.parts[i] = src->parts[i];
	}
	ui_sync_counts();
}

static void ui_undo_clear(void) {
	g_ui.undo_head = 0u;
	g_ui.undo_count = 0u;
	g_ui.redo_head = 0u;
	g_ui.redo_count = 0u;
	g_ui.undo_batch_depth = 0u;
	g_ui.undo_batch_pushed = 0u;
}

static void ui_push_undo(void) {
	/* Keep compound operations (insert plus reparent loops) to one undo entry per user action. */
	if (g_ui.undo_batch_depth > 0u) {
		if (g_ui.undo_batch_pushed) {
			g_ui.dirty = 1u;
			return;
		}
		g_ui.undo_batch_pushed = 1u;
	}
	uint32_t slot = (g_ui.undo_head + g_ui.undo_count) % UI_UNDO_CAP;
	if (g_ui.undo_count == UI_UNDO_CAP) {
		slot = g_ui.undo_head;
		g_ui.undo_head = (g_ui.undo_head + 1u) % UI_UNDO_CAP;
	} else {
		g_ui.undo_count++;
	}
	ui_snapshot_capture(&g_undo_stack[slot]);
	g_ui.redo_head = 0u;
	g_ui.redo_count = 0u;
	g_ui.dirty = 1u;
}

static uint32_t ui_do_undo(void) {
	g_ui.undo_batch_depth = 0u;
	g_ui.undo_batch_pushed = 0u;
	if (g_ui.undo_count == 0u) {
		return 0u;
	}
	/* Push current state onto redo stack. */
	uint32_t rslot = (g_ui.redo_head + g_ui.redo_count) % UI_UNDO_CAP;
	if (g_ui.redo_count == UI_UNDO_CAP) {
		rslot = g_ui.redo_head;
		g_ui.redo_head = (g_ui.redo_head + 1u) % UI_UNDO_CAP;
	} else {
		g_ui.redo_count++;
	}
	ui_snapshot_capture(&g_redo_stack[rslot]);

	/* Pop top of undo stack. */
	g_ui.undo_count--;
	uint32_t uslot = (g_ui.undo_head + g_ui.undo_count) % UI_UNDO_CAP;
	ui_snapshot_restore(&g_undo_stack[uslot]);
	g_ui.dirty = 1u;
	return 1u;
}

static uint32_t ui_do_redo(void) {
	g_ui.undo_batch_depth = 0u;
	g_ui.undo_batch_pushed = 0u;
	if (g_ui.redo_count == 0u) {
		return 0u;
	}
	/* Push current state back onto undo stack (without clearing redo). */
	uint32_t uslot = (g_ui.undo_head + g_ui.undo_count) % UI_UNDO_CAP;
	if (g_ui.undo_count == UI_UNDO_CAP) {
		uslot = g_ui.undo_head;
		g_ui.undo_head = (g_ui.undo_head + 1u) % UI_UNDO_CAP;
	} else {
		g_ui.undo_count++;
	}
	ui_snapshot_capture(&g_undo_stack[uslot]);

	/* Pop top of redo stack. */
	g_ui.redo_count--;
	uint32_t rslot = (g_ui.redo_head + g_ui.redo_count) % UI_UNDO_CAP;
	ui_snapshot_restore(&g_redo_stack[rslot]);
	g_ui.dirty = 1u;
	return 1u;
}

static uint32_t ui_add_node_full(uint32_t parent_id, const char *name, const char *class_name, float x, float y,
                                 float z, float sx, float sy, float sz, uint8_t r, uint8_t g, uint8_t b,
                                 float transparency, uint8_t anchored, uint8_t can_collide, const char *asset_id) {
	if (g_ui.part_count >= UI_MAX_PARTS) {
		return 0u;
	}
	RbxScenePart *p = &g_ui.parts[g_ui.part_count++];
	p->id = g_ui.next_part_id++;
	p->parent_id = parent_id ? parent_id : ID_WORKSPACE;
	ui_copy(p->name, UI_PART_NAME_LEN, name ? name : "Part");
	ui_copy(p->class_name, UI_PART_CLASS_LEN, class_name ? class_name : "Part");
	ui_copy(p->material, UI_PART_MAT_LEN, "Plastic");
	p->x = x;
	p->y = y;
	p->z = z;
	p->sx = sx;
	p->sy = sy;
	p->sz = sz;
	p->rx = 0.0f;
	p->ry = 0.0f;
	p->rz = 0.0f;
	p->pox = 0.0f;
	p->poy = 0.0f;
	p->poz = 0.0f;
	p->r = r;
	p->g = g;
	p->b = b;
	p->transparency = ui_clampf(transparency, 0.0f, 1.0f);
	p->reflectance = 0.0f;
	p->anchored = anchored ? 1u : 0u;
	p->can_collide = can_collide ? 1u : 0u;
	p->locked = 0u;
	p->face_idx = 0u;
	p->cast_shadow = 1u;
	p->massless = 0u;
	p->shape_idx = ui_default_shape_for_class(p->class_name);
	p->archivable = 1u;
	p->can_touch = 1u;
	p->can_query = 1u;
	p->top_surface = 0u;
	p->bottom_surface = 0u;
	p->front_surface = 0u;
	p->back_surface = 0u;
	p->left_surface = 0u;
	p->right_surface = 0u;
	ui_copy(p->collision_group, UI_PART_CGROUP_LEN, "Default");
	p->material_variant[0] = '\0';
	p->tags[0] = '\0';
	ui_copy(p->asset_id, UI_PART_ASSET_LEN, asset_id ? asset_id : "");
	ui_sync_counts();
	return p->id;
}

static uint32_t ui_add_part(const char *name, const char *class_name, float x, float y, float z, float sx, float sy,
                            float sz, uint8_t r, uint8_t g, uint8_t b, uint8_t anchored, uint8_t can_collide) {
	uint32_t pid = ui_add_node_full(ID_WORKSPACE, name, class_name, x, y, z, sx, sy, sz, r, g, b, 0.0f, anchored,
	                                can_collide, "");
	if (!pid) {
		ui_log("Part limit reached (4096).");
	}
	return pid;
}

static const char *ui_icon_for_class(const char *cls) {
	if (!cls) return "part";
	if (ui_is_valid_insert_service(cls)) return "service";
	if (strcmp(cls, "SpawnLocation") == 0) return "spawn";
	if (strcmp(cls, "Model") == 0) return "model";
	if (strcmp(cls, "Folder") == 0) return "folder";
	if (strcmp(cls, "Script") == 0) return "script";
	if (strcmp(cls, "LocalScript") == 0) return "localscript";
	if (strcmp(cls, "ModuleScript") == 0) return "modulescript";
	if (strcmp(cls, "Sound") == 0 || strcmp(cls, "SoundGroup") == 0 || strcmp(cls, "AudioListener") == 0 ||
	    strcmp(cls, "AudioPlayer") == 0 || strcmp(cls, "AudioEmitter") == 0 || strcmp(cls, "AudioDeviceInput") == 0 ||
	    strcmp(cls, "AudioDeviceOutput") == 0 || strcmp(cls, "AudioFader") == 0 || strcmp(cls, "AudioFilter") == 0 ||
	    strcmp(cls, "AudioLimiter") == 0 || strcmp(cls, "AudioEqualizer") == 0 || strcmp(cls, "AudioCompressor") == 0 ||
	    strcmp(cls, "AudioReverb") == 0 || strcmp(cls, "AudioChorus") == 0 || strcmp(cls, "AudioDistortion") == 0 ||
	    strcmp(cls, "AudioEcho") == 0 || strcmp(cls, "AudioFlanger") == 0 || strcmp(cls, "AudioPitchShifter") == 0 ||
	    strcmp(cls, "AudioAnalyzer") == 0 || strcmp(cls, "AudioChannelSplitter") == 0 ||
	    strcmp(cls, "AudioChannelMixer") == 0 || strcmp(cls, "AudioWindSynthesizer") == 0 ||
	    strcmp(cls, "AudioGate") == 0 || strcmp(cls, "AudioRecorder") == 0 || strcmp(cls, "AudioTextToSpeech") == 0 ||
	    strcmp(cls, "AudioSpeechToText") == 0)
		return "sound";
	if (strcmp(cls, "Decal") == 0 || strcmp(cls, "Texture") == 0) return "decal";
	if (strcmp(cls, "Tool") == 0 || strcmp(cls, "Accessory") == 0) return "tool";
	if (strcmp(cls, "Humanoid") == 0) return "humanoid";
	if (strcmp(cls, "Attachment") == 0 || strcmp(cls, "Bone") == 0) return "attachment";
	if (ui_is_joint_class(cls) || strcmp(cls, "LinearVelocity") == 0 || strcmp(cls, "AngularVelocity") == 0 ||
	    strcmp(cls, "VectorForce") == 0 || strcmp(cls, "Torque") == 0)
		return "constraint";
	if (strcmp(cls, "PointLight") == 0 || strcmp(cls, "SpotLight") == 0 || strcmp(cls, "SurfaceLight") == 0)
		return "light";
	if (strcmp(cls, "Sky") == 0 || strcmp(cls, "Clouds") == 0 || strcmp(cls, "Atmosphere") == 0 ||
	    strcmp(cls, "BloomEffect") == 0 || strcmp(cls, "ColorCorrectionEffect") == 0 ||
	    strcmp(cls, "ColorGradingEffect") == 0 || strcmp(cls, "DepthOfFieldEffect") == 0 ||
	    strcmp(cls, "SunRaysEffect") == 0 || strcmp(cls, "BlurEffect") == 0)
		return "lighting";
	if (strcmp(cls, "ParticleEmitter") == 0 || strcmp(cls, "Fire") == 0 || strcmp(cls, "Smoke") == 0 ||
	    strcmp(cls, "Sparkles") == 0 || strcmp(cls, "Beam") == 0 || strcmp(cls, "Trail") == 0 ||
	    strcmp(cls, "Highlight") == 0)
		return "effect";
	if (strcmp(cls, "RemoteEvent") == 0 || strcmp(cls, "UnreliableRemoteEvent") == 0 ||
	    strcmp(cls, "RemoteFunction") == 0 || strcmp(cls, "BindableEvent") == 0 ||
	    strcmp(cls, "BindableFunction") == 0)
		return "remote";
	if (strcmp(cls, "BoolValue") == 0 || strcmp(cls, "IntValue") == 0 || strcmp(cls, "NumberValue") == 0 ||
	    strcmp(cls, "StringValue") == 0 || strcmp(cls, "ObjectValue") == 0)
		return "value";
	if (strcmp(cls, "ScreenGui") == 0 || strcmp(cls, "BillboardGui") == 0 || strcmp(cls, "SurfaceGui") == 0 ||
	    strcmp(cls, "Frame") == 0 || strcmp(cls, "ScrollingFrame") == 0 || strcmp(cls, "CanvasGroup") == 0 ||
	    strcmp(cls, "ViewportFrame") == 0 || strcmp(cls, "TextLabel") == 0 || strcmp(cls, "TextButton") == 0 ||
	    strcmp(cls, "TextBox") == 0 || strcmp(cls, "ImageLabel") == 0 || strcmp(cls, "ImageButton") == 0)
		return "gui";
	return "part";
}

void rbx_ui_driver_clear_scene(void);

static void ui_build_template_scene(uint32_t tmpl_id) {
	rbx_ui_driver_clear_scene();
	if (tmpl_id >= 2u) {
		/* Real Roblox templates load their RBXL via fetchAndLoadPlaceAsset;
		 * keep the scene cleanly cleared instead of seeding placeholder parts. */
		ui_sync_counts();
		return;
	}

	/* Stock Baseplate (0) and Classic Baseplate (1) */
	uint8_t br = 100u, bg = 103u, bb = 108u;
	float bsx = 2048.0f, bsy = 16.0f, bsz = 2048.0f;
	if (tmpl_id == 1u) {
		br = 163u;
		bg = 162u;
		bb = 165u;
		bsx = 512.0f;
		bsy = 20.0f;
		bsz = 512.0f;
	}

	(void)ui_add_part("Baseplate", "Part", 0.0f, -bsy * 0.5f, 0.0f, bsx, bsy, bsz, br, bg, bb, 1u, 1u);
	uint32_t spawn_id = ui_add_part("SpawnLocation", "SpawnLocation", 0.0f, 0.5f, 0.0f, 12.0f, 1.0f, 12.0f, 200u, 202u,
	                                206u, 1u, 1u);
	ui_set_selected_single(spawn_id ? spawn_id : ID_WORKSPACE);
	ui_sync_counts();
}

static void ui_open_place_common(const char *title, const char *recent_name) {
	ui_copy(g_ui.place_title, UI_TITLE_LEN, title);
	ui_copy(g_ui.game_settings.name, UI_GAME_NAME_LEN, title);
	snprintf(rbx_wasm_host_title(), UI_TITLE_LEN, "%s - Roblox Studio", title);
	g_ui.screen = 1u;
	g_ui.file_menu_open = 0u;
	g_ui.account_menu_open = 0u;
	g_ui.active_modal[0] = '\0';
	g_ui.context_menu.open = 0u;
	g_ui.context_menu.target[0] = '\0';
	g_ui.dirty = 0u;
	rbx_wasm_host_set_run_state(0u);
	rbx_rbxm_reset_skybox();
	ui_undo_clear();
	g_ui.cam_yaw = 0.55f;
	g_ui.cam_pitch = 0.42f;
	g_ui.cam_dist = 42.0f;
	g_ui.cam_target_x = 0.0f;
	g_ui.cam_target_y = 2.0f;
	g_ui.cam_target_z = 0.0f;
	ui_sync_camera_to_host();

	char rbxl_path[160];
	snprintf(rbxl_path, sizeof(rbxl_path), "%s.rbxl", recent_name ? recent_name : title);
	(void)rbx_ribbon_mw_update_recent_file(rbx_wasm_host_ribbon(), rbxl_path, 1);

	char log_buf[UI_OUTPUT_LEN];
	snprintf(log_buf, sizeof(log_buf), "  -  Edit");
	ui_log(log_buf);
}

/* ---- JSON writer with strict escaping ---- */
typedef struct JsonBuf {
	char *buf;
	size_t cap;
	size_t pos;
	uint32_t overflow;
} JsonBuf;

static void jb_char(JsonBuf *jb, char c) {
	if (jb->pos + 1u < jb->cap) {
		jb->buf[jb->pos++] = c;
	} else {
		jb->overflow = 1u;
	}
}

static void jb_raw(JsonBuf *jb, const char *s) {
	if (!s) return;
	while (*s != '\0') {
		jb_char(jb, *s++);
	}
}

static void jb_str(JsonBuf *jb, const char *s) {
	jb_char(jb, '"');
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
			unsigned char c = *p;
			if (c == '"') {
				jb_raw(jb, "\\\"");
			} else if (c == '\\') {
				jb_raw(jb, "\\\\");
			} else if (c == '\b') {
				jb_raw(jb, "\\b");
			} else if (c == '\f') {
				jb_raw(jb, "\\f");
			} else if (c == '\n') {
				jb_raw(jb, "\\n");
			} else if (c == '\r') {
				jb_raw(jb, "\\r");
			} else if (c == '\t') {
				jb_raw(jb, "\\t");
			} else if (c < 0x20u) {
				static const char hex[] = "0123456789abcdef";
				jb_raw(jb, "\\u00");
				jb_char(jb, hex[(c >> 4) & 0xfu]);
				jb_char(jb, hex[c & 0xfu]);
			} else {
				jb_char(jb, (char)c);
			}
		}
	}
	jb_char(jb, '"');
}

static void jb_uint(JsonBuf *jb, uint32_t v) {
	char tmp[16];
	snprintf(tmp, sizeof(tmp), "%u", v);
	jb_raw(jb, tmp);
}

static void jb_bool(JsonBuf *jb, uint32_t v) {
	jb_raw(jb, v ? "true" : "false");
}

static void ui_fmt_float(char *buf, size_t cap, float v, int decimals);

static void jb_float(JsonBuf *jb, float v) {
	char tmp[32];
	ui_fmt_float(tmp, sizeof(tmp), v, 2);
	jb_raw(jb, tmp);
}

static const char *sys_label_for_action(const char *action) {
	if (!action) return "";
	if (strcmp(action, "fileNewAction") == 0) return "New";
	if (strcmp(action, "fileOpenAction") == 0) return "Open from File...";
	if (strcmp(action, "fileOpenRecentAction") == 0) return "Open Recent";
	if (strcmp(action, "placeCloseAction") == 0) return "Close Place";
	if (strcmp(action, "fileSaveAction") == 0) return "Save to File";
	if (strcmp(action, "fileSaveAsAction") == 0) return "Save to File As...";
	if (strcmp(action, "savePlaceToRobloxAction") == 0) return "Save to Roblox";
	if (strcmp(action, "savePlaceToRobloxAsAction") == 0) return "Save to Roblox As...";
	if (strcmp(action, "publishToRobloxAction") == 0) return "Publish to Roblox";
	if (strcmp(action, "publishToRobloxAsAction") == 0) return "Publish to Roblox As...";
	if (strcmp(action, "downloadPlaceCopyAction") == 0) return "Download a Copy";
	if (strcmp(action, "Advanced") == 0) return "Advanced";
	if (strcmp(action, "fileOpenAutoSavesAction") == 0) return "Open Auto-Saves";
	if (strcmp(action, "exportPlaceAction") == 0) return "Export as .obj...";
	if (strcmp(action, "shortcutHelpAction") == 0) return "Customize Shortcuts...";
	if (strcmp(action, "managePluginsAction") == 0) return "Manage Plugins";
	if (strcmp(action, "flagEditorAction") == 0) return "Fast Flag Editor";
	if (strcmp(action, "gameSettingsAction") == 0) return "Game Settings";
	if (strcmp(action, "settingsAction") == 0) return "Studio Settings";
	return action;
}

static uint32_t btn_is_active(uint8_t kind) {
	switch (kind) {
	case 1u:
		return rbx_studio_wasm_get_collision_check();
	case 2u:
		return rbx_studio_wasm_get_joint_creation();
	case 3u:
		return g_ui.dock_explorer;
	case 4u:
		return g_ui.dock_properties;
	case 5u:
		return g_ui.dock_output;
	case 6u:
		return g_ui.dock_command_bar;
	case 7u:
		return (rbx_studio_wasm_get_run_state() == 1u) ? 1u : 0u;
	case 8u:
		return (strcmp(g_ui.studio_settings[12], "true") == 0) ? 1u : 0u;
	case 9u:
		return (strcmp(g_ui.studio_settings[11], "true") == 0) ? 1u : 0u;
	case 10u:
		return (strcmp(g_ui.studio_settings[1], "true") == 0) ? 1u : 0u;
	case 11u:
		return (strcmp(g_ui.studio_settings[2], "true") == 0) ? 1u : 0u;
	case 12u:
		return (strcmp(g_ui.studio_settings[13], "true") == 0) ? 1u : 0u;
	case 13u:
		return (strcmp(g_ui.studio_settings[14], "true") == 0) ? 1u : 0u;
	case 14u:
		return (strcmp(g_ui.studio_settings[15], "true") == 0) ? 1u : 0u;
	case 15u:
		return (strcmp(g_ui.studio_settings[16], "true") == 0) ? 1u : 0u;
	case 16u:
		return (strcmp(g_ui.studio_settings[17], "true") == 0) ? 1u : 0u;
	case 17u:
		return (strcmp(g_ui.studio_settings[18], "true") == 0) ? 1u : 0u;
	case 18u:
		return (strcmp(g_ui.studio_settings[19], "true") == 0) ? 1u : 0u;
	case 19u:
		return (strcmp(g_ui.studio_settings[20], "true") == 0) ? 1u : 0u;
	case 20u:
		return (strcmp(g_ui.studio_settings[21], "true") == 0) ? 1u : 0u;
	case 21u:
		return (strcmp(g_ui.studio_settings[23], "true") == 0) ? 1u : 0u;
	case 22u:
		return (strcmp(g_ui.studio_settings[24], "true") == 0) ? 1u : 0u;
	case 23u:
		return (strcmp(g_ui.studio_settings[25], "true") == 0) ? 1u : 0u;
	default:
		return 0u;
	}
}

static float ui_material_density(const char *mat) {
	if (!mat || mat[0] == '\0') return 0.70f;
	if (strcmp(mat, "Wood") == 0 || strcmp(mat, "WoodPlanks") == 0) return 0.35f;
	if (strcmp(mat, "Ice") == 0 || strcmp(mat, "Glacier") == 0) return 0.92f;
	if (strcmp(mat, "Water") == 0) return 1.00f;
	if (strcmp(mat, "Brick") == 0) return 2.00f;
	if (strcmp(mat, "Glass") == 0 || strcmp(mat, "Slate") == 0 || strcmp(mat, "Cobblestone") == 0 ||
	    strcmp(mat, "Marble") == 0 || strcmp(mat, "Sand") == 0 || strcmp(mat, "Basalt") == 0 ||
	    strcmp(mat, "Limestone") == 0) {
		return 2.40f;
	}
	if (strcmp(mat, "Concrete") == 0 || strcmp(mat, "Granite") == 0) return 2.50f;
	if (strcmp(mat, "Metal") == 0 || strcmp(mat, "CorrodedMetal") == 0 || strcmp(mat, "DiamondPlate") == 0 ||
	    strcmp(mat, "Foil") == 0) {
		return 7.85f;
	}
	return 0.70f;
}

static float ui_part_mass(const RbxScenePart *p) {
	if (!p || p->massless) return 0.0f;
	float vol = p->sx * p->sy * p->sz;
	if (p->shape_idx == 1u) {
		vol *= 0.5235988f; /* Ball: pi/6 */
	} else if (p->shape_idx == 2u) {
		vol *= 0.7853982f; /* Cylinder: pi/4 */
	} else if (p->shape_idx == 3u) {
		vol *= 0.5f; /* Wedge */
	} else if (p->shape_idx == 4u) {
		vol *= (1.0f / 3.0f); /* CornerWedge */
	} else if (p->shape_idx == 5u) {
		/* Capsule inscribed in (sx, sy, sz): cylinder + two hemisphere caps along longest axis */
		float ax = p->sx, ay = p->sy, az = p->sz;
		float longest = ax, d1 = ay, d2 = az;
		if (ay > longest) {
			longest = ay;
			d1 = ax;
			d2 = az;
		}
		if (az > longest) {
			longest = az;
			d1 = ax;
			d2 = ay;
		}
		float d = (d1 < d2) ? d1 : d2;
		float h = (longest > d) ? (longest - d) : 0.0f;
		vol = 0.7853982f * d * d * h + 0.5235988f * d * d * d;
	}
	return vol * ui_material_density(p->material);
}

static int ui_str_eq_n(const char *a, const char *b, size_t n) {
	for (size_t i = 0u; i < n; ++i) {
		if (a[i] != b[i]) return 0;
	}
	return 1;
}

static uint32_t ui_parse_brickcolor(const char *raw, uint8_t *r, uint8_t *g, uint8_t *b) {
	static const struct {
		const char *name;
		uint8_t r, g, b;
	} k_bc[] = {
	    {"White", 242u, 243u, 243u},
	    {"Institutional white", 248u, 248u, 248u},
	    {"Light stone grey", 229u, 228u, 223u},
	    {"Medium stone grey", 163u, 162u, 165u},
	    {"Dark stone grey", 99u, 95u, 98u},
	    {"Smoky grey", 91u, 93u, 105u},
	    {"Black", 27u, 42u, 53u},
	    {"Really black", 17u, 17u, 17u},
	    {"Bright red", 196u, 40u, 28u},
	    {"Really red", 255u, 0u, 0u},
	    {"Bright blue", 13u, 105u, 172u},
	    {"Really blue", 0u, 0u, 255u},
	    {"Cyan", 4u, 175u, 236u},
	    {"Bright green", 75u, 151u, 75u},
	    {"Lime green", 0u, 255u, 0u},
	    {"Bright yellow", 245u, 205u, 48u},
	    {"New Yeller", 255u, 255u, 0u},
	    {"Bright orange", 218u, 133u, 65u},
	    {"Neon orange", 213u, 115u, 61u},
	    {"Bright violet", 107u, 50u, 124u},
	};
	if (!raw) return 0u;
	const char *s = ui_skip_ws(raw);
	size_t n = strlen(s);
	while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t')) n--;
	for (uint32_t i = 0u; i < (uint32_t)(sizeof(k_bc) / sizeof(k_bc[0])); ++i) {
		if (strlen(k_bc[i].name) == n && ui_str_eq_n(k_bc[i].name, s, n)) {
			*r = k_bc[i].r;
			*g = k_bc[i].g;
			*b = k_bc[i].b;
			return 1u;
		}
	}
	return 0u;
}

static void ui_tag_add(char *dst, size_t cap, const char *raw) {
	if (!dst || !raw || cap == 0u) return;
	const char *s = ui_skip_ws(raw);
	size_t slen = strlen(s);
	while (slen > 0u && (s[slen - 1u] == ' ' || s[slen - 1u] == '\t' || s[slen - 1u] == ',')) slen--;
	if (slen == 0u) return;
	/* Skip if already present as exact token */
	const char *p = dst;
	while (*p != '\0') {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (*p == '\0') break;
		const char *start = p;
		while (*p != '\0' && *p != ',') p++;
		size_t tlen = (size_t)(p - start);
		while (tlen > 0u && (start[tlen - 1u] == ' ' || start[tlen - 1u] == '\t')) tlen--;
		if (tlen == slen && ui_str_eq_n(start, s, slen)) return;
	}
	size_t cur = strlen(dst);
	size_t need = (cur > 0u ? 1u : 0u) + slen;
	if (cur + need + 1u > cap) return;
	if (cur > 0u) dst[cur++] = ',';
	for (size_t i = 0u; i < slen; ++i) dst[cur + i] = s[i];
	dst[cur + slen] = '\0';
}

static void ui_tag_remove(char *dst, size_t cap, const char *raw) {
	if (!dst || !raw || cap == 0u) return;
	const char *s = ui_skip_ws(raw);
	size_t slen = strlen(s);
	while (slen > 0u && (s[slen - 1u] == ' ' || s[slen - 1u] == '\t' || s[slen - 1u] == ',')) slen--;
	if (slen == 0u) return;
	char tmp[UI_PART_TAGS_LEN];
	size_t out = 0u;
	const char *p = dst;
	while (*p != '\0') {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (*p == '\0') break;
		const char *start = p;
		while (*p != '\0' && *p != ',') p++;
		size_t tlen = (size_t)(p - start);
		while (tlen > 0u && (start[tlen - 1u] == ' ' || start[tlen - 1u] == '\t')) tlen--;
		if (tlen == 0u || (tlen == slen && ui_str_eq_n(start, s, slen))) continue;
		size_t need = (out > 0u ? 1u : 0u) + tlen;
		if (out + need + 1u > sizeof(tmp)) break;
		if (out > 0u) tmp[out++] = ',';
		for (size_t i = 0u; i < tlen; ++i) tmp[out + i] = start[i];
		out += tlen;
	}
	tmp[out] = '\0';
	ui_copy(dst, cap, tmp);
}

static void jb_emit_tags_array(JsonBuf *jb, const char *tags) {
	jb_char(jb, '[');
	if (tags && tags[0] != '\0') {
		const char *p = tags;
		uint32_t first = 1u;
		while (*p != '\0') {
			while (*p == ',' || *p == ' ' || *p == '\t') p++;
			if (*p == '\0') break;
			const char *start = p;
			while (*p != '\0' && *p != ',') p++;
			size_t tlen = (size_t)(p - start);
			while (tlen > 0u && (start[tlen - 1u] == ' ' || start[tlen - 1u] == '\t')) tlen--;
			if (tlen == 0u || tlen >= UI_PART_TAGS_LEN) continue;
			char tok[UI_PART_TAGS_LEN];
			for (size_t i = 0u; i < tlen; ++i) tok[i] = start[i];
			tok[tlen] = '\0';
			if (!first) jb_char(jb, ',');
			first = 0u;
			jb_str(jb, tok);
		}
	}
	jb_char(jb, ']');
}

static void jb_emit_prop(JsonBuf *jb, uint32_t *first, const char *name, const char *val) {
	if (!*first) jb_char(jb, ',');
	*first = 0u;
	jb_raw(jb, "{\"name\":");
	jb_str(jb, name);
	jb_raw(jb, ",\"value\":");
	jb_str(jb, val);
	jb_char(jb, '}');
}

/* ---- Internal init (called from rbx_studio_wasm_init) ---- */
static void ui_init_defaults(void) {
	g_ui.active_modal[0] = '\0';
	g_ui.context_menu.open = 0u;
	g_ui.context_menu.target[0] = '\0';
	g_ui.context_menu.x = 0;
	g_ui.context_menu.y = 0;
	g_ui.context_menu.target_id = 0u;
	g_ui.dirty = 0u;
	rbx_wasm_host_set_run_state(0u);
	rbx_rbxm_reset_skybox();
	ui_undo_clear();

	for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
		ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, k_studio_settings[i].default_val);
	}
	for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
		g_ui.beta_features[i] = k_beta_features[i].default_enabled;
	}
	for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
		g_ui.plugins_enabled[i] = k_plugins[i].default_enabled;
		g_ui.plugins_perms[i] = UI_PLUGIN_PERM_SCRIPT_INJECTION;
		g_ui.plugins_uninstalled[i] = 0u;
	}
	g_ui.custom_shortcut_count = 0u;
	g_ui.clipboard_count = 0u;
	ui_copy(g_ui.game_settings.name, UI_GAME_NAME_LEN, "Untitled Experience");
	ui_copy(g_ui.game_settings.description, UI_GAME_DESC_LEN, "");
	ui_copy(g_ui.game_settings.genre, sizeof(g_ui.game_settings.genre), "All");
	ui_copy(g_ui.game_settings.avatar_type, sizeof(g_ui.game_settings.avatar_type), "R15");
	ui_copy(g_ui.game_settings.avatar_collision, sizeof(g_ui.game_settings.avatar_collision), "OuterBox");
	ui_copy(g_ui.game_settings.avatar_animation, sizeof(g_ui.game_settings.avatar_animation), "Standard");
	ui_copy(g_ui.game_settings.playability, sizeof(g_ui.game_settings.playability), "Private");
	g_ui.game_settings.max_players = 50u;
	g_ui.game_settings.gravity = 196.2f;
	g_ui.game_settings.walk_speed = 16.0f;
	g_ui.game_settings.jump_power = 50.0f;
	g_ui.game_settings.jump_height = 7.2f;
	g_ui.game_settings.max_slope_angle = 89.0f;
	g_ui.game_settings.use_jump_power = 1u;
	g_ui.game_settings.allow_private_servers = 1u;
	g_ui.game_settings.allow_copying = 0u;
	g_ui.game_settings.api_access = 1u;
	g_ui.game_settings.third_party_sales = 0u;
	g_ui.game_settings.third_party_teleports = 0u;
	g_ui.game_settings.http_enabled = 0u;
	g_ui.game_settings.team_create_enabled = 0u;
}

void rbx_ui_driver_init(void) {
	memset(&g_ui, 0, sizeof(g_ui));
	g_ui.initialized = 1u;
	g_ui.screen = 0u;       /* START_PAGE */
	g_ui.dark_theme = 0u;   /* light */
	g_ui.start_nav = 0u;    /* New */
	g_ui.start_subtab = 0u; /* All Templates */
	ui_copy(g_ui.user, UI_USER_LEN, "Creator");
	ui_copy(g_ui.place_title, UI_TITLE_LEN, "Roblox Studio");
	g_ui.dock_explorer = 1u;
	g_ui.dock_properties = 1u;
	g_ui.dock_output = 1u;
	g_ui.dock_command_bar = 1u;
	ui_set_selected_single(ID_WORKSPACE);
	g_ui.next_part_id = ID_PART_BASE;
	g_ui.cam_yaw = 0.55f;
	g_ui.cam_pitch = 0.42f;
	g_ui.cam_dist = 42.0f;
	g_ui.cam_target_y = 2.0f;
	ui_init_defaults();
	ui_sync_camera_to_host();
	ui_sync_counts();
}

static void ensure_init(void) {
	if (!rbx_wasm_host_is_initialized()) {
		(void)rbx_studio_wasm_init();
	} else if (!g_ui.initialized) {
		rbx_ui_driver_init();
	}
}

/* ---- Exported UI driver API ---- */
void rbx_studio_wasm_set_user(const char *username) {
	ensure_init();
	ui_copy(g_ui.user, UI_USER_LEN, (username && username[0] != '\0') ? username : "Creator");
}

void rbx_studio_wasm_clear_games(void) {
	ensure_init();
	g_ui.game_count = 0u;
}

static int ui_is_digits(const char *s) {
	if (!s || s[0] == '\0') return 0;
	for (size_t i = 0u; s[i] != '\0'; ++i) {
		if (s[i] < '0' || s[i] > '9') return 0;
	}
	return 1;
}

void rbx_studio_wasm_add_game_str(const char *place_id_str, const char *name, const char *desc) {
	ensure_init();
	uint64_t pid64 = 0u;
	const char *pid_src = (place_id_str && ui_is_digits(place_id_str)) ? place_id_str : "0";
	/* Strip leading zeros so render_ui_json never emits invalid JSON numbers like 001818. */
	while (pid_src[0] == '0' && pid_src[1] != '\0') pid_src++;
	for (size_t i = 0u; pid_src[i] != '\0'; ++i) {
		pid64 = pid64 * 10u + (uint64_t)(pid_src[i] - '0');
	}
	/* Upsert by place_id_str (when non-zero) so Start Page refreshes never duplicate cards. */
	if (strcmp(pid_src, "0") != 0) {
		for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
			if (strcmp(g_ui.games[i].place_id_str, pid_src) == 0) {
				ui_copy(g_ui.games[i].name, UI_GAME_NAME_LEN, name ? name : "Untitled Place");
				ui_copy(g_ui.games[i].desc, UI_GAME_DESC_LEN, desc ? desc : "");
				return;
			}
		}
	}
	if (g_ui.game_count >= UI_MAX_GAMES) {
		return;
	}
	RbxUiGame *g = &g_ui.games[g_ui.game_count++];
	g->place_id = (uint32_t)pid64;
	ui_copy(g->place_id_str, sizeof(g->place_id_str), pid_src);
	ui_copy(g->name, UI_GAME_NAME_LEN, name ? name : "Untitled Place");
	ui_copy(g->desc, UI_GAME_DESC_LEN, desc ? desc : "");
}

void rbx_studio_wasm_add_game(uint32_t place_id, const char *name, const char *desc) {
	char buf[24];
	snprintf(buf, sizeof(buf), "%u", place_id);
	rbx_studio_wasm_add_game_str(buf, name, desc);
}

void rbx_studio_wasm_camera_orbit(float dyaw, float dpitch) {
	ensure_init();
	g_ui.cam_yaw = ui_wrap_angle(g_ui.cam_yaw + dyaw);
	g_ui.cam_pitch = ui_clampf(g_ui.cam_pitch + dpitch, -1.35f, 1.35f);
	ui_sync_camera_to_host();
}

void rbx_studio_wasm_camera_move(float forward, float right, float up) {
	ensure_init();
	float sy = ui_sinf(g_ui.cam_yaw);
	float cy = ui_cosf(g_ui.cam_yaw);
	g_ui.cam_target_x += (-sy * forward) + (cy * right);
	g_ui.cam_target_z += (-cy * forward) + (-sy * right);
	g_ui.cam_target_y += up;
	ui_sync_camera_to_host();
}

void rbx_studio_wasm_camera_zoom(float delta) {
	ensure_init();
	g_ui.cam_dist = ui_clampf(g_ui.cam_dist + delta, 4.0f, 320.0f);
	ui_sync_camera_to_host();
}

static void ui_fmt_float(char *buf, size_t cap, float v, int decimals) {
	if (v != v) {
		ui_copy(buf, cap, "0");
		return;
	}
	if (v > 2000000000.0f) v = 2000000000.0f;
	if (v < -2000000000.0f) v = -2000000000.0f;
	int neg = 0;
	if (v < 0.0f) {
		neg = 1;
		v = -v;
	}
	int32_t scale = (decimals == 0) ? 1 : 100;
	int32_t whole = (int32_t)v;
	int32_t frac = (int32_t)((v - (float)whole) * (float)scale + 0.5f);
	if (frac >= scale) {
		whole += 1;
		frac -= scale;
	}
	if (decimals == 0) {
		if (neg && whole != 0)
			snprintf(buf, cap, "-%d", whole);
		else
			snprintf(buf, cap, "%d", whole);
	} else {
		int32_t d1 = frac / 10;
		int32_t d2 = frac % 10;
		if (neg && (whole != 0 || frac != 0))
			snprintf(buf, cap, "-%d.%d%d", whole, d1, d2);
		else
			snprintf(buf, cap, "%d.%d%d", whole, d1, d2);
	}
}

static void ui_fmt_vec3(char *buf, size_t cap, float x, float y, float z, int decimals) {
	char sx[24], sy[24], sz[24];
	ui_fmt_float(sx, sizeof(sx), x, decimals);
	ui_fmt_float(sy, sizeof(sy), y, decimals);
	ui_fmt_float(sz, sizeof(sz), z, decimals);
	snprintf(buf, cap, "%s, %s, %s", sx, sy, sz);
}

static uint32_t ui_is_container_class(const char *cls) {
	if (!cls) return 0u;
	return (strcmp(cls, "Model") == 0 || strcmp(cls, "Folder") == 0 || strcmp(cls, "Tool") == 0 ||
	        strcmp(cls, "Accessory") == 0 || strcmp(cls, "ScreenGui") == 0 || strcmp(cls, "BillboardGui") == 0 ||
	        strcmp(cls, "SurfaceGui") == 0 || strcmp(cls, "Frame") == 0 || strcmp(cls, "ScrollingFrame") == 0 ||
	        strcmp(cls, "CanvasGroup") == 0 || strcmp(cls, "ViewportFrame") == 0 || strcmp(cls, "Configuration") == 0 ||
	        strcmp(cls, "Actor") == 0 || strcmp(cls, "Team") == 0 || strcmp(cls, "WorldModel") == 0 ||
	        strcmp(cls, "SoundGroup") == 0 || strcmp(cls, "StyleSheet") == 0 || strcmp(cls, "Backpack") == 0 ||
	        strcmp(cls, "StarterGear") == 0)
	           ? 1u
	           : 0u;
}

static uint32_t ui_mark_selected_hierarchy(uint8_t *mark, uint32_t skip_root_services) {
	uint32_t any_marked = 0u;
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		mark[i] = 0u;
	}
	if (g_ui.selected_id_count > 0u && g_ui.selected_ids[0] == g_ui.selected_id) {
		for (uint32_t s = 0u; s < g_ui.selected_id_count; ++s) {
			uint32_t sid = g_ui.selected_ids[s];
			if (sid < ID_PART_BASE) continue;
			for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
				if (g_ui.parts[i].id == sid) {
					if (skip_root_services && g_ui.parts[i].parent_id == 0u) break;
					mark[i] = 1u;
					any_marked = 1u;
					break;
				}
			}
		}
	} else if (g_ui.selected_id >= ID_PART_BASE) {
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (g_ui.parts[i].id == g_ui.selected_id) {
				if (skip_root_services && g_ui.parts[i].parent_id == 0u) break;
				mark[i] = 1u;
				any_marked = 1u;
				break;
			}
		}
	}
	if (!any_marked) {
		return 0u;
	}
	/* Propagate down the hierarchy so children of selected Models/Folders are included. */
	uint32_t changed = 1u;
	while (changed) {
		changed = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (mark[i] || g_ui.parts[i].parent_id < ID_PART_BASE) continue;
			uint32_t pid = g_ui.parts[i].parent_id;
			for (uint32_t j = 0u; j < g_ui.part_count; ++j) {
				if (mark[j] && g_ui.parts[j].id == pid) {
					mark[i] = 1u;
					changed = 1u;
					break;
				}
			}
		}
	}
	return 1u;
}

static uint32_t ui_collect_selected_parts(uint32_t *out_ids, uint32_t cap) {
	uint32_t count = 0u;
	if (g_ui.selected_id_count > 0u && g_ui.selected_ids[0] == g_ui.selected_id) {
		for (uint32_t s = 0u; s < g_ui.selected_id_count && count < cap; ++s) {
			uint32_t sid = g_ui.selected_ids[s];
			if (sid < ID_PART_BASE || !ui_find_part(sid)) continue;
			uint32_t dup = 0u;
			for (uint32_t k = 0u; k < count; ++k) {
				if (out_ids[k] == sid) {
					dup = 1u;
					break;
				}
			}
			if (!dup) {
				out_ids[count++] = sid;
			}
		}
	} else if (g_ui.selected_id >= ID_PART_BASE && count < cap && ui_find_part(g_ui.selected_id)) {
		out_ids[count++] = g_ui.selected_id;
	}
	return count;
}

static uint32_t ui_has_selected_ancestor(uint32_t part_id, const uint32_t *sel_ids, uint32_t sel_count) {
	RbxScenePart *cur = ui_find_part(part_id);
	uint32_t guard = 0u;
	while (cur && cur->parent_id >= ID_PART_BASE && guard < UI_MAX_PARTS) {
		uint32_t pid = cur->parent_id;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			if (sel_ids[i] == pid) {
				return 1u;
			}
		}
		cur = ui_find_part(pid);
		guard++;
	}
	return 0u;
}

static uint32_t ui_group_selection_as(const char *container_class) {
	static uint32_t sel_ids[UI_MAX_PARTS];
	static uint32_t top_ids[UI_MAX_PARTS];
	uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
	if (sel_count == 0u || g_ui.part_count >= UI_MAX_PARTS) {
		return 0u;
	}
	uint32_t top_count = 0u;
	for (uint32_t i = 0u; i < sel_count; ++i) {
		const RbxScenePart *sp = ui_find_part(sel_ids[i]);
		if (!sp || sp->parent_id == 0u) continue; /* never group DataModel root services */
		if (!ui_has_selected_ancestor(sel_ids[i], sel_ids, sel_count)) {
			top_ids[top_count++] = sel_ids[i];
		}
	}
	if (top_count == 0u) {
		return 0u;
	}
	RbxScenePart *first = ui_find_part(top_ids[0]);
	uint32_t container_parent = (first && first->parent_id) ? first->parent_id : ID_WORKSPACE;
	float cx = 0.0f, cy = 0.0f, cz = 0.0f;
	uint32_t pos_count = 0u;
	for (uint32_t i = 0u; i < top_count; ++i) {
		const RbxScenePart *tp = ui_find_part(top_ids[i]);
		if (tp) {
			cx += tp->x;
			cy += tp->y;
			cz += tp->z;
			pos_count++;
		}
	}
	if (pos_count > 0u) {
		cx /= (float)pos_count;
		cy /= (float)pos_count;
		cz /= (float)pos_count;
	}
	ui_push_undo();
	uint32_t container_id = ui_add_node_full(container_parent, container_class, container_class, cx, cy, cz, 1.0f,
	                                         1.0f, 1.0f, 163u, 162u, 165u, 0.0f, 1u, 1u, "");
	if (!container_id) {
		return 0u;
	}
	for (uint32_t i = 0u; i < top_count; ++i) {
		RbxScenePart *p = ui_find_part(top_ids[i]);
		if (p && p->id != container_id) {
			p->parent_id = container_id;
		}
	}
	ui_set_selected_single(container_id);
	return 1u;
}

static uint32_t ui_paste_clipboard_into(uint32_t target_parent, uint32_t keep_original_parent) {
	if (g_ui.clipboard_count == 0u || g_ui.part_count >= UI_MAX_PARTS) {
		return 0u;
	}
	uint32_t to_paste = g_ui.clipboard_count;
	if (g_ui.part_count + to_paste > UI_MAX_PARTS) {
		to_paste = UI_MAX_PARTS - g_ui.part_count;
	}
	if (to_paste == 0u) {
		return 0u;
	}
	ui_push_undo();
	static uint32_t new_ids[UI_MAX_PARTS];
	static uint8_t is_root[UI_MAX_PARTS];
	for (uint32_t i = 0u; i < to_paste; ++i) {
		new_ids[i] = g_ui.next_part_id++;
		is_root[i] = 1u;
	}
	for (uint32_t i = 0u; i < to_paste; ++i) {
		RbxScenePart copy = g_clipboard_parts[i];
		copy.id = new_ids[i];
		uint32_t remapped_parent = target_parent;
		if (keep_original_parent) {
			uint32_t orig_p = g_clipboard_parts[i].parent_id;
			if (orig_p > 0u && orig_p < ID_PART_BASE && ui_find_service(orig_p)) {
				remapped_parent = orig_p;
			} else if (orig_p >= ID_PART_BASE && ui_find_part(orig_p)) {
				remapped_parent = orig_p;
			} else {
				remapped_parent = ID_WORKSPACE;
			}
		}
		for (uint32_t j = 0u; j < to_paste; ++j) {
			if (g_clipboard_parts[j].id == g_clipboard_parts[i].parent_id) {
				remapped_parent = new_ids[j];
				is_root[i] = 0u;
				break;
			}
		}
		copy.parent_id = remapped_parent;
		g_ui.parts[g_ui.part_count++] = copy;
	}
	g_ui.selected_id_count = 0u;
	for (uint32_t i = 0u; i < to_paste; ++i) {
		if (is_root[i] && g_ui.selected_id_count < UI_MAX_PARTS) {
			g_ui.selected_ids[g_ui.selected_id_count++] = new_ids[i];
		}
	}
	if (g_ui.selected_id_count == 0u) {
		g_ui.selected_ids[g_ui.selected_id_count++] = new_ids[0];
	}
	g_ui.selected_id = g_ui.selected_ids[0];
	ui_sync_counts();
	return 1u;
}

static float ui_wrap_deg360(float d) {
	while (d >= 360.0f) d -= 360.0f;
	while (d < 0.0f) d += 360.0f;
	return d;
}

static uint32_t ui_rotate_selected_axis(uint32_t axis, float delta_deg) {
	static uint32_t sel_ids[UI_MAX_PARTS];
	uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
	uint32_t valid = 0u;
	for (uint32_t i = 0u; i < sel_count; ++i) {
		const RbxScenePart *p = ui_find_part(sel_ids[i]);
		if (p && p->parent_id != 0u) valid++;
	}
	if (valid == 0u) {
		return 0u;
	}
	ui_push_undo();
	for (uint32_t i = 0u; i < sel_count; ++i) {
		RbxScenePart *p = ui_find_part(sel_ids[i]);
		if (!p || p->parent_id == 0u) continue;
		if (axis == 0u)
			p->rx = ui_wrap_deg360(p->rx + delta_deg);
		else if (axis == 1u)
			p->ry = ui_wrap_deg360(p->ry + delta_deg);
		else
			p->rz = ui_wrap_deg360(p->rz + delta_deg);
	}
	return 1u;
}

static uint32_t ui_open_modal(const char *name) {
	if (!name || name[0] == '\0') {
		g_ui.active_modal[0] = '\0';
		return 1u;
	}
	if (!ui_is_valid_modal(name)) {
		return 0u;
	}
	ui_copy(g_ui.active_modal, UI_MODAL_LEN, name);
	g_ui.file_menu_open = 0u;
	g_ui.account_menu_open = 0u;
	g_ui.context_menu.open = 0u;
	g_ui.context_menu.target[0] = '\0';
	return 1u;
}

static uint32_t ui_handle_verb(uint32_t id) {
	switch (id) {
	case 1u: { /* Copy selected part(s) and their descendants to clipboard */
		(void)rbx_studio_wasm_dispatch_verb(1u);
		static uint8_t copy_mark[UI_MAX_PARTS];
		if (!ui_mark_selected_hierarchy(copy_mark, 1u)) {
			return 0u;
		}
		uint32_t count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (copy_mark[i] && count < UI_MAX_PARTS) {
				g_clipboard_parts[count++] = g_ui.parts[i];
			}
		}
		g_ui.clipboard_count = count;
		return count > 0u ? 1u : 0u;
	}
	case 2u: { /* Cut selected part(s) and their descendants (1 undo snapshot) */
		(void)rbx_studio_wasm_dispatch_verb(2u);
		static uint8_t cut_mark[UI_MAX_PARTS];
		if (!ui_mark_selected_hierarchy(cut_mark, 1u)) {
			return 0u;
		}
		uint32_t count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (cut_mark[i] && count < UI_MAX_PARTS) {
				g_clipboard_parts[count++] = g_ui.parts[i];
			}
		}
		g_ui.clipboard_count = count;
		ui_push_undo();
		uint32_t write_idx = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (!cut_mark[i]) {
				if (write_idx != i) {
					g_ui.parts[write_idx] = g_ui.parts[i];
				}
				write_idx++;
			}
		}
		g_ui.part_count = write_idx;
		ui_set_selected_single((g_ui.part_count > 0u) ? g_ui.parts[g_ui.part_count - 1u].id : ID_WORKSPACE);
		ui_sync_counts();
		return 1u;
	}
	case 3u: { /* Insert Part */
		(void)rbx_studio_wasm_dispatch_verb(3u);
		ui_push_undo();
		uint32_t idx = g_ui.part_count;
		char name[UI_PART_NAME_LEN];
		snprintf(name, sizeof(name), "Part%u", g_ui.next_part_id - ID_PART_BASE + 1u);
		float px = (float)((int32_t)(idx % 6u) - 2) * 5.0f;
		float pz = (float)((int32_t)(idx / 6u) - 1) * 5.0f;
		float sx = 4.0f, sy = 1.0f, sz = 2.0f;
		uint32_t pid = ui_add_part(name, "Part", px, sy * 0.5f, pz, sx, sy, sz, 163u, 162u, 165u, 1u, 1u);
		if (pid) {
			ui_set_selected_single(pid);
		}
		return 1u;
	}
	case 4u: { /* Color (all selected non-service parts in 1 undo snapshot) */
		(void)rbx_studio_wasm_dispatch_verb(4u);
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) valid++;
		}
		if (valid > 0u) {
			ui_push_undo();
			g_ui.color_cycle = (g_ui.color_cycle + 1u) % 8u;
			uint8_t cr = k_part_palette[g_ui.color_cycle][0];
			uint8_t cg = k_part_palette[g_ui.color_cycle][1];
			uint8_t cb = k_part_palette[g_ui.color_cycle][2];
			for (uint32_t i = 0u; i < sel_count; ++i) {
				RbxScenePart *p = ui_find_part(sel_ids[i]);
				if (p && p->parent_id != 0u) {
					p->r = cr;
					p->g = cg;
					p->b = cb;
				}
			}
			g_current_brick_color = (int32_t)(194u + g_ui.color_cycle);
		}
		return 1u;
	}
	case 5u: /* Group selected parts into a new Model (1 undo snapshot) */
		return ui_group_selection_as("Model");
	case 6u: { /* Ungroup selected Model/Folder containers (1 undo snapshot) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		static uint8_t del_mark[UI_MAX_PARTS];
		static uint32_t ungrouped_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		if (sel_count == 0u) {
			return 0u;
		}
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			del_mark[i] = 0u;
		}
		uint32_t container_count = 0u;
		uint32_t fallback_parent = ID_WORKSPACE;
		for (uint32_t s = 0u; s < sel_count; ++s) {
			for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
				if (g_ui.parts[i].id == sel_ids[s]) {
					if (strcmp(g_ui.parts[i].class_name, "Model") == 0 ||
					    strcmp(g_ui.parts[i].class_name, "Folder") == 0) {
						if (container_count == 0u && g_ui.parts[i].parent_id > 0u) {
							fallback_parent = g_ui.parts[i].parent_id;
						}
						del_mark[i] = 1u;
						container_count++;
					}
					break;
				}
			}
		}
		if (container_count == 0u) {
			return 0u;
		}
		ui_push_undo();
		uint32_t ungrouped_count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (del_mark[i]) continue;
			uint32_t cur_parent = g_ui.parts[i].parent_id;
			uint32_t reparented = 0u;
			uint32_t guard = 0u;
			while (cur_parent >= ID_PART_BASE && guard < UI_MAX_PARTS) {
				uint32_t parent_deleted = 0u;
				uint32_t next_parent = ID_WORKSPACE;
				for (uint32_t j = 0u; j < g_ui.part_count; ++j) {
					if (g_ui.parts[j].id == cur_parent) {
						if (del_mark[j]) {
							parent_deleted = 1u;
							next_parent = g_ui.parts[j].parent_id ? g_ui.parts[j].parent_id : ID_WORKSPACE;
						}
						break;
					}
				}
				if (!parent_deleted) {
					break;
				}
				cur_parent = next_parent;
				reparented = 1u;
				guard++;
			}
			if (reparented) {
				g_ui.parts[i].parent_id = cur_parent;
				if (ungrouped_count < UI_MAX_PARTS) {
					ungrouped_ids[ungrouped_count++] = g_ui.parts[i].id;
				}
			}
		}
		uint32_t write_idx = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (!del_mark[i]) {
				if (write_idx != i) {
					g_ui.parts[write_idx] = g_ui.parts[i];
				}
				write_idx++;
			}
		}
		g_ui.part_count = write_idx;
		if (ungrouped_count > 0u) {
			g_ui.selected_id_count = ungrouped_count;
			for (uint32_t i = 0u; i < ungrouped_count; ++i) {
				g_ui.selected_ids[i] = ungrouped_ids[i];
			}
			g_ui.selected_id = g_ui.selected_ids[0];
		} else {
			ui_set_selected_single(fallback_parent);
		}
		ui_sync_counts();
		return 1u;
	}
	case 20u:
		g_ui.dock_explorer = g_ui.dock_explorer ? 0u : 1u;
		return 1u;
	case 21u:
		g_ui.dock_properties = g_ui.dock_properties ? 0u : 1u;
		return 1u;
	case 22u:
		g_ui.dock_output = g_ui.dock_output ? 0u : 1u;
		return 1u;
	case 23u:
		g_ui.dock_command_bar = g_ui.dock_command_bar ? 0u : 1u;
		return 1u;
	case 24u: { /* Play / Resume (toggles 0 <-> 1, or resumes 2 -> 1) */
		uint32_t cur = rbx_studio_wasm_get_run_state();
		uint32_t next = (cur == 1u) ? 0u : 1u;
		rbx_wasm_host_set_run_state(next);
		return 1u;
	}
	case 25u:
		rbx_wasm_host_set_run_state(0u);
		return 1u;
	case 26u: { /* Delete selected part(s) and their descendants */
		static uint8_t del_mark[UI_MAX_PARTS];
		if (!ui_mark_selected_hierarchy(del_mark, 1u)) {
			return 0u;
		}
		ui_push_undo();
		uint32_t write_idx = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (!del_mark[i]) {
				if (write_idx != i) {
					g_ui.parts[write_idx] = g_ui.parts[i];
				}
				write_idx++;
			}
		}
		g_ui.part_count = write_idx;
		ui_set_selected_single((g_ui.part_count > 0u) ? g_ui.parts[g_ui.part_count - 1u].id : ID_WORKSPACE);
		ui_sync_counts();
		return 1u;
	}
	case 27u: { /* Duplicate selected part(s) and their descendants in 1 undo snapshot */
		static uint8_t dup_mark[UI_MAX_PARTS];
		static uint32_t orig_idx[UI_MAX_PARTS];
		static uint32_t new_ids[UI_MAX_PARTS];
		static uint8_t is_root[UI_MAX_PARTS];
		if (!ui_mark_selected_hierarchy(dup_mark, 1u)) {
			return 0u;
		}
		uint32_t to_dup = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (dup_mark[i]) {
				orig_idx[to_dup++] = i;
			}
		}
		if (to_dup == 0u || g_ui.part_count + to_dup > UI_MAX_PARTS) {
			return 0u;
		}
		ui_push_undo();
		for (uint32_t i = 0u; i < to_dup; ++i) {
			new_ids[i] = g_ui.next_part_id++;
			is_root[i] = 1u;
		}
		for (uint32_t i = 0u; i < to_dup; ++i) {
			RbxScenePart copy = g_ui.parts[orig_idx[i]];
			uint32_t orig_parent = copy.parent_id;
			uint32_t remapped_parent = orig_parent;
			for (uint32_t j = 0u; j < to_dup; ++j) {
				if (g_ui.parts[orig_idx[j]].id == orig_parent) {
					remapped_parent = new_ids[j];
					is_root[i] = 0u;
					break;
				}
			}
			copy.id = new_ids[i];
			copy.parent_id = remapped_parent;
			if (is_root[i]) {
				char dup_name[UI_PART_NAME_LEN];
				snprintf(dup_name, sizeof(dup_name), "%s_Copy", g_ui.parts[orig_idx[i]].name);
				ui_copy(copy.name, UI_PART_NAME_LEN, dup_name);
			}
			copy.x += 4.0f;
			copy.z += 4.0f;
			g_ui.parts[g_ui.part_count++] = copy;
		}
		g_ui.selected_id_count = 0u;
		for (uint32_t i = 0u; i < to_dup; ++i) {
			if (is_root[i] && g_ui.selected_id_count < UI_MAX_PARTS) {
				g_ui.selected_ids[g_ui.selected_id_count++] = new_ids[i];
			}
		}
		if (g_ui.selected_id_count == 0u) {
			g_ui.selected_ids[g_ui.selected_id_count++] = new_ids[0];
		}
		g_ui.selected_id = g_ui.selected_ids[0];
		ui_sync_counts();
		return 1u;
	}
	case 28u: /* Undo */
		return ui_do_undo();
	case 29u: /* Redo */
		return ui_do_redo();
	case 30u: { /* Paste clipboard parts into selected container (or ID_WORKSPACE) in 1 undo snapshot */
		uint32_t target_parent = ID_WORKSPACE;
		if (g_ui.selected_id > 0u && g_ui.selected_id < ID_PART_BASE) {
			if (ui_find_service(g_ui.selected_id)) {
				target_parent = g_ui.selected_id;
			}
		} else if (g_ui.selected_id >= ID_PART_BASE) {
			RbxScenePart *sel = ui_find_part(g_ui.selected_id);
			if (sel && (sel->parent_id == 0u || ui_is_container_class(sel->class_name))) {
				target_parent = sel->id;
			}
		}
		return ui_paste_clipboard_into(target_parent, 0u);
	}
	case 31u: { /* Paste Into: clone clipboard directly into selected_id (service or part) */
		uint32_t target_parent = ID_WORKSPACE;
		if (g_ui.selected_id > 0u && g_ui.selected_id < ID_PART_BASE) {
			if (ui_find_service(g_ui.selected_id)) {
				target_parent = g_ui.selected_id;
			}
		} else if (g_ui.selected_id >= ID_PART_BASE) {
			if (ui_find_part(g_ui.selected_id)) {
				target_parent = g_ui.selected_id;
			}
		}
		return ui_paste_clipboard_into(target_parent, 0u);
	}
	case 32u: /* Group as Folder (groupSelectionFolderAction, 1 undo snapshot) */
		return ui_group_selection_as("Folder");
	case 33u: { /* Select Children: select all direct children of all selected parent(s) */
		static uint32_t parents[UI_MAX_PARTS];
		static uint32_t children[UI_MAX_PARTS];
		uint32_t parent_count = 0u;
		if (g_ui.selected_id_count > 0u && g_ui.selected_ids[0] == g_ui.selected_id) {
			for (uint32_t s = 0u; s < g_ui.selected_id_count && parent_count < UI_MAX_PARTS; ++s) {
				if (g_ui.selected_ids[s] > 0u) {
					parents[parent_count++] = g_ui.selected_ids[s];
				}
			}
		} else if (g_ui.selected_id > 0u) {
			parents[parent_count++] = g_ui.selected_id;
		}
		if (parent_count == 0u) {
			return 0u;
		}
		uint32_t child_count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count && child_count < UI_MAX_PARTS; ++i) {
			uint32_t pid = g_ui.parts[i].parent_id;
			for (uint32_t p = 0u; p < parent_count; ++p) {
				if (pid == parents[p]) {
					children[child_count++] = g_ui.parts[i].id;
					break;
				}
			}
		}
		if (child_count == 0u) {
			return 0u;
		}
		g_ui.selected_id_count = child_count;
		for (uint32_t i = 0u; i < child_count; ++i) {
			g_ui.selected_ids[i] = children[i];
		}
		g_ui.selected_id = g_ui.selected_ids[0];
		return 1u;
	}
	case 34u: { /* Toggle Lock on all selected non-service parts (1 undo snapshot) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		uint8_t all_locked = 1u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			valid++;
			if (!p->locked) all_locked = 0u;
		}
		if (valid == 0u) {
			return 0u;
		}
		uint8_t next_locked = all_locked ? 0u : 1u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) {
				p->locked = next_locked;
			}
		}
		return 1u;
	}
	case 35u: { /* Toggle Anchor on all selected non-service parts (1 undo snapshot) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		uint8_t all_anchored = 1u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			valid++;
			if (!p->anchored) all_anchored = 0u;
		}
		if (valid == 0u) {
			return 0u;
		}
		uint8_t next_anchored = all_anchored ? 0u : 1u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) {
				p->anchored = next_anchored;
			}
		}
		return 1u;
	}
	case 36u: { /* Select All direct children of ID_WORKSPACE */
		static uint32_t ws_ids[UI_MAX_PARTS];
		uint32_t ws_count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count && ws_count < UI_MAX_PARTS; ++i) {
			if (g_ui.parts[i].parent_id == ID_WORKSPACE) {
				ws_ids[ws_count++] = g_ui.parts[i].id;
			}
		}
		if (ws_count == 0u) {
			return 0u;
		}
		g_ui.selected_id_count = ws_count;
		for (uint32_t i = 0u; i < ws_count; ++i) {
			g_ui.selected_ids[i] = ws_ids[i];
		}
		g_ui.selected_id = g_ui.selected_ids[0];
		return 1u;
	}
	case 37u: /* Paste at Original Location (pasteAtOriginalLocationAction) */
		return ui_paste_clipboard_into(ID_WORKSPACE, 1u);
	case 38u: { /* Paste Into at Original Location (pasteIntoAtOriginalLocationAction) */
		uint32_t target_parent = ID_WORKSPACE;
		if (g_ui.selected_id > 0u && g_ui.selected_id < ID_PART_BASE) {
			if (ui_find_service(g_ui.selected_id)) {
				target_parent = g_ui.selected_id;
			}
		} else if (g_ui.selected_id >= ID_PART_BASE) {
			if (ui_find_part(g_ui.selected_id)) {
				target_parent = g_ui.selected_id;
			}
		}
		return ui_paste_clipboard_into(target_parent, 0u);
	}
	case 39u: { /* Unlock All (unlockAllAction, 1 undo snapshot, skips root services) */
		uint32_t locked_count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (g_ui.parts[i].parent_id != 0u && g_ui.parts[i].locked) locked_count++;
		}
		if (locked_count == 0u) {
			return 0u;
		}
		ui_push_undo();
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (g_ui.parts[i].parent_id != 0u) g_ui.parts[i].locked = 0u;
		}
		return 1u;
	}
	case 40u: { /* Pause Simulation (simulationPauseActionV2) */
		if (rbx_studio_wasm_get_run_state() != 1u) {
			return 0u;
		}
		rbx_wasm_host_set_run_state(2u);
		return 1u;
	}
	case 41u: { /* Resume Simulation (simulationResumeActionV2 / simulationResumeAllAction) */
		rbx_wasm_host_set_run_state(1u);
		return 1u;
	}
	case 42u: { /* Invert Selection among direct children of ID_WORKSPACE */
		static uint32_t inv_ids[UI_MAX_PARTS];
		uint32_t inv_count = 0u;
		for (uint32_t i = 0u; i < g_ui.part_count && inv_count < UI_MAX_PARTS; ++i) {
			if (g_ui.parts[i].parent_id != ID_WORKSPACE) continue;
			uint32_t pid = g_ui.parts[i].id;
			uint32_t is_sel = 0u;
			if (g_ui.selected_id_count > 0u && g_ui.selected_ids[0] == g_ui.selected_id) {
				for (uint32_t s = 0u; s < g_ui.selected_id_count; ++s) {
					if (g_ui.selected_ids[s] == pid) {
						is_sel = 1u;
						break;
					}
				}
			} else if (g_ui.selected_id == pid) {
				is_sel = 1u;
			}
			if (!is_sel) {
				inv_ids[inv_count++] = pid;
			}
		}
		if (inv_count == 0u) {
			ui_set_selected_single(0u);
		} else {
			g_ui.selected_id_count = inv_count;
			for (uint32_t i = 0u; i < inv_count; ++i) {
				g_ui.selected_ids[i] = inv_ids[i];
			}
			g_ui.selected_id = g_ui.selected_ids[0];
		}
		return 1u;
	}
	case 43u: /* Deselect all */
		ui_set_selected_single(0u);
		return 1u;
	case 44u: { /* Toggle showWelds (studio_settings[12]) */
		uint32_t next = (strcmp(g_ui.studio_settings[12], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[12], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 45u: { /* Toggle showConstraintDetails (studio_settings[11]) */
		uint32_t next = (strcmp(g_ui.studio_settings[11], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[11], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 46u: { /* Toggle showGrid (studio_settings[1]) */
		uint32_t next = (strcmp(g_ui.studio_settings[1], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[1], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 47u: { /* Toggle snapToGrid (studio_settings[2]) */
		uint32_t next = (strcmp(g_ui.studio_settings[2], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[2], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 48u: /* Set Move Increment to 2 Studs (gridSizeToTwoAction) */
		ui_copy(g_ui.studio_settings[3], UI_SETTING_VAL_LEN, "2");
		return 1u;
	case 49u: /* Set Move Increment to 4 Studs (gridSizeToFourAction) */
		ui_copy(g_ui.studio_settings[3], UI_SETTING_VAL_LEN, "4");
		return 1u;
	case 50u: /* Set Move Increment to 16 Studs (gridSizeToSixteenAction) */
		ui_copy(g_ui.studio_settings[3], UI_SETTING_VAL_LEN, "16");
		return 1u;
	case 51u: { /* Toggle wireframeRendering (studio_settings[13]) */
		uint32_t next = (strcmp(g_ui.studio_settings[13], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[13], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 52u: { /* Toggle uiVisibility (studio_settings[14]) */
		uint32_t next = (strcmp(g_ui.studio_settings[14], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[14], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 53u: { /* Toggle gridMaterial (studio_settings[15]) */
		uint32_t next = (strcmp(g_ui.studio_settings[15], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[15], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 54u: { /* Toggle showBoundingBoxes (studio_settings[16]) */
		uint32_t next = (strcmp(g_ui.studio_settings[16], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[16], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 55u: { /* Toggle snapRotate (studio_settings[17]) */
		uint32_t next = (strcmp(g_ui.studio_settings[17], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[17], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 56u: /* Rotate selected part(s) +90 deg Y (Ctrl+R) */
		return ui_rotate_selected_axis(1u, 90.0f);
	case 57u: /* Rotate selected part(s) -90 deg Y (Ctrl+Shift+R) */
		return ui_rotate_selected_axis(1u, -90.0f);
	case 58u: /* Tilt selected part(s) +90 deg Z (Ctrl+T) */
		return ui_rotate_selected_axis(2u, 90.0f);
	case 59u: /* Tilt selected part(s) -90 deg Z (Ctrl+Shift+T) */
		return ui_rotate_selected_axis(2u, -90.0f);
	case 60u: { /* Insert SpawnLocation (insertBasicObject) */
		ui_push_undo();
		uint32_t idx = g_ui.part_count;
		char name[UI_PART_NAME_LEN];
		snprintf(name, sizeof(name), "SpawnLocation%u", g_ui.next_part_id - ID_PART_BASE + 1u);
		float px = (float)((int32_t)(idx % 6u) - 2) * 5.0f;
		float pz = (float)((int32_t)(idx / 6u) - 1) * 5.0f;
		uint32_t pid = ui_add_part(name, "SpawnLocation", px, 0.5f, pz, 6.0f, 1.0f, 6.0f, 163u, 162u, 165u, 1u, 1u);
		if (!pid) return 0u;
		ui_set_selected_single(pid);
		return 1u;
	}
	case 61u: { /* Insert Model (insertModelAction) */
		ui_push_undo();
		char name[UI_PART_NAME_LEN];
		snprintf(name, sizeof(name), "Model%u", g_ui.next_part_id - ID_PART_BASE + 1u);
		uint32_t pid = ui_add_part(name, "Model", 0.0f, 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 163u, 162u, 165u, 1u, 1u);
		if (!pid) return 0u;
		ui_set_selected_single(pid);
		return 1u;
	}
	case 62u: /* Open Game Settings modal (luaGameSettingsAction) */
		return ui_open_modal("game_settings");
	case 63u: /* Open Manage Plugins modal (managePluginsAction) */
		return ui_open_modal("manage_plugins");
	case 64u: /* Open Insert Service modal (insertServiceAction) */
		return ui_open_modal("insert_service");
	case 65u: /* Open Rig Builder modal (rigBuilderAction) */
		return ui_open_modal("rig_builder");
	case 66u: /* Open Collision Groups modal (collisionGroupsEditorAction) */
		return ui_open_modal("collision_groups");
	case 67u: /* Open Align Tool modal (alignToolAction) */
		return ui_open_modal("align_tool");
	case 68u: /* Open Asset Importer modal (meshImporterAction) */
		return ui_open_modal("asset_importer");
	case 69u: /* Clear Output log (testClearStatsAction / clearOutputAction) */
		g_ui.output_count = 0u;
		g_ui.output_head = 0u;
		return 1u;
	case 70u: { /* Select Parent of currently selected node */
		if (g_ui.selected_id == 0u) return 0u;
		if (g_ui.selected_id < ID_PART_BASE) {
			const RbxServiceDef *svc = ui_find_service(g_ui.selected_id);
			if (!svc || svc->parent_id == 0u) return 0u;
			ui_set_selected_single(svc->parent_id);
			return 1u;
		}
		const RbxScenePart *p = ui_find_part(g_ui.selected_id);
		if (!p || p->parent_id == 0u) return 0u;
		ui_set_selected_single(p->parent_id);
		return 1u;
	}
	case 71u: /* Open Material Manager modal (materialManagerAction) */
		return ui_open_modal("material_manager");
	case 72u: /* Open Material Generator modal (materialGeneratorAction) */
		return ui_open_modal("material_generator");
	case 73u: /* Open Terrain Editor modal (toggleTerrainToolsDockAction) */
		return ui_open_modal("terrain_editor");
	case 74u: /* Run Script action (executeScriptAction) */
		ui_log("[RunScript] Script execution requested.");
		return 1u;
	case 75u: { /* Focus Camera on selected part(s) (F key) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		if (sel_count == 0u) return 0u;
		float minx = 0.0f, miny = 0.0f, minz = 0.0f;
		float maxx = 0.0f, maxy = 0.0f, maxz = 0.0f;
		uint32_t first = 1u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p) continue;
			float hx = p->sx * 0.5f;
			float hy = p->sy * 0.5f;
			float hz = p->sz * 0.5f;
			if (first) {
				minx = p->x - hx;
				maxx = p->x + hx;
				miny = p->y - hy;
				maxy = p->y + hy;
				minz = p->z - hz;
				maxz = p->z + hz;
				first = 0u;
			} else {
				if (p->x - hx < minx) minx = p->x - hx;
				if (p->x + hx > maxx) maxx = p->x + hx;
				if (p->y - hy < miny) miny = p->y - hy;
				if (p->y + hy > maxy) maxy = p->y + hy;
				if (p->z - hz < minz) minz = p->z - hz;
				if (p->z + hz > maxz) maxz = p->z + hz;
			}
		}
		if (first) return 0u;
		g_ui.cam_target_x = (minx + maxx) * 0.5f;
		g_ui.cam_target_y = (miny + maxy) * 0.5f;
		g_ui.cam_target_z = (minz + maxz) * 0.5f;
		float dx = maxx - minx;
		float dy = maxy - miny;
		float dz = maxz - minz;
		float radius = ui_sqrtf(dx * dx + dy * dy + dz * dz) * 0.5f;
		g_ui.cam_dist = ui_clampf(radius * 2.5f + 4.0f, 6.0f, 320.0f);
		ui_sync_camera_to_host();
		return 1u;
	}
	case 76u: /* Reset Camera to default view */
		g_ui.cam_yaw = 0.55f;
		g_ui.cam_pitch = 0.42f;
		g_ui.cam_dist = 42.0f;
		g_ui.cam_target_x = 0.0f;
		g_ui.cam_target_y = 2.0f;
		g_ui.cam_target_z = 0.0f;
		ui_sync_camera_to_host();
		return 1u;
	case 77u: { /* Toggle showPivotIndicator (studio_settings[18]) */
		uint32_t next = (strcmp(g_ui.studio_settings[18], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[18], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 78u: { /* Clear PivotOffset on selected non-root-service parts (1 undo snapshot) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) valid++;
		}
		if (valid == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) {
				p->pox = 0.0f;
				p->poy = 0.0f;
				p->poz = 0.0f;
			}
		}
		return 1u;
	}
	case 79u: { /* Model:GetBoundingBox preview for selection & descendants */
		static uint8_t bb_mark[UI_MAX_PARTS];
		if (!ui_mark_selected_hierarchy(bb_mark, 1u)) return 0u;
		float minx = 0.0f, miny = 0.0f, minz = 0.0f;
		float maxx = 0.0f, maxy = 0.0f, maxz = 0.0f;
		uint32_t first = 1u;
		for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
			if (!bb_mark[i]) continue;
			const RbxScenePart *p = &g_ui.parts[i];
			float hx = p->sx * 0.5f;
			float hy = p->sy * 0.5f;
			float hz = p->sz * 0.5f;
			if (first) {
				minx = p->x - hx;
				maxx = p->x + hx;
				miny = p->y - hy;
				maxy = p->y + hy;
				minz = p->z - hz;
				maxz = p->z + hz;
				first = 0u;
			} else {
				if (p->x - hx < minx) minx = p->x - hx;
				if (p->x + hx > maxx) maxx = p->x + hx;
				if (p->y - hy < miny) miny = p->y - hy;
				if (p->y + hy > maxy) maxy = p->y + hy;
				if (p->z - hz < minz) minz = p->z - hz;
				if (p->z + hz > maxz) maxz = p->z + hz;
			}
		}
		if (first) return 0u;
		char cbuf[64], sbuf[64], msg[UI_OUTPUT_LEN];
		ui_fmt_vec3(cbuf, sizeof(cbuf), (minx + maxx) * 0.5f, (miny + maxy) * 0.5f, (minz + maxz) * 0.5f, 2);
		ui_fmt_vec3(sbuf, sizeof(sbuf), maxx - minx, maxy - miny, maxz - minz, 2);
		snprintf(msg, sizeof(msg), "[BoundingBox] center=(%s) size=(%s)", cbuf, sbuf);
		ui_log(msg);
		return 1u;
	}
	case 80u: { /* Toggle constraintDrawOnTop (studio_settings[19]) */
		uint32_t next = (strcmp(g_ui.studio_settings[19], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[19], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 81u: { /* Toggle audioMuted (studio_settings[20]) */
		uint32_t next = (strcmp(g_ui.studio_settings[20], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[20], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 82u: { /* Toggle showViewSelector (studio_settings[21]) */
		uint32_t next = (strcmp(g_ui.studio_settings[21], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[21], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 83u: { /* Toggle Edit Pivot mode (showPivotIndicator + Transform tool on enable) */
		uint32_t next = (strcmp(g_ui.studio_settings[18], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[18], UI_SETTING_VAL_LEN, next ? "true" : "false");
		if (next) g_ui.active_tool = 4u;
		return 1u;
	}
	case 84u:   /* Union selected parts into a UnionOperation (unionSelectionAction) */
	case 85u: { /* Intersect selected parts into an IntersectOperation (intersectSelectionAction) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		static uint8_t rm_mark[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		uint32_t parent_id = ID_WORKSPACE;
		uint8_t cr = 163u, cg = 162u, cb = 165u;
		uint8_t anch = 1u, coll = 1u;
		float minx = 0.0f, miny = 0.0f, minz = 0.0f;
		float maxx = 0.0f, maxy = 0.0f, maxz = 0.0f;
		memset(rm_mark, 0, g_ui.part_count);
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			float hx = p->sx * 0.5f, hy = p->sy * 0.5f, hz = p->sz * 0.5f;
			float px0 = p->x - hx, px1 = p->x + hx;
			float py0 = p->y - hy, py1 = p->y + hy;
			float pz0 = p->z - hz, pz1 = p->z + hz;
			if (valid == 0u) {
				parent_id = p->parent_id;
				cr = p->r;
				cg = p->g;
				cb = p->b;
				anch = p->anchored;
				coll = p->can_collide;
				minx = px0;
				maxx = px1;
				miny = py0;
				maxy = py1;
				minz = pz0;
				maxz = pz1;
			} else if (id == 84u) {
				if (px0 < minx) minx = px0;
				if (px1 > maxx) maxx = px1;
				if (py0 < miny) miny = py0;
				if (py1 > maxy) maxy = py1;
				if (pz0 < minz) minz = pz0;
				if (pz1 > maxz) maxz = pz1;
			} else {
				if (px0 > minx) minx = px0;
				if (px1 < maxx) maxx = px1;
				if (py0 > miny) miny = py0;
				if (py1 < maxy) maxy = py1;
				if (pz0 > minz) minz = pz0;
				if (pz1 < maxz) maxz = pz1;
			}
			for (uint32_t j = 0u; j < g_ui.part_count; ++j) {
				if (g_ui.parts[j].id == p->id) {
					rm_mark[j] = 1u;
					break;
				}
			}
			valid++;
		}
		if (id == 84u && valid == 0u) return 0u;
		if (id == 85u && valid < 2u) return 0u;
		if (id == 85u && (minx >= maxx || miny >= maxy || minz >= maxz)) {
			ui_log("[Intersect] Selected parts do not overlap.");
			return 0u;
		}
		ui_push_undo();
		uint32_t w = 0u;
		for (uint32_t j = 0u; j < g_ui.part_count; ++j) {
			if (!rm_mark[j]) g_ui.parts[w++] = g_ui.parts[j];
		}
		g_ui.part_count = w;
		const char *cls = (id == 84u) ? "UnionOperation" : "IntersectOperation";
		const char *lbl = (id == 84u) ? "Union" : "Intersect";
		float cx = (minx + maxx) * 0.5f, cy = (miny + maxy) * 0.5f, cz = (minz + maxz) * 0.5f;
		float sx = ui_clampf(maxx - minx, 0.05f, 2048.0f);
		float sy = ui_clampf(maxy - miny, 0.05f, 2048.0f);
		float sz = ui_clampf(maxz - minz, 0.05f, 2048.0f);
		uint32_t nid = ui_add_node_full(parent_id, lbl, cls, cx, cy, cz, sx, sy, sz, cr, cg, cb, 0.0f, anch, coll, "");
		if (nid) ui_set_selected_single(nid);
		g_ui.dirty = 1u;
		ui_sync_counts();
		return nid ? 1u : 0u;
	}
	case 86u: { /* Negate selected non-root-service parts (negateSelectionAction) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) valid++;
		}
		if (valid == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) {
				ui_copy(p->class_name, UI_PART_CLASS_LEN, "NegateOperation");
				p->r = 200u;
				p->g = 60u;
				p->b = 60u;
				p->transparency = 0.5f;
			}
		}
		g_ui.dirty = 1u;
		return 1u;
	}
	case 87u: { /* Separate CSG operation parts back to Part (separateSelectionAction) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			if (strcmp(p->class_name, "UnionOperation") == 0 ||
			    strcmp(p->class_name, "IntersectOperation") == 0 ||
			    strcmp(p->class_name, "NegateOperation") == 0 ||
			    strcmp(p->class_name, "PartOperation") == 0) {
				valid++;
			}
		}
		if (valid == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			int is_neg = (strcmp(p->class_name, "NegateOperation") == 0);
			if (is_neg || strcmp(p->class_name, "UnionOperation") == 0 ||
			    strcmp(p->class_name, "IntersectOperation") == 0 ||
			    strcmp(p->class_name, "PartOperation") == 0) {
				ui_copy(p->class_name, UI_PART_CLASS_LEN, "Part");
				if (is_neg) p->transparency = 0.0f;
			}
		}
		g_ui.dirty = 1u;
		return 1u;
	}
	case 88u: { /* Cycle rotateIncrement (studio_settings[4]): 15 -> 30 -> 45 -> 90 -> 15 */
		float cur = 45.0f;
		const char *p = g_ui.studio_settings[4];
		(void)ui_parse_float(&p, &cur);
		const char *next = "15";
		if (cur < 20.0f) {
			next = "30";
		} else if (cur < 40.0f) {
			next = "45";
		} else if (cur < 70.0f) {
			next = "90";
		}
		ui_copy(g_ui.studio_settings[4], UI_SETTING_VAL_LEN, next);
		return 1u;
	}
	case 89u: { /* Cycle moveIncrement (studio_settings[3]): 0.25 -> 0.5 -> 1 -> 2 -> 4 -> 0.25 */
		float cur = 1.0f;
		const char *p = g_ui.studio_settings[3];
		(void)ui_parse_float(&p, &cur);
		const char *next = "0.25";
		if (cur < 0.35f) {
			next = "0.5";
		} else if (cur < 0.75f) {
			next = "1";
		} else if (cur < 1.5f) {
			next = "2";
		} else if (cur < 3.0f) {
			next = "4";
		}
		ui_copy(g_ui.studio_settings[3], UI_SETTING_VAL_LEN, next);
		return 1u;
	}
	case 90u: { /* Insert WeldConstraint linked to 1 or 2 selected non-root parts (createConstraintAction) */
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		const RbxScenePart *p0 = NULL, *p1 = NULL;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (!p || p->parent_id == 0u) continue;
			if (!p0) {
				p0 = p;
			} else if (!p1) {
				p1 = p;
				break;
			}
		}
		uint32_t parent_id = p0 ? p0->parent_id : ID_WORKSPACE;
		if (p0 && p0->id >= ID_PART_BASE) parent_id = p0->id;
		ui_push_undo();
		uint32_t cid = ui_add_node_full(parent_id, "WeldConstraint", "WeldConstraint", 0.0f, 0.0f, 0.0f, 1.0f, 1.0f,
		                                1.0f, 163u, 162u, 165u, 0.0f, 0u, 0u, "");
		if (!cid) return 0u;
		RbxScenePart *cp = ui_find_part(cid);
		if (cp && p0) ui_set_joint_part(cp->asset_id, UI_PART_ASSET_LEN, 0u, p0->name);
		if (cp && p1) ui_set_joint_part(cp->asset_id, UI_PART_ASSET_LEN, 1u, p1->name);
		ui_set_selected_single(cid);
		g_ui.dirty = 1u;
		return 1u;
	}
	case 91u: { /* Insert ParticleEmitter under selected part or Workspace (actionParticleEffects) */
		const RbxScenePart *sel = ui_find_part(g_ui.selected_id);
		uint32_t parent_id = (sel && sel->parent_id != 0u) ? sel->id : ID_WORKSPACE;
		ui_push_undo();
		uint32_t eid = ui_add_node_full(parent_id, "ParticleEmitter", "ParticleEmitter", 0.0f, 0.0f, 0.0f, 1.0f, 1.0f,
		                                1.0f, 255u, 255u, 255u, 0.0f, 0u, 0u, "");
		if (!eid) return 0u;
		ui_set_selected_single(eid);
		g_ui.dirty = 1u;
		return 1u;
	}
	case 92u: { /* Cycle constraintGizmoScale (studio_settings[22]): 0.5 -> 1 -> 2 -> 0.5 */
		float cur = 1.0f;
		const char *p = g_ui.studio_settings[22];
		(void)ui_parse_float(&p, &cur);
		const char *next = "0.5";
		if (cur < 0.75f) {
			next = "1";
		} else if (cur < 1.5f) {
			next = "2";
		}
		ui_copy(g_ui.studio_settings[22], UI_SETTING_VAL_LEN, next);
		return 1u;
	}
	case 93u: { /* Insert Accessory under selected container/part or Workspace (createAccessoryAction) */
		const RbxScenePart *sel = ui_find_part(g_ui.selected_id);
		uint32_t parent_id = (sel && sel->parent_id != 0u) ? sel->id : ID_WORKSPACE;
		ui_push_undo();
		uint32_t aid = ui_add_node_full(parent_id, "Accessory", "Accessory", 0.0f, 2.0f, 0.0f, 1.0f, 1.0f, 1.0f, 163u,
		                                162u, 165u, 0.0f, 0u, 0u, "");
		if (!aid) return 0u;
		ui_set_selected_single(aid);
		g_ui.dirty = 1u;
		return 1u;
	}
	case 94u: { /* Insert ScreenGui under StarterGui or Frame under selected GUI container (toggleUIMenuAction) */
		const RbxScenePart *sel = ui_find_part(g_ui.selected_id);
		uint32_t is_gui_parent =
		    (sel && (strcmp(sel->class_name, "ScreenGui") == 0 || strcmp(sel->class_name, "Frame") == 0 ||
		             strcmp(sel->class_name, "ScrollingFrame") == 0 || strcmp(sel->class_name, "CanvasGroup") == 0));
		uint32_t parent_id = is_gui_parent ? sel->id : ID_STARTER_GUI;
		const char *cls = is_gui_parent ? "Frame" : "ScreenGui";
		ui_push_undo();
		uint32_t uid = ui_add_node_full(parent_id, cls, cls, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 255u, 255u, 255u, 0.0f,
		                                0u, 0u, "");
		if (!uid) return 0u;
		ui_set_selected_single(uid);
		g_ui.dirty = 1u;
		return 1u;
	}
	case 95u: { /* Toggle deviceEmulator (studio_settings[23]) */
		uint32_t next = (strcmp(g_ui.studio_settings[23], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[23], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 96u: { /* Toggle playerEmulator (studio_settings[24]) */
		uint32_t next = (strcmp(g_ui.studio_settings[24], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[24], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 97u: { /* Toggle showGlobalWind (studio_settings[25]) */
		uint32_t next = (strcmp(g_ui.studio_settings[25], "true") == 0) ? 0u : 1u;
		ui_copy(g_ui.studio_settings[25], UI_SETTING_VAL_LEN, next ? "true" : "false");
		return 1u;
	}
	case 98u: /* Open Toolbox modal (luaToolboxAction) */
		return ui_open_modal("toolbox_category_menu");
	case 99u: /* Open Asset Manager modal (toggleAssetManagerDockAction) */
		return ui_open_modal("asset_importer");
	case 100u: /* Start local Server test (serverMode) */
		rbx_wasm_host_set_run_state(1u);
		ui_log("[Test] Started local Server simulation.");
		return 1u;
	case 101u: /* Start Players test (playersMode) */
		rbx_wasm_host_set_run_state(1u);
		ui_log("[Test] Started local Player simulation.");
		return 1u;
	case 102u: /* Full Screen toggle notification (actionFullScreen) */
		ui_log("[View] Full screen toggled.");
		return 1u;
	case 103u: /* Screenshot notification (screenShotAction) */
		ui_log("[View] Screenshot requested.");
		return 1u;
	default:
		if (id >= 1u && id <= 10u) {
			return rbx_studio_wasm_dispatch_verb(id);
		}
		return 0u;
	}
}

uint32_t rbx_studio_wasm_ui_event(uint32_t kind, uint32_t id, const char *arg) {
	ensure_init();
	switch (kind) {
	case 1u: /* file_menu_open */
		if (arg && strcmp(arg, "0") == 0)
			g_ui.file_menu_open = 0u;
		else if (arg && strcmp(arg, "1") == 0)
			g_ui.file_menu_open = 1u;
		else
			g_ui.file_menu_open = g_ui.file_menu_open ? 0u : 1u;
		if (g_ui.file_menu_open) {
			g_ui.account_menu_open = 0u;
			g_ui.context_menu.open = 0u;
			g_ui.context_menu.target[0] = '\0';
		}
		return 1u;

	case 2u: /* account_menu_open */
		if (arg && strcmp(arg, "0") == 0)
			g_ui.account_menu_open = 0u;
		else if (arg && strcmp(arg, "1") == 0)
			g_ui.account_menu_open = 1u;
		else
			g_ui.account_menu_open = g_ui.account_menu_open ? 0u : 1u;
		if (g_ui.account_menu_open) {
			g_ui.file_menu_open = 0u;
			g_ui.context_menu.open = 0u;
			g_ui.context_menu.target[0] = '\0';
		}
		return 1u;

	case 3u: /* start_nav */
		if (id > 3u) return 0u;
		g_ui.start_nav = id;
		return 1u;

	case 4u: /* start_subtab */
		if (id > 2u) return 0u;
		g_ui.start_subtab = id;
		return 1u;

	case 5u: /* open template by index (0..15) */
		if (id >= UI_TEMPLATE_COUNT) return 0u;
		ui_build_template_scene(id);
		ui_open_place_common(k_templates[id].name, k_templates[id].name);
		return 1u;

	case 6u: { /* open game by 64-bit string place_id (arg = "<id>" or "<id>|<title>"), place_id, or index */
		char pid_arg[24];
		const char *title_arg = NULL;
		pid_arg[0] = '\0';
		if (arg && arg[0] != '\0') {
			size_t n = 0u;
			while (arg[n] != '\0' && arg[n] != '|' && n + 1u < sizeof(pid_arg)) {
				pid_arg[n] = arg[n];
				n++;
			}
			pid_arg[n] = '\0';
			const char *sep = arg;
			while (*sep != '\0' && *sep != '|') sep++;
			if (*sep == '|' && sep[1] != '\0') title_arg = sep + 1;
		}

		const char *title = NULL;
		if (pid_arg[0] != '\0') {
			for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
				if (strcmp(g_ui.games[i].place_id_str, pid_arg) == 0) {
					title = g_ui.games[i].name;
					break;
				}
			}
		}
		if (!title && id > 0u) {
			for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
				if (g_ui.games[i].place_id == id) {
					title = g_ui.games[i].name;
					break;
				}
			}
		}
		if (!title && (pid_arg[0] == '\0' || strcmp(pid_arg, "0") == 0) && id < g_ui.game_count) {
			title = g_ui.games[id].name;
		}
		char fallback_title[UI_TITLE_LEN];
		if (!title) {
			if (title_arg && title_arg[0] != '\0') {
				title = title_arg;
			} else if (pid_arg[0] != '\0' && strcmp(pid_arg, "0") != 0) {
				snprintf(fallback_title, sizeof(fallback_title), "Place %s", pid_arg);
				title = fallback_title;
			} else if (id > 0u) {
				snprintf(fallback_title, sizeof(fallback_title), "Place %u", id);
				title = fallback_title;
			} else {
				title = "Untitled Place";
			}
		}
		if (g_ui.part_count == 0u) {
			ui_build_template_scene(0u);
		}
		ui_open_place_common(title, title);
		return 1u;
	}

	case 7u: /* close place -> START_PAGE */
		g_ui.screen = 0u;
		g_ui.file_menu_open = 0u;
		g_ui.account_menu_open = 0u;
		g_ui.active_modal[0] = '\0';
		g_ui.context_menu.open = 0u;
		g_ui.context_menu.target[0] = '\0';
		g_ui.dirty = 0u;
		ui_undo_clear();
		rbx_wasm_host_set_run_state(0u);
		snprintf(rbx_wasm_host_title(), UI_TITLE_LEN, "Roblox Studio");
		return 1u;

	case 8u: /* select ribbon tab (0..5) */
		if (id >= UI_TAB_COUNT) return 0u;
		return (rbx_ribbon_mw_select_tab(rbx_wasm_host_ribbon(), id) == 0) ? 1u : 0u;

	case 9u: /* invoke ribbon action / verb */
		return ui_handle_verb(id);

	case 10u: { /* select explorer/3D part by id, or optional CSV id list in arg */
		if (arg && arg[0] != '\0') {
			static uint32_t parsed[UI_MAX_PARTS];
			uint32_t count = 0u;
			const char *p = arg;
			int ok = 1;
			while (*p != '\0') {
				while (*p == ' ' || *p == '\t') p++;
				if (*p == '\0') break;
				int32_t v = 0;
				if (!ui_parse_int(&p, &v) || v <= 0) {
					ok = 0;
					break;
				}
				uint32_t uid = (uint32_t)v;
				int dup = 0;
				for (uint32_t i = 0u; i < count; ++i) {
					if (parsed[i] == uid) {
						dup = 1;
						break;
					}
				}
				if (!dup && count < UI_MAX_PARTS) {
					parsed[count++] = uid;
				}
				while (*p == ' ' || *p == '\t') p++;
				if (*p == ',') {
					p++;
					continue;
				}
				if (*p != '\0') {
					ok = 0;
					break;
				}
			}
			if (ok && count > 0u) {
				g_ui.selected_id = parsed[0];
				g_ui.selected_id_count = count;
				for (uint32_t i = 0u; i < count; ++i) g_ui.selected_ids[i] = parsed[i];
				return 1u;
			}
		}
		g_ui.selected_id = id;
		if (id > 0u) {
			g_ui.selected_id_count = 1u;
			g_ui.selected_ids[0] = id;
		} else {
			g_ui.selected_id_count = 0u;
		}
		return 1u;
	}

	case 11u: { /* command bar string */
		const char *cmd = ui_skip_ws(arg);
		if (!cmd || cmd[0] == '\0') return 0u;
		char trimmed[UI_OUTPUT_LEN];
		ui_copy(trimmed, sizeof(trimmed), cmd);
		size_t tlen = strlen(trimmed);
		while (tlen > 0u && ui_is_space(trimmed[tlen - 1u])) {
			trimmed[--tlen] = '\0';
		}
		if (tlen == 0u) return 0u;
		char echo[UI_OUTPUT_LEN];
		snprintf(echo, sizeof(echo), "> %s", trimmed);
		ui_log(echo);
		if ((trimmed[0] == 'p' && trimmed[1] == 'r' && trimmed[2] == 'i' && trimmed[3] == 'n' && trimmed[4] == 't' &&
		     trimmed[5] == '(') ||
		    (trimmed[0] == 'w' && trimmed[1] == 'a' && trimmed[2] == 'r' && trimmed[3] == 'n' && trimmed[4] == '(') ||
		    (trimmed[0] == 'e' && trimmed[1] == 'r' && trimmed[2] == 'r' && trimmed[3] == 'o' && trimmed[4] == 'r' &&
		     trimmed[5] == '(')) {
			const char *prefix = "";
			const char *s = trimmed + 6;
			if (trimmed[0] == 'w') {
				prefix = "[WARN] ";
				s = trimmed + 5;
			} else if (trimmed[0] == 'e') {
				prefix = "[ERROR] ";
				s = trimmed + 6;
			}
			size_t len = strlen(s);
			if (len > 0u && s[len - 1u] == ')') len--;
			if (len >= 2u && ((s[0] == '"' && s[len - 1u] == '"') || (s[0] == '\'' && s[len - 1u] == '\''))) {
				s++;
				len -= 2u;
			}
			char body[UI_OUTPUT_LEN];
			size_t take = (len + 1u < sizeof(body)) ? len : (sizeof(body) - 1u);
			for (size_t i = 0u; i < take; ++i) body[i] = s[i];
			body[take] = '\0';
			char out[UI_OUTPUT_LEN];
			snprintf(out, sizeof(out), "%s%s", prefix, body);
			ui_log(out);
		} else if (strcmp(trimmed, "clear") == 0) {
			g_ui.output_count = 0u;
			g_ui.output_head = 0u;
		} else {
			ui_log("[CommandBar] Luau VM not attached; command not executed (supports print/warn/error, clear).");
		}
		return 1u;
	}

	case 12u: /* theme */
		if (arg && strcmp(arg, "light") == 0)
			g_ui.dark_theme = 0u;
		else if (arg && strcmp(arg, "dark") == 0)
			g_ui.dark_theme = 1u;
		else if (id == 0u && !arg)
			g_ui.dark_theme = 0u;
		else if (id == 1u && !arg)
			g_ui.dark_theme = 1u;
		else
			g_ui.dark_theme = g_ui.dark_theme ? 0u : 1u;
		ui_copy(g_ui.studio_settings[0], UI_SETTING_VAL_LEN, g_ui.dark_theme ? "true" : "false");
		return 1u;

	case 13u: /* search filter */
		ui_copy(g_ui.search, UI_SEARCH_LEN, arg ? arg : "");
		return 1u;

	case 14u: /* open/close modal */
		return ui_open_modal(arg);

	case 15u: { /* open/close context menu: arg="explorer:x,y" | "viewport:x,y" | "" */
		if (!arg || arg[0] == '\0') {
			g_ui.context_menu.open = 0u;
			g_ui.context_menu.target[0] = '\0';
			return 1u;
		}
		const char *colon = arg;
		while (*colon != '\0' && *colon != ':') colon++;
		size_t tlen = (size_t)(colon - arg);
		char target[UI_CTX_TARGET_LEN];
		if (tlen == 0u || tlen + 1u > sizeof(target)) return 0u;
		for (size_t i = 0u; i < tlen; ++i) target[i] = arg[i];
		target[tlen] = '\0';
		if (strcmp(target, "explorer") != 0 && strcmp(target, "viewport") != 0) {
			return 0u;
		}
		int32_t cx = 0, cy = 0;
		if (*colon == ':') {
			const char *p = colon + 1u;
			if (!ui_parse_int(&p, &cx)) return 0u;
			p = ui_skip_ws(p);
			if (*p != ',') return 0u;
			p++;
			if (!ui_parse_int(&p, &cy) || *ui_skip_ws(p) != '\0') return 0u;
		}
		g_ui.context_menu.open = 1u;
		ui_copy(g_ui.context_menu.target, UI_CTX_TARGET_LEN, target);
		g_ui.context_menu.x = cx;
		g_ui.context_menu.y = cy;
		g_ui.context_menu.target_id = id;
		g_ui.file_menu_open = 0u;
		g_ui.account_menu_open = 0u;
		return 1u;
	}

	case 16u: { /* rename part; id=0 renames all non-root-service selected parts in 1 undo snapshot */
		if (!arg || arg[0] == '\0') return 0u;
		if (id > 0u) {
			RbxScenePart *p = ui_find_part(id);
			if (!p || p->parent_id == 0u) return 0u;
			ui_push_undo();
			ui_copy(p->name, UI_PART_NAME_LEN, arg);
			return 1u;
		}
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		uint32_t valid = 0u;
		for (uint32_t i = 0u; i < sel_count; ++i) {
			const RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) valid++;
		}
		if (valid == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p && p->parent_id != 0u) ui_copy(p->name, UI_PART_NAME_LEN, arg);
		}
		return 1u;
	}

	case 17u: { /* set part BrickColor ("r,g,b"); id=0 applies to all selected parts in 1 undo snapshot */
		uint8_t r = 0u, g = 0u, b = 0u;
		if (!ui_parse_rgb(arg, &r, &g, &b)) return 0u;
		if (id > 0u) {
			RbxScenePart *p = ui_find_part(id);
			if (!p) return 0u;
			ui_push_undo();
			p->r = r;
			p->g = g;
			p->b = b;
			return 1u;
		}
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		if (sel_count == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p) {
				p->r = r;
				p->g = g;
				p->b = b;
			}
		}
		return 1u;
	}

	case 18u: { /* set part Material; id=0 applies to all selected parts in 1 undo snapshot */
		if (!arg || arg[0] == '\0') return 0u;
		if (id > 0u) {
			RbxScenePart *p = ui_find_part(id);
			if (!p) return 0u;
			ui_push_undo();
			ui_copy(p->material, UI_PART_MAT_LEN, arg);
			return 1u;
		}
		static uint32_t sel_ids[UI_MAX_PARTS];
		uint32_t sel_count = ui_collect_selected_parts(sel_ids, UI_MAX_PARTS);
		if (sel_count == 0u) return 0u;
		ui_push_undo();
		for (uint32_t i = 0u; i < sel_count; ++i) {
			RbxScenePart *p = ui_find_part(sel_ids[i]);
			if (p) {
				ui_copy(p->material, UI_PART_MAT_LEN, arg);
			}
		}
		return 1u;
	}

	case 19u: { /* set part property; id=0 applies to all selected parts in 1 undo snapshot */
		char key[32];
		const char *val = NULL;
		if (!ui_split_kv(arg, key, sizeof(key), &val)) return 0u;
		static uint32_t target_ids[UI_MAX_PARTS];
		uint32_t target_count = 0u;
		if (id > 0u) {
			if (!ui_find_part(id)) return 0u;
			target_ids[target_count++] = id;
		} else {
			target_count = ui_collect_selected_parts(target_ids, UI_MAX_PARTS);
			if (target_count == 0u) return 0u;
		}
		if (strcmp(key, "anchored") == 0 || strcmp(key, "Anchored") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->anchored = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "canCollide") == 0 || strcmp(key, "CanCollide") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->can_collide = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "pos") == 0 || strcmp(key, "Position") == 0) {
			float nx = 0.0f, ny = 0.0f, nz = 0.0f;
			if (!ui_parse_vec3(val, &nx, &ny, &nz)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->x = nx;
					p->y = ny;
					p->z = nz;
				}
			}
			return 1u;
		}
		if (strcmp(key, "size") == 0 || strcmp(key, "Size") == 0) {
			float sx = 0.0f, sy = 0.0f, sz = 0.0f;
			if (!ui_parse_vec3(val, &sx, &sy, &sz)) return 0u;
			sx = ui_clampf(sx, 0.05f, 2048.0f);
			sy = ui_clampf(sy, 0.05f, 2048.0f);
			sz = ui_clampf(sz, 0.05f, 2048.0f);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->sx = sx;
					p->sy = sy;
					p->sz = sz;
				}
			}
			return 1u;
		}
		if (strcmp(key, "rot") == 0 || strcmp(key, "orientation") == 0 || strcmp(key, "Orientation") == 0) {
			float rx = 0.0f, ry = 0.0f, rz = 0.0f;
			if (!ui_parse_vec3(val, &rx, &ry, &rz)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->rx = rx;
					p->ry = ry;
					p->rz = rz;
				}
			}
			return 1u;
		}
		if (strcmp(key, "pivotOffset") == 0 || strcmp(key, "PivotOffset") == 0) {
			float ox = 0.0f, oy = 0.0f, oz = 0.0f;
			if (!ui_parse_vec3(val, &ox, &oy, &oz)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->pox = ox;
					p->poy = oy;
					p->poz = oz;
				}
			}
			return 1u;
		}
		if (strcmp(key, "scale") == 0 || strcmp(key, "Scale") == 0 || strcmp(key, "scaleTo") == 0 ||
		    strcmp(key, "ScaleTo") == 0) {
			float factor = 1.0f;
			const char *fp = val;
			if (!ui_parse_float(&fp, &factor) || *ui_skip_ws(fp) != '\0' || factor <= 0.0f) return 0u;
			factor = ui_clampf(factor, 0.01f, 100.0f);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *root = ui_find_part(target_ids[i]);
				if (!root || root->parent_id == 0u) continue;
				if (ui_is_container_class(root->class_name)) {
					float px = root->x + root->pox;
					float py = root->y + root->poy;
					float pz = root->z + root->poz;
					for (uint32_t j = 0u; j < g_ui.part_count; ++j) {
						RbxScenePart *ch = &g_ui.parts[j];
						if (ch->parent_id != root->id) continue;
						ch->x = px + (ch->x - px) * factor;
						ch->y = py + (ch->y - py) * factor;
						ch->z = pz + (ch->z - pz) * factor;
						ch->sx = ui_clampf(ch->sx * factor, 0.05f, 2048.0f);
						ch->sy = ui_clampf(ch->sy * factor, 0.05f, 2048.0f);
						ch->sz = ui_clampf(ch->sz * factor, 0.05f, 2048.0f);
						ch->pox *= factor;
						ch->poy *= factor;
						ch->poz *= factor;
					}
				} else {
					root->sx = ui_clampf(root->sx * factor, 0.05f, 2048.0f);
					root->sy = ui_clampf(root->sy * factor, 0.05f, 2048.0f);
					root->sz = ui_clampf(root->sz * factor, 0.05f, 2048.0f);
					root->pox *= factor;
					root->poy *= factor;
					root->poz *= factor;
				}
			}
			return 1u;
		}
		if (strcmp(key, "locked") == 0 || strcmp(key, "Locked") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->locked = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "face") == 0 || strcmp(key, "Face") == 0) {
			uint8_t fidx = 0u;
			if (!ui_parse_face(val, &fidx)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->face_idx = fidx;
			}
			return 1u;
		}
		if (strcmp(key, "Part0") == 0 || strcmp(key, "part0") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_set_joint_part(p->asset_id, UI_PART_ASSET_LEN, 0u, val);
			}
			return 1u;
		}
		if (strcmp(key, "Part1") == 0 || strcmp(key, "part1") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_set_joint_part(p->asset_id, UI_PART_ASSET_LEN, 1u, val);
			}
			return 1u;
		}
		if ((strcmp(key, "name") == 0 || strcmp(key, "Name") == 0) && val[0] != '\0') {
			uint32_t valid = 0u;
			for (uint32_t i = 0u; i < target_count; ++i) {
				const RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p && p->parent_id != 0u) valid++;
			}
			if (valid == 0u) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p && p->parent_id != 0u) ui_copy(p->name, UI_PART_NAME_LEN, val);
			}
			return 1u;
		}
		if ((strcmp(key, "material") == 0 || strcmp(key, "Material") == 0) && val[0] != '\0') {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_copy(p->material, UI_PART_MAT_LEN, val);
			}
			return 1u;
		}
		if (strcmp(key, "materialVariant") == 0 || strcmp(key, "MaterialVariant") == 0) {
			const char *mv = ui_skip_ws(val);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_copy(p->material_variant, UI_PART_MAT_LEN, mv);
			}
			return 1u;
		}
		if (strcmp(key, "color") == 0 || strcmp(key, "Color") == 0) {
			uint8_t r = 0u, g = 0u, b = 0u;
			if (!ui_parse_rgb(val, &r, &g, &b)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->r = r;
					p->g = g;
					p->b = b;
				}
			}
			return 1u;
		}
		if (strcmp(key, "brickColor") == 0 || strcmp(key, "BrickColor") == 0) {
			uint8_t r = 0u, g = 0u, b = 0u;
			if (!ui_parse_brickcolor(val, &r, &g, &b)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) {
					p->r = r;
					p->g = g;
					p->b = b;
				}
			}
			return 1u;
		}
		if (strcmp(key, "transparency") == 0 || strcmp(key, "Transparency") == 0) {
			float tr = 0.0f;
			const char *tp = val;
			if (!ui_parse_float(&tp, &tr) || *ui_skip_ws(tp) != '\0') return 0u;
			tr = ui_clampf(tr, 0.0f, 1.0f);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->transparency = tr;
			}
			return 1u;
		}
		if (strcmp(key, "reflectance") == 0 || strcmp(key, "Reflectance") == 0) {
			float rf = 0.0f;
			const char *rp = val;
			if (!ui_parse_float(&rp, &rf) || *ui_skip_ws(rp) != '\0') return 0u;
			rf = ui_clampf(rf, 0.0f, 1.0f);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->reflectance = rf;
			}
			return 1u;
		}
		if (strcmp(key, "castShadow") == 0 || strcmp(key, "CastShadow") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->cast_shadow = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "massless") == 0 || strcmp(key, "Massless") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->massless = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "archivable") == 0 || strcmp(key, "Archivable") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->archivable = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "canTouch") == 0 || strcmp(key, "CanTouch") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->can_touch = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "canQuery") == 0 || strcmp(key, "CanQuery") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->can_query = (uint8_t)bv;
			}
			return 1u;
		}
		if (strcmp(key, "shape") == 0 || strcmp(key, "Shape") == 0) {
			uint8_t sidx = 0u;
			if (!ui_parse_shape(val, &sidx)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->shape_idx = sidx;
			}
			return 1u;
		}
		if (strcmp(key, "topSurface") == 0 || strcmp(key, "TopSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->top_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "bottomSurface") == 0 || strcmp(key, "BottomSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->bottom_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "frontSurface") == 0 || strcmp(key, "FrontSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->front_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "backSurface") == 0 || strcmp(key, "BackSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->back_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "leftSurface") == 0 || strcmp(key, "LeftSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->left_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "rightSurface") == 0 || strcmp(key, "RightSurface") == 0) {
			uint8_t sf = 0u;
			if (!ui_parse_surface(val, &sf)) return 0u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->right_surface = sf;
			}
			return 1u;
		}
		if (strcmp(key, "collisionGroup") == 0 || strcmp(key, "CollisionGroup") == 0) {
			const char *cg = ui_skip_ws(val);
			const char *cg_val = (cg && cg[0] != '\0') ? cg : "Default";
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_copy(p->collision_group, UI_PART_CGROUP_LEN, cg_val);
			}
			return 1u;
		}
		if (strcmp(key, "tags") == 0 || strcmp(key, "Tags") == 0) {
			const char *tg = ui_skip_ws(val);
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_copy(p->tags, UI_PART_TAGS_LEN, tg ? tg : "");
			}
			return 1u;
		}
		if (strcmp(key, "addTag") == 0 || strcmp(key, "AddTag") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_tag_add(p->tags, UI_PART_TAGS_LEN, val);
			}
			return 1u;
		}
		if (strcmp(key, "removeTag") == 0 || strcmp(key, "RemoveTag") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_tag_remove(p->tags, UI_PART_TAGS_LEN, val);
			}
			return 1u;
		}
		if (strcmp(key, "clearTags") == 0 || strcmp(key, "ClearTags") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) p->tags[0] = '\0';
			}
			return 1u;
		}
		if (strcmp(key, "soundId") == 0 || strcmp(key, "SoundId") == 0 || strcmp(key, "texture") == 0 ||
		    strcmp(key, "Texture") == 0) {
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				RbxScenePart *p = ui_find_part(target_ids[i]);
				if (p) ui_copy(p->asset_id, UI_PART_ASSET_LEN, val ? val : "");
			}
			return 1u;
		}
		if ((strcmp(key, "parent") == 0 || strcmp(key, "Parent") == 0) && val[0] != '\0') {
			int32_t np = 0;
			const char *vp = val;
			if (!ui_parse_int(&vp, &np) || *ui_skip_ws(vp) != '\0' || np <= 0) return 0u;
			uint32_t new_parent = (uint32_t)np;
			if (new_parent < ID_PART_BASE) {
				if (!ui_find_service(new_parent)) return 0u;
			} else if (!ui_find_part(new_parent)) {
				return 0u;
			}
			uint32_t any_valid = 0u;
			uint32_t any_changed = 0u;
			for (uint32_t i = 0u; i < target_count; ++i) {
				uint32_t pid = target_ids[i];
				const RbxScenePart *p = ui_find_part(pid);
				if (!p || p->parent_id == 0u || new_parent == pid) continue;
				uint32_t cycle = 0u;
				uint32_t cur = new_parent;
				uint32_t depth = 0u;
				while (cur >= ID_PART_BASE) {
					if (cur == pid || depth >= UI_MAX_PARTS) {
						cycle = 1u;
						break;
					}
					const RbxScenePart *anc = ui_find_part(cur);
					if (!anc) {
						cycle = 1u;
						break;
					}
					cur = anc->parent_id;
					depth++;
				}
				if (cycle) continue;
				any_valid = 1u;
				if (p->parent_id != new_parent) any_changed = 1u;
			}
			if (!any_valid) return 0u;
			if (!any_changed) return 1u;
			ui_push_undo();
			for (uint32_t i = 0u; i < target_count; ++i) {
				uint32_t pid = target_ids[i];
				RbxScenePart *p = ui_find_part(pid);
				if (!p || p->parent_id == 0u || new_parent == pid) continue;
				uint32_t cycle = 0u;
				uint32_t cur = new_parent;
				uint32_t depth = 0u;
				while (cur >= ID_PART_BASE) {
					if (cur == pid || depth >= UI_MAX_PARTS) {
						cycle = 1u;
						break;
					}
					const RbxScenePart *anc = ui_find_part(cur);
					if (!anc) {
						cycle = 1u;
						break;
					}
					cur = anc->parent_id;
					depth++;
				}
				if (!cycle) p->parent_id = new_parent;
			}
			return 1u;
		}
		return 0u;
	}

	case 20u: /* undo */
		return ui_do_undo();

	case 21u: /* redo */
		return ui_do_redo();

	case 22u: { /* toggle Studio Setting / Beta Feature / Plugin / Shortcut */
		if (arg && arg[0] != '\0') {
			char key[80];
			const char *val = NULL;
			if (ui_split_kv(arg, key, sizeof(key), &val)) {
				/* Custom shortcuts: shortcut:<action>=<chord> or shortcut:reset_all=1 */
				if (key[0] == 's' && key[1] == 'h' && key[2] == 'o' && key[3] == 'r' && key[4] == 't' &&
				    key[5] == 'c' && key[6] == 'u' && key[7] == 't' && key[8] == ':') {
					const char *action = key + 9;
					if (strcmp(action, "reset_all") == 0) {
						g_ui.custom_shortcut_count = 0u;
						return 1u;
					}
					if (action[0] == '\0') return 0u;
					for (uint32_t i = 0u; i < g_ui.custom_shortcut_count; ++i) {
						if (strcmp(g_ui.custom_shortcuts[i].action, action) == 0) {
							if (val[0] == '\0') {
								for (uint32_t j = i + 1u; j < g_ui.custom_shortcut_count; ++j) {
									g_ui.custom_shortcuts[j - 1u] = g_ui.custom_shortcuts[j];
								}
								g_ui.custom_shortcut_count--;
							} else {
								ui_copy(g_ui.custom_shortcuts[i].chord, UI_SHORTCUT_CHORD_LEN, val);
							}
							return 1u;
						}
					}
					if (val[0] == '\0') return 1u;
					if (g_ui.custom_shortcut_count >= UI_MAX_SHORTCUTS) return 0u;
					RbxShortcutOverride *sc = &g_ui.custom_shortcuts[g_ui.custom_shortcut_count++];
					ui_copy(sc->action, UI_SHORTCUT_ACT_LEN, action);
					ui_copy(sc->chord, UI_SHORTCUT_CHORD_LEN, val);
					return 1u;
				}
				/* Plugin permission or uninstall: <pluginId>:<permKey>=0|1 or <pluginId>:uninstall=1 */
				const char *colon = key;
				while (*colon != '\0' && *colon != ':') colon++;
				if (*colon == ':') {
					char pid[48];
					size_t plen = (size_t)(colon - key);
					if (plen >= sizeof(pid)) plen = sizeof(pid) - 1u;
					for (size_t k = 0u; k < plen; ++k) pid[k] = key[k];
					pid[plen] = '\0';
					const char *sub = colon + 1;
					for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
						if (strcmp(pid, k_plugins[i].id) == 0) {
							uint32_t bv = 0u;
							if (!ui_parse_bool(val, &bv)) return 0u;
							if (strcmp(sub, "uninstall") == 0) {
								g_ui.plugins_uninstalled[i] = (uint8_t)bv;
								if (bv) g_ui.plugins_enabled[i] = 0u;
								return 1u;
							}
							if (strcmp(sub, "scriptInjection") == 0) {
								if (bv)
									g_ui.plugins_perms[i] |= UI_PLUGIN_PERM_SCRIPT_INJECTION;
								else
									g_ui.plugins_perms[i] &= (uint8_t)~UI_PLUGIN_PERM_SCRIPT_INJECTION;
								return 1u;
							}
							if (strcmp(sub, "httpRequests") == 0) {
								if (bv)
									g_ui.plugins_perms[i] |= UI_PLUGIN_PERM_HTTP_REQUESTS;
								else
									g_ui.plugins_perms[i] &= (uint8_t)~UI_PLUGIN_PERM_HTTP_REQUESTS;
								return 1u;
							}
							return 0u;
						}
					}
					return 0u;
				}
				for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
					if (strcmp(key, k_studio_settings[i].key) == 0) {
						if (strcmp(k_studio_settings[i].type, "bool") == 0) {
							uint32_t bv = 0u;
							if (!ui_parse_bool(val, &bv)) return 0u;
							ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, bv ? "true" : "false");
							if (strcmp(key, "darkTheme") == 0) {
								g_ui.dark_theme = bv;
							} else if (strcmp(key, "collisionCheck") == 0) {
								g_collision_check_enabled = (uint8_t)bv;
							} else if (strcmp(key, "joinSurfaces") == 0) {
								g_joint_creation_enabled = (uint8_t)bv;
							}
							return 1u;
						}
						if (strcmp(k_studio_settings[i].type, "number") == 0) {
							float fv = 0.0f;
							const char *vp = val;
							if (!ui_parse_float(&vp, &fv) || *ui_skip_ws(vp) != '\0' || fv < 0.0f) return 0u;
							ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, ui_skip_ws(val));
							return 1u;
						}
						ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, val);
						return 1u;
					}
				}
				for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
					if (strcmp(key, k_beta_features[i].key) == 0) {
						uint32_t bv = 0u;
						if (!ui_parse_bool(val, &bv)) return 0u;
						g_ui.beta_features[i] = (uint8_t)bv;
						return 1u;
					}
				}
				for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
					if (strcmp(key, k_plugins[i].id) == 0) {
						uint32_t bv = 0u;
						if (!ui_parse_bool(val, &bv)) return 0u;
						if (bv && g_ui.plugins_uninstalled[i]) return 0u;
						g_ui.plugins_enabled[i] = (uint8_t)bv;
						return 1u;
					}
				}
				return 0u;
			}
			/* Key without '=' toggles bool setting/beta/plugin */
			for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
				if (strcmp(arg, k_beta_features[i].key) == 0) {
					g_ui.beta_features[i] = g_ui.beta_features[i] ? 0u : 1u;
					return 1u;
				}
			}
			for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
				if (strcmp(arg, k_studio_settings[i].key) == 0 && strcmp(k_studio_settings[i].type, "bool") == 0) {
					uint32_t next = (strcmp(g_ui.studio_settings[i], "true") == 0) ? 0u : 1u;
					ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, next ? "true" : "false");
					if (i == 0u) g_ui.dark_theme = next;
					if (i == 9u) g_collision_check_enabled = (uint8_t)next;
					if (i == 10u) g_joint_creation_enabled = (uint8_t)next;
					return 1u;
				}
			}
			for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
				if (strcmp(arg, k_plugins[i].id) == 0) {
					if (g_ui.plugins_uninstalled[i]) return 0u;
					g_ui.plugins_enabled[i] = g_ui.plugins_enabled[i] ? 0u : 1u;
					return 1u;
				}
			}
			return 0u;
		}
		/* Index-based toggle */
		if (id < UI_STUDIO_SETTINGS_COUNT) {
			if (strcmp(k_studio_settings[id].type, "bool") != 0) return 0u;
			uint32_t next = (strcmp(g_ui.studio_settings[id], "true") == 0) ? 0u : 1u;
			ui_copy(g_ui.studio_settings[id], UI_SETTING_VAL_LEN, next ? "true" : "false");
			if (id == 0u) g_ui.dark_theme = next;
			if (id == 9u) g_collision_check_enabled = (uint8_t)next;
			if (id == 10u) g_joint_creation_enabled = (uint8_t)next;
			return 1u;
		}
		if (id >= 100u && id < 100u + UI_BETA_FEATURES_COUNT) {
			uint32_t bi = id - 100u;
			g_ui.beta_features[bi] = g_ui.beta_features[bi] ? 0u : 1u;
			return 1u;
		}
		if (id >= 200u && id < 200u + UI_PLUGIN_COUNT) {
			uint32_t pi = id - 200u;
			if (g_ui.plugins_uninstalled[pi]) return 0u;
			g_ui.plugins_enabled[pi] = g_ui.plugins_enabled[pi] ? 0u : 1u;
			return 1u;
		}
		return 0u;
	}

	case 23u: { /* update active Game Setting (arg="key=val") */
		char key[48];
		const char *val = NULL;
		if (!ui_split_kv(arg, key, sizeof(key), &val)) return 0u;
		if (strcmp(key, "name") == 0) {
			ui_copy(g_ui.game_settings.name, UI_GAME_NAME_LEN, val);
			ui_copy(g_ui.place_title, UI_TITLE_LEN, val);
			snprintf(rbx_wasm_host_title(), UI_TITLE_LEN, "%s - Roblox Studio", val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "description") == 0) {
			ui_copy(g_ui.game_settings.description, UI_GAME_DESC_LEN, val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "genre") == 0) {
			ui_copy(g_ui.game_settings.genre, sizeof(g_ui.game_settings.genre), val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "avatarType") == 0) {
			ui_copy(g_ui.game_settings.avatar_type, sizeof(g_ui.game_settings.avatar_type), val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "maxPlayers") == 0) {
			int32_t mp = 0;
			const char *p = val;
			if (!ui_parse_int(&p, &mp) || *ui_skip_ws(p) != '\0' || mp < 1) return 0u;
			if (mp > 700) mp = 700;
			g_ui.game_settings.max_players = (uint32_t)mp;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "gravity") == 0) {
			float gv = 0.0f;
			const char *p = val;
			if (!ui_parse_float(&p, &gv) || *ui_skip_ws(p) != '\0' || gv < 0.0f) return 0u;
			g_ui.game_settings.gravity = gv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "walkSpeed") == 0) {
			float ws = 0.0f;
			const char *p = val;
			if (!ui_parse_float(&p, &ws) || *ui_skip_ws(p) != '\0' || ws < 0.0f) return 0u;
			g_ui.game_settings.walk_speed = ws;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "jumpPower") == 0) {
			float jp = 0.0f;
			const char *p = val;
			if (!ui_parse_float(&p, &jp) || *ui_skip_ws(p) != '\0' || jp < 0.0f) return 0u;
			g_ui.game_settings.jump_power = jp;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "allowPrivateServers") == 0 || strcmp(key, "privateServersEnabled") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.allow_private_servers = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "jumpHeight") == 0) {
			float jh = 0.0f;
			const char *p = val;
			if (!ui_parse_float(&p, &jh) || *ui_skip_ws(p) != '\0' || jh < 0.0f) return 0u;
			g_ui.game_settings.jump_height = jh;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "maxSlopeAngle") == 0) {
			float msa = 0.0f;
			const char *p = val;
			if (!ui_parse_float(&p, &msa) || *ui_skip_ws(p) != '\0' || msa < 0.0f) return 0u;
			g_ui.game_settings.max_slope_angle = ui_clampf(msa, 0.0f, 89.0f);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "useJumpPower") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.use_jump_power = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "playability") == 0) {
			ui_copy(g_ui.game_settings.playability, sizeof(g_ui.game_settings.playability), val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "allowCopying") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.allow_copying = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "apiAccess") == 0 || strcmp(key, "enableStudioAccessToApiServices") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.api_access = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "thirdPartySales") == 0 || strcmp(key, "allowThirdPartySales") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.third_party_sales = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "thirdPartyTeleports") == 0 || strcmp(key, "allowThirdPartyTeleports") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.third_party_teleports = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "httpEnabled") == 0 || strcmp(key, "allowHttpRequests") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.http_enabled = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "teamCreateEnabled") == 0) {
			uint32_t bv = 0u;
			if (!ui_parse_bool(val, &bv)) return 0u;
			g_ui.game_settings.team_create_enabled = (uint8_t)bv;
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "avatarCollision") == 0) {
			ui_copy(g_ui.game_settings.avatar_collision, sizeof(g_ui.game_settings.avatar_collision), val);
			g_ui.dirty = 1u;
			return 1u;
		}
		if (strcmp(key, "avatarAnimation") == 0) {
			ui_copy(g_ui.game_settings.avatar_animation, sizeof(g_ui.game_settings.avatar_animation), val);
			g_ui.dirty = 1u;
			return 1u;
		}
		return 0u;
	}

	case 24u: { /* insert object by class name, or insert/select singleton DataModel service */
		if (!arg || arg[0] == '\0') return 0u;
		/* Static DataModel services are singletons: select existing service instead of duplicating. */
		for (uint32_t i = 0u; i < SERVICE_COUNT; ++i) {
			if (strcmp(k_services[i].class_name, arg) == 0) {
				ui_set_selected_single(k_services[i].id);
				return 1u;
			}
		}
		/* Optional DataModel services (TweenService, CollectionService, etc.): singleton under DataModel (parent_id=0). */
		if (ui_is_valid_insert_service(arg)) {
			for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
				if (g_ui.parts[i].parent_id == 0u && strcmp(g_ui.parts[i].class_name, arg) == 0) {
					ui_set_selected_single(g_ui.parts[i].id);
					return 1u;
				}
			}
			ui_push_undo();
			uint32_t pid = ui_add_node_full(ID_WORKSPACE, arg, arg, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 163u, 162u,
			                                165u, 0.0f, 1u, 1u, "");
			if (!pid) {
				ui_log("Part limit reached (4096).");
				return 0u;
			}
			RbxScenePart *svc = ui_find_part(pid);
			if (svc) svc->parent_id = 0u;
			ui_set_selected_single(pid);
			return 1u;
		}
		if (!ui_is_valid_insert_class(arg)) return 0u;
		uint32_t parent_id = ID_WORKSPACE;
		if (id > 0u) {
			if (id < ID_PART_BASE) {
				if (!ui_find_service(id)) return 0u;
			} else {
				if (!ui_find_part(id)) return 0u;
			}
			parent_id = id;
		}
		ui_push_undo();
		uint32_t idx = g_ui.part_count;
		char name[UI_PART_NAME_LEN];
		snprintf(name, sizeof(name), "%s%u", arg, g_ui.next_part_id - ID_PART_BASE + 1u);
		float px = (float)((int32_t)(idx % 6u) - 2) * 5.0f;
		float pz = (float)((int32_t)(idx / 6u) - 1) * 5.0f;
		float sx = 4.0f, sy = 1.0f, sz = 2.0f;
		uint8_t r = 163u, g = 162u, b = 165u;
		if (strcmp(arg, "SpawnLocation") == 0) {
			sx = 6.0f;
			sy = 1.0f;
			sz = 6.0f;
		} else if (strcmp(arg, "CornerWedgePart") == 0 || strcmp(arg, "TrussPart") == 0) {
			sx = 2.0f;
			sy = 2.0f;
			sz = 2.0f;
		} else if (strcmp(arg, "Sphere") == 0) {
			sx = 4.0f;
			sy = 4.0f;
			sz = 4.0f;
		} else if (strcmp(arg, "Cylinder") == 0) {
			sx = 2.0f;
			sy = 4.0f;
			sz = 4.0f;
		} else if (strcmp(arg, "Seat") == 0) {
			sx = 2.0f;
			sy = 1.0f;
			sz = 2.0f;
		} else if (strcmp(arg, "VehicleSeat") == 0) {
			sx = 4.0f;
			sy = 1.0f;
			sz = 2.0f;
		} else if (strcmp(arg, "Part") != 0 && strcmp(arg, "WedgePart") != 0 && strcmp(arg, "MeshPart") != 0 &&
		           strcmp(arg, "PartOperation") != 0 && strcmp(arg, "UnionOperation") != 0 &&
		           strcmp(arg, "IntersectOperation") != 0 && strcmp(arg, "NegateOperation") != 0) {
			sx = 1.0f;
			sy = 1.0f;
			sz = 1.0f;
		}
		uint32_t pid = ui_add_node_full(parent_id, name, arg, px, sy * 0.5f, pz, sx, sy, sz, r, g, b, 0.0f, 1u, 1u, "");
		if (!pid) {
			ui_log("Part limit reached (4096).");
			return 0u;
		}
		ui_set_selected_single(pid);
		return 1u;
	}

	case 25u: /* set gizmo tool (0=Select, 1=Move, 2=Scale, 3=Rotate, 4=Transform) */
		if (id > 4u) return 0u;
		g_ui.active_tool = id;
		return 1u;

	case 26u: { /* clear dirty flag on save/publish */
		g_ui.dirty = 0u;
		return 1u;
	}

	case 27u: { /* append message to Output panel */
		if (arg && arg[0] != '\0') {
			ui_log(arg);
		}
		return 1u;
	}

	case 28u: { /* undo batch transaction: id=1 begin, id=0 end; prevents 1+N undo steps on compound actions */
		if (id == 1u) {
			if (g_ui.undo_batch_depth == 0u) {
				g_ui.undo_batch_pushed = 0u;
			}
			g_ui.undo_batch_depth++;
		} else if (id == 0u) {
			if (g_ui.undo_batch_depth > 0u) {
				g_ui.undo_batch_depth--;
				if (g_ui.undo_batch_depth == 0u) {
					g_ui.undo_batch_pushed = 0u;
				}
			}
		}
		return 1u;
	}

	default:
		return 0u;
	}
}

const char *rbx_studio_wasm_render_ui_json(void) {
	ensure_init();
	RbxRibbonMainWindowState *rmw = rbx_wasm_host_ribbon();
	rbx_camera_t *cam = rbx_wasm_host_camera();

	JsonBuf jb = {g_ui_json, sizeof(g_ui_json), 0u, 0u};
	jb_char(&jb, '{');

	jb_raw(&jb, "\"screen\":");
	jb_uint(&jb, g_ui.screen);
	jb_raw(&jb, ",\"theme\":");
	jb_str(&jb, g_ui.dark_theme ? "dark" : "light");
	jb_raw(&jb, ",\"user\":");
	jb_str(&jb, g_ui.user);
	jb_raw(&jb, ",\"fileMenuOpen\":");
	jb_bool(&jb, g_ui.file_menu_open);
	jb_raw(&jb, ",\"accountMenuOpen\":");
	jb_bool(&jb, g_ui.account_menu_open);
	jb_raw(&jb, ",\"startNav\":");
	jb_uint(&jb, g_ui.start_nav);
	jb_raw(&jb, ",\"startSubtab\":");
	jb_uint(&jb, g_ui.start_subtab);
	jb_raw(&jb, ",\"search\":");
	jb_str(&jb, g_ui.search);
	jb_raw(&jb, ",\"placeTitle\":");
	jb_str(&jb, g_ui.place_title);
	jb_raw(&jb, ",\"activeModal\":");
	jb_str(&jb, g_ui.active_modal);
	jb_raw(&jb, ",\"contextMenu\":{\"open\":");
	jb_bool(&jb, g_ui.context_menu.open);
	jb_raw(&jb, ",\"target\":");
	jb_str(&jb, g_ui.context_menu.target);
	jb_raw(&jb, ",\"x\":");
	{
		char tmp[16];
		snprintf(tmp, sizeof(tmp), "%d", g_ui.context_menu.x);
		jb_raw(&jb, tmp);
	}
	jb_raw(&jb, ",\"y\":");
	{
		char tmp[16];
		snprintf(tmp, sizeof(tmp), "%d", g_ui.context_menu.y);
		jb_raw(&jb, tmp);
	}
	jb_raw(&jb, ",\"targetId\":");
	jb_uint(&jb, g_ui.context_menu.target_id);
	jb_char(&jb, '}');
	jb_raw(&jb, ",\"canUndo\":");
	jb_bool(&jb, g_ui.undo_count > 0u);
	jb_raw(&jb, ",\"canRedo\":");
	jb_bool(&jb, g_ui.redo_count > 0u);
	jb_raw(&jb, ",\"undoCount\":");
	jb_uint(&jb, g_ui.undo_count);
	jb_raw(&jb, ",\"redoCount\":");
	jb_uint(&jb, g_ui.redo_count);
	jb_raw(&jb, ",\"dirty\":");
	jb_bool(&jb, g_ui.dirty);
	jb_raw(&jb, ",\"gizmoTool\":");
	jb_uint(&jb, g_ui.active_tool);

	/* templates (16) */
	jb_raw(&jb, ",\"templates\":[");
	for (uint32_t i = 0u; i < UI_TEMPLATE_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"id\":");
		jb_uint(&jb, k_templates[i].id);
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, k_templates[i].name);
		jb_raw(&jb, ",\"category\":");
		jb_str(&jb, k_templates[i].category);
		jb_raw(&jb, ",\"desc\":");
		jb_str(&jb, k_templates[i].desc);
		jb_raw(&jb, ",\"accent\":");
		jb_str(&jb, k_templates[i].accent);
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* games */
	jb_raw(&jb, ",\"games\":[");
	for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"placeId\":");
		if (ui_is_digits(g_ui.games[i].place_id_str)) {
			jb_raw(&jb, g_ui.games[i].place_id_str);
		} else {
			jb_uint(&jb, g_ui.games[i].place_id);
		}
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, g_ui.games[i].name);
		jb_raw(&jb, ",\"desc\":");
		jb_str(&jb, g_ui.games[i].desc);
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* recent */
	jb_raw(&jb, ",\"recent\":[");
	uint32_t rcount = rbx_ribbon_mw_recent_count(rmw);
	for (uint32_t i = 0u; i < rcount; ++i) {
		const char *rn = rbx_ribbon_mw_recent_at(rmw, i);
		if (i > 0u) jb_char(&jb, ',');
		jb_str(&jb, rn ? rn : "");
	}
	jb_char(&jb, ']');

	/* activeTab & tabs */
	jb_raw(&jb, ",\"activeTab\":");
	jb_uint(&jb, (uint32_t)rmw->active_tab);
	jb_raw(&jb, ",\"tabs\":[");
	for (uint32_t i = 0u; i < UI_TAB_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_str(&jb, k_ribbon_tabs[i].label);
	}
	jb_char(&jb, ']');

	/* ribbonGroups (array per tab) */
	jb_raw(&jb, ",\"ribbonGroups\":[");
	for (uint32_t t = 0u; t < UI_TAB_COUNT; ++t) {
		if (t > 0u) jb_char(&jb, ',');
		jb_char(&jb, '[');
		for (uint32_t g = 0u; g < k_ribbon_tabs[t].group_count; ++g) {
			const RbxRibbonGroupDef *grp = &k_ribbon_tabs[t].groups[g];
			if (g > 0u) jb_char(&jb, ',');
			jb_raw(&jb, "{\"name\":");
			jb_str(&jb, grp->name);
			jb_raw(&jb, ",\"buttons\":[");
			for (uint32_t b = 0u; b < grp->button_count; ++b) {
				const RbxRibbonBtnDef *btn = &grp->buttons[b];
				if (b > 0u) jb_char(&jb, ',');
				jb_raw(&jb, "{\"id\":");
				jb_str(&jb, btn->id);
				jb_raw(&jb, ",\"action\":");
				jb_str(&jb, btn->id);
				jb_raw(&jb, ",\"label\":");
				jb_str(&jb, btn->label);
				jb_raw(&jb, ",\"size\":");
				jb_str(&jb, btn->size);
				jb_raw(&jb, ",\"verb\":");
				jb_uint(&jb, btn->verb);
				jb_raw(&jb, ",\"active\":");
				jb_bool(&jb, btn_is_active(btn->active_kind));
				jb_char(&jb, '}');
			}
			jb_raw(&jb, "]}");
		}
		jb_char(&jb, ']');
	}
	jb_char(&jb, ']');

	/* sysMenu */
	jb_raw(&jb, ",\"sysMenu\":[");
	uint32_t scount = rbx_ribbon_mw_sys_count(rmw);
	for (uint32_t i = 0u; i < scount; ++i) {
		const RbxSystemMenuEntry *e = &rmw->sys_menu[i];
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"action\":");
		jb_str(&jb, e->action_name ? e->action_name : "");
		jb_raw(&jb, ",\"label\":");
		jb_str(&jb, sys_label_for_action(e->action_name));
		jb_raw(&jb, ",\"kind\":");
		jb_uint(&jb, (uint32_t)e->kind);
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* docks */
	jb_raw(&jb, ",\"docks\":{\"explorer\":");
	jb_bool(&jb, g_ui.dock_explorer);
	jb_raw(&jb, ",\"properties\":");
	jb_bool(&jb, g_ui.dock_properties);
	jb_raw(&jb, ",\"output\":");
	jb_bool(&jb, g_ui.dock_output);
	jb_raw(&jb, ",\"commandBar\":");
	jb_bool(&jb, g_ui.dock_command_bar);
	jb_char(&jb, '}');

	/* explorer */
	jb_raw(&jb, ",\"explorer\":[");
	for (uint32_t i = 0u; i < SERVICE_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"id\":");
		jb_uint(&jb, k_services[i].id);
		jb_raw(&jb, ",\"parentId\":");
		jb_uint(&jb, k_services[i].parent_id);
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, k_services[i].name);
		jb_raw(&jb, ",\"className\":");
		jb_str(&jb, k_services[i].class_name);
		jb_raw(&jb, ",\"icon\":");
		jb_str(&jb, k_services[i].icon);
		jb_char(&jb, '}');
	}
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		const RbxScenePart *p = &g_ui.parts[i];
		jb_raw(&jb, ",{\"id\":");
		jb_uint(&jb, p->id);
		jb_raw(&jb, ",\"parentId\":");
		jb_uint(&jb, p->parent_id);
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, p->name);
		jb_raw(&jb, ",\"className\":");
		jb_str(&jb, p->class_name);
		jb_raw(&jb, ",\"icon\":");
		jb_str(&jb, ui_icon_for_class(p->class_name));
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* selectedId, selectedIds & properties */
	jb_raw(&jb, ",\"selectedId\":");
	jb_uint(&jb, g_ui.selected_id);
	jb_raw(&jb, ",\"selectedIds\":[");
	if (g_ui.selected_id_count > 0u && g_ui.selected_ids[0] == g_ui.selected_id) {
		for (uint32_t i = 0u; i < g_ui.selected_id_count; ++i) {
			if (i > 0u) jb_char(&jb, ',');
			jb_uint(&jb, g_ui.selected_ids[i]);
		}
	} else if (g_ui.selected_id > 0u) {
		jb_uint(&jb, g_ui.selected_id);
	}
	jb_char(&jb, ']');
	jb_raw(&jb, ",\"properties\":[");
	uint32_t pfirst = 1u;
	const RbxScenePart *sel_part = ui_find_part(g_ui.selected_id);
	if (sel_part) {
		char val[96];
		const char *parent_name = "Workspace";
		if (sel_part->parent_id == 0u) {
			parent_name = "DataModel";
		} else if (sel_part->parent_id >= ID_PART_BASE) {
			const RbxScenePart *pp = ui_find_part(sel_part->parent_id);
			if (pp) parent_name = pp->name;
		} else {
			const RbxServiceDef *ps = ui_find_service(sel_part->parent_id);
			if (ps) parent_name = ps->name;
		}
		jb_emit_prop(&jb, &pfirst, "Name", sel_part->name);
		jb_emit_prop(&jb, &pfirst, "ClassName", sel_part->class_name);
		jb_emit_prop(&jb, &pfirst, "Parent", parent_name);
		ui_fmt_vec3(val, sizeof(val), sel_part->x, sel_part->y, sel_part->z, 2);
		jb_emit_prop(&jb, &pfirst, "Position", val);
		ui_fmt_vec3(val, sizeof(val), sel_part->sx, sel_part->sy, sel_part->sz, 2);
		jb_emit_prop(&jb, &pfirst, "Size", val);
		ui_fmt_vec3(val, sizeof(val), sel_part->rx, sel_part->ry, sel_part->rz, 2);
		jb_emit_prop(&jb, &pfirst, "Orientation", val);
		ui_fmt_vec3(val, sizeof(val), sel_part->pox, sel_part->poy, sel_part->poz, 2);
		jb_emit_prop(&jb, &pfirst, "PivotOffset", val);
		snprintf(val, sizeof(val), "%u, %u, %u", sel_part->r, sel_part->g, sel_part->b);
		jb_emit_prop(&jb, &pfirst, "Color", val);
		ui_fmt_float(val, sizeof(val), sel_part->transparency, 2);
		jb_emit_prop(&jb, &pfirst, "Transparency", val);
		ui_fmt_float(val, sizeof(val), sel_part->reflectance, 2);
		jb_emit_prop(&jb, &pfirst, "Reflectance", val);
		jb_emit_prop(&jb, &pfirst, "CastShadow", sel_part->cast_shadow ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "Material", sel_part->material);
		jb_emit_prop(&jb, &pfirst, "MaterialVariant", sel_part->material_variant);
		jb_emit_prop(&jb, &pfirst, "Anchored", sel_part->anchored ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "CanCollide", sel_part->can_collide ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "CanTouch", sel_part->can_touch ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "CanQuery", sel_part->can_query ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "Locked", sel_part->locked ? "true" : "false");
		jb_emit_prop(&jb, &pfirst, "Massless", sel_part->massless ? "true" : "false");
		ui_fmt_float(val, sizeof(val), ui_part_mass(sel_part), 2);
		jb_emit_prop(&jb, &pfirst, "Mass", val);
		jb_emit_prop(&jb, &pfirst, "Shape", ui_shape_name(sel_part->shape_idx));
		jb_emit_prop(&jb, &pfirst, "TopSurface", ui_surface_name(sel_part->top_surface));
		jb_emit_prop(&jb, &pfirst, "BottomSurface", ui_surface_name(sel_part->bottom_surface));
		jb_emit_prop(&jb, &pfirst, "FrontSurface", ui_surface_name(sel_part->front_surface));
		jb_emit_prop(&jb, &pfirst, "BackSurface", ui_surface_name(sel_part->back_surface));
		jb_emit_prop(&jb, &pfirst, "LeftSurface", ui_surface_name(sel_part->left_surface));
		jb_emit_prop(&jb, &pfirst, "RightSurface", ui_surface_name(sel_part->right_surface));
		jb_emit_prop(&jb, &pfirst, "CollisionGroup",
		             sel_part->collision_group[0] != '\0' ? sel_part->collision_group : "Default");
		jb_emit_prop(&jb, &pfirst, "Tags", sel_part->tags);
		jb_emit_prop(&jb, &pfirst, "Archivable", sel_part->archivable ? "true" : "false");
		if (strcmp(sel_part->class_name, "Sound") == 0 && sel_part->asset_id[0] != '\0') {
			jb_emit_prop(&jb, &pfirst, "SoundId", sel_part->asset_id);
		} else if (strcmp(sel_part->class_name, "Decal") == 0 || strcmp(sel_part->class_name, "Texture") == 0) {
			if (sel_part->asset_id[0] != '\0') {
				jb_emit_prop(&jb, &pfirst, "Texture", sel_part->asset_id);
			}
			if (sel_part->face_idx != 0u) {
				jb_emit_prop(&jb, &pfirst, "Face", ui_face_name(sel_part->face_idx));
			}
		} else if (ui_is_joint_class(sel_part->class_name) && sel_part->asset_id[0] != '\0') {
			char jp[UI_PART_ASSET_LEN];
			ui_get_joint_part(sel_part->asset_id, 0u, jp, sizeof(jp));
			if (jp[0] != '\0') jb_emit_prop(&jb, &pfirst, "Part0", jp);
			ui_get_joint_part(sel_part->asset_id, 1u, jp, sizeof(jp));
			if (jp[0] != '\0') jb_emit_prop(&jb, &pfirst, "Part1", jp);
		}
	} else {
		const RbxServiceDef *svc = &k_services[0];
		for (uint32_t i = 0u; i < SERVICE_COUNT; ++i) {
			if (k_services[i].id == g_ui.selected_id) {
				svc = &k_services[i];
				break;
			}
		}
		jb_emit_prop(&jb, &pfirst, "Name", svc->name);
		jb_emit_prop(&jb, &pfirst, "ClassName", svc->class_name);
		const char *svc_parent = "DataModel";
		if (svc->parent_id != 0u) {
			const RbxServiceDef *ps = ui_find_service(svc->parent_id);
			if (ps) svc_parent = ps->name;
		}
		jb_emit_prop(&jb, &pfirst, "Parent", svc_parent);
	}
	jb_char(&jb, ']');

	/* output */
	jb_raw(&jb, ",\"output\":[");
	for (uint32_t i = 0u; i < g_ui.output_count; ++i) {
		uint32_t idx = (g_ui.output_head + i) % UI_MAX_OUTPUT;
		if (i > 0u) jb_char(&jb, ',');
		jb_str(&jb, g_ui.output[idx]);
	}
	jb_char(&jb, ']');

	/* camera */
	jb_raw(&jb, ",\"camera\":{\"x\":");
	jb_float(&jb, cam->cframe.pos.x);
	jb_raw(&jb, ",\"y\":");
	jb_float(&jb, cam->cframe.pos.y);
	jb_raw(&jb, ",\"z\":");
	jb_float(&jb, cam->cframe.pos.z);
	jb_raw(&jb, ",\"yaw\":");
	jb_float(&jb, g_ui.cam_yaw);
	jb_raw(&jb, ",\"pitch\":");
	jb_float(&jb, g_ui.cam_pitch);
	jb_raw(&jb, ",\"fovY\":");
	jb_float(&jb, cam->fov_y);
	jb_char(&jb, '}');

	/* parts */
	jb_raw(&jb, ",\"parts\":[");
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		const RbxScenePart *p = &g_ui.parts[i];
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"id\":");
		jb_uint(&jb, p->id);
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, p->name);
		jb_raw(&jb, ",\"className\":");
		jb_str(&jb, p->class_name);
		jb_raw(&jb, ",\"x\":");
		jb_float(&jb, p->x);
		jb_raw(&jb, ",\"y\":");
		jb_float(&jb, p->y);
		jb_raw(&jb, ",\"z\":");
		jb_float(&jb, p->z);
		jb_raw(&jb, ",\"sx\":");
		jb_float(&jb, p->sx);
		jb_raw(&jb, ",\"sy\":");
		jb_float(&jb, p->sy);
		jb_raw(&jb, ",\"sz\":");
		jb_float(&jb, p->sz);
		jb_raw(&jb, ",\"rx\":");
		jb_float(&jb, p->rx);
		jb_raw(&jb, ",\"ry\":");
		jb_float(&jb, p->ry);
		jb_raw(&jb, ",\"rz\":");
		jb_float(&jb, p->rz);
		jb_raw(&jb, ",\"pivotOffset\":[");
		jb_float(&jb, p->pox);
		jb_char(&jb, ',');
		jb_float(&jb, p->poy);
		jb_char(&jb, ',');
		jb_float(&jb, p->poz);
		jb_char(&jb, ']');
		jb_raw(&jb, ",\"r\":");
		jb_uint(&jb, p->r);
		jb_raw(&jb, ",\"g\":");
		jb_uint(&jb, p->g);
		jb_raw(&jb, ",\"b\":");
		jb_uint(&jb, p->b);
		jb_raw(&jb, ",\"material\":");
		jb_str(&jb, p->material);
		jb_raw(&jb, ",\"materialVariant\":");
		jb_str(&jb, p->material_variant);
		jb_raw(&jb, ",\"transparency\":");
		jb_float(&jb, p->transparency);
		jb_raw(&jb, ",\"reflectance\":");
		jb_float(&jb, p->reflectance);
		jb_raw(&jb, ",\"castShadow\":");
		jb_bool(&jb, p->cast_shadow);
		jb_raw(&jb, ",\"anchored\":");
		jb_bool(&jb, p->anchored);
		jb_raw(&jb, ",\"canCollide\":");
		jb_bool(&jb, p->can_collide);
		jb_raw(&jb, ",\"canTouch\":");
		jb_bool(&jb, p->can_touch);
		jb_raw(&jb, ",\"canQuery\":");
		jb_bool(&jb, p->can_query);
		jb_raw(&jb, ",\"locked\":");
		jb_bool(&jb, p->locked);
		jb_raw(&jb, ",\"massless\":");
		jb_bool(&jb, p->massless);
		jb_raw(&jb, ",\"mass\":");
		jb_float(&jb, ui_part_mass(p));
		jb_raw(&jb, ",\"shape\":");
		jb_str(&jb, ui_shape_name(p->shape_idx));
		jb_raw(&jb, ",\"topSurface\":");
		jb_str(&jb, ui_surface_name(p->top_surface));
		jb_raw(&jb, ",\"bottomSurface\":");
		jb_str(&jb, ui_surface_name(p->bottom_surface));
		jb_raw(&jb, ",\"frontSurface\":");
		jb_str(&jb, ui_surface_name(p->front_surface));
		jb_raw(&jb, ",\"backSurface\":");
		jb_str(&jb, ui_surface_name(p->back_surface));
		jb_raw(&jb, ",\"leftSurface\":");
		jb_str(&jb, ui_surface_name(p->left_surface));
		jb_raw(&jb, ",\"rightSurface\":");
		jb_str(&jb, ui_surface_name(p->right_surface));
		jb_raw(&jb, ",\"collisionGroup\":");
		jb_str(&jb, p->collision_group[0] != '\0' ? p->collision_group : "Default");
		jb_raw(&jb, ",\"tags\":");
		jb_emit_tags_array(&jb, p->tags);
		jb_raw(&jb, ",\"archivable\":");
		jb_bool(&jb, p->archivable);
		jb_raw(&jb, ",\"parentId\":");
		jb_uint(&jb, p->parent_id);
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* studioSettings */
	jb_raw(&jb, ",\"studioSettings\":[");
	for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		const char *val = g_ui.studio_settings[i];
		if (i == 0u)
			val = g_ui.dark_theme ? "true" : "false";
		else if (i == 9u)
			val = g_collision_check_enabled ? "true" : "false";
		else if (i == 10u)
			val = g_joint_creation_enabled ? "true" : "false";
		jb_raw(&jb, "{\"key\":");
		jb_str(&jb, k_studio_settings[i].key);
		jb_raw(&jb, ",\"label\":");
		jb_str(&jb, k_studio_settings[i].label);
		jb_raw(&jb, ",\"type\":");
		jb_str(&jb, k_studio_settings[i].type);
		jb_raw(&jb, ",\"category\":");
		jb_str(&jb, k_studio_settings[i].category);
		jb_raw(&jb, ",\"value\":");
		if (strcmp(k_studio_settings[i].type, "bool") == 0) {
			uint32_t bv = 0u;
			(void)ui_parse_bool(val, &bv);
			jb_bool(&jb, bv);
		} else if (strcmp(k_studio_settings[i].type, "number") == 0) {
			float fv = 0.0f;
			const char *vp = val;
			if (ui_parse_float(&vp, &fv)) {
				jb_float(&jb, fv);
			} else {
				jb_raw(&jb, "0");
			}
		} else {
			jb_str(&jb, val);
		}
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* gameSettings */
	jb_raw(&jb, ",\"gameSettings\":{\"name\":");
	jb_str(&jb, g_ui.game_settings.name);
	jb_raw(&jb, ",\"description\":");
	jb_str(&jb, g_ui.game_settings.description);
	jb_raw(&jb, ",\"genre\":");
	jb_str(&jb, g_ui.game_settings.genre);
	jb_raw(&jb, ",\"avatarType\":");
	jb_str(&jb, g_ui.game_settings.avatar_type);
	jb_raw(&jb, ",\"avatarCollision\":");
	jb_str(&jb, g_ui.game_settings.avatar_collision);
	jb_raw(&jb, ",\"avatarAnimation\":");
	jb_str(&jb, g_ui.game_settings.avatar_animation);
	jb_raw(&jb, ",\"playability\":");
	jb_str(&jb, g_ui.game_settings.playability);
	jb_raw(&jb, ",\"maxPlayers\":");
	jb_uint(&jb, g_ui.game_settings.max_players);
	jb_raw(&jb, ",\"gravity\":");
	jb_float(&jb, g_ui.game_settings.gravity);
	jb_raw(&jb, ",\"walkSpeed\":");
	jb_float(&jb, g_ui.game_settings.walk_speed);
	jb_raw(&jb, ",\"jumpPower\":");
	jb_float(&jb, g_ui.game_settings.jump_power);
	jb_raw(&jb, ",\"jumpHeight\":");
	jb_float(&jb, g_ui.game_settings.jump_height);
	jb_raw(&jb, ",\"maxSlopeAngle\":");
	jb_float(&jb, g_ui.game_settings.max_slope_angle);
	jb_raw(&jb, ",\"useJumpPower\":");
	jb_bool(&jb, g_ui.game_settings.use_jump_power);
	jb_raw(&jb, ",\"allowPrivateServers\":");
	jb_bool(&jb, g_ui.game_settings.allow_private_servers);
	jb_raw(&jb, ",\"allowCopying\":");
	jb_bool(&jb, g_ui.game_settings.allow_copying);
	jb_raw(&jb, ",\"apiAccess\":");
	jb_bool(&jb, g_ui.game_settings.api_access);
	jb_raw(&jb, ",\"thirdPartySales\":");
	jb_bool(&jb, g_ui.game_settings.third_party_sales);
	jb_raw(&jb, ",\"thirdPartyTeleports\":");
	jb_bool(&jb, g_ui.game_settings.third_party_teleports);
	jb_raw(&jb, ",\"httpEnabled\":");
	jb_bool(&jb, g_ui.game_settings.http_enabled);
	jb_raw(&jb, ",\"teamCreateEnabled\":");
	jb_bool(&jb, g_ui.game_settings.team_create_enabled);
	jb_char(&jb, '}');

	/* customShortcuts */
	jb_raw(&jb, ",\"customShortcuts\":{");
	for (uint32_t i = 0u; i < g_ui.custom_shortcut_count; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_str(&jb, g_ui.custom_shortcuts[i].action);
		jb_char(&jb, ':');
		jb_str(&jb, g_ui.custom_shortcuts[i].chord);
	}
	jb_char(&jb, '}');

	/* betaFeatures */
	jb_raw(&jb, ",\"betaFeatures\":[");
	for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"key\":");
		jb_str(&jb, k_beta_features[i].key);
		jb_raw(&jb, ",\"label\":");
		jb_str(&jb, k_beta_features[i].label);
		jb_raw(&jb, ",\"enabled\":");
		jb_bool(&jb, g_ui.beta_features[i]);
		jb_char(&jb, '}');
	}
	jb_char(&jb, ']');

	/* plugins */
	jb_raw(&jb, ",\"plugins\":[");
	for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
		if (i > 0u) jb_char(&jb, ',');
		jb_raw(&jb, "{\"id\":");
		jb_str(&jb, k_plugins[i].id);
		jb_raw(&jb, ",\"name\":");
		jb_str(&jb, k_plugins[i].name);
		jb_raw(&jb, ",\"author\":");
		jb_str(&jb, k_plugins[i].author);
		jb_raw(&jb, ",\"version\":");
		jb_str(&jb, k_plugins[i].version);
		jb_raw(&jb, ",\"enabled\":");
		jb_bool(&jb, g_ui.plugins_enabled[i]);
		jb_raw(&jb, ",\"uninstalled\":");
		jb_bool(&jb, g_ui.plugins_uninstalled[i]);
		jb_raw(&jb, ",\"permissions\":{\"scriptInjection\":");
		jb_bool(&jb, (g_ui.plugins_perms[i] & UI_PLUGIN_PERM_SCRIPT_INJECTION) != 0u);
		jb_raw(&jb, ",\"httpRequests\":");
		jb_bool(&jb, (g_ui.plugins_perms[i] & UI_PLUGIN_PERM_HTTP_REQUESTS) != 0u);
		jb_raw(&jb, "}}");
	}
	jb_char(&jb, ']');

	/* stats */
	jb_raw(&jb, ",\"stats\":{\"frameCount\":");
	jb_uint(&jb, rbx_studio_wasm_get_frame_count());
	jb_raw(&jb, ",\"collision\":");
	jb_bool(&jb, rbx_studio_wasm_get_collision_check());
	jb_raw(&jb, ",\"joints\":");
	jb_bool(&jb, rbx_studio_wasm_get_joint_creation());
	jb_raw(&jb, ",\"runState\":");
	jb_uint(&jb, rbx_studio_wasm_get_run_state());
	jb_raw(&jb, ",\"partCount\":");
	jb_uint(&jb, g_ui.part_count);
	jb_raw(&jb, ",\"instanceCount\":");
	jb_uint(&jb, SERVICE_COUNT + g_ui.part_count);
	jb_raw(&jb, ",\"verbDispatches\":");
	jb_uint(&jb, rbx_studio_wasm_get_verb_dispatch_count());
	jb_raw(&jb, ",\"lastVerbId\":");
	jb_uint(&jb, rbx_studio_wasm_get_last_verb_id());
	jb_char(&jb, '}');

	jb_char(&jb, '}');
	if (jb.overflow) {
		ui_copy(g_ui_json, UI_JSON_CAP, "{\"error\":\"ui_json_overflow\",\"truncated\":true}");
	} else if (jb.pos < jb.cap) {
		jb.buf[jb.pos] = '\0';
	} else {
		jb.buf[jb.cap - 1u] = '\0';
	}
	return g_ui_json;
}

uint32_t rbx_ui_driver_undo(void) {
	ensure_init();
	return ui_do_undo();
}

uint32_t rbx_ui_driver_redo(void) {
	ensure_init();
	return ui_do_redo();
}

const char *rbx_studio_wasm_get_active_modal(void) {
	ensure_init();
	return g_ui.active_modal;
}

uint32_t rbx_studio_wasm_get_can_undo(void) {
	ensure_init();
	return g_ui.undo_count > 0u ? 1u : 0u;
}

uint32_t rbx_studio_wasm_get_can_redo(void) {
	ensure_init();
	return g_ui.redo_count > 0u ? 1u : 0u;
}

uint32_t rbx_studio_wasm_get_dirty(void) {
	ensure_init();
	return g_ui.dirty;
}

uint32_t rbx_studio_wasm_get_gizmo_tool(void) {
	ensure_init();
	return g_ui.active_tool;
}

/* ---- Internal bridge helpers for rbxm_insert.c ---- */
void rbx_ui_driver_push_undo(void) {
	ensure_init();
	ui_push_undo();
}

uint32_t rbx_ui_driver_add_node(uint32_t parent_id, const char *name, const char *class_name, float x, float y, float z,
                                float sx, float sy, float sz, uint8_t r, uint8_t g, uint8_t b, float transparency,
                                uint8_t anchored, uint8_t can_collide) {
	ensure_init();
	return ui_add_node_full(parent_id, name, class_name, x, y, z, sx, sy, sz, r, g, b, transparency, anchored,
	                        can_collide, "");
}

void rbx_ui_driver_set_part_props(uint32_t id, float rx, float ry, float rz, const char *material) {
	ensure_init();
	RbxScenePart *p = ui_find_part(id);
	if (!p) return;
	p->rx = rx;
	p->ry = ry;
	p->rz = rz;
	if (material && material[0] != '\0') {
		ui_copy(p->material, UI_PART_MAT_LEN, material);
	}
}

void rbx_ui_driver_select(uint32_t id) {
	ensure_init();
	g_ui.selected_id = id;
	if (id > 0u) {
		g_ui.selected_id_count = 1u;
		g_ui.selected_ids[0] = id;
	} else {
		g_ui.selected_id_count = 0u;
	}
}

void rbx_ui_driver_log(const char *msg) {
	ensure_init();
	ui_log(msg);
}

void rbx_ui_driver_set_dirty(void) {
	ensure_init();
	g_ui.dirty = 1u;
}

uint32_t rbx_ui_driver_part_capacity_left(void) {
	ensure_init();
	return (g_ui.part_count < UI_MAX_PARTS) ? (UI_MAX_PARTS - g_ui.part_count) : 0u;
}

void rbx_ui_driver_clear_scene(void) {
	ensure_init();
	g_ui.part_count = 0u;
	g_ui.next_part_id = ID_PART_BASE;
	ui_set_selected_single(ID_WORKSPACE);
	g_ui.dirty = 0u;
	rbx_wasm_host_set_run_state(0u);
	rbx_rbxm_reset_skybox();
	ui_undo_clear();
	ui_sync_counts();
}

uint32_t rbx_ui_driver_service_id(const char *class_name) {
	if (!class_name || class_name[0] == '\0') return 0u;
	if (strcmp(class_name, "Workspace") == 0) return ID_WORKSPACE;
	if (strcmp(class_name, "Players") == 0) return ID_PLAYERS;
	if (strcmp(class_name, "Lighting") == 0) return ID_LIGHTING;
	if (strcmp(class_name, "MaterialService") == 0) return ID_MATERIAL_SVC;
	if (strcmp(class_name, "ReplicatedFirst") == 0) return ID_REPLICATED_1ST;
	if (strcmp(class_name, "ReplicatedStorage") == 0) return ID_REPLICATED_STR;
	if (strcmp(class_name, "ServerScriptService") == 0) return ID_SERVER_SCRIPT;
	if (strcmp(class_name, "ServerStorage") == 0) return ID_SERVER_STORAGE;
	if (strcmp(class_name, "StarterGui") == 0) return ID_STARTER_GUI;
	if (strcmp(class_name, "StarterPack") == 0) return ID_STARTER_PACK;
	if (strcmp(class_name, "StarterPlayer") == 0) return ID_STARTER_PLAYER;
	if (strcmp(class_name, "StarterCharacterScripts") == 0) return ID_STARTER_CHAR_S;
	if (strcmp(class_name, "StarterPlayerScripts") == 0) return ID_STARTER_PLYR_S;
	if (strcmp(class_name, "Teams") == 0) return ID_TEAMS;
	if (strcmp(class_name, "SoundService") == 0) return ID_SOUND_SERVICE;
	if (strcmp(class_name, "TextChatService") == 0) return ID_TEXT_CHAT_SVC;
	for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
		if (g_ui.parts[i].parent_id == 0u && strcmp(g_ui.parts[i].class_name, class_name) == 0) {
			return g_ui.parts[i].id;
		}
	}
	return 0u;
}
