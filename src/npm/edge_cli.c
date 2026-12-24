/*
 * src/npm/edge_cli.c - Pure-C11 zero-Node.js CLI subcommands for holywisp:
 *   list, stats, version, completion, whoami, urls, links.
 *
 * Eliminates the Node.js / mcp/cli.mjs runtime dependency so `ssh edge holywisp list`
 * and all core operator subcommands run natively from the single static/dynamic binary.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "edge_cli.h"

#include "holywisp/hw.h"

#include "../mcp/hw_ops_cf.h"
#include "../mcp/hw_ops_filter.h"
#include "../mcp/hw_ops_libs.h"
#include "../mcp/hw_ops_ops.h"
#include "../mcp/hw_ops_service.h"
#include "../mcp/hw_ops_test.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#if defined(HW_HAVE_OPENSSL)
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

/* ---------- Common helpers ---------- */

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

static void json_write_str(FILE *out, const char *s) {
	fputc('"', out);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"':
				fputs("\\\"", out);
				break;
			case '\\':
				fputs("\\\\", out);
				break;
			case '\b':
				fputs("\\b", out);
				break;
			case '\f':
				fputs("\\f", out);
				break;
			case '\n':
				fputs("\\n", out);
				break;
			case '\r':
				fputs("\\r", out);
				break;
			case '\t':
				fputs("\\t", out);
				break;
			default:
				if (*p < 0x20u) {
					fprintf(out, "\\u%04x", (unsigned)*p);
				} else {
					fputc((int)*p, out);
				}
				break;
			}
		}
	}
	fputc('"', out);
}

static int parse_color_flag(int argc, char **argv) {
	/* Returns -1 for auto, 0 for --no-color, 1 for --color. */
	int mode = -1;
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--no-color") == 0)
			mode = 0;
		else if (strcmp(argv[i], "--color") == 0)
			mode = 1;
	}
	return mode;
}

static void init_tui_from_args(hw_tui_ctx *ctx, FILE *out, int argc, char **argv) {
	hw_tui_init(ctx, out ? out : stdout);
	int cm = parse_color_flag(argc, argv);
	if (cm == 0) {
		ctx->color = 0;
		ctx->truecolor = 0;
		ctx->links = 0;
	} else if (cm == 1) {
		ctx->color = 1;
		ctx->links = 1;
	}
}

static int has_flag(int argc, char **argv, const char *flag) {
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], flag) == 0) return 1;
	}
	return 0;
}

static const char *get_opt(int argc, char **argv, const char *flag) {
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], flag) == 0 && i + 1 < argc) return argv[i + 1];
		size_t flen = strlen(flag);
		if (strncmp(argv[i], flag, flen) == 0 && argv[i][flen] == '=') return argv[i] + flen + 1;
	}
	return NULL;
}

static void get_hostname_safe(char *buf, size_t cap) {
	if (!buf || cap == 0) return;
	if (gethostname(buf, cap - 1) != 0) {
		copy_str(buf, cap, "unknown");
		return;
	}
	buf[cap - 1] = '\0';
}

static int str_contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) return 1;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

/* ---------- Site config scanner (/etc/holywisp/sites-enabled) ---------- */

static int cmp_site_entry(const void *a, const void *b) {
	const hw_edge_site_entry *sa = (const hw_edge_site_entry *)a;
	const hw_edge_site_entry *sb = (const hw_edge_site_entry *)b;
	return strcmp(sa->file, sb->file);
}

static void add_site_host(hw_edge_site_entry *ent, const char *tok) {
	if (!ent || !tok || !tok[0]) return;
	if (strcmp(tok, "_") == 0 || strcmp(tok, "localhost") == 0) return;
	for (size_t i = 0; i < ent->host_count; i++) {
		if (strcmp(ent->hosts[i], tok) == 0) return;
	}
	if (ent->host_count < HW_EDGE_MAX_SITE_HOSTS) {
		copy_str(ent->hosts[ent->host_count], sizeof(ent->hosts[0]), tok);
		ent->host_count++;
	}
}

static void parse_site_conf(const char *path, hw_edge_site_entry *ent) {
	FILE *fp = fopen(path, "r");
	if (!fp) return;
	char line[2048];
	int in_server_name = 0;
	while (fgets(line, sizeof(line), fp)) {
		/* Strip inline comments outside quotes. */
		int in_sq = 0, in_dq = 0;
		for (char *p = line; *p; p++) {
			if (*p == '\'' && !in_dq)
				in_sq = !in_sq;
			else if (*p == '"' && !in_sq)
				in_dq = !in_dq;
			else if (*p == '#' && !in_sq && !in_dq) {
				*p = '\0';
				break;
			}
		}
		char *p = line;
		while (*p) {
			while (*p && isspace((unsigned char)*p)) p++;
			if (!*p) break;
			if (!in_server_name) {
				if (strncmp(p, "server_name", 11) == 0 && (p[11] == '\0' || isspace((unsigned char)p[11]))) {
					in_server_name = 1;
					p += 11;
					continue;
				}
				/* Advance past current token. */
				while (*p && !isspace((unsigned char)*p) && *p != ';' && *p != '{' && *p != '}') p++;
				if (*p == ';' || *p == '{' || *p == '}') p++;
				continue;
			}
			/* Collect tokens until ';' or '{' or '}'. */
			if (*p == ';') {
				in_server_name = 0;
				p++;
				continue;
			}
			if (*p == '{' || *p == '}') {
				in_server_name = 0;
				p++;
				continue;
			}
			char tok[192];
			size_t tlen = 0;
			int q = 0;
			if (*p == '"' || *p == '\'') q = *p++;
			while (*p) {
				if (q) {
					if (*p == q) {
						p++;
						break;
					}
				} else if (isspace((unsigned char)*p) || *p == ';' || *p == '{' || *p == '}') {
					break;
				}
				if (tlen + 1 < sizeof(tok)) tok[tlen++] = *p;
				p++;
			}
			tok[tlen] = '\0';
			if (tlen > 0) add_site_host(ent, tok);
			if (*p == ';') {
				in_server_name = 0;
				p++;
			}
		}
	}
	fclose(fp);
}

size_t hw_edge_scan_sites(const char *sites_dir, hw_edge_site_entry *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	const char *dir = (sites_dir && sites_dir[0]) ? sites_dir : getenv("HOLYWISP_SITES_DIR");
	if (!dir || !dir[0]) dir = HW_EDGE_DEFAULT_SITES_DIR;

	DIR *d = opendir(dir);
	if (!d) return 0;

	size_t count = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && count < max_out) {
		const char *name = de->d_name;
		if (name[0] == '.') continue;
		size_t nlen = strlen(name);
		if (nlen < 6 || strcmp(name + nlen - 5, ".conf") != 0) continue;

		char full[PATH_MAX];
		int n = snprintf(full, sizeof(full), "%s/%s", dir, name);
		if (n <= 0 || (size_t)n >= sizeof(full)) continue;

		hw_edge_site_entry *ent = &out[count];
		memset(ent, 0, sizeof(*ent));
		copy_str(ent->file, sizeof(ent->file), name);
		parse_site_conf(full, ent);
		count++;
	}
	closedir(d);

	if (count > 1) qsort(out, count, sizeof(out[0]), cmp_site_entry);
	return count;
}

/* ---------- /proc process scanner ---------- */

static int read_small_file(const char *path, char *buf, size_t cap) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0) return -1;
	buf[n] = '\0';
	return (int)n;
}

static double read_proc_uptime(const char *proc_root) {
	char path[PATH_MAX];
	char buf[128];
	snprintf(path, sizeof(path), "%s/uptime", proc_root);
	if (read_small_file(path, buf, sizeof(buf)) <= 0) return -1.0;
	char *end = NULL;
	double v = strtod(buf, &end);
	return (end && end != buf && v >= 0.0) ? v : -1.0;
}

static int proc_matches_service(const char *comm, const char *cmdline) {
	static const char *const exact_bins[] = {"holywisp", "abulxt-wisp", "edge-mail", "estrogen-email", "hwpk-rclone"};
	for (size_t i = 0; i < HW_ARRAY_LEN(exact_bins); i++) {
		if (strcmp(comm, exact_bins[i]) == 0) return 1;
	}
	/* Skip interactive shells, ssh, sudo, grep wrapping a CLI invocation like `ssh edge holywisp list`. */
	static const char *const wrappers[] = {"ssh", "sshd", "sh", "bash", "zsh", "fish", "sudo", "grep", "rg", "awk"};
	for (size_t i = 0; i < HW_ARRAY_LEN(wrappers); i++) {
		if (strcmp(comm, wrappers[i]) == 0) return 0;
	}
	/* Check executable basename of argv[0] in cmdline. */
	if (cmdline && cmdline[0]) {
		char arg0[256];
		size_t i = 0;
		while (cmdline[i] && cmdline[i] != ' ' && i + 1 < sizeof(arg0)) {
			arg0[i] = cmdline[i];
			i++;
		}
		arg0[i] = '\0';
		const char *base = strrchr(arg0, '/');
		base = base ? base + 1 : arg0;
		for (size_t k = 0; k < HW_ARRAY_LEN(exact_bins); k++) {
			if (strcmp(base, exact_bins[k]) == 0) return 1;
		}
		/* Interpreter-hosted services (e.g., python3/node running estrogen-email or edge-mail). */
		static const char *const script_services[] = {"abulxt-wisp", "edge-mail", "estrogen-email", "hwpk-rclone"};
		for (size_t k = 0; k < HW_ARRAY_LEN(script_services); k++) {
			if (strstr(cmdline, script_services[k]) != NULL) return 1;
		}
	}
	return 0;
}

static void parse_proc_status(const char *path, uint64_t *rss_out, int *threads_out) {
	FILE *fp = fopen(path, "r");
	if (!fp) return;
	char line[256];
	while (fgets(line, sizeof(line), fp)) {
		if (strncmp(line, "VmRSS:", 6) == 0) {
			unsigned long long kb = 0;
			if (sscanf(line + 6, "%llu", &kb) == 1) *rss_out = kb * 1024ull;
		} else if (strncmp(line, "Threads:", 8) == 0) {
			int t = 0;
			if (sscanf(line + 8, "%d", &t) == 1 && t > 0) *threads_out = t;
		}
	}
	fclose(fp);
}

