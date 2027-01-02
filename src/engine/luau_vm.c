/*
 * src/engine/luau_vm.c - sandboxed, deterministic Luau-subset interpreter.
 *
 * Implements a complete lexer, recursive-descent parser (with Luau type-annotation skipping,
 * compound assignment, continue, and if-then-else expressions), read-only AST program, tracked
 * heap allocator with hard memory cap, hard CPU-step budget, lexical closures, metatables, and
 * a deterministic stdlib (math/string/table, zero -lm, zero os/io/require/wall-clock access).
 */
#include "luau_vm.h"

#include <ctype.h>
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PARSE_DEPTH 64
#define MAX_CALL_DEPTH  64
#define MAX_RET_VALS    8
#define MAX_CALL_ARGS   32
#define MAX_OUT_BUF     (64u * 1024u)
#define LUAU_PI         3.14159265358979323846
#define LUAU_TWO_PI     6.28318530717958647692
#define LUAU_HALF_PI    1.57079632679489661923

// ---- Deterministic math helpers (no -lm dependency) -------------------------------------------

static int is_nan_d(double x) {
	return x != x;
}

static int is_inf_d(double x) {
	return !is_nan_d(x) && (x > DBL_MAX || x < -DBL_MAX);
}

static double abs_d(double x) {
	return x < 0.0 ? -x : x;
}

double hw_luau_floor(double x) {
	if (is_nan_d(x) || is_inf_d(x)) return x;
	if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
	int64_t i = (int64_t)x;
	double d = (double)i;
	if (d > x) d -= 1.0;
	return d;
}

double hw_luau_ceil(double x) {
	if (is_nan_d(x) || is_inf_d(x)) return x;
	if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
	int64_t i = (int64_t)x;
	double d = (double)i;
	if (d < x) d += 1.0;
	return d;
}

double hw_luau_fmod(double x, double y) {
	if (y == 0.0 || is_nan_d(x) || is_nan_d(y) || is_inf_d(x)) return 0.0 / 0.0;
	if (is_inf_d(y)) return x;
	double q = x / y;
	double trunc_q = q >= 0.0 ? hw_luau_floor(q) : hw_luau_ceil(q);
	return x - trunc_q * y;
}

double hw_luau_sqrt(double x) {
	if (x < 0.0 || is_nan_d(x)) return 0.0 / 0.0;
	if (x == 0.0 || is_inf_d(x)) return x;
	double g = x >= 1.0 ? x * 0.5 : 1.0;
	// Fast exponent scaling via repeated halving/doubling for extreme magnitudes.
	double scale = 1.0;
	double v = x;
	while (v > 4.0) {
		v *= 0.25;
		scale *= 2.0;
	}
	while (v < 0.25) {
		v *= 4.0;
		scale *= 0.5;
	}
	g = 0.5 * (v + 1.0);
	for (int i = 0; i < 12; i++) g = 0.5 * (g + v / g);
	return g * scale;
}

static double reduce_angle(double x) {
	if (is_nan_d(x) || is_inf_d(x)) return 0.0 / 0.0;
	double k = hw_luau_floor((x + LUAU_PI) / LUAU_TWO_PI);
	return x - k * LUAU_TWO_PI;
}

double hw_luau_sin(double x) {
	x = reduce_angle(x);
	if (is_nan_d(x)) return x;
	if (x > LUAU_HALF_PI) x = LUAU_PI - x;
	if (x < -LUAU_HALF_PI) x = -LUAU_PI - x;
	double x2 = x * x;
	double term = x;
	double sum = x;
	for (int n = 1; n <= 9; n++) {
		term = -term * x2 / (double)((2 * n) * (2 * n + 1));
		sum += term;
	}
	return sum;
}

double hw_luau_cos(double x) {
	return hw_luau_sin(x + LUAU_HALF_PI);
}

double hw_luau_tan(double x) {
	double c = hw_luau_cos(x);
	if (c == 0.0) return 0.0 / 0.0;
	return hw_luau_sin(x) / c;
}

static double atan_unit(double z) {
	// |z| <= 1, using range reduction around tan(pi/12) for fast convergence.
	int neg = z < 0.0;
	if (neg) z = -z;
	double offset = 0.0;
	if (z > 0.2679491924311227) {
		// tan(pi/6) = 1/sqrt(3)
		const double sq3 = 1.7320508075688772;
		z = (sq3 * z - 1.0) / (sq3 + z);
		offset = LUAU_PI / 6.0;
	}
	double z2 = z * z;
	double term = z;
	double sum = z;
	for (int n = 1; n <= 12; n++) {
		term = -term * z2;
		sum += term / (double)(2 * n + 1);
	}
	double r = offset + sum;
	return neg ? -r : r;
}

static double atan_d(double x) {
	if (is_nan_d(x)) return x;
	if (x > 1.0) return LUAU_HALF_PI - atan_unit(1.0 / x);
	if (x < -1.0) return -LUAU_HALF_PI - atan_unit(1.0 / x);
	return atan_unit(x);
}

double hw_luau_atan2(double y, double x) {
	if (is_nan_d(x) || is_nan_d(y)) return 0.0 / 0.0;
	if (x > 0.0) return atan_d(y / x);
	if (x < 0.0 && y >= 0.0) return atan_d(y / x) + LUAU_PI;
	if (x < 0.0 && y < 0.0) return atan_d(y / x) - LUAU_PI;
	if (x == 0.0 && y > 0.0) return LUAU_HALF_PI;
	if (x == 0.0 && y < 0.0) return -LUAU_HALF_PI;
	return 0.0;
}

static double exp_d(double x) {
	if (is_nan_d(x)) return x;
	if (x > 709.0) return 1.0 / 0.0;
	if (x < -745.0) return 0.0;
	const double ln2 = 0.693147180559945309417;
	int k = (int)hw_luau_floor(x / ln2 + 0.5);
	double r = x - (double)k * ln2;
	double term = 1.0;
	double sum = 1.0;
	for (int i = 1; i <= 18; i++) {
		term = term * r / (double)i;
		sum += term;
	}
	if (k > 0) {
		for (int i = 0; i < k; i++) sum *= 2.0;
	} else if (k < 0) {
		for (int i = 0; i < -k; i++) sum *= 0.5;
	}
	return sum;
}

static double log_d(double x) {
	if (x < 0.0 || is_nan_d(x)) return 0.0 / 0.0;
	if (x == 0.0) return -1.0 / 0.0;
	if (is_inf_d(x)) return x;
	const double ln2 = 0.693147180559945309417;
	int k = 0;
	while (x >= 2.0) {
		x *= 0.5;
		k++;
	}
	while (x < 0.5) {
		x *= 2.0;
		k--;
	}
	// ln(x) = 2 * (y + y^3/3 + y^5/5 + ...), y = (x-1)/(x+1)
	double y = (x - 1.0) / (x + 1.0);
	double y2 = y * y;
	double term = y;
	double sum = y;
	for (int n = 1; n <= 16; n++) {
		term *= y2;
		sum += term / (double)(2 * n + 1);
	}
	return 2.0 * sum + (double)k * ln2;
}

double hw_luau_pow(double base, double exponent) {
	if (exponent == 0.0) return 1.0;
	if (base == 1.0) return 1.0;
	if (is_nan_d(base) || is_nan_d(exponent)) return 0.0 / 0.0;
	if (base == 0.0) return exponent > 0.0 ? 0.0 : (1.0 / 0.0);
	double int_e = hw_luau_floor(exponent);
	if (int_e == exponent && abs_d(exponent) <= 1024.0) {
		int64_t n = (int64_t)int_e;
		int neg = n < 0;
		uint64_t un = neg ? (uint64_t)(-n) : (uint64_t)n;
		double res = 1.0;
		double b = base;
		while (un > 0) {
			if (un & 1u) res *= b;
			b *= b;
			un >>= 1;
		}
		return neg ? (1.0 / res) : res;
	}
	if (base < 0.0) return 0.0 / 0.0;
	return exp_d(exponent * log_d(base));
}

// ---- Heap objects & VM struct -----------------------------------------------------------------

typedef enum obj_kind {
	OBJ_STR = 1,
	OBJ_TABLE = 2,
	OBJ_FUNC = 3,
	OBJ_ENV = 4
} obj_kind;

typedef struct luau_obj {
	struct luau_obj *next;
	obj_kind kind;
} luau_obj;

struct hw_luau_str {
	luau_obj hdr;
	size_t len;
	uint64_t hash;
	char data[1]; // flexible tail allocated as sizeof(hw_luau_str) + len
};

typedef struct table_entry {
	hw_luau_val key;
	hw_luau_val val;
} table_entry;

struct hw_luau_table {
	luau_obj hdr;
	table_entry *entries;
	size_t count;
	size_t cap;
	hw_luau_table *mt;
	int frozen;
};

typedef struct env_slot {
	char *name;
	size_t name_len;
	hw_luau_val val;
} env_slot;

typedef struct luau_env {
	luau_obj hdr;
	struct luau_env *parent;
	env_slot *slots;
	size_t count;
	size_t cap;
} luau_env;

typedef struct ast_node ast_node;

struct hw_luau_func {
	luau_obj hdr;
	const ast_node *fn_node;
	luau_env *closure;
	hw_luau_table *fenv;
	int owns_node;
};

typedef struct owned_prog {
	hw_luau_program *prog;
	struct owned_prog *next;
} owned_prog;

#define HW_LUAU_MAX_YIELDED_THREADS 256

typedef struct delayed_thread {
	uint64_t id;
	double wake_time;
	hw_luau_val fn;
	hw_luau_val args[MAX_CALL_ARGS];
	int nargs;
	int cancelled;
	struct delayed_thread *next;
} delayed_thread;

struct hw_luau_vm {
	uint64_t step_budget;
	uint64_t steps_used;
	size_t mem_limit;
	size_t mem_used;
	uint64_t rng_state;

	uint64_t tick;
	double dt;
	double sim_time;

	int call_depth;
	int resume_depth;
	uint64_t next_thread_id;
	hw_luau_err status;
	char err[256];

	hw_luau_print_fn print_cb;
	void *print_ctx;
	char *output;
	size_t output_len;
	size_t output_cap;

	luau_obj *objs;
	hw_luau_table *globals;
	hw_luau_table *active_fenv;
	owned_prog *owned_progs;
	delayed_thread *delayed_head;
	size_t delayed_count;

	void *host_ctx;
	void (*host_free)(hw_luau_vm *vm, void *ctx);
};

// ---- Tracked allocator ------------------------------------------------------------------------

void *hw_luau_alloc(hw_luau_vm *vm, size_t size) {
	if (!vm || size == 0) return NULL;
	if (size > vm->mem_limit || vm->mem_used > vm->mem_limit - size) {
		if (vm->status == HW_LUAU_OK) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "memory limit exceeded (%zu limit, +%zu bytes)", vm->mem_limit,
			                     size);
		}
		return NULL;
	}
	void *p = calloc(1, size);
	if (!p) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "host malloc failed");
		return NULL;
	}
	vm->mem_used += size;
	return p;
}

void *hw_luau_realloc(hw_luau_vm *vm, void *ptr, size_t old_size, size_t new_size) {
	if (!vm) return NULL;
	if (new_size == 0) {
		hw_luau_free(vm, ptr, old_size);
		return NULL;
	}
	if (new_size > old_size) {
		size_t delta = new_size - old_size;
		if (delta > vm->mem_limit || vm->mem_used > vm->mem_limit - delta) {
			if (vm->status == HW_LUAU_OK) {
				hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "memory limit exceeded (%zu limit, +%zu bytes)",
				                     vm->mem_limit, delta);
			}
			return NULL;
		}
	}
	void *p = realloc(ptr, new_size);
	if (!p) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "host realloc failed");
		return NULL;
	}
	if (new_size > old_size) {
		memset((char *)p + old_size, 0, new_size - old_size);
		vm->mem_used += (new_size - old_size);
	} else {
		vm->mem_used -= (old_size - new_size);
	}
	return p;
}

void hw_luau_free(hw_luau_vm *vm, void *ptr, size_t size) {
	if (!ptr) return;
	free(ptr);
	if (vm && vm->mem_used >= size) {
		vm->mem_used -= size;
	} else if (vm) {
		vm->mem_used = 0;
	}
}

static uint64_t fnv1a_hash(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (unsigned char)s[i];
		h *= 1099511628211ULL;
	}
	return h;
}

// ---- Strings ----------------------------------------------------------------------------------

hw_luau_str *hw_luau_str_new(hw_luau_vm *vm, const char *data, size_t len) {
	if (!vm) return NULL;
	if (len > SIZE_MAX - sizeof(hw_luau_str)) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "string length overflow");
		return NULL;
	}
	size_t sz = sizeof(hw_luau_str) + len;
	hw_luau_str *s = hw_luau_alloc(vm, sz);
	if (!s) return NULL;
	s->hdr.kind = OBJ_STR;
	s->hdr.next = vm->objs;
	vm->objs = &s->hdr;
	s->len = len;
	if (len > 0 && data) memcpy(s->data, data, len);
	s->data[len] = '\0';
	s->hash = fnv1a_hash(s->data, len);
	return s;
}

hw_luau_str *hw_luau_str_from_cstr(hw_luau_vm *vm, const char *s) {
	if (!s) s = "";
	return hw_luau_str_new(vm, s, strlen(s));
}

const char *hw_luau_str_data(const hw_luau_str *s) {
	return s ? s->data : "";
}

size_t hw_luau_str_len(const hw_luau_str *s) {
	return s ? s->len : 0;
}

// ---- Values & Tables --------------------------------------------------------------------------

int hw_luau_val_truthy(hw_luau_val v) {
	if (v.type == HW_LUAU_NIL) return 0;
	if (v.type == HW_LUAU_BOOL) return v.as.b != 0;
	return 1;
}

static int raw_equal(hw_luau_val a, hw_luau_val b) {
	if (a.type != b.type) return 0;
	switch (a.type) {
	case HW_LUAU_NIL:
		return 1;
	case HW_LUAU_BOOL:
		return a.as.b == b.as.b;
	case HW_LUAU_NUM:
		return a.as.n == b.as.n;
	case HW_LUAU_STR:
		if (a.as.s == b.as.s) return 1;
		if (!a.as.s || !b.as.s) return 0;
		return a.as.s->len == b.as.s->len && a.as.s->hash == b.as.s->hash &&
		       memcmp(a.as.s->data, b.as.s->data, a.as.s->len) == 0;
	case HW_LUAU_TABLE:
		return a.as.t == b.as.t;
	case HW_LUAU_FUNC:
		return a.as.f == b.as.f;
	case HW_LUAU_CFUNC:
		return a.as.cf == b.as.cf;
	}
	return 0;
}

int hw_luau_val_equal(hw_luau_vm *vm, hw_luau_val a, hw_luau_val b) {
	if (raw_equal(a, b)) return 1;
	if (vm && a.type == HW_LUAU_TABLE && b.type == HW_LUAU_TABLE && a.as.t && b.as.t) {
		hw_luau_val mm = hw_luau_nil();
		if (a.as.t->mt) mm = hw_luau_table_get_str(a.as.t->mt, "__eq");
		if (mm.type == HW_LUAU_NIL && b.as.t->mt) mm = hw_luau_table_get_str(b.as.t->mt, "__eq");
		if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
			hw_luau_val args[2] = {a, b};
			hw_luau_val out = hw_luau_nil();
			if (hw_luau_vm_call(vm, mm, args, 2, &out) == HW_LUAU_OK) return hw_luau_val_truthy(out);
		}
	}
	return 0;
}

hw_luau_table *hw_luau_table_new(hw_luau_vm *vm) {
	if (!vm) return NULL;
	hw_luau_table *t = hw_luau_alloc(vm, sizeof(*t));
	if (!t) return NULL;
	t->hdr.kind = OBJ_TABLE;
	t->hdr.next = vm->objs;
	vm->objs = &t->hdr;
	return t;
}

void hw_luau_table_set_metatable(hw_luau_table *t, hw_luau_table *mt) {
	if (t) t->mt = mt;
}

hw_luau_table *hw_luau_table_get_metatable(const hw_luau_table *t) {
	return t ? t->mt : NULL;
}

int hw_luau_table_set(hw_luau_vm *vm, hw_luau_table *t, hw_luau_val key, hw_luau_val val) {
	if (!vm || !t || key.type == HW_LUAU_NIL) return -1;
	if (t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	if (key.type == HW_LUAU_NUM && is_nan_d(key.as.n)) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "table index is NaN");
		return -1;
	}
	for (size_t i = 0; i < t->count; i++) {
		if (raw_equal(t->entries[i].key, key)) {
			if (val.type == HW_LUAU_NIL) {
				// Compact while preserving order.
				memmove(&t->entries[i], &t->entries[i + 1], (t->count - i - 1) * sizeof(table_entry));
				t->count--;
			} else {
				t->entries[i].val = val;
			}
			return 0;
		}
	}
	if (val.type == HW_LUAU_NIL) return 0;
	if (t->count == t->cap) {
		size_t ncap = t->cap ? t->cap * 2 : 8;
		table_entry *ne = hw_luau_realloc(vm, t->entries, t->cap * sizeof(table_entry), ncap * sizeof(table_entry));
		if (!ne) return -1;
		t->entries = ne;
		t->cap = ncap;
	}
	t->entries[t->count].key = key;
	t->entries[t->count].val = val;
	t->count++;
	return 0;
}

int hw_luau_table_set_str(hw_luau_vm *vm, hw_luau_table *t, const char *key, hw_luau_val val) {
	if (!vm || !t || !key) return -1;
	if (t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	size_t klen = strlen(key);
	uint64_t h = fnv1a_hash(key, klen);
	for (size_t i = 0; i < t->count; i++) {
		if (t->entries[i].key.type == HW_LUAU_STR && t->entries[i].key.as.s && t->entries[i].key.as.s->len == klen &&
		    t->entries[i].key.as.s->hash == h && memcmp(t->entries[i].key.as.s->data, key, klen) == 0) {
			if (val.type == HW_LUAU_NIL) {
				memmove(&t->entries[i], &t->entries[i + 1], (t->count - i - 1) * sizeof(table_entry));
				t->count--;
			} else {
				t->entries[i].val = val;
			}
			return 0;
		}
	}
	if (val.type == HW_LUAU_NIL) return 0;
	hw_luau_str *ks = hw_luau_str_new(vm, key, klen);
	if (!ks) return -1;
	return hw_luau_table_set(vm, t, hw_luau_str_val(ks), val);
}

int hw_luau_table_set_idx(hw_luau_vm *vm, hw_luau_table *t, int64_t idx, hw_luau_val val) {
	return hw_luau_table_set(vm, t, hw_luau_num((double)idx), val);
}

hw_luau_val hw_luau_table_get(const hw_luau_table *t, hw_luau_val key) {
	if (!t || key.type == HW_LUAU_NIL) return hw_luau_nil();
	if (key.type == HW_LUAU_NUM && is_nan_d(key.as.n)) return hw_luau_nil();
	for (size_t i = 0; i < t->count; i++) {
		if (raw_equal(t->entries[i].key, key)) return t->entries[i].val;
	}
	return hw_luau_nil();
}

hw_luau_val hw_luau_table_get_str(const hw_luau_table *t, const char *key) {
	if (!t || !key) return hw_luau_nil();
	size_t klen = strlen(key);
	uint64_t h = fnv1a_hash(key, klen);
	for (size_t i = 0; i < t->count; i++) {
		if (t->entries[i].key.type == HW_LUAU_STR && t->entries[i].key.as.s && t->entries[i].key.as.s->len == klen &&
		    t->entries[i].key.as.s->hash == h && memcmp(t->entries[i].key.as.s->data, key, klen) == 0) {
			return t->entries[i].val;
		}
	}
	return hw_luau_nil();
}

hw_luau_val hw_luau_table_get_idx(const hw_luau_table *t, int64_t idx) {
	return hw_luau_table_get(t, hw_luau_num((double)idx));
}

size_t hw_luau_table_len(const hw_luau_table *t) {
	if (!t) return 0;
	size_t n = 0;
	for (;;) {
		hw_luau_val v = hw_luau_table_get_idx(t, (int64_t)(n + 1));
		if (v.type == HW_LUAU_NIL) break;
		n++;
	}
	return n;
}

static int luau_fmt_i64(char *dst, int64_t v) {
	char tmp[24];
	uint64_t uv;
	int neg = 0;
	if (v < 0) {
		neg = 1;
		uv = (uint64_t)(-(v + 1)) + 1u;
	} else {
		uv = (uint64_t)v;
	}
	int n = 0;
	do {
		tmp[n++] = (char)('0' + (uv % 10u));
		uv /= 10u;
	} while (uv != 0);
	int pos = 0;
	if (neg) dst[pos++] = '-';
	while (n > 0) dst[pos++] = tmp[--n];
	dst[pos] = '\0';
	return pos;
}

static int luau_fmt_u64(char *dst, uint64_t uv) {
	char tmp[24];
	int n = 0;
	do {
		tmp[n++] = (char)('0' + (uv % 10u));
		uv /= 10u;
	} while (uv != 0);
	int pos = 0;
	while (n > 0) dst[pos++] = tmp[--n];
	dst[pos] = '\0';
	return pos;
}

static int luau_fmt_hex(char *dst, uint64_t uv, int upper) {
	static const char HEX_L[] = "0123456789abcdef";
	static const char HEX_U[] = "0123456789ABCDEF";
	const char *hex = upper ? HEX_U : HEX_L;
	char tmp[20];
	int n = 0;
	do {
		tmp[n++] = hex[uv & 0x0fu];
		uv >>= 4;
	} while (uv != 0);
	int pos = 0;
	while (n > 0) dst[pos++] = tmp[--n];
	dst[pos] = '\0';
	return pos;
}

hw_luau_str *hw_luau_val_tostring(hw_luau_vm *vm, hw_luau_val v) {
	char buf[64];
	switch (v.type) {
	case HW_LUAU_NIL:
		return hw_luau_str_new(vm, "nil", 3);
	case HW_LUAU_BOOL:
		return v.as.b ? hw_luau_str_new(vm, "true", 4) : hw_luau_str_new(vm, "false", 5);
	case HW_LUAU_NUM: {
		double d = v.as.n;
		int len;
		if (d == hw_luau_floor(d) && abs_d(d) < 9007199254740992.0) {
			len = luau_fmt_i64(buf, (int64_t)d);
		} else {
			len = snprintf(buf, sizeof(buf), "%.14g", d);
			if (len < 0) len = 0;
			if ((size_t)len >= sizeof(buf)) len = (int)(sizeof(buf) - 1);
		}
		return hw_luau_str_new(vm, buf, (size_t)len);
	}
	case HW_LUAU_STR:
		return v.as.s ? v.as.s : hw_luau_str_from_cstr(vm, "");
	case HW_LUAU_TABLE:
		if (v.as.t && v.as.t->mt) {
			hw_luau_val mm = hw_luau_table_get_str(v.as.t->mt, "__tostring");
			if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
				hw_luau_val out = hw_luau_nil();
				if (hw_luau_vm_call(vm, mm, &v, 1, &out) == HW_LUAU_OK && out.type == HW_LUAU_STR && out.as.s) {
					return out.as.s;
				}
			}
		}
		return hw_luau_str_from_cstr(vm, "table");
	case HW_LUAU_FUNC:
	case HW_LUAU_CFUNC:
		return hw_luau_str_from_cstr(vm, "function");
	}
	return hw_luau_str_from_cstr(vm, "nil");
}

