/*
 * src/mcp/hw_ops_cf.c - Pure C11 implementation of hw_cf_cutover, hw_cf_deploy,
 * hw_cf_dns, hw_cf_pages, and hw_cf_sync_creds MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_cf.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

extern int hw_hnpm_cf_cli(int argc, char **argv);

#define HW_CF_DEFAULT_EDGE_IP "91.199.82.174"

// ---- Minimal JSON helpers --------------------------------------------------------------------

static void buf_puts(hw_buf *b, const char *s) {
	if (s) (void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
		(void)hw_buf_append(b, tmp, len);
	}
}

static void buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	(void)hw_buf_append(b, "\"", 1);
	const char *p = s ? s : "";
	while (*p) {
		const char *run = p;
		while (*p) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = (unsigned char)*p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\n') {
			(void)hw_buf_append(b, "\\n", 2);
		} else if (c == '\r') {
			(void)hw_buf_append(b, "\\r", 2);
		} else if (c == '\t') {
			(void)hw_buf_append(b, "\\t", 2);
		} else {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			(void)hw_buf_append(b, uesc, 6);
		}
	}
	(void)hw_buf_append(b, "\"", 1);
}

static const char *j_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *j_find_key(const char *json, const char *key) {
	if (!json || !key) return NULL;
	size_t klen = strlen(key);
	if (klen + 3 > 128) return NULL;
	char needle[128];
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[klen + 1] = '"';
	needle[klen + 2] = '\0';
	size_t n = klen + 2;
	const char *p = json;
	while ((p = strstr(p, needle)) != NULL) {
		const char *after = j_ws(p + n);
		if (*after == ':') return j_ws(after + 1);
		p += n;
	}
	return NULL;
}

static int j_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = j_find_key(json, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		if (*v == '\\' && v[1]) {
			v++;
			if (*v == 'n')
				out[o++] = '\n';
			else if (*v == 'r')
				out[o++] = '\r';
			else if (*v == 't')
				out[o++] = '\t';
			else
				out[o++] = *v;
			v++;
		} else {
			out[o++] = *v++;
		}
	}
	out[o] = '\0';
	return 1;
}

static int j_has_key(const char *json, const char *key) {
	return j_find_key(json, key) != NULL;
}

static int j_get_bool(const char *json, const char *key, int def_val) {
	const char *v = j_find_key(json, key);
	if (!v) return def_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return def_val;
}

static long j_get_long(const char *json, const char *key, long def_val) {
	const char *v = j_find_key(json, key);
	if (!v) return def_val;
	if ((*v >= '0' && *v <= '9') || *v == '-') return strtol(v, NULL, 10);
	return def_val;
}

static long cf_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

// Execute hw_hnpm_cf_cli in a forked child and capture combined stdout into `out`.
// Isolates stdout so concurrent callers never corrupt the MCP JSON-RPC stream.
static int run_cf_cli_captured(int argc, char **argv, hw_buf *out, int *is_error) {
	long t0 = cf_now_ms();
	int pfd[2];
	if (pipe(pfd) != 0) {
		buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"error\":\"pipe failed\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"error\":\"fork failed\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	if (pid == 0) {
		close(pfd[0]);
		if (dup2(pfd[1], STDOUT_FILENO) < 0) _exit(127);
		if (dup2(pfd[1], STDERR_FILENO) < 0) _exit(127);
		close(pfd[1]);
		int rc = hw_hnpm_cf_cli(argc, argv);
		fflush(stdout);
		fflush(stderr);
		_exit(rc == 0 ? 0 : 1);
	}
	close(pfd[1]);

	hw_buf raw;
	hw_buf_init(&raw);
	char chunk[4096];
	for (;;) {
		ssize_t n = read(pfd[0], chunk, sizeof(chunk));
		if (n > 0) {
			(void)hw_buf_append(&raw, chunk, (size_t)n);
		} else if (n == 0) {
			break;
		} else if (errno != EINTR) {
			break;
		}
	}
	close(pfd[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	int exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	long dur_ms = cf_now_ms() - t0;
	if (dur_ms < 0) dur_ms = 0;

	(void)hw_buf_append_u8(&raw, '\0');
	const char *text = (const char *)hw_buf_head(&raw);
	const char *last_obj = NULL;
	if (text) {
		for (const char *p = text; *p; p++) {
			if (*p == '{' && (p == text || p[-1] == '\n')) last_obj = p;
		}
		if (!last_obj) last_obj = strchr(text, '{');
	}
	if (last_obj) {
		// Copy trailing JSON object and splice durationMs before final closing brace.
		size_t len = strlen(last_obj);
		while (len > 0 && isspace((unsigned char)last_obj[len - 1])) len--;
		if (len > 1 && last_obj[len - 1] == '}') {
			(void)hw_buf_append(out, last_obj, len - 1);
			buf_printf(out, ",\"durationMs\":%ld}\n", dur_ms);
		} else {
			(void)hw_buf_append(out, last_obj, len);
			buf_puts(out, "\n");
		}
		(void)hw_buf_append_u8(out, '\0');
		hw_buf_free(&raw);
		int ok = (exit_code == 0);
		if (is_error) *is_error = ok ? 0 : 1;
		return ok ? 0 : -1;
	}

	buf_puts(out, exit_code == 0 ? "{\"ok\":true" : "{\"ok\":false");
	buf_printf(out, ",\"engine\":\"c11\",\"durationMs\":%ld,\"error\":", dur_ms);
	buf_json_str(out, text ? text : "");
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&raw);
	if (is_error) *is_error = (exit_code == 0) ? 0 : 1;
	return exit_code == 0 ? 0 : -1;
}

// ---- Tool handlers ---------------------------------------------------------------------------

int hw_ops_cf_pages(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char dir[1024] = "", project[256] = "", domain[256] = "", account[128] = "", branch[128] = "";
	(void)j_get_str(args_json, "dir", dir, sizeof(dir));
	(void)j_get_str(args_json, "project", project, sizeof(project));
	if (!dir[0] || !project[0]) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_pages requires 'dir' and 'project'\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	(void)j_get_str(args_json, "domain", domain, sizeof(domain));
	(void)j_get_str(args_json, "accountId", account, sizeof(account));
	(void)j_get_str(args_json, "branch", branch, sizeof(branch));
	int dry_run = j_get_bool(args_json, "dryRun", 0);

	char *argv[16];
	int argc = 0;
	char a_cf[] = "cf";
	char a_pages[] = "pages";
	char a_proj[] = "--project";
	char a_dom[] = "--domain";
	char a_acc[] = "--account";
	char a_br[] = "--branch";
	char a_dry[] = "--dry-run";
	argv[argc++] = a_cf;
	argv[argc++] = a_pages;
	argv[argc++] = dir;
	argv[argc++] = a_proj;
	argv[argc++] = project;
	if (domain[0]) {
		argv[argc++] = a_dom;
		argv[argc++] = domain;
	}
	if (account[0]) {
		argv[argc++] = a_acc;
		argv[argc++] = account;
	}
	if (branch[0]) {
		argv[argc++] = a_br;
		argv[argc++] = branch;
	}
	if (dry_run) argv[argc++] = a_dry;
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

static int cf_is_safe_slug(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '-' && c != '_' && c != '.') return 0;
	}
	return 1;
}

int hw_ops_cf_pages_list(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char account[128] = "";
	(void)j_get_str(args_json, "accountId", account, sizeof(account));
	if (account[0] && !cf_is_safe_slug(account)) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_pages_list invalid 'accountId'\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	char *argv[8];
	int argc = 0;
	char a_cf[] = "cf";
	char a_op[] = "pages-list";
	char a_acc[] = "--account";
	argv[argc++] = a_cf;
	argv[argc++] = a_op;
	if (account[0]) {
		argv[argc++] = a_acc;
		argv[argc++] = account;
	}
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

int hw_ops_cf_deployment_status(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char project[256] = "", dep_id[128] = "", account[128] = "";
	(void)j_get_str(args_json, "project", project, sizeof(project));
	if (!project[0]) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_deployment_status requires 'project'\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	(void)j_get_str(args_json, "deploymentId", dep_id, sizeof(dep_id));
	if (!dep_id[0]) (void)j_get_str(args_json, "id", dep_id, sizeof(dep_id));
	(void)j_get_str(args_json, "accountId", account, sizeof(account));
	if (!cf_is_safe_slug(project) || (dep_id[0] && !cf_is_safe_slug(dep_id)) ||
	    (account[0] && !cf_is_safe_slug(account))) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_deployment_status invalid argument\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	char *argv[10];
	int argc = 0;
	char a_cf[] = "cf";
	char a_op[] = "deployment-status";
	char a_proj[] = "--project";
	char a_id[] = "--id";
	char a_acc[] = "--account";
	argv[argc++] = a_cf;
	argv[argc++] = a_op;
	argv[argc++] = a_proj;
	argv[argc++] = project;
	if (dep_id[0]) {
		argv[argc++] = a_id;
		argv[argc++] = dep_id;
	}
	if (account[0]) {
		argv[argc++] = a_acc;
		argv[argc++] = account;
	}
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

int hw_ops_cf_dns(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char action[32] = "list";
	char zone[128] = "", name[512] = "", type[32] = "", content[512] = "", ttl_buf[32] = "";
	(void)j_get_str(args_json, "action", action, sizeof(action));
	if (!action[0]) snprintf(action, sizeof(action), "list");
	if (strcmp(action, "zones") != 0 && strcmp(action, "list") != 0 && strcmp(action, "tunnels") != 0 &&
	    strcmp(action, "upsert") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_dns action must be zones, list, tunnels, or upsert\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	(void)j_get_str(args_json, "zoneId", zone, sizeof(zone));
	(void)j_get_str(args_json, "name", name, sizeof(name));
	(void)j_get_str(args_json, "type", type, sizeof(type));
	(void)j_get_str(args_json, "content", content, sizeof(content));
	int proxied = j_get_bool(args_json, "proxied", 1);
	int has_ttl = j_has_key(args_json, "ttl");
	long ttl = j_get_long(args_json, "ttl", 1);

	if (strcmp(action, "upsert") == 0 && (!name[0] || !content[0])) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_dns upsert requires 'name' and 'content'\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	char *argv[20];
	int argc = 0;
	char a_cf[] = "cf";
	char a_dns[] = "dns";
	char a_zone[] = "--zone";
	char a_name[] = "--name";
	char a_type[] = "--type";
	char a_content[] = "--content";
	char a_noproxy[] = "--no-proxy";
	char a_ttl[] = "--ttl";
	argv[argc++] = a_cf;
	argv[argc++] = a_dns;
	argv[argc++] = action;
	if (strcmp(action, "upsert") == 0) {
		argv[argc++] = a_name;
		argv[argc++] = name;
		argv[argc++] = a_content;
		argv[argc++] = content;
		if (type[0]) {
			argv[argc++] = a_type;
			argv[argc++] = type;
		}
		if (!proxied) argv[argc++] = a_noproxy;
		if (has_ttl) {
			snprintf(ttl_buf, sizeof(ttl_buf), "%ld", ttl);
			argv[argc++] = a_ttl;
			argv[argc++] = ttl_buf;
		}
		if (zone[0]) {
			argv[argc++] = a_zone;
			argv[argc++] = zone;
		}
	} else if (strcmp(action, "list") == 0) {
		if (zone[0]) {
			argv[argc++] = a_zone;
			argv[argc++] = zone;
		}
		if (name[0]) {
			argv[argc++] = a_name;
			argv[argc++] = name;
		}
		if (type[0]) {
			argv[argc++] = a_type;
			argv[argc++] = type;
		}
	}
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

int hw_ops_cf_cutover(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char hostname[512] = "", edge_ip[64] = HW_CF_DEFAULT_EDGE_IP;
	(void)j_get_str(args_json, "hostname", hostname, sizeof(hostname));
	if (!hostname[0]) {
		buf_puts(out, "{\"ok\":false,\"error\":\"hw_cf_cutover requires 'hostname'\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	(void)j_get_str(args_json, "edgeIp", edge_ip, sizeof(edge_ip));
	if (!edge_ip[0]) snprintf(edge_ip, sizeof(edge_ip), "%s", HW_CF_DEFAULT_EDGE_IP);
	int proxied = j_get_bool(args_json, "proxied", 1);
	int dry_run = j_get_bool(args_json, "dryRun", 0);

	char *argv[12];
	int argc = 0;
	char a_cf[] = "cf";
	char a_cut[] = "cutover";
	char a_ip[] = "--edge-ip";
	char a_noproxy[] = "--no-proxy";
	char a_dry[] = "--dry-run";
	argv[argc++] = a_cf;
	argv[argc++] = a_cut;
	argv[argc++] = hostname;
	argv[argc++] = a_ip;
	argv[argc++] = edge_ip;
	if (!proxied) argv[argc++] = a_noproxy;
	if (dry_run) argv[argc++] = a_dry;
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

int hw_ops_cf_sync_creds(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	char host[256] = "frvr";
	(void)j_get_str(args_json, "host", host, sizeof(host));
	if (!host[0]) snprintf(host, sizeof(host), "frvr");
	int dry_run = j_get_bool(args_json, "dryRun", 0);

	char *argv[8];
	int argc = 0;
	char a_cf[] = "cf";
	char a_sync[] = "sync-creds";
	char a_host[] = "--host";
	char a_dry[] = "--dry-run";
	argv[argc++] = a_cf;
	argv[argc++] = a_sync;
	argv[argc++] = a_host;
	argv[argc++] = host;
	if (dry_run) argv[argc++] = a_dry;
	argv[argc] = NULL;
	return run_cf_cli_captured(argc, argv, out, is_error);
}

static void toml_trim_quotes(char *s) {
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, len - start + 1);
	len = strlen(s);
	if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') || (s[0] == '\'' && s[len - 1] == '\''))) {
		memmove(s, s + 1, len - 2);
		s[len - 2] = '\0';
	}
}

static void copy_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	size_t len = src ? strlen(src) : 0;
	if (len >= cap) len = cap - 1;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
}

static void extract_quoted_field(const char *line, const char *field, char *out, size_t cap) {
	if (!line || !field || !out || cap == 0) return;
	out[0] = '\0';
	const char *p = strstr(line, field);
	if (!p) return;
	p += strlen(field);
	while (*p && isspace((unsigned char)*p)) p++;
	if (*p != '=') return;
	p++;
	while (*p && isspace((unsigned char)*p)) p++;
	if (*p != '"' && *p != '\'') return;
	char q = *p++;
	size_t n = 0;
	while (*p && *p != q && n + 1 < cap) out[n++] = *p++;
	out[n] = '\0';
}

int hw_ops_cf_deploy(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	char cfg_path[1024] = "", dir[1024] = "", account_id[128] = "";
	(void)j_get_str(args_json, "configPath", cfg_path, sizeof(cfg_path));
	(void)j_get_str(args_json, "dir", dir, sizeof(dir));
	(void)j_get_str(args_json, "accountId", account_id, sizeof(account_id));
	int dry_run = j_get_bool(args_json, "dryRun", 0);

	if (!cfg_path[0]) {
		if (dir[0]) {
			snprintf(cfg_path, sizeof(cfg_path), "%.1000s/wrangler.toml", dir);
		} else {
			/* Resolve default wrangler.toml independent of caller cwd (e.g. ctest inside build/<dir>). */
			static const char *const rel = "edge/pm-cdn/wrangler.toml";
			const char *env_root = getenv("HOLYWISP_REPO_ROOT");
			char cand[1024] = "";
			if (env_root && env_root[0]) {
				snprintf(cand, sizeof(cand), "%.980s/%s", env_root, rel);
				if (access(cand, R_OK) == 0) copy_trunc(cfg_path, sizeof(cfg_path), cand);
			}
			if (!cfg_path[0] && access(rel, R_OK) == 0) {
				copy_trunc(cfg_path, sizeof(cfg_path), rel);
			}
			if (!cfg_path[0]) {
				char base[PATH_MAX] = "";
				ssize_t elen = readlink("/proc/self/exe", base, sizeof(base) - 1);
				if (elen > 0) {
					base[elen] = '\0';
				} else if (!getcwd(base, sizeof(base))) {
					base[0] = '\0';
				}
				while (base[0]) {
					char *sl = strrchr(base, '/');
					if (!sl) break;
					*sl = '\0';
					if (!base[0]) break;
					if (strlen(base) + 1 + strlen(rel) < 900) {
						snprintf(cand, sizeof(cand), "%.900s/%s", base, rel);
						if (access(cand, R_OK) == 0) {
							copy_trunc(cfg_path, sizeof(cfg_path), cand);
							break;
						}
					}
				}
			}
