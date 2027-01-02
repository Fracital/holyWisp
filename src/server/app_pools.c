/*
 * server/app_pools.h implementation: shared Redis adapter (over hw_redis_client) and
 * runtime-dlopen libpq Postgres connection pool for hw_app_module_v1 modules.
 */
#include "app_pools.h"

#include "holywisp/log.h"

#include "redis_cert.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#define HW_APP_HAVE_LIBPQ_DLOPEN 1
#else
#define HW_APP_HAVE_LIBPQ_DLOPEN 0
#endif

// ---- Shared Redis adapter over hw_redis_client -----------------------------------------------

typedef struct app_redis_impl {
	hw_redis *rc;
} app_redis_impl;

static int ar_hmget(void *impl, const char *key, const char *const *fields, size_t field_count, char **vals_out,
                    size_t *lens_out) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || !key || (!fields && field_count > 0) || !vals_out || !lens_out) return -1;
	int argc = (int)(2 + field_count);
	const char **argv = calloc((size_t)argc, sizeof(*argv));
	if (!argv) return -1;
	argv[0] = "HMGET";
	argv[1] = key;
	for (size_t i = 0; i < field_count; i++) argv[2 + i] = fields[i];

	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	int r = hw_redis_cmd(ar->rc, argc, argv, NULL, &reply);
	free(argv);
	if (r != 0) {
		hw_resp_value_free(&reply);
		return -1;
	}
	for (size_t i = 0; i < field_count; i++) {
		vals_out[i] = NULL;
		lens_out[i] = 0;
		if (reply.type == HW_RESP_ARRAY && i < reply.count) {
			const hw_resp_value *el = &reply.elems[i];
			if ((el->type == HW_RESP_BULK_STRING || el->type == HW_RESP_SIMPLE_STRING) && el->str) {
				char *cp = calloc(el->len + 1, 1);
				if (cp) {
					memcpy(cp, el->str, el->len);
					vals_out[i] = cp;
					lens_out[i] = el->len;
				}
			}
		}
	}
	hw_resp_value_free(&reply);
	return 0;
}

static int ar_get(void *impl, const char *key, char **val_out, size_t *len_out) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || !key || !val_out || !len_out) return -1;
	*val_out = NULL;
	*len_out = 0;
	const char *argv[2] = {"GET", key};
	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	if (hw_redis_cmd(ar->rc, 2, argv, NULL, &reply) != 0) {
		hw_resp_value_free(&reply);
		return -1;
	}
	if ((reply.type == HW_RESP_BULK_STRING || reply.type == HW_RESP_SIMPLE_STRING) && reply.str) {
		char *cp = calloc(reply.len + 1, 1);
		if (!cp) {
			hw_resp_value_free(&reply);
			return -1;
		}
		memcpy(cp, reply.str, reply.len);
		*val_out = cp;
		*len_out = reply.len;
		hw_resp_value_free(&reply);
		return 1;
	}
	hw_resp_value_free(&reply);
	return 0;
}

static int ar_set(void *impl, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || !key || (!val && len > 0)) return -1;
	char pxbuf[32];
	const char *argv[5];
	size_t lens[5];
	int argc = 3;
	argv[0] = "SET";
	lens[0] = 3;
	argv[1] = key;
	lens[1] = strlen(key);
	argv[2] = val ? (const char *)val : "";
	lens[2] = len;
	if (ttl_ms > 0) {
		int n = snprintf(pxbuf, sizeof(pxbuf), "%llu", (unsigned long long)ttl_ms);
		argv[3] = "PX";
		lens[3] = 2;
		argv[4] = pxbuf;
		lens[4] = n > 0 ? (size_t)n : 1;
		argc = 5;
	}
	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	int r = hw_redis_cmd(ar->rc, argc, argv, lens, &reply);
	int ok = (r == 0 && reply.type != HW_RESP_ERROR);
	hw_resp_value_free(&reply);
	return ok ? 0 : -1;
}

static int ar_del(void *impl, const char *key) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || !key) return -1;
	const char *argv[2] = {"DEL", key};
	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	int r = hw_redis_cmd(ar->rc, 2, argv, NULL, &reply);
	int ok = (r == 0 && reply.type != HW_RESP_ERROR);
	hw_resp_value_free(&reply);
	return ok ? 0 : -1;
}

