/*
 * Reconstructed C11 source for RobloxStudioBeta.exe login gate and
 * RobloxMainWindow::onLoginSuccess.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_main_window_login_gate       : 0x00ebd930 .. 0x00ebda29 (249 bytes)
 *   rbx_main_window_on_login_success : 0x00ec53a0 .. 0x00ec582b (1163 bytes)
 */
#include "auth_types.h"

/* External symbols in RobloxStudioBeta.exe / Qt5Core / Qt5Widgets. */
extern uint8_t g_flag_use_new_auth_singleton; /* 0x05831eb4 */
extern uint8_t g_flag_new_auth_mode;          /* 0x05849bac */
extern uint8_t g_flag_assert_main_thread;     /* 0x0587c760 */
extern uint16_t g_flog_always_channel;        /* 0x05881900 */
extern rbx_shared_ptr_t g_auth_service_sp;    /* 0x05837b60 / 0x05837b64 */
extern uint32_t g_main_window_meta_object;    /* 0x04d66540 */
extern rbx_qstring_t g_linked_source_objname; /* 0x05b8a18c */
extern uint32_t g_qlistdata_shared_null;      /* 0x0350eaa0 */

extern void *rbx_operator_new(uint32_t size);                                /* 0x02d35500 */
extern void rbx_flog_printf(uint32_t channel, const char *fmt, ...);         /* 0x02d37b00 */
extern void rbx_assert_fail(const char *tag, const char *msg);               /* 0x02d365f0 */
extern void *rbx_get_new_auth_singleton(void);                               /* 0x007e01e0 */
extern void *rbx_get_legacy_auth_manager(void);                              /* 0x00c02bb0 */
extern uint8_t rbx_is_linked_source_enabled(void);                           /* 0x01932d60 */
extern void rbx_qlist_append_ptr(rbx_qstring_list_t *out, uint32_t *item);   /* 0x00eb6350 */
extern void rbx_main_window_add_cloud_actions(rbx_main_window_t *self,
                                              rbx_qstring_list_t *list);     /* 0x00ed65b0 */
extern void rbx_set_current_user_id(uint32_t id_lo, uint32_t id_hi);         /* 0x00ee82f0 */
extern void *rbx_sp_lock_auth_svc(rbx_shared_ptr_t *in, void **out);         /* 0x007bf800 */
extern void rbx_on_auth_svc_ready(void *svc);                                /* 0x02ed7590 */
extern void rbx_main_window_refresh_a(rbx_main_window_t *self);              /* 0x00ed5f30 */
extern void rbx_main_window_refresh_b(rbx_main_window_t *self);              /* 0x00ed6310 */
extern int32_t rbx_auth_state_get_mode_new(uint32_t state);                  /* 0x0079fb20 */
extern int32_t rbx_auth_state_get_mode_old(uint32_t state);                  /* 0x00909980 */
extern void rbx_main_window_show_logged_in(rbx_main_window_t *self);         /* 0x00ee5ba0 */
extern void rbx_main_window_post_login_task(rbx_main_window_t *self,
                                            uint32_t id_lo, uint32_t id_hi); /* 0x012d5d30 */
extern void rbx_main_window_handle_auth_fallback(rbx_main_window_t *self);   /* 0x00ec6190 */
extern void *rbx_get_startup_tracker(void);                                  /* 0x00f3f180 */
extern uint8_t rbx_startup_tracker_needs_init(void *field_28);               /* 0x00f3f800 */
extern void rbx_startup_tracker_finish(void *tracker);                       /* 0x00f3f4d0 */
extern uint8_t rbx_should_show_post_login_dialog(void);                      /* 0x02e6cc70 */
extern void rbx_post_login_dialog_ctor(void *dlg, rbx_main_window_t *self);  /* 0x02e6c600 */
extern void rbx_post_login_dialog_dtor(void *dlg);                           /* 0x02e6cc10 */
extern void rbx_qstringlist_detach(rbx_qstring_list_t *list, uint32_t alloc);/* 0x007c6b50 */
extern void rbx_main_window_open_pending_file(rbx_main_window_t *self,
                                              void **item);                  /* 0x00ebff30 */
extern void rbx_qstringlist_release(rbx_qstring_list_t *list);               /* 0x007a8950 */
extern void rbx_telemetry_event_ctor(void *evt, uint32_t a, uint32_t b);     /* 0x029fe8c0 */
extern void rbx_telemetry_event_dtor(void *evt);                             /* 0x029fea00 */

