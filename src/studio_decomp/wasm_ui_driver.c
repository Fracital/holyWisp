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

extern uint8_t g_collision_check_enabled;
extern uint8_t g_joint_creation_enabled;
extern int32_t g_current_brick_color;

/* Freestanding libc provided by wasm_host_api.c */
extern void *memset(void *dst, int c, size_t n);
extern size_t strlen(const char *s);
extern int strcmp(const char *a, const char *b);
extern int snprintf(char *buf, size_t cap, const char *fmt, ...);

/* ---- Limits ---- */
#define UI_JSON_CAP        524288u
#define UI_MAX_GAMES       32u
#define UI_MAX_PARTS       512u
#define UI_MAX_OUTPUT      16u
#define UI_OUTPUT_LEN      160u
#define UI_USER_LEN        64u
#define UI_TITLE_LEN       128u
#define UI_SEARCH_LEN      96u
#define UI_GAME_NAME_LEN   64u
#define UI_GAME_DESC_LEN   128u
#define UI_PART_NAME_LEN   48u
#define UI_PART_CLASS_LEN  24u
#define UI_PART_MAT_LEN    24u
#define UI_PART_ASSET_LEN  64u
#define UI_MODAL_LEN       32u
#define UI_CTX_TARGET_LEN  16u
#define UI_SETTING_VAL_LEN 32u
#define UI_UNDO_CAP        16u
#define UI_TEMPLATE_COUNT  18u
#define UI_TAB_COUNT       6u
#define UI_STUDIO_SETTINGS_COUNT 11u
#define UI_BETA_FEATURES_COUNT   8u
#define UI_PLUGIN_COUNT          4u

/* Explorer root node IDs (parts use IDs >= 100). */
#define ID_WORKSPACE       1u
#define ID_CAMERA          2u
#define ID_TERRAIN         3u
#define ID_PLAYERS         4u
#define ID_LIGHTING        5u
#define ID_MATERIAL_SVC    6u
#define ID_REPLICATED_1ST  7u
#define ID_REPLICATED_STR  8u
#define ID_SERVER_SCRIPT   9u
#define ID_SERVER_STORAGE  10u
#define ID_STARTER_GUI     11u
#define ID_STARTER_PACK    12u
#define ID_STARTER_PLAYER  13u
#define ID_TEAMS           14u
#define ID_SOUND_SERVICE   15u
#define ID_TEXT_CHAT_SVC   16u
#define ID_PART_BASE       100u

typedef struct RbxUiTemplate {
    uint32_t id;
    const char *name;
    const char *category; /* "Theme" or "Gameplay" */
    const char *desc;
    const char *accent;
} RbxUiTemplate;

typedef struct RbxUiGame {
    uint32_t place_id;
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
    uint8_t r, g, b;
    float transparency;
    uint8_t anchored;
    uint8_t can_collide;
    char asset_id[UI_PART_ASSET_LEN];
} RbxScenePart;

