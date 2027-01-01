/*
 * src/mcp/hw_mcp.c - Native C11 JSON-RPC 2.0 stdio MCP server for holyWisp.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_mcp.h"

#include "holywisp/roblox_docs.h"

#include "hw_ci.h"
#include "hw_mdn.h"
#include "hw_node_docs.h"
#include "hw_ops_captcha.h"
#include "hw_ops_cf.h"
#include "hw_ops_config.h"
#include "hw_ops_deploy.h"
#include "hw_ops_dev.h"
#include "hw_ops_env.h"
#include "hw_ops_filter.h"
#include "hw_ops_libs.h"
#include "hw_ops_npm.h"
#include "hw_ops_ops.h"
#include "hw_ops_roblox_api.h"
#include "hw_ops_roblox_studio.h"
#include "hw_ops_service.h"
#include "hw_ops_test.h"
#include "hw_ops_worktree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

static void json_esc_len(const char *src, size_t len, char *dst, size_t cap) {
	if (!cap) return;
	size_t o = 0;
	for (size_t i = 0; src && i < len && o + 6 < cap; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '\0') break;
		if (c == '"' || c == '\\') {
			dst[o++] = '\\';
			dst[o++] = (char)c;
		} else if (c == '\n') {
			dst[o++] = '\\';
			dst[o++] = 'n';
		} else if (c == '\r') {
			dst[o++] = '\\';
			dst[o++] = 'r';
		} else if (c == '\t') {
			dst[o++] = '\\';
			dst[o++] = 't';
		} else if (c >= 0x20) {
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
}

static void json_esc(const char *src, char *dst, size_t cap) {
	json_esc_len(src, src ? strlen(src) : 0, dst, cap);
}

// Extract raw JSON id token (integer or quoted string) from request.
static int extract_id(const char *line, char *out, size_t cap) {
	const char *p = strstr(line, "\"id\"");
	if (!p) return 0;
	p += 4;
	while (*p == ' ' || *p == '\t' || *p == ':') p++;
	if (*p == '"') {
		size_t o = 0;
		out[o++] = *p++;
		while (*p && *p != '"' && o + 2 < cap) out[o++] = *p++;
		if (*p == '"') out[o++] = *p++;
		out[o] = '\0';
		return 1;
	}
	if ((*p >= '0' && *p <= '9') || *p == '-') {
		size_t o = 0;
		while (((*p >= '0' && *p <= '9') || *p == '-') && o + 1 < cap) out[o++] = *p++;
		out[o] = '\0';
		return 1;
	}
	return 0;
}

static int run_cmd_capture(const char *cmd, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	out[0] = '\0';
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;
	size_t used = 0;
	while (used + 1 < cap) {
		size_t n = fread(out + used, 1, cap - 1 - used, fp);
		if (n == 0) break;
		used += n;
	}
	out[used] = '\0';
	int st = pclose(fp);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void write_tool_text_len(FILE *out, const char *id, const char *text, size_t len, int is_error) {
	size_t cap = len * 2 + 16;
	char *esc = malloc(cap);
	if (!esc) return;
	json_esc_len(text, len, esc, cap);
	fprintf(
	    out,
	    "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"%s\"}],\"isError\":%s}}\n",
	    id, esc, is_error ? "true" : "false");
	fflush(out);
	free(esc);
}

static void write_tool_text(FILE *out, const char *id, const char *text, int is_error) {
	write_tool_text_len(out, id, text ? text : "", text ? strlen(text) : 0, is_error);
}

static int is_safe_arg(const char *s) {
	if (!s) return 1;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.' || c == '/' || c == ':' || c == ',')) {
			return 0;
		}
	}
	return 1;
}

static int is_safe_pkg_arg(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.' || c == '/' || c == '@' || c == ':')) {
			return 0;
		}
	}
	return 1;
}

// Keep per-tool JSON schemas as separate array elements rather than one concatenated string literal
// so the table never exceeds ISO C99's 4095-byte string literal limit under -Werror=overlength-strings.
static const char
    *const
        TOOLS_LIST_ITEMS[] =
            {
                "{\"name\":\"hw_ci\",\"description\":\"Native C11 holywisp ci (status, repos, targets, runs, latest, watch, logs, trigger).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"repo\":{\"type\":\"string\"},\"runId\":{\"type\":\"string\"}}}}",
                "{\"name\":\"hw_verify\",\"description\":\"Single-call local repo verification gate running format, lint, prose/changelog check, typecheck, build, and tests in order. Automatically uses @sysce/estrogen (fmt/lint/tidy/check) when available and falls back to repo npm/make scripts.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"description\":\"Project name or alias (e.g. powermouse, holywisp, vibeos, fracital).\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional worktree path to verify instead of the default repo path.\"},\"steps\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Optional subset/order of steps: format, lint, prose, typecheck, build, test.\"},\"fix\":{\"type\":\"boolean\",\"description\":\"Pass auto-fix flags where supported (e.g. fmt, lint --fix, make format).\"},\"failFast\":{\"type\":\"boolean\",\"description\":\"Stop on first failing step (default true).\"},\"useEstrogen\":{\"type\":\"boolean\",\"description\":\"Prefer @sysce/estrogen CLI when installed (default true).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Return the resolved command plan without executing (default false).\"},\"timeoutMs\":{\"type\":\"integer\",\"description\":\"Per-step timeout in ms (default 300000).\"}},\"required\":[\"target\"]}}",
                "{\"name\":\"hw_ship\",\"description\":\"Single-call ship workflow: runs hw_verify as a hard local gate, deploys via hw_deploy, syncs and restarts stomp-remote-worker.service on edge for powermouse, reloads edge via hw_edge_reload, and probes live health endpoints.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"description\":\"Deployable target: powermouse, holywisp, vibeos, fracital, cloaks-fracital, kewl, holt, fg, wispbaby, abstractv2.\"},\"mode\":{\"type\":\"string\",\"description\":\"Deploy mode (e.g. binary, so, web, all).\"},\"domain\":{\"type\":\"string\",\"description\":\"Domain name when target is cloaks-fracital.\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional worktree path to verify and ship from.\"},\"steps\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Optional hw_verify step subset/order.\"},\"fix\":{\"type\":\"boolean\",\"description\":\"Pass auto-fix flags to hw_verify steps (default false).\"},\"skipVerify\":{\"type\":\"boolean\",\"description\":\"Skip hw_verify gate and let hw_deploy run build (default false).\"},\"syncRemoteWorker\":{\"type\":\"boolean\",\"description\":\"Sync and restart stomp-remote-worker.service on edge (default true for powermouse).\"},\"reloadEdge\":{\"type\":\"boolean\",\"description\":\"Run hw_edge_reload (validateFirst=true) after deploy (default true).\"},\"verifyHealth\":{\"type\":\"boolean\",\"description\":\"Probe live health endpoints after deploy (default true).\"},\"autoRollback\":{\"type\":\"boolean\",\"description\":\"Restore .prev on failed binary/.so health checks (default true).\"},\"useEstrogen\":{\"type\":\"boolean\",\"description\":\"Prefer @sysce/estrogen CLI during hw_verify (default true).\"},\"offloadHost\":{\"type\":\"string\",\"description\":\"Optional SSH build host when skipVerify=true.\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview all verify, deploy, remote-worker, reload, and health steps without mutating edge.\"},\"async\":{\"type\":\"boolean\",\"description\":\"Detach hw_deploy asynchronously and return jobId.\"},\"waitMs\":{\"type\":\"integer\",\"description\":\"Max ms to wait for hw_deploy before detaching.\"},\"callbackAgent\":{\"type\":\"string\",\"description\":\"Optional agy-agents conversation ID for deploy completion notifications.\"},\"callbackUrl\":{\"type\":\"string\",\"description\":\"Optional webhook URL for deploy callbacks.\"}},\"required\":[\"target\"]}}",
                "{\"name\":\"hw_list\",\"description\":\"List all local dev/forked holyWisp processes and remote edge systemd services in a pm2-style table with PID, uptime, restarts, status, CPU%, and RAM MB.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"includeLocal\":{\"type\":\"boolean\",\"description\":\"Include local processes/dev servers (default true).\"},\"includeRemote\":{\"type\":\"boolean\",\"description\":\"Include remote edge systemd units (default true).\"}}}}",
                "{\"name\":\"hw_stats\",\"description\":\"Fetch live wisp.baby telemetry (throughput down/up, active sessions/streams, 24h peak, 5h/7d/30d/all totals, speedtest bytes, site breakdown, domain breakdown).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\",\"description\":\"Stats endpoint URL (default https://wisp.baby/live).\"},\"localPort\":{\"type\":\"integer\",\"description\":\"Query local http://127.0.0.1:<port>/stats instead of remote URL.\"}}}}",
                "{\"name\":\"hw_edge_status\",\"description\":\"Check edge SSH latency, holyWisp version, core systemd unit states, enabled sites, and live HTTPS health checks.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"includeSites\":{\"type\":\"boolean\",\"description\":\"Include enabled sites in /etc/holywisp/sites-enabled (default true).\"},\"checkUrls\":{\"type\":\"boolean\",\"description\":\"Probe live HTTPS endpoints (default true).\"}}}}",
                "{\"name\":\"hw_edge_reload\",\"description\":\"Validate /etc/holywisp/holywisp.conf on edge and reload (SIGHUP) or restart abulxt-edge-wisp.service.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"reload\",\"restart\"],\"description\":\"reload (SIGHUP) or restart (default reload).\"},\"validateFirst\":{\"type\":\"boolean\",\"description\":\"Run holywisp -t before reloading (default true).\"}}}}",
                "{\"name\":\"hw_service_control\",\"description\":\"Start, stop, restart, SIGHUP-reload, or inspect any live edge systemd service (e.g. holywisp, edge-router, cloudflared, edge-mail, kewl-tunnel, kn-coord, kn-finder, kn-rentd, or *.service). Validates edge config before holyWisp restart/reload.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"service\":{\"type\":\"string\",\"description\":\"Friendly service name or systemd unit name (*.service).\"},\"action\":{\"type\":\"string\",\"enum\":[\"status\",\"start\",\"stop\",\"restart\",\"reload\"],\"description\":\"Lifecycle action.\"},\"validateFirst\":{\"type\":\"boolean\",\"description\":\"Validate /etc/holywisp/holywisp.conf before restarting/reloading holyWisp (default true).\"}},\"required\":[\"service\",\"action\"]}}",
                "{\"name\":\"hw_logs\",\"description\":\"Pull systemd journalctl logs (or local dev server logs) for any hosted service: holywisp, powermouse, vibeos, fracital, vault, wispbaby, kewl, holt, fg, snootyrecords, krunk, kn-coord, kn-finder, kn-rentd, edge-router, cloudflared, edge-mail, pages, holyunblocker, splash, or a managed dev server ID.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"service\":{\"type\":\"string\",\"description\":\"Service name, systemd unit, or local dev server ID (default holywisp).\"},\"lines\":{\"type\":\"integer\",\"description\":\"Number of journal lines to fetch (1-2000, default 80).\"},\"since\":{\"type\":\"string\",\"description\":\"Optional journalctl --since expression (e.g. '10 min ago').\"},\"until\":{\"type\":\"string\",\"description\":\"Optional journalctl --until expression.\"},\"priority\":{\"type\":\"string\",\"description\":\"Optional journalctl priority filter (0-7 or err/warning/info).\"},\"grep\":{\"type\":\"string\",\"description\":\"Optional case-insensitive regex filter on returned lines.\"},\"parseErrors\":{\"type\":\"boolean\",\"description\":\"Extract structured warnings/errors (default true).\"}}}}",
                "{\"name\":\"hw_config_test\",\"description\":\"Validate holyWisp nginx/site configs locally, on edge, or across ~/src/infra templates and return structured errors.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"enum\":[\"edge\",\"local\",\"infra\"],\"description\":\"Where to validate (default edge).\"},\"configPath\":{\"type\":\"string\",\"description\":\"Optional explicit config path for local or edge target.\"}}}}",
                "{\"name\":\"hw_cf_status\",\"description\":\"Check Cloudflare credential source, OAuth refresh state, and API zone connectivity (uses native C11 `holywisp cf status` when available).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
                "{\"name\":\"hw_filter_vendors\",\"description\":\"List all 43 web filter vendors supported by Holt's public filter API (https://fracit.al/_holt/api/filter/vendors). For full Discord API v10 and Holt admin/extension control, use holt-mcp.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
                "{\"name\":\"hw_worktree_list\",\"description\":\"List git worktrees for a repo/project with dirty counts, ahead/behind, heavy build dir MB usage, active dev servers, and devbox free disk.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Project name.\"},\"repoPath\":{\"type\":\"string\",\"description\":\"Explicit repository path.\"}}}}",
                "{\"name\":\"hw_npm_browse\",\"description\":\"Browse the holyWisp npm registry catalog (default https://pm.eli.gift) as a table showing package, latest, nightly, [VERIFIED] badge, size, and updated date.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL (default https://pm.eli.gift).\"},\"width\":{\"type\":\"integer\",\"description\":\"Table width in columns (default 100).\"}}}}",
                "{\"name\":\"hw_npm_info\",\"description\":\"Fetch metadata, dist-tags, and versions for a package in the holyWisp npm registry.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"Package name (e.g. @holywisp/core, holywisp, or js2wasm@0.1.0).\"},\"version\":{\"type\":\"string\",\"description\":\"Optional version or dist-tag (e.g. 0.1.0 or latest).\"},\"registry\":{\"type\":\"string\",\"description\":\"Registry URL (default https://pm.eli.gift).\"}}}}",
                "{\"name\":\"hw_npm_search\",\"description\":\"Search packages in the holyWisp npm registry.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"query\"],\"properties\":{\"query\":{\"type\":\"string\",\"description\":\"Search query text.\"},\"size\":{\"type\":\"integer\",\"description\":\"Maximum number of results (default 20).\"},\"registry\":{\"type\":\"string\",\"description\":\"Registry URL (default https://pm.eli.gift).\"}}}}",
                "{\"name\":\"hw_npm_publish\",\"description\":\"Publish a package directory to pm.eli.gift and optionally https://registry.npmjs.org (dual-publish via registries/alsoNpmjs/registry='both') using ~/.npmrc scoped auth and optional npm-otp 2FA.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dir\":{\"type\":\"string\",\"description\":\"Package directory containing package.json (default cwd).\"},\"registry\":{\"type\":\"string\",\"description\":\"Registry URL or alias ('pm', 'npmjs', 'both'; default https://pm.eli.gift).\"},\"registries\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Explicit list of target registries (e.g. ['https://pm.eli.gift', 'https://registry.npmjs.org']).\"},\"alsoNpmjs\":{\"type\":\"boolean\",\"description\":\"Also publish to https://registry.npmjs.org alongside the primary registry (default false).\"},\"otp\":{\"type\":\"string\",\"description\":\"Optional 6-digit 2FA OTP sent in the npm-otp header.\"},\"access\":{\"type\":\"string\",\"enum\":[\"public\",\"restricted\"],\"description\":\"Package access level.\"},\"tag\":{\"type\":\"string\",\"description\":\"Dist-tag to assign (default nightly).\"},\"nightly\":{\"type\":\"boolean\",\"description\":\"Compute nightly version string (default true).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Compute version and target URL without publishing (default false).\"}}}}",
                "{\"name\":\"hw_npm_whoami\",\"description\":\"Check authenticated npm username and ~/.npmrc credential resolution for pm.eli.gift or registry.npmjs.org.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL or alias ('pm', 'npmjs'; default https://registry.npmjs.org).\"}}}}",
                "{\"name\":\"hw_npm_logout\",\"description\":\"Revoke the stored bearer token (DELETE /-/user/token/<tok>) and remove scoped auth lines for the target registry from ~/.npmrc (0600).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL or alias ('pm', 'npmjs'; default https://registry.npmjs.org).\"}}}}",
                "{\"name\":\"hw_mdn_search\",\"description\":\"Search MDN Web Docs entries via developer.mozilla.org with local disk cache.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
                "{\"name\":\"hw_mdn_doc\",\"description\":\"Fetch and summarize an MDN Web Docs page (title, syntax, description, properties, methods, examples, compat).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
                "{\"name\":\"hw_mdn_compat\",\"description\":\"Lookup Browser Compatibility Data (BCD) for a Web API, feature, or member without fetching monolithic data.json.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"feature\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"feature\"]}}",
                "{\"name\":\"hw_mdn_interface\",\"description\":\"Overview of a Web API interface on MDN (inheritance, constructors, properties, methods, events, compat).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"api\":{\"type\":\"string\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"api\"]}}",
                "{\"name\":\"hw_roblox_search\",\"description\":\"Search Roblox Creator Documentation (create.roblox.com/docs) and the Community Wiki (roblox.fandom.com) with source filter and local disk cache.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"source\":{\"type\":\"string\",\"enum\":[\"all\",\"creator\",\"wiki\"]},\"limit\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
                "{\"name\":\"hw_roblox_class\",\"description\":\"Look up a Roblox Engine class or datatype reference (inheritance chain, properties, methods, events, callbacks, security, serialization, tags, deprecation notes).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"className\":{\"type\":\"string\"},\"includeInherited\":{\"type\":\"boolean\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"className\"]}}",
                "{\"name\":\"hw_roblox_doc\",\"description\":\"Fetch and summarize a Roblox Creator Documentation page (title, summary, headings, body content) by URL or slug.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
                "{\"name\":\"hw_roblox_wiki\",\"description\":\"Search and read a Roblox Community Wiki article on roblox.fandom.com (title, summary, categories, plain text, optional raw wikitext).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"topic\":{\"type\":\"string\"},\"raw\":{\"type\":\"boolean\"},\"limit\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"topic\"]}}",
                "{\"name\":\"hw_roblox_enum\",\"description\":\"Look up a Roblox Engine enum and its values (names, numeric values, tags, descriptions) from pinned API-Dump.json and Creator Docs.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"enumName\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"enumName\"]}}",
                "{\"name\":\"node_doc_search\",\"description\":\"Full-text search across Node.js API documentation, optionally pinned to one or more Node.js versions (e.g. v18.20.4, v20.11.1, v22, latest, lts/*, or comma-separated versions). Backed by SHA-256 disk cache at ~/.cache/holywisp/node-docs/<version>/.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"query\"],\"properties\":{\"query\":{\"type\":\"string\",\"description\":\"Search query text (API name, method, class, or keywords).\"},\"version\":{\"type\":\"string\",\"description\":\"Optional Node.js version selector (e.g. v22, v20.11.1, 18, latest, lts/*, lts/jod, or comma-separated list like v18,v20,v22). Defaults to latest stable.\"},\"module\":{\"type\":\"string\",\"description\":\"Optional module slug filter (e.g. fs, vm, v8, child_process).\"},\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of results per version (default 20, max 100).\"},\"noCache\":{\"type\":\"boolean\",\"description\":\"Bypass local SHA-256 disk cache and refetch from nodejs.org (default false).\"}}}}",
                "{\"name\":\"node_doc_get\",\"description\":\"Fetch a specific Node.js documentation page for a given Node.js version (e.g. api/fs.html, api/vm.html) from nodejs.org with SHA-256 disk caching.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"version\",\"path\"],\"properties\":{\"version\":{\"type\":\"string\",\"description\":\"Node.js version selector (e.g. v22, v20.11.1, 18, latest, lts/*).\"},\"path\":{\"type\":\"string\",\"description\":\"Documentation page path or module slug (e.g. api/fs.html, api/vm.html, vm).\"},\"format\":{\"type\":\"string\",\"enum\":[\"text\",\"html\",\"json\"],\"description\":\"Output format: 'text' (cleaned text + headings, default), 'html' (raw HTML), or 'json' (API JSON).\"},\"maxChars\":{\"type\":\"integer\",\"description\":\"Maximum characters to return for text/html output (default 24000, max 200000).\"},\"noCache\":{\"type\":\"boolean\",\"description\":\"Bypass local SHA-256 disk cache and refetch from nodejs.org (default false).\"}}}}",
                "{\"name\":\"node_doc_versions\",\"description\":\"List available Node.js versions from the cached official release index (https://nodejs.org/dist/index.json), including latest stable, latest LTS, active major lines, and versions cached on disk.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"major\":{\"type\":\"integer\",\"description\":\"Optional major version filter (e.g. 22, 20, 18).\"},\"ltsOnly\":{\"type\":\"boolean\",\"description\":\"Return only LTS releases (default false).\"},\"includePrerelease\":{\"type\":\"boolean\",\"description\":\"Include alpha/beta/rc releases (default false).\"},\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of versions to return (default 50, max 1000).\"},\"noCache\":{\"type\":\"boolean\",\"description\":\"Bypass local SHA-256 disk cache for dist/index.json (default false).\"}}}}",
                "{\"name\":\"node_doc_api_section\",\"description\":\"Return a structured summary of one Node.js module's API surface (classes, methods, properties, events, stability, added/deprecated versions) for a specific Node.js version.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"version\",\"module\"],\"properties\":{\"version\":{\"type\":\"string\",\"description\":\"Node.js version selector (e.g. v22, v20.11.1, 18, latest, lts/*).\"},\"module\":{\"type\":\"string\",\"description\":\"Module name or slug (e.g. fs, vm, v8, child_process, node:http2).\"},\"includeDescriptions\":{\"type\":\"boolean\",\"description\":\"Include short descriptions per symbol (default true).\"},\"noCache\":{\"type\":\"boolean\",\"description\":\"Bypass local SHA-256 disk cache and refetch from nodejs.org (default false).\"}}}}",
                "{\"name\":\"node_doc_diff\",\"description\":\"Compare a Node.js documentation module or page between two versions and report added, removed, newly deprecated, stability-changed, and signature-changed APIs.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"versionA\",\"versionB\",\"path\"],\"properties\":{\"versionA\":{\"type\":\"string\",\"description\":\"Base Node.js version selector (e.g. v18, v18.20.4).\"},\"versionB\":{\"type\":\"string\",\"description\":\"Target Node.js version selector (e.g. v22, v22.24.0).\"},\"path\":{\"type\":\"string\",\"description\":\"Module name or doc page path (e.g. fs, api/fs.html, vm, child_process).\"},\"noCache\":{\"type\":\"boolean\",\"description\":\"Bypass local SHA-256 disk cache and refetch from nodejs.org (default false).\"}}}}",
};

static void exec_tool(FILE *out, const char *id, const char *tool_name, const char *args_json) {
	char buf[65536];
	buf[0] = '\0';
	int rc = 0;

	if (strcmp(tool_name, "hw_ci") == 0) {
		char action[64] = "status", repo[128] = "", run_id[128] = "";
		(void)hw_ci_json_get_str(args_json, "action", action, sizeof(action));
		(void)hw_ci_json_get_str(args_json, "repo", repo, sizeof(repo));
		(void)hw_ci_json_get_str(args_json, "runId", run_id, sizeof(run_id));
		if (strcmp(action, "targets") == 0) {
			hw_ci_targets_json(buf, sizeof(buf));
		} else if (strcmp(action, "repos") == 0) {
			hw_ci_repos_json(buf, sizeof(buf));
		} else if (strcmp(action, "runs") == 0) {
			rc = run_cmd_capture("holywisp ci runs", buf, sizeof(buf));
		} else if (strcmp(action, "status") == 0) {
			rc = run_cmd_capture("holywisp ci status", buf, sizeof(buf));
		} else if (strcmp(action, "latest") == 0) {
			if (!repo[0] || !is_safe_arg(repo)) {
				write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid repo\"}\n", 1);
				return;
			}
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci latest %s", repo);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "watch") == 0) {
			if (!run_id[0] || !is_safe_arg(run_id)) {
				write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid runId\"}\n", 1);
				return;
			}
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci watch %s", run_id);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "logs") == 0) {
			if (!run_id[0] || !is_safe_arg(run_id)) {
				write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid runId\"}\n", 1);
				return;
			}
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci logs %s", run_id);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "trigger") == 0) {
			if (!repo[0] || !is_safe_arg(repo)) {
				write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid repo\"}\n", 1);
				return;
			}
			char cmd[512];
			snprintf(cmd, sizeof(cmd), "holywisp ci trigger %s", repo);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"unknown hw_ci action\"}\n", 1);
			return;
		}
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}

	if (strcmp(tool_name, "hw_verify") == 0) {
		char target[128] = "holywisp", steps[256] = "";
		(void)hw_ci_json_get_str(args_json, "target", target, sizeof(target));
		(void)hw_ci_json_get_str(args_json, "steps", steps, sizeof(steps));
		const hw_ci_repo *r = hw_ci_find_repo(target);
		if (!r) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"unknown target\"}\n", 1);
			return;
		}
		char cmd[4096];
		if (strcmp(r->slug, "holywisp") == 0) {
			int jobs = hw_ci_resolve_jobs();
			snprintf(
			    cmd, sizeof(cmd),
			    "cd %s && make check-format && cmake --build build/release -j %d && ctest --test-dir build/release --output-on-failure -j %d",
			    r->repo_path, jobs, jobs);
		} else {
			hw_ci_runner_cfg rcfg;
			hw_ci_parse_runner_config(NULL, &rcfg);
			char cfg_path[640];
			snprintf(cfg_path, sizeof(cfg_path), "%s/.holywisp-ci.json", r->repo_path);
			FILE *cf = fopen(cfg_path, "r");
			if (cf) {
				char cbuf[8192];
				size_t rn = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
				fclose(cf);
				cbuf[rn] = '\0';
				hw_ci_parse_runner_config(cbuf, &rcfg);
			}
			char step_list[256];
			snprintf(step_list, sizeof(step_list), "%s", steps[0] ? steps : r->default_steps);
			size_t off = (size_t)snprintf(cmd, sizeof(cmd), "cd %s", r->repo_path);
			int matched_any = 0;
			char *save = NULL;
			for (char *tok = strtok_r(step_list, ",", &save); tok && off + 64 < sizeof(cmd);
			     tok = strtok_r(NULL, ",", &save)) {
				while (*tok == ' ') tok++;
				if (!*tok) continue;
				const char *cc = hw_ci_runner_cfg_get_cmd(&rcfg, tok);
				if (cc) {
					off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " && (%s)", cc);
					matched_any = 1;
				}
			}
			if (!matched_any) {
				write_tool_text(out, id, "{\"ok\":false,\"error\":\"no commands configured in .holywisp-ci.json\"}\n",
				                1);
				return;
			}
		}
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : (rc == 0 ? "{\"ok\":true}\n" : "{\"ok\":false}\n"), rc != 0);
		return;
	}

	if (strcmp(tool_name, "hw_list") == 0) {
		rc = run_cmd_capture("holywisp list --json", buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_stats") == 0) {
		rc = run_cmd_capture("holywisp stats --json", buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_edge_status") == 0 || strcmp(tool_name, "hw_config_test") == 0) {
		const char *eh = hw_ops_edge_host();
		if (!is_safe_arg(eh)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid HOLYWISP_EDGE_HOST\"}\n", 1);
			return;
		}
		char cmd[512];
		if (strcmp(tool_name, "hw_config_test") == 0) {
			snprintf(cmd, sizeof(cmd),
			         "ssh %s 'HOLYWISP_CHECK_TIMEOUT_S=60 /usr/local/bin/holywisp --check-config -c "
			         "/etc/holywisp/holywisp.conf' 2>&1",
			         eh);
		} else {
			snprintf(cmd, sizeof(cmd),
			         "ssh %s 'systemctl show holywisp.service -p ActiveState -p MainPID -p NRestarts --no-pager' 2>&1",
			         eh);
		}
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_edge_reload") == 0) {
		const char *eh = hw_ops_edge_host();
		if (!is_safe_arg(eh)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid HOLYWISP_EDGE_HOST\"}\n", 1);
			return;
		}
		char cmd[512];
		snprintf(cmd, sizeof(cmd),
		         "ssh %s 'HOLYWISP_CHECK_TIMEOUT_S=60 /usr/local/bin/holywisp --check-config -c "
		         "/etc/holywisp/holywisp.conf && systemctl reload holywisp.service' 2>&1",
		         eh);
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":true}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_service_control") == 0) {
		char unit[128] = "abulxt-edge-wisp.service", action[32] = "status";
		if (!hw_ci_json_get_str(args_json, "service", unit, sizeof(unit)))
			(void)hw_ci_json_get_str(args_json, "unit", unit, sizeof(unit));
		(void)hw_ci_json_get_str(args_json, "action", action, sizeof(action));
		if (!is_safe_arg(unit) ||
		    (strcmp(action, "status") != 0 && strcmp(action, "start") != 0 && strcmp(action, "stop") != 0 &&
		     strcmp(action, "restart") != 0 && strcmp(action, "reload") != 0)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid unit or action\"}\n", 1);
			return;
		}
		int is_protected = strcmp(unit, "abulxt-edge-wisp.service") == 0 ||
		                   strcmp(unit, "abulxt-edge-wisp-green.service") == 0 ||
		                   strcmp(unit, "abulxt-edge-router.service") == 0 || strcmp(unit, "kr-server.service") == 0 ||
		                   strcmp(unit, "cloudflared-divide-edge.service") == 0 || strcmp(unit, "holywisp") == 0 ||
		                   strcmp(unit, "edge-router") == 0 || strcmp(unit, "kr-server") == 0;
		if (strcmp(action, "stop") == 0 && is_protected) {
			char msg[320];
			snprintf(msg, sizeof(msg),
			         "{\"ok\":false,\"error\":\"refused: stopping protected production service %s is blocked to "
			         "prevent downtime\"}\n",
			         unit);
			write_tool_text(out, id, msg, 1);
			return;
		}
		const char *eh = hw_ops_edge_host();
		if (!is_safe_arg(eh)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid HOLYWISP_EDGE_HOST\"}\n", 1);
			return;
		}
		char cmd[512];
		if (strcmp(action, "restart") == 0 &&
		    (strcmp(unit, "abulxt-edge-wisp.service") == 0 || strcmp(unit, "holywisp") == 0)) {
			snprintf(cmd, sizeof(cmd), "ssh %s '/usr/local/sbin/holywisp-zero-downtime-swap' 2>&1", eh);
		} else {
			snprintf(cmd, sizeof(cmd), "ssh %s 'systemctl %s %s' 2>&1", eh, action, unit);
		}
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":true}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_logs") == 0) {
		char unit[128] = "abulxt-edge-wisp.service", lines[16] = "50";
		if (!hw_ci_json_get_str(args_json, "service", unit, sizeof(unit)))
			(void)hw_ci_json_get_str(args_json, "unit", unit, sizeof(unit));
		if (!hw_ci_json_get_str(args_json, "lines", lines, sizeof(lines))) {
			const char *lp = strstr(args_json, "\"lines\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) {
					int n = atoi(lp + 1);
					if (n > 0) snprintf(lines, sizeof(lines), "%d", n);
				}
			}
		}
		if (!is_safe_arg(unit) || !is_safe_arg(lines)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid args\"}\n", 1);
			return;
		}
		const char *eh = hw_ops_edge_host();
		if (!is_safe_arg(eh)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid HOLYWISP_EDGE_HOST\"}\n", 1);
			return;
		}
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "ssh %s 'journalctl -u %s -n %s --no-pager' 2>&1", eh, unit, lines);
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_cf_status") == 0) {
		rc = run_cmd_capture("holywisp cf status --json", buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_filter_vendors") == 0) {
		rc = run_cmd_capture("curl -sS https://fracit.al/_holt/api/filter/vendors", buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_worktree_list") == 0) {
		rc = run_cmd_capture("git worktree list", buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_browse") == 0) {
		char reg[256] = "";
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		if (reg[0] && !is_safe_arg(reg)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid registry\"}\n", 1);
			return;
		}
		char cmd[512];
		if (reg[0])
			snprintf(cmd, sizeof(cmd), "HW_NPM_REGISTRY='%s' holywisp pm list --json 2>&1", reg);
		else
			snprintf(cmd, sizeof(cmd), "holywisp pm list --json 2>&1");
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_info") == 0) {
		char name[256] = "", ver[128] = "", reg[256] = "";
		(void)hw_ci_json_get_str(args_json, "name", name, sizeof(name));
		(void)hw_ci_json_get_str(args_json, "version", ver, sizeof(ver));
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		if (!is_safe_pkg_arg(name) || (ver[0] && !is_safe_arg(ver)) || (reg[0] && !is_safe_arg(reg))) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid package name\"}\n", 1);
			return;
		}
		char cmd[1024];
		size_t off = 0;
		if (reg[0]) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, "HW_NPM_REGISTRY='%s' ", reg);
		off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, "holywisp pm info '%s'", name);
		if (ver[0]) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --version '%s'", ver);
		snprintf(cmd + off, sizeof(cmd) - off, " --json 2>&1");
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_search") == 0) {
		char query[256] = "", reg[256] = "";
		(void)hw_ci_json_get_str(args_json, "query", query, sizeof(query));
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		if (!is_safe_pkg_arg(query) || (reg[0] && !is_safe_arg(reg))) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing or invalid query\"}\n", 1);
			return;
		}
		char cmd[768];
		if (reg[0])
			snprintf(cmd, sizeof(cmd), "HW_NPM_REGISTRY='%s' holywisp pm search '%s' --json 2>&1", reg, query);
		else
			snprintf(cmd, sizeof(cmd), "holywisp pm search '%s' --json 2>&1", query);
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_publish") == 0) {
		char dir[512] = ".", reg[256] = "", tag[64] = "", access[32] = "", otp[32] = "";
		(void)hw_ci_json_get_str(args_json, "dir", dir, sizeof(dir));
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		(void)hw_ci_json_get_str(args_json, "tag", tag, sizeof(tag));
		(void)hw_ci_json_get_str(args_json, "access", access, sizeof(access));
		(void)hw_ci_json_get_str(args_json, "otp", otp, sizeof(otp));
		int also_npmjs = (strstr(args_json, "\"alsoNpmjs\":true") != NULL ||
		                  strstr(args_json, "\"alsoNpmjs\": true") != NULL);
		int dry_run = (strstr(args_json, "\"dryRun\":true") != NULL || strstr(args_json, "\"dryRun\": true") != NULL);
		int nightly_true =
		    (strstr(args_json, "\"nightly\":true") != NULL || strstr(args_json, "\"nightly\": true") != NULL);
		int nightly_false =
		    (strstr(args_json, "\"nightly\":false") != NULL || strstr(args_json, "\"nightly\": false") != NULL);
		int nightly = nightly_true ? 1 : (nightly_false ? 0 : (tag[0] && strcmp(tag, "nightly") != 0 ? 0 : 1));
		if (!is_safe_arg(dir) || (reg[0] && !is_safe_arg(reg)) || (tag[0] && !is_safe_arg(tag)) ||
		    (access[0] && !is_safe_arg(access)) || (otp[0] && !is_safe_arg(otp))) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid publish argument\"}\n", 1);
			return;
		}
		char cmd[1536];
		size_t off = (size_t)snprintf(cmd, sizeof(cmd), "holywisp pm publish '%s' --json", dir);
		if (reg[0] && off + 64 < sizeof(cmd)) {
			if (strcmp(reg, "both") == 0)
				off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --both");
			else
				off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --registry '%s'", reg);
		}
		if (also_npmjs && strcmp(reg, "both") != 0 && off + 32 < sizeof(cmd))
			off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --both");
		if (tag[0] && off + 64 < sizeof(cmd)) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --tag '%s'", tag);
		if (nightly && off + 16 < sizeof(cmd)) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --nightly");
		if (access[0] && off + 48 < sizeof(cmd))
			off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --access '%s'", access);
		if (otp[0] && off + 48 < sizeof(cmd)) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --otp '%s'", otp);
		if (dry_run && off + 16 < sizeof(cmd)) off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, " --dry-run");
		snprintf(cmd + off, sizeof(cmd) - off, " 2>&1");
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_whoami") == 0) {
		char reg[256] = "";
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		if (reg[0] && !is_safe_arg(reg)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid registry\"}\n", 1);
			return;
		}
		char cmd[512];
		if (reg[0])
			snprintf(cmd, sizeof(cmd), "holywisp pm whoami --registry '%s' --json 2>&1", reg);
		else
			snprintf(cmd, sizeof(cmd), "holywisp pm whoami --json 2>&1");
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_npm_logout") == 0) {
		char reg[256] = "";
		(void)hw_ci_json_get_str(args_json, "registry", reg, sizeof(reg));
		if (reg[0] && !is_safe_arg(reg)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid registry\"}\n", 1);
			return;
		}
		char cmd[512];
		if (reg[0])
			snprintf(cmd, sizeof(cmd), "holywisp pm logout --registry '%s' 2>&1", reg);
		else
			snprintf(cmd, sizeof(cmd), "holywisp pm logout 2>&1");
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":true}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_ship") == 0) {
		char target[128] = "";
		(void)hw_ci_json_get_str(args_json, "target", target, sizeof(target));
		if (!target[0] || !is_safe_arg(target)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing target\"}\n", 1);
			return;
		}
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "holywisp ci trigger %s", target);
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":false}\n", rc != 0);
		return;
	}

	if (strcmp(tool_name, "hw_mdn_search") == 0 || strcmp(tool_name, "hw_mdn_doc") == 0 ||
	    strcmp(tool_name, "hw_mdn_compat") == 0 || strcmp(tool_name, "hw_mdn_interface") == 0) {
		hw_mdn_opts mopts;
		hw_mdn_opts_defaults(&mopts);
		if (strstr(args_json, "\"noCache\":true") != NULL || strstr(args_json, "\"noCache\": true") != NULL) {
			mopts.no_cache = 1;
		}
		char fmt[16] = "json";
		(void)hw_ci_json_get_str(args_json, "format", fmt, sizeof(fmt));
		int as_json = (strcmp(fmt, "text") != 0);
		char locale[32] = "en-US";
		(void)hw_ci_json_get_str(args_json, "locale", locale, sizeof(locale));

		hw_buf mout;
		hw_buf_init(&mout);
		char merr[512] = "";
		int mrc = -1;

		if (strcmp(tool_name, "hw_mdn_search") == 0) {
			char query[512] = "";
			(void)hw_ci_json_get_str(args_json, "query", query, sizeof(query));
			int limit = HW_MDN_DEFAULT_LIMIT;
			const char *lp = strstr(args_json, "\"limit\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) limit = atoi(lp + 1);
			}
			mrc = hw_mdn_search(&mopts, query, limit, locale, as_json, &mout, merr, sizeof(merr));
		} else if (strcmp(tool_name, "hw_mdn_doc") == 0) {
			char target[512] = "";
			if (!hw_ci_json_get_str(args_json, "target", target, sizeof(target))) {
				(void)hw_ci_json_get_str(args_json, "url", target, sizeof(target));
			}
			mrc = hw_mdn_doc(&mopts, target, locale, as_json, &mout, merr, sizeof(merr));
		} else if (strcmp(tool_name, "hw_mdn_compat") == 0) {
			char feature[256] = "";
			(void)hw_ci_json_get_str(args_json, "feature", feature, sizeof(feature));
			mrc = hw_mdn_compat(&mopts, feature, as_json, &mout, merr, sizeof(merr));
		} else {
			char api[256] = "";
			(void)hw_ci_json_get_str(args_json, "api", api, sizeof(api));
			mrc = hw_mdn_interface(&mopts, api, locale, as_json, &mout, merr, sizeof(merr));
		}

		if (mrc != 0) {
			char esc_err[1024];
			json_esc(merr[0] ? merr : "mdn lookup failed", esc_err, sizeof(esc_err));
			snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}\n", esc_err);
			write_tool_text(out, id, buf, 1);
		} else {
			write_tool_text(out, id, hw_buf_avail(&mout) > 0 ? (const char *)hw_buf_head(&mout) : "{}\n", 0);
		}
		hw_buf_free(&mout);
		return;
	}

	if (strcmp(tool_name, "hw_roblox_search") == 0 || strcmp(tool_name, "hw_roblox_class") == 0 ||
	    strcmp(tool_name, "hw_roblox_doc") == 0 || strcmp(tool_name, "hw_roblox_wiki") == 0 ||
	    strcmp(tool_name, "hw_roblox_enum") == 0) {
		hw_rbx_docs_opts ropts;
		hw_rbx_docs_opts_defaults(&ropts);
		if (strstr(args_json, "\"noCache\":true") != NULL || strstr(args_json, "\"noCache\": true") != NULL) {
			ropts.no_cache = 1;
		}
		char fmt[16] = "json";
		(void)hw_ci_json_get_str(args_json, "format", fmt, sizeof(fmt));
		int as_json = (strcmp(fmt, "text") != 0);

		hw_buf rout;
		hw_buf_init(&rout);
		char rerr[512] = "";
		int rrc = -1;

		if (strcmp(tool_name, "hw_roblox_search") == 0) {
			char query[512] = "";
			char source[32] = "all";
			(void)hw_ci_json_get_str(args_json, "query", query, sizeof(query));
			(void)hw_ci_json_get_str(args_json, "source", source, sizeof(source));
			int limit = HW_RBX_DOCS_DEFAULT_LIMIT;
			const char *lp = strstr(args_json, "\"limit\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) limit = atoi(lp + 1);
			}
			rrc = hw_rbx_docs_search(&ropts, query, source, limit, as_json, &rout, rerr, sizeof(rerr));
		} else if (strcmp(tool_name, "hw_roblox_class") == 0) {
			char cname[128] = "";
			if (!hw_ci_json_get_str(args_json, "className", cname, sizeof(cname))) {
				(void)hw_ci_json_get_str(args_json, "class", cname, sizeof(cname));
			}
			int inc_inh = (strstr(args_json, "\"includeInherited\":true") != NULL ||
			               strstr(args_json, "\"includeInherited\": true") != NULL);
			rrc = hw_rbx_docs_class(&ropts, cname, inc_inh, as_json, &rout, rerr, sizeof(rerr));
		} else if (strcmp(tool_name, "hw_roblox_doc") == 0) {
			char target[512] = "";
			if (!hw_ci_json_get_str(args_json, "target", target, sizeof(target))) {
				(void)hw_ci_json_get_str(args_json, "url", target, sizeof(target));
			}
			rrc = hw_rbx_docs_doc(&ropts, target, as_json, &rout, rerr, sizeof(rerr));
		} else if (strcmp(tool_name, "hw_roblox_wiki") == 0) {
			char topic[256] = "";
			(void)hw_ci_json_get_str(args_json, "topic", topic, sizeof(topic));
			int raw = (strstr(args_json, "\"raw\":true") != NULL || strstr(args_json, "\"raw\": true") != NULL);
			int limit = HW_RBX_DOCS_DEFAULT_LIMIT;
			const char *lp = strstr(args_json, "\"limit\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) limit = atoi(lp + 1);
			}
			rrc = hw_rbx_docs_wiki(&ropts, topic, raw, limit, as_json, &rout, rerr, sizeof(rerr));
		} else {
			char ename[128] = "";
			if (!hw_ci_json_get_str(args_json, "enumName", ename, sizeof(ename))) {
				(void)hw_ci_json_get_str(args_json, "enum", ename, sizeof(ename));
			}
			rrc = hw_rbx_docs_enum(&ropts, ename, as_json, &rout, rerr, sizeof(rerr));
		}

		if (rrc != 0) {
			char esc_err[1024];
			json_esc(rerr[0] ? rerr : "roblox docs lookup failed", esc_err, sizeof(esc_err));
			snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}\n", esc_err);
			write_tool_text(out, id, buf, 1);
		} else {
			write_tool_text(out, id, hw_buf_avail(&rout) > 0 ? (const char *)hw_buf_head(&rout) : "{}\n", 0);
		}
		hw_buf_free(&rout);
		return;
	}

	if (strcmp(tool_name, "node_doc_search") == 0 || strcmp(tool_name, "node_doc_get") == 0 ||
	    strcmp(tool_name, "node_doc_versions") == 0 || strcmp(tool_name, "node_doc_api_section") == 0 ||
	    strcmp(tool_name, "node_doc_diff") == 0) {
		hw_node_docs_opts nopts;
		hw_node_docs_opts_defaults(&nopts);
		if (strstr(args_json, "\"noCache\":true") != NULL || strstr(args_json, "\"noCache\": true") != NULL) {
			nopts.no_cache = 1;
		}
		char fmt[16] = "json";
		(void)hw_ci_json_get_str(args_json, "format", fmt, sizeof(fmt));
		int as_json = (strcmp(fmt, "text") != 0);

		hw_buf nout;
		hw_buf_init(&nout);
		char nerr[512] = "";
		int nrc = -1;

		if (strcmp(tool_name, "node_doc_search") == 0) {
			char query[512] = "";
			char version[64] = "";
			(void)hw_ci_json_get_str(args_json, "query", query, sizeof(query));
			(void)hw_ci_json_get_str(args_json, "version", version, sizeof(version));
			int limit = HW_NODE_DOCS_DEFAULT_LIMIT;
			const char *lp = strstr(args_json, "\"limit\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) limit = atoi(lp + 1);
			}
			int max_pages = HW_NODE_DOCS_DEFAULT_MAX_PAGES;
			const char *mp = strstr(args_json, "\"maxPages\"");
			if (mp) {
				mp = strchr(mp, ':');
				if (mp) max_pages = atoi(mp + 1);
			}
			nrc = hw_node_docs_search(&nopts, query, version[0] ? version : NULL, limit, max_pages, as_json, &nout,
			                          nerr, sizeof(nerr));
		} else if (strcmp(tool_name, "node_doc_get") == 0) {
			char version[64] = "";
			char path[512] = "";
			(void)hw_ci_json_get_str(args_json, "version", version, sizeof(version));
			(void)hw_ci_json_get_str(args_json, "path", path, sizeof(path));
			int max_chars = HW_NODE_DOCS_DEFAULT_MAX_CHARS;
			const char *mc = strstr(args_json, "\"maxChars\"");
			if (mc) {
				mc = strchr(mc, ':');
				if (mc) max_chars = atoi(mc + 1);
			}
			nrc = hw_node_docs_get(&nopts, version, path, max_chars, as_json, &nout, nerr, sizeof(nerr));
		} else if (strcmp(tool_name, "node_doc_versions") == 0) {
			int major = -1;
			const char *mp = strstr(args_json, "\"major\"");
			if (mp) {
				mp = strchr(mp, ':');
				if (mp) major = atoi(mp + 1);
			}
			int lts_only = (strstr(args_json, "\"ltsOnly\":true") != NULL ||
			                strstr(args_json, "\"ltsOnly\": true") != NULL);
			int limit = 30;
			const char *lp = strstr(args_json, "\"limit\"");
			if (lp) {
				lp = strchr(lp, ':');
				if (lp) limit = atoi(lp + 1);
			}
			nrc = hw_node_docs_versions(&nopts, major, lts_only, limit, as_json, &nout, nerr, sizeof(nerr));
		} else if (strcmp(tool_name, "node_doc_api_section") == 0) {
			char version[64] = "";
			char mod[128] = "";
			(void)hw_ci_json_get_str(args_json, "version", version, sizeof(version));
			(void)hw_ci_json_get_str(args_json, "module", mod, sizeof(mod));
			nrc = hw_node_docs_api_section(&nopts, version, mod, as_json, &nout, nerr, sizeof(nerr));
		} else {
			char ver_a[64] = "";
			char ver_b[64] = "";
			char path[512] = "";
			(void)hw_ci_json_get_str(args_json, "versionA", ver_a, sizeof(ver_a));
			(void)hw_ci_json_get_str(args_json, "versionB", ver_b, sizeof(ver_b));
			(void)hw_ci_json_get_str(args_json, "path", path, sizeof(path));
			nrc = hw_node_docs_diff(&nopts, ver_a, ver_b, path, as_json, &nout, nerr, sizeof(nerr));
		}

		if (nrc != 0) {
			char esc_err[1024];
			json_esc(nerr[0] ? nerr : "node-docs lookup failed", esc_err, sizeof(esc_err));
			snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}\n", esc_err);
			write_tool_text(out, id, buf, 1);
		} else {
			write_tool_text(out, id, hw_buf_avail(&nout) > 0 ? (const char *)hw_buf_head(&nout) : "{}\n", 0);
		}
		hw_buf_free(&nout);
		return;
	}

	{
		hw_buf oout;
		hw_buf_init(&oout);
		int oerr = 0;
		typedef int (*ops_exec_fn)(const char *, const char *, hw_buf *, int *);
		/* Shard 1, Shard 3, captcha, roblox_api, and roblox_studio modules: return -2 when not owned, 0 on success, -1
		 * on tool error. */
		static const ops_exec_fn ops_execs_s3[] = {
		    hw_ops_captcha_exec, hw_ops_cf_exec,  hw_ops_config_exec, hw_ops_deploy_exec,     hw_ops_env_exec,
		    hw_ops_filter_exec,  hw_ops_npm_exec, hw_ops_ops_exec,    hw_ops_roblox_api_exec, hw_ops_roblox_studio_exec,
		    hw_ops_service_exec,
		};
		for (size_t i = 0; i < sizeof(ops_execs_s3) / sizeof(ops_execs_s3[0]); i++) {
			hw_buf_clear(&oout);
			oerr = 0;
			int erc = ops_execs_s3[i](tool_name, args_json, &oout, &oerr);
			if (erc != -2) {
				if (hw_buf_avail(&oout) > 0)
					write_tool_text_len(out, id, (const char *)hw_buf_head(&oout), hw_buf_avail(&oout),
					                    oerr != 0 || erc != 0);
				else
					write_tool_text(out, id, "{}\n", oerr != 0 || erc != 0);
				hw_buf_free(&oout);
				return;
			}
		}

		/* Shard 2 modules: return 0 when not owned, 1 when handled (error flag in oerr). */
		static const ops_exec_fn ops_execs_s2[] = {
		    hw_ops_dev_exec,
		    hw_ops_libs_exec,
		    hw_ops_test_exec,
		    hw_ops_worktree_exec,
		};
		for (size_t i = 0; i < sizeof(ops_execs_s2) / sizeof(ops_execs_s2[0]); i++) {
			hw_buf_clear(&oout);
			oerr = 0;
			int erc = ops_execs_s2[i](tool_name, args_json, &oout, &oerr);
			if (erc != 0) {
				if (hw_buf_avail(&oout) > 0)
					write_tool_text_len(out, id, (const char *)hw_buf_head(&oout), hw_buf_avail(&oout), oerr != 0);
				else
					write_tool_text(out, id, "{}\n", oerr != 0);
				hw_buf_free(&oout);
				return;
			}
		}
		hw_buf_free(&oout);
	}

	write_tool_text(out, id, "{\"ok\":false,\"error\":\"unknown tool\"}\n", 1);
}

