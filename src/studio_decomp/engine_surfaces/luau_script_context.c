/*
 * Reconstructed C11: Luau / ScriptContext / ScriptDebugger / ScriptEditorService.
 * Source binary: RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */
#include "engine_surfaces_types.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* External engine helpers referenced by exact verified IDA VA. */
extern rbx_shared_ptr_t *RBX_THISCALL
rbx_script_debugger_create_breakpoint(void *self, rbx_shared_ptr_t *out,
                                      int32_t line, uint8_t is_ctx_dep);        /* 0x0177cd10 */
extern void *rbx_script_debugger_class_desc(void);                                /* 0x017708d0 */
extern void RBX_THISCALL
rbx_bound_func_desc_ctor(void *desc, void *class_desc, const char *name,
                         rbx_func_meta12_t meta, uint32_t flags);                 /* 0x02a02790 */
extern void RBX_THISCALL
rbx_bound_func_desc_set_params(void *desc, const char *p1, const char *p2);       /* 0x017773c0 */
extern void rbx_crt_atexit(void (*fn)(void));                                     /* 0x02d66d10 */

extern void rbx_init_thread_header(int32_t *guard);                               /* 0x02d66e58 */
extern void rbx_init_thread_footer(int32_t *guard);                               /* 0x02d66e0e */
extern void *rbx_instance_class_desc(void);                                       /* 0x01c20410 */
extern void RBX_THISCALL
rbx_class_desc_ctor(void *self, void *base_cls, const char *name,
                    uint32_t flag_a, rbx_desc_meta16_t meta,
                    uint32_t flag_b, uint32_t flag_c);                            /* 0x02a00400 */
extern void RBX_CDECL
rbx_class_desc_register_factory(void *desc, void *vftable_slot);                  /* 0x02a01e30 */

extern rbx_luau_call_entry_t *RBX_THISCALL
rbx_luau_calls_map_insert(rbx_luau_dense_map_t *map, void *key);                  /* 0x021a9980 */
extern void **RBX_THISCALL
rbx_luau_req_set_insert(void *set, void *key);                                    /* 0x021a9a80 */
extern void *RBX_THISCALL
rbx_luau_dense_map_find(const rbx_luau_dense_map_t *map, void *key);              /* 0x02193fe0 */
extern void RBX_THISCALL
rbx_luau_dense_map_alloc(rbx_luau_dense_map_t *out, const uint32_t *empty_key,
                         uint32_t capacity);                                      /* 0x021a9250 */
extern rbx_luau_map_bucket_t *RBX_THISCALL
rbx_luau_dense_map_emplace(rbx_luau_dense_map_t *map, void *key);                 /* 0x02194500 */
extern void rbx_msvc_delete_ptr(void *ptr);                                       /* 0x02d355b0 */

/* Global data symbols referenced by exact verified IDA VA. */
extern uint32_t g_tls_index;                        /* 0x05f64004 */

extern rbx_bound_func_desc_t g_set_breakpoint_desc; /* 0x05bed370 */

extern void *g_script_context_desc_ptr;             /* 0x05bca13c */
extern uint8_t g_script_context_desc_storage[0x230]; /* 0x05bca140 */
extern void *g_script_context_vftable_slot;         /* 0x05bca370 */
extern int32_t g_script_context_desc_guard;         /* 0x05bca378 */

extern void *g_script_editor_desc_ptr;              /* 0x05b7e7a8 */
extern uint8_t g_script_editor_desc_storage[0x230]; /* 0x05b7e7b0 */
extern void *g_script_editor_vftable_slot;          /* 0x05b7e9e0 */
extern int32_t g_script_editor_desc_guard;          /* 0x05b7e9e8 */

extern uint32_t g_luau_ast_expr_idx_outer;          /* 0x05b29e30 */
extern uint32_t g_luau_ast_expr_idx_global;         /* 0x05b29e28 */

static int32_t msvc_tls_init_epoch(void) {
    void **tls_array = rbx_abi_get_tls_array();
    uint8_t *tls_block = (uint8_t *)tls_array[g_tls_index];
    return *(int32_t *)(tls_block + 0xd8);
}

