/*
 * Reorganized C11 source for RobloxStudioBeta.exe Qtitan Ribbon & Doc Action
 * Dispatch subsystem (PE32 i386, ImageBase 0x00400000):
 *   - 0x00ebea10  RobloxMainWindow::commonSlot                 (0x00b0 / 176 bytes)
 *   - 0x00ebeac0  RobloxMainWindow::commonSlot_dispatch        (0x0114 / 276 bytes)
 *   - 0x00ec2130  RobloxMainWindow::findActionByName           (0x00db / 219 bytes)
 *   - 0x00ef5e60  RobloxRibbonMainWindow::createSystemButtonAndPopup (0x064e / 1614 bytes)
 *   - 0x00ef42f0  RobloxRibbonMainWindow::createRibbonBar_tabs (0x08f3 / 2291 bytes)
 *   - 0x00ef3750  RobloxRibbonMainWindow::createQuickAccessBar (0x0566 / 1382 bytes)
 *   - 0x00ef01b0  RobloxRibbonMainWindow::parseAndCreateChildren (0x12e0 / 4832 bytes)
 *   - 0x00c2da60  RobloxIDEDoc::doHandleAction                 (0x0caf / 3247 bytes)
 */

#include "mainwindow_types.h"
#include "ui_dispatch_orig_bytes.h"

/* Opaque Qt5 / QtXml / QtitanRibbon value types sized for PE32 i386. */
typedef struct RbxQDomNode {
    uint32_t impl;
} RbxQDomNode;

typedef struct RbxQIcon {
    uint32_t d;
} RbxQIcon;

typedef struct RbxQVariant {
    uint32_t data[4];
} RbxQVariant;

typedef struct RbxQSettings {
    uint32_t d_ptr[2];
} RbxQSettings;

/* Verified globals */
extern uint32_t g_rbx_action_registry;               /* 0x05837f38 */
extern uint32_t g_rbx_qaction_static_meta_object;    /* 0x03510868 Qt5Widgets ?staticMetaObject@QAction@@2UQMetaObject@@B */
extern uint32_t g_rbx_mainwindow_meta_object;        /* 0x04d66540 off_4D66540 */

/* Verified Qt5Core / Qt5Gui / Qt5Widgets / Qt5Xml / QtitanRibbon IAT externs */
extern void *rbx_qobject_sender(const void *obj);                                         /* 0x0350e408 Qt5Core ?sender@QObject@@IBEPAV1@XZ */
extern void rbx_qobject_object_name(const void *obj, RbxQString *out);                    /* 0x0350e4f0 Qt5Core ?objectName@QObject@@QBE?AVQString@@XZ */
extern int rbx_qobject_receivers(const void *obj, const char *signal);                    /* 0x0350dc8c Qt5Core ?receivers@QObject@@IBEHPBD@Z */
extern void rbx_qobject_set_object_name(void *obj, const RbxQString *name);               /* 0x0350e8f0 Qt5Core ?setObjectName@QObject@@QAEXABVQString@@@Z */
extern void *rbx_qt_qfind_child_helper(const void *parent, const RbxQString *name,
                                       const uint32_t *meta, uint32_t options);           /* 0x0350e978 Qt5Core ?qt_qFindChild_helper@@YAPAVQObject@@PBV1@ABVQString@@ABUQMetaObject@@V?$QFlags@W4FindChildOption@Qt@@@@@Z */
extern void *rbx_qmetaobject_cast(const uint32_t *meta, void *obj);                       /* 0x0350e7f4 Qt5Core ?cast@QMetaObject@@QBEPAVQObject@@PAV2@@Z */
extern void rbx_qmeta_tr_dispatch(const uint32_t *meta, RbxQString *out,
                                  const char *src, const char *disambig, int n);          /* 0x0350ec14 Qt5Core ?tr@QMetaObject@@QBE?AVQString@@PBD0H@Z */
