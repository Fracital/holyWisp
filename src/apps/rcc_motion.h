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

// ---- character physics (Humanoid locomotion, climbing, seats, impulse, teleport) --------------

#define HW_RCC_CHAR_WALK_SPEED       16.0f  // Roblox Humanoid.WalkSpeed default (studs/s)
#define HW_RCC_CHAR_CLIMB_SPEED      11.2f  // TrussPart ladder climb speed (0.7 * WalkSpeed)
#define HW_RCC_CHAR_JUMP_POWER       50.0f  // Roblox Humanoid.JumpPower default (studs/s)
#define HW_RCC_CHAR_JUMP_HEIGHT      7.2f   // Roblox Humanoid.JumpHeight default (studs)
#define HW_RCC_CHAR_GRAVITY          196.2f // Roblox Workspace.Gravity default (studs/s^2)
#define HW_RCC_CHAR_HIP_HEIGHT       2.0f   // Roblox R15 Humanoid.HipHeight default (studs)
#define HW_RCC_CHAR_MAX_SLOPE_DEG    89.0f  // Roblox Humanoid.MaxSlopeAngle default (deg)
#define HW_RCC_CHAR_COYOTE_S         0.12f  // grace window after leaving ground where jump fires
#define HW_RCC_CHAR_JUMP_BUFFER_S    0.12f  // input buffer before touching ground
#define HW_RCC_CHAR_VEHICLE_MAX_SPD  25.0f  // Roblox VehicleSeat.MaxSpeed default (studs/s)
#define HW_RCC_CHAR_VEHICLE_TURN_SPD 1.0f   // Roblox VehicleSeat.TurnSpeed default (rad/s)
#define HW_RCC_CHAR_MAX_SPEED        250.0f // hard clamp on character speed (anti-tunneling)

enum {
	HW_RCC_HUM_RUNNING = 0,
	HW_RCC_HUM_FREEFALL = 1,
	HW_RCC_HUM_JUMPING = 2,
	HW_RCC_HUM_CLIMBING = 3,
	HW_RCC_HUM_SEATED = 4,
	HW_RCC_HUM_LANDED = 5,
	HW_RCC_HUM_DEAD = 6,
	HW_RCC_HUM_PLATFORM_STANDING = 7
};

typedef struct hw_rcc_char_phys {
	float pos[3];          // HumanoidRootPart position (studs)
	float vel[3];          // Linear velocity (studs/s)
	float yaw;             // Heading angle (radians, wrapped to (-pi, pi])
	float walk_speed;      // Studs/s
	float climb_speed;     // Studs/s
	float jump_power;      // Studs/s
	float gravity;         // Studs/s^2 (positive downward magnitude)
	float hip_height;      // Studs
	float max_slope_deg;   // Degrees
	float floor_y;         // World Y of the last grounded floor contact
	float floor_normal[3]; // Unit surface normal of ground (default {0, 1, 0})
	float floor_vel[3];    // Standing surface AssemblyLinearVelocity (conveyors / moving platforms)
	float ladder_normal[3];
	float coyote_s;        // Remaining coyote-time window (s)
	float jump_buffer_s;   // Remaining jump-buffer window (s)
	float seat_max_speed;  // VehicleSeat.MaxSpeed (studs/s)
	float seat_turn_speed; // VehicleSeat.TurnSpeed (rad/s)
	uint8_t state;         // HW_RCC_HUM_*
	uint8_t prev_state;    // Previous HW_RCC_HUM_* for state transition detection
	uint8_t grounded;      // On walkable ground
	uint8_t on_ladder;     // Touching a TrussPart / ladder
	uint8_t seated;        // Seated on Seat or VehicleSeat
	uint8_t is_vehicle;    // 1 if VehicleSeat, 0 if plain Seat
	uint8_t platform_stand; // Roblox Humanoid.PlatformStand (disables active locomotion/jump)
	uint8_t just_jumped;   // Edge flag set on the step where jump impulse fired
	uint8_t just_landed;   // Edge flag set on the step where landing occurred
} hw_rcc_char_phys;

// Initialize a character at spawn_pos with Roblox Humanoid defaults.
void hw_rcc_char_init(hw_rcc_char_phys *c, const float spawn_pos[3], float yaw);

// Set JumpPower from JumpHeight using Roblox's UseJumpPower=false formula: sqrt(2 * g * h).
void hw_rcc_char_use_jump_height(hw_rcc_char_phys *c, float jump_height);

// Update ground contact state and floor normal (rejects slopes steeper than max_slope_deg).
void hw_rcc_char_set_ground(hw_rcc_char_phys *c, int grounded, float floor_y, const float floor_normal[3]);

// Set the standing floor surface velocity (conveyor belt / moving platform AssemblyLinearVelocity).
void hw_rcc_char_set_floor_vel(hw_rcc_char_phys *c, const float floor_vel[3]);

// Toggle Roblox Humanoid.PlatformStand (ragdoll/stunned: disables active walking, climbing, jumping).
void hw_rcc_char_set_platform_stand(hw_rcc_char_phys *c, int platform_stand);

// Return the canonical Roblox Enum.HumanoidStateType name for a HW_RCC_HUM_* state.
const char *hw_rcc_hum_state_name(uint8_t state);

// Update TrussPart / ladder proximity. Entering a ladder clears downward velocity.
void hw_rcc_char_set_ladder(hw_rcc_char_phys *c, int on_ladder, const float ladder_normal[3]);

// Seat or unseat the character on a Seat or VehicleSeat.
void hw_rcc_char_sit(hw_rcc_char_phys *c, int seated, const float seat_pos[3], float seat_yaw, int is_vehicle,
                     float max_speed, float turn_speed);

// Apply an instantaneous knockback/pad/explosion impulse (studs/s delta).
void hw_rcc_char_apply_impulse(hw_rcc_char_phys *c, const float impulse[3]);

// Server-authoritative teleport/respawn (obby checkpoints, kill-bricks).
// Zeroes velocity, clears jump/coyote/seated/ladder flags, resets ring, and pushes the new pose.
int hw_rcc_char_teleport(hw_rcc_char_phys *c, hw_rcc_motion_ring *ring, uint64_t t_us, const float pos[3], float yaw);

// Step character locomotion by dt_s (clamped to [0, 0.1] s).
// move_x/move_z are world-space or heading-relative desired direction components (clamped to unit len).
// throttle/steer in [-1, 1] drive VehicleSeat motion when seated with is_vehicle=1.
void hw_rcc_char_step(hw_rcc_char_phys *c, float dt_s, float move_x, float move_z, int jump_pressed, float throttle,
                      float steer);

#ifdef __cplusplus
}
#endif

#endif
