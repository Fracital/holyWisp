/*
 * Reconstructed C11 source for RobloxStudioBeta.exe Studio Edit Verbs.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000, IDA session 7f38b576):
 *   rbx_copy_verb_do_it                     : 0x00c9bb30 .. 0x00c9c590 (2656 B)
 *   rbx_cut_verb_do_it                      : 0x00c9c5a0 .. 0x00c9c733 ( 403 B)
 *   rbx_insert_object_verb_do_it            : 0x00c9a250 .. 0x00c9a902 (1714 B)
 *   rbx_color_verb_do_it                    : 0x00c9df00 .. 0x00c9e33a (1082 B)
 *   rbx_group_selection_under_model_verb_do_it: 0x00c750d0 .. 0x00c7557e (1198 B)
 *   rbx_ungroup_selection_verb_do_it        : 0x00c75580 .. 0x00c75f7c (2556 B)
 *   rbx_toggle_collision_check_verb_do_it   : 0x00c7bd70 .. 0x00c7be4b ( 219 B)
 *   rbx_toggle_joint_creation_verb_do_it    : 0x00c7be50 .. 0x00c7bf08 ( 184 B)
 *   rbx_dragger_mode_changed_verb_do_it     : 0x00c7bb70 .. 0x00c7bc92 ( 290 B)
 *   rbx_start_team_test_verb_do_it          : 0x00c7a0f0 .. 0x00c7a3c0 ( 720 B)
 */
#include "verbs_types.h"

/* ---- Verified Qt5Core / Qt5Gui IAT imports ---- */
extern RBX_THISCALL void qt_qsettings_ctor(rbx_qsettings_t *self,
                                           rbx_qobject_t *parent);      /* IAT 0x0350ebac */
extern RBX_THISCALL void qt_qsettings_dtor(rbx_qsettings_t *self);      /* IAT 0x0350eba8 */
extern RBX_THISCALL void qt_qsettings_set_value(rbx_qsettings_t *self,
                                                const rbx_qstring_t *key,
                                                const rbx_qvariant_t *val); /* IAT 0x0350eba4 */
extern RBX_THISCALL void qt_qvariant_ctor_bool(rbx_qvariant_t *self,
                                               uint8_t val);            /* IAT 0x0350ebe8 */
extern RBX_THISCALL void qt_qvariant_ctor_int(rbx_qvariant_t *self,
                                              int32_t val);             /* IAT 0x0350e960 */
extern RBX_THISCALL int32_t qt_qvariant_to_int(const rbx_qvariant_t *self,
                                               uint8_t *ok);            /* IAT 0x0350e948 */
extern RBX_THISCALL void qt_qvariant_to_string(const rbx_qvariant_t *self,
                                               rbx_qstring_t *out);     /* IAT 0x0350e940 */
extern RBX_THISCALL void qt_qvariant_dtor(rbx_qvariant_t *self);        /* IAT 0x0350ebec */
extern RBX_CDECL void *qt_qstring_from_ascii_helper(const char *str,
                                                    int32_t size);      /* IAT 0x0350ec18 */
extern RBX_THISCALL void qt_qstring_dtor(rbx_qstring_t *self);          /* IAT 0x0350ec3c */
extern RBX_THISCALL uint8_t qt_qstring_eq(const rbx_qstring_t *a,
                                          const rbx_qstring_t *b);      /* IAT 0x0350ec28 */
extern RBX_THISCALL void qt_qstring_to_std_string(const rbx_qstring_t *self,
                                                  rbx_verb_msvc_string_t *out); /* IAT 0x0350ec1c */
extern RBX_CDECL rbx_qclipboard_t *qt_qguiapp_clipboard(void);          /* IAT 0x0350f548 */
extern RBX_THISCALL void qt_qclipboard_clear(rbx_qclipboard_t *self,
                                             int32_t mode);             /* IAT 0x0350f720 */
extern RBX_THISCALL void qt_qclipboard_set_mime_data(rbx_qclipboard_t *self,
                                                     rbx_qmimedata_t *data,
                                                     int32_t mode);     /* IAT 0x0350f71c */
extern RBX_THISCALL void qt_qmimedata_ctor(rbx_qmimedata_t *self);      /* IAT 0x0350df30 */
extern RBX_THISCALL void qt_qmimedata_set_data(rbx_qmimedata_t *self,
                                               const rbx_qstring_t *mime,
                                               const rbx_qbytearray_t *bytes); /* IAT 0x0350df08 */
extern RBX_THISCALL void qt_qbytearray_ctor(rbx_qbytearray_t *self,
                                            const char *data,
                                            int32_t size);              /* IAT 0x0350ec50 */
extern RBX_THISCALL void qt_qbytearray_dtor(rbx_qbytearray_t *self);    /* IAT 0x0350ec4c */

/* ---- Verified engine helper VAs (RobloxStudioBeta.exe .text) ---- */
extern RBX_THISCALL rbx_verb_selection_t *rbx_get_selection_service(
    void *holder);                                                      /* 0x00879ac0 */
extern RBX_CDECL uint8_t rbx_selection_has_locked_items(
    rbx_verb_shared_ptr_t *begin, rbx_verb_shared_ptr_t *end);          /* 0x00c9b6f0 */
extern RBX_CDECL void rbx_emit_studio_message_box(const void *msg_desc,
                                                  uint32_t flags);      /* 0x012d5980 */
extern RBX_THISCALL void *rbx_get_dragger_controller(void *dm_holder);  /* 0x00a3b510 */
extern RBX_THISCALL void *rbx_get_selection_box_mgr(void *dm_holder);   /* 0x00c0e0b0 */
extern RBX_THISCALL void rbx_dragger_remove_item(void *ctrl,
                                                 rbx_verb_shared_ptr_t item); /* 0x01c28470 */
extern RBX_THISCALL void rbx_selbox_remove_item(void *mgr,
                                                rbx_verb_shared_ptr_t item);  /* 0x01c4a9d0 */