extern void rbx_qstring_ctor_empty(RbxQString *out);                                      /* 0x0350ec44 Qt5Core ??0QString@@QAE@XZ */
extern void rbx_qstring_ctor_copy(RbxQString *out, const RbxQString *src);                /* 0x0350ec40 Qt5Core ??0QString@@QAE@ABV0@@Z */
extern void rbx_qstring_dtor(RbxQString *s);                                              /* 0x0350ec3c Qt5Core ??1QString@@QAE@XZ */
extern void *rbx_qstring_from_ascii_helper(const char *s, int len);                       /* 0x0350ec18 Qt5Core ?fromAscii_helper@QString@@CAPAU?$QTypedArrayData@G@@PBDH@Z */
extern void rbx_qstring_to_std_string(const RbxQString *s, RbxStdString *out);            /* 0x0350ec1c Qt5Core ?toStdString@QString@@QBE?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ */
extern uint8_t rbx_qstring_eq(const RbxQString *a, const RbxQString *b);                  /* 0x0350ec28 Qt5Core ??8@YA_NABVQString@@0@Z */
extern int rbx_qstring_index_of(const RbxQString *s, const RbxQString *needle,
                                int from, int case_sensitivity);                          /* 0x0350eb6c Qt5Core ?indexOf@QString@@QBEHABV1@HW4CaseSensitivity@Qt@@@Z */
extern uint8_t rbx_qstring_starts_with(const RbxQString *s, const RbxQString *prefix,
                                       int case_sensitivity);                             /* 0x0350eb64 Qt5Core ?startsWith@QString@@QBE_NABV1@W4CaseSensitivity@Qt@@@Z */
extern uint8_t rbx_qstring_is_null(const RbxQString *s);                                  /* 0x0350e9b8 Qt5Core ?isNull@QString@@QBE_NXZ */
extern void rbx_qstring_mid(const RbxQString *s, RbxQString *out, int pos, int n);        /* 0x0350e3fc Qt5Core ?mid@QString@@QBE?AV1@HH@Z */
extern void rbx_qstring_to_lower(RbxQString *s, RbxQString *out);                         /* 0x0350e310 Qt5Core ?toLower@QString@@QHAE?AV1@XZ */
extern uint32_t rbx_qhash_qstring(const RbxQString *s, uint32_t seed);                    /* 0x0350e9b0 Qt5Core ?qHash@@YAIABVQString@@I@Z */
extern void **rbx_qlistdata_begin(RbxQList *list);                                        /* 0x0350eadc Qt5Core ?begin@QListData@@QBEPAPAXXZ */
extern void **rbx_qlistdata_end(RbxQList *list);                                          /* 0x0350ead8 Qt5Core ?end@QListData@@QBEPAPAXXZ */
extern void rbx_qsettings_ctor(RbxQSettings *s, void *parent);                            /* 0x0350ebac Qt5Core ??0QSettings@@QAE@PAVQObject@@@Z */
extern void rbx_qsettings_dtor(RbxQSettings *s);                                          /* 0x0350eba8 Qt5Core ??1QSettings@@UAE@XZ */
extern uint8_t rbx_qsettings_contains(const RbxQSettings *s, const RbxQString *key);      /* 0x0350e934 Qt5Core ?contains@QSettings@@QBE_NABVQString@@@Z */
extern void rbx_qsettings_value(const RbxQSettings *s, RbxQVariant *out,
                                const RbxQString *key, const RbxQVariant *def);           /* 0x0350eba0 Qt5Core ?value@QSettings@@QBE?AVQVariant@@ABVQString@@ABV2@@Z */
