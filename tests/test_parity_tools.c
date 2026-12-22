/*
 * tests/test_parity_tools.c - Compare the live C11 MCP server against the
 * checked-in Node mcp/server.mjs baseline in tests/parity/server.json.
 *
 * This test reads the baseline JSON from disk and never invokes Node, so the
 * parity contract remains verifiable after the Node files are removed.
 */
#include "mcp/hw_mcp.h"
#include "test.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
	J_NULL,
	J_BOOL,
	J_NUM,
	J_STR,
	J_ARR,
	J_OBJ
} jtype_t;

typedef struct jval jval_t;

typedef struct {
	char *key;
	jval_t *val;
} jpair_t;

struct jval {
	jtype_t type;
	union {
		bool b;
		char *str;
		struct {
			jval_t **items;
			size_t len;
			size_t cap;
		} arr;
		struct {
			jpair_t *pairs;
			size_t len;
			size_t cap;
		} obj;
	} u;
};

typedef struct {
	const char *p;
	const char *end;
	bool err;
} jparse_t;

static void jfree(jval_t *v) {
	if (!v) return;
	if (v->type == J_STR || v->type == J_NUM) {
		free(v->u.str);
	} else if (v->type == J_ARR) {
		for (size_t i = 0; i < v->u.arr.len; i++) {
			jfree(v->u.arr.items[i]);
		}
		free(v->u.arr.items);
	} else if (v->type == J_OBJ) {
		for (size_t i = 0; i < v->u.obj.len; i++) {
			free(v->u.obj.pairs[i].key);
			jfree(v->u.obj.pairs[i].val);
		}
		free(v->u.obj.pairs);
	}
	free(v);
}

static jval_t *jnew(jtype_t t) {
	jval_t *v = calloc(1, sizeof(*v));
	if (v) v->type = t;
	return v;
}

static void skip_ws(jparse_t *jp) {
	while (jp->p < jp->end && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r')) {
		jp->p++;
	}
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static bool buf_push(char **buf, size_t *len, size_t *cap, char c) {
	if (*len + 2 > *cap) {
		size_t ncap = (*cap == 0) ? 64 : (*cap * 2);
		char *nb = realloc(*buf, ncap);
		if (!nb) return false;
		*buf = nb;
		*cap = ncap;
	}
	(*buf)[(*len)++] = c;
	(*buf)[*len] = '\0';
	return true;
}

static bool push_utf8(char **buf, size_t *len, size_t *cap, unsigned int cp) {
	if (cp <= 0x7F) {
		return buf_push(buf, len, cap, (char)cp);
	}
	if (cp <= 0x7FF) {
		return buf_push(buf, len, cap, (char)(0xC0 | (cp >> 6))) && buf_push(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
	}
	if (cp <= 0xFFFF) {
		return buf_push(buf, len, cap, (char)(0xE0 | (cp >> 12))) &&
		       buf_push(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3F))) &&
		       buf_push(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
	}
	return buf_push(buf, len, cap, (char)(0xF0 | (cp >> 18))) &&
	       buf_push(buf, len, cap, (char)(0x80 | ((cp >> 12) & 0x3F))) &&
	       buf_push(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3F))) &&
	       buf_push(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
}