// ---- Lexer ------------------------------------------------------------------------------------

typedef enum tok_kind {
	TOK_EOF = 0,
	TOK_IDENT,
	TOK_NUMBER,
	TOK_STRING,
	// Keywords
	TOK_AND,
	TOK_BREAK,
	TOK_CONTINUE,
	TOK_DO,
	TOK_ELSE,
	TOK_ELSEIF,
	TOK_END,
	TOK_FALSE,
	TOK_FOR,
	TOK_FUNCTION,
	TOK_IF,
	TOK_IN,
	TOK_LOCAL,
	TOK_NIL,
	TOK_NOT,
	TOK_OR,
	TOK_REPEAT,
	TOK_RETURN,
	TOK_THEN,
	TOK_TRUE,
	TOK_UNTIL,
	TOK_WHILE,
	// Punctuation / operators
	TOK_PLUS,
	TOK_MINUS,
	TOK_STAR,
	TOK_SLASH,
	TOK_SLASHSLASH,
	TOK_PERCENT,
	TOK_CARET,
	TOK_HASH,
	TOK_EQ,
	TOK_EQEQ,
	TOK_TILDEEQ,
	TOK_LT,
	TOK_LE,
	TOK_GT,
	TOK_GE,
	TOK_DOT,
	TOK_DOTDOT,
	TOK_DOTDOTDOT,
	TOK_COLON,
	TOK_COLONCOLON,
	TOK_COMMA,
	TOK_SEMI,
	TOK_LPAREN,
	TOK_RPAREN,
	TOK_LBRACE,
	TOK_RBRACE,
	TOK_LBRACKET,
	TOK_RBRACKET,
	// Luau compound assignments
	TOK_PLUSEQ,
	TOK_MINUSEQ,
	TOK_STAREQ,
	TOK_SLASHEQ,
	TOK_PERCENTEQ,
	TOK_CARETEQ,
	TOK_DOTDOTEQ,
	TOK_ERR
} tok_kind;

typedef struct token {
	tok_kind kind;
	const char *start;
	size_t len;
	double num;
	int line;
	char *decoded; // heap string for strings with escapes
	size_t decoded_len;
} token;

typedef struct lexer {
	const char *src;
	size_t len;
	size_t pos;
	int line;
	char err[128];
} lexer;

static int lex_peek(const lexer *lx, size_t off) {
	if (lx->pos + off >= lx->len) return -1;
	return (unsigned char)lx->src[lx->pos + off];
}

static int lex_advance(lexer *lx) {
	if (lx->pos >= lx->len) return -1;
	int c = (unsigned char)lx->src[lx->pos++];
	if (c == '\n') lx->line++;
	return c;
}

static int lex_match_long_open(const lexer *lx, size_t pos, int *eq_out) {
	if (pos >= lx->len || lx->src[pos] != '[') return 0;
	size_t i = pos + 1;
	int eq = 0;
	while (i < lx->len && lx->src[i] == '=') {
		eq++;
		i++;
	}
	if (i < lx->len && lx->src[i] == '[') {
		*eq_out = eq;
		return (int)(i - pos + 1);
	}
	return 0;
}

static void lex_skip_long(lexer *lx, int eq) {
	while (lx->pos < lx->len) {
		if (lx->src[lx->pos] == ']') {
			size_t i = lx->pos + 1;
			int n = 0;
			while (i < lx->len && lx->src[i] == '=') {
				n++;
				i++;
			}
			if (n == eq && i < lx->len && lx->src[i] == ']') {
				lx->pos = i + 1;
				return;
			}
		}
		lex_advance(lx);
	}
}

static void lex_skip_ws(lexer *lx) {
	for (;;) {
		int c = lex_peek(lx, 0);
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') {
			lex_advance(lx);
			continue;
		}
		if (c == '-' && lex_peek(lx, 1) == '-') {
			lex_advance(lx);
			lex_advance(lx);
			int eq = 0;
			int open_len = lex_match_long_open(lx, lx->pos, &eq);
			if (open_len > 0) {
				lx->pos += (size_t)open_len;
				lex_skip_long(lx, eq);
			} else {
				while (lx->pos < lx->len && lx->src[lx->pos] != '\n') lex_advance(lx);
			}
			continue;
		}
		break;
	}
}

static tok_kind check_keyword(const char *s, size_t len) {
	if (len == 2) {
		if (memcmp(s, "do", 2) == 0) return TOK_DO;
		if (memcmp(s, "if", 2) == 0) return TOK_IF;
		if (memcmp(s, "in", 2) == 0) return TOK_IN;
		if (memcmp(s, "or", 2) == 0) return TOK_OR;
	} else if (len == 3) {
		if (memcmp(s, "and", 3) == 0) return TOK_AND;
		if (memcmp(s, "end", 3) == 0) return TOK_END;
		if (memcmp(s, "for", 3) == 0) return TOK_FOR;
		if (memcmp(s, "nil", 3) == 0) return TOK_NIL;
		if (memcmp(s, "not", 3) == 0) return TOK_NOT;
	} else if (len == 4) {
		if (memcmp(s, "else", 4) == 0) return TOK_ELSE;
		if (memcmp(s, "then", 4) == 0) return TOK_THEN;
		if (memcmp(s, "true", 4) == 0) return TOK_TRUE;
	} else if (len == 5) {
		if (memcmp(s, "break", 5) == 0) return TOK_BREAK;
		if (memcmp(s, "false", 5) == 0) return TOK_FALSE;
		if (memcmp(s, "local", 5) == 0) return TOK_LOCAL;
		if (memcmp(s, "until", 5) == 0) return TOK_UNTIL;
		if (memcmp(s, "while", 5) == 0) return TOK_WHILE;
	} else if (len == 6) {
		if (memcmp(s, "elseif", 6) == 0) return TOK_ELSEIF;
		if (memcmp(s, "repeat", 6) == 0) return TOK_REPEAT;
		if (memcmp(s, "return", 6) == 0) return TOK_RETURN;
	} else if (len == 8) {
		if (memcmp(s, "continue", 8) == 0) return TOK_CONTINUE;
		if (memcmp(s, "function", 8) == 0) return TOK_FUNCTION;
	}
	return TOK_IDENT;
}

static token lex_string(lexer *lx, int quote) {
	token t;
	memset(&t, 0, sizeof(t));
	t.kind = TOK_STRING;
	t.line = lx->line;
	size_t cap = 32;
	char *buf = malloc(cap);
	if (!buf) {
		t.kind = TOK_ERR;
		return t;
	}
	size_t blen = 0;
	lex_advance(lx); // opening quote
	while (lx->pos < lx->len) {
		int c = lex_advance(lx);
		if (c == quote) {
			buf[blen] = '\0';
			t.decoded = buf;
			t.decoded_len = blen;
			return t;
		}
		if (c == '\\' && lx->pos < lx->len) {
			int e = lex_advance(lx);
			switch (e) {
			case 'n':
				c = '\n';
				break;
			case 'r':
				c = '\r';
				break;
			case 't':
				c = '\t';
				break;
			case '\\':
				c = '\\';
				break;
			case '"':
				c = '"';
				break;
			case '\'':
				c = '\'';
				break;
			case '0':
				c = '\0';
				break;
			default:
				c = e;
				break;
			}
		} else if (c == '\n') {
			free(buf);
			snprintf(lx->err, sizeof(lx->err), "line %d: unterminated string", t.line);
			t.kind = TOK_ERR;
			return t;
		}
		if (blen + 2 > cap) {
			cap *= 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				t.kind = TOK_ERR;
				return t;
			}
			buf = nb;
		}
		buf[blen++] = (char)c;
	}
	free(buf);
	snprintf(lx->err, sizeof(lx->err), "line %d: unterminated string", t.line);
	t.kind = TOK_ERR;
	return t;
}

static token lex_number(lexer *lx) {
	token t;
	memset(&t, 0, sizeof(t));
	t.kind = TOK_NUMBER;
	t.line = lx->line;
	t.start = lx->src + lx->pos;
	char clean[128];
	size_t clen = 0;
	int is_hex = 0;
	int is_bin = 0;
	if (lex_peek(lx, 0) == '0' && (lex_peek(lx, 1) == 'x' || lex_peek(lx, 1) == 'X')) {
		is_hex = 1;
		lex_advance(lx);
		lex_advance(lx);
	} else if (lex_peek(lx, 0) == '0' && (lex_peek(lx, 1) == 'b' || lex_peek(lx, 1) == 'B')) {
		is_bin = 1;
		lex_advance(lx);
		lex_advance(lx);
	}
	while (lx->pos < lx->len) {
		int c = lex_peek(lx, 0);
		if (c == '_') {
			lex_advance(lx);
			continue;
		}
		if (is_hex) {
			if (!isxdigit(c)) break;
		} else if (is_bin) {
			if (c != '0' && c != '1') break;
		} else {
			if (!isdigit(c) && c != '.' && c != 'e' && c != 'E') break;
			if (c == '.' && lex_peek(lx, 1) == '.') break;
			if ((c == 'e' || c == 'E') && clen + 2 < sizeof(clean)) {
				clean[clen++] = (char)lex_advance(lx);
				if (lex_peek(lx, 0) == '+' || lex_peek(lx, 0) == '-') clean[clen++] = (char)lex_advance(lx);
				continue;
			}
		}
		if (clen + 1 < sizeof(clean)) clean[clen++] = (char)c;
		lex_advance(lx);
	}
	clean[clen] = '\0';
	t.len = (size_t)((lx->src + lx->pos) - t.start);
	if (is_hex) {
		t.num = (double)strtoull(clean, NULL, 16);
	} else if (is_bin) {
		t.num = (double)strtoull(clean, NULL, 2);
	} else {
		t.num = strtod(clean, NULL);
	}
	return t;
}

static token lex_next(lexer *lx) {
	lex_skip_ws(lx);
	token t;
	memset(&t, 0, sizeof(t));
	t.line = lx->line;
	if (lx->pos >= lx->len) {
		t.kind = TOK_EOF;
		return t;
	}
	int c = lex_peek(lx, 0);
	if (isalpha(c) || c == '_') {
		t.start = lx->src + lx->pos;
		while (lx->pos < lx->len && (isalnum(lex_peek(lx, 0)) || lex_peek(lx, 0) == '_')) lex_advance(lx);
		t.len = (size_t)((lx->src + lx->pos) - t.start);
		t.kind = check_keyword(t.start, t.len);
		return t;
	}
	if (isdigit(c) || (c == '.' && isdigit(lex_peek(lx, 1)))) return lex_number(lx);
	if (c == '"' || c == '\'') return lex_string(lx, c);
	if (c == '[') {
		int eq = 0;
		int open_len = lex_match_long_open(lx, lx->pos, &eq);
		if (open_len > 0) {
			lx->pos += (size_t)open_len;
			if (lx->pos < lx->len && lx->src[lx->pos] == '\n') lex_advance(lx);
			size_t body_start = lx->pos;
			size_t body_end = lx->len;
			while (lx->pos < lx->len) {
				if (lx->src[lx->pos] == ']') {
					size_t i = lx->pos + 1;
					int n = 0;
					while (i < lx->len && lx->src[i] == '=') {
						n++;
						i++;
					}
					if (n == eq && i < lx->len && lx->src[i] == ']') {
						body_end = lx->pos;
						lx->pos = i + 1;
						break;
					}
				}
				lex_advance(lx);
			}
			t.kind = TOK_STRING;
			t.decoded_len = body_end - body_start;
			t.decoded = malloc(t.decoded_len + 1);
			if (t.decoded) {
				if (t.decoded_len > 0) memcpy(t.decoded, lx->src + body_start, t.decoded_len);
				t.decoded[t.decoded_len] = '\0';
			}
			return t;
		}
	}

	t.start = lx->src + lx->pos;
	lex_advance(lx);
	t.len = 1;
	switch (c) {
	case '+':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_PLUSEQ;
		} else {
			t.kind = TOK_PLUS;
		}
		return t;
	case '-':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_MINUSEQ;
		} else {
			t.kind = TOK_MINUS;
		}
		return t;
	case '*':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_STAREQ;
		} else {
			t.kind = TOK_STAR;
		}
		return t;
	case '/':
		if (lex_peek(lx, 0) == '/') {
			lex_advance(lx);
			t.kind = TOK_SLASHSLASH;
		} else if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_SLASHEQ;
		} else {
			t.kind = TOK_SLASH;
		}
		return t;
	case '%':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_PERCENTEQ;
		} else {
			t.kind = TOK_PERCENT;
		}
		return t;
	case '^':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_CARETEQ;
		} else {
			t.kind = TOK_CARET;
		}
		return t;
	case '#':
		t.kind = TOK_HASH;
		return t;
	case '=':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_EQEQ;
		} else {
			t.kind = TOK_EQ;
		}
		return t;
	case '~':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_TILDEEQ;
			return t;
		}
		break;
	case '<':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_LE;
		} else {
			t.kind = TOK_LT;
		}
		return t;
	case '>':
		if (lex_peek(lx, 0) == '=') {
			lex_advance(lx);
			t.kind = TOK_GE;
		} else {
			t.kind = TOK_GT;
		}
		return t;
	case '.':
		if (lex_peek(lx, 0) == '.') {
			lex_advance(lx);
			if (lex_peek(lx, 0) == '.') {
				lex_advance(lx);
				t.kind = TOK_DOTDOTDOT;
			} else if (lex_peek(lx, 0) == '=') {
				lex_advance(lx);
				t.kind = TOK_DOTDOTEQ;
			} else {
				t.kind = TOK_DOTDOT;
			}
		} else {
			t.kind = TOK_DOT;
		}
		return t;
	case ':':
		if (lex_peek(lx, 0) == ':') {
			lex_advance(lx);
			t.kind = TOK_COLONCOLON;
		} else {
			t.kind = TOK_COLON;
		}
		return t;
	case ',':
		t.kind = TOK_COMMA;
		return t;
	case ';':
		t.kind = TOK_SEMI;
		return t;
	case '(':
		t.kind = TOK_LPAREN;
		return t;
	case ')':
		t.kind = TOK_RPAREN;
		return t;
	case '{':
		t.kind = TOK_LBRACE;
		return t;
	case '}':
		t.kind = TOK_RBRACE;
		return t;
	case '[':
		t.kind = TOK_LBRACKET;
		return t;
	case ']':
		t.kind = TOK_RBRACKET;
		return t;
	default:
		break;
	}
	snprintf(lx->err, sizeof(lx->err), "line %d: unexpected character '%c'", t.line, c);
	t.kind = TOK_ERR;
	return t;
}

// ---- AST --------------------------------------------------------------------------------------

typedef enum ast_kind {
	AST_BLOCK = 1,
	AST_NIL,
	AST_BOOL,
	AST_NUM,
	AST_STR,
	AST_VAR,
	AST_UNOP,
	AST_BINOP,
	AST_INDEX,
	AST_CALL,
	AST_METHOD_CALL,
	AST_TABLE,
	AST_FUNC,
	AST_IF_EXPR,
	AST_LOCAL,
	AST_ASSIGN,
	AST_COMPOUND,
	AST_IF,
	AST_WHILE,
	AST_REPEAT,
	AST_FOR_NUM,
	AST_FOR_IN,
	AST_RETURN,
	AST_BREAK,
	AST_CONTINUE,
	AST_EXPR_STMT
} ast_kind;

typedef struct ast_list {
	ast_node **items;
	size_t count;
	size_t cap;
} ast_list;

typedef struct name_list {
	char **names;
	size_t count;
	size_t cap;
} name_list;

typedef struct table_field {
	ast_node *key; // NULL for array element
	ast_node *val;
} table_field;

struct ast_node {
	ast_kind kind;
	int line;
	union {
		ast_list block;
		int b;
		double num;
		struct {
			char *data;
			size_t len;
		} str;
		struct {
			char *name;
			size_t len;
		} var;
		struct {
			tok_kind op;
			ast_node *rhs;
		} unop;
		struct {
			tok_kind op;
			ast_node *lhs;
			ast_node *rhs;
		} binop;
		struct {
			ast_node *obj;
			ast_node *key;
		} idx;
		struct {
			ast_node *callee;
			ast_list args;
		} call;
		struct {
			ast_node *obj;
			char *method;
			size_t method_len;
			ast_list args;
		} mcall;
		struct {
			table_field *fields;
			size_t count;
			size_t cap;
		} tbl;
		struct {
			name_list params;
			int is_vararg;
			ast_node *body;
		} fn;
		struct {
			ast_node *cond;
			ast_node *then_e;
			ast_node *else_e;
		} if_expr;
		struct {
			name_list names;
			ast_list init;
		} local;
		struct {
			ast_list lhs;
			ast_list rhs;
		} assign;
		struct {
			tok_kind op;
			ast_node *lhs;
			ast_node *rhs;
		} compound;
		struct {
			ast_node *cond;
			ast_node *then_b;
			ast_node *else_b;
		} if_s;
		struct {
			ast_node *cond;
			ast_node *body;
		} loop;
		struct {
			char *var;
			size_t var_len;
			ast_node *start;
			ast_node *stop;
			ast_node *step;
			ast_node *body;
		} for_num;
		struct {
			name_list vars;
			ast_list iters;
			ast_node *body;
		} for_in;
		ast_list ret;
		ast_node *expr_stmt;
	} u;
};

struct hw_luau_program {
	ast_node *root;
	ast_node **pool;
	size_t pool_count;
	size_t pool_cap;
};

typedef struct parser {
	lexer lx;
	token cur;
	token peek_tok;
	int has_peek;
	int depth;
	hw_luau_program *prog;
	char err[256];
	int had_err;
} parser;

static void token_free(token *t) {
	free(t->decoded);
	t->decoded = NULL;
}

static void parse_err(parser *p, const char *fmt, ...) {
	if (p->had_err) return;
	p->had_err = 1;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(p->err, sizeof(p->err), fmt, ap);
	va_end(ap);
}

static void p_advance(parser *p) {
	token_free(&p->cur);
	if (p->has_peek) {
		p->cur = p->peek_tok;
		p->has_peek = 0;
	} else {
		p->cur = lex_next(&p->lx);
		if (p->cur.kind == TOK_ERR) parse_err(p, "%s", p->lx.err);
	}
}

static token *p_peek(parser *p) {
	if (!p->has_peek) {
		p->peek_tok = lex_next(&p->lx);
		if (p->peek_tok.kind == TOK_ERR) parse_err(p, "%s", p->lx.err);
		p->has_peek = 1;
	}
	return &p->peek_tok;
}

static int p_match(parser *p, tok_kind k) {
	if (p->cur.kind == k) {
		p_advance(p);
		return 1;
	}
	return 0;
}

static int p_expect(parser *p, tok_kind k, const char *what) {
	if (p->cur.kind == k) {
		p_advance(p);
		return 1;
	}
	parse_err(p, "line %d: expected %s", p->cur.line, what);
	return 0;
}

static char *dup_str(const char *s, size_t len) {
	char *out = malloc(len + 1);
	if (!out) return NULL;
	if (len > 0) memcpy(out, s, len);
	out[len] = '\0';
	return out;
}

static ast_node *ast_new(parser *p, ast_kind kind) {
	ast_node *n = calloc(1, sizeof(*n));
	if (!n) {
		parse_err(p, "out of memory while parsing");
		return NULL;
	}
	n->kind = kind;
	n->line = p->cur.line;
	if (p->prog->pool_count == p->prog->pool_cap) {
		size_t ncap = p->prog->pool_cap ? p->prog->pool_cap * 2 : 64;
		ast_node **np = realloc(p->prog->pool, ncap * sizeof(*np));
		if (!np) {
			free(n);
			parse_err(p, "out of memory while parsing");
			return NULL;
		}
		p->prog->pool = np;
		p->prog->pool_cap = ncap;
	}
	p->prog->pool[p->prog->pool_count++] = n;
	return n;
}

static void ast_list_push(ast_list *l, ast_node *n) {
	if (!n) return;
	if (l->count == l->cap) {
		size_t ncap = l->cap ? l->cap * 2 : 4;
		ast_node **ni = realloc(l->items, ncap * sizeof(*ni));
		if (!ni) return;
		l->items = ni;
		l->cap = ncap;
	}
	l->items[l->count++] = n;
}