extern void rbx_qvariant_ctor_empty(RbxQVariant *v);                                      /* 0x0350ebf0 Qt5Core ??0QVariant@@QAE@XZ */
extern void rbx_qvariant_dtor(RbxQVariant *v);                                            /* 0x0350ebec Qt5Core ??1QVariant@@QAE@XZ */
extern void rbx_qicon_ctor_empty(RbxQIcon *icon);                                         /* 0x0350f25c Qt5Gui ??0QIcon@@QAE@XZ */
extern void rbx_qicon_dtor(RbxQIcon *icon);                                               /* 0x0350f14c Qt5Gui ??1QIcon@@QAE@XZ */
extern uint8_t rbx_qaction_is_checked(const void *action);                                /* 0x0350fdb0 Qt5Widgets ?isChecked@QAction@@QBE_NXZ */
extern void rbx_qaction_set_text(void *action, const RbxQString *text);                   /* 0x035108d0 Qt5Widgets ?setText@QAction@@QAEXABVQString@@@Z */
extern void rbx_qaction_set_tooltip(void *action, const RbxQString *tip);                 /* 0x0351076c Qt5Widgets ?setToolTip@QAction@@QAEXABVQString@@@Z */
extern void rbx_qaction_set_icon(void *action, const RbxQIcon *icon);                     /* 0x03510778 Qt5Widgets ?setIcon@QAction@@QAEXABVQIcon@@@Z */
extern void *rbx_qaction_menu(const void *action);                                        /* 0x0350f9e0 Qt5Widgets ?menu@QAction@@QBEPAVQMenu@@XZ */
extern void rbx_qtool_button_set_style(void *btn, int style);                             /* 0x035103f0 Qt5Widgets ?setToolButtonStyle@QToolButton@@QAEXW4ToolButtonStyle@Qt@@@Z */

extern void rbx_qdom_first_child_element(const RbxQDomNode *node, RbxQDomNode *out,
                                         const RbxQString *tag);                          /* 0x03511abc Qt5Xml ?firstChildElement@QDomNode@@QBE?AVQDomElement@@ABVQString@@@Z */
extern void rbx_qdom_next_sibling_element(const RbxQDomNode *node, RbxQDomNode *out,
                                          const RbxQString *tag);                         /* 0x03511ab8 Qt5Xml ?nextSiblingElement@QDomNode@@QBE?AVQDomElement@@ABVQString@@@Z */
extern uint8_t rbx_qdom_is_null(const RbxQDomNode *node);                                 /* 0x03511ac0 Qt5Xml ?isNull@QDomNode@@QBE_NXZ */
extern void rbx_qdom_tag_name(const RbxQDomNode *elem, RbxQString *out);                  /* 0x03511a94 Qt5Xml ?tagName@QDomElement@@QBE?AVQString@@XZ */
extern void rbx_qdom_attribute(const RbxQDomNode *elem, RbxQString *out,
                               const RbxQString *name, const RbxQString *def);            /* 0x03511aa0 Qt5Xml ?attribute@QDomElement@@QBE?AVQString@@ABV2@0@Z */
extern void rbx_qdom_elem_dtor(RbxQDomNode *elem);                                        /* 0x03511a9c Qt5Xml ??1QDomElement@@QAE@XZ */

extern void *rbx_qtitan_ribbon_bar(const void *main_window);                              /* 0x03511d1c QtitanRibbon ?ribbonBar@RibbonMainWindow@Qtitan@@QBEPAVRibbonBar@2@XZ */
extern void *rbx_qtitan_quick_access_bar(const void *ribbon_bar);                         /* 0x03511d38 QtitanRibbon ?quickAccessBar@RibbonBar@Qtitan@@QBEPAVRibbonQuickAccessBar@2@XZ */
extern void *rbx_qtitan_system_button(const void *ribbon_bar);                            /* 0x03511d58 QtitanRibbon ?systemButton@RibbonBar@Qtitan@@QBEPAVRibbonSystemButton@2@XZ */
extern void *rbx_qtitan_add_system_button(void *ribbon_bar, const RbxQIcon *icon,
                                          const RbxQString *text);                        /* 0x03511db0 QtitanRibbon ?addSystemButton@RibbonBar@Qtitan@@QAEPAVQAction@@ABVQIcon@@ABVQString@@@Z */