static char *parse_string_raw(jparse_t *jp) {
	if (jp->p >= jp->end || *jp->p != '"') {
		jp->err = true;
		return NULL;
	}
	jp->p++;
	char *buf = malloc(1);
	if (!buf) {
		jp->err = true;
		return NULL;
	}
	buf[0] = '\0';
	size_t len = 0;
	size_t cap = 1;
	while (jp->p < jp->end) {
		char c = *jp->p++;
		if (c == '"') return buf;
		if (c == '\\') {
			if (jp->p >= jp->end) break;
			char e = *jp->p++;
			if (e == '"' || e == '\\' || e == '/') {
				if (!buf_push(&buf, &len, &cap, e)) break;
			} else if (e == 'b') {
				if (!buf_push(&buf, &len, &cap, '\b')) break;
			} else if (e == 'f') {
				if (!buf_push(&buf, &len, &cap, '\f')) break;
			} else if (e == 'n') {
				if (!buf_push(&buf, &len, &cap, '\n')) break;
			} else if (e == 'r') {
				if (!buf_push(&buf, &len, &cap, '\r')) break;
			} else if (e == 't') {
				if (!buf_push(&buf, &len, &cap, '\t')) break;
			} else if (e == 'u') {
				if (jp->end - jp->p < 4) break;
				int h0 = hex_val(jp->p[0]);
				int h1 = hex_val(jp->p[1]);
				int h2 = hex_val(jp->p[2]);
				int h3 = hex_val(jp->p[3]);
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) break;
				jp->p += 4;
				unsigned int cp = (unsigned int)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
				/* Decode UTF-16 surrogate pairs so comparisons match raw UTF-8 strings. */
				if (cp >= 0xD800 && cp <= 0xDBFF && jp->end - jp->p >= 6 && jp->p[0] == '\\' && jp->p[1] == 'u') {
					int l0 = hex_val(jp->p[2]);
					int l1 = hex_val(jp->p[3]);
					int l2 = hex_val(jp->p[4]);
					int l3 = hex_val(jp->p[5]);
					if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
						unsigned int low = (unsigned int)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
						if (low >= 0xDC00 && low <= 0xDFFF) {
							jp->p += 6;
							cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
						}
					}
				}
				if (!push_utf8(&buf, &len, &cap, cp)) break;
			} else {
				break;
			}
		} else {
			if (!buf_push(&buf, &len, &cap, c)) break;
		}
	}
	free(buf);
	jp->err = true;
	return NULL;
}

static jval_t *parse_value(jparse_t *jp);

static jval_t *parse_array(jparse_t *jp) {
	jp->p++;
	jval_t *arr = jnew(J_ARR);
	if (!arr) {
		jp->err = true;
		return NULL;
	}
	skip_ws(jp);
	if (jp->p < jp->end && *jp->p == ']') {
		jp->p++;
		return arr;
	}
	while (jp->p < jp->end) {
		jval_t *item = parse_value(jp);
		if (!item || jp->err) {
			jfree(item);
			jfree(arr);
			return NULL;
		}
		if (arr->u.arr.len == arr->u.arr.cap) {
			size_t ncap = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
			jval_t **ni = realloc(arr->u.arr.items, ncap * sizeof(*ni));
			if (!ni) {
				jfree(item);
				jfree(arr);
				jp->err = true;
				return NULL;
			}
			arr->u.arr.items = ni;
			arr->u.arr.cap = ncap;
		}
		arr->u.arr.items[arr->u.arr.len++] = item;
		skip_ws(jp);
		if (jp->p < jp->end && *jp->p == ',') {
			jp->p++;
			skip_ws(jp);
			continue;
		}
		if (jp->p < jp->end && *jp->p == ']') {
			jp->p++;
			return arr;
		}
		break;
	}
	jfree(arr);
	jp->err = true;
	return NULL;
}

