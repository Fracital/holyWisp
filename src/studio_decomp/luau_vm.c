#include "luau_vm.h"

#include "luau_bc.h"
#include "luau_print.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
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

#define LV_MAX_REGS 256
#define LV_MAX_DEPTH 64
#define LV_MAX_MULTI_RET 32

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
	LV_BUFFER,
	LV_VECTOR,
	LV_INSTANCE,
	LV_SIGNAL,
	LV_CFUNC,
	LV_CLOSURE,
	LV_SERVICE
} LVType;

typedef struct LVValue LVValue;
typedef struct LVTable LVTable;
typedef struct LVBuffer LVBuffer;
typedef struct LVUpval LVUpval;
typedef struct LVClosure LVClosure;
typedef struct LVInstance LVInstance;

typedef int (*LVNativeFn)(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets);

struct LVValue {
	LVType type;
	union {
		int b;
		double num;
		struct {
			char *ptr;
			size_t len;
		} str;
		LVTable *tbl;
		LVBuffer *buf;
		struct {
			double x;
			double y;
			double z;
		} vec;
		LVInstance *inst;
		struct {
			LVNativeFn fn;
			char name[64];
		} cfn;
		LVClosure *closure;
		char service[48];
	} u;
};

typedef struct {
	LVValue key;
	LVValue val;
} LVEntry;

struct LVTable {
	LVEntry *entries;
	size_t count;
	size_t cap;
	LVTable *metatable;
	const char *type_name;
	int frozen;
};

struct LVBuffer {
	uint8_t *data;
	size_t len;
};

struct LVUpval {
	LVValue *location;
	LVValue closed;
	LVUpval *next_open;
};

struct LVClosure {
	uint32_t proto_id;
	uint8_t nups;
	LVUpval **upvals;
};

struct LVInstance {
	uint32_t id;
	char class_name[64];
	char name[128];
	LVTable *props;
	LVTable *attrs;
	LVTable *tags;
	uint32_t parent_id;
	int destroyed;
};

struct LuauVM {
	LuauBytecode bc;
	int loaded;
	LVTable *globals;
	LVTable *string_lib;
	LVTable *vec3_methods;
	LVTable *cframe_mt;
	LVTable *color3_mt;
	LVTable *udim_mt;
	LVTable *udim2_mt;
	LVTable *vec2_mt;
	LVTable *enum_item_mt;
	LVTable *enum_type_mt;
	LVTable *signal_mt;
	LVTable *conn_mt;
	LVTable **tables;
	size_t tbl_count;
	size_t tbl_cap;
	LVBuffer **buffers;
	size_t buf_count;
	size_t buf_cap;
	LVUpval **upvals;
	size_t upval_count;
	size_t upval_cap;
	LVClosure **closures;
	size_t closure_count;
	size_t closure_cap;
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
	uint64_t rng_state;
	int call_depth;
	int has_error;
	LuauStrBuf dom_ops;
	LuauStrBuf output;
	char error[512];
};

static void vm_set_error(LuauVM *vm, const char *fmt, ...) {
	if (!vm || vm->has_error) return;
	vm->has_error = 1;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(vm->error, sizeof(vm->error), fmt, ap);
	va_end(ap);
}

static void vm_append_trace(LuauVM *vm, const char *func_name, uint32_t pc) {
	if (!vm || !vm->has_error) return;
	size_t cur = strlen(vm->error);
	if (cur + 32 >= sizeof(vm->error)) return;
	snprintf(vm->error + cur, sizeof(vm->error) - cur, "\n  at %s (pc=%u)",
	         (func_name && func_name[0]) ? func_name : "<anon>", pc);
}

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

static char *vm_memdup_str(const char *s, size_t len) {
	char *p = (char *)malloc(len + 1);
	if (!p) return NULL;
	if (s && len > 0) memcpy(p, s, len);
	p[len] = '\0';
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

static LVValue lv_str_len(const char *s, size_t len) {
	LVValue v = lv_nil();
	v.type = LV_STR;
	v.u.str.ptr = vm_memdup_str(s, len);
	v.u.str.len = v.u.str.ptr ? len : 0;
	return v;
}

static LVValue lv_str(const char *s) {
	if (!s) s = "";
	return lv_str_len(s, strlen(s));
}

static LVValue lv_vec(double x, double y, double z) {
	LVValue v = lv_nil();
	v.type = LV_VECTOR;
	v.u.vec.x = x;
	v.u.vec.y = y;
	v.u.vec.z = z;
	return v;
}

static LVValue lv_cfunc(const char *name, LVNativeFn fn) {
	LVValue v = lv_nil();
	v.type = LV_CFUNC;
	v.u.cfn.fn = fn;
	snprintf(v.u.cfn.name, sizeof(v.u.cfn.name), "%s", name ? name : "cfunc");
	return v;
}

static LVValue lv_service(const char *name) {
	LVValue v = lv_nil();
	v.type = LV_SERVICE;
	snprintf(v.u.service, sizeof(v.u.service), "%s", name ? name : "");
	return v;
}

static LVValue lv_table(LVTable *t) {
	LVValue v = lv_nil();
	if (t) {
		v.type = LV_TABLE;
		v.u.tbl = t;
	}
	return v;
}

static LVValue lv_buf(LVBuffer *b) {
	LVValue v = lv_nil();
	if (b) {
		v.type = LV_BUFFER;
		v.u.buf = b;
	}
	return v;
}

#define LV_MAX_BUFFER_SIZE (64u * 1024u * 1024u)

static LVBuffer *buf_new(LuauVM *vm, size_t len) {
	if (len > LV_MAX_BUFFER_SIZE) {
		vm_set_error(vm, "buffer size %zu exceeds limit", len);
		return NULL;
	}
	LVBuffer *b = (LVBuffer *)calloc(1, sizeof(LVBuffer));
	if (!b) {
		vm_set_error(vm, "out of memory allocating buffer");
		return NULL;
	}
	if (len > 0) {
		b->data = (uint8_t *)calloc(1, len);
		if (!b->data) {
			free(b);
			vm_set_error(vm, "out of memory allocating buffer data");
			return NULL;
		}
	}
	b->len = len;
	if (vm) {
		if (vm->buf_count == vm->buf_cap) {
			size_t nc = vm->buf_cap ? vm->buf_cap * 2 : 16;
			LVBuffer **nb = (LVBuffer **)realloc(vm->buffers, nc * sizeof(LVBuffer *));
			if (!nb) {
				free(b->data);
				free(b);
				vm_set_error(vm, "out of memory tracking buffer");
				return NULL;
			}
			vm->buffers = nb;
			vm->buf_cap = nc;
		}
		vm->buffers[vm->buf_count++] = b;
	}
	return b;
}

static LVValue lv_dup(const LVValue *src) {
	if (!src) return lv_nil();
	LVValue d = *src;
	if (src->type == LV_STR) {
		d.u.str.ptr = vm_memdup_str(src->u.str.ptr, src->u.str.len);
		d.u.str.len = d.u.str.ptr ? src->u.str.len : 0;
	}
	return d;
}

static void lv_free(LVValue *v) {
	if (!v) return;
	if (v->type == LV_STR) {
		free(v->u.str.ptr);
		v->u.str.ptr = NULL;
		v->u.str.len = 0;
	}
	v->type = LV_NIL;
}

static void lv_assign(LVValue *dst, LVValue val) {
	lv_free(dst);
	*dst = val;
}

static LVTable *tbl_new(LuauVM *vm) {
	LVTable *t = (LVTable *)calloc(1, sizeof(LVTable));
	if (!t) return NULL;
	if (vm) {
		if (vm->tbl_count == vm->tbl_cap) {
			size_t nc = vm->tbl_cap ? vm->tbl_cap * 2 : 32;
			LVTable **nt = (LVTable **)realloc(vm->tables, nc * sizeof(LVTable *));
			if (!nt) {
				free(t);
				return NULL;
			}
			vm->tables = nt;
			vm->tbl_cap = nc;
		}
		vm->tables[vm->tbl_count++] = t;
	}
	return t;
}

static LVUpval *upval_new(LuauVM *vm, LVValue *loc) {
	LVUpval *uv = (LVUpval *)calloc(1, sizeof(LVUpval));
	if (!uv) return NULL;
	uv->location = loc;
	uv->closed = lv_nil();
	if (vm) {
		if (vm->upval_count == vm->upval_cap) {
			size_t nc = vm->upval_cap ? vm->upval_cap * 2 : 32;
			LVUpval **nu = (LVUpval **)realloc(vm->upvals, nc * sizeof(LVUpval *));
			if (!nu) {
				free(uv);
				return NULL;
			}
			vm->upvals = nu;
			vm->upval_cap = nc;
		}
		vm->upvals[vm->upval_count++] = uv;
	}
	return uv;
}

static LVClosure *closure_new(LuauVM *vm, uint32_t proto_id, uint8_t nups) {
	LVClosure *cl = (LVClosure *)calloc(1, sizeof(LVClosure));
	if (!cl) return NULL;
	cl->proto_id = proto_id;
	cl->nups = nups;
	if (nups > 0) {
		cl->upvals = (LVUpval **)calloc(nups, sizeof(LVUpval *));
		if (!cl->upvals) {
			free(cl);
			return NULL;
		}
	}
	if (vm) {
		if (vm->closure_count == vm->closure_cap) {
			size_t nc = vm->closure_cap ? vm->closure_cap * 2 : 32;
			LVClosure **nc_arr = (LVClosure **)realloc(vm->closures, nc * sizeof(LVClosure *));
			if (!nc_arr) {
				free(cl->upvals);
				free(cl);
				return NULL;
			}
			vm->closures = nc_arr;
			vm->closure_cap = nc;
		}
		vm->closures[vm->closure_count++] = cl;
	}
	return cl;
}

static int lv_raw_eq(const LVValue *a, const LVValue *b) {
	if (!a || !b) return a == b;
	if (a->type != b->type) return 0;
	switch (a->type) {
	case LV_NIL:
		return 1;
	case LV_BOOL:
		return a->u.b == b->u.b;
	case LV_NUM:
		return a->u.num == b->u.num; /* IEEE 754: NaN != NaN, -0.0 == +0.0 */
	case LV_STR:
		if (a->u.str.len != b->u.str.len) return 0;
		if (a->u.str.len == 0) return 1;
		return memcmp(a->u.str.ptr, b->u.str.ptr, a->u.str.len) == 0;
	case LV_TABLE:
		return a->u.tbl == b->u.tbl;
	case LV_BUFFER:
		return a->u.buf == b->u.buf;
	case LV_VECTOR:
		return a->u.vec.x == b->u.vec.x && a->u.vec.y == b->u.vec.y && a->u.vec.z == b->u.vec.z;
	case LV_INSTANCE:
		return a->u.inst == b->u.inst;
	case LV_SIGNAL:
		return 1;
	case LV_CFUNC:
		return a->u.cfn.fn == b->u.cfn.fn;
	case LV_CLOSURE:
		return a->u.closure == b->u.closure;
	case LV_SERVICE:
		return strcmp(a->u.service, b->u.service) == 0;
	}
	return 0;
}

static int tbl_set_val(LuauVM *vm, LVTable *t, const LVValue *key, const LVValue *val) {
	if (!t || !key) return 0;
	if (t->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	if (key->type == LV_NIL) {
		vm_set_error(vm, "table index is nil");
		return -1;
	}
	if (key->type == LV_NUM && isnan(key->u.num)) {
		vm_set_error(vm, "table index is NaN");
		return -1;
	}
	for (size_t i = 0; i < t->count; i++) {
		if (lv_raw_eq(&t->entries[i].key, key)) {
			if (!val || val->type == LV_NIL) {
				lv_free(&t->entries[i].key);
				lv_free(&t->entries[i].val);
				if (i + 1 < t->count) {
					memmove(&t->entries[i], &t->entries[i + 1], (t->count - i - 1) * sizeof(LVEntry));
				}
				t->count--;
			} else {
				lv_assign(&t->entries[i].val, lv_dup(val));
			}
			return 0;
		}
	}
	if (!val || val->type == LV_NIL) return 0;
	if (t->count == t->cap) {
		size_t nc = t->cap ? t->cap * 2 : 16;
		LVEntry *ne = (LVEntry *)realloc(t->entries, nc * sizeof(LVEntry));
		if (!ne) {
			vm_set_error(vm, "out of memory resizing table");
			return -1;
		}
		t->entries = ne;
		t->cap = nc;
	}
	t->entries[t->count].key = lv_dup(key);
	if (t->entries[t->count].key.type == LV_NUM && t->entries[t->count].key.u.num == 0.0) {
		t->entries[t->count].key.u.num = 0.0; /* normalize -0.0 key */
	}
	t->entries[t->count].val = lv_dup(val);
	t->count++;
	return 0;
}

static LVValue tbl_get_val(const LVTable *t, const LVValue *key) {
	if (!t || !key || key->type == LV_NIL) return lv_nil();
	if (key->type == LV_NUM && isnan(key->u.num)) return lv_nil();
	for (size_t i = 0; i < t->count; i++) {
		if (lv_raw_eq(&t->entries[i].key, key)) return lv_dup(&t->entries[i].val);
	}
	return lv_nil();
}

static int tbl_set_str(LuauVM *vm, LVTable *t, const char *key, const LVValue *val) {
	if (!t || !key) return 0;
	LVValue k = lv_str(key);
	int rc = tbl_set_val(vm, t, &k, val);
	lv_free(&k);
	return rc;
}

static LVValue tbl_get_str(const LVTable *t, const char *key) {
	if (!t || !key) return lv_nil();
	size_t klen = strlen(key);
	for (size_t i = 0; i < t->count; i++) {
		if (t->entries[i].key.type == LV_STR && t->entries[i].key.u.str.len == klen &&
		    memcmp(t->entries[i].key.u.str.ptr, key, klen) == 0) {
			return lv_dup(&t->entries[i].val);
		}
	}
	return lv_nil();
}

static double tbl_get_num(const LVTable *t, const char *key, double fallback) {
	LVValue v = tbl_get_str(t, key);
	double out = (v.type == LV_NUM) ? v.u.num : fallback;
	lv_free(&v);
	return out;
}

static int tbl_set_int(LuauVM *vm, LVTable *t, int64_t idx, const LVValue *val) {
	LVValue k = lv_num((double)idx);
	return tbl_set_val(vm, t, &k, val);
}

static LVValue tbl_get_int(const LVTable *t, int64_t idx) {
	LVValue k = lv_num((double)idx);
	return tbl_get_val(t, &k);
}

static size_t tbl_len(const LVTable *t) {
	if (!t || t->count == 0) return 0;
	size_t n = 0;
	while (1) {
		LVValue k = lv_num((double)(n + 1));
		int found = 0;
		for (size_t i = 0; i < t->count; i++) {
			if (lv_raw_eq(&t->entries[i].key, &k) && t->entries[i].val.type != LV_NIL) {
				found = 1;
				break;
			}
		}
		if (!found) break;
		n++;
	}
	return n;
}

static int tbl_next(const LVTable *t, const LVValue *key, LVValue *out_key, LVValue *out_val) {
	*out_key = lv_nil();
	*out_val = lv_nil();
	if (!t || t->count == 0) return 0;
	if (!key || key->type == LV_NIL) {
		*out_key = lv_dup(&t->entries[0].key);
		*out_val = lv_dup(&t->entries[0].val);
		return 1;
	}
	for (size_t i = 0; i < t->count; i++) {
		if (lv_raw_eq(&t->entries[i].key, key)) {
			if (i + 1 < t->count) {
				*out_key = lv_dup(&t->entries[i + 1].key);
				*out_val = lv_dup(&t->entries[i + 1].val);
				return 1;
			}
			return 0;
		}
	}
	return 0;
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
	if (!buf || cap == 0) return;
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
		if (isnan(v->u.num))
			snprintf(buf, cap, "nan");
		else if (isinf(v->u.num))
			snprintf(buf, cap, "%sinf", v->u.num < 0 ? "-" : "");
		else
			snprintf(buf, cap, "%.14g", v->u.num == 0.0 ? 0.0 : v->u.num);
		break;
	case LV_STR:
		snprintf(buf, cap, "%s", v->u.str.ptr ? v->u.str.ptr : "");
		break;
	case LV_VECTOR:
		snprintf(buf, cap, "%.14g, %.14g, %.14g", v->u.vec.x, v->u.vec.y, v->u.vec.z);
		break;
	case LV_BUFFER:
		snprintf(buf, cap, "buffer:%p", (void *)v->u.buf);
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
		snprintf(buf, cap, "closure:proto_%u", v->u.closure ? v->u.closure->proto_id : 0u);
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

static int lv_to_number(const LVValue *v, double *out) {
	if (!v) return 0;
	if (v->type == LV_NUM) {
		*out = v->u.num;
		return 1;
	}
	if (v->type == LV_STR && v->u.str.ptr) {
		const char *s = v->u.str.ptr;
		while (*s && isspace((unsigned char)*s)) s++;
		if (*s == '\0') return 0;
		char *endp = NULL;
		double d = strtod(s, &endp);
		if (endp == s) return 0;
		while (*endp && isspace((unsigned char)*endp)) endp++;
		if (*endp != '\0') return 0;
		*out = d;
		return 1;
	}
	return 0;
}

static int inst_is_a(const LVInstance *inst, const char *cls) {
	if (!inst || !cls) return 0;
	return strcmp(inst->class_name, cls) == 0 || strcmp(cls, "Instance") == 0 ||
	       (strcmp(cls, "BasePart") == 0 &&
	        (strcmp(inst->class_name, "Part") == 0 || strcmp(inst->class_name, "MeshPart") == 0 ||
	         strcmp(inst->class_name, "WedgePart") == 0 || strcmp(inst->class_name, "UnionOperation") == 0 ||
	         strcmp(inst->class_name, "TrussPart") == 0 || strcmp(inst->class_name, "SpawnLocation") == 0 ||
	         strcmp(inst->class_name, "Seat") == 0 || strcmp(inst->class_name, "VehicleSeat") == 0)) ||
	       (strcmp(cls, "GuiObject") == 0 &&
	        (strcmp(inst->class_name, "Frame") == 0 || strcmp(inst->class_name, "TextLabel") == 0 ||
	         strcmp(inst->class_name, "TextButton") == 0 || strcmp(inst->class_name, "ImageLabel") == 0 ||
	         strcmp(inst->class_name, "ImageButton") == 0 || strcmp(inst->class_name, "TextBox") == 0 ||
	         strcmp(inst->class_name, "ScrollingFrame") == 0 || strcmp(inst->class_name, "ViewportFrame") == 0));
}

static LVInstance *vm_create_instance(LuauVM *vm, const char *class_name) {
	LVInstance *inst = (LVInstance *)calloc(1, sizeof(LVInstance));
	if (!inst) return NULL;
	inst->id = vm->next_inst_id++;
	snprintf(inst->class_name, sizeof(inst->class_name), "%s", class_name ? class_name : "Instance");
	snprintf(inst->name, sizeof(inst->name), "%s", inst->class_name);
	inst->props = tbl_new(vm);
	inst->attrs = tbl_new(vm);
	inst->tags = tbl_new(vm);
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

static int ret1(LVValue *rets, int max_rets, int *out_nrets, LVValue v) {
	if (max_rets > 0) {
		rets[0] = v;
		*out_nrets = 1;
	} else {
		lv_free(&v);
		*out_nrets = 0;
	}
	return 0;
}

/* ---- Host API builtins (subset driving Roblox Studio UI & services) ---- */

static int fn_print(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	char line[1024];
	size_t pos = 0;
	line[0] = '\0';
	for (int i = 0; i < argc && pos + 2 < sizeof(line); i++) {
		if (i > 0) line[pos++] = ' ';
		char part[256];
		lv_to_cstr(&args[i], part, sizeof(part));
		int w = snprintf(line + pos, sizeof(line) - pos, "%s", part);
		if (w > 0) pos += (size_t)w < sizeof(line) - pos ? (size_t)w : sizeof(line) - pos - 1;
	}
	record_output(vm, line);
	*out_nrets = 0;
	return 0;
}

static int fn_instance_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	const char *cn = (argc >= 1 && args[0].type == LV_STR) ? args[0].u.str.ptr : "Instance";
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
	return ret1(rets, max_rets, out_nrets, v);
}

static int fn_typeof(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) return ret1(rets, max_rets, out_nrets, lv_str("nil"));
	const char *t = "nil";
	switch (args[0].type) {
	case LV_NIL:
		t = "nil";
		break;
	case LV_BOOL:
		t = "boolean";
		break;
	case LV_NUM:
		t = "number";
		break;
	case LV_STR:
		t = "string";
		break;
	case LV_TABLE:
		t = (args[0].u.tbl && args[0].u.tbl->type_name) ? args[0].u.tbl->type_name : "table";
		break;
	case LV_BUFFER:
		t = "buffer";
		break;
	case LV_VECTOR:
		t = "Vector3";
		break;
	case LV_INSTANCE:
	case LV_SERVICE:
		t = "Instance";
		break;
	case LV_SIGNAL:
		t = "RBXScriptSignal";
		break;
	case LV_CFUNC:
	case LV_CLOSURE:
		t = "function";
		break;
	}
	return ret1(rets, max_rets, out_nrets, lv_str(t));
}

static int fn_type(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) return ret1(rets, max_rets, out_nrets, lv_str("nil"));
	const char *t = "nil";
	switch (args[0].type) {
	case LV_NIL:
		t = "nil";
		break;
	case LV_BOOL:
		t = "boolean";
		break;
	case LV_NUM:
		t = "number";
		break;
	case LV_STR:
		t = "string";
		break;
	case LV_TABLE:
		t = (args[0].u.tbl && args[0].u.tbl->type_name) ? "userdata" : "table";
		break;
	case LV_BUFFER:
		t = "buffer";
		break;
	case LV_VECTOR:
		t = "vector";
		break;
	case LV_INSTANCE:
	case LV_SERVICE:
	case LV_SIGNAL:
		t = "userdata";
		break;
	case LV_CFUNC:
	case LV_CLOSURE:
		t = "function";
		break;
	}
	return ret1(rets, max_rets, out_nrets, lv_str(t));
}

static int call_value(LuauVM *vm, const LVValue *fn, LVValue *args, int argc, LVValue *rets, int max_rets,
                      int *out_nrets, int depth);

static int fn_tostring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	if (argc >= 1 && args[0].type == LV_TABLE && args[0].u.tbl && args[0].u.tbl->metatable) {
		LVValue mm = tbl_get_str(args[0].u.tbl->metatable, "__tostring");
		if (mm.type != LV_NIL) {
			LVValue res = lv_nil();
			int nr = 0;
			int rc = call_value(vm, &mm, &args[0], 1, &res, 1, &nr, 1);
			lv_free(&mm);
			if (rc != 0) return -1;
			return ret1(rets, max_rets, out_nrets, nr > 0 ? res : lv_str(""));
		}
	}
	char buf[256];
	lv_to_cstr(argc >= 1 ? &args[0] : NULL, buf, sizeof(buf));
	return ret1(rets, max_rets, out_nrets, lv_str(buf));
}

static int fn_tonumber(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) return ret1(rets, max_rets, out_nrets, lv_nil());
	if (argc >= 2 && args[1].type != LV_NIL) {
		double base_d = 0;
		if (!lv_to_number(&args[1], &base_d)) return ret1(rets, max_rets, out_nrets, lv_nil());
		if (!isfinite(base_d) || base_d < 2.0 || base_d > 36.0 || args[0].type != LV_STR || !args[0].u.str.ptr) {
			return ret1(rets, max_rets, out_nrets, lv_nil());
		}
		int base = (int)base_d;
		const char *s = args[0].u.str.ptr;
		while (*s && isspace((unsigned char)*s)) s++;
		int neg = 0;
		if (*s == '-') {
			neg = 1;
			s++;
		} else if (*s == '+') {
			s++;
		}
		if (!*s) return ret1(rets, max_rets, out_nrets, lv_nil());
		double acc = 0.0;
		int digits = 0;
		while (*s && !isspace((unsigned char)*s)) {
			unsigned char c = (unsigned char)*s;
			int d = -1;
			if (c >= '0' && c <= '9')
				d = c - '0';
			else if (c >= 'a' && c <= 'z')
				d = 10 + (c - 'a');
			else if (c >= 'A' && c <= 'Z')
				d = 10 + (c - 'A');
			if (d < 0 || d >= base) return ret1(rets, max_rets, out_nrets, lv_nil());
			acc = acc * (double)base + (double)d;
			digits++;
			s++;
		}
		while (*s && isspace((unsigned char)*s)) s++;
		if (*s != '\0' || digits == 0) return ret1(rets, max_rets, out_nrets, lv_nil());
		return ret1(rets, max_rets, out_nrets, lv_num(neg ? -acc : acc));
	}
	double d = 0.0;
	if (lv_to_number(&args[0], &d)) return ret1(rets, max_rets, out_nrets, lv_num(d));
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_game_get_service(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                               int *out_nrets) {
	(void)self;
	const char *sn = (argc >= 1 && args[0].type == LV_STR) ? args[0].u.str.ptr : "UnknownService";
	record_service(vm, sn);
	(void)host_get_service(sn);
	record_dom_op_prefix(vm);
	luau_sb_append(&vm->dom_ops, "{\"op\":\"getService\",\"name\":");
	luau_sb_append_json_str(&vm->dom_ops, sn);
	luau_sb_append(&vm->dom_ops, "}");
	return ret1(rets, max_rets, out_nrets, lv_service(sn));
}

static int fn_select(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) return ret1(rets, max_rets, out_nrets, lv_nil());
	if (args[0].type == LV_STR && args[0].u.str.ptr && strcmp(args[0].u.str.ptr, "#") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_num((double)(argc - 1)));
	}
	double idx_d = 0.0;
	if (!lv_to_number(&args[0], &idx_d) || !isfinite(idx_d)) {
		vm_set_error(vm, "bad argument #1 to 'select' (number expected)");
		return -1;
	}
	int nvals = argc - 1;
	if (idx_d < -(double)(nvals + 1) || idx_d > (double)(nvals + 1)) {
		vm_set_error(vm, "bad argument #1 to 'select' (index out of range)");
		return -1;
	}
	int idx = (int)idx_d;
	if (idx < 0) idx = nvals + idx + 1;
	if (idx < 1) {
		vm_set_error(vm, "bad argument #1 to 'select' (index out of range)");
		return -1;
	}
	int n = 0;
	for (int i = idx; i <= nvals && n < max_rets; i++) {
		rets[n++] = lv_dup(&args[i]);
	}
	*out_nrets = n;
	return 0;
}

static int fn_next(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1 || args[0].type != LV_TABLE) {
		vm_set_error(vm, "bad argument #1 to 'next' (table expected)");
		return -1;
	}
	LVValue nk, nv;
	if (tbl_next(args[0].u.tbl, argc >= 2 ? &args[1] : NULL, &nk, &nv)) {
		int n = 0;
		if (n < max_rets)
			rets[n++] = nk;
		else
			lv_free(&nk);
		if (n < max_rets)
			rets[n++] = nv;
		else
			lv_free(&nv);
		*out_nrets = n;
		return 0;
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_inext(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE) return ret1(rets, max_rets, out_nrets, lv_nil());
	double idx_d = 0.0;
	if (!lv_to_number(&args[1], &idx_d)) return ret1(rets, max_rets, out_nrets, lv_nil());
	int64_t next_i = (int64_t)idx_d + 1;
	LVValue val = tbl_get_int(args[0].u.tbl, next_i);
	if (val.type == LV_NIL) return ret1(rets, max_rets, out_nrets, lv_nil());
	int n = 0;
	if (n < max_rets) rets[n++] = lv_num((double)next_i);
	if (n < max_rets)
		rets[n++] = val;
	else
		lv_free(&val);
	*out_nrets = n;
	return 0;
}

static int fn_pairs(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) {
		vm_set_error(vm, "bad argument #1 to 'pairs' (table expected)");
		return -1;
	}
	int n = 0;
	if (n < max_rets) rets[n++] = lv_cfunc("next", fn_next);
	if (n < max_rets) rets[n++] = lv_dup(&args[0]);
	if (n < max_rets) rets[n++] = lv_nil();
	*out_nrets = n;
	return 0;
}

static int fn_ipairs(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1) {
		vm_set_error(vm, "bad argument #1 to 'ipairs' (table expected)");
		return -1;
	}
	int n = 0;
	if (n < max_rets) rets[n++] = lv_cfunc("inext", fn_inext);
	if (n < max_rets) rets[n++] = lv_dup(&args[0]);
	if (n < max_rets) rets[n++] = lv_num(0.0);
	*out_nrets = n;
	return 0;
}

static int fn_assert(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 1 || !lv_truthy(&args[0])) {
		char msg[256] = "assertion failed!";
		if (argc >= 2 && args[1].type != LV_NIL) lv_to_cstr(&args[1], msg, sizeof(msg));
		vm_set_error(vm, "%s", msg);
		return -1;
	}
	int n = 0;
	for (int i = 0; i < argc && n < max_rets; i++) rets[n++] = lv_dup(&args[i]);
	*out_nrets = n;
	return 0;
}

static int fn_error(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	(void)out_nrets;
	char msg[256] = "error";
	if (argc >= 1 && args[0].type != LV_NIL) lv_to_cstr(&args[0], msg, sizeof(msg));
	vm_set_error(vm, "%s", msg);
	return -1;
}

static int fn_rawget(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE) {
		vm_set_error(vm, "bad argument #1 to 'rawget' (table expected)");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, tbl_get_val(args[0].u.tbl, &args[1]));
}

static int fn_rawset(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 3 || args[0].type != LV_TABLE) {
		vm_set_error(vm, "bad argument #1 to 'rawset' (table expected)");
		return -1;
	}
	if (tbl_set_val(vm, args[0].u.tbl, &args[1], &args[2]) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_dup(&args[0]));
}

static int fn_rawequal(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)vm;
	(void)self;
	LVValue a = argc >= 1 ? args[0] : lv_nil();
	LVValue b = argc >= 2 ? args[1] : lv_nil();
	return ret1(rets, max_rets, out_nrets, lv_bool(lv_raw_eq(&a, &b)));
}

static int fn_rawlen(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 1) {
		vm_set_error(vm, "bad argument #1 to 'rawlen' (table or string expected)");
		return -1;
	}
	if (args[0].type == LV_STR) return ret1(rets, max_rets, out_nrets, lv_num((double)args[0].u.str.len));
	if (args[0].type == LV_TABLE) return ret1(rets, max_rets, out_nrets, lv_num((double)tbl_len(args[0].u.tbl)));
	vm_set_error(vm, "bad argument #1 to 'rawlen' (table or string expected)");
	return -1;
}

static int fn_getmetatable(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1 || args[0].type != LV_TABLE || !args[0].u.tbl->metatable) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	LVValue mt_field = tbl_get_str(args[0].u.tbl->metatable, "__metatable");
	if (mt_field.type != LV_NIL) return ret1(rets, max_rets, out_nrets, mt_field);
	return ret1(rets, max_rets, out_nrets, lv_table(args[0].u.tbl->metatable));
}

static int fn_setmetatable(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE) {
		vm_set_error(vm, "bad argument #1 to 'setmetatable' (table expected)");
		return -1;
	}
	if (args[0].u.tbl->frozen) {
		vm_set_error(vm, "cannot change metatable of a readonly table");
		return -1;
	}
	if (args[0].u.tbl->metatable) {
		LVValue prot = tbl_get_str(args[0].u.tbl->metatable, "__metatable");
		int is_prot = prot.type != LV_NIL;
		lv_free(&prot);
		if (is_prot) {
			vm_set_error(vm, "cannot change a protected metatable");
			return -1;
		}
	}
	if (args[1].type == LV_NIL) {
		args[0].u.tbl->metatable = NULL;
	} else if (args[1].type == LV_TABLE) {
		args[0].u.tbl->metatable = args[1].u.tbl;
	} else {
		vm_set_error(vm, "bad argument #2 to 'setmetatable' (nil or table expected)");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, lv_dup(&args[0]));
}

static int exec_closure(LuauVM *vm, LVClosure *cl, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets,
                        int depth);

static int fn_pcall(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 1) {
		vm_set_error(vm, "bad argument #1 to 'pcall' (value expected)");
		return -1;
	}
	LVValue call_rets[LV_MAX_MULTI_RET];
	int call_nrets = 0;
	int rc = -1;
	int prev_err = vm->has_error;
	char prev_msg[512];
	memcpy(prev_msg, vm->error, sizeof(prev_msg));

	if (args[0].type == LV_CFUNC && args[0].u.cfn.fn) {
		rc = args[0].u.cfn.fn(vm, NULL, args + 1, argc - 1, call_rets, LV_MAX_MULTI_RET, &call_nrets);
	} else if (args[0].type == LV_CLOSURE && args[0].u.closure) {
		rc = exec_closure(vm, args[0].u.closure, args + 1, argc - 1, call_rets, LV_MAX_MULTI_RET, &call_nrets, 1);
	} else {
		vm_set_error(vm, "attempt to call a non-function value");
		rc = -1;
	}

	/* Step-budget exhaustion cannot be swallowed by pcall. */
	if (vm->steps_used >= vm->step_limit) {
		for (int i = 0; i < call_nrets; i++) lv_free(&call_rets[i]);
		return -1;
	}

	if (rc == 0 && !vm->has_error) {
		int n = 0;
		if (n < max_rets) rets[n++] = lv_bool(1);
		for (int i = 0; i < call_nrets; i++) {
			if (n < max_rets)
				rets[n++] = call_rets[i];
			else
				lv_free(&call_rets[i]);
		}
		*out_nrets = n;
		return 0;
	}

	for (int i = 0; i < call_nrets; i++) lv_free(&call_rets[i]);
	char errmsg[512];
	snprintf(errmsg, sizeof(errmsg), "%s", vm->error[0] ? vm->error : "runtime error");
	vm->has_error = prev_err;
	memcpy(vm->error, prev_msg, sizeof(vm->error));

	int n = 0;
	if (n < max_rets) rets[n++] = lv_bool(0);
	if (n < max_rets) rets[n++] = lv_str(errmsg);
	*out_nrets = n;
	return 0;
}

static int fn_xpcall(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 2) {
		vm_set_error(vm, "bad argument #2 to 'xpcall' (function expected)");
		return -1;
	}
	LVValue call_rets[LV_MAX_MULTI_RET];
	int call_nrets = 0;
	int prev_err = vm->has_error;
	char prev_msg[512];
	memcpy(prev_msg, vm->error, sizeof(prev_msg));

	int rc = call_value(vm, &args[0], args + 2, argc - 2, call_rets, LV_MAX_MULTI_RET, &call_nrets, 1);
	if (vm->steps_used >= vm->step_limit) {
		for (int i = 0; i < call_nrets; i++) lv_free(&call_rets[i]);
		return -1;
	}
	if (rc == 0 && !vm->has_error) {
		int n = 0;
		if (n < max_rets) rets[n++] = lv_bool(1);
		for (int i = 0; i < call_nrets; i++) {
			if (n < max_rets)
				rets[n++] = call_rets[i];
			else
				lv_free(&call_rets[i]);
		}
		*out_nrets = n;
		return 0;
	}
	for (int i = 0; i < call_nrets; i++) lv_free(&call_rets[i]);
	char errmsg[512];
	snprintf(errmsg, sizeof(errmsg), "%s", vm->error[0] ? vm->error : "runtime error");
	vm->has_error = prev_err;
	memcpy(vm->error, prev_msg, sizeof(vm->error));

	LVValue err_arg = lv_str(errmsg);
	LVValue handler_ret = lv_nil();
	int hnr = 0;
	int hrc = call_value(vm, &args[1], &err_arg, 1, &handler_ret, 1, &hnr, 1);
	lv_free(&err_arg);
	if (hrc != 0) {
		lv_free(&handler_ret);
		handler_ret = lv_str("error in error handling");
		vm->has_error = prev_err;
		memcpy(vm->error, prev_msg, sizeof(vm->error));
	}
	int n = 0;
	if (n < max_rets) rets[n++] = lv_bool(0);
	if (n < max_rets)
		rets[n++] = handler_ret;
	else
		lv_free(&handler_ret);
	*out_nrets = n;
	return 0;
}

