#ifndef STUDIO_DECOMP_PLUGINS_TYPES_H
#define STUDIO_DECOMP_PLUGINS_TYPES_H

/*
 * Struct layouts, enums, and function prototypes for RobloxStudioBeta.exe
 * Plugin System (PE32 i386, ImageBase 0x00400000).
 *
 * Offsets are verified directly against Hex-Rays decompilation and x86
 * disassembly of the target binary.
 */

#include <stddef.h>
#include <stdint.h>

/* MSVC std::_Ref_count_base prefix (shared_ptr/weak_ptr control block). */
typedef struct rbx_ref_count {
    uint32_t vftable; /* [0] _Destroy, [1] _Delete_this */
    int32_t uses;
    int32_t weaks;
} rbx_ref_count_t;
_Static_assert(offsetof(rbx_ref_count_t, uses) == 0x04, "ref_count::uses at +0x04");
_Static_assert(offsetof(rbx_ref_count_t, weaks) == 0x08, "ref_count::weaks at +0x08");

typedef struct rbx_shared_ptr {
    uint32_t ptr;
    uint32_t rep; /* rbx_ref_count_t * */
} rbx_shared_ptr_t;
_Static_assert(sizeof(rbx_shared_ptr_t) == 0x08, "shared_ptr must be 8 bytes");

typedef struct rbx_weak_ptr {
    uint32_t ptr;
    uint32_t rep; /* rbx_ref_count_t * */
} rbx_weak_ptr_t;
_Static_assert(sizeof(rbx_weak_ptr_t) == 0x08, "weak_ptr must be 8 bytes");

/* MSVC std::basic_string<char> layout (x86 Release, 24 bytes). */
typedef struct rbx_std_string {
    union {
        char buf[16];
        uint32_t ptr;
    } storage;
    uint32_t size;
    uint32_t cap;
} rbx_std_string_t;
_Static_assert(sizeof(rbx_std_string_t) == 0x18, "std::string must be 24 bytes");

/* MSVC std::basic_string<wchar_t> layout (x86 Release, 24 bytes). */
typedef struct rbx_std_wstring {
    union {
        uint16_t buf[8];
        uint32_t ptr;
    } storage;
    uint32_t size;
    uint32_t cap;
} rbx_std_wstring_t;
_Static_assert(sizeof(rbx_std_wstring_t) == 0x18, "std::wstring must be 24 bytes");

/*
 * MSVC std::_Func_base vftable prefix and std::function storage (x86 Release).
 * Verified in Plugin::CreateDockWidgetPluginGui (0x015cac90):
 *   - 36-byte inline small-buffer storage at +0x00..+0x23
 *   - _Impl pointer at +0x24
 *   - total size 40 bytes (0x28)
 */
typedef struct rbx_std_func_impl {
    uint32_t vftable; /* [0]=_Copy(+0x00), [1]=_Move(+0x04), [4]=_Delete_this(+0x10) */
} rbx_std_func_impl_t;

typedef struct rbx_std_function {
    uint32_t storage[9];
    rbx_std_func_impl_t *impl;
} rbx_std_function_t;
_Static_assert(offsetof(rbx_std_function_t, impl) == 0x24, "std::function::impl at +0x24");
_Static_assert(sizeof(rbx_std_function_t) == 0x28, "std::function must be 40 bytes");

/*
 * DockWidgetPluginGuiInfo value object (24 bytes / 6 dwords), copied via
 * movups + movq in Plugin::CreateDockWidgetPluginGui (0x015cac90).
 */
typedef struct rbx_dock_widget_info {
    uint32_t words[6];
} rbx_dock_widget_info_t;
_Static_assert(sizeof(rbx_dock_widget_info_t) == 0x18, "DockWidgetPluginGuiInfo must be 24 bytes");

/*
 * Heap-allocated 48-byte std::function wrapper node created in
 * Plugin::CreateDockWidgetPluginGui (0x015cac90) with vftable 0x04a1e498.
 */
typedef struct rbx_dock_widget_cb_wrapper {
    uint32_t vftable;           /* +0x00: 0x04a1e498 */
    uint32_t pad_0004;          /* +0x04 */
    rbx_std_function_t inner;   /* +0x08..+0x2f (impl at +0x2c) */
} rbx_dock_widget_cb_wrapper_t;
_Static_assert(offsetof(rbx_dock_widget_cb_wrapper_t, inner) == 0x08,
               "wrapper::inner at +0x08");
_Static_assert(sizeof(rbx_dock_widget_cb_wrapper_t) == 0x30,
               "wrapper must be 48 bytes");

/* Qt5 opaque value types sized to Win32 i386 ABI. */
typedef struct rbx_qstring {
    uint32_t d; /* QTypedArrayData<ushort> * */
} rbx_qstring_t;
_Static_assert(sizeof(rbx_qstring_t) == 0x04, "QString must be 4 bytes");

