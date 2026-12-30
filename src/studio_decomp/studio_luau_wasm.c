/*
 * src/studio_decomp/studio_luau_wasm.c - Emscripten WASM wrapper around the real
 * upstream Roblox Luau compiler & VM (src/engine/luau_upstream via luau_bridge.cpp
 * and luau_roblox_api.c) for holyWisp Studio.
 */
#include "../engine/luau_roblox_api.h"
#include "../engine/luau_vm.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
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

#define STUDIO_LUAU_VERSION          "luau-upstream-658989e5-wasm"
#define STUDIO_LUAU_STEP_BUDGET      1000000ULL
#define STUDIO_LUAU_MEM_LIMIT        (16u * 1024u * 1024u)
#define STUDIO_LUAU_MAX_SOURCE_BYTES (2u * 1024u * 1024u)
#define STUDIO_LUAU_MAX_SCENE_BYTES  (8u * 1024u * 1024u)
#define STUDIO_LUAU_MAX_ALLOC_BYTES  (16u * 1024u * 1024u)
#define STUDIO_LUAU_MAX_OUTPUT       2000u
#define STUDIO_LUAU_MAX_MUTS         4096u
#define STUDIO_LUAU_MAX_ADORNMENTS   2048u
#define STUDIO_LUAU_MAX_JSON_ITEMS   1024u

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
	if (extra > SIZE_MAX - sb->len - 1) return -1;
	size_t need = sb->len + extra + 1;
	if (need <= sb->cap) return 0;
	size_t ncap = sb->cap ? sb->cap : 256;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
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

static void sb_append_json_str_n(strbuf *sb, const char *s, size_t len) {
	sb_append_char(sb, '"');
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		for (size_t i = 0; i < len; i++) {
			unsigned char c = p[i];
			switch (c) {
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
				if (c < 0x20u || c == 0x7Fu) {
					sb_appendf(sb, "\\u%04x", (unsigned int)c);
				} else {
					sb_append_char(sb, (char)c);
				}
				break;
			}
		}
	}
	sb_append_char(sb, '"');
}

static void sb_append_json_str(strbuf *sb, const char *s) {
	sb_append_json_str_n(sb, s, s ? strlen(s) : 0);
}

static void sb_append_tbl_str_json(strbuf *sb, const hw_luau_table *t, const char *k, const char *def) {
	hw_luau_val v = hw_luau_table_get_str(t, k);
	if (v.type == HW_LUAU_STR && v.as.s) {
		sb_append_json_str_n(sb, hw_luau_str_data(v.as.s), hw_luau_str_len(v.as.s));
	} else {
		sb_append_json_str(sb, def ? def : "");
	}
}

static void sb_append_json_num(strbuf *sb, double v, int null_on_nonfinite) {
	if (!isfinite(v)) {
		sb_append(sb, null_on_nonfinite ? "null" : "0");
		return;
	}
	if (v == 0.0) v = 0.0; /* normalize -0.0 */
	sb_appendf(sb, "%.12g", v);
}

static void sb_append_json_vec3(strbuf *sb, const double v[3]) {
	sb_append_char(sb, '[');
	sb_append_json_num(sb, v[0], 0);
	sb_append_char(sb, ',');
	sb_append_json_num(sb, v[1], 0);
	sb_append_char(sb, ',');
	sb_append_json_num(sb, v[2], 0);
	sb_append_char(sb, ']');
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
	double rot[3];
	double pivot_off[3];
	double size[3];
	double color[3];
	int anchored;
	int can_collide;
	int cast_shadow;
	int can_touch;
	int can_query;
	int locked;
	int massless;
	double transparency;
	double reflectance;
	char *material;
	char *material_variant;
	char *shape;
	char *top_surface;
	char *bottom_surface;
	char *front_surface;
	char *back_surface;
	char *left_surface;
	char *right_surface;
	int has_pos;
	int has_rot;
	int has_pivot_off;
	int has_size;
	int has_color;
	int has_anchored;
	int has_can_collide;
	int has_cast_shadow;
	int has_can_touch;
	int has_can_query;
	int has_locked;
	int has_massless;
	int has_transparency;
	int has_reflectance;
	int has_material;
	int has_material_variant;
	int has_shape;
	int has_top_surface;
	int has_bottom_surface;
	int has_front_surface;
	int has_back_surface;
	int has_left_surface;
	int has_right_surface;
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
	double rot[3];
	double pivot_off[3];
	double cframe_pos[3];
	double cframe_rot[3];
	double size[3];
	double color[3];
	char *brickcolor_name;
	int anchored;
	int can_collide;
	int cast_shadow;
	int can_touch;
	int can_query;
	int locked;
	int massless;
	double transparency;
	double reflectance;
	char *material;
	char *material_variant;
	char *shape;
	char *top_surface;
	char *bottom_surface;
	char *front_surface;
	char *back_surface;
	char *left_surface;
	char *right_surface;
	int has_pos;
	int has_rot;
	int has_pivot_off;
	int has_cframe_pos;
	int has_cframe_rot;
	int has_size;
	int has_color;
	int has_brickcolor;
	int has_anchored;
	int has_can_collide;
	int has_cast_shadow;
	int has_can_touch;
	int has_can_query;
	int has_locked;
	int has_massless;
	int has_transparency;
	int has_reflectance;
	int has_material;
	int has_material_variant;
	int has_shape;
	int has_top_surface;
	int has_bottom_surface;
	int has_front_surface;
	int has_back_surface;
	int has_left_surface;
	int has_right_surface;
} tracked_inst;

static hw_luau_vm *g_vm = NULL;
static hw_luau_val g_orig_inst_index;
static hw_luau_val g_orig_inst_newindex;
static hw_luau_val g_orig_instance_new;
static int64_t g_next_id = 1;
static int g_in_sync = 0;
static int g_in_exec = 0;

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
	if (g_out_len >= STUDIO_LUAU_MAX_OUTPUT) return;
	if (g_out_len == g_out_cap) {
		size_t ncap = g_out_cap ? g_out_cap * 2 : 32;
		if (ncap > STUDIO_LUAU_MAX_OUTPUT) ncap = STUDIO_LUAU_MAX_OUTPUT;
		if (ncap > SIZE_MAX / sizeof(*g_out)) return;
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
	free(m->material_variant);
	free(m->shape);
	free(m->top_surface);
	free(m->bottom_surface);
	free(m->front_surface);
	free(m->back_surface);
	free(m->left_surface);
	free(m->right_surface);
	memset(m, 0, sizeof(*m));
}

static void clear_muts(void) {
	for (size_t i = 0; i < g_muts_len; i++) {
		free_mut(&g_muts[i]);
	}
	g_muts_len = 0;
}

