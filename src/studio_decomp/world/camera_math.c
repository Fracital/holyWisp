/*
 * Reconstructed C11 source for RobloxStudioBeta.exe
 * Wave 3: 3D Camera constructor, CoordinateFrame::lookAt, Workspace camera management.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_camera_ctor                  : 0x01af1d20 .. 0x01af24ad (1933 bytes)
 *   rbx_cframe_look_at_default       : 0x02bd4430 .. 0x02bd4468 (56 bytes)
 *   rbx_cframe_look_at_up            : 0x02bd4470 .. 0x02bd47c9 (857 bytes)
 *   rbx_workspace_create_camera      : 0x01b85090 .. 0x01b852e7 (599 bytes)
 *   rbx_workspace_set_current_camera : 0x01b86f40 .. 0x01b87100 (448 bytes)
 */
#include "world_types.h"

/* External globals from RobloxStudioBeta.exe .data/.rdata (ImageBase 0x00400000). */
extern uint8_t g_camera_flag_5e66b28;    /* 0x05e66b28 */
extern uint8_t g_camera_flag_587ae6c;    /* 0x0587ae6c */
extern float g_default_fov_y;            /* 0x05860c9c (1.2217306f = 70 deg) */
extern uint32_t g_current_camera_prop;   /* 0x05c15120 */

/* External engine helpers referenced by exact verified IDA VA. */
extern void RBX_THISCALL rbx_instance_ctor(void *self);                       /* 0x02141dc0 */
extern uint32_t rbx_camera_class_desc(void);                                  /* 0x01af0f20 */
extern void *rbx_camera_get_class_mgr(uint32_t class_desc);                   /* 0x02a02630 */
extern void RBX_THISCALL rbx_camera_register_instance(void *mgr);             /* 0x024dc170 */
extern void RBX_THISCALL rbx_camera_subobj_ctor(void *subobj);                /* 0x01a83d40 */
extern void RBX_THISCALL rbx_instance_set_name(void *self, const char *name,
                                               uint32_t len);                 /* 0x0214dfa0 */
extern void RBX_THISCALL rbx_instance_raise_prop_changed(void *self,
                                                         uint32_t prop_desc); /* 0x0214bc30 */
extern void RBX_THISCALL rbx_workspace_camera_signal_fire(void *sig,
                                                          void *cam_sptr);    /* 0x01b77860 */
extern void rbx_workspace_notify_child(rbx_shared_ptr_t child,
                                       rbx_shared_ptr_t *cam);                /* 0x01b7b0c0 */
extern uint8_t rbx_instance_is_descendant_of(void *inst);                     /* 0x00c76560 */

/* CRT / math helpers referenced by exact verified VA / IAT. */
extern double rbx_crt_sqrt(double x);                                         /* 0x02d687bd */
extern double rbx_crt_tan(double x);                                          /* 0x02d6889b */
extern double rbx_crt_atan(double x);                                         /* 0x02d6886b */
extern float rbx_crt_fmaxf(float a, float b);                                 /* IAT fmaxf (0x01af2412) */
extern float RBX_THISCALL rbx_vector3_unitize(rbx_vector3_t *v, float eps);   /* 0x02bd3750 */

static void set_identity_cframe(rbx_cframe_t *cf) {
    cf->rot.m[0][0] = 1.0f;
    cf->rot.m[0][1] = 0.0f;
    cf->rot.m[0][2] = 0.0f;
    cf->rot.m[1][0] = 0.0f;
    cf->rot.m[1][1] = 1.0f;
    cf->rot.m[1][2] = 0.0f;
    cf->rot.m[2][0] = 0.0f;
    cf->rot.m[2][1] = 0.0f;
    cf->rot.m[2][2] = 1.0f;
    cf->pos.x = 0.0f;
    cf->pos.y = 0.0f;
    cf->pos.z = 0.0f;
}

