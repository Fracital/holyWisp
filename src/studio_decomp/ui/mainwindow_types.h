#ifndef STUDIO_DECOMP_UI_MAINWINDOW_TYPES_H
#define STUDIO_DECOMP_UI_MAINWINDOW_TYPES_H

/*
 * Struct layouts and function prototypes for RobloxStudioBeta.exe
 * MainWindow & Ribbon subsystem (PE32 i386, ImageBase 0x00400000).
 *
 * Offsets are verified directly against Hex-Rays decompilation and x86
 * disassembly of the target binary.
 */

#include <stddef.h>
#include <stdint.h>

/* Calling convention qualifiers: Win32 i386 uses real ABI; wasm32 ignores them. */
#ifdef __i386__
#  define RBX_THISCALL __attribute__((thiscall))
#  define RBX_FASTCALL __attribute__((fastcall))
#  define RBX_STDCALL  __attribute__((stdcall))
#else
#  define RBX_THISCALL
#  define RBX_FASTCALL
#  define RBX_STDCALL
#endif

typedef struct RbxQString {
    uint32_t d; /* QTypedArrayData<ushort>* */
} RbxQString;

typedef struct RbxStdString {
    union {
        char buf[16];
        uint32_t ptr;
    } storage;
    uint32_t size;
    uint32_t cap;
} RbxStdString;

typedef struct RbxSharedPtr {
    uint32_t ptr;
    uint32_t ctrl; /* _Ref_count_base* */
} RbxSharedPtr;

typedef struct RbxQList {
    uint32_t d; /* QListData::Data* */
} RbxQList;

typedef struct RbxQObject {
    uint32_t vtbl;
    uint32_t d_ptr;
} RbxQObject;

/*
 * Reconstructed RobloxMainWindow / RobloxRibbonMainWindow layout.
 * All pointer fields are 4 bytes on PE32 i386.
 */
typedef struct RobloxMainWindow {
    uint8_t pad_0000[0x019c];

    /* 0x019c (offset +412): objectBrowserAction toggled via setChecked in showTabWidgets (0x00ee6170) */
    uint32_t object_browser_action;

    uint8_t pad_01a0[0x02c8];

    /* 0x0468 (offset +1128): tab/dock container shown when byte_583107C != 0 (vtbl+0x54) in showTabWidgets (0x00ee6170) */
    uint32_t alt_tab_container;

    uint8_t pad_046c[0x0024];

    /* 0x0490 (offset +1168): guard byte preventing duplicate createRibbonBar (0x00ef6de0) */
    uint8_t ribbon_created;
    uint8_t pad_0491[3];

    /* 0x0494 (offset +1172): 24-byte ribbon handler object allocated in createRibbonBar (0x00ef6de0) */
    uint32_t ribbon_handler;

    uint8_t pad_0498[0x0030];

    /* 0x04c8..0x04fc (offsets +306*4 .. +319*4): dock widget panels created in setupDockWidgets (0x00ed6780) */
    uint32_t output_widget_panel;      /* 0x04c8: "outputWidgetPanel" */
    uint32_t properties_widget_panel;  /* 0x04cc: "propertiesWidgetPanel" */
    uint32_t explorer_widget_panel;    /* 0x04d0: "explorerWidgetPanel" */
    uint32_t team_create_panel;        /* 0x04d4: "teamCreatePanel" */
    uint32_t task_scheduler_panel;     /* 0x04d8: "taskSchedulerPanel" */
    uint32_t script_review_panel;      /* 0x04dc: "scriptReviewPanel" */
    uint32_t script_recovery_panel;    /* 0x04e0: "scriptRecoveryPanel" (when !sub_15B32D0()) */
    uint32_t script_analysis_panel;    /* 0x04e4: "scriptAnalysisPanel" */
    uint32_t code_snippet_panel;       /* 0x04e8: "codeSnippetPanel" (when byte_5848B68 != 0) */
    uint32_t diagnostics_widget_panel; /* 0x04ec: "diagnosticsWidgetPanel" */
    uint32_t find_replace_panel;       /* 0x04f0: "findReplacePanel" */
    uint32_t basic_objects_panel;      /* 0x04f4: "basicObjectsPanel" */
    uint32_t team_create_chat_panel;   /* 0x04f8: "teamCreateChatPanel" (when byte_58440C0 != 0) */
    uint32_t internal_debug_panel;     /* 0x04fc: "internalDebugPanel" (when byte_589C4CC != 0) */

    uint8_t pad_0500[0x0124];

    /* 0x0624 (offset +1572): active doc/session string updated in createAndShowIDEDoc (0x00ebf170) */
    uint32_t active_doc_info;

    uint8_t pad_0628[0x0008];

    /* 0x0630 (offset +1584): primary tab widget shown when byte_583107C == 0 (vtbl+0xD0) in showTabWidgets (0x00ee6170) */
    uint32_t primary_tab_widget;
} RobloxMainWindow;