static void name_list_push(name_list *l, const char *s, size_t len) {
	if (l->count == l->cap) {
		size_t ncap = l->cap ? l->cap * 2 : 4;
		char **nn = realloc(l->names, ncap * sizeof(*nn));
		if (!nn) return;
		l->names = nn;
		l->cap = ncap;
	}
	l->names[l->count++] = dup_str(s, len);
}

static void skip_luau_type(parser *p) {
	// Skip simple/generic/union/table Luau type annotations so typed scripts parse cleanly.
	int depth = 0;
	for (;;) {
		tok_kind k = p->cur.kind;
		if (k == TOK_EOF) break;
		if (k == TOK_LPAREN || k == TOK_LBRACE || k == TOK_LT) {
			depth++;
			p_advance(p);
			continue;
		}
		if (k == TOK_RPAREN || k == TOK_RBRACE || k == TOK_GT) {
			if (depth == 0) break;
			depth--;
			p_advance(p);
			continue;
		}
		if (depth == 0) {
			if (k == TOK_EQ || k == TOK_COMMA || k == TOK_SEMI || k == TOK_DO || k == TOK_THEN || k == TOK_END ||
			    k == TOK_IN || k == TOK_ELSE || k == TOK_ELSEIF || k == TOK_UNTIL || k == TOK_LOCAL ||
			    k == TOK_RETURN || k == TOK_IF || k == TOK_WHILE || k == TOK_FOR || k == TOK_REPEAT ||
			    k == TOK_FUNCTION || k == TOK_BREAK || k == TOK_CONTINUE) {
				break;
			}
			// Consume type atom: ident, nil, '.', '?' etc.
			if (k == TOK_IDENT || k == TOK_NIL || k == TOK_DOT || k == TOK_MINUS || k == TOK_TRUE || k == TOK_FALSE ||
			    k == TOK_STRING) {
				p_advance(p);
				// Stop if next token starts a new statement on a new line.
				if (p->cur.kind == TOK_IDENT || p->cur.kind == TOK_LOCAL || p->cur.kind == TOK_RETURN) break;
				continue;
			}
			break;
		}
		p_advance(p);
	}
}

static ast_node *parse_expr(parser *p);
static ast_node *parse_block(parser *p);

static ast_node *parse_func_body(parser *p, int add_self) {
	ast_node *fn = ast_new(p, AST_FUNC);
	if (!fn) return NULL;
	if (add_self) name_list_push(&fn->u.fn.params, "self", 4);
	p_expect(p, TOK_LPAREN, "'('");
	if (p->cur.kind != TOK_RPAREN) {
		for (;;) {
			if (p_match(p, TOK_DOTDOTDOT)) {
				fn->u.fn.is_vararg = 1;
				if (p_match(p, TOK_COLON)) skip_luau_type(p);
				break;
			}
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected parameter name", p->cur.line);
				return NULL;
			}
			name_list_push(&fn->u.fn.params, p->cur.start, p->cur.len);
			p_advance(p);
			if (p_match(p, TOK_COLON)) skip_luau_type(p);
			if (!p_match(p, TOK_COMMA)) break;
		}
	}
	p_expect(p, TOK_RPAREN, "')'");
	if (p_match(p, TOK_COLON)) skip_luau_type(p);
	fn->u.fn.body = parse_block(p);
	p_expect(p, TOK_END, "'end'");
	return fn;
}

static ast_node *parse_table_ctor(parser *p) {
	ast_node *t = ast_new(p, AST_TABLE);
	if (!t) return NULL;
	p_expect(p, TOK_LBRACE, "'{'");
	while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF && !p->had_err) {
		ast_node *key = NULL;
		ast_node *val = NULL;
		if (p_match(p, TOK_LBRACKET)) {
			key = parse_expr(p);
			p_expect(p, TOK_RBRACKET, "']'");
			p_expect(p, TOK_EQ, "'='");
			val = parse_expr(p);
		} else if (p->cur.kind == TOK_IDENT && p_peek(p)->kind == TOK_EQ) {
			key = ast_new(p, AST_STR);
			if (key) {
				key->u.str.data = dup_str(p->cur.start, p->cur.len);
				key->u.str.len = p->cur.len;
			}
			p_advance(p);
			p_advance(p);
			val = parse_expr(p);
		} else {
			val = parse_expr(p);
		}
		if (t->u.tbl.count == t->u.tbl.cap) {
			size_t ncap = t->u.tbl.cap ? t->u.tbl.cap * 2 : 4;
			table_field *nf = realloc(t->u.tbl.fields, ncap * sizeof(*nf));
			if (!nf) break;
			t->u.tbl.fields = nf;
			t->u.tbl.cap = ncap;
		}
		t->u.tbl.fields[t->u.tbl.count].key = key;
		t->u.tbl.fields[t->u.tbl.count].val = val;
		t->u.tbl.count++;
		if (!p_match(p, TOK_COMMA) && !p_match(p, TOK_SEMI)) break;
	}
	p_expect(p, TOK_RBRACE, "'}'");
	return t;
}

static ast_node *parse_primary(parser *p) {
	if (p->had_err) return NULL;
	if (++p->depth > MAX_PARSE_DEPTH) {
		parse_err(p, "line %d: expression nesting too deep", p->cur.line);
		return NULL;
	}
	ast_node *n = NULL;
	switch (p->cur.kind) {
	case TOK_NIL:
		n = ast_new(p, AST_NIL);
		p_advance(p);
		break;
	case TOK_TRUE:
		n = ast_new(p, AST_BOOL);
		if (n) n->u.b = 1;
		p_advance(p);
		break;
	case TOK_FALSE:
		n = ast_new(p, AST_BOOL);
		if (n) n->u.b = 0;
		p_advance(p);
		break;
	case TOK_NUMBER:
		n = ast_new(p, AST_NUM);
		if (n) n->u.num = p->cur.num;
		p_advance(p);
		break;
	case TOK_STRING:
		n = ast_new(p, AST_STR);
		if (n) {
			n->u.str.data = dup_str(p->cur.decoded ? p->cur.decoded : "", p->cur.decoded_len);
			n->u.str.len = p->cur.decoded_len;
		}
		p_advance(p);
		break;
	case TOK_IDENT:
		n = ast_new(p, AST_VAR);
		if (n) {
			n->u.var.name = dup_str(p->cur.start, p->cur.len);
			n->u.var.len = p->cur.len;
		}
		p_advance(p);
		break;
	case TOK_LPAREN:
		p_advance(p);
		n = parse_expr(p);
		p_expect(p, TOK_RPAREN, "')'");
		break;
	case TOK_LBRACE:
		n = parse_table_ctor(p);
		break;
	case TOK_FUNCTION:
		p_advance(p);
		n = parse_func_body(p, 0);
		break;
	case TOK_IF: {
		// Luau if-then-else expression: if c then a elseif c2 then b else d
		p_advance(p);
		n = ast_new(p, AST_IF_EXPR);
		if (!n) break;
		n->u.if_expr.cond = parse_expr(p);
		p_expect(p, TOK_THEN, "'then'");
		n->u.if_expr.then_e = parse_expr(p);
		ast_node *tail = n;
		while (p_match(p, TOK_ELSEIF)) {
			ast_node *ei = ast_new(p, AST_IF_EXPR);
			if (!ei) break;
			ei->u.if_expr.cond = parse_expr(p);
			p_expect(p, TOK_THEN, "'then'");
			ei->u.if_expr.then_e = parse_expr(p);
			tail->u.if_expr.else_e = ei;
			tail = ei;
		}
		p_expect(p, TOK_ELSE, "'else'");
		tail->u.if_expr.else_e = parse_expr(p);
		break;
	}
	default:
		parse_err(p, "line %d: unexpected token in expression", p->cur.line);
		break;
	}
	p->depth--;
	return n;
}

static ast_node *parse_suffixed(parser *p) {
	ast_node *e = parse_primary(p);
	while (e && !p->had_err) {
		if (p_match(p, TOK_DOT)) {
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected field name after '.'", p->cur.line);
				return NULL;
			}
			ast_node *k = ast_new(p, AST_STR);
			if (k) {
				k->u.str.data = dup_str(p->cur.start, p->cur.len);
				k->u.str.len = p->cur.len;
			}
			p_advance(p);
			ast_node *idx = ast_new(p, AST_INDEX);
			if (idx) {
				idx->u.idx.obj = e;
				idx->u.idx.key = k;
			}
			e = idx;
		} else if (p_match(p, TOK_LBRACKET)) {
			ast_node *k = parse_expr(p);
			p_expect(p, TOK_RBRACKET, "']'");
			ast_node *idx = ast_new(p, AST_INDEX);
			if (idx) {
				idx->u.idx.obj = e;
				idx->u.idx.key = k;
			}
			e = idx;
		} else if (p_match(p, TOK_COLON)) {
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected method name after ':'", p->cur.line);
				return NULL;
			}
			ast_node *mc = ast_new(p, AST_METHOD_CALL);
			if (!mc) return NULL;
			mc->u.mcall.obj = e;
			mc->u.mcall.method = dup_str(p->cur.start, p->cur.len);
			mc->u.mcall.method_len = p->cur.len;
			p_advance(p);
			if (p_match(p, TOK_LPAREN)) {
				if (p->cur.kind != TOK_RPAREN) {
					for (;;) {
						ast_list_push(&mc->u.mcall.args, parse_expr(p));
						if (!p_match(p, TOK_COMMA)) break;
					}
				}
				p_expect(p, TOK_RPAREN, "')'");
			} else if (p->cur.kind == TOK_STRING) {
				ast_list_push(&mc->u.mcall.args, parse_primary(p));
			} else if (p->cur.kind == TOK_LBRACE) {
				ast_list_push(&mc->u.mcall.args, parse_table_ctor(p));
			} else {
				parse_err(p, "line %d: expected method arguments", p->cur.line);
				return NULL;
			}
			e = mc;
		} else if (p_match(p, TOK_LPAREN)) {
			ast_node *c = ast_new(p, AST_CALL);
			if (!c) return NULL;
			c->u.call.callee = e;
			if (p->cur.kind != TOK_RPAREN) {
				for (;;) {
					ast_list_push(&c->u.call.args, parse_expr(p));
					if (!p_match(p, TOK_COMMA)) break;
				}
			}
			p_expect(p, TOK_RPAREN, "')'");
			e = c;
		} else if (p->cur.kind == TOK_STRING || p->cur.kind == TOK_LBRACE) {
			ast_node *c = ast_new(p, AST_CALL);
			if (!c) return NULL;
			c->u.call.callee = e;
			ast_list_push(&c->u.call.args, p->cur.kind == TOK_STRING ? parse_primary(p) : parse_table_ctor(p));
			e = c;
		} else if (p_match(p, TOK_COLONCOLON)) {
			// Luau type cast `expr :: Type` -> skip type and keep expr.
			skip_luau_type(p);
		} else {
			break;
		}
	}
	return e;
}

static int binop_prec(tok_kind k) {
	switch (k) {
	case TOK_OR:
		return 1;
	case TOK_AND:
		return 2;
	case TOK_LT:
	case TOK_LE:
	case TOK_GT:
	case TOK_GE:
	case TOK_EQEQ:
	case TOK_TILDEEQ:
		return 3;
	case TOK_DOTDOT:
		return 4;
	case TOK_PLUS:
	case TOK_MINUS:
		return 5;
	case TOK_STAR:
	case TOK_SLASH:
	case TOK_SLASHSLASH:
	case TOK_PERCENT:
		return 6;
	case TOK_CARET:
		return 8;
	default:
		return 0;
	}
}

static ast_node *parse_subexpr(parser *p, int min_prec) {
	if (p->had_err) return NULL;
	ast_node *lhs = NULL;
	if (p->cur.kind == TOK_MINUS || p->cur.kind == TOK_NOT || p->cur.kind == TOK_HASH) {
		tok_kind op = p->cur.kind;
		p_advance(p);
		ast_node *u = ast_new(p, AST_UNOP);
		if (!u) return NULL;
		u->u.unop.op = op;
		u->u.unop.rhs = parse_subexpr(p, 7);
		lhs = u;
	} else {
		lhs = parse_suffixed(p);
	}
	while (!p->had_err) {
		int prec = binop_prec(p->cur.kind);
		if (prec == 0 || prec < min_prec) break;
		tok_kind op = p->cur.kind;
		p_advance(p);
		int next_min = (op == TOK_CARET || op == TOK_DOTDOT) ? prec : prec + 1;
		ast_node *rhs = parse_subexpr(p, next_min);
		ast_node *b = ast_new(p, AST_BINOP);
		if (!b) return NULL;
		b->u.binop.op = op;
		b->u.binop.lhs = lhs;
		b->u.binop.rhs = rhs;
		lhs = b;
	}
	return lhs;
}

static ast_node *parse_expr(parser *p) {
	return parse_subexpr(p, 1);
}

static int is_block_end(tok_kind k) {
	return k == TOK_EOF || k == TOK_END || k == TOK_ELSE || k == TOK_ELSEIF || k == TOK_UNTIL;
}

static ast_node *parse_stmt(parser *p) {
	if (p->had_err) return NULL;
	if (++p->depth > MAX_PARSE_DEPTH) {
		parse_err(p, "line %d: statement nesting too deep", p->cur.line);
		return NULL;
	}
	ast_node *s = NULL;
	switch (p->cur.kind) {
	case TOK_SEMI:
		p_advance(p);
		break;
	case TOK_DO:
		p_advance(p);
		s = parse_block(p);
		p_expect(p, TOK_END, "'end'");
		break;
	case TOK_IF: {
		p_advance(p);
		s = ast_new(p, AST_IF);
		if (!s) break;
		s->u.if_s.cond = parse_expr(p);
		p_expect(p, TOK_THEN, "'then'");
		s->u.if_s.then_b = parse_block(p);
		ast_node *tail = s;
		while (p_match(p, TOK_ELSEIF)) {
			ast_node *ei = ast_new(p, AST_IF);
			if (!ei) break;
			ei->u.if_s.cond = parse_expr(p);
			p_expect(p, TOK_THEN, "'then'");
			ei->u.if_s.then_b = parse_block(p);
			tail->u.if_s.else_b = ei;
			tail = ei;
		}
		if (p_match(p, TOK_ELSE)) tail->u.if_s.else_b = parse_block(p);
		p_expect(p, TOK_END, "'end'");
		break;
	}
	case TOK_WHILE:
		p_advance(p);
		s = ast_new(p, AST_WHILE);
		if (!s) break;
		s->u.loop.cond = parse_expr(p);
		p_expect(p, TOK_DO, "'do'");
		s->u.loop.body = parse_block(p);
		p_expect(p, TOK_END, "'end'");
		break;
	case TOK_REPEAT:
		p_advance(p);
		s = ast_new(p, AST_REPEAT);
		if (!s) break;
		s->u.loop.body = parse_block(p);
		p_expect(p, TOK_UNTIL, "'until'");
		s->u.loop.cond = parse_expr(p);
		break;
	case TOK_FOR: {
		p_advance(p);
		if (p->cur.kind != TOK_IDENT) {
			parse_err(p, "line %d: expected loop variable", p->cur.line);
			break;
		}
		char *first = dup_str(p->cur.start, p->cur.len);
		size_t first_len = p->cur.len;
		p_advance(p);
		if (p_match(p, TOK_COLON)) skip_luau_type(p);
		if (p_match(p, TOK_EQ)) {
			s = ast_new(p, AST_FOR_NUM);
			if (!s) {
				free(first);
				break;
			}
			s->u.for_num.var = first;
			s->u.for_num.var_len = first_len;
			s->u.for_num.start = parse_expr(p);
			p_expect(p, TOK_COMMA, "','");
			s->u.for_num.stop = parse_expr(p);
			if (p_match(p, TOK_COMMA)) s->u.for_num.step = parse_expr(p);
			p_expect(p, TOK_DO, "'do'");
			s->u.for_num.body = parse_block(p);
			p_expect(p, TOK_END, "'end'");
		} else {
			s = ast_new(p, AST_FOR_IN);
			if (!s) {
				free(first);
				break;
			}
			name_list_push(&s->u.for_in.vars, first, first_len);
			free(first);
			while (p_match(p, TOK_COMMA)) {
				if (p->cur.kind != TOK_IDENT) {
					parse_err(p, "line %d: expected variable name", p->cur.line);
					break;
				}
				name_list_push(&s->u.for_in.vars, p->cur.start, p->cur.len);
				p_advance(p);
				if (p_match(p, TOK_COLON)) skip_luau_type(p);
			}
			p_expect(p, TOK_IN, "'in'");
			for (;;) {
				ast_list_push(&s->u.for_in.iters, parse_expr(p));
				if (!p_match(p, TOK_COMMA)) break;
			}
			p_expect(p, TOK_DO, "'do'");
			s->u.for_in.body = parse_block(p);
			p_expect(p, TOK_END, "'end'");
		}
		break;
	}
	case TOK_LOCAL: {
		p_advance(p);
		if (p_match(p, TOK_FUNCTION)) {
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected function name", p->cur.line);
				break;
			}
			s = ast_new(p, AST_LOCAL);
			if (!s) break;
			name_list_push(&s->u.local.names, p->cur.start, p->cur.len);
			p_advance(p);
			ast_list_push(&s->u.local.init, parse_func_body(p, 0));
		} else {
			s = ast_new(p, AST_LOCAL);
			if (!s) break;
			for (;;) {
				if (p->cur.kind != TOK_IDENT) {
					parse_err(p, "line %d: expected local variable name", p->cur.line);
					break;
				}
				name_list_push(&s->u.local.names, p->cur.start, p->cur.len);
				p_advance(p);
				if (p_match(p, TOK_COLON)) skip_luau_type(p);
				if (!p_match(p, TOK_COMMA)) break;
			}
			if (p_match(p, TOK_EQ)) {
				for (;;) {
					ast_list_push(&s->u.local.init, parse_expr(p));
					if (!p_match(p, TOK_COMMA)) break;
				}
			}
		}
		break;
	}
	case TOK_FUNCTION: {
		p_advance(p);
		if (p->cur.kind != TOK_IDENT) {
			parse_err(p, "line %d: expected function name", p->cur.line);
			break;
		}
		ast_node *lhs = ast_new(p, AST_VAR);
		if (lhs) {
			lhs->u.var.name = dup_str(p->cur.start, p->cur.len);
			lhs->u.var.len = p->cur.len;
		}
		p_advance(p);
		int is_method = 0;
		while (p_match(p, TOK_DOT)) {
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected field name", p->cur.line);
				break;
			}
			ast_node *k = ast_new(p, AST_STR);
			if (k) {
				k->u.str.data = dup_str(p->cur.start, p->cur.len);
				k->u.str.len = p->cur.len;
			}
			p_advance(p);
			ast_node *idx = ast_new(p, AST_INDEX);
			if (idx) {
				idx->u.idx.obj = lhs;
				idx->u.idx.key = k;
			}
			lhs = idx;
		}
		if (p_match(p, TOK_COLON)) {
			is_method = 1;
			if (p->cur.kind != TOK_IDENT) {
				parse_err(p, "line %d: expected method name", p->cur.line);
				break;
			}
			ast_node *k = ast_new(p, AST_STR);
			if (k) {
				k->u.str.data = dup_str(p->cur.start, p->cur.len);
				k->u.str.len = p->cur.len;
			}
			p_advance(p);
			ast_node *idx = ast_new(p, AST_INDEX);
			if (idx) {
				idx->u.idx.obj = lhs;
				idx->u.idx.key = k;
			}
			lhs = idx;
		}
		s = ast_new(p, AST_ASSIGN);
		if (s) {
			ast_list_push(&s->u.assign.lhs, lhs);
			ast_list_push(&s->u.assign.rhs, parse_func_body(p, is_method));
		}
		break;
	}
	case TOK_RETURN:
		p_advance(p);
		s = ast_new(p, AST_RETURN);
		if (!s) break;
		if (!is_block_end(p->cur.kind) && p->cur.kind != TOK_SEMI) {
			for (;;) {
				ast_list_push(&s->u.ret, parse_expr(p));
				if (!p_match(p, TOK_COMMA)) break;
			}
		}
		p_match(p, TOK_SEMI);
		break;
	case TOK_BREAK:
		p_advance(p);
		s = ast_new(p, AST_BREAK);
		p_match(p, TOK_SEMI);
		break;
	case TOK_CONTINUE:
		p_advance(p);
		s = ast_new(p, AST_CONTINUE);
		p_match(p, TOK_SEMI);
		break;
	default: {
		// Luau `type Foo = ...` or `export type Foo = ...` skipped gracefully.
		if (p->cur.kind == TOK_IDENT &&
		    ((p->cur.len == 4 && memcmp(p->cur.start, "type", 4) == 0) ||
		     (p->cur.len == 6 && memcmp(p->cur.start, "export", 6) == 0)) &&
		    p_peek(p)->kind == TOK_IDENT) {
			if (p->cur.len == 6) p_advance(p);
			p_advance(p); // 'type'
			p_advance(p); // name
			if (p_match(p, TOK_EQ)) skip_luau_type(p);
			break;
		}
		ast_node *first = parse_suffixed(p);
		if (!first || p->had_err) break;
		if (p->cur.kind == TOK_PLUSEQ || p->cur.kind == TOK_MINUSEQ || p->cur.kind == TOK_STAREQ ||
		    p->cur.kind == TOK_SLASHEQ || p->cur.kind == TOK_PERCENTEQ || p->cur.kind == TOK_CARETEQ ||
		    p->cur.kind == TOK_DOTDOTEQ) {
			tok_kind op = p->cur.kind;
			p_advance(p);
			s = ast_new(p, AST_COMPOUND);
			if (s) {
				s->u.compound.op = op;
				s->u.compound.lhs = first;
				s->u.compound.rhs = parse_expr(p);
			}
		} else if (p->cur.kind == TOK_EQ || p->cur.kind == TOK_COMMA) {
			s = ast_new(p, AST_ASSIGN);
			if (!s) break;
			ast_list_push(&s->u.assign.lhs, first);
			while (p_match(p, TOK_COMMA)) ast_list_push(&s->u.assign.lhs, parse_suffixed(p));
			p_expect(p, TOK_EQ, "'='");
			for (;;) {
				ast_list_push(&s->u.assign.rhs, parse_expr(p));
				if (!p_match(p, TOK_COMMA)) break;
			}
		} else {
			s = ast_new(p, AST_EXPR_STMT);
			if (s) s->u.expr_stmt = first;
		}
		break;
	}
	}
	p->depth--;
	return s;
}

