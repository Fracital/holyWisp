/*
 * src/engine/luau_vm.h - sandboxed, deterministic Luau-subset interpreter for holyWisp's Roblox
 * engine. Single-threaded per VM instance (owned by the worker/lobby thread that created it).
 */
#ifndef HOLYWISP_ENGINE_LUAU_VM_H
#define HOLYWISP_ENGINE_LUAU_VM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hw_luau_vm hw_luau_vm;
typedef struct hw_luau_program hw_luau_program;
typedef struct hw_luau_script hw_luau_script;
typedef struct hw_luau_str hw_luau_str;
typedef struct hw_luau_table hw_luau_table;
typedef struct hw_luau_func hw_luau_func;

typedef enum hw_luau_err {
	HW_LUAU_OK = 0,
	HW_LUAU_ERR_SYNTAX = -1,
	HW_LUAU_ERR_RUNTIME = -2,
	HW_LUAU_ERR_STEP_BUDGET = -3,
	HW_LUAU_ERR_OOM = -4,
	HW_LUAU_ERR_DEPTH = -5,
	HW_LUAU_ERR_INVALID = -6,
	HW_LUAU_YIELD = 1
} hw_luau_err;

typedef enum hw_luau_type {
	HW_LUAU_NIL = 0,
	HW_LUAU_BOOL = 1,
	HW_LUAU_NUM = 2,
	HW_LUAU_STR = 3,
	HW_LUAU_TABLE = 4,
	HW_LUAU_FUNC = 5,
	HW_LUAU_CFUNC = 6
} hw_luau_type;

typedef struct hw_luau_val hw_luau_val;

typedef int (*hw_luau_cfunc)(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);
typedef void (*hw_luau_print_fn)(void *ctx, int is_warn, const char *msg);

struct hw_luau_val {
	hw_luau_type type;
	union {
		int b;
		double n;
		hw_luau_str *s;
		hw_luau_table *t;
		hw_luau_func *f;
		hw_luau_cfunc cf;
	} as;
};

#define HW_LUAU_DEFAULT_STEP_BUDGET 100000u
#define HW_LUAU_DEFAULT_MEM_LIMIT   (2u * 1024u * 1024u)
#define HW_LUAU_DEFAULT_SEED        0x5EED123456789ABCULL

typedef struct hw_luau_config {
	uint64_t step_budget; // max interpreter steps per execution/tick (0 -> default)
	size_t mem_limit;     // hard heap cap in bytes for VM allocations (0 -> default)
	uint64_t rng_seed;    // deterministic PRNG seed (0 -> default)
	hw_luau_print_fn print_cb;
	void *print_ctx;
} hw_luau_config;

// Value constructors.
static inline hw_luau_val hw_luau_nil(void) {
	hw_luau_val v;
	v.type = HW_LUAU_NIL;
	v.as.n = 0.0;
	return v;
}

static inline hw_luau_val hw_luau_bool(int b) {
	hw_luau_val v;
	v.type = HW_LUAU_BOOL;
	v.as.b = b ? 1 : 0;
	return v;
}

static inline hw_luau_val hw_luau_num(double n) {
	hw_luau_val v;
	v.type = HW_LUAU_NUM;
	v.as.n = n;
	return v;
}

static inline hw_luau_val hw_luau_cfunc_val(hw_luau_cfunc fn) {
	hw_luau_val v;
	v.type = HW_LUAU_CFUNC;
	v.as.cf = fn;
	return v;
}

static inline hw_luau_val hw_luau_table_val(hw_luau_table *t) {
	hw_luau_val v;
	v.type = HW_LUAU_TABLE;
	v.as.t = t;
	return v;
}

static inline hw_luau_val hw_luau_str_val(hw_luau_str *s) {
	hw_luau_val v;
	v.type = HW_LUAU_STR;
	v.as.s = s;
	return v;
}

