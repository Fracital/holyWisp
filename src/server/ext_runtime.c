/*
 * src/server/ext_runtime.c - Pure C11 Chrome extension host registry, manifest/DNR JSON loader,
 * storage.{local,sync,session,managed}, virtual alarms, and pluggable JS engine bridge.
 */
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "ext_internal.h"

#include <ctype.h>
#ifndef _WIN32
#include <dlfcn.h>
#endif
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW_EXT_MAX_ALARMS_PER_EXT   64
#define HW_EXT_MAX_ALARM_FIRES_STEP 1024

// ---- Minimal self-contained C11 JSON AST parser (zero third-party deps) -----------------------

enum jtype {
	J_NULL = 0,
	J_BOOL,
	J_NUM,
	J_STR,
	J_ARR,
	J_OBJ
};

typedef struct jval jval;

typedef struct jpair {
	char *key;
	jval *val;
} jpair;

struct jval {
	enum jtype type;
	int bval;
	double nval;
	char *sval;
	jval **items;
	size_t count;
	jpair *pairs;
	size_t pair_count;
};

static void jval_free(jval *v) {
	if (!v) return;
	if (v->type == J_STR)
		free(v->sval);
	else if (v->type == J_ARR) {
		for (size_t i = 0; i < v->count; i++) jval_free(v->items[i]);
		free(v->items);
	} else if (v->type == J_OBJ) {
		for (size_t i = 0; i < v->pair_count; i++) {
			free(v->pairs[i].key);
			jval_free(v->pairs[i].val);
		}
		free(v->pairs);
	}
	free(v);
}

typedef struct jparser {
	const char *s;
	size_t len;
	size_t pos;
	int depth;
} jparser;

static void jskip_ws(jparser *p) {
	while (p->pos < p->len) {
		char c = p->s[p->pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
			p->pos++;
		else
			break;
	}
}

static char *jparse_string_raw(jparser *p) {
	if (p->pos >= p->len || p->s[p->pos] != '"') return NULL;
	p->pos++;
	size_t cap = 32, len = 0;
	char *buf = malloc(cap);
	if (!buf) return NULL;
	while (p->pos < p->len) {
		char c = p->s[p->pos++];
		if (c == '"') {
			buf[len] = '\0';
			return buf;
		}
		if (c == '\\') {
			if (p->pos >= p->len) break;
			char e = p->s[p->pos++];
			switch (e) {
			case '"':
				c = '"';
				break;
			case '\\':
				c = '\\';
				break;
			case '/':
				c = '/';
				break;
			case 'b':
				c = '\b';
				break;
			case 'f':
				c = '\f';
				break;
			case 'n':
				c = '\n';
				break;
			case 'r':
				c = '\r';
				break;
			case 't':
				c = '\t';
				break;
			case 'u': {
				if (p->pos + 4 > p->len) {
					free(buf);
					return NULL;
				}
				char hex[5];
				memcpy(hex, p->s + p->pos, 4);
				hex[4] = '\0';
				p->pos += 4;
				unsigned long cp = strtoul(hex, NULL, 16);
				c = (cp < 0x80) ? (char)cp : '?';
				break;
			}
			default:
				c = e;
				break;
			}
		}
		if (len + 2 > cap) {
			size_t ncap = cap * 2;
			char *nb = realloc(buf, ncap);
			if (!nb) {
				free(buf);
				return NULL;
			}
			buf = nb;
			cap = ncap;
		}
		buf[len++] = c;
	}
	free(buf);
	return NULL;
}

static jval *jparse_value(jparser *p);

static jval *jparse_array(jparser *p) {
	p->pos++; // skip '['
	jval *v = calloc(1, sizeof(*v));
	if (!v) return NULL;
	v->type = J_ARR;
	size_t cap = 0;
	jskip_ws(p);
	if (p->pos < p->len && p->s[p->pos] == ']') {
		p->pos++;
		return v;
	}
	for (;;) {
		jskip_ws(p);
		jval *item = jparse_value(p);
		if (!item) {
			jval_free(v);
			return NULL;
		}
		if (v->count == cap) {
			size_t ncap = cap ? cap * 2 : 4;
			jval **ni = realloc(v->items, ncap * sizeof(*ni));
			if (!ni) {
				jval_free(item);
				jval_free(v);
				return NULL;
			}
			v->items = ni;
			cap = ncap;
		}
		v->items[v->count++] = item;
		jskip_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == ']') {
			p->pos++;
			return v;
		}
		jval_free(v);
		return NULL;
	}
}

static jval *jparse_object(jparser *p) {
	p->pos++; // skip '{'
	jval *v = calloc(1, sizeof(*v));
	if (!v) return NULL;
	v->type = J_OBJ;
	size_t cap = 0;
	jskip_ws(p);
	if (p->pos < p->len && p->s[p->pos] == '}') {
		p->pos++;
		return v;
	}
	for (;;) {
		jskip_ws(p);
		char *key = jparse_string_raw(p);
		if (!key) {
			jval_free(v);
			return NULL;
		}
		jskip_ws(p);
		if (p->pos >= p->len || p->s[p->pos] != ':') {
			free(key);
			jval_free(v);
			return NULL;
		}
		p->pos++;
		jskip_ws(p);
		jval *val = jparse_value(p);
		if (!val) {
			free(key);
			jval_free(v);
			return NULL;
		}
		if (v->pair_count == cap) {
			size_t ncap = cap ? cap * 2 : 4;
			jpair *np = realloc(v->pairs, ncap * sizeof(*np));
			if (!np) {
				free(key);
				jval_free(val);
				jval_free(v);
				return NULL;
			}
			v->pairs = np;
			cap = ncap;
		}
		v->pairs[v->pair_count].key = key;
		v->pairs[v->pair_count].val = val;
		v->pair_count++;
		jskip_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == '}') {
			p->pos++;
			return v;
		}
		jval_free(v);
		return NULL;
	}
}

static jval *jparse_value(jparser *p) {
	if (++p->depth > 64) {
		p->depth--;
		return NULL;
	}
	jskip_ws(p);
	if (p->pos >= p->len) {
		p->depth--;
		return NULL;
	}
	char c = p->s[p->pos];
	jval *v = NULL;
	if (c == '{')
		v = jparse_object(p);
	else if (c == '[')
		v = jparse_array(p);
	else if (c == '"') {
		char *str = jparse_string_raw(p);
		if (str) {
			v = calloc(1, sizeof(*v));
			if (v) {
				v->type = J_STR;
				v->sval = str;
			} else
				free(str);
		}
	} else if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
		p->pos += 4;
		v = calloc(1, sizeof(*v));
		if (v) {
			v->type = J_BOOL;
			v->bval = 1;
		}
	} else if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
		p->pos += 5;
		v = calloc(1, sizeof(*v));
		if (v) {
			v->type = J_BOOL;
			v->bval = 0;
		}
	} else if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
		p->pos += 4;
		v = calloc(1, sizeof(*v));
		if (v) v->type = J_NULL;
	} else if (c == '-' || isdigit((unsigned char)c)) {
		char *end = NULL;
		double d = strtod(p->s + p->pos, &end);
		if (end && end > p->s + p->pos) {
			p->pos = (size_t)(end - p->s);
			v = calloc(1, sizeof(*v));
			if (v) {
				v->type = J_NUM;
				v->nval = d;
			}
		}
	}
	p->depth--;
	return v;
}

static jval *jparse(const char *src, size_t len) {
	jparser p = {.s = src, .len = len, .pos = 0, .depth = 0};
	jval *v = jparse_value(&p);
	return v;
}

static const jval *jobj_get(const jval *obj, const char *key) {
	if (!obj || obj->type != J_OBJ || !key) return NULL;
	for (size_t i = 0; i < obj->pair_count; i++) {
		if (strcmp(obj->pairs[i].key, key) == 0) return obj->pairs[i].val;
	}
	return NULL;
}

static const char *jstr(const jval *v) {
	return (v && v->type == J_STR) ? v->sval : NULL;
}

// ---- Storage / alarm / extension structs ------------------------------------------------------

typedef struct kv_entry {
	char key[HW_EXT_MAX_STORAGE_KEY];
	char *val;
} kv_entry;

typedef struct storage_bag {
	kv_entry *entries;
	size_t count;
	size_t cap;
} storage_bag;

static void storage_bag_free(storage_bag *b) {
	for (size_t i = 0; i < b->count; i++) free(b->entries[i].val);
	free(b->entries);
	b->entries = NULL;
	b->count = 0;
	b->cap = 0;
}

