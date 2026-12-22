/*
 * src/mcp/hw_ops_dev.h - Pure C11 implementation of hw_dev_start, hw_dev_stop,
 * hw_dev_restart, hw_dev_list, and hw_dev_logs MCP tools.
 *
 * Manages detached loopback dev server process groups with state stored under
 * $HOLYWISP_MCP_STATE_DIR/dev (default /tmp/holywisp-mcp/dev).
 */
#ifndef HW_OPS_DEV_H
#define HW_OPS_DEV_H

#include "holywisp/buf.h"

#include <stddef.h>

// Allocate an ephemeral free TCP port on 127.0.0.1. Returns port > 0 or -1 on error.
int hw_ops_dev_allocate_port(void);

// Stop all running dev servers bound to `worktree_path` (exact match or subdir).
// Appends stopped IDs as JSON strings into `ids_json_array` (e.g. ["id1","id2"]).
// Returns the number of stopped servers.
int hw_ops_dev_stop_for_worktree(const char *worktree_path, hw_buf *ids_json_array);

// Public tool handlers (also used directly by ctest).
int hw_ops_dev_start(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_dev_stop(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_dev_restart(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_dev_list(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_dev_logs(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_dev_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_dev_schemas(size_t *count_out);
int hw_ops_dev_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