typedef struct rbx_qjson_value {
    uint32_t words[6]; /* QJsonValue (24 bytes on Qt5 Win32 i386) */
} rbx_qjson_value_t;
_Static_assert(sizeof(rbx_qjson_value_t) == 0x18, "QJsonValue must be 24 bytes");

typedef struct rbx_qmeta_connection {
    uint32_t d_ptr; /* QMetaObject::ConnectionPrivate * */
} rbx_qmeta_connection_t;
_Static_assert(sizeof(rbx_qmeta_connection_t) == 0x04, "QMetaObject::Connection must be 4 bytes");

/*
 * RBX::Security::Permissions enum observed in sub_7B38A0 (0x007b38a0).
 * Reflection string table at 0x03e31f18..0x03e33370.
 */
typedef enum rbx_security_permission {
    RBX_SEC_NONE = 0,                    /* "None" (0x03e31f18) */
    RBX_SEC_PLUGIN = 1,                  /* "PluginSecurity" (0x03e332f8) */
    RBX_SEC_LOCAL_USER = 3,              /* "LocalUserSecurity" (0x03e33320) */
    RBX_SEC_WRITE_PLAYER = 4,            /* "WritePlayerSecurity" (0x03e33334) */
    RBX_SEC_ROBLOX_SCRIPT = 5,           /* "RobloxScriptSecurity" (0x03e33308) */
    RBX_SEC_ROBLOX = 6,                  /* "RobloxSecurity" (0x03e33348) */
    RBX_SEC_NOT_ACCESSIBLE = 7           /* "NotAccessibleSecurity" (0x03e33358) */
} rbx_security_permission_t;

/*
 * RBX::StudioGameStateType enum observed in sub_C43D20 (0x00c43d20).
 * String literals at 0x03f3b4b0..0x03f3b4c4, 0x03e57598.
 */
typedef enum rbx_studio_game_state_type {
    RBX_GAME_STATE_EDIT = 0,             /* "Edit" (0x03f3b4b0) */
    RBX_GAME_STATE_PLAY_CLIENT = 1,      /* "PlayClient" (0x03f3b4b8) */
    RBX_GAME_STATE_PLAY_SERVER = 2,      /* "PlayServer" (0x03f3b4c4) */
    RBX_GAME_STATE_NULL = 3              /* "Null" (0x03e57598) */
} rbx_studio_game_state_type_t;

/*
 * RBX::Plugin layout verified across:
 *   - Plugin::GetMouse      (0x00b9e930): +0x7c, +0x80
 *   - Plugin::Activate      (0x015ca6a0): +0x6c, +0x70, +0x8c, +0x8d
 *   - Plugin::Deactivate    (0x015cc250): +0x6c, +0x70, +0x8d
 *   - Plugin::GetSetting    (0x015d10c0): +0x90, +0x94
 *   - Plugin::CreateToolbar (0x015cb8d0): +0x6c, +0x70
 */
typedef struct rbx_plugin {
    uint8_t pad_0000[0x006c];
    uint32_t manager;                    /* +0x6c (108): PluginManager * */
    rbx_weak_ptr_t data_model;           /* +0x70 (112): weak_ptr<DataModel> */
    uint8_t pad_0078[0x0004];
    rbx_shared_ptr_t mouse;              /* +0x7c (124): shared_ptr<PluginMouse> */
    uint8_t pad_0084[0x0008];
    uint8_t activated;                   /* +0x8c (140): active flag */
    uint8_t exclusive_mouse;             /* +0x8d (141): exclusive mouse flag */
    uint8_t pad_008e[0x0002];
    uint32_t setting_ns_lo;              /* +0x90 (144): plugin setting namespace */
    uint32_t setting_ns_hi;              /* +0x94 (148): plugin setting namespace */
} rbx_plugin_t;

_Static_assert(offsetof(rbx_plugin_t, manager) == 0x6c, "Plugin::manager at +0x6c");
_Static_assert(offsetof(rbx_plugin_t, data_model) == 0x70, "Plugin::data_model at +0x70");
_Static_assert(offsetof(rbx_plugin_t, mouse) == 0x7c, "Plugin::mouse at +0x7c");
_Static_assert(offsetof(rbx_plugin_t, activated) == 0x8c, "Plugin::activated at +0x8c");
_Static_assert(offsetof(rbx_plugin_t, exclusive_mouse) == 0x8d, "Plugin::exclusive_mouse at +0x8d");
_Static_assert(offsetof(rbx_plugin_t, setting_ns_lo) == 0x90, "Plugin::setting_ns_lo at +0x90");
_Static_assert(offsetof(rbx_plugin_t, setting_ns_hi) == 0x94, "Plugin::setting_ns_hi at +0x94");

