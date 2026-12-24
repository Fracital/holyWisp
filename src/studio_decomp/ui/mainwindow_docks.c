/*
 * Reorganized C11 source for RobloxStudioBeta.exe MainWindow tab & dock setup:
 *   - 0x00ee6170  RobloxMainWindow::showTabWidgets
 *   - 0x00ed6780  RobloxMainWindow::setupDockWidgets
 */

#include "mainwindow_types.h"

/* External runtime / Qt5 / Studio symbols referenced by original binary. */
extern void rbx_log_flog(const char *fmt, ...);                  /* 0x02d37e90 */
extern void rbx_ribbon_sync_tab_widgets(RobloxMainWindow *self); /* 0x00ef7260 */
extern void rbx_widget_show_slot(uint32_t widget,
                                 uint32_t vtbl_offset); /* vtbl dispatch +0x54 / +0xD0 at 0x00ee61e3 / 0x00ee61f0 */
extern int rbx_settings_read_bool(
    const char *key, int default_val); /* QSettings::QSettings 0x0350ebac + QVariant(bool) 0x0350ebe8 + fromAscii
                                          0x0350ec18 + value 0x0350eba0 + toBool 0x0350ebe0 + ~QSettings 0x0350eba8 */
extern void rbx_meta_invoke_set_checked(
    uint32_t qaction,
    int checked);                                 /* 0x0350e9f8 Qt5Core
                                                     ?invokeMethod@QMetaObject@@SA_NPAVQObject@@PBDW4ConnectionType@Qt@@VQGenericReturnArgument@@VQGenericArgument@@444444444@Z
                                                   */
extern void rbx_update_ui_state(void);            /* 0x00c08050 -> 0x00c0c060 */
extern int rbx_internal_debug_enabled(void);      /* 0x01932d60 */
extern uint32_t rbx_dock_manager_singleton(void); /* 0x0087a810 */
extern void rbx_dock_manager_show_panel_id(uint32_t mgr,
                                           int panel_id); /* 0x00da1650 (called at 0x00ee62fa with id 15) */

extern void rbx_qmain_window_remove_all_docks(
    RobloxMainWindow *self); /* 0x0350dfe4 qt_qFindChildren_helper + 0x0350f9f8 QMainWindow::removeDockWidget +
                                0x0350e964 QObject::deleteLater + 0x0350eae0 QListData::dispose */
extern uint32_t rbx_get_or_create_qt_singleton(
    RobloxMainWindow *self, const char *name); /* 0x0350e978 qt_qFindChild_helper + 0x02d35500 new + 0x00d99b00 ctor +
                                                  0x0350e8f0 setObjectName + 0x0350e7e4 setParent */
extern uint32_t rbx_create_dock_panel(uint32_t singleton_widget, const char *object_name,
                                      const char *tr_title); /* 0x00da0d30 */
extern int rbx_is_script_recovery_disabled(void);            /* 0x015b32d0 */

extern uint16_t g_rbx_flog_mainwindow;      /* 0x05849c3c */
extern uint8_t g_rbx_use_alt_tab_container; /* 0x0583107c */
extern uint8_t g_rbx_fflag_code_snippet;    /* 0x05848b68 */
extern uint8_t g_rbx_fflag_tc_chat;         /* 0x058440c0 */
extern uint8_t g_rbx_fflag_internal_debug;  /* 0x0589c4cc */
extern uint8_t g_rbx_internal_override;     /* 0x05849c24 */

/*
 * 0x00ee6170 - RobloxMainWindow::showTabWidgets (474 bytes)
 *
 * Logs entry if FLog channel is active, syncs ribbon tab widgets, displays
 * either alt_tab_container (+0x0468, vtbl +0x54) or primary_tab_widget
 * (+0x0630, vtbl +0xD0), updates object_browser_action (+0x019c) checked state
 * from QSettings key "ObjectBrowserVisible", and shows internal debug panel
 * (id 15) when enabled.
 */