extern void *rbx_qtitan_add_popup_bar_action(void *sys_menu, const RbxQString *text);     /* 0x03511d84 QtitanRibbon ?addPopupBarAction@RibbonSystemMenu@Qtitan@@QAEPAVQAction@@ABVQString@@@Z */
extern void *rbx_qtitan_add_page_recent_file(void *sys_menu, const RbxQString *title);    /* 0x03511d88 QtitanRibbon ?addPageRecentFile@RibbonSystemMenu@Qtitan@@QAEPAVRibbonPageSystemRecentFileList@2@ABVQString@@@Z */
extern void rbx_qtitan_recent_file_set_size(void *recent_list, int size);                 /* 0x03511d8c QtitanRibbon ?setSize@RibbonPageSystemRecentFileList@Qtitan@@QAEXH@Z */
extern void *rbx_qtitan_add_menu(void *ribbon_bar, const RbxQString *title);              /* 0x03511da4 QtitanRibbon ?addMenu@RibbonBar@Qtitan@@QAEPAVQMenu@@ABVQString@@@Z */
extern void *rbx_qtitan_add_action(void *ribbon_bar, void *action, int style);            /* 0x03511dac QtitanRibbon ?addAction@RibbonBar@Qtitan@@QAEPAVQAction@@PAV3@W4ToolButtonStyle@Qt@@@Z */
extern void *rbx_qtitan_qab_customize_button(const void *qab);                            /* 0x03511e4c QtitanRibbon ?actionCustomizeButton@RibbonQuickAccessBar@Qtitan@@QBEPAVQAction@@XZ */

/* Verified internal RobloxStudioBeta.exe helpers */
extern int rbx_check_common_slot_guard(void);                                             /* 0x02d686f7 unk_2D686F7 */
extern void rbx_common_slot_pre_dispatch(RobloxMainWindow *self, const RbxQString *name); /* 0x00ed4d30 unk_ED4D30 */
extern uint8_t rbx_common_slot_emit_signal(RobloxMainWindow *self, RbxQString name);      /* 0x02d7e000 unk_2D7E000 */
extern void *rbx_doc_mgr_get(void);                                                       /* 0x00c4f8e0 sub_C4F8E0 */
extern void *rbx_dock_mgr_get(void);                                                      /* 0x0087a810 unk_87A810 */
extern RbxQList *rbx_dock_mgr_action_names(void *dock_mgr);                               /* 0x00da1f00 unk_DA1F00 */
extern uint8_t rbx_dock_mgr_dispatch_action(void *dock_mgr, const RbxQString *name);      /* 0x00da9960 unk_DA9960 */
extern void rbx_qstring_release_arg(RbxQString *s);                                       /* 0x007a8950 unk_7A8950 */
extern void *rbx_ui_mgr_get(void);                                                        /* 0x00c08050 unk_C08050 */
extern void rbx_ui_mgr_post_dispatch(void *ui_mgr);                                       /* 0x00c0cba0 unk_C0CBA0 */
extern void *rbx_action_registry_find(void *registry, const char *ptr, uint32_t len);     /* 0x00f11f40 sub_F11F40 */
extern void rbx_operator_delete_sized(void *ptr, uint32_t size);                          /* 0x02d355b0 unk_2D355B0 */
extern void rbx_ribbon_setup_system_icon(RobloxMainWindow *self, RbxQIcon *icon);         /* 0x00eecab0 unk_EECAB0 */
extern void rbx_ribbon_setup_tooltip(void *obj, const RbxQString *tip);                   /* 0x00eecc70 unk_EECC70 */
extern void rbx_ribbon_build_tab_group(RobloxMainWindow *self, const RbxQDomNode *elem);  /* 0x00ef4f10 sub_EF4F10 */
extern void rbx_ribbon_build_tab_page(RobloxMainWindow *self, const RbxQDomNode *elem);   /* 0x00ef4bf0 sub_EF4BF0 */
extern void rbx_ribbon_build_control(RobloxMainWindow *self, const RbxQDomNode *elem);    /* 0x00ef14a0 sub_EF14A0 */
extern void rbx_ribbon_build_button(RobloxMainWindow *self, const RbxQDomNode *elem);     /* 0x00ef2850 sub_EF2850 */
extern void rbx_ribbon_add_qab_entry(void *qab, const RbxQDomNode *elem);                 /* 0x00eef170 sub_EEF170 */
extern void rbx_ribbon_load_qab_defaults(void *qab, const RbxQDomNode *elem);             /* 0x00eef010 sub_EEF010 */
extern void *rbx_ide_doc_get_action_ctx(void);                                            /* 0x00c02ae0 unk_C02AE0 */
extern void *rbx_ide_doc_hash_lookup(void *table, const RbxQString *key, uint32_t hash);  /* 0x0087fe90 unk_87FE90 */
extern uint8_t rbx_ide_doc_dispatch_named(RobloxIDEDoc *self, const RbxQString *action);  /* 0x00c2fb90 sub_C2FB90 */

