/*
 * holywisp: the server binary. Config file + flags in, SIGINT/SIGTERM out (a drain first with
 * drain-timeout-s, at once for a second one), SIGUSR1/SIGUSR2 for the log level of a running
 * server, and a crash report on the way out of a fatal signal.
 */
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"

#include "bake.h"
#include "bundler.h"
#include "config.h"
#include "nginx_conf.h"
#include "vendor_assets.h"

int hw_vault_invite_cli(int argc, char **argv);
int hw_hnpm_dispatch(int argc, char **argv);
int hw_backup_main(int argc, char **argv);
int hw_cli_tui_dispatch(int argc, char **argv);
int hw_edge_cli_dispatch(int argc, char **argv);
int hw_doctor_dispatch(int argc, char **argv);
int hw_env_cli_dispatch(int argc, char **argv);
int hw_ci_dispatch(int argc, char **argv);
int hw_mdn_dispatch(int argc, char **argv);
int hw_node_docs_dispatch(int argc, char **argv);
int hw_rbx_docs_dispatch(int argc, char **argv);
int hw_rbx_fetch_dispatch(int argc, char **argv);
int hw_rbx_seed_dispatch(int argc, char **argv);
int hw_mcp_run_stdio(FILE *in, FILE *out);
int hw_ops_top(int argc, char **argv);
int hw_hnpm_self_update_cli(int argc, char **argv);
int hw_hnpm_auto_update_and_reexec(int argc, char **argv, int force);

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

static hw_server *g_server;
// Held by the stdin watcher and the stop-signal thread while they stop the server and by main
// while it takes the server away to free it: these can coincide when the parent sends SIGTERM and
// then dies.
static pthread_mutex_t g_server_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_drain_timeout_s; // the config's, for the stop-signal thread
static int g_stops;           // SIGTERM and SIGINT taken so far (under g_server_lock)

// Where hw_sys_stop_signals cannot take them (Windows): a plain handler, and no drain.
static void on_signal(int signo) {
	// hw_server_stop only flips atomics and writes to eventfds: async-signal-safe enough.
	if (g_server) hw_server_stop(g_server);
}

// SIGHUP, on a thread of its own (hw_sys_reload_signal), so it may lock g_server_lock and wake
// the maintenance thread immediately via pthread_cond_signal.
static void on_hup_signal(int which) {
	(void)which;
	pthread_mutex_lock(&g_server_lock);
	if (g_server) hw_server_reload(g_server);
	pthread_mutex_unlock(&g_server_lock);
}

#if defined(__linux__) || defined(__APPLE__)
static int signal_running_pid(int sig) {
	FILE *pf = fopen("/run/holywisp/holywisp.pid", "r");
	if (!pf) return -1;
	char pbuf[64];
	long pid = 0;
	int ok = 0;
	if (fgets(pbuf, sizeof(pbuf), pf)) {
		char *end = NULL;
		errno = 0;
		pid = strtol(pbuf, &end, 10);
		while (end && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) end++;
		ok = (errno == 0 && end && end != pbuf && *end == '\0' && pid > 1 && pid <= INT_MAX);
	}
	fclose(pf);
	if (!ok) return -1;
	return kill((pid_t)pid, sig);
}
#endif

// SIGTERM or SIGINT, on a thread of its own (hw_sys_stop_signals), so a drain can be started here.
// The first one drains when drain-timeout-s says to; a second, or the first without it, stops at
// once. One that comes before the server exists is held until it does (main looks at g_stops).
static void on_stop_signal(int which) {
	const char *name = which == 1 ? "SIGTERM" : "SIGINT";
	pthread_mutex_lock(&g_server_lock);
	int n = ++g_stops;
	if (g_server) {
		if (n == 1 && g_drain_timeout_s > 0) {
			HW_INFO("server", "%s: draining for up to %d s (another one stops at once)", name, g_drain_timeout_s);
			hw_server_drain(g_server, (uint64_t)g_drain_timeout_s * 1000);
		} else {
			HW_INFO("server", "%s: stopping", name);
			hw_server_stop(g_server);
		}
	}
	pthread_mutex_unlock(&g_server_lock);
}

