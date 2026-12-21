/*
 * tests/test_physics.c - unit tests for the deterministic fixed-timestep 3D physics core
 * (src/engine/physics.{h,c}).
 *
 * Verifies:
 *   - Config validation, body slab lifecycle, and O(1) slot reuse
 *   - Falling part reaching expected resting height and settling without jitter
 *   - Restitution bounce height and resting-contact settling
 *   - Coulomb friction deceleration and quaternion angular integration
 *   - Frame-rate independence: 30 Hz vs 120 Hz accumulator yields bit-for-bit identical state
 *   - Spatial hash grid AABB queries (including oversized baseplates) and sphere-sphere collisions
 *   - Zero heap allocations in steady-state stepping and AABB queries
 */
#include "engine/physics.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __GLIBC__
#include <malloc.h>
#endif

static float fabsf_local(float x) {
	return x < 0.0f ? -x : x;
}

static void add_floor(hw_physics_world *w, float top_y, float restitution, float friction, uint32_t *out_id) {
	hw_physics_body_desc floor;
	hw_physics_body_desc_default(&floor);
	floor.type = HW_PHYSICS_BODY_STATIC;
	floor.shape = HW_PHYSICS_SHAPE_AABB;
	floor.half_extents = (hw_vec3){128.0f, 1.0f, 128.0f};
	floor.pos = (hw_vec3){0.0f, top_y - 1.0f, 0.0f};
	floor.restitution = restitution;
	floor.friction = friction;
	CHECK_EQ(hw_physics_world_add_body(w, &floor, out_id), 0);
}

static void test_init_errors_and_body_lifecycle(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);

	CHECK_EQ(hw_physics_world_init(NULL, &cfg), -1);
	CHECK_EQ(hw_physics_world_init(&w, NULL), -1);

	hw_physics_config bad = cfg;
	bad.max_bodies = 0;
	CHECK_EQ(hw_physics_world_init(&w, &bad), -1);

	bad = cfg;
	bad.hash_buckets = 300; // not a power of 2
	CHECK_EQ(hw_physics_world_init(&w, &bad), -1);

	bad = cfg;
	bad.cell_size = 0.0f;
	CHECK_EQ(hw_physics_world_init(&w, &bad), -1);

	bad = cfg;
	bad.fixed_dt = -1.0f;
	CHECK_EQ(hw_physics_world_init(&w, &bad), -1);

	cfg.max_bodies = 4;
	cfg.hash_buckets = 64;
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	hw_physics_body_desc desc;
	hw_physics_body_desc_default(&desc);
	uint32_t ids[4] = {0};
	for (uint32_t i = 0; i < 4; i++) {
		desc.entity_id = 100u + i;
		desc.pos = (hw_vec3){(float)i * 5.0f, 2.0f, 0.0f};
		CHECK_EQ(hw_physics_world_add_body(&w, &desc, &ids[i]), 0);
		CHECK(ids[i] != HW_PHYSICS_BODY_NONE, "body id must be non-zero");
	}
	// Capacity reached.
	CHECK_EQ(hw_physics_world_add_body(&w, &desc, NULL), -1);

	// Remove one and reuse its slot.
	CHECK_EQ(hw_physics_world_remove_body(&w, ids[1]), 0);
	CHECK_EQ(hw_physics_world_remove_body(&w, ids[1]), -1);
	CHECK(hw_physics_world_get_body(&w, ids[1]) == NULL, "removed body must return NULL");

	uint32_t reused_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &desc, &reused_id), 0);
	CHECK_EQ(reused_id, ids[1]);
	CHECK(hw_physics_world_get_body_const(&w, reused_id) != NULL, "reused slot must be active");

	hw_physics_world_free(&w);
	hw_physics_world_free(NULL);
}

