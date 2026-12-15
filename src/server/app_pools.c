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
};

hw_app_redis *hw_app_redis_adapter_new(const char *url) {
	if (!url || !url[0]) return NULL;
	hw_redis_config rcfg;
	hw_redis_config_defaults(&rcfg);
	if (hw_redis_parse_url(url, &rcfg) != 0) return NULL;
	hw_redis *rc = hw_redis_new(&rcfg);
	if (!rc) return NULL;
	app_redis_impl *impl = calloc(1, sizeof(*impl));
	hw_app_redis *r = calloc(1, sizeof(*r));
	if (!impl || !r) {
		free(impl);
		free(r);
		hw_redis_free(rc);
		return NULL;
	}
	impl->rc = rc;
	r->impl = impl;
	r->ops = &K_APP_REDIS_OPS;
	r->owns_impl = 0; // modules borrow this pool; host owns lifetime
	return r;
}

void hw_app_redis_adapter_free(hw_app_redis *r) {
	if (!r) return;
	if (r->impl) ar_destroy(r->impl);
	free(r);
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

static int ap_exec_params(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	app_pg_impl *pg = impl;
	if (!pg || !sql || !out) return -1;
	memset(out, 0, sizeof(*out));
	pg_conn_opaque *c = pg_acquire(pg);
	if (!c) {
		snprintf(out->err, sizeof(out->err), "postgres pool exhausted or connect failed");
		return -1;
	}
	pg_res_opaque *res = pg->exec_params(c, sql, nparams, NULL, params, NULL, NULL, 0);
	if (!res) {
		const char *em = pg->error_msg(c);
		snprintf(out->err, sizeof(out->err), "%s", em ? em : "PQexecParams failed");
		pg_release(pg, c);
		return -1;
	}
	int st = pg->result_status(res);
	if (st != PG_RES_CMD_OK && st != PG_RES_TUPLES_OK) {
		const char *em = pg->error_msg(c);
		snprintf(out->err, sizeof(out->err), "%s", em ? em : "postgres query failed");
		pg->clear(res);
		pg_release(pg, c);
		return -1;
	}
	int nrows = pg->ntuples(res);
	int ncols = pg->nfields(res);
	if (nrows > 0 && ncols > 0) {
		out->rows = calloc((size_t)nrows, sizeof(*out->rows));
		if (!out->rows) {
			pg->clear(res);
			pg_release(pg, c);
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
	pg_release(pg, c);
	return 0;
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
};

hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns) {
	if (!dsn || !dsn[0]) return NULL;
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
	if (!pg || !pool) {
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
		free(pg);
		free(pool);
		dlclose(dl);
		return NULL;
	}
	snprintf(pg->dsn, sizeof(pg->dsn), "%s", dsn);
	pthread_mutex_init(&pg->mu, NULL);
	pg->max_conns = (max_conns > 0 && max_conns <= PG_MAX_POOL_CAP) ? max_conns : 8;
	pool->impl = pg;
	pool->ops = &K_APP_PG_OPS;
	pool->owns_impl = 0; // modules borrow this pool; host owns lifetime
	return pool;
}

void hw_app_pg_pool_free(hw_app_pg_pool *p) {
	if (!p) return;
	if (p->impl) ap_destroy(p->impl);
	free(p);
}

#else

hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns) {
	(void)dsn;
	(void)max_conns;
	return NULL;
}

void hw_app_pg_pool_free(hw_app_pg_pool *p) {
	(void)p;
}

#endif
