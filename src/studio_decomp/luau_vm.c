#include "luau_vm.h"

#include "luau_bc.h"
#include "luau_print.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define HW_VM_EXPORT EMSCRIPTEN_KEEPALIVE

// clang-format off
/* Option (a) single-model contract: delegate host ops to globalThis.__studioApi when present.
 * Returns 0 / NULL safely in headless Node/worker contexts without __studioApi. */
EM_JS(uint32_t, host_get_service, (const char *name), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.getService !== 'function') return 0;
	const res = api.getService(UTF8ToString(name));
	return (typeof res === 'number' ? res : (res && typeof res.id === 'number' ? res.id : 0)) >>> 0;
});

EM_JS(uint32_t, host_create_instance, (const char *class_name, uint32_t parent_id), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.createInstance !== 'function') return 0;
	const res = api.createInstance(UTF8ToString(class_name), parent_id >>> 0);
	return (typeof res === 'number' ? res : (res && typeof res.id === 'number' ? res.id : 0)) >>> 0;
});

EM_JS(int, host_set_property, (uint32_t id, const char *key, const char *value_json), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.setProperty !== 'function') return 0;
	let val = null;
	try { val = JSON.parse(UTF8ToString(value_json)); } catch (_) { val = UTF8ToString(value_json); }
	return api.setProperty(id >>> 0, UTF8ToString(key), val) ? 1 : 0;
});

EM_JS(char *, host_get_property, (uint32_t id, const char *key), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.getProperty !== 'function') return 0;
	const val = api.getProperty(id >>> 0, UTF8ToString(key));
	if (val === undefined) return 0;
	const str = typeof val === 'string' ? val : JSON.stringify(val);
	const len = lengthBytesUTF8(str) + 1;
	const ptr = _malloc(len);
	if (ptr) stringToUTF8(str, ptr, len);
	return ptr;
});

EM_JS(char *, host_method_call, (uint32_t id, const char *method, const char *args_json), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.methodCall !== 'function') return 0;
	let args = [];
	try { args = JSON.parse(UTF8ToString(args_json)); } catch (_) { args = []; }
	const res = api.methodCall(id >>> 0, UTF8ToString(method), args);
	if (res === undefined) return 0;
	const str = typeof res === 'string' ? res : JSON.stringify(res);
	const len = lengthBytesUTF8(str) + 1;
	const ptr = _malloc(len);
	if (ptr) stringToUTF8(str, ptr, len);
	return ptr;
});

EM_JS(uint32_t, host_connect, (uint32_t id, const char *event_name, uint32_t cb_id), {
	const api = typeof globalThis !== 'undefined' ? globalThis.__studioApi : null;
	if (!api || typeof api.connect !== 'function') return 0;
	const res = api.connect(id >>> 0, UTF8ToString(event_name), cb_id >>> 0);
	return (typeof res === 'number' ? res : 0) >>> 0;
});
// clang-format on
#else
#define HW_VM_EXPORT
static inline uint32_t host_get_service(const char *name) {
	(void)name;
	return 0;
}
static inline uint32_t host_create_instance(const char *class_name, uint32_t parent_id) {
	(void)class_name;
	(void)parent_id;
	return 0;
}
static inline int host_set_property(uint32_t id, const char *key, const char *value_json) {
	(void)id;
	(void)key;
	(void)value_json;
	return 0;
}
static inline __attribute__((unused)) char *host_get_property(uint32_t id, const char *key) {
	(void)id;
	(void)key;
	return NULL;
}
static inline char *host_method_call(uint32_t id, const char *method, const char *args_json) {
	(void)id;
	(void)method;
	(void)args_json;
	return NULL;
}
static inline __attribute__((unused)) uint32_t host_connect(uint32_t id, const char *event_name, uint32_t cb_id) {
	(void)id;
	(void)event_name;
	(void)cb_id;
	return 0;
}
#endif

enum {
	VOP_NOP = 0,
	VOP_BREAK = 1,
	VOP_LOADNIL = 2,
	VOP_LOADB = 3,
	VOP_LOADN = 4,
	VOP_LOADK = 5,
	VOP_MOVE = 6,
	VOP_GETGLOBAL = 7,
	VOP_SETGLOBAL = 8,
	VOP_GETUPVAL = 9,
	VOP_SETUPVAL = 10,
	VOP_CLOSEUPVALS = 11,
	VOP_GETIMPORT = 12,
	VOP_GETTABLE = 13,
	VOP_SETTABLE = 14,
	VOP_GETTABLEKS = 15,
	VOP_SETTABLEKS = 16,
	VOP_GETTABLEN = 17,
	VOP_SETTABLEN = 18,
	VOP_NEWCLOSURE = 19,
	VOP_NAMECALL = 20,
	VOP_CALL = 21,
	VOP_RETURN = 22,
	VOP_JUMP = 23,
	VOP_JUMPBACK = 24,
	VOP_JUMPIF = 25,
	VOP_JUMPIFNOT = 26,
	VOP_JUMPIFEQ = 27,
	VOP_JUMPIFLE = 28,
	VOP_JUMPIFLT = 29,
	VOP_JUMPIFNOTEQ = 30,
	VOP_JUMPIFNOTLE = 31,
	VOP_JUMPIFNOTLT = 32,
	VOP_ADD = 33,
	VOP_SUB = 34,
	VOP_MUL = 35,
	VOP_DIV = 36,
	VOP_MOD = 37,
	VOP_POW = 38,
	VOP_ADDK = 39,
	VOP_SUBK = 40,
	VOP_MULK = 41,
	VOP_DIVK = 42,
	VOP_MODK = 43,
	VOP_POWK = 44,
	VOP_AND = 45,
	VOP_OR = 46,
	VOP_ANDK = 47,
	VOP_ORK = 48,
	VOP_CONCAT = 49,
	VOP_NOT = 50,
	VOP_MINUS = 51,
	VOP_LENGTH = 52,
	VOP_NEWTABLE = 53,
	VOP_DUPTABLE = 54,
	VOP_SETLIST = 55,
	VOP_FORNPREP = 56,
	VOP_FORNLOOP = 57,
	VOP_FORGLOOP = 58,
	VOP_FORGPREP_INEXT = 59,
	VOP_FASTCALL3 = 60,
	VOP_FORGPREP_NEXT = 61,
	VOP_NATIVECALL = 62,
	VOP_GETVARARGS = 63,
	VOP_DUPCLOSURE = 64,
	VOP_PREPVARARGS = 65,
	VOP_LOADKX = 66,
	VOP_JUMPX = 67,
	VOP_FASTCALL = 68,
	VOP_COVERAGE = 69,
	VOP_CAPTURE = 70,
	VOP_SUBRK = 71,
	VOP_DIVRK = 72,
	VOP_FASTCALL1 = 73,
	VOP_FASTCALL2 = 74,
	VOP_FASTCALL2K = 75,
	VOP_FORGPREP = 76,
	VOP_JUMPXEQKNIL = 77,
	VOP_JUMPXEQKB = 78,
	VOP_JUMPXEQKN = 79,
	VOP_JUMPXEQKS = 80,
	VOP_IDIV = 81,
	VOP_IDIVK = 82
};

