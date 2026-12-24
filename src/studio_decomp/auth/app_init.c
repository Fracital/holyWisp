/*
 * Reconstructed C11 source for RobloxStudioBeta.exe global font init and
 * StudioEmbeddedAuthorizationDialog constructor.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_app_init_default_font            : 0x00bfe2a0 .. 0x00bfe4f7 (599 bytes)
 *     - Source Sans Pro 9pt QFont ctor at 0x00bfe38e .. 0x00bfe39b
 *   rbx_studio_embedded_auth_dialog_ctor : 0x00908dc0 .. 0x0090910a (842 bytes)
 *     - 500x614 minimum dialog size formula at 0x00908ee3 .. 0x00908f42
 */
#include "auth_types.h"

/* External symbols in RobloxStudioBeta.exe / Qt5Core / Qt5Gui / Qt5Widgets. */
extern uint16_t g_flog_output_channel;         /* 0x05881904 */
extern uint16_t g_flog_error_channel;          /* 0x05881908 */
extern uint32_t g_auth_dlg_meta_object;        /* 0x05888f68 */
extern int32_t g_dialog_load_timeout_ms;       /* 0x05831f2c */
extern uint32_t g_qtimer_static_meta_object;   /* 0x0350e8f8 */

extern void *rbx_operator_new(uint32_t size);                                /* 0x02d35500 */
extern void rbx_assert_fail(const char *tag, const char *msg);               /* 0x02d365f0 */
extern void rbx_flog_fmt(uint32_t chan, uint32_t level, const char *fmt,
                         uint32_t fmt_len, uint32_t arg_desc, uint32_t flags,
                         const void *args);                                  /* 0x02d37e90 */
extern rbx_qstring_t *rbx_get_default_font_family(rbx_qstring_t *out,
                                                  const rbx_qlocale_t *loc); /* 0x00bfc860 */
extern void rbx_apply_global_font_size(void *self, const rbx_qstring_t *fam,
                                       int32_t point_size);                  /* 0x00bfe500 */
extern void rbx_auth_dlg_base_ctor(rbx_studio_embedded_auth_dialog_t *self); /* 0x012d5db0 */
extern void rbx_auth_dlg_init_webview(rbx_studio_embedded_auth_dialog_t *self,
                                      const char *name, uint32_t name_len,
                                      uint32_t arg3);                        /* 0x0090a3a0 */
extern void rbx_auth_dlg_setup_signals(rbx_studio_embedded_auth_dialog_t *self); /* 0x00909c00 */

/* Qt5 imports (verified PE32 IAT VAs in RobloxStudioBeta.exe) */
extern int32_t qt_qlocale_script(const rbx_qlocale_t *loc);                                    /* 0x0350e078 Qt5Core ?script@QLocale@@QBE?AW4Script@1@XZ */
extern int32_t qt_qlocale_language(const rbx_qlocale_t *loc);                                  /* 0x0350e07c Qt5Core ?language@QLocale@@QBE?AW4Language@1@XZ */
extern rbx_qstring_t *qt_qlocale_script_to_string(rbx_qstring_t *out, int32_t script);         /* 0x0350e06c Qt5Core ?scriptToString@QLocale@@SA?AVQString@@W4Script@1@@Z */
extern rbx_qstring_t *qt_qlocale_language_to_string(rbx_qstring_t *out, int32_t lang);         /* 0x0350e070 Qt5Core ?languageToString@QLocale@@SA?AVQString@@W4Language@1@@Z */
extern void qt_qstring_dtor(rbx_qstring_t *s);                                                 /* 0x0350ec3c Qt5Core ??1QString@@QAE@XZ */
extern uint8_t qt_qstring_equals(const rbx_qstring_t *a, const rbx_qstring_t *b);              /* 0x0350ec28 Qt5Core ??8@YA_NABVQString@@0@Z */
extern void qt_qfont_ctor(rbx_qfont_t *font, const rbx_qstring_t *family,
                          int32_t point_size, int32_t weight, uint8_t italic);                 /* 0x0350f658 Qt5Gui ??0QFont@@QAE@ABVQString@@HH_N@Z */