static studio_mut *push_mut(int op) {
	if (g_muts_len >= STUDIO_LUAU_MAX_MUTS) return NULL;
	if (g_muts_len == g_muts_cap) {
		size_t ncap = g_muts_cap ? g_muts_cap * 2 : 32;
		if (ncap > STUDIO_LUAU_MAX_MUTS) ncap = STUDIO_LUAU_MAX_MUTS;
		if (ncap > SIZE_MAX / sizeof(*g_muts)) return NULL;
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
	if (g_adorn_len >= STUDIO_LUAU_MAX_ADORNMENTS) return;
	if (g_adorn_len == g_adorn_cap) {
		size_t ncap = g_adorn_cap ? g_adorn_cap * 2 : 16;
		if (ncap > STUDIO_LUAU_MAX_ADORNMENTS) ncap = STUDIO_LUAU_MAX_ADORNMENTS;
		if (ncap > SIZE_MAX / sizeof(*g_adornments)) return;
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

static int val_to_cframe_pos(hw_luau_val v, double out[3]);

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
		sb_append_json_num(sb, v.as.n, 1);
		break;
	case HW_LUAU_STR:
		if (v.as.s) {
			sb_append_json_str_n(sb, hw_luau_str_data(v.as.s), hw_luau_str_len(v.as.s));
		} else {
			sb_append(sb, "\"\"");
		}
		break;
	case HW_LUAU_TABLE: {
		const char *tname = NULL;
		if (get_type_name(v, &tname)) {
			if (strcmp(tname, "Vector3") == 0) {
				double vec[3] = {tbl_num(v.as.t, "X", 0.0), tbl_num(v.as.t, "Y", 0.0),
				                 tbl_num(v.as.t, "Z", 0.0)};
				sb_append_json_vec3(sb, vec);
				return;
			}
			if (strcmp(tname, "Vector2") == 0) {
				sb_append_char(sb, '[');
				sb_append_json_num(sb, tbl_num(v.as.t, "X", 0.0), 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, tbl_num(v.as.t, "Y", 0.0), 0);
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "Color3") == 0) {
				double col[3] = {tbl_num(v.as.t, "R", 0.0), tbl_num(v.as.t, "G", 0.0),
				                 tbl_num(v.as.t, "B", 0.0)};
				sb_append_json_vec3(sb, col);
				return;
			}
			if (strcmp(tname, "EnumItem") == 0) {
				sb_append_tbl_str_json(sb, v.as.t, "Name", "");
				return;
			}
			if (strcmp(tname, "BrickColor") == 0) {
				sb_append_tbl_str_json(sb, v.as.t, "Name", "Medium stone grey");
				return;
			}
			if (strcmp(tname, "CFrame") == 0) {
				double pos[3] = {tbl_num(v.as.t, "X", 0.0), tbl_num(v.as.t, "Y", 0.0),
				                 tbl_num(v.as.t, "Z", 0.0)};
				sb_append_json_vec3(sb, pos);
				return;
			}
			if (strcmp(tname, "UDim") == 0) {
				sb_append_char(sb, '[');
				sb_append_json_num(sb, tbl_num(v.as.t, "Scale", 0.0), 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, tbl_num(v.as.t, "Offset", 0.0), 0);
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "UDim2") == 0) {
				hw_luau_val ux = hw_luau_table_get_str(v.as.t, "X");
				hw_luau_val uy = hw_luau_table_get_str(v.as.t, "Y");
				double xs = (ux.type == HW_LUAU_TABLE && ux.as.t) ? tbl_num(ux.as.t, "Scale", 0.0) : 0.0;
				double xo = (ux.type == HW_LUAU_TABLE && ux.as.t) ? tbl_num(ux.as.t, "Offset", 0.0) : 0.0;
				double ys = (uy.type == HW_LUAU_TABLE && uy.as.t) ? tbl_num(uy.as.t, "Scale", 0.0) : 0.0;
				double yo = (uy.type == HW_LUAU_TABLE && uy.as.t) ? tbl_num(uy.as.t, "Offset", 0.0) : 0.0;
				sb_append_char(sb, '[');
				sb_append_json_num(sb, xs, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, xo, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, ys, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, yo, 0);
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "NumberRange") == 0) {
				sb_append_char(sb, '[');
				sb_append_json_num(sb, tbl_num(v.as.t, "Min", 0.0), 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, tbl_num(v.as.t, "Max", 0.0), 0);
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "NumberSequence") == 0 || strcmp(tname, "ColorSequence") == 0) {
				hw_luau_val kps = hw_luau_table_get_str(v.as.t, "Keypoints");
				sb_append_char(sb, '[');
				if (kps.type == HW_LUAU_TABLE && kps.as.t) {
					size_t n = hw_luau_table_len(kps.as.t);
					if (n > STUDIO_LUAU_MAX_JSON_ITEMS) n = STUDIO_LUAU_MAX_JSON_ITEMS;
					for (size_t i = 1; i <= n; i++) {
						hw_luau_val kp = hw_luau_table_get_idx(kps.as.t, (int64_t)i);
						if (i > 1) sb_append_char(sb, ',');
						if (kp.type == HW_LUAU_TABLE && kp.as.t) {
							sb_append(sb, "{\"time\":");
							sb_append_json_num(sb, tbl_num(kp.as.t, "Time", 0.0), 0);
							sb_append(sb, ",\"value\":");
							if (strcmp(tname, "ColorSequence") == 0) {
								hw_luau_val cv = hw_luau_table_get_str(kp.as.t, "Value");
								double rgb[3] = {0, 0, 0};
								(void)val_to_color3(cv, rgb);
								sb_append_json_vec3(sb, rgb);
							} else {
								sb_append_json_num(sb, tbl_num(kp.as.t, "Value", 0.0), 0);
								sb_append(sb, ",\"envelope\":");
								sb_append_json_num(sb, tbl_num(kp.as.t, "Envelope", 0.0), 0);
							}
							sb_append_char(sb, '}');
						} else {
							sb_append(sb, "null");
						}
					}
				}
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "Rect") == 0) {
				hw_luau_val mn = hw_luau_table_get_str(v.as.t, "Min");
				hw_luau_val mx = hw_luau_table_get_str(v.as.t, "Max");
				double x0 = (mn.type == HW_LUAU_TABLE && mn.as.t) ? tbl_num(mn.as.t, "X", 0.0) : 0.0;
				double y0 = (mn.type == HW_LUAU_TABLE && mn.as.t) ? tbl_num(mn.as.t, "Y", 0.0) : 0.0;
				double x1 = (mx.type == HW_LUAU_TABLE && mx.as.t) ? tbl_num(mx.as.t, "X", 0.0) : 0.0;
				double y1 = (mx.type == HW_LUAU_TABLE && mx.as.t) ? tbl_num(mx.as.t, "Y", 0.0) : 0.0;
				sb_append_char(sb, '[');
				sb_append_json_num(sb, x0, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, y0, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, x1, 0);
				sb_append_char(sb, ',');
				sb_append_json_num(sb, y1, 0);
				sb_append_char(sb, ']');
				return;
			}
			if (strcmp(tname, "Ray") == 0) {
				double o[3] = {0, 0, 0}, d[3] = {0, 0, 0};
				(void)val_to_vec3(hw_luau_table_get_str(v.as.t, "Origin"), o);
				(void)val_to_vec3(hw_luau_table_get_str(v.as.t, "Direction"), d);
				sb_append(sb, "{\"origin\":");
				sb_append_json_vec3(sb, o);
				sb_append(sb, ",\"direction\":");
				sb_append_json_vec3(sb, d);
				sb_append_char(sb, '}');
				return;
			}
			if (strcmp(tname, "Region3") == 0) {
				double c[3] = {0, 0, 0}, s[3] = {0, 0, 0};
				(void)val_to_cframe_pos(hw_luau_table_get_str(v.as.t, "CFrame"), c);
				(void)val_to_vec3(hw_luau_table_get_str(v.as.t, "Size"), s);
				sb_append(sb, "{\"cframe\":");
				sb_append_json_vec3(sb, c);
				sb_append(sb, ",\"size\":");
				sb_append_json_vec3(sb, s);
				sb_append_char(sb, '}');
				return;
			}
			if (strcmp(tname, "Instance") == 0) {
				int64_t id = peek_id(v.as.t);
				sb_appendf(sb, "{\"id\":%lld,\"name\":", (long long)id);
				sb_append_tbl_str_json(sb, v.as.t, "Name", "");
				sb_append_char(sb, '}');
				return;
			}
		}
		size_t arr_len = hw_luau_table_len(v.as.t);
		if (arr_len > 0) {
			if (arr_len > STUDIO_LUAU_MAX_JSON_ITEMS) arr_len = STUDIO_LUAU_MAX_JSON_ITEMS;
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
		size_t emitted = 0;
		while (hw_luau_table_next(vm, v.as.t, &cursor, &ok, &ov) && emitted < STUDIO_LUAU_MAX_JSON_ITEMS) {
			if (ok.type != HW_LUAU_STR || !ok.as.s) continue;
			if (!first) sb_append_char(sb, ',');
			first = 0;
			emitted++;
			sb_append_json_str_n(sb, hw_luau_str_data(ok.as.s), hw_luau_str_len(ok.as.s));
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

static int is_basepart_class(const char *cls) {
	if (!cls) return 0;
	return strcmp(cls, "Part") == 0 || strcmp(cls, "MeshPart") == 0 || strcmp(cls, "WedgePart") == 0 ||
	       strcmp(cls, "CornerWedgePart") == 0 || strcmp(cls, "TrussPart") == 0 ||
	       strcmp(cls, "SpawnLocation") == 0 || strcmp(cls, "Seat") == 0 || strcmp(cls, "VehicleSeat") == 0 ||
	       strcmp(cls, "UnionOperation") == 0 || strcmp(cls, "NegateOperation") == 0 ||
	       strcmp(cls, "IntersectOperation") == 0 || strcmp(cls, "BasePart") == 0;
}

static hw_luau_val make_str_val(hw_luau_vm *vm, const char *s) {
	hw_luau_str *hs = hw_luau_str_from_cstr(vm, s ? s : "");
	return hs ? hw_luau_str_val(hs) : hw_luau_nil();
}

static hw_luau_val make_vec3_like(hw_luau_vm *vm, hw_luau_table *part, double x, double y, double z) {
	hw_luau_table *t = hw_luau_table_new(vm);
	if (!t) return hw_luau_nil();
	hw_luau_table_set_str(vm, t, "X", hw_luau_num(x));
	hw_luau_table_set_str(vm, t, "Y", hw_luau_num(y));
	hw_luau_table_set_str(vm, t, "Z", hw_luau_num(z));
	if (part) {
		hw_luau_val pos = hw_luau_table_get_str(part, "Position");
		if (pos.type == HW_LUAU_TABLE && pos.as.t) {
			hw_luau_table *mt = hw_luau_table_get_metatable(pos.as.t);
			if (mt) hw_luau_table_set_metatable(t, mt);
		}
	}
	return hw_luau_table_val(t);
}

static void init_basepart_defaults(hw_luau_vm *vm, hw_luau_table *t, const char *cls) {
	if (!vm || !t || !is_basepart_class(cls)) return;
	if (hw_luau_table_get_str(t, "Orientation").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Orientation", make_vec3_like(vm, t, 0.0, 0.0, 0.0));
	if (hw_luau_table_get_str(t, "PivotOffset").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "PivotOffset", make_vec3_like(vm, t, 0.0, 0.0, 0.0));
	if (hw_luau_table_get_str(t, "Material").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Material", make_str_val(vm, "Plastic"));
	if (hw_luau_table_get_str(t, "MaterialVariant").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "MaterialVariant", make_str_val(vm, ""));
	if (hw_luau_table_get_str(t, "Shape").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Shape", make_str_val(vm, "Block"));
	if (hw_luau_table_get_str(t, "TopSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "TopSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "BottomSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "BottomSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "FrontSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "FrontSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "BackSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "BackSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "LeftSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "LeftSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "RightSurface").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "RightSurface", make_str_val(vm, "Smooth"));
	if (hw_luau_table_get_str(t, "CastShadow").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "CastShadow", hw_luau_bool(1));
	if (hw_luau_table_get_str(t, "CanTouch").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "CanTouch", hw_luau_bool(1));
	if (hw_luau_table_get_str(t, "CanQuery").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "CanQuery", hw_luau_bool(1));
	if (hw_luau_table_get_str(t, "Locked").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Locked", hw_luau_bool(0));
	if (hw_luau_table_get_str(t, "Massless").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Massless", hw_luau_bool(0));
	if (hw_luau_table_get_str(t, "Archivable").type == HW_LUAU_NIL)
		hw_luau_table_set_str(vm, t, "Archivable", hw_luau_bool(1));
}

static int record_prop_on_mut(hw_luau_vm *vm, studio_mut *m, const char *prop, hw_luau_val val) {
	const char *es = NULL;
	(void)vm;
	if (strcmp(prop, "Name") == 0 && val.type == HW_LUAU_STR && val.as.s) {
		free(m->name);
		m->name = dup_str(hw_luau_str_data(val.as.s));
		return 1;
	} else if (strcmp(prop, "Position") == 0) {
		if (val_to_vec3(val, m->pos)) m->has_pos = 1;
		return 1;
	} else if (strcmp(prop, "Orientation") == 0) {
		if (val_to_vec3(val, m->rot)) m->has_rot = 1;
		return 1;
	} else if (strcmp(prop, "PivotOffset") == 0) {
		if (val_to_vec3(val, m->pivot_off)) m->has_pivot_off = 1;
		return 1;
	} else if (strcmp(prop, "Size") == 0) {
		if (val_to_vec3(val, m->size)) m->has_size = 1;
		return 1;
	} else if (strcmp(prop, "Color") == 0) {
		if (val_to_color3(val, m->color)) m->has_color = 1;
		return 1;
	} else if (strcmp(prop, "Anchored") == 0 && val.type == HW_LUAU_BOOL) {
		m->anchored = val.as.b ? 1 : 0;
		m->has_anchored = 1;
		return 1;
	} else if (strcmp(prop, "CanCollide") == 0 && val.type == HW_LUAU_BOOL) {
		m->can_collide = val.as.b ? 1 : 0;
		m->has_can_collide = 1;
		return 1;
	} else if (strcmp(prop, "CastShadow") == 0 && val.type == HW_LUAU_BOOL) {
		m->cast_shadow = val.as.b ? 1 : 0;
		m->has_cast_shadow = 1;
		return 1;
	} else if (strcmp(prop, "CanTouch") == 0 && val.type == HW_LUAU_BOOL) {
		m->can_touch = val.as.b ? 1 : 0;
		m->has_can_touch = 1;
		return 1;
	} else if (strcmp(prop, "CanQuery") == 0 && val.type == HW_LUAU_BOOL) {
		m->can_query = val.as.b ? 1 : 0;
		m->has_can_query = 1;
		return 1;
	} else if (strcmp(prop, "Locked") == 0 && val.type == HW_LUAU_BOOL) {
		m->locked = val.as.b ? 1 : 0;
		m->has_locked = 1;
		return 1;
	} else if (strcmp(prop, "Massless") == 0 && val.type == HW_LUAU_BOOL) {
		m->massless = val.as.b ? 1 : 0;
		m->has_massless = 1;
		return 1;
	} else if (strcmp(prop, "Transparency") == 0 && val.type == HW_LUAU_NUM) {
		m->transparency = val.as.n;
		m->has_transparency = 1;
		return 1;
	} else if (strcmp(prop, "Reflectance") == 0 && val.type == HW_LUAU_NUM) {
		m->reflectance = val.as.n;
		m->has_reflectance = 1;
		return 1;
	} else if (strcmp(prop, "Material") == 0 && read_enum_or_str(val, &es)) {
		free(m->material);
		m->material = dup_str(es);
		m->has_material = 1;
		return 1;
	} else if (strcmp(prop, "MaterialVariant") == 0 && val.type == HW_LUAU_STR && val.as.s) {
		free(m->material_variant);
		m->material_variant = dup_str(hw_luau_str_data(val.as.s));
		m->has_material_variant = 1;
		return 1;
	} else if (strcmp(prop, "Shape") == 0 && read_enum_or_str(val, &es)) {
		free(m->shape);
		m->shape = dup_str(es);
		m->has_shape = 1;
		return 1;
	} else if (strcmp(prop, "TopSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->top_surface);
		m->top_surface = dup_str(es);
		m->has_top_surface = 1;
		return 1;
	} else if (strcmp(prop, "BottomSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->bottom_surface);
		m->bottom_surface = dup_str(es);
		m->has_bottom_surface = 1;
		return 1;
	} else if (strcmp(prop, "FrontSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->front_surface);
		m->front_surface = dup_str(es);
		m->has_front_surface = 1;
		return 1;
	} else if (strcmp(prop, "BackSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->back_surface);
		m->back_surface = dup_str(es);
		m->has_back_surface = 1;
		return 1;
	} else if (strcmp(prop, "LeftSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->left_surface);
		m->left_surface = dup_str(es);
		m->has_left_surface = 1;
		return 1;
	} else if (strcmp(prop, "RightSurface") == 0 && read_enum_or_str(val, &es)) {
		free(m->right_surface);
		m->right_surface = dup_str(es);
		m->has_right_surface = 1;
		return 1;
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
		return 1;
	}
	return 0;
}

static int is_tracked_prop(const char *prop) {
	return strcmp(prop, "Name") == 0 || strcmp(prop, "Position") == 0 || strcmp(prop, "Orientation") == 0 ||
	       strcmp(prop, "PivotOffset") == 0 || strcmp(prop, "Size") == 0 || strcmp(prop, "Color") == 0 ||
	       strcmp(prop, "Anchored") == 0 || strcmp(prop, "CanCollide") == 0 || strcmp(prop, "CastShadow") == 0 ||
	       strcmp(prop, "CanTouch") == 0 || strcmp(prop, "CanQuery") == 0 ||
	       strcmp(prop, "Locked") == 0 || strcmp(prop, "Massless") == 0 || strcmp(prop, "Transparency") == 0 ||
	       strcmp(prop, "Reflectance") == 0 || strcmp(prop, "Material") == 0 ||
	       strcmp(prop, "MaterialVariant") == 0 || strcmp(prop, "Shape") == 0 ||
	       strcmp(prop, "TopSurface") == 0 || strcmp(prop, "BottomSurface") == 0 ||
	       strcmp(prop, "FrontSurface") == 0 || strcmp(prop, "BackSurface") == 0 ||
	       strcmp(prop, "LeftSurface") == 0 || strcmp(prop, "RightSurface") == 0 ||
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

static void free_tracked_strings(tracked_inst *ti) {
	free(ti->class_name);
	free(ti->name);
	free(ti->parent_name);
	free(ti->brickcolor_name);
	free(ti->material);
	free(ti->material_variant);
	free(ti->shape);
	free(ti->top_surface);
	free(ti->bottom_surface);
	free(ti->front_surface);
	free(ti->back_surface);
	free(ti->left_surface);
	free(ti->right_surface);
}

static tracked_inst *track_inst(int64_t id, hw_luau_table *tbl, int created_in_exec) {
	tracked_inst *ti = find_tracked(id);
	if (ti) {
		ti->tbl = tbl;
		if (created_in_exec) ti->created_in_exec = 1;
		ti->deleted = 0;
		return ti;
	}
	if (g_tracked_len >= 1024u) {
		for (size_t i = 0; i < g_tracked_len; i++) {
			if (g_tracked[i].deleted) {
				free_tracked_strings(&g_tracked[i]);
				ti = &g_tracked[i];
				memset(ti, 0, sizeof(*ti));
				ti->id = id;
				ti->tbl = tbl;
				ti->created_in_exec = created_in_exec;
				return ti;
			}
		}
	}
	if (g_tracked_len == g_tracked_cap) {
		size_t ncap = g_tracked_cap ? g_tracked_cap * 2 : 64;
		if (ncap > SIZE_MAX / sizeof(*g_tracked)) return NULL;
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

static int val_to_cframe_pos(hw_luau_val v, double out[3]) {
	const char *tname = NULL;
	if (get_type_name(v, &tname) && strcmp(tname, "CFrame") == 0) {
		out[0] = tbl_num(v.as.t, "X", 0.0);
		out[1] = tbl_num(v.as.t, "Y", 0.0);
		out[2] = tbl_num(v.as.t, "Z", 0.0);
		return 1;
	}
	return 0;
}

static int val_to_cframe_rot_deg(hw_luau_val v, double out[3]) {
	const char *tname = NULL;
	if (get_type_name(v, &tname) && strcmp(tname, "CFrame") == 0) {
		const double rad2deg = 180.0 / 3.14159265358979323846;
		out[0] = tbl_num(v.as.t, "_rx", 0.0) * rad2deg;
		out[1] = tbl_num(v.as.t, "_ry", 0.0) * rad2deg;
		out[2] = tbl_num(v.as.t, "_rz", 0.0) * rad2deg;
		return 1;
	}
	return 0;
}

static int val_to_brickcolor(hw_luau_val v, const char **out_name, double out_rgb[3]) {
	const char *tname = NULL;
	if (get_type_name(v, &tname) && strcmp(tname, "BrickColor") == 0) {
		*out_name = tbl_str(v.as.t, "Name", "");
		hw_luau_val col = hw_luau_table_get_str(v.as.t, "Color");
		if (val_to_color3(col, out_rgb)) return 1;
		out_rgb[0] = tbl_num(v.as.t, "r", 0.639);
		out_rgb[1] = tbl_num(v.as.t, "g", 0.635);
		out_rgb[2] = tbl_num(v.as.t, "b", 0.647);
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
	ti->has_rot = val_to_vec3(hw_luau_table_get_str(t, "Orientation"), ti->rot);
	ti->has_pivot_off = val_to_vec3(hw_luau_table_get_str(t, "PivotOffset"), ti->pivot_off);
	ti->has_cframe_pos = val_to_cframe_pos(hw_luau_table_get_str(t, "CFrame"), ti->cframe_pos);
	ti->has_cframe_rot = val_to_cframe_rot_deg(hw_luau_table_get_str(t, "CFrame"), ti->cframe_rot);
	ti->has_size = val_to_vec3(hw_luau_table_get_str(t, "Size"), ti->size);
	ti->has_color = val_to_color3(hw_luau_table_get_str(t, "Color"), ti->color);
	const char *bcn = NULL;
	double bc_rgb[3];
	free(ti->brickcolor_name);
	ti->brickcolor_name = NULL;
	ti->has_brickcolor = val_to_brickcolor(hw_luau_table_get_str(t, "BrickColor"), &bcn, bc_rgb);
	if (ti->has_brickcolor) ti->brickcolor_name = dup_str(bcn);
	hw_luau_val v;
	v = hw_luau_table_get_str(t, "Anchored");
	ti->has_anchored = (v.type == HW_LUAU_BOOL);
	if (ti->has_anchored) ti->anchored = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "CanCollide");
	ti->has_can_collide = (v.type == HW_LUAU_BOOL);
	if (ti->has_can_collide) ti->can_collide = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "CastShadow");
	ti->has_cast_shadow = (v.type == HW_LUAU_BOOL);
	if (ti->has_cast_shadow) ti->cast_shadow = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "CanTouch");
	ti->has_can_touch = (v.type == HW_LUAU_BOOL);
	if (ti->has_can_touch) ti->can_touch = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "CanQuery");
	ti->has_can_query = (v.type == HW_LUAU_BOOL);
	if (ti->has_can_query) ti->can_query = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "Locked");
	ti->has_locked = (v.type == HW_LUAU_BOOL);
	if (ti->has_locked) ti->locked = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "Massless");
	ti->has_massless = (v.type == HW_LUAU_BOOL);
	if (ti->has_massless) ti->massless = v.as.b ? 1 : 0;
	v = hw_luau_table_get_str(t, "Transparency");
	ti->has_transparency = (v.type == HW_LUAU_NUM);
	if (ti->has_transparency) ti->transparency = v.as.n;
	v = hw_luau_table_get_str(t, "Reflectance");
	ti->has_reflectance = (v.type == HW_LUAU_NUM);
	if (ti->has_reflectance) ti->reflectance = v.as.n;
	const char *es = NULL;
	free(ti->material);
	ti->material = NULL;
	ti->has_material = read_enum_or_str(hw_luau_table_get_str(t, "Material"), &es);
	if (ti->has_material) ti->material = dup_str(es);
	free(ti->material_variant);
	ti->material_variant = NULL;
	v = hw_luau_table_get_str(t, "MaterialVariant");
	ti->has_material_variant = (v.type == HW_LUAU_STR && v.as.s != NULL);
	if (ti->has_material_variant) ti->material_variant = dup_str(hw_luau_str_data(v.as.s));
	free(ti->shape);
	ti->shape = NULL;
	ti->has_shape = read_enum_or_str(hw_luau_table_get_str(t, "Shape"), &es);
	if (ti->has_shape) ti->shape = dup_str(es);
	free(ti->top_surface);
	ti->top_surface = NULL;
	ti->has_top_surface = read_enum_or_str(hw_luau_table_get_str(t, "TopSurface"), &es);
	if (ti->has_top_surface) ti->top_surface = dup_str(es);
	free(ti->bottom_surface);
	ti->bottom_surface = NULL;
	ti->has_bottom_surface = read_enum_or_str(hw_luau_table_get_str(t, "BottomSurface"), &es);
	if (ti->has_bottom_surface) ti->bottom_surface = dup_str(es);
	free(ti->front_surface);
	ti->front_surface = NULL;
	ti->has_front_surface = read_enum_or_str(hw_luau_table_get_str(t, "FrontSurface"), &es);
	if (ti->has_front_surface) ti->front_surface = dup_str(es);
	free(ti->back_surface);
	ti->back_surface = NULL;
	ti->has_back_surface = read_enum_or_str(hw_luau_table_get_str(t, "BackSurface"), &es);
	if (ti->has_back_surface) ti->back_surface = dup_str(es);
	free(ti->left_surface);
	ti->left_surface = NULL;
	ti->has_left_surface = read_enum_or_str(hw_luau_table_get_str(t, "LeftSurface"), &es);
	if (ti->has_left_surface) ti->left_surface = dup_str(es);
	free(ti->right_surface);
	ti->right_surface = NULL;
	ti->has_right_surface = read_enum_or_str(hw_luau_table_get_str(t, "RightSurface"), &es);
	if (ti->has_right_surface) ti->right_surface = dup_str(es);
}

static void copy_tracked_to_create_mut(const tracked_inst *ti, studio_mut *m) {
	if (!ti || !m) return;
	m->id = ti->id;
	m->parent_id = ti->parent_id;
	free(m->class_name);
	m->class_name = dup_str(ti->class_name ? ti->class_name : "Part");
	free(m->name);
	m->name = dup_str(ti->name ? ti->name : m->class_name);
	free(m->parent_name);
	m->parent_name = dup_str(ti->parent_name ? ti->parent_name : "");
	if (ti->has_pos) {
		memcpy(m->pos, ti->pos, sizeof(m->pos));
		m->has_pos = 1;
	}
	if (ti->has_rot) {
		memcpy(m->rot, ti->rot, sizeof(m->rot));
		m->has_rot = 1;
	}
	if (ti->has_pivot_off) {
		memcpy(m->pivot_off, ti->pivot_off, sizeof(m->pivot_off));
		m->has_pivot_off = 1;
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
	if (ti->has_cast_shadow) {
		m->cast_shadow = ti->cast_shadow;
		m->has_cast_shadow = 1;
	}
	if (ti->has_can_touch) {
		m->can_touch = ti->can_touch;
		m->has_can_touch = 1;
	}
	if (ti->has_can_query) {
		m->can_query = ti->can_query;
		m->has_can_query = 1;
	}
	if (ti->has_locked) {
		m->locked = ti->locked;
		m->has_locked = 1;
	}
	if (ti->has_massless) {
		m->massless = ti->massless;
		m->has_massless = 1;
	}
	if (ti->has_transparency) {
		m->transparency = ti->transparency;
		m->has_transparency = 1;
	}
	if (ti->has_reflectance) {
		m->reflectance = ti->reflectance;
		m->has_reflectance = 1;
	}
	if (ti->has_material) {
		free(m->material);
		m->material = dup_str(ti->material);
		m->has_material = 1;
	}
	if (ti->has_material_variant) {
		free(m->material_variant);
		m->material_variant = dup_str(ti->material_variant);
		m->has_material_variant = 1;
	}
	if (ti->has_shape) {
		free(m->shape);
		m->shape = dup_str(ti->shape);
		m->has_shape = 1;
	}
	if (ti->has_top_surface) {
		free(m->top_surface);
		m->top_surface = dup_str(ti->top_surface);
		m->has_top_surface = 1;
	}
	if (ti->has_bottom_surface) {
		free(m->bottom_surface);
		m->bottom_surface = dup_str(ti->bottom_surface);
		m->has_bottom_surface = 1;
	}
	if (ti->has_front_surface) {
		free(m->front_surface);
		m->front_surface = dup_str(ti->front_surface);
		m->has_front_surface = 1;
	}
	if (ti->has_back_surface) {
		free(m->back_surface);
		m->back_surface = dup_str(ti->back_surface);
		m->has_back_surface = 1;
	}
	if (ti->has_left_surface) {
		free(m->left_surface);
		m->left_surface = dup_str(ti->left_surface);
		m->has_left_surface = 1;
	}
	if (ti->has_right_surface) {
		free(m->right_surface);
		m->right_surface = dup_str(ti->right_surface);
		m->has_right_surface = 1;
	}
}

static void emit_set_mut(int64_t id, const char *name, const char *prop, const char *val_json) {
	studio_mut *sm = push_mut(1);
	if (!sm) return;
	sm->id = id;
	sm->name = dup_str(name ? name : "");
	sm->prop = dup_str(prop ? prop : "");
	sm->value_json = dup_str(val_json ? val_json : "null");
}

static void emit_set_str_mut(int64_t id, const char *name, const char *prop, const char *val_str) {
	strbuf sb;
	sb_init(&sb);
	sb_append_json_str(&sb, val_str ? val_str : "");
	emit_set_mut(id, name, prop, sb.data ? sb.data : "\"\"");
	sb_free(&sb);
}

static void emit_set_vec3_mut(int64_t id, const char *name, const char *prop, const double v[3]) {
	strbuf sb;
	sb_init(&sb);
	sb_append_json_vec3(&sb, v);
	emit_set_mut(id, name, prop, sb.data ? sb.data : "[0,0,0]");
	sb_free(&sb);
}

static void emit_set_num_mut(int64_t id, const char *name, const char *prop, double v) {
	strbuf sb;
	sb_init(&sb);
	sb_append_json_num(&sb, v, 0);
	emit_set_mut(id, name, prop, sb.data ? sb.data : "0");
	sb_free(&sb);
}

static int vec3_differs(const double a[3], const double b[3]) {
	return a[0] != b[0] || a[1] != b[1] || a[2] != b[2];
}

static void flush_tracked_mutations(hw_luau_vm *vm) {
	for (size_t i = 0; i < g_tracked_len; i++) {
		tracked_inst *ti = &g_tracked[i];
		if (!ti->tbl || ti->deleted) continue;
		if (ti->created_in_exec) {
			hw_luau_table *t = ti->tbl;
			double cur_pos[3], cur_cf[3];
			if (val_to_vec3(hw_luau_table_get_str(t, "Position"), cur_pos) &&
			    val_to_cframe_pos(hw_luau_table_get_str(t, "CFrame"), cur_cf)) {
				if (ti->has_pos && !vec3_differs(cur_pos, ti->pos) &&
				    (!ti->has_cframe_pos || vec3_differs(cur_cf, ti->cframe_pos))) {
					(void)hw_luau_roblox_set_part_pos(vm, hw_luau_table_val(t), cur_cf[0],
					                                  cur_cf[1], cur_cf[2]);
				} else if (ti->has_pos && vec3_differs(cur_pos, ti->pos) &&
				           (!ti->has_cframe_pos || !vec3_differs(cur_cf, ti->cframe_pos))) {
					hw_luau_val cfv = hw_luau_table_get_str(t, "CFrame");
					if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
						hw_luau_table_set_str(vm, cfv.as.t, "X", hw_luau_num(cur_pos[0]));
						hw_luau_table_set_str(vm, cfv.as.t, "Y", hw_luau_num(cur_pos[1]));
						hw_luau_table_set_str(vm, cfv.as.t, "Z", hw_luau_num(cur_pos[2]));
					}
				}
			}
			double cur_rot[3], cur_cf_rot[3];
			if (val_to_vec3(hw_luau_table_get_str(t, "Orientation"), cur_rot) &&
			    val_to_cframe_rot_deg(hw_luau_table_get_str(t, "CFrame"), cur_cf_rot)) {
				if (ti->has_rot && !vec3_differs(cur_rot, ti->rot) &&
				    (!ti->has_cframe_rot || vec3_differs(cur_cf_rot, ti->cframe_rot))) {
					hw_luau_table_set_str(
					    vm, t, "Orientation",
					    make_vec3_like(vm, t, cur_cf_rot[0], cur_cf_rot[1], cur_cf_rot[2]));
				} else if (ti->has_rot && vec3_differs(cur_rot, ti->rot) &&
				           (!ti->has_cframe_rot || !vec3_differs(cur_cf_rot, ti->cframe_rot))) {
					const double deg2rad = 3.14159265358979323846 / 180.0;
					hw_luau_val cfv = hw_luau_table_get_str(t, "CFrame");
					if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
						hw_luau_table_set_str(vm, cfv.as.t, "_rx",
						                      hw_luau_num(cur_rot[0] * deg2rad));
						hw_luau_table_set_str(vm, cfv.as.t, "_ry",
						                      hw_luau_num(cur_rot[1] * deg2rad));
						hw_luau_table_set_str(vm, cfv.as.t, "_rz",
						                      hw_luau_num(cur_rot[2] * deg2rad));
					}
				}
			}
			const char *bcn = NULL;
			double bc_rgb[3], cur_col[3];
			if (val_to_color3(hw_luau_table_get_str(t, "Color"), cur_col) &&
			    val_to_brickcolor(hw_luau_table_get_str(t, "BrickColor"), &bcn, bc_rgb) && ti->has_color &&
			    !vec3_differs(cur_col, ti->color) &&
			    (!ti->has_brickcolor || strcmp(bcn, ti->brickcolor_name ? ti->brickcolor_name : "") != 0)) {
				hw_luau_val bc_val = hw_luau_table_get_str(t, "BrickColor");
				if (bc_val.type == HW_LUAU_TABLE && bc_val.as.t) {
					hw_luau_val bc_col = hw_luau_table_get_str(bc_val.as.t, "Color");
					if (bc_col.type == HW_LUAU_TABLE && bc_col.as.t) {
						hw_luau_table_set_str(vm, t, "Color", bc_col);
					}
				}
			}
			snapshot_tracked(vm, ti);
			ti->created_in_exec = 0;
			studio_mut *m = find_create_mut(ti->id);
			if (!m) m = push_mut(0);
			if (m) copy_tracked_to_create_mut(ti, m);
			continue;
		}
		/* Existing tracked instance: diff live fields against last snapshot. */
		hw_luau_table *t = ti->tbl;
		const char *cur_name = tbl_str(t, "Name", "");
		if (!ti->name || strcmp(cur_name, ti->name) != 0) {
			emit_set_str_mut(ti->id, cur_name, "Name", cur_name);
		}
		double cur_pos[3], cur_cf[3];
		int pos_changed = val_to_vec3(hw_luau_table_get_str(t, "Position"), cur_pos) &&
		                  (!ti->has_pos || vec3_differs(cur_pos, ti->pos));
		int cf_changed = val_to_cframe_pos(hw_luau_table_get_str(t, "CFrame"), cur_cf) &&
		                 (!ti->has_cframe_pos || vec3_differs(cur_cf, ti->cframe_pos));
		if (pos_changed) {
			emit_set_vec3_mut(ti->id, cur_name, "Position", cur_pos);
			if (!cf_changed) {
				hw_luau_val cfv = hw_luau_table_get_str(t, "CFrame");
				if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
					hw_luau_table_set_str(vm, cfv.as.t, "X", hw_luau_num(cur_pos[0]));
					hw_luau_table_set_str(vm, cfv.as.t, "Y", hw_luau_num(cur_pos[1]));
					hw_luau_table_set_str(vm, cfv.as.t, "Z", hw_luau_num(cur_pos[2]));
				}
			}
		} else if (cf_changed) {
			(void)hw_luau_roblox_set_part_pos(vm, hw_luau_table_val(t), cur_cf[0], cur_cf[1], cur_cf[2]);
			emit_set_vec3_mut(ti->id, cur_name, "Position", cur_cf);
		}
		double cur_rot[3], cur_cf_rot[3];
		int rot_changed = val_to_vec3(hw_luau_table_get_str(t, "Orientation"), cur_rot) &&
		                  (!ti->has_rot || vec3_differs(cur_rot, ti->rot));
		int cf_rot_changed = val_to_cframe_rot_deg(hw_luau_table_get_str(t, "CFrame"), cur_cf_rot) &&
		                     (!ti->has_cframe_rot || vec3_differs(cur_cf_rot, ti->cframe_rot));
		if (rot_changed) {
			emit_set_vec3_mut(ti->id, cur_name, "Orientation", cur_rot);
			if (!cf_rot_changed) {
				const double deg2rad = 3.14159265358979323846 / 180.0;
				hw_luau_val cfv = hw_luau_table_get_str(t, "CFrame");
				if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
					hw_luau_table_set_str(vm, cfv.as.t, "_rx", hw_luau_num(cur_rot[0] * deg2rad));
					hw_luau_table_set_str(vm, cfv.as.t, "_ry", hw_luau_num(cur_rot[1] * deg2rad));
					hw_luau_table_set_str(vm, cfv.as.t, "_rz", hw_luau_num(cur_rot[2] * deg2rad));
				}
			}
		} else if (cf_rot_changed) {
			hw_luau_table_set_str(vm, t, "Orientation",
			                      make_vec3_like(vm, t, cur_cf_rot[0], cur_cf_rot[1], cur_cf_rot[2]));
			emit_set_vec3_mut(ti->id, cur_name, "Orientation", cur_cf_rot);
		}
		double cur_sz[3];
		if (val_to_vec3(hw_luau_table_get_str(t, "Size"), cur_sz) &&
		    (!ti->has_size || vec3_differs(cur_sz, ti->size))) {
			emit_set_vec3_mut(ti->id, cur_name, "Size", cur_sz);
		}
		double cur_piv[3];
		if (val_to_vec3(hw_luau_table_get_str(t, "PivotOffset"), cur_piv) &&
		    (!ti->has_pivot_off || vec3_differs(cur_piv, ti->pivot_off))) {
			emit_set_vec3_mut(ti->id, cur_name, "PivotOffset", cur_piv);
		}
		double cur_col[3], bc_rgb[3];
		const char *bcn = NULL;
		int col_changed = val_to_color3(hw_luau_table_get_str(t, "Color"), cur_col) &&
		                  (!ti->has_color || vec3_differs(cur_col, ti->color));
		int bc_changed = val_to_brickcolor(hw_luau_table_get_str(t, "BrickColor"), &bcn, bc_rgb) &&
		                 (!ti->has_brickcolor || strcmp(bcn, ti->brickcolor_name ? ti->brickcolor_name : "") != 0);
		if (col_changed) {
			emit_set_vec3_mut(ti->id, cur_name, "Color", cur_col);
		} else if (bc_changed) {
			hw_luau_val bc_val = hw_luau_table_get_str(t, "BrickColor");
			if (bc_val.type == HW_LUAU_TABLE && bc_val.as.t) {
				hw_luau_val bc_col = hw_luau_table_get_str(bc_val.as.t, "Color");
				if (bc_col.type == HW_LUAU_TABLE && bc_col.as.t) {
					hw_luau_table_set_str(vm, t, "Color", bc_col);
				}
			}
			emit_set_vec3_mut(ti->id, cur_name, "Color", bc_rgb);
		}
		hw_luau_val v;
		v = hw_luau_table_get_str(t, "Anchored");
		if (v.type == HW_LUAU_BOOL && (!ti->has_anchored || (v.as.b ? 1 : 0) != ti->anchored)) {
			emit_set_mut(ti->id, cur_name, "Anchored", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "CanCollide");
		if (v.type == HW_LUAU_BOOL && (!ti->has_can_collide || (v.as.b ? 1 : 0) != ti->can_collide)) {
			emit_set_mut(ti->id, cur_name, "CanCollide", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "CastShadow");
		if (v.type == HW_LUAU_BOOL && (!ti->has_cast_shadow || (v.as.b ? 1 : 0) != ti->cast_shadow)) {
			emit_set_mut(ti->id, cur_name, "CastShadow", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "CanTouch");
		if (v.type == HW_LUAU_BOOL && (!ti->has_can_touch || (v.as.b ? 1 : 0) != ti->can_touch)) {
			emit_set_mut(ti->id, cur_name, "CanTouch", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "CanQuery");
		if (v.type == HW_LUAU_BOOL && (!ti->has_can_query || (v.as.b ? 1 : 0) != ti->can_query)) {
			emit_set_mut(ti->id, cur_name, "CanQuery", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "Locked");
		if (v.type == HW_LUAU_BOOL && (!ti->has_locked || (v.as.b ? 1 : 0) != ti->locked)) {
			emit_set_mut(ti->id, cur_name, "Locked", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "Massless");
		if (v.type == HW_LUAU_BOOL && (!ti->has_massless || (v.as.b ? 1 : 0) != ti->massless)) {
			emit_set_mut(ti->id, cur_name, "Massless", v.as.b ? "true" : "false");
		}
		v = hw_luau_table_get_str(t, "Transparency");
		if (v.type == HW_LUAU_NUM && (!ti->has_transparency || v.as.n != ti->transparency)) {
			emit_set_num_mut(ti->id, cur_name, "Transparency", v.as.n);
		}
		v = hw_luau_table_get_str(t, "Reflectance");
		if (v.type == HW_LUAU_NUM && (!ti->has_reflectance || v.as.n != ti->reflectance)) {
			emit_set_num_mut(ti->id, cur_name, "Reflectance", v.as.n);
		}
		const char *es = NULL;
		if (read_enum_or_str(hw_luau_table_get_str(t, "Material"), &es) &&
		    (!ti->has_material || strcmp(es, ti->material ? ti->material : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "Material", es);
		}
		v = hw_luau_table_get_str(t, "MaterialVariant");
		if (v.type == HW_LUAU_STR && v.as.s) {
			const char *mv = hw_luau_str_data(v.as.s);
			if (!ti->has_material_variant || strcmp(mv, ti->material_variant ? ti->material_variant : "") != 0) {
				emit_set_str_mut(ti->id, cur_name, "MaterialVariant", mv);
			}
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "Shape"), &es) &&
		    (!ti->has_shape || strcmp(es, ti->shape ? ti->shape : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "Shape", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "TopSurface"), &es) &&
		    (!ti->has_top_surface || strcmp(es, ti->top_surface ? ti->top_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "TopSurface", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "BottomSurface"), &es) &&
		    (!ti->has_bottom_surface || strcmp(es, ti->bottom_surface ? ti->bottom_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "BottomSurface", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "FrontSurface"), &es) &&
		    (!ti->has_front_surface || strcmp(es, ti->front_surface ? ti->front_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "FrontSurface", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "BackSurface"), &es) &&
		    (!ti->has_back_surface || strcmp(es, ti->back_surface ? ti->back_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "BackSurface", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "LeftSurface"), &es) &&
		    (!ti->has_left_surface || strcmp(es, ti->left_surface ? ti->left_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "LeftSurface", es);
		}
		if (read_enum_or_str(hw_luau_table_get_str(t, "RightSurface"), &es) &&
		    (!ti->has_right_surface || strcmp(es, ti->right_surface ? ti->right_surface : "") != 0)) {
			emit_set_str_mut(ti->id, cur_name, "RightSurface", es);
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
	if (out->type == HW_LUAU_TABLE && out->as.t) {
		const char *cls = tbl_str(out->as.t, "ClassName", "Part");
		init_basepart_defaults(vm, out->as.t, cls);
		if (!g_in_sync) {
			int64_t id = get_or_assign_id(vm, out->as.t);
			tracked_inst *ti = track_inst(id, out->as.t, 1);
			if (ti) {
				snapshot_tracked(vm, ti);
				studio_mut *cm = find_create_mut(id);
				if (!cm) cm = push_mut(0);
				if (cm) copy_tracked_to_create_mut(ti, cm);
			}
		}
	}
	return 0;
}

static void sync_linked_part_props(hw_luau_vm *vm, hw_luau_table *inst, const char *prop, hw_luau_val val) {
	const char *tname = NULL;
	if (strcmp(prop, "Position") == 0 && get_type_name(val, &tname) && strcmp(tname, "Vector3") == 0) {
		hw_luau_val cf = hw_luau_table_get_str(inst, "CFrame");
		if (cf.type == HW_LUAU_TABLE && cf.as.t) {
			hw_luau_table_set_str(vm, cf.as.t, "X", hw_luau_num(tbl_num(val.as.t, "X", 0.0)));
			hw_luau_table_set_str(vm, cf.as.t, "Y", hw_luau_num(tbl_num(val.as.t, "Y", 0.0)));
			hw_luau_table_set_str(vm, cf.as.t, "Z", hw_luau_num(tbl_num(val.as.t, "Z", 0.0)));
		}
	} else if (strcmp(prop, "CFrame") == 0 && get_type_name(val, &tname) && strcmp(tname, "CFrame") == 0) {
		double x = tbl_num(val.as.t, "X", 0.0);
		double y = tbl_num(val.as.t, "Y", 0.0);
		double z = tbl_num(val.as.t, "Z", 0.0);
		(void)hw_luau_roblox_set_part_pos(vm, hw_luau_table_val(inst), x, y, z);
	} else if (strcmp(prop, "BrickColor") == 0 && get_type_name(val, &tname) && strcmp(tname, "BrickColor") == 0) {
		hw_luau_val bc_col = hw_luau_table_get_str(val.as.t, "Color");
		if (bc_col.type == HW_LUAU_TABLE && bc_col.as.t) {
			hw_luau_table_set_str(vm, inst, "Color", bc_col);
		}
	}
}

static int studio_inst_newindex_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	hw_luau_err rc = hw_luau_vm_call(vm, g_orig_inst_newindex, args, nargs, out);
	if (rc != HW_LUAU_OK) return -1;
	if (nargs < 3 || args[0].type != HW_LUAU_TABLE || !args[0].as.t || args[1].type != HW_LUAU_STR || !args[1].as.s) {
		return 0;
	}
	const char *prop = hw_luau_str_data(args[1].as.s);
	sync_linked_part_props(vm, args[0].as.t, prop, args[2]);
	if (g_in_sync || !is_tracked_prop(prop)) return 0;

	int64_t id = get_or_assign_id(vm, args[0].as.t);
	tracked_inst *ti = find_tracked(id);
	if (strcmp(prop, "Parent") == 0 && args[2].type == HW_LUAU_NIL) {
		studio_mut *cm = find_create_mut(id);
		if (cm) {
			free(cm->parent_name);
			cm->parent_name = dup_str("");
			cm->parent_id = 0;
		} else if (!ti || !ti->deleted) {
			studio_mut *dm = push_mut(2);
			if (dm) {
				dm->id = id;
				dm->name = dup_str(tbl_str(args[0].as.t, "Name", ""));
			}
			if (ti) ti->deleted = 1;
		}
		return 0;
	}

	studio_mut *cm = find_create_mut(id);
	if (cm) {
		if (strcmp(prop, "CFrame") == 0) {
			if (val_to_vec3(hw_luau_table_get_str(args[0].as.t, "Position"), cm->pos)) cm->has_pos = 1;
			return 0;
		}
		if (strcmp(prop, "BrickColor") == 0) {
			if (val_to_color3(hw_luau_table_get_str(args[0].as.t, "Color"), cm->color)) cm->has_color = 1;
			return 0;
		}
		if (record_prop_on_mut(vm, cm, prop, args[2])) return 0;
	}

	if (strcmp(prop, "Parent") == 0 && ti && args[2].type == HW_LUAU_TABLE && args[2].as.t) {
		ti->parent_id = peek_id(args[2].as.t);
		free(ti->parent_name);
		ti->parent_name = dup_str(tbl_str(args[2].as.t, "Name", ""));
		ti->deleted = 0;
	}

	const char *inst_name = tbl_str(args[0].as.t, "Name", "");
	studio_mut *sm = push_mut(1);
	if (sm) {
		sm->id = id;
		sm->name = dup_str(inst_name);
		sm->prop = dup_str(prop);
		strbuf sb;
		sb_init(&sb);
		sb_append_luau_val_json(vm, &sb, args[2], 0);
		sm->value_json = sb.data ? sb.data : dup_str("null");
	}
	if (strcmp(prop, "CFrame") == 0) {
		double p3[3];
		if (val_to_vec3(hw_luau_table_get_str(args[0].as.t, "Position"), p3)) {
			emit_set_vec3_mut(id, inst_name, "Position", p3);
		}
	} else if (strcmp(prop, "BrickColor") == 0) {
		double c3[3];
		if (val_to_color3(hw_luau_table_get_str(args[0].as.t, "Color"), c3)) {
			emit_set_vec3_mut(id, inst_name, "Color", c3);
		}
	}
	/* Keep tracked snapshot current so flush_tracked_mutations does not emit duplicate sets. */
	if (ti && !ti->created_in_exec) {
		snapshot_tracked(vm, ti);
	}
	return 0;
}

static hw_luau_val deep_clone_value_tbl(hw_luau_vm *vm, hw_luau_val v) {
	if (v.type != HW_LUAU_TABLE || !v.as.t) return v;
	hw_luau_table *src = v.as.t;
	hw_luau_table *dst = hw_luau_table_new(vm);
	if (!dst) return v;
	size_t cursor = 0;
	hw_luau_val ok, ov;
	while (hw_luau_table_next(vm, src, &cursor, &ok, &ov)) {
		(void)hw_luau_table_set(vm, dst, ok, ov);
	}
	hw_luau_table *mt = hw_luau_table_get_metatable(src);
	if (mt) hw_luau_table_set_metatable(dst, mt);
	return hw_luau_table_val(dst);
}

static void clone_copy_extra_and_track(hw_luau_vm *vm, hw_luau_table *src, hw_luau_table *dst, int depth) {
	if (!vm || !dst || depth > 16) return;
	const char *cls = tbl_str(dst, "ClassName", "Part");
	init_basepart_defaults(vm, dst, cls);
	if (src) {
		static const char *const extra_props[] = {
		    "Orientation", "PivotOffset",  "Material",    "MaterialVariant", "Shape",        "TopSurface",
		    "BottomSurface", "FrontSurface", "BackSurface", "LeftSurface",     "RightSurface", "Reflectance",
		    "CastShadow",  "CanTouch",     "CanQuery",    "Locked",          "Massless",
		};
		for (size_t i = 0; i < sizeof(extra_props) / sizeof(extra_props[0]); i++) {
			hw_luau_val pv = hw_luau_table_get_str(src, extra_props[i]);
			if (pv.type != HW_LUAU_NIL) {
				hw_luau_table_set_str(vm, dst, extra_props[i], deep_clone_value_tbl(vm, pv));
			}
		}
		/* Deep-clone mutable datatype tables so Clone() never aliases the source instance. */
		static const char *const val_props[] = {"Position", "Size", "CFrame", "Color", "Velocity"};
		for (size_t i = 0; i < sizeof(val_props) / sizeof(val_props[0]); i++) {
			hw_luau_val pv = hw_luau_table_get_str(dst, val_props[i]);
			if (pv.type == HW_LUAU_TABLE && pv.as.t) {
				hw_luau_table_set_str(vm, dst, val_props[i], deep_clone_value_tbl(vm, pv));
			}
		}
		/* Deep-copy CollectionService tags so cloned instances do not share _tags with source. */
		hw_luau_val stags = hw_luau_table_get_str(src, "_tags");
		if (stags.type == HW_LUAU_TABLE && stags.as.t) {
			hw_luau_val add_fn = hw_luau_vm_get_global(vm, "__hwInstAddTag");
			if (add_fn.type == HW_LUAU_FUNC || add_fn.type == HW_LUAU_CFUNC) {
				size_t tcur = 0;
				hw_luau_val tk, tv;
				while (hw_luau_table_next(vm, stags.as.t, &tcur, &tk, &tv)) {
					if (tk.type == HW_LUAU_STR && tv.type == HW_LUAU_BOOL && tv.as.b) {
						hw_luau_val targs[2] = {hw_luau_table_val(dst), tk};
						hw_luau_val dummy;
						(void)hw_luau_vm_call(vm, add_fn, targs, 2, &dummy);
					}
				}
			}
		}
		/* Deep-copy Instance attributes so cloned instances do not share _attrs with source. */
		hw_luau_val sattrs = hw_luau_table_get_str(src, "_attrs");
		if (sattrs.type == HW_LUAU_TABLE && sattrs.as.t) {
			hw_luau_table *dattrs = hw_luau_table_new(vm);
			if (dattrs) {
				size_t acur = 0;
				hw_luau_val ak, av;
				while (hw_luau_table_next(vm, sattrs.as.t, &acur, &ak, &av)) {
					(void)hw_luau_table_set(vm, dattrs, ak, deep_clone_value_tbl(vm, av));
				}
				hw_luau_table_set_str(vm, dst, "_attrs", hw_luau_table_val(dattrs));
			}
		}
	}
	if (!g_in_sync) {
		int64_t id = get_or_assign_id(vm, dst);
		tracked_inst *ti = track_inst(id, dst, 1);
		if (ti) {
			snapshot_tracked(vm, ti);
			studio_mut *cm = find_create_mut(id);
			if (!cm) cm = push_mut(0);
			if (cm) copy_tracked_to_create_mut(ti, cm);
		}
	}
	hw_luau_val dst_ch = hw_luau_table_get_str(dst, "_children");
	hw_luau_val src_ch = src ? hw_luau_table_get_str(src, "_children") : hw_luau_nil();
	if (dst_ch.type == HW_LUAU_TABLE && dst_ch.as.t) {
		size_t n = hw_luau_table_len(dst_ch.as.t);
		size_t write_idx = 1;
		for (size_t i = 1; i <= n; i++) {
			hw_luau_val dc = hw_luau_table_get_idx(dst_ch.as.t, (int64_t)i);
			hw_luau_val sc = (src_ch.type == HW_LUAU_TABLE && src_ch.as.t)
			                     ? hw_luau_table_get_idx(src_ch.as.t, (int64_t)i)
			                     : hw_luau_nil();
			if (dc.type == HW_LUAU_TABLE && dc.as.t) {
				hw_luau_table *sct = (sc.type == HW_LUAU_TABLE && sc.as.t) ? sc.as.t : NULL;
				if (sct) {
					hw_luau_val arch = hw_luau_table_get_str(sct, "Archivable");
					if (arch.type == HW_LUAU_BOOL && !arch.as.b) {
						hw_luau_table_set_str(vm, dc.as.t, "_parent", hw_luau_nil());
						continue;
					}
				}
				clone_copy_extra_and_track(vm, sct, dc.as.t, depth + 1);
				if (write_idx != i) {
					hw_luau_table_set_idx(vm, dst_ch.as.t, (int64_t)write_idx, dc);
				}
				write_idx++;
			}
		}
		for (size_t i = write_idx; i <= n; i++) {
			hw_luau_table_set_idx(vm, dst_ch.as.t, (int64_t)i, hw_luau_nil());
		}
	}
}

static void record_destroy_recursive(hw_luau_table *t, int include_self, int depth) {
	if (!t || depth > 16) return;
	hw_luau_val chv = hw_luau_table_get_str(t, "_children");
	if (chv.type == HW_LUAU_TABLE && chv.as.t) {
		size_t n = hw_luau_table_len(chv.as.t);
		for (size_t i = 1; i <= n; i++) {
			hw_luau_val c = hw_luau_table_get_idx(chv.as.t, (int64_t)i);
			if (c.type == HW_LUAU_TABLE && c.as.t) {
				record_destroy_recursive(c.as.t, 1, depth + 1);
			}
		}
	}
	if (include_self && !g_in_sync) {
		int64_t id = peek_id(t);
		if (id > 0) {
			tracked_inst *ti = find_tracked(id);
			if (!ti || !ti->deleted) {
				studio_mut *dm = push_mut(2);
				if (dm) {
					dm->id = id;
					dm->name = dup_str(tbl_str(t, "Name", ""));
				}
				if (ti) {
					ti->deleted = 1;
					ti->created_in_exec = 0;
				}
			}
		}
	}
}

static int call_orig_inst_method(hw_luau_vm *vm, const char *method, const hw_luau_val *args, int nargs,
                                 hw_luau_val *out) {
	hw_luau_val key = make_str_val(vm, method);
	hw_luau_val idx_args[2] = {args[0], key};
	hw_luau_val fn = hw_luau_nil();
	if (hw_luau_vm_call(vm, g_orig_inst_index, idx_args, 2, &fn) != HW_LUAU_OK) return -1;
	if (hw_luau_vm_call(vm, fn, args, nargs, out) != HW_LUAU_OK) return -1;
	return 0;
}

static int studio_inst_clone_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs < 1 || args[0].type != HW_LUAU_TABLE || !args[0].as.t) {
		*out = hw_luau_nil();
		return 0;
	}
	hw_luau_val arch = hw_luau_table_get_str(args[0].as.t, "Archivable");
	if (arch.type == HW_LUAU_BOOL && !arch.as.b) {
		*out = hw_luau_nil();
		return 0;
	}
	if (call_orig_inst_method(vm, "Clone", args, nargs, out) != 0) return -1;
	if (out->type == HW_LUAU_TABLE && out->as.t) {
		clone_copy_extra_and_track(vm, args[0].as.t, out->as.t, 0);
	}
	return 0;
}

static int studio_inst_destroy_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (nargs >= 1 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
		record_destroy_recursive(args[0].as.t, 1, 0);
		return call_orig_inst_method(vm, "Destroy", args, nargs, out);
	}
	return 0;
}

static int studio_inst_remove_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (nargs >= 1 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
		record_destroy_recursive(args[0].as.t, 1, 0);
		return call_orig_inst_method(vm, "Remove", args, nargs, out);
	}
	return 0;
}

static int studio_inst_clear_children_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	*out = hw_luau_nil();
	if (nargs >= 1 && args[0].type == HW_LUAU_TABLE && args[0].as.t) {
		record_destroy_recursive(args[0].as.t, 0, 0);
		return call_orig_inst_method(vm, "ClearAllChildren", args, nargs, out);
	}
	return 0;
}

static int studio_inst_index_fn(hw_luau_vm *vm, const hw_luau_val *args, int nargs, hw_luau_val *out) {
	if (nargs >= 2 && args[1].type == HW_LUAU_STR && args[1].as.s) {
		const char *k = hw_luau_str_data(args[1].as.s);
		if (strcmp(k, "Clone") == 0 || strcmp(k, "clone") == 0) {
			*out = hw_luau_cfunc_val(studio_inst_clone_fn);
			return 0;
		}
		if (strcmp(k, "Destroy") == 0 || strcmp(k, "destroy") == 0) {
			*out = hw_luau_cfunc_val(studio_inst_destroy_fn);
			return 0;
		}
		if (strcmp(k, "Remove") == 0 || strcmp(k, "remove") == 0) {
			*out = hw_luau_cfunc_val(studio_inst_remove_fn);
			return 0;
		}
		if (strcmp(k, "ClearAllChildren") == 0) {
			*out = hw_luau_cfunc_val(studio_inst_clear_children_fn);
			return 0;
		}
		if (strcmp(k, "GetBoundingBox") == 0) {
			hw_luau_val bb = hw_luau_vm_get_global(vm, "__hwGetBoundingBox");
			if (bb.type == HW_LUAU_FUNC || bb.type == HW_LUAU_CFUNC) {
				*out = bb;
				return 0;
			}
		}
		if (strcmp(k, "GetExtentsSize") == 0) {
			hw_luau_val es = hw_luau_vm_get_global(vm, "__hwGetExtentsSize");
			if (es.type == HW_LUAU_FUNC || es.type == HW_LUAU_CFUNC) {
				*out = es;
				return 0;
			}
		}
		if (strcmp(k, "GetScale") == 0) {
			hw_luau_val gs = hw_luau_vm_get_global(vm, "__hwGetScale");
			if (gs.type == HW_LUAU_FUNC || gs.type == HW_LUAU_CFUNC) {
				*out = gs;
				return 0;
			}
		}
		if (strcmp(k, "ScaleTo") == 0) {
			hw_luau_val st = hw_luau_vm_get_global(vm, "__hwScaleTo");
			if (st.type == HW_LUAU_FUNC || st.type == HW_LUAU_CFUNC) {
				*out = st;
				return 0;
			}
		}
		if (strcmp(k, "GetMass") == 0 || strcmp(k, "getMass") == 0) {
			hw_luau_val gm = hw_luau_vm_get_global(vm, "__hwGetMass");
			if (gm.type == HW_LUAU_FUNC || gm.type == HW_LUAU_CFUNC) {
				*out = gm;
				return 0;
			}
		}
		if (strcmp(k, "AddTag") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwInstAddTag");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "RemoveTag") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwInstRemoveTag");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "HasTag") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwInstHasTag");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "GetTags") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwInstGetTags");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstAncestor") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstAncestor");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstAncestorOfClass") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstAncestorOfClass");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstAncestorWhichIsA") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstAncestorWhichIsA");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "IsAncestorOf") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwIsAncestorOf");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "GetPivot") == 0 || strcmp(k, "GetPrimaryPartCFrame") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwGetPivot");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "PivotTo") == 0 || strcmp(k, "SetPrimaryPartCFrame") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwPivotTo");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "GetFullName") == 0 || strcmp(k, "getFullName") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwGetFullName");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstDescendant") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstDescendant");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstChildOfClass") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstChildOfClass");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "FindFirstChildWhichIsA") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwFindFirstChildWhichIsA");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "Resize") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwResize");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if (strcmp(k, "TranslateBy") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwTranslateBy");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
		if ((strcmp(k, "MoveTo") == 0 || strcmp(k, "moveTo") == 0) && nargs >= 1 &&
		    args[0].type == HW_LUAU_TABLE && args[0].as.t &&
		    strcmp(tbl_str(args[0].as.t, "ClassName", ""), "Model") == 0) {
			hw_luau_val f = hw_luau_vm_get_global(vm, "__hwMoveTo");
			if (f.type == HW_LUAU_FUNC || f.type == HW_LUAU_CFUNC) {
				*out = f;
				return 0;
			}
		}
	}
	return hw_luau_vm_call(vm, g_orig_inst_index, args, nargs, out) == HW_LUAU_OK ? 0 : -1;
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
			sb_append_json_str_n(&sb, hw_luau_str_data(ok.as.s), hw_luau_str_len(ok.as.s));
			sb_append_char(&sb, ':');
			sb_append_luau_val_json(vm, &sb, ov, 0);
		}
	}
	sb_append_char(&sb, '}');
	push_adornment(sb.data ? sb.data : "{}");
	sb_free(&sb);
	return 0;
}

