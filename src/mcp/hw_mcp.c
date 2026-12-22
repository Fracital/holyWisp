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

#include "hw_ci.h"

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

static const char *TOOLS_LIST_JSON =
    "{\"tools\":["
    "{\"name\":\"hw_ci\",\"description\":\"Native C11 holywisp ci (status, repos, targets, runs, latest, watch, logs, trigger, hooks).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"repo\":{\"type\":\"string\"},\"branch\":{\"type\":\"string\"},\"steps\":{\"type\":\"string\"},\"runId\":{\"type\":\"string\"},\"timeout\":{\"type\":\"string\"},\"dryRun\":{\"type\":\"boolean\"}}}},"
    "{\"name\":\"hw_verify\",\"description\":\"Native C11 local verify gate (format, lint, prose, typecheck, build, test) preferring estrogen when installed.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"steps\":{\"type\":\"string\"},\"dryRun\":{\"type\":\"boolean\"}},\"required\":[\"target\"]}},"
    "{\"name\":\"hw_ship\",\"description\":\"Native C11 ship gate: hw_verify -> deploy -> edge reload -> health check.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"mode\":{\"type\":\"string\"},\"dryRun\":{\"type\":\"boolean\"}},\"required\":[\"target\"]}},"
    "{\"name\":\"hw_list\",\"description\":\"List local and edge holyWisp services.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_stats\",\"description\":\"Fetch live wisp.baby / edge telemetry stats.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_edge_status\",\"description\":\"Inspect edge systemd status and health.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_edge_reload\",\"description\":\"Validate /etc/holywisp/holywisp.conf and reload abulxt-edge-wisp.service.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_service_control\",\"description\":\"Control an edge systemd unit (status/start/stop/restart/reload).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"unit\":{\"type\":\"string\"},\"action\":{\"type\":\"string\"}},\"required\":[\"unit\",\"action\"]}},"
    "{\"name\":\"hw_logs\",\"description\":\"Tail journalctl logs on edge for a unit.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"unit\":{\"type\":\"string\"},\"lines\":{\"type\":\"string\"}}}},"
    "{\"name\":\"hw_config_test\",\"description\":\"Validate /etc/holywisp/holywisp.conf on edge.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_cf_status\",\"description\":\"Check Cloudflare API credentials and zones via native holywisp cf.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_cf_dns\",\"description\":\"List or upsert Cloudflare DNS records.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}}}},"
    "{\"name\":\"hw_filter_check\",\"description\":\"Check URL against Holt 43-vendor filter API.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
    "{\"name\":\"hw_filter_vendors\",\"description\":\"List Holt filter vendors.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"hw_worktree_list\",\"description\":\"List git worktrees on devbox.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
    "]}";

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
		} else if (strcmp(action, "latest") == 0 && is_safe_arg(repo) && repo[0]) {
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci latest %s", repo);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "watch") == 0 && is_safe_arg(run_id) && run_id[0]) {
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci watch %s", run_id);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "logs") == 0 && is_safe_arg(run_id) && run_id[0]) {
			char cmd[256];
			snprintf(cmd, sizeof(cmd), "holywisp ci logs %s", run_id);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else if (strcmp(action, "trigger") == 0 && is_safe_arg(repo) && repo[0]) {
			char cmd[512];
			snprintf(cmd, sizeof(cmd), "holywisp ci trigger %s", repo);
			rc = run_cmd_capture(cmd, buf, sizeof(buf));
		} else {
			rc = run_cmd_capture("holywisp ci status", buf, sizeof(buf));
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
		char cmd[512];
		if (strcmp(r->slug, "holywisp") == 0) {
			snprintf(
			    cmd, sizeof(cmd),
			    "cd %s && make check-format && cmake --build build/release && ctest --test-dir build/release --output-on-failure",
			    r->repo_path);
		} else {
			snprintf(cmd, sizeof(cmd), "cd %s && npm run lint && npm run check && npm run build && npm test",
			         r->repo_path);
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
		if (!is_safe_arg(unit) || !is_safe_arg(action)) {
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
		fprintf(out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}\n", id, TOOLS_LIST_JSON);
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
