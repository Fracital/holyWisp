/*
 * engine/physics.h - deterministic fixed-timestep 3D physics core for holyWisp's Roblox engine.
 *
 * Designed for server-authoritative place simulation:
 *   - Fixed timestep (default 1/60 s) driven exclusively by an integer tick counter and an
 *     explicit accumulator; simulation time never reads the wall clock, so two workers running
 *     the same place produce bit-for-bit identical state.
 *   - Rigid bodies with gravity, linear/angular velocity, quaternion orientation integration,
 *     diagonal mass/inertia, and linear/angular damping.
 *   - Broadphase spatial hash grid + AABB/sphere narrowphase + sequential-impulse solver with
 *     restitution, Coulomb friction, positional correction, and a resting-contact settling rule.
 *   - Allocation-free steady state: all slabs, spatial hash buckets/nodes, pair buffers, and
 *     contact manifolds are allocated once in hw_physics_world_init() and reused across ticks.
 *
 * Threading: owned by a single simulation/worker thread, or guarded by the caller's room lock.
 */
#ifndef HOLYWISP_ENGINE_PHYSICS_H
#define HOLYWISP_ENGINE_PHYSICS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Sentinel body ID representing no body.
#define HW_PHYSICS_BODY_NONE 0u

// Default simulation parameters.
#define HW_PHYSICS_DEFAULT_MAX_BODIES        1024u
#define HW_PHYSICS_DEFAULT_HASH_BUCKETS      4096u
#define HW_PHYSICS_DEFAULT_CELL_SIZE         4.0f
#define HW_PHYSICS_DEFAULT_FIXED_DT          (1.0f / 60.0f)
#define HW_PHYSICS_DEFAULT_GRAVITY_Y         (-9.81f)
#define HW_PHYSICS_ROBLOX_GRAVITY_Y          (-196.2f)
#define HW_PHYSICS_DEFAULT_SOLVER_ITERATIONS 8u

// Body behavior flags (bitmask on hw_physics_body_desc.flags / hw_physics_body.flags).
#define HW_PHYSICS_FLAG_TRIGGER  (1u << 0) // CanCollide=false, CanTouch=true sensor body.
#define HW_PHYSICS_FLAG_NO_TOUCH (1u << 1) // CanTouch=false; suppresses contact begin/end events.
#define HW_PHYSICS_FLAG_NO_QUERY (1u << 2) // CanQuery=false; skipped by raycasts.

// Raycast filter flags for hw_physics_world_raycast_ex().
#define HW_PHYSICS_RAY_IGNORE_TRIGGERS (1u << 0) // Skip HW_PHYSICS_FLAG_TRIGGER bodies.

// RaycastParams.FilterType equivalent for hw_physics_world_raycast_params().
typedef enum hw_physics_filter_mode {
	HW_PHYSICS_FILTER_EXCLUDE = 0, // Skip bodies whose instance_ref is in filter_refs.
	HW_PHYSICS_FILTER_INCLUDE = 1, // Only test bodies whose instance_ref is in filter_refs.
} hw_physics_filter_mode;

typedef struct hw_physics_raycast_params {
	hw_physics_filter_mode filter_mode;
	const int64_t *filter_refs;
	size_t filter_count;
	uint32_t ignore_user_id;
	uint32_t ray_flags; // Bitmask of HW_PHYSICS_RAY_*.
} hw_physics_raycast_params;

typedef struct hw_vec3 {
	float x;
	float y;
	float z;
} hw_vec3;

typedef struct hw_quat {
	float x;
	float y;
	float z;
	float w;
} hw_quat;

typedef struct hw_aabb {
	hw_vec3 min;
	hw_vec3 max;
} hw_aabb;

typedef enum hw_physics_shape_kind {
	HW_PHYSICS_SHAPE_AABB = 0,
	HW_PHYSICS_SHAPE_SPHERE = 1,
} hw_physics_shape_kind;

typedef enum hw_physics_body_type {
	HW_PHYSICS_BODY_STATIC = 0,
	HW_PHYSICS_BODY_DYNAMIC = 1,
	HW_PHYSICS_BODY_KINEMATIC = 2,
} hw_physics_body_type;

