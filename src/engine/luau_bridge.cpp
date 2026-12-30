/*
 * src/engine/luau_bridge.cpp - extern "C" bridge implementing src/engine/luau_vm.h
 * directly on top of Roblox's real open-source Luau (luau-lang/luau) compiler & VM.
 */
#include "Luau/Compiler.h"
#include "lua.h"
#include "lualib.h"
#include "luau_vm.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct hw_luau_program {
	std::string bytecode;
};

struct hw_luau_script {
	char name[128];
	hw_luau_program *prog;
	hw_luau_err status;
	char err[512];
	int started;
	int failed;
};

struct hw_luau_str {
	hw_luau_vm *vm;
	size_t len;
	char *data;
};

struct hw_luau_table {
	hw_luau_vm *vm;
	int ref; // LUA_REGISTRYINDEX ref, or -2 for LUA_GLOBALSINDEX
};

struct hw_luau_func {
	hw_luau_vm *vm;
	int ref; // LUA_REGISTRYINDEX ref
};

struct hw_luau_vm;

enum hw_yield_kind {
	HW_YIELD_NONE = 0,
	HW_YIELD_WAIT = 1,
	HW_YIELD_SIGNAL = 2
};

struct hw_yielded_thread {
	uint64_t id;
	lua_State *co;
	int thread_ref;
	hw_yield_kind kind;
	bool started;
	int initial_nargs;
	double wait_start;
	double wake_time;
	const void *sig_ptr;
	int sig_ref;
};

struct hw_luau_vm {
	lua_State *L;
	lua_State *active_L;

	uint64_t step_budget;
	uint64_t steps_used;
	size_t mem_limit;
	size_t total_alloc;
	size_t base_alloc;
	size_t mem_used;
	bool ready;
	bool budget_exceeded;
	bool oom_triggered;

	bool yield_pending;
	hw_yield_kind pending_kind;
	double pending_wait_start;
	double pending_wake_time;
	const void *pending_sig_ptr;
	int pending_sig_ref;
	uint64_t next_thread_id;
	int resume_depth;
	std::unordered_set<uint64_t> cancelled_in_flight;
	std::vector<hw_yielded_thread> wait_threads;
	std::vector<hw_yielded_thread> signal_threads;

	uint64_t rng_state;
	uint64_t tick_count;
	double sim_time;
	double dt;

	hw_luau_print_fn print_cb;
	void *print_ctx;

	hw_luau_err status;
	char last_error[512];
	std::string output;

	void *host_ctx;
	void (*host_free)(hw_luau_vm *, void *);

	hw_luau_table globals_handle;
	std::unordered_map<const void *, hw_luau_table *> table_cache;
	std::unordered_map<const void *, hw_luau_func *> func_cache;
	std::unordered_map<std::string, hw_luau_str *> str_intern;
	std::vector<hw_luau_table *> owned_tables;
	std::vector<hw_luau_func *> owned_funcs;
	std::vector<hw_luau_str *> owned_strs;
};

static const size_t HW_LUAU_MAX_YIELDED_THREADS = 4096;
static const size_t HW_LUAU_MAX_INTERN_LEN = 128;
static const size_t HW_LUAU_MAX_INTERN_ENTRIES = 4096;

static inline hw_luau_vm *vm_from_L(lua_State *L) {
	return static_cast<hw_luau_vm *>(lua_callbacks(L)->userdata);
}

static uint64_t xorshift64(uint64_t *state) {
	uint64_t x = *state;
	if (x == 0) x = HW_LUAU_DEFAULT_SEED;
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	*state = x;
	return x * 0x2545F4914F6CDD1DULL;
}

// ---- Tracked allocator & interrupt hook -------------------------------------------------------

static void *bridge_lua_alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
	hw_luau_vm *vm = static_cast<hw_luau_vm *>(ud);
	if (nsize == 0) {
		if (ptr) {
			if (vm->total_alloc >= osize)
				vm->total_alloc -= osize;
			else
				vm->total_alloc = 0;
			if (vm->ready) {
				vm->mem_used = (vm->total_alloc > vm->base_alloc) ? (vm->total_alloc - vm->base_alloc) : 0;
			}
			std::free(ptr);
		}
		return nullptr;
	}

	size_t old_sz = ptr ? osize : 0;
	if (vm->ready && nsize > old_sz) {
		size_t delta = nsize - old_sz;
		if (vm->mem_used + delta > vm->mem_limit) {
			vm->oom_triggered = true;
			vm->status = HW_LUAU_ERR_OOM;
			std::snprintf(vm->last_error, sizeof(vm->last_error), "memory limit exceeded (%zu bytes)", vm->mem_limit);
			return nullptr;
		}
	}

	void *np = std::realloc(ptr, nsize);
	if (!np) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		std::snprintf(vm->last_error, sizeof(vm->last_error), "out of memory");
		return nullptr;
	}

	if (nsize >= old_sz)
		vm->total_alloc += (nsize - old_sz);
	else if (vm->total_alloc >= (old_sz - nsize))
		vm->total_alloc -= (old_sz - nsize);
	else
		vm->total_alloc = 0;

	if (vm->ready) {
		vm->mem_used = (vm->total_alloc > vm->base_alloc) ? (vm->total_alloc - vm->base_alloc) : 0;
	}
	return np;
}

static void bridge_interrupt(lua_State *L, int gc) {
	if (gc >= 0) return;
	hw_luau_vm *vm = vm_from_L(L);
	if (!vm) return;
	vm->steps_used++;
	if (vm->steps_used > vm->step_budget) {
		vm->budget_exceeded = true;
		vm->status = HW_LUAU_ERR_STEP_BUDGET;
		std::snprintf(vm->last_error, sizeof(vm->last_error), "CPU step budget exceeded (%llu)",
		              static_cast<unsigned long long>(vm->step_budget));
		luaL_error(L, "CPU step budget exceeded");
	}
}

// ---- Value conversion helpers -----------------------------------------------------------------

static hw_luau_str *make_str_handle(hw_luau_vm *vm, const char *data, size_t len) {
	if (len <= HW_LUAU_MAX_INTERN_LEN) {
		std::string key(len > 0 && data ? data : "", len);
		auto it = vm->str_intern.find(key);
		if (it != vm->str_intern.end()) return it->second;
	}
	hw_luau_str *s = static_cast<hw_luau_str *>(std::malloc(sizeof(hw_luau_str)));
	if (!s) return nullptr;
	char *buf = static_cast<char *>(std::malloc(len + 1));
	if (!buf) {
		std::free(s);
		return nullptr;
	}
	if (len > 0 && data) std::memcpy(buf, data, len);
	buf[len] = '\0';
	s->vm = vm;
	s->len = len;
	s->data = buf;
	vm->owned_strs.push_back(s);
	if (len <= HW_LUAU_MAX_INTERN_LEN && vm->str_intern.size() < HW_LUAU_MAX_INTERN_ENTRIES) {
		vm->str_intern.emplace(std::string(buf, len), s);
	}
	return s;
}

static hw_luau_table *wrap_table_at(hw_luau_vm *vm, lua_State *L, int idx) {
	const void *ptr = lua_topointer(L, idx);
	auto it = vm->table_cache.find(ptr);
	if (it != vm->table_cache.end()) return it->second;

	hw_luau_table *t = static_cast<hw_luau_table *>(std::malloc(sizeof(hw_luau_table)));
	if (!t) return nullptr;
	t->vm = vm;
	t->ref = lua_ref(L, idx);
	vm->table_cache[ptr] = t;
	vm->owned_tables.push_back(t);
	return t;
}

static hw_luau_func *wrap_func_at(hw_luau_vm *vm, lua_State *L, int idx) {
	const void *ptr = lua_topointer(L, idx);
	auto it = vm->func_cache.find(ptr);
	if (it != vm->func_cache.end()) return it->second;

	hw_luau_func *f = static_cast<hw_luau_func *>(std::malloc(sizeof(hw_luau_func)));
	if (!f) return nullptr;
	f->vm = vm;
	f->ref = lua_ref(L, idx);
	vm->func_cache[ptr] = f;
	vm->owned_funcs.push_back(f);
	return f;
}