static int ar_publish(void *impl, const char *channel, const void *msg, size_t len) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || !channel || (!msg && len > 0)) return -1;
	const char *argv[3] = {"PUBLISH", channel, msg ? (const char *)msg : ""};
	size_t lens[3] = {7, strlen(channel), len};
	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	int r = hw_redis_cmd(ar->rc, 3, argv, lens, &reply);
	int ok = (r == 0 && reply.type != HW_RESP_ERROR);
	hw_resp_value_free(&reply);
	return ok ? 0 : -1;
}

static int resp_to_json(const hw_resp_value *v, char *dst, size_t *pos_io, size_t cap, int depth) {
	size_t pos = *pos_io;
	if (!v || depth > 8 || pos + 2 >= cap) return -1;
	switch (v->type) {
	case HW_RESP_NULL:
		if (pos + 4 >= cap) return -1;
		memcpy(dst + pos, "null", 4);
		pos += 4;
		break;
	case HW_RESP_INTEGER: {
		int n = snprintf(dst + pos, cap - pos, "%lld", (long long)v->integer);
		if (n <= 0 || pos + (size_t)n >= cap) return -1;
		pos += (size_t)n;
		break;
	}
	case HW_RESP_SIMPLE_STRING:
	case HW_RESP_BULK_STRING:
		if (pos + 2 >= cap) return -1;
		dst[pos++] = '"';
		if (v->str) {
			for (size_t i = 0; i < v->len; i++) {
				unsigned char ch = (unsigned char)v->str[i];
				if (ch == '"' || ch == '\\') {
					if (pos + 2 >= cap) return -1;
					dst[pos++] = '\\';
					dst[pos++] = (char)ch;
				} else if (ch == '\n') {
					if (pos + 2 >= cap) return -1;
					dst[pos++] = '\\';
					dst[pos++] = 'n';
				} else if (ch == '\r') {
					if (pos + 2 >= cap) return -1;
					dst[pos++] = '\\';
					dst[pos++] = 'r';
				} else if (ch == '\t') {
					if (pos + 2 >= cap) return -1;
					dst[pos++] = '\\';
					dst[pos++] = 't';
				} else if (ch < 0x20) {
					if (pos + 6 >= cap) return -1;
					snprintf(dst + pos, cap - pos, "\\u00%02x", (unsigned)ch);
					pos += 6;
				} else {
					if (pos + 1 >= cap) return -1;
					dst[pos++] = (char)ch;
				}
			}
		}
		if (pos + 1 >= cap) return -1;
		dst[pos++] = '"';
		break;
	case HW_RESP_ARRAY:
		if (pos + 2 >= cap) return -1;
		dst[pos++] = '[';
		if (v->elems) {
			for (size_t i = 0; i < v->count; i++) {
				if (i > 0) {
					if (pos + 1 >= cap) return -1;
					dst[pos++] = ',';
				}
				*pos_io = pos;
				if (resp_to_json(&v->elems[i], dst, pos_io, cap, depth + 1) != 0) return -1;
				pos = *pos_io;
			}
		}
		if (pos + 1 >= cap) return -1;
		dst[pos++] = ']';
		break;
	default:
		if (pos + 4 >= cap) return -1;
		memcpy(dst + pos, "null", 4);
		pos += 4;
		break;
	}
	*pos_io = pos;
	return 0;
}

static int ar_cmd_json(void *impl, int argc, const char *const *argv, const size_t *lens, char *out_json,
                       size_t out_cap, size_t *out_len) {
	app_redis_impl *ar = impl;
	if (!ar || !ar->rc || argc <= 0 || !argv || !out_json || out_cap < 2) return -1;
	hw_resp_value reply;
	memset(&reply, 0, sizeof(reply));
	int r = hw_redis_cmd(ar->rc, argc, argv, lens, &reply);
	if (r != 0 || reply.type == HW_RESP_ERROR) {
		hw_resp_value_free(&reply);
		return -1;
	}
	size_t pos = 0;
	int jrc = resp_to_json(&reply, out_json, &pos, out_cap, 0);
	hw_resp_value_free(&reply);
	if (jrc != 0 || pos >= out_cap) return -1;
	out_json[pos] = '\0';
	if (out_len) *out_len = pos;
	return 0;
}

