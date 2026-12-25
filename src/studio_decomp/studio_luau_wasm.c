/*
 * src/studio_decomp/studio_luau_wasm.c - Emscripten WASM wrapper around the real
 * upstream Roblox Luau compiler & VM (src/engine/luau_upstream via luau_bridge.cpp
 * and luau_roblox_api.c) for holyWisp Studio.
 */
#include "../engine/luau_roblox_api.h"
#include "../engine/luau_vm.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define HW_WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define HW_WASM_EXPORT
#endif

#define STUDIO_LUAU_VERSION     "luau-upstream-658989e5-wasm"
#define STUDIO_LUAU_STEP_BUDGET 1000000ULL
#define STUDIO_LUAU_MEM_LIMIT   (16u * 1024u * 1024u)

/* ---- Dynamic string buffer --------------------------------------------------------------- */

typedef struct strbuf {
	char *data;
	size_t len;
	size_t cap;
} strbuf;

static void sb_init(strbuf *sb) {
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
}

static void sb_free(strbuf *sb) {
	free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
}

static int sb_reserve(strbuf *sb, size_t extra) {
	size_t need = sb->len + extra + 1;
	if (need <= sb->cap) return 0;
	size_t ncap = sb->cap ? sb->cap * 2 : 256;
	while (ncap < need) ncap *= 2;
	char *np = (char *)realloc(sb->data, ncap);
	if (!np) return -1;
	sb->data = np;
	sb->cap = ncap;
	return 0;
}

static void sb_append_n(strbuf *sb, const char *s, size_t n) {
	if (!s || n == 0) return;
	if (sb_reserve(sb, n) != 0) return;
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
}

static void sb_append(strbuf *sb, const char *s) {
	if (s) sb_append_n(sb, s, strlen(s));
}

static void sb_append_char(strbuf *sb, char c) {
	sb_append_n(sb, &c, 1);
}

static void sb_appendf(strbuf *sb, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	if (sb_reserve(sb, (size_t)n) != 0) return;
	va_start(ap, fmt);
	vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap);
	va_end(ap);
	sb->len += (size_t)n;
}

static void sb_append_json_str(strbuf *sb, const char *s) {
	sb_append_char(sb, '"');
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"':
				sb_append(sb, "\\\"");
				break;
			case '\\':
				sb_append(sb, "\\\\");
				break;
			case '\b':
				sb_append(sb, "\\b");
				break;
			case '\f':
				sb_append(sb, "\\f");
				break;
			case '\n':
				sb_append(sb, "\\n");
				break;
			case '\r':
				sb_append(sb, "\\r");
				break;
			case '\t':
				sb_append(sb, "\\t");
				break;
			default:
				if (*p < 0x20) {
					sb_appendf(sb, "\\u%04x", (unsigned int)*p);
				} else {
					sb_append_char(sb, (char)*p);
				}
				break;
			}
		}
	}
	sb_append_char(sb, '"');
}

/* ---- Studio state ------------------------------------------------------------------------ */

typedef struct studio_out_line {
	int level; /* 0 = print, 1 = warn, 2 = error */
	char *text;
} studio_out_line;

typedef struct studio_mut {
	int op; /* 0 = create, 1 = set, 2 = delete, 3 = selection, 4 = waypoint */
	int64_t id;
	int64_t parent_id;
	char *class_name;
	char *name;
	char *parent_name;
	char *prop;
	char *value_json;
	double pos[3];
	double size[3];
	double color[3];
	int anchored;
	int can_collide;
	double transparency;
	char *material;
	char *shape;
	int has_pos;
	int has_size;
	int has_color;
	int has_anchored;
	int has_can_collide;
	int has_transparency;
	int has_material;
	int has_shape;
} studio_mut;

typedef struct tracked_inst {
	int64_t id;
	hw_luau_table *tbl;
	int created_in_exec;
	int deleted;
	char *class_name;
	char *name;
	char *parent_name;
	int64_t parent_id;
	double pos[3];
	double size[3];
	double color[3];
	int anchored;
	int can_collide;
	double transparency;
	char *material;
	char *shape;
	int has_pos;
	int has_size;
	int has_color;
	int has_anchored;
	int has_can_collide;
	int has_transparency;
	int has_material;
	int has_shape;
} tracked_inst;

static hw_luau_vm *g_vm = NULL;
static hw_luau_val g_orig_inst_newindex;
static hw_luau_val g_orig_instance_new;
static int64_t g_next_id = 1;
static int g_in_sync = 0;

static studio_out_line *g_out = NULL;
static size_t g_out_len = 0;
static size_t g_out_cap = 0;

static studio_mut *g_muts = NULL;
static size_t g_muts_len = 0;
static size_t g_muts_cap = 0;

static tracked_inst *g_tracked = NULL;
static size_t g_tracked_len = 0;
static size_t g_tracked_cap = 0;

static char **g_adornments = NULL;
static size_t g_adorn_len = 0;
static size_t g_adorn_cap = 0;