/* ---- Luau 0.751 math stdlib ---- */

static int arg_num(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, double *out) {
	if (idx >= argc || !lv_to_number(&args[idx], out)) {
		vm_set_error(vm, "bad argument #%d to '%s' (number expected)", idx + 1, fn);
		return -1;
	}
	return 0;
}

static uint64_t vm_rng_next(LuauVM *vm) {
	uint64_t x = vm->rng_state ? vm->rng_state : 0x2545F4914F6CDD1DULL;
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	vm->rng_state = x;
	return x * 0x2545F4914F6CDD1DULL;
}

static double perlin_fade(double t) {
	return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

static double perlin_grad(int hash, double x, double y, double z) {
	int h = hash & 15;
	double u = h < 8 ? x : y;
	double v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
	return ((h & 1) == 0 ? u : -u) + ((h & 2) == 0 ? v : -v);
}

static int perlin_perm(int i) {
	uint32_t x = (uint32_t)(i & 255);
	x = ((x >> 4) ^ x) * 0x45d9f3bu;
	x = ((x >> 4) ^ x) * 0x45d9f3bu;
	return (int)((x ^ (x >> 4)) & 255u);
}

static double perlin_noise3(double x, double y, double z) {
	int X = (int)floor(x) & 255;
	int Y = (int)floor(y) & 255;
	int Z = (int)floor(z) & 255;
	x -= floor(x);
	y -= floor(y);
	z -= floor(z);
	double u = perlin_fade(x), v = perlin_fade(y), w = perlin_fade(z);
	int A = perlin_perm(X) + Y, AA = perlin_perm(A) + Z, AB = perlin_perm(A + 1) + Z;
	int B = perlin_perm(X + 1) + Y, BA = perlin_perm(B) + Z, BB = perlin_perm(B + 1) + Z;
	double x1 = perlin_grad(perlin_perm(AA), x, y, z) +
	            u * (perlin_grad(perlin_perm(BA), x - 1, y, z) - perlin_grad(perlin_perm(AA), x, y, z));
	double x2 = perlin_grad(perlin_perm(AB), x, y - 1, z) +
	            u * (perlin_grad(perlin_perm(BB), x - 1, y - 1, z) - perlin_grad(perlin_perm(AB), x, y - 1, z));
	double y1 = x1 + v * (x2 - x1);
	double x3 = perlin_grad(perlin_perm(AA + 1), x, y, z - 1) +
	            u * (perlin_grad(perlin_perm(BA + 1), x - 1, y, z - 1) - perlin_grad(perlin_perm(AA + 1), x, y, z - 1));
	double x4 =
	    perlin_grad(perlin_perm(AB + 1), x, y - 1, z - 1) +
	    u * (perlin_grad(perlin_perm(BB + 1), x - 1, y - 1, z - 1) - perlin_grad(perlin_perm(AB + 1), x, y - 1, z - 1));
	double y2 = x3 + v * (x4 - x3);
	return y1 + w * (y2 - y1);
}

#define LV_MATH_UNARY(fname, expr)                                                                          \
	static int fn_math_##fname(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets,           \
	                           int max_rets, int *out_nrets) {                                              \
		(void)self;                                                                                         \
		double x = 0.0;                                                                                     \
		if (arg_num(vm, args, argc, 0, "math." #fname, &x) != 0) return -1;                                 \
		return ret1(rets, max_rets, out_nrets, lv_num(expr));                                               \
	}

LV_MATH_UNARY(abs, fabs(x))
LV_MATH_UNARY(acos, acos(x))
LV_MATH_UNARY(asin, asin(x))
LV_MATH_UNARY(atan, atan(x))
LV_MATH_UNARY(ceil, ceil(x))
LV_MATH_UNARY(cos, cos(x))
LV_MATH_UNARY(cosh, cosh(x))
LV_MATH_UNARY(deg, x * (180.0 / 3.14159265358979323846))
LV_MATH_UNARY(exp, exp(x))
LV_MATH_UNARY(floor, floor(x))
LV_MATH_UNARY(log10, log10(x))
LV_MATH_UNARY(rad, x * (3.14159265358979323846 / 180.0))
LV_MATH_UNARY(round, round(x))
LV_MATH_UNARY(sin, sin(x))
LV_MATH_UNARY(sinh, sinh(x))
LV_MATH_UNARY(sqrt, sqrt(x))
LV_MATH_UNARY(tan, tan(x))
LV_MATH_UNARY(tanh, tanh(x))

static int fn_math_sign(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.sign", &x) != 0) return -1;
	double r = isnan(x) ? x : (x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0));
	return ret1(rets, max_rets, out_nrets, lv_num(r));
}

static int fn_math_atan2(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double y = 0.0, x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.atan2", &y) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.atan2", &x) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(atan2(y, x)));
}

static int fn_math_fmod(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double x = 0.0, y = 0.0;
	if (arg_num(vm, args, argc, 0, "math.fmod", &x) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.fmod", &y) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(fmod(x, y)));
}

static int fn_math_pow(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double x = 0.0, y = 0.0;
	if (arg_num(vm, args, argc, 0, "math.pow", &x) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.pow", &y) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(pow(x, y)));
}

static int fn_math_log(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.log", &x) != 0) return -1;
	if (argc >= 2 && args[1].type != LV_NIL) {
		double base = 0.0;
		if (arg_num(vm, args, argc, 1, "math.log", &base) != 0) return -1;
		return ret1(rets, max_rets, out_nrets, lv_num(log(x) / log(base)));
	}
	return ret1(rets, max_rets, out_nrets, lv_num(log(x)));
}

static int fn_math_ldexp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0, e = 0.0;
	if (arg_num(vm, args, argc, 0, "math.ldexp", &x) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.ldexp", &e) != 0) return -1;
	if (isnan(e)) return ret1(rets, max_rets, out_nrets, lv_num(x));
	int ei = (e > 2048.0) ? 2048 : ((e < -2048.0) ? -2048 : (int)e);
	return ret1(rets, max_rets, out_nrets, lv_num(ldexp(x, ei)));
}

static int fn_math_frexp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.frexp", &x) != 0) return -1;
	int e = 0;
	double m = frexp(x, &e);
	int n = 0;
	if (n < max_rets) rets[n++] = lv_num(m);
	if (n < max_rets) rets[n++] = lv_num((double)e);
	*out_nrets = n;
	return 0;
}

static int fn_math_modf(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.modf", &x) != 0) return -1;
	double ip = 0.0;
	double fp = modf(x, &ip);
	int n = 0;
	if (n < max_rets) rets[n++] = lv_num(ip);
	if (n < max_rets) rets[n++] = lv_num(fp);
	*out_nrets = n;
	return 0;
}

static int fn_math_clamp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0, lo = 0.0, hi = 0.0;
	if (arg_num(vm, args, argc, 0, "math.clamp", &x) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.clamp", &lo) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "math.clamp", &hi) != 0) return -1;
	if (hi < lo) {
		vm_set_error(vm, "max must be greater than or equal to min");
		return -1;
	}
	double r = x < lo ? lo : (x > hi ? hi : x);
	return ret1(rets, max_rets, out_nrets, lv_num(r));
}

static int fn_math_lerp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double a = 0.0, b = 0.0, t = 0.0;
	if (arg_num(vm, args, argc, 0, "math.lerp", &a) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.lerp", &b) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "math.lerp", &t) != 0) return -1;
	double r = (t == 1.0) ? b : (a + (b - a) * t);
	return ret1(rets, max_rets, out_nrets, lv_num(r));
}

static int fn_math_map(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double x = 0.0, inmin = 0.0, inmax = 0.0, outmin = 0.0, outmax = 0.0;
	if (arg_num(vm, args, argc, 0, "math.map", &x) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "math.map", &inmin) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "math.map", &inmax) != 0) return -1;
	if (arg_num(vm, args, argc, 3, "math.map", &outmin) != 0) return -1;
	if (arg_num(vm, args, argc, 4, "math.map", &outmax) != 0) return -1;
	double r = outmin + (x - inmin) * (outmax - outmin) / (inmax - inmin);
	return ret1(rets, max_rets, out_nrets, lv_num(r));
}

static int fn_math_min(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double best = 0.0;
	if (arg_num(vm, args, argc, 0, "math.min", &best) != 0) return -1;
	for (int i = 1; i < argc; i++) {
		double v = 0.0;
		if (arg_num(vm, args, argc, i, "math.min", &v) != 0) return -1;
		if (v < best) best = v;
	}
	return ret1(rets, max_rets, out_nrets, lv_num(best));
}

static int fn_math_max(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double best = 0.0;
	if (arg_num(vm, args, argc, 0, "math.max", &best) != 0) return -1;
	for (int i = 1; i < argc; i++) {
		double v = 0.0;
		if (arg_num(vm, args, argc, i, "math.max", &v) != 0) return -1;
		if (v > best) best = v;
	}
	return ret1(rets, max_rets, out_nrets, lv_num(best));
}

static int fn_math_noise(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0, y = 0.0, z = 0.0;
	if (arg_num(vm, args, argc, 0, "math.noise", &x) != 0) return -1;
	if (argc >= 2 && args[1].type != LV_NIL && arg_num(vm, args, argc, 1, "math.noise", &y) != 0) return -1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_num(vm, args, argc, 2, "math.noise", &z) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(perlin_noise3(x, y, z)));
}

static int fn_math_random(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	uint64_t r = vm_rng_next(vm);
	double u = (double)(r >> 11) * (1.0 / 9007199254740992.0);
	if (argc == 0) return ret1(rets, max_rets, out_nrets, lv_num(u));
	double lo = 1.0, hi = 1.0;
	if (argc == 1) {
		if (arg_num(vm, args, argc, 0, "math.random", &hi) != 0) return -1;
	} else {
		if (arg_num(vm, args, argc, 0, "math.random", &lo) != 0) return -1;
		if (arg_num(vm, args, argc, 1, "math.random", &hi) != 0) return -1;
	}
	if (!isfinite(lo) || !isfinite(hi)) {
		vm_set_error(vm, "interval is empty in math.random");
		return -1;
	}
	int64_t ilo = (int64_t)lo, ihi = (int64_t)hi;
	if (ilo > ihi) {
		vm_set_error(vm, "interval is empty in math.random");
		return -1;
	}
	uint64_t diff = (uint64_t)ihi - (uint64_t)ilo;
	uint64_t offset = (diff == UINT64_MAX) ? r : (r % (diff + 1u));
	int64_t pick = (int64_t)((uint64_t)ilo + offset);
	return ret1(rets, max_rets, out_nrets, lv_num((double)pick));
}

static int fn_math_randomseed(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	double s = 0.0;
	if (arg_num(vm, args, argc, 0, "math.randomseed", &s) != 0) return -1;
	uint64_t seed = isfinite(s) ? (uint64_t)(int64_t)s : 0u;
	vm->rng_state = seed ? seed : 0x2545F4914F6CDD1DULL;
	*out_nrets = 0;
	return 0;
}

static int fn_math_isnan(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.isnan", &x) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_bool(isnan(x)));
}

static int fn_math_isinf(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.isinf", &x) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_bool(isinf(x)));
}

static int fn_math_isfinite(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	double x = 0.0;
	if (arg_num(vm, args, argc, 0, "math.isfinite", &x) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_bool(isfinite(x)));
}

/* ---- Luau 0.751 bit32 stdlib ---- */

static uint32_t lv_to_u32(double d) {
	if (!isfinite(d)) return 0u;
	return (uint32_t)(int64_t)d;
}

static int arg_u32(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, uint32_t *out) {
	double d = 0.0;
	if (arg_num(vm, args, argc, idx, fn, &d) != 0) return -1;
	*out = lv_to_u32(d);
	return 0;
}

static int fn_bit32_band(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	uint32_t r = 0xFFFFFFFFu;
	for (int i = 0; i < argc; i++) {
		uint32_t v = 0;
		if (arg_u32(vm, args, argc, i, "bit32.band", &v) != 0) return -1;
		r &= v;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_btest(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	uint32_t r = 0xFFFFFFFFu;
	for (int i = 0; i < argc; i++) {
		uint32_t v = 0;
		if (arg_u32(vm, args, argc, i, "bit32.btest", &v) != 0) return -1;
		r &= v;
	}
	return ret1(rets, max_rets, out_nrets, lv_bool(r != 0u));
}

static int fn_bit32_bor(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	uint32_t r = 0u;
	for (int i = 0; i < argc; i++) {
		uint32_t v = 0;
		if (arg_u32(vm, args, argc, i, "bit32.bor", &v) != 0) return -1;
		r |= v;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_bxor(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	uint32_t r = 0u;
	for (int i = 0; i < argc; i++) {
		uint32_t v = 0;
		if (arg_u32(vm, args, argc, i, "bit32.bxor", &v) != 0) return -1;
		r ^= v;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_bnot(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	if (arg_u32(vm, args, argc, 0, "bit32.bnot", &v) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num((double)(~v)));
}

static int fn_bit32_lshift(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double disp_d = 0.0;
	if (arg_u32(vm, args, argc, 0, "bit32.lshift", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.lshift", &disp_d) != 0) return -1;
	if (!isfinite(disp_d) || disp_d >= 32.0 || disp_d <= -32.0) {
		return ret1(rets, max_rets, out_nrets, lv_num(0.0));
	}
	int disp = (int)disp_d;
	uint32_t r = (disp >= 0) ? (v << disp) : (v >> (-disp));
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_rshift(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double disp_d = 0.0;
	if (arg_u32(vm, args, argc, 0, "bit32.rshift", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.rshift", &disp_d) != 0) return -1;
	if (!isfinite(disp_d) || disp_d >= 32.0 || disp_d <= -32.0) {
		return ret1(rets, max_rets, out_nrets, lv_num(0.0));
	}
	int disp = (int)disp_d;
	uint32_t r = (disp >= 0) ? (v >> disp) : (v << (-disp));
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_arshift(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double disp_d = 0.0;
	if (arg_u32(vm, args, argc, 0, "bit32.arshift", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.arshift", &disp_d) != 0) return -1;
	if (!isfinite(disp_d)) return ret1(rets, max_rets, out_nrets, lv_num(0.0));
	if (disp_d <= -32.0) return ret1(rets, max_rets, out_nrets, lv_num(0.0));
	if (disp_d >= 32.0) {
		uint32_t r = (v & 0x80000000u) ? 0xFFFFFFFFu : 0u;
		return ret1(rets, max_rets, out_nrets, lv_num((double)r));
	}
	int disp = (int)disp_d;
	uint32_t r = (disp < 0) ? (v << (-disp)) : (uint32_t)((int32_t)v >> disp);
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_lrotate(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double disp_d = 0.0;
	if (arg_u32(vm, args, argc, 0, "bit32.lrotate", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.lrotate", &disp_d) != 0) return -1;
	uint32_t s = isfinite(disp_d) ? (((uint32_t)(int64_t)disp_d) & 31u) : 0u;
	uint32_t r = s == 0 ? v : ((v << s) | (v >> (32u - s)));
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_rrotate(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double disp_d = 0.0;
	if (arg_u32(vm, args, argc, 0, "bit32.rrotate", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.rrotate", &disp_d) != 0) return -1;
	uint32_t s = isfinite(disp_d) ? (((uint32_t)(int64_t)disp_d) & 31u) : 0u;
	uint32_t r = s == 0 ? v : ((v >> s) | (v << (32u - s)));
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_extract(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	double f_d = 0.0, w_d = 1.0;
	if (arg_u32(vm, args, argc, 0, "bit32.extract", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "bit32.extract", &f_d) != 0) return -1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_num(vm, args, argc, 2, "bit32.extract", &w_d) != 0) return -1;
	if (!isfinite(f_d) || !isfinite(w_d) || f_d < 0.0 || w_d < 1.0 || f_d > 31.0 || w_d > 32.0) {
		vm_set_error(vm, "bit32.extract field/width out of range");
		return -1;
	}
	int f = (int)f_d, w = (int)w_d;
	if (f + w > 32) {
		vm_set_error(vm, "bit32.extract field/width out of range");
		return -1;
	}
	uint32_t mask = (w == 32) ? 0xFFFFFFFFu : ((1u << w) - 1u);
	return ret1(rets, max_rets, out_nrets, lv_num((double)((v >> f) & mask)));
}

static int fn_bit32_replace(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t n = 0, v = 0;
	double f_d = 0.0, w_d = 1.0;
	if (arg_u32(vm, args, argc, 0, "bit32.replace", &n) != 0) return -1;
	if (arg_u32(vm, args, argc, 1, "bit32.replace", &v) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "bit32.replace", &f_d) != 0) return -1;
	if (argc >= 4 && args[3].type != LV_NIL && arg_num(vm, args, argc, 3, "bit32.replace", &w_d) != 0) return -1;
	if (!isfinite(f_d) || !isfinite(w_d) || f_d < 0.0 || w_d < 1.0 || f_d > 31.0 || w_d > 32.0) {
		vm_set_error(vm, "bit32.replace field/width out of range");
		return -1;
	}
	int f = (int)f_d, w = (int)w_d;
	if (f + w > 32) {
		vm_set_error(vm, "bit32.replace field/width out of range");
		return -1;
	}
	uint32_t mask = (w == 32) ? 0xFFFFFFFFu : ((1u << w) - 1u);
	uint32_t r = (n & ~(mask << f)) | ((v & mask) << f);
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

static int fn_bit32_countlz(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	if (arg_u32(vm, args, argc, 0, "bit32.countlz", &v) != 0) return -1;
	int c = 32;
	if (v != 0u) {
		c = 0;
		for (uint32_t bit = 0x80000000u; bit && !(v & bit); bit >>= 1) c++;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)c));
}

static int fn_bit32_countrz(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	if (arg_u32(vm, args, argc, 0, "bit32.countrz", &v) != 0) return -1;
	int c = 32;
	if (v != 0u) {
		c = 0;
		for (uint32_t bit = 1u; bit && !(v & bit); bit <<= 1) c++;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)c));
}

static int fn_bit32_byteswap(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	uint32_t v = 0;
	if (arg_u32(vm, args, argc, 0, "bit32.byteswap", &v) != 0) return -1;
	uint32_t r = ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | ((v >> 24) & 0xFFu);
	return ret1(rets, max_rets, out_nrets, lv_num((double)r));
}

/* ---- Luau 0.751 buffer stdlib ---- */

static int arg_buf_off(LuauVM *vm, const LVValue *args, int argc, const char *fn, size_t width, LVBuffer **out_b,
                       size_t *out_off) {
	if (argc < 2 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to '%s' (buffer expected)", fn);
		return -1;
	}
	double off_d = 0.0;
	if (arg_num(vm, args, argc, 1, fn, &off_d) != 0) return -1;
	if (!isfinite(off_d) || off_d < 0.0) {
		vm_set_error(vm, "buffer access out of bounds in '%s'", fn);
		return -1;
	}
	size_t off = (size_t)off_d;
	LVBuffer *b = args[0].u.buf;
	if (width > b->len || off > b->len - width) {
		vm_set_error(vm, "buffer access out of bounds in '%s'", fn);
		return -1;
	}
	*out_b = b;
	*out_off = off;
	return 0;
}

static int fn_buf_create(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double sz_d = 0.0;
	if (arg_num(vm, args, argc, 0, "buffer.create", &sz_d) != 0) return -1;
	if (!isfinite(sz_d) || sz_d < 0.0 || sz_d > (double)LV_MAX_BUFFER_SIZE) {
		vm_set_error(vm, "invalid buffer size");
		return -1;
	}
	LVBuffer *b = buf_new(vm, (size_t)sz_d);
	if (!b) return -1;
	return ret1(rets, max_rets, out_nrets, lv_buf(b));
}

static int fn_buf_fromstring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	if (argc < 1 || args[0].type != LV_STR) {
		vm_set_error(vm, "bad argument #1 to 'buffer.fromstring' (string expected)");
		return -1;
	}
	LVBuffer *b = buf_new(vm, args[0].u.str.len);
	if (!b) return -1;
	if (b->len > 0 && args[0].u.str.ptr) memcpy(b->data, args[0].u.str.ptr, b->len);
	return ret1(rets, max_rets, out_nrets, lv_buf(b));
}

static int fn_buf_tostring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	if (argc < 1 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to 'buffer.tostring' (buffer expected)");
		return -1;
	}
	LVBuffer *b = args[0].u.buf;
	return ret1(rets, max_rets, out_nrets, lv_str_len((const char *)b->data, b->len));
}

static int fn_buf_len(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	if (argc < 1 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to 'buffer.len' (buffer expected)");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)args[0].u.buf->len));
}

#define LV_BUF_READ(name, ctype)                                                                           \
	static int fn_buf_read##name(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets,        \
	                             int max_rets, int *out_nrets) {                                           \
		(void)self;                                                                                        \
		LVBuffer *b = NULL;                                                                                \
		size_t off = 0;                                                                                    \
		if (arg_buf_off(vm, args, argc, "buffer.read" #name, sizeof(ctype), &b, &off) != 0) return -1;     \
		ctype v;                                                                                           \
		memcpy(&v, b->data + off, sizeof(ctype));                                                          \
		return ret1(rets, max_rets, out_nrets, lv_num((double)v));                                         \
	}

#define LV_BUF_WRITE_INT(name, ctype)                                                                      \
	static int fn_buf_write##name(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets,       \
	                              int max_rets, int *out_nrets) {                                          \
		(void)self;                                                                                        \
		(void)rets;                                                                                        \
		(void)max_rets;                                                                                    \
		LVBuffer *b = NULL;                                                                                \
		size_t off = 0;                                                                                    \
		if (arg_buf_off(vm, args, argc, "buffer.write" #name, sizeof(ctype), &b, &off) != 0) return -1;    \
		double dv = 0.0;                                                                                   \
		if (arg_num(vm, args, argc, 2, "buffer.write" #name, &dv) != 0) return -1;                         \
		int64_t iv = isfinite(dv) ? (int64_t)dv : 0;                                                       \
		ctype v = (ctype)iv;                                                                               \
		memcpy(b->data + off, &v, sizeof(ctype));                                                          \
		*out_nrets = 0;                                                                                    \
		return 0;                                                                                          \
	}

#define LV_BUF_WRITE_FLT(name, ctype)                                                                      \
	static int fn_buf_write##name(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets,       \
	                              int max_rets, int *out_nrets) {                                          \
		(void)self;                                                                                        \
		(void)rets;                                                                                        \
		(void)max_rets;                                                                                    \
		LVBuffer *b = NULL;                                                                                \
		size_t off = 0;                                                                                    \
		if (arg_buf_off(vm, args, argc, "buffer.write" #name, sizeof(ctype), &b, &off) != 0) return -1;    \
		double dv = 0.0;                                                                                   \
		if (arg_num(vm, args, argc, 2, "buffer.write" #name, &dv) != 0) return -1;                         \
		ctype v = (ctype)dv;                                                                               \
		memcpy(b->data + off, &v, sizeof(ctype));                                                          \
		*out_nrets = 0;                                                                                    \
		return 0;                                                                                          \
	}

LV_BUF_READ(i8, int8_t)
LV_BUF_READ(u8, uint8_t)
LV_BUF_READ(i16, int16_t)
LV_BUF_READ(u16, uint16_t)
LV_BUF_READ(i32, int32_t)
LV_BUF_READ(u32, uint32_t)
LV_BUF_READ(f32, float)
LV_BUF_READ(f64, double)

LV_BUF_WRITE_INT(i8, int8_t)
LV_BUF_WRITE_INT(u8, uint8_t)
LV_BUF_WRITE_INT(i16, int16_t)
LV_BUF_WRITE_INT(u16, uint16_t)
LV_BUF_WRITE_INT(i32, int32_t)
LV_BUF_WRITE_INT(u32, uint32_t)
LV_BUF_WRITE_FLT(f32, float)
LV_BUF_WRITE_FLT(f64, double)

static int fn_buf_readstring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	double cnt_d = 0.0;
	if (arg_num(vm, args, argc, 2, "buffer.readstring", &cnt_d) != 0) return -1;
	if (!isfinite(cnt_d) || cnt_d < 0.0 || cnt_d > (double)LV_MAX_BUFFER_SIZE) {
		vm_set_error(vm, "buffer.readstring count out of bounds");
		return -1;
	}
	size_t cnt = (size_t)cnt_d;
	LVBuffer *b = NULL;
	size_t off = 0;
	if (arg_buf_off(vm, args, argc, "buffer.readstring", cnt, &b, &off) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_str_len((const char *)(b->data + off), cnt));
}

static int fn_buf_writestring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc < 3 || args[2].type != LV_STR) {
		vm_set_error(vm, "bad argument #3 to 'buffer.writestring' (string expected)");
		return -1;
	}
	size_t cnt = args[2].u.str.len;
	if (argc >= 4 && args[3].type != LV_NIL) {
		double cnt_d = 0.0;
		if (arg_num(vm, args, argc, 3, "buffer.writestring", &cnt_d) != 0) return -1;
		if (!isfinite(cnt_d) || cnt_d < 0.0 || (size_t)cnt_d > args[2].u.str.len) {
			vm_set_error(vm, "buffer.writestring count out of bounds");
			return -1;
		}
		cnt = (size_t)cnt_d;
	}
	LVBuffer *b = NULL;
	size_t off = 0;
	if (arg_buf_off(vm, args, argc, "buffer.writestring", cnt, &b, &off) != 0) return -1;
	if (cnt > 0) memcpy(b->data + off, args[2].u.str.ptr, cnt);
	*out_nrets = 0;
	return 0;
}

static int fn_buf_copy(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc < 3 || args[0].type != LV_BUFFER || !args[0].u.buf || args[2].type != LV_BUFFER || !args[2].u.buf) {
		vm_set_error(vm, "bad argument to 'buffer.copy' (buffer expected)");
		return -1;
	}
	double toff_d = 0.0, soff_d = 0.0;
	if (arg_num(vm, args, argc, 1, "buffer.copy", &toff_d) != 0) return -1;
	if (argc >= 4 && args[3].type != LV_NIL && arg_num(vm, args, argc, 3, "buffer.copy", &soff_d) != 0) return -1;
	LVBuffer *dst = args[0].u.buf;
	LVBuffer *src = args[2].u.buf;
	if (!isfinite(toff_d) || toff_d < 0.0 || !isfinite(soff_d) || soff_d < 0.0 || toff_d > (double)dst->len ||
	    soff_d > (double)src->len) {
		vm_set_error(vm, "buffer.copy offset out of bounds");
		return -1;
	}
	size_t toff = (size_t)toff_d, soff = (size_t)soff_d;
	size_t cnt = src->len - soff;
	if (argc >= 5 && args[4].type != LV_NIL) {
		double cnt_d = 0.0;
		if (arg_num(vm, args, argc, 4, "buffer.copy", &cnt_d) != 0) return -1;
		if (!isfinite(cnt_d) || cnt_d < 0.0 || cnt_d > (double)(src->len - soff)) {
			vm_set_error(vm, "buffer.copy count out of bounds");
			return -1;
		}
		cnt = (size_t)cnt_d;
	}
	if (cnt > src->len - soff || cnt > dst->len || toff > dst->len - cnt) {
		vm_set_error(vm, "buffer.copy out of bounds");
		return -1;
	}
	if (cnt > 0) memmove(dst->data + toff, src->data + soff, cnt);
	*out_nrets = 0;
	return 0;
}

static int fn_buf_fill(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc < 3 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to 'buffer.fill' (buffer expected)");
		return -1;
	}
	double off_d = 0.0, val_d = 0.0;
	if (arg_num(vm, args, argc, 1, "buffer.fill", &off_d) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "buffer.fill", &val_d) != 0) return -1;
	LVBuffer *b = args[0].u.buf;
	if (!isfinite(off_d) || off_d < 0.0 || (size_t)off_d > b->len) {
		vm_set_error(vm, "buffer.fill offset out of bounds");
		return -1;
	}
	size_t off = (size_t)off_d;
	size_t cnt = b->len - off;
	if (argc >= 4 && args[3].type != LV_NIL) {
		double cnt_d = 0.0;
		if (arg_num(vm, args, argc, 3, "buffer.fill", &cnt_d) != 0) return -1;
		if (!isfinite(cnt_d) || cnt_d < 0.0 || (size_t)cnt_d > b->len - off) {
			vm_set_error(vm, "buffer.fill count out of bounds");
			return -1;
		}
		cnt = (size_t)cnt_d;
	}
	if (cnt > 0) {
		uint8_t fill_b = isfinite(val_d) ? (uint8_t)(int64_t)val_d : 0u;
		memset(b->data + off, (int)fill_b, cnt);
	}
	*out_nrets = 0;
	return 0;
}

static int fn_buf_readbits(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	if (argc < 3 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to 'buffer.readbits' (buffer expected)");
		return -1;
	}
	double bit_off_d = 0.0, bit_cnt_d = 0.0;
	if (arg_num(vm, args, argc, 1, "buffer.readbits", &bit_off_d) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "buffer.readbits", &bit_cnt_d) != 0) return -1;
	LVBuffer *b = args[0].u.buf;
	if (!isfinite(bit_off_d) || bit_off_d < 0.0 || !isfinite(bit_cnt_d) || bit_cnt_d < 0.0 || bit_cnt_d > 32.0) {
		vm_set_error(vm, "buffer.readbits out of bounds");
		return -1;
	}
	int bit_cnt = (int)bit_cnt_d;
	uint64_t max_bits = (uint64_t)b->len * 8u;
	if (bit_off_d > (double)max_bits) {
		vm_set_error(vm, "buffer.readbits out of bounds");
		return -1;
	}
	uint64_t bit_off = (uint64_t)bit_off_d;
	if ((uint64_t)bit_cnt > max_bits - bit_off) {
		vm_set_error(vm, "buffer.readbits out of bounds");
		return -1;
	}
	uint32_t res = 0u;
	for (int i = 0; i < bit_cnt; i++) {
		uint64_t pos = bit_off + (uint64_t)i;
		uint32_t bit = (b->data[pos >> 3] >> (pos & 7u)) & 1u;
		res |= (bit << i);
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)res));
}

static int fn_buf_writebits(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc < 4 || args[0].type != LV_BUFFER || !args[0].u.buf) {
		vm_set_error(vm, "bad argument #1 to 'buffer.writebits' (buffer expected)");
		return -1;
	}
	double bit_off_d = 0.0, bit_cnt_d = 0.0;
	uint32_t val = 0u;
	if (arg_num(vm, args, argc, 1, "buffer.writebits", &bit_off_d) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "buffer.writebits", &bit_cnt_d) != 0) return -1;
	if (arg_u32(vm, args, argc, 3, "buffer.writebits", &val) != 0) return -1;
	LVBuffer *b = args[0].u.buf;
	if (!isfinite(bit_off_d) || bit_off_d < 0.0 || !isfinite(bit_cnt_d) || bit_cnt_d < 0.0 || bit_cnt_d > 32.0) {
		vm_set_error(vm, "buffer.writebits out of bounds");
		return -1;
	}
	int bit_cnt = (int)bit_cnt_d;
	uint64_t max_bits = (uint64_t)b->len * 8u;
	if (bit_off_d > (double)max_bits) {
		vm_set_error(vm, "buffer.writebits out of bounds");
		return -1;
	}
	uint64_t bit_off = (uint64_t)bit_off_d;
	if ((uint64_t)bit_cnt > max_bits - bit_off) {
		vm_set_error(vm, "buffer.writebits out of bounds");
		return -1;
	}
	for (int i = 0; i < bit_cnt; i++) {
		uint64_t pos = bit_off + (uint64_t)i;
		uint8_t mask = (uint8_t)(1u << (pos & 7u));
		if ((val >> i) & 1u)
			b->data[pos >> 3] |= mask;
		else
			b->data[pos >> 3] &= (uint8_t)~mask;
	}
	*out_nrets = 0;
	return 0;
}

static void init_math_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	v = lv_num(3.14159265358979323846);
	tbl_set_str(vm, t, "pi", &v);
	v = lv_num(INFINITY);
	tbl_set_str(vm, t, "huge", &v);
	static const struct {
		const char *name;
		LVNativeFn fn;
	} fns[] = {
	    {"abs", fn_math_abs},         {"acos", fn_math_acos},         {"asin", fn_math_asin},
	    {"atan", fn_math_atan},       {"atan2", fn_math_atan2},       {"ceil", fn_math_ceil},
	    {"clamp", fn_math_clamp},     {"cos", fn_math_cos},           {"cosh", fn_math_cosh},
	    {"deg", fn_math_deg},         {"exp", fn_math_exp},           {"floor", fn_math_floor},
	    {"fmod", fn_math_fmod},       {"frexp", fn_math_frexp},       {"ldexp", fn_math_ldexp},
	    {"lerp", fn_math_lerp},       {"log", fn_math_log},           {"log10", fn_math_log10},
	    {"map", fn_math_map},         {"max", fn_math_max},           {"min", fn_math_min},
	    {"modf", fn_math_modf},       {"noise", fn_math_noise},       {"pow", fn_math_pow},
	    {"rad", fn_math_rad},         {"random", fn_math_random},     {"randomseed", fn_math_randomseed},
	    {"round", fn_math_round},     {"sign", fn_math_sign},         {"sin", fn_math_sin},
	    {"sinh", fn_math_sinh},       {"sqrt", fn_math_sqrt},         {"tan", fn_math_tan},
	    {"tanh", fn_math_tanh},       {"isnan", fn_math_isnan},       {"isinf", fn_math_isinf},
	    {"isfinite", fn_math_isfinite},
	};
	for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		v = lv_cfunc(fns[i].name, fns[i].fn);
		tbl_set_str(vm, t, fns[i].name, &v);
	}
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "math", &v);
}

static void init_bit32_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	static const struct {
		const char *name;
		LVNativeFn fn;
	} fns[] = {
	    {"arshift", fn_bit32_arshift},   {"band", fn_bit32_band},       {"bnot", fn_bit32_bnot},
	    {"bor", fn_bit32_bor},           {"btest", fn_bit32_btest},     {"bxor", fn_bit32_bxor},
	    {"byteswap", fn_bit32_byteswap}, {"countlz", fn_bit32_countlz}, {"countrz", fn_bit32_countrz},
	    {"extract", fn_bit32_extract},   {"lrotate", fn_bit32_lrotate}, {"lshift", fn_bit32_lshift},
	    {"replace", fn_bit32_replace},   {"rrotate", fn_bit32_rrotate}, {"rshift", fn_bit32_rshift},
	};
	for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		v = lv_cfunc(fns[i].name, fns[i].fn);
		tbl_set_str(vm, t, fns[i].name, &v);
	}
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "bit32", &v);
}

static void init_buffer_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	static const struct {
		const char *name;
		LVNativeFn fn;
	} fns[] = {
	    {"create", fn_buf_create},       {"fromstring", fn_buf_fromstring}, {"tostring", fn_buf_tostring},
	    {"len", fn_buf_len},             {"readi8", fn_buf_readi8},         {"readu8", fn_buf_readu8},
	    {"readi16", fn_buf_readi16},     {"readu16", fn_buf_readu16},       {"readi32", fn_buf_readi32},
	    {"readu32", fn_buf_readu32},     {"readf32", fn_buf_readf32},       {"readf64", fn_buf_readf64},
	    {"writei8", fn_buf_writei8},     {"writeu8", fn_buf_writeu8},       {"writei16", fn_buf_writei16},
	    {"writeu16", fn_buf_writeu16},   {"writei32", fn_buf_writei32},     {"writeu32", fn_buf_writeu32},
	    {"writef32", fn_buf_writef32},   {"writef64", fn_buf_writef64},     {"readstring", fn_buf_readstring},
	    {"writestring", fn_buf_writestring}, {"copy", fn_buf_copy},         {"fill", fn_buf_fill},
	    {"readbits", fn_buf_readbits},   {"writebits", fn_buf_writebits},
	};
	for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		v = lv_cfunc(fns[i].name, fns[i].fn);
		tbl_set_str(vm, t, fns[i].name, &v);
	}
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "buffer", &v);
}

/* ---- Luau 0.751 table stdlib ---- */

static int arg_tbl(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, LVTable **out) {
	if (idx >= argc || args[idx].type != LV_TABLE || !args[idx].u.tbl) {
		vm_set_error(vm, "bad argument #%d to '%s' (table expected)", idx + 1, fn);
		return -1;
	}
	*out = args[idx].u.tbl;
	return 0;
}

static int fn_tbl_clear(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.clear", &t) != 0) return -1;
	if (t->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	for (size_t i = 0; i < t->count; i++) {
		lv_free(&t->entries[i].key);
		lv_free(&t->entries[i].val);
	}
	t->count = 0;
	*out_nrets = 0;
	return 0;
}

static int fn_tbl_clone(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	LVTable *src = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.clone", &src) != 0) return -1;
	LVTable *dst = tbl_new(vm);
	if (!dst) {
		vm_set_error(vm, "out of memory cloning table");
		return -1;
	}
	dst->metatable = src->metatable;
	dst->frozen = 0;
	for (size_t i = 0; i < src->count; i++) {
		if (tbl_set_val(vm, dst, &src->entries[i].key, &src->entries[i].val) != 0) return -1;
	}
	return ret1(rets, max_rets, out_nrets, lv_table(dst));
}

static int fn_tbl_freeze(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.freeze", &t) != 0) return -1;
	if (t->frozen) {
		vm_set_error(vm, "table is already frozen");
		return -1;
	}
	t->frozen = 1;
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_tbl_isfrozen(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.isfrozen", &t) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_bool(t->frozen != 0));
}

static int fn_tbl_create(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double cnt_d = 0.0;
	if (arg_num(vm, args, argc, 0, "table.create", &cnt_d) != 0) return -1;
	if (!isfinite(cnt_d) || cnt_d < 0.0 || cnt_d > 1000000.0) {
		vm_set_error(vm, "table.create count out of range");
		return -1;
	}
	LVTable *t = tbl_new(vm);
	if (!t) {
		vm_set_error(vm, "out of memory creating table");
		return -1;
	}
	if (argc >= 2 && args[1].type != LV_NIL) {
		size_t cnt = (size_t)cnt_d;
		if (cnt > (size_t)(vm->step_limit - vm->steps_used)) {
			vm->steps_used = vm->step_limit;
			vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
			return -1;
		}
		if (cnt > 0) {
			LVEntry *ne = (LVEntry *)malloc(cnt * sizeof(LVEntry));
			if (!ne) {
				vm_set_error(vm, "out of memory creating table");
				return -1;
			}
			for (size_t i = 0; i < cnt; i++) {
				ne[i].key = lv_num((double)(i + 1));
				ne[i].val = lv_dup(&args[1]);
			}
			t->entries = ne;
			t->count = cnt;
			t->cap = cnt;
			vm->steps_used += (uint32_t)cnt;
		}
	}
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_tbl_getn(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.getn", &t) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num((double)tbl_len(t)));
}

static int fn_tbl_maxn(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.maxn", &t) != 0) return -1;
	double best = 0.0;
	for (size_t i = 0; i < t->count; i++) {
		if (t->entries[i].key.type == LV_NUM && t->entries[i].key.u.num > best) {
			best = t->entries[i].key.u.num;
		}
	}
	return ret1(rets, max_rets, out_nrets, lv_num(best));
}

static int arg_i64(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, int64_t *out) {
	double d = 0.0;
	if (arg_num(vm, args, argc, idx, fn, &d) != 0) return -1;
	if (!isfinite(d) || d < -9007199254740992.0 || d > 9007199254740992.0) {
		vm_set_error(vm, "bad argument #%d to '%s' (index out of range)", idx + 1, fn);
		return -1;
	}
	*out = (int64_t)d;
	return 0;
}

static int fn_tbl_find(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.find", &t) != 0) return -1;
	if (argc < 2) return ret1(rets, max_rets, out_nrets, lv_nil());
	int64_t init = 1;
	if (argc >= 3 && args[2].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 2, "table.find", &init) != 0) return -1;
	}
	if (init < 1) init = 1;
	size_t n = tbl_len(t);
	for (int64_t i = init; i <= (int64_t)n; i++) {
		LVValue v = tbl_get_int(t, i);
		int eq = lv_raw_eq(&v, &args[1]);
		lv_free(&v);
		if (eq) return ret1(rets, max_rets, out_nrets, lv_num((double)i));
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_tbl_insert(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.insert", &t) != 0) return -1;
	if (t->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	size_t n = tbl_len(t);
	if (argc == 2) {
		if (tbl_set_int(vm, t, (int64_t)(n + 1), &args[1]) != 0) return -1;
	} else if (argc >= 3) {
		int64_t pos = 0;
		if (arg_i64(vm, args, argc, 1, "table.insert", &pos) != 0) return -1;
		if (pos < 1 || pos > (int64_t)(n + 1)) {
			vm_set_error(vm, "position out of bounds in table.insert");
			return -1;
		}
		for (int64_t i = (int64_t)n; i >= pos; i--) {
			LVValue v = tbl_get_int(t, i);
			int rc = tbl_set_int(vm, t, i + 1, &v);
			lv_free(&v);
			if (rc != 0) return -1;
		}
		if (tbl_set_int(vm, t, pos, &args[2]) != 0) return -1;
	} else {
		vm_set_error(vm, "wrong number of arguments to 'table.insert'");
		return -1;
	}
	*out_nrets = 0;
	return 0;
}

static int fn_tbl_remove(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.remove", &t) != 0) return -1;
	if (t->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	size_t n = tbl_len(t);
	if (n == 0) return ret1(rets, max_rets, out_nrets, lv_nil());
	int64_t pos = (int64_t)n;
	if (argc >= 2 && args[1].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 1, "table.remove", &pos) != 0) return -1;
	}
	if (pos < 1 || pos > (int64_t)n) return ret1(rets, max_rets, out_nrets, lv_nil());
	LVValue removed = tbl_get_int(t, pos);
	for (int64_t i = pos; i < (int64_t)n; i++) {
		LVValue v = tbl_get_int(t, i + 1);
		int rc = tbl_set_int(vm, t, i, &v);
		lv_free(&v);
		if (rc != 0) {
			lv_free(&removed);
			return -1;
		}
	}
	LVValue nilv = lv_nil();
	(void)tbl_set_int(vm, t, (int64_t)n, &nilv);
	return ret1(rets, max_rets, out_nrets, removed);
}

static int fn_tbl_concat(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.concat", &t) != 0) return -1;
	const char *sep = "";
	size_t sep_len = 0;
	if (argc >= 2 && args[1].type != LV_NIL) {
		if (args[1].type != LV_STR) {
			vm_set_error(vm, "bad argument #2 to 'table.concat' (string expected)");
			return -1;
		}
		sep = args[1].u.str.ptr;
		sep_len = args[1].u.str.len;
	}
	int64_t i_start = 1;
	int64_t i_end = (int64_t)tbl_len(t);
	if (argc >= 3 && args[2].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 2, "table.concat", &i_start) != 0) return -1;
	}
	if (argc >= 4 && args[3].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 3, "table.concat", &i_end) != 0) return -1;
	}
	LuauStrBuf sb;
	luau_sb_init(&sb);
	for (int64_t i = i_start; i <= i_end; i++) {
		if (i > i_start && sep_len > 0) luau_sb_append_len(&sb, sep, sep_len);
		LVValue v = tbl_get_int(t, i);
		if (v.type == LV_STR) {
			luau_sb_append_len(&sb, v.u.str.ptr, v.u.str.len);
		} else if (v.type == LV_NUM) {
			char nbuf[64];
			lv_to_cstr(&v, nbuf, sizeof(nbuf));
			luau_sb_append(&sb, nbuf);
		} else {
			lv_free(&v);
			luau_sb_free(&sb);
			vm_set_error(vm, "invalid value at index %lld in 'table.concat'", (long long)i);
			return -1;
		}
		lv_free(&v);
	}
	LVValue out = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_tbl_move(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *a1 = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.move", &a1) != 0) return -1;
	int64_t f = 0, e = 0, dst = 0;
	if (arg_i64(vm, args, argc, 1, "table.move", &f) != 0) return -1;
	if (arg_i64(vm, args, argc, 2, "table.move", &e) != 0) return -1;
	if (arg_i64(vm, args, argc, 3, "table.move", &dst) != 0) return -1;
	LVTable *a2 = a1;
	if (argc >= 5 && args[4].type != LV_NIL) {
		if (arg_tbl(vm, args, argc, 4, "table.move", &a2) != 0) return -1;
	}
	if (a2->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	if (e >= f) {
		int64_t n = e - f + 1;
		if (dst > f && a1 == a2) {
			for (int64_t i = n - 1; i >= 0; i--) {
				if (vm->steps_used >= vm->step_limit) {
					vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
					return -1;
				}
				vm->steps_used++;
				LVValue v = tbl_get_int(a1, f + i);
				int rc = tbl_set_int(vm, a2, dst + i, &v);
				lv_free(&v);
				if (rc != 0) return -1;
			}
		} else {
			for (int64_t i = 0; i < n; i++) {
				if (vm->steps_used >= vm->step_limit) {
					vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
					return -1;
				}
				vm->steps_used++;
				LVValue v = tbl_get_int(a1, f + i);
				int rc = tbl_set_int(vm, a2, dst + i, &v);
				lv_free(&v);
				if (rc != 0) return -1;
			}
		}
	}
	return ret1(rets, max_rets, out_nrets, lv_table(a2));
}

static int fn_tbl_pack(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	for (int i = 0; i < argc; i++) {
		if (tbl_set_int(vm, t, (int64_t)(i + 1), &args[i]) != 0) return -1;
	}
	LVValue nv = lv_num((double)argc);
	(void)tbl_set_str(vm, t, "n", &nv);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_tbl_unpack(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.unpack", &t) != 0) return -1;
	int64_t i_start = 1;
	int64_t i_end = (int64_t)tbl_len(t);
	if (argc >= 2 && args[1].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 1, "table.unpack", &i_start) != 0) return -1;
	}
	if (argc >= 3 && args[2].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 2, "table.unpack", &i_end) != 0) return -1;
	}
	int n = 0;
	for (int64_t i = i_start; i <= i_end && n < max_rets; i++) {
		rets[n++] = tbl_get_int(t, i);
	}
	*out_nrets = n;
	return 0;
}

