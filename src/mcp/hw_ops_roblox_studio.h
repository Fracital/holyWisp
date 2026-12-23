/*
 * src/mcp/hw_ops_roblox_studio.h - Pure C11 port of the 18 Roblox Studio MCP
 * tools from mcp/roblox-studio/server.mjs.
 *
 * Local DataModel operations run against an in-process thread-safe state.
 * Setting target="mac" or backend="mac" routes get_studio_mode,
 * search_game_tree, get_console_output, execute_luau / run_code, and
 * start_stop_play to the bare-metal macOS Studio bridge
 * (HOLYWISP_MAC_STUDIO_URL, default http://127.0.0.1:8794).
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