static jval_t *parse_object(jparse_t *jp) {
	jp->p++;
	jval_t *obj = jnew(J_OBJ);
	if (!obj) {
		jp->err = true;
		return NULL;
	}
	skip_ws(jp);
	if (jp->p < jp->end && *jp->p == '}') {
		jp->p++;
		return obj;
	}
	while (jp->p < jp->end) {
		skip_ws(jp);
		char *key = parse_string_raw(jp);
		if (!key) {
			jfree(obj);
			return NULL;
		}
		skip_ws(jp);
		if (jp->p >= jp->end || *jp->p != ':') {
			free(key);
			jfree(obj);
			jp->err = true;
			return NULL;
		}
		jp->p++;
		jval_t *val = parse_value(jp);
		if (!val || jp->err) {
			free(key);
			jfree(val);
			jfree(obj);
			return NULL;
		}
		if (obj->u.obj.len == obj->u.obj.cap) {
			size_t ncap = obj->u.obj.cap ? obj->u.obj.cap * 2 : 8;
			jpair_t *np = realloc(obj->u.obj.pairs, ncap * sizeof(*np));
			if (!np) {
				free(key);
				jfree(val);
				jfree(obj);
				jp->err = true;
				return NULL;
			}
			obj->u.obj.pairs = np;
			obj->u.obj.cap = ncap;
		}
		obj->u.obj.pairs[obj->u.obj.len].key = key;
		obj->u.obj.pairs[obj->u.obj.len].val = val;
		obj->u.obj.len++;
		skip_ws(jp);
		if (jp->p < jp->end && *jp->p == ',') {
			jp->p++;
			continue;
		}
		if (jp->p < jp->end && *jp->p == '}') {
			jp->p++;
			return obj;
		}
		break;
	}
	jfree(obj);
	jp->err = true;
	return NULL;
}

static jval_t *parse_value(jparse_t *jp) {
	skip_ws(jp);
	if (jp->p >= jp->end) {
		jp->err = true;
		return NULL;
	}
	char c = *jp->p;
	if (c == '{') return parse_object(jp);
	if (c == '[') return parse_array(jp);
	if (c == '"') {
		char *s = parse_string_raw(jp);
		if (!s) return NULL;
		jval_t *v = jnew(J_STR);
		if (!v) {
			free(s);
			jp->err = true;
			return NULL;
		}
		v->u.str = s;
		return v;
	}
	if (jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
		jp->p += 4;
		jval_t *v = jnew(J_BOOL);
		if (v) v->u.b = true;
		return v;
	}
	if (jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
		jp->p += 5;
		jval_t *v = jnew(J_BOOL);
		if (v) v->u.b = false;
		return v;
	}
	if (jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
		jp->p += 4;
		return jnew(J_NULL);
	}
	if (c == '-' || isdigit((unsigned char)c)) {
		const char *start = jp->p;
		while (jp->p < jp->end && (isdigit((unsigned char)*jp->p) || *jp->p == '-' || *jp->p == '+' || *jp->p == '.' ||
		                           *jp->p == 'e' || *jp->p == 'E')) {
			jp->p++;
		}
		size_t n = (size_t)(jp->p - start);
		char *s = malloc(n + 1);
		if (!s) {
			jp->err = true;
			return NULL;
		}
		memcpy(s, start, n);
		s[n] = '\0';
		jval_t *v = jnew(J_NUM);
		if (!v) {
			free(s);
			jp->err = true;
			return NULL;
		}
		v->u.str = s;
		return v;
	}
	jp->err = true;
	return NULL;
}

static jval_t *json_parse(const char *text, size_t len) {
	jparse_t jp = {text, text + len, false};
	jval_t *v = parse_value(&jp);
	if (!v || jp.err) {
		jfree(v);
		return NULL;
	}
	skip_ws(&jp);
	if (jp.p != jp.end) {
		jfree(v);
		return NULL;
	}
	return v;
}

static const jval_t *jget(const jval_t *obj, const char *key) {
	if (!obj || obj->type != J_OBJ) return NULL;
	for (size_t i = 0; i < obj->u.obj.len; i++) {
		if (strcmp(obj->u.obj.pairs[i].key, key) == 0) {
			return obj->u.obj.pairs[i].val;
		}
	}
	return NULL;
}

static const char *jstr(const jval_t *v) {
	return (v && v->type == J_STR) ? v->u.str : NULL;
}

static char *read_file_all(const char *path, size_t *out_len) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[n] = '\0';
	if (out_len) *out_len = n;
	return buf;
}