static int lv_lt(const LVValue *a, const LVValue *b, int *out);

static int fn_tbl_sort(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.sort", &t) != 0) return -1;
	if (t->frozen) {
		vm_set_error(vm, "attempt to modify a readonly table");
		return -1;
	}
	int has_comp = (argc >= 2 && args[1].type != LV_NIL);
	size_t n = tbl_len(t);
	if (n <= 1) {
		*out_nrets = 0;
		return 0;
	}
	LVValue *arr = (LVValue *)malloc(n * sizeof(LVValue));
	if (!arr) {
		vm_set_error(vm, "out of memory sorting table");
		return -1;
	}
	for (size_t i = 0; i < n; i++) arr[i] = tbl_get_int(t, (int64_t)(i + 1));

	/* Insertion sort (stable, O(n^2) bounded by VM step_limit). */
	int err = 0;
	for (size_t i = 1; i < n && !err; i++) {
		LVValue key = arr[i];
		size_t j = i;
		while (j > 0) {
			if (vm->steps_used >= vm->step_limit) {
				vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
				err = 1;
				break;
			}
			vm->steps_used++;
			int less = 0;
			if (has_comp) {
				LVValue cargs[2] = {key, arr[j - 1]};
				LVValue cret = lv_nil();
				int cnr = 0;
				if (call_value(vm, &args[1], cargs, 2, &cret, 1, &cnr, 1) != 0) {
					err = 1;
					break;
				}
				less = (cnr > 0 && lv_truthy(&cret));
				lv_free(&cret);
			} else {
				if (lv_lt(&key, &arr[j - 1], &less) != 0) {
					vm_set_error(vm, "attempt to compare incompatible types in table.sort");
					err = 1;
					break;
				}
			}
			if (!less) break;
			arr[j] = arr[j - 1];
			j--;
		}
		arr[j] = key;
	}
	if (!err) {
		for (size_t i = 0; i < n; i++) (void)tbl_set_int(vm, t, (int64_t)(i + 1), &arr[i]);
	}
	for (size_t i = 0; i < n; i++) lv_free(&arr[i]);
	free(arr);
	*out_nrets = 0;
	return err ? -1 : 0;
}

static int fn_tbl_foreach(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.foreach", &t) != 0) return -1;
	if (argc < 2) return ret1(rets, max_rets, out_nrets, lv_nil());
	for (size_t i = 0; i < t->count; i++) {
		LVValue cargs[2] = {lv_dup(&t->entries[i].key), lv_dup(&t->entries[i].val)};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &args[1], cargs, 2, &cret, 1, &cnr, 1);
		lv_free(&cargs[0]);
		lv_free(&cargs[1]);
		if (rc != 0) return -1;
		if (cnr > 0 && cret.type != LV_NIL) return ret1(rets, max_rets, out_nrets, cret);
		lv_free(&cret);
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_tbl_foreachi(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	LVTable *t = NULL;
	if (arg_tbl(vm, args, argc, 0, "table.foreachi", &t) != 0) return -1;
	if (argc < 2) return ret1(rets, max_rets, out_nrets, lv_nil());
	size_t n = tbl_len(t);
	for (size_t i = 1; i <= n; i++) {
		LVValue cargs[2] = {lv_num((double)i), tbl_get_int(t, (int64_t)i)};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &args[1], cargs, 2, &cret, 1, &cnr, 1);
		lv_free(&cargs[1]);
		if (rc != 0) return -1;
		if (cnr > 0 && cret.type != LV_NIL) return ret1(rets, max_rets, out_nrets, cret);
		lv_free(&cret);
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

/* ---- Luau 0.751 string stdlib ---- */

static int arg_str(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, const char **out_s,
                   size_t *out_len) {
	if (idx >= argc) {
		vm_set_error(vm, "bad argument #%d to '%s' (string expected)", idx + 1, fn);
		return -1;
	}
	if (args[idx].type == LV_STR) {
		*out_s = args[idx].u.str.ptr ? args[idx].u.str.ptr : "";
		*out_len = args[idx].u.str.len;
		return 0;
	}
	vm_set_error(vm, "bad argument #%d to '%s' (string expected)", idx + 1, fn);
	return -1;
}

static int64_t str_pos_rel(int64_t pos, size_t len) {
	if (pos >= 0) return pos;
	return (int64_t)len + pos + 1;
}

static int fn_str_len(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.len", &s, &slen) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num((double)slen));
}

static int fn_str_lower(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.lower", &s, &slen) != 0) return -1;
	LVValue out = lv_str_len(s, slen);
	for (size_t i = 0; i < out.u.str.len; i++) out.u.str.ptr[i] = (char)tolower((unsigned char)out.u.str.ptr[i]);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_upper(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.upper", &s, &slen) != 0) return -1;
	LVValue out = lv_str_len(s, slen);
	for (size_t i = 0; i < out.u.str.len; i++) out.u.str.ptr[i] = (char)toupper((unsigned char)out.u.str.ptr[i]);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_reverse(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.reverse", &s, &slen) != 0) return -1;
	LVValue out = lv_str_len(s, slen);
	for (size_t i = 0; i < out.u.str.len / 2; i++) {
		char tmp = out.u.str.ptr[i];
		out.u.str.ptr[i] = out.u.str.ptr[out.u.str.len - 1 - i];
		out.u.str.ptr[out.u.str.len - 1 - i] = tmp;
	}
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_sub(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.sub", &s, &slen) != 0) return -1;
	int64_t i_raw = 1, j_raw = -1;
	if (arg_i64(vm, args, argc, 1, "string.sub", &i_raw) != 0) return -1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "string.sub", &j_raw) != 0) return -1;
	int64_t i = str_pos_rel(i_raw, slen);
	int64_t j = str_pos_rel(j_raw, slen);
	if (i < 1) i = 1;
	if (j > (int64_t)slen) j = (int64_t)slen;
	if (i > j) return ret1(rets, max_rets, out_nrets, lv_str(""));
	return ret1(rets, max_rets, out_nrets, lv_str_len(s + (i - 1), (size_t)(j - i + 1)));
}

static int fn_str_byte(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.byte", &s, &slen) != 0) return -1;
	int64_t i_raw = 1;
	if (argc >= 2 && args[1].type != LV_NIL && arg_i64(vm, args, argc, 1, "string.byte", &i_raw) != 0) return -1;
	int64_t j_raw = i_raw;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "string.byte", &j_raw) != 0) return -1;
	int64_t i = str_pos_rel(i_raw, slen);
	int64_t j = str_pos_rel(j_raw, slen);
	if (i < 1) i = 1;
	if (j > (int64_t)slen) j = (int64_t)slen;
	int n = 0;
	for (int64_t k = i; k <= j && n < max_rets; k++) {
		rets[n++] = lv_num((double)(unsigned char)s[k - 1]);
	}
	*out_nrets = n;
	return 0;
}

static int fn_str_char(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	char *buf = (char *)malloc((size_t)argc + 1);
	if (!buf) {
		vm_set_error(vm, "out of memory in string.char");
		return -1;
	}
	for (int i = 0; i < argc; i++) {
		double d = 0.0;
		if (arg_num(vm, args, argc, i, "string.char", &d) != 0) {
			free(buf);
			return -1;
		}
		if (!isfinite(d) || d < 0.0 || d > 255.0) {
			free(buf);
			vm_set_error(vm, "bad argument #%d to 'string.char' (value out of range)", i + 1);
			return -1;
		}
		buf[i] = (char)(unsigned char)(int)d;
	}
	buf[argc] = '\0';
	LVValue out = lv_str_len(buf, (size_t)argc);
	free(buf);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_rep(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.rep", &s, &slen) != 0) return -1;
	double n_d = 0.0;
	if (arg_num(vm, args, argc, 1, "string.rep", &n_d) != 0) return -1;
	const char *sep = "";
	size_t sep_len = 0;
	if (argc >= 3 && args[2].type != LV_NIL && arg_str(vm, args, argc, 2, "string.rep", &sep, &sep_len) != 0) {
		return -1;
	}
	if (!isfinite(n_d) || n_d <= 0.0) return ret1(rets, max_rets, out_nrets, lv_str(""));
	uint64_t max_b = 16u * 1024u * 1024u;
	if (slen == 0 && sep_len == 0) return ret1(rets, max_rets, out_nrets, lv_str(""));
	if (n_d > (double)(max_b + 2u)) {
		vm_set_error(vm, "string.rep result exceeds size limit");
		return -1;
	}
	int64_t n = (int64_t)n_d;
	if (n <= 0) return ret1(rets, max_rets, out_nrets, lv_str(""));
	if (slen > 0 && (uint64_t)n > max_b / (uint64_t)slen) {
		vm_set_error(vm, "string.rep result exceeds size limit");
		return -1;
	}
	uint64_t total = (uint64_t)n * (uint64_t)slen;
	if (sep_len > 0 && n > 1 && (uint64_t)(n - 1) > (max_b - total) / (uint64_t)sep_len) {
		vm_set_error(vm, "string.rep result exceeds size limit");
		return -1;
	}
	LuauStrBuf sb;
	luau_sb_init(&sb);
	for (int64_t i = 0; i < n; i++) {
		if (i > 0 && sep_len > 0) luau_sb_append_len(&sb, sep, sep_len);
		if (slen > 0) luau_sb_append_len(&sb, s, slen);
	}
	LVValue out = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_split(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "string.split", &s, &slen) != 0) return -1;
	const char *sep = ",";
	size_t seplen = 1;
	if (argc >= 2 && args[1].type != LV_NIL && arg_str(vm, args, argc, 1, "string.split", &sep, &seplen) != 0) {
		return -1;
	}
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	int64_t idx = 1;
	if (seplen == 0) {
		for (size_t i = 0; i < slen; i++) {
			LVValue ch = lv_str_len(s + i, 1);
			(void)tbl_set_int(vm, t, idx++, &ch);
			lv_free(&ch);
		}
		return ret1(rets, max_rets, out_nrets, lv_table(t));
	}
	size_t pos = 0;
	while (pos <= slen) {
		size_t found = slen + 1;
		for (size_t i = pos; i + seplen <= slen; i++) {
			if (memcmp(s + i, sep, seplen) == 0) {
				found = i;
				break;
			}
		}
		if (found > slen) {
			LVValue part = lv_str_len(s + pos, slen - pos);
			(void)tbl_set_int(vm, t, idx++, &part);
			lv_free(&part);
			break;
		}
		LVValue part = lv_str_len(s + pos, found - pos);
		(void)tbl_set_int(vm, t, idx++, &part);
		lv_free(&part);
		pos = found + seplen;
	}
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int pat_match_class(unsigned char c, char cl) {
	int res = 0;
	switch (tolower((unsigned char)cl)) {
	case 'a':
		res = isalpha(c);
		break;
	case 'c':
		res = iscntrl(c);
		break;
	case 'd':
		res = isdigit(c);
		break;
	case 'g':
		res = isgraph(c);
		break;
	case 'l':
		res = islower(c);
		break;
	case 'p':
		res = ispunct(c);
		break;
	case 's':
		res = isspace(c);
		break;
	case 'u':
		res = isupper(c);
		break;
	case 'w':
		res = isalnum(c);
		break;
	case 'x':
		res = isxdigit(c);
		break;
	case 'z':
		res = (c == 0);
		break;
	default:
		return c == (unsigned char)cl;
	}
	return islower((unsigned char)cl) ? res : !res;
}

static int pat_single_match(unsigned char c, const char *p, const char *pend, size_t *out_plen) {
	if (p >= pend) return 0;
	if (*p == '.') {
		*out_plen = 1;
		return 1;
	}
	if (*p == '%' && p + 1 < pend) {
		*out_plen = 2;
		return pat_match_class(c, p[1]);
	}
	if (*p == '[') {
		const char *q = p + 1;
		int neg = 0;
		if (q < pend && *q == '^') {
			neg = 1;
			q++;
		}
		int hit = 0;
		while (q < pend && *q != ']') {
			if (*q == '%' && q + 1 < pend) {
				if (pat_match_class(c, q[1])) hit = 1;
				q += 2;
			} else if (q + 2 < pend && q[1] == '-' && q[2] != ']') {
				if (c >= (unsigned char)q[0] && c <= (unsigned char)q[2]) hit = 1;
				q += 3;
			} else {
				if (c == (unsigned char)*q) hit = 1;
				q++;
			}
		}
		if (q < pend && *q == ']') {
			*out_plen = (size_t)(q - p + 1);
			return neg ? !hit : hit;
		}
	}
	*out_plen = 1;
	return c == (unsigned char)*p;
}

#define LV_MAX_CAPTURES 16

typedef struct {
	const char *init[LV_MAX_CAPTURES];
	ptrdiff_t len[LV_MAX_CAPTURES]; /* -1 = unfinished */
	int level;
} PatCaps;

static const char *pat_match_here(const char *s, const char *send, const char *p, const char *pend, PatCaps *caps,
                                  int depth) {
	if (depth > 64) return NULL;
	while (p < pend) {
		if (*p == '(') {
			if (caps->level >= LV_MAX_CAPTURES) return NULL;
			int idx = caps->level++;
			caps->init[idx] = s;
			caps->len[idx] = -1;
			const char *r = pat_match_here(s, send, p + 1, pend, caps, depth + 1);
			if (r) return r;
			caps->level--;
			return NULL;
		}
		if (*p == ')') {
			int idx = -1;
			for (int k = caps->level - 1; k >= 0; k--) {
				if (caps->len[k] == -1) {
					idx = k;
					break;
				}
			}
			if (idx < 0) return NULL;
			caps->len[idx] = s - caps->init[idx];
			const char *r = pat_match_here(s, send, p + 1, pend, caps, depth + 1);
			if (r) return r;
			caps->len[idx] = -1;
			return NULL;
		}
		if (*p == '$' && p + 1 == pend) return (s == send) ? s : NULL;
		size_t clen = 0;
		if (*p == '%' && p + 1 < pend) {
			clen = 2;
		} else if (*p == '[') {
			const char *q = p + 1;
			if (q < pend && *q == '^') q++;
			while (q < pend && *q != ']') q += (*q == '%' && q + 1 < pend) ? 2 : 1;
			clen = (q < pend && *q == ']') ? (size_t)(q - p + 1) : 1;
		} else {
			clen = 1;
		}
		char quant = (p + clen < pend) ? p[clen] : '\0';
		if (quant == '*' || quant == '+' || quant == '?') {
			const char *pnext = p + clen + 1;
			if (quant == '?') {
				size_t tmp = 0;
				if (s < send && pat_single_match((unsigned char)*s, p, pend, &tmp)) {
					const char *r = pat_match_here(s + 1, send, pnext, pend, caps, depth + 1);
					if (r) return r;
				}
				return pat_match_here(s, send, pnext, pend, caps, depth + 1);
			}
			const char *cur = s;
			size_t tmp = 0;
			while (cur < send && pat_single_match((unsigned char)*cur, p, pend, &tmp)) cur++;
			const char *min_s = (quant == '+') ? (s + 1) : s;
			while (cur >= min_s) {
				const char *r = pat_match_here(cur, send, pnext, pend, caps, depth + 1);
				if (r) return r;
				if (cur == min_s) break;
				cur--;
			}
			return NULL;
		} else if (quant == '-') {
			const char *pnext = p + clen + 1;
			const char *cur = s;
			size_t tmp = 0;
			for (;;) {
				const char *r = pat_match_here(cur, send, pnext, pend, caps, depth + 1);
				if (r) return r;
				if (cur >= send || !pat_single_match((unsigned char)*cur, p, pend, &tmp)) return NULL;
				cur++;
			}
		} else {
			size_t tmp = 0;
			if (s >= send || !pat_single_match((unsigned char)*s, p, pend, &tmp)) return NULL;
			s++;
			p += clen;
		}
	}
	return s;
}

static int pat_search(const char *s, size_t slen, const char *pat, size_t plen, size_t start, int plain,
                      size_t *out_s, size_t *out_e, PatCaps *out_caps) {
	if (out_caps) out_caps->level = 0;
	if (plain) {
		if (plen == 0) {
			*out_s = start;
			*out_e = start;
			return 1;
		}
		for (size_t i = start; i + plen <= slen; i++) {
			if (memcmp(s + i, pat, plen) == 0) {
				*out_s = i;
				*out_e = i + plen;
				return 1;
			}
		}
		return 0;
	}
	int anchored = (plen > 0 && pat[0] == '^');
	const char *p = anchored ? pat + 1 : pat;
	const char *pend = pat + plen;
	const char *send = s + slen;
	PatCaps local_caps;
	PatCaps *caps = out_caps ? out_caps : &local_caps;
	for (size_t i = start; i <= slen; i++) {
		caps->level = 0;
		const char *endp = pat_match_here(s + i, send, p, pend, caps, 0);
		if (endp) {
			*out_s = i;
			*out_e = (size_t)(endp - s);
			return 1;
		}
		if (anchored) break;
	}
	return 0;
}

static int fn_str_find(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	const char *s = NULL, *pat = NULL;
	size_t slen = 0, plen = 0;
	if (arg_str(vm, args, argc, 0, "string.find", &s, &slen) != 0) return -1;
	if (arg_str(vm, args, argc, 1, "string.find", &pat, &plen) != 0) return -1;
	int64_t init_raw = 1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "string.find", &init_raw) != 0) return -1;
	int plain = (argc >= 4 && lv_truthy(&args[3]));
	int64_t init = str_pos_rel(init_raw, slen);
	if (init < 1) init = 1;
	if (init > (int64_t)slen + 1) return ret1(rets, max_rets, out_nrets, lv_nil());
	size_t ms = 0, me = 0;
	PatCaps caps;
	if (pat_search(s, slen, pat, plen, (size_t)(init - 1), plain, &ms, &me, &caps)) {
		int n = 0;
		if (n < max_rets) rets[n++] = lv_num((double)(ms + 1));
		if (n < max_rets) rets[n++] = lv_num((double)me);
		for (int c = 0; c < caps.level && n < max_rets; c++) {
			if (caps.len[c] >= 0) rets[n++] = lv_str_len(caps.init[c], (size_t)caps.len[c]);
		}
		*out_nrets = n;
		return 0;
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_str_match(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	const char *s = NULL, *pat = NULL;
	size_t slen = 0, plen = 0;
	if (arg_str(vm, args, argc, 0, "string.match", &s, &slen) != 0) return -1;
	if (arg_str(vm, args, argc, 1, "string.match", &pat, &plen) != 0) return -1;
	int64_t init_raw = 1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "string.match", &init_raw) != 0) return -1;
	int64_t init = str_pos_rel(init_raw, slen);
	if (init < 1) init = 1;
	if (init > (int64_t)slen + 1) return ret1(rets, max_rets, out_nrets, lv_nil());
	size_t ms = 0, me = 0;
	PatCaps caps;
	if (pat_search(s, slen, pat, plen, (size_t)(init - 1), 0, &ms, &me, &caps)) {
		if (caps.level > 0) {
			int n = 0;
			for (int c = 0; c < caps.level && n < max_rets; c++) {
				if (caps.len[c] >= 0) rets[n++] = lv_str_len(caps.init[c], (size_t)caps.len[c]);
			}
			*out_nrets = n;
			return 0;
		}
		return ret1(rets, max_rets, out_nrets, lv_str_len(s + ms, me - ms));
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_str_gsub(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	const char *s = NULL, *pat = NULL;
	size_t slen = 0, plen = 0;
	if (arg_str(vm, args, argc, 0, "string.gsub", &s, &slen) != 0) return -1;
	if (arg_str(vm, args, argc, 1, "string.gsub", &pat, &plen) != 0) return -1;
	if (argc < 3) {
		vm_set_error(vm, "bad argument #3 to 'string.gsub' (string/function/table expected)");
		return -1;
	}
	int64_t max_rep = (int64_t)slen + 1;
	if (argc >= 4 && args[3].type != LV_NIL) {
		if (arg_i64(vm, args, argc, 3, "string.gsub", &max_rep) != 0) return -1;
	}
	LuauStrBuf sb;
	luau_sb_init(&sb);
	int64_t count = 0;
	size_t pos = 0;
	int anchored = (plen > 0 && pat[0] == '^');
	while (pos <= slen && count < max_rep) {
		if (vm->steps_used >= vm->step_limit) {
			luau_sb_free(&sb);
			vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
			return -1;
		}
		vm->steps_used++;
		size_t ms = 0, me = 0;
		PatCaps caps;
		if (!pat_search(s, slen, pat, plen, pos, 0, &ms, &me, &caps)) break;
		if (ms > pos) luau_sb_append_len(&sb, s + pos, ms - pos);
		size_t mlen = me - ms;
		if (args[2].type == LV_STR) {
			const char *rep = args[2].u.str.ptr;
			size_t rlen = args[2].u.str.len;
			for (size_t ri = 0; ri < rlen; ri++) {
				if (rep[ri] == '%' && ri + 1 < rlen) {
					char nc = rep[++ri];
					if (nc == '%') {
						luau_sb_append_len(&sb, "%", 1);
					} else if (nc == '0') {
						luau_sb_append_len(&sb, s + ms, mlen);
					} else if (nc >= '1' && nc <= '9') {
						int ci = nc - '1';
						if (ci < caps.level && caps.len[ci] >= 0) {
							luau_sb_append_len(&sb, caps.init[ci], (size_t)caps.len[ci]);
						}
					} else {
						luau_sb_append_len(&sb, &nc, 1);
					}
				} else {
					luau_sb_append_len(&sb, &rep[ri], 1);
				}
			}
		} else if (args[2].type == LV_TABLE) {
			LVValue k = (caps.level > 0 && caps.len[0] >= 0) ? lv_str_len(caps.init[0], (size_t)caps.len[0])
			                                                 : lv_str_len(s + ms, mlen);
			LVValue rv = tbl_get_val(args[2].u.tbl, &k);
			lv_free(&k);
			if (rv.type == LV_STR)
				luau_sb_append_len(&sb, rv.u.str.ptr, rv.u.str.len);
			else
				luau_sb_append_len(&sb, s + ms, mlen);
			lv_free(&rv);
		} else if (args[2].type == LV_CFUNC || args[2].type == LV_CLOSURE) {
			LVValue cargs[LV_MAX_CAPTURES];
			int cargc = 0;
			if (caps.level > 0) {
				for (int c = 0; c < caps.level; c++) {
					cargs[cargc++] = (caps.len[c] >= 0) ? lv_str_len(caps.init[c], (size_t)caps.len[c]) : lv_str("");
				}
			} else {
				cargs[cargc++] = lv_str_len(s + ms, mlen);
			}
			LVValue cret = lv_nil();
			int cnr = 0;
			int rc = call_value(vm, &args[2], cargs, cargc, &cret, 1, &cnr, 1);
			for (int c = 0; c < cargc; c++) lv_free(&cargs[c]);
			if (rc != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			if (cnr > 0 && cret.type == LV_STR)
				luau_sb_append_len(&sb, cret.u.str.ptr, cret.u.str.len);
			else
				luau_sb_append_len(&sb, s + ms, mlen);
			lv_free(&cret);
		}
		count++;
		if (me > pos) {
			pos = me;
		} else {
			if (pos < slen) luau_sb_append_len(&sb, s + pos, 1);
			pos++;
		}
		if (anchored) break;
	}
	if (pos < slen) luau_sb_append_len(&sb, s + pos, slen - pos);
	LVValue out_s = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	int n = 0;
	if (n < max_rets)
		rets[n++] = out_s;
	else
		lv_free(&out_s);
	if (n < max_rets) rets[n++] = lv_num((double)count);
	*out_nrets = n;
	return 0;
}

static int fn_gmatch_iter(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	if (argc < 1 || args[0].type != LV_TABLE) return ret1(rets, max_rets, out_nrets, lv_nil());
	LVTable *st = args[0].u.tbl;
	LVValue vs = tbl_get_int(st, 1);
	LVValue vp = tbl_get_int(st, 2);
	LVValue vpos = tbl_get_int(st, 3);
	if (vs.type != LV_STR || vp.type != LV_STR || vpos.type != LV_NUM) {
		lv_free(&vs);
		lv_free(&vp);
		lv_free(&vpos);
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	size_t pos = (size_t)vpos.u.num;
	size_t slen = vs.u.str.len;
	if (pos > slen) {
		lv_free(&vs);
		lv_free(&vp);
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	size_t ms = 0, me = 0;
	PatCaps caps;
	if (!pat_search(vs.u.str.ptr, slen, vp.u.str.ptr, vp.u.str.len, pos, 0, &ms, &me, &caps)) {
		LVValue done_v = lv_num((double)(slen + 1));
		(void)tbl_set_int(vm, st, 3, &done_v);
		lv_free(&vs);
		lv_free(&vp);
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	size_t next_pos = (me > pos) ? me : (me + 1);
	LVValue np = lv_num((double)next_pos);
	(void)tbl_set_int(vm, st, 3, &np);
	int n = 0;
	if (caps.level > 0) {
		for (int c = 0; c < caps.level && n < max_rets; c++) {
			if (caps.len[c] >= 0) rets[n++] = lv_str_len(caps.init[c], (size_t)caps.len[c]);
		}
	} else if (n < max_rets) {
		rets[n++] = lv_str_len(vs.u.str.ptr + ms, me - ms);
	}
	lv_free(&vs);
	lv_free(&vp);
	*out_nrets = n;
	return 0;
}

static int fn_str_gmatch(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	const char *s = NULL, *pat = NULL;
	size_t slen = 0, plen = 0;
	if (arg_str(vm, args, argc, 0, "string.gmatch", &s, &slen) != 0) return -1;
	if (arg_str(vm, args, argc, 1, "string.gmatch", &pat, &plen) != 0) return -1;
	LVTable *st = tbl_new(vm);
	LVTable *mt = tbl_new(vm);
	if (!st || !mt) return -1;
	LVValue vs = lv_str_len(s, slen);
	LVValue vp = lv_str_len(pat, plen);
	LVValue vpos = lv_num(0.0);
	(void)tbl_set_int(vm, st, 1, &vs);
	(void)tbl_set_int(vm, st, 2, &vp);
	(void)tbl_set_int(vm, st, 3, &vpos);
	lv_free(&vs);
	lv_free(&vp);
	LVValue call_fn = lv_cfunc("gmatch_iter", fn_gmatch_iter);
	(void)tbl_set_str(vm, mt, "__call", &call_fn);
	st->metatable = mt;
	return ret1(rets, max_rets, out_nrets, lv_table(st));
}

static size_t pack_fixed_size(char opt) {
	switch (opt) {
	case 'b':
	case 'B':
	case 'x':
		return 1;
	case 'h':
	case 'H':
		return 2;
	case 'i':
	case 'I':
	case 'f':
		return 4;
	case 'l':
	case 'L':
	case 'j':
	case 'J':
	case 'T':
	case 'd':
	case 'n':
		return 8;
	default:
		return 0;
	}
}

static void pack_write_int(LuauStrBuf *sb, uint64_t val, size_t sz, int big_endian) {
	char tmp[8];
	for (size_t i = 0; i < sz; i++) {
		size_t shift = big_endian ? (sz - 1 - i) * 8 : i * 8;
		tmp[i] = (char)((val >> shift) & 0xFFu);
	}
	luau_sb_append_len(sb, tmp, sz);
}

static uint64_t pack_read_uint(const uint8_t *p, size_t sz, int big_endian) {
	uint64_t v = 0;
	for (size_t i = 0; i < sz; i++) {
		size_t shift = big_endian ? (sz - 1 - i) * 8 : i * 8;
		v |= ((uint64_t)p[i]) << shift;
	}
	return v;
}

#define LV_MAX_PACK_WIDTH (16u * 1024u * 1024u)

static int pack_parse_width(LuauVM *vm, const char *fmt, size_t flen, size_t *io_i, const char *fn, size_t *out_w) {
	size_t n = 0;
	while (*io_i + 1 < flen && isdigit((unsigned char)fmt[*io_i + 1])) {
		size_t d = (size_t)(fmt[++(*io_i)] - '0');
		if (n > (LV_MAX_PACK_WIDTH - d) / 10u) {
			vm_set_error(vm, "format width exceeds limit in %s", fn);
			return -1;
		}
		n = n * 10u + d;
	}
	*out_w = n;
	return 0;
}

static int fn_str_packsize(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	const char *fmt = NULL;
	size_t flen = 0;
	if (arg_str(vm, args, argc, 0, "string.packsize", &fmt, &flen) != 0) return -1;
	size_t total = 0;
	for (size_t i = 0; i < flen; i++) {
		char c = fmt[i];
		if (c == '<' || c == '>' || c == '=' || c == ' ') continue;
		if (c == 'c') {
			size_t n = 0;
			if (pack_parse_width(vm, fmt, flen, &i, "string.packsize", &n) != 0) return -1;
			if (n > LV_MAX_PACK_WIDTH - total) {
				vm_set_error(vm, "format result too large in string.packsize");
				return -1;
			}
			total += n;
		} else if (c == 's' || c == 'z') {
			vm_set_error(vm, "variable-length format in string.packsize");
			return -1;
		} else {
			size_t sz = pack_fixed_size(c);
			if (sz == 0) {
				vm_set_error(vm, "invalid format option '%c' in string.packsize", c);
				return -1;
			}
			total += sz;
		}
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)total));
}

static int fn_str_pack(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	const char *fmt = NULL;
	size_t flen = 0;
	if (arg_str(vm, args, argc, 0, "string.pack", &fmt, &flen) != 0) return -1;
	LuauStrBuf sb;
	luau_sb_init(&sb);
	int big_endian = 0;
	int argi = 1;
	for (size_t i = 0; i < flen; i++) {
		char c = fmt[i];
		if (c == '<' || c == '=') {
			big_endian = 0;
			continue;
		}
		if (c == '>') {
			big_endian = 1;
			continue;
		}
		if (c == ' ') continue;
		if (c == 'x') {
			char z = 0;
			luau_sb_append_len(&sb, &z, 1);
			continue;
		}
		if (c == 'b' || c == 'B' || c == 'h' || c == 'H' || c == 'i' || c == 'I' || c == 'l' || c == 'L') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.pack", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			pack_write_int(&sb, (uint64_t)(isfinite(d) ? (int64_t)d : 0), pack_fixed_size(c), big_endian);
		} else if (c == 'f' || c == 'd' || c == 'n') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.pack", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			if (c == 'f') {
				float f = (float)d;
				uint32_t u = 0;
				memcpy(&u, &f, 4);
				pack_write_int(&sb, (uint64_t)u, 4, big_endian);
			} else {
				uint64_t u = 0;
				memcpy(&u, &d, 8);
				pack_write_int(&sb, u, 8, big_endian);
			}
		} else if (c == 'z') {
			const char *s = NULL;
			size_t slen = 0;
			if (arg_str(vm, args, argc, argi++, "string.pack", &s, &slen) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			char z = 0;
			luau_sb_append_len(&sb, s, slen);
			luau_sb_append_len(&sb, &z, 1);
		} else if (c == 'c') {
			size_t n = 0;
			if (pack_parse_width(vm, fmt, flen, &i, "string.pack", &n) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			const char *s = NULL;
			size_t slen = 0;
			if (arg_str(vm, args, argc, argi++, "string.pack", &s, &slen) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			size_t copy = slen < n ? slen : n;
			if (copy > 0) luau_sb_append_len(&sb, s, copy);
			for (size_t p = copy; p < n; p++) {
				char z = 0;
				luau_sb_append_len(&sb, &z, 1);
			}
		}
	}
	LVValue out = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	return ret1(rets, max_rets, out_nrets, out);
}

static int fn_str_unpack(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	const char *fmt = NULL, *data = NULL;
	size_t flen = 0, dlen = 0;
	if (arg_str(vm, args, argc, 0, "string.unpack", &fmt, &flen) != 0) return -1;
	if (arg_str(vm, args, argc, 1, "string.unpack", &data, &dlen) != 0) return -1;
	int64_t pos_raw = 1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "string.unpack", &pos_raw) != 0) return -1;
	int64_t ipos = str_pos_rel(pos_raw, dlen);
	if (ipos < 1 || ipos > (int64_t)dlen + 1) {
		vm_set_error(vm, "initial position out of string in string.unpack");
		return -1;
	}
	size_t pos = (size_t)(ipos - 1);
	int big_endian = 0;
	int n = 0;
	for (size_t i = 0; i < flen; i++) {
		char c = fmt[i];
		if (c == '<' || c == '=') {
			big_endian = 0;
			continue;
		}
		if (c == '>') {
			big_endian = 1;
			continue;
		}
		if (c == ' ') continue;
		if (c == 'x') {
			if (pos + 1 > dlen) {
				vm_set_error(vm, "data string too short in string.unpack");
				return -1;
			}
			pos++;
			continue;
		}
		if (c == 'b' || c == 'B' || c == 'h' || c == 'H' || c == 'i' || c == 'I' || c == 'l' || c == 'L') {
			size_t sz = pack_fixed_size(c);
			if (sz > dlen - pos) {
				vm_set_error(vm, "data string too short in string.unpack");
				return -1;
			}
			uint64_t u = pack_read_uint((const uint8_t *)(data + pos), sz, big_endian);
			pos += sz;
			double val = (double)u;
			if (c == 'b')
				val = (double)(int8_t)u;
			else if (c == 'h')
				val = (double)(int16_t)u;
			else if (c == 'i')
				val = (double)(int32_t)u;
			else if (c == 'l')
				val = (double)(int64_t)u;
			if (n < max_rets) rets[n++] = lv_num(val);
		} else if (c == 'f' || c == 'd' || c == 'n') {
			size_t sz = (c == 'f') ? 4 : 8;
			if (sz > dlen - pos) {
				vm_set_error(vm, "data string too short in string.unpack");
				return -1;
			}
			uint64_t u = pack_read_uint((const uint8_t *)(data + pos), sz, big_endian);
			pos += sz;
			double val = 0.0;
			if (c == 'f') {
				uint32_t u32 = (uint32_t)u;
				float f = 0.0f;
				memcpy(&f, &u32, 4);
				val = (double)f;
			} else {
				memcpy(&val, &u, 8);
			}
			if (n < max_rets) rets[n++] = lv_num(val);
		} else if (c == 'z') {
			size_t start = pos;
			while (pos < dlen && data[pos] != '\0') pos++;
			if (pos >= dlen) {
				vm_set_error(vm, "unfinished string for format 'z'");
				return -1;
			}
			if (n < max_rets) rets[n++] = lv_str_len(data + start, pos - start);
			pos++;
		} else if (c == 'c') {
			size_t sz = 0;
			if (pack_parse_width(vm, fmt, flen, &i, "string.unpack", &sz) != 0) return -1;
			if (sz > dlen - pos) {
				vm_set_error(vm, "data string too short in string.unpack");
				return -1;
			}
			if (n < max_rets) rets[n++] = lv_str_len(data + pos, sz);
			pos += sz;
		}
	}
	if (n < max_rets) rets[n++] = lv_num((double)(pos + 1));
	*out_nrets = n;
	return 0;
}

static int fn_str_format(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	const char *fmt = NULL;
	size_t flen = 0;
	if (arg_str(vm, args, argc, 0, "string.format", &fmt, &flen) != 0) return -1;
	LuauStrBuf sb;
	luau_sb_init(&sb);
	int argi = 1;
	for (size_t i = 0; i < flen; i++) {
		if (fmt[i] != '%') {
			luau_sb_append_len(&sb, &fmt[i], 1);
			continue;
		}
		if (i + 1 < flen && fmt[i + 1] == '%') {
			luau_sb_append_len(&sb, "%", 1);
			i++;
			continue;
		}
		char spec[32];
		size_t sp = 0;
		spec[sp++] = '%';
		i++;
		while (i < flen && sp + 4 < sizeof(spec) &&
		       (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0' ||
		        (fmt[i] >= '0' && fmt[i] <= '9') || fmt[i] == '.')) {
			spec[sp++] = fmt[i++];
		}
		if (i >= flen) break;
		char conv = fmt[i];
		if (argi >= argc) {
			luau_sb_free(&sb);
			vm_set_error(vm, "missing argument #%d to 'string.format'", argi + 1);
			return -1;
		}
		char tmp[256];
		if (conv == 'd' || conv == 'i') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.format", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			spec[sp++] = 'l';
			spec[sp++] = 'l';
			spec[sp++] = conv;
			spec[sp] = '\0';
			snprintf(tmp, sizeof(tmp), spec, isfinite(d) ? (long long)d : 0LL);
			luau_sb_append(&sb, tmp);
		} else if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.format", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			spec[sp++] = 'l';
			spec[sp++] = 'l';
			spec[sp++] = conv;
			spec[sp] = '\0';
			snprintf(tmp, sizeof(tmp), spec, (unsigned long long)(isfinite(d) ? (int64_t)d : 0));
			luau_sb_append(&sb, tmp);
		} else if (conv == 'f' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.format", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			spec[sp++] = conv;
			spec[sp] = '\0';
			snprintf(tmp, sizeof(tmp), spec, d);
			luau_sb_append(&sb, tmp);
		} else if (conv == 'c') {
			double d = 0.0;
			if (arg_num(vm, args, argc, argi++, "string.format", &d) != 0) {
				luau_sb_free(&sb);
				return -1;
			}
			char ch = (char)(unsigned char)(isfinite(d) ? (int)d : 0);
			luau_sb_append_len(&sb, &ch, 1);
		} else if (conv == 's' || conv == '*') {
			LVValue *av = &args[argi++];
			LVValue str_v = lv_nil();
			if (av->type == LV_TABLE && av->u.tbl && av->u.tbl->metatable) {
				LVValue mm = tbl_get_str(av->u.tbl->metatable, "__tostring");
				if (mm.type != LV_NIL) {
					int nr = 0;
					int rc = call_value(vm, &mm, av, 1, &str_v, 1, &nr, 1);
					lv_free(&mm);
					if (rc != 0) {
						lv_free(&str_v);
						luau_sb_free(&sb);
						return -1;
					}
				}
			}
			if (str_v.type == LV_STR) {
				snprintf(tmp, sizeof(tmp), "%s", str_v.u.str.ptr ? str_v.u.str.ptr : "");
				lv_free(&str_v);
			} else {
				lv_free(&str_v);
				lv_to_cstr(av, tmp, sizeof(tmp));
			}
			spec[sp++] = 's';
			spec[sp] = '\0';
			char fbuf[512];
			snprintf(fbuf, sizeof(fbuf), spec, tmp);
			luau_sb_append(&sb, fbuf);
		} else if (conv == 'q') {
			LVValue *av = &args[argi++];
			if (av->type == LV_NIL || av->type == LV_BOOL || av->type == LV_NUM) {
				lv_to_cstr(av, tmp, sizeof(tmp));
				luau_sb_append(&sb, tmp);
			} else if (av->type == LV_STR) {
				luau_sb_append_len(&sb, "\"", 1);
				for (size_t si = 0; si < av->u.str.len; si++) {
					unsigned char ch = (unsigned char)av->u.str.ptr[si];
					if (ch == '"' || ch == '\\') {
						char esc[2] = {'\\', (char)ch};
						luau_sb_append_len(&sb, esc, 2);
					} else if (ch == '\n') {
						luau_sb_append_len(&sb, "\\n", 2);
					} else if (ch == '\r') {
						luau_sb_append_len(&sb, "\\r", 2);
					} else if (ch == '\0') {
						luau_sb_append_len(&sb, "\\0", 2);
					} else {
						char c1 = (char)ch;
						luau_sb_append_len(&sb, &c1, 1);
					}
				}
				luau_sb_append_len(&sb, "\"", 1);
			} else {
				luau_sb_free(&sb);
				vm_set_error(vm, "bad argument #%d to 'string.format' (no specifier for value)", argi);
				return -1;
			}
		} else {
			luau_sb_append_len(&sb, &conv, 1);
		}
	}
	LVValue out = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	return ret1(rets, max_rets, out_nrets, out);
}