static ast_node *parse_block(parser *p) {
	ast_node *b = ast_new(p, AST_BLOCK);
	if (!b) return NULL;
	while (!is_block_end(p->cur.kind) && !p->had_err) {
		ast_node *st = parse_stmt(p);
		if (st) ast_list_push(&b->u.block, st);
	}
	return b;
}

static void free_name_list(name_list *l) {
	for (size_t i = 0; i < l->count; i++) free(l->names[i]);
	free(l->names);
}

const uint8_t *hw_luau_program_bytecode(const hw_luau_program *prog, size_t *out_len) {
	(void)prog;
	if (out_len) *out_len = 0;
	return NULL;
}

void hw_luau_program_free(hw_luau_program *prog) {
	if (!prog) return;
	for (size_t i = 0; i < prog->pool_count; i++) {
		ast_node *n = prog->pool[i];
		if (!n) continue;
		switch (n->kind) {
		case AST_BLOCK:
			free(n->u.block.items);
			break;
		case AST_STR:
			free(n->u.str.data);
			break;
		case AST_VAR:
			free(n->u.var.name);
			break;
		case AST_CALL:
			free(n->u.call.args.items);
			break;
		case AST_METHOD_CALL:
			free(n->u.mcall.method);
			free(n->u.mcall.args.items);
			break;
		case AST_TABLE:
			free(n->u.tbl.fields);
			break;
		case AST_FUNC:
			free_name_list(&n->u.fn.params);
			break;
		case AST_LOCAL:
			free_name_list(&n->u.local.names);
			free(n->u.local.init.items);
			break;
		case AST_ASSIGN:
			free(n->u.assign.lhs.items);
			free(n->u.assign.rhs.items);
			break;
		case AST_FOR_NUM:
			free(n->u.for_num.var);
			break;
		case AST_FOR_IN:
			free_name_list(&n->u.for_in.vars);
			free(n->u.for_in.iters.items);
			break;
		case AST_RETURN:
			free(n->u.ret.items);
			break;
		default:
			break;
		}
		free(n);
	}
	free(prog->pool);
	free(prog);
}

hw_luau_program *hw_luau_compile(const char *src, size_t len, char *err, size_t err_cap) {
	if (!src) {
		if (err && err_cap > 0) snprintf(err, err_cap, "NULL source");
		return NULL;
	}
	hw_luau_program *prog = calloc(1, sizeof(*prog));
	if (!prog) return NULL;
	parser p;
	memset(&p, 0, sizeof(p));
	p.lx.src = src;
	p.lx.len = len;
	p.lx.line = 1;
	p.prog = prog;
	p_advance(&p);
	prog->root = parse_block(&p);
	if (!p.had_err && p.cur.kind != TOK_EOF) parse_err(&p, "line %d: unexpected trailing token", p.cur.line);
	token_free(&p.cur);
	if (p.has_peek) token_free(&p.peek_tok);
	if (p.had_err) {
		if (err && err_cap > 0) snprintf(err, err_cap, "%s", p.err);
		hw_luau_program_free(prog);
		return NULL;
	}
	return prog;
}

// ---- Environment & Evaluator ------------------------------------------------------------------

typedef enum flow_kind {
	FLOW_NONE = 0,
	FLOW_RETURN = 1,
	FLOW_BREAK = 2,
	FLOW_CONTINUE = 3,
	FLOW_ERR = 4
} flow_kind;

typedef struct luau_ret {
	hw_luau_val vals[MAX_RET_VALS];
	int count;
} luau_ret;

static int vm_step(hw_luau_vm *vm) {
	if (vm->status != HW_LUAU_OK) return -1;
	vm->steps_used++;
	if (vm->steps_used > vm->step_budget) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_STEP_BUDGET, "CPU step budget exceeded (%llu steps)",
		                     (unsigned long long)vm->step_budget);
		return -1;
	}
	return 0;
}

static luau_env *env_new(hw_luau_vm *vm, luau_env *parent) {
	luau_env *e = hw_luau_alloc(vm, sizeof(*e));
	if (!e) return NULL;
	e->hdr.kind = OBJ_ENV;
	e->hdr.next = vm->objs;
	vm->objs = &e->hdr;
	e->parent = parent;
	return e;
}

static int env_define(hw_luau_vm *vm, luau_env *e, const char *name, size_t len, hw_luau_val val) {
	for (size_t i = 0; i < e->count; i++) {
		if (e->slots[i].name_len == len && memcmp(e->slots[i].name, name, len) == 0) {
			e->slots[i].val = val;
			return 0;
		}
	}
	if (e->count == e->cap) {
		size_t ncap = e->cap ? e->cap * 2 : 4;
		env_slot *ns = hw_luau_realloc(vm, e->slots, e->cap * sizeof(env_slot), ncap * sizeof(env_slot));
		if (!ns) return -1;
		e->slots = ns;
		e->cap = ncap;
	}
	char *copy = hw_luau_alloc(vm, len + 1);
	if (!copy) return -1;
	memcpy(copy, name, len);
	copy[len] = '\0';
	e->slots[e->count].name = copy;
	e->slots[e->count].name_len = len;
	e->slots[e->count].val = val;
	e->count++;
	return 0;
}

static int env_get(luau_env *e, const char *name, size_t len, hw_luau_val *out) {
	for (luau_env *cur = e; cur; cur = cur->parent) {
		for (size_t i = 0; i < cur->count; i++) {
			if (cur->slots[i].name_len == len && memcmp(cur->slots[i].name, name, len) == 0) {
				*out = cur->slots[i].val;
				return 1;
			}
		}
	}
	return 0;
}

static int env_set_existing(luau_env *e, const char *name, size_t len, hw_luau_val val) {
	for (luau_env *cur = e; cur; cur = cur->parent) {
		for (size_t i = 0; i < cur->count; i++) {
			if (cur->slots[i].name_len == len && memcmp(cur->slots[i].name, name, len) == 0) {
				cur->slots[i].val = val;
				return 1;
			}
		}
	}
	return 0;
}

static hw_luau_val eval_expr(hw_luau_vm *vm, luau_env *env, const ast_node *n);
static luau_ret eval_expr_multi(hw_luau_vm *vm, luau_env *env, const ast_node *n);
static flow_kind eval_block(hw_luau_vm *vm, luau_env *env, const ast_node *blk, luau_ret *ret);

static hw_luau_val table_index_get(hw_luau_vm *vm, hw_luau_val obj, hw_luau_val key) {
	if (vm_step(vm) != 0) return hw_luau_nil();
	if (vm->call_depth >= MAX_CALL_DEPTH) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_DEPTH, "__index chain too deep (depth %d)", MAX_CALL_DEPTH);
		return hw_luau_nil();
	}
	if (obj.type == HW_LUAU_STR && obj.as.s) {
		// Allow s:upper(), s:sub(...) via global string table.
		hw_luau_val st = hw_luau_table_get_str(vm->globals, "string");
		if (st.type == HW_LUAU_TABLE && st.as.t) return hw_luau_table_get(st.as.t, key);
		return hw_luau_nil();
	}
	if (obj.type != HW_LUAU_TABLE || !obj.as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to index a non-table value");
		return hw_luau_nil();
	}
	hw_luau_val v = hw_luau_table_get(obj.as.t, key);
	if (v.type != HW_LUAU_NIL) return v;
	if (obj.as.t->mt) {
		hw_luau_val idx = hw_luau_table_get_str(obj.as.t->mt, "__index");
		if (idx.type == HW_LUAU_TABLE && idx.as.t) {
			vm->call_depth++;
			hw_luau_val r = table_index_get(vm, idx, key);
			vm->call_depth--;
			return r;
		}
		if (idx.type == HW_LUAU_FUNC || idx.type == HW_LUAU_CFUNC) {
			hw_luau_val args[2] = {obj, key};
			hw_luau_val out = hw_luau_nil();
			hw_luau_vm_call(vm, idx, args, 2, &out);
			return out;
		}
	}
	return hw_luau_nil();
}

static void table_index_set(hw_luau_vm *vm, hw_luau_val obj, hw_luau_val key, hw_luau_val val) {
	if (vm_step(vm) != 0) return;
	if (vm->call_depth >= MAX_CALL_DEPTH) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_DEPTH, "__newindex chain too deep (depth %d)", MAX_CALL_DEPTH);
		return;
	}
	if (obj.type != HW_LUAU_TABLE || !obj.as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to assign field on a non-table value");
		return;
	}
	if (obj.as.t->mt) {
		hw_luau_val existing = hw_luau_table_get(obj.as.t, key);
		if (existing.type == HW_LUAU_NIL) {
			hw_luau_val nidx = hw_luau_table_get_str(obj.as.t->mt, "__newindex");
			if (nidx.type == HW_LUAU_TABLE && nidx.as.t) {
				vm->call_depth++;
				table_index_set(vm, nidx, key, val);
				vm->call_depth--;
				return;
			}
			if (nidx.type == HW_LUAU_FUNC || nidx.type == HW_LUAU_CFUNC) {
				hw_luau_val args[3] = {obj, key, val};
				hw_luau_val out = hw_luau_nil();
				hw_luau_vm_call(vm, nidx, args, 3, &out);
				return;
			}
		}
	}
	hw_luau_table_set(vm, obj.as.t, key, val);
}

static int std_pcall(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);
static int std_xpcall(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);
static int std_next(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);
static int std_select(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);
static int tbl_unpack_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int math_modf_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);
static int str_find_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out);

static luau_ret vm_call_multi(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs) {
	luau_ret r;
	memset(&r, 0, sizeof(r));
	if (vm_step(vm) != 0) return r;
	if (vm->call_depth >= MAX_CALL_DEPTH) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_DEPTH, "call stack overflow (depth %d)", MAX_CALL_DEPTH);
		return r;
	}
	vm->call_depth++;
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == str_find_fn) {
		if (nargs >= 2 && args[0].type == HW_LUAU_STR && args[1].type == HW_LUAU_STR && args[0].as.s && args[1].as.s) {
			int64_t len = (int64_t)args[0].as.s->len;
			int64_t init = (nargs >= 3 && args[2].type == HW_LUAU_NUM) ? (int64_t)args[2].as.n : 1;
			if (init < 0) init = len + init + 1;
			if (init < 1) init = 1;
			if (init <= len + 1) {
				const char *hay = args[0].as.s->data + (init - 1);
				const char *found = strstr(hay, args[1].as.s->data);
				if (found) {
					int64_t s_idx = (found - args[0].as.s->data) + 1;
					int64_t e_idx = s_idx + (int64_t)args[1].as.s->len - 1;
					r.vals[0] = hw_luau_num((double)s_idx);
					r.vals[1] = hw_luau_num((double)e_idx);
					r.count = 2;
					vm->call_depth--;
					return r;
				}
			}
		}
		r.vals[0] = hw_luau_nil();
		r.count = 1;
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == math_modf_fn) {
		double x = (nargs >= 1 && args[0].type == HW_LUAU_NUM) ? args[0].as.n : 0.0;
		double ip = x >= 0.0 ? hw_luau_floor(x) : hw_luau_ceil(x);
		double fp = (is_inf_d(x) || is_nan_d(x)) ? (is_inf_d(x) ? 0.0 : x) : (x - ip);
		r.vals[0] = hw_luau_num(ip);
		r.vals[1] = hw_luau_num(fp);
		r.count = 2;
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == tbl_unpack_fn) {
		if (nargs >= 1 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
			size_t len = hw_luau_table_len(args[0].as.t);
			int64_t i = (nargs >= 2 && args[1].type == HW_LUAU_NUM) ? (int64_t)args[1].as.n : 1;
			int64_t j = (nargs >= 3 && args[2].type == HW_LUAU_NUM) ? (int64_t)args[2].as.n : (int64_t)len;
			for (int64_t k = i; k <= j && r.count < MAX_RET_VALS; k++) {
				r.vals[r.count++] = hw_luau_table_get_idx(args[0].as.t, k);
			}
		}
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == std_xpcall) {
		if (nargs < 2) {
			r.vals[0] = hw_luau_bool(0);
			r.vals[1] = hw_luau_str_val(hw_luau_str_from_cstr(vm, "bad arguments to 'xpcall'"));
			r.count = 2;
		} else {
			vm->call_depth--;
			luau_ret inner = vm_call_multi(vm, args[0], args + 2, nargs - 2);
			vm->call_depth++;
			if (vm->status == HW_LUAU_ERR_STEP_BUDGET || vm->status == HW_LUAU_ERR_OOM) {
				vm->call_depth--;
				return r;
			}
			if (vm->status != HW_LUAU_OK) {
				hw_luau_str *emsg = hw_luau_str_from_cstr(vm, vm->err);
				hw_luau_vm_clear_error(vm);
				hw_luau_val harg = emsg ? hw_luau_str_val(emsg) : hw_luau_nil();
				hw_luau_val hres = hw_luau_nil();
				vm->call_depth--;
				hw_luau_err hrc = hw_luau_vm_call(vm, args[1], &harg, 1, &hres);
				vm->call_depth++;
				r.vals[0] = hw_luau_bool(0);
				r.vals[1] = (hrc == HW_LUAU_OK) ? hres : harg;
				r.count = 2;
			} else {
				r.vals[0] = hw_luau_bool(1);
				r.count = 1;
				for (int i = 0; i < inner.count && r.count < MAX_RET_VALS; i++) {
					r.vals[r.count++] = inner.vals[i];
				}
			}
		}
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == std_next) {
		if (nargs >= 1 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
			hw_luau_table *t = args[0].as.t;
			size_t idx = 0;
			if (nargs >= 2 && args[1].type != HW_LUAU_NIL) {
				idx = t->count;
				for (size_t i = 0; i < t->count; i++) {
					if (raw_equal(t->entries[i].key, args[1])) {
						idx = i + 1;
						break;
					}
				}
			}
			if (idx < t->count) {
				r.vals[0] = t->entries[idx].key;
				r.vals[1] = t->entries[idx].val;
				r.count = 2;
			} else {
				r.vals[0] = hw_luau_nil();
				r.count = 1;
			}
		} else {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "bad argument #1 to 'next' (table expected)");
		}
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == std_select) {
		if (nargs >= 1 && args[0].type == HW_LUAU_STR && args[0].as.s && strcmp(args[0].as.s->data, "#") == 0) {
			r.vals[0] = hw_luau_num((double)(nargs - 1));
			r.count = 1;
		} else if (nargs >= 1 && args[0].type == HW_LUAU_NUM) {
			int start = (int)args[0].as.n;
			if (start < 0) start = nargs + start;
			if (start < 1) start = 1;
			for (int i = start; i < nargs && r.count < MAX_RET_VALS; i++) r.vals[r.count++] = args[i];
		}
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf == std_pcall) {
		if (nargs < 1) {
			r.vals[0] = hw_luau_bool(0);
			r.vals[1] = hw_luau_str_val(hw_luau_str_from_cstr(vm, "bad argument #1 to 'pcall'"));
			r.count = 2;
		} else {
			vm->call_depth--;
			luau_ret inner = vm_call_multi(vm, args[0], args + 1, nargs - 1);
			vm->call_depth++;
			if (vm->status == HW_LUAU_ERR_STEP_BUDGET || vm->status == HW_LUAU_ERR_OOM) {
				vm->call_depth--;
				return r;
			}
			if (vm->status != HW_LUAU_OK) {
				hw_luau_str *emsg = hw_luau_str_from_cstr(vm, vm->err);
				hw_luau_vm_clear_error(vm);
				r.vals[0] = hw_luau_bool(0);
				r.vals[1] = emsg ? hw_luau_str_val(emsg) : hw_luau_nil();
				r.count = 2;
			} else {
				r.vals[0] = hw_luau_bool(1);
				r.count = 1;
				for (int i = 0; i < inner.count && r.count < MAX_RET_VALS; i++) {
					r.vals[r.count++] = inner.vals[i];
				}
			}
		}
		vm->call_depth--;
		return r;
	}
	if (fn.type == HW_LUAU_CFUNC && fn.as.cf) {
		hw_luau_val out = hw_luau_nil();
		int rc = fn.as.cf(vm, args, nargs, &out);
		if (rc >= 0 && vm->status == HW_LUAU_OK) {
			r.vals[0] = out;
			r.count = 1;
		}
	} else if (fn.type == HW_LUAU_FUNC && fn.as.f) {
		const ast_node *fnode = fn.as.f->fn_node;
		hw_luau_table *prev_fenv = vm->active_fenv;
		if (fn.as.f->fenv) vm->active_fenv = fn.as.f->fenv;
		luau_env *fenv = env_new(vm, fn.as.f->closure);
		if (fenv) {
			for (size_t i = 0; i < fnode->u.fn.params.count; i++) {
				hw_luau_val av = ((int)i < nargs) ? args[i] : hw_luau_nil();
				env_define(vm, fenv, fnode->u.fn.params.names[i], strlen(fnode->u.fn.params.names[i]), av);
			}
			flow_kind fk = eval_block(vm, fenv, fnode->u.fn.body, &r);
			if (fk != FLOW_RETURN) r.count = 0;
		}
		vm->active_fenv = prev_fenv;
	} else if (fn.type == HW_LUAU_TABLE && fn.as.t && fn.as.t->mt) {
		hw_luau_val mm = hw_luau_table_get_str(fn.as.t->mt, "__call");
		if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
			hw_luau_val call_args[MAX_CALL_ARGS];
			int cn = 0;
			call_args[cn++] = fn;
			for (int i = 0; i < nargs && cn < MAX_CALL_ARGS; i++) call_args[cn++] = args[i];
			vm->call_depth--;
			return vm_call_multi(vm, mm, call_args, cn);
		}
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to call a table value");
	} else {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to call a non-function value");
	}
	vm->call_depth--;
	return r;
}

static int try_metamethod_binop(hw_luau_vm *vm, const char *mm_name, hw_luau_val a, hw_luau_val b, hw_luau_val *out) {
	hw_luau_val mm = hw_luau_nil();
	if (a.type == HW_LUAU_TABLE && a.as.t && a.as.t->mt) mm = hw_luau_table_get_str(a.as.t->mt, mm_name);
	if (mm.type == HW_LUAU_NIL && b.type == HW_LUAU_TABLE && b.as.t && b.as.t->mt) {
		mm = hw_luau_table_get_str(b.as.t->mt, mm_name);
	}
	if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
		hw_luau_val args[2] = {a, b};
		hw_luau_vm_call(vm, mm, args, 2, out);
		return 1;
	}
	return 0;
}

static hw_luau_val eval_binop(hw_luau_vm *vm, tok_kind op, hw_luau_val a, hw_luau_val b) {
	if (op == TOK_EQEQ) return hw_luau_bool(hw_luau_val_equal(vm, a, b));
	if (op == TOK_TILDEEQ) return hw_luau_bool(!hw_luau_val_equal(vm, a, b));
	if (op == TOK_DOTDOT) {
		hw_luau_val mm_out = hw_luau_nil();
		if (try_metamethod_binop(vm, "__concat", a, b, &mm_out)) return mm_out;
		hw_luau_str *sa = hw_luau_val_tostring(vm, a);
		hw_luau_str *sb = hw_luau_val_tostring(vm, b);
		if (!sa || !sb) return hw_luau_nil();
		size_t total = sa->len + sb->len;
		hw_luau_str *res = hw_luau_str_new(vm, NULL, total);
		if (!res) return hw_luau_nil();
		memcpy(res->data, sa->data, sa->len);
		memcpy(res->data + sa->len, sb->data, sb->len);
		res->data[total] = '\0';
		res->hash = fnv1a_hash(res->data, total);
		return hw_luau_str_val(res);
	}
	if (op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
		if (a.type == HW_LUAU_NUM && b.type == HW_LUAU_NUM) {
			switch (op) {
			case TOK_LT:
				return hw_luau_bool(a.as.n < b.as.n);
			case TOK_LE:
				return hw_luau_bool(a.as.n <= b.as.n);
			case TOK_GT:
				return hw_luau_bool(a.as.n > b.as.n);
			case TOK_GE:
				return hw_luau_bool(a.as.n >= b.as.n);
			default:
				break;
			}
		}
		if (a.type == HW_LUAU_STR && b.type == HW_LUAU_STR && a.as.s && b.as.s) {
			int cmp = strcmp(a.as.s->data, b.as.s->data);
			switch (op) {
			case TOK_LT:
				return hw_luau_bool(cmp < 0);
			case TOK_LE:
				return hw_luau_bool(cmp <= 0);
			case TOK_GT:
				return hw_luau_bool(cmp > 0);
			case TOK_GE:
				return hw_luau_bool(cmp >= 0);
			default:
				break;
			}
		}
		{
			hw_luau_val mm_out = hw_luau_nil();
			if (op == TOK_LT && try_metamethod_binop(vm, "__lt", a, b, &mm_out)) {
				return hw_luau_bool(hw_luau_val_truthy(mm_out));
			}
			if (op == TOK_LE && try_metamethod_binop(vm, "__le", a, b, &mm_out)) {
				return hw_luau_bool(hw_luau_val_truthy(mm_out));
			}
			if (op == TOK_GT && try_metamethod_binop(vm, "__lt", b, a, &mm_out)) {
				return hw_luau_bool(hw_luau_val_truthy(mm_out));
			}
			if (op == TOK_GE && try_metamethod_binop(vm, "__le", b, a, &mm_out)) {
				return hw_luau_bool(hw_luau_val_truthy(mm_out));
			}
		}
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "invalid comparison operands");
		return hw_luau_nil();
	}
	if (a.type == HW_LUAU_NUM && b.type == HW_LUAU_NUM) {
		switch (op) {
		case TOK_PLUS:
			return hw_luau_num(a.as.n + b.as.n);
		case TOK_MINUS:
			return hw_luau_num(a.as.n - b.as.n);
		case TOK_STAR:
			return hw_luau_num(a.as.n * b.as.n);
		case TOK_SLASH:
			return hw_luau_num(a.as.n / b.as.n);
		case TOK_SLASHSLASH:
			return hw_luau_num(hw_luau_floor(a.as.n / b.as.n));
		case TOK_PERCENT:
			return hw_luau_num(a.as.n - hw_luau_floor(a.as.n / b.as.n) * b.as.n);
		case TOK_CARET:
			return hw_luau_num(hw_luau_pow(a.as.n, b.as.n));
		default:
			break;
		}
	}
	const char *mm_name = NULL;
	switch (op) {
	case TOK_PLUS:
		mm_name = "__add";
		break;
	case TOK_MINUS:
		mm_name = "__sub";
		break;
	case TOK_STAR:
		mm_name = "__mul";
		break;
	case TOK_SLASH:
		mm_name = "__div";
		break;
	case TOK_SLASHSLASH:
		mm_name = "__idiv";
		break;
	case TOK_PERCENT:
		mm_name = "__mod";
		break;
	case TOK_CARET:
		mm_name = "__pow";
		break;
	default:
		break;
	}
	if (mm_name) {
		hw_luau_val out = hw_luau_nil();
		if (try_metamethod_binop(vm, mm_name, a, b, &out)) return out;
	}
	hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "invalid arithmetic operands");
	return hw_luau_nil();
}

