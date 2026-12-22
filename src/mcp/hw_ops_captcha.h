/*
 * src/mcp/hw_ops_captcha.h - Pure C11 implementation of the 6 captcha_* MCP tools
 * ported from mcp/captcha/server.mjs.
 *
 * Corpus privacy model:
 * - Talks only to the local holyWisp C captcha service over loopback HTTP
 *   (127.0.0.1, localhost, [::1]) or a local Unix domain socket.
 * - Never reads corpus files off disk.
 * - Recursively strips forbidden keys and asserts the privacy invariant before
 *   returning any response.
 */
#ifndef HW_OPS_CAPTCHA_H
#define HW_OPS_CAPTCHA_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_captcha_status(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_captcha_generate_tiles(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_captcha_make_challenge(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_captcha_verify(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_captcha_audit(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_captcha_export_sheet(const char *args_json, hw_buf *out, int *is_error);

// Clear in-memory audit telemetry and export rate-limiter state (for isolated tests).
void hw_ops_captcha_reset_state(void);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_captcha_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_captcha_schemas(size_t *count_out);
int hw_ops_captcha_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