extern RBX_THISCALL void rbx_dragger_add_item(void *ctrl,
                                              rbx_verb_shared_ptr_t item);    /* 0x01c28920 */
extern RBX_THISCALL void rbx_selbox_add_item(void *mgr,
                                             rbx_verb_shared_ptr_t item);     /* 0x01c4abd0 */
extern RBX_CDECL void *rbx_studio_new(uint32_t size);                   /* 0x02d35500 */
extern RBX_CDECL void rbx_studio_delete(void *ptr, uint32_t size);      /* 0x02d355b0 */
extern RBX_CDECL void rbx_serialize_instances_to_stream(
    void *ostream_buf, void *inst_vec, void *ctx, uint32_t flags,
    void *out_extra, uint32_t zero_arg, void *serializer_ctx);          /* 0x0158eb30 */
extern RBX_THISCALL void rbx_collect_copyable_instances(
    void *out_vec, rbx_verb_shared_vec_t *src_vec);                     /* 0x00c8e300 */
extern RBX_CDECL void rbx_create_serializer_ctx(void *out_ctx,
                                                void *dm_holder);       /* 0x01b63d00 */
extern RBX_THISCALL void rbx_destroy_serializer_ctx(void *ctx);         /* 0x0078bae0 */
extern RBX_CDECL void rbx_init_xml_writer_state(void *dst, void *flag,
                                                void *writer);          /* 0x01667e30 */
extern RBX_THISCALL void rbx_xml_writer_ctor(void *writer);             /* 0x016658b0 */
extern RBX_THISCALL void rbx_xml_writer_release(void *self, void *old); /* 0x00c9b4d0 */
extern RBX_CDECL rbx_verb_class_desc_t *rbx_get_pv_instance_class_desc(void); /* 0x01aff180 */
extern RBX_CDECL rbx_verb_class_desc_t *rbx_get_model_class_desc(void);       /* 0x01ae7960 */
extern RBX_CDECL rbx_verb_class_desc_t *rbx_get_folder_class_desc(void);      /* 0x01b22f80 */
extern RBX_THISCALL void rbx_get_weak_self(void *weak_slot,
                                           rbx_verb_shared_ptr_t *out); /* 0x007c8390 */
extern RBX_CDECL void rbx_compute_selection_bbox(float *out_min_max,
                                                 void *pv_vec);         /* 0x01b63650 */
extern RBX_CDECL uint8_t rbx_vec3_is_zero(const float *v);              /* 0x02bdab00 */
extern RBX_THISCALL const float *rbx_pv_get_cframe(void *pv_inst);      /* 0x01b08f80 */
extern RBX_THISCALL void rbx_model_set_primary_pivot(void *model,
                                                     const float *pos,
                                                     uint8_t flag);     /* 0x01b67860 */
extern RBX_THISCALL void rbx_string_assign_cstr(rbx_verb_msvc_string_t *s,
                                                const char *src,
                                                uint32_t len);          /* 0x0078ffe0 */
extern RBX_THISCALL void rbx_string_assign_copy(rbx_verb_msvc_string_t *dst,
                                                const rbx_verb_msvc_string_t *src); /* 0x0078cf30 */
extern RBX_THISCALL char *rbx_string_alloc_buf(rbx_verb_msvc_string_t *s,
                                               uint32_t cap);           /* 0x0078fd50 */
extern RBX_THISCALL void rbx_string_dtor(rbx_verb_msvc_string_t *s);    /* 0x0078be70 */
extern RBX_CDECL void *rbx_intern_atom(const rbx_verb_msvc_string_t *s);/* 0x02b51990 */
extern RBX_CDECL uint32_t rbx_hash_cstr(const char *s);                 /* 0x02b51e90 */
extern RBX_CDECL void *rbx_intern_class_name(const rbx_verb_msvc_string_t *s); /* 0x02b51e10 */
extern RBX_THISCALL void *rbx_action_map_lookup(void *map, void *out_it,
                                                void *key);             /* 0x00980010 */
extern RBX_THISCALL void *rbx_action_map_fallback(void *map, void *atom);/* 0x0098ab10 */
extern RBX_THISCALL void rbx_cut_verb_post(rbx_verb_base_t *self,
                                           void *data);                 /* 0x01c58200 */
extern RBX_THISCALL void rbx_color_verb_legacy(rbx_verb_base_t *self,
                                               uint8_t *arg);           /* 0x01c58150 */
extern RBX_THISCALL void rbx_color_verb_post(rbx_verb_base_t *self);    /* 0x00c9dba0 */
extern RBX_CDECL rbx_qvariant_t *rbx_settings_map_get(
    void *map, rbx_qvariant_t *out, const rbx_qstring_t *group,
    const rbx_qstring_t *key);                                          /* 0x00ead7f0 */
extern RBX_CDECL void *rbx_get_verb_settings_map(void);                 /* 0x00c4d5d0 */
extern RBX_CDECL void *rbx_get_active_dm_wrapper(void);                 /* 0x00c4f8e0 */
extern RBX_THISCALL void *rbx_get_workspace(void *dm);                  /* 0x00c4bf00 */
extern RBX_CDECL void rbx_get_camera_insert_cframe(void *out_cf,
                                                   void *ws);           /* 0x0092eee0 */
extern RBX_CDECL void rbx_insert_instance_into_dm(rbx_verb_shared_ptr_t inst); /* 0x02e2dac0 */
extern RBX_CDECL void *rbx_create_instance_by_name(void *name_atom);    /* 0x02a014f0 */
extern RBX_CDECL void rbx_create_part_instance(rbx_verb_shared_ptr_t *out); /* 0x007f32c0 */
extern RBX_THISCALL void rbx_part_set_shape(void *part, uint32_t shape);/* 0x01b1a280 */
extern RBX_THISCALL void rbx_part_set_shape_legacy(void *part, uint32_t shape); /* 0x01b1a2f0 */
extern RBX_THISCALL void rbx_part_set_surface(void *part, uint32_t s);  /* 0x020b8a40 */
extern RBX_THISCALL void rbx_part_set_size(void *part, const float *sz);/* 0x020b85e0 */
extern RBX_THISCALL void rbx_shared_ptr_dtor(rbx_verb_shared_ptr_t *p); /* 0x0078c290 */
extern RBX_CDECL void rbx_init_telemetry_event(void *ev, uint32_t tag); /* 0x02b3fed0 */
extern RBX_THISCALL void rbx_telemetry_add_int(void *ev);               /* 0x02b40160 */
extern RBX_THISCALL void rbx_telemetry_add_color(void *ev);             /* 0x02b405f0 */
extern RBX_THISCALL void rbx_telemetry_set_source(
    void *ev, const rbx_verb_msvc_string_t *src);                       /* 0x02b45170 */