typedef enum {
	LV_NIL = 0,
	LV_BOOL,
	LV_NUM,
	LV_STR,
	LV_TABLE,
	LV_INSTANCE,
	LV_SIGNAL,
	LV_CFUNC,
	LV_CLOSURE,
	LV_SERVICE
} LVType;

typedef struct LVValue LVValue;
typedef struct LVTable LVTable;
typedef struct LVInstance LVInstance;
typedef int (*LVNativeFn)(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out);

struct LVValue {
	LVType type;
	union {
		int b;
		double num;
		char *str;
		LVTable *tbl;
		LVInstance *inst;
		struct {
			LVNativeFn fn;
			char name[64];
		} cfn;
		struct {
			uint32_t proto_id;
		} closure;
		char service[48];
	} u;
};

typedef struct {
	char *key;
	LVValue val;
} LVEntry;

struct LVTable {
	LVEntry *entries;
	size_t count;
	size_t cap;
};

struct LVInstance {
	uint32_t id;
	char class_name[64];
	char name[128];
	LVTable *props;
	uint32_t parent_id;
};

struct LuauVM {
	LuauBytecode bc;
	int loaded;
	LVTable *globals;
	LVInstance **instances;
	size_t inst_count;
	size_t inst_cap;
	char **services;
	size_t svc_count;
	size_t svc_cap;
	uint32_t next_inst_id;
	uint32_t dom_op_count;
	uint32_t step_limit;
	uint32_t steps_used;
	LuauStrBuf dom_ops;
	LuauStrBuf output;
	char error[256];
};

static void record_service(LuauVM *vm, const char *name) {
	if (!vm || !name || !name[0]) return;
	for (size_t i = 0; i < vm->svc_count; i++) {
		if (strcmp(vm->services[i], name) == 0) return;
	}
	if (vm->svc_count == vm->svc_cap) {
		size_t nc = vm->svc_cap ? vm->svc_cap * 2 : 16;
		char **ns = (char **)realloc(vm->services, nc * sizeof(char *));
		if (!ns) return;
		vm->services = ns;
		vm->svc_cap = nc;
	}
	size_t n = strlen(name);
	char *dup = (char *)malloc(n + 1);
	if (!dup) return;
	memcpy(dup, name, n + 1);
	vm->services[vm->svc_count++] = dup;
}

