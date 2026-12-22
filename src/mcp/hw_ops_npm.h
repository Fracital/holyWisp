/*
 * src/mcp/hw_ops_npm.h - Pure C11 implementation of hw_npm_login, hw_npm_sync,
 * and hw_pm_list MCP tools.
 *
 * Reuses src/npm/commands.c helpers for registry URL normalization, HTTP transport,
 * and ~/.npmrc credential persistence (0600).
 */
#ifndef HW_OPS_NPM_H
#define HW_OPS_NPM_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_npm_login(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_npm_sync(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_pm_list(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_npm_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_npm_schemas(size_t *count_out);
int hw_ops_npm_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