extern RBX_THISCALL void rbx_telemetry_flush(void *ev);                 /* 0x0078c7d0 */
extern RBX_THISCALL void rbx_instance_set_parent(void *inst, void *p,
                                                 void *extra);          /* 0x0214e0b0 */
extern RBX_THISCALL void rbx_instance_remove_all_children(void *inst);  /* 0x0214b970 */
extern RBX_CDECL void rbx_history_waypoint(const char *label);          /* 0x01bb54b0 */
extern RBX_THISCALL void rbx_selection_group_model(void *sel);          /* 0x01b2c550 */
extern RBX_THISCALL void rbx_selection_begin_batch(void *ctx,
                                                   void *sel);          /* 0x01b2a470 */
extern RBX_THISCALL void rbx_selection_clear(void *sel);                /* 0x01b2af60 */
extern RBX_THISCALL void rbx_selection_add_raw(void *sel, void *inst);  /* 0x01b2ad10 */
extern RBX_THISCALL void rbx_selection_end_batch(void *ctx);            /* 0x01b2a890 */
extern RBX_THISCALL void rbx_event_props_ctor(void *props);             /* 0x007bbca0 */
extern RBX_THISCALL void *rbx_event_props_get_or_add(
    void *props, const rbx_verb_msvc_string_t *key);                    /* 0x007baf60 */
extern RBX_CDECL void **rbx_get_analytics_sink(void);                   /* 0x01992380 */
extern RBX_CDECL void *rbx_get_group_type_name(void);                   /* 0x01c20410 */
extern RBX_THISCALL void rbx_ungroup_record_children(void *holder,
                                                     void *vec);        /* 0x00c74d00 */
extern RBX_CDECL void *rbx_get_studio_ui_manager(void);                 /* 0x00c08050 */
extern RBX_THISCALL void rbx_studio_ui_sync_dragger_bar(void *ui_mgr);  /* 0x00c0cba0 */
extern RBX_THISCALL void rbx_dragger_apply_mode(rbx_verb_base_t *self,
                                                int32_t mode);          /* 0x00c7c1b0 */
extern RBX_CDECL void rbx_studio_set_status_code(uint32_t a, uint32_t b); /* 0x00f3d610 */
extern RBX_CDECL uint8_t rbx_is_team_create_session(void);              /* 0x015b32d0 */
extern RBX_CDECL void rbx_show_team_test_warning(void);                 /* 0x00c7aac0 */
extern RBX_CDECL void rbx_log_team_test_start(void);                    /* 0x009257f0 */
extern RBX_THISCALL rbx_verb_shared_ptr_t *rbx_dm_get_place_info(
    void *dm, rbx_verb_shared_ptr_t *out);                              /* 0x0089db60 */
extern RBX_THISCALL uint8_t rbx_place_can_start_team_test(void *info);  /* 0x00c19350 */
extern RBX_THISCALL void rbx_start_team_test_fallback(
    void *info, void *doc, void *dm);                                   /* 0x00c78e40 */
extern RBX_THISCALL void *rbx_get_future_state(void *obj, void *out);   /* 0x00db18d0 */
extern RBX_THISCALL void rbx_future_launch_team_test(void *ebx,
                                                     uint32_t mode);    /* 0x00c1cda0 */
extern RBX_CDECL void rbx_team_test_timer_now(void *out);               /* 0x029fe160 */

/* ---- Verified global state VAs (RobloxStudioBeta.exe .data/.bss) ---- */
extern uint8_t g_collision_check_enabled;       /* 0x05859b31 */
extern uint8_t g_joint_creation_enabled;        /* 0x05859b30 */
extern uint8_t g_use_physical_dragger;          /* 0x05bfc8f1 */
extern uint8_t g_studio_actions_as_tools;       /* 0x05b3d5d0 */
extern uint8_t g_insert_new_part_mode;          /* 0x0583a4a4 */
extern uint8_t g_ungroup_record_flag;           /* 0x0589cd84 */
extern int32_t g_current_brick_color;           /* 0x05862dd0 */
extern int32_t g_active_fill_color;             /* 0x05862e58 */
extern void *g_active_fill_tool_ctrl;           /* 0x05862e5c */
extern void *g_verb_settings_map;               /* 0x05b3ce6c */
extern const void *const g_msg_locked_copy;     /* 0x03f43914 */
extern const void *const g_msg_locked_cut;      /* 0x03f438f8 */
extern const void *const g_msg_team_test_busy;  /* 0x03f4176c */

/* Shared helper matching MSVC _Ref_count_base::_Decref on x86-32. */
static void rbx_verb_refcount_decref(rbx_verb_refcount_ctrl_t *ctrl) {
    if (ctrl == NULL) {
        return;
    }
    if (__atomic_sub_fetch(&ctrl->uses, 1, __ATOMIC_ACQ_REL) == 0) {
        typedef RBX_THISCALL void (*destroy_fn_t)(rbx_verb_refcount_ctrl_t *);
        destroy_fn_t destroy = (destroy_fn_t)ctrl->vtable[0];
        destroy(ctrl);
        if (__atomic_sub_fetch(&ctrl->weaks, 1, __ATOMIC_ACQ_REL) == 0) {
            typedef RBX_THISCALL void (*delete_fn_t)(rbx_verb_refcount_ctrl_t *);
            delete_fn_t del = (delete_fn_t)ctrl->vtable[1];
            del(ctrl);
        }
    }
}