static char *dup_str(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

static void clear_output(void) {
	for (size_t i = 0; i < g_out_len; i++) {
		free(g_out[i].text);
	}
	g_out_len = 0;
}

static void push_output(int level, const char *text) {
	if (g_out_len == g_out_cap) {
		size_t ncap = g_out_cap ? g_out_cap * 2 : 32;
		studio_out_line *np = (studio_out_line *)realloc(g_out, ncap * sizeof(*np));
		if (!np) return;
		g_out = np;
		g_out_cap = ncap;
	}
	g_out[g_out_len].level = level;
	g_out[g_out_len].text = dup_str(text ? text : "");
	g_out_len++;
}

static void studio_print_cb(void *ctx, int is_warn, const char *msg) {
	(void)ctx;
	push_output(is_warn ? 1 : 0, msg ? msg : "");
}

static void free_mut(studio_mut *m) {
	free(m->class_name);
	free(m->name);
	free(m->parent_name);
	free(m->prop);
	free(m->value_json);
	free(m->material);
	free(m->shape);
	memset(m, 0, sizeof(*m));
}

static void clear_muts(void) {
	for (size_t i = 0; i < g_muts_len; i++) {
		free_mut(&g_muts[i]);
	}
	g_muts_len = 0;
}

static studio_mut *push_mut(int op) {
	if (g_muts_len == g_muts_cap) {
		size_t ncap = g_muts_cap ? g_muts_cap * 2 : 32;
		studio_mut *np = (studio_mut *)realloc(g_muts, ncap * sizeof(*np));
		if (!np) return NULL;
		g_muts = np;
		g_muts_cap = ncap;
	}
	studio_mut *m = &g_muts[g_muts_len++];
	memset(m, 0, sizeof(*m));
	m->op = op;
	return m;
}

static studio_mut *find_create_mut(int64_t id) {
	if (id <= 0) return NULL;
	for (size_t i = 0; i < g_muts_len; i++) {
		if (g_muts[i].op == 0 && g_muts[i].id == id) return &g_muts[i];
	}
	return NULL;
}

static void clear_adornments(void) {
	for (size_t i = 0; i < g_adorn_len; i++) {
		free(g_adornments[i]);
	}
	g_adorn_len = 0;
}

static void push_adornment(const char *json) {
	if (g_adorn_len == g_adorn_cap) {
		size_t ncap = g_adorn_cap ? g_adorn_cap * 2 : 16;
		char **np = (char **)realloc(g_adornments, ncap * sizeof(*np));
		if (!np) return;
		g_adornments = np;
		g_adorn_cap = ncap;
	}
	g_adornments[g_adorn_len++] = dup_str(json ? json : "{}");
}

/* ---- Value serialization helpers --------------------------------------------------------- */

static int get_type_name(hw_luau_val v, const char **out_type) {
	if (v.type != HW_LUAU_TABLE || !v.as.t) return 0;
	hw_luau_table *mt = hw_luau_table_get_metatable(v.as.t);
	if (!mt) return 0;
	hw_luau_val tt = hw_luau_table_get_str(mt, "__type");
	if (tt.type == HW_LUAU_STR && tt.as.s) {
		*out_type = hw_luau_str_data(tt.as.s);
		return 1;
	}
	return 0;
}

static double tbl_num(const hw_luau_table *t, const char *k, double def) {
	hw_luau_val v = hw_luau_table_get_str(t, k);
	return v.type == HW_LUAU_NUM ? v.as.n : def;
}

static const char *tbl_str(const hw_luau_table *t, const char *k, const char *def) {
	hw_luau_val v = hw_luau_table_get_str(t, k);
	return (v.type == HW_LUAU_STR && v.as.s) ? hw_luau_str_data(v.as.s) : def;
}

static int64_t get_or_assign_id(hw_luau_vm *vm, hw_luau_table *t) {
	if (!t) return 0;
	hw_luau_val idv = hw_luau_table_get_str(t, "_studioId");
	if (idv.type == HW_LUAU_NUM && idv.as.n > 0.0) {
		return (int64_t)idv.as.n;
	}
	int64_t id = g_next_id++;
	hw_luau_table_set_str(vm, t, "_studioId", hw_luau_num((double)id));
	return id;
}

static int64_t peek_id(const hw_luau_table *t) {
	if (!t) return 0;
	hw_luau_val idv = hw_luau_table_get_str(t, "_studioId");
	if (idv.type == HW_LUAU_NUM && idv.as.n > 0.0) {
		return (int64_t)idv.as.n;
	}
	return 0;
}

static int val_to_vec3(hw_luau_val v, double out[3]) {
	const char *tname = NULL;
	if (get_type_name(v, &tname) && strcmp(tname, "Vector3") == 0) {
		out[0] = tbl_num(v.as.t, "X", 0.0);
		out[1] = tbl_num(v.as.t, "Y", 0.0);
		out[2] = tbl_num(v.as.t, "Z", 0.0);
		return 1;
	}
	return 0;
}

static int val_to_color3(hw_luau_val v, double out[3]) {
	const char *tname = NULL;
	if (get_type_name(v, &tname) && strcmp(tname, "Color3") == 0) {
		out[0] = tbl_num(v.as.t, "R", 0.0);
		out[1] = tbl_num(v.as.t, "G", 0.0);
		out[2] = tbl_num(v.as.t, "B", 0.0);
		return 1;
	}
	return 0;
}

static void sb_append_luau_val_json(hw_luau_vm *vm, strbuf *sb, hw_luau_val v, int depth) {
	if (depth > 4) {
		sb_append(sb, "null");
		return;
	}
	switch (v.type) {
	case HW_LUAU_NIL:
		sb_append(sb, "null");
		break;
	case HW_LUAU_BOOL:
		sb_append(sb, v.as.b ? "true" : "false");
		break;
	case HW_LUAU_NUM:
		sb_appendf(sb, "%.6g", v.as.n);
		break;
	case HW_LUAU_STR:
		sb_append_json_str(sb, v.as.s ? hw_luau_str_data(v.as.s) : "");
		break;
	case HW_LUAU_TABLE: {
		const char *tname = NULL;
		if (get_type_name(v, &tname)) {
			if (strcmp(tname, "Vector3") == 0) {
				sb_appendf(sb, "[%.6g,%.6g,%.6g]", tbl_num(v.as.t, "X", 0.0), tbl_num(v.as.t, "Y", 0.0),
				           tbl_num(v.as.t, "Z", 0.0));
				return;
			}
			if (strcmp(tname, "Vector2") == 0) {
				sb_appendf(sb, "[%.6g,%.6g]", tbl_num(v.as.t, "X", 0.0), tbl_num(v.as.t, "Y", 0.0));
				return;
			}
			if (strcmp(tname, "Color3") == 0) {
				sb_appendf(sb, "[%.6g,%.6g,%.6g]", tbl_num(v.as.t, "R", 0.0), tbl_num(v.as.t, "G", 0.0),
				           tbl_num(v.as.t, "B", 0.0));
				return;
			}
			if (strcmp(tname, "EnumItem") == 0) {
				sb_append_json_str(sb, tbl_str(v.as.t, "Name", ""));
				return;
			}
			if (strcmp(tname, "Instance") == 0) {
				int64_t id = peek_id(v.as.t);
				sb_appendf(sb, "{\"id\":%lld,\"name\":", (long long)id);
				sb_append_json_str(sb, tbl_str(v.as.t, "Name", ""));
				sb_append_char(sb, '}');
				return;
			}
		}
		size_t arr_len = hw_luau_table_len(v.as.t);
		if (arr_len > 0) {
			sb_append_char(sb, '[');
			for (size_t i = 1; i <= arr_len; i++) {
				if (i > 1) sb_append_char(sb, ',');
				sb_append_luau_val_json(vm, sb, hw_luau_table_get_idx(v.as.t, (int64_t)i), depth + 1);
			}
			sb_append_char(sb, ']');
			return;
		}
		sb_append_char(sb, '{');
		size_t cursor = 0;
		hw_luau_val ok, ov;
		int first = 1;
		while (hw_luau_table_next(vm, v.as.t, &cursor, &ok, &ov)) {
			if (ok.type != HW_LUAU_STR || !ok.as.s) continue;
			if (!first) sb_append_char(sb, ',');
			first = 0;
			sb_append_json_str(sb, hw_luau_str_data(ok.as.s));
			sb_append_char(sb, ':');
			sb_append_luau_val_json(vm, sb, ov, depth + 1);
		}
		sb_append_char(sb, '}');
		break;
	}
	default:
		sb_append(sb, "null");
		break;
	}
}

static void record_prop_on_mut(hw_luau_vm *vm, studio_mut *m, const char *prop, hw_luau_val val) {
	if (strcmp(prop, "Name") == 0 && val.type == HW_LUAU_STR && val.as.s) {
		free(m->name);
		m->name = dup_str(hw_luau_str_data(val.as.s));
	} else if (strcmp(prop, "Position") == 0) {
		if (val_to_vec3(val, m->pos)) m->has_pos = 1;
	} else if (strcmp(prop, "Size") == 0) {
		if (val_to_vec3(val, m->size)) m->has_size = 1;
	} else if (strcmp(prop, "Color") == 0) {
		if (val_to_color3(val, m->color)) m->has_color = 1;
	} else if (strcmp(prop, "Anchored") == 0 && val.type == HW_LUAU_BOOL) {
		m->anchored = val.as.b ? 1 : 0;
		m->has_anchored = 1;
	} else if (strcmp(prop, "CanCollide") == 0 && val.type == HW_LUAU_BOOL) {
		m->can_collide = val.as.b ? 1 : 0;
		m->has_can_collide = 1;
	} else if (strcmp(prop, "Transparency") == 0 && val.type == HW_LUAU_NUM) {
		m->transparency = val.as.n;
		m->has_transparency = 1;
	} else if (strcmp(prop, "Material") == 0) {
		const char *tname = NULL;
		if (val.type == HW_LUAU_STR && val.as.s) {
			free(m->material);
			m->material = dup_str(hw_luau_str_data(val.as.s));
			m->has_material = 1;
		} else if (get_type_name(val, &tname) && strcmp(tname, "EnumItem") == 0) {
			free(m->material);
			m->material = dup_str(tbl_str(val.as.t, "Name", "Plastic"));
			m->has_material = 1;
		}
	} else if (strcmp(prop, "Shape") == 0) {
		const char *tname = NULL;
		if (val.type == HW_LUAU_STR && val.as.s) {
			free(m->shape);
			m->shape = dup_str(hw_luau_str_data(val.as.s));
			m->has_shape = 1;
		} else if (get_type_name(val, &tname) && strcmp(tname, "EnumItem") == 0) {
			free(m->shape);
			m->shape = dup_str(tbl_str(val.as.t, "Name", "Block"));
			m->has_shape = 1;
		}
	} else if (strcmp(prop, "Parent") == 0) {
		if (val.type == HW_LUAU_TABLE && val.as.t) {
			m->parent_id = peek_id(val.as.t);
			free(m->parent_name);
			m->parent_name = dup_str(tbl_str(val.as.t, "Name", ""));
		} else {
			m->parent_id = 0;
			free(m->parent_name);
			m->parent_name = dup_str("");
		}
	}
	(void)vm;
}

static int is_tracked_prop(const char *prop) {
	return strcmp(prop, "Name") == 0 || strcmp(prop, "Position") == 0 || strcmp(prop, "Size") == 0 ||
	       strcmp(prop, "Color") == 0 || strcmp(prop, "Anchored") == 0 || strcmp(prop, "CanCollide") == 0 ||
	       strcmp(prop, "Transparency") == 0 || strcmp(prop, "Material") == 0 || strcmp(prop, "Shape") == 0 ||
	       strcmp(prop, "Parent") == 0 || strcmp(prop, "BrickColor") == 0 || strcmp(prop, "CFrame") == 0;
}

/* ---- Hooked Instance.new and Instance.__newindex ----------------------------------------- */

static int studio_instance_new_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out);

