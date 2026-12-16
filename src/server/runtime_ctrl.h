/*
 * server/runtime_ctrl.h - Local desktop / vibeOS runtime discovery manifest (runtime.json),
 * unified hosts/listener control API (/_hw/), and installed `stomp` CLI detection.
 *
 * Strictly opt-in (local-runtime = on / HOLYWISP_LOCAL_RUNTIME=1) and restricted to loopback
 * peers authenticated with a per-boot random Bearer auth_token. Never active on public edge relays.
 */
#ifndef HOLYWISP_SERVER_RUNTIME_CTRL_H
#define HOLYWISP_SERVER_RUNTIME_CTRL_H

#include "holywisp/hosts.h"
#include "holywisp/ws.h"

#include <stddef.h>
#include <stdint.h>

typedef struct hw_runtime_ctrl hw_runtime_ctrl;

typedef struct hw_runtime_ctrl_cfg {
	uint16_t http_port;            // primary HTTP/WS port
	uint16_t wt_port;              // WebTransport port (0 if disabled)
	int has_vlan;                  // 1 if 0xE6 VLAN is enabled
	int has_thttp;                 // 1 if 0xE5 transparent HTTP is enabled
	const char *manifest_override; // optional path (defaults to HOLYWISP_RUNTIME_FILE or platform runtime_dir)
} hw_runtime_ctrl_cfg;

hw_runtime_ctrl *hw_runtime_ctrl_new(const hw_runtime_ctrl_cfg *cfg);
void hw_runtime_ctrl_free(hw_runtime_ctrl *rc);

// Access the shared unified hosts table (vibeos > holywisp > os).
hw_hosts *hw_runtime_ctrl_hosts(hw_runtime_ctrl *rc);

// Return the written runtime.json path (empty string if write failed) and Bearer auth token.
const char *hw_runtime_ctrl_manifest_path(const hw_runtime_ctrl *rc);
const char *hw_runtime_ctrl_auth_token(const hw_runtime_ctrl *rc);

// Handle a local `/_hw/*` HTTP request from a loopback peer.
// Caller MUST verify peer is loopback before calling.
// Writes status, body (malloc'd, caller frees), and body_len. Returns 1 if handled, 0 if not `/_hw/`.
int hw_runtime_ctrl_handle_http(hw_runtime_ctrl *rc, const hw_http_request *req, const uint8_t *body, size_t body_len,
                                int *status_out, char **resp_body_out, size_t *resp_len_out);

#endif
