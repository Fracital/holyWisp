#include "rcc_motion.h"

#include <math.h>
#include <string.h>

#define MOTION_PI 3.14159265358979f

float hw_rcc_wrap_pi(float a) {
	if (!isfinite(a)) return 0.0f;
	while (a > MOTION_PI) a -= 2.0f * MOTION_PI;
	while (a <= -MOTION_PI) a += 2.0f * MOTION_PI;
	return a;
}

void hw_rcc_motion_reset(hw_rcc_motion_ring *r) {
	if (r) memset(r, 0, sizeof(*r));
}

uint64_t hw_rcc_motion_advance(hw_rcc_motion_ring *r, uint64_t now_us) {
	if (!r) return 0;
	uint64_t target = now_us > HW_RCC_MOTION_DELAY_US ? now_us - HW_RCC_MOTION_DELAY_US : 0;
	if (!r->clock_valid || now_us < r->last_now_us) {
		r->render_us = target;
		r->clock_valid = 1;
		r->last_now_us = now_us;
		return r->render_us;
	}
	uint64_t dt = now_us - r->last_now_us;
	r->last_now_us = now_us;
	double lag = (double)target - ((double)r->render_us + (double)dt); // lag left after a real-time step
	if (lag > (double)HW_RCC_MOTION_RESYNC_US || lag < -(double)HW_RCC_MOTION_RESYNC_US) {
		r->render_us = target;
	} else {
		double rate = 1.0 + lag / 400000.0;
		if (rate < 0.8) rate = 0.8;
		if (rate > 1.5) rate = 1.5;
		r->render_us += (uint64_t)((double)dt * rate);
	}
	if (r->count > 0) {
		uint64_t oldest_t = r->s[(r->head + HW_RCC_MOTION_RING - r->count) % HW_RCC_MOTION_RING].t_us;
		if (r->render_us < oldest_t) r->render_us = oldest_t;
		uint64_t cap = r->s[(r->head + HW_RCC_MOTION_RING - 1u) % HW_RCC_MOTION_RING].t_us +
		               HW_RCC_MOTION_EXTRAP_MAX_US;
		if (r->render_us > cap) r->render_us = cap;
	}
	return r->render_us;
}

static const hw_rcc_motion_snap *ring_at(const hw_rcc_motion_ring *r, unsigned i) {
	// i = 0 is the oldest valid snapshot, i = count - 1 the newest.
	unsigned start = (unsigned)(r->head + HW_RCC_MOTION_RING - r->count) % HW_RCC_MOTION_RING;
	return &r->s[(start + i) % HW_RCC_MOTION_RING];
}

static float dist3(const float a[3], const float b[3]) {
	float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
	return sqrtf(dx * dx + dy * dy + dz * dz);
}

int hw_rcc_motion_push(hw_rcc_motion_ring *r, uint64_t t_us, const float pos[3], float yaw) {
	if (!r || !pos) return 0;
	if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]) || !isfinite(yaw)) return 0;
	hw_rcc_motion_snap n;
	n.t_us = t_us;
	memcpy(n.pos, pos, sizeof(n.pos));
	n.yaw = hw_rcc_wrap_pi(yaw);
	n.teleport = 0;
	if (r->count > 0) {
		const hw_rcc_motion_snap *last = ring_at(r, (unsigned)r->count - 1u);
		if (t_us <= last->t_us) return 0;
		if (dist3(last->pos, pos) > HW_RCC_MOTION_TELEPORT_DIST) n.teleport = 1;
		if (t_us - last->t_us < HW_RCC_MOTION_MIN_DT_US && !n.teleport) {
			// Too close to keep apart: the later pose replaces the newest one.
			hw_rcc_motion_snap *w = &r->s[(r->head + HW_RCC_MOTION_RING - 1u) % HW_RCC_MOTION_RING];
			uint8_t keep_tp = w->teleport;
			*w = n;
			w->teleport = keep_tp;
			return 1;
		}
	}
	r->s[r->head] = n;
	r->head = (uint8_t)((r->head + 1u) % HW_RCC_MOTION_RING);
	if (r->count < HW_RCC_MOTION_RING) r->count++;
	return 1;
}

