/*
 * src/engine/luau_roblox_api.c - Full 2006-2026 Roblox API surface bound onto hw_luau_vm.
 *
 * Covers legacy 2006-2017 idioms (Game/Workspace, ypcall, LoadLibrary RbxUtility/RbxGui/
 * RbxStamper, camelCase Instance methods, BodyMovers, HopperBin/Tool, Hint/Message, Humanoid,
 * Seat/VehicleSeat, ValueBase) and modern Roblox services & datatypes (Players, Workspace,
 * ReplicatedStorage, ServerStorage, ServerScriptService, Lighting, SoundService, Debris,
 * RunService, TweenService, CollectionService, DataStoreService, PhysicsService,
 * MarketplaceService, BadgeService, TeleportService, PathfindingService, HttpService JSON/GUID,
 * Teams, Chat, TextService, UserInputService, ContextActionService, GuiService, Stats, Terrain,
 * Vector2/Vector3/CFrame/Color3/BrickColor/UDim/UDim2/Rect/Ray/Region3/NumberRange/
 * NumberSequence/ColorSequence/TweenInfo/RaycastParams/OverlapParams, Enum.*).
 *
 * All time, scheduling, GUID generation, and tweens are 100% deterministic and tick-driven.
 */
#include "luau_roblox_api.h"

#include "../apps/rcc_rooms.h"
#include "physics.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_SCHED_ARGS    8
#define MAX_SCHED_TASKS   256
#define MAX_ACTIVE_TWEENS 128
#define MAX_DEBRIS_ITEMS  256
#define MAX_MOVETOS       64
#define MAX_SOUND_TIMERS  64
#define MAX_PROMPT_HOLDS  32
#define MAX_BIND_CLOSE    16

typedef struct sound_timer {
	int active;
	int paused;
	int looped;
	int loop_count;
	double length;
	hw_luau_table *sound;
	double remaining;
} sound_timer;

typedef struct prompt_hold {
	int active;
	hw_luau_table *prompt;
	hw_luau_val plr;
	double remaining;
} prompt_hold;

typedef struct moveto_req {
	hw_luau_table *hum;
	hw_luau_table *target_part;
	double target_pos[3];
	double elapsed;
	int active;
} moveto_req;

typedef struct sched_task {
	hw_luau_val fn;
	hw_luau_val args[MAX_SCHED_ARGS];
	int nargs;
	double fire_time;
	int active;
} sched_task;

typedef struct debris_item {
	hw_luau_val inst;
	double remaining;
	int active;
} debris_item;

enum tween_ease_style {
	TW_STYLE_LINEAR = 0,
	TW_STYLE_QUAD = 1,
	TW_STYLE_SINE = 2,
	TW_STYLE_BACK = 3,
	TW_STYLE_BOUNCE = 4
};

enum tween_ease_dir {
	TW_DIR_OUT = 0,
	TW_DIR_IN = 1,
	TW_DIR_INOUT = 2
};

typedef struct active_tween {
	hw_luau_table *tween_obj;
	hw_luau_table *target;
	hw_luau_table *goals;
	hw_luau_table *starts;
	double duration;
	double elapsed;
	double delay_time;
	double delay_left;
	int easing_style;
	int easing_dir;
	int repeat_count;
	int repeats_done;
	int reverses;
	int reversing;
	int active;
} active_tween;

typedef struct roblox_ctx {
	hw_luau_table *vec2_mt;
	hw_luau_table *vec3_mt;
	hw_luau_table *cframe_mt;
	hw_luau_table *color3_mt;
	hw_luau_table *brickcolor_mt;
	hw_luau_table *udim_mt;
	hw_luau_table *udim2_mt;
	hw_luau_table *rect_mt;
	hw_luau_table *ray_mt;
	hw_luau_table *region3_mt;
	hw_luau_table *numrange_mt;
	hw_luau_table *numseq_mt;
	hw_luau_table *colseq_mt;
	hw_luau_table *tweeninfo_mt;
	hw_luau_table *rayparams_mt;
	hw_luau_table *overlapparams_mt;
	hw_luau_table *enum_root_mt;
	hw_luau_table *enum_type_mt;
	hw_luau_table *enum_item_mt;
	hw_luau_table *signal_mt;
	hw_luau_table *conn_mt;
	hw_luau_table *inst_mt;
	hw_luau_table *inst_methods;
	hw_luau_table *tween_mt;
	hw_luau_table *datastore_mt;

	hw_luau_table *game;
	hw_luau_table *workspace;
	hw_luau_table *run_service;
	hw_luau_table *tween_service;
	hw_luau_table *services;
	hw_luau_table *script_obj;
	hw_luau_table *tags_by_name; // tag_name -> { inst1, inst2, ... }
	hw_luau_table *tag_added_sigs;   // tag_name -> RBXScriptSignal
	hw_luau_table *tag_removed_sigs; // tag_name -> RBXScriptSignal
	hw_luau_table *datastores;   // store_key -> { k = v }
	hw_luau_table *awarded_badges; // "uid:badgeId" -> true
	hw_luau_table *owned_passes;   // "uid:passId" -> true
	hw_luau_table *mem_maps;       // name -> MemoryStoreSortedMap
	hw_luau_table *mem_queues;     // name -> MemoryStoreQueue
	uint64_t mem_queue_seq;
	double sim_time;
	char col_groups[32][64];
	int col_group_count;
	uint8_t col_matrix[32][32];
	hw_luau_table *enum_cache;   // enum_type_name -> enum_type table
	hw_luau_table *by_ref;       // .rbxl ref (int) -> Instance table
	hw_luau_table *players_by_id; // str(user_id) -> Player Instance table

	uint64_t guid_seq;

	sched_task *tasks;
	size_t task_count;
	size_t task_cap;

	active_tween *tweens;
	size_t tween_count;
	size_t tween_cap;

	debris_item *debris;
	size_t debris_count;
	size_t debris_cap;

	moveto_req movetos[MAX_MOVETOS];
	sound_timer sounds[MAX_SOUND_TIMERS];
	prompt_hold holds[MAX_PROMPT_HOLDS];
	hw_luau_val bind_close_cbs[MAX_BIND_CLOSE];
	int bind_close_count;
	struct hw_physics_world *phys_world;

	hw_luau_remote_fn remote_cb;
	void *remote_ctx;

	hw_luau_mut_fn mut_cb;
	void *mut_ctx;
	int hydrating;
	int32_t next_ref;
	uint64_t place_id;

	hw_luau_era era;
	double wait_default_dt;
} roblox_ctx;

static void emit_mut(roblox_ctx *rc, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                     const hw_luau_val *args, int nargs) {
	if (rc && rc->mut_cb && !rc->hydrating) {
		rc->mut_cb(rc->mut_ctx, kind, inst, prop_name, val, args, nargs);
	}
}

static hw_luau_table *inst_props_tbl(hw_luau_table *inst) {
	if (!inst) return NULL;
	hw_luau_val pv = hw_luau_table_get_str(inst, "_props");
	return (pv.type == HW_LUAU_TABLE && pv.as.t) ? pv.as.t : inst;
}

static hw_luau_val inst_get_prop(hw_luau_table *inst, const char *k) {
	if (!inst || !k) return hw_luau_nil();
	hw_luau_val pv = hw_luau_table_get_str(inst, "_props");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val v = hw_luau_table_get_str(pv.as.t, k);
		if (v.type != HW_LUAU_NIL) return v;
	}
	return hw_luau_table_get_str(inst, k);
}

static int inst_set_prop(hw_luau_vm *vm, hw_luau_table *inst, const char *k, hw_luau_val v) {
	if (!vm || !inst || !k) return -1;
	return hw_luau_table_set_str(vm, inst_props_tbl(inst), k, v);
}

static roblox_ctx *get_ctx(hw_luau_vm *vm) {
	return (roblox_ctx *)hw_luau_vm_host_ctx(vm);
}

static void msg_unsub_vm(hw_luau_vm *vm);

static void roblox_ctx_free(hw_luau_vm *vm, void *p) {
	roblox_ctx *rc = (roblox_ctx *)p;
	if (!rc) return;
	msg_unsub_vm(vm);
	if (rc->tasks) hw_luau_free(vm, rc->tasks, rc->task_cap * sizeof(sched_task));
	if (rc->tweens) hw_luau_free(vm, rc->tweens, rc->tween_cap * sizeof(active_tween));
	if (rc->debris) hw_luau_free(vm, rc->debris, rc->debris_cap * sizeof(debris_item));
	hw_luau_free(vm, rc, sizeof(*rc));
}

static double num_arg(const hw_luau_val *a, int n, int idx, double def) {
	if (idx < n && a[idx].type == HW_LUAU_NUM) return a[idx].as.n;
	return def;
}

static int bool_arg(const hw_luau_val *a, int n, int idx, int def) {
	if (idx < n && a[idx].type == HW_LUAU_BOOL) return a[idx].as.b != 0;
	return def;
}

static const char *str_arg(const hw_luau_val *a, int n, int idx, const char *def) {
	if (idx < n && a[idx].type == HW_LUAU_STR && a[idx].as.s) return hw_luau_str_data(a[idx].as.s);
	return def;
}

static double tbl_num(const hw_luau_table *t, const char *k, double def) {
	hw_luau_val v = hw_luau_table_get_str(t, k);
	return v.type == HW_LUAU_NUM ? v.as.n : def;
}

static int is_type(hw_luau_val v, const char *tname) {
	if (v.type != HW_LUAU_TABLE || !v.as.t) return 0;
	hw_luau_table *mt = hw_luau_table_get_metatable(v.as.t);
	if (!mt) return 0;
	hw_luau_val tt = hw_luau_table_get_str(mt, "__type");
	return tt.type == HW_LUAU_STR && strcmp(hw_luau_str_data(tt.as.s), tname) == 0;
}

static hw_luau_val str_val(hw_luau_vm *vm, const char *s) {
	return hw_luau_str_val(hw_luau_str_from_cstr(vm, s ? s : ""));
}

static hw_luau_val make_signal(hw_luau_vm *vm);
static hw_luau_err signal_fire(hw_luau_vm *vm, hw_luau_val sig, const hw_luau_val *args, int nargs);
static hw_luau_table *make_instance(hw_luau_vm *vm, const char *cls_name, const char *name);
static void set_instance_parent(hw_luau_vm *vm, hw_luau_table *child, hw_luau_val new_parent);
static void trigger_explosion(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *exp);
static int part_apply_impulse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int part_apply_angular_impulse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int enqueue_task(hw_luau_vm *vm, double delay_sec, hw_luau_val fn, const hw_luau_val *args, int nargs);
static hw_luau_val get_or_create_service(hw_luau_vm *vm, const char *sname);
static hw_luau_val find_which_isa(hw_luau_val parent, const char *want, int recursive, int depth);
static int team_get_players_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int workspace_get_part_bounds_in_box_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int workspace_get_part_bounds_in_radius_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int workspace_get_parts_in_part_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);

// ---- Vector2 ----------------------------------------------------------------------------------

static hw_luau_val make_vec2(hw_luau_vm *vm, double x, double y) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "X", hw_luau_num(x));
	hw_luau_table_set_str(vm, t, "Y", hw_luau_num(y));
	hw_luau_table_set_metatable(t, rc->vec2_mt);
	return hw_luau_table_val(t);
}

static int vec2_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_vec2(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0));
	return 0;
}

static int vec2_dot_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) {
		*out = hw_luau_num(0.0);
		return 0;
	}
	*out = hw_luau_num(tbl_num(a[0].as.t, "X", 0.0) * tbl_num(a[1].as.t, "X", 0.0) +
	                   tbl_num(a[0].as.t, "Y", 0.0) * tbl_num(a[1].as.t, "Y", 0.0));
	return 0;
}

static int vec2_cross_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) {
		*out = hw_luau_num(0.0);
		return 0;
	}
	*out = hw_luau_num(tbl_num(a[0].as.t, "X", 0.0) * tbl_num(a[1].as.t, "Y", 0.0) -
	                   tbl_num(a[0].as.t, "Y", 0.0) * tbl_num(a[1].as.t, "X", 0.0));
	return 0;
}

static int vec2_lerp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 3 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) {
		*out = n > 0 ? a[0] : make_vec2(vm, 0.0, 0.0);
		return 0;
	}
	double alpha = num_arg(a, n, 2, 0.0);
	double ax = tbl_num(a[0].as.t, "X", 0.0), ay = tbl_num(a[0].as.t, "Y", 0.0);
	double bx = tbl_num(a[1].as.t, "X", 0.0), by = tbl_num(a[1].as.t, "Y", 0.0);
	*out = make_vec2(vm, ax + (bx - ax) * alpha, ay + (by - ay) * alpha);
	return 0;
}

static int vec2_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *k = hw_luau_str_data(a[1].as.s);
	if (strcmp(k, "Magnitude") == 0) {
		double x = tbl_num(a[0].as.t, "X", 0.0), y = tbl_num(a[0].as.t, "Y", 0.0);
		*out = hw_luau_num(hw_luau_sqrt(x * x + y * y));
	} else if (strcmp(k, "Unit") == 0) {
		double x = tbl_num(a[0].as.t, "X", 0.0), y = tbl_num(a[0].as.t, "Y", 0.0);
		double m = hw_luau_sqrt(x * x + y * y);
		*out = m > 0.0 ? make_vec2(vm, x / m, y / m) : make_vec2(vm, 0.0, 0.0);
	} else if (strcmp(k, "Dot") == 0) {
		*out = hw_luau_cfunc_val(vec2_dot_fn);
	} else if (strcmp(k, "Cross") == 0) {
		*out = hw_luau_cfunc_val(vec2_cross_fn);
	} else if (strcmp(k, "Lerp") == 0) {
		*out = hw_luau_cfunc_val(vec2_lerp_fn);
	}
	return 0;
}

static int vec2_add_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) return -1;
	*out = make_vec2(vm, tbl_num(a[0].as.t, "X", 0.0) + tbl_num(a[1].as.t, "X", 0.0),
	                 tbl_num(a[0].as.t, "Y", 0.0) + tbl_num(a[1].as.t, "Y", 0.0));
	return 0;
}

static int vec2_sub_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) return -1;
	*out = make_vec2(vm, tbl_num(a[0].as.t, "X", 0.0) - tbl_num(a[1].as.t, "X", 0.0),
	                 tbl_num(a[0].as.t, "Y", 0.0) - tbl_num(a[1].as.t, "Y", 0.0));
	return 0;
}

static int vec2_mul_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2) return -1;
	if (is_type(a[0], "Vector2") && a[1].type == HW_LUAU_NUM) {
		*out = make_vec2(vm, tbl_num(a[0].as.t, "X", 0.0) * a[1].as.n, tbl_num(a[0].as.t, "Y", 0.0) * a[1].as.n);
		return 0;
	}
	if (a[0].type == HW_LUAU_NUM && is_type(a[1], "Vector2")) {
		*out = make_vec2(vm, tbl_num(a[1].as.t, "X", 0.0) * a[0].as.n, tbl_num(a[1].as.t, "Y", 0.0) * a[0].as.n);
		return 0;
	}
	if (is_type(a[0], "Vector2") && is_type(a[1], "Vector2")) {
		*out = make_vec2(vm, tbl_num(a[0].as.t, "X", 0.0) * tbl_num(a[1].as.t, "X", 0.0),
		                 tbl_num(a[0].as.t, "Y", 0.0) * tbl_num(a[1].as.t, "Y", 0.0));
		return 0;
	}
	return -1;
}

static int vec2_div_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector2") || a[1].type != HW_LUAU_NUM) return -1;
	*out = make_vec2(vm, tbl_num(a[0].as.t, "X", 0.0) / a[1].as.n, tbl_num(a[0].as.t, "Y", 0.0) / a[1].as.n);
	return 0;
}

static int vec2_unm_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || !is_type(a[0], "Vector2")) return -1;
	*out = make_vec2(vm, -tbl_num(a[0].as.t, "X", 0.0), -tbl_num(a[0].as.t, "Y", 0.0));
	return 0;
}

static int vec2_eq_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector2") || !is_type(a[1], "Vector2")) {
		*out = hw_luau_bool(0);
		return 0;
	}
	*out = hw_luau_bool(tbl_num(a[0].as.t, "X", 0.0) == tbl_num(a[1].as.t, "X", 0.0) &&
	                    tbl_num(a[0].as.t, "Y", 0.0) == tbl_num(a[1].as.t, "Y", 0.0));
	return 0;
}

static int vec2_tostring_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	char buf[64];
	if (n > 0 && a[0].type == HW_LUAU_TABLE)
		snprintf(buf, sizeof(buf), "%g, %g", tbl_num(a[0].as.t, "X", 0.0), tbl_num(a[0].as.t, "Y", 0.0));
	else
		snprintf(buf, sizeof(buf), "0, 0");
	*out = str_val(vm, buf);
	return 0;
}

// ---- Vector3 ----------------------------------------------------------------------------------

static hw_luau_val make_vec3(hw_luau_vm *vm, double x, double y, double z) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "X", hw_luau_num(x));
	hw_luau_table_set_str(vm, t, "Y", hw_luau_num(y));
	hw_luau_table_set_str(vm, t, "Z", hw_luau_num(z));
	hw_luau_table_set_metatable(t, rc->vec3_mt);
	return hw_luau_table_val(t);
}

static int vec3_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_vec3(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0));
	return 0;
}

static int vec3_dot_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) {
		*out = hw_luau_num(0.0);
		return 0;
	}
	double d = tbl_num(a[0].as.t, "X", 0.0) * tbl_num(a[1].as.t, "X", 0.0) +
	           tbl_num(a[0].as.t, "Y", 0.0) * tbl_num(a[1].as.t, "Y", 0.0) +
	           tbl_num(a[0].as.t, "Z", 0.0) * tbl_num(a[1].as.t, "Z", 0.0);
	*out = hw_luau_num(d);
	return 0;
}

static int vec3_cross_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) {
		*out = make_vec3(vm, 0.0, 0.0, 0.0);
		return 0;
	}
	double ax = tbl_num(a[0].as.t, "X", 0.0), ay = tbl_num(a[0].as.t, "Y", 0.0), az = tbl_num(a[0].as.t, "Z", 0.0);
	double bx = tbl_num(a[1].as.t, "X", 0.0), by = tbl_num(a[1].as.t, "Y", 0.0), bz = tbl_num(a[1].as.t, "Z", 0.0);
	*out = make_vec3(vm, ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx);
	return 0;
}

static int vec3_lerp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 3 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) {
		*out = n > 0 ? a[0] : make_vec3(vm, 0.0, 0.0, 0.0);
		return 0;
	}
	double alpha = num_arg(a, n, 2, 0.0);
	double ax = tbl_num(a[0].as.t, "X", 0.0), ay = tbl_num(a[0].as.t, "Y", 0.0), az = tbl_num(a[0].as.t, "Z", 0.0);
	double bx = tbl_num(a[1].as.t, "X", 0.0), by = tbl_num(a[1].as.t, "Y", 0.0), bz = tbl_num(a[1].as.t, "Z", 0.0);
	*out = make_vec3(vm, ax + (bx - ax) * alpha, ay + (by - ay) * alpha, az + (bz - az) * alpha);
	return 0;
}

static int vec3_fuzzy_eq_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) {
		*out = hw_luau_bool(0);
		return 0;
	}
	double eps = num_arg(a, n, 2, 1e-5);
	double dx = tbl_num(a[0].as.t, "X", 0.0) - tbl_num(a[1].as.t, "X", 0.0);
	double dy = tbl_num(a[0].as.t, "Y", 0.0) - tbl_num(a[1].as.t, "Y", 0.0);
	double dz = tbl_num(a[0].as.t, "Z", 0.0) - tbl_num(a[1].as.t, "Z", 0.0);
	if (dx < 0.0) dx = -dx;
	if (dy < 0.0) dy = -dy;
	if (dz < 0.0) dz = -dz;
	*out = hw_luau_bool(dx <= eps && dy <= eps && dz <= eps);
	return 0;
}

static int vec3_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *k = hw_luau_str_data(a[1].as.s);
	if (strcmp(k, "Magnitude") == 0 || strcmp(k, "magnitude") == 0) {
		double x = tbl_num(a[0].as.t, "X", 0.0), y = tbl_num(a[0].as.t, "Y", 0.0), z = tbl_num(a[0].as.t, "Z", 0.0);
		*out = hw_luau_num(hw_luau_sqrt(x * x + y * y + z * z));
	} else if (strcmp(k, "Unit") == 0 || strcmp(k, "unit") == 0) {
		double x = tbl_num(a[0].as.t, "X", 0.0), y = tbl_num(a[0].as.t, "Y", 0.0), z = tbl_num(a[0].as.t, "Z", 0.0);
		double m = hw_luau_sqrt(x * x + y * y + z * z);
		*out = m > 0.0 ? make_vec3(vm, x / m, y / m, z / m) : make_vec3(vm, 0.0, 0.0, 0.0);
	} else if (strcmp(k, "x") == 0) {
		*out = hw_luau_num(tbl_num(a[0].as.t, "X", 0.0));
	} else if (strcmp(k, "y") == 0) {
		*out = hw_luau_num(tbl_num(a[0].as.t, "Y", 0.0));
	} else if (strcmp(k, "z") == 0) {
		*out = hw_luau_num(tbl_num(a[0].as.t, "Z", 0.0));
	} else if (strcmp(k, "Dot") == 0 || strcmp(k, "dot") == 0) {
		*out = hw_luau_cfunc_val(vec3_dot_fn);
	} else if (strcmp(k, "Cross") == 0 || strcmp(k, "cross") == 0) {
		*out = hw_luau_cfunc_val(vec3_cross_fn);
	} else if (strcmp(k, "Lerp") == 0 || strcmp(k, "lerp") == 0) {
		*out = hw_luau_cfunc_val(vec3_lerp_fn);
	} else if (strcmp(k, "FuzzyEq") == 0) {
		*out = hw_luau_cfunc_val(vec3_fuzzy_eq_fn);
	}
	return 0;
}

static int vec3_add_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) return -1;
	*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) + tbl_num(a[1].as.t, "X", 0.0),
	                 tbl_num(a[0].as.t, "Y", 0.0) + tbl_num(a[1].as.t, "Y", 0.0),
	                 tbl_num(a[0].as.t, "Z", 0.0) + tbl_num(a[1].as.t, "Z", 0.0));
	return 0;
}

static int vec3_sub_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) return -1;
	*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) - tbl_num(a[1].as.t, "X", 0.0),
	                 tbl_num(a[0].as.t, "Y", 0.0) - tbl_num(a[1].as.t, "Y", 0.0),
	                 tbl_num(a[0].as.t, "Z", 0.0) - tbl_num(a[1].as.t, "Z", 0.0));
	return 0;
}

static int vec3_mul_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2) return -1;
	if (is_type(a[0], "Vector3") && a[1].type == HW_LUAU_NUM) {
		double s = a[1].as.n;
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) * s, tbl_num(a[0].as.t, "Y", 0.0) * s,
		                 tbl_num(a[0].as.t, "Z", 0.0) * s);
		return 0;
	}
	if (a[0].type == HW_LUAU_NUM && is_type(a[1], "Vector3")) {
		double s = a[0].as.n;
		*out = make_vec3(vm, tbl_num(a[1].as.t, "X", 0.0) * s, tbl_num(a[1].as.t, "Y", 0.0) * s,
		                 tbl_num(a[1].as.t, "Z", 0.0) * s);
		return 0;
	}
	if (is_type(a[0], "Vector3") && is_type(a[1], "Vector3")) {
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) * tbl_num(a[1].as.t, "X", 0.0),
		                 tbl_num(a[0].as.t, "Y", 0.0) * tbl_num(a[1].as.t, "Y", 0.0),
		                 tbl_num(a[0].as.t, "Z", 0.0) * tbl_num(a[1].as.t, "Z", 0.0));
		return 0;
	}
	return -1;
}

static int vec3_div_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "Vector3")) return -1;
	if (a[1].type == HW_LUAU_NUM) {
		double s = a[1].as.n;
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) / s, tbl_num(a[0].as.t, "Y", 0.0) / s,
		                 tbl_num(a[0].as.t, "Z", 0.0) / s);
		return 0;
	}
	if (is_type(a[1], "Vector3")) {
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) / tbl_num(a[1].as.t, "X", 1.0),
		                 tbl_num(a[0].as.t, "Y", 0.0) / tbl_num(a[1].as.t, "Y", 1.0),
		                 tbl_num(a[0].as.t, "Z", 0.0) / tbl_num(a[1].as.t, "Z", 1.0));
		return 0;
	}
	return -1;
}

static int vec3_unm_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || !is_type(a[0], "Vector3")) return -1;
	*out = make_vec3(vm, -tbl_num(a[0].as.t, "X", 0.0), -tbl_num(a[0].as.t, "Y", 0.0), -tbl_num(a[0].as.t, "Z", 0.0));
	return 0;
}

static int vec3_eq_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Vector3") || !is_type(a[1], "Vector3")) {
		*out = hw_luau_bool(0);
		return 0;
	}
	int eq = tbl_num(a[0].as.t, "X", 0.0) == tbl_num(a[1].as.t, "X", 0.0) &&
	         tbl_num(a[0].as.t, "Y", 0.0) == tbl_num(a[1].as.t, "Y", 0.0) &&
	         tbl_num(a[0].as.t, "Z", 0.0) == tbl_num(a[1].as.t, "Z", 0.0);
	*out = hw_luau_bool(eq);
	return 0;
}

static int vec3_tostring_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	char buf[96];
	if (n > 0 && a[0].type == HW_LUAU_TABLE)
		snprintf(buf, sizeof(buf), "%g, %g, %g", tbl_num(a[0].as.t, "X", 0.0), tbl_num(a[0].as.t, "Y", 0.0),
		         tbl_num(a[0].as.t, "Z", 0.0));
	else
		snprintf(buf, sizeof(buf), "0, 0, 0");
	*out = str_val(vm, buf);
	return 0;
}

// ---- CFrame -----------------------------------------------------------------------------------

static hw_luau_val make_cframe(hw_luau_vm *vm, double x, double y, double z, double rx, double ry, double rz) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "X", hw_luau_num(x));
	hw_luau_table_set_str(vm, t, "Y", hw_luau_num(y));
	hw_luau_table_set_str(vm, t, "Z", hw_luau_num(z));
	hw_luau_table_set_str(vm, t, "_rx", hw_luau_num(rx));
	hw_luau_table_set_str(vm, t, "_ry", hw_luau_num(ry));
	hw_luau_table_set_str(vm, t, "_rz", hw_luau_num(rz));
	hw_luau_table_set_metatable(t, rc->cframe_mt);
	return hw_luau_table_val(t);
}

static int cframe_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && is_type(a[0], "Vector3")) {
		*out = make_cframe(vm, tbl_num(a[0].as.t, "X", 0.0), tbl_num(a[0].as.t, "Y", 0.0), tbl_num(a[0].as.t, "Z", 0.0),
		                   0.0, 0.0, 0.0);
		return 0;
	}
	*out = make_cframe(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0), 0.0, 0.0, 0.0);
	return 0;
}

static int cframe_angles_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_cframe(vm, 0.0, 0.0, 0.0, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0));
	return 0;
}

static int cframe_lookat_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	double x = 0.0, y = 0.0, z = 0.0;
	if (n >= 1 && is_type(a[0], "Vector3")) {
		x = tbl_num(a[0].as.t, "X", 0.0);
		y = tbl_num(a[0].as.t, "Y", 0.0);
		z = tbl_num(a[0].as.t, "Z", 0.0);
	}
	double ry = 0.0;
	if (n >= 2 && is_type(a[1], "Vector3")) {
		double dx = tbl_num(a[1].as.t, "X", 0.0) - x;
		double dz = tbl_num(a[1].as.t, "Z", 0.0) - z;
		ry = hw_luau_atan2(-dx, -dz);
	}
	*out = make_cframe(vm, x, y, z, 0.0, ry, 0.0);
	return 0;
}

static int cframe_lerp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 3 || !is_type(a[0], "CFrame") || !is_type(a[1], "CFrame")) {
		*out = n > 0 ? a[0] : make_cframe(vm, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
		return 0;
	}
	double alpha = num_arg(a, n, 2, 0.0);
	double x = tbl_num(a[0].as.t, "X", 0.0) + (tbl_num(a[1].as.t, "X", 0.0) - tbl_num(a[0].as.t, "X", 0.0)) * alpha;
	double y = tbl_num(a[0].as.t, "Y", 0.0) + (tbl_num(a[1].as.t, "Y", 0.0) - tbl_num(a[0].as.t, "Y", 0.0)) * alpha;
	double z = tbl_num(a[0].as.t, "Z", 0.0) + (tbl_num(a[1].as.t, "Z", 0.0) - tbl_num(a[0].as.t, "Z", 0.0)) * alpha;
	double rx = tbl_num(a[0].as.t, "_rx", 0.0) +
	            (tbl_num(a[1].as.t, "_rx", 0.0) - tbl_num(a[0].as.t, "_rx", 0.0)) * alpha;
	double ry = tbl_num(a[0].as.t, "_ry", 0.0) +
	            (tbl_num(a[1].as.t, "_ry", 0.0) - tbl_num(a[0].as.t, "_ry", 0.0)) * alpha;
	double rz = tbl_num(a[0].as.t, "_rz", 0.0) +
	            (tbl_num(a[1].as.t, "_rz", 0.0) - tbl_num(a[0].as.t, "_rz", 0.0)) * alpha;
	*out = make_cframe(vm, x, y, z, rx, ry, rz);
	return 0;
}

static int cframe_inverse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || !is_type(a[0], "CFrame")) {
		*out = make_cframe(vm, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
		return 0;
	}
	*out = make_cframe(vm, -tbl_num(a[0].as.t, "X", 0.0), -tbl_num(a[0].as.t, "Y", 0.0), -tbl_num(a[0].as.t, "Z", 0.0),
	                   -tbl_num(a[0].as.t, "_rx", 0.0), -tbl_num(a[0].as.t, "_ry", 0.0),
	                   -tbl_num(a[0].as.t, "_rz", 0.0));
	return 0;
}

static int cframe_mul_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "CFrame")) return -1;
	if (is_type(a[1], "CFrame")) {
		*out = make_cframe(vm, tbl_num(a[0].as.t, "X", 0.0) + tbl_num(a[1].as.t, "X", 0.0),
		                   tbl_num(a[0].as.t, "Y", 0.0) + tbl_num(a[1].as.t, "Y", 0.0),
		                   tbl_num(a[0].as.t, "Z", 0.0) + tbl_num(a[1].as.t, "Z", 0.0),
		                   tbl_num(a[0].as.t, "_rx", 0.0) + tbl_num(a[1].as.t, "_rx", 0.0),
		                   tbl_num(a[0].as.t, "_ry", 0.0) + tbl_num(a[1].as.t, "_ry", 0.0),
		                   tbl_num(a[0].as.t, "_rz", 0.0) + tbl_num(a[1].as.t, "_rz", 0.0));
		return 0;
	}
	if (is_type(a[1], "Vector3")) {
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0) + tbl_num(a[1].as.t, "X", 0.0),
		                 tbl_num(a[0].as.t, "Y", 0.0) + tbl_num(a[1].as.t, "Y", 0.0),
		                 tbl_num(a[0].as.t, "Z", 0.0) + tbl_num(a[1].as.t, "Z", 0.0));
		return 0;
	}
	return -1;
}

static int cframe_add_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "CFrame") || !is_type(a[1], "Vector3")) return -1;
	*out = make_cframe(vm, tbl_num(a[0].as.t, "X", 0.0) + tbl_num(a[1].as.t, "X", 0.0),
	                   tbl_num(a[0].as.t, "Y", 0.0) + tbl_num(a[1].as.t, "Y", 0.0),
	                   tbl_num(a[0].as.t, "Z", 0.0) + tbl_num(a[1].as.t, "Z", 0.0), tbl_num(a[0].as.t, "_rx", 0.0),
	                   tbl_num(a[0].as.t, "_ry", 0.0), tbl_num(a[0].as.t, "_rz", 0.0));
	return 0;
}

static int cframe_sub_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || !is_type(a[0], "CFrame") || !is_type(a[1], "Vector3")) return -1;
	*out = make_cframe(vm, tbl_num(a[0].as.t, "X", 0.0) - tbl_num(a[1].as.t, "X", 0.0),
	                   tbl_num(a[0].as.t, "Y", 0.0) - tbl_num(a[1].as.t, "Y", 0.0),
	                   tbl_num(a[0].as.t, "Z", 0.0) - tbl_num(a[1].as.t, "Z", 0.0), tbl_num(a[0].as.t, "_rx", 0.0),
	                   tbl_num(a[0].as.t, "_ry", 0.0), tbl_num(a[0].as.t, "_rz", 0.0));
	return 0;
}

static int cframe_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *k = hw_luau_str_data(a[1].as.s);
	if (strcmp(k, "Position") == 0 || strcmp(k, "p") == 0) {
		*out = make_vec3(vm, tbl_num(a[0].as.t, "X", 0.0), tbl_num(a[0].as.t, "Y", 0.0), tbl_num(a[0].as.t, "Z", 0.0));
	} else if (strcmp(k, "LookVector") == 0 || strcmp(k, "lookVector") == 0) {
		double ry = tbl_num(a[0].as.t, "_ry", 0.0);
		*out = make_vec3(vm, -hw_luau_sin(ry), 0.0, -hw_luau_cos(ry));
	} else if (strcmp(k, "RightVector") == 0 || strcmp(k, "rightVector") == 0) {
		double ry = tbl_num(a[0].as.t, "_ry", 0.0);
		*out = make_vec3(vm, hw_luau_cos(ry), 0.0, -hw_luau_sin(ry));
	} else if (strcmp(k, "UpVector") == 0 || strcmp(k, "upVector") == 0) {
		*out = make_vec3(vm, 0.0, 1.0, 0.0);
	} else if (strcmp(k, "Lerp") == 0 || strcmp(k, "lerp") == 0) {
		*out = hw_luau_cfunc_val(cframe_lerp_fn);
	} else if (strcmp(k, "Inverse") == 0 || strcmp(k, "inverse") == 0) {
		*out = hw_luau_cfunc_val(cframe_inverse_fn);
	} else if (strcmp(k, "ToWorldSpace") == 0 || strcmp(k, "toWorldSpace") == 0) {
		*out = hw_luau_cfunc_val(cframe_mul_fn);
	} else if (strcmp(k, "PointToWorldSpace") == 0 || strcmp(k, "pointToWorldSpace") == 0) {
		*out = hw_luau_cfunc_val(cframe_mul_fn);
	}
	return 0;
}

// ---- Color3 & BrickColor ----------------------------------------------------------------------

static hw_luau_val make_color3(hw_luau_vm *vm, double r, double g, double b) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "R", hw_luau_num(r));
	hw_luau_table_set_str(vm, t, "G", hw_luau_num(g));
	hw_luau_table_set_str(vm, t, "B", hw_luau_num(b));
	hw_luau_table_set_metatable(t, rc->color3_mt);
	return hw_luau_table_val(t);
}

static int color3_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_color3(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0));
	return 0;
}

static int color3_from_rgb_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_color3(vm, num_arg(a, n, 0, 0.0) / 255.0, num_arg(a, n, 1, 0.0) / 255.0, num_arg(a, n, 2, 0.0) / 255.0);
	return 0;
}

static int color3_from_hsv_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	double h = num_arg(a, n, 0, 0.0), s = num_arg(a, n, 1, 0.0), v = num_arg(a, n, 2, 0.0);
	double h6 = hw_luau_fmod(h, 1.0) * 6.0;
	if (h6 < 0.0) h6 += 6.0;
	int sector = (int)hw_luau_floor(h6);
	double f = h6 - (double)sector;
	double p = v * (1.0 - s), q = v * (1.0 - f * s), t = v * (1.0 - (1.0 - f) * s);
	double r = v, g = t, b = p;
	switch (sector % 6) {
	case 0:
		r = v;
		g = t;
		b = p;
		break;
	case 1:
		r = q;
		g = v;
		b = p;
		break;
	case 2:
		r = p;
		g = v;
		b = t;
		break;
	case 3:
		r = p;
		g = q;
		b = v;
		break;
	case 4:
		r = t;
		g = p;
		b = v;
		break;
	case 5:
		r = v;
		g = p;
		b = q;
		break;
	}
	*out = make_color3(vm, r, g, b);
	return 0;
}

static int color3_from_hex_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *hex = str_arg(a, n, 0, "000000");
	if (hex[0] == '#') hex++;
	unsigned long v = strtoul(hex, NULL, 16);
	*out = make_color3(vm, (double)((v >> 16) & 0xFF) / 255.0, (double)((v >> 8) & 0xFF) / 255.0,
	                   (double)(v & 0xFF) / 255.0);
	return 0;
}

static int color3_lerp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 3 || !is_type(a[0], "Color3") || !is_type(a[1], "Color3")) {
		*out = n > 0 ? a[0] : make_color3(vm, 0.0, 0.0, 0.0);
		return 0;
	}
	double alpha = num_arg(a, n, 2, 0.0);
	double r = tbl_num(a[0].as.t, "R", 0.0) + (tbl_num(a[1].as.t, "R", 0.0) - tbl_num(a[0].as.t, "R", 0.0)) * alpha;
	double g = tbl_num(a[0].as.t, "G", 0.0) + (tbl_num(a[1].as.t, "G", 0.0) - tbl_num(a[0].as.t, "G", 0.0)) * alpha;
	double b = tbl_num(a[0].as.t, "B", 0.0) + (tbl_num(a[1].as.t, "B", 0.0) - tbl_num(a[0].as.t, "B", 0.0)) * alpha;
	*out = make_color3(vm, r, g, b);
	return 0;
}

static int color3_eq_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "Color3") || !is_type(a[1], "Color3")) {
		*out = hw_luau_bool(0);
		return 0;
	}
	*out = hw_luau_bool(tbl_num(a[0].as.t, "R", 0.0) == tbl_num(a[1].as.t, "R", 0.0) &&
	                    tbl_num(a[0].as.t, "G", 0.0) == tbl_num(a[1].as.t, "G", 0.0) &&
	                    tbl_num(a[0].as.t, "B", 0.0) == tbl_num(a[1].as.t, "B", 0.0));
	return 0;
}

typedef struct brickcolor_def {
	int number;
	const char *name;
	double r, g, b;
} brickcolor_def;

static const brickcolor_def k_brickcolors[] = {
    {1, "White", 0.949, 0.953, 0.953},
    {21, "Bright red", 0.769, 0.157, 0.110},
    {23, "Bright blue", 0.051, 0.412, 0.675},
    {24, "Bright yellow", 0.961, 0.804, 0.188},
    {26, "Black", 0.106, 0.165, 0.208},
    {28, "Dark green", 0.157, 0.498, 0.278},
    {37, "Bright green", 0.294, 0.592, 0.294},
    {104, "Bright violet", 0.420, 0.196, 0.486},
    {106, "Bright orange", 0.855, 0.522, 0.255},
    {194, "Medium stone grey", 0.639, 0.635, 0.647},
    {199, "Dark stone grey", 0.388, 0.373, 0.384},
    {1003, "Really black", 0.067, 0.067, 0.067},
    {1004, "Really red", 1.0, 0.0, 0.0},
    {1010, "Really blue", 0.0, 0.0, 1.0},
    {1020, "Lime green", 0.0, 1.0, 0.0},
};

static hw_luau_val make_brickcolor(hw_luau_vm *vm, int num, const char *name, double r, double g, double b) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "Number", hw_luau_num((double)num));
	hw_luau_table_set_str(vm, t, "Name", str_val(vm, name));
	hw_luau_table_set_str(vm, t, "Color", make_color3(vm, r, g, b));
	hw_luau_table_set_str(vm, t, "r", hw_luau_num(r));
	hw_luau_table_set_str(vm, t, "g", hw_luau_num(g));
	hw_luau_table_set_str(vm, t, "b", hw_luau_num(b));
	hw_luau_table_set_metatable(t, rc->brickcolor_mt);
	return hw_luau_table_val(t);
}

static int brickcolor_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_STR) {
		const char *nm = hw_luau_str_data(a[0].as.s);
		for (size_t i = 0; i < sizeof(k_brickcolors) / sizeof(k_brickcolors[0]); i++) {
			if (strcmp(k_brickcolors[i].name, nm) == 0) {
				*out = make_brickcolor(vm, k_brickcolors[i].number, k_brickcolors[i].name, k_brickcolors[i].r,
				                       k_brickcolors[i].g, k_brickcolors[i].b);
				return 0;
			}
		}
		*out = make_brickcolor(vm, 194, nm, 0.639, 0.635, 0.647);
		return 0;
	}
	if (n >= 1 && a[0].type == HW_LUAU_NUM) {
		int num = (int)a[0].as.n;
		for (size_t i = 0; i < sizeof(k_brickcolors) / sizeof(k_brickcolors[0]); i++) {
			if (k_brickcolors[i].number == num) {
				*out = make_brickcolor(vm, k_brickcolors[i].number, k_brickcolors[i].name, k_brickcolors[i].r,
				                       k_brickcolors[i].g, k_brickcolors[i].b);
				return 0;
			}
		}
		*out = make_brickcolor(vm, num, "Medium stone grey", 0.639, 0.635, 0.647);
		return 0;
	}
	if (n >= 1 && is_type(a[0], "Color3")) {
		*out = make_brickcolor(vm, 194, "Custom", tbl_num(a[0].as.t, "R", 0.5), tbl_num(a[0].as.t, "G", 0.5),
		                       tbl_num(a[0].as.t, "B", 0.5));
		return 0;
	}
	*out = make_brickcolor(vm, 194, "Medium stone grey", 0.639, 0.635, 0.647);
	return 0;
}

static int brickcolor_random_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	roblox_ctx *rc = get_ctx(vm);
	size_t idx = (size_t)(rc->guid_seq++ % (sizeof(k_brickcolors) / sizeof(k_brickcolors[0])));
	*out = make_brickcolor(vm, k_brickcolors[idx].number, k_brickcolors[idx].name, k_brickcolors[idx].r,
	                       k_brickcolors[idx].g, k_brickcolors[idx].b);
	return 0;
}

static int brickcolor_eq_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || !is_type(a[0], "BrickColor") || !is_type(a[1], "BrickColor")) {
		*out = hw_luau_bool(0);
		return 0;
	}
	*out = hw_luau_bool(tbl_num(a[0].as.t, "Number", -1.0) == tbl_num(a[1].as.t, "Number", -2.0));
	return 0;
}

static int brickcolor_tostring_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE) {
		hw_luau_val nm = hw_luau_table_get_str(a[0].as.t, "Name");
		if (nm.type == HW_LUAU_STR) {
			*out = nm;
			return 0;
		}
	}
	*out = str_val(vm, "Medium stone grey");
	return 0;
}

// ---- UDim & UDim2 -----------------------------------------------------------------------------

static hw_luau_val make_udim(hw_luau_vm *vm, double scale, double offset) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "Scale", hw_luau_num(scale));
	hw_luau_table_set_str(vm, t, "Offset", hw_luau_num(offset));
	hw_luau_table_set_metatable(t, rc->udim_mt);
	return hw_luau_table_val(t);
}

static int udim_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_udim(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0));
	return 0;
}

static hw_luau_val make_udim2(hw_luau_vm *vm, double xs, double xo, double ys, double yo) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_val ux = make_udim(vm, xs, xo);
	hw_luau_val uy = make_udim(vm, ys, yo);
	hw_luau_table_set_str(vm, t, "X", ux);
	hw_luau_table_set_str(vm, t, "Y", uy);
	hw_luau_table_set_str(vm, t, "Width", ux);
	hw_luau_table_set_str(vm, t, "Height", uy);
	hw_luau_table_set_metatable(t, rc->udim2_mt);
	return hw_luau_table_val(t);
}

static int udim2_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n == 2 && is_type(a[0], "UDim") && is_type(a[1], "UDim")) {
		*out = make_udim2(vm, tbl_num(a[0].as.t, "Scale", 0.0), tbl_num(a[0].as.t, "Offset", 0.0),
		                  tbl_num(a[1].as.t, "Scale", 0.0), tbl_num(a[1].as.t, "Offset", 0.0));
		return 0;
	}
	*out = make_udim2(vm, num_arg(a, n, 0, 0.0), num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0), num_arg(a, n, 3, 0.0));
	return 0;
}

static int udim2_from_scale_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_udim2(vm, num_arg(a, n, 0, 0.0), 0.0, num_arg(a, n, 1, 0.0), 0.0);
	return 0;
}

static int udim2_from_offset_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_udim2(vm, 0.0, num_arg(a, n, 0, 0.0), 0.0, num_arg(a, n, 1, 0.0));
	return 0;
}

// ---- Rect, Ray, Region3, NumberRange, NumberSequence, ColorSequence, Params -------------------

static int rect_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	double minx = 0, miny = 0, maxx = 0, maxy = 0;
	if (n == 2 && is_type(a[0], "Vector2") && is_type(a[1], "Vector2")) {
		minx = tbl_num(a[0].as.t, "X", 0.0);
		miny = tbl_num(a[0].as.t, "Y", 0.0);
		maxx = tbl_num(a[1].as.t, "X", 0.0);
		maxy = tbl_num(a[1].as.t, "Y", 0.0);
	} else {
		minx = num_arg(a, n, 0, 0.0);
		miny = num_arg(a, n, 1, 0.0);
		maxx = num_arg(a, n, 2, 0.0);
		maxy = num_arg(a, n, 3, 0.0);
	}
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "Min", make_vec2(vm, minx, miny));
	hw_luau_table_set_str(vm, t, "Max", make_vec2(vm, maxx, maxy));
	hw_luau_table_set_str(vm, t, "Width", hw_luau_num(maxx - minx));
	hw_luau_table_set_str(vm, t, "Height", hw_luau_num(maxy - miny));
	hw_luau_table_set_metatable(t, rc->rect_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int ray_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_val orig = (n >= 1 && is_type(a[0], "Vector3")) ? a[0] : make_vec3(vm, 0.0, 0.0, 0.0);
	hw_luau_val dir = (n >= 2 && is_type(a[1], "Vector3")) ? a[1] : make_vec3(vm, 0.0, 0.0, -1.0);
	hw_luau_table_set_str(vm, t, "Origin", orig);
	hw_luau_table_set_str(vm, t, "Direction", dir);
	hw_luau_table_set_metatable(t, rc->ray_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int region3_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
	if (n >= 2 && is_type(a[0], "Vector3") && is_type(a[1], "Vector3")) {
		x0 = tbl_num(a[0].as.t, "X", 0.0);
		y0 = tbl_num(a[0].as.t, "Y", 0.0);
		z0 = tbl_num(a[0].as.t, "Z", 0.0);
		x1 = tbl_num(a[1].as.t, "X", 0.0);
		y1 = tbl_num(a[1].as.t, "Y", 0.0);
		z1 = tbl_num(a[1].as.t, "Z", 0.0);
	}
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "CFrame", make_cframe(vm, (x0 + x1) * 0.5, (y0 + y1) * 0.5, (z0 + z1) * 0.5, 0, 0, 0));
	hw_luau_table_set_str(vm, t, "Size", make_vec3(vm, x1 - x0, y1 - y0, z1 - z0));
	hw_luau_table_set_metatable(t, rc->region3_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int numrange_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	double lo = num_arg(a, n, 0, 0.0);
	double hi = n >= 2 ? num_arg(a, n, 1, lo) : lo;
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "Min", hw_luau_num(lo));
	hw_luau_table_set_str(vm, t, "Max", hw_luau_num(hi));
	hw_luau_table_set_metatable(t, rc->numrange_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int numseq_kp_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "Time", hw_luau_num(num_arg(a, n, 0, 0.0)));
	hw_luau_table_set_str(vm, t, "Value", hw_luau_num(num_arg(a, n, 1, 0.0)));
	hw_luau_table_set_str(vm, t, "Envelope", hw_luau_num(num_arg(a, n, 2, 0.0)));
	*out = hw_luau_table_val(t);
	return 0;
}

static int numseq_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table *kps = (n >= 1 && a[0].type == HW_LUAU_TABLE) ? a[0].as.t : hw_luau_table_new(vm);
	if (n >= 1 && a[0].type == HW_LUAU_NUM) {
		double v0 = a[0].as.n;
		double v1 = n >= 2 ? num_arg(a, n, 1, v0) : v0;
		hw_luau_val kp0 = hw_luau_nil(), kp1 = hw_luau_nil();
		hw_luau_val args0[3] = {hw_luau_num(0.0), hw_luau_num(v0), hw_luau_num(0.0)};
		hw_luau_val args1[3] = {hw_luau_num(1.0), hw_luau_num(v1), hw_luau_num(0.0)};
		numseq_kp_new_fn(vm, args0, 3, &kp0);
		numseq_kp_new_fn(vm, args1, 3, &kp1);
		hw_luau_table_set_idx(vm, kps, 1, kp0);
		hw_luau_table_set_idx(vm, kps, 2, kp1);
	}
	hw_luau_table_set_str(vm, t, "Keypoints", hw_luau_table_val(kps));
	hw_luau_table_set_metatable(t, rc->numseq_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int colseq_kp_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "Time", hw_luau_num(num_arg(a, n, 0, 0.0)));
	hw_luau_table_set_str(vm, t, "Value", n >= 2 ? a[1] : make_color3(vm, 1.0, 1.0, 1.0));
	*out = hw_luau_table_val(t);
	return 0;
}

static int colseq_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table *kps = hw_luau_table_new(vm);
	if (n >= 1 && is_type(a[0], "Color3")) {
		hw_luau_val c0 = a[0];
		hw_luau_val c1 = (n >= 2 && is_type(a[1], "Color3")) ? a[1] : c0;
		hw_luau_val kp0 = hw_luau_nil(), kp1 = hw_luau_nil();
		hw_luau_val args0[2] = {hw_luau_num(0.0), c0};
		hw_luau_val args1[2] = {hw_luau_num(1.0), c1};
		colseq_kp_new_fn(vm, args0, 2, &kp0);
		colseq_kp_new_fn(vm, args1, 2, &kp1);
		hw_luau_table_set_idx(vm, kps, 1, kp0);
		hw_luau_table_set_idx(vm, kps, 2, kp1);
	} else if (n >= 1 && a[0].type == HW_LUAU_TABLE) {
		kps = a[0].as.t;
	}
	hw_luau_table_set_str(vm, t, "Keypoints", hw_luau_table_val(kps));
	hw_luau_table_set_metatable(t, rc->colseq_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int rayparams_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "FilterDescendantsInstances", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, t, "IgnoreWater", hw_luau_bool(0));
	hw_luau_table_set_str(vm, t, "CollisionGroup", str_val(vm, "Default"));
	hw_luau_table_set_str(vm, t, "RespectCanCollide", hw_luau_bool(0));
	hw_luau_table_set_metatable(t, rc->rayparams_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int overlapparams_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, t, "FilterDescendantsInstances", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, t, "MaxParts", hw_luau_num(0.0));
	hw_luau_table_set_str(vm, t, "CollisionGroup", str_val(vm, "Default"));
	hw_luau_table_set_str(vm, t, "RespectCanCollide", hw_luau_bool(0));
	hw_luau_table_set_metatable(t, rc->overlapparams_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

// ---- Enum.* -----------------------------------------------------------------------------------

typedef struct enum_def {
	const char *type_name;
	const char *const *items;
} enum_def;

static const char *const k_enum_material[] = {
    "Plastic", "Wood",       "Slate",       "Concrete", "CorrodedMetal", "DiamondPlate", "Foil",   "Grass",
    "Ice",     "Marble",     "Granite",     "Brick",    "Pebble",        "Sand",         "Fabric", "SmoothPlastic",
    "Metal",   "WoodPlanks", "Cobblestone", "Neon",     "Glass",         "ForceField",   NULL};
static const char *const k_enum_parttype[] = {"Ball", "Block", "Cylinder", "Wedge", "CornerWedge", NULL};
static const char *const k_enum_surfacetype[] = {"Smooth",    "Glue",  "Weld",  "Studs",         "Inlet",
                                                 "Universal", "Hinge", "Motor", "SteppingMotor", "SmoothNoOutlines",
                                                 NULL};
static const char *const k_enum_easingstyle[] = {"Linear", "Sine",    "Back",        "Quad",     "Quart", "Quint",
                                                 "Bounce", "Elastic", "Exponential", "Circular", "Cubic", NULL};
static const char *const k_enum_easingdir[] = {"In", "Out", "InOut", NULL};
static const char *const k_enum_humstate[] = {
    "FallingDown", "Ragdoll",          "GettingUp", "Jumping", "Swimming",         "Freefall", "Flying",  "Landed",
    "Running",     "RunningNoPhysics", "Climbing",  "Seated",  "PlatformStanding", "Dead",     "Physics", "None",
    NULL};
static const char *const k_enum_rigtype[] = {"R6", "R15", NULL};
static const char *const k_enum_keycode[] = {
    "Unknown", "Space",     "W",          "A",           "S",   "D",  "E",    "F",    "Q",     "R", "Return",
    "Escape",  "LeftShift", "RightShift", "LeftControl", "Tab", "Up", "Down", "Left", "Right", NULL};
static const char *const k_enum_inputtype[] = {
    "MouseButton1", "MouseButton2", "MouseButton3", "MouseWheel", "MouseMovement", "Touch", "Keyboard",
    "Focus",        "Gamepad1",     "None",         NULL};
static const char *const k_enum_rayfilter[] = {"Exclude", "Include", "Blacklist", "Whitelist", NULL};
static const char *const k_enum_normalid[] = {"Right", "Top", "Back", "Left", "Bottom", "Front", NULL};
static const char *const k_enum_axis[] = {"X", "Y", "Z", NULL};
static const char *const k_enum_font[] = {"Legacy",         "Arial",       "ArialBold",  "SourceSans",
                                          "SourceSansBold", "Gotham",      "GothamBold", "Code",
                                          "Cartoon",        "BuilderSans", NULL};
static const char *const k_enum_bintype[] = {"Script", "GameTool", "Grab", "Clone", "Hammer", NULL};
static const char *const k_enum_chatcolor[] = {"Blue", "Green", "Red", "White", NULL};
static const char *const k_enum_pathstatus[] = {"Success", "NoPath", "ClosestNoPath", "ClosestOutOfRange", NULL};
static const char *const k_enum_pathaction[] = {"Walk", "Jump", "Custom", NULL};
static const char *const k_enum_playback[] = {"Begin", "Delayed", "Playing", "Paused", "Completed", "Cancelled", NULL};

static const enum_def k_enums[] = {
    {"Material", k_enum_material},
    {"PartType", k_enum_parttype},
    {"SurfaceType", k_enum_surfacetype},
    {"EasingStyle", k_enum_easingstyle},
    {"EasingDirection", k_enum_easingdir},
    {"HumanoidStateType", k_enum_humstate},
    {"HumanoidRigType", k_enum_rigtype},
    {"KeyCode", k_enum_keycode},
    {"UserInputType", k_enum_inputtype},
    {"RaycastFilterType", k_enum_rayfilter},
    {"NormalId", k_enum_normalid},
    {"Axis", k_enum_axis},
    {"Font", k_enum_font},
    {"BinType", k_enum_bintype},
    {"ChatColor", k_enum_chatcolor},
    {"PathStatus", k_enum_pathstatus},
    {"PathWaypointAction", k_enum_pathaction},
    {"PlaybackState", k_enum_playback},
};

static hw_luau_val make_enum_item(hw_luau_vm *vm, hw_luau_table *etype, const char *name, int value) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *item = hw_luau_table_new(vm);
	if (!item) return hw_luau_nil();
	hw_luau_table_set_str(vm, item, "Name", str_val(vm, name));
	hw_luau_table_set_str(vm, item, "Value", hw_luau_num((double)value));
	hw_luau_table_set_str(vm, item, "EnumType", hw_luau_table_val(etype));
	hw_luau_table_set_metatable(item, rc->enum_item_mt);
	return hw_luau_table_val(item);
}

static int enum_item_tostring_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE) {
		hw_luau_val et = hw_luau_table_get_str(a[0].as.t, "EnumType");
		hw_luau_val nm = hw_luau_table_get_str(a[0].as.t, "Name");
		const char *tn = (et.type == HW_LUAU_TABLE && hw_luau_table_get_str(et.as.t, "_name").type == HW_LUAU_STR)
		                     ? hw_luau_str_data(hw_luau_table_get_str(et.as.t, "_name").as.s)
		                     : "Enum";
		const char *in = nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "";
		char buf[128];
		snprintf(buf, sizeof(buf), "Enum.%s.%s", tn, in);
		*out = str_val(vm, buf);
		return 0;
	}
	*out = str_val(vm, "EnumItem");
	return 0;
}

static int enum_type_get_items_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *list = hw_luau_table_new(vm);
	if (n >= 1 && a[0].type == HW_LUAU_TABLE) {
		hw_luau_val items = hw_luau_table_get_str(a[0].as.t, "_items");
		if (items.type == HW_LUAU_TABLE) {
			size_t len = hw_luau_table_len(items.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_table_set_idx(vm, list, (int64_t)i, hw_luau_table_get_idx(items.as.t, (int64_t)i));
			}
		}
	}
	*out = hw_luau_table_val(list);
	return 0;
}

static int enum_type_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *k = hw_luau_str_data(a[1].as.s);
	if (strcmp(k, "GetEnumItems") == 0) {
		*out = hw_luau_cfunc_val(enum_type_get_items_fn);
		return 0;
	}
	// Dynamic fallback for any Roblox EnumItem not in the pre-populated list.
	hw_luau_val items = hw_luau_table_get_str(a[0].as.t, "_items");
	int next_val = (items.type == HW_LUAU_TABLE) ? (int)hw_luau_table_len(items.as.t) : 0;
	hw_luau_val item = make_enum_item(vm, a[0].as.t, k, next_val);
	hw_luau_table_set_str(vm, a[0].as.t, k, item);
	if (items.type == HW_LUAU_TABLE) hw_luau_table_set_idx(vm, items.as.t, (int64_t)(next_val + 1), item);
	*out = item;
	return 0;
}

static int enum_root_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 2 || a[1].type != HW_LUAU_STR) return 0;
	const char *tname = hw_luau_str_data(a[1].as.s);
	hw_luau_val cached = hw_luau_table_get_str(rc->enum_cache, tname);
	if (cached.type == HW_LUAU_TABLE) {
		*out = cached;
		return 0;
	}
	hw_luau_table *et = hw_luau_table_new(vm);
	hw_luau_table *items = hw_luau_table_new(vm);
	if (!et || !items) return -1;
	hw_luau_table_set_str(vm, et, "_name", str_val(vm, tname));
	hw_luau_table_set_str(vm, et, "_items", hw_luau_table_val(items));
	for (size_t i = 0; i < sizeof(k_enums) / sizeof(k_enums[0]); i++) {
		if (strcmp(k_enums[i].type_name, tname) == 0) {
			for (int j = 0; k_enums[i].items[j]; j++) {
				hw_luau_val it = make_enum_item(vm, et, k_enums[i].items[j], j);
				hw_luau_table_set_str(vm, et, k_enums[i].items[j], it);
				hw_luau_table_set_idx(vm, items, (int64_t)(j + 1), it);
			}
			break;
		}
	}
	hw_luau_table_set_metatable(et, rc->enum_type_mt);
	hw_luau_table_set_str(vm, rc->enum_cache, tname, hw_luau_table_val(et));
	*out = hw_luau_table_val(et);
	return 0;
}

// ---- RBXScriptSignal & RBXScriptConnection ----------------------------------------------------

static hw_luau_val make_signal(hw_luau_vm *vm) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *sig = hw_luau_table_new(vm);
	hw_luau_table *list = hw_luau_table_new(vm);
	if (!sig || !list) return hw_luau_nil();
	hw_luau_table_set_str(vm, sig, "_listeners", hw_luau_table_val(list));
	hw_luau_table_set_metatable(sig, rc->signal_mt);
	return hw_luau_table_val(sig);
}

static int conn_disconnect_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_table_set_str(vm, a[0].as.t, "Connected", hw_luau_bool(0));
	}
	return 0;
}

static int signal_connect_common(hw_luau_vm *vm, const hw_luau_val *a, int n, int once, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_val lv = hw_luau_table_get_str(a[0].as.t, "_listeners");
	if (lv.type != HW_LUAU_TABLE || !lv.as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_table *conn = hw_luau_table_new(vm);
	if (!conn) return -1;
	hw_luau_table_set_str(vm, conn, "_fn", a[1]);
	hw_luau_table_set_str(vm, conn, "_once", hw_luau_bool(once));
	hw_luau_table_set_str(vm, conn, "Connected", hw_luau_bool(1));
	hw_luau_table_set_metatable(conn, rc->conn_mt);
	size_t len = hw_luau_table_len(lv.as.t);
	hw_luau_table_set_idx(vm, lv.as.t, (int64_t)(len + 1), hw_luau_table_val(conn));
	*out = hw_luau_table_val(conn);
	return 0;
}

static int signal_connect_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return signal_connect_common(vm, a, n, 0, out);
}

static int signal_once_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return signal_connect_common(vm, a, n, 1, out);
}

static int signal_wait_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && hw_luau_vm_yield_signal(vm, a[0])) {
		*out = hw_luau_nil();
		return 0;
	}
	*out = hw_luau_num(hw_luau_vm_dt(vm));
	return 0;
}

static hw_luau_err signal_fire(hw_luau_vm *vm, hw_luau_val sig, const hw_luau_val *args, int nargs) {
	if (sig.type != HW_LUAU_TABLE || !sig.as.t) return HW_LUAU_OK;
	hw_luau_err rc = hw_luau_vm_resume_signal_waiters(vm, sig, args, nargs);
	if (rc != HW_LUAU_OK && rc != HW_LUAU_YIELD) return rc;
	hw_luau_val lv = hw_luau_table_get_str(sig.as.t, "_listeners");
	if (lv.type != HW_LUAU_TABLE || !lv.as.t) return HW_LUAU_OK;
	size_t len = hw_luau_table_len(lv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(lv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val connected = hw_luau_table_get_str(cv.as.t, "Connected");
		if (!hw_luau_val_truthy(connected)) continue;
		hw_luau_val once = hw_luau_table_get_str(cv.as.t, "_once");
		if (hw_luau_val_truthy(once)) hw_luau_table_set_str(vm, cv.as.t, "Connected", hw_luau_bool(0));
		hw_luau_val fn = hw_luau_table_get_str(cv.as.t, "_fn");
		rc = hw_luau_vm_spawn_thread(vm, fn, args, nargs, NULL);
		if (rc != HW_LUAU_OK && rc != HW_LUAU_YIELD) return rc;
	}
	return HW_LUAU_OK;
}

static int signal_fire_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE) return 0;
	return signal_fire(vm, a[0], n > 1 ? a + 1 : NULL, n > 1 ? n - 1 : 0) == HW_LUAU_OK ? 0 : -1;
}

// ---- Instance Class Hierarchy & Lifecycle -----------------------------------------------------

static int class_is_a(const char *have, const char *want) {
	if (!have || !want) return 0;
	if (strcmp(have, want) == 0 || strcmp(want, "Instance") == 0) return 1;
	if (strcmp(want, "BasePart") == 0) {
		return strcmp(have, "Part") == 0 || strcmp(have, "MeshPart") == 0 || strcmp(have, "WedgePart") == 0 ||
		       strcmp(have, "CornerWedgePart") == 0 || strcmp(have, "TrussPart") == 0 || strcmp(have, "Seat") == 0 ||
		       strcmp(have, "VehicleSeat") == 0 || strcmp(have, "SpawnLocation") == 0 ||
		       strcmp(have, "UnionOperation") == 0;
	}
	if (strcmp(want, "PVInstance") == 0) {
		return strcmp(have, "Model") == 0 || class_is_a(have, "BasePart");
	}
	if (strcmp(want, "ValueBase") == 0) {
		return strcmp(have, "IntValue") == 0 || strcmp(have, "NumberValue") == 0 || strcmp(have, "StringValue") == 0 ||
		       strcmp(have, "BoolValue") == 0 || strcmp(have, "ObjectValue") == 0 || strcmp(have, "CFrameValue") == 0 ||
		       strcmp(have, "Vector3Value") == 0 || strcmp(have, "Color3Value") == 0 ||
		       strcmp(have, "BrickColorValue") == 0;
	}
	if (strcmp(want, "BodyMover") == 0) {
		return strcmp(have, "BodyVelocity") == 0 || strcmp(have, "BodyPosition") == 0 ||
		       strcmp(have, "BodyGyro") == 0 || strcmp(have, "BodyForce") == 0 || strcmp(have, "BodyThrust") == 0 ||
		       strcmp(have, "RocketPropulsion") == 0;
	}
	if (strcmp(want, "BackpackItem") == 0) {
		return strcmp(have, "Tool") == 0 || strcmp(have, "HopperBin") == 0;
	}
	if (strcmp(want, "BaseScript") == 0) {
		return strcmp(have, "Script") == 0 || strcmp(have, "LocalScript") == 0;
	}
	if (strcmp(want, "LuaSourceContainer") == 0) {
		return strcmp(have, "Script") == 0 || strcmp(have, "LocalScript") == 0 || strcmp(have, "ModuleScript") == 0;
	}
	if (strcmp(want, "GuiObject") == 0) {
		return strcmp(have, "Frame") == 0 || strcmp(have, "TextLabel") == 0 || strcmp(have, "TextButton") == 0 ||
		       strcmp(have, "TextBox") == 0 || strcmp(have, "ImageLabel") == 0 || strcmp(have, "ImageButton") == 0 ||
		       strcmp(have, "ScrollingFrame") == 0;
	}
	if (strcmp(want, "LayerCollector") == 0 || strcmp(want, "GuiBase2d") == 0) {
		return strcmp(have, "ScreenGui") == 0 || strcmp(have, "BillboardGui") == 0 || strcmp(have, "SurfaceGui") == 0 ||
		       class_is_a(have, "GuiObject");
	}
	return 0;
}

static void detach_from_parent(hw_luau_vm *vm, hw_luau_table *child) {
	hw_luau_val pv = hw_luau_table_get_str(child, "_parent");
	if (pv.type != HW_LUAU_TABLE || !pv.as.t) return;
	hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cur = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cur.type == HW_LUAU_TABLE && cur.as.t == child) {
			for (size_t j = i; j < len; j++) {
				hw_luau_table_set_idx(vm, chv.as.t, (int64_t)j, hw_luau_table_get_idx(chv.as.t, (int64_t)(j + 1)));
			}
			hw_luau_table_set_idx(vm, chv.as.t, (int64_t)len, hw_luau_nil());
			hw_luau_val rem_sig = inst_get_prop(pv.as.t, "ChildRemoved");
			if (rem_sig.type == HW_LUAU_TABLE) {
				hw_luau_val arg = hw_luau_table_val(child);
				(void)signal_fire(vm, rem_sig, &arg, 1);
			}
			break;
		}
	}
}

static int is_character_model(hw_luau_table *t) {
	if (!t) return 0;
	hw_luau_val cn = hw_luau_table_get_str(t, "ClassName");
	if (cn.type != HW_LUAU_STR || strcmp(hw_luau_str_data(cn.as.s), "Model") != 0) return 0;
	hw_luau_val hum = inst_get_prop(t, "Humanoid");
	return (hum.type == HW_LUAU_TABLE && hum.as.t != NULL);
}

static void notify_wait_for_child(hw_luau_vm *vm, hw_luau_table *parent, hw_luau_table *child) {
	if (!vm || !parent || !child) return;
	hw_luau_val wmap = hw_luau_table_get_str(parent, "_wait_sigs");
	if (wmap.type != HW_LUAU_TABLE || !wmap.as.t) return;
	hw_luau_val nm = inst_get_prop(child, "Name");
	if (nm.type != HW_LUAU_STR || !nm.as.s) return;
	hw_luau_val sig = hw_luau_table_get(wmap.as.t, nm);
	if (sig.type != HW_LUAU_TABLE || !sig.as.t) return;
	hw_luau_table_set(vm, wmap.as.t, nm, hw_luau_nil());
	hw_luau_val child_v = hw_luau_table_val(child);
	(void)signal_fire(vm, sig, &child_v, 1);
}

static int wait_for_child_timeout_cb(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR || a[2].type != HW_LUAU_TABLE) return 0;
	hw_luau_val wmap = hw_luau_table_get_str(a[0].as.t, "_wait_sigs");
	if (wmap.type == HW_LUAU_TABLE && wmap.as.t) {
		hw_luau_val cur = hw_luau_table_get(wmap.as.t, a[1]);
		if (cur.type == HW_LUAU_TABLE && cur.as.t == a[2].as.t) {
			hw_luau_table_set(vm, wmap.as.t, a[1], hw_luau_nil());
		}
	}
	hw_luau_val nil_arg = hw_luau_nil();
	(void)signal_fire(vm, a[2], &nil_arg, 1);
	return 0;
}

static int inst_wait_for_child_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	const char *name = hw_luau_str_data(a[1].as.s);
	hw_luau_val found = hw_luau_roblox_find_child(a[0], name);
	if (found.type != HW_LUAU_NIL) {
		*out = found;
		return 0;
	}
	if (!hw_luau_vm_is_yieldable(vm)) return 0;
	hw_luau_val wmap = hw_luau_table_get_str(a[0].as.t, "_wait_sigs");
	if (wmap.type != HW_LUAU_TABLE || !wmap.as.t) {
		hw_luau_table *nm = hw_luau_table_new(vm);
		if (!nm) return -1;
		wmap = hw_luau_table_val(nm);
		hw_luau_table_set_str(vm, a[0].as.t, "_wait_sigs", wmap);
	}
	hw_luau_val sig = hw_luau_table_get(wmap.as.t, a[1]);
	if (sig.type != HW_LUAU_TABLE || !sig.as.t) {
		sig = make_signal(vm);
		hw_luau_table_set(vm, wmap.as.t, a[1], sig);
	}
	if (n >= 3 && a[2].type == HW_LUAU_NUM && a[2].as.n >= 0.0) {
		hw_luau_val args[3] = {a[0], a[1], sig};
		(void)enqueue_task(vm, a[2].as.n, hw_luau_cfunc_val(wait_for_child_timeout_cb), args, 3);
	}
	(void)hw_luau_vm_yield_signal(vm, sig);
	return 0;
}

static void set_instance_parent(hw_luau_vm *vm, hw_luau_table *child, hw_luau_val new_parent) {
	hw_luau_val old_parent = hw_luau_table_get_str(child, "_parent");
	hw_luau_val cn = hw_luau_table_get_str(child, "ClassName");
	int is_tool = (cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), "Tool") == 0);
	int was_char = (is_tool && old_parent.type == HW_LUAU_TABLE && is_character_model(old_parent.as.t));
	int now_char = (is_tool && new_parent.type == HW_LUAU_TABLE && is_character_model(new_parent.as.t));

	detach_from_parent(vm, child);
	hw_luau_table_set_str(vm, child, "_parent", new_parent);
	if (new_parent.type == HW_LUAU_TABLE && new_parent.as.t) {
		hw_luau_val chv = hw_luau_table_get_str(new_parent.as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			hw_luau_table_set_idx(vm, chv.as.t, (int64_t)(len + 1), hw_luau_table_val(child));
			hw_luau_val add_sig = inst_get_prop(new_parent.as.t, "ChildAdded");
			if (add_sig.type == HW_LUAU_TABLE) {
				hw_luau_val arg = hw_luau_table_val(child);
				(void)signal_fire(vm, add_sig, &arg, 1);
			}
			notify_wait_for_child(vm, new_parent.as.t, child);
		}
	}
	if (was_char && !now_char) {
		hw_luau_val un_sig = inst_get_prop(child, "Unequipped");
		if (un_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, un_sig, NULL, 0);
	} else if (!was_char && now_char) {
		hw_luau_val eq_sig = inst_get_prop(child, "Equipped");
		if (eq_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, eq_sig, NULL, 0);
	}
	roblox_ctx *rc = get_ctx(vm);
	if (rc && !rc->hydrating && cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), "Explosion") == 0 &&
	    new_parent.type == HW_LUAU_TABLE && new_parent.as.t == rc->workspace) {
		trigger_explosion(vm, rc, child);
	}
}

typedef struct exp_hum_hit {
	hw_luau_table *hum;
	double min_dist;
} exp_hum_hit;

typedef struct exp_collect_state {
	double pos[3];
	double radius;
	hw_luau_table *parts[64];
	double part_dists[64];
	int part_count;
	exp_hum_hit hums[32];
	int hum_count;
} exp_collect_state;

static void explosion_collect_walk(hw_luau_table *node, exp_collect_state *st, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			hw_luau_val pv = inst_get_prop(cv.as.t, "Position");
			if (is_type(pv, "Vector3")) {
				double dx = tbl_num(pv.as.t, "X", 0.0) - st->pos[0];
				double dy = tbl_num(pv.as.t, "Y", 0.0) - st->pos[1];
				double dz = tbl_num(pv.as.t, "Z", 0.0) - st->pos[2];
				double d = hw_luau_sqrt(dx * dx + dy * dy + dz * dz);
				if (d <= st->radius) {
					if (st->part_count < 64) {
						st->parts[st->part_count] = cv.as.t;
						st->part_dists[st->part_count] = d;
						st->part_count++;
					}
					hw_luau_val par = hw_luau_table_get_str(cv.as.t, "_parent");
					if (par.type == HW_LUAU_TABLE && par.as.t) {
						hw_luau_val hv = find_which_isa(par, "Humanoid", 0, 0);
						if (hv.type == HW_LUAU_TABLE && hv.as.t) {
							int found = 0;
							for (int k = 0; k < st->hum_count; k++) {
								if (st->hums[k].hum == hv.as.t) {
									if (d < st->hums[k].min_dist) st->hums[k].min_dist = d;
									found = 1;
									break;
								}
							}
							if (!found && st->hum_count < 32) {
								st->hums[st->hum_count].hum = hv.as.t;
								st->hums[st->hum_count].min_dist = d;
								st->hum_count++;
							}
						}
					}
				}
			}
		}
		explosion_collect_walk(cv.as.t, st, depth + 1);
	}
}

static int humanoid_take_damage_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);

static void trigger_explosion(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *exp) {
	if (!vm || !rc || !exp) return;
	hw_luau_val done = hw_luau_table_get_str(exp, "_exploded");
	if (done.type == HW_LUAU_BOOL && done.as.b) return;
	hw_luau_table_set_str(vm, exp, "_exploded", hw_luau_bool(1));

	hw_luau_val pv = inst_get_prop(exp, "Position");
	double px = is_type(pv, "Vector3") ? tbl_num(pv.as.t, "X", 0.0) : 0.0;
	double py = is_type(pv, "Vector3") ? tbl_num(pv.as.t, "Y", 0.0) : 0.0;
	double pz = is_type(pv, "Vector3") ? tbl_num(pv.as.t, "Z", 0.0) : 0.0;
	hw_luau_val rv = inst_get_prop(exp, "BlastRadius");
	double radius = (rv.type == HW_LUAU_NUM && rv.as.n >= 0.0) ? rv.as.n : 4.0;
	hw_luau_val prv = inst_get_prop(exp, "BlastPressure");
	double pressure = (prv.type == HW_LUAU_NUM) ? prv.as.n : 500000.0;

	if (rc->phys_world) {
		hw_vec3 center = {(float)px, (float)py, (float)pz};
		(void)hw_physics_world_explosion(rc->phys_world, center, (float)radius, (float)pressure);
	}

	char buf[128];
	snprintf(buf, sizeof(buf), "%.3f,%.3f,%.3f,%.3f", px, py, pz, radius);
	emit_mut(rc, HW_LUAU_MUT_PROP, hw_luau_table_val(exp), "explosion", str_val(vm, buf), NULL, 0);

	exp_collect_state st;
	memset(&st, 0, sizeof(st));
	st.pos[0] = px;
	st.pos[1] = py;
	st.pos[2] = pz;
	st.radius = radius;
	explosion_collect_walk(rc->workspace, &st, 0);

	hw_luau_val hit_sig = inst_get_prop(exp, "Hit");
	if (hit_sig.type == HW_LUAU_TABLE) {
		for (int i = 0; i < st.part_count; i++) {
			hw_luau_val args[2] = {hw_luau_table_val(st.parts[i]), hw_luau_num(st.part_dists[i])};
			(void)signal_fire(vm, hit_sig, args, 2);
		}
	}

	if (pressure > 0.0) {
		for (int i = 0; i < st.hum_count; i++) {
			double frac = (radius > 1e-6) ? (1.0 - st.hums[i].min_dist / radius) : 1.0;
			if (frac < 0.0) frac = 0.0;
			double dmg = 100.0 * frac;
			if (dmg > 0.0) {
				hw_luau_val tmp = hw_luau_nil();
				hw_luau_val dargs[2] = {hw_luau_table_val(st.hums[i].hum), hw_luau_num(dmg)};
				(void)humanoid_take_damage_fn(vm, dargs, 2, &tmp);
			}
		}
	}
}

static int part_apply_impulse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || !is_type(a[1], "Vector3")) return 0;
	double ix = tbl_num(a[1].as.t, "X", 0.0);
	double iy = tbl_num(a[1].as.t, "Y", 0.0);
	double iz = tbl_num(a[1].as.t, "Z", 0.0);
	roblox_ctx *rc = get_ctx(vm);
	if (rc && rc->phys_world) {
		hw_luau_val ref_v = hw_luau_table_get_str(a[0].as.t, "_ref");
		if (ref_v.type == HW_LUAU_NUM && ref_v.as.n > 0.0) {
			uint32_t bid = hw_physics_world_find_by_ref(rc->phys_world, (int64_t)ref_v.as.n);
			if (bid != HW_PHYSICS_BODY_NONE) {
				hw_vec3 imp = {(float)ix, (float)iy, (float)iz};
				(void)hw_physics_body_apply_impulse(rc->phys_world, bid, imp);
			}
		}
	}
	hw_luau_val vv = inst_get_prop(a[0].as.t, "Velocity");
	double vx = is_type(vv, "Vector3") ? tbl_num(vv.as.t, "X", 0.0) : 0.0;
	double vy = is_type(vv, "Vector3") ? tbl_num(vv.as.t, "Y", 0.0) : 0.0;
	double vz = is_type(vv, "Vector3") ? tbl_num(vv.as.t, "Z", 0.0) : 0.0;
	inst_set_prop(vm, a[0].as.t, "Velocity", make_vec3(vm, vx + ix, vy + iy, vz + iz));
	return 0;
}

static int part_apply_angular_impulse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || !is_type(a[1], "Vector3")) return 0;
	double ax = tbl_num(a[1].as.t, "X", 0.0);
	double ay = tbl_num(a[1].as.t, "Y", 0.0);
	double az = tbl_num(a[1].as.t, "Z", 0.0);
	roblox_ctx *rc = get_ctx(vm);
	if (rc && rc->phys_world) {
		hw_luau_val ref_v = hw_luau_table_get_str(a[0].as.t, "_ref");
		if (ref_v.type == HW_LUAU_NUM && ref_v.as.n > 0.0) {
			uint32_t bid = hw_physics_world_find_by_ref(rc->phys_world, (int64_t)ref_v.as.n);
			if (bid != HW_PHYSICS_BODY_NONE) {
				hw_physics_body *b = hw_physics_world_get_body(rc->phys_world, bid);
				if (b) {
					hw_vec3 nang = {b->ang_vel.x + (float)ax, b->ang_vel.y + (float)ay,
					                b->ang_vel.z + (float)az};
					(void)hw_physics_world_set_velocity(rc->phys_world, bid, b->vel, nang);
				}
			}
		}
	}
	hw_luau_val rv = inst_get_prop(a[0].as.t, "AssemblyAngularVelocity");
	double rx = is_type(rv, "Vector3") ? tbl_num(rv.as.t, "X", 0.0) : 0.0;
	double ry = is_type(rv, "Vector3") ? tbl_num(rv.as.t, "Y", 0.0) : 0.0;
	double rz = is_type(rv, "Vector3") ? tbl_num(rv.as.t, "Z", 0.0) : 0.0;
	inst_set_prop(vm, a[0].as.t, "AssemblyAngularVelocity", make_vec3(vm, rx + ax, ry + ay, rz + az));
	return 0;
}

static hw_luau_err respawn_player_inst(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *plr);

static int auto_respawn_cb(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_NUM) return 0;
	uint64_t uid = (a[0].as.n < 0.0) ? (uint64_t)(int64_t)a[0].as.n : (uint64_t)a[0].as.n;
	hw_luau_err err = hw_luau_roblox_respawn_player(vm, uid);
	return (err == HW_LUAU_OK || err == HW_LUAU_YIELD || err == HW_LUAU_ERR_INVALID) ? 0 : -1;
}

static int player_load_character_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return 0;
	hw_luau_err err = respawn_player_inst(vm, rc, a[0].as.t);
	return (err == HW_LUAU_OK || err == HW_LUAU_YIELD) ? 0 : -1;
}

static int player_kick_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_val reason = (n >= 2 && a[1].type == HW_LUAU_STR) ? a[1] : str_val(vm, "Kicked");
	hw_luau_val players_v = get_or_create_service(vm, "Players");
	if (players_v.type == HW_LUAU_TABLE && players_v.as.t) {
		hw_luau_val rem_sig = inst_get_prop(players_v.as.t, "PlayerRemoving");
		if (rem_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, rem_sig, &a[0], 1);
	}
	emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Kick", reason, NULL, 0);
	emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "kick_player", reason, NULL, 0);
	return 0;
}

static int tool_activate_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_err err = hw_luau_roblox_fire_tool_activated(vm, a[0]);
	return (err == HW_LUAU_OK || err == HW_LUAU_YIELD) ? 0 : -1;
}

static int seat_sit_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_TABLE || !a[1].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	inst_set_prop(vm, a[0].as.t, "Occupant", a[1]);
	emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Occupant", a[1], NULL, 0);
	hw_luau_val tval = hw_luau_bool(1);
	inst_set_prop(vm, a[1].as.t, "Sit", tval);
	inst_set_prop(vm, a[1].as.t, "SeatPart", a[0]);
	emit_mut(rc, HW_LUAU_MUT_PROP, a[1], "Sit", tval, NULL, 0);
	return 0;
}

static int find_owner_user_id_for_char(hw_luau_vm *vm, hw_luau_table *chr, uint64_t *out_uid) {
	if (!vm || !chr || !out_uid) return 0;
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type != HW_LUAU_TABLE || !pv.as.t) return 0;
	hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val pl = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
		hw_luau_val pchr = inst_get_prop(pl.as.t, "Character");
		if (pchr.type == HW_LUAU_TABLE && pchr.as.t == chr) {
			hw_luau_val uid_v = inst_get_prop(pl.as.t, "UserId");
			if (uid_v.type == HW_LUAU_NUM && uid_v.as.n >= 0.0) {
				*out_uid = (uint64_t)uid_v.as.n;
				return 1;
			}
		}
	}
	return 0;
}

static int humanoid_take_damage_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double amt = num_arg(a, n, 1, 0.0);
	hw_luau_val parent_v = hw_luau_table_get_str(a[0].as.t, "_parent");
	if (amt > 0.0 && parent_v.type == HW_LUAU_TABLE && parent_v.as.t) {
		hw_luau_val ff = find_which_isa(parent_v, "ForceField", 0, 0);
		if (ff.type == HW_LUAU_TABLE && ff.as.t) return 0;
	}
	hw_luau_val cur_hp = inst_get_prop(a[0].as.t, "Health");
	double prev_hp = (cur_hp.type == HW_LUAU_NUM ? cur_hp.as.n : 100.0);
	double hp = prev_hp - amt;
	if (hp < 0.0) hp = 0.0;
	hw_luau_val hpv = hw_luau_num(hp);
	inst_set_prop(vm, a[0].as.t, "Health", hpv);
	emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Health", hpv, NULL, 0);
	hw_luau_val hc = inst_get_prop(a[0].as.t, "HealthChanged");
	if (hc.type == HW_LUAU_TABLE) (void)signal_fire(vm, hc, &hpv, 1);
	if (prev_hp > 0.0 && hp <= 0.0) {
		hw_luau_val died = inst_get_prop(a[0].as.t, "Died");
		if (died.type == HW_LUAU_TABLE) (void)signal_fire(vm, died, NULL, 0);
		hw_luau_val players_v = get_or_create_service(vm, "Players");
		if (players_v.type == HW_LUAU_TABLE && players_v.as.t) {
			hw_luau_val auto_loads = inst_get_prop(players_v.as.t, "CharacterAutoLoads");
			if (auto_loads.type != HW_LUAU_BOOL || auto_loads.as.b) {
				uint64_t uid = 0;
				if (parent_v.type == HW_LUAU_TABLE && find_owner_user_id_for_char(vm, parent_v.as.t, &uid)) {
					hw_luau_val rt_v = inst_get_prop(players_v.as.t, "RespawnTime");
					double delay_s = (rt_v.type == HW_LUAU_NUM && rt_v.as.n >= 0.0) ? rt_v.as.n : 5.0;
					hw_luau_val uid_arg = hw_luau_num((double)uid);
					(void)enqueue_task(vm, delay_s, hw_luau_cfunc_val(auto_respawn_cb), &uid_arg, 1);
				}
			}
		}
	}
	return 0;
}

static int sound_play_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		hw_luau_val tval = hw_luau_bool(1);
		inst_set_prop(vm, a[0].as.t, "Playing", tval);
		inst_set_prop(vm, a[0].as.t, "IsPlaying", tval);
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Playing", tval, NULL, 0);
		if (rc) {
			hw_luau_val loop_v = inst_get_prop(a[0].as.t, "Looped");
			int looped = (loop_v.type == HW_LUAU_BOOL && loop_v.as.b);
			hw_luau_val tl_v = inst_get_prop(a[0].as.t, "TimeLength");
			double tl = (tl_v.type == HW_LUAU_NUM && tl_v.as.n > 0.0) ? tl_v.as.n : 0.0;
			if (tl > 0.0) {
				sound_timer *slot = NULL;
				for (size_t i = 0; i < MAX_SOUND_TIMERS; i++) {
					if (rc->sounds[i].active && rc->sounds[i].sound == a[0].as.t) {
						slot = &rc->sounds[i];
						break;
					}
					if (!slot && !rc->sounds[i].active) slot = &rc->sounds[i];
				}
				if (slot) {
					if (slot->active && slot->paused && slot->sound == a[0].as.t) {
						slot->paused = 0;
					} else {
						slot->active = 1;
						slot->paused = 0;
						slot->looped = looped;
						slot->loop_count = 0;
						slot->length = tl;
						slot->sound = a[0].as.t;
						slot->remaining = tl;
					}
				}
			}
		}
	}
	return 0;
}

static int sound_stop_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		hw_luau_val fval = hw_luau_bool(0);
		inst_set_prop(vm, a[0].as.t, "Playing", fval);
		inst_set_prop(vm, a[0].as.t, "IsPlaying", fval);
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Playing", fval, NULL, 0);
		if (rc) {
			for (size_t i = 0; i < MAX_SOUND_TIMERS; i++) {
				if (rc->sounds[i].active && rc->sounds[i].sound == a[0].as.t) {
					rc->sounds[i].active = 0;
					rc->sounds[i].paused = 0;
					rc->sounds[i].sound = NULL;
				}
			}
		}
	}
	return 0;
}

static int sound_pause_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		hw_luau_val fval = hw_luau_bool(0);
		inst_set_prop(vm, a[0].as.t, "Playing", fval);
		inst_set_prop(vm, a[0].as.t, "IsPlaying", fval);
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Playing", fval, NULL, 0);
		if (rc) {
			for (size_t i = 0; i < MAX_SOUND_TIMERS; i++) {
				if (rc->sounds[i].active && rc->sounds[i].sound == a[0].as.t) {
					rc->sounds[i].paused = 1;
				}
			}
		}
	}
	return 0;
}

static void step_sound_timers(hw_luau_vm *vm, roblox_ctx *rc, double dt) {
	if (!vm || !rc || dt <= 0.0) return;
	for (size_t i = 0; i < MAX_SOUND_TIMERS; i++) {
		sound_timer *st = &rc->sounds[i];
		if (!st->active || st->paused || !st->sound) continue;
		st->remaining -= dt;
		if (st->remaining <= 0.0) {
			hw_luau_table *snd = st->sound;
			hw_luau_val loop_v = inst_get_prop(snd, "Looped");
			int is_looped = (loop_v.type == HW_LUAU_BOOL && loop_v.as.b) || st->looped;
			if (is_looped && st->length > 0.0) {
				st->loop_count++;
				st->remaining += st->length;
				if (st->remaining <= 0.0) st->remaining = st->length;
				hw_luau_val dl = inst_get_prop(snd, "DidLoop");
				if (dl.type == HW_LUAU_TABLE) {
					hw_luau_val args[2] = {inst_get_prop(snd, "SoundId"),
					                        hw_luau_num((double)st->loop_count)};
					(void)signal_fire(vm, dl, args, 2);
				}
			} else {
				st->active = 0;
				st->paused = 0;
				st->sound = NULL;
				hw_luau_val fval = hw_luau_bool(0);
				inst_set_prop(vm, snd, "Playing", fval);
				inst_set_prop(vm, snd, "IsPlaying", fval);
				emit_mut(rc, HW_LUAU_MUT_PROP, hw_luau_table_val(snd), "Playing", fval, NULL, 0);
				hw_luau_val ended = inst_get_prop(snd, "Ended");
				if (ended.type == HW_LUAU_TABLE) {
					hw_luau_val sid = inst_get_prop(snd, "SoundId");
					(void)signal_fire(vm, ended, &sid, 1);
				}
			}
		}
	}
}

static int prompt_input_hold_begin_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_val en = inst_get_prop(a[0].as.t, "Enabled");
	if (en.type == HW_LUAU_BOOL && !en.as.b) return 0;
	hw_luau_val plr = (n >= 2) ? a[1] : hw_luau_nil();
	hw_luau_val hb = inst_get_prop(a[0].as.t, "PromptButtonHoldBegan");
	if (hb.type == HW_LUAU_TABLE) (void)signal_fire(vm, hb, &plr, 1);
	hw_luau_val hd_v = inst_get_prop(a[0].as.t, "HoldDuration");
	double hd = (hd_v.type == HW_LUAU_NUM && hd_v.as.n > 0.0) ? hd_v.as.n : 0.0;
	if (hd <= 0.0) {
		hw_luau_val trig = inst_get_prop(a[0].as.t, "Triggered");
		if (trig.type == HW_LUAU_TABLE) (void)signal_fire(vm, trig, &plr, 1);
		return 0;
	}
	if (!rc) return 0;
	prompt_hold *slot = NULL;
	for (size_t i = 0; i < MAX_PROMPT_HOLDS; i++) {
		if (rc->holds[i].active && rc->holds[i].prompt == a[0].as.t) {
			slot = &rc->holds[i];
			break;
		}
		if (!slot && !rc->holds[i].active) slot = &rc->holds[i];
	}
	if (slot) {
		slot->active = 1;
		slot->prompt = a[0].as.t;
		slot->plr = plr;
		slot->remaining = hd;
	}
	return 0;
}

static int prompt_input_hold_end_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	int had = 0;
	hw_luau_val plr = hw_luau_nil();
	if (rc) {
		for (size_t i = 0; i < MAX_PROMPT_HOLDS; i++) {
			if (rc->holds[i].active && rc->holds[i].prompt == a[0].as.t) {
				plr = rc->holds[i].plr;
				rc->holds[i].active = 0;
				rc->holds[i].prompt = NULL;
				had = 1;
				break;
			}
		}
	}
	if (had) {
		hw_luau_val he = inst_get_prop(a[0].as.t, "PromptButtonHoldEnded");
		if (he.type == HW_LUAU_TABLE) (void)signal_fire(vm, he, &plr, 1);
	}
	return 0;
}

static void step_prompt_holds(hw_luau_vm *vm, roblox_ctx *rc, double dt) {
	if (!vm || !rc || dt <= 0.0) return;
	for (size_t i = 0; i < MAX_PROMPT_HOLDS; i++) {
		prompt_hold *ph = &rc->holds[i];
		if (!ph->active || !ph->prompt) continue;
		ph->remaining -= dt;
		if (ph->remaining <= 0.0) {
			hw_luau_table *pr = ph->prompt;
			hw_luau_val plr = ph->plr;
			ph->active = 0;
			ph->prompt = NULL;
			hw_luau_val he = inst_get_prop(pr, "PromptButtonHoldEnded");
			if (he.type == HW_LUAU_TABLE) (void)signal_fire(vm, he, &plr, 1);
			hw_luau_val trig = inst_get_prop(pr, "Triggered");
			if (trig.type == HW_LUAU_TABLE) (void)signal_fire(vm, trig, &plr, 1);
		}
	}
}

static int humanoid_unequip_tools_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val chr_v = hw_luau_table_get_str(a[0].as.t, "_parent");
	if (chr_v.type != HW_LUAU_TABLE || !chr_v.as.t) return 0;
	hw_luau_val dst = hw_luau_nil();
	uint64_t uid = 0;
	hw_luau_val plr_v = hw_luau_nil();
	if (find_owner_user_id_for_char(vm, chr_v.as.t, &uid)) {
		plr_v = hw_luau_roblox_find_player(vm, uid);
	}
	if (plr_v.type != HW_LUAU_TABLE || !plr_v.as.t) {
		// Fallback: scan Players children using Lua equality or matching Character Name.
		hw_luau_val players_v = get_or_create_service(vm, "Players");
		if (players_v.type == HW_LUAU_TABLE && players_v.as.t) {
			hw_luau_val pch = hw_luau_table_get_str(players_v.as.t, "_children");
			hw_luau_val chr_nm = inst_get_prop(chr_v.as.t, "Name");
			if (pch.type == HW_LUAU_TABLE && pch.as.t) {
				size_t plen = hw_luau_table_len(pch.as.t);
				for (size_t i = 1; i <= plen; i++) {
					hw_luau_val pl = hw_luau_table_get_idx(pch.as.t, (int64_t)i);
					if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
					hw_luau_val pc = inst_get_prop(pl.as.t, "Character");
					if (pc.type == HW_LUAU_TABLE && hw_luau_val_equal(vm, pc, chr_v)) {
						plr_v = pl;
						break;
					}
					if (chr_nm.type == HW_LUAU_STR) {
						hw_luau_val pn = inst_get_prop(pl.as.t, "Name");
						if (pn.type == HW_LUAU_STR &&
						    strcmp(hw_luau_str_data(pn.as.s), hw_luau_str_data(chr_nm.as.s)) == 0) {
							plr_v = pl;
							break;
						}
					}
				}
			}
		}
	}
	if (plr_v.type == HW_LUAU_TABLE && plr_v.as.t) {
		dst = find_which_isa(plr_v, "Backpack", 0, 0);
		if (dst.type != HW_LUAU_TABLE) dst = inst_get_prop(plr_v.as.t, "Backpack");
		if (dst.type != HW_LUAU_TABLE) dst = hw_luau_roblox_find_child(plr_v, "Backpack");
	}
	if (dst.type != HW_LUAU_TABLE || !dst.as.t) return 0;
	hw_luau_val chv = hw_luau_table_get_str(chr_v.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = len; i >= 1; i--) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type != HW_LUAU_TABLE || !c.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(c.as.t, "ClassName");
		if (cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), "Tool") == 0) {
			set_instance_parent(vm, c.as.t, dst);
		}
	}
	return 0;
}

static int humanoid_equip_tool_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_TABLE || !a[1].as.t) return 0;
	hw_luau_val chr_v = hw_luau_table_get_str(a[0].as.t, "_parent");
	if (chr_v.type != HW_LUAU_TABLE || !chr_v.as.t) return 0;
	(void)humanoid_unequip_tools_fn(vm, a, 1, out);
	set_instance_parent(vm, a[1].as.t, chr_v);
	return 0;
}

static int noop_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_nil();
	return 0;
}

static int hopperbin_toggle_select_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val cur = inst_get_prop(a[0].as.t, "Active");
	int active = (cur.type == HW_LUAU_BOOL) ? cur.as.b : 0;
	inst_set_prop(vm, a[0].as.t, "Active", hw_luau_bool(!active));
	return 0;
}

static const char *const k_hdesc_props[] = {
    "HeadColor",   "TorsoColor",   "LeftArmColor", "RightArmColor", "LeftLegColor",
    "RightLegColor", "HeightScale", "WidthScale",  "DepthScale",    "HeadScale",
    "Shirt",       "Pants",        "Face",         "HatAccessory",  NULL};

static void copy_hdesc_props(hw_luau_vm *vm, hw_luau_table *dst, hw_luau_table *src) {
	if (!vm || !dst || !src) return;
	for (int i = 0; k_hdesc_props[i]; i++) {
		hw_luau_val v = inst_get_prop(src, k_hdesc_props[i]);
		if (v.type != HW_LUAU_NIL) inst_set_prop(vm, dst, k_hdesc_props[i], v);
	}
}

static int humanoid_apply_desc_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_TABLE || !a[1].as.t) return 0;
	hw_luau_table *copy = make_instance(vm, "HumanoidDescription", "HumanoidDescription");
	if (!copy) return 0;
	copy_hdesc_props(vm, copy, a[1].as.t);
	hw_luau_table_set_str(vm, a[0].as.t, "_applied_desc", hw_luau_table_val(copy));
	return 0;
}

static int humanoid_get_applied_desc_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = make_instance(vm, "HumanoidDescription", "HumanoidDescription");
	if (!res) {
		*out = hw_luau_nil();
		return 0;
	}
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val ad = hw_luau_table_get_str(a[0].as.t, "_applied_desc");
		if (ad.type == HW_LUAU_TABLE && ad.as.t) copy_hdesc_props(vm, res, ad.as.t);
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int players_create_hum_model_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *m = make_instance(vm, "Model", "HumanoidModel");
	hw_luau_table *hrp = make_instance(vm, "Part", "HumanoidRootPart");
	hw_luau_table *head = make_instance(vm, "Part", "Head");
	hw_luau_table *torso = make_instance(vm, "Part", "Torso");
	hw_luau_table *hum = make_instance(vm, "Humanoid", "Humanoid");
	if (m && hrp && head && torso && hum) {
		set_instance_parent(vm, hrp, hw_luau_table_val(m));
		set_instance_parent(vm, head, hw_luau_table_val(m));
		set_instance_parent(vm, torso, hw_luau_table_val(m));
		set_instance_parent(vm, hum, hw_luau_table_val(m));
		inst_set_prop(vm, m, "PrimaryPart", hw_luau_table_val(hrp));
		inst_set_prop(vm, m, "HumanoidRootPart", hw_luau_table_val(hrp));
		inst_set_prop(vm, m, "Humanoid", hw_luau_table_val(hum));
		if (n >= 2 && a[1].type == HW_LUAU_TABLE && a[1].as.t) {
			hw_luau_val tmp = hw_luau_nil();
			hw_luau_val dargs[2] = {hw_luau_table_val(hum), a[1]};
			(void)humanoid_apply_desc_fn(vm, dargs, 2, &tmp);
		}
	}
	*out = m ? hw_luau_table_val(m) : hw_luau_nil();
	return 0;
}

static int humanoid_load_anim_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	hw_luau_table *tr = hw_luau_table_new(vm);
	if (!tr) return -1;
	hw_luau_table_set_str(vm, tr, "IsPlaying", hw_luau_bool(0));
	hw_luau_table_set_str(vm, tr, "Looped", hw_luau_bool(0));
	hw_luau_table_set_str(vm, tr, "Speed", hw_luau_num(1.0));
	hw_luau_table_set_str(vm, tr, "Length", hw_luau_num(1.0));
	hw_luau_table_set_str(vm, tr, "Play", hw_luau_cfunc_val(sound_play_fn));
	hw_luau_table_set_str(vm, tr, "Stop", hw_luau_cfunc_val(sound_stop_fn));
	hw_luau_table_set_str(vm, tr, "AdjustSpeed", hw_luau_cfunc_val(noop_fn));
	hw_luau_table_set_str(vm, tr, "AdjustWeight", hw_luau_cfunc_val(noop_fn));
	hw_luau_table_set_str(vm, tr, "Stopped", make_signal(vm));
	hw_luau_table_set_str(vm, tr, "Ended", make_signal(vm));
	*out = hw_luau_table_val(tr);
	return 0;
}

static int humanoid_move_to_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || !is_type(a[1], "Vector3")) return 0;
	roblox_ctx *rc = get_ctx(vm);
	inst_set_prop(vm, a[0].as.t, "WalkToPoint", a[1]);
	if (!rc) return 0;
	moveto_req *slot = NULL;
	for (size_t i = 0; i < MAX_MOVETOS; i++) {
		if (rc->movetos[i].active && rc->movetos[i].hum == a[0].as.t) {
			slot = &rc->movetos[i];
			break;
		}
		if (!slot && !rc->movetos[i].active) slot = &rc->movetos[i];
	}
	if (slot) {
		slot->hum = a[0].as.t;
		slot->target_part = (n >= 3 && a[2].type == HW_LUAU_TABLE && a[2].as.t) ? a[2].as.t : NULL;
		slot->target_pos[0] = tbl_num(a[1].as.t, "X", 0.0);
		slot->target_pos[1] = tbl_num(a[1].as.t, "Y", 0.0);
		slot->target_pos[2] = tbl_num(a[1].as.t, "Z", 0.0);
		slot->elapsed = 0.0;
		slot->active = 1;
	}
	return 0;
}

static void step_humanoid_movetos(hw_luau_vm *vm, roblox_ctx *rc, double dt) {
	if (!vm || !rc || dt < 0.0) return;
	for (size_t i = 0; i < MAX_MOVETOS; i++) {
		moveto_req *m = &rc->movetos[i];
		if (!m->active || !m->hum) continue;
		m->elapsed += dt;
		hw_luau_val chr_v = hw_luau_table_get_str(m->hum, "_parent");
		if (chr_v.type != HW_LUAU_TABLE || !chr_v.as.t) {
			m->active = 0;
			continue;
		}
		hw_luau_val hrp_v = inst_get_prop(chr_v.as.t, "HumanoidRootPart");
		if (hrp_v.type != HW_LUAU_TABLE || !hrp_v.as.t) {
			hrp_v = inst_get_prop(chr_v.as.t, "PrimaryPart");
		}
		if (hrp_v.type != HW_LUAU_TABLE || !hrp_v.as.t) {
			m->active = 0;
			continue;
		}
		double tgt[3] = {m->target_pos[0], m->target_pos[1], m->target_pos[2]};
		if (m->target_part) {
			hw_luau_val tp = inst_get_prop(m->target_part, "Position");
			if (is_type(tp, "Vector3")) {
				tgt[0] = tbl_num(tp.as.t, "X", tgt[0]);
				tgt[1] = tbl_num(tp.as.t, "Y", tgt[1]);
				tgt[2] = tbl_num(tp.as.t, "Z", tgt[2]);
			}
		}
		double cur[3] = {0.0, 0.0, 0.0};
		(void)hw_luau_roblox_get_part_pos(hrp_v, cur);
		double dx = tgt[0] - cur[0];
		double dy = tgt[1] - cur[1];
		double dz = tgt[2] - cur[2];
		double dist = hw_luau_sqrt(dx * dx + dy * dy + dz * dz);
		if (dist <= 1.0) {
			m->active = 0;
			hw_luau_val sig = inst_get_prop(m->hum, "MoveToFinished");
			hw_luau_val ok_v = hw_luau_bool(1);
			if (sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, sig, &ok_v, 1);
			continue;
		}
		if (m->elapsed >= 8.0) {
			m->active = 0;
			hw_luau_val sig = inst_get_prop(m->hum, "MoveToFinished");
			hw_luau_val fail_v = hw_luau_bool(0);
			if (sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, sig, &fail_v, 1);
			continue;
		}
		hw_luau_val ws_v = inst_get_prop(m->hum, "WalkSpeed");
		double spd = (ws_v.type == HW_LUAU_NUM && ws_v.as.n > 0.0) ? ws_v.as.n : 16.0;
		double step = spd * dt;
		if (step > dist) step = dist;
		double nx = cur[0] + (dx / dist) * step;
		double ny = cur[1] + (dy / dist) * step;
		double nz = cur[2] + (dz / dist) * step;
		(void)hw_luau_roblox_set_part_pos(vm, hrp_v, nx, ny, nz);
		hw_luau_val npos = inst_get_prop(hrp_v.as.t, "Position");
		hw_luau_val ncf = inst_get_prop(hrp_v.as.t, "CFrame");
		emit_mut(rc, HW_LUAU_MUT_PROP, hrp_v, "Position", npos, NULL, 0);
		emit_mut(rc, HW_LUAU_MUT_PROP, hrp_v, "CFrame", ncf, NULL, 0);
		double rem = dist - step;
		if (rem <= 1.0) {
			m->active = 0;
			hw_luau_val sig = inst_get_prop(m->hum, "MoveToFinished");
			hw_luau_val ok_v = hw_luau_bool(1);
			if (sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, sig, &ok_v, 1);
		}
	}
}

static void step_player_touches(hw_luau_vm *vm, roblox_ctx *rc);
static int aabb_overlap(const double pa[3], const double sa[3], const double pb[3], const double sb[3]);

static void collect_touching_walk(hw_luau_vm *vm, hw_luau_table *node, hw_luau_table *self, const double ppos[3],
                                  const double psz[3], hw_luau_table *res, int64_t *idx, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (cv.as.t != self && class_is_a(cls, "BasePart")) {
			hw_luau_val ct = inst_get_prop(cv.as.t, "CanTouch");
			if (ct.type != HW_LUAU_BOOL || ct.as.b) {
				hw_luau_val pv = inst_get_prop(cv.as.t, "Position");
				hw_luau_val sv = inst_get_prop(cv.as.t, "Size");
				if (is_type(pv, "Vector3") && is_type(sv, "Vector3")) {
					double bp[3] = {tbl_num(pv.as.t, "X", 0.0), tbl_num(pv.as.t, "Y", 0.0),
					                tbl_num(pv.as.t, "Z", 0.0)};
					double bs[3] = {tbl_num(sv.as.t, "X", 4.0), tbl_num(sv.as.t, "Y", 1.0),
					                tbl_num(sv.as.t, "Z", 2.0)};
					if (aabb_overlap(ppos, psz, bp, bs)) {
						hw_luau_table_set_idx(vm, res, (*idx)++, cv);
					}
				}
			}
		}
		collect_touching_walk(vm, cv.as.t, self, ppos, psz, res, idx, depth + 1);
	}
}

static int part_get_touching_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	roblox_ctx *rc = get_ctx(vm);
	if (rc && rc->workspace && n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val ct = inst_get_prop(a[0].as.t, "CanTouch");
		if (ct.type != HW_LUAU_BOOL || ct.as.b) {
			hw_luau_val pv = inst_get_prop(a[0].as.t, "Position");
			hw_luau_val sv = inst_get_prop(a[0].as.t, "Size");
			if (is_type(pv, "Vector3") && is_type(sv, "Vector3")) {
				double ppos[3] = {tbl_num(pv.as.t, "X", 0.0), tbl_num(pv.as.t, "Y", 0.0),
				                  tbl_num(pv.as.t, "Z", 0.0)};
				double psz[3] = {tbl_num(sv.as.t, "X", 4.0), tbl_num(sv.as.t, "Y", 1.0),
				                 tbl_num(sv.as.t, "Z", 2.0)};
				int64_t idx = 1;
				collect_touching_walk(vm, rc->workspace, a[0].as.t, ppos, psz, res, &idx, 0);
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static hw_luau_table *make_instance(hw_luau_vm *vm, const char *cls_name, const char *name) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *inst = hw_luau_table_new(vm);
	hw_luau_table *props = hw_luau_table_new(vm);
	hw_luau_table *children = hw_luau_table_new(vm);
	hw_luau_table *attrs = hw_luau_table_new(vm);
	if (!inst || !props || !children || !attrs) return NULL;
	hw_luau_table_set_str(vm, inst, "ClassName", str_val(vm, cls_name));
	hw_luau_table_set_str(vm, inst, "_props", hw_luau_table_val(props));
	hw_luau_table_set_str(vm, inst, "_children", hw_luau_table_val(children));
	hw_luau_table_set_str(vm, inst, "_attrs", hw_luau_table_val(attrs));
	hw_luau_table_set_str(vm, props, "Name", str_val(vm, name ? name : cls_name));
	if (rc && !rc->hydrating && rc->by_ref && rc->next_ref > 0 && rc->next_ref < INT32_MAX) {
		int32_t new_ref = rc->next_ref++;
		hw_luau_table_set_str(vm, inst, "_ref", hw_luau_num((double)new_ref));
		hw_luau_table_set_idx(vm, rc->by_ref, (int64_t)new_ref, hw_luau_table_val(inst));
	}

	if (class_is_a(cls_name, "BasePart")) {
		hw_luau_table_set_str(vm, props, "Position", make_vec3(vm, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, props, "Size", make_vec3(vm, 4.0, 1.0, 2.0));
		hw_luau_table_set_str(vm, props, "Velocity", make_vec3(vm, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, props, "CFrame", make_cframe(vm, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, props, "Color", make_color3(vm, 0.639, 0.635, 0.647));
		hw_luau_table_set_str(vm, props, "BrickColor",
		                      make_brickcolor(vm, 194, "Medium stone grey", 0.639, 0.635, 0.647));
		hw_luau_table_set_str(vm, props, "Anchored", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "CanCollide", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "CollisionGroup", str_val(vm, "Default"));
		hw_luau_table_set_str(vm, props, "Transparency", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "Reflectance", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "Touched", make_signal(vm));
		hw_luau_table_set_str(vm, props, "TouchEnded", make_signal(vm));
		hw_luau_table_set_str(vm, props, "GetTouchingParts", hw_luau_cfunc_val(part_get_touching_fn));
		hw_luau_table_set_str(vm, props, "ApplyImpulse", hw_luau_cfunc_val(part_apply_impulse_fn));
		hw_luau_table_set_str(vm, props, "ApplyAngularImpulse", hw_luau_cfunc_val(part_apply_angular_impulse_fn));
		hw_luau_table_set_str(vm, props, "SetNetworkOwner", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, props, "GetNetworkOwner", hw_luau_cfunc_val(noop_fn));
		if (strcmp(cls_name, "Seat") == 0 || strcmp(cls_name, "VehicleSeat") == 0) {
			hw_luau_table_set_str(vm, props, "Disabled", hw_luau_bool(0));
			hw_luau_table_set_str(vm, props, "MaxSpeed", hw_luau_num(25.0));
			hw_luau_table_set_str(vm, props, "Torque", hw_luau_num(10.0));
			hw_luau_table_set_str(vm, props, "TurnSpeed", hw_luau_num(1.0));
			hw_luau_table_set_str(vm, props, "Throttle", hw_luau_num(0.0));
			hw_luau_table_set_str(vm, props, "Steer", hw_luau_num(0.0));
			hw_luau_table_set_str(vm, props, "Occupant", hw_luau_nil());
			hw_luau_table_set_str(vm, props, "Sit", hw_luau_cfunc_val(seat_sit_fn));
		}
	} else if (strcmp(cls_name, "Humanoid") == 0) {
		hw_luau_table_set_str(vm, props, "Health", hw_luau_num(100.0));
		hw_luau_table_set_str(vm, props, "MaxHealth", hw_luau_num(100.0));
		hw_luau_table_set_str(vm, props, "WalkSpeed", hw_luau_num(16.0));
		hw_luau_table_set_str(vm, props, "JumpPower", hw_luau_num(50.0));
		hw_luau_table_set_str(vm, props, "JumpHeight", hw_luau_num(7.2));
		hw_luau_table_set_str(vm, props, "Sit", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "Jump", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "PlatformStand", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "TakeDamage", hw_luau_cfunc_val(humanoid_take_damage_fn));
		hw_luau_table_set_str(vm, props, "MoveTo", hw_luau_cfunc_val(humanoid_move_to_fn));
		hw_luau_table_set_str(vm, props, "LoadAnimation", hw_luau_cfunc_val(humanoid_load_anim_fn));
		hw_luau_table_set_str(vm, props, "EquipTool", hw_luau_cfunc_val(humanoid_equip_tool_fn));
		hw_luau_table_set_str(vm, props, "UnequipTools", hw_luau_cfunc_val(humanoid_unequip_tools_fn));
		hw_luau_table_set_str(vm, props, "ApplyDescription", hw_luau_cfunc_val(humanoid_apply_desc_fn));
		hw_luau_table_set_str(vm, props, "GetAppliedDescription",
		                      hw_luau_cfunc_val(humanoid_get_applied_desc_fn));
		hw_luau_table_set_str(vm, props, "UseJumpPower", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "AutoJumpEnabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "MoveToFinished", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Died", make_signal(vm));
		hw_luau_table_set_str(vm, props, "HealthChanged", make_signal(vm));
	} else if (strcmp(cls_name, "HumanoidDescription") == 0) {
		hw_luau_table_set_str(vm, props, "HeadColor", make_color3(vm, 0.96, 0.80, 0.19));
		hw_luau_table_set_str(vm, props, "TorsoColor", make_color3(vm, 0.05, 0.41, 0.67));
		hw_luau_table_set_str(vm, props, "LeftArmColor", make_color3(vm, 0.96, 0.80, 0.19));
		hw_luau_table_set_str(vm, props, "RightArmColor", make_color3(vm, 0.96, 0.80, 0.19));
		hw_luau_table_set_str(vm, props, "LeftLegColor", make_color3(vm, 0.64, 0.64, 0.65));
		hw_luau_table_set_str(vm, props, "RightLegColor", make_color3(vm, 0.64, 0.64, 0.65));
		hw_luau_table_set_str(vm, props, "HeightScale", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "WidthScale", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "DepthScale", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "HeadScale", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "Shirt", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "Pants", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "Face", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "HatAccessory", str_val(vm, ""));
	} else if (strcmp(cls_name, "RemoteEvent") == 0) {
		hw_luau_table_set_str(vm, props, "OnServerEvent", make_signal(vm));
		hw_luau_table_set_str(vm, props, "OnClientEvent", make_signal(vm));
	} else if (strcmp(cls_name, "BindableEvent") == 0) {
		hw_luau_table_set_str(vm, props, "Event", make_signal(vm));
	} else if (strcmp(cls_name, "ClickDetector") == 0) {
		hw_luau_table_set_str(vm, props, "MaxActivationDistance", hw_luau_num(32.0));
		hw_luau_table_set_str(vm, props, "MouseClick", make_signal(vm));
		hw_luau_table_set_str(vm, props, "RightMouseClick", make_signal(vm));
		hw_luau_table_set_str(vm, props, "MouseHoverEnter", make_signal(vm));
		hw_luau_table_set_str(vm, props, "MouseHoverLeave", make_signal(vm));
	} else if (strcmp(cls_name, "ProximityPrompt") == 0) {
		hw_luau_table_set_str(vm, props, "ActionText", str_val(vm, "Interact"));
		hw_luau_table_set_str(vm, props, "ObjectText", str_val(vm, ""));
		hw_luau_table_set_str(vm, props, "HoldDuration", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "MaxActivationDistance", hw_luau_num(10.0));
		hw_luau_table_set_str(vm, props, "Enabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "Triggered", make_signal(vm));
		hw_luau_table_set_str(vm, props, "PromptButtonHoldBegan", make_signal(vm));
		hw_luau_table_set_str(vm, props, "PromptButtonHoldEnded", make_signal(vm));
		hw_luau_table_set_str(vm, props, "InputHoldBegin", hw_luau_cfunc_val(prompt_input_hold_begin_fn));
		hw_luau_table_set_str(vm, props, "InputHoldEnd", hw_luau_cfunc_val(prompt_input_hold_end_fn));
	} else if (strcmp(cls_name, "Hint") == 0 || strcmp(cls_name, "Message") == 0) {
		hw_luau_table_set_str(vm, props, "Text", str_val(vm, ""));
	} else if (strcmp(cls_name, "Tool") == 0 || strcmp(cls_name, "HopperBin") == 0) {
		hw_luau_table_set_str(vm, props, "Enabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "Active", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "Equipped", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Unequipped", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Activated", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Deactivated", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Selected", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Deselected", make_signal(vm));
		if (strcmp(cls_name, "Tool") == 0) {
			hw_luau_table_set_str(vm, props, "Activate", hw_luau_cfunc_val(tool_activate_fn));
		}
		if (strcmp(cls_name, "HopperBin") == 0) {
			hw_luau_table_set_str(vm, props, "ToggleSelect", hw_luau_cfunc_val(hopperbin_toggle_select_fn));
		}
	} else if (class_is_a(cls_name, "BodyMover")) {
		hw_luau_table_set_str(vm, props, "Velocity", make_vec3(vm, 0.0, 2.0, 0.0));
		hw_luau_table_set_str(vm, props, "Position", make_vec3(vm, 0.0, 50.0, 0.0));
		hw_luau_table_set_str(vm, props, "Force", make_vec3(vm, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, props, "MaxForce", make_vec3(vm, 4000.0, 4000.0, 4000.0));
		hw_luau_table_set_str(vm, props, "MaxTorque", make_vec3(vm, 400000.0, 0.0, 400000.0));
		hw_luau_table_set_str(vm, props, "CFrame", make_cframe(vm, 0, 0, 0, 0, 0, 0));
		hw_luau_table_set_str(vm, props, "P", hw_luau_num(1250.0));
		hw_luau_table_set_str(vm, props, "D", hw_luau_num(500.0));
		hw_luau_table_set_str(vm, props, "Fire", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, props, "Abort", hw_luau_cfunc_val(noop_fn));
	} else if (strcmp(cls_name, "NumberValue") == 0 || strcmp(cls_name, "IntValue") == 0) {
		hw_luau_table_set_str(vm, props, "Value", hw_luau_num(0.0));
	} else if (strcmp(cls_name, "StringValue") == 0) {
		hw_luau_table_set_str(vm, props, "Value", str_val(vm, ""));
	} else if (strcmp(cls_name, "BoolValue") == 0) {
		hw_luau_table_set_str(vm, props, "Value", hw_luau_bool(0));
	} else if (strcmp(cls_name, "CFrameValue") == 0) {
		hw_luau_table_set_str(vm, props, "Value", make_cframe(vm, 0, 0, 0, 0, 0, 0));
	} else if (strcmp(cls_name, "Vector3Value") == 0) {
		hw_luau_table_set_str(vm, props, "Value", make_vec3(vm, 0, 0, 0));
	} else if (strcmp(cls_name, "Color3Value") == 0) {
		hw_luau_table_set_str(vm, props, "Value", make_color3(vm, 0, 0, 0));
	} else if (strcmp(cls_name, "BrickColorValue") == 0) {
		hw_luau_table_set_str(vm, props, "Value", make_brickcolor(vm, 194, "Medium stone grey", 0.639, 0.635, 0.647));
	} else if (strcmp(cls_name, "Team") == 0) {
		hw_luau_table_set_str(vm, props, "TeamColor", make_brickcolor(vm, 194, "Medium stone grey", 0.639, 0.635, 0.647));
		hw_luau_table_set_str(vm, props, "AutoAssignable", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "GetPlayers", hw_luau_cfunc_val(team_get_players_fn));
	} else if (strcmp(cls_name, "Sound") == 0) {
		hw_luau_table_set_str(vm, props, "SoundId", str_val(vm, ""));
		hw_luau_table_set_str(vm, props, "Volume", hw_luau_num(0.5));
		hw_luau_table_set_str(vm, props, "PlaybackSpeed", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "Looped", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "Playing", hw_luau_bool(0));
		hw_luau_table_set_str(vm, props, "TimeLength", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, props, "Ended", make_signal(vm));
		hw_luau_table_set_str(vm, props, "DidLoop", make_signal(vm));
		hw_luau_table_set_str(vm, props, "Play", hw_luau_cfunc_val(sound_play_fn));
		hw_luau_table_set_str(vm, props, "Stop", hw_luau_cfunc_val(sound_stop_fn));
		hw_luau_table_set_str(vm, props, "Pause", hw_luau_cfunc_val(sound_pause_fn));
		hw_luau_table_set_str(vm, props, "Resume", hw_luau_cfunc_val(sound_play_fn));
	} else if (strcmp(cls_name, "Explosion") == 0) {
		hw_luau_table_set_str(vm, props, "Position", make_vec3(vm, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, props, "BlastRadius", hw_luau_num(4.0));
		hw_luau_table_set_str(vm, props, "BlastPressure", hw_luau_num(500000.0));
		hw_luau_table_set_str(vm, props, "DestroyJointRadiusPercent", hw_luau_num(1.0));
		hw_luau_table_set_str(vm, props, "Visible", hw_luau_bool(1));
		hw_luau_table_set_str(vm, props, "Hit", make_signal(vm));
	}
	hw_luau_table_set_metatable(inst, rc->inst_mt);
	return inst;
}

// ---- Instance Methods -------------------------------------------------------------------------

static hw_luau_val find_child_recursive(hw_luau_val parent, const char *name, int depth) {
	if (depth > 32) return hw_luau_nil();
	hw_luau_val direct = hw_luau_roblox_find_child(parent, name);
	if (direct.type != HW_LUAU_NIL) return direct;
	if (parent.type != HW_LUAU_TABLE || !parent.as.t) return hw_luau_nil();
	hw_luau_val chv = hw_luau_table_get_str(parent.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return hw_luau_nil();
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		hw_luau_val found = find_child_recursive(c, name, depth + 1);
		if (found.type != HW_LUAU_NIL) return found;
	}
	return hw_luau_nil();
}

static int inst_find_first_child_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	int recursive = bool_arg(a, n, 2, 0);
	*out = recursive ? find_child_recursive(a[0], hw_luau_str_data(a[1].as.s), 0)
	                 : hw_luau_roblox_find_child(a[0], hw_luau_str_data(a[1].as.s));
	return 0;
}

static int inst_find_first_child_of_class_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *want = hw_luau_str_data(a[1].as.s);
	hw_luau_val chv = hw_luau_table_get_str(a[0].as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) {
			hw_luau_val cn = hw_luau_table_get_str(c.as.t, "ClassName");
			if (cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), want) == 0) {
				*out = c;
				return 0;
			}
		}
	}
	return 0;
}

static hw_luau_val find_which_isa(hw_luau_val parent, const char *want, int recursive, int depth) {
	if (depth > 32 || parent.type != HW_LUAU_TABLE || !parent.as.t) return hw_luau_nil();
	hw_luau_val chv = hw_luau_table_get_str(parent.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return hw_luau_nil();
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) {
			hw_luau_val cn = hw_luau_table_get_str(c.as.t, "ClassName");
			if (cn.type == HW_LUAU_STR && class_is_a(hw_luau_str_data(cn.as.s), want)) return c;
			if (recursive) {
				hw_luau_val sub = find_which_isa(c, want, 1, depth + 1);
				if (sub.type != HW_LUAU_NIL) return sub;
			}
		}
	}
	return hw_luau_nil();
}

static int inst_find_first_child_which_isa_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	*out = find_which_isa(a[0], hw_luau_str_data(a[1].as.s), bool_arg(a, n, 2, 0), 0);
	return 0;
}

static int inst_get_children_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val chv = hw_luau_table_get_str(a[0].as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_table_set_idx(vm, res, (int64_t)i, hw_luau_table_get_idx(chv.as.t, (int64_t)i));
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static void collect_descendants(hw_luau_vm *vm, hw_luau_table *node, hw_luau_table *out_list, int64_t *idx, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		hw_luau_table_set_idx(vm, out_list, (*idx)++, c);
		if (c.type == HW_LUAU_TABLE && c.as.t) collect_descendants(vm, c.as.t, out_list, idx, depth + 1);
	}
}

static int inst_get_descendants_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		int64_t idx = 1;
		collect_descendants(vm, a[0].as.t, res, &idx, 0);
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int inst_isa_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) {
		*out = hw_luau_bool(0);
		return 0;
	}
	hw_luau_val cn = hw_luau_table_get_str(a[0].as.t, "ClassName");
	const char *have = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
	*out = hw_luau_bool(class_is_a(have, hw_luau_str_data(a[1].as.s)));
	return 0;
}

static int inst_is_descendant_of_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_bool(0);
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_TABLE) return 0;
	hw_luau_table *cur = a[0].as.t;
	for (int depth = 0; depth < 64 && cur; depth++) {
		hw_luau_val pv = hw_luau_table_get_str(cur, "_parent");
		if (pv.type != HW_LUAU_TABLE || !pv.as.t) break;
		if (pv.as.t == a[1].as.t) {
			*out = hw_luau_bool(1);
			return 0;
		}
		cur = pv.as.t;
	}
	return 0;
}

static int inst_clear_all_children_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val chv = hw_luau_table_get_str(a[0].as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = len; i >= 1; i--) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) set_instance_parent(vm, c.as.t, hw_luau_nil());
	}
	return 0;
}

static int inst_destroy_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		emit_mut(rc, HW_LUAU_MUT_DESTROY, a[0], NULL, hw_luau_nil(), NULL, 0);
		set_instance_parent(vm, a[0].as.t, hw_luau_nil());
		inst_clear_all_children_fn(vm, a, 1, out);
	}
	return 0;
}

static int inst_remove_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) set_instance_parent(vm, a[0].as.t, hw_luau_nil());
	return 0;
}

static hw_luau_table *clone_instance_rec(hw_luau_vm *vm, hw_luau_table *src, int depth) {
	if (!src || depth > 16) return NULL;
	hw_luau_val arch = inst_get_prop(src, "Archivable");
	if (arch.type == HW_LUAU_BOOL && !arch.as.b) return NULL;
	hw_luau_val cn = hw_luau_table_get_str(src, "ClassName");
	hw_luau_val nm = inst_get_prop(src, "Name");
	hw_luau_table *cl = make_instance(vm, cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "Part",
	                                  nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "Part");
	if (!cl) return NULL;
	const char *props[] = {"Position",    "Size",        "CFrame",        "Color",
	                       "BrickColor",  "Anchored",    "CanCollide",    "CanTouch",
	                       "CanQuery",    "CollisionGroup", "Transparency", "Reflectance",
	                       "Material",    "Shape",       "Value",         "Text",
	                       "Health",      "MaxHealth",   "WalkSpeed",     "Velocity",
	                       "Force",       "MaxForce",    "Disabled",      "Volume",
	                       "SoundId",     "TimeLength",  "Looped",        "BlastRadius",
	                       "BlastPressure", "MaxActivationDistance", "ActionText",
	                       "ObjectText",  "HoldDuration"};
	for (size_t i = 0; i < sizeof(props) / sizeof(props[0]); i++) {
		hw_luau_val pv = inst_get_prop(src, props[i]);
		if (pv.type != HW_LUAU_NIL) inst_set_prop(vm, cl, props[i], pv);
	}
	hw_luau_val sa = hw_luau_table_get_str(src, "_attrs");
	hw_luau_val da = hw_luau_table_get_str(cl, "_attrs");
	if (sa.type == HW_LUAU_TABLE && sa.as.t && da.type == HW_LUAU_TABLE && da.as.t) {
		size_t cur = 0;
		hw_luau_val k, v;
		while (hw_luau_table_next(vm, sa.as.t, &cur, &k, &v)) {
			hw_luau_table_set(vm, da.as.t, k, v);
		}
	}
	roblox_ctx *rc = get_ctx(vm);
	if (rc && rc->tags_by_name) {
		size_t tcur = 0;
		hw_luau_val tk, tv;
		hw_luau_val src_v = hw_luau_table_val(src);
		hw_luau_val cl_v = hw_luau_table_val(cl);
		while (hw_luau_table_next(vm, rc->tags_by_name, &tcur, &tk, &tv)) {
			if (tv.type != HW_LUAU_TABLE || !tv.as.t) continue;
			size_t tlen = hw_luau_table_len(tv.as.t);
			for (size_t ti = 1; ti <= tlen; ti++) {
				hw_luau_val item = hw_luau_table_get_idx(tv.as.t, (int64_t)ti);
				if (hw_luau_val_equal(vm, item, src_v)) {
					hw_luau_table_set_idx(vm, tv.as.t, (int64_t)(tlen + 1), cl_v);
					break;
				}
			}
		}
	}
	hw_luau_val chv = hw_luau_table_get_str(src, "_children");
	if (chv.type == HW_LUAU_TABLE && chv.as.t) {
		size_t len = hw_luau_table_len(chv.as.t);
		for (size_t i = 1; i <= len; i++) {
			hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
			if (c.type == HW_LUAU_TABLE && c.as.t) {
				hw_luau_table *cc = clone_instance_rec(vm, c.as.t, depth + 1);
				if (cc) set_instance_parent(vm, cc, hw_luau_table_val(cl));
			}
		}
	}
	return cl;
}

static int inst_clone_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_table *cl = clone_instance_rec(vm, a[0].as.t, 0);
	if (!cl) return -1;
	*out = hw_luau_table_val(cl);
	return 0;
}

static int inst_set_attr_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val av = hw_luau_table_get_str(a[0].as.t, "_attrs");
	if (av.type == HW_LUAU_TABLE && av.as.t) {
		hw_luau_val prev = hw_luau_table_get(av.as.t, a[1]);
		if (hw_luau_val_equal(vm, prev, a[2])) return 0;
		hw_luau_table_set(vm, av.as.t, a[1], a[2]);
		hw_luau_val ac_sig = hw_luau_table_get_str(a[0].as.t, "_attr_changed");
		if (ac_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, ac_sig, &a[1], 1);
		hw_luau_val map_v = hw_luau_table_get_str(a[0].as.t, "_attr_sigs");
		if (map_v.type == HW_LUAU_TABLE && map_v.as.t) {
			hw_luau_val sig = hw_luau_table_get(map_v.as.t, a[1]);
			if (sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, sig, NULL, 0);
		}
	}
	return 0;
}

static int inst_get_attr_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val av = hw_luau_table_get_str(a[0].as.t, "_attrs");
	if (av.type == HW_LUAU_TABLE && av.as.t) *out = hw_luau_table_get(av.as.t, a[1]);
	return 0;
}

static int inst_get_attrs_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	if (n >= 1 && a[0].type == HW_LUAU_TABLE) {
		hw_luau_val av = hw_luau_table_get_str(a[0].as.t, "_attrs");
		if (av.type == HW_LUAU_TABLE && av.as.t) {
			size_t cur = 0;
			hw_luau_val k, v;
			while (hw_luau_table_next(vm, av.as.t, &cur, &k, &v)) {
				hw_luau_table_set(vm, res, k, v);
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int inst_get_attr_changed_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = make_signal(vm);
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val map_v = hw_luau_table_get_str(a[0].as.t, "_attr_sigs");
	if (map_v.type != HW_LUAU_TABLE || !map_v.as.t) {
		hw_luau_table *m = hw_luau_table_new(vm);
		if (!m) return 0;
		map_v = hw_luau_table_val(m);
		hw_luau_table_set_str(vm, a[0].as.t, "_attr_sigs", map_v);
	}
	hw_luau_val existing = hw_luau_table_get(map_v.as.t, a[1]);
	if (existing.type == HW_LUAU_TABLE) {
		*out = existing;
		return 0;
	}
	hw_luau_table_set(vm, map_v.as.t, a[1], *out);
	return 0;
}

static int team_get_players_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t && rc) {
		hw_luau_val pv = get_or_create_service(vm, "Players");
		if (pv.type == HW_LUAU_TABLE && pv.as.t) {
			hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
			hw_luau_val tcol = inst_get_prop(a[0].as.t, "TeamColor");
			int64_t idx = 1;
			if (chv.type == HW_LUAU_TABLE && chv.as.t) {
				size_t len = hw_luau_table_len(chv.as.t);
				for (size_t i = 1; i <= len; i++) {
					hw_luau_val pl = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
					if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
					hw_luau_val pt = inst_get_prop(pl.as.t, "Team");
					int match = (pt.type == HW_LUAU_TABLE && pt.as.t == a[0].as.t);
					if (!match && is_type(tcol, "BrickColor")) {
						hw_luau_val pc = inst_get_prop(pl.as.t, "TeamColor");
						if (is_type(pc, "BrickColor") &&
						    tbl_num(pc.as.t, "Number", -1) == tbl_num(tcol.as.t, "Number", -2)) {
							match = 1;
						}
					}
					if (match) hw_luau_table_set_idx(vm, res, idx++, pl);
				}
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int inst_get_prop_changed_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = make_signal(vm);
	return 0;
}

static int inst_get_full_name_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_TABLE) {
		*out = str_val(vm, "");
		return 0;
	}
	const char *parts[32];
	int count = 0;
	hw_luau_table *cur = a[0].as.t;
	while (cur && count < 32) {
		hw_luau_val nm = inst_get_prop(cur, "Name");
		parts[count++] = nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "Instance";
		hw_luau_val pv = hw_luau_table_get_str(cur, "_parent");
		if (pv.type != HW_LUAU_TABLE) break;
		cur = pv.as.t;
	}
	char buf[512];
	size_t off = 0;
	for (int i = count - 1; i >= 0; i--) {
		int w = snprintf(buf + off, sizeof(buf) - off, "%s%s", (i == count - 1) ? "" : ".", parts[i]);
		if (w > 0 && off + (size_t)w < sizeof(buf)) off += (size_t)w;
	}
	*out = str_val(vm, buf);
	return 0;
}

// ---- Model methods (makeJoints, breakJoints, MoveTo, PivotTo, GetPivot, PrimaryPartCFrame) ----

static hw_luau_table *model_primary_or_first_part(hw_luau_table *m) {
	hw_luau_val pp = inst_get_prop(m, "PrimaryPart");
	if (pp.type == HW_LUAU_TABLE && pp.as.t) return pp.as.t;
	hw_luau_val found = find_which_isa(hw_luau_table_val(m), "BasePart", 1, 0);
	return (found.type == HW_LUAU_TABLE) ? found.as.t : NULL;
}

static int model_make_joints_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_nil();
	return 0;
}

static int model_break_joints_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val chv = hw_luau_table_get_str(a[0].as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = len; i >= 1; i--) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) {
			hw_luau_val cn = hw_luau_table_get_str(c.as.t, "ClassName");
			const char *s = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
			if (strcmp(s, "Weld") == 0 || strcmp(s, "Snap") == 0 || strcmp(s, "Motor6D") == 0 ||
			    strcmp(s, "WeldConstraint") == 0) {
				set_instance_parent(vm, c.as.t, hw_luau_nil());
			}
		}
	}
	return 0;
}

static void translate_descendants(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *node, double dx, double dy,
                                  double dz, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val cn = hw_luau_table_get_str(node, "ClassName");
	if (cn.type == HW_LUAU_STR && class_is_a(hw_luau_str_data(cn.as.s), "BasePart")) {
		hw_luau_val pv = inst_get_prop(node, "Position");
		if (is_type(pv, "Vector3")) {
			double nx = tbl_num(pv.as.t, "X", 0.0) + dx;
			double ny = tbl_num(pv.as.t, "Y", 0.0) + dy;
			double nz = tbl_num(pv.as.t, "Z", 0.0) + dz;
			hw_luau_val np = make_vec3(vm, nx, ny, nz);
			hw_luau_val ncf = make_cframe(vm, nx, ny, nz, 0.0, 0.0, 0.0);
			inst_set_prop(vm, node, "Position", np);
			inst_set_prop(vm, node, "CFrame", ncf);
			hw_luau_val nv = hw_luau_table_val(node);
			emit_mut(rc, HW_LUAU_MUT_PROP, nv, "Position", np, NULL, 0);
			emit_mut(rc, HW_LUAU_MUT_PROP, nv, "CFrame", ncf, NULL, 0);
		}
	}
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type == HW_LUAU_TABLE && cv.as.t) {
			translate_descendants(vm, rc, cv.as.t, dx, dy, dz, depth + 1);
		}
	}
}

static void model_bb_walk(hw_luau_table *node, double minp[3], double maxp[3], int *has, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val cn = hw_luau_table_get_str(node, "ClassName");
	if (cn.type == HW_LUAU_STR && class_is_a(hw_luau_str_data(cn.as.s), "BasePart")) {
		hw_luau_val pv = inst_get_prop(node, "Position");
		hw_luau_val sv = inst_get_prop(node, "Size");
		if (is_type(pv, "Vector3") && is_type(sv, "Vector3")) {
			double bp[3] = {tbl_num(pv.as.t, "X", 0.0), tbl_num(pv.as.t, "Y", 0.0),
			                tbl_num(pv.as.t, "Z", 0.0)};
			double hs[3] = {tbl_num(sv.as.t, "X", 4.0) * 0.5, tbl_num(sv.as.t, "Y", 1.0) * 0.5,
			                tbl_num(sv.as.t, "Z", 2.0) * 0.5};
			for (int k = 0; k < 3; k++) {
				if (!*has || bp[k] - hs[k] < minp[k]) minp[k] = bp[k] - hs[k];
				if (!*has || bp[k] + hs[k] > maxp[k]) maxp[k] = bp[k] + hs[k];
			}
			*has = 1;
		}
	}
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type == HW_LUAU_TABLE && cv.as.t) model_bb_walk(cv.as.t, minp, maxp, has, depth + 1);
	}
}

static int model_get_bounding_box_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	double minp[3] = {0.0, 0.0, 0.0};
	double maxp[3] = {0.0, 0.0, 0.0};
	int has = 0;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		model_bb_walk(a[0].as.t, minp, maxp, &has, 0);
	}
	if (!has) {
		*out = make_cframe(vm, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
		return 0;
	}
	*out = make_cframe(vm, (minp[0] + maxp[0]) * 0.5, (minp[1] + maxp[1]) * 0.5,
	                   (minp[2] + maxp[2]) * 0.5, 0.0, 0.0, 0.0);
	return 0;
}

static int model_move_to_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !is_type(a[1], "Vector3")) return 0;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *p = model_primary_or_first_part(a[0].as.t);
	if (p) {
		hw_luau_val old_p = inst_get_prop(p, "Position");
		double ox = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "X", 0.0) : 0.0;
		double oy = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "Y", 0.0) : 0.0;
		double oz = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "Z", 0.0) : 0.0;
		double dx = tbl_num(a[1].as.t, "X", 0.0) - ox;
		double dy = tbl_num(a[1].as.t, "Y", 0.0) - oy;
		double dz = tbl_num(a[1].as.t, "Z", 0.0) - oz;
		translate_descendants(vm, rc, a[0].as.t, dx, dy, dz, 0);
	}
	return 0;
}

static int model_get_pivot_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val cf = inst_get_prop(a[0].as.t, "CFrame");
		if (is_type(cf, "CFrame")) {
			*out = cf;
			return 0;
		}
		hw_luau_table *p = model_primary_or_first_part(a[0].as.t);
		if (p) {
			hw_luau_val pcf = inst_get_prop(p, "CFrame");
			if (is_type(pcf, "CFrame")) {
				*out = pcf;
				return 0;
			}
		}
	}
	*out = make_cframe(vm, 0, 0, 0, 0, 0, 0);
	return 0;
}

static int model_pivot_to_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !is_type(a[1], "CFrame")) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double tx = tbl_num(a[1].as.t, "X", 0.0);
	double ty = tbl_num(a[1].as.t, "Y", 0.0);
	double tz = tbl_num(a[1].as.t, "Z", 0.0);
	hw_luau_val pos = make_vec3(vm, tx, ty, tz);
	hw_luau_val cn = hw_luau_table_get_str(a[0].as.t, "ClassName");
	if (cn.type == HW_LUAU_STR && class_is_a(hw_luau_str_data(cn.as.s), "BasePart")) {
		inst_set_prop(vm, a[0].as.t, "CFrame", a[1]);
		inst_set_prop(vm, a[0].as.t, "Position", pos);
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "Position", pos, NULL, 0);
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], "CFrame", a[1], NULL, 0);
		return 0;
	}
	inst_set_prop(vm, a[0].as.t, "WorldPivot", a[1]);
	hw_luau_table *p = model_primary_or_first_part(a[0].as.t);
	if (p) {
		hw_luau_val old_p = inst_get_prop(p, "Position");
		double ox = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "X", 0.0) : 0.0;
		double oy = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "Y", 0.0) : 0.0;
		double oz = is_type(old_p, "Vector3") ? tbl_num(old_p.as.t, "Z", 0.0) : 0.0;
		translate_descendants(vm, rc, a[0].as.t, tx - ox, ty - oy, tz - oz, 0);
	}
	return 0;
}

// ---- RemoteEvent / RemoteFunction / BindableEvent / BindableFunction --------------------------

static int remote_fire_common(hw_luau_vm *vm, const hw_luau_val *a, int n, const char *sig_field, int arg_off) {
	roblox_ctx *rc = get_ctx(vm);
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	const hw_luau_val *payload = (n > arg_off) ? (a + arg_off) : NULL;
	int payload_n = (n > arg_off) ? (n - arg_off) : 0;
	if (rc->remote_cb) {
		hw_luau_val nm = inst_get_prop(a[0].as.t, "Name");
		rc->remote_cb(rc->remote_ctx, nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "RemoteEvent", payload,
		              payload_n);
	}
	hw_luau_val sig = inst_get_prop(a[0].as.t, sig_field);
	if (sig.type == HW_LUAU_TABLE) {
		if (signal_fire(vm, sig, payload, payload_n) != HW_LUAU_OK) return -1;
	}
	return 0;
}

static int remote_fire_server_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	return remote_fire_common(vm, a, n, "OnServerEvent", 1);
}

static int remote_fire_client_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 2 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		hw_luau_val nm = inst_get_prop(a[0].as.t, "Name");
		const char *ev = nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "RemoteEvent";
		const hw_luau_val *payload = (n > 2) ? (a + 2) : NULL;
		int payload_n = (n > 2) ? (n - 2) : 0;
		emit_mut(rc, HW_LUAU_MUT_REMOTE_CLIENT, a[0], ev, a[1], payload, payload_n);
	}
	return remote_fire_common(vm, a, n, "OnClientEvent", 2);
}

static int remote_fire_all_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		roblox_ctx *rc = get_ctx(vm);
		hw_luau_val nm = inst_get_prop(a[0].as.t, "Name");
		const char *ev = nm.type == HW_LUAU_STR ? hw_luau_str_data(nm.as.s) : "RemoteEvent";
		const hw_luau_val *payload = (n > 1) ? (a + 1) : NULL;
		int payload_n = (n > 1) ? (n - 1) : 0;
		emit_mut(rc, HW_LUAU_MUT_REMOTE_ALL, a[0], ev, hw_luau_nil(), payload, payload_n);
	}
	return remote_fire_common(vm, a, n, "OnClientEvent", 1);
}

static int bindable_fire_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE) return 0;
	hw_luau_val sig = inst_get_prop(a[0].as.t, "Event");
	if (sig.type == HW_LUAU_TABLE) {
		if (signal_fire(vm, sig, n > 1 ? a + 1 : NULL, n > 1 ? n - 1 : 0) != HW_LUAU_OK) return -1;
	}
	return 0;
}

static int invoke_callback_field(hw_luau_vm *vm, const hw_luau_val *a, int n, const char *field, int arg_off,
                                 hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE) return 0;
	hw_luau_val cb = inst_get_prop(a[0].as.t, field);
	if (cb.type == HW_LUAU_FUNC || cb.type == HW_LUAU_CFUNC) {
		hw_luau_err rc = hw_luau_vm_call(vm, cb, n > arg_off ? a + arg_off : NULL, n > arg_off ? n - arg_off : 0, out);
		return rc == HW_LUAU_OK ? 0 : -1;
	}
	return 0;
}

static int bindable_invoke_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return invoke_callback_field(vm, a, n, "OnInvoke", 1, out);
}

static int remote_invoke_server_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return invoke_callback_field(vm, a, n, "OnServerInvoke", 1, out);
}

static int remote_invoke_client_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return invoke_callback_field(vm, a, n, "OnClientInvoke", 2, out);
}

// ---- Services: Debris, CollectionService, DataStoreService, HttpService, Players, etc. --------

static int debris_add_item_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || n < 2 || a[1].type != HW_LUAU_TABLE) return 0;
	double lifetime = num_arg(a, n, 2, 10.0);
	if (lifetime < 0.0) lifetime = 0.0;
	debris_item *slot = NULL;
	for (size_t i = 0; i < rc->debris_count; i++) {
		if (!rc->debris[i].active) {
			slot = &rc->debris[i];
			break;
		}
	}
	if (!slot) {
		if (rc->debris_count >= MAX_DEBRIS_ITEMS) return 0;
		if (rc->debris_count == rc->debris_cap) {
			size_t ncap = rc->debris_cap ? rc->debris_cap * 2 : 16;
			debris_item *nd = hw_luau_realloc(vm, rc->debris, rc->debris_cap * sizeof(debris_item),
			                                  ncap * sizeof(debris_item));
			if (!nd) return -1;
			rc->debris = nd;
			rc->debris_cap = ncap;
		}
		slot = &rc->debris[rc->debris_count++];
	}
	slot->inst = a[1];
	slot->remaining = lifetime;
	slot->active = 1;
	return 0;
}

hw_luau_err hw_luau_roblox_step_debris(hw_luau_vm *vm, double dt) {
	if (!vm) return HW_LUAU_ERR_INVALID;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return HW_LUAU_ERR_INVALID;
	if (dt < 0.0) dt = 0.0;
	for (size_t i = 0; i < rc->debris_count; i++) {
		if (!rc->debris[i].active) continue;
		rc->debris[i].remaining -= dt;
		if (rc->debris[i].remaining <= 1e-12) {
			hw_luau_val target = rc->debris[i].inst;
			rc->debris[i].active = 0;
			rc->debris[i].inst = hw_luau_nil();
			hw_luau_val dummy = hw_luau_nil();
			if (inst_destroy_fn(vm, &target, 1, &dummy) != 0) return hw_luau_vm_status(vm);
		}
	}
	return HW_LUAU_OK;
}

static hw_luau_val cs_get_or_create_sig(hw_luau_vm *vm, hw_luau_table *map, const char *tag) {
	if (!vm || !map || !tag) return hw_luau_nil();
	hw_luau_val existing = hw_luau_table_get_str(map, tag);
	if (existing.type == HW_LUAU_TABLE && existing.as.t) return existing;
	hw_luau_val sig = make_signal(vm);
	hw_luau_table_set_str(vm, map, tag, sig);
	return sig;
}

static int cs_get_inst_added_sig_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = (rc && rc->tag_added_sigs && n >= 2 && a[1].type == HW_LUAU_STR)
	           ? cs_get_or_create_sig(vm, rc->tag_added_sigs, hw_luau_str_data(a[1].as.s))
	           : make_signal(vm);
	return 0;
}

static int cs_get_inst_removed_sig_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = (rc && rc->tag_removed_sigs && n >= 2 && a[1].type == HW_LUAU_STR)
	           ? cs_get_or_create_sig(vm, rc->tag_removed_sigs, hw_luau_str_data(a[1].as.s))
	           : make_signal(vm);
	return 0;
}

static int cs_add_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 3 || a[1].type != HW_LUAU_TABLE || a[2].type != HW_LUAU_STR) return 0;
	const char *tag = hw_luau_str_data(a[2].as.s);
	hw_luau_val listv = hw_luau_table_get_str(rc->tags_by_name, tag);
	hw_luau_table *list = (listv.type == HW_LUAU_TABLE) ? listv.as.t : hw_luau_table_new(vm);
	if (listv.type != HW_LUAU_TABLE) hw_luau_table_set_str(vm, rc->tags_by_name, tag, hw_luau_table_val(list));
	size_t len = hw_luau_table_len(list);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cur = hw_luau_table_get_idx(list, (int64_t)i);
		if (cur.type == HW_LUAU_TABLE && cur.as.t == a[1].as.t) return 0;
	}
	hw_luau_table_set_idx(vm, list, (int64_t)(len + 1), a[1]);
	if (rc->tag_added_sigs) {
		hw_luau_val sig = hw_luau_table_get_str(rc->tag_added_sigs, tag);
		if (sig.type == HW_LUAU_TABLE && sig.as.t) (void)signal_fire(vm, sig, &a[1], 1);
	}
	return 0;
}

static int cs_remove_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 3 || a[1].type != HW_LUAU_TABLE || a[2].type != HW_LUAU_STR) return 0;
	const char *tag = hw_luau_str_data(a[2].as.s);
	hw_luau_val listv = hw_luau_table_get_str(rc->tags_by_name, tag);
	if (listv.type != HW_LUAU_TABLE) return 0;
	size_t len = hw_luau_table_len(listv.as.t);
	int removed = 0;
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cur = hw_luau_table_get_idx(listv.as.t, (int64_t)i);
		if (cur.type == HW_LUAU_TABLE && cur.as.t == a[1].as.t) {
			for (size_t j = i; j < len; j++) {
				hw_luau_table_set_idx(vm, listv.as.t, (int64_t)j, hw_luau_table_get_idx(listv.as.t, (int64_t)(j + 1)));
			}
			hw_luau_table_set_idx(vm, listv.as.t, (int64_t)len, hw_luau_nil());
			removed = 1;
			break;
		}
	}
	if (removed && rc->tag_removed_sigs) {
		hw_luau_val sig = hw_luau_table_get_str(rc->tag_removed_sigs, tag);
		if (sig.type == HW_LUAU_TABLE && sig.as.t) (void)signal_fire(vm, sig, &a[1], 1);
	}
	return 0;
}

static int cs_has_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_bool(0);
	if (n < 3 || a[1].type != HW_LUAU_TABLE || a[2].type != HW_LUAU_STR) return 0;
	hw_luau_val listv = hw_luau_table_get_str(rc->tags_by_name, hw_luau_str_data(a[2].as.s));
	if (listv.type != HW_LUAU_TABLE) return 0;
	size_t len = hw_luau_table_len(listv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cur = hw_luau_table_get_idx(listv.as.t, (int64_t)i);
		if (cur.type == HW_LUAU_TABLE && cur.as.t == a[1].as.t) {
			*out = hw_luau_bool(1);
			return 0;
		}
	}
	return 0;
}

static int cs_get_tags_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	if (n >= 2 && a[1].type == HW_LUAU_TABLE && a[1].as.t && rc && rc->tags_by_name) {
		size_t cur = 0;
		hw_luau_val k, listv;
		int64_t idx = 1;
		while (hw_luau_table_next(vm, rc->tags_by_name, &cur, &k, &listv)) {
			if (k.type != HW_LUAU_STR || listv.type != HW_LUAU_TABLE || !listv.as.t) continue;
			size_t len = hw_luau_table_len(listv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val item = hw_luau_table_get_idx(listv.as.t, (int64_t)i);
				if (item.type == HW_LUAU_TABLE && item.as.t == a[1].as.t) {
					hw_luau_table_set_idx(vm, res, idx++, k);
					break;
				}
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int inst_add_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_val args[3] = {hw_luau_nil(), a[0], a[1]};
	return cs_add_tag_fn(vm, args, 3, out);
}

static int inst_remove_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_val args[3] = {hw_luau_nil(), a[0], a[1]};
	return cs_remove_tag_fn(vm, args, 3, out);
}

static int inst_has_tag_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2) {
		*out = hw_luau_bool(0);
		return 0;
	}
	hw_luau_val args[3] = {hw_luau_nil(), a[0], a[1]};
	return cs_has_tag_fn(vm, args, 3, out);
}

static int inst_get_tags_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1) {
		*out = hw_luau_table_val(hw_luau_table_new(vm));
		return 0;
	}
	hw_luau_val args[2] = {hw_luau_nil(), a[0]};
	return cs_get_tags_fn(vm, args, 2, out);
}

static void badge_disk_path(uint64_t user_id, char *out, size_t cap) {
	snprintf(out, cap, "/tmp/holywisp-badges/%" PRIu64 ".json", user_id);
}

static void badge_load_user_from_disk(hw_luau_vm *vm, roblox_ctx *rc, uint64_t user_id);
static void badge_save_user_to_disk(hw_luau_vm *vm, roblox_ctx *rc, uint64_t user_id);

static int badge_award_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	if (rc && rc->awarded_badges && n >= 3) {
		uint64_t uid = (uint64_t)num_arg(a, n, 1, 0.0);
		uint64_t bid = (uint64_t)num_arg(a, n, 2, 0.0);
		badge_load_user_from_disk(vm, rc, uid);
		char key[64];
		snprintf(key, sizeof(key), "%" PRIu64 ":%" PRIu64, uid, bid);
		hw_luau_table_set_str(vm, rc->awarded_badges, key, hw_luau_bool(1));
		badge_save_user_to_disk(vm, rc, uid);
	}
	*out = hw_luau_bool(1);
	return 0;
}

static int badge_has_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_bool(0);
	if (rc && rc->awarded_badges && n >= 3) {
		uint64_t uid = (uint64_t)num_arg(a, n, 1, 0.0);
		uint64_t bid = (uint64_t)num_arg(a, n, 2, 0.0);
		char key[64];
		snprintf(key, sizeof(key), "%" PRIu64 ":%" PRIu64, uid, bid);
		hw_luau_val v = hw_luau_table_get_str(rc->awarded_badges, key);
		if (!hw_luau_val_truthy(v)) {
			badge_load_user_from_disk(vm, rc, uid);
			v = hw_luau_table_get_str(rc->awarded_badges, key);
		}
		if (hw_luau_val_truthy(v)) *out = hw_luau_bool(1);
	}
	return 0;
}

static int mp_user_owns_pass_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_bool(0);
	if (rc && rc->owned_passes && n >= 3) {
		char key[64];
		snprintf(key, sizeof(key), "%.0f:%.0f", num_arg(a, n, 1, 0.0), num_arg(a, n, 2, 0.0));
		hw_luau_val v = hw_luau_table_get_str(rc->owned_passes, key);
		if (hw_luau_val_truthy(v)) *out = hw_luau_bool(1);
	}
	return 0;
}

static int mp_prompt_gamepass_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || n < 3 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	double pass_id = num_arg(a, n, 2, 0.0);
	if (rc->owned_passes && a[1].type == HW_LUAU_TABLE && a[1].as.t) {
		hw_luau_val uid_v = inst_get_prop(a[1].as.t, "UserId");
		if (uid_v.type == HW_LUAU_NUM) {
			char key[64];
			snprintf(key, sizeof(key), "%.0f:%.0f", uid_v.as.n, pass_id);
			hw_luau_table_set_str(vm, rc->owned_passes, key, hw_luau_bool(1));
		}
	}
	hw_luau_val sig = inst_get_prop(a[0].as.t, "PromptGamePassPurchaseFinished");
	if (sig.type == HW_LUAU_TABLE) {
		hw_luau_val args[3] = {a[1], hw_luau_num(pass_id), hw_luau_bool(1)};
		(void)signal_fire(vm, sig, args, 3);
	}
	return 0;
}

static int teleport_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || n < 2) return 0;
	double place_id = num_arg(a, n, 1, 0.0);
	hw_luau_val target = (n >= 3) ? a[2] : hw_luau_nil();
	emit_mut(rc, HW_LUAU_MUT_PROP, target, "teleport_place", hw_luau_num(place_id), NULL, 0);
	return 0;
}

static int teleport_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || n < 3) return 0;
	double place_id = num_arg(a, n, 1, 0.0);
	if (a[2].type == HW_LUAU_TABLE && a[2].as.t) {
		size_t len = hw_luau_table_len(a[2].as.t);
		if (len > 0) {
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val pl = hw_luau_table_get_idx(a[2].as.t, (int64_t)i);
				emit_mut(rc, HW_LUAU_MUT_PROP, pl, "teleport_place", hw_luau_num(place_id), NULL, 0);
			}
			return 0;
		}
	}
	emit_mut(rc, HW_LUAU_MUT_PROP, a[2], "teleport_place", hw_luau_num(place_id), NULL, 0);
	return 0;
}

static int cs_get_tagged_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (n >= 2 && a[1].type == HW_LUAU_STR) {
		hw_luau_val listv = hw_luau_table_get_str(rc->tags_by_name, hw_luau_str_data(a[1].as.s));
		if (listv.type == HW_LUAU_TABLE) {
			size_t len = hw_luau_table_len(listv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_table_set_idx(vm, res, (int64_t)i, hw_luau_table_get_idx(listv.as.t, (int64_t)i));
			}
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static void ds_save_to_disk(hw_luau_vm *vm, hw_luau_table *ds);
static void ds_load_from_disk(hw_luau_vm *vm, const char *path, hw_luau_table *data);

static int ds_sanitize_name(const char *src, char *out, size_t cap) {
	if (!src || !out || cap < 2) return 0;
	size_t w = 0;
	for (size_t i = 0; src[i] && w + 1 < cap; i++) {
		unsigned char c = (unsigned char)src[i];
		if (isalnum(c) || c == '_' || c == '-')
			out[w++] = (char)c;
		else
			out[w++] = '_';
	}
	if (w == 0) {
		out[w++] = 'g';
	}
	out[w] = '\0';
	return 1;
}

static void ds_build_path(roblox_ctx *rc, const char *name, const char *scope, char *dir_out, size_t dir_cap,
                          char *path_out, size_t path_cap) {
	char sname[96], sscope[64];
	ds_sanitize_name(name && name[0] ? name : "global", sname, sizeof(sname));
	ds_sanitize_name(scope && scope[0] ? scope : "global", sscope, sizeof(sscope));
	snprintf(dir_out, dir_cap, "/tmp/holywisp-datastores/%" PRIu64, rc ? rc->place_id : (uint64_t)0);
	if (strcmp(sscope, "global") == 0) {
		snprintf(path_out, path_cap, "%s/%s.json", dir_out, sname);
	} else {
		snprintf(path_out, path_cap, "%s/%s__%s.json", dir_out, sname, sscope);
	}
}

static int ds_get_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
	if (data.type == HW_LUAU_TABLE) *out = hw_luau_table_get(data.as.t, a[1]);
	return 0;
}

static int ds_set_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
	if (data.type == HW_LUAU_TABLE) {
		hw_luau_table_set(vm, data.as.t, a[1], a[2]);
		ds_save_to_disk(vm, a[0].as.t);
	}
	return 0;
}

static int ds_remove_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
	if (data.type == HW_LUAU_TABLE) {
		*out = hw_luau_table_get(data.as.t, a[1]);
		hw_luau_table_set(vm, data.as.t, a[1], hw_luau_nil());
		ds_save_to_disk(vm, a[0].as.t);
	}
	return 0;
}

static int ds_increment_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_num(0.0);
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	double delta = num_arg(a, n, 2, 1.0);
	hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
	if (data.type == HW_LUAU_TABLE) {
		hw_luau_val cur = hw_luau_table_get(data.as.t, a[1]);
		double nv = (cur.type == HW_LUAU_NUM ? cur.as.n : 0.0) + delta;
		hw_luau_table_set(vm, data.as.t, a[1], hw_luau_num(nv));
		ds_save_to_disk(vm, a[0].as.t);
		*out = hw_luau_num(nv);
	}
	return 0;
}

static int ds_update_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
	if (data.type == HW_LUAU_TABLE) {
		hw_luau_val cur = hw_luau_table_get(data.as.t, a[1]);
		hw_luau_val nv = hw_luau_nil();
		if (hw_luau_vm_call(vm, a[2], &cur, 1, &nv) != HW_LUAU_OK) return -1;
		if (nv.type != HW_LUAU_NIL) {
			hw_luau_table_set(vm, data.as.t, a[1], nv);
			ds_save_to_disk(vm, a[0].as.t);
		}
		*out = nv;
	}
	return 0;
}

static int dss_get_datastore_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *name = str_arg(a, n, 1, "global");
	const char *scope = str_arg(a, n, 2, "global");
	char key[256];
	snprintf(key, sizeof(key), "%s::%s", name, scope);
	hw_luau_val existing = hw_luau_table_get_str(rc->datastores, key);
	if (existing.type == HW_LUAU_TABLE) {
		*out = existing;
		return 0;
	}
	hw_luau_table *ds = hw_luau_table_new(vm);
	hw_luau_table *data = hw_luau_table_new(vm);
	char dir[256], path[512];
	ds_build_path(rc, name, scope, dir, sizeof(dir), path, sizeof(path));
	ds_load_from_disk(vm, path, data);
	hw_luau_table_set_str(vm, ds, "Name", str_val(vm, name));
	hw_luau_table_set_str(vm, ds, "_dir", str_val(vm, dir));
	hw_luau_table_set_str(vm, ds, "_path", str_val(vm, path));
	hw_luau_table_set_str(vm, ds, "_data", hw_luau_table_val(data));
	hw_luau_table_set_metatable(ds, rc->datastore_mt);
	hw_luau_table_set_str(vm, rc->datastores, key, hw_luau_table_val(ds));
	*out = hw_luau_table_val(ds);
	return 0;
}

// ---- OrderedDataStore -------------------------------------------------------------------------

typedef struct ods_entry {
	const char *key;
	double value;
} ods_entry;

static int ods_cmp_asc(const void *a, const void *b) {
	const ods_entry *ea = (const ods_entry *)a;
	const ods_entry *eb = (const ods_entry *)b;
	if (ea->value < eb->value) return -1;
	if (ea->value > eb->value) return 1;
	return strcmp(ea->key, eb->key);
}

static int ods_cmp_desc(const void *a, const void *b) {
	const ods_entry *ea = (const ods_entry *)a;
	const ods_entry *eb = (const ods_entry *)b;
	if (ea->value > eb->value) return -1;
	if (ea->value < eb->value) return 1;
	return strcmp(ea->key, eb->key);
}

static int ds_pages_get_current_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *page = hw_luau_table_new(vm);
	*out = hw_luau_table_val(page);
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val items_v = hw_luau_table_get_str(a[0].as.t, "_items");
	if (items_v.type != HW_LUAU_TABLE || !items_v.as.t) return 0;
	int psize = (int)tbl_num(a[0].as.t, "_page_size", 50.0);
	int pidx = (int)tbl_num(a[0].as.t, "_page_idx", 1.0);
	if (psize < 1) psize = 1;
	if (pidx < 1) pidx = 1;
	int total = (int)hw_luau_table_len(items_v.as.t);
	int start = (pidx - 1) * psize + 1;
	int end = start + psize - 1;
	if (end > total) end = total;
	int64_t oi = 1;
	for (int i = start; i <= end; i++) {
		hw_luau_table_set_idx(vm, page, oi++, hw_luau_table_get_idx(items_v.as.t, (int64_t)i));
	}
	return 0;
}

static int ds_pages_advance_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val items_v = hw_luau_table_get_str(a[0].as.t, "_items");
	if (items_v.type != HW_LUAU_TABLE || !items_v.as.t) return 0;
	int total = (int)hw_luau_table_len(items_v.as.t);
	int psize = (int)tbl_num(a[0].as.t, "_page_size", 50.0);
	int pidx = (int)tbl_num(a[0].as.t, "_page_idx", 1.0);
	if (psize < 1) psize = 1;
	if (pidx * psize < total) {
		pidx++;
		hw_luau_table_set_str(vm, a[0].as.t, "_page_idx", hw_luau_num((double)pidx));
	}
	hw_luau_table_set_str(vm, a[0].as.t, "IsFinished", hw_luau_bool(pidx * psize >= total));
	return 0;
}

static int ods_get_sorted_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	int asc = bool_arg(a, n, 1, 1);
	int psize = (int)num_arg(a, n, 2, 50.0);
	if (psize < 1) psize = 1;
	int has_min = (n >= 4 && a[3].type == HW_LUAU_NUM);
	int has_max = (n >= 5 && a[4].type == HW_LUAU_NUM);
	double min_v = has_min ? a[3].as.n : 0.0;
	double max_v = has_max ? a[4].as.n : 0.0;

	hw_luau_table *items = hw_luau_table_new(vm);
	ods_entry entries[1024];
	int count = 0;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
		if (data.type == HW_LUAU_TABLE && data.as.t) {
			size_t cur = 0;
			hw_luau_val k, v;
			while (count < 1024 && hw_luau_table_next(vm, data.as.t, &cur, &k, &v)) {
				if (k.type != HW_LUAU_STR || v.type != HW_LUAU_NUM) continue;
				if (has_min && v.as.n < min_v) continue;
				if (has_max && v.as.n > max_v) continue;
				entries[count].key = hw_luau_str_data(k.as.s);
				entries[count].value = v.as.n;
				count++;
			}
		}
	}
	if (count > 1) qsort(entries, (size_t)count, sizeof(ods_entry), asc ? ods_cmp_asc : ods_cmp_desc);
	for (int i = 0; i < count; i++) {
		hw_luau_table *row = hw_luau_table_new(vm);
		hw_luau_table_set_str(vm, row, "key", str_val(vm, entries[i].key));
		hw_luau_table_set_str(vm, row, "value", hw_luau_num(entries[i].value));
		hw_luau_table_set_idx(vm, items, (int64_t)(i + 1), hw_luau_table_val(row));
	}
	hw_luau_table *pages = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, pages, "_items", hw_luau_table_val(items));
	hw_luau_table_set_str(vm, pages, "_page_size", hw_luau_num((double)psize));
	hw_luau_table_set_str(vm, pages, "_page_idx", hw_luau_num(1.0));
	hw_luau_table_set_str(vm, pages, "IsFinished", hw_luau_bool(count <= psize));
	hw_luau_table_set_str(vm, pages, "GetCurrentPage", hw_luau_cfunc_val(ds_pages_get_current_fn));
	hw_luau_table_set_str(vm, pages, "AdvanceToNextPageAsync", hw_luau_cfunc_val(ds_pages_advance_fn));
	*out = hw_luau_table_val(pages);
	return 0;
}

static int dss_get_ordered_datastore_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *name = str_arg(a, n, 1, "global");
	const char *scope = str_arg(a, n, 2, "global");
	char oname[200];
	snprintf(oname, sizeof(oname), "ordered_%s", name);
	char key[256];
	snprintf(key, sizeof(key), "%s::%s", oname, scope);
	hw_luau_val existing = hw_luau_table_get_str(rc->datastores, key);
	if (existing.type == HW_LUAU_TABLE) {
		*out = existing;
		return 0;
	}
	hw_luau_table *ds = hw_luau_table_new(vm);
	hw_luau_table *data = hw_luau_table_new(vm);
	char dir[256], path[512];
	ds_build_path(rc, oname, scope, dir, sizeof(dir), path, sizeof(path));
	ds_load_from_disk(vm, path, data);
	hw_luau_table_set_str(vm, ds, "Name", str_val(vm, name));
	hw_luau_table_set_str(vm, ds, "_dir", str_val(vm, dir));
	hw_luau_table_set_str(vm, ds, "_path", str_val(vm, path));
	hw_luau_table_set_str(vm, ds, "_data", hw_luau_table_val(data));
	hw_luau_table_set_str(vm, ds, "GetSortedAsync", hw_luau_cfunc_val(ods_get_sorted_async_fn));
	hw_luau_table_set_metatable(ds, rc->datastore_mt);
	hw_luau_table_set_str(vm, rc->datastores, key, hw_luau_table_val(ds));
	*out = hw_luau_table_val(ds);
	return 0;
}

static int dss_list_datastores_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *prefix = (n >= 2 && a[1].type == HW_LUAU_STR) ? hw_luau_str_data(a[1].as.s) : "";
	size_t plen = strlen(prefix);
	hw_luau_table *items = hw_luau_table_new(vm);
	hw_luau_table *seen = hw_luau_table_new(vm);
	int64_t idx = 1;
	if (rc && rc->datastores) {
		size_t cur = 0;
		hw_luau_val k, v;
		while (hw_luau_table_next(vm, rc->datastores, &cur, &k, &v)) {
			if (v.type != HW_LUAU_TABLE || !v.as.t) continue;
			hw_luau_val nm = hw_luau_table_get_str(v.as.t, "Name");
			if (nm.type != HW_LUAU_STR) continue;
			const char *ns = hw_luau_str_data(nm.as.s);
			if (plen > 0 && strncmp(ns, prefix, plen) != 0) continue;
			if (hw_luau_table_get_str(seen, ns).type != HW_LUAU_NIL) continue;
			hw_luau_table_set_str(vm, seen, ns, hw_luau_bool(1));
			hw_luau_table *row = hw_luau_table_new(vm);
			hw_luau_table_set_str(vm, row, "Name", nm);
			hw_luau_table_set_idx(vm, items, idx++, hw_luau_table_val(row));
		}
	}
	if (rc) {
		char dir[256];
		snprintf(dir, sizeof(dir), "/tmp/holywisp-datastores/%" PRIu64, rc->place_id);
		DIR *d = opendir(dir);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d)) != NULL) {
				size_t dlen = strlen(de->d_name);
				if (dlen <= 5 || strcmp(de->d_name + dlen - 5, ".json") != 0) continue;
				char name_buf[256];
				size_t clen = dlen - 5;
				if (clen >= sizeof(name_buf)) clen = sizeof(name_buf) - 1;
				memcpy(name_buf, de->d_name, clen);
				name_buf[clen] = '\0';
				if (plen > 0 && strncmp(name_buf, prefix, plen) != 0) continue;
				if (hw_luau_table_get_str(seen, name_buf).type != HW_LUAU_NIL) continue;
				hw_luau_table_set_str(vm, seen, name_buf, hw_luau_bool(1));
				hw_luau_table *row = hw_luau_table_new(vm);
				hw_luau_table_set_str(vm, row, "Name", str_val(vm, name_buf));
				hw_luau_table_set_idx(vm, items, idx++, hw_luau_table_val(row));
			}
			closedir(d);
		}
	}
	hw_luau_table *pages = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, pages, "_items", hw_luau_table_val(items));
	hw_luau_table_set_str(vm, pages, "_page_size", hw_luau_num(50.0));
	hw_luau_table_set_str(vm, pages, "_page_idx", hw_luau_num(1.0));
	hw_luau_table_set_str(vm, pages, "IsFinished", hw_luau_bool(idx - 1 <= 50));
	hw_luau_table_set_str(vm, pages, "GetCurrentPage", hw_luau_cfunc_val(ds_pages_get_current_fn));
	hw_luau_table_set_str(vm, pages, "AdvanceToNextPageAsync", hw_luau_cfunc_val(ds_pages_advance_fn));
	*out = hw_luau_table_val(pages);
	return 0;
}

static int ds_list_keys_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *prefix = (n >= 2 && a[1].type == HW_LUAU_STR) ? hw_luau_str_data(a[1].as.s) : "";
	size_t plen = strlen(prefix);
	hw_luau_table *items = hw_luau_table_new(vm);
	int64_t idx = 1;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val data = hw_luau_table_get_str(a[0].as.t, "_data");
		if (data.type == HW_LUAU_TABLE && data.as.t) {
			size_t cur = 0;
			hw_luau_val k, v;
			while (hw_luau_table_next(vm, data.as.t, &cur, &k, &v)) {
				if (k.type != HW_LUAU_STR) continue;
				const char *ks = hw_luau_str_data(k.as.s);
				if (plen > 0 && strncmp(ks, prefix, plen) != 0) continue;
				hw_luau_table *row = hw_luau_table_new(vm);
				hw_luau_table_set_str(vm, row, "KeyName", k);
				hw_luau_table_set_idx(vm, items, idx++, hw_luau_table_val(row));
			}
		}
	}
	hw_luau_table *pages = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, pages, "_items", hw_luau_table_val(items));
	hw_luau_table_set_str(vm, pages, "_page_size", hw_luau_num(50.0));
	hw_luau_table_set_str(vm, pages, "_page_idx", hw_luau_num(1.0));
	hw_luau_table_set_str(vm, pages, "IsFinished", hw_luau_bool(idx - 1 <= 50));
	hw_luau_table_set_str(vm, pages, "GetCurrentPage", hw_luau_cfunc_val(ds_pages_get_current_fn));
	hw_luau_table_set_str(vm, pages, "AdvanceToNextPageAsync", hw_luau_cfunc_val(ds_pages_advance_fn));
	*out = hw_luau_table_val(pages);
	return 0;
}

// ---- MemoryStoreService -----------------------------------------------------------------------

static int mem_map_set_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double exp = num_arg(a, n, 3, 3600.0);
	if (exp <= 0.0) exp = 3600.0;
	hw_luau_val entries = hw_luau_table_get_str(a[0].as.t, "_entries");
	if (entries.type != HW_LUAU_TABLE || !entries.as.t) return 0;
	hw_luau_table *e = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, e, "value", a[2]);
	hw_luau_table_set_str(vm, e, "expires_at", hw_luau_num((rc ? rc->sim_time : 0.0) + exp));
	hw_luau_table_set(vm, entries.as.t, a[1], hw_luau_table_val(e));
	return 0;
}

static int mem_map_get_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_val entries = hw_luau_table_get_str(a[0].as.t, "_entries");
	if (entries.type != HW_LUAU_TABLE || !entries.as.t) return 0;
	hw_luau_val e = hw_luau_table_get(entries.as.t, a[1]);
	if (e.type != HW_LUAU_TABLE || !e.as.t) return 0;
	double exp_at = tbl_num(e.as.t, "expires_at", 0.0);
	if (rc && rc->sim_time >= exp_at) {
		hw_luau_table_set(vm, entries.as.t, a[1], hw_luau_nil());
		return 0;
	}
	*out = hw_luau_table_get_str(e.as.t, "value");
	return 0;
}

static int mem_map_remove_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	hw_luau_val entries = hw_luau_table_get_str(a[0].as.t, "_entries");
	if (entries.type == HW_LUAU_TABLE && entries.as.t) {
		hw_luau_table_set(vm, entries.as.t, a[1], hw_luau_nil());
	}
	return 0;
}

typedef struct mem_range_item {
	const char *key;
	hw_luau_val val;
} mem_range_item;

static int mem_cmp_key_asc(const void *a, const void *b) {
	return strcmp(((const mem_range_item *)a)->key, ((const mem_range_item *)b)->key);
}

static int mem_cmp_key_desc(const void *a, const void *b) {
	return strcmp(((const mem_range_item *)b)->key, ((const mem_range_item *)a)->key);
}

static int mem_map_get_range_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	*out = hw_luau_table_val(res);
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double now = rc ? rc->sim_time : 0.0;
	int desc = 0;
	if (n >= 2 && a[1].type == HW_LUAU_TABLE && a[1].as.t) {
		hw_luau_val nm = hw_luau_table_get_str(a[1].as.t, "Name");
		if (nm.type == HW_LUAU_STR && strcmp(hw_luau_str_data(nm.as.s), "Descending") == 0) desc = 1;
	} else if (n >= 2 && a[1].type == HW_LUAU_NUM && a[1].as.n == 1.0) {
		desc = 1;
	}
	int max_cnt = (int)num_arg(a, n, 2, 100.0);
	if (max_cnt < 1) max_cnt = 1;

	hw_luau_val entries = hw_luau_table_get_str(a[0].as.t, "_entries");
	if (entries.type != HW_LUAU_TABLE || !entries.as.t) return 0;
	mem_range_item items[512];
	int count = 0;
	size_t cur = 0;
	hw_luau_val k, v;
	while (count < 512 && hw_luau_table_next(vm, entries.as.t, &cur, &k, &v)) {
		if (k.type != HW_LUAU_STR || v.type != HW_LUAU_TABLE || !v.as.t) continue;
		if (now >= tbl_num(v.as.t, "expires_at", 0.0)) continue;
		items[count].key = hw_luau_str_data(k.as.s);
		items[count].val = hw_luau_table_get_str(v.as.t, "value");
		count++;
	}
	if (count > 1) qsort(items, (size_t)count, sizeof(mem_range_item), desc ? mem_cmp_key_desc : mem_cmp_key_asc);
	if (count > max_cnt) count = max_cnt;
	for (int i = 0; i < count; i++) {
		hw_luau_table *row = hw_luau_table_new(vm);
		hw_luau_table_set_str(vm, row, "key", str_val(vm, items[i].key));
		hw_luau_table_set_str(vm, row, "value", items[i].val);
		hw_luau_table_set_idx(vm, res, (int64_t)(i + 1), hw_luau_table_val(row));
	}
	return 0;
}

static int mss_get_sorted_map_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *name = str_arg(a, n, 1, "default");
	if (!rc->mem_maps) rc->mem_maps = hw_luau_table_new(vm);
	hw_luau_val ex = hw_luau_table_get_str(rc->mem_maps, name);
	if (ex.type == HW_LUAU_TABLE) {
		*out = ex;
		return 0;
	}
	hw_luau_table *m = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, m, "_entries", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, m, "SetAsync", hw_luau_cfunc_val(mem_map_set_fn));
	hw_luau_table_set_str(vm, m, "GetAsync", hw_luau_cfunc_val(mem_map_get_fn));
	hw_luau_table_set_str(vm, m, "RemoveAsync", hw_luau_cfunc_val(mem_map_remove_fn));
	hw_luau_table_set_str(vm, m, "GetRangeAsync", hw_luau_cfunc_val(mem_map_get_range_fn));
	hw_luau_table_set_str(vm, rc->mem_maps, name, hw_luau_table_val(m));
	*out = hw_luau_table_val(m);
	return 0;
}

static int mem_q_add_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double exp = num_arg(a, n, 2, 3600.0);
	if (exp <= 0.0) exp = 3600.0;
	hw_luau_val iv = hw_luau_table_get_str(a[0].as.t, "_items");
	if (iv.type != HW_LUAU_TABLE || !iv.as.t) return 0;
	char id_buf[32];
	snprintf(id_buf, sizeof(id_buf), "q%" PRIu64, ++rc->mem_queue_seq);
	hw_luau_table *item = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, item, "id", str_val(vm, id_buf));
	hw_luau_table_set_str(vm, item, "value", a[1]);
	hw_luau_table_set_str(vm, item, "expires_at", hw_luau_num(rc->sim_time + exp));
	size_t len = hw_luau_table_len(iv.as.t);
	hw_luau_table_set_idx(vm, iv.as.t, (int64_t)(len + 1), hw_luau_table_val(item));
	*out = str_val(vm, id_buf);
	return 0;
}

static int mem_q_read_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *res = hw_luau_table_new(vm);
	*out = hw_luau_table_val(res);
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	double now = rc ? rc->sim_time : 0.0;
	int want = (int)num_arg(a, n, 1, 1.0);
	if (want < 1) want = 1;
	hw_luau_val iv = hw_luau_table_get_str(a[0].as.t, "_items");
	if (iv.type != HW_LUAU_TABLE || !iv.as.t) return 0;
	size_t len = hw_luau_table_len(iv.as.t);
	int64_t oi = 1;
	for (size_t i = 1; i <= len && oi <= (int64_t)want; i++) {
		hw_luau_val item = hw_luau_table_get_idx(iv.as.t, (int64_t)i);
		if (item.type != HW_LUAU_TABLE || !item.as.t) continue;
		if (now >= tbl_num(item.as.t, "expires_at", 0.0)) continue;
		hw_luau_table_set_idx(vm, res, oi++, hw_luau_table_get_str(item.as.t, "value"));
	}
	return 0;
}

static int mem_q_remove_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_STR) return 0;
	const char *want_id = hw_luau_str_data(a[1].as.s);
	hw_luau_val iv = hw_luau_table_get_str(a[0].as.t, "_items");
	if (iv.type != HW_LUAU_TABLE || !iv.as.t) return 0;
	hw_luau_table *kept = hw_luau_table_new(vm);
	size_t len = hw_luau_table_len(iv.as.t);
	int64_t ki = 1;
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val item = hw_luau_table_get_idx(iv.as.t, (int64_t)i);
		if (item.type != HW_LUAU_TABLE || !item.as.t) continue;
		hw_luau_val id_v = hw_luau_table_get_str(item.as.t, "id");
		if (id_v.type == HW_LUAU_STR && strcmp(hw_luau_str_data(id_v.as.s), want_id) == 0) continue;
		hw_luau_table_set_idx(vm, kept, ki++, item);
	}
	hw_luau_table_set_str(vm, a[0].as.t, "_items", hw_luau_table_val(kept));
	return 0;
}

static int mss_get_queue_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *name = str_arg(a, n, 1, "default");
	if (!rc->mem_queues) rc->mem_queues = hw_luau_table_new(vm);
	hw_luau_val ex = hw_luau_table_get_str(rc->mem_queues, name);
	if (ex.type == HW_LUAU_TABLE) {
		*out = ex;
		return 0;
	}
	hw_luau_table *q = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, q, "_items", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, q, "AddAsync", hw_luau_cfunc_val(mem_q_add_fn));
	hw_luau_table_set_str(vm, q, "ReadAsync", hw_luau_cfunc_val(mem_q_read_fn));
	hw_luau_table_set_str(vm, q, "RemoveAsync", hw_luau_cfunc_val(mem_q_remove_fn));
	hw_luau_table_set_str(vm, rc->mem_queues, name, hw_luau_table_val(q));
	*out = hw_luau_table_val(q);
	return 0;
}

// ---- PhysicsService CollisionGroups -----------------------------------------------------------

static int ps_find_group(const roblox_ctx *rc, const char *name) {
	if (!rc || !name) return -1;
	for (int i = 0; i < rc->col_group_count; i++) {
		if (strcmp(rc->col_groups[i], name) == 0) return i;
	}
	return -1;
}

static int ps_register_group_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 2 || a[1].type != HW_LUAU_STR) return 0;
	const char *name = hw_luau_str_data(a[1].as.s);
	if (ps_find_group(rc, name) >= 0 || rc->col_group_count >= 32) return 0;
	int idx = rc->col_group_count++;
	snprintf(rc->col_groups[idx], sizeof(rc->col_groups[idx]), "%s", name);
	for (int j = 0; j < 32; j++) {
		rc->col_matrix[idx][j] = 1;
		rc->col_matrix[j][idx] = 1;
	}
	return 0;
}

static int ps_unregister_group_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 2 || a[1].type != HW_LUAU_STR) return 0;
	const char *name = hw_luau_str_data(a[1].as.s);
	if (strcmp(name, "Default") == 0) return 0;
	int idx = ps_find_group(rc, name);
	if (idx < 0) return 0;
	int last = --rc->col_group_count;
	if (idx != last) {
		memcpy(rc->col_groups[idx], rc->col_groups[last], sizeof(rc->col_groups[idx]));
		for (int j = 0; j < 32; j++) {
			rc->col_matrix[idx][j] = rc->col_matrix[last][j];
			rc->col_matrix[j][idx] = rc->col_matrix[j][last];
		}
	}
	return 0;
}

static int ps_is_registered_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 2 || a[1].type != HW_LUAU_STR) {
		*out = hw_luau_bool(0);
		return 0;
	}
	*out = hw_luau_bool(ps_find_group(rc, hw_luau_str_data(a[1].as.s)) >= 0);
	return 0;
}

static int ps_get_groups_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (rc) {
		for (int i = 0; i < rc->col_group_count; i++) {
			hw_luau_table *g = hw_luau_table_new(vm);
			hw_luau_table_set_str(vm, g, "name", str_val(vm, rc->col_groups[i]));
			hw_luau_table_set_str(vm, g, "mask", hw_luau_num((double)(1u << (unsigned)i)));
			hw_luau_table_set_idx(vm, res, (int64_t)(i + 1), hw_luau_table_val(g));
		}
	}
	*out = hw_luau_table_val(res);
	return 0;
}

static int ps_set_collidable_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 4 || a[1].type != HW_LUAU_STR || a[2].type != HW_LUAU_STR) return 0;
	int i1 = ps_find_group(rc, hw_luau_str_data(a[1].as.s));
	int i2 = ps_find_group(rc, hw_luau_str_data(a[2].as.s));
	if (i1 < 0 || i2 < 0) return 0;
	uint8_t c = (uint8_t)bool_arg(a, n, 3, 1);
	rc->col_matrix[i1][i2] = c;
	rc->col_matrix[i2][i1] = c;
	return 0;
}

static int ps_are_collidable_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 3 || a[1].type != HW_LUAU_STR || a[2].type != HW_LUAU_STR) {
		*out = hw_luau_bool(1);
		return 0;
	}
	int i1 = ps_find_group(rc, hw_luau_str_data(a[1].as.s));
	int i2 = ps_find_group(rc, hw_luau_str_data(a[2].as.s));
	if (i1 < 0 || i2 < 0) {
		*out = hw_luau_bool(1);
		return 0;
	}
	*out = hw_luau_bool(rc->col_matrix[i1][i2] != 0);
	return 0;
}

// ---- HttpService JSONEncode / JSONDecode / GenerateGUID ---------------------------------------

typedef struct jbuf {
	char *data;
	size_t len;
	size_t cap;
} jbuf;

static void jbuf_append(jbuf *b, const char *s, size_t n) {
	if (b->len + n + 1 > b->cap) {
		size_t nc = b->cap ? b->cap * 2 : 128;
		while (nc < b->len + n + 1) nc *= 2;
		char *nd = (char *)realloc(b->data, nc);
		if (!nd) return;
		b->data = nd;
		b->cap = nc;
	}
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

static void jbuf_str(jbuf *b, const char *s) {
	jbuf_append(b, s, strlen(s));
}

static void json_encode_val(hw_luau_vm *vm, hw_luau_val v, jbuf *b, int depth) {
	if (depth > 16) {
		jbuf_str(b, "null");
		return;
	}
	switch (v.type) {
	case HW_LUAU_NIL:
		jbuf_str(b, "null");
		break;
	case HW_LUAU_BOOL:
		jbuf_str(b, v.as.b ? "true" : "false");
		break;
	case HW_LUAU_NUM: {
		char nb[64];
		snprintf(nb, sizeof(nb), "%.15g", v.as.n);
		jbuf_str(b, nb);
		break;
	}
	case HW_LUAU_STR: {
		jbuf_append(b, "\"", 1);
		const char *s = hw_luau_str_data(v.as.s);
		size_t slen = hw_luau_str_len(v.as.s);
		for (size_t i = 0; i < slen; i++) {
			char c = s[i];
			if (c == '"')
				jbuf_str(b, "\\\"");
			else if (c == '\\')
				jbuf_str(b, "\\\\");
			else if (c == '\n')
				jbuf_str(b, "\\n");
			else if (c == '\r')
				jbuf_str(b, "\\r");
			else if (c == '\t')
				jbuf_str(b, "\\t");
			else
				jbuf_append(b, &c, 1);
		}
		jbuf_append(b, "\"", 1);
		break;
	}
	case HW_LUAU_TABLE: {
		size_t alen = hw_luau_table_len(v.as.t);
		if (alen > 0) {
			jbuf_append(b, "[", 1);
			for (size_t i = 1; i <= alen; i++) {
				if (i > 1) jbuf_append(b, ",", 1);
				json_encode_val(vm, hw_luau_table_get_idx(v.as.t, (int64_t)i), b, depth + 1);
			}
			jbuf_append(b, "]", 1);
		} else {
			jbuf_append(b, "{", 1);
			size_t cur = 0;
			hw_luau_val k, val;
			int first = 1;
			while (hw_luau_table_next(vm, v.as.t, &cur, &k, &val)) {
				if (k.type != HW_LUAU_STR) continue;
				if (!first) jbuf_append(b, ",", 1);
				first = 0;
				json_encode_val(vm, k, b, depth + 1);
				jbuf_append(b, ":", 1);
				json_encode_val(vm, val, b, depth + 1);
			}
			jbuf_append(b, "}", 1);
		}
		break;
	}
	default:
		jbuf_str(b, "null");
		break;
	}
}

static int http_json_encode_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	// Works both as HttpService:JSONEncode(val) (n>=2) and RbxUtility.EncodeJSON(val) (n==1)
	hw_luau_val target = (n >= 2) ? a[1] : (n == 1 ? a[0] : hw_luau_nil());
	jbuf b = {NULL, 0, 0};
	json_encode_val(vm, target, &b, 0);
	*out = str_val(vm, b.data ? b.data : "null");
	free(b.data);
	return 0;
}

static void json_skip_ws(const char **p) {
	while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r') (*p)++;
}

static hw_luau_val json_parse_val(hw_luau_vm *vm, const char **p, int depth) {
	if (depth > 16) return hw_luau_nil();
	json_skip_ws(p);
	char c = **p;
	if (c == '\0') return hw_luau_nil();
	if (strncmp(*p, "null", 4) == 0) {
		*p += 4;
		return hw_luau_nil();
	}
	if (strncmp(*p, "true", 4) == 0) {
		*p += 4;
		return hw_luau_bool(1);
	}
	if (strncmp(*p, "false", 5) == 0) {
		*p += 5;
		return hw_luau_bool(0);
	}
	if (c == '"') {
		(*p)++;
		jbuf sb = {NULL, 0, 0};
		while (**p && **p != '"') {
			if (**p == '\\' && (*p)[1]) {
				(*p)++;
				char ec = **p;
				if (ec == 'n')
					jbuf_append(&sb, "\n", 1);
				else if (ec == 'r')
					jbuf_append(&sb, "\r", 1);
				else if (ec == 't')
					jbuf_append(&sb, "\t", 1);
				else
					jbuf_append(&sb, &ec, 1);
				(*p)++;
			} else {
				jbuf_append(&sb, *p, 1);
				(*p)++;
			}
		}
		if (**p == '"') (*p)++;
		hw_luau_val res = str_val(vm, sb.data ? sb.data : "");
		free(sb.data);
		return res;
	}
	if (c == '[') {
		(*p)++;
		hw_luau_table *arr = hw_luau_table_new(vm);
		int64_t idx = 1;
		json_skip_ws(p);
		if (**p == ']') {
			(*p)++;
			return hw_luau_table_val(arr);
		}
		while (**p) {
			hw_luau_val elem = json_parse_val(vm, p, depth + 1);
			hw_luau_table_set_idx(vm, arr, idx++, elem);
			json_skip_ws(p);
			if (**p == ',') {
				(*p)++;
				continue;
			}
			if (**p == ']') {
				(*p)++;
				break;
			}
			break;
		}
		return hw_luau_table_val(arr);
	}
	if (c == '{') {
		(*p)++;
		hw_luau_table *obj = hw_luau_table_new(vm);
		json_skip_ws(p);
		if (**p == '}') {
			(*p)++;
			return hw_luau_table_val(obj);
		}
		while (**p) {
			hw_luau_val key = json_parse_val(vm, p, depth + 1);
			json_skip_ws(p);
			if (**p == ':') (*p)++;
			hw_luau_val val = json_parse_val(vm, p, depth + 1);
			if (key.type == HW_LUAU_STR) hw_luau_table_set(vm, obj, key, val);
			json_skip_ws(p);
			if (**p == ',') {
				(*p)++;
				continue;
			}
			if (**p == '}') {
				(*p)++;
				break;
			}
			break;
		}
		return hw_luau_table_val(obj);
	}
	char *end = NULL;
	double num = strtod(*p, &end);
	if (end && end != *p) {
		*p = end;
		return hw_luau_num(num);
	}
	return hw_luau_nil();
}

static void badge_load_user_from_disk(hw_luau_vm *vm, roblox_ctx *rc, uint64_t user_id) {
	if (!vm || !rc || !rc->awarded_badges) return;
	char path[128];
	badge_disk_path(user_id, path, sizeof(path));
	FILE *fp = fopen(path, "rb");
	if (!fp) return;
	struct stat st;
	if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 1024 * 1024) {
		fclose(fp);
		return;
	}
	size_t fsz = (size_t)st.st_size;
	char *buf = (char *)malloc(fsz + 1);
	if (!buf) {
		fclose(fp);
		return;
	}
	size_t rd = fread(buf, 1, fsz, fp);
	fclose(fp);
	buf[rd] = '\0';
	const char *p = buf;
	hw_luau_val parsed = json_parse_val(vm, &p, 0);
	free(buf);
	if (parsed.type == HW_LUAU_TABLE && parsed.as.t) {
		size_t cur = 0;
		hw_luau_val k, v;
		while (hw_luau_table_next(vm, parsed.as.t, &cur, &k, &v)) {
			if (k.type == HW_LUAU_STR && hw_luau_val_truthy(v)) {
				char key[96];
				snprintf(key, sizeof(key), "%" PRIu64 ":%s", user_id, hw_luau_str_data(k.as.s));
				hw_luau_table_set_str(vm, rc->awarded_badges, key, hw_luau_bool(1));
			}
		}
	}
}

static void badge_save_user_to_disk(hw_luau_vm *vm, roblox_ctx *rc, uint64_t user_id) {
	if (!vm || !rc || !rc->awarded_badges) return;
	(void)mkdir("/tmp/holywisp-badges", 0755);
	char prefix[32];
	snprintf(prefix, sizeof(prefix), "%" PRIu64 ":", user_id);
	size_t plen = strlen(prefix);
	hw_luau_table *obj = hw_luau_table_new(vm);
	if (!obj) return;
	size_t cur = 0;
	hw_luau_val k, v;
	while (hw_luau_table_next(vm, rc->awarded_badges, &cur, &k, &v)) {
		if (k.type == HW_LUAU_STR && hw_luau_val_truthy(v) &&
		    strncmp(hw_luau_str_data(k.as.s), prefix, plen) == 0) {
			hw_luau_table_set_str(vm, obj, hw_luau_str_data(k.as.s) + plen, hw_luau_bool(1));
		}
	}
	jbuf b = {NULL, 0, 0};
	json_encode_val(vm, hw_luau_table_val(obj), &b, 0);
	if (!b.data) return;
	char path[128], tmp[140];
	badge_disk_path(user_id, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *fp = fopen(tmp, "wb");
	if (fp) {
		size_t wr = fwrite(b.data, 1, b.len, fp);
		int rc_close = fclose(fp);
		if (wr == b.len && rc_close == 0) (void)rename(tmp, path);
	}
	free(b.data);
}

static int http_json_decode_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *s = (n >= 2 && a[1].type == HW_LUAU_STR)   ? hw_luau_str_data(a[1].as.s)
	                : (n == 1 && a[0].type == HW_LUAU_STR) ? hw_luau_str_data(a[0].as.s)
	                                                       : "null";
	const char *p = s;
	*out = json_parse_val(vm, &p, 0);
	return 0;
}

static void ds_save_to_disk(hw_luau_vm *vm, hw_luau_table *ds) {
	if (!vm || !ds) return;
	hw_luau_val pv = hw_luau_table_get_str(ds, "_path");
	hw_luau_val dv = hw_luau_table_get_str(ds, "_dir");
	hw_luau_val data = hw_luau_table_get_str(ds, "_data");
	if (pv.type != HW_LUAU_STR || !pv.as.s || dv.type != HW_LUAU_STR || !dv.as.s || data.type != HW_LUAU_TABLE ||
	    !data.as.t) {
		return;
	}
	(void)mkdir("/tmp/holywisp-datastores", 0755);
	(void)mkdir(hw_luau_str_data(dv.as.s), 0755);

	jbuf b = {NULL, 0, 0};
	json_encode_val(vm, data, &b, 0);
	if (!b.data) return;

	char tmp_path[544];
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", hw_luau_str_data(pv.as.s));
	FILE *fp = fopen(tmp_path, "wb");
	if (fp) {
		size_t wr = fwrite(b.data, 1, b.len, fp);
		int rc = fclose(fp);
		if (wr == b.len && rc == 0) (void)rename(tmp_path, hw_luau_str_data(pv.as.s));
	}
	free(b.data);
}

static void ds_load_from_disk(hw_luau_vm *vm, const char *path, hw_luau_table *data) {
	if (!vm || !path || !data) return;
	FILE *fp = fopen(path, "rb");
	if (!fp) return;
	struct stat st;
	if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (4 * 1024 * 1024)) {
		fclose(fp);
		return;
	}
	size_t fsz = (size_t)st.st_size;
	char *buf = (char *)malloc(fsz + 1);
	if (!buf) {
		fclose(fp);
		return;
	}
	size_t rd = fread(buf, 1, fsz, fp);
	fclose(fp);
	buf[rd] = '\0';
	const char *p = buf;
	hw_luau_val parsed = json_parse_val(vm, &p, 0);
	free(buf);
	if (parsed.type == HW_LUAU_TABLE && parsed.as.t) {
		size_t cur = 0;
		hw_luau_val k, v;
		while (hw_luau_table_next(vm, parsed.as.t, &cur, &k, &v)) {
			if (k.type == HW_LUAU_STR) hw_luau_table_set(vm, data, k, v);
		}
	}
}

static int http_generate_guid_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	int wrap = bool_arg(a, n, 1, 1);
	uint64_t seq = ++rc->guid_seq;
	uint64_t h1 = (seq * 0x9E3779B97F4A7C15ULL) ^ 0x5EED123456789ABCULL;
	uint64_t h2 = ((seq + 1) * 0xBF58476D1CE4E5B9ULL) ^ 0xCAFEBABEDEADBEEFULL;
	char buf[48];
	snprintf(buf, sizeof(buf), "%s%08x-%04x-4%03x-%04x-%012llx%s", wrap ? "{" : "",
	         (unsigned)((h1 >> 32) & 0xFFFFFFFFU), (unsigned)((h1 >> 16) & 0xFFFFU), (unsigned)(h1 & 0xFFFU),
	         (unsigned)(0x8000U | ((h2 >> 48) & 0x3FFFU)), (unsigned long long)(h2 & 0xFFFFFFFFFFFFULL),
	         wrap ? "}" : "");
	*out = str_val(vm, buf);
	return 0;
}

static int http_blocked_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = hw_luau_nil();
	hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "HttpService outbound HTTP requests are disabled in sandbox");
	return -1;
}

static int runservice_is_server_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_bool(1);
	return 0;
}

static int runservice_is_client_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_bool(0);
	return 0;
}

static int players_get_players_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return inst_get_children_fn(vm, a, n, out);
}

static int players_get_player_from_char_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_TABLE || !a[1].as.t) return 0;
	hw_luau_val chv = hw_luau_table_get_str(a[0].as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return 0;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val p = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (p.type == HW_LUAU_TABLE && p.as.t) {
			hw_luau_val chr = inst_get_prop(p.as.t, "Character");
			if (chr.type == HW_LUAU_TABLE && chr.as.t == a[1].as.t) {
				*out = p;
				return 0;
			}
		}
	}
	return 0;
}

static int inst_is_or_descendant_of(hw_luau_table *inst, hw_luau_table *ancestor) {
	hw_luau_table *cur = inst;
	for (int d = 0; d < 64 && cur; d++) {
		if (cur == ancestor) return 1;
		hw_luau_val pv = hw_luau_table_get_str(cur, "_parent");
		if (pv.type != HW_LUAU_TABLE || !pv.as.t) break;
		cur = pv.as.t;
	}
	return 0;
}

static int ray_in_filter_list(hw_luau_table *part, hw_luau_val filter) {
	if (filter.type == HW_LUAU_TABLE && filter.as.t) {
		hw_luau_val cn = hw_luau_table_get_str(filter.as.t, "ClassName");
		if (cn.type == HW_LUAU_STR) return inst_is_or_descendant_of(part, filter.as.t);
		size_t len = hw_luau_table_len(filter.as.t);
		for (size_t i = 1; i <= len; i++) {
			hw_luau_val item = hw_luau_table_get_idx(filter.as.t, (int64_t)i);
			if (item.type == HW_LUAU_TABLE && item.as.t && inst_is_or_descendant_of(part, item.as.t)) {
				return 1;
			}
		}
	}
	return 0;
}

static int ray_aabb_hit(const double o[3], const double d[3], const double c[3], const double sz[3], double max_t,
                        double *out_t, double out_n[3]) {
	double tmin = 0.0;
	double tmax = max_t;
	double norm[3] = {0.0, 1.0, 0.0};
	for (int k = 0; k < 3; k++) {
		double half = sz[k] * 0.5;
		double minb = c[k] - half;
		double maxb = c[k] + half;
		if (d[k] > -1e-9 && d[k] < 1e-9) {
			if (o[k] < minb || o[k] > maxb) return 0;
		} else {
			double inv = 1.0 / d[k];
			double t1 = (minb - o[k]) * inv;
			double t2 = (maxb - o[k]) * inv;
			double sgn = -1.0;
			if (t1 > t2) {
				double tmp = t1;
				t1 = t2;
				t2 = tmp;
				sgn = 1.0;
			}
			if (t1 > tmin) {
				tmin = t1;
				norm[0] = 0.0;
				norm[1] = 0.0;
				norm[2] = 0.0;
				norm[k] = sgn;
			}
			if (t2 < tmax) tmax = t2;
			if (tmin > tmax) return 0;
		}
	}
	if (tmin >= 0.0 && tmin <= max_t) {
		*out_t = tmin;
		out_n[0] = norm[0];
		out_n[1] = norm[1];
		out_n[2] = norm[2];
		return 1;
	}
	return 0;
}

typedef struct ws_ray_state {
	double orig[3];
	double dir[3];
	double best_t;
	double best_n[3];
	hw_luau_table *best_part;
	hw_luau_val filter;
	int is_include;
	int respect_can_collide;
} ws_ray_state;

static void ws_ray_walk(hw_luau_table *node, ws_ray_state *st, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			int skip = 0;
			if (st->respect_can_collide) {
				hw_luau_val cc = inst_get_prop(cv.as.t, "CanCollide");
				if (cc.type == HW_LUAU_BOOL && !cc.as.b) skip = 1;
			}
			hw_luau_val cq = inst_get_prop(cv.as.t, "CanQuery");
			if (!skip && cq.type == HW_LUAU_BOOL && !cq.as.b) skip = 1;
			if (!skip && st->filter.type == HW_LUAU_TABLE) {
				int matched = ray_in_filter_list(cv.as.t, st->filter);
				if (st->is_include ? !matched : matched) skip = 1;
			}
			if (!skip) {
				hw_luau_val pos_v = inst_get_prop(cv.as.t, "Position");
				hw_luau_val sz_v = inst_get_prop(cv.as.t, "Size");
				if (is_type(pos_v, "Vector3") && is_type(sz_v, "Vector3")) {
					double c[3] = {tbl_num(pos_v.as.t, "X", 0.0), tbl_num(pos_v.as.t, "Y", 0.0),
					               tbl_num(pos_v.as.t, "Z", 0.0)};
					double sz[3] = {tbl_num(sz_v.as.t, "X", 4.0), tbl_num(sz_v.as.t, "Y", 1.0),
					                tbl_num(sz_v.as.t, "Z", 2.0)};
					double t = 0.0, norm[3] = {0.0, 1.0, 0.0};
					if (ray_aabb_hit(st->orig, st->dir, c, sz, st->best_t, &t, norm) && t < st->best_t) {
						st->best_t = t;
						st->best_n[0] = norm[0];
						st->best_n[1] = norm[1];
						st->best_n[2] = norm[2];
						st->best_part = cv.as.t;
					}
				}
			}
		}
		ws_ray_walk(cv.as.t, st, depth + 1);
	}
}

static int workspace_raycast_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || !rc->workspace || n < 3 || !is_type(a[1], "Vector3") || !is_type(a[2], "Vector3")) return 0;

	ws_ray_state st;
	memset(&st, 0, sizeof(st));
	st.orig[0] = tbl_num(a[1].as.t, "X", 0.0);
	st.orig[1] = tbl_num(a[1].as.t, "Y", 0.0);
	st.orig[2] = tbl_num(a[1].as.t, "Z", 0.0);
	double dx = tbl_num(a[2].as.t, "X", 0.0);
	double dy = tbl_num(a[2].as.t, "Y", 0.0);
	double dz = tbl_num(a[2].as.t, "Z", 0.0);
	double len = hw_luau_sqrt(dx * dx + dy * dy + dz * dz);
	if (len <= 1e-9) return 0;
	st.dir[0] = dx / len;
	st.dir[1] = dy / len;
	st.dir[2] = dz / len;
	st.best_t = len;
	st.filter = hw_luau_nil();

	if (n >= 4 && a[3].type == HW_LUAU_TABLE && a[3].as.t) {
		st.filter = hw_luau_table_get_str(a[3].as.t, "FilterDescendantsInstances");
		hw_luau_val rcc = hw_luau_table_get_str(a[3].as.t, "RespectCanCollide");
		if (rcc.type == HW_LUAU_BOOL && rcc.as.b) st.respect_can_collide = 1;
		hw_luau_val ft = hw_luau_table_get_str(a[3].as.t, "FilterType");
		if (ft.type == HW_LUAU_TABLE && ft.as.t) {
			hw_luau_val nm = hw_luau_table_get_str(ft.as.t, "Name");
			if (nm.type == HW_LUAU_STR) {
				const char *s = hw_luau_str_data(nm.as.s);
				if (strcmp(s, "Include") == 0 || strcmp(s, "Whitelist") == 0) st.is_include = 1;
			}
		}
	}

	if (rc->phys_world) {
		int64_t frefs[64];
		size_t fcnt = 0;
		if (st.filter.type == HW_LUAU_TABLE && st.filter.as.t) {
			size_t flen = hw_luau_table_len(st.filter.as.t);
			for (size_t i = 1; i <= flen && fcnt < 64; i++) {
				hw_luau_val item = hw_luau_table_get_idx(st.filter.as.t, (int64_t)i);
				if (item.type == HW_LUAU_TABLE && item.as.t) {
					hw_luau_val rv = hw_luau_table_get_str(item.as.t, "_ref");
					if (rv.type == HW_LUAU_NUM) frefs[fcnt++] = (int64_t)rv.as.n;
				}
			}
		}
		hw_physics_raycast_params pp;
		memset(&pp, 0, sizeof(pp));
		pp.filter_mode = st.is_include ? HW_PHYSICS_FILTER_INCLUDE : HW_PHYSICS_FILTER_EXCLUDE;
		pp.filter_refs = fcnt ? frefs : NULL;
		pp.filter_count = fcnt;
		hw_vec3 orig = {(float)st.orig[0], (float)st.orig[1], (float)st.orig[2]};
		hw_vec3 dir = {(float)st.dir[0], (float)st.dir[1], (float)st.dir[2]};
		hw_physics_raycast_hit ph;
		if (hw_physics_world_raycast_params(rc->phys_world, orig, dir, (float)len, &pp, &ph) == 0) {
			hw_luau_val hit_inst = hw_luau_roblox_find_by_ref(vm, (int32_t)ph.entity_id);
			if (hit_inst.type == HW_LUAU_TABLE && hit_inst.as.t) {
				hw_luau_table *res = hw_luau_table_new(vm);
				if (!res) return -1;
				hw_luau_table_set_str(vm, res, "Instance", hit_inst);
				hw_luau_table_set_str(vm, res, "Position",
				                      make_vec3(vm, (double)ph.pos.x, (double)ph.pos.y,
				                                (double)ph.pos.z));
				hw_luau_table_set_str(vm, res, "Normal",
				                      make_vec3(vm, (double)ph.normal.x, (double)ph.normal.y,
				                                (double)ph.normal.z));
				hw_luau_table_set_str(vm, res, "Distance", hw_luau_num((double)ph.dist));
				hw_luau_val mat = inst_get_prop(hit_inst.as.t, "Material");
				if (mat.type != HW_LUAU_NIL) hw_luau_table_set_str(vm, res, "Material", mat);
				*out = hw_luau_table_val(res);
				return 0;
			}
		}
	}

	ws_ray_walk(rc->workspace, &st, 0);
	if (!st.best_part) return 0;

	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	double hx = st.orig[0] + st.dir[0] * st.best_t;
	double hy = st.orig[1] + st.dir[1] * st.best_t;
	double hz = st.orig[2] + st.dir[2] * st.best_t;
	hw_luau_table_set_str(vm, res, "Instance", hw_luau_table_val(st.best_part));
	hw_luau_table_set_str(vm, res, "Position", make_vec3(vm, hx, hy, hz));
	hw_luau_table_set_str(vm, res, "Normal", make_vec3(vm, st.best_n[0], st.best_n[1], st.best_n[2]));
	hw_luau_table_set_str(vm, res, "Distance", hw_luau_num(st.best_t));
	hw_luau_val mat = inst_get_prop(st.best_part, "Material");
	if (mat.type != HW_LUAU_NIL) hw_luau_table_set_str(vm, res, "Material", mat);
	*out = hw_luau_table_val(res);
	return 0;
}

static int workspace_find_part_on_ray_common(hw_luau_vm *vm, const hw_luau_val *a, int n, int is_include,
                                             hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (!rc || !rc->workspace || n < 2 || !is_type(a[1], "Ray")) return 0;
	hw_luau_val orig_v = hw_luau_table_get_str(a[1].as.t, "Origin");
	hw_luau_val dir_v = hw_luau_table_get_str(a[1].as.t, "Direction");
	if (!is_type(orig_v, "Vector3") || !is_type(dir_v, "Vector3")) return 0;

	ws_ray_state st;
	memset(&st, 0, sizeof(st));
	st.orig[0] = tbl_num(orig_v.as.t, "X", 0.0);
	st.orig[1] = tbl_num(orig_v.as.t, "Y", 0.0);
	st.orig[2] = tbl_num(orig_v.as.t, "Z", 0.0);
	double dx = tbl_num(dir_v.as.t, "X", 0.0);
	double dy = tbl_num(dir_v.as.t, "Y", 0.0);
	double dz = tbl_num(dir_v.as.t, "Z", 0.0);
	double len = hw_luau_sqrt(dx * dx + dy * dy + dz * dz);
	if (len <= 1e-9) return 0;
	st.dir[0] = dx / len;
	st.dir[1] = dy / len;
	st.dir[2] = dz / len;
	st.best_t = len;
	st.filter = (n >= 3) ? a[2] : hw_luau_nil();
	st.is_include = is_include;

	if (rc->phys_world) {
		int64_t frefs[64];
		size_t fcnt = 0;
		if (st.filter.type == HW_LUAU_TABLE && st.filter.as.t) {
			size_t flen = hw_luau_table_len(st.filter.as.t);
			for (size_t i = 1; i <= flen && fcnt < 64; i++) {
				hw_luau_val item = hw_luau_table_get_idx(st.filter.as.t, (int64_t)i);
				if (item.type == HW_LUAU_TABLE && item.as.t) {
					hw_luau_val rv = hw_luau_table_get_str(item.as.t, "_ref");
					if (rv.type == HW_LUAU_NUM) frefs[fcnt++] = (int64_t)rv.as.n;
				}
			}
		}
		hw_physics_raycast_params pp;
		memset(&pp, 0, sizeof(pp));
		pp.filter_mode = st.is_include ? HW_PHYSICS_FILTER_INCLUDE : HW_PHYSICS_FILTER_EXCLUDE;
		pp.filter_refs = fcnt ? frefs : NULL;
		pp.filter_count = fcnt;
		hw_vec3 orig = {(float)st.orig[0], (float)st.orig[1], (float)st.orig[2]};
		hw_vec3 dir = {(float)st.dir[0], (float)st.dir[1], (float)st.dir[2]};
		hw_physics_raycast_hit ph;
		if (hw_physics_world_raycast_params(rc->phys_world, orig, dir, (float)len, &pp, &ph) == 0) {
			hw_luau_val hit_inst = hw_luau_roblox_find_by_ref(vm, (int32_t)ph.entity_id);
			if (hit_inst.type == HW_LUAU_TABLE && hit_inst.as.t) {
				hw_luau_table *res = hw_luau_table_new(vm);
				if (!res) return -1;
				hw_luau_table_set_str(vm, res, "Instance", hit_inst);
				hw_luau_table_set_str(vm, res, "Position",
				                      make_vec3(vm, (double)ph.pos.x, (double)ph.pos.y,
				                                (double)ph.pos.z));
				hw_luau_table_set_str(vm, res, "Normal",
				                      make_vec3(vm, (double)ph.normal.x, (double)ph.normal.y,
				                                (double)ph.normal.z));
				hw_luau_table_set_str(vm, res, "Distance", hw_luau_num((double)ph.dist));
				hw_luau_val mat = inst_get_prop(hit_inst.as.t, "Material");
				if (mat.type != HW_LUAU_NIL) hw_luau_table_set_str(vm, res, "Material", mat);
				*out = hw_luau_table_val(res);
				return 0;
			}
		}
	}

	ws_ray_walk(rc->workspace, &st, 0);
	if (st.best_part) *out = hw_luau_table_val(st.best_part);
	return 0;
}

static int workspace_find_part_on_ray_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return workspace_find_part_on_ray_common(vm, a, n, 0, out);
}

static int workspace_find_part_on_ray_wl_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	return workspace_find_part_on_ray_common(vm, a, n, 1, out);
}

typedef struct ws_overlap_state {
	int is_sphere;
	double center[3];
	double size[3];
	double radius;
	hw_luau_val filter;
	int is_include;
	int respect_can_collide;
	int max_parts;
	hw_luau_table *skip_part;
	hw_luau_table *out;
	int64_t count;
} ws_overlap_state;

static int aabb_overlap(const double pa[3], const double sa[3], const double pb[3], const double sb[3]);

static void ws_overlap_walk(hw_luau_vm *vm, hw_luau_table *node, ws_overlap_state *st, int depth) {
	if (!node || depth > 32) return;
	if (st->max_parts > 0 && st->count >= st->max_parts) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		if (st->max_parts > 0 && st->count >= st->max_parts) return;
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart") && cv.as.t != st->skip_part) {
			int skip = 0;
			if (st->respect_can_collide) {
				hw_luau_val cc = inst_get_prop(cv.as.t, "CanCollide");
				if (cc.type == HW_LUAU_BOOL && !cc.as.b) skip = 1;
			}
			if (!skip && st->filter.type == HW_LUAU_TABLE) {
				int matched = ray_in_filter_list(cv.as.t, st->filter);
				if (st->is_include ? !matched : matched) skip = 1;
			}
			if (!skip) {
				hw_luau_val pos_v = inst_get_prop(cv.as.t, "Position");
				hw_luau_val sz_v = inst_get_prop(cv.as.t, "Size");
				if (is_type(pos_v, "Vector3") && is_type(sz_v, "Vector3")) {
					double bp[3] = {tbl_num(pos_v.as.t, "X", 0.0), tbl_num(pos_v.as.t, "Y", 0.0),
					                tbl_num(pos_v.as.t, "Z", 0.0)};
					double bs[3] = {tbl_num(sz_v.as.t, "X", 4.0), tbl_num(sz_v.as.t, "Y", 1.0),
					                tbl_num(sz_v.as.t, "Z", 2.0)};
					int hit = 0;
					if (st->is_sphere) {
						double d2 = 0.0;
						for (int k = 0; k < 3; k++) {
							double lo = bp[k] - bs[k] * 0.5;
							double hi = bp[k] + bs[k] * 0.5;
							double cl = st->center[k] < lo ? lo : (st->center[k] > hi ? hi : st->center[k]);
							double dk = st->center[k] - cl;
							d2 += dk * dk;
						}
						hit = (d2 <= st->radius * st->radius);
					} else {
						hit = aabb_overlap(st->center, st->size, bp, bs);
					}
					if (hit) hw_luau_table_set_idx(vm, st->out, ++st->count, cv);
				}
			}
		}
		ws_overlap_walk(vm, cv.as.t, st, depth + 1);
	}
}

static void parse_overlap_params(const hw_luau_val *a, int n, int idx, ws_overlap_state *st) {
	st->filter = hw_luau_nil();
	if (idx >= n || a[idx].type != HW_LUAU_TABLE || !a[idx].as.t) return;
	st->filter = hw_luau_table_get_str(a[idx].as.t, "FilterDescendantsInstances");
	hw_luau_val rcc = hw_luau_table_get_str(a[idx].as.t, "RespectCanCollide");
	if (rcc.type == HW_LUAU_BOOL && rcc.as.b) st->respect_can_collide = 1;
	hw_luau_val mp = hw_luau_table_get_str(a[idx].as.t, "MaxParts");
	if (mp.type == HW_LUAU_NUM && mp.as.n > 0.0) st->max_parts = (int)mp.as.n;
	hw_luau_val ft = hw_luau_table_get_str(a[idx].as.t, "FilterType");
	if (ft.type == HW_LUAU_TABLE && ft.as.t) {
		hw_luau_val nm = hw_luau_table_get_str(ft.as.t, "Name");
		if (nm.type == HW_LUAU_STR) {
			const char *s = hw_luau_str_data(nm.as.s);
			if (strcmp(s, "Include") == 0 || strcmp(s, "Whitelist") == 0) st->is_include = 1;
		}
	}
}

static int workspace_get_part_bounds_in_box_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	*out = hw_luau_table_val(res);
	if (!rc || !rc->workspace || n < 3 || !is_type(a[1], "CFrame") || !is_type(a[2], "Vector3")) return 0;
	ws_overlap_state st;
	memset(&st, 0, sizeof(st));
	st.out = res;
	st.center[0] = tbl_num(a[1].as.t, "X", 0.0);
	st.center[1] = tbl_num(a[1].as.t, "Y", 0.0);
	st.center[2] = tbl_num(a[1].as.t, "Z", 0.0);
	st.size[0] = tbl_num(a[2].as.t, "X", 0.0);
	st.size[1] = tbl_num(a[2].as.t, "Y", 0.0);
	st.size[2] = tbl_num(a[2].as.t, "Z", 0.0);
	parse_overlap_params(a, n, 3, &st);
	ws_overlap_walk(vm, rc->workspace, &st, 0);
	return 0;
}

static int workspace_get_part_bounds_in_radius_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	*out = hw_luau_table_val(res);
	if (!rc || !rc->workspace || n < 3 || !is_type(a[1], "Vector3") || a[2].type != HW_LUAU_NUM) return 0;
	ws_overlap_state st;
	memset(&st, 0, sizeof(st));
	st.is_sphere = 1;
	st.out = res;
	st.center[0] = tbl_num(a[1].as.t, "X", 0.0);
	st.center[1] = tbl_num(a[1].as.t, "Y", 0.0);
	st.center[2] = tbl_num(a[1].as.t, "Z", 0.0);
	st.radius = a[2].as.n >= 0.0 ? a[2].as.n : 0.0;
	parse_overlap_params(a, n, 3, &st);
	ws_overlap_walk(vm, rc->workspace, &st, 0);
	return 0;
}

static int workspace_get_parts_in_part_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *res = hw_luau_table_new(vm);
	if (!res) return -1;
	*out = hw_luau_table_val(res);
	if (!rc || !rc->workspace || n < 2 || a[1].type != HW_LUAU_TABLE || !a[1].as.t) return 0;
	hw_luau_val pos_v = inst_get_prop(a[1].as.t, "Position");
	hw_luau_val sz_v = inst_get_prop(a[1].as.t, "Size");
	if (!is_type(pos_v, "Vector3") || !is_type(sz_v, "Vector3")) return 0;
	ws_overlap_state st;
	memset(&st, 0, sizeof(st));
	st.out = res;
	st.skip_part = a[1].as.t;
	st.center[0] = tbl_num(pos_v.as.t, "X", 0.0);
	st.center[1] = tbl_num(pos_v.as.t, "Y", 0.0);
	st.center[2] = tbl_num(pos_v.as.t, "Z", 0.0);
	st.size[0] = tbl_num(sz_v.as.t, "X", 4.0);
	st.size[1] = tbl_num(sz_v.as.t, "Y", 1.0);
	st.size[2] = tbl_num(sz_v.as.t, "Z", 2.0);
	parse_overlap_params(a, n, 2, &st);
	ws_overlap_walk(vm, rc->workspace, &st, 0);
	return 0;
}

static int return_false_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_bool(0);
	return 0;
}

static int return_true_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_bool(1);
	return 0;
}

static int return_empty_table_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = hw_luau_table_val(hw_luau_table_new(vm));
	return 0;
}

static int chat_filter_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = n >= 2 ? a[1] : str_val(vm, "");
	return 0;
}

static int path_create_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);

// ---- PathfindingService (2D A* around Workspace obstacles) ------------------------------------

#define PF_MAX_OBST 64
#define PF_MAX_GRID 41
#define PF_MAX_NODE (PF_MAX_GRID * PF_MAX_GRID)

typedef struct pf_box {
	double min_x, max_x;
	double min_z, max_z;
} pf_box;

typedef struct pf_obst_list {
	pf_box boxes[PF_MAX_OBST];
	int count;
	double min_y;
	double max_y;
} pf_obst_list;

static void pf_collect_obstacles(hw_luau_table *node, pf_obst_list *ol, int depth) {
	if (!node || depth > 32 || ol->count >= PF_MAX_OBST) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len && ol->count < PF_MAX_OBST; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			hw_luau_val anc = inst_get_prop(cv.as.t, "Anchored");
			hw_luau_val cc = inst_get_prop(cv.as.t, "CanCollide");
			int is_anc = (anc.type == HW_LUAU_BOOL && anc.as.b);
			int is_cc = (cc.type != HW_LUAU_BOOL || cc.as.b);
			if (is_anc && is_cc) {
				hw_luau_val pv = inst_get_prop(cv.as.t, "Position");
				hw_luau_val sv = inst_get_prop(cv.as.t, "Size");
				if (is_type(pv, "Vector3") && is_type(sv, "Vector3")) {
					double py = tbl_num(pv.as.t, "Y", 0.0);
					double sy = tbl_num(sv.as.t, "Y", 1.0);
					if (py + sy * 0.5 > ol->min_y + 0.5 && py - sy * 0.5 < ol->max_y - 0.5) {
						double px = tbl_num(pv.as.t, "X", 0.0);
						double pz = tbl_num(pv.as.t, "Z", 0.0);
						double sx = tbl_num(sv.as.t, "X", 4.0) * 0.5;
						double sz = tbl_num(sv.as.t, "Z", 2.0) * 0.5;
						pf_box *b = &ol->boxes[ol->count++];
						b->min_x = px - sx;
						b->max_x = px + sx;
						b->min_z = pz - sz;
						b->max_z = pz + sz;
					}
				}
			}
		}
		pf_collect_obstacles(cv.as.t, ol, depth + 1);
	}
}

static int pf_point_blocked(const pf_obst_list *ol, double x, double z, double pad) {
	for (int i = 0; i < ol->count; i++) {
		const pf_box *b = &ol->boxes[i];
		if (x + pad >= b->min_x && x - pad <= b->max_x && z + pad >= b->min_z && z - pad <= b->max_z) return 1;
	}
	return 0;
}

static int pf_segment_blocked(const pf_obst_list *ol, double x0, double z0, double x1, double z1, double pad) {
	double dx = x1 - x0;
	double dz = z1 - z0;
	double len = hw_luau_sqrt(dx * dx + dz * dz);
	int steps = (int)(len / 1.0) + 1;
	if (steps < 2) steps = 2;
	if (steps > 256) steps = 256;
	for (int i = 0; i <= steps; i++) {
		double t = (double)i / (double)steps;
		if (pf_point_blocked(ol, x0 + dx * t, z0 + dz * t, pad)) return 1;
	}
	return 0;
}

static hw_luau_val get_enum_item(hw_luau_vm *vm, const char *etype, const char *ename) {
	hw_luau_val root = hw_luau_vm_get_global(vm, "Enum");
	if (root.type != HW_LUAU_TABLE) return hw_luau_nil();
	hw_luau_val ea[2] = {root, str_val(vm, etype)};
	hw_luau_val et = hw_luau_nil();
	(void)enum_root_index_fn(vm, ea, 2, &et);
	if (et.type != HW_LUAU_TABLE || !et.as.t) return hw_luau_nil();
	hw_luau_val direct = hw_luau_table_get_str(et.as.t, ename);
	if (direct.type == HW_LUAU_TABLE) return direct;
	hw_luau_val ia[2] = {et, str_val(vm, ename)};
	hw_luau_val item = hw_luau_nil();
	(void)enum_type_index_fn(vm, ia, 2, &item);
	return item;
}

static hw_luau_val make_waypoint(hw_luau_vm *vm, double x, double y, double z, const char *action) {
	hw_luau_table *wp = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, wp, "Position", make_vec3(vm, x, y, z));
	hw_luau_table_set_str(vm, wp, "Action", get_enum_item(vm, "PathWaypointAction", action));
	hw_luau_table_set_str(vm, wp, "Label", str_val(vm, ""));
	return hw_luau_table_val(wp);
}

static int path_compute_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || !is_type(a[1], "Vector3") ||
	    !is_type(a[2], "Vector3")) {
		return 0;
	}
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *path = a[0].as.t;
	hw_luau_table *wps = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, path, "_waypoints", hw_luau_table_val(wps));
	if (!rc || !rc->workspace) {
		hw_luau_table_set_str(vm, path, "Status", get_enum_item(vm, "PathStatus", "NoPath"));
		return 0;
	}
	double sx = tbl_num(a[1].as.t, "X", 0.0);
	double sy = tbl_num(a[1].as.t, "Y", 0.0);
	double sz = tbl_num(a[1].as.t, "Z", 0.0);
	double ex = tbl_num(a[2].as.t, "X", 0.0);
	double ey = tbl_num(a[2].as.t, "Y", 0.0);
	double ez = tbl_num(a[2].as.t, "Z", 0.0);
	hw_luau_val rad_v = hw_luau_table_get_str(path, "AgentRadius");
	hw_luau_val h_v = hw_luau_table_get_str(path, "AgentHeight");
	double pad = (rad_v.type == HW_LUAU_NUM && rad_v.as.n > 0.0) ? rad_v.as.n * 0.5 : 1.0;
	double agent_h = (h_v.type == HW_LUAU_NUM && h_v.as.n > 0.0) ? h_v.as.n : 5.0;

	pf_obst_list ol;
	memset(&ol, 0, sizeof(ol));
	ol.min_y = sy < ey ? sy : ey;
	ol.max_y = (sy > ey ? sy : ey) + agent_h;
	pf_collect_obstacles(rc->workspace, &ol, 0);

	// Fast path: clear line of sight.
	if (!pf_segment_blocked(&ol, sx, sz, ex, ez, pad)) {
		hw_luau_table_set_idx(vm, wps, 1, make_waypoint(vm, sx, sy, sz, "Walk"));
		hw_luau_table_set_idx(vm, wps, 2, make_waypoint(vm, ex, ey, ez, "Walk"));
		hw_luau_table_set_str(vm, path, "Status", get_enum_item(vm, "PathStatus", "Success"));
		return 0;
	}

	// Build centered 2D XZ grid sized to contain start, goal, and margin around obstacles.
	double span_x = ex - sx;
	if (span_x < 0.0) span_x = -span_x;
	double span_z = ez - sz;
	if (span_z < 0.0) span_z = -span_z;
	double span = span_x > span_z ? span_x : span_z;
	double step = 4.0;
	double need = span + 64.0;
	if (need / step > (double)(PF_MAX_GRID - 1)) step = need / (double)(PF_MAX_GRID - 1);
	double cx = (sx + ex) * 0.5;
	double cz = (sz + ez) * 0.5;
	int half = PF_MAX_GRID / 2;
	double ox = cx - (double)half * step;
	double oz = cz - (double)half * step;

	int sgx = (int)((sx - ox) / step + 0.5);
	int sgz = (int)((sz - oz) / step + 0.5);
	int egx = (int)((ex - ox) / step + 0.5);
	int egz = (int)((ez - oz) / step + 0.5);
	if (sgx < 0) sgx = 0;
	if (sgx >= PF_MAX_GRID) sgx = PF_MAX_GRID - 1;
	if (sgz < 0) sgz = 0;
	if (sgz >= PF_MAX_GRID) sgz = PF_MAX_GRID - 1;
	if (egx < 0) egx = 0;
	if (egx >= PF_MAX_GRID) egx = PF_MAX_GRID - 1;
	if (egz < 0) egz = 0;
	if (egz >= PF_MAX_GRID) egz = PF_MAX_GRID - 1;

	static const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
	static const int dz8[8] = {0, 0, 1, -1, 1, -1, 1, -1};
	static const double dc8[8] = {1.0, 1.0, 1.0, 1.0, 1.41421356, 1.41421356, 1.41421356, 1.41421356};

	uint8_t blocked[PF_MAX_NODE];
	uint8_t state[PF_MAX_NODE]; // 0=unvisited, 1=open, 2=closed
	double gscore[PF_MAX_NODE];
	double fscore[PF_MAX_NODE];
	int parent[PF_MAX_NODE];
	for (int gz = 0; gz < PF_MAX_GRID; gz++) {
		double wz = oz + (double)gz * step;
		for (int gx = 0; gx < PF_MAX_GRID; gx++) {
			int idx = gz * PF_MAX_GRID + gx;
			double wx = ox + (double)gx * step;
			blocked[idx] = (uint8_t)pf_point_blocked(&ol, wx, wz, pad);
			state[idx] = 0;
			gscore[idx] = 1e18;
			fscore[idx] = 1e18;
			parent[idx] = -1;
		}
	}
	int start_i = sgz * PF_MAX_GRID + sgx;
	int goal_i = egz * PF_MAX_GRID + egx;
	blocked[start_i] = 0;
	blocked[goal_i] = 0;
	state[start_i] = 1;
	gscore[start_i] = 0.0;
	double hdx0 = (double)(egx - sgx);
	double hdz0 = (double)(egz - sgz);
	fscore[start_i] = hw_luau_sqrt(hdx0 * hdx0 + hdz0 * hdz0);

	int found = 0;
	for (int iter = 0; iter < PF_MAX_NODE; iter++) {
		int cur = -1;
		double best_f = 1e18;
		for (int i = 0; i < PF_MAX_NODE; i++) {
			if (state[i] == 1 && fscore[i] < best_f) {
				best_f = fscore[i];
				cur = i;
			}
		}
		if (cur < 0) break;
		if (cur == goal_i) {
			found = 1;
			break;
		}
		state[cur] = 2;
		int cgx = cur % PF_MAX_GRID;
		int cgz = cur / PF_MAX_GRID;
		for (int d = 0; d < 8; d++) {
			int ngx = cgx + dx8[d];
			int ngz = cgz + dz8[d];
			if (ngx < 0 || ngx >= PF_MAX_GRID || ngz < 0 || ngz >= PF_MAX_GRID) continue;
			int nidx = ngz * PF_MAX_GRID + ngx;
			if (blocked[nidx] || state[nidx] == 2) continue;
			if (d >= 4) {
				if (blocked[cgz * PF_MAX_GRID + ngx] || blocked[ngz * PF_MAX_GRID + cgx]) continue;
			}
			double tg = gscore[cur] + dc8[d];
			if (tg < gscore[nidx]) {
				parent[nidx] = cur;
				gscore[nidx] = tg;
				double hdx = (double)(egx - ngx);
				double hdz = (double)(egz - ngz);
				fscore[nidx] = tg + hw_luau_sqrt(hdx * hdx + hdz * hdz);
				state[nidx] = 1;
			}
		}
	}

	if (!found) {
		hw_luau_table_set_str(vm, path, "Status", get_enum_item(vm, "PathStatus", "NoPath"));
		return 0;
	}

	int rev[PF_MAX_NODE];
	int rlen = 0;
	for (int cur = goal_i; cur >= 0 && rlen < PF_MAX_NODE; cur = parent[cur]) {
		rev[rlen++] = cur;
	}
	int64_t wi = 1;
	hw_luau_table_set_idx(vm, wps, wi++, make_waypoint(vm, sx, sy, sz, "Walk"));
	for (int i = rlen - 2; i >= 1; i--) {
		int gx = rev[i] % PF_MAX_GRID;
		int gz = rev[i] / PF_MAX_GRID;
		double wx = ox + (double)gx * step;
		double wz = oz + (double)gz * step;
		hw_luau_table_set_idx(vm, wps, wi++, make_waypoint(vm, wx, sy, wz, "Walk"));
	}
	hw_luau_table_set_idx(vm, wps, wi++, make_waypoint(vm, ex, ey, ez, "Walk"));
	hw_luau_table_set_str(vm, path, "Status", get_enum_item(vm, "PathStatus", "Success"));
	return 0;
}

static int path_get_waypoints_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val wps = hw_luau_table_get_str(a[0].as.t, "_waypoints");
		if (wps.type == HW_LUAU_TABLE) {
			*out = wps;
			return 0;
		}
	}
	*out = hw_luau_table_val(hw_luau_table_new(vm));
	return 0;
}

static int path_create_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	double radius = 2.0;
	double height = 5.0;
	int can_jump = 1;
	if (n >= 2 && a[1].type == HW_LUAU_TABLE && a[1].as.t) {
		radius = tbl_num(a[1].as.t, "AgentRadius", radius);
		height = tbl_num(a[1].as.t, "AgentHeight", height);
		hw_luau_val cj = hw_luau_table_get_str(a[1].as.t, "AgentCanJump");
		if (cj.type == HW_LUAU_BOOL) can_jump = cj.as.b;
	}
	hw_luau_table *p = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, p, "AgentRadius", hw_luau_num(radius));
	hw_luau_table_set_str(vm, p, "AgentHeight", hw_luau_num(height));
	hw_luau_table_set_str(vm, p, "AgentCanJump", hw_luau_bool(can_jump));
	hw_luau_table_set_str(vm, p, "Status", get_enum_item(vm, "PathStatus", "NoPath"));
	hw_luau_table_set_str(vm, p, "_waypoints", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, p, "ComputeAsync", hw_luau_cfunc_val(path_compute_async_fn));
	hw_luau_table_set_str(vm, p, "GetWaypoints", hw_luau_cfunc_val(path_get_waypoints_fn));
	hw_luau_table_set_str(vm, p, "Blocked", make_signal(vm));
	*out = hw_luau_table_val(p);
	return 0;
}

// ---- MessagingService (in-process cross-VM pub/sub bus) ---------------------------------------

#define MAX_MSG_SUBS  128
#define MAX_MSG_TOPIC 64

typedef struct msg_sub {
	int active;
	hw_luau_vm *vm;
	uint64_t id;
	char topic[MAX_MSG_TOPIC];
	hw_luau_val cb;
} msg_sub;

static pthread_mutex_t g_msg_mu = PTHREAD_MUTEX_INITIALIZER;
static msg_sub g_msg_subs[MAX_MSG_SUBS];
static uint64_t g_msg_next_id = 1;

static void msg_unsub_vm(hw_luau_vm *vm) {
	if (!vm) return;
	pthread_mutex_lock(&g_msg_mu);
	for (int i = 0; i < MAX_MSG_SUBS; i++) {
		if (g_msg_subs[i].active && g_msg_subs[i].vm == vm) g_msg_subs[i].active = 0;
	}
	pthread_mutex_unlock(&g_msg_mu);
}

static int msg_conn_disconnect_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_val id_v = hw_luau_table_get_str(a[0].as.t, "_sub_id");
	if (id_v.type != HW_LUAU_NUM) return 0;
	uint64_t id = (uint64_t)id_v.as.n;
	pthread_mutex_lock(&g_msg_mu);
	for (int i = 0; i < MAX_MSG_SUBS; i++) {
		if (g_msg_subs[i].active && g_msg_subs[i].id == id) {
			g_msg_subs[i].active = 0;
			break;
		}
	}
	pthread_mutex_unlock(&g_msg_mu);
	hw_luau_table_set_str(vm, a[0].as.t, "Connected", hw_luau_bool(0));
	return 0;
}

static int msg_subscribe_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[1].type != HW_LUAU_STR ||
	    (a[2].type != HW_LUAU_CFUNC && a[2].type != HW_LUAU_FUNC)) {
		return 0;
	}
	const char *topic = hw_luau_str_data(a[1].as.s);
	uint64_t id = 0;
	pthread_mutex_lock(&g_msg_mu);
	for (int i = 0; i < MAX_MSG_SUBS; i++) {
		if (!g_msg_subs[i].active) {
			g_msg_subs[i].active = 1;
			g_msg_subs[i].vm = vm;
			g_msg_subs[i].id = g_msg_next_id++;
			snprintf(g_msg_subs[i].topic, sizeof(g_msg_subs[i].topic), "%s", topic);
			g_msg_subs[i].cb = a[2];
			id = g_msg_subs[i].id;
			break;
		}
	}
	pthread_mutex_unlock(&g_msg_mu);
	hw_luau_table *conn = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, conn, "_sub_id", hw_luau_num((double)id));
	hw_luau_table_set_str(vm, conn, "Connected", hw_luau_bool(id != 0));
	hw_luau_table_set_str(vm, conn, "Disconnect", hw_luau_cfunc_val(msg_conn_disconnect_fn));
	*out = hw_luau_table_val(conn);
	return 0;
}

int hw_luau_messaging_publish(const char *topic, const char *data_json) {
	if (!topic || !topic[0]) return 0;
	msg_sub snap[MAX_MSG_SUBS];
	int count = 0;
	pthread_mutex_lock(&g_msg_mu);
	for (int i = 0; i < MAX_MSG_SUBS; i++) {
		if (g_msg_subs[i].active && strcmp(g_msg_subs[i].topic, topic) == 0) {
			snap[count++] = g_msg_subs[i];
		}
	}
	pthread_mutex_unlock(&g_msg_mu);

	const char *json = data_json ? data_json : "null";
	int delivered = 0;
	for (int i = 0; i < count; i++) {
		hw_luau_vm *tvm = snap[i].vm;
		if (!tvm) continue;
		const char *p = json;
		hw_luau_val data = json_parse_val(tvm, &p, 0);
		hw_luau_table *msg = hw_luau_table_new(tvm);
		hw_luau_table_set_str(tvm, msg, "Data", data);
		hw_luau_table_set_str(tvm, msg, "Sent", hw_luau_num(0.0));
		hw_luau_val arg = hw_luau_table_val(msg);
		hw_luau_val tmp = hw_luau_nil();
		(void)hw_luau_vm_call(tvm, snap[i].cb, &arg, 1, &tmp);
		delivered++;
	}
	return delivered;
}

static int msg_publish_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[1].type != HW_LUAU_STR) return 0;
	const char *topic = hw_luau_str_data(a[1].as.s);
	jbuf b = {0};
	json_encode_val(vm, a[2], &b, 0);
	(void)hw_luau_messaging_publish(topic, b.data ? b.data : "null");
	free(b.data);
	return 0;
}

// ---- TextService ------------------------------------------------------------------------------

static int text_filter_get_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		*out = hw_luau_table_get_str(a[0].as.t, "_filtered");
		return 0;
	}
	*out = str_val(vm, "");
	return 0;
}

static int text_filter_string_async_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	char buf[201];
	size_t w = 0;
	if (n >= 2 && a[1].type == HW_LUAU_STR) {
		const char *s = hw_luau_str_data(a[1].as.s);
		size_t slen = hw_luau_str_len(a[1].as.s);
		for (size_t i = 0; i < slen && w < 200; i++) {
			unsigned char c = (unsigned char)s[i];
			if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) continue;
			buf[w++] = (char)c;
		}
	}
	buf[w] = '\0';
	hw_luau_table *res = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, res, "_filtered", str_val(vm, buf));
	hw_luau_table_set_str(vm, res, "GetNonChatStringForBroadcastAsync",
	                      hw_luau_cfunc_val(text_filter_get_fn));
	hw_luau_table_set_str(vm, res, "GetNonChatStringForUserAsync",
	                      hw_luau_cfunc_val(text_filter_get_fn));
	hw_luau_table_set_str(vm, res, "GetChatForUserAsync", hw_luau_cfunc_val(text_filter_get_fn));
	*out = hw_luau_table_val(res);
	return 0;
}

// ---- Players name/UserId lookups --------------------------------------------------------------

static uint32_t fnv1a_31(const char *s) {
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint32_t)tolower(*p);
		h *= 16777619u;
	}
	h &= 0x7fffffffu;
	return h == 0 ? 1u : h;
}

static int players_get_player_by_uid_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[1].type != HW_LUAU_NUM) return 0;
	double want = a[1].as.n;
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val pl = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
				if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
				hw_luau_val uv = inst_get_prop(pl.as.t, "UserId");
				if (uv.type == HW_LUAU_NUM && uv.as.n == want) {
					*out = pl;
					return 0;
				}
			}
		}
	}
	uint64_t uid = (want < 0.0) ? (uint64_t)(int64_t)want : (uint64_t)want;
	*out = hw_luau_roblox_find_player(vm, uid);
	return 0;
}

static int players_get_uid_from_name_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_num(0.0);
	if (n < 2 || a[1].type != HW_LUAU_STR) return 0;
	const char *want = hw_luau_str_data(a[1].as.s);
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val pl = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
				if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
				hw_luau_val nm = inst_get_prop(pl.as.t, "Name");
				if (nm.type == HW_LUAU_STR && strcmp(hw_luau_str_data(nm.as.s), want) == 0) {
					hw_luau_val uid = inst_get_prop(pl.as.t, "UserId");
					if (uid.type == HW_LUAU_NUM) {
						*out = uid;
						return 0;
					}
				}
			}
		}
	}
	*out = hw_luau_num((double)fnv1a_31(want));
	return 0;
}

static int players_get_name_from_uid_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = str_val(vm, "");
	if (n < 2 || a[1].type != HW_LUAU_NUM) return 0;
	int64_t want = (int64_t)a[1].as.n;
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val pl = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
				if (pl.type != HW_LUAU_TABLE || !pl.as.t) continue;
				hw_luau_val uid = inst_get_prop(pl.as.t, "UserId");
				if (uid.type == HW_LUAU_NUM && (int64_t)uid.as.n == want) {
					hw_luau_val nm = inst_get_prop(pl.as.t, "Name");
					if (nm.type == HW_LUAU_STR) {
						*out = nm;
						return 0;
					}
				}
			}
		}
	}
	char buf[64];
	snprintf(buf, sizeof(buf), "Player_%" PRId64, want);
	*out = str_val(vm, buf);
	return 0;
}

static int translator_format_by_key_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = (n >= 2 && a[1].type == HW_LUAU_STR) ? a[1] : str_val(vm, "");
	return 0;
}

static int translator_translate_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = (n >= 3 && a[2].type == HW_LUAU_STR) ? a[2] : str_val(vm, "");
	return 0;
}

static hw_luau_val make_translator(hw_luau_vm *vm, const char *locale) {
	hw_luau_table *tr = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, tr, "LocaleId", str_val(vm, (locale && locale[0]) ? locale : "en-us"));
	hw_luau_table_set_str(vm, tr, "FormatByKey", hw_luau_cfunc_val(translator_format_by_key_fn));
	hw_luau_table_set_str(vm, tr, "Translate", hw_luau_cfunc_val(translator_translate_fn));
	return hw_luau_table_val(tr);
}

static int loc_get_translator_for_player_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = make_translator(vm, "en-us");
	return 0;
}

static int loc_get_translator_for_locale_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *loc = (n >= 2 && a[1].type == HW_LUAU_STR) ? hw_luau_str_data(a[1].as.s) : "en-us";
	*out = make_translator(vm, loc);
	return 0;
}

static int lighting_get_mam_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val ct = inst_get_prop(a[0].as.t, "ClockTime");
		if (ct.type == HW_LUAU_NUM) {
			*out = hw_luau_num(ct.as.n * 60.0);
			return 0;
		}
	}
	*out = hw_luau_num(840.0);
	return 0;
}

static int lighting_set_mam_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t || a[1].type != HW_LUAU_NUM) return 0;
	double m = a[1].as.n;
	while (m < 0.0) m += 1440.0;
	while (m >= 1440.0) m -= 1440.0;
	double ct = m / 60.0;
	inst_set_prop(vm, a[0].as.t, "ClockTime", hw_luau_num(ct));
	int hh = (int)(m / 60.0);
	int mm = (int)m % 60;
	char buf[16];
	snprintf(buf, sizeof(buf), "%02d:%02d:00", hh, mm);
	inst_set_prop(vm, a[0].as.t, "TimeOfDay", str_val(vm, buf));
	return 0;
}

static int ws_get_server_time_now_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	roblox_ctx *rc = get_ctx(vm);
	double t = (rc ? rc->sim_time : 0.0);
	*out = hw_luau_num(t > 0.0 ? t : 1700000000.0);
	return 0;
}

static int game_bind_to_close_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || n < 2 || (a[1].type != HW_LUAU_FUNC && a[1].type != HW_LUAU_CFUNC)) return 0;
	if (rc->bind_close_count < MAX_BIND_CLOSE) {
		rc->bind_close_cbs[rc->bind_close_count++] = a[1];
	}
	return 0;
}

static void step_unanchored_velocities(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *node, double dt, int depth) {
	if (!node || depth > 32 || dt <= 0.0) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			hw_luau_val anc = inst_get_prop(cv.as.t, "Anchored");
			int is_anc = (anc.type == HW_LUAU_BOOL && anc.as.b);
			if (!is_anc) {
				hw_luau_val vv = inst_get_prop(cv.as.t, "AssemblyLinearVelocity");
				if (!is_type(vv, "Vector3")) vv = inst_get_prop(cv.as.t, "Velocity");
				if (is_type(vv, "Vector3")) {
					double vx = tbl_num(vv.as.t, "X", 0.0);
					double vy = tbl_num(vv.as.t, "Y", 0.0);
					double vz = tbl_num(vv.as.t, "Z", 0.0);
					if (vx * vx + vy * vy + vz * vz > 1e-6) {
						hw_luau_val pv = inst_get_prop(cv.as.t, "Position");
						if (is_type(pv, "Vector3")) {
							double nx = tbl_num(pv.as.t, "X", 0.0) + vx * dt;
							double ny = tbl_num(pv.as.t, "Y", 0.0) + vy * dt;
							double nz = tbl_num(pv.as.t, "Z", 0.0) + vz * dt;
							hw_luau_val np = make_vec3(vm, nx, ny, nz);
							hw_luau_val ncf = make_cframe(vm, nx, ny, nz, 0.0, 0.0, 0.0);
							inst_set_prop(vm, cv.as.t, "Position", np);
							inst_set_prop(vm, cv.as.t, "CFrame", ncf);
							emit_mut(rc, HW_LUAU_MUT_PROP, cv, "Position", np, NULL, 0);
							emit_mut(rc, HW_LUAU_MUT_PROP, cv, "CFrame", ncf, NULL, 0);
						}
					}
				}
			}
		}
		step_unanchored_velocities(vm, rc, cv.as.t, dt, depth + 1);
	}
}

// ---- Service Factory --------------------------------------------------------------------------

static hw_luau_val get_or_create_service(hw_luau_vm *vm, const char *sname) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_val existing = hw_luau_table_get_str(rc->services, sname);
	if (existing.type != HW_LUAU_NIL) return existing;

	hw_luau_table *svc = make_instance(vm, sname, sname);
	if (!svc) return hw_luau_nil();
	hw_luau_table *sp = inst_props_tbl(svc);

	if (strcmp(sname, "Players") == 0) {
		hw_luau_table_set_str(vm, sp, "MaxPlayers", hw_luau_num(50.0));
		hw_luau_table_set_str(vm, sp, "RespawnTime", hw_luau_num(5.0));
		hw_luau_table_set_str(vm, sp, "CharacterAutoLoads", hw_luau_bool(1));
		hw_luau_table_set_str(vm, sp, "GetPlayers", hw_luau_cfunc_val(players_get_players_fn));
		hw_luau_table_set_str(vm, sp, "GetChildren", hw_luau_cfunc_val(players_get_players_fn));
		hw_luau_table_set_str(vm, sp, "GetPlayerFromCharacter",
		                      hw_luau_cfunc_val(players_get_player_from_char_fn));
		hw_luau_table_set_str(vm, sp, "GetPlayerByUserId",
		                      hw_luau_cfunc_val(players_get_player_by_uid_fn));
		hw_luau_table_set_str(vm, sp, "GetUserIdFromNameAsync",
		                      hw_luau_cfunc_val(players_get_uid_from_name_fn));
		hw_luau_table_set_str(vm, sp, "GetNameFromUserIdAsync",
		                      hw_luau_cfunc_val(players_get_name_from_uid_fn));
		hw_luau_table_set_str(vm, sp, "CreateHumanoidModelFromDescription",
		                      hw_luau_cfunc_val(players_create_hum_model_fn));
		hw_luau_table_set_str(vm, sp, "PlayerAdded", make_signal(vm));
		hw_luau_table_set_str(vm, sp, "PlayerRemoving", make_signal(vm));
	} else if (strcmp(sname, "StarterPlayer") == 0) {
		hw_luau_table_set_str(vm, sp, "CharacterWalkSpeed", hw_luau_num(16.0));
		hw_luau_table_set_str(vm, sp, "CharacterJumpPower", hw_luau_num(50.0));
		hw_luau_table_set_str(vm, sp, "CharacterJumpHeight", hw_luau_num(7.2));
		hw_luau_table_set_str(vm, sp, "CharacterUseJumpPower", hw_luau_bool(1));
		hw_luau_table_set_str(vm, sp, "AutoJumpEnabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, sp, "CameraMaxZoomDistance", hw_luau_num(400.0));
		hw_luau_table_set_str(vm, sp, "CameraMinZoomDistance", hw_luau_num(0.5));
	} else if (strcmp(sname, "Lighting") == 0) {
		hw_luau_table_set_str(vm, sp, "ClockTime", hw_luau_num(14.0));
		hw_luau_table_set_str(vm, sp, "TimeOfDay", str_val(vm, "14:00:00"));
		hw_luau_table_set_str(vm, sp, "Brightness", hw_luau_num(2.0));
		hw_luau_table_set_str(vm, sp, "Ambient", make_color3(vm, 0.5, 0.5, 0.5));
		hw_luau_table_set_str(vm, sp, "OutdoorAmbient", make_color3(vm, 0.5, 0.5, 0.5));
		hw_luau_table_set_str(vm, sp, "FogStart", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, sp, "FogEnd", hw_luau_num(100000.0));
		hw_luau_table_set_str(vm, sp, "FogColor", make_color3(vm, 0.75, 0.75, 0.75));
		hw_luau_table_set_str(vm, sp, "GetMinutesAfterMidnight", hw_luau_cfunc_val(lighting_get_mam_fn));
		hw_luau_table_set_str(vm, sp, "SetMinutesAfterMidnight", hw_luau_cfunc_val(lighting_set_mam_fn));
		hw_luau_table_set_str(vm, sp, "GlobalShadows", hw_luau_bool(1));
	} else if (strcmp(sname, "Debris") == 0) {
		hw_luau_table_set_str(vm, sp, "AddItem", hw_luau_cfunc_val(debris_add_item_fn));
	} else if (strcmp(sname, "CollectionService") == 0) {
		hw_luau_table_set_str(vm, sp, "AddTag", hw_luau_cfunc_val(cs_add_tag_fn));
		hw_luau_table_set_str(vm, sp, "RemoveTag", hw_luau_cfunc_val(cs_remove_tag_fn));
		hw_luau_table_set_str(vm, sp, "HasTag", hw_luau_cfunc_val(cs_has_tag_fn));
		hw_luau_table_set_str(vm, sp, "GetTagged", hw_luau_cfunc_val(cs_get_tagged_fn));
		hw_luau_table_set_str(vm, sp, "GetTags", hw_luau_cfunc_val(cs_get_tags_fn));
		hw_luau_table_set_str(vm, sp, "GetInstanceAddedSignal", hw_luau_cfunc_val(cs_get_inst_added_sig_fn));
		hw_luau_table_set_str(vm, sp, "GetInstanceRemovedSignal", hw_luau_cfunc_val(cs_get_inst_removed_sig_fn));
	} else if (strcmp(sname, "DataStoreService") == 0) {
		hw_luau_table_set_str(vm, sp, "GetDataStore", hw_luau_cfunc_val(dss_get_datastore_fn));
		hw_luau_table_set_str(vm, sp, "GetOrderedDataStore", hw_luau_cfunc_val(dss_get_ordered_datastore_fn));
		hw_luau_table_set_str(vm, sp, "GetGlobalDataStore", hw_luau_cfunc_val(dss_get_datastore_fn));
		hw_luau_table_set_str(vm, sp, "ListDataStoresAsync", hw_luau_cfunc_val(dss_list_datastores_fn));
	} else if (strcmp(sname, "MemoryStoreService") == 0) {
		hw_luau_table_set_str(vm, sp, "GetSortedMap", hw_luau_cfunc_val(mss_get_sorted_map_fn));
		hw_luau_table_set_str(vm, sp, "GetQueue", hw_luau_cfunc_val(mss_get_queue_fn));
	} else if (strcmp(sname, "HttpService") == 0) {
		hw_luau_table_set_str(vm, sp, "HttpEnabled", hw_luau_bool(0));
		hw_luau_table_set_str(vm, sp, "JSONEncode", hw_luau_cfunc_val(http_json_encode_fn));
		hw_luau_table_set_str(vm, sp, "JSONDecode", hw_luau_cfunc_val(http_json_decode_fn));
		hw_luau_table_set_str(vm, sp, "GenerateGUID", hw_luau_cfunc_val(http_generate_guid_fn));
		hw_luau_table_set_str(vm, sp, "GetAsync", hw_luau_cfunc_val(http_blocked_fn));
		hw_luau_table_set_str(vm, sp, "PostAsync", hw_luau_cfunc_val(http_blocked_fn));
		hw_luau_table_set_str(vm, sp, "RequestAsync", hw_luau_cfunc_val(http_blocked_fn));
	} else if (strcmp(sname, "PhysicsService") == 0) {
		hw_luau_table_set_str(vm, sp, "RegisterCollisionGroup", hw_luau_cfunc_val(ps_register_group_fn));
		hw_luau_table_set_str(vm, sp, "CreateCollisionGroup", hw_luau_cfunc_val(ps_register_group_fn));
		hw_luau_table_set_str(vm, sp, "UnregisterCollisionGroup", hw_luau_cfunc_val(ps_unregister_group_fn));
		hw_luau_table_set_str(vm, sp, "IsCollisionGroupRegistered", hw_luau_cfunc_val(ps_is_registered_fn));
		hw_luau_table_set_str(vm, sp, "GetRegisteredCollisionGroups", hw_luau_cfunc_val(ps_get_groups_fn));
		hw_luau_table_set_str(vm, sp, "CollisionGroupSetCollidable", hw_luau_cfunc_val(ps_set_collidable_fn));
		hw_luau_table_set_str(vm, sp, "CollisionGroupsAreCollidable", hw_luau_cfunc_val(ps_are_collidable_fn));
	} else if (strcmp(sname, "MarketplaceService") == 0) {
		hw_luau_table_set_str(vm, sp, "UserOwnsGamePassAsync", hw_luau_cfunc_val(mp_user_owns_pass_fn));
		hw_luau_table_set_str(vm, sp, "PlayerOwnsAsset", hw_luau_cfunc_val(return_false_fn));
		hw_luau_table_set_str(vm, sp, "GetProductInfo", hw_luau_cfunc_val(return_empty_table_fn));
		hw_luau_table_set_str(vm, sp, "PromptPurchase", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, sp, "PromptGamePassPurchase", hw_luau_cfunc_val(mp_prompt_gamepass_fn));
		hw_luau_table_set_str(vm, sp, "PromptGamePassPurchaseFinished", make_signal(vm));
	} else if (strcmp(sname, "BadgeService") == 0) {
		hw_luau_table_set_str(vm, sp, "AwardBadge", hw_luau_cfunc_val(badge_award_fn));
		hw_luau_table_set_str(vm, sp, "UserHasBadgeAsync", hw_luau_cfunc_val(badge_has_fn));
		hw_luau_table_set_str(vm, sp, "UserHasBadge", hw_luau_cfunc_val(badge_has_fn));
		hw_luau_table_set_str(vm, sp, "GetBadgeInfoAsync", hw_luau_cfunc_val(return_empty_table_fn));
	} else if (strcmp(sname, "TeleportService") == 0) {
		hw_luau_table_set_str(vm, sp, "Teleport", hw_luau_cfunc_val(teleport_fn));
		hw_luau_table_set_str(vm, sp, "TeleportAsync", hw_luau_cfunc_val(teleport_async_fn));
		hw_luau_table_set_str(vm, sp, "TeleportToPlaceInstance", hw_luau_cfunc_val(teleport_fn));
	} else if (strcmp(sname, "PathfindingService") == 0) {
		hw_luau_table_set_str(vm, sp, "CreatePath", hw_luau_cfunc_val(path_create_fn));
	} else if (strcmp(sname, "MessagingService") == 0) {
		hw_luau_table_set_str(vm, sp, "PublishAsync", hw_luau_cfunc_val(msg_publish_async_fn));
		hw_luau_table_set_str(vm, sp, "SubscribeAsync", hw_luau_cfunc_val(msg_subscribe_async_fn));
	} else if (strcmp(sname, "Teams") == 0) {
		hw_luau_table_set_str(vm, sp, "GetTeams", hw_luau_cfunc_val(inst_get_children_fn));
	} else if (strcmp(sname, "Chat") == 0) {
		hw_luau_table_set_str(vm, sp, "Chat", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, sp, "FilterStringForBroadcast", hw_luau_cfunc_val(chat_filter_fn));
	} else if (strcmp(sname, "TextService") == 0) {
		hw_luau_table_set_str(vm, sp, "GetTextSize", hw_luau_cfunc_val(vec2_new_fn));
		hw_luau_table_set_str(vm, sp, "FilterStringAsync", hw_luau_cfunc_val(text_filter_string_async_fn));
	} else if (strcmp(sname, "UserInputService") == 0) {
		hw_luau_table_set_str(vm, sp, "TouchEnabled", hw_luau_bool(0));
		hw_luau_table_set_str(vm, sp, "KeyboardEnabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, sp, "MouseEnabled", hw_luau_bool(1));
		hw_luau_table_set_str(vm, sp, "GamepadEnabled", hw_luau_bool(0));
		hw_luau_table_set_str(vm, sp, "IsKeyDown", hw_luau_cfunc_val(return_false_fn));
		hw_luau_table_set_str(vm, sp, "InputBegan", make_signal(vm));
		hw_luau_table_set_str(vm, sp, "InputEnded", make_signal(vm));
		hw_luau_table_set_str(vm, sp, "InputChanged", make_signal(vm));
	} else if (strcmp(sname, "ContextActionService") == 0) {
		hw_luau_table_set_str(vm, sp, "BindAction", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, sp, "UnbindAction", hw_luau_cfunc_val(noop_fn));
	} else if (strcmp(sname, "GuiService") == 0) {
		hw_luau_table_set_str(vm, sp, "GetGuiInset", hw_luau_cfunc_val(vec2_new_fn));
	} else if (strcmp(sname, "Stats") == 0) {
		hw_luau_table_set_str(vm, sp, "InstanceCount", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, sp, "DataReceiveKbps", hw_luau_num(0.0));
		hw_luau_table_set_str(vm, sp, "DataSendKbps", hw_luau_num(0.0));
	} else if (strcmp(sname, "SoundService") == 0) {
		hw_luau_table_set_str(vm, sp, "PlayLocalSound", hw_luau_cfunc_val(noop_fn));
	} else if (strcmp(sname, "LocalizationService") == 0) {
		hw_luau_table_set_str(vm, sp, "SystemLocaleId", str_val(vm, "en-us"));
		hw_luau_table_set_str(vm, sp, "RobloxLocaleId", str_val(vm, "en-us"));
		hw_luau_table_set_str(vm, sp, "GetTranslatorForPlayerAsync",
		                      hw_luau_cfunc_val(loc_get_translator_for_player_fn));
		hw_luau_table_set_str(vm, sp, "GetTranslatorForLocaleAsync",
		                      hw_luau_cfunc_val(loc_get_translator_for_locale_fn));
	}

	set_instance_parent(vm, svc, hw_luau_table_val(rc->game));
	hw_luau_table_set_str(vm, rc->services, sname, hw_luau_table_val(svc));
	return hw_luau_table_val(svc);
}

static int inst_get_service_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[1].type != HW_LUAU_STR) return 0;
	*out = get_or_create_service(vm, hw_luau_str_data(a[1].as.s));
	return 0;
}

static int inst_index_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || a[1].type != HW_LUAU_STR) return 0;
	const char *k = hw_luau_str_data(a[1].as.s);
	if (strcmp(k, "Parent") == 0 || strcmp(k, "parent") == 0) {
		*out = hw_luau_table_get_str(a[0].as.t, "_parent");
		return 0;
	}
	if (a[0].as.t == rc->workspace && strcmp(k, "DistributedGameTime") == 0) {
		*out = hw_luau_num(hw_luau_vm_sim_time(vm));
		return 0;
	}
	// Read mutable properties from the _props backing table so __newindex always fires on write.
	hw_luau_val pv = hw_luau_table_get_str(a[0].as.t, "_props");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val prop_v = hw_luau_table_get_str(pv.as.t, k);
		if (prop_v.type != HW_LUAU_NIL) {
			*out = prop_v;
			return 0;
		}
	}
	// Lazy lifecycle signals on any Instance.
	if (strcmp(k, "ChildAdded") == 0 || strcmp(k, "ChildRemoved") == 0 || strcmp(k, "DescendantAdded") == 0 ||
	    strcmp(k, "DescendantRemoving") == 0 || strcmp(k, "AncestryChanged") == 0 || strcmp(k, "Changed") == 0 ||
	    strcmp(k, "Destroying") == 0) {
		hw_luau_val sig = make_signal(vm);
		inst_set_prop(vm, a[0].as.t, k, sig);
		*out = sig;
		return 0;
	}
	hw_luau_val m = hw_luau_table_get_str(rc->inst_methods, k);
	if (m.type != HW_LUAU_NIL) {
		*out = m;
		return 0;
	}
	hw_luau_val child = hw_luau_roblox_find_child(a[0], k);
	if (child.type != HW_LUAU_NIL) {
		*out = child;
		return 0;
	}
	// Allow game.Players, game.Lighting, game.ReplicatedStorage, etc. on DataModel directly!
	if (a[0].as.t == rc->game) {
		if (strcmp(k, "Players") == 0 || strcmp(k, "Lighting") == 0 || strcmp(k, "ReplicatedStorage") == 0 ||
		    strcmp(k, "ReplicatedFirst") == 0 || strcmp(k, "ServerStorage") == 0 ||
		    strcmp(k, "ServerScriptService") == 0 || strcmp(k, "StarterGui") == 0 || strcmp(k, "StarterPack") == 0 ||
		    strcmp(k, "StarterPlayer") == 0 || strcmp(k, "SoundService") == 0 || strcmp(k, "Debris") == 0 ||
		    strcmp(k, "Teams") == 0 || strcmp(k, "Chat") == 0 || strcmp(k, "HttpService") == 0 ||
		    strcmp(k, "CollectionService") == 0 || strcmp(k, "DataStoreService") == 0 ||
		    strcmp(k, "UserInputService") == 0) {
			*out = get_or_create_service(vm, k);
			return 0;
		}
	}
	return 0;
}

static int inst_newindex_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 3 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *props = inst_props_tbl(a[0].as.t);
	if (a[1].type == HW_LUAU_STR) {
		const char *k = hw_luau_str_data(a[1].as.s);
		if (strcmp(k, "Parent") == 0 || strcmp(k, "parent") == 0) {
			set_instance_parent(vm, a[0].as.t, a[2]);
			emit_mut(rc, HW_LUAU_MUT_PARENT, a[0], "Parent", a[2], NULL, 0);
			return 0;
		}
		if (strcmp(k, "Position") == 0 && is_type(a[2], "Vector3")) {
			hw_luau_table_set(vm, props, a[1], a[2]);
			hw_luau_val old_cf = hw_luau_table_get_str(props, "CFrame");
			double rx = 0.0, ry = 0.0, rz = 0.0;
			if (is_type(old_cf, "CFrame")) {
				rx = tbl_num(old_cf.as.t, "_rx", 0.0);
				ry = tbl_num(old_cf.as.t, "_ry", 0.0);
				rz = tbl_num(old_cf.as.t, "_rz", 0.0);
			}
			hw_luau_val ncf = make_cframe(vm, tbl_num(a[2].as.t, "X", 0.0), tbl_num(a[2].as.t, "Y", 0.0),
			                              tbl_num(a[2].as.t, "Z", 0.0), rx, ry, rz);
			hw_luau_table_set_str(vm, props, "CFrame", ncf);
			emit_mut(rc, HW_LUAU_MUT_PROP, a[0], k, a[2], NULL, 0);
			hw_luau_val ch_sig = inst_get_prop(a[0].as.t, "Changed");
			if (ch_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, ch_sig, &a[1], 1);
			return 0;
		}
		if (strcmp(k, "CFrame") == 0 && is_type(a[2], "CFrame")) {
			hw_luau_table_set(vm, props, a[1], a[2]);
			hw_luau_val npos = make_vec3(vm, tbl_num(a[2].as.t, "X", 0.0), tbl_num(a[2].as.t, "Y", 0.0),
			                             tbl_num(a[2].as.t, "Z", 0.0));
			hw_luau_table_set_str(vm, props, "Position", npos);
			emit_mut(rc, HW_LUAU_MUT_PROP, a[0], k, a[2], NULL, 0);
			hw_luau_val ch_sig = inst_get_prop(a[0].as.t, "Changed");
			if (ch_sig.type == HW_LUAU_TABLE) (void)signal_fire(vm, ch_sig, &a[1], 1);
			return 0;
		}
	}
	hw_luau_table_set(vm, props, a[1], a[2]);
	if (a[1].type == HW_LUAU_STR) {
		const char *k = hw_luau_str_data(a[1].as.s);
		if (strcmp(k, "Name") == 0) {
			hw_luau_val pv = hw_luau_table_get_str(a[0].as.t, "_parent");
			if (pv.type == HW_LUAU_TABLE && pv.as.t) notify_wait_for_child(vm, pv.as.t, a[0].as.t);
		}
		emit_mut(rc, HW_LUAU_MUT_PROP, a[0], k, a[2], NULL, 0);
	}
	hw_luau_val ch_sig = inst_get_prop(a[0].as.t, "Changed");
	if (ch_sig.type == HW_LUAU_TABLE && a[1].type == HW_LUAU_STR) {
		(void)signal_fire(vm, ch_sig, &a[1], 1);
	}
	return 0;
}

static int inst_tostring_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		hw_luau_val nm = inst_get_prop(a[0].as.t, "Name");
		if (nm.type == HW_LUAU_STR) {
			*out = nm;
			return 0;
		}
	}
	*out = str_val(vm, "Instance");
	return 0;
}

static int instance_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	const char *cls = (n >= 1 && a[0].type == HW_LUAU_STR) ? hw_luau_str_data(a[0].as.s) : "Part";
	hw_luau_table *inst = make_instance(vm, cls, cls);
	if (!inst) return -1;
	hw_luau_val inst_v = hw_luau_table_val(inst);
	emit_mut(rc, HW_LUAU_MUT_CREATE, inst_v, cls, n >= 2 ? a[1] : hw_luau_nil(), NULL, 0);
	if (n >= 2 && a[1].type == HW_LUAU_TABLE) set_instance_parent(vm, inst, a[1]);
	*out = inst_v;
	return 0;
}

// ---- Legacy 2006-2017 LoadLibrary (RbxUtility / RbxGui / RbxStamper) & Globals ----------------

static int rbxutil_create_apply_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	// Called via RbxUtility.Create("Part"){ Name = "Foo", Parent = workspace }
	// Upvalue-less: we return a callable table { _cls = cls } with __call!
	if (n < 1 || a[0].type != HW_LUAU_TABLE) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_val clsv = hw_luau_table_get_str(a[0].as.t, "_cls");
	const char *cls = clsv.type == HW_LUAU_STR ? hw_luau_str_data(clsv.as.s) : "Part";
	hw_luau_table *inst = make_instance(vm, cls, cls);
	if (!inst) return -1;
	hw_luau_val parent_val = hw_luau_nil();
	if (n >= 2 && a[1].type == HW_LUAU_TABLE && a[1].as.t) {
		size_t cur = 0;
		hw_luau_val k, v;
		while (hw_luau_table_next(vm, a[1].as.t, &cur, &k, &v)) {
			if (k.type == HW_LUAU_STR) {
				if (strcmp(hw_luau_str_data(k.as.s), "Parent") == 0) {
					parent_val = v;
				} else {
					hw_luau_table_set(vm, inst_props_tbl(inst), k, v);
				}
			} else if (k.type == HW_LUAU_NUM && v.type == HW_LUAU_TABLE && v.as.t) {
				set_instance_parent(vm, v.as.t, hw_luau_table_val(inst));
			}
		}
	}
	if (parent_val.type == HW_LUAU_TABLE) set_instance_parent(vm, inst, parent_val);
	*out = hw_luau_table_val(inst);
	return 0;
}

static int rbxutil_create_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *cls = str_arg(a, n, 0, "Part");
	hw_luau_table *ctor = hw_luau_table_new(vm);
	hw_luau_table *mt = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, ctor, "_cls", str_val(vm, cls));
	hw_luau_table_set_str(vm, mt, "__call", hw_luau_cfunc_val(rbxutil_create_apply_fn));
	hw_luau_table_set_metatable(ctor, mt);
	*out = hw_luau_table_val(ctor);
	return 0;
}

static int rbxutil_create_signal_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = make_signal(vm);
	return 0;
}

static int rbxgui_stub_frame_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = hw_luau_table_val(make_instance(vm, "Frame", "RbxGuiWidget"));
	return 0;
}

static int rbx_load_library_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	const char *name = str_arg(a, n, 0, "");
	hw_luau_table *lib = hw_luau_table_new(vm);
	if (strcmp(name, "RbxUtility") == 0) {
		hw_luau_table_set_str(vm, lib, "Create", hw_luau_cfunc_val(rbxutil_create_fn));
		hw_luau_table_set_str(vm, lib, "CreateSignal", hw_luau_cfunc_val(rbxutil_create_signal_fn));
		hw_luau_table_set_str(vm, lib, "EncodeJSON", hw_luau_cfunc_val(http_json_encode_fn));
		hw_luau_table_set_str(vm, lib, "DecodeJSON", hw_luau_cfunc_val(http_json_decode_fn));
		hw_luau_table_set_str(vm, lib, "SelectTerrainRegion", hw_luau_cfunc_val(noop_fn));
	} else if (strcmp(name, "RbxGui") == 0) {
		hw_luau_table_set_str(vm, lib, "CreateSlider", hw_luau_cfunc_val(rbxgui_stub_frame_fn));
		hw_luau_table_set_str(vm, lib, "CreateDropDownMenu", hw_luau_cfunc_val(rbxgui_stub_frame_fn));
		hw_luau_table_set_str(vm, lib, "CreateScrollingFrame", hw_luau_cfunc_val(rbxgui_stub_frame_fn));
		hw_luau_table_set_str(vm, lib, "CreateStyledMessageDialog", hw_luau_cfunc_val(rbxgui_stub_frame_fn));
	} else if (strcmp(name, "RbxStamper") == 0) {
		hw_luau_table_set_str(vm, lib, "GetStampModel", hw_luau_cfunc_val(noop_fn));
		hw_luau_table_set_str(vm, lib, "SetupStamperDragger", hw_luau_cfunc_val(noop_fn));
	}
	*out = hw_luau_table_val(lib);
	return 0;
}

static int rbx_version_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = str_val(vm, "0.640.0.6400000");
	return 0;
}

static int rbx_settings_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	hw_luau_table *s = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, s, "Rendering", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, s, "Physics", hw_luau_table_val(hw_luau_table_new(vm)));
	hw_luau_table_set_str(vm, s, "Network", hw_luau_table_val(hw_luau_table_new(vm)));
	*out = hw_luau_table_val(s);
	return 0;
}

// ---- TweenService -----------------------------------------------------------------------------

static int tweeninfo_new_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return -1;
	hw_luau_table_set_str(vm, t, "Time", hw_luau_num(num_arg(a, n, 0, 1.0)));
	if (n >= 2) hw_luau_table_set_str(vm, t, "EasingStyle", a[1]);
	if (n >= 3) hw_luau_table_set_str(vm, t, "EasingDirection", a[2]);
	hw_luau_table_set_str(vm, t, "RepeatCount", hw_luau_num(num_arg(a, n, 3, 0.0)));
	hw_luau_table_set_str(vm, t, "Reverses", hw_luau_bool(bool_arg(a, n, 4, 0)));
	hw_luau_table_set_str(vm, t, "DelayTime", hw_luau_num(num_arg(a, n, 5, 0.0)));
	hw_luau_table_set_metatable(t, rc->tweeninfo_mt);
	*out = hw_luau_table_val(t);
	return 0;
}

static int parse_easing_style(hw_luau_val v) {
	if (v.type == HW_LUAU_TABLE && v.as.t) {
		hw_luau_val nm = hw_luau_table_get_str(v.as.t, "Name");
		if (nm.type == HW_LUAU_STR && nm.as.s) {
			const char *s = hw_luau_str_data(nm.as.s);
			if (strcmp(s, "Linear") == 0) return TW_STYLE_LINEAR;
			if (strcmp(s, "Sine") == 0) return TW_STYLE_SINE;
			if (strcmp(s, "Back") == 0) return TW_STYLE_BACK;
			if (strcmp(s, "Bounce") == 0) return TW_STYLE_BOUNCE;
			return TW_STYLE_QUAD;
		}
	}
	return TW_STYLE_QUAD;
}

static int parse_easing_dir(hw_luau_val v) {
	if (v.type == HW_LUAU_TABLE && v.as.t) {
		hw_luau_val nm = hw_luau_table_get_str(v.as.t, "Name");
		if (nm.type == HW_LUAU_STR && nm.as.s) {
			const char *s = hw_luau_str_data(nm.as.s);
			if (strcmp(s, "In") == 0) return TW_DIR_IN;
			if (strcmp(s, "InOut") == 0) return TW_DIR_INOUT;
			return TW_DIR_OUT;
		}
	}
	return TW_DIR_OUT;
}

static double bounce_out(double t) {
	if (t < 1.0 / 2.75) return 7.5625 * t * t;
	if (t < 2.0 / 2.75) {
		t -= 1.5 / 2.75;
		return 7.5625 * t * t + 0.75;
	}
	if (t < 2.5 / 2.75) {
		t -= 2.25 / 2.75;
		return 7.5625 * t * t + 0.9375;
	}
	t -= 2.625 / 2.75;
	return 7.5625 * t * t + 0.984375;
}

static double ease_base(double t, int style) {
	static const double k_pi = 3.14159265358979323846;
	static const double k_c1 = 1.70158;
	static const double k_c3 = 2.70158;
	switch (style) {
	case TW_STYLE_LINEAR:
		return t;
	case TW_STYLE_SINE:
		return 1.0 - hw_luau_cos((t * k_pi) * 0.5);
	case TW_STYLE_BACK:
		return k_c3 * t * t * t - k_c1 * t * t;
	case TW_STYLE_BOUNCE:
		return 1.0 - bounce_out(1.0 - t);
	case TW_STYLE_QUAD:
	default:
		return t * t;
	}
}

static double tween_ease(double t, int style, int dir) {
	if (t <= 0.0) return 0.0;
	if (t >= 1.0) return 1.0;
	if (style == TW_STYLE_LINEAR) return t;
	if (dir == TW_DIR_IN) return ease_base(t, style);
	if (dir == TW_DIR_OUT) return 1.0 - ease_base(1.0 - t, style);
	if (t < 0.5) return 0.5 * ease_base(t * 2.0, style);
	return 1.0 - 0.5 * ease_base((1.0 - t) * 2.0, style);
}

static int tween_play_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	for (size_t i = 0; i < rc->tween_count; i++) {
		if (rc->tweens[i].tween_obj == a[0].as.t) {
			active_tween *tw = &rc->tweens[i];
			tw->elapsed = 0.0;
			tw->delay_left = tw->delay_time;
			tw->repeats_done = 0;
			tw->reversing = 0;
			tw->active = 1;
			tw->starts = hw_luau_table_new(vm);
			if (tw->starts) {
				size_t cur = 0;
				hw_luau_val k, v;
				while (hw_luau_table_next(vm, tw->goals, &cur, &k, &v)) {
					if (k.type == HW_LUAU_STR) {
						hw_luau_table_set(vm, tw->starts, k,
						                  hw_luau_table_get(inst_props_tbl(tw->target), k));
					}
				}
			}
			break;
		}
	}
	return 0;
}

static int tween_cancel_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	for (size_t i = 0; i < rc->tween_count; i++) {
		if (rc->tweens[i].tween_obj == a[0].as.t) {
			rc->tweens[i].active = 0;
			break;
		}
	}
	return 0;
}

static int tween_service_create_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	*out = hw_luau_nil();
	if (n < 4 || a[1].type != HW_LUAU_TABLE || a[2].type != HW_LUAU_TABLE || a[3].type != HW_LUAU_TABLE) return 0;
	if (rc->tween_count >= MAX_ACTIVE_TWEENS) return 0;
	if (rc->tween_count == rc->tween_cap) {
		size_t ncap = rc->tween_cap ? rc->tween_cap * 2 : 8;
		active_tween *nt = hw_luau_realloc(vm, rc->tweens, rc->tween_cap * sizeof(active_tween),
		                                   ncap * sizeof(active_tween));
		if (!nt) return -1;
		rc->tweens = nt;
		rc->tween_cap = ncap;
	}
	hw_luau_table *tw_obj = hw_luau_table_new(vm);
	if (!tw_obj) return -1;
	hw_luau_table_set_str(vm, tw_obj, "Completed", make_signal(vm));
	hw_luau_table_set_metatable(tw_obj, rc->tween_mt);
	active_tween *tw = &rc->tweens[rc->tween_count++];
	memset(tw, 0, sizeof(*tw));
	tw->tween_obj = tw_obj;
	tw->target = a[1].as.t;
	tw->goals = a[3].as.t;
	tw->duration = tbl_num(a[2].as.t, "Time", 1.0);
	tw->delay_time = tbl_num(a[2].as.t, "DelayTime", 0.0);
	if (tw->delay_time < 0.0) tw->delay_time = 0.0;
	tw->easing_style = parse_easing_style(hw_luau_table_get_str(a[2].as.t, "EasingStyle"));
	tw->easing_dir = parse_easing_dir(hw_luau_table_get_str(a[2].as.t, "EasingDirection"));
	tw->repeat_count = (int)tbl_num(a[2].as.t, "RepeatCount", 0.0);
	tw->reverses = hw_luau_val_truthy(hw_luau_table_get_str(a[2].as.t, "Reverses"));
	tw->active = 0;
	*out = hw_luau_table_val(tw_obj);
	return 0;
}

static void step_tweens(hw_luau_vm *vm, roblox_ctx *rc, double dt) {
	if (dt < 0.0) dt = 0.0;
	for (size_t i = 0; i < rc->tween_count; i++) {
		active_tween *tw = &rc->tweens[i];
		if (!tw->active || !tw->target || !tw->goals || !tw->starts) continue;
		if (tw->delay_left > 0.0) {
			tw->delay_left -= dt;
			if (tw->delay_left > 1e-12) continue;
			dt = -tw->delay_left;
			tw->delay_left = 0.0;
		}
		tw->elapsed += dt;
		double raw = tw->duration > 0.0 ? (tw->elapsed / tw->duration) : 1.0;
		int phase_done = (raw >= 1.0 - 1e-12);
		if (raw > 1.0) raw = 1.0;
		double t = tw->reversing ? (1.0 - raw) : raw;
		double alpha = tween_ease(t, tw->easing_style, tw->easing_dir);
		size_t cur = 0;
		hw_luau_val k, g;
		while (hw_luau_table_next(vm, tw->goals, &cur, &k, &g)) {
			if (k.type != HW_LUAU_STR) continue;
			hw_luau_val s = hw_luau_table_get(tw->starts, k);
			hw_luau_val out_v = hw_luau_nil();
			if (g.type == HW_LUAU_NUM && s.type == HW_LUAU_NUM) {
				out_v = hw_luau_num(s.as.n + (g.as.n - s.as.n) * alpha);
			} else if (is_type(g, "Vector3") && is_type(s, "Vector3")) {
				hw_luau_val args[3] = {s, g, hw_luau_num(alpha)};
				vec3_lerp_fn(vm, args, 3, &out_v);
			} else if (is_type(g, "CFrame") && is_type(s, "CFrame")) {
				hw_luau_val args[3] = {s, g, hw_luau_num(alpha)};
				cframe_lerp_fn(vm, args, 3, &out_v);
			} else if (is_type(g, "Color3") && is_type(s, "Color3")) {
				hw_luau_val args[3] = {s, g, hw_luau_num(alpha)};
				color3_lerp_fn(vm, args, 3, &out_v);
			}
			if (out_v.type != HW_LUAU_NIL) {
				hw_luau_table_set(vm, inst_props_tbl(tw->target), k, out_v);
				emit_mut(rc, HW_LUAU_MUT_PROP, hw_luau_table_val(tw->target), hw_luau_str_data(k.as.s),
				         out_v, NULL, 0);
			}
		}
		if (phase_done) {
			if (tw->reverses && !tw->reversing) {
				tw->reversing = 1;
				tw->elapsed = 0.0;
				continue;
			}
			tw->reversing = 0;
			if (tw->repeat_count < 0 || tw->repeats_done < tw->repeat_count) {
				tw->repeats_done++;
				tw->elapsed = 0.0;
				tw->delay_left = tw->delay_time;
				continue;
			}
			tw->active = 0;
			hw_luau_val completed = hw_luau_table_get_str(tw->tween_obj, "Completed");
			(void)signal_fire(vm, completed, NULL, 0);
		}
	}
}

hw_luau_err hw_luau_roblox_step_tweens(hw_luau_vm *vm, double dt) {
	if (!vm) return HW_LUAU_ERR_INVALID;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return HW_LUAU_ERR_INVALID;
	step_tweens(vm, rc, dt);
	return hw_luau_vm_status(vm);
}

// ---- Deterministic Time & Task Scheduler ------------------------------------------------------

static int rbx_sim_time_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)a;
	(void)n;
	*out = hw_luau_num(hw_luau_vm_sim_time(vm));
	return 0;
}

static int rbx_wait_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	roblox_ctx *rc = get_ctx(vm);
	double dt = hw_luau_vm_dt(vm);
	double floor_dt = (rc && rc->wait_default_dt > 0.0) ? rc->wait_default_dt : 0.0;
	if (dt <= 0.0 && floor_dt > 0.0) dt = floor_dt;
	if (n >= 1 && a[0].type == HW_LUAU_NUM) {
		// Mirror Roblox's float32 range check without losing double precision on 0.05/0.1.
		float f = (float)a[0].as.n;
		if (f == f && f < 3.4e38f && f > -3.4e38f) {
			double req = a[0].as.n;
			if (req > dt) dt = req;
		}
	} else if (floor_dt > dt) {
		dt = floor_dt;
	}
	if (hw_luau_vm_yield_wait(vm, dt)) {
		*out = hw_luau_nil();
		return 0;
	}
	*out = hw_luau_num(dt);
	return 0;
}

static int task_wait_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	double dt = hw_luau_vm_dt(vm);
	if (n >= 1 && a[0].type == HW_LUAU_NUM) {
		double req = a[0].as.n;
		if (req == req && req > dt && req < 3.4e38) dt = req;
	}
	if (hw_luau_vm_yield_wait(vm, dt)) {
		*out = hw_luau_nil();
		return 0;
	}
	*out = hw_luau_num(dt);
	return 0;
}

static int rbx_require_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "require expects a ModuleScript");
		return -1;
	}
	hw_luau_table *mod = a[0].as.t;
	hw_luau_val cn = hw_luau_table_get_str(mod, "ClassName");
	if (cn.type != HW_LUAU_STR || strcmp(hw_luau_str_data(cn.as.s), "ModuleScript") != 0) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "require expects a ModuleScript");
		return -1;
	}
	hw_luau_val cached = hw_luau_table_get_str(mod, "_module_cached");
	if (hw_luau_val_truthy(cached)) {
		*out = hw_luau_table_get_str(mod, "_module_value");
		return 0;
	}
	hw_luau_val loading = hw_luau_table_get_str(mod, "_module_loading");
	if (hw_luau_val_truthy(loading)) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "circular require detected");
		return -1;
	}
	hw_luau_val src_v = inst_get_prop(mod, "Source");
	const char *src = (src_v.type == HW_LUAU_STR && src_v.as.s) ? hw_luau_str_data(src_v.as.s) : "";
	size_t src_len = (src_v.type == HW_LUAU_STR && src_v.as.s) ? hw_luau_str_len(src_v.as.s) : 0;

	hw_luau_val nm_v = inst_get_prop(mod, "Name");
	const char *mod_name = (nm_v.type == HW_LUAU_STR && nm_v.as.s) ? hw_luau_str_data(nm_v.as.s) : "ModuleScript";

	char compile_err[256];
	compile_err[0] = '\0';
	hw_luau_program *prog = hw_luau_compile(src, src_len, compile_err, sizeof(compile_err));
	if (!prog) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_SYNTAX, "%s: %s", mod_name,
		                     compile_err[0] ? compile_err : "module compile error");
		return -1;
	}

	hw_luau_table *env = hw_luau_table_new(vm);
	if (!env) {
		hw_luau_program_free(prog);
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "require out of memory");
		return -1;
	}
	hw_luau_table_set_str(vm, env, "script", a[0]);

	hw_luau_table_set_str(vm, mod, "_module_loading", hw_luau_bool(1));
	hw_luau_val res = hw_luau_nil();
	hw_luau_err err = hw_luau_vm_exec_program_env(vm, prog, mod_name, env, &res);
	hw_luau_program_free(prog);
	hw_luau_table_set_str(vm, mod, "_module_loading", hw_luau_bool(0));

	if (err != HW_LUAU_OK) return -1;

	hw_luau_table_set_str(vm, mod, "_module_cached", hw_luau_bool(1));
	hw_luau_table_set_str(vm, mod, "_module_value", res);
	*out = res;
	return 0;
}

static int enqueue_task(hw_luau_vm *vm, double delay_sec, hw_luau_val fn, const hw_luau_val *args, int nargs) {
	roblox_ctx *rc = get_ctx(vm);
	if (delay_sec < 0.0) delay_sec = 0.0;
	sched_task *slot = NULL;
	for (size_t i = 0; i < rc->task_count; i++) {
		if (!rc->tasks[i].active) {
			slot = &rc->tasks[i];
			break;
		}
	}
	if (!slot) {
		if (rc->task_count >= MAX_SCHED_TASKS) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "task queue full");
			return -1;
		}
		if (rc->task_count == rc->task_cap) {
			size_t ncap = rc->task_cap ? rc->task_cap * 2 : 16;
			sched_task *nt = hw_luau_realloc(vm, rc->tasks, rc->task_cap * sizeof(sched_task),
			                                 ncap * sizeof(sched_task));
			if (!nt) return -1;
			rc->tasks = nt;
			rc->task_cap = ncap;
		}
		slot = &rc->tasks[rc->task_count++];
	}
	slot->fn = fn;
	slot->nargs = nargs < MAX_SCHED_ARGS ? nargs : MAX_SCHED_ARGS;
	for (int i = 0; i < slot->nargs; i++) slot->args[i] = args[i];
	slot->fire_time = hw_luau_vm_sim_time(vm) + delay_sec;
	slot->active = 1;
	return 0;
}

static int rbx_spawn_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1) return 0;
	return enqueue_task(vm, 0.0, a[0], a + 1, n - 1);
}

static int rbx_delay_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2) return 0;
	return enqueue_task(vm, num_arg(a, n, 0, 0.0), a[1], a + 2, n - 2);
}

static int task_spawn_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1) return 0;
	hw_luau_err rc = hw_luau_vm_spawn_thread(vm, a[0], a + 1, n - 1, out);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

// ---- Registration & Host API ------------------------------------------------------------------

static hw_luau_table *make_type_mt(hw_luau_vm *vm, const char *tname) {
	hw_luau_table *mt = hw_luau_table_new(vm);
	if (mt) hw_luau_table_set_str(vm, mt, "__type", str_val(vm, tname));
	return mt;
}

int hw_luau_roblox_register(hw_luau_vm *vm) {
	if (!vm) return -1;
	roblox_ctx *rc = hw_luau_alloc(vm, sizeof(*rc));
	if (!rc) return -1;
	hw_luau_vm_set_host_ctx(vm, rc, roblox_ctx_free);

	// Vector2
	rc->vec2_mt = make_type_mt(vm, "Vector2");
	hw_luau_table_set_str(vm, rc->vec2_mt, "__index", hw_luau_cfunc_val(vec2_index_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__add", hw_luau_cfunc_val(vec2_add_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__sub", hw_luau_cfunc_val(vec2_sub_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__mul", hw_luau_cfunc_val(vec2_mul_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__div", hw_luau_cfunc_val(vec2_div_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__unm", hw_luau_cfunc_val(vec2_unm_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__eq", hw_luau_cfunc_val(vec2_eq_fn));
	hw_luau_table_set_str(vm, rc->vec2_mt, "__tostring", hw_luau_cfunc_val(vec2_tostring_fn));
	hw_luau_table *v2_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, v2_lib, "new", hw_luau_cfunc_val(vec2_new_fn));
	hw_luau_table_set_str(vm, v2_lib, "zero", make_vec2(vm, 0.0, 0.0));
	hw_luau_table_set_str(vm, v2_lib, "one", make_vec2(vm, 1.0, 1.0));
	hw_luau_table_set_str(vm, v2_lib, "xAxis", make_vec2(vm, 1.0, 0.0));
	hw_luau_table_set_str(vm, v2_lib, "yAxis", make_vec2(vm, 0.0, 1.0));
	hw_luau_vm_set_global(vm, "Vector2", hw_luau_table_val(v2_lib));

	// Vector3
	rc->vec3_mt = make_type_mt(vm, "Vector3");
	hw_luau_table_set_str(vm, rc->vec3_mt, "__index", hw_luau_cfunc_val(vec3_index_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__add", hw_luau_cfunc_val(vec3_add_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__sub", hw_luau_cfunc_val(vec3_sub_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__mul", hw_luau_cfunc_val(vec3_mul_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__div", hw_luau_cfunc_val(vec3_div_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__unm", hw_luau_cfunc_val(vec3_unm_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__eq", hw_luau_cfunc_val(vec3_eq_fn));
	hw_luau_table_set_str(vm, rc->vec3_mt, "__tostring", hw_luau_cfunc_val(vec3_tostring_fn));
	hw_luau_table *vec3_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, vec3_lib, "new", hw_luau_cfunc_val(vec3_new_fn));
	hw_luau_table_set_str(vm, vec3_lib, "zero", make_vec3(vm, 0.0, 0.0, 0.0));
	hw_luau_table_set_str(vm, vec3_lib, "one", make_vec3(vm, 1.0, 1.0, 1.0));
	hw_luau_table_set_str(vm, vec3_lib, "xAxis", make_vec3(vm, 1.0, 0.0, 0.0));
	hw_luau_table_set_str(vm, vec3_lib, "yAxis", make_vec3(vm, 0.0, 1.0, 0.0));
	hw_luau_table_set_str(vm, vec3_lib, "zAxis", make_vec3(vm, 0.0, 0.0, 1.0));
	hw_luau_vm_set_global(vm, "Vector3", hw_luau_table_val(vec3_lib));

	// CFrame
	rc->cframe_mt = make_type_mt(vm, "CFrame");
	hw_luau_table_set_str(vm, rc->cframe_mt, "__index", hw_luau_cfunc_val(cframe_index_fn));
	hw_luau_table_set_str(vm, rc->cframe_mt, "__mul", hw_luau_cfunc_val(cframe_mul_fn));
	hw_luau_table_set_str(vm, rc->cframe_mt, "__add", hw_luau_cfunc_val(cframe_add_fn));
	hw_luau_table_set_str(vm, rc->cframe_mt, "__sub", hw_luau_cfunc_val(cframe_sub_fn));
	hw_luau_table *cf_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, cf_lib, "new", hw_luau_cfunc_val(cframe_new_fn));
	hw_luau_table_set_str(vm, cf_lib, "Angles", hw_luau_cfunc_val(cframe_angles_fn));
	hw_luau_table_set_str(vm, cf_lib, "fromEulerAnglesXYZ", hw_luau_cfunc_val(cframe_angles_fn));
	hw_luau_table_set_str(vm, cf_lib, "fromEulerAnglesYXZ", hw_luau_cfunc_val(cframe_angles_fn));
	hw_luau_table_set_str(vm, cf_lib, "fromOrientation", hw_luau_cfunc_val(cframe_angles_fn));
	hw_luau_table_set_str(vm, cf_lib, "lookAt", hw_luau_cfunc_val(cframe_lookat_fn));
	hw_luau_table_set_str(vm, cf_lib, "identity", make_cframe(vm, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0));
	hw_luau_vm_set_global(vm, "CFrame", hw_luau_table_val(cf_lib));

	// Color3 & BrickColor
	hw_luau_table *c3_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, c3_methods, "Lerp", hw_luau_cfunc_val(color3_lerp_fn));
	rc->color3_mt = make_type_mt(vm, "Color3");
	hw_luau_table_set_str(vm, rc->color3_mt, "__index", hw_luau_table_val(c3_methods));
	hw_luau_table_set_str(vm, rc->color3_mt, "__eq", hw_luau_cfunc_val(color3_eq_fn));
	hw_luau_table *c3_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, c3_lib, "new", hw_luau_cfunc_val(color3_new_fn));
	hw_luau_table_set_str(vm, c3_lib, "fromRGB", hw_luau_cfunc_val(color3_from_rgb_fn));
	hw_luau_table_set_str(vm, c3_lib, "fromHSV", hw_luau_cfunc_val(color3_from_hsv_fn));
	hw_luau_table_set_str(vm, c3_lib, "fromHex", hw_luau_cfunc_val(color3_from_hex_fn));
	hw_luau_vm_set_global(vm, "Color3", hw_luau_table_val(c3_lib));

	rc->brickcolor_mt = make_type_mt(vm, "BrickColor");
	hw_luau_table_set_str(vm, rc->brickcolor_mt, "__eq", hw_luau_cfunc_val(brickcolor_eq_fn));
	hw_luau_table_set_str(vm, rc->brickcolor_mt, "__tostring", hw_luau_cfunc_val(brickcolor_tostring_fn));
	hw_luau_table *bc_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, bc_lib, "new", hw_luau_cfunc_val(brickcolor_new_fn));
	hw_luau_table_set_str(vm, bc_lib, "Random", hw_luau_cfunc_val(brickcolor_random_fn));
	hw_luau_table_set_str(vm, bc_lib, "random", hw_luau_cfunc_val(brickcolor_random_fn));
	hw_luau_vm_set_global(vm, "BrickColor", hw_luau_table_val(bc_lib));

	// UDim, UDim2, Rect, Ray, Region3, NumberRange, NumberSequence, ColorSequence, Params
	rc->udim_mt = make_type_mt(vm, "UDim");
	hw_luau_table *u1_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, u1_lib, "new", hw_luau_cfunc_val(udim_new_fn));
	hw_luau_vm_set_global(vm, "UDim", hw_luau_table_val(u1_lib));

	rc->udim2_mt = make_type_mt(vm, "UDim2");
	hw_luau_table *u2_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, u2_lib, "new", hw_luau_cfunc_val(udim2_new_fn));
	hw_luau_table_set_str(vm, u2_lib, "fromScale", hw_luau_cfunc_val(udim2_from_scale_fn));
	hw_luau_table_set_str(vm, u2_lib, "fromOffset", hw_luau_cfunc_val(udim2_from_offset_fn));
	hw_luau_vm_set_global(vm, "UDim2", hw_luau_table_val(u2_lib));

	rc->rect_mt = make_type_mt(vm, "Rect");
	hw_luau_table *rect_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, rect_lib, "new", hw_luau_cfunc_val(rect_new_fn));
	hw_luau_vm_set_global(vm, "Rect", hw_luau_table_val(rect_lib));

	rc->ray_mt = make_type_mt(vm, "Ray");
	hw_luau_table *ray_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, ray_lib, "new", hw_luau_cfunc_val(ray_new_fn));
	hw_luau_vm_set_global(vm, "Ray", hw_luau_table_val(ray_lib));

	rc->region3_mt = make_type_mt(vm, "Region3");
	hw_luau_table *reg3_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, reg3_lib, "new", hw_luau_cfunc_val(region3_new_fn));
	hw_luau_vm_set_global(vm, "Region3", hw_luau_table_val(reg3_lib));

	rc->numrange_mt = make_type_mt(vm, "NumberRange");
	hw_luau_table *nr_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, nr_lib, "new", hw_luau_cfunc_val(numrange_new_fn));
	hw_luau_vm_set_global(vm, "NumberRange", hw_luau_table_val(nr_lib));

	rc->numseq_mt = make_type_mt(vm, "NumberSequence");
	hw_luau_table *ns_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, ns_lib, "new", hw_luau_cfunc_val(numseq_new_fn));
	hw_luau_vm_set_global(vm, "NumberSequence", hw_luau_table_val(ns_lib));
	hw_luau_table *nskp_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, nskp_lib, "new", hw_luau_cfunc_val(numseq_kp_new_fn));
	hw_luau_vm_set_global(vm, "NumberSequenceKeypoint", hw_luau_table_val(nskp_lib));

	rc->colseq_mt = make_type_mt(vm, "ColorSequence");
	hw_luau_table *csq_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, csq_lib, "new", hw_luau_cfunc_val(colseq_new_fn));
	hw_luau_vm_set_global(vm, "ColorSequence", hw_luau_table_val(csq_lib));
	hw_luau_table *cskp_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, cskp_lib, "new", hw_luau_cfunc_val(colseq_kp_new_fn));
	hw_luau_vm_set_global(vm, "ColorSequenceKeypoint", hw_luau_table_val(cskp_lib));

	rc->tweeninfo_mt = make_type_mt(vm, "TweenInfo");
	hw_luau_table *ti_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, ti_lib, "new", hw_luau_cfunc_val(tweeninfo_new_fn));
	hw_luau_vm_set_global(vm, "TweenInfo", hw_luau_table_val(ti_lib));

	rc->rayparams_mt = make_type_mt(vm, "RaycastParams");
	hw_luau_table *rp_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, rp_lib, "new", hw_luau_cfunc_val(rayparams_new_fn));
	hw_luau_vm_set_global(vm, "RaycastParams", hw_luau_table_val(rp_lib));

	rc->overlapparams_mt = make_type_mt(vm, "OverlapParams");
	hw_luau_table *op_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, op_lib, "new", hw_luau_cfunc_val(overlapparams_new_fn));
	hw_luau_vm_set_global(vm, "OverlapParams", hw_luau_table_val(op_lib));

	// Enum.*
	rc->enum_cache = hw_luau_table_new(vm);
	rc->enum_item_mt = make_type_mt(vm, "EnumItem");
	hw_luau_table_set_str(vm, rc->enum_item_mt, "__tostring", hw_luau_cfunc_val(enum_item_tostring_fn));
	rc->enum_type_mt = make_type_mt(vm, "Enum");
	hw_luau_table_set_str(vm, rc->enum_type_mt, "__index", hw_luau_cfunc_val(enum_type_index_fn));
	rc->enum_root_mt = make_type_mt(vm, "Enums");
	hw_luau_table_set_str(vm, rc->enum_root_mt, "__index", hw_luau_cfunc_val(enum_root_index_fn));
	hw_luau_table *enum_root = hw_luau_table_new(vm);
	hw_luau_table_set_metatable(enum_root, rc->enum_root_mt);
	hw_luau_vm_set_global(vm, "Enum", hw_luau_table_val(enum_root));

	// Signals & Connections (both PascalCase & legacy camelCase)
	hw_luau_table *sig_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, sig_methods, "Connect", hw_luau_cfunc_val(signal_connect_fn));
	hw_luau_table_set_str(vm, sig_methods, "connect", hw_luau_cfunc_val(signal_connect_fn));
	hw_luau_table_set_str(vm, sig_methods, "Once", hw_luau_cfunc_val(signal_once_fn));
	hw_luau_table_set_str(vm, sig_methods, "once", hw_luau_cfunc_val(signal_once_fn));
	hw_luau_table_set_str(vm, sig_methods, "Wait", hw_luau_cfunc_val(signal_wait_fn));
	hw_luau_table_set_str(vm, sig_methods, "wait", hw_luau_cfunc_val(signal_wait_fn));
	hw_luau_table_set_str(vm, sig_methods, "Fire", hw_luau_cfunc_val(signal_fire_fn));
	hw_luau_table_set_str(vm, sig_methods, "fire", hw_luau_cfunc_val(signal_fire_fn));
	rc->signal_mt = make_type_mt(vm, "RBXScriptSignal");
	hw_luau_table_set_str(vm, rc->signal_mt, "__index", hw_luau_table_val(sig_methods));

	hw_luau_table *conn_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, conn_methods, "Disconnect", hw_luau_cfunc_val(conn_disconnect_fn));
	hw_luau_table_set_str(vm, conn_methods, "disconnect", hw_luau_cfunc_val(conn_disconnect_fn));
	rc->conn_mt = make_type_mt(vm, "RBXScriptConnection");
	hw_luau_table_set_str(vm, rc->conn_mt, "__index", hw_luau_table_val(conn_methods));

	// Tween & DataStore metatables
	hw_luau_table *tw_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, tw_methods, "Play", hw_luau_cfunc_val(tween_play_fn));
	hw_luau_table_set_str(vm, tw_methods, "Cancel", hw_luau_cfunc_val(tween_cancel_fn));
	hw_luau_table_set_str(vm, tw_methods, "Pause", hw_luau_cfunc_val(tween_cancel_fn));
	rc->tween_mt = make_type_mt(vm, "Tween");
	hw_luau_table_set_str(vm, rc->tween_mt, "__index", hw_luau_table_val(tw_methods));

	hw_luau_table *ds_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, ds_methods, "GetAsync", hw_luau_cfunc_val(ds_get_async_fn));
	hw_luau_table_set_str(vm, ds_methods, "SetAsync", hw_luau_cfunc_val(ds_set_async_fn));
	hw_luau_table_set_str(vm, ds_methods, "UpdateAsync", hw_luau_cfunc_val(ds_update_async_fn));
	hw_luau_table_set_str(vm, ds_methods, "IncrementAsync", hw_luau_cfunc_val(ds_increment_async_fn));
	hw_luau_table_set_str(vm, ds_methods, "RemoveAsync", hw_luau_cfunc_val(ds_remove_async_fn));
	hw_luau_table_set_str(vm, ds_methods, "ListKeysAsync", hw_luau_cfunc_val(ds_list_keys_fn));
	rc->datastore_mt = make_type_mt(vm, "GlobalDataStore");
	hw_luau_table_set_str(vm, rc->datastore_mt, "__index", hw_luau_table_val(ds_methods));

	// Instance methods (modern PascalCase + legacy 2006-2017 camelCase)
	rc->inst_methods = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, rc->inst_methods, "FindFirstChild", hw_luau_cfunc_val(inst_find_first_child_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "findFirstChild", hw_luau_cfunc_val(inst_find_first_child_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FindFirstChildOfClass",
	                      hw_luau_cfunc_val(inst_find_first_child_of_class_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FindFirstChildWhichIsA",
	                      hw_luau_cfunc_val(inst_find_first_child_which_isa_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "WaitForChild", hw_luau_cfunc_val(inst_wait_for_child_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetChildren", hw_luau_cfunc_val(inst_get_children_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "getChildren", hw_luau_cfunc_val(inst_get_children_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "children", hw_luau_cfunc_val(inst_get_children_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetDescendants", hw_luau_cfunc_val(inst_get_descendants_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "IsA", hw_luau_cfunc_val(inst_isa_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "isA", hw_luau_cfunc_val(inst_isa_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "IsDescendantOf", hw_luau_cfunc_val(inst_is_descendant_of_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "isDescendantOf", hw_luau_cfunc_val(inst_is_descendant_of_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "Destroy", hw_luau_cfunc_val(inst_destroy_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "destroy", hw_luau_cfunc_val(inst_destroy_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "Remove", hw_luau_cfunc_val(inst_remove_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "remove", hw_luau_cfunc_val(inst_remove_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "ClearAllChildren", hw_luau_cfunc_val(inst_clear_all_children_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "Clone", hw_luau_cfunc_val(inst_clone_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "clone", hw_luau_cfunc_val(inst_clone_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "SetAttribute", hw_luau_cfunc_val(inst_set_attr_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetAttribute", hw_luau_cfunc_val(inst_get_attr_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetAttributes", hw_luau_cfunc_val(inst_get_attrs_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetPropertyChangedSignal",
	                      hw_luau_cfunc_val(inst_get_prop_changed_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetAttributeChangedSignal",
	                      hw_luau_cfunc_val(inst_get_attr_changed_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "AddTag", hw_luau_cfunc_val(inst_add_tag_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "RemoveTag", hw_luau_cfunc_val(inst_remove_tag_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "HasTag", hw_luau_cfunc_val(inst_has_tag_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetTags", hw_luau_cfunc_val(inst_get_tags_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetFullName", hw_luau_cfunc_val(inst_get_full_name_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetService", hw_luau_cfunc_val(inst_get_service_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "service", hw_luau_cfunc_val(inst_get_service_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FindService", hw_luau_cfunc_val(inst_get_service_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "MakeJoints", hw_luau_cfunc_val(model_make_joints_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "makeJoints", hw_luau_cfunc_val(model_make_joints_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "BreakJoints", hw_luau_cfunc_val(model_break_joints_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "breakJoints", hw_luau_cfunc_val(model_break_joints_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "MoveTo", hw_luau_cfunc_val(model_move_to_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "moveTo", hw_luau_cfunc_val(model_move_to_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetPrimaryPartCFrame", hw_luau_cfunc_val(model_get_pivot_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "SetPrimaryPartCFrame", hw_luau_cfunc_val(model_pivot_to_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetPivot", hw_luau_cfunc_val(model_get_pivot_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "PivotTo", hw_luau_cfunc_val(model_pivot_to_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "GetBoundingBox", hw_luau_cfunc_val(model_get_bounding_box_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FireServer", hw_luau_cfunc_val(remote_fire_server_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FireClient", hw_luau_cfunc_val(remote_fire_client_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "FireAllClients", hw_luau_cfunc_val(remote_fire_all_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "Fire", hw_luau_cfunc_val(bindable_fire_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "Invoke", hw_luau_cfunc_val(bindable_invoke_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "InvokeServer", hw_luau_cfunc_val(remote_invoke_server_fn));
	hw_luau_table_set_str(vm, rc->inst_methods, "InvokeClient", hw_luau_cfunc_val(remote_invoke_client_fn));

	rc->inst_mt = make_type_mt(vm, "Instance");
	hw_luau_table_set_str(vm, rc->inst_mt, "__index", hw_luau_cfunc_val(inst_index_fn));
	hw_luau_table_set_str(vm, rc->inst_mt, "__newindex", hw_luau_cfunc_val(inst_newindex_fn));
	hw_luau_table_set_str(vm, rc->inst_mt, "__tostring", hw_luau_cfunc_val(inst_tostring_fn));

	hw_luau_table *inst_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, inst_lib, "new", hw_luau_cfunc_val(instance_new_fn));
	hw_luau_vm_set_global(vm, "Instance", hw_luau_table_val(inst_lib));

	// DataModel (game / Game), Workspace / Terrain, RunService, TweenService
	rc->services = hw_luau_table_new(vm);
	rc->tags_by_name = hw_luau_table_new(vm);
	rc->tag_added_sigs = hw_luau_table_new(vm);
	rc->tag_removed_sigs = hw_luau_table_new(vm);
	rc->datastores = hw_luau_table_new(vm);
	rc->awarded_badges = hw_luau_table_new(vm);
	rc->owned_passes = hw_luau_table_new(vm);
	rc->by_ref = hw_luau_table_new(vm);
	rc->players_by_id = hw_luau_table_new(vm);
	rc->next_ref = 1000000;

	rc->game = make_instance(vm, "DataModel", "game");
	inst_set_prop(vm, rc->game, "BindToClose", hw_luau_cfunc_val(game_bind_to_close_fn));
	rc->workspace = make_instance(vm, "Workspace", "Workspace");
	inst_set_prop(vm, rc->workspace, "Gravity", hw_luau_num(196.2));
	inst_set_prop(vm, rc->workspace, "FallenPartsDestroyHeight", hw_luau_num(-500.0));
	inst_set_prop(vm, rc->workspace, "DistributedGameTime", hw_luau_num(0.0));
	inst_set_prop(vm, rc->workspace, "GetServerTimeNow", hw_luau_cfunc_val(ws_get_server_time_now_fn));
	hw_luau_table *terrain = make_instance(vm, "Terrain", "Terrain");
	inst_set_prop(vm, terrain, "Clear", hw_luau_cfunc_val(noop_fn));
	inst_set_prop(vm, terrain, "FillBlock", hw_luau_cfunc_val(noop_fn));
	inst_set_prop(vm, terrain, "FillBall", hw_luau_cfunc_val(noop_fn));
	set_instance_parent(vm, terrain, hw_luau_table_val(rc->workspace));
	inst_set_prop(vm, rc->workspace, "Terrain", hw_luau_table_val(terrain));
	inst_set_prop(vm, rc->workspace, "Raycast", hw_luau_cfunc_val(workspace_raycast_fn));
	inst_set_prop(vm, rc->workspace, "FindPartOnRay", hw_luau_cfunc_val(workspace_find_part_on_ray_fn));
	inst_set_prop(vm, rc->workspace, "FindPartOnRayWithIgnoreList",
	              hw_luau_cfunc_val(workspace_find_part_on_ray_fn));
	inst_set_prop(vm, rc->workspace, "FindPartOnRayWithWhitelist",
	              hw_luau_cfunc_val(workspace_find_part_on_ray_wl_fn));
	inst_set_prop(vm, rc->workspace, "GetPartBoundsInBox",
	              hw_luau_cfunc_val(workspace_get_part_bounds_in_box_fn));
	inst_set_prop(vm, rc->workspace, "GetPartBoundsInRadius",
	              hw_luau_cfunc_val(workspace_get_part_bounds_in_radius_fn));
	inst_set_prop(vm, rc->workspace, "GetPartsInPart", hw_luau_cfunc_val(workspace_get_parts_in_part_fn));
	set_instance_parent(vm, rc->workspace, hw_luau_table_val(rc->game));
	hw_luau_table_set_str(vm, rc->services, "Workspace", hw_luau_table_val(rc->workspace));

	rc->run_service = make_instance(vm, "RunService", "RunService");
	inst_set_prop(vm, rc->run_service, "Heartbeat", make_signal(vm));
	inst_set_prop(vm, rc->run_service, "Stepped", make_signal(vm));
	inst_set_prop(vm, rc->run_service, "RenderStepped", make_signal(vm));
	inst_set_prop(vm, rc->run_service, "PreSimulation", make_signal(vm));
	inst_set_prop(vm, rc->run_service, "PostSimulation", make_signal(vm));
	inst_set_prop(vm, rc->run_service, "IsServer", hw_luau_cfunc_val(runservice_is_server_fn));
	inst_set_prop(vm, rc->run_service, "IsClient", hw_luau_cfunc_val(runservice_is_client_fn));
	inst_set_prop(vm, rc->run_service, "IsStudio", hw_luau_cfunc_val(return_false_fn));
	inst_set_prop(vm, rc->run_service, "IsRunning", hw_luau_cfunc_val(return_true_fn));
	set_instance_parent(vm, rc->run_service, hw_luau_table_val(rc->game));
	hw_luau_table_set_str(vm, rc->services, "RunService", hw_luau_table_val(rc->run_service));

	rc->tween_service = make_instance(vm, "TweenService", "TweenService");
	inst_set_prop(vm, rc->tween_service, "Create", hw_luau_cfunc_val(tween_service_create_fn));
	set_instance_parent(vm, rc->tween_service, hw_luau_table_val(rc->game));
	hw_luau_table_set_str(vm, rc->services, "TweenService", hw_luau_table_val(rc->tween_service));

	rc->script_obj = make_instance(vm, "Script", "Script");
	set_instance_parent(vm, rc->script_obj, hw_luau_table_val(rc->workspace));

	hw_luau_vm_set_global(vm, "game", hw_luau_table_val(rc->game));
	hw_luau_vm_set_global(vm, "Game", hw_luau_table_val(rc->game));
	hw_luau_vm_set_global(vm, "workspace", hw_luau_table_val(rc->workspace));
	hw_luau_vm_set_global(vm, "Workspace", hw_luau_table_val(rc->workspace));
	hw_luau_vm_set_global(vm, "script", hw_luau_table_val(rc->script_obj));
	if (hw_luau_vm_get_global(vm, "_G").type == HW_LUAU_NIL) {
		hw_luau_vm_set_global(vm, "_G", hw_luau_table_val(hw_luau_table_new(vm)));
	}
	if (hw_luau_vm_get_global(vm, "shared").type == HW_LUAU_NIL) {
		hw_luau_vm_set_global(vm, "shared", hw_luau_table_val(hw_luau_table_new(vm)));
	}

	// Legacy & modern globals
	hw_luau_val pcall_v = hw_luau_vm_get_global(vm, "pcall");
	if (hw_luau_vm_get_global(vm, "ypcall").type == HW_LUAU_NIL && pcall_v.type != HW_LUAU_NIL) {
		hw_luau_vm_set_global(vm, "ypcall", pcall_v);
	}
	hw_luau_vm_set_global(vm, "LoadLibrary", hw_luau_cfunc_val(rbx_load_library_fn));
	hw_luau_vm_set_global(vm, "require", hw_luau_cfunc_val(rbx_require_fn));
	hw_luau_vm_set_global(vm, "Version", hw_luau_cfunc_val(rbx_version_fn));
	hw_luau_vm_set_global(vm, "version", hw_luau_cfunc_val(rbx_version_fn));
	hw_luau_vm_set_global(vm, "settings", hw_luau_cfunc_val(rbx_settings_fn));
	hw_luau_vm_set_global(vm, "UserSettings", hw_luau_cfunc_val(rbx_settings_fn));

	// Deterministic time & task scheduling globals
	hw_luau_vm_set_global(vm, "wait", hw_luau_cfunc_val(rbx_wait_fn));
	hw_luau_vm_set_global(vm, "Wait", hw_luau_cfunc_val(rbx_wait_fn));
	hw_luau_vm_set_global(vm, "spawn", hw_luau_cfunc_val(rbx_spawn_fn));
	hw_luau_vm_set_global(vm, "Spawn", hw_luau_cfunc_val(rbx_spawn_fn));
	hw_luau_vm_set_global(vm, "delay", hw_luau_cfunc_val(rbx_delay_fn));
	hw_luau_vm_set_global(vm, "Delay", hw_luau_cfunc_val(rbx_delay_fn));
	hw_luau_vm_set_global(vm, "time", hw_luau_cfunc_val(rbx_sim_time_fn));
	hw_luau_vm_set_global(vm, "tick", hw_luau_cfunc_val(rbx_sim_time_fn));
	hw_luau_vm_set_global(vm, "elapsedTime", hw_luau_cfunc_val(rbx_sim_time_fn));
	hw_luau_vm_set_global(vm, "ElapsedTime", hw_luau_cfunc_val(rbx_sim_time_fn));

	hw_luau_table *task_lib = hw_luau_table_new(vm);
	hw_luau_table_set_str(vm, task_lib, "spawn", hw_luau_cfunc_val(task_spawn_fn));
	hw_luau_table_set_str(vm, task_lib, "defer", hw_luau_cfunc_val(rbx_spawn_fn));
	hw_luau_table_set_str(vm, task_lib, "delay", hw_luau_cfunc_val(rbx_delay_fn));
	hw_luau_table_set_str(vm, task_lib, "wait", hw_luau_cfunc_val(task_wait_fn));
	hw_luau_table_set_str(vm, task_lib, "cancel", hw_luau_cfunc_val(noop_fn));
	hw_luau_vm_set_global(vm, "task", hw_luau_table_val(task_lib));

	// Default to modern era until the host calls hw_luau_roblox_set_era().
	hw_luau_roblox_set_era(vm, HW_LUAU_ERA_MODERN);
	rc->col_group_count = 1;
	snprintf(rc->col_groups[0], sizeof(rc->col_groups[0]), "Default");
	memset(rc->col_matrix, 1, sizeof(rc->col_matrix));

	return hw_luau_vm_status(vm) == HW_LUAU_OK ? 0 : -1;
}

hw_luau_era hw_luau_era_for_place(uint64_t place_id) {
	switch (place_id) {
	// Classic (2006-2012)
	case 1818u:       // Crossroads
	case 47324u:      // Sword Fights on the Heights IV
	case 1215581239u: // Doomspire Brickbattle
	case 25415u:      // Rocket Arena
	case 13083893u:   // The Underground War
		return HW_LUAU_ERA_CLASSIC;
	// Legacy (2013-2017)
	case 189707u:    // Natural Disaster Survival
	case 142823291u: // Murder Mystery 2
	case 192800u:    // Work at a Pizza Place
	case 155615604u: // Prison Life
	case 286090429u: // Arsenal
		return HW_LUAU_ERA_LEGACY;
	default:
		return HW_LUAU_ERA_MODERN;
	}
}

void hw_luau_roblox_set_era(hw_luau_vm *vm, hw_luau_era era) {
	if (!vm) return;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;

	if (era != HW_LUAU_ERA_CLASSIC && era != HW_LUAU_ERA_LEGACY && era != HW_LUAU_ERA_MODERN) {
		era = HW_LUAU_ERA_MODERN;
	}
	rc->era = era;

	if (era == HW_LUAU_ERA_CLASSIC) {
		rc->wait_default_dt = 1.0 / 30.0;
		if (rc->workspace) inst_set_prop(vm, rc->workspace, "FilteringEnabled", hw_luau_bool(0));
		if (hw_luau_vm_get_global(vm, "LoadLibrary").type == HW_LUAU_NIL) {
			hw_luau_vm_set_global(vm, "LoadLibrary", hw_luau_cfunc_val(rbx_load_library_fn));
		}
	} else if (era == HW_LUAU_ERA_LEGACY) {
		rc->wait_default_dt = 1.0 / 30.0;
		if (rc->workspace) inst_set_prop(vm, rc->workspace, "FilteringEnabled", hw_luau_bool(0));
		if (hw_luau_vm_get_global(vm, "LoadLibrary").type == HW_LUAU_NIL) {
			hw_luau_vm_set_global(vm, "LoadLibrary", hw_luau_cfunc_val(rbx_load_library_fn));
		}
		(void)get_or_create_service(vm, "CollectionService");
	} else {
		rc->wait_default_dt = 0.0;
		if (rc->workspace) inst_set_prop(vm, rc->workspace, "FilteringEnabled", hw_luau_bool(1));
		if (hw_luau_vm_get_global(vm, "task").type == HW_LUAU_NIL) {
			hw_luau_table *task_lib = hw_luau_table_new(vm);
			if (task_lib) {
				hw_luau_table_set_str(vm, task_lib, "spawn", hw_luau_cfunc_val(task_spawn_fn));
				hw_luau_table_set_str(vm, task_lib, "defer", hw_luau_cfunc_val(rbx_spawn_fn));
				hw_luau_table_set_str(vm, task_lib, "delay", hw_luau_cfunc_val(rbx_delay_fn));
				hw_luau_table_set_str(vm, task_lib, "wait", hw_luau_cfunc_val(task_wait_fn));
				hw_luau_table_set_str(vm, task_lib, "cancel", hw_luau_cfunc_val(noop_fn));
				hw_luau_vm_set_global(vm, "task", hw_luau_table_val(task_lib));
			}
		}
	}
}

hw_luau_era hw_luau_roblox_get_era(const hw_luau_vm *vm) {
	if (!vm) return HW_LUAU_ERA_MODERN;
	const roblox_ctx *rc = (const roblox_ctx *)hw_luau_vm_host_ctx(vm);
	return rc ? rc->era : HW_LUAU_ERA_MODERN;
}

hw_luau_err hw_luau_roblox_tick(hw_luau_vm *vm, uint64_t tick, double dt) {
	if (!vm) return HW_LUAU_ERR_INVALID;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return HW_LUAU_ERR_INVALID;

	hw_luau_vm_set_tick(vm, tick, dt);
	rc->sim_time += dt;
	hw_luau_vm_reset_budget(vm);

	double now = hw_luau_vm_sim_time(vm);

	// 1. Run due scheduled tasks (spawn / delay / task.delay / task.defer / Debris:AddItem).
	for (size_t i = 0; i < rc->task_count; i++) {
		if (!rc->tasks[i].active) continue;
		if (rc->tasks[i].fire_time <= now + 1e-12) {
			sched_task t = rc->tasks[i];
			rc->tasks[i].active = 0;
			hw_luau_err err = hw_luau_vm_spawn_thread(vm, t.fn, t.args, t.nargs, NULL);
			if (err != HW_LUAU_OK && err != HW_LUAU_YIELD) return err;
		}
	}

	// 1b. Resume yielded coroutines whose wait()/task.wait() deadline has arrived.
	{
		hw_luau_err err = hw_luau_vm_resume_due_threads(vm, now, hw_luau_vm_dt(vm));
		if (err != HW_LUAU_OK && err != HW_LUAU_YIELD) return err;
	}

	// 2. Step active TweenService tweens, Debris destructions, and Humanoid:MoveTo.
	step_tweens(vm, rc, hw_luau_vm_dt(vm));
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	{
		hw_luau_err err = hw_luau_roblox_step_debris(vm, hw_luau_vm_dt(vm));
		if (err != HW_LUAU_OK) return err;
	}
	step_humanoid_movetos(vm, rc, hw_luau_vm_dt(vm));
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	step_sound_timers(vm, rc, hw_luau_vm_dt(vm));
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	step_prompt_holds(vm, rc, hw_luau_vm_dt(vm));
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	step_player_touches(vm, rc);
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	step_unanchored_velocities(vm, rc, rc->workspace, hw_luau_vm_dt(vm), 0);
	if (hw_luau_vm_status(vm) != HW_LUAU_OK) return hw_luau_vm_status(vm);
	inst_set_prop(vm, rc->workspace, "DistributedGameTime", hw_luau_num(rc->sim_time));

	// Void kill: bypasses ForceField when HumanoidRootPart drops below FallenPartsDestroyHeight.
	hw_luau_val fpdh_v = inst_get_prop(rc->workspace, "FallenPartsDestroyHeight");
	double fpdh = (fpdh_v.type == HW_LUAU_NUM) ? fpdh_v.as.n : -500.0;
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
		if (chv.type == HW_LUAU_TABLE && chv.as.t) {
			size_t len = hw_luau_table_len(chv.as.t);
			for (size_t i = 1; i <= len; i++) {
				hw_luau_val plr = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
				if (plr.type != HW_LUAU_TABLE || !plr.as.t) continue;
				hw_luau_val chr = inst_get_prop(plr.as.t, "Character");
				if (chr.type != HW_LUAU_TABLE || !chr.as.t) continue;
				hw_luau_val hrp = inst_get_prop(chr.as.t, "HumanoidRootPart");
				if (hrp.type != HW_LUAU_TABLE || !hrp.as.t) continue;
				hw_luau_val pos_v = inst_get_prop(hrp.as.t, "Position");
				if (!is_type(pos_v, "Vector3")) continue;
				if (tbl_num(pos_v.as.t, "Y", 0.0) >= fpdh) continue;
				hw_luau_val hum = find_which_isa(chr, "Humanoid", 0, 0);
				if (hum.type != HW_LUAU_TABLE || !hum.as.t) continue;
				hw_luau_val cur_hp = inst_get_prop(hum.as.t, "Health");
				if (cur_hp.type == HW_LUAU_NUM && cur_hp.as.n <= 0.0) continue;
				hw_luau_val zero = hw_luau_num(0.0);
				inst_set_prop(vm, hum.as.t, "Health", zero);
				emit_mut(rc, HW_LUAU_MUT_PROP, hum, "Health", zero, NULL, 0);
				hw_luau_val hc = inst_get_prop(hum.as.t, "HealthChanged");
				if (hc.type == HW_LUAU_TABLE) (void)signal_fire(vm, hc, &zero, 1);
				hw_luau_val died = inst_get_prop(hum.as.t, "Died");
				if (died.type == HW_LUAU_TABLE) (void)signal_fire(vm, died, NULL, 0);
				hw_luau_val auto_loads = inst_get_prop(pv.as.t, "CharacterAutoLoads");
				if (auto_loads.type != HW_LUAU_BOOL || auto_loads.as.b) {
					hw_luau_val uid_v = inst_get_prop(plr.as.t, "UserId");
					if (uid_v.type == HW_LUAU_NUM && uid_v.as.n >= 0.0) {
						hw_luau_val rt_v = inst_get_prop(pv.as.t, "RespawnTime");
						double delay_s = (rt_v.type == HW_LUAU_NUM && rt_v.as.n >= 0.0)
						                     ? rt_v.as.n
						                     : 5.0;
						(void)enqueue_task(vm, delay_s, hw_luau_cfunc_val(auto_respawn_cb),
						                   &uid_v, 1);
					}
				}
			}
		}
	}

	// 3. Fire RunService.PreSimulation / Stepped / PostSimulation / Heartbeat.
	hw_luau_val dt_arg[1] = {hw_luau_num(hw_luau_vm_dt(vm))};
	hw_luau_err err = signal_fire(vm, inst_get_prop(rc->run_service, "PreSimulation"), dt_arg, 1);
	if (err != HW_LUAU_OK) return err;

	hw_luau_val stepped_args[2] = {hw_luau_num(now), hw_luau_num(hw_luau_vm_dt(vm))};
	err = signal_fire(vm, inst_get_prop(rc->run_service, "Stepped"), stepped_args, 2);
	if (err != HW_LUAU_OK) return err;

	err = signal_fire(vm, inst_get_prop(rc->run_service, "PostSimulation"), dt_arg, 1);
	if (err != HW_LUAU_OK) return err;

	return signal_fire(vm, inst_get_prop(rc->run_service, "Heartbeat"), dt_arg, 1);
}

void hw_luau_roblox_set_remote_cb(hw_luau_vm *vm, hw_luau_remote_fn cb, void *ctx) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;
	rc->remote_cb = cb;
	rc->remote_ctx = ctx;
}

hw_luau_val hw_luau_roblox_workspace(hw_luau_vm *vm) {
	roblox_ctx *rc = get_ctx(vm);
	return (rc && rc->workspace) ? hw_luau_table_val(rc->workspace) : hw_luau_nil();
}

hw_luau_val hw_luau_roblox_create_part(hw_luau_vm *vm, const char *name) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return hw_luau_nil();
	hw_luau_table *p = make_instance(vm, "Part", name ? name : "Part");
	if (!p) return hw_luau_nil();
	set_instance_parent(vm, p, hw_luau_table_val(rc->workspace));
	return hw_luau_table_val(p);
}

hw_luau_val hw_luau_roblox_find_child(hw_luau_val parent, const char *name) {
	if (parent.type != HW_LUAU_TABLE || !parent.as.t || !name) return hw_luau_nil();
	hw_luau_val chv = hw_luau_table_get_str(parent.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return hw_luau_nil();
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) {
			hw_luau_val nm = inst_get_prop(c.as.t, "Name");
			if (nm.type == HW_LUAU_STR && strcmp(hw_luau_str_data(nm.as.s), name) == 0) return c;
		}
	}
	return hw_luau_nil();
}

hw_luau_err hw_luau_roblox_fire_touched(hw_luau_vm *vm, hw_luau_val part, hw_luau_val other) {
	if (!vm || part.type != HW_LUAU_TABLE || !part.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val sig = inst_get_prop(part.as.t, "Touched");
	return signal_fire(vm, sig, &other, 1);
}

hw_luau_err hw_luau_roblox_fire_remote_server(hw_luau_vm *vm, hw_luau_val remote, const hw_luau_val *args, int nargs) {
	if (!vm || remote.type != HW_LUAU_TABLE || !remote.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val sig = inst_get_prop(remote.as.t, "OnServerEvent");
	return signal_fire(vm, sig, args, nargs);
}

hw_luau_err hw_luau_roblox_invoke_remote_func(hw_luau_vm *vm, hw_luau_val remote, const hw_luau_val *args, int nargs,
                                              hw_luau_val *out) {
	if (out) *out = hw_luau_nil();
	if (!vm || remote.type != HW_LUAU_TABLE || !remote.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val cb = inst_get_prop(remote.as.t, "OnServerInvoke");
	if (cb.type != HW_LUAU_FUNC && cb.type != HW_LUAU_CFUNC) return HW_LUAU_OK;
	return hw_luau_vm_call(vm, cb, args, nargs, out);
}

void hw_luau_roblox_run_bind_to_close(hw_luau_vm *vm) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;
	for (int i = 0; i < rc->bind_close_count; i++) {
		hw_luau_val tmp = hw_luau_nil();
		(void)hw_luau_vm_call(vm, rc->bind_close_cbs[i], NULL, 0, &tmp);
	}
	rc->bind_close_count = 0;
}

static hw_luau_val find_remote_func_by_name(hw_luau_table *node, const char *name, int depth) {
	if (!node || !name || depth > 16) return hw_luau_nil();
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return hw_luau_nil();
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		hw_luau_val nm = inst_get_prop(cv.as.t, "Name");
		if (cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), "RemoteFunction") == 0 &&
		    nm.type == HW_LUAU_STR && strcmp(hw_luau_str_data(nm.as.s), name) == 0) {
			return cv;
		}
		hw_luau_val sub = find_remote_func_by_name(cv.as.t, name, depth + 1);
		if (sub.type == HW_LUAU_TABLE) return sub;
	}
	return hw_luau_nil();
}

int hw_luau_roblox_invoke_remote_server(hw_luau_vm *vm, uint64_t user_id, const char *remote_name,
                                        const char *args_json, char *out_json, size_t out_cap) {
	if (!vm || !remote_name || !out_json || out_cap < 5) return -1;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->game) return -1;
	hw_luau_val rf = find_remote_func_by_name(rc->game, remote_name, 0);
	if (rf.type != HW_LUAU_TABLE) return -1;

	hw_luau_val call_args[16];
	int nargs = 1;
	hw_luau_val plr = hw_luau_roblox_find_player(vm, user_id);
	if (plr.type != HW_LUAU_TABLE) {
		hw_luau_val pv = get_or_create_service(vm, "Players");
		if (pv.type == HW_LUAU_TABLE && pv.as.t) {
			hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
			if (chv.type == HW_LUAU_TABLE && chv.as.t && hw_luau_table_len(chv.as.t) > 0) {
				plr = hw_luau_table_get_idx(chv.as.t, 1);
			}
		}
	}
	call_args[0] = plr;
	if (args_json && args_json[0]) {
		const char *p = args_json;
		hw_luau_val parsed = json_parse_val(vm, &p, 0);
		if (parsed.type == HW_LUAU_TABLE && parsed.as.t) {
			size_t alen = hw_luau_table_len(parsed.as.t);
			for (size_t i = 1; i <= alen && nargs < 16; i++) {
				call_args[nargs++] = hw_luau_table_get_idx(parsed.as.t, (int64_t)i);
			}
		} else if (parsed.type != HW_LUAU_NIL && nargs < 16) {
			call_args[nargs++] = parsed;
		}
	}

	hw_luau_val res = hw_luau_nil();
	hw_luau_err err = hw_luau_roblox_invoke_remote_func(vm, rf, call_args, nargs, &res);
	if (err != HW_LUAU_OK && err != HW_LUAU_YIELD) return -1;
	jbuf b = {0};
	json_encode_val(vm, res, &b, 0);
	if (!b.data) {
		snprintf(out_json, out_cap, "null");
		return 0;
	}
	if (b.len >= out_cap) {
		free(b.data);
		return -1;
	}
	memcpy(out_json, b.data, b.len + 1);
	free(b.data);
	return 0;
}

int hw_luau_roblox_get_part_pos(hw_luau_val part, double out_xyz[3]) {
	if (part.type != HW_LUAU_TABLE || !part.as.t || !out_xyz) return -1;
	hw_luau_val pos = inst_get_prop(part.as.t, "Position");
	if (!is_type(pos, "Vector3")) return -1;
	out_xyz[0] = tbl_num(pos.as.t, "X", 0.0);
	out_xyz[1] = tbl_num(pos.as.t, "Y", 0.0);
	out_xyz[2] = tbl_num(pos.as.t, "Z", 0.0);
	return 0;
}

int hw_luau_roblox_set_part_pos(hw_luau_vm *vm, hw_luau_val part, double x, double y, double z) {
	if (!vm || part.type != HW_LUAU_TABLE || !part.as.t) return -1;
	inst_set_prop(vm, part.as.t, "Position", make_vec3(vm, x, y, z));
	hw_luau_val old_cf = inst_get_prop(part.as.t, "CFrame");
	double rx = 0.0, ry = 0.0, rz = 0.0;
	if (is_type(old_cf, "CFrame")) {
		rx = tbl_num(old_cf.as.t, "_rx", 0.0);
		ry = tbl_num(old_cf.as.t, "_ry", 0.0);
		rz = tbl_num(old_cf.as.t, "_rz", 0.0);
	}
	inst_set_prop(vm, part.as.t, "CFrame", make_cframe(vm, x, y, z, rx, ry, rz));
	return 0;
}

void hw_luau_roblox_set_mutation_cb(hw_luau_vm *vm, hw_luau_mut_fn cb, void *ctx) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;
	rc->mut_cb = cb;
	rc->mut_ctx = ctx;
}

static const char *local_place_class_name(const hw_rcc_place *place, uint32_t class_id) {
	if (!place || !place->classes) return NULL;
	for (size_t i = 0; i < place->class_count; i++) {
		if (place->classes[i].id == class_id) return place->classes[i].name;
	}
	return NULL;
}

static const hw_rcc_prop *local_inst_prop(const hw_rcc_instance *in, const char *name) {
	if (!in || !in->props || !name) return NULL;
	for (size_t i = 0; i < in->prop_count; i++) {
		if (in->props[i].name && strcmp(in->props[i].name, name) == 0) return &in->props[i];
	}
	return NULL;
}

static int is_top_level_service_name(const char *s) {
	if (!s) return 0;
	static const char *const k_svcs[] = {"Workspace",        "Players",          "Lighting",
	                                     "ReplicatedStorage", "ReplicatedFirst", "ServerStorage",
	                                     "ServerScriptService", "StarterGui",    "StarterPack",
	                                     "StarterPlayer",    "SoundService",     "Teams",
	                                     "Chat",             "Debris",           "TweenService",
	                                     "RunService",       "HttpService",      "CollectionService",
	                                     "DataStoreService", "PhysicsService",   "UserInputService",
	                                     "ContextActionService", "GuiService",   "Stats",
	                                     "PathfindingService", "MarketplaceService", "BadgeService",
	                                     "TeleportService",  "MessagingService", "MemoryStoreService",
	                                     "LocalizationService", NULL};
	for (int i = 0; k_svcs[i]; i++) {
		if (strcmp(s, k_svcs[i]) == 0) return 1;
	}
	return 0;
}

static float rd_f32_le(const uint8_t *p) {
	float v = 0.0f;
	memcpy(&v, p, sizeof(v));
	return v;
}

static double rd_f64_le(const uint8_t *p) {
	double v = 0.0;
	memcpy(&v, p, sizeof(v));
	return v;
}

static int32_t rd_i32_le(const uint8_t *p) {
	int32_t v = 0;
	memcpy(&v, p, sizeof(v));
	return v;
}

static int64_t rd_i64_le(const uint8_t *p) {
	int64_t v = 0;
	memcpy(&v, p, sizeof(v));
	return v;
}

static hw_luau_val prop_to_luau_val(hw_luau_vm *vm, const hw_rcc_prop *p) {
	if (!p) return hw_luau_nil();
	switch (p->type) {
	case HW_RCC_PT_STRING:
	case HW_RCC_PT_CONTENT:
	case HW_RCC_PT_FONT: {
		if (!p->raw || p->raw_len == 0) return str_val(vm, "");
		hw_luau_str *s = hw_luau_str_new(vm, (const char *)p->raw, p->raw_len);
		return s ? hw_luau_str_val(s) : hw_luau_nil();
	}
	case HW_RCC_PT_BOOL:
		return hw_luau_bool(p->raw && p->raw_len >= 1 && p->raw[0] != 0);
	case HW_RCC_PT_INT32:
	case HW_RCC_PT_ENUM:
		return (p->raw && p->raw_len >= 4) ? hw_luau_num((double)rd_i32_le(p->raw)) : hw_luau_num(0.0);
	case HW_RCC_PT_INT64:
		return (p->raw && p->raw_len >= 8) ? hw_luau_num((double)rd_i64_le(p->raw)) : hw_luau_num(0.0);
	case HW_RCC_PT_FLOAT:
		return (p->raw && p->raw_len >= 4) ? hw_luau_num((double)rd_f32_le(p->raw)) : hw_luau_num(0.0);
	case HW_RCC_PT_DOUBLE:
		return (p->raw && p->raw_len >= 8) ? hw_luau_num(rd_f64_le(p->raw)) : hw_luau_num(0.0);
	case HW_RCC_PT_BRICKCOLOR: {
		int num = (p->raw && p->raw_len >= 4) ? (int)rd_i32_le(p->raw) : 194;
		for (size_t i = 0; i < sizeof(k_brickcolors) / sizeof(k_brickcolors[0]); i++) {
			if (k_brickcolors[i].number == num) {
				return make_brickcolor(vm, k_brickcolors[i].number, k_brickcolors[i].name, k_brickcolors[i].r,
				                       k_brickcolors[i].g, k_brickcolors[i].b);
			}
		}
		return make_brickcolor(vm, num, "Medium stone grey", 0.639, 0.635, 0.647);
	}
	case HW_RCC_PT_VECTOR2:
		if (!p->raw || p->raw_len < 8) return hw_luau_nil();
		return make_vec2(vm, (double)rd_f32_le(p->raw), (double)rd_f32_le(p->raw + 4));
	case HW_RCC_PT_VECTOR3:
		if (!p->raw || p->raw_len < 12) return hw_luau_nil();
		return make_vec3(vm, (double)rd_f32_le(p->raw), (double)rd_f32_le(p->raw + 4),
		                 (double)rd_f32_le(p->raw + 8));
	case HW_RCC_PT_COLOR3:
		if (!p->raw || p->raw_len < 12) return hw_luau_nil();
		return make_color3(vm, (double)rd_f32_le(p->raw), (double)rd_f32_le(p->raw + 4),
		                   (double)rd_f32_le(p->raw + 8));
	case HW_RCC_PT_COLOR3U8:
		if (!p->raw || p->raw_len < 3) return hw_luau_nil();
		return make_color3(vm, (double)p->raw[0] / 255.0, (double)p->raw[1] / 255.0, (double)p->raw[2] / 255.0);
	case HW_RCC_PT_CFRAME:
		if (!p->raw || p->raw_len < 12) return hw_luau_nil();
		return make_cframe(vm, (double)rd_f32_le(p->raw), (double)rd_f32_le(p->raw + 4),
		                   (double)rd_f32_le(p->raw + 8), 0.0, 0.0, 0.0);
	default:
		return hw_luau_nil();
	}
}

int hw_luau_roblox_hydrate_place(hw_luau_vm *vm, const struct hw_rcc_place *place) {
	if (!vm || !place) return -1;
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->by_ref) return -1;

	int prev_hydrating = rc->hydrating;
	rc->hydrating = 1;
	int hydrated = 0;

	// Pass 1: create (or reuse top-level service) instances and populate scalar/value props.
	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *in = &place->instances[i];
		const char *cls = local_place_class_name(place, in->class_id);
		if (!cls || cls[0] == '\0') cls = "Folder";

		const hw_rcc_prop *np = local_inst_prop(in, "Name");
		char name_buf[256];
		const char *inst_name = cls;
		if (np && np->type == HW_RCC_PT_STRING && np->raw && np->raw_len > 0) {
			size_t copy = np->raw_len < sizeof(name_buf) - 1 ? np->raw_len : sizeof(name_buf) - 1;
			memcpy(name_buf, np->raw, copy);
			name_buf[copy] = '\0';
			inst_name = name_buf;
		}

		hw_luau_table *inst = NULL;
		if (in->parent < 0 && is_top_level_service_name(cls)) {
			hw_luau_val svc = get_or_create_service(vm, cls);
			if (svc.type == HW_LUAU_TABLE && svc.as.t) inst = svc.as.t;
		} else {
			inst = make_instance(vm, cls, inst_name);
		}
		if (!inst) continue;

		hw_luau_table_set_str(vm, inst, "_ref", hw_luau_num((double)in->ref));
		if (in->ref >= rc->next_ref && in->ref < INT32_MAX) rc->next_ref = in->ref + 1;
		inst_set_prop(vm, inst, "Name", str_val(vm, inst_name));

		int has_explicit_pos = (local_inst_prop(in, "Position") != NULL);
		for (size_t j = 0; j < in->prop_count; j++) {
			const hw_rcc_prop *p = &in->props[j];
			if (!p->name || p->type == HW_RCC_PT_REF) continue;
			if (strcmp(p->name, "Name") == 0) continue;
			if (strcmp(p->name, "Parent") == 0) continue;
			hw_luau_val val = prop_to_luau_val(vm, p);
			if (val.type != HW_LUAU_NIL) {
				inst_set_prop(vm, inst, p->name, val);
				if (!has_explicit_pos && strcmp(p->name, "CFrame") == 0 && p->raw && p->raw_len >= 12) {
					inst_set_prop(vm, inst, "Position",
					              make_vec3(vm, (double)rd_f32_le(p->raw),
					                        (double)rd_f32_le(p->raw + 4),
					                        (double)rd_f32_le(p->raw + 8)));
				}
			}
		}

		hw_luau_table_set_idx(vm, rc->by_ref, (int64_t)in->ref, hw_luau_table_val(inst));
		hydrated++;
	}

	// Pass 2: link parent hierarchy and resolve PT_REF properties (PrimaryPart, ObjectValue, etc.).
	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *in = &place->instances[i];
		hw_luau_val iv = hw_luau_table_get_idx(rc->by_ref, (int64_t)in->ref);
		if (iv.type != HW_LUAU_TABLE || !iv.as.t) continue;

		if (in->parent >= 0) {
			hw_luau_val pv = hw_luau_table_get_idx(rc->by_ref, (int64_t)in->parent);
			if (pv.type == HW_LUAU_TABLE && pv.as.t && pv.as.t != iv.as.t) {
				set_instance_parent(vm, iv.as.t, pv);
			}
		}

		for (size_t j = 0; j < in->prop_count; j++) {
			const hw_rcc_prop *p = &in->props[j];
			if (!p->name || p->type != HW_RCC_PT_REF || !p->raw || p->raw_len < 4) continue;
			int32_t target_ref = rd_i32_le(p->raw);
			if (target_ref < 0) continue;
			hw_luau_val tv = hw_luau_table_get_idx(rc->by_ref, (int64_t)target_ref);
			if (tv.type == HW_LUAU_TABLE && tv.as.t) {
				inst_set_prop(vm, iv.as.t, p->name, tv);
			}
		}
	}

	rc->hydrating = prev_hydrating;
	return hydrated;
}

hw_luau_val hw_luau_roblox_find_by_ref(hw_luau_vm *vm, int32_t ref) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->by_ref) return hw_luau_nil();
	return hw_luau_table_get_idx(rc->by_ref, (int64_t)ref);
}

void hw_luau_roblox_bind_script(hw_luau_vm *vm, hw_luau_val script_inst) {
	if (!vm) return;
	roblox_ctx *rc = get_ctx(vm);
	if (script_inst.type == HW_LUAU_TABLE && script_inst.as.t) {
		hw_luau_vm_set_global(vm, "script", script_inst);
	} else if (rc && rc->script_obj) {
		hw_luau_vm_set_global(vm, "script", hw_luau_table_val(rc->script_obj));
	}
}

static void fmt_uid_key(uint64_t user_id, char out[32]) {
	snprintf(out, 32, "%" PRIu64, user_id);
}

hw_luau_val hw_luau_roblox_find_player(hw_luau_vm *vm, uint64_t user_id) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->players_by_id) return hw_luau_nil();
	char key[32];
	fmt_uid_key(user_id, key);
	return hw_luau_table_get_str(rc->players_by_id, key);
}

static void clone_service_children_to(hw_luau_vm *vm, const char *src_svc_name, hw_luau_table *dst) {
	if (!vm || !src_svc_name || !dst) return;
	hw_luau_val src_v = get_or_create_service(vm, src_svc_name);
	if (src_v.type != HW_LUAU_TABLE || !src_v.as.t) return;
	hw_luau_val chv = hw_luau_table_get_str(src_v.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) {
			hw_luau_table *cc = clone_instance_rec(vm, c.as.t, 0);
			if (cc) set_instance_parent(vm, cc, hw_luau_table_val(dst));
		}
	}
}

static void clear_inst_children(hw_luau_vm *vm, hw_luau_table *parent) {
	if (!vm || !parent) return;
	hw_luau_val chv = hw_luau_table_get_str(parent, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = len; i >= 1; i--) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type == HW_LUAU_TABLE && c.as.t) set_instance_parent(vm, c.as.t, hw_luau_nil());
	}
}

static void pick_spawn_location_walk(hw_luau_table *node, int have_tc, double tc_num, hw_luau_table **team_match,
                                     hw_luau_table **neutral_match, hw_luau_table **any_match, int depth) {
	if (!node || depth > 32) return;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (c.type != HW_LUAU_TABLE || !c.as.t) continue;
		hw_luau_val cn = hw_luau_table_get_str(c.as.t, "ClassName");
		if (cn.type == HW_LUAU_STR && strcmp(hw_luau_str_data(cn.as.s), "SpawnLocation") == 0) {
			if (!*any_match) *any_match = c.as.t;
			hw_luau_val neut = inst_get_prop(c.as.t, "Neutral");
			int is_neutral = (neut.type != HW_LUAU_BOOL || neut.as.b);
			if (is_neutral && !*neutral_match) *neutral_match = c.as.t;
			if (!is_neutral && have_tc && !*team_match) {
				hw_luau_val stc = inst_get_prop(c.as.t, "TeamColor");
				if (is_type(stc, "BrickColor") && tbl_num(stc.as.t, "Number", -1.0) == tc_num) {
					*team_match = c.as.t;
				}
			}
		}
		pick_spawn_location_walk(c.as.t, have_tc, tc_num, team_match, neutral_match, any_match, depth + 1);
	}
}

static hw_luau_table *spawn_character_and_starter(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *plr,
                                                  const char *pname) {
	double sx = 0.0, sy = 5.0, sz = 0.0;
	int have_tc = 0;
	double tc_num = -1.0;
	hw_luau_val ptc = inst_get_prop(plr, "TeamColor");
	if (is_type(ptc, "BrickColor")) {
		have_tc = 1;
		tc_num = tbl_num(ptc.as.t, "Number", -1.0);
	}
	hw_luau_table *team_sp = NULL, *neut_sp = NULL, *any_sp = NULL;
	pick_spawn_location_walk(rc->workspace, have_tc, tc_num, &team_sp, &neut_sp, &any_sp, 0);
	hw_luau_table *chosen_sp = team_sp ? team_sp : (neut_sp ? neut_sp : any_sp);
	if (chosen_sp) {
		double sxyz[3];
		if (hw_luau_roblox_get_part_pos(hw_luau_table_val(chosen_sp), sxyz) == 0) {
			sx = sxyz[0];
			sy = sxyz[1] + 4.0;
			sz = sxyz[2];
		}
	}

	hw_luau_val bp_v = inst_get_prop(plr, "Backpack");
	if (bp_v.type == HW_LUAU_TABLE && bp_v.as.t) {
		clear_inst_children(vm, bp_v.as.t);
		clone_service_children_to(vm, "StarterPack", bp_v.as.t);
	}
	hw_luau_val pg_v = inst_get_prop(plr, "PlayerGui");
	if (pg_v.type == HW_LUAU_TABLE && pg_v.as.t) {
		clear_inst_children(vm, pg_v.as.t);
		clone_service_children_to(vm, "StarterGui", pg_v.as.t);
	}

	hw_luau_table *chr = make_instance(vm, "Model", pname);
	hw_luau_table *hrp = make_instance(vm, "Part", "HumanoidRootPart");
	hw_luau_table *head = make_instance(vm, "Part", "Head");
	hw_luau_table *torso = make_instance(vm, "Part", "Torso");
	hw_luau_table *hum = make_instance(vm, "Humanoid", "Humanoid");
	if (chr && hrp && head && torso && hum) {
		hw_luau_val sp_v = get_or_create_service(vm, "StarterPlayer");
		if (sp_v.type == HW_LUAU_TABLE && sp_v.as.t) {
			hw_luau_val ws = inst_get_prop(sp_v.as.t, "CharacterWalkSpeed");
			hw_luau_val jp = inst_get_prop(sp_v.as.t, "CharacterJumpPower");
			hw_luau_val jh = inst_get_prop(sp_v.as.t, "CharacterJumpHeight");
			hw_luau_val ujp = inst_get_prop(sp_v.as.t, "CharacterUseJumpPower");
			hw_luau_val aj = inst_get_prop(sp_v.as.t, "AutoJumpEnabled");
			if (ws.type == HW_LUAU_NUM) inst_set_prop(vm, hum, "WalkSpeed", ws);
			if (jp.type == HW_LUAU_NUM) inst_set_prop(vm, hum, "JumpPower", jp);
			if (jh.type == HW_LUAU_NUM) inst_set_prop(vm, hum, "JumpHeight", jh);
			if (ujp.type == HW_LUAU_BOOL) inst_set_prop(vm, hum, "UseJumpPower", ujp);
			if (aj.type == HW_LUAU_BOOL) inst_set_prop(vm, hum, "AutoJumpEnabled", aj);
		}
		inst_set_prop(vm, hrp, "Size", make_vec3(vm, 2.0, 2.0, 1.0));
		inst_set_prop(vm, hrp, "Position", make_vec3(vm, sx, sy, sz));
		inst_set_prop(vm, hrp, "CFrame", make_cframe(vm, sx, sy, sz, 0.0, 0.0, 0.0));
		hw_luau_table_set_str(vm, hrp, "_touching", hw_luau_table_val(hw_luau_table_new(vm)));
		inst_set_prop(vm, head, "Size", make_vec3(vm, 2.0, 1.0, 1.0));
		inst_set_prop(vm, head, "Position", make_vec3(vm, sx, sy + 1.5, sz));
		inst_set_prop(vm, torso, "Size", make_vec3(vm, 2.0, 2.0, 1.0));
		inst_set_prop(vm, torso, "Position", make_vec3(vm, sx, sy, sz));

		set_instance_parent(vm, hrp, hw_luau_table_val(chr));
		set_instance_parent(vm, head, hw_luau_table_val(chr));
		set_instance_parent(vm, torso, hw_luau_table_val(chr));
		set_instance_parent(vm, hum, hw_luau_table_val(chr));
		inst_set_prop(vm, chr, "PrimaryPart", hw_luau_table_val(hrp));
		inst_set_prop(vm, chr, "HumanoidRootPart", hw_luau_table_val(hrp));
		inst_set_prop(vm, chr, "Humanoid", hw_luau_table_val(hum));
		inst_set_prop(vm, plr, "Character", hw_luau_table_val(chr));
		set_instance_parent(vm, chr, hw_luau_table_val(rc->workspace));
	}
	return chr;
}

hw_luau_val hw_luau_roblox_add_player(hw_luau_vm *vm, uint64_t user_id, const char *name) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->players_by_id) return hw_luau_nil();

	hw_luau_val existing = hw_luau_roblox_find_player(vm, user_id);
	if (existing.type == HW_LUAU_TABLE && existing.as.t) return existing;

	char key[32];
	fmt_uid_key(user_id, key);
	const char *pname = (name && name[0]) ? name : key;

	hw_luau_val players_v = get_or_create_service(vm, "Players");
	if (players_v.type != HW_LUAU_TABLE || !players_v.as.t) return hw_luau_nil();

	hw_luau_table *plr = make_instance(vm, "Player", pname);
	if (!plr) return hw_luau_nil();
	inst_set_prop(vm, plr, "UserId", hw_luau_num((double)user_id));
	inst_set_prop(vm, plr, "DisplayName", str_val(vm, pname));
	inst_set_prop(vm, plr, "CharacterAdded", make_signal(vm));
	inst_set_prop(vm, plr, "CharacterRemoving", make_signal(vm));
	inst_set_prop(vm, plr, "Chatted", make_signal(vm));
	inst_set_prop(vm, plr, "LoadCharacter", hw_luau_cfunc_val(player_load_character_fn));
	inst_set_prop(vm, plr, "Kick", hw_luau_cfunc_val(player_kick_fn));

	hw_luau_table *backpack = make_instance(vm, "Backpack", "Backpack");
	hw_luau_table *pgui = make_instance(vm, "PlayerGui", "PlayerGui");
	if (backpack) {
		set_instance_parent(vm, backpack, hw_luau_table_val(plr));
		inst_set_prop(vm, plr, "Backpack", hw_luau_table_val(backpack));
	}
	if (pgui) {
		set_instance_parent(vm, pgui, hw_luau_table_val(plr));
		inst_set_prop(vm, plr, "PlayerGui", hw_luau_table_val(pgui));
	}

	// Auto-assign to the smallest AutoAssignable Team before spawning so SpawnLocation matches.
	hw_luau_val teams_v = get_or_create_service(vm, "Teams");
	if (teams_v.type == HW_LUAU_TABLE && teams_v.as.t) {
		hw_luau_val tch = hw_luau_table_get_str(teams_v.as.t, "_children");
		hw_luau_val pch = hw_luau_table_get_str(players_v.as.t, "_children");
		if (tch.type == HW_LUAU_TABLE && tch.as.t) {
			size_t tlen = hw_luau_table_len(tch.as.t);
			hw_luau_table *best_team = NULL;
			size_t best_count = SIZE_MAX;
			for (size_t i = 1; i <= tlen; i++) {
				hw_luau_val tv = hw_luau_table_get_idx(tch.as.t, (int64_t)i);
				if (tv.type != HW_LUAU_TABLE || !tv.as.t) continue;
				hw_luau_val tcn = hw_luau_table_get_str(tv.as.t, "ClassName");
				if (tcn.type != HW_LUAU_STR || strcmp(hw_luau_str_data(tcn.as.s), "Team") != 0) continue;
				hw_luau_val aa = inst_get_prop(tv.as.t, "AutoAssignable");
				if (aa.type == HW_LUAU_BOOL && !aa.as.b) continue;
				size_t cnt = 0;
				if (pch.type == HW_LUAU_TABLE && pch.as.t) {
					size_t plen = hw_luau_table_len(pch.as.t);
					for (size_t j = 1; j <= plen; j++) {
						hw_luau_val pv = hw_luau_table_get_idx(pch.as.t, (int64_t)j);
						if (pv.type != HW_LUAU_TABLE || !pv.as.t) continue;
						hw_luau_val pt = inst_get_prop(pv.as.t, "Team");
						if (pt.type == HW_LUAU_TABLE && pt.as.t == tv.as.t) cnt++;
					}
				}
				if (cnt < best_count) {
					best_count = cnt;
					best_team = tv.as.t;
				}
			}
			if (best_team) {
				inst_set_prop(vm, plr, "Team", hw_luau_table_val(best_team));
				hw_luau_val tc = inst_get_prop(best_team, "TeamColor");
				if (tc.type == HW_LUAU_TABLE) inst_set_prop(vm, plr, "TeamColor", tc);
			}
		}
	}

	hw_luau_table *chr = spawn_character_and_starter(vm, rc, plr, pname);

	hw_luau_val plr_v = hw_luau_table_val(plr);
	hw_luau_table_set_str(vm, rc->players_by_id, key, plr_v);
	set_instance_parent(vm, plr, players_v);

	hw_luau_val added_sig = inst_get_prop(players_v.as.t, "PlayerAdded");
	(void)signal_fire(vm, added_sig, &plr_v, 1);
	if (chr) {
		hw_luau_val chr_v = hw_luau_table_val(chr);
		hw_luau_val ca_sig = inst_get_prop(plr, "CharacterAdded");
		(void)signal_fire(vm, ca_sig, &chr_v, 1);
	}
	return plr_v;
}

static hw_luau_err respawn_player_inst(hw_luau_vm *vm, roblox_ctx *rc, hw_luau_table *plr) {
	if (!vm || !rc || !plr) return HW_LUAU_ERR_INVALID;
	hw_luau_val old_chr = inst_get_prop(plr, "Character");
	if (old_chr.type == HW_LUAU_TABLE && old_chr.as.t) {
		hw_luau_val cr_sig = inst_get_prop(plr, "CharacterRemoving");
		(void)signal_fire(vm, cr_sig, &old_chr, 1);
		set_instance_parent(vm, old_chr.as.t, hw_luau_nil());
	}

	hw_luau_val nm_v = inst_get_prop(plr, "Name");
	const char *pname = (nm_v.type == HW_LUAU_STR && nm_v.as.s) ? hw_luau_str_data(nm_v.as.s) : "Player";
	hw_luau_table *chr = spawn_character_and_starter(vm, rc, plr, pname);
	if (!chr) return HW_LUAU_ERR_OOM;

	hw_luau_val chr_v = hw_luau_table_val(chr);
	hw_luau_val ca_sig = inst_get_prop(plr, "CharacterAdded");
	return signal_fire(vm, ca_sig, &chr_v, 1);
}

hw_luau_err hw_luau_roblox_respawn_player(hw_luau_vm *vm, uint64_t user_id) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->players_by_id) return HW_LUAU_ERR_INVALID;
	hw_luau_val plr_v = hw_luau_roblox_find_player(vm, user_id);
	if (plr_v.type != HW_LUAU_TABLE || !plr_v.as.t) return HW_LUAU_ERR_INVALID;
	return respawn_player_inst(vm, rc, plr_v.as.t);
}

hw_luau_err hw_luau_roblox_remove_player(hw_luau_vm *vm, uint64_t user_id) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->players_by_id) return HW_LUAU_ERR_INVALID;
	char key[32];
	fmt_uid_key(user_id, key);
	hw_luau_val plr_v = hw_luau_table_get_str(rc->players_by_id, key);
	if (plr_v.type != HW_LUAU_TABLE || !plr_v.as.t) return HW_LUAU_OK;

	hw_luau_val players_v = get_or_create_service(vm, "Players");
	if (players_v.type == HW_LUAU_TABLE && players_v.as.t) {
		hw_luau_val rem_sig = inst_get_prop(players_v.as.t, "PlayerRemoving");
		hw_luau_err err = signal_fire(vm, rem_sig, &plr_v, 1);
		if (err != HW_LUAU_OK) return err;
	}
	hw_luau_val chr = inst_get_prop(plr_v.as.t, "Character");
	if (chr.type == HW_LUAU_TABLE && chr.as.t) {
		hw_luau_val cr_sig = inst_get_prop(plr_v.as.t, "CharacterRemoving");
		(void)signal_fire(vm, cr_sig, &chr, 1);
		set_instance_parent(vm, chr.as.t, hw_luau_nil());
	}
	set_instance_parent(vm, plr_v.as.t, hw_luau_nil());
	hw_luau_table_set_str(vm, rc->players_by_id, key, hw_luau_nil());
	return HW_LUAU_OK;
}

static int aabb_overlap(const double pa[3], const double sa[3], const double pb[3], const double sb[3]) {
	double dx = pa[0] - pb[0];
	double dy = pa[1] - pb[1];
	double dz = pa[2] - pb[2];
	if (dx < 0.0) dx = -dx;
	if (dy < 0.0) dy = -dy;
	if (dz < 0.0) dz = -dz;
	return dx <= (sa[0] + sb[0]) * 0.5 && dy <= (sa[1] + sb[1]) * 0.5 && dz <= (sa[2] + sb[2]) * 0.5;
}

static hw_luau_err check_part_touches(hw_luau_vm *vm, hw_luau_table *node, hw_luau_table *chr, hw_luau_table *hrp,
                                      const double ppos[3], const double psize[3], hw_luau_table *touching,
                                      int depth) {
	if (!node || node == chr || depth > 32) return HW_LUAU_OK;
	hw_luau_val chv = hw_luau_table_get_str(node, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return HW_LUAU_OK;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val cv = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (cv.type != HW_LUAU_TABLE || !cv.as.t || cv.as.t == chr) continue;
		hw_luau_val cn = hw_luau_table_get_str(cv.as.t, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			hw_luau_val ct = inst_get_prop(cv.as.t, "CanTouch");
			if (ct.type == HW_LUAU_BOOL && !ct.as.b) continue;
			hw_luau_val pos_v = inst_get_prop(cv.as.t, "Position");
			hw_luau_val sz_v = inst_get_prop(cv.as.t, "Size");
			if (is_type(pos_v, "Vector3") && is_type(sz_v, "Vector3")) {
				double bpos[3] = {tbl_num(pos_v.as.t, "X", 0.0), tbl_num(pos_v.as.t, "Y", 0.0),
				                  tbl_num(pos_v.as.t, "Z", 0.0)};
				double bsz[3] = {tbl_num(sz_v.as.t, "X", 4.0), tbl_num(sz_v.as.t, "Y", 1.0),
				                 tbl_num(sz_v.as.t, "Z", 2.0)};
				int hit = aabb_overlap(ppos, psize, bpos, bsz);
				hw_luau_val was = hw_luau_table_get(touching, cv);
				int was_hit = hw_luau_val_truthy(was);
				if (hit && !was_hit) {
					hw_luau_table_set(vm, touching, cv, hw_luau_bool(1));
					hw_luau_val hrp_v = hw_luau_table_val(hrp);
					hw_luau_err err = hw_luau_roblox_fire_touched(vm, cv, hrp_v);
					if (err != HW_LUAU_OK) return err;
					err = hw_luau_roblox_fire_touched(vm, hrp_v, cv);
					if (err != HW_LUAU_OK) return err;
				} else if (!hit && was_hit) {
					hw_luau_table_set(vm, touching, cv, hw_luau_nil());
					hw_luau_val te_sig = inst_get_prop(cv.as.t, "TouchEnded");
					hw_luau_val hrp_v = hw_luau_table_val(hrp);
					hw_luau_err err = signal_fire(vm, te_sig, &hrp_v, 1);
					if (err != HW_LUAU_OK) return err;
					err = signal_fire(vm, inst_get_prop(hrp, "TouchEnded"), &cv, 1);
					if (err != HW_LUAU_OK) return err;
				}
			}
		}
		hw_luau_err err = check_part_touches(vm, cv.as.t, chr, hrp, ppos, psize, touching, depth + 1);
		if (err != HW_LUAU_OK) return err;
	}
	return HW_LUAU_OK;
}

hw_luau_err hw_luau_roblox_move_player(hw_luau_vm *vm, uint64_t user_id, double x, double y, double z) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc || !rc->workspace) return HW_LUAU_ERR_INVALID;
	hw_luau_val plr_v = hw_luau_roblox_find_player(vm, user_id);
	if (plr_v.type != HW_LUAU_TABLE || !plr_v.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val chr_v = inst_get_prop(plr_v.as.t, "Character");
	if (chr_v.type != HW_LUAU_TABLE || !chr_v.as.t) return HW_LUAU_OK;
	hw_luau_val hrp_v = inst_get_prop(chr_v.as.t, "HumanoidRootPart");
	if (hrp_v.type != HW_LUAU_TABLE || !hrp_v.as.t) return HW_LUAU_OK;

	inst_set_prop(vm, hrp_v.as.t, "Position", make_vec3(vm, x, y, z));
	inst_set_prop(vm, hrp_v.as.t, "CFrame", make_cframe(vm, x, y, z, 0.0, 0.0, 0.0));

	hw_luau_val touching_v = hw_luau_table_get_str(hrp_v.as.t, "_touching");
	if (touching_v.type != HW_LUAU_TABLE || !touching_v.as.t) {
		hw_luau_table *nt = hw_luau_table_new(vm);
		if (!nt) return HW_LUAU_ERR_OOM;
		touching_v = hw_luau_table_val(nt);
		hw_luau_table_set_str(vm, hrp_v.as.t, "_touching", touching_v);
	}
	double ppos[3] = {x, y, z};
	double psize[3] = {2.0, 2.0, 1.0};
	hw_luau_val sz_v = inst_get_prop(hrp_v.as.t, "Size");
	if (is_type(sz_v, "Vector3")) {
		psize[0] = tbl_num(sz_v.as.t, "X", 2.0);
		psize[1] = tbl_num(sz_v.as.t, "Y", 2.0);
		psize[2] = tbl_num(sz_v.as.t, "Z", 1.0);
	}
	return check_part_touches(vm, rc->workspace, chr_v.as.t, hrp_v.as.t, ppos, psize, touching_v.as.t, 0);
}

static void step_player_touches(hw_luau_vm *vm, roblox_ctx *rc) {
	if (!vm || !rc || !rc->workspace) return;
	hw_luau_val pv = get_or_create_service(vm, "Players");
	if (pv.type != HW_LUAU_TABLE || !pv.as.t) return;
	hw_luau_val chv = hw_luau_table_get_str(pv.as.t, "_children");
	if (chv.type != HW_LUAU_TABLE || !chv.as.t) return;
	size_t len = hw_luau_table_len(chv.as.t);
	for (size_t i = 1; i <= len; i++) {
		hw_luau_val plr = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
		if (plr.type != HW_LUAU_TABLE || !plr.as.t) continue;
		hw_luau_val chr = inst_get_prop(plr.as.t, "Character");
		if (chr.type != HW_LUAU_TABLE || !chr.as.t) continue;
		hw_luau_val hrp = inst_get_prop(chr.as.t, "HumanoidRootPart");
		if (hrp.type != HW_LUAU_TABLE || !hrp.as.t) continue;
		hw_luau_val ct = inst_get_prop(hrp.as.t, "CanTouch");
		if (ct.type == HW_LUAU_BOOL && !ct.as.b) continue;
		hw_luau_val pos_v = inst_get_prop(hrp.as.t, "Position");
		if (!is_type(pos_v, "Vector3")) continue;
		hw_luau_val sz_v = inst_get_prop(hrp.as.t, "Size");
		double ppos[3] = {tbl_num(pos_v.as.t, "X", 0.0), tbl_num(pos_v.as.t, "Y", 0.0),
		                  tbl_num(pos_v.as.t, "Z", 0.0)};
		double psize[3] = {is_type(sz_v, "Vector3") ? tbl_num(sz_v.as.t, "X", 2.0) : 2.0,
		                   is_type(sz_v, "Vector3") ? tbl_num(sz_v.as.t, "Y", 2.0) : 2.0,
		                   is_type(sz_v, "Vector3") ? tbl_num(sz_v.as.t, "Z", 1.0) : 1.0};
		hw_luau_val tv = hw_luau_table_get_str(hrp.as.t, "_touching");
		if (tv.type != HW_LUAU_TABLE || !tv.as.t) {
			hw_luau_table *tt = hw_luau_table_new(vm);
			if (!tt) continue;
			tv = hw_luau_table_val(tt);
			hw_luau_table_set_str(vm, hrp.as.t, "_touching", tv);
		}
		(void)check_part_touches(vm, rc->workspace, chr.as.t, hrp.as.t, ppos, psize, tv.as.t, 0);
	}
}

void hw_luau_roblox_set_place_id(hw_luau_vm *vm, uint64_t place_id) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;
	rc->place_id = place_id;
	if (rc->game) inst_set_prop(vm, rc->game, "PlaceId", hw_luau_num((double)place_id));
}

void hw_luau_roblox_set_physics_world(hw_luau_vm *vm, struct hw_physics_world *world) {
	roblox_ctx *rc = get_ctx(vm);
	if (!rc) return;
	rc->phys_world = world;
}

hw_luau_err hw_luau_roblox_fire_chatted(hw_luau_vm *vm, uint64_t user_id, const char *msg) {
	if (!vm || !msg) return HW_LUAU_ERR_INVALID;
	hw_luau_val plr = hw_luau_roblox_find_player(vm, user_id);
	if (plr.type != HW_LUAU_TABLE || !plr.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val sig = inst_get_prop(plr.as.t, "Chatted");
	hw_luau_val args[2] = {str_val(vm, msg), hw_luau_nil()};
	return signal_fire(vm, sig, args, 2);
}

static int find_obj_world_pos(hw_luau_table *obj, double out_xyz[3]) {
	hw_luau_table *cur = obj;
	for (int d = 0; cur && d < 16; d++) {
		hw_luau_val cn = hw_luau_table_get_str(cur, "ClassName");
		const char *cls = cn.type == HW_LUAU_STR ? hw_luau_str_data(cn.as.s) : "";
		if (class_is_a(cls, "BasePart")) {
			hw_luau_val pv = inst_get_prop(cur, "Position");
			if (is_type(pv, "Vector3")) {
				out_xyz[0] = tbl_num(pv.as.t, "X", 0.0);
				out_xyz[1] = tbl_num(pv.as.t, "Y", 0.0);
				out_xyz[2] = tbl_num(pv.as.t, "Z", 0.0);
				return 1;
			}
		}
		hw_luau_val par = hw_luau_table_get_str(cur, "_parent");
		cur = (par.type == HW_LUAU_TABLE) ? par.as.t : NULL;
	}
	return 0;
}

static int in_interaction_range(hw_luau_table *obj, hw_luau_val plr, double default_dist) {
	if (!obj || plr.type != HW_LUAU_TABLE || !plr.as.t) return 1;
	hw_luau_val chr = inst_get_prop(plr.as.t, "Character");
	if (chr.type != HW_LUAU_TABLE || !chr.as.t) return 1;
	hw_luau_val hrp = inst_get_prop(chr.as.t, "HumanoidRootPart");
	if (hrp.type != HW_LUAU_TABLE || !hrp.as.t) return 1;
	hw_luau_val ppos = inst_get_prop(hrp.as.t, "Position");
	if (!is_type(ppos, "Vector3")) return 1;
	double opos[3];
	if (!find_obj_world_pos(obj, opos)) return 1;
	hw_luau_val md_v = inst_get_prop(obj, "MaxActivationDistance");
	double max_d = (md_v.type == HW_LUAU_NUM && md_v.as.n >= 0.0) ? md_v.as.n : default_dist;
	double dx = tbl_num(ppos.as.t, "X", 0.0) - opos[0];
	double dy = tbl_num(ppos.as.t, "Y", 0.0) - opos[1];
	double dz = tbl_num(ppos.as.t, "Z", 0.0) - opos[2];
	return (dx * dx + dy * dy + dz * dz) <= (max_d * max_d);
}

hw_luau_err hw_luau_roblox_fire_click_detector(hw_luau_vm *vm, hw_luau_val detector, uint64_t user_id) {
	if (!vm || detector.type != HW_LUAU_TABLE || !detector.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val en = inst_get_prop(detector.as.t, "Enabled");
	if (en.type == HW_LUAU_BOOL && !en.as.b) return HW_LUAU_OK;
	hw_luau_val plr = hw_luau_roblox_find_player(vm, user_id);
	if (!in_interaction_range(detector.as.t, plr, 32.0)) return HW_LUAU_OK;
	hw_luau_val sig = inst_get_prop(detector.as.t, "MouseClick");
	return signal_fire(vm, sig, &plr, 1);
}

hw_luau_err hw_luau_roblox_fire_proximity_prompt(hw_luau_vm *vm, hw_luau_val prompt, uint64_t user_id) {
	if (!vm || prompt.type != HW_LUAU_TABLE || !prompt.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val en = inst_get_prop(prompt.as.t, "Enabled");
	if (en.type == HW_LUAU_BOOL && !en.as.b) return HW_LUAU_OK;
	hw_luau_val plr = hw_luau_roblox_find_player(vm, user_id);
	if (!in_interaction_range(prompt.as.t, plr, 10.0)) return HW_LUAU_OK;
	hw_luau_val sig = inst_get_prop(prompt.as.t, "Triggered");
	return signal_fire(vm, sig, &plr, 1);
}

hw_luau_err hw_luau_roblox_fire_tool_activated(hw_luau_vm *vm, hw_luau_val tool) {
	if (!vm || tool.type != HW_LUAU_TABLE || !tool.as.t) return HW_LUAU_ERR_INVALID;
	hw_luau_val en = inst_get_prop(tool.as.t, "Enabled");
	if (en.type == HW_LUAU_BOOL && !en.as.b) return HW_LUAU_OK;
	hw_luau_val sig = inst_get_prop(tool.as.t, "Activated");
	return signal_fire(vm, sig, NULL, 0);
}