// SIGUSR1 makes the log one level more verbose, SIGUSR2 one level less, so a running relay can be
// looked at in detail without a restart that would drop every client. Never quieter than error
// by signal: `none` is only ever the config's choice. Each change is logged at the new level, the
// one level sure to be written.
static void on_user_signal(int which) {
	int cur = hw_log_get_level();
	int next = cur;
	if (which == 1 && cur > HW_LOG_DEBUG) next = cur - 1;
	if (which == 2 && cur < HW_LOG_ERROR) next = cur + 1;
	hw_log_set_level(next);
	if (next < HW_LOG_NONE) {
		hw_log(next, "server", "log level %s (SIGUSR1: more, SIGUSR2: less)", hw_log_level_name(next));
	}
}

// stop-on-stdin-eof: a parent that holds the other end of our stdin cannot die without the kernel
// closing it, whatever killed the parent. Bytes that arrive are ignored; only the end matters.
static void *stdin_watch(void *arg) {
	char buf[256];
	for (;;) {
		ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
		if (n > 0 || (n < 0 && errno == EINTR)) continue;
		if (n < 0) {
			HW_WARN("server", "stop-on-stdin-eof: cannot read stdin (%s); not watching it", strerror(errno));
			return NULL;
		}
		break;
	}
	pthread_mutex_lock(&g_server_lock);
	if (g_server) {
		HW_INFO("server", "stdin closed: the parent process is gone");
		hw_server_stop(g_server);
	}
	pthread_mutex_unlock(&g_server_lock);
	return NULL;
}

// OpenResty/Nginx-style CLI subcommands and short flags:
//   -t                     same as --check-config (validate syntax, routes, site roots)
//   -s reload|stop         send SIGHUP / SIGTERM to /run/holywisp/holywisp.pid
//   list                   pm2-style table of local + remote services with CPU/RAM usage
//   stats                  wisp.baby live telemetry summary
//   audit                  server-verified action audit log over SSH
//   anomalies              attack/error logs, wisp.baby influxes, and IO/resource bogs
//   libs                   loaded .so app library ABI & per-module health table
//   test                   run single-repo or multi-project test suites cleanly
//   update                 update the standalone CLI and MCP server from GitHub
//   mcp                    run the holywisp-mcp stdio server
//   bake <manifest>        run Astro/Vite + LightningCSS + estrogen prebake + atomic swap
//   enable|disable <site>  symlink/unlink /etc/holywisp/sites-enabled/<site>.conf
/* The native binary never starts Node.js. Before failing on a missing subcommand, try
 * `holywisp update` once (guarded by HOLYWISP_NO_AUTO_UPDATE=1 and HOLYWISP_AUTO_UPDATE_TRIED=1)
 * and re-exec the new binary with the original argv if it changed on disk. */
static void try_auto_update_and_reexec(int argc, char **argv) {
	(void)argc;
	const char *no_upd = getenv("HOLYWISP_NO_AUTO_UPDATE");
	if (no_upd && strcmp(no_upd, "1") == 0) return;
	const char *tried = getenv("HOLYWISP_AUTO_UPDATE_TRIED");
	if (tried && strcmp(tried, "1") == 0) return;
	(void)setenv("HOLYWISP_AUTO_UPDATE_TRIED", "1", 1);

	char exe_path[PATH_MAX];
	exe_path[0] = '\0';
#if defined(__linux__)
	ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
	if (n > 0) exe_path[n] = '\0';
#endif
	if (!exe_path[0] && argv && argv[0]) {
		snprintf(exe_path, sizeof(exe_path), "%s", argv[0]);
	}

	struct stat before;
	int have_before = (exe_path[0] && stat(exe_path, &before) == 0);

	char *upd_argv[] = {(char *)"holywisp", (char *)"update", NULL};
	int urc = hw_hnpm_self_update_cli(2, upd_argv);
	if (urc == 0 && exe_path[0]) {
		struct stat after;
		int have_after = (stat(exe_path, &after) == 0);
		if (have_after && (!have_before || after.st_dev != before.st_dev || after.st_ino != before.st_ino ||
		                   after.st_size != before.st_size || after.st_mtime != before.st_mtime)) {
			execv(exe_path, argv);
		}
	}
}

