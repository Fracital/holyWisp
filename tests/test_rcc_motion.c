/*
 * tests/test_rcc_motion.c - snapshot interpolation and arm/tool hold state
 * (src/apps/rcc_motion.{h,c}), the pieces rcc_rooms.c keeps per player session.
 *
 * The input is a deterministic player path (16 studs/s along a curve) whose snapshots arrive with
 * jitter, as the movement datagrams do. What is measured is what a peer would be sent: the largest
 * step per update, the error between the sampled velocity and the position delta, the number of steps
 * above a jump threshold, and whether two sampling rates walk the same path.
 */
#include "apps/rcc_motion.h"
#include "test.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define US 1000000ull

static void path_at(double t, float pos[3], float *yaw) {
	// 16 studs/s on a circle of radius 40 studs, yaw faces the direction of travel.
	double w = 16.0 / 40.0;
	pos[0] = (float)(40.0 * cos(w * t));
	pos[1] = 3.0f;
	pos[2] = (float)(40.0 * sin(w * t));
	*yaw = (float)(w * t + 1.5707963);
}

static uint32_t lcg(uint32_t *st) {
	*st = *st * 1664525u + 1013904223u;
	return *st >> 8;
}

typedef struct stats {
	float max_step, max_speed, max_vel_err;
	unsigned jumps, n;
} stats;

typedef struct scenario {
	stats raw, sent;
} scenario;

// stall_mask: 0 for no stalls; otherwise a stall of 250 ms follows an arrival whenever
// (rand & stall_mask) == 0.
static scenario run_scenario(uint32_t seed, uint32_t stall_mask, double tick_hz) {
	scenario sc;
	memset(&sc, 0, sizeof(sc));
	uint64_t t0 = 5 * US;
	hw_rcc_motion_ring r;
	hw_rcc_motion_reset(&r);
	uint32_t st = seed;
	double next_arr = 0.0, now = 0.0;
	float prev_raw[3] = {0, 0, 0};
	int have_raw = 0, have_samp = 0;
	float last_samp[3] = {0, 0, 0};
	uint64_t last_samp_t = 0;
	while (now < 20.0) {
		while (next_arr <= now) {
			float p[3], y;
			path_at(next_arr, p, &y);
			(void)hw_rcc_motion_push(&r, t0 + (uint64_t)(next_arr * 1e6), p, y);
			if (have_raw) {
				float dx = p[0] - prev_raw[0], dz = p[2] - prev_raw[2];
				float step = sqrtf(dx * dx + dz * dz);
				if (step > sc.raw.max_step) sc.raw.max_step = step;
				if (step > 2.0f) sc.raw.jumps++;
			}
			memcpy(prev_raw, p, sizeof(prev_raw));
			have_raw = 1;
			// Arrival every 33 ms with +-30% jitter. The path advances with arrival time, so a stall is
			// a stretch in which the player kept moving and the server heard nothing.
			double gap = 0.033 * (0.7 + 0.6 * ((double)(lcg(&st) & 0xffff) / 65535.0));
			if (stall_mask != 0 && (lcg(&st) & stall_mask) == 0) gap = 0.25;
			next_arr += gap;
		}
		uint64_t nowu = t0 + (uint64_t)(now * 1e6);
		hw_rcc_motion_sample smp;
		if (hw_rcc_motion_sample_at(&r, hw_rcc_motion_advance(&r, nowu), &smp) != HW_RCC_MOTION_EMPTY) {
			if (have_samp && now > 1.0) {
				float dx = smp.pos[0] - last_samp[0], dy = smp.pos[1] - last_samp[1], dz = smp.pos[2] - last_samp[2];
				float step = sqrtf(dx * dx + dy * dy + dz * dz);
				float dt = (float)(nowu - last_samp_t) * 1e-6f;
				float ex = dx - smp.vel[0] * dt, ey = dy - smp.vel[1] * dt, ez = dz - smp.vel[2] * dt;
				float err = sqrtf(ex * ex + ey * ey + ez * ez);
				if (step > sc.sent.max_step) sc.sent.max_step = step;
				if (step / dt > sc.sent.max_speed) sc.sent.max_speed = step / dt;
				if (err > sc.sent.max_vel_err) sc.sent.max_vel_err = err;
				if (step > 2.0f) sc.sent.jumps++;
				sc.sent.n++;
			}
			memcpy(last_samp, smp.pos, sizeof(last_samp));
			last_samp_t = nowu;
			have_samp = 1;
		}
		now += 1.0 / tick_hz;
	}
	return sc;
}

