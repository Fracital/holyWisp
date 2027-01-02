/*
 * src/mcp/hw_cli_tui.c - Pure C11 CLI dispatch for help, auth, deploy-static,
 * and completion install, with 256-color TUI / NO_COLOR / FORCE_COLOR parity.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_cli_tui.h"

#include "../npm/edge_cli.h"
#include "../npm/edge_tui.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

/* ---------- Small helpers ---------- */

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static int has_flag(int argc, char **argv, const char *flag) {
	for (int i = 2; i < argc; i++) {
		if (argv[i] && strcmp(argv[i], flag) == 0) return 1;
	}
	return 0;
}

static const char *get_opt(int argc, char **argv, const char *flag) {
	size_t flen = strlen(flag);
	for (int i = 2; i < argc; i++) {
		if (!argv[i]) continue;
		if (strcmp(argv[i], flag) == 0 && i + 1 < argc && argv[i + 1]) return argv[i + 1];
		if (strncmp(argv[i], flag, flen) == 0 && argv[i][flen] == '=') return argv[i] + flen + 1;
	}
	return NULL;
}

static int parse_color_override(int argc, char **argv) {
	int mode = -1;
	for (int i = 2; i < argc; i++) {
		if (!argv[i]) continue;
		if (strcmp(argv[i], "--no-color") == 0)
			mode = 0;
		else if (strcmp(argv[i], "--color") == 0)
			mode = 1;
	}
	return mode;
}

static void json_write_str(FILE *fp, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	fputc('"', fp);
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
			if (p > run) (void)fwrite(run, 1, (size_t)(p - run), fp);
			if (!*p) break;
			unsigned char c = *p++;
			switch (c) {
			case '"':
				fputs("\\\"", fp);
				break;
			case '\\':
				fputs("\\\\", fp);
				break;
			case '\b':
				fputs("\\b", fp);
				break;
			case '\f':
				fputs("\\f", fp);
				break;
			case '\n':
				fputs("\\n", fp);
				break;
			case '\r':
				fputs("\\r", fp);
				break;
			case '\t':
				fputs("\\t", fp);
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				(void)fwrite(esc, 1, sizeof(esc), fp);
				break;
			}
			}
		}
	}
	fputc('"', fp);
}

static int expand_home(const char *in, char *out, size_t cap) {
	if (!in || !in[0] || !out || cap == 0) return -1;
	if (in[0] == '~' && (in[1] == '/' || in[1] == '\0')) {
		const char *home = getenv("HOME");
		if (!home || !home[0]) return -1;
		int n = snprintf(out, cap, "%s%s", home, in + 1);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	int n = snprintf(out, cap, "%s", in);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int file_exists(const char *path) {
	struct stat st;
	return (path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode));
}

static int dir_exists(const char *path) {
	struct stat st;
	return (path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static int mkdir_p(const char *path, mode_t mode) {
	if (!path || !path[0]) return -1;
	char buf[PATH_MAX];
	if (snprintf(buf, sizeof(buf), "%s", path) >= (int)sizeof(buf)) return -1;
	size_t len = strlen(buf);
	while (len > 1 && buf[len - 1] == '/') buf[--len] = '\0';
	for (char *p = buf + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(buf, mode) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(buf, mode) != 0 && errno != EEXIST) return -1;
	return 0;
}

static void trim_trailing(char *s) {
	if (!s) return;
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
		s[--n] = '\0';
	}
}

int hw_cli_is_safe_site_name(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n > 96) return 0;
	if (!isalnum((unsigned char)s[0])) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return 0;
	}
	if (strstr(s, "..") != NULL) return 0;
	return 1;
}