static int bridge_cfunc_trampoline(lua_State *L);
static void clear_pending_yield(hw_luau_vm *vm);

static void push_table_handle(lua_State *L, const hw_luau_table *t) {
	if (!t) {
		lua_pushnil(L);
		return;
	}
	if (t->ref == -2) {
		lua_pushvalue(L, LUA_GLOBALSINDEX);
	} else {
		lua_getref(L, t->ref);
	}
}

static void push_val(lua_State *L, hw_luau_val v) {
	switch (v.type) {
	case HW_LUAU_NIL:
		lua_pushnil(L);
		break;
	case HW_LUAU_BOOL:
		lua_pushboolean(L, v.as.b ? 1 : 0);
		break;
	case HW_LUAU_NUM:
		lua_pushnumber(L, v.as.n);
		break;
	case HW_LUAU_STR:
		if (v.as.s && v.as.s->data)
			lua_pushlstring(L, v.as.s->data, v.as.s->len);
		else
			lua_pushlstring(L, "", 0);
		break;
	case HW_LUAU_TABLE:
		push_table_handle(L, v.as.t);
		break;
	case HW_LUAU_FUNC:
		if (v.as.f)
			lua_getref(L, v.as.f->ref);
		else
			lua_pushnil(L);
		break;
	case HW_LUAU_CFUNC:
		if (v.as.cf) {
			lua_pushlightuserdata(L, reinterpret_cast<void *>(v.as.cf));
			lua_pushcclosure(L, bridge_cfunc_trampoline, "hw_cfunc", 1);
		} else {
			lua_pushnil(L);
		}
		break;
	}
}

static hw_luau_val lua_to_val(hw_luau_vm *vm, lua_State *L, int idx) {
	int t = lua_type(L, idx);
	switch (t) {
	case LUA_TBOOLEAN:
		return hw_luau_bool(lua_toboolean(L, idx));
	case LUA_TNUMBER:
		return hw_luau_num(lua_tonumber(L, idx));
	case LUA_TSTRING: {
		size_t len = 0;
		const char *s = lua_tolstring(L, idx, &len);
		hw_luau_str *hs = make_str_handle(vm, s, len);
		return hs ? hw_luau_str_val(hs) : hw_luau_nil();
	}
	case LUA_TTABLE: {
		hw_luau_table *ht = wrap_table_at(vm, L, idx);
		return ht ? hw_luau_table_val(ht) : hw_luau_nil();
	}
	case LUA_TFUNCTION: {
		hw_luau_func *hf = wrap_func_at(vm, L, idx);
		if (!hf) return hw_luau_nil();
		hw_luau_val v;
		v.type = HW_LUAU_FUNC;
		v.as.f = hf;
		return v;
	}
	default:
		return hw_luau_nil();
	}
}

static int bridge_cfunc_trampoline(lua_State *L) {
	hw_luau_vm *vm = vm_from_L(L);
	hw_luau_cfunc fn = reinterpret_cast<hw_luau_cfunc>(lua_tolightuserdata(L, lua_upvalueindex(1)));
	if (!vm || !fn) return 0;

	int nargs = lua_gettop(L);
	hw_luau_val stack_args[16];
	std::vector<hw_luau_val> heap_args;
	hw_luau_val *args = stack_args;
	if (nargs > 16) {
		heap_args.resize(static_cast<size_t>(nargs));
		args = heap_args.data();
	}
	for (int i = 0; i < nargs; i++) {
		args[i] = lua_to_val(vm, L, i + 1);
	}

	lua_State *prev_L = vm->active_L;
	vm->active_L = L;
	hw_luau_val out = hw_luau_nil();
	int rc = fn(vm, args, nargs, &out);
	vm->active_L = prev_L;

	if (vm->budget_exceeded) {
		if (vm->yield_pending) clear_pending_yield(vm);
		luaL_error(L, "CPU step budget exceeded");
	}
	if (vm->oom_triggered) {
		if (vm->yield_pending) clear_pending_yield(vm);
		luaL_error(L, "memory limit exceeded");
	}
	if (vm->yield_pending) {
		return lua_yield(L, 0);
	}
	if (rc != 0 && rc != HW_LUAU_YIELD) {
		luaL_error(L, "%s", vm->last_error[0] ? vm->last_error : "C function error");
	}
	push_val(L, out);
	return 1;
}

// ---- Sandboxed builtins (print, warn, pcall, xpcall, math.random) -----------------------------

static int bridge_print_common(lua_State *L, int is_warn) {
	hw_luau_vm *vm = vm_from_L(L);
	int n = lua_gettop(L);
	std::string line;
	for (int i = 1; i <= n; i++) {
		if (i > 1) line.push_back('\t');
		size_t len = 0;
		const char *s = luaL_tolstring(L, i, &len);
		if (s) line.append(s, len);
		lua_pop(L, 1);
	}
	hw_luau_vm_emit_print(vm, is_warn, line.c_str());
	return 0;
}

static int bridge_print(lua_State *L) {
	return bridge_print_common(L, 0);
}

static int bridge_warn(lua_State *L) {
	return bridge_print_common(L, 1);
}

static int bridge_typeof(lua_State *L) {
	luaL_checkany(L, 1);
	if (luaL_getmetafield(L, 1, "__type")) {
		if (lua_isstring(L, -1)) return 1;
		lua_pop(L, 1);
	}
	lua_pushstring(L, luaL_typename(L, 1));
	return 1;
}

static int bridge_pcall_cont(lua_State *L, int status) {
	hw_luau_vm *vm = vm_from_L(L);
	if (status != LUA_OK && vm && (vm->budget_exceeded || vm->oom_triggered || status == LUA_ERRMEM)) {
		if (status == LUA_ERRMEM) vm->oom_triggered = true;
		lua_error(L);
	}
	lua_checkstack(L, 1);
	if (status == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_insert(L, 1);
		return lua_gettop(L);
	}
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
}

static int bridge_pcall(lua_State *L) {
	luaL_checkany(L, 1);
	return lua_pcallyieldable(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
}

static int bridge_xpcall_cont(lua_State *L, int status) {
	hw_luau_vm *vm = vm_from_L(L);
	if (status != LUA_OK && vm && (vm->budget_exceeded || vm->oom_triggered || status == LUA_ERRMEM)) {
		if (status == LUA_ERRMEM) vm->oom_triggered = true;
		lua_error(L);
	}
	if (status == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_replace(L, 1);
		return lua_gettop(L);
	}
	lua_checkstack(L, 1);
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
}

static int bridge_xpcall(lua_State *L) {
	luaL_checkany(L, 1);
	luaL_checktype(L, 2, LUA_TFUNCTION);
	// Swap err handler to slot 1 so lua_pcallyieldable errfunc=1 works.
	lua_pushvalue(L, 1);
	lua_pushvalue(L, 2);
	lua_replace(L, 1);
	lua_replace(L, 2);
	return lua_pcallyieldable(L, lua_gettop(L) - 2, LUA_MULTRET, 1);
}

static int bridge_math_random(lua_State *L) {
	hw_luau_vm *vm = vm_from_L(L);
	uint64_t r = xorshift64(&vm->rng_state);
	double u = static_cast<double>(r >> 11) * (1.0 / 9007199254740992.0);
	int n = lua_gettop(L);
	if (n == 0) {
		lua_pushnumber(L, u);
		return 1;
	}
	if (n == 1) {
		int64_t hi = static_cast<int64_t>(luaL_checknumber(L, 1));
		if (hi < 1) luaL_argerror(L, 1, "interval is empty");
		lua_pushnumber(L, static_cast<double>(1 + static_cast<int64_t>(u * static_cast<double>(hi))));
		return 1;
	}
	int64_t lo = static_cast<int64_t>(luaL_checknumber(L, 1));
	int64_t hi = static_cast<int64_t>(luaL_checknumber(L, 2));
	if (lo > hi) luaL_argerror(L, 2, "interval is empty");
	double span = static_cast<double>(hi) - static_cast<double>(lo) + 1.0;
	lua_pushnumber(L, static_cast<double>(lo + static_cast<int64_t>(u * span)));
	return 1;
}

static int bridge_math_randomseed(lua_State *L) {
	hw_luau_vm *vm = vm_from_L(L);
	double s = luaL_checknumber(L, 1);
	uint64_t seed = static_cast<uint64_t>(static_cast<int64_t>(s));
	vm->rng_state = seed ? seed : HW_LUAU_DEFAULT_SEED;
	return 0;
}

static hw_luau_err classify_state_error(hw_luau_vm *vm, lua_State *L, int st) {
	const char *msg = lua_tostring(L, -1);
	if (msg) {
		std::snprintf(vm->last_error, sizeof(vm->last_error), "%s", msg);
	}
	lua_pop(L, 1);

	if (vm->budget_exceeded) {
		vm->status = HW_LUAU_ERR_STEP_BUDGET;
		return HW_LUAU_ERR_STEP_BUDGET;
	}
	if (vm->oom_triggered || st == LUA_ERRMEM) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		if (!vm->last_error[0]) std::snprintf(vm->last_error, sizeof(vm->last_error), "out of memory");
		return HW_LUAU_ERR_OOM;
	}
	if (std::strstr(vm->last_error, "stack overflow") != nullptr) {
		vm->status = HW_LUAU_ERR_DEPTH;
		return HW_LUAU_ERR_DEPTH;
	}
	vm->status = HW_LUAU_ERR_RUNTIME;
	return HW_LUAU_ERR_RUNTIME;
}

