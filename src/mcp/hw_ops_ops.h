/*
 * src/mcp/hw_ops_ops.h - Pure C11 implementation of hw_anomalies, hw_audit,
 * hw_graph, hw_linkbot, hw_rbac, and hw_runtime_api MCP tools.
 *
 * Uses runtime dlopen(libcurl) for HTTP/HTTPS requests (hw_runtime_api, hw_graph)
 * and POSIX fork/exec SSH calls for edge telemetry, audit logs, and RBAC control.
 */
#ifndef HW_OPS_OPS_H
#define HW_OPS_OPS_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_anomalies(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_audit(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_graph(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_linkbot(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_rbac(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_runtime_api(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_ops_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_ops_schemas(size_t *count_out);
int hw_ops_ops_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