static void ref_release(rbx_ref_count_base_t *rep) {
    if (rep == NULL) {
        return;
    }
    typedef void(RBX_THISCALL * vfn_t)(rbx_ref_count_base_t *);
    rep->uses -= 1;
    if (rep->uses == 0) {
        ((vfn_t)((const uint32_t *)(uintptr_t)rep->vftable)[0])(rep);
        rep->weaks -= 1;
        if (rep->weaks == 0) {
            ((vfn_t)((const uint32_t *)(uintptr_t)rep->vftable)[1])(rep);
        }
    }
}

/*
 * VA 0x02bd4470 .. 0x02bd47c9 (857 bytes)
 * Builds an orthonormal right-handed rotation matrix in `cf` so -Z faces
 * `target - cf->pos`, orthogonalized against `up`.
 */
void RBX_THISCALL rbx_cframe_look_at_up(rbx_cframe_t *cf,
                                        const rbx_vector3_t *target,
                                        rbx_vector3_t up) {
    float up_len_sq = up.x * up.x + up.y * up.y + up.z * up.z;
    double up_len_d = (double)up_len_sq;
    if (up_len_d >= 0.0) {
        up_len_d = rbx_crt_sqrt(up_len_d);
    } else {
        up_len_d = rbx_crt_sqrt(up_len_d);
    }
    float inv_up = 1.0f / (float)up_len_d;
    up.x *= inv_up;
    up.y *= inv_up;
    up.z *= inv_up;

    float lx = target->x - cf->pos.x;
    float ly = target->y - cf->pos.y;
    float lz = target->z - cf->pos.z;
    float look_len_sq = lx * lx + ly * ly + lz * lz;
    float inv_look = 1.0f / (float)rbx_crt_sqrt((double)look_len_sq);
    lx *= inv_look;
    ly *= inv_look;
    lz *= inv_look;

    float proj = lx * up.x + ly * up.y + lz * up.z;
    up.x -= proj * lx;
    up.y -= proj * ly;
    up.z -= proj * lz;
    (void)rbx_vector3_unitize(&up, 1e-6f);

    float neg_lx = -lx;
    float neg_ly = -ly;
    float neg_lz = -lz;

    /* right = cross(up, -look) negated per 0x02bd46ba..0x02bd4723 */
    rbx_vector3_t right;
    right.x = -(neg_ly * up.z - neg_lz * up.y);
    right.y = -(neg_lz * up.x - neg_lx * up.z);
    right.z = -(neg_lx * up.y - neg_ly * up.x);
    (void)rbx_vector3_unitize(&right, 1e-6f);

    /* true_up = cross(-look, right) */
    float ty = neg_ly * right.z - neg_lz * right.y;
    float tx = neg_lz * right.x - neg_lx * right.z;
    float tz = neg_lx * right.y - neg_ly * right.x;

    cf->rot.m[0][0] = right.x;
    cf->rot.m[0][1] = ty;
    cf->rot.m[0][2] = neg_lx;
    cf->rot.m[1][0] = right.y;
    cf->rot.m[1][1] = tx;
    cf->rot.m[1][2] = neg_ly;
    cf->rot.m[2][0] = right.z;
    cf->rot.m[2][1] = tz;
    cf->rot.m[2][2] = neg_lz;
}

/*
 * VA 0x02bd4430 .. 0x02bd4468 (56 bytes)
 * Convenience wrapper calling lookAt(target, (0, 1, 0)).
 */
void RBX_THISCALL rbx_cframe_look_at_default(rbx_cframe_t *cf,
                                             const rbx_vector3_t *target) {
    rbx_vector3_t up = {0.0f, 1.0f, 0.0f};
    rbx_cframe_look_at_up(cf, target, up);
}

/*
 * VA 0x01af1d20 .. 0x01af24ad (1933 bytes)
 * Full RBX::Camera constructor: initializes Instance base, sub-objects,
 * 7 identity CoordinateFrames, default eye (0, 20, 20) looking at origin,
 * 70-degree vertical FOV (0x05860c9c), and diagonal/horizontal FOV projections.
 */