_Static_assert(offsetof(RobloxMainWindow, object_browser_action) == 0x019c, "object_browser_action offset");
_Static_assert(offsetof(RobloxMainWindow, alt_tab_container) == 0x0468, "alt_tab_container offset");
_Static_assert(offsetof(RobloxMainWindow, ribbon_created) == 0x0490, "ribbon_created offset");
_Static_assert(offsetof(RobloxMainWindow, ribbon_handler) == 0x0494, "ribbon_handler offset");
_Static_assert(offsetof(RobloxMainWindow, output_widget_panel) == 0x04c8, "output_widget_panel offset");
_Static_assert(offsetof(RobloxMainWindow, properties_widget_panel) == 0x04cc, "properties_widget_panel offset");
_Static_assert(offsetof(RobloxMainWindow, explorer_widget_panel) == 0x04d0, "explorer_widget_panel offset");
_Static_assert(offsetof(RobloxMainWindow, team_create_panel) == 0x04d4, "team_create_panel offset");
_Static_assert(offsetof(RobloxMainWindow, task_scheduler_panel) == 0x04d8, "task_scheduler_panel offset");
_Static_assert(offsetof(RobloxMainWindow, script_review_panel) == 0x04dc, "script_review_panel offset");
_Static_assert(offsetof(RobloxMainWindow, script_recovery_panel) == 0x04e0, "script_recovery_panel offset");
_Static_assert(offsetof(RobloxMainWindow, script_analysis_panel) == 0x04e4, "script_analysis_panel offset");
_Static_assert(offsetof(RobloxMainWindow, code_snippet_panel) == 0x04e8, "code_snippet_panel offset");
_Static_assert(offsetof(RobloxMainWindow, diagnostics_widget_panel) == 0x04ec, "diagnostics_widget_panel offset");
_Static_assert(offsetof(RobloxMainWindow, find_replace_panel) == 0x04f0, "find_replace_panel offset");
_Static_assert(offsetof(RobloxMainWindow, basic_objects_panel) == 0x04f4, "basic_objects_panel offset");
_Static_assert(offsetof(RobloxMainWindow, team_create_chat_panel) == 0x04f8, "team_create_chat_panel offset");
_Static_assert(offsetof(RobloxMainWindow, internal_debug_panel) == 0x04fc, "internal_debug_panel offset");
_Static_assert(offsetof(RobloxMainWindow, active_doc_info) == 0x0624, "active_doc_info offset");
_Static_assert(offsetof(RobloxMainWindow, primary_tab_widget) == 0x0630, "primary_tab_widget offset");

/*
 * Reconstructed RobloxIDEDoc layout (referenced in 0x00c47830 and 0x00dbce10).
 */