static tracked_inst *find_tracked(int64_t id) {
	if (id <= 0) return NULL;
	for (size_t i = 0; i < g_tracked_len; i++) {
		if (g_tracked[i].id == id) return &g_tracked[i];
	}
	return NULL;
}

static tracked_inst *track_inst(int64_t id, hw_luau_table *tbl, int created_in_exec) {
	tracked_inst *ti = find_tracked(id);
	if (ti) {
		ti->tbl = tbl;
		if (created_in_exec) ti->created_in_exec = 1;
		ti->deleted = 0;
		return ti;
	}
	if (g_tracked_len == g_tracked_cap) {
		size_t ncap = g_tracked_cap ? g_tracked_cap * 2 : 64;
		tracked_inst *np = (tracked_inst *)realloc(g_tracked, ncap * sizeof(*np));
		if (!np) return NULL;
		g_tracked = np;
		g_tracked_cap = ncap;
	}
	ti = &g_tracked[g_tracked_len++];
	memset(ti, 0, sizeof(*ti));
	ti->id = id;
	ti->tbl = tbl;
	ti->created_in_exec = created_in_exec;
	return ti;
}

static int read_enum_or_str(hw_luau_val v, const char **out_str) {
	const char *tname = NULL;
	if (v.type == HW_LUAU_STR && v.as.s) {
		*out_str = hw_luau_str_data(v.as.s);
		return 1;
	}
	if (get_type_name(v, &tname) && strcmp(tname, "EnumItem") == 0) {
		*out_str = tbl_str(v.as.t, "Name", "");
		return 1;
	}
	return 0;
}

static void snapshot_tracked(hw_luau_vm *vm, tracked_inst *ti) {
	(void)vm;
	if (!ti || !ti->tbl) return;
	hw_luau_table *t = ti->tbl;
	free(ti->class_name);
	ti->class_name = dup_str(tbl_str(t, "ClassName", "Part"));
	free(ti->name);
	ti->name = dup_str(tbl_str(t, "Name", ti->class_name));
	hw_luau_val pv = hw_luau_table_get_str(t, "_parent");
	free(ti->parent_name);
	if (pv.type == HW_LUAU_TABLE && pv.as.t) {
		ti->parent_id = peek_id(pv.as.t);
		ti->parent_name = dup_str(tbl_str(pv.as.t, "Name", ""));
	} else {
		ti->parent_id = 0;
		ti->parent_name = dup_str("");
	}
	ti->has_pos = val_to_vec3(hw_luau_table_get_str(t, "Position"), ti->pos);
	ti->has_size = val_to_vec3(hw_luau_table_get_str(t, "Size"), ti->size);
	ti->has_color = val_to_color3(hw_luau_table_get_str(t, "Color"), ti->color);
	hw_luau_val anch = hw_luau_table_get_str(t, "Anchored");
	ti->has_anchored = (anch.type == HW_LUAU_BOOL);
	if (ti->has_anchored) ti->anchored = anch.as.b ? 1 : 0;
	hw_luau_val cc = hw_luau_table_get_str(t, "CanCollide");
	ti->has_can_collide = (cc.type == HW_LUAU_BOOL);
	if (ti->has_can_collide) ti->can_collide = cc.as.b ? 1 : 0;
	hw_luau_val tr = hw_luau_table_get_str(t, "Transparency");
	ti->has_transparency = (tr.type == HW_LUAU_NUM);
	if (ti->has_transparency) ti->transparency = tr.as.n;
	const char *es = NULL;
	free(ti->material);
	ti->material = NULL;
	ti->has_material = read_enum_or_str(hw_luau_table_get_str(t, "Material"), &es);
	if (ti->has_material) ti->material = dup_str(es);
	free(ti->shape);
	ti->shape = NULL;
	ti->has_shape = read_enum_or_str(hw_luau_table_get_str(t, "Shape"), &es);
	if (ti->has_shape) ti->shape = dup_str(es);
}