static void test_falling_part_resting_height_and_no_jitter(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	add_floor(&w, 0.0f, 0.0f, 0.5f, NULL);

	hw_physics_body_desc box;
	hw_physics_body_desc_default(&box);
	box.entity_id = 42u;
	box.type = HW_PHYSICS_BODY_DYNAMIC;
	box.shape = HW_PHYSICS_SHAPE_AABB;
	box.half_extents = (hw_vec3){1.0f, 1.0f, 1.0f}; // expected resting center Y = 1.0
	box.pos = (hw_vec3){0.0f, 10.0f, 0.0f};
	box.mass = 2.0f;
	box.restitution = 0.0f;
	uint32_t box_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &box, &box_id), 0);

	for (uint64_t t = 1; t <= 300; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
	}

	const hw_physics_body *b = hw_physics_world_get_body_const(&w, box_id);
	CHECK(b != NULL, "box must exist");
	CHECK(fabsf_local(b->pos.y - 1.0f) < 0.002f, "resting height %.6f != 1.0", (double)b->pos.y);
	CHECK_EQ(b->grounded, 1);
	CHECK_EQ(b->sleeping, 1);
	CHECK(b->vel.y == 0.0f && b->vel.x == 0.0f && b->vel.z == 0.0f, "settled velocity must be zero");

	// Verify zero jitter over another 120 ticks.
	float settled_y = b->pos.y;
	for (uint64_t t = 301; t <= 420; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
		CHECK(b->pos.y == settled_y, "part jittered at tick %llu: %.6f != %.6f", (unsigned long long)t,
		      (double)b->pos.y, (double)settled_y);
		CHECK(b->vel.y == 0.0f, "settled velocity became non-zero");
	}

	hw_physics_world_free(&w);
}

static void test_restitution_and_bouncing(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	add_floor(&w, 0.0f, 0.0f, 0.3f, NULL);

	// Bouncy sphere (e = 0.8) dropped from 10 m above floor (center y = 10.5, radius = 0.5).
	hw_physics_body_desc bouncy;
	hw_physics_body_desc_default(&bouncy);
	bouncy.shape = HW_PHYSICS_SHAPE_SPHERE;
	bouncy.radius = 0.5f;
	bouncy.pos = (hw_vec3){-5.0f, 10.5f, 0.0f};
	bouncy.mass = 1.0f;
	bouncy.restitution = 0.8f;
	bouncy.linear_damping = 0.0f;
	uint32_t bouncy_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &bouncy, &bouncy_id), 0);

	// Inelastic sphere (e = 0.0) dropped from the same height.
	hw_physics_body_desc dead = bouncy;
	dead.pos = (hw_vec3){5.0f, 10.5f, 0.0f};
	dead.restitution = 0.0f;
	uint32_t dead_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &dead, &dead_id), 0);

	int bouncy_hit = 0;
	int dead_hit = 0;
	float bouncy_peak_after_hit = 0.0f;
	float dead_peak_after_hit = 0.0f;

	for (uint64_t t = 1; t <= 1200; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
		const hw_physics_body *bb = hw_physics_world_get_body_const(&w, bouncy_id);
		const hw_physics_body *bd = hw_physics_world_get_body_const(&w, dead_id);
		if (!bouncy_hit && bb->vel.y > 0.0f) bouncy_hit = 1;
		if (bouncy_hit && bb->pos.y > bouncy_peak_after_hit) bouncy_peak_after_hit = bb->pos.y;
		if (!dead_hit && bd->pos.y <= 0.55f) dead_hit = 1;
		if (dead_hit && bd->pos.y > dead_peak_after_hit) dead_peak_after_hit = bd->pos.y;
	}

	// Expected first bounce peak: 0.5 + 0.8^2 * 10.0 = 6.9 m (symplectic Euler slightly overshoots/undershoots).
	CHECK(bouncy_hit == 1, "bouncy sphere never rebounded");
	CHECK(bouncy_peak_after_hit > 6.0f && bouncy_peak_after_hit < 7.5f, "bouncy peak %.3f outside [6.0, 7.5]",
	      (double)bouncy_peak_after_hit);
	CHECK(dead_hit == 1 && dead_peak_after_hit < 0.6f, "inelastic sphere bounced too high: %.3f",
	      (double)dead_peak_after_hit);

	// After 20 seconds, resting-contact rule settles the bouncy sphere cleanly at y = 0.5.
	const hw_physics_body *bb = hw_physics_world_get_body_const(&w, bouncy_id);
	CHECK(fabsf_local(bb->pos.y - 0.5f) < 0.002f, "bouncy sphere did not settle at 0.5: %.6f", (double)bb->pos.y);
	CHECK_EQ(bb->sleeping, 1);

	hw_physics_world_free(&w);
}