static int storage_bag_set_prev(storage_bag *b, const char *key, const char *val, char **old_out, int *changed_out) {
	if (old_out) *old_out = NULL;
	if (changed_out) *changed_out = 0;
	if (!key || !*key || strlen(key) >= HW_EXT_MAX_STORAGE_KEY || !val) return -1;
	size_t vlen = strlen(val);
	for (size_t i = 0; i < b->count; i++) {
		if (strcmp(b->entries[i].key, key) == 0) {
			if (strcmp(b->entries[i].val, val) == 0) {
				return 0;
			}
			char *copy = malloc(vlen + 1);
			if (!copy) return -1;
			memcpy(copy, val, vlen + 1);
			if (old_out)
				*old_out = b->entries[i].val;
			else
				free(b->entries[i].val);
			b->entries[i].val = copy;
			if (changed_out) *changed_out = 1;
			return 0;
		}
	}
	char *copy = malloc(vlen + 1);
	if (!copy) return -1;
	memcpy(copy, val, vlen + 1);
	if (b->count == b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 8;
		kv_entry *ne = realloc(b->entries, ncap * sizeof(*ne));
		if (!ne) {
			free(copy);
			return -1;
		}
		b->entries = ne;
		b->cap = ncap;
	}
	snprintf(b->entries[b->count].key, sizeof(b->entries[0].key), "%s", key);
	b->entries[b->count].val = copy;
	b->count++;
	if (changed_out) *changed_out = 1;
	return 0;
}

static int storage_bag_get(const storage_bag *b, const char *key, char *out, size_t cap) {
	if (!key || !out || cap == 0) return -1;
	for (size_t i = 0; i < b->count; i++) {
		if (strcmp(b->entries[i].key, key) == 0) {
			size_t len = strlen(b->entries[i].val);
			if (len + 1 > cap) return -1;
			memcpy(out, b->entries[i].val, len + 1);
			return 1;
		}
	}
	return 0;
}

static int storage_bag_remove_prev(storage_bag *b, const char *key, char **old_out) {
	if (old_out) *old_out = NULL;
	if (!key) return -1;
	for (size_t i = 0; i < b->count; i++) {
		if (strcmp(b->entries[i].key, key) == 0) {
			if (old_out)
				*old_out = b->entries[i].val;
			else
				free(b->entries[i].val);
			b->entries[i] = b->entries[--b->count];
			return 0;
		}
	}
	return 0;
}

typedef struct hw_ext_entry {
	hw_ext_manifest manifest;
	hw_ext_compiled_rule *static_rules;
	size_t static_count;
	size_t static_cap;
	hw_ext_compiled_rule *dynamic_rules;
	size_t dynamic_count;
	size_t dynamic_cap;
	hw_ext_compiled_rule *session_rules;
	size_t session_count;
	size_t session_cap;
	storage_bag storage[4]; // local, sync, session, managed
	hw_ext_alarm alarms[HW_EXT_MAX_ALARMS_PER_EXT];
	size_t alarm_count;
	uint64_t virtual_now_ms;
	void *js_ctx;
	_Atomic int refcount;
	int uninstalled;
} hw_ext_entry;

struct hw_ext_registry {
	pthread_rwlock_t rwlock;
	hw_ext_entry *exts[HW_EXT_MAX_EXTENSIONS];
	size_t count;
	hw_ext_js_backend js;
	int has_js;
	hw_ext_webrequest_hook wr_hook;
	void *wr_ud;
	hw_ext_alarm_cb alarm_cb;
	void *alarm_ud;
	hw_ext_storage_on_changed_cb storage_cb;
	void *storage_ud;
};

static pthread_mutex_t g_ext_reg_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_ext_registry *g_ext_reg = NULL;

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	snprintf(dst, cap, "%s", src);
}

static int read_file_all(const char *path, uint8_t **out, size_t *len_out) {
	FILE *fp = fopen(path, "rb");
	if (!fp) return -1;
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return -1;
	}
	long sz = ftell(fp);
	if (sz < 0 || sz > 16 * 1024 * 1024) {
		fclose(fp);
		return -1;
	}
	if (fseek(fp, 0, SEEK_SET) != 0) {
		fclose(fp);
		return -1;
	}
	uint8_t *buf = malloc((size_t)sz + 1u);
	if (!buf) {
		fclose(fp);
		return -1;
	}
	size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, fp) : 0;
	fclose(fp);
	if (n != (size_t)sz) {
		free(buf);
		return -1;
	}
	buf[n] = '\0';
	*out = buf;
	*len_out = n;
	return 0;
}

static int safe_join_path(const char *root, const char *rel, char *out, size_t cap) {
	if (!root || !rel || !*rel || rel[0] == '/') return -1;
	// Reject any '..' path component to keep extension resource reads sandboxed.
	const char *p = rel;
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t seglen = slash ? (size_t)(slash - p) : strlen(p);
		if (seglen == 2 && p[0] == '.' && p[1] == '.') return -1;
		if (!slash) break;
		p = slash + 1;
	}
	int n = snprintf(out, cap, "%s/%s", root, rel);
	if (n < 0 || (size_t)n >= cap) return -1;
	return 0;
}

static void ext_entry_free(hw_ext_entry *e, const hw_ext_js_backend *js, int has_js) {
	if (!e) return;
	if (has_js && js->destroy_ext && e->js_ctx) {
		js->destroy_ext(e->js_ctx, js->backend_ud);
		e->js_ctx = NULL;
	}
	for (size_t i = 0; i < e->static_count; i++) hw_ext_dnr_free_compiled_rule(&e->static_rules[i]);
	free(e->static_rules);
	for (size_t i = 0; i < e->dynamic_count; i++) hw_ext_dnr_free_compiled_rule(&e->dynamic_rules[i]);
	free(e->dynamic_rules);
	for (size_t i = 0; i < e->session_count; i++) hw_ext_dnr_free_compiled_rule(&e->session_rules[i]);
	free(e->session_rules);
	for (int a = 0; a < 4; a++) storage_bag_free(&e->storage[a]);
	free(e);
}

static void ext_entry_release(hw_ext_entry *e, const hw_ext_js_backend *js, int has_js) {
	if (!e) return;
	if (atomic_fetch_sub_explicit(&e->refcount, 1, memory_order_acq_rel) == 1) {
		ext_entry_free(e, js, has_js);
	}
}

static hw_ext_entry *find_entry_locked(const hw_ext_registry *reg, const char *ext_id) {
	if (!ext_id) return NULL;
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->exts[i]->manifest.id, ext_id) == 0) return reg->exts[i];
	}
	return NULL;
}

static enum hw_ext_dnr_action_type parse_action_type(const char *s) {
	if (!s) return HW_EXT_DNR_NONE;
	if (strcmp(s, "allow") == 0) return HW_EXT_DNR_ALLOW;
	if (strcmp(s, "allowAllRequests") == 0) return HW_EXT_DNR_ALLOW_ALL_REQUESTS;
	if (strcmp(s, "block") == 0) return HW_EXT_DNR_BLOCK;
	if (strcmp(s, "upgradeScheme") == 0) return HW_EXT_DNR_UPGRADE_SCHEME;
	if (strcmp(s, "redirect") == 0) return HW_EXT_DNR_REDIRECT;
	if (strcmp(s, "modifyHeaders") == 0) return HW_EXT_DNR_MODIFY_HEADERS;
	return HW_EXT_DNR_NONE;
}

static int compiled_rule_qsort_cmp(const void *pa, const void *pb) {
	const hw_ext_compiled_rule *a = pa;
	const hw_ext_compiled_rule *b = pb;
	int c = hw_ext_dnr_rule_cmp(&a->spec, &b->spec);
	if (c != 0) return c;
	if (a->spec.id != b->spec.id) return (a->spec.id < b->spec.id) ? -1 : 1;
	return 0;
}

static int push_compiled_rule(hw_ext_compiled_rule **arr, size_t *count, size_t *cap, const hw_ext_dnr_rule *spec,
                              char *err, size_t err_cap) {
	hw_ext_compiled_rule cr;
	if (hw_ext_dnr_compile_rule(spec, &cr, err, err_cap) != 0) return -1;
	if (*count == *cap) {
		size_t ncap = *cap ? (*cap * 2) : 16;
		hw_ext_compiled_rule *na = realloc(*arr, ncap * sizeof(*na));
		if (!na) {
			hw_ext_dnr_free_compiled_rule(&cr);
			if (err && err_cap) snprintf(err, err_cap, "out of memory");
			return -1;
		}
		*arr = na;
		*cap = ncap;
	}
	(*arr)[(*count)++] = cr;
	return 0;
}