typedef struct hw_physics_config {
	uint32_t max_bodies;        // Maximum simultaneous bodies (>= 1).
	uint32_t max_pairs;         // Pre-allocated broadphase pair capacity (0 => max_bodies * 16).
	uint32_t max_contacts;      // Pre-allocated narrowphase contact capacity (0 => max_bodies * 8).
	uint32_t hash_buckets;      // Spatial hash bucket count (power of 2; 0 => default 4096).
	uint32_t max_grid_nodes;    // Pre-allocated spatial hash node pool (0 => max_bodies * 8).
	float cell_size;            // Spatial hash cell edge length (> 0.0f).
	float fixed_dt;             // Fixed simulation step in seconds (> 0.0f, default 1/60).
	hw_vec3 gravity;            // Constant world acceleration (default (0, -9.81, 0)).
	uint32_t solver_iterations; // Sequential impulse solver iterations per step (>= 1).
	float rest_vel_threshold;   // Restitution cutoff speed (0.0f => auto 2 * |g| * dt).
} hw_physics_config;

typedef struct hw_physics_body_desc {
	uint32_t entity_id;
	int64_t instance_ref; // Optional Roblox instance ref (0 = unset); indexed in O(1).
	void *user_data;
	hw_physics_body_type type;
	hw_physics_shape_kind shape;
	hw_vec3 pos;
	hw_quat rot;
	hw_vec3 vel;
	hw_vec3 ang_vel;
	hw_vec3 half_extents; // Used when shape == HW_PHYSICS_SHAPE_AABB (all components > 0).
	float radius;         // Used when shape == HW_PHYSICS_SHAPE_SPHERE (> 0).
	float mass;           // Mass in kg (> 0 for DYNAMIC; ignored for STATIC/KINEMATIC).
	float restitution;    // Bounciness in [0, 1].
	float friction;       // Coulomb friction coefficient (>= 0).
	float linear_damping; // Linear velocity damping per second (>= 0).
	float angular_damping;
	float gravity_scale; // Multiplier on world gravity (default 1.0f).
	uint32_t flags;      // Bitmask of HW_PHYSICS_FLAG_*.
} hw_physics_body_desc;

typedef struct hw_physics_body {
	uint32_t id;
	uint32_t entity_id;
	int64_t instance_ref;
	void *user_data;
	hw_physics_body_type type;
	hw_physics_shape_kind shape;
	hw_vec3 pos;
	hw_quat rot;
	hw_vec3 vel;
	hw_vec3 ang_vel;
	hw_vec3 force;
	hw_vec3 torque;
	hw_vec3 half_extents;
	float radius;
	float mass;
	float inv_mass;
	hw_vec3 inertia;
	hw_vec3 inv_inertia;
	float restitution;
	float friction;
	float linear_damping;
	float angular_damping;
	float gravity_scale;
	hw_aabb aabb;
	uint32_t flags;
	uint32_t gen; // Incremented on each slot reuse so stale overlaps never alias.
	uint32_t settle_ticks;
	uint8_t active;
	uint8_t sleeping;
	uint8_t grounded;
} hw_physics_body;

typedef enum hw_physics_contact_event {
	HW_PHYSICS_CONTACT_BEGIN = 0,
	HW_PHYSICS_CONTACT_END = 1,
} hw_physics_contact_event;

typedef void (*hw_physics_contact_cb)(void *ctx, hw_physics_contact_event event, uint32_t body_a_user_id,
                                      uint32_t body_b_user_id, hw_vec3 normal, float depth);

typedef struct hw_physics_overlap_entry {
	uint32_t a;
	uint32_t b;
	uint32_t a_entity_id;
	uint32_t b_entity_id;
	uint32_t a_gen;
	uint32_t b_gen;
	hw_vec3 normal;
	float depth;
	uint8_t matched;
} hw_physics_overlap_entry;

typedef struct hw_physics_raycast_hit {
	uint32_t body_id;
	uint32_t entity_id;
	hw_vec3 pos;
	hw_vec3 normal;
	float dist;
} hw_physics_raycast_hit;

typedef struct hw_physics_step_stats {
	uint64_t tick;
	double sim_time;
	uint32_t active_bodies;
	uint32_t sleeping_bodies;
	uint32_t broadphase_pairs;
	uint32_t contacts;
	uint32_t grid_nodes_used;
} hw_physics_step_stats;