static const char *STUDIO_BOOTSTRAP_SERVICES_LUAU =
    "local _selectionItems = {}\n"
    "local _recSel = __hwStudioRecSelection\n"
    "local _recWp = __hwStudioRecWaypoint\n"
    "local _adornClear = __hwStudioAdornClear\n"
    "local _adornAdd = __hwStudioAdornAdd\n"
    "__hwStudioRecSelection = nil\n"
    "__hwStudioRecWaypoint = nil\n"
    "__hwStudioAdornClear = nil\n"
    "__hwStudioAdornAdd = nil\n"
    "local _selListeners = {}\n"
    "local function _fireSelChanged()\n"
    "  for i = 1, #_selListeners do\n"
    "    local c = _selListeners[i]\n"
    "    if c and c.Connected and type(c._fn) == 'function' then pcall(c._fn) end\n"
    "  end\n"
    "end\n"
    "local _selSig = {\n"
    "  Connect = function(_, fn)\n"
    "    local conn = { Connected = true, _fn = fn }\n"
    "    conn.Disconnect = function(self) self.Connected = false end\n"
    "    _selListeners[#_selListeners + 1] = conn\n"
    "    return conn\n"
    "  end,\n"
    "  Once = function(self, fn)\n"
    "    local conn\n"
    "    conn = self:Connect(function(...) conn:Disconnect(); fn(...) end)\n"
    "    return conn\n"
    "  end,\n"
    "}\n"
    "Selection = {\n"
    "  SelectionChanged = _selSig,\n"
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
    "    _fireSelChanged()\n"
    "  end,\n"
    "  Add = function(self, list)\n"
    "    if type(list) == 'table' then\n"
    "      for i = 1, #list do\n"
    "        local item = list[i]\n"
    "        local found = false\n"
    "        for j = 1, #_selectionItems do\n"
    "          if _selectionItems[j] == item then found = true break end\n"
    "        end\n"
    "        if not found then _selectionItems[#_selectionItems + 1] = item end\n"
    "      end\n"
    "    end\n"
    "    _recSel(_selectionItems)\n"
    "    _fireSelChanged()\n"
    "  end,\n"
    "  Remove = function(self, list)\n"
    "    local drop = {}\n"
    "    if type(list) == 'table' then\n"
    "      for i = 1, #list do drop[list[i]] = true end\n"
    "    end\n"
    "    local kept = {}\n"
    "    for i = 1, #_selectionItems do\n"
    "      if not drop[_selectionItems[i]] then kept[#kept + 1] = _selectionItems[i] end\n"
    "    end\n"
    "    _selectionItems = kept\n"
    "    _recSel(_selectionItems)\n"
    "    _fireSelChanged()\n"
    "  end,\n"
    "}\n"
    "DraggerService = {\n"
    "  AlignDraggedObjects = false,\n"
    "  AngleSnapEnabled = true,\n"
    "  AngleSnapIncrement = 15,\n"
    "  CollisionsEnabled = false,\n"
    "  DraggerCoordinateSpace = 'World',\n"
    "  DraggerMovementMode = 'Geometric',\n"
    "  GeometrySnapColor = Color3.fromRGB(0, 255, 255),\n"
    "  JointsEnabled = false,\n"
    "  LinearSnapEnabled = true,\n"
    "  LinearSnapIncrement = 1,\n"
    "  ShowHover = true,\n"
    "  ShowPivotIndicator = false,\n"
    "}\n"
    "local _chsRecording = nil\n"
    "local _chsWaypoints = {}\n"
    "ChangeHistoryService = {\n"
    "  SetWaypoint = function(self, name)\n"
    "    local label = tostring(name or 'Waypoint')\n"
    "    _chsWaypoints[#_chsWaypoints + 1] = label\n"
    "    _recWp(label)\n"
    "  end,\n"
    "  TryBeginRecording = function(_, name, displayName)\n"
    "    if _chsRecording ~= nil then return nil end\n"
    "    _chsRecording = tostring(displayName or name or 'Recording')\n"
    "    return _chsRecording\n"
    "  end,\n"
    "  FinishRecording = function(self, id, op)\n"
    "    if _chsRecording ~= nil and (id == nil or id == _chsRecording) then\n"
    "      local label = _chsRecording\n"
    "      _chsRecording = nil\n"
    "      local opName = type(op) == 'table' and tostring(op.Name or '') or tostring(op or '')\n"
    "      if op == nil or opName ~= 'Cancel' then self:SetWaypoint(label) end\n"
    "    end\n"
    "  end,\n"
    "  IsRecordingInProgress = function() return _chsRecording ~= nil end,\n"
    "  GetCanUndo = function()\n"
    "    if #_chsWaypoints > 0 then return true, _chsWaypoints[#_chsWaypoints] end\n"
    "    return false, nil\n"
    "  end,\n"
    "  GetCanRedo = function() return false, nil end,\n"
    "  ResetWaypoints = function() _chsWaypoints = {} end,\n"
    "}\n"
    "StudioAdornments = {\n"
    "  Clear = function(self) _adornClear() end,\n"
    "  AddBox = function(self, spec) _adornAdd('box', spec) end,\n"
    "  AddCylinder = function(self, spec) _adornAdd('cylinder', spec) end,\n"
    "  AddCone = function(self, spec) _adornAdd('cone', spec) end,\n"
    "  AddSphere = function(self, spec) _adornAdd('sphere', spec) end,\n"
    "  AddSelectionBox = function(self, spec) _adornAdd('selectionBox', spec) end,\n"
    "  AddPivotRing = function(self, spec) _adornAdd('pivotRing', spec) end,\n"
    "}\n"
    "StudioService = {\n"
    "  GridSize = 1,\n"
    "  RotateIncrement = 15,\n"
    "  UseLocalSpace = false,\n"
    "  ActiveScript = nil,\n"
    "  GetUserId = function() return 0 end,\n"
    "  GetClassIcon = function(_, cls)\n"
    "    return { Image = '', ImageRectOffset = Vector2.new(0, 0), ImageRectSize = Vector2.new(16, 16) }\n"
    "  end,\n"
    "}\n"
    "if game and type(game.GetService) == 'function' then\n"
    "  local function _bindSvc(name, tbl)\n"
    "    local svc = game:GetService(name)\n"
    "    if svc then\n"
    "      for k, v in pairs(tbl) do svc[k] = v end\n"
    "      return svc\n"
    "    end\n"
    "    return tbl\n"
    "  end\n"
    "  Selection = _bindSvc('Selection', Selection)\n"
    "  ChangeHistoryService = _bindSvc('ChangeHistoryService', ChangeHistoryService)\n"
    "  DraggerService = _bindSvc('DraggerService', DraggerService)\n"
    "  StudioService = _bindSvc('StudioService', StudioService)\n"
    "  local cs = game:GetService('CollectionService')\n"
    "  if cs then\n"
    "    local origAdd, origRem = cs.AddTag, cs.RemoveTag\n"
    "    cs.AddTag = function(self, inst, tag)\n"
    "      if type(inst) == 'table' and type(tag) == 'string' then\n"
    "        if type(inst._tags) ~= 'table' then inst._tags = {} end\n"
    "        inst._tags[tag] = true\n"
    "      end\n"
    "      if origAdd then return origAdd(self, inst, tag) end\n"
    "    end\n"
    "    cs.RemoveTag = function(self, inst, tag)\n"
    "      if type(inst) == 'table' and type(tag) == 'string' and type(inst._tags) == 'table' then\n"
    "        inst._tags[tag] = nil\n"
    "      end\n"
    "      if origRem then return origRem(self, inst, tag) end\n"
    "    end\n"
    "    cs.GetTags = function(_, inst)\n"
    "      local res = {}\n"
    "      if type(inst) == 'table' and type(inst._tags) == 'table' then\n"
    "        for t, on in pairs(inst._tags) do\n"
    "          if on then res[#res + 1] = t end\n"
    "        end\n"
    "      end\n"
    "      return res\n"
    "    end\n"
    "    __hwInstAddTag = function(inst, tag) return cs:AddTag(inst, tag) end\n"
    "    __hwInstRemoveTag = function(inst, tag) return cs:RemoveTag(inst, tag) end\n"
    "    __hwInstHasTag = function(inst, tag) return cs:HasTag(inst, tag) end\n"
    "    __hwInstGetTags = function(inst) return cs:GetTags(inst) end\n"
    "  end\n"
    "end\n";

