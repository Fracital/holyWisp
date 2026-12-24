/*
 * Reorganized C11 source for RobloxStudioBeta.exe MainWindow open pipeline:
 *   - 0x00ec15f0  RobloxMainWindow::fileOpen
 *   - 0x00ebff30  RobloxMainWindow::handleFileOpen
 *   - 0x00ebf170  RobloxMainWindow::createAndShowIDEDoc
 *   - 0x00c47830  RobloxIDEDoc::open
 *   - 0x00dbce10  LocalFileLoader
 */

#include "mainwindow_types.h"

/* External runtime / Qt5 / Studio symbols referenced by original binary. */
extern void rbx_qmeta_tr(RbxQString *out, uint32_t meta, const char *key,
                         const char *disambig, int n);                                  /* 0x0350ec14 */
extern void rbx_qstring_from_ascii_out(RbxQString *out, const char *s, int len);       /* 0x0350ec18 */
extern void rbx_qstring_copy(RbxQString *out, const RbxQString *src);                  /* 0x0350ec40 */
extern void rbx_qstring_destroy(RbxQString *s);                                        /* 0x0350ec3c */
extern int rbx_qstring_len(const RbxQString *s);                                       /* inline QTypedArrayData::size ([s+0x04]) at 0x00ec1739 */
extern void rbx_qstring_to_std(const RbxQString *s, RbxStdString *out);                /* 0x0350ec1c */
extern void rbx_std_string_assign(RbxStdString *dst, const char *s, size_t len);       /* 0x0078ffe0 */
extern void rbx_std_string_destroy(RbxStdString *s);                                   /* 0x0078be70 */
extern void rbx_qstring_from_utf8_span(RbxQString *out, const char *ptr, uint32_t len);/* 0x02b3f330 */
extern void rbx_qstring_arg(RbxQString *out, const RbxQString *fmt,
                            const RbxQString *arg, int field_width, uint16_t fill);    /* 0x0350e9f0 */
extern int rbx_qstring_ends_with(const RbxQString *s, const RbxQString *suffix,
                                 int case_sensitivity);                                /* 0x0350e7a8 */
extern int rbx_qstring_equals(const RbxQString *a, const RbxQString *b);               /* 0x0350ec28 */
extern void rbx_qstring_concat(RbxQString *out, const RbxQString *a,
                               const RbxQString *b);                                   /* 0x0087c410 */
extern void *rbx_qcoreapp_instance(void);                                              /* 0x0350eb54 */
extern void *rbx_qobject_thread(void *obj);                                            /* 0x0350e968 */
extern void *rbx_qthread_current_thread(void);                                         /* 0x0350e930 */
extern int rbx_qmeta_invoke_show_error(RobloxMainWindow *self, const char *method,
                                       int conn_type, const RbxQString *arg0,
                                       const RbxQString *arg1);                        /* 0x0350e4f4 */
extern int64_t rbx_qdatetime_current_msecs(void);                                      /* 0x0350e454 */

extern int rbx_auth_gate_open_files(RobloxMainWindow *self, const char *prompt_utf8);  /* 0x00ebd930 */
extern uint32_t rbx_file_dialog_get_last_dir(void);                                    /* 0x00791990 */
extern void rbx_qdir_absolute_path(uint32_t qdir, RbxQString *out);                    /* 0x0350e488 Qt5Core ?absolutePath@QDir@@QBE?AVQString@@XZ */
extern void rbx_get_open_file_filter(RbxQString *out);                                 /* 0x00c39e70 */
extern void rbx_qfile_dialog_get_open_file_name(RbxQString *out, void *parent,
                                                const RbxQString *caption,
                                                const RbxQString *dir,
                                                const RbxQString *filter);             /* 0x035112e0 Qt5Widgets ?getOpenFileName@QFileDialog@@SA?AVQString@@PAVQWidget@@ABV2@11PAV2@V?$QFlags@W4Option@QFileDialog@@@@@Z */
extern void rbx_ribbon_update_before_open(RobloxMainWindow *self);                     /* 0x00ef69a0 */

extern int rbx_qfile_info_exists(const RbxQString *path);                              /* 0x0350dc7c */
extern void rbx_qfile_info_ctor(void *info, const RbxQString *path);                   /* 0x0350e758 */
extern void rbx_qfile_info_file_name(void *info, RbxQString *out);                     /* 0x0350e5c8 */
extern void rbx_qfile_info_dtor(void *info);                                           /* 0x0350e754 */
extern void *rbx_operator_new(uint32_t size);                                          /* 0x02d35500 */
extern void rbx_operator_delete(void *ptr, uint32_t size);                             /* 0x02d355b0 */
extern void rbx_open_request_ctor(StudioOpenRequest *req);                             /* 0x00db1cd0 */
extern void rbx_shared_ptr_wrap_request(RbxSharedPtr *sp, StudioOpenRequest *req);     /* 0x008c54c0 */
extern void rbx_std_wstring_append_utf8(void *dst_wstr, const char *begin,
                                        const char *end);                              /* 0x02d59440 */
extern void rbx_std_wstring_dtor(void *wstr);                                          /* 0x02d355b0 */
extern int rbx_is_rbxp_path(const void *wstr_path);                                    /* 0x02160510 (".rbxp" at 0x04b32cf8) */
extern void rbx_open_request_init_place(StudioOpenRequest *req,
                                        const RbxQString *path);                       /* 0x00db4950 */