static void test_continuity_and_rate_independence(void) {
	uint64_t t0 = 5 * US;
	hw_rcc_motion_ring r;
	scenario a = run_scenario(11u, 0u, 30.0);
	scenario b = run_scenario(11u, 0x3fu, 30.0);
	scenario c = run_scenario(11u, 0x3fu, 60.0);
	printf("jitter only,  30 Hz tick: raw max_step=%.3f jumps>2=%u | sent max_step=%.3f max_speed=%.2f "
	       "max_vel_err=%.4f jumps>2=%u (n=%u)\n",
	       (double)a.raw.max_step, a.raw.jumps, (double)a.sent.max_step, (double)a.sent.max_speed,
	       (double)a.sent.max_vel_err, a.sent.jumps, a.sent.n);
	printf("250ms stalls, 30 Hz tick: raw max_step=%.3f jumps>2=%u | sent max_step=%.3f max_speed=%.2f "
	       "max_vel_err=%.4f jumps>2=%u (n=%u)\n",
	       (double)b.raw.max_step, b.raw.jumps, (double)b.sent.max_step, (double)b.sent.max_speed,
	       (double)b.sent.max_vel_err, b.sent.jumps, b.sent.n);
	printf("250ms stalls, 60 Hz tick: sent max_step=%.3f max_speed=%.2f max_vel_err=%.4f jumps>2=%u (n=%u)\n",
	       (double)c.sent.max_step, (double)c.sent.max_speed, (double)c.sent.max_vel_err, c.sent.jumps, c.sent.n);
	// 16 studs/s at 30 Hz is 0.533 studs a step.
	CHECK(a.sent.max_step < 0.8f && a.sent.max_speed < 24.0f && a.sent.jumps == 0, "jitter case");
	CHECK(a.sent.max_vel_err < 0.2f, "velocity vs delta error %.4f", (double)a.sent.max_vel_err);
	// A 250 ms silence is longer than the delay plus the extrapolation window, so the stream shows
	// a bounded correction when it ends: well under the raw 4 stud jump and never above the jump threshold.
	CHECK(b.sent.jumps == 0 && b.sent.max_step < 0.8f, "stall case: max_step %.3f", (double)b.sent.max_step);
	CHECK(b.raw.max_step > 3.0f && b.raw.jumps > 0, "the raw stream does jump, so the comparison means something");
	CHECK(c.sent.jumps == 0 && c.sent.max_step < 0.8f, "60 Hz: max_step %.3f", (double)c.sent.max_step);
	CHECK(b.sent.max_speed < 25.0f && c.sent.max_speed < 25.0f, "catch-up rate is bounded: %.2f %.2f",
	      (double)b.sent.max_speed, (double)c.sent.max_speed);

	// Tick-rate independence: the same 30 Hz snapshot stream, sampled by ticks at 10, 30 and 60 Hz,
	// reconstructs the same path (the true path, delayed by the render delay).
	double worst = 0.0;
	double rates[3] = {10.0, 30.0, 60.0};
	for (int ri = 0; ri < 3; ri++) {
		hw_rcc_motion_reset(&r);
		double next_arr = 0.0;
		for (double t = 0.0; t < 6.0; t += 1.0 / rates[ri]) {
			while (next_arr <= t) {
				float p[3], y;
				path_at(next_arr, p, &y);
				(void)hw_rcc_motion_push(&r, t0 + (uint64_t)(next_arr * 1e6), p, y);
				next_arr += 1.0 / 30.0;
			}
			uint64_t nowu = t0 + (uint64_t)(t * 1e6);
			hw_rcc_motion_sample smp;
			(void)hw_rcc_motion_sample_at(&r, hw_rcc_motion_advance(&r, nowu), &smp);
			if (t < 3.0) continue; // the joiner buffer settles with a 0.4 s time constant
			float p[3], y;
			path_at(t - (double)HW_RCC_MOTION_DELAY_US * 1e-6, p, &y);
			double e = sqrt(
			    (double)((smp.pos[0] - p[0]) * (smp.pos[0] - p[0]) + (smp.pos[2] - p[2]) * (smp.pos[2] - p[2])));
			if (e > worst) worst = e;
		}
	}
	printf("rate independence: worst deviation of 10/30/60 Hz ticks from the true delayed path = %.4f studs\n", worst);
	// Chord error of linear interpolation between 30 Hz snapshots on a 40 stud circle is about 0.01 studs.
	CHECK(worst < 0.05, "rate deviation %.4f", worst);
}

