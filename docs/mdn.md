# MDN documentation and BCD tools

holyWisp includes pure C11 MDN Web Docs and Browser Compatibility Data (BCD) tools exposed both as MCP tools (`holywisp mcp`) and as a standalone CLI subcommand (`holywisp mdn`).

## Architecture and dependencies

- Implementation: `src/mcp/hw_mdn.c` and `src/mcp/hw_mdn.h`.
- HTTP transport: loads `libcurl` at runtime via `hw_sys_dlopen` (`libcurl.so.4`, `libcurl.so`, `libcurl.4.dylib`, `libcurl.dylib`), with zero link-time third-party dependencies.
- Local disk cache: defaults to `~/.cache/holywisp/mdn` (overridable via `HOLYWISP_MDN_CACHE_DIR` or `--cache-dir`). Cache filenames are `<prefix>_<sha256_hex>.cache` derived from the request URL so user input cannot traverse paths.
- Cache format: `HWMDN1 <unix_ts> <body_len> <sha256_hex>\n<body bytes>`. Writes use temp file plus atomic `rename`. Default TTL is 86400 seconds (24 hours). Truncated, expired, or hash-mismatched cache files are treated as misses and refetched.

## CLI commands

```sh
holywisp mdn search <query> [--limit N] [--locale LOC] [--json] [--no-cache] [--cache-dir DIR] [--ttl SEC]
holywisp mdn doc <url-or-slug> [--locale LOC] [--json] [--no-cache] [--cache-dir DIR] [--ttl SEC]
holywisp mdn compat <feature> [--json] [--no-cache] [--cache-dir DIR] [--ttl SEC]
holywisp mdn interface <api> [--locale LOC] [--json] [--no-cache] [--cache-dir DIR] [--ttl SEC]
```

Human-readable text is printed by default. Pass `--json` for compact machine-readable JSON.

## MCP tools

- `hw_mdn_search`: search MDN Web Docs via `https://developer.mozilla.org/api/v1/search?locale=<loc>&q=<query>&size=<limit>`. Arguments: `query` (required), `limit`, `locale`, `noCache`, `format` (`"json"` or `"text"`).
- `hw_mdn_doc`: fetch and summarize an MDN page (`https://developer.mozilla.org/<loc>/docs/<slug>/index.json`), returning title, URL, description, syntax, properties, methods, examples, and browser compatibility summary. Arguments: `target` (required), `locale`, `noCache`, `format`.
- `hw_mdn_compat`: lookup Browser Compatibility Data for a Web API, feature, or member. Arguments: `feature` (required), `noCache`, `format`.
- `hw_mdn_interface`: fetch a Web API interface overview (`https://developer.mozilla.org/<loc>/docs/Web/API/<Api>/index.json`), returning inheritance chain, constructors, properties, methods, events, and browser compatibility. Arguments: `api` (required), `locale`, `noCache`, `format`.

## BCD URL resolution (never fetches monolithic data.json)

`hw_mdn_compat` resolves queries using small per-feature endpoints instead of the 20 MB `data.json` bundle:

- API level (for example `Response` or `api.Response`):
  - Primary: `https://bcd.developer.mozilla.org/bcd/api/v0/current/api.Response.json`
  - Raw GitHub fallback: `https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/Response.json`
- Feature level (for example `css.properties.grid` or `api.fetch`):
  - Primary: `https://bcd.developer.mozilla.org/bcd/api/v0/current/css.properties.grid.json`
  - Raw GitHub fallback: `https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/grid.json` (and `api/_globals/<name>.json` for lowercase global APIs like `api.fetch`)
- Member level (for example `Response.json` or `api.Response.json`):
  - Primary: `https://bcd.developer.mozilla.org/bcd/api/v0/current/api.Response.json.json`
  - Raw GitHub fallback: `https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/Response.json` (traversing `api.Response.json.__compat`)
- Page fallback: if BCD endpoints return 404 for an `api.*` key, `hw_mdn_compat` falls back to the MDN page's `index.json` baseline compatibility table.