static char *vm_strdup(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

static LVValue lv_nil(void) {
	LVValue v;
	memset(&v, 0, sizeof(v));
	return v;
}
static LVValue lv_bool(int b) {
	LVValue v = lv_nil();
	v.type = LV_BOOL;
	v.u.b = b != 0;
	return v;
}
static LVValue lv_num(double n) {
	LVValue v = lv_nil();
	v.type = LV_NUM;
	v.u.num = n;
	return v;
}
static LVValue lv_str(const char *s) {
	LVValue v = lv_nil();
	v.type = LV_STR;
	v.u.str = vm_strdup(s);
	return v;
}
static LVValue lv_cfunc(const char *name, LVNativeFn fn) {
	LVValue v = lv_nil();
	v.type = LV_CFUNC;
	v.u.cfn.fn = fn;
	snprintf(v.u.cfn.name, sizeof(v.u.cfn.name), "%s", name);
	return v;
}
static LVValue lv_service(const char *name) {
	LVValue v = lv_nil();
	v.type = LV_SERVICE;
	snprintf(v.u.service, sizeof(v.u.service), "%s", name);
	return v;
}

static LVTable *tbl_new(void) {
	return (LVTable *)calloc(1, sizeof(LVTable));
}

static LVValue lv_dup(const LVValue *src) {
	if (!src) return lv_nil();
	LVValue d = *src;
	if (src->type == LV_STR) d.u.str = vm_strdup(src->u.str);
	return d;
}

static void lv_free(LVValue *v) {
	if (!v) return;
	if (v->type == LV_STR) {
		free(v->u.str);
		v->u.str = NULL;
	}
	v->type = LV_NIL;
}

static void tbl_set(LVTable *t, const char *key, const LVValue *val) {
	if (!t || !key) return;
	for (size_t i = 0; i < t->count; i++) {
		if (strcmp(t->entries[i].key, key) == 0) {
			lv_free(&t->entries[i].val);
			t->entries[i].val = lv_dup(val);
			return;
		}
	}
	if (t->count == t->cap) {
		size_t nc = t->cap ? t->cap * 2 : 16;
		LVEntry *ne = (LVEntry *)realloc(t->entries, nc * sizeof(LVEntry));
		if (!ne) return;
		t->entries = ne;
		t->cap = nc;
	}
	t->entries[t->count].key = vm_strdup(key);
	t->entries[t->count].val = lv_dup(val);
	t->count++;
}

static LVValue tbl_get(const LVTable *t, const char *key) {
	if (!t || !key) return lv_nil();
	for (size_t i = 0; i < t->count; i++) {
		if (strcmp(t->entries[i].key, key) == 0) return lv_dup(&t->entries[i].val);
	}
	return lv_nil();
}

static void record_dom_op_prefix(LuauVM *vm) {
	if (vm->dom_ops.len > 0) luau_sb_append(&vm->dom_ops, ",");
	vm->dom_op_count++;
}

static void record_output(LuauVM *vm, const char *line) {
	if (vm->output.len > 0) luau_sb_append(&vm->output, ",");
	luau_sb_append_json_str(&vm->output, line ? line : "");
}

static void lv_to_cstr(const LVValue *v, char *buf, size_t cap) {
	if (!v) {
		snprintf(buf, cap, "nil");
		return;
	}
	switch (v->type) {
	case LV_NIL:
		snprintf(buf, cap, "nil");
		break;
	case LV_BOOL:
		snprintf(buf, cap, "%s", v->u.b ? "true" : "false");
		break;
	case LV_NUM:
		snprintf(buf, cap, "%.14g", v->u.num);
		break;
	case LV_STR:
		snprintf(buf, cap, "%s", v->u.str ? v->u.str : "");
		break;
	case LV_INSTANCE:
		snprintf(buf, cap, "%s(%s#%u)", v->u.inst->class_name, v->u.inst->name, v->u.inst->id);
		break;
	case LV_SERVICE:
		snprintf(buf, cap, "Service(%s)", v->u.service);
		break;
	case LV_CFUNC:
		snprintf(buf, cap, "function:%s", v->u.cfn.name);
		break;
	case LV_CLOSURE:
		snprintf(buf, cap, "closure:proto_%u", v->u.closure.proto_id);
		break;
	case LV_TABLE:
		snprintf(buf, cap, "table");
		break;
	case LV_SIGNAL:
		snprintf(buf, cap, "RBXScriptSignal");
		break;
	}
}

static int lv_truthy(const LVValue *v) {
	if (!v || v->type == LV_NIL) return 0;
	if (v->type == LV_BOOL) return v->u.b != 0;
	return 1;
}

static LVInstance *vm_create_instance(LuauVM *vm, const char *class_name) {
	LVInstance *inst = (LVInstance *)calloc(1, sizeof(LVInstance));
	if (!inst) return NULL;
	inst->id = vm->next_inst_id++;
	snprintf(inst->class_name, sizeof(inst->class_name), "%s", class_name ? class_name : "Instance");
	snprintf(inst->name, sizeof(inst->name), "%s", inst->class_name);
	inst->props = tbl_new();
	if (vm->inst_count == vm->inst_cap) {
		size_t nc = vm->inst_cap ? vm->inst_cap * 2 : 32;
		LVInstance **ni = (LVInstance **)realloc(vm->instances, nc * sizeof(LVInstance *));
		if (ni) {
			vm->instances = ni;
			vm->inst_cap = nc;
		}
	}
	if (vm->inst_count < vm->inst_cap) vm->instances[vm->inst_count++] = inst;

	record_dom_op_prefix(vm);
	luau_sb_printf(&vm->dom_ops, "{\"op\":\"createInstance\",\"id\":%u,\"className\":", inst->id);
	luau_sb_append_json_str(&vm->dom_ops, inst->class_name);
	luau_sb_append(&vm->dom_ops, "}");
	(void)host_create_instance(inst->class_name, inst->parent_id);
	return inst;
}

/* ---- Host API builtins (subset driving Roblox Studio UI & services) ---- */

static int fn_print(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)self;
	char line[512];
	size_t pos = 0;
	line[0] = '\0';
	for (int i = 0; i < argc && pos + 2 < sizeof(line); i++) {
		if (i > 0) line[pos++] = ' ';
		char part[128];
		lv_to_cstr(&args[i], part, sizeof(part));
		pos += (size_t)snprintf(line + pos, sizeof(line) - pos, "%s", part);
	}
	record_output(vm, line);
	*out = lv_nil();
	return 0;
}

static int fn_instance_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)self;
	const char *cn = (argc >= 1 && args[0].type == LV_STR) ? args[0].u.str : "Instance";
	LVInstance *inst = vm_create_instance(vm, cn);
	if (argc >= 2 && args[1].type == LV_INSTANCE && inst) {
		inst->parent_id = args[1].u.inst->id;
		(void)host_set_property(inst->id, "Parent", "0");
		record_dom_op_prefix(vm);
		luau_sb_printf(&vm->dom_ops, "{\"op\":\"setParent\",\"id\":%u,\"parentId\":%u}", inst->id, inst->parent_id);
	}
	LVValue v = lv_nil();
	if (inst) {
		v.type = LV_INSTANCE;
		v.u.inst = inst;
	}
	*out = v;
	return 0;
}