static hw_luau_err classify_pcall_error(hw_luau_vm *vm, int st) {
	return classify_state_error(vm, vm->L, st);
}

static void clear_pending_yield(hw_luau_vm *vm) {
	if (vm->pending_kind == HW_YIELD_SIGNAL && vm->pending_sig_ref != LUA_NOREF && vm->L) {
		lua_unref(vm->L, vm->pending_sig_ref);
	}
	vm->yield_pending = false;
	vm->pending_kind = HW_YIELD_NONE;
	vm->pending_wait_start = 0.0;
	vm->pending_wake_time = 0.0;
	vm->pending_sig_ptr = nullptr;
	vm->pending_sig_ref = LUA_NOREF;
	vm->next_thread_id = 0;
	vm->resume_depth = 0;
}

static hw_luau_err resume_thread_locked(hw_luau_vm *vm, lua_State *co, int thread_ref, int narg, hw_luau_val *out,
                                        uint64_t thread_id = 0) {
	lua_State *prev_L = vm->active_L;
	vm->active_L = co;
	int st = lua_resume(co, vm->L, narg);
	vm->active_L = prev_L;

	if (st == LUA_YIELD) {
		if (vm->yield_pending) {
			size_t total_yielded = vm->wait_threads.size() + vm->signal_threads.size();
			if (total_yielded >= HW_LUAU_MAX_YIELDED_THREADS) {
				clear_pending_yield(vm);
				lua_unref(vm->L, thread_ref);
				vm->status = HW_LUAU_ERR_RUNTIME;
				std::snprintf(vm->last_error, sizeof(vm->last_error), "yielded thread limit exceeded (%zu)",
				              HW_LUAU_MAX_YIELDED_THREADS);
				return HW_LUAU_ERR_RUNTIME;
			}
			hw_yielded_thread entry;
			entry.id = thread_id ? thread_id : (++vm->next_thread_id);
			entry.co = co;
			entry.thread_ref = thread_ref;
			entry.kind = vm->pending_kind;
			entry.started = true;
			entry.initial_nargs = 0;
			entry.wait_start = vm->pending_wait_start;
			entry.wake_time = vm->pending_wake_time;
			entry.sig_ptr = vm->pending_sig_ptr;
			entry.sig_ref = vm->pending_sig_ref;
			vm->yield_pending = false;
			vm->pending_kind = HW_YIELD_NONE;
			vm->pending_sig_ptr = nullptr;
			vm->pending_sig_ref = LUA_NOREF;
	vm->next_thread_id = 0;
	vm->resume_depth = 0;
			if (entry.kind == HW_YIELD_WAIT) {
				vm->wait_threads.push_back(entry);
			} else if (entry.kind == HW_YIELD_SIGNAL) {
				vm->signal_threads.push_back(entry);
			} else {
				lua_unref(vm->L, thread_ref);
			}
		} else {
			// Direct coroutine.yield() without our wait/signal hooks: unref since host won't resume.
			lua_unref(vm->L, thread_ref);
		}
		return HW_LUAU_YIELD;
	}

	if (vm->yield_pending) clear_pending_yield(vm);

	if (st != LUA_OK) {
		hw_luau_err err = classify_state_error(vm, co, st);
		lua_unref(vm->L, thread_ref);
		return err;
	}

	if (out && lua_gettop(co) >= 1) {
		*out = lua_to_val(vm, co, -1);
	}
	lua_settop(co, 0);
	lua_unref(vm->L, thread_ref);
	return HW_LUAU_OK;
}

// ---- Public extern "C" API --------------------------------------------------------------------