static uint8_t rbx_verb_is_a(const rbx_verb_instance_t *inst,
                             const rbx_verb_class_desc_t *base) {
    if (inst == NULL || inst->class_desc == NULL || base == NULL) {
        return 0u;
    }
    uint32_t id = (uint32_t)inst->class_desc->class_id;
    uint32_t base_id = (uint32_t)base->class_id;
    uint32_t range = (uint32_t)base->class_id_range;
    return (uint32_t)(id - base_id) <= range ? 1u : 0u;
}

static void *rbx_verb_lookup_action(void *action_map, const char *name,
                                    uint32_t name_len) {
    rbx_verb_msvc_string_t key;
    rbx_string_assign_cstr(&key, name, name_len);
    void *atom = rbx_intern_atom(&key);
    void *found = NULL;
    if (atom != NULL && *((uint32_t *)((uint8_t *)atom + 16)) != 0u) {
        void *it = NULL;
        rbx_action_map_lookup((uint8_t *)action_map + 4, &it, &atom);
        void *end_node = *((void **)((uint8_t *)action_map + 8));
        if (it != end_node) {
            found = *((void **)((uint8_t *)it + 12));
        } else {
            uint32_t h = rbx_hash_cstr(name);
            void *it2 = NULL;
            rbx_action_map_lookup((uint8_t *)action_map + 0x24, &it2, &h);
            void *end2 = *((void **)((uint8_t *)action_map + 0x28));
            if (it2 != end2) {
                found = *((void **)((uint8_t *)it2 + 12));
            } else if (*((uint32_t *)((uint8_t *)action_map + 0x44)) != 0u) {
                found = rbx_action_map_fallback(action_map, atom);
            }
        }
    }
    rbx_string_dtor(&key);
    return found;
}

/*
 * CopyVerb::doIt
 * Original VA: 0x00c9bb30 .. 0x00c9c590 (2656 bytes)
 */
RBX_THISCALL void rbx_copy_verb_do_it(rbx_verb_base_t *self, void *data) {
    (void)data;
    if (self->selection_holder == NULL) {
        return;
    }
    rbx_verb_selection_t *sel =
        rbx_get_selection_service((uint8_t *)self->selection_holder + 0x0c);
    if (sel == NULL) {
        return;
    }
    if (rbx_selection_has_locked_items(sel->items->first, sel->items->last)) {
        rbx_emit_studio_message_box(g_msg_locked_copy, 0x11u);
        return;
    }

    rbx_qclipboard_t *clip = qt_qguiapp_clipboard();
    qt_qclipboard_clear(clip, 0);

    void *dragger = NULL;
    void *selbox = NULL;
    if (self->data_model_holder != NULL) {
        dragger = rbx_get_dragger_controller(
            (uint8_t *)self->data_model_holder + 0x0c);
        selbox = rbx_get_selection_box_mgr(
            (uint8_t *)self->data_model_holder + 0x0c);
    }

    for (rbx_verb_shared_ptr_t *it = sel->items->first;
         it != sel->items->last; ++it) {
        if (dragger != NULL) {
            rbx_dragger_remove_item(dragger, *it);
        }
        if (selbox != NULL) {
            rbx_selbox_remove_item(selbox, *it);
        }
    }

    uint8_t stream_buf[256];
    uint8_t ser_ctx[64];
    rbx_verb_shared_vec_t copy_vec = { NULL, NULL, NULL };
    rbx_collect_copyable_instances(&copy_vec, sel->items);
    rbx_create_serializer_ctx(ser_ctx, self->data_model_holder);

    void *writer = rbx_studio_new(0x28u);
    if (writer != NULL) {
        rbx_xml_writer_ctor(writer);
    }
    void **writer_slot =
        (void **)((uint8_t *)self->selection_holder + 0x9c);
    void *prev_writer = *writer_slot;
    *writer_slot = writer;
    if (prev_writer != NULL) {
        rbx_xml_writer_release(writer_slot, prev_writer);
    }
    rbx_init_xml_writer_state(ser_ctx, NULL, *writer_slot);
    rbx_serialize_instances_to_stream(
        stream_buf, &copy_vec, ser_ctx, 0x48u, NULL, 0u, *writer_slot);

    rbx_qmimedata_t *mime = (rbx_qmimedata_t *)rbx_studio_new(8u);
    if (mime != NULL) {
        qt_qmimedata_ctor(mime);
    }
    uint8_t byte_arr[16];
    uint8_t mime_str[16];
    qt_qbytearray_ctor((rbx_qbytearray_t *)byte_arr, "", 0);
    void *mime_data = qt_qstring_from_ascii_helper(
        "application/x-roblox-studio", 27);
    *((void **)mime_str) = mime_data;
    qt_qmimedata_set_data(mime, (const rbx_qstring_t *)mime_str,
                          (const rbx_qbytearray_t *)byte_arr);
    qt_qstring_dtor((rbx_qstring_t *)mime_str);
    qt_qbytearray_dtor((rbx_qbytearray_t *)byte_arr);

    /* Center PVInstance pivot around selection bounding box midpoint. */
    rbx_verb_class_desc_t *pv_desc = rbx_get_pv_instance_class_desc();
    rbx_verb_shared_ptr_t first_pv = { NULL, NULL };
    for (rbx_verb_shared_ptr_t *it = copy_vec.first;
         it != copy_vec.last; ++it) {
        rbx_verb_instance_t *inst = (rbx_verb_instance_t *)it->ptr;
        if (rbx_verb_is_a(inst, pv_desc) && first_pv.ptr == NULL) {
            rbx_get_weak_self(&inst->self_weak, &first_pv);
        }
    }
    if (first_pv.ptr != NULL && self->data_model_holder != NULL) {
        float bbox[6];
        rbx_compute_selection_bbox(bbox, &copy_vec);
        if (!rbx_vec3_is_zero(&bbox[0]) && !rbx_vec3_is_zero(&bbox[3])) {
            const float *cf = rbx_pv_get_cframe(first_pv.ptr);
            float mid[3] = {
                (bbox[0] + bbox[3]) * 0.5f,
                (bbox[1] + bbox[4]) * 0.5f,
                (bbox[2] + bbox[5]) * 0.5f,
            };
            float world_mid[3] = {
                cf[0] * mid[0] + cf[3] * mid[1] + cf[6] * mid[2] + cf[9],
                cf[1] * mid[0] + cf[4] * mid[1] + cf[7] * mid[2] + cf[10],
                cf[2] * mid[0] + cf[5] * mid[1] + cf[8] * mid[2] + cf[11],
            };
            void *model = *((void **)((uint8_t *)self->data_model_holder + 0x1b8));
            rbx_model_set_primary_pivot(model, world_mid, 1u);
        }
        rbx_verb_refcount_decref((rbx_verb_refcount_ctrl_t *)first_pv.ctrl);
    }

    for (rbx_verb_shared_ptr_t *it = sel->items->first;
         it != sel->items->last; ++it) {
        if (dragger != NULL) {
            rbx_dragger_add_item(dragger, *it);
        }
        if (selbox != NULL) {
            rbx_selbox_add_item(selbox, *it);
        }
    }

    qt_qclipboard_set_mime_data(clip, mime, 0);
    rbx_destroy_serializer_ctx(ser_ctx);
}

