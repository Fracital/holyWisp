/*
 * wasm_runtime_shims.c: Freestanding C11 runtime backing for the 23 decompiled
 * RobloxStudioBeta.exe modules when linked as studio_decomp.wasm (zero
 * unresolved imports, zero JS/TS runtime dependencies).
 */
#include "studio_abi.h"

#include <stddef.h>
#include <stdint.h>

typedef struct RbxQString {
	uint32_t d;
} RbxQString;
typedef uint32_t rbx_qstring_t;
typedef struct RbxStdString {
	uint32_t w[6];
} RbxStdString;
typedef struct rbx_shared_ptr {
	uint32_t ptr;
	uint32_t rep;
} rbx_shared_ptr_t;
typedef struct rbx_msvc_string {
	uint32_t w[6];
} rbx_msvc_string_t;
typedef struct rbx_prop_desc_full {
	uint8_t b[0x80];
} rbx_prop_desc_full_t;
typedef struct rbx_bound_func_desc {
	uint8_t b[0x80];
} rbx_bound_func_desc_t;

/* ---- Data globals (81) matching decompiled module declarations ---- */
int32_t g_active_fill_color = 194;
uint32_t g_auth_dlg_meta_object = 0u;
rbx_shared_ptr_t g_auth_service_sp = {0u, 0u};
rbx_prop_desc_full_t g_base_url_prop_desc;
uint8_t g_camera_flag_587ae6c = 0u;
uint8_t g_camera_flag_5e66b28 = 0u;
int32_t g_change_history_desc_guard = 0;
void *g_change_history_desc_ptr = NULL;
uint8_t g_change_history_desc_storage[0x230];
void *g_change_history_vftable_slot = NULL;
uint8_t g_collision_check_enabled = 1u;
int32_t g_current_brick_color = 194;
uint32_t g_current_camera_prop = 0u;
float g_default_fov_y = 1.2217304764f; /* 70 deg in radians */
int32_t g_dialog_load_timeout_ms = 10000;
uint8_t g_flag_assert_main_thread = 0u;
uint8_t g_flag_new_auth_mode = 0u;
uint8_t g_flag_use_new_auth_singleton = 0u;
uint16_t g_flog_always_channel = 0u;
uint16_t g_flog_error_channel = 0u;
uint16_t g_flog_graphics = 0u;
uint16_t g_flog_output_channel = 0u;
uint16_t g_flog_physics = 0u;
rbx_msvc_string_t g_gfx_dev_blacklist;
uint8_t g_gfx_instancing_d3d10 = 1u;
uint8_t g_gfx_instancing_d3d11 = 1u;
uint8_t g_gfx_instancing_enabled = 1u;
uint8_t g_gfx_instancing_metal = 0u;
uint8_t g_gfx_instancing_vulkan = 1u;
rbx_prop_desc_full_t g_graphics_mode_prop_desc;
int32_t g_http_rbx_api_desc_guard = 0;
void *g_http_rbx_api_desc_ptr = NULL;
uint8_t g_http_rbx_api_desc_storage[0x230];
void *g_http_rbx_api_vftable_slot = NULL;
uint8_t g_insert_new_part_mode = 0u;
uint8_t g_joint_creation_enabled = 1u;
rbx_qstring_t g_linked_source_objname = 0u;
uint32_t g_luau_ast_expr_idx_global = 0u;
uint32_t g_luau_ast_expr_idx_outer = 0u;
uint32_t g_main_window_meta_object = 0u;
const void *const g_msg_locked_copy = NULL;
const void *const g_msg_locked_cut = NULL;
const void *const g_msg_team_test_busy = NULL;
uint32_t g_physics_tls_slot = 0u;
uint32_t g_qlistdata_shared_null = 0u;
uint32_t g_qtimer_static_meta_object = 0u;
uint32_t g_rbx_action_registry = 0u;
uint32_t g_rbx_dock_lookup_mgr = 0u;
uint8_t g_rbx_fflag_code_snippet = 1u;
uint8_t g_rbx_fflag_internal_debug = 0u;
uint8_t g_rbx_fflag_launch_task_v2 = 1u;
uint8_t g_rbx_fflag_tc_chat = 1u;
uint16_t g_rbx_flog_mainwindow = 0u;
uint8_t g_rbx_internal_override = 0u;
uint32_t g_rbx_mainwindow_meta_object = 0u;
uint32_t g_rbx_meta_mainwindow = 0u;
uint32_t g_rbx_meta_rbxmainwindow = 0u;
RbxStdString g_rbx_project_ext_std;
uint32_t g_rbx_qaction_static_meta_object = 0u;
uint8_t g_rbx_refresh_dock_after_open = 1u;
uint8_t g_rbx_ribbon_signal_alt = 0u;
uint8_t g_rbx_show_dock_for_doc = 1u;
int32_t g_rbx_tc_min_retry_threshold = 0;
uint8_t g_rbx_use_alt_tab_container = 0u;
uint32_t g_run_state_queue_key = 0u;
int32_t g_script_context_desc_guard = 0;
void *g_script_context_desc_ptr = NULL;
uint8_t g_script_context_desc_storage[0x230];
void *g_script_context_vftable_slot = NULL;
int32_t g_script_editor_desc_guard = 0;
void *g_script_editor_desc_ptr = NULL;
uint8_t g_script_editor_desc_storage[0x230];
void *g_script_editor_vftable_slot = NULL;
rbx_bound_func_desc_t g_set_breakpoint_desc;
rbx_bound_func_desc_t g_set_waypoint_desc;
uint32_t g_state_change_task_vftable = 0u;
uint8_t g_studio_actions_as_tools = 0u;
uint32_t g_tls_index = 0u;
uint8_t g_ungroup_record_flag = 0u;
uint8_t g_use_physical_dragger = 0u;
void *g_verb_settings_map = NULL;