int hw_cli_auth_cache_path(char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	const char *hw_home = getenv("HOLYWISP_HOME");
	if (hw_home && hw_home[0]) {
		int n = snprintf(out, cap, "%s/auth-cache.json", hw_home);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) return -1;
	int n = snprintf(out, cap, "%s/.holywisp/auth-cache.json", home);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_cli_default_completion_dir(const char *home_override, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	const char *bc_dir = getenv("BASH_COMPLETION_USER_DIR");
	if (bc_dir && bc_dir[0]) {
		int n = snprintf(out, cap, "%s/completions", bc_dir);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *xdg = getenv("XDG_DATA_HOME");
	if (xdg && xdg[0]) {
		int n = snprintf(out, cap, "%s/bash-completion/completions", xdg);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	const char *hw_home = getenv("HOLYWISP_HOME");
	char def_hw[PATH_MAX];
	if (hw_home && hw_home[0]) {
		copy_str(def_hw, sizeof(def_hw), hw_home);
	} else if (home && home[0]) {
		snprintf(def_hw, sizeof(def_hw), "%s/.holywisp", home);
	} else {
		def_hw[0] = '\0';
	}
	if (home_override && home_override[0] && (!def_hw[0] || strcmp(home_override, def_hw) != 0)) {
		int n = snprintf(out, cap, "%s/completions", home_override);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	if (!home || !home[0]) return -1;
	int n = snprintf(out, cap, "%s/.local/share/bash-completion/completions", home);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

/* ---------- Comprehensive help ---------- */

static void print_help_line(FILE *fp, const hw_etui_theme *t, const char *cmd, const char *args_txt) {
	char pcmd[160];
	hw_etui_paint(t, HW_ETUI_TONE_CYAN, cmd, pcmd, sizeof(pcmd));
	if (args_txt && args_txt[0]) {
		fprintf(fp, "  %s %s\n", pcmd, args_txt);
	} else {
		fprintf(fp, "  %s\n", pcmd);
	}
}

static void print_help_section(FILE *fp, const hw_etui_theme *t, const char *title) {
	char glyph[64], label[128];
	hw_etui_paint_bold(t, HW_ETUI_TONE_FRVR_VIOLET, "\xe2\x97\x86", glyph, sizeof(glyph));
	hw_etui_paint_bold(t, HW_ETUI_TONE_WHITE, title, label, sizeof(label));
	fprintf(fp, "\n%s %s\n", glyph, label);
}

int hw_cli_cmd_help(int argc, char **argv, FILE *out) {
	FILE *fp = out ? out : stdout;
	hw_etui_theme t;
	hw_etui_theme_init(&t, parse_color_override(argc, argv), 0, argc, argv, fp);

	char brand[192], inf[64], title[128], tag[192];
	hw_etui_frvr_wordmark(&t, brand, sizeof(brand));
	hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_PINK, "\xe2\x88\x9e", inf, sizeof(inf));
	hw_etui_paint(&t, HW_ETUI_TONE_ACCENT, "holyWisp CLI", title, sizeof(title));
	hw_etui_paint(&t, HW_ETUI_TONE_GRAY, "Wisp v1/v2 relay, edge backbone, container pool & package CLI", tag,
	              sizeof(tag));

	fprintf(fp, "%s %s %s  %s\n", brand, inf, title, tag);

	print_help_section(fp, &t, "Live Monitoring & Telemetry");
	print_help_line(fp, &t, "holywisp top",
	                "[--once] [--all] [--interval MS] [--limit N] [--sort cpu|mem|pid] [--all-nics] [--ascii] "
	                "[--json]");
	print_help_line(fp, &t, "holywisp live", "(alias for holywisp top realtime btop-style monitor)");
	print_help_line(fp, &t, "holywisp list",
	                "[--json] [--local-only] [--remote-only] [--watch [SEC]] [--width N] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp stats",
	                "[--json] [--url URL] [--local PORT] [--watch [SEC]] [--width N] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp graph",
	                "[all|traffic|domains|system] [--window 10m|24h|7d] [--url URL] [--watch [SEC]] [--width N] "
	                "[--height N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp audit",
	                "[--lines N] [--action ACT] [--user USER] [--days N] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp anomalies",
	                "[--since EXPR] [--persist] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp libs", "[--no-probe] [--width N] [--color|--no-color] [--json]");

	print_help_section(fp, &t, "Edge, Sites, Domains & Security");
	print_help_line(fp, &t, "holywisp site",
	                "<list|read|create|update|edit|rollback|delete|enable|disable|logs|reload|restart> [ARGS] "
	                "[--host H] [-i KEY] [--json]");
	print_help_line(fp, &t, "holywisp domain",
	                "<list|add|remove|switch|verify|transfer> [ARGS] [--host H] [-i KEY] [--json]");
	print_help_line(fp, &t, "holywisp links",
	                "[FILTER] [--private|--public] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp deploy-static", "<site> <dir> [--host H] [-i KEY] [--json] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp cf",
	                "<deploy|dns|cutover|sync-creds|pages|status> [ARGS] [--config FILE] [--edge-ip IP] [--no-proxy] "
	                "[--dry-run] [--json]");
	print_help_line(fp, &t, "holywisp filter",
	                "<check|bulkcheck|vendors|extensions> [ARGS] [--vendor V] [--nocache] [--expanded] "
	                "[--format json|discord] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp auth", "[--reset] [--host H] [-i KEY] [--json] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp whoami", "[--host H] [-i KEY] [--json] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp rbac",
	                "<list|grant|revoke|add-key|remove-key> [ARGS] [--host H] [-i KEY] [--json]");

	print_help_section(fp, &t, "Dev Environments, Pool & CI");
	print_help_line(fp, &t, "holywisp env",
	                "<profiles|up|enter|create|list|exec|pool|capacity|ssh|url|destroy|snapshot|export|import> [ARGS]");
	print_help_line(fp, &t, "holywisp ci",
	                "<status|runs|latest|watch|logs|trigger|release|cancel|targets|repos|serve|hooks> [ARGS] [--json]");
	print_help_line(fp, &t, "holywisp test",
	                "[--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] "
	                "[--parallel N] [--concurrency N] [--fail-fast] [--width N] [--color|--no-color] [--json]]");

	print_help_section(fp, &t, "Packages, Backups & Tooling");
	print_help_line(fp, &t, "holywisp pm",
	                "<list|ls|info|search|install|add|remove|run|pack|build|verify|deploy|publish|sync|prune> [ARGS] "
	                "[--registry URL] [--tag T] [--dry-run] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp npm",
	                "<browse|list|info|search|publish|sync|prune> [ARGS] [--registry URL] [--tag T] [--channel C] "
	                "[--keep N] [--dry-run] [--apply] [--width N] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp backup",
	                "[explore|status|snapshots|ls|find|cat|pull|check] [ARGS] [--host H] [-i KEY] [--port N] "
	                "[--bind ADDR] [--local] [--json] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp cold",
	                "<status|pull|list|verify|mark-cold|eject> [ARGS] [--color|--no-color] [--json]");
	print_help_line(fp, &t, "holywisp doctor|setup", "[--json] [--offline]");
	print_help_line(fp, &t, "holywisp mdn|node-docs|roblox|roblox-fetch|roblox-seed", "[ARGS]");
	print_help_line(fp, &t, "holywisp update",
	                "[--check] [--force] [--quiet] [--json] [--source DIR] [--repo OWNER/REPO] [--branch BRANCH]");
	print_help_line(fp, &t, "holywisp version", "[--json] [--color|--no-color]");
	print_help_line(fp, &t, "holywisp completion", "[bash|zsh|fish | install [--dir DIR] [--home DIR] [--json]]");
	print_help_line(fp, &t, "holywisp mcp", "");
	print_help_line(fp, &t, "holywisp help", "");

	print_help_section(fp, &t, "Server & Build Engine");
	print_help_line(fp, &t, "holywisp -t | --check-config", "[--config FILE]");
	print_help_line(fp, &t, "holywisp -T", "[/etc/holywisp/holywisp.conf]");
	print_help_line(fp, &t, "holywisp -s reload|stop", "");
	print_help_line(fp, &t, "holywisp build|dev|preview", "[DIR] [--out DIR] [--port N]");
	print_help_line(fp, &t, "holywisp bake", "<site-manifest.conf>");
	print_help_line(fp, &t, "holywisp enable|disable", "<site>");
	print_help_line(fp, &t, "holywisp vendor-update", "[PKG] [DIR]");
	print_help_line(fp, &t, "holywisp vault-invite", "[ARGS]");

	print_help_section(fp, &t, "Environment");
	const char *envs[][2] = {
	    {"HOLYWISP_NO_AUTO_UPDATE=1", "disable background update check on CLI startup"},
	    {"HOLYWISP_HOME=<dir>", "standalone CLI home (default: ~/.holywisp)"},
	    {"HOLYWISP_EDGE_HOST=<host>", "optional SSH host for remote commands (default: local)"},
	    {"HOLYWISP_BACKUP_HOST=<host>", "SSH host for backup commands (default: root@91.199.82.174)"},
	    {"HOLYWISP_SSH_KEY=<path>", "SSH private key path for edge RBAC auth"},
	    {"NO_COLOR=1 / FORCE_COLOR=1", "override automatic ANSI color detection"},
	};
	for (size_t i = 0; i < sizeof(envs) / sizeof(envs[0]); i++) {
		char kbuf[128];
		hw_etui_paint(&t, HW_ETUI_TONE_GRAY, envs[i][0], kbuf, sizeof(kbuf));
		fprintf(fp, "  %s", kbuf);
		size_t pad = strlen(envs[i][0]) < 28 ? (28 - strlen(envs[i][0])) : 1;
		for (size_t p = 0; p < pad; p++) fputc(' ', fp);
		fprintf(fp, "%s\n", envs[i][1]);
	}
	return 0;
}

/* ---------- SSH helpers for auth & deploy-static ---------- */

static int run_ssh_capture(const char *host, const char *identity_file, const char *remote_cmd, char *out,
                           size_t out_cap, char *err, size_t err_cap) {
	if (out && out_cap > 0) out[0] = '\0';
	if (err && err_cap > 0) err[0] = '\0';

	int out_p[2] = {-1, -1};
	int err_p[2] = {-1, -1};
	if (pipe(out_p) != 0) return -1;
	if (pipe(err_p) != 0) {
		close(out_p[0]);
		close(out_p[1]);
		return -1;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);
		return -1;
	}
	if (pid == 0) {
		(void)dup2(out_p[1], STDOUT_FILENO);
		(void)dup2(err_p[1], STDERR_FILENO);
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);

		const char *argv[16];
		int idx = 0;
		argv[idx++] = "ssh";
		argv[idx++] = "-o";
		argv[idx++] = "BatchMode=yes";
		argv[idx++] = "-o";
		argv[idx++] = "ConnectTimeout=5";
		argv[idx++] = "-o";
		argv[idx++] = "StrictHostKeyChecking=accept-new";
		if (identity_file && identity_file[0]) {
			argv[idx++] = "-i";
			argv[idx++] = identity_file;
		}
		argv[idx++] = host;
		argv[idx++] = remote_cmd;
		argv[idx] = NULL;
		execvp("ssh", (char *const *)argv);
		_exit(127);
	}

	close(out_p[1]);
	close(err_p[1]);

	size_t opos = 0;
	while (out && out_cap > 1 && opos < out_cap - 1) {
		ssize_t n = read(out_p[0], out + opos, out_cap - 1 - opos);
		if (n <= 0) break;
		opos += (size_t)n;
	}
	if (out && out_cap > 0) out[opos] = '\0';
	close(out_p[0]);

	size_t epos = 0;
	while (err && err_cap > 1 && epos < err_cap - 1) {
		ssize_t n = read(err_p[0], err + epos, err_cap - 1 - epos);
		if (n <= 0) break;
		epos += (size_t)n;
	}
	if (err && err_cap > 0) err[epos] = '\0';
	close(err_p[0]);

	int status = 0;
	if (waitpid(pid, &status, 0) < 0) return -1;
	if (WIFEXITED(status)) return WEXITSTATUS(status);
	return 128;
}

static size_t discover_candidate_keys(char keys[6][PATH_MAX]) {
	static const char *const names[] = {
	    "id_ed25519", "id_ecdsa", "id_rsa", "holywisp_ed25519", "edge_ed25519",
	};
	const char *home = getenv("HOME");
	if (!home || !home[0]) return 0;
	size_t count = 0;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && count < 6; i++) {
		char p[PATH_MAX];
		int n = snprintf(p, sizeof(p), "%s/.ssh/%s", home, names[i]);
		if (n > 0 && (size_t)n < sizeof(p) && file_exists(p)) {
			copy_str(keys[count++], PATH_MAX, p);
		}
	}
	return count;
}

/* ---------- holywisp auth ---------- */

int hw_cli_cmd_auth(int argc, char **argv, FILE *out) {
	FILE *fp = out ? out : stdout;
	int reset = has_flag(argc, argv, "--reset");
	int json_mode = has_flag(argc, argv, "--json");
	const char *host_opt = get_opt(argc, argv, "--host");
	const char *key_opt = get_opt(argc, argv, "-i");
	if (!key_opt) key_opt = get_opt(argc, argv, "--identity");

	const char *env_host = getenv("HOLYWISP_EDGE_HOST");
	const char *env_key = getenv("HOLYWISP_SSH_KEY");

	char cache_path[PATH_MAX];
	int have_cache_path = (hw_cli_auth_cache_path(cache_path, sizeof(cache_path)) == 0);
	int cache_cleared = 0;
	if (reset && have_cache_path) {
		if (unlink(cache_path) == 0) cache_cleared = 1;
	}

	char key_buf[PATH_MAX];
	key_buf[0] = '\0';
	const char *raw_key = key_opt ? key_opt : (env_key && env_key[0] ? env_key : NULL);
	if (raw_key) {
		if (expand_home(raw_key, key_buf, sizeof(key_buf)) != 0 || !file_exists(key_buf)) {
			char errmsg[PATH_MAX + 64];
			snprintf(errmsg, sizeof(errmsg), "SSH private key not found: %s", key_buf[0] ? key_buf : raw_key);
			if (json_mode) {
				fputs("{\"ok\":false,\"error\":", fp);
				json_write_str(fp, errmsg);
				fprintf(fp, ",\"cacheCleared\":%s}\n", cache_cleared ? "true" : "false");
			} else {
				hw_etui_theme t;
				hw_etui_theme_init(&t, parse_color_override(argc, argv), 0, argc, argv, fp);
				char badge[64];
				hw_etui_badge(&t, "ERROR", HW_ETUI_TONE_ERROR, badge, sizeof(badge));
				fprintf(fp, "%s %s\n", badge, errmsg);
			}
			return 1;
		}
	}

	const char *target_host = host_opt ? host_opt : (env_host && env_host[0] ? env_host : "holywisp@45.82.161.113");
	int is_non_root = (strchr(target_host, '@') != NULL && strncmp(target_host, "root@", 5) != 0);

	char cand_keys[6][PATH_MAX];
	size_t n_cands = 0;
	const char *probe_keys[7];
	size_t n_probes = 0;
	if (key_buf[0]) {
		probe_keys[n_probes++] = key_buf;
	} else {
		probe_keys[n_probes++] = "";
		n_cands = discover_candidate_keys(cand_keys);
		for (size_t i = 0; i < n_cands && n_probes < 7; i++) {
			probe_keys[n_probes++] = cand_keys[i];
		}
	}

	int ok = 0;
	char used_key[PATH_MAX] = "";
	char probe_out[512] = "";
	char probe_err[512] = "";
	char last_err[512] = "";

	for (size_t i = 0; i < n_probes; i++) {
		const char *k = (probe_keys[i] && probe_keys[i][0]) ? probe_keys[i] : NULL;
		int rc = run_ssh_capture(target_host, k, is_non_root ? "rbac-rpc" : "whoami", probe_out, sizeof(probe_out),
		                         probe_err, sizeof(probe_err));
		trim_trailing(probe_out);
		trim_trailing(probe_err);
		if (rc == 0) {
			ok = 1;
			if (k) copy_str(used_key, sizeof(used_key), k);
			break;
		}
		if (probe_err[0]) {
			copy_str(last_err, sizeof(last_err), probe_err);
		} else {
			snprintf(last_err, sizeof(last_err), "ssh exited with status %d", rc);
		}
	}

	const char *mode = is_non_root ? "rbac" : "root";
	if (ok && have_cache_path) {
		char dir_buf[PATH_MAX];
		copy_str(dir_buf, sizeof(dir_buf), cache_path);
		char *slash = strrchr(dir_buf, '/');
		if (slash) {
			*slash = '\0';
			(void)mkdir_p(dir_buf, 0700);
		}
		FILE *cf = fopen(cache_path, "w");
		if (cf) {
			fprintf(cf, "{\"host\":");
			json_write_str(cf, target_host);
			fprintf(cf, ",\"identityFile\":");
			if (used_key[0])
				json_write_str(cf, used_key);
			else
				fputs("null", cf);
			fprintf(cf, ",\"mode\":");
			json_write_str(cf, mode);
			fprintf(cf, ",\"nonRoot\":%s,\"user\":", is_non_root ? "true" : "false");
			json_write_str(cf, probe_out[0] ? probe_out : "unknown");
			fprintf(cf, ",\"updatedAt\":%lld}\n", (long long)time(NULL));
			fclose(cf);
			(void)chmod(cache_path, 0600);
		}
	}

	if (json_mode) {
		fprintf(fp, "{\"ok\":%s,\"host\":", ok ? "true" : "false");
		json_write_str(fp, target_host);
		fprintf(fp, ",\"identityFile\":");
		if (used_key[0])
			json_write_str(fp, used_key);
		else
			fputs("null", fp);
		fprintf(fp, ",\"mode\":");
		json_write_str(fp, mode);
		fprintf(fp, ",\"nonRoot\":%s,\"cacheCleared\":%s", is_non_root ? "true" : "false",
		        cache_cleared ? "true" : "false");
		if (ok) {
			fprintf(fp, ",\"user\":");
			json_write_str(fp, probe_out[0] ? probe_out : "unknown");
		} else {
			fprintf(fp, ",\"error\":");
			json_write_str(fp, last_err[0] ? last_err : "SSH authentication failed");
		}
		fputs("}\n", fp);
	} else {
		hw_etui_theme t;
		hw_etui_theme_init(&t, parse_color_override(argc, argv), 0, argc, argv, fp);
		char badge[64];
		hw_etui_badge(&t, ok ? "OK" : "ERROR", ok ? HW_ETUI_TONE_OK : HW_ETUI_TONE_ERROR, badge, sizeof(badge));
		fprintf(fp, "%s auth %s (%s)\n", badge, target_host, mode);
		if (ok) {
			fprintf(fp, "  user: %s\n", probe_out[0] ? probe_out : "unknown");
			fprintf(fp, "  key:  %s\n", used_key[0] ? used_key : "(ssh-agent/default)");
		} else {
			fprintf(fp, "  error: %s\n", last_err[0] ? last_err : "SSH authentication failed");
		}
		if (reset) {
			fprintf(fp, "  cache: %s\n", cache_cleared ? "cleared" : "none");
		}
	}
	return ok ? 0 : 1;
}

/* ---------- holywisp deploy-static <site> <dir> ---------- */

int hw_cli_cmd_deploy_static(int argc, char **argv, FILE *out) {
	FILE *fp = out ? out : stdout;
	int json_mode = has_flag(argc, argv, "--json");
	const char *host_opt = get_opt(argc, argv, "--host");
	const char *key_opt = get_opt(argc, argv, "-i");
	if (!key_opt) key_opt = get_opt(argc, argv, "--identity");

	const char *pos[2] = {NULL, NULL};
	int n_pos = 0;
	for (int i = 2; i < argc && n_pos < 2; i++) {
		if (!argv[i]) continue;
		if (strcmp(argv[i], "--host") == 0 || strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--identity") == 0) {
			i++;
			continue;
		}
		if (argv[i][0] == '-') continue;
		pos[n_pos++] = argv[i];
	}

	if (n_pos < 2) {
		if (json_mode) {
			fputs(
			    "{\"ok\":false,\"error\":\"Usage: holywisp deploy-static <site> <dir> [--host H] [-i KEY] [--json]\"}\n",
			    fp);
		} else {
			fputs("Usage: holywisp deploy-static <site> <dir> [--host H] [-i KEY] [--json]\n", fp);
		}
		return 1;
	}

	char site[128];
	copy_str(site, sizeof(site), pos[0]);
	size_t slen = strlen(site);
	if (slen > 5 && strcmp(site + slen - 5, ".conf") == 0) site[slen - 5] = '\0';

	if (!hw_cli_is_safe_site_name(site)) {
		char errmsg[192];
		snprintf(errmsg, sizeof(errmsg), "Invalid site name '%s'.", pos[0]);
		if (json_mode) {
			fputs("{\"ok\":false,\"error\":", fp);
			json_write_str(fp, errmsg);
			fputs("}\n", fp);
		} else {
			hw_etui_theme t;
			hw_etui_theme_init(&t, parse_color_override(argc, argv), 0, argc, argv, fp);
			char badge[64];
			hw_etui_badge(&t, "ERROR", HW_ETUI_TONE_ERROR, badge, sizeof(badge));
			fprintf(fp, "%s %s\n", badge, errmsg);
		}
		return 1;
	}

	if (!dir_exists(pos[1])) {
		char errmsg[PATH_MAX + 64];
		snprintf(errmsg, sizeof(errmsg), "Static deploy directory does not exist: %s", pos[1]);
		if (json_mode) {
			fputs("{\"ok\":false,\"site\":", fp);
			json_write_str(fp, site);
			fputs(",\"error\":", fp);
			json_write_str(fp, errmsg);
			fputs("}\n", fp);
		} else {
			fprintf(fp, "holywisp deploy-static: %s\n", errmsg);
		}
		return 1;
	}

	char index_path[PATH_MAX];
	int idx_n = snprintf(index_path, sizeof(index_path), "%s/index.html", pos[1]);
	if (idx_n <= 0 || (size_t)idx_n >= sizeof(index_path) || !file_exists(index_path)) {
		char errmsg[PATH_MAX + 64];
		snprintf(errmsg, sizeof(errmsg), "Directory missing index.html at root: %s", pos[1]);
		if (json_mode) {
			fputs("{\"ok\":false,\"site\":", fp);
			json_write_str(fp, site);
			fputs(",\"error\":", fp);
			json_write_str(fp, errmsg);
			fputs("}\n", fp);
		} else {
			fprintf(fp, "holywisp deploy-static: %s\n", errmsg);
		}
		return 1;
	}

	const char *env_host = getenv("HOLYWISP_EDGE_HOST");
	const char *target_host = host_opt ? host_opt : (env_host && env_host[0] ? env_host : "holywisp@45.82.161.113");
	const char *env_key = getenv("HOLYWISP_SSH_KEY");
	char key_buf[PATH_MAX] = "";
	const char *raw_key = key_opt ? key_opt : (env_key && env_key[0] ? env_key : NULL);
	if (raw_key) {
		if (expand_home(raw_key, key_buf, sizeof(key_buf)) != 0 || !file_exists(key_buf)) {
			if (json_mode) {
				fputs("{\"ok\":false,\"site\":", fp);
				json_write_str(fp, site);
				fputs(",\"error\":\"SSH private key not found\"}\n", fp);
			} else {
				fprintf(fp, "holywisp deploy-static: SSH private key not found: %s\n", raw_key);
			}
			return 1;
		}
	}

	/* Pipe `tar -czf - -C <dir> .` into `ssh ... deploy-tarball <site>`. */
	int data_p[2] = {-1, -1};
	int ssh_out_p[2] = {-1, -1};
	int ssh_err_p[2] = {-1, -1};
	if (pipe(data_p) != 0 || pipe(ssh_out_p) != 0 || pipe(ssh_err_p) != 0) {
		if (data_p[0] >= 0) close(data_p[0]);
		if (data_p[1] >= 0) close(data_p[1]);
		if (ssh_out_p[0] >= 0) close(ssh_out_p[0]);
		if (ssh_out_p[1] >= 0) close(ssh_out_p[1]);
		if (ssh_err_p[0] >= 0) close(ssh_err_p[0]);
		if (ssh_err_p[1] >= 0) close(ssh_err_p[1]);
		return 1;
	}

	pid_t tar_pid = fork();
	if (tar_pid == 0) {
		(void)dup2(data_p[1], STDOUT_FILENO);
		close(data_p[0]);
		close(data_p[1]);
		close(ssh_out_p[0]);
		close(ssh_out_p[1]);
		close(ssh_err_p[0]);
		close(ssh_err_p[1]);
		char *tar_argv[] = {(char *)"tar",  (char *)"-czf", (char *)"-", (char *)"-C",
		                    (char *)pos[1], (char *)".",    NULL};
		execvp("tar", tar_argv);
		_exit(127);
	}

	char remote_cmd[192];
	snprintf(remote_cmd, sizeof(remote_cmd), "deploy-tarball %s", site);

	pid_t ssh_pid = fork();
	if (ssh_pid == 0) {
		(void)dup2(data_p[0], STDIN_FILENO);
		(void)dup2(ssh_out_p[1], STDOUT_FILENO);
		(void)dup2(ssh_err_p[1], STDERR_FILENO);
		close(data_p[0]);
		close(data_p[1]);
		close(ssh_out_p[0]);
		close(ssh_out_p[1]);
		close(ssh_err_p[0]);
		close(ssh_err_p[1]);
		const char *ssh_argv[16];
		int idx = 0;
		ssh_argv[idx++] = "ssh";
		ssh_argv[idx++] = "-o";
		ssh_argv[idx++] = "BatchMode=yes";
		ssh_argv[idx++] = "-o";
		ssh_argv[idx++] = "ConnectTimeout=10";
		if (key_buf[0]) {
			ssh_argv[idx++] = "-i";
			ssh_argv[idx++] = key_buf;
		}
		ssh_argv[idx++] = target_host;
		ssh_argv[idx++] = remote_cmd;
		ssh_argv[idx] = NULL;
		execvp("ssh", (char *const *)ssh_argv);
		_exit(127);
	}

	close(data_p[0]);
	close(data_p[1]);
	close(ssh_out_p[1]);
	close(ssh_err_p[1]);

	char ssh_out[1024] = "";
	char ssh_err[1024] = "";
	size_t opos = 0, epos = 0;
	while (opos < sizeof(ssh_out) - 1) {
		ssize_t n = read(ssh_out_p[0], ssh_out + opos, sizeof(ssh_out) - 1 - opos);
		if (n <= 0) break;
		opos += (size_t)n;
	}
	ssh_out[opos] = '\0';
	close(ssh_out_p[0]);
	while (epos < sizeof(ssh_err) - 1) {
		ssize_t n = read(ssh_err_p[0], ssh_err + epos, sizeof(ssh_err) - 1 - epos);
		if (n <= 0) break;
		epos += (size_t)n;
	}
	ssh_err[epos] = '\0';
	close(ssh_err_p[0]);

	int tar_st = 0, ssh_st = 0;
	(void)waitpid(tar_pid, &tar_st, 0);
	(void)waitpid(ssh_pid, &ssh_st, 0);
	int tar_rc = WIFEXITED(tar_st) ? WEXITSTATUS(tar_st) : 128;
	int ssh_rc = WIFEXITED(ssh_st) ? WEXITSTATUS(ssh_st) : 128;
	trim_trailing(ssh_out);
	trim_trailing(ssh_err);

	int ok = (tar_rc == 0 && ssh_rc == 0);
	if (json_mode) {
		fprintf(fp, "{\"ok\":%s,\"site\":", ok ? "true" : "false");
		json_write_str(fp, site);
		fprintf(fp, ",\"host\":");
		json_write_str(fp, target_host);
		fprintf(fp, ",\"tarExit\":%d,\"sshExit\":%d", tar_rc, ssh_rc);
		if (ssh_out[0]) {
			fprintf(fp, ",\"output\":");
			json_write_str(fp, ssh_out);
		}
		if (!ok) {
			fprintf(fp, ",\"error\":");
			json_write_str(fp, ssh_err[0] ? ssh_err : "deploy-static failed");
		}
		fputs("}\n", fp);
	} else {
		hw_etui_theme t;
		hw_etui_theme_init(&t, parse_color_override(argc, argv), 0, argc, argv, fp);
		char badge[64];
		hw_etui_badge(&t, ok ? "DEPLOYED" : "ERROR", ok ? HW_ETUI_TONE_OK : HW_ETUI_TONE_ERROR, badge, sizeof(badge));
		fprintf(fp, "%s %s -> %s\n", badge, site, target_host);
		if (ssh_out[0]) fprintf(fp, "%s\n", ssh_out);
		if (!ok && ssh_err[0]) fprintf(fp, "  error: %s\n", ssh_err);
	}
	return ok ? 0 : 1;
}

/* ---------- holywisp completion install ---------- */

int hw_cli_cmd_completion_install(int argc, char **argv, FILE *out) {
	FILE *fp = out ? out : stdout;
	int json_mode = has_flag(argc, argv, "--json");

#if defined(_WIN32)
	if (json_mode) {
		fputs("{\"ok\":true,\"skipped\":true,\"reason\":\"win32\"}\n", fp);
	} else {
		fputs("holywisp completion install: skipped (win32)\n", fp);
	}
	return 0;
#else
	const char *dir_opt = get_opt(argc, argv, "--dir");
	const char *home_opt = get_opt(argc, argv, "--home");
	char dir_buf[PATH_MAX];
	if (dir_opt && dir_opt[0]) {
		if (expand_home(dir_opt, dir_buf, sizeof(dir_buf)) != 0) return 1;
	} else {
		if (hw_cli_default_completion_dir(home_opt, dir_buf, sizeof(dir_buf)) != 0) {
			fprintf(fp, "holywisp completion install: cannot determine target directory\n");
			return 1;
		}
	}

	if (mkdir_p(dir_buf, 0755) != 0) {
		fprintf(fp, "holywisp completion install: mkdir %s failed: %s\n", dir_buf, strerror(errno));
		return 1;
	}

	char dest[PATH_MAX];
	char tmp[PATH_MAX];
	if (snprintf(dest, sizeof(dest), "%s/holywisp", dir_buf) >= (int)sizeof(dest)) return 1;
	if (snprintf(tmp, sizeof(tmp), "%s.tmp-%ld", dest, (long)getpid()) >= (int)sizeof(tmp)) return 1;

	FILE *tf = fopen(tmp, "w");
	if (!tf) {
		fprintf(fp, "holywisp completion install: open %s failed: %s\n", tmp, strerror(errno));
		return 1;
	}
	char *comp_argv[] = {(char *)"holywisp", (char *)"completion", (char *)"bash", NULL};
	int rc = hw_edge_cmd_completion(3, comp_argv, tf);
	if (fclose(tf) != 0 || rc != 0) {
		unlink(tmp);
		fprintf(fp, "holywisp completion install: failed to write completion script\n");
		return 1;
	}
	(void)chmod(tmp, 0644);
	if (rename(tmp, dest) != 0) {
		unlink(tmp);
		fprintf(fp, "holywisp completion install: rename failed: %s\n", strerror(errno));
		return 1;
	}

	if (json_mode) {
		fputs("{\"ok\":true,\"installed\":true,\"path\":", fp);
		json_write_str(fp, dest);
		fputs("}\n", fp);
	} else {
		fprintf(fp, "Installed bash completion to %s\nOpen a new shell or run: source '%s'\n", dest, dest);
	}
	return 0;
#endif
}

/* ---------- Main dispatcher ---------- */

int hw_cli_tui_dispatch(int argc, char **argv) {
	if (argc < 2 || !argv || !argv[1]) return -1;
	const char *cmd = argv[1];
	if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
		return hw_cli_cmd_help(argc, argv, stdout);
	}
	if (strcmp(cmd, "auth") == 0) {
		return hw_cli_cmd_auth(argc, argv, stdout);
	}
	if (strcmp(cmd, "deploy-static") == 0) {
		return hw_cli_cmd_deploy_static(argc, argv, stdout);
	}
	if (strcmp(cmd, "completion") == 0 && argc >= 3 && strcmp(argv[2], "install") == 0) {
		return hw_cli_cmd_completion_install(argc, argv, stdout);
	}
	return -1;
}