static int fn_typeof(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)vm;
	(void)self;
	if (argc < 1) {
		*out = lv_str("nil");
		return 0;
	}
	switch (args[0].type) {
	case LV_NIL:
		*out = lv_str("nil");
		break;
	case LV_BOOL:
		*out = lv_str("boolean");
		break;
	case LV_NUM:
		*out = lv_str("number");
		break;
	case LV_STR:
		*out = lv_str("string");
		break;
	case LV_TABLE:
		*out = lv_str("table");
		break;
	case LV_INSTANCE:
	case LV_SERVICE:
		*out = lv_str("Instance");
		break;
	case LV_SIGNAL:
		*out = lv_str("RBXScriptSignal");
		break;
	case LV_CFUNC:
	case LV_CLOSURE:
		*out = lv_str("function");
		break;
	}
	return 0;
}

static int fn_tostring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)vm;
	(void)self;
	char buf[256];
	lv_to_cstr(argc >= 1 ? &args[0] : NULL, buf, sizeof(buf));
	*out = lv_str(buf);
	return 0;
}

static int fn_tonumber(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)vm;
	(void)self;
	if (argc < 1) {
		*out = lv_nil();
		return 0;
	}
	if (args[0].type == LV_NUM) {
		*out = lv_num(args[0].u.num);
		return 0;
	}
	if (args[0].type == LV_STR) {
		char *endp = NULL;
		double v = strtod(args[0].u.str, &endp);
		if (endp && endp != args[0].u.str) {
			*out = lv_num(v);
			return 0;
		}
	}
	*out = lv_nil();
	return 0;
}

static int fn_game_get_service(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)self;
	const char *sn = (argc >= 1 && args[0].type == LV_STR) ? args[0].u.str : "UnknownService";
	record_service(vm, sn);
	(void)host_get_service(sn);
	record_dom_op_prefix(vm);
	luau_sb_append(&vm->dom_ops, "{\"op\":\"getService\",\"name\":");
	luau_sb_append_json_str(&vm->dom_ops, sn);
	luau_sb_append(&vm->dom_ops, "}");
	*out = lv_service(sn);
	return 0;
}

static int fn_select(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *out) {
	(void)vm;
	(void)self;
	if (argc < 1) {
		*out = lv_nil();
		return 0;
	}
	if (args[0].type == LV_STR && strcmp(args[0].u.str, "#") == 0) {
		*out = lv_num((double)(argc - 1));
		return 0;
	}
	*out = (argc >= 2) ? lv_dup(&args[1]) : lv_nil();
	return 0;
}

static void init_globals(LuauVM *vm) {
	vm->globals = tbl_new();
	LVValue v;

	v = lv_cfunc("print", fn_print);
	tbl_set(vm->globals, "print", &v);
	v = lv_cfunc("warn", fn_print);
	tbl_set(vm->globals, "warn", &v);
	v = lv_cfunc("typeof", fn_typeof);
	tbl_set(vm->globals, "typeof", &v);
	v = lv_cfunc("type", fn_typeof);
	tbl_set(vm->globals, "type", &v);
	v = lv_cfunc("tostring", fn_tostring);
	tbl_set(vm->globals, "tostring", &v);
	v = lv_cfunc("tonumber", fn_tonumber);
	tbl_set(vm->globals, "tonumber", &v);
	v = lv_cfunc("select", fn_select);
	tbl_set(vm->globals, "select", &v);

	LVTable *inst_tbl = tbl_new();
	v = lv_cfunc("Instance.new", fn_instance_new);
	tbl_set(inst_tbl, "new", &v);
	LVValue inst_v = lv_nil();
	inst_v.type = LV_TABLE;
	inst_v.u.tbl = inst_tbl;
	tbl_set(vm->globals, "Instance", &inst_v);

	LVValue game_v = lv_service("DataModel");
	tbl_set(vm->globals, "game", &game_v);
	LVValue ws_v = lv_service("Workspace");
	tbl_set(vm->globals, "workspace", &ws_v);
}

static LVValue const_to_lv(const LuauBytecode *bc, const LuauProto *p, uint32_t kidx) {
	if (kidx >= p->sizek) return lv_nil();
	const LuauConst *c = &p->consts[kidx];
	switch (c->tag) {
	case LUAU_CONST_NIL:
		return lv_nil();
	case LUAU_CONST_BOOL:
		return lv_bool(c->u.b);
	case LUAU_CONST_NUM:
		return lv_num(c->u.num);
	case LUAU_CONST_STR:
		return lv_str(luau_bc_string(bc, c->u.str_idx));
	case LUAU_CONST_CLOSURE: {
		LVValue v = lv_nil();
		v.type = LV_CLOSURE;
		v.u.closure.proto_id = c->u.closure_id;
		return v;
	}
	default:
		return lv_nil();
	}
}

static void record_prop_set(LuauVM *vm, LVInstance *inst, const char *key, const LVValue *val) {
	char vbuf[256];
	lv_to_cstr(val, vbuf, sizeof(vbuf));
	if (strcmp(key, "Name") == 0) snprintf(inst->name, sizeof(inst->name), "%.127s", vbuf);
	if (strcmp(key, "Parent") == 0 && val->type == LV_INSTANCE) {
		inst->parent_id = val->u.inst->id;
	}
	tbl_set(inst->props, key, val);
	(void)host_set_property(inst->id, key, vbuf);
	record_dom_op_prefix(vm);
	luau_sb_printf(&vm->dom_ops, "{\"op\":\"setProp\",\"id\":%u,\"key\":", inst->id);
	luau_sb_append_json_str(&vm->dom_ops, key);
	luau_sb_append(&vm->dom_ops, ",\"value\":");
	luau_sb_append_json_str(&vm->dom_ops, vbuf);
	luau_sb_append(&vm->dom_ops, "}");
}

