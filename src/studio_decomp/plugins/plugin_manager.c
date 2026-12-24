/*
 * Reorganized C11 PluginManager, Plugin lifecycle, BuiltInPlugins OTA path
 * setup, and StudioGameStateType transition functions from RobloxStudioBeta.exe
 * (PE32 i386, ImageBase 0x00400000).
 */

#include <string.h>

#include "plugins_types.h"

/* External runtime helpers anchored to verified IDA VAs. */
extern void rbx_weak_lock(const rbx_weak_ptr_t *weak, rbx_shared_ptr_t *out); /* VA 0x007bf800 */
extern rbx_plugin_manager_t *rbx_plugin_get_manager_locked(rbx_shared_ptr_t *out_guard); /* VA 0x015c2dd0 */
extern void rbx_dm_notify_plugin_mouse(uint32_t dm_field_1b8); /* VA 0x01b87ec0 */
extern rbx_plugin_t *rbx_plugin_get_active(uint32_t host); /* VA 0x015c1590 */
extern void rbx_plugin_deactivate_host(uint32_t host); /* VA 0x015c35d0 */
extern uint32_t rbx_variant_init_nil(void); /* VA 0x029fe160 */

extern void rbx_plugin_host_create_toolbar_obj(rbx_shared_ptr_t *out); /* VA 0x015c7c50 */
extern void rbx_toolbar_init_a(uint32_t toolbar_ptr); /* VA 0x01785430 */
extern void rbx_toolbar_init_b(uint32_t toolbar_ptr); /* VA 0x007cca80 */
extern void rbx_toolbar_init_c(uint32_t toolbar_ptr); /* VA 0x017855e0 */
extern void rbx_toolbar_init_d(uint32_t toolbar_ptr); /* VA 0x017b8d60 */

extern void rbx_std_string_init_empty(rbx_std_string_t *s); /* VA 0x0078ad10 */
extern rbx_std_string_t *rbx_std_string_append_cstr(rbx_std_string_t *dst, const char *cstr); /* VA 0x0078fe80 */
extern void rbx_std_string_destroy(rbx_std_string_t *s); /* VA 0x0078be70 */
extern void rbx_std_string_assign_n(rbx_std_string_t *dst, const char *src, uint32_t len); /* VA 0x0078ffe0 */
extern void rbx_std_wstring_assign_n(rbx_std_wstring_t *dst, const uint16_t *src, uint32_t len); /* VA 0x00979fa0 */
extern void rbx_std_wstring_destroy(rbx_std_wstring_t *s); /* VA 0x007afcc0 */

extern void *rbx_codecvt_facet_get(void); /* VA 0x02d554f0 */
extern void rbx_codecvt_narrow_to_wide(const char *begin, const char *end,
                                       rbx_std_wstring_t *out, void *facet); /* VA 0x02d59440 */
extern void rbx_operator_delete(void *ptr, size_t size); /* VA 0x02d355b0 */
extern void rbx_invalid_parameter_noinfo_noreturn(void); /* IAT 0x03512370 _invalid_parameter_noinfo_noreturn */
extern void rbx_fs_path_ctor_from_wstring(rbx_std_wstring_t *out,
                                          const rbx_std_wstring_t *src); /* VA 0x0086e160 */
extern rbx_std_wstring_t *rbx_fs_path_append_wstring(rbx_std_wstring_t *base,
                                                     const rbx_std_wstring_t *leaf); /* VA 0x02d55250 */

extern void rbx_plugin_thread_check(void); /* VA 0x0078fc30 */
extern uint8_t rbx_plugin_is_standalone(uint32_t plugin_ptr); /* VA 0x015d0bb0 */
extern void rbx_plugin_exec_script(uint32_t plugin_ptr, void *cb_ctx, uint8_t is_standalone,
                                   uint32_t plugin_ptr_dup); /* VA 0x015beaa0 */
extern void rbx_timer_now_sec(double *out_sec); /* VA 0x02d39f10 */
extern void rbx_run_plugin_scope_enter(void *scope); /* VA 0x014df2c0 */
extern void rbx_run_plugin_scope_leave(void *scope); /* VA 0x014e1940 */
extern uint32_t rbx_run_plugin_ctx_check(uint32_t ctx_plus_12); /* VA 0x00a5a8e0 */
extern const rbx_std_string_t *rbx_plugin_get_name(uint32_t plugin_ptr); /* VA 0x00ff3410 */
extern uint8_t rbx_plugin_should_finalize(void); /* VA 0x01932d60 */
extern void rbx_plugin_finalize_run(uint32_t manager, uint32_t plugin_ptr); /* VA 0x015c2ea0 */