static void test_friction_and_angular_integration(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	add_floor(&w, 0.0f, 0.0f, 0.6f, NULL);

	hw_physics_body_desc slider;
	hw_physics_body_desc_default(&slider);
	slider.shape = HW_PHYSICS_SHAPE_AABB;
	slider.half_extents = (hw_vec3){0.5f, 0.5f, 0.5f};
	slider.pos = (hw_vec3){0.0f, 0.5f, 0.0f};
	slider.vel = (hw_vec3){8.0f, 0.0f, 0.0f};
	slider.friction = 0.6f;
	slider.linear_damping = 0.0f;
	uint32_t slider_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &slider, &slider_id), 0);

	// Spinning body with zero gravity to check quaternion integration.
	hw_physics_body_desc spinner;
	hw_physics_body_desc_default(&spinner);
	spinner.pos = (hw_vec3){0.0f, 20.0f, 0.0f};
	spinner.ang_vel = (hw_vec3){0.0f, 3.14159265f, 0.0f}; // pi rad/s -> 180 deg in 1.0 s
	spinner.angular_damping = 0.0f;
	spinner.gravity_scale = 0.0f;
	uint32_t spinner_id = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &spinner, &spinner_id), 0);

	for (uint64_t t = 1; t <= 60; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
	}

	const hw_physics_body *sp = hw_physics_world_get_body_const(&w, spinner_id);
	float qlen = sp->rot.x * sp->rot.x + sp->rot.y * sp->rot.y + sp->rot.z * sp->rot.z + sp->rot.w * sp->rot.w;
	CHECK(fabsf_local(qlen - 1.0f) < 0.001f, "quaternion not unit length: %.6f", (double)qlen);
	CHECK(fabsf_local(sp->rot.w) < 0.05f && fabsf_local(sp->rot.y) > 0.99f,
	      "180-deg rotation around Y mismatch: q=(%.3f, %.3f, %.3f, %.3f)", (double)sp->rot.x, (double)sp->rot.y,
	      (double)sp->rot.z, (double)sp->rot.w);

	for (uint64_t t = 61; t <= 240; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
	}
	const hw_physics_body *sl = hw_physics_world_get_body_const(&w, slider_id);
	CHECK(sl->pos.x > 1.0f, "slider should have traveled before stopping: %.3f", (double)sl->pos.x);
	CHECK(fabsf_local(sl->vel.x) < 0.05f, "friction did not stop slider: vx=%.4f", (double)sl->vel.x);

	hw_physics_world_free(&w);
}

static void populate_determinism_scene(hw_physics_world *w, uint32_t out_ids[4]) {
	add_floor(w, 0.0f, 0.0f, 0.5f, NULL);

	hw_physics_body_desc d;
	hw_physics_body_desc_default(&d);
	d.shape = HW_PHYSICS_SHAPE_AABB;
	d.half_extents = (hw_vec3){0.5f, 0.5f, 0.5f};
	d.pos = (hw_vec3){0.0f, 8.0f, 0.0f};
	d.vel = (hw_vec3){2.5f, 0.0f, -1.0f};
	d.ang_vel = (hw_vec3){0.5f, 1.2f, -0.3f};
	d.restitution = 0.25f;
	CHECK_EQ(hw_physics_world_add_body(w, &d, &out_ids[0]), 0);

	d.shape = HW_PHYSICS_SHAPE_SPHERE;
	d.radius = 0.6f;
	d.pos = (hw_vec3){-2.0f, 6.0f, 0.0f};
	d.vel = (hw_vec3){3.0f, 1.0f, 0.0f};
	d.restitution = 0.75f;
	CHECK_EQ(hw_physics_world_add_body(w, &d, &out_ids[1]), 0);

	d.pos = (hw_vec3){2.0f, 6.0f, 0.0f};
	d.vel = (hw_vec3){-3.0f, 1.0f, 0.0f};
	d.restitution = 0.75f;
	CHECK_EQ(hw_physics_world_add_body(w, &d, &out_ids[2]), 0);

	d.shape = HW_PHYSICS_SHAPE_AABB;
	d.half_extents = (hw_vec3){0.75f, 0.75f, 0.75f};
	d.pos = (hw_vec3){0.0f, 12.0f, 0.25f};
	d.vel = (hw_vec3){0.0f, -2.0f, 0.0f};
	d.restitution = 0.1f;
	CHECK_EQ(hw_physics_world_add_body(w, &d, &out_ids[3]), 0);
}