static void ref_count_release(rbx_ref_count_base_t *rep) {
    int32_t prev_uses = __sync_fetch_and_sub(&rep->uses, 1);
    if (prev_uses == 1) {
        typedef void(RBX_THISCALL * dtor_fn)(void *);
        ((dtor_fn)rep->vftable[0])(rep);
        int32_t prev_weaks = __sync_fetch_and_sub(&rep->weaks, 1);
        if (prev_weaks == 1) {
            ((dtor_fn)rep->vftable[1])(rep);
        }
    }
}

/*
 * VA 0x0177cea0 (111 bytes): ScriptDebugger::SetBreakpoint implementation.
 * Delegates to internal creator (0x0177cd10), moves shared_ptr to out,
 * and drops the temporary ref count using atomic lock xadd.
 */
rbx_shared_ptr_t *RBX_THISCALL
rbx_script_debugger_set_breakpoint_impl(void *self, rbx_shared_ptr_t *out,
                                        int32_t line, uint8_t is_ctx_dep) {
    rbx_shared_ptr_t tmp;
    rbx_shared_ptr_t *res =
        rbx_script_debugger_create_breakpoint(self, &tmp, line, is_ctx_dep);
    out->ptr = res->ptr;
    out->rep = res->rep;
    res->ptr = NULL;
    res->rep = NULL;
    if (tmp.rep != NULL) {
        ref_count_release(tmp.rep);
    }
    return out;
}

/*
 * VA 0x005ea6e0 (190 bytes): static initializer registering
 * ScriptDebugger:SetBreakpoint(line, isContextDependentBreakpoint).
 * Uses global descriptor at 0x05bed370, vftable 0x04a41e6c, impl 0x0177cea0,
 * and atexit destructor 0x034a8b90.
 */
void rbx_script_debugger_set_breakpoint_reg(void) {
    rbx_func_meta12_t meta = {0, {0, 0, 0}, 0u, 0u};
    void *cls = rbx_script_debugger_class_desc();
    rbx_bound_func_desc_ctor(&g_set_breakpoint_desc, cls, "SetBreakpoint", meta, 0u);
    g_set_breakpoint_desc.vftable = (uint32_t *)0x04a41e6cu;
    g_set_breakpoint_desc.impl_fn = 0x0177cea0u;
    g_set_breakpoint_desc.extra_44 = 0u;
    g_set_breakpoint_desc.default_name = NULL;
    g_set_breakpoint_desc.extra_4c = 0u;
    rbx_bound_func_desc_set_params(&g_set_breakpoint_desc,
                                   "line", "isContextDependentBreakpoint");
    rbx_crt_atexit((void (*)(void))0x034a8b90u);
}

/*
 * VA 0x014d91e0 (243 bytes): ScriptContext class descriptor singleton initializer.
 * Thread-safe MSVC magic-static initialization of global 0x05bca140.
 * String VA 0x03f8836c: "ScriptContext". Vftable VA 0x04a0e238. Dtor VA 0x0349d260.
 */
void *rbx_script_context_desc_init(void) {
    if (g_script_context_desc_ptr != NULL) {
        return g_script_context_desc_ptr;
    }
    if (g_script_context_desc_guard > msvc_tls_init_epoch()) {
        rbx_init_thread_header(&g_script_context_desc_guard);
        if (g_script_context_desc_guard == -1) {
            void *base = rbx_instance_class_desc();
            rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 1u};
            rbx_class_desc_ctor(g_script_context_desc_storage, base,
                                "ScriptContext", 1u, meta, 0u, 0u);
            g_script_context_vftable_slot = (void *)0x04a0e238u;
            rbx_class_desc_register_factory(g_script_context_desc_storage,
                                            &g_script_context_vftable_slot);
            rbx_crt_atexit((void (*)(void))0x0349d260u);
            rbx_init_thread_footer(&g_script_context_desc_guard);
        }
    }
    g_script_context_desc_ptr = g_script_context_desc_storage;
    return g_script_context_desc_storage;
}

/*
 * VA 0x00cc6c10 (243 bytes): ScriptEditorService class descriptor singleton initializer.
 * Thread-safe MSVC magic-static initialization of global 0x05b7e7b0.
 * String VA 0x03f49608: "ScriptEditorService". Vftable VA 0x03f49cb0. Dtor VA 0x0347a580.
 */