static luau_ret eval_expr_multi(hw_luau_vm *vm, luau_env *env, const ast_node *n) {
	luau_ret r;
	memset(&r, 0, sizeof(r));
	if (!n || vm_step(vm) != 0) return r;
	if (n->kind == AST_CALL) {
		hw_luau_val callee = eval_expr(vm, env, n->u.call.callee);
		if (vm->status != HW_LUAU_OK) return r;
		hw_luau_val args[MAX_CALL_ARGS];
		int nargs = 0;
		for (size_t i = 0; i < n->u.call.args.count && nargs < MAX_CALL_ARGS; i++) {
			args[nargs++] = eval_expr(vm, env, n->u.call.args.items[i]);
			if (vm->status != HW_LUAU_OK) return r;
		}
		return vm_call_multi(vm, callee, args, nargs);
	}
	if (n->kind == AST_METHOD_CALL) {
		hw_luau_val obj = eval_expr(vm, env, n->u.mcall.obj);
		if (vm->status != HW_LUAU_OK) return r;
		hw_luau_str *mname = hw_luau_str_new(vm, n->u.mcall.method, n->u.mcall.method_len);
		if (!mname) return r;
		hw_luau_val mfn = table_index_get(vm, obj, hw_luau_str_val(mname));
		if (vm->status != HW_LUAU_OK) return r;
		hw_luau_val args[MAX_CALL_ARGS];
		int nargs = 0;
		args[nargs++] = obj;
		for (size_t i = 0; i < n->u.mcall.args.count && nargs < MAX_CALL_ARGS; i++) {
			args[nargs++] = eval_expr(vm, env, n->u.mcall.args.items[i]);
			if (vm->status != HW_LUAU_OK) return r;
		}
		return vm_call_multi(vm, mfn, args, nargs);
	}
	r.vals[0] = eval_expr(vm, env, n);
	r.count = 1;
	return r;
}

static hw_luau_val eval_expr(hw_luau_vm *vm, luau_env *env, const ast_node *n) {
	if (!n || vm_step(vm) != 0) return hw_luau_nil();
	switch (n->kind) {
	case AST_NIL:
		return hw_luau_nil();
	case AST_BOOL:
		return hw_luau_bool(n->u.b);
	case AST_NUM:
		return hw_luau_num(n->u.num);
	case AST_STR: {
		hw_luau_str *s = hw_luau_str_new(vm, n->u.str.data, n->u.str.len);
		return s ? hw_luau_str_val(s) : hw_luau_nil();
	}
	case AST_VAR: {
		hw_luau_val v = hw_luau_nil();
		if (env_get(env, n->u.var.name, n->u.var.len, &v)) return v;
		if (vm->active_fenv) {
			hw_luau_str *k = hw_luau_str_new(vm, n->u.var.name, n->u.var.len);
			if (!k) return hw_luau_nil();
			return table_index_get(vm, hw_luau_table_val(vm->active_fenv), hw_luau_str_val(k));
		}
		return hw_luau_table_get_str(vm->globals, n->u.var.name);
	}
	case AST_UNOP: {
		hw_luau_val v = eval_expr(vm, env, n->u.unop.rhs);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		if (n->u.unop.op == TOK_NOT) return hw_luau_bool(!hw_luau_val_truthy(v));
		if (n->u.unop.op == TOK_MINUS) {
			if (v.type == HW_LUAU_NUM) return hw_luau_num(-v.as.n);
			if (v.type == HW_LUAU_TABLE && v.as.t && v.as.t->mt) {
				hw_luau_val mm = hw_luau_table_get_str(v.as.t->mt, "__unm");
				if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
					hw_luau_val out = hw_luau_nil();
					hw_luau_vm_call(vm, mm, &v, 1, &out);
					return out;
				}
			}
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to negate non-number");
			return hw_luau_nil();
		}
		if (n->u.unop.op == TOK_HASH) {
			if (v.type == HW_LUAU_STR && v.as.s) return hw_luau_num((double)v.as.s->len);
			if (v.type == HW_LUAU_TABLE && v.as.t) {
				if (v.as.t->mt) {
					hw_luau_val mm = hw_luau_table_get_str(v.as.t->mt, "__len");
					if (mm.type == HW_LUAU_FUNC || mm.type == HW_LUAU_CFUNC) {
						hw_luau_val out = hw_luau_nil();
						hw_luau_vm_call(vm, mm, &v, 1, &out);
						return out;
					}
				}
				return hw_luau_num((double)hw_luau_table_len(v.as.t));
			}
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to get length of invalid type");
			return hw_luau_nil();
		}
		return hw_luau_nil();
	}
	case AST_BINOP: {
		if (n->u.binop.op == TOK_AND) {
			hw_luau_val l = eval_expr(vm, env, n->u.binop.lhs);
			if (vm->status != HW_LUAU_OK || !hw_luau_val_truthy(l)) return l;
			return eval_expr(vm, env, n->u.binop.rhs);
		}
		if (n->u.binop.op == TOK_OR) {
			hw_luau_val l = eval_expr(vm, env, n->u.binop.lhs);
			if (vm->status != HW_LUAU_OK || hw_luau_val_truthy(l)) return l;
			return eval_expr(vm, env, n->u.binop.rhs);
		}
		hw_luau_val l = eval_expr(vm, env, n->u.binop.lhs);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		hw_luau_val r = eval_expr(vm, env, n->u.binop.rhs);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		return eval_binop(vm, n->u.binop.op, l, r);
	}
	case AST_INDEX: {
		hw_luau_val obj = eval_expr(vm, env, n->u.idx.obj);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		hw_luau_val key = eval_expr(vm, env, n->u.idx.key);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		return table_index_get(vm, obj, key);
	}
	case AST_CALL:
	case AST_METHOD_CALL: {
		luau_ret mr = eval_expr_multi(vm, env, n);
		return mr.count > 0 ? mr.vals[0] : hw_luau_nil();
	}
	case AST_TABLE: {
		hw_luau_table *t = hw_luau_table_new(vm);
		if (!t) return hw_luau_nil();
		int64_t arr_idx = 1;
		for (size_t i = 0; i < n->u.tbl.count; i++) {
			hw_luau_val val = eval_expr(vm, env, n->u.tbl.fields[i].val);
			if (vm->status != HW_LUAU_OK) return hw_luau_nil();
			if (n->u.tbl.fields[i].key) {
				hw_luau_val key = eval_expr(vm, env, n->u.tbl.fields[i].key);
				if (vm->status != HW_LUAU_OK) return hw_luau_nil();
				hw_luau_table_set(vm, t, key, val);
			} else {
				hw_luau_table_set_idx(vm, t, arr_idx++, val);
			}
			if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		}
		return hw_luau_table_val(t);
	}
	case AST_FUNC: {
		hw_luau_func *f = hw_luau_alloc(vm, sizeof(*f));
		if (!f) return hw_luau_nil();
		f->hdr.kind = OBJ_FUNC;
		f->hdr.next = vm->objs;
		vm->objs = &f->hdr;
		f->fn_node = n;
		f->closure = env;
		f->fenv = vm->active_fenv;
		hw_luau_val v;
		v.type = HW_LUAU_FUNC;
		v.as.f = f;
		return v;
	}
	case AST_IF_EXPR: {
		hw_luau_val c = eval_expr(vm, env, n->u.if_expr.cond);
		if (vm->status != HW_LUAU_OK) return hw_luau_nil();
		return hw_luau_val_truthy(c) ? eval_expr(vm, env, n->u.if_expr.then_e)
		                             : eval_expr(vm, env, n->u.if_expr.else_e);
	}
	default:
		return hw_luau_nil();
	}
}

static void assign_target(hw_luau_vm *vm, luau_env *env, const ast_node *lhs, hw_luau_val val) {
	if (lhs->kind == AST_VAR) {
		if (!env_set_existing(env, lhs->u.var.name, lhs->u.var.len, val)) {
			hw_luau_table *gt = vm->active_fenv ? vm->active_fenv : vm->globals;
			hw_luau_table_set_str(vm, gt, lhs->u.var.name, val);
		}
	} else if (lhs->kind == AST_INDEX) {
		hw_luau_val obj = eval_expr(vm, env, lhs->u.idx.obj);
		if (vm->status != HW_LUAU_OK) return;
		hw_luau_val key = eval_expr(vm, env, lhs->u.idx.key);
		if (vm->status != HW_LUAU_OK) return;
		table_index_set(vm, obj, key, val);
	} else {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "invalid assignment target");
	}
}

static flow_kind eval_stmt(hw_luau_vm *vm, luau_env *env, const ast_node *s, luau_ret *ret) {
	if (!s || vm_step(vm) != 0) return FLOW_ERR;
	switch (s->kind) {
	case AST_BLOCK: {
		luau_env *inner = env_new(vm, env);
		if (!inner) return FLOW_ERR;
		return eval_block(vm, inner, s, ret);
	}
	case AST_LOCAL: {
		hw_luau_val vals[MAX_CALL_ARGS];
		int nvals = 0;
		for (size_t i = 0; i < s->u.local.init.count && nvals < MAX_CALL_ARGS; i++) {
			if (i + 1 == s->u.local.init.count) {
				luau_ret mr = eval_expr_multi(vm, env, s->u.local.init.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
				for (int j = 0; j < mr.count && nvals < MAX_CALL_ARGS; j++) vals[nvals++] = mr.vals[j];
			} else {
				vals[nvals++] = eval_expr(vm, env, s->u.local.init.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			}
		}
		for (size_t i = 0; i < s->u.local.names.count; i++) {
			hw_luau_val v = ((int)i < nvals) ? vals[i] : hw_luau_nil();
			if (env_define(vm, env, s->u.local.names.names[i], strlen(s->u.local.names.names[i]), v) != 0) {
				return FLOW_ERR;
			}
		}
		return FLOW_NONE;
	}
	case AST_ASSIGN: {
		hw_luau_val vals[MAX_CALL_ARGS];
		int nvals = 0;
		for (size_t i = 0; i < s->u.assign.rhs.count && nvals < MAX_CALL_ARGS; i++) {
			if (i + 1 == s->u.assign.rhs.count) {
				luau_ret mr = eval_expr_multi(vm, env, s->u.assign.rhs.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
				for (int j = 0; j < mr.count && nvals < MAX_CALL_ARGS; j++) vals[nvals++] = mr.vals[j];
			} else {
				vals[nvals++] = eval_expr(vm, env, s->u.assign.rhs.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			}
		}
		for (size_t i = 0; i < s->u.assign.lhs.count; i++) {
			hw_luau_val v = ((int)i < nvals) ? vals[i] : hw_luau_nil();
			assign_target(vm, env, s->u.assign.lhs.items[i], v);
			if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		}
		return FLOW_NONE;
	}
	case AST_COMPOUND: {
		hw_luau_val cur = eval_expr(vm, env, s->u.compound.lhs);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		hw_luau_val rhs = eval_expr(vm, env, s->u.compound.rhs);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		tok_kind bop = TOK_PLUS;
		switch (s->u.compound.op) {
		case TOK_PLUSEQ:
			bop = TOK_PLUS;
			break;
		case TOK_MINUSEQ:
			bop = TOK_MINUS;
			break;
		case TOK_STAREQ:
			bop = TOK_STAR;
			break;
		case TOK_SLASHEQ:
			bop = TOK_SLASH;
			break;
		case TOK_PERCENTEQ:
			bop = TOK_PERCENT;
			break;
		case TOK_CARETEQ:
			bop = TOK_CARET;
			break;
		case TOK_DOTDOTEQ:
			bop = TOK_DOTDOT;
			break;
		default:
			break;
		}
		hw_luau_val res = eval_binop(vm, bop, cur, rhs);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		assign_target(vm, env, s->u.compound.lhs, res);
		return vm->status == HW_LUAU_OK ? FLOW_NONE : FLOW_ERR;
	}
	case AST_IF: {
		hw_luau_val c = eval_expr(vm, env, s->u.if_s.cond);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		if (hw_luau_val_truthy(c)) {
			luau_env *inner = env_new(vm, env);
			return inner ? eval_block(vm, inner, s->u.if_s.then_b, ret) : FLOW_ERR;
		} else if (s->u.if_s.else_b) {
			if (s->u.if_s.else_b->kind == AST_IF) return eval_stmt(vm, env, s->u.if_s.else_b, ret);
			luau_env *inner = env_new(vm, env);
			return inner ? eval_block(vm, inner, s->u.if_s.else_b, ret) : FLOW_ERR;
		}
		return FLOW_NONE;
	}
	case AST_WHILE:
		for (;;) {
			if (vm_step(vm) != 0) return FLOW_ERR;
			hw_luau_val c = eval_expr(vm, env, s->u.loop.cond);
			if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			if (!hw_luau_val_truthy(c)) break;
			luau_env *inner = env_new(vm, env);
			if (!inner) return FLOW_ERR;
			flow_kind fk = eval_block(vm, inner, s->u.loop.body, ret);
			if (fk == FLOW_BREAK) break;
			if (fk == FLOW_RETURN || fk == FLOW_ERR) return fk;
		}
		return FLOW_NONE;
	case AST_REPEAT:
		for (;;) {
			if (vm_step(vm) != 0) return FLOW_ERR;
			luau_env *inner = env_new(vm, env);
			if (!inner) return FLOW_ERR;
			flow_kind fk = eval_block(vm, inner, s->u.loop.body, ret);
			if (fk == FLOW_BREAK) break;
			if (fk == FLOW_RETURN || fk == FLOW_ERR) return fk;
			hw_luau_val c = eval_expr(vm, inner, s->u.loop.cond);
			if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			if (hw_luau_val_truthy(c)) break;
		}
		return FLOW_NONE;
	case AST_FOR_NUM: {
		hw_luau_val vstart = eval_expr(vm, env, s->u.for_num.start);
		hw_luau_val vstop = eval_expr(vm, env, s->u.for_num.stop);
		hw_luau_val vstep = s->u.for_num.step ? eval_expr(vm, env, s->u.for_num.step) : hw_luau_num(1.0);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		if (vstart.type != HW_LUAU_NUM || vstop.type != HW_LUAU_NUM || vstep.type != HW_LUAU_NUM) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "numeric for requires number bounds");
			return FLOW_ERR;
		}
		double cur = vstart.as.n;
		double stop = vstop.as.n;
		double step = vstep.as.n;
		if (step == 0.0) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "for loop step cannot be 0");
			return FLOW_ERR;
		}
		while ((step > 0.0 && cur <= stop) || (step < 0.0 && cur >= stop)) {
			if (vm_step(vm) != 0) return FLOW_ERR;
			luau_env *inner = env_new(vm, env);
			if (!inner) return FLOW_ERR;
			env_define(vm, inner, s->u.for_num.var, s->u.for_num.var_len, hw_luau_num(cur));
			flow_kind fk = eval_block(vm, inner, s->u.for_num.body, ret);
			if (fk == FLOW_BREAK) break;
			if (fk == FLOW_RETURN || fk == FLOW_ERR) return fk;
			cur += step;
		}
		return FLOW_NONE;
	}
	case AST_FOR_IN: {
		// Support pairs(t), ipairs(t), or generic iterator (fn, state, ctrl).
		if (s->u.for_in.iters.count == 0) return FLOW_NONE;
		luau_ret it = eval_expr_multi(vm, env, s->u.for_in.iters.items[0]);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		hw_luau_val iter_fn = it.count > 0 ? it.vals[0] : hw_luau_nil();
		hw_luau_val state = it.count > 1 ? it.vals[1] : hw_luau_nil();
		hw_luau_val ctrl = it.count > 2 ? it.vals[2] : hw_luau_nil();
		if (s->u.for_in.iters.count > 1) state = eval_expr(vm, env, s->u.for_in.iters.items[1]);
		if (s->u.for_in.iters.count > 2) ctrl = eval_expr(vm, env, s->u.for_in.iters.items[2]);
		if (vm->status != HW_LUAU_OK) return FLOW_ERR;
		// Fast path: if iter_fn is nil and state is a table (Luau generalized iteration `for k, v in t`).
		if (iter_fn.type == HW_LUAU_TABLE && iter_fn.as.t) {
			hw_luau_table *tbl = iter_fn.as.t;
			for (size_t i = 0; i < tbl->count; i++) {
				if (vm_step(vm) != 0) return FLOW_ERR;
				luau_env *inner = env_new(vm, env);
				if (!inner) return FLOW_ERR;
				if (s->u.for_in.vars.count >= 1) {
					env_define(vm, inner, s->u.for_in.vars.names[0], strlen(s->u.for_in.vars.names[0]),
					           tbl->entries[i].key);
				}
				if (s->u.for_in.vars.count >= 2) {
					env_define(vm, inner, s->u.for_in.vars.names[1], strlen(s->u.for_in.vars.names[1]),
					           tbl->entries[i].val);
				}
				flow_kind fk = eval_block(vm, inner, s->u.for_in.body, ret);
				if (fk == FLOW_BREAK) break;
				if (fk == FLOW_RETURN || fk == FLOW_ERR) return fk;
			}
			return FLOW_NONE;
		}
		for (;;) {
			if (vm_step(vm) != 0) return FLOW_ERR;
			hw_luau_val args[2] = {state, ctrl};
			luau_ret step_r = vm_call_multi(vm, iter_fn, args, 2);
			if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			if (step_r.count == 0 || step_r.vals[0].type == HW_LUAU_NIL) break;
			ctrl = step_r.vals[0];
			luau_env *inner = env_new(vm, env);
			if (!inner) return FLOW_ERR;
			for (size_t i = 0; i < s->u.for_in.vars.count; i++) {
				hw_luau_val v = ((int)i < step_r.count) ? step_r.vals[i] : hw_luau_nil();
				env_define(vm, inner, s->u.for_in.vars.names[i], strlen(s->u.for_in.vars.names[i]), v);
			}
			flow_kind fk = eval_block(vm, inner, s->u.for_in.body, ret);
			if (fk == FLOW_BREAK) break;
			if (fk == FLOW_RETURN || fk == FLOW_ERR) return fk;
		}
		return FLOW_NONE;
	}
	case AST_RETURN:
		ret->count = 0;
		for (size_t i = 0; i < s->u.ret.count && ret->count < MAX_RET_VALS; i++) {
			if (i + 1 == s->u.ret.count) {
				luau_ret mr = eval_expr_multi(vm, env, s->u.ret.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
				for (int j = 0; j < mr.count && ret->count < MAX_RET_VALS; j++) ret->vals[ret->count++] = mr.vals[j];
			} else {
				ret->vals[ret->count++] = eval_expr(vm, env, s->u.ret.items[i]);
				if (vm->status != HW_LUAU_OK) return FLOW_ERR;
			}
		}
		return FLOW_RETURN;
	case AST_BREAK:
		return FLOW_BREAK;
	case AST_CONTINUE:
		return FLOW_CONTINUE;
	case AST_EXPR_STMT:
		(void)eval_expr_multi(vm, env, s->u.expr_stmt);
		return vm->status == HW_LUAU_OK ? FLOW_NONE : FLOW_ERR;
	default:
		return FLOW_NONE;
	}
}

static flow_kind eval_block(hw_luau_vm *vm, luau_env *env, const ast_node *blk, luau_ret *ret) {
	if (!blk || blk->kind != AST_BLOCK) return FLOW_NONE;
	for (size_t i = 0; i < blk->u.block.count; i++) {
		flow_kind fk = eval_stmt(vm, env, blk->u.block.items[i], ret);
		if (fk != FLOW_NONE) return fk;
	}
	return FLOW_NONE;
}

// ---- Sandboxed Standard Library (no os, no io, no require) ------------------------------------

static int std_print_common(hw_luau_vm *vm, const hw_luau_val *args, int nargs, int is_warn) {
	char line[1024];
	size_t pos = 0;
	for (int i = 0; i < nargs; i++) {
		if (i > 0 && pos + 1 < sizeof(line)) line[pos++] = '\t';
		hw_luau_str *s = hw_luau_val_tostring(vm, args[i]);
		if (vm->status != HW_LUAU_OK) return -1;
		if (s && s->len > 0) {
			size_t avail = sizeof(line) - 1 - pos;
			size_t cp = s->len < avail ? s->len : avail;
			memcpy(line + pos, s->data, cp);
			pos += cp;
		}
	}
	line[pos] = '\0';
	hw_luau_vm_emit_print(vm, is_warn, line);
	return 0;
}

static int std_print(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	return std_print_common(vm, args, nargs, 0);
}

static int std_warn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	return std_print_common(vm, args, nargs, 1);
}

