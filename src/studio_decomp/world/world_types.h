/*
 * Reconstructed C11 data layouts for RobloxStudioBeta.exe
 * Wave 3: 3D Camera, BasePart/PartInstance, Physics World & Terrain.
 * Source binary: PE32 i386, ImageBase 0x00400000.
 * All struct offsets use fixed-width 32-bit types to match the Win32 ABI.
 */
#ifndef STUDIO_DECOMP_WORLD_TYPES_H
#define STUDIO_DECOMP_WORLD_TYPES_H

#include <stddef.h>
#include <stdint.h>

/* Portable calling-convention macros: i386 Win32 ABI vs wasm32-freestanding. */
#if defined(__i386__)
#define RBX_THISCALL __attribute__((thiscall))
#define RBX_FASTCALL __attribute__((fastcall))
#define RBX_STDCALL  __attribute__((stdcall))
#else
#define RBX_THISCALL
#define RBX_FASTCALL
#define RBX_STDCALL
#endif

/* G3D/RBX 3D math value types verified against CoordinateFrame::lookAt (0x02bd4430). */
typedef struct rbx_vector3 {
    float x; /* +0x00 */
    float y; /* +0x04 */
    float z; /* +0x08 */
} rbx_vector3_t;
_Static_assert(sizeof(rbx_vector3_t) == 0x0c, "Vector3 must be 12 bytes");
_Static_assert(offsetof(rbx_vector3_t, y) == 0x04, "Vector3::y at +0x04");
_Static_assert(offsetof(rbx_vector3_t, z) == 0x08, "Vector3::z at +0x08");

typedef struct rbx_matrix3 {
    float m[3][3]; /* row-major 3x3 rotation matrix */
} rbx_matrix3_t;
_Static_assert(sizeof(rbx_matrix3_t) == 0x24, "Matrix3 must be 36 bytes");

typedef struct rbx_cframe {
    rbx_matrix3_t rot; /* +0x00 .. +0x23 */
    rbx_vector3_t pos; /* +0x24 .. +0x2f */
} rbx_cframe_t;
_Static_assert(sizeof(rbx_cframe_t) == 0x30, "CoordinateFrame must be 48 bytes");
_Static_assert(offsetof(rbx_cframe_t, rot) == 0x00, "CoordinateFrame::rot at +0x00");
_Static_assert(offsetof(rbx_cframe_t, pos) == 0x24, "CoordinateFrame::pos at +0x24");

/* MSVC std::_Ref_count_base prefix observed in Workspace::setCurrentCamera (0x01b86f40). */
typedef struct rbx_ref_count_base {
    uint32_t vftable; /* [0] _Destroy, [1] _Delete_this */
    int32_t uses;     /* +0x04 */
    int32_t weaks;    /* +0x08 */
} rbx_ref_count_base_t;
_Static_assert(sizeof(rbx_ref_count_base_t) == 0x0c, "RefCount must be 12 bytes");
_Static_assert(offsetof(rbx_ref_count_base_t, uses) == 0x04, "RefCount::uses at +0x04");
_Static_assert(offsetof(rbx_ref_count_base_t, weaks) == 0x08, "RefCount::weaks at +0x08");

typedef struct rbx_shared_ptr {
    uint32_t ptr; /* +0x00 */
    uint32_t rep; /* +0x04 rbx_ref_count_base_t * */
} rbx_shared_ptr_t;
_Static_assert(sizeof(rbx_shared_ptr_t) == 0x08, "shared_ptr must be 8 bytes");

/* ClassDescriptor RTTI fields used in Workspace::createCamera (0x01b850fe..0x01b85117). */
typedef struct rbx_class_descriptor {
    uint8_t pad_000[0x200];
    uint16_t class_id;       /* +0x200 */
    uint16_t class_id_range; /* +0x202 */
} rbx_class_descriptor_t;
_Static_assert(offsetof(rbx_class_descriptor_t, class_id) == 0x200,
               "ClassDescriptor::class_id at +0x200");
_Static_assert(offsetof(rbx_class_descriptor_t, class_id_range) == 0x202,
               "ClassDescriptor::class_id_range at +0x202");