static void emit_set_mut(int64_t id, const char *name, const char *prop, const char *val_json) {
	studio_mut *sm = push_mut(1);
	if (!sm) return;
	sm->id = id;
	sm->name = dup_str(name ? name : "");
	sm->prop = dup_str(prop ? prop : "");
	sm->value_json = dup_str(val_json ? val_json : "null");
}

static int vec3_differs(const double a[3], const double b[3]) {
	return a[0] != b[0] || a[1] != b[1] || a[2] != b[2];
}

static void flush_tracked_mutations(hw_luau_vm *vm) {
	for (size_t i = 0; i < g_tracked_len; i++) {
		tracked_inst *ti = &g_tracked[i];
		if (!ti->tbl || ti->deleted) continue;
		if (ti->created_in_exec) {
			snapshot_tracked(vm, ti);
			ti->created_in_exec = 0;
			studio_mut *m = push_mut(0);
			if (!m) continue;
			m->id = ti->id;
			m->parent_id = ti->parent_id;
			m->class_name = dup_str(ti->class_name ? ti->class_name : "Part");
			m->name = dup_str(ti->name ? ti->name : m->class_name);
			m->parent_name = dup_str(ti->parent_name ? ti->parent_name : "");
			if (ti->has_pos) {
				memcpy(m->pos, ti->pos, sizeof(m->pos));
				m->has_pos = 1;
			}
			if (ti->has_size) {
				memcpy(m->size, ti->size, sizeof(m->size));
				m->has_size = 1;
			}
			if (ti->has_color) {
				memcpy(m->color, ti->color, sizeof(m->color));
				m->has_color = 1;
			}
			if (ti->has_anchored) {
				m->anchored = ti->anchored;
				m->has_anchored = 1;
			}
			if (ti->has_can_collide) {
				m->can_collide = ti->can_collide;
				m->has_can_collide = 1;
			}
			if (ti->has_transparency) {
				m->transparency = ti->transparency;
				m->has_transparency = 1;
			}
			if (ti->has_material) {
				m->material = dup_str(ti->material);
				m->has_material = 1;
			}
			if (ti->has_shape) {
				m->shape = dup_str(ti->shape);
				m->has_shape = 1;
			}
			continue;
		}
		/* Existing tracked instance: diff live fields against last snapshot. */
		hw_luau_table *t = ti->tbl;
		const char *cur_name = tbl_str(t, "Name", "");
		char buf[256];
		if (!ti->name || strcmp(cur_name, ti->name) != 0) {
			strbuf sb;
			sb_init(&sb);
			sb_append_json_str(&sb, cur_name);
			emit_set_mut(ti->id, cur_name, "Name", sb.data ? sb.data : "\"\"");
			sb_free(&sb);
		}
		double cur_pos[3];
		if (val_to_vec3(hw_luau_table_get_str(t, "Position"), cur_pos) &&
		    (!ti->has_pos || vec3_differs(cur_pos, ti->pos))) {
			snprintf(buf, sizeof(buf), "[%.6g,%.6g,%.6g]", cur_pos[0], cur_pos[1], cur_pos[2]);
			emit_set_mut(ti->id, cur_name, "Position", buf);
		}
		double cur_sz[3];
		if (val_to_vec3(hw_luau_table_get_str(t, "Size"), cur_sz) &&
		    (!ti->has_size || vec3_differs(cur_sz, ti->size))) {
			snprintf(buf, sizeof(buf), "[%.6g,%.6g,%.6g]", cur_sz[0], cur_sz[1], cur_sz[2]);
			emit_set_mut(ti->id, cur_name, "Size", buf);
		}
		double cur_col[3];
		if (val_to_color3(hw_luau_table_get_str(t, "Color"), cur_col) &&
		    (!ti->has_color || vec3_differs(cur_col, ti->color))) {
			snprintf(buf, sizeof(buf), "[%.6g,%.6g,%.6g]", cur_col[0], cur_col[1], cur_col[2]);
			emit_set_mut(ti->id, cur_name, "Color", buf);
		}
		hw_luau_val anch = hw_luau_table_get_str(t, "Anchored");
		if (anch.type == HW_LUAU_BOOL && (!ti->has_anchored || (anch.as.b ? 1 : 0) != ti->anchored)) {
			emit_set_mut(ti->id, cur_name, "Anchored", anch.as.b ? "true" : "false");
		}
		hw_luau_val cc = hw_luau_table_get_str(t, "CanCollide");
		if (cc.type == HW_LUAU_BOOL && (!ti->has_can_collide || (cc.as.b ? 1 : 0) != ti->can_collide)) {
			emit_set_mut(ti->id, cur_name, "CanCollide", cc.as.b ? "true" : "false");
		}
		hw_luau_val tr = hw_luau_table_get_str(t, "Transparency");
		if (tr.type == HW_LUAU_NUM && (!ti->has_transparency || tr.as.n != ti->transparency)) {
			snprintf(buf, sizeof(buf), "%.6g", tr.as.n);
			emit_set_mut(ti->id, cur_name, "Transparency", buf);
		}
		const char *es = NULL;
		if (read_enum_or_str(hw_luau_table_get_str(t, "Material"), &es) &&
		    (!ti->has_material || strcmp(es, ti->material ? ti->material : "") != 0)) {
			strbuf sb;
			sb_init(&sb);
			sb_append_json_str(&sb, es);
			emit_set_mut(ti->id, cur_name, "Material", sb.data ? sb.data : "\"\"");
			sb_free(&sb);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "Shape"), &es) &&
		    (!ti->has_shape || strcmp(es, ti->shape ? ti->shape : "") != 0)) {
			strbuf sb;
			sb_init(&sb);
			sb_append_json_str(&sb, es);
			emit_set_mut(ti->id, cur_name, "Shape", sb.data ? sb.data : "\"\"");
			sb_free(&sb);
		}
		hw_luau_val pv = hw_luau_table_get_str(t, "_parent");
		if (pv.type == HW_LUAU_NIL && ti->parent_name && ti->parent_name[0] != '\0') {
			studio_mut *dm = push_mut(2);
			if (dm) {
				dm->id = ti->id;
				dm->name = dup_str(cur_name);
			}
			ti->deleted = 1;
		}
		snapshot_tracked(vm, ti);
	}
}