/*
 * RBX::PluginManager partial layout verified across:
 *   - Plugin::CreateToolbar (0x015cb8d0): +0x6c (host)
 *   - Plugin::GetSetting    (0x015d10c0): +0x70 (settings)
 *   - Plugin::SetSetting    (0x015d3a90): +0x70 (settings)
 *   - Plugin::Activate      (0x015ca6a0): +0x70 (settings/host)
 */
typedef struct rbx_plugin_manager {
    uint8_t pad_0000[0x006c];
    uint32_t plugin_host;                /* +0x6c (108): IStudioPluginHost * */
    uint32_t plugin_settings;            /* +0x70 (112): IStudioPluginSettings * */
} rbx_plugin_manager_t;

_Static_assert(offsetof(rbx_plugin_manager_t, plugin_host) == 0x6c, "PluginManager::plugin_host at +0x6c");
_Static_assert(offsetof(rbx_plugin_manager_t, plugin_settings) == 0x70, "PluginManager::plugin_settings at +0x70");

/*
 * PluginDockWidgetPanel layout verified in ctor sub_2EFACB0 (0x02efacb0).
 * Primary vftable: 0x04da5d24, secondary vftable: 0x04da5dfc.
 */
typedef struct rbx_plugin_dock_widget_panel {
    uint32_t vftable_primary;            /* +0x00: 0x04da5d24 */
    uint32_t pad_0004;
    uint32_t vftable_secondary;          /* +0x08: 0x04da5dfc */
    uint8_t pad_000c[0x0018];
    uint32_t close_callback;             /* +0x24: close handler callback */
    rbx_qmeta_connection_t close_conn;   /* +0x28: QMetaObject::Connection */
} rbx_plugin_dock_widget_panel_t;

_Static_assert(offsetof(rbx_plugin_dock_widget_panel_t, vftable_primary) == 0x00,
               "PluginDockWidgetPanel::vftable_primary at +0x00");
_Static_assert(offsetof(rbx_plugin_dock_widget_panel_t, vftable_secondary) == 0x08,
               "PluginDockWidgetPanel::vftable_secondary at +0x08");
_Static_assert(offsetof(rbx_plugin_dock_widget_panel_t, close_callback) == 0x24,
               "PluginDockWidgetPanel::close_callback at +0x24");
_Static_assert(offsetof(rbx_plugin_dock_widget_panel_t, close_conn) == 0x28,
               "PluginDockWidgetPanel::close_conn at +0x28");

/*
 * OTAPluginPaths layout verified in sub_2F0B090 (0x02f0b090).
 * Holds wide paths for OTAData.json, BuiltInPlugins, and BuiltInStandalonePlugins.
 */
typedef struct rbx_ota_plugin_paths {
    rbx_std_wstring_t base_dir;                  /* +0x00 (v2 + 0) */
    rbx_std_wstring_t ota_data_json;             /* +0x18 (v2 + 6 dwords) */
    rbx_std_wstring_t builtin_plugins_dir;       /* +0x30 (v2 + 12 dwords) */
    rbx_std_wstring_t builtin_standalone_dir;    /* +0x48 (v2 + 18 dwords) */
} rbx_ota_plugin_paths_t;

_Static_assert(offsetof(rbx_ota_plugin_paths_t, base_dir) == 0x00, "OTA::base_dir at +0x00");
_Static_assert(offsetof(rbx_ota_plugin_paths_t, ota_data_json) == 0x18, "OTA::ota_data_json at +0x18");
_Static_assert(offsetof(rbx_ota_plugin_paths_t, builtin_plugins_dir) == 0x30,
               "OTA::builtin_plugins_dir at +0x30");
_Static_assert(offsetof(rbx_ota_plugin_paths_t, builtin_standalone_dir) == 0x48,
               "OTA::builtin_standalone_dir at +0x48");

/*
 * StudioGameStateController partial layout verified in sub_C43D20 (0x00c43d20).
 */
typedef struct rbx_studio_game_state_ctrl {
    uint8_t pad_0000[0x02bc];
    uint32_t state_provider_vtbl;        /* +0x2bc (700): vtbl+0x38 returns active state */
    uint8_t pad_02c0[0x0058];
    uint32_t target_state;               /* +0x318 (792): rbx_studio_game_state_type_t */
    uint8_t transition_queued;           /* +0x31c (796): cleared to 0 on apply */
} rbx_studio_game_state_ctrl_t;

_Static_assert(offsetof(rbx_studio_game_state_ctrl_t, state_provider_vtbl) == 0x2bc,
               "StudioGameStateCtrl::state_provider_vtbl at +0x2bc");