static void test_extrapolation_bounded(void) {
	hw_rcc_motion_ring r;
	hw_rcc_motion_reset(&r);
	uint64_t t0 = 10 * US;
	float a[3] = {0, 0, 0}, b[3] = {1.6f, 0, 0};
	CHECK(hw_rcc_motion_push(&r, t0, a, 0.0f) == 1, "push a");
	CHECK(hw_rcc_motion_push(&r, t0 + 100000, b, 0.0f) == 1, "push b");
	hw_rcc_motion_sample s;
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 150000, &s) == HW_RCC_MOTION_EXTRAP, "inside the window");
	CHECK(fabsf(s.vel[0] - 16.0f) < 0.01f, "vel %.3f", (double)s.vel[0]);
	CHECK(fabsf(s.pos[0] - (1.6f + 16.0f * 0.05f)) < 0.001f, "extrap pos %.3f", (double)s.pos[0]);
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 100000 + 400000, &s) == HW_RCC_MOTION_HELD, "past the window");
	CHECK(fabsf(s.pos[0] - (1.6f + 16.0f * 0.1f)) < 0.001f, "held at the window edge, got %.3f", (double)s.pos[0]);
	CHECK(s.vel[0] == 0.0f && s.extrap_us == HW_RCC_MOTION_EXTRAP_MAX_US, "held has no velocity");
	CHECK(hw_rcc_motion_push(&r, t0 + 100000, b, 0.0f) == 0, "equal time dropped");
	CHECK(hw_rcc_motion_push(&r, t0 + 50000, b, 0.0f) == 0, "old time dropped");
	float nan3[3] = {NAN, 0, 0};
	CHECK(hw_rcc_motion_push(&r, t0 + 900000, nan3, 0.0f) == 0, "NaN dropped");
	printf("extrapolation: bounded to %llu ms, held after, velocity %.2f studs/s\n",
	       (unsigned long long)(HW_RCC_MOTION_EXTRAP_MAX_US / 1000u), 16.0);
}

