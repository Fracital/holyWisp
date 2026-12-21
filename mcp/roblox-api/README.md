# holywisp-roblox-api-mcp

JSON-RPC 2.0 stdio MCP server (and route module for `mcp/server.mjs`) giving agents instant read-only access to **any past or present Roblox API (2006-2026)**:

- Live `API-Dump.json` reflection from `MaximumADHD/Roblox-Client-Tracker` (cached locally in `/tmp/holywisp-roblox-api-cache` with 24h mtime refresh — never committed to git).
- Built-in **2006-2026 Historical / Legacy Roblox API table** (`LoadLibrary`, `HopperBin`, `Hint`, `Message`, `BodyVelocity`/`BodyGyro`/`BodyPosition`/`BodyForce`, `ypcall`, `Game`/`Workspace` aliases, lowercase `Instance` methods, `Model:SetPrimaryPartCFrame`, `Workspace.FilteringEnabled`, etc.).
- Live read-only wiki & documentation lookup across **Roblox Creator Docs** and **Fandom Roblox Wiki** (`roblox.fandom.com/api.php`) with local disk caching.
- Static **Luau compatibility diff** cross-referencing any script against `API-Dump.json` and holyWisp's `src/engine/luau_roblox_api.c`.

## Tools

| Tool | Purpose |
|------|---------|
| `roblox_api_class` | Full class reflection: superclass chain, subclasses, properties, methods, events, callbacks, tags, and legacy notes. |
| `roblox_api_search` | Fast search across all classes, members, enums, enum items, and 2006-2026 legacy APIs. |
| `roblox_api_enum` | Full `Enum` and `EnumItem` names, integer values, tags, and `LegacyNames`. |
| `roblox_api_wiki` | Live read-only query across Roblox Creator Docs, Fandom Roblox Wiki, and cached API-Dump context. |
| `roblox_api_compat_diff` | Static Lua/Luau scanner flagging every Roblox API used and highlighting anything missing from `src/engine/luau_roblox_api.c`. |

## Running

Standalone stdio MCP server:

```bash
node mcp/roblox-api/server.mjs
```

Or routed automatically via `mcp/server.mjs` for any `roblox_api_*` tool call.

## Tests

```bash
node --test mcp/roblox-api/test/roblox_api.test.mjs
```

Environment variables:
- `HW_ROBLOX_API_CACHE_DIR`: override local cache directory (default `/tmp/holywisp-roblox-api-cache`).