extern uint8_t rbx_studio_game_state_can_apply(void); /* VA 0x00c3c530 */
extern rbx_qstring_t rbx_qstring_from_ascii(const char *s, int len); /* VA 0x0350ec18 QString::fromAscii_helper */
extern rbx_std_string_t rbx_qstring_to_std_string(const rbx_qstring_t *s); /* VA 0x0350ec1c QString::toStdString */
extern void rbx_qstring_destroy(rbx_qstring_t *s); /* VA 0x0350ec3c QString::~QString */
extern void rbx_studio_game_state_log_transition(const rbx_std_string_t *state_name); /* VA 0x01937840 */
extern void rbx_studio_game_state_commit(uint32_t provider_vtbl_addr,
                                         uint32_t target_state); /* VA 0x00dc4b80 */

typedef void (*rbx_ref_destroy_t)(rbx_ref_count_t *rep);
typedef void (*rbx_host_set_active_t)(uint32_t host, rbx_plugin_t *plugin);
typedef void (*rbx_settings_notify_t)(uint32_t settings, uint32_t dm_ptr);
typedef void (*rbx_settings_get_t)(uint32_t settings, uint32_t *out_variant,
                                   uint32_t ns_lo, uint32_t ns_hi,
                                   const rbx_std_string_t *key);
typedef void (*rbx_settings_set_t)(uint32_t settings, uint32_t ns_lo, uint32_t ns_hi,
                                   const rbx_std_string_t *key, const uint32_t *val);
typedef void (*rbx_host_find_toolbar_t)(uint32_t host, rbx_shared_ptr_t *out,
                                        uint32_t dm_ptr, const rbx_std_string_t *key);
typedef void (*rbx_host_register_toolbar_t)(uint32_t host, rbx_shared_ptr_t tb_sp);
typedef uint32_t (*rbx_state_get_active_t)(uint32_t provider_addr);
typedef void (*rbx_profiler_record_t)(uint32_t profiler, const char *name,
                                      uint32_t name_len, double elapsed_ms);

/*
 * MSVC _Deallocate<1> with 4KB _Big_allocation_threshold alignment guard
 * verified in sub_2F0B090 (0x02f0b15b..0x02f0b18b, 0x02f0b202..0x02f0b238).
 */
static void msvc_deallocate(void *ptr, size_t bytes) {
    if (bytes >= 0x1000u) {
        uintptr_t raw = *((uintptr_t *)ptr - 1);
        if (((uintptr_t)ptr - raw - 4u) > 0x1fu) {
            rbx_invalid_parameter_noinfo_noreturn();
        }
        ptr = (void *)raw;
        bytes += 0x23u;
    }
    rbx_operator_delete(ptr, bytes);
}

static void release_shared_ptr(rbx_shared_ptr_t *sp) {
    if (sp->rep != 0) {
        rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)sp->rep;
        if (__atomic_sub_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST) == 0) {
            uint32_t *vtbl = *(uint32_t **)(uintptr_t)rep->vftable;
            ((rbx_ref_destroy_t)(uintptr_t)vtbl[0])(rep);
            if (__atomic_sub_fetch(&rep->weaks, 1, __ATOMIC_SEQ_CST) == 0) {
                ((rbx_ref_destroy_t)(uintptr_t)vtbl[1])(rep);
            }
        }
        sp->rep = 0;
    }
    sp->ptr = 0;
}

static void free_std_string_buf(rbx_std_string_t *s) {
    if (s->cap >= 16u) {
        void *ptr = (void *)(uintptr_t)s->storage.ptr;
        msvc_deallocate(ptr, (size_t)s->cap + 1u);
    }
    s->size = 0;
    s->cap = 15u;
    s->storage.buf[0] = '\0';
}

static void free_std_wstring_buf(rbx_std_wstring_t *ws) {
    if (ws->cap >= 8u) {
        void *ptr = (void *)(uintptr_t)ws->storage.ptr;
        msvc_deallocate(ptr, (size_t)ws->cap * 2u + 2u);
    }
    ws->size = 0;
    ws->cap = 7u;
    ws->storage.buf[0] = 0;
}

/*
 * Exact repeated leaf-path build sequence from sub_2F0B090 (0x02f0b090):
 *   OTAData.json             (0x04da69c8) -> +0x18
 *   BuiltInPlugins           (0x04da69d8) -> +0x30
 *   BuiltInStandalonePlugins (0x04da69e8) -> +0x48
 */