static int std_tostring(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	hw_luau_val v = nargs > 0 ? args[0] : hw_luau_nil();
	hw_luau_str *s = hw_luau_val_tostring(vm, v);
	*out = s ? hw_luau_str_val(s) : hw_luau_nil();
	return 0;
}

static int std_tonumber(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	if (nargs == 0) {
		*out = hw_luau_nil();
		return 0;
	}
	if (nargs >= 2 && args[1].type == HW_LUAU_NUM) {
		int base = (int)args[1].as.n;
		if (base < 2 || base > 36 || args[0].type != HW_LUAU_STR || !args[0].as.s) {
			*out = hw_luau_nil();
			return 0;
		}
		const char *s = args[0].as.s->data;
		while (isspace((unsigned char)*s)) s++;
		char *end = NULL;
		long long iv = strtoll(s, &end, base);
		if (end && end != s) {
			while (isspace((unsigned char)*end)) end++;
			if (*end == '\0') {
				*out = hw_luau_num((double)iv);
				return 0;
			}
		}
		*out = hw_luau_nil();
		return 0;
	}
	if (args[0].type == HW_LUAU_NUM) {
		*out = args[0];
		return 0;
	}
	if (args[0].type == HW_LUAU_STR && args[0].as.s) {
		const char *s = args[0].as.s->data;
		while (isspace((unsigned char)*s)) s++;
		char *end = NULL;
		double d = strtod(s, &end);
		if (end && end != s) {
			while (isspace((unsigned char)*end)) end++;
			if (*end == '\0') {
				*out = hw_luau_num(d);
				return 0;
			}
		}
	}
	*out = hw_luau_nil();
	return 0;
}

static const char *type_name(hw_luau_type t) {
	switch (t) {
	case HW_LUAU_NIL:
		return "nil";
	case HW_LUAU_BOOL:
		return "boolean";
	case HW_LUAU_NUM:
		return "number";
	case HW_LUAU_STR:
		return "string";
	case HW_LUAU_TABLE:
		return "table";
	case HW_LUAU_FUNC:
	case HW_LUAU_CFUNC:
		return "function";
	}
	return "nil";
}

static int std_type(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	hw_luau_type t = nargs > 0 ? args[0].type : HW_LUAU_NIL;
	hw_luau_str *s = hw_luau_str_from_cstr(vm, type_name(t));
	*out = s ? hw_luau_str_val(s) : hw_luau_nil();
	return 0;
}

static int std_typeof(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs > 0 && args[0].type == HW_LUAU_TABLE && args[0].as.t && args[0].as.t->mt) {
		hw_luau_val tt = hw_luau_table_get_str(args[0].as.t->mt, "__type");
		if (tt.type == HW_LUAU_STR) {
			*out = tt;
			return 0;
		}
	}
	return std_type(vm, args, nargs, out);
}

static int std_error(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	hw_luau_str *s = nargs > 0 ? hw_luau_val_tostring(vm, args[0]) : hw_luau_str_from_cstr(vm, "error");
	hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "%s", s ? s->data : "error");
	return -1;
}

static int std_assert(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs > 0 && hw_luau_val_truthy(args[0])) {
		*out = args[0];
		return 0;
	}
	const char *msg = "assertion failed!";
	if (nargs > 1) {
		hw_luau_str *s = hw_luau_val_tostring(vm, args[1]);
		if (s) msg = s->data;
	}
	hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "%s", msg);
	*out = hw_luau_nil();
	return -1;
}

static int std_setmetatable(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs < 2 || args[0].type != HW_LUAU_TABLE || !args[0].as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "setmetatable expects (table, table|nil)");
		return -1;
	}
	if (args[0].as.t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "cannot modify a readonly table");
		return -1;
	}
	if (args[0].as.t->mt) {
		hw_luau_val prot = hw_luau_table_get_str(args[0].as.t->mt, "__metatable");
		if (prot.type != HW_LUAU_NIL) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "cannot change a protected metatable");
			return -1;
		}
	}
	hw_luau_table_set_metatable(args[0].as.t, args[1].type == HW_LUAU_TABLE ? args[1].as.t : NULL);
	*out = args[0];
	return 0;
}

static int std_getmetatable(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	if (nargs > 0 && args[0].type == HW_LUAU_TABLE && args[0].as.t && args[0].as.t->mt) {
		hw_luau_val prot = hw_luau_table_get_str(args[0].as.t->mt, "__metatable");
		if (prot.type != HW_LUAU_NIL) {
			*out = prot;
			return 0;
		}
		*out = hw_luau_table_val(args[0].as.t->mt);
		return 0;
	}
	*out = hw_luau_nil();
	return 0;
}

static int std_rawget(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	if (nargs < 2 || args[0].type != HW_LUAU_TABLE || !args[0].as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	*out = hw_luau_table_get(args[0].as.t, args[1]);
	return 0;
}

static int std_rawset(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs < 3 || args[0].type != HW_LUAU_TABLE || !args[0].as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "rawset expects (table, key, value)");
		return -1;
	}
	if (hw_luau_table_set(vm, args[0].as.t, args[1], args[2]) != 0) return -1;
	*out = args[0];
	return 0;
}

static int std_rawequal(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	hw_luau_val a = nargs > 0 ? args[0] : hw_luau_nil();
	hw_luau_val b = nargs > 1 ? args[1] : hw_luau_nil();
	*out = hw_luau_bool(raw_equal(a, b));
	return 0;
}

static int std_rawlen(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs > 0 && args[0].type == HW_LUAU_STR && args[0].as.s) {
		*out = hw_luau_num((double)args[0].as.s->len);
		return 0;
	}
	if (nargs > 0 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
		*out = hw_luau_num((double)hw_luau_table_len(args[0].as.t));
		return 0;
	}
	hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "rawlen expects string or table");
	return -1;
}

static int std_pairs(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	// Returns the table directly; AST_FOR_IN iterates tables directly when iter_fn is a table.
	*out = nargs > 0 ? args[0] : hw_luau_nil();
	return 0;
}

static int std_ipairs(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	*out = nargs > 0 ? args[0] : hw_luau_nil();
	return 0;
}

// pcall is handled specially in std_pcall via vm_call_multi (returning ok bool; sandbox limits cannot be caught).
static int std_pcall(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs < 1) {
		*out = hw_luau_bool(0);
		return 0;
	}
	hw_luau_val res = hw_luau_nil();
	hw_luau_err rc = hw_luau_vm_call(vm, args[0], args + 1, nargs - 1, &res);
	// Sandbox limits (step budget & OOM) MUST NOT be swallowable by pcall!
	if (rc == HW_LUAU_ERR_STEP_BUDGET || rc == HW_LUAU_ERR_OOM) {
		*out = hw_luau_bool(0);
		return -1;
	}
	if (rc != HW_LUAU_OK) {
		hw_luau_vm_clear_error(vm);
		*out = hw_luau_bool(0);
		return 0;
	}
	*out = hw_luau_bool(1);
	return 0;
}

// ---- math library (deterministic, zero -lm) ---------------------------------------------------

static uint64_t vm_xorshift64(hw_luau_vm *vm) {
	uint64_t x = vm->rng_state;
	if (x == 0) x = HW_LUAU_DEFAULT_SEED;
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	vm->rng_state = x;
	return x * 2685821657736338717ULL;
}

static double arg_num(const hw_luau_val *args, int nargs, int idx, double def) {
	if (idx < nargs && args[idx].type == HW_LUAU_NUM) return args[idx].as.n;
	return def;
}

static int math_abs(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(abs_d(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_floor_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_floor(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_ceil_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_ceil(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_sqrt_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_sqrt(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_sin_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_sin(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_cos_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_cos(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_tan_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_tan(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_atan2_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_atan2(arg_num(a, n, 0, 0.0), arg_num(a, n, 1, 1.0)));
	return 0;
}

static int math_atan_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(atan_d(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_asin_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	if (x < -1.0 || x > 1.0 || is_nan_d(x)) {
		*out = hw_luau_num(0.0 / 0.0);
	} else {
		*out = hw_luau_num(hw_luau_atan2(x, hw_luau_sqrt(1.0 - x * x)));
	}
	return 0;
}

static int math_acos_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 1.0);
	if (x < -1.0 || x > 1.0 || is_nan_d(x)) {
		*out = hw_luau_num(0.0 / 0.0);
	} else {
		*out = hw_luau_num(hw_luau_atan2(hw_luau_sqrt(1.0 - x * x), x));
	}
	return 0;
}

static int math_modf_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	*out = hw_luau_num(x >= 0.0 ? hw_luau_floor(x) : hw_luau_ceil(x));
	return 0;
}

static int math_lerp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	double y = arg_num(a, n, 1, 0.0);
	double t = arg_num(a, n, 2, 0.0);
	*out = hw_luau_num(x + (y - x) * t);
	return 0;
}

static int math_map_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	double in_min = arg_num(a, n, 1, 0.0);
	double in_max = arg_num(a, n, 2, 1.0);
	double out_min = arg_num(a, n, 3, 0.0);
	double out_max = arg_num(a, n, 4, 1.0);
	if (in_max == in_min) {
		*out = hw_luau_num(out_min);
		return 0;
	}
	*out = hw_luau_num(out_min + (x - in_min) * (out_max - out_min) / (in_max - in_min));
	return 0;
}

static int math_isnan_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_bool(n >= 1 && a[0].type == HW_LUAU_NUM && is_nan_d(a[0].as.n));
	return 0;
}

static int math_isinf_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_bool(n >= 1 && a[0].type == HW_LUAU_NUM && is_inf_d(a[0].as.n));
	return 0;
}

static int math_pow_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_pow(arg_num(a, n, 0, 0.0), arg_num(a, n, 1, 1.0)));
	return 0;
}

static int math_exp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(exp_d(arg_num(a, n, 0, 0.0)));
	return 0;
}

static int math_log_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 1.0);
	if (n >= 2 && a[1].type == HW_LUAU_NUM) {
		*out = hw_luau_num(log_d(x) / log_d(a[1].as.n));
	} else {
		*out = hw_luau_num(log_d(x));
	}
	return 0;
}

static int math_fmod_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(hw_luau_fmod(arg_num(a, n, 0, 0.0), arg_num(a, n, 1, 1.0)));
	return 0;
}

static int math_min_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n == 0) {
		*out = hw_luau_nil();
		return 0;
	}
	double m = arg_num(a, n, 0, 0.0);
	for (int i = 1; i < n; i++) {
		double v = arg_num(a, n, i, m);
		if (v < m) m = v;
	}
	*out = hw_luau_num(m);
	return 0;
}

static int math_max_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n == 0) {
		*out = hw_luau_nil();
		return 0;
	}
	double m = arg_num(a, n, 0, 0.0);
	for (int i = 1; i < n; i++) {
		double v = arg_num(a, n, i, m);
		if (v > m) m = v;
	}
	*out = hw_luau_num(m);
	return 0;
}

static int math_clamp_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	double lo = arg_num(a, n, 1, 0.0);
	double hi = arg_num(a, n, 2, 1.0);
	if (x < lo) x = lo;
	if (x > hi) x = hi;
	*out = hw_luau_num(x);
	return 0;
}

static int math_deg_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(arg_num(a, n, 0, 0.0) * (180.0 / LUAU_PI));
	return 0;
}

static int math_rad_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num(arg_num(a, n, 0, 0.0) * (LUAU_PI / 180.0));
	return 0;
}

static int math_sign_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	*out = hw_luau_num(x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0));
	return 0;
}

static int math_round_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	double x = arg_num(a, n, 0, 0.0);
	*out = hw_luau_num(x >= 0.0 ? hw_luau_floor(x + 0.5) : hw_luau_ceil(x - 0.5));
	return 0;
}

static int math_random_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	uint64_t r = vm_xorshift64(vm);
	double u = (double)(r >> 11) * (1.0 / 9007199254740992.0);
	if (n == 0) {
		*out = hw_luau_num(u);
	} else if (n == 1) {
		int64_t hi = (int64_t)arg_num(a, n, 0, 1.0);
		if (hi < 1) hi = 1;
		*out = hw_luau_num((double)(1 + (int64_t)(r % (uint64_t)hi)));
	} else {
		int64_t lo = (int64_t)arg_num(a, n, 0, 1.0);
		int64_t hi = (int64_t)arg_num(a, n, 1, 1.0);
		if (hi < lo) hi = lo;
		uint64_t span = (uint64_t)(hi - lo) + 1u;
		*out = hw_luau_num((double)(lo + (int64_t)(r % span)));
	}
	return 0;
}

static int math_randomseed_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	uint64_t seed = (uint64_t)(int64_t)arg_num(a, n, 0, 1.0);
	vm->rng_state = seed ? seed : HW_LUAU_DEFAULT_SEED;
	*out = hw_luau_nil();
	return 0;
}

// ---- string library ---------------------------------------------------------------------------

static int str_len_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	size_t l = (n > 0 && a[0].type == HW_LUAU_STR && a[0].as.s) ? a[0].as.s->len : 0;
	*out = hw_luau_num((double)l);
	return 0;
}

static int str_upper_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n == 0 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_str *res = hw_luau_str_new(vm, a[0].as.s->data, a[0].as.s->len);
	if (!res) return -1;
	for (size_t i = 0; i < res->len; i++) res->data[i] = (char)toupper((unsigned char)res->data[i]);
	res->hash = fnv1a_hash(res->data, res->len);
	*out = hw_luau_str_val(res);
	return 0;
}

static int str_lower_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n == 0 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_str *res = hw_luau_str_new(vm, a[0].as.s->data, a[0].as.s->len);
	if (!res) return -1;
	for (size_t i = 0; i < res->len; i++) res->data[i] = (char)tolower((unsigned char)res->data[i]);
	res->hash = fnv1a_hash(res->data, res->len);
	*out = hw_luau_str_val(res);
	return 0;
}

static int str_sub_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	int64_t len = (int64_t)a[0].as.s->len;
	int64_t i = (int64_t)arg_num(a, n, 1, 1.0);
	int64_t j = (n >= 3) ? (int64_t)arg_num(a, n, 2, (double)len) : len;
	if (i < 0) i = len + i + 1;
	if (j < 0) j = len + j + 1;
	if (i < 1) i = 1;
	if (j > len) j = len;
	if (i > j) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	hw_luau_str *res = hw_luau_str_new(vm, a[0].as.s->data + (i - 1), (size_t)(j - i + 1));
	*out = res ? hw_luau_str_val(res) : hw_luau_nil();
	return 0;
}

static int str_find_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	if (n < 2 || a[0].type != HW_LUAU_STR || a[1].type != HW_LUAU_STR || !a[0].as.s || !a[1].as.s) {
		*out = hw_luau_nil();
		return 0;
	}
	const char *found = strstr(a[0].as.s->data, a[1].as.s->data);
	if (!found) {
		*out = hw_luau_nil();
		return 0;
	}
	*out = hw_luau_num((double)((found - a[0].as.s->data) + 1));
	return 0;
}

static int str_format_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	char buf[1024];
	size_t pos = 0;
	const char *fmt = a[0].as.s->data;
	int arg_i = 1;
	for (size_t i = 0; fmt[i] && pos + 1 < sizeof(buf); i++) {
		if (fmt[i] != '%') {
			buf[pos++] = fmt[i];
			continue;
		}
		i++;
		if (fmt[i] == '%') {
			buf[pos++] = '%';
			continue;
		}
		// Optional flags/width/precision like %02d or %.2f
		int zero_pad = 0;
		int width = 0;
		if (fmt[i] == '0') {
			zero_pad = 1;
			i++;
		}
		while (isdigit((unsigned char)fmt[i])) {
			width = width * 10 + (fmt[i] - '0');
			i++;
		}
		if (width > 64) width = 64;
		int prec = -1;
		if (fmt[i] == '.') {
			i++;
			prec = 0;
			while (isdigit((unsigned char)fmt[i])) {
				prec = prec * 10 + (fmt[i] - '0');
				i++;
			}
		}
		char spec = fmt[i];
		if (!spec) break;
		hw_luau_val av = (arg_i < n) ? a[arg_i++] : hw_luau_nil();
		char tmp[128];
		int w = 0;
		if (spec == 's') {
			hw_luau_str *s = hw_luau_val_tostring(vm, av);
			if (s) {
				size_t avail = sizeof(buf) - 1 - pos;
				size_t cp = s->len < avail ? s->len : avail;
				memcpy(buf + pos, s->data, cp);
				pos += cp;
			}
			continue;
		} else if (spec == 'q') {
			hw_luau_str *s = hw_luau_val_tostring(vm, av);
			if (pos + 1 < sizeof(buf)) buf[pos++] = '"';
			if (s) {
				for (size_t k = 0; k < s->len && pos + 2 < sizeof(buf); k++) {
					char ch = s->data[k];
					if (ch == '"' || ch == '\\') {
						buf[pos++] = '\\';
						buf[pos++] = ch;
					} else if (ch == '\n') {
						buf[pos++] = '\\';
						buf[pos++] = 'n';
					} else {
						buf[pos++] = ch;
					}
				}
			}
			if (pos + 1 < sizeof(buf)) buf[pos++] = '"';
			continue;
		} else if (spec == 'c') {
			tmp[0] = (char)(unsigned char)(int)(av.type == HW_LUAU_NUM ? av.as.n : 0.0);
			w = 1;
		} else if (spec == 'd' || spec == 'i') {
			long long iv = (long long)(av.type == HW_LUAU_NUM ? av.as.n : 0.0);
			if (zero_pad && width > 0) {
				w = snprintf(tmp, sizeof(tmp), "%0*lld", width, iv);
			} else if (width > 0) {
				w = snprintf(tmp, sizeof(tmp), "%*lld", width, iv);
			} else {
				w = luau_fmt_i64(tmp, (int64_t)iv);
			}
		} else if (spec == 'u') {
			unsigned long long uv = (unsigned long long)(av.type == HW_LUAU_NUM ? av.as.n : 0.0);
			w = zero_pad && width > 0 ? snprintf(tmp, sizeof(tmp), "%0*llu", width, uv)
			                          : luau_fmt_u64(tmp, (uint64_t)uv);
		} else if (spec == 'x') {
			unsigned long long uv = (unsigned long long)(av.type == HW_LUAU_NUM ? av.as.n : 0.0);
			w = zero_pad && width > 0 ? snprintf(tmp, sizeof(tmp), "%0*llx", width, uv)
			                          : luau_fmt_hex(tmp, (uint64_t)uv, 0);
		} else if (spec == 'X') {
			unsigned long long uv = (unsigned long long)(av.type == HW_LUAU_NUM ? av.as.n : 0.0);
			w = zero_pad && width > 0 ? snprintf(tmp, sizeof(tmp), "%0*llX", width, uv)
			                          : luau_fmt_hex(tmp, (uint64_t)uv, 1);
		} else if (spec == 'g') {
			double d = av.type == HW_LUAU_NUM ? av.as.n : 0.0;
			w = (prec >= 0 && prec <= 15) ? snprintf(tmp, sizeof(tmp), "%.*g", prec, d)
			                              : snprintf(tmp, sizeof(tmp), "%.14g", d);
		} else if (spec == 'f') {
			double d = av.type == HW_LUAU_NUM ? av.as.n : 0.0;
			if (prec >= 0 && prec <= 12) {
				w = snprintf(tmp, sizeof(tmp), "%.*f", prec, d);
			} else {
				w = snprintf(tmp, sizeof(tmp), "%f", d);
			}
		}
		if (w > 0) {
			size_t avail = sizeof(buf) - 1 - pos;
			size_t cp = (size_t)w < avail ? (size_t)w : avail;
			memcpy(buf + pos, tmp, cp);
			pos += cp;
		}
	}
	buf[pos] = '\0';
	hw_luau_str *res = hw_luau_str_new(vm, buf, pos);
	*out = res ? hw_luau_str_val(res) : hw_luau_nil();
	return 0;
}

static int str_split_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return -1;
	if (n < 1 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_table_val(t);
		return 0;
	}
	const char *s = a[0].as.s->data;
	const char *sep = (n >= 2 && a[1].type == HW_LUAU_STR && a[1].as.s) ? a[1].as.s->data : ",";
	size_t slen = strlen(sep);
	int64_t idx = 1;
	if (slen == 0) {
		for (size_t i = 0; i < a[0].as.s->len; i++) {
			hw_luau_str *ch = hw_luau_str_new(vm, s + i, 1);
			if (!ch) return -1;
			hw_luau_table_set_idx(vm, t, idx++, hw_luau_str_val(ch));
		}
	} else {
		const char *p = s;
		for (;;) {
			const char *hit = strstr(p, sep);
			if (!hit) {
				hw_luau_str *part = hw_luau_str_from_cstr(vm, p);
				if (!part) return -1;
				hw_luau_table_set_idx(vm, t, idx++, hw_luau_str_val(part));
				break;
			}
			hw_luau_str *part = hw_luau_str_new(vm, p, (size_t)(hit - p));
			if (!part) return -1;
			hw_luau_table_set_idx(vm, t, idx++, hw_luau_str_val(part));
			p = hit + slen;
		}
	}
	*out = hw_luau_table_val(t);
	return 0;
}

// ---- table library ----------------------------------------------------------------------------