// Compile source into a read-only AST program that may be executed across many VMs.
// Returns NULL on syntax error and writes a diagnostic into err (if non-NULL).
hw_luau_program *hw_luau_compile(const char *src, size_t len, char *err, size_t err_cap);
const uint8_t *hw_luau_program_bytecode(const hw_luau_program *prog, size_t *out_len);
void hw_luau_program_free(hw_luau_program *prog);

// VM lifecycle.
hw_luau_vm *hw_luau_vm_new(const hw_luau_config *cfg);
void hw_luau_vm_free(hw_luau_vm *vm);
hw_luau_vm *hw_luau_vm_create(const hw_luau_config *cfg);
void hw_luau_vm_destroy(hw_luau_vm *vm);

// Per-script handle API (for lobby orchestrator / place script loading).
hw_luau_script *hw_luau_load_source(hw_luau_vm *vm, const char *name, const char *src, size_t len);
hw_luau_err hw_luau_step(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget);
hw_luau_err hw_luau_step_env(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget, hw_luau_table *env);
hw_luau_err hw_luau_script_status(const hw_luau_script *script);
const char *hw_luau_script_error(const hw_luau_script *script);
const char *hw_luau_script_name(const hw_luau_script *script);
void hw_luau_script_free(hw_luau_script *script);

// Budget & limits.
void hw_luau_vm_set_step_budget(hw_luau_vm *vm, uint64_t budget);
void hw_luau_vm_reset_budget(hw_luau_vm *vm);
void hw_luau_vm_set_mem_limit(hw_luau_vm *vm, size_t limit);
uint64_t hw_luau_vm_steps_used(const hw_luau_vm *vm);
size_t hw_luau_vm_mem_used(const hw_luau_vm *vm);

// Deterministic simulation clock (never reads wall clock).
void hw_luau_vm_set_tick(hw_luau_vm *vm, uint64_t tick, double dt);
uint64_t hw_luau_vm_tick_count(const hw_luau_vm *vm);
double hw_luau_vm_sim_time(const hw_luau_vm *vm);
double hw_luau_vm_dt(const hw_luau_vm *vm);

// Execution.
hw_luau_err hw_luau_vm_exec_program(hw_luau_vm *vm, const hw_luau_program *prog);
hw_luau_err hw_luau_vm_exec_program_async(hw_luau_vm *vm, const hw_luau_program *prog);
hw_luau_err hw_luau_vm_exec_program_env_async(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                              hw_luau_table *env);
hw_luau_err hw_luau_vm_exec_program_env(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                        hw_luau_table *env, hw_luau_val *out);
hw_luau_err hw_luau_vm_load_program(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                    hw_luau_table *env, hw_luau_val *out_fn);
hw_luau_err hw_luau_vm_exec(hw_luau_vm *vm, const char *src, size_t len);
hw_luau_err hw_luau_vm_call(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs, hw_luau_val *out);

// Coroutine thread execution & yielding (wait / task.wait / Signal:Wait).
// hw_luau_vm_yield_wait / hw_luau_vm_yield_signal return 1 if the active coroutine was marked to
// yield (the C function should return immediately so the bridge suspends it with lua_yield), or
// 0 when called outside a yieldable coroutine thread.
int hw_luau_vm_is_yieldable(const hw_luau_vm *vm);
int hw_luau_vm_yield_wait(hw_luau_vm *vm, double duration_sec);
int hw_luau_vm_yield_signal(hw_luau_vm *vm, hw_luau_val sig);
hw_luau_err hw_luau_vm_resume_due_threads(hw_luau_vm *vm, double sim_time, double dt);
hw_luau_err hw_luau_vm_resume_signal_waiters(hw_luau_vm *vm, hw_luau_val sig, const hw_luau_val *args, int nargs);
hw_luau_err hw_luau_vm_spawn_thread(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_val *out);
uint64_t hw_luau_vm_spawn_thread_id(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_err *out_err);
uint64_t hw_luau_vm_delay_thread(hw_luau_vm *vm, double delay_sec, hw_luau_val fn, const hw_luau_val *args, int nargs);
int hw_luau_vm_cancel_thread(hw_luau_vm *vm, uint64_t thread_id);
size_t hw_luau_vm_yielded_thread_count(const hw_luau_vm *vm);