typedef uint8_t (RBX_THISCALL *rbx_doc_action_vfn_t)(void *self, const RbxQString *action_name);

/* Forward declarations for mutual/recursive dispatch. */
uint8_t rbx_main_window_common_slot_dispatch(RobloxMainWindow *self, RbxQString action_name);
void RBX_THISCALL rbx_ribbon_main_window_parse_and_create_children(
    RobloxMainWindow *self,
    const RbxQDomNode *parent_elem,
    void *parent_widget);

/*
 * 0x00ebea10 - RobloxMainWindow::commonSlot (0x00b0 / 176 bytes)
 *
 * Slot connected to ribbon and menu QActions. Fetches QObject::sender(),
 * guards against shutdown (0x02d686f7), runs pre-dispatch (0x00ed4d30),
 * and forwards sender->objectName() into commonSlot_dispatch (0x00ebeac0).
 */
void RBX_THISCALL rbx_main_window_common_slot(RobloxMainWindow *self, int unused_checked)
{
    (void)unused_checked;

    void *sender = rbx_qobject_sender(self);
    if (sender == NULL) {
        return;
    }

    if (rbx_check_common_slot_guard() != 0) {
        return;
    }

    RbxQString pre_name;
    rbx_qobject_object_name(sender, &pre_name);
    rbx_common_slot_pre_dispatch(self, &pre_name);
    rbx_qstring_dtor(&pre_name);

    RbxQString action_name;
    rbx_qobject_object_name(sender, &action_name);
    (void)rbx_main_window_common_slot_dispatch(self, action_name);
}

/*
 * 0x00ebeac0 - RobloxMainWindow::commonSlot_dispatch (0x0114 / 276 bytes)
 *
 * Routes an action name through:
 *   1. MainWindow signal receivers (0x02d7e000)
 *   2. Active doc from doc manager (+0x28 vtbl+0x08 -> vtbl+0x50)
 *   3. Dock manager registered action list (0x00da1f00 -> 0x00da9960)
 *   4. Fallback doc slot (+0x50 + 0x08 -> vtbl+0x50)
 *   5. UI manager post-dispatch refresh (0x00c08050 -> 0x00c0cba0)
 */
uint8_t rbx_main_window_common_slot_dispatch(RobloxMainWindow *self, RbxQString action_name)
{
    uint8_t handled = 0u;

    if (rbx_qobject_receivers(self, "") > 0) {
        RbxQString copy;
        rbx_qstring_ctor_copy(&copy, &action_name);
        handled = rbx_common_slot_emit_signal(self, copy);
    }

    if (handled == 0u) {
        void *doc_mgr = rbx_doc_mgr_get();
        void *doc_slot = (uint8_t *)doc_mgr + 40;
        void **slot_vtbl = *(void ***)doc_slot;
        typedef void *(RBX_THISCALL *get_doc_fn)(void *);
        void *active_doc = ((get_doc_fn)slot_vtbl[8 / 4])(doc_slot);

        if (active_doc != NULL) {
            void **doc_vtbl = *(void ***)active_doc;
            handled = ((rbx_doc_action_vfn_t)doc_vtbl[80 / 4])(active_doc, &action_name);
        }

        if (handled == 0u) {
            void *dock_mgr = rbx_dock_mgr_get();
            RbxQList *names = rbx_dock_mgr_action_names(dock_mgr);
            void **it = rbx_qlistdata_begin(names);
            void **end = rbx_qlistdata_end(names);

            while (it != end) {
                if (rbx_qstring_eq((const RbxQString *)it, &action_name) != 0u) {
                    break;
                }
                ++it;
            }

            rbx_qstring_release_arg(&action_name);

            if (it != end) {
                handled = rbx_dock_mgr_dispatch_action(dock_mgr, &action_name);
            } else {
                uint8_t *fallback_base = *(uint8_t **)((uint8_t *)rbx_doc_mgr_get() + 80);
                void *fallback_doc = (fallback_base != NULL) ? (fallback_base + 8) : NULL;
                if (fallback_doc != NULL) {
                    void **fb_vtbl = *(void ***)fallback_doc;
                    handled = ((rbx_doc_action_vfn_t)fb_vtbl[80 / 4])(fallback_doc, &action_name);
                }
            }
        }
    }

    void *ui_mgr = rbx_ui_mgr_get();
    rbx_ui_mgr_post_dispatch(ui_mgr);
    return handled;
}