_Static_assert(offsetof(rbx_studio_game_state_ctrl_t, target_state) == 0x318,
               "StudioGameStateCtrl::target_state at +0x318");
_Static_assert(offsetof(rbx_studio_game_state_ctrl_t, transition_queued) == 0x31c,
               "StudioGameStateCtrl::transition_queued at +0x31c");

/* RunPlugin lambda closure observed in sub_15BF040 (0x015bf040). */
typedef struct rbx_run_plugin_lambda {
    uint32_t manager;                    /* +0x00 */
    rbx_weak_ptr_t plugin;               /* +0x04 */
    rbx_weak_ptr_t profiler;             /* +0x0c */
} rbx_run_plugin_lambda_t;

_Static_assert(offsetof(rbx_run_plugin_lambda_t, manager) == 0x00, "RunPluginLambda::manager at +0x00");
_Static_assert(offsetof(rbx_run_plugin_lambda_t, plugin) == 0x04, "RunPluginLambda::plugin at +0x04");
_Static_assert(offsetof(rbx_run_plugin_lambda_t, profiler) == 0x0c, "RunPluginLambda::profiler at +0x0c");

/* Reflection descriptor and vftable VAs. */
#define RBX_VA_PLUGIN_DESC_CREATE_TOOLBAR       0x05bd46c8u
#define RBX_VA_PLUGIN_DESC_CREATE_DOCK_WIDGET   0x05bd4330u
#define RBX_VA_PLUGIN_DESC_GET_SETTING          0x05bd4768u
#define RBX_VA_PLUGIN_DESC_SET_SETTING          0x05bd4718u
#define RBX_VA_PLUGIN_DESC_GET_MOUSE            0x05bd4558u
#define RBX_VA_PLUGIN_DESC_ACTIVATE             0x05bd4630u
#define RBX_VA_PLUGIN_DESC_DEACTIVATE           0x05bd4680u

#define RBX_VA_DOCK_WIDGET_CB_WRAPPER_VFTBL      0x04a1e498u
#define RBX_VA_PLUGIN_DOCK_PANEL_VFTBL_PRIMARY   0x04da5d24u
#define RBX_VA_PLUGIN_DOCK_PANEL_VFTBL_SECONDARY 0x04da5dfcu

#define RBX_VA_FLAG_DOCK_PANEL_FAST_CLOSE       0x0589d8e4u
#define RBX_VA_FLAG_DOCK_PANEL_ABOUT_TO_CLOSE   0x05849c1cu
#define RBX_VA_FLAG_DOCK_PANEL_EXTRA_CONNECT    0x0589d8dcu

/* Prototypes for reorganized plugin subsystem functions. */
rbx_shared_ptr_t *rbx_plugin_get_mouse(const rbx_plugin_t *self, rbx_shared_ptr_t *out);
uint8_t rbx_plugin_activate(rbx_plugin_t *self, uint8_t exclusive_mouse);
void rbx_plugin_deactivate(rbx_plugin_t *self);
void rbx_plugin_get_setting(const rbx_plugin_t *self, uint32_t *out_variant,
                            rbx_std_string_t key);
void rbx_plugin_set_setting(const rbx_plugin_t *self, rbx_std_string_t key,
                            const uint32_t *value_variant);
rbx_shared_ptr_t *rbx_plugin_create_toolbar(rbx_plugin_t *self, rbx_shared_ptr_t *out,
                                            rbx_std_string_t name);
uint32_t rbx_plugin_manager_load_plugin_cb(uint32_t out_result, uint32_t ctx,
                                           rbx_shared_ptr_t plugin,
                                           uint32_t cb_vtbl, rbx_shared_ptr_t cb_ctrl);
void rbx_plugin_manager_run_plugin_lambda(rbx_run_plugin_lambda_t *self, uint32_t context);
void rbx_ota_plugin_paths_init(rbx_ota_plugin_paths_t *self, const rbx_std_wstring_t *base_dir);
void rbx_studio_game_state_apply(rbx_studio_game_state_ctrl_t *self);

void rbx_plugin_create_dock_widget_gui(rbx_plugin_t *self, rbx_shared_ptr_t *out,
                                       const rbx_dock_widget_info_t *info,
                                       rbx_std_function_t cb_a,
                                       rbx_std_function_t cb_b);
rbx_plugin_dock_widget_panel_t *rbx_plugin_dock_widget_panel_ctor(
    rbx_plugin_dock_widget_panel_t *self, void *dock_manager, uint32_t close_callback);

void rbx_security_permission_to_json(int32_t perm, void *json_obj, rbx_qstring_t key);
const char *rbx_security_permission_name(int32_t perm);
int rbx_security_check_plugin_capability(int32_t caller_perm, int32_t required_perm);

#endif /* STUDIO_DECOMP_PLUGINS_TYPES_H */