/* ---- Luau 0.751 utf8 stdlib ---- */

static int fn_utf8_char(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	LuauStrBuf sb;
	luau_sb_init(&sb);
	for (int i = 0; i < argc; i++) {
		int64_t cp = 0;
		if (arg_i64(vm, args, argc, i, "utf8.char", &cp) != 0) {
			luau_sb_free(&sb);
			return -1;
		}
		if (cp < 0 || cp > 0x10FFFF) {
			luau_sb_free(&sb);
			vm_set_error(vm, "utf8.char codepoint out of range");
			return -1;
		}
		char b[4];
		size_t n = 0;
		if (cp < 0x80) {
			b[n++] = (char)cp;
		} else if (cp < 0x800) {
			b[n++] = (char)(0xC0 | (cp >> 6));
			b[n++] = (char)(0x80 | (cp & 0x3F));
		} else if (cp < 0x10000) {
			b[n++] = (char)(0xE0 | (cp >> 12));
			b[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			b[n++] = (char)(0x80 | (cp & 0x3F));
		} else {
			b[n++] = (char)(0xF0 | (cp >> 18));
			b[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
			b[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			b[n++] = (char)(0x80 | (cp & 0x3F));
		}
		luau_sb_append_len(&sb, b, n);
	}
	LVValue out = lv_str_len(sb.data ? sb.data : "", sb.len);
	luau_sb_free(&sb);
	return ret1(rets, max_rets, out_nrets, out);
}

static size_t utf8_decode_one(const unsigned char *s, size_t len, uint32_t *out_cp) {
	if (len == 0) return 0;
	unsigned char c0 = s[0];
	if (c0 < 0x80) {
		*out_cp = c0;
		return 1;
	}
	if ((c0 & 0xE0) == 0xC0 && len >= 2 && (s[1] & 0xC0) == 0x80) {
		uint32_t cp = ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
		if (cp >= 0x80) {
			*out_cp = cp;
			return 2;
		}
	} else if ((c0 & 0xF0) == 0xE0 && len >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
		uint32_t cp = ((uint32_t)(c0 & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
		if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
			*out_cp = cp;
			return 3;
		}
	} else if ((c0 & 0xF8) == 0xF0 && len >= 4 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
	           (s[3] & 0xC0) == 0x80) {
		uint32_t cp = ((uint32_t)(c0 & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
		              ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
		if (cp >= 0x10000 && cp <= 0x10FFFF) {
			*out_cp = cp;
			return 4;
		}
	}
	return 0;
}

static int fn_utf8_len(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "utf8.len", &s, &slen) != 0) return -1;
	size_t pos = 0, cnt = 0;
	while (pos < slen) {
		uint32_t cp = 0;
		size_t step = utf8_decode_one((const unsigned char *)(s + pos), slen - pos, &cp);
		if (step == 0) {
			int n = 0;
			if (n < max_rets) rets[n++] = lv_nil();
			if (n < max_rets) rets[n++] = lv_num((double)(pos + 1));
			*out_nrets = n;
			return 0;
		}
		pos += step;
		cnt++;
	}
	return ret1(rets, max_rets, out_nrets, lv_num((double)cnt));
}

static int fn_utf8_codepoint(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "utf8.codepoint", &s, &slen) != 0) return -1;
	int64_t i_raw = 1;
	if (argc >= 2 && args[1].type != LV_NIL && arg_i64(vm, args, argc, 1, "utf8.codepoint", &i_raw) != 0) return -1;
	int64_t j_raw = i_raw;
	if (argc >= 3 && args[2].type != LV_NIL && arg_i64(vm, args, argc, 2, "utf8.codepoint", &j_raw) != 0) return -1;
	int64_t i = str_pos_rel(i_raw, slen);
	int64_t j = str_pos_rel(j_raw, slen);
	if (i < 1) i = 1;
	if (j > (int64_t)slen) j = (int64_t)slen;
	int n = 0;
	size_t pos = (size_t)(i - 1);
	while ((int64_t)pos < j && n < max_rets) {
		uint32_t cp = 0;
		size_t step = utf8_decode_one((const unsigned char *)(s + pos), slen - pos, &cp);
		if (step == 0) {
			vm_set_error(vm, "invalid UTF-8 code");
			return -1;
		}
		rets[n++] = lv_num((double)cp);
		pos += step;
	}
	*out_nrets = n;
	return 0;
}

static int fn_utf8_offset(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "utf8.offset", &s, &slen) != 0) return -1;
	int64_t n = 0;
	if (arg_i64(vm, args, argc, 1, "utf8.offset", &n) != 0) return -1;
	int64_t i = (n >= 0) ? 1 : (int64_t)slen + 1;
	if (argc >= 3 && args[2].type != LV_NIL) {
		int64_t i_raw = i;
		if (arg_i64(vm, args, argc, 2, "utf8.offset", &i_raw) != 0) return -1;
		i = str_pos_rel(i_raw, slen);
	}
	if (i < 1 || i > (int64_t)slen + 1) return ret1(rets, max_rets, out_nrets, lv_nil());
	size_t pos = (size_t)(i - 1);
	if (n == 0) {
		while (pos > 0 && (((unsigned char)s[pos] & 0xC0) == 0x80)) pos--;
		return ret1(rets, max_rets, out_nrets, lv_num((double)(pos + 1)));
	}
	if (n > 0) {
		n--;
		while (n > 0 && pos < slen) {
			pos++;
			while (pos < slen && (((unsigned char)s[pos] & 0xC0) == 0x80)) pos++;
			n--;
		}
		if (n != 0) return ret1(rets, max_rets, out_nrets, lv_nil());
		return ret1(rets, max_rets, out_nrets, lv_num((double)(pos + 1)));
	}
	while (n < 0 && pos > 0) {
		pos--;
		while (pos > 0 && (((unsigned char)s[pos] & 0xC0) == 0x80)) pos--;
		n++;
	}
	if (n != 0) return ret1(rets, max_rets, out_nrets, lv_nil());
	return ret1(rets, max_rets, out_nrets, lv_num((double)(pos + 1)));
}

static int fn_utf8_codes_iter(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_STR || args[1].type != LV_NUM) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	const char *s = args[0].u.str.ptr;
	size_t slen = args[0].u.str.len;
	int64_t prev = (int64_t)args[1].u.num;
	size_t pos = 0;
	if (prev == 0) {
		pos = 0;
	} else {
		pos = (size_t)(prev - 1);
		if (pos >= slen) return ret1(rets, max_rets, out_nrets, lv_nil());
		uint32_t dummy = 0;
		size_t step = utf8_decode_one((const unsigned char *)(s + pos), slen - pos, &dummy);
		if (step == 0) {
			vm_set_error(vm, "invalid UTF-8 code");
			return -1;
		}
		pos += step;
	}
	if (pos >= slen) return ret1(rets, max_rets, out_nrets, lv_nil());
	uint32_t cp = 0;
	size_t step = utf8_decode_one((const unsigned char *)(s + pos), slen - pos, &cp);
	if (step == 0) {
		vm_set_error(vm, "invalid UTF-8 code");
		return -1;
	}
	int n = 0;
	if (n < max_rets) rets[n++] = lv_num((double)(pos + 1));
	if (n < max_rets) rets[n++] = lv_num((double)cp);
	*out_nrets = n;
	return 0;
}

static int fn_utf8_codes(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "utf8.codes", &s, &slen) != 0) return -1;
	int n = 0;
	if (n < max_rets) rets[n++] = lv_cfunc("utf8.codes_iter", fn_utf8_codes_iter);
	if (n < max_rets) rets[n++] = lv_str_len(s, slen);
	if (n < max_rets) rets[n++] = lv_num(0.0);
	*out_nrets = n;
	return 0;
}

/* ---- Luau 0.751 task stdlib ---- */

static int fn_task_spawn(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	if (argc < 1) {
		vm_set_error(vm, "bad argument #1 to 'task.spawn' (function expected)");
		return -1;
	}
	LVValue dummy[4];
	int nr = 0;
	if (call_value(vm, &args[0], args + 1, argc - 1, dummy, 4, &nr, 1) != 0) return -1;
	for (int i = 0; i < nr; i++) lv_free(&dummy[i]);
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_task_delay(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	if (argc < 2) {
		vm_set_error(vm, "bad argument #2 to 'task.delay' (function expected)");
		return -1;
	}
	LVValue dummy[4];
	int nr = 0;
	if (call_value(vm, &args[1], args + 2, argc - 2, dummy, 4, &nr, 1) != 0) return -1;
	for (int i = 0; i < nr; i++) lv_free(&dummy[i]);
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_task_wait(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)vm;
	(void)self;
	double dt = 1.0 / 60.0;
	if (argc >= 1 && args[0].type == LV_NUM && args[0].u.num > 0.0) dt = args[0].u.num;
	return ret1(rets, max_rets, out_nrets, lv_num(dt));
}

static int fn_task_noop(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)vm;
	(void)self;
	(void)args;
	(void)argc;
	(void)rets;
	(void)max_rets;
	*out_nrets = 0;
	return 0;
}

static void init_table_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	static const struct {
		const char *name;
		LVNativeFn fn;
	} fns[] = {
	    {"clear", fn_tbl_clear},   {"clone", fn_tbl_clone},       {"concat", fn_tbl_concat},
	    {"create", fn_tbl_create}, {"find", fn_tbl_find},         {"foreach", fn_tbl_foreach},
	    {"foreachi", fn_tbl_foreachi}, {"freeze", fn_tbl_freeze}, {"getn", fn_tbl_getn},
	    {"insert", fn_tbl_insert}, {"isfrozen", fn_tbl_isfrozen}, {"maxn", fn_tbl_maxn},
	    {"move", fn_tbl_move},     {"pack", fn_tbl_pack},         {"remove", fn_tbl_remove},
	    {"sort", fn_tbl_sort},     {"unpack", fn_tbl_unpack},
	};
	for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		v = lv_cfunc(fns[i].name, fns[i].fn);
		tbl_set_str(vm, t, fns[i].name, &v);
	}
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "table", &v);
	v = lv_cfunc("unpack", fn_tbl_unpack);
	tbl_set_str(vm, vm->globals, "unpack", &v);
}

static void init_string_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	static const struct {
		const char *name;
		LVNativeFn fn;
	} fns[] = {
	    {"byte", fn_str_byte},       {"char", fn_str_char},     {"find", fn_str_find},
	    {"format", fn_str_format},   {"gmatch", fn_str_gmatch}, {"gsub", fn_str_gsub},
	    {"len", fn_str_len},         {"lower", fn_str_lower},   {"match", fn_str_match},
	    {"pack", fn_str_pack},       {"packsize", fn_str_packsize}, {"rep", fn_str_rep},
	    {"reverse", fn_str_reverse}, {"split", fn_str_split},   {"sub", fn_str_sub},
	    {"unpack", fn_str_unpack},   {"upper", fn_str_upper},
	};
	for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
		v = lv_cfunc(fns[i].name, fns[i].fn);
		tbl_set_str(vm, t, fns[i].name, &v);
	}
	vm->string_lib = t;
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "string", &v);
}

static void init_utf8_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	v = lv_cfunc("char", fn_utf8_char);
	tbl_set_str(vm, t, "char", &v);
	v = lv_cfunc("codepoint", fn_utf8_codepoint);
	tbl_set_str(vm, t, "codepoint", &v);
	v = lv_cfunc("codes", fn_utf8_codes);
	tbl_set_str(vm, t, "codes", &v);
	v = lv_cfunc("len", fn_utf8_len);
	tbl_set_str(vm, t, "len", &v);
	v = lv_cfunc("offset", fn_utf8_offset);
	tbl_set_str(vm, t, "offset", &v);
	v = lv_str("[\\0-\\x7F\\xC2-\\xF4][\\x80-\\xBF]*");
	tbl_set_str(vm, t, "charpattern", &v);
	lv_free(&v);
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "utf8", &v);
}

static void init_task_lib(LuauVM *vm) {
	LVTable *t = tbl_new(vm);
	LVValue v;
	v = lv_cfunc("spawn", fn_task_spawn);
	tbl_set_str(vm, t, "spawn", &v);
	v = lv_cfunc("defer", fn_task_spawn);
	tbl_set_str(vm, t, "defer", &v);
	v = lv_cfunc("delay", fn_task_delay);
	tbl_set_str(vm, t, "delay", &v);
	v = lv_cfunc("wait", fn_task_wait);
	tbl_set_str(vm, t, "wait", &v);
	v = lv_cfunc("cancel", fn_task_noop);
	tbl_set_str(vm, t, "cancel", &v);
	v = lv_cfunc("synchronize", fn_task_noop);
	tbl_set_str(vm, t, "synchronize", &v);
	v = lv_cfunc("desynchronize", fn_task_noop);
	tbl_set_str(vm, t, "desynchronize", &v);
	v = lv_table(t);
	tbl_set_str(vm, vm->globals, "task", &v);
}

/* ---- Roblox Studio 0.751 Datatypes: Vector3, CFrame, Color3, UDim, UDim2 ---- */

static int arg_vec3(LuauVM *vm, const LVValue *args, int argc, int idx, const char *fn, double out[3]) {
	if (idx >= argc || args[idx].type != LV_VECTOR) {
		vm_set_error(vm, "bad argument #%d to '%s' (Vector3 expected)", idx + 1, fn);
		return -1;
	}
	out[0] = args[idx].u.vec.x;
	out[1] = args[idx].u.vec.y;
	out[2] = args[idx].u.vec.z;
	return 0;
}

static int fn_vec3_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)vm;
	(void)self;
	double x = 0.0, y = 0.0, z = 0.0;
	if (argc >= 1 && args[0].type != LV_NIL) (void)lv_to_number(&args[0], &x);
	if (argc >= 2 && args[1].type != LV_NIL) (void)lv_to_number(&args[1], &y);
	if (argc >= 3 && args[2].type != LV_NIL) (void)lv_to_number(&args[2], &z);
	return ret1(rets, max_rets, out_nrets, lv_vec(x, y, z));
}

static int fn_vec3_dot(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double a[3], b[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Dot", a) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "Vector3:Dot", b) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]));
}

static int fn_vec3_cross(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[3], b[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Cross", a) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "Vector3:Cross", b) != 0) return -1;
	return ret1(rets, max_rets, out_nrets,
	            lv_vec(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]));
}

static int fn_vec3_lerp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double a[3], b[3], t = 0.0;
	if (arg_vec3(vm, args, argc, 0, "Vector3:Lerp", a) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "Vector3:Lerp", b) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "Vector3:Lerp", &t) != 0) return -1;
	return ret1(rets, max_rets, out_nrets,
	            lv_vec(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t));
}

static int fn_vec3_fuzzyeq(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	double a[3], b[3], eps = 1e-5;
	if (arg_vec3(vm, args, argc, 0, "Vector3:FuzzyEq", a) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "Vector3:FuzzyEq", b) != 0) return -1;
	if (argc >= 3 && args[2].type != LV_NIL && arg_num(vm, args, argc, 2, "Vector3:FuzzyEq", &eps) != 0) return -1;
	int eq = fabs(a[0] - b[0]) <= eps && fabs(a[1] - b[1]) <= eps && fabs(a[2] - b[2]) <= eps;
	return ret1(rets, max_rets, out_nrets, lv_bool(eq));
}

static int fn_vec3_abs(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Abs", a) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_vec(fabs(a[0]), fabs(a[1]), fabs(a[2])));
}

static int fn_vec3_floor(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Floor", a) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_vec(floor(a[0]), floor(a[1]), floor(a[2])));
}

static int fn_vec3_ceil(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Ceil", a) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_vec(ceil(a[0]), ceil(a[1]), ceil(a[2])));
}

static int fn_vec3_min(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double r[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Min", r) != 0) return -1;
	for (int i = 1; i < argc; i++) {
		double b[3];
		if (arg_vec3(vm, args, argc, i, "Vector3:Min", b) != 0) return -1;
		if (b[0] < r[0]) r[0] = b[0];
		if (b[1] < r[1]) r[1] = b[1];
		if (b[2] < r[2]) r[2] = b[2];
	}
	return ret1(rets, max_rets, out_nrets, lv_vec(r[0], r[1], r[2]));
}

static int fn_vec3_max(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double r[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Max", r) != 0) return -1;
	for (int i = 1; i < argc; i++) {
		double b[3];
		if (arg_vec3(vm, args, argc, i, "Vector3:Max", b) != 0) return -1;
		if (b[0] > r[0]) r[0] = b[0];
		if (b[1] > r[1]) r[1] = b[1];
		if (b[2] > r[2]) r[2] = b[2];
	}
	return ret1(rets, max_rets, out_nrets, lv_vec(r[0], r[1], r[2]));
}

static int fn_vec3_angle(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[3], b[3];
	if (arg_vec3(vm, args, argc, 0, "Vector3:Angle", a) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "Vector3:Angle", b) != 0) return -1;
	double cx = a[1] * b[2] - a[2] * b[1];
	double cy = a[2] * b[0] - a[0] * b[2];
	double cz = a[0] * b[1] - a[1] * b[0];
	double sin_a = sqrt(cx * cx + cy * cy + cz * cz);
	double cos_a = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	double ang = atan2(sin_a, cos_a);
	if (argc >= 3 && args[2].type == LV_VECTOR) {
		double dot_ax = cx * args[2].u.vec.x + cy * args[2].u.vec.y + cz * args[2].u.vec.z;
		if (dot_ax < 0.0) ang = -ang;
	}
	return ret1(rets, max_rets, out_nrets, lv_num(ang));
}

/* ---- CFrame (12-component matrix stored in tagged LVTable) ---- */

static LVValue make_cframe(LuauVM *vm, const double m[12]) {
	LVTable *t = tbl_new(vm);
	if (!t) return lv_nil();
	t->type_name = "CFrame";
	t->metatable = vm->cframe_mt;
	for (int i = 0; i < 12; i++) {
		LVValue v = lv_num(m[i]);
		(void)tbl_set_int(vm, t, (int64_t)(i + 1), &v);
	}
	return lv_table(t);
}

static int read_cframe(const LVValue *v, double m[12]) {
	if (!v || v->type != LV_TABLE || !v->u.tbl || !v->u.tbl->type_name ||
	    strcmp(v->u.tbl->type_name, "CFrame") != 0) {
		return 0;
	}
	for (int i = 0; i < 12; i++) {
		LVValue c = tbl_get_int(v->u.tbl, (int64_t)(i + 1));
		m[i] = (c.type == LV_NUM) ? c.u.num : ((i == 3 || i == 7 || i == 11) ? 1.0 : 0.0);
		lv_free(&c);
	}
	return 1;
}

static void cframe_mul_mat(const double a[12], const double b[12], double out[12]) {
	out[0] = a[0] + a[3] * b[0] + a[4] * b[1] + a[5] * b[2];
	out[1] = a[1] + a[6] * b[0] + a[7] * b[1] + a[8] * b[2];
	out[2] = a[2] + a[9] * b[0] + a[10] * b[1] + a[11] * b[2];
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			out[3 + r * 3 + c] = a[3 + r * 3 + 0] * b[3 + 0 * 3 + c] + a[3 + r * 3 + 1] * b[3 + 1 * 3 + c] +
			                     a[3 + r * 3 + 2] * b[3 + 2 * 3 + c];
		}
	}
}

static void cframe_inv_mat(const double a[12], double out[12]) {
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) out[3 + r * 3 + c] = a[3 + c * 3 + r];
	}
	out[0] = -(out[3] * a[0] + out[4] * a[1] + out[5] * a[2]);
	out[1] = -(out[6] * a[0] + out[7] * a[1] + out[8] * a[2]);
	out[2] = -(out[9] * a[0] + out[10] * a[1] + out[11] * a[2]);
}

