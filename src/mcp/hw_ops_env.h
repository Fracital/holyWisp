/*
 * src/mcp/hw_ops_env.h - Pure C11 MCP tool family for holyWisp development environments.
 *
 * Exposes the 8 hw_env_* tools (hw_env_create, hw_env_list, hw_env_exec, hw_env_ssh,
 * hw_env_start_dev, hw_env_url, hw_env_destroy, hw_env_snapshot) over the single-line
 * registration contract used by src/mcp/hw_mcp.c.
 */
#ifndef HW_OPS_ENV_H
#define HW_OPS_ENV_H

#include "holywisp/buf.h"

#include <stddef.h>

int hw_ops_env_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_env_schemas(size_t *count_out);
int hw_ops_env_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