static int subcommand_not_native(int argc, char **argv, const char *cmd) {
	try_auto_update_and_reexec(argc, argv);
	fprintf(stderr,
	        "holywisp: '%s' has no native implementation in this build (holywisp never runs Node.js).\n"
	        "Run 'holywisp --help', or update with: holywisp update\n",
	        cmd);
	return 2;
}

static int handle_subcommand(int argc, char **argv) {
	if (argc >= 2) {
		// Pure C11 CI engine (intercepts `holywisp ci <subcmd>` BEFORE hw_hnpm_dispatch
		// so bare `holywisp ci` and `holywisp pm ci` still run npm ci).
		int ci_rc = hw_ci_dispatch(argc, argv);
		if (ci_rc >= 0) return ci_rc;
		// Pure C11 MDN documentation and BCD lookup CLI (`holywisp mdn ...`).
		int mdn_rc = hw_mdn_dispatch(argc, argv);
		if (mdn_rc >= 0) return mdn_rc;
		// Pure C11 version-aware Node.js documentation CLI (`holywisp node-docs ...`).
		int nd_rc = hw_node_docs_dispatch(argc, argv);
		if (nd_rc >= 0) return nd_rc;
		// Pure C11 Roblox documentation, API-Dump, and Community Wiki CLI (`holywisp roblox ...`).
		int rbx_rc = hw_rbx_docs_dispatch(argc, argv);
		if (rbx_rc >= 0) return rbx_rc;
		// Pure C11 resumable, rate-limited Roblox public API harvester (`holywisp roblox-fetch ...`).
		int rbf_rc = hw_rbx_fetch_dispatch(argc, argv);
		if (rbf_rc >= 0) return rbf_rc;
		// Pure C11 Roblox catalog/toolbox Postgres seeder & static JSON exporter (`holywisp roblox-seed ...`).
		int rbs_rc = hw_rbx_seed_dispatch(argc, argv);
		if (rbs_rc >= 0) return rbs_rc;
		// Pure C11 environment diagnostics and safe repair CLI (`holywisp doctor|setup`).
		int doc_rc = hw_doctor_dispatch(argc, argv);
		if (doc_rc >= 0) return doc_rc;
		// Pure C11 development environment runtime CLI (`holywisp env ...`).
		int env_rc = hw_env_cli_dispatch(argc, argv);
		if (env_rc >= 0) return env_rc;
		// Pure C11 btop-inspired live monitor (`holywisp top` / `holywisp live`).
		if (strcmp(argv[1], "top") == 0 || strcmp(argv[1], "live") == 0) {
			return hw_ops_top(argc - 1, argv + 1);
		}
		// Pure C11 JSON-RPC 2.0 MCP server (zero Node.js startup).
		if (strcmp(argv[1], "mcp") == 0) {
			return hw_mcp_run_stdio(stdin, stdout);
		}
		(void)hw_hnpm_auto_update_and_reexec(argc, argv, 0);
		// Pure C11 backup and restic explorer CLI (`holywisp backup|backups ...`).
		if (strcmp(argv[1], "backup") == 0 || strcmp(argv[1], "backups") == 0) {
			return hw_backup_main(argc - 1, argv + 1);
		}
		// Pure C11 CLI dispatch for help, auth, deploy-static, and completion install.
		int cli_tui_rc = hw_cli_tui_dispatch(argc, argv);
		if (cli_tui_rc >= 0) return cli_tui_rc;
		// Native zero-Node.js edge operator CLI (list, stats, version, completion, whoami, urls, links,
		// audit, edge-audit, test, etc.). Dispatched BEFORE hw_hnpm_dispatch so `holywisp audit`,
		// `holywisp edge-audit`, `holywisp test`, and `holywisp whoami` route to the edge operator CLI
		// while `holywisp pm audit` / `holywisp pm test` still route to hw_hnpm_dispatch.
		int edge_cli_rc = hw_edge_cli_dispatch(argc, argv);
		if (edge_cli_rc >= 0) return edge_cli_rc;
		// Native zero-Node.js package manager / registry / audit / self-update engine.
		// Intercepted BEFORE cli_cmds[] so none of these ever shell out to cli.mjs.
		int hnpm_rc = hw_hnpm_dispatch(argc, argv);
		if (hnpm_rc >= 0) return hnpm_rc;
		if (strcmp(argv[1], "edge-update") == 0 || strcmp(argv[1], "edge-audit") == 0 ||
		    strcmp(argv[1], "audit") == 0) {
			return subcommand_not_native(argc, argv, argv[1]);
		}
		static const char *const cli_cmds[] = {
		    "list", "start", "stop", "restart", "reload", "status", "stats", "graph",  "links", "urls",
		    "filter", "cf", "anomalies", "libs", "test", "ci", "whoami", "site", "domain", "rbac",
		    "version", "completion",
		};
		for (size_t i = 0; i < sizeof(cli_cmds) / sizeof(cli_cmds[0]); i++) {
			if (strcmp(argv[1], cli_cmds[i]) == 0) {
				return subcommand_not_native(argc, argv, argv[1]);
			}
		}
	}
	if (argc >= 2 && strcmp(argv[1], "mcp") == 0) {
		return subcommand_not_native(argc, argv, argv[1]);
	}
	if (argc >= 2 && strcmp(argv[1], "-T") == 0) {
		const char *path = (argc >= 3) ? argv[2] : "/etc/holywisp/holywisp.conf";
		char nerr[512];
		hw_nginx_config *nc = hw_nginx_config_load_file_ex(path, 1, nerr, sizeof(nerr));
		if (!nc) {
			fprintf(stderr, "holywisp -T: %s\n", nerr);
			return 1;
		}
		hw_nginx_dump(nc, stdout);
		hw_nginx_config_free(nc);
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "vendor-update") == 0) {
		const char *pkg = (argc >= 3) ? argv[2] : NULL;
		const char *dir = (argc >= 4) ? argv[3] : HW_VENDOR_DEFAULT_DIR;
		char verr[512];
		if (hw_vendor_update(dir, pkg, verr, sizeof(verr)) != 0) {
			fprintf(stderr, "holywisp vendor-update: %s\n", verr);
			return 1;
		}
		int reloaded = 0;
#if defined(__linux__) || defined(__APPLE__)
		reloaded = (signal_running_pid(SIGHUP) == 0);
#endif
		printf("holywisp vendor-update: ok (%s)%s\n", dir, reloaded ? " (reloaded live)" : "");
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "build") == 0) {
		hw_bundle_opts bo;
		hw_bundle_opts_defaults(&bo);
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
				bo.out_dir = argv[++i];
			} else if (strcmp(argv[i], "--no-minify") == 0) {
				bo.minify = 0;
			} else if (strcmp(argv[i], "--no-hash") == 0) {
				bo.hash_assets = 0;
			} else if (argv[i][0] != '-') {
				bo.src_dir = argv[i];
			}
		}
		hw_bundle_result bres;
		char berr[256] = "";
		if (hw_bundle_build(&bo, &bres, berr, sizeof(berr)) != 0) {
			fprintf(stderr, "holywisp build: %s\n", berr);
			return 1;
		}
		printf("holywisp build: %zu files (%zu hashed), %llu -> %llu bytes (%s)\n", bres.files_processed,
		       bres.files_hashed, (unsigned long long)bres.bytes_in, (unsigned long long)bres.bytes_out, bo.out_dir);
		if (bres.bare_specifiers > 0 && !bres.importmap_injected) {
			fprintf(stderr,
			        "holywisp build: note: %zu bare npm specifier(s) detected (add importmap.json or see "
			        "%s/manifest.json)\n",
			        bres.bare_specifiers, bo.out_dir);
		}
		return 0;
	}
	if (argc >= 2 && (strcmp(argv[1], "dev") == 0 || strcmp(argv[1], "preview") == 0)) {
		hw_bundle_opts bo;
		hw_bundle_opts_defaults(&bo);
		int is_dev = (strcmp(argv[1], "dev") == 0);
		bo.src_dir = is_dev ? "." : "dist";
		for (int i = 2; i < argc; i++) {
			if ((strcmp(argv[i], "--port") == 0 || strcmp(argv[i], "-p") == 0) && i + 1 < argc) {
				bo.port = (uint16_t)strtol(argv[++i], NULL, 10);
			} else if (argv[i][0] != '-') {
				bo.src_dir = argv[i];
			}
		}
		char berr[256] = "";
		int rc = is_dev ? hw_bundle_dev(&bo, berr, sizeof(berr)) : hw_bundle_preview(&bo, berr, sizeof(berr));
		if (rc != 0 && berr[0]) fprintf(stderr, "holywisp %s: %s\n", argv[1], berr);
		return rc == 0 ? 0 : 1;
	}
	if (argc >= 2 && strcmp(argv[1], "bake") == 0) {
		if (argc < 3) {
			fprintf(stderr, "usage: %s bake <site-manifest.conf>\n", argv[0]);
			return 2;
		}
		char berr[512];
		if (hw_bake_run(argv[2], berr, sizeof(berr)) != 0) {
			fprintf(stderr, "holywisp bake: %s\n", berr);
			return 1;
		}
		printf("holywisp bake: %s ok\n", argv[2]);
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "vault-invite") == 0) {
		return hw_vault_invite_cli(argc - 1, argv + 1);
	}
	if (argc >= 3 && (strcmp(argv[1], "enable") == 0 || strcmp(argv[1], "disable") == 0)) {
		const char *name = argv[2];
		if (!*name || name[0] == '.' || strchr(name, '/') || strstr(name, "..")) {
			fprintf(stderr, "holywisp %s: invalid site name '%s'\n", argv[1], name);
			return 2;
		}
		char avail[512], enabled[512];
		const char *suffix = (strlen(name) > 5 && strcmp(name + strlen(name) - 5, ".conf") == 0) ? "" : ".conf";
		int an = snprintf(avail, sizeof(avail), "/etc/holywisp/sites-available/%s%s", name, suffix);
		int en = snprintf(enabled, sizeof(enabled), "/etc/holywisp/sites-enabled/%s%s", name, suffix);
		if (an < 0 || (size_t)an >= sizeof(avail) || en < 0 || (size_t)en >= sizeof(enabled)) {
			fprintf(stderr, "holywisp %s: site name too long\n", argv[1]);
			return 2;
		}
		if (strcmp(argv[1], "enable") == 0) {
#if defined(__linux__) || defined(__APPLE__)
			if (symlink(avail, enabled) != 0 && errno != EEXIST) {
				fprintf(stderr, "holywisp enable: %s -> %s: %s\n", enabled, avail, strerror(errno));
				return 1;
			}
			int reloaded = (signal_running_pid(SIGHUP) == 0);
			printf("holywisp: enabled %s%s\n", name, reloaded ? " (reloaded live)" : "");
			return 0;
#else
			fprintf(stderr, "holywisp enable: not supported on this platform\n");
			return 1;
#endif
		}
		if (unlink(enabled) != 0) {
			fprintf(stderr, "holywisp disable: %s: %s\n", enabled, strerror(errno));
			return 1;
		}
		int reloaded = 0;
#if defined(__linux__) || defined(__APPLE__)
		reloaded = (signal_running_pid(SIGHUP) == 0);
#endif
		printf("holywisp: disabled %s%s\n", name, reloaded ? " (reloaded live)" : "");
		return 0;
	}
	if (argc >= 3 && strcmp(argv[1], "-s") == 0) {
#if defined(__linux__) || defined(__APPLE__)
		int sig = strcmp(argv[2], "reload") == 0 ? SIGHUP : strcmp(argv[2], "stop") == 0 ? SIGTERM : 0;
		if (!sig) {
			fprintf(stderr, "holywisp -s: expected 'reload' or 'stop'\n");
			return 2;
		}
		FILE *pf = fopen("/run/holywisp/holywisp.pid", "r");
		if (!pf) {
			fprintf(stderr, "holywisp -s %s: cannot open /run/holywisp/holywisp.pid: %s\n", argv[2], strerror(errno));
			return 1;
		}
		char pbuf[64];
		long pid = 0;
		int ok = 0;
		if (fgets(pbuf, sizeof(pbuf), pf)) {
			char *end = NULL;
			errno = 0;
			pid = strtol(pbuf, &end, 10);
			while (end && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) end++;
			ok = (errno == 0 && end && end != pbuf && *end == '\0' && pid > 1 && pid <= INT_MAX);
		}
		fclose(pf);
		if (!ok) {
			fprintf(stderr, "holywisp -s %s: invalid pid in /run/holywisp/holywisp.pid\n", argv[2]);
			return 1;
		}
		if (kill((pid_t)pid, sig) != 0) {
			fprintf(stderr, "holywisp -s %s: signal failed: %s\n", argv[2], strerror(errno));
			return 1;
		}
		return 0;
#else
		fprintf(stderr, "holywisp -s: not supported on this platform\n");
		return 1;
#endif
	}
	return -1; // not a subcommand: continue normal server startup
}