static void fill_pose(hw_rcc_motion_sample *o, const hw_rcc_motion_snap *s) {
	memcpy(o->pos, s->pos, sizeof(o->pos));
	o->yaw = s->yaw;
}

int hw_rcc_motion_sample_at(const hw_rcc_motion_ring *r, uint64_t render_us, hw_rcc_motion_sample *out) {
	if (!out) return HW_RCC_MOTION_EMPTY;
	memset(out, 0, sizeof(*out));
	if (!r || r->count == 0) return HW_RCC_MOTION_EMPTY;
	const hw_rcc_motion_snap *oldest = ring_at(r, 0);
	const hw_rcc_motion_snap *newest = ring_at(r, (unsigned)r->count - 1u);

	if (render_us <= oldest->t_us) {
		// A joiner, or a ring that holds nothing older than the render time: the oldest pose, still.
		fill_pose(out, oldest);
		out->state = HW_RCC_MOTION_EARLY;
		return out->state;
	}
	if (render_us >= newest->t_us) {
		fill_pose(out, newest);
		uint64_t over = render_us - newest->t_us;
		if (r->count < 2u) {
			out->state = HW_RCC_MOTION_HELD;
			return out->state;
		}
		const hw_rcc_motion_snap *prev = ring_at(r, (unsigned)r->count - 2u);
		if (newest->teleport) {
			out->state = HW_RCC_MOTION_HELD;
			return out->state;
		}
		float dt = (float)(newest->t_us - prev->t_us) * 1e-6f;
		float dy = hw_rcc_wrap_pi(newest->yaw - prev->yaw);
		for (int k = 0; k < 3; k++) out->vel[k] = (newest->pos[k] - prev->pos[k]) / dt;
		out->yaw_rate = dy / dt;
		uint64_t ex = over > HW_RCC_MOTION_EXTRAP_MAX_US ? HW_RCC_MOTION_EXTRAP_MAX_US : over;
		float exs = (float)ex * 1e-6f;
		for (int k = 0; k < 3; k++) out->pos[k] = newest->pos[k] + out->vel[k] * exs;
		out->yaw = hw_rcc_wrap_pi(newest->yaw + out->yaw_rate * exs);
		out->extrap_us = ex;
		if (over > HW_RCC_MOTION_EXTRAP_MAX_US) {
			// Past the window the character stops where the bounded extrapolation ended.
			for (int k = 0; k < 3; k++) out->vel[k] = 0.0f;
			out->yaw_rate = 0.0f;
			out->state = HW_RCC_MOTION_HELD;
		} else {
			out->state = HW_RCC_MOTION_EXTRAP;
		}
		return out->state;
	}
	// oldest < render < newest: find the bracketing pair.
	unsigned hi = 1;
	while (hi < (unsigned)r->count && ring_at(r, hi)->t_us < render_us) hi++;
	const hw_rcc_motion_snap *b = ring_at(r, hi);
	const hw_rcc_motion_snap *a = ring_at(r, hi - 1u);
	if (b->teleport) {
		// Never interpolate across a teleport: hold the pose before it until the render time passes it.
		fill_pose(out, a);
		out->state = HW_RCC_MOTION_INTERP;
		return out->state;
	}
	float dt = (float)(b->t_us - a->t_us) * 1e-6f;
	float f = (float)(render_us - a->t_us) / (float)(b->t_us - a->t_us);
	float dy = hw_rcc_wrap_pi(b->yaw - a->yaw);
	for (int k = 0; k < 3; k++) {
		out->pos[k] = a->pos[k] + (b->pos[k] - a->pos[k]) * f;
		out->vel[k] = (b->pos[k] - a->pos[k]) / dt;
	}
	out->yaw = hw_rcc_wrap_pi(a->yaw + dy * f);
	out->yaw_rate = dy / dt;
	out->state = HW_RCC_MOTION_INTERP;
	return out->state;
}

// ---- arms ---------------------------------------------------------------------------------------