/* RBX::Camera layout reconstructed from Camera::Camera() (0x01af1d20..0x01af24ad, 1933 B). */
typedef struct rbx_camera {
    uint32_t vftable_primary;    /* +0x000: 0x04a86d98 -> 0x04a86e6c */
    uint8_t pad_004[0x08];
    uint32_t class_desc;         /* +0x00c: from rbx_camera_class_desc (0x01af0f20) */
    uint8_t pad_010[0x54];
    uint32_t subobj_vftable;     /* +0x064: ctor 0x01a83d40, vftable 0x04a86f40 */
    uint32_t pad_068;
    uint32_t subobj2_vftable;    /* +0x06c: 0x04a86d8c -> 0x04a86f4c */
    uint32_t field_070;          /* +0x070: zeroed */
    uint32_t field_074;          /* +0x074: zeroed */
    uint32_t field_078;          /* +0x078: zeroed */
    uint32_t camera_type;        /* +0x07c: initialized to 2 */
    rbx_cframe_t cframe;         /* +0x080..+0x0af: lookAt((0,20,20)->(0,0,0)) */
    rbx_cframe_t focus;          /* +0x0b0..+0x0df: identity */
    rbx_cframe_t mat_0e0;        /* +0x0e0..+0x10f: identity */
    rbx_cframe_t mat_110;        /* +0x110..+0x13f: identity */
    rbx_cframe_t mat_140;        /* +0x140..+0x16f: identity */
    rbx_cframe_t mat_170;        /* +0x170..+0x19f: identity */
    rbx_cframe_t mat_1a0;        /* +0x1a0..+0x1cf: identity */
    uint32_t zero_1d0[4];        /* +0x1d0..+0x1df */
    float bias_1e0;              /* +0x1e0: -1.0f (0xbf800000) */
    float bias_1e4;              /* +0x1e4: -0.5f (0xbf000000) */
    uint8_t flag_1e8;            /* +0x1e8: 1 */
    uint8_t pad_1e9[3];
    float scale_1ec;             /* +0x1ec: 1.0f (0x3f800000) */
    uint8_t flag_1f0;            /* +0x1f0: 0 */
    uint8_t pad_1f1[3];
    uint32_t zero_1f4[4];        /* +0x1f4..+0x203 */
    float fov_y;                 /* +0x204: g_default_fov_y (0x05860c9c, ~1.2217306 rad / 70 deg) */
    float fov_diag;              /* +0x208: computed from fov_y & viewport */
    float fov_x;                 /* +0x20c: computed from fov_y & viewport */
    uint32_t zero_210;           /* +0x210: 0 */
    int16_t viewport_w;          /* +0x214: 1 */
    int16_t viewport_h;          /* +0x216: 1 */
    uint32_t zero_218[10];       /* +0x218..+0x23f */
    float proj_240;              /* +0x240: computed */
    float proj_244;              /* +0x244: computed */
    uint32_t zero_248[3];        /* +0x248..+0x253 */
    float scale_254;             /* +0x254: 1.0f */
    uint8_t flag_258;            /* +0x258: 0 */
    uint8_t pad_259[3];
    uint32_t zero_25c[3];        /* +0x25c..+0x267 */
    int32_t head_locked_id;      /* +0x268: -1 */
    uint32_t pad_26c;
    double time_270;             /* +0x270: double */
} rbx_camera_t;

_Static_assert(offsetof(rbx_camera_t, class_desc) == 0x00c, "Camera::class_desc at +0x00c");
_Static_assert(offsetof(rbx_camera_t, subobj_vftable) == 0x064, "Camera::subobj_vftable at +0x064");
_Static_assert(offsetof(rbx_camera_t, camera_type) == 0x07c, "Camera::camera_type at +0x07c");
_Static_assert(offsetof(rbx_camera_t, cframe) == 0x080, "Camera::cframe at +0x080");
_Static_assert(offsetof(rbx_camera_t, focus) == 0x0b0, "Camera::focus at +0x0b0");
_Static_assert(offsetof(rbx_camera_t, bias_1e0) == 0x1e0, "Camera::bias_1e0 at +0x1e0");
_Static_assert(offsetof(rbx_camera_t, fov_y) == 0x204, "Camera::fov_y at +0x204");
_Static_assert(offsetof(rbx_camera_t, fov_diag) == 0x208, "Camera::fov_diag at +0x208");
_Static_assert(offsetof(rbx_camera_t, fov_x) == 0x20c, "Camera::fov_x at +0x20c");
_Static_assert(offsetof(rbx_camera_t, viewport_w) == 0x214, "Camera::viewport_w at +0x214");
_Static_assert(offsetof(rbx_camera_t, viewport_h) == 0x216, "Camera::viewport_h at +0x216");
_Static_assert(offsetof(rbx_camera_t, scale_254) == 0x254, "Camera::scale_254 at +0x254");
_Static_assert(offsetof(rbx_camera_t, head_locked_id) == 0x268, "Camera::head_locked_id at +0x268");
_Static_assert(offsetof(rbx_camera_t, time_270) == 0x270, "Camera::time_270 at +0x270");