static void test_frame_rate_independence_30hz_vs_120hz(void) {
	hw_physics_world w30;
	hw_physics_world w120;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);

	CHECK_EQ(hw_physics_world_init(&w30, &cfg), 0);
	CHECK_EQ(hw_physics_world_init(&w120, &cfg), 0);

	uint32_t ids30[4] = {0};
	uint32_t ids120[4] = {0};
	populate_determinism_scene(&w30, ids30);
	populate_determinism_scene(&w120, ids120);

	// Advance both worlds for exactly 3.0 seconds of simulated time:
	// 30 Hz = 90 frames of 1/30 s; 120 Hz = 360 frames of 1/120 s.
	uint32_t ticks30 = 0;
	for (int f = 0; f < 90; f++) {
		ticks30 += hw_physics_world_advance(&w30, 1.0 / 30.0, 0u);
	}
	uint32_t ticks120 = 0;
	for (int f = 0; f < 360; f++) {
		ticks120 += hw_physics_world_advance(&w120, 1.0 / 120.0, 0u);
	}

	CHECK_EQ(ticks30, 180u);
	CHECK_EQ(ticks120, 180u);
	CHECK_EQ(w30.tick, 180u);
	CHECK_EQ(w120.tick, 180u);
	CHECK(hw_physics_world_sim_time(&w30) == hw_physics_world_sim_time(&w120), "sim_time diverged");

	for (int i = 0; i < 4; i++) {
		const hw_physics_body *a = hw_physics_world_get_body_const(&w30, ids30[i]);
		const hw_physics_body *b = hw_physics_world_get_body_const(&w120, ids120[i]);
		CHECK(a != NULL && b != NULL, "body missing");
		CHECK(memcmp(&a->pos, &b->pos, sizeof(a->pos)) == 0, "body %d pos diverged between 30 Hz and 120 Hz", i);
		CHECK(memcmp(&a->rot, &b->rot, sizeof(a->rot)) == 0, "body %d rot diverged between 30 Hz and 120 Hz", i);
		CHECK(memcmp(&a->vel, &b->vel, sizeof(a->vel)) == 0, "body %d vel diverged between 30 Hz and 120 Hz", i);
		CHECK(memcmp(&a->ang_vel, &b->ang_vel, sizeof(a->ang_vel)) == 0,
		      "body %d ang_vel diverged between 30 Hz and 120 Hz", i);
		CHECK_EQ(a->sleeping, b->sleeping);
		CHECK_EQ(a->grounded, b->grounded);
	}

	hw_physics_world_free(&w30);
	hw_physics_world_free(&w120);
}

static void test_spatial_hash_query_aabb_and_sphere_collision(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);
	cfg.gravity = (hw_vec3){0.0f, 0.0f, 0.0f};
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	// 1) Sphere-sphere elastic head-on collision exchanges velocities.
	hw_physics_body_desc s;
	hw_physics_body_desc_default(&s);
	s.shape = HW_PHYSICS_SHAPE_SPHERE;
	s.radius = 0.5f;
	s.mass = 1.0f;
	s.restitution = 1.0f;
	s.friction = 0.0f;
	s.linear_damping = 0.0f;
	s.pos = (hw_vec3){-1.5f, 0.0f, 0.0f};
	s.vel = (hw_vec3){4.0f, 0.0f, 0.0f};
	uint32_t s1 = 0, s2 = 0;
	CHECK_EQ(hw_physics_world_add_body(&w, &s, &s1), 0);

	s.pos = (hw_vec3){1.5f, 0.0f, 0.0f};
	s.vel = (hw_vec3){-4.0f, 0.0f, 0.0f};
	CHECK_EQ(hw_physics_world_add_body(&w, &s, &s2), 0);

	for (uint64_t t = 1; t <= 40; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
	}
	const hw_physics_body *b1 = hw_physics_world_get_body_const(&w, s1);
	const hw_physics_body *b2 = hw_physics_world_get_body_const(&w, s2);
	CHECK(fabsf_local(b1->vel.x - (-4.0f)) < 0.05f, "sphere 1 did not rebound: vx=%.3f", (double)b1->vel.x);
	CHECK(fabsf_local(b2->vel.x - 4.0f) < 0.05f, "sphere 2 did not rebound: vx=%.3f", (double)b2->vel.x);

	// 2) Spatial hash AABB query with 100 bodies + 1 giant baseplate.
	add_floor(&w, -10.0f, 0.0f, 0.5f, NULL);
	hw_physics_body_desc box;
	hw_physics_body_desc_default(&box);
	box.type = HW_PHYSICS_BODY_STATIC;
	box.half_extents = (hw_vec3){0.5f, 0.5f, 0.5f};
	for (int gx = 0; gx < 10; gx++) {
		for (int gz = 0; gz < 10; gz++) {
			box.entity_id = (uint32_t)(1000 + gx * 10 + gz);
			box.pos = (hw_vec3){(float)gx * 4.0f, -8.0f, (float)gz * 4.0f};
			CHECK_EQ(hw_physics_world_add_body(&w, &box, NULL), 0);
		}
	}

	// Query a 3x3 patch around (4..12, -12..-6, 4..12): should hit 3x3 = 9 boxes + 1 baseplate = 10 bodies.
	hw_aabb query = {{3.0f, -12.0f, 3.0f}, {13.0f, -6.0f, 13.0f}};
	uint32_t out_ids[32] = {0};
	size_t found = hw_physics_world_query_aabb(&w, query, out_ids, 32);
	CHECK_EQ(found, 10u);

	// Verify uniqueness of returned IDs.
	for (size_t i = 0; i < found; i++) {
		for (size_t j = i + 1; j < found; j++) {
			CHECK(out_ids[i] != out_ids[j], "duplicate body id %u in query_aabb", out_ids[i]);
		}
	}

	hw_physics_world_free(&w);
}