static void ota_assign_child_path(rbx_std_wstring_t *dst,
                                  const rbx_std_wstring_t *base_dir,
                                  const char *leaf_ascii) {
    rbx_std_wstring_t leaf_w;
    leaf_w.storage.buf[0] = 0;
    leaf_w.size = 0;
    leaf_w.cap = 7u;

    rbx_std_string_t leaf_a;
    leaf_a.storage.buf[0] = '\0';
    leaf_a.size = 0;
    leaf_a.cap = 15u;

    uint32_t len = (uint32_t)strlen(leaf_ascii);
    rbx_std_string_assign_n(&leaf_a, leaf_ascii, len);

    if (leaf_a.size != 0) {
        const char *begin =
            (leaf_a.cap >= 16u) ? (const char *)(uintptr_t)leaf_a.storage.ptr : leaf_a.storage.buf;
        const char *end = begin + leaf_a.size;
        void *facet = rbx_codecvt_facet_get();
        rbx_codecvt_narrow_to_wide(begin, end, &leaf_w, facet);
    }

    free_std_string_buf(&leaf_a);

    rbx_std_wstring_t path_base;
    rbx_fs_path_ctor_from_wstring(&path_base, base_dir);
    rbx_std_wstring_t *joined_ref = rbx_fs_path_append_wstring(&path_base, &leaf_w);

    rbx_std_wstring_t path_joined;
    rbx_fs_path_ctor_from_wstring(&path_joined, joined_ref);
    rbx_std_wstring_destroy(&path_base);

    if (dst != &path_joined) {
        const uint16_t *jptr =
            (path_joined.cap >= 8u) ? (const uint16_t *)(uintptr_t)path_joined.storage.ptr
                                    : path_joined.storage.buf;
        rbx_std_wstring_assign_n(dst, jptr, path_joined.size);
    }

    rbx_std_wstring_destroy(&path_joined);
    free_std_wstring_buf(&leaf_w);
}

/*
 * Plugin::GetMouse (VA 0x00b9e930, 51 bytes).
 * Returns a retained shared_ptr copy of Plugin::mouse (+0x7c, +0x80).
 */
rbx_shared_ptr_t *rbx_plugin_get_mouse(const rbx_plugin_t *self, rbx_shared_ptr_t *out) {
    uint32_t rep_addr = self->mouse.rep;
    out->ptr = 0;
    out->rep = 0;
    if (rep_addr != 0) {
        rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)rep_addr;
        __atomic_add_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST);
        rep_addr = self->mouse.rep;
    }
    out->ptr = self->mouse.ptr;
    out->rep = rep_addr;
    return out;
}

/*
 * Plugin::Activate (VA 0x015ca6a0, 225 bytes).
 * Locks DataModel weak_ptr (+0x70), calls host vtbl+0xd0, records activated
 * (+0x8c) and exclusive_mouse (+0x8d), and notifies dm+0x1b8 + settings vtbl+0x90.
 */
uint8_t rbx_plugin_activate(rbx_plugin_t *self, uint8_t exclusive_mouse) {
    rbx_shared_ptr_t dm_guard = {0, 0};
    rbx_weak_lock(&self->data_model, &dm_guard);

    uint32_t *host_vtbl = *(uint32_t **)(uintptr_t)self->manager;
    ((rbx_host_set_active_t)(uintptr_t)host_vtbl[0xd0 / 4])(self->manager, self);

    self->activated = 1;
    if (exclusive_mouse != 0) {
        self->exclusive_mouse = exclusive_mouse;
        uint32_t dm_field = *(uint32_t *)(uintptr_t)(dm_guard.ptr + 0x1b8u);
        rbx_dm_notify_plugin_mouse(dm_field);

        rbx_shared_ptr_t mgr_guard = {0, 0};
        rbx_plugin_manager_t *mgr = rbx_plugin_get_manager_locked(&mgr_guard);
        uint32_t settings = mgr->plugin_settings;
        release_shared_ptr(&mgr_guard);

        uint32_t *settings_vtbl = *(uint32_t **)(uintptr_t)settings;
        ((rbx_settings_notify_t)(uintptr_t)settings_vtbl[0x90 / 4])(settings, dm_guard.ptr);
    }

    release_shared_ptr(&dm_guard);
    return exclusive_mouse;
}

/*
 * Plugin::Deactivate (VA 0x015cc250, 156 bytes).
 * Locks DataModel weak_ptr (+0x70) and deactivates if this plugin is active.
 */
