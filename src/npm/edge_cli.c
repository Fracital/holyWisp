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
#include "edge_tui.h"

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

static void fmt_bps(double bps, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (bps < 0.0) bps = 0.0;
	if (bps >= 1e9)
		snprintf(out, cap, "%.2f Gbps", bps / 1e9);
	else if (bps >= 1e6)
		snprintf(out, cap, "%.2f Mbps", bps / 1e6);
	else if (bps >= 1e3)
		snprintf(out, cap, "%.1f Kbps", bps / 1e3);
	else
		snprintf(out, cap, "%.0f bps", bps);
}

static void fmt_rtt_ms(double ms, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (ms < 0.0) {
		copy_str(out, cap, "-");
		return;
	}
	if (ms < 10.0)
		snprintf(out, cap, "%.1fms", ms);
	else
		snprintf(out, cap, "%.0fms", ms);
}

typedef struct {
	int valid;
	char host[64];
	double uptime_s;
	int cores;
	double cpu_pct;
	double iowait_pct;
	double load[3];
	uint64_t mem_used;
	uint64_t mem_total;
	uint64_t disk_used;
	uint64_t disk_total;
	double psi_cpu;
	double psi_io;
	double psi_mem;
	double ping_edge_ms;
	double ping_db_ms;
	double ping_wan_ms;
	char bottleneck[32];
} hw_edge_host_metrics;

static hw_etui_tone bottleneck_tone(const char *bneck) {
	if (!bneck) return HW_ETUI_TONE_GRAY;
	if (strcmp(bneck, "HEALTHY") == 0 || strcmp(bneck, "ok") == 0) return HW_ETUI_TONE_OK;
	if (strstr(bneck, "SATURATED") != NULL || strstr(bneck, "DOWN") != NULL || strstr(bneck, "CRITICAL") != NULL) {
		return HW_ETUI_TONE_ERROR;
	}
	return HW_ETUI_TONE_WARN;
}

static void compute_bottleneck(hw_edge_host_metrics *m) {
	if (!m) return;
	double mem_pct = m->mem_total > 0 ? ((double)m->mem_used / (double)m->mem_total) * 100.0 : 0.0;
	double dsk_pct = m->disk_total > 0 ? ((double)m->disk_used / (double)m->disk_total) * 100.0 : 0.0;
	if (m->cpu_pct >= 90.0 || m->psi_cpu >= 25.0)
		copy_str(m->bottleneck, sizeof(m->bottleneck), "CPU-SATURATED");
	else if (m->iowait_pct >= 20.0 || m->psi_io >= 10.0)
		copy_str(m->bottleneck, sizeof(m->bottleneck), "IO-BOUND");
	else if (mem_pct >= 90.0 || m->psi_mem >= 10.0)
		copy_str(m->bottleneck, sizeof(m->bottleneck), "MEM-PRESSURE");
	else if (dsk_pct >= 92.0)
		copy_str(m->bottleneck, sizeof(m->bottleneck), "DISK-HIGH");
	else if (m->cpu_pct >= 75.0 || m->psi_cpu >= 10.0 || m->psi_io >= 3.0)
		copy_str(m->bottleneck, sizeof(m->bottleneck), "BUSY");
	else
		copy_str(m->bottleneck, sizeof(m->bottleneck), "HEALTHY");
}

static void json_write_str(FILE *out, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	fputc('"', out);
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
			if (p > run) (void)fwrite(run, 1, (size_t)(p - run), out);
			if (!*p) break;
			unsigned char c = *p++;
			switch (c) {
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
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				(void)fwrite(esc, 1, sizeof(esc), out);
				break;
			}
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

static const char *get_opt(int argc, char **argv, const char *flag) {
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], flag) == 0 && i + 1 < argc) return argv[i + 1];
		size_t flen = strlen(flag);
		if (strncmp(argv[i], flag, flen) == 0 && argv[i][flen] == '=') return argv[i] + flen + 1;
	}
	return NULL;
}

static int g_etui_width_override = 0;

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
	g_etui_width_override = 0;
	const char *wopt = get_opt(argc, argv, "--width");
	if (wopt && wopt[0]) {
		char *end = NULL;
		long w = strtol(wopt, &end, 10);
		if (end && end != wopt && w > 0) g_etui_width_override = (int)(w > 512 ? 512 : w);
	}
}

static void init_etui_theme(hw_etui_theme *t, const hw_tui_ctx *ctx) {
	FILE *out = (ctx && ctx->out) ? ctx->out : stdout;
	int color = (ctx && ctx->color) ? 1 : 0;
	hw_etui_theme_init(t, color, g_etui_width_override, 0, NULL, out);
}

static int has_flag(int argc, char **argv, const char *flag) {
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], flag) == 0) return 1;
	}
	return 0;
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

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void parse_proc_cgroup_container(const char *path, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	char buf[1024];
	int n = read_small_file(path, buf, sizeof(buf));
	if (n <= 0) return;
	const char *p = NULL;
	const char *end = NULL;
	const char *m_nspawn = strstr(buf, "machine.slice/systemd-nspawn@");
	if (m_nspawn) {
		p = m_nspawn + strlen("machine.slice/systemd-nspawn@");
		end = strstr(p, ".service");
	} else {
		const char *m_scope = strstr(buf, "machine.slice/machine-");
		if (m_scope) {
			p = m_scope + strlen("machine.slice/machine-");
			end = strstr(p, ".scope");
		}
	}
	if (!p || !end || end <= p) return;
	size_t w = 0;
	while (p < end && w + 1 < cap) {
		if (p[0] == '\\' && p[1] == 'x' && p + 4 <= end) {
			int hi = hex_nibble(p[2]);
			int lo = hex_nibble(p[3]);
			if (hi >= 0 && lo >= 0) {
				char ch = (char)((hi << 4) | lo);
				if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' ||
				    ch == '_' || ch == '.') {
					out[w++] = ch;
				}
				p += 4;
				continue;
			}
		}
		char ch = *p++;
		if (ch == '/' || ch == '\n' || ch == '\r') break;
		out[w++] = ch;
	}
	out[w] = '\0';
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

		snprintf(path, sizeof(path), "%s/%d/cgroup", root, pid);
		parse_proc_cgroup_container(path, ent->container, sizeof(ent->container));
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