extern "C" {

hw_luau_program *hw_luau_compile(const char *src, size_t len, char *err, size_t err_cap) {
	if (!src) {
		if (err && err_cap > 0) std::snprintf(err, err_cap, "null source");
		return nullptr;
	}
	Luau::CompileOptions opts;
	opts.optimizationLevel = 1;
	opts.debugLevel = 1;
	std::string bc = Luau::compile(std::string(src, len), opts);
	if (bc.empty() || bc[0] == 0) {
		if (err && err_cap > 0) {
			std::string msg = bc.size() > 1 ? bc.substr(1) : "syntax error";
			std::snprintf(err, err_cap, "%s", msg.c_str());
		}
		return nullptr;
	}
	hw_luau_program *p = new hw_luau_program();
	p->bytecode = std::move(bc);
	return p;
}

const uint8_t *hw_luau_program_bytecode(const hw_luau_program *prog, size_t *out_len) {
	if (!prog || prog->bytecode.empty()) {
		if (out_len) *out_len = 0;
		return nullptr;
	}
	if (out_len) *out_len = prog->bytecode.size();
	return reinterpret_cast<const uint8_t *>(prog->bytecode.data());
}

void hw_luau_program_free(hw_luau_program *prog) {
	delete prog;
}

hw_luau_vm *hw_luau_vm_new(const hw_luau_config *cfg) {
	hw_luau_vm *vm = new hw_luau_vm();
	vm->L = nullptr;
	vm->active_L = nullptr;
	vm->step_budget = (cfg && cfg->step_budget > 0) ? cfg->step_budget : HW_LUAU_DEFAULT_STEP_BUDGET;
	vm->steps_used = 0;
	vm->mem_limit = (cfg && cfg->mem_limit > 0) ? cfg->mem_limit : HW_LUAU_DEFAULT_MEM_LIMIT;
	vm->total_alloc = 0;
	vm->base_alloc = 0;
	vm->mem_used = 0;
	vm->ready = false;
	vm->budget_exceeded = false;
	vm->oom_triggered = false;
	vm->yield_pending = false;
	vm->pending_kind = HW_YIELD_NONE;
	vm->pending_wait_start = 0.0;
	vm->pending_wake_time = 0.0;
	vm->pending_sig_ptr = nullptr;
	vm->pending_sig_ref = LUA_NOREF;
	vm->next_thread_id = 0;
	vm->resume_depth = 0;
	vm->rng_state = (cfg && cfg->rng_seed != 0) ? cfg->rng_seed : HW_LUAU_DEFAULT_SEED;
	vm->tick_count = 0;
	vm->sim_time = 0.0;
	vm->dt = 1.0 / 60.0;
	vm->print_cb = cfg ? cfg->print_cb : nullptr;
	vm->print_ctx = cfg ? cfg->print_ctx : nullptr;
	vm->status = HW_LUAU_OK;
	vm->last_error[0] = '\0';
	vm->host_ctx = nullptr;
	vm->host_free = nullptr;
	vm->globals_handle.vm = vm;
	vm->globals_handle.ref = -2;

	lua_State *L = lua_newstate(bridge_lua_alloc, vm);
	if (!L) {
		delete vm;
		return nullptr;
	}
	vm->L = L;

	lua_callbacks(L)->userdata = vm;
	lua_callbacks(L)->interrupt = bridge_interrupt;

	// Open ONLY sandbox-safe standard libraries (zero os / io / debug / package / require).
	const luaL_Reg safe_libs[] = {
	    {"", luaopen_base},
	    {LUA_COLIBNAME, luaopen_coroutine},
	    {LUA_TABLIBNAME, luaopen_table},
	    {LUA_STRLIBNAME, luaopen_string},
	    {LUA_MATHLIBNAME, luaopen_math},
	    {LUA_BITLIBNAME, luaopen_bit32},
	    {LUA_UTF8LIBNAME, luaopen_utf8},
	    {LUA_BUFFERLIBNAME, luaopen_buffer},
	    {LUA_VECLIBNAME, luaopen_vector},
	    {nullptr, nullptr},
	};
	for (const luaL_Reg *lib = safe_libs; lib->func; lib++) {
		lua_pushcfunction(L, lib->func, nullptr);
		lua_pushstring(L, lib->name);
		lua_call(L, 1, 0);
	}

	// Ensure dangerous globals are absent.
	const char *banned[] = {"os",         "io",    "require", "dofile",         "loadfile", "load",
	                        "loadstring", "debug", "package", "collectgarbage", "getfenv",  "setfenv"};
	for (const char *name : banned) {
		lua_pushnil(L);
		lua_setglobal(L, name);
	}

	// Deterministic math.random / math.randomseed.
	lua_getglobal(L, "math");
	if (lua_istable(L, -1)) {
		lua_pushcfunction(L, bridge_math_random, "random");
		lua_setfield(L, -2, "random");
		lua_pushcfunction(L, bridge_math_randomseed, "randomseed");
		lua_setfield(L, -2, "randomseed");
	}
	lua_pop(L, 1);

	// Capture print/warn, Roblox-aware typeof, and install uncatchable pcall/xpcall/ypcall.
	lua_pushcfunction(L, bridge_print, "print");
	lua_setglobal(L, "print");
	lua_pushcfunction(L, bridge_warn, "warn");
	lua_setglobal(L, "warn");
	lua_pushcfunction(L, bridge_typeof, "typeof");
	lua_setglobal(L, "typeof");
	lua_pushcclosurek(L, bridge_pcall, "pcall", 0, bridge_pcall_cont);
	lua_setglobal(L, "pcall");
	lua_pushcclosurek(L, bridge_pcall, "ypcall", 0, bridge_pcall_cont);
	lua_setglobal(L, "ypcall");
	lua_pushcclosurek(L, bridge_xpcall, "xpcall", 0, bridge_xpcall_cont);
	lua_setglobal(L, "xpcall");

	// Sandbox builtin libraries as read-only, then give this thread a writable global overlay.
	luaL_sandbox(L);
	luaL_sandboxthread(L);
	lua_setsafeenv(L, LUA_GLOBALSINDEX, false);

	// Record baseline VM init memory so small per-VM caps (e.g. 64 KiB) measure script/API usage.
	vm->base_alloc = vm->total_alloc;
	vm->mem_used = 0;
	vm->ready = true;
	return vm;
}

void hw_luau_vm_free(hw_luau_vm *vm) {
	if (!vm) return;
	if (vm->L) {
		clear_pending_yield(vm);
		for (const hw_yielded_thread &e : vm->wait_threads) {
			if (e.thread_ref != LUA_NOREF) lua_unref(vm->L, e.thread_ref);
		}
		for (const hw_yielded_thread &e : vm->signal_threads) {
			if (e.sig_ref != LUA_NOREF) lua_unref(vm->L, e.sig_ref);
			if (e.thread_ref != LUA_NOREF) lua_unref(vm->L, e.thread_ref);
		}
	}
	vm->wait_threads.clear();
	vm->signal_threads.clear();
	vm->cancelled_in_flight.clear();
	if (vm->host_ctx && vm->host_free) {
		vm->host_free(vm, vm->host_ctx);
		vm->host_ctx = nullptr;
	}
	if (vm->L) {
		lua_close(vm->L);
		vm->L = nullptr;
	}
	for (hw_luau_table *t : vm->owned_tables) std::free(t);
	for (hw_luau_func *f : vm->owned_funcs) std::free(f);
	for (hw_luau_str *s : vm->owned_strs) {
		std::free(s->data);
		std::free(s);
	}
	delete vm;
}

hw_luau_vm *hw_luau_vm_create(const hw_luau_config *cfg) {
	return hw_luau_vm_new(cfg);
}

void hw_luau_vm_destroy(hw_luau_vm *vm) {
	hw_luau_vm_free(vm);
}

hw_luau_script *hw_luau_load_source(hw_luau_vm *vm, const char *name, const char *src, size_t len) {
	(void)vm;
	if (!src) return nullptr;
	hw_luau_script *s = static_cast<hw_luau_script *>(std::calloc(1, sizeof(hw_luau_script)));
	if (!s) return nullptr;
	std::snprintf(s->name, sizeof(s->name), "%s", name ? name : "Script");
	s->prog = hw_luau_compile(src, len, s->err, sizeof(s->err));
	if (!s->prog) {
		s->status = HW_LUAU_ERR_SYNTAX;
		s->failed = 1;
	}
	return s;
}

static hw_luau_err exec_program_named_async(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname);

hw_luau_err hw_luau_step_env(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget, hw_luau_table *env) {
	if (!vm || !script) return HW_LUAU_ERR_INVALID;
	if (script->failed) return script->status;
	if (step_budget > 0) hw_luau_vm_set_step_budget(vm, step_budget);
	hw_luau_vm_reset_budget(vm);
	if (!script->started) {
		script->started = 1;
		hw_luau_err rc = env ? hw_luau_vm_exec_program_env_async(vm, script->prog, script->name, env)
		                     : exec_program_named_async(vm, script->prog, script->name);
		script->status = rc;
		if (rc < 0) {
			script->failed = 1;
			std::snprintf(script->err, sizeof(script->err), "%s", hw_luau_vm_last_error(vm));
		}
		return rc;
	}
	return HW_LUAU_OK;
}

hw_luau_err hw_luau_step(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget) {
	return hw_luau_step_env(vm, script, step_budget, nullptr);
}

hw_luau_err hw_luau_script_status(const hw_luau_script *script) {
	return script ? script->status : HW_LUAU_ERR_INVALID;
}

const char *hw_luau_script_error(const hw_luau_script *script) {
	return script ? script->err : "";
}

const char *hw_luau_script_name(const hw_luau_script *script) {
	return script ? script->name : "";
}

void hw_luau_script_free(hw_luau_script *script) {
	if (!script) return;
	hw_luau_program_free(script->prog);
	std::free(script);
}

void hw_luau_vm_set_step_budget(hw_luau_vm *vm, uint64_t budget) {
	if (!vm) return;
	vm->step_budget = budget > 0 ? budget : HW_LUAU_DEFAULT_STEP_BUDGET;
}

void hw_luau_vm_reset_budget(hw_luau_vm *vm) {
	if (!vm) return;
	vm->steps_used = 0;
	vm->budget_exceeded = false;
	vm->oom_triggered = false;
	vm->status = HW_LUAU_OK;
	vm->last_error[0] = '\0';
}

void hw_luau_vm_set_mem_limit(hw_luau_vm *vm, size_t limit) {
	if (!vm) return;
	vm->mem_limit = limit > 0 ? limit : HW_LUAU_DEFAULT_MEM_LIMIT;
}

uint64_t hw_luau_vm_steps_used(const hw_luau_vm *vm) {
	return vm ? vm->steps_used : 0;
}

size_t hw_luau_vm_mem_used(const hw_luau_vm *vm) {
	return vm ? vm->mem_used : 0;
}

void hw_luau_vm_set_tick(hw_luau_vm *vm, uint64_t tick, double dt) {
	if (!vm) return;
	vm->tick_count = tick;
	vm->dt = dt > 0.0 ? dt : (1.0 / 60.0);
	vm->sim_time = static_cast<double>(tick) * vm->dt;
}

uint64_t hw_luau_vm_tick_count(const hw_luau_vm *vm) {
	return vm ? vm->tick_count : 0;
}

double hw_luau_vm_sim_time(const hw_luau_vm *vm) {
	return vm ? vm->sim_time : 0.0;
}

double hw_luau_vm_dt(const hw_luau_vm *vm) {
	return vm ? vm->dt : (1.0 / 60.0);
}

hw_luau_err hw_luau_vm_exec_program_env_async(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                              hw_luau_table *env) {
	if (!vm || !vm->L || !prog) return HW_LUAU_ERR_INVALID;
	hw_luau_vm_reset_budget(vm);
	lua_State *L = vm->L;
	int top = lua_gettop(L);

	lua_State *co = lua_newthread(L);
	if (!co) {
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_OOM;
		return HW_LUAU_ERR_OOM;
	}
	int thread_ref = lua_ref(L, -1);
	lua_settop(L, top);

	int env_idx = 0;
	if (env) {
		push_table_handle(co, env);
		env_idx = lua_gettop(co);
		if (!lua_getmetatable(co, env_idx)) {
			lua_newtable(co);
			lua_pushvalue(co, LUA_GLOBALSINDEX);
			lua_setfield(co, -2, "__index");
			lua_setmetatable(co, env_idx);
		} else {
			lua_pop(co, 1);
		}
	}

	char cname[160];
	if (chunkname && chunkname[0]) {
		std::snprintf(cname, sizeof(cname), "=%s", chunkname);
	} else {
		std::snprintf(cname, sizeof(cname), "=script");
	}
	int lrc = luau_load(co, cname, prog->bytecode.data(), prog->bytecode.size(), env_idx);
	if (lrc != 0) {
		const char *msg = lua_tostring(co, -1);
		std::snprintf(vm->last_error, sizeof(vm->last_error), "%s", msg ? msg : "load error");
		lua_unref(L, thread_ref);
		vm->status = HW_LUAU_ERR_SYNTAX;
		return HW_LUAU_ERR_SYNTAX;
	}

	return resume_thread_locked(vm, co, thread_ref, 0, nullptr);
}

static hw_luau_err exec_program_named_async(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname) {
	return hw_luau_vm_exec_program_env_async(vm, prog, chunkname, nullptr);
}

hw_luau_err hw_luau_vm_exec_program_async(hw_luau_vm *vm, const hw_luau_program *prog) {
	return exec_program_named_async(vm, prog, "script");
}

hw_luau_err hw_luau_vm_load_program(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                    hw_luau_table *env, hw_luau_val *out_fn) {
	if (!vm || !vm->L || !prog || !out_fn) return HW_LUAU_ERR_INVALID;
	*out_fn = hw_luau_nil();
	lua_State *L = vm->L;
	int top = lua_gettop(L);

	int env_idx = 0;
	if (env) {
		push_table_handle(L, env);
		env_idx = lua_gettop(L);
		if (!lua_getmetatable(L, env_idx)) {
			lua_newtable(L);
			lua_pushvalue(L, LUA_GLOBALSINDEX);
			lua_setfield(L, -2, "__index");
			lua_setmetatable(L, env_idx);
		} else {
			lua_pop(L, 1);
		}
	}

	char cname[160];
	if (chunkname && chunkname[0]) {
		std::snprintf(cname, sizeof(cname), "=%s", chunkname);
	} else {
		std::snprintf(cname, sizeof(cname), "=script");
	}
	int lrc = luau_load(L, cname, prog->bytecode.data(), prog->bytecode.size(), env_idx);
	if (lrc != 0) {
		const char *msg = lua_tostring(L, -1);
		std::snprintf(vm->last_error, sizeof(vm->last_error), "%s", msg ? msg : "load error");
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_SYNTAX;
		return HW_LUAU_ERR_SYNTAX;
	}

	*out_fn = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return (out_fn->type == HW_LUAU_FUNC) ? HW_LUAU_OK : HW_LUAU_ERR_OOM;
}

hw_luau_err hw_luau_vm_exec_program_env(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                        hw_luau_table *env, hw_luau_val *out) {
	if (!vm || !vm->L || !prog) return HW_LUAU_ERR_INVALID;
	if (out) *out = hw_luau_nil();
	hw_luau_val fn = hw_luau_nil();
	hw_luau_err lrc = hw_luau_vm_load_program(vm, prog, chunkname, env, &fn);
	if (lrc != HW_LUAU_OK) return lrc;
	return hw_luau_vm_call(vm, fn, nullptr, 0, out);
}

hw_luau_err hw_luau_vm_exec_program(hw_luau_vm *vm, const hw_luau_program *prog) {
	if (!vm || !vm->L || !prog) return HW_LUAU_ERR_INVALID;
	hw_luau_vm_reset_budget(vm);
	lua_State *L = vm->L;
	int top = lua_gettop(L);

	int lrc = luau_load(L, "=script", prog->bytecode.data(), prog->bytecode.size(), 0);
	if (lrc != 0) {
		const char *msg = lua_tostring(L, -1);
		std::snprintf(vm->last_error, sizeof(vm->last_error), "%s", msg ? msg : "load error");
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_SYNTAX;
		return HW_LUAU_ERR_SYNTAX;
	}

	lua_State *prev_L = vm->active_L;
	vm->active_L = L;
	int st = lua_pcall(L, 0, 0, 0);
	vm->active_L = prev_L;
	if (st != LUA_OK) {
		hw_luau_err err = classify_pcall_error(vm, st);
		lua_settop(L, top);
		return err;
	}
	lua_settop(L, top);
	return HW_LUAU_OK;
}

hw_luau_err hw_luau_vm_exec(hw_luau_vm *vm, const char *src, size_t len) {
	if (!vm || !src) return HW_LUAU_ERR_INVALID;
	hw_luau_vm_reset_budget(vm);
	char errbuf[512];
	errbuf[0] = '\0';
	hw_luau_program *prog = hw_luau_compile(src, len, errbuf, sizeof(errbuf));
	if (!prog) {
		vm->status = HW_LUAU_ERR_SYNTAX;
		std::snprintf(vm->last_error, sizeof(vm->last_error), "%s", errbuf);
		return HW_LUAU_ERR_SYNTAX;
	}
	hw_luau_err rc = hw_luau_vm_exec_program(vm, prog);
	hw_luau_program_free(prog);
	return rc;
}

hw_luau_err hw_luau_vm_call(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (!vm || !vm->L) return HW_LUAU_ERR_INVALID;
	if (out) *out = hw_luau_nil();
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf) {
		hw_luau_val tmp = hw_luau_nil();
		int rc = fn.as.cf(vm, args, nargs, out ? out : &tmp);
		return rc == 0 ? HW_LUAU_OK : (vm->status != HW_LUAU_OK ? vm->status : HW_LUAU_ERR_RUNTIME);
	}
	if (fn.type != HW_LUAU_FUNC || !fn.as.f) return HW_LUAU_ERR_INVALID;

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_getref(L, fn.as.f->ref);
	for (int i = 0; i < nargs; i++) {
		push_val(L, args[i]);
	}
	lua_State *prev_L = vm->active_L;
	vm->active_L = L;
	int st = lua_pcall(L, nargs, 1, 0);
	vm->active_L = prev_L;
	if (st != LUA_OK) {
		hw_luau_err err = classify_pcall_error(vm, st);
		lua_settop(L, top);
		return err;
	}
	if (out) *out = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return HW_LUAU_OK;
}