static int tbl_insert_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_table *t = a[0].as.t;
	if (t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	size_t len = hw_luau_table_len(t);
	if (n == 2) {
		return hw_luau_table_set_idx(vm, t, (int64_t)(len + 1), a[1]);
	}
	int64_t pos = (int64_t)arg_num(a, n, 1, (double)(len + 1));
	if (pos < 1) pos = 1;
	for (int64_t i = (int64_t)len; i >= pos; i--) {
		if (hw_luau_table_set_idx(vm, t, i + 1, hw_luau_table_get_idx(t, i)) != 0) return -1;
	}
	return hw_luau_table_set_idx(vm, t, pos, a[2]);
}

static int tbl_remove_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_table *t = a[0].as.t;
	if (t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	size_t len = hw_luau_table_len(t);
	if (len == 0) return 0;
	int64_t pos = (n >= 2) ? (int64_t)arg_num(a, n, 1, (double)len) : (int64_t)len;
	if (pos < 1 || pos > (int64_t)len) return 0;
	*out = hw_luau_table_get_idx(t, pos);
	for (int64_t i = pos; i < (int64_t)len; i++) {
		if (hw_luau_table_set_idx(vm, t, i, hw_luau_table_get_idx(t, i + 1)) != 0) return -1;
	}
	return hw_luau_table_set_idx(vm, t, (int64_t)len, hw_luau_nil());
}

static int tbl_create_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	int64_t count = (n >= 1) ? (int64_t)arg_num(a, n, 0, 0.0) : 0;
	if (count > 1048576) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "table.create count exceeds limit");
		return -1;
	}
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return -1;
	if (count > 0 && n >= 2 && a[1].type != HW_LUAU_NIL) {
		for (int64_t i = 1; i <= count; i++) {
			if (vm_step(vm) != 0) return -1;
			if (hw_luau_table_set_idx(vm, t, i, a[1]) != 0) return -1;
		}
	}
	*out = hw_luau_table_val(t);
	return 0;
}

static int tbl_move_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 4 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "table.move expects (a1, f, e, t, [a2])");
		return -1;
	}
	hw_luau_table *src = a[0].as.t;
	hw_luau_table *dst = (n >= 5 && a[4].type == HW_LUAU_TABLE && a[4].as.t) ? a[4].as.t : src;
	if (dst->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	int64_t f = (int64_t)arg_num(a, n, 1, 1.0);
	int64_t e = (int64_t)arg_num(a, n, 2, 0.0);
	int64_t t = (int64_t)arg_num(a, n, 3, 1.0);
	if (e >= f) {
		int64_t count = e - f + 1;
		if (t > f && dst == src) {
			for (int64_t i = count - 1; i >= 0; i--) {
				if (vm_step(vm) != 0) return -1;
				if (hw_luau_table_set_idx(vm, dst, t + i, hw_luau_table_get_idx(src, f + i)) != 0) return -1;
			}
		} else {
			for (int64_t i = 0; i < count; i++) {
				if (vm_step(vm) != 0) return -1;
				if (hw_luau_table_set_idx(vm, dst, t + i, hw_luau_table_get_idx(src, f + i)) != 0) return -1;
			}
		}
	}
	*out = hw_luau_table_val(dst);
	return 0;
}

static int tbl_pack_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return -1;
	for (int i = 0; i < n; i++) {
		if (a[i].type != HW_LUAU_NIL) {
			if (hw_luau_table_set_idx(vm, t, (int64_t)(i + 1), a[i]) != 0) return -1;
		}
	}
	if (hw_luau_table_set_str(vm, t, "n", hw_luau_num((double)n)) != 0) return -1;
	*out = hw_luau_table_val(t);
	return 0;
}

static int tbl_unpack_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	(void)a;
	(void)n;
	*out = hw_luau_nil();
	return 0;
}

static int tbl_concat_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	const char *sep = (n >= 2 && a[1].type == HW_LUAU_STR && a[1].as.s) ? a[1].as.s->data : "";
	size_t sep_len = (n >= 2 && a[1].type == HW_LUAU_STR && a[1].as.s) ? a[1].as.s->len : 0;
	size_t len = hw_luau_table_len(a[0].as.t);
	int64_t start_i = (n >= 3) ? (int64_t)arg_num(a, n, 2, 1.0) : 1;
	int64_t end_i = (n >= 4) ? (int64_t)arg_num(a, n, 3, (double)len) : (int64_t)len;
	char buf[1024];
	size_t pos = 0;
	for (int64_t i = start_i; i <= end_i && pos + 1 < sizeof(buf); i++) {
		if (i > start_i && sep_len > 0) {
			size_t avail = sizeof(buf) - 1 - pos;
			size_t cp = sep_len < avail ? sep_len : avail;
			memcpy(buf + pos, sep, cp);
			pos += cp;
		}
		hw_luau_str *s = hw_luau_val_tostring(vm, hw_luau_table_get_idx(a[0].as.t, i));
		if (s) {
			size_t avail = sizeof(buf) - 1 - pos;
			size_t cp = s->len < avail ? s->len : avail;
			memcpy(buf + pos, s->data, cp);
			pos += cp;
		}
	}
	buf[pos] = '\0';
	hw_luau_str *res = hw_luau_str_new(vm, buf, pos);
	*out = res ? hw_luau_str_val(res) : hw_luau_nil();
	return 0;
}

static int tbl_find_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 2 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	size_t len = hw_luau_table_len(a[0].as.t);
	int64_t init = (n >= 3) ? (int64_t)arg_num(a, n, 2, 1.0) : 1;
	if (init < 1) init = 1;
	for (int64_t i = init; i <= (int64_t)len; i++) {
		if (hw_luau_val_equal(vm, hw_luau_table_get_idx(a[0].as.t, i), a[1])) {
			*out = hw_luau_num((double)i);
			return 0;
		}
	}
	return 0;
}

static int std_next(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	(void)args;
	(void)nargs;
	*out = hw_luau_nil();
	return 0;
}

static int std_xpcall(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	(void)args;
	(void)nargs;
	*out = hw_luau_bool(0);
	return 0;
}

static int std_select(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	(void)args;
	(void)nargs;
	*out = hw_luau_nil();
	return 0;
}

static int str_byte_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_STR || !a[0].as.s) return 0;
	int64_t len = (int64_t)a[0].as.s->len;
	int64_t idx = (n >= 2) ? (int64_t)arg_num(a, n, 1, 1.0) : 1;
	if (idx < 0) idx = len + idx + 1;
	if (idx < 1 || idx > len) return 0;
	*out = hw_luau_num((double)(unsigned char)a[0].as.s->data[idx - 1]);
	return 0;
}

static int str_char_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	char buf[MAX_CALL_ARGS + 1];
	int count = n > MAX_CALL_ARGS ? MAX_CALL_ARGS : n;
	for (int i = 0; i < count; i++) {
		int v = (int)arg_num(a, n, i, 0.0);
		if (v < 0 || v > 255) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "bad argument to 'string.char' (value out of range)");
			return -1;
		}
		buf[i] = (char)(unsigned char)v;
	}
	hw_luau_str *res = hw_luau_str_new(vm, buf, (size_t)count);
	*out = res ? hw_luau_str_val(res) : hw_luau_nil();
	return res ? 0 : -1;
}

static int str_rep_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 2 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	int64_t count = (int64_t)arg_num(a, n, 1, 0.0);
	if (count <= 0) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	const char *sep = (n >= 3 && a[2].type == HW_LUAU_STR && a[2].as.s) ? a[2].as.s->data : "";
	size_t sep_len = (n >= 3 && a[2].type == HW_LUAU_STR && a[2].as.s) ? a[2].as.s->len : 0;
	size_t slen = a[0].as.s->len;
	size_t max_len = MAX_OUT_BUF;
	if ((size_t)count > max_len / (slen + sep_len + 1)) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "string.rep result exceeds limit");
		return -1;
	}
	size_t total = (size_t)count * slen + (size_t)(count - 1) * sep_len;
	hw_luau_str *res = hw_luau_str_new(vm, NULL, total);
	if (!res) return -1;
	size_t pos = 0;
	for (int64_t i = 0; i < count; i++) {
		if (i > 0 && sep_len > 0) {
			memcpy(res->data + pos, sep, sep_len);
			pos += sep_len;
		}
		if (slen > 0) {
			memcpy(res->data + pos, a[0].as.s->data, slen);
			pos += slen;
		}
	}
	res->data[total] = '\0';
	res->hash = fnv1a_hash(res->data, total);
	*out = hw_luau_str_val(res);
	return 0;
}

static int str_reverse_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_STR || !a[0].as.s) {
		*out = hw_luau_str_val(hw_luau_str_from_cstr(vm, ""));
		return 0;
	}
	size_t len = a[0].as.s->len;
	hw_luau_str *res = hw_luau_str_new(vm, NULL, len);
	if (!res) return -1;
	for (size_t i = 0; i < len; i++) res->data[i] = a[0].as.s->data[len - 1 - i];
	res->data[len] = '\0';
	res->hash = fnv1a_hash(res->data, len);
	*out = hw_luau_str_val(res);
	return 0;
}

static int tbl_clear_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) {
		if (a[0].as.t->frozen) {
			hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
			return -1;
		}
		a[0].as.t->count = 0;
	}
	return 0;
}

static int tbl_freeze_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "table.freeze expects a table");
		return -1;
	}
	a[0].as.t->frozen = 1;
	*out = a[0];
	return 0;
}

static int tbl_isfrozen_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	int fr = (n >= 1 && a[0].type == HW_LUAU_TABLE && a[0].as.t) ? a[0].as.t->frozen : 0;
	*out = hw_luau_bool(fr);
	return 0;
}

static int tbl_sort_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) return 0;
	hw_luau_table *t = a[0].as.t;
	if (t->frozen) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "attempt to modify a readonly table");
		return -1;
	}
	size_t len = hw_luau_table_len(t);
	if (len <= 1) return 0;
	int has_cmp = (n >= 2 && (a[1].type == HW_LUAU_FUNC || a[1].type == HW_LUAU_CFUNC));
	for (size_t i = 2; i <= len; i++) {
		hw_luau_val key = hw_luau_table_get_idx(t, (int64_t)i);
		size_t j = i;
		while (j > 1) {
			if (vm_step(vm) != 0) return -1;
			hw_luau_val prev = hw_luau_table_get_idx(t, (int64_t)(j - 1));
			int less = 0;
			if (has_cmp) {
				hw_luau_val cargs[2] = {key, prev};
				hw_luau_val cres = hw_luau_nil();
				if (hw_luau_vm_call(vm, a[1], cargs, 2, &cres) != HW_LUAU_OK) return -1;
				less = hw_luau_val_truthy(cres);
			} else if (key.type == HW_LUAU_NUM && prev.type == HW_LUAU_NUM) {
				less = key.as.n < prev.as.n;
			} else if (key.type == HW_LUAU_STR && prev.type == HW_LUAU_STR && key.as.s && prev.as.s) {
				less = strcmp(key.as.s->data, prev.as.s->data) < 0;
			} else {
				hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "invalid order comparison in table.sort");
				return -1;
			}
			if (!less) break;
			if (hw_luau_table_set_idx(vm, t, (int64_t)j, prev) != 0) return -1;
			j--;
		}
		if (hw_luau_table_set_idx(vm, t, (int64_t)j, key) != 0) return -1;
	}
	return 0;
}

static int tbl_clone_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	if (n < 1 || a[0].type != HW_LUAU_TABLE || !a[0].as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_table *src = a[0].as.t;
	hw_luau_table *dst = hw_luau_table_new(vm);
	if (!dst) return -1;
	dst->mt = src->mt;
	for (size_t i = 0; i < src->count; i++) {
		if (hw_luau_table_set(vm, dst, src->entries[i].key, src->entries[i].val) != 0) return -1;
	}
	*out = hw_luau_table_val(dst);
	return 0;
}

static uint32_t to_u32(double d) {
	if (is_nan_d(d) || is_inf_d(d)) return 0u;
	return (uint32_t)(int64_t)d;
}

static int bit32_band_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t r = 0xFFFFFFFFu;
	for (int i = 0; i < n; i++) r &= to_u32(arg_num(a, n, i, 0.0));
	*out = hw_luau_num((double)r);
	return 0;
}

static int bit32_bor_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t r = 0u;
	for (int i = 0; i < n; i++) r |= to_u32(arg_num(a, n, i, 0.0));
	*out = hw_luau_num((double)r);
	return 0;
}

static int bit32_bxor_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t r = 0u;
	for (int i = 0; i < n; i++) r ^= to_u32(arg_num(a, n, i, 0.0));
	*out = hw_luau_num((double)r);
	return 0;
}

static int bit32_bnot_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_num((double)(~to_u32(arg_num(a, n, 0, 0.0))));
	return 0;
}

static int bit32_lshift_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t x = to_u32(arg_num(a, n, 0, 0.0));
	int disp = (int)arg_num(a, n, 1, 0.0);
	if (disp >= 32 || disp <= -32) {
		*out = hw_luau_num(0.0);
	} else if (disp >= 0) {
		*out = hw_luau_num((double)(x << disp));
	} else {
		*out = hw_luau_num((double)(x >> (-disp)));
	}
	return 0;
}

static int bit32_rshift_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t x = to_u32(arg_num(a, n, 0, 0.0));
	int disp = (int)arg_num(a, n, 1, 0.0);
	if (disp >= 32 || disp <= -32) {
		*out = hw_luau_num(0.0);
	} else if (disp >= 0) {
		*out = hw_luau_num((double)(x >> disp));
	} else {
		*out = hw_luau_num((double)(x << (-disp)));
	}
	return 0;
}

static int bit32_arshift_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	int32_t x = (int32_t)to_u32(arg_num(a, n, 0, 0.0));
	int disp = (int)arg_num(a, n, 1, 0.0);
	if (disp >= 32) {
		*out = hw_luau_num((double)(x < 0 ? 0xFFFFFFFFu : 0u));
	} else if (disp <= -32) {
		*out = hw_luau_num(0.0);
	} else if (disp >= 0) {
		uint32_t ux = (uint32_t)x;
		uint32_t r = (ux >> disp) | (x < 0 && disp > 0 ? (0xFFFFFFFFu << (32 - disp)) : 0u);
		*out = hw_luau_num((double)r);
	} else {
		*out = hw_luau_num((double)(((uint32_t)x) << (-disp)));
	}
	return 0;
}

static int bit32_btest_fn(hw_luau_vm *vm, const hw_luau_val *a, int n, hw_luau_val *out) {
	(void)vm;
	uint32_t r = 0xFFFFFFFFu;
	for (int i = 0; i < n; i++) r &= to_u32(arg_num(a, n, i, 0.0));
	*out = hw_luau_bool(r != 0u);
	return 0;
}

static void register_stdlib(hw_luau_vm *vm) {
	hw_luau_vm_set_global(vm, "print", hw_luau_cfunc_val(std_print));
	hw_luau_vm_set_global(vm, "warn", hw_luau_cfunc_val(std_warn));
	hw_luau_vm_set_global(vm, "tostring", hw_luau_cfunc_val(std_tostring));
	hw_luau_vm_set_global(vm, "tonumber", hw_luau_cfunc_val(std_tonumber));
	hw_luau_vm_set_global(vm, "type", hw_luau_cfunc_val(std_type));
	hw_luau_vm_set_global(vm, "typeof", hw_luau_cfunc_val(std_typeof));
	hw_luau_vm_set_global(vm, "error", hw_luau_cfunc_val(std_error));
	hw_luau_vm_set_global(vm, "assert", hw_luau_cfunc_val(std_assert));
	hw_luau_vm_set_global(vm, "pcall", hw_luau_cfunc_val(std_pcall));
	hw_luau_vm_set_global(vm, "xpcall", hw_luau_cfunc_val(std_xpcall));
	hw_luau_vm_set_global(vm, "unpack", hw_luau_cfunc_val(tbl_unpack_fn));
	hw_luau_vm_set_global(vm, "pairs", hw_luau_cfunc_val(std_pairs));
	hw_luau_vm_set_global(vm, "ipairs", hw_luau_cfunc_val(std_ipairs));
	hw_luau_vm_set_global(vm, "setmetatable", hw_luau_cfunc_val(std_setmetatable));
	hw_luau_vm_set_global(vm, "getmetatable", hw_luau_cfunc_val(std_getmetatable));
	hw_luau_vm_set_global(vm, "rawget", hw_luau_cfunc_val(std_rawget));
	hw_luau_vm_set_global(vm, "rawset", hw_luau_cfunc_val(std_rawset));
	hw_luau_vm_set_global(vm, "rawequal", hw_luau_cfunc_val(std_rawequal));
	hw_luau_vm_set_global(vm, "rawlen", hw_luau_cfunc_val(std_rawlen));
	hw_luau_vm_set_global(vm, "next", hw_luau_cfunc_val(std_next));
	hw_luau_vm_set_global(vm, "select", hw_luau_cfunc_val(std_select));

	// math
	hw_luau_table *mt = hw_luau_table_new(vm);
	if (mt) {
		hw_luau_table_set_str(vm, mt, "abs", hw_luau_cfunc_val(math_abs));
		hw_luau_table_set_str(vm, mt, "floor", hw_luau_cfunc_val(math_floor_fn));
		hw_luau_table_set_str(vm, mt, "ceil", hw_luau_cfunc_val(math_ceil_fn));
		hw_luau_table_set_str(vm, mt, "sqrt", hw_luau_cfunc_val(math_sqrt_fn));
		hw_luau_table_set_str(vm, mt, "sin", hw_luau_cfunc_val(math_sin_fn));
		hw_luau_table_set_str(vm, mt, "cos", hw_luau_cfunc_val(math_cos_fn));
		hw_luau_table_set_str(vm, mt, "tan", hw_luau_cfunc_val(math_tan_fn));
		hw_luau_table_set_str(vm, mt, "atan2", hw_luau_cfunc_val(math_atan2_fn));
		hw_luau_table_set_str(vm, mt, "atan", hw_luau_cfunc_val(math_atan_fn));
		hw_luau_table_set_str(vm, mt, "asin", hw_luau_cfunc_val(math_asin_fn));
		hw_luau_table_set_str(vm, mt, "acos", hw_luau_cfunc_val(math_acos_fn));
		hw_luau_table_set_str(vm, mt, "modf", hw_luau_cfunc_val(math_modf_fn));
		hw_luau_table_set_str(vm, mt, "lerp", hw_luau_cfunc_val(math_lerp_fn));
		hw_luau_table_set_str(vm, mt, "map", hw_luau_cfunc_val(math_map_fn));
		hw_luau_table_set_str(vm, mt, "isnan", hw_luau_cfunc_val(math_isnan_fn));
		hw_luau_table_set_str(vm, mt, "isinf", hw_luau_cfunc_val(math_isinf_fn));
		hw_luau_table_set_str(vm, mt, "pow", hw_luau_cfunc_val(math_pow_fn));
		hw_luau_table_set_str(vm, mt, "exp", hw_luau_cfunc_val(math_exp_fn));
		hw_luau_table_set_str(vm, mt, "log", hw_luau_cfunc_val(math_log_fn));
		hw_luau_table_set_str(vm, mt, "fmod", hw_luau_cfunc_val(math_fmod_fn));
		hw_luau_table_set_str(vm, mt, "min", hw_luau_cfunc_val(math_min_fn));
		hw_luau_table_set_str(vm, mt, "max", hw_luau_cfunc_val(math_max_fn));
		hw_luau_table_set_str(vm, mt, "clamp", hw_luau_cfunc_val(math_clamp_fn));
		hw_luau_table_set_str(vm, mt, "deg", hw_luau_cfunc_val(math_deg_fn));
		hw_luau_table_set_str(vm, mt, "rad", hw_luau_cfunc_val(math_rad_fn));
		hw_luau_table_set_str(vm, mt, "sign", hw_luau_cfunc_val(math_sign_fn));
		hw_luau_table_set_str(vm, mt, "round", hw_luau_cfunc_val(math_round_fn));
		hw_luau_table_set_str(vm, mt, "random", hw_luau_cfunc_val(math_random_fn));
		hw_luau_table_set_str(vm, mt, "randomseed", hw_luau_cfunc_val(math_randomseed_fn));
		hw_luau_table_set_str(vm, mt, "pi", hw_luau_num(LUAU_PI));
		hw_luau_table_set_str(vm, mt, "huge", hw_luau_num(1.0 / 0.0));
		hw_luau_vm_set_global(vm, "math", hw_luau_table_val(mt));
	}

	// string
	hw_luau_table *st = hw_luau_table_new(vm);
	if (st) {
		hw_luau_table_set_str(vm, st, "len", hw_luau_cfunc_val(str_len_fn));
		hw_luau_table_set_str(vm, st, "upper", hw_luau_cfunc_val(str_upper_fn));
		hw_luau_table_set_str(vm, st, "lower", hw_luau_cfunc_val(str_lower_fn));
		hw_luau_table_set_str(vm, st, "sub", hw_luau_cfunc_val(str_sub_fn));
		hw_luau_table_set_str(vm, st, "find", hw_luau_cfunc_val(str_find_fn));
		hw_luau_table_set_str(vm, st, "format", hw_luau_cfunc_val(str_format_fn));
		hw_luau_table_set_str(vm, st, "split", hw_luau_cfunc_val(str_split_fn));
		hw_luau_table_set_str(vm, st, "byte", hw_luau_cfunc_val(str_byte_fn));
		hw_luau_table_set_str(vm, st, "char", hw_luau_cfunc_val(str_char_fn));
		hw_luau_table_set_str(vm, st, "rep", hw_luau_cfunc_val(str_rep_fn));
		hw_luau_table_set_str(vm, st, "reverse", hw_luau_cfunc_val(str_reverse_fn));
		hw_luau_vm_set_global(vm, "string", hw_luau_table_val(st));
	}

	// table
	hw_luau_table *tt = hw_luau_table_new(vm);
	if (tt) {
		hw_luau_table_set_str(vm, tt, "insert", hw_luau_cfunc_val(tbl_insert_fn));
		hw_luau_table_set_str(vm, tt, "remove", hw_luau_cfunc_val(tbl_remove_fn));
		hw_luau_table_set_str(vm, tt, "concat", hw_luau_cfunc_val(tbl_concat_fn));
		hw_luau_table_set_str(vm, tt, "find", hw_luau_cfunc_val(tbl_find_fn));
		hw_luau_table_set_str(vm, tt, "clear", hw_luau_cfunc_val(tbl_clear_fn));
		hw_luau_table_set_str(vm, tt, "clone", hw_luau_cfunc_val(tbl_clone_fn));
		hw_luau_table_set_str(vm, tt, "freeze", hw_luau_cfunc_val(tbl_freeze_fn));
		hw_luau_table_set_str(vm, tt, "isfrozen", hw_luau_cfunc_val(tbl_isfrozen_fn));
		hw_luau_table_set_str(vm, tt, "sort", hw_luau_cfunc_val(tbl_sort_fn));
		hw_luau_table_set_str(vm, tt, "create", hw_luau_cfunc_val(tbl_create_fn));
		hw_luau_table_set_str(vm, tt, "move", hw_luau_cfunc_val(tbl_move_fn));
		hw_luau_table_set_str(vm, tt, "pack", hw_luau_cfunc_val(tbl_pack_fn));
		hw_luau_table_set_str(vm, tt, "unpack", hw_luau_cfunc_val(tbl_unpack_fn));
		hw_luau_vm_set_global(vm, "table", hw_luau_table_val(tt));
	}

	// bit32
	hw_luau_table *bt = hw_luau_table_new(vm);
	if (bt) {
		hw_luau_table_set_str(vm, bt, "band", hw_luau_cfunc_val(bit32_band_fn));
		hw_luau_table_set_str(vm, bt, "bor", hw_luau_cfunc_val(bit32_bor_fn));
		hw_luau_table_set_str(vm, bt, "bxor", hw_luau_cfunc_val(bit32_bxor_fn));
		hw_luau_table_set_str(vm, bt, "bnot", hw_luau_cfunc_val(bit32_bnot_fn));
		hw_luau_table_set_str(vm, bt, "lshift", hw_luau_cfunc_val(bit32_lshift_fn));
		hw_luau_table_set_str(vm, bt, "rshift", hw_luau_cfunc_val(bit32_rshift_fn));
		hw_luau_table_set_str(vm, bt, "arshift", hw_luau_cfunc_val(bit32_arshift_fn));
		hw_luau_table_set_str(vm, bt, "btest", hw_luau_cfunc_val(bit32_btest_fn));
		hw_luau_vm_set_global(vm, "bit32", hw_luau_table_val(bt));
	}
	// Sandbox invariant: os, io, require, dofile, loadfile, debug, package are NEVER registered.
}