/*
 * CutVerb::doIt
 * Original VA: 0x00c9c5a0 .. 0x00c9c733 (403 bytes)
 */
RBX_THISCALL void rbx_cut_verb_do_it(rbx_verb_base_t *self, void *data) {
    if (self->selection_holder == NULL) {
        return;
    }
    rbx_verb_selection_t *sel =
        rbx_get_selection_service((uint8_t *)self->selection_holder + 0x0c);
    if (sel == NULL) {
        return;
    }
    if (rbx_selection_has_locked_items(sel->items->first, sel->items->last)) {
        rbx_emit_studio_message_box(g_msg_locked_cut, 0x10u);
        return;
    }
    void *copy_verb = rbx_verb_lookup_action(self->action_map, "Copy", 4u);
    if (copy_verb != NULL) {
        typedef RBX_THISCALL void (*do_it_fn_t)(void *, void *);
        void **vtbl = *((void ***)copy_verb);
        do_it_fn_t fn = (do_it_fn_t)vtbl[5]; /* +0x14 */
        fn(copy_verb, data);
        rbx_cut_verb_post(self, data);
    }
}

/*
 * InsertObjectVerb::doIt
 * Original VA: 0x00c9a250 .. 0x00c9a902 (1714 bytes)
 */
RBX_THISCALL void rbx_insert_object_verb_do_it(rbx_verb_base_t *self, void *data) {
    (void)data;
    uint8_t grp_str[16];
    uint8_t key_str[16];
    uint8_t val_str[16];
    uint8_t var_buf[16];

    *((void **)grp_str) = qt_qstring_from_ascii_helper("Insert", 6);
    *((void **)key_str) = qt_qstring_from_ascii_helper("ClassName", 9);
    rbx_qvariant_t *var = rbx_settings_map_get(
        &g_verb_settings_map, (rbx_qvariant_t *)var_buf,
        (const rbx_qstring_t *)grp_str, (const rbx_qstring_t *)key_str);
    qt_qvariant_to_string(var, (rbx_qstring_t *)val_str);
    qt_qvariant_dtor((rbx_qvariant_t *)var_buf);
    qt_qstring_dtor((rbx_qstring_t *)key_str);
    qt_qstring_dtor((rbx_qstring_t *)grp_str);

    rbx_verb_shared_ptr_t inst = { NULL, NULL };
    if (g_insert_new_part_mode != 0u) {
        static const char *const k_shapes[4] = {
            "Part", "WedgePart", "CornerWedgePart", "TrussPart"
        };
        static const uint32_t k_shape_ids[4] = { 2u, 0u, 3u, 4u };
        for (int i = 0; i < 4; i++) {
            uint8_t cmp_str[16];
            *((void **)cmp_str) = qt_qstring_from_ascii_helper(k_shapes[i], 0);
            uint8_t eq = qt_qstring_eq((const rbx_qstring_t *)val_str,
                                       (const rbx_qstring_t *)cmp_str);
            qt_qstring_dtor((rbx_qstring_t *)cmp_str);
            if (eq != 0u) {
                rbx_create_part_instance(&inst);
                if (i == 1) {
                    float sz[3] = { 4.0f, 4.0f, 4.0f };
                    rbx_part_set_size(inst.ptr, sz);
                }
                rbx_part_set_shape_legacy(inst.ptr, k_shape_ids[i]);
                break;
            }
        }
    }

    if (inst.ptr == NULL) {
        rbx_verb_msvc_string_t class_name;
        qt_qstring_to_std_string((const rbx_qstring_t *)val_str, &class_name);
        void *atom = rbx_intern_class_name(&class_name);
        void *factory = rbx_create_instance_by_name(atom);
        if (factory != NULL) {
            typedef RBX_THISCALL rbx_verb_shared_ptr_t *(*create_fn_t)(
                void *, rbx_verb_shared_ptr_t *, uint32_t);
            void **vtbl = *((void ***)factory);
            create_fn_t fn = (create_fn_t)vtbl[0];
            fn(factory, &inst, 3u);
        }
        rbx_string_dtor(&class_name);
    }

    if (inst.ptr == NULL && g_insert_new_part_mode == 0u) {
        uint8_t cmp_str[16];
        *((void **)cmp_str) = qt_qstring_from_ascii_helper("Part", 4);
        if (qt_qstring_eq((const rbx_qstring_t *)val_str,
                          (const rbx_qstring_t *)cmp_str)) {
            rbx_create_part_instance(&inst);
            rbx_verb_instance_t *p = (rbx_verb_instance_t *)inst.ptr;
            rbx_part_set_shape(p, 2u);
            rbx_part_set_surface(p->part_props, 1u);
            rbx_part_set_surface(p->part_props, 4u);
        }
        qt_qstring_dtor((rbx_qstring_t *)cmp_str);
    }

    if (inst.ptr != NULL) {
        void *dm = rbx_get_active_dm_wrapper();
        void *ws = rbx_get_workspace(*((void **)((uint8_t *)dm + 0x50)));
        uint8_t cf_buf[48];
        rbx_get_camera_insert_cframe(cf_buf, ws);
        if (self->data_model_holder != NULL) {
            rbx_verb_shared_ptr_t weak_parent = { NULL, NULL };
            rbx_get_weak_self((uint8_t *)self->data_model_holder + 0x10,
                              &weak_parent);
            rbx_verb_refcount_decref(
                (rbx_verb_refcount_ctrl_t *)weak_parent.ctrl);
        }
        rbx_insert_instance_into_dm(inst);
        rbx_verb_refcount_decref((rbx_verb_refcount_ctrl_t *)inst.ctrl);
    }
    qt_qstring_dtor((rbx_qstring_t *)val_str);
}