static int fn_cframe_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double m[12] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
	if (argc >= 1 && args[0].type == LV_VECTOR) {
		m[0] = args[0].u.vec.x;
		m[1] = args[0].u.vec.y;
		m[2] = args[0].u.vec.z;
		if (argc >= 2 && args[1].type == LV_VECTOR) {
			double lx = args[1].u.vec.x - m[0], ly = args[1].u.vec.y - m[1], lz = args[1].u.vec.z - m[2];
			double lm = sqrt(lx * lx + ly * ly + lz * lz);
			if (lm > 1e-12) {
				double zx = -lx / lm, zy = -ly / lm, zz = -lz / lm;
				double ux = 0.0, uy = 1.0, uz = 0.0;
				double rx = uy * zz - uz * zy, ry = uz * zx - ux * zz, rz = ux * zy - uy * zx;
				double rm = sqrt(rx * rx + ry * ry + rz * rz);
				if (rm > 1e-12) {
					rx /= rm;
					ry /= rm;
					rz /= rm;
					ux = zy * rz - zz * ry;
					uy = zz * rx - zx * rz;
					uz = zx * ry - zy * rx;
					m[3] = rx;
					m[4] = ux;
					m[5] = zx;
					m[6] = ry;
					m[7] = uy;
					m[8] = zy;
					m[9] = rz;
					m[10] = uz;
					m[11] = zz;
				}
			}
		}
	} else if (argc >= 12) {
		for (int i = 0; i < 12; i++) (void)lv_to_number(&args[i], &m[i]);
	} else if (argc >= 3) {
		(void)lv_to_number(&args[0], &m[0]);
		(void)lv_to_number(&args[1], &m[1]);
		(void)lv_to_number(&args[2], &m[2]);
	}
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, m));
}

static int fn_cframe_from_orientation(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                      int *out_nrets) {
	(void)self;
	double rx = 0.0, ry = 0.0, rz = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &rx);
	if (argc >= 2) (void)lv_to_number(&args[1], &ry);
	if (argc >= 3) (void)lv_to_number(&args[2], &rz);
	double cx = cos(rx), sx = sin(rx), cy = cos(ry), sy = sin(ry), cz = cos(rz), sz = sin(rz);
	/* YXZ rotation order: R = Ry * Rx * Rz */
	double m[12] = {
	    0,
	    0,
	    0,
	    cy * cz + sy * sx * sz,
	    -cy * sz + sy * sx * cz,
	    sy * cx,
	    cx * sz,
	    cx * cz,
	    -sx,
	    -sy * cz + cy * sx * sz,
	    sy * sz + cy * sx * cz,
	    cy * cx,
	};
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, m));
}

static int fn_cframe_from_matrix(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                 int *out_nrets) {
	(void)self;
	double pos[3] = {0, 0, 0}, vx[3] = {1, 0, 0}, vy[3] = {0, 1, 0}, vz[3] = {0, 0, 1};
	if (argc < 3 || arg_vec3(vm, args, argc, 0, "CFrame.fromMatrix", pos) != 0 ||
	    arg_vec3(vm, args, argc, 1, "CFrame.fromMatrix", vx) != 0 ||
	    arg_vec3(vm, args, argc, 2, "CFrame.fromMatrix", vy) != 0) {
		return -1;
	}
	if (argc >= 4 && args[3].type == LV_VECTOR) {
		vz[0] = args[3].u.vec.x;
		vz[1] = args[3].u.vec.y;
		vz[2] = args[3].u.vec.z;
	} else {
		double cx = vx[1] * vy[2] - vx[2] * vy[1];
		double cy = vx[2] * vy[0] - vx[0] * vy[2];
		double cz = vx[0] * vy[1] - vx[1] * vy[0];
		double cm = sqrt(cx * cx + cy * cy + cz * cz);
		if (cm > 1e-12) {
			vz[0] = cx / cm;
			vz[1] = cy / cm;
			vz[2] = cz / cm;
		}
	}
	double m[12] = {pos[0], pos[1], pos[2], vx[0], vy[0], vz[0], vx[1], vy[1], vz[1], vx[2], vy[2], vz[2]};
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, m));
}

static int fn_cframe_angles(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	double rx = 0.0, ry = 0.0, rz = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &rx);
	if (argc >= 2) (void)lv_to_number(&args[1], &ry);
	if (argc >= 3) (void)lv_to_number(&args[2], &rz);
	double cx = cos(rx), sx = sin(rx), cy = cos(ry), sy = sin(ry), cz = cos(rz), sz = sin(rz);
	double m[12] = {
	    0,
	    0,
	    0,
	    cy * cz,
	    -cy * sz,
	    sy,
	    cx * sz + sx * sy * cz,
	    cx * cz - sx * sy * sz,
	    -sx * cy,
	    sx * sz - cx * sy * cz,
	    sx * cz + cx * sy * sz,
	    cx * cy,
	};
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, m));
}

static int fn_cframe_inverse(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	double a[12], inv[12];
	if (argc < 1 || !read_cframe(&args[0], a)) {
		vm_set_error(vm, "CFrame expected in CFrame:Inverse");
		return -1;
	}
	cframe_inv_mat(a, inv);
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, inv));
}

static int fn_cframe_getcomponents(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                   int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 1 || !read_cframe(&args[0], a)) {
		vm_set_error(vm, "CFrame expected in CFrame:GetComponents");
		return -1;
	}
	int n = 0;
	for (int i = 0; i < 12 && n < max_rets; i++) rets[n++] = lv_num(a[i]);
	*out_nrets = n;
	return 0;
}

static int fn_cframe_lerp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	double a[12], b[12], t = 0.0, r[12];
	if (argc < 3 || !read_cframe(&args[0], a) || !read_cframe(&args[1], b) ||
	    arg_num(vm, args, argc, 2, "CFrame:Lerp", &t) != 0) {
		return -1;
	}
	for (int i = 0; i < 12; i++) r[i] = a[i] + (b[i] - a[i]) * t;
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, r));
}

static int fn_cframe_mul(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 2 || !read_cframe(&args[0], a)) {
		vm_set_error(vm, "CFrame expected in __mul");
		return -1;
	}
	double b[12];
	if (read_cframe(&args[1], b)) {
		double r[12];
		cframe_mul_mat(a, b, r);
		return ret1(rets, max_rets, out_nrets, make_cframe(vm, r));
	}
	if (args[1].type == LV_VECTOR) {
		double vx = args[1].u.vec.x, vy = args[1].u.vec.y, vz = args[1].u.vec.z;
		return ret1(rets, max_rets, out_nrets,
		            lv_vec(a[0] + a[3] * vx + a[4] * vy + a[5] * vz, a[1] + a[6] * vx + a[7] * vy + a[8] * vz,
		                   a[2] + a[9] * vx + a[10] * vy + a[11] * vz));
	}
	vm_set_error(vm, "invalid operand for CFrame *");
	return -1;
}

static int fn_cframe_add(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 2 || !read_cframe(&args[0], a) || args[1].type != LV_VECTOR) {
		vm_set_error(vm, "CFrame + Vector3 expected");
		return -1;
	}
	a[0] += args[1].u.vec.x;
	a[1] += args[1].u.vec.y;
	a[2] += args[1].u.vec.z;
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, a));
}

static int fn_cframe_sub(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 2 || !read_cframe(&args[0], a) || args[1].type != LV_VECTOR) {
		vm_set_error(vm, "CFrame - Vector3 expected");
		return -1;
	}
	a[0] -= args[1].u.vec.x;
	a[1] -= args[1].u.vec.y;
	a[2] -= args[1].u.vec.z;
	return ret1(rets, max_rets, out_nrets, make_cframe(vm, a));
}

static int fn_cframe_eq(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)vm;
	(void)self;
	double a[12], b[12];
	if (argc < 2 || !read_cframe(&args[0], a) || !read_cframe(&args[1], b)) {
		return ret1(rets, max_rets, out_nrets, lv_bool(0));
	}
	for (int i = 0; i < 12; i++) {
		if (a[i] != b[i]) return ret1(rets, max_rets, out_nrets, lv_bool(0));
	}
	return ret1(rets, max_rets, out_nrets, lv_bool(1));
}

static int fn_cframe_to_object_space(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                     int *out_nrets) {
	(void)self;
	double a[12], inv[12];
	if (argc < 2 || !read_cframe(&args[0], a)) {
		vm_set_error(vm, "CFrame expected in CFrame:ToObjectSpace");
		return -1;
	}
	cframe_inv_mat(a, inv);
	double b[12];
	if (read_cframe(&args[1], b)) {
		double r[12];
		cframe_mul_mat(inv, b, r);
		return ret1(rets, max_rets, out_nrets, make_cframe(vm, r));
	}
	if (args[1].type == LV_VECTOR) {
		double vx = args[1].u.vec.x, vy = args[1].u.vec.y, vz = args[1].u.vec.z;
		return ret1(rets, max_rets, out_nrets,
		            lv_vec(inv[0] + inv[3] * vx + inv[4] * vy + inv[5] * vz,
		                   inv[1] + inv[6] * vx + inv[7] * vy + inv[8] * vz,
		                   inv[2] + inv[9] * vx + inv[10] * vy + inv[11] * vz));
	}
	vm_set_error(vm, "invalid operand for CFrame:ToObjectSpace");
	return -1;
}

static int fn_cframe_vec_to_world(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                  int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 2 || !read_cframe(&args[0], a) || args[1].type != LV_VECTOR) {
		vm_set_error(vm, "CFrame and Vector3 expected in VectorToWorldSpace");
		return -1;
	}
	double vx = args[1].u.vec.x, vy = args[1].u.vec.y, vz = args[1].u.vec.z;
	return ret1(rets, max_rets, out_nrets,
	            lv_vec(a[3] * vx + a[4] * vy + a[5] * vz, a[6] * vx + a[7] * vy + a[8] * vz,
	                   a[9] * vx + a[10] * vy + a[11] * vz));
}

static int fn_cframe_vec_to_object(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                   int *out_nrets) {
	(void)self;
	double a[12];
	if (argc < 2 || !read_cframe(&args[0], a) || args[1].type != LV_VECTOR) {
		vm_set_error(vm, "CFrame and Vector3 expected in VectorToObjectSpace");
		return -1;
	}
	double vx = args[1].u.vec.x, vy = args[1].u.vec.y, vz = args[1].u.vec.z;
	return ret1(rets, max_rets, out_nrets,
	            lv_vec(a[3] * vx + a[6] * vy + a[9] * vz, a[4] * vx + a[7] * vy + a[10] * vz,
	                   a[5] * vx + a[8] * vy + a[11] * vz));
}

static int fn_cframe_index(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	double m[12];
	if (argc < 2 || !read_cframe(&args[0], m) || args[1].type != LV_STR) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	const char *k = args[1].u.str.ptr;
	if (strcmp(k, "Position") == 0 || strcmp(k, "p") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_vec(m[0], m[1], m[2]));
	}
	if (strcmp(k, "X") == 0 || strcmp(k, "x") == 0) return ret1(rets, max_rets, out_nrets, lv_num(m[0]));
	if (strcmp(k, "Y") == 0 || strcmp(k, "y") == 0) return ret1(rets, max_rets, out_nrets, lv_num(m[1]));
	if (strcmp(k, "Z") == 0 || strcmp(k, "z") == 0) return ret1(rets, max_rets, out_nrets, lv_num(m[2]));
	if (strcmp(k, "RightVector") == 0) return ret1(rets, max_rets, out_nrets, lv_vec(m[3], m[6], m[9]));
	if (strcmp(k, "UpVector") == 0) return ret1(rets, max_rets, out_nrets, lv_vec(m[4], m[7], m[10]));
	if (strcmp(k, "LookVector") == 0) return ret1(rets, max_rets, out_nrets, lv_vec(-m[5], -m[8], -m[11]));
	if (strcmp(k, "Rotation") == 0) {
		double rot[12];
		memcpy(rot, m, sizeof(rot));
		rot[0] = rot[1] = rot[2] = 0.0;
		return ret1(rets, max_rets, out_nrets, make_cframe(vm, rot));
	}
	if (strcmp(k, "Inverse") == 0) return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:Inverse", fn_cframe_inverse));
	if (strcmp(k, "GetComponents") == 0)
		return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:GetComponents", fn_cframe_getcomponents));
	if (strcmp(k, "Lerp") == 0) return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:Lerp", fn_cframe_lerp));
	if (strcmp(k, "ToWorldSpace") == 0 || strcmp(k, "PointToWorldSpace") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:ToWorldSpace", fn_cframe_mul));
	}
	if (strcmp(k, "ToObjectSpace") == 0 || strcmp(k, "PointToObjectSpace") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:ToObjectSpace", fn_cframe_to_object_space));
	}
	if (strcmp(k, "VectorToWorldSpace") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:VectorToWorldSpace", fn_cframe_vec_to_world));
	}
	if (strcmp(k, "VectorToObjectSpace") == 0) {
		return ret1(rets, max_rets, out_nrets, lv_cfunc("CFrame:VectorToObjectSpace", fn_cframe_vec_to_object));
	}
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_cframe_tostring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)vm;
	(void)self;
	double m[12];
	if (argc < 1 || !read_cframe(&args[0], m)) return ret1(rets, max_rets, out_nrets, lv_str("CFrame"));
	char buf[256];
	snprintf(buf, sizeof(buf), "%.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g, %.6g", m[0], m[1],
	         m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
	return ret1(rets, max_rets, out_nrets, lv_str(buf));
}

/* ---- Color3 ---- */

static LVValue make_color3(LuauVM *vm, double r, double g, double b) {
	LVTable *t = tbl_new(vm);
	if (!t) return lv_nil();
	t->type_name = "Color3";
	t->metatable = vm->color3_mt;
	LVValue vr = lv_num(r), vg = lv_num(g), vb = lv_num(b);
	(void)tbl_set_str(vm, t, "R", &vr);
	(void)tbl_set_str(vm, t, "G", &vg);
	(void)tbl_set_str(vm, t, "B", &vb);
	return lv_table(t);
}

static int fn_color3_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double r = 0.0, g = 0.0, b = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &r);
	if (argc >= 2) (void)lv_to_number(&args[1], &g);
	if (argc >= 3) (void)lv_to_number(&args[2], &b);
	return ret1(rets, max_rets, out_nrets, make_color3(vm, r, g, b));
}

static int fn_color3_fromrgb(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	double r = 0.0, g = 0.0, b = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &r);
	if (argc >= 2) (void)lv_to_number(&args[1], &g);
	if (argc >= 3) (void)lv_to_number(&args[2], &b);
	return ret1(rets, max_rets, out_nrets, make_color3(vm, r / 255.0, g / 255.0, b / 255.0));
}

static int fn_color3_fromhsv(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	double h = 0.0, s = 0.0, v = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &h);
	if (argc >= 2) (void)lv_to_number(&args[1], &s);
	if (argc >= 3) (void)lv_to_number(&args[2], &v);
	double c = v * s;
	double hp = fmod(h * 6.0, 6.0);
	if (hp < 0.0) hp += 6.0;
	double x = c * (1.0 - fabs(fmod(hp, 2.0) - 1.0));
	double r = 0, g = 0, b = 0;
	if (hp < 1.0) {
		r = c;
		g = x;
	} else if (hp < 2.0) {
		r = x;
		g = c;
	} else if (hp < 3.0) {
		g = c;
		b = x;
	} else if (hp < 4.0) {
		g = x;
		b = c;
	} else if (hp < 5.0) {
		r = x;
		b = c;
	} else {
		r = c;
		b = x;
	}
	double m = v - c;
	return ret1(rets, max_rets, out_nrets, make_color3(vm, r + m, g + m, b + m));
}

static int fn_color3_fromhex(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	const char *s = NULL;
	size_t slen = 0;
	if (arg_str(vm, args, argc, 0, "Color3.fromHex", &s, &slen) != 0) return -1;
	if (slen > 0 && s[0] == '#') {
		s++;
		slen--;
	}
	unsigned long hex = strtoul(s, NULL, 16);
	double r = (double)((hex >> 16) & 0xFFu) / 255.0;
	double g = (double)((hex >> 8) & 0xFFu) / 255.0;
	double b = (double)(hex & 0xFFu) / 255.0;
	return ret1(rets, max_rets, out_nrets, make_color3(vm, r, g, b));
}

static int fn_color3_lerp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	LVTable *a = NULL, *b = NULL;
	double t = 0.0;
	if (arg_tbl(vm, args, argc, 0, "Color3:Lerp", &a) != 0) return -1;
	if (arg_tbl(vm, args, argc, 1, "Color3:Lerp", &b) != 0) return -1;
	if (arg_num(vm, args, argc, 2, "Color3:Lerp", &t) != 0) return -1;
	double r = tbl_get_num(a, "R", 0.0) + (tbl_get_num(b, "R", 0.0) - tbl_get_num(a, "R", 0.0)) * t;
	double g = tbl_get_num(a, "G", 0.0) + (tbl_get_num(b, "G", 0.0) - tbl_get_num(a, "G", 0.0)) * t;
	double bv = tbl_get_num(a, "B", 0.0) + (tbl_get_num(b, "B", 0.0) - tbl_get_num(a, "B", 0.0)) * t;
	return ret1(rets, max_rets, out_nrets, make_color3(vm, r, g, bv));
}

static int fn_color3_tohex(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	LVTable *a = NULL;
	if (arg_tbl(vm, args, argc, 0, "Color3:ToHex", &a) != 0) return -1;
	int ir = (int)round(tbl_get_num(a, "R", 0.0) * 255.0);
	int ig = (int)round(tbl_get_num(a, "G", 0.0) * 255.0);
	int ib = (int)round(tbl_get_num(a, "B", 0.0) * 255.0);
	if (ir < 0) ir = 0;
	if (ir > 255) ir = 255;
	if (ig < 0) ig = 0;
	if (ig > 255) ig = 255;
	if (ib < 0) ib = 0;
	if (ib > 255) ib = 255;
	char buf[16];
	snprintf(buf, sizeof(buf), "%02x%02x%02x", ir, ig, ib);
	return ret1(rets, max_rets, out_nrets, lv_str(buf));
}

static int fn_color3_eq(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE || args[1].type != LV_TABLE) {
		return ret1(rets, max_rets, out_nrets, lv_bool(0));
	}
	double ar = tbl_get_num(args[0].u.tbl, "R", 0.0);
	double ag = tbl_get_num(args[0].u.tbl, "G", 0.0);
	double ab = tbl_get_num(args[0].u.tbl, "B", 0.0);
	double br = tbl_get_num(args[1].u.tbl, "R", 0.0);
	double bg = tbl_get_num(args[1].u.tbl, "G", 0.0);
	double bb = tbl_get_num(args[1].u.tbl, "B", 0.0);
	return ret1(rets, max_rets, out_nrets, lv_bool(ar == br && ag == bg && ab == bb));
}

/* ---- UDim & UDim2 ---- */

static LVValue make_udim(LuauVM *vm, double scale, double offset) {
	LVTable *t = tbl_new(vm);
	if (!t) return lv_nil();
	t->type_name = "UDim";
	t->metatable = vm->udim_mt;
	LVValue vs = lv_num(scale), vo = lv_num(offset);
	(void)tbl_set_str(vm, t, "Scale", &vs);
	(void)tbl_set_str(vm, t, "Offset", &vo);
	return lv_table(t);
}

static LVValue make_udim2(LuauVM *vm, double xs, double xo, double ys, double yo) {
	LVTable *t = tbl_new(vm);
	if (!t) return lv_nil();
	t->type_name = "UDim2";
	t->metatable = vm->udim2_mt;
	LVValue ux = make_udim(vm, xs, xo);
	LVValue uy = make_udim(vm, ys, yo);
	(void)tbl_set_str(vm, t, "X", &ux);
	(void)tbl_set_str(vm, t, "Y", &uy);
	(void)tbl_set_str(vm, t, "Width", &ux);
	(void)tbl_set_str(vm, t, "Height", &uy);
	return lv_table(t);
}

static int fn_udim_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double s = 0.0, o = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &s);
	if (argc >= 2) (void)lv_to_number(&args[1], &o);
	return ret1(rets, max_rets, out_nrets, make_udim(vm, s, o));
}

static int fn_udim2_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	if (argc == 2 && args[0].type == LV_TABLE && args[1].type == LV_TABLE) {
		double xs = tbl_get_num(args[0].u.tbl, "Scale", 0.0);
		double xo = tbl_get_num(args[0].u.tbl, "Offset", 0.0);
		double ys = tbl_get_num(args[1].u.tbl, "Scale", 0.0);
		double yo = tbl_get_num(args[1].u.tbl, "Offset", 0.0);
		return ret1(rets, max_rets, out_nrets, make_udim2(vm, xs, xo, ys, yo));
	}
	double xs = 0.0, xo = 0.0, ys = 0.0, yo = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &xs);
	if (argc >= 2) (void)lv_to_number(&args[1], &xo);
	if (argc >= 3) (void)lv_to_number(&args[2], &ys);
	if (argc >= 4) (void)lv_to_number(&args[3], &yo);
	return ret1(rets, max_rets, out_nrets, make_udim2(vm, xs, xo, ys, yo));
}

static int fn_udim2_fromscale(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	double xs = 0.0, ys = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &xs);
	if (argc >= 2) (void)lv_to_number(&args[1], &ys);
	return ret1(rets, max_rets, out_nrets, make_udim2(vm, xs, 0.0, ys, 0.0));
}

static int fn_udim2_fromoffset(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                               int *out_nrets) {
	(void)self;
	double xo = 0.0, yo = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &xo);
	if (argc >= 2) (void)lv_to_number(&args[1], &yo);
	return ret1(rets, max_rets, out_nrets, make_udim2(vm, 0.0, xo, 0.0, yo));
}

static int fn_udim2_add(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE || args[1].type != LV_TABLE) {
		vm_set_error(vm, "UDim2 expected in __add");
		return -1;
	}
	LVValue ax = tbl_get_str(args[0].u.tbl, "X"), ay = tbl_get_str(args[0].u.tbl, "Y");
	LVValue bx = tbl_get_str(args[1].u.tbl, "X"), by = tbl_get_str(args[1].u.tbl, "Y");
	if (ax.type != LV_TABLE || ay.type != LV_TABLE || bx.type != LV_TABLE || by.type != LV_TABLE) {
		lv_free(&ax);
		lv_free(&ay);
		lv_free(&bx);
		lv_free(&by);
		vm_set_error(vm, "UDim2 expected in __add");
		return -1;
	}
	double xs = tbl_get_num(ax.u.tbl, "Scale", 0.0) + tbl_get_num(bx.u.tbl, "Scale", 0.0);
	double xo = tbl_get_num(ax.u.tbl, "Offset", 0.0) + tbl_get_num(bx.u.tbl, "Offset", 0.0);
	double ys = tbl_get_num(ay.u.tbl, "Scale", 0.0) + tbl_get_num(by.u.tbl, "Scale", 0.0);
	double yo = tbl_get_num(ay.u.tbl, "Offset", 0.0) + tbl_get_num(by.u.tbl, "Offset", 0.0);
	return ret1(rets, max_rets, out_nrets, make_udim2(vm, xs, xo, ys, yo));
}

static int fn_udim2_sub(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE || args[1].type != LV_TABLE) {
		vm_set_error(vm, "UDim2 expected in __sub");
		return -1;
	}
	LVValue ax = tbl_get_str(args[0].u.tbl, "X"), ay = tbl_get_str(args[0].u.tbl, "Y");
	LVValue bx = tbl_get_str(args[1].u.tbl, "X"), by = tbl_get_str(args[1].u.tbl, "Y");
	if (ax.type != LV_TABLE || ay.type != LV_TABLE || bx.type != LV_TABLE || by.type != LV_TABLE) {
		lv_free(&ax);
		lv_free(&ay);
		lv_free(&bx);
		lv_free(&by);
		vm_set_error(vm, "UDim2 expected in __sub");
		return -1;
	}
	double xs = tbl_get_num(ax.u.tbl, "Scale", 0.0) - tbl_get_num(bx.u.tbl, "Scale", 0.0);
	double xo = tbl_get_num(ax.u.tbl, "Offset", 0.0) - tbl_get_num(bx.u.tbl, "Offset", 0.0);
	double ys = tbl_get_num(ay.u.tbl, "Scale", 0.0) - tbl_get_num(by.u.tbl, "Scale", 0.0);
	double yo = tbl_get_num(ay.u.tbl, "Offset", 0.0) - tbl_get_num(by.u.tbl, "Offset", 0.0);
	return ret1(rets, max_rets, out_nrets, make_udim2(vm, xs, xo, ys, yo));
}

static int fn_color3_tohsv(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                           int *out_nrets) {
	(void)self;
	LVTable *a = NULL;
	if (arg_tbl(vm, args, argc, 0, "Color3:ToHSV", &a) != 0) return -1;
	double r = tbl_get_num(a, "R", 0.0);
	double g = tbl_get_num(a, "G", 0.0);
	double b = tbl_get_num(a, "B", 0.0);
	double mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
	double mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
	double d = mx - mn;
	double h = 0.0;
	if (d > 1e-12) {
		if (mx == r)
			h = fmod((g - b) / d, 6.0);
		else if (mx == g)
			h = (b - r) / d + 2.0;
		else
			h = (r - g) / d + 4.0;
		h /= 6.0;
		if (h < 0.0) h += 1.0;
	}
	double s = (mx > 1e-12) ? (d / mx) : 0.0;
	int n = 0;
	if (n < max_rets) rets[n++] = lv_num(h);
	if (n < max_rets) rets[n++] = lv_num(s);
	if (n < max_rets) rets[n++] = lv_num(mx);
	*out_nrets = n;
	return 0;
}

static void init_roblox_datatypes(LuauVM *vm) {
	LVValue v;

	/* Vector3 methods table + global Vector3 */
	vm->vec3_methods = tbl_new(vm);
	v = lv_cfunc("Vector3:Dot", fn_vec3_dot);
	tbl_set_str(vm, vm->vec3_methods, "Dot", &v);
	v = lv_cfunc("Vector3:Cross", fn_vec3_cross);
	tbl_set_str(vm, vm->vec3_methods, "Cross", &v);
	v = lv_cfunc("Vector3:Lerp", fn_vec3_lerp);
	tbl_set_str(vm, vm->vec3_methods, "Lerp", &v);
	v = lv_cfunc("Vector3:FuzzyEq", fn_vec3_fuzzyeq);
	tbl_set_str(vm, vm->vec3_methods, "FuzzyEq", &v);
	v = lv_cfunc("Vector3:Abs", fn_vec3_abs);
	tbl_set_str(vm, vm->vec3_methods, "Abs", &v);
	v = lv_cfunc("Vector3:Floor", fn_vec3_floor);
	tbl_set_str(vm, vm->vec3_methods, "Floor", &v);
	v = lv_cfunc("Vector3:Ceil", fn_vec3_ceil);
	tbl_set_str(vm, vm->vec3_methods, "Ceil", &v);
	v = lv_cfunc("Vector3:Min", fn_vec3_min);
	tbl_set_str(vm, vm->vec3_methods, "Min", &v);
	v = lv_cfunc("Vector3:Max", fn_vec3_max);
	tbl_set_str(vm, vm->vec3_methods, "Max", &v);
	v = lv_cfunc("Vector3:Angle", fn_vec3_angle);
	tbl_set_str(vm, vm->vec3_methods, "Angle", &v);

	LVTable *v3 = tbl_new(vm);
	v = lv_cfunc("Vector3.new", fn_vec3_new);
	tbl_set_str(vm, v3, "new", &v);
	v = lv_vec(0, 0, 0);
	tbl_set_str(vm, v3, "zero", &v);
	v = lv_vec(1, 1, 1);
	tbl_set_str(vm, v3, "one", &v);
	v = lv_vec(1, 0, 0);
	tbl_set_str(vm, v3, "xAxis", &v);
	v = lv_vec(0, 1, 0);
	tbl_set_str(vm, v3, "yAxis", &v);
	v = lv_vec(0, 0, 1);
	tbl_set_str(vm, v3, "zAxis", &v);
	v = lv_table(v3);
	tbl_set_str(vm, vm->globals, "Vector3", &v);

	/* CFrame metatable + global CFrame */
	vm->cframe_mt = tbl_new(vm);
	v = lv_cfunc("CFrame.__index", fn_cframe_index);
	tbl_set_str(vm, vm->cframe_mt, "__index", &v);
	v = lv_cfunc("CFrame.__mul", fn_cframe_mul);
	tbl_set_str(vm, vm->cframe_mt, "__mul", &v);
	v = lv_cfunc("CFrame.__add", fn_cframe_add);
	tbl_set_str(vm, vm->cframe_mt, "__add", &v);
	v = lv_cfunc("CFrame.__sub", fn_cframe_sub);
	tbl_set_str(vm, vm->cframe_mt, "__sub", &v);
	v = lv_cfunc("CFrame.__eq", fn_cframe_eq);
	tbl_set_str(vm, vm->cframe_mt, "__eq", &v);
	v = lv_cfunc("CFrame.__tostring", fn_cframe_tostring);
	tbl_set_str(vm, vm->cframe_mt, "__tostring", &v);

	LVTable *cf = tbl_new(vm);
	v = lv_cfunc("CFrame.new", fn_cframe_new);
	tbl_set_str(vm, cf, "new", &v);
	v = lv_cfunc("CFrame.Angles", fn_cframe_angles);
	tbl_set_str(vm, cf, "Angles", &v);
	tbl_set_str(vm, cf, "fromEulerAnglesXYZ", &v);
	v = lv_cfunc("CFrame.fromOrientation", fn_cframe_from_orientation);
	tbl_set_str(vm, cf, "fromOrientation", &v);
	tbl_set_str(vm, cf, "fromEulerAnglesYXZ", &v);
	v = lv_cfunc("CFrame.fromMatrix", fn_cframe_from_matrix);
	tbl_set_str(vm, cf, "fromMatrix", &v);
	v = lv_cfunc("CFrame.lookAt", fn_cframe_new);
	tbl_set_str(vm, cf, "lookAt", &v);
	double id_m[12] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
	v = make_cframe(vm, id_m);
	tbl_set_str(vm, cf, "identity", &v);
	v = lv_table(cf);
	tbl_set_str(vm, vm->globals, "CFrame", &v);

	/* Color3 metatable + global Color3 */
	LVTable *c3_idx = tbl_new(vm);
	v = lv_cfunc("Color3:Lerp", fn_color3_lerp);
	tbl_set_str(vm, c3_idx, "Lerp", &v);
	v = lv_cfunc("Color3:ToHex", fn_color3_tohex);
	tbl_set_str(vm, c3_idx, "ToHex", &v);
	v = lv_cfunc("Color3:ToHSV", fn_color3_tohsv);
	tbl_set_str(vm, c3_idx, "ToHSV", &v);
	vm->color3_mt = tbl_new(vm);
	v = lv_table(c3_idx);
	tbl_set_str(vm, vm->color3_mt, "__index", &v);
	v = lv_cfunc("Color3.__eq", fn_color3_eq);
	tbl_set_str(vm, vm->color3_mt, "__eq", &v);

	LVTable *c3 = tbl_new(vm);
	v = lv_cfunc("Color3.new", fn_color3_new);
	tbl_set_str(vm, c3, "new", &v);
	v = lv_cfunc("Color3.fromRGB", fn_color3_fromrgb);
	tbl_set_str(vm, c3, "fromRGB", &v);
	v = lv_cfunc("Color3.fromHSV", fn_color3_fromhsv);
	tbl_set_str(vm, c3, "fromHSV", &v);
	v = lv_cfunc("Color3.fromHex", fn_color3_fromhex);
	tbl_set_str(vm, c3, "fromHex", &v);
	v = lv_table(c3);
	tbl_set_str(vm, vm->globals, "Color3", &v);

	/* UDim & UDim2 */
	vm->udim_mt = tbl_new(vm);
	vm->udim2_mt = tbl_new(vm);
	v = lv_cfunc("UDim2.__add", fn_udim2_add);
	tbl_set_str(vm, vm->udim2_mt, "__add", &v);
	v = lv_cfunc("UDim2.__sub", fn_udim2_sub);
	tbl_set_str(vm, vm->udim2_mt, "__sub", &v);

	LVTable *ud = tbl_new(vm);
	v = lv_cfunc("UDim.new", fn_udim_new);
	tbl_set_str(vm, ud, "new", &v);
	v = lv_table(ud);
	tbl_set_str(vm, vm->globals, "UDim", &v);

	LVTable *ud2 = tbl_new(vm);
	v = lv_cfunc("UDim2.new", fn_udim2_new);
	tbl_set_str(vm, ud2, "new", &v);
	v = lv_cfunc("UDim2.fromScale", fn_udim2_fromscale);
	tbl_set_str(vm, ud2, "fromScale", &v);
	v = lv_cfunc("UDim2.fromOffset", fn_udim2_fromoffset);
	tbl_set_str(vm, ud2, "fromOffset", &v);
	v = lv_table(ud2);
	tbl_set_str(vm, vm->globals, "UDim2", &v);
}

/* ---- Vector2, BrickColor, NumberRange, Rect, and dynamic Enum ---- */

static LVValue make_vec2(LuauVM *vm, double x, double y) {
	LVTable *t = tbl_new(vm);
	if (!t) return lv_nil();
	t->type_name = "Vector2";
	t->metatable = vm->vec2_mt;
	LVValue vx = lv_num(x), vy = lv_num(y);
	(void)tbl_set_str(vm, t, "X", &vx);
	(void)tbl_set_str(vm, t, "Y", &vy);
	(void)tbl_set_str(vm, t, "x", &vx);
	(void)tbl_set_str(vm, t, "y", &vy);
	return lv_table(t);
}

static int read_vec2(const LVValue *v, double *ox, double *oy) {
	if (!v || v->type != LV_TABLE || !v->u.tbl || !v->u.tbl->type_name ||
	    strcmp(v->u.tbl->type_name, "Vector2") != 0) {
		return 0;
	}
	*ox = tbl_get_num(v->u.tbl, "X", 0.0);
	*oy = tbl_get_num(v->u.tbl, "Y", 0.0);
	return 1;
}

static int fn_vec2_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double x = 0.0, y = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &x);
	if (argc >= 2) (void)lv_to_number(&args[1], &y);
	return ret1(rets, max_rets, out_nrets, make_vec2(vm, x, y));
}

static int fn_vec2_dot(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double ax, ay, bx, by;
	if (argc < 2 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by)) {
		vm_set_error(vm, "Vector2 expected in Vector2:Dot");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, lv_num(ax * bx + ay * by));
}

static int fn_vec2_cross(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double ax, ay, bx, by;
	if (argc < 2 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by)) {
		vm_set_error(vm, "Vector2 expected in Vector2:Cross");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, lv_num(ax * by - ay * bx));
}

static int fn_vec2_lerp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double ax, ay, bx, by, t = 0.0;
	if (argc < 3 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by) ||
	    arg_num(vm, args, argc, 2, "Vector2:Lerp", &t) != 0) {
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, make_vec2(vm, ax + (bx - ax) * t, ay + (by - ay) * t));
}

static int fn_vec2_index(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                         int *out_nrets) {
	(void)self;
	double x, y;
	if (argc < 2 || !read_vec2(&args[0], &x, &y) || args[1].type != LV_STR) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	const char *k = args[1].u.str.ptr;
	if (strcmp(k, "Magnitude") == 0) return ret1(rets, max_rets, out_nrets, lv_num(sqrt(x * x + y * y)));
	if (strcmp(k, "Unit") == 0) {
		double m = sqrt(x * x + y * y);
		return ret1(rets, max_rets, out_nrets, m > 0.0 ? make_vec2(vm, x / m, y / m) : make_vec2(vm, 0, 0));
	}
	if (strcmp(k, "Dot") == 0) return ret1(rets, max_rets, out_nrets, lv_cfunc("Vector2:Dot", fn_vec2_dot));
	if (strcmp(k, "Cross") == 0) return ret1(rets, max_rets, out_nrets, lv_cfunc("Vector2:Cross", fn_vec2_cross));
	if (strcmp(k, "Lerp") == 0) return ret1(rets, max_rets, out_nrets, lv_cfunc("Vector2:Lerp", fn_vec2_lerp));
	return ret1(rets, max_rets, out_nrets, lv_nil());
}