static int64_t parse_proc_stat(const char *proc_root, int pid, const char *stat_path, double sys_uptime_s,
                               double *cpu_pct_out) {
	if (cpu_pct_out) *cpu_pct_out = 0.0;
	if (sys_uptime_s >= 0.0) {
		char buf[1024];
		if (read_small_file(stat_path, buf, sizeof(buf)) > 0) {
			char *rp = strrchr(buf, ')');
			if (rp && rp[1] == ' ') {
				/* After ") ", field 3 is state (index 0); utime=11, stime=12, starttime=19. */
				const char *p = rp + 2;
				int idx = 0;
				unsigned long long utime = 0, stime = 0, start_ticks = 0;
				int have_start = 0;
				while (*p) {
					while (*p == ' ') p++;
					if (!*p) break;
					char *end = NULL;
					if (idx == 11) {
						utime = strtoull(p, &end, 10);
					} else if (idx == 12) {
						stime = strtoull(p, &end, 10);
					} else if (idx == 19) {
						start_ticks = strtoull(p, &end, 10);
						if (end != p) have_start = 1;
						break;
					}
					while (*p && *p != ' ') p++;
					idx++;
				}
				if (have_start) {
					long hz = sysconf(_SC_CLK_TCK);
					if (hz <= 0) hz = 100;
					double start_s = (double)start_ticks / (double)hz;
					if (sys_uptime_s >= start_s) {
						double elapsed = sys_uptime_s - start_s;
						if (cpu_pct_out && elapsed > 0.5) {
							double cpu_s = (double)(utime + stime) / (double)hz;
							double pct = (cpu_s / elapsed) * 100.0;
							if (pct < 0.0) pct = 0.0;
							if (pct > 10000.0) pct = 10000.0;
							*cpu_pct_out = pct;
						}
						return (int64_t)elapsed;
					}
				}
			}
		}
	}
	/* Fallback for containers with virtualized /proc/uptime: /proc/<pid> directory mtime. */
	char dir_path[PATH_MAX];
	snprintf(dir_path, sizeof(dir_path), "%s/%d", proc_root, pid);
	struct stat st;
	if (stat(dir_path, &st) == 0) {
		time_t now = time(NULL);
		if (now >= st.st_mtime) return (int64_t)(now - st.st_mtime);
	}
	return -1;
}

static int cmp_proc_entry(const void *a, const void *b) {
	const hw_edge_proc_entry *pa = (const hw_edge_proc_entry *)a;
	const hw_edge_proc_entry *pb = (const hw_edge_proc_entry *)b;
	return (pa->pid > pb->pid) - (pa->pid < pb->pid);
}

size_t hw_edge_scan_procs(const char *proc_root, hw_edge_proc_entry *out, size_t max_out, int skip_pid) {
	if (!out || max_out == 0) return 0;
	const char *root = (proc_root && proc_root[0]) ? proc_root : "/proc";
	DIR *d = opendir(root);
	if (!d) return 0;

	double sys_up = read_proc_uptime(root);
	size_t count = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && count < max_out) {
		if (!isdigit((unsigned char)de->d_name[0])) continue;
		char *end = NULL;
		long pid_l = strtol(de->d_name, &end, 10);
		if (!end || *end != '\0' || pid_l <= 0 || pid_l > INT_MAX) continue;
		int pid = (int)pid_l;
		if (skip_pid > 0 && pid == skip_pid) continue;

		char path[PATH_MAX];
		char comm[64];
		snprintf(path, sizeof(path), "%s/%d/comm", root, pid);
		int cn = read_small_file(path, comm, sizeof(comm));
		if (cn <= 0) continue;
		while (cn > 0 && (comm[cn - 1] == '\n' || comm[cn - 1] == '\r')) comm[--cn] = '\0';

		char cmdraw[512];
		char cmdline[256];
		cmdline[0] = '\0';
		snprintf(path, sizeof(path), "%s/%d/cmdline", root, pid);
		int cln = read_small_file(path, cmdraw, sizeof(cmdraw));
		if (cln > 0) {
			size_t dst = 0;
			for (int i = 0; i < cln && dst + 1 < sizeof(cmdline); i++) {
				char c = cmdraw[i];
				if (c == '\0') {
					if (i + 1 < cln) cmdline[dst++] = ' ';
				} else {
					cmdline[dst++] = c;
				}
			}
			while (dst > 0 && cmdline[dst - 1] == ' ') dst--;
			cmdline[dst] = '\0';
		}

		if (!proc_matches_service(comm, cmdline)) continue;

		hw_edge_proc_entry *ent = &out[count];
		memset(ent, 0, sizeof(*ent));
		ent->pid = pid;
		copy_str(ent->comm, sizeof(ent->comm), comm);
		copy_str(ent->cmdline, sizeof(ent->cmdline), cmdline);
		ent->threads = 1;
		ent->uptime_s = -1;

		snprintf(path, sizeof(path), "%s/%d/status", root, pid);
		parse_proc_status(path, &ent->rss_bytes, &ent->threads);

		snprintf(path, sizeof(path), "%s/%d/stat", root, pid);
		ent->uptime_s = parse_proc_stat(root, pid, path, sys_up, &ent->cpu_pct);
		count++;
	}
	closedir(d);

	if (count > 1) qsort(out, count, sizeof(out[0]), cmp_proc_entry);
	return count;
}

/* ---------- systemd unit probe (fork + execvp, zero shell) ---------- */

static const char *map_systemd_status(const char *active, const char *sub) {
	if (!active || !active[0]) return "unknown";
	if (strcmp(active, "active") == 0) {
		if (sub && strcmp(sub, "exited") == 0) return "exited";
		return "online";
	}
	if (strcmp(active, "activating") == 0 || strcmp(active, "reloading") == 0) return "starting";
	if (strcmp(active, "deactivating") == 0) return "deactivating";
	if (strcmp(active, "failed") == 0) return "failed";
	if (strcmp(active, "inactive") == 0) return "stopped";
	return active;
}

static int run_cmd_capture(char *const argv[], char *out, size_t cap, int timeout_ms) {
	int fds[2];
	if (pipe(fds) != 0) return -1;
	pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	if (pid == 0) {
		close(fds[0]);
		dup2(fds[1], STDOUT_FILENO);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		close(fds[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);

	size_t used = 0;
	uint64_t deadline = hw_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 2000);
	while (used + 1 < cap) {
		uint64_t now = hw_now_ms();
		int rem = (now < deadline) ? (int)(deadline - now) : 0;
		struct pollfd pfd;
		pfd.fd = fds[0];
		pfd.events = POLLIN;
		pfd.revents = 0;
		int pr = poll(&pfd, 1, rem);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			kill(pid, SIGKILL);
			break;
		}
		ssize_t n = read(fds[0], out + used, cap - 1 - used);
		if (n <= 0) break;
		used += (size_t)n;
	}
	close(fds[0]);
	out[used] = '\0';

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return -1;
	return (int)used;
}

static size_t probe_systemd_units(hw_edge_service_row *rows, size_t max_rows) {
	char *argv[] = {
	    (char *)"systemctl",
	    (char *)"show",
	    (char *)"--no-pager",
	    (char
	         *)"--property=Id,LoadState,ActiveState,SubState,MainPID,NRestarts,MemoryCurrent,ActiveEnterTimestampMonotonic",
	    (char *)"--",
	    (char *)"abulxt-edge-wisp.service",
	    (char *)"holywisp.service",
	    (char *)"holywisp-ci.service",
	    (char *)"edge-mail.service",
	    (char *)"estrogen-email.service",
	    (char *)"hwpk-rclone.service",
	    NULL,
	};
	char buf[16384];
	if (run_cmd_capture(argv, buf, sizeof(buf), 2000) <= 0) return 0;

	uint64_t now_us = hw_now_us();
	size_t count = 0;
	char *p = buf;
	while (*p && count < max_rows) {
		char id[96] = "";
		char load_state[32] = "";
		char active_state[32] = "";
		char sub_state[32] = "";
		int main_pid = 0;
		int restarts = 0;
		uint64_t mem_bytes = 0;
		uint64_t enter_mono_us = 0;

		while (*p) {
			char *nl = strchr(p, '\n');
			if (nl) *nl = '\0';
			if (p[0] == '\0') {
				p = nl ? nl + 1 : p;
				break;
			}
			char *eq = strchr(p, '=');
			if (eq) {
				*eq = '\0';
				const char *k = p;
				const char *v = eq + 1;
				if (strcmp(k, "Id") == 0)
					copy_str(id, sizeof(id), v);
				else if (strcmp(k, "LoadState") == 0)
					copy_str(load_state, sizeof(load_state), v);
				else if (strcmp(k, "ActiveState") == 0)
					copy_str(active_state, sizeof(active_state), v);
				else if (strcmp(k, "SubState") == 0)
					copy_str(sub_state, sizeof(sub_state), v);
				else if (strcmp(k, "MainPID") == 0)
					main_pid = (int)strtol(v, NULL, 10);
				else if (strcmp(k, "NRestarts") == 0)
					restarts = (int)strtol(v, NULL, 10);
				else if (strcmp(k, "MemoryCurrent") == 0) {
					if (isdigit((unsigned char)v[0])) {
						unsigned long long mv = strtoull(v, NULL, 10);
						if (mv != UINT64_MAX) mem_bytes = mv;
					}
				} else if (strcmp(k, "ActiveEnterTimestampMonotonic") == 0) {
					if (isdigit((unsigned char)v[0])) enter_mono_us = strtoull(v, NULL, 10);
				}
			}
			if (!nl) {
				p += strlen(p);
				break;
			}
			p = nl + 1;
		}

		if (!id[0] || strcmp(load_state, "not-found") == 0) continue;

		hw_edge_service_row *r = &rows[count++];
		memset(r, 0, sizeof(*r));
		copy_str(r->unit, sizeof(r->unit), id);
		copy_str(r->name, sizeof(r->name), id);
		size_t nlen = strlen(r->name);
		if (nlen > 8 && strcmp(r->name + nlen - 8, ".service") == 0) r->name[nlen - 8] = '\0';
		copy_str(r->kind, sizeof(r->kind), "systemd");
		copy_str(r->status, sizeof(r->status), map_systemd_status(active_state, sub_state));
		r->pid = main_pid;
		r->restarts = restarts;
		r->rss_bytes = mem_bytes;
		r->threads = 0;
		r->uptime_s = -1;
		if (strcmp(r->status, "online") == 0 && enter_mono_us > 0 && now_us >= enter_mono_us) {
			r->uptime_s = (int64_t)((now_us - enter_mono_us) / 1000000ull);
		}
	}
	return count;
}

/* ---------- Render: holywisp list ---------- */

static hw_tui_pill_kind status_pill_kind(const char *status) {
	if (!status) return HW_TUI_PILL_INFO;
	if (strcmp(status, "online") == 0) return HW_TUI_PILL_VERIFIED;
	if (strcmp(status, "starting") == 0 || strcmp(status, "deactivating") == 0) return HW_TUI_PILL_WARN;
	if (strcmp(status, "failed") == 0 || strcmp(status, "stopped") == 0) return HW_TUI_PILL_ERROR;
	return HW_TUI_PILL_INFO;
}