/*
 * ColorVerb::doIt
 * Original VA: 0x00c9df00 .. 0x00c9e33a (1082 bytes)
 */
RBX_THISCALL void rbx_color_verb_do_it(rbx_verb_base_t *self, uint8_t *arg) {
    uint8_t grp_str[16];
    uint8_t key_str[16];
    uint8_t var_buf[16];

    *((void **)grp_str) = qt_qstring_from_ascii_helper("Color", 5);
    *((void **)key_str) = qt_qstring_from_ascii_helper("BrickColor", 10);
    rbx_qvariant_t *var = rbx_settings_map_get(
        &g_verb_settings_map, (rbx_qvariant_t *)var_buf,
        (const rbx_qstring_t *)grp_str, (const rbx_qstring_t *)key_str);
    int32_t color_id = qt_qvariant_to_int(var, NULL);
    qt_qvariant_dtor((rbx_qvariant_t *)var_buf);
    qt_qstring_dtor((rbx_qstring_t *)key_str);
    qt_qstring_dtor((rbx_qstring_t *)grp_str);

    g_current_brick_color = color_id;
    if (g_studio_actions_as_tools == 0u) {
        rbx_color_verb_legacy(self, arg);
    } else {
        if (g_active_fill_color != color_id) {
            g_active_fill_color = color_id;
        }
        void *tool_map =
            *((void **)((uint8_t *)self->data_model_holder + 456));
        void *fill_tool = rbx_verb_lookup_action(tool_map, "StudioFillTool", 14u);
        if (fill_tool != NULL) {
            typedef RBX_THISCALL void (*tool_fn_t)(void *, uint8_t *);
            void **vtbl = *((void ***)fill_tool);
            tool_fn_t fn = (tool_fn_t)vtbl[5]; /* +0x14 */
            fn(fill_tool, arg);
        }
    }

    uint8_t ev[64];
    rbx_init_telemetry_event(ev, 0u);
    rbx_telemetry_add_int(ev);
    rbx_telemetry_add_color(ev);
    rbx_verb_msvc_string_t src;
    rbx_string_assign_cstr(&src, "StudioActionsAsTools", 20u);
    rbx_telemetry_set_source(ev, &src);
    rbx_string_dtor(&src);
    rbx_color_verb_post(self);
    rbx_telemetry_flush(ev);
}

/*
 * GroupSelectionUnderModelVerb::doIt
 * Original VA: 0x00c750d0 .. 0x00c7557e (1198 bytes)
 */
RBX_THISCALL void rbx_group_selection_under_model_verb_do_it(
    rbx_verb_base_t *self, void *completion_cb) {
    rbx_verb_selection_t *sel = NULL;
    if (self->selection_holder != NULL) {
        sel = rbx_get_selection_service(
            (uint8_t *)self->selection_holder + 0x0c);
    }
    typedef RBX_THISCALL void (*get_target_fn_t)(
        rbx_verb_base_t *, rbx_verb_shared_ptr_t *);
    rbx_verb_shared_ptr_t target = { NULL, NULL };
    get_target_fn_t get_target = (get_target_fn_t)self->vtable[6]; /* +0x18 */
    get_target(self, &target);

    if (target.ptr != NULL &&
        *((void **)((uint8_t *)target.ptr + 0x38)) == NULL) {
        rbx_instance_set_parent(target.ptr, self->target_ctx, NULL);
    }

    rbx_history_waypoint("GroupSelection");
    rbx_selection_group_model(sel);

    if (completion_cb != NULL) {
        typedef RBX_THISCALL void (*cb_fn_t)(void *, uint32_t);
        void **cb_vtbl = *((void ***)completion_cb);
        cb_fn_t cb = (cb_fn_t)cb_vtbl[0];
        cb(completion_cb, 1u);
    }

    uint8_t props[64];
    rbx_event_props_ctor(props);
    rbx_verb_msvc_string_t k_num;
    rbx_string_assign_cstr(&k_num, "NumInstancesInGroup", 19u);
    void *slot = rbx_event_props_get_or_add(props, &k_num);
    rbx_verb_msvc_string_t v_num;
    rbx_string_assign_cstr(&v_num, "0", 1u);
    rbx_string_assign_copy((rbx_verb_msvc_string_t *)((uint8_t *)slot + 32),
                           &v_num);
    rbx_string_dtor(&v_num);
    rbx_string_dtor(&k_num);

    void *group_type = *((void **)((uint8_t *)rbx_get_group_type_name() + 4));
    rbx_verb_msvc_string_t k_type;
    rbx_string_assign_cstr(&k_type, "GroupType", 9u);
    rbx_event_props_get_or_add(props, &k_type);
    (void)group_type;
    rbx_string_dtor(&k_type);

    void **sink = rbx_get_analytics_sink();
    if (sink != NULL && *sink != NULL) {
        typedef RBX_THISCALL void (*report_fn_t)(
            void *, const rbx_verb_msvc_string_t *,
            const rbx_verb_msvc_string_t *, const rbx_verb_msvc_string_t *);
        void **vtbl = *((void ***)*sink);
        report_fn_t report = (report_fn_t)vtbl[3]; /* +0x0c */
        rbx_verb_msvc_string_t ev_name, ctx_name, src_name;
        rbx_string_assign_cstr(&ev_name, "GroupSelection", 14u);
        rbx_string_assign_cstr(&ctx_name, "GroupingAction", 14u);
        rbx_string_assign_cstr(&src_name, "studio", 6u);
        report(*sink, &ev_name, &ctx_name, &src_name);
        rbx_string_dtor(&src_name);
        rbx_string_dtor(&ctx_name);
        rbx_string_dtor(&ev_name);
    }

    rbx_destroy_serializer_ctx(props);
    rbx_verb_refcount_decref((rbx_verb_refcount_ctrl_t *)target.ctrl);
}

