/*
 * engine/physics.c - deterministic fixed-timestep 3D physics core.
 *
 * Pure C11 with zero libm dependency: sqrt, fabs, and floor are implemented in-tree so
 * floating-point behavior is portable across toolchains and never pulls -lm into targets.
 * All dynamic memory is allocated once in hw_physics_world_init() and reused across ticks.
 */
#include "physics.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

// Maximum spatial hash cells a single body may occupy before routing to large_bodies[].
#define PHYS_LARGE_CELL_LIMIT 64u

// Positional correction and resting-contact settling constants.
#define PHYS_PENETRATION_SLOP   0.0005f
#define PHYS_CORRECTION_PERCENT 0.8f
#define PHYS_SLEEP_LINEAR_EPS   0.05f
#define PHYS_SLEEP_ANGULAR_EPS  0.05f
#define PHYS_SLEEP_TICKS        6u
#define PHYS_WAKE_REL_SPEED_EPS 0.10f
#define PHYS_COORD_CLAMP        1.0e8f

// ---------------------------------------------------------------------------
// Pure-C deterministic math helpers (no libm dependency).
// ---------------------------------------------------------------------------

static float phys_fabsf(float x) {
	return x < 0.0f ? -x : x;
}

static float phys_minf(float a, float b) {
	return a < b ? a : b;
}

static float phys_maxf(float a, float b) {
	return a > b ? a : b;
}

static float phys_clampf(float x, float lo, float hi) {
	if (x < lo) return lo;
	if (x > hi) return hi;
	return x;
}

static int32_t phys_floor_i32(float x) {
	float clamped = phys_clampf(x, -PHYS_COORD_CLAMP, PHYS_COORD_CLAMP);
	int32_t i = (int32_t)clamped;
	return (clamped < (float)i) ? (i - 1) : i;
}

static float phys_sqrtf(float x) {
	if (x <= 0.0f) return 0.0f;
	double d = (double)x;
	uint32_t bits = 0;
	memcpy(&bits, &x, sizeof(bits));
	bits = (bits >> 1) + 0x1fc00000u;
	float guess_f = 0.0f;
	memcpy(&guess_f, &bits, sizeof(guess_f));
	double g = (double)guess_f;
	g = 0.5 * (g + d / g);
	g = 0.5 * (g + d / g);
	g = 0.5 * (g + d / g);
	g = 0.5 * (g + d / g);
	return (float)g;
}

static hw_vec3 vec3_add(hw_vec3 a, hw_vec3 b) {
	hw_vec3 r = {a.x + b.x, a.y + b.y, a.z + b.z};
	return r;
}

static hw_vec3 vec3_sub(hw_vec3 a, hw_vec3 b) {
	hw_vec3 r = {a.x - b.x, a.y - b.y, a.z - b.z};
	return r;
}

static hw_vec3 vec3_scale(hw_vec3 a, float s) {
	hw_vec3 r = {a.x * s, a.y * s, a.z * s};
	return r;
}

static hw_vec3 vec3_mul(hw_vec3 a, hw_vec3 b) {
	hw_vec3 r = {a.x * b.x, a.y * b.y, a.z * b.z};
	return r;
}