int hw_edge_render_list(const hw_edge_service_row *rows, size_t n_rows, const hw_edge_site_entry *sites, size_t n_sites,
                        const char *host, const char *scope, const hw_tui_ctx *ctx, int json_mode) {
	FILE *out = (ctx && ctx->out) ? ctx->out : stdout;
	const char *h = (host && host[0]) ? host : "localhost";
	const char *sc = (scope && scope[0]) ? scope : "all";

	if (json_mode) {
		fputs("{\n  \"ok\": true,\n  \"host\": ", out);
		json_write_str(out, h);
		fputs(",\n  \"scope\": ", out);
		json_write_str(out, sc);
		fputs(",\n  \"services\": [", out);
		for (size_t i = 0; i < n_rows; i++) {
			const hw_edge_service_row *r = &rows[i];
			fprintf(out, "%s\n    {\"name\": ", i ? "," : "");
			json_write_str(out, r->name);
			fputs(", \"kind\": ", out);
			json_write_str(out, r->kind);
			fputs(", \"status\": ", out);
			json_write_str(out, r->status);
			fputs(", \"unit\": ", out);
			json_write_str(out, r->unit);
			fprintf(out,
			        ", \"pid\": %d, \"restarts\": %d, \"cpuPct\": %.1f, \"rssBytes\": %llu, \"threads\": %d, "
			        "\"uptimeSeconds\": %lld}",
			        r->pid, r->restarts, r->cpu_pct, (unsigned long long)r->rss_bytes, r->threads,
			        (long long)r->uptime_s);
		}
		if (n_rows > 0) fputs("\n  ", out);
		fputs("],\n  \"sites\": [", out);
		for (size_t i = 0; i < n_sites; i++) {
			const hw_edge_site_entry *s = &sites[i];
			fprintf(out, "%s\n    {\"file\": ", i ? "," : "");
			json_write_str(out, s->file);
			fputs(", \"hosts\": [", out);
			for (size_t j = 0; j < s->host_count; j++) {
				if (j) fputs(", ", out);
				json_write_str(out, s->hosts[j]);
			}
			fputs("]}", out);
		}
		if (n_sites > 0) fputs("\n  ", out);
		fputs("]\n}\n", out);
		return 0;
	}

	char sub[192];
	snprintf(sub, sizeof(sub), "host=%s scope=%s", h, sc);
	hw_tui_section(ctx, "list", sub);
	hw_tui_rule(ctx, 102);

	if (n_rows == 0) {
		fprintf(out, "  %s(no matching holywisp/edge services running)%s\n", hw_tui_dim(ctx), hw_tui_reset(ctx));
	} else {
		if (ctx && ctx->color) fputs(hw_tui_bold(ctx), out);
		hw_tui_print_cell(out, "SERVICE", 24, 0);
		hw_tui_print_cell(out, "STATUS", 14, 0);
		hw_tui_print_cell(out, "PID", 8, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "RST", 4, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "CPU%", 6, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "MEM", 10, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "UPTIME", 11, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "THR", 4, 1);
		fputs("  ", out);
		hw_tui_print_cell(out, "SOURCE", 8, 0);
		if (ctx && ctx->color) fputs(hw_tui_reset(ctx), out);
		fputc('\n', out);
		hw_tui_rule(ctx, 102);

		for (size_t i = 0; i < n_rows; i++) {
			const hw_edge_service_row *r = &rows[i];
			char upper_st[32];
			size_t sl = strlen(r->status);
			if (sl >= sizeof(upper_st)) sl = sizeof(upper_st) - 1;
			for (size_t k = 0; k < sl; k++) upper_st[k] = (char)toupper((unsigned char)r->status[k]);
			upper_st[sl] = '\0';

			char pill[96];
			hw_tui_fmt_pill(ctx, status_pill_kind(r->status), upper_st, pill, sizeof(pill));

			char pid_s[24];
			if (r->pid > 0)
				snprintf(pid_s, sizeof(pid_s), "%d", r->pid);
			else
				copy_str(pid_s, sizeof(pid_s), "-");

			char rst_s[16];
			snprintf(rst_s, sizeof(rst_s), "%d", r->restarts);

			char cpu_s[16];
			snprintf(cpu_s, sizeof(cpu_s), "%.1f%%", r->cpu_pct);

			char mem_s[32];
			hw_tui_fmt_bytes_opt((long long)r->rss_bytes, mem_s, sizeof(mem_s));

			char up_s[32];
			if (r->uptime_s >= 0)
				hw_tui_fmt_duration((long long)r->uptime_s, up_s, sizeof(up_s));
			else
				copy_str(up_s, sizeof(up_s), "-");

			char thr_s[16];
			if (r->threads > 0)
				snprintf(thr_s, sizeof(thr_s), "%d", r->threads);
			else
				copy_str(thr_s, sizeof(thr_s), "-");

			char name_col[160];
			if (ctx && ctx->color) {
				snprintf(name_col, sizeof(name_col), "%s%s%s", hw_tui_cyan(ctx), r->name, hw_tui_reset(ctx));
			} else {
				copy_str(name_col, sizeof(name_col), r->name);
			}

			hw_tui_print_cell(out, name_col, 24, 0);
			hw_tui_print_cell(out, pill, 14, 0);
			hw_tui_print_cell(out, pid_s, 8, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, rst_s, 4, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, cpu_s, 6, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, mem_s, 10, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, up_s, 11, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, thr_s, 4, 1);
			fputs("  ", out);
			hw_tui_print_cell(out, r->kind, 8, 0);
			fputc('\n', out);
		}
	}

	size_t total_hosts = 0;
	for (size_t i = 0; i < n_sites; i++) total_hosts += sites[i].host_count;

	hw_tui_rule(ctx, 102);
	if (n_sites == 0) {
		fprintf(out, "%sActive sites:%s none found in %s\n", hw_tui_dim(ctx), hw_tui_reset(ctx),
		        HW_EDGE_DEFAULT_SITES_DIR);
	} else {
		fprintf(out, "%sActive sites:%s %zu config%s, %zu domain%s", hw_tui_bold(ctx), hw_tui_reset(ctx), n_sites,
		        n_sites == 1 ? "" : "s", total_hosts, total_hosts == 1 ? "" : "s");
		if (total_hosts > 0) {
			fputs(" (", out);
			size_t shown = 0;
			for (size_t i = 0; i < n_sites && shown < 5; i++) {
				for (size_t j = 0; j < sites[i].host_count && shown < 5; j++) {
					if (shown > 0) fputs(", ", out);
					fputs(sites[i].hosts[j], out);
					shown++;
				}
			}
			if (total_hosts > shown) fprintf(out, ", +%zu more", total_hosts - shown);
			fputc(')', out);
		}
		fputc('\n', out);
	}
	return 0;
}

int hw_edge_cmd_list(int argc, char **argv, const char *proc_root_override, const char *sites_dir_override,
                     int skip_systemd, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	int local_only = has_flag(argc, argv, "--local-only");
	int remote_only = has_flag(argc, argv, "--remote-only");
	const char *scope = local_only ? "local" : (remote_only ? "remote" : "all");

	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, out, argc, argv);

	hw_edge_service_row rows[HW_EDGE_MAX_SERVICES];
	size_t n_rows = 0;

	if (!remote_only) {
		const char *proot = (proc_root_override && proc_root_override[0]) ? proc_root_override : "/proc";
		if (!skip_systemd) {
			n_rows = probe_systemd_units(rows, HW_EDGE_MAX_SERVICES);
			for (size_t j = 0; j < n_rows; j++) {
				if (rows[j].pid > 0) {
					char st_path[PATH_MAX];
					snprintf(st_path, sizeof(st_path), "%s/%d/status", proot, rows[j].pid);
					uint64_t rss = 0;
					int thr = 0;
					parse_proc_status(st_path, &rss, &thr);
					if (rows[j].rss_bytes == 0 && rss > 0) rows[j].rss_bytes = rss;
					if (thr > 0) rows[j].threads = thr;
				}
			}
		}
		hw_edge_proc_entry procs[HW_EDGE_MAX_SERVICES];
		size_t n_procs = hw_edge_scan_procs(proc_root_override, procs, HW_EDGE_MAX_SERVICES, (int)getpid());

		for (size_t i = 0; i < n_procs; i++) {
			int merged = 0;
			for (size_t j = 0; j < n_rows; j++) {
				if (rows[j].pid > 0 && rows[j].pid == procs[i].pid) {
					if (procs[i].rss_bytes > 0) rows[j].rss_bytes = procs[i].rss_bytes;
					if (procs[i].threads > 0) rows[j].threads = procs[i].threads;
					if (rows[j].uptime_s < 0 && procs[i].uptime_s >= 0) rows[j].uptime_s = procs[i].uptime_s;
					rows[j].cpu_pct = procs[i].cpu_pct;
					merged = 1;
					break;
				}
			}
			if (!merged && n_rows < HW_EDGE_MAX_SERVICES) {
				hw_edge_service_row *r = &rows[n_rows++];
				memset(r, 0, sizeof(*r));
				const char *disp = procs[i].comm;
				if (strstr(procs[i].cmdline, "edge-mail") != NULL && strcmp(procs[i].comm, "edge-mail") != 0) {
					disp = "edge-mail";
				} else if (strstr(procs[i].cmdline, "estrogen-email") != NULL &&
				           strcmp(procs[i].comm, "estrogen-email") != 0) {
					disp = "estrogen-email";
				} else if (strstr(procs[i].cmdline, "hwpk-rclone") != NULL &&
				           strcmp(procs[i].comm, "hwpk-rclone") != 0) {
					disp = "hwpk-rclone";
				}
				copy_str(r->name, sizeof(r->name), disp);
				copy_str(r->kind, sizeof(r->kind), "process");
				copy_str(r->status, sizeof(r->status), "online");
				r->pid = procs[i].pid;
				r->rss_bytes = procs[i].rss_bytes;
				r->threads = procs[i].threads;
				r->uptime_s = procs[i].uptime_s;
				r->cpu_pct = procs[i].cpu_pct;
			}
		}
	}

	char host[128];
	get_hostname_safe(host, sizeof(host));

	if (!local_only && !proc_root_override && !skip_systemd) {
		const char *edge_host = getenv("HOLYWISP_EDGE_HOST");
		if (!edge_host || !edge_host[0]) edge_host = "edge";
		if (strcmp(host, edge_host) != 0) {
			char *ssh_argv[] = {
			    (char *)"ssh",
			    (char *)"-o",
			    (char *)"BatchMode=yes",
			    (char *)"-o",
			    (char *)"ConnectTimeout=3",
			    (char *)edge_host,
			    (char *)"systemctl show --no-pager "
			            "--property=Id,LoadState,ActiveState,SubState,MainPID,NRestarts,MemoryCurrent "
			            "-- abulxt-edge-wisp.service holywisp.service edge-mail.service estrogen-email.service "
			            "hwpk-rclone.service",
			    NULL,
			};
			char rbuf[16384];
			if (run_cmd_capture(ssh_argv, rbuf, sizeof(rbuf), 4000) > 0) {
				char *p = rbuf;
				while (*p && n_rows < HW_EDGE_MAX_SERVICES) {
					char id[96] = "", load_state[32] = "", active_state[32] = "", sub_state[32] = "";
					int main_pid = 0, restarts = 0;
					uint64_t mem_bytes = 0;
					while (*p) {
						char *nl = strchr(p, '\n');
						if (nl) *nl = '\0';
						if (p[0] == '\0') {
							p = nl ? nl + 1 : p;
							break;
						}
						char *eq = strchr(p, '=');
						if (eq) {
							*eq = '\0';
							const char *k = p, *v = eq + 1;
							if (strcmp(k, "Id") == 0)
								copy_str(id, sizeof(id), v);
							else if (strcmp(k, "LoadState") == 0)
								copy_str(load_state, sizeof(load_state), v);
							else if (strcmp(k, "ActiveState") == 0)
								copy_str(active_state, sizeof(active_state), v);
							else if (strcmp(k, "SubState") == 0)
								copy_str(sub_state, sizeof(sub_state), v);
							else if (strcmp(k, "MainPID") == 0)
								main_pid = (int)strtol(v, NULL, 10);
							else if (strcmp(k, "NRestarts") == 0)
								restarts = (int)strtol(v, NULL, 10);
							else if (strcmp(k, "MemoryCurrent") == 0 && isdigit((unsigned char)v[0])) {
								unsigned long long mv = strtoull(v, NULL, 10);
								if (mv != UINT64_MAX) mem_bytes = mv;
							}
						}
						if (!nl) {
							p += strlen(p);
							break;
						}
						p = nl + 1;
					}
					if (!id[0] || strcmp(load_state, "not-found") == 0) continue;
					hw_edge_service_row *r = &rows[n_rows++];
					memset(r, 0, sizeof(*r));
					copy_str(r->unit, sizeof(r->unit), id);
					size_t nlen = strlen(id);
					if (nlen > 8 && strcmp(id + nlen - 8, ".service") == 0) id[nlen - 8] = '\0';
					snprintf(r->name, sizeof(r->name), "%s:%s", edge_host, id);
					copy_str(r->kind, sizeof(r->kind), edge_host);
					copy_str(r->status, sizeof(r->status), map_systemd_status(active_state, sub_state));
					r->pid = main_pid;
					r->restarts = restarts;
					r->rss_bytes = mem_bytes;
					r->uptime_s = -1;
				}
			}
		}
	}

	hw_edge_site_entry sites[HW_EDGE_MAX_SITES];
	size_t n_sites = remote_only ? 0 : hw_edge_scan_sites(sites_dir_override, sites, HW_EDGE_MAX_SITES);

	return hw_edge_render_list(rows, n_rows, sites, n_sites, host, scope, &ctx, json_mode);
}