// Internal scratch types (exposed for flat embedding in hw_physics_world).
typedef struct hw_physics_grid_node {
	uint32_t body_idx;
	int32_t next;
} hw_physics_grid_node;

typedef struct hw_physics_pair {
	uint32_t a;
	uint32_t b;
} hw_physics_pair;

typedef struct hw_physics_contact {
	uint32_t a;
	uint32_t b;
	hw_vec3 normal; // Unit normal pointing from body A toward body B.
	hw_vec3 point;  // World-space contact point.
	float penetration;
	float restitution;
	float vel_bias;
	float friction;
	float jn_accum;
	float jt_accum;
} hw_physics_contact;

// Deterministic physics world. Zero-initialize before hw_physics_world_init().
typedef struct hw_physics_world {
	uint32_t max_bodies;
	uint32_t active_bodies;
	uint32_t high_water; // Highest allocated body slot + 1 (bounds iteration).
	uint32_t max_pairs;
	uint32_t max_contacts;
	uint32_t hash_buckets;
	uint32_t hash_mask;
	uint32_t max_grid_nodes;
	uint32_t solver_iterations;

	float cell_size;
	float inv_cell_size;
	float fixed_dt;
	double fixed_dt_d;
	double accumulator;
	hw_vec3 gravity;
	float rest_vel_threshold;

	uint64_t tick;
	double sim_time;
	uint32_t grid_stamp;
	uint32_t seen_gen;
	uint8_t grid_dirty;

	// Pre-allocated slabs (allocated once in hw_physics_world_init, freed in hw_physics_world_free).
	hw_physics_body *bodies;
	uint32_t *free_stack;
	uint32_t free_top;

	int32_t *cell_heads;
	uint32_t *cell_stamps;
	hw_physics_grid_node *grid_nodes;
	uint32_t grid_node_count;

	uint32_t *seen_stamp;
	hw_physics_pair *pairs;
	uint32_t pair_count;
	hw_physics_contact *contacts;
	uint32_t contact_count;

	// Pre-allocated O(1) open-addressed table mapping non-zero instance_ref -> body slot + 1.
	uint32_t *ref_ht_slots;
	uint32_t ref_ht_cap;
	uint32_t ref_ht_mask;

	// Pre-allocated overlap tracking for deterministic contact begin/end callbacks.
	hw_physics_overlap_entry *prev_overlaps;
	uint32_t prev_overlap_count;
	hw_physics_overlap_entry *curr_overlaps;
	uint32_t curr_overlap_count;
	int32_t *overlap_heads;
	uint32_t *overlap_stamps;
	int32_t *overlap_next;
	uint32_t overlap_stamp;

	hw_physics_contact_cb contact_cb;
	void *contact_cb_ctx;

	hw_physics_step_stats last_stats;
} hw_physics_world;

// Fill cfg with deterministic defaults (1/60 s step, 1024 bodies, 4096 hash buckets).
void hw_physics_config_default(hw_physics_config *cfg);

// Fill cfg with Roblox-authentic defaults (same as default except gravity.y = -196.2 studs/s^2).
void hw_physics_config_roblox(hw_physics_config *cfg);

// Fill desc with sensible dynamic AABB defaults (unit box, mass 1, identity rotation).
void hw_physics_body_desc_default(hw_physics_body_desc *desc);

// Allocate all world slabs and scratch buffers once. Returns 0 on success, -1 on invalid cfg/OOM.
int hw_physics_world_init(hw_physics_world *world, const hw_physics_config *cfg);

// Release all memory owned by world and reset it to zero. Safe on NULL or zeroed struct.
void hw_physics_world_free(hw_physics_world *world);

// Add a body to the world (zero heap allocation). Writes the 1-based body ID to *out_body_id if non-NULL.
// Returns 0 on success, -1 if invalid descriptor or world is at max_bodies capacity.
int hw_physics_world_add_body(hw_physics_world *world, const hw_physics_body_desc *desc, uint32_t *out_body_id);

// Remove a body by ID (zero heap allocation). Returns 0 on success, -1 if not found.
int hw_physics_world_remove_body(hw_physics_world *world, uint32_t body_id);

