/*
 * src/mcp/hw_ops_roblox_api.h - Pure C11 port of the 5 roblox_api_* MCP tools
 * from mcp/roblox-api/server.mjs.
 *
 * Tools:
 *   roblox_api_class
 *   roblox_api_search
 *   roblox_api_enum
 *   roblox_api_wiki
 *   roblox_api_compat_diff
 *
 * Uses runtime dlopen(libcurl) for live API-Dump.json, Creator Docs, and Fandom
 * MediaWiki API requests, with disk caching matching the Node implementation.
 * Respects HW_ROBLOX_API_CACHE_DIR, HW_ROBLOX_API_DUMP_URL,
 * HW_ROBLOX_ENGINE_API_C, HW_ROBLOX_CREATOR_DOCS_BASE, and
 * HW_ROBLOX_FANDOM_API_BASE environment overrides.
 */
#ifndef HW_OPS_ROBLOX_API_H
#define HW_OPS_ROBLOX_API_H

#include "holywisp/buf.h"

#include <stddef.h>

// Public tool handlers (also used directly by ctest).
// Return 0 when handled with *is_error set to 0 (ok:true) or 1 (ok:false).
int hw_ops_roblox_api_class(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_roblox_api_search(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_roblox_api_enum(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_roblox_api_wiki(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_roblox_api_compat_diff(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_roblox_api_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_roblox_api_schemas(size_t *count_out);
int hw_ops_roblox_api_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