extern rbx_qstring_t *qt_qfont_family(const rbx_qfont_t *font, rbx_qstring_t *out);            /* 0x0350f35c Qt5Gui ?family@QFont@@QBE?AVQString@@XZ */
extern int32_t qt_qfont_point_size(const rbx_qfont_t *font);                                   /* 0x0350f280 Qt5Gui ?pointSize@QFont@@QBEHXZ */
extern int32_t qt_qfont_weight(const rbx_qfont_t *font);                                       /* 0x0350f3ac Qt5Gui ?weight@QFont@@QBEHXZ */
extern int32_t qt_qfont_style(const rbx_qfont_t *font);                                        /* 0x0350f65c Qt5Gui ?style@QFont@@QBE?AW4Style@1@XZ */
extern void qt_qfont_dtor(rbx_qfont_t *font);                                                  /* 0x0350f1c4 Qt5Gui ??1QFont@@QAE@XZ */
extern void qt_qapplication_set_font(const rbx_qfont_t *font, const char *class_name);         /* 0x0350fae0 Qt5Widgets ?setFont@QApplication@@SAXABVQFont@@PBD@Z */
extern rbx_qstring_t *qt_qmetaobject_tr(uint32_t meta, rbx_qstring_t *out,
                                        const char *src, const char *disambig, int32_t n);     /* 0x0350ec14 Qt5Core ?tr@QMetaObject@@QBE?AVQString@@PBD0H@Z */
extern void qt_qdialog_ctor(void *dlg, void *parent, uint32_t flags);                          /* 0x0351084c Qt5Widgets ??0QDialog@@QAE@PAVQWidget@@V?$QFlags@W4WindowType@Qt@@@@@Z */
extern void qt_qdialog_set_modal(void *dlg, uint8_t modal);                                    /* 0x03510f84 Qt5Widgets ?setModal@QDialog@@QAEX_N@Z */
extern void qt_qwidget_set_window_modality(void *w, int32_t modality);                         /* 0x03510858 Qt5Widgets ?setWindowModality@QWidget@@QAEXW4WindowModality@Qt@@@Z */
extern void qt_qwidget_set_attribute(void *w, int32_t attr, uint8_t on);                       /* 0x035113b8 Qt5Widgets ?setAttribute@QWidget@@QAEXW4WidgetAttribute@Qt@@_N@Z */
extern void qt_qwidget_set_window_title(void *w, const rbx_qstring_t *title);                  /* 0x03510f78 Qt5Widgets ?setWindowTitle@QWidget@@QAEXABVQString@@@Z */
extern rbx_qsize_t *qt_qwidget_size(void *w, rbx_qsize_t *out);                                /* 0x03510854 Qt5Widgets ?size@QWidget@@QBE?AVQSize@@XZ */
extern int32_t qt_qsize_height(const rbx_qsize_t *sz);                                         /* 0x0350e8e8 Qt5Core ?height@QSize@@QBEHXZ */
extern void qt_qsize_ctor(rbx_qsize_t *sz, int32_t w, int32_t h);                              /* 0x0350ebb8 Qt5Core ??0QSize@@QAE@HH@Z */
extern void qt_qwidget_set_fixed_size(void *w, const rbx_qsize_t *sz);                         /* 0x03510850 Qt5Widgets ?setFixedSize@QWidget@@QAEXABVQSize@@@Z */
extern void qt_qvboxlayout_ctor(void *layout, void *parent);                                   /* 0x03510a44 Qt5Widgets ??0QVBoxLayout@@QAE@PAVQWidget@@@Z */
extern void qt_qboxlayout_set_spacing(void *layout, int32_t spacing);                          /* 0x035111d0 Qt5Widgets ?setSpacing@QBoxLayout@@QAEXH@Z */
extern void qt_qlayout_set_contents_margins(void *layout, const rbx_qmargins_t *margins);      /* 0x03510848 Qt5Widgets ?setContentsMargins@QLayout@@QAEXABVQMargins@@@Z */
extern void qt_qwidget_set_layout(void *w, void *layout);                                      /* 0x0351128c Qt5Widgets ?setLayout@QWidget@@QAEXPAVQLayout@@@Z */
extern void qt_qtimer_ctor(void *timer, void *parent);                                         /* 0x0350e920 Qt5Core ??0QTimer@@QAE@PAVQObject@@@Z */
extern void qt_qtimer_set_interval(void *timer, int32_t msec);                                 /* 0x0350e918 Qt5Core ?setInterval@QTimer@@QAEXH@Z */
extern void qt_qobject_ctor(void *obj, void *parent);                                          /* 0x0350e970 Qt5Core ??0QObject@@QAE@PAV0@@Z */
extern void qt_qobject_connect_impl(void *out_conn, void *sender, void **signal,
                                    void *receiver, void **slot, void *slot_obj,
                                    int32_t type, const int32_t *types,
                                    const uint32_t *meta);                                     /* 0x0350ebf4 Qt5Core ?connectImpl@QObject@@CA?AVConnection@QMetaObject@@PBV1@PAPAX01PAVQSlotObjectBase@QtPrivate@@W4ConnectionType@Qt@@PBHPBU3@@Z */