/*
 * UngroupSelectionVerb::doIt
 * Original VA: 0x00c75580 .. 0x00c75f7c (2556 bytes)
 */
RBX_THISCALL void rbx_ungroup_selection_verb_do_it(
    rbx_verb_base_t *self, void *completion_cb) {
    rbx_verb_selection_t *sel = NULL;
    if (self->selection_holder != NULL) {
        sel = rbx_get_selection_service(
            (uint8_t *)self->selection_holder + 0x0c);
    }
    if (sel != NULL) {
        rbx_verb_class_desc_t *model_desc = rbx_get_model_class_desc();
        rbx_verb_class_desc_t *folder_desc = rbx_get_folder_class_desc();
        uint8_t ungrouped = 0u;
        void *reparented[64];
        uint32_t reparented_count = 0u;

        for (rbx_verb_shared_ptr_t *it = sel->items->first;
             it != sel->items->last; ++it) {
            rbx_verb_instance_t *inst = (rbx_verb_instance_t *)it->ptr;
            if (!rbx_verb_is_a(inst, model_desc) &&
                !rbx_verb_is_a(inst, folder_desc)) {
                continue;
            }
            if (inst->children == NULL ||
                inst->children->first == inst->children->last) {
                continue;
            }
            for (rbx_verb_shared_ptr_t *ch = inst->children->first;
                 ch != inst->children->last; ++ch) {
                if (reparented_count < 64u) {
                    reparented[reparented_count++] = ch->ptr;
                }
            }
            rbx_instance_remove_all_children(inst);
            rbx_instance_set_parent(inst, NULL, NULL);
            ungrouped = 1u;
        }

        if (ungrouped != 0u) {
            const char *verb_label =
                (self->name->cap >= 16u) ? self->name->data.ptr
                                         : self->name->data.buf;
            rbx_history_waypoint(verb_label);
            if (g_ungroup_record_flag != 0u) {
                rbx_ungroup_record_children(
                    (uint8_t *)self + 0x28, reparented);
            }
            rbx_selection_begin_batch(self, sel);
            rbx_selection_clear(sel);
            for (uint32_t i = 0; i < reparented_count; i++) {
                rbx_selection_add_raw(sel, reparented[i]);
            }
            rbx_selection_end_batch(self);

            uint8_t props[64];
            rbx_event_props_ctor(props);
            void **sink = rbx_get_analytics_sink();
            if (sink != NULL && *sink != NULL) {
                typedef RBX_THISCALL void (*report_fn_t)(
                    void *, const rbx_verb_msvc_string_t *,
                    const rbx_verb_msvc_string_t *,
                    const rbx_verb_msvc_string_t *);
                void **vtbl = *((void ***)*sink);
                report_fn_t report = (report_fn_t)vtbl[3]; /* +0x0c */
                rbx_verb_msvc_string_t ev_name, ctx_name, src_name;
                rbx_string_assign_cstr(&ev_name, "UngroupSelection", 16u);
                rbx_string_assign_cstr(&ctx_name, "GroupingAction", 14u);
                rbx_string_assign_cstr(&src_name, "studio", 6u);
                report(*sink, &ev_name, &ctx_name, &src_name);
                rbx_string_dtor(&src_name);
                rbx_string_dtor(&ctx_name);
                rbx_string_dtor(&ev_name);
            }
            rbx_destroy_serializer_ctx(props);
        }
    }

    if (completion_cb != NULL) {
        typedef RBX_THISCALL void (*cb_fn_t)(void *, uint32_t);
        void **cb_vtbl = *((void ***)completion_cb);
        cb_fn_t cb = (cb_fn_t)cb_vtbl[0];
        cb(completion_cb, 1u);
    }
}

/*
 * ToggleCollisionCheckVerb::doIt
 * Original VA: 0x00c7bd70 .. 0x00c7be4b (219 bytes)
 */
RBX_THISCALL void rbx_toggle_collision_check_verb_do_it(
    rbx_verb_base_t *self, void *data) {
    (void)self;
    (void)data;
    g_collision_check_enabled = (g_collision_check_enabled == 0u) ? 1u : 0u;

    uint8_t settings[8];
    uint8_t variant[16];
    uint8_t key_str[16];
    qt_qsettings_ctor((rbx_qsettings_t *)settings, NULL);
    void *ui_mgr = rbx_get_studio_ui_manager();
    rbx_studio_ui_sync_dragger_bar(ui_mgr);

    qt_qvariant_ctor_bool((rbx_qvariant_t *)variant,
                          g_collision_check_enabled);
    if (g_use_physical_dragger == 0u) {
        *((void **)key_str) = qt_qstring_from_ascii_helper(
            "CollisionToggleMode_Geometric", 29);
    } else {
        *((void **)key_str) = qt_qstring_from_ascii_helper(
            "CollisionToggleMode_Physical", 28);
    }
    qt_qsettings_set_value((rbx_qsettings_t *)settings,
                           (const rbx_qstring_t *)key_str,
                           (const rbx_qvariant_t *)variant);
    qt_qstring_dtor((rbx_qstring_t *)key_str);
    qt_qvariant_dtor((rbx_qvariant_t *)variant);
    qt_qsettings_dtor((rbx_qsettings_t *)settings);
}