static float vec3_dot(hw_vec3 a, hw_vec3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static hw_vec3 vec3_cross(hw_vec3 a, hw_vec3 b) {
	hw_vec3 r = {
	    a.y * b.z - a.z * b.y,
	    a.z * b.x - a.x * b.z,
	    a.x * b.y - a.y * b.x,
	};
	return r;
}

static float vec3_len_sq(hw_vec3 a) {
	return vec3_dot(a, a);
}

static float vec3_len(hw_vec3 a) {
	return phys_sqrtf(vec3_len_sq(a));
}

static hw_quat quat_normalize(hw_quat q) {
	float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
	if (len_sq <= 1.0e-12f) {
		hw_quat id = {0.0f, 0.0f, 0.0f, 1.0f};
		return id;
	}
	float inv = 1.0f / phys_sqrtf(len_sq);
	hw_quat r = {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
	return r;
}

static hw_quat quat_integrate(hw_quat q, hw_vec3 omega, float dt) {
	// dq/dt = 0.5 * (omega_x, omega_y, omega_z, 0) * q
	float hx = 0.5f * dt * omega.x;
	float hy = 0.5f * dt * omega.y;
	float hz = 0.5f * dt * omega.z;
	hw_quat dq = {
	    hx * q.w + hy * q.z - hz * q.y,
	    hy * q.w + hz * q.x - hx * q.z,
	    hz * q.w + hx * q.y - hy * q.x,
	    -hx * q.x - hy * q.y - hz * q.z,
	};
	hw_quat next = {q.x + dq.x, q.y + dq.y, q.z + dq.z, q.w + dq.w};
	return quat_normalize(next);
}

static int aabb_overlaps(hw_aabb a, hw_aabb b) {
	if (a.max.x < b.min.x || a.min.x > b.max.x) return 0;
	if (a.max.y < b.min.y || a.min.y > b.max.y) return 0;
	if (a.max.z < b.min.z || a.min.z > b.max.z) return 0;
	return 1;
}

static void body_update_aabb(hw_physics_body *b) {
	if (b->shape == HW_PHYSICS_SHAPE_SPHERE) {
		float r = b->radius;
		b->aabb.min.x = b->pos.x - r;
		b->aabb.min.y = b->pos.y - r;
		b->aabb.min.z = b->pos.z - r;
		b->aabb.max.x = b->pos.x + r;
		b->aabb.max.y = b->pos.y + r;
		b->aabb.max.z = b->pos.z + r;
	} else {
		b->aabb.min = vec3_sub(b->pos, b->half_extents);
		b->aabb.max = vec3_add(b->pos, b->half_extents);
	}
}

static void body_wake(hw_physics_body *b) {
	if (b->type == HW_PHYSICS_BODY_DYNAMIC) {
		b->sleeping = 0;
		b->settle_ticks = 0;
	}
}

static int is_power_of_two(uint32_t v) {
	return v != 0u && (v & (v - 1u)) == 0u;
}

// ---------------------------------------------------------------------------
// Spatial hash grid (zero per-tick allocations).
// ---------------------------------------------------------------------------

static uint32_t grid_hash(const hw_physics_world *w, int32_t cx, int32_t cy, int32_t cz) {
	uint32_t h = ((uint32_t)cx * 73856093u) ^ ((uint32_t)cy * 19349663u) ^ ((uint32_t)cz * 83492791u);
	return h & w->hash_mask;
}

static void grid_reset(hw_physics_world *w) {
	w->grid_stamp++;
	if (w->grid_stamp == 0u) {
		memset(w->cell_stamps, 0, (size_t)w->hash_buckets * sizeof(*w->cell_stamps));
		w->grid_stamp = 1u;
	}
	w->grid_node_count = 0;
}

static uint32_t world_next_seen_gen(hw_physics_world *w) {
	w->seen_gen++;
	if (w->seen_gen == 0u) {
		memset(w->seen_stamp, 0, (size_t)w->max_bodies * sizeof(*w->seen_stamp));
		w->seen_gen = 1u;
	}
	return w->seen_gen;
}

// Track oversized bodies (e.g. a 512x2x512 baseplate) using the tail of free_stack? No:
// we keep a dedicated region at the end of seen_stamp? Better: use a small check on cell span
// and store large body indices in the high half of seen_stamp? Wait: let's keep it clean and
// explicit: we store large bodies in `pairs` scratch? No, pairs is used during broadphase.
// Instead, we check if a body spans > PHYS_LARGE_CELL_LIMIT cells and tag it in cell bucket
// `hash_buckets` (one extra sentinel bucket allocated in cell_heads/cell_stamps!).
// That reuses the exact same grid_nodes pool, costs 1 extra bucket (8 bytes), and needs zero
// extra pointer fields on hw_physics_world!

static void grid_insert_bucket(hw_physics_world *w, uint32_t bucket, uint32_t body_idx) {
	if (w->grid_node_count >= w->max_grid_nodes) return;
	uint32_t node_idx = w->grid_node_count++;
	int32_t prev_head = (w->cell_stamps[bucket] == w->grid_stamp) ? w->cell_heads[bucket] : -1;
	w->grid_nodes[node_idx].body_idx = body_idx;
	w->grid_nodes[node_idx].next = prev_head;
	w->cell_heads[bucket] = (int32_t)node_idx;
	w->cell_stamps[bucket] = w->grid_stamp;
}

static void grid_cell_bounds(const hw_physics_world *w, hw_aabb box, int32_t *x0, int32_t *y0, int32_t *z0, int32_t *x1,
                             int32_t *y1, int32_t *z1) {
	*x0 = phys_floor_i32(box.min.x * w->inv_cell_size);
	*y0 = phys_floor_i32(box.min.y * w->inv_cell_size);
	*z0 = phys_floor_i32(box.min.z * w->inv_cell_size);
	*x1 = phys_floor_i32(box.max.x * w->inv_cell_size);
	*y1 = phys_floor_i32(box.max.y * w->inv_cell_size);
	*z1 = phys_floor_i32(box.max.z * w->inv_cell_size);
}

static uint64_t grid_span_count(int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1) {
	uint64_t dx = (uint64_t)((int64_t)x1 - (int64_t)x0 + 1);
	uint64_t dy = (uint64_t)((int64_t)y1 - (int64_t)y0 + 1);
	uint64_t dz = (uint64_t)((int64_t)z1 - (int64_t)z0 + 1);
	if (dx > PHYS_LARGE_CELL_LIMIT || dy > PHYS_LARGE_CELL_LIMIT || dz > PHYS_LARGE_CELL_LIMIT) {
		return PHYS_LARGE_CELL_LIMIT + 1u;
	}
	return dx * dy * dz;
}

static void grid_rebuild(hw_physics_world *w) {
	grid_reset(w);
	uint32_t large_bucket = w->hash_buckets;
	for (uint32_t i = 0; i < w->high_water; i++) {
		hw_physics_body *b = &w->bodies[i];
		if (!b->active) continue;
		body_update_aabb(b);
		int32_t x0, y0, z0, x1, y1, z1;
		grid_cell_bounds(w, b->aabb, &x0, &y0, &z0, &x1, &y1, &z1);
		if (grid_span_count(x0, y0, z0, x1, y1, z1) > PHYS_LARGE_CELL_LIMIT) {
			grid_insert_bucket(w, large_bucket, i);
			continue;
		}
		for (int32_t cz = z0; cz <= z1; cz++) {
			for (int32_t cy = y0; cy <= y1; cy++) {
				for (int32_t cx = x0; cx <= x1; cx++) {
					uint32_t bucket = grid_hash(w, cx, cy, cz);
					grid_insert_bucket(w, bucket, i);
				}
			}
		}
	}
	w->grid_dirty = 0;
}

static void broadphase_check_bucket(hw_physics_world *w, uint32_t i, uint32_t bucket, uint32_t gen) {
	if (w->cell_stamps[bucket] != w->grid_stamp) return;
	const hw_physics_body *ba = &w->bodies[i];
	for (int32_t node = w->cell_heads[bucket]; node >= 0; node = w->grid_nodes[node].next) {
		uint32_t j = w->grid_nodes[node].body_idx;
		if (j <= i) continue;
		if (w->seen_stamp[j] == gen) continue;
		w->seen_stamp[j] = gen;
		const hw_physics_body *bb = &w->bodies[j];
		if (ba->inv_mass == 0.0f && bb->inv_mass == 0.0f) continue;
		if ((ba->type != HW_PHYSICS_BODY_DYNAMIC || ba->sleeping) &&
		    (bb->type != HW_PHYSICS_BODY_DYNAMIC || bb->sleeping)) {
			// Skip static/sleeping pairs unless a kinematic body is moving.
			if (ba->type != HW_PHYSICS_BODY_KINEMATIC && bb->type != HW_PHYSICS_BODY_KINEMATIC) continue;
		}
		if (!aabb_overlaps(ba->aabb, bb->aabb)) continue;
		if (w->pair_count < w->max_pairs) {
			w->pairs[w->pair_count].a = i;
			w->pairs[w->pair_count].b = j;
			w->pair_count++;
		}
	}
}

static void broadphase_collect_pairs(hw_physics_world *w) {
	w->pair_count = 0;
	uint32_t large_bucket = w->hash_buckets;
	for (uint32_t i = 0; i < w->high_water; i++) {
		const hw_physics_body *ba = &w->bodies[i];
		if (!ba->active) continue;
		uint32_t gen = world_next_seen_gen(w);
		int32_t x0, y0, z0, x1, y1, z1;
		grid_cell_bounds(w, ba->aabb, &x0, &y0, &z0, &x1, &y1, &z1);
		if (grid_span_count(x0, y0, z0, x1, y1, z1) > PHYS_LARGE_CELL_LIMIT) {
			// Oversized body tests directly against all higher-indexed active bodies.
			for (uint32_t j = i + 1u; j < w->high_water; j++) {
				const hw_physics_body *bb = &w->bodies[j];
				if (!bb->active) continue;
				if (ba->inv_mass == 0.0f && bb->inv_mass == 0.0f) continue;
				if ((ba->type != HW_PHYSICS_BODY_DYNAMIC || ba->sleeping) &&
				    (bb->type != HW_PHYSICS_BODY_DYNAMIC || bb->sleeping)) {
					if (ba->type != HW_PHYSICS_BODY_KINEMATIC && bb->type != HW_PHYSICS_BODY_KINEMATIC) continue;
				}
				if (!aabb_overlaps(ba->aabb, bb->aabb)) continue;
				if (w->pair_count < w->max_pairs) {
					w->pairs[w->pair_count].a = i;
					w->pairs[w->pair_count].b = j;
					w->pair_count++;
				}
			}
			continue;
		}
		for (int32_t cz = z0; cz <= z1; cz++) {
			for (int32_t cy = y0; cy <= y1; cy++) {
				for (int32_t cx = x0; cx <= x1; cx++) {
					broadphase_check_bucket(w, i, grid_hash(w, cx, cy, cz), gen);
				}
			}
		}
		broadphase_check_bucket(w, i, large_bucket, gen);
	}
}

// ---------------------------------------------------------------------------
// Narrowphase collision detection (AABB vs AABB, Sphere vs Sphere, AABB vs Sphere).
// ---------------------------------------------------------------------------

static int narrowphase_aabb_aabb(const hw_physics_body *a, const hw_physics_body *b, hw_physics_contact *c) {
	hw_vec3 delta = vec3_sub(b->pos, a->pos);
	float ox = (a->half_extents.x + b->half_extents.x) - phys_fabsf(delta.x);
	if (ox <= 0.0f) return 0;
	float oy = (a->half_extents.y + b->half_extents.y) - phys_fabsf(delta.y);
	if (oy <= 0.0f) return 0;
	float oz = (a->half_extents.z + b->half_extents.z) - phys_fabsf(delta.z);
	if (oz <= 0.0f) return 0;

	hw_vec3 n = {0.0f, 0.0f, 0.0f};
	float pen = ox;
	if (oy <= ox && oy <= oz) {
		pen = oy;
		n.y = (delta.y < 0.0f) ? -1.0f : 1.0f;
	} else if (ox <= oz) {
		pen = ox;
		n.x = (delta.x < 0.0f) ? -1.0f : 1.0f;
	} else {
		pen = oz;
		n.z = (delta.z < 0.0f) ? -1.0f : 1.0f;
	}

	// Contact point at the center of the overlapping box volume.
	hw_vec3 pt = {
	    0.5f * (phys_maxf(a->aabb.min.x, b->aabb.min.x) + phys_minf(a->aabb.max.x, b->aabb.max.x)),
	    0.5f * (phys_maxf(a->aabb.min.y, b->aabb.min.y) + phys_minf(a->aabb.max.y, b->aabb.max.y)),
	    0.5f * (phys_maxf(a->aabb.min.z, b->aabb.min.z) + phys_minf(a->aabb.max.z, b->aabb.max.z)),
	};
	c->normal = n;
	c->point = pt;
	c->penetration = pen;
	return 1;
}

static int narrowphase_sphere_sphere(const hw_physics_body *a, const hw_physics_body *b, hw_physics_contact *c) {
	hw_vec3 delta = vec3_sub(b->pos, a->pos);
	float dist_sq = vec3_len_sq(delta);
	float r_sum = a->radius + b->radius;
	if (dist_sq >= r_sum * r_sum) return 0;

	if (dist_sq <= 1.0e-12f) {
		c->normal.x = 0.0f;
		c->normal.y = 1.0f;
		c->normal.z = 0.0f;
		c->penetration = r_sum;
		c->point = a->pos;
		return 1;
	}
	float dist = phys_sqrtf(dist_sq);
	hw_vec3 n = vec3_scale(delta, 1.0f / dist);
	c->normal = n;
	c->penetration = r_sum - dist;
	c->point = vec3_add(a->pos, vec3_scale(n, a->radius - 0.5f * c->penetration));
	return 1;
}

static int narrowphase_aabb_sphere(const hw_physics_body *box, const hw_physics_body *sph, hw_physics_contact *c) {
	hw_vec3 closest = {
	    phys_clampf(sph->pos.x, box->aabb.min.x, box->aabb.max.x),
	    phys_clampf(sph->pos.y, box->aabb.min.y, box->aabb.max.y),
	    phys_clampf(sph->pos.z, box->aabb.min.z, box->aabb.max.z),
	};
	hw_vec3 delta = vec3_sub(sph->pos, closest);
	float dist_sq = vec3_len_sq(delta);
	if (dist_sq >= sph->radius * sph->radius) return 0;

	if (dist_sq > 1.0e-12f) {
		float dist = phys_sqrtf(dist_sq);
		c->normal = vec3_scale(delta, 1.0f / dist);
		c->penetration = sph->radius - dist;
		c->point = closest;
		return 1;
	}

	// Sphere center is inside the AABB: push out along the shallowest face.
	hw_vec3 rel = vec3_sub(sph->pos, box->pos);
	float dx = box->half_extents.x - phys_fabsf(rel.x);
	float dy = box->half_extents.y - phys_fabsf(rel.y);
	float dz = box->half_extents.z - phys_fabsf(rel.z);
	hw_vec3 n = {0.0f, 0.0f, 0.0f};
	float face_dist = dx;
	if (dy <= dx && dy <= dz) {
		face_dist = dy;
		n.y = (rel.y < 0.0f) ? -1.0f : 1.0f;
	} else if (dx <= dz) {
		face_dist = dx;
		n.x = (rel.x < 0.0f) ? -1.0f : 1.0f;
	} else {
		face_dist = dz;
		n.z = (rel.z < 0.0f) ? -1.0f : 1.0f;
	}
	c->normal = n;
	c->penetration = sph->radius + face_dist;
	c->point = sph->pos;
	return 1;
}

static void narrowphase_build_contacts(hw_physics_world *w) {
	w->contact_count = 0;
	for (uint32_t p = 0; p < w->pair_count; p++) {
		if (w->contact_count >= w->max_contacts) break;
		uint32_t ia = w->pairs[p].a;
		uint32_t ib = w->pairs[p].b;
		hw_physics_body *ba = &w->bodies[ia];
		hw_physics_body *bb = &w->bodies[ib];

		hw_physics_contact c;
		memset(&c, 0, sizeof(c));
		c.a = ia;
		c.b = ib;

		int hit = 0;
		if (ba->shape == HW_PHYSICS_SHAPE_AABB && bb->shape == HW_PHYSICS_SHAPE_AABB) {
			hit = narrowphase_aabb_aabb(ba, bb, &c);
		} else if (ba->shape == HW_PHYSICS_SHAPE_SPHERE && bb->shape == HW_PHYSICS_SHAPE_SPHERE) {
			hit = narrowphase_sphere_sphere(ba, bb, &c);
		} else if (ba->shape == HW_PHYSICS_SHAPE_AABB && bb->shape == HW_PHYSICS_SHAPE_SPHERE) {
			hit = narrowphase_aabb_sphere(ba, bb, &c);
		} else {
			hit = narrowphase_aabb_sphere(bb, ba, &c);
			if (hit) c.normal = vec3_scale(c.normal, -1.0f);
		}
		if (!hit) continue;

		// Wake sleeping bodies when struck by an awake moving body.
		hw_vec3 rel_v = vec3_sub(bb->vel, ba->vel);
		if (vec3_len_sq(rel_v) > PHYS_WAKE_REL_SPEED_EPS * PHYS_WAKE_REL_SPEED_EPS) {
			if (ba->sleeping) body_wake(ba);
			if (bb->sleeping) body_wake(bb);
		}

		// Combine restitution (max, so a bouncy body bounces off a default 0.0 floor)
		// and friction (geometric mean).
		c.restitution = phys_maxf(ba->restitution, bb->restitution);
		c.friction = phys_sqrtf(ba->friction * bb->friction);

		// Mark grounded state when contact normal supports a body against gravity.
		if (c.normal.y > 0.5f && bb->type == HW_PHYSICS_BODY_DYNAMIC) bb->grounded = 1;
		if (c.normal.y < -0.5f && ba->type == HW_PHYSICS_BODY_DYNAMIC) ba->grounded = 1;

		// Resting-contact rule: suppress restitution when closing speed is below threshold
		// so gravity micro-impacts settle cleanly without jitter. Store target rebound bias
		// once so iterative sequential-impulse passes converge to -e * vn0.
		hw_vec3 ra = vec3_sub(c.point, ba->pos);
		hw_vec3 rb = vec3_sub(c.point, bb->pos);
		hw_vec3 va = vec3_add(ba->vel, vec3_cross(ba->ang_vel, ra));
		hw_vec3 vb = vec3_add(bb->vel, vec3_cross(bb->ang_vel, rb));
		float vn = vec3_dot(vec3_sub(vb, va), c.normal);
		if (-vn < w->rest_vel_threshold) {
			c.restitution = 0.0f;
			c.vel_bias = 0.0f;
		} else {
			c.vel_bias = c.restitution * vn;
		}

		w->contacts[w->contact_count++] = c;
	}
}

// ---------------------------------------------------------------------------
// Sequential impulse solver + positional correction + resting-contact settling.
// ---------------------------------------------------------------------------

static void solve_contacts(hw_physics_world *w) {
	for (uint32_t iter = 0; iter < w->solver_iterations; iter++) {
		for (uint32_t ci = 0; ci < w->contact_count; ci++) {
			hw_physics_contact *c = &w->contacts[ci];
			hw_physics_body *ba = &w->bodies[c->a];
			hw_physics_body *bb = &w->bodies[c->b];

			float inv_mass_sum = ba->inv_mass + bb->inv_mass;
			if (inv_mass_sum <= 0.0f) continue;

			hw_vec3 ra = (ba->shape == HW_PHYSICS_SHAPE_SPHERE) ? vec3_sub(c->point, ba->pos)
			                                                    : (hw_vec3){0.0f, 0.0f, 0.0f};
			hw_vec3 rb = (bb->shape == HW_PHYSICS_SHAPE_SPHERE) ? vec3_sub(c->point, bb->pos)
			                                                    : (hw_vec3){0.0f, 0.0f, 0.0f};
			hw_vec3 va = vec3_add(ba->vel, vec3_cross(ba->ang_vel, ra));
			hw_vec3 vb = vec3_add(bb->vel, vec3_cross(bb->ang_vel, rb));
			hw_vec3 rv = vec3_sub(vb, va);

			float vn = vec3_dot(rv, c->normal);
			hw_vec3 ra_cn = vec3_cross(ra, c->normal);
			hw_vec3 rb_cn = vec3_cross(rb, c->normal);
			float ang_term = vec3_dot(vec3_cross(vec3_mul(ba->inv_inertia, ra_cn), ra), c->normal) +
			                 vec3_dot(vec3_cross(vec3_mul(bb->inv_inertia, rb_cn), rb), c->normal);
			float denom = inv_mass_sum + ang_term;
			if (denom <= 1.0e-12f) continue;

			float jn = -(vn + c->vel_bias) / denom;
			float old_jn = c->jn_accum;
			c->jn_accum = phys_maxf(old_jn + jn, 0.0f);
			jn = c->jn_accum - old_jn;

			if (jn != 0.0f) {
				hw_vec3 impulse = vec3_scale(c->normal, jn);
				if (ba->inv_mass > 0.0f) {
					ba->vel = vec3_sub(ba->vel, vec3_scale(impulse, ba->inv_mass));
					ba->ang_vel = vec3_sub(ba->ang_vel, vec3_mul(ba->inv_inertia, vec3_cross(ra, impulse)));
				}
				if (bb->inv_mass > 0.0f) {
					bb->vel = vec3_add(bb->vel, vec3_scale(impulse, bb->inv_mass));
					bb->ang_vel = vec3_add(bb->ang_vel, vec3_mul(bb->inv_inertia, vec3_cross(rb, impulse)));
				}
			}

			// Coulomb friction along tangential velocity.
			if (c->friction <= 0.0f || c->jn_accum <= 0.0f) continue;
			va = vec3_add(ba->vel, vec3_cross(ba->ang_vel, ra));
			vb = vec3_add(bb->vel, vec3_cross(bb->ang_vel, rb));
			rv = vec3_sub(vb, va);
			hw_vec3 tangent = vec3_sub(rv, vec3_scale(c->normal, vec3_dot(rv, c->normal)));
			float t_len_sq = vec3_len_sq(tangent);
			if (t_len_sq <= 1.0e-12f) continue;
			tangent = vec3_scale(tangent, 1.0f / phys_sqrtf(t_len_sq));

			hw_vec3 ra_ct = vec3_cross(ra, tangent);
			hw_vec3 rb_ct = vec3_cross(rb, tangent);
			float ang_t = vec3_dot(vec3_cross(vec3_mul(ba->inv_inertia, ra_ct), ra), tangent) +
			              vec3_dot(vec3_cross(vec3_mul(bb->inv_inertia, rb_ct), rb), tangent);
			float denom_t = inv_mass_sum + ang_t;
			if (denom_t <= 1.0e-12f) continue;

			float jt = -vec3_dot(rv, tangent) / denom_t;
			float max_f = c->friction * c->jn_accum;
			float old_jt = c->jt_accum;
			c->jt_accum = phys_clampf(old_jt + jt, -max_f, max_f);
			jt = c->jt_accum - old_jt;

			if (jt != 0.0f) {
				hw_vec3 f_imp = vec3_scale(tangent, jt);
				if (ba->inv_mass > 0.0f) {
					ba->vel = vec3_sub(ba->vel, vec3_scale(f_imp, ba->inv_mass));
					ba->ang_vel = vec3_sub(ba->ang_vel, vec3_mul(ba->inv_inertia, vec3_cross(ra, f_imp)));
				}
				if (bb->inv_mass > 0.0f) {
					bb->vel = vec3_add(bb->vel, vec3_scale(f_imp, bb->inv_mass));
					bb->ang_vel = vec3_add(bb->ang_vel, vec3_mul(bb->inv_inertia, vec3_cross(rb, f_imp)));
				}
			}
		}
	}

	// Positional correction (linear projection with slop).
	for (uint32_t ci = 0; ci < w->contact_count; ci++) {
		const hw_physics_contact *c = &w->contacts[ci];
		if (c->penetration <= PHYS_PENETRATION_SLOP) continue;
		hw_physics_body *ba = &w->bodies[c->a];
		hw_physics_body *bb = &w->bodies[c->b];
		float inv_mass_sum = ba->inv_mass + bb->inv_mass;
		if (inv_mass_sum <= 0.0f) continue;

		float corr = ((c->penetration - PHYS_PENETRATION_SLOP) * PHYS_CORRECTION_PERCENT) / inv_mass_sum;
		hw_vec3 shift = vec3_scale(c->normal, corr);
		if (ba->inv_mass > 0.0f) {
			ba->pos = vec3_sub(ba->pos, vec3_scale(shift, ba->inv_mass));
			body_update_aabb(ba);
		}
		if (bb->inv_mass > 0.0f) {
			bb->pos = vec3_add(bb->pos, vec3_scale(shift, bb->inv_mass));
			body_update_aabb(bb);
		}
	}
}

static void update_resting_sleep(hw_physics_world *w, uint32_t *out_sleeping) {
	uint32_t sleeping = 0;
	float lin_sq = PHYS_SLEEP_LINEAR_EPS * PHYS_SLEEP_LINEAR_EPS;
	float ang_sq = PHYS_SLEEP_ANGULAR_EPS * PHYS_SLEEP_ANGULAR_EPS;
	for (uint32_t i = 0; i < w->high_water; i++) {
		hw_physics_body *b = &w->bodies[i];
		if (!b->active || b->type != HW_PHYSICS_BODY_DYNAMIC) continue;
		if (b->sleeping) {
			sleeping++;
			continue;
		}
		if (b->grounded && vec3_len_sq(b->vel) <= lin_sq && vec3_len_sq(b->ang_vel) <= ang_sq) {
			b->settle_ticks++;
			if (b->settle_ticks >= PHYS_SLEEP_TICKS) {
				b->vel.x = 0.0f;
				b->vel.y = 0.0f;
				b->vel.z = 0.0f;
				b->ang_vel.x = 0.0f;
				b->ang_vel.y = 0.0f;
				b->ang_vel.z = 0.0f;
				b->sleeping = 1;
				sleeping++;
			}
		} else {
			b->settle_ticks = 0;
		}
	}
	*out_sleeping = sleeping;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void hw_physics_config_default(hw_physics_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->max_bodies = HW_PHYSICS_DEFAULT_MAX_BODIES;
	cfg->max_pairs = HW_PHYSICS_DEFAULT_MAX_BODIES * 16u;
	cfg->max_contacts = HW_PHYSICS_DEFAULT_MAX_BODIES * 8u;
	cfg->hash_buckets = HW_PHYSICS_DEFAULT_HASH_BUCKETS;
	cfg->max_grid_nodes = HW_PHYSICS_DEFAULT_MAX_BODIES * 8u;
	cfg->cell_size = HW_PHYSICS_DEFAULT_CELL_SIZE;
	cfg->fixed_dt = HW_PHYSICS_DEFAULT_FIXED_DT;
	cfg->gravity.x = 0.0f;
	cfg->gravity.y = HW_PHYSICS_DEFAULT_GRAVITY_Y;
	cfg->gravity.z = 0.0f;
	cfg->solver_iterations = HW_PHYSICS_DEFAULT_SOLVER_ITERATIONS;
	cfg->rest_vel_threshold = 0.0f;
}

void hw_physics_body_desc_default(hw_physics_body_desc *desc) {
	if (!desc) return;
	memset(desc, 0, sizeof(*desc));
	desc->type = HW_PHYSICS_BODY_DYNAMIC;
	desc->shape = HW_PHYSICS_SHAPE_AABB;
	desc->rot.w = 1.0f;
	desc->half_extents.x = 0.5f;
	desc->half_extents.y = 0.5f;
	desc->half_extents.z = 0.5f;
	desc->radius = 0.5f;
	desc->mass = 1.0f;
	desc->restitution = 0.0f;
	desc->friction = 0.5f;
	desc->linear_damping = 0.01f;
	desc->angular_damping = 0.02f;
	desc->gravity_scale = 1.0f;
}

int hw_physics_world_init(hw_physics_world *world, const hw_physics_config *cfg) {
	if (!world || !cfg) return -1;
	if (cfg->max_bodies == 0u || cfg->cell_size <= 0.0f || cfg->fixed_dt <= 0.0f) return -1;

	uint32_t buckets = cfg->hash_buckets ? cfg->hash_buckets : HW_PHYSICS_DEFAULT_HASH_BUCKETS;
	if (!is_power_of_two(buckets)) return -1;

	uint32_t max_pairs = cfg->max_pairs ? cfg->max_pairs : cfg->max_bodies * 16u;
	uint32_t max_contacts = cfg->max_contacts ? cfg->max_contacts : cfg->max_bodies * 8u;
	uint32_t max_grid_nodes = cfg->max_grid_nodes ? cfg->max_grid_nodes : cfg->max_bodies * 8u;
	uint32_t solver_iters = cfg->solver_iterations ? cfg->solver_iterations : HW_PHYSICS_DEFAULT_SOLVER_ITERATIONS;

	memset(world, 0, sizeof(*world));
	world->max_bodies = cfg->max_bodies;
	world->max_pairs = max_pairs;
	world->max_contacts = max_contacts;
	world->hash_buckets = buckets;
	world->hash_mask = buckets - 1u;
	world->max_grid_nodes = max_grid_nodes;
	world->solver_iterations = solver_iters;
	world->cell_size = cfg->cell_size;
	world->inv_cell_size = 1.0f / cfg->cell_size;
	world->fixed_dt = cfg->fixed_dt;
	world->fixed_dt_d = (double)cfg->fixed_dt;
	world->gravity = cfg->gravity;

	if (cfg->rest_vel_threshold > 0.0f) {
		world->rest_vel_threshold = cfg->rest_vel_threshold;
	} else {
		float g_mag = vec3_len(cfg->gravity);
		world->rest_vel_threshold = (g_mag > 0.0f) ? (2.0f * g_mag * cfg->fixed_dt) : 0.25f;
	}

	// Allocate all slabs once. Extra +1 bucket on cell_heads/cell_stamps holds oversized bodies.
	world->bodies = calloc(world->max_bodies, sizeof(*world->bodies));
	world->free_stack = malloc((size_t)world->max_bodies * sizeof(*world->free_stack));
	world->cell_heads = malloc(((size_t)world->hash_buckets + 1u) * sizeof(*world->cell_heads));
	world->cell_stamps = calloc((size_t)world->hash_buckets + 1u, sizeof(*world->cell_stamps));
	world->grid_nodes = malloc((size_t)world->max_grid_nodes * sizeof(*world->grid_nodes));
	world->seen_stamp = calloc(world->max_bodies, sizeof(*world->seen_stamp));
	world->pairs = malloc((size_t)world->max_pairs * sizeof(*world->pairs));
	world->contacts = malloc((size_t)world->max_contacts * sizeof(*world->contacts));

	if (!world->bodies || !world->free_stack || !world->cell_heads || !world->cell_stamps || !world->grid_nodes ||
	    !world->seen_stamp || !world->pairs || !world->contacts) {
		hw_physics_world_free(world);
		return -1;
	}

	// Populate free stack so slot 0 is allocated first.
	for (uint32_t i = 0; i < world->max_bodies; i++) {
		world->free_stack[i] = world->max_bodies - 1u - i;
	}
	world->free_top = world->max_bodies;
	world->grid_dirty = 1;
	return 0;
}

void hw_physics_world_free(hw_physics_world *world) {
	if (!world) return;
	free(world->bodies);
	free(world->free_stack);
	free(world->cell_heads);
	free(world->cell_stamps);
	free(world->grid_nodes);
	free(world->seen_stamp);
	free(world->pairs);
	free(world->contacts);
	memset(world, 0, sizeof(*world));
}

int hw_physics_world_add_body(hw_physics_world *world, const hw_physics_body_desc *desc, uint32_t *out_body_id) {
	if (!world || !desc || !world->bodies) return -1;
	if (world->free_top == 0u) return -1;
	if (desc->shape == HW_PHYSICS_SHAPE_AABB) {
		if (desc->half_extents.x <= 0.0f || desc->half_extents.y <= 0.0f || desc->half_extents.z <= 0.0f) return -1;
	} else if (desc->shape == HW_PHYSICS_SHAPE_SPHERE) {
		if (desc->radius <= 0.0f) return -1;
	} else {
		return -1;
	}
	if (desc->type == HW_PHYSICS_BODY_DYNAMIC && desc->mass <= 0.0f) return -1;

	uint32_t slot = world->free_stack[--world->free_top];
	hw_physics_body *b = &world->bodies[slot];
	memset(b, 0, sizeof(*b));

	b->id = slot + 1u;
	b->entity_id = desc->entity_id;
	b->user_data = desc->user_data;
	b->type = desc->type;
	b->shape = desc->shape;
	b->pos = desc->pos;
	b->rot = quat_normalize(desc->rot);
	b->vel = (desc->type == HW_PHYSICS_BODY_STATIC) ? (hw_vec3){0.0f, 0.0f, 0.0f} : desc->vel;
	b->ang_vel = (desc->type == HW_PHYSICS_BODY_STATIC) ? (hw_vec3){0.0f, 0.0f, 0.0f} : desc->ang_vel;
	b->half_extents = desc->half_extents;
	b->radius = desc->radius;
	b->restitution = phys_clampf(desc->restitution, 0.0f, 1.0f);
	b->friction = phys_maxf(desc->friction, 0.0f);
	b->linear_damping = phys_maxf(desc->linear_damping, 0.0f);
	b->angular_damping = phys_maxf(desc->angular_damping, 0.0f);
	b->gravity_scale = desc->gravity_scale;

	if (desc->type == HW_PHYSICS_BODY_DYNAMIC) {
		b->mass = desc->mass;
		b->inv_mass = 1.0f / desc->mass;
		if (desc->shape == HW_PHYSICS_SHAPE_SPHERE) {
			float I = 0.4f * desc->mass * desc->radius * desc->radius;
			b->inertia.x = I;
			b->inertia.y = I;
			b->inertia.z = I;
		} else {
			float sx = 2.0f * desc->half_extents.x;
			float sy = 2.0f * desc->half_extents.y;
			float sz = 2.0f * desc->half_extents.z;
			float c = desc->mass / 12.0f;
			b->inertia.x = c * (sy * sy + sz * sz);
			b->inertia.y = c * (sx * sx + sz * sz);
			b->inertia.z = c * (sx * sx + sy * sy);
		}
		b->inv_inertia.x = (b->inertia.x > 0.0f) ? (1.0f / b->inertia.x) : 0.0f;
		b->inv_inertia.y = (b->inertia.y > 0.0f) ? (1.0f / b->inertia.y) : 0.0f;
		b->inv_inertia.z = (b->inertia.z > 0.0f) ? (1.0f / b->inertia.z) : 0.0f;
	}

	b->active = 1;
	body_update_aabb(b);

	world->active_bodies++;
	if (slot + 1u > world->high_water) world->high_water = slot + 1u;
	world->grid_dirty = 1;
	if (out_body_id) *out_body_id = b->id;
	return 0;
}

int hw_physics_world_remove_body(hw_physics_world *world, uint32_t body_id) {
	if (!world || !world->bodies || body_id == HW_PHYSICS_BODY_NONE) return -1;
	uint32_t slot = body_id - 1u;
	if (slot >= world->max_bodies || !world->bodies[slot].active) return -1;

	world->bodies[slot].active = 0;
	world->free_stack[world->free_top++] = slot;
	world->active_bodies--;
	world->grid_dirty = 1;

	// Wake sleeping bodies in case their support was just removed.
	for (uint32_t i = 0; i < world->high_water; i++) {
		if (world->bodies[i].active && world->bodies[i].sleeping) body_wake(&world->bodies[i]);
	}
	return 0;
}

hw_physics_body *hw_physics_world_get_body(hw_physics_world *world, uint32_t body_id) {
	if (!world || !world->bodies || body_id == HW_PHYSICS_BODY_NONE) return NULL;
	uint32_t slot = body_id - 1u;
	if (slot >= world->max_bodies || !world->bodies[slot].active) return NULL;
	return &world->bodies[slot];
}

const hw_physics_body *hw_physics_world_get_body_const(const hw_physics_world *world, uint32_t body_id) {
	if (!world || !world->bodies || body_id == HW_PHYSICS_BODY_NONE) return NULL;
	uint32_t slot = body_id - 1u;
	if (slot >= world->max_bodies || !world->bodies[slot].active) return NULL;
	return &world->bodies[slot];
}

int hw_physics_world_apply_force(hw_physics_world *world, uint32_t body_id, hw_vec3 force) {
	hw_physics_body *b = hw_physics_world_get_body(world, body_id);
	if (!b || b->type != HW_PHYSICS_BODY_DYNAMIC) return -1;
	b->force = vec3_add(b->force, force);
	body_wake(b);
	return 0;
}

int hw_physics_world_apply_torque(hw_physics_world *world, uint32_t body_id, hw_vec3 torque) {
	hw_physics_body *b = hw_physics_world_get_body(world, body_id);
	if (!b || b->type != HW_PHYSICS_BODY_DYNAMIC) return -1;
	b->torque = vec3_add(b->torque, torque);
	body_wake(b);
	return 0;
}

int hw_physics_world_apply_impulse(hw_physics_world *world, uint32_t body_id, hw_vec3 impulse) {
	hw_physics_body *b = hw_physics_world_get_body(world, body_id);
	if (!b || b->type != HW_PHYSICS_BODY_DYNAMIC) return -1;
	b->vel = vec3_add(b->vel, vec3_scale(impulse, b->inv_mass));
	body_wake(b);
	return 0;
}

int hw_physics_world_set_velocity(hw_physics_world *world, uint32_t body_id, hw_vec3 vel, hw_vec3 ang_vel) {
	hw_physics_body *b = hw_physics_world_get_body(world, body_id);
	if (!b || b->type == HW_PHYSICS_BODY_STATIC) return -1;
	b->vel = vel;
	b->ang_vel = ang_vel;
	body_wake(b);
	return 0;
}

int hw_physics_world_step(hw_physics_world *world, uint64_t tick) {
	if (!world || !world->bodies) return -1;
	const float dt = world->fixed_dt;

	// 1) Integrate velocities and poses (symplectic Euler).
	for (uint32_t i = 0; i < world->high_water; i++) {
		hw_physics_body *b = &world->bodies[i];
		if (!b->active || b->type == HW_PHYSICS_BODY_STATIC) continue;
		if (b->type == HW_PHYSICS_BODY_DYNAMIC && b->sleeping) continue;
		b->grounded = 0;

		if (b->type == HW_PHYSICS_BODY_DYNAMIC) {
			hw_vec3 acc = vec3_add(vec3_scale(world->gravity, b->gravity_scale), vec3_scale(b->force, b->inv_mass));
			b->vel = vec3_add(b->vel, vec3_scale(acc, dt));
			b->ang_vel = vec3_add(b->ang_vel, vec3_scale(vec3_mul(b->torque, b->inv_inertia), dt));

			float lin_damp = phys_clampf(1.0f - b->linear_damping * dt, 0.0f, 1.0f);
			float ang_damp = phys_clampf(1.0f - b->angular_damping * dt, 0.0f, 1.0f);
			b->vel = vec3_scale(b->vel, lin_damp);
			b->ang_vel = vec3_scale(b->ang_vel, ang_damp);

			b->force.x = 0.0f;
			b->force.y = 0.0f;
			b->force.z = 0.0f;
			b->torque.x = 0.0f;
			b->torque.y = 0.0f;
			b->torque.z = 0.0f;
		}

		// Both DYNAMIC (awake) and KINEMATIC bodies integrate position and orientation.
		b->pos = vec3_add(b->pos, vec3_scale(b->vel, dt));
		b->rot = quat_integrate(b->rot, b->ang_vel, dt);
		body_update_aabb(b);
	}

	// 2) Rebuild spatial hash grid and collect broadphase candidate pairs.
	grid_rebuild(world);
	broadphase_collect_pairs(world);

	// 3) Narrowphase + iterative impulse resolution + positional correction.
	narrowphase_build_contacts(world);
	solve_contacts(world);

	// 4) Update resting-contact sleep state.
	uint32_t sleeping = 0;
	update_resting_sleep(world, &sleeping);

	// 5) Advance deterministic simulation clock strictly from integer tick counter.
	world->tick = tick;
	world->sim_time = (double)tick * world->fixed_dt_d;

	world->last_stats.tick = world->tick;
	world->last_stats.sim_time = world->sim_time;
	world->last_stats.active_bodies = world->active_bodies;
	world->last_stats.sleeping_bodies = sleeping;
	world->last_stats.broadphase_pairs = world->pair_count;
	world->last_stats.contacts = world->contact_count;
	world->last_stats.grid_nodes_used = world->grid_node_count;
	return 0;
}

uint32_t hw_physics_world_advance(hw_physics_world *world, double elapsed_s, uint32_t max_substeps) {
	if (!world || !world->bodies || elapsed_s <= 0.0) return 0u;
	world->accumulator += elapsed_s;

	const double dt = world->fixed_dt_d;
	const double eps = dt * 1.0e-6;
	uint32_t steps = 0u;

	while (world->accumulator + eps >= dt) {
		if (max_substeps > 0u && steps >= max_substeps) {
			// Prevent spiral of death when caller caps substeps.
			if (world->accumulator > dt) world->accumulator = dt;
			break;
		}
		world->accumulator -= dt;
		if (world->accumulator < 0.0) world->accumulator = 0.0;
		if (hw_physics_world_step(world, world->tick + 1u) != 0) break;
		steps++;
	}
	return steps;
}

static size_t query_scan_bucket(hw_physics_world *w, uint32_t bucket, hw_aabb region, uint32_t gen, uint32_t *out_ids,
                                size_t max_out, size_t count) {
	if (w->cell_stamps[bucket] != w->grid_stamp) return count;
	for (int32_t node = w->cell_heads[bucket]; node >= 0; node = w->grid_nodes[node].next) {
		uint32_t idx = w->grid_nodes[node].body_idx;
		if (w->seen_stamp[idx] == gen) continue;
		w->seen_stamp[idx] = gen;
		const hw_physics_body *b = &w->bodies[idx];
		if (!b->active || !aabb_overlaps(b->aabb, region)) continue;
		if (out_ids && count < max_out) out_ids[count] = b->id;
		count++;
	}
	return count;
}

size_t hw_physics_world_query_aabb(hw_physics_world *world, hw_aabb region, uint32_t *out_ids, size_t max_out) {
	if (!world || !world->bodies) return 0u;
	if (region.min.x > region.max.x || region.min.y > region.max.y || region.min.z > region.max.z) return 0u;

	if (world->grid_dirty) grid_rebuild(world);

	int32_t x0, y0, z0, x1, y1, z1;
	grid_cell_bounds(world, region, &x0, &y0, &z0, &x1, &y1, &z1);
	uint64_t span = grid_span_count(x0, y0, z0, x1, y1, z1);

	// Fall back to linear scan when the query box spans more cells than active bodies.
	if (span > PHYS_LARGE_CELL_LIMIT && span > (uint64_t)world->active_bodies) {
		size_t count = 0;
		for (uint32_t i = 0; i < world->high_water; i++) {
			const hw_physics_body *b = &world->bodies[i];
			if (!b->active || !aabb_overlaps(b->aabb, region)) continue;
			if (out_ids && count < max_out) out_ids[count] = b->id;
			count++;
		}
		return count;
	}

	uint32_t gen = world_next_seen_gen(world);
	size_t count = 0;
	for (int32_t cz = z0; cz <= z1; cz++) {
		for (int32_t cy = y0; cy <= y1; cy++) {
			for (int32_t cx = x0; cx <= x1; cx++) {
				count = query_scan_bucket(world, grid_hash(world, cx, cy, cz), region, gen, out_ids, max_out, count);
			}
		}
	}
	count = query_scan_bucket(world, world->hash_buckets, region, gen, out_ids, max_out, count);
	return count;
}

void hw_physics_world_last_stats(const hw_physics_world *world, hw_physics_step_stats *out_stats) {
	if (!world || !out_stats) return;
	*out_stats = world->last_stats;
}

double hw_physics_world_sim_time(const hw_physics_world *world) {
	if (!world) return 0.0;
	return world->sim_time;
}