static int insert_compiled_rule_sorted(hw_ext_compiled_rule **arr, size_t *count, size_t *cap,
                                       const hw_ext_compiled_rule *cr, char *err, size_t err_cap) {
	if (*count == *cap) {
		size_t ncap = *cap ? (*cap * 2) : 16;
		hw_ext_compiled_rule *na = realloc(*arr, ncap * sizeof(*na));
		if (!na) {
			if (err && err_cap) snprintf(err, err_cap, "out of memory");
			return -1;
		}
		*arr = na;
		*cap = ncap;
	}
	size_t lo = 0, hi = *count;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		// Place after equal-precedence rules so same-priority appends avoid shifting.
		if (hw_ext_dnr_rule_cmp(&(*arr)[mid].spec, &cr->spec) <= 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < *count) {
		memmove(&(*arr)[lo + 1], &(*arr)[lo], (*count - lo) * sizeof(**arr));
	}
	(*arr)[lo] = *cr;
	(*count)++;
	return 0;
}

static int remove_compiled_rule_sorted(hw_ext_compiled_rule *arr, size_t *count, int32_t rule_id) {
	for (size_t i = 0; i < *count; i++) {
		if (arr[i].spec.id == rule_id) {
			hw_ext_dnr_free_compiled_rule(&arr[i]);
			if (i + 1 < *count) {
				memmove(&arr[i], &arr[i + 1], (*count - i - 1) * sizeof(*arr));
			}
			(*count)--;
			return 0;
		}
	}
	return -1;
}