static int fn_vec2_add(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double ax, ay, bx, by;
	if (argc < 2 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by)) {
		vm_set_error(vm, "Vector2 expected in __add");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, make_vec2(vm, ax + bx, ay + by));
}

static int fn_vec2_sub(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double ax, ay, bx, by;
	if (argc < 2 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by)) {
		vm_set_error(vm, "Vector2 expected in __sub");
		return -1;
	}
	return ret1(rets, max_rets, out_nrets, make_vec2(vm, ax - bx, ay - by));
}

static int fn_vec2_mul(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double ax, ay, bx, by, s = 0.0;
	if (argc >= 2 && read_vec2(&args[0], &ax, &ay)) {
		if (read_vec2(&args[1], &bx, &by)) return ret1(rets, max_rets, out_nrets, make_vec2(vm, ax * bx, ay * by));
		if (lv_to_number(&args[1], &s)) return ret1(rets, max_rets, out_nrets, make_vec2(vm, ax * s, ay * s));
	} else if (argc >= 2 && lv_to_number(&args[0], &s) && read_vec2(&args[1], &bx, &by)) {
		return ret1(rets, max_rets, out_nrets, make_vec2(vm, s * bx, s * by));
	}
	vm_set_error(vm, "invalid operand for Vector2 *");
	return -1;
}

static int fn_vec2_eq(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)vm;
	(void)self;
	double ax, ay, bx, by;
	if (argc < 2 || !read_vec2(&args[0], &ax, &ay) || !read_vec2(&args[1], &bx, &by)) {
		return ret1(rets, max_rets, out_nrets, lv_bool(0));
	}
	return ret1(rets, max_rets, out_nrets, lv_bool(ax == bx && ay == by));
}

static int fn_brickcolor_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	static const struct {
		int num;
		const char *name;
		int r, g, b;
	} pal[] = {
	    {1, "White", 242, 243, 243},         {21, "Bright red", 196, 40, 28},
	    {23, "Bright blue", 13, 105, 172},   {24, "Bright yellow", 245, 205, 48},
	    {26, "Black", 27, 42, 53},           {28, "Dark green", 40, 127, 71},
	    {37, "Bright green", 75, 151, 75},   {104, "Bright violet", 107, 50, 124},
	    {106, "Bright orange", 218, 133, 65}, {194, "Medium stone grey", 163, 162, 165},
	    {199, "Dark stone grey", 99, 95, 98}, {1003, "Really black", 17, 17, 17},
	    {1004, "Really red", 255, 0, 0},
	};
	int chosen = 9; /* Medium stone grey default */
	if (argc >= 1 && args[0].type == LV_STR) {
		for (size_t i = 0; i < sizeof(pal) / sizeof(pal[0]); i++) {
			if (strcmp(pal[i].name, args[0].u.str.ptr) == 0) {
				chosen = (int)i;
				break;
			}
		}
	} else if (argc >= 1 && args[0].type == LV_NUM) {
		int want = (int)args[0].u.num;
		for (size_t i = 0; i < sizeof(pal) / sizeof(pal[0]); i++) {
			if (pal[i].num == want) {
				chosen = (int)i;
				break;
			}
		}
	}
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	t->type_name = "BrickColor";
	LVValue vn = lv_str(pal[chosen].name);
	LVValue vnum = lv_num((double)pal[chosen].num);
	LVValue vcol = make_color3(vm, pal[chosen].r / 255.0, pal[chosen].g / 255.0, pal[chosen].b / 255.0);
	(void)tbl_set_str(vm, t, "Name", &vn);
	(void)tbl_set_str(vm, t, "Number", &vnum);
	(void)tbl_set_str(vm, t, "Color", &vcol);
	lv_free(&vn);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_numberrange_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	double mn = 0.0;
	if (arg_num(vm, args, argc, 0, "NumberRange.new", &mn) != 0) return -1;
	double mx = mn;
	if (argc >= 2 && args[1].type != LV_NIL && arg_num(vm, args, argc, 1, "NumberRange.new", &mx) != 0) return -1;
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	t->type_name = "NumberRange";
	LVValue vmn = lv_num(mn), vmx = lv_num(mx);
	(void)tbl_set_str(vm, t, "Min", &vmn);
	(void)tbl_set_str(vm, t, "Max", &vmx);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_rect_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
	if (argc == 2 && read_vec2(&args[0], &x0, &y0) && read_vec2(&args[1], &x1, &y1)) {
		/* ok */
	} else {
		if (argc >= 1) (void)lv_to_number(&args[0], &x0);
		if (argc >= 2) (void)lv_to_number(&args[1], &y0);
		if (argc >= 3) (void)lv_to_number(&args[2], &x1);
		if (argc >= 4) (void)lv_to_number(&args[3], &y1);
	}
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	t->type_name = "Rect";
	LVValue vmin = make_vec2(vm, x0, y0), vmax = make_vec2(vm, x1, y1);
	LVValue vw = lv_num(x1 - x0), vh = lv_num(y1 - y0);
	(void)tbl_set_str(vm, t, "Min", &vmin);
	(void)tbl_set_str(vm, t, "Max", &vmax);
	(void)tbl_set_str(vm, t, "Width", &vw);
	(void)tbl_set_str(vm, t, "Height", &vh);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_nskp_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double time = 0.0, value = 0.0, env = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &time);
	if (argc >= 2) (void)lv_to_number(&args[1], &value);
	if (argc >= 3) (void)lv_to_number(&args[2], &env);
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	t->type_name = "NumberSequenceKeypoint";
	LVValue vt = lv_num(time), vv = lv_num(value), ve = lv_num(env);
	(void)tbl_set_str(vm, t, "Time", &vt);
	(void)tbl_set_str(vm, t, "Value", &vv);
	(void)tbl_set_str(vm, t, "Envelope", &ve);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_ns_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	LVTable *t = tbl_new(vm);
	LVTable *kps = tbl_new(vm);
	if (!t || !kps) return -1;
	t->type_name = "NumberSequence";
	if (argc == 1 && args[0].type == LV_TABLE) {
		size_t n = tbl_len(args[0].u.tbl);
		for (size_t i = 1; i <= n; i++) {
			LVValue kp = tbl_get_int(args[0].u.tbl, (int64_t)i);
			(void)tbl_set_int(vm, kps, (int64_t)i, &kp);
			lv_free(&kp);
		}
	} else {
		double n0 = 0.0, n1 = 0.0;
		if (argc >= 1) (void)lv_to_number(&args[0], &n0);
		n1 = n0;
		if (argc >= 2) (void)lv_to_number(&args[1], &n1);
		LVValue k0_args[3] = {lv_num(0.0), lv_num(n0), lv_num(0.0)};
		LVValue k1_args[3] = {lv_num(1.0), lv_num(n1), lv_num(0.0)};
		LVValue kp0 = lv_nil(), kp1 = lv_nil();
		int nr = 0;
		(void)fn_nskp_new(vm, NULL, k0_args, 3, &kp0, 1, &nr);
		(void)fn_nskp_new(vm, NULL, k1_args, 3, &kp1, 1, &nr);
		(void)tbl_set_int(vm, kps, 1, &kp0);
		(void)tbl_set_int(vm, kps, 2, &kp1);
	}
	LVValue vkp = lv_table(kps);
	(void)tbl_set_str(vm, t, "Keypoints", &vkp);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_cskp_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double time = 0.0;
	if (argc >= 1) (void)lv_to_number(&args[0], &time);
	LVTable *t = tbl_new(vm);
	if (!t) return -1;
	t->type_name = "ColorSequenceKeypoint";
	LVValue vt = lv_num(time);
	LVValue vc = (argc >= 2) ? args[1] : make_color3(vm, 0.0, 0.0, 0.0);
	(void)tbl_set_str(vm, t, "Time", &vt);
	(void)tbl_set_str(vm, t, "Value", &vc);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_cs_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets) {
	(void)self;
	LVTable *t = tbl_new(vm);
	LVTable *kps = tbl_new(vm);
	if (!t || !kps) return -1;
	t->type_name = "ColorSequence";
	if (argc == 1 && args[0].type == LV_TABLE && (!args[0].u.tbl->type_name ||
	                                              strcmp(args[0].u.tbl->type_name, "Color3") != 0)) {
		size_t n = tbl_len(args[0].u.tbl);
		for (size_t i = 1; i <= n; i++) {
			LVValue kp = tbl_get_int(args[0].u.tbl, (int64_t)i);
			(void)tbl_set_int(vm, kps, (int64_t)i, &kp);
			lv_free(&kp);
		}
	} else {
		LVValue c0 = (argc >= 1) ? args[0] : make_color3(vm, 0.0, 0.0, 0.0);
		LVValue c1 = (argc >= 2) ? args[1] : c0;
		LVValue k0_args[2] = {lv_num(0.0), c0};
		LVValue k1_args[2] = {lv_num(1.0), c1};
		LVValue kp0 = lv_nil(), kp1 = lv_nil();
		int nr = 0;
		(void)fn_cskp_new(vm, NULL, k0_args, 2, &kp0, 1, &nr);
		(void)fn_cskp_new(vm, NULL, k1_args, 2, &kp1, 1, &nr);
		(void)tbl_set_int(vm, kps, 1, &kp0);
		(void)tbl_set_int(vm, kps, 2, &kp1);
	}
	LVValue vkp = lv_table(kps);
	(void)tbl_set_str(vm, t, "Keypoints", &vkp);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_raycastparams_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                int *out_nrets) {
	(void)self;
	(void)args;
	(void)argc;
	LVTable *t = tbl_new(vm);
	LVTable *filt = tbl_new(vm);
	if (!t || !filt) return -1;
	t->type_name = "RaycastParams";
	LVValue vf = lv_table(filt);
	LVValue f = lv_bool(0);
	LVValue cg = lv_str("Default");
	(void)tbl_set_str(vm, t, "FilterDescendantsInstances", &vf);
	(void)tbl_set_str(vm, t, "IgnoreWater", &f);
	(void)tbl_set_str(vm, t, "RespectCanCollide", &f);
	(void)tbl_set_str(vm, t, "BruteForceAllSlow", &f);
	(void)tbl_set_str(vm, t, "CollisionGroup", &cg);
	lv_free(&cg);
	return ret1(rets, max_rets, out_nrets, lv_table(t));
}

static int fn_enum_item_tostring(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                                 int *out_nrets) {
	(void)vm;
	(void)self;
	if (argc < 1 || args[0].type != LV_TABLE) return ret1(rets, max_rets, out_nrets, lv_str("EnumItem"));
	LVValue fn = tbl_get_str(args[0].u.tbl, "_fullName");
	if (fn.type == LV_STR) return ret1(rets, max_rets, out_nrets, fn);
	lv_free(&fn);
	return ret1(rets, max_rets, out_nrets, lv_str("EnumItem"));
}

static int fn_enum_type_index(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE || args[1].type != LV_STR) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	LVTable *et = args[0].u.tbl;
	const char *item_name = args[1].u.str.ptr;
	LVValue existing = tbl_get_str(et, item_name);
	if (existing.type != LV_NIL) return ret1(rets, max_rets, out_nrets, existing);

	LVValue et_name = tbl_get_str(et, "_enumName");
	const char *ename = (et_name.type == LV_STR && et_name.u.str.ptr) ? et_name.u.str.ptr : "Unknown";
	LVTable *item = tbl_new(vm);
	if (!item) {
		lv_free(&et_name);
		return -1;
	}
	item->type_name = "EnumItem";
	item->metatable = vm->enum_item_mt;
	LVValue vn = lv_str(item_name);
	LVValue vv = lv_num((double)et->count);
	char full[192];
	snprintf(full, sizeof(full), "Enum.%s.%s", ename, item_name);
	LVValue vf = lv_str(full);
	(void)tbl_set_str(vm, item, "Name", &vn);
	(void)tbl_set_str(vm, item, "Value", &vv);
	(void)tbl_set_str(vm, item, "EnumType", &args[0]);
	(void)tbl_set_str(vm, item, "_fullName", &vf);
	lv_free(&vn);
	lv_free(&vf);
	lv_free(&et_name);

	LVValue iv = lv_table(item);
	(void)tbl_set_str(vm, et, item_name, &iv);
	return ret1(rets, max_rets, out_nrets, iv);
}

static int fn_enum_root_index(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	if (argc < 2 || args[0].type != LV_TABLE || args[1].type != LV_STR) {
		return ret1(rets, max_rets, out_nrets, lv_nil());
	}
	LVTable *root = args[0].u.tbl;
	const char *ename = args[1].u.str.ptr;
	LVValue existing = tbl_get_str(root, ename);
	if (existing.type != LV_NIL) return ret1(rets, max_rets, out_nrets, existing);

	LVTable *et = tbl_new(vm);
	if (!et) return -1;
	et->type_name = "Enum";
	et->metatable = vm->enum_type_mt;
	LVValue vn = lv_str(ename);
	(void)tbl_set_str(vm, et, "_enumName", &vn);
	lv_free(&vn);
	LVValue ev = lv_table(et);
	(void)tbl_set_str(vm, root, ename, &ev);
	return ret1(rets, max_rets, out_nrets, ev);
}

static void init_extra_roblox_types(LuauVM *vm) {
	LVValue v;

	vm->vec2_mt = tbl_new(vm);
	v = lv_cfunc("Vector2.__index", fn_vec2_index);
	tbl_set_str(vm, vm->vec2_mt, "__index", &v);
	v = lv_cfunc("Vector2.__add", fn_vec2_add);
	tbl_set_str(vm, vm->vec2_mt, "__add", &v);
	v = lv_cfunc("Vector2.__sub", fn_vec2_sub);
	tbl_set_str(vm, vm->vec2_mt, "__sub", &v);
	v = lv_cfunc("Vector2.__mul", fn_vec2_mul);
	tbl_set_str(vm, vm->vec2_mt, "__mul", &v);
	v = lv_cfunc("Vector2.__eq", fn_vec2_eq);
	tbl_set_str(vm, vm->vec2_mt, "__eq", &v);

	LVTable *v2 = tbl_new(vm);
	v = lv_cfunc("Vector2.new", fn_vec2_new);
	tbl_set_str(vm, v2, "new", &v);
	v = make_vec2(vm, 0, 0);
	tbl_set_str(vm, v2, "zero", &v);
	v = make_vec2(vm, 1, 1);
	tbl_set_str(vm, v2, "one", &v);
	v = lv_table(v2);
	tbl_set_str(vm, vm->globals, "Vector2", &v);

	LVTable *bc = tbl_new(vm);
	v = lv_cfunc("BrickColor.new", fn_brickcolor_new);
	tbl_set_str(vm, bc, "new", &v);
	v = lv_table(bc);
	tbl_set_str(vm, vm->globals, "BrickColor", &v);

	LVTable *nr = tbl_new(vm);
	v = lv_cfunc("NumberRange.new", fn_numberrange_new);
	tbl_set_str(vm, nr, "new", &v);
	v = lv_table(nr);
	tbl_set_str(vm, vm->globals, "NumberRange", &v);

	LVTable *rc = tbl_new(vm);
	v = lv_cfunc("Rect.new", fn_rect_new);
	tbl_set_str(vm, rc, "new", &v);
	v = lv_table(rc);
	tbl_set_str(vm, vm->globals, "Rect", &v);

	LVTable *nskp = tbl_new(vm);
	v = lv_cfunc("NumberSequenceKeypoint.new", fn_nskp_new);
	tbl_set_str(vm, nskp, "new", &v);
	v = lv_table(nskp);
	tbl_set_str(vm, vm->globals, "NumberSequenceKeypoint", &v);

	LVTable *ns = tbl_new(vm);
	v = lv_cfunc("NumberSequence.new", fn_ns_new);
	tbl_set_str(vm, ns, "new", &v);
	v = lv_table(ns);
	tbl_set_str(vm, vm->globals, "NumberSequence", &v);

	LVTable *cskp = tbl_new(vm);
	v = lv_cfunc("ColorSequenceKeypoint.new", fn_cskp_new);
	tbl_set_str(vm, cskp, "new", &v);
	v = lv_table(cskp);
	tbl_set_str(vm, vm->globals, "ColorSequenceKeypoint", &v);

	LVTable *cs = tbl_new(vm);
	v = lv_cfunc("ColorSequence.new", fn_cs_new);
	tbl_set_str(vm, cs, "new", &v);
	v = lv_table(cs);
	tbl_set_str(vm, vm->globals, "ColorSequence", &v);

	LVTable *rp = tbl_new(vm);
	v = lv_cfunc("RaycastParams.new", fn_raycastparams_new);
	tbl_set_str(vm, rp, "new", &v);
	v = lv_table(rp);
	tbl_set_str(vm, vm->globals, "RaycastParams", &v);

	vm->enum_item_mt = tbl_new(vm);
	v = lv_cfunc("EnumItem.__tostring", fn_enum_item_tostring);
	tbl_set_str(vm, vm->enum_item_mt, "__tostring", &v);

	vm->enum_type_mt = tbl_new(vm);
	v = lv_cfunc("EnumType.__index", fn_enum_type_index);
	tbl_set_str(vm, vm->enum_type_mt, "__index", &v);

	LVTable *enum_root_mt = tbl_new(vm);
	v = lv_cfunc("Enum.__index", fn_enum_root_index);
	tbl_set_str(vm, enum_root_mt, "__index", &v);

	LVTable *enum_root = tbl_new(vm);
	enum_root->type_name = "Enums";
	enum_root->metatable = enum_root_mt;
	v = lv_table(enum_root);
	tbl_set_str(vm, vm->globals, "Enum", &v);
}

/* ---- RBXScriptSignal / Connection, TweenInfo, and safe debug.traceback ---- */

static int fn_conn_disconnect(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc >= 1 && args[0].type == LV_TABLE && args[0].u.tbl) {
		LVValue f = lv_bool(0);
		(void)tbl_set_str(vm, args[0].u.tbl, "Connected", &f);
	}
	*out_nrets = 0;
	return 0;
}

static int signal_connect_impl(LuauVM *vm, LVValue *args, int argc, int once, LVValue *rets, int max_rets,
                               int *out_nrets) {
	if (argc < 2 || args[0].type != LV_TABLE || !args[0].u.tbl) {
		vm_set_error(vm, "RBXScriptSignal and callback expected in Connect");
		return -1;
	}
	LVValue list_v = tbl_get_str(args[0].u.tbl, "_conns");
	if (list_v.type != LV_TABLE || !list_v.u.tbl) {
		vm_set_error(vm, "corrupt RBXScriptSignal");
		return -1;
	}
	LVTable *conn = tbl_new(vm);
	if (!conn) return -1;
	conn->type_name = "RBXScriptConnection";
	conn->metatable = vm->conn_mt;
	LVValue tr = lv_bool(1);
	LVValue vo = lv_bool(once);
	(void)tbl_set_str(vm, conn, "Connected", &tr);
	(void)tbl_set_str(vm, conn, "_once", &vo);
	(void)tbl_set_str(vm, conn, "_fn", &args[1]);
	LVValue cv = lv_table(conn);
	size_t n = tbl_len(list_v.u.tbl);
	(void)tbl_set_int(vm, list_v.u.tbl, (int64_t)(n + 1), &cv);
	return ret1(rets, max_rets, out_nrets, cv);
}

static int fn_signal_connect(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                             int *out_nrets) {
	(void)self;
	return signal_connect_impl(vm, args, argc, 0, rets, max_rets, out_nrets);
}

static int fn_signal_once(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	return signal_connect_impl(vm, args, argc, 1, rets, max_rets, out_nrets);
}

static int fn_signal_fire(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	(void)rets;
	(void)max_rets;
	if (argc < 1 || args[0].type != LV_TABLE || !args[0].u.tbl) {
		*out_nrets = 0;
		return 0;
	}
	LVValue list_v = tbl_get_str(args[0].u.tbl, "_conns");
	if (list_v.type != LV_TABLE || !list_v.u.tbl) {
		*out_nrets = 0;
		return 0;
	}
	size_t n = tbl_len(list_v.u.tbl);
	for (size_t i = 1; i <= n; i++) {
		LVValue cv = tbl_get_int(list_v.u.tbl, (int64_t)i);
		if (cv.type != LV_TABLE || !cv.u.tbl) continue;
		LVValue connected = tbl_get_str(cv.u.tbl, "Connected");
		if (!lv_truthy(&connected)) continue;
		LVValue once_v = tbl_get_str(cv.u.tbl, "_once");
		if (lv_truthy(&once_v)) {
			LVValue f = lv_bool(0);
			(void)tbl_set_str(vm, cv.u.tbl, "Connected", &f);
		}
		LVValue fn = tbl_get_str(cv.u.tbl, "_fn");
		LVValue dummy[4];
		int dnr = 0;
		int rc = call_value(vm, &fn, args + 1, argc - 1, dummy, 4, &dnr, 1);
		for (int k = 0; k < dnr; k++) lv_free(&dummy[k]);
		lv_free(&fn);
		if (rc != 0) return -1;
	}
	*out_nrets = 0;
	return 0;
}

static LVValue make_signal(LuauVM *vm) {
	LVTable *sig = tbl_new(vm);
	LVTable *conns = tbl_new(vm);
	if (!sig || !conns) return lv_nil();
	sig->type_name = "RBXScriptSignal";
	sig->metatable = vm->signal_mt;
	LVValue lv = lv_table(conns);
	(void)tbl_set_str(vm, sig, "_conns", &lv);
	return lv_table(sig);
}

static int fn_tweeninfo_new(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	double t = 1.0, rep = 0.0, delay = 0.0;
	int rev = 0;
	if (argc >= 1 && args[0].type != LV_NIL) (void)lv_to_number(&args[0], &t);
	if (argc >= 4 && args[3].type != LV_NIL) (void)lv_to_number(&args[3], &rep);
	if (argc >= 5) rev = lv_truthy(&args[4]);
	if (argc >= 6 && args[5].type != LV_NIL) (void)lv_to_number(&args[5], &delay);
	LVTable *ti = tbl_new(vm);
	if (!ti) return -1;
	ti->type_name = "TweenInfo";
	LVValue vt = lv_num(t), vr = lv_num(rep), vrev = lv_bool(rev), vd = lv_num(delay);
	(void)tbl_set_str(vm, ti, "Time", &vt);
	(void)tbl_set_str(vm, ti, "RepeatCount", &vr);
	(void)tbl_set_str(vm, ti, "Reverses", &vrev);
	(void)tbl_set_str(vm, ti, "DelayTime", &vd);
	if (argc >= 2 && args[1].type != LV_NIL) (void)tbl_set_str(vm, ti, "EasingStyle", &args[1]);
	if (argc >= 3 && args[2].type != LV_NIL) (void)tbl_set_str(vm, ti, "EasingDirection", &args[2]);
	return ret1(rets, max_rets, out_nrets, lv_table(ti));
}

static int fn_debug_traceback(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                              int *out_nrets) {
	(void)self;
	char buf[512];
	if (argc >= 1 && args[0].type == LV_STR && args[0].u.str.ptr) {
		snprintf(buf, sizeof(buf), "%s\nstack traceback:\n  depth=%d", args[0].u.str.ptr, vm->call_depth);
	} else {
		snprintf(buf, sizeof(buf), "stack traceback:\n  depth=%d", vm->call_depth);
	}
	return ret1(rets, max_rets, out_nrets, lv_str(buf));
}

static void init_signals_and_debug(LuauVM *vm) {
	LVValue v;

	LVTable *conn_idx = tbl_new(vm);
	v = lv_cfunc("RBXScriptConnection:Disconnect", fn_conn_disconnect);
	tbl_set_str(vm, conn_idx, "Disconnect", &v);
	tbl_set_str(vm, conn_idx, "disconnect", &v);
	vm->conn_mt = tbl_new(vm);
	v = lv_table(conn_idx);
	tbl_set_str(vm, vm->conn_mt, "__index", &v);

	LVTable *sig_idx = tbl_new(vm);
	v = lv_cfunc("RBXScriptSignal:Connect", fn_signal_connect);
	tbl_set_str(vm, sig_idx, "Connect", &v);
	tbl_set_str(vm, sig_idx, "connect", &v);
	v = lv_cfunc("RBXScriptSignal:Once", fn_signal_once);
	tbl_set_str(vm, sig_idx, "Once", &v);
	v = lv_cfunc("RBXScriptSignal:Fire", fn_signal_fire);
	tbl_set_str(vm, sig_idx, "Fire", &v);
	vm->signal_mt = tbl_new(vm);
	v = lv_table(sig_idx);
	tbl_set_str(vm, vm->signal_mt, "__index", &v);

	LVTable *ti = tbl_new(vm);
	v = lv_cfunc("TweenInfo.new", fn_tweeninfo_new);
	tbl_set_str(vm, ti, "new", &v);
	v = lv_table(ti);
	tbl_set_str(vm, vm->globals, "TweenInfo", &v);

	LVTable *dbg = tbl_new(vm);
	v = lv_cfunc("debug.traceback", fn_debug_traceback);
	tbl_set_str(vm, dbg, "traceback", &v);
	v = lv_table(dbg);
	tbl_set_str(vm, vm->globals, "debug", &v);
}

/* ---- Luau 0.751 vector library & safe os/clock globals ---- */

static int fn_vec_magnitude(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "vector.magnitude", a) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])));
}

static int fn_vec_normalize(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                            int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "vector.normalize", a) != 0) return -1;
	double m = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
	return ret1(rets, max_rets, out_nrets, m > 0.0 ? lv_vec(a[0] / m, a[1] / m, a[2] / m) : lv_vec(0, 0, 0));
}

static int fn_vec_sign(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	double a[3];
	if (arg_vec3(vm, args, argc, 0, "vector.sign", a) != 0) return -1;
	double sx = isnan(a[0]) ? a[0] : (a[0] > 0.0 ? 1.0 : (a[0] < 0.0 ? -1.0 : 0.0));
	double sy = isnan(a[1]) ? a[1] : (a[1] > 0.0 ? 1.0 : (a[1] < 0.0 ? -1.0 : 0.0));
	double sz = isnan(a[2]) ? a[2] : (a[2] > 0.0 ? 1.0 : (a[2] < 0.0 ? -1.0 : 0.0));
	return ret1(rets, max_rets, out_nrets, lv_vec(sx, sy, sz));
}

static int fn_vec_clamp(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                        int *out_nrets) {
	(void)self;
	double v[3], lo[3], hi[3];
	if (arg_vec3(vm, args, argc, 0, "vector.clamp", v) != 0) return -1;
	if (arg_vec3(vm, args, argc, 1, "vector.clamp", lo) != 0) return -1;
	if (arg_vec3(vm, args, argc, 2, "vector.clamp", hi) != 0) return -1;
	if (hi[0] < lo[0] || hi[1] < lo[1] || hi[2] < lo[2]) {
		vm_set_error(vm, "vector.clamp max must be >= min");
		return -1;
	}
	double rx = v[0] < lo[0] ? lo[0] : (v[0] > hi[0] ? hi[0] : v[0]);
	double ry = v[1] < lo[1] ? lo[1] : (v[1] > hi[1] ? hi[1] : v[1]);
	double rz = v[2] < lo[2] ? lo[2] : (v[2] > hi[2] ? hi[2] : v[2]);
	return ret1(rets, max_rets, out_nrets, lv_vec(rx, ry, rz));
}

static int fn_os_clock(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	(void)args;
	(void)argc;
	/* Deterministic virtual clock tied to VM steps to keep execution reproducible. */
	return ret1(rets, max_rets, out_nrets, lv_num((double)vm->steps_used * 1e-6));
}

static int fn_os_time(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                      int *out_nrets) {
	(void)vm;
	(void)self;
	(void)args;
	(void)argc;
	return ret1(rets, max_rets, out_nrets, lv_num(1700000000.0));
}

static int fn_os_difftime(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                          int *out_nrets) {
	(void)self;
	double t2 = 0.0, t1 = 0.0;
	if (arg_num(vm, args, argc, 0, "os.difftime", &t2) != 0) return -1;
	if (arg_num(vm, args, argc, 1, "os.difftime", &t1) != 0) return -1;
	return ret1(rets, max_rets, out_nrets, lv_num(t2 - t1));
}

static int fn_newproxy(LuauVM *vm, LVValue *self, LVValue *args, int argc, LVValue *rets, int max_rets,
                       int *out_nrets) {
	(void)self;
	LVTable *p = tbl_new(vm);
	if (!p) return -1;
	p->type_name = "userdata";
	if (argc >= 1 && lv_truthy(&args[0])) {
		if (args[0].type == LV_TABLE && args[0].u.tbl->metatable) {
			p->metatable = args[0].u.tbl->metatable;
		} else {
			p->metatable = tbl_new(vm);
		}
	}
	return ret1(rets, max_rets, out_nrets, lv_table(p));
}

static void init_vector_and_os_libs(LuauVM *vm) {
	LVTable *vt = tbl_new(vm);
	LVValue v;
	v = lv_vec(0, 0, 0);
	tbl_set_str(vm, vt, "zero", &v);
	v = lv_vec(1, 1, 1);
	tbl_set_str(vm, vt, "one", &v);
	static const struct {
		const char *name;
		LVNativeFn fn;
	} vfns[] = {
	    {"create", fn_vec3_new},    {"magnitude", fn_vec_magnitude}, {"normalize", fn_vec_normalize},
	    {"cross", fn_vec3_cross},   {"dot", fn_vec3_dot},            {"angle", fn_vec3_angle},
	    {"floor", fn_vec3_floor},   {"ceil", fn_vec3_ceil},          {"abs", fn_vec3_abs},
	    {"sign", fn_vec_sign},      {"clamp", fn_vec_clamp},         {"min", fn_vec3_min},
	    {"max", fn_vec3_max},       {"lerp", fn_vec3_lerp},
	};
	for (size_t i = 0; i < sizeof(vfns) / sizeof(vfns[0]); i++) {
		v = lv_cfunc(vfns[i].name, vfns[i].fn);
		tbl_set_str(vm, vt, vfns[i].name, &v);
	}
	v = lv_table(vt);
	tbl_set_str(vm, vm->globals, "vector", &v);

	LVTable *ost = tbl_new(vm);
	v = lv_cfunc("os.clock", fn_os_clock);
	tbl_set_str(vm, ost, "clock", &v);
	v = lv_cfunc("os.time", fn_os_time);
	tbl_set_str(vm, ost, "time", &v);
	v = lv_cfunc("os.difftime", fn_os_difftime);
	tbl_set_str(vm, ost, "difftime", &v);
	v = lv_table(ost);
	tbl_set_str(vm, vm->globals, "os", &v);

	v = lv_cfunc("tick", fn_os_clock);
	tbl_set_str(vm, vm->globals, "tick", &v);
	v = lv_cfunc("time", fn_os_clock);
	tbl_set_str(vm, vm->globals, "time", &v);
	v = lv_cfunc("elapsedTime", fn_os_clock);
	tbl_set_str(vm, vm->globals, "elapsedTime", &v);
	v = lv_cfunc("newproxy", fn_newproxy);
	tbl_set_str(vm, vm->globals, "newproxy", &v);
}

static void init_globals(LuauVM *vm) {
	vm->globals = tbl_new(vm);
	LVValue v;

	v = lv_cfunc("print", fn_print);
	tbl_set_str(vm, vm->globals, "print", &v);
	v = lv_cfunc("warn", fn_print);
	tbl_set_str(vm, vm->globals, "warn", &v);
	v = lv_cfunc("typeof", fn_typeof);
	tbl_set_str(vm, vm->globals, "typeof", &v);
	v = lv_cfunc("type", fn_type);
	tbl_set_str(vm, vm->globals, "type", &v);
	v = lv_cfunc("tostring", fn_tostring);
	tbl_set_str(vm, vm->globals, "tostring", &v);
	v = lv_cfunc("tonumber", fn_tonumber);
	tbl_set_str(vm, vm->globals, "tonumber", &v);
	v = lv_cfunc("select", fn_select);
	tbl_set_str(vm, vm->globals, "select", &v);
	v = lv_cfunc("next", fn_next);
	tbl_set_str(vm, vm->globals, "next", &v);
	v = lv_cfunc("pairs", fn_pairs);
	tbl_set_str(vm, vm->globals, "pairs", &v);
	v = lv_cfunc("ipairs", fn_ipairs);
	tbl_set_str(vm, vm->globals, "ipairs", &v);
	v = lv_cfunc("assert", fn_assert);
	tbl_set_str(vm, vm->globals, "assert", &v);
	v = lv_cfunc("error", fn_error);
	tbl_set_str(vm, vm->globals, "error", &v);
	v = lv_cfunc("pcall", fn_pcall);
	tbl_set_str(vm, vm->globals, "pcall", &v);
	v = lv_cfunc("xpcall", fn_xpcall);
	tbl_set_str(vm, vm->globals, "xpcall", &v);
	v = lv_cfunc("ypcall", fn_pcall);
	tbl_set_str(vm, vm->globals, "ypcall", &v);
	v = lv_cfunc("rawget", fn_rawget);
	tbl_set_str(vm, vm->globals, "rawget", &v);
	v = lv_cfunc("rawset", fn_rawset);
	tbl_set_str(vm, vm->globals, "rawset", &v);
	v = lv_cfunc("rawequal", fn_rawequal);
	tbl_set_str(vm, vm->globals, "rawequal", &v);
	v = lv_cfunc("rawlen", fn_rawlen);
	tbl_set_str(vm, vm->globals, "rawlen", &v);
	v = lv_cfunc("getmetatable", fn_getmetatable);
	tbl_set_str(vm, vm->globals, "getmetatable", &v);
	v = lv_cfunc("setmetatable", fn_setmetatable);
	tbl_set_str(vm, vm->globals, "setmetatable", &v);

	LVTable *inst_tbl = tbl_new(vm);
	v = lv_cfunc("Instance.new", fn_instance_new);
	tbl_set_str(vm, inst_tbl, "new", &v);
	LVValue inst_v = lv_table(inst_tbl);
	tbl_set_str(vm, vm->globals, "Instance", &inst_v);

	LVValue game_v = lv_service("DataModel");
	tbl_set_str(vm, vm->globals, "game", &game_v);
	tbl_set_str(vm, vm->globals, "Game", &game_v);
	LVValue ws_v = lv_service("Workspace");
	tbl_set_str(vm, vm->globals, "workspace", &ws_v);
	tbl_set_str(vm, vm->globals, "Workspace", &ws_v);

	init_math_lib(vm);
	init_bit32_lib(vm);
	init_buffer_lib(vm);
	init_table_lib(vm);
	init_string_lib(vm);
	init_utf8_lib(vm);
	init_task_lib(vm);
	init_roblox_datatypes(vm);
	init_extra_roblox_types(vm);
	init_signals_and_debug(vm);
	init_vector_and_os_libs(vm);
}

