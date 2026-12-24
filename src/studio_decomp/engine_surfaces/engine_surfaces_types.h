/*
 * Reconstructed C11 data layouts for RobloxStudioBeta.exe engine surfaces:
 *   - Luau / ScriptContext / ScriptDebugger / ScriptEditorService
 *   - Render / GraphicsMode / Camera
 *   - HTTP / ContentProvider / HttpRbxApiService
 *   - Reflection::PropertyDescriptor / ChangeHistoryService
 *
 * Source binary: PE32 i386, ImageBase 0x00400000.
 * All struct offsets use fixed-width 32-bit types matching the Win32 ABI.
 */
#ifndef STUDIO_DECOMP_ENGINE_SURFACES_TYPES_H
#define STUDIO_DECOMP_ENGINE_SURFACES_TYPES_H

#include <stddef.h>
#include <stdint.h>

#include "../studio_abi.h"

/* MSVC 32-bit std::string (Small String Optimization, 24 bytes). */
typedef struct rbx_msvc_string {
    union {
        char buf[16];
        char *ptr;
    } data;
    uint32_t size;     /* +0x10 */
    uint32_t capacity; /* +0x14 (15 = inline SSO) */
} rbx_msvc_string_t;

_Static_assert(sizeof(rbx_msvc_string_t) == 0x18, "MSVC std::string must be 24 bytes");
_Static_assert(offsetof(rbx_msvc_string_t, size) == 0x10, "std::string::size at +0x10");
_Static_assert(offsetof(rbx_msvc_string_t, capacity) == 0x14, "std::string::capacity at +0x14");

/* MSVC std::_Ref_count_base prefix (used by shared_ptr in ScriptDebugger). */
typedef struct rbx_ref_count_base {
    uint32_t *vftable; /* [0] _Destroy, [1] _Delete_this */
    int32_t uses;      /* +0x04 */
    int32_t weaks;     /* +0x08 */
} rbx_ref_count_base_t;

_Static_assert(offsetof(rbx_ref_count_base_t, uses) == 0x04, "RefCount::uses at +0x04");
_Static_assert(offsetof(rbx_ref_count_base_t, weaks) == 0x08, "RefCount::weaks at +0x08");

typedef struct rbx_shared_ptr {
    void *ptr;
    rbx_ref_count_base_t *rep;
} rbx_shared_ptr_t;

_Static_assert(sizeof(rbx_shared_ptr_t) == 0x08, "shared_ptr must be 8 bytes");

/* Vector3 and 3x3 rotation matrix (CoordinateFrame / CFrame layout). */
typedef struct rbx_vec3 {
    float x;
    float y;
    float z;
} rbx_vec3_t;

_Static_assert(sizeof(rbx_vec3_t) == 0x0c, "Vector3 must be 12 bytes");

typedef struct rbx_mat3 {
    float m[9];
} rbx_mat3_t;

_Static_assert(sizeof(rbx_mat3_t) == 0x24, "Matrix3 must be 36 bytes");

/*
 * Camera object partial layout from Camera::Camera() (VA 0x01af1d20).
 * Vftables at +0x00, +0x64, and +0x6c; ClassDescriptor at +0x0c.
 */
typedef struct rbx_camera {
    uint32_t vftable;         /* +0x00 (0x04a86e6c) */
    uint8_t pad_04[0x08];
    uint32_t class_desc;      /* +0x0c (returned by 0x01af0f20) */
    uint8_t pad_10[0x54];
    uint32_t sub_vftable_64;  /* +0x64 (0x04a86f40) */
    uint8_t pad_68[0x04];
    uint32_t sub_vftable_6c;  /* +0x6c (0x04a86f4c) */
    rbx_vec3_t origin_70;     /* +0x70 initialized to (0, 0, 0) */
    uint32_t camera_type;     /* +0x7c initialized to 2 */
    rbx_mat3_t cframe_rot;    /* +0x80 identity 3x3 */
    rbx_vec3_t cframe_pos;    /* +0xa4 (0, 0, 0) */
    rbx_mat3_t focus_rot;     /* +0xb0 identity 3x3 */
    rbx_vec3_t focus_pos;     /* +0xd4 (0, 0, -5.0f = 0xc0a00000) */
    rbx_mat3_t proj_rot;      /* +0xe0 identity 3x3 */
} rbx_camera_t;