int hw_luau_vm_is_yieldable(const hw_luau_vm *vm) {
	if (!vm || !vm->L || !vm->active_L) return 0;
	if (vm->active_L == vm->L) return 0;
	return lua_isyieldable(vm->active_L) ? 1 : 0;
}

int hw_luau_vm_yield_wait(hw_luau_vm *vm, double duration_sec) {
	if (!hw_luau_vm_is_yieldable(vm) || vm->yield_pending) return 0;
	double dur = (std::isfinite(duration_sec) && duration_sec > 0.0) ? duration_sec : 0.0;
	vm->yield_pending = true;
	vm->pending_kind = HW_YIELD_WAIT;
	vm->pending_wait_start = vm->sim_time;
	vm->pending_wake_time = vm->sim_time + dur;
	vm->pending_sig_ptr = nullptr;
	vm->pending_sig_ref = LUA_NOREF;
	vm->next_thread_id = 0;
	vm->resume_depth = 0;
	return 1;
}

int hw_luau_vm_yield_signal(hw_luau_vm *vm, hw_luau_val sig) {
	if (!hw_luau_vm_is_yieldable(vm) || vm->yield_pending) return 0;
	if (sig.type != HW_LUAU_TABLE || !sig.as.t) return 0;

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, sig.as.t);
	const void *ptr = lua_topointer(L, -1);
	int sig_ref = lua_ref(L, -1);
	lua_settop(L, top);
	if (!ptr || sig_ref == LUA_NOREF) return 0;

	vm->yield_pending = true;
	vm->pending_kind = HW_YIELD_SIGNAL;
	vm->pending_wait_start = vm->sim_time;
	vm->pending_wake_time = 0.0;
	vm->pending_sig_ptr = ptr;
	vm->pending_sig_ref = sig_ref;
	return 1;
}

