/*
 * src/mcp/hw_ops_deploy.h - Pure C11 implementations of the deploy MCP tools:
 *   hw_deploy, hw_deploy_status, hw_deploy_list, hw_deploy_rollback, hw_pm_deploy.
 */
#ifndef HOLYWISP_HW_OPS_DEPLOY_H
#define HOLYWISP_HW_OPS_DEPLOY_H

#include "holywisp/buf.h"

#include "hw_ops_config.h"

#include <stddef.h>

typedef int (*hw_ops_deploy_tool_fn)(const char *args_json, hw_buf *out, char *err, size_t err_cap);
typedef void (*hw_ops_deploy_reg_cb)(const char *name, const char *schema_json, hw_ops_deploy_tool_fn handler,
                                     void *ud);

/* Resolve the deploy jobs directory ($HOLYWISP_MCP_STATE_DIR/jobs or /tmp/holywisp-mcp/jobs). */
int hw_ops_deploy_jobs_dir(char *out, size_t cap);

/* Build the rsync argv for an rsync target. Returns arg count (excluding NULL) or -1 if not an rsync target. */
int hw_ops_deploy_rsync_argv(const char *target, const char *local_dir, const char *remote_dest, const char **argv_out,
                             size_t argv_cap);

/* Per-tool handlers. Return 0 on success, 1 on tool-level error (JSON written to out). */
int hw_tool_deploy(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_deploy_status(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_deploy_list(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_deploy_rollback(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_pm_deploy(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_pm_deploy_status(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_pm_deploy_list(const char *args_json, hw_buf *out, char *err, size_t err_cap);

/* Single-line registration contract for src/mcp/hw_mcp.c (7 tools). */
int hw_ops_deploy_register(hw_ops_deploy_reg_cb cb, void *ud);
const char *const *hw_ops_deploy_schemas(size_t *count_out);
int hw_ops_deploy_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

/* Dispatch helper: returns 0 (ok), 1 (tool error), or -1 (tool_name not owned by this module). */
int hw_ops_deploy_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap);

#endif
