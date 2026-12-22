/*
 * include/holywisp/ci_bench.h - Remote SSH runner backend for holyWisp CI (host-bench).
 *
 * Implements the three-way health probe with a 30 s cache, strict outbound SSH execution
 * with in-process stdout/stderr streaming, per-job systemd-run + bwrap isolation, exit-code
 * classification (255 transport failure, 137 OOM-killed, other non-zero real failure), and
 * secret redaction before anything reaches a log sink.
 *
 * Thread safety: hw_ci_bench_probe() and hw_ci_bench_cache_invalidate() protect the shared
 * cache with a pthread mutex. hw_ci_bench_run() uses no global mutable state and may be
 * called from a CI worker thread.
 */
#ifndef HOLYWISP_CI_BENCH_H
#define HOLYWISP_CI_BENCH_H

#include <stddef.h>
#include <stdint.h>

#define HW_CI_BENCH_HOST             "host-bench"
#define HW_CI_BENCH_ROOT             "/home/dev/ci-bench"
#define HW_CI_BENCH_REPOS_DIR        "/home/dev/ci-bench/repos"
#define HW_CI_BENCH_WORK_DIR         "/home/dev/ci-bench/work"
#define HW_CI_BENCH_CACHE_DIR        "/home/dev/ci-bench/cache"
#define HW_CI_BENCH_CCACHE_DIR       "/home/dev/ci-bench/ccache"
#define HW_CI_BENCH_ASSETS_KRUNK_DIR "/home/dev/ci-bench/assets/krunk"

// Memory headroom gate compares (MemoryHigh 12.0 GiB - memory.current) against the job's own
// MemoryMax=5.0 GiB, keeping the slice under its high-water mark (baseline 6.04 + 5.0 = 11.04 < 12.0).
// Slice pressure (PSI cpu/mem avg10) is the primary congestion gate; load1 > 60 is a coarse backstop
// because desktop apps alone can push load1 past 20 on a 28-thread host.
#define HW_CI_BENCH_LOAD1_MAX            60.0
#define HW_CI_BENCH_PSI_CPU_MAX          25.0
#define HW_CI_BENCH_PSI_MEM_MAX          15.0
#define HW_CI_BENCH_MEM_HIGH_GIB         12.0
#define HW_CI_BENCH_MEM_MIN_HEADROOM_GIB 5.0
#define HW_CI_BENCH_DISK_MIN_GIB         20.0
#define HW_CI_BENCH_PROBE_TTL_S          30
#define HW_CI_BENCH_PROBE_TIMEOUT_MS     5000

#define HW_CI_BENCH_MAX_CONCURRENT 1
#define HW_CI_BENCH_MAX_JOBS       8
#define HW_CI_BENCH_NICE           10
#define HW_CI_BENCH_CPU_QUOTA_PCT  800
#define HW_CI_BENCH_MEM_HIGH_MB    4096
#define HW_CI_BENCH_MEM_MAX_MB     5120

// Single source of truth for the three-way bench state. Remove the duplicate enum in
// src/mcp/hw_ci.h (lines 85-89) when integrating this header into hw_ci.c.
typedef enum hw_ci_bench_state {
	HW_BENCH_DOWN = 0,
	HW_BENCH_BUSY = 1,
	HW_BENCH_OK = 2,
} hw_ci_bench_state;

typedef enum hw_ci_bench_disposition {
	HW_BENCH_DISP_COMPLETED = 0,
	HW_BENCH_DISP_TRANSPORT_FAILURE = 1,
	HW_BENCH_DISP_OOM_KILLED = 2,
	HW_BENCH_DISP_UNREACHABLE = 3,
} hw_ci_bench_disposition;

typedef enum hw_ci_bench_step_status {
	HW_BENCH_STEP_SKIPPED = 0,
	HW_BENCH_STEP_OK = 1,
	HW_BENCH_STEP_FAILED = 2,
} hw_ci_bench_step_status;

typedef enum hw_ci_bench_exit_kind {
	HW_BENCH_EXIT_OK = 0,
	HW_BENCH_EXIT_FAILURE = 1,
	HW_BENCH_EXIT_TRANSPORT = 2,
	HW_BENCH_EXIT_OOM = 3,
} hw_ci_bench_exit_kind;

typedef struct hw_ci_bench_probe_result {
	hw_ci_bench_state state;
	double load1;
	double cpu_psi_avg10;
	double mem_psi_avg10;
	uint64_t nr_throttled;
	double mem_current_gib;
	double mem_available_gib;
	double disk_free_gib;
	long latency_ms;
	int64_t checked_at;
	int from_cache;
	char reason[128];
} hw_ci_bench_probe_result;

typedef struct hw_ci_bench_cache {
	int valid;
	hw_ci_bench_probe_result last;
} hw_ci_bench_cache;

typedef struct hw_ci_bench_step {
	const char *name;
	const char *const *argv;
	const char *cwd_rel;
} hw_ci_bench_step;

typedef struct hw_ci_bench_bind {
	const char *src;
	const char *dst;
	int read_only;
} hw_ci_bench_bind;

typedef struct hw_ci_bench_step_result {
	char name[64];
	hw_ci_bench_step_status status;
	int exit_code;
	long duration_ms;
} hw_ci_bench_step_result;