static void parse_sites_grep_output(const char *buf, hw_edge_site_entry *out, size_t max_out, size_t *count_inout) {
	if (!buf || !out || !count_inout) return;
	size_t count = *count_inout;
	const char *p = buf;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		const char *colon = memchr(p, ':', llen);
		if (colon && colon > p) {
			size_t path_len = (size_t)(colon - p);
			char fpath[256];
			if (path_len >= sizeof(fpath)) path_len = sizeof(fpath) - 1;
			memcpy(fpath, p, path_len);
			fpath[path_len] = '\0';
			const char *base = strrchr(fpath, '/');
			base = base ? base + 1 : fpath;
			size_t blen = strlen(base);
			if (blen >= 6 && strcmp(base + blen - 5, ".conf") == 0) {
				/* Find or create entry for this file. */
				hw_edge_site_entry *ent = NULL;
				for (size_t i = 0; i < count; i++) {
					if (strcmp(out[i].file, base) == 0) {
						ent = &out[i];
						break;
					}
				}
				if (!ent && count < max_out) {
					ent = &out[count++];
					memset(ent, 0, sizeof(*ent));
					copy_str(ent->file, sizeof(ent->file), base);
				}
				if (ent) {
					size_t vlen = llen - (size_t)((colon + 1) - p);
					char line[1024];
					if (vlen >= sizeof(line)) vlen = sizeof(line) - 1;
					memcpy(line, colon + 1, vlen);
					line[vlen] = '\0';
					/* Strip comments and parse tokens after server_name. */
					char *hash = strchr(line, '#');
					if (hash) *hash = '\0';
					char *q = strstr(line, "server_name");
					if (q) {
						q += 11;
						while (*q) {
							while (*q && isspace((unsigned char)*q)) q++;
							if (!*q || *q == ';' || *q == '{' || *q == '}') break;
							char tok[192];
							size_t tlen = 0;
							int quote = 0;
							if (*q == '"' || *q == '\'') quote = *q++;
							while (*q) {
								if (quote) {
									if (*q == quote) {
										q++;
										break;
									}
								} else if (isspace((unsigned char)*q) || *q == ';' || *q == '{' || *q == '}') {
									break;
								}
								if (tlen + 1 < sizeof(tok)) tok[tlen++] = *q;
								q++;
							}
							tok[tlen] = '\0';
							if (tlen > 0) add_site_host(ent, tok);
						}
					}
				}
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	if (count > 1) qsort(out, count, sizeof(out[0]), cmp_site_entry);
	*count_inout = count;
}

static int fetch_remote_sites(const char *edge_host, hw_edge_site_entry *out, size_t max_out, size_t *count_out,
                              char *err_out, size_t err_cap) {
	if (count_out) *count_out = 0;
	if (!edge_host || !edge_host[0] || !out || max_out == 0) {
		if (err_out && err_cap > 0) snprintf(err_out, err_cap, "invalid remote host");
		return -1;
	}
	char *ssh_argv[] = {
	    (char *)"ssh",
	    (char *)"-o",
	    (char *)"BatchMode=yes",
	    (char *)"-o",
	    (char *)"ConnectTimeout=3",
	    (char *)edge_host,
	    (char *)"grep -H '^[[:space:]]*server_name[[:space:]]' /etc/holywisp/sites-enabled/*.conf 2>/dev/null || true",
	    NULL,
	};
	char *buf = malloc(131072);
	if (!buf) {
		if (err_out && err_cap > 0) snprintf(err_out, err_cap, "out of memory");
		return -1;
	}
	int n = run_cmd_capture(ssh_argv, buf, 131072, 5000);
	if (n < 0) {
		free(buf);
		if (err_out && err_cap > 0) {
			snprintf(err_out, err_cap, "ssh to %s failed (check SSH config/keys or set HOLYWISP_EDGE_HOST)", edge_host);
		}
		return -1;
	}
	size_t count = 0;
	if (n > 0) parse_sites_grep_output(buf, out, max_out, &count);
	free(buf);
	if (count_out) *count_out = count;
	return 0;
}

static int parse_cpu_stat_line(const char *line, unsigned long long *total_out, unsigned long long *idle_out,
                               unsigned long long *iowait_out) {
	unsigned long long user = 0, nice = 0, sys = 0, idle = 0, iow = 0, irq = 0, sirq = 0, steal = 0;
	int m = sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &user, &nice, &sys, &idle, &iow, &irq, &sirq,
	               &steal);
	if (m < 4) return 0;
	*total_out = user + nice + sys + idle + iow + irq + sirq + steal;
	*idle_out = idle;
	*iowait_out = iow;
	return 1;
}

static double parse_ping_ms(const char *line) {
	const char *t = strstr(line, "time=");
	if (!t) return -1.0;
	char *end = NULL;
	double ms = strtod(t + 5, &end);
	return (end && end != t + 5 && ms >= 0.0) ? ms : -1.0;
}

static void parse_psi_some_avg10(const char *line, double *out) {
	const char *a = strstr(line, "avg10=");
	if (!a) return;
	char *end = NULL;
	double v = strtod(a + 6, &end);
	if (end && end != a + 6 && v >= 0.0) *out = v;
}

static void parse_remote_snapshot(const char *edge_host, const char *buf, double ssh_rtt_ms, hw_edge_host_metrics *hm,
                                  hw_edge_service_row *rows, size_t max_rows, size_t *n_rows_inout,
                                  hw_edge_site_entry *sites, size_t max_sites, size_t *n_sites_inout) {
	if (!buf) return;
	if (hm) {
		memset(hm, 0, sizeof(*hm));
		copy_str(hm->host, sizeof(hm->host), edge_host);
		hm->uptime_s = -1.0;
		hm->ping_edge_ms = ssh_rtt_ms;
		hm->ping_db_ms = -1.0;
		hm->ping_wan_ms = -1.0;
	}

	const char *sec_host = strstr(buf, "===HOST===\n");
	const char *sec_units = strstr(buf, "===UNITS===\n");
	const char *sec_sites = strstr(buf, "===SITES===\n");
	const char *sec_pids = strstr(buf, "===PIDS===\n");

	unsigned long long c1_tot = 0, c1_idle = 0, c1_iow = 0;
	unsigned long long c2_tot = 0, c2_idle = 0, c2_iow = 0;
	int have_c1 = 0, have_c2 = 0;
	double sys_up = -1.0;

	if (sec_host && hm) {
		const char *p = sec_host + 11;
		while (*p && strncmp(p, "===", 3) != 0) {
			const char *nl = strchr(p, '\n');
			size_t llen = nl ? (size_t)(nl - p) : strlen(p);
			char line[512];
			if (llen >= sizeof(line)) llen = sizeof(line) - 1;
			memcpy(line, p, llen);
			line[llen] = '\0';

			if (strncmp(line, "UP=", 3) == 0) {
				sys_up = strtod(line + 3, NULL);
				hm->uptime_s = sys_up;
			} else if (strncmp(line, "NC=", 3) == 0) {
				hm->cores = (int)strtol(line + 3, NULL, 10);
			} else if (strncmp(line, "LD=", 3) == 0) {
				sscanf(line + 3, "%lf %lf %lf", &hm->load[0], &hm->load[1], &hm->load[2]);
			} else if (strncmp(line, "MM=", 3) == 0) {
				unsigned long long tot = 0, used = 0;
				if (sscanf(line + 3, "%llu %llu", &tot, &used) == 2) {
					hm->mem_total = tot;
					hm->mem_used = used;
				}
			} else if (strncmp(line, "DK=", 3) == 0) {
				unsigned long long tot = 0, used = 0;
				if (sscanf(line + 3, "%llu %llu", &tot, &used) == 2) {
					hm->disk_total = tot;
					hm->disk_used = used;
				}
			} else if (strncmp(line, "PC=", 3) == 0) {
				parse_psi_some_avg10(line + 3, &hm->psi_cpu);
			} else if (strncmp(line, "PI=", 3) == 0) {
				parse_psi_some_avg10(line + 3, &hm->psi_io);
			} else if (strncmp(line, "PM=", 3) == 0) {
				parse_psi_some_avg10(line + 3, &hm->psi_mem);
			} else if (strncmp(line, "C1=", 3) == 0) {
				have_c1 = parse_cpu_stat_line(line + 3, &c1_tot, &c1_idle, &c1_iow);
			} else if (strncmp(line, "C2=", 3) == 0) {
				have_c2 = parse_cpu_stat_line(line + 3, &c2_tot, &c2_idle, &c2_iow);
			} else if (strncmp(line, "PDB=", 4) == 0) {
				hm->ping_db_ms = parse_ping_ms(line + 4);
			} else if (strncmp(line, "PWAN=", 5) == 0) {
				hm->ping_wan_ms = parse_ping_ms(line + 5);
			}
			if (!nl) break;
			p = nl + 1;
		}
		if (have_c1 && have_c2 && c2_tot > c1_tot) {
			double dt = (double)(c2_tot - c1_tot);
			double di = (double)(c2_idle - c1_idle);
			double dw = (double)(c2_iow - c1_iow);
			if (di < 0.0) di = 0.0;
			if (dw < 0.0) dw = 0.0;
			hm->cpu_pct = ((dt - di - dw) / dt) * 100.0;
			if (hm->cpu_pct < 0.0) hm->cpu_pct = 0.0;
			if (hm->cpu_pct > 100.0) hm->cpu_pct = 100.0;
			hm->iowait_pct = (dw / dt) * 100.0;
		}
		if (hm->cores > 0 || hm->mem_total > 0 || hm->uptime_s >= 0.0) {
			hm->valid = 1;
			compute_bottleneck(hm);
		}
	}

	if (sec_units && rows && n_rows_inout) {
		size_t n_rows = *n_rows_inout;
		const char *end_u = sec_pids ? sec_pids : (sec_sites ? sec_sites : (sec_units + strlen(sec_units)));
		size_t ulen = (size_t)(end_u - (sec_units + 12));
		char *ucopy = malloc(ulen + 1);
		if (ucopy) {
			memcpy(ucopy, sec_units + 12, ulen);
			ucopy[ulen] = '\0';
			char *p = ucopy;
			while (*p && n_rows < max_rows) {
				char id[96] = "", load_state[32] = "", active_state[32] = "", sub_state[32] = "";
				int main_pid = 0, restarts = 0;
				uint64_t mem_bytes = 0, enter_mono_us = 0, cpu_ns = 0;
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
						} else if (strcmp(k, "ActiveEnterTimestampMonotonic") == 0 && isdigit((unsigned char)v[0])) {
							enter_mono_us = strtoull(v, NULL, 10);
						} else if (strcmp(k, "CPUUsageNSec") == 0 && isdigit((unsigned char)v[0])) {
							unsigned long long cv = strtoull(v, NULL, 10);
							if (cv != UINT64_MAX) cpu_ns = cv;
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
				snprintf(r->name, sizeof(r->name), "%.31s:%s", edge_host, id);
				copy_str(r->kind, sizeof(r->kind), edge_host);
				copy_str(r->status, sizeof(r->status), map_systemd_status(active_state, sub_state));
				r->pid = main_pid;
				r->restarts = restarts;
				r->rss_bytes = mem_bytes;
				r->uptime_s = -1;
				if (strcmp(r->status, "online") == 0 && enter_mono_us > 0 && sys_up > 0.0) {
					double up_s = sys_up - ((double)enter_mono_us / 1e6);
					if (up_s >= 0.0) {
						r->uptime_s = (int64_t)up_s;
						if (cpu_ns > 0 && up_s > 0.5) {
							r->cpu_pct = ((double)cpu_ns / 1e9) / up_s * 100.0;
						}
					}
				}
			}
			free(ucopy);
			*n_rows_inout = n_rows;
		}
	}

	if (sec_pids && rows && n_rows_inout) {
		const char *p = sec_pids + 11;
		while (*p && strncmp(p, "===", 3) != 0) {
			const char *nl = strchr(p, '\n');
			size_t llen = nl ? (size_t)(nl - p) : strlen(p);
			char line[256];
			if (llen >= sizeof(line)) llen = sizeof(line) - 1;
			memcpy(line, p, llen);
			line[llen] = '\0';
			int pid = 0, thr = 0;
			double cpu = -1.0;
			if (sscanf(line, "%d %d %lf", &pid, &thr, &cpu) >= 2 && pid > 0) {
				for (size_t i = 0; i < *n_rows_inout; i++) {
					if (rows[i].pid == pid && strcmp(rows[i].kind, edge_host) == 0) {
						if (thr > 0) rows[i].threads = thr;
						if (cpu >= 0.0) rows[i].cpu_pct = cpu;
					}
				}
			}
			if (!nl) break;
			p = nl + 1;
		}
	}

	if (sec_sites && sites && n_sites_inout) {
		parse_sites_grep_output(sec_sites + 12, sites, max_sites, n_sites_inout);
	}
}

static int fetch_remote_edge_snapshot(const char *edge_host, int want_units, int want_sites, hw_edge_host_metrics *hm,
                                      hw_edge_service_row *rows, size_t max_rows, size_t *n_rows_inout,
                                      hw_edge_site_entry *sites, size_t max_sites, size_t *n_sites_inout) {
	if (!edge_host || !edge_host[0]) return -1;
	static const char *script =
	    "echo '===HOST==='; "
	    "printf 'UP='; cut -d' ' -f1 /proc/uptime; "
	    "printf 'NC='; nproc; "
	    "printf 'LD='; cut -d' ' -f1-3 /proc/loadavg; "
	    "printf 'MM='; free -b | awk '/^Mem:/{print $2, $3}'; "
	    "printf 'DK='; df -B1 / | awk 'NR==2{print $2, $3}'; "
	    "[ -r /proc/pressure/cpu ] && { printf 'PC='; head -n1 /proc/pressure/cpu; }; "
	    "[ -r /proc/pressure/io ] && { printf 'PI='; head -n1 /proc/pressure/io; }; "
	    "[ -r /proc/pressure/memory ] && { printf 'PM='; head -n1 /proc/pressure/memory; }; "
	    "printf 'C1='; head -n1 /proc/stat; "
	    "sleep 0.1; "
	    "printf 'C2='; head -n1 /proc/stat; "
	    "PDB=$(ping -c1 -W1 172.16.5.65 2>/dev/null | grep 'time=' | head -n1); [ -n \"$PDB\" ] && echo \"PDB=$PDB\"; "
	    "PWAN=$(ping -c1 -W1 1.1.1.1 2>/dev/null | grep 'time=' | head -n1); [ -n \"$PWAN\" ] && echo \"PWAN=$PWAN\"; ";
	char cmd[4096];
	snprintf(cmd, sizeof(cmd), "%s%s%s", script,
	         want_units ? "echo '===UNITS==='; systemctl show --no-pager "
	                      "--property=Id,LoadState,ActiveState,SubState,MainPID,NRestarts,MemoryCurrent,"
	                      "ActiveEnterTimestampMonotonic,CPUUsageNSec "
	                      "-- abulxt-edge-wisp.service holywisp.service edge-mail.service estrogen-email.service "
	                      "hwpk-rclone.service; "
	                      "echo '===PIDS==='; for u in abulxt-edge-wisp.service holywisp.service edge-mail.service "
	                      "estrogen-email.service hwpk-rclone.service; do p=$(systemctl show -p MainPID --value \"$u\" "
	                      "2>/dev/null); [ -n \"$p\" ] && [ \"$p\" != \"0\" ] && [ -r \"/proc/$p/status\" ] && "
	                      "printf '%s %s\\n' \"$p\" \"$(awk '/^Threads:/{print $2}' /proc/$p/status)\"; done; "
	                    : "",
	         want_sites ? "echo '===SITES==='; grep -H '^[[:space:]]*server_name[[:space:]]' "
	                      "/etc/holywisp/sites-enabled/*.conf 2>/dev/null || true; "
	                    : "");

	char *ssh_argv[] = {
	    (char *)"ssh",
	    (char *)"-o",
	    (char *)"BatchMode=yes",
	    (char *)"-o",
	    (char *)"ConnectTimeout=3",
	    (char *)edge_host,
	    cmd,
	    NULL,
	};
	char *buf = malloc(131072);
	if (!buf) return -1;
	uint64_t t0 = hw_now_us();
	int n = run_cmd_capture(ssh_argv, buf, 131072, 6000);
	double elapsed_ms = (double)(hw_now_us() - t0) / 1000.0;
	if (n <= 0) {
		free(buf);
		return -1;
	}
	/* Subtract the 100ms remote CPU sample sleep from approximate RTT display. */
	double rtt_est = elapsed_ms > 100.0 ? (elapsed_ms - 100.0) : elapsed_ms;
	parse_remote_snapshot(edge_host, buf, rtt_est, hm, rows, max_rows, n_rows_inout, sites, max_sites, n_sites_inout);
	free(buf);
	return 0;
}

static void render_site_links_section(FILE *fp, const hw_etui_theme *theme, const hw_tui_ctx *ctx,
                                      const hw_edge_site_entry *sites, size_t n_sites, const char *filter,
                                      const char *source_label, int show_header_box) {
	size_t total = 0;
	size_t priv_count = 0;
	for (size_t i = 0; i < n_sites; i++) {
		for (size_t j = 0; j < sites[i].host_count; j++) {
			const char *h = sites[i].hosts[j];
			if (filter && !str_contains_ci(h, filter) && !str_contains_ci(sites[i].file, filter)) continue;
			total++;
			size_t hlen = strlen(h);
			if (hlen > 13 && strcmp(h + hlen - 13, ".int.eli.gift") == 0) priv_count++;
		}
	}
	size_t pub_count = total - priv_count;

	if (show_header_box) {
		char h1[256], h2[384], tot_p[64], priv_p[96], pub_p[96];
		snprintf(tot_p, sizeof(tot_p), "%zu", total);
		char priv_raw[48], pub_raw[48];
		snprintf(priv_raw, sizeof(priv_raw), "%zu private", priv_count);
		snprintf(pub_raw, sizeof(pub_raw), "%zu public", pub_count);
		hw_etui_paint(theme, HW_ETUI_TONE_YELLOW, priv_raw, priv_p, sizeof(priv_p));
		hw_etui_paint(theme, HW_ETUI_TONE_GREEN, pub_raw, pub_p, sizeof(pub_p));
		snprintf(h1, sizeof(h1), "Source:   %s", source_label ? source_label : HW_EDGE_DEFAULT_SITES_DIR);
		snprintf(h2, sizeof(h2), "Totals:   %s links (%s, %s)", tot_p, priv_p, pub_p);
		const char *hdr_lines[2] = {h1, h2};
		hw_etui_render_box(fp, theme, "holyWisp Edge Links", filter ? filter : "*.int.eli.gift", hdr_lines, 2,
		                   HW_ETUI_TONE_CYAN);
	} else {
		char title[256], title_p[320];
		snprintf(title, sizeof(title), "Links (%zu total: %zu private, %zu public)", total, priv_count, pub_count);
		hw_etui_paint_bold(theme, HW_ETUI_TONE_CYAN, title, title_p, sizeof(title_p));
		fprintf(fp, "\n%s\n", title_p);
	}

	if (total == 0) {
		char empty[128];
		hw_etui_paint(theme, HW_ETUI_TONE_GRAY, "(no matching links)", empty, sizeof(empty));
		fprintf(fp, "%s\n", empty);
		return;
	}

	static const hw_etui_col cols[] = {
	    {"service", HW_ETUI_ALIGN_LEFT, 1, 8, 24},
	    {"vis", HW_ETUI_ALIGN_LEFT, 1, 7, 0},
	    {"url", HW_ETUI_ALIGN_LEFT, 1, 16, 0},
	    {"config", HW_ETUI_ALIGN_LEFT, 2, 8, 0},
	};
	enum {
		U_COLS = 4,
		MAX_URL_ROWS = 256
	};

	char(*cells)[U_COLS][512] = calloc(MAX_URL_ROWS, sizeof(*cells));
	const char *(*row_ptrs)[U_COLS] = calloc(MAX_URL_ROWS, sizeof(*row_ptrs));
	const char *const **table_rows = calloc(MAX_URL_ROWS, sizeof(*table_rows));
	if (!cells || !row_ptrs || !table_rows) {
		free(cells);
		free(row_ptrs);
		free(table_rows);
		return;
	}

	size_t n_rows = 0;
	for (size_t i = 0; i < n_sites && n_rows < MAX_URL_ROWS; i++) {
		char svc[128];
		copy_str(svc, sizeof(svc), sites[i].file);
		size_t flen = strlen(svc);
		if (flen > 5 && strcmp(svc + flen - 5, ".conf") == 0) svc[flen - 5] = '\0';

		for (size_t j = 0; j < sites[i].host_count && n_rows < MAX_URL_ROWS; j++) {
			const char *h = sites[i].hosts[j];
			if (filter && !str_contains_ci(h, filter) && !str_contains_ci(sites[i].file, filter)) continue;
			size_t hlen = strlen(h);
			int is_priv = (hlen > 13 && strcmp(h + hlen - 13, ".int.eli.gift") == 0);
			char url[256];
			snprintf(url, sizeof(url), "https://%.191s", h);

			hw_etui_paint(theme, HW_ETUI_TONE_CYAN, svc, cells[n_rows][0], sizeof(cells[n_rows][0]));
			hw_etui_badge(theme, is_priv ? "PRIVATE" : "PUBLIC", is_priv ? HW_ETUI_TONE_WARN : HW_ETUI_TONE_OK,
			              cells[n_rows][1], sizeof(cells[n_rows][1]));
			if (ctx && ctx->links) {
				hw_tui_fmt_link(ctx, url, url, 0, cells[n_rows][2], sizeof(cells[n_rows][2]));
			} else {
				hw_etui_paint(theme, is_priv ? HW_ETUI_TONE_WHITE : HW_ETUI_TONE_GREEN, url, cells[n_rows][2],
				              sizeof(cells[n_rows][2]));
			}
			hw_etui_paint(theme, HW_ETUI_TONE_GRAY, sites[i].file, cells[n_rows][3], sizeof(cells[n_rows][3]));

			for (size_t c = 0; c < U_COLS; c++) row_ptrs[n_rows][c] = cells[n_rows][c];
			table_rows[n_rows] = row_ptrs[n_rows];
			n_rows++;
		}
	}

	hw_etui_table tbl;
	tbl.out = fp;
	tbl.theme = theme;
	tbl.cols = cols;
	tbl.n_cols = U_COLS;
	tbl.rows = table_rows;
	tbl.n_rows = n_rows;
	tbl.total_row = NULL;
	tbl.border_tone = HW_ETUI_TONE_DARK_GRAY;
	hw_etui_render_table(&tbl);

	free(cells);
	free(row_ptrs);
	free(table_rows);
}

static void render_host_banner(FILE *out, const hw_etui_theme *theme, const hw_edge_host_metrics *hm,
                               const char *edge_host) {
	int bar_w = theme->width >= 110 ? 16 : (theme->width >= 82 ? 12 : 8);
	char up_s[32] = "n/a";
	if (hm->uptime_s >= 0.0) hw_tui_fmt_duration((long long)hm->uptime_s, up_s, sizeof(up_s));
	const char *bneck = hm->bottleneck[0] ? hm->bottleneck : "HEALTHY";
	char title[128], subtitle[128];
	snprintf(title, sizeof(title), "holyWisp Backbone  [%s]", edge_host && edge_host[0] ? edge_host : hm->host);
	snprintf(subtitle, sizeof(subtitle), "uptime %s  %s", up_s, bneck);

	char l_cpu[1280], l_mem[1280], l_dsk[1280], l_psi[1280];
	const char *lines[4];
	size_t n_lines = 0;

	/* CPU line */
	char lbl_cpu[32], bar_cpu[256], pct_cpu_raw[24], pct_cpu_p[96], extra_cpu[128], extra_cpu_p[192];
	hw_etui_paint(theme, HW_ETUI_TONE_CYAN, "CPU", lbl_cpu, sizeof(lbl_cpu));
	hw_etui_render_bar(theme, hm->cpu_pct, bar_w, 70.0, 90.0, HW_ETUI_TONE_AUTO, bar_cpu, sizeof(bar_cpu));
	snprintf(pct_cpu_raw, sizeof(pct_cpu_raw), "%.1f%%", hm->cpu_pct);
	hw_etui_paint(theme, hw_etui_pct_tone(hm->cpu_pct, 70.0, 90.0), pct_cpu_raw, pct_cpu_p, sizeof(pct_cpu_p));
	snprintf(extra_cpu, sizeof(extra_cpu), "(%dc load %.2f/%.2f/%.2f iowait %.1f%%)", hm->cores, hm->load[0],
	         hm->load[1], hm->load[2], hm->iowait_pct);
	hw_etui_paint(theme, HW_ETUI_TONE_GRAY, extra_cpu, extra_cpu_p, sizeof(extra_cpu_p));
	snprintf(l_cpu, sizeof(l_cpu), "%s %s %s %s", lbl_cpu, bar_cpu, pct_cpu_p, extra_cpu_p);
	lines[n_lines++] = l_cpu;

	/* MEM / DSK line(s) */
	double mem_pct = hm->mem_total > 0 ? ((double)hm->mem_used / (double)hm->mem_total) * 100.0 : 0.0;
	double dsk_pct = hm->disk_total > 0 ? ((double)hm->disk_used / (double)hm->disk_total) * 100.0 : 0.0;
	char lbl_mem[32], bar_mem[256], pct_mem_raw[24], pct_mem_p[96], mu_s[32], mt_s[32], mem_sz[96], mem_sz_p[160];
	hw_etui_paint(theme, HW_ETUI_TONE_MAGENTA, "MEM", lbl_mem, sizeof(lbl_mem));
	hw_etui_render_bar(theme, mem_pct, bar_w, 70.0, 90.0, HW_ETUI_TONE_AUTO, bar_mem, sizeof(bar_mem));
	snprintf(pct_mem_raw, sizeof(pct_mem_raw), "%.1f%%", mem_pct);
	hw_etui_paint(theme, hw_etui_pct_tone(mem_pct, 70.0, 90.0), pct_mem_raw, pct_mem_p, sizeof(pct_mem_p));
	hw_tui_fmt_bytes(hm->mem_used, mu_s, sizeof(mu_s));
	hw_tui_fmt_bytes(hm->mem_total, mt_s, sizeof(mt_s));
	snprintf(mem_sz, sizeof(mem_sz), "%s/%s", mu_s, mt_s);
	hw_etui_paint(theme, HW_ETUI_TONE_GRAY, mem_sz, mem_sz_p, sizeof(mem_sz_p));

	if (hm->disk_total > 0) {
		int dsk_bw = theme->width >= 96 ? (bar_w > 8 ? bar_w - 2 : 6) : bar_w;
		char lbl_dsk[32], bar_dsk[256], pct_dsk_raw[24], pct_dsk_p[96], du_s[32], dt_s[32], dsk_sz[96], dsk_sz_p[160];
		hw_etui_paint(theme, HW_ETUI_TONE_BLUE, "DSK", lbl_dsk, sizeof(lbl_dsk));
		hw_etui_render_bar(theme, dsk_pct, dsk_bw, 70.0, 90.0, HW_ETUI_TONE_AUTO, bar_dsk, sizeof(bar_dsk));
		snprintf(pct_dsk_raw, sizeof(pct_dsk_raw), "%.1f%%", dsk_pct);
		hw_etui_paint(theme, hw_etui_pct_tone(dsk_pct, 70.0, 90.0), pct_dsk_raw, pct_dsk_p, sizeof(pct_dsk_p));
		hw_tui_fmt_bytes(hm->disk_used, du_s, sizeof(du_s));
		hw_tui_fmt_bytes(hm->disk_total, dt_s, sizeof(dt_s));
		snprintf(dsk_sz, sizeof(dsk_sz), "%s/%s", du_s, dt_s);
		hw_etui_paint(theme, HW_ETUI_TONE_GRAY, dsk_sz, dsk_sz_p, sizeof(dsk_sz_p));
		if (theme->width >= 96) {
			snprintf(l_mem, sizeof(l_mem), "%s %s %s %s   %s %s %s %s", lbl_mem, bar_mem, pct_mem_p, mem_sz_p, lbl_dsk,
			         bar_dsk, pct_dsk_p, dsk_sz_p);
			lines[n_lines++] = l_mem;
		} else {
			snprintf(l_mem, sizeof(l_mem), "%s %s %s %s", lbl_mem, bar_mem, pct_mem_p, mem_sz_p);
			snprintf(l_dsk, sizeof(l_dsk), "%s %s %s %s", lbl_dsk, bar_dsk, pct_dsk_p, dsk_sz_p);
			lines[n_lines++] = l_mem;
			lines[n_lines++] = l_dsk;
		}
	} else {
		snprintf(l_mem, sizeof(l_mem), "%s %s %s %s", lbl_mem, bar_mem, pct_mem_p, mem_sz_p);
		lines[n_lines++] = l_mem;
	}

	/* PSI + PING line */
	char psi_raw[128], psi_p[192];
	snprintf(psi_raw, sizeof(psi_raw), "PSI c=%.2f io=%.2f m=%.2f", hm->psi_cpu, hm->psi_io, hm->psi_mem);
	hw_etui_tone pt = (hm->psi_io >= 5.0 || hm->psi_cpu >= 15.0 || hm->psi_mem >= 5.0)
	                      ? HW_ETUI_TONE_RED
	                      : (hm->psi_io >= 1.0 ? HW_ETUI_TONE_YELLOW : HW_ETUI_TONE_GRAY);
	hw_etui_paint(theme, pt, psi_raw, psi_p, sizeof(psi_p));

	char ping_buf[320] = "";
	size_t ppos = 0;
	if (hm->ping_edge_ms >= 0.0) {
		char r[24], rp[96];
		fmt_rtt_ms(hm->ping_edge_ms, r, sizeof(r));
		hw_etui_paint(theme, hw_etui_rtt_tone(hm->ping_edge_ms), r, rp, sizeof(rp));
		ppos += (size_t)snprintf(ping_buf + ppos, sizeof(ping_buf) - ppos, "%sedge %s", ppos ? "  " : "", rp);
	}
	if (hm->ping_db_ms >= 0.0) {
		char r[24], rp[96];
		fmt_rtt_ms(hm->ping_db_ms, r, sizeof(r));
		hw_etui_paint(theme, hw_etui_rtt_tone(hm->ping_db_ms), r, rp, sizeof(rp));
		ppos += (size_t)snprintf(ping_buf + ppos, sizeof(ping_buf) - ppos, "%sdb %s", ppos ? "  " : "", rp);
	}
	if (hm->ping_wan_ms >= 0.0) {
		char r[24], rp[96];
		fmt_rtt_ms(hm->ping_wan_ms, r, sizeof(r));
		hw_etui_paint(theme, hw_etui_rtt_tone(hm->ping_wan_ms), r, rp, sizeof(rp));
		ppos += (size_t)snprintf(ping_buf + ppos, sizeof(ping_buf) - ppos, "%s1.1.1.1 %s", ppos ? "  " : "", rp);
	}
	if (ppos > 0) {
		char ping_lbl[64];
		hw_etui_paint(theme, HW_ETUI_TONE_GRAY, "PING", ping_lbl, sizeof(ping_lbl));
		snprintf(l_psi, sizeof(l_psi), "%s   %s %s", psi_p, ping_lbl, ping_buf);
	} else {
		copy_str(l_psi, sizeof(l_psi), psi_p);
	}
	lines[n_lines++] = l_psi;

	hw_etui_render_box(out, theme, title, subtitle, lines, n_lines, bottleneck_tone(bneck));
}

/* ---------- Render: holywisp list ---------- */

static hw_etui_tone status_badge_tone(const char *status) {
	if (!status) return HW_ETUI_TONE_INFO;
	if (strcmp(status, "online") == 0) return HW_ETUI_TONE_OK;
	if (strcmp(status, "starting") == 0 || strcmp(status, "deactivating") == 0) return HW_ETUI_TONE_WARN;
	if (strcmp(status, "failed") == 0 || strcmp(status, "stopped") == 0 || strcmp(status, "inactive") == 0) {
		return HW_ETUI_TONE_ERROR;
	}
	return HW_ETUI_TONE_WARN;
}

static int render_list_with_host(const hw_edge_service_row *rows, size_t n_rows, const hw_edge_site_entry *sites,
                                 size_t n_sites, const hw_edge_host_metrics *hm, const char *host, const char *scope,
                                 const char *sites_source, const hw_tui_ctx *ctx, int json_mode) {
	FILE *out = (ctx && ctx->out) ? ctx->out : stdout;
	const char *h = (host && host[0]) ? host : "localhost";
	const char *sc = (scope && scope[0]) ? scope : "all";

	if (json_mode) {
		fputs("{\n  \"ok\": true,\n  \"host\": ", out);
		json_write_str(out, h);
		fputs(",\n  \"scope\": ", out);
		json_write_str(out, sc);
		if (hm && hm->valid) {
			fprintf(out,
			        ",\n  \"hostMetrics\": {\"host\": \"%s\", \"uptimeSeconds\": %.1f, \"cores\": %d, "
			        "\"cpuPct\": %.1f, \"iowaitPct\": %.1f, \"loadAvg\": [%.2f, %.2f, %.2f], "
			        "\"memUsedBytes\": %llu, \"memTotalBytes\": %llu, \"diskUsedBytes\": %llu, "
			        "\"diskTotalBytes\": %llu, \"psi\": {\"cpu\": %.2f, \"io\": %.2f, \"memory\": %.2f}, "
			        "\"ping\": {\"edgeMs\": %.1f, \"dbMs\": %.1f, \"wanMs\": %.1f}, \"bottleneck\": \"%s\"}",
			        hm->host, hm->uptime_s, hm->cores, hm->cpu_pct, hm->iowait_pct, hm->load[0], hm->load[1],
			        hm->load[2], (unsigned long long)hm->mem_used, (unsigned long long)hm->mem_total,
			        (unsigned long long)hm->disk_used, (unsigned long long)hm->disk_total, hm->psi_cpu, hm->psi_io,
			        hm->psi_mem, hm->ping_edge_ms, hm->ping_db_ms, hm->ping_wan_ms, hm->bottleneck);
		}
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
			        "\"uptimeSeconds\": %lld",
			        r->pid, r->restarts, r->cpu_pct, (unsigned long long)r->rss_bytes, r->threads,
			        (long long)r->uptime_s);
			if (r->container[0]) {
				fputs(", \"container\": ", out);
				json_write_str(out, r->container);
			}
			fputc('}', out);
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

	hw_etui_theme theme;
	init_etui_theme(&theme, ctx);

	size_t online_count = 0;
	double total_cpu = 0.0;
	uint64_t total_rss = 0;
	int total_restarts = 0;
	for (size_t i = 0; i < n_rows; i++) {
		if (strcmp(rows[i].status, "online") == 0) online_count++;
		total_cpu += rows[i].cpu_pct;
		total_rss += rows[i].rss_bytes;
		total_restarts += rows[i].restarts;
	}

	if (hm && hm->valid) {
		render_host_banner(out, &theme, hm, hm->host);
	} else {
		char sub[192];
		snprintf(sub, sizeof(sub), "host=%s scope=%s", h, sc);
		char hdr_line[384];
		char host_p[160];
		hw_etui_paint(&theme, HW_ETUI_TONE_WHITE, h, host_p, sizeof(host_p));
		char st_cnt[64];
		snprintf(st_cnt, sizeof(st_cnt), "%zu/%zu online", online_count, n_rows);
		char st_p[128];
		hw_etui_paint(&theme, (n_rows > 0 && online_count == n_rows) ? HW_ETUI_TONE_GREEN : HW_ETUI_TONE_YELLOW, st_cnt,
		              st_p, sizeof(st_p));
		snprintf(hdr_line, sizeof(hdr_line), "Host: %s  |  Services: %s  |  Sites: %zu", host_p, st_p, n_sites);
		const char *hdr_lines[1] = {hdr_line};
		hw_etui_render_box(out, &theme, "holyWisp Services", sub, hdr_lines, 1, HW_ETUI_TONE_CYAN);
	}

	if (n_rows == 0) {
		char msg[128];
		hw_etui_paint(&theme, HW_ETUI_TONE_GRAY, "(no matching holywisp/edge services running)", msg, sizeof(msg));
		fprintf(out, "%s\n", msg);
	} else {
		static const hw_etui_col cols[] = {
		    {"id", HW_ETUI_ALIGN_RIGHT, 2, 1, 0},    {"service", HW_ETUI_ALIGN_LEFT, 1, 10, 28},
		    {"scope", HW_ETUI_ALIGN_LEFT, 3, 4, 16}, {"pid", HW_ETUI_ALIGN_RIGHT, 3, 3, 0},
		    {"uptime", HW_ETUI_ALIGN_LEFT, 2, 4, 0}, {"\xe2\x86\xba", HW_ETUI_ALIGN_RIGHT, 3, 1, 0},
		    {"status", HW_ETUI_ALIGN_LEFT, 1, 6, 0}, {"cpu", HW_ETUI_ALIGN_RIGHT, 1, 4, 0},
		    {"mem", HW_ETUI_ALIGN_RIGHT, 1, 4, 0},   {"thr", HW_ETUI_ALIGN_RIGHT, 4, 3, 0},
		    {"health", HW_ETUI_ALIGN_LEFT, 2, 4, 0},
		};
		enum {
			N_COLS = 11
		};

		char cells[HW_EDGE_MAX_SERVICES][N_COLS][128];
		const char *row_ptrs[HW_EDGE_MAX_SERVICES][N_COLS];
		const char *const *table_rows[HW_EDGE_MAX_SERVICES];
		size_t emit = n_rows < HW_EDGE_MAX_SERVICES ? n_rows : HW_EDGE_MAX_SERVICES;

		for (size_t i = 0; i < emit; i++) {
			const hw_edge_service_row *r = &rows[i];
			snprintf(cells[i][0], sizeof(cells[i][0]), "%zu", i);

			int is_on = (strcmp(r->status, "online") == 0);
			hw_etui_paint(&theme, is_on ? HW_ETUI_TONE_FRVR_CYAN : HW_ETUI_TONE_GRAY, r->name, cells[i][1],
			              sizeof(cells[i][1]));
			if (strncmp(r->kind, "container:", 10) == 0 && r->kind[10] != '\0') {
				hw_etui_container_label(&theme, r->kind + 10, NULL, cells[i][2], sizeof(cells[i][2]));
			} else if (strcmp(r->kind, "systemd") == 0) {
				hw_etui_paint(&theme, HW_ETUI_TONE_FRVR_CYAN, r->kind, cells[i][2], sizeof(cells[i][2]));
			} else if (strcmp(r->kind, "process") == 0) {
				hw_etui_paint(&theme, HW_ETUI_TONE_FRVR_GOLD, r->kind, cells[i][2], sizeof(cells[i][2]));
			} else {
				copy_str(cells[i][2], sizeof(cells[i][2]), r->kind);
			}
			if (r->pid > 0)
				snprintf(cells[i][3], sizeof(cells[i][3]), "%d", r->pid);
			else
				copy_str(cells[i][3], sizeof(cells[i][3]), "-");

			if (r->uptime_s >= 0)
				hw_tui_fmt_duration((long long)r->uptime_s, cells[i][4], sizeof(cells[i][4]));
			else
				copy_str(cells[i][4], sizeof(cells[i][4]), "-");

			char rst_raw[16];
			snprintf(rst_raw, sizeof(rst_raw), "%d", r->restarts);
			if (r->restarts > 3)
				hw_etui_paint(&theme, HW_ETUI_TONE_YELLOW, rst_raw, cells[i][5], sizeof(cells[i][5]));
			else
				copy_str(cells[i][5], sizeof(cells[i][5]), rst_raw);

			char upper_st[32];
			size_t sl = strlen(r->status);
			if (sl >= sizeof(upper_st)) sl = sizeof(upper_st) - 1;
			for (size_t k = 0; k < sl; k++) upper_st[k] = (char)toupper((unsigned char)r->status[k]);
			upper_st[sl] = '\0';
			hw_etui_badge(&theme, upper_st, status_badge_tone(r->status), cells[i][6], sizeof(cells[i][6]));

			char cpu_raw[24];
			snprintf(cpu_raw, sizeof(cpu_raw), "%.1f%%", r->cpu_pct);
			hw_etui_paint(&theme, hw_etui_pct_tone(r->cpu_pct, 60.0, 90.0), cpu_raw, cells[i][7], sizeof(cells[i][7]));

			hw_tui_fmt_bytes_opt((long long)r->rss_bytes, cells[i][8], sizeof(cells[i][8]));

			if (r->threads > 0)
				snprintf(cells[i][9], sizeof(cells[i][9]), "%d", r->threads);
			else
				copy_str(cells[i][9], sizeof(cells[i][9]), "-");

			hw_etui_paint(&theme, is_on ? HW_ETUI_TONE_GREEN : HW_ETUI_TONE_RED, is_on ? "ok" : "down", cells[i][10],
			              sizeof(cells[i][10]));

			for (size_t c = 0; c < N_COLS; c++) row_ptrs[i][c] = cells[i][c];
			table_rows[i] = row_ptrs[i];
		}

		char tot_cells[N_COLS][128];
		const char *tot_ptrs[N_COLS];
		copy_str(tot_cells[0], sizeof(tot_cells[0]), "\xce\xa3"); /* Σ */
		char tot_name[64];
		snprintf(tot_name, sizeof(tot_name), "TOTAL (%zu svc)", emit);
		hw_etui_paint(&theme, HW_ETUI_TONE_WHITE, tot_name, tot_cells[1], sizeof(tot_cells[1]));
		copy_str(tot_cells[2], sizeof(tot_cells[2]), sc);
		copy_str(tot_cells[3], sizeof(tot_cells[3]), "-");
		copy_str(tot_cells[4], sizeof(tot_cells[4]), "-");
		snprintf(tot_cells[5], sizeof(tot_cells[5]), "%d", total_restarts);
		char tot_st[32];
		snprintf(tot_st, sizeof(tot_st), "%zu/%zu", online_count, emit);
		hw_etui_paint(&theme, HW_ETUI_TONE_GREEN, tot_st, tot_cells[6], sizeof(tot_cells[6]));
		char tot_cpu[32];
		snprintf(tot_cpu, sizeof(tot_cpu), "%.1f%%", total_cpu);
		hw_etui_paint(&theme, hw_etui_pct_tone(total_cpu, 60.0, 90.0), tot_cpu, tot_cells[7], sizeof(tot_cells[7]));
		hw_tui_fmt_bytes_opt((long long)total_rss, tot_cells[8], sizeof(tot_cells[8]));
		copy_str(tot_cells[9], sizeof(tot_cells[9]), "-");
		char tot_hlth[32];
		if (online_count == emit)
			hw_etui_paint(&theme, HW_ETUI_TONE_GREEN, "ok", tot_cells[10], sizeof(tot_cells[10]));
		else {
			snprintf(tot_hlth, sizeof(tot_hlth), "%zu dn", emit - online_count);
			hw_etui_paint(&theme, HW_ETUI_TONE_YELLOW, tot_hlth, tot_cells[10], sizeof(tot_cells[10]));
		}
		for (size_t c = 0; c < N_COLS; c++) tot_ptrs[c] = tot_cells[c];

		hw_etui_table tbl;
		tbl.out = out;
		tbl.theme = &theme;
		tbl.cols = cols;
		tbl.n_cols = N_COLS;
		tbl.rows = table_rows;
		tbl.n_rows = emit;
		tbl.total_row = tot_ptrs;
		tbl.border_tone = HW_ETUI_TONE_FRVR_VIOLET;
		hw_etui_render_table(&tbl);
	}

	if (n_sites > 0) {
		render_site_links_section(out, &theme, ctx, sites, n_sites, NULL,
		                          sites_source ? sites_source : HW_EDGE_DEFAULT_SITES_DIR, 0);
	} else if (sites_source && strstr(sites_source, "failed") != NULL) {
		char foot_raw[256];
		snprintf(foot_raw, sizeof(foot_raw), "Links: %s", sites_source);
		char foot_painted[384];
		hw_etui_paint(&theme, HW_ETUI_TONE_GRAY, foot_raw, foot_painted, sizeof(foot_painted));
		fprintf(out, "%s\n", foot_painted);
	}
	return 0;
}

int hw_edge_render_list(const hw_edge_service_row *rows, size_t n_rows, const hw_edge_site_entry *sites, size_t n_sites,
                        const char *host, const char *scope, const hw_tui_ctx *ctx, int json_mode) {
	return render_list_with_host(rows, n_rows, sites, n_sites, NULL, host, scope, NULL, ctx, json_mode);
}

int hw_edge_cmd_list(int argc, char **argv, const char *proc_root_override, const char *sites_dir_override,
                     int skip_systemd, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	int local_only = has_flag(argc, argv, "--local-only");
	int remote_only = has_flag(argc, argv, "--remote-only");
	int host_only = has_flag(argc, argv, "--host-only");
	const char *scope = local_only ? "local" : (remote_only ? "remote" : (host_only ? "host" : "all"));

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
				if (host_only && procs[i].container[0] != '\0') continue;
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
				if (procs[i].container[0]) {
					copy_str(r->container, sizeof(r->container), procs[i].container);
					snprintf(r->kind, sizeof(r->kind), "container:%.21s", procs[i].container);
				} else {
					copy_str(r->kind, sizeof(r->kind), "process");
				}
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

	hw_edge_site_entry sites[HW_EDGE_MAX_SITES];
	size_t n_sites = 0;
	char sites_source[320];
	copy_str(sites_source, sizeof(sites_source),
	         (sites_dir_override && sites_dir_override[0]) ? sites_dir_override : HW_EDGE_DEFAULT_SITES_DIR);

	if (!remote_only) {
		n_sites = hw_edge_scan_sites(sites_dir_override, sites, HW_EDGE_MAX_SITES);
	}

	hw_edge_host_metrics hm;
	memset(&hm, 0, sizeof(hm));

	if (!local_only && !proc_root_override && !skip_systemd) {
		const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
		if (remote_only || (env_edge && env_edge[0])) {
			const char *edge_host = (env_edge && env_edge[0]) ? env_edge : "frvr";
			if (strcmp(host, edge_host) != 0) {
				int want_sites = (n_sites == 0 && !sites_dir_override) ? 1 : 0;
				size_t before_sites = n_sites;
				if (fetch_remote_edge_snapshot(edge_host, 1, want_sites, &hm, rows, HW_EDGE_MAX_SERVICES, &n_rows,
				                               sites, HW_EDGE_MAX_SITES, &n_sites) == 0) {
					if (want_sites && n_sites > before_sites) {
						snprintf(sites_source, sizeof(sites_source), "%s:%s", edge_host, HW_EDGE_DEFAULT_SITES_DIR);
					} else if (want_sites) {
						snprintf(sites_source, sizeof(sites_source), "%s:%s (empty)", edge_host,
						         HW_EDGE_DEFAULT_SITES_DIR);
					}
				} else if (want_sites) {
					snprintf(sites_source, sizeof(sites_source),
					         "%s (and ssh to %s:%s failed; check SSH config or HOLYWISP_EDGE_HOST)",
					         HW_EDGE_DEFAULT_SITES_DIR, edge_host, HW_EDGE_DEFAULT_SITES_DIR);
				}
			}
		}
	}

	return render_list_with_host(rows, n_rows, sites, n_sites, hm.valid ? &hm : NULL, host, scope, sites_source, &ctx,
	                             json_mode);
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

static int json_get_double(const char *obj, const char *k1, const char *k2, double *out) {
	const char *v = json_find_key(obj, k1);
	if (!v) return 0;
	if (k2) {
		v = json_find_key(v, k2);
		if (!v) return 0;
	}
	if (!isdigit((unsigned char)*v) && *v != '-' && *v != '.') return 0;
	char *end = NULL;
	double d = strtod(v, &end);
	if (!end || end == v) return 0;
	*out = d;
	return 1;
}

static int json_get_bool(const char *obj, const char *key, int *out) {
	const char *v = json_find_key(obj, key);
	if (!v) return 0;
	if (strncmp(v, "true", 4) == 0) {
		*out = 1;
		return 1;
	}
	if (strncmp(v, "false", 5) == 0) {
		*out = 0;
		return 1;
	}
	return 0;
}

static size_t json_get_double_array(const char *arr, double *out, size_t max_out) {
	if (!arr || !out || max_out == 0) return 0;
	const char *p = skip_ws(arr);
	if (*p != '[') return 0;
	p = skip_ws(p + 1);
	size_t n = 0;
	while (*p && *p != ']' && n < max_out) {
		if (isdigit((unsigned char)*p) || *p == '-' || *p == '.') {
			char *end = NULL;
			double d = strtod(p, &end);
			if (end && end != p) {
				out[n++] = d;
				p = end;
			} else {
				break;
			}
		} else {
			p = skip_json_value(p);
		}
		p = skip_ws(p);
		if (*p == ',') p = skip_ws(p + 1);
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

	uint64_t uptime_s = 0, conn_act = 0, conn_tot = 0, ws_act = 0, ws_tot = 0, wt_act = 0, wt_tot = 0;
	uint64_t st_act = 0, st_tot = 0, bytes_in = 0, bytes_out = 0;
	uint64_t blk_flt = 0, blk_egr = 0, ref_rate = 0, ref_lim = 0, ref_rep = 0;
	uint64_t cgroup_b = 0, cgroup_max = 0;
	char ver[64] = HW_VERSION HW_VERSION_SUFFIX;
	char warp_st[32] = "off";

	int has_runtime = (json_find_key(stats_json, "connections") != NULL ||
	                   json_find_key(stats_json, "streams") != NULL || json_find_key(stats_json, "bytes") != NULL);
	int has_live = (json_find_key(stats_json, "now") != NULL || json_find_key(stats_json, "totals") != NULL);

	json_get_u64(stats_json, "uptimeSeconds", NULL, &uptime_s);
	json_get_str(stats_json, "version", NULL, ver, sizeof(ver));
	json_get_u64(stats_json, "connections", "active", &conn_act);
	json_get_u64(stats_json, "connections", "total", &conn_tot);
	json_get_u64_3(stats_json, "connections", "webSocket", "active", &ws_act);
	json_get_u64_3(stats_json, "connections", "webSocket", "total", &ws_tot);
	json_get_u64_3(stats_json, "connections", "webTransport", "active", &wt_act);
	json_get_u64_3(stats_json, "connections", "webTransport", "total", &wt_tot);
	json_get_u64(stats_json, "streams", "active", &st_act);
	json_get_u64(stats_json, "streams", "total", &st_tot);
	json_get_u64(stats_json, "bytes", "in", &bytes_in);
	json_get_u64(stats_json, "bytes", "out", &bytes_out);
	json_get_u64(stats_json, "blocked", "filter", &blk_flt);
	json_get_u64(stats_json, "blocked", "egress", &blk_egr);
	json_get_u64(stats_json, "refused", "connectionRate", &ref_rate);
	json_get_u64(stats_json, "refused", "connectionLimit", &ref_lim);
	json_get_u64(stats_json, "refused", "reputation", &ref_rep);
	json_get_u64(stats_json, "memory", "cgroupBytes", &cgroup_b);
	json_get_u64(stats_json, "memory", "cgroupMaxBytes", &cgroup_max);
	json_get_str(stats_json, "warpState", "state", warp_st, sizeof(warp_st));
	size_t workers = json_count_array(stats_json, "workers");

	hw_etui_theme theme;
	init_etui_theme(&theme, ctx);
	int bar_w = theme.width >= 110 ? 16 : (theme.width >= 82 ? 12 : 8);

	char sub[256];
	snprintf(sub, sizeof(sub), "%s (%ld ms)", source_label ? source_label : "local", latency_ms);

	char badge[96], ver_p[128], up_s[32], up_p[96], l1[384], l2[384], l3[640];
	hw_etui_badge(&theme, "LIVE", HW_ETUI_TONE_OK, badge, sizeof(badge));
	hw_etui_paint(&theme, HW_ETUI_TONE_CYAN, ver, ver_p, sizeof(ver_p));
	hw_tui_fmt_duration((long long)uptime_s, up_s, sizeof(up_s));
	hw_etui_paint(&theme, HW_ETUI_TONE_WHITE, up_s, up_p, sizeof(up_p));
	if (has_runtime) {
		snprintf(l1, sizeof(l1), "%s  holywisp %s  (%zu worker%s)  |  Uptime: %s", badge, ver_p, workers,
		         workers == 1 ? "" : "s", up_p);
	} else {
		snprintf(l1, sizeof(l1), "%s  holywisp %s  |  wisp.baby live telemetry", badge, ver_p);
	}

	char rtt_s[32], rtt_p[96], warp_p[96];
	snprintf(rtt_s, sizeof(rtt_s), "%ldms", latency_ms);
	hw_etui_paint(&theme, hw_etui_rtt_tone((double)latency_ms), rtt_s, rtt_p, sizeof(rtt_p));
	hw_etui_paint(&theme, strcmp(warp_st, "ok") == 0 ? HW_ETUI_TONE_GREEN : HW_ETUI_TONE_GRAY, warp_st, warp_p,
	              sizeof(warp_p));
	if (has_runtime) {
		snprintf(l2, sizeof(l2), "Source: %s  |  Ping: %s  |  WARP: %s", source_label ? source_label : "local", rtt_p,
		         warp_p);
	} else {
		snprintf(l2, sizeof(l2), "Source: %s  |  Ping: %s", source_label ? source_label : "local", rtt_p);
	}

	const char *hdr_lines[3];
	size_t n_hdr = 0;
	hdr_lines[n_hdr++] = l1;
	hdr_lines[n_hdr++] = l2;

	if (cgroup_b > 0) {
		char cur_s[32];
		hw_tui_fmt_bytes(cgroup_b, cur_s, sizeof(cur_s));
		if (cgroup_max > 0) {
			char max_s[32], bar[384], pct_raw[24], pct_p[96];
			hw_tui_fmt_bytes(cgroup_max, max_s, sizeof(max_s));
			double pct = ((double)cgroup_b / (double)cgroup_max) * 100.0;
			hw_etui_render_bar(&theme, pct, bar_w, 70.0, 90.0, HW_ETUI_TONE_AUTO, bar, sizeof(bar));
			snprintf(pct_raw, sizeof(pct_raw), "%.1f%%", pct);
			hw_etui_paint(&theme, hw_etui_pct_tone(pct, 70.0, 90.0), pct_raw, pct_p, sizeof(pct_p));
			snprintf(l3, sizeof(l3), "Memory:   %s %s (%s / %s)", bar, pct_p, cur_s, max_s);
		} else {
			snprintf(l3, sizeof(l3), "Memory:   %s", cur_s);
		}
		hdr_lines[n_hdr++] = l3;
	}
	hw_etui_render_box(out, &theme, "holyWisp Backbone Telemetry (wisp.baby parity)", sub, hdr_lines, n_hdr,
	                   HW_ETUI_TONE_CYAN);

	/* Overall Traffic box (from wisp.baby/live JSON). */
	if (has_live) {
		double down_bps = 0.0, up_bps = 0.0, peak_bps = 0.0;
		uint64_t sess_act = 0, strm_act = 0, byod = 0, cli_today = 0, cli_d30 = 0, spd_bytes = 0;
		uint64_t h5_b = 0, h5_s = 0, d7_b = 0, d7_s = 0, d30_b = 0, d30_s = 0, all_b = 0, all_s = 0;
		json_get_double(stats_json, "now", "downBps", &down_bps);
		json_get_double(stats_json, "now", "upBps", &up_bps);
		json_get_u64(stats_json, "now", "sessionsActive", &sess_act);
		json_get_u64(stats_json, "now", "streamsActive", &strm_act);
		json_get_double(stats_json, "peak24h", "bps", &peak_bps);
		json_get_u64(stats_json, "byodDomains", NULL, &byod);
		json_get_u64(stats_json, "clients", "today", &cli_today);
		json_get_u64(stats_json, "clients", "d30", &cli_d30);
		if (!json_get_u64(stats_json, "speedtest", "all", &spd_bytes)) {
			json_get_u64(stats_json, "speedtestBytes", NULL, &spd_bytes);
		}
		json_get_u64_3(stats_json, "totals", "h5", "bytes", &h5_b);
		json_get_u64_3(stats_json, "totals", "h5", "sessions", &h5_s);
		json_get_u64_3(stats_json, "totals", "d7", "bytes", &d7_b);
		json_get_u64_3(stats_json, "totals", "d7", "sessions", &d7_s);
		json_get_u64_3(stats_json, "totals", "d30", "bytes", &d30_b);
		json_get_u64_3(stats_json, "totals", "d30", "sessions", &d30_s);
		json_get_u64_3(stats_json, "totals", "all", "bytes", &all_b);
		json_get_u64_3(stats_json, "totals", "all", "sessions", &all_s);

		char dn_s[32], up_s2[32], cb_s[32], pk_s[32], spd_s[32];
		char dn_p[96], up_p2[96], cb_p[128], pk_p[96], sess_p[64], strm_p[64];
		fmt_bps(down_bps, dn_s, sizeof(dn_s));
		fmt_bps(up_bps, up_s2, sizeof(up_s2));
		fmt_bps(down_bps + up_bps, cb_s, sizeof(cb_s));
		fmt_bps(peak_bps, pk_s, sizeof(pk_s));
		hw_tui_fmt_bytes(spd_bytes, spd_s, sizeof(spd_s));
		hw_etui_paint(&theme, HW_ETUI_TONE_GREEN, dn_s, dn_p, sizeof(dn_p));
		hw_etui_paint(&theme, HW_ETUI_TONE_BLUE, up_s2, up_p2, sizeof(up_p2));
		hw_etui_paint_bold(&theme, HW_ETUI_TONE_CYAN, cb_s, cb_p, sizeof(cb_p));
		hw_etui_paint(&theme, HW_ETUI_TONE_MAGENTA, pk_s, pk_p, sizeof(pk_p));
		char sa_buf[32], st_buf[32];
		snprintf(sa_buf, sizeof(sa_buf), "%llu", (unsigned long long)sess_act);
		snprintf(st_buf, sizeof(st_buf), "%llu", (unsigned long long)strm_act);
		hw_etui_paint(&theme, HW_ETUI_TONE_WHITE, sa_buf, sess_p, sizeof(sess_p));
		hw_etui_paint(&theme, HW_ETUI_TONE_WHITE, st_buf, strm_p, sizeof(strm_p));

		char h5_bs[32], d7_bs[32], d30_bs[32], all_bs[32];
		hw_tui_fmt_bytes(h5_b, h5_bs, sizeof(h5_bs));
		hw_tui_fmt_bytes(d7_b, d7_bs, sizeof(d7_bs));
		hw_tui_fmt_bytes(d30_b, d30_bs, sizeof(d30_bs));
		hw_tui_fmt_bytes(all_b, all_bs, sizeof(all_bs));

		char t1[512], t2[512], t3[512], t4[512];
		snprintf(t1, sizeof(t1), "Down: %s  |  Up: %s  |  Combined: %s  |  Sessions: %s  |  Streams: %s", dn_p, up_p2,
		         cb_p, sess_p, strm_p);
		snprintf(t2, sizeof(t2),
		         "24h Peak: %s  |  BYOD Domains: %llu  |  Clients (today/30d): %llu/%llu  |  Speedtest: %s", pk_p,
		         (unsigned long long)byod, (unsigned long long)cli_today, (unsigned long long)cli_d30, spd_s);
		snprintf(t3, sizeof(t3),
		         "Totals: 5h %s (%llu sess) | 7d %s (%llu sess) | 30d %s (%llu sess) | All %s (%llu sess)", h5_bs,
		         (unsigned long long)h5_s, d7_bs, (unsigned long long)d7_s, d30_bs, (unsigned long long)d30_s, all_bs,
		         (unsigned long long)all_s);

		const char *t_lines[4];
		size_t nt = 0;
		t_lines[nt++] = t1;
		t_lines[nt++] = t2;
		t_lines[nt++] = t3;

		const char *tail_obj = json_find_key(stats_json, "tail");
		const char *tail_sites = tail_obj ? json_find_key(tail_obj, "sites") : NULL;
		const char *tail_edge = tail_sites ? json_find_key(tail_sites, "edge") : NULL;
		double spark_vals[128];
		size_t n_spark = 0;
		if (tail_edge) {
			if (*tail_edge == '[') {
				n_spark = json_get_double_array(tail_edge, spark_vals, 128);
			} else if (*tail_edge == '{') {
				const char *ba = json_find_key(tail_edge, "bps");
				if (!ba) ba = json_find_key(tail_edge, "downBps");
				if (ba) n_spark = json_get_double_array(ba, spark_vals, 128);
			}
		}
		if (n_spark >= 2) {
			int spark_w = theme.width - 20;
			if (spark_w < 16) spark_w = 16;
			if (spark_w > 64) spark_w = 64;
			char spark_p[384];
			hw_etui_render_sparkline(&theme, spark_vals, n_spark, spark_w, 0.0, HW_ETUI_TONE_CYAN, spark_p,
			                         sizeof(spark_p));
			snprintf(t4, sizeof(t4), "Live Trend: %s", spark_p);
			t_lines[nt++] = t4;
		}
		hw_etui_render_box(out, &theme, "Overall Traffic", NULL, t_lines, nt, HW_ETUI_TONE_GREEN);
	}

	if (has_runtime) {
		char c_act_s[32], c_act_p[96], st_act_s[32], st_act_p[96];
		snprintf(c_act_s, sizeof(c_act_s), "%llu", (unsigned long long)conn_act);
		hw_etui_paint(&theme, HW_ETUI_TONE_CYAN, c_act_s, c_act_p, sizeof(c_act_p));
		snprintf(st_act_s, sizeof(st_act_s), "%llu", (unsigned long long)st_act);
		hw_etui_paint(&theme, HW_ETUI_TONE_MAGENTA, st_act_s, st_act_p, sizeof(st_act_p));

		char in_s[32], out_s[32], tot_s[32];
		hw_tui_fmt_bytes(bytes_in, in_s, sizeof(in_s));
		hw_tui_fmt_bytes(bytes_out, out_s, sizeof(out_s));
		hw_tui_fmt_bytes(bytes_in + bytes_out, tot_s, sizeof(tot_s));

		uint64_t ref_sum = ref_rate + ref_lim + ref_rep;
		uint64_t blk_sum = blk_flt + blk_egr;
		char ref_s[48], ref_p[128];
		snprintf(ref_s, sizeof(ref_s), "refused %llu", (unsigned long long)ref_sum);
		hw_etui_paint(&theme, (ref_sum > 50 || blk_sum > 100) ? HW_ETUI_TONE_YELLOW : HW_ETUI_TONE_GREEN, ref_s, ref_p,
		              sizeof(ref_p));

		char r1[384], r2[384], r3[384];
		snprintf(r1, sizeof(r1), "Conns:   %s active / %llu total (WS %llu/%llu, WT %llu/%llu)", c_act_p,
		         (unsigned long long)conn_tot, (unsigned long long)ws_act, (unsigned long long)ws_tot,
		         (unsigned long long)wt_act, (unsigned long long)wt_tot);
		snprintf(r2, sizeof(r2), "Streams: %s active / %llu total | Bytes: in %s / out %s (total %s)", st_act_p,
		         (unsigned long long)st_tot, in_s, out_s, tot_s);
		snprintf(r3, sizeof(r3),
		         "Defense: %s (rate %llu, lim %llu, rep %llu) | blocked %llu (filter %llu, egress %llu)", ref_p,
		         (unsigned long long)ref_rate, (unsigned long long)ref_lim, (unsigned long long)ref_rep,
		         (unsigned long long)blk_sum, (unsigned long long)blk_flt, (unsigned long long)blk_egr);
		const char *rt_lines[3] = {r1, r2, r3};
		hw_etui_render_box(out, &theme, "Overall Runtime (since service start)", NULL, rt_lines, 3, HW_ETUI_TONE_BLUE);
	}

	/* Per-site box (from wisp.baby/live JSON). */
	const char *sites_arr = json_find_key(stats_json, "sites");
	if (sites_arr && *sites_arr == '[') {
		char s_lines_buf[16][640];
		const char *s_lines[16];
		size_t ns = 0;
		const char *p = skip_ws(sites_arr + 1);
		while (*p && *p != ']' && ns < 16) {
			if (*p == '{') {
				const char *obj = p;
				char sname[64] = "-", city[64] = "-", country[32] = "-";
				int up = 0;
				double dn = 0.0, u = 0.0;
				uint64_t sess = 0, strm = 0;
				json_get_str(obj, "site", NULL, sname, sizeof(sname));
				json_get_str(obj, "city", NULL, city, sizeof(city));
				json_get_str(obj, "country", NULL, country, sizeof(country));
				json_get_bool(obj, "up", &up);
				json_get_double(obj, "downBps", NULL, &dn);
				json_get_double(obj, "upBps", NULL, &u);
				json_get_u64(obj, "sessionsActive", NULL, &sess);
				json_get_u64(obj, "streamsActive", NULL, &strm);

				char sname_p[128], bdg[96], dn_s[32], dn_p[96], up_s2[32], up_p2[96];
				hw_etui_paint_bold(&theme, HW_ETUI_TONE_WHITE, sname, sname_p, sizeof(sname_p));
				hw_etui_badge(&theme, up ? "UP" : "DOWN", up ? HW_ETUI_TONE_OK : HW_ETUI_TONE_ERROR, bdg, sizeof(bdg));
				fmt_bps(dn, dn_s, sizeof(dn_s));
				fmt_bps(u, up_s2, sizeof(up_s2));
				hw_etui_paint(&theme, HW_ETUI_TONE_GREEN, dn_s, dn_p, sizeof(dn_p));
				hw_etui_paint(&theme, HW_ETUI_TONE_BLUE, up_s2, up_p2, sizeof(up_p2));
				char loc_s[128];
				if (city[0] && country[0] && strcmp(city, country) != 0 && strcmp(city, "-") != 0) {
					snprintf(loc_s, sizeof(loc_s), "%s, %s", city, country);
				} else if (country[0] && strcmp(country, "-") != 0) {
					snprintf(loc_s, sizeof(loc_s), "%s", country);
				} else {
					snprintf(loc_s, sizeof(loc_s), "%s", city[0] ? city : "-");
				}
				snprintf(s_lines_buf[ns], sizeof(s_lines_buf[ns]),
				         "%s (%s) %s down=%s up=%s sess=%llu streams=%llu", sname_p, loc_s, bdg, dn_p,
				         up_p2, (unsigned long long)sess, (unsigned long long)strm);
				s_lines[ns] = s_lines_buf[ns];
				ns++;
			}
			p = skip_json_value(p);
			p = skip_ws(p);
			if (*p == ',') p = skip_ws(p + 1);
		}
		if (ns > 0) hw_etui_render_box(out, &theme, "Sites", NULL, s_lines, ns, HW_ETUI_TONE_CYAN);
	}

	/* Per-domain horizontal bar chart (from wisp.baby/live JSON). */
	const char *doms_arr = json_find_key(stats_json, "domains");
	const char *dtot_obj = json_find_key(stats_json, "domainTotals");
	if (doms_arr && *doms_arr == '[') {
		enum {
			MAX_DOMS = 32
		};
		hw_etui_hbar_item items[MAX_DOMS];
		char labels[MAX_DOMS][64];
		char vlabels[MAX_DOMS][32];
		char extras[MAX_DOMS][128];
		char chart_buf[MAX_DOMS][640];
		char *chart_ptrs[MAX_DOMS];
		const char *chart_const[MAX_DOMS];
		size_t nd = 0;

		const char *p = skip_ws(doms_arr + 1);
		while (*p && *p != ']' && nd < MAX_DOMS) {
			if (*p == '{') {
				const char *obj = p;
				char key[64] = "", lbl[64] = "";
				double dn = 0.0, u = 0.0;
				uint64_t sess = 0, tot_b = 0;
				json_get_str(obj, "key", NULL, key, sizeof(key));
				if (!json_get_str(obj, "label", NULL, lbl, sizeof(lbl))) copy_str(lbl, sizeof(lbl), key);
				json_get_double(obj, "downBps", NULL, &dn);
				json_get_double(obj, "upBps", NULL, &u);
				json_get_u64(obj, "sessionsActive", NULL, &sess);
				if (dtot_obj && key[0]) {
					const char *dk = json_find_key(dtot_obj, key);
					if (dk) {
						if (!json_get_u64(dk, "all", "bytes", &tot_b)) json_get_u64(dk, "d30", "bytes", &tot_b);
					}
				}
				double comb = dn + u;
				copy_str(labels[nd], sizeof(labels[nd]), lbl);
				fmt_bps(comb, vlabels[nd], sizeof(vlabels[nd]));
				char ex_raw[96];
				if (theme.width >= 92) {
					char tb_s[32];
					hw_tui_fmt_bytes(tot_b, tb_s, sizeof(tb_s));
					snprintf(ex_raw, sizeof(ex_raw), "sess=%llu tot=%s", (unsigned long long)sess, tb_s);
				} else {
					snprintf(ex_raw, sizeof(ex_raw), "s=%llu", (unsigned long long)sess);
				}
				hw_etui_paint(&theme, HW_ETUI_TONE_GRAY, ex_raw, extras[nd], sizeof(extras[nd]));

				items[nd].label = labels[nd];
				items[nd].value = comb;
				items[nd].value_label = vlabels[nd];
				items[nd].extra = extras[nd];
				items[nd].tone = HW_ETUI_TONE_AUTO;
				chart_ptrs[nd] = chart_buf[nd];
				chart_const[nd] = chart_buf[nd];
				nd++;
			}
			p = skip_json_value(p);
			p = skip_ws(p);
			if (*p == ',') p = skip_ws(p + 1);
		}
		if (nd > 0) {
			size_t n_lines = hw_etui_render_hbar_chart(&theme, items, nd, theme.width - 4, chart_ptrs,
			                                           sizeof(chart_buf[0]));
			hw_etui_render_box(out, &theme, "Domains", NULL, chart_const, n_lines, HW_ETUI_TONE_MAGENTA);
		}
	}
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
			copy_str(urls[n_urls++], sizeof(urls[0]), "https://wisp.baby/live");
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

	char role[32], node[64], parent[64];
	if (hw_etui_read_shell_topology(role, sizeof(role), node, sizeof(node), parent, sizeof(parent)) == 0) {
		hw_etui_theme et;
		hw_etui_theme_init(&et, -1, 0, argc, argv, fp);
		char topo[256];
		if (strcmp(role, "container") == 0) {
			hw_etui_container_label(&et, node, parent, topo, sizeof(topo));
		} else if (strcmp(node, "frvr") == 0) {
			hw_etui_frvr_wordmark(&et, topo, sizeof(topo));
		} else {
			hw_etui_paint_bold(&et, HW_ETUI_TONE_FRVR_CYAN, node, topo, sizeof(topo));
		}
		hw_tui_kv(&ctx, "topology", topo);
	}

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
		      "  cmds=\"top live list start stop restart reload status stats pm cold version urls links whoami "
		      "enable disable build dev preview bake "
		      "completion vendor-update vault-invite env ci mcp audit edge-audit edge-update anomalies libs test "
		      "cf domain filter graph rbac site update self-update add remove auth backup backups deploy-static "
		      "install pack pkg pm-build pm-deploy pm-verify publish run doctor setup mdn node-docs roblox "
		      "roblox-fetch roblox-seed -c -T -t -s --help --version\"\n"
		      "  if [[ ${COMP_CWORD} -eq 1 ]]; then\n"
		      "    COMPREPLY=( $(compgen -W \"${cmds}\" -- \"${cur}\") )\n"
		      "    return 0\n"
		      "  fi\n"
		      "  case \"${COMP_WORDS[1]}\" in\n"
		      "    top|live)\n"
		      "      COMPREPLY=( $(compgen -W \"--once --json --interval --limit --sort --all-nics --ascii --help\" "
		      "-- \"${cur}\") ) ;;\n"
		      "    ci)\n"
		      "      COMPREPLY=( $(compgen -W \"serve status repos targets runs latest watch logs trigger hooks\" "
		      "-- \"${cur}\") ) ;;\n"
		      "    cf)\n"
		      "      COMPREPLY=( $(compgen -W \"status dns pages deploy cutover sync-creds\" -- \"${cur}\") ) ;;\n"
		      "    pm)\n"
		      "      COMPREPLY=( $(compgen -W \"install add remove audit test build deploy verify publish run pack "
		      "ls list info search browse sync whoami login logout\" -- \"${cur}\") ) ;;\n"
		      "    backup|backups|cold)\n"
		      "      COMPREPLY=( $(compgen -W \"status list ls snapshots pull verify restore --json\" "
		      "-- \"${cur}\") ) ;;\n"
		      "    env)\n"
		      "      if [[ ${COMP_CWORD} -eq 2 ]]; then\n"
		      "        COMPREPLY=( $(compgen -W \"profiles up enter create list exec pool ssh url destroy snapshot "
		      "export import capacity\" -- \"${cur}\") )\n"
		      "      else\n"
		      "        COMPREPLY=( $(compgen -f -- \"${cur}\") )\n"
		      "      fi ;;\n"
		      "    list)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --local-only --remote-only --watch --width --color --no-color\" "
		      "-- \"${cur}\") ) ;;\n"
		      "    start|stop|restart|reload|status)\n"
		      "      COMPREPLY=( $(compgen -W \"all holywisp holywisp-ci holywisp-warp-egress edge-mail --host --remote --json --color --no-color --help\" "
		      "-- \"${cur}\") ) ;;\n"
		      "    stats)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --url --local --watch --width --color --no-color\" -- "
		      "\"${cur}\") ) ;;\n"
		      "    test)\n"
		      "      COMPREPLY=( $(compgen -W \"quick core edge apps web mcp all --accelerate --json\" -- "
		      "\"${cur}\") ) ;;\n"
		      "    filter)\n"
		      "      COMPREPLY=( $(compgen -W \"check bulkcheck vendors --json\" -- \"${cur}\") ) ;;\n"
		      "    domain|site|rbac)\n"
		      "      COMPREPLY=( $(compgen -W \"list add remove status enable disable reload --json\" -- "
		      "\"${cur}\") ) ;;\n"
		      "    completion)\n"
		      "      COMPREPLY=( $(compgen -W \"bash zsh fish install\" -- \"${cur}\") ) ;;\n"
		      "    audit|edge-audit|anomalies|libs|urls|links|whoami|version|graph)\n"
		      "      COMPREPLY=( $(compgen -W \"--json --color --no-color --help\" -- \"${cur}\") ) ;;\n"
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
		      "    'start:Start a holywisp service or standalone process'\n"
		      "    'stop:Stop a holywisp service or standalone process'\n"
		      "    'restart:Restart a holywisp service or standalone process'\n"
		      "    'reload:Reload a holywisp service or standalone process'\n"
		      "    'status:Show status for one or all holywisp services'\n"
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
		      "complete -c holywisp -n '__fish_use_subcommand' -a 'list start stop restart reload status stats pm "
		      "cold version urls links whoami "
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
		if (strcmp(argv[i], "--width") == 0) {
			i++;
			continue;
		}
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
	char src_label[256];
	char ssh_err[192] = "";
	copy_str(src_label, sizeof(src_label), dir);

	if (n_sites == 0 && !sites_dir_override) {
		const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
		if (env_edge && env_edge[0]) {
			const char *edge_host = env_edge;
			char host[128];
			get_hostname_safe(host, sizeof(host));
			if (strcmp(host, edge_host) != 0) {
				size_t rcount = 0;
				if (fetch_remote_sites(edge_host, sites, HW_EDGE_MAX_SITES, &rcount, ssh_err, sizeof(ssh_err)) == 0) {
					n_sites = rcount;
					snprintf(src_label, sizeof(src_label), "%s:%s", edge_host, HW_EDGE_DEFAULT_SITES_DIR);
				} else {
					snprintf(src_label, sizeof(src_label), "%s (ssh %s failed: check SSH or HOLYWISP_EDGE_HOST)", dir,
					         edge_host);
				}
			}
		}
	}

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
		json_write_str(fp, src_label);
		fprintf(fp, ",\n  \"count\": %zu,\n  \"urls\": [", total);
		size_t emitted = 0;
		for (size_t i = 0; i < n_sites; i++) {
			for (size_t j = 0; j < sites[i].host_count; j++) {
				const char *h = sites[i].hosts[j];
				if (filter && !str_contains_ci(h, filter) && !str_contains_ci(sites[i].file, filter)) continue;
				char url[256];
				snprintf(url, sizeof(url), "https://%.191s", h);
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

	hw_etui_theme theme;
	init_etui_theme(&theme, &ctx);
	render_site_links_section(fp, &theme, &ctx, sites, n_sites, filter, src_label, 1);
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

static const char *fmt_y_bps(double val, char *buf, size_t cap) {
	if (val >= 1e9)
		snprintf(buf, cap, "%.1fG", val / 1e9);
	else if (val >= 1e6)
		snprintf(buf, cap, "%.0fM", val / 1e6);
	else if (val >= 1e3)
		snprintf(buf, cap, "%.0fK", val / 1e3);
	else
		snprintf(buf, cap, "%.0fb", val < 0.0 ? 0.0 : val);
	return buf;
}

static void render_table_from_text(FILE *fp, const hw_etui_theme *theme, const char *title, const char *subtitle,
                                   const char *text, const hw_etui_col *cols, size_t n_cols, hw_etui_tone border_tone,
                                   int is_libs, int is_audit) {
	if (!text || !text[0]) {
		const char *empty_line = "(no data)";
		hw_etui_render_box(fp, theme, title, subtitle, &empty_line, 1, border_tone);
		return;
	}
	enum {
		MAX_PARSED_ROWS = 128,
		MAX_PARSED_COLS = 8
	};
	if (n_cols > MAX_PARSED_COLS) n_cols = MAX_PARSED_COLS;

	char(*cells)[MAX_PARSED_COLS][256] = calloc(MAX_PARSED_ROWS, sizeof(*cells));
	const char *(*row_ptrs)[MAX_PARSED_COLS] = calloc(MAX_PARSED_ROWS, sizeof(*row_ptrs));
	const char *const **table_rows = calloc(MAX_PARSED_ROWS, sizeof(*table_rows));
	if (!cells || !row_ptrs || !table_rows) {
		free(cells);
		free(row_ptrs);
		free(table_rows);
		return;
	}

	size_t n_rows = 0;
	int skipped_header = 0;
	const char *p = text;
	while (*p && n_rows < MAX_PARSED_ROWS) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		char line[512];
		if (llen >= sizeof(line)) llen = sizeof(line) - 1;
		memcpy(line, p, llen);
		line[llen] = '\0';
		p = nl ? nl + 1 : p + llen;

		/* Trim leading/trailing whitespace */
		char *s = line;
		while (*s == ' ' || *s == '\t' || *s == '\r') s++;
		size_t sl = strlen(s);
		while (sl > 0 && (s[sl - 1] == ' ' || s[sl - 1] == '\t' || s[sl - 1] == '\r')) s[--sl] = '\0';
		if (sl == 0) continue;

		/* Skip plain header line from hw_ops_* text table */
		if (!skipped_header) {
			if ((is_libs && strncmp(s, "library", 7) == 0) || (is_audit && strncmp(s, "TIMESTAMP", 9) == 0)) {
				skipped_header = 1;
				continue;
			}
		}

		/* Tokenize columns */
		size_t c = 0;
		char *q = s;
		while (*q && c < n_cols) {
			while (*q == ' ' || *q == '\t') q++;
			if (!*q) break;
			if (c + 1 == n_cols) {
				copy_str(cells[n_rows][c], sizeof(cells[n_rows][c]), q);
				c++;
				break;
			}
			char *start = q;
			while (*q && *q != ' ' && *q != '\t') q++;
			size_t tok_len = (size_t)(q - start);
			if (tok_len >= sizeof(cells[n_rows][c])) tok_len = sizeof(cells[n_rows][c]) - 1;
			memcpy(cells[n_rows][c], start, tok_len);
			cells[n_rows][c][tok_len] = '\0';
			c++;
		}
		if (c == 0) continue;
		while (c < n_cols) {
			copy_str(cells[n_rows][c], sizeof(cells[n_rows][c]), "-");
			c++;
		}

		/* Apply semantic coloring / badges */
		if (is_libs) {
			char raw_name[128], raw_map[32], raw_st[64];
			copy_str(raw_name, sizeof(raw_name), cells[n_rows][0]);
			copy_str(raw_map, sizeof(raw_map), cells[n_rows][1]);
			copy_str(raw_st, sizeof(raw_st), cells[n_rows][3]);
			hw_etui_paint(theme, HW_ETUI_TONE_CYAN, raw_name, cells[n_rows][0], sizeof(cells[n_rows][0]));
			hw_etui_paint(theme, strcmp(raw_map, "yes") == 0 ? HW_ETUI_TONE_GREEN : HW_ETUI_TONE_GRAY, raw_map,
			              cells[n_rows][1], sizeof(cells[n_rows][1]));
			if (strcmp(raw_st, "healthy") == 0) {
				hw_etui_badge(theme, "HEALTHY", HW_ETUI_TONE_OK, cells[n_rows][3], sizeof(cells[n_rows][3]));
			} else if (strcmp(raw_st, "on-disk") == 0) {
				hw_etui_badge(theme, "ON-DISK", HW_ETUI_TONE_NEUTRAL, cells[n_rows][3], sizeof(cells[n_rows][3]));
			} else {
				hw_etui_badge(theme, raw_st, HW_ETUI_TONE_WARN, cells[n_rows][3], sizeof(cells[n_rows][3]));
			}
		} else if (is_audit) {
			char raw_ts[64], raw_act[64], raw_ok[32];
			copy_str(raw_ts, sizeof(raw_ts), cells[n_rows][0]);
			copy_str(raw_act, sizeof(raw_act), cells[n_rows][1]);
			copy_str(raw_ok, sizeof(raw_ok), cells[n_rows][3]);
			hw_etui_paint(theme, HW_ETUI_TONE_GRAY, raw_ts, cells[n_rows][0], sizeof(cells[n_rows][0]));
			hw_etui_paint(theme, HW_ETUI_TONE_CYAN, raw_act, cells[n_rows][1], sizeof(cells[n_rows][1]));
			if (str_contains_ci(raw_ok, "ok")) {
				hw_etui_badge(theme, "OK", HW_ETUI_TONE_OK, cells[n_rows][3], sizeof(cells[n_rows][3]));
			} else {
				hw_etui_badge(theme, "ERR", HW_ETUI_TONE_ERROR, cells[n_rows][3], sizeof(cells[n_rows][3]));
			}
		}

		for (size_t k = 0; k < n_cols; k++) row_ptrs[n_rows][k] = cells[n_rows][k];
		table_rows[n_rows] = row_ptrs[n_rows];
		n_rows++;
	}

	if (title && title[0]) {
		char sub_buf[128];
		snprintf(sub_buf, sizeof(sub_buf), "%s%s%zu row%s", subtitle ? subtitle : "", subtitle ? "  |  " : "", n_rows,
		         n_rows == 1 ? "" : "s");
		char info_line[256];
		snprintf(info_line, sizeof(info_line), "Total entries: %zu", n_rows);
		const char *lines[1] = {info_line};
		hw_etui_render_box(fp, theme, title, sub_buf, lines, 1, border_tone);
	}

	if (n_rows > 0) {
		hw_etui_table tbl;
		tbl.out = fp;
		tbl.theme = theme;
		tbl.cols = cols;
		tbl.n_cols = n_cols;
		tbl.rows = table_rows;
		tbl.n_rows = n_rows;
		tbl.total_row = NULL;
		tbl.border_tone = HW_ETUI_TONE_DARK_GRAY;
		hw_etui_render_table(&tbl);
	}

	free(cells);
	free(row_ptrs);
	free(table_rows);
}

static int run_ops_graph_cli(int argc, char **argv) {
	int json_mode = has_flag(argc, argv, "--json");
	const char *mode = "all";
	const char *win = get_opt(argc, argv, "--window");
	const char *url = get_opt(argc, argv, "--url");
	const char *width_opt = get_opt(argc, argv, "--width");
	const char *height_opt = get_opt(argc, argv, "--height");
	int local_only = has_flag(argc, argv, "--local-only");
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
	if (!win || !win[0]) win = "10m";
	if (!url || !url[0]) url = "https://wisp.baby/live";

	if (json_mode) {
		hw_buf args;
		hw_buf_init(&args);
		buf_append_str(&args, "{\"mode\":");
		hw_dt_buf_append_json_str(&args, mode);
		buf_append_str(&args, ",\"window\":");
		hw_dt_buf_append_json_str(&args, win);
		buf_append_str(&args, ",\"url\":");
		hw_dt_buf_append_json_str(&args, url);
		buf_append_str(&args, "}");
		(void)hw_buf_append_u8(&args, '\0');

		hw_buf out;
		hw_buf_init(&out);
		int is_err = 0;
		int rc = hw_ops_graph((const char *)hw_buf_head(&args), &out, &is_err);
		json_buf_print_field_or_raw(stdout, (const char *)hw_buf_head(&out), "formatted", NULL, 1);
		hw_buf_free(&args);
		hw_buf_free(&out);
		return (rc == 0 && !is_err) ? 0 : 1;
	}

	hw_tui_ctx ctx;
	init_tui_from_args(&ctx, stdout, argc, argv);
	hw_etui_theme theme;
	init_etui_theme(&theme, &ctx);
	if (width_opt && width_opt[0]) {
		int w = (int)strtol(width_opt, NULL, 10);
		if (w >= 48 && w <= 512) theme.width = w;
	}
	int chart_h = 8;
	if (height_opt && height_opt[0]) {
		int h = (int)strtol(height_opt, NULL, 10);
		if (h >= 3 && h <= 16) chart_h = h;
	}

	char *body = malloc(262144);
	if (!body) return 1;
	int status = 0;
	long latency_ms = 0;
	char err[256] = "";
	int ok = (hw_edge_http_get(url, body, 262144, &status, &latency_ms, err, sizeof(err)) == 0 && status >= 200 &&
	          status < 300);
	if (!ok) {
		char msg[320];
		snprintf(msg, sizeof(msg), "Unable to fetch %s (HTTP %d%s%s)", url, status, err[0] ? ": " : "", err);
		const char *lines[1] = {msg};
		char title[96];
		snprintf(title, sizeof(title), "holyWisp Graph [%s / %s]", mode, win);
		hw_etui_render_box(stdout, &theme, title, "UNAVAILABLE", lines, 1, HW_ETUI_TONE_RED);
		free(body);
		return 1;
	}

	double down_bps = 0.0, up_bps = 0.0, peak_bps = 0.0;
	uint64_t sess_act = 0, strm_act = 0, step_ms = 2000;
	uint64_t h5_b = 0, d7_b = 0, all_b = 0;
	json_get_double(body, "now", "downBps", &down_bps);
	json_get_double(body, "now", "upBps", &up_bps);
	json_get_u64(body, "now", "sessionsActive", &sess_act);
	json_get_u64(body, "now", "streamsActive", &strm_act);
	json_get_double(body, "peak24h", "bps", &peak_bps);
	json_get_u64(body, "tail", "step", &step_ms);
	json_get_u64_3(body, "totals", "h5", "bytes", &h5_b);
	json_get_u64_3(body, "totals", "d7", "bytes", &d7_b);
	json_get_u64_3(body, "totals", "all", "bytes", &all_b);
	double now_bps = down_bps + up_bps;

	/* Header box */
	char title[96], sub[128];
	snprintf(title, sizeof(title), "holyWisp Graph [%s / %s]", mode, win);
	snprintf(sub, sizeof(sub), "%s (%ldms)", url, latency_ms);

	char now_s[32], dn_s[32], up_s[32], pk_s[32], h5_s[32], d7_s[32], all_s[32];
	fmt_bps(now_bps, now_s, sizeof(now_s));
	fmt_bps(down_bps, dn_s, sizeof(dn_s));
	fmt_bps(up_bps, up_s, sizeof(up_s));
	fmt_bps(peak_bps, pk_s, sizeof(pk_s));
	hw_tui_fmt_bytes(h5_b, h5_s, sizeof(h5_s));
	hw_tui_fmt_bytes(d7_b, d7_s, sizeof(d7_s));
	hw_tui_fmt_bytes(all_b, all_s, sizeof(all_s));

	char now_p[96], dn_p[96], up_p[96], pk_p[96], badge[96];
	hw_etui_badge(&theme, "LIVE", HW_ETUI_TONE_OK, badge, sizeof(badge));
	hw_etui_paint_bold(&theme, HW_ETUI_TONE_CYAN, now_s, now_p, sizeof(now_p));
	hw_etui_paint(&theme, HW_ETUI_TONE_GREEN, dn_s, dn_p, sizeof(dn_p));
	hw_etui_paint(&theme, HW_ETUI_TONE_BLUE, up_s, up_p, sizeof(up_p));
	hw_etui_paint(&theme, HW_ETUI_TONE_MAGENTA, pk_s, pk_p, sizeof(pk_p));

	char h1[512], h2[512];
	snprintf(h1, sizeof(h1), "%s  Now: %s  (Down %s | Up %s)  |  Sessions: %llu  |  Streams: %llu", badge, now_p, dn_p,
	         up_p, (unsigned long long)sess_act, (unsigned long long)strm_act);
	snprintf(h2, sizeof(h2), "24h Peak: %s  |  Totals: 5h %s | 7d %s | All %s", pk_p, h5_s, d7_s, all_s);
	const char *hlines[2] = {h1, h2};
	hw_etui_render_box(stdout, &theme, title, sub, hlines, 2, HW_ETUI_TONE_CYAN);

	int show_traffic = (strcmp(mode, "all") == 0 || strcmp(mode, "traffic") == 0);
	int show_domains = (strcmp(mode, "all") == 0 || strcmp(mode, "domains") == 0);
	int show_system = (strcmp(mode, "all") == 0 || strcmp(mode, "system") == 0);

	/* Braille Throughput Chart box */
	const char *tail_obj = json_find_key(body, "tail");
	const char *tail_sites = tail_obj ? json_find_key(tail_obj, "sites") : NULL;
	const char *tail_edge = tail_sites ? json_find_key(tail_sites, "edge") : NULL;
	if (show_traffic) {
		double series[128];
		size_t n_series = 0;
		if (tail_edge) {
			if (*tail_edge == '[') {
				n_series = json_get_double_array(tail_edge, series, 128);
			} else if (*tail_edge == '{') {
				const char *ba = json_find_key(tail_edge, "bps");
				if (!ba) ba = json_find_key(tail_edge, "downBps");
				if (ba) n_series = json_get_double_array(ba, series, 128);
			}
		}
		if (n_series > 0) {
			double vmin = series[0], vmax = series[0], vsum = 0.0;
			for (size_t i = 0; i < n_series; i++) {
				if (series[i] < vmin) vmin = series[i];
				if (series[i] > vmax) vmax = series[i];
				vsum += series[i];
			}
			double vavg = vsum / (double)n_series;
			int inner_w = theme.width - 4;
			if (inner_w < 32) inner_w = 32;

			char(*blines)[1024] = calloc(20, sizeof(*blines));
			const char *bptrs[20];
			if (blines) {
				for (size_t i = 0; i < 20; i++) bptrs[i] = blines[i];
				size_t n_bl = hw_etui_render_braille_chart(&theme, series, n_series, inner_w, chart_h, 0.0, 0.0,
				                                           HW_ETUI_TONE_CYAN, fmt_y_bps, (char *const *)bptrs, 18,
				                                           1024);
				char min_s[32], avg_s[32], max_s[32], span_s[128];
				fmt_bps(vmin, min_s, sizeof(min_s));
				fmt_bps(vavg, avg_s, sizeof(avg_s));
				fmt_bps(vmax, max_s, sizeof(max_s));
				unsigned long long span_sec = ((unsigned long long)n_series * step_ms) / 1000ull;
				snprintf(span_s, sizeof(span_s), "%llus (%zu×%.0fs)", span_sec, n_series, (double)step_ms / 1000.0);
				snprintf(blines[n_bl], 1024, "min=%s  avg=%s  max=%s  now=%s  |  %s", min_s, avg_s, max_s, now_s,
				         span_s);
				hw_etui_render_box(stdout, &theme, "Throughput (edge)", "Unicode Braille", bptrs, n_bl + 1,
				                   HW_ETUI_TONE_GREEN);
				free(blines);
			}
		}
	}

	/* Domains breakdown box with hbars + sparklines */
	if (show_domains) {
		const char *doms = json_find_key(body, "domains");
		const char *tail_doms = tail_obj ? json_find_key(tail_obj, "domains") : NULL;
		if (doms && *doms == '[') {
			char(*dlines)[1024] = calloc(16, sizeof(*dlines));
			const char *dptrs[16];
			hw_etui_hbar_item items[16];
			char dlabels[16][64], dvals[16][32], dextras[16][256];
			size_t nd = 0;

			const char *p = skip_ws(doms + 1);
			while (*p && *p != ']' && nd < 16) {
				if (*p != '{') {
					p = skip_json_value(p);
				} else {
					char key[64] = "", lbl[64] = "";
					double db = 0.0, ub = 0.0;
					uint64_t ds = 0;
					json_get_str(p, "key", NULL, key, sizeof(key));
					json_get_str(p, "label", NULL, lbl, sizeof(lbl));
					json_get_double(p, "downBps", NULL, &db);
					json_get_double(p, "upBps", NULL, &ub);
					json_get_u64(p, "sessionsActive", NULL, &ds);
					if (!lbl[0]) copy_str(lbl, sizeof(lbl), key[0] ? key : "unknown");
					copy_str(dlabels[nd], sizeof(dlabels[nd]), lbl);
					fmt_bps(db + ub, dvals[nd], sizeof(dvals[nd]));

					char spk[192] = "";
					if (tail_doms && key[0]) {
						const char *td = json_find_key(tail_doms, key);
						double dser[64];
						size_t nds = td ? json_get_double_array(td, dser, 64) : 0;
						if (nds >= 2) {
							hw_etui_render_sparkline(&theme, dser, nds, 14, 0.0, HW_ETUI_TONE_CYAN, spk, sizeof(spk));
						}
					}
					if (spk[0]) {
						snprintf(dextras[nd], sizeof(dextras[nd]), "sess=%-3llu %s", (unsigned long long)ds, spk);
					} else {
						snprintf(dextras[nd], sizeof(dextras[nd]), "sess=%llu", (unsigned long long)ds);
					}

					items[nd].label = dlabels[nd];
					items[nd].value = db + ub;
					items[nd].value_label = dvals[nd];
					items[nd].extra = dextras[nd];
					items[nd].tone = HW_ETUI_TONE_AUTO;
					nd++;
					p = skip_json_value(p);
				}
				p = skip_ws(p);
				if (*p == ',') p = skip_ws(p + 1);
			}
			if (nd > 0 && dlines) {
				for (size_t i = 0; i < nd; i++) dptrs[i] = dlines[i];
				int inner_w = theme.width - 4;
				if (inner_w < 40) inner_w = 40;
				hw_etui_render_hbar_chart(&theme, items, nd, inner_w, (char *const *)dptrs, 1024);
				hw_etui_render_box(stdout, &theme, "Domains", "rate + trend", dptrs, nd, HW_ETUI_TONE_MAGENTA);
			}
			free(dlines);
		}
	}

	/* Site / System box */
	if (show_system) {
		const char *sites = json_find_key(body, "sites");
		char slines_buf[4][512];
		const char *slines[4];
		size_t ns = 0;
		if (sites && *sites == '[') {
			const char *p = skip_ws(sites + 1);
			while (*p && *p != ']' && ns < 4) {
				if (*p == '{') {
					char site[64] = "", city[64] = "", country[16] = "";
					int up = 0;
					double db = 0.0, ub = 0.0;
					uint64_t ss = 0, st = 0;
					json_get_str(p, "site", NULL, site, sizeof(site));
					json_get_str(p, "city", NULL, city, sizeof(city));
					json_get_str(p, "country", NULL, country, sizeof(country));
					json_get_bool(p, "up", &up);
					json_get_double(p, "downBps", NULL, &db);
					json_get_double(p, "upBps", NULL, &ub);
					json_get_u64(p, "sessionsActive", NULL, &ss);
					json_get_u64(p, "streamsActive", NULL, &st);
					char dbs[32], ubs[32], badge_up[64];
					fmt_bps(db, dbs, sizeof(dbs));
					fmt_bps(ub, ubs, sizeof(ubs));
					hw_etui_badge(&theme, up ? "UP" : "DOWN", up ? HW_ETUI_TONE_OK : HW_ETUI_TONE_ERROR, badge_up,
					              sizeof(badge_up));
					char loc_s[128];
					if (city[0] && country[0] && strcmp(city, country) != 0) {
						snprintf(loc_s, sizeof(loc_s), "%s, %s", city, country);
					} else if (country[0]) {
						snprintf(loc_s, sizeof(loc_s), "%s", country);
					} else {
						snprintf(loc_s, sizeof(loc_s), "%s", city[0] ? city : "-");
					}
					snprintf(slines_buf[ns], sizeof(slines_buf[ns]),
					         "%s (%s) %s down=%s up=%s sess=%llu streams=%llu", site[0] ? site : "edge", loc_s,
					         badge_up, dbs, ubs, (unsigned long long)ss, (unsigned long long)st);
					slines[ns] = slines_buf[ns];
					ns++;
				}
				p = skip_json_value(p);
				p = skip_ws(p);
				if (*p == ',') p = skip_ws(p + 1);
			}
		}
		if (ns > 0) {
			hw_etui_render_box(stdout, &theme, "Sites", NULL, slines, ns, HW_ETUI_TONE_BLUE);
		}
		if (strcmp(mode, "system") == 0 && !local_only) {
			const char *env_edge = getenv("HOLYWISP_EDGE_HOST");
			if (env_edge && env_edge[0]) {
				hw_edge_host_metrics hm;
				memset(&hm, 0, sizeof(hm));
				if (fetch_remote_edge_snapshot(env_edge, 0, 0, &hm, NULL, 0, NULL, NULL, 0, NULL) == 0 && hm.valid) {
					render_host_banner(stdout, &theme, &hm, env_edge);
				}
			}
		}
	}

	free(body);
	return 0;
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
	const char *txt = (const char *)hw_buf_head(&out);
	if (json_mode || !txt) {
		json_buf_print_field_or_raw(stdout, txt, "table", "Audit Log:", json_mode);
	} else {
		hw_tui_ctx ctx;
		init_tui_from_args(&ctx, stdout, argc, argv);
		hw_etui_theme theme;
		init_etui_theme(&theme, &ctx);
		char tbl_buf[65536];
		if (json_get_str_unescaped(txt, "table", tbl_buf, sizeof(tbl_buf))) {
			static const hw_etui_col cols[] = {
			    {"timestamp", HW_ETUI_ALIGN_LEFT, 1, 10, 22}, {"action", HW_ETUI_ALIGN_LEFT, 1, 6, 20},
			    {"target", HW_ETUI_ALIGN_LEFT, 2, 6, 28},     {"status", HW_ETUI_ALIGN_LEFT, 1, 4, 10},
			    {"request_ip", HW_ETUI_ALIGN_LEFT, 3, 7, 20},
			};
			render_table_from_text(stdout, &theme, "holyWisp Audit Log", NULL, tbl_buf, cols, 5, HW_ETUI_TONE_CYAN, 0,
			                       1);
		} else {
			json_buf_print_field_or_raw(stdout, txt, "table", "Audit Log:", 0);
		}
	}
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
	const char *txt = (const char *)hw_buf_head(&out);
	if (json_mode || !txt) {
		json_buf_print_field_or_raw(stdout, txt, "formatted", NULL, json_mode);
	} else {
		hw_tui_ctx ctx;
		init_tui_from_args(&ctx, stdout, argc, argv);
		hw_etui_theme theme;
		init_etui_theme(&theme, &ctx);
		char fmt_buf[16384];
		if (json_get_str_unescaped(txt, "formatted", fmt_buf, sizeof(fmt_buf))) {
			int has_findings = (strstr(fmt_buf, "0 finding(s)") == NULL);
			hw_etui_tone tone = has_findings ? HW_ETUI_TONE_YELLOW : HW_ETUI_TONE_GREEN;
			const char *badge_lbl = has_findings ? "ALERT" : "CLEAN";
			char badge[64];
			hw_etui_badge(&theme, badge_lbl, has_findings ? HW_ETUI_TONE_WARN : HW_ETUI_TONE_OK, badge, sizeof(badge));
			const char *lines[32];
			char line_bufs[32][512];
			size_t n_lines = 0;
			const char *p = fmt_buf;
			while (*p && n_lines < 32) {
				const char *nl = strchr(p, '\n');
				size_t llen = nl ? (size_t)(nl - p) : strlen(p);
				if (llen >= sizeof(line_bufs[0])) llen = sizeof(line_bufs[0]) - 1;
				if (n_lines == 0) {
					char tmp[420];
					if (llen >= sizeof(tmp)) llen = sizeof(tmp) - 1;
					memcpy(tmp, p, llen);
					tmp[llen] = '\0';
					snprintf(line_bufs[n_lines], sizeof(line_bufs[n_lines]), "%s  %s", badge, tmp);
				} else {
					memcpy(line_bufs[n_lines], p, llen);
					line_bufs[n_lines][llen] = '\0';
				}
				lines[n_lines] = line_bufs[n_lines];
				n_lines++;
				if (!nl) break;
				p = nl + 1;
			}
			hw_etui_render_box(stdout, &theme, "holyWisp Anomalies", since ? since : "15 min ago", lines, n_lines,
			                   tone);
		} else {
			json_buf_print_field_or_raw(stdout, txt, "formatted", NULL, 0);
		}
	}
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
	if (json_mode || !txt) {
		json_buf_print_field_or_raw(stdout, txt, "table", "Loaded App Libraries:", json_mode);
	} else {
		hw_tui_ctx ctx;
		init_tui_from_args(&ctx, stdout, argc, argv);
		hw_etui_theme theme;
		init_etui_theme(&theme, &ctx);
		char hname[96] = "frvr";
		uint64_t pid = 0;
		json_get_str(txt, "host", NULL, hname, sizeof(hname));
		json_get_u64(txt, "mainPid", NULL, &pid);
		char title[128], sub[96];
		snprintf(title, sizeof(title), "Loaded App Libraries  [%s]", hname);
		if (pid > 0)
			snprintf(sub, sizeof(sub), "PID %llu", (unsigned long long)pid);
		else
			sub[0] = '\0';
		char tbl_buf[65536];
		if (json_get_str_unescaped(txt, "table", tbl_buf, sizeof(tbl_buf))) {
			static const hw_etui_col cols[] = {
			    {"library", HW_ETUI_ALIGN_LEFT, 1, 10, 32}, {"mapped", HW_ETUI_ALIGN_LEFT, 2, 4, 8},
			    {"abi", HW_ETUI_ALIGN_LEFT, 3, 4, 12},      {"status", HW_ETUI_ALIGN_LEFT, 1, 7, 14},
			    {"http", HW_ETUI_ALIGN_RIGHT, 3, 4, 6},     {"size", HW_ETUI_ALIGN_RIGHT, 2, 6, 12},
			};
			render_table_from_text(stdout, &theme, title, sub[0] ? sub : NULL, tbl_buf, cols, 6, HW_ETUI_TONE_CYAN, 1,
			                       0);
		} else {
			json_buf_print_field_or_raw(stdout, txt, "table", title, 0);
		}
	}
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
		const char *domain = get_opt(argc, argv, "--domain");
		const char *branch = get_opt(argc, argv, "--branch");
		const char *account = get_opt(argc, argv, "--account");
		if (!dir && argc >= 4 && argv[3][0] != '-') dir = argv[3];
		if (!dir && !proj) {
			rc = hw_ops_cf_pages_list("{}", &out, &is_err);
		} else {
			buf_append_str(&args, "{\"dir\":");
			hw_dt_buf_append_json_str(&args, dir ? dir : "");
			buf_append_str(&args, ",\"project\":");
			hw_dt_buf_append_json_str(&args, proj ? proj : "");
			if (domain && domain[0]) {
				buf_append_str(&args, ",\"domain\":");
				hw_dt_buf_append_json_str(&args, domain);
			}
			if (branch && branch[0]) {
				buf_append_str(&args, ",\"branch\":");
				hw_dt_buf_append_json_str(&args, branch);
			}
			if (account && account[0]) {
				buf_append_str(&args, ",\"accountId\":");
				hw_dt_buf_append_json_str(&args, account);
			}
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
		const char *proj = get_opt(argc, argv, "--project");
		if (!proj && argc >= 4 && argv[3][0] != '-') proj = argv[3];
		if (proj && proj[0]) {
			buf_append_str(&args, "{\"project\":");
			hw_dt_buf_append_json_str(&args, proj);
			buf_append_str(&args, "}");
			(void)hw_buf_append_u8(&args, '\0');
			rc = hw_ops_cf_deployment_status((const char *)hw_buf_head(&args), &out, &is_err);
		} else {
			rc = hw_ops_cf_pages_list("{}", &out, &is_err);
		}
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
	const char *id_file = get_opt(argc, argv, "-i");
	if (!id_file) id_file = get_opt(argc, argv, "--identity");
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
	if (id_file) {
		buf_append_str(&args, ",\"identityFile\":");
		hw_dt_buf_append_json_str(&args, id_file);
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

/* ---------- holywisp start|stop|restart|reload|status ---------- */

static int svc_systemd_unit_exists(const char *unit, int *is_user_out) {
	if (!unit || !unit[0]) return 0;
	char p1[256], p2[256];
	snprintf(p1, sizeof(p1), "/etc/systemd/system/%s", unit);
	snprintf(p2, sizeof(p2), "/usr/lib/systemd/system/%s", unit);
	if (access(p1, R_OK) == 0 || access(p2, R_OK) == 0) {
		if (is_user_out) *is_user_out = 0;
		return 1;
	}
	const char *home = getenv("HOME");
	if (home && home[0]) {
		char p3[512];
		snprintf(p3, sizeof(p3), "%s/.config/systemd/user/%s", home, unit);
		if (access(p3, R_OK) == 0) {
			if (is_user_out) *is_user_out = 1;
			return 1;
		}
	}
	return 0;
}

static size_t svc_collect_local_rows(hw_edge_service_row *rows, size_t max_rows) {
	size_t n_rows = probe_systemd_units(rows, max_rows);
	hw_edge_proc_entry procs[HW_EDGE_MAX_SERVICES];
	size_t n_procs = hw_edge_scan_procs(NULL, procs, HW_EDGE_MAX_SERVICES, (int)getpid());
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
		if (!merged && n_rows < max_rows) {
			hw_edge_service_row *r = &rows[n_rows++];
			memset(r, 0, sizeof(*r));
			const char *disp = procs[i].comm;
			if (strstr(procs[i].cmdline, "edge-mail") != NULL && strcmp(procs[i].comm, "edge-mail") != 0)
				disp = "edge-mail";
			else if (strstr(procs[i].cmdline, "estrogen-email") != NULL &&
			         strcmp(procs[i].comm, "estrogen-email") != 0)
				disp = "estrogen-email";
			else if (strstr(procs[i].cmdline, "hwpk-rclone") != NULL && strcmp(procs[i].comm, "hwpk-rclone") != 0)
				disp = "hwpk-rclone";
			copy_str(r->name, sizeof(r->name), disp);
			if (procs[i].container[0]) {
				copy_str(r->container, sizeof(r->container), procs[i].container);
				snprintf(r->kind, sizeof(r->kind), "container:%.21s", procs[i].container);
			} else {
				copy_str(r->kind, sizeof(r->kind), "process");
			}
			copy_str(r->status, sizeof(r->status), "online");
			r->pid = procs[i].pid;
			r->rss_bytes = procs[i].rss_bytes;
			r->threads = procs[i].threads;
			r->uptime_s = procs[i].uptime_s;
			r->cpu_pct = procs[i].cpu_pct;
		}
	}
	return n_rows;
}

static int svc_read_proc_argv_cwd(int pid, char *raw, size_t raw_cap, char **argv_out, int max_argv, char *cwd_out,
                                  size_t cwd_cap) {
	if (pid <= 0 || !raw || raw_cap == 0 || !argv_out || max_argv < 2) return -1;
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, raw, raw_cap - 1);
	close(fd);
	if (n <= 0) return -1;
	raw[n] = '\0';
	int argc = 0;
	char *p = raw;
	char *end = raw + n;
	while (p < end && argc + 1 < max_argv) {
		if (*p == '\0') {
			p++;
			continue;
		}
		argv_out[argc++] = p;
		p += strlen(p) + 1;
	}
	argv_out[argc] = NULL;
	if (cwd_out && cwd_cap > 0) {
		cwd_out[0] = '\0';
		snprintf(path, sizeof(path), "/proc/%d/cwd", pid);
		ssize_t cl = readlink(path, cwd_out, cwd_cap - 1);
		if (cl > 0) cwd_out[cl] = '\0';
	}
	return argc > 0 ? argc : -1;
}

static int svc_wait_exit(int pid, int timeout_ms) {
	for (int waited = 0; waited < timeout_ms; waited += 25) {
		if (kill(pid, 0) != 0 && errno == ESRCH) return 0;
		struct timespec ts = {0, 25 * 1000 * 1000};
		nanosleep(&ts, NULL);
	}
	return (kill(pid, 0) != 0 && errno == ESRCH) ? 0 : -1;
}

static int svc_spawn_detached(char *const argv[], const char *cwd, int *new_pid_out) {
	int pfd[2];
	if (pipe(pfd) != 0) return -1;
	(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		close(pfd[0]);
		pid_t gpid = fork();
		if (gpid < 0) _exit(127);
		if (gpid > 0) {
			ssize_t wr = write(pfd[1], &gpid, sizeof(gpid));
			(void)wr;
			_exit(0);
		}
		(void)setsid();
		if (cwd && cwd[0]) {
			int chrc = chdir(cwd);
			(void)chrc;
		}
		int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			(void)dup2(devnull, STDOUT_FILENO);
			(void)dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO) close(devnull);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);
	pid_t gpid = -1;
	ssize_t rd = read(pfd[0], &gpid, sizeof(gpid));
	close(pfd[0]);
	int st = 0;
	(void)waitpid(pid, &st, 0);
	if (rd != (ssize_t)sizeof(gpid) || gpid <= 0) return -1;
	if (new_pid_out) *new_pid_out = (int)gpid;
	return 0;
}

static int svc_run_systemctl(const char *action, const char *unit, int is_user, char *err, size_t err_cap) {
	char *argv_buf[6];
	int ac = 0;
	if (!is_user && geteuid() != 0) {
		argv_buf[ac++] = (char *)"sudo";
		argv_buf[ac++] = (char *)"-n";
	}
	argv_buf[ac++] = (char *)"systemctl";
	if (is_user) argv_buf[ac++] = (char *)"--user";
	argv_buf[ac++] = (char *)action;
	argv_buf[ac++] = (char *)unit;
	argv_buf[ac] = NULL;
	char out[4096];
	out[0] = '\0';
	int n = run_cmd_capture(argv_buf, out, sizeof(out), 15000);
	if (n < 0) {
		if (err && err_cap > 0) snprintf(err, err_cap, "systemctl %s %s failed", action, unit);
		return -1;
	}
	return 0;
}

static int svc_target_matches(const hw_edge_service_row *r, size_t idx, const char *target) {
	if (!target || !target[0] || strcmp(target, "all") == 0) return 1;
	char *end = NULL;
	long id = strtol(target, &end, 10);
	if (end && *end == '\0' && id >= 0 && (size_t)id == idx) return 1;
	if (strcmp(r->name, target) == 0) return 1;
	if (r->unit[0]) {
		if (strcmp(r->unit, target) == 0) return 1;
		size_t tl = strlen(target);
		if (strncmp(r->unit, target, tl) == 0 && strcmp(r->unit + tl, ".service") == 0) return 1;
	}
	return 0;
}

static int hw_edge_cmd_service_action(int argc, char **argv, const char *action, FILE *out) {
	int json_mode = has_flag(argc, argv, "--json");
	int remote_flag = has_flag(argc, argv, "--remote");
	const char *host_opt = NULL;
	const char *target = NULL;
	FILE *fp = out ? out : stdout;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			fprintf(fp, "usage: holywisp %s %s [--host HOST] [--remote] [--json]\n", action,
			        strcmp(action, "status") == 0 ? "[service|id|all]" : "<service|id|all>");
			return 0;
		} else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
			host_opt = argv[++i];
		} else if (strncmp(argv[i], "--host=", 7) == 0) {
			host_opt = argv[i] + 7;
		} else if (argv[i][0] == '-') {
			continue;
		} else if (!target) {
			target = argv[i];
		}
	}

	if (strcmp(action, "status") == 0 && (!target || !target[0] || strcmp(target, "all") == 0) && !host_opt &&
	    !remote_flag) {
		return hw_edge_cmd_list(argc, argv, NULL, NULL, 0, fp);
	}

	if (remote_flag && (!host_opt || !host_opt[0])) {
		const char *eh = getenv("HOLYWISP_EDGE_HOST");
		host_opt = (eh && eh[0]) ? eh : "frvr";
	}

	if (host_opt && host_opt[0]) {
		const char *unit = (target && target[0] && strcmp(target, "all") != 0) ? target : "holywisp.service";
		char remote_cmd[256];
		if (strcmp(action, "status") == 0) {
			snprintf(remote_cmd, sizeof(remote_cmd), "systemctl status --no-pager -n 10 '%s'", unit);
		} else {
			snprintf(remote_cmd, sizeof(remote_cmd), "sudo -n systemctl %s '%s' 2>/dev/null || systemctl %s '%s'",
			         action, unit, action, unit);
		}
		char *ssh_argv[] = {(char *)"ssh", (char *)"-o", (char *)"BatchMode=yes", (char *)"-o",
		                    (char *)"ConnectTimeout=3", (char *)host_opt, remote_cmd, NULL};
		char buf[32768];
		buf[0] = '\0';
		int n = run_cmd_capture(ssh_argv, buf, sizeof(buf), 15000);
		if (json_mode) {
			fprintf(fp, "{\"ok\":%s,\"action\":\"%s\",\"host\":\"%s\",\"target\":\"%s\"}\n", n >= 0 ? "true" : "false",
			        action, host_opt, unit);
		} else if (n >= 0) {
			if (buf[0]) fputs(buf, fp);
			fprintf(fp, "[%s] %s on %s: ok\n", action, unit, host_opt);
		} else {
			fprintf(stderr, "holywisp %s: failed on %s for %s\n", action, host_opt, unit);
		}
		return n >= 0 ? 0 : 1;
	}

	if (!target || !target[0]) {
		fprintf(stderr, "usage: holywisp %s <service|id|all> [--host HOST] [--json]\n", action);
		return 2;
	}

	hw_edge_service_row rows[HW_EDGE_MAX_SERVICES];
	size_t n_rows = svc_collect_local_rows(rows, HW_EDGE_MAX_SERVICES);
	char host[128];
	get_hostname_safe(host, sizeof(host));

	if (strcmp(action, "status") == 0) {
		hw_edge_service_row filtered[HW_EDGE_MAX_SERVICES];
		size_t nf = 0;
		for (size_t i = 0; i < n_rows; i++) {
			if (svc_target_matches(&rows[i], i, target)) filtered[nf++] = rows[i];
		}
		hw_tui_ctx ctx;
		init_tui_from_args(&ctx, fp, argc, argv);
		return render_list_with_host(filtered, nf, NULL, 0, NULL, host, target, NULL, &ctx, json_mode);
	}

	size_t matched = 0, ok_count = 0;
	int first = 1;
	if (json_mode) fprintf(fp, "{\"action\":\"%s\",\"host\":\"%s\",\"results\":[", action, host);

	for (size_t i = 0; i < n_rows; i++) {
		if (!svc_target_matches(&rows[i], i, target)) continue;
		matched++;
		const hw_edge_service_row *r = &rows[i];
		int ok = 0;
		int out_pid = r->pid;
		char detail[256] = "";
		int is_user = 0;
		if (r->unit[0] && svc_systemd_unit_exists(r->unit, &is_user)) {
			if (svc_run_systemctl(action, r->unit, is_user, detail, sizeof(detail)) == 0) {
				ok = 1;
				snprintf(detail, sizeof(detail), "systemctl %s %s", action, r->unit);
			}
		} else if (strcmp(action, "stop") == 0) {
			if (r->pid > 0 && kill(r->pid, SIGTERM) == 0) {
				if (svc_wait_exit(r->pid, 1500) == 0) {
					ok = 1;
					out_pid = 0;
					snprintf(detail, sizeof(detail), "stopped pid %d", r->pid);
				} else {
					snprintf(detail, sizeof(detail), "pid %d did not exit within 1500ms", r->pid);
				}
			} else {
				snprintf(detail, sizeof(detail), "kill(%d, SIGTERM): %s", r->pid, strerror(errno));
			}
		} else if (strcmp(action, "reload") == 0) {
			if (r->pid > 0 && kill(r->pid, SIGHUP) == 0) {
				ok = 1;
				snprintf(detail, sizeof(detail), "sent SIGHUP to pid %d", r->pid);
			} else {
				snprintf(detail, sizeof(detail), "kill(%d, SIGHUP): %s", r->pid, strerror(errno));
			}
		} else if (strcmp(action, "restart") == 0) {
			char raw[4096], cwd[PATH_MAX];
			char *sargv[64];
			int sac = svc_read_proc_argv_cwd(r->pid, raw, sizeof(raw), sargv, 64, cwd, sizeof(cwd));
			if (sac <= 0) {
				snprintf(detail, sizeof(detail), "cannot read /proc/%d/cmdline", r->pid);
			} else if (kill(r->pid, SIGTERM) != 0) {
				snprintf(detail, sizeof(detail), "kill(%d, SIGTERM): %s", r->pid, strerror(errno));
			} else if (svc_wait_exit(r->pid, 2000) != 0) {
				snprintf(detail, sizeof(detail), "old pid %d did not exit within 2000ms", r->pid);
			} else {
				int npid = 0;
				if (svc_spawn_detached(sargv, cwd, &npid) == 0 && npid > 0) {
					struct timespec ts = {0, 100 * 1000 * 1000};
					nanosleep(&ts, NULL);
					if (kill(npid, 0) == 0) {
						ok = 1;
						out_pid = npid;
						snprintf(detail, sizeof(detail), "restarted %d -> %d", r->pid, npid);
					} else {
						snprintf(detail, sizeof(detail), "new pid %d exited immediately", npid);
					}
				} else {
					snprintf(detail, sizeof(detail), "failed to respawn %s", sargv[0]);
				}
			}
		} else if (strcmp(action, "start") == 0) {
			ok = 1;
			snprintf(detail, sizeof(detail), "already online (pid %d)", r->pid);
		}
		if (ok) ok_count++;
		if (json_mode) {
			fprintf(fp, "%s{\"id\":%zu,\"service\":\"%s\",\"ok\":%s,\"pid\":%d,\"detail\":\"%s\"}",
			        first ? "" : ",", i, r->name, ok ? "true" : "false", out_pid, detail);
			first = 0;
		} else {
			fprintf(fp, "[%s] %s: %s (%s)\n", action, r->name, ok ? "ok" : "failed", detail);
		}
	}

	/* Handle `start <name>` when the service is stopped / not yet listed. */
	if (matched == 0 && strcmp(action, "start") == 0 && strcmp(target, "all") != 0) {
		char unit[128];
		if (strstr(target, ".service") != NULL)
			snprintf(unit, sizeof(unit), "%s", target);
		else
			snprintf(unit, sizeof(unit), "%s.service", target);
		int is_user = 0;
		char detail[256] = "";
		int ok = 0;
		int out_pid = 0;
		if (svc_systemd_unit_exists(unit, &is_user)) {
			if (svc_run_systemctl("start", unit, is_user, detail, sizeof(detail)) == 0) {
				ok = 1;
				snprintf(detail, sizeof(detail), "systemctl start %s", unit);
			}
		} else if (strcmp(target, "holywisp") == 0 && access("/etc/holywisp/holywisp.conf", R_OK) == 0) {
			char self_exe[PATH_MAX];
			ssize_t rl = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
			if (rl > 0) {
				self_exe[rl] = '\0';
				char *sargv[] = {self_exe, (char *)"--config", (char *)"/etc/holywisp/holywisp.conf", NULL};
				if (svc_spawn_detached(sargv, NULL, &out_pid) == 0 && out_pid > 0) {
					ok = 1;
					snprintf(detail, sizeof(detail), "started pid %d", out_pid);
				}
			}
		}
		if (ok) {
			matched = 1;
			ok_count = 1;
			if (json_mode)
				fprintf(fp, "{\"service\":\"%s\",\"ok\":true,\"pid\":%d,\"detail\":\"%s\"}", target, out_pid, detail);
			else
				fprintf(fp, "[start] %s: ok (%s)\n", target, detail);
		}
	}

	if (json_mode) {
		fprintf(fp, "],\"ok\":%s,\"matched\":%zu,\"succeeded\":%zu}\n",
		        (matched > 0 && ok_count == matched) ? "true" : "false", matched, ok_count);
	} else if (matched == 0) {
		fprintf(stderr, "holywisp %s: no matching service '%s' (run 'holywisp list')\n", action, target);
	}
	return (matched > 0 && ok_count == matched) ? 0 : 1;
}

/* ---------- Main dispatch hook ---------- */

int hw_edge_cli_dispatch(int argc, char **argv) {
	if (argc < 2 || !argv || !argv[1]) return -1;
	const char *cmd = argv[1];
	if (strcmp(cmd, "list") == 0) return hw_edge_cmd_list(argc, argv, NULL, NULL, 0, stdout);
	if (strcmp(cmd, "start") == 0 || strcmp(cmd, "stop") == 0 || strcmp(cmd, "restart") == 0 ||
	    strcmp(cmd, "reload") == 0 || strcmp(cmd, "status") == 0) {
		return hw_edge_cmd_service_action(argc, argv, cmd, stdout);
	}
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