/*
 * ToggleJointCreationVerb::doIt
 * Original VA: 0x00c7be50 .. 0x00c7bf08 (184 bytes)
 */
RBX_THISCALL void rbx_toggle_joint_creation_verb_do_it(
    rbx_verb_base_t *self, void *data) {
    (void)self;
    (void)data;
    g_joint_creation_enabled = (g_joint_creation_enabled == 0u) ? 1u : 0u;

    uint8_t settings[8];
    qt_qsettings_ctor((rbx_qsettings_t *)settings, NULL);
    void *ui_mgr = rbx_get_studio_ui_manager();
    rbx_studio_ui_sync_dragger_bar(ui_mgr);

    if (g_use_physical_dragger == 0u) {
        uint8_t variant[16];
        uint8_t key_str[16];
        qt_qvariant_ctor_bool((rbx_qvariant_t *)variant,
                              g_joint_creation_enabled);
        *((void **)key_str) = qt_qstring_from_ascii_helper(
            "SurfaceJoinToggleMode_Geometric", 31);
        qt_qsettings_set_value((rbx_qsettings_t *)settings,
                               (const rbx_qstring_t *)key_str,
                               (const rbx_qvariant_t *)variant);
        qt_qstring_dtor((rbx_qstring_t *)key_str);
        qt_qvariant_dtor((rbx_qvariant_t *)variant);
    }
    qt_qsettings_dtor((rbx_qsettings_t *)settings);
}

/*
 * DraggerModeChangedVerb::doIt
 * Original VA: 0x00c7bb70 .. 0x00c7bc92 (290 bytes)
 */
RBX_THISCALL void rbx_dragger_mode_changed_verb_do_it(
    rbx_verb_base_t *self, int32_t mode) {
    void *settings_map = rbx_get_verb_settings_map();
    uint8_t grp_str[16];
    uint8_t key_str[16];
    uint8_t var_buf[16];

    *((void **)grp_str) = qt_qstring_from_ascii_helper("Dragger", 7);
    *((void **)key_str) = qt_qstring_from_ascii_helper("Mode", 4);
    rbx_qvariant_t *var = rbx_settings_map_get(
        settings_map, (rbx_qvariant_t *)var_buf,
        (const rbx_qstring_t *)grp_str, (const rbx_qstring_t *)key_str);
    int32_t next_mode = qt_qvariant_to_int(var, NULL);
    qt_qvariant_dtor((rbx_qvariant_t *)var_buf);
    qt_qstring_dtor((rbx_qstring_t *)key_str);
    qt_qstring_dtor((rbx_qstring_t *)grp_str);

    (void)mode;
    rbx_dragger_apply_mode(self, next_mode);
    void *ui_mgr = rbx_get_studio_ui_manager();
    rbx_studio_ui_sync_dragger_bar(ui_mgr);

    uint8_t qsettings[8];
    uint8_t qvar[16];
    uint8_t qkey[16];
    qt_qsettings_ctor((rbx_qsettings_t *)qsettings, NULL);
    qt_qvariant_ctor_int((rbx_qvariant_t *)qvar, next_mode);
    *((void **)qkey) = qt_qstring_from_ascii_helper("DraggerMode", 11);
    qt_qsettings_set_value((rbx_qsettings_t *)qsettings,
                           (const rbx_qstring_t *)qkey,
                           (const rbx_qvariant_t *)qvar);
    qt_qstring_dtor((rbx_qstring_t *)qkey);
    qt_qvariant_dtor((rbx_qvariant_t *)qvar);
    qt_qsettings_dtor((rbx_qsettings_t *)qsettings);
}

/*
 * StartTeamTestVerb::doIt
 * Original VA: 0x00c7a0f0 .. 0x00c7a3c0 (720 bytes)
 */
RBX_THISCALL void rbx_start_team_test_verb_do_it(
    rbx_verb_base_t *self, void *data) {
    (void)data;
    rbx_studio_set_status_code(4u, 0u);
    void *doc = self->doc_widget;
    if (doc == NULL) {
        return;
    }
    void *dm_wrap = rbx_get_active_dm_wrapper();
    void *dm = *((void **)((uint8_t *)dm_wrap + 0x50));
    if (dm == NULL) {
        return;
    }
    if (rbx_is_team_create_session() == 0u) {
        rbx_show_team_test_warning();
    }
    uintptr_t begin = *((uintptr_t *)((uint8_t *)dm + 0xb4));
    uintptr_t end = *((uintptr_t *)((uint8_t *)dm + 0xb8));
    if ((end - begin) / 12u != 0u) {
        rbx_emit_studio_message_box(g_msg_team_test_busy, 0x13u);
        return;
    }
    rbx_log_team_test_start();

    rbx_verb_shared_ptr_t info = { NULL, NULL };
    rbx_dm_get_place_info(dm, &info);
    uint8_t can_start = rbx_place_can_start_team_test(info.ptr);
    rbx_shared_ptr_dtor(&info);
    if (can_start == 0u) {
        rbx_start_team_test_fallback(self, doc, dm);
        return;
    }

    rbx_dm_get_place_info(dm, &info);
    void *state_out = NULL;
    typedef RBX_THISCALL void *(*get_iface_fn_t)(void *);
    void *iface = *((void **)((uint8_t *)dm + 0x18));
    get_iface_fn_t get_iface = (get_iface_fn_t)(*((void ***)iface))[0];
    void *future_holder = get_iface((uint8_t *)dm + 0x18);
    rbx_get_future_state(future_holder, &state_out);
    rbx_shared_ptr_dtor(&info);

    uint8_t timer[8];
    rbx_team_test_timer_now(timer);
    rbx_future_launch_team_test(info.ptr, 2u);
}