extern void rbx_open_request_init_project(StudioOpenRequest *req,
                                          const RbxQString *path);                     /* 0x00db4a10 */
extern void rbx_record_project_open_path(const char *ptr, uint32_t len);               /* 0x00f3a0b0 */

extern void rbx_log_flog_ch(uint32_t channel, uint32_t level, const char *fmt,
                            uint32_t fmt_len, uint32_t arg_desc, uint32_t flags,
                            const void *args);                                         /* 0x02d37e90 */
extern void rbx_log_file_open_event(void *record, uint32_t arg0, uint32_t arg1);       /* 0x00dba6a0 */
extern void rbx_opt_string_dtor(void *opt_str);                                        /* 0x0078c5f0 */

extern void rbx_scope_guard_enter(void *guard, uint32_t field_48c);                    /* 0x00fe6780 */
extern void rbx_scope_guard_exit(void *guard);                                         /* 0x00fe68b0 */
extern int32_t rbx_open_req_get_mode_new(const StudioOpenRequest *req);                /* 0x0079fb20 */
extern int32_t rbx_open_req_get_mode_old(const StudioOpenRequest *req);                /* 0x00909980 */
extern const char *rbx_open_mode_name_new(void *out_str, int32_t mode);                /* 0x00fc9e70 */
extern const char *rbx_open_mode_name_old(int32_t mode);                               /* 0x02b45ad0 */
extern uint32_t rbx_status_bar(RobloxMainWindow *self);                                /* 0x03510174 */
extern void rbx_widget_show(uint32_t widget);                                          /* 0x035113c0 */
extern void rbx_emit_open_action_telemetry(const char *action_name, size_t len);       /* 0x00f32810 */
extern void *rbx_doc_manager_singleton(void);                                          /* 0x00c4f8e0 */
extern void rbx_doc_manager_add_doc(void *doc_mgr, uint32_t doc);                      /* 0x00c537d0 */
extern void rbx_doc_manager_register_active(void *doc_mgr, uint32_t doc_iface);        /* 0x00c4fa30 */
extern void rbx_doc_manager_clear_pending(void *doc_mgr_slot);                         /* 0x00c4bd30 */
extern void rbx_req_get_tc_string(const void *req_sub, RbxStdString *out);             /* 0x0097a6e0 */
extern void rbx_req_get_place_name(const void *req_sub, RbxStdString *out);            /* 0x0097a430 */
extern int rbx_req_has_place_name(const void *req_sub);                                /* 0x0097a940 */
extern void *rbx_tc_launcher_singleton(void);                                          /* 0x02e739e0 */
extern void rbx_tc_launcher_open(void *launcher, StudioOpenRequest *req,
                                 volatile int32_t *req_ctrl, const RbxQString *empty,
                                 int flag);                                            /* 0x02e72bf0 */
extern void rbx_open_timer_init(void *timer_obj);                                      /* 0x00f31bd0 */
extern uint32_t rbx_ide_doc_ctor(void *mem, RobloxMainWindow *self,
                                 StudioOpenRequest *req, volatile int32_t *req_ctrl);  /* 0x00c24b80 */
extern void rbx_main_window_attach_doc(RobloxMainWindow *self, uint32_t doc);          /* 0x02d7e0b0 */
extern void rbx_main_window_finalize_doc_open(RobloxMainWindow *self);                 /* 0x02d7e0e0 */
extern void rbx_record_open_place_event(void *timer_obj, const char *name, int flag);  /* 0x00f37550 */
extern void rbx_record_open_place_telemetry(const char *stage, const void *map);       /* 0x00f37550/0x00f390f0 */
extern void rbx_record_open_place_end_ms(const RbxQString *tag, int64_t msecs);        /* 0x00f390f0 */
extern int rbx_is_linked_source_enabled(void);                                         /* 0x01932d60 */
extern int rbx_is_special_place_path(const RbxQString *path);                          /* 0x00c70b80 */
extern void rbx_update_main_window_doc_info(void *slot, const RbxQString *info);       /* 0x02d7d630 */
extern void rbx_resolve_dock_for_doc(uint32_t mgr_global, void *out_sp, void *slot);   /* 0x00db1440 */
extern uint32_t rbx_dock_manager_singleton(void);                                      /* 0x0087a810 */
extern uint32_t rbx_dock_get_panel_for_doc(uint32_t dock_mgr, uint32_t doc_kind);      /* 0x00da7b30 */
extern uint32_t rbx_dock_get_widget_panel(uint32_t dock_mgr);                          /* 0x00da2520 */
extern uint32_t rbx_dock_get_qtitan_manager(uint32_t dock_mgr);                        /* 0x009352c0 */
extern void rbx_dock_panel_show(uint32_t qtitan_mgr, uint32_t panel,
                                uint8_t show_flag, uint8_t activate_flag);             /* 0x03511c0c */
extern void rbx_dock_manager_on_doc_registered(uint32_t dock_mgr);                     /* 0x00da9d80 */
extern void rbx_dock_manager_refresh_layout(uint32_t dock_mgr);                        /* 0x00d9eab0 */

/* Catch-block helpers for createAndShowIDEDoc (0x00ebf962..0x00ebfd60). */
extern void rbx_report_tc_open_failure(const RbxStdString *counter, int count,
                                       int zero);                                      /* 0x0193e500 */
