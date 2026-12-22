/*
 * tests/test_ci_bench.c - Unit tests for host-bench CI runner routing, TTL cache, exit
 * classification, command formatting, and secret redaction. Needs no live bench host.
 */
#include "holywisp/ci_bench.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

static void test_classify_three_way(void) {
	double avail = 0.0;
	char reason[128] = "";

	// Unreachable -> DOWN regardless of metrics.
	CHECK_EQ(hw_ci_bench_classify(0, 1.0, 4.0, 100.0, &avail, reason, sizeof(reason)), HW_BENCH_DOWN);
	CHECK_STR(hw_ci_bench_state_name(HW_BENCH_DOWN), "down");

	// Baseline healthy host: load1=4.44, memory.current=6.04 GiB (headroom 5.96 >= 5.0 job MemoryHigh), disk=50 GiB.
	CHECK_EQ(hw_ci_bench_classify(1, 4.44, 6.04, 50.0, &avail, reason, sizeof(reason)), HW_BENCH_OK);
	CHECK(avail >= 5.9 && avail <= 6.0, "headroom=%.2f", avail);
	CHECK_STR(hw_ci_bench_state_name(HW_BENCH_OK), "ok");

	// Load > 60.0 (coarse backstop) -> BUSY.
	CHECK_EQ(hw_ci_bench_classify(1, 60.1, 4.0, 50.0, &avail, reason, sizeof(reason)), HW_BENCH_BUSY);
	CHECK(strstr(reason, "load1=") != NULL, "reason=%s", reason);

	// memory.current 7.1 GiB leaves only 4.9 GiB (< 5.0 GiB job MemoryHigh) -> BUSY.
	CHECK_EQ(hw_ci_bench_classify(1, 4.44, 7.1, 50.0, &avail, reason, sizeof(reason)), HW_BENCH_BUSY);
	CHECK(avail >= 4.8 && avail <= 5.0, "headroom=%.2f", avail);
	CHECK(strstr(reason, "mem_headroom=") != NULL, "reason=%s", reason);

	// Free disk < 20 GB -> BUSY.
	CHECK_EQ(hw_ci_bench_classify(1, 4.44, 4.0, 19.9, &avail, reason, sizeof(reason)), HW_BENCH_BUSY);
	CHECK(strstr(reason, "disk_free=") != NULL, "reason=%s", reason);

	// Boundary values that must pass: load1=60.0, memory.current=7.0 (headroom=5.0), disk=20.0.
	CHECK_EQ(hw_ci_bench_classify(1, 60.0, 7.0, 20.0, &avail, reason, sizeof(reason)), HW_BENCH_OK);

	// SSH timeout after authentication means congested (BUSY), not unreachable (DOWN).
	CHECK_EQ(hw_ci_bench_classify_ssh_timeout(1, 1, 5006, 255, reason, sizeof(reason)), HW_BENCH_BUSY);
	CHECK(strstr(reason, "congested") != NULL, "reason=%s", reason);
	CHECK_EQ(hw_ci_bench_classify_ssh_timeout(1, 0, 5001, 255, reason, sizeof(reason)), HW_BENCH_DOWN);
	CHECK(strstr(reason, "connect/auth timeout") != NULL, "reason=%s", reason);
	CHECK_EQ(hw_ci_bench_classify_ssh_timeout(0, 0, 120, 255, reason, sizeof(reason)), HW_BENCH_DOWN);
	CHECK(strstr(reason, "ssh exit 255") != NULL, "reason=%s", reason);

	// Defer only when bench is busy and devbox is also saturated.
	CHECK_EQ(hw_ci_bench_should_defer(HW_BENCH_BUSY, 1), 1);
	CHECK_EQ(hw_ci_bench_should_defer(HW_BENCH_BUSY, 0), 0);
	CHECK_EQ(hw_ci_bench_should_defer(HW_BENCH_DOWN, 1), 0);
	CHECK_EQ(hw_ci_bench_should_defer(HW_BENCH_OK, 1), 0);
}

static void test_probe_cache_ttl(void) {
	hw_ci_bench_cache cache;
	memset(&cache, 0, sizeof(cache));
	cache.valid = 1;
	cache.last.state = HW_BENCH_OK;
	cache.last.load1 = 3.25;
	cache.last.mem_available_gib = 7.5;
	cache.last.disk_free_gib = 80.0;
	cache.last.latency_ms = 397;
	cache.last.checked_at = 1000;
	snprintf(cache.last.reason, sizeof(cache.last.reason), "ok");

	hw_ci_bench_probe_result out;
	// Within 30 s TTL: returns cached result without touching SSH.
	CHECK_EQ(hw_ci_bench_probe_cached(&cache, "nonexistent.invalid", 1029, 30, 0, &out), 0);
	CHECK_EQ(out.from_cache, 1);
	CHECK_EQ(out.state, HW_BENCH_OK);
	CHECK_EQ(out.latency_ms, 397);

	// Cache invalidate forces a fresh probe (which fails cleanly against nonexistent host).
	hw_ci_bench_cache_invalidate(&cache);
	CHECK_EQ(cache.valid, 0);

	// Seed a fresh entry again and verify TTL=30 boundary at +30 triggers refresh.
	cache.valid = 1;
	cache.last.state = HW_BENCH_OK;
	cache.last.checked_at = 1000;
	CHECK_EQ(hw_ci_bench_probe_cached(&cache, "127.0.0.1", 1030, 30, 0, &out), 0);
	CHECK_EQ(out.from_cache, 0);
}