static void test_joiner_and_teleport(void) {
	hw_rcc_motion_ring r;
	hw_rcc_motion_reset(&r);
	uint64_t t0 = 20 * US;
	float a[3] = {10, 3, 10}, b[3] = {10.5f, 3, 10};
	CHECK(hw_rcc_motion_push(&r, t0, a, 1.0f) == 1, "push");
	hw_rcc_motion_sample s;
	// A joiner (render time before the oldest snapshot) gets the oldest pose, not a jump to somewhere else.
	CHECK(hw_rcc_motion_sample_at(&r, t0 - 500000, &s) == HW_RCC_MOTION_EARLY, "early");
	CHECK(s.pos[0] == 10.0f && s.pos[2] == 10.0f, "joiner pose is the oldest snapshot");
	CHECK(hw_rcc_motion_push(&r, t0 + 33000, b, 1.0f) == 1, "push2");
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 16500, &s) == HW_RCC_MOTION_INTERP, "mid");
	CHECK(fabsf(s.pos[0] - 10.25f) < 0.001f, "midpoint %.4f", (double)s.pos[0]);
	// Teleport: never interpolated across.
	float far_pos[3] = {200, 3, 200};
	CHECK(hw_rcc_motion_push(&r, t0 + 66000, far_pos, 1.0f) == 1, "teleport push");
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 50000, &s) == HW_RCC_MOTION_INTERP, "before the teleport instant");
	CHECK(s.pos[0] < 11.0f, "held before the jump, x=%.2f", (double)s.pos[0]);
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 70000, &s) == HW_RCC_MOTION_HELD, "after");
	CHECK(s.pos[0] == 200.0f && s.vel[0] == 0.0f, "no velocity carried across a teleport");
	// Yaw takes the short way round +-pi.
	hw_rcc_motion_reset(&r);
	CHECK(hw_rcc_motion_push(&r, t0, a, 3.0f) == 1, "y1");
	CHECK(hw_rcc_motion_push(&r, t0 + 100000, a, -3.0f) == 1, "y2");
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 50000, &s) == HW_RCC_MOTION_INTERP, "yaw mid");
	CHECK(fabsf(fabsf(s.yaw) - 3.14159f) < 0.01f, "yaw mid should be near pi, got %.4f", (double)s.yaw);
	// The ring wraps without losing order.
	hw_rcc_motion_reset(&r);
	for (unsigned i = 0; i < 100; i++) {
		float p[3] = {(float)i * 0.5f, 0, 0};
		CHECK(hw_rcc_motion_push(&r, t0 + i * 33000ull, p, 0.0f) == 1, "wrap push %u", i);
	}
	CHECK(r.count == HW_RCC_MOTION_RING, "ring holds %u", (unsigned)r.count);
	CHECK(hw_rcc_motion_sample_at(&r, t0 + 95 * 33000ull + 16500, &s) == HW_RCC_MOTION_INTERP, "wrapped interp");
	CHECK(fabsf(s.pos[0] - 47.75f) < 0.001f, "wrapped value %.3f", (double)s.pos[0]);
	printf("joiner and teleport: ok\n");
}

static void test_joiner_no_hold_then_catchup(void) {
	// A joiner's first snapshots: the clock starts on the first snapshot and builds the delay at 0.8x, so
	// steps stay between 0.8x and 1x of the walking step instead of holding still and then catching up.
	hw_rcc_motion_ring r;
	hw_rcc_motion_reset(&r);
	uint64_t t0 = 30 * US;
	float first[3] = {0, 0, 0}, last[3] = {0, 0, 0};
	float max_step = 0.0f, min_step = 1e9f;
	double next = 0.0;
	int have = 0;
	for (double t = 0.0; t < 1.0; t += 1.0 / 30.0) {
		while (next <= t) {
			float p[3] = {(float)(1.1 * next), 3.0f, 0.0f}, y;
			(void)y;
			(void)hw_rcc_motion_push(&r, t0 + (uint64_t)(next * 1e6), p, 0.0f);
			next += 1.0 / 30.0;
		}
		hw_rcc_motion_sample smp;
		(void)hw_rcc_motion_sample_at(&r, hw_rcc_motion_advance(&r, t0 + (uint64_t)(t * 1e6)), &smp);
		if (!have) {
			memcpy(first, smp.pos, sizeof(first));
		} else if (t > 0.1) {
			float st = fabsf(smp.pos[0] - last[0]);
			if (st > max_step) max_step = st;
			if (st < min_step) min_step = st;
		}
		memcpy(last, smp.pos, sizeof(last));
		have = 1;
	}
	CHECK(first[0] == 0.0f, "first frame is the first snapshot");
	printf("joiner: first frame x=%.3f, later steps min %.4f max %.4f (walking step %.4f)\n", (double)first[0],
	       (double)min_step, (double)max_step, 1.1 / 30.0);
	CHECK(max_step < 1.1f / 30.0f * 1.05f, "no catch-up burst: max %.4f", (double)max_step);
}