extern int64_t rbx_get_cancel_timestamp(void);                                         /* 0x02d3a6c0 */
extern void rbx_emit_open_cancel_telemetry(const RbxStdString *stage,
                                           const void *ctx_str, int64_t ts);           /* 0x00f4aea0 */
extern void rbx_record_open_failure_telemetry(void *timer_obj, const void *err_obj);   /* 0x00dbaf70 */
extern void rbx_format_open_error_qstring(RbxQString *out, StudioOpenRequest *req,
                                          volatile int32_t *req_ctrl,
                                          uint32_t err_code, const void *err_obj);     /* 0x00ec2df0 */
extern void rbx_build_error_context(const void *err_obj, void *out_ctx);               /* 0x00ec2910 */
extern void rbx_handle_tc_unknown_error(StudioOpenRequest *req, uint8_t flag);         /* 0x00db6230 */
extern void rbx_show_open_error_dialog_v2(RobloxMainWindow *self, void *err_ctx,
                                          const RbxQString *title,
                                          StudioOpenRequest *req,
                                          volatile int32_t *req_ctrl,
                                          uint64_t err_meta);                          /* 0x00ee5cd0 */
extern void rbx_show_open_error_dialog(RobloxMainWindow *self, void *err_ctx,
                                       const RbxQString *title,
                                       StudioOpenRequest *req,
                                       volatile int32_t *req_ctrl);                    /* 0x00ec3850 */
extern void rbx_error_context_dtor(void *err_ctx);                                     /* 0x00c271e0 */

extern void rbx_ide_doc_acquire_context(RobloxIDEDoc *self, RbxSharedPtr *out);        /* vtbl 0x02bc+0x68 in 0x00c47830 */
extern int rbx_place_open_is_local(const PlaceOpenContext *ctx);                       /* 0x0134ef00 */
extern void rbx_place_open_post_load(RobloxIDEDoc *self);                              /* 0x00c47fd0 */
extern void rbx_shared_ptr_release(volatile int32_t *ctrl);                            /* inline _Ref_count_base::_Decref (lock xadd [ctrl+4], -1) at 0x00ebff30 */
extern void rbx_shared_ptr_addref(volatile int32_t *ctrl);                             /* inline _Ref_count_base::_Incref (lock inc [ctrl+4]) at 0x00ebff30 */

extern void rbx_load_empty_place(RobloxIDEDoc *doc, volatile int32_t *doc_ctrl);       /* 0x00dbc600 */
extern int rbx_load_stream_check_xml(const RbxQString *path);                          /* 0x01665c60 */
extern void rbx_load_stream_deserialize(RobloxIDEDoc *doc, const RbxQString *path,
                                        int is_xml);                                   /* 0x01665ef0 */
extern void rbx_doc_finalize_load(RobloxIDEDoc *doc, volatile int32_t *doc_ctrl);      /* 0x00dbd304 tail */

extern uint16_t g_rbx_flog_mainwindow;        /* 0x05849c3c */
extern uint32_t g_rbx_meta_rbxmainwindow;     /* 0x05830b68 */
extern uint32_t g_rbx_meta_mainwindow;        /* 0x04d66540 */
extern RbxStdString g_rbx_project_ext_std;    /* 0x05b31aac */
extern uint32_t g_rbx_dock_lookup_mgr;        /* 0x058326a8 */
extern uint8_t g_rbx_show_dock_for_doc;       /* 0x05844098 */
extern uint8_t g_rbx_refresh_dock_after_open; /* 0x05844114 */
extern int32_t g_rbx_tc_min_retry_threshold;  /* 0x05b3cd70 */
extern uint8_t g_rbx_fflag_launch_task_v2;    /* 0x05849bac */
extern uint8_t g_rbx_fflag_tc_incident_id;    /* 0x05832614 */

/*
 * 0x00ec15f0 - RobloxMainWindow::fileOpen (390 bytes)
 *
 * Gates file open behind login check (0x00ebd930), prompts the user with
 * QFileDialog::getOpenFileName, and dispatches non-empty selections to
 * RobloxMainWindow::handleFileOpen (0x00ebff30).
 */
void rbx_main_window_file_open(RobloxMainWindow *self)
{
    RbxQString login_prompt;
    RbxStdString login_std;
    const char *prompt_cstr;
    int allowed;

    rbx_qmeta_tr(&login_prompt, g_rbx_meta_mainwindow,
                 "Studio.App.MainWindow.LogInToOpenFiles", NULL, -1);
    rbx_qstring_to_std(&login_prompt, &login_std);
    prompt_cstr = (login_std.cap < 16u)
        ? login_std.storage.buf
        : (const char *)(uintptr_t)login_std.storage.ptr;

    allowed = rbx_auth_gate_open_files(self, prompt_cstr);
    rbx_std_string_destroy(&login_std);
    rbx_qstring_destroy(&login_prompt);

    if (!allowed) {
        return;
    }

    uint32_t settings_obj = rbx_file_dialog_get_last_dir();
    RbxQString start_dir;
    RbxQString filter;
    RbxQString caption;
    RbxQString selected_file;

    rbx_qdir_absolute_path(settings_obj + 200u, &start_dir);
    rbx_get_open_file_filter(&filter);
    rbx_qmeta_tr(&caption, g_rbx_meta_mainwindow,
                 "Studio.App.MainWindow.OpenRobloxFile", NULL, -1);

    rbx_qfile_dialog_get_open_file_name(&selected_file, self, &caption, &start_dir, &filter);
    rbx_qstring_destroy(&caption);
    rbx_qstring_destroy(&filter);

    if (rbx_qstring_len(&selected_file) != 0) {
        rbx_ribbon_update_before_open(self);
        (void)rbx_main_window_handle_file_open(self, &selected_file);
    }

    rbx_qstring_destroy(&selected_file);
    rbx_qstring_destroy(&start_dir);
}

