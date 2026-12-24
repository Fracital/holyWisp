/*
 * Reconstructed C11 data layouts for RobloxStudioBeta.exe Auth & App Init.
 * Source binary: PE32 i386, ImageBase 0x00400000.
 * All struct offsets use fixed-width 32-bit types to match the Win32 ABI.
 */
#ifndef STUDIO_DECOMP_AUTH_TYPES_H
#define STUDIO_DECOMP_AUTH_TYPES_H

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

/* Qt5 opaque/value placeholders sized to Win32 i386 ABI. */
typedef struct rbx_qstring {
    uint32_t d; /* QTypedArrayData<unsigned short> * */
} rbx_qstring_t;
_Static_assert(sizeof(rbx_qstring_t) == 0x04, "QString must be 4 bytes");

typedef struct rbx_qstring_list {
    uint32_t d; /* QListData::Data * */
} rbx_qstring_list_t;
_Static_assert(sizeof(rbx_qstring_list_t) == 0x04, "QStringList must be 4 bytes");

typedef struct rbx_qsize {
    int32_t width;
    int32_t height;
} rbx_qsize_t;
_Static_assert(sizeof(rbx_qsize_t) == 0x08, "QSize must be 8 bytes");

typedef struct rbx_qmargins {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} rbx_qmargins_t;
_Static_assert(sizeof(rbx_qmargins_t) == 0x10, "QMargins must be 16 bytes");

typedef struct rbx_qfont {
    uint32_t d; /* QFontPrivate * */
    uint32_t resolve_mask;
} rbx_qfont_t;
_Static_assert(sizeof(rbx_qfont_t) == 0x08, "QFont must be 8 bytes");

typedef struct rbx_qlocale {
    uint32_t d; /* QLocalePrivate * */
} rbx_qlocale_t;
_Static_assert(sizeof(rbx_qlocale_t) == 0x04, "QLocale must be 4 bytes");

typedef struct rbx_qtimer_layout {
    uint8_t pad_00[0x14];
    uint32_t flags; /* bit 0 set at 0x009090ab (singleShot) */
} rbx_qtimer_layout_t;
_Static_assert(offsetof(rbx_qtimer_layout_t, flags) == 0x14, "QTimer::flags at +0x14");

/* MSVC std::_Ref_count_base prefix observed at 0x00ec5581..0x00ec55ef. */
typedef struct rbx_ref_count_base {
    uint32_t vftable; /* [0] _Destroy, [1] _Delete_this */
    int32_t uses;
    int32_t weaks;
} rbx_ref_count_base_t;
_Static_assert(offsetof(rbx_ref_count_base_t, uses) == 0x04, "RefCount::uses at +0x04");
_Static_assert(offsetof(rbx_ref_count_base_t, weaks) == 0x08, "RefCount::weaks at +0x08");

typedef struct rbx_shared_ptr {
    uint32_t ptr;
    uint32_t rep; /* rbx_ref_count_base_t * */
} rbx_shared_ptr_t;
_Static_assert(sizeof(rbx_shared_ptr_t) == 0x08, "shared_ptr must be 8 bytes");

/* Login/auth state object pointed to by RobloxMainWindow+0x508. */
typedef struct rbx_auth_state {
    uint8_t pad_00[0x30];
    uint32_t user_id_lo; /* read at 0x00ec5696 */
    uint32_t user_id_hi; /* read at 0x00ec5699 */
} rbx_auth_state_t;
_Static_assert(offsetof(rbx_auth_state_t, user_id_lo) == 0x30, "auth_state::user_id_lo at +0x30");
_Static_assert(offsetof(rbx_auth_state_t, user_id_hi) == 0x34, "auth_state::user_id_hi at +0x34");

/* Partial layout of RobloxMainWindow from 0x00ec53a0..0x00ec582a. */
typedef struct rbx_main_window {
    uint8_t pad_000[0x20c];
    uint32_t action_toggle_20c; /* QAction * setVisible at 0x00ec5547 */
    uint8_t pad_210[0x2f8];
    uint32_t auth_state; /* rbx_auth_state_t * read at 0x00ec55f9, 0x00ec5690 */
    uint8_t pad_50c[0x1c];
    uint32_t action_create_linked_source; /* QAction * stored at 0x00ec5412 */
    uint8_t pad_52c[0x61];
    uint8_t login_in_progress; /* cleared to 0 at 0x00ec53c0 */
    uint8_t pad_58e[0x1e];
    rbx_qstring_list_t pending_files; /* QStringList processed at 0x00ec578f */
    uint8_t pad_5b0[0x08];
    uint8_t login_completed; /* checked at 0x00ec574f, set to 1 at 0x00ec5817 */
} rbx_main_window_t;

