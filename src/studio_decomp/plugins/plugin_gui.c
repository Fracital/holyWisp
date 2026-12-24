/*
 * Reorganized C11 Plugin GUI & DockWidgetPanel functions from
 * RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */

#include "plugins_types.h"

/* External runtime helpers anchored to verified IDA VAs. */
extern void rbx_dock_widget_gui_alloc_sp(rbx_shared_ptr_t *out); /* VA 0x01505350 */
extern void rbx_dock_widget_gui_set_info(uint32_t widget_ptr,
                                         rbx_dock_widget_info_t info); /* VA 0x01505f10 */
extern void *rbx_operator_new(size_t size); /* VA 0x02d35500 */
extern void rbx_plugin_create_dock_widget_impl(rbx_plugin_t *self, rbx_shared_ptr_t *out,
                                               rbx_shared_ptr_t widget_sp,
                                               rbx_std_function_t wrapped_cb,
                                               rbx_std_function_t secondary_cb); /* VA 0x015d1650 */

extern void rbx_dock_widget_panel_base_ctor(void *self, void *dock_manager); /* VA 0x03511bac Qtitan::DockWidgetPanel::DockWidgetPanel */
extern void rbx_qmeta_connection_init(rbx_qmeta_connection_t *conn); /* VA 0x0350dfcc QMetaObject::Connection::Connection */
extern void rbx_dock_panel_connect_fast_close(rbx_plugin_dock_widget_panel_t *self); /* VA 0x02efb1c0 slot via QObject::connectImpl 0x0350ebf4 */
extern void rbx_dock_panel_connect_title_changed(rbx_plugin_dock_widget_panel_t *self); /* VA 0x0088ce60 slot via QObject::connectImpl 0x0350ebf4 */
extern void rbx_dock_panel_sync_caption(rbx_plugin_dock_widget_panel_t *self); /* VA 0x03511a18 QWidget::windowTitle -> 0x03511c74 setCaption -> 0x0350ec3c ~QString */
extern void rbx_dock_panel_connect_about_to_close(rbx_plugin_dock_widget_panel_t *self); /* VA 0x02efb210 slot via QObject::connectImpl 0x0350ebf4 */
extern void rbx_dock_panel_connect_extra(rbx_plugin_dock_widget_panel_t *self); /* VA 0x02efb260 slot via QObject::connectImpl 0x0350ebf4 */
extern void rbx_dock_panel_install_event_filter(rbx_plugin_dock_widget_panel_t *self); /* VA 0x0350ebf8 QObject::installEventFilter (after 0x012d5ad0/0x0350e968/0x0350e930/0x02b3f430/0x0350e978) */
extern uint8_t rbx_plugin_flag_read(uint32_t va); /* Reads byte FFlag VAs 0x0589d8e4, 0x05849c1c, 0x0589d8dc */

typedef void *(*rbx_fn_copy_t)(rbx_std_func_impl_t *impl, void *dst_buf);
typedef void *(*rbx_fn_move_t)(rbx_std_func_impl_t *impl, void *dst_buf);
typedef void (*rbx_fn_delete_t)(rbx_std_func_impl_t *impl, uint8_t heap);
typedef void (*rbx_ref_destroy_t)(rbx_ref_count_t *rep);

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

static void std_function_destroy(rbx_std_function_t *fn) {
    if (fn->impl != NULL) {
        uint32_t *vtbl = (uint32_t *)(uintptr_t)fn->impl->vftable;
        uint8_t on_heap = (fn->impl != (rbx_std_func_impl_t *)fn->storage) ? 1u : 0u;
        ((rbx_fn_delete_t)(uintptr_t)vtbl[4])(fn->impl, on_heap);
        fn->impl = NULL;
    }
}

/*
 * Plugin::CreateDockWidgetPluginGui (VA 0x015cac90, 503 bytes).
 *
 * Exact sequence verified against disassembly (0x015cac90..0x015cae84):
 *   1. Allocates a widget shared_ptr via 0x01505350.
 *   2. Copies the 24-byte DockWidgetPluginGuiInfo by value and calls 0x01505f10.
 *   3. Clones `cb_a` into a local std::function buffer (`wrapped_src`).
 *   4. Allocates a 48-byte callback wrapper node via operator new (0x02d35500),
 *      installs vftable 0x04a1e498, and moves `wrapped_src` into wrapper+0x08
 *      (invoking _Move slot +0x04 + _Delete_this slot +0x10 when SBO-inline,
 *      or transferring the heap impl pointer directly).
 *   5. Clones `cb_b` and `wrapper`, retains `widget_sp`, and invokes
 *      0x015d1650(self, out, widget_sp, arg_wrapper, arg_cb_b).
 *   6. Destroys `wrapper` (heap=1), releases `widget_sp`, and destroys `cb_a`
 *      and `cb_b`.
 */