/*
 * 0x00ec2130 - RobloxMainWindow::findActionByName (0x00db / 219 bytes)
 *
 * Queries the fast action registry singleton at 0x05837f38 first (via
 * 0x00f11f40 on UTF-8 std::string view), and falls back to Qt's
 * qt_qFindChild_helper searching for QAction children recursively (option 1).
 */
void *RBX_THISCALL rbx_main_window_find_action_by_name(RobloxMainWindow *self,
                                                       const RbxQString *name)
{
    uint32_t registry = g_rbx_action_registry;
    if (registry != 0u) {
        RbxStdString utf8;
        rbx_qstring_to_std_string(name, &utf8);
        const char *ptr = (utf8.cap < 16u)
                              ? utf8.storage.buf
                              : (const char *)(uintptr_t)utf8.storage.ptr;
        void *found = rbx_action_registry_find((void *)(uintptr_t)registry, ptr, utf8.size);

        if (utf8.cap >= 16u) {
            rbx_operator_delete_sized((void *)(uintptr_t)utf8.storage.ptr, utf8.cap + 1u);
        }
        if (found != NULL) {
            return found;
        }
    }

    return rbx_qt_qfind_child_helper(self, name, &g_rbx_qaction_static_meta_object, 1u);
}

/*
 * 0x00ef5e60 - RobloxRibbonMainWindow::createSystemButtonAndPopup (0x064e / 1614 bytes)
 *
 * Creates the Qtitan RibbonSystemButton ("File") on the RibbonBar, configures
 * its icon/tooltip/theme, attaches the RibbonSystemMenu popup bar actions,
 * populates the recent-file list, and recursively parses child XML elements
 * via parseAndCreateChildren (0x00ef01b0).
 */
void RBX_THISCALL rbx_ribbon_main_window_create_system_button_and_popup(
    RobloxMainWindow *self,
    const RbxQDomNode *xml_root)
{
    RbxQString tag_sys;
    tag_sys.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("SystemMenu", -1);
    RbxQDomNode sys_elem;
    rbx_qdom_first_child_element(xml_root, &sys_elem, &tag_sys);
    rbx_qstring_dtor(&tag_sys);

    if (rbx_qdom_is_null(&sys_elem) != 0u) {
        rbx_qdom_elem_dtor(&sys_elem);
        return;
    }

    void *ribbon_bar = rbx_qtitan_ribbon_bar(self);
    RbxQIcon icon;
    rbx_qicon_ctor_empty(&icon);
    rbx_ribbon_setup_system_icon(self, &icon);

    RbxQString file_label;
    rbx_qmeta_tr_dispatch(&g_rbx_mainwindow_meta_object, &file_label,
                          "Studio.App.RBXMainWindow.File", NULL, -1);
    void *sys_action = rbx_qtitan_add_system_button(ribbon_bar, &icon, &file_label);
    void *sys_btn = rbx_qtitan_system_button(ribbon_bar);
    rbx_qtool_button_set_style(sys_btn, 0);
    rbx_ribbon_setup_tooltip(sys_action, &file_label);

    void *sys_menu = rbx_qaction_menu(sys_action);
    if (sys_menu != NULL) {
        RbxQString recent_title;
        rbx_qmeta_tr_dispatch(&g_rbx_mainwindow_meta_object, &recent_title,
                              "Studio.App.RBXMainWindow.RecentFiles", NULL, -1);
        void *recent_page = rbx_qtitan_add_page_recent_file(sys_menu, &recent_title);
        if (recent_page != NULL) {
            rbx_qtitan_recent_file_set_size(recent_page, 10);
        }
        rbx_qstring_dtor(&recent_title);

        RbxQString opt_label;
        rbx_qmeta_tr_dispatch(&g_rbx_mainwindow_meta_object, &opt_label,
                              "Studio.App.RBXMainWindow.Options", NULL, -1);
        (void)rbx_qtitan_add_popup_bar_action(sys_menu, &opt_label);
        rbx_qstring_dtor(&opt_label);

        rbx_ribbon_main_window_parse_and_create_children(self, &sys_elem, sys_menu);
    }

    rbx_qstring_dtor(&file_label);
    rbx_qicon_dtor(&icon);
    rbx_qdom_elem_dtor(&sys_elem);
}