static int exec_proto(LuauVM *vm, uint32_t proto_id, LVValue *args, int argc, LVValue *ret_out, int depth) {
	if (depth > 16 || proto_id >= vm->bc.proto_count) {
		*ret_out = lv_nil();
		return -1;
	}
	const LuauProto *p = &vm->bc.protos[proto_id];
	LuauInsn *insns = NULL;
	size_t icnt = 0;
	if (luau_proto_decode_insns(p, vm->bc.opcode_mode, &insns, &icnt) != 0) {
		*ret_out = lv_nil();
		return -1;
	}
	LVValue regs[256];
	for (int i = 0; i < 256; i++) regs[i] = lv_nil();
	for (int i = 0; i < argc && i < 256; i++) regs[i] = lv_dup(&args[i]);

	int32_t *pc_map = (int32_t *)malloc((size_t)(p->sizecode + 1) * sizeof(int32_t));
	if (pc_map) {
		for (uint32_t i = 0; i <= p->sizecode; i++) pc_map[i] = -1;
		for (size_t i = 0; i < icnt; i++) {
			if (insns[i].pc <= p->sizecode) pc_map[insns[i].pc] = (int32_t)i;
		}
	}

	size_t idx = 0;
	char nc_method[256][64];
	int nc_active[256];
	memset(nc_active, 0, sizeof(nc_active));

	*ret_out = lv_nil();
	while (idx < icnt && vm->steps_used < vm->step_limit) {
		vm->steps_used++;
		const LuauInsn *ins = &insns[idx];
		switch (ins->op) {
		case VOP_NOP:
		case VOP_PREPVARARGS:
		case VOP_NATIVECALL:
		case VOP_COVERAGE:
		case VOP_CAPTURE:
		case VOP_CLOSEUPVALS:
		case VOP_FASTCALL:
		case VOP_FASTCALL1:
		case VOP_FASTCALL2:
		case VOP_FASTCALL2K:
		case VOP_FASTCALL3:
			idx++;
			break;
		case VOP_LOADNIL:
			lv_free(&regs[ins->a]);
			idx++;
			break;
		case VOP_LOADB:
			lv_free(&regs[ins->a]);
			regs[ins->a] = lv_bool(ins->b);
			idx += (size_t)(1 + (ins->c ? 1 : 0));
			break;
		case VOP_LOADN:
			lv_free(&regs[ins->a]);
			regs[ins->a] = lv_num((double)ins->d);
			idx++;
			break;
		case VOP_LOADK:
			lv_free(&regs[ins->a]);
			regs[ins->a] = const_to_lv(&vm->bc, p, (uint32_t)ins->d);
			idx++;
			break;
		case VOP_LOADKX:
			lv_free(&regs[ins->a]);
			regs[ins->a] = const_to_lv(&vm->bc, p, ins->aux);
			idx++;
			break;
		case VOP_MOVE: {
			LVValue tmp = lv_dup(&regs[ins->b]);
			lv_free(&regs[ins->a]);
			regs[ins->a] = tmp;
			idx++;
			break;
		}
		case VOP_GETGLOBAL:
		case VOP_GETIMPORT: {
			uint32_t k = (ins->op == VOP_GETGLOBAL) ? ins->aux : ((ins->aux >> 20) & 0x3FFu);
			const char *name = (k < p->sizek && p->consts[k].tag == LUAU_CONST_STR)
			                       ? luau_bc_string(&vm->bc, p->consts[k].u.str_idx)
			                       : "";
			lv_free(&regs[ins->a]);
			regs[ins->a] = tbl_get(vm->globals, name);
			idx++;
			break;
		}
		case VOP_GETTABLEKS: {
			const char *key = (ins->aux < p->sizek && p->consts[ins->aux].tag == LUAU_CONST_STR)
			                      ? luau_bc_string(&vm->bc, p->consts[ins->aux].u.str_idx)
			                      : "";
			LVValue out = lv_nil();
			if (regs[ins->b].type == LV_TABLE)
				out = tbl_get(regs[ins->b].u.tbl, key);
			else if (regs[ins->b].type == LV_INSTANCE)
				out = tbl_get(regs[ins->b].u.inst->props, key);
			else if (regs[ins->b].type == LV_SERVICE && strcmp(key, "GetService") == 0) {
				out = lv_cfunc("GetService", fn_game_get_service);
			}
			lv_free(&regs[ins->a]);
			regs[ins->a] = out;
			idx++;
			break;
		}
		case VOP_SETTABLEKS: {
			const char *key = (ins->aux < p->sizek && p->consts[ins->aux].tag == LUAU_CONST_STR)
			                      ? luau_bc_string(&vm->bc, p->consts[ins->aux].u.str_idx)
			                      : "";
			if (regs[ins->b].type == LV_TABLE)
				tbl_set(regs[ins->b].u.tbl, key, &regs[ins->a]);
			else if (regs[ins->b].type == LV_INSTANCE)
				record_prop_set(vm, regs[ins->b].u.inst, key, &regs[ins->a]);
			idx++;
			break;
		}
		case VOP_NEWTABLE:
		case VOP_DUPTABLE: {
			lv_free(&regs[ins->a]);
			regs[ins->a].type = LV_TABLE;
			regs[ins->a].u.tbl = tbl_new();
			idx++;
			break;
		}
		case VOP_NAMECALL: {
			const char *key = (ins->aux < p->sizek && p->consts[ins->aux].tag == LUAU_CONST_STR)
			                      ? luau_bc_string(&vm->bc, p->consts[ins->aux].u.str_idx)
			                      : "";
			snprintf(nc_method[ins->a], sizeof(nc_method[0]), "%s", key);
			nc_active[ins->a] = 1;
			lv_free(&regs[ins->a + 1]);
			regs[ins->a + 1] = lv_dup(&regs[ins->b]);
			idx++;
			break;
		}
		case VOP_CALL: {
			LVValue res = lv_nil();
			if (nc_active[ins->a]) {
				nc_active[ins->a] = 0;
				const char *m = nc_method[ins->a];
				int c_argc = ins->b > 2 ? (int)(ins->b - 2) : 0;
				if (regs[ins->a + 1].type == LV_SERVICE && strcmp(m, "GetService") == 0) {
					fn_game_get_service(vm, &regs[ins->a + 1], &regs[ins->a + 2], c_argc, &res);
				} else if (regs[ins->a + 1].type == LV_INSTANCE && strcmp(m, "FindFirstChild") == 0) {
					res = lv_nil();
				} else if (regs[ins->a + 1].type == LV_SERVICE || regs[ins->a + 1].type == LV_INSTANCE) {
					record_dom_op_prefix(vm);
					luau_sb_append(&vm->dom_ops, "{\"op\":\"methodCall\",\"method\":");
					luau_sb_append_json_str(&vm->dom_ops, m);
					luau_sb_append(&vm->dom_ops, "}");
				}
			} else if (regs[ins->a].type == LV_CFUNC && regs[ins->a].u.cfn.fn) {
				int c_argc = ins->b > 1 ? (int)(ins->b - 1) : 0;
				regs[ins->a].u.cfn.fn(vm, NULL, &regs[ins->a + 1], c_argc, &res);
			} else if (regs[ins->a].type == LV_CLOSURE) {
				int c_argc = ins->b > 1 ? (int)(ins->b - 1) : 0;
				exec_proto(vm, regs[ins->a].u.closure.proto_id, &regs[ins->a + 1], c_argc, &res, depth + 1);
			}
			if (ins->c != 1) {
				lv_free(&regs[ins->a]);
				regs[ins->a] = res;
			} else {
				lv_free(&res);
			}
			idx++;
			break;
		}
		case VOP_ADD:
			regs[ins->a] = lv_num(regs[ins->b].u.num + regs[ins->c].u.num);
			idx++;
			break;
		case VOP_SUB:
			regs[ins->a] = lv_num(regs[ins->b].u.num - regs[ins->c].u.num);
			idx++;
			break;
		case VOP_MUL:
			regs[ins->a] = lv_num(regs[ins->b].u.num * regs[ins->c].u.num);
			idx++;
			break;
		case VOP_DIV:
			regs[ins->a] = lv_num(regs[ins->c].u.num != 0.0 ? regs[ins->b].u.num / regs[ins->c].u.num : 0.0);
			idx++;
			break;
		case VOP_NOT:
			regs[ins->a] = lv_bool(!lv_truthy(&regs[ins->b]));
			idx++;
			break;
		case VOP_JUMP:
		case VOP_JUMPBACK:
		case VOP_JUMPX: {
			int64_t tgt = luau_insn_target_pc(ins);
			if (pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_JUMPIF:
		case VOP_JUMPIFNOT: {
			int cond = (ins->op == VOP_JUMPIF) ? lv_truthy(&regs[ins->a]) : !lv_truthy(&regs[ins->a]);
			int64_t tgt = luau_insn_target_pc(ins);
			if (cond && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_NEWCLOSURE:
		case VOP_DUPCLOSURE: {
			uint32_t cpid = 0;
			if (ins->op == VOP_NEWCLOSURE && ins->d >= 0 && (uint32_t)ins->d < p->sizep) {
				cpid = p->children[ins->d];
			} else if (ins->d >= 0 && (uint32_t)ins->d < p->sizek && p->consts[ins->d].tag == LUAU_CONST_CLOSURE) {
				cpid = p->consts[ins->d].u.closure_id;
			}
			lv_free(&regs[ins->a]);
			regs[ins->a].type = LV_CLOSURE;
			regs[ins->a].u.closure.proto_id = cpid;
			idx++;
			break;
		}
		case VOP_RETURN:
			if (ins->b >= 2) *ret_out = lv_dup(&regs[ins->a]);
			goto done;
		default:
			idx++;
			break;
		}
	}

done:
	for (int i = 0; i < 256; i++) lv_free(&regs[i]);
	free(pc_map);
	free(insns);
	return 0;
}

HW_VM_EXPORT LuauVM *luau_vm_new(void) {
	LuauVM *vm = (LuauVM *)calloc(1, sizeof(LuauVM));
	if (!vm) return NULL;
	vm->next_inst_id = 1;
	vm->step_limit = 200000;
	luau_sb_init(&vm->dom_ops);
	luau_sb_init(&vm->output);
	init_globals(vm);
	return vm;
}

HW_VM_EXPORT void luau_vm_free(LuauVM *vm) {
	if (!vm) return;
	if (vm->loaded) luau_bc_free(&vm->bc);
	for (size_t i = 0; i < vm->inst_count; i++) {
		free(vm->instances[i]->props->entries);
		free(vm->instances[i]->props);
		free(vm->instances[i]);
	}
	free(vm->instances);
	for (size_t i = 0; i < vm->svc_count; i++) free(vm->services[i]);
	free(vm->services);
	if (vm->globals) {
		for (size_t i = 0; i < vm->globals->count; i++) {
			free(vm->globals->entries[i].key);
			lv_free(&vm->globals->entries[i].val);
		}
		free(vm->globals->entries);
		free(vm->globals);
	}
	luau_sb_free(&vm->dom_ops);
	luau_sb_free(&vm->output);
	free(vm);
}

HW_VM_EXPORT int luau_vm_load(LuauVM *vm, const uint8_t *data, size_t len) {
	if (!vm) return -1;
	if (vm->loaded) {
		luau_bc_free(&vm->bc);
		vm->loaded = 0;
	}
	if (luau_bc_parse(data, len, &vm->bc) != 0) {
		snprintf(vm->error, sizeof(vm->error), "%s", vm->bc.error);
		return -1;
	}
	vm->loaded = 1;
	vm->error[0] = '\0';
	return (int)vm->bc.mainid;
}

HW_VM_EXPORT char *luau_vm_call(LuauVM *vm, int proto_id, const char *args_json) {
	(void)args_json;
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm || !vm->loaded) {
		luau_sb_append(&out, "{\"ok\":false,\"error\":\"no bytecode loaded\"}");
		return out.data;
	}
	vm->steps_used = 0;
	LVValue ret = lv_nil();
	int rc = exec_proto(vm, (uint32_t)proto_id, NULL, 0, &ret, 0);
	char rbuf[256];
	lv_to_cstr(&ret, rbuf, sizeof(rbuf));
	lv_free(&ret);

	luau_sb_printf(&out, "{\"ok\":%s,\"steps\":%u,\"result\":", rc == 0 ? "true" : "false", vm->steps_used);
	luau_sb_append_json_str(&out, rbuf);
	luau_sb_printf(&out, ",\"output\":[%s],\"dom_ops\":[%s]}", vm->output.data ? vm->output.data : "",
	               vm->dom_ops.data ? vm->dom_ops.data : "");
	return out.data;
}

HW_VM_EXPORT char *luau_vm_string(LuauVM *vm, const uint8_t *data, size_t len) {
	int mid = luau_vm_load(vm, data, len);
	if (mid < 0) {
		LuauStrBuf out;
		luau_sb_init(&out);
		luau_sb_append(&out, "{\"ok\":false,\"error\":");
		luau_sb_append_json_str(&out, vm ? vm->error : "null vm");
		luau_sb_append(&out, "}");
		return out.data;
	}
	return luau_vm_call(vm, mid, "[]");
}

static int parse_quoted_arg(const char *p, const char *end, char *out, size_t cap) {
	while (p < end && (*p == ' ' || *p == '\t')) p++;
	if (p >= end || (*p != '"' && *p != '\'')) return 0;
	char q = *p++;
	size_t i = 0;
	while (p < end && *p != q) {
		if (*p == '\\' && p + 1 < end) p++;
		if (i + 1 < cap) out[i++] = *p;
		p++;
	}
	out[i] = '\0';
	return (p < end && *p == q);
}

static int is_ident_char(unsigned char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

/* Extract the first quoted string inside fnName("...") starting at pos. */
static const char *scan_call_str(const char *p, const char *end, const char *needle, char *out, size_t cap) {
	size_t nlen = strlen(needle);
	while (p + nlen < end) {
		const char *hit = strstr(p, needle);
		if (!hit || hit >= end) return NULL;
		const char *arg = hit + nlen;
		if (parse_quoted_arg(arg, end, out, cap)) return arg;
		p = arg;
	}
	return NULL;
}

HW_VM_EXPORT char *luau_vm_eval_source(LuauVM *vm, const char *src, size_t len) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm || !src) {
		luau_sb_append(&out, "{\"ok\":false,\"error\":\"null vm or source\"}");
		return out.data;
	}
	char *copy = (char *)malloc(len + 1);
	if (!copy) {
		luau_sb_append(&out, "{\"ok\":false,\"error\":\"out of memory\"}");
		return out.data;
	}
	memcpy(copy, src, len);
	copy[len] = '\0';

	/* Strip single-line and block comments into spaces to avoid matching commented code. */
	for (size_t i = 0; i < len;) {
		if (copy[i] == '-' && i + 1 < len && copy[i + 1] == '-') {
			if (i + 3 < len && copy[i + 2] == '[' && copy[i + 3] == '[') {
				copy[i] = copy[i + 1] = copy[i + 2] = copy[i + 3] = ' ';
				i += 4;
				while (i < len && !(copy[i] == ']' && i + 1 < len && copy[i + 1] == ']')) {
					if (copy[i] != '\n') copy[i] = ' ';
					i++;
				}
				if (i + 1 < len) {
					copy[i] = copy[i + 1] = ' ';
					i += 2;
				}
			} else {
				while (i < len && copy[i] != '\n') {
					copy[i] = ' ';
					i++;
				}
			}
		} else {
			i++;
		}
	}

	const char *end = copy + len;
	uint32_t stmts = 0;
	for (size_t i = 0; i < len; i++) {
		if (copy[i] == '\n') stmts++;
	}

	/* Execute game:GetService("...") calls */
	const char *p = copy;
	char arg[128];
	while ((p = scan_call_str(p, end, "GetService(", arg, sizeof(arg))) != NULL) {
		record_service(vm, arg);
		(void)host_get_service(arg);
		record_dom_op_prefix(vm);
		luau_sb_append(&vm->dom_ops, "{\"op\":\"getService\",\"name\":");
		luau_sb_append_json_str(&vm->dom_ops, arg);
		luau_sb_append(&vm->dom_ops, "}");
		p++;
	}

	/* Execute Instance.new("...") calls */
	p = copy;
	while ((p = scan_call_str(p, end, "Instance.new(", arg, sizeof(arg))) != NULL) {
		(void)vm_create_instance(vm, arg);
		p++;
	}

	/* Execute DefineFastFlag/DefineFastInt/DefineFastString("...") calls */
	static const char *const flag_fns[] = {
	    "DefineFastFlag(", "DefineFastInt(", "DefineFastString(", "GetFastFlag(", "GetFastInt(", "GetFastString(",
	};
	for (size_t fi = 0; fi < sizeof(flag_fns) / sizeof(flag_fns[0]); fi++) {
		p = copy;
		while ((p = scan_call_str(p, end, flag_fns[fi], arg, sizeof(arg))) != NULL) {
			const char *paren = strchr(flag_fns[fi], '(');
			char mname[48];
			size_t ml = paren ? (size_t)(paren - flag_fns[fi]) : strlen(flag_fns[fi]);
			if (ml >= sizeof(mname)) ml = sizeof(mname) - 1;
			memcpy(mname, flag_fns[fi], ml);
			mname[ml] = '\0';
			record_dom_op_prefix(vm);
			luau_sb_append(&vm->dom_ops, "{\"op\":\"methodCall\",\"method\":");
			luau_sb_append_json_str(&vm->dom_ops, mname);
			luau_sb_append(&vm->dom_ops, ",\"arg\":");
			luau_sb_append_json_str(&vm->dom_ops, arg);
			luau_sb_append(&vm->dom_ops, "}");
			char *hm = host_method_call(0, mname, "[]");
			free(hm);
			p++;
		}
	}

	/* Record simple local x = ... / print("...") counts */
	size_t lines_nonempty = 0;
	for (const char *q = copy; q < end;) {
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\r')) q++;
		if (q < end && *q != '\n') lines_nonempty++;
		while (q < end && *q != '\n') q++;
		if (q < end) q++;
	}
	(void)is_ident_char;
	free(copy);

	luau_sb_printf(&out,
	               "{\"ok\":true,\"mode\":\"source\",\"lines\":%u,\"nonempty\":%zu,"
	               "\"dom_ops\":[%s]}",
	               stmts + 1, lines_nonempty, vm->dom_ops.data ? vm->dom_ops.data : "");
	return out.data;
}

HW_VM_EXPORT char *luau_vm_drain_dom_ops(LuauVM *vm) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm) {
		luau_sb_append(&out, "[]");
		return out.data;
	}
	luau_sb_printf(&out, "[%s]", vm->dom_ops.data ? vm->dom_ops.data : "");
	vm->dom_ops.len = 0;
	if (vm->dom_ops.data) vm->dom_ops.data[0] = '\0';
	return out.data;
}