_Static_assert(offsetof(rbx_camera_t, class_desc) == 0x0c, "Camera::class_desc at +0x0c");
_Static_assert(offsetof(rbx_camera_t, sub_vftable_64) == 0x64, "Camera::sub_vftable_64 at +0x64");
_Static_assert(offsetof(rbx_camera_t, sub_vftable_6c) == 0x6c, "Camera::sub_vftable_6c at +0x6c");
_Static_assert(offsetof(rbx_camera_t, origin_70) == 0x70, "Camera::origin_70 at +0x70");
_Static_assert(offsetof(rbx_camera_t, camera_type) == 0x7c, "Camera::camera_type at +0x7c");
_Static_assert(offsetof(rbx_camera_t, cframe_rot) == 0x80, "Camera::cframe_rot at +0x80");
_Static_assert(offsetof(rbx_camera_t, focus_pos) == 0xd4, "Camera::focus_pos at +0xd4");

/* GraphicsDevice caps block copied in canUseGlobalInstancing (VA 0x010fbd30). */
typedef struct rbx_gfx_device_caps {
    uint32_t word_00;
    uint8_t pad_04;
    uint8_t instancing_flag_5; /* checked at 0x010fbee9 (shr eax, 8) */
    uint8_t instancing_flag_6; /* checked at 0x010fbef4 (shr ecx, 16) */
    uint8_t pad_07;
    uint32_t rest[26];         /* total 0x70 bytes (rep movsd ecx=0x1c) */
} rbx_gfx_device_caps_t;

_Static_assert(sizeof(rbx_gfx_device_caps_t) == 0x70, "DeviceCaps must be 112 bytes");
_Static_assert(offsetof(rbx_gfx_device_caps_t, instancing_flag_5) == 0x05, "caps+5");
_Static_assert(offsetof(rbx_gfx_device_caps_t, instancing_flag_6) == 0x06, "caps+6");

typedef struct rbx_gfx_device {
    uint32_t *vftable; /* [12] (+0x30) getName, [17] (+0x44) getCaps */
    uint8_t pad_04[0x3c];
    rbx_msvc_string_t device_name; /* +0x40 read at 0x010fbe30 */
} rbx_gfx_device_t;

_Static_assert(offsetof(rbx_gfx_device_t, device_name) == 0x40, "Device::device_name at +0x40");

/* ContentProvider partial layout from BaseUrl getter (VA 0x0195bea0). */
typedef struct rbx_content_provider {
    uint8_t pad_00000[0x3aae8];
    rbx_msvc_string_t base_url; /* +0x3aae8 returned by 0x0195bea0 */
} rbx_content_provider_t;

_Static_assert(offsetof(rbx_content_provider_t, base_url) == 0x3aae8,
               "ContentProvider::base_url at +0x3aae8");

/* Reflection::PropertyDescriptor partial layout (thunk at VA 0x02a014e0). */
typedef struct rbx_property_descriptor {
    uint32_t *vftable;    /* +0x00 */
    uint8_t pad_04[0x14];
    uint32_t base_subobj; /* +0x18 adjustor target in 0x02a014e0 */
} rbx_property_descriptor_t;

_Static_assert(offsetof(rbx_property_descriptor_t, base_subobj) == 0x18,
               "PropertyDescriptor::base_subobj at +0x18");

/* Reflection::PropGetSet adapter allocated in BaseUrl registration (VA 0x00613cc0). */
typedef struct rbx_prop_getset_adapter {
    uint32_t vftable;    /* +0x00 (0x04a671b0) */
    uint32_t pad_04;
    uint32_t getter_fn;  /* +0x08 (0x0195bea0) */
    uint32_t setter_fn;  /* +0x0c (0) */
    const char *name;    /* +0x10 ("BaseUrl") */
    uint32_t pad_14;
} rbx_prop_getset_adapter_t;

_Static_assert(sizeof(rbx_prop_getset_adapter_t) == 0x18, "GetSet adapter must be 24 bytes");
_Static_assert(offsetof(rbx_prop_getset_adapter_t, getter_fn) == 0x08, "getter_fn at +0x08");
_Static_assert(offsetof(rbx_prop_getset_adapter_t, name) == 0x10, "name at +0x10");

/*
 * ChangeHistoryService partial layout from:
 *   - ResetWaypoints (VA 0x01bb5680)
 *   - SetEnabled     (VA 0x01bb5cf0)
 */