hw_luau_err hw_luau_vm_spawn_thread(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_val *out) {
	if (!vm || !vm->L) return HW_LUAU_ERR_INVALID;
	if (out) *out = hw_luau_nil();
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf) {
		hw_luau_val tmp = hw_luau_nil();
		int rc = fn.as.cf(vm, args, nargs, out ? out : &tmp);
		return rc == 0 ? HW_LUAU_OK : (vm->status != HW_LUAU_OK ? vm->status : HW_LUAU_ERR_RUNTIME);
	}
	if (fn.type != HW_LUAU_FUNC || !fn.as.f) return HW_LUAU_ERR_INVALID;

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_State *co = lua_newthread(L);
	if (!co) {
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_OOM;
		return HW_LUAU_ERR_OOM;
	}
	int thread_ref = lua_ref(L, -1);
	lua_settop(L, top);

	if (!lua_checkstack(co, nargs + 2)) {
		lua_unref(L, thread_ref);
		vm->status = HW_LUAU_ERR_DEPTH;
		return HW_LUAU_ERR_DEPTH;
	}
	lua_getref(co, fn.as.f->ref);
	for (int i = 0; i < nargs; i++) {
		push_val(co, args[i]);
	}
	return resume_thread_locked(vm, co, thread_ref, nargs, out);
}

uint64_t hw_luau_vm_spawn_thread_id(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_err *out_err) {
	if (out_err) *out_err = HW_LUAU_ERR_INVALID;
	if (!vm || !vm->L) return 0;
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf) {
		hw_luau_val tmp = hw_luau_nil();
		int rc = fn.as.cf(vm, args, nargs, &tmp);
		hw_luau_err err = rc == 0 ? HW_LUAU_OK : (vm->status != HW_LUAU_OK ? vm->status : HW_LUAU_ERR_RUNTIME);
		if (out_err) *out_err = err;
		return 0;
	}
	if (fn.type != HW_LUAU_FUNC || !fn.as.f) return 0;

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_State *co = lua_newthread(L);
	if (!co) {
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_OOM;
		if (out_err) *out_err = HW_LUAU_ERR_OOM;
		return 0;
	}
	int thread_ref = lua_ref(L, -1);
	lua_settop(L, top);

	if (!lua_checkstack(co, nargs + 2)) {
		lua_unref(L, thread_ref);
		vm->status = HW_LUAU_ERR_DEPTH;
		if (out_err) *out_err = HW_LUAU_ERR_DEPTH;
		return 0;
	}
	lua_getref(co, fn.as.f->ref);
	for (int i = 0; i < nargs; i++) {
		push_val(co, args[i]);
	}
	uint64_t tid = ++vm->next_thread_id;
	hw_luau_err err = resume_thread_locked(vm, co, thread_ref, nargs, nullptr, tid);
	if (out_err) *out_err = err;
	return (err == HW_LUAU_YIELD) ? tid : 0;
}

uint64_t hw_luau_vm_delay_thread(hw_luau_vm *vm, double delay_sec, hw_luau_val fn, const hw_luau_val *args, int nargs) {
	if (!vm || !vm->L || fn.type != HW_LUAU_FUNC || !fn.as.f) return 0;
	size_t total_yielded = vm->wait_threads.size() + vm->signal_threads.size();
	if (total_yielded >= HW_LUAU_MAX_YIELDED_THREADS) {
		vm->status = HW_LUAU_ERR_RUNTIME;
		std::snprintf(vm->last_error, sizeof(vm->last_error), "yielded thread limit exceeded (%zu)",
		              HW_LUAU_MAX_YIELDED_THREADS);
		return 0;
	}

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_State *co = lua_newthread(L);
	if (!co) {
		lua_settop(L, top);
		vm->status = HW_LUAU_ERR_OOM;
		return 0;
	}
	int thread_ref = lua_ref(L, -1);
	lua_settop(L, top);

	if (!lua_checkstack(co, nargs + 2)) {
		lua_unref(L, thread_ref);
		vm->status = HW_LUAU_ERR_DEPTH;
		return 0;
	}
	lua_getref(co, fn.as.f->ref);
	for (int i = 0; i < nargs; i++) {
		push_val(co, args[i]);
	}
	double dur = (std::isfinite(delay_sec) && delay_sec > 0.0) ? delay_sec : 0.0;
	hw_yielded_thread entry;
	entry.id = ++vm->next_thread_id;
	entry.co = co;
	entry.thread_ref = thread_ref;
	entry.kind = HW_YIELD_WAIT;
	entry.started = false;
	entry.initial_nargs = nargs;
	entry.wait_start = vm->sim_time;
	entry.wake_time = vm->sim_time + dur;
	entry.sig_ptr = nullptr;
	entry.sig_ref = LUA_NOREF;
	vm->wait_threads.push_back(entry);
	return entry.id;
}

int hw_luau_vm_cancel_thread(hw_luau_vm *vm, uint64_t thread_id) {
	if (!vm || !vm->L || thread_id == 0) return 0;
	for (size_t i = 0; i < vm->wait_threads.size(); i++) {
		if (vm->wait_threads[i].id == thread_id) {
			if (vm->wait_threads[i].thread_ref != LUA_NOREF) lua_unref(vm->L, vm->wait_threads[i].thread_ref);
			vm->wait_threads.erase(vm->wait_threads.begin() + static_cast<ptrdiff_t>(i));
			return 1;
		}
	}
	for (size_t i = 0; i < vm->signal_threads.size(); i++) {
		if (vm->signal_threads[i].id == thread_id) {
			if (vm->signal_threads[i].sig_ref != LUA_NOREF) lua_unref(vm->L, vm->signal_threads[i].sig_ref);
			if (vm->signal_threads[i].thread_ref != LUA_NOREF) lua_unref(vm->L, vm->signal_threads[i].thread_ref);
			vm->signal_threads.erase(vm->signal_threads.begin() + static_cast<ptrdiff_t>(i));
			return 1;
		}
	}
	if (vm->resume_depth > 0) {
		vm->cancelled_in_flight.insert(thread_id);
		return 1;
	}
	return 0;
}