// --check-config (or nginx-style -t) is what the binary does, not a configuration, so it is taken
// out of argv before the rest is parsed, wherever it stands. 1 when it was there.
static int take_check_flag(int *argc, char **argv) {
	int found = 0, out = 1;
	for (int i = 1; i < *argc; i++) {
		if (argv[i] && (!strcmp(argv[i], "--check-config") || !strcmp(argv[i], "-t"))) {
			found = 1;
			continue;
		}
		argv[out++] = argv[i];
	}
	argv[out] = NULL;
	*argc = out;
	return found;
}

static void take_replace_flags(int *argc, char **argv, int *reuseport_replace, char *ready_file, size_t ready_cap) {
	int out = 1;
	for (int i = 1; i < *argc; i++) {
		if (argv[i] && !strcmp(argv[i], "--reuseport-replace")) {
			if (reuseport_replace) *reuseport_replace = 1;
			continue;
		}
		if (argv[i] && !strcmp(argv[i], "--ready-file") && i + 1 < *argc && argv[i + 1]) {
			if (ready_file && ready_cap > 0) snprintf(ready_file, ready_cap, "%s", argv[i + 1]);
			i++;
			continue;
		}
		argv[out++] = argv[i];
	}
	argv[out] = NULL;
	*argc = out;
}