// ---- Public VM API ----------------------------------------------------------------------------

hw_luau_vm *hw_luau_vm_new(const hw_luau_config *cfg) {
	hw_luau_vm *vm = calloc(1, sizeof(*vm));
	if (!vm) return NULL;
	vm->step_budget = (cfg && cfg->step_budget > 0) ? cfg->step_budget : HW_LUAU_DEFAULT_STEP_BUDGET;
	vm->mem_limit = (cfg && cfg->mem_limit > 0) ? cfg->mem_limit : HW_LUAU_DEFAULT_MEM_LIMIT;
	vm->rng_state = (cfg && cfg->rng_seed != 0) ? cfg->rng_seed : HW_LUAU_DEFAULT_SEED;
	if (cfg) {
		vm->print_cb = cfg->print_cb;
		vm->print_ctx = cfg->print_ctx;
	}
	vm->dt = 1.0 / 30.0;
	vm->globals = hw_luau_table_new(vm);
	if (!vm->globals) {
		free(vm);
		return NULL;
	}
	register_stdlib(vm);
	return vm;
}

void hw_luau_vm_free(hw_luau_vm *vm) {
	if (!vm) return;
	if (vm->host_free && vm->host_ctx) {
		vm->host_free(vm, vm->host_ctx);
		vm->host_ctx = NULL;
	}
	luau_obj *o = vm->objs;
	while (o) {
		luau_obj *next = o->next;
		switch (o->kind) {
		case OBJ_STR:
			free(o);
			break;
		case OBJ_TABLE: {
			hw_luau_table *t = (hw_luau_table *)o;
			free(t->entries);
			free(t);
			break;
		}
		case OBJ_FUNC: {
			hw_luau_func *f = (hw_luau_func *)o;
			if (f->owns_node && f->fn_node) free((void *)f->fn_node);
			free(f);
			break;
		}
		case OBJ_ENV: {
			luau_env *e = (luau_env *)o;
			for (size_t i = 0; i < e->count; i++) free(e->slots[i].name);
			free(e->slots);
			free(e);
			break;
		}
		}
		o = next;
	}
	owned_prog *op = vm->owned_progs;
	while (op) {
		owned_prog *next = op->next;
		hw_luau_program_free(op->prog);
		free(op);
		op = next;
	}
	delayed_thread *dt = vm->delayed_head;
	while (dt) {
		delayed_thread *next = dt->next;
		free(dt);
		dt = next;
	}
	free(vm->output);
	free(vm);
}

void hw_luau_vm_set_step_budget(hw_luau_vm *vm, uint64_t budget) {
	if (vm) vm->step_budget = budget > 0 ? budget : HW_LUAU_DEFAULT_STEP_BUDGET;
}

void hw_luau_vm_reset_budget(hw_luau_vm *vm) {
	if (!vm) return;
	vm->steps_used = 0;
	if (vm->status == HW_LUAU_ERR_STEP_BUDGET) hw_luau_vm_clear_error(vm);
}

void hw_luau_vm_set_mem_limit(hw_luau_vm *vm, size_t limit) {
	if (vm) vm->mem_limit = limit > 0 ? limit : HW_LUAU_DEFAULT_MEM_LIMIT;
}

uint64_t hw_luau_vm_steps_used(const hw_luau_vm *vm) {
	return vm ? vm->steps_used : 0;
}

size_t hw_luau_vm_mem_used(const hw_luau_vm *vm) {
	return vm ? vm->mem_used : 0;
}

void hw_luau_vm_set_tick(hw_luau_vm *vm, uint64_t tick, double dt) {
	if (!vm) return;
	vm->tick = tick;
	vm->dt = dt > 0.0 ? dt : (1.0 / 30.0);
	vm->sim_time = (double)tick * vm->dt;
}

uint64_t hw_luau_vm_tick_count(const hw_luau_vm *vm) {
	return vm ? vm->tick : 0;
}

double hw_luau_vm_sim_time(const hw_luau_vm *vm) {
	return vm ? vm->sim_time : 0.0;
}

double hw_luau_vm_dt(const hw_luau_vm *vm) {
	return vm ? vm->dt : 0.0;
}

static void ensure_env_fallback(hw_luau_vm *vm, hw_luau_table *env) {
	if (!vm || !env || env->mt) return;
	hw_luau_table *mt = hw_luau_table_new(vm);
	if (!mt) return;
	hw_luau_table_set_str(vm, mt, "__index", hw_luau_table_val(vm->globals));
	hw_luau_table_set_metatable(env, mt);
}

hw_luau_err hw_luau_vm_load_program(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                    hw_luau_table *env, hw_luau_val *out_fn) {
	(void)chunkname;
	if (!vm || !prog || !prog->root || !out_fn) return HW_LUAU_ERR_INVALID;
	*out_fn = hw_luau_nil();
	if (env) ensure_env_fallback(vm, env);
	ast_node *fn_node = hw_luau_alloc(vm, sizeof(*fn_node));
	if (!fn_node) return vm->status != HW_LUAU_OK ? vm->status : HW_LUAU_ERR_OOM;
	fn_node->kind = AST_FUNC;
	fn_node->line = 1;
	fn_node->u.fn.body = prog->root;
	hw_luau_func *f = hw_luau_alloc(vm, sizeof(*f));
	if (!f) {
		hw_luau_free(vm, fn_node, sizeof(*fn_node));
		return vm->status != HW_LUAU_OK ? vm->status : HW_LUAU_ERR_OOM;
	}
	f->hdr.kind = OBJ_FUNC;
	f->hdr.next = vm->objs;
	vm->objs = &f->hdr;
	f->fn_node = fn_node;
	f->closure = NULL;
	f->fenv = env;
	f->owns_node = 1;
	out_fn->type = HW_LUAU_FUNC;
	out_fn->as.f = f;
	return HW_LUAU_OK;
}

hw_luau_err hw_luau_vm_exec_program_env(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                        hw_luau_table *env, hw_luau_val *out) {
	(void)chunkname;
	if (!vm || !prog || !prog->root) return HW_LUAU_ERR_INVALID;
	if (out) *out = hw_luau_nil();
	hw_luau_vm_clear_error(vm);
	vm->steps_used = 0;
	if (env) ensure_env_fallback(vm, env);
	luau_env *root_env = env_new(vm, NULL);
	if (!root_env) return vm->status;
	hw_luau_table *prev_fenv = vm->active_fenv;
	if (env) vm->active_fenv = env;
	luau_ret ret;
	memset(&ret, 0, sizeof(ret));
	flow_kind fk = eval_block(vm, root_env, prog->root, &ret);
	vm->active_fenv = prev_fenv;
	if (out && fk == FLOW_RETURN && ret.count > 0) *out = ret.vals[0];
	return vm->status;
}

hw_luau_err hw_luau_vm_exec_program_env_async(hw_luau_vm *vm, const hw_luau_program *prog, const char *chunkname,
                                              hw_luau_table *env) {
	return hw_luau_vm_exec_program_env(vm, prog, chunkname, env, NULL);
}

hw_luau_err hw_luau_vm_exec_program_async(hw_luau_vm *vm, const hw_luau_program *prog) {
	return hw_luau_vm_exec_program_env(vm, prog, "script", NULL, NULL);
}

hw_luau_err hw_luau_vm_exec_program(hw_luau_vm *vm, const hw_luau_program *prog) {
	return hw_luau_vm_exec_program_env(vm, prog, "script", NULL, NULL);
}

int hw_luau_vm_is_yieldable(const hw_luau_vm *vm) {
	(void)vm;
	return 0;
}

int hw_luau_vm_yield_wait(hw_luau_vm *vm, double duration_sec) {
	(void)vm;
	(void)duration_sec;
	return 0;
}

int hw_luau_vm_yield_signal(hw_luau_vm *vm, hw_luau_val sig) {
	(void)vm;
	(void)sig;
	return 0;
}

hw_luau_err hw_luau_vm_spawn_thread(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_val *out) {
	return hw_luau_vm_call(vm, fn, args, nargs, out);
}

uint64_t hw_luau_vm_spawn_thread_id(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs,
                                    hw_luau_err *out_err) {
	hw_luau_err rc = hw_luau_vm_call(vm, fn, args, nargs, NULL);
	if (out_err) *out_err = rc;
	return 0;
}

uint64_t hw_luau_vm_delay_thread(hw_luau_vm *vm, double delay_sec, hw_luau_val fn, const hw_luau_val *args, int nargs) {
	if (!vm || (fn.type != HW_LUAU_FUNC && fn.type != HW_LUAU_CFUNC)) return 0;
	if (vm->delayed_count >= HW_LUAU_MAX_YIELDED_THREADS) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_RUNTIME, "yielded thread limit exceeded (%u)",
		                     (unsigned)HW_LUAU_MAX_YIELDED_THREADS);
		return 0;
	}
	delayed_thread *dt = calloc(1, sizeof(*dt));
	if (!dt) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "failed to allocate delayed thread");
		return 0;
	}
	double dur = (!is_nan_d(delay_sec) && !is_inf_d(delay_sec) && delay_sec > 0.0) ? delay_sec : 0.0;
	dt->id = ++vm->next_thread_id;
	dt->wake_time = vm->sim_time + dur;
	dt->fn = fn;
	dt->nargs = (nargs > 0 && args) ? (nargs > MAX_CALL_ARGS ? MAX_CALL_ARGS : nargs) : 0;
	for (int i = 0; i < dt->nargs; i++) dt->args[i] = args[i];
	dt->next = NULL;
	if (!vm->delayed_head) {
		vm->delayed_head = dt;
	} else {
		delayed_thread *tail = vm->delayed_head;
		while (tail->next) tail = tail->next;
		tail->next = dt;
	}
	vm->delayed_count++;
	return dt->id;
}

int hw_luau_vm_cancel_thread(hw_luau_vm *vm, uint64_t thread_id) {
	if (!vm || thread_id == 0) return 0;
	delayed_thread **pp = &vm->delayed_head;
	while (*pp) {
		delayed_thread *cur = *pp;
		if (cur->id == thread_id) {
			if (vm->resume_depth > 0) {
				cur->cancelled = 1;
				return 1;
			}
			*pp = cur->next;
			if (vm->delayed_count > 0) vm->delayed_count--;
			free(cur);
			return 1;
		}
		pp = &cur->next;
	}
	return 0;
}

hw_luau_err hw_luau_vm_resume_due_threads(hw_luau_vm *vm, double sim_time, double dt) {
	if (!vm) return HW_LUAU_ERR_INVALID;
	vm->sim_time = sim_time;
	if (dt > 0.0) vm->dt = dt;
	if (!vm->delayed_head) return HW_LUAU_OK;

	delayed_thread *due_head = NULL;
	delayed_thread **due_tail = &due_head;
	delayed_thread *keep_head = NULL;
	delayed_thread **keep_tail = &keep_head;
	size_t keep_count = 0;

	delayed_thread *cur = vm->delayed_head;
	while (cur) {
		delayed_thread *next = cur->next;
		cur->next = NULL;
		if (cur->cancelled) {
			free(cur);
		} else if (cur->wake_time <= sim_time + 1e-12) {
			*due_tail = cur;
			due_tail = &cur->next;
		} else {
			*keep_tail = cur;
			keep_tail = &cur->next;
			keep_count++;
		}
		cur = next;
	}
	vm->delayed_head = keep_head;
	vm->delayed_count = keep_count;

	vm->resume_depth++;
	hw_luau_err first_err = HW_LUAU_OK;
	cur = due_head;
	while (cur) {
		delayed_thread *next = cur->next;
		if (!cur->cancelled) {
			hw_luau_err rc = hw_luau_vm_call(vm, cur->fn, cur->args, cur->nargs, NULL);
			if (rc < 0 && first_err == HW_LUAU_OK) first_err = rc;
		}
		free(cur);
		cur = next;
	}
	vm->resume_depth--;
	return first_err;
}

hw_luau_err hw_luau_vm_resume_signal_waiters(hw_luau_vm *vm, hw_luau_val sig, const hw_luau_val *args, int nargs) {
	(void)sig;
	(void)args;
	(void)nargs;
	if (!vm) return HW_LUAU_ERR_INVALID;
	return HW_LUAU_OK;
}

size_t hw_luau_vm_yielded_thread_count(const hw_luau_vm *vm) {
	return vm ? vm->delayed_count : 0;
}

hw_luau_err hw_luau_vm_exec(hw_luau_vm *vm, const char *src, size_t len) {
	if (!vm || !src) return HW_LUAU_ERR_INVALID;
	char perr[256];
	perr[0] = '\0';
	hw_luau_program *prog = hw_luau_compile(src, len, perr, sizeof(perr));
	if (!prog) {
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_SYNTAX, "%s", perr);
		return HW_LUAU_ERR_SYNTAX;
	}
	owned_prog *op = malloc(sizeof(*op));
	if (!op) {
		hw_luau_program_free(prog);
		hw_luau_vm_set_error(vm, HW_LUAU_ERR_OOM, "failed to track program");
		return HW_LUAU_ERR_OOM;
	}
	op->prog = prog;
	op->next = vm->owned_progs;
	vm->owned_progs = op;
	return hw_luau_vm_exec_program(vm, prog);
}

hw_luau_err hw_luau_vm_call(hw_luau_vm *vm, hw_luau_val fn, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (!vm) return HW_LUAU_ERR_INVALID;
	luau_ret r = vm_call_multi(vm, fn, args, nargs);
	if (out) *out = r.count > 0 ? r.vals[0] : hw_luau_nil();
	return vm->status;
}

hw_luau_err hw_luau_vm_status(const hw_luau_vm *vm) {
	return vm ? vm->status : HW_LUAU_ERR_INVALID;
}

const char *hw_luau_vm_last_error(const hw_luau_vm *vm) {
	return vm ? vm->err : "";
}

void hw_luau_vm_clear_error(hw_luau_vm *vm) {
	if (!vm) return;
	vm->status = HW_LUAU_OK;
	vm->err[0] = '\0';
}

void hw_luau_vm_set_error(hw_luau_vm *vm, hw_luau_err code, const char *fmt, ...) {
	if (!vm) return;
	vm->status = code;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(vm->err, sizeof(vm->err), fmt, ap);
	va_end(ap);
}

const char *hw_luau_vm_output(const hw_luau_vm *vm) {
	return (vm && vm->output) ? vm->output : "";
}

void hw_luau_vm_clear_output(hw_luau_vm *vm) {
	if (!vm) return;
	vm->output_len = 0;
	if (vm->output) vm->output[0] = '\0';
}

void hw_luau_vm_emit_print(hw_luau_vm *vm, int is_warn, const char *msg) {
	if (!vm || !msg) return;
	if (vm->print_cb) vm->print_cb(vm->print_ctx, is_warn, msg);
	size_t mlen = strlen(msg);
	if (vm->output_len + mlen + 2 > MAX_OUT_BUF) return;
	if (vm->output_len + mlen + 2 > vm->output_cap) {
		size_t ncap = vm->output_cap ? vm->output_cap * 2 : 256;
		while (ncap < vm->output_len + mlen + 2) ncap *= 2;
		if (ncap > MAX_OUT_BUF) ncap = MAX_OUT_BUF;
		char *nb = realloc(vm->output, ncap);
		if (!nb) return;
		vm->output = nb;
		vm->output_cap = ncap;
	}
	memcpy(vm->output + vm->output_len, msg, mlen);
	vm->output_len += mlen;
	vm->output[vm->output_len++] = '\n';
	vm->output[vm->output_len] = '\0';
}

void hw_luau_vm_set_host_ctx(hw_luau_vm *vm, void *ctx, void (*free_fn)(hw_luau_vm *vm, void *ctx)) {
	if (!vm) return;
	vm->host_ctx = ctx;
	vm->host_free = free_fn;
}

void *hw_luau_vm_host_ctx(const hw_luau_vm *vm) {
	return vm ? vm->host_ctx : NULL;
}

hw_luau_table *hw_luau_vm_globals(hw_luau_vm *vm) {
	return vm ? vm->globals : NULL;
}

int hw_luau_vm_set_global(hw_luau_vm *vm, const char *name, hw_luau_val val) {
	return vm ? hw_luau_table_set_str(vm, vm->globals, name, val) : -1;
}

hw_luau_val hw_luau_vm_get_global(const hw_luau_vm *vm, const char *name) {
	return vm ? hw_luau_table_get_str(vm->globals, name) : hw_luau_nil();
}

// ---- Per-script handle & orchestrator convenience API -----------------------------------------

struct hw_luau_script {
	char name[128];
	hw_luau_program *prog;
	int started;
	int failed;
	hw_luau_err status;
	char err[256];
};

hw_luau_vm *hw_luau_vm_create(const hw_luau_config *cfg) {
	return hw_luau_vm_new(cfg);
}

void hw_luau_vm_destroy(hw_luau_vm *vm) {
	hw_luau_vm_free(vm);
}

hw_luau_script *hw_luau_load_source(hw_luau_vm *vm, const char *name, const char *src, size_t len) {
	(void)vm;
	hw_luau_script *s = calloc(1, sizeof(*s));
	if (!s) return NULL;
	snprintf(s->name, sizeof(s->name), "%s", name ? name : "Script");
	s->prog = hw_luau_compile(src, len, s->err, sizeof(s->err));
	if (!s->prog) {
		s->status = HW_LUAU_ERR_SYNTAX;
		s->failed = 1;
	}
	return s;
}

hw_luau_err hw_luau_step_env(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget, hw_luau_table *env) {
	if (!vm || !script) return HW_LUAU_ERR_INVALID;
	if (script->failed) return script->status;
	if (step_budget > 0) hw_luau_vm_set_step_budget(vm, step_budget);
	hw_luau_vm_reset_budget(vm);
	if (!script->started) {
		script->started = 1;
		hw_luau_err rc = env ? hw_luau_vm_exec_program_env_async(vm, script->prog, script->name, env)
		                     : hw_luau_vm_exec_program_env_async(vm, script->prog, script->name, NULL);
		script->status = rc;
		if (rc != HW_LUAU_OK) {
			script->failed = 1;
			snprintf(script->err, sizeof(script->err), "%s", hw_luau_vm_last_error(vm));
		}
		return rc;
	}
	return HW_LUAU_OK;
}

hw_luau_err hw_luau_step(hw_luau_vm *vm, hw_luau_script *script, uint64_t step_budget) {
	return hw_luau_step_env(vm, script, step_budget, NULL);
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
	free(script);
}

int hw_luau_table_next(hw_luau_vm *vm, const hw_luau_table *t, size_t *cursor, hw_luau_val *out_k, hw_luau_val *out_v) {
	(void)vm;
	if (!t || !cursor) return 0;
	while (*cursor < t->count) {
		size_t i = (*cursor)++;
		if (t->entries[i].val.type != HW_LUAU_NIL) {
			if (out_k) *out_k = t->entries[i].key;
			if (out_v) *out_v = t->entries[i].val;
			return 1;
		}
	}
	return 0;
}