/*
 * 0x00ef42f0 - RobloxRibbonMainWindow::createRibbonBar_tabs (0x08f3 / 2291 bytes)
 *
 * Iterates tab/page definitions under the Ribbon XML element, instantiating
 * menus, tab groups, and action entries on the Qtitan RibbonBar.
 */
void RBX_THISCALL rbx_ribbon_main_window_create_ribbon_bar_tabs(
    RobloxMainWindow *self,
    const RbxQDomNode *xml_root)
{
    void *ribbon_bar = rbx_qtitan_ribbon_bar(self);

    RbxQString tag_tabs;
    tag_tabs.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("TabGroup", -1);
    RbxQDomNode elem;
    rbx_qdom_first_child_element(xml_root, &elem, &tag_tabs);

    while (rbx_qdom_is_null(&elem) == 0u) {
        rbx_ribbon_build_tab_group(self, &elem);

        RbxQString tag_page;
        tag_page.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("RibbonTab", -1);
        RbxQDomNode page;
        rbx_qdom_first_child_element(&elem, &page, &tag_page);
        while (rbx_qdom_is_null(&page) == 0u) {
            rbx_ribbon_build_tab_page(self, &page);
            RbxQDomNode next_page;
            rbx_qdom_next_sibling_element(&page, &next_page, &tag_page);
            rbx_qdom_elem_dtor(&page);
            page = next_page;
        }
        rbx_qstring_dtor(&tag_page);

        RbxQDomNode next_elem;
        rbx_qdom_next_sibling_element(&elem, &next_elem, &tag_tabs);
        rbx_qdom_elem_dtor(&elem);
        elem = next_elem;
    }

    (void)ribbon_bar;
    rbx_qstring_dtor(&tag_tabs);
}

/*
 * 0x00ef3750 - RobloxRibbonMainWindow::createQuickAccessBar (0x0566 / 1382 bytes)
 *
 * Configures the Qtitan RibbonQuickAccessBar, localizes its customize button,
 * reads persisted visibility/order entries from QSettings, and populates
 * quick-access actions from the XML definition.
 */
void RBX_THISCALL rbx_ribbon_main_window_create_quick_access_bar(
    RobloxMainWindow *self,
    const RbxQDomNode *xml_root)
{
    void *ribbon_bar = rbx_qtitan_ribbon_bar(self);
    void *qab = rbx_qtitan_quick_access_bar(ribbon_bar);
    if (qab == NULL) {
        return;
    }

    void *customize_btn = rbx_qtitan_qab_customize_button(qab);
    if (customize_btn != NULL) {
        RbxQString tip;
        rbx_qmeta_tr_dispatch(&g_rbx_mainwindow_meta_object, &tip,
                              "Studio.App.RBXMainWindow.CustomizeQuickAccess", NULL, -1);
        rbx_qaction_set_tooltip(customize_btn, &tip);
        rbx_qobject_set_object_name(customize_btn, &tip);
        rbx_qstring_dtor(&tip);
    }

    RbxQSettings settings;
    rbx_qsettings_ctor(&settings, self);

    RbxQString qab_key;
    qab_key.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("QuickAccessBar", -1);
    if (rbx_qsettings_contains(&settings, &qab_key) != 0u) {
        RbxQVariant def_val;
        RbxQVariant saved_val;
        rbx_qvariant_ctor_empty(&def_val);
        rbx_qsettings_value(&settings, &saved_val, &qab_key, &def_val);
        rbx_qvariant_dtor(&saved_val);
        rbx_qvariant_dtor(&def_val);
        rbx_ribbon_load_qab_defaults(qab, xml_root);
    } else {
        rbx_ribbon_add_qab_entry(qab, xml_root);
    }

    rbx_qstring_dtor(&qab_key);
    rbx_qsettings_dtor(&settings);
}