/*
 * 0x00ebff30 - RobloxMainWindow::handleFileOpen (1094 bytes)
 *
 * Checks QFileInfo::exists (0x0350dc7c). If missing, formats
 * "Studio.App.MainWindow.UnableToOpenDeletedFile1" (0x03f6fba4) with the path,
 * invokes "showErrorMessageInternal" (0x03f76dac) via QMetaObject::invokeMethod
 * (0x0350e4f4, conn_type = 2 on UI thread else 3), logs "not found - "
 * (0x03f76ac0) + fileName via 0x00dba6a0, and returns 0.
 *
 * Otherwise allocates a 0x7e0-byte StudioOpenRequest (0x00db1cd0), checks
 * file_path.endsWith(g_rbx_project_ext_std) (0x05b31aac) and rbx_is_rbxp_path
 * (0x02160510, comparing against ".rbxp" at 0x04b32cf8), initializes the
 * request via 0x00db4950 (place) or 0x00db4a10 (.rbxp / project + 0x00f3a0b0),
 * and forwards the shared_ptr to RobloxMainWindow::createAndShowIDEDoc
 * (0x00ebf170).
 */
uint8_t rbx_main_window_handle_file_open(RobloxMainWindow *self, const RbxQString *file_path)
{
    if (!rbx_qfile_info_exists(file_path)) {
        RbxQString title;
        RbxQString body_fmt;
        RbxQString body;

        rbx_qmeta_tr(&title, g_rbx_meta_rbxmainwindow,
                     "Studio.App.RBXMainWindow.RobloxStudio", NULL, -1);   /* 0x03f6f794 */
        rbx_qmeta_tr(&body_fmt, g_rbx_meta_mainwindow,
                     "Studio.App.MainWindow.UnableToOpenDeletedFile1",
                     NULL, -1);                                            /* 0x03f6fba4 */
        rbx_qstring_arg(&body, &body_fmt, file_path, 0, (uint16_t)' ');    /* 0x0350e9f0 */

        void *main_thread = rbx_qobject_thread(rbx_qcoreapp_instance());   /* 0x0350eb54 / 0x0350e968 */
        void *cur_thread = rbx_qthread_current_thread();                   /* 0x0350e930 */
        int conn_type = (cur_thread != main_thread) ? 3 : 2;

        rbx_qmeta_invoke_show_error(self, "showErrorMessageInternal",      /* 0x03f76dac */
                                    conn_type, &body, &title);             /* 0x0350e4f4 */

        rbx_qstring_destroy(&body);
        rbx_qstring_destroy(&body_fmt);
        rbx_qstring_destroy(&title);

        uint8_t file_info[8];
        RbxQString fname;
        RbxQString prefix;
        struct {
            uint32_t kind;
            RbxQString msg;
            uint8_t opt_flags[0x100];
        } log_rec;

        rbx_qfile_info_ctor(file_info, file_path);                         /* 0x0350e758 */
        log_rec.kind = 4u;
        rbx_qfile_info_file_name(file_info, &fname);                       /* 0x0350e5c8 */
        rbx_qstring_from_ascii_out(&prefix, "not found - ", 0x0c);         /* 0x03f76ac0 */
        rbx_qstring_concat(&log_rec.msg, &prefix, &fname);                 /* 0x0087c410 */
        rbx_qstring_destroy(&prefix);
        rbx_qstring_destroy(&fname);

        log_rec.opt_flags[0] = 0u;
        log_rec.opt_flags[0x08] = 0u;
        log_rec.opt_flags[0xa0] = 0u;
        log_rec.opt_flags[0xa4] = 0u;
        rbx_log_file_open_event(&log_rec, 0u, 0u);                         /* 0x00dba6a0 */
        if (log_rec.opt_flags[0xa0] != 0u) {
            rbx_opt_string_dtor(&log_rec.opt_flags[0x0c]);                 /* 0x0078c5f0 */
        }

        rbx_qstring_destroy(&log_rec.msg);
        rbx_qfile_info_dtor(file_info);                                    /* 0x0350e754 */
        return 0u;
    }

    StudioOpenRequest *req = (StudioOpenRequest *)rbx_operator_new(0x7e0u);
    if (req != NULL) {
        rbx_open_request_ctor(req);                                        /* 0x00db1cd0 */
    }
    RbxSharedPtr req_sp = { 0u, 0u };
    rbx_shared_ptr_wrap_request(&req_sp, req);                             /* 0x008c54c0 */

    const char *ext_ptr = (g_rbx_project_ext_std.cap < 16u)
        ? g_rbx_project_ext_std.storage.buf
        : (const char *)(uintptr_t)g_rbx_project_ext_std.storage.ptr;
    RbxQString ext_qs;
    rbx_qstring_from_utf8_span(&ext_qs, ext_ptr, g_rbx_project_ext_std.size); /* 0x02b3f330 */
    int ends_with_ext = rbx_qstring_ends_with(file_path, &ext_qs, 0);      /* 0x0350e7a8 */
    rbx_qstring_destroy(&ext_qs);

    RbxStdString path_std;
    uint8_t wstr_buf[24];
    rbx_qstring_to_std(file_path, &path_std);                              /* 0x0350ec1c */
    const char *p_begin = (path_std.cap < 16u)
        ? path_std.storage.buf
        : (const char *)(uintptr_t)path_std.storage.ptr;
    rbx_std_wstring_append_utf8(wstr_buf, p_begin, p_begin + path_std.size); /* 0x02d59440 */
    int is_rbxp = rbx_is_rbxp_path(wstr_buf);                              /* 0x02160510 */
    rbx_std_wstring_dtor(wstr_buf);
    rbx_std_string_destroy(&path_std);

    StudioOpenRequest *req_obj = (StudioOpenRequest *)(uintptr_t)req_sp.ptr;
    if (!ends_with_ext && !is_rbxp) {
        rbx_open_request_init_place(req_obj, file_path);                   /* 0x00db4950 */
    } else {
        rbx_open_request_init_project(req_obj, file_path);                 /* 0x00db4a10 */
        RbxStdString proj_std;
        rbx_qstring_to_std(file_path, &proj_std);                          /* 0x0350ec1c */
        const char *proj_ptr = (proj_std.cap < 16u)
            ? proj_std.storage.buf
            : (const char *)(uintptr_t)proj_std.storage.ptr;
        rbx_record_project_open_path(proj_ptr, proj_std.size);             /* 0x00f3a0b0 */
        rbx_std_string_destroy(&proj_std);
    }

    volatile int32_t *ctrl = (volatile int32_t *)(uintptr_t)req_sp.ctrl;
    if (ctrl != NULL) {
        rbx_shared_ptr_addref(ctrl);
    }
    uint8_t ok = rbx_main_window_create_and_show_ide_doc(self, req_obj, ctrl); /* 0x00ebf170 */
    if (ctrl != NULL) {
        rbx_shared_ptr_release(ctrl);
    }
    return ok;
}

