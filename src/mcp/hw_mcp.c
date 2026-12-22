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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

static void json_esc(const char *src, char *dst, size_t cap) {
	if (!cap) return;
	size_t o = 0;
	for (const char *p = src ? src : ""; *p && o + 6 < cap; p++) {
		unsigned char c = (unsigned char)*p;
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

static void write_tool_text(FILE *out, const char *id, const char *text, int is_error) {
	char *esc = malloc(strlen(text) * 2 + 16);
	if (!esc) return;
	json_esc(text, esc, strlen(text) * 2 + 16);
	fprintf(
	    out,
	    "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"%s\"}],\"isError\":%s}}\n",
	    id, esc, is_error ? "true" : "false");
	fflush(out);
	free(esc);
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
static const char *const TOOLS_LIST_ITEMS[] =
    {
        "{\"name\":\"hw_ci\",\"description\":\"Native C11 holywisp ci (status, repos, targets, runs, latest, watch, logs, trigger).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"repo\":{\"type\":\"string\"},\"runId\":{\"type\":\"string\"}}}}",
        "{\"name\":\"hw_verify\",\"description\":\"Native C11 local verify gate using .holywisp-ci.json commands for known repos.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"steps\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
        "{\"name\":\"hw_ship\",\"description\":\"Trigger holywisp ci for target (does not run local verify, deploy, or reload directly).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
        "{\"name\":\"hw_list\",\"description\":\"List local and edge holyWisp services.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_stats\",\"description\":\"Fetch live wisp.baby / edge telemetry stats.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_edge_status\",\"description\":\"Inspect edge systemd status and health.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_edge_reload\",\"description\":\"Validate /etc/holywisp/holywisp.conf and reload abulxt-edge-wisp.service.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_service_control\",\"description\":\"Control an edge systemd unit (status/start/stop/restart/reload).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"unit\":{\"type\":\"string\"},\"action\":{\"type\":\"string\"}},\"required\":[\"unit\",\"action\"]}}",
        "{\"name\":\"hw_logs\",\"description\":\"Tail journalctl logs on edge for a unit.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"unit\":{\"type\":\"string\"},\"lines\":{\"type\":\"string\"}}}}",
        "{\"name\":\"hw_config_test\",\"description\":\"Validate /etc/holywisp/holywisp.conf on edge.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_cf_status\",\"description\":\"Check Cloudflare API credentials and zones via native holywisp cf.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_filter_vendors\",\"description\":\"List Holt filter vendors.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_worktree_list\",\"description\":\"List git worktrees on devbox.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",
        "{\"name\":\"hw_npm_browse\",\"description\":\"Browse the holyWisp npm registry catalog (default https://pm.eli.gift) via native holywisp pm list.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\"}}}}",
        "{\"name\":\"hw_npm_info\",\"description\":\"Fetch package metadata, integrity, and tarball info via native holywisp pm info.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"version\":{\"type\":\"string\"},\"registry\":{\"type\":\"string\"}},\"required\":[\"name\"]}}",
        "{\"name\":\"hw_npm_search\",\"description\":\"Search packages in the holyWisp npm registry via native holywisp pm search.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"registry\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
        "{\"name\":\"hw_npm_publish\",\"description\":\"Pack and publish a package directory to pm.eli.gift and/or registry.npmjs.org via native holywisp pm publish.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dir\":{\"type\":\"string\"},\"registry\":{\"type\":\"string\"},\"alsoNpmjs\":{\"type\":\"boolean\"},\"tag\":{\"type\":\"string\"},\"access\":{\"type\":\"string\"},\"otp\":{\"type\":\"string\"},\"dryRun\":{\"type\":\"boolean\"}}}}",
        "{\"name\":\"hw_npm_whoami\",\"description\":\"Check authenticated npm username and ~/.npmrc credential resolution via native holywisp pm whoami.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\"}}}}",
        "{\"name\":\"hw_npm_logout\",\"description\":\"Revoke stored bearer token and remove scoped auth lines from ~/.npmrc via native holywisp pm logout.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\"}}}}",
        "{\"name\":\"hw_mdn_search\",\"description\":\"Search MDN Web Docs entries via developer.mozilla.org with local disk cache.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
        "{\"name\":\"hw_mdn_doc\",\"description\":\"Fetch and summarize an MDN Web Docs page (title, syntax, description, properties, methods, examples, compat).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
        "{\"name\":\"hw_mdn_compat\",\"description\":\"Lookup Browser Compatibility Data (BCD) for a Web API, feature, or member without fetching monolithic data.json.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"feature\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"feature\"]}}",
        "{\"name\":\"hw_mdn_interface\",\"description\":\"Overview of a Web API interface on MDN (inheritance, constructors, properties, methods, events, compat).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"api\":{\"type\":\"string\"},\"locale\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"api\"]}}",
        "{\"name\":\"hw_roblox_search\",\"description\":\"Search Roblox Creator Documentation (create.roblox.com/docs) and the Community Wiki (roblox.fandom.com) with source filter and local disk cache.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"source\":{\"type\":\"string\",\"enum\":[\"all\",\"creator\",\"wiki\"]},\"limit\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
        "{\"name\":\"hw_roblox_class\",\"description\":\"Look up a Roblox Engine class or datatype reference (inheritance chain, properties, methods, events, callbacks, security, serialization, tags, deprecation notes).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"className\":{\"type\":\"string\"},\"includeInherited\":{\"type\":\"boolean\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"className\"]}}",
        "{\"name\":\"hw_roblox_doc\",\"description\":\"Fetch and summarize a Roblox Creator Documentation page (title, summary, headings, body content) by URL or slug.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"target\"]}}",
        "{\"name\":\"hw_roblox_wiki\",\"description\":\"Search and read a Roblox Community Wiki article on roblox.fandom.com (title, summary, categories, plain text, optional raw wikitext).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"topic\":{\"type\":\"string\"},\"raw\":{\"type\":\"boolean\"},\"limit\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"topic\"]}}",
        "{\"name\":\"hw_roblox_enum\",\"description\":\"Look up a Roblox Engine enum and its values (names, numeric values, tags, descriptions) from pinned API-Dump.json and Creator Docs.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"enumName\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"enumName\"]}}",
        "{\"name\":\"node_doc_search\",\"description\":\"Full-text search across official Node.js documentation with per-version SHA-256 disk cache. Optionally pin to a version (e.g. v20, v18.20.4, latest, lts/*).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"},\"version\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\"},\"maxPages\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"query\"]}}",
        "{\"name\":\"node_doc_get\",\"description\":\"Fetch and extract a specific Node.js documentation page (e.g. api/fs.html, api/vm.html) for a resolved Node.js version with local disk cache.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"version\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"maxChars\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"version\",\"path\"]}}",
        "{\"name\":\"node_doc_versions\",\"description\":\"List official Node.js versions from nodejs.org/dist/index.json and locally cached doc versions.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"major\":{\"type\":\"integer\"},\"ltsOnly\":{\"type\":\"boolean\"},\"limit\":{\"type\":\"integer\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}}}}",
        "{\"name\":\"node_doc_api_section\",\"description\":\"Structured summary of one Node.js module API surface (classes, methods, properties, events, stability) for a given version.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"version\":{\"type\":\"string\"},\"module\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"version\",\"module\"]}}",
        "{\"name\":\"node_doc_diff\",\"description\":\"Compare what changed between two Node.js versions for a module or documentation page (added/removed classes, methods, properties, events, deprecations).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"versionA\":{\"type\":\"string\"},\"versionB\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"noCache\":{\"type\":\"boolean\"},\"format\":{\"type\":\"string\"}},\"required\":[\"versionA\",\"versionB\",\"path\"]}}",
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
			snprintf(
			    cmd, sizeof(cmd),
			    "cd %s && make check-format && cmake --build build/release && ctest --test-dir build/release --output-on-failure",
			    r->repo_path);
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
		const char *cmd =
		    strcmp(tool_name, "hw_config_test") == 0
		        ? "ssh edge 'holywisp -t /etc/holywisp/holywisp.conf' 2>&1"
		        : "ssh edge 'systemctl show abulxt-edge-wisp.service -p ActiveState -p MainPID -p NRestarts --no-pager' 2>&1";
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf, rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_edge_reload") == 0) {
		rc = run_cmd_capture(
		    "ssh edge 'holywisp -t /etc/holywisp/holywisp.conf && systemctl reload abulxt-edge-wisp.service' 2>&1", buf,
		    sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":true}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_service_control") == 0) {
		char unit[128] = "abulxt-edge-wisp.service", action[32] = "status";
		(void)hw_ci_json_get_str(args_json, "unit", unit, sizeof(unit));
		(void)hw_ci_json_get_str(args_json, "action", action, sizeof(action));
		if (!is_safe_arg(unit) ||
		    (strcmp(action, "status") != 0 && strcmp(action, "start") != 0 && strcmp(action, "stop") != 0 &&
		     strcmp(action, "restart") != 0 && strcmp(action, "reload") != 0)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid unit or action\"}\n", 1);
			return;
		}
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "ssh edge 'systemctl %s %s' 2>&1", action, unit);
		rc = run_cmd_capture(cmd, buf, sizeof(buf));
		write_tool_text(out, id, buf[0] ? buf : "{\"ok\":true}\n", rc != 0);
		return;
	}
	if (strcmp(tool_name, "hw_logs") == 0) {
		char unit[128] = "abulxt-edge-wisp.service", lines[16] = "50";
		(void)hw_ci_json_get_str(args_json, "unit", unit, sizeof(unit));
		(void)hw_ci_json_get_str(args_json, "lines", lines, sizeof(lines));
		if (!is_safe_arg(unit) || !is_safe_arg(lines)) {
			write_tool_text(out, id, "{\"ok\":false,\"error\":\"invalid args\"}\n", 1);
			return;
		}
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "ssh edge 'journalctl -u %s -n %s --no-pager' 2>&1", unit, lines);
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

	write_tool_text(out, id, "{\"ok\":false,\"error\":\"unknown tool\"}\n", 1);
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
		fprintf(out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":[", id);
		for (size_t i = 0; i < sizeof(TOOLS_LIST_ITEMS) / sizeof(TOOLS_LIST_ITEMS[0]); i++) {
			if (i > 0) fputc(',', out);
			fputs(TOOLS_LIST_ITEMS[i], out);
		}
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
		exec_tool(out, id, tool_name, args ? args : "{}");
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
