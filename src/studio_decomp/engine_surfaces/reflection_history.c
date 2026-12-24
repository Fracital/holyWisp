/*
 * Reconstructed C11: Reflection::PropertyDescriptor & ChangeHistoryService.
 * Source binary: RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */
#include "engine_surfaces_types.h"

#include <stddef.h>
#include <stdint.h>

/* External engine helpers referenced by exact verified IDA VA. */
extern void RBX_THISCALL
rbx_property_descriptor_base_call(void *subobj);                                /* 0x02a013c0 */
extern void RBX_THISCALL
rbx_change_history_set_waypoint_cstr(rbx_change_history_service_t *self,
                                     const char *name);                         /* 0x01bb5e70 */
extern void RBX_THISCALL
rbx_change_history_pop_waypoint(rbx_change_history_service_t *self);            /* 0x01bb3520 */
extern void RBX_THISCALL
rbx_change_history_cleanup_b8(void *state);                                     /* 0x0079e520 */
extern void RBX_THISCALL
rbx_change_history_on_enabled(rbx_change_history_service_t *self);              /* 0x01bb2030 */
extern void RBX_THISCALL
rbx_change_history_on_disabled(rbx_change_history_service_t *self);             /* 0x01bb2ae0 */
extern void RBX_THISCALL
rbx_change_history_set_waypoint_raw(void *self, const char *name);              /* 0x01bb53b0 */
extern void rbx_msvc_delete(void *ptr, uint32_t size);                          /* 0x02d355b0 */

extern void RBX_THISCALL
rbx_bound_func_desc_ctor(void *desc, void *class_desc, const char *name,
                         rbx_func_meta12_t meta, uint32_t flags);               /* 0x02a02790 */
extern void *rbx_void_type_desc(void);                                          /* 0x029fe160 */
extern void RBX_THISCALL
rbx_func_sig_set_return(void *sig, void *type_desc, uint32_t flags);            /* 0x029fe7b0 */
extern void *rbx_string_type_desc(void);                                        /* 0x02154b50 */
extern void RBX_THISCALL
rbx_string_copy_ctor(void *dst, const void *src);                               /* 0x0078ad10 */
extern rbx_variant_holder_t *rbx_variant_holder_string(void);                   /* 0x007c83f0 */
extern void *rbx_name_declare(const char *name);                                /* 0x02b51990 */
extern void RBX_THISCALL
rbx_func_sig_add_param(void *sig, void *name_sym, void *type_desc,
                       rbx_variant_slot_t *default_val, uint32_t flags);        /* 0x029fe6d0 */
extern void rbx_crt_atexit(void (*fn)(void));                                   /* 0x02d66d10 */

extern void rbx_init_thread_header(int32_t *guard);                             /* 0x02d66e58 */
extern void rbx_init_thread_footer(int32_t *guard);                             /* 0x02d66e0e */
extern void *rbx_instance_class_desc(void);                                     /* 0x01c20410 */
extern void RBX_THISCALL
rbx_class_desc_ctor(void *self, void *base_cls, const char *name,
                    uint32_t flag_a, rbx_desc_meta16_t meta,
                    uint32_t flag_b, uint32_t flag_c);                          /* 0x02a00400 */
extern void RBX_CDECL
rbx_class_desc_register_factory(void *desc, void *vftable_slot);                /* 0x02a01e30 */

/* Global data symbols referenced by exact verified IDA VA. */
extern uint32_t g_tls_index;                         /* 0x05f64004 */
extern rbx_bound_func_desc_t g_set_waypoint_desc;    /* 0x05c16e20 */

extern void *g_change_history_desc_ptr;              /* 0x05c17018 */
extern uint8_t g_change_history_desc_storage[0x230]; /* 0x05c17020 */
extern void *g_change_history_vftable_slot;          /* 0x05c17250 */
extern int32_t g_change_history_desc_guard;          /* 0x05c17258 */

static int32_t msvc_tls_init_epoch(void) {
    void **tls_array = rbx_abi_get_tls_array();
    uint8_t *tls_block = (uint8_t *)tls_array[g_tls_index];
    return *(int32_t *)(tls_block + 0xd8);
}

/*
 * VA 0x02a014e0 (12 bytes): Reflection::PropertyDescriptor +0x18 adjustor thunk.
 */
void RBX_THISCALL
rbx_property_descriptor_thunk(rbx_property_descriptor_t *self) {
    rbx_property_descriptor_base_call(&self->base_subobj);
}

/*
 * VA 0x01bb5680 (62 bytes): ChangeHistoryService::ResetWaypoints().
 * Records a "base" waypoint (string VA 0x04a9b79c), pops history down to 1 entry,
 * then clears +0xb8 via 0x0079e520.
 */
void RBX_THISCALL
rbx_change_history_reset_waypoints(rbx_change_history_service_t *self) {
    if (self->enabled == 0) {
        return;
    }
    rbx_change_history_set_waypoint_cstr(self, "base");
    while (self->waypoint_count > 1u) {
        rbx_change_history_pop_waypoint(self);
    }
    rbx_change_history_cleanup_b8(&self->undo_state_b8);
}

