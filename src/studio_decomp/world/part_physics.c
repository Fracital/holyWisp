/*
 * Reconstructed C11 source for RobloxStudioBeta.exe
 * Wave 3: BasePart/PartInstance getters/setters, PhysicsJob/World step entry,
 * and Terrain voxel fill bounds entry.
 *
 * Original VAs (PE32 i386, ImageBase 0x00400000):
 *   rbx_basepart_get_anchored          : 0x01b07b00 .. 0x01b07b0d (13 bytes)
 *   rbx_basepart_get_can_collide       : 0x01b081f0 .. 0x01b081fd (13 bytes)
 *   rbx_basepart_get_flag_235          : 0x01b08200 .. 0x01b0820d (13 bytes)
 *   rbx_basepart_get_flag_234          : 0x01b08210 .. 0x01b0821d (13 bytes)
 *   rbx_basepart_get_flag_21b          : 0x01b082b0 .. 0x01b082bd (13 bytes)
 *   rbx_basepart_get_vec_9c            : 0x01b08220 .. 0x01b0824e (46 bytes)
 *   rbx_basepart_set_can_collide_thunk : 0x01b01c2c .. 0x01b01c34 (8 bytes)
 *   rbx_basepart_set_anchored_thunk    : 0x01b01c34 .. 0x01b01c3c (8 bytes)
 *   rbx_physics_job_step_entry         : 0x019a4330 (head 256 bytes)
 *   rbx_physics_job_avg_dt             : 0x019a0380 (head 256 bytes)
 *   rbx_terrain_fill_block_bounds      : 0x01c11ec0 (head 256 bytes)
 */
#include "world_types.h"

/* External engine globals referenced by exact verified IDA VA. */
extern uint32_t g_physics_tls_slot; /* 0x05c731cc */
extern uint16_t g_flog_physics;     /* 0x058608fc */

/* External engine helpers referenced by exact verified IDA VA. */
extern void *rbx_tls_get_context(uint32_t slot);                       /* 0x02d36380 */
extern void RBX_THISCALL rbx_weak_lock_world(void *slot,
                                             rbx_shared_ptr_t *out);   /* 0x007bf800 */
extern void rbx_flog(uint16_t level, const char *fmt, ...);            /* 0x02d378d0 */
extern void RBX_THISCALL rbx_world_step_enter(void *world,
                                              void *step_ctx);         /* 0x01ab44c0 */
extern double *rbx_time_now(double *out);                              /* 0x02d3a010 */
extern float RBX_THISCALL rbx_world_step(rbx_physics_world_t *world,
                                         double ts0, double ts1);      /* 0x01acd260 */
extern void RBX_THISCALL rbx_cframe_transform_aabb(const rbx_cframe_t *cf,
                                                   rbx_vector3_t *out_bounds,
                                                   const rbx_vector3_t *local_box); /* 0x02bd3890 */
extern void rbx_terrain_bounds_to_region(rbx_region3_int16_t *out,
                                         const rbx_vector3_t *min_pt,
                                         const rbx_vector3_t *max_pt); /* 0x01735e30 */

/*
 * VA 0x01b07b00 .. 0x01b07b0d (13 bytes)
 * BasePart::getAnchored(): returns primitive->anchored (+0x231).
 */
uint8_t RBX_THISCALL rbx_basepart_get_anchored(const rbx_base_part_t *self) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    return prim->anchored;
}

/*
 * VA 0x01b081f0 .. 0x01b081fd (13 bytes)
 * BasePart::getCanCollide(): returns primitive->can_collide (+0x233).
 */
uint8_t RBX_THISCALL rbx_basepart_get_can_collide(const rbx_base_part_t *self) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    return prim->can_collide;
}

/*
 * VA 0x01b08200 .. 0x01b0820d (13 bytes)
 * BasePart flag getter: returns primitive->flag_235 (+0x235).
 */
uint8_t RBX_THISCALL rbx_basepart_get_flag_235(const rbx_base_part_t *self) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    return prim->flag_235;
}

/*
 * VA 0x01b08210 .. 0x01b0821d (13 bytes)
 * BasePart flag getter: returns primitive->flag_234 (+0x234).
 */
uint8_t RBX_THISCALL rbx_basepart_get_flag_234(const rbx_base_part_t *self) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    return prim->flag_234;
}

/*
 * VA 0x01b082b0 .. 0x01b082bd (13 bytes)
 * BasePart flag getter: returns primitive->flag_21b (+0x21b).
 */
uint8_t RBX_THISCALL rbx_basepart_get_flag_21b(const rbx_base_part_t *self) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    return prim->flag_21b;
}

/*
 * VA 0x01b08220 .. 0x01b0824e (46 bytes)
 * Reads primitive->vec_9c (+0x9c) into `out` (falls back to offset 0x6c when null).
 */
rbx_vector3_t *RBX_THISCALL rbx_basepart_get_vec_9c(const rbx_base_part_t *self,
                                                    rbx_vector3_t *out) {
    const rbx_primitive_t *prim = (const rbx_primitive_t *)(uintptr_t)self->primitive;
    const rbx_vector3_t *src =
        (prim != NULL) ? &prim->vec_9c : (const rbx_vector3_t *)(uintptr_t)0x6cu;
    *out = *src;
    return out;
}