static jval_t *load_baseline(void) {
	const char *candidates[] = {
#ifdef HW_PARITY_BASELINE_PATH
	    HW_PARITY_BASELINE_PATH,
#endif
	    "tests/parity/server.json",
	    "../tests/parity/server.json",
	    "../../tests/parity/server.json",
	    "/home/dev/src/holyWisp/tests/parity/server.json",
	    NULL,
	};
	for (int i = 0; candidates[i]; i++) {
		size_t len = 0;
		char *raw = read_file_all(candidates[i], &len);
		if (!raw) continue;
		jval_t *doc = json_parse(raw, len);
		free(raw);
		if (doc) return doc;
		fprintf(stderr, "parity: failed to parse %s\n", candidates[i]);
		return NULL;
	}
	fprintf(stderr, "parity: could not find tests/parity/server.json\n");
	return NULL;
}

static jval_t *call_c11_rpc(const char *req) {
	FILE *f = tmpfile();
	if (!f) return NULL;
	int rc = hw_mcp_handle_line(req, f);
	if (rc != 0) {
		fclose(f);
		return NULL;
	}
	fflush(f);
	long sz = ftell(f);
	if (sz <= 0) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[n] = '\0';
	jval_t *v = json_parse(buf, n);
	free(buf);
	return v;
}

static bool arr_contains_str(const jval_t *arr, const char *s) {
	if (!arr || arr->type != J_ARR) return false;
	for (size_t i = 0; i < arr->u.arr.len; i++) {
		const char *item = jstr(arr->u.arr.items[i]);
		if (item && strcmp(item, s) == 0) return true;
	}
	return false;
}

static int compare_required(const char *tool, const char *path, const jval_t *exp_schema, const jval_t *act_schema) {
	int diffs = 0;
	const jval_t *exp_req = jget(exp_schema, "required");
	const jval_t *act_req = jget(act_schema, "required");
	size_t exp_len = (exp_req && exp_req->type == J_ARR) ? exp_req->u.arr.len : 0;
	size_t act_len = (act_req && act_req->type == J_ARR) ? act_req->u.arr.len : 0;

	for (size_t i = 0; i < exp_len; i++) {
		const char *s = jstr(exp_req->u.arr.items[i]);
		if (s && !arr_contains_str(act_req, s)) {
			fprintf(stderr, "PARITY DIFF [%s] %s.required missing '%s'\n", tool, path, s);
			diffs++;
		}
	}
	for (size_t i = 0; i < act_len; i++) {
		const char *s = jstr(act_req->u.arr.items[i]);
		if (s && !arr_contains_str(exp_req, s)) {
			fprintf(stderr, "PARITY DIFF [%s] %s.required extra '%s'\n", tool, path, s);
			diffs++;
		}
	}
	return diffs;
}

static int compare_schema(const char *tool, const char *path, const jval_t *exp, const jval_t *act) {
	int diffs = 0;
	const char *et = jstr(jget(exp, "type"));
	const char *at = jstr(jget(act, "type"));
	if ((et != NULL) != (at != NULL) || (et && at && strcmp(et, at) != 0)) {
		fprintf(stderr, "PARITY DIFF [%s] %s.type expected='%s' actual='%s'\n", tool, path, et ? et : "<none>",
		        at ? at : "<none>");
		diffs++;
	}

	diffs += compare_required(tool, path, exp, act);

	const jval_t *exp_props = jget(exp, "properties");
	const jval_t *act_props = jget(act, "properties");
	if (exp_props && exp_props->type == J_OBJ) {
		for (size_t i = 0; i < exp_props->u.obj.len; i++) {
			const char *k = exp_props->u.obj.pairs[i].key;
			const jval_t *ev = exp_props->u.obj.pairs[i].val;
			const jval_t *av = jget(act_props, k);
			if (!av) {
				fprintf(stderr, "PARITY DIFF [%s] %s.properties missing '%s'\n", tool, path, k);
				diffs++;
				continue;
			}
			char child[512];
			snprintf(child, sizeof(child), "%s.properties.%s", path, k);
			diffs += compare_schema(tool, child, ev, av);
		}
	}
	if (act_props && act_props->type == J_OBJ) {
		for (size_t i = 0; i < act_props->u.obj.len; i++) {
			const char *k = act_props->u.obj.pairs[i].key;
			if (!jget(exp_props, k)) {
				fprintf(stderr, "PARITY DIFF [%s] %s.properties extra '%s'\n", tool, path, k);
				diffs++;
			}
		}
	}
	return diffs;
}