#ifdef HW_CMAKE_SOURCE_DIR
			if (!cfg_path[0]) {
				snprintf(cand, sizeof(cand), "%.980s/%s", HW_CMAKE_SOURCE_DIR, rel);
				if (access(cand, R_OK) == 0) copy_trunc(cfg_path, sizeof(cfg_path), cand);
			}
#endif
			if (!cfg_path[0]) copy_trunc(cfg_path, sizeof(cfg_path), rel);
		}
	}

	char resolved_cfg[PATH_MAX] = "";
	if (realpath(cfg_path, resolved_cfg) != NULL) {
		copy_trunc(cfg_path, sizeof(cfg_path), resolved_cfg);
	}

	FILE *fp = fopen(cfg_path, "r");
	if (!fp) {
		buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"configPath\":");
		buf_json_str(out, cfg_path);
		buf_puts(out, ",\"error\":\"wrangler.toml not found\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	char worker_name[256] = "", main_entry[512] = "", compat_date[64] = "";
	char line[1024];
	char section[128] = "";
	int in_routes_arr = 0;

	struct r2_item {
		char binding[128];
		char bucket_name[256];
	} r2_items[16];
	int r2_count = 0;

	struct var_item {
		char name[128];
		char value[512];
	} var_items[32];
	int var_count = 0;

	char route_items[32][256];
	int route_count = 0;

	char domain_items[32][256];
	int domain_count = 0;

	while (fgets(line, sizeof(line), fp)) {
		char *hash = strchr(line, '#');
		if (hash) *hash = '\0';
		char *p = line;
		while (*p && isspace((unsigned char)*p)) p++;
		if (!*p) continue;
		if (in_routes_arr) {
			if (strchr(p, ']')) in_routes_arr = 0;
			char pat[256] = "";
			extract_quoted_field(p, "pattern", pat, sizeof(pat));
			if (pat[0] && route_count < 32) {
				if (strstr(p, "custom_domain") && strstr(p, "true")) {
					if (domain_count < 32) copy_trunc(domain_items[domain_count++], sizeof(domain_items[0]), pat);
				} else {
					copy_trunc(route_items[route_count++], sizeof(route_items[0]), pat);
				}
			}
			continue;
		}
		if (*p == '[') {
			copy_trunc(section, sizeof(section), p);
			toml_trim_quotes(section);
			if (strstr(section, "r2_buckets") && r2_count < 16) {
				r2_items[r2_count].binding[0] = '\0';
				r2_items[r2_count].bucket_name[0] = '\0';
				r2_count++;
			}
			continue;
		}
		char *eq = strchr(p, '=');
		if (!eq) continue;
		*eq = '\0';
		char key[128], val[512];
		copy_trunc(key, sizeof(key), p);
		copy_trunc(val, sizeof(val), eq + 1);
		toml_trim_quotes(key);
		toml_trim_quotes(val);
		if (section[0] == '\0') {
			if (strcmp(key, "name") == 0)
				copy_trunc(worker_name, sizeof(worker_name), val);
			else if (strcmp(key, "main") == 0)
				copy_trunc(main_entry, sizeof(main_entry), val);
			else if (strcmp(key, "compatibility_date") == 0)
				copy_trunc(compat_date, sizeof(compat_date), val);
			else if (strcmp(key, "account_id") == 0 && !account_id[0])
				copy_trunc(account_id, sizeof(account_id), val);
			else if (strcmp(key, "routes") == 0 && val[0] == '[' && !strchr(val, ']'))
				in_routes_arr = 1;
		} else if (strstr(section, "r2_buckets") && r2_count > 0) {
			if (strcmp(key, "binding") == 0)
				copy_trunc(r2_items[r2_count - 1].binding, sizeof(r2_items[0].binding), val);
			else if (strcmp(key, "bucket_name") == 0)
				copy_trunc(r2_items[r2_count - 1].bucket_name, sizeof(r2_items[0].bucket_name), val);
		} else if (strcmp(section, "[vars]") == 0 && var_count < 32) {
			copy_trunc(var_items[var_count].name, sizeof(var_items[0].name), key);
			copy_trunc(var_items[var_count].value, sizeof(var_items[0].value), val);
			var_count++;
		} else if (strstr(section, "routes") && strcmp(key, "pattern") == 0 && route_count < 32) {
			copy_trunc(route_items[route_count++], sizeof(route_items[0]), val);
		}
	}
	fclose(fp);

	if (!worker_name[0]) {
		buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"configPath\":");
		buf_json_str(out, cfg_path);
		buf_puts(out, ",\"error\":\"missing required 'name' in wrangler.toml\"}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	if (dry_run) {
		char main_module[512] = "";
		const char *base = strrchr(main_entry, '/');
		base = base ? base + 1 : main_entry;
		copy_trunc(main_module, sizeof(main_module), base);
		size_t mlen = strlen(main_module);
		if (mlen > 3 && strcmp(main_module + mlen - 3, ".ts") == 0 && mlen + 2 < sizeof(main_module)) {
			strcpy(main_module + mlen - 3, ".mjs");
		}

		long long entry_bytes = 0;
		if (main_entry[0]) {
			char main_path[1536] = "";
			const char *slash = strrchr(cfg_path, '/');
			if (slash && main_entry[0] != '/') {
				size_t dlen = (size_t)(slash - cfg_path);
				if (dlen > 1000) dlen = 1000;
				snprintf(main_path, sizeof(main_path), "%.*s/%s", (int)dlen, cfg_path, main_entry);
			} else {
				copy_trunc(main_path, sizeof(main_path), main_entry);
			}
			struct stat st;
			if (stat(main_path, &st) == 0 && S_ISREG(st.st_mode)) {
				entry_bytes = (long long)st.st_size;
			}
		}

		buf_puts(out, "{\"ok\":true,\"dryRun\":true,\"name\":");
		buf_json_str(out, worker_name);
		buf_puts(out, ",\"configPath\":");
		buf_json_str(out, cfg_path);
		buf_puts(out, ",\"mainModule\":");
		buf_json_str(out, main_module);
		buf_printf(out, ",\"bytes\":%lld,\"metadata\":{\"main_module\":", entry_bytes);
		buf_json_str(out, main_module);
		buf_puts(out, ",\"compatibility_date\":");
		buf_json_str(out, compat_date);
		buf_puts(out, ",\"bindings\":[");
		int bidx = 0;
		for (int i = 0; i < r2_count; i++) {
			if (!r2_items[i].binding[0] || !r2_items[i].bucket_name[0]) continue;
			if (bidx++ > 0) buf_puts(out, ",");
			buf_puts(out, "{\"type\":\"r2_bucket\",\"name\":");
			buf_json_str(out, r2_items[i].binding);
			buf_puts(out, ",\"bucket_name\":");
			buf_json_str(out, r2_items[i].bucket_name);
			buf_puts(out, "}");
		}
		for (int i = 0; i < var_count; i++) {
			if (bidx++ > 0) buf_puts(out, ",");
			buf_puts(out, "{\"type\":\"plain_text\",\"name\":");
			buf_json_str(out, var_items[i].name);
			buf_puts(out, ",\"text\":");
			buf_json_str(out, var_items[i].value);
			buf_puts(out, "}");
		}
		buf_puts(out, "]},\"r2Buckets\":[");
		int r2_out = 0;
		for (int i = 0; i < r2_count; i++) {
			if (!r2_items[i].bucket_name[0]) continue;
			if (r2_out++ > 0) buf_puts(out, ",");
			buf_json_str(out, r2_items[i].bucket_name);
		}
		buf_puts(out, "],\"customDomains\":[");
		for (int i = 0; i < domain_count; i++) {
			if (i > 0) buf_puts(out, ",");
			buf_json_str(out, domain_items[i]);
		}
		buf_puts(out, "],\"routes\":[");
		for (int i = 0; i < route_count; i++) {
			if (i > 0) buf_puts(out, ",");
			buf_json_str(out, route_items[i]);
		}
		buf_puts(out, "],\"liveUrls\":[],\"liveAt\":null}\n");
		(void)hw_buf_append_u8(out, '\0');
		return 0;
	}

	buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"configPath\":");
	buf_json_str(out, cfg_path);
	buf_puts(out, ",\"name\":");
	buf_json_str(out, worker_name);
	buf_puts(
	    out,
	    ",\"error\":\"live Workers multipart upload requires TypeScript stripping not yet ported to C11; use dryRun=true to validate wrangler.toml\"}\n");
	(void)hw_buf_append_u8(out, '\0');
	if (is_error) *is_error = 1;
	return -1;
}