void rbx_plugin_create_dock_widget_gui(rbx_plugin_t *self, rbx_shared_ptr_t *out,
                                       const rbx_dock_widget_info_t *info,
                                       rbx_std_function_t cb_a,
                                       rbx_std_function_t cb_b) {
    rbx_shared_ptr_t widget_sp = {0, 0};
    rbx_dock_widget_gui_alloc_sp(&widget_sp);

    rbx_dock_widget_info_t info_copy = *info;
    rbx_dock_widget_gui_set_info(widget_sp.ptr, info_copy);

    rbx_std_function_t wrapped_src;
    wrapped_src.impl = NULL;
    if (cb_a.impl != NULL) {
        uint32_t *vtbl = (uint32_t *)(uintptr_t)cb_a.impl->vftable;
        wrapped_src.impl = (rbx_std_func_impl_t *)((rbx_fn_copy_t)(uintptr_t)vtbl[0])(
            cb_a.impl, wrapped_src.storage);
    }

    rbx_dock_widget_cb_wrapper_t *wrapper =
        (rbx_dock_widget_cb_wrapper_t *)rbx_operator_new(sizeof(rbx_dock_widget_cb_wrapper_t));
    wrapper->vftable = RBX_VA_DOCK_WIDGET_CB_WRAPPER_VFTBL;
    wrapper->inner.impl = NULL;

    if (wrapped_src.impl != NULL) {
        if (wrapped_src.impl == (rbx_std_func_impl_t *)wrapped_src.storage) {
            uint32_t *vtbl = (uint32_t *)(uintptr_t)wrapped_src.impl->vftable;
            wrapper->inner.impl = (rbx_std_func_impl_t *)((rbx_fn_move_t)(uintptr_t)vtbl[1])(
                wrapped_src.impl, wrapper->inner.storage);
            std_function_destroy(&wrapped_src);
        } else {
            wrapper->inner.impl = wrapped_src.impl;
            wrapped_src.impl = NULL;
        }
    }

    std_function_destroy(&wrapped_src);

    rbx_std_function_t arg_cb_b;
    arg_cb_b.impl = NULL;
    if (cb_b.impl != NULL) {
        uint32_t *vtbl = (uint32_t *)(uintptr_t)cb_b.impl->vftable;
        arg_cb_b.impl = (rbx_std_func_impl_t *)((rbx_fn_copy_t)(uintptr_t)vtbl[0])(
            cb_b.impl, arg_cb_b.storage);
    }

    rbx_std_function_t arg_wrapper;
    arg_wrapper.impl = NULL;
    {
        uint32_t *vtbl = (uint32_t *)(uintptr_t)wrapper->vftable;
        arg_wrapper.impl = (rbx_std_func_impl_t *)((rbx_fn_copy_t)(uintptr_t)vtbl[0])(
            (rbx_std_func_impl_t *)wrapper, arg_wrapper.storage);
    }

    rbx_shared_ptr_t arg_widget = {0, 0};
    if (widget_sp.rep != 0) {
        rbx_ref_count_t *rep = (rbx_ref_count_t *)(uintptr_t)widget_sp.rep;
        __atomic_add_fetch(&rep->uses, 1, __ATOMIC_SEQ_CST);
    }
    arg_widget.ptr = widget_sp.ptr;
    arg_widget.rep = widget_sp.rep;

    rbx_plugin_create_dock_widget_impl(self, out, arg_widget, arg_wrapper, arg_cb_b);

    {
        uint32_t *vtbl = (uint32_t *)(uintptr_t)wrapper->vftable;
        ((rbx_fn_delete_t)(uintptr_t)vtbl[4])((rbx_std_func_impl_t *)wrapper, 1u);
    }

    release_shared_ptr(&widget_sp);
    std_function_destroy(&cb_a);
    std_function_destroy(&cb_b);
}

/*
 * PluginDockWidgetPanel::PluginDockWidgetPanel (VA 0x02efacb0, 703 bytes).
 * Installs primary/secondary vftables (0x04da5d24, 0x04da5dfc), stores the
 * close callback at +0x24, initializes the QMetaObject::Connection at +0x28,
 * binds Qtitan/QWidget signals, and installs the event filter.
 */
rbx_plugin_dock_widget_panel_t *rbx_plugin_dock_widget_panel_ctor(
    rbx_plugin_dock_widget_panel_t *self, void *dock_manager, uint32_t close_callback) {
    rbx_dock_widget_panel_base_ctor(self, dock_manager);

    self->vftable_primary = RBX_VA_PLUGIN_DOCK_PANEL_VFTBL_PRIMARY;
    self->vftable_secondary = RBX_VA_PLUGIN_DOCK_PANEL_VFTBL_SECONDARY;
    self->close_callback = close_callback;
    rbx_qmeta_connection_init(&self->close_conn);

    if (rbx_plugin_flag_read(RBX_VA_FLAG_DOCK_PANEL_FAST_CLOSE) == 0) {
        rbx_dock_panel_connect_fast_close(self);
    }

    rbx_dock_panel_connect_title_changed(self);
    rbx_dock_panel_sync_caption(self);

    if (rbx_plugin_flag_read(RBX_VA_FLAG_DOCK_PANEL_ABOUT_TO_CLOSE) == 0) {
        rbx_dock_panel_connect_about_to_close(self);
    }

    if (rbx_plugin_flag_read(RBX_VA_FLAG_DOCK_PANEL_EXTRA_CONNECT) != 0) {
        rbx_dock_panel_connect_extra(self);
    }

    rbx_dock_panel_install_event_filter(self);
    return self;
}
