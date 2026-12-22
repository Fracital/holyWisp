/*
 * src/mcp/hw_mcp.h - Pure C11 JSON-RPC 2.0 stdio MCP server built into holywisp.
 *
 * Replaces Node.js mcp/server.mjs with zero-startup native C11 execution:
 *   holywisp mcp
 */
#ifndef HW_MCP_SERVER_H
#define HW_MCP_SERVER_H

#include <stdio.h>

// Handle a single JSON-RPC 2.0 request line, writing the response line to `out`
// (or nothing for notifications). Returns 0 on success.
int hw_mcp_handle_line(const char *line, FILE *out);

// Run the stdio JSON-RPC 2.0 MCP loop reading from `in` and writing to `out`.
int hw_mcp_run_stdio(FILE *in, FILE *out);

#endif