/*
 * 0x00ebf170 - RobloxMainWindow::createAndShowIDEDoc (3077 bytes)
 *
 * Full flow reconstructed from disassembly (0x00ebf170..0x00ebf95d) and EH
 * catch block (0x00ebf962..0x00ebfd60):
 *   1. Enters scope guard on *(self + 0x48c) (0x00fe6780) and logs task if
 *      g_rbx_flog_mainwindow != 0 (0x03f76cc8).
 *   2. Shows statusBar() (0x03510174 -> 0x035113c0) and emits action telemetry
 *      ("QTStudio_ScriptNew" / "QTStudio_FileOpen" / "QTStudio_ScriptOpen").
 *   3. If RobloxDocManager+0x50 is active, checks req+0x148 and either fails
 *      (returns false) or hands off to the Team Create launcher (0x02e72bf0).
 *   4. Otherwise constructs RobloxIDEDoc (0x3a8 bytes, 0x00c24b80), registers
 *      it via 0x00c537d0, calls RobloxIDEDoc::open (0x00c47830), emits
 *      "OpenPlaceSuccess" and "StudioOpenPlace.End.Success.OLD", updates
 *      self->active_doc_info (+0x0624), shows dock panel via
 *      DockPanelManager::showDockPanel (0x03511c0c at 0x00ebf854), and
 *      registers the doc interface via RobloxDocManager (0x00c4fa30).
 *   5. Catch block (0x00ebf962..0x00ebfd60): records
 *      "TeamCreate.Open.Place.Failure" (0x03ef2ec4) and
 *      "StudioOpenPlace.End.Cancellation" (0x03f760c8) when applicable,
 *      formats error text (0x00ec2df0), handles unknown TC failure
 *      ("Studio.TeamCreate.ConnectionFailure.Unknown", 0x03f6f4a0) or displays
 *      a modal error dialog (0x00ee5cd0 / 0x00ec3850), cleans up, and returns
 *      false (xor al, al at 0x00ebfd63).
 */