/* Qt5 imports (verified PE32 IAT VAs in RobloxStudioBeta.exe) */
extern rbx_qstring_t *qt_qstring_from_utf8(rbx_qstring_t *out, const char *s, int32_t len);    /* 0x0350e9d4 Qt5Core ?fromUtf8@QString@@SA?AV1@PBDH@Z */
extern rbx_qstring_t *qt_qmetaobject_tr(uint32_t meta, rbx_qstring_t *out,
                                        const char *src, const char *disambig, int32_t n);     /* 0x0350ec14 Qt5Core ?tr@QMetaObject@@QBE?AVQString@@PBD0H@Z */
extern void qt_qstring_dtor(rbx_qstring_t *s);                                                 /* 0x0350ec3c Qt5Core ??1QString@@QAE@XZ */
extern int32_t qt_qmessagebox_critical(void *parent, const rbx_qstring_t *title,
                                       const rbx_qstring_t *text, uint32_t buttons,
                                       uint32_t default_button);                               /* 0x0350fd04 Qt5Widgets ?critical@QMessageBox@@SA?AW4StandardButton@1@PAVQWidget@@ABVQString@@1V?$QFlags@W4StandardButton@QMessageBox@@@@W421@@Z */
extern void qt_qaction_ctor(void *action, void *parent);                                       /* 0x03510464 Qt5Widgets ??0QAction@@QAE@PAVQObject@@@Z */
extern void qt_qobject_set_object_name(void *obj, const rbx_qstring_t *name);                  /* 0x0350e8f0 Qt5Core ?setObjectName@QObject@@QAEXABVQString@@@Z */
extern void qt_qaction_set_text(void *action, const rbx_qstring_t *text);                      /* 0x035108d0 Qt5Widgets ?setText@QAction@@QAEXABVQString@@@Z */
extern void qt_qaction_set_tooltip(void *action, const rbx_qstring_t *tip);                    /* 0x0351076c Qt5Widgets ?setToolTip@QAction@@QAEXABVQString@@@Z */
extern void qt_qaction_set_enabled(void *action, uint8_t enabled);                             /* 0x035107d8 Qt5Widgets ?setEnabled@QAction@@QAEX_N@Z */
extern void qt_qaction_set_visible(void *action, uint8_t visible);                             /* 0x035105c8 Qt5Widgets ?setVisible@QAction@@QAEX_N@Z */
extern void qt_qlistdata_dispose(uint32_t data);                                               /* 0x0350eae0 Qt5Core ?dispose@QListData@@SAXPAUData@1@@Z */
extern int32_t qt_qstringlist_remove_duplicates(rbx_qstring_list_t *list);                     /* 0x0350e2d0 Qt5Core ?QStringList_removeDuplicates@QtPrivate@@YAHPAVQStringList@@@Z */
extern void **qt_qlistdata_begin(rbx_qstring_list_t *list);                                    /* 0x0350eadc Qt5Core ?begin@QListData@@QBEPAPAXXZ */
extern void **qt_qlistdata_end(rbx_qstring_list_t *list);                                      /* 0x0350ead8 Qt5Core ?end@QListData@@QBEPAPAXXZ */
extern void *qt_qcoreapp_instance(void);                                                       /* 0x0350eb54 Qt5Core ?instance@QCoreApplication@@SAPAV1@XZ */
extern void *qt_qobject_thread(void *obj);                                                     /* 0x0350e968 Qt5Core ?thread@QObject@@QBEPAVQThread@@XZ */
extern void *qt_qthread_current_thread(void);                                                  /* 0x0350e930 Qt5Core ?currentThread@QThread@@SAPAV1@XZ */
extern int32_t qt_qdialog_exec(void *dlg);                                                     /* 0x03510c28 Qt5Widgets ?exec@QDialog@@UAEHXZ */

typedef uint8_t (*rbx_bool_vmethod_t)(void *self);
typedef void *(*rbx_ptr_vmethod_t)(void *self);
typedef uint64_t (*rbx_u64_vmethod_t)(void *self);

/*
 * VA 0x00ebd930 .. 0x00ebda29 (249 bytes)
 * Login gate invoked before opening files. Returns 1 if authenticated,
 * otherwise logs to FLog::Always, shows a critical QMessageBox, and returns 0.
 */