// Look up an active body by ID in O(1). Returns NULL if invalid or removed.
hw_physics_body *hw_physics_world_get_body(hw_physics_world *world, uint32_t body_id);
const hw_physics_body *hw_physics_world_get_body_const(const hw_physics_world *world, uint32_t body_id);

// Apply external force, torque, or instantaneous linear impulse to a dynamic body (wakes it).
int hw_physics_world_apply_force(hw_physics_world *world, uint32_t body_id, hw_vec3 force);
int hw_physics_world_apply_torque(hw_physics_world *world, uint32_t body_id, hw_vec3 torque);
int hw_physics_world_apply_impulse(hw_physics_world *world, uint32_t body_id, hw_vec3 impulse);

// Directly set linear and angular velocity (wakes dynamic bodies).
int hw_physics_world_set_velocity(hw_physics_world *world, uint32_t body_id, hw_vec3 vel, hw_vec3 ang_vel);

// Body-prefixed aliases for Roblox BodyVelocity / LinearVelocity / impulse / CFrame helpers.
int hw_physics_body_set_velocity(hw_physics_world *world, uint32_t body_id, hw_vec3 vel, hw_vec3 ang_vel);
int hw_physics_body_apply_impulse(hw_physics_world *world, uint32_t body_id, hw_vec3 impulse);
int hw_physics_body_set_cframe(hw_physics_world *world, uint32_t body_id, hw_vec3 pos, hw_quat rot);

// O(1) Roblox instance_ref / user_data association helpers.
int hw_physics_body_set_instance_ref(hw_physics_world *world, uint32_t body_id, int64_t instance_ref);
int64_t hw_physics_body_get_instance_ref(const hw_physics_world *world, uint32_t body_id);
int hw_physics_body_set_user_data(hw_physics_world *world, uint32_t body_id, void *user_data);
void *hw_physics_body_get_user_data(const hw_physics_world *world, uint32_t body_id);
uint32_t hw_physics_world_find_by_ref(const hw_physics_world *world, int64_t instance_ref);

// Sync position and linear velocity of a body (e.g. kinematic player character). Wakes dynamic bodies.
int hw_physics_body_set_pos_vel(hw_physics_world *world, uint32_t body_id, hw_vec3 pos, hw_vec3 vel);

// Teleport/sync position and orientation without changing linear velocity. Wakes dynamic bodies.
int hw_physics_body_set_pos_rot(hw_physics_world *world, uint32_t body_id, hw_vec3 pos, hw_quat rot);

// Update a body's HW_PHYSICS_FLAG_* bitmask at runtime (e.g. CanCollide/CanTouch/CanQuery toggle).
int hw_physics_body_set_flags(hw_physics_world *world, uint32_t body_id, uint32_t flags);

// Resize a body at runtime (updates half_extents for AABB or radius for SPHERE, inertia, and AABB).
int hw_physics_body_set_size(hw_physics_world *world, uint32_t body_id, hw_vec3 half_extents, float radius);

// Switch a body's type at runtime (e.g. BasePart.Anchored true/false).
// For DYNAMIC, uses `mass` if > 0, else falls back to the body's previous mass. Returns -1 on error.
int hw_physics_body_set_type(hw_physics_world *world, uint32_t body_id, hw_physics_body_type type, float mass);

// Read a body's position, linear velocity, and orientation (any out pointer may be NULL).
int hw_physics_body_get_state(const hw_physics_world *world, uint32_t body_id, hw_vec3 *out_pos, hw_vec3 *out_vel,
                              hw_quat *out_rot);

// Register (or clear with NULL) the deterministic begin/end overlap callback fired at end of step.
void hw_physics_world_set_contact_cb(hw_physics_world *world, hw_physics_contact_cb cb, void *ctx);

// Return entity_ids of all bodies currently overlapping `body_id` (BasePart:GetTouchingParts).
// Writes up to `max_out` entries to `out_entity_ids` and returns the total touching count.
size_t hw_physics_world_get_touching(const hw_physics_world *world, uint32_t body_id, uint32_t *out_entity_ids,
                                     size_t max_out);

// Query all active bodies intersecting the sphere `(center, radius)` via the spatial hash grid.
// Skips `ignore_user_id` (when non-zero) and bodies with HW_PHYSICS_FLAG_NO_QUERY. Zero allocations.
size_t hw_physics_world_overlap_sphere(hw_physics_world *world, hw_vec3 center, float radius, uint32_t ignore_user_id,
                                       uint32_t *out_ids, size_t max_out);