uint8_t rbx_main_window_create_and_show_ide_doc(RobloxMainWindow *self,
                                                StudioOpenRequest *req,
                                                volatile int32_t *req_ctrl)
{
    uint8_t scope_guard[0x10];
    rbx_scope_guard_enter(scope_guard, *(const uint32_t *)((const uint8_t *)self + 0x48cu));

    if ((g_rbx_flog_mainwindow & 0xffu) != 0u) {
        const char *task_name;
        uint8_t tmp_str[0x18];
        if (g_rbx_fflag_launch_task_v2 != 0u) {
            task_name = rbx_open_mode_name_new(tmp_str, rbx_open_req_get_mode_new(req));
        } else {
            task_name = rbx_open_mode_name_old(rbx_open_req_get_mode_old(req));
        }
        rbx_log_flog_ch((uint32_t)g_rbx_flog_mainwindow, 4u,
                     "[FLog::RobloxMainWindow] RobloxMainWindow::createAndShowIDEDoc with task {}",
                     0x4bu, 0x0fu, 1u, task_name);
    }

    uint32_t status = rbx_status_bar(self);                                /* 0x03510174 */
    rbx_widget_show(status);                                               /* 0x035113c0 */

    int32_t mode = (g_rbx_fflag_launch_task_v2 != 0u)
        ? (rbx_open_req_get_mode_new(req) - 1)
        : rbx_open_req_get_mode_old(req);
    const char *action_name = "QTStudio_ScriptOpen";                       /* 0x03f76a60 */
    size_t action_len = sizeof("QTStudio_ScriptOpen") - 1u;
    if (mode == 0) {
        action_name = "QTStudio_ScriptNew";                                /* 0x03f76a38 */
        action_len = sizeof("QTStudio_ScriptNew") - 1u;
    } else if (mode == 2) {
        action_name = "QTStudio_FileOpen";                                 /* 0x03f76a4c */
        action_len = sizeof("QTStudio_FileOpen") - 1u;
    }
    rbx_emit_open_action_telemetry(action_name, action_len);               /* 0x00f32810 */

    uint8_t *doc_mgr = (uint8_t *)rbx_doc_manager_singleton();             /* 0x00c4f8e0 */
    uint32_t existing_mgr_slot = *(uint32_t *)(doc_mgr + 0x50u);
    if (existing_mgr_slot != 0u) {
        RbxStdString tc_str;
        rbx_req_get_tc_string((const uint8_t *)req + 0x148u, &tc_str);     /* 0x0097a6e0 */
        if (tc_str.size != 0u) {
            rbx_std_string_destroy(&tc_str);
            rbx_scope_guard_exit(scope_guard);
            if (req_ctrl != NULL) {
                rbx_shared_ptr_release(req_ctrl);
            }
            return 0u;
        }
        RbxQString empty_qs;
        rbx_qstring_from_ascii_out(&empty_qs, "", 0);                      /* 0x0352d414 */
        if (req_ctrl != NULL) {
            rbx_shared_ptr_addref(req_ctrl);
        }
        rbx_tc_launcher_open(rbx_tc_launcher_singleton(), req, req_ctrl, &empty_qs, 0); /* 0x02e72bf0 */
        rbx_qstring_destroy(&empty_qs);
        rbx_std_string_destroy(&tc_str);
        rbx_scope_guard_exit(scope_guard);
        if (req_ctrl != NULL) {
            rbx_shared_ptr_release(req_ctrl);
        }
        return 1u;
    }

    uint8_t timer_obj[0x48];
    rbx_open_timer_init(timer_obj);                                        /* 0x00f31bd0 */

    void *doc_mem = rbx_operator_new(0x3a8u);                              /* 0x02d35500 */
    uint32_t doc_ptr = (doc_mem != NULL)
        ? rbx_ide_doc_ctor(doc_mem, self, req, req_ctrl)                   /* 0x00c24b80 */
        : 0u;

    rbx_doc_manager_add_doc(rbx_doc_manager_singleton(), doc_ptr);         /* 0x00c537d0 */
    rbx_main_window_attach_doc(self, doc_ptr);                             /* 0x02d7e0b0 */
    *(uint32_t *)((uint8_t *)self + 0x580u) = 0u;

    uint8_t *flag_saver = (uint8_t *)rbx_operator_new(8u);                 /* 0x00ebf51d */
    if (flag_saver != NULL) {
        uint8_t *busy_flag = (uint8_t *)self + 0x5a8u;
        *(uint32_t *)flag_saver = (uint32_t)(uintptr_t)busy_flag;
        flag_saver[4] = *busy_flag;
        *busy_flag = 1u;
    }

    (void)rbx_ide_doc_open((RobloxIDEDoc *)(uintptr_t)doc_ptr);            /* 0x00c47830 */

    if (flag_saver != NULL) {
        uint8_t *busy_flag = (uint8_t *)(uintptr_t)(*(uint32_t *)flag_saver);
        if (busy_flag != NULL) {
            *busy_flag = flag_saver[4];
        }
        rbx_operator_delete(flag_saver, 8u);                               /* 0x02d355b0 */
    }

    rbx_record_open_place_event(timer_obj, "OpenPlaceSuccess", 0);         /* 0x03f76d14 */
    RbxQString end_tag;
    rbx_qstring_from_ascii_out(&end_tag, "StudioOpenPlace.End.Success.OLD", 0x1f); /* 0x03f76d28 */
    rbx_record_open_place_end_ms(&end_tag, rbx_qdatetime_current_msecs()); /* 0x00f390f0 */
    rbx_qstring_destroy(&end_tag);

    int use_tc_name = 0;
    if (g_rbx_fflag_launch_task_v2 != 0u && rbx_open_req_get_mode_new(req) == 3) {
        use_tc_name = 1;
    } else if (g_rbx_fflag_launch_task_v2 == 0u && rbx_open_req_get_mode_old(req) == 2) {
        use_tc_name = 1;
    }

    int updated_info = 0;
    if (use_tc_name && rbx_is_linked_source_enabled() != 0) {
        RbxStdString place_name;
        const uint8_t *req_sub = (const uint8_t *)req + 0x148u;
        rbx_req_get_place_name(req_sub, &place_name);                      /* 0x0097a430 */
        if (rbx_req_has_place_name(req_sub) != 0 && place_name.size != 0u) {
            const char *name_ptr = (place_name.cap < 16u)
                ? place_name.storage.buf
                : (const char *)(uintptr_t)place_name.storage.ptr;
            RbxQString info_qs;
            rbx_qstring_from_utf8_span(&info_qs, name_ptr, place_name.size); /* 0x02b3f330 */
            rbx_update_main_window_doc_info(&self->active_doc_info, &info_qs); /* 0x02d7d630 */
            rbx_qstring_destroy(&info_qs);
            updated_info = 1;
        }
        rbx_std_string_destroy(&place_name);
    }

    if (!updated_info) {
        RbxQString path_copy;
        rbx_qstring_copy(&path_copy, &req->file_path);                     /* 0x0350ec40 */
        if (rbx_is_special_place_path(&path_copy) != 0) {                  /* 0x00c70b80 */
            uint8_t *dm = (uint8_t *)rbx_doc_manager_singleton();
            rbx_doc_manager_clear_pending(*(void **)(dm + 0x50u));         /* 0x00c4bd30 */
        }
        rbx_update_main_window_doc_info(&self->active_doc_info, &path_copy); /* 0x02d7d630 */
        rbx_qstring_destroy(&path_copy);
    }

    if (g_rbx_show_dock_for_doc != 0u) {                                   /* 0x05844098 */
        uint32_t sp_panel = 0u;
        rbx_resolve_dock_for_doc(g_rbx_dock_lookup_mgr, &sp_panel,
                                 (uint8_t *)self + 0x604u);                /* 0x00db1440 */
        if (sp_panel != 0u && *(uint32_t *)(uintptr_t)(sp_panel + 4u) != 0u) {
            uint32_t dock_mgr = rbx_dock_manager_singleton();              /* 0x0087a810 */
            uint32_t panel_id = rbx_dock_get_panel_for_doc(dock_mgr, doc_ptr); /* 0x00da7b30 */
            uint32_t panel = rbx_dock_get_widget_panel(panel_id);          /* 0x00da2520 */
            uint32_t qtitan_mgr = rbx_dock_get_qtitan_manager(dock_mgr);   /* 0x009352c0 */
            rbx_dock_panel_show(qtitan_mgr, panel, 1u, 0u);                /* 0x03511c0c at 0x00ebf854 */
        }
        if (sp_panel != 0u) {
            rbx_shared_ptr_release((volatile int32_t *)(uintptr_t)sp_panel);
        }
    }

    uint32_t doc_iface = (doc_ptr != 0u) ? (doc_ptr + 8u) : 0u;            /* 0x00ebf887 */
    if (doc_iface != 0u) {
        typedef int (*doc_is_ready_fn)(void *);
        void **vtbl = *(void ***)(uintptr_t)doc_iface;
        if (((doc_is_ready_fn)vtbl[0x2c / 4])((void *)(uintptr_t)doc_iface) != 0) {
            rbx_doc_manager_register_active(rbx_doc_manager_singleton(),
                                            doc_iface);                    /* 0x00c4fa30 */
            rbx_dock_manager_on_doc_registered(rbx_dock_manager_singleton());     /* 0x00da9d80 */
        }
    }

    if (g_rbx_refresh_dock_after_open != 0u) {                             /* 0x05844114 */
        rbx_dock_manager_refresh_layout(rbx_dock_manager_singleton());     /* 0x00d9eab0 */
    }

    rbx_main_window_finalize_doc_open(self);                               /* 0x02d7e0e0 */
    rbx_scope_guard_exit(scope_guard);                                     /* 0x00fe68b0 */
    if (req_ctrl != NULL) {
        rbx_shared_ptr_release(req_ctrl);
    }
    return 1u;

/*
 * Exception handler path (0x00ebf962 .. 0x00ebfd60):
 * Reached when RobloxIDEDoc construction/open throws an exception object.
 * Always displays/records the error and returns false (0).
 */
#if 0 /* Unreachable without C++ EH; mirrors 0x00ebf962..0x00ebfd60 verbatim. */
catch_error:
    {
        const uint8_t *err_obj = NULL;
        uint32_t err_code = *(const uint32_t *)(err_obj + 0x0cu);
        uint8_t is_tc_err = err_obj[0x18u];
        uint8_t is_tc_code_6 = (is_tc_err != 0u && err_code == 6u) ? 1u : 0u;

        if (is_tc_err != 0u) {
            RbxStdString counter;
            rbx_std_string_assign(&counter, "TeamCreate.Open.Place.Failure", 0x1du); /* 0x03ef2ec4 */
            rbx_report_tc_open_failure(&counter, 1, 0);                    /* 0x0193e500 */
            rbx_std_string_destroy(&counter);
        }

        if (is_tc_code_6 != 0u) {
            int64_t ts = rbx_get_cancel_timestamp();                       /* 0x02d3a6c0 */
            RbxStdString stage;
            rbx_std_string_assign(&stage, "StudioOpenPlace.End.Cancellation",
                                  sizeof("StudioOpenPlace.End.Cancellation") - 1u); /* 0x03f760c8 */
            rbx_emit_open_cancel_telemetry(&stage, NULL, ts);              /* 0x00f4aea0 */
            rbx_std_string_destroy(&stage);
        } else {
            rbx_record_open_failure_telemetry(timer_obj, err_obj);         /* 0x00dbaf70 */
        }

        RbxQString err_msg;
        rbx_format_open_error_qstring(&err_msg, req, req_ctrl, err_code, err_obj); /* 0x00ec2df0 */

        uint8_t err_ctx[0xac];
        rbx_build_error_context(err_obj, err_ctx);                         /* 0x00ec2910 */
        if (g_rbx_fflag_tc_incident_id != 0u) {                            /* 0x05832614 */
            RbxQString unknown_key;
            rbx_qstring_from_ascii_out(&unknown_key,
                                   "Studio.TeamCreate.ConnectionFailure.Unknown",
                                   0x2bu);                                 /* 0x03f6f4a0 */
            if (rbx_qstring_equals(&err_msg, &unknown_key)) {              /* 0x0350ec28 */
                rbx_handle_tc_unknown_error(req, (uint8_t)!is_tc_code_6);  /* 0x00db6230 */
            } else {
                RbxQString title;
                rbx_qmeta_tr(&title, g_rbx_meta_mainwindow,
                             "Studio.App.RBXMainWindow.RobloxStudio",
                             NULL, -1);                                    /* 0x03f6f794 */
                rbx_show_open_error_dialog_v2(self, err_ctx, &title,
                                              req, req_ctrl, 1u);          /* 0x00ee5cd0 */
                rbx_qstring_destroy(&title);
            }
            rbx_qstring_destroy(&unknown_key);
        } else {
            RbxQString title;
            rbx_qmeta_tr(&title, g_rbx_meta_mainwindow,
                         "Studio.App.RBXMainWindow.RobloxStudio",
                         NULL, -1);                                        /* 0x03f6f794 */
            rbx_show_open_error_dialog(self, err_ctx, &title,
                                       req, req_ctrl);                     /* 0x00ec3850 */
            rbx_qstring_destroy(&title);
        }

        rbx_error_context_dtor(err_ctx);                                   /* 0x00c271e0 */
        rbx_qstring_destroy(&err_msg);
        rbx_scope_guard_exit(scope_guard);
        if (req_ctrl != NULL) {
            rbx_shared_ptr_release(req_ctrl);
        }
        return 0u;
    }
#endif
}