void RBX_THISCALL rbx_camera_ctor(rbx_camera_t *self) {
    rbx_instance_ctor(self);
    self->vftable_primary = 0x04a86d98u;
    self->class_desc = rbx_camera_class_desc();

    if (g_camera_flag_5e66b28 != 0 && g_camera_flag_587ae6c != 0) {
        void *mgr = rbx_camera_get_class_mgr(rbx_camera_class_desc());
        rbx_camera_register_instance(mgr);
    }

    rbx_camera_subobj_ctor(&self->subobj_vftable);
    self->vftable_primary = 0x04a86e6cu;
    self->subobj_vftable = 0x04a86f40u;
    self->subobj2_vftable = 0x04a86f4cu;

    self->field_070 = 0u;
    self->field_074 = 0u;
    self->field_078 = 0u;
    self->camera_type = 2u;

    set_identity_cframe(&self->cframe);
    set_identity_cframe(&self->focus);
    set_identity_cframe(&self->mat_0e0);
    set_identity_cframe(&self->mat_110);
    set_identity_cframe(&self->mat_140);
    set_identity_cframe(&self->mat_170);
    set_identity_cframe(&self->mat_1a0);

    self->zero_1d0[0] = 0u;
    self->zero_1d0[1] = 0u;
    self->zero_1d0[2] = 0u;
    self->zero_1d0[3] = 0u;
    self->bias_1e0 = -1.0f;
    self->bias_1e4 = -0.5f;
    self->flag_1e8 = 1u;
    self->scale_1ec = 1.0f;
    self->flag_1f0 = 0u;
    self->zero_1f4[0] = 0u;
    self->zero_1f4[1] = 0u;
    self->zero_1f4[2] = 0u;
    self->zero_1f4[3] = 0u;

    self->zero_210 = 0u;
    self->viewport_w = 1;
    self->viewport_h = 1;
    for (int i = 0; i < 10; ++i) {
        self->zero_218[i] = 0u;
    }
    self->zero_248[0] = 0u;
    self->zero_248[1] = 0u;
    self->zero_248[2] = 0u;

    /* Half-FOV tangent used to initialize viewport projection cache. */
    float half_fov = g_default_fov_y * 0.5f;
    (void)rbx_crt_tan((double)half_fov);

    self->scale_254 = 1.0f;
    self->flag_258 = 0u;
    self->zero_25c[0] = 0u;
    self->zero_25c[1] = 0u;
    self->zero_25c[2] = 0u;
    self->head_locked_id = -1;
    self->time_270 = 0.0;

    rbx_instance_set_name(self, "Camera", 6u);

    /* Default camera pose from 0x04a87560: eye = (0, 20, 20), target = (0, 0, 0). */
    rbx_cframe_t initial;
    set_identity_cframe(&initial);
    initial.pos.x = 0.0f;
    initial.pos.y = 20.0f;
    initial.pos.z = 20.0f;
    rbx_vector3_t origin = {0.0f, 0.0f, 0.0f};
    rbx_cframe_look_at_default(&initial, &origin);
    self->cframe = initial;

    self->fov_y = g_default_fov_y;
    float tan_half = (float)rbx_crt_tan((double)(self->fov_y * 0.5f));
    float vw = (float)self->viewport_w;
    float vh = (float)self->viewport_h;
    float aspect = (vh > 0.0f) ? (vw / vh) : 1.0f;
    float diag_scale = (float)rbx_crt_sqrt((double)(aspect * aspect + 1.0f));
    self->fov_diag = (float)(2.0 * rbx_crt_atan((double)(tan_half * diag_scale)));
    float clamped_aspect = rbx_crt_fmaxf(aspect, 1.0f);
    self->fov_x = (float)(2.0 * rbx_crt_atan((double)(tan_half * clamped_aspect)));
    self->proj_240 = tan_half;
    self->proj_244 = tan_half * aspect;
}

