#include "rcc_motion.h"

#include <math.h>
#include <string.h>

#define MOTION_PI                  3.14159265358979f
#define MOTION_PI_D                3.14159265358979323846
#define MOTION_TAU_D               6.28318530717958647692
#define MOTION_EXTRAP_MIN_SPAN_US  20000ull // walk back past jitter bursts for a stable velocity baseline
#define MOTION_EXTRAP_MAX_SPEED    200.0    // studs/s cap during blind extrapolation
#define MOTION_EXTRAP_MAX_YAW_RATE 20.0     // rad/s cap during blind extrapolation
#define MOTION_GRAV_MIN_DT_S       0.015    // minimum segment span for vertical acceleration estimate
#define MOTION_GRAV_MAX_DT_S       0.250    // maximum segment span for vertical acceleration estimate
#define MOTION_GRAV_ACCEL_MIN      -350.0   // studs/s^2 downward gravity bound (Roblox default -196.2)
#define MOTION_GRAV_ACCEL_MAX      -40.0    // studs/s^2 minimum downward acceleration to treat as airborne

float hw_rcc_wrap_pi(float a) {
	if (!isfinite(a)) return 0.0f;
	double d = remainder((double)a, MOTION_TAU_D);
	if (d <= -MOTION_PI_D) d += MOTION_TAU_D;
	if (d > MOTION_PI_D) d -= MOTION_TAU_D;
	float r = (float)d;
	if (r <= -MOTION_PI) r = MOTION_PI;
	if (r > MOTION_PI) r = MOTION_PI;
	return r == 0.0f ? 0.0f : r;
}

void hw_rcc_motion_reset(hw_rcc_motion_ring *r) {
	if (r) memset(r, 0, sizeof(*r));
}

static unsigned ring_count(const hw_rcc_motion_ring *r) {
	return r->count > HW_RCC_MOTION_RING ? HW_RCC_MOTION_RING : (unsigned)r->count;
}

static unsigned ring_index(const hw_rcc_motion_ring *r, unsigned count, unsigned i) {
	unsigned head = (unsigned)r->head % HW_RCC_MOTION_RING;
	unsigned start = (head + HW_RCC_MOTION_RING - count) % HW_RCC_MOTION_RING;
	return (start + i) % HW_RCC_MOTION_RING;
}

static const hw_rcc_motion_snap *ring_at(const hw_rcc_motion_ring *r, unsigned i) {
	// i = 0 is the oldest valid snapshot, i = count - 1 the newest.
	unsigned count = ring_count(r);
	return &r->s[ring_index(r, count, i)];
}

static uint64_t clamp_render_us(const hw_rcc_motion_ring *r, uint64_t render_us) {
	unsigned count = ring_count(r);
	if (count == 0) return render_us;
	uint64_t oldest_t = ring_at(r, 0)->t_us;
	if (render_us < oldest_t) render_us = oldest_t;
	uint64_t newest_t = ring_at(r, count - 1u)->t_us;
	uint64_t cap =
	    newest_t > UINT64_MAX - HW_RCC_MOTION_EXTRAP_MAX_US ? UINT64_MAX : newest_t + HW_RCC_MOTION_EXTRAP_MAX_US;
	if (render_us > cap) render_us = cap;
	return render_us;
}

uint64_t hw_rcc_motion_advance(hw_rcc_motion_ring *r, uint64_t now_us) {
	if (!r) return 0;
	uint64_t target = now_us > HW_RCC_MOTION_DELAY_US ? now_us - HW_RCC_MOTION_DELAY_US : 0;
	if (!r->clock_valid || now_us < r->last_now_us) {
		r->render_us = clamp_render_us(r, target);
		r->clock_valid = 1;
		r->last_now_us = now_us;
		return r->render_us;
	}
	uint64_t dt = now_us - r->last_now_us;
	r->last_now_us = now_us;
	// Compute signed lag = target - (render_us + dt) in integer space first to preserve precision.
	uint64_t proj = dt > UINT64_MAX - r->render_us ? UINT64_MAX : r->render_us + dt;
	double lag = target >= proj ? (double)(target - proj) : -(double)(proj - target);
	if (lag > (double)HW_RCC_MOTION_RESYNC_US || lag < -(double)HW_RCC_MOTION_RESYNC_US) {
		r->render_us = target;
	} else {
		double rate = 1.0 + lag / 400000.0;
		if (rate < 0.8) rate = 0.8;
		if (rate > 1.5) rate = 1.5;
		double step_d = (double)dt * rate;
		uint64_t avail = UINT64_MAX - r->render_us;
		uint64_t step = step_d + 0.5 >= (double)avail ? avail : (uint64_t)(step_d + 0.5);
		r->render_us += step;
	}
	r->render_us = clamp_render_us(r, r->render_us);
	return r->render_us;
}

static double dist3_d(const float a[3], const float b[3]) {
	double dx = (double)a[0] - (double)b[0];
	double dy = (double)a[1] - (double)b[1];
	double dz = (double)a[2] - (double)b[2];
	return sqrt(dx * dx + dy * dy + dz * dz);
}