static void write_ready_file(const char *path) {
	if (!path || !path[0]) return;
	char tmp[320];
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) return;
	FILE *f = fopen(tmp, "w");
	if (!f) {
		HW_WARN("server", "ready-file: cannot open %s: %s", tmp, strerror(errno));
		return;
	}
	fprintf(f, "%ld\n", (long)getpid());
	if (fclose(f) != 0) {
		unlink(tmp);
		HW_WARN("server", "ready-file: cannot write %s: %s", tmp, strerror(errno));
		return;
	}
#ifndef _WIN32
	(void)chmod(tmp, 0644);
#endif
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		HW_WARN("server", "ready-file: cannot rename %s -> %s: %s", tmp, path, strerror(errno));
	}
}

static void remove_ready_file_if_mine(const char *path) {
	if (!path || !path[0]) return;
	FILE *f = fopen(path, "r");
	if (!f) return;
	char buf[64];
	long pid = 0;
	if (fgets(buf, sizeof(buf), f)) pid = strtol(buf, NULL, 10);
	fclose(f);
	if (pid == (long)getpid()) unlink(path);
}

// Bounded watchdog for config-check (-t) and startup so a hung plugin or extension cannot stall
// deploys or leave listeners offline indefinitely. Uses only C11 + pthreads (portable across OSes).
typedef struct startup_watchdog {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	pthread_t thr;
	int active;
	int done;
	int timeout_s;
	const char *phase;
} startup_watchdog;

