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
// Increment refcount when `r` is a managed adapter returned by hw_app_redis_adapter_new().
// Returns 1 if retained, 0 if `r` is NULL or caller-owned.
int hw_app_redis_adapter_retain(hw_app_redis *r);
// Returns 1 if `r` is unmanaged or has at most one remaining reference.
// Prefer hw_app_redis_adapter_release_with_cb() to avoid TOCTOU races with concurrent new/retain.
int hw_app_redis_adapter_is_last(const hw_app_redis *r);
// Atomically release one reference to `r`. When `r` is unmanaged or this call drops the last
// reference (while holding the cache lock), calls `on_last(r, ud)` before unlocking and freeing `r`.
void hw_app_redis_adapter_release_with_cb(hw_app_redis *r, void (*on_last)(hw_app_redis *r, void *ud), void *ud);
void hw_app_redis_adapter_free(hw_app_redis *r);

// Create a shared thread-safe Postgres connection pool backed by runtime dlopen("libpq.so.5").
// Returns NULL if libpq is unavailable on the host, DSN is empty, or allocation fails.
// Caller frees with hw_app_pg_pool_free().
hw_app_pg_pool *hw_app_pg_pool_new(const char *dsn, size_t max_conns);
// Increment refcount when `p` is a managed pool returned by hw_app_pg_pool_new().
// Returns 1 if retained, 0 if `p` is NULL or caller-owned.
int hw_app_pg_pool_retain(hw_app_pg_pool *p);
void hw_app_pg_pool_free(hw_app_pg_pool *p);

#endif