static int load_dnr_ruleset_file(hw_ext_entry *e, const char *rel_path, char *err, size_t err_cap) {
	char full[HW_EXT_MAX_PATH * 2];
	if (safe_join_path(e->manifest.root_dir, rel_path, full, sizeof(full)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "invalid DNR rule path: %s", rel_path);
		return -1;
	}
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (read_file_all(full, &raw, &raw_len) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "failed reading DNR rule file: %s", rel_path);
		return -1;
	}
	jval *root = jparse((const char *)raw, raw_len);
	free(raw);
	if (!root || root->type != J_ARR) {
		jval_free(root);
		if (err && err_cap) snprintf(err, err_cap, "DNR rule file must be a JSON array: %s", rel_path);
		return -1;
	}

	for (size_t i = 0; i < root->count; i++) {
		const jval *rj = root->items[i];
		if (!rj || rj->type != J_OBJ) continue;
		hw_ext_dnr_rule spec;
		memset(&spec, 0, sizeof(spec));
		spec.priority = 1;

		const jval *idv = jobj_get(rj, "id");
		if (idv && idv->type == J_NUM) spec.id = (int32_t)idv->nval;
		const jval *pv = jobj_get(rj, "priority");
		if (pv && pv->type == J_NUM && pv->nval >= 1.0) spec.priority = (int32_t)pv->nval;

		const jval *act = jobj_get(rj, "action");
		if (act && act->type == J_OBJ) {
			spec.action = parse_action_type(jstr(jobj_get(act, "type")));
			const jval *redir = jobj_get(act, "redirect");
			if (redir && redir->type == J_OBJ) {
				copy_str(spec.redirect_url, sizeof(spec.redirect_url), jstr(jobj_get(redir, "url")));
			}
		}
		if (spec.action == HW_EXT_DNR_NONE) continue;

		const jval *cond = jobj_get(rj, "condition");
		if (cond && cond->type == J_OBJ) {
			copy_str(spec.url_filter, sizeof(spec.url_filter), jstr(jobj_get(cond, "urlFilter")));
			copy_str(spec.regex_filter, sizeof(spec.regex_filter), jstr(jobj_get(cond, "regexFilter")));
			const jval *cs = jobj_get(cond, "isUrlFilterCaseSensitive");
			if (cs && cs->type == J_BOOL) spec.is_case_sensitive = cs->bval;

			const jval *rd = jobj_get(cond, "requestDomains");
			if (rd && rd->type == J_ARR) {
				for (size_t j = 0; j < rd->count && spec.request_domain_count < HW_EXT_MAX_RULE_DOMAINS; j++) {
					const char *ds = jstr(rd->items[j]);
					if (ds) copy_str(spec.request_domains[spec.request_domain_count++], HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *erd = jobj_get(cond, "excludedRequestDomains");
			if (erd && erd->type == J_ARR) {
				for (size_t j = 0; j < erd->count && spec.excluded_request_domain_count < HW_EXT_MAX_RULE_DOMAINS;
				     j++) {
					const char *ds = jstr(erd->items[j]);
					if (ds)
						copy_str(spec.excluded_request_domains[spec.excluded_request_domain_count++],
						         HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *id = jobj_get(cond, "initiatorDomains");
			if (id && id->type == J_ARR) {
				for (size_t j = 0; j < id->count && spec.initiator_domain_count < HW_EXT_MAX_RULE_DOMAINS; j++) {
					const char *ds = jstr(id->items[j]);
					if (ds) copy_str(spec.initiator_domains[spec.initiator_domain_count++], HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *eid = jobj_get(cond, "excludedInitiatorDomains");
			if (eid && eid->type == J_ARR) {
				for (size_t j = 0; j < eid->count && spec.excluded_initiator_domain_count < HW_EXT_MAX_RULE_DOMAINS;
				     j++) {
					const char *ds = jstr(eid->items[j]);
					if (ds)
						copy_str(spec.excluded_initiator_domains[spec.excluded_initiator_domain_count++],
						         HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *rm = jobj_get(cond, "requestMethods");
			if (rm && rm->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < rm->count; j++) mask |= hw_ext_request_method_from_str(jstr(rm->items[j]));
				spec.request_methods_mask = mask;
			}
			const jval *rt = jobj_get(cond, "resourceTypes");
			if (rt && rt->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < rt->count; j++) mask |= hw_ext_resource_type_from_str(jstr(rt->items[j]));
				spec.resource_types_mask = mask;
			}
			const jval *ert = jobj_get(cond, "excludedResourceTypes");
			if (ert && ert->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < ert->count; j++) mask |= hw_ext_resource_type_from_str(jstr(ert->items[j]));
				spec.excluded_resource_types_mask = mask;
			}
		}

		if (push_compiled_rule(&e->static_rules, &e->static_count, &e->static_cap, &spec, err, err_cap) != 0) {
			jval_free(root);
			return -1;
		}
	}
	jval_free(root);
	return 0;
}

// ---- Public API -------------------------------------------------------------------------------

void hw_ext_derive_id(const void *seed, size_t seed_len, char id_out[HW_EXT_ID_LEN + 1]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(seed, seed_len, digest);
	// Chrome encodes the first 16 bytes of SHA-256 as lowercase letters 'a'..'p'.
	for (size_t i = 0; i < 16; i++) {
		id_out[i * 2] = (char)('a' + ((digest[i] >> 4) & 0x0Fu));
		id_out[i * 2 + 1] = (char)('a' + (digest[i] & 0x0Fu));
	}
	id_out[HW_EXT_ID_LEN] = '\0';
}

// Decodes one Base64 character. Returns -1 for anything outside the alphabet.
static int ext_b64_value(char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

// Decodes a Base64 string into a malloc'ed buffer. Returns NULL on malformed input.
static uint8_t *ext_b64_decode(const char *s, size_t n, size_t *out_len) {
	uint8_t *out = malloc(n / 4 * 3 + 4);
	if (!out) return NULL;
	size_t o = 0;
	uint32_t acc = 0;
	unsigned k = 0;
	int pad = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=') {
			if (k < 2) goto fail;
			pad++;
			acc <<= 6;
			if (++k == 4) {
				out[o++] = (uint8_t)(acc >> 16);
				if (pad == 1) out[o++] = (uint8_t)(acc >> 8);
				k = 0;
			}
			continue;
		}
		int v = ext_b64_value(c);
		if (v < 0 || pad) goto fail;
		acc = acc << 6 | (uint32_t)v;
		if (++k == 4) {
			out[o++] = (uint8_t)(acc >> 16);
			out[o++] = (uint8_t)(acc >> 8);
			out[o++] = (uint8_t)acc;
			k = 0;
			acc = 0;
		}
	}
	if (k != 0) goto fail;
	if (out_len) *out_len = o;
	return out;
fail:
	free(out);
	return NULL;
}

// Chrome derives an unpacked extension's id from the manifest "key" when the manifest carries
// one, and from the absolute install path otherwise. A vendor's webstore id only matches the
// runtime id when the key is present, so the key has to win over the path.
static int ext_derive_id_from_manifest(const jval *root, char id_out[HW_EXT_ID_LEN + 1]) {
	const char *key = jstr(jobj_get(root, "key"));
	if (!key || !*key) return -1;
	size_t der_len = 0;
	uint8_t *der = ext_b64_decode(key, strlen(key), &der_len);
	if (!der || der_len == 0) {
		free(der);
		return -1;
	}
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(der, der_len, digest);
	free(der);
	for (size_t i = 0; i < 16; i++) {
		id_out[i * 2] = (char)('a' + ((digest[i] >> 4) & 0x0Fu));
		id_out[i * 2 + 1] = (char)('a' + (digest[i] & 0x0Fu));
	}
	id_out[HW_EXT_ID_LEN] = '\0';
	return 0;
}

hw_ext_registry *hw_ext_registry_new(void) {
	hw_ext_registry *reg = calloc(1, sizeof(*reg));
	if (!reg) return NULL;
	if (pthread_rwlock_init(&reg->rwlock, NULL) != 0) {
		free(reg);
		return NULL;
	}
	return reg;
}

void hw_ext_registry_free(hw_ext_registry *reg) {
	if (!reg) return;
	hw_ext_entry *entries[HW_EXT_MAX_EXTENSIONS];
	size_t n = 0;
	hw_ext_js_backend js_snap;
	int has_js = 0;
	pthread_rwlock_wrlock(&reg->rwlock);
	n = reg->count;
	js_snap = reg->js;
	has_js = reg->has_js;
	for (size_t i = 0; i < n; i++) {
		entries[i] = reg->exts[i];
		entries[i]->uninstalled = 1;
		reg->exts[i] = NULL;
	}
	reg->count = 0;
	pthread_rwlock_unlock(&reg->rwlock);
	for (size_t i = 0; i < n; i++) {
		ext_entry_release(entries[i], &js_snap, has_js);
	}
	pthread_rwlock_destroy(&reg->rwlock);
	free(reg);
}

int hw_ext_registry_try_attach_v8(hw_ext_registry *reg, const char *so_path) {
	if (!reg) return -1;
#ifdef _WIN32
	(void)so_path;
	return -1;
#else
	typedef const hw_ext_js_backend *(*hw_ext_js_backend_entry_fn)(void);
	void *sym = dlsym(RTLD_DEFAULT, "hw_ext_js_backend_v1");
	if (!sym) {
		const char *path = (so_path && *so_path) ? so_path : getenv("HW_EXT_V8_SO");
		if (!path || !*path) path = "/usr/lib/holywisp/apps/libhw_v8.so";
		void *dl = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
		if (!dl) return -1;
		hw_sys_crash_refresh_modules();
		sym = dlsym(dl, "hw_ext_js_backend_v1");
		if (!sym) return -1;
	}
	hw_ext_js_backend_entry_fn entry = NULL;
	memcpy(&entry, &sym, sizeof(entry));
	if (!entry) return -1;
	const hw_ext_js_backend *be = entry();
	if (!be) return -1;
	hw_ext_registry_set_js_backend(reg, be);
	return 0;
#endif
}

hw_ext_registry *hw_ext_global_registry(void) {
	pthread_mutex_lock(&g_ext_reg_mu);
	if (!g_ext_reg) {
		g_ext_reg = hw_ext_registry_new();
		if (g_ext_reg) {
			const char *auto_v8 = getenv("HW_EXT_AUTO_V8");
			if (!auto_v8 || strcmp(auto_v8, "0") != 0) {
				(void)hw_ext_registry_try_attach_v8(g_ext_reg, NULL);
			}
		}
	}
	hw_ext_registry *reg = g_ext_reg;
	pthread_mutex_unlock(&g_ext_reg_mu);
	return reg;
}

void hw_ext_global_registry_shutdown(void) {
	pthread_mutex_lock(&g_ext_reg_mu);
	hw_ext_registry *reg = g_ext_reg;
	g_ext_reg = NULL;
	pthread_mutex_unlock(&g_ext_reg_mu);
	hw_ext_registry_free(reg);
}

void hw_ext_registry_set_js_backend(hw_ext_registry *reg, const hw_ext_js_backend *backend) {
	if (!reg) return;
	pthread_rwlock_wrlock(&reg->rwlock);
	if (backend) {
		reg->js = *backend;
		reg->has_js = 1;
	} else {
		memset(&reg->js, 0, sizeof(reg->js));
		reg->has_js = 0;
	}
	pthread_rwlock_unlock(&reg->rwlock);
}

void hw_ext_registry_set_webrequest_hook(hw_ext_registry *reg, hw_ext_webrequest_hook hook, void *ud) {
	if (!reg) return;
	pthread_rwlock_wrlock(&reg->rwlock);
	reg->wr_hook = hook;
	reg->wr_ud = ud;
	pthread_rwlock_unlock(&reg->rwlock);
}

void hw_ext_registry_set_alarm_cb(hw_ext_registry *reg, hw_ext_alarm_cb cb, void *ud) {
	if (!reg) return;
	pthread_rwlock_wrlock(&reg->rwlock);
	reg->alarm_cb = cb;
	reg->alarm_ud = ud;
	pthread_rwlock_unlock(&reg->rwlock);
}

void hw_ext_storage_set_on_changed_cb(hw_ext_registry *reg, hw_ext_storage_on_changed_cb cb, void *ud) {
	if (!reg) return;
	pthread_rwlock_wrlock(&reg->rwlock);
	reg->storage_cb = cb;
	reg->storage_ud = ud;
	pthread_rwlock_unlock(&reg->rwlock);
}

static int is_ident_char(unsigned char c) {
	return isalnum(c) || c == '_';
}

static int is_attr_name_char(unsigned char c) {
	return isalnum(c) || c == '_' || c == '-';
}

static int extract_src_attr(const char *attrs, size_t attrs_len, const char **val_out, size_t *len_out) {
	size_t i = 0;
	while (i + 4 <= attrs_len) {
		if ((i == 0 || !is_attr_name_char((unsigned char)attrs[i - 1])) && strncasecmp(attrs + i, "src", 3) == 0 &&
		    (attrs[i + 3] == '=' || isspace((unsigned char)attrs[i + 3]))) {
			size_t j = i + 3;
			while (j < attrs_len && isspace((unsigned char)attrs[j])) j++;
			if (j < attrs_len && attrs[j] == '=') {
				j++;
				while (j < attrs_len && isspace((unsigned char)attrs[j])) j++;
				if (j < attrs_len && (attrs[j] == '"' || attrs[j] == '\'')) {
					char q = attrs[j++];
					size_t vstart = j;
					while (j < attrs_len && attrs[j] != q) j++;
					if (j < attrs_len && j > vstart) {
						if (attrs[vstart] == '/') {
							vstart++;
						}
						if (j > vstart) {
							*val_out = attrs + vstart;
							*len_out = j - vstart;
							return 1;
						}
					}
					return 0;
				}
			}
		}
		i++;
	}
	return 0;
}

static char *dup_slice(const char *s, size_t len) {
	char *buf = malloc(len + 1u);
	if (!buf) return NULL;
	if (len > 0) memcpy(buf, s, len);
	buf[len] = '\0';
	return buf;
}

size_t hw_ext_extract_page_scripts(const char *html, hw_ext_page_script *out, size_t cap) {
	if (!html) return 0;
	const char *p = html;
	size_t found = 0;
	while (*p) {
		const char *lt = strchr(p, '<');
		if (!lt) break;
		if (strncmp(lt, "<!--", 4) == 0) {
			const char *cend = strstr(lt + 4, "-->");
			if (!cend) break;
			p = cend + 3;
			continue;
		}
		if (strncasecmp(lt + 1, "script", 6) != 0 || is_ident_char((unsigned char)lt[7])) {
			p = lt + 1;
			continue;
		}
		const char *attrs = lt + 7;
		const char *gt = attrs;
		char quote = '\0';
		while (*gt) {
			if (quote) {
				if (*gt == quote) quote = '\0';
			} else if (*gt == '"' || *gt == '\'') {
				quote = *gt;
			} else if (*gt == '>') {
				break;
			}
			gt++;
		}
		if (*gt != '>') break;

		size_t attrs_len = (size_t)(gt - attrs);
		const char *body = gt + 1;
		const char *close_lt = NULL;
		const char *scan = body;
		while (*scan) {
			const char *cand = strchr(scan, '<');
			if (!cand) break;
			if (cand[1] == '/' && strncasecmp(cand + 2, "script", 6) == 0) {
				const char *end = cand + 8;
				while (isspace((unsigned char)*end)) end++;
				if (*end == '>') {
					close_lt = cand;
					p = end + 1;
					break;
				}
			}
			scan = cand + 1;
		}
		if (!close_lt) break;

		const char *src = NULL;
		size_t src_len = 0;
		if (extract_src_attr(attrs, attrs_len, &src, &src_len)) {
			if (out && found < cap) {
				char *val = dup_slice(src, src_len);
				if (val) {
					out[found].is_inline = 0;
					out[found].value = val;
					out[found].len = src_len;
				} else {
					out[found].is_inline = 0;
					out[found].value = NULL;
					out[found].len = 0;
				}
			}
			found++;
		} else {
			size_t body_len = (size_t)(close_lt - body);
			int non_ws = 0;
			for (size_t i = 0; i < body_len; i++) {
				if (!isspace((unsigned char)body[i])) {
					non_ws = 1;
					break;
				}
			}
			if (non_ws) {
				if (out && found < cap) {
					char *val = dup_slice(body, body_len);
					if (val) {
						out[found].is_inline = 1;
						out[found].value = val;
						out[found].len = body_len;
					} else {
						out[found].is_inline = 1;
						out[found].value = NULL;
						out[found].len = 0;
					}
				}
				found++;
			}
		}
	}
	return found;
}

void hw_ext_free_page_scripts(hw_ext_page_script *scripts, size_t count) {
	if (!scripts) return;
	for (size_t i = 0; i < count; i++) {
		free(scripts[i].value);
		scripts[i].value = NULL;
		scripts[i].len = 0;
	}
}

int hw_ext_install_dir_seeded(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                              const hw_ext_storage_seed *seeds, size_t seed_count, char id_out[HW_EXT_ID_LEN + 1],
                              char *err, size_t err_cap) {
	if (!reg || !dir_path || !*dir_path) {
		if (err && err_cap) snprintf(err, err_cap, "invalid registry or dir_path");
		return -1;
	}
	if (override_id && strlen(override_id) != HW_EXT_ID_LEN) {
		if (err && err_cap) snprintf(err, err_cap, "override_id must be 32 characters");
		return -1;
	}

	char manifest_path[HW_EXT_MAX_PATH * 2];
	if (safe_join_path(dir_path, "manifest.json", manifest_path, sizeof(manifest_path)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "dir_path too long");
		return -1;
	}
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (read_file_all(manifest_path, &raw, &raw_len) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot read manifest.json in %s", dir_path);
		return -1;
	}
	jval *root = jparse((const char *)raw, raw_len);
	free(raw);
	if (!root || root->type != J_OBJ) {
		jval_free(root);
		if (err && err_cap) snprintf(err, err_cap, "manifest.json is not a valid JSON object");
		return -1;
	}

	const jval *mv = jobj_get(root, "manifest_version");
	int mver = (mv && mv->type == J_NUM) ? (int)mv->nval : 0;
	const char *name = jstr(jobj_get(root, "name"));
	const char *ver = jstr(jobj_get(root, "version"));
	if ((mver != HW_EXT_MV2 && mver != HW_EXT_MV3) || !name || !*name || !ver || !*ver) {
		jval_free(root);
		if (err && err_cap) snprintf(err, err_cap, "manifest.json requires manifest_version (2|3), name, and version");
		return -1;
	}

	hw_ext_entry *e = calloc(1, sizeof(*e));
	if (!e) {
		jval_free(root);
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return -1;
	}
	atomic_init(&e->refcount, 1);
	e->manifest.manifest_version = mver;
	copy_str(e->manifest.name, sizeof(e->manifest.name), name);
	copy_str(e->manifest.version, sizeof(e->manifest.version), ver);
	copy_str(e->manifest.root_dir, sizeof(e->manifest.root_dir), dir_path);
	if (override_id)
		copy_str(e->manifest.id, sizeof(e->manifest.id), override_id);
	else if (ext_derive_id_from_manifest(root, e->manifest.id) != 0) {
		hw_ext_derive_id(dir_path, strlen(dir_path), e->manifest.id);
	}

	const jval *bg = jobj_get(root, "background");
	if (bg && bg->type == J_OBJ) {
		copy_str(e->manifest.service_worker, sizeof(e->manifest.service_worker), jstr(jobj_get(bg, "service_worker")));
		copy_str(e->manifest.bg_page, sizeof(e->manifest.bg_page), jstr(jobj_get(bg, "page")));
		const jval *sc = jobj_get(bg, "scripts");
		if (sc && sc->type == J_ARR) {
			for (size_t i = 0; i < sc->count && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
				const char *s = jstr(sc->items[i]);
				if (s) copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH, s);
			}
		}
	} else {
		// Legacy Chrome Packaged Apps (e.g. LanSchool Student) use app.background.scripts.
		const jval *app = jobj_get(root, "app");
		const jval *app_bg = (app && app->type == J_OBJ) ? jobj_get(app, "background") : NULL;
		const jval *sc = (app_bg && app_bg->type == J_OBJ) ? jobj_get(app_bg, "scripts") : NULL;
		if (sc && sc->type == J_ARR) {
			for (size_t i = 0; i < sc->count && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
				const char *s = jstr(sc->items[i]);
				if (s) copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH, s);
			}
		}
	}
	if (e->manifest.service_worker[0] == '\0' && e->manifest.bg_script_count == 0 && e->manifest.bg_page[0] != '\0') {
		char page_path[HW_EXT_MAX_PATH * 2];
		if (safe_join_path(e->manifest.root_dir, e->manifest.bg_page, page_path, sizeof(page_path)) == 0) {
			uint8_t *html = NULL;
			size_t html_len = 0;
			if (read_file_all(page_path, &html, &html_len) == 0) {
				hw_ext_page_script scripts[HW_EXT_MAX_SCRIPTS];
				size_t found = hw_ext_extract_page_scripts((const char *)html, scripts, HW_EXT_MAX_SCRIPTS);
				size_t stored = found < HW_EXT_MAX_SCRIPTS ? found : HW_EXT_MAX_SCRIPTS;
				for (size_t i = 0; i < stored && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
					if (!scripts[i].is_inline && scripts[i].value && scripts[i].value[0] != '\0') {
						copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH,
						         scripts[i].value);
					}
				}
				hw_ext_free_page_scripts(scripts, stored);
				free(html);
			}
		}
	}

	const jval *perms = jobj_get(root, "permissions");
	if (perms && perms->type == J_ARR) {
		for (size_t i = 0; i < perms->count && e->manifest.permission_count < HW_EXT_MAX_PERMS; i++) {
			const char *s = jstr(perms->items[i]);
			if (s) copy_str(e->manifest.permissions[e->manifest.permission_count++], HW_EXT_MAX_PERM_LEN, s);
		}
	}
	const jval *hperms = jobj_get(root, "host_permissions");
	if (hperms && hperms->type == J_ARR) {
		for (size_t i = 0; i < hperms->count && e->manifest.host_permission_count < HW_EXT_MAX_PERMS; i++) {
			const char *s = jstr(hperms->items[i]);
			if (s) copy_str(e->manifest.host_permissions[e->manifest.host_permission_count++], HW_EXT_MAX_PERM_LEN, s);
		}
	}

	// The Chrome manifest key is "declarativeNetRequest". The extnav staging copies rename it to
	// "declarative_net_request", so both spellings have to be read or those bundles load no rules.
	const jval *dnr = jobj_get(root, "declarativeNetRequest");
	if (!dnr || dnr->type != J_OBJ) dnr = jobj_get(root, "declarative_net_request");
	if (dnr && dnr->type == J_OBJ) {
		const jval *res = jobj_get(dnr, "rule_resources");
		if (res && res->type == J_ARR) {
			for (size_t i = 0; i < res->count && e->manifest.dnr_rule_file_count < HW_EXT_MAX_RULE_FILES; i++) {
				const jval *item = res->items[i];
				if (!item || item->type != J_OBJ) continue;
				const jval *en = jobj_get(item, "enabled");
				if (en && en->type == J_BOOL && !en->bval) continue;
				const char *rpath = jstr(jobj_get(item, "path"));
				if (!rpath || !*rpath) continue;
				copy_str(e->manifest.dnr_rule_files[e->manifest.dnr_rule_file_count++], HW_EXT_MAX_PATH, rpath);
				if (load_dnr_ruleset_file(e, rpath, err, err_cap) != 0) {
					jval_free(root);
					ext_entry_free(e, NULL, 0);
					return -1;
				}
			}
		}
	}
	if (e->static_count > 1) {
		qsort(e->static_rules, e->static_count, sizeof(*e->static_rules), compiled_rule_qsort_cmp);
	}
	jval_free(root);

	hw_ext_js_backend js_snap;
	memset(&js_snap, 0, sizeof(js_snap));
	int run_init = 0;
	hw_ext_manifest manifest_copy;

	pthread_rwlock_wrlock(&reg->rwlock);
	if (reg->count >= HW_EXT_MAX_EXTENSIONS) {
		pthread_rwlock_unlock(&reg->rwlock);
		ext_entry_free(e, NULL, 0);
		if (err && err_cap) snprintf(err, err_cap, "extension registry full");
		return -1;
	}
	if (find_entry_locked(reg, e->manifest.id)) {
		pthread_rwlock_unlock(&reg->rwlock);
		ext_entry_free(e, NULL, 0);
		if (err && err_cap) snprintf(err, err_cap, "extension already installed");
		return -1;
	}
	reg->exts[reg->count++] = e;
	if (id_out) copy_str(id_out, HW_EXT_ID_LEN + 1, e->manifest.id);
	if (reg->has_js && reg->js.init_ext) {
		js_snap = reg->js;
		manifest_copy = e->manifest;
		atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
		run_init = 1;
	}
	pthread_rwlock_unlock(&reg->rwlock);

	// Seed storage before invoking JS startup so cold-start storage.get() calls observe policy.
	if (seeds && seed_count > 0) {
		for (size_t i = 0; i < seed_count; i++) {
			if (!seeds[i].key || !seeds[i].value_json) continue;
			if (seeds[i].area == HW_EXT_STORAGE_MANAGED) {
				(void)hw_ext_storage_seed_managed(reg, e->manifest.id, seeds[i].key, seeds[i].value_json);
			} else {
				(void)hw_ext_storage_set(reg, e->manifest.id, seeds[i].area, seeds[i].key, seeds[i].value_json);
			}
		}
	}

	// Invoke JS init_ext outside the registry lock so startup code may access storage/DNR/alarms.
	if (run_init) {
		void *ctx = js_snap.init_ext(reg, &manifest_copy, js_snap.backend_ud, err, err_cap);
		void *orphan_ctx = NULL;
		pthread_rwlock_wrlock(&reg->rwlock);
		if (!e->uninstalled) {
			e->js_ctx = ctx;
		} else {
			orphan_ctx = ctx;
		}
		pthread_rwlock_unlock(&reg->rwlock);
		if (orphan_ctx && js_snap.destroy_ext) {
			js_snap.destroy_ext(orphan_ctx, js_snap.backend_ud);
		}
		ext_entry_release(e, &js_snap, 1);
	}
	return 0;
}

int hw_ext_install_dir(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                       char id_out[HW_EXT_ID_LEN + 1], char *err, size_t err_cap) {
	return hw_ext_install_dir_seeded(reg, dir_path, override_id, NULL, 0, id_out, err, err_cap);
}

int hw_ext_uninstall(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	hw_ext_entry *target = NULL;
	hw_ext_js_backend js_snap;
	int has_js = 0;
	pthread_rwlock_wrlock(&reg->rwlock);
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->exts[i]->manifest.id, ext_id) == 0) {
			target = reg->exts[i];
			target->uninstalled = 1;
			js_snap = reg->js;
			has_js = reg->has_js;
			reg->exts[i] = reg->exts[--reg->count];
			reg->exts[reg->count] = NULL;
			break;
		}
	}
	pthread_rwlock_unlock(&reg->rwlock);
	if (!target) return -1;
	ext_entry_release(target, &js_snap, has_js);
	return 0;
}

static void fill_info(const hw_ext_entry *e, hw_ext_info *out) {
	memset(out, 0, sizeof(*out));
	copy_str(out->id, sizeof(out->id), e->manifest.id);
	copy_str(out->name, sizeof(out->name), e->manifest.name);
	copy_str(out->version, sizeof(out->version), e->manifest.version);
	copy_str(out->root_dir, sizeof(out->root_dir), e->manifest.root_dir);
	out->manifest_version = e->manifest.manifest_version;
	out->has_service_worker = e->manifest.service_worker[0] != '\0';
	out->has_bg_page = e->manifest.bg_page[0] != '\0';
	out->bg_script_count = e->manifest.bg_script_count;
	out->static_rule_count = e->static_count;
	out->dynamic_rule_count = e->dynamic_count;
	out->session_rule_count = e->session_count;
	out->virtual_now_ms = e->virtual_now_ms;
}

size_t hw_ext_list(const hw_ext_registry *reg, hw_ext_info *out, size_t cap) {
	if (!reg) return 0;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	size_t n = reg->count;
	if (out && cap > 0) {
		size_t lim = n < cap ? n : cap;
		for (size_t i = 0; i < lim; i++) fill_info(reg->exts[i], &out[i]);
	}
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return n;
}

int hw_ext_get_info(const hw_ext_registry *reg, const char *ext_id, hw_ext_info *out) {
	if (!reg || !ext_id || !out) return -1;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (e) fill_info(e, out);
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return e ? 0 : -1;
}

int hw_ext_get_manifest(const hw_ext_registry *reg, const char *ext_id, hw_ext_manifest *out) {
	if (!reg || !ext_id || !out) return -1;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (e) *out = e->manifest;
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return e ? 0 : -1;
}

int hw_ext_read_resource(const hw_ext_registry *reg, const char *ext_id, const char *rel_path, uint8_t **data_out,
                         size_t *len_out) {
	if (!reg || !ext_id || !rel_path || !data_out || !len_out) return -1;
	char full[HW_EXT_MAX_PATH * 2];
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int ok = e && safe_join_path(e->manifest.root_dir, rel_path, full, sizeof(full)) == 0;
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	if (!ok) return -1;
	return read_file_all(full, data_out, len_out);
}

static int add_scoped_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, int is_session,
                           char *err, size_t err_cap) {
	if (!reg || !ext_id || !rule || rule->action == HW_EXT_DNR_NONE) return -1;
	hw_ext_dnr_rule copy = *rule;
	copy.is_dynamic = is_session ? 0 : 1;
	copy.is_session = is_session ? 1 : 0;

	hw_ext_compiled_rule cr;
	if (hw_ext_dnr_compile_rule(&copy, &cr, err, err_cap) != 0) return -1;

	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		hw_ext_dnr_free_compiled_rule(&cr);
		if (err && err_cap) snprintf(err, err_cap, "unknown extension");
		return -1;
	}
	if (e->dynamic_count + e->session_count >= HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION) {
		pthread_rwlock_unlock(&reg->rwlock);
		hw_ext_dnr_free_compiled_rule(&cr);
		if (err && err_cap) {
			snprintf(err, err_cap, "dynamic and session rule limit (%d) reached", HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION);
		}
		return -1;
	}
	hw_ext_compiled_rule **arr = is_session ? &e->session_rules : &e->dynamic_rules;
	size_t *cnt = is_session ? &e->session_count : &e->dynamic_count;
	size_t *cap = is_session ? &e->session_cap : &e->dynamic_cap;
	for (size_t i = 0; i < *cnt; i++) {
		if ((*arr)[i].spec.id == rule->id) {
			pthread_rwlock_unlock(&reg->rwlock);
			hw_ext_dnr_free_compiled_rule(&cr);
			if (err && err_cap) snprintf(err, err_cap, "rule id %d already exists", rule->id);
			return -1;
		}
	}
	int rc = insert_compiled_rule_sorted(arr, cnt, cap, &cr, err, err_cap);
	pthread_rwlock_unlock(&reg->rwlock);
	if (rc != 0) hw_ext_dnr_free_compiled_rule(&cr);
	return rc;
}