HW_VM_EXPORT char *luau_vm_instances_json(const LuauVM *vm) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm) {
		luau_sb_append(&out, "[]");
		return out.data;
	}
	luau_sb_append(&out, "[");
	for (size_t i = 0; i < vm->inst_count; i++) {
		const LVInstance *inst = vm->instances[i];
		if (i > 0) luau_sb_append(&out, ",");
		luau_sb_printf(&out, "{\"id\":%u,\"parentId\":%u,\"className\":", inst->id, inst->parent_id);
		luau_sb_append_json_str(&out, inst->class_name);
		luau_sb_append(&out, ",\"name\":");
		luau_sb_append_json_str(&out, inst->name);
		luau_sb_append(&out, ",\"props\":{");
		if (inst->props) {
			for (size_t j = 0; j < inst->props->count; j++) {
				if (j > 0) luau_sb_append(&out, ",");
				luau_sb_append_json_str(&out, inst->props->entries[j].key);
				luau_sb_append(&out, ":");
				char vbuf[256];
				lv_to_cstr(&inst->props->entries[j].val, vbuf, sizeof(vbuf));
				luau_sb_append_json_str(&out, vbuf);
			}
		}
		luau_sb_append(&out, "}}");
	}
	luau_sb_append(&out, "]");
	return out.data;
}