static const char *STUDIO_BOOTSTRAP_TASK_LUAU =
    "if type(_G) ~= 'table' or\n"
    "   (type(table) == 'table' and type(table.isfrozen) == 'function' and table.isfrozen(_G)) then\n"
    "  _G = {}\n"
    "end\n"
    "if shared == nil then shared = {} end\n"
    "local _epochOffset, _monoClock, _simElapsed = 0, 0, 0\n"
    "__hwSyncClock = function(epochSec, monoSec)\n"
    "  if type(epochSec) == 'number' and type(monoSec) == 'number' then\n"
    "    _epochOffset = epochSec - monoSec\n"
    "    if monoSec > _monoClock then _monoClock = monoSec end\n"
    "  end\n"
    "end\n"
    "if os == nil then\n"
    "  local function _daysFromCivil(y, m, d)\n"
    "    if m <= 2 then y = y - 1 end\n"
    "    local era = math.floor(y / 400)\n"
    "    local yoe = y - era * 400\n"
    "    local mp = m + (m > 2 and -3 or 9)\n"
    "    local doy = math.floor((153 * mp + 2) / 5) + d - 1\n"
    "    local doe = yoe * 365 + math.floor(yoe / 4) - math.floor(yoe / 100) + doy\n"
    "    return era * 146097 + doe - 719468\n"
    "  end\n"
    "  local function _civilFromDays(z)\n"
    "    z = z + 719468\n"
    "    local era = math.floor(z / 146097)\n"
    "    local doe = z - era * 146097\n"
    "    local yoe = math.floor((doe - math.floor(doe / 1460) + math.floor(doe / 36524)\n"
    "      - math.floor(doe / 146096)) / 365)\n"
    "    local y = yoe + era * 400\n"
    "    local doy = doe - (365 * yoe + math.floor(yoe / 4) - math.floor(yoe / 100))\n"
    "    local mp = math.floor((5 * doy + 2) / 153)\n"
    "    local d = doy - math.floor((153 * mp + 2) / 5) + 1\n"
    "    local m = mp + (mp < 10 and 3 or -9)\n"
    "    if m <= 2 then y = y + 1 end\n"
    "    return y, m, d\n"
    "  end\n"
    "  os = {\n"
    "    clock = function() return _monoClock end,\n"
    "    time = function(t)\n"
    "      if type(t) == 'table' then\n"
    "        local y = math.floor(tonumber(t.year) or 1970)\n"
    "        local m = math.floor(tonumber(t.month) or 1)\n"
    "        local d = math.floor(tonumber(t.day) or 1)\n"
    "        local hr = math.floor(tonumber(t.hour) or 12)\n"
    "        local mn = math.floor(tonumber(t.min) or 0)\n"
    "        local sc = math.floor(tonumber(t.sec) or 0)\n"
    "        return _daysFromCivil(y, m, d) * 86400 + hr * 3600 + mn * 60 + sc\n"
    "      end\n"
    "      return math.floor(_epochOffset + _monoClock)\n"
    "    end,\n"
    "    difftime = function(t2, t1) return (tonumber(t2) or 0) - (tonumber(t1) or 0) end,\n"
    "    date = function(fmt, t)\n"
    "      local ts = math.floor(tonumber(t) or math.floor(_epochOffset + _monoClock))\n"
    "      local f = fmt or '%c'\n"
    "      local days = math.floor(ts / 86400)\n"
    "      local rem = ts - days * 86400\n"
    "      local sec = rem % 60\n"
    "      local min = math.floor(rem / 60) % 60\n"
    "      local hour = math.floor(rem / 3600)\n"
    "      local year, month, day = _civilFromDays(days)\n"
    "      local yday = days - _daysFromCivil(year, 1, 1) + 1\n"
    "      if f == '*t' or f == '!*t' then\n"
    "        return { year = year, month = month, day = day, hour = hour, min = min, sec = sec,\n"
    "                 yday = yday, wday = (days + 4) % 7 + 1, isdst = false }\n"
    "      end\n"
    "      local s = string.gsub(f, '^!', '')\n"
    "      s = string.gsub(s, '%%Y', string.format('%04d', year))\n"
    "      s = string.gsub(s, '%%m', string.format('%02d', month))\n"
    "      s = string.gsub(s, '%%d', string.format('%02d', day))\n"
    "      s = string.gsub(s, '%%H', string.format('%02d', hour))\n"
    "      s = string.gsub(s, '%%M', string.format('%02d', min))\n"
    "      s = string.gsub(s, '%%S', string.format('%02d', sec))\n"
    "      local cstr = string.format('%04d-%02d-%02d %02d:%02d:%02d', year, month, day, hour, min, sec)\n"
    "      s = string.gsub(s, '%%c', cstr)\n"
    "      return s\n"
    "    end,\n"
    "  }\n"
    "end\n"
    "if debug == nil then\n"
    "  local _memCat = 'default'\n"
    "  debug = {\n"
    "    traceback = function(msg)\n"
    "      local p = msg ~= nil and (tostring(msg) .. '\\n') or ''\n"
    "      return p .. \"Stack Begin\\nScript 'script', Line 1\\nStack End\"\n"
    "    end,\n"
    "    info = function(target, what)\n"
    "      local w = type(what) == 'string' and what or 'sln'\n"
    "      local res = {}\n"
    "      for i = 1, #w do\n"
    "        local ch = string.sub(w, i, i)\n"
    "        if ch == 's' then res[#res + 1] = 'script'\n"
    "        elseif ch == 'l' then res[#res + 1] = 1\n"
    "        elseif ch == 'n' then res[#res + 1] = type(target) == 'function' and '' or 'script'\n"
    "        elseif ch == 'a' then res[#res + 1] = 0; res[#res + 1] = true\n"
    "        elseif ch == 'f' then res[#res + 1] = type(target) == 'function' and target or nil\n"
    "        end\n"
    "      end\n"
    "      return unpack(res)\n"
    "    end,\n"
    "    profilebegin = function() end,\n"
    "    profileend = function() end,\n"
    "    setmemorycategory = function(tag) _memCat = tostring(tag or 'default') end,\n"
    "    resetmemorycategory = function() _memCat = 'default' end,\n"
    "    getmemorycategory = function() return _memCat end,\n"
    "  }\n"
    "end\n"
    "local _deferred, _delayed, _delaySeq = {}, {}, 0\n"
    "local function _makeHandle() return { _cancelled = false, _done = false } end\n"
    "local function _invokeSafe(fn, args, nargs)\n"
    "  local ok, err = pcall(fn, unpack(args, 1, nargs))\n"
    "  if not ok then warn('[task error] ' .. tostring(err)) end\n"
    "end\n"
    "local function _taskSpawn(fn, ...)\n"
    "  local h = _makeHandle()\n"
    "  if type(fn) ~= 'function' then return h end\n"
    "  local args, nargs = { ... }, select('#', ...)\n"
    "  h._done = true\n"
    "  _invokeSafe(fn, args, nargs)\n"
    "  return h\n"
    "end\n"
    "local function _taskDefer(fn, ...)\n"
    "  local h = _makeHandle()\n"
    "  if type(fn) ~= 'function' then return h end\n"
    "  _deferred[#_deferred + 1] = { handle = h, fn = fn, args = { ... }, nargs = select('#', ...) }\n"
    "  return h\n"
    "end\n"
    "local function _taskDelay(sec, fn, ...)\n"
    "  local h = _makeHandle()\n"
    "  if type(fn) ~= 'function' then return h end\n"
    "  local d = tonumber(sec) or 0; if d < 0 then d = 0 end\n"
    "  _delaySeq = _delaySeq + 1\n"
    "  _delayed[#_delayed + 1] = {\n"
    "    handle = h, fn = fn, args = { ... }, nargs = select('#', ...),\n"
    "    fireAt = _simElapsed + d, seq = _delaySeq,\n"
    "  }\n"
    "  return h\n"
    "end\n"
    "local function _taskWait(sec)\n"
    "  local d = tonumber(sec) or 0\n"
    "  local dt = d > 0 and d or (1 / 60)\n"
    "  _simElapsed = _simElapsed + dt; _monoClock = _monoClock + dt\n"
    "  return dt\n"
    "end\n"
    "local function _taskCancel(h) if type(h) == 'table' then h._cancelled = true end end\n"
    "task = {\n"
    "  spawn = _taskSpawn, defer = _taskDefer, delay = _taskDelay, wait = _taskWait,\n"
    "  cancel = _taskCancel, synchronize = function() end, desynchronize = function() end,\n"
    "}\n"
    "wait = function(sec) local dt = _taskWait(sec); return dt, _simElapsed end\n"
    "spawn = function(fn) return _taskDefer(fn) end\n"
    "delay = function(sec, fn) return _taskDelay(sec, fn) end\n"
    "local function _drainDeferred()\n"
    "  local guard = 0\n"
    "  while #_deferred > 0 and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    local batch = _deferred; _deferred = {}\n"
    "    for i = 1, #batch do\n"
    "      local item = batch[i]\n"
    "      if item and not item.handle._cancelled then\n"
    "        item.handle._done = true\n"
    "        _invokeSafe(item.fn, item.args, item.nargs)\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "end\n"
    "local function _fireSignal(sig, ...)\n"
    "  if type(sig) ~= 'table' or type(sig._listeners) ~= 'table' then return end\n"
    "  local snap = {}\n"
    "  for i = 1, #sig._listeners do snap[i] = sig._listeners[i] end\n"
    "  for i = 1, #snap do\n"
    "    local e = snap[i]\n"
    "    if type(e) == 'function' then pcall(e, ...)\n"
    "    elseif type(e) == 'table' and e.connected ~= false and e.Connected ~= false then\n"
    "      local fn = e.fn or e._fn\n"
    "      if type(fn) == 'function' then\n"
    "        if e.once then e.connected = false; e.Connected = false end\n"
    "        pcall(fn, ...)\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "end\n"
    "__hwFlushDeferred = _drainDeferred\n"
    "__hwStep = function(dt)\n"
    "  local stepDt = tonumber(dt) or (1 / 60); if stepDt < 0 then stepDt = 0 end\n"
    "  _simElapsed = _simElapsed + stepDt; _monoClock = _monoClock + stepDt\n"
    "  _drainDeferred()\n"
    "  local rem, due = {}, {}\n"
    "  for i = 1, #_delayed do\n"
    "    local item = _delayed[i]\n"
    "    if item and not item.handle._cancelled then\n"
    "      if item.fireAt <= _simElapsed + 1e-9 then due[#due + 1] = item else rem[#rem + 1] = item end\n"
    "    end\n"
    "  end\n"
    "  _delayed = rem\n"
    "  if #due > 1 and type(table) == 'table' and type(table.sort) == 'function' then\n"
    "    table.sort(due, function(a, b)\n"
    "      if a.fireAt ~= b.fireAt then return a.fireAt < b.fireAt end\n"
    "      return a.seq < b.seq\n"
    "    end)\n"
    "  end\n"
    "  for i = 1, #due do\n"
    "    local item = due[i]\n"
    "    if not item.handle._cancelled then\n"
    "      item.handle._done = true\n"
    "      _invokeSafe(item.fn, item.args, item.nargs)\n"
    "    end\n"
    "  end\n"
    "  _drainDeferred()\n"
    "  if game and type(game.GetService) == 'function' then\n"
    "    local rs = game:GetService('RunService')\n"
    "    if rs then\n"
    "      _fireSignal(rs.Stepped, _simElapsed, stepDt)\n"
    "      _fireSignal(rs.Heartbeat, stepDt)\n"
    "      _fireSignal(rs.RenderStepped, stepDt)\n"
    "    end\n"
    "  end\n"
    "  _drainDeferred()\n"
    "end\n";

