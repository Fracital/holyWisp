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
#define HW_PHYSICS_DEFAULT_SOLVER_ITERATIONS 8u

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
} hw_physics_body_desc;

typedef struct hw_physics_body {
	uint32_t id;
	uint32_t entity_id;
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
	uint32_t settle_ticks;
	uint8_t active;
	uint8_t sleeping;
	uint8_t grounded;
} hw_physics_body;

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

	hw_physics_step_stats last_stats;
} hw_physics_world;

// Fill cfg with deterministic defaults (1/60 s step, 1024 bodies, 4096 hash buckets).
void hw_physics_config_default(hw_physics_config *cfg);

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