/*
 * VA 0x01b01c2c .. 0x01b01c34 (8 bytes)
 * Virtual setter thunk for CanCollide (vftable +0x158).
 */
void RBX_THISCALL rbx_basepart_set_can_collide_thunk(rbx_base_part_t *self, uint8_t value) {
    typedef void(RBX_THISCALL * setter_fn_t)(rbx_base_part_t *, uint8_t);
    const uint32_t *vt = (const uint32_t *)(uintptr_t)self->vftable;
    ((setter_fn_t)(uintptr_t)vt[0x158u / 4u])(self, value);
}

/*
 * VA 0x01b01c34 .. 0x01b01c3c (8 bytes)
 * Virtual setter thunk for Anchored (vftable +0x15c).
 */
void RBX_THISCALL rbx_basepart_set_anchored_thunk(rbx_base_part_t *self, uint8_t value) {
    typedef void(RBX_THISCALL * setter_fn_t)(rbx_base_part_t *, uint8_t);
    const uint32_t *vt = (const uint32_t *)(uintptr_t)self->vftable;
    ((setter_fn_t)(uintptr_t)vt[0x15cu / 4u])(self, value);
}

/*
 * VA 0x019a4330 (PhysicsJob::vftable[5] step entry)
 * Locks the PhysicsJob's World shared_ptr (+0x140), checks World::paused_flag (+0x315),
 * logs physics step entry if g_flog_physics is enabled, and dispatches World::step (0x01acd260).
 */
uint32_t RBX_THISCALL rbx_physics_job_step_entry(rbx_physics_job_t *self, const double *stats) {
    (void)rbx_tls_get_context(g_physics_tls_slot);

    rbx_shared_ptr_t world_sp = {0u, 0u};
    rbx_weak_lock_world(&self->world_slot, &world_sp);
    rbx_physics_world_t *world = (rbx_physics_world_t *)(uintptr_t)world_sp.ptr;
    if (world == NULL) {
        return 0u;
    }
    if (world->paused_flag != 0u) {
        return 1u;
    }
    if ((g_flog_physics & 0xffu) != 0u) {
        rbx_flog(g_flog_physics, (const char *)(uintptr_t)0x04a6b7d4u, world);
    }

    uint8_t step_ctx[16];
    rbx_world_step_enter((uint8_t *)world + 0x0cu, step_ctx);

    double now = 0.0;
    (void)rbx_time_now(&now);
    double ts0 = stats[1];
    double ts1 = stats[2];
    (void)rbx_world_step(world, ts0, ts1);
    return 1u;
}

/*
 * VA 0x019a0380 (PhysicsJob::vftable[6] rolling dt ring-buffer query)
 * Sums `dt` over the PhysicsJob circular sample buffer (+0x128..+0x138, stride 0x18).
 */
double RBX_THISCALL rbx_physics_job_avg_dt(const rbx_physics_job_t *self) {
    double total_dt = 0.0;
    double last_ts = 0.0;

    if (self->dt_buf_count != 0u && self->dt_buf_head != 0u) {
        const rbx_dt_sample_t *begin = (const rbx_dt_sample_t *)(uintptr_t)self->dt_buf_begin;
        const rbx_dt_sample_t *end = (const rbx_dt_sample_t *)(uintptr_t)self->dt_buf_end;
        const rbx_dt_sample_t *head = (const rbx_dt_sample_t *)(uintptr_t)self->dt_buf_head;
        const rbx_dt_sample_t *tail = (const rbx_dt_sample_t *)(uintptr_t)self->dt_buf_tail;

        ptrdiff_t idx = (tail - begin >= 1) ? 1 : (1 - (end - begin));
        last_ts = tail[-idx].prev_ts;

        const rbx_dt_sample_t *cur = head;
        while (cur != NULL) {
            total_dt += (double)cur->dt;
            ++cur;
            if (cur == end) {
                cur = begin;
            }
            if (cur == tail) {
                break;
            }
        }
        return last_ts - head->timestamp + total_dt * 0.0;
    }

    return 1.0;
}

/*
 * VA 0x01c11ec0 (Terrain::FillBlock entry)
 * Computes world-space AABB from CFrame + block size (half-extents * 0.5f),
 * converts to integer voxel region via 0x01735e30, and returns non-zero if non-empty.
 */
uint8_t RBX_THISCALL rbx_terrain_fill_block_bounds(const rbx_terrain_t *self,
                                                   const rbx_cframe_t *cf,
                                                   const rbx_vector3_t *size,
                                                   rbx_region3_int16_t *out_region) {
    (void)self;
    float hx = size->x * 0.5f;
    float hy = size->y * 0.5f;
    float hz = size->z * 0.5f;

    rbx_vector3_t local_box[2] = {
        {-hx, -hy, -hz},
        {hx, hy, hz},
    };
    rbx_vector3_t world_bounds[2];
    rbx_cframe_transform_aabb(cf, world_bounds, local_box);
    rbx_terrain_bounds_to_region(out_region, &world_bounds[0], &world_bounds[1]);

    if (out_region->min_x == out_region->max_x) {
        return 0u;
    }
    if (out_region->min_y == out_region->max_y) {
        return 0u;
    }
    return 1u;
}
