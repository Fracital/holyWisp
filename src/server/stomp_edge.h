/*
 * server/stomp_edge.h - Atomic HMR loader & worker-pool offload for libstomp_edge.so.
 */
#ifndef HW_SERVER_STOMP_EDGE_H
#define HW_SERVER_STOMP_EDGE_H

#include "holywisp/app.h"
#include "holywisp/stomp_edge.h"

#include <stddef.h>
#include <stdint.h>

typedef struct hw_stomp_edge_mgr hw_stomp_edge_mgr;

// Create/destroy the manager (spawns a bounded async worker pool for Wisp stream 0x05 offload).
hw_stomp_edge_mgr *hw_stomp_edge_new(hw_app_redis *shared_redis, int worker_threads);
void hw_stomp_edge_free(hw_stomp_edge_mgr *mgr);

// Load or atomically hot-reload libstomp_edge.so from `so_path` with optional `config_json`.
// Copies the .so to a unique temp path before dlopen so glibc never returns a stale cached handle,
// swaps the active generation atomically, and drains in-flight calls before destroy()+dlclose().
// Returns 0 on success, -1 on failure (keeping any previously loaded generation intact).
int hw_stomp_edge_load(hw_stomp_edge_mgr *mgr, const char *so_path, const char *config_json, char *err, size_t err_cap);

// Re-load from the last configured so_path/config_json (for SIGHUP / holywisp -s reload).
int hw_stomp_edge_reload(hw_stomp_edge_mgr *mgr, char *err, size_t err_cap);

int hw_stomp_edge_is_loaded(const hw_stomp_edge_mgr *mgr);
uint64_t hw_stomp_edge_generation(const hw_stomp_edge_mgr *mgr);

// Validate and check completeness of an obscured Page Bundle v1 binary request frame.
// Returns:
//   1  when buf[0..len) contains a complete request (*expected_len_out set to exact byte length),
//   0  when more bytes are needed,
//  -1  when the request is malformed or exceeds HW_PB_MAX_REQ_BYTES.
int hw_stomp_edge_req_complete(const uint8_t *buf, size_t len, size_t *expected_len_out);

// Synchronous execution (used by HTTP/3 POST /stomp/pb bridge).
int hw_stomp_edge_bundle_sync(hw_stomp_edge_mgr *mgr, const uint8_t *req_buf, size_t req_len, const char *client_ip,
                              hw_stomp_emit_fn emit_chunk, void *emit_ud, char *err, size_t err_cap);

// Asynchronous worker-pool submission (used by Wisp HW_STREAM_PAGE_BUNDLE=0x05).
// Copies req_buf and client_ip; invokes emit_chunk from a worker thread and finally on_done(ud, rc, err).
typedef void (*hw_stomp_done_fn)(void *ud, int rc, const char *err);

int hw_stomp_edge_submit(hw_stomp_edge_mgr *mgr, const uint8_t *req_buf, size_t req_len, const char *client_ip,
                         hw_stomp_emit_fn emit_chunk, hw_stomp_done_fn on_done, void *ud);

// Process-wide active manager shared between Wisp workers and the built-in STomp HTTP app (`use stomp;`).
hw_stomp_edge_mgr *hw_stomp_edge_global(void);
void hw_stomp_edge_set_global(hw_stomp_edge_mgr *mgr);
void hw_stomp_edge_set_redis(hw_stomp_edge_mgr *mgr, hw_app_redis *shared_redis);
void hw_stomp_edge_clear_redis_if(hw_stomp_edge_mgr *mgr, hw_app_redis *expected);

// Claim a pre-connected WebSocket handoff fd by 32-hex lowercase token.
// On success returns 0, sets *out_fd to a non-blocking socketpair fd, and sets *gen_ref_out to a
// pinned generation handle that the caller must pass to hw_stomp_edge_ws_release() after closing *out_fd.
int hw_stomp_edge_ws_take(hw_stomp_edge_mgr *mgr, const char *token, int *out_fd, void **gen_ref_out);
void hw_stomp_edge_ws_release(void *gen_ref);

// Generalized multi-channel handoff (WS, MEDIA, WEBRTC, WASM, SNAPSHOT, WORKER).
// Falls back to hw_stomp_edge_ws_take_v1 when kind == HW_STOMP_HANDOFF_WS.
int hw_stomp_edge_handoff_take(hw_stomp_edge_mgr *mgr, uint32_t kind, const char *token, const char *range_hdr,
                               int *out_fd, uint32_t *out_flags, char *out_meta_json, size_t meta_cap,
                               void **gen_ref_out);

#endif