int hw_rcc_motion_push(hw_rcc_motion_ring *r, uint64_t t_us, const float pos[3], float yaw) {
	if (!r || !pos) return 0;
	if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]) || !isfinite(yaw)) return 0;
	r->head = (uint8_t)((unsigned)r->head % HW_RCC_MOTION_RING);
	if (r->count > HW_RCC_MOTION_RING) r->count = HW_RCC_MOTION_RING;
	hw_rcc_motion_snap n;
	n.t_us = t_us;
	memcpy(n.pos, pos, sizeof(n.pos));
	n.yaw = hw_rcc_wrap_pi(yaw);
	n.teleport = 0;
	if (r->count > 0) {
		unsigned count = (unsigned)r->count;
		const hw_rcc_motion_snap *last = ring_at(r, count - 1u);
		if (t_us <= last->t_us) return 0;
		if (dist3_d(last->pos, pos) > (double)HW_RCC_MOTION_TELEPORT_DIST) n.teleport = 1;
		if (t_us - last->t_us < HW_RCC_MOTION_MIN_DT_US && !n.teleport) {
			// Too close to keep apart: the later pose replaces the newest one.
			hw_rcc_motion_snap *w = &r->s[ring_index(r, count, count - 1u)];
			uint8_t keep_tp = w->teleport;
			if (!keep_tp && count >= 2u) {
				const hw_rcc_motion_snap *prev = ring_at(r, count - 2u);
				if (dist3_d(prev->pos, pos) > (double)HW_RCC_MOTION_TELEPORT_DIST) keep_tp = 1;
			}
			// Preserve the teleport instant when merging a post-teleport packet into a teleport slot.
			uint64_t keep_t = keep_tp && w->teleport ? w->t_us : n.t_us;
			*w = n;
			w->t_us = keep_t;
			w->teleport = keep_tp;
			return 1;
		}
	}
	r->s[r->head] = n;
	r->head = (uint8_t)(((unsigned)r->head + 1u) % HW_RCC_MOTION_RING);
	if (r->count < HW_RCC_MOTION_RING) r->count++;
	return 1;
}

static void fill_pose(hw_rcc_motion_sample *o, const hw_rcc_motion_snap *s) {
	for (int k = 0; k < 3; k++) o->pos[k] = isfinite(s->pos[k]) ? s->pos[k] : 0.0f;
	o->yaw = hw_rcc_wrap_pi(s->yaw);
}

static float finite_f32(double v, float fallback) {
	if (!isfinite(v)) return fallback;
	float f = (float)v;
	return isfinite(f) ? f : fallback;
}

static int is_gravity_accel(double a) {
	return isfinite(a) && a >= MOTION_GRAV_ACCEL_MIN && a <= MOTION_GRAV_ACCEL_MAX;
}