static void test_exit_classification(void) {
	CHECK_EQ(hw_ci_bench_classify_exit(0), HW_BENCH_EXIT_OK);
	CHECK_EQ(hw_ci_bench_classify_exit(255), HW_BENCH_EXIT_TRANSPORT);
	CHECK_EQ(hw_ci_bench_classify_exit(137), HW_BENCH_EXIT_OOM);
	CHECK_EQ(hw_ci_bench_classify_exit(1), HW_BENCH_EXIT_FAILURE);
	CHECK_EQ(hw_ci_bench_classify_exit(2), HW_BENCH_EXIT_FAILURE);
	CHECK_EQ(hw_ci_bench_classify_exit(127), HW_BENCH_EXIT_FAILURE);
	CHECK_EQ(hw_ci_bench_classify_exit(143), HW_BENCH_EXIT_FAILURE);

	CHECK_STR(hw_ci_bench_disposition_name(HW_BENCH_DISP_COMPLETED), "completed");
	CHECK_STR(hw_ci_bench_disposition_name(HW_BENCH_DISP_TRANSPORT_FAILURE), "transport_failure");
	CHECK_STR(hw_ci_bench_disposition_name(HW_BENCH_DISP_OOM_KILLED), "oom_killed");
	CHECK_STR(hw_ci_bench_disposition_name(HW_BENCH_DISP_UNREACHABLE), "bench_unreachable");
}

static void test_secret_redaction(void) {
	const char *wh_secret = "whsec_super_secret_value_123456";
	const char *api_tok = "hw_tok_9876543210abcdef";
	char src[] = "auth=whsec_super_secret_value_123456 bearer=hw_tok_9876543210abcdef "
	             "ghp_abcdefghijklmnopqrstuvwxyz123456\n";
	char dst[512];
	size_t n = hw_ci_bench_redact_buf(src, strlen(src), dst, sizeof(dst), wh_secret, api_tok);
	CHECK(n > 0, "redacted non-empty");
	CHECK(strstr(dst, wh_secret) == NULL, "webhook secret leaked: %s", dst);
	CHECK(strstr(dst, api_tok) == NULL, "api token leaked: %s", dst);
	CHECK(strstr(dst, "ghp_abcdefgh") == NULL, "github token leaked: %s", dst);
	CHECK(strstr(dst, "[REDACTED]") != NULL, "missing redaction marker: %s", dst);

	char in_place[256];
	snprintf(in_place, sizeof(in_place), "oops %s and %s", wh_secret, api_tok);
	hw_ci_bench_redact_in_place(in_place, wh_secret, api_tok);
	CHECK(strstr(in_place, wh_secret) == NULL, "in-place webhook secret leaked");
	CHECK(strstr(in_place, api_tok) == NULL, "in-place api token leaked");
}