static void test_arms_and_tool_hold(void) {
	hw_rcc_arms a;
	hw_rcc_arms_init(&a);
	CHECK(a.hand == HW_RCC_HAND_RIGHT, "default hand is right");
	uint64_t t = 1 * US;
	CHECK(hw_rcc_arms_step(&a, t) == 0, "first step stamps the clock");
	hw_rcc_arms_set_hold(&a, 1, HW_RCC_HAND_RIGHT);
	CHECK(a.shoulder_target[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_HOLD_SHOULDER, "right arm targets the hold pose");
	CHECK(a.shoulder_target[HW_RCC_ARM_LEFT] == 0.0f, "left arm stays at rest");
	// Slew: no snap, bounded rate, monotone, arrives.
	float prev = 0.0f, max_step = 0.0f;
	int ticks = 0;
	while (hw_rcc_arms_moving(&a) && ticks < 1000) {
		t += 33333;
		(void)hw_rcc_arms_step(&a, t);
		float d = a.shoulder[HW_RCC_ARM_RIGHT] - prev;
		CHECK(d >= 0.0f, "monotone");
		if (d > max_step) max_step = d;
		prev = a.shoulder[HW_RCC_ARM_RIGHT];
		ticks++;
	}
	CHECK(a.shoulder[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_HOLD_SHOULDER, "arrived");
	CHECK(max_step <= HW_RCC_ARM_SHOULDER_RATE * 0.034f, "step %.4f within rate", (double)max_step);
	CHECK(ticks > 3, "took %d ticks, a snap would be 1", ticks);
	printf("arm equip: %d ticks at 30 Hz to reach %.3f rad, max step %.4f rad (rate cap %.1f rad/s)\n", ticks,
	       (double)HW_RCC_ARM_HOLD_SHOULDER, (double)max_step, (double)HW_RCC_ARM_SHOULDER_RATE);
	// Change of hand: the right arm returns, the left arm rises, no instant switch.
	hw_rcc_arms_set_hold(&a, 1, HW_RCC_HAND_LEFT);
	CHECK(a.shoulder_target[HW_RCC_ARM_LEFT] == HW_RCC_ARM_HOLD_SHOULDER && a.shoulder_target[HW_RCC_ARM_RIGHT] == 0.0f,
	      "hand switch retargets");
	t += 33333;
	(void)hw_rcc_arms_step(&a, t);
	CHECK(a.shoulder[HW_RCC_ARM_RIGHT] > 0.5f && a.shoulder[HW_RCC_ARM_LEFT] > 0.0f, "both arms mid motion");
	for (int i = 0; i < 200 && hw_rcc_arms_moving(&a); i++) {
		t += 33333;
		(void)hw_rcc_arms_step(&a, t);
	}
	CHECK(a.shoulder[HW_RCC_ARM_LEFT] == HW_RCC_ARM_HOLD_SHOULDER && a.shoulder[HW_RCC_ARM_RIGHT] == 0.0f, "switched");
	// Walk swing blends in only as the arm settles at rest; a holding arm ignores it.
	CHECK(hw_rcc_arm_pose_angle(&a, HW_RCC_ARM_LEFT) == HW_RCC_ARM_HOLD_SHOULDER, "holding arm ignores the walk");
	CHECK(a.elbow_target[HW_RCC_ARM_LEFT] == HW_RCC_ARM_HOLD_ELBOW, "holding arm elbow is bent");
	// Walking drives the resting arm's shoulder (and the forward-swinging arm's elbow) from server state.
	hw_rcc_arms_set_walk(&a, 0.6f);
	CHECK(a.shoulder_target[HW_RCC_ARM_RIGHT] == -0.6f &&
	          a.shoulder_target[HW_RCC_ARM_LEFT] == HW_RCC_ARM_HOLD_SHOULDER,
	      "walk swings only the resting arm");
	for (int i = 0; i < 200 && hw_rcc_arms_moving(&a); i++) {
		t += 33333;
		(void)hw_rcc_arms_step(&a, t);
	}
	CHECK(hw_rcc_arm_pose_angle(&a, HW_RCC_ARM_RIGHT) == -0.6f, "resting arm swings");
	CHECK(a.elbow_target[HW_RCC_ARM_RIGHT] == 0.0f, "backward swing keeps the elbow straight");
	hw_rcc_arms_set_walk(&a, -0.6f);
	CHECK(a.elbow_target[HW_RCC_ARM_RIGHT] > 0.35f, "forward swing bends the elbow, got %.3f",
	      (double)a.elbow_target[HW_RCC_ARM_RIGHT]);
	hw_rcc_arms_set_walk(&a, 0.0f);
	// Explicit shoulder and elbow targets, clamped, survive a hold change until cleared.
	CHECK(hw_rcc_arms_set_target(&a, HW_RCC_ARM_RIGHT, 9.0f, 9.0f) == 0, "set");
	CHECK(a.shoulder_target[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_SHOULDER_MAX, "clamped shoulder");
	CHECK(a.elbow_target[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_ELBOW_MAX, "clamped elbow");
	hw_rcc_arms_set_hold(&a, 0, HW_RCC_HAND_RIGHT);
	CHECK(a.shoulder_target[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_SHOULDER_MAX, "override survives unhold");
	for (int i = 0; i < 200 && hw_rcc_arms_moving(&a); i++) {
		t += 33333;
		(void)hw_rcc_arms_step(&a, t);
	}
	CHECK(a.elbow[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_ELBOW_MAX && a.shoulder[HW_RCC_ARM_RIGHT] == HW_RCC_ARM_SHOULDER_MAX,
	      "explicit pose reached");
	CHECK(hw_rcc_arm_pose_angle(&a, HW_RCC_ARM_RIGHT) == HW_RCC_ARM_SHOULDER_MAX, "override ignores the walk");
	hw_rcc_arms_clear_override(&a, HW_RCC_ARM_RIGHT);
	CHECK(a.shoulder_target[HW_RCC_ARM_RIGHT] == 0.0f && a.elbow_target[HW_RCC_ARM_RIGHT] == 0.0f, "cleared");
	CHECK(hw_rcc_arms_set_target(&a, 2, 0.0f, 0.0f) == -1, "bad arm");
	CHECK(hw_rcc_arms_set_target(&a, 0, NAN, 0.0f) == -1, "NaN");
	// A stalled tick (5 s) moves an arm by one capped step, not through the whole range.
	hw_rcc_arms b;
	hw_rcc_arms_init(&b);
	(void)hw_rcc_arms_step(&b, US);
	hw_rcc_arms_set_hold(&b, 1, HW_RCC_HAND_LEFT);
	(void)hw_rcc_arms_step(&b, 6 * US);
	CHECK(b.shoulder[HW_RCC_ARM_LEFT] <= HW_RCC_ARM_SHOULDER_RATE * 0.1f + 1e-4f, "stall capped, got %.3f",
	      (double)b.shoulder[HW_RCC_ARM_LEFT]);
}

int main(void) {
	test_continuity_and_rate_independence();
	test_extrapolation_bounded();
	test_joiner_and_teleport();
	test_joiner_no_hold_then_catchup();
	test_arms_and_tool_hold();
	CHECK(g_checks > 0, "no checks ran");
	printf("all %d checks passed\n", g_checks);
	return 0;
}
