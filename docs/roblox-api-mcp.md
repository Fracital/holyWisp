# Roblox API & Wiki MCP Server (`roblox_api_*`)

The Roblox API & Wiki MCP server (`mcp/roblox-api/server.mjs`) lets holyWisp developers and agents inspect any Roblox class, property, method, event, callback, enum, deprecated/legacy API (2006-2026), or wiki article, and statically diff any Lua/Luau script against holyWisp's C Luau runtime (`src/engine/luau_roblox_api.c`).

## Architecture

- **`mcp/roblox-api/lib/api_dump.mjs`** — Downloads and caches `API-Dump.json` from `MaximumADHD/Roblox-Client-Tracker` into `/tmp/holywisp-roblox-api-cache/` (overridable via `HW_ROBLOX_API_CACHE_DIR`) with a 24-hour mtime refresh and stale-cache fallback if offline. Builds in-memory lookup indexes for classes, superclass chains, subclasses, enums, and a curated 2006-2026 historical/legacy API table.
- **`mcp/roblox-api/lib/wiki.mjs`** — Read-only documentation lookup across Roblox Creator Docs (`https://create.roblox.com/docs/reference/engine/...`), Fandom Roblox Wiki MediaWiki API (`https://roblox.fandom.com/api.php`), and local API-Dump context, with per-topic disk caching.
- **`mcp/roblox-api/lib/compat.mjs`** — Dynamically parses `src/engine/luau_roblox_api.c` to discover every currently implemented global, service, class, method, property, signal, and datatype member, then statically scans any Lua/Luau script to report supported, missing, and deprecated/legacy APIs.
- **`mcp/roblox-api/server.mjs`** — Standalone JSON-RPC 2.0 stdio MCP server exposing the 5 `roblox_api_*` tools and exporting `executeRobloxApiTool` for delegation from `mcp/server.mjs`.

## Exposed Tools

1. **`roblox_api_class(name, includeInherited=true, includeDeprecated=true)`**
   Returns the class's superclass chain, subclasses, properties, methods, events, callbacks, tags (`Deprecated`, `ReadOnly`, `NotScriptable`, `Hidden`), and historical/legacy notes. Also resolves removed/legacy classes and globals (e.g. `HopperBin`, `Hint`, `LoadLibrary`).
2. **`roblox_api_search(query, kind="all", includeDeprecated=true, limit=25)`**
   Searches across all classes, members (`property`, `method`, `event`, `callback`), enums, enum items, and 2006-2026 legacy APIs.
3. **`roblox_api_enum(name)`**
   Returns all `EnumItem` entries (name, integer value, tags, `LegacyNames`) for any Roblox `Enum`.
4. **`roblox_api_wiki(topic, source="auto")`**
   Queries Roblox Creator Docs, Fandom Roblox Wiki, and cached API-Dump context, returning structured headings, summaries, and URLs.
5. **`roblox_api_compat_diff(scriptSource)`**
   Statically scans a Lua/Luau script for Roblox services, classes, methods, properties, globals, enums, datatypes, and legacy APIs, cross-referencing `API-Dump.json` and `src/engine/luau_roblox_api.c` to highlight missing engine bindings and deprecated calls.

## Verification

```bash
node --check mcp/roblox-api/server.mjs mcp/roblox-api/lib/api_dump.mjs mcp/roblox-api/lib/wiki.mjs mcp/roblox-api/lib/compat.mjs mcp/server.mjs
node --test mcp/roblox-api/test/roblox_api.test.mjs
```