typedef struct rbx_change_history_service {
    uint8_t pad_00[0x80];
    uint32_t waypoint_count; /* +0x80 checked > 1 at 0x01bb5696 */
    uint8_t pad_84[0x0c];
    uint8_t recording;       /* +0x90 checked == 0 at 0x01bb5cfe */
    uint8_t enabled;         /* +0x91 checked at 0x01bb5683, written at 0x01bb5d07 */
    uint8_t pad_92[0x26];
    uint8_t undo_state_b8;   /* +0xb8 passed to cleanup 0x0079e520 */
} rbx_change_history_service_t;

_Static_assert(offsetof(rbx_change_history_service_t, waypoint_count) == 0x80,
               "ChangeHistoryService::waypoint_count at +0x80");
_Static_assert(offsetof(rbx_change_history_service_t, recording) == 0x90,
               "ChangeHistoryService::recording at +0x90");
_Static_assert(offsetof(rbx_change_history_service_t, enabled) == 0x91,
               "ChangeHistoryService::enabled at +0x91");
_Static_assert(offsetof(rbx_change_history_service_t, undo_state_b8) == 0xb8,
               "ChangeHistoryService::undo_state_b8 at +0xb8");

/* 16-byte security/metadata bundle passed by value to ClassDescriptor/PropertyDescriptor ctors. */
typedef struct rbx_desc_meta16 {
    uint8_t flag_0;
    uint8_t pad_01[3];
    uint32_t word_04;
    uint32_t word_08;
    uint32_t word_0c;
} rbx_desc_meta16_t;

_Static_assert(sizeof(rbx_desc_meta16_t) == 0x10, "desc_meta16 must be 16 bytes");

/* 12-byte metadata bundle passed by value to BoundFuncDescriptor ctor (0x02a02790). */
typedef struct rbx_func_meta12 {
    uint8_t flag_0;
    uint8_t pad_01[3];
    uint32_t word_04;
    uint32_t word_08;
} rbx_func_meta12_t;

_Static_assert(sizeof(rbx_func_meta12_t) == 0x0c, "func_meta12 must be 12 bytes");

/* Reflection::BoundFuncDescriptor partial layout (0x05bed370, 0x05c16e20). */
typedef struct rbx_bound_func_desc {
    uint32_t *vftable;   /* +0x00 */
    uint8_t pad_04[0x1c];
    uint8_t sig_20[0x20]; /* +0x20 parameter signature block */
    uint32_t impl_fn;    /* +0x40 bound member function VA */
    uint32_t extra_44;   /* +0x44 */
    void *default_name;  /* +0x48 */
    uint32_t extra_4c;   /* +0x4c */
} rbx_bound_func_desc_t;

_Static_assert(offsetof(rbx_bound_func_desc_t, sig_20) == 0x20, "BoundFuncDesc::sig_20 at +0x20");
_Static_assert(offsetof(rbx_bound_func_desc_t, impl_fn) == 0x40, "BoundFuncDesc::impl_fn at +0x40");
_Static_assert(offsetof(rbx_bound_func_desc_t, default_name) == 0x48, "BoundFuncDesc::default_name at +0x48");

/* Reflection::VariantHolder vftable prefix (used in SetWaypoint registration 0x0064afb0). */
typedef struct rbx_variant_holder {
    uint32_t pad_00[2];
    void (*destroy)(void *payload); /* +0x08 */
} rbx_variant_holder_t;

typedef struct rbx_variant_slot {
    void *type_desc;              /* +0x00 */
    rbx_variant_holder_t *holder; /* +0x04 */
    uint8_t payload[0x40];        /* +0x08 */
} rbx_variant_slot_t;

_Static_assert(offsetof(rbx_variant_slot_t, holder) == 0x04, "VariantSlot::holder at +0x04");
_Static_assert(offsetof(rbx_variant_slot_t, payload) == 0x08, "VariantSlot::payload at +0x08");

/* Reflection::PropDescriptor global storage (0x05b7d924 GraphicsMode, 0x05bfd1d4 BaseUrl). */
typedef struct rbx_prop_desc_full {
    uint32_t *vftable;   /* +0x00 */
    uint8_t pad_04[0x1c];
    uint32_t flags_20;   /* +0x20 capability bits masked by 0xffffffeb / 0xfffffff3 */
    uint8_t pad_24[0x0c];
    void *class_desc_30; /* +0x30 */
    void *adapter_34;    /* +0x34 */
    void *class_desc_38; /* +0x38 */
} rbx_prop_desc_full_t;