/*
 * 0x00c47830 - RobloxIDEDoc::open (1937 bytes)
 *
 * Acquires the PlaceOpenContext via open_iface_vtbl (offset 0x02bc, slot +0x68),
 * enforces Team Create retry limits against g_rbx_tc_min_retry_threshold, emits
 * Cloud or Team Create completion telemetry, and runs post-load initialization.
 */
int rbx_ide_doc_open(RobloxIDEDoc *self)
{
    RbxSharedPtr ctx_sp = { 0u, 0u };
    rbx_ide_doc_acquire_context(self, &ctx_sp);

    const PlaceOpenContext *ctx = (const PlaceOpenContext *)(uintptr_t)ctx_sp.ptr;
    if (ctx != NULL) {
        if (g_rbx_tc_min_retry_threshold > 0 &&
            ctx->has_reconnect_info != 0u &&
            ctx->reconnect_retry_count < g_rbx_tc_min_retry_threshold) {
            rbx_shared_ptr_release((volatile int32_t *)(uintptr_t)ctx_sp.ctrl);
            return -1;
        }

        if (!rbx_place_open_is_local(ctx)) {
            if (ctx->is_team_create != 0u) {
                (void)g_rbx_fflag_launch_task_v2;
                (void)g_rbx_fflag_tc_incident_id;
                rbx_record_open_place_telemetry(
                    "StudioOpenPlace.Progress.TeamCreate.GetPlaceInfoSynchronous.End", ctx);
            } else {
                rbx_record_open_place_telemetry(
                    "StudioOpenPlace.Progress.Cloud.GetPlaceInfoSynchronous.End", ctx);
            }
        }
    }

    rbx_place_open_post_load(self);

    if (ctx_sp.ctrl != 0u) {
        rbx_shared_ptr_release((volatile int32_t *)(uintptr_t)ctx_sp.ctrl);
    }
    return 0;
}