void rbx_plugin_deactivate(rbx_plugin_t *self) {
    rbx_shared_ptr_t dm_guard = {0, 0};
    rbx_weak_lock(&self->data_model, &dm_guard);

    if (rbx_plugin_get_active(self->manager) == self) {
        uint8_t had_exclusive_mouse = self->exclusive_mouse;
        uint32_t *host_vtbl = *(uint32_t **)(uintptr_t)self->manager;
        ((rbx_host_set_active_t)(uintptr_t)host_vtbl[0xd0 / 4])(self->manager, self);
        if (had_exclusive_mouse != 0) {
            rbx_plugin_deactivate_host(self->manager);
        }
    }

    release_shared_ptr(&dm_guard);
}

/*
 * Plugin::GetSetting (VA 0x015d10c0, 236 bytes).
 * Reads a persisted setting from PluginManager::plugin_settings (+0x70)
 * via vtbl+0x10 scoped by Plugin::setting_ns_lo/hi (+0x90/+0x94).
 */
void rbx_plugin_get_setting(const rbx_plugin_t *self, uint32_t *out_variant,
                            rbx_std_string_t key) {
    out_variant[0] = rbx_variant_init_nil();
    out_variant[1] = 0;

    rbx_shared_ptr_t mgr_guard = {0, 0};
    rbx_plugin_manager_t *mgr = rbx_plugin_get_manager_locked(&mgr_guard);
    uint32_t settings = mgr->plugin_settings;
    release_shared_ptr(&mgr_guard);

    uint32_t *settings_vtbl = *(uint32_t **)(uintptr_t)settings;
    ((rbx_settings_get_t)(uintptr_t)settings_vtbl[0x10 / 4])(
        settings, out_variant, self->setting_ns_lo, self->setting_ns_hi, &key);

    free_std_string_buf(&key);
}

/*
 * Plugin::SetSetting (VA 0x015d3a90, 248 bytes).
 * Writes a setting through PluginManager::plugin_settings (+0x70) via vtbl+0x0c.
 */
void rbx_plugin_set_setting(const rbx_plugin_t *self, rbx_std_string_t key,
                            const uint32_t *value_variant) {
    rbx_shared_ptr_t mgr_guard = {0, 0};
    rbx_plugin_manager_t *mgr = rbx_plugin_get_manager_locked(&mgr_guard);
    uint32_t settings = mgr->plugin_settings;
    release_shared_ptr(&mgr_guard);

    uint32_t *settings_vtbl = *(uint32_t **)(uintptr_t)settings;
    ((rbx_settings_set_t)(uintptr_t)settings_vtbl[0x0c / 4])(
        settings, self->setting_ns_lo, self->setting_ns_hi, &key, value_variant);

    free_std_string_buf(&key);
}

/*
 * Plugin::CreateToolbar (VA 0x015cb8d0, 1110 bytes).
 * Builds lookup key (prefix at 0x03e3ff7c + name), queries host vtbl+0x14,
 * and on miss allocates/initializes/registers a new toolbar via host vtbl+0x08.
 */