uint8_t rbx_main_window_login_gate(rbx_main_window_t *self, const char *err_msg) {
    uint8_t logged_in;

    if (g_flag_use_new_auth_singleton != 0) {
        logged_in = (rbx_get_new_auth_singleton() != 0) ? 1u : 0u;
    } else {
        void *mgr = rbx_get_legacy_auth_manager();
        void **vtbl_mgr = *(void ***)mgr;
        void *sub = ((rbx_ptr_vmethod_t)vtbl_mgr[0x2c / 4])(mgr);
        void **vtbl_sub = *(void ***)sub;
        logged_in = ((rbx_bool_vmethod_t)vtbl_sub[0x1c / 4])(sub);
    }

    if (logged_in != 0) {
        return 1u;
    }

    if ((g_flog_always_channel & 0xffu) != 0) {
        rbx_flog_printf((uint32_t)g_flog_always_channel, "[FLog::Always] %s", err_msg);
    }

    rbx_qstring_t msg;
    rbx_qstring_t title;
    qt_qstring_from_utf8(&msg, err_msg, -1);
    qt_qmetaobject_tr(g_main_window_meta_object, &title,
                      "Studio.App.MainWindow.RobloxStudio", 0, -1);
    (void)qt_qmessagebox_critical(self, &title, &msg, 0x400u /* QMessageBox::Ok */, 0u);
    qt_qstring_dtor(&title);
    qt_qstring_dtor(&msg);
    return 0u;
}

/*
 * VA 0x00ec53a0 .. 0x00ec582b (1163 bytes)
 * RobloxMainWindow::onLoginSuccess
 */