static const char *STUDIO_BOOTSTRAP_TYPES_LUAU =
    "if Color3 then\n"
    "  if type(Color3.fromHex) == 'function' then\n"
    "    local _origFromHex = Color3.fromHex\n"
    "    Color3.fromHex = function(hex)\n"
    "      local s = type(hex) == 'string' and string.gsub(hex, '^#', '') or '000000'\n"
    "      if #s == 3 then\n"
    "        local a, b, c = string.sub(s, 1, 1), string.sub(s, 2, 2), string.sub(s, 3, 3)\n"
    "        s = a .. a .. b .. b .. c .. c\n"
    "      end\n"
    "      return _origFromHex(s)\n"
    "    end\n"
    "  end\n"
    "  local c3mt = getmetatable(Color3.new(0, 0, 0))\n"
    "  if c3mt and type(c3mt.__index) == 'table' then\n"
    "    c3mt.__index.ToHex = function(self)\n"
    "      local r = math.max(0, math.min(255, math.floor((self.R or 0) * 255 + 0.5)))\n"
    "      local g = math.max(0, math.min(255, math.floor((self.G or 0) * 255 + 0.5)))\n"
    "      local b = math.max(0, math.min(255, math.floor((self.B or 0) * 255 + 0.5)))\n"
    "      return string.format('%02x%02x%02x', r, g, b)\n"
    "    end\n"
    "    c3mt.__index.ToHSV = function(self)\n"
    "      local r, g, b = self.R or 0, self.G or 0, self.B or 0\n"
    "      local maxc, minc = math.max(r, g, b), math.min(r, g, b)\n"
    "      local d = maxc - minc\n"
    "      local h, s, v = 0, maxc == 0 and 0 or (d / maxc), maxc\n"
    "      if d > 0 then\n"
    "        if maxc == r then h = ((g - b) / d) % 6\n"
    "        elseif maxc == g then h = (b - r) / d + 2\n"
    "        else h = (r - g) / d + 4 end\n"
    "        h = h / 6; if h < 0 then h = h + 1 end\n"
    "      end\n"
    "      return h, s, v\n"
    "    end\n"
    "  end\n"
    "end\n"
    "if UDim2 then\n"
    "  local u2mt = getmetatable(UDim2.new(0, 0, 0, 0))\n"
    "  if u2mt then\n"
    "    u2mt.__index = {\n"
    "      Lerp = function(self, goal, alpha)\n"
    "        local a = tonumber(alpha) or 0\n"
    "        return UDim2.new(self.X.Scale + (goal.X.Scale - self.X.Scale) * a,\n"
    "          self.X.Offset + (goal.X.Offset - self.X.Offset) * a,\n"
    "          self.Y.Scale + (goal.Y.Scale - self.Y.Scale) * a,\n"
    "          self.Y.Offset + (goal.Y.Offset - self.Y.Offset) * a)\n"
    "      end,\n"
    "    }\n"
    "    u2mt.__add = function(a, b)\n"
    "      return UDim2.new(a.X.Scale + b.X.Scale, a.X.Offset + b.X.Offset,\n"
    "        a.Y.Scale + b.Y.Scale, a.Y.Offset + b.Y.Offset)\n"
    "    end\n"
    "    u2mt.__sub = function(a, b)\n"
    "      return UDim2.new(a.X.Scale - b.X.Scale, a.X.Offset - b.X.Offset,\n"
    "        a.Y.Scale - b.Y.Scale, a.Y.Offset - b.Y.Offset)\n"
    "    end\n"
    "    u2mt.__eq = function(a, b)\n"
    "      return a.X.Scale == b.X.Scale and a.X.Offset == b.X.Offset and\n"
    "        a.Y.Scale == b.Y.Scale and a.Y.Offset == b.Y.Offset\n"
    "    end\n"
    "    u2mt.__tostring = function(self)\n"
    "      return string.format('{%g, %g}, {%g, %g}',\n"
    "        self.X.Scale, self.X.Offset, self.Y.Scale, self.Y.Offset)\n"
    "    end\n"
    "  end\n"
    "end\n"
    "if CFrame then\n"
    "  local cfmt = getmetatable(CFrame.new())\n"
    "  if cfmt and type(cfmt.__index) == 'function' then\n"
    "    local origCfIndex = cfmt.__index\n"
    "    cfmt.__index = function(self, k)\n"
    "      if k == 'ToEulerAnglesXYZ' or k == 'ToEulerAnglesYXZ' or k == 'ToOrientation' then\n"
    "        return function(cf) return cf._rx or 0, cf._ry or 0, cf._rz or 0 end\n"
    "      elseif k == 'ToObjectSpace' then\n"
    "        return function(cf, other) return cf:Inverse() * other end\n"
    "      elseif k == 'PointToWorldSpace' then\n"
    "        return function(cf, v)\n"
    "          local c, s = math.cos(cf._ry or 0), math.sin(cf._ry or 0)\n"
    "          return Vector3.new((cf.X or 0) + v.X * c + v.Z * s,\n"
    "            (cf.Y or 0) + v.Y, (cf.Z or 0) - v.X * s + v.Z * c)\n"
    "        end\n"
    "      elseif k == 'PointToObjectSpace' then\n"
    "        return function(cf, v)\n"
    "          local dx, dy, dz = v.X - (cf.X or 0), v.Y - (cf.Y or 0), v.Z - (cf.Z or 0)\n"
    "          local c, s = math.cos(-(cf._ry or 0)), math.sin(-(cf._ry or 0))\n"
    "          return Vector3.new(dx * c + dz * s, dy, -dx * s + dz * c)\n"
    "        end\n"
    "      elseif k == 'VectorToWorldSpace' then\n"
    "        return function(cf, v)\n"
    "          local c, s = math.cos(cf._ry or 0), math.sin(cf._ry or 0)\n"
    "          return Vector3.new(v.X * c + v.Z * s, v.Y, -v.X * s + v.Z * c)\n"
    "        end\n"
    "      elseif k == 'VectorToObjectSpace' then\n"
    "        return function(cf, v)\n"
    "          local c, s = math.cos(-(cf._ry or 0)), math.sin(-(cf._ry or 0))\n"
    "          return Vector3.new(v.X * c + v.Z * s, v.Y, -v.X * s + v.Z * c)\n"
    "        end\n"
    "      elseif k == 'GetComponents' then\n"
    "        return function(cf)\n"
    "          local c, s = math.cos(cf._ry or 0), math.sin(cf._ry or 0)\n"
    "          return cf.X or 0, cf.Y or 0, cf.Z or 0, c, 0, s, 0, 1, 0, -s, 0, c\n"
    "        end\n"
    "      elseif k == 'Rotation' then\n"
    "        return CFrame.Angles(self._rx or 0, self._ry or 0, self._rz or 0)\n"
    "      end\n"
    "      return origCfIndex(self, k)\n"
    "    end\n"
    "  end\n"
    "end\n"
    "__hwGetBoundingBox = function(inst)\n"
    "  local minx, miny, minz = math.huge, math.huge, math.huge\n"
    "  local maxx, maxy, maxz = -math.huge, -math.huge, -math.huge\n"
    "  local found = false\n"
    "  local function visit(node, d)\n"
    "    if type(node) ~= 'table' or (d or 0) > 64 then return end\n"
    "    if type(node.IsA) == 'function' and node:IsA('BasePart') then\n"
    "      local p = node.Position\n"
    "      local s = node.Size\n"
    "      if p and s then\n"
    "        local hx, hy, hz = (s.X or 0) * 0.5, (s.Y or 0) * 0.5, (s.Z or 0) * 0.5\n"
    "        minx = math.min(minx, p.X - hx); maxx = math.max(maxx, p.X + hx)\n"
    "        miny = math.min(miny, p.Y - hy); maxy = math.max(maxy, p.Y + hy)\n"
    "        minz = math.min(minz, p.Z - hz); maxz = math.max(maxz, p.Z + hz)\n"
    "        found = true\n"
    "      end\n"
    "    end\n"
    "    local ch = node._children\n"
    "    if type(ch) == 'table' then\n"
    "      for i = 1, #ch do visit(ch[i], (d or 0) + 1) end\n"
    "    end\n"
    "  end\n"
    "  visit(inst, 0)\n"
    "  if not found then return CFrame.new(0, 0, 0), Vector3.new(0, 0, 0) end\n"
    "  return CFrame.new((minx + maxx) * 0.5, (miny + maxy) * 0.5, (minz + maxz) * 0.5),\n"
    "         Vector3.new(maxx - minx, maxy - miny, maxz - minz)\n"
    "end\n"
    "__hwGetExtentsSize = function(inst)\n"
    "  local _, sz = __hwGetBoundingBox(inst)\n"
    "  return sz\n"
    "end\n"
    "__hwGetScale = function(inst)\n"
    "  if type(inst) == 'table' and type(inst._scale) == 'number' and inst._scale > 0 then\n"
    "    return inst._scale\n"
    "  end\n"
    "  return 1\n"
    "end\n"
    "__hwScaleTo = function(inst, newScale)\n"
    "  if type(inst) ~= 'table' or type(newScale) ~= 'number' or newScale <= 0\n"
    "     or newScale ~= newScale or newScale == math.huge then\n"
    "    error('ScaleTo requires a positive finite number')\n"
    "  end\n"
    "  local oldScale = __hwGetScale(inst)\n"
    "  local ratio = newScale / oldScale\n"
    "  local cf = __hwGetBoundingBox(inst)\n"
    "  local cx, cy, cz = cf.X or 0, cf.Y or 0, cf.Z or 0\n"
    "  local function visit(node, d)\n"
    "    if type(node) ~= 'table' or (d or 0) > 64 then return end\n"
    "    if type(node.IsA) == 'function' and node:IsA('BasePart') then\n"
    "      local p, s = node.Position, node.Size\n"
    "      if s then\n"
    "        node.Size = Vector3.new(s.X * ratio, s.Y * ratio, s.Z * ratio)\n"
    "      end\n"
    "      if p then\n"
    "        node.Position = Vector3.new(\n"
    "          cx + (p.X - cx) * ratio, cy + (p.Y - cy) * ratio, cz + (p.Z - cz) * ratio)\n"
    "      end\n"
    "      local po = node.PivotOffset\n"
    "      if po then\n"
    "        node.PivotOffset = Vector3.new(po.X * ratio, po.Y * ratio, po.Z * ratio)\n"
    "      end\n"
    "    end\n"
    "    local ch = node._children\n"
    "    if type(ch) == 'table' then\n"
    "      for i = 1, #ch do visit(ch[i], (d or 0) + 1) end\n"
    "    end\n"
    "  end\n"
    "  visit(inst, 0)\n"
    "  inst._scale = newScale\n"
    "end\n"
    "__hwGetMass = function(inst)\n"
    "  if type(inst) ~= 'table' or inst.Massless == true then return 0 end\n"
    "  local s = inst.Size\n"
    "  if not s then return 0 end\n"
    "  local sx, sy, sz = math.abs(s.X or 0), math.abs(s.Y or 0), math.abs(s.Z or 0)\n"
    "  local vol = sx * sy * sz\n"
    "  local shp = type(inst.Shape) == 'table' and inst.Shape.Name or tostring(inst.Shape or 'Block')\n"
    "  if inst.ClassName == 'WedgePart' then\n"
    "    vol = vol * 0.5\n"
    "  elseif inst.ClassName == 'CornerWedgePart' then\n"
    "    vol = vol / 3\n"
    "  elseif shp == 'Ball' then\n"
    "    local r = math.min(sx, sy, sz) * 0.5\n"
    "    vol = (4 / 3) * math.pi * r * r * r\n"
    "  elseif shp == 'Cylinder' then\n"
    "    local r = math.min(sy, sz) * 0.5\n"
    "    vol = math.pi * r * r * sx\n"
    "  end\n"
    "  local mat = type(inst.Material) == 'table' and inst.Material.Name or tostring(inst.Material or 'Plastic')\n"
    "  local density = 0.7\n"
    "  if mat == 'Wood' or mat == 'WoodPlanks' then density = 0.35\n"
    "  elseif mat == 'Metal' or mat == 'CorrodedMetal' or mat == 'DiamondPlate' then density = 7.85\n"
    "  elseif mat == 'Concrete' or mat == 'Brick' or mat == 'Granite' then density = 2.4\n"
    "  elseif mat == 'Glass' or mat == 'Ice' then density = 2.4\n"
    "  elseif mat == 'Water' then density = 1.0\n"
    "  elseif mat == 'Neon' or mat == 'ForceField' then density = 0.7 end\n"
    "  return vol * density\n"
    "end\n"
    "__hwFindFirstAncestor = function(inst, name)\n"
    "  local cur = type(inst) == 'table' and inst._parent or nil\n"
    "  local guard = 0\n"
    "  while type(cur) == 'table' and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    if cur.Name == name then return cur end\n"
    "    cur = cur._parent\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "__hwFindFirstAncestorOfClass = function(inst, cls)\n"
    "  local cur = type(inst) == 'table' and inst._parent or nil\n"
    "  local guard = 0\n"
    "  while type(cur) == 'table' and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    if cur.ClassName == cls then return cur end\n"
    "    cur = cur._parent\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "__hwFindFirstAncestorWhichIsA = function(inst, cls)\n"
    "  local cur = type(inst) == 'table' and inst._parent or nil\n"
    "  local guard = 0\n"
    "  while type(cur) == 'table' and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    if type(cur.IsA) == 'function' and cur:IsA(cls) then return cur end\n"
    "    cur = cur._parent\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "__hwIsAncestorOf = function(inst, other)\n"
    "  if type(inst) ~= 'table' or type(other) ~= 'table' then return false end\n"
    "  local cur = other._parent\n"
    "  local guard = 0\n"
    "  while type(cur) == 'table' and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    if cur == inst then return true end\n"
    "    cur = cur._parent\n"
    "  end\n"
    "  return false\n"
    "end\n"
    "__hwGetPivot = function(inst)\n"
    "  if type(inst) ~= 'table' then return CFrame.new(0, 0, 0) end\n"
    "  if type(inst.IsA) == 'function' and inst:IsA('BasePart') then\n"
    "    local cf = inst.CFrame or CFrame.new(0, 0, 0)\n"
    "    local pos = inst.Position\n"
    "    local base = CFrame.new(pos and pos.X or cf.X or 0, pos and pos.Y or cf.Y or 0,\n"
    "                            pos and pos.Z or cf.Z or 0)\n"
    "      * CFrame.Angles(cf._rx or 0, cf._ry or 0, cf._rz or 0)\n"
    "    local po = inst.PivotOffset\n"
    "    if po and ((po.X or 0) ~= 0 or (po.Y or 0) ~= 0 or (po.Z or 0) ~= 0) then\n"
    "      local wp = base:PointToWorldSpace(po)\n"
    "      return CFrame.new(wp.X, wp.Y, wp.Z) * CFrame.Angles(cf._rx or 0, cf._ry or 0, cf._rz or 0)\n"
    "    end\n"
    "    return base\n"
    "  end\n"
    "  if type(inst.PrimaryPart) == 'table' then return __hwGetPivot(inst.PrimaryPart) end\n"
    "  local bb = __hwGetBoundingBox(inst)\n"
    "  return bb\n"
    "end\n"
    "__hwTranslateBy = function(inst, delta)\n"
    "  if type(inst) ~= 'table' or type(delta) ~= 'table' then return end\n"
    "  local dx, dy, dz = delta.X or 0, delta.Y or 0, delta.Z or 0\n"
    "  local function visit(node, d)\n"
    "    if type(node) ~= 'table' or (d or 0) > 64 then return end\n"
    "    if type(node.IsA) == 'function' and node:IsA('BasePart') then\n"
    "      local p = node.Position\n"
    "      local nx = (p and p.X or 0) + dx\n"
    "      local ny = (p and p.Y or 0) + dy\n"
    "      local nz = (p and p.Z or 0) + dz\n"
    "      node.Position = Vector3.new(nx, ny, nz)\n"
    "      local cf = node.CFrame\n"
    "      if type(cf) == 'table' then\n"
    "        node.CFrame = CFrame.new(nx, ny, nz)\n"
    "          * CFrame.Angles(cf._rx or 0, cf._ry or 0, cf._rz or 0)\n"
    "      end\n"
    "    end\n"
    "    local ch = node._children\n"
    "    if type(ch) == 'table' then\n"
    "      for i = 1, #ch do visit(ch[i], (d or 0) + 1) end\n"
    "    end\n"
    "  end\n"
    "  visit(inst, 0)\n"
    "end\n"
    "__hwPivotTo = function(inst, targetCf)\n"
    "  if type(inst) ~= 'table' or type(targetCf) ~= 'table' then return end\n"
    "  local curPiv = __hwGetPivot(inst)\n"
    "  __hwTranslateBy(inst, Vector3.new((targetCf.X or 0) - (curPiv.X or 0),\n"
    "    (targetCf.Y or 0) - (curPiv.Y or 0), (targetCf.Z or 0) - (curPiv.Z or 0)))\n"
    "end\n"
    "__hwMoveTo = function(inst, targetPos)\n"
    "  if type(inst) ~= 'table' or type(targetPos) ~= 'table' then return end\n"
    "  local curPiv = __hwGetPivot(inst)\n"
    "  __hwTranslateBy(inst, Vector3.new((targetPos.X or 0) - (curPiv.X or 0),\n"
    "    (targetPos.Y or 0) - (curPiv.Y or 0), (targetPos.Z or 0) - (curPiv.Z or 0)))\n"
    "end\n"
    "__hwResize = function(inst, normalId, delta)\n"
    "  if type(inst) ~= 'table' or type(delta) ~= 'number' then return false end\n"
    "  local s, p = inst.Size, inst.Position\n"
    "  if not s or not p then return false end\n"
    "  local face = type(normalId) == 'table' and normalId.Name or tostring(normalId or '')\n"
    "  local sx, sy, sz = s.X or 0, s.Y or 0, s.Z or 0\n"
    "  local half = delta * 0.5\n"
    "  local lx, ly, lz = 0, 0, 0\n"
    "  if face == 'Right' then sx = sx + delta; lx = half\n"
    "  elseif face == 'Left' then sx = sx + delta; lx = -half\n"
    "  elseif face == 'Top' then sy = sy + delta; ly = half\n"
    "  elseif face == 'Bottom' then sy = sy + delta; ly = -half\n"
    "  elseif face == 'Back' then sz = sz + delta; lz = half\n"
    "  elseif face == 'Front' then sz = sz + delta; lz = -half\n"
    "  else return false end\n"
    "  if sx < 0.05 or sy < 0.05 or sz < 0.05 then return false end\n"
    "  local cf = inst.CFrame or CFrame.new(0, 0, 0)\n"
    "  local wshift = cf:VectorToWorldSpace(Vector3.new(lx, ly, lz))\n"
    "  local nx, ny, nz = (p.X or 0) + wshift.X, (p.Y or 0) + wshift.Y, (p.Z or 0) + wshift.Z\n"
    "  inst.Size = Vector3.new(sx, sy, sz)\n"
    "  inst.Position = Vector3.new(nx, ny, nz)\n"
    "  if type(inst.CFrame) == 'table' then\n"
    "    inst.CFrame = CFrame.new(nx, ny, nz) * CFrame.Angles(cf._rx or 0, cf._ry or 0, cf._rz or 0)\n"
    "  end\n"
    "  return true\n"
    "end\n"
    "__hwGetFullName = function(inst)\n"
    "  if inst == game then return tostring(inst.Name or 'Game') end\n"
    "  local parts = {}\n"
    "  local cur = inst\n"
    "  local guard = 0\n"
    "  while type(cur) == 'table' and cur ~= game and guard < 64 do\n"
    "    guard = guard + 1\n"
    "    parts[#parts + 1] = tostring(cur.Name or cur.ClassName or '')\n"
    "    cur = cur._parent\n"
    "  end\n"
    "  local out = {}\n"
    "  for i = #parts, 1, -1 do out[#out + 1] = parts[i] end\n"
    "  return table.concat(out, '.')\n"
    "end\n"
    "__hwFindFirstDescendant = function(inst, name)\n"
    "  if type(inst) ~= 'table' or type(inst._children) ~= 'table' then return nil end\n"
    "  local queue = {}\n"
    "  for i = 1, #inst._children do queue[#queue + 1] = inst._children[i] end\n"
    "  local head, limit = 1, 4096\n"
    "  while head <= #queue and head <= limit do\n"
    "    local node = queue[head]\n"
    "    head = head + 1\n"
    "    if type(node) == 'table' then\n"
    "      if node.Name == name then return node end\n"
    "      local ch = node._children\n"
    "      if type(ch) == 'table' then\n"
    "        for i = 1, #ch do queue[#queue + 1] = ch[i] end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "__hwFindFirstChildOfClass = function(inst, cls)\n"
    "  if type(inst) ~= 'table' or type(inst._children) ~= 'table' then return nil end\n"
    "  for i = 1, #inst._children do\n"
    "    local node = inst._children[i]\n"
    "    if type(node) == 'table' and node.ClassName == cls then return node end\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "__hwFindFirstChildWhichIsA = function(inst, cls, recursive, depth)\n"
    "  if type(inst) ~= 'table' or type(inst._children) ~= 'table' then return nil end\n"
    "  local d = depth or 0\n"
    "  if d > 64 then return nil end\n"
    "  for i = 1, #inst._children do\n"
    "    local node = inst._children[i]\n"
    "    if type(node) == 'table' and type(node.IsA) == 'function' and node:IsA(cls) then\n"
    "      return node\n"
    "    end\n"
    "  end\n"
    "  if recursive then\n"
    "    for i = 1, #inst._children do\n"
    "      local found = __hwFindFirstChildWhichIsA(inst._children[i], cls, true, d + 1)\n"
    "      if found ~= nil then return found end\n"
    "    end\n"
    "  end\n"
    "  return nil\n"
    "end\n";