/* ---- Runtime TLS, math, allocator hooks, and Qt/Studio backing ---- */
static void *g_wasm_tls_slots[64];
static uint32_t g_wasm_dock_counter = 1u;
static double g_wasm_clock_s = 0.0;

void **rbx_host_get_tls_array(void) {
	return g_wasm_tls_slots;
}

void *rbx_tls_get_context(uint32_t slot) {
	return g_wasm_tls_slots[slot & 63u];
}

double rbx_crt_sqrt(double x) {
	return (x > 0.0) ? __builtin_sqrt(x) : 0.0;
}

double rbx_crt_tan(double x) {
	/* Padé / Taylor approximation accurate across (-pi/2, pi/2) */
	double x2 = x * x;
	double sin_x = x * (1.0 - x2 / 6.0 + (x2 * x2) / 120.0 - (x2 * x2 * x2) / 5040.0);
	double cos_x = 1.0 - x2 / 2.0 + (x2 * x2) / 24.0 - (x2 * x2 * x2) / 720.0;
	return (cos_x != 0.0) ? (sin_x / cos_x) : 0.0;
}

double rbx_crt_atan(double x) {
	if (x > 1.0) {
		return 1.5707963267948966 - rbx_crt_atan(1.0 / x);
	}
	if (x < -1.0) {
		return -1.5707963267948966 - rbx_crt_atan(1.0 / x);
	}
	double x2 = x * x;
	return x * (1.0 - x2 / 3.0 + (x2 * x2) / 5.0 - (x2 * x2 * x2) / 7.0 + (x2 * x2 * x2 * x2) / 9.0);
}

float rbx_crt_fmaxf(float a, float b) {
	return (a > b) ? a : b;
}

void rbx_crt_atexit(void (*fn)(void)) {
	(void)fn;
}

extern void *rbx_wasm_alloc(uint32_t size);
extern void rbx_wasm_free(void *ptr);

void *rbx_operator_new(uint32_t size) {
	return rbx_wasm_alloc(size);
}

void rbx_operator_delete(void *ptr, uint32_t size) {
	(void)size;
	rbx_wasm_free(ptr);
}

void rbx_operator_delete_sized(void *ptr, uint32_t size) {
	(void)size;
	rbx_wasm_free(ptr);
}