// Error and output inspection.
hw_luau_err hw_luau_vm_status(const hw_luau_vm *vm);
const char *hw_luau_vm_last_error(const hw_luau_vm *vm);
void hw_luau_vm_clear_error(hw_luau_vm *vm);
void hw_luau_vm_set_error(hw_luau_vm *vm, hw_luau_err code, const char *fmt, ...);
const char *hw_luau_vm_output(const hw_luau_vm *vm);
void hw_luau_vm_clear_output(hw_luau_vm *vm);
void hw_luau_vm_emit_print(hw_luau_vm *vm, int is_warn, const char *msg);

// Tracked VM heap allocator (counts toward mem_limit).
void *hw_luau_alloc(hw_luau_vm *vm, size_t size);
void *hw_luau_realloc(hw_luau_vm *vm, void *ptr, size_t old_size, size_t new_size);
void hw_luau_free(hw_luau_vm *vm, void *ptr, size_t size);

// Host userdata pointer attached to the VM (used by luau_roblox_api).
void hw_luau_vm_set_host_ctx(hw_luau_vm *vm, void *ctx, void (*free_fn)(hw_luau_vm *vm, void *ctx));
void *hw_luau_vm_host_ctx(const hw_luau_vm *vm);

// Strings.
hw_luau_str *hw_luau_str_new(hw_luau_vm *vm, const char *data, size_t len);
hw_luau_str *hw_luau_str_from_cstr(hw_luau_vm *vm, const char *s);
const char *hw_luau_str_data(const hw_luau_str *s);
size_t hw_luau_str_len(const hw_luau_str *s);

// Tables and metatables.
hw_luau_table *hw_luau_table_new(hw_luau_vm *vm);
int hw_luau_table_set(hw_luau_vm *vm, hw_luau_table *t, hw_luau_val key, hw_luau_val val);
int hw_luau_table_set_str(hw_luau_vm *vm, hw_luau_table *t, const char *key, hw_luau_val val);
int hw_luau_table_set_idx(hw_luau_vm *vm, hw_luau_table *t, int64_t idx, hw_luau_val val);
hw_luau_val hw_luau_table_get(const hw_luau_table *t, hw_luau_val key);
hw_luau_val hw_luau_table_get_str(const hw_luau_table *t, const char *key);
hw_luau_val hw_luau_table_get_idx(const hw_luau_table *t, int64_t idx);
size_t hw_luau_table_len(const hw_luau_table *t);
void hw_luau_table_set_metatable(hw_luau_table *t, hw_luau_table *mt);
hw_luau_table *hw_luau_table_get_metatable(const hw_luau_table *t);

// Globals.
hw_luau_table *hw_luau_vm_globals(hw_luau_vm *vm);
int hw_luau_vm_set_global(hw_luau_vm *vm, const char *name, hw_luau_val val);
hw_luau_val hw_luau_vm_get_global(const hw_luau_vm *vm, const char *name);

// Deterministic math helpers (no libm dependency).
double hw_luau_sqrt(double x);
double hw_luau_sin(double x);
double hw_luau_cos(double x);
double hw_luau_tan(double x);
double hw_luau_atan2(double y, double x);
double hw_luau_floor(double x);
double hw_luau_ceil(double x);
double hw_luau_fmod(double x, double y);
double hw_luau_pow(double base, double exp);

// Value utilities.
int hw_luau_val_truthy(hw_luau_val v);
int hw_luau_val_equal(hw_luau_vm *vm, hw_luau_val a, hw_luau_val b);
hw_luau_str *hw_luau_val_tostring(hw_luau_vm *vm, hw_luau_val v);

// Table iteration helper: returns 1 and writes next (key, val) into out_k / out_v, or 0 at end.
// Pass *cursor = 0 to start.
int hw_luau_table_next(hw_luau_vm *vm, const hw_luau_table *t, size_t *cursor, hw_luau_val *out_k, hw_luau_val *out_v);

#ifdef __cplusplus
}
#endif

#endif
