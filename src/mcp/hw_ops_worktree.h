/*
 * src/mcp/hw_ops_worktree.h - Pure C11 implementation of hw_worktree_create,
 * hw_worktree_status, hw_worktree_sync, and hw_worktree_cleanup MCP tools.
 *
 * Enforces e9x (github.com) remotes, rejects github2 aliases, tracks build dir
 * disk usage, and cleans up bound dev servers via hw_ops_dev_stop_for_worktree.
 */
#ifndef HW_OPS_WORKTREE_H
#define HW_OPS_WORKTREE_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
int hw_ops_worktree_create(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_worktree_status(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_worktree_sync(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_worktree_cleanup(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_worktree_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_worktree_schemas(size_t *count_out);
int hw_ops_worktree_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