static int parse_timeout_env(const char *name, int def_s) {
	const char *v = getenv(name);
	if (!v || !v[0]) return def_s;
	char *end = NULL;
	long n = strtol(v, &end, 10);
	if (end == v || n < 0) return def_s;
	if (n > 600) n = 600;
	return (int)n;
}

static void *startup_watchdog_fn(void *arg) {
	startup_watchdog *wd = (startup_watchdog *)arg;
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return NULL;
	ts.tv_sec += wd->timeout_s;
	pthread_mutex_lock(&wd->mu);
	while (!wd->done) {
		int rc = pthread_cond_timedwait(&wd->cv, &wd->mu, &ts);
		if (rc == ETIMEDOUT) break;
	}
	int timed_out = !wd->done;
	pthread_mutex_unlock(&wd->mu);
	if (timed_out) {
		fprintf(stderr, "holywisp: %s timed out after %ds (hung plugin or extension?)\n", wd->phase, wd->timeout_s);
		fflush(stderr);
		_exit(70);
	}
	return NULL;
}

static void startup_watchdog_start(startup_watchdog *wd, int timeout_s, const char *phase) {
	memset(wd, 0, sizeof(*wd));
	if (timeout_s <= 0) return;
	wd->timeout_s = timeout_s;
	wd->phase = phase;
	if (pthread_mutex_init(&wd->mu, NULL) != 0) return;
	if (pthread_cond_init(&wd->cv, NULL) != 0) {
		pthread_mutex_destroy(&wd->mu);
		return;
	}
	if (pthread_create(&wd->thr, NULL, startup_watchdog_fn, wd) == 0) {
		wd->active = 1;
	} else {
		pthread_cond_destroy(&wd->cv);
		pthread_mutex_destroy(&wd->mu);
	}
}