/*
 * 0x00dbce10 - LocalFileLoader (1616 bytes)
 *
 * If request->file_path (offset +0x08) is empty, initializes an empty place via
 * unk_DBC600. Otherwise opens a std::istream over a custom streambuf, detects
 * XML vs binary format, emits placesizebytes/isxml telemetry, deserializes into
 * the DataModel, and notifies document listeners.
 */
int rbx_local_file_loader(RobloxIDEDoc *doc, volatile int32_t *doc_ctrl,
                          const StudioOpenRequest *req, volatile int32_t *req_ctrl)
{
    if (rbx_qstring_len(&req->file_path) == 0) {
        if (doc_ctrl != NULL) {
            rbx_shared_ptr_addref(doc_ctrl);
        }
        rbx_load_empty_place(doc, doc_ctrl);
    } else {
        int is_xml = rbx_load_stream_check_xml(&req->file_path);
        rbx_load_stream_deserialize(doc, &req->file_path, is_xml);
        rbx_record_open_place_telemetry(
            "StudioOpenPlace.Progress.LocalFile.Load.End", is_xml ? "true" : "false");
    }

    rbx_doc_finalize_load(doc, doc_ctrl);

    if (doc_ctrl != NULL) {
        rbx_shared_ptr_release(doc_ctrl);
    }
    if (req_ctrl != NULL) {
        rbx_shared_ptr_release(req_ctrl);
    }
    return 0;
}