/* ---------- Pure-C11 HTTP/HTTPS GET client for /stats ---------- */

static int parse_url(const char *url, int *is_tls, char *host, size_t host_cap, char *port, size_t port_cap, char *path,
                     size_t path_cap) {
	if (!url || !url[0]) return -1;
	const char *p = url;
	if (strncmp(p, "https://", 8) == 0) {
		*is_tls = 1;
		p += 8;
		copy_str(port, port_cap, "443");
	} else if (strncmp(p, "http://", 7) == 0) {
		*is_tls = 0;
		p += 7;
		copy_str(port, port_cap, "80");
	} else {
		return -1;
	}

	const char *slash = strchr(p, '/');
	const char *host_end = slash ? slash : (p + strlen(p));
	const char *colon = NULL;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(host_end - p));
		if (!rb) return -1;
		size_t hlen = (size_t)(rb - (p + 1));
		if (hlen == 0 || hlen >= host_cap) return -1;
		memcpy(host, p + 1, hlen);
		host[hlen] = '\0';
		if (rb + 1 < host_end && rb[1] == ':') colon = rb + 1;
	} else {
		colon = memchr(p, ':', (size_t)(host_end - p));
		const char *hend = colon ? colon : host_end;
		size_t hlen = (size_t)(hend - p);
		if (hlen == 0 || hlen >= host_cap) return -1;
		memcpy(host, p, hlen);
		host[hlen] = '\0';
	}
	if (colon && colon + 1 < host_end) {
		size_t plen = (size_t)(host_end - (colon + 1));
		if (plen == 0 || plen >= port_cap) return -1;
		memcpy(port, colon + 1, plen);
		port[plen] = '\0';
	}
	if (slash && slash[0]) {
		copy_str(path, path_cap, slash);
	} else {
		copy_str(path, path_cap, "/stats");
	}
	return 0;
}

static int connect_with_timeout(const char *host, const char *port, int timeout_ms, char *err, size_t err_cap) {
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;

	struct addrinfo *res = NULL;
	int gai = getaddrinfo(host, port, &hints, &res);
	if (gai != 0) {
		snprintf(err, err_cap, "resolve %s:%s: %s", host, port, gai_strerror(gai));
		return -1;
	}

	int fd = -1;
	int last_err = ECONNREFUSED;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0) {
			last_err = errno;
			continue;
		}
		int flags = fcntl(fd, F_GETFL, 0);
		if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

		int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (rc == 0) break;
		if (errno == EINPROGRESS) {
			struct pollfd pfd;
			pfd.fd = fd;
			pfd.events = POLLOUT;
			pfd.revents = 0;
			int pr = poll(&pfd, 1, timeout_ms);
			if (pr > 0) {
				int so_err = 0;
				socklen_t slen = sizeof(so_err);
				if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) break;
				last_err = so_err ? so_err : ECONNREFUSED;
			} else {
				last_err = (pr == 0) ? ETIMEDOUT : errno;
			}
		} else {
			last_err = errno;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) {
		snprintf(err, err_cap, "connect %s:%s: %s", host, port, strerror(last_err));
		return -1;
	}
	/* Restore blocking mode with read/write timeouts. */
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	struct timeval tv;
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	return fd;
}

static size_t decode_chunked(const char *src, size_t src_len, char *dst, size_t dst_cap) {
	size_t pos = 0;
	size_t out = 0;
	while (pos < src_len) {
		const char *crlf = memchr(src + pos, '\n', src_len - pos);
		if (!crlf) break;
		size_t chunk_sz = (size_t)strtoull(src + pos, NULL, 16);
		pos = (size_t)(crlf - src) + 1;
		if (chunk_sz == 0) break;
		if (pos + chunk_sz > src_len) chunk_sz = src_len - pos;
		size_t copy_n = chunk_sz;
		if (out + copy_n >= dst_cap) copy_n = (dst_cap > 0 && out < dst_cap - 1) ? (dst_cap - 1 - out) : 0;
		if (copy_n > 0) {
			memcpy(dst + out, src + pos, copy_n);
			out += copy_n;
		}
		pos += chunk_sz;
		if (pos < src_len && src[pos] == '\r') pos++;
		if (pos < src_len && src[pos] == '\n') pos++;
	}
	if (dst_cap > 0) dst[out] = '\0';
	return out;
}

int hw_edge_http_get(const char *url, char *body_out, size_t body_cap, int *http_status_out, long *latency_ms_out,
                     char *err_out, size_t err_cap) {
	if (!body_out || body_cap == 0) return -1;
	body_out[0] = '\0';
	if (http_status_out) *http_status_out = 0;
	if (latency_ms_out) *latency_ms_out = 0;

	int is_tls = 0;
	char host[256], port[16], path[512];
	if (parse_url(url, &is_tls, host, sizeof(host), port, sizeof(port), path, sizeof(path)) != 0) {
		snprintf(err_out, err_cap, "invalid URL: %s", url ? url : "(null)");
		return -1;
	}
#if !defined(HW_HAVE_OPENSSL)
	if (is_tls) {
		snprintf(err_out, err_cap, "HTTPS requires OpenSSL build (use http:// or --local PORT)");
		return -1;
	}
#endif

	uint64_t t0 = hw_now_us();
	int fd = connect_with_timeout(host, port, 3000, err_out, err_cap);
	if (fd < 0) return -1;

	char req[1024];
	int req_len = snprintf(req, sizeof(req),
	                       "GET %s HTTP/1.1\r\n"
	                       "Host: %s\r\n"
	                       "User-Agent: holywisp/%s\r\n"
	                       "Accept: application/json\r\n"
	                       "Connection: close\r\n\r\n",
	                       path, host, HW_VERSION);
	if (req_len <= 0 || (size_t)req_len >= sizeof(req)) {
		close(fd);
		snprintf(err_out, err_cap, "request too large");
		return -1;
	}

	size_t raw_cap = body_cap + 4096;
	char *raw = malloc(raw_cap);
	if (!raw) {
		close(fd);
		snprintf(err_out, err_cap, "out of memory");
		return -1;
	}
	size_t raw_len = 0;

#if defined(HW_HAVE_OPENSSL)
	if (is_tls) {
		SSL_CTX *sctx = SSL_CTX_new(TLS_client_method());
		if (!sctx) {
			free(raw);
			close(fd);
			snprintf(err_out, err_cap, "SSL_CTX_new failed");
			return -1;
		}
		SSL_CTX_set_default_verify_paths(sctx);
		SSL *ssl = SSL_new(sctx);
		if (!ssl) {
			SSL_CTX_free(sctx);
			free(raw);
			close(fd);
			snprintf(err_out, err_cap, "SSL_new failed");
			return -1;
		}
		SSL_set_tlsext_host_name(ssl, host);
		SSL_set_fd(ssl, fd);
		if (SSL_connect(ssl) != 1) {
			SSL_free(ssl);
			SSL_CTX_free(sctx);
			free(raw);
			close(fd);
			snprintf(err_out, err_cap, "TLS handshake failed for %s", host);
			return -1;
		}
		int w = SSL_write(ssl, req, req_len);
		if (w <= 0) {
			SSL_free(ssl);
			SSL_CTX_free(sctx);
			free(raw);
			close(fd);
			snprintf(err_out, err_cap, "TLS write failed");
			return -1;
		}
		while (raw_len + 1 < raw_cap) {
			int r = SSL_read(ssl, raw + raw_len, (int)(raw_cap - 1 - raw_len));
			if (r <= 0) break;
			raw_len += (size_t)r;
		}
		SSL_shutdown(ssl);
		SSL_free(ssl);
		SSL_CTX_free(sctx);
	} else
#endif
	{
		size_t sent = 0;
		while (sent < (size_t)req_len) {
			ssize_t w = send(fd, req + sent, (size_t)req_len - sent, 0);
			if (w <= 0) {
				if (w < 0 && errno == EINTR) continue;
				free(raw);
				close(fd);
				snprintf(err_out, err_cap, "HTTP send failed: %s", strerror(errno));
				return -1;
			}
			sent += (size_t)w;
		}
		while (raw_len + 1 < raw_cap) {
			ssize_t r = recv(fd, raw + raw_len, raw_cap - 1 - raw_len, 0);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			raw_len += (size_t)r;
		}
	}
	close(fd);
	raw[raw_len] = '\0';

	if (latency_ms_out) *latency_ms_out = (long)((hw_now_us() - t0) / 1000ull);

	char *hdr_end = strstr(raw, "\r\n\r\n");
	if (!hdr_end) {
		free(raw);
		snprintf(err_out, err_cap, "malformed HTTP response");
		return -1;
	}
	int status = 0;
	if (sscanf(raw, "HTTP/%*d.%*d %d", &status) != 1) {
		free(raw);
		snprintf(err_out, err_cap, "missing HTTP status line");
		return -1;
	}
	if (http_status_out) *http_status_out = status;

	*hdr_end = '\0';
	int is_chunked = str_contains_ci(raw, "transfer-encoding: chunked");
	const char *body = hdr_end + 4;
	size_t blen = raw_len - (size_t)(body - raw);
	if (is_chunked) {
		decode_chunked(body, blen, body_out, body_cap);
	} else {
		if (blen >= body_cap) blen = body_cap - 1;
		memcpy(body_out, body, blen);
		body_out[blen] = '\0';
	}
	free(raw);

	if (status < 200 || status >= 300) {
		snprintf(err_out, err_cap, "HTTP %d from %s", status, url);
		return -1;
	}
	return 0;
}