_Static_assert(offsetof(rbx_prop_desc_full_t, flags_20) == 0x20, "PropDesc::flags_20 at +0x20");
_Static_assert(offsetof(rbx_prop_desc_full_t, class_desc_30) == 0x30, "PropDesc::class_desc_30 at +0x30");
_Static_assert(offsetof(rbx_prop_desc_full_t, adapter_34) == 0x34, "PropDesc::adapter_34 at +0x34");

/* GraphicsMode 16-byte GetSet adapter allocated at 0x0051a8d2. */
typedef struct rbx_gfx_mode_adapter {
    uint32_t vftable;   /* +0x00 (0x03f47c58) */
    uint32_t getter_fn; /* +0x04 (0x00909980) */
    uint32_t setter_fn; /* +0x08 (0x00cb07e0) */
    uint32_t pad_0c;    /* +0x0c (0) */
} rbx_gfx_mode_adapter_t;

_Static_assert(sizeof(rbx_gfx_mode_adapter_t) == 0x10, "GfxModeAdapter must be 16 bytes");

/* Luau AST dense hash map / visitor structures from 0x021b0de0. */
typedef struct rbx_luau_map_bucket {
    uint32_t key;
    void *val;
    uint32_t extra;
} rbx_luau_map_bucket_t;

_Static_assert(sizeof(rbx_luau_map_bucket_t) == 0x0c, "LuauMapBucket must be 12 bytes");

typedef struct rbx_luau_dense_map {
    rbx_luau_map_bucket_t *data; /* +0x00 */
    uint32_t capacity;           /* +0x04 */
    uint32_t size;               /* +0x08 */
    uint32_t empty_key;          /* +0x0c */
} rbx_luau_dense_map_t;

_Static_assert(offsetof(rbx_luau_dense_map_t, capacity) == 0x04, "DenseMap::capacity at +0x04");
_Static_assert(offsetof(rbx_luau_dense_map_t, size) == 0x08, "DenseMap::size at +0x08");
_Static_assert(offsetof(rbx_luau_dense_map_t, empty_key) == 0x0c, "DenseMap::empty_key at +0x0c");

typedef struct rbx_luau_call_entry {
    void *node;         /* +0x00 */
    uint8_t pad_04;
    uint8_t is_require; /* +0x05 */
} rbx_luau_call_entry_t;

typedef struct rbx_luau_require_visitor {
    uint8_t pad_00[0x08];
    rbx_luau_dense_map_t calls_map; /* +0x08 */
    uint8_t pad_18[0x04];
    uint8_t required_mods[0x10];    /* +0x1c */
} rbx_luau_require_visitor_t;

_Static_assert(offsetof(rbx_luau_require_visitor_t, calls_map) == 0x08, "Visitor::calls_map at +0x08");
_Static_assert(offsetof(rbx_luau_require_visitor_t, required_mods) == 0x1c, "Visitor::required_mods at +0x1c");

typedef struct rbx_luau_ast_node {
    uint32_t vftable;      /* +0x00 */
    uint32_t class_index;  /* +0x04 */
    uint8_t pad_08[0x10];
    void *child_18;        /* +0x18 inner expr or name cstr */
    void **args;           /* +0x1c */
    uint32_t args_size;    /* +0x20 */
    void **func_ptr;       /* +0x24 */
    uint32_t args_cap;     /* +0x28 */
} rbx_luau_ast_node_t;

_Static_assert(offsetof(rbx_luau_ast_node_t, class_index) == 0x04, "AstNode::class_index at +0x04");
_Static_assert(offsetof(rbx_luau_ast_node_t, child_18) == 0x18, "AstNode::child_18 at +0x18");
_Static_assert(offsetof(rbx_luau_ast_node_t, args) == 0x1c, "AstNode::args at +0x1c");
_Static_assert(offsetof(rbx_luau_ast_node_t, args_size) == 0x20, "AstNode::args_size at +0x20");
_Static_assert(offsetof(rbx_luau_ast_node_t, func_ptr) == 0x24, "AstNode::func_ptr at +0x24");
_Static_assert(offsetof(rbx_luau_ast_node_t, args_cap) == 0x28, "AstNode::args_cap at +0x28");

#endif /* STUDIO_DECOMP_ENGINE_SURFACES_TYPES_H */