static void test_zero_malloc_steady_state(void) {
	hw_physics_world w;
	hw_physics_config cfg;
	hw_physics_config_default(&cfg);
	cfg.max_bodies = 256;
	CHECK_EQ(hw_physics_world_init(&w, &cfg), 0);

	add_floor(&w, 0.0f, 0.0f, 0.5f, NULL);

	hw_physics_body_desc d;
	hw_physics_body_desc_default(&d);
	for (uint32_t i = 0; i < 128; i++) {
		d.entity_id = i + 1u;
		d.shape = (i & 1u) ? HW_PHYSICS_SHAPE_SPHERE : HW_PHYSICS_SHAPE_AABB;
		d.half_extents = (hw_vec3){0.4f, 0.4f, 0.4f};
		d.radius = 0.4f;
		d.pos = (hw_vec3){(float)(i % 16u) * 2.0f - 15.0f, 2.0f + (float)(i / 16u) * 1.5f, (float)(i / 16u) * 2.0f};
		d.restitution = 0.2f;
		CHECK_EQ(hw_physics_world_add_body(&w, &d, NULL), 0);
	}

	// Warm up 5 ticks.
	for (uint64_t t = 1; t <= 5; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
	}

#ifdef __GLIBC__
	struct mallinfo2 mi_before = mallinfo2();
#endif
	uint32_t qbuf[64];
	for (uint64_t t = 6; t <= 305; t++) {
		CHECK_EQ(hw_physics_world_step(&w, t), 0);
		hw_aabb q = {{-10.0f, -2.0f, -2.0f}, {10.0f, 12.0f, 18.0f}};
		size_t n = hw_physics_world_query_aabb(&w, q, qbuf, 64);
		CHECK(n > 0u, "steady-state query should find bodies");
	}
#ifdef __GLIBC__
	struct mallinfo2 mi_after = mallinfo2();
	CHECK_EQ(mi_after.uordblks, mi_before.uordblks);
	CHECK_EQ(mi_after.hblkhd, mi_before.hblkhd);
#endif

	hw_physics_step_stats st;
	hw_physics_world_last_stats(&w, &st);
	CHECK_EQ(st.tick, 305u);
	CHECK_EQ(st.active_bodies, 129u);
	CHECK(st.sleeping_bodies > 0u, "bodies should settle in steady state");

	hw_physics_world_free(&w);
}

int main(void) {
	RUN(test_init_errors_and_body_lifecycle);
	RUN(test_falling_part_resting_height_and_no_jitter);
	RUN(test_restitution_and_bouncing);
	RUN(test_friction_and_angular_integration);
	RUN(test_frame_rate_independence_30hz_vs_120hz);
	RUN(test_spatial_hash_query_aabb_and_sphere_collision);
	RUN(test_zero_malloc_steady_state);
	CHECK(g_checks > 0, "no checks ran");
	printf("all %d checks passed\n", g_checks);
	return 0;
}