/* ---------- Minimal JSON extractor for /stats ---------- */

static const char *skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *skip_json_value(const char *p) {
	p = skip_ws(p);
	if (!p || !*p) return p;
	if (*p == '"') {
		p++;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1])
				p += 2;
			else
				p++;
		}
		return (*p == '"') ? p + 1 : p;
	}
	if (*p == '{' || *p == '[') {
		char open_c = *p;
		char close_c = (open_c == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = skip_json_value(p);
				continue;
			}
			if (*p == open_c)
				depth++;
			else if (*p == close_c)
				depth--;
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

static const char *json_find_key(const char *obj, const char *key) {
	const char *p = skip_ws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	while (*p) {
		p = skip_ws(p);
		if (*p == '}' || !*p) return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *kstart = p + 1;
		const char *kend = skip_json_value(p);
		if (kend <= kstart) return NULL;
		size_t cur_len = (size_t)((kend - 1) - kstart);
		p = skip_ws(kend);
		if (*p != ':') return NULL;
		p = skip_ws(p + 1);
		if (cur_len == klen && memcmp(kstart, key, klen) == 0) return p;
		p = skip_json_value(p);
	}
	return NULL;
}

static int json_get_u64(const char *obj, const char *k1, const char *k2, uint64_t *out) {
	const char *v = json_find_key(obj, k1);
	if (!v) return 0;
	if (k2) {
		v = json_find_key(v, k2);
		if (!v) return 0;
	}
	if (!isdigit((unsigned char)*v)) return 0;
	*out = strtoull(v, NULL, 10);
	return 1;
}

static int json_get_u64_3(const char *obj, const char *k1, const char *k2, const char *k3, uint64_t *out) {
	const char *v = json_find_key(obj, k1);
	if (!v) return 0;
	v = json_find_key(v, k2);
	if (!v) return 0;
	v = json_find_key(v, k3);
	if (!v || !isdigit((unsigned char)*v)) return 0;
	*out = strtoull(v, NULL, 10);
	return 1;
}

static int json_get_str(const char *obj, const char *k1, const char *k2, char *out, size_t cap) {
	const char *v = json_find_key(obj, k1);
	if (!v) return 0;
	if (k2) {
		v = json_find_key(v, k2);
		if (!v) return 0;
	}
	if (*v != '"') return 0;
	v++;
	size_t i = 0;
	while (*v && *v != '"' && i + 1 < cap) {
		if (*v == '\\' && v[1]) v++;
		out[i++] = *v++;
	}
	out[i] = '\0';
	return 1;
}

static size_t json_count_array(const char *obj, const char *key) {
	const char *v = json_find_key(obj, key);
	if (!v || *v != '[') return 0;
	v = skip_ws(v + 1);
	if (*v == ']') return 0;
	size_t n = 0;
	while (*v && *v != ']') {
		v = skip_json_value(v);
		n++;
		v = skip_ws(v);
		if (*v == ',') v = skip_ws(v + 1);
	}
	return n;
}

/* ---------- Render: holywisp stats ---------- */

int hw_edge_render_stats(const char *stats_json, const char *source_label, long latency_ms, const hw_tui_ctx *ctx,
                         int json_mode) {
	FILE *out = (ctx && ctx->out) ? ctx->out : stdout;
	if (json_mode) {
		fputs(stats_json ? stats_json : "{}", out);
		size_t n = stats_json ? strlen(stats_json) : 0;
		if (n == 0 || stats_json[n - 1] != '\n') fputc('\n', out);
		return 0;
	}

	uint64_t uptime_s = 0, conn_act = 0, conn_tot = 0, ws_act = 0, wt_act = 0;
	uint64_t st_act = 0, st_tot = 0, bytes_in = 0, bytes_out = 0;
	uint64_t blk_flt = 0, blk_egr = 0, ref_rate = 0, cgroup_b = 0, cgroup_max = 0;
	char ver[64] = HW_VERSION HW_VERSION_SUFFIX;
	char warp_st[32] = "off";

	json_get_u64(stats_json, "uptimeSeconds", NULL, &uptime_s);
	json_get_str(stats_json, "version", NULL, ver, sizeof(ver));
	json_get_u64(stats_json, "connections", "active", &conn_act);
	json_get_u64(stats_json, "connections", "total", &conn_tot);
	json_get_u64_3(stats_json, "connections", "webSocket", "active", &ws_act);
	json_get_u64_3(stats_json, "connections", "webTransport", "active", &wt_act);
	json_get_u64(stats_json, "streams", "active", &st_act);
	json_get_u64(stats_json, "streams", "total", &st_tot);
	json_get_u64(stats_json, "bytes", "in", &bytes_in);
	json_get_u64(stats_json, "bytes", "out", &bytes_out);
	json_get_u64(stats_json, "blocked", "filter", &blk_flt);
	json_get_u64(stats_json, "blocked", "egress", &blk_egr);
	json_get_u64(stats_json, "refused", "connectionRate", &ref_rate);
	json_get_u64(stats_json, "memory", "cgroupBytes", &cgroup_b);
	json_get_u64(stats_json, "memory", "cgroupMaxBytes", &cgroup_max);
	json_get_str(stats_json, "warpState", "state", warp_st, sizeof(warp_st));
	size_t workers = json_count_array(stats_json, "workers");

	char sub[256];
	snprintf(sub, sizeof(sub), "%s (%ld ms)", source_label ? source_label : "local", latency_ms);
	hw_tui_section(ctx, "stats", sub);
	hw_tui_rule(ctx, 76);

	char pill[96], buf[256], up_s[32], in_s[32], out_s[32];
	hw_tui_fmt_pill(ctx, HW_TUI_PILL_VERIFIED, "LIVE", pill, sizeof(pill));
	snprintf(buf, sizeof(buf), "%s  holywisp %s  (%zu worker%s)", pill, ver, workers, workers == 1 ? "" : "s");
	hw_tui_kv(ctx, "status", buf);

	hw_tui_fmt_duration((long long)uptime_s, up_s, sizeof(up_s));
	hw_tui_kv(ctx, "uptime", up_s);

	snprintf(buf, sizeof(buf), "%llu active / %llu total  (ws=%llu, wt=%llu)", (unsigned long long)conn_act,
	         (unsigned long long)conn_tot, (unsigned long long)ws_act, (unsigned long long)wt_act);
	hw_tui_kv(ctx, "connections", buf);

	snprintf(buf, sizeof(buf), "%llu active / %llu total", (unsigned long long)st_act, (unsigned long long)st_tot);
	hw_tui_kv(ctx, "streams", buf);

	hw_tui_fmt_bytes(bytes_in, in_s, sizeof(in_s));
	hw_tui_fmt_bytes(bytes_out, out_s, sizeof(out_s));
	snprintf(buf, sizeof(buf), "in %s  /  out %s", in_s, out_s);
	hw_tui_kv(ctx, "traffic", buf);

	snprintf(buf, sizeof(buf), "filter=%llu  egress=%llu  rate-refused=%llu", (unsigned long long)blk_flt,
	         (unsigned long long)blk_egr, (unsigned long long)ref_rate);
	hw_tui_kv(ctx, "guard", buf);

	hw_tui_kv(ctx, "warp", warp_st);

	if (cgroup_b > 0) {
		char cur_s[32];
		hw_tui_fmt_bytes(cgroup_b, cur_s, sizeof(cur_s));
		if (cgroup_max > 0) {
			char max_s[32], bar[128];
			hw_tui_fmt_bytes(cgroup_max, max_s, sizeof(max_s));
			double ratio = (double)cgroup_b / (double)cgroup_max;
			hw_tui_fmt_bar(ctx, ratio, 16, bar, sizeof(bar));
			snprintf(buf, sizeof(buf), "%s / %s  %s", cur_s, max_s, bar);
		} else {
			copy_str(buf, sizeof(buf), cur_s);
		}
		hw_tui_kv(ctx, "memory", buf);
	}
	hw_tui_rule(ctx, 76);
	return 0;
}

int hw_edge_cmd_stats(int argc, char **argv, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *url_opt = get_opt(argc, argv, "--url");
	const char *local_port = get_opt(argc, argv, "--local");

	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, out, argc, argv);
	FILE *fp = ctx.out;

	char urls[4][256];
	size_t n_urls = 0;

	if (local_port && local_port[0]) {
		snprintf(urls[n_urls++], sizeof(urls[0]), "http://127.0.0.1:%s/stats", local_port);
	} else if (url_opt && url_opt[0]) {
		copy_str(urls[n_urls++], sizeof(urls[0]), url_opt);
	} else {
		const char *env_url = getenv("HOLYWISP_STATS_URL");
		if (env_url && env_url[0]) {
			copy_str(urls[n_urls++], sizeof(urls[0]), env_url);
		} else {
			copy_str(urls[n_urls++], sizeof(urls[0]), "http://127.0.0.1:6001/stats");
			copy_str(urls[n_urls++], sizeof(urls[0]), "http://127.0.0.1:8080/stats");
			copy_str(urls[n_urls++], sizeof(urls[0]), "http://127.0.0.1:4000/stats");
			copy_str(urls[n_urls++], sizeof(urls[0]), "http://127.0.0.1:80/stats");
		}
	}

	char *body = malloc(262144);
	if (!body) return 1;
	char last_err[256] = "no stats endpoint reachable";
	int status = 0;
	long latency_ms = 0;
	const char *hit_url = NULL;

	for (size_t i = 0; i < n_urls; i++) {
		if (hw_edge_http_get(urls[i], body, 262144, &status, &latency_ms, last_err, sizeof(last_err)) == 0) {
			hit_url = urls[i];
			break;
		}
	}

	if (!hit_url) {
		if (json_mode) {
			fputs("{\"ok\": false, \"error\": ", fp);
			json_write_str(fp, last_err);
			fputs("}\n", fp);
		} else {
			hw_tui_error(&ctx, "holywisp stats", last_err,
			             "pass --local <PORT> or --url http://127.0.0.1:<PORT>/stats");
		}
		free(body);
		return 1;
	}

	int rc = hw_edge_render_stats(body, hit_url, latency_ms, &ctx, json_mode);
	free(body);
	return rc;
}

/* ---------- holywisp version ---------- */

int hw_edge_cmd_version(int argc, char **argv, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, out, argc, argv);
	FILE *fp = ctx.out;

#if defined(HW_HAVE_OPENSSL)
	int cap_openssl = 1;
#else
	int cap_openssl = 0;
#endif
#if defined(HW_HAVE_CURL)
	int cap_curl = 1;
#else
	int cap_curl = 0;
#endif
#if defined(HW_WITH_LUAU_UPSTREAM)
	int cap_luau = 1;
#else
	int cap_luau = 0;
#endif
#if defined(__linux__)
	const char *os_name = "linux";
#elif defined(__APPLE__)
	const char *os_name = "darwin";
#else
	const char *os_name = "posix";