static int studio_instance_new_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	hw_luau_err rc = hw_luau_vm_call(vm, g_orig_instance_new, args, nargs, out);
	if (rc != HW_LUAU_OK) return -1;
	if (!g_in_sync && out->type == HW_LUAU_TABLE && out->as.t) {
		int64_t id = get_or_assign_id(vm, out->as.t);
		(void)track_inst(id, out->as.t, 1);
	}
	return 0;
}

static int studio_inst_newindex_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	hw_luau_err rc = hw_luau_vm_call(vm, g_orig_inst_newindex, args, nargs, out);
	if (rc != HW_LUAU_OK) return -1;
	if (g_in_sync || nargs < 3 || args[0].type != HW_LUAU_TABLE || !args[0].as.t || args[1].type != HW_LUAU_STR ||
	    !args[1].as.s) {
		return 0;
	}
	const char *prop = hw_luau_str_data(args[1].as.s);
	if (!is_tracked_prop(prop)) return 0;

	int64_t id = get_or_assign_id(vm, args[0].as.t);
	if (strcmp(prop, "Parent") == 0 && args[2].type == HW_LUAU_NIL) {
		studio_mut *cm = find_create_mut(id);
		if (cm) {
			free(cm->parent_name);
			cm->parent_name = dup_str("");
			cm->parent_id = 0;
		} else {
			studio_mut *dm = push_mut(2);
			if (dm) {
				dm->id = id;
				dm->name = dup_str(tbl_str(args[0].as.t, "Name", ""));
			}
		}
		return 0;
	}

	studio_mut *cm = find_create_mut(id);
	if (cm) {
		record_prop_on_mut(vm, cm, prop, args[2]);
		return 0;
	}

	studio_mut *sm = push_mut(1);
	if (sm) {
		sm->id = id;
		sm->name = dup_str(tbl_str(args[0].as.t, "Name", ""));
		sm->prop = dup_str(prop);
		strbuf sb;
		sb_init(&sb);
		sb_append_luau_val_json(vm, &sb, args[2], 0);
		sm->value_json = sb.data ? sb.data : dup_str("null");
	}
	return 0;
}

/* ---- Studio service C callbacks (called by Luau bootstrap) ------------------------------- */

static int studio_rec_selection_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (g_in_sync || nargs < 1 || args[0].type != HW_LUAU_TABLE || !args[0].as.t) return 0;
	studio_mut *m = push_mut(3);
	if (!m) return 0;
	strbuf sb;
	sb_init(&sb);
	sb_append_char(&sb, '[');
	size_t n = hw_luau_table_len(args[0].as.t);
	for (size_t i = 1; i <= n; i++) {
		if (i > 1) sb_append_char(&sb, ',');
		hw_luau_val item = hw_luau_table_get_idx(args[0].as.t, (int64_t)i);
		if (item.type == HW_LUAU_TABLE && item.as.t) {
			sb_appendf(&sb, "%lld", (long long)get_or_assign_id(vm, item.as.t));
		} else if (item.type == HW_LUAU_NUM) {
			sb_appendf(&sb, "%lld", (long long)item.as.n);
		} else {
			sb_append(&sb, "null");
		}
	}
	sb_append_char(&sb, ']');
	m->value_json = sb.data ? sb.data : dup_str("[]");
	return 0;
}

static int studio_rec_waypoint_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	*out = hw_luau_nil();
	if (g_in_sync) return 0;
	const char *name = (nargs >= 1 && args[0].type == HW_LUAU_STR && args[0].as.s) ? hw_luau_str_data(args[0].as.s)
	                                                                               : "Waypoint";
	studio_mut *m = push_mut(4);
	if (m) m->name = dup_str(name);
	return 0;
}

static int studio_adorn_clear_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	(void)vm;
	(void)args;
	(void)nargs;
	*out = hw_luau_nil();
	clear_adornments();
	return 0;
}

static int studio_adorn_add_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	const char *kind = (nargs >= 1 && args[0].type == HW_LUAU_STR && args[0].as.s) ? hw_luau_str_data(args[0].as.s)
	                                                                               : "box";
	strbuf sb;
	sb_init(&sb);
	sb_append(&sb, "{\"kind\":");
	sb_append_json_str(&sb, kind);
	if (nargs >= 2 && args[1].type == HW_LUAU_TABLE && args[1].as.t) {
		size_t cursor = 0;
		hw_luau_val ok, ov;
		while (hw_luau_table_next(vm, args[1].as.t, &cursor, &ok, &ov)) {
			if (ok.type != HW_LUAU_STR || !ok.as.s) continue;
			sb_append_char(&sb, ',');
			sb_append_json_str(&sb, hw_luau_str_data(ok.as.s));
			sb_append_char(&sb, ':');
			sb_append_luau_val_json(vm, &sb, ov, 0);
		}
	}
	sb_append_char(&sb, '}');
	push_adornment(sb.data ? sb.data : "{}");
	sb_free(&sb);
	return 0;
}

static const char *STUDIO_BOOTSTRAP_LUAU =
    "local _selectionItems = {}\n"
    "local _recSel = __hwStudioRecSelection\n"
    "local _recWp = __hwStudioRecWaypoint\n"
    "local _adornClear = __hwStudioAdornClear\n"
    "local _adornAdd = __hwStudioAdornAdd\n"
    "__hwStudioRecSelection = nil\n"
    "__hwStudioRecWaypoint = nil\n"
    "__hwStudioAdornClear = nil\n"
    "__hwStudioAdornAdd = nil\n"
    "\n"
    "Selection = {\n"
    "  Get = function(self)\n"
    "    local copy = {}\n"
    "    for i, v in ipairs(_selectionItems) do copy[i] = v end\n"
    "    return copy\n"
    "  end,\n"
    "  Set = function(self, list)\n"
    "    _selectionItems = {}\n"
    "    if type(list) == 'table' then\n"
    "      for i, v in ipairs(list) do _selectionItems[i] = v end\n"
    "    end\n"
    "    _recSel(_selectionItems)\n"
    "  end,\n"
    "}\n"
    "\n"
    "DraggerService = {\n"
    "  LinearSnapEnabled = true,\n"
    "  LinearSnapIncrement = 1,\n"
    "  AngleSnapEnabled = true,\n"
    "  AngleSnapIncrement = 15,\n"
    "  CollisionsEnabled = false,\n"
    "  JointsEnabled = false,\n"
    "}\n"
    "\n"
    "ChangeHistoryService = {\n"
    "  SetWaypoint = function(self, name)\n"
    "    _recWp(tostring(name or 'Waypoint'))\n"
    "  end,\n"
    "}\n"
    "\n"
    "StudioAdornments = {\n"
    "  Clear = function(self) _adornClear() end,\n"
    "  AddBox = function(self, spec) _adornAdd('box', spec) end,\n"
    "  AddCylinder = function(self, spec) _adornAdd('cylinder', spec) end,\n"
    "  AddCone = function(self, spec) _adornAdd('cone', spec) end,\n"
    "  AddSphere = function(self, spec) _adornAdd('sphere', spec) end,\n"
    "  AddSelectionBox = function(self, spec) _adornAdd('selectionBox', spec) end,\n"
    "  AddPivotRing = function(self, spec) _adornAdd('pivotRing', spec) end,\n"
    "}\n";