HW_VM_EXPORT char *luau_vm_services_json(const LuauVM *vm) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm) {
		luau_sb_append(&out, "[]");
		return out.data;
	}
	luau_sb_append(&out, "[");
	for (size_t i = 0; i < vm->svc_count; i++) {
		if (i > 0) luau_sb_append(&out, ",");
		luau_sb_append_json_str(&out, vm->services[i]);
	}
	luau_sb_append(&out, "]");
	return out.data;
}

HW_VM_EXPORT char *luau_vm_output_json(const LuauVM *vm) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm) {
		luau_sb_append(&out, "[]");
		return out.data;
	}
	luau_sb_printf(&out, "[%s]", vm->output.data ? vm->output.data : "");
	return out.data;
}

HW_VM_EXPORT const char *luau_vm_error(const LuauVM *vm) {
	return (vm && vm->error[0]) ? vm->error : "";
}

HW_VM_EXPORT void luau_vm_free_str(char *s) {
	free(s);
}
HW_VM_EXPORT void *luau_vm_alloc(size_t n) {
	return malloc(n ? n : 1);
}
HW_VM_EXPORT void luau_vm_dealloc(void *ptr) {
	free(ptr);
}
HW_VM_EXPORT const char *luau_vm_version(void) {
	return "luau_vm/1.0.0";
}
HW_VM_EXPORT uint32_t luau_vm_dom_op_count(const LuauVM *vm) {
	return vm ? vm->dom_op_count : 0;
}