typedef struct RobloxIDEDoc {
    uint32_t vtbl_primary;     /* 0x0000 */
    uint32_t vtbl_secondary;   /* 0x0004: called in LocalFileLoader (0x00dbd3b6) */
    uint32_t pad_0008;
    uint32_t doc_subobj;       /* 0x000c: passed to service accessors in LocalFileLoader */
    uint8_t pad_0010[0x01a8];
    uint32_t data_model_ctx;   /* 0x01b8 (+440): passed to unk_1B7A760; +0x1b4 queried for vtbl+4 */
    uint8_t pad_01bc[0x0100];
    uint32_t open_iface_vtbl;  /* 0x02bc (+175*4): vtbl+0x68 (+104) called in RobloxIDEDoc::open */
} RobloxIDEDoc;

_Static_assert(offsetof(RobloxIDEDoc, vtbl_secondary) == 0x0004, "vtbl_secondary offset");
_Static_assert(offsetof(RobloxIDEDoc, doc_subobj) == 0x000c, "doc_subobj offset");
_Static_assert(offsetof(RobloxIDEDoc, data_model_ctx) == 0x01b8, "data_model_ctx offset");
_Static_assert(offsetof(RobloxIDEDoc, open_iface_vtbl) == 0x02bc, "open_iface_vtbl offset");

/*
 * Reconstructed PlaceOpenContext layout (referenced in RobloxIDEDoc::open 0x00c47830).
 */
typedef struct PlaceOpenContext {
    uint8_t pad_0000[0x0010];
    uint32_t source_info;            /* 0x0010 (+16): tested by unk_134EF00 for local vs cloud/TC */
    uint8_t pad_0014[0x079c];
    uint8_t is_team_create;          /* 0x07b0 (+1968): 0 = cloud, non-zero = Team Create */
    uint8_t pad_07b1[0x0007];
    int32_t reconnect_retry_count;   /* 0x07b8 (+1976): 16-byte optional payload */
    uint8_t reconnect_payload[12];
    uint8_t pad_07c8[0x0008];
    uint8_t has_reconnect_info;      /* 0x07d0 (+2000): non-zero when reconnect fields valid */
} PlaceOpenContext;

_Static_assert(offsetof(PlaceOpenContext, source_info) == 0x0010, "source_info offset");
_Static_assert(offsetof(PlaceOpenContext, is_team_create) == 0x07b0, "is_team_create offset");
_Static_assert(offsetof(PlaceOpenContext, reconnect_retry_count) == 0x07b8, "reconnect_retry_count offset");
_Static_assert(offsetof(PlaceOpenContext, has_reconnect_info) == 0x07d0, "has_reconnect_info offset");

/*
 * Reconstructed StudioOpenRequest layout (passed to LocalFileLoader 0x00dbce10).
 */
typedef struct StudioOpenRequest {
    uint8_t pad_0000[0x0008];
    RbxQString file_path; /* 0x0008: QString path checked for emptiness */
} StudioOpenRequest;

_Static_assert(offsetof(StudioOpenRequest, file_path) == 0x0008, "file_path offset");

/* Function prototypes for the reorganized MainWindow & Ribbon subsystem. */
void rbx_main_window_file_open(RobloxMainWindow *self);
uint8_t rbx_main_window_handle_file_open(RobloxMainWindow *self, const RbxQString *file_path);
uint8_t rbx_main_window_create_and_show_ide_doc(RobloxMainWindow *self,
                                                StudioOpenRequest *req,
                                                volatile int32_t *req_ctrl);
void rbx_main_window_show_tab_widgets(RobloxMainWindow *self);
void rbx_main_window_setup_dock_widgets(RobloxMainWindow *self);
void rbx_ribbon_main_window_create_ribbon_bar(RobloxMainWindow *self);
int rbx_ide_doc_open(RobloxIDEDoc *self);
int rbx_local_file_loader(RobloxIDEDoc *doc, volatile int32_t *doc_ctrl,
                          const StudioOpenRequest *req, volatile int32_t *req_ctrl);

#endif /* STUDIO_DECOMP_UI_MAINWINDOW_TYPES_H */