// Called as redacted stdout/stderr chunks arrive from the remote SSH channel.
typedef void (*hw_ci_bench_log_fn)(void *ctx, const char *step_name, const char *data, size_t len);
// Called with the local SSH child PGID after fork (>0) and cleared (0) after waitpid.
typedef void (*hw_ci_bench_pgid_fn)(void *ctx, int pgid);

typedef struct hw_ci_bench_run_spec {
	const char *host;
	const char *run_id;
	const char *repo_slug;
	const char *repo_path;
	const char *commit_sha;
	const hw_ci_bench_step *steps;
	size_t step_count;
	const char *const *envp;
	const hw_ci_bench_bind *binds;
	size_t bind_count;
	int max_jobs;
	int memory_high_mb;
	int memory_max_mb;
	int cpu_quota_pct;
	int nice_level;
	int use_bwrap;
	int fallback_on_oom;
	const char *webhook_secret;
	const char *api_token;
	hw_ci_bench_log_fn log_fn;
	void *log_ctx;
	hw_ci_bench_pgid_fn pgid_fn;
	void *pgid_ctx;
} hw_ci_bench_run_spec;

typedef struct hw_ci_bench_run_result {
	hw_ci_bench_disposition disposition;
	int failed_step_index;
	size_t step_count;
	hw_ci_bench_step_result *steps;
	size_t steps_cap;
	long total_duration_ms;
	char summary[256];
} hw_ci_bench_run_result;

const char *hw_ci_bench_state_name(hw_ci_bench_state state);
const char *hw_ci_bench_disposition_name(hw_ci_bench_disposition disp);

// Three-way routing decision from measured load1, memory.current (GiB), and /home free disk (GiB).
hw_ci_bench_state hw_ci_bench_classify(int reachable, double load1, double mem_current_gib, double disk_free_gib,
                                       double *mem_avail_out, char *reason_out, size_t reason_cap);

// Distinguish "could not connect/authenticate" (HW_BENCH_DOWN) from "connected and authenticated,
// then remote command produced no output before the probe cap" (HW_BENCH_BUSY, throttled slice).
hw_ci_bench_state hw_ci_bench_classify_ssh_timeout(int timed_out, int authenticated, long latency_ms, int exit_code,
                                                   char *reason_out, size_t reason_cap);

// Classify a remote SSH command exit code: 255 = transport failure, 137 = OOM-killed,
// 0 = ok, any other non-zero value = real failure (never retry).
hw_ci_bench_exit_kind hw_ci_bench_classify_exit(int exit_code);

// Returns 1 when bench is busy and devbox is also saturated (caller should defer without spinning).
int hw_ci_bench_should_defer(hw_ci_bench_state bench_state, int devbox_saturated);

// Redact webhook secret, API token, and common GitHub token prefixes in place.
void hw_ci_bench_redact_in_place(char *buf, const char *webhook_secret, const char *api_token);

// Redact src[0..src_len) into dst[0..dst_cap), always NUL-terminating when dst_cap > 0.
// Returns the redacted length written (excluding NUL).
size_t hw_ci_bench_redact_buf(const char *src, size_t src_len, char *dst, size_t dst_cap, const char *webhook_secret,
                              const char *api_token);

// Populate argv_out (capacity >= 24) with the strict outbound SSH command for probing or running jobs.
// Returns argc on success, or -1 on invalid input.
int hw_ci_bench_build_ssh_probe_argv(const char *host, const char *remote_cmd, const char *argv_out[24]);
int hw_ci_bench_build_ssh_job_argv(const char *host, const char *remote_cmd, const char *argv_out[24]);

// Build the canonical per-runner, per-repo bench cache directory:
// <HW_CI_BENCH_CACHE_DIR>/<runner>/<repo_slug>. Single source of truth for hw_ci_bench.c and hw_ci.c.
int hw_ci_bench_cache_dir(const char *host, const char *repo_slug, char *out, size_t out_cap);

// Build the remote shell command that prepares the worktree/overlays and runs a single step
// inside systemd-run --user --scope and (when use_bwrap != 0) bubblewrap.
// Returns 0 on success, -1 if truncated or invalid input.
int hw_ci_bench_format_step_cmd(const hw_ci_bench_run_spec *spec, const hw_ci_bench_step *step, char *out,
                                size_t out_cap);

// Terminate any active transient systemd scope(s) for run_id on the bench host.
// Returns 0 if the remote stop command succeeded, -1 on invalid input or SSH failure.
int hw_ci_bench_cancel(const char *host, const char *run_id);

// Probe the bench host using a caller-owned cache and clock (now_s in epoch seconds).
// Safe for unit tests with synthetic timestamps.
int hw_ci_bench_probe_cached(hw_ci_bench_cache *cache, const char *host, int64_t now_s, int ttl_s, int force_refresh,
                             hw_ci_bench_probe_result *out);

// Probe the default bench host ("host-bench") using the module-level mutex-protected 30 s cache.
hw_ci_bench_probe_result hw_ci_bench_probe(int force_refresh);

// Invalidate a caller cache, or the module-level cache when cache == NULL.
void hw_ci_bench_cache_invalidate(hw_ci_bench_cache *cache);

// Stage the commit onto the bench host, run spec->steps sequentially over outbound SSH,
// stream redacted stdout/stderr to spec->log_fn, and populate out->disposition and per-step results.
// Returns 0 on completed run (check step statuses for test failures), or -1 on transport/OOM/unreachable.
int hw_ci_bench_run(const hw_ci_bench_run_spec *spec, hw_ci_bench_run_result *out);

#endif