static void ar_destroy(void *impl) {
	app_redis_impl *ar = impl;
	if (!ar) return;
	if (ar->rc) hw_redis_free(ar->rc);
	free(ar);
}

static const hw_app_redis_ops K_APP_REDIS_OPS = {
    .hmget = ar_hmget,
    .get = ar_get,
    .set = ar_set,
    .del = ar_del,
    .publish = ar_publish,
    .subscribe = NULL,
    .unsubscribe = NULL,
    .destroy = ar_destroy,
    .cmd_json = ar_cmd_json,
};

typedef struct redis_cache_entry {
	char *url;
	hw_app_redis *r;
	size_t refs;
} redis_cache_entry;

static pthread_mutex_t g_redis_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static redis_cache_entry *g_redis_cache = NULL;
static size_t g_redis_cache_count = 0;
static size_t g_redis_cache_cap = 0;

hw_app_redis *hw_app_redis_adapter_new(const char *url) {
	if (!url || !url[0]) return NULL;

	pthread_mutex_lock(&g_redis_cache_mu);
	for (size_t i = 0; i < g_redis_cache_count; i++) {
		if (strcmp(g_redis_cache[i].url, url) == 0) {
			g_redis_cache[i].refs++;
			hw_app_redis *cached = g_redis_cache[i].r;
			pthread_mutex_unlock(&g_redis_cache_mu);
			return cached;
		}
	}
	pthread_mutex_unlock(&g_redis_cache_mu);

	hw_redis_config rcfg;
	hw_redis_config_defaults(&rcfg);
	if (hw_redis_parse_url(url, &rcfg) != 0) return NULL;
	hw_redis *rc = hw_redis_new(&rcfg);
	if (!rc) return NULL;
	app_redis_impl *impl = calloc(1, sizeof(*impl));
	hw_app_redis *r = calloc(1, sizeof(*r));
	char *url_dup = strdup(url);
	if (!impl || !r || !url_dup) {
		free(url_dup);
		free(impl);
		free(r);
		hw_redis_free(rc);
		return NULL;
	}
	impl->rc = rc;
	r->impl = impl;
	r->ops = &K_APP_REDIS_OPS;
	r->owns_impl = 0; // modules borrow this pool; host owns lifetime

	pthread_mutex_lock(&g_redis_cache_mu);
	for (size_t i = 0; i < g_redis_cache_count; i++) {
		if (strcmp(g_redis_cache[i].url, url) == 0) {
			g_redis_cache[i].refs++;
			hw_app_redis *cached = g_redis_cache[i].r;
			pthread_mutex_unlock(&g_redis_cache_mu);
			free(url_dup);
			ar_destroy(r->impl);
			free(r);
			return cached;
		}
	}
	if (g_redis_cache_count == g_redis_cache_cap) {
		size_t ncap = g_redis_cache_cap ? g_redis_cache_cap * 2 : 4;
		redis_cache_entry *ne = realloc(g_redis_cache, ncap * sizeof(*ne));
		if (!ne) {
			pthread_mutex_unlock(&g_redis_cache_mu);
			free(url_dup);
			ar_destroy(r->impl);
			free(r);
			return NULL;
		}
		g_redis_cache = ne;
		g_redis_cache_cap = ncap;
	}
	g_redis_cache[g_redis_cache_count].url = url_dup;
	g_redis_cache[g_redis_cache_count].r = r;
	g_redis_cache[g_redis_cache_count].refs = 1;
	g_redis_cache_count++;
	pthread_mutex_unlock(&g_redis_cache_mu);
	return r;
}

