# MCP parity baselines

Raw JSON-RPC 2.0 stdio captures recorded on 2026-12-22 before removing the Node
MCP servers from `/home/dev/src/holyWisp`.

## Files

- `server.json`: Full `initialize`, `tools/list`, and `tools/call` capture for
  `mcp/server.mjs` (69 tools).
- `server-tools-list.json`: Standalone `initialize` and `tools/list` capture for
  `mcp/server.mjs` (69 tools).
- `c11-server.json`: Full `initialize`, `tools/list`, and `tools/call` capture
  for `/home/dev/.local/bin/holywisp mcp` (79 tools: the 69 overlapping tools
  plus 10 C11-only tools).
- `c11-tools-list.json`: Standalone `initialize` and `tools/list` capture for
  `/home/dev/.local/bin/holywisp mcp` (79 tools).
- `captcha.json`: Full capture for `mcp/captcha/server.mjs` (6 tools).
- `roblox-api.json`: Full capture for `mcp/roblox-api/server.mjs` (5 tools).
- `roblox-studio.json`: Full capture for `mcp/roblox-studio/server.mjs` (17
  tools).
- `js-ts-tracked-before.txt`: Literal output of
  `git ls-files | grep -E '\.(js|mjs|cjs|ts)$'` on 2026-12-22 (138 paths).

## How they were captured

Each server was started over stdio with
`/home/dev/.local/opt/node-v24.22.3-linux-x64/bin/node` (or
`/home/dev/.local/bin/holywisp mcp` for the C11 baseline) and driven with:

1. `initialize` (`protocolVersion: "2024-11-05"`).
2. `notifications/initialized`.
3. `tools/list` with `{}`.
4. `tools/call` for each tool with minimal non-destructive arguments (`dryRun:
   true`, nonexistent targets/IDs, or loopback port 1 where a live service is
   required) so error-path strings and response shapes are captured without
   mutating edge or devbox state.

For `server.json` and `c11-server.json`, each `tools/call` ran in its own
short-lived stdio session with a 6-second timeout so a slow remote call could
not block subsequent tools. Calls that exceeded the timeout are stored verbatim
with `"_timeout": true` and `"_timeout_s": 6.0`.

## Verification

`tests/test_parity_tools.c` (registered as ctest `test_parity_tools`) reads
`tests/parity/server.json` directly from disk and does not invoke Node at test
time. It runs three checks:

1. `test_parity_tools_list`: Fails if any tool from `mcp/server.mjs` is missing
   from the live C11 `tools/list`, or if its description, `inputSchema.required`
   set, property names, property types, or nested object schemas differ.
2. `test_parity_tools_call_keys`: Calls a deterministic local subset of tools
   through `hw_mcp_handle_line` using the recorded arguments and compares result
   object keys, `content[0]` keys, and top-level JSON keys when
   `content[0].text` parses as a JSON object in both responses.
3. `test_parity_c11_only_tools`: Asserts that all 10 C11-only tools (`hw_ci`,
   `hw_mdn_compat`, `hw_mdn_doc`, `hw_mdn_interface`, `hw_mdn_search`,
   `hw_roblox_class`, `hw_roblox_doc`, `hw_roblox_enum`, `hw_roblox_search`,
   `hw_roblox_wiki`) are present in the live C11 `tools/list` with a non-empty
   description and an `object` `inputSchema` containing a `properties` object.
