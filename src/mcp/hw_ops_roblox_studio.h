/*
 * src/mcp/hw_ops_roblox_studio.h - Pure C11 port of the 17 Roblox Studio MCP
 * tools from mcp/roblox-studio/server.mjs.
 *
 * Local DataModel operations run against an in-process thread-safe state.
 * Live RCC tools call /rcc/internal/debug/... via runtime dlopen(libcurl)
 * and fail closed when HW_RCC_DEBUG_TOKEN is unset or shorter than 24 chars.
 */
#ifndef HW_OPS_ROBLOX_STUDIO_H
#define HW_OPS_ROBLOX_STUDIO_H

#include "holywisp/buf.h"

#include <stddef.h>

// Reset the in-process Studio DataModel state to its initial seed instances.
void hw_ops_roblox_studio_reset_state(void);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_roblox_studio_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_roblox_studio_schemas(size_t *count_out);
int hw_ops_roblox_studio_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