#endif
#if defined(__x86_64__)
	const char *arch_name = "x86_64";
#elif defined(__aarch64__)
	const char *arch_name = "aarch64";
#else
	const char *arch_name = "unknown";
#endif

	char ver[96];
	snprintf(ver, sizeof(ver), "%s%s", HW_VERSION, HW_VERSION_SUFFIX);

	if (json_mode) {
		fputs("{\"version\": ", fp);
		json_write_str(fp, ver);
		fputs(", \"platform\": ", fp);
		char plat[64];
		snprintf(plat, sizeof(plat), "%s/%s", os_name, arch_name);
		json_write_str(fp, plat);
		fprintf(fp,
		        ", \"capabilities\": {\"zeroJsCli\": true, \"webTransport\": true, \"openssl\": %s, \"curl\": %s, "
		        "\"luauUpstream\": %s}}\n",
		        cap_openssl ? "true" : "false", cap_curl ? "true" : "false", cap_luau ? "true" : "false");
		return 0;
	}

	hw_tui_section(&ctx, "version", ver);
	hw_tui_rule(&ctx, 64);
	char plat[64];
	snprintf(plat, sizeof(plat), "%s/%s", os_name, arch_name);
	hw_tui_kv(&ctx, "platform", plat);

	char caps[256];
	snprintf(caps, sizeof(caps), "zero-js-cli, webtransport%s%s%s", cap_openssl ? ", openssl" : "",
	         cap_curl ? ", curl" : "", cap_luau ? ", luau-upstream" : "");
	hw_tui_kv(&ctx, "capabilities", caps);
	return 0;
}

/* ---------- holywisp completion [bash|zsh|fish] ---------- */

int hw_edge_cmd_completion(int argc, char **argv, FILE *out) {
	FILE *fp = out ? out : stdout;
	const char *shell = "bash";
	for (int i = 2; i < argc; i++) {
		if (argv[i][0] != '-') {
			shell = argv[i];
			break;
		}
	}

	if (strcmp(shell, "bash") == 0) {
		fputs("# holywisp bash completion (native C11)\n"
		      "_holywisp_complete() {\n"
		      "  local cur prev cmds\n"
		      "  cur=\"${COMP_WORDS[COMP_CWORD]}\"\n"
		      "  prev=\"${COMP_WORDS[COMP_CWORD-1]}\"\n"
		      "  cmds=\"list stats pm cold version urls links whoami enable disable build dev preview bake "
		      "completion vendor-update vault-invite env ci mcp audit anomalies libs test cf domain filter "
		      "graph rbac site update self-update add remove auth backup backups deploy-static install pack "
		      "pkg pm-build pm-deploy pm-verify publish run\"\n"
		      "  if [[ ${COMP_CWORD} -eq 1 ]]; then\n"
		      "    COMPREPLY=( $(compgen -W \"${cmds}\" -- \"${cur}\") )\n"
		      "    return 0\n"
		      "  fi\n"
		      "  case \"${COMP_WORDS[1]}\" in\n"
		      "    env)\n"
		      "      if [[ ${COMP_CWORD} -eq 2 ]]; then\n"
		      "        COMPREPLY=( $(compgen -W \"profiles up enter create list exec ssh url destroy snapshot "
		      "export import capacity\" -- \"${cur}\") )\n"
		      "      else\n"
		      "        COMPREPLY=( $(compgen -f -- \"${cur}\") )\n"
		      "      fi ;;\n"
		      "    list)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --local-only --remote-only --color --no-color\" -- "
		      "\"${cur}\") ) ;;\n"
		      "    stats)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --url --local --color --no-color\" -- \"${cur}\") ) ;;\n"
		      "    completion)\n"
		      "      COMPREPLY=( $(compgen -W \"bash zsh fish\" -- \"${cur}\") ) ;;\n"
		      "    urls|links|whoami|version)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --color --no-color\" -- \"${cur}\") ) ;;\n"
		      "    *)\n"
		      "      COMPREPLY=( $(compgen -f -- \"${cur}\") ) ;;\n"
		      "  esac\n"
		      "}\n"
		      "complete -F _holywisp_complete holywisp\n",
		      fp);
		return 0;
	}

	if (strcmp(shell, "zsh") == 0) {
		fputs("#compdef holywisp\n"
		      "# holywisp zsh completion (native C11)\n"
		      "_holywisp() {\n"
		      "  local -a subcmds env_cmds\n"
		      "  subcmds=(\n"
		      "    'list:List running holywisp/edge services and active sites'\n"
		      "    'stats:Show live /stats telemetry dashboard'\n"
		      "    'pm:Package manager commands'\n"
		      "    'cold:Cold-copy LUKS backup commands'\n"
		      "    'version:Print version and compiled capabilities'\n"
		      "    'urls:List live HTTPS site URLs'\n"
		      "    'links:Alias for urls'\n"
		      "    'whoami:Show current user, host, and SSH identity'\n"
		      "    'enable:Enable a site config in sites-enabled'\n"
		      "    'disable:Disable a site config in sites-enabled'\n"
		      "    'build:Bundle static web assets'\n"
		      "    'dev:Start local dev server'\n"
		      "    'preview:Preview built static assets'\n"
		      "    'bake:Run prebake manifest pipeline'\n"
		      "    'completion:Generate shell completion script'\n"
		      "    'vendor-update:Update vendor data'\n"
		      "    'vault-invite:Create a vault invite code'\n"
		      "    'env:Manage dev environments'\n"
		      "    'ci:CI engine commands'\n"
		      "    'mcp:Start C11 MCP stdio server'\n"
		      "    'audit:Inspect audit logs'\n"
		      "    'anomalies:Scan attack/error/PSI anomalies'\n"
		      "    'libs:Inspect loaded .so app libraries'\n"
		      "    'test:Run test suites'\n"
		      "    'cf:Cloudflare DNS/Workers/Pages commands'\n"
		      "    'domain:Manage domains'\n"
		      "    'filter:Check Holt web filters'\n"
		      "    'graph:Render telemetry graphs'\n"
		      "    'rbac:Tiered edge RBAC client'\n"
		      "    'site:Manage sites'\n"
		      "    'update:Update holywisp binary'\n"
		      "    'self-update:Update holywisp binary'\n"
		      "    'add:Install a package'\n"
		      "    'remove:Remove a package'\n"
		      "    'auth:Registry authentication'\n"
		      "    'backup:Create a backup'\n"
		      "    'backups:List backups'\n"
		      "    'deploy-static:Deploy static directory'\n"
		      "    'install:Install dependencies'\n"
		      "    'pack:Create package tarball'\n"
		      "    'pkg:Package utilities'\n"
		      "    'pm-build:Build pm.eli.gift'\n"
		      "    'pm-deploy:Deploy pm.eli.gift'\n"
		      "    'pm-verify:Verify pm.eli.gift'\n"
		      "    'publish:Publish package'\n"
		      "    'run:Run a script'\n"
		      "  )\n"
		      "  env_cmds=(profiles up enter create list exec ssh url destroy snapshot export import capacity)\n"
		      "  if (( CURRENT == 2 )); then\n"
		      "    _describe 'command' subcmds\n"
		      "    return\n"
		      "  fi\n"
		      "  case $words[2] in\n"
		      "    env) (( CURRENT == 3 )) && _values 'env subcommand' $env_cmds || _files ;;\n"
		      "    list) _arguments '--json[JSON output]' '--local-only[Local only]' '--remote-only[Remote only]' "
		      "'--color[Force color]' '--no-color[Disable color]' ;;\n"
		      "    stats) _arguments '--json[JSON output]' '--url[Stats URL]:url:' '--local[Loopback port]:port:' "
		      "'--color[Force color]' '--no-color[Disable color]' ;;\n"
		      "    completion) _values 'shell' bash zsh fish ;;\n"
		      "    *) _files ;;\n"
		      "  esac\n"
		      "}\n"
		      "compdef _holywisp holywisp\n",
		      fp);
		return 0;
	}

	if (strcmp(shell, "fish") == 0) {
		fputs("# holywisp fish completion (native C11)\n"
		      "complete -c holywisp -f\n"
		      "complete -c holywisp -n '__fish_use_subcommand' -a 'list stats pm cold version urls links whoami "
		      "enable disable build dev preview bake completion vendor-update vault-invite env ci mcp audit "
		      "anomalies libs test cf domain filter graph rbac site update self-update add remove auth backup "
		      "backups deploy-static install pack pkg pm-build pm-deploy pm-verify publish run'\n"
		      "complete -c holywisp -n '__fish_seen_subcommand_from env' -a 'profiles up enter create list exec "
		      "ssh url destroy snapshot export import capacity'\n"
		      "complete -c holywisp -n '__fish_seen_subcommand_from completion' -a 'bash zsh fish'\n"
		      "complete -c holywisp -n '__fish_seen_subcommand_from list' -l json -l local-only -l remote-only\n"
		      "complete -c holywisp -n '__fish_seen_subcommand_from stats' -l json -l url -l local\n",
		      fp);
		return 0;
	}

	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, stderr, argc, argv);
	char msg[128];
	snprintf(msg, sizeof(msg), "unsupported shell '%s'", shell);
	hw_tui_error(&ctx, "holywisp completion", msg, "supported shells: bash, zsh, fish");
	return 2;
}

/* ---------- holywisp whoami ---------- */

int hw_edge_cmd_whoami(int argc, char **argv, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, out, argc, argv);
	FILE *fp = ctx.out;

	uid_t uid = geteuid();
	gid_t gid = getegid();
	struct passwd *pw = getpwuid(uid);
	const char *user = (pw && pw->pw_name) ? pw->pw_name : getenv("USER");
	if (!user || !user[0]) user = "unknown";

	char host[128];
	get_hostname_safe(host, sizeof(host));

	const char *ssh_conn = getenv("SSH_CONNECTION");
	const char *ssh_client = getenv("SSH_CLIENT");
	const char *ssh_tty = getenv("SSH_TTY");
	const char *ssh_peer = (ssh_conn && ssh_conn[0]) ? ssh_conn : ((ssh_client && ssh_client[0]) ? ssh_client : "");

	if (json_mode) {
		fputs("{\"ok\": true, \"user\": ", fp);
		json_write_str(fp, user);
		fprintf(fp, ", \"uid\": %u, \"gid\": %u, \"isRoot\": %s, \"host\": ", (unsigned)uid, (unsigned)gid,
		        uid == 0 ? "true" : "false");
		json_write_str(fp, host);
		fputs(", \"ssh\": ", fp);
		if (ssh_peer[0])
			json_write_str(fp, ssh_peer);
		else
			fputs("null", fp);
		fputs(", \"sshTty\": ", fp);
		if (ssh_tty && ssh_tty[0])
			json_write_str(fp, ssh_tty);
		else
			fputs("null", fp);
		fputs("}\n", fp);
		return 0;
	}

	char sub[192];
	snprintf(sub, sizeof(sub), "%s@%s", user, host);
	hw_tui_section(&ctx, "whoami", sub);
	hw_tui_rule(&ctx, 64);

	char pill[96], ubuf[160];
	hw_tui_fmt_pill(&ctx, uid == 0 ? HW_TUI_PILL_WARN : HW_TUI_PILL_INFO, uid == 0 ? "ROOT" : "USER", pill,
	                sizeof(pill));
	snprintf(ubuf, sizeof(ubuf), "%s (uid=%u gid=%u) %s", user, (unsigned)uid, (unsigned)gid, pill);
	hw_tui_kv(&ctx, "user", ubuf);
	hw_tui_kv(&ctx, "host", host);
	hw_tui_kv(&ctx, "ssh", ssh_peer[0] ? ssh_peer : "local session");
	if (ssh_tty && ssh_tty[0]) hw_tui_kv(&ctx, "tty", ssh_tty);
	return 0;
}