hw_luau_err hw_luau_vm_resume_due_threads(hw_luau_vm *vm, double sim_time, double dt) {
	if (!vm || !vm->L) return HW_LUAU_ERR_INVALID;
	vm->sim_time = sim_time;
	if (dt > 0.0) vm->dt = dt;
	if (vm->wait_threads.empty()) return HW_LUAU_OK;

	std::vector<hw_yielded_thread> due;
	std::vector<hw_yielded_thread> keep;
	keep.reserve(vm->wait_threads.size());
	for (const hw_yielded_thread &e : vm->wait_threads) {
		if (e.wake_time <= sim_time + 1e-12) {
			due.push_back(e);
		} else {
			keep.push_back(e);
		}
	}
	vm->wait_threads.swap(keep);

	vm->resume_depth++;
	hw_luau_err first_err = HW_LUAU_OK;
	for (const hw_yielded_thread &e : due) {
		if (!vm->cancelled_in_flight.empty() && vm->cancelled_in_flight.erase(e.id) > 0) {
			if (e.thread_ref != LUA_NOREF) lua_unref(vm->L, e.thread_ref);
			continue;
		}
		hw_luau_err rc = HW_LUAU_OK;
		if (!e.started) {
			rc = resume_thread_locked(vm, e.co, e.thread_ref, e.initial_nargs, nullptr, e.id);
		} else {
			double elapsed = sim_time - e.wait_start;
			if (elapsed < 0.0) elapsed = 0.0;
			if (!lua_checkstack(e.co, 2)) {
				lua_unref(vm->L, e.thread_ref);
				if (first_err == HW_LUAU_OK) first_err = HW_LUAU_ERR_DEPTH;
				continue;
			}
			lua_pushnumber(e.co, elapsed);
			lua_pushnumber(e.co, sim_time);
			rc = resume_thread_locked(vm, e.co, e.thread_ref, 2, nullptr, e.id);
		}
		if (rc < 0 && first_err == HW_LUAU_OK) first_err = rc;
	}
	vm->resume_depth--;
	if (vm->resume_depth == 0) vm->cancelled_in_flight.clear();
	return first_err;
}

hw_luau_err hw_luau_vm_resume_signal_waiters(hw_luau_vm *vm, hw_luau_val sig, const hw_luau_val *args, int nargs) {
	if (!vm || !vm->L || sig.type != HW_LUAU_TABLE || !sig.as.t) return HW_LUAU_OK;
	if (vm->signal_threads.empty()) return HW_LUAU_OK;

	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, sig.as.t);
	const void *target = lua_topointer(L, -1);
	lua_settop(L, top);
	if (!target) return HW_LUAU_OK;

	std::vector<hw_yielded_thread> woken;
	std::vector<hw_yielded_thread> keep;
	keep.reserve(vm->signal_threads.size());
	for (const hw_yielded_thread &e : vm->signal_threads) {
		if (e.sig_ptr == target) {
			woken.push_back(e);
		} else {
			keep.push_back(e);
		}
	}
	vm->signal_threads.swap(keep);

	vm->resume_depth++;
	hw_luau_err first_err = HW_LUAU_OK;
	for (const hw_yielded_thread &e : woken) {
		if (!vm->cancelled_in_flight.empty() && vm->cancelled_in_flight.erase(e.id) > 0) {
			if (e.sig_ref != LUA_NOREF) lua_unref(L, e.sig_ref);
			if (e.thread_ref != LUA_NOREF) lua_unref(L, e.thread_ref);
			continue;
		}
		if (e.sig_ref != LUA_NOREF) lua_unref(L, e.sig_ref);
		if (!lua_checkstack(e.co, nargs + 1)) {
			lua_unref(L, e.thread_ref);
			if (first_err == HW_LUAU_OK) first_err = HW_LUAU_ERR_DEPTH;
			continue;
		}
		for (int i = 0; i < nargs; i++) {
			push_val(e.co, args[i]);
		}
		hw_luau_err rc = resume_thread_locked(vm, e.co, e.thread_ref, nargs, nullptr, e.id);
		if (rc < 0 && first_err == HW_LUAU_OK) first_err = rc;
	}
	vm->resume_depth--;
	if (vm->resume_depth == 0) vm->cancelled_in_flight.clear();
	return first_err;
}

size_t hw_luau_vm_yielded_thread_count(const hw_luau_vm *vm) {
	if (!vm) return 0;
	return vm->wait_threads.size() + vm->signal_threads.size();
}

hw_luau_err hw_luau_vm_status(const hw_luau_vm *vm) {
	return vm ? vm->status : HW_LUAU_ERR_INVALID;
}

const char *hw_luau_vm_last_error(const hw_luau_vm *vm) {
	return vm ? vm->last_error : "";
}

void hw_luau_vm_clear_error(hw_luau_vm *vm) {
	if (!vm) return;
	vm->status = HW_LUAU_OK;
	vm->last_error[0] = '\0';
}

void hw_luau_vm_set_error(hw_luau_vm *vm, hw_luau_err code, const char *fmt, ...) {
	if (!vm) return;
	vm->status = code;
	if (fmt) {
		va_list ap;
		va_start(ap, fmt);
		std::vsnprintf(vm->last_error, sizeof(vm->last_error), fmt, ap);
		va_end(ap);
	} else {
		vm->last_error[0] = '\0';
	}
}

const char *hw_luau_vm_output(const hw_luau_vm *vm) {
	return vm ? vm->output.c_str() : "";
}

void hw_luau_vm_clear_output(hw_luau_vm *vm) {
	if (vm) vm->output.clear();
}

void hw_luau_vm_emit_print(hw_luau_vm *vm, int is_warn, const char *msg) {
	if (!vm || !msg) return;
	if (vm->print_cb) vm->print_cb(vm->print_ctx, is_warn, msg);
	if (is_warn) vm->output.append("[warn] ");
	vm->output.append(msg);
	vm->output.push_back('\n');
}

void *hw_luau_alloc(hw_luau_vm *vm, size_t size) {
	if (!vm || size == 0) return nullptr;
	if (vm->ready && vm->mem_used + size > vm->mem_limit) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		return nullptr;
	}
	void *p = std::calloc(1, size);
	if (!p) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		return nullptr;
	}
	vm->total_alloc += size;
	if (vm->ready) vm->mem_used = (vm->total_alloc > vm->base_alloc) ? (vm->total_alloc - vm->base_alloc) : 0;
	return p;
}

void *hw_luau_realloc(hw_luau_vm *vm, void *ptr, size_t old_size, size_t new_size) {
	if (!vm) return nullptr;
	if (new_size == 0) {
		hw_luau_free(vm, ptr, old_size);
		return nullptr;
	}
	size_t eff_old = ptr ? old_size : 0;
	if (vm->ready && new_size > eff_old && vm->mem_used + (new_size - eff_old) > vm->mem_limit) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		return nullptr;
	}
	void *np = std::realloc(ptr, new_size);
	if (!np) {
		vm->oom_triggered = true;
		vm->status = HW_LUAU_ERR_OOM;
		return nullptr;
	}
	if (new_size >= eff_old)
		vm->total_alloc += (new_size - eff_old);
	else if (vm->total_alloc >= (eff_old - new_size))
		vm->total_alloc -= (eff_old - new_size);
	else
		vm->total_alloc = 0;
	if (vm->ready) vm->mem_used = (vm->total_alloc > vm->base_alloc) ? (vm->total_alloc - vm->base_alloc) : 0;
	return np;
}

void hw_luau_free(hw_luau_vm *vm, void *ptr, size_t size) {
	if (!ptr) return;
	if (vm) {
		if (vm->total_alloc >= size)
			vm->total_alloc -= size;
		else
			vm->total_alloc = 0;
		if (vm->ready) vm->mem_used = (vm->total_alloc > vm->base_alloc) ? (vm->total_alloc - vm->base_alloc) : 0;
	}
	std::free(ptr);
}

void hw_luau_vm_set_host_ctx(hw_luau_vm *vm, void *ctx, void (*free_fn)(hw_luau_vm *vm, void *ctx)) {
	if (!vm) return;
	vm->host_ctx = ctx;
	vm->host_free = free_fn;
}

void *hw_luau_vm_host_ctx(const hw_luau_vm *vm) {
	return vm ? vm->host_ctx : nullptr;
}

hw_luau_str *hw_luau_str_new(hw_luau_vm *vm, const char *data, size_t len) {
	if (!vm) return nullptr;
	return make_str_handle(vm, data, len);
}