// Query all active bodies overlapping the axis-aligned box `(center, half_extents)` via the spatial hash grid.
// Skips `ignore_user_id` (when non-zero) and bodies with HW_PHYSICS_FLAG_NO_QUERY. Zero allocations.
size_t hw_physics_world_overlap_box(hw_physics_world *world, hw_vec3 center, hw_vec3 half_extents,
                                    uint32_t ignore_user_id, uint32_t *out_ids, size_t max_out);

// Cast a ray from `origin` along `dir` up to `max_dist`, skipping bodies matching `ignore_user_id`
// (when non-zero) or carrying HW_PHYSICS_FLAG_NO_QUERY. Returns 1 on hit, 0 on miss, -1 on error.
int hw_physics_world_raycast(hw_physics_world *world, hw_vec3 origin, hw_vec3 dir, float max_dist,
                             uint32_t ignore_user_id, hw_physics_raycast_hit *hit_out);

// Extended raycast accepting HW_PHYSICS_RAY_* filter flags (e.g. HW_PHYSICS_RAY_IGNORE_TRIGGERS).
int hw_physics_world_raycast_ex(hw_physics_world *world, hw_vec3 origin, hw_vec3 dir, float max_dist,
                                uint32_t ignore_user_id, uint32_t ray_flags, hw_physics_raycast_hit *hit_out);

// Full RaycastParams raycast supporting Include/Exclude instance_ref lists and trigger filtering.
// Returns 1 on hit, 0 on miss, -1 on error.
int hw_physics_world_raycast_params(hw_physics_world *world, hw_vec3 origin, hw_vec3 dir, float max_dist,
                                    const hw_physics_raycast_params *params, hw_physics_raycast_hit *hit_out);

// Apply radial Explosion impulse & velocity kick to all dynamic bodies within `blast_radius` of `center`.
// Falloff scales linearly with distance from `center`; returns count of affected dynamic bodies.
size_t hw_physics_world_explosion(hw_physics_world *world, hw_vec3 center, float blast_radius, float blast_pressure);

// Apply a Roblox BodyVelocity/LinearVelocity force step toward `target_vel` clamped by `max_force`.
int hw_physics_body_drive_velocity(hw_physics_world *world, uint32_t body_id, hw_vec3 target_vel, hw_vec3 max_force);

// Sweep a sphere of `radius` from `origin` along `dir` up to `max_dist` (Workspace:Spherecast).
// Returns 1 on hit (hit_out->dist is sweep travel, hit_out->pos is surface point), 0 on miss, -1 on error.
int hw_physics_world_sweep_sphere(hw_physics_world *world, hw_vec3 origin, float radius, hw_vec3 dir, float max_dist,
                                  uint32_t ignore_user_id, uint32_t ray_flags, hw_physics_raycast_hit *hit_out);

// Advance the simulation by exactly one fixed timestep (`fixed_dt`) at integer `tick`.
// Simulation time is derived solely from `tick * fixed_dt` (never wall clock). Zero allocations.
int hw_physics_world_step(hw_physics_world *world, uint64_t tick);

// Feed `elapsed_s` into the fixed-timestep accumulator and run `hw_physics_world_step()` for each
// complete `fixed_dt` slice (up to `max_substeps`, or unlimited when 0). Returns ticks executed.
uint32_t hw_physics_world_advance(hw_physics_world *world, double elapsed_s, uint32_t max_substeps);

// Query all active bodies whose AABB overlaps `region` via the spatial hash grid.
// Writes up to `max_out` unique body IDs into `out_ids` and returns the total matching count.
// Zero heap allocations.
size_t hw_physics_world_query_aabb(hw_physics_world *world, hw_aabb region, uint32_t *out_ids, size_t max_out);

// Copy the telemetry counters from the most recent step.
void hw_physics_world_last_stats(const hw_physics_world *world, hw_physics_step_stats *out_stats);

// Return the deterministic simulation time in seconds (`tick * fixed_dt`).
double hw_physics_world_sim_time(const hw_physics_world *world);

#ifdef __cplusplus
}
#endif

#endif
