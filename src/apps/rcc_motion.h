/*
 * apps/rcc_motion.h - server-side snapshot interpolation and arm/tool hold state for RCC rooms.
 *
 * Two small pieces of state that rcc_rooms.c keeps per player session:
 *
 *  - hw_rcc_motion_ring: the last few position and yaw snapshots the server received for a player,
 *    stamped with the server's monotonic clock. hw_rcc_motion_sample_at() reconstructs the pose at a
 *    render time that lies a fixed delay in the past, so the rate at which peers are sent updates no
 *    longer decides what they see: sampling the same ring at 10 Hz or at 60 Hz walks the same path.
 *    Between two snapshots the pose is interpolated; past the newest one it is extrapolated from the
 *    last measured velocity for at most HW_RCC_MOTION_EXTRAP_MAX_US and then held. A jump larger than
 *    HW_RCC_MOTION_TELEPORT_DIST between two snapshots is a teleport (void respawn) and is never
 *    interpolated across.
 *
 *  - hw_rcc_arms: the target and the current angle of each shoulder and elbow, the hand that holds a
 *    tool, and the grip state. The current angles slew toward the targets at a bounded angular rate,
 *    so an equip, an unequip or a change of hand is a continuous motion, not a pose that snaps.
 *
 * Pure C11, no allocation, no dependency on the rest of the server, so tests/test_rcc_motion.c can
 * drive it directly.
 */
#ifndef HOLYWISP_APPS_RCC_MOTION_H
#define HOLYWISP_APPS_RCC_MOTION_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_RCC_MOTION_RING          8u
#define HW_RCC_MOTION_DELAY_US      100000ull  // render this far behind the newest snapshot
#define HW_RCC_MOTION_EXTRAP_MAX_US 100000ull  // bounded extrapolation past the newest snapshot
#define HW_RCC_MOTION_TELEPORT_DIST 20.0f      // studs between two snapshots that is a teleport
#define HW_RCC_MOTION_MIN_DT_US     1000ull    // snapshots closer than this are merged
#define HW_RCC_MOTION_RESYNC_US     1500000ull // clock lag beyond this restarts the clock

typedef struct hw_rcc_motion_snap {
	uint64_t t_us;
	float pos[3];
	float yaw;
	uint8_t teleport; // this snapshot was reached by a teleport from the previous one
} hw_rcc_motion_snap;

typedef struct hw_rcc_motion_ring {
	hw_rcc_motion_snap s[HW_RCC_MOTION_RING];
	uint8_t head;  // index of the next write
	uint8_t count; // valid snapshots, at most HW_RCC_MOTION_RING
	uint8_t clock_valid;
	uint64_t render_us;   // the render clock: where in snapshot time the sampler is now
	uint64_t last_now_us; // server time of the previous hw_rcc_motion_advance
} hw_rcc_motion_ring;

enum {
	HW_RCC_MOTION_EMPTY = 0,
	HW_RCC_MOTION_INTERP = 1, // between two snapshots
	HW_RCC_MOTION_EXTRAP = 2, // past the newest, inside the bounded window
	HW_RCC_MOTION_HELD = 3,   // past the window, holding the last extrapolated pose
	HW_RCC_MOTION_EARLY = 4   // before the oldest snapshot (a joiner): the oldest pose
};

typedef struct hw_rcc_motion_sample {
	float pos[3];
	float vel[3];   // studs per second
	float yaw;      // radians, wrapped to (-pi, pi]
	float yaw_rate; // radians per second
	uint64_t extrap_us;
	int state;
} hw_rcc_motion_sample;

void hw_rcc_motion_reset(hw_rcc_motion_ring *r);

// Append a snapshot. A time not after the newest one is dropped (returns 0); returns 1 when stored.
// A snapshot within HW_RCC_MOTION_MIN_DT_US of the newest replaces it.
int hw_rcc_motion_push(hw_rcc_motion_ring *r, uint64_t t_us, const float pos[3], float yaw);

// Reconstruct the pose at render_us. Returns the state, HW_RCC_MOTION_EMPTY when there is nothing.
int hw_rcc_motion_sample_at(const hw_rcc_motion_ring *r, uint64_t render_us, hw_rcc_motion_sample *out);

