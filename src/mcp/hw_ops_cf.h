/*
 * src/mcp/hw_ops_cf.h - Pure C11 implementation of hw_cf_cutover, hw_cf_deploy,
 * hw_cf_dns, hw_cf_pages, and hw_cf_sync_creds MCP tools.
 *
 * Reuses src/npm/cf_pages.c (hw_hnpm_cf_cli) for pages, dns, cutover, and sync-creds
 * via isolated fork+pipe capture, and implements wrangler.toml Worker deployment
 * (hw_cf_deploy) using runtime dlopen(libcurl).
 */
#ifndef HW_OPS_CF_H
#define HW_OPS_CF_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_cf_cutover(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_deploy(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_deployment_status(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_dns(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_pages(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_pages_list(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_cf_sync_creds(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_cf_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_cf_schemas(size_t *count_out);
int hw_ops_cf_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