/* ---------- holywisp urls / links ---------- */

int hw_edge_cmd_urls(int argc, char **argv, const char *sites_dir_override, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *filter = NULL;
	for (int i = 2; i < argc; i++) {
		if (argv[i][0] != '-') {
			filter = argv[i];
			break;
		}
	}

	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, out, argc, argv);
	FILE *fp = ctx.out;

	const char *dir = (sites_dir_override && sites_dir_override[0]) ? sites_dir_override : getenv("HOLYWISP_SITES_DIR");
	if (!dir || !dir[0]) dir = HW_EDGE_DEFAULT_SITES_DIR;

	hw_edge_site_entry sites[HW_EDGE_MAX_SITES];
	size_t n_sites = hw_edge_scan_sites(dir, sites, HW_EDGE_MAX_SITES);

	/* Flatten and apply optional filter. */
	size_t total = 0;
	for (size_t i = 0; i < n_sites; i++) {
		for (size_t j = 0; j < sites[i].host_count; j++) {
			if (!filter || str_contains_ci(sites[i].hosts[j], filter) || str_contains_ci(sites[i].file, filter)) {
				total++;
			}
		}
	}

	if (json_mode) {
		fputs("{\n  \"ok\": true,\n  \"dir\": ", fp);
		json_write_str(fp, dir);
		fprintf(fp, ",\n  \"count\": %zu,\n  \"urls\": [", total);
		size_t emitted = 0;
		for (size_t i = 0; i < n_sites; i++) {
			for (size_t j = 0; j < sites[i].host_count; j++) {
				const char *h = sites[i].hosts[j];
				if (filter && !str_contains_ci(h, filter) && !str_contains_ci(sites[i].file, filter)) continue;
				char url[256];
				snprintf(url, sizeof(url), "https://%s", h);
				fprintf(fp, "%s\n    {\"host\": ", emitted ? "," : "");
				json_write_str(fp, h);
				fputs(", \"url\": ", fp);
				json_write_str(fp, url);
				fputs(", \"site\": ", fp);
				json_write_str(fp, sites[i].file);
				fputc('}', fp);
				emitted++;
			}
		}
		if (emitted > 0) fputs("\n  ", fp);
		fputs("]\n}\n", fp);
		return 0;
	}

	char sub[192];
	snprintf(sub, sizeof(sub), "%zu live URL%s (%s)", total, total == 1 ? "" : "s", dir);
	hw_tui_section(&ctx, "urls", sub);
	hw_tui_rule(&ctx, 76);

	if (total == 0) {
		fprintf(fp, "  %s(no server_name entries found)%s\n", hw_tui_dim(&ctx), hw_tui_reset(&ctx));
		return 0;
	}

	for (size_t i = 0; i < n_sites; i++) {
		for (size_t j = 0; j < sites[i].host_count; j++) {
			const char *h = sites[i].hosts[j];
			if (filter && !str_contains_ci(h, filter) && !str_contains_ci(sites[i].file, filter)) continue;
			char url[256];
			snprintf(url, sizeof(url), "https://%s", h);
			char link[512];
			hw_tui_fmt_link(&ctx, url, url, 0, link, sizeof(link));
			fputs("  ", fp);
			hw_tui_print_cell(fp, link, 44, 0);
			fprintf(fp, "  %s%s%s\n", hw_tui_dim(&ctx), sites[i].file, hw_tui_reset(&ctx));
		}
	}
	return 0;
}

/* ---------- In-process C11 hw_ops_* CLI wrappers ---------- */

static void buf_append_str(hw_buf *b, const char *s) {
	if (s && s[0]) (void)hw_buf_append(b, s, strlen(s));
}