/*
 * VA 0x01b85090 .. 0x01b852e7 (599 bytes)
 * Returns the workspace's active camera if it is still a descendant of `self`,
 * otherwise scans `self->children` for an instance matching Camera's ClassDescriptor
 * range (0x01af0f20) and returns it.
 */
rbx_shared_ptr_t *RBX_THISCALL rbx_workspace_create_camera(rbx_workspace_t *self,
                                                           rbx_shared_ptr_t *out) {
    if (self->current_camera.ptr != 0u) {
        uint32_t parent = *(const uint32_t *)(uintptr_t)(self->current_camera.ptr + 0x38u);
        if (parent == (uint32_t)(uintptr_t)self ||
            rbx_instance_is_descendant_of((void *)(uintptr_t)parent) != 0u) {
            *out = self->current_camera;
            return out;
        }
    }

    if (self->children.ptr != 0u) {
        const rbx_children_vec_t *vec = (const rbx_children_vec_t *)(uintptr_t)self->children.ptr;
        uint32_t it = vec->begin;
        uint32_t end = vec->end;
        const rbx_class_descriptor_t *cam_cd =
            (const rbx_class_descriptor_t *)(uintptr_t)rbx_camera_class_desc();
        while (it != end) {
            const rbx_shared_ptr_t *entry = (const rbx_shared_ptr_t *)(uintptr_t)it;
            if (entry->ptr != 0u) {
                const rbx_class_descriptor_t *cd = *(const rbx_class_descriptor_t *const *)(
                    uintptr_t)(entry->ptr + 0x0cu);
                uint32_t diff = (uint32_t)cd->class_id - (uint32_t)cam_cd->class_id;
                if (diff <= (uint32_t)cam_cd->class_id_range) {
                    *out = *entry;
                    return out;
                }
            }
            it += 8u;
        }
    }

    out->ptr = 0u;
    out->rep = 0u;
    return out;
}

/*
 * VA 0x01b86f40 .. 0x01b87100 (448 bytes)
 * Replaces Workspace::current_camera, releases the previous shared_ptr refcount,
 * raises property changed for CurrentCamera (0x05c15120), notifies child instances,
 * and fires Workspace::camera_signal (+0x494).
 */
void RBX_THISCALL rbx_workspace_set_current_camera(rbx_workspace_t *self,
                                                   rbx_shared_ptr_t *new_cam) {
    uint32_t changed = (self->current_camera.ptr != new_cam->ptr) ? 1u : 0u;
    rbx_ref_count_base_t *old_rep = (rbx_ref_count_base_t *)(uintptr_t)self->current_camera.rep;

    self->current_camera.ptr = new_cam->ptr;
    self->current_camera.rep = new_cam->rep;
    if (new_cam->rep != 0u) {
        ((rbx_ref_count_base_t *)(uintptr_t)new_cam->rep)->uses += 1;
    }
    ref_release(old_rep);

    rbx_instance_raise_prop_changed(self, g_current_camera_prop);

    if (changed != 0u && self->children.ptr != 0u) {
        rbx_ref_count_base_t *vec_rep = (rbx_ref_count_base_t *)(uintptr_t)self->children.rep;
        if (vec_rep != NULL) {
            vec_rep->uses += 1;
        }
        const rbx_children_vec_t *vec = (const rbx_children_vec_t *)(uintptr_t)self->children.ptr;
        uint32_t it = vec->begin;
        uint32_t end = vec->end;
        while (it != end) {
            rbx_shared_ptr_t child = *(const rbx_shared_ptr_t *)(uintptr_t)it;
            if (child.rep != 0u) {
                ((rbx_ref_count_base_t *)(uintptr_t)child.rep)->uses += 1;
            }
            rbx_workspace_notify_child(child, new_cam);
            it += 8u;
        }
        ref_release(vec_rep);
    }

    rbx_workspace_camera_signal_fire(&self->camera_signal, &self->current_camera);
}