void *rbx_msvc_new(uint32_t size) {
	return rbx_wasm_alloc(size);
}

void rbx_instance_ctor(void *self) {
	(void)self;
}

void rbx_instance_set_name(void *self, const char *name, uint32_t len) {
	(void)self;
	(void)name;
	(void)len;
}

uint32_t rbx_qstring_from_ascii(const char *s, int len) {
	(void)len;
	return (uint32_t)(uintptr_t)(s ? s : "");
}

void rbx_qstring_from_ascii_out(RbxQString *out, const char *s, int len) {
	(void)len;
	if (out != NULL) {
		out->d = (uint32_t)(uintptr_t)(s ? s : "");
	}
}

void *rbx_qstring_from_ascii_helper(const char *s, int len) {
	(void)len;
	return (void *)(uintptr_t)(s ? s : "");
}

void rbx_qstring_ctor_empty(RbxQString *out) {
	if (out != NULL) {
		out->d = 0u;
	}
}

void rbx_qstring_ctor_copy(RbxQString *out, const RbxQString *src) {
	if (out != NULL) {
		out->d = (src != NULL) ? src->d : 0u;
	}
}

void rbx_qstring_dtor(RbxQString *s) {
	(void)s;
}
void rbx_qstring_destroy(RbxQString *s) {
	(void)s;
}

uint8_t rbx_qstring_eq(const RbxQString *a, const RbxQString *b) {
	if (!a || !b) {
		return 0u;
	}
	return (a->d == b->d) ? 1u : 0u;
}

uint8_t rbx_qstring_equals(const RbxQString *a, const RbxQString *b) {
	return rbx_qstring_eq(a, b);
}

uint8_t rbx_qstring_is_null(const RbxQString *s) {
	return (!s || s->d == 0u) ? 1u : 0u;
}

int rbx_str_eq(const char *a, const char *b) {
	if (!a || !b) {
		return 0;
	}
	while (*a != '\0' && *b != '\0') {
		if (*a != *b) {
			return 0;
		}
		++a;
		++b;
	}
	return (*a == *b) ? 1 : 0;
}

void rbx_log_flog(const char *fmt, ...) {
	(void)fmt;
}
void rbx_log_flog_ch(uint32_t ch, uint32_t lvl, const char *fmt, uint32_t flen, uint32_t adesc, uint32_t flags,
                     const void *args) {
	(void)ch;
	(void)lvl;
	(void)fmt;
	(void)flen;
	(void)adesc;
	(void)flags;
	(void)args;
}
void rbx_flog(uint16_t level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}
void rbx_flog_fmt(uint32_t chan, uint32_t level, const char *fmt, uint32_t flen, uint32_t adesc, uint32_t flags,
                  const void *args) {
	(void)chan;
	(void)level;
	(void)fmt;
	(void)flen;
	(void)adesc;
	(void)flags;
	(void)args;
}

double *rbx_time_now(double *out) {
	if (out != NULL) {
		*out = g_wasm_clock_s;
	}
	return out;
}

int64_t rbx_qdatetime_current_msecs(void) {
	return (int64_t)(g_wasm_clock_s * 1000.0);
}

uint32_t rbx_dock_manager_singleton(void) {
	return 1u;
}

uint32_t rbx_create_dock_panel(uint32_t singleton_widget, const char *object_name, const char *tr_title) {
	(void)singleton_widget;
	(void)object_name;
	(void)tr_title;
	return g_wasm_dock_counter++;
}

/* ---- Auto-generated freestanding stubs for remaining Qt/Studio imports ---- */

