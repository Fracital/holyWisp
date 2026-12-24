/*
 * Reconstructed C11 data layouts for RobloxStudioBeta.exe
 * Studio Edit Verbs (src/studio_decomp/verbs/).
 * Source binary: PE32 i386, ImageBase 0x00400000.
 *
 * All struct offsets use fixed-width 32-bit types matching the Win32 ABI
 * observed in IDA Pro session 7f38b576.
 */
#ifndef STUDIO_DECOMP_VERBS_TYPES_H
#define STUDIO_DECOMP_VERBS_TYPES_H

#include <stddef.h>
#include <stdint.h>

#include "../studio_abi.h"

/* Forward-declared opaque Qt5 / MSVC runtime objects passed to IAT imports. */
typedef struct rbx_qsettings rbx_qsettings_t;
typedef struct rbx_qstring rbx_qstring_t;
typedef struct rbx_qvariant rbx_qvariant_t;
typedef struct rbx_qclipboard rbx_qclipboard_t;
typedef struct rbx_qmimedata rbx_qmimedata_t;
typedef struct rbx_qbytearray rbx_qbytearray_t;
typedef struct rbx_qobject rbx_qobject_t;

/* MSVC std::string (SSO layout, 24 bytes on x86-32 Release CRT). */
typedef struct rbx_verb_msvc_string {
    union {
        char buf[16];
        char *ptr;
    } data;
    uint32_t size; /* +0x10 */
    uint32_t cap;  /* +0x14 (15 inline, >= 16 heap-allocated) */
} rbx_verb_msvc_string_t;
_Static_assert(sizeof(rbx_verb_msvc_string_t) == 24,
               "MSVC std::string must be 24 bytes on x86-32");
_Static_assert(offsetof(rbx_verb_msvc_string_t, size) == 0x10,
               "std::string::size at +0x10");
_Static_assert(offsetof(rbx_verb_msvc_string_t, cap) == 0x14,
               "std::string::cap at +0x14");

/* MSVC std::shared_ptr<T> (8 bytes on x86-32). */
typedef struct rbx_verb_shared_ptr {
    void *ptr;  /* +0x00 */
    void *ctrl; /* +0x04 (_Ref_count_base: +0x04 uses, +0x08 weaks) */
} rbx_verb_shared_ptr_t;
_Static_assert(sizeof(rbx_verb_shared_ptr_t) == 8,
               "MSVC std::shared_ptr must be 8 bytes on x86-32");

/* _Ref_count_base partial layout used by interlocked refcount drops. */
typedef struct rbx_verb_refcount_ctrl {
    void **vtable;    /* +0x00: [0] _Destroy, [1] _Delete_this */
    int32_t uses;     /* +0x04 */
    int32_t weaks;    /* +0x08 */
} rbx_verb_refcount_ctrl_t;

/* std::vector<shared_ptr<Instance>> triple (12 bytes). */
typedef struct rbx_verb_shared_vec {
    rbx_verb_shared_ptr_t *first; /* +0x00 */
    rbx_verb_shared_ptr_t *last;  /* +0x04 */
    rbx_verb_shared_ptr_t *end;   /* +0x08 */
} rbx_verb_shared_vec_t;

/* ClassDescriptor RTTI fields used by isA range checks (0x00c75613, 0x00c9bff7). */
typedef struct rbx_verb_class_desc {
    uint8_t pad_000[0x200];
    uint16_t class_id;       /* +0x200 */
    uint16_t class_id_range; /* +0x202 */
} rbx_verb_class_desc_t;
_Static_assert(offsetof(rbx_verb_class_desc_t, class_id) == 0x200,
               "ClassDescriptor::class_id at +0x200");
_Static_assert(offsetof(rbx_verb_class_desc_t, class_id_range) == 0x202,
               "ClassDescriptor::class_id_range at +0x202");

/* Instance partial layout observed in Grouping and Copy/Cut verbs. */
typedef struct rbx_verb_instance {
    uint8_t pad_00[0x04];
    void *self_weak;                  /* +0x04 (passed to unk_7C8390) */
    uint8_t pad_08[0x04];
    rbx_verb_class_desc_t *class_desc;/* +0x0c */
    uint8_t pad_10[0x20];
    rbx_verb_shared_vec_t *children;  /* +0x30 */
    rbx_verb_refcount_ctrl_t *children_ctrl; /* +0x34 */
    struct rbx_verb_instance *parent; /* +0x38 */
    uint8_t pad_3c[0x88];
    void *part_props;                 /* +0xc4 (InsertObjectVerb 0x00c9a6a1) */
} rbx_verb_instance_t;
_Static_assert(offsetof(rbx_verb_instance_t, class_desc) == 0x0c,
               "Instance::class_desc at +0x0c");