/* RBX::Primitive offsets observed in BasePart getters (0x01b07b00..0x01b082bc). */
typedef struct rbx_primitive {
    uint8_t pad_000[0x9c];
    rbx_vector3_t vec_9c;   /* +0x09c: read at 0x01b08230 */
    uint8_t pad_0a8[0x173];
    uint8_t flag_21b;       /* +0x21b: read at 0x01b082b6 */
    uint8_t pad_21c[0x15];
    uint8_t anchored;       /* +0x231: read at 0x01b07b06 (Anchored getter) */
    uint8_t pad_232;
    uint8_t can_collide;    /* +0x233: read at 0x01b081f6 (CanCollide getter) */
    uint8_t flag_234;       /* +0x234: read at 0x01b08216 */
    uint8_t flag_235;       /* +0x235: read at 0x01b08206 */
} rbx_primitive_t;

_Static_assert(offsetof(rbx_primitive_t, vec_9c) == 0x09c, "Primitive::vec_9c at +0x09c");
_Static_assert(offsetof(rbx_primitive_t, flag_21b) == 0x21b, "Primitive::flag_21b at +0x21b");
_Static_assert(offsetof(rbx_primitive_t, anchored) == 0x231, "Primitive::anchored at +0x231");
_Static_assert(offsetof(rbx_primitive_t, can_collide) == 0x233, "Primitive::can_collide at +0x233");
_Static_assert(offsetof(rbx_primitive_t, flag_234) == 0x234, "Primitive::flag_234 at +0x234");
_Static_assert(offsetof(rbx_primitive_t, flag_235) == 0x235, "Primitive::flag_235 at +0x235");

/* RBX::BasePart / PartInstance layout from 0x01b07b00..0x01b082bc. */
typedef struct rbx_base_part {
    uint32_t vftable;       /* +0x000: [0x158/4]=setCanCollide, [0x15c/4]=setAnchored */
    uint8_t pad_004[0xc0];
    uint32_t primitive;     /* +0x0c4: rbx_primitive_t * */
} rbx_base_part_t;
_Static_assert(offsetof(rbx_base_part_t, primitive) == 0x0c4, "BasePart::primitive at +0x0c4");

/* RBX::Workspace layout from Workspace::createCamera (0x01b85090) & setCurrentCamera (0x01b86f40). */
typedef struct rbx_children_vec {
    uint32_t begin; /* +0x00: array of rbx_shared_ptr_t */
    uint32_t end;   /* +0x04 */
} rbx_children_vec_t;
_Static_assert(sizeof(rbx_children_vec_t) == 0x08, "children_vec must be 8 bytes");

typedef struct rbx_workspace {
    uint8_t pad_000[0x30];
    rbx_shared_ptr_t children; /* +0x030: rbx_children_vec_t * */
    uint8_t pad_038[0x364];
    rbx_shared_ptr_t current_camera; /* +0x39c */
    uint8_t pad_3a4[0xf0];
    uint32_t camera_signal; /* +0x494: signaled at 0x01b870da */
} rbx_workspace_t;
_Static_assert(offsetof(rbx_workspace_t, children) == 0x030, "Workspace::children at +0x030");
_Static_assert(offsetof(rbx_workspace_t, current_camera) == 0x39c,
               "Workspace::current_camera at +0x39c");