static float clampf(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

void hw_rcc_arms_init(hw_rcc_arms *a) {
	if (a) memset(a, 0, sizeof(*a));
}

static void arms_retarget(hw_rcc_arms *a) {
	for (unsigned i = 0; i < 2u; i++) {
		if (a->override_mask & (1u << i)) continue;
		int holds = a->holding && (a->hand == HW_RCC_HAND_LEFT ? HW_RCC_ARM_LEFT : HW_RCC_ARM_RIGHT) == i;
		if (holds) {
			a->shoulder_target[i] = HW_RCC_ARM_HOLD_SHOULDER;
			a->elbow_target[i] = HW_RCC_ARM_HOLD_ELBOW;
		} else {
			float sw = i == HW_RCC_ARM_LEFT ? a->walk_swing : -a->walk_swing;
			a->shoulder_target[i] = sw;
			a->elbow_target[i] = sw > 0.0f ? sw * HW_RCC_ARM_SWING_ELBOW : 0.0f;
		}
	}
}

void hw_rcc_arms_set_hold(hw_rcc_arms *a, int holding, uint8_t hand) {
	if (!a) return;
	a->holding = holding ? 1u : 0u;
	a->hand = hand == HW_RCC_HAND_LEFT ? HW_RCC_HAND_LEFT : HW_RCC_HAND_RIGHT;
	a->grip = a->holding;
	arms_retarget(a);
}

int hw_rcc_arms_set_target(hw_rcc_arms *a, uint8_t arm, float shoulder, float elbow) {
	if (!a || arm > 1u || !isfinite(shoulder) || !isfinite(elbow)) return -1;
	a->shoulder_target[arm] = clampf(shoulder, -HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_MAX);
	a->elbow_target[arm] = clampf(elbow, 0.0f, HW_RCC_ARM_ELBOW_MAX);
	a->override_mask |= (uint8_t)(1u << arm);
	return 0;
}

void hw_rcc_arms_clear_override(hw_rcc_arms *a, uint8_t arm) {
	if (!a || arm > 1u) return;
	a->override_mask &= (uint8_t)~(1u << arm);
	arms_retarget(a);
}

static float slew(float cur, float target, float max_step, int *moved) {
	float d = target - cur;
	if (d == 0.0f) return cur;
	*moved = 1;
	if (fabsf(d) <= max_step) return target;
	return cur + (d > 0.0f ? max_step : -max_step);
}

int hw_rcc_arms_step(hw_rcc_arms *a, uint64_t now_us) {
	if (!a) return 0;
	if (a->last_step_us == 0 || now_us <= a->last_step_us) {
		if (a->last_step_us == 0) a->last_step_us = now_us;
		return 0;
	}
	float dt = (float)(now_us - a->last_step_us) * 1e-6f;
	a->last_step_us = now_us;
	if (dt > 0.1f) dt = 0.1f;
	int moved = 0;
	for (unsigned i = 0; i < 2u; i++) {
		a->shoulder[i] = slew(a->shoulder[i], a->shoulder_target[i], HW_RCC_ARM_SHOULDER_RATE * dt, &moved);
		a->elbow[i] = slew(a->elbow[i], a->elbow_target[i], HW_RCC_ARM_ELBOW_RATE * dt, &moved);
	}
	return moved;
}

int hw_rcc_arms_moving(const hw_rcc_arms *a) {
	if (!a) return 0;
	for (unsigned i = 0; i < 2u; i++) {
		if (a->shoulder[i] != a->shoulder_target[i] || a->elbow[i] != a->elbow_target[i]) return 1;
	}
	return 0;
}

void hw_rcc_arms_set_walk(hw_rcc_arms *a, float swing) {
	if (!a || !isfinite(swing)) return;
	a->walk_swing = clampf(swing, -HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_MAX);
	arms_retarget(a);
}

float hw_rcc_arm_pose_angle(const hw_rcc_arms *a, uint8_t arm) {
	if (!a || arm > 1u) return 0.0f;
	return a->shoulder[arm];
}