int hw_app_redis_adapter_retain(hw_app_redis *r) {
	if (!r) return 0;
	pthread_mutex_lock(&g_redis_cache_mu);
	for (size_t i = 0; i < g_redis_cache_count; i++) {
		if (g_redis_cache[i].r == r) {
			g_redis_cache[i].refs++;
			pthread_mutex_unlock(&g_redis_cache_mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&g_redis_cache_mu);
	return 0;
}

int hw_app_redis_adapter_is_last(const hw_app_redis *r) {
	if (!r) return 1;
	pthread_mutex_lock(&g_redis_cache_mu);
	for (size_t i = 0; i < g_redis_cache_count; i++) {
		if (g_redis_cache[i].r == r) {
			int last = (g_redis_cache[i].refs <= 1);
			pthread_mutex_unlock(&g_redis_cache_mu);
			return last;
		}
	}
	pthread_mutex_unlock(&g_redis_cache_mu);
	return 1;
}

void hw_app_redis_adapter_release_with_cb(hw_app_redis *r, void (*on_last)(hw_app_redis *r, void *ud), void *ud) {
	if (!r) return;
	char *url_free = NULL;
	pthread_mutex_lock(&g_redis_cache_mu);
	for (size_t i = 0; i < g_redis_cache_count; i++) {
		if (g_redis_cache[i].r == r) {
			if (g_redis_cache[i].refs > 1) {
				g_redis_cache[i].refs--;
				pthread_mutex_unlock(&g_redis_cache_mu);
				return;
			}
			url_free = g_redis_cache[i].url;
			g_redis_cache[i] = g_redis_cache[--g_redis_cache_count];
			break;
		}
	}
	if (on_last) on_last(r, ud);
	pthread_mutex_unlock(&g_redis_cache_mu);
	free(url_free);
	if (r->impl) ar_destroy(r->impl);
	free(r);
}

void hw_app_redis_adapter_free(hw_app_redis *r) {
	hw_app_redis_adapter_release_with_cb(r, NULL, NULL);
}

// ---- Shared Postgres pool adapter (runtime dlopen libpq) -------------------------------------

#if HW_APP_HAVE_LIBPQ_DLOPEN

#define PG_MAX_POOL_CAP  64
#define PG_CONN_OK       0
#define PG_RES_CMD_OK    1
#define PG_RES_TUPLES_OK 2

typedef struct pg_conn_opaque pg_conn_opaque;
typedef struct pg_res_opaque pg_res_opaque;

typedef pg_conn_opaque *(*pq_connectdb_fn)(const char *conninfo);
typedef int (*pq_status_fn)(const pg_conn_opaque *conn);
typedef pg_res_opaque *(*pq_exec_params_fn)(pg_conn_opaque *conn, const char *command, int n_params,
                                            const unsigned int *param_types, const char *const *param_values,
                                            const int *param_lengths, const int *param_formats, int result_format);
typedef int (*pq_result_status_fn)(const pg_res_opaque *res);
typedef int (*pq_ntuples_fn)(const pg_res_opaque *res);
typedef int (*pq_nfields_fn)(const pg_res_opaque *res);
typedef char *(*pq_getvalue_fn)(const pg_res_opaque *res, int row, int col);
typedef int (*pq_getisnull_fn)(const pg_res_opaque *res, int row, int col);
typedef void (*pq_clear_fn)(pg_res_opaque *res);
typedef void (*pq_finish_fn)(pg_conn_opaque *conn);
typedef char *(*pq_error_msg_fn)(const pg_conn_opaque *conn);

typedef struct app_pg_impl {
	void *dl;
	pq_connectdb_fn connectdb;
	pq_status_fn status;
	pq_exec_params_fn exec_params;
	pq_result_status_fn result_status;
	pq_ntuples_fn ntuples;
	pq_nfields_fn nfields;
	pq_getvalue_fn getvalue;
	pq_getisnull_fn getisnull;
	pq_clear_fn clear;
	pq_finish_fn finish;
	pq_error_msg_fn error_msg;

	char dsn[512];
	pthread_mutex_t mu;
	pg_conn_opaque *idle[PG_MAX_POOL_CAP];
	size_t idle_count;
	size_t active_count;
	size_t max_conns;
} app_pg_impl;

static int load_pq_sym(void *dl, const char *name, void *fn_out) {
	void *sym = dlsym(dl, name);
	if (!sym) return -1;
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

static pg_conn_opaque *pg_acquire(app_pg_impl *pg) {
	pthread_mutex_lock(&pg->mu);
	if (pg->idle_count > 0) {
		pg_conn_opaque *c = pg->idle[--pg->idle_count];
		pg->active_count++;
		pthread_mutex_unlock(&pg->mu);
		if (pg->status(c) == PG_CONN_OK) return c;
		pg->finish(c);
		c = pg->connectdb(pg->dsn);
		if (!c || pg->status(c) != PG_CONN_OK) {
			if (c) pg->finish(c);
			pthread_mutex_lock(&pg->mu);
			if (pg->active_count > 0) pg->active_count--;
			pthread_mutex_unlock(&pg->mu);
			return NULL;
		}
		return c;
	}
	if (pg->active_count >= pg->max_conns) {
		pthread_mutex_unlock(&pg->mu);
		return NULL;
	}
	pg->active_count++;
	pthread_mutex_unlock(&pg->mu);

	pg_conn_opaque *c = pg->connectdb(pg->dsn);
	if (!c || pg->status(c) != PG_CONN_OK) {
		if (c) pg->finish(c);
		pthread_mutex_lock(&pg->mu);
		if (pg->active_count > 0) pg->active_count--;
		pthread_mutex_unlock(&pg->mu);
		return NULL;
	}
	return c;
}

static void pg_release(app_pg_impl *pg, pg_conn_opaque *c) {
	if (!c) return;
	int healthy = (pg->status(c) == PG_CONN_OK);
	pthread_mutex_lock(&pg->mu);
	if (pg->active_count > 0) pg->active_count--;
	if (healthy && pg->idle_count < pg->max_conns && pg->idle_count < PG_MAX_POOL_CAP) {
		pg->idle[pg->idle_count++] = c;
		pthread_mutex_unlock(&pg->mu);
		return;
	}
	pthread_mutex_unlock(&pg->mu);
	pg->finish(c);
}

static int ap_exec_params_on_conn(app_pg_impl *pg, pg_conn_opaque *c, const char *sql, int nparams,
                                  const char *const *params, hw_app_pg_result *out) {
	if (!pg || !c || !sql || !out) return -1;
	memset(out, 0, sizeof(*out));
	pg_res_opaque *res = pg->exec_params(c, sql, nparams, NULL, params, NULL, NULL, 0);
	if (!res) {
		const char *em = pg->error_msg(c);
		snprintf(out->err, sizeof(out->err), "%s", em ? em : "PQexecParams failed");
		return -1;
	}
	int st = pg->result_status(res);
	if (st != PG_RES_CMD_OK && st != PG_RES_TUPLES_OK) {
		const char *em = pg->error_msg(c);
		snprintf(out->err, sizeof(out->err), "%s", em ? em : "postgres query failed");
		pg->clear(res);
		return -1;
	}
	int nrows = pg->ntuples(res);
	int ncols = pg->nfields(res);
	if (nrows > 0 && ncols > 0) {
		out->rows = calloc((size_t)nrows, sizeof(*out->rows));
		if (!out->rows) {
			pg->clear(res);
			return -1;
		}
		out->row_count = (size_t)nrows;
		out->col_count = (size_t)ncols;
		for (int r = 0; r < nrows; r++) {
			out->rows[r].cols = calloc((size_t)ncols, sizeof(char *));
			out->rows[r].col_count = (size_t)ncols;
			if (!out->rows[r].cols) continue;
			for (int col = 0; col < ncols; col++) {
				if (pg->getisnull(res, r, col)) {
					out->rows[r].cols[col] = NULL;
				} else {
					const char *v = pg->getvalue(res, r, col);
					size_t vl = v ? strlen(v) : 0;
					char *cp = calloc(vl + 1, 1);
					if (cp && v) memcpy(cp, v, vl + 1);
					out->rows[r].cols[col] = cp;
				}
			}
		}
	}
	pg->clear(res);
	return 0;
}

static void *ap_acquire_conn(void *impl) {
	return pg_acquire((app_pg_impl *)impl);
}

static int ap_exec_params_conn(void *impl, void *conn, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	return ap_exec_params_on_conn((app_pg_impl *)impl, (pg_conn_opaque *)conn, sql, nparams, params, out);
}

static void ap_release_conn(void *impl, void *conn) {
	pg_release((app_pg_impl *)impl, (pg_conn_opaque *)conn);
}

static int ap_exec_params(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	app_pg_impl *pg = impl;
	if (!pg || !sql || !out) return -1;
	memset(out, 0, sizeof(*out));
	pg_conn_opaque *c = pg_acquire(pg);
	if (!c) {
		snprintf(out->err, sizeof(out->err), "postgres pool exhausted or connect failed");
		return -1;
	}
	int rc = ap_exec_params_on_conn(pg, c, sql, nparams, params, out);
	pg_release(pg, c);
	return rc;
}

static void ap_stats(void *impl, size_t *active_out, size_t *idle_out, size_t *max_out) {
	app_pg_impl *pg = impl;
	if (!pg) return;
	pthread_mutex_lock(&pg->mu);
	if (active_out) *active_out = pg->active_count;
	if (idle_out) *idle_out = pg->idle_count;
	if (max_out) *max_out = pg->max_conns;
	pthread_mutex_unlock(&pg->mu);
}

static void ap_destroy(void *impl) {
	app_pg_impl *pg = impl;
	if (!pg) return;
	pthread_mutex_lock(&pg->mu);
	for (size_t i = 0; i < pg->idle_count; i++) {
		if (pg->idle[i]) pg->finish(pg->idle[i]);
	}
	pg->idle_count = 0;
	pthread_mutex_unlock(&pg->mu);
	pthread_mutex_destroy(&pg->mu);
	if (pg->dl) dlclose(pg->dl);
	free(pg);
}

static const hw_app_pg_ops K_APP_PG_OPS = {
    .exec_params = ap_exec_params,
    .stats = ap_stats,
    .destroy = ap_destroy,
    .acquire_conn = ap_acquire_conn,
    .exec_params_conn = ap_exec_params_conn,
    .release_conn = ap_release_conn,
};

typedef struct pg_cache_entry {
	char *dsn;
	size_t max_conns;
	hw_app_pg_pool *p;
	size_t refs;
} pg_cache_entry;

static pthread_mutex_t g_pg_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static pg_cache_entry *g_pg_cache = NULL;
static size_t g_pg_cache_count = 0;
static size_t g_pg_cache_cap = 0;

hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns) {
	if (!dsn || !dsn[0]) return NULL;
	size_t eff_max = (max_conns > 0 && max_conns <= PG_MAX_POOL_CAP) ? max_conns : 8;

	pthread_mutex_lock(&g_pg_cache_mu);
	for (size_t i = 0; i < g_pg_cache_count; i++) {
		if (g_pg_cache[i].max_conns == eff_max && strcmp(g_pg_cache[i].dsn, dsn) == 0) {
			g_pg_cache[i].refs++;
			hw_app_pg_pool *cached = g_pg_cache[i].p;
			pthread_mutex_unlock(&g_pg_cache_mu);
			return cached;
		}
	}
	pthread_mutex_unlock(&g_pg_cache_mu);

	static const char *const libs[] = {"libpq.so.5", "libpq.so", "libpq.5.dylib", "libpq.dylib"};
	void *dl = NULL;
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
		dl = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
		if (dl) break;
	}
	if (!dl) {
		HW_WARN("app", "pg_dsn configured but libpq.so.5 not found on host; host->pg disabled");
		return NULL;
	}
	app_pg_impl *pg = calloc(1, sizeof(*pg));
	hw_app_pg_pool *pool = calloc(1, sizeof(*pool));
	char *dsn_dup = strdup(dsn);
	if (!pg || !pool || !dsn_dup) {
		free(dsn_dup);
		free(pg);
		free(pool);
		dlclose(dl);
		return NULL;
	}
	pg->dl = dl;
	if (load_pq_sym(dl, "PQconnectdb", &pg->connectdb) != 0 || load_pq_sym(dl, "PQstatus", &pg->status) != 0 ||
	    load_pq_sym(dl, "PQexecParams", &pg->exec_params) != 0 ||
	    load_pq_sym(dl, "PQresultStatus", &pg->result_status) != 0 || load_pq_sym(dl, "PQntuples", &pg->ntuples) != 0 ||
	    load_pq_sym(dl, "PQnfields", &pg->nfields) != 0 || load_pq_sym(dl, "PQgetvalue", &pg->getvalue) != 0 ||
	    load_pq_sym(dl, "PQgetisnull", &pg->getisnull) != 0 || load_pq_sym(dl, "PQclear", &pg->clear) != 0 ||
	    load_pq_sym(dl, "PQfinish", &pg->finish) != 0 || load_pq_sym(dl, "PQerrorMessage", &pg->error_msg) != 0) {
		HW_WARN("app", "libpq missing required symbols; host->pg disabled");
		free(dsn_dup);
		free(pg);
		free(pool);
		dlclose(dl);
		return NULL;
	}
	snprintf(pg->dsn, sizeof(pg->dsn), "%s", dsn);
	pthread_mutex_init(&pg->mu, NULL);
	pg->max_conns = eff_max;
	pool->impl = pg;
	pool->ops = &K_APP_PG_OPS;
	pool->owns_impl = 0; // modules borrow this pool; host owns lifetime

	pthread_mutex_lock(&g_pg_cache_mu);
	for (size_t i = 0; i < g_pg_cache_count; i++) {
		if (g_pg_cache[i].max_conns == eff_max && strcmp(g_pg_cache[i].dsn, dsn) == 0) {
			g_pg_cache[i].refs++;
			hw_app_pg_pool *cached = g_pg_cache[i].p;
			pthread_mutex_unlock(&g_pg_cache_mu);
			free(dsn_dup);
			ap_destroy(pool->impl);
			free(pool);
			return cached;
		}
	}
	if (g_pg_cache_count == g_pg_cache_cap) {
		size_t ncap = g_pg_cache_cap ? g_pg_cache_cap * 2 : 4;
		pg_cache_entry *ne = realloc(g_pg_cache, ncap * sizeof(*ne));
		if (!ne) {
			pthread_mutex_unlock(&g_pg_cache_mu);
			free(dsn_dup);
			ap_destroy(pool->impl);
			free(pool);
			return NULL;
		}
		g_pg_cache = ne;
		g_pg_cache_cap = ncap;
	}
	g_pg_cache[g_pg_cache_count].dsn = dsn_dup;
	g_pg_cache[g_pg_cache_count].max_conns = eff_max;
	g_pg_cache[g_pg_cache_count].p = pool;
	g_pg_cache[g_pg_cache_count].refs = 1;
	g_pg_cache_count++;
	pthread_mutex_unlock(&g_pg_cache_mu);
	return pool;
}

int hw_app_pg_pool_retain(hw_app_pg_pool *p) {
	if (!p) return 0;
	pthread_mutex_lock(&g_pg_cache_mu);
	for (size_t i = 0; i < g_pg_cache_count; i++) {
		if (g_pg_cache[i].p == p) {
			g_pg_cache[i].refs++;
			pthread_mutex_unlock(&g_pg_cache_mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&g_pg_cache_mu);
	return 0;
}

void hw_app_pg_pool_free(hw_app_pg_pool *p) {
	if (!p) return;
	char *dsn_free = NULL;
	pthread_mutex_lock(&g_pg_cache_mu);
	for (size_t i = 0; i < g_pg_cache_count; i++) {
		if (g_pg_cache[i].p == p) {
			if (g_pg_cache[i].refs > 1) {
				g_pg_cache[i].refs--;
				pthread_mutex_unlock(&g_pg_cache_mu);
				return;
			}
			dsn_free = g_pg_cache[i].dsn;
			g_pg_cache[i] = g_pg_cache[--g_pg_cache_count];
			break;
		}
	}
	pthread_mutex_unlock(&g_pg_cache_mu);
	free(dsn_free);
	if (p->impl) ap_destroy(p->impl);
	free(p);
}

#else

hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns) {
	(void)dsn;
	(void)max_conns;
	return NULL;
}

int hw_app_pg_pool_retain(hw_app_pg_pool *p) {
	(void)p;
	return 0;
}

void hw_app_pg_pool_free(hw_app_pg_pool *p) {
	(void)p;
}

#endif