static int json_get_str_unescaped(const char *obj, const char *key, char *out, size_t cap) {
	if (!obj || !key || !out || cap == 0) return 0;
	const char *v = json_find_key(obj, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t i = 0;
	while (*v && *v != '"' && i + 1 < cap) {
		if (*v == '\\' && v[1]) {
			v++;
			switch (*v) {
			case 'n':
				out[i++] = '\n';
				break;
			case 'r':
				out[i++] = '\r';
				break;
			case 't':
				out[i++] = '\t';
				break;
			case '\\':
				out[i++] = '\\';
				break;
			case '"':
				out[i++] = '"';
				break;
			case '/':
				out[i++] = '/';
				break;
			default:
				out[i++] = *v;
				break;
			}
			v++;
		} else {
			out[i++] = *v++;
		}
	}
	out[i] = '\0';
	return 1;
}

static void json_buf_print_field_or_raw(FILE *out, const char *json, const char *field, const char *header,
                                        int json_mode) {
	const char *txt = (json && json[0]) ? json : "{}";
	if (json_mode) {
		fputs(txt, out);
		size_t n = strlen(txt);
		if (n == 0 || txt[n - 1] != '\n') fputc('\n', out);
		return;
	}
	char val[16384];
	if (field && json_get_str_unescaped(txt, field, val, sizeof(val))) {
		if (header && header[0]) fprintf(out, "%s\n", header);
		fputs(val, out);
		size_t vl = strlen(val);
		if (vl == 0 || val[vl - 1] != '\n') fputc('\n', out);
		return;
	}
	fputs(txt, out);
	size_t n = strlen(txt);
	if (n == 0 || txt[n - 1] != '\n') fputc('\n', out);
}

static int run_ops_graph_cli(int argc, char **argv) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *mode = "all";
	const char *win = get_opt(argc, argv, "--window");
	const char *url = get_opt(argc, argv, "--url");
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--window") == 0 || strcmp(argv[i], "--url") == 0 || strcmp(argv[i], "--width") == 0 ||
		    strcmp(argv[i], "--height") == 0 || strcmp(argv[i], "--watch") == 0) {
			i++;
			continue;
		}
		if (argv[i][0] != '-') {
			mode = argv[i];
			break;
		}
	}
	hw_buf args;
	hw_buf_init(&args);
	buf_append_str(&args, "{\"mode\":");
	hw_dt_buf_append_json_str(&args, mode);
	if (win && win[0]) {
		buf_append_str(&args, ",\"window\":");
		hw_dt_buf_append_json_str(&args, win);
	}
	if (url && url[0]) {
		buf_append_str(&args, ",\"url\":");
		hw_dt_buf_append_json_str(&args, url);
	}
	buf_append_str(&args, "}");
	(void)hw_buf_append_u8(&args, '\0');

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = hw_ops_graph((const char *)hw_buf_head(&args), &out, &is_err);
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), "formatted", NULL, json_mode);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_audit_cli(int argc, char **argv) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *lines = get_opt(argc, argv, "--lines");
	const char *days = get_opt(argc, argv, "--days");
	const char *action = get_opt(argc, argv, "--action");
	const char *user = get_opt(argc, argv, "--user");

	hw_buf args;
	hw_buf_init(&args);
	buf_append_str(&args, "{");
	int first = 1;
	if (lines && lines[0]) {
		char nbuf[32];
		snprintf(nbuf, sizeof(nbuf), "\"lines\":%ld", strtol(lines, NULL, 10));
		buf_append_str(&args, nbuf);
		first = 0;
	}
	if (days && days[0]) {
		char nbuf[32];
		snprintf(nbuf, sizeof(nbuf), "%s\"sinceDays\":%ld", first ? "" : ",", strtol(days, NULL, 10));
		buf_append_str(&args, nbuf);
		first = 0;
	}
	if (action && action[0]) {
		buf_append_str(&args, first ? "\"action\":" : ",\"action\":");
		hw_dt_buf_append_json_str(&args, action);
		first = 0;
	}
	if (user && user[0]) {
		buf_append_str(&args, first ? "\"user\":" : ",\"user\":");
		hw_dt_buf_append_json_str(&args, user);
		first = 0;
	}
	buf_append_str(&args, "}");
	(void)hw_buf_append_u8(&args, '\0');

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = hw_ops_audit((const char *)hw_buf_head(&args), &out, &is_err);
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), "table", "Audit Log:", json_mode);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_anomalies_cli(int argc, char **argv) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *since = get_opt(argc, argv, "--since");
	int persist = has_flag(argc, argv, "--persist");

	hw_buf args;
	hw_buf_init(&args);
	buf_append_str(&args, "{");
	int first = 1;
	if (since && since[0]) {
		buf_append_str(&args, "\"since\":");
		hw_dt_buf_append_json_str(&args, since);
		first = 0;
	}
	if (persist) {
		buf_append_str(&args, first ? "\"persistAudit\":true" : ",\"persistAudit\":true");
	}
	buf_append_str(&args, "}");
	(void)hw_buf_append_u8(&args, '\0');

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = hw_ops_anomalies((const char *)hw_buf_head(&args), &out, &is_err);
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), "formatted", NULL, json_mode);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_libs_cli(int argc, char **argv) {
	int json_mode = has_flag(argc, argv, "--json");
	int no_probe = has_flag(argc, argv, "--no-probe");
	const char *args = no_probe ? "{\"checkEndpoints\":false}" : "{\"checkEndpoints\":true}";

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = hw_ops_libs_health(args, &out, &is_err);
	const char *txt = (const char *)hw_buf_head(&out);
	char hdr[192] = "Loaded App Libraries:";
	if (!json_mode && txt) {
		char hname[96] = "edge";
		uint64_t pid = 0;
		json_get_str(txt, "host", NULL, hname, sizeof(hname));
		json_get_u64(txt, "mainPid", NULL, &pid);
		if (pid > 0)
			snprintf(hdr, sizeof(hdr), "Loaded App Libraries on %s (PID %llu):", hname, (unsigned long long)pid);
		else
			snprintf(hdr, sizeof(hdr), "Loaded App Libraries on %s:", hname);
	}
	json_buf_print_field_or_raw(stdout, txt, "table", hdr, json_mode);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_filter_cli(int argc, char **argv) {
	const char *op = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "check";
	hw_buf args;
	hw_buf_init(&args);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = -1;

	if (strcmp(op, "bulkcheck") == 0) {
		hw_buf urls;
		hw_buf_init(&urls);
		int first = 1;
		for (int i = 3; i < argc; i++) {
			if (argv[i][0] == '-') continue;
			if (!first) buf_append_str(&urls, "\n");
			buf_append_str(&urls, argv[i]);
			first = 0;
		}
		(void)hw_buf_append_u8(&urls, '\0');
		buf_append_str(&args, "{\"urls\":");
		hw_dt_buf_append_json_str(&args, (const char *)hw_buf_head(&urls));
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		hw_buf_free(&urls);
		rc = hw_ops_filter_bulkcheck((const char *)hw_buf_head(&args), &out, &is_err);
	} else {
		const char *target = (strcmp(op, "check") == 0) ? ((argc >= 4) ? argv[3] : "") : op;
		buf_append_str(&args, "{\"url\":");
		hw_dt_buf_append_json_str(&args, target);
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_filter_check((const char *)hw_buf_head(&args), &out, &is_err);
	}
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_cf_cli(int argc, char **argv) {
	const char *op = (argc >= 3) ? argv[2] : "status";
	int dry_run = has_flag(argc, argv, "--dry-run");
	hw_buf args;
	hw_buf_init(&args);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = -1;

	if (strcmp(op, "sync-creds") == 0) {
		buf_append_str(&args, dry_run ? "{\"dryRun\":true}" : "{}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_cf_sync_creds((const char *)hw_buf_head(&args), &out, &is_err);
	} else if (strcmp(op, "pages") == 0) {
		const char *dir = get_opt(argc, argv, "--dir");
		const char *proj = get_opt(argc, argv, "--project");
		if (!dir && argc >= 4 && argv[3][0] != '-') dir = argv[3];
		if (!dir && !proj) {
			rc = hw_ops_cf_pages_list("{}", &out, &is_err);
		} else {
			buf_append_str(&args, "{\"dir\":");
			hw_dt_buf_append_json_str(&args, dir ? dir : "");
			buf_append_str(&args, ",\"projectName\":");
			hw_dt_buf_append_json_str(&args, proj ? proj : "");
			buf_append_str(&args, dry_run ? ",\"dryRun\":true}" : "}");
			(void)hw_buf_append_u8(&args, '\0');
			rc = hw_ops_cf_pages((const char *)hw_buf_head(&args), &out, &is_err);
		}
	} else if (strcmp(op, "cutover") == 0) {
		const char *host = (argc >= 4 && argv[3][0] != '-') ? argv[3] : get_opt(argc, argv, "--name");
		buf_append_str(&args, "{\"hostname\":");
		hw_dt_buf_append_json_str(&args, host ? host : "");
		buf_append_str(&args, dry_run ? ",\"dryRun\":true}" : "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_cf_cutover((const char *)hw_buf_head(&args), &out, &is_err);
	} else if (strcmp(op, "deploy") == 0) {
		const char *dir = (argc >= 4 && argv[3][0] != '-') ? argv[3] : get_opt(argc, argv, "--dir");
		buf_append_str(&args, "{\"dir\":");
		hw_dt_buf_append_json_str(&args, dir ? dir : ".");
		buf_append_str(&args, dry_run ? ",\"dryRun\":true}" : "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_cf_deploy((const char *)hw_buf_head(&args), &out, &is_err);
	} else if (strcmp(op, "status") == 0) {
		rc = hw_ops_cf_deployment_status("{}", &out, &is_err);
	} else {
		buf_append_str(&args, "{\"action\":\"list\"}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_cf_dns((const char *)hw_buf_head(&args), &out, &is_err);
	}
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_test_cli(int argc, char **argv) {
	int list_mode = has_flag(argc, argv, "--list");
	const char *target = NULL;
	const char *suite = get_opt(argc, argv, "--suite");
	const char *filter = get_opt(argc, argv, "--filter");
	const char *worktree = get_opt(argc, argv, "--worktree");
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--suite") == 0 || strcmp(argv[i], "--filter") == 0 || strcmp(argv[i], "--worktree") == 0 ||
		    strcmp(argv[i], "--concurrency") == 0 || strcmp(argv[i], "--parallel") == 0) {
			i++;
			continue;
		}
		if (argv[i][0] != '-') {
			target = argv[i];
			break;
		}
	}
	hw_buf args;
	hw_buf_init(&args);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = -1;

	if (list_mode) {
		buf_append_str(&args, "{");
		if (target) {
			buf_append_str(&args, "\"project\":");
			hw_dt_buf_append_json_str(&args, target);
		}
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_test_list((const char *)hw_buf_head(&args), &out, &is_err);
	} else if (!suite && !filter && !worktree &&
	           (!target || strcmp(target, "quick") == 0 || strcmp(target, "core") == 0 || strcmp(target, "edge") == 0 ||
	            strcmp(target, "apps") == 0 || strcmp(target, "web") == 0 || strcmp(target, "mcp") == 0 ||
	            strcmp(target, "all") == 0)) {
		buf_append_str(&args, "{\"suite\":");
		hw_dt_buf_append_json_str(&args, target ? target : "quick");
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_test_suite((const char *)hw_buf_head(&args), &out, &is_err);
	} else {
		buf_append_str(&args, "{\"project\":");
		hw_dt_buf_append_json_str(&args, target ? target : "holywisp");
		if (suite) {
			buf_append_str(&args, ",\"suite\":");
			hw_dt_buf_append_json_str(&args, suite);
		}
		if (filter) {
			buf_append_str(&args, ",\"filter\":");
			hw_dt_buf_append_json_str(&args, filter);
		}
		if (worktree) {
			buf_append_str(&args, ",\"worktreePath\":");
			hw_dt_buf_append_json_str(&args, worktree);
		}
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_ops_test((const char *)hw_buf_head(&args), &out, &is_err);
	}
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_rbac_cli(int argc, char **argv) {
	const char *action = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "whoami";
	const char *host = get_opt(argc, argv, "--host");
	const char *principal = get_opt(argc, argv, "--principal");
	const char *domain = get_opt(argc, argv, "--domain");

	hw_buf args;
	hw_buf_init(&args);
	buf_append_str(&args, "{\"action\":");
	hw_dt_buf_append_json_str(&args, action);
	if (host) {
		buf_append_str(&args, ",\"host\":");
		hw_dt_buf_append_json_str(&args, host);
	}
	if (principal) {
		buf_append_str(&args, ",\"principal\":");
		hw_dt_buf_append_json_str(&args, principal);
	}
	if (domain) {
		buf_append_str(&args, ",\"domain\":");
		hw_dt_buf_append_json_str(&args, domain);
	}
	buf_append_str(&args, "}");
	(void)hw_buf_append_u8(&args, '\0');

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	int rc = hw_ops_rbac((const char *)hw_buf_head(&args), &out, &is_err);
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return (rc == 0 && !is_err) ? 0 : 1;
}

static int run_ops_site_cli(int argc, char **argv) {
	const char *op = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "list";
	const char *name = (argc >= 4 && argv[3][0] != '-') ? argv[3] : get_opt(argc, argv, "--name");
	hw_buf args;
	hw_buf_init(&args);
	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";
	int rc = 1;

	if (strcmp(op, "list") == 0) {
		rc = hw_tool_services_list("{}", &out, err, sizeof(err));
	} else if (strcmp(op, "toggle") == 0 || strcmp(op, "enable") == 0 || strcmp(op, "disable") == 0) {
		buf_append_str(&args, "{\"site\":");
		hw_dt_buf_append_json_str(&args, name ? name : "");
		if (strcmp(op, "enable") == 0)
			buf_append_str(&args, ",\"enabled\":true");
		else if (strcmp(op, "disable") == 0)
			buf_append_str(&args, ",\"enabled\":false");
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_tool_site_toggle((const char *)hw_buf_head(&args), &out, err, sizeof(err));
	} else if (strcmp(op, "delete") == 0 || strcmp(op, "rm") == 0) {
		buf_append_str(&args, "{\"kind\":\"site\",\"name\":");
		hw_dt_buf_append_json_str(&args, name ? name : "");
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_tool_service_delete((const char *)hw_buf_head(&args), &out, err, sizeof(err));
	} else {
		buf_append_str(&args, "{\"kind\":\"site\",\"name\":");
		hw_dt_buf_append_json_str(&args, name ? name : "");
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');
		rc = hw_tool_service_add((const char *)hw_buf_head(&args), &out, err, sizeof(err));
	}
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return rc == 0 ? 0 : 1;
}

static int run_ops_domain_cli(int argc, char **argv) {
	const char *action = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "list";
	const char *domain = (argc >= 4 && argv[3][0] != '-') ? argv[3] : get_opt(argc, argv, "--domain");
	const char *site = get_opt(argc, argv, "--site");
	const char *frontend = get_opt(argc, argv, "--frontend");

	hw_buf args;
	hw_buf_init(&args);
	buf_append_str(&args, "{\"action\":");
	hw_dt_buf_append_json_str(&args, action);
	if (domain) {
		buf_append_str(&args, ",\"domain\":");
		hw_dt_buf_append_json_str(&args, domain);
	}
	if (site) {
		buf_append_str(&args, ",\"site\":");
		hw_dt_buf_append_json_str(&args, site);
	}
	if (frontend) {
		buf_append_str(&args, ",\"frontend\":");
		hw_dt_buf_append_json_str(&args, frontend);
	}
	buf_append_str(&args, "}");
	(void)hw_buf_append_u8(&args, '\0');

	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";
	int rc = hw_tool_domain((const char *)hw_buf_head(&args), &out, err, sizeof(err));
	json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), NULL, NULL, 1);
	hw_buf_free(&args);
	hw_buf_free(&out);
	return rc == 0 ? 0 : 1;
}

/* ---------- Main dispatch hook ---------- */

int hw_edge_cli_dispatch(int argc, char **argv) {
	if (argc < 2 || !argv || !argv[1]) return -1;
	const char *cmd = argv[1];
	if (strcmp(cmd, "list") == 0) return hw_edge_cmd_list(argc, argv, NULL, NULL, 0, stdout);
	if (strcmp(cmd, "stats") == 0) return hw_edge_cmd_stats(argc, argv, stdout);
	if (strcmp(cmd, "version") == 0) return hw_edge_cmd_version(argc, argv, stdout);
	if (strcmp(cmd, "completion") == 0) return hw_edge_cmd_completion(argc, argv, stdout);
	if (strcmp(cmd, "whoami") == 0) return hw_edge_cmd_whoami(argc, argv, stdout);
	if (strcmp(cmd, "urls") == 0 || strcmp(cmd, "links") == 0) return hw_edge_cmd_urls(argc, argv, NULL, stdout);
	if (strcmp(cmd, "graph") == 0) return run_ops_graph_cli(argc, argv);
	if (strcmp(cmd, "audit") == 0 || strcmp(cmd, "edge-audit") == 0) return run_ops_audit_cli(argc, argv);
	if (strcmp(cmd, "anomalies") == 0) return run_ops_anomalies_cli(argc, argv);
	if (strcmp(cmd, "libs") == 0) return run_ops_libs_cli(argc, argv);
	if (strcmp(cmd, "filter") == 0) return run_ops_filter_cli(argc, argv);
	if (strcmp(cmd, "cf") == 0) return run_ops_cf_cli(argc, argv);
	if (strcmp(cmd, "test") == 0) return run_ops_test_cli(argc, argv);
	if (strcmp(cmd, "rbac") == 0) return run_ops_rbac_cli(argc, argv);
	if (strcmp(cmd, "site") == 0) return run_ops_site_cli(argc, argv);
	if (strcmp(cmd, "domain") == 0) return run_ops_domain_cli(argc, argv);
	return -1;
}