int hw_ext_dnr_add_dynamic_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, char *err,
                                size_t err_cap) {
	return add_scoped_rule(reg, ext_id, rule, 0, err, err_cap);
}

int hw_ext_dnr_remove_dynamic_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id) {
	if (!reg || !ext_id) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? remove_compiled_rule_sorted(e->dynamic_rules, &e->dynamic_count, rule_id) : -1;
	pthread_rwlock_unlock(&reg->rwlock);
	return rc;
}

int hw_ext_dnr_clear_dynamic_rules(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	for (size_t i = 0; i < e->dynamic_count; i++) hw_ext_dnr_free_compiled_rule(&e->dynamic_rules[i]);
	e->dynamic_count = 0;
	pthread_rwlock_unlock(&reg->rwlock);
	return 0;
}

int hw_ext_dnr_add_session_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, char *err,
                                size_t err_cap) {
	return add_scoped_rule(reg, ext_id, rule, 1, err, err_cap);
}

int hw_ext_dnr_remove_session_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id) {
	if (!reg || !ext_id) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? remove_compiled_rule_sorted(e->session_rules, &e->session_count, rule_id) : -1;
	pthread_rwlock_unlock(&reg->rwlock);
	return rc;
}

int hw_ext_dnr_clear_session_rules(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	for (size_t i = 0; i < e->session_count; i++) hw_ext_dnr_free_compiled_rule(&e->session_rules[i]);
	e->session_count = 0;
	pthread_rwlock_unlock(&reg->rwlock);
	return 0;
}