/* ---- Minimal JSON reader for hw_studio_luau_sync_scene ----------------------------------- */

static void skip_ws(const char **p, const char *end) {
	while (*p < end && isspace((unsigned char)**p)) (*p)++;
}

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int parse_hex4(const char *s, unsigned int *out) {
	int h0 = hex_nibble(s[0]);
	int h1 = hex_nibble(s[1]);
	int h2 = hex_nibble(s[2]);
	int h3 = hex_nibble(s[3]);
	if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return -1;
	*out = (unsigned int)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
	return 0;
}

static int parse_json_str(const char **p, const char *end, char *out, size_t cap) {
	skip_ws(p, end);
	if (*p >= end || **p != '"') return -1;
	(*p)++;
	size_t n = 0;
	while (*p < end && **p != '"') {
		unsigned char c = (unsigned char)*(*p)++;
		if (c == '\\' && *p < end) {
			char e = *(*p)++;
			if (e == 'n')
				c = '\n';
			else if (e == 'r')
				c = '\r';
			else if (e == 't')
				c = '\t';
			else if (e == 'b')
				c = '\b';
			else if (e == 'f')
				c = '\f';
			else if (e == 'u' && (size_t)(end - *p) >= 4) {
				unsigned int cp = 0;
				if (parse_hex4(*p, &cp) == 0) {
					*p += 4;
					if (cp >= 0xD800u && cp <= 0xDBFFu && (size_t)(end - *p) >= 6 &&
					    (*p)[0] == '\\' && (*p)[1] == 'u') {
						unsigned int low = 0;
						if (parse_hex4(*p + 2, &low) == 0 && low >= 0xDC00u && low <= 0xDFFFu) {
							cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
							*p += 6;
						}
					}
					if (cp < 0x80u) {
						if (n + 1 < cap) out[n++] = (char)cp;
					} else if (cp < 0x800u) {
						if (n + 2 < cap) {
							out[n++] = (char)(0xC0u | (cp >> 6));
							out[n++] = (char)(0x80u | (cp & 0x3Fu));
						}
					} else if (cp < 0x10000u) {
						if (n + 3 < cap) {
							out[n++] = (char)(0xE0u | (cp >> 12));
							out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
							out[n++] = (char)(0x80u | (cp & 0x3Fu));
						}
					} else if (cp <= 0x10FFFFu) {
						if (n + 4 < cap) {
							out[n++] = (char)(0xF0u | (cp >> 18));
							out[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
							out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
							out[n++] = (char)(0x80u | (cp & 0x3Fu));
						}
					}
					continue;
				}
				c = (unsigned char)e;
			} else {
				c = (unsigned char)e;
			}
		}
		if (n + 1 < cap) out[n++] = (char)c;
	}
	if (*p >= end || **p != '"') return -1;
	(*p)++;
	if (cap > 0) out[n] = '\0';
	return 0;
}

static int parse_json_num(const char **p, const char *end, double *out) {
	skip_ws(p, end);
	if (*p >= end) return -1;
	char tmp[64];
	size_t n = 0;
	const char *s = *p;
	while (s < end && n + 1 < sizeof(tmp)) {
		char c = *s;
		if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
			tmp[n++] = c;
			s++;
		} else {
			break;
		}
	}
	if (n == 0) return -1;
	tmp[n] = '\0';
	char *ep = NULL;
	double v = strtod(tmp, &ep);
	if (ep == tmp || !isfinite(v)) return -1;
	*out = v;
	*p += (size_t)(ep - tmp);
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
		skip_ws(p, end);
		if (*p < end && **p == ']') {
			out[i] = 0.0;
			continue;
		}
		if (parse_json_num(p, end, &out[i]) != 0) {
			out[i] = 0.0;
			skip_json_val(p, end);
		}
		skip_ws(p, end);
		if (*p < end && **p == ',') (*p)++;
	}
	while (*p < end) {
		skip_ws(p, end);
		if (*p >= end) break;
		if (**p == ']') {
			(*p)++;
			break;
		}
		skip_json_val(p, end);
		skip_ws(p, end);
		if (*p < end && **p == ',') (*p)++;
	}
	return 0;
}

