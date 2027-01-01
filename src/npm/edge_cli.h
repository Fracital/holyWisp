/*
 * src/npm/edge_cli.h - Pure-C11 zero-Node.js CLI subcommands for holywisp:
 *   list, stats, version, completion, whoami, urls, links.
 *
 * Uses src/npm/term_ui.h for ANSI/NO_COLOR/TTY-aware tables, status pills,
 * and clickable OSC 8 hyperlinks, with zero shell execution and zero cli.mjs
 * dependency.
 */
#ifndef HOLYWISP_NPM_EDGE_CLI_H
#define HOLYWISP_NPM_EDGE_CLI_H

#include "term_ui.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HW_EDGE_DEFAULT_SITES_DIR "/etc/holywisp/sites-enabled"
#define HW_EDGE_MAX_SERVICES      64
#define HW_EDGE_MAX_SITES         128
#define HW_EDGE_MAX_SITE_HOSTS    16

typedef struct {
	char file[128];
	char hosts[HW_EDGE_MAX_SITE_HOSTS][192];
	size_t host_count;
} hw_edge_site_entry;

typedef struct {
	int pid;
	char comm[64];
	char cmdline[256];
	char container[64];
	uint64_t rss_bytes;
	int threads;
	int64_t uptime_s;
	double cpu_pct;
} hw_edge_proc_entry;

typedef struct {
	char name[128];
	char kind[32];   /* "systemd", "process", "container:<name>", or "edge" */
	char status[32]; /* "online", "deactivating", "stopped", "failed", ... */
	char unit[96];
	char container[64];
	int pid;
	int restarts;
	double cpu_pct;
	uint64_t rss_bytes;
	int threads;
	int64_t uptime_s;
} hw_edge_service_row;

/*
 * Main CLI dispatch hook called from src/server/main.c BEFORE cli.mjs.
 * Returns -1 if argv[1] is not handled by edge_cli; otherwise returns the
 * process exit code (0 on success, non-zero on error).
 */
int hw_edge_cli_dispatch(int argc, char **argv);

/* Scan *.conf files in sites_dir for nginx-style server_name directives. */
size_t hw_edge_scan_sites(const char *sites_dir, hw_edge_site_entry *out, size_t max_out);

/* Scan proc_root (default "/proc") for holywisp/edge service processes. */
size_t hw_edge_scan_procs(const char *proc_root, hw_edge_proc_entry *out, size_t max_out, int skip_pid);

/* Pure-C11 HTTP/1.1 (and HTTPS when HW_HAVE_OPENSSL) GET helper for /stats. */
int hw_edge_http_get(const char *url, char *body_out, size_t body_cap, int *http_status_out, long *latency_ms_out,
                     char *err_out, size_t err_cap);

/* Renderers (testable with synthetic data and forced hw_tui_ctx). */
int hw_edge_render_list(const hw_edge_service_row *rows, size_t n_rows, const hw_edge_site_entry *sites, size_t n_sites,
                        const char *host, const char *scope, const hw_tui_ctx *ctx, int json_mode);
int hw_edge_render_stats(const char *stats_json, const char *source_label, long latency_ms, const hw_tui_ctx *ctx,
                         int json_mode);

/* Individual subcommand entrypoints (out == NULL defaults to stdout). */
int hw_edge_cmd_list(int argc, char **argv, const char *proc_root_override, const char *sites_dir_override,
                     int skip_systemd, FILE *out);
int hw_edge_cmd_stats(int argc, char **argv, FILE *out);
int hw_edge_cmd_version(int argc, char **argv, FILE *out);
int hw_edge_cmd_completion(int argc, char **argv, FILE *out);
int hw_edge_cmd_whoami(int argc, char **argv, FILE *out);
int hw_edge_cmd_urls(int argc, char **argv, const char *sites_dir_override, FILE *out);

#endif /* HOLYWISP_NPM_EDGE_CLI_H */