/* ---- Minimal JSON reader for hw_studio_luau_sync_scene ----------------------------------- */

static void skip_ws(const char **p, const char *end) {
	while (*p < end && isspace((unsigned char)**p)) (*p)++;
}

static int parse_json_str(const char **p, const char *end, char *out, size_t cap) {
	skip_ws(p, end);
	if (*p >= end || **p != '"') return -1;
	(*p)++;
	size_t n = 0;
	while (*p < end && **p != '"') {
		char c = *(*p)++;
		if (c == '\\' && *p < end) {
			char e = *(*p)++;
			if (e == 'n')
				c = '\n';
			else if (e == 'r')
				c = '\r';
			else if (e == 't')
				c = '\t';
			else
				c = e;
		}
		if (n + 1 < cap) out[n++] = c;
	}
	if (*p >= end || **p != '"') return -1;
	(*p)++;
	if (cap > 0) out[n] = '\0';
	return 0;
}

static int parse_json_num(const char **p, const char *end, double *out) {
	skip_ws(p, end);
	if (*p >= end) return -1;
	char *ep = NULL;
	*out = strtod(*p, &ep);
	if (ep == *p || ep > end) return -1;
	*p = ep;
	return 0;
}

static int parse_json_bool(const char **p, const char *end, int *out) {
	skip_ws(p, end);
	if ((size_t)(end - *p) >= 4 && memcmp(*p, "true", 4) == 0) {
		*p += 4;
		*out = 1;
		return 0;
	}
	if ((size_t)(end - *p) >= 5 && memcmp(*p, "false", 5) == 0) {
		*p += 5;
		*out = 0;
		return 0;
	}
	return -1;
}

static void skip_json_val(const char **p, const char *end) {
	skip_ws(p, end);
	if (*p >= end) return;
	char c = **p;
	if (c == '"') {
		char tmp[8];
		(void)parse_json_str(p, end, tmp, sizeof(tmp));
		return;
	}
	if (c == '{') {
		(*p)++;
		int depth = 1;
		while (*p < end && depth > 0) {
			if (**p == '"') {
				char tmp[8];
				(void)parse_json_str(p, end, tmp, sizeof(tmp));
				continue;
			}
			if (**p == '{') depth++;
			if (**p == '}') depth--;
			(*p)++;
		}
		return;
	}
	if (c == '[') {
		(*p)++;
		int depth = 1;
		while (*p < end && depth > 0) {
			if (**p == '"') {
				char tmp[8];
				(void)parse_json_str(p, end, tmp, sizeof(tmp));
				continue;
			}
			if (**p == '[') depth++;
			if (**p == ']') depth--;
			(*p)++;
		}
		return;
	}
	while (*p < end && **p != ',' && **p != '}' && **p != ']' && !isspace((unsigned char)**p)) (*p)++;
}

static int parse_json_vec3(const char **p, const char *end, double out[3]) {
	skip_ws(p, end);
	if (*p >= end || **p != '[') {
		skip_json_val(p, end);
		return -1;
	}
	(*p)++;
	for (int i = 0; i < 3; i++) {
		if (parse_json_num(p, end, &out[i]) != 0) out[i] = 0.0;
		skip_ws(p, end);
		if (*p < end && **p == ',') (*p)++;
	}
	while (*p < end && **p != ']') (*p)++;
	if (*p < end && **p == ']') (*p)++;
	return 0;
}

static void sync_single_part(const char **p, const char *end) {
	skip_ws(p, end);
	if (*p >= end || **p != '{') {
		skip_json_val(p, end);
		return;
	}
	(*p)++;
	int64_t id = 0;
	char name[128] = "Part";
	double pos[3] = {0, 0, 0};
	double size[3] = {4, 1, 2};
	double color[3] = {0.639, 0.635, 0.647};
	int has_pos = 0, has_size = 0, has_color = 0;
	int anchored = 0, has_anch = 0;

	while (*p < end) {
		skip_ws(p, end);
		if (*p < end && **p == '}') {
			(*p)++;
			break;
		}
		char key[64];
		if (parse_json_str(p, end, key, sizeof(key)) != 0) break;
		skip_ws(p, end);
		if (*p < end && **p == ':') (*p)++;
		if (strcmp(key, "id") == 0) {
			double d = 0;
			if (parse_json_num(p, end, &d) == 0) id = (int64_t)d;
		} else if (strcmp(key, "name") == 0) {
			(void)parse_json_str(p, end, name, sizeof(name));
		} else if (strcmp(key, "position") == 0) {
			if (parse_json_vec3(p, end, pos) == 0) has_pos = 1;
		} else if (strcmp(key, "size") == 0) {
			if (parse_json_vec3(p, end, size) == 0) has_size = 1;
		} else if (strcmp(key, "color") == 0) {
			if (parse_json_vec3(p, end, color) == 0) has_color = 1;
		} else if (strcmp(key, "anchored") == 0) {
			if (parse_json_bool(p, end, &anchored) == 0) has_anch = 1;
		} else {
			skip_json_val(p, end);
		}
		skip_ws(p, end);
		if (*p < end && **p == ',') (*p)++;
	}

	if (!g_vm) return;
	hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
	hw_luau_val part = hw_luau_roblox_find_child(ws, name);
	if (part.type != HW_LUAU_TABLE || !part.as.t) {
		part = hw_luau_roblox_create_part(g_vm, name);
	}
	if (part.type != HW_LUAU_TABLE || !part.as.t) return;
	if (id > 0) {
		hw_luau_table_set_str(g_vm, part.as.t, "_studioId", hw_luau_num((double)id));
		if (id >= g_next_id) g_next_id = id + 1;
	}
	if (has_pos) (void)hw_luau_roblox_set_part_pos(g_vm, part, pos[0], pos[1], pos[2]);
	if (has_size) {
		hw_luau_val szv = hw_luau_table_get_str(part.as.t, "Size");
		if (szv.type == HW_LUAU_TABLE && szv.as.t) {
			hw_luau_table_set_str(g_vm, szv.as.t, "X", hw_luau_num(size[0]));
			hw_luau_table_set_str(g_vm, szv.as.t, "Y", hw_luau_num(size[1]));
			hw_luau_table_set_str(g_vm, szv.as.t, "Z", hw_luau_num(size[2]));
		}
	}
	if (has_color) {
		hw_luau_val cv = hw_luau_table_get_str(part.as.t, "Color");
		if (cv.type == HW_LUAU_TABLE && cv.as.t) {
			hw_luau_table_set_str(g_vm, cv.as.t, "R", hw_luau_num(color[0]));
			hw_luau_table_set_str(g_vm, cv.as.t, "G", hw_luau_num(color[1]));
			hw_luau_table_set_str(g_vm, cv.as.t, "B", hw_luau_num(color[2]));
		}
	}
	if (has_anch) {
		hw_luau_table_set_str(g_vm, part.as.t, "Anchored", hw_luau_bool(anchored));
	}
	int64_t tid = get_or_assign_id(g_vm, part.as.t);
	tracked_inst *ti = track_inst(tid, part.as.t, 0);
	if (ti) snapshot_tracked(g_vm, ti);
}