void rbx_main_window_show_tab_widgets(RobloxMainWindow *self) {
	if ((g_rbx_flog_mainwindow & 0xffu) != 0u) {
		rbx_log_flog("[FLog::RobloxMainWindow] RobloxMainWindow::showTabWidgets");
	}

	rbx_ribbon_sync_tab_widgets(self);

	if (g_rbx_use_alt_tab_container != 0u) {
		rbx_widget_show_slot(self->alt_tab_container, 84u);
	} else {
		rbx_widget_show_slot(self->primary_tab_widget, 208u);
	}

	int obj_browser_visible = rbx_settings_read_bool("ObjectBrowserVisible", 0);
	rbx_meta_invoke_set_checked(self->object_browser_action, obj_browser_visible);

	rbx_update_ui_state();

	if (g_rbx_fflag_internal_debug != 0u) {
		if (rbx_internal_debug_enabled() != 0 || g_rbx_internal_override != 0u) {
			uint32_t mgr = rbx_dock_manager_singleton();
			rbx_dock_manager_show_panel_id(mgr, 15);
		}
	}
}

/*
 * 0x00ed6780 - RobloxMainWindow::setupDockWidgets (3306 bytes)
 *
 * Removes and deletes existing QDockWidget children, ensures the
 * "RbxQtSingleton" container exists on the UI thread, and registers each
 * dock widget panel at its exact offset inside RobloxMainWindow (+0x04c8..+0x04fc).
 */
void rbx_main_window_setup_dock_widgets(RobloxMainWindow *self) {
	rbx_qmain_window_remove_all_docks(self);

	uint32_t singleton = rbx_get_or_create_qt_singleton(self, "RbxQtSingleton");

	self->explorer_widget_panel = rbx_create_dock_panel(singleton, "explorerWidgetPanel",
	                                                    "Studio.App.RBXMainWindow.Explorer");
	self->properties_widget_panel = rbx_create_dock_panel(singleton, "propertiesWidgetPanel",
	                                                      "Studio.App.RBXMainWindow.Properties");
	self->basic_objects_panel = rbx_create_dock_panel(singleton, "basicObjectsPanel",
	                                                  "Studio.App.RBXMainWindow.InsertBasicObjects");
	self->script_review_panel = rbx_create_dock_panel(singleton, "scriptReviewPanel",
	                                                  "Studio.App.RBXMainWindow.ScriptPerformance");
	self->task_scheduler_panel = rbx_create_dock_panel(singleton, "taskSchedulerPanel",
	                                                   "Studio.App.RBXMainWindow.TaskScheduler");
	self->diagnostics_widget_panel = rbx_create_dock_panel(singleton, "diagnosticsWidgetPanel",
	                                                       "Studio.App.RBXMainWindow.Performance");
	self->find_replace_panel = rbx_create_dock_panel(singleton, "findReplacePanel",
	                                                 "Studio.App.FindReplaceController.FindAllReplaceAll");
	self->script_analysis_panel = rbx_create_dock_panel(singleton, "scriptAnalysisPanel",
	                                                    "Studio.App.RBXMainWindow.ScriptAnalysis");
	self->team_create_panel = rbx_create_dock_panel(singleton, "teamCreatePanel",
	                                                "Studio.App.RBXMainWindow.TeamCreate");

	if (rbx_is_script_recovery_disabled() == 0) {
		self->script_recovery_panel = rbx_create_dock_panel(singleton, "scriptRecoveryPanel",
		                                                    "Studio.App.RBXMainWindow.ScriptRecovery");
	}

	self->output_widget_panel = rbx_create_dock_panel(singleton, "outputWidgetPanel",
	                                                  "Studio.App.RBXMainWindow.Output");

	if (g_rbx_fflag_code_snippet != 0u) {
		self->code_snippet_panel = rbx_create_dock_panel(singleton, "codeSnippetPanel",
		                                                 "Studio.App.RBXMainWindow.CodeSnippet");
	}

	if (g_rbx_fflag_tc_chat != 0u) {
		self->team_create_chat_panel = rbx_create_dock_panel(singleton, "teamCreateChatPanel",
		                                                     "Studio.App.UpdateUIManager.Chat");
	}

	if (g_rbx_fflag_internal_debug != 0u) {
		self->internal_debug_panel = rbx_create_dock_panel(singleton, "internalDebugPanel",
		                                                   "Studio.App.RBXMainWindow.InternalDebug");
	}
}
