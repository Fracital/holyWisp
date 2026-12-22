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

struct hw_luau_vm {
	lua_State *L;

	uint64_t step_budget;
	uint64_t steps_used;
	size_t mem_limit;
	size_t total_alloc;
	size_t base_alloc;
	size_t mem_used;
	bool ready;
	bool budget_exceeded;
	bool oom_triggered;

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
	std::vector<hw_luau_table *> owned_tables;
	std::vector<hw_luau_func *> owned_funcs;
	std::vector<hw_luau_str *> owned_strs;
};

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
	return s;
}

static hw_luau_table *wrap_table_at(hw_luau_vm *vm, int idx) {
	lua_State *L = vm->L;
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

static hw_luau_func *wrap_func_at(hw_luau_vm *vm, int idx) {
	lua_State *L = vm->L;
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

static hw_luau_val lua_to_val(hw_luau_vm *vm, int idx) {
	lua_State *L = vm->L;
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
		hw_luau_table *ht = wrap_table_at(vm, idx);
		return ht ? hw_luau_table_val(ht) : hw_luau_nil();
	}
	case LUA_TFUNCTION: {
		hw_luau_func *hf = wrap_func_at(vm, idx);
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
		args[i] = lua_to_val(vm, i + 1);
	}

	hw_luau_val out = hw_luau_nil();
	int rc = fn(vm, args, nargs, &out);
	if (vm->budget_exceeded) {
		luaL_error(L, "CPU step budget exceeded");
	}
	if (vm->oom_triggered) {
		luaL_error(L, "memory limit exceeded");
	}
	if (rc != 0) {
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

static int bridge_pcall(lua_State *L) {
	hw_luau_vm *vm = vm_from_L(L);
	luaL_checkany(L, 1);
	int nargs = lua_gettop(L) - 1;
	int st = lua_pcall(L, nargs, LUA_MULTRET, 0);
	if (vm && (vm->budget_exceeded || vm->oom_triggered || st == LUA_ERRMEM)) {
		if (st == LUA_ERRMEM) vm->oom_triggered = true;
		lua_error(L);
	}
	if (st == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_insert(L, 1);
		return lua_gettop(L);
	}
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
}

static int bridge_xpcall(lua_State *L) {
	hw_luau_vm *vm = vm_from_L(L);
	luaL_checkany(L, 1);
	luaL_checktype(L, 2, LUA_TFUNCTION);
	// Swap err handler to slot 1 so lua_pcall errfunc=1 works.
	lua_pushvalue(L, 1);
	lua_pushvalue(L, 2);
	lua_replace(L, 1);
	lua_replace(L, 2);
	int nargs = lua_gettop(L) - 2;
	int st = lua_pcall(L, nargs, LUA_MULTRET, 1);
	if (vm && (vm->budget_exceeded || vm->oom_triggered || st == LUA_ERRMEM)) {
		if (st == LUA_ERRMEM) vm->oom_triggered = true;
		lua_error(L);
	}
	if (st == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_replace(L, 1);
		return lua_gettop(L);
	}
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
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
	double span = static_cast<double>(hi - lo + 1);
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

static hw_luau_err classify_pcall_error(hw_luau_vm *vm, int st) {
	lua_State *L = vm->L;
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
	vm->step_budget = (cfg && cfg->step_budget > 0) ? cfg->step_budget : HW_LUAU_DEFAULT_STEP_BUDGET;
	vm->steps_used = 0;
	vm->mem_limit = (cfg && cfg->mem_limit > 0) ? cfg->mem_limit : HW_LUAU_DEFAULT_MEM_LIMIT;
	vm->total_alloc = 0;
	vm->base_alloc = 0;
	vm->mem_used = 0;
	vm->ready = false;
	vm->budget_exceeded = false;
	vm->oom_triggered = false;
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
	lua_pushcfunction(L, bridge_pcall, "pcall");
	lua_setglobal(L, "pcall");
	lua_pushcfunction(L, bridge_pcall, "ypcall");
	lua_setglobal(L, "ypcall");
	lua_pushcfunction(L, bridge_xpcall, "xpcall");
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

hw_luau_err hw_luau_step(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget) {
	if (!vm || !script) return HW_LUAU_ERR_INVALID;
	if (script->failed) return script->status;
	if (step_budget > 0) hw_luau_vm_set_step_budget(vm, step_budget);
	hw_luau_vm_reset_budget(vm);
	if (!script->started) {
		script->started = 1;
		hw_luau_err rc = hw_luau_vm_exec_program(vm, script->prog);
		script->status = rc;
		if (rc != HW_LUAU_OK) {
			script->failed = 1;
			std::snprintf(script->err, sizeof(script->err), "%s", hw_luau_vm_last_error(vm));
		}
		return rc;
	}
	return HW_LUAU_OK;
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

	int st = lua_pcall(L, 0, 0, 0);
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
	int st = lua_pcall(L, nargs, 1, 0);
	if (st != LUA_OK) {
		hw_luau_err err = classify_pcall_error(vm, st);
		lua_settop(L, top);
		return err;
	}
	if (out) *out = lua_to_val(vm, -1);
	lua_settop(L, top);
	return HW_LUAU_OK;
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
	hw_luau_table *t = wrap_table_at(vm, -1);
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
	hw_luau_val res = lua_to_val(vm, -1);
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
	hw_luau_val res = lua_to_val(vm, -1);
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
	hw_luau_val res = lua_to_val(vm, -1);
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
	hw_luau_table *mt = wrap_table_at(vm, -1);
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
	hw_luau_val res = lua_to_val(vm, -1);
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
			if (out_k) *out_k = lua_to_val(vm, -2);
			if (out_v) *out_v = lua_to_val(vm, -1);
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