typedef struct RbxSceneSnapshot {
    uint32_t part_count;
    uint32_t next_part_id;
    uint32_t selected_id;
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

typedef struct RbxGameSettingsState {
    char name[UI_GAME_NAME_LEN];
    char description[UI_GAME_DESC_LEN];
    char genre[32];
    char avatar_type[16];
    uint32_t max_players;
    float gravity;
    float walk_speed;
    float jump_power;
    uint8_t allow_private_servers;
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

    char studio_settings[UI_STUDIO_SETTINGS_COUNT][UI_SETTING_VAL_LEN];
    uint8_t beta_features[UI_BETA_FEATURES_COUNT];
    uint8_t plugins_enabled[UI_PLUGIN_COUNT];
    RbxGameSettingsState game_settings;
} RbxUiState;

static RbxUiState g_ui;
static RbxSceneSnapshot g_undo_stack[UI_UNDO_CAP];
static RbxSceneSnapshot g_redo_stack[UI_UNDO_CAP];
static char g_ui_json[UI_JSON_CAP];

/* ---- All 18 authentic Roblox Studio 0.578 templates ---- */
static const RbxUiTemplate k_templates[UI_TEMPLATE_COUNT] = {
    { 0u,  "Baseplate",         "Theme",    "Empty sunlit baseplate with a SpawnLocation",     "#4e8bd6" },
    { 1u,  "Classic Baseplate", "Theme",    "Classic stud-textured grey baseplate",            "#7e8794" },
    { 2u,  "Flat Terrain",      "Theme",    "Smooth grassy voxel terrain plane",               "#4f9d58" },
    { 3u,  "Village",           "Theme",    "Cozy hillside village with timber cottages",      "#8a6b4d" },
    { 4u,  "Castle",            "Theme",    "Stone fortress with keep, walls, and courtyard",  "#6e737c" },
    { 5u,  "Suburban",          "Theme",    "Neighborhood street with houses and yards",       "#5da86e" },
    { 6u,  "Racing",            "Gameplay", "Asphalt oval track with checkered start line",    "#d65a4e" },
    { 7u,  "Pirate Island",     "Theme",    "Tropical cove with dock, palms, and ship",        "#2f9aa8" },
    { 8u,  "Western",           "Theme",    "Desert canyon town with saloon and boardwalk",    "#c48244" },
    { 9u,  "City",              "Theme",    "Downtown avenues lined with glass skyscrapers",   "#486b8f" },
    { 10u, "Obby",              "Gameplay", "Obstacle course with floating jump stages",       "#e08a2b" },
    { 11u, "Starting Place",    "Gameplay", "Default starter template with spawn pad",         "#5a82c9" },
    { 12u, "Line Runner",       "Gameplay", "Side-scrolling speed platformer track",           "#4a65d4" },
    { 13u, "Infinite Runner",   "Gameplay", "Three-lane endless runner corridor",              "#8957d6" },
    { 14u, "Move It Simulator", "Gameplay", "Active arena with movement challenge pads",       "#36a39a" },
    { 15u, "Capture The Flag",  "Gameplay", "Symmetrical red vs blue team flag bases",         "#c94f58" },
    { 16u, "Combat",            "Gameplay", "Balanced arena with cover walls and spawns",      "#b84b44" },
    { 17u, "Concert Experience","Theme",    "Outdoor stage with trusses, lights, and crowd",   "#7a4cc2" },
};

/* ---- Ribbon tables from RobloxStudioRibbon.xml (0.578) ---- */
/* HOME (9 groups) */
static const RbxRibbonBtnDef k_home_clipboard[] = {
    { "pasteAction",              "Paste",     "large", 1u,  0u },
    { "copyAction",               "Copy",      "small", 1u,  0u },
    { "cutAction",                "Cut",       "small", 2u,  0u },
    { "duplicateSelectionAction", "Duplicate", "small", 27u, 0u },
};
static const RbxRibbonBtnDef k_home_tools[] = {
    { "advArrowToolAction",         "Select",        "large", 9u, 0u },
    { "advTranslateAction",         "Move",          "large", 9u, 0u },
    { "resizeAction",               "Scale",         "large", 9u, 0u },
    { "advRotateAction",            "Rotate",        "large", 9u, 0u },
    { "draggerMode",                "Dragger Mode",  "small", 9u, 0u },
    { "toggleCollisionCheckAction", "Collisions",    "small", 7u, 1u },
    { "toggleJointCreationAction",  "Join Surfaces", "small", 8u, 2u },
};
static const RbxRibbonBtnDef k_home_terrain[] = {
    { "toggleTerrainToolsDockAction", "Editor", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_home_insert[] = {
    { "luaToolboxAction",   "Toolbox", "large", 0u, 0u },
    { "placePartAction",    "Part",    "large", 3u, 0u },
    { "toggleUIMenuAction", "UI",      "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_home_file[] = {
    { "meshImporterAction", "Import 3D", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_home_edit[] = {
    { "materialManagerAction",   "Material Manager",   "large", 0u, 0u },
    { "materialGeneratorAction", "Material Generator", "large", 0u, 0u },
    { "actionColorSelector",     "Color",              "large", 4u, 0u },
    { "groupSelectionAction",    "Group",              "small", 5u, 0u },
    { "lockAction",              "Lock",               "small", 0u, 0u },
    { "anchorAction",            "Anchor",             "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_home_test[] = {
    { "playGameActionGroup",                    "Play",    "large", 24u, 7u },
    { "simulationToggleAccuratePlaySoloAction", "Current", "large", 0u,  0u },
    { "simulationResumeActionV2",               "Resume",  "large", 0u,  0u },
    { "simulationResetAction",                  "Stop",    "large", 25u, 0u },
};
static const RbxRibbonBtnDef k_home_settings[] = {
    { "luaGameSettingsAction", "Game Settings", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_home_team_test[] = {
    { "startTeamTestAction",   "Team Test", "large", 10u, 0u },
    { "cleanupTeamTestAction", "Exit",      "large", 0u,  0u },
};
static const RbxRibbonGroupDef k_home_groups[] = {
    { "Clipboard", k_home_clipboard, sizeof(k_home_clipboard) / sizeof(k_home_clipboard[0]) },
    { "Tools",     k_home_tools,     sizeof(k_home_tools) / sizeof(k_home_tools[0]) },
    { "Terrain",   k_home_terrain,   sizeof(k_home_terrain) / sizeof(k_home_terrain[0]) },
    { "Insert",    k_home_insert,    sizeof(k_home_insert) / sizeof(k_home_insert[0]) },
    { "File",      k_home_file,      sizeof(k_home_file) / sizeof(k_home_file[0]) },
    { "Edit",      k_home_edit,      sizeof(k_home_edit) / sizeof(k_home_edit[0]) },
    { "Test",      k_home_test,      sizeof(k_home_test) / sizeof(k_home_test[0]) },
    { "Settings",  k_home_settings,  sizeof(k_home_settings) / sizeof(k_home_settings[0]) },
    { "Team Test", k_home_team_test, sizeof(k_home_team_test) / sizeof(k_home_team_test[0]) },
};

/* MODEL (10 groups) */
static const RbxRibbonBtnDef k_model_tools[] = {
    { "advArrowToolAction",         "Select",        "large", 9u, 0u },
    { "advTranslateAction",         "Move",          "large", 9u, 0u },
    { "resizeAction",               "Scale",         "large", 9u, 0u },
    { "advRotateAction",            "Rotate",        "large", 9u, 0u },
    { "Transform",                  "Transform",     "large", 9u, 0u },
    { "draggerMode",                "Dragger Mode",  "small", 9u, 0u },
    { "toggleCollisionCheckAction", "Collisions",    "small", 7u, 1u },
    { "toggleJointCreationAction",  "Join Surfaces", "small", 8u, 2u },
};
static const RbxRibbonBtnDef k_model_snap[] = {
    { "toggleRotateGridAction",   "Rotate",          "small", 0u, 0u },
    { "toggleDragGridAction",     "Move",            "small", 0u, 0u },
    { "setRotateIncrementAction", "Rotate Studs",    "small", 0u, 0u },
    { "setDragGridIncrementAction","Move Studs",     "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_pivot[] = {
    { "editPivotAction",       "Edit Pivot", "large", 0u, 0u },
    { "togglePivotSnapAction", "Snap",       "small", 0u, 0u },
    { "clearPivotAction",      "Reset",      "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_alignment[] = {
    { "alignToolAction", "Align Tool", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_ui[] = {
    { "RobloxUIEditor", "UI Editor", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_parts[] = {
    { "placePartAction",       "Part",             "large", 3u, 0u },
    { "materialManagerAction", "Material Manager", "large", 0u, 0u },
    { "actionColorSelector",   "Color",            "large", 4u, 0u },
    { "groupSelectionAction",  "Group",            "small", 5u, 0u },
    { "lockAction",            "Lock",             "small", 0u, 0u },
    { "anchorAction",          "Anchor",           "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_solid[] = {
    { "unionSelectionAction",     "Union",     "large", 0u, 0u },
    { "intersectSelectionAction", "Intersect", "large", 0u, 0u },
    { "negateSelectionAction",    "Negate",    "large", 0u, 0u },
    { "separateSelectionAction",  "Separate",  "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_constraints[] = {
    { "createConstraintAction",      "Create",       "large", 0u, 0u },
    { "showWeldsAction",             "Show Welds",   "small", 0u, 0u },
    { "showConstraintDetailsAction", "Details",      "small", 0u, 0u },
    { "constraintDrawOnTopAction",   "Draw On Top",  "small", 0u, 0u },
    { "constraintGizmoScaleAction",  "Scale",        "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_gameplay[] = {
    { "actionParticleEffects", "Effects", "large", 0u, 0u },
    { "insertBasicObject",     "Spawn",   "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_model_advanced[] = {
    { "toggleBasicObjectsDockAction", "Insert Object",    "large", 3u, 0u },
    { "insertModelAction",            "Model",            "large", 0u, 0u },
    { "insertServiceAction",          "Service",          "large", 0u, 0u },
    { "collisionGroupsEditorAction",  "Collision Groups", "large", 0u, 0u },
    { "executeScriptAction",          "Run Script",       "large", 0u, 0u },
};
static const RbxRibbonGroupDef k_model_groups[] = {
    { "Tools",          k_model_tools,       sizeof(k_model_tools) / sizeof(k_model_tools[0]) },
    { "Snap to Grid",   k_model_snap,        sizeof(k_model_snap) / sizeof(k_model_snap[0]) },
    { "Pivot",          k_model_pivot,       sizeof(k_model_pivot) / sizeof(k_model_pivot[0]) },
    { "Alignment",      k_model_alignment,   sizeof(k_model_alignment) / sizeof(k_model_alignment[0]) },
    { "UI",             k_model_ui,          sizeof(k_model_ui) / sizeof(k_model_ui[0]) },
    { "Parts",          k_model_parts,       sizeof(k_model_parts) / sizeof(k_model_parts[0]) },
    { "Solid Modeling", k_model_solid,       sizeof(k_model_solid) / sizeof(k_model_solid[0]) },
    { "Constraints",    k_model_constraints, sizeof(k_model_constraints) / sizeof(k_model_constraints[0]) },
    { "Gameplay",       k_model_gameplay,    sizeof(k_model_gameplay) / sizeof(k_model_gameplay[0]) },
    { "Advanced",       k_model_advanced,    sizeof(k_model_advanced) / sizeof(k_model_advanced[0]) },
};

/* AVATAR (7 groups) */
static const RbxRibbonBtnDef k_avatar_tools[] = {
    { "advArrowToolAction",         "Select",        "large", 9u, 0u },
    { "advTranslateAction",         "Move",          "large", 9u, 0u },
    { "resizeAction",               "Scale",         "large", 9u, 0u },
    { "advRotateAction",            "Rotate",        "large", 9u, 0u },
    { "Transform",                  "Transform",     "large", 9u, 0u },
    { "draggerMode",                "Dragger Mode",  "small", 9u, 0u },
    { "toggleCollisionCheckAction", "Collisions",    "small", 7u, 1u },
    { "toggleJointCreationAction",  "Join Surfaces", "small", 8u, 2u },
};
static const RbxRibbonBtnDef k_avatar_snap[] = {
    { "toggleRotateGridAction",    "Rotate",       "small", 0u, 0u },
    { "toggleDragGridAction",      "Move",         "small", 0u, 0u },
    { "setRotateIncrementAction",  "Rotate Studs", "small", 0u, 0u },
    { "setDragGridIncrementAction","Move Studs",   "small", 0u, 0u },
};
static const RbxRibbonBtnDef k_avatar_accessory[] = {
    { "layeredClothingEditorAction", "Accessory Fitting Tool", "large", 0u, 0u },
    { "createAccessoryAction",       "Accessory",              "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_avatar_file[] = {
    { "meshImporterAction", "Import 3D", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_avatar_rig[] = {
    { "rigBuilderAction", "Build Rig", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_avatar_animation[] = {
    { "animationEditorAction", "Animation Editor", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_avatar_unify[] = {
    { "r15migratorAction",   "R15 Migrator", "large", 0u, 0u },
    { "robloxClassicAction", "Avatar Setup", "large", 0u, 0u },
};
static const RbxRibbonGroupDef k_avatar_groups[] = {
    { "Tools",              k_avatar_tools,     sizeof(k_avatar_tools) / sizeof(k_avatar_tools[0]) },
    { "Snap to Grid",       k_avatar_snap,      sizeof(k_avatar_snap) / sizeof(k_avatar_snap[0]) },
    { "Accessory",          k_avatar_accessory, sizeof(k_avatar_accessory) / sizeof(k_avatar_accessory[0]) },
    { "File",               k_avatar_file,      sizeof(k_avatar_file) / sizeof(k_avatar_file[0]) },
    { "Rig",                k_avatar_rig,       sizeof(k_avatar_rig) / sizeof(k_avatar_rig[0]) },
    { "Animation",          k_avatar_animation, sizeof(k_avatar_animation) / sizeof(k_avatar_animation[0]) },
    { "Avatar Unification", k_avatar_unify,     sizeof(k_avatar_unify) / sizeof(k_avatar_unify[0]) },
};

/* TEST (4 groups) */
static const RbxRibbonBtnDef k_test_sim[] = {
    { "playGameActionGroup",                    "Play",    "large", 24u, 7u },
    { "simulationToggleAccuratePlaySoloAction", "Current", "large", 0u,  0u },
    { "simulationPauseActionV2",                "Pause",   "large", 0u,  0u },
    { "simulationResumeActionV2",               "Resume",  "large", 0u,  0u },
    { "simulationResetAction",                  "Stop",    "large", 25u, 0u },
};
static const RbxRibbonBtnDef k_test_clients[] = {
    { "startServerAndPlayersAction",    "Start",   "large", 10u, 0u },
    { "serverMode",                     "Server",  "small", 0u,  0u },
    { "playersMode",                    "Players", "small", 0u,  0u },
    { "cleanupServersAndPlayersAction", "Cleanup", "large", 0u,  0u },
};
static const RbxRibbonBtnDef k_test_emulation[] = {
    { "deviceEmulatorToggleAction", "Device", "large", 0u, 0u },
    { "playerEmulatorToggleAction", "Player", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_test_audio[] = {
    { "audioToggleAction", "Mute", "large", 0u, 0u },
};
static const RbxRibbonGroupDef k_test_groups[] = {
    { "Simulation",          k_test_sim,       sizeof(k_test_sim) / sizeof(k_test_sim[0]) },
    { "Clients and Servers", k_test_clients,   sizeof(k_test_clients) / sizeof(k_test_clients[0]) },
    { "Emulation",           k_test_emulation, sizeof(k_test_emulation) / sizeof(k_test_emulation[0]) },
    { "Audio",               k_test_audio,     sizeof(k_test_audio) / sizeof(k_test_audio[0]) },
};

/* VIEW (5 groups) */
static const RbxRibbonBtnDef k_view_show[] = {
    { "toggleObjectExplorerDockAction",         "Explorer",          "large", 20u, 3u },
    { "togglePropertiesDockAction",             "Properties",        "large", 21u, 4u },
    { "toggleAssetManagerDockAction",           "Asset Manager",     "small", 0u,  0u },
    { "luaToolboxAction",                       "Toolbox",           "small", 0u,  0u },
    { "objectBrowserAction",                    "Object Browser",    "small", 0u,  0u },
    { "toggleOutputWindowDockAction",           "Output",            "small", 22u, 5u },
    { "toggleScriptAnalysisDockAction",         "Script Analysis",   "small", 0u,  0u },
    { "toggleCodeSnippetsDockAction",           "Code Snippets",     "small", 0u,  0u },
    { "viewCommandBarAction",                   "Command Bar",       "small", 23u, 6u },
    { "toggleDiagnosticsDockAction",            "Diagnostics",       "small", 0u,  0u },
    { "toggleTaskSchedulerDockAction",          "Task Scheduler",    "small", 0u,  0u },
    { "toggleScriptPerformanceDockAction",      "Script Performance","small", 0u,  0u },
    { "toggleFindReplaceWidgetAction",          "Find All / Replace","small", 0u,  0u },
    { "toggleTeamCreateDockAction",             "Team Create",       "small", 0u,  0u },
    { "toggleScriptRecoveryDockAction",         "Script Recovery",   "small", 0u,  0u },
    { "toggleTerrainToolsDockAliasAction",      "Terrain Editor",    "small", 0u,  0u },
    { "toggleDraftsDockAction",                 "Drafts",            "small", 0u,  0u },
    { "toggleChatDockAction",                   "Chat",              "small", 0u,  0u },
    { "toggleStudioInternalDebuggerDockAction", "Internal Debugger", "small", 0u,  0u },
    { "toggleTagEditorDockAction",              "Tag Editor",        "small", 0u,  0u },
    { "callStackDockWidgetActionV2",            "Call Stack",        "small", 0u,  0u },
    { "breakpointsDockWidgetActionV2",          "Breakpoints",       "small", 0u,  0u },
    { "watchDockWidgetActionV2",                "Watch",             "small", 0u,  0u },
    { "remoteDebugDockWidgetAction",            "Remote Debugger",   "small", 0u,  0u },
};
static const RbxRibbonBtnDef k_view_layouts[] = {
    { "layoutMenu", "Layouts", "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_view_actions[] = {
    { "viewSelectorAction",                  "View Selector",       "large", 0u, 0u },
    { "toggleGlobalWindControlDockAction",   "Global Wind",         "large", 0u, 0u },
    { "actionFullScreen",                    "Full Screen",         "large", 0u, 0u },
    { "screenShotAction",                    "Screen Shot",         "large", 0u, 0u },
    { "toggleVideoRecordAction",             "Video",               "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_view_settings[] = {
    { "gridSizeToTwoAction",                         "2 Studs",             "small", 0u, 0u },
    { "gridSizeToFourAction",                        "4 Studs",             "small", 0u, 0u },
    { "gridSizeToSixteenAction",                     "16 Studs",            "small", 0u, 0u },
    { "toggle3DGridAction",                          "Show Grid",           "large", 0u, 0u },
    { "toggleGridMaterialAction",                    "Grid Material",       "large", 0u, 0u },
    { "toggleWireframeRenderingAction",              "Wireframe Rendering", "large", 0u, 0u },
    { "toggleUIVisibilityAction",                    "UI Visibility",       "large", 0u, 0u },
    { "switchWindowsMenu",                           "Switch Windows",      "large", 0u, 0u },
    { "DEPRECATED_toggleBoundingBoxVisibilityAction","Bounding Boxes",      "large", 0u, 0u },
    { "selectionRenderModeGroup",                    "Selection Style",     "large", 0u, 0u },
};
static const RbxRibbonBtnDef k_view_stats[] = {
    { "testStatsAction",        "Stats",   "small", 0u, 0u },
    { "testRenderStatsAction",  "Render",  "small", 0u, 0u },
    { "testPhysicsStatsAction", "Physics", "small", 0u, 0u },
    { "testNetworkStatsAction", "Network", "small", 0u, 0u },
    { "testSummaryStatsAction", "Summary", "small", 0u, 0u },
    { "testClearStatsAction",   "Clear",   "large", 0u, 0u },
};
static const RbxRibbonGroupDef k_view_groups[] = {
    { "Show",     k_view_show,     sizeof(k_view_show) / sizeof(k_view_show[0]) },
    { "Layouts",  k_view_layouts,  sizeof(k_view_layouts) / sizeof(k_view_layouts[0]) },
    { "Actions",  k_view_actions,  sizeof(k_view_actions) / sizeof(k_view_actions[0]) },
    { "Settings", k_view_settings, sizeof(k_view_settings) / sizeof(k_view_settings[0]) },
    { "Stats",    k_view_stats,    sizeof(k_view_stats) / sizeof(k_view_stats[0]) },
};

/* PLUGINS (1 group) */
static const RbxRibbonBtnDef k_plugins_tools[] = {
    { "managePluginsAction",     "Manage Plugins", "large", 0u, 0u },
    { "openPluginsFolderAction", "Plugins Folder", "large", 0u, 0u },
};
static const RbxRibbonGroupDef k_plugins_groups[] = {
    { "Tools", k_plugins_tools, sizeof(k_plugins_tools) / sizeof(k_plugins_tools[0]) },
};

static const RbxRibbonTabDef k_ribbon_tabs[UI_TAB_COUNT] = {
    { "HOME",    k_home_groups,    sizeof(k_home_groups) / sizeof(k_home_groups[0]) },
    { "MODEL",   k_model_groups,   sizeof(k_model_groups) / sizeof(k_model_groups[0]) },
    { "AVATAR",  k_avatar_groups,  sizeof(k_avatar_groups) / sizeof(k_avatar_groups[0]) },
    { "TEST",    k_test_groups,    sizeof(k_test_groups) / sizeof(k_test_groups[0]) },
    { "VIEW",    k_view_groups,    sizeof(k_view_groups) / sizeof(k_view_groups[0]) },
    { "PLUGINS", k_plugins_groups, sizeof(k_plugins_groups) / sizeof(k_plugins_groups[0]) },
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
    { ID_WORKSPACE,      0u, "Workspace",             "Workspace",             "workspace" },
    { ID_CAMERA,         1u, "Camera",                "Camera",                "camera" },
    { ID_TERRAIN,        1u, "Terrain",               "Terrain",               "terrain" },
    { ID_PLAYERS,        0u, "Players",               "Players",               "players" },
    { ID_LIGHTING,       0u, "Lighting",              "Lighting",              "lighting" },
    { ID_MATERIAL_SVC,   0u, "MaterialService",       "MaterialService",       "material" },
    { ID_REPLICATED_1ST, 0u, "ReplicatedFirst",       "ReplicatedFirst",       "folder" },
    { ID_REPLICATED_STR, 0u, "ReplicatedStorage",     "ReplicatedStorage",     "folder" },
    { ID_SERVER_SCRIPT,  0u, "ServerScriptService",   "ServerScriptService",   "script" },
    { ID_SERVER_STORAGE, 0u, "ServerStorage",         "ServerStorage",         "folder" },
    { ID_STARTER_GUI,    0u, "StarterGui",            "StarterGui",            "gui" },
    { ID_STARTER_PACK,   0u, "StarterPack",           "StarterPack",           "folder" },
    { ID_STARTER_PLAYER, 0u, "StarterPlayer",         "StarterPlayer",         "players" },
    { ID_TEAMS,          0u, "Teams",                 "Teams",                 "folder" },
    { ID_SOUND_SERVICE,  0u, "SoundService",          "SoundService",          "sound" },
    { ID_TEXT_CHAT_SVC,  0u, "TextChatService",       "TextChatService",       "chat" },
};

#define SERVICE_COUNT (uint32_t)(sizeof(k_services) / sizeof(k_services[0]))

/* ---- BrickColor-ish palette for Insert / Color cycle ---- */
static const uint8_t k_part_palette[8][3] = {
    { 163u, 162u, 165u }, /* Medium stone grey */
    {  13u, 105u, 172u }, /* Bright blue */
    { 196u,  40u,  28u }, /* Bright red */
    {  75u, 151u,  75u }, /* Bright green */
    { 245u, 205u,  48u }, /* Bright yellow */
    { 218u, 133u,  65u }, /* Bright orange */
    { 107u,  50u, 124u }, /* Bright violet */
    { 229u, 228u, 223u }, /* Institutional white */
};

/* ---- Valid modal names ---- */
static const char *const k_valid_modals[] = {
    "studio_settings",
    "game_settings",
    "publish_to_roblox",
    "open_from_roblox",
    "beta_features",
    "customize_shortcuts",
    "manage_plugins",
    "about_studio",
    "insert_object",
    "color_picker",
    "material_picker",
};
#define VALID_MODAL_COUNT (uint32_t)(sizeof(k_valid_modals) / sizeof(k_valid_modals[0]))

/* ---- Default Studio Settings ---- */
static const RbxStudioSettingDef k_studio_settings[UI_STUDIO_SETTINGS_COUNT] = {
    { "darkTheme",            "Dark Theme",                "bool",   "false", "Studio"  },
    { "showGrid",             "Show Grid",                 "bool",   "true",  "Grid"    },
    { "snapToGrid",           "Snap to Grid",              "bool",   "true",  "Grid"    },
    { "moveIncrement",        "Move Increment",            "number", "1",     "Grid"    },
    { "rotateIncrement",      "Rotate Increment",          "number", "45",    "Grid"    },
    { "autoSave",             "Auto-Save Enabled",         "bool",   "true",  "Studio"  },
    { "autoSaveInterval",     "Auto-Save Interval (min)",  "number", "5",     "Studio"  },
    { "showOutputTimestamps", "Show Output Timestamps",    "bool",   "false", "Studio"  },
    { "cameraSpeed",          "Camera Speed",              "number", "1.5",   "Camera"  },
    { "collisionCheck",       "Collisions",                "bool",   "false", "Physics" },
    { "joinSurfaces",         "Join Surfaces",             "bool",   "true",  "Physics" },
};

/* ---- Default Beta Features ---- */
static const RbxBetaFeatureDef k_beta_features[UI_BETA_FEATURES_COUNT] = {
    { "futureLighting",      "Future Is Bright Lighting",  0u },
    { "newDraggers",         "New Lua Draggers",           1u },
    { "materials2022",       "Materials 2022",             1u },
    { "uiStyling",           "UI Styling & Flex Layout",   0u },
    { "newTextChat",         "New TextChatService",        1u },
    { "volumetricAudio",     "Volumetric Audio",           0u },
    { "characterController", "Physics Character Controller", 0u },
    { "upgradeTools",        "Upgraded Animation Tools",   0u },
};

/* ---- Built-in Plugins ---- */
static const RbxPluginDef k_plugins[UI_PLUGIN_COUNT] = {
    { "builtin_rig",     "Rig Builder",      "Roblox", "1.2.0", 1u },
    { "builtin_anim",    "Animation Editor", "Roblox", "2.4.1", 1u },
    { "builtin_terrain", "Terrain Editor",   "Roblox", "1.8.0", 1u },
    { "builtin_toolbox", "Toolbox",          "Roblox", "3.0.4", 1u },
};

/* ---- Allowed insert object classes ---- */
static const char *const k_insert_classes[] = {
    "Part", "WedgePart", "Sphere", "Cylinder", "SpawnLocation",
    "Script", "LocalScript", "Folder", "Model",
    "PointLight", "Sound", "Decal",
};
#define INSERT_CLASS_COUNT (uint32_t)(sizeof(k_insert_classes) / sizeof(k_insert_classes[0]))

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
    if (strcmp(s, "1") == 0 || strcmp(s, "true") == 0 || strcmp(s, "on") == 0 || strcmp(s, "yes") == 0) {
        *out = 1u;
        return 1u;
    }
    if (strcmp(s, "0") == 0 || strcmp(s, "false") == 0 || strcmp(s, "off") == 0 || strcmp(s, "no") == 0) {
        *out = 0u;
        return 1u;
    }
    return 0u;
}

static uint32_t ui_parse_int(const char **sp, int32_t *out) {
    const char *s = ui_skip_ws(*sp);
    if (!s || *s == '\0') return 0u;
    int32_t sign = 1;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    if (*s < '0' || *s > '9') return 0u;
    int32_t val = 0;
    while (*s >= '0' && *s <= '9') {
        val = val * 10 + (int32_t)(*s - '0');
        s++;
    }
    *out = val * sign;
    *sp = s;
    return 1u;
}

static uint32_t ui_parse_float(const char **sp, float *out) {
    const char *s = ui_skip_ws(*sp);
    if (!s || *s == '\0') return 0u;
    float sign = 1.0f;
    if (*s == '-') { sign = -1.0f; s++; }
    else if (*s == '+') { s++; }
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
    for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
        dst->parts[i] = g_ui.parts[i];
    }
}

static void ui_snapshot_restore(const RbxSceneSnapshot *src) {
    g_ui.part_count = src->part_count;
    g_ui.next_part_id = src->next_part_id;
    g_ui.selected_id = src->selected_id;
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
}

static void ui_push_undo(void) {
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
    if (g_ui.undo_count == 0u) {
        ui_log("Nothing to undo.");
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
    ui_log("Undo.");
    return 1u;
}

static uint32_t ui_do_redo(void) {
    if (g_ui.redo_count == 0u) {
        ui_log("Nothing to redo.");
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
    ui_log("Redo.");
    return 1u;
}

static uint32_t ui_add_node_full(uint32_t parent_id, const char *name, const char *class_name,
                                 float x, float y, float z,
                                 float sx, float sy, float sz,
                                 uint8_t r, uint8_t g, uint8_t b,
                                 float transparency,
                                 uint8_t anchored, uint8_t can_collide,
                                 const char *asset_id) {
    if (g_ui.part_count >= UI_MAX_PARTS) {
        return 0u;
    }
    RbxScenePart *p = &g_ui.parts[g_ui.part_count++];
    p->id = g_ui.next_part_id++;
    p->parent_id = parent_id ? parent_id : ID_WORKSPACE;
    ui_copy(p->name, UI_PART_NAME_LEN, name ? name : "Part");
    ui_copy(p->class_name, UI_PART_CLASS_LEN, class_name ? class_name : "Part");
    ui_copy(p->material, UI_PART_MAT_LEN, "Plastic");
    p->x = x; p->y = y; p->z = z;
    p->sx = sx; p->sy = sy; p->sz = sz;
    p->r = r; p->g = g; p->b = b;
    p->transparency = ui_clampf(transparency, 0.0f, 1.0f);
    p->anchored = anchored ? 1u : 0u;
    p->can_collide = can_collide ? 1u : 0u;
    ui_copy(p->asset_id, UI_PART_ASSET_LEN, asset_id ? asset_id : "");
    ui_sync_counts();
    return p->id;
}

static uint32_t ui_add_part(const char *name, const char *class_name,
                            float x, float y, float z,
                            float sx, float sy, float sz,
                            uint8_t r, uint8_t g, uint8_t b,
                            uint8_t anchored, uint8_t can_collide) {
    uint32_t pid = ui_add_node_full(ID_WORKSPACE, name, class_name,
                                    x, y, z, sx, sy, sz, r, g, b,
                                    0.0f, anchored, can_collide, "");
    if (!pid) {
        ui_log("Part limit reached (512).");
    }
    return pid;
}

static const char *ui_icon_for_class(const char *cls) {
    if (!cls) return "part";
    if (strcmp(cls, "SpawnLocation") == 0) return "spawn";
    if (strcmp(cls, "Model") == 0) return "model";
    if (strcmp(cls, "Folder") == 0) return "folder";
    if (strcmp(cls, "Script") == 0) return "script";
    if (strcmp(cls, "LocalScript") == 0) return "localscript";
    if (strcmp(cls, "ModuleScript") == 0) return "modulescript";
    if (strcmp(cls, "Sound") == 0) return "sound";
    if (strcmp(cls, "Decal") == 0) return "decal";
    if (strcmp(cls, "Tool") == 0) return "tool";
    if (strcmp(cls, "Humanoid") == 0) return "humanoid";
    if (strcmp(cls, "PointLight") == 0) return "light";
    return "part";
}

static void ui_clear_parts(void) {
    g_ui.part_count = 0u;
    g_ui.next_part_id = ID_PART_BASE;
    g_ui.selected_id = ID_WORKSPACE;
    ui_undo_clear();
    g_ui.dirty = 0u;
    ui_sync_counts();
}

static void ui_build_template_scene(uint32_t tmpl_id) {
    ui_clear_parts();
    /* Baseplate */
    uint8_t br = 100u, bg = 103u, bb = 108u;
    float bsx = 256.0f, bsy = 4.0f, bsz = 256.0f;
    if (tmpl_id == 1u) { br = 163u; bg = 162u; bb = 165u; } /* Classic */
    else if (tmpl_id == 2u || tmpl_id == 3u || tmpl_id == 5u) { br = 75u; bg = 132u; bb = 68u; } /* Grass */
    else if (tmpl_id == 7u) { br = 44u; bg = 134u; bb = 168u; } /* Water */
    else if (tmpl_id == 8u) { br = 194u; bg = 148u; bb = 96u; } /* Desert */
    else if (tmpl_id == 9u || tmpl_id == 6u) { br = 72u; bg = 74u; bb = 78u; } /* Asphalt */
    else if (tmpl_id == 17u) { br = 54u; bg = 58u; bb = 66u; } /* Stage ground */

    (void)ui_add_part("Baseplate", "Part", 0.0f, -2.0f, 0.0f, bsx, bsy, bsz, br, bg, bb, 1u, 1u);
    uint32_t spawn_id = ui_add_part("SpawnLocation", "SpawnLocation", 0.0f, 0.5f, 0.0f, 12.0f, 1.0f, 12.0f, 200u, 202u, 206u, 1u, 1u);

    switch (tmpl_id) {
    case 3u: /* Village */
        (void)ui_add_part("CottageWall", "Part", -18.0f, 5.0f, -14.0f, 14.0f, 10.0f, 12.0f, 212u, 198u, 174u, 1u, 1u);
        (void)ui_add_part("CottageRoof", "WedgePart", -18.0f, 12.0f, -14.0f, 16.0f, 5.0f, 14.0f, 152u, 72u, 52u, 1u, 1u);
        (void)ui_add_part("TownWell", "Part", 14.0f, 2.5f, -10.0f, 6.0f, 5.0f, 6.0f, 130u, 132u, 138u, 1u, 1u);
        break;
    case 4u: /* Castle */
        (void)ui_add_part("KeepTower", "Part", 0.0f, 14.0f, -24.0f, 18.0f, 28.0f, 18.0f, 138u, 140u, 146u, 1u, 1u);
        (void)ui_add_part("WestWall", "Part", -22.0f, 8.0f, -24.0f, 26.0f, 16.0f, 4.0f, 128u, 130u, 136u, 1u, 1u);
        (void)ui_add_part("EastWall", "Part", 22.0f, 8.0f, -24.0f, 26.0f, 16.0f, 4.0f, 128u, 130u, 136u, 1u, 1u);
        break;
    case 5u: /* Suburban */
        (void)ui_add_part("HouseA", "Part", -20.0f, 6.0f, -18.0f, 16.0f, 12.0f, 14.0f, 224u, 212u, 188u, 1u, 1u);
        (void)ui_add_part("HouseB", "Part", 20.0f, 6.0f, -18.0f, 16.0f, 12.0f, 14.0f, 178u, 198u, 214u, 1u, 1u);
        (void)ui_add_part("Road", "Part", 0.0f, 0.1f, 18.0f, 120.0f, 0.2f, 16.0f, 64u, 66u, 72u, 1u, 1u);
        break;
    case 6u: /* Racing */
        (void)ui_add_part("StartArch", "Part", 0.0f, 8.0f, -16.0f, 28.0f, 2.0f, 2.0f, 218u, 64u, 56u, 1u, 1u);
        (void)ui_add_part("LeftPillar", "Part", -13.0f, 4.0f, -16.0f, 2.0f, 8.0f, 2.0f, 232u, 232u, 236u, 1u, 1u);
        (void)ui_add_part("RightPillar", "Part", 13.0f, 4.0f, -16.0f, 2.0f, 8.0f, 2.0f, 232u, 232u, 236u, 1u, 1u);
        break;
    case 7u: /* Pirate Island */
        (void)ui_add_part("SandIsland", "Part", 0.0f, 0.8f, -14.0f, 46.0f, 2.4f, 42.0f, 224u, 200u, 142u, 1u, 1u);
        (void)ui_add_part("Dock", "Part", 0.0f, 0.6f, 14.0f, 8.0f, 1.0f, 24.0f, 134u, 96u, 62u, 1u, 1u);
        (void)ui_add_part("TreasureChest", "Part", 10.0f, 2.8f, -18.0f, 4.0f, 2.4f, 3.0f, 184u, 128u, 44u, 1u, 1u);
        break;
    case 8u: /* Western */
        (void)ui_add_part("Saloon", "Part", -18.0f, 7.0f, -16.0f, 18.0f, 14.0f, 14.0f, 166u, 114u, 68u, 1u, 1u);
        (void)ui_add_part("SheriffOffice", "Part", 18.0f, 6.0f, -16.0f, 14.0f, 12.0f, 12.0f, 148u, 102u, 62u, 1u, 1u);
        break;
    case 9u: /* City */
        (void)ui_add_part("TowerA", "Part", -24.0f, 22.0f, -24.0f, 16.0f, 44.0f, 16.0f, 96u, 124u, 152u, 1u, 1u);
        (void)ui_add_part("TowerB", "Part", 24.0f, 18.0f, -22.0f, 16.0f, 36.0f, 16.0f, 118u, 136u, 158u, 1u, 1u);
        (void)ui_add_part("Plaza", "Part", 0.0f, 0.2f, -10.0f, 28.0f, 0.4f, 28.0f, 188u, 190u, 194u, 1u, 1u);
        break;
    case 10u: /* Obby */
        (void)ui_add_part("Stage1", "Part", 0.0f, 2.0f, -14.0f, 8.0f, 1.5f, 8.0f, 232u, 136u, 44u, 1u, 1u);
        (void)ui_add_part("Stage2", "Part", 0.0f, 4.0f, -26.0f, 8.0f, 1.5f, 8.0f, 240u, 200u, 48u, 1u, 1u);
        (void)ui_add_part("Stage3", "Part", 0.0f, 6.0f, -38.0f, 8.0f, 1.5f, 8.0f, 75u, 175u, 85u, 1u, 1u);
        (void)ui_add_part("FinishPad", "Part", 0.0f, 8.0f, -52.0f, 12.0f, 1.5f, 12.0f, 48u, 138u, 218u, 1u, 1u);
        break;
    case 12u: /* Line Runner */
    case 13u: /* Infinite Runner */
        (void)ui_add_part("Track", "Part", 0.0f, 0.5f, -32.0f, 18.0f, 1.0f, 72.0f, 124u, 128u, 148u, 1u, 1u);
        (void)ui_add_part("Barrier1", "Part", -4.0f, 2.5f, -20.0f, 4.0f, 3.0f, 2.0f, 214u, 68u, 64u, 1u, 1u);
        (void)ui_add_part("Barrier2", "Part", 4.0f, 2.5f, -36.0f, 4.0f, 3.0f, 2.0f, 214u, 68u, 64u, 1u, 1u);
        break;
    case 14u: /* Move It Simulator */
        (void)ui_add_part("JumpPad", "Part", 14.0f, 1.0f, -12.0f, 8.0f, 2.0f, 8.0f, 52u, 184u, 168u, 1u, 1u);
        (void)ui_add_part("SprintRamp", "WedgePart", -14.0f, 3.0f, -12.0f, 10.0f, 6.0f, 12.0f, 232u, 186u, 64u, 1u, 1u);
        break;
    case 15u: /* Capture The Flag */
        (void)ui_add_part("RedBase", "Part", -32.0f, 2.0f, 0.0f, 16.0f, 4.0f, 16.0f, 196u, 52u, 48u, 1u, 1u);
        (void)ui_add_part("BlueBase", "Part", 32.0f, 2.0f, 0.0f, 16.0f, 4.0f, 16.0f, 34u, 104u, 192u, 1u, 1u);
        break;
    case 16u: /* Combat */
        (void)ui_add_part("CoverWest", "Part", -14.0f, 3.0f, -14.0f, 10.0f, 6.0f, 2.0f, 140u, 142u, 148u, 1u, 1u);
        (void)ui_add_part("CoverEast", "Part", 14.0f, 3.0f, -14.0f, 10.0f, 6.0f, 2.0f, 140u, 142u, 148u, 1u, 1u);
        break;
    case 17u: /* Concert Experience */
        (void)ui_add_part("StageDeck", "Part", 0.0f, 2.0f, -24.0f, 38.0f, 4.0f, 22.0f, 38u, 40u, 48u, 1u, 1u);
        (void)ui_add_part("Backdrop", "Part", 0.0f, 12.0f, -34.0f, 36.0f, 18.0f, 2.0f, 118u, 68u, 196u, 1u, 1u);
        break;
    default:
        break;
    }

    g_ui.selected_id = spawn_id ? spawn_id : ID_WORKSPACE;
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
    snprintf(log_buf, sizeof(log_buf), "  - Loaded.");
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
    if (strcmp(action, "betaFeaturesAction") == 0) return "Beta Features";
    return action;
}

static uint32_t btn_is_active(uint8_t kind) {
    switch (kind) {
    case 1u: return rbx_studio_wasm_get_collision_check();
    case 2u: return rbx_studio_wasm_get_joint_creation();
    case 3u: return g_ui.dock_explorer;
    case 4u: return g_ui.dock_properties;
    case 5u: return g_ui.dock_output;
    case 6u: return g_ui.dock_command_bar;
    case 7u: return rbx_studio_wasm_get_run_state();
    default: return 0u;
    }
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
    ui_undo_clear();

    for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
        ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, k_studio_settings[i].default_val);
    }
    for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
        g_ui.beta_features[i] = k_beta_features[i].default_enabled;
    }
    for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
        g_ui.plugins_enabled[i] = k_plugins[i].default_enabled;
    }
    ui_copy(g_ui.game_settings.name, UI_GAME_NAME_LEN, "Untitled Experience");
    ui_copy(g_ui.game_settings.description, UI_GAME_DESC_LEN, "");
    ui_copy(g_ui.game_settings.genre, sizeof(g_ui.game_settings.genre), "All");
    ui_copy(g_ui.game_settings.avatar_type, sizeof(g_ui.game_settings.avatar_type), "R15");
    g_ui.game_settings.max_players = 50u;
    g_ui.game_settings.gravity = 196.2f;
    g_ui.game_settings.walk_speed = 16.0f;
    g_ui.game_settings.jump_power = 50.0f;
    g_ui.game_settings.allow_private_servers = 1u;
}

void rbx_ui_driver_init(void) {
    memset(&g_ui, 0, sizeof(g_ui));
    g_ui.initialized = 1u;
    g_ui.screen = 0u; /* START_PAGE */
    g_ui.dark_theme = 0u; /* light */
    g_ui.start_nav = 0u; /* New */
    g_ui.start_subtab = 0u; /* All Templates */
    ui_copy(g_ui.user, UI_USER_LEN, "Creator");
    ui_copy(g_ui.place_title, UI_TITLE_LEN, "Roblox Studio");
    g_ui.dock_explorer = 1u;
    g_ui.dock_properties = 1u;
    g_ui.dock_output = 1u;
    g_ui.dock_command_bar = 1u;
    g_ui.selected_id = ID_WORKSPACE;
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

void rbx_studio_wasm_add_game(uint32_t place_id, const char *name, const char *desc) {
    ensure_init();
    if (g_ui.game_count >= UI_MAX_GAMES) {
        return;
    }
    RbxUiGame *g = &g_ui.games[g_ui.game_count++];
    g->place_id = place_id;
    ui_copy(g->name, UI_GAME_NAME_LEN, name ? name : "Untitled Place");
    ui_copy(g->desc, UI_GAME_DESC_LEN, desc ? desc : "");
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
        if (neg && whole != 0) snprintf(buf, cap, "-%d", whole);
        else snprintf(buf, cap, "%d", whole);
    } else {
        int32_t d1 = frac / 10;
        int32_t d2 = frac % 10;
        if (neg && (whole != 0 || frac != 0)) snprintf(buf, cap, "-%d.%d%d", whole, d1, d2);
        else snprintf(buf, cap, "%d.%d%d", whole, d1, d2);
    }
}

static void ui_fmt_vec3(char *buf, size_t cap, float x, float y, float z, int decimals) {
    char sx[24], sy[24], sz[24];
    ui_fmt_float(sx, sizeof(sx), x, decimals);
    ui_fmt_float(sy, sizeof(sy), y, decimals);
    ui_fmt_float(sz, sizeof(sz), z, decimals);
    snprintf(buf, cap, "%s, %s, %s", sx, sy, sz);
}

static uint32_t ui_handle_verb(uint32_t id) {
    char msg[UI_OUTPUT_LEN];
    switch (id) {
    case 3u: { /* Insert Part */
        (void)rbx_studio_wasm_dispatch_verb(3u);
        ui_push_undo();
        uint32_t idx = g_ui.part_count;
        const uint8_t *col = k_part_palette[idx % 8u];
        char name[UI_PART_NAME_LEN];
        snprintf(name, sizeof(name), "Part%u", g_ui.next_part_id - ID_PART_BASE + 1u);
        float px = (float)((int32_t)(idx % 6u) - 2) * 5.0f;
        float pz = (float)((int32_t)(idx / 6u) - 1) * 5.0f;
        uint32_t pid = ui_add_part(name, "Part", px, 2.5f, pz, 4.0f, 2.0f, 4.0f,
                                   col[0], col[1], col[2], 1u, 1u);
        if (pid) {
            char vbuf[64];
            g_ui.selected_id = pid;
            ui_fmt_vec3(vbuf, sizeof(vbuf), px, 2.5f, pz, 0);
            snprintf(msg, sizeof(msg), "Inserted %s at (%s)", name, vbuf);
            ui_log(msg);
        }
        return 1u;
    }
    case 4u: { /* Color */
        (void)rbx_studio_wasm_dispatch_verb(4u);
        RbxScenePart *p = ui_find_part(g_ui.selected_id);
        if (p) {
            ui_push_undo();
            g_ui.color_cycle = (g_ui.color_cycle + 1u) % 8u;
            p->r = k_part_palette[g_ui.color_cycle][0];
            p->g = k_part_palette[g_ui.color_cycle][1];
            p->b = k_part_palette[g_ui.color_cycle][2];
            g_current_brick_color = (int32_t)(194u + g_ui.color_cycle);
            snprintf(msg, sizeof(msg), "Recolored %s", p->name);
            ui_log(msg);
        }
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
    case 24u: {
        uint32_t next = rbx_studio_wasm_get_run_state() ? 0u : 1u;
        rbx_wasm_host_set_run_state(next);
        ui_log(next ? "Play session started." : "Play session paused.");
        return 1u;
    }
    case 25u:
        rbx_wasm_host_set_run_state(0u);
        ui_log("Simulation stopped.");
        return 1u;
    case 26u: { /* Delete selected part */
        if (g_ui.selected_id < ID_PART_BASE) {
            return 0u;
        }
        for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
            if (g_ui.parts[i].id == g_ui.selected_id) {
                ui_push_undo();
                snprintf(msg, sizeof(msg), "Deleted %s", g_ui.parts[i].name);
                for (uint32_t j = i; j + 1u < g_ui.part_count; ++j) {
                    g_ui.parts[j] = g_ui.parts[j + 1u];
                }
                g_ui.part_count--;
                g_ui.selected_id = (g_ui.part_count > 0u) ? g_ui.parts[g_ui.part_count - 1u].id : ID_WORKSPACE;
                ui_sync_counts();
                ui_log(msg);
                return 1u;
            }
        }
        return 0u;
    }
    case 27u: { /* Duplicate selected part */
        RbxScenePart *src = ui_find_part(g_ui.selected_id);
        if (!src) {
            return 0u;
        }
        ui_push_undo();
        char dup_name[UI_PART_NAME_LEN];
        snprintf(dup_name, sizeof(dup_name), "%s_Copy", src->name);
        uint32_t pid = ui_add_part(dup_name, src->class_name,
                                   src->x + 4.0f, src->y, src->z + 4.0f,
                                   src->sx, src->sy, src->sz,
                                   src->r, src->g, src->b,
                                   src->anchored, src->can_collide);
        if (pid) {
            RbxScenePart *dst = ui_find_part(pid);
            if (dst) {
                ui_copy(dst->material, UI_PART_MAT_LEN, src->material);
            }
            g_ui.selected_id = pid;
            snprintf(msg, sizeof(msg), "Duplicated %s -> %s", src->name, dup_name);
            ui_log(msg);
            return 1u;
        }
        return 0u;
    }
    case 28u: /* Undo */
        return ui_do_undo();
    case 29u: /* Redo */
        return ui_do_redo();
    default:
        if (id >= 1u && id <= 10u) {
            uint32_t ok = rbx_studio_wasm_dispatch_verb(id);
            if (id == 7u) {
                ui_log(g_collision_check_enabled ? "Collisions: On" : "Collisions: Off");
            } else if (id == 8u) {
                ui_log(g_joint_creation_enabled ? "Join Surfaces: On" : "Join Surfaces: Off");
            } else if (id == 10u) {
                ui_log("Team Test requested.");
            }
            return ok;
        }
        return 0u;
    }
}

uint32_t rbx_studio_wasm_ui_event(uint32_t kind, uint32_t id, const char *arg) {
    ensure_init();
    switch (kind) {
    case 1u: /* file_menu_open */
        if (arg && strcmp(arg, "0") == 0) g_ui.file_menu_open = 0u;
        else if (arg && strcmp(arg, "1") == 0) g_ui.file_menu_open = 1u;
        else g_ui.file_menu_open = g_ui.file_menu_open ? 0u : 1u;
        if (g_ui.file_menu_open) g_ui.account_menu_open = 0u;
        return 1u;

    case 2u: /* account_menu_open */
        if (arg && strcmp(arg, "0") == 0) g_ui.account_menu_open = 0u;
        else if (arg && strcmp(arg, "1") == 0) g_ui.account_menu_open = 1u;
        else g_ui.account_menu_open = g_ui.account_menu_open ? 0u : 1u;
        if (g_ui.account_menu_open) g_ui.file_menu_open = 0u;
        return 1u;

    case 3u: /* start_nav */
        if (id > 3u) return 0u;
        g_ui.start_nav = id;
        return 1u;

    case 4u: /* start_subtab */
        if (id > 2u) return 0u;
        g_ui.start_subtab = id;
        return 1u;

    case 5u: /* open template by index (0..17) */
        if (id >= UI_TEMPLATE_COUNT) return 0u;
        ui_build_template_scene(id);
        ui_open_place_common(k_templates[id].name, k_templates[id].name);
        return 1u;

    case 6u: { /* open game by place_id */
        const char *title = "Untitled Place";
        for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
            if (g_ui.games[i].place_id == id) {
                title = g_ui.games[i].name;
                break;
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
        ui_log("Closed place.");
        return 1u;

    case 8u: /* select ribbon tab (0..5) */
        if (id >= UI_TAB_COUNT) return 0u;
        return (rbx_ribbon_mw_select_tab(rbx_wasm_host_ribbon(), id) == 0) ? 1u : 0u;

    case 9u: /* invoke ribbon action / verb */
        return ui_handle_verb(id);

    case 10u: /* select explorer/3D part by id */
        g_ui.selected_id = id;
        return 1u;

    case 11u: { /* command bar string */
        if (!arg || arg[0] == '\0') return 0u;
        char echo[UI_OUTPUT_LEN];
        snprintf(echo, sizeof(echo), "> %s", arg);
        ui_log(echo);
        if (arg[0] == 'p' && arg[1] == 'r' && arg[2] == 'i' && arg[3] == 'n' && arg[4] == 't' && arg[5] == '(') {
            const char *s = arg + 6;
            size_t len = strlen(s);
            if (len > 0u && s[len - 1u] == ')') len--;
            if (len >= 2u && ((s[0] == '"' && s[len - 1u] == '"') || (s[0] == '\'' && s[len - 1u] == '\''))) {
                s++;
                len -= 2u;
            }
            char out[UI_OUTPUT_LEN];
            size_t take = (len + 1u < sizeof(out)) ? len : (sizeof(out) - 1u);
            for (size_t i = 0u; i < take; ++i) out[i] = s[i];
            out[take] = '\0';
            ui_log(out);
        } else if (strcmp(arg, "workspace.Baseplate") == 0) {
            ui_log("Instance: Baseplate (Part, Anchored=true)");
        } else if (strcmp(arg, "clear") == 0) {
            g_ui.output_count = 0u;
            g_ui.output_head = 0u;
        } else {
            ui_log("Executed command.");
        }
        return 1u;
    }

    case 12u: /* theme */
        if (arg && strcmp(arg, "light") == 0) g_ui.dark_theme = 0u;
        else if (arg && strcmp(arg, "dark") == 0) g_ui.dark_theme = 1u;
        else if (id == 0u && !arg) g_ui.dark_theme = 0u;
        else if (id == 1u && !arg) g_ui.dark_theme = 1u;
        else g_ui.dark_theme = g_ui.dark_theme ? 0u : 1u;
        ui_copy(g_ui.studio_settings[0], UI_SETTING_VAL_LEN, g_ui.dark_theme ? "true" : "false");
        return 1u;

    case 13u: /* search filter */
        ui_copy(g_ui.search, UI_SEARCH_LEN, arg ? arg : "");
        return 1u;

    case 14u: /* open/close modal */
        if (!arg || arg[0] == '\0') {
            g_ui.active_modal[0] = '\0';
            return 1u;
        }
        if (!ui_is_valid_modal(arg)) {
            return 0u;
        }
        ui_copy(g_ui.active_modal, UI_MODAL_LEN, arg);
        g_ui.file_menu_open = 0u;
        g_ui.account_menu_open = 0u;
        g_ui.context_menu.open = 0u;
        g_ui.context_menu.target[0] = '\0';
        return 1u;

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
            if (!ui_parse_int(&p, &cy)) return 0u;
        }
        g_ui.context_menu.open = 1u;
        ui_copy(g_ui.context_menu.target, UI_CTX_TARGET_LEN, target);
        g_ui.context_menu.x = cx;
        g_ui.context_menu.y = cy;
        g_ui.context_menu.target_id = id;
        return 1u;
    }

    case 16u: { /* rename part */
        uint32_t pid = id ? id : g_ui.selected_id;
        RbxScenePart *p = ui_find_part(pid);
        if (!p || !arg || arg[0] == '\0') return 0u;
        ui_push_undo();
        char msg[UI_OUTPUT_LEN];
        snprintf(msg, sizeof(msg), "Renamed %s -> %s", p->name, arg);
        ui_copy(p->name, UI_PART_NAME_LEN, arg);
        ui_log(msg);
        return 1u;
    }

    case 17u: { /* set part BrickColor ("r,g,b") */
        uint32_t pid = id ? id : g_ui.selected_id;
        RbxScenePart *p = ui_find_part(pid);
        uint8_t r = 0u, g = 0u, b = 0u;
        if (!p || !ui_parse_rgb(arg, &r, &g, &b)) return 0u;
        ui_push_undo();
        p->r = r; p->g = g; p->b = b;
        char msg[UI_OUTPUT_LEN];
        snprintf(msg, sizeof(msg), "Color %s = (%u, %u, %u)", p->name, r, g, b);
        ui_log(msg);
        return 1u;
    }

    case 18u: { /* set part Material */
        uint32_t pid = id ? id : g_ui.selected_id;
        RbxScenePart *p = ui_find_part(pid);
        if (!p || !arg || arg[0] == '\0') return 0u;
        ui_push_undo();
        ui_copy(p->material, UI_PART_MAT_LEN, arg);
        char msg[UI_OUTPUT_LEN];
        snprintf(msg, sizeof(msg), "Material %s = %s", p->name, p->material);
        ui_log(msg);
        return 1u;
    }

    case 19u: { /* set part property: "anchored=1" / "canCollide=0" / "pos=x,y,z" / "size=x,y,z" */
        uint32_t pid = id ? id : g_ui.selected_id;
        RbxScenePart *p = ui_find_part(pid);
        if (!p) return 0u;
        char key[32];
        const char *val = NULL;
        if (!ui_split_kv(arg, key, sizeof(key), &val)) return 0u;
        if (strcmp(key, "anchored") == 0) {
            uint32_t bv = 0u;
            if (!ui_parse_bool(val, &bv)) return 0u;
            ui_push_undo();
            p->anchored = (uint8_t)bv;
            return 1u;
        }
        if (strcmp(key, "canCollide") == 0) {
            uint32_t bv = 0u;
            if (!ui_parse_bool(val, &bv)) return 0u;
            ui_push_undo();
            p->can_collide = (uint8_t)bv;
            return 1u;
        }
        if (strcmp(key, "pos") == 0) {
            float nx = 0.0f, ny = 0.0f, nz = 0.0f;
            if (!ui_parse_vec3(val, &nx, &ny, &nz)) return 0u;
            ui_push_undo();
            p->x = nx; p->y = ny; p->z = nz;
            return 1u;
        }
        if (strcmp(key, "size") == 0) {
            float sx = 0.0f, sy = 0.0f, sz = 0.0f;
            if (!ui_parse_vec3(val, &sx, &sy, &sz)) return 0u;
            if (sx < 0.05f) sx = 0.05f;
            if (sy < 0.05f) sy = 0.05f;
            if (sz < 0.05f) sz = 0.05f;
            ui_push_undo();
            p->sx = sx; p->sy = sy; p->sz = sz;
            return 1u;
        }
        if (strcmp(key, "name") == 0 && val[0] != '\0') {
            ui_push_undo();
            ui_copy(p->name, UI_PART_NAME_LEN, val);
            return 1u;
        }
        if (strcmp(key, "material") == 0 && val[0] != '\0') {
            ui_push_undo();
            ui_copy(p->material, UI_PART_MAT_LEN, val);
            return 1u;
        }
        if (strcmp(key, "color") == 0) {
            uint8_t r = 0u, g = 0u, b = 0u;
            if (!ui_parse_rgb(val, &r, &g, &b)) return 0u;
            ui_push_undo();
            p->r = r; p->g = g; p->b = b;
            return 1u;
        }
        if (strcmp(key, "transparency") == 0) {
            float tr = 0.0f;
            const char *tp = val;
            if (!ui_parse_float(&tp, &tr)) return 0u;
            ui_push_undo();
            p->transparency = ui_clampf(tr, 0.0f, 1.0f);
            return 1u;
        }
        if (strcmp(key, "soundId") == 0 || strcmp(key, "texture") == 0) {
            ui_push_undo();
            ui_copy(p->asset_id, UI_PART_ASSET_LEN, val ? val : "");
            return 1u;
        }
        return 0u;
    }

    case 20u: /* undo */
        return ui_do_undo();

    case 21u: /* redo */
        return ui_do_redo();

    case 22u: { /* toggle Studio Setting / Beta Feature / Plugin */
        if (arg && arg[0] != '\0') {
            char key[48];
            const char *val = NULL;
            if (ui_split_kv(arg, key, sizeof(key), &val)) {
                for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
                    if (strcmp(key, k_studio_settings[i].key) == 0) {
                        ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, val);
                        uint32_t bv = 0u;
                        if (strcmp(key, "darkTheme") == 0 && ui_parse_bool(val, &bv)) {
                            g_ui.dark_theme = bv;
                            ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, bv ? "true" : "false");
                        } else if (strcmp(key, "collisionCheck") == 0 && ui_parse_bool(val, &bv)) {
                            g_collision_check_enabled = (uint8_t)bv;
                            ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, bv ? "true" : "false");
                        } else if (strcmp(key, "joinSurfaces") == 0 && ui_parse_bool(val, &bv)) {
                            g_joint_creation_enabled = (uint8_t)bv;
                            ui_copy(g_ui.studio_settings[i], UI_SETTING_VAL_LEN, bv ? "true" : "false");
                        }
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
            if (!ui_parse_int(&p, &mp) || mp < 1) return 0u;
            if (mp > 200) mp = 200;
            g_ui.game_settings.max_players = (uint32_t)mp;
            g_ui.dirty = 1u;
            return 1u;
        }
        if (strcmp(key, "gravity") == 0) {
            float gv = 0.0f;
            const char *p = val;
            if (!ui_parse_float(&p, &gv) || gv < 0.0f) return 0u;
            g_ui.game_settings.gravity = gv;
            g_ui.dirty = 1u;
            return 1u;
        }
        if (strcmp(key, "walkSpeed") == 0) {
            float ws = 0.0f;
            const char *p = val;
            if (!ui_parse_float(&p, &ws) || ws < 0.0f) return 0u;
            g_ui.game_settings.walk_speed = ws;
            g_ui.dirty = 1u;
            return 1u;
        }
        if (strcmp(key, "jumpPower") == 0) {
            float jp = 0.0f;
            const char *p = val;
            if (!ui_parse_float(&p, &jp) || jp < 0.0f) return 0u;
            g_ui.game_settings.jump_power = jp;
            g_ui.dirty = 1u;
            return 1u;
        }
        if (strcmp(key, "allowPrivateServers") == 0) {
            uint32_t bv = 0u;
            if (!ui_parse_bool(val, &bv)) return 0u;
            g_ui.game_settings.allow_private_servers = (uint8_t)bv;
            g_ui.dirty = 1u;
            return 1u;
        }
        return 0u;
    }

    case 24u: { /* insert object by class name */
        if (!ui_is_valid_insert_class(arg)) return 0u;
        ui_push_undo();
        uint32_t idx = g_ui.part_count;
        const uint8_t *col = k_part_palette[idx % 8u];
        char name[UI_PART_NAME_LEN];
        snprintf(name, sizeof(name), "%s%u", arg, g_ui.next_part_id - ID_PART_BASE + 1u);
        float px = (float)((int32_t)(idx % 6u) - 2) * 5.0f;
        float pz = (float)((int32_t)(idx / 6u) - 1) * 5.0f;
        float sx = 4.0f, sy = 2.0f, sz = 4.0f;
        uint8_t r = col[0], g = col[1], b = col[2];
        if (strcmp(arg, "SpawnLocation") == 0) {
            sx = 12.0f; sy = 1.0f; sz = 12.0f;
            r = 200u; g = 202u; b = 206u;
        } else if (strcmp(arg, "Sphere") == 0) {
            sx = 4.0f; sy = 4.0f; sz = 4.0f;
        } else if (strcmp(arg, "Cylinder") == 0) {
            sx = 4.0f; sy = 4.0f; sz = 4.0f;
        } else if (strcmp(arg, "Script") == 0 || strcmp(arg, "LocalScript") == 0 ||
                   strcmp(arg, "Folder") == 0 || strcmp(arg, "Model") == 0 ||
                   strcmp(arg, "PointLight") == 0 || strcmp(arg, "Sound") == 0 ||
                   strcmp(arg, "Decal") == 0) {
            sx = 1.0f; sy = 1.0f; sz = 1.0f;
        }
        uint32_t pid = ui_add_part(name, arg, px, 2.5f, pz, sx, sy, sz, r, g, b, 1u, 1u);
        if (!pid) return 0u;
        g_ui.selected_id = pid;
        char msg[UI_OUTPUT_LEN];
        snprintf(msg, sizeof(msg), "Inserted %s (%s)", name, arg);
        ui_log(msg);
        return 1u;
    }

    case 25u: /* set gizmo tool (0=Select, 1=Move, 2=Scale, 3=Rotate) */
        if (id > 3u) return 0u;
        g_ui.active_tool = id;
        return 1u;

    case 26u: { /* publish / save action log + clear dirty flag */
        g_ui.dirty = 0u;
        const char *label = (arg && arg[0] != '\0') ? arg : g_ui.place_title;
        char msg[UI_OUTPUT_LEN];
        snprintf(msg, sizeof(msg), "Saved/published place: %s", label);
        ui_log(msg);
        return 1u;
    }

    case 27u: { /* append message to Output panel */
        if (arg && arg[0] != '\0') {
            ui_log(arg);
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

    JsonBuf jb = { g_ui_json, sizeof(g_ui_json), 0u, 0u };
    jb_char(&jb, '{');

    jb_raw(&jb, "\"screen\":"); jb_uint(&jb, g_ui.screen);
    jb_raw(&jb, ",\"theme\":"); jb_str(&jb, g_ui.dark_theme ? "dark" : "light");
    jb_raw(&jb, ",\"user\":"); jb_str(&jb, g_ui.user);
    jb_raw(&jb, ",\"fileMenuOpen\":"); jb_bool(&jb, g_ui.file_menu_open);
    jb_raw(&jb, ",\"accountMenuOpen\":"); jb_bool(&jb, g_ui.account_menu_open);
    jb_raw(&jb, ",\"startNav\":"); jb_uint(&jb, g_ui.start_nav);
    jb_raw(&jb, ",\"startSubtab\":"); jb_uint(&jb, g_ui.start_subtab);
    jb_raw(&jb, ",\"search\":"); jb_str(&jb, g_ui.search);
    jb_raw(&jb, ",\"placeTitle\":"); jb_str(&jb, g_ui.place_title);
    jb_raw(&jb, ",\"activeModal\":"); jb_str(&jb, g_ui.active_modal);
    jb_raw(&jb, ",\"contextMenu\":{\"open\":"); jb_bool(&jb, g_ui.context_menu.open);
    jb_raw(&jb, ",\"target\":"); jb_str(&jb, g_ui.context_menu.target);
    jb_raw(&jb, ",\"x\":"); { char tmp[16]; snprintf(tmp, sizeof(tmp), "%d", g_ui.context_menu.x); jb_raw(&jb, tmp); }
    jb_raw(&jb, ",\"y\":"); { char tmp[16]; snprintf(tmp, sizeof(tmp), "%d", g_ui.context_menu.y); jb_raw(&jb, tmp); }
    jb_raw(&jb, ",\"targetId\":"); jb_uint(&jb, g_ui.context_menu.target_id);
    jb_char(&jb, '}');
    jb_raw(&jb, ",\"canUndo\":"); jb_bool(&jb, g_ui.undo_count > 0u);
    jb_raw(&jb, ",\"canRedo\":"); jb_bool(&jb, g_ui.redo_count > 0u);
    jb_raw(&jb, ",\"dirty\":"); jb_bool(&jb, g_ui.dirty);
    jb_raw(&jb, ",\"gizmoTool\":"); jb_uint(&jb, g_ui.active_tool);

    /* templates (18) */
    jb_raw(&jb, ",\"templates\":[");
    for (uint32_t i = 0u; i < UI_TEMPLATE_COUNT; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"id\":"); jb_uint(&jb, k_templates[i].id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, k_templates[i].name);
        jb_raw(&jb, ",\"category\":"); jb_str(&jb, k_templates[i].category);
        jb_raw(&jb, ",\"desc\":"); jb_str(&jb, k_templates[i].desc);
        jb_raw(&jb, ",\"accent\":"); jb_str(&jb, k_templates[i].accent);
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* games */
    jb_raw(&jb, ",\"games\":[");
    for (uint32_t i = 0u; i < g_ui.game_count; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"placeId\":"); jb_uint(&jb, g_ui.games[i].place_id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, g_ui.games[i].name);
        jb_raw(&jb, ",\"desc\":"); jb_str(&jb, g_ui.games[i].desc);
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
    jb_raw(&jb, ",\"activeTab\":"); jb_uint(&jb, (uint32_t)rmw->active_tab);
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
            jb_raw(&jb, "{\"name\":"); jb_str(&jb, grp->name);
            jb_raw(&jb, ",\"buttons\":[");
            for (uint32_t b = 0u; b < grp->button_count; ++b) {
                const RbxRibbonBtnDef *btn = &grp->buttons[b];
                if (b > 0u) jb_char(&jb, ',');
                jb_raw(&jb, "{\"id\":"); jb_str(&jb, btn->id);
                jb_raw(&jb, ",\"action\":"); jb_str(&jb, btn->id);
                jb_raw(&jb, ",\"label\":"); jb_str(&jb, btn->label);
                jb_raw(&jb, ",\"size\":"); jb_str(&jb, btn->size);
                jb_raw(&jb, ",\"verb\":"); jb_uint(&jb, btn->verb);
                jb_raw(&jb, ",\"active\":"); jb_bool(&jb, btn_is_active(btn->active_kind));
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
        jb_raw(&jb, "{\"action\":"); jb_str(&jb, e->action_name ? e->action_name : "");
        jb_raw(&jb, ",\"label\":"); jb_str(&jb, sys_label_for_action(e->action_name));
        jb_raw(&jb, ",\"kind\":"); jb_uint(&jb, (uint32_t)e->kind);
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* docks */
    jb_raw(&jb, ",\"docks\":{\"explorer\":"); jb_bool(&jb, g_ui.dock_explorer);
    jb_raw(&jb, ",\"properties\":"); jb_bool(&jb, g_ui.dock_properties);
    jb_raw(&jb, ",\"output\":"); jb_bool(&jb, g_ui.dock_output);
    jb_raw(&jb, ",\"commandBar\":"); jb_bool(&jb, g_ui.dock_command_bar);
    jb_char(&jb, '}');

    /* explorer */
    jb_raw(&jb, ",\"explorer\":[");
    for (uint32_t i = 0u; i < SERVICE_COUNT; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"id\":"); jb_uint(&jb, k_services[i].id);
        jb_raw(&jb, ",\"parentId\":"); jb_uint(&jb, k_services[i].parent_id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, k_services[i].name);
        jb_raw(&jb, ",\"className\":"); jb_str(&jb, k_services[i].class_name);
        jb_raw(&jb, ",\"icon\":"); jb_str(&jb, k_services[i].icon);
        jb_char(&jb, '}');
    }
    for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
        const RbxScenePart *p = &g_ui.parts[i];
        jb_raw(&jb, ",{\"id\":"); jb_uint(&jb, p->id);
        jb_raw(&jb, ",\"parentId\":"); jb_uint(&jb, p->parent_id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, p->name);
        jb_raw(&jb, ",\"className\":"); jb_str(&jb, p->class_name);
        jb_raw(&jb, ",\"icon\":"); jb_str(&jb, ui_icon_for_class(p->class_name));
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* selectedId & properties */
    jb_raw(&jb, ",\"selectedId\":"); jb_uint(&jb, g_ui.selected_id);
    jb_raw(&jb, ",\"properties\":[");
    uint32_t pfirst = 1u;
    const RbxScenePart *sel_part = ui_find_part(g_ui.selected_id);
    if (sel_part) {
        char val[96];
        const char *parent_name = "Workspace";
        if (sel_part->parent_id >= ID_PART_BASE) {
            const RbxScenePart *pp = ui_find_part(sel_part->parent_id);
            if (pp) parent_name = pp->name;
        }
        jb_emit_prop(&jb, &pfirst, "Name", sel_part->name);
        jb_emit_prop(&jb, &pfirst, "ClassName", sel_part->class_name);
        jb_emit_prop(&jb, &pfirst, "Parent", parent_name);
        ui_fmt_vec3(val, sizeof(val), sel_part->x, sel_part->y, sel_part->z, 2);
        jb_emit_prop(&jb, &pfirst, "Position", val);
        ui_fmt_vec3(val, sizeof(val), sel_part->sx, sel_part->sy, sel_part->sz, 2);
        jb_emit_prop(&jb, &pfirst, "Size", val);
        snprintf(val, sizeof(val), "%u, %u, %u", sel_part->r, sel_part->g, sel_part->b);
        jb_emit_prop(&jb, &pfirst, "Color", val);
        ui_fmt_float(val, sizeof(val), sel_part->transparency, 2);
        jb_emit_prop(&jb, &pfirst, "Transparency", val);
        jb_emit_prop(&jb, &pfirst, "Material", sel_part->material);
        jb_emit_prop(&jb, &pfirst, "Anchored", sel_part->anchored ? "true" : "false");
        jb_emit_prop(&jb, &pfirst, "CanCollide", sel_part->can_collide ? "true" : "false");
        if (strcmp(sel_part->class_name, "Sound") == 0 && sel_part->asset_id[0] != '\0') {
            jb_emit_prop(&jb, &pfirst, "SoundId", sel_part->asset_id);
        } else if (strcmp(sel_part->class_name, "Decal") == 0 && sel_part->asset_id[0] != '\0') {
            jb_emit_prop(&jb, &pfirst, "Texture", sel_part->asset_id);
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
        jb_emit_prop(&jb, &pfirst, "Parent", svc->parent_id ? "Workspace" : "DataModel");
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
    jb_raw(&jb, ",\"camera\":{\"x\":"); jb_float(&jb, cam->cframe.pos.x);
    jb_raw(&jb, ",\"y\":"); jb_float(&jb, cam->cframe.pos.y);
    jb_raw(&jb, ",\"z\":"); jb_float(&jb, cam->cframe.pos.z);
    jb_raw(&jb, ",\"yaw\":"); jb_float(&jb, g_ui.cam_yaw);
    jb_raw(&jb, ",\"pitch\":"); jb_float(&jb, g_ui.cam_pitch);
    jb_raw(&jb, ",\"fovY\":"); jb_float(&jb, cam->fov_y);
    jb_char(&jb, '}');

    /* parts */
    jb_raw(&jb, ",\"parts\":[");
    for (uint32_t i = 0u; i < g_ui.part_count; ++i) {
        const RbxScenePart *p = &g_ui.parts[i];
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"id\":"); jb_uint(&jb, p->id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, p->name);
        jb_raw(&jb, ",\"className\":"); jb_str(&jb, p->class_name);
        jb_raw(&jb, ",\"x\":"); jb_float(&jb, p->x);
        jb_raw(&jb, ",\"y\":"); jb_float(&jb, p->y);
        jb_raw(&jb, ",\"z\":"); jb_float(&jb, p->z);
        jb_raw(&jb, ",\"sx\":"); jb_float(&jb, p->sx);
        jb_raw(&jb, ",\"sy\":"); jb_float(&jb, p->sy);
        jb_raw(&jb, ",\"sz\":"); jb_float(&jb, p->sz);
        jb_raw(&jb, ",\"r\":"); jb_uint(&jb, p->r);
        jb_raw(&jb, ",\"g\":"); jb_uint(&jb, p->g);
        jb_raw(&jb, ",\"b\":"); jb_uint(&jb, p->b);
        jb_raw(&jb, ",\"material\":"); jb_str(&jb, p->material);
        jb_raw(&jb, ",\"transparency\":"); jb_float(&jb, p->transparency);
        jb_raw(&jb, ",\"anchored\":"); jb_bool(&jb, p->anchored);
        jb_raw(&jb, ",\"canCollide\":"); jb_bool(&jb, p->can_collide);
        jb_raw(&jb, ",\"parentId\":"); jb_uint(&jb, p->parent_id);
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* studioSettings */
    jb_raw(&jb, ",\"studioSettings\":[");
    for (uint32_t i = 0u; i < UI_STUDIO_SETTINGS_COUNT; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        const char *val = g_ui.studio_settings[i];
        if (i == 0u) val = g_ui.dark_theme ? "true" : "false";
        else if (i == 9u) val = g_collision_check_enabled ? "true" : "false";
        else if (i == 10u) val = g_joint_creation_enabled ? "true" : "false";
        jb_raw(&jb, "{\"key\":"); jb_str(&jb, k_studio_settings[i].key);
        jb_raw(&jb, ",\"label\":"); jb_str(&jb, k_studio_settings[i].label);
        jb_raw(&jb, ",\"type\":"); jb_str(&jb, k_studio_settings[i].type);
        jb_raw(&jb, ",\"category\":"); jb_str(&jb, k_studio_settings[i].category);
        jb_raw(&jb, ",\"value\":");
        if (strcmp(k_studio_settings[i].type, "bool") == 0) {
            uint32_t bv = 0u;
            (void)ui_parse_bool(val, &bv);
            jb_bool(&jb, bv);
        } else if (strcmp(k_studio_settings[i].type, "number") == 0) {
            float fv = 0.0f;
            const char *vp = val;
            if (ui_parse_float(&vp, &fv)) {
                jb_raw(&jb, val);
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
    jb_raw(&jb, ",\"gameSettings\":{\"name\":"); jb_str(&jb, g_ui.game_settings.name);
    jb_raw(&jb, ",\"description\":"); jb_str(&jb, g_ui.game_settings.description);
    jb_raw(&jb, ",\"genre\":"); jb_str(&jb, g_ui.game_settings.genre);
    jb_raw(&jb, ",\"avatarType\":"); jb_str(&jb, g_ui.game_settings.avatar_type);
    jb_raw(&jb, ",\"maxPlayers\":"); jb_uint(&jb, g_ui.game_settings.max_players);
    jb_raw(&jb, ",\"gravity\":"); jb_float(&jb, g_ui.game_settings.gravity);
    jb_raw(&jb, ",\"walkSpeed\":"); jb_float(&jb, g_ui.game_settings.walk_speed);
    jb_raw(&jb, ",\"jumpPower\":"); jb_float(&jb, g_ui.game_settings.jump_power);
    jb_raw(&jb, ",\"allowPrivateServers\":"); jb_bool(&jb, g_ui.game_settings.allow_private_servers);
    jb_char(&jb, '}');

    /* betaFeatures */
    jb_raw(&jb, ",\"betaFeatures\":[");
    for (uint32_t i = 0u; i < UI_BETA_FEATURES_COUNT; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"key\":"); jb_str(&jb, k_beta_features[i].key);
        jb_raw(&jb, ",\"label\":"); jb_str(&jb, k_beta_features[i].label);
        jb_raw(&jb, ",\"enabled\":"); jb_bool(&jb, g_ui.beta_features[i]);
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* plugins */
    jb_raw(&jb, ",\"plugins\":[");
    for (uint32_t i = 0u; i < UI_PLUGIN_COUNT; ++i) {
        if (i > 0u) jb_char(&jb, ',');
        jb_raw(&jb, "{\"id\":"); jb_str(&jb, k_plugins[i].id);
        jb_raw(&jb, ",\"name\":"); jb_str(&jb, k_plugins[i].name);
        jb_raw(&jb, ",\"author\":"); jb_str(&jb, k_plugins[i].author);
        jb_raw(&jb, ",\"version\":"); jb_str(&jb, k_plugins[i].version);
        jb_raw(&jb, ",\"enabled\":"); jb_bool(&jb, g_ui.plugins_enabled[i]);
        jb_char(&jb, '}');
    }
    jb_char(&jb, ']');

    /* stats */
    jb_raw(&jb, ",\"stats\":{\"frameCount\":"); jb_uint(&jb, rbx_studio_wasm_get_frame_count());
    jb_raw(&jb, ",\"collision\":"); jb_bool(&jb, rbx_studio_wasm_get_collision_check());
    jb_raw(&jb, ",\"joints\":"); jb_bool(&jb, rbx_studio_wasm_get_joint_creation());
    jb_raw(&jb, ",\"runState\":"); jb_uint(&jb, rbx_studio_wasm_get_run_state());
    jb_raw(&jb, ",\"partCount\":"); jb_uint(&jb, g_ui.part_count);
    jb_raw(&jb, ",\"instanceCount\":"); jb_uint(&jb, SERVICE_COUNT + g_ui.part_count);
    jb_raw(&jb, ",\"verbDispatches\":"); jb_uint(&jb, rbx_studio_wasm_get_verb_dispatch_count());
    jb_raw(&jb, ",\"lastVerbId\":"); jb_uint(&jb, rbx_studio_wasm_get_last_verb_id());
    jb_char(&jb, '}');

    jb_char(&jb, '}');
    if (jb.pos < jb.cap) {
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

uint32_t rbx_ui_driver_add_node(uint32_t parent_id, const char *name, const char *class_name,
                                float x, float y, float z,
                                float sx, float sy, float sz,
                                uint8_t r, uint8_t g, uint8_t b,
                                float transparency,
                                uint8_t anchored, uint8_t can_collide) {
    ensure_init();
    return ui_add_node_full(parent_id, name, class_name,
                            x, y, z, sx, sy, sz, r, g, b,
                            transparency, anchored, can_collide, "");
}

void rbx_ui_driver_select(uint32_t id) {
    ensure_init();
    g_ui.selected_id = id ? id : ID_WORKSPACE;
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