/* ---- Exported Emscripten C API ----------------------------------------------------------- */

HW_WASM_EXPORT const char *hw_studio_luau_version(void) {
	return STUDIO_LUAU_VERSION;
}

HW_WASM_EXPORT void *hw_studio_luau_alloc(size_t n) {
	return malloc(n ? n : 1);
}

HW_WASM_EXPORT void hw_studio_luau_free(void *p) {
	free(p);
}

HW_WASM_EXPORT void hw_studio_luau_free_str(char *s) {
	free(s);
}

HW_WASM_EXPORT int hw_studio_luau_init(void) {
	if (g_vm) {
		return 0;
	}
	hw_luau_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.step_budget = STUDIO_LUAU_STEP_BUDGET;
	cfg.mem_limit = STUDIO_LUAU_MEM_LIMIT;
	cfg.print_cb = studio_print_cb;
	cfg.print_ctx = NULL;

	g_vm = hw_luau_vm_new(&cfg);
	if (!g_vm) return -1;

	if (hw_luau_roblox_register(g_vm) != 0) {
		hw_luau_vm_free(g_vm);
		g_vm = NULL;
		return -2;
	}
	hw_luau_roblox_set_era(g_vm, HW_LUAU_ERA_MODERN);

	/* Hook Instance.__newindex on the shared instance metatable. */
	hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
	if (ws.type == HW_LUAU_TABLE && ws.as.t) {
		hw_luau_table_set_str(g_vm, ws.as.t, "_studioId", hw_luau_num(0.0));
		hw_luau_table *inst_mt = hw_luau_table_get_metatable(ws.as.t);
		if (inst_mt) {
			g_orig_inst_newindex = hw_luau_table_get_str(inst_mt, "__newindex");
			hw_luau_table_set_str(g_vm, inst_mt, "__newindex", hw_luau_cfunc_val(studio_inst_newindex_fn));
		}
	}

	/* Hook Instance.new so created instances get studio IDs and emit mutations. */
	hw_luau_val inst_lib = hw_luau_vm_get_global(g_vm, "Instance");
	if (inst_lib.type == HW_LUAU_TABLE && inst_lib.as.t) {
		g_orig_instance_new = hw_luau_table_get_str(inst_lib.as.t, "new");
		hw_luau_table_set_str(g_vm, inst_lib.as.t, "new", hw_luau_cfunc_val(studio_instance_new_fn));
	}

	/* Install temporary C helpers consumed by the Luau bootstrap chunk. */
	hw_luau_vm_set_global(g_vm, "__hwStudioRecSelection", hw_luau_cfunc_val(studio_rec_selection_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioRecWaypoint", hw_luau_cfunc_val(studio_rec_waypoint_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioAdornClear", hw_luau_cfunc_val(studio_adorn_clear_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioAdornAdd", hw_luau_cfunc_val(studio_adorn_add_fn));

	clear_output();
	clear_muts();
	clear_adornments();

	hw_luau_err rc = hw_luau_vm_exec(g_vm, STUDIO_BOOTSTRAP_LUAU, strlen(STUDIO_BOOTSTRAP_LUAU));
	if (rc != HW_LUAU_OK) {
		return -3;
	}
	clear_output();
	clear_muts();
	return 0;
}

HW_WASM_EXPORT int hw_studio_luau_sync_scene(const char *scene_json, size_t len) {
	if (!g_vm && hw_studio_luau_init() != 0) return -1;
	if (!scene_json || len == 0) return 0;

	g_in_sync = 1;
	const char *p = scene_json;
	const char *end = scene_json + len;
	skip_ws(&p, end);
	if (p < end && *p == '{') {
		p++;
		while (p < end) {
			skip_ws(&p, end);
			if (p < end && *p == '}') break;
			char key[64];
			if (parse_json_str(&p, end, key, sizeof(key)) != 0) break;
			skip_ws(&p, end);
			if (p < end && *p == ':') p++;
			if (strcmp(key, "snapMove") == 0) {
				double v = 1.0;
				if (parse_json_num(&p, end, &v) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "LinearSnapIncrement", hw_luau_num(v));
						hw_luau_table_set_str(g_vm, ds.as.t, "LinearSnapEnabled", hw_luau_bool(v > 0.0));
					}
				}
			} else if (strcmp(key, "snapRotate") == 0) {
				double v = 15.0;
				if (parse_json_num(&p, end, &v) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "AngleSnapIncrement", hw_luau_num(v));
						hw_luau_table_set_str(g_vm, ds.as.t, "AngleSnapEnabled", hw_luau_bool(v > 0.0));
					}
				}
			} else if (strcmp(key, "parts") == 0) {
				skip_ws(&p, end);
				if (p < end && *p == '[') {
					p++;
					while (p < end) {
						skip_ws(&p, end);
						if (p < end && *p == ']') {
							p++;
							break;
						}
						sync_single_part(&p, end);
						skip_ws(&p, end);
						if (p < end && *p == ',') p++;
					}
				} else {
					skip_json_val(&p, end);
				}
			} else if (strcmp(key, "selectedIds") == 0) {
				skip_ws(&p, end);
				if (p < end && *p == '[') {
					p++;
					hw_luau_table *sel_list = hw_luau_table_new(g_vm);
					int64_t idx = 1;
					while (p < end) {
						skip_ws(&p, end);
						if (p < end && *p == ']') {
							p++;
							break;
						}
						double sid = 0.0;
						if (parse_json_num(&p, end, &sid) == 0 && sel_list) {
							hw_luau_table_set_idx(g_vm, sel_list, idx++, hw_luau_num(sid));
						} else {
							skip_json_val(&p, end);
						}
						skip_ws(&p, end);
						if (p < end && *p == ',') p++;
					}
					hw_luau_val sel = hw_luau_vm_get_global(g_vm, "Selection");
					if (sel.type == HW_LUAU_TABLE && sel.as.t && sel_list) {
						hw_luau_val set_fn = hw_luau_table_get_str(sel.as.t, "Set");
						hw_luau_val call_args[2] = {sel, hw_luau_table_val(sel_list)};
						hw_luau_val dummy;
						(void)hw_luau_vm_call(g_vm, set_fn, call_args, 2, &dummy);
					}
				} else {
					skip_json_val(&p, end);
				}
			} else {
				skip_json_val(&p, end);
			}
			skip_ws(&p, end);
			if (p < end && *p == ',') p++;
		}
	}
	g_in_sync = 0;
	return 0;
}