_Static_assert(offsetof(rbx_verb_instance_t, children) == 0x30,
               "Instance::children at +0x30");
_Static_assert(offsetof(rbx_verb_instance_t, parent) == 0x38,
               "Instance::parent at +0x38");

/* Selection service partial layout (returned by unk_879AC0). */
typedef struct rbx_verb_selection {
    uint8_t pad_00[0x70];
    rbx_verb_shared_vec_t *items; /* +0x70 */
} rbx_verb_selection_t;
_Static_assert(offsetof(rbx_verb_selection_t, items) == 0x70,
               "Selection::items at +0x70");

/* Base Studio Verb object layout (fields accessed across edit verbs). */
typedef struct rbx_verb_base {
    void **vtable;           /* +0x00: [6] getTargetModel (+0x18) */
    rbx_verb_msvc_string_t *name; /* +0x04 (read at 0x00c75a77) */
    void *action_map;        /* +0x08 (CutVerb 0x00c9c61e) */
    uint8_t pad_0c[0x04];
    void *target_ctx;        /* +0x10 (Group/StartTeamTest) */
    uint8_t pad_14[0x04];
    void *doc_widget;        /* +0x18 (StartTeamTestVerb 0x00c7a123) */
    uint8_t pad_1c[0x08];
    void *data_model_holder; /* +0x24 (CopyVerb 0x00c9bbd1, ColorVerb 0x00c9e0af) */
    void *selection_holder;  /* +0x28 (Copy/Cut/Group/Ungroup: +0x0c subobject) */
} rbx_verb_base_t;
_Static_assert(offsetof(rbx_verb_base_t, doc_widget) == 0x18,
               "Verb::doc_widget at +0x18");
_Static_assert(offsetof(rbx_verb_base_t, data_model_holder) == 0x24,
               "Verb::data_model_holder at +0x24");
_Static_assert(offsetof(rbx_verb_base_t, selection_holder) == 0x28,
               "Verb::selection_holder at +0x28");

/* Studio Edit Verb exact VA constants (PE32 ImageBase 0x00400000). */
#define RBX_VA_COPY_VERB                        0x00c9bb30u
#define RBX_VA_CUT_VERB                         0x00c9c5a0u
#define RBX_VA_INSERT_OBJECT_VERB               0x00c9a250u
#define RBX_VA_COLOR_VERB                       0x00c9df00u
#define RBX_VA_GROUP_SELECTION_UNDER_MODEL_VERB 0x00c750d0u
#define RBX_VA_UNGROUP_SELECTION_VERB           0x00c75580u
#define RBX_VA_TOGGLE_COLLISION_CHECK_VERB      0x00c7bd70u
#define RBX_VA_TOGGLE_JOINT_CREATION_VERB       0x00c7be50u
#define RBX_VA_DRAGGER_MODE_CHANGED_VERB        0x00c7bb70u
#define RBX_VA_START_TEAM_TEST_VERB             0x00c7a0f0u

/* Studio Edit Verb exported C11 entry points. */
RBX_THISCALL void rbx_copy_verb_do_it(rbx_verb_base_t *self, void *data);
RBX_THISCALL void rbx_cut_verb_do_it(rbx_verb_base_t *self, void *data);
RBX_THISCALL void rbx_insert_object_verb_do_it(rbx_verb_base_t *self, void *data);
RBX_THISCALL void rbx_color_verb_do_it(rbx_verb_base_t *self, uint8_t *arg);
RBX_THISCALL void rbx_group_selection_under_model_verb_do_it(
    rbx_verb_base_t *self, void *completion_cb);
RBX_THISCALL void rbx_ungroup_selection_verb_do_it(
    rbx_verb_base_t *self, void *completion_cb);
RBX_THISCALL void rbx_toggle_collision_check_verb_do_it(
    rbx_verb_base_t *self, void *data);
RBX_THISCALL void rbx_toggle_joint_creation_verb_do_it(
    rbx_verb_base_t *self, void *data);
RBX_THISCALL void rbx_dragger_mode_changed_verb_do_it(
    rbx_verb_base_t *self, int32_t mode);
RBX_THISCALL void rbx_start_team_test_verb_do_it(
    rbx_verb_base_t *self, void *data);

#endif /* STUDIO_DECOMP_VERBS_TYPES_H */