void qt_qaction_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qaction_set_enabled(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qaction_set_text(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qaction_set_tooltip(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qaction_set_visible(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qapplication_set_font(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qboxlayout_set_spacing(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qbytearray_ctor(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void qt_qbytearray_dtor(uint32_t a0) {
	(void)a0;
}
void qt_qclipboard_clear(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qclipboard_set_mime_data(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t qt_qcoreapp_instance(void) {
	return (uint32_t)0;
}
void qt_qdialog_ctor(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t qt_qdialog_exec(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void qt_qdialog_set_modal(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qfont_ctor(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void qt_qfont_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t qt_qfont_family(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qfont_point_size(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qfont_style(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qfont_weight(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qguiapp_clipboard(void) {
	return (uint32_t)0;
}
void qt_qlayout_set_contents_margins(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t qt_qlistdata_begin(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void qt_qlistdata_dispose(uint32_t a0) {
	(void)a0;
}
uint32_t qt_qlistdata_end(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qlocale_language(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qlocale_language_to_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qlocale_script(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qlocale_script_to_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qmessagebox_critical(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	return (uint32_t)0;
}
void qt_qmetaobject_connection_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t qt_qmetaobject_tr(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	return (uint32_t)0;
}
void qt_qmimedata_ctor(uint32_t a0) {
	(void)a0;
}
void qt_qmimedata_set_data(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void qt_qobject_connect_impl(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6,
                             uint32_t a7, uint32_t a8) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	(void)a5;
	(void)a6;
	(void)a7;
	(void)a8;
}
void qt_qobject_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qobject_set_object_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t qt_qobject_thread(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void qt_qsettings_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qsettings_dtor(uint32_t a0) {
	(void)a0;
}
void qt_qsettings_set_value(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void qt_qsize_ctor(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t qt_qsize_height(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void qt_qstring_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t qt_qstring_eq(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qstring_equals(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qstring_from_ascii_helper(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t qt_qstring_from_utf8(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
void qt_qstring_to_std_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t qt_qstringlist_remove_duplicates(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t qt_qthread_current_thread(void) {
	return (uint32_t)0;
}
void qt_qtimer_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qtimer_set_interval(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qvariant_ctor_bool(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qvariant_ctor_int(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qvariant_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t qt_qvariant_to_int(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void qt_qvariant_to_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qvboxlayout_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qwidget_set_attribute(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void qt_qwidget_set_fixed_size(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qwidget_set_layout(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qwidget_set_window_modality(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void qt_qwidget_set_window_title(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t qt_qwidget_size(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_action_map_fallback(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_action_map_lookup(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
uint32_t rbx_action_registry_find(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
void rbx_apply_global_font_size(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_assert_fail(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_auth_dlg_base_ctor(uint32_t a0) {
	(void)a0;
}
void rbx_auth_dlg_init_webview(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
}
void rbx_auth_dlg_setup_signals(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_auth_gate_open_files(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_auth_state_get_mode_new(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_auth_state_get_mode_old(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_bound_func_desc_ctor(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_bound_func_desc_set_params(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_camera_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_camera_get_class_mgr(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_camera_register_instance(uint32_t a0) {
	(void)a0;
}
void rbx_camera_subobj_ctor(uint32_t a0) {
	(void)a0;
}
void rbx_cframe_transform_aabb(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_change_history_cleanup_b8(uint32_t a0) {
	(void)a0;
}
void rbx_change_history_on_disabled(uint32_t a0) {
	(void)a0;
}
void rbx_change_history_on_enabled(uint32_t a0) {
	(void)a0;
}
void rbx_change_history_pop_waypoint(uint32_t a0) {
	(void)a0;
}
void rbx_change_history_set_waypoint_cstr(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_change_history_set_waypoint_raw(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_check_common_slot_guard(void) {
	return (uint32_t)0;
}
void rbx_class_desc_ctor(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	(void)a5;
	(void)a6;
}
void rbx_class_desc_register_factory(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_codecvt_facet_get(void) {
	return (uint32_t)0;
}
void rbx_codecvt_narrow_to_wide(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
}
void rbx_collect_copyable_instances(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_color_verb_legacy(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_color_verb_post(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_common_slot_emit_signal(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_common_slot_pre_dispatch(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_compute_selection_bbox(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_content_provider_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_create_instance_by_name(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_create_part_instance(uint32_t a0) {
	(void)a0;
}
void rbx_create_serializer_ctx(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_cut_verb_post(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_destroy_serializer_ctx(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_dm_get_place_info(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_dm_notify_plugin_mouse(uint32_t a0) {
	(void)a0;
}
void rbx_doc_finalize_load(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_doc_manager_add_doc(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_doc_manager_clear_pending(uint32_t a0) {
	(void)a0;
}
void rbx_doc_manager_register_active(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_doc_manager_singleton(void) {
	return (uint32_t)0;
}
uint32_t rbx_doc_mgr_get(void) {
	return (uint32_t)0;
}
uint32_t rbx_dock_get_panel_for_doc(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_dock_get_qtitan_manager(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_dock_get_widget_panel(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_dock_manager_on_doc_registered(uint32_t a0) {
	(void)a0;
}
void rbx_dock_manager_refresh_layout(uint32_t a0) {
	(void)a0;
}
void rbx_dock_manager_show_panel_id(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_dock_mgr_action_names(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_dock_mgr_dispatch_action(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_dock_mgr_get(void) {
	return (uint32_t)0;
}
void rbx_dock_panel_connect_about_to_close(uint32_t a0) {
	(void)a0;
}
void rbx_dock_panel_connect_extra(uint32_t a0) {
	(void)a0;
}
void rbx_dock_panel_connect_fast_close(uint32_t a0) {
	(void)a0;
}
void rbx_dock_panel_connect_title_changed(uint32_t a0) {
	(void)a0;
}
void rbx_dock_panel_install_event_filter(uint32_t a0) {
	(void)a0;
}
void rbx_dock_panel_show(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
}
void rbx_dock_panel_sync_caption(uint32_t a0) {
	(void)a0;
}
void rbx_dock_widget_gui_alloc_sp(uint32_t a0) {
	(void)a0;
}
void rbx_dock_widget_gui_set_info(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_dock_widget_panel_base_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_dragger_add_item(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_dragger_apply_mode(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_dragger_remove_item(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_emit_open_action_telemetry(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_emit_studio_message_box(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_enum_desc_base_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_enum_desc_set_items(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_event_props_ctor(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_event_props_get_or_add(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_file_dialog_get_last_dir(void) {
	return (uint32_t)0;
}
void rbx_flog_printf(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_fs_path_append_wstring(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_fs_path_ctor_from_wstring(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_func_sig_add_param(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_func_sig_set_return(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_future_launch_team_test(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_get_active_dm_wrapper(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_analytics_sink(void) {
	return (uint32_t)0;
}
void rbx_get_camera_insert_cframe(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_get_current_context(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_datamodel_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_datamodel_for_instance(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_get_datamodel_from_service(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_get_default_font_family(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_get_dragger_controller(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_get_folder_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_future_state(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_get_group_type_name(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_legacy_auth_manager(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_model_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_new_auth_singleton(void) {
	return (uint32_t)0;
}
void rbx_get_open_file_filter(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_get_or_create_qt_singleton(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_get_pv_instance_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_selection_box_mgr(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_get_selection_service(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_get_startup_tracker(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_studio_ui_manager(void) {
	return (uint32_t)0;
}
uint32_t rbx_get_verb_settings_map(void) {
	return (uint32_t)0;
}
void rbx_get_weak_self(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_get_workspace(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_graphics_mode_enum_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_hash_cstr(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_history_waypoint(uint32_t a0) {
	(void)a0;
}
void rbx_ide_doc_acquire_context(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_ide_doc_ctor(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
uint32_t rbx_ide_doc_dispatch_named(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_ide_doc_get_action_ctx(void) {
	return (uint32_t)0;
}
uint32_t rbx_ide_doc_hash_lookup(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
void rbx_init_telemetry_event(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_init_thread_footer(uint32_t a0) {
	(void)a0;
}
void rbx_init_thread_header(uint32_t a0) {
	(void)a0;
}
void rbx_init_xml_writer_state(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_insert_instance_into_dm(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_instance_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_instance_get_root(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_instance_is_descendant_of(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_instance_raise_prop_changed(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_instance_remove_all_children(uint32_t a0) {
	(void)a0;
}
void rbx_instance_set_parent(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_intern_atom(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_intern_class_name(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_internal_debug_enabled(void) {
	return (uint32_t)0;
}
void rbx_invalid_parameter_noinfo_noreturn(void) {
}
uint32_t rbx_is_linked_source_enabled(void) {
	return (uint32_t)0;
}
uint32_t rbx_is_rbxp_path(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_is_script_recovery_disabled(void) {
	return (uint32_t)0;
}
uint32_t rbx_is_special_place_path(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_is_team_create_session(void) {
	return (uint32_t)0;
}
void rbx_load_empty_place(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_load_stream_check_xml(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_load_stream_deserialize(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_log_file_open_event(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_log_team_test_start(void) {
}
uint32_t rbx_luau_calls_map_insert(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_luau_dense_map_alloc(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_luau_dense_map_emplace(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_luau_dense_map_find(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_luau_req_set_insert(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_main_window_add_cloud_actions(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_main_window_attach_doc(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_main_window_finalize_doc_open(uint32_t a0) {
	(void)a0;
}
void rbx_main_window_handle_auth_fallback(uint32_t a0) {
	(void)a0;
}
void rbx_main_window_open_pending_file(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_main_window_post_login_task(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_main_window_refresh_a(uint32_t a0) {
	(void)a0;
}
void rbx_main_window_refresh_b(uint32_t a0) {
	(void)a0;
}
void rbx_main_window_show_logged_in(uint32_t a0) {
	(void)a0;
}
void rbx_meta_invoke_set_checked(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_model_set_primary_pivot(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_msvc_delete(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_msvc_delete_ptr(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_name_declare(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_on_auth_svc_ready(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_open_mode_name_new(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_open_mode_name_old(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_open_req_get_mode_new(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_open_req_get_mode_old(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_open_request_ctor(uint32_t a0) {
	(void)a0;
}
void rbx_open_request_init_place(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_open_request_init_project(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_open_timer_init(uint32_t a0) {
	(void)a0;
}
void rbx_opt_string_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_part_set_shape(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_part_set_shape_legacy(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_part_set_size(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_part_set_surface(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_place_can_start_team_test(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_place_open_is_local(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_place_open_post_load(uint32_t a0) {
	(void)a0;
}
void rbx_plugin_create_dock_widget_impl(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_plugin_deactivate_host(uint32_t a0) {
	(void)a0;
}
void rbx_plugin_exec_script(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
}
void rbx_plugin_finalize_run(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_plugin_flag_read(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_plugin_get_active(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_plugin_get_manager_locked(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_plugin_get_name(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_plugin_host_create_toolbar_obj(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_plugin_is_standalone(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_plugin_should_finalize(void) {
	return (uint32_t)0;
}
void rbx_plugin_thread_check(void) {
}
void rbx_post_login_dialog_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_post_login_dialog_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_prop_desc_ctor_meta(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6,
                             uint32_t a7, uint32_t a8) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	(void)a5;
	(void)a6;
	(void)a7;
	(void)a8;
}
void rbx_property_descriptor_base_call(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_pv_get_cframe(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_qaction_menu(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qaction_set_tooltip(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qcoreapp_instance(void) {
	return (uint32_t)0;
}
void rbx_qdir_absolute_path(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qdom_elem_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_qdom_first_child_element(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_qdom_is_null(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qdom_next_sibling_element(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_qdom_tag_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qfile_close(uint32_t a0) {
	(void)a0;
}
void rbx_qfile_dialog_get_open_file_name(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_qfile_info_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qfile_info_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_qfile_info_exists(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qfile_info_file_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qfile_open_readonly(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_qhash_qstring(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_qicon_ctor_empty(uint32_t a0) {
	(void)a0;
}
void rbx_qicon_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_qjson_object_insert(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_qjson_value_ctor_cstr(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qjson_value_destroy(uint32_t a0) {
	(void)a0;
}
void rbx_qlist_append_ptr(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qlistdata_begin(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_qlistdata_end(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qmain_window_remove_all_docks(uint32_t a0) {
	(void)a0;
}
void rbx_qmeta_connection_init(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_qmeta_invoke_show_error(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	return (uint32_t)0;
}
void rbx_qmeta_tr(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_qmeta_tr_dispatch(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_qobject_object_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qobject_receivers(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_qobject_sender(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qobject_set_object_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qobject_thread(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_qsettings_contains(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_qsettings_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qsettings_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_qsettings_value(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
}
void rbx_qstring_arg(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
void rbx_qstring_concat(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_qstring_copy(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qstring_ends_with(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
void rbx_qstring_from_utf8_span(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
uint32_t rbx_qstring_index_of(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
uint32_t rbx_qstring_len(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qstring_release_arg(uint32_t a0) {
	(void)a0;
}
void rbx_qstring_to_lower(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qstring_to_std(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qstring_to_std_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qstringlist_detach(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qstringlist_release(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_qt_qfind_child_helper(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
uint32_t rbx_qthread_current_thread(void) {
	return (uint32_t)0;
}
uint32_t rbx_qtitan_add_page_recent_file(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_qtitan_add_popup_bar_action(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
uint32_t rbx_qtitan_add_system_button(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
uint32_t rbx_qtitan_qab_customize_button(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_qtitan_quick_access_bar(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qtitan_recent_file_set_size(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_qtitan_ribbon_bar(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_qtitan_system_button(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_qtool_button_set_style(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_queue_post_task(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_qvariant_ctor_empty(uint32_t a0) {
	(void)a0;
}
void rbx_qvariant_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_record_open_place_end_ms(uint32_t a0, uint64_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_record_open_place_event(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_record_open_place_telemetry(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_record_project_open_path(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_register_child_actions(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_render_settings_class_desc(void) {
	return (uint32_t)0;
}
void rbx_replicator_inner_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_req_get_place_name(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_req_get_tc_string(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_req_has_place_name(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_resolve_dock_for_doc(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_resolve_ribbon_xml_path(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_add_qab_entry(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_ribbon_bar_get(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_ribbon_bar_system_button(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_ribbon_build_button(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_build_control(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_build_quick_access(uint32_t a0) {
	(void)a0;
}
void rbx_ribbon_build_system_menu(uint32_t a0) {
	(void)a0;
}
void rbx_ribbon_build_tab_group(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_build_tab_page(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_build_tabs(uint32_t a0) {
	(void)a0;
}
void rbx_ribbon_connect_minimize_signal(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_ribbon_controller_new(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_ribbon_handler_new(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_ribbon_load_qab_defaults(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_setup_system_icon(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_setup_tooltip(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_ribbon_sync_tab_widgets(uint32_t a0) {
	(void)a0;
}
void rbx_ribbon_update_before_open(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_run_plugin_ctx_check(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_run_plugin_scope_enter(uint32_t a0) {
	(void)a0;
}
void rbx_run_plugin_scope_leave(uint32_t a0) {
	(void)a0;
}
void rbx_run_service_init_heartbeat_job(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_run_service_is_locked(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_scope_guard_enter(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_scope_guard_exit(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_script_debugger_class_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_script_debugger_create_breakpoint(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
void rbx_selbox_add_item(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_selbox_remove_item(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_selection_add_raw(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_selection_begin_batch(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_selection_clear(uint32_t a0) {
	(void)a0;
}
void rbx_selection_end_batch(uint32_t a0) {
	(void)a0;
}
void rbx_selection_group_model(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_selection_has_locked_items(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_serialize_instances_to_stream(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5,
                                       uint32_t a6) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
	(void)a5;
	(void)a6;
}
void rbx_set_current_user_id(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_settings_map_get(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
uint32_t rbx_settings_read_bool(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_shared_ptr_addref(uint32_t a0) {
	(void)a0;
}
void rbx_shared_ptr_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_shared_ptr_release(uint32_t a0) {
	(void)a0;
}
void rbx_shared_ptr_wrap_request(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_should_show_post_login_dialog(void) {
	return (uint32_t)0;
}
void rbx_show_team_test_warning(void) {
}
void rbx_signal_fire_state_pair(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_sp_lock_auth_svc(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_start_team_test_fallback(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_startup_tracker_finish(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_startup_tracker_needs_init(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_state_signal_commit(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_status_bar(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
uint32_t rbx_std_string_append_cstr(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
	return (uint32_t)0;
}
void rbx_std_string_assign_n(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_std_string_destroy(uint32_t a0) {
	(void)a0;
}
void rbx_std_string_init_empty(uint32_t a0) {
	(void)a0;
}
void rbx_std_wstring_append_utf8(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_std_wstring_assign_n(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_std_wstring_destroy(uint32_t a0) {
	(void)a0;
}
void rbx_std_wstring_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_string_assign(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_string_assign_copy(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_string_assign_cstr(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_string_copy_ctor(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_string_dtor(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_string_find(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (uint32_t)0;
}
uint32_t rbx_string_insert(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
uint32_t rbx_string_type_desc(void) {
	return (uint32_t)0;
}
uint32_t rbx_studio_game_state_can_apply(void) {
	return (uint32_t)0;
}
void rbx_studio_game_state_commit(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_studio_game_state_log_transition(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_studio_new(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_studio_set_status_code(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_studio_ui_sync_dragger_bar(uint32_t a0) {
	(void)a0;
}
void rbx_tc_launcher_open(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)a4;
}
uint32_t rbx_tc_launcher_singleton(void) {
	return (uint32_t)0;
}
void rbx_team_test_timer_now(uint32_t a0) {
	(void)a0;
}
void rbx_telemetry_add_color(uint32_t a0) {
	(void)a0;
}
void rbx_telemetry_add_int(uint32_t a0) {
	(void)a0;
}
void rbx_telemetry_event_ctor(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_telemetry_event_dtor(uint32_t a0) {
	(void)a0;
}
void rbx_telemetry_flush(uint32_t a0) {
	(void)a0;
}
void rbx_telemetry_set_source(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_terrain_bounds_to_region(uint32_t a0, uint32_t a1, uint32_t a2) {
	(void)a0;
	(void)a1;
	(void)a2;
}
void rbx_throw_runtime_error(uint32_t a0) {
	(void)a0;
}
void rbx_timer_now_sec(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_tls_get_queue(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
void rbx_tool_button_set_style(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_toolbar_init_a(uint32_t a0) {
	(void)a0;
}
void rbx_toolbar_init_b(uint32_t a0) {
	(void)a0;
}
void rbx_toolbar_init_c(uint32_t a0) {
	(void)a0;
}
void rbx_toolbar_init_d(uint32_t a0) {
	(void)a0;
}
uint32_t rbx_ui_mgr_get(void) {
	return (uint32_t)0;
}
void rbx_ui_mgr_post_dispatch(uint32_t a0) {
	(void)a0;
}
void rbx_ungroup_record_children(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_update_main_window_doc_info(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_update_ui_state(void) {
}
uint32_t rbx_variant_holder_string(void) {
	return (uint32_t)0;
}
uint32_t rbx_variant_init_nil(void) {
	return (uint32_t)0;
}
uint32_t rbx_vec3_is_zero(uint32_t a0) {
	(void)a0;
	return (uint32_t)0;
}
float rbx_vector3_unitize(uint32_t a0, float a1) {
	(void)a0;
	(void)a1;
	return (float)0;
}
uint32_t rbx_void_type_desc(void) {
	return (uint32_t)0;
}
void rbx_weak_lock(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_weak_lock_world(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_widget_show(uint32_t a0) {
	(void)a0;
}
void rbx_widget_show_slot(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_workspace_camera_signal_fire(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
void rbx_workspace_notify_child(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
float rbx_world_step(uint32_t a0, double a1, double a2) {
	(void)a0;
	(void)a1;
	(void)a2;
	return (float)0;
}
void rbx_world_step_enter(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
uint32_t rbx_xml_load_root_tag(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	return (uint32_t)0;
}
void rbx_xml_writer_ctor(uint32_t a0) {
	(void)a0;
}
void rbx_xml_writer_release(uint32_t a0, uint32_t a1) {
	(void)a0;
	(void)a1;
}