extern void qt_qmetaobject_connection_dtor(void *conn);                                        /* 0x0350ec10 Qt5Core ??1Connection@QMetaObject@@QAE@XZ */

/*
 * VA 0x00bfe2a0 .. 0x00bfe4f7 (599 bytes)
 * Initializes the default application font (9pt, weight 50 / QFont::Normal,
 * non-italic) for the supplied QLocale, logs fallback errors if Qt substituted
 * a different font family, and applies the global font size.
 * The 0x00bfe38e site constructs QFont(family, 9, 50, false).
 */
void rbx_app_init_default_font(void *self, const rbx_qlocale_t *locale) {
    rbx_qstring_t family;
    rbx_get_default_font_family(&family, locale);

    int32_t script = qt_qlocale_script(locale);
    int32_t lang = qt_qlocale_language(locale);

    if ((g_flog_output_channel & 0xffu) != 0) {
        rbx_qstring_t script_s;
        rbx_qstring_t lang_s;
        qt_qlocale_script_to_string(&script_s, script);
        qt_qlocale_language_to_string(&lang_s, lang);
        struct {
            const rbx_qstring_t *family;
            uint32_t fmt_a;
            const rbx_qstring_t *lang;
            uint32_t fmt_b;
            const rbx_qstring_t *script;
            uint32_t fmt_c;
        } args = {
            &family, 0x00789490u, &lang_s, 0x00789490u, &script_s, 0x00789490u,
        };
        static const char fmt[] =
            "[FLog::Output] Setting Default Font: '{}' - Language: {} - Script: {}";
        rbx_flog_fmt((uint32_t)g_flog_output_channel, 3u, fmt, 0x45u, 0x0fffu, 0u, &args);
        qt_qstring_dtor(&lang_s);
        qt_qstring_dtor(&script_s);
    }

    /* VA 0x00bfe38e: QFont(family, 9, 50, false) */
    rbx_qfont_t font;
    qt_qfont_ctor(&font, &family, 9, 50, 0u);

    rbx_qstring_t resolved_family;
    qt_qfont_family(&font, &resolved_family);
    uint8_t matched = qt_qstring_equals(&resolved_family, &family);
    qt_qstring_dtor(&resolved_family);

    if (matched == 0 && (g_flog_error_channel & 0xffu) != 0) {
        rbx_qstring_t fallback;
        qt_qfont_family(&font, &fallback);
        struct {
            const rbx_qstring_t *name;
            uint32_t fmt_fn;
        } args = {&fallback, 0x00789490u};
        static const char fmt[] =
            "[FLog::Error] Setting Default Font Failed. Fallback Font is: {}";
        rbx_flog_fmt((uint32_t)g_flog_error_channel, 3u, fmt, 0x3fu, 0x0fu, 0u, &args);
        qt_qstring_dtor(&fallback);
    }

    if ((g_flog_output_channel & 0xffu) != 0) {
        int32_t pt = qt_qfont_point_size(&font);
        int32_t wt = qt_qfont_weight(&font);
        int32_t st = qt_qfont_style(&font);
        struct {
            int32_t style;
            uint32_t pad0;
            int32_t weight;
            uint32_t pad1;
            int32_t point_size;
            uint32_t pad2;
        } args = {st, font.resolve_mask, wt, font.resolve_mask, pt, font.resolve_mask};
        static const char fmt[] =
            "[FLog::Output] Default Font - Style: '{}' - Weight: {} - Point Size: {}";
        rbx_flog_fmt((uint32_t)g_flog_output_channel, 3u, fmt, 0x47u, 0x0111u, 0u, &args);
    }

    qt_qapplication_set_font(&font, 0);
    rbx_apply_global_font_size(self, &family, 9);
    qt_qfont_dtor(&font);
    qt_qstring_dtor(&family);
}

/*
 * VA 0x00908dc0 .. 0x0090910a (842 bytes)
 * StudioEmbeddedAuthorizationDialog constructor.
 * Exact dialog sizing formula at 0x00908ee3 .. 0x00908f42:
 *   target_h = (parent->size().height() / 10) * 8;
 *   target_w = (target_h / 10) * 6;
 *   if (target_h < 614) target_h = 614;
 *   if (target_w < 500) target_w = 500;
 *   setFixedSize(QSize(target_w, target_h));
 */