rbx_shared_ptr_t *rbx_plugin_create_toolbar(rbx_plugin_t *self, rbx_shared_ptr_t *out,
                                            rbx_std_string_t name) {
    rbx_std_string_t key_prefix;
    rbx_std_string_init_empty(&key_prefix);
    rbx_std_string_t *tmp = rbx_std_string_append_cstr(&key_prefix,
                                                       (const char *)(uintptr_t)0x03e3ff7cu);
    const char *name_cstr =
        (name.cap >= 16u) ? (const char *)(uintptr_t)name.storage.ptr : name.storage.buf;
    rbx_std_string_t *key_ref = rbx_std_string_append_cstr(tmp, name_cstr);
    rbx_std_string_t key = *key_ref;
    free_std_string_buf(&key_prefix);

    rbx_shared_ptr_t mgr_guard = {0, 0};
    rbx_plugin_manager_t *mgr = rbx_plugin_get_manager_locked(&mgr_guard);
    uint32_t host = mgr->plugin_host;
    release_shared_ptr(&mgr_guard);

    rbx_shared_ptr_t dm_guard = {0, 0};
    rbx_weak_lock(&self->data_model, &dm_guard);
    uint32_t dm_ptr = dm_guard.ptr;
    release_shared_ptr(&dm_guard);

    rbx_shared_ptr_t found = {0, 0};
    uint32_t *host_vtbl = *(uint32_t **)(uintptr_t)host;
    ((rbx_host_find_toolbar_t)(uintptr_t)host_vtbl[0x14 / 4])(host, &found, dm_ptr, &key);

    if (found.ptr == 0) {
        rbx_shared_ptr_t created = {0, 0};
        rbx_plugin_host_create_toolbar_obj(&created);
        release_shared_ptr(&found);
        found = created;

        rbx_toolbar_init_a(found.ptr);
        rbx_toolbar_init_b(found.ptr);
        rbx_toolbar_init_c(found.ptr);
        rbx_toolbar_init_d(found.ptr);

        rbx_shared_ptr_t reg_mgr_guard = {0, 0};
        rbx_plugin_manager_t *reg_mgr = rbx_plugin_get_manager_locked(&reg_mgr_guard);
        uint32_t reg_host = reg_mgr->plugin_host;
        release_shared_ptr(&reg_mgr_guard);

        rbx_shared_ptr_t tb_copy = {0, 0};
        if (found.rep != 0) {
            rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)found.rep;
            __atomic_add_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST);
        }
        tb_copy.ptr = found.ptr;
        tb_copy.rep = found.rep;

        uint32_t *reg_vtbl = *(uint32_t **)(uintptr_t)reg_host;
        ((rbx_host_register_toolbar_t)(uintptr_t)reg_vtbl[0x08 / 4])(reg_host, tb_copy);
    }

    out->ptr = found.ptr;
    out->rep = found.rep;
    found.ptr = 0;
    found.rep = 0;

    free_std_string_buf(&key);
    free_std_string_buf(&name);
    return out;
}

/*
 * PluginManager::loadPlugin callback wrapper (VA 0x015c1c70, 196 bytes).
 * Checks thread (0x0078fc30), retains plugin shared_ptr, invokes vtbl+0x04
 * of `cb_obj`, and releases both control blocks.
 */
uint32_t rbx_plugin_manager_load_plugin_cb(uint32_t out_result, uint32_t ctx,
                                           rbx_shared_ptr_t plugin,
                                           uint32_t cb_obj, rbx_shared_ptr_t cb_ctrl) {
    typedef void (*load_cb_fn)(uint32_t ctx, uint32_t rep);
    rbx_plugin_thread_check();

    uint32_t *cb_vtbl = *(uint32_t **)(uintptr_t)cb_obj;
    load_cb_fn cb = (load_cb_fn)(uintptr_t)cb_vtbl[1];

    if (plugin.rep != 0) {
        rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)plugin.rep;
        __atomic_add_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST);
    }
    cb(ctx, plugin.rep);
    release_shared_ptr(&plugin);
    release_shared_ptr(&cb_ctrl);
    return out_result;
}

/*
 * PluginManager::runPlugin lambda (VA 0x015bf040, 859 bytes).
 * Checks thread (0x0078fc30), locks Plugin weak_ptr (+0x04), validates context
 * (0x00a5a8e0), measures script execution (0x015beaa0) via 0x02d39f10, reports
 * elapsed ms to profiler vtbl+0x14, and finalizes via 0x015c2ea0 when requested.
 */