void *rbx_script_editor_service_desc_init(void) {
    if (g_script_editor_desc_ptr != NULL) {
        return g_script_editor_desc_ptr;
    }
    if (g_script_editor_desc_guard > msvc_tls_init_epoch()) {
        rbx_init_thread_header(&g_script_editor_desc_guard);
        if (g_script_editor_desc_guard == -1) {
            void *base = rbx_instance_class_desc();
            rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 1u};
            rbx_class_desc_ctor(g_script_editor_desc_storage, base,
                                "ScriptEditorService", 1u, meta, 1u, 0u);
            g_script_editor_vftable_slot = (void *)0x03f49cb0u;
            rbx_class_desc_register_factory(g_script_editor_desc_storage,
                                            &g_script_editor_vftable_slot);
            rbx_crt_atexit((void (*)(void))0x0347a580u);
            rbx_init_thread_footer(&g_script_editor_desc_guard);
        }
    }
    g_script_editor_desc_ptr = g_script_editor_desc_storage;
    return g_script_editor_desc_storage;
}

/*
 * VA 0x021b0de0 (492 bytes): Luau AST require() call visitor.
 * Records single-arg calls to "require" (string VA 0x04a0cc14) in required_mods (+0x1c);
 * otherwise indexes each argument pointer in calls_map (+0x08) with open-addressed
 * quadratic probing rehash at 75% load factor.
 */
uint8_t RBX_THISCALL
rbx_luau_require_handler(rbx_luau_require_visitor_t *self,
                         rbx_luau_ast_node_t *node) {
    if (node->args_size == 1u && node->args_cap == 1u) {
        rbx_luau_call_entry_t *entry =
            rbx_luau_calls_map_insert(&self->calls_map, node->args);
        entry->node = node;

        rbx_luau_ast_node_t *func = (rbx_luau_ast_node_t *)(*node->func_ptr);
        rbx_luau_ast_node_t *outer =
            (func->class_index == g_luau_ast_expr_idx_outer) ? func : NULL;
        if (outer != NULL) {
            rbx_luau_ast_node_t *inner = (rbx_luau_ast_node_t *)outer->child_18;
            rbx_luau_ast_node_t *global =
                (inner->class_index == g_luau_ast_expr_idx_global) ? inner : NULL;
            if (global != NULL && global->child_18 != NULL &&
                strcmp((const char *)global->child_18, "require") == 0) {
                entry->is_require = 1u;
                void *arg0 = *node->args;
                void **slot = rbx_luau_req_set_insert(self->required_mods, arg0);
                *slot = arg0;
                return 1u;
            }
        }
        entry->is_require = 0u;
        return 1u;
    }

    rbx_luau_dense_map_t *map = &self->calls_map;
    for (uint32_t i = 0; i < node->args_size; i++) {
        void *arg_ptr = &node->args[i];
        uint32_t cap = map->capacity;
        uint32_t threshold = (cap + cap * 2u) >> 2;
        if (map->size >= threshold && rbx_luau_dense_map_find(map, arg_ptr) == NULL) {
            uint32_t new_cap = (cap == 0u) ? 16u : (cap + cap);
            rbx_luau_dense_map_t next;
            rbx_luau_dense_map_alloc(&next, &map->empty_key, new_cap);

            uint32_t mask = next.capacity - 1u;
            for (uint32_t j = 0; j < map->capacity; j++) {
                uint32_t key = map->data[j].key;
                if (key == map->empty_key) {
                    continue;
                }
                uint32_t idx = ((key ^ (key >> 5)) >> 4) & mask;
                uint32_t step = 0u;
                rbx_luau_map_bucket_t *dst = NULL;
                for (;;) {
                    rbx_luau_map_bucket_t *cand = &next.data[idx];
                    if (cand->key == next.empty_key) {
                        cand->key = key;
                        dst = cand;
                        break;
                    }
                    if (cand->key == key) {
                        dst = cand;
                        break;
                    }
                    idx = (idx + 1u + step) & mask;
                    step++;
                    if (step > mask) {
                        break;
                    }
                }
                if (dst != NULL) {
                    dst->key = map->data[j].key;
                    dst->val = map->data[j].val;
                    dst->extra = map->data[j].extra;
                }
            }

            rbx_luau_map_bucket_t *old_data = map->data;
            map->data = next.data;
            map->capacity = next.capacity;
            if (old_data != NULL) {
                rbx_msvc_delete_ptr(old_data);
            }
        }
        rbx_luau_map_bucket_t *slot = rbx_luau_dense_map_emplace(map, arg_ptr);
        slot->val = node;
    }
    return 1u;
}