rbx_studio_embedded_auth_dialog_t *
rbx_studio_embedded_auth_dialog_ctor(rbx_studio_embedded_auth_dialog_t *self,
                                     uint32_t arg3, void *parent,
                                     int32_t most_derived) {
    if (most_derived != 0) {
        self->vbptr = 0x03eec494u;
        self->field_3c = 0u;
    }

    qt_qdialog_ctor(self, parent, 0x08001000u);
    self->vftable_primary = 0x03eec2a0u;
    self->vftable_secondary = 0x03eec374u;
    rbx_auth_dlg_base_ctor(self);
    self->vftable_iface = 0x03eec260u;
    self->vftable_primary = 0x03eec394u;
    self->vftable_secondary = 0x03eec468u;
    self->vftable_iface = 0x03eec488u;

    self->bridge_qobject = 0u;
    self->field_24 = 0u;
    self->loading_timer = 0u;
    self->root_layout = 0u;
    self->field_30 = 0u;
    self->field_34 = 0u;
    self->field_38 = 0u;

    if (parent == 0) {
        rbx_assert_fail("EmbeddedAuthorizationDialog", "Parent required");
    }

    qt_qdialog_set_modal(self, 1u);
    qt_qwidget_set_window_modality(self, 2 /* Qt::ApplicationModal */);
    qt_qwidget_set_attribute(self, 0x37 /* Qt::WA_DeleteOnClose */, 1u);

    rbx_qstring_t title;
    qt_qmetaobject_tr(g_auth_dlg_meta_object, &title,
                      "Studio.App.MainWindow.RobloxStudio", 0, -1);
    qt_qwidget_set_window_title(self, &title);
    qt_qstring_dtor(&title);

    /* VA 0x00908ee3 .. 0x00908f42: 500x614 minimum dialog size formula. */
    rbx_qsize_t parent_sz;
    qt_qwidget_size(parent, &parent_sz);
    int32_t target_h = (qt_qsize_height(&parent_sz) / 10) * 8;
    int32_t target_w = (target_h / 10) * 6;
    if (target_h < RBX_AUTH_DIALOG_MIN_HEIGHT) {
        target_h = RBX_AUTH_DIALOG_MIN_HEIGHT;
    }
    if (target_w < RBX_AUTH_DIALOG_MIN_WIDTH) {
        target_w = RBX_AUTH_DIALOG_MIN_WIDTH;
    }
    rbx_qsize_t fixed_sz;
    qt_qsize_ctor(&fixed_sz, target_w, target_h);
    qt_qwidget_set_fixed_size(self, &fixed_sz);

    uint32_t layout = (uint32_t)(uintptr_t)rbx_operator_new(0x10u);
    if (layout != 0) {
        qt_qvboxlayout_ctor((void *)(uintptr_t)layout, self);
    }
    self->root_layout = layout;
    qt_qboxlayout_set_spacing((void *)(uintptr_t)layout, 0);
    rbx_qmargins_t zero_margins = {0, 0, 0, 0};
    qt_qlayout_set_contents_margins((void *)(uintptr_t)self->root_layout, &zero_margins);
    qt_qwidget_set_layout(self, (void *)(uintptr_t)self->root_layout);

    static const char dlg_name[] = "StudioEmbeddedAuthorizationDialog";
    rbx_auth_dlg_init_webview(self, dlg_name, (uint32_t)(sizeof(dlg_name) - 1), arg3);
    rbx_auth_dlg_setup_signals(self);

    if (self->loading_timer != 0) {
        rbx_assert_fail("EmbeddedAuthorizationDialog", "already has a loading timer");
    }
    uint32_t timer = (uint32_t)(uintptr_t)rbx_operator_new(0x18u);
    if (timer != 0) {
        qt_qtimer_ctor((void *)(uintptr_t)timer, self);
    }
    self->loading_timer = timer;

    uint32_t conn;
    void *sig = 0;
    void *slot = (void *)(uintptr_t)0x00909990u;
    qt_qobject_connect_impl(&conn, (void *)(uintptr_t)timer, &sig, self, &slot,
                            0, 0, 0, &g_qtimer_static_meta_object);
    qt_qmetaobject_connection_dtor(&conn);

    rbx_qtimer_layout_t *tl = (rbx_qtimer_layout_t *)(uintptr_t)self->loading_timer;
    tl->flags |= 1u;
    qt_qtimer_set_interval((void *)(uintptr_t)self->loading_timer, g_dialog_load_timeout_ms);

    uint32_t bridge = (uint32_t)(uintptr_t)rbx_operator_new(0x0cu);
    if (bridge != 0) {
        qt_qobject_ctor((void *)(uintptr_t)bridge, self);
        *(uint32_t *)(uintptr_t)(bridge + 0x08u) = 0u;
    }
    self->bridge_qobject = bridge;
    *(uint32_t *)(uintptr_t)(bridge + 0x08u) = (uint32_t)(uintptr_t)&self->vftable_iface;

    return self;
}