static double clamp01(double v) {
	if (!isfinite(v) || v < 0.0) return 0.0;
	if (v > 1.0) return 1.0;
	return v;
}

typedef struct pending_parent {
	int64_t child_id;
	int64_t parent_id;
} pending_parent;

static void sync_single_part(const char **p, const char *end, pending_parent **pp, size_t *pp_len, size_t *pp_cap) {
	skip_ws(p, end);
	if (*p >= end || **p != '{') {
		skip_json_val(p, end);
		return;
	}
	(*p)++;
	int64_t id = 0;
	int64_t parent_id = 0;
	int has_parent_id = 0;
	char name[128] = "Part";
	char cls[64] = "Part";
	char material[64] = "";
	char material_variant[64] = "";
	char shape[32] = "";
	char brick_color[64] = "";
	char top_surface[32] = "";
	char bottom_surface[32] = "";
	char front_surface[32] = "";
	char back_surface[32] = "";
	char left_surface[32] = "";
	char right_surface[32] = "";
	double pos[3] = {0, 0, 0};
	double rot[3] = {0, 0, 0};
	double pivot_off[3] = {0, 0, 0};
	double size[3] = {4, 1, 2};
	double color[3] = {0.639, 0.635, 0.647};
	double transparency = 0.0;
	double reflectance = 0.0;
	int has_pos = 0, has_rot = 0, has_pivot_off = 0, has_size = 0, has_color = 0;
	int has_fx = 0, has_fy = 0, has_fz = 0;
	int has_sx = 0, has_sy = 0, has_sz = 0;
	int has_r = 0, has_g = 0, has_b = 0;
	int anchored = 0, has_anch = 0;
	int can_collide = 1, has_cc = 0;
	int cast_shadow = 1, has_cs = 0;
	int can_touch = 1, has_ct = 0;
	int can_query = 1, has_cq = 0;
	int locked = 0, has_locked = 0;
	int massless = 0, has_massless = 0;
	int archivable = 1, has_archivable = 0;
	int has_tr = 0, has_ref = 0;
	int has_mat = 0, has_mv = 0, has_shape = 0, has_bc = 0;
	int has_top = 0, has_bot = 0, has_front = 0, has_back = 0, has_left = 0, has_right = 0;
	char tags_buf[16][64];
	size_t tags_len = 0;
	struct {
		char key[64];
		int type; /* 0 = str, 1 = num, 2 = bool */
		char sval[128];
		double nval;
		int bval;
	} attrs_buf[16];
	size_t attrs_len = 0;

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
		const char *val_start = *p;
		if (strcmp(key, "id") == 0) {
			double d = 0;
			if (parse_json_num(p, end, &d) == 0 && d > 0.0) id = (int64_t)d;
		} else if (strcmp(key, "parentId") == 0) {
			double d = 0;
			if (parse_json_num(p, end, &d) == 0 && d >= 0.0) {
				parent_id = (int64_t)d;
				has_parent_id = 1;
			}
		} else if (strcmp(key, "name") == 0) {
			(void)parse_json_str(p, end, name, sizeof(name));
		} else if (strcmp(key, "className") == 0) {
			(void)parse_json_str(p, end, cls, sizeof(cls));
		} else if (strcmp(key, "position") == 0) {
			if (parse_json_vec3(p, end, pos) == 0) has_pos = 1;
		} else if (strcmp(key, "rotation") == 0) {
			if (parse_json_vec3(p, end, rot) == 0) has_rot = 1;
		} else if (strcmp(key, "pivotOffset") == 0 || strcmp(key, "PivotOffset") == 0) {
			if (parse_json_vec3(p, end, pivot_off) == 0) has_pivot_off = 1;
		} else if (strcmp(key, "x") == 0) {
			if (parse_json_num(p, end, &pos[0]) == 0) has_fx = 1;
		} else if (strcmp(key, "y") == 0) {
			if (parse_json_num(p, end, &pos[1]) == 0) has_fy = 1;
		} else if (strcmp(key, "z") == 0) {
			if (parse_json_num(p, end, &pos[2]) == 0) has_fz = 1;
		} else if (strcmp(key, "size") == 0) {
			if (parse_json_vec3(p, end, size) == 0) has_size = 1;
		} else if (strcmp(key, "sx") == 0) {
			if (parse_json_num(p, end, &size[0]) == 0) has_sx = 1;
		} else if (strcmp(key, "sy") == 0) {
			if (parse_json_num(p, end, &size[1]) == 0) has_sy = 1;
		} else if (strcmp(key, "sz") == 0) {
			if (parse_json_num(p, end, &size[2]) == 0) has_sz = 1;
		} else if (strcmp(key, "color") == 0) {
			if (parse_json_vec3(p, end, color) == 0) has_color = 1;
		} else if (strcmp(key, "r") == 0) {
			if (parse_json_num(p, end, &color[0]) == 0) has_r = 1;
		} else if (strcmp(key, "g") == 0) {
			if (parse_json_num(p, end, &color[1]) == 0) has_g = 1;
		} else if (strcmp(key, "b") == 0) {
			if (parse_json_num(p, end, &color[2]) == 0) has_b = 1;
		} else if (strcmp(key, "anchored") == 0) {
			if (parse_json_bool(p, end, &anchored) == 0) has_anch = 1;
		} else if (strcmp(key, "canCollide") == 0) {
			if (parse_json_bool(p, end, &can_collide) == 0) has_cc = 1;
		} else if (strcmp(key, "castShadow") == 0) {
			if (parse_json_bool(p, end, &cast_shadow) == 0) has_cs = 1;
		} else if (strcmp(key, "canTouch") == 0) {
			if (parse_json_bool(p, end, &can_touch) == 0) has_ct = 1;
		} else if (strcmp(key, "canQuery") == 0) {
			if (parse_json_bool(p, end, &can_query) == 0) has_cq = 1;
		} else if (strcmp(key, "locked") == 0) {
			if (parse_json_bool(p, end, &locked) == 0) has_locked = 1;
		} else if (strcmp(key, "massless") == 0) {
			if (parse_json_bool(p, end, &massless) == 0) has_massless = 1;
		} else if (strcmp(key, "archivable") == 0) {
			if (parse_json_bool(p, end, &archivable) == 0) has_archivable = 1;
		} else if (strcmp(key, "transparency") == 0) {
			if (parse_json_num(p, end, &transparency) == 0) has_tr = 1;
		} else if (strcmp(key, "reflectance") == 0) {
			if (parse_json_num(p, end, &reflectance) == 0) has_ref = 1;
		} else if (strcmp(key, "material") == 0) {
			if (parse_json_str(p, end, material, sizeof(material)) == 0) has_mat = 1;
		} else if (strcmp(key, "materialVariant") == 0) {
			if (parse_json_str(p, end, material_variant, sizeof(material_variant)) == 0) has_mv = 1;
		} else if (strcmp(key, "shape") == 0) {
			if (parse_json_str(p, end, shape, sizeof(shape)) == 0) has_shape = 1;
		} else if (strcmp(key, "brickColor") == 0 || strcmp(key, "BrickColor") == 0) {
			if (parse_json_str(p, end, brick_color, sizeof(brick_color)) == 0) has_bc = 1;
		} else if (strcmp(key, "topSurface") == 0) {
			if (parse_json_str(p, end, top_surface, sizeof(top_surface)) == 0) has_top = 1;
		} else if (strcmp(key, "bottomSurface") == 0) {
			if (parse_json_str(p, end, bottom_surface, sizeof(bottom_surface)) == 0) has_bot = 1;
		} else if (strcmp(key, "frontSurface") == 0) {
			if (parse_json_str(p, end, front_surface, sizeof(front_surface)) == 0) has_front = 1;
		} else if (strcmp(key, "backSurface") == 0) {
			if (parse_json_str(p, end, back_surface, sizeof(back_surface)) == 0) has_back = 1;
		} else if (strcmp(key, "leftSurface") == 0) {
			if (parse_json_str(p, end, left_surface, sizeof(left_surface)) == 0) has_left = 1;
		} else if (strcmp(key, "rightSurface") == 0) {
			if (parse_json_str(p, end, right_surface, sizeof(right_surface)) == 0) has_right = 1;
		} else if (strcmp(key, "tags") == 0) {
			skip_ws(p, end);
			if (*p < end && **p == '[') {
				(*p)++;
				while (*p < end) {
					skip_ws(p, end);
					if (*p < end && **p == ']') {
						(*p)++;
						break;
					}
					char tbuf[64];
					if (parse_json_str(p, end, tbuf, sizeof(tbuf)) == 0) {
						if (tbuf[0] != '\0' && tags_len < 16) {
							memcpy(tags_buf[tags_len], tbuf, sizeof(tbuf));
							tags_len++;
						}
					} else {
						skip_json_val(p, end);
					}
					skip_ws(p, end);
					if (*p < end && **p == ',') (*p)++;
				}
			} else {
				skip_json_val(p, end);
			}
		} else if (strcmp(key, "attributes") == 0) {
			skip_ws(p, end);
			if (*p < end && **p == '{') {
				(*p)++;
				while (*p < end) {
					skip_ws(p, end);
					if (*p < end && **p == '}') {
						(*p)++;
						break;
					}
					char ak[64];
					if (parse_json_str(p, end, ak, sizeof(ak)) != 0) break;
					skip_ws(p, end);
					if (*p < end && **p == ':') (*p)++;
					skip_ws(p, end);
					if (attrs_len < 16 && ak[0] != '\0' && *p < end) {
						double dn = 0.0;
						int bi = 0;
						if (**p == '"' && parse_json_str(p, end, attrs_buf[attrs_len].sval,
						                                 sizeof(attrs_buf[attrs_len].sval)) == 0) {
							memcpy(attrs_buf[attrs_len].key, ak, sizeof(ak));
							attrs_buf[attrs_len].type = 0;
							attrs_len++;
						} else if (parse_json_bool(p, end, &bi) == 0) {
							memcpy(attrs_buf[attrs_len].key, ak, sizeof(ak));
							attrs_buf[attrs_len].type = 2;
							attrs_buf[attrs_len].bval = bi;
							attrs_len++;
						} else if (parse_json_num(p, end, &dn) == 0) {
							memcpy(attrs_buf[attrs_len].key, ak, sizeof(ak));
							attrs_buf[attrs_len].type = 1;
							attrs_buf[attrs_len].nval = dn;
							attrs_len++;
						} else {
							skip_json_val(p, end);
						}
					} else {
						skip_json_val(p, end);
					}
					skip_ws(p, end);
					if (*p < end && **p == ',') (*p)++;
				}
			} else {
				skip_json_val(p, end);
			}
		} else {
			skip_json_val(p, end);
		}
		if (*p == val_start) skip_json_val(p, end);
		skip_ws(p, end);
		if (*p < end && **p == ',') (*p)++;
	}

	if (!has_pos && has_fx && has_fy && has_fz) has_pos = 1;
	if (!has_size && has_sx && has_sy && has_sz) has_size = 1;
	if (!has_color && has_r && has_g && has_b) has_color = 1;
	if (has_color) {
		double scale = (color[0] > 1.0 || color[1] > 1.0 || color[2] > 1.0) ? (1.0 / 255.0) : 1.0;
		color[0] = clamp01(color[0] * scale);
		color[1] = clamp01(color[1] * scale);
		color[2] = clamp01(color[2] * scale);
	}

	if (!g_vm) return;
	hw_luau_val part = hw_luau_nil();
	if (id > 0) {
		tracked_inst *existing = find_tracked(id);
		if (existing && existing->tbl && !existing->deleted) {
			part = hw_luau_table_val(existing->tbl);
		}
	}
	if (part.type != HW_LUAU_TABLE || !part.as.t) {
		hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
		hw_luau_val by_name = hw_luau_roblox_find_child(ws, name);
		if (by_name.type == HW_LUAU_TABLE && by_name.as.t) {
			int64_t existing_id = peek_id(by_name.as.t);
			if (id <= 0 || existing_id == 0 || existing_id == id) {
				part = by_name;
			}
		}
	}
	if (part.type != HW_LUAU_TABLE || !part.as.t) {
		if (cls[0] != '\0' && strcmp(cls, "Part") != 0 && g_orig_instance_new.type != HW_LUAU_NIL) {
			hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
			hw_luau_val iargs[2] = {make_str_val(g_vm, cls), ws};
			(void)hw_luau_vm_call(g_vm, g_orig_instance_new, iargs, 2, &part);
		} else {
			part = hw_luau_roblox_create_part(g_vm, name);
		}
	}
	if (part.type != HW_LUAU_TABLE || !part.as.t) return;
	init_basepart_defaults(g_vm, part.as.t, cls);
	hw_luau_table_set_str(g_vm, part.as.t, "Name", make_str_val(g_vm, name));
	if (id > 0) {
		hw_luau_table_set_str(g_vm, part.as.t, "_studioId", hw_luau_num((double)id));
		if (id >= g_next_id) g_next_id = id + 1;
	}
	if (has_pos) {
		(void)hw_luau_roblox_set_part_pos(g_vm, part, pos[0], pos[1], pos[2]);
		hw_luau_val cfv = hw_luau_table_get_str(part.as.t, "CFrame");
		if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
			hw_luau_table_set_str(g_vm, cfv.as.t, "X", hw_luau_num(pos[0]));
			hw_luau_table_set_str(g_vm, cfv.as.t, "Y", hw_luau_num(pos[1]));
			hw_luau_table_set_str(g_vm, cfv.as.t, "Z", hw_luau_num(pos[2]));
		}
	}
	if (has_rot) {
		const double deg2rad = 3.14159265358979323846 / 180.0;
		hw_luau_val cfv = hw_luau_table_get_str(part.as.t, "CFrame");
		if (cfv.type == HW_LUAU_TABLE && cfv.as.t) {
			hw_luau_table_set_str(g_vm, cfv.as.t, "_rx", hw_luau_num(rot[0] * deg2rad));
			hw_luau_table_set_str(g_vm, cfv.as.t, "_ry", hw_luau_num(rot[1] * deg2rad));
			hw_luau_table_set_str(g_vm, cfv.as.t, "_rz", hw_luau_num(rot[2] * deg2rad));
		}
		hw_luau_table_set_str(g_vm, part.as.t, "Orientation",
		                      make_vec3_like(g_vm, part.as.t, rot[0], rot[1], rot[2]));
	}
	if (has_pivot_off) {
		hw_luau_table_set_str(g_vm, part.as.t, "PivotOffset",
		                      make_vec3_like(g_vm, part.as.t, pivot_off[0], pivot_off[1], pivot_off[2]));
	}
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
	} else if (has_bc && brick_color[0] != '\0') {
		hw_luau_val bc_lib = hw_luau_vm_get_global(g_vm, "BrickColor");
		if (bc_lib.type == HW_LUAU_TABLE && bc_lib.as.t) {
			hw_luau_val bc_new = hw_luau_table_get_str(bc_lib.as.t, "new");
			hw_luau_val bc_args[1] = {make_str_val(g_vm, brick_color)};
			hw_luau_val bc_val = hw_luau_nil();
			if (hw_luau_vm_call(g_vm, bc_new, bc_args, 1, &bc_val) == HW_LUAU_OK &&
			    bc_val.type == HW_LUAU_TABLE && bc_val.as.t) {
				hw_luau_table_set_str(g_vm, part.as.t, "BrickColor", bc_val);
				hw_luau_val bc_col = hw_luau_table_get_str(bc_val.as.t, "Color");
				if (bc_col.type == HW_LUAU_TABLE && bc_col.as.t) {
					hw_luau_table_set_str(g_vm, part.as.t, "Color", bc_col);
				}
			}
		}
	}
	if (has_anch) hw_luau_table_set_str(g_vm, part.as.t, "Anchored", hw_luau_bool(anchored));
	if (has_cc) hw_luau_table_set_str(g_vm, part.as.t, "CanCollide", hw_luau_bool(can_collide));
	if (has_cs) hw_luau_table_set_str(g_vm, part.as.t, "CastShadow", hw_luau_bool(cast_shadow));
	if (has_ct) hw_luau_table_set_str(g_vm, part.as.t, "CanTouch", hw_luau_bool(can_touch));
	if (has_cq) hw_luau_table_set_str(g_vm, part.as.t, "CanQuery", hw_luau_bool(can_query));
	if (has_locked) hw_luau_table_set_str(g_vm, part.as.t, "Locked", hw_luau_bool(locked));
	if (has_massless) hw_luau_table_set_str(g_vm, part.as.t, "Massless", hw_luau_bool(massless));
	if (has_archivable) hw_luau_table_set_str(g_vm, part.as.t, "Archivable", hw_luau_bool(archivable));
	if (has_tr) hw_luau_table_set_str(g_vm, part.as.t, "Transparency", hw_luau_num(transparency));
	if (has_ref) hw_luau_table_set_str(g_vm, part.as.t, "Reflectance", hw_luau_num(reflectance));
	if (has_mat) hw_luau_table_set_str(g_vm, part.as.t, "Material", make_str_val(g_vm, material));
	if (has_mv) hw_luau_table_set_str(g_vm, part.as.t, "MaterialVariant", make_str_val(g_vm, material_variant));
	if (has_shape) hw_luau_table_set_str(g_vm, part.as.t, "Shape", make_str_val(g_vm, shape));
	if (has_top) hw_luau_table_set_str(g_vm, part.as.t, "TopSurface", make_str_val(g_vm, top_surface));
	if (has_bot) hw_luau_table_set_str(g_vm, part.as.t, "BottomSurface", make_str_val(g_vm, bottom_surface));
	if (has_front) hw_luau_table_set_str(g_vm, part.as.t, "FrontSurface", make_str_val(g_vm, front_surface));
	if (has_back) hw_luau_table_set_str(g_vm, part.as.t, "BackSurface", make_str_val(g_vm, back_surface));
	if (has_left) hw_luau_table_set_str(g_vm, part.as.t, "LeftSurface", make_str_val(g_vm, left_surface));
	if (has_right) hw_luau_table_set_str(g_vm, part.as.t, "RightSurface", make_str_val(g_vm, right_surface));
	if (tags_len > 0) {
		hw_luau_val add_fn = hw_luau_vm_get_global(g_vm, "__hwInstAddTag");
		if (add_fn.type == HW_LUAU_FUNC || add_fn.type == HW_LUAU_CFUNC) {
			for (size_t i = 0; i < tags_len; i++) {
				hw_luau_val targs[2] = {part, make_str_val(g_vm, tags_buf[i])};
				hw_luau_val dummy;
				(void)hw_luau_vm_call(g_vm, add_fn, targs, 2, &dummy);
			}
		}
	}
	if (attrs_len > 0) {
		hw_luau_val av = hw_luau_table_get_str(part.as.t, "_attrs");
		hw_luau_table *at = (av.type == HW_LUAU_TABLE && av.as.t) ? av.as.t : hw_luau_table_new(g_vm);
		if (at) {
			if (av.type != HW_LUAU_TABLE) {
				hw_luau_table_set_str(g_vm, part.as.t, "_attrs", hw_luau_table_val(at));
			}
			for (size_t i = 0; i < attrs_len; i++) {
				hw_luau_val val = (attrs_buf[i].type == 0)   ? make_str_val(g_vm, attrs_buf[i].sval)
				                  : (attrs_buf[i].type == 1) ? hw_luau_num(attrs_buf[i].nval)
				                                             : hw_luau_bool(attrs_buf[i].bval);
				hw_luau_table_set_str(g_vm, at, attrs_buf[i].key, val);
			}
		}
	}
	if (has_parent_id && parent_id == 0) {
		hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
		if (ws.type == HW_LUAU_TABLE && ws.as.t && ws.as.t != part.as.t) {
			hw_luau_val pargs[3] = {part, make_str_val(g_vm, "Parent"), ws};
			hw_luau_val dummy;
			(void)hw_luau_vm_call(g_vm, g_orig_inst_newindex, pargs, 3, &dummy);
		}
	} else if (has_parent_id && parent_id > 0) {
		tracked_inst *pti = find_tracked(parent_id);
		if (pti && pti->tbl && !pti->deleted && pti->tbl != part.as.t) {
			hw_luau_val pargs[3] = {part, make_str_val(g_vm, "Parent"), hw_luau_table_val(pti->tbl)};
			hw_luau_val dummy;
			(void)hw_luau_vm_call(g_vm, g_orig_inst_newindex, pargs, 3, &dummy);
		} else if (!pti && pp && pp_len && pp_cap && id > 0 && id != parent_id) {
			if (*pp_len == *pp_cap) {
				size_t ncap = *pp_cap ? (*pp_cap * 2) : 16;
				if (ncap <= SIZE_MAX / sizeof(**pp)) {
					pending_parent *np = (pending_parent *)realloc(*pp, ncap * sizeof(*np));
					if (np) {
						*pp = np;
						*pp_cap = ncap;
					}
				}
			}
			if (*pp_len < *pp_cap) {
				(*pp)[*pp_len].child_id = id;
				(*pp)[*pp_len].parent_id = parent_id;
				(*pp_len)++;
			}
		}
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
	if (n > STUDIO_LUAU_MAX_ALLOC_BYTES) return NULL;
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

	/* Hook Instance.__index and Instance.__newindex on the shared instance metatable. */
	hw_luau_val ws = hw_luau_roblox_workspace(g_vm);
	if (ws.type == HW_LUAU_TABLE && ws.as.t) {
		hw_luau_table_set_str(g_vm, ws.as.t, "_studioId", hw_luau_num(0.0));
		hw_luau_table *inst_mt = hw_luau_table_get_metatable(ws.as.t);
		if (inst_mt) {
			g_orig_inst_index = hw_luau_table_get_str(inst_mt, "__index");
			hw_luau_table_set_str(g_vm, inst_mt, "__index", hw_luau_cfunc_val(studio_inst_index_fn));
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

	/* Install temporary C helpers consumed by the Luau bootstrap chunks. */
	hw_luau_vm_set_global(g_vm, "__hwStudioRecSelection", hw_luau_cfunc_val(studio_rec_selection_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioRecWaypoint", hw_luau_cfunc_val(studio_rec_waypoint_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioAdornClear", hw_luau_cfunc_val(studio_adorn_clear_fn));
	hw_luau_vm_set_global(g_vm, "__hwStudioAdornAdd", hw_luau_cfunc_val(studio_adorn_add_fn));

	clear_output();
	clear_muts();
	clear_adornments();

	int fail_rc = 0;
	if (hw_luau_vm_exec(g_vm, STUDIO_BOOTSTRAP_SERVICES_LUAU, strlen(STUDIO_BOOTSTRAP_SERVICES_LUAU)) !=
	    HW_LUAU_OK) {
		fail_rc = -3;
	} else if (hw_luau_vm_exec(g_vm, STUDIO_BOOTSTRAP_TASK_LUAU, strlen(STUDIO_BOOTSTRAP_TASK_LUAU)) !=
	           HW_LUAU_OK) {
		fail_rc = -4;
	} else if (hw_luau_vm_exec(g_vm, STUDIO_BOOTSTRAP_TYPES_LUAU, strlen(STUDIO_BOOTSTRAP_TYPES_LUAU)) !=
	           HW_LUAU_OK) {
		fail_rc = -5;
	}
	if (fail_rc != 0) {
		hw_luau_vm_free(g_vm);
		g_vm = NULL;
		g_orig_inst_index = hw_luau_nil();
		g_orig_inst_newindex = hw_luau_nil();
		g_orig_instance_new = hw_luau_nil();
		return fail_rc;
	}
	clear_output();
	clear_muts();
	return 0;
}

HW_WASM_EXPORT int hw_studio_luau_sync_scene(const char *scene_json, size_t len) {
	if (g_in_exec) return -2;
	if (!g_vm && hw_studio_luau_init() != 0) return -1;
	if (!scene_json || len == 0) return 0;
	if (len > STUDIO_LUAU_MAX_SCENE_BYTES) return -1;

	g_in_sync = 1;
	pending_parent *pp = NULL;
	size_t pp_len = 0;
	size_t pp_cap = 0;
	int64_t *sel_ids = NULL;
	size_t sel_len = 0;
	size_t sel_cap = 0;
	int has_sel = 0;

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
			const char *val_start = p;
			if (strcmp(key, "snapMove") == 0) {
				double v = 1.0;
				if (parse_json_num(&p, end, &v) == 0 && v >= 0.0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "LinearSnapIncrement", hw_luau_num(v));
						hw_luau_table_set_str(g_vm, ds.as.t, "LinearSnapEnabled", hw_luau_bool(v > 0.0));
					}
					hw_luau_val ss = hw_luau_vm_get_global(g_vm, "StudioService");
					if (ss.type == HW_LUAU_TABLE && ss.as.t) {
						hw_luau_table_set_str(g_vm, ss.as.t, "GridSize", hw_luau_num(v));
					}
				}
			} else if (strcmp(key, "snapRotate") == 0) {
				double v = 15.0;
				if (parse_json_num(&p, end, &v) == 0 && v >= 0.0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "AngleSnapIncrement", hw_luau_num(v));
						hw_luau_table_set_str(g_vm, ds.as.t, "AngleSnapEnabled", hw_luau_bool(v > 0.0));
					}
					hw_luau_val ss = hw_luau_vm_get_global(g_vm, "StudioService");
					if (ss.type == HW_LUAU_TABLE && ss.as.t) {
						hw_luau_table_set_str(g_vm, ss.as.t, "RotateIncrement", hw_luau_num(v));
					}
				}
			} else if (strcmp(key, "showPivotIndicator") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "ShowPivotIndicator", hw_luau_bool(b));
					}
				}
			} else if (strcmp(key, "useLocalSpace") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ss = hw_luau_vm_get_global(g_vm, "StudioService");
					if (ss.type == HW_LUAU_TABLE && ss.as.t) {
						hw_luau_table_set_str(g_vm, ss.as.t, "UseLocalSpace", hw_luau_bool(b));
					}
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "DraggerCoordinateSpace",
						                      make_str_val(g_vm, b ? "Local" : "World"));
					}
				}
			} else if (strcmp(key, "collisionsEnabled") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "CollisionsEnabled", hw_luau_bool(b));
					}
				}
			} else if (strcmp(key, "jointsEnabled") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "JointsEnabled", hw_luau_bool(b));
					}
				}
			} else if (strcmp(key, "alignDraggedObjects") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "AlignDraggedObjects",
						                      hw_luau_bool(b));
					}
				}
			} else if (strcmp(key, "showHover") == 0) {
				int b = 0;
				if (parse_json_bool(&p, end, &b) == 0) {
					hw_luau_val ds = hw_luau_vm_get_global(g_vm, "DraggerService");
					if (ds.type == HW_LUAU_TABLE && ds.as.t) {
						hw_luau_table_set_str(g_vm, ds.as.t, "ShowHover", hw_luau_bool(b));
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
						sync_single_part(&p, end, &pp, &pp_len, &pp_cap);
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
					has_sel = 1;
					sel_len = 0;
					while (p < end) {
						skip_ws(&p, end);
						if (p < end && *p == ']') {
							p++;
							break;
						}
						double sid = 0.0;
						if (parse_json_num(&p, end, &sid) == 0 && sid > 0.0) {
							if (sel_len == sel_cap) {
								size_t ncap = sel_cap ? sel_cap * 2 : 16;
								if (ncap <= SIZE_MAX / sizeof(*sel_ids)) {
									int64_t *np = (int64_t *)realloc(sel_ids, ncap * sizeof(*np));
									if (np) {
										sel_ids = np;
										sel_cap = ncap;
									}
								}
							}
							if (sel_len < sel_cap) sel_ids[sel_len++] = (int64_t)sid;
						} else {
							skip_json_val(&p, end);
						}
						skip_ws(&p, end);
						if (p < end && *p == ',') p++;
					}
				} else {
					skip_json_val(&p, end);
				}
			} else {
				skip_json_val(&p, end);
			}
			if (p == val_start) skip_json_val(&p, end);
			skip_ws(&p, end);
			if (p < end && *p == ',') p++;
		}
	}

	for (size_t i = 0; i < pp_len; i++) {
		tracked_inst *cti = find_tracked(pp[i].child_id);
		tracked_inst *pti = find_tracked(pp[i].parent_id);
		if (cti && pti && cti->tbl && pti->tbl && !cti->deleted && !pti->deleted && cti->tbl != pti->tbl) {
			hw_luau_val pargs[3] = {hw_luau_table_val(cti->tbl), make_str_val(g_vm, "Parent"),
			                        hw_luau_table_val(pti->tbl)};
			hw_luau_val dummy;
			(void)hw_luau_vm_call(g_vm, g_orig_inst_newindex, pargs, 3, &dummy);
			snapshot_tracked(g_vm, cti);
		}
	}
	free(pp);

	if (has_sel) {
		hw_luau_table *sel_list = hw_luau_table_new(g_vm);
		if (sel_list) {
			int64_t idx = 1;
			for (size_t i = 0; i < sel_len; i++) {
				tracked_inst *ti = find_tracked(sel_ids[i]);
				if (ti && ti->tbl && !ti->deleted) {
					hw_luau_table_set_idx(g_vm, sel_list, idx++, hw_luau_table_val(ti->tbl));
				} else {
					hw_luau_table_set_idx(g_vm, sel_list, idx++, hw_luau_num((double)sel_ids[i]));
				}
			}
			hw_luau_val sel = hw_luau_vm_get_global(g_vm, "Selection");
			if (sel.type == HW_LUAU_TABLE && sel.as.t) {
				hw_luau_val set_fn = hw_luau_table_get_str(sel.as.t, "Set");
				hw_luau_val call_args[2] = {sel, hw_luau_table_val(sel_list)};
				hw_luau_val dummy;
				(void)hw_luau_vm_call(g_vm, set_fn, call_args, 2, &dummy);
			}
		}
	}
	free(sel_ids);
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
		if (m->has_pos) {
			sb_append(sb, ",\"position\":");
			sb_append_json_vec3(sb, m->pos);
		}
		if (m->has_rot) {
			sb_append(sb, ",\"rotation\":");
			sb_append_json_vec3(sb, m->rot);
		}
		if (m->has_pivot_off) {
			sb_append(sb, ",\"pivotOffset\":");
			sb_append_json_vec3(sb, m->pivot_off);
		}
		if (m->has_size) {
			sb_append(sb, ",\"size\":");
			sb_append_json_vec3(sb, m->size);
		}
		if (m->has_color) {
			sb_append(sb, ",\"color\":");
			sb_append_json_vec3(sb, m->color);
		}
		if (m->has_anchored) sb_appendf(sb, ",\"anchored\":%s", m->anchored ? "true" : "false");
		if (m->has_can_collide) sb_appendf(sb, ",\"canCollide\":%s", m->can_collide ? "true" : "false");
		if (m->has_cast_shadow) sb_appendf(sb, ",\"castShadow\":%s", m->cast_shadow ? "true" : "false");
		if (m->has_can_touch) sb_appendf(sb, ",\"canTouch\":%s", m->can_touch ? "true" : "false");
		if (m->has_can_query) sb_appendf(sb, ",\"canQuery\":%s", m->can_query ? "true" : "false");
		if (m->has_locked) sb_appendf(sb, ",\"locked\":%s", m->locked ? "true" : "false");
		if (m->has_massless) sb_appendf(sb, ",\"massless\":%s", m->massless ? "true" : "false");
		if (m->has_transparency) {
			sb_append(sb, ",\"transparency\":");
			sb_append_json_num(sb, m->transparency, 0);
		}
		if (m->has_reflectance) {
			sb_append(sb, ",\"reflectance\":");
			sb_append_json_num(sb, m->reflectance, 0);
		}
		if (m->has_material) {
			sb_append(sb, ",\"material\":");
			sb_append_json_str(sb, m->material);
		}
		if (m->has_material_variant) {
			sb_append(sb, ",\"materialVariant\":");
			sb_append_json_str(sb, m->material_variant);
		}
		if (m->has_shape) {
			sb_append(sb, ",\"shape\":");
			sb_append_json_str(sb, m->shape);
		}
		if (m->has_top_surface) {
			sb_append(sb, ",\"topSurface\":");
			sb_append_json_str(sb, m->top_surface);
		}
		if (m->has_bottom_surface) {
			sb_append(sb, ",\"bottomSurface\":");
			sb_append_json_str(sb, m->bottom_surface);
		}
		if (m->has_front_surface) {
			sb_append(sb, ",\"frontSurface\":");
			sb_append_json_str(sb, m->front_surface);
		}
		if (m->has_back_surface) {
			sb_append(sb, ",\"backSurface\":");
			sb_append_json_str(sb, m->back_surface);
		}
		if (m->has_left_surface) {
			sb_append(sb, ",\"leftSurface\":");
			sb_append_json_str(sb, m->left_surface);
		}
		if (m->has_right_surface) {
			sb_append(sb, ",\"rightSurface\":");
			sb_append_json_str(sb, m->right_surface);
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
	if (g_in_exec) {
		return dup_str("{\"ok\":false,\"error\":\"Re-entrant execution is not permitted\",\"steps\":0,"
		               "\"output\":[],\"mutations\":[],\"adornments\":[]}");
	}
	if (!g_vm && hw_studio_luau_init() != 0) {
		return dup_str("{\"ok\":false,\"error\":\"VM init failed\",\"steps\":0,\"output\":[],\"mutations\":[],"
		               "\"adornments\":[]}");
	}
	if (len > STUDIO_LUAU_MAX_SOURCE_BYTES) {
		return dup_str("{\"ok\":false,\"error\":\"Source exceeds 2 MiB limit\",\"steps\":0,\"output\":[],"
		               "\"mutations\":[],\"adornments\":[]}");
	}
	g_in_exec = 1;
	clear_output();
	clear_muts();
	hw_luau_vm_clear_output(g_vm);
	hw_luau_vm_set_step_budget(g_vm, STUDIO_LUAU_STEP_BUDGET);

	hw_luau_err rc = hw_luau_vm_exec(g_vm, src ? src : "", src ? len : 0);
	if (rc == HW_LUAU_OK) {
		hw_luau_val flush_fn = hw_luau_vm_get_global(g_vm, "__hwFlushDeferred");
		if (flush_fn.type == HW_LUAU_FUNC || flush_fn.type == HW_LUAU_CFUNC) {
			hw_luau_val dummy;
			(void)hw_luau_vm_call(g_vm, flush_fn, NULL, 0, &dummy);
		}
	}
	flush_tracked_mutations(g_vm);
	const char *err = (rc == HW_LUAU_OK) ? "" : hw_luau_vm_last_error(g_vm);
	uint64_t steps = hw_luau_vm_steps_used(g_vm);
	g_in_exec = 0;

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

HW_WASM_EXPORT char *hw_studio_luau_step(double dt) {
	if (!isfinite(dt) || dt < 0.0) dt = 1.0 / 60.0;
	char buf[96];
	int n = snprintf(buf, sizeof(buf), "if __hwStep then __hwStep(%.12g) end", dt);
	if (n < 0) n = 0;
	return hw_studio_luau_exec(buf, (size_t)n);
}