static void test_ssh_argv_and_step_cmd(void) {
	const char *argv[24];
	int argc = hw_ci_bench_build_ssh_probe_argv("host-bench", "echo hi", argv);
	CHECK(argc > 4, "probe argc=%d", argc);
	CHECK_STR(argv[0], "ssh");
	CHECK_STR(argv[argc - 2], "host-bench");
	CHECK_STR(argv[argc - 1], "echo hi");
	int has_ct2 = 0, has_sai5 = 0, has_verbose = 0;
	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "ConnectTimeout=2") == 0) has_ct2 = 1;
		if (strcmp(argv[i], "ServerAliveInterval=5") == 0) has_sai5 = 1;
		if (strcmp(argv[i], "LogLevel=VERBOSE") == 0) has_verbose = 1;
	}
	CHECK(has_ct2 == 1 && has_sai5 == 1 && has_verbose == 1, "probe SSH flags missing");

	argc = hw_ci_bench_build_ssh_job_argv("host-bench", "make test", argv);
	int has_sai15 = 0, has_sac2 = 0, has_cmno = 0;
	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "ServerAliveInterval=15") == 0) has_sai15 = 1;
		if (strcmp(argv[i], "ServerAliveCountMax=2") == 0) has_sac2 = 1;
		if (strcmp(argv[i], "ControlMaster=no") == 0) has_cmno = 1;
	}
	CHECK(has_sai15 == 1 && has_sac2 == 1 && has_cmno == 1, "job SSH flags missing");

	const char *step_argv[] = {"echo", "smoke", NULL};
	hw_ci_bench_step step = {.name = "smoke", .argv = step_argv, .cwd_rel = NULL};
	hw_ci_bench_bind binds[] = {
	    {.src = "/home/dev/ci-bench/assets/krunk/models/melee",
	     .dst = "/home/dev/ci-bench/work/run1/assets/models/melee",
	     .read_only = 1},
	};
	hw_ci_bench_run_spec spec = {
	    .host = "host-bench",
	    .run_id = "run1",
	    .repo_slug = "krunk",
	    .repo_path = "/home/dev/src/KrunkNative",
	    .commit_sha = "0123456789abcdef0123456789abcdef01234567",
	    .steps = &step,
	    .step_count = 1,
	    .binds = binds,
	    .bind_count = 1,
	    .max_jobs = 8,
	    .memory_high_mb = 5120,
	    .memory_max_mb = 7168,
	    .cpu_quota_pct = 800,
	    .nice_level = 10,
	    .use_bwrap = 1,
	    .fallback_on_oom = 1,
	};
	char cmd[4096];
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &step, cmd, sizeof(cmd)), 0);
	CHECK(strstr(cmd, "systemd-run --user --scope") != NULL, "missing systemd-run scope: %s", cmd);
	CHECK(strstr(cmd, "MemoryHigh=5120M") != NULL, "missing MemoryHigh: %s", cmd);
	CHECK(strstr(cmd, "MemoryMax=7168M") != NULL, "missing MemoryMax: %s", cmd);
	CHECK(strstr(cmd, "CPUQuota=800%") != NULL, "missing CPUQuota: %s", cmd);
	CHECK(strstr(cmd, "nice -n 10") != NULL, "missing nice: %s", cmd);
	CHECK(strstr(cmd, "/usr/bin/bwrap") != NULL, "missing bwrap: %s", cmd);
	CHECK(strstr(cmd, "--ro-bind '/home/dev/ci-bench/assets/krunk/models/melee'") != NULL, "missing ro-bind: %s", cmd);

	hw_ci_bench_step bad_cwd = {.name = "trav", .argv = step_argv, .cwd_rel = "../../etc"};
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &bad_cwd, cmd, sizeof(cmd)), -1);
	hw_ci_bench_step abs_cwd = {.name = "abs", .argv = step_argv, .cwd_rel = "/etc"};
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &abs_cwd, cmd, sizeof(cmd)), -1);

	const char *env_override[] = {"npm_config_cache=/var/tmp/holywisp-ci/cache/krunk/npm", NULL};
	spec.envp = env_override;
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &step, cmd, sizeof(cmd)), 0);
	const char *devbox_pos = strstr(cmd, "export 'npm_config_cache=/var/tmp/holywisp-ci/cache/krunk/npm'");
	const char *bench_pos = strstr(cmd, "npm_config_cache='/home/dev/ci-bench/cache/host-bench/krunk/npm'");
	CHECK(devbox_pos != NULL && bench_pos != NULL && bench_pos > devbox_pos,
	      "bench npm_config_cache must follow spec->envp: %s", cmd);
	CHECK(strstr(cmd, "'/home/dev/ci-bench/cache/host-bench/krunk/npm'") != NULL, "missing bench npm cache mkdir: %s",
	      cmd);
	CHECK(
	    strstr(cmd, "--bind '/home/dev/ci-bench/cache/host-bench/krunk' '/home/dev/ci-bench/cache/host-bench/krunk'") !=
	        NULL,
	    "missing writable bench cache bwrap bind: %s", cmd);
	CHECK(strstr(cmd, "--unit=hw-ci-run1-smoke") != NULL, "missing deterministic scope unit: %s", cmd);

	char cdir[256];
	CHECK_EQ(hw_ci_bench_cache_dir("host-bench", "krunk", cdir, sizeof(cdir)), 0);
	CHECK_STR(cdir, "/home/dev/ci-bench/cache/host-bench/krunk");
	CHECK_EQ(hw_ci_bench_cache_dir("bench-2", "vibeos", cdir, sizeof(cdir)), 0);
	CHECK_STR(cdir, "/home/dev/ci-bench/cache/bench-2/vibeos");
	CHECK_EQ(hw_ci_bench_cache_dir("bad/host", "krunk", cdir, sizeof(cdir)), -1);
	CHECK_EQ(hw_ci_bench_cache_dir("host-bench", "bad/repo", cdir, sizeof(cdir)), -1);
	spec.host = "bench-2";
	spec.repo_slug = "vibeos";
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &step, cmd, sizeof(cmd)), 0);
	CHECK(strstr(cmd, "npm_config_cache='/home/dev/ci-bench/cache/bench-2/vibeos/npm'") != NULL,
	      "format_step_cmd must use hw_ci_bench_cache_dir runner: %s", cmd);

	hw_ci_bench_step hostile_step = {.name = "bad 'step';id", .argv = step_argv, .cwd_rel = NULL};
	CHECK_EQ(hw_ci_bench_format_step_cmd(&spec, &hostile_step, cmd, sizeof(cmd)), 0);
	CHECK(strstr(cmd, "--unit=hw-ci-run1-bad__step__id ") != NULL,
	      "hostile step name must be sanitized to [a-zA-Z0-9_-]: %s", cmd);
}

int main(void) {
	RUN(test_classify_three_way);
	RUN(test_probe_cache_ttl);
	RUN(test_exit_classification);
	RUN(test_secret_redaction);
	RUN(test_ssh_argv_and_step_cmd);
	return 0;
}