typedef struct {
	FILE *out;
	size_t count;
} tool_list_ctx;

static int emit_tool_schema_cb(const char *schema_json, void *ud) {
	tool_list_ctx *ctx = (tool_list_ctx *)ud;
	if (!ctx || !schema_json || !schema_json[0]) return -1;
	if (ctx->count > 0) fputc(',', ctx->out);
	fputs(schema_json, ctx->out);
	ctx->count++;
	return 0;
}

static void emit_named_tool_schema_cb(const char *name, const char *schema_json, hw_ops_cfg_tool_fn handler, void *ud) {
	(void)handler;
	tool_list_ctx *ctx = (tool_list_ctx *)ud;
	if (!ctx || !name || !name[0] || !schema_json || !schema_json[0]) return;
	if (ctx->count > 0) fputc(',', ctx->out);
	if (strstr(schema_json, "\"name\"") != NULL) {
		fputs(schema_json, ctx->out);
	} else {
		fprintf(ctx->out, "{\"name\":\"%s\",\"inputSchema\":%s}", name, schema_json);
	}
	ctx->count++;
}

int hw_mcp_handle_line(const char *line, FILE *out) {
	if (!line || !line[0] || !out) return 0;
	char method[128] = "";
	if (!hw_ci_json_get_str(line, "method", method, sizeof(method))) return 0;
	char id[128] = "";
	int has_id = extract_id(line, id, sizeof(id));

	if (strcmp(method, "initialize") == 0) {
		if (!has_id) return 0;
		fprintf(
		    out,
		    "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"2024-11-05\","
		    "\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"holywisp-mcp\",\"version\":\"2.0.0-c11\"}}}\n",
		    id);
		fflush(out);
		return 0;
	}
	if (strcmp(method, "notifications/initialized") == 0) return 0;
	if (strcmp(method, "ping") == 0) {
		if (has_id) {
			fprintf(out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{}}\n", id);
			fflush(out);
		}
		return 0;
	}
	if (strcmp(method, "tools/list") == 0) {
		if (!has_id) return 0;
		tool_list_ctx tlctx = {out, 0};
		fprintf(out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":[", id);
		for (size_t i = 0; i < sizeof(TOOLS_LIST_ITEMS) / sizeof(TOOLS_LIST_ITEMS[0]); i++) {
			(void)emit_tool_schema_cb(TOOLS_LIST_ITEMS[i], &tlctx);
		}
		(void)hw_ops_captcha_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_cf_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_env_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_filter_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_npm_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_ops_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_roblox_api_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_roblox_studio_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_dev_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_libs_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_test_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_worktree_register(emit_tool_schema_cb, &tlctx);
		(void)hw_ops_config_register(emit_named_tool_schema_cb, &tlctx);
		(void)hw_ops_deploy_register(emit_named_tool_schema_cb, &tlctx);
		(void)hw_ops_service_register(emit_named_tool_schema_cb, &tlctx);
		fputs("]}}\n", out);
		fflush(out);
		return 0;
	}
	if (strcmp(method, "tools/call") == 0) {
		if (!has_id) return 0;
		const char *params = strstr(line, "\"params\"");
		char tool_name[128] = "";
		if (!params || !hw_ci_json_get_str(params, "name", tool_name, sizeof(tool_name))) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"missing tool name\"}\n", 1);
			return 0;
		}
		const char *args = strstr(params, "\"arguments\"");
		if (args) {
			args = strchr(args + 11, ':');
			if (args) {
				args++;
				while (*args == ' ' || *args == '\t' || *args == '\r' || *args == '\n') args++;
			}
		}
		exec_tool(out, id, tool_name, (args && *args == '{') ? args : "{}");
		return 0;
	}
	if (has_id) {
		fprintf(out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"method not found\"}}\n",
		        id);
		fflush(out);
	}
	return 0;
}

int hw_mcp_run_stdio(FILE *in, FILE *out) {
	if (!in || !out) return 1;
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, in) > 0) {
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
		if (len > 0) (void)hw_mcp_handle_line(line, out);
	}
	free(line);
	return 0;
}