_Static_assert(offsetof(rbx_main_window_t, action_toggle_20c) == 0x20c,
               "RobloxMainWindow::action_toggle_20c at +0x20c");
_Static_assert(offsetof(rbx_main_window_t, auth_state) == 0x508,
               "RobloxMainWindow::auth_state at +0x508");
_Static_assert(offsetof(rbx_main_window_t, action_create_linked_source) == 0x528,
               "RobloxMainWindow::action_create_linked_source at +0x528");
_Static_assert(offsetof(rbx_main_window_t, login_in_progress) == 0x58d,
               "RobloxMainWindow::login_in_progress at +0x58d");
_Static_assert(offsetof(rbx_main_window_t, pending_files) == 0x5ac,
               "RobloxMainWindow::pending_files at +0x5ac");
_Static_assert(offsetof(rbx_main_window_t, login_completed) == 0x5b8,
               "RobloxMainWindow::login_completed at +0x5b8");

/* StudioEmbeddedAuthorizationDialog layout from 0x00908dc0..0x0090910a. */
typedef struct rbx_studio_embedded_auth_dialog {
    uint32_t vftable_primary;    /* 0x03eec2a0 -> 0x03eec394 */
    uint8_t pad_04[0x04];
    uint32_t vftable_secondary;  /* 0x03eec374 -> 0x03eec468 */
    uint8_t pad_0c[0x0c];
    uint32_t vbptr;              /* 0x03eec494 when most_derived != 0 */
    uint32_t vftable_iface;      /* 0x03eec260 -> 0x03eec488 */
    uint32_t bridge_qobject;     /* QObject * (size 0x0c) at 0x009090f4 */
    uint32_t field_24;           /* zeroed at 0x00908e40 */
    uint32_t loading_timer;      /* QTimer * (size 0x18) at 0x00909027 */
    uint32_t root_layout;        /* QVBoxLayout * (size 0x10) at 0x00908f81 */
    uint32_t field_30;           /* zeroed at 0x00908e5c */
    uint32_t field_34;           /* zeroed at 0x00908e63 */
    uint8_t field_38;            /* zeroed at 0x00908e6e */
    uint8_t pad_39[0x03];
    uint8_t field_3c;            /* zeroed at 0x00908df0 when most_derived != 0 */
} rbx_studio_embedded_auth_dialog_t;

_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, vftable_primary) == 0x00,
               "Dialog::vftable_primary at +0x00");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, vftable_secondary) == 0x08,
               "Dialog::vftable_secondary at +0x08");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, vbptr) == 0x18,
               "Dialog::vbptr at +0x18");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, vftable_iface) == 0x1c,
               "Dialog::vftable_iface at +0x1c");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, bridge_qobject) == 0x20,
               "Dialog::bridge_qobject at +0x20");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, loading_timer) == 0x28,
               "Dialog::loading_timer at +0x28");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, root_layout) == 0x2c,
               "Dialog::root_layout at +0x2c");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, field_38) == 0x38,
               "Dialog::field_38 at +0x38");
_Static_assert(offsetof(rbx_studio_embedded_auth_dialog_t, field_3c) == 0x3c,
               "Dialog::field_3c at +0x3c");

/* External/global addresses referenced by the decompiled functions. */
#define RBX_VA_FLAG_USE_NEW_AUTH_SINGLETON 0x05831eb4u
#define RBX_VA_FLAG_NEW_AUTH_MODE          0x05849bacu
#define RBX_VA_FLAG_ASSERT_MAIN_THREAD     0x0587c760u
#define RBX_VA_FLOG_ALWAYS_CHANNEL         0x05881900u
#define RBX_VA_FLOG_OUTPUT_CHANNEL         0x05881904u
#define RBX_VA_FLOG_ERROR_CHANNEL          0x05881908u
#define RBX_VA_DIALOG_LOAD_TIMEOUT_MS      0x05831f2cu

#define RBX_AUTH_DIALOG_MIN_WIDTH  500 /* 0x1f4 at 0x00908f27 */
#define RBX_AUTH_DIALOG_MIN_HEIGHT 614 /* 0x266 at 0x00908f18 */

#endif /* STUDIO_DECOMP_AUTH_TYPES_H */
