/*
 * server/app_pools.h - Shared Redis (hw_redis_client) and Postgres (runtime dlopen libpq)
 * pool adapters for hw_app_host_ctx (`use <app>;`).
 */
#ifndef HOLYWISP_SERVER_APP_POOLS_H
#define HOLYWISP_SERVER_APP_POOLS_H

#include "holywisp/app.h"

#include <stddef.h>

// Create a shared hw_app_redis adapter backed by holyWisp's thread-safe hw_redis_client.
// Accepts "redis://[:pass@]host[:port][/db]" or "unix:///path".
// Returns NULL on invalid URL or allocation failure. Caller frees with hw_app_redis_adapter_free().
hw_app_redis *hw_app_redis_adapter_new(const char *url);
void hw_app_redis_adapter_free(hw_app_redis *r);

// Create a shared thread-safe Postgres connection pool backed by runtime dlopen("libpq.so.5").
// Returns NULL if libpq is unavailable on the host, DSN is empty, or allocation fails.
// Caller frees with hw_app_pg_pool_free().
hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns);
void hw_app_pg_pool_free(hw_app_pg_pool *p);

#endif