void rbx_main_window_on_login_success(rbx_main_window_t *self) {
    self->login_in_progress = 0;

    if (rbx_is_linked_source_enabled() != 0) {
        uint32_t action = (uint32_t)(uintptr_t)rbx_operator_new(8u);
        if (action != 0) {
            qt_qaction_ctor((void *)(uintptr_t)action, self);
            /* Original writes vftable 0x03ef402c here. */
        }
        self->action_create_linked_source = action;
        qt_qobject_set_object_name((void *)(uintptr_t)action, &g_linked_source_objname);

        rbx_qstring_t text;
        qt_qmetaobject_tr(g_main_window_meta_object, &text,
                          "Studio.App.RBXMainWindow.CreateNewLinkedSourceElps", 0, -1);
        qt_qaction_set_text((void *)(uintptr_t)self->action_create_linked_source, &text);
        qt_qstring_dtor(&text);

        rbx_qstring_t tip;
        qt_qmetaobject_tr(g_main_window_meta_object, &tip,
                          "Studio.App.RBXMainWindow.StoreScriptCloud", 0, -1);
        qt_qaction_set_tooltip((void *)(uintptr_t)self->action_create_linked_source, &tip);
        qt_qstring_dtor(&tip);

        qt_qaction_set_enabled((void *)(uintptr_t)self->action_create_linked_source, 1u);

        rbx_qstring_list_t list;
        uint32_t item = self->action_create_linked_source;
        rbx_qlist_append_ptr(&list, &item);
        rbx_main_window_add_cloud_actions(self, &list);

        int32_t *refp = (int32_t *)(uintptr_t)list.d;
        if (*refp == 0 || (*refp != -1 && __atomic_sub_fetch(refp, 1, __ATOMIC_SEQ_CST) == 0)) {
            qt_qlistdata_dispose(list.d);
        }
    }

    uint64_t user_id;
    if (g_flag_use_new_auth_singleton != 0) {
        void *s = rbx_get_new_auth_singleton();
        void **vtbl = *(void ***)s;
        user_id = ((rbx_u64_vmethod_t)vtbl[0x04 / 4])(s);
    } else {
        void *mgr = rbx_get_legacy_auth_manager();
        void **vtbl_mgr = *(void ***)mgr;
        void *sub = ((rbx_ptr_vmethod_t)vtbl_mgr[0x2c / 4])(mgr);
        void **vtbl_sub = *(void ***)sub;
        user_id = ((rbx_u64_vmethod_t)vtbl_sub[0x08 / 4])(sub);
    }
    rbx_set_current_user_id((uint32_t)user_id, (uint32_t)(user_id >> 32));
    qt_qaction_set_visible((void *)(uintptr_t)self->action_toggle_20c,
                           rbx_is_linked_source_enabled());

    rbx_shared_ptr_t sp = {0, 0};
    if (g_auth_service_sp.rep != 0) {
        rbx_ref_count_base_t *rc = (rbx_ref_count_base_t *)(uintptr_t)g_auth_service_sp.rep;
        sp = g_auth_service_sp;
        __atomic_add_fetch(&rc->weaks, 1, __ATOMIC_SEQ_CST);
    }
    void *svc = 0;
    rbx_sp_lock_auth_svc(&sp, &svc);
    if (sp.rep != 0) {
        rbx_ref_count_base_t *rc = (rbx_ref_count_base_t *)(uintptr_t)sp.rep;
        if (__atomic_sub_fetch(&rc->weaks, 1, __ATOMIC_SEQ_CST) == 0) {
            void **vtbl = *(void ***)(uintptr_t)rc->vftable;
            ((void (*)(void *))vtbl[0x04 / 4])(rc);
        }
    }
    if (svc != 0) {
        rbx_on_auth_svc_ready(svc);
        rbx_main_window_refresh_a(self);
        rbx_main_window_refresh_b(self);
    }

    uint8_t is_special_mode;
    if (g_flag_new_auth_mode != 0) {
        is_special_mode = (rbx_auth_state_get_mode_new(self->auth_state) != 1) ? 1u : 0u;
    } else {
        is_special_mode = (rbx_auth_state_get_mode_old(self->auth_state) != 0) ? 1u : 0u;
    }

    if (is_special_mode != 0) {
        uint8_t evt[0x28];
        rbx_telemetry_event_ctor(evt, 0x300u, 0x80000000u);
        uint8_t run_post_task = 0;
        if (g_flag_new_auth_mode != 0) {
            if (rbx_auth_state_get_mode_new(self->auth_state) == 5) {
                run_post_task = 1u;
            }
        }
        if (run_post_task == 0 && rbx_auth_state_get_mode_old(self->auth_state) == 6) {
            run_post_task = 1u;
        }
        if (run_post_task != 0) {
            rbx_main_window_show_logged_in(self);
            rbx_auth_state_t *st = (rbx_auth_state_t *)(uintptr_t)self->auth_state;
            uint32_t id_lo = st->user_id_lo;
            uint32_t id_hi = st->user_id_hi;
            if (g_flag_assert_main_thread != 0 && qt_qcoreapp_instance() != 0) {
                void *main_t = qt_qobject_thread(qt_qcoreapp_instance());
                if (qt_qthread_current_thread() != main_t) {
                    rbx_assert_fail("AssertMainThreadFailure", "");
                }
            }
            rbx_main_window_post_login_task(self, id_lo, id_hi);
        } else {
            rbx_main_window_handle_auth_fallback(self);
        }
        rbx_telemetry_event_dtor(evt);
    } else {
        rbx_main_window_show_logged_in(self);
        void *tracker = rbx_get_startup_tracker();
        if (rbx_startup_tracker_needs_init((uint8_t *)tracker + 0x28) != 0) {
            tracker = rbx_get_startup_tracker();
            *(uint8_t *)tracker = 1u;
            rbx_startup_tracker_finish(rbx_get_startup_tracker());
        }
        if (self->login_completed == 0 && rbx_should_show_post_login_dialog() != 0) {
            uint8_t dlg[0x20];
            rbx_post_login_dialog_ctor(dlg, self);
            while (qt_qdialog_exec(dlg) == 0) {
                /* Retry until accepted/nonzero. */
            }
            rbx_post_login_dialog_dtor(dlg);
        }
    }

    qt_qstringlist_remove_duplicates(&self->pending_files);
    int32_t *hdr = (int32_t *)(uintptr_t)self->pending_files.d;
    if (hdr[0] != 1 && hdr[0] != 0) {
        rbx_qstringlist_detach(&self->pending_files, (uint32_t)hdr[1]);
    }
    void **it = qt_qlistdata_begin(&self->pending_files);
    for (;;) {
        hdr = (int32_t *)(uintptr_t)self->pending_files.d;
        if (hdr[0] != 1 && hdr[0] != 0) {
            rbx_qstringlist_detach(&self->pending_files, (uint32_t)hdr[1]);
        }
        if (it == qt_qlistdata_end(&self->pending_files)) {
            break;
        }
        rbx_main_window_open_pending_file(self, it);
        it++;
    }

    rbx_qstring_list_t old_list = self->pending_files;
    rbx_qstring_list_t empty_list = {g_qlistdata_shared_null};
    self->pending_files.d = g_qlistdata_shared_null;
    rbx_qstringlist_release(&old_list);
    rbx_qstringlist_release(&empty_list);
    self->login_completed = 1u;
}