hw_luau_str *hw_luau_str_from_cstr(hw_luau_vm *vm, const char *s) {
	if (!vm) return nullptr;
	if (!s) s = "";
	return make_str_handle(vm, s, std::strlen(s));
}

const char *hw_luau_str_data(const hw_luau_str *s) {
	return (s && s->data) ? s->data : "";
}

size_t hw_luau_str_len(const hw_luau_str *s) {
	return s ? s->len : 0;
}

hw_luau_table *hw_luau_table_new(hw_luau_vm *vm) {
	if (!vm || !vm->L) return nullptr;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_newtable(L);
	hw_luau_table *t = wrap_table_at(vm, L, -1);
	lua_settop(L, top);
	return t;
}

int hw_luau_table_set(hw_luau_vm *vm, hw_luau_table *t, hw_luau_val key, hw_luau_val val) {
	if (!vm || !vm->L || !t) return -1;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	push_val(L, key);
	push_val(L, val);
	lua_rawset(L, -3);
	lua_settop(L, top);
	return 0;
}

int hw_luau_table_set_str(hw_luau_vm *vm, hw_luau_table *t, const char *key, hw_luau_val val) {
	if (!vm || !vm->L || !t || !key) return -1;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	lua_pushstring(L, key);
	push_val(L, val);
	lua_rawset(L, -3);
	lua_settop(L, top);
	return 0;
}

int hw_luau_table_set_idx(hw_luau_vm *vm, hw_luau_table *t, int64_t idx, hw_luau_val val) {
	if (!vm || !vm->L || !t) return -1;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	push_val(L, val);
	lua_rawseti(L, -2, static_cast<int>(idx));
	lua_settop(L, top);
	return 0;
}

hw_luau_val hw_luau_table_get(const hw_luau_table *t, hw_luau_val key) {
	if (!t || !t->vm || !t->vm->L) return hw_luau_nil();
	hw_luau_vm *vm = t->vm;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	push_val(L, key);
	lua_rawget(L, -2);
	hw_luau_val res = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return res;
}

hw_luau_val hw_luau_table_get_str(const hw_luau_table *t, const char *key) {
	if (!t || !t->vm || !t->vm->L || !key) return hw_luau_nil();
	hw_luau_vm *vm = t->vm;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	lua_pushstring(L, key);
	lua_rawget(L, -2);
	hw_luau_val res = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return res;
}

hw_luau_val hw_luau_table_get_idx(const hw_luau_table *t, int64_t idx) {
	if (!t || !t->vm || !t->vm->L) return hw_luau_nil();
	hw_luau_vm *vm = t->vm;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	lua_rawgeti(L, -1, static_cast<int>(idx));
	hw_luau_val res = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return res;
}

size_t hw_luau_table_len(const hw_luau_table *t) {
	if (!t || !t->vm || !t->vm->L) return 0;
	lua_State *L = t->vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	int n = lua_objlen(L, -1);
	lua_settop(L, top);
	return n > 0 ? static_cast<size_t>(n) : 0;
}

void hw_luau_table_set_metatable(hw_luau_table *t, hw_luau_table *mt) {
	if (!t || !t->vm || !t->vm->L) return;
	lua_State *L = t->vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	if (mt)
		push_table_handle(L, mt);
	else
		lua_pushnil(L);
	lua_setmetatable(L, -2);
	lua_settop(L, top);
}

hw_luau_table *hw_luau_table_get_metatable(const hw_luau_table *t) {
	if (!t || !t->vm || !t->vm->L) return nullptr;
	hw_luau_vm *vm = t->vm;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	if (!lua_getmetatable(L, -1)) {
		lua_settop(L, top);
		return nullptr;
	}
	hw_luau_table *mt = wrap_table_at(vm, L, -1);
	lua_settop(L, top);
	return mt;
}

hw_luau_table *hw_luau_vm_globals(hw_luau_vm *vm) {
	return vm ? &vm->globals_handle : nullptr;
}

int hw_luau_vm_set_global(hw_luau_vm *vm, const char *name, hw_luau_val val) {
	if (!vm || !vm->L || !name) return -1;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_val(L, val);
	lua_setglobal(L, name);
	lua_settop(L, top);
	return 0;
}

hw_luau_val hw_luau_vm_get_global(const hw_luau_vm *cvm, const char *name) {
	hw_luau_vm *vm = const_cast<hw_luau_vm *>(cvm);
	if (!vm || !vm->L || !name) return hw_luau_nil();
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	lua_getglobal(L, name);
	hw_luau_val res = lua_to_val(vm, L, -1);
	lua_settop(L, top);
	return res;
}

double hw_luau_sqrt(double x) {
	return std::sqrt(x);
}
double hw_luau_sin(double x) {
	return std::sin(x);
}
double hw_luau_cos(double x) {
	return std::cos(x);
}
double hw_luau_tan(double x) {
	return std::tan(x);
}
double hw_luau_atan2(double y, double x) {
	return std::atan2(y, x);
}
double hw_luau_floor(double x) {
	return std::floor(x);
}
double hw_luau_ceil(double x) {
	return std::ceil(x);
}
double hw_luau_fmod(double x, double y) {
	return std::fmod(x, y);
}
double hw_luau_pow(double base, double exp) {
	return std::pow(base, exp);
}

int hw_luau_val_truthy(hw_luau_val v) {
	if (v.type == HW_LUAU_NIL) return 0;
	if (v.type == HW_LUAU_BOOL) return v.as.b != 0;
	return 1;
}

int hw_luau_val_equal(hw_luau_vm *vm, hw_luau_val a, hw_luau_val b) {
	if (a.type != b.type) return 0;
	switch (a.type) {
	case HW_LUAU_NIL:
		return 1;
	case HW_LUAU_BOOL:
		return (a.as.b != 0) == (b.as.b != 0);
	case HW_LUAU_NUM:
		return a.as.n == b.as.n;
	case HW_LUAU_STR:
		if (!a.as.s || !b.as.s) return a.as.s == b.as.s;
		return a.as.s->len == b.as.s->len && std::memcmp(a.as.s->data, b.as.s->data, a.as.s->len) == 0;
	case HW_LUAU_TABLE:
		if (a.as.t == b.as.t) return 1;
		if (vm && vm->L && a.as.t && b.as.t) {
			lua_State *L = vm->L;
			int top = lua_gettop(L);
			push_table_handle(L, a.as.t);
			push_table_handle(L, b.as.t);
			int eq = lua_equal(L, -2, -1);
			lua_settop(L, top);
			return eq;
		}
		return 0;
	case HW_LUAU_FUNC:
		return a.as.f == b.as.f;
	case HW_LUAU_CFUNC:
		return a.as.cf == b.as.cf;
	}
	return 0;
}

hw_luau_str *hw_luau_val_tostring(hw_luau_vm *vm, hw_luau_val v) {
	if (!vm || !vm->L) return nullptr;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_val(L, v);
	size_t len = 0;
	const char *s = luaL_tolstring(L, -1, &len);
	hw_luau_str *res = make_str_handle(vm, s ? s : "", len);
	lua_settop(L, top);
	return res;
}

int hw_luau_table_next(hw_luau_vm *vm, const hw_luau_table *t, size_t *cursor, hw_luau_val *out_k, hw_luau_val *out_v) {
	if (!vm || !vm->L || !t || !cursor) return 0;
	lua_State *L = vm->L;
	int top = lua_gettop(L);
	push_table_handle(L, t);
	int tbl_idx = lua_gettop(L);

	lua_pushnil(L);
	size_t idx = 0;
	while (lua_next(L, tbl_idx) != 0) {
		if (idx == *cursor) {
			if (out_k) *out_k = lua_to_val(vm, L, -2);
			if (out_v) *out_v = lua_to_val(vm, L, -1);
			(*cursor)++;
			lua_settop(L, top);
			return 1;
		}
		lua_pop(L, 1);
		idx++;
	}
	lua_settop(L, top);
	return 0;
}

} // extern "C"