int hw_rcc_motion_sample_at(const hw_rcc_motion_ring *r, uint64_t render_us, hw_rcc_motion_sample *out) {
	if (!out) return HW_RCC_MOTION_EMPTY;
	memset(out, 0, sizeof(*out));
	if (!r || r->count == 0) return HW_RCC_MOTION_EMPTY;
	unsigned count = ring_count(r);
	const hw_rcc_motion_snap *oldest = ring_at(r, 0);
	const hw_rcc_motion_snap *newest = ring_at(r, count - 1u);

	if (render_us <= oldest->t_us) {
		// A joiner, or a ring that holds nothing older than the render time: the oldest pose, still.
		fill_pose(out, oldest);
		out->state = HW_RCC_MOTION_EARLY;
		return out->state;
	}
	if (render_us >= newest->t_us) {
		fill_pose(out, newest);
		uint64_t over = render_us - newest->t_us;
		if (count < 2u || newest->teleport) {
			out->state = HW_RCC_MOTION_HELD;
			return out->state;
		}
		unsigned anchor = count - 2u;
		while (anchor > 0 && !ring_at(r, anchor)->teleport && newest->t_us > ring_at(r, anchor)->t_us &&
		       newest->t_us - ring_at(r, anchor)->t_us < MOTION_EXTRAP_MIN_SPAN_US) {
			anchor--;
		}
		const hw_rcc_motion_snap *prev = ring_at(r, anchor);
		if (newest->t_us <= prev->t_us) {
			out->state = HW_RCC_MOTION_HELD;
			return out->state;
		}
		double dt = (double)(newest->t_us - prev->t_us) * 1e-6;
		double dy = (double)hw_rcc_wrap_pi(hw_rcc_wrap_pi(newest->yaw) - hw_rcc_wrap_pi(prev->yaw));
		uint64_t ex = over > HW_RCC_MOTION_EXTRAP_MAX_US ? HW_RCC_MOTION_EXTRAP_MAX_US : over;
		double exs = (double)ex * 1e-6;
		double vel[3];
		for (int k = 0; k < 3; k++) vel[k] = ((double)newest->pos[k] - (double)prev->pos[k]) / dt;
		// Detect airborne ballistic acceleration (e.g. Roblox Workspace.Gravity = 196.2 studs/s^2)
		// from 3 consecutive non-teleport snapshots so jump/fall arcs stay parabolic during stalls.
		// Require non-zero vertical motion (or symmetric apex) so landing on a floor does not
		// extrapolate downward through the ground.
		double ay = 0.0;
		if (anchor > 0 && !prev->teleport && dt >= MOTION_GRAV_MIN_DT_S && dt <= MOTION_GRAV_MAX_DT_S) {
			unsigned anchor2 = anchor - 1u;
			while (anchor2 > 0 && !ring_at(r, anchor2)->teleport && prev->t_us > ring_at(r, anchor2)->t_us &&
			       prev->t_us - ring_at(r, anchor2)->t_us < MOTION_EXTRAP_MIN_SPAN_US) {
				anchor2--;
			}
			const hw_rcc_motion_snap *prev2 = ring_at(r, anchor2);
			if (prev->t_us > prev2->t_us) {
				double dt0 = (double)(prev->t_us - prev2->t_us) * 1e-6;
				if (dt0 >= MOTION_GRAV_MIN_DT_S && dt0 <= MOTION_GRAV_MAX_DT_S) {
					double v0_y = ((double)prev->pos[1] - (double)prev2->pos[1]) / dt0;
					double est_ay = (vel[1] - v0_y) / (0.5 * (dt0 + dt));
					if (is_gravity_accel(est_ay) && (fabs(vel[1]) > 0.25 || fabs(v0_y) > 12.0)) {
						ay = est_ay;
						vel[1] += 0.5 * ay * dt; // instantaneous vy at newest->t_us
					}
				}
			}
		}
		double spd = sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
		if (!isfinite(spd)) {
			vel[0] = vel[1] = vel[2] = 0.0;
			ay = 0.0;
		} else if (spd > MOTION_EXTRAP_MAX_SPEED) {
			double scale = MOTION_EXTRAP_MAX_SPEED / spd;
			for (int k = 0; k < 3; k++) vel[k] *= scale;
			ay = 0.0;
		}
		for (int k = 0; k < 3; k++) {
			double acc = (k == 1) ? ay : 0.0;
			double p = (double)newest->pos[k] + vel[k] * exs + 0.5 * acc * exs * exs;
			double v = vel[k] + acc * exs;
			if (v > MOTION_EXTRAP_MAX_SPEED) v = MOTION_EXTRAP_MAX_SPEED;
			if (v < -MOTION_EXTRAP_MAX_SPEED) v = -MOTION_EXTRAP_MAX_SPEED;
			out->vel[k] = finite_f32(v, 0.0f);
			out->pos[k] = finite_f32(p, out->pos[k]);
		}
		double yr = dy / dt;
		if (!isfinite(yr)) {
			yr = 0.0;
		} else if (yr > MOTION_EXTRAP_MAX_YAW_RATE) {
			yr = MOTION_EXTRAP_MAX_YAW_RATE;
		} else if (yr < -MOTION_EXTRAP_MAX_YAW_RATE) {
			yr = -MOTION_EXTRAP_MAX_YAW_RATE;
		}
		out->yaw_rate = (float)yr;
		out->yaw = hw_rcc_wrap_pi((float)((double)hw_rcc_wrap_pi(newest->yaw) + yr * exs));
		out->extrap_us = ex;
		if (over >= HW_RCC_MOTION_EXTRAP_MAX_US) {
			// At or past the window edge the character stops where bounded extrapolation ended.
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
	while (hi < count - 1u && ring_at(r, hi)->t_us < render_us) hi++;
	const hw_rcc_motion_snap *b = ring_at(r, hi);
	const hw_rcc_motion_snap *a = ring_at(r, hi - 1u);
	if (b->teleport) {
		// Never interpolate across a teleport: hold the pose before it until the render time reaches it.
		fill_pose(out, render_us >= b->t_us ? b : a);
		out->state = HW_RCC_MOTION_INTERP;
		return out->state;
	}
	if (b->t_us <= a->t_us) {
		fill_pose(out, b);
		out->state = HW_RCC_MOTION_INTERP;
		return out->state;
	}
	double span = (double)(b->t_us - a->t_us);
	double dt = span * 1e-6;
	double f = render_us <= a->t_us ? 0.0 : (render_us >= b->t_us ? 1.0 : (double)(render_us - a->t_us) / span);
	double dy = (double)hw_rcc_wrap_pi(hw_rcc_wrap_pi(b->yaw) - hw_rcc_wrap_pi(a->yaw));
	// Detect airborne parabolic acceleration on [a, b] using an adjacent non-teleport segment.
	// Allow symmetric jump-apex segments (v1_y ~ 0) when confirmed by a matching neighbor on both sides.
	double ay = 0.0;
	if (dt >= MOTION_GRAV_MIN_DT_S && dt <= MOTION_GRAV_MAX_DT_S) {
		double v1_y = ((double)b->pos[1] - (double)a->pos[1]) / dt;
		double ay_prev = 0.0, ay_next = 0.0;
		if (hi >= 2u && !a->teleport) {
			unsigned p_idx = hi - 2u;
			while (p_idx > 0 && !ring_at(r, p_idx)->teleport && a->t_us > ring_at(r, p_idx)->t_us &&
			       a->t_us - ring_at(r, p_idx)->t_us < MOTION_EXTRAP_MIN_SPAN_US) {
				p_idx--;
			}
			const hw_rcc_motion_snap *prev = ring_at(r, p_idx);
			if (a->t_us > prev->t_us) {
				double dt0 = (double)(a->t_us - prev->t_us) * 1e-6;
				if (dt0 >= MOTION_GRAV_MIN_DT_S && dt0 <= MOTION_GRAV_MAX_DT_S) {
					double v0_y = ((double)a->pos[1] - (double)prev->pos[1]) / dt0;
					double est_ay = (v1_y - v0_y) / (0.5 * (dt0 + dt));
					if (is_gravity_accel(est_ay)) ay_prev = est_ay;
				}
			}
		}
		if (hi + 1u < count) {
			unsigned n_idx = hi + 1u;
			if (!ring_at(r, n_idx)->teleport) {
				while (n_idx + 1u < count && !ring_at(r, n_idx + 1u)->teleport &&
				       ring_at(r, n_idx)->t_us > b->t_us &&
				       ring_at(r, n_idx)->t_us - b->t_us < MOTION_EXTRAP_MIN_SPAN_US) {
					n_idx++;
				}
				const hw_rcc_motion_snap *next = ring_at(r, n_idx);
				if (next->t_us > b->t_us) {
					double dt2 = (double)(next->t_us - b->t_us) * 1e-6;
					if (dt2 >= MOTION_GRAV_MIN_DT_S && dt2 <= MOTION_GRAV_MAX_DT_S) {
						double v2_y = ((double)next->pos[1] - (double)b->pos[1]) / dt2;
						double est_ay = (v2_y - v1_y) / (0.5 * (dt + dt2));
						if (is_gravity_accel(est_ay)) ay_next = est_ay;
					}
				}
			}
		}
		if (ay_prev != 0.0 && ay_next != 0.0) {
			ay = 0.5 * (ay_prev + ay_next);
		} else if (fabs(v1_y) > 0.25) {
			ay = ay_prev != 0.0 ? ay_prev : ay_next;
		}
	}
	for (int k = 0; k < 3; k++) {
		double dp = (double)b->pos[k] - (double)a->pos[k];
		double p = (double)a->pos[k] + dp * f;
		double v = dp / dt;
		if (k == 1 && ay != 0.0) {
			p -= 0.5 * ay * dt * dt * f * (1.0 - f);
			v -= 0.5 * ay * dt * (1.0 - 2.0 * f);
		}
		float fb = isfinite(b->pos[k]) ? b->pos[k] : 0.0f;
		out->pos[k] = finite_f32(p, fb);
		out->vel[k] = finite_f32(v, 0.0f);
	}
	out->yaw = hw_rcc_wrap_pi((float)((double)hw_rcc_wrap_pi(a->yaw) + dy * f));
	out->yaw_rate = finite_f32(dy / dt, 0.0f);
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
	float walk = isfinite(a->walk_swing) ? clampf(a->walk_swing, -HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_MAX)
	                                     : 0.0f;
	for (unsigned i = 0; i < 2u; i++) {
		if (a->override_mask & (1u << i)) continue;
		int holds = a->holding && (a->hand == HW_RCC_HAND_LEFT ? HW_RCC_ARM_LEFT : HW_RCC_ARM_RIGHT) == i;
		if (holds) {
			a->shoulder_target[i] = HW_RCC_ARM_HOLD_SHOULDER;
			a->elbow_target[i] = HW_RCC_ARM_HOLD_ELBOW;
		} else {
			float sw = i == HW_RCC_ARM_LEFT ? walk : -walk;
			a->shoulder_target[i] = clampf(sw, -HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_MAX);
			a->elbow_target[i] = sw > 0.0f ? clampf(sw * HW_RCC_ARM_SWING_ELBOW, 0.0f, HW_RCC_ARM_ELBOW_MAX) : 0.0f;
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

static float slew(float cur, float *target, float lo, float hi, float max_step, int *moved) {
	if (!isfinite(*target)) *target = 0.0f;
	*target = clampf(*target, lo, hi);
	if (*target == 0.0f) *target = 0.0f;
	if (!isfinite(cur)) {
		*moved = 1;
		return *target;
	}
	float d = *target - cur;
	if (d == 0.0f) return cur == 0.0f ? 0.0f : cur;
	if (!(max_step > 0.0f)) return cur;
	*moved = 1;
	if (fabsf(d) <= max_step) return *target;
	float next = cur + (d > 0.0f ? max_step : -max_step);
	return next == 0.0f ? 0.0f : next;
}

int hw_rcc_arms_step(hw_rcc_arms *a, uint64_t now_us) {
	if (!a) return 0;
	if (a->last_step_us == 0 || now_us < a->last_step_us) {
		a->last_step_us = now_us;
		return 0;
	}
	if (now_us == a->last_step_us) return 0;
	double dt_d = (double)(now_us - a->last_step_us) * 1e-6;
	a->last_step_us = now_us;
	if (dt_d > 0.1) dt_d = 0.1;
	float dt = (float)dt_d;
	int moved = 0;
	for (unsigned i = 0; i < 2u; i++) {
		a->shoulder[i] = slew(a->shoulder[i], &a->shoulder_target[i], -HW_RCC_ARM_SHOULDER_MAX,
		                      HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_RATE * dt, &moved);
		a->elbow[i] =
		    slew(a->elbow[i], &a->elbow_target[i], 0.0f, HW_RCC_ARM_ELBOW_MAX, HW_RCC_ARM_ELBOW_RATE * dt, &moved);
	}
	return moved;
}

int hw_rcc_arms_moving(const hw_rcc_arms *a) {
	if (!a) return 0;
	for (unsigned i = 0; i < 2u; i++) {
		if (isfinite(a->shoulder[i]) && isfinite(a->shoulder_target[i]) && a->shoulder[i] != a->shoulder_target[i]) {
			return 1;
		}
		if (isfinite(a->elbow[i]) && isfinite(a->elbow_target[i]) && a->elbow[i] != a->elbow_target[i]) return 1;
	}
	return 0;
}

void hw_rcc_arms_set_walk(hw_rcc_arms *a, float swing) {
	if (!a || !isfinite(swing)) return;
	a->walk_swing = clampf(swing, -HW_RCC_ARM_SHOULDER_MAX, HW_RCC_ARM_SHOULDER_MAX);
	arms_retarget(a);
}

float hw_rcc_arm_pose_angle(const hw_rcc_arms *a, uint8_t arm) {
	if (!a || arm > 1u || !isfinite(a->shoulder[arm])) return 0.0f;
	return a->shoulder[arm];
}

// ---- character physics (Humanoid locomotion, climbing, seats, impulse, teleport) --------------

static void norm3_or_up(const float in[3], float out[3]) {
	if (!in || !isfinite(in[0]) || !isfinite(in[1]) || !isfinite(in[2])) {
		out[0] = 0.0f;
		out[1] = 1.0f;
		out[2] = 0.0f;
		return;
	}
	double len = sqrt((double)in[0] * in[0] + (double)in[1] * in[1] + (double)in[2] * in[2]);
	if (!isfinite(len) || len < 1e-6) {
		out[0] = 0.0f;
		out[1] = 1.0f;
		out[2] = 0.0f;
		return;
	}
	out[0] = (float)((double)in[0] / len);
	out[1] = (float)((double)in[1] / len);
	out[2] = (float)((double)in[2] / len);
}

void hw_rcc_char_init(hw_rcc_char_phys *c, const float spawn_pos[3], float yaw) {
	if (!c) return;
	memset(c, 0, sizeof(*c));
	if (spawn_pos) {
		for (int k = 0; k < 3; k++) c->pos[k] = isfinite(spawn_pos[k]) ? spawn_pos[k] : 0.0f;
	}
	c->yaw = hw_rcc_wrap_pi(yaw);
	c->walk_speed = HW_RCC_CHAR_WALK_SPEED;
	c->climb_speed = HW_RCC_CHAR_CLIMB_SPEED;
	c->jump_power = HW_RCC_CHAR_JUMP_POWER;
	c->gravity = HW_RCC_CHAR_GRAVITY;
	c->hip_height = HW_RCC_CHAR_HIP_HEIGHT;
	c->max_slope_deg = HW_RCC_CHAR_MAX_SLOPE_DEG;
	c->floor_normal[0] = 0.0f;
	c->floor_normal[1] = 1.0f;
	c->floor_normal[2] = 0.0f;
	c->ladder_normal[0] = 0.0f;
	c->ladder_normal[1] = 0.0f;
	c->ladder_normal[2] = 1.0f;
	c->seat_max_speed = HW_RCC_CHAR_VEHICLE_MAX_SPD;
	c->seat_turn_speed = HW_RCC_CHAR_VEHICLE_TURN_SPD;
	c->state = HW_RCC_HUM_FREEFALL;
	c->prev_state = HW_RCC_HUM_FREEFALL;
}

void hw_rcc_char_set_floor_vel(hw_rcc_char_phys *c, const float floor_vel[3]) {
	if (!c) return;
	if (!floor_vel) {
		c->floor_vel[0] = 0.0f;
		c->floor_vel[1] = 0.0f;
		c->floor_vel[2] = 0.0f;
		return;
	}
	for (int k = 0; k < 3; k++) {
		c->floor_vel[k] = isfinite(floor_vel[k]) ? clampf(floor_vel[k], -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED)
		                                         : 0.0f;
	}
}

void hw_rcc_char_set_platform_stand(hw_rcc_char_phys *c, int platform_stand) {
	if (!c) return;
	uint8_t on = platform_stand ? 1u : 0u;
	c->platform_stand = on;
	if (on) {
		c->on_ladder = 0u;
		c->coyote_s = 0.0f;
		c->jump_buffer_s = 0.0f;
		c->state = HW_RCC_HUM_PLATFORM_STANDING;
	} else if (c->state == HW_RCC_HUM_PLATFORM_STANDING) {
		c->state = c->seated ? HW_RCC_HUM_SEATED : (c->grounded ? HW_RCC_HUM_RUNNING : HW_RCC_HUM_FREEFALL);
	}
}

const char *hw_rcc_hum_state_name(uint8_t state) {
	switch (state) {
	case HW_RCC_HUM_RUNNING:
		return "Running";
	case HW_RCC_HUM_FREEFALL:
		return "Freefall";
	case HW_RCC_HUM_JUMPING:
		return "Jumping";
	case HW_RCC_HUM_CLIMBING:
		return "Climbing";
	case HW_RCC_HUM_SEATED:
		return "Seated";
	case HW_RCC_HUM_LANDED:
		return "Landed";
	case HW_RCC_HUM_DEAD:
		return "Dead";
	case HW_RCC_HUM_PLATFORM_STANDING:
		return "PlatformStanding";
	default:
		return "None";
	}
}

void hw_rcc_char_use_jump_height(hw_rcc_char_phys *c, float jump_height) {
	if (!c || !isfinite(jump_height)) return;
	if (jump_height <= 0.0f) {
		c->jump_power = 0.0f;
		return;
	}
	float g = (isfinite(c->gravity) && c->gravity > 0.0f) ? c->gravity : HW_RCC_CHAR_GRAVITY;
	c->jump_power = (float)sqrt(2.0 * (double)g * (double)jump_height);
}

void hw_rcc_char_set_ground(hw_rcc_char_phys *c, int grounded, float floor_y, const float floor_normal[3]) {
	if (!c) return;
	float n[3];
	norm3_or_up(floor_normal, n);
	c->floor_normal[0] = n[0];
	c->floor_normal[1] = n[1];
	c->floor_normal[2] = n[2];
	if (isfinite(floor_y)) c->floor_y = floor_y;
	if (grounded) {
		float max_deg = isfinite(c->max_slope_deg) ? clampf(c->max_slope_deg, 0.0f, 89.9f) : HW_RCC_CHAR_MAX_SLOPE_DEG;
		float min_ny = cosf(max_deg * (MOTION_PI / 180.0f));
		if (n[1] >= min_ny) {
			if (!c->grounded && c->vel[1] <= 0.0f) c->just_landed = 1u;
			c->grounded = 1u;
			c->coyote_s = HW_RCC_CHAR_COYOTE_S;
			return;
		}
	}
	c->grounded = 0u;
	c->floor_vel[0] = 0.0f;
	c->floor_vel[1] = 0.0f;
	c->floor_vel[2] = 0.0f;
}

void hw_rcc_char_set_ladder(hw_rcc_char_phys *c, int on_ladder, const float ladder_normal[3]) {
	if (!c) return;
	if (on_ladder && !c->seated) {
		float n[3];
		norm3_or_up(ladder_normal, n);
		c->ladder_normal[0] = n[0];
		c->ladder_normal[1] = n[1];
		c->ladder_normal[2] = n[2];
		if (!c->on_ladder && c->vel[1] < 0.0f) c->vel[1] = 0.0f;
		c->on_ladder = 1u;
		c->coyote_s = HW_RCC_CHAR_COYOTE_S;
		c->state = HW_RCC_HUM_CLIMBING;
	} else {
		c->on_ladder = 0u;
		if (c->state == HW_RCC_HUM_CLIMBING) {
			c->state = c->grounded ? HW_RCC_HUM_RUNNING : HW_RCC_HUM_FREEFALL;
		}
	}
}

void hw_rcc_char_sit(hw_rcc_char_phys *c, int seated, const float seat_pos[3], float seat_yaw, int is_vehicle,
                     float max_speed, float turn_speed) {
	if (!c) return;
	if (seated) {
		c->seated = 1u;
		c->is_vehicle = is_vehicle ? 1u : 0u;
		c->on_ladder = 0u;
		c->grounded = 0u;
		c->vel[0] = 0.0f;
		c->vel[1] = 0.0f;
		c->vel[2] = 0.0f;
		if (seat_pos) {
			for (int k = 0; k < 3; k++) {
				if (isfinite(seat_pos[k])) c->pos[k] = seat_pos[k];
			}
		}
		if (isfinite(seat_yaw)) c->yaw = hw_rcc_wrap_pi(seat_yaw);
		c->seat_max_speed = (isfinite(max_speed) && max_speed >= 0.0f) ? max_speed : HW_RCC_CHAR_VEHICLE_MAX_SPD;
		c->seat_turn_speed = (isfinite(turn_speed) && turn_speed >= 0.0f) ? turn_speed : HW_RCC_CHAR_VEHICLE_TURN_SPD;
		c->state = HW_RCC_HUM_SEATED;
	} else {
		c->seated = 0u;
		c->is_vehicle = 0u;
		if (c->state == HW_RCC_HUM_SEATED) c->state = HW_RCC_HUM_FREEFALL;
	}
}

void hw_rcc_char_apply_impulse(hw_rcc_char_phys *c, const float impulse[3]) {
	if (!c || !impulse) return;
	if (!isfinite(impulse[0]) || !isfinite(impulse[1]) || !isfinite(impulse[2])) return;
	for (int k = 0; k < 3; k++) {
		double v = (double)c->vel[k] + (double)impulse[k];
		c->vel[k] = isfinite(v) ? clampf((float)v, -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED) : 0.0f;
	}
	if (impulse[1] > 4.0f) {
		c->grounded = 0u;
		c->coyote_s = 0.0f;
		if (c->seated) {
			c->seated = 0u;
			c->is_vehicle = 0u;
		}
		c->state = HW_RCC_HUM_FREEFALL;
	}
}

int hw_rcc_char_teleport(hw_rcc_char_phys *c, hw_rcc_motion_ring *ring, uint64_t t_us, const float pos[3], float yaw) {
	if (!c || !pos) return 0;
	if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]) || !isfinite(yaw)) return 0;
	c->pos[0] = pos[0];
	c->pos[1] = pos[1];
	c->pos[2] = pos[2];
	c->vel[0] = 0.0f;
	c->vel[1] = 0.0f;
	c->vel[2] = 0.0f;
	c->yaw = hw_rcc_wrap_pi(yaw);
	c->coyote_s = 0.0f;
	c->jump_buffer_s = 0.0f;
	c->floor_vel[0] = 0.0f;
	c->floor_vel[1] = 0.0f;
	c->floor_vel[2] = 0.0f;
	c->grounded = 0u;
	c->on_ladder = 0u;
	c->seated = 0u;
	c->is_vehicle = 0u;
	c->platform_stand = 0u;
	c->just_jumped = 0u;
	c->just_landed = 0u;
	c->prev_state = c->state;
	c->state = HW_RCC_HUM_FREEFALL;
	if (ring) {
		hw_rcc_motion_reset(ring);
		(void)hw_rcc_motion_push(ring, t_us, c->pos, c->yaw);
	}
	return 1;
}

void hw_rcc_char_step(hw_rcc_char_phys *c, float dt_s, float move_x, float move_z, int jump_pressed, float throttle,
                      float steer) {
	if (!c || c->state == HW_RCC_HUM_DEAD) return;
	if (!isfinite(dt_s) || dt_s <= 0.0f) return;
	if (dt_s > 0.1f) dt_s = 0.1f;

	c->prev_state = c->state;
	c->just_jumped = 0u;
	c->just_landed = 0u;

	if (!isfinite(move_x)) move_x = 0.0f;
	if (!isfinite(move_z)) move_z = 0.0f;
	double mlen = sqrt((double)move_x * move_x + (double)move_z * move_z);
	if (mlen > 1.0) {
		move_x = (float)((double)move_x / mlen);
		move_z = (float)((double)move_z / mlen);
	}

	float grav = (isfinite(c->gravity) && c->gravity >= 0.0f) ? c->gravity : HW_RCC_CHAR_GRAVITY;

	// PlatformStand disables active locomotion/jumping; gravity and velocity still integrate.
	if (c->platform_stand) {
		c->state = HW_RCC_HUM_PLATFORM_STANDING;
		if (!c->grounded) {
			float prev_vy = c->vel[1];
			c->vel[1] = clampf(prev_vy - grav * dt_s, -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED);
			float avg_vy = 0.5f * (prev_vy + c->vel[1]);
			c->pos[0] += c->vel[0] * dt_s;
			c->pos[1] += avg_vy * dt_s;
			c->pos[2] += c->vel[2] * dt_s;
			if (c->pos[1] < c->floor_y && prev_vy <= 0.0f && isfinite(c->floor_y)) {
				c->pos[1] = c->floor_y;
				c->vel[1] = 0.0f;
				c->grounded = 1u;
				c->just_landed = 1u;
			}
		} else {
			c->vel[0] = c->floor_vel[0];
			c->vel[2] = c->floor_vel[2];
			c->pos[0] += c->vel[0] * dt_s;
			c->pos[2] += c->vel[2] * dt_s;
		}
		return;
	}

	if (jump_pressed) {
		c->jump_buffer_s = HW_RCC_CHAR_JUMP_BUFFER_S;
	} else if (c->jump_buffer_s > 0.0f) {
		c->jump_buffer_s = c->jump_buffer_s > dt_s ? c->jump_buffer_s - dt_s : 0.0f;
	}

	if (c->grounded) {
		c->coyote_s = HW_RCC_CHAR_COYOTE_S;
	} else if (c->coyote_s > 0.0f) {
		c->coyote_s = c->coyote_s > dt_s ? c->coyote_s - dt_s : 0.0f;
	}

	float walk_spd = (isfinite(c->walk_speed) && c->walk_speed >= 0.0f) ? c->walk_speed : HW_RCC_CHAR_WALK_SPEED;
	float climb_spd = (isfinite(c->climb_speed) && c->climb_speed >= 0.0f) ? c->climb_speed : HW_RCC_CHAR_CLIMB_SPEED;
	float jump_pwr = (isfinite(c->jump_power) && c->jump_power >= 0.0f) ? c->jump_power : HW_RCC_CHAR_JUMP_POWER;

	// Seated on Seat or VehicleSeat.
	if (c->seated) {
		if (c->jump_buffer_s > 0.0f) {
			c->seated = 0u;
			c->is_vehicle = 0u;
			c->vel[1] = jump_pwr;
			c->jump_buffer_s = 0.0f;
			c->coyote_s = 0.0f;
			c->just_jumped = 1u;
			c->state = HW_RCC_HUM_JUMPING;
		} else if (c->is_vehicle) {
			float thr = isfinite(throttle) ? clampf(throttle, -1.0f, 1.0f) : 0.0f;
			float str = isfinite(steer) ? clampf(steer, -1.0f, 1.0f) : 0.0f;
			float vmax = isfinite(c->seat_max_speed) ? clampf(c->seat_max_speed, 0.0f, HW_RCC_CHAR_MAX_SPEED)
			                                         : HW_RCC_CHAR_VEHICLE_MAX_SPD;
			float turn = isfinite(c->seat_turn_speed) ? c->seat_turn_speed : HW_RCC_CHAR_VEHICLE_TURN_SPD;
			c->yaw = hw_rcc_wrap_pi(c->yaw - str * turn * dt_s);
			float fwd_x = sinf(c->yaw);
			float fwd_z = -cosf(c->yaw);
			c->vel[0] = fwd_x * thr * vmax;
			c->vel[1] = 0.0f;
			c->vel[2] = fwd_z * thr * vmax;
			c->pos[0] += c->vel[0] * dt_s;
			c->pos[2] += c->vel[2] * dt_s;
			return;
		} else {
			c->vel[0] = 0.0f;
			c->vel[1] = 0.0f;
			c->vel[2] = 0.0f;
			return;
		}
	}

	// Climbing a TrussPart ladder.
	int keep_kick_vel = 0;
	if (c->on_ladder) {
		if (c->jump_buffer_s > 0.0f) {
			// Push away from the ladder face with jump impulse.
			c->on_ladder = 0u;
			c->vel[0] = c->ladder_normal[0] * walk_spd * 0.5f;
			c->vel[1] = jump_pwr;
			c->vel[2] = c->ladder_normal[2] * walk_spd * 0.5f;
			c->jump_buffer_s = 0.0f;
			c->coyote_s = 0.0f;
			c->just_jumped = 1u;
			c->state = HW_RCC_HUM_JUMPING;
			keep_kick_vel = 1;
		} else {
			float climb_in = -move_z;
			c->vel[0] = move_x * walk_spd * 0.5f;
			c->vel[1] = climb_in * climb_spd;
			c->vel[2] = 0.0f;
			c->pos[0] += c->vel[0] * dt_s;
			c->pos[1] += c->vel[1] * dt_s;
			c->pos[2] += c->vel[2] * dt_s;
			c->state = HW_RCC_HUM_CLIMBING;
			return;
		}
	}

	// Ground / airborne jump check with coyote time and jump buffer.
	// Inherit standing conveyor / moving-platform velocity on takeoff.
	if (!keep_kick_vel && c->jump_buffer_s > 0.0f && c->coyote_s > 0.0f) {
		c->vel[0] = move_x * walk_spd + c->floor_vel[0];
		c->vel[1] = jump_pwr + c->floor_vel[1];
		c->vel[2] = move_z * walk_spd + c->floor_vel[2];
		c->floor_vel[0] = 0.0f;
		c->floor_vel[1] = 0.0f;
		c->floor_vel[2] = 0.0f;
		c->grounded = 0u;
		c->coyote_s = 0.0f;
		c->jump_buffer_s = 0.0f;
		c->just_jumped = 1u;
		c->state = HW_RCC_HUM_JUMPING;
		keep_kick_vel = 1;
	}

	// Horizontal locomotion (slope-projected with conveyor velocity when grounded; blend gently
	// in air so knockback and ladder jump-off impulses carry momentum instead of cancelling instantly).
	if (!keep_kick_vel) {
		float target_vx = move_x * walk_spd;
		float target_vz = move_z * walk_spd;
		if (c->grounded) {
			c->vel[0] = clampf(target_vx + c->floor_vel[0], -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED);
			c->vel[2] = clampf(target_vz + c->floor_vel[2], -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED);
		} else {
			// Air acceleration rate (studs/s^2) matching responsive Roblox air control while
			// preserving knockback impulses across multiple ticks.
			float air_step = walk_spd * 6.0f * dt_s;
			if (mlen > 0.05) {
				float dx = target_vx - c->vel[0];
				float dz = target_vz - c->vel[2];
				double dlen = sqrt((double)dx * dx + (double)dz * dz);
				if (dlen <= (double)air_step) {
					c->vel[0] = target_vx;
					c->vel[2] = target_vz;
				} else if (dlen > 1e-6) {
					float s = air_step / (float)dlen;
					c->vel[0] += dx * s;
					c->vel[2] += dz * s;
				}
			}
		}
		if (mlen > 0.05) {
			c->yaw = hw_rcc_wrap_pi(atan2f(move_x, -move_z));
		}
	}

	if (c->grounded) {
		float ny = c->floor_normal[1] > 0.05f ? c->floor_normal[1] : 1.0f;
		float slope_vy = -(c->floor_normal[0] * c->vel[0] + c->floor_normal[2] * c->vel[2]) / ny;
		c->vel[1] = clampf(slope_vy, -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED);
		c->pos[0] += c->vel[0] * dt_s;
		c->pos[1] += c->vel[1] * dt_s;
		c->pos[2] += c->vel[2] * dt_s;
		c->state = HW_RCC_HUM_RUNNING;
	} else {
		float prev_vy = c->vel[1];
		c->vel[1] = clampf(prev_vy - grav * dt_s, -HW_RCC_CHAR_MAX_SPEED, HW_RCC_CHAR_MAX_SPEED);
		float avg_vy = 0.5f * (prev_vy + c->vel[1]);
		c->pos[0] += c->vel[0] * dt_s;
		c->pos[1] += avg_vy * dt_s;
		c->pos[2] += c->vel[2] * dt_s;
		// Prevent tunneling through a known floor plane during a step.
		if (c->pos[1] < c->floor_y && prev_vy <= 0.0f && isfinite(c->floor_y)) {
			c->pos[1] = c->floor_y;
			c->vel[1] = 0.0f;
			c->grounded = 1u;
			c->coyote_s = HW_RCC_CHAR_COYOTE_S;
			c->just_landed = 1u;
			c->state = HW_RCC_HUM_LANDED;
		} else if (c->state != HW_RCC_HUM_JUMPING || c->vel[1] <= 0.0f) {
			c->state = HW_RCC_HUM_FREEFALL;
		}
	}
}