static void append_mut_json(strbuf *sb, const studio_mut *m) {
	sb_append_char(sb, '{');
	if (m->op == 0) {
		sb_append(sb, "\"op\":\"create\",\"id\":");
		sb_appendf(sb, "%lld", (long long)m->id);
		sb_append(sb, ",\"className\":");
		sb_append_json_str(sb, m->class_name ? m->class_name : "Part");
		sb_append(sb, ",\"name\":");
		sb_append_json_str(sb, m->name ? m->name : "");
		sb_append(sb, ",\"parent\":");
		sb_append_json_str(sb, m->parent_name ? m->parent_name : "");
		sb_appendf(sb, ",\"parentId\":%lld", (long long)m->parent_id);
		if (m->has_pos) sb_appendf(sb, ",\"position\":[%.6g,%.6g,%.6g]", m->pos[0], m->pos[1], m->pos[2]);
		if (m->has_size) sb_appendf(sb, ",\"size\":[%.6g,%.6g,%.6g]", m->size[0], m->size[1], m->size[2]);
		if (m->has_color) sb_appendf(sb, ",\"color\":[%.6g,%.6g,%.6g]", m->color[0], m->color[1], m->color[2]);
		if (m->has_anchored) sb_appendf(sb, ",\"anchored\":%s", m->anchored ? "true" : "false");
		if (m->has_can_collide) sb_appendf(sb, ",\"canCollide\":%s", m->can_collide ? "true" : "false");
		if (m->has_transparency) sb_appendf(sb, ",\"transparency\":%.6g", m->transparency);
		if (m->has_material) {
			sb_append(sb, ",\"material\":");
			sb_append_json_str(sb, m->material);
		}
		if (m->has_shape) {
			sb_append(sb, ",\"shape\":");
			sb_append_json_str(sb, m->shape);
		}
	} else if (m->op == 1) {
		sb_appendf(sb, "\"op\":\"set\",\"id\":%lld,\"name\":", (long long)m->id);
		sb_append_json_str(sb, m->name ? m->name : "");
		sb_append(sb, ",\"prop\":");
		sb_append_json_str(sb, m->prop ? m->prop : "");
		sb_append(sb, ",\"value\":");
		sb_append(sb, m->value_json ? m->value_json : "null");
	} else if (m->op == 2) {
		sb_appendf(sb, "\"op\":\"delete\",\"id\":%lld,\"name\":", (long long)m->id);
		sb_append_json_str(sb, m->name ? m->name : "");
	} else if (m->op == 3) {
		sb_append(sb, "\"op\":\"selection\",\"ids\":");
		sb_append(sb, m->value_json ? m->value_json : "[]");
	} else {
		sb_append(sb, "\"op\":\"waypoint\",\"name\":");
		sb_append_json_str(sb, m->name ? m->name : "Waypoint");
	}
	sb_append_char(sb, '}');
}

HW_WASM_EXPORT char *hw_studio_luau_exec(const char *src, size_t len) {
	if (!g_vm && hw_studio_luau_init() != 0) {
		return dup_str("{\"ok\":false,\"error\":\"VM init failed\",\"steps\":0,\"output\":[],\"mutations\":[],"
		               "\"adornments\":[]}");
	}
	clear_output();
	clear_muts();
	hw_luau_vm_clear_output(g_vm);
	hw_luau_vm_set_step_budget(g_vm, STUDIO_LUAU_STEP_BUDGET);

	hw_luau_err rc = hw_luau_vm_exec(g_vm, src ? src : "", src ? len : 0);
	flush_tracked_mutations(g_vm);
	const char *err = (rc == HW_LUAU_OK) ? "" : hw_luau_vm_last_error(g_vm);
	uint64_t steps = hw_luau_vm_steps_used(g_vm);

	if (rc != HW_LUAU_OK && err && err[0]) {
		push_output(2, err);
	}

	strbuf sb;
	sb_init(&sb);
	sb_appendf(&sb, "{\"ok\":%s,\"error\":", (rc == HW_LUAU_OK) ? "true" : "false");
	sb_append_json_str(&sb, err ? err : "");
	sb_appendf(&sb, ",\"steps\":%llu,\"output\":[", (unsigned long long)steps);
	for (size_t i = 0; i < g_out_len; i++) {
		if (i > 0) sb_append_char(&sb, ',');
		const char *lvl = (g_out[i].level == 1) ? "warn" : (g_out[i].level == 2) ? "error" : "print";
		sb_append(&sb, "{\"level\":");
		sb_append_json_str(&sb, lvl);
		sb_append(&sb, ",\"text\":");
		sb_append_json_str(&sb, g_out[i].text ? g_out[i].text : "");
		sb_append_char(&sb, '}');
	}
	sb_append(&sb, "],\"mutations\":[");
	for (size_t i = 0; i < g_muts_len; i++) {
		if (i > 0) sb_append_char(&sb, ',');
		append_mut_json(&sb, &g_muts[i]);
	}
	sb_append(&sb, "],\"adornments\":[");
	for (size_t i = 0; i < g_adorn_len; i++) {
		if (i > 0) sb_append_char(&sb, ',');
		sb_append(&sb, g_adornments[i] ? g_adornments[i] : "{}");
	}
	sb_append(&sb, "]}");

	char *res = sb.data ? sb.data : dup_str("{\"ok\":false,\"error\":\"oom\"}");
	return res;
}