_Static_assert(offsetof(rbx_workspace_t, camera_signal) == 0x494,
               "Workspace::camera_signal at +0x494");

/* RBX::PhysicsJob ring-buffer and World handle from 0x019a0380 and 0x019a4330. */
typedef struct rbx_dt_sample {
    double timestamp;   /* +0x00 */
    double prev_ts;     /* +0x08 */
    float dt;           /* +0x10 */
    uint32_t pad_14;    /* +0x14 */
} rbx_dt_sample_t;
_Static_assert(sizeof(rbx_dt_sample_t) == 0x18, "dt_sample must be 24 bytes");

typedef struct rbx_physics_job {
    uint32_t vftable;       /* +0x000: 0x04a6b7ac ([5]=step 0x019a4330, [6]=avg_dt 0x019a0380) */
    uint8_t pad_004[0x124];
    uint32_t dt_buf_begin;  /* +0x128: rbx_dt_sample_t * */
    uint32_t dt_buf_end;    /* +0x12c */
    uint32_t dt_buf_head;   /* +0x130 */
    uint32_t dt_buf_tail;   /* +0x134 */
    uint32_t dt_buf_count;  /* +0x138 */
    uint32_t pad_13c;
    uint32_t world_slot;    /* +0x140: weak/shared handle passed to 0x007bf800 */
} rbx_physics_job_t;
_Static_assert(offsetof(rbx_physics_job_t, dt_buf_begin) == 0x128,
               "PhysicsJob::dt_buf_begin at +0x128");
_Static_assert(offsetof(rbx_physics_job_t, dt_buf_count) == 0x138,
               "PhysicsJob::dt_buf_count at +0x138");
_Static_assert(offsetof(rbx_physics_job_t, world_slot) == 0x140,
               "PhysicsJob::world_slot at +0x140");

/* RBX::World flags observed in PhysicsJob::step (0x019a4389) and World::step (0x01acd293). */
typedef struct rbx_physics_world {
    uint8_t pad_000[0x1d9];
    uint8_t running_flag;   /* +0x1d9: checked in World::step at 0x01acd293 */
    uint8_t pad_1da[0x13b];
    uint8_t paused_flag;    /* +0x315: checked in PhysicsJob::step at 0x019a4389 */
} rbx_physics_world_t;
_Static_assert(offsetof(rbx_physics_world_t, running_flag) == 0x1d9,
               "World::running_flag at +0x1d9");
_Static_assert(offsetof(rbx_physics_world_t, paused_flag) == 0x315,
               "World::paused_flag at +0x315");

/* RBX::Terrain descriptor/method anchor VAs from 0x0065788b, 0x0065812b, 0x00658b1b. */
#define RBX_TERRAIN_CLASS_DESC_FN_VA 0x01c07d80u
#define RBX_TERRAIN_FILL_BLOCK_VA    0x01c11ec0u
#define RBX_TERRAIN_FILL_BLOCK_DESC  0x05c1d220u
#define RBX_TERRAIN_READ_VOXELS_DESC 0x05c1d0f0u
#define RBX_TERRAIN_WRITE_VOX_DESC   0x05c1d158u

typedef struct rbx_terrain {
    uint32_t vftable; /* +0x000 */
    uint8_t pad_004[0x08];
    uint32_t class_desc; /* +0x00c: from RBX_TERRAIN_CLASS_DESC_FN_VA (0x01c07d80) */
} rbx_terrain_t;
_Static_assert(offsetof(rbx_terrain_t, class_desc) == 0x00c, "Terrain::class_desc at +0x00c");

/* Integer 3D voxel bounding box returned by 0x01735e30 in Terrain::FillBlock (0x01c11fa5). */
typedef struct rbx_region3_int16 {
    int32_t min_x; /* +0x00 */
    int32_t min_y; /* +0x04 */
    int32_t min_z; /* +0x08 */
    int32_t max_x; /* +0x0c */
    int32_t max_y; /* +0x10 */
    int32_t max_z; /* +0x14 */
} rbx_region3_int16_t;
_Static_assert(sizeof(rbx_region3_int16_t) == 0x18, "region3_int16 must be 24 bytes");

#endif /* STUDIO_DECOMP_WORLD_TYPES_H */