static const jval_t *find_tool(const jval_t *tools_arr, const char *name) {
	if (!tools_arr || tools_arr->type != J_ARR) return NULL;
	for (size_t i = 0; i < tools_arr->u.arr.len; i++) {
		const jval_t *t = tools_arr->u.arr.items[i];
		const char *tn = jstr(jget(t, "name"));
		if (tn && strcmp(tn, name) == 0) return t;
	}
	return NULL;
}

static void test_parity_tools_list(void) {
	jval_t *base = load_baseline();
	CHECK(base != NULL, "load tests/parity/server.json");

	jval_t *c11 = call_c11_rpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}");
	CHECK(c11 != NULL, "C11 tools/list returns valid JSON");

	const jval_t *exp_tools = jget(jget(jget(base, "tools_list"), "result"), "tools");
	const jval_t *act_tools = jget(jget(c11, "result"), "tools");
	CHECK(exp_tools != NULL && exp_tools->type == J_ARR, "baseline tools array");
	CHECK(act_tools != NULL && act_tools->type == J_ARR, "C11 tools array");

	int diffs = 0;
	for (size_t i = 0; i < exp_tools->u.arr.len; i++) {
		const jval_t *et = exp_tools->u.arr.items[i];
		const char *name = jstr(jget(et, "name"));
		if (!name) continue;
		const jval_t *at = find_tool(act_tools, name);
		if (!at) {
			fprintf(stderr, "PARITY DIFF [%s] tool missing in C11 tools/list\n", name);
			diffs++;
			continue;
		}
		const char *ed = jstr(jget(et, "description"));
		const char *ad = jstr(jget(at, "description"));
		if ((ed != NULL) != (ad != NULL) || (ed && ad && strcmp(ed, ad) != 0)) {
			fprintf(stderr, "PARITY DIFF [%s] description mismatch\n", name);
			diffs++;
		}
		diffs += compare_schema(name, "inputSchema", jget(et, "inputSchema"), jget(at, "inputSchema"));
	}

	jfree(c11);
	jfree(base);
	if (diffs != 0) {
		fprintf(stderr, "parity tools/list total diffs: %d\n", diffs);
	}
	CHECK_EQ(diffs, 0);
}

static int compare_obj_keys(const char *tool, const char *ctx, const jval_t *exp, const jval_t *act) {
	int diffs = 0;
	if (!exp || exp->type != J_OBJ || !act || act->type != J_OBJ) return 0;
	for (size_t i = 0; i < exp->u.obj.len; i++) {
		const char *k = exp->u.obj.pairs[i].key;
		if (!jget(act, k)) {
			fprintf(stderr, "PARITY KEY DIFF [%s] %s missing key '%s'\n", tool, ctx, k);
			diffs++;
		}
	}
	for (size_t i = 0; i < act->u.obj.len; i++) {
		const char *k = act->u.obj.pairs[i].key;
		if (!jget(exp, k)) {
			fprintf(stderr, "PARITY KEY DIFF [%s] %s extra key '%s'\n", tool, ctx, k);
			diffs++;
		}
	}
	return diffs;
}

static void json_escape_append(FILE *out, const char *s) {
	fputc('"', out);
	for (; *s; s++) {
		if (*s == '"' || *s == '\\') {
			fputc('\\', out);
			fputc(*s, out);
		} else if (*s == '\n') {
			fputs("\\n", out);
		} else if (*s == '\r') {
			fputs("\\r", out);
		} else if (*s == '\t') {
			fputs("\\t", out);
		} else {
			fputc(*s, out);
		}
	}
	fputc('"', out);
}