void rbx_plugin_manager_run_plugin_lambda(rbx_run_plugin_lambda_t *self, uint32_t context) {
    rbx_plugin_thread_check();

    rbx_shared_ptr_t plugin_sp = {0, 0};
    rbx_weak_lock(&self->plugin, &plugin_sp);
    if (plugin_sp.ptr != 0 && rbx_run_plugin_ctx_check(context + 12u) != 0) {
        uint8_t standalone = rbx_plugin_is_standalone(plugin_sp.ptr);
        uint32_t scope[2] = {0, 0};
        rbx_run_plugin_scope_enter(scope);

        double t0 = 0.0;
        rbx_timer_now_sec(&t0);

        struct {
            uint32_t thunk;      /* 0x015c2360 */
            uint8_t standalone;
            uint8_t pad[3];
            uint32_t unused;
            uint32_t rep;
            uint32_t ctx_token;
        } cb_ctx;
        cb_ctx.thunk = 0x015c2360u;
        cb_ctx.standalone = standalone;
        cb_ctx.unused = 0;
        if (plugin_sp.rep != 0) {
            rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)plugin_sp.rep;
            __atomic_add_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST);
        }
        cb_ctx.rep = plugin_sp.rep;
        cb_ctx.ctx_token = context + 12u;

        rbx_plugin_exec_script(plugin_sp.ptr, &cb_ctx, standalone, plugin_sp.ptr);

        if (cb_ctx.rep != 0) {
            rbx_shared_ptr_t tmp = {0, cb_ctx.rep};
            release_shared_ptr(&tmp);
        }

        double t1 = 0.0;
        rbx_timer_now_sec(&t1);
        double elapsed_ms = (t1 - t0) * 1000.0;

        rbx_run_plugin_scope_leave(scope);

        rbx_shared_ptr_t prof_sp = {0, 0};
        rbx_weak_lock(&self->profiler, &prof_sp);
        if (prof_sp.ptr != 0) {
            uint32_t *prof_vtbl = *(uint32_t **)(uintptr_t)prof_sp.ptr;
            const rbx_std_string_t *name = rbx_plugin_get_name(plugin_sp.ptr);
            const char *name_ptr =
                (name->cap >= 16u) ? (const char *)(uintptr_t)name->storage.ptr : name->storage.buf;
            ((rbx_profiler_record_t)(uintptr_t)prof_vtbl[0x14 / 4])(
                prof_sp.ptr, name_ptr, name->size, elapsed_ms);
        }
        release_shared_ptr(&prof_sp);

        if (rbx_plugin_should_finalize() != 0) {
            rbx_plugin_finalize_run(self->manager, plugin_sp.ptr);
        }
    }
    release_shared_ptr(&plugin_sp);
}

/*
 * OTAPluginPaths initializer (VA 0x02f0b090, 1179 bytes).
 * Assigns base_dir (+0x00) when distinct, then builds:
 *   - ota_data_json          (+0x18): base_dir / "OTAData.json"
 *   - builtin_plugins_dir    (+0x30): base_dir / "BuiltInPlugins"
 *   - builtin_standalone_dir (+0x48): base_dir / "BuiltInStandalonePlugins"
 * using narrow-to-wide codecvt conversion, std::filesystem::path append, and
 * MSVC 4KB aligned deallocation checks.
 */
void rbx_ota_plugin_paths_init(rbx_ota_plugin_paths_t *self, const rbx_std_wstring_t *base_dir) {
    if (&self->base_dir != base_dir) {
        const uint16_t *ptr =
            (base_dir->cap >= 8u) ? (const uint16_t *)(uintptr_t)base_dir->storage.ptr
                                  : base_dir->storage.buf;
        rbx_std_wstring_assign_n(&self->base_dir, ptr, base_dir->size);
    }

    ota_assign_child_path(&self->ota_data_json, base_dir, "OTAData.json");
    ota_assign_child_path(&self->builtin_plugins_dir, base_dir, "BuiltInPlugins");
    ota_assign_child_path(&self->builtin_standalone_dir, base_dir, "BuiltInStandalonePlugins");
}

/*
 * StudioGameStateType transition apply (VA 0x00c43d20, 265 bytes).
 * Clears transition_queued (+0x31c), checks can_apply (0x00c3c530), queries
 * active state via provider vtbl+0x38, maps state (0=Edit, 1=PlayClient,
 * 2=PlayServer, else Null), logs via QString -> std::string (0x01937840), and
 * commits via 0x00dc4b80.
 */
void rbx_studio_game_state_apply(rbx_studio_game_state_ctrl_t *self) {
    self->transition_queued = 0;
    if (rbx_studio_game_state_can_apply() == 0) {
        return;
    }

    uint32_t provider_addr = (uint32_t)(uintptr_t)&self->state_provider_vtbl;
    uint32_t *provider_vtbl = *(uint32_t **)(uintptr_t)provider_addr;
    uint32_t active = ((rbx_state_get_active_t)(uintptr_t)provider_vtbl[0x38 / 4])(provider_addr);

    if (self->target_state != active) {
        const char *name = "Null";
        switch (self->target_state) {
        case RBX_GAME_STATE_EDIT:
            name = "Edit";
            break;
        case RBX_GAME_STATE_PLAY_CLIENT:
            name = "PlayClient";
            break;
        case RBX_GAME_STATE_PLAY_SERVER:
            name = "PlayServer";
            break;
        default:
            name = "Null";
            break;
        }
        rbx_qstring_t qs = rbx_qstring_from_ascii(name, -1);
        rbx_std_string_t ss = rbx_qstring_to_std_string(&qs);
        rbx_studio_game_state_log_transition(&ss);
        rbx_std_string_destroy(&ss);
        rbx_studio_game_state_commit(provider_addr, self->target_state);
        rbx_qstring_destroy(&qs);
    }
}
