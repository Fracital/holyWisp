/*
 * Reorganized C11 source for RobloxStudioBeta.exe Ribbon bar setup:
 *   - 0x00ef6de0  RobloxRibbonMainWindow::createRibbonBar
 */

#include "mainwindow_types.h"

/* External runtime / Qt5 / QtitanRibbon symbols referenced by original binary. */
extern void rbx_resolve_ribbon_xml_path(RbxQString *out, const char *filename); /* 0x014cc140 + 0x02b3f330 */
extern int rbx_qfile_open_readonly(const RbxQString *path, void **out_file);           /* 0x0350e4a0 QFile::QFile + 0x0350e490 QFile::open */
extern void rbx_qfile_close(void *file);                                               /* 0x0350e49c QFile::~QFile */
extern int rbx_xml_load_root_tag(void *file, const char *doc_name, char *tag_out, size_t tag_cap); /* 0x03511ab4 QDomDocument::QDomDocument + 0x03511a98 setContent + 0x03511aac documentElement + 0x03511a94 tagName + 0x03511a9c ~QDomElement + 0x03511ab0 ~QDomDocument */
extern int rbx_str_eq(const char *a, const char *b);                                   /* 0x0350ec28 Qt5Core ??8@YA_NABVQString@@0@Z */
extern void rbx_throw_runtime_error(const char *msg);                           /* 0x02d3b390 + 0x02d686cd */
extern void rbx_qstring_destroy(RbxQString *s);                                        /* 0x0350ec3c Qt5Core ??1QString@@QAE@XZ */

extern void rbx_register_child_actions(RobloxMainWindow *self);                        /* 0x0350dfe4 qt_qFindChildren_helper + 0x0350e9a8 size + 0x0350e9a0 at + 0x035104d4 QWidget::addAction + 0x0350eae0 dispose */
extern void rbx_ribbon_build_system_menu(RobloxMainWindow *self);               /* 0x00ef5e60 */
extern void rbx_ribbon_build_tabs(RobloxMainWindow *self);                      /* 0x00ef42f0 */
extern void rbx_ribbon_build_quick_access(RobloxMainWindow *self);              /* 0x00ef3750 */
extern uint32_t rbx_ribbon_bar_get(RobloxMainWindow *self);                            /* 0x03511d1c QtitanRibbon ?ribbonBar@RibbonMainWindow@Qtitan@@QBEPAVRibbonBar@2@XZ */
extern uint32_t rbx_ribbon_bar_system_button(uint32_t ribbon_bar);                     /* 0x03511d58 QtitanRibbon ?systemButton@RibbonBar@Qtitan@@QBEPAVRibbonSystemButton@2@XZ */
extern void rbx_tool_button_set_style(uint32_t tool_btn, int style);                   /* 0x035103f0 Qt5Widgets ?setToolButtonStyle@QToolButton@@QAEXW4ToolButtonStyle@Qt@@@Z */
extern uint32_t rbx_ribbon_controller_new(uint32_t ribbon_bar);                 /* 0x00f00780 */
extern void rbx_ribbon_connect_minimize_signal(RobloxMainWindow *self, int use_alt);   /* 0x0350ebf4 QObject::connectImpl + 0x008c2910 slot + 0x0350ec10 ~Connection */
extern uint32_t rbx_ribbon_handler_new(uint32_t ribbon_bar, RobloxMainWindow *self); /* 0x02e62cf0 */

extern uint8_t g_rbx_ribbon_signal_alt; /* 0x0583106c */

/*
 * 0x00ef6de0 - RobloxRibbonMainWindow::createRibbonBar (1152 bytes)
 *
 * Guarded by self->ribbon_created (+0x0490). Loads "RobloxStudioRibbon.xml",
 * validates that the root element is "MainWindow", registers child QActions,
 * builds system menu, tabs, and quick-access toolbar, styles the system button,
 * connects ribbon minimize/state signals, allocates the 24-byte ribbon_handler
 * stored at +0x0494, and sets ribbon_created = 1.
 */
void rbx_ribbon_main_window_create_ribbon_bar(RobloxMainWindow *self)
{
    if (self->ribbon_created != 0u) {
        return;
    }

    RbxQString xml_path;
    rbx_resolve_ribbon_xml_path(&xml_path, "RobloxStudioRibbon.xml");

    void *xml_file = NULL;
    if (!rbx_qfile_open_readonly(&xml_path, &xml_file)) {
        rbx_qstring_destroy(&xml_path);
        rbx_throw_runtime_error("Failed to open configuration XML file.");
        return;
    }

    char root_tag[64];
    if (!rbx_xml_load_root_tag(xml_file, "appRibbonBar", root_tag, sizeof(root_tag))) {
        rbx_qfile_close(xml_file);
        rbx_qstring_destroy(&xml_path);
        rbx_throw_runtime_error("Failed to parse configuration XML file.");
        return;
    }

    if (!rbx_str_eq(root_tag, "MainWindow")) {
        rbx_qfile_close(xml_file);
        rbx_qstring_destroy(&xml_path);
        rbx_throw_runtime_error(
            "Failed to parse configuration XML file.  File must start with MainWindow element!");
        return;
    }

    rbx_register_child_actions(self);
    rbx_ribbon_build_system_menu(self);
    rbx_ribbon_build_tabs(self);
    rbx_ribbon_build_quick_access(self);

    uint32_t ribbon_bar = rbx_ribbon_bar_get(self);
    uint32_t sys_btn = rbx_ribbon_bar_system_button(ribbon_bar);
    rbx_tool_button_set_style(sys_btn, 0);

    (void)rbx_ribbon_controller_new(ribbon_bar);
    rbx_ribbon_connect_minimize_signal(self, g_rbx_ribbon_signal_alt != 0u);

    self->ribbon_handler = rbx_ribbon_handler_new(ribbon_bar, self);
    self->ribbon_created = 1u;

    rbx_qfile_close(xml_file);
    rbx_qstring_destroy(&xml_path);
}