static void json_write_val(FILE *out, const jval_t *v) {
	if (!v || v->type == J_NULL) {
		fputs("null", out);
	} else if (v->type == J_BOOL) {
		fputs(v->u.b ? "true" : "false", out);
	} else if (v->type == J_NUM) {
		fputs(v->u.str, out);
	} else if (v->type == J_STR) {
		json_escape_append(out, v->u.str);
	} else if (v->type == J_ARR) {
		fputc('[', out);
		for (size_t i = 0; i < v->u.arr.len; i++) {
			if (i > 0) fputc(',', out);
			json_write_val(out, v->u.arr.items[i]);
		}
		fputc(']', out);
	} else if (v->type == J_OBJ) {
		fputc('{', out);
		for (size_t i = 0; i < v->u.obj.len; i++) {
			if (i > 0) fputc(',', out);
			json_escape_append(out, v->u.obj.pairs[i].key);
			fputc(':', out);
			json_write_val(out, v->u.obj.pairs[i].val);
		}
		fputc('}', out);
	}
}

static void test_parity_tools_call_keys(void) {
	/* Safe local deterministic subset that does not require SSH, edge, or live internet. */
	static const char *const comparable_tools[] = {
	    "hw_service_add",     "hw_service_delete",   "hw_site_toggle",    "hw_config_apply", "hw_config_edit",
	    "hw_config_delete",   "hw_deploy",           "hw_verify",         "hw_ship",         "hw_deploy_status",
	    "hw_deploy_rollback", "hw_dev_stop",         "hw_dev_restart",    "hw_dev_logs",     "hw_worktree_status",
	    "hw_worktree_sync",   "hw_worktree_cleanup", "hw_diagnose_error", "hw_cf_pages",     "hw_pm_deploy",
	    "hw_cf_deploy",       "hw_cf_cutover",       "hw_npm_publish",    "hw_npm_sync",     NULL,
	};

	jval_t *base = load_baseline();
	CHECK(base != NULL, "load tests/parity/server.json");
	const jval_t *calls = jget(base, "tools_call");
	CHECK(calls != NULL && calls->type == J_OBJ, "baseline tools_call object");

	int diffs = 0;
	for (int i = 0; comparable_tools[i]; i++) {
		const char *name = comparable_tools[i];
		/* Skip tools whose baseline arguments trigger live builds or production deploys. */
		if (strcmp(name, "hw_verify") == 0 || strcmp(name, "hw_pm_deploy") == 0) {
			continue;
		}
		const jval_t *entry = jget(calls, name);
		if (!entry) continue;
		const jval_t *args = jget(entry, "arguments");
		const jval_t *exp_resp = jget(entry, "response");
		const jval_t *to_entry = jget(entry, "_timeout");
		const jval_t *to_resp = jget(exp_resp, "_timeout");
		if ((to_entry && to_entry->type == J_BOOL && to_entry->u.b) ||
		    (to_resp && to_resp->type == J_BOOL && to_resp->u.b)) {
			continue;
		}
		const jval_t *exp_res = jget(exp_resp, "result");
		if (!exp_res || exp_res->type != J_OBJ) continue;

		FILE *rf = tmpfile();
		CHECK(rf != NULL, "tmpfile for request");
		fputs("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":", rf);
		json_escape_append(rf, name);
		fputs(",\"arguments\":", rf);
		json_write_val(rf, args);
		fputs("}}", rf);
		fflush(rf);
		long rsz = ftell(rf);
		rewind(rf);
		char *req = malloc((size_t)rsz + 1);
		CHECK(req != NULL, "malloc request");
		size_t rn = fread(req, 1, (size_t)rsz, rf);
		req[rn] = '\0';
		fclose(rf);

		jval_t *act_resp = call_c11_rpc(req);
		free(req);
		if (!act_resp) {
			fprintf(stderr, "PARITY KEY DIFF [%s] C11 returned invalid JSON\n", name);
			diffs++;
			continue;
		}
		const jval_t *act_res = jget(act_resp, "result");
		if (!act_res || act_res->type != J_OBJ) {
			fprintf(stderr, "PARITY KEY DIFF [%s] C11 missing result object\n", name);
			diffs++;
			jfree(act_resp);
			continue;
		}
		diffs += compare_obj_keys(name, "result", exp_res, act_res);

		const jval_t *exp_c = jget(exp_res, "content");
		const jval_t *act_c = jget(act_res, "content");
		if (exp_c && exp_c->type == J_ARR && exp_c->u.arr.len > 0 && act_c && act_c->type == J_ARR &&
		    act_c->u.arr.len > 0) {
			diffs += compare_obj_keys(name, "result.content[0]", exp_c->u.arr.items[0], act_c->u.arr.items[0]);
			const char *et = jstr(jget(exp_c->u.arr.items[0], "text"));
			const char *at = jstr(jget(act_c->u.arr.items[0], "text"));
			if (et && at) {
				jval_t *ej = json_parse(et, strlen(et));
				jval_t *aj = json_parse(at, strlen(at));
				if (ej && ej->type == J_OBJ && aj && aj->type == J_OBJ) {
					diffs += compare_obj_keys(name, "result.content[0].text(json)", ej, aj);
				}
				jfree(ej);
				jfree(aj);
			}
		}
		jfree(act_resp);
	}

	jfree(base);
	if (diffs != 0) {
		fprintf(stderr, "parity tools/call keys total diffs: %d\n", diffs);
	}
	CHECK_EQ(diffs, 0);
}

static void test_parity_c11_only_tools(void) {
	/* Ensure the 10 C11-only tools stay present with valid schemas across the migration. */
	static const char *const c11_only[] = {
	    "hw_ci",
	    "hw_mdn_compat",
	    "hw_mdn_doc",
	    "hw_mdn_interface",
	    "hw_mdn_search",
	    "hw_roblox_class",
	    "hw_roblox_doc",
	    "hw_roblox_enum",
	    "hw_roblox_search",
	    "hw_roblox_wiki",
	    NULL,
	};

	jval_t *c11 = call_c11_rpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}");
	CHECK(c11 != NULL, "C11 tools/list returns valid JSON");
	const jval_t *act_tools = jget(jget(c11, "result"), "tools");
	CHECK(act_tools != NULL && act_tools->type == J_ARR, "C11 tools array");

	int missing = 0;
	for (int i = 0; c11_only[i]; i++) {
		const char *name = c11_only[i];
		const jval_t *t = find_tool(act_tools, name);
		if (!t) {
			fprintf(stderr, "PARITY C11-ONLY MISSING [%s]\n", name);
			missing++;
			continue;
		}
		const char *desc = jstr(jget(t, "description"));
		const jval_t *schema = jget(t, "inputSchema");
		const char *stype = jstr(jget(schema, "type"));
		const jval_t *props = jget(schema, "properties");
		if (!desc || desc[0] == '\0') {
			fprintf(stderr, "PARITY C11-ONLY INVALID [%s] empty description\n", name);
			missing++;
		}
		if (!schema || !stype || strcmp(stype, "object") != 0 || !props || props->type != J_OBJ) {
			fprintf(stderr, "PARITY C11-ONLY INVALID [%s] invalid inputSchema\n", name);
			missing++;
		}
	}

	jfree(c11);
	CHECK_EQ(missing, 0);
}

int main(void) {
	RUN(test_parity_tools_list);
	RUN(test_parity_tools_call_keys);
	RUN(test_parity_c11_only_tools);
	return 0;
}
