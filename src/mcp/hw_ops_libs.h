/*
 * src/mcp/hw_ops_libs.h - Pure C11 implementation of hw_libs_health MCP tool.
 *
 * Inspects edge /usr/lib/holywisp/apps shared object (.so) modules, ABI symbols, /proc/<pid>/maps
 * loaded/stale state, and optional HTTP health endpoints via runtime dlopen(libcurl).
 */
#ifndef HW_OPS_LIBS_H
#define HW_OPS_LIBS_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handler (also used directly by ctest).
int hw_ops_libs_health(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_libs_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_libs_schemas(size_t *count_out);
int hw_ops_libs_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