size_t hw_ext_dnr_rule_count(const hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return 0;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	size_t total = e ? (e->static_count + e->dynamic_count + e->session_count) : 0;
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return total;
}

static void extract_initiator_host(const char *initiator, char out[256]) {
	out[0] = '\0';
	if (!initiator || !*initiator) return;
	if (hw_ext_extract_host(initiator, out, 256) == 0) return;
	// Accept a bare hostname (no scheme, path, query, fragment, or whitespace).
	if (strstr(initiator, "://") != NULL || strpbrk(initiator, "/?# \t\r\n") != NULL) return;
	size_t len = strlen(initiator);
	while (len > 0 && initiator[len - 1] == '.') len--;
	if (len == 0 || len >= 256) return;
	for (size_t i = 0; i < len; i++) {
		out[i] = (char)tolower((unsigned char)initiator[i]);
	}
	out[len] = '\0';
}

static int eval_dnr_locked(const hw_ext_entry *e, const char *url, const char *host, const char *initiator_host,
                           uint32_t method_mask, uint32_t resource_type, hw_ext_match_result *out) {
	memset(out, 0, sizeof(*out));
	copy_str(out->ext_id, sizeof(out->ext_id), e->manifest.id);
	copy_str(out->ext_name, sizeof(out->ext_name), e->manifest.name);
	out->action = HW_EXT_DNR_NONE;

	// Each rule array is pre-sorted by (priority DESC, action_rank ASC), so the first hit
	// in each bucket wins and later buckets stop once candidates cannot beat `best`.
	const hw_ext_dnr_rule *best = NULL;
	for (size_t i = 0; i < e->static_count; i++) {
		if (hw_ext_dnr_rule_matches_ex(&e->static_rules[i], url, host, initiator_host, method_mask, resource_type)) {
			best = &e->static_rules[i].spec;
			break;
		}
	}
	for (size_t i = 0; i < e->dynamic_count; i++) {
		const hw_ext_dnr_rule *cand = &e->dynamic_rules[i].spec;
		if (best && hw_ext_dnr_rule_cmp(cand, best) >= 0) break;
		if (hw_ext_dnr_rule_matches_ex(&e->dynamic_rules[i], url, host, initiator_host, method_mask, resource_type)) {
			best = cand;
			break;
		}
	}
	for (size_t i = 0; i < e->session_count; i++) {
		const hw_ext_dnr_rule *cand = &e->session_rules[i].spec;
		if (best && hw_ext_dnr_rule_cmp(cand, best) >= 0) break;
		if (hw_ext_dnr_rule_matches_ex(&e->session_rules[i], url, host, initiator_host, method_mask, resource_type)) {
			best = cand;
			break;
		}
	}
	if (best) {
		out->action = best->action;
		out->matched_rule_id = best->id;
		out->priority = best->priority;
		out->is_dynamic = best->is_dynamic;
		out->is_session = best->is_session;
		copy_str(out->redirect_url, sizeof(out->redirect_url), best->redirect_url);
		return 1;
	}
	return 0;
}

