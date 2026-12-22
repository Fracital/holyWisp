/*
 * src/mcp/hw_ops_filter.h - Pure C11 implementation of hw_filter_check and
 * hw_filter_bulkcheck MCP tools.
 *
 * Queries Holt's public REST API (https://fracit.al/_holt/api/filter/{check,bulkcheck})
 * using runtime dlopen(libcurl). Respects HOLYWISP_FILTER_API_BASE for local tests.
 */
#ifndef HW_OPS_FILTER_H
#define HW_OPS_FILTER_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_filter_check(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_filter_bulkcheck(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_filter_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_filter_schemas(size_t *count_out);
int hw_ops_filter_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