// Advance the render clock to server time now_us and return it. The clock never runs before the
// oldest snapshot, so a joiner starts on its first snapshot and builds the delay buffer at 0.8x
// instead of holding still and then catching up. The clock aims at now_us minus
// HW_RCC_MOTION_DELAY_US but runs at a bounded rate (0.8x to 1.5x real time) to get there, and never
// runs more than HW_RCC_MOTION_EXTRAP_MAX_US past the newest snapshot, so after a silence the pose
// resumes from where the bounded extrapolation stopped and catches up smoothly instead of jumping.
// A lag over HW_RCC_MOTION_RESYNC_US (a joiner, a long stall) restarts the clock at the target.
uint64_t hw_rcc_motion_advance(hw_rcc_motion_ring *r, uint64_t now_us);

float hw_rcc_wrap_pi(float a);

// ---- arms and tool hold -----------------------------------------------------------------------

#define HW_RCC_ARM_LEFT  0u // index into the angle arrays
#define HW_RCC_ARM_RIGHT 1u

// The hand that holds a tool. Zero is the right hand, so a zeroed session starts as the default.
#define HW_RCC_HAND_RIGHT 0u
#define HW_RCC_HAND_LEFT  1u

// Angular rate limits, radians per second.
#define HW_RCC_ARM_SHOULDER_RATE 9.0f
#define HW_RCC_ARM_ELBOW_RATE    12.0f
// Angle limits (R6 shoulder swings a full half turn each way; an elbow bends one way only).
#define HW_RCC_ARM_SHOULDER_MAX 3.14159265f
#define HW_RCC_ARM_ELBOW_MAX    2.61799388f
// Elbow bend while a tool is held, and the fraction of a forward walk swing that bends the elbow.
#define HW_RCC_ARM_HOLD_ELBOW  0.35f
#define HW_RCC_ARM_SWING_ELBOW 0.6f
// Weld C0 position of a tool Handle in the holding arm's frame (the arm's lower end), studs. The
// weld builder and the debug JSON both read this one definition.
#define HW_RCC_GRIP_C0_X 0.0f
#define HW_RCC_GRIP_C0_Y -1.0f
#define HW_RCC_GRIP_C0_Z 0.0f
// Shoulder angle that holds a tool straight out in front of the character.
#define HW_RCC_ARM_HOLD_SHOULDER 1.57079633f

typedef struct hw_rcc_arms {
	float shoulder[2]; // current angle, radians, index HW_RCC_ARM_*
	float elbow[2];
	float shoulder_target[2];
	float elbow_target[2];
	uint8_t holding;       // a tool is held
	uint8_t hand;          // HW_RCC_HAND_RIGHT or HW_RCC_HAND_LEFT: the hand that holds it
	uint8_t grip;          // 0 open, 1 closed on the tool
	uint8_t override_mask; // bit per arm index: shoulder/elbow targets were set explicitly
	float walk_swing;      // walk swing angle derived from the player's movement
	uint64_t last_step_us;
} hw_rcc_arms;

void hw_rcc_arms_init(hw_rcc_arms *a);

// Hold or release a tool in a hand. The arm that holds it gets the hold target, the other arm
// returns to rest. An explicit pose (hw_rcc_arms_set_target) on an arm survives until it is cleared.
void hw_rcc_arms_set_hold(hw_rcc_arms *a, int holding, uint8_t hand);

// Set explicit targets (radians, clamped) for one arm. Returns 0, or -1 for a bad arm or NaN.
int hw_rcc_arms_set_target(hw_rcc_arms *a, uint8_t arm, float shoulder, float elbow);

// Drop explicit targets so the hold state (or rest) decides again.
void hw_rcc_arms_clear_override(hw_rcc_arms *a, uint8_t arm);

// Advance the current angles toward the targets to now_us. Returns 1 when any angle moved.
// The first call only stamps the clock. dt is capped so a stalled tick does not jump an arm.
int hw_rcc_arms_step(hw_rcc_arms *a, uint64_t now_us);

// True while an angle is still short of its target.
int hw_rcc_arms_moving(const hw_rcc_arms *a);

// Feed the walk swing (radians, forward positive for the left arm) derived from the player's real
// movement. An arm that is neither holding nor overridden takes it as its shoulder target, the
// opposite sign on the right arm, and bends its elbow with the forward swing.
void hw_rcc_arms_set_walk(hw_rcc_arms *a, float swing);

// The shoulder angle the Part CFrame and the shoulder Motor6D use: the slewed state, nothing added.
float hw_rcc_arm_pose_angle(const hw_rcc_arms *a, uint8_t arm);

#ifdef __cplusplus
}
#endif

#endif