static void startup_watchdog_stop(startup_watchdog *wd) {
	if (!wd->active) return;
	pthread_mutex_lock(&wd->mu);
	wd->done = 1;
	pthread_cond_signal(&wd->cv);
	pthread_mutex_unlock(&wd->mu);
	pthread_join(wd->thr, NULL);
	pthread_cond_destroy(&wd->cv);
	pthread_mutex_destroy(&wd->mu);
	wd->active = 0;
}

int main(int argc, char **argv) {
	int sub = handle_subcommand(argc, argv);
	if (sub >= 0) return sub;
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	char err[512];
	int cli_replace = 0;
	char cli_ready[256] = "";
	int check = take_check_flag(&argc, argv);
	take_replace_flags(&argc, argv, &cli_replace, cli_ready, sizeof(cli_ready));
	int r = hw_config_parse_args(&cfg, argc, argv, err, sizeof(err));
	if (r > 0) return 0;
	if (r < 0) {
		if (!check && strncmp(err, "unexpected argument", 19) == 0) {
			(void)hw_hnpm_auto_update_and_reexec(argc, argv, 1);
		}
		fprintf(stderr, "holywisp: %s\n", err);
		if (check) return 1;
		fprintf(stderr, "try '%s --help'\n", argv[0]);
		return 2;
	}
	if (cli_replace) cfg.reuseport_replace = 1;
	if (cli_ready[0]) snprintf(cfg.ready_file, sizeof(cfg.ready_file), "%s", cli_ready);
	const char *env_rep = getenv("HOLYWISP_REUSEPORT_REPLACE");
	if (env_rep && (env_rep[0] == '1' || !strcmp(env_rep, "true") || !strcmp(env_rep, "on"))) {
		cfg.reuseport_replace = 1;
	}
	const char *env_ready = getenv("HOLYWISP_READY_FILE");
	if (env_ready && env_ready[0]) snprintf(cfg.ready_file, sizeof(cfg.ready_file), "%s", env_ready);
	hw_log_set_level(cfg.log_level);
	// A fatal signal says what it was, which thread took it (the workers are named) and where. A
	// signal a sanitizer already handles is left to it.
	if (!check && hw_sys_crash_init(HW_VERSION HW_VERSION_SUFFIX) != 0 && errno != ENOTSUP) {
		HW_WARN("server", "no crash reports: %s", strerror(errno));
	}
	if (check) {
		// Whether the server would start with this, decided as hw_server_new decides it, with
		// nothing bound: a pre-deploy gate that runs beside the server it is about to replace.
		startup_watchdog check_wd;
		startup_watchdog_start(&check_wd, parse_timeout_env("HOLYWISP_CHECK_TIMEOUT_S", 20), "config-check");
		int chk = hw_server_config_check(&cfg, err, sizeof(err));
		startup_watchdog_stop(&check_wd);
		if (chk != 0) {
			fprintf(stderr, "holywisp: configuration refused: %s\n", err);
			return 1;
		}
		printf("holywisp %s%s: configuration ok\n", HW_VERSION, HW_VERSION_SUFFIX);
		return 0;
	}
	// Before hw_server_new, which starts the resolver's threads: every thread from here on has the
	// two signals blocked, and only the one this makes takes them.
	if (hw_sys_user_signals(on_user_signal) != 0 && errno != ENOTSUP) {
		HW_WARN("server", "cannot take SIGUSR1/SIGUSR2 for the log level (%s); they would end the server",
		        strerror(errno));
	}
	g_drain_timeout_s = cfg.drain_timeout_s;
	int stop_thread = hw_sys_stop_signals(on_stop_signal) == 0;
	if (!stop_thread && errno != ENOTSUP) {
		HW_WARN("server", "cannot take SIGTERM/SIGINT on a thread (%s); they stop the server without a drain",
		        strerror(errno));
	}
	int reload_thread = hw_sys_reload_signal(on_hup_signal) == 0;
	int reload_enotsup = (!reload_thread && errno == ENOTSUP);
	if (!reload_thread && !reload_enotsup) {
		HW_WARN("server", "cannot take SIGHUP on a thread (%s)", strerror(errno));
	}

	startup_watchdog start_wd;
	int startup_timeout_s = parse_timeout_env("HOLYWISP_STARTUP_TIMEOUT_S", cfg.reuseport_replace ? 30 : 0);
	startup_watchdog_start(&start_wd, startup_timeout_s, "startup");
	hw_server *server = hw_server_new(&cfg);
	startup_watchdog_stop(&start_wd);
	if (!server) {
		fprintf(stderr, "holywisp: cannot start: %s\n", strerror(errno));
		return 1;
	}
	pthread_mutex_lock(&g_server_lock);
	int stopped_early = g_stops > 0; // asked to stop while it was being made
	if (!stopped_early) g_server = server;
	pthread_mutex_unlock(&g_server_lock);
	if (stopped_early) {
		HW_INFO("server", "stopped before it started");
		hw_server_free(server);
		return 0;
	}
	if (!stop_thread) {
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = on_signal;
		sigemptyset(&sa.sa_mask);
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);
	}
	(void)reload_enotsup;
#ifdef SIGHUP
	if (reload_enotsup) {
		struct sigaction hup;
		memset(&hup, 0, sizeof(hup));
		hup.sa_handler = on_hup_signal;
		sigemptyset(&hup.sa_mask);
		sigaction(SIGHUP, &hup, NULL);
	}
#endif

	if (cfg.stop_on_stdin_eof) {
		pthread_t watcher;
		if (pthread_create(&watcher, NULL, stdin_watch, NULL) == 0) {
			pthread_detach(watcher);
		} else {
			HW_WARN("server", "stop-on-stdin-eof: cannot start the watcher thread");
		}
	}

	HW_INFO("server", "holywisp %s starting", HW_VERSION);
	write_ready_file(cfg.ready_file);
	r = hw_server_run(g_server);
	remove_ready_file_if_mine(cfg.ready_file);
	HW_INFO("server", "shutting down");
	pthread_mutex_lock(&g_server_lock);
	g_server = NULL;
	pthread_mutex_unlock(&g_server_lock);
	hw_server_free(server);
	return r == 0 ? 0 : 1;
}