// ---- Registration contract -------------------------------------------------------------------

static const char *const HW_OPS_CF_SCHEMAS[] = {
    "{\"name\":\"hw_cf_pages\",\"description\":\"Deploy any static directory directly to Cloudflare Pages via native C11 `holywisp cf pages` (BLAKE3 dedup + multipart upload, bypassing wrangler and Node.js).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"dir\",\"project\"],\"properties\":{\"dir\":{\"type\":\"string\",\"description\":\"Directory of static files to deploy.\"},\"project\":{\"type\":\"string\",\"description\":\"Cloudflare Pages project name (e.g. pm-eli-gift).\"},\"domain\":{\"type\":\"string\",\"description\":\"Optional custom domain to attach (e.g. pm.eli.gift).\"},\"accountId\":{\"type\":\"string\",\"description\":\"Optional Cloudflare account ID override.\"},\"branch\":{\"type\":\"string\",\"description\":\"Production branch name (default main).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Hash and build manifest without uploading (default false).\"}}}}",
    "{\"name\":\"hw_cf_pages_list\",\"description\":\"List Cloudflare Pages projects for the configured Cloudflare account via the Cloudflare REST API.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"accountId\":{\"type\":\"string\",\"description\":\"Optional Cloudflare account ID override.\"}}}}",
    "{\"name\":\"hw_cf_deployment_status\",\"description\":\"Inspect the status of a Cloudflare Pages deployment (by deploymentId, or the latest deployment for a project when omitted).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"project\"],\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Cloudflare Pages project name (e.g. pm-eli-gift).\"},\"deploymentId\":{\"type\":\"string\",\"description\":\"Optional deployment ID; when omitted, returns the latest deployment.\"},\"accountId\":{\"type\":\"string\",\"description\":\"Optional Cloudflare account ID override.\"}}}}",
    "{\"name\":\"hw_cf_deploy\",\"description\":\"Deploy a Cloudflare Worker directly via Cloudflare REST APIs (bypasses wrangler): strips TS, ensures R2 buckets, uploads ESM multipart bundle, and binds custom domains/routes.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"configPath\":{\"type\":\"string\",\"description\":\"Path to wrangler.toml (default edge/pm-cdn/wrangler.toml).\"},\"dir\":{\"type\":\"string\",\"description\":\"Directory containing wrangler.toml.\"},\"accountId\":{\"type\":\"string\",\"description\":\"Optional Cloudflare account ID override.\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview metadata, bindings, and routes without uploading (default false).\"}}}}",
    "{\"name\":\"hw_cf_dns\",\"description\":\"Inspect Cloudflare zones/DNS records, list .cfargotunnel.com tunnel CNAMEs, or upsert a DNS record via the Cloudflare REST API.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"zones\",\"list\",\"tunnels\",\"upsert\"],\"description\":\"DNS action (default list).\"},\"zoneId\":{\"type\":\"string\",\"description\":\"Cloudflare zone ID (resolved from name if omitted).\"},\"type\":{\"type\":\"string\",\"description\":\"DNS record type (A, AAAA, CNAME, TXT, etc.).\"},\"name\":{\"type\":\"string\",\"description\":\"DNS record hostname.\"},\"content\":{\"type\":\"string\",\"description\":\"DNS record content (IP or target hostname) for upsert.\"},\"proxied\":{\"type\":\"boolean\",\"description\":\"Whether Cloudflare proxies the record (default true).\"},\"ttl\":{\"type\":\"integer\",\"description\":\"TTL in seconds (1 = auto).\"}}}}",
    "{\"name\":\"hw_cf_sync_creds\",\"description\":\"Resolve/refresh local Cloudflare credentials and copy them to edge:/etc/holywisp/cloudflare.toml (0640 root:abulxt-wisp).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview sync without writing to edge (default false).\"},\"host\":{\"type\":\"string\",\"description\":\"Target SSH host (default edge).\"}}}}",
    "{\"name\":\"hw_cf_cutover\",\"description\":\"Cut over a .cfargotunnel.com CNAME hostname to a direct A record pointing to edge (91.199.82.174), deleting the old tunnel CNAME only after the A record upsert succeeds.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"hostname\"],\"properties\":{\"hostname\":{\"type\":\"string\",\"description\":\"Hostname to cut over from tunnel CNAME to direct A record.\"},\"edgeIp\":{\"type\":\"string\",\"description\":\"Target edge IPv4 address (default 91.199.82.174).\"},\"proxied\":{\"type\":\"boolean\",\"description\":\"Whether Cloudflare proxies the A record (default true).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview cutover without modifying DNS (default false).\"}}}}",
};

const char *const *hw_ops_cf_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_CF_SCHEMAS) / sizeof(HW_OPS_CF_SCHEMAS[0]);
	return HW_OPS_CF_SCHEMAS;
}

int hw_ops_cf_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_CF_SCHEMAS) / sizeof(HW_OPS_CF_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_CF_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_cf_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_cf_cutover") == 0) return hw_ops_cf_cutover(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_deploy") == 0) return hw_ops_cf_deploy(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_deployment_status") == 0) return hw_ops_cf_deployment_status(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_dns") == 0) return hw_ops_cf_dns(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_pages") == 0) return hw_ops_cf_pages(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_pages_list") == 0) return hw_ops_cf_pages_list(args_json, out, is_error);
	if (strcmp(tool_name, "hw_cf_sync_creds") == 0) return hw_ops_cf_sync_creds(args_json, out, is_error);
	return -2;
}