/*
 * VA 0x01bb5cf0 (51 bytes): ChangeHistoryService::SetEnabled(bool enabled).
 * Ignores no-op transitions and changes while a recording is active.
 */
void RBX_THISCALL
rbx_change_history_set_enabled(rbx_change_history_service_t *self, uint8_t enabled) {
    if (enabled == self->enabled || self->recording != 0) {
        return;
    }
    self->enabled = enabled;
    if (enabled != 0) {
        rbx_change_history_on_enabled(self);
    } else {
        rbx_change_history_on_disabled(self);
    }
}

/*
 * VA 0x01bb5330 (118 bytes): ChangeHistoryService::SetWaypoint(std::string name).
 * Unwraps MSVC SSO string, delegates to C-string impl, and releases heap buffer.
 */
void RBX_THISCALL
rbx_change_history_set_waypoint_impl(void *self, rbx_msvc_string_t name) {
    const char *cstr = (name.capacity >= 16u) ? name.data.ptr : name.data.buf;
    rbx_change_history_set_waypoint_raw(self, cstr);
    if (name.capacity >= 16u) {
        rbx_msvc_delete(name.data.ptr, name.capacity + 1u);
    }
}

/*
 * VA 0x01bae9d0 (243 bytes): ChangeHistoryService class descriptor singleton initializer.
 * Thread-safe MSVC magic-static initialization of global 0x05c17020.
 * String VA 0x04a9b3b0: "ChangeHistoryService". Vftable VA 0x04a9b89c. Dtor VA 0x034c0750.
 */
RBX_NOINLINE
void *rbx_change_history_service_desc_init(void) {
    if (g_change_history_desc_ptr != NULL) {
        return g_change_history_desc_ptr;
    }
    if (g_change_history_desc_guard > msvc_tls_init_epoch()) {
        rbx_init_thread_header(&g_change_history_desc_guard);
        if (g_change_history_desc_guard == -1) {
            void *base = rbx_instance_class_desc();
            rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 3u};
            rbx_class_desc_ctor(g_change_history_desc_storage, base,
                                "ChangeHistoryService", 1u, meta, 0u, 0u);
            g_change_history_vftable_slot = (void *)0x04a9b89cu;
            rbx_class_desc_register_factory(g_change_history_desc_storage,
                                            &g_change_history_vftable_slot);
            rbx_crt_atexit((void (*)(void))0x034c0750u);
            rbx_init_thread_footer(&g_change_history_desc_guard);
        }
    }
    g_change_history_desc_ptr = g_change_history_desc_storage;
    return g_change_history_desc_storage;
}

/*
 * VA 0x0064afb0 (407 bytes): SetWaypoint reflection descriptor registration.
 * Global desc 0x05c16e20, vftable 0x04a9b648, impl 0x01bb5330.
 * String VAs: "SetWaypoint" (0x04a9b430), "name" (0x03e35d5c).
 * Atexit dtor 0x034c06c0.
 */
void rbx_change_history_set_waypoint_reg(void) {
    rbx_func_meta12_t meta = {0, {0, 0, 0}, 0u, 0u};
    void *cls = rbx_change_history_service_desc_init();
    rbx_bound_func_desc_ctor(&g_set_waypoint_desc, cls, "SetWaypoint", meta, 1u);
    g_set_waypoint_desc.vftable = (uint32_t *)0x04a9b648u;
    g_set_waypoint_desc.impl_fn = 0x01bb5330u;
    g_set_waypoint_desc.extra_44 = 0u;
    g_set_waypoint_desc.default_name = NULL;

    void *void_type = rbx_void_type_desc();
    rbx_func_sig_set_return(g_set_waypoint_desc.sig_20, void_type, 0u);

    rbx_variant_slot_t str_default;
    rbx_variant_slot_t void_default;
    rbx_variant_slot_t *chosen_default;
    uint32_t cleanup_flags;

    if (g_set_waypoint_desc.default_name != NULL) {
        str_default.type_desc = rbx_string_type_desc();
        str_default.holder = NULL;
        rbx_string_copy_ctor(str_default.payload, g_set_waypoint_desc.default_name);
        str_default.holder = rbx_variant_holder_string();
        chosen_default = &str_default;
        cleanup_flags = 1u;
    } else {
        void_default.type_desc = rbx_void_type_desc();
        void_default.holder = NULL;
        chosen_default = &void_default;
        cleanup_flags = 2u;
    }

    void *param_type = rbx_string_type_desc();
    void *param_name = rbx_name_declare("name");
    rbx_func_sig_add_param(g_set_waypoint_desc.sig_20, param_name, param_type,
                           chosen_default, 0u);

    if ((cleanup_flags & 2u) != 0u) {
        cleanup_flags &= ~2u;
        if (void_default.holder != NULL) {
            void_default.holder->destroy(void_default.payload);
        }
    }
    if ((cleanup_flags & 1u) != 0u) {
        if (str_default.holder != NULL) {
            str_default.holder->destroy(str_default.payload);
        }
    }

    rbx_crt_atexit((void (*)(void))0x034c06c0u);
}