static LVValue const_to_lv(LuauVM *vm, const LuauProto *p, uint32_t kidx) {
	if (kidx >= p->sizek) return lv_nil();
	const LuauConst *c = &p->consts[kidx];
	switch (c->tag) {
	case LUAU_CONST_NIL:
		return lv_nil();
	case LUAU_CONST_BOOL:
		return lv_bool(c->u.b);
	case LUAU_CONST_NUM:
		return lv_num(c->u.num);
	case LUAU_CONST_STR: {
		if (c->u.str_idx >= 1 && c->u.str_idx <= vm->bc.str_count) {
			uint32_t si = c->u.str_idx - 1;
			return lv_str_len(vm->bc.strings[si], vm->bc.str_lens ? vm->bc.str_lens[si] : strlen(vm->bc.strings[si]));
		}
		return lv_str("");
	}
	case LUAU_CONST_VEC:
		return lv_vec((double)c->u.vec[0], (double)c->u.vec[1], (double)c->u.vec[2]);
	case LUAU_CONST_CLOSURE: {
		uint8_t nups = (c->u.closure_id < vm->bc.proto_count) ? vm->bc.protos[c->u.closure_id].nups : 0;
		LVClosure *cl = closure_new(vm, c->u.closure_id, nups);
		LVValue v = lv_nil();
		if (cl) {
			v.type = LV_CLOSURE;
			v.u.closure = cl;
		}
		return v;
	}
	default:
		return lv_nil();
	}
}

static const char *const_str(const LuauBytecode *bc, const LuauProto *p, uint32_t kidx) {
	if (kidx < p->sizek && p->consts[kidx].tag == LUAU_CONST_STR) {
		return luau_bc_string(bc, p->consts[kidx].u.str_idx);
	}
	return "";
}

static void record_prop_set(LuauVM *vm, LVInstance *inst, const char *key, const LVValue *val) {
	char vbuf[256];
	lv_to_cstr(val, vbuf, sizeof(vbuf));
	if (strcmp(key, "Name") == 0) snprintf(inst->name, sizeof(inst->name), "%.127s", vbuf);
	if (strcmp(key, "Parent") == 0 && val->type == LV_INSTANCE) {
		inst->parent_id = val->u.inst->id;
	}
	tbl_set_str(vm, inst->props, key, val);
	(void)host_set_property(inst->id, key, vbuf);
	record_dom_op_prefix(vm);
	luau_sb_printf(&vm->dom_ops, "{\"op\":\"setProp\",\"id\":%u,\"key\":", inst->id);
	luau_sb_append_json_str(&vm->dom_ops, key);
	luau_sb_append(&vm->dom_ops, ",\"value\":");
	luau_sb_append_json_str(&vm->dom_ops, vbuf);
	luau_sb_append(&vm->dom_ops, "}");

	if (vm->call_depth < LV_MAX_DEPTH - 2) {
		LVValue changed_sig = tbl_get_str(inst->props, "Changed");
		if (changed_sig.type == LV_TABLE) {
			LVValue fargs[2] = {changed_sig, lv_str(key)};
			LVValue dummy[1];
			int dnr = 0;
			(void)fn_signal_fire(vm, NULL, fargs, 2, dummy, 0, &dnr);
			lv_free(&fargs[1]);
		}
		char skey[160];
		snprintf(skey, sizeof(skey), "__prop_sig_%s", key);
		LVValue prop_sig = tbl_get_str(inst->props, skey);
		if (prop_sig.type == LV_TABLE) {
			LVValue fargs[1] = {prop_sig};
			LVValue dummy[1];
			int dnr = 0;
			(void)fn_signal_fire(vm, NULL, fargs, 1, dummy, 0, &dnr);
		}
	}
}

static double luau_mod(double a, double b) {
	return a - floor(a / b) * b;
}

static int lv_lt(const LVValue *a, const LVValue *b, int *out) {
	if (a->type == LV_NUM && b->type == LV_NUM) {
		*out = (a->u.num < b->u.num) ? 1 : 0;
		return 0;
	}
	if (a->type == LV_STR && b->type == LV_STR) {
		size_t ml = a->u.str.len < b->u.str.len ? a->u.str.len : b->u.str.len;
		int cmp = ml > 0 ? memcmp(a->u.str.ptr, b->u.str.ptr, ml) : 0;
		if (cmp == 0)
			*out = (a->u.str.len < b->u.str.len) ? 1 : 0;
		else
			*out = (cmp < 0) ? 1 : 0;
		return 0;
	}
	return -1;
}

static int lv_le(const LVValue *a, const LVValue *b, int *out) {
	if (a->type == LV_NUM && b->type == LV_NUM) {
		*out = (a->u.num <= b->u.num) ? 1 : 0;
		return 0;
	}
	if (a->type == LV_STR && b->type == LV_STR) {
		size_t ml = a->u.str.len < b->u.str.len ? a->u.str.len : b->u.str.len;
		int cmp = ml > 0 ? memcmp(a->u.str.ptr, b->u.str.ptr, ml) : 0;
		if (cmp == 0)
			*out = (a->u.str.len <= b->u.str.len) ? 1 : 0;
		else
			*out = (cmp < 0) ? 1 : 0;
		return 0;
	}
	return -1;
}

static LVUpval *find_or_create_open_upval(LuauVM *vm, LVUpval **open_head, LVValue *slot) {
	for (LVUpval *u = *open_head; u; u = u->next_open) {
		if (u->location == slot) return u;
	}
	LVUpval *uv = upval_new(vm, slot);
	if (!uv) return NULL;
	uv->next_open = *open_head;
	*open_head = uv;
	return uv;
}

static void close_open_upvals(LVUpval **open_head, LVValue *from_slot) {
	LVUpval **pp = open_head;
	while (*pp) {
		LVUpval *u = *pp;
		if (u->location >= from_slot) {
			u->closed = lv_dup(u->location);
			u->location = &u->closed;
			*pp = u->next_open;
			u->next_open = NULL;
		} else {
			pp = &u->next_open;
		}
	}
}

static LVValue get_table_field_depth(LuauVM *vm, const LVValue *obj, const LVValue *key, int tag_depth) {
	if (tag_depth >= LV_MAX_DEPTH) {
		vm_set_error(vm, "loop in gettable");
		return lv_nil();
	}
	if (obj->type == LV_TABLE) {
		LVValue v = tbl_get_val(obj->u.tbl, key);
		if (v.type != LV_NIL) return v;
		if (obj->u.tbl->metatable) {
			LVValue idx = tbl_get_str(obj->u.tbl->metatable, "__index");
			if (idx.type == LV_TABLE) {
				LVValue res = get_table_field_depth(vm, &idx, key, tag_depth + 1);
				lv_free(&idx);
				return res;
			}
			if (idx.type == LV_CFUNC && idx.u.cfn.fn) {
				LVValue cargs[2] = {*obj, *key};
				LVValue ret = lv_nil();
				int nr = 0;
				(void)idx.u.cfn.fn(vm, NULL, cargs, 2, &ret, 1, &nr);
				lv_free(&idx);
				return nr > 0 ? ret : lv_nil();
			}
			if (idx.type == LV_CLOSURE && idx.u.closure) {
				LVValue cargs[2] = {*obj, *key};
				LVValue ret = lv_nil();
				int nr = 0;
				(void)exec_closure(vm, idx.u.closure, cargs, 2, &ret, 1, &nr, 1);
				lv_free(&idx);
				return nr > 0 ? ret : lv_nil();
			}
			lv_free(&idx);
		}
		return lv_nil();
	}
	if (obj->type == LV_INSTANCE && key->type == LV_STR) {
		if (strcmp(key->u.str.ptr, "ClassName") == 0) return lv_str(obj->u.inst->class_name);
		if (strcmp(key->u.str.ptr, "Name") == 0) return lv_str(obj->u.inst->name);
		if (strcmp(key->u.str.ptr, "Parent") == 0) {
			if (obj->u.inst->parent_id != 0 && vm) {
				for (size_t i = 0; i < vm->inst_count; i++) {
					if (vm->instances[i]->id == obj->u.inst->parent_id) {
						LVValue pv = lv_nil();
						pv.type = LV_INSTANCE;
						pv.u.inst = vm->instances[i];
						return pv;
					}
				}
			}
			return lv_nil();
		}
		if (strcmp(key->u.str.ptr, "Event") == 0 || strcmp(key->u.str.ptr, "Touched") == 0 ||
		    strcmp(key->u.str.ptr, "Changed") == 0) {
			LVValue existing = tbl_get_str(obj->u.inst->props, key->u.str.ptr);
			if (existing.type != LV_NIL) return existing;
			LVValue sig = make_signal(vm);
			(void)tbl_set_str(vm, obj->u.inst->props, key->u.str.ptr, &sig);
			return sig;
		}
		return tbl_get_str(obj->u.inst->props, key->u.str.ptr);
	}
	if (obj->type == LV_SERVICE && key->type == LV_STR && strcmp(key->u.str.ptr, "GetService") == 0) {
		return lv_cfunc("GetService", fn_game_get_service);
	}
	if (obj->type == LV_STR && vm && vm->string_lib) {
		return tbl_get_val(vm->string_lib, key);
	}
	if (obj->type == LV_VECTOR && key->type == LV_STR) {
		const char *k = key->u.str.ptr;
		if (strcmp(k, "X") == 0 || strcmp(k, "x") == 0) return lv_num(obj->u.vec.x);
		if (strcmp(k, "Y") == 0 || strcmp(k, "y") == 0) return lv_num(obj->u.vec.y);
		if (strcmp(k, "Z") == 0 || strcmp(k, "z") == 0) return lv_num(obj->u.vec.z);
		if (strcmp(k, "Magnitude") == 0) {
			return lv_num(sqrt(obj->u.vec.x * obj->u.vec.x + obj->u.vec.y * obj->u.vec.y +
			                   obj->u.vec.z * obj->u.vec.z));
		}
		if (strcmp(k, "Unit") == 0) {
			double m = sqrt(obj->u.vec.x * obj->u.vec.x + obj->u.vec.y * obj->u.vec.y +
			                obj->u.vec.z * obj->u.vec.z);
			return m > 0.0 ? lv_vec(obj->u.vec.x / m, obj->u.vec.y / m, obj->u.vec.z / m) : lv_vec(0, 0, 0);
		}
		if (vm && vm->vec3_methods) {
			return tbl_get_val(vm->vec3_methods, key);
		}
	}
	return lv_nil();
}

static LVValue get_table_field(LuauVM *vm, const LVValue *obj, const LVValue *key) {
	return get_table_field_depth(vm, obj, key, 0);
}

static int set_table_field_depth(LuauVM *vm, LVValue *obj, const LVValue *key, const LVValue *val, int tag_depth) {
	if (tag_depth >= LV_MAX_DEPTH) {
		vm_set_error(vm, "loop in settable");
		return -1;
	}
	if (obj->type == LV_TABLE) {
		if (obj->u.tbl->metatable) {
			LVValue cur = tbl_get_val(obj->u.tbl, key);
			int exists = cur.type != LV_NIL;
			lv_free(&cur);
			if (!exists) {
				LVValue ni = tbl_get_str(obj->u.tbl->metatable, "__newindex");
				if (ni.type == LV_TABLE) {
					int rc = set_table_field_depth(vm, &ni, key, val, tag_depth + 1);
					lv_free(&ni);
					return rc;
				}
				if (ni.type == LV_CFUNC && ni.u.cfn.fn) {
					LVValue cargs[3] = {*obj, *key, *val};
					LVValue dummy = lv_nil();
					int nr = 0;
					int rc = ni.u.cfn.fn(vm, NULL, cargs, 3, &dummy, 1, &nr);
					lv_free(&dummy);
					lv_free(&ni);
					return rc;
				}
				if (ni.type == LV_CLOSURE && ni.u.closure) {
					LVValue cargs[3] = {*obj, *key, *val};
					LVValue dummy = lv_nil();
					int nr = 0;
					int rc = exec_closure(vm, ni.u.closure, cargs, 3, &dummy, 1, &nr, 1);
					lv_free(&dummy);
					lv_free(&ni);
					return rc;
				}
				lv_free(&ni);
			}
		}
		return tbl_set_val(vm, obj->u.tbl, key, val);
	}
	if (obj->type == LV_INSTANCE && key->type == LV_STR) {
		record_prop_set(vm, obj->u.inst, key->u.str.ptr, val);
		return 0;
	}
	vm_set_error(vm, "attempt to index non-table value");
	return -1;
}

static int set_table_field(LuauVM *vm, LVValue *obj, const LVValue *key, const LVValue *val) {
	return set_table_field_depth(vm, obj, key, val, 0);
}

static int call_value(LuauVM *vm, const LVValue *fn, LVValue *args, int argc, LVValue *rets, int max_rets,
                      int *out_nrets, int depth) {
	if (vm->call_depth >= LV_MAX_DEPTH || depth >= LV_MAX_DEPTH) {
		vm_set_error(vm, "stack overflow (max call depth %d)", LV_MAX_DEPTH);
		return -1;
	}
	if (fn->type == LV_CFUNC && fn->u.cfn.fn) {
		vm->call_depth++;
		int rc = fn->u.cfn.fn(vm, NULL, args, argc, rets, max_rets, out_nrets);
		vm->call_depth--;
		return rc;
	}
	if (fn->type == LV_CLOSURE && fn->u.closure) {
		return exec_closure(vm, fn->u.closure, args, argc, rets, max_rets, out_nrets, depth + 1);
	}
	if (fn->type == LV_TABLE && fn->u.tbl->metatable) {
		LVValue mc = tbl_get_str(fn->u.tbl->metatable, "__call");
		if (mc.type != LV_NIL) {
			LVValue call_args[LV_MAX_REGS];
			int total = argc + 1;
			if (total > LV_MAX_REGS) total = LV_MAX_REGS;
			call_args[0] = *fn;
			for (int i = 0; i + 1 < total; i++) call_args[i + 1] = args[i];
			vm->call_depth++;
			int rc = call_value(vm, &mc, call_args, total, rets, max_rets, out_nrets, depth + 1);
			vm->call_depth--;
			lv_free(&mc);
			return rc;
		}
	}
	vm_set_error(vm, "attempt to call a non-function value");
	return -1;
}

static LVValue find_metamethod(const LVValue *a, const LVValue *b, const char *mm_name) {
	if (a && a->type == LV_TABLE && a->u.tbl && a->u.tbl->metatable) {
		LVValue mm = tbl_get_str(a->u.tbl->metatable, mm_name);
		if (mm.type != LV_NIL) return mm;
	}
	if (b && b->type == LV_TABLE && b->u.tbl && b->u.tbl->metatable) {
		LVValue mm = tbl_get_str(b->u.tbl->metatable, mm_name);
		if (mm.type != LV_NIL) return mm;
	}
	return lv_nil();
}

static int vm_binop(LuauVM *vm, uint8_t op, const LVValue *lhs, const LVValue *rhs, LVValue *out, int depth) {
	double a = 0.0, b = 0.0;
	if (lv_to_number(lhs, &a) && lv_to_number(rhs, &b)) {
		double r = 0.0;
		switch (op) {
		case VOP_ADD:
		case VOP_ADDK:
			r = a + b;
			break;
		case VOP_SUB:
		case VOP_SUBK:
		case VOP_SUBRK:
			r = a - b;
			break;
		case VOP_MUL:
		case VOP_MULK:
			r = a * b;
			break;
		case VOP_DIV:
		case VOP_DIVK:
		case VOP_DIVRK:
			r = a / b;
			break;
		case VOP_MOD:
		case VOP_MODK:
			r = luau_mod(a, b);
			break;
		case VOP_POW:
		case VOP_POWK:
			r = pow(a, b);
			break;
		default:
			r = floor(a / b);
			break;
		}
		*out = lv_num(r);
		return 0;
	}
	/* Vector3 native arithmetic */
	if (lhs->type == LV_VECTOR && rhs->type == LV_VECTOR) {
		if (op == VOP_ADD || op == VOP_ADDK) {
			*out = lv_vec(lhs->u.vec.x + rhs->u.vec.x, lhs->u.vec.y + rhs->u.vec.y, lhs->u.vec.z + rhs->u.vec.z);
			return 0;
		}
		if (op == VOP_SUB || op == VOP_SUBK || op == VOP_SUBRK) {
			*out = lv_vec(lhs->u.vec.x - rhs->u.vec.x, lhs->u.vec.y - rhs->u.vec.y, lhs->u.vec.z - rhs->u.vec.z);
			return 0;
		}
		if (op == VOP_MUL || op == VOP_MULK) {
			*out = lv_vec(lhs->u.vec.x * rhs->u.vec.x, lhs->u.vec.y * rhs->u.vec.y, lhs->u.vec.z * rhs->u.vec.z);
			return 0;
		}
		if (op == VOP_DIV || op == VOP_DIVK || op == VOP_DIVRK) {
			*out = lv_vec(lhs->u.vec.x / rhs->u.vec.x, lhs->u.vec.y / rhs->u.vec.y, lhs->u.vec.z / rhs->u.vec.z);
			return 0;
		}
		if (op == VOP_IDIV || op == VOP_IDIVK) {
			*out = lv_vec(floor(lhs->u.vec.x / rhs->u.vec.x), floor(lhs->u.vec.y / rhs->u.vec.y),
			              floor(lhs->u.vec.z / rhs->u.vec.z));
			return 0;
		}
	} else if (lhs->type == LV_VECTOR && lv_to_number(rhs, &b)) {
		if (op == VOP_MUL || op == VOP_MULK) {
			*out = lv_vec(lhs->u.vec.x * b, lhs->u.vec.y * b, lhs->u.vec.z * b);
			return 0;
		}
		if (op == VOP_DIV || op == VOP_DIVK) {
			*out = lv_vec(lhs->u.vec.x / b, lhs->u.vec.y / b, lhs->u.vec.z / b);
			return 0;
		}
		if (op == VOP_IDIV || op == VOP_IDIVK) {
			*out = lv_vec(floor(lhs->u.vec.x / b), floor(lhs->u.vec.y / b), floor(lhs->u.vec.z / b));
			return 0;
		}
	} else if (lv_to_number(lhs, &a) && rhs->type == LV_VECTOR) {
		if (op == VOP_MUL || op == VOP_MULK) {
			*out = lv_vec(a * rhs->u.vec.x, a * rhs->u.vec.y, a * rhs->u.vec.z);
			return 0;
		}
		if (op == VOP_DIV || op == VOP_DIVRK) {
			*out = lv_vec(a / rhs->u.vec.x, a / rhs->u.vec.y, a / rhs->u.vec.z);
			return 0;
		}
	}
	const char *mm_name = "__add";
	if (op == VOP_SUB || op == VOP_SUBK || op == VOP_SUBRK)
		mm_name = "__sub";
	else if (op == VOP_MUL || op == VOP_MULK)
		mm_name = "__mul";
	else if (op == VOP_DIV || op == VOP_DIVK || op == VOP_DIVRK)
		mm_name = "__div";
	else if (op == VOP_MOD || op == VOP_MODK)
		mm_name = "__mod";
	else if (op == VOP_POW || op == VOP_POWK)
		mm_name = "__pow";
	else if (op == VOP_IDIV || op == VOP_IDIVK)
		mm_name = "__idiv";

	LVValue mm = find_metamethod(lhs, rhs, mm_name);
	if (mm.type != LV_NIL) {
		LVValue cargs[2] = {*lhs, *rhs};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &mm, cargs, 2, &cret, 1, &cnr, depth);
		lv_free(&mm);
		if (rc != 0) return -1;
		*out = cnr > 0 ? cret : lv_nil();
		return 0;
	}
	vm_set_error(vm, "attempt to perform arithmetic (%s) on invalid operands", mm_name);
	return -1;
}

static int vm_eq_val(LuauVM *vm, const LVValue *a, const LVValue *b, int *out, int depth) {
	if (lv_raw_eq(a, b)) {
		*out = 1;
		return 0;
	}
	if (a->type == LV_TABLE && b->type == LV_TABLE) {
		LVValue mm = find_metamethod(a, b, "__eq");
		if (mm.type != LV_NIL) {
			LVValue cargs[2] = {*a, *b};
			LVValue cret = lv_nil();
			int cnr = 0;
			int rc = call_value(vm, &mm, cargs, 2, &cret, 1, &cnr, depth);
			lv_free(&mm);
			if (rc != 0) return -1;
			*out = (cnr > 0 && lv_truthy(&cret)) ? 1 : 0;
			lv_free(&cret);
			return 0;
		}
	}
	*out = 0;
	return 0;
}

static int vm_lt_val(LuauVM *vm, const LVValue *a, const LVValue *b, int *out, int depth) {
	if (lv_lt(a, b, out) == 0) return 0;
	LVValue mm = find_metamethod(a, b, "__lt");
	if (mm.type != LV_NIL) {
		LVValue cargs[2] = {*a, *b};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &mm, cargs, 2, &cret, 1, &cnr, depth);
		lv_free(&mm);
		if (rc != 0) return -1;
		*out = (cnr > 0 && lv_truthy(&cret)) ? 1 : 0;
		lv_free(&cret);
		return 0;
	}
	vm_set_error(vm, "attempt to compare incompatible types");
	return -1;
}

static int vm_le_val(LuauVM *vm, const LVValue *a, const LVValue *b, int *out, int depth) {
	if (lv_le(a, b, out) == 0) return 0;
	LVValue mm = find_metamethod(a, b, "__le");
	if (mm.type != LV_NIL) {
		LVValue cargs[2] = {*a, *b};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &mm, cargs, 2, &cret, 1, &cnr, depth);
		lv_free(&mm);
		if (rc != 0) return -1;
		*out = (cnr > 0 && lv_truthy(&cret)) ? 1 : 0;
		lv_free(&cret);
		return 0;
	}
	LVValue lt_mm = find_metamethod(a, b, "__lt");
	if (lt_mm.type != LV_NIL) {
		LVValue cargs[2] = {*b, *a};
		LVValue cret = lv_nil();
		int cnr = 0;
		int rc = call_value(vm, &lt_mm, cargs, 2, &cret, 1, &cnr, depth);
		lv_free(&lt_mm);
		if (rc != 0) return -1;
		*out = (cnr > 0 && lv_truthy(&cret)) ? 0 : 1;
		lv_free(&cret);
		return 0;
	}
	vm_set_error(vm, "attempt to compare incompatible types");
	return -1;
}