typedef struct match_hook_snap {
	hw_ext_entry *entry;
	void *js_ctx;
	hw_ext_js_backend js;
	int has_js;
	hw_ext_webrequest_hook wr_hook;
	void *wr_ud;
} match_hook_snap;

static int apply_hooks_unlocked(const match_hook_snap *hs, const char *url, uint32_t resource_type, int dnr_matched,
                                hw_ext_match_result *out) {
	if (hs->has_js && hs->js.on_before_request && hs->js_ctx) {
		enum hw_ext_dnr_action_type js_act = HW_EXT_DNR_NONE;
		char redir[HW_EXT_MAX_REDIRECT_LEN] = {0};
		if (hs->js.on_before_request(hs->js_ctx, url, resource_type, &js_act, redir, sizeof(redir),
		                             hs->js.backend_ud) == 0 &&
		    (js_act == HW_EXT_DNR_BLOCK || js_act == HW_EXT_DNR_REDIRECT || js_act == HW_EXT_DNR_ALLOW)) {
			out->action = js_act;
			if (redir[0]) copy_str(out->redirect_url, sizeof(out->redirect_url), redir);
			return 1;
		}
	}
	if (hs->wr_hook) {
		char redir[HW_EXT_MAX_REDIRECT_LEN] = {0};
		enum hw_ext_dnr_action_type hact = hs->wr_hook(out->ext_id, url, resource_type, redir, sizeof(redir),
		                                               hs->wr_ud);
		if (hact == HW_EXT_DNR_BLOCK || hact == HW_EXT_DNR_REDIRECT || hact == HW_EXT_DNR_ALLOW) {
			out->action = hact;
			if (redir[0]) copy_str(out->redirect_url, sizeof(out->redirect_url), redir);
			return 1;
		}
	}
	return dnr_matched;
}

int hw_ext_match_url_ex(const hw_ext_registry *reg, const char *ext_id, const char *url, const char *initiator,
                        const char *method, uint32_t resource_type, hw_ext_match_result *out) {
	if (!reg || !ext_id || !url || !out) return -1;
	char host[256] = {0};
	char init_host[256] = {0};
	(void)hw_ext_extract_host(url, host, sizeof(host));
	extract_initiator_host(initiator, init_host);
	uint32_t method_mask = hw_ext_request_method_from_str(method);

	match_hook_snap hs;
	int need_hooks = 0;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
		return -1;
	}
	int matched = eval_dnr_locked(e, url, host, init_host[0] ? init_host : NULL, method_mask, resource_type, out);
	int call_js = reg->has_js && reg->js.on_before_request && e->js_ctx != NULL;
	int call_wr = reg->wr_hook != NULL;
	if (call_js || call_wr) {
		// Only take a ref when a callback runs outside the lock, keeping DNR-only reads contention-free.
		hs.entry = e;
		hs.js_ctx = e->js_ctx;
		hs.js = reg->js;
		hs.has_js = call_js;
		hs.wr_hook = reg->wr_hook;
		hs.wr_ud = reg->wr_ud;
		atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
		need_hooks = 1;
	}
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);

	if (need_hooks) {
		matched = apply_hooks_unlocked(&hs, url, resource_type, matched, out);
		ext_entry_release(hs.entry, &hs.js, hs.has_js);
	}
	return matched;
}

int hw_ext_match_url(const hw_ext_registry *reg, const char *ext_id, const char *url, uint32_t resource_type,
                     hw_ext_match_result *out) {
	return hw_ext_match_url_ex(reg, ext_id, url, NULL, NULL, resource_type, out);
}

size_t hw_ext_match_all(const hw_ext_registry *reg, const char *url, uint32_t resource_type, hw_ext_match_result *out,
                        size_t cap) {
	if (!reg || !url) return 0;
	char host[256] = {0};
	(void)hw_ext_extract_host(url, host, sizeof(host));

	match_hook_snap hooks[HW_EXT_MAX_EXTENSIONS];
	int matched[HW_EXT_MAX_EXTENSIONS];
	size_t hook_idx[HW_EXT_MAX_EXTENSIONS];
	size_t hook_count = 0;

	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	size_t n = reg->count;
	size_t lim = (out && cap > 0) ? (n < cap ? n : cap) : 0;
	for (size_t i = 0; i < lim; i++) {
		hw_ext_entry *e = reg->exts[i];
		matched[i] = eval_dnr_locked(e, url, host, NULL, 0, resource_type, &out[i]);
		int call_js = reg->has_js && reg->js.on_before_request && e->js_ctx != NULL;
		int call_wr = reg->wr_hook != NULL;
		if ((call_js || call_wr) && hook_count < HW_EXT_MAX_EXTENSIONS) {
			hooks[hook_count].entry = e;
			hooks[hook_count].js_ctx = e->js_ctx;
			hooks[hook_count].js = reg->js;
			hooks[hook_count].has_js = call_js;
			hooks[hook_count].wr_hook = reg->wr_hook;
			hooks[hook_count].wr_ud = reg->wr_ud;
			hook_idx[hook_count] = i;
			atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
			hook_count++;
		}
	}
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);

	for (size_t h = 0; h < hook_count; h++) {
		size_t i = hook_idx[h];
		(void)apply_hooks_unlocked(&hooks[h], url, resource_type, matched[i], &out[i]);
		ext_entry_release(hooks[h].entry, &hooks[h].js, hooks[h].has_js);
	}
	return n;
}

static int storage_set_area(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                            const char *value_json) {
	char *old_val = NULL;
	int changed = 0;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_set_prev(&e->storage[area], key, value_json, &old_val, &changed) : -1;
	if (rc == 0 && changed) {
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	}
	pthread_rwlock_unlock(&reg->rwlock);

	if (cb) cb(ext_id, area, key, old_val, value_json, cb_ud);
	free(old_val);
	return rc;
}

int hw_ext_storage_set(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                       const char *value_json) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	return storage_set_area(reg, ext_id, area, key, value_json);
}

