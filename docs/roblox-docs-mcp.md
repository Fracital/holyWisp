# Roblox documentation and wiki tools (MCP and CLI)

Pure C11 Roblox documentation, Engine API reference, and Community Wiki lookup tools built directly into `holywisp` (`include/holywisp/roblox_docs.h`, `src/mcp/hw_roblox_docs.c`, `src/mcp/hw_mcp.c`).

## Sources and pinned versions

All outbound HTTPS requests use runtime `dlopen(libcurl)` (zero mandatory link-time dependencies).

- **Engine API dump**: `https://raw.githubusercontent.com/MaximumADHD/Roblox-Client-Tracker/b044d34a6e6a5e39fc524ae7ced86f0786fc6311/API-Dump.json` (pinned to Roblox Studio `0.751.0.7511598`, commit `b044d34a6e6a5e39fc524ae7ced86f0786fc6311`, 2026-12-18). Override with `HOLYWISP_ROBLOX_API_DUMP_URL`. Cache TTL: 7 days (`604800` s).
- **Official Creator Docs sitemap**: `https://create.roblox.com/docs/sitemap.1.xml` (referenced by `https://create.roblox.com/docs/sitemap.xml`; 9,356 English URLs after filtering non-English locale prefixes). Cache TTL: 24 hours (`86400` s).
- **Official Creator Docs Markdown**: `https://create.roblox.com/docs/<slug>.md` (advertised by `Link: <...md>; rel="alternate"; type="text/markdown"` on `create.roblox.com/docs` pages). Used for guides, class descriptions (`reference/engine/classes/<Name>.md`), datatype fallbacks (`reference/engine/datatypes/<Name>.md`), and enum descriptions (`reference/engine/enums/<Name>.md`). Cache TTL: 24 hours (`86400` s).
- **Community Wiki**: `https://roblox.fandom.com/api.php` (MediaWiki `action=query&list=search` and `action=parse&prop=wikitext|categories|displaytitle&redirects=1`). Cache TTL: 6 hours (`21600` s).

## Disk cache

Cached responses are stored under `~/.cache/holywisp/roblox-docs/` (override with `HOLYWISP_ROBLOX_DOCS_CACHE_DIR` or `--cache-dir`).

- Filenames are `<prefix>_<sha256_hex>.cache`, derived from the request key with SHA-256 so user input cannot traverse directories.
- Each file begins with `HWRC1 <unix_ts> <payload_bytes> <payload_sha256_hex>\n`, written atomically via temp file + `fsync` + `rename`.
- Truncated, corrupted, expired, or unrecognized files are treated as cache misses and refetched.

## MCP tools

Registered in `src/mcp/hw_mcp.c` (`holywisp mcp`) with matching schemas in `/home/dev/.gemini/antigravity/mcp/holywisp-mcp/`:

- `hw_roblox_search`: search Creator Docs and/or Community Wiki (`query`, optional `source`: `all`|`creator`|`wiki`, `limit`, `noCache`, `format`).
- `hw_roblox_class`: Engine class or datatype reference (`className`, optional `includeInherited`, `noCache`, `format`).
- `hw_roblox_doc`: fetch and summarize a Creator Docs page (`target`, optional `noCache`, `format`).
- `hw_roblox_wiki`: search and read a Community Wiki article (`topic`, optional `raw`, `limit`, `noCache`, `format`).
- `hw_roblox_enum`: Engine enum and values (`enumName`, optional `noCache`, `format`).

## CLI subcommands

```sh
holywisp roblox search "data model" --source all --limit 5
holywisp roblox class Part --inherited
holywisp roblox class Vector3
holywisp roblox doc projects/data-model
holywisp roblox wiki Builderman --raw
holywisp roblox enum Enum.PartType --json
```

Common flags: `--json`, `--source <all|creator|wiki>`, `--limit <n>`, `--inherited`, `--raw`, `--no-cache`, `--cache-dir <dir>`.