static int exec_closure(LuauVM *vm, LVClosure *cl, LVValue *args, int argc, LVValue *rets, int max_rets, int *out_nrets,
                        int depth) {
	*out_nrets = 0;
	if (!cl || cl->proto_id >= vm->bc.proto_count) {
		vm_set_error(vm, "invalid proto id");
		return -1;
	}
	if (depth >= LV_MAX_DEPTH || vm->call_depth >= LV_MAX_DEPTH) {
		vm_set_error(vm, "stack overflow (max call depth %d)", LV_MAX_DEPTH);
		return -1;
	}
	vm->call_depth++;
	const LuauProto *p = &vm->bc.protos[cl->proto_id];
	const char *pname = p->debugname_idx ? luau_bc_string(&vm->bc, p->debugname_idx) : "<main>";
	LuauInsn *insns = NULL;
	size_t icnt = 0;
	if (luau_proto_decode_insns(p, vm->bc.opcode_mode, &insns, &icnt) != 0) {
		vm->call_depth--;
		vm_set_error(vm, "out of memory decoding proto %u", cl->proto_id);
		return -1;
	}

	LVValue regs[LV_MAX_REGS];
	for (int i = 0; i < LV_MAX_REGS; i++) regs[i] = lv_nil();

	int nfixed = (int)p->numparams;
	for (int i = 0; i < nfixed && i < argc && i < LV_MAX_REGS; i++) {
		regs[i] = lv_dup(&args[i]);
	}
	int nvarargs = (argc > nfixed) ? (argc - nfixed) : 0;
	LVValue *varargs = (nvarargs > 0) ? (args + nfixed) : NULL;

	int32_t *pc_map = (int32_t *)malloc((size_t)(p->sizecode + 1) * sizeof(int32_t));
	if (pc_map) {
		for (uint32_t i = 0; i <= p->sizecode; i++) pc_map[i] = -1;
		for (size_t i = 0; i < icnt; i++) {
			if (insns[i].pc <= p->sizecode) pc_map[insns[i].pc] = (int32_t)i;
		}
	}

	LVUpval *open_upvals = NULL;
	char nc_method[LV_MAX_REGS][64];
	int nc_active[LV_MAX_REGS];
	memset(nc_active, 0, sizeof(nc_active));

	int top = p->maxstack;
	size_t idx = 0;
	int status = 0;
	uint32_t last_pc = 0;

	while (idx < icnt) {
		if (vm->steps_used >= vm->step_limit) {
			vm_set_error(vm, "instruction budget exceeded (%u steps)", vm->step_limit);
			status = -1;
			break;
		}
		vm->steps_used++;
		const LuauInsn *ins = &insns[idx];
		last_pc = ins->pc;

		switch (ins->op) {
		case VOP_NOP:
		case VOP_BREAK:
		case VOP_PREPVARARGS:
		case VOP_NATIVECALL:
		case VOP_COVERAGE:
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
			lv_assign(&regs[ins->a], lv_bool(ins->b));
			if (ins->c && pc_map && (uint32_t)(ins->pc + 1 + ins->c) <= p->sizecode &&
			    pc_map[ins->pc + 1 + ins->c] >= 0) {
				idx = (size_t)pc_map[ins->pc + 1 + ins->c];
			} else {
				idx += (size_t)(1 + (ins->c ? 1 : 0));
			}
			break;
		case VOP_LOADN:
			lv_assign(&regs[ins->a], lv_num((double)ins->d));
			idx++;
			break;
		case VOP_LOADK:
			lv_assign(&regs[ins->a], const_to_lv(vm, p, (uint32_t)ins->d));
			idx++;
			break;
		case VOP_LOADKX:
			lv_assign(&regs[ins->a], const_to_lv(vm, p, ins->aux));
			idx++;
			break;
		case VOP_MOVE: {
			LVValue tmp = lv_dup(&regs[ins->b]);
			lv_assign(&regs[ins->a], tmp);
			idx++;
			break;
		}
		case VOP_GETGLOBAL: {
			const char *name = const_str(&vm->bc, p, ins->aux);
			lv_assign(&regs[ins->a], tbl_get_str(vm->globals, name));
			idx++;
			break;
		}
		case VOP_SETGLOBAL: {
			const char *name = const_str(&vm->bc, p, ins->aux);
			if (tbl_set_str(vm, vm->globals, name, &regs[ins->a]) != 0) {
				status = -1;
				goto done;
			}
			idx++;
			break;
		}
		case VOP_GETIMPORT: {
			uint32_t count = ins->aux >> 30;
			uint32_t id0 = (ins->aux >> 20) & 0x3FFu;
			uint32_t id1 = (ins->aux >> 10) & 0x3FFu;
			uint32_t id2 = ins->aux & 0x3FFu;
			LVValue cur = tbl_get_str(vm->globals, const_str(&vm->bc, p, id0));
			if (count >= 2 && cur.type != LV_NIL) {
				LVValue k1 = const_to_lv(vm, p, id1);
				LVValue next = get_table_field(vm, &cur, &k1);
				lv_free(&k1);
				lv_free(&cur);
				cur = next;
				if (vm->has_error) {
					lv_free(&cur);
					status = -1;
					goto done;
				}
			}
			if (count >= 3 && cur.type != LV_NIL) {
				LVValue k2 = const_to_lv(vm, p, id2);
				LVValue next = get_table_field(vm, &cur, &k2);
				lv_free(&k2);
				lv_free(&cur);
				cur = next;
				if (vm->has_error) {
					lv_free(&cur);
					status = -1;
					goto done;
				}
			}
			lv_assign(&regs[ins->a], cur);
			idx++;
			break;
		}
		case VOP_GETUPVAL: {
			if (ins->b < cl->nups && cl->upvals && cl->upvals[ins->b]) {
				lv_assign(&regs[ins->a], lv_dup(cl->upvals[ins->b]->location));
			} else {
				lv_free(&regs[ins->a]);
			}
			idx++;
			break;
		}
		case VOP_SETUPVAL: {
			if (ins->b < cl->nups && cl->upvals && cl->upvals[ins->b]) {
				lv_assign(cl->upvals[ins->b]->location, lv_dup(&regs[ins->a]));
			}
			idx++;
			break;
		}
		case VOP_CLOSEUPVALS:
			close_open_upvals(&open_upvals, &regs[ins->a]);
			idx++;
			break;
		case VOP_GETTABLE: {
			LVValue out = get_table_field(vm, &regs[ins->b], &regs[ins->c]);
			if (vm->has_error) {
				lv_free(&out);
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], out);
			idx++;
			break;
		}
		case VOP_SETTABLE: {
			if (set_table_field(vm, &regs[ins->b], &regs[ins->c], &regs[ins->a]) != 0) {
				status = -1;
				goto done;
			}
			idx++;
			break;
		}
		case VOP_GETTABLEKS: {
			LVValue key = const_to_lv(vm, p, ins->aux);
			LVValue out = get_table_field(vm, &regs[ins->b], &key);
			lv_free(&key);
			if (vm->has_error) {
				lv_free(&out);
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], out);
			idx++;
			break;
		}
		case VOP_SETTABLEKS: {
			LVValue key = const_to_lv(vm, p, ins->aux);
			int rc = set_table_field(vm, &regs[ins->b], &key, &regs[ins->a]);
			lv_free(&key);
			if (rc != 0) {
				status = -1;
				goto done;
			}
			idx++;
			break;
		}
		case VOP_GETTABLEN: {
			LVValue key = lv_num((double)(ins->c + 1));
			LVValue out = get_table_field(vm, &regs[ins->b], &key);
			if (vm->has_error) {
				lv_free(&out);
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], out);
			idx++;
			break;
		}
		case VOP_SETTABLEN: {
			LVValue key = lv_num((double)(ins->c + 1));
			if (set_table_field(vm, &regs[ins->b], &key, &regs[ins->a]) != 0) {
				status = -1;
				goto done;
			}
			idx++;
			break;
		}
		case VOP_NEWTABLE: {
			LVTable *t = tbl_new(vm);
			lv_assign(&regs[ins->a], lv_table(t));
			idx++;
			break;
		}
		case VOP_DUPTABLE: {
			LVTable *t = tbl_new(vm);
			if (t && ins->d >= 0 && (uint32_t)ins->d < p->sizek) {
				const LuauConst *c = &p->consts[ins->d];
				if (c->tag == LUAU_CONST_TABLE_CONST) {
					for (uint32_t j = 0; j < c->u.tbl_const.len; j++) {
						LVValue k = const_to_lv(vm, p, c->u.tbl_const.pairs[j].key_idx);
						LVValue v = const_to_lv(vm, p, c->u.tbl_const.pairs[j].val_idx);
						(void)tbl_set_val(vm, t, &k, &v);
						lv_free(&k);
						lv_free(&v);
					}
				}
			}
			lv_assign(&regs[ins->a], lv_table(t));
			idx++;
			break;
		}
		case VOP_SETLIST: {
			if (regs[ins->a].type == LV_TABLE) {
				int count = ins->c == 0 ? (top - (int)ins->b) : (int)(ins->c - 1);
				uint32_t start_idx = ins->aux;
				for (int i = 0; i < count && (int)ins->b + i < LV_MAX_REGS; i++) {
					if (tbl_set_int(vm, regs[ins->a].u.tbl, (int64_t)(start_idx + (uint32_t)i),
					                &regs[ins->b + i]) != 0) {
						status = -1;
						goto done;
					}
				}
			}
			idx++;
			break;
		}
		case VOP_NAMECALL: {
			const char *key = const_str(&vm->bc, p, ins->aux);
			snprintf(nc_method[ins->a], sizeof(nc_method[0]), "%s", key);
			nc_active[ins->a] = 1;
			if ((int)ins->a + 1 < LV_MAX_REGS) {
				LVValue self_v = lv_dup(&regs[ins->b]);
				lv_assign(&regs[ins->a + 1], self_v);
				/* Also resolve table/metatable, string, or Vector3 method into regs[ins->a] if applicable. */
				if (regs[ins->b].type == LV_TABLE || regs[ins->b].type == LV_STR || regs[ins->b].type == LV_VECTOR) {
					LVValue kv = lv_str(key);
					LVValue mv = get_table_field(vm, &regs[ins->b], &kv);
					lv_free(&kv);
					if (vm->has_error) {
						lv_free(&mv);
						status = -1;
						goto done;
					}
					if (mv.type != LV_NIL) {
						lv_assign(&regs[ins->a], mv);
						nc_active[ins->a] = 0;
					}
				}
			}
			idx++;
			break;
		}
		case VOP_CALL: {
			LVValue call_rets[LV_MAX_MULTI_RET];
			int call_nrets = 0;
			int nresults = (ins->c == 0) ? LV_MAX_MULTI_RET : (int)(ins->c - 1);
			if (nresults > LV_MAX_MULTI_RET) nresults = LV_MAX_MULTI_RET;

			if (nc_active[ins->a]) {
				nc_active[ins->a] = 0;
				const char *m = nc_method[ins->a];
				int total_args = (ins->b == 0) ? (top - (int)ins->a - 1) : (int)(ins->b - 1);
				if (total_args < 1) total_args = 1;
				if ((int)ins->a + 1 >= LV_MAX_REGS) {
					vm_set_error(vm, "register overflow in NAMECALL/CALL");
					status = -1;
					goto done;
				}
				int c_argc = total_args - 1;
				if ((int)ins->a + 2 + c_argc > LV_MAX_REGS) c_argc = LV_MAX_REGS - (int)ins->a - 2;
				if (c_argc < 0) c_argc = 0;
				LVValue *self_v = &regs[ins->a + 1];
				LVValue *m_args = ((int)ins->a + 2 < LV_MAX_REGS) ? &regs[ins->a + 2] : NULL;

				if (self_v->type == LV_SERVICE && strcmp(m, "GetService") == 0) {
					if (fn_game_get_service(vm, self_v, m_args, c_argc, call_rets, nresults, &call_nrets) != 0) {
						status = -1;
						goto done;
					}
				} else if (self_v->type == LV_INSTANCE) {
					LVInstance *inst = self_v->u.inst;
					if (strcmp(m, "FindFirstChild") == 0 || strcmp(m, "findFirstChild") == 0) {
						const char *cname =
						    (c_argc >= 1 && m_args && m_args[0].type == LV_STR) ? m_args[0].u.str.ptr : "";
						int recursive = (c_argc >= 2 && m_args && lv_truthy(&m_args[1]));
						LVValue found = lv_nil();
						if (!recursive) {
							for (size_t k = 0; k < vm->inst_count; k++) {
								if (!vm->instances[k]->destroyed && vm->instances[k]->parent_id == inst->id &&
								    strcmp(vm->instances[k]->name, cname) == 0) {
									found.type = LV_INSTANCE;
									found.u.inst = vm->instances[k];
									break;
								}
							}
						} else {
							uint32_t queue[256];
							size_t qh = 0, qt = 0;
							queue[qt++] = inst->id;
							while (qh < qt && found.type == LV_NIL) {
								uint32_t pid = queue[qh++];
								for (size_t k = 0; k < vm->inst_count; k++) {
									if (!vm->instances[k]->destroyed && vm->instances[k]->parent_id == pid) {
										if (strcmp(vm->instances[k]->name, cname) == 0) {
											found.type = LV_INSTANCE;
											found.u.inst = vm->instances[k];
											break;
										}
										if (qt < 256) queue[qt++] = vm->instances[k]->id;
									}
								}
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, found);
					} else if (strcmp(m, "IsDescendantOf") == 0) {
						int is_desc = 0;
						if (c_argc >= 1 && m_args && m_args[0].type == LV_INSTANCE && m_args[0].u.inst) {
							uint32_t target = m_args[0].u.inst->id;
							uint32_t cur = inst->parent_id;
							int guard = 0;
							while (cur != 0 && guard++ < 256) {
								if (cur == target) {
									is_desc = 1;
									break;
								}
								uint32_t next = 0;
								for (size_t k = 0; k < vm->inst_count; k++) {
									if (vm->instances[k]->id == cur) {
										next = vm->instances[k]->parent_id;
										break;
									}
								}
								cur = next;
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_bool(is_desc));
					} else if (strcmp(m, "IsAncestorOf") == 0) {
						int is_anc = 0;
						if (c_argc >= 1 && m_args && m_args[0].type == LV_INSTANCE && m_args[0].u.inst) {
							uint32_t cur = m_args[0].u.inst->parent_id;
							int guard = 0;
							while (cur != 0 && guard++ < 256) {
								if (cur == inst->id) {
									is_anc = 1;
									break;
								}
								uint32_t next = 0;
								for (size_t k = 0; k < vm->inst_count; k++) {
									if (vm->instances[k]->id == cur) {
										next = vm->instances[k]->parent_id;
										break;
									}
								}
								cur = next;
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_bool(is_anc));
					} else if (strcmp(m, "ClearAllChildren") == 0) {
						for (size_t k = 0; k < vm->inst_count; k++) {
							if (!vm->instances[k]->destroyed && vm->instances[k]->parent_id == inst->id) {
								vm->instances[k]->parent_id = 0;
								vm->instances[k]->destroyed = 1;
								record_dom_op_prefix(vm);
								luau_sb_printf(&vm->dom_ops, "{\"op\":\"destroyInstance\",\"id\":%u}",
								               vm->instances[k]->id);
							}
						}
					} else if (strcmp(m, "FindFirstChildOfClass") == 0 || strcmp(m, "FindFirstChildWhichIsA") == 0 ||
					           strcmp(m, "WaitForChild") == 0) {
						const char *q =
						    (c_argc >= 1 && m_args && m_args[0].type == LV_STR) ? m_args[0].u.str.ptr : "";
						LVValue found = lv_nil();
						int by_wait = (strcmp(m, "WaitForChild") == 0);
						int by_which = (strcmp(m, "FindFirstChildWhichIsA") == 0);
						for (size_t k = 0; k < vm->inst_count; k++) {
							LVInstance *cand = vm->instances[k];
							if (cand->destroyed || cand->parent_id != inst->id) continue;
							int hit = 0;
							if (by_wait) {
								hit = (strcmp(cand->name, q) == 0);
							} else if (by_which) {
								hit = inst_is_a(cand, q);
							} else {
								hit = (strcmp(cand->class_name, q) == 0);
							}
							if (hit) {
								found.type = LV_INSTANCE;
								found.u.inst = cand;
								break;
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, found);
					} else if (strcmp(m, "FindFirstAncestor") == 0 || strcmp(m, "FindFirstAncestorOfClass") == 0 ||
					           strcmp(m, "FindFirstAncestorWhichIsA") == 0) {
						const char *aq =
						    (c_argc >= 1 && m_args && m_args[0].type == LV_STR) ? m_args[0].u.str.ptr : "";
						int by_cls = (strcmp(m, "FindFirstAncestorOfClass") == 0);
						int by_which = (strcmp(m, "FindFirstAncestorWhichIsA") == 0);
						LVValue found = lv_nil();
						uint32_t cur = inst->parent_id;
						int guard = 0;
						while (cur != 0 && guard++ < 256) {
							LVInstance *anc = NULL;
							for (size_t k = 0; k < vm->inst_count; k++) {
								if (vm->instances[k]->id == cur) {
									anc = vm->instances[k];
									break;
								}
							}
							if (!anc) break;
							int match = !anc->destroyed && (by_cls ? (strcmp(anc->class_name, aq) == 0)
							                                       : (by_which ? inst_is_a(anc, aq)
							                                                   : (strcmp(anc->name, aq) == 0)));
							if (match) {
								found.type = LV_INSTANCE;
								found.u.inst = anc;
								break;
							}
							cur = anc->parent_id;
						}
						(void)ret1(call_rets, nresults, &call_nrets, found);
					} else if (strcmp(m, "GetPropertyChangedSignal") == 0) {
						const char *prop =
						    (c_argc >= 1 && m_args && m_args[0].type == LV_STR) ? m_args[0].u.str.ptr : "";
						char skey[160];
						snprintf(skey, sizeof(skey), "__prop_sig_%s", prop);
						LVValue sig = tbl_get_str(inst->props, skey);
						if (sig.type == LV_NIL) {
							sig = make_signal(vm);
							(void)tbl_set_str(vm, inst->props, skey, &sig);
						}
						(void)ret1(call_rets, nresults, &call_nrets, sig);
					} else if (strcmp(m, "GetChildren") == 0 || strcmp(m, "children") == 0) {
						LVTable *arr = tbl_new(vm);
						int64_t ci = 1;
						for (size_t k = 0; k < vm->inst_count; k++) {
							if (!vm->instances[k]->destroyed && vm->instances[k]->parent_id == inst->id) {
								LVValue cv = lv_nil();
								cv.type = LV_INSTANCE;
								cv.u.inst = vm->instances[k];
								(void)tbl_set_int(vm, arr, ci++, &cv);
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_table(arr));
					} else if (strcmp(m, "GetDescendants") == 0) {
						LVTable *arr = tbl_new(vm);
						int64_t ci = 1;
						uint32_t queue[256];
						size_t qh = 0, qt = 0;
						queue[qt++] = inst->id;
						while (qh < qt) {
							uint32_t pid = queue[qh++];
							for (size_t k = 0; k < vm->inst_count; k++) {
								if (!vm->instances[k]->destroyed && vm->instances[k]->parent_id == pid) {
									LVValue cv = lv_nil();
									cv.type = LV_INSTANCE;
									cv.u.inst = vm->instances[k];
									(void)tbl_set_int(vm, arr, ci++, &cv);
									if (qt < 256) queue[qt++] = vm->instances[k]->id;
								}
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_table(arr));
					} else if (strcmp(m, "Fire") == 0) {
						LVValue ev = tbl_get_str(inst->props, "Event");
						if (ev.type == LV_TABLE) {
							LVValue fargs[LV_MAX_REGS];
							int fargc = c_argc + 1;
							if (fargc > LV_MAX_REGS) fargc = LV_MAX_REGS;
							fargs[0] = ev;
							for (int k = 0; k + 1 < fargc; k++) fargs[k + 1] = m_args[k];
							if (fn_signal_fire(vm, NULL, fargs, fargc, call_rets, nresults, &call_nrets) != 0) {
								status = -1;
								goto done;
							}
						}
					} else if (strcmp(m, "IsA") == 0) {
						const char *cls =
						    (c_argc >= 1 && m_args && m_args[0].type == LV_STR) ? m_args[0].u.str.ptr : "";
						(void)ret1(call_rets, nresults, &call_nrets, lv_bool(inst_is_a(inst, cls)));
					} else if (strcmp(m, "SetAttribute") == 0) {
						if (c_argc >= 2 && m_args && m_args[0].type == LV_STR) {
							(void)tbl_set_str(vm, inst->attrs, m_args[0].u.str.ptr, &m_args[1]);
						}
					} else if (strcmp(m, "GetAttribute") == 0) {
						LVValue av = lv_nil();
						if (c_argc >= 1 && m_args && m_args[0].type == LV_STR) {
							av = tbl_get_str(inst->attrs, m_args[0].u.str.ptr);
						}
						(void)ret1(call_rets, nresults, &call_nrets, av);
					} else if (strcmp(m, "GetAttributes") == 0) {
						LVTable *cp = tbl_new(vm);
						for (size_t k = 0; k < inst->attrs->count; k++) {
							(void)tbl_set_val(vm, cp, &inst->attrs->entries[k].key, &inst->attrs->entries[k].val);
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_table(cp));
					} else if (strcmp(m, "AddTag") == 0) {
						if (c_argc >= 1 && m_args && m_args[0].type == LV_STR) {
							LVValue tr = lv_bool(1);
							(void)tbl_set_str(vm, inst->tags, m_args[0].u.str.ptr, &tr);
						}
					} else if (strcmp(m, "RemoveTag") == 0) {
						if (c_argc >= 1 && m_args && m_args[0].type == LV_STR) {
							LVValue nv = lv_nil();
							(void)tbl_set_str(vm, inst->tags, m_args[0].u.str.ptr, &nv);
						}
					} else if (strcmp(m, "HasTag") == 0) {
						int has = 0;
						if (c_argc >= 1 && m_args && m_args[0].type == LV_STR) {
							LVValue tv = tbl_get_str(inst->tags, m_args[0].u.str.ptr);
							has = lv_truthy(&tv);
							lv_free(&tv);
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_bool(has));
					} else if (strcmp(m, "GetTags") == 0) {
						LVTable *arr = tbl_new(vm);
						int64_t ti = 1;
						for (size_t k = 0; k < inst->tags->count; k++) {
							if (lv_truthy(&inst->tags->entries[k].val)) {
								(void)tbl_set_int(vm, arr, ti++, &inst->tags->entries[k].key);
							}
						}
						(void)ret1(call_rets, nresults, &call_nrets, lv_table(arr));
					} else if (strcmp(m, "Clone") == 0 || strcmp(m, "clone") == 0) {
						LVInstance *cl_i = vm_create_instance(vm, inst->class_name);
						LVValue cv = lv_nil();
						if (cl_i) {
							snprintf(cl_i->name, sizeof(cl_i->name), "%s", inst->name);
							for (size_t k = 0; k < inst->props->count; k++) {
								(void)tbl_set_val(vm, cl_i->props, &inst->props->entries[k].key,
								                  &inst->props->entries[k].val);
							}
							for (size_t k = 0; k < inst->attrs->count; k++) {
								(void)tbl_set_val(vm, cl_i->attrs, &inst->attrs->entries[k].key,
								                  &inst->attrs->entries[k].val);
							}
							for (size_t k = 0; k < inst->tags->count; k++) {
								(void)tbl_set_val(vm, cl_i->tags, &inst->tags->entries[k].key,
								                  &inst->tags->entries[k].val);
							}
							cv.type = LV_INSTANCE;
							cv.u.inst = cl_i;
						}
						(void)ret1(call_rets, nresults, &call_nrets, cv);
					} else if (strcmp(m, "Destroy") == 0 || strcmp(m, "remove") == 0) {
						inst->parent_id = 0;
						inst->destroyed = 1;
						record_dom_op_prefix(vm);
						luau_sb_printf(&vm->dom_ops, "{\"op\":\"destroyInstance\",\"id\":%u}", inst->id);
					} else if (strcmp(m, "GetFullName") == 0) {
						(void)ret1(call_rets, nresults, &call_nrets, lv_str(inst->name));
					} else {
						record_dom_op_prefix(vm);
						luau_sb_append(&vm->dom_ops, "{\"op\":\"methodCall\",\"method\":");
						luau_sb_append_json_str(&vm->dom_ops, m);
						luau_sb_append(&vm->dom_ops, "}");
					}
				} else if (self_v->type == LV_SERVICE) {
					record_dom_op_prefix(vm);
					luau_sb_append(&vm->dom_ops, "{\"op\":\"methodCall\",\"method\":");
					luau_sb_append_json_str(&vm->dom_ops, m);
					luau_sb_append(&vm->dom_ops, "}");
				} else {
					vm_set_error(vm, "attempt to call missing method '%s'", m);
					status = -1;
					goto done;
				}
			} else {
				int c_argc = (ins->b == 0) ? (top - (int)ins->a - 1) : (int)(ins->b - 1);
				if (c_argc < 0) c_argc = 0;
				if ((int)ins->a + 1 + c_argc > LV_MAX_REGS) c_argc = LV_MAX_REGS - (int)ins->a - 1;
				LVValue *c_args = ((int)ins->a + 1 < LV_MAX_REGS) ? &regs[ins->a + 1] : NULL;
				if (call_value(vm, &regs[ins->a], c_args, c_argc, call_rets, nresults, &call_nrets, depth) != 0) {
					status = -1;
					goto done;
				}
			}

			if (ins->c == 0) {
				for (int i = 0; i < call_nrets && (int)ins->a + i < LV_MAX_REGS; i++) {
					lv_assign(&regs[ins->a + i], call_rets[i]);
				}
				for (int i = LV_MAX_REGS - (int)ins->a; i < call_nrets; i++) {
					if (i >= 0) lv_free(&call_rets[i]);
				}
				top = (int)ins->a + call_nrets;
			} else {
				int want = (int)(ins->c - 1);
				for (int i = 0; i < want && (int)ins->a + i < LV_MAX_REGS; i++) {
					if (i < call_nrets) {
						lv_assign(&regs[ins->a + i], call_rets[i]);
					} else {
						lv_free(&regs[ins->a + i]);
					}
				}
				for (int i = want; i < call_nrets; i++) lv_free(&call_rets[i]);
				top = p->maxstack;
			}
			idx++;
			break;
		}
		case VOP_ADD:
		case VOP_SUB:
		case VOP_MUL:
		case VOP_DIV:
		case VOP_MOD:
		case VOP_POW:
		case VOP_IDIV: {
			LVValue res = lv_nil();
			if (vm_binop(vm, ins->op, &regs[ins->b], &regs[ins->c], &res, depth) != 0) {
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_ADDK:
		case VOP_SUBK:
		case VOP_MULK:
		case VOP_DIVK:
		case VOP_MODK:
		case VOP_POWK:
		case VOP_IDIVK: {
			LVValue kv = const_to_lv(vm, p, ins->c);
			LVValue res = lv_nil();
			int rc = vm_binop(vm, ins->op, &regs[ins->b], &kv, &res, depth);
			lv_free(&kv);
			if (rc != 0) {
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_SUBRK:
		case VOP_DIVRK: {
			LVValue kv = const_to_lv(vm, p, ins->b);
			LVValue res = lv_nil();
			int rc = vm_binop(vm, ins->op, &kv, &regs[ins->c], &res, depth);
			lv_free(&kv);
			if (rc != 0) {
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_AND: {
			LVValue res = lv_truthy(&regs[ins->b]) ? lv_dup(&regs[ins->c]) : lv_dup(&regs[ins->b]);
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_OR: {
			LVValue res = lv_truthy(&regs[ins->b]) ? lv_dup(&regs[ins->b]) : lv_dup(&regs[ins->c]);
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_ANDK: {
			LVValue res = lv_truthy(&regs[ins->b]) ? const_to_lv(vm, p, ins->c) : lv_dup(&regs[ins->b]);
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_ORK: {
			LVValue res = lv_truthy(&regs[ins->b]) ? lv_dup(&regs[ins->b]) : const_to_lv(vm, p, ins->c);
			lv_assign(&regs[ins->a], res);
			idx++;
			break;
		}
		case VOP_CONCAT: {
			if (ins->b > ins->c) {
				lv_assign(&regs[ins->a], lv_str(""));
				idx++;
				break;
			}
			LVValue acc = lv_dup(&regs[ins->c]);
			for (int r = (int)ins->c - 1; r >= (int)ins->b; r--) {
				const LVValue *lhs = &regs[r];
				if ((lhs->type == LV_STR || lhs->type == LV_NUM) && (acc.type == LV_STR || acc.type == LV_NUM)) {
					LuauStrBuf sb;
					luau_sb_init(&sb);
					if (lhs->type == LV_STR) {
						luau_sb_append_len(&sb, lhs->u.str.ptr, lhs->u.str.len);
					} else {
						char nbuf[64];
						lv_to_cstr(lhs, nbuf, sizeof(nbuf));
						luau_sb_append(&sb, nbuf);
					}
					if (acc.type == LV_STR) {
						luau_sb_append_len(&sb, acc.u.str.ptr, acc.u.str.len);
					} else {
						char nbuf[64];
						lv_to_cstr(&acc, nbuf, sizeof(nbuf));
						luau_sb_append(&sb, nbuf);
					}
					lv_assign(&acc, lv_str_len(sb.data ? sb.data : "", sb.len));
					luau_sb_free(&sb);
				} else {
					LVValue mm = find_metamethod(lhs, &acc, "__concat");
					if (mm.type == LV_NIL) {
						lv_free(&acc);
						vm_set_error(vm, "attempt to concatenate invalid values");
						status = -1;
						goto done;
					}
					LVValue cargs[2] = {*lhs, acc};
					LVValue cret = lv_nil();
					int cnr = 0;
					int rc = call_value(vm, &mm, cargs, 2, &cret, 1, &cnr, depth);
					lv_free(&mm);
					if (rc != 0) {
						lv_free(&acc);
						status = -1;
						goto done;
					}
					lv_assign(&acc, cnr > 0 ? cret : lv_nil());
				}
			}
			lv_assign(&regs[ins->a], acc);
			idx++;
			break;
		}
		case VOP_NOT:
			lv_assign(&regs[ins->a], lv_bool(!lv_truthy(&regs[ins->b])));
			idx++;
			break;
		case VOP_MINUS: {
			double a = 0.0;
			if (lv_to_number(&regs[ins->b], &a)) {
				lv_assign(&regs[ins->a], lv_num(-a));
			} else if (regs[ins->b].type == LV_VECTOR) {
				lv_assign(&regs[ins->a],
				          lv_vec(-regs[ins->b].u.vec.x, -regs[ins->b].u.vec.y, -regs[ins->b].u.vec.z));
			} else {
				LVValue mm = find_metamethod(&regs[ins->b], NULL, "__unm");
				if (mm.type == LV_NIL) {
					vm_set_error(vm, "attempt to negate non-number value");
					status = -1;
					goto done;
				}
				LVValue cret = lv_nil();
				int cnr = 0;
				int rc = call_value(vm, &mm, &regs[ins->b], 1, &cret, 1, &cnr, depth);
				lv_free(&mm);
				if (rc != 0) {
					status = -1;
					goto done;
				}
				lv_assign(&regs[ins->a], cnr > 0 ? cret : lv_nil());
			}
			idx++;
			break;
		}
		case VOP_LENGTH: {
			if (regs[ins->b].type == LV_STR) {
				lv_assign(&regs[ins->a], lv_num((double)regs[ins->b].u.str.len));
			} else if (regs[ins->b].type == LV_TABLE) {
				LVValue mm = find_metamethod(&regs[ins->b], NULL, "__len");
				if (mm.type != LV_NIL) {
					LVValue cret = lv_nil();
					int cnr = 0;
					int rc = call_value(vm, &mm, &regs[ins->b], 1, &cret, 1, &cnr, depth);
					lv_free(&mm);
					if (rc != 0) {
						status = -1;
						goto done;
					}
					lv_assign(&regs[ins->a], cnr > 0 ? cret : lv_num(0.0));
				} else {
					lv_assign(&regs[ins->a], lv_num((double)tbl_len(regs[ins->b].u.tbl)));
				}
			} else if (regs[ins->b].type == LV_BUFFER) {
				lv_assign(&regs[ins->a], lv_num((double)regs[ins->b].u.buf->len));
			} else {
				vm_set_error(vm, "attempt to get length of invalid value");
				status = -1;
				goto done;
			}
			idx++;
			break;
		}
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
		case VOP_JUMPIFEQ:
		case VOP_JUMPIFNOTEQ: {
			uint32_t rb = ins->aux & 0xFFu;
			int eq = 0;
			if (vm_eq_val(vm, &regs[ins->a], &regs[rb], &eq, depth) != 0) {
				status = -1;
				goto done;
			}
			int cond = (ins->op == VOP_JUMPIFEQ) ? eq : !eq;
			int64_t tgt = luau_insn_target_pc(ins);
			if (cond && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_JUMPIFLT:
		case VOP_JUMPIFNOTLT: {
			uint32_t rb = ins->aux & 0xFFu;
			int res = 0;
			if (vm_lt_val(vm, &regs[ins->a], &regs[rb], &res, depth) != 0) {
				status = -1;
				goto done;
			}
			int cond = (ins->op == VOP_JUMPIFLT) ? res : !res;
			int64_t tgt = luau_insn_target_pc(ins);
			if (cond && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_JUMPIFLE:
		case VOP_JUMPIFNOTLE: {
			uint32_t rb = ins->aux & 0xFFu;
			int res = 0;
			if (vm_le_val(vm, &regs[ins->a], &regs[rb], &res, depth) != 0) {
				status = -1;
				goto done;
			}
			int cond = (ins->op == VOP_JUMPIFLE) ? res : !res;
			int64_t tgt = luau_insn_target_pc(ins);
			if (cond && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_JUMPXEQKNIL:
		case VOP_JUMPXEQKB:
		case VOP_JUMPXEQKN:
		case VOP_JUMPXEQKS: {
			int inv = (ins->aux >> 31) != 0;
			uint32_t kv_idx = ins->aux & 0xFFFFFFu;
			int eq = 0;
			if (ins->op == VOP_JUMPXEQKNIL) {
				eq = (regs[ins->a].type == LV_NIL);
			} else if (ins->op == VOP_JUMPXEQKB) {
				int bval = (ins->aux & 1u) != 0;
				eq = (regs[ins->a].type == LV_BOOL && regs[ins->a].u.b == bval);
			} else {
				LVValue kv = const_to_lv(vm, p, kv_idx);
				eq = lv_raw_eq(&regs[ins->a], &kv);
				lv_free(&kv);
			}
			int cond = inv ? !eq : eq;
			int64_t tgt = luau_insn_target_pc(ins);
			if (cond && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_FORNPREP: {
			/* Luau layout: R(A)=limit, R(A+1)=step, R(A+2)=index */
			if ((int)ins->a + 2 >= LV_MAX_REGS) {
				vm_set_error(vm, "register overflow in FORNPREP");
				status = -1;
				goto done;
			}
			double lim = 0, step = 0, init = 0;
			if (!lv_to_number(&regs[ins->a], &lim) || !lv_to_number(&regs[ins->a + 1], &step) ||
			    !lv_to_number(&regs[ins->a + 2], &init)) {
				vm_set_error(vm, "invalid numeric 'for' bounds");
				status = -1;
				goto done;
			}
			lv_assign(&regs[ins->a], lv_num(lim));
			lv_assign(&regs[ins->a + 1], lv_num(step));
			lv_assign(&regs[ins->a + 2], lv_num(init));
			int skip = (step > 0.0) ? !(init <= lim) : !(lim <= init);
			int64_t tgt = luau_insn_target_pc(ins);
			if (skip && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_FORNLOOP: {
			if ((int)ins->a + 2 >= LV_MAX_REGS) {
				vm_set_error(vm, "register overflow in FORNLOOP");
				status = -1;
				goto done;
			}
			double lim = regs[ins->a].u.num;
			double step = regs[ins->a + 1].u.num;
			double cur = regs[ins->a + 2].u.num + step;
			regs[ins->a + 2].u.num = cur;
			int cont = (step > 0.0) ? (cur <= lim) : (lim <= cur);
			int64_t tgt = luau_insn_target_pc(ins);
			if (cont && pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_FORGPREP: {
			if (regs[ins->a].type == LV_TABLE && regs[ins->a].u.tbl && regs[ins->a].u.tbl->metatable) {
				LVValue it = tbl_get_str(regs[ins->a].u.tbl->metatable, "__iter");
				if (it.type != LV_NIL) {
					LVValue irets[3];
					int inr = 0;
					int rc = call_value(vm, &it, &regs[ins->a], 1, irets, 3, &inr, depth);
					lv_free(&it);
					if (rc != 0) {
						status = -1;
						goto done;
					}
					for (int k = 0; k < 3 && (int)ins->a + k < LV_MAX_REGS; k++) {
						if (k < inr)
							lv_assign(&regs[ins->a + k], irets[k]);
						else
							lv_free(&regs[ins->a + k]);
					}
				}
			}
			int64_t tgt = luau_insn_target_pc(ins);
			if (pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_FORGPREP_INEXT:
		case VOP_FORGPREP_NEXT: {
			int64_t tgt = luau_insn_target_pc(ins);
			if (pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
				idx = (size_t)pc_map[tgt];
			} else {
				idx++;
			}
			break;
		}
		case VOP_FORGLOOP: {
			int nvars = (int)(ins->aux & 0xFFu);
			if ((int)ins->a + 3 + nvars > LV_MAX_REGS) {
				vm_set_error(vm, "register overflow in FORGLOOP");
				status = -1;
				goto done;
			}
			LVValue iter_rets[LV_MAX_MULTI_RET];
			int iter_nrets = 0;
			int want = nvars > LV_MAX_MULTI_RET ? LV_MAX_MULTI_RET : nvars;
			int is_callable_tbl = 0;
			if (regs[ins->a].type == LV_TABLE && regs[ins->a].u.tbl && regs[ins->a].u.tbl->metatable) {
				LVValue mc = tbl_get_str(regs[ins->a].u.tbl->metatable, "__call");
				is_callable_tbl = (mc.type != LV_NIL);
				lv_free(&mc);
			}
			if (regs[ins->a].type == LV_TABLE && !is_callable_tbl) {
				/* Luau generalized iteration: R(A) is a non-callable table directly */
				LVValue nk, nv;
				if (tbl_next(regs[ins->a].u.tbl, &regs[ins->a + 2], &nk, &nv)) {
					if (want >= 1)
						iter_rets[iter_nrets++] = nk;
					else
						lv_free(&nk);
					if (want >= 2)
						iter_rets[iter_nrets++] = nv;
					else
						lv_free(&nv);
				}
			} else {
				LVValue iter_args[2] = {regs[ins->a + 1], regs[ins->a + 2]};
				if (call_value(vm, &regs[ins->a], iter_args, 2, iter_rets, want, &iter_nrets, depth) != 0) {
					status = -1;
					goto done;
				}
			}
			if (iter_nrets > 0 && iter_rets[0].type != LV_NIL) {
				lv_assign(&regs[ins->a + 2], lv_dup(&iter_rets[0]));
				for (int i = 0; i < nvars; i++) {
					if (i < iter_nrets) {
						lv_assign(&regs[ins->a + 3 + i], iter_rets[i]);
					} else {
						lv_free(&regs[ins->a + 3 + i]);
					}
				}
				int64_t tgt = luau_insn_target_pc(ins);
				if (pc_map && tgt >= 0 && (uint32_t)tgt <= p->sizecode && pc_map[tgt] >= 0) {
					idx = (size_t)pc_map[tgt];
				} else {
					idx++;
				}
			} else {
				for (int i = 0; i < iter_nrets; i++) lv_free(&iter_rets[i]);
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
			uint8_t nups = (cpid < vm->bc.proto_count) ? vm->bc.protos[cpid].nups : 0;
			LVClosure *ncl = closure_new(vm, cpid, nups);
			idx++;
			for (uint8_t u = 0; u < nups && idx < icnt && insns[idx].op == VOP_CAPTURE; u++, idx++) {
				const LuauInsn *cap = &insns[idx];
				if (!ncl) continue;
				if (cap->a == 0) { /* LCT_VAL */
					LVUpval *uv = upval_new(vm, NULL);
					if (uv) {
						uv->closed = lv_dup(&regs[cap->b]);
						uv->location = &uv->closed;
						ncl->upvals[u] = uv;
					}
				} else if (cap->a == 1) { /* LCT_REF */
					ncl->upvals[u] = find_or_create_open_upval(vm, &open_upvals, &regs[cap->b]);
				} else if (cap->a == 2) { /* LCT_UPVAL */
					if (cap->b < cl->nups && cl->upvals) {
						ncl->upvals[u] = cl->upvals[cap->b];
					}
				}
			}
			LVValue cv = lv_nil();
			if (ncl) {
				cv.type = LV_CLOSURE;
				cv.u.closure = ncl;
			}
			lv_assign(&regs[ins->a], cv);
			break;
		}
		case VOP_CAPTURE:
			idx++;
			break;
		case VOP_GETVARARGS: {
			int want = (ins->b == 0) ? nvarargs : (int)(ins->b - 1);
			for (int i = 0; i < want && (int)ins->a + i < LV_MAX_REGS; i++) {
				if (i < nvarargs && varargs) {
					lv_assign(&regs[ins->a + i], lv_dup(&varargs[i]));
				} else {
					lv_free(&regs[ins->a + i]);
				}
			}
			if (ins->b == 0) top = (int)ins->a + nvarargs;
			idx++;
			break;
		}
		case VOP_RETURN: {
			int nret = (ins->b == 0) ? (top - (int)ins->a) : (int)(ins->b - 1);
			if (nret < 0) nret = 0;
			int n = 0;
			for (int i = 0; i < nret && n < max_rets && (int)ins->a + i < LV_MAX_REGS; i++) {
				rets[n++] = lv_dup(&regs[ins->a + i]);
			}
			*out_nrets = n;
			goto done;
		}
		default:
			idx++;
			break;
		}
	}

done:
	close_open_upvals(&open_upvals, &regs[0]);
	for (int i = 0; i < LV_MAX_REGS; i++) lv_free(&regs[i]);
	free(pc_map);
	free(insns);
	vm->call_depth--;
	if (status != 0) vm_append_trace(vm, pname, last_pc);
	return status;
}

HW_VM_EXPORT LuauVM *luau_vm_new(void) {
	LuauVM *vm = (LuauVM *)calloc(1, sizeof(LuauVM));
	if (!vm) return NULL;
	vm->next_inst_id = 1;
	vm->step_limit = 200000;
	vm->rng_state = 0x2545F4914F6CDD1DULL;
	luau_sb_init(&vm->dom_ops);
	luau_sb_init(&vm->output);
	init_globals(vm);
	return vm;
}

HW_VM_EXPORT void luau_vm_free(LuauVM *vm) {
	if (!vm) return;
	if (vm->loaded) luau_bc_free(&vm->bc);
	for (size_t i = 0; i < vm->inst_count; i++) {
		free(vm->instances[i]);
	}
	free(vm->instances);
	for (size_t i = 0; i < vm->svc_count; i++) free(vm->services[i]);
	free(vm->services);
	for (size_t i = 0; i < vm->tbl_count; i++) {
		LVTable *t = vm->tables[i];
		if (!t) continue;
		for (size_t j = 0; j < t->count; j++) {
			lv_free(&t->entries[j].key);
			lv_free(&t->entries[j].val);
		}
		free(t->entries);
		free(t);
	}
	free(vm->tables);
	for (size_t i = 0; i < vm->buf_count; i++) {
		if (vm->buffers[i]) {
			free(vm->buffers[i]->data);
			free(vm->buffers[i]);
		}
	}
	free(vm->buffers);
	for (size_t i = 0; i < vm->upval_count; i++) {
		if (vm->upvals[i]) {
			lv_free(&vm->upvals[i]->closed);
			free(vm->upvals[i]);
		}
	}
	free(vm->upvals);
	for (size_t i = 0; i < vm->closure_count; i++) {
		if (vm->closures[i]) {
			free(vm->closures[i]->upvals);
			free(vm->closures[i]);
		}
	}
	free(vm->closures);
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
		vm->has_error = 1;
		return -1;
	}
	vm->loaded = 1;
	vm->has_error = 0;
	vm->error[0] = '\0';
	return (int)vm->bc.mainid;
}

static int parse_args_json(const char *json, LVValue *out_args, int max_args) {
	if (!json) return 0;
	const char *p = json;
	while (*p && isspace((unsigned char)*p)) p++;
	if (*p != '[') return 0;
	p++;
	int argc = 0;
	while (*p && argc < max_args) {
		while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
		if (*p == ']' || *p == '\0') break;
		if (*p == '"') {
			p++;
			LuauStrBuf sb;
			luau_sb_init(&sb);
			while (*p && *p != '"') {
				if (*p == '\\' && p[1]) {
					p++;
					char ch = *p;
					if (ch == 'n')
						ch = '\n';
					else if (ch == 't')
						ch = '\t';
					else if (ch == 'r')
						ch = '\r';
					luau_sb_append_len(&sb, &ch, 1);
				} else {
					luau_sb_append_len(&sb, p, 1);
				}
				p++;
			}
			if (*p == '"') p++;
			out_args[argc++] = lv_str_len(sb.data ? sb.data : "", sb.len);
			luau_sb_free(&sb);
		} else if (strncmp(p, "true", 4) == 0) {
			out_args[argc++] = lv_bool(1);
			p += 4;
		} else if (strncmp(p, "false", 5) == 0) {
			out_args[argc++] = lv_bool(0);
			p += 5;
		} else if (strncmp(p, "null", 4) == 0) {
			out_args[argc++] = lv_nil();
			p += 4;
		} else {
			char *endp = NULL;
			double d = strtod(p, &endp);
			if (endp && endp != p) {
				out_args[argc++] = lv_num(d);
				p = endp;
			} else {
				while (*p && *p != ',' && *p != ']') p++;
			}
		}
	}
	return argc;
}

HW_VM_EXPORT char *luau_vm_call(LuauVM *vm, int proto_id, const char *args_json) {
	LuauStrBuf out;
	luau_sb_init(&out);
	if (!vm || !vm->loaded) {
		luau_sb_append(&out, "{\"ok\":false,\"error\":\"no bytecode loaded\"}");
		return out.data;
	}
	if (proto_id < 0 || (uint32_t)proto_id >= vm->bc.proto_count) {
		luau_sb_append(&out, "{\"ok\":false,\"error\":\"invalid proto id\"}");
		return out.data;
	}
	vm->steps_used = 0;
	vm->call_depth = 0;
	vm->has_error = 0;
	vm->error[0] = '\0';

	LVValue call_args[32];
	int argc = parse_args_json(args_json, call_args, 32);

	LVClosure *main_cl = closure_new(vm, (uint32_t)proto_id, vm->bc.protos[proto_id].nups);
	LVValue ret = lv_nil();
	int nrets = 0;
	int rc = exec_closure(vm, main_cl, call_args, argc, &ret, 1, &nrets, 0);
	for (int i = 0; i < argc; i++) lv_free(&call_args[i]);
	char rbuf[256];
	lv_to_cstr(nrets > 0 ? &ret : NULL, rbuf, sizeof(rbuf));
	lv_free(&ret);

	luau_sb_printf(&out, "{\"ok\":%s,\"steps\":%u,\"result\":", rc == 0 ? "true" : "false", vm->steps_used);
	luau_sb_append_json_str(&out, rbuf);
	if (rc != 0 && vm->error[0]) {
		luau_sb_append(&out, ",\"error\":");
		luau_sb_append_json_str(&out, vm->error);
	}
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

/* Extract the first quoted string inside fnName("...") starting at pos, respecting ident boundaries. */
static const char *scan_call_str(const char *p, const char *end, const char *needle, char *out, size_t cap) {
	const char *base = p;
	size_t nlen = strlen(needle);
	while (p + nlen < end) {
		const char *hit = strstr(p, needle);
		if (!hit || hit >= end) return NULL;
		const char *arg = hit + nlen;
		if ((hit == base || !is_ident_char((unsigned char)hit[-1])) && parse_quoted_arg(arg, end, out, cap)) {
			return arg;
		}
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

	/* Capture print("...") / warn("...") calls in source mode */
	p = copy;
	while ((p = scan_call_str(p, end, "print(", arg, sizeof(arg))) != NULL) {
		record_output(vm, arg);
		p++;
	}
	p = copy;
	while ((p = scan_call_str(p, end, "warn(", arg, sizeof(arg))) != NULL) {
		record_output(vm, arg);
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
			size_t emitted = 0;
			for (size_t j = 0; j < inst->props->count; j++) {
				if (inst->props->entries[j].key.type != LV_STR) continue;
				if (emitted > 0) luau_sb_append(&out, ",");
				luau_sb_append_json_str(&out, inst->props->entries[j].key.u.str.ptr);
				luau_sb_append(&out, ":");
				char vbuf[256];
				lv_to_cstr(&inst->props->entries[j].val, vbuf, sizeof(vbuf));
				luau_sb_append_json_str(&out, vbuf);
				emitted++;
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