int hw_ext_storage_seed_managed(hw_ext_registry *reg, const char *ext_id, const char *key, const char *value_json) {
	if (!reg || !ext_id) return -1;
	return storage_set_area(reg, ext_id, HW_EXT_STORAGE_MANAGED, key, value_json);
}

int hw_ext_storage_get(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                       char *out, size_t cap) {
	if (!reg || !ext_id || (int)area < 0 || (int)area > 3) return -1;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_get(&e->storage[area], key, out, cap) : -1;
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return rc;
}

static int json_append_escaped_str(char *out, size_t cap, size_t *pos, const char *s) {
	if (*pos + 1 >= cap) return -1;
	out[(*pos)++] = '"';
	for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
		char esc[7];
		const char *rep = NULL;
		size_t rlen = 0;
		switch (*p) {
		case '"':
			rep = "\\\"";
			rlen = 2;
			break;
		case '\\':
			rep = "\\\\";
			rlen = 2;
			break;
		case '\b':
			rep = "\\b";
			rlen = 2;
			break;
		case '\f':
			rep = "\\f";
			rlen = 2;
			break;
		case '\n':
			rep = "\\n";
			rlen = 2;
			break;
		case '\r':
			rep = "\\r";
			rlen = 2;
			break;
		case '\t':
			rep = "\\t";
			rlen = 2;
			break;
		default:
			if (*p < 0x20) {
				snprintf(esc, sizeof(esc), "\\u%04x", *p);
				rep = esc;
				rlen = 6;
			}
			break;
		}
		if (rep) {
			if (*pos + rlen >= cap) return -1;
			memcpy(out + *pos, rep, rlen);
			*pos += rlen;
		} else {
			if (*pos + 1 >= cap) return -1;
			out[(*pos)++] = (char)*p;
		}
	}
	if (*pos + 1 >= cap) return -1;
	out[(*pos)++] = '"';
	return 0;
}

int hw_ext_storage_get_all_json(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area,
                                char *out, size_t cap);

int hw_ext_storage_get_all_json(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area,
                                char *out, size_t cap) {
	if (!reg || !ext_id || !out || cap < 3 || (int)area < 0 || (int)area > 3) return -1;
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
		return -1;
	}
	const storage_bag *bag = &e->storage[area];
	size_t pos = 0;
	out[pos++] = '{';
	int rc = 1;
	for (size_t i = 0; i < bag->count; i++) {
		if (i > 0) {
			if (pos + 1 >= cap) {
				rc = -1;
				break;
			}
			out[pos++] = ',';
		}
		if (json_append_escaped_str(out, cap, &pos, bag->entries[i].key) != 0) {
			rc = -1;
			break;
		}
		if (pos + 1 >= cap) {
			rc = -1;
			break;
		}
		out[pos++] = ':';
		if (json_append_escaped_str(out, cap, &pos, bag->entries[i].val ? bag->entries[i].val : "null") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc > 0) {
		if (pos + 2 > cap) {
			rc = -1;
		} else {
			out[pos++] = '}';
			out[pos] = '\0';
		}
	}
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return rc;
}

int hw_ext_storage_remove(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	char *old_val = NULL;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_remove_prev(&e->storage[area], key, &old_val) : -1;
	if (rc == 0 && old_val) {
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	}
	pthread_rwlock_unlock(&reg->rwlock);

	if (cb) cb(ext_id, area, key, old_val, NULL, cb_ud);
	free(old_val);
	return rc;
}

int hw_ext_storage_clear(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	kv_entry *snap = NULL;
	size_t snap_count = 0;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	if (reg->storage_cb && e->storage[area].count > 0) {
		snap = e->storage[area].entries;
		snap_count = e->storage[area].count;
		e->storage[area].entries = NULL;
		e->storage[area].count = 0;
		e->storage[area].cap = 0;
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	} else {
		storage_bag_free(&e->storage[area]);
	}
	pthread_rwlock_unlock(&reg->rwlock);

	if (snap) {
		for (size_t i = 0; i < snap_count; i++) {
			cb(ext_id, area, snap[i].key, snap[i].val, NULL, cb_ud);
			free(snap[i].val);
		}
		free(snap);
	}
	return 0;
}

int hw_ext_alarms_create(hw_ext_registry *reg, const char *ext_id, const char *name, double delay_minutes,
                         double period_minutes) {
	if (!reg || !ext_id) return -1;
	const char *aname = name ? name : "";
	if (strlen(aname) >= HW_EXT_MAX_ALARM_NAME) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}

	double delay = delay_minutes > 0.0 ? delay_minutes : (period_minutes > 0.0 ? period_minutes : 0.0);
	uint64_t when = e->virtual_now_ms + (uint64_t)(delay * 60000.0);
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			e->alarms[i].scheduled_time_ms = when;
			e->alarms[i].period_minutes = period_minutes > 0.0 ? period_minutes : 0.0;
			pthread_rwlock_unlock(&reg->rwlock);
			return 0;
		}
	}
	if (e->alarm_count >= HW_EXT_MAX_ALARMS_PER_EXT) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	hw_ext_alarm *a = &e->alarms[e->alarm_count++];
	copy_str(a->name, sizeof(a->name), aname);
	a->scheduled_time_ms = when;
	a->period_minutes = period_minutes > 0.0 ? period_minutes : 0.0;
	pthread_rwlock_unlock(&reg->rwlock);
	return 0;
}

int hw_ext_alarms_get(const hw_ext_registry *reg, const char *ext_id, const char *name, hw_ext_alarm *out) {
	if (!reg || !ext_id || !out) return -1;
	const char *aname = name ? name : "";
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->rwlock);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
		return -1;
	}
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			*out = e->alarms[i];
			pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
			return 1;
		}
	}
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->rwlock);
	return 0;
}

int hw_ext_alarms_clear(hw_ext_registry *reg, const char *ext_id, const char *name) {
	if (!reg || !ext_id) return -1;
	const char *aname = name ? name : "";
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			e->alarms[i] = e->alarms[--e->alarm_count];
			pthread_rwlock_unlock(&reg->rwlock);
			return 1;
		}
	}
	pthread_rwlock_unlock(&reg->rwlock);
	return 0;
}

int hw_ext_alarms_clear_all(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return -1;
	}
	e->alarm_count = 0;
	pthread_rwlock_unlock(&reg->rwlock);
	return 0;
}

size_t hw_ext_alarms_advance_ms(hw_ext_registry *reg, const char *ext_id, uint64_t delta_ms) {
	if (!reg || !ext_id) return 0;
	hw_ext_alarm fired[HW_EXT_MAX_ALARM_FIRES_STEP];
	size_t fire_count = 0;
	hw_ext_alarm_cb cb = NULL;
	void *cb_ud = NULL;
	void *js_ctx = NULL;
	int (*js_on_alarm)(void *, const hw_ext_alarm *, void *) = NULL;
	void *js_ud = NULL;

	pthread_rwlock_wrlock(&reg->rwlock);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		pthread_rwlock_unlock(&reg->rwlock);
		return 0;
	}
	e->virtual_now_ms += delta_ms;
	uint64_t target = e->virtual_now_ms;
	cb = reg->alarm_cb;
	cb_ud = reg->alarm_ud;
	if (reg->has_js && reg->js.on_alarm && e->js_ctx) {
		js_on_alarm = reg->js.on_alarm;
		js_ctx = e->js_ctx;
		js_ud = reg->js.backend_ud;
	}

	while (fire_count < HW_EXT_MAX_ALARM_FIRES_STEP) {
		size_t best_idx = e->alarm_count;
		for (size_t i = 0; i < e->alarm_count; i++) {
			if (e->alarms[i].scheduled_time_ms <= target) {
				if (best_idx == e->alarm_count ||
				    e->alarms[i].scheduled_time_ms < e->alarms[best_idx].scheduled_time_ms) {
					best_idx = i;
				}
			}
		}
		if (best_idx == e->alarm_count) break;
		hw_ext_alarm snap = e->alarms[best_idx];
		fired[fire_count++] = snap;
		if (snap.period_minutes > 0.0) {
			uint64_t period_ms = (uint64_t)(snap.period_minutes * 60000.0);
			if (period_ms == 0) period_ms = 1;
			e->alarms[best_idx].scheduled_time_ms += period_ms;
		} else {
			e->alarms[best_idx] = e->alarms[--e->alarm_count];
		}
	}
	pthread_rwlock_unlock(&reg->rwlock);

	for (size_t i = 0; i < fire_count; i++) {
		if (js_on_alarm) (void)js_on_alarm(js_ctx, &fired[i], js_ud);
		if (cb) cb(ext_id, &fired[i], cb_ud);
	}
	return fire_count;
}