/*
 * 0x00ef01b0 - RobloxRibbonMainWindow::parseAndCreateChildren (0x12e0 / 4832 bytes)
 *
 * Recursively walks child QDomElements under a ribbon container node,
 * lowercasing each element tag name and dispatching Menu/Group/Button/Action
 * builders against the parent Qtitan container.
 */
void RBX_THISCALL rbx_ribbon_main_window_parse_and_create_children(
    RobloxMainWindow *self,
    const RbxQDomNode *parent_elem,
    void *parent_widget)
{
    (void)parent_widget;

    RbxQString empty_tag;
    rbx_qstring_ctor_empty(&empty_tag);
    RbxQDomNode child;
    rbx_qdom_first_child_element(parent_elem, &child, &empty_tag);

    RbxQString tag_action;
    RbxQString tag_menu;
    RbxQString tag_group;
    tag_action.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("action", -1);
    tag_menu.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("menu", -1);
    tag_group.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("group", -1);

    while (rbx_qdom_is_null(&child) == 0u) {
        RbxQString raw_tag;
        RbxQString low_tag;
        rbx_qdom_tag_name(&child, &raw_tag);
        rbx_qstring_to_lower(&raw_tag, &low_tag);

        if (rbx_qstring_eq(&low_tag, &tag_action) != 0u) {
            rbx_ribbon_build_control(self, &child);
        } else if (rbx_qstring_eq(&low_tag, &tag_menu) != 0u) {
            rbx_ribbon_build_button(self, &child);
        } else if (rbx_qstring_eq(&low_tag, &tag_group) != 0u) {
            rbx_ribbon_build_tab_group(self, &child);
        } else {
            rbx_ribbon_main_window_parse_and_create_children(self, &child, parent_widget);
        }

        rbx_qstring_dtor(&low_tag);
        rbx_qstring_dtor(&raw_tag);

        RbxQDomNode next_child;
        rbx_qdom_next_sibling_element(&child, &next_child, &empty_tag);
        rbx_qdom_elem_dtor(&child);
        child = next_child;
    }

    rbx_qstring_dtor(&tag_group);
    rbx_qstring_dtor(&tag_menu);
    rbx_qstring_dtor(&tag_action);
    rbx_qstring_dtor(&empty_tag);
}

/*
 * 0x00c2da60 - RobloxIDEDoc::doHandleAction (0x0caf / 3247 bytes)
 *
 * Central action dispatcher for an open IDE document: checks the active
 * service gate (0x00c02ae0, vtbl+0x2c), hashes action_name with qHash
 * (0x0350e9b0) to consult the lazy static action table (0x05b3ce9c via
 * 0x0087fe90), and falls back to named command dispatch (0x00c2fb90).
 */
uint8_t RBX_THISCALL rbx_ide_doc_do_handle_action(RobloxIDEDoc *self,
                                                  const RbxQString *action_name)
{
    void *ctx = rbx_ide_doc_get_action_ctx();
    if (ctx != NULL) {
        void **vtbl = *(void ***)ctx;
        typedef uint8_t (RBX_THISCALL *is_enabled_fn)(void *);
        if (((is_enabled_fn)vtbl[0x2c / 4])(ctx) != 0u) {
            RbxQString prefix;
            prefix.d = (uint32_t)(uintptr_t)rbx_qstring_from_ascii_helper("Action", -1);
            int idx = rbx_qstring_index_of(action_name, &prefix, 0, 1);
            rbx_qstring_dtor(&prefix);
            if (idx != -1) {
                return rbx_ide_doc_dispatch_named(self, action_name);
            }
        }
    }

    uint32_t hash = rbx_qhash_qstring(action_name, 0u);
    void *entry = rbx_ide_doc_hash_lookup((void *)(uintptr_t)0x05b3ce9cu, action_name, hash);
    if (entry != NULL) {
        return rbx_ide_doc_dispatch_named(self, action_name);
    }

    return 0u;
}
