/*
 * tests/test_hw_ci.c - Unit tests for pure C11 holywisp ci engine.
 */
#include "holywisp/sha256.h"

#include "mcp/hw_ci.h"
#include "test.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>

// A run orphaned by an engine restart must be reconciled by whichever endpoint the
// client polls. Watchers poll GET /api/runs/<id>, so the reconciliation has to be
// armed from that endpoint too: when it was only armed by GET /api/runs, a run
// orphaned by a restart stayed "queued" forever for a client that only ever asked
// for that one run, while the queue counter read 0.
static void test_single_run_poll_reconciles_orphans(void) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw_ci_orphan_test_%ld", (long)getpid());
	int mkrc = mkdir(dir, 0700);
	CHECK_EQ(mkrc, 0);

	setenv("HW_CI_RUNS_DIR", dir, 1);
	// The reconciliation runs on the engine's background thread, so the engine has to be
	// running for it to happen at all.
	CHECK_EQ(hw_ci_engine_start(2, NULL, dir), 0);

	// A run orphaned by an engine restart: its owning worker PID is dead (a PID far above
	// the pid_max, so it cannot be alive) and its heartbeat is long past the five minute
	// staleness window. The engine writes such a run as "queued" and never touches it
	// again, so only the reconciliation can move it on.
	const char *id = "orphan-test-run";
	char path[512];
	snprintf(path, sizeof(path), "%s/%s.json", dir, id);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL, "orphan run file created");
	if (f) {
		long long old = (long long)time(NULL) - 3600;
		fprintf(f,
		        "{\"id\":\"%s\",\"repo\":\"x/y\",\"slug\":\"y\",\"branch\":\"main\",\"sha\":\"abc\","
		        "\"event\":\"push\",\"state\":\"queued\",\"runner\":\"devbox\",\"workerPid\":4194303,"
		        "\"createdAt\":%lld,\"startedAt\":%lld,\"heartbeatAt\":%lld}\n",
		        id, old, old, old);
		fclose(f);
	}

	// Poll the single run endpoint, the way a watcher does.
	int status = 0;
	char ct[64] = "";
	char *body = NULL;
	size_t body_len = 0;
	int rc = hw_ci_engine_handle_http("GET", "/api/runs/orphan-test-run", "", NULL, NULL, NULL, NULL, 0, &status, ct,
	                                  sizeof(ct), NULL, 0, &body, &body_len);
	CHECK(rc >= 0, "single run poll answered");
	CHECK_EQ(status, 200);

	// The reconciliation is asynchronous (the endpoint only arms it), so wait for the
	// background thread to have done the work.
	char after[512];
	snprintf(after, sizeof(after), "%s/%s.json", dir, id);
	char buf[8192] = "";
	for (int i = 0; i < 100; i++) {
		buf[0] = '\0';
		FILE *af = fopen(after, "r");
		if (af) {
			size_t n = fread(buf, 1, sizeof(buf) - 1, af);
			buf[n] = '\0';
			fclose(af);
		}
		if (strstr(buf, "\"state\":\"queued\"") == NULL && strstr(buf, "interrupted") != NULL) break;
		usleep(100000);
	}

	// The orphan must no longer be queued: it has to have been reconciled to
	// interrupted, or the run is stuck for every client that polls one run.
	CHECK(strstr(buf, "\"state\":\"queued\"") == NULL, "orphaned run is no longer queued");
	CHECK(strstr(buf, "interrupted") != NULL, "orphaned run was reconciled as interrupted");

	if (body) free(body);
	hw_ci_engine_stop();
	unsetenv("HW_CI_RUNS_DIR");
	unlink(path);
	rmdir(dir);
}

static void test_hmac_signature(void) {
	const char *secret = "0123456789abcdef0123456789abcdef";
	const char *body = "{\"ref\":\"refs/heads/master\"}";
	uint8_t digest[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), body, strlen(body), digest);
	static const char hex[] = "0123456789abcdef";
	char sig[7 + HW_SHA256_LEN * 2 + 1];
	memcpy(sig, "sha256=", 7);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		sig[7 + i * 2] = hex[(digest[i] >> 4) & 0xf];
		sig[7 + i * 2 + 1] = hex[digest[i] & 0xf];
	}
	sig[7 + HW_SHA256_LEN * 2] = '\0';

	CHECK(hw_ci_verify_signature(secret, body, strlen(body), sig) == 1, "valid HMAC accepted");
	CHECK(hw_ci_verify_signature(secret, body, strlen(body), "sha256=deadbeef") == 0, "invalid HMAC rejected");
	CHECK(hw_ci_verify_signature("", body, strlen(body), sig) == 0, "empty secret fails closed");
	CHECK(hw_ci_verify_signature("short", body, strlen(body), sig) == 0, "short secret fails closed");
}

static void test_webhook_allowlist_and_fork_rejection(void) {
	char repo[128], branch[128], sha[64], reason[256];
	const char *unknown = "{\"repository\":{\"full_name\":\"evil/repo\"}}";
	CHECK_EQ(hw_ci_evaluate_webhook("push", unknown, repo, sizeof(repo), branch, sizeof(branch), sha, sizeof(sha),
	                                reason, sizeof(reason)),
	         -403);

	const char *fork_pr =
	    "{\"action\":\"opened\",\"repository\":{\"full_name\":\"Fracital/holyWisp\"},"
	    "\"pull_request\":{\"head\":{\"ref\":\"feat\",\"sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
	    "\"repo\":{\"full_name\":\"attacker/holyWisp\"}}}}";
	CHECK_EQ(hw_ci_evaluate_webhook("pull_request", fork_pr, repo, sizeof(repo), branch, sizeof(branch), sha,
	                                sizeof(sha), reason, sizeof(reason)),
	         -403);

	const char *good_push = "{\"ref\":\"refs/heads/master\",\"after\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
	                        "\"repository\":{\"full_name\":\"Fracital/holyWisp\"}}";
	CHECK_EQ(hw_ci_evaluate_webhook("push", good_push, repo, sizeof(repo), branch, sizeof(branch), sha, sizeof(sha),
	                                reason, sizeof(reason)),
	         2);
	CHECK_STR(repo, "Fracital/holyWisp");
	CHECK_STR(branch, "master");
}

static void test_targets_repos_and_redaction(void) {
	char buf[8192];
	CHECK(hw_ci_targets_json(buf, sizeof(buf)) > 0, "targets json generated");
	CHECK(strstr(buf, "\"linux-x64\"") != NULL, "has linux-x64");
	CHECK(strstr(buf, "\"windows-x64\"") != NULL, "has windows-x64");
	CHECK(strstr(buf, "\"windows-arm64\"") != NULL, "has windows-arm64");
	CHECK(strstr(buf, "\"aarch64-windows-gnu\"") != NULL, "has aarch64-windows-gnu");
	CHECK(strstr(buf, "\"linux-arm64\"") != NULL, "has linux-arm64");
	CHECK(strstr(buf, "\"macos-x64\"") != NULL, "has macos-x64");
	CHECK(strstr(buf, "\"macos-arm64\"") != NULL, "has macos-arm64");
	CHECK(strstr(buf, "\"ios-arm64\"") != NULL, "has ios-arm64");
	CHECK(strstr(buf, "\"aarch64-ios\"") != NULL, "has aarch64-ios");
	CHECK(strstr(buf, "\"android-arm64\"") != NULL, "has android-arm64");
	CHECK(strstr(buf, "\"armdPort\":9477") != NULL, "has armdPort 9477");
	CHECK(strstr(buf, "\"android-x64\"") != NULL, "has android-x64");

	CHECK(hw_ci_repos_json(buf, sizeof(buf)) > 0, "repos json generated");
	CHECK(strstr(buf, "Fracital/holyWisp") != NULL, "has holyWisp repo");
	CHECK(strstr(buf, "Fracital/powerMouse") != NULL, "has powerMouse repo");
	CHECK(strstr(buf, "Fracital/Darkmatter") != NULL, "has Darkmatter repo");

	const hw_ci_repo *dm = hw_ci_find_repo("darkmatter");
	CHECK(dm != NULL, "finds darkmatter by slug");
	if (dm) CHECK_STR(dm->full_name, "Fracital/Darkmatter");
	const hw_ci_repo *dm_alias1 = hw_ci_find_repo("cantseegravity");
	CHECK(dm_alias1 != NULL && dm_alias1 == dm, "cantseegravity slug aliases Darkmatter");
	const hw_ci_repo *dm_alias2 = hw_ci_find_repo("Fracital/CantSeeGravity");
	CHECK(dm_alias2 != NULL && dm_alias2 == dm, "Fracital/CantSeeGravity aliases Darkmatter");

	char log[] = "err token=supersecret12345678 ghp_123456789012345678901234567890";
	hw_ci_redact_secrets(log, "supersecret12345678", NULL);
	CHECK(strstr(log, "supersecret12345678") == NULL, "secret redacted");
	CHECK(strstr(log, "ghp_1234567890") == NULL, "gh token redacted");
}

static void test_runner_config_parser(void) {
	hw_ci_runner_cfg cfg;
	hw_ci_parse_runner_config(NULL, &cfg);
	CHECK_STR(cfg.prefer, "bench");
	CHECK_STR(cfg.fallback, "devbox");
	CHECK_EQ(cfg.max_jobs, 8);
	CHECK_EQ(cfg.memory_high_mb, 4096);
	CHECK_EQ(cfg.memory_max_mb, 5120);
	CHECK_EQ(cfg.fallback_on_oom, 1);

	const char *custom =
	    "{\"steps\":[\"build\",\"test\"],\"runner\":{\"prefer\":\"devbox\",\"fallback\":\"none\","
	    "\"maxJobs\":4,\"memoryHighMb\":4096,\"memoryMaxMb\":6144,\"fallbackOnOom\":false,"
	    "\"requiredTools\":[\"cmake\",\"ninja\"],\"assetBinds\":[\"assets/models/melee\",\"assets/textures/melee\"]}}";
	hw_ci_parse_runner_config(custom, &cfg);
	CHECK_STR(cfg.prefer, "devbox");
	CHECK_STR(cfg.fallback, "none");
	CHECK_EQ(cfg.max_jobs, 4);
	CHECK_EQ(cfg.memory_high_mb, 4096);
	CHECK_EQ(cfg.memory_max_mb, 6144);
	CHECK_EQ(cfg.fallback_on_oom, 0);
	CHECK_EQ(cfg.required_tool_count, 2);
	CHECK_STR(cfg.required_tools[0], "cmake");
	CHECK_STR(cfg.required_tools[1], "ninja");
	CHECK_EQ(cfg.asset_bind_count, 2);
	CHECK_STR(cfg.asset_binds[0], "assets/models/melee");
	CHECK_STR(cfg.asset_binds[1], "assets/textures/melee");
	CHECK_EQ(cfg.cmd_count, 0);

	const char *with_cmds =
	    "{\"steps\":[\"lint\",\"typecheck\",\"test\"],"
	    "\"commands\":{\"lint\":\"node tooling/verify.mjs\",\"test\":\"node --test 'src/{a,b}.test.mjs'\"},"
	    "\"runner\":{\"prefer\":\"bench\",\"fallback\":\"devbox\"},"
	    "\"github\":{\"checkName\":\"custom-ci\"}}";
	hw_ci_parse_runner_config(with_cmds, &cfg);
	CHECK_EQ(cfg.cmd_count, 2);
	CHECK_STR(hw_ci_runner_cfg_get_cmd(&cfg, "lint"), "node tooling/verify.mjs");
	CHECK_STR(hw_ci_runner_cfg_get_cmd(&cfg, "test"), "node --test 'src/{a,b}.test.mjs'");
	CHECK(hw_ci_runner_cfg_get_cmd(&cfg, "prefer") == NULL, "runner keys must not leak into commands");
	CHECK(hw_ci_runner_cfg_get_cmd(&cfg, "checkName") == NULL, "github keys must not leak into commands");
	CHECK_STR(cfg.gh_check_name, "custom-ci");

	const char *with_gates = "{\"steps\":[\"apply\"],\"approvalRequired\":true,\"releaseTag\":\"server-latest\","
	                         "\"pmDir\":\"packages/core\",\"credentials\":[\"signing_cert\",\"aws\"],"
	                         "\"commands\":{\"release\":\"echo rel\"}}";
	hw_ci_parse_runner_config(with_gates, &cfg);
	CHECK_EQ(cfg.approval_required, 1);
	CHECK_STR(cfg.release_tag, "server-latest");
	CHECK_STR(cfg.pm_package_dir, "packages/core");
	CHECK_EQ(cfg.credential_count, 2);
	CHECK_STR(cfg.credentials[0], "signing_cert");
	CHECK_STR(cfg.credentials[1], "aws");
	CHECK_STR(hw_ci_runner_cfg_get_cmd(&cfg, "release"), "echo rel");
}

static void test_approval_and_sha256sums(void) {
	const char *tok = "0123456789abcdef0123456789abcdef";
	CHECK_EQ(hw_ci_check_approval(tok, tok), 1);
	CHECK_EQ(hw_ci_check_approval(tok, "wrong0123456789abcdef0123456789a"), 0);
	CHECK_EQ(hw_ci_check_approval("", ""), 0);
	CHECK_EQ(hw_ci_check_approval("short", "short"), 0);
	CHECK_EQ(hw_ci_check_approval(NULL, tok), 0);

	char dir_tmpl[] = "/tmp/hw-ci-sums-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp succeeded");
	char fp[256];
	snprintf(fp, sizeof(fp), "%s/hello.txt", dir);
	FILE *f = fopen(fp, "wb");
	CHECK(f != NULL, "fopen asset succeeded");
	fputs("abc", f);
	fclose(f);
	char sums_path[512] = "";
	CHECK_EQ(hw_ci_compute_sha256sums(dir, sums_path, sizeof(sums_path)), 1);
	FILE *sf = fopen(sums_path, "r");
	CHECK(sf != NULL, "SHA256SUMS written");
	char line[256] = "";
	CHECK(fgets(line, sizeof(line), sf) != NULL, "SHA256SUMS non-empty");
	fclose(sf);
	// SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
	CHECK(strstr(line, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  hello.txt") != NULL,
	      "SHA256SUMS matches known digest");
	unlink(sums_path);
	unlink(fp);
	rmdir(dir);
}

static void test_resolve_jobs_bounds_and_env_overrides(void) {
	CHECK(HW_LTO_JOBS >= 1 && HW_LTO_JOBS <= 16, "compile-time HW_LTO_JOBS bounded to [1, 16]");
	unsetenv("CTEST_PARALLEL_LEVEL");
	unsetenv("HOLYWISP_BUILD_JOBS");
	int def_j = hw_ci_resolve_jobs();
	CHECK(def_j >= 1 && def_j <= 8, "default jobs bounded to [1, 8]");
	CHECK_EQ(hw_ci_resolve_lto_jobs(), def_j);

	setenv("HOLYWISP_BUILD_JOBS", "4", 1);
	CHECK_EQ(hw_ci_resolve_jobs(), 4);
	CHECK_EQ(hw_ci_resolve_lto_jobs(), 4);

	setenv("CTEST_PARALLEL_LEVEL", "3", 1);
	CHECK_EQ(hw_ci_resolve_jobs(), 3);
	CHECK_EQ(hw_ci_resolve_lto_jobs(), 3);

	setenv("CTEST_PARALLEL_LEVEL", "9999", 1);
	CHECK_EQ(hw_ci_resolve_jobs(), 16);
	CHECK_EQ(hw_ci_resolve_lto_jobs(), 16);

	setenv("CTEST_PARALLEL_LEVEL", "0", 1);
	CHECK_EQ(hw_ci_resolve_jobs(), 4);
	CHECK_EQ(hw_ci_resolve_lto_jobs(), 4);

	setenv("CTEST_PARALLEL_LEVEL", "notanumber", 1);
	CHECK_EQ(hw_ci_resolve_jobs(), 4);
	CHECK_EQ(hw_ci_resolve_lto_jobs(), 4);

	unsetenv("CTEST_PARALLEL_LEVEL");
	unsetenv("HOLYWISP_BUILD_JOBS");
}

static void test_transient_obj_race_detection(void) {
	const char *lld_err =
	    "  = note: rust-lld: error: cannot open "
	    "target/check_fidelity.check_fidelity.cc8cde16913da1bb-cgu.0.rcgu.o: No such file or directory\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(lld_err), 1);

	const char *ld_err = "ld: cannot open build/foo.o: No such file or directory\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(ld_err), 1);

	const char *quoted_err = "ld: cannot open 'target/foo.o': No such file or directory\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(quoted_err), 1);

	const char *src_err = "error: cannot open tools/check_fidelity.rs: No such file or directory\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(src_err), 0);

	const char *perm_err = "rust-lld: error: cannot open target/foo.o: Permission denied\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(perm_err), 0);

	const char *other_line = "cannot open target/foo.o: Permission denied\nNo such file or directory\n";
	CHECK_EQ(hw_ci_is_transient_obj_race(other_line), 0);

	CHECK_EQ(hw_ci_is_transient_obj_race("error[E0308]: mismatched types\n"), 0);
	CHECK_EQ(hw_ci_is_transient_obj_race(""), 0);
	CHECK_EQ(hw_ci_is_transient_obj_race(NULL), 0);
}

static void test_work_ttl_and_prune_and_preflight(void) {
	unsetenv("HW_CI_WORK_TTL_MIN");
	CHECK_EQ(hw_ci_work_ttl_sec(), 30UL * 60UL);

	setenv("HW_CI_WORK_TTL_MIN", "15", 1);
	CHECK_EQ(hw_ci_work_ttl_sec(), 15UL * 60UL);

	setenv("HW_CI_WORK_TTL_MIN", "0", 1);
	CHECK_EQ(hw_ci_work_ttl_sec(), 0UL);

	setenv("HW_CI_WORK_TTL_MIN", "-5", 1);
	CHECK_EQ(hw_ci_work_ttl_sec(), 30UL * 60UL);

	setenv("HW_CI_WORK_TTL_MIN", "notanumber", 1);
	CHECK_EQ(hw_ci_work_ttl_sec(), 30UL * 60UL);

	unsetenv("HW_CI_WORK_TTL_MIN");

	char work_tmpl[] = "/tmp/hw-ci-prune-XXXXXX";
	char *work_root = mkdtemp(work_tmpl);
	CHECK(work_root != NULL, "mkdtemp work_root succeeded");

	char stale_free[512], fresh_dir[512], stale_live_name[512], stale_in_use[512];
	snprintf(stale_free, sizeof(stale_free), "%s/stale-free", work_root);
	snprintf(fresh_dir, sizeof(fresh_dir), "%s/fresh-dir", work_root);
	snprintf(stale_live_name, sizeof(stale_live_name), "%s/stale-live-name", work_root);
	snprintf(stale_in_use, sizeof(stale_in_use), "%s/stale-in-use", work_root);

	CHECK_EQ(mkdir(stale_free, 0700), 0);
	CHECK_EQ(mkdir(fresh_dir, 0700), 0);
	CHECK_EQ(mkdir(stale_live_name, 0700), 0);
	CHECK_EQ(mkdir(stale_in_use, 0700), 0);

	// Place a dummy file inside stale-free to confirm recursive deletion.
	char dummy_file[600];
	snprintf(dummy_file, sizeof(dummy_file), "%s/artifact.txt", stale_free);
	FILE *df = fopen(dummy_file, "w");
	CHECK(df != NULL, "dummy file created");
	if (df) {
		fputs("old", df);
		fclose(df);
	}

	struct utimbuf old_ts;
	old_ts.actime = time(NULL) - 3600;
	old_ts.modtime = time(NULL) - 3600;
	CHECK_EQ(utime(stale_free, &old_ts), 0);
	CHECK_EQ(utime(stale_live_name, &old_ts), 0);
	CHECK_EQ(utime(stale_in_use, &old_ts), 0);

	// Hold `stale_in_use` as cwd in a live child process; pruner must not delete it.
	int ready_pipe[2] = {-1, -1};
	int stop_pipe[2] = {-1, -1};
	CHECK_EQ(pipe(ready_pipe), 0);
	CHECK_EQ(pipe(stop_pipe), 0);
	pid_t child = fork();
	CHECK(child >= 0, "fork holder child succeeded");
	if (child == 0) {
		close(ready_pipe[0]);
		close(stop_pipe[1]);
		if (chdir(stale_in_use) != 0) _exit(2);
		char ok = '1';
		if (write(ready_pipe[1], &ok, 1) != 1) _exit(3);
		close(ready_pipe[1]);
		char buf = 0;
		ssize_t rrc = read(stop_pipe[0], &buf, 1);
		(void)rrc;
		close(stop_pipe[0]);
		_exit(0);
	}
	close(ready_pipe[1]);
	close(stop_pipe[0]);
	char ready = 0;
	CHECK_EQ(read(ready_pipe[0], &ready, 1), 1);
	close(ready_pipe[0]);

	const char *live_names[] = {"stale-live-name"};
	size_t pruned = 0;
	char err[512] = "";
	int rc = hw_ci_preflight_disk_space(work_root, "/var/tmp", NULL, live_names, 1, 1, 1800, &pruned, err, sizeof(err));
	CHECK_EQ(rc, 0);
	CHECK_EQ(pruned, (size_t)1);

	struct stat st;
	CHECK(stat(stale_free, &st) != 0, "stale unreferenced work dir was pruned");
	CHECK(stat(fresh_dir, &st) == 0, "fresh work dir was preserved");
	CHECK(stat(stale_live_name, &st) == 0, "live-named stale work dir was preserved");
	CHECK(stat(stale_in_use, &st) == 0, "process-bound stale work dir was preserved");

	// Verify the floor fails closed on the work_root path with the standard wording.
	err[0] = '\0';
	int fail_rc = hw_ci_preflight_disk_space(work_root, "/var/tmp", NULL, live_names, 1, 1000000000UL, 1800, NULL, err,
	                                         sizeof(err));
	CHECK_EQ(fail_rc, -1);
	CHECK(strstr(err, "[holywisp-ci] ERROR: insufficient free disk space on ") != NULL, "error prefix matches");
	CHECK(strstr(err, work_root) != NULL, "error reports work_root path");

	// Release child and clean up.
	close(stop_pipe[1]);
	int wstatus = 0;
	(void)waitpid(child, &wstatus, 0);
	rmdir(stale_in_use);
	rmdir(stale_live_name);
	rmdir(fresh_dir);
	rmdir(work_root);
}

static void test_wine_runtime_dir_setup(void) {
	char work_tmpl[] = "/tmp/hw-ci-xdg-XXXXXX";
	char *work_root = mkdtemp(work_tmpl);
	CHECK(work_root != NULL, "mkdtemp work_root for xdg succeeded");

	char xdg_dir[512] = "";
	char err[512] = "";
	int rc = hw_ci_prepare_wine_runtime_dir(work_root, "run-1234", xdg_dir, sizeof(xdg_dir), err, sizeof(err));
	CHECK_EQ(rc, 0);
	struct stat st;
	CHECK_EQ(stat(xdg_dir, &st), 0);
	CHECK(S_ISDIR(st.st_mode), "xdg_dir is a directory");
	CHECK_EQ((st.st_mode & 0777), (mode_t)0700);
	rmdir(xdg_dir);

	// Fail closed when target path cannot be created (existing regular file at path).
	char blocker[512];
	snprintf(blocker, sizeof(blocker), "%s/xdg-blocked", work_root);
	FILE *bf = fopen(blocker, "w");
	CHECK(bf != NULL, "blocker file created");
	if (bf) fclose(bf);
	err[0] = '\0';
	rc = hw_ci_prepare_wine_runtime_dir(work_root, "blocked", xdg_dir, sizeof(xdg_dir), err, sizeof(err));
	CHECK_EQ(rc, -1);
	CHECK(strstr(err, "XDG_RUNTIME_DIR") != NULL, "error mentions XDG_RUNTIME_DIR");

	unlink(blocker);
	rmdir(work_root);
}

static void test_live_build_survives_zero_ttl_prune(void) {
	char work_tmpl[] = "/tmp/hw-ci-live-XXXXXX";
	char *work_root = mkdtemp(work_tmpl);
	CHECK(work_root != NULL, "mkdtemp work_root for live build test succeeded");

	char live_fd_dir[512], leased_dir[512], abandoned_dir[512];
	snprintf(live_fd_dir, sizeof(live_fd_dir), "%s/warm-live-fd-build", work_root);
	snprintf(leased_dir, sizeof(leased_dir), "%s/warm-holywisp-df25dcf", work_root);
	snprintf(abandoned_dir, sizeof(abandoned_dir), "%s/warm-abandoned-build", work_root);
	CHECK_EQ(mkdir(live_fd_dir, 0700), 0);
	CHECK_EQ(mkdir(leased_dir, 0700), 0);
	CHECK_EQ(mkdir(abandoned_dir, 0700), 0);

	// Set old mtime on all three dirs (2 hours ago).
	struct utimbuf old_ts;
	old_ts.actime = time(NULL) - 7200;
	old_ts.modtime = time(NULL) - 7200;
	CHECK_EQ(utime(live_fd_dir, &old_ts), 0);
	CHECK_EQ(utime(leased_dir, &old_ts), 0);
	CHECK_EQ(utime(abandoned_dir, &old_ts), 0);

	// Write a stale lease with a dead PID inside abandoned_dir; prune must ignore dead leases.
	char dead_lease[600];
	snprintf(dead_lease, sizeof(dead_lease), "%s/.hw-ci-lease.4194303.dead-run", abandoned_dir);
	FILE *dl = fopen(dead_lease, "w");
	CHECK(dl != NULL, "dead lease file created");
	if (dl) {
		fputs("4194303 dead-run\n", dl);
		fclose(dl);
	}
	CHECK_EQ(utime(abandoned_dir, &old_ts), 0);

	// Touch a live lease on leased_dir and confirm it refreshes mtime.
	CHECK_EQ(hw_ci_touch_dir_lease(leased_dir, "live-run-1"), 0);
	struct stat lst;
	CHECK_EQ(stat(leased_dir, &lst), 0);
	CHECK(time(NULL) - lst.st_mtime < 60, "touch_dir_lease refreshed dir mtime");
	// Backdate leased_dir mtime again to prove the live lease protects it even at TTL=0.
	CHECK_EQ(utime(leased_dir, &old_ts), 0);

	// Start a fake long-running build child holding an open file inside live_fd_dir
	// (while its cwd stays outside live_fd_dir, specifically testing /proc/*/fd protection).
	char open_file[600];
	snprintf(open_file, sizeof(open_file), "%s/build.log", live_fd_dir);
	int ready_pipe[2] = {-1, -1};
	int stop_pipe[2] = {-1, -1};
	CHECK_EQ(pipe(ready_pipe), 0);
	CHECK_EQ(pipe(stop_pipe), 0);
	pid_t child = fork();
	CHECK(child >= 0, "fork fake long-running build succeeded");
	if (child == 0) {
		close(ready_pipe[0]);
		close(stop_pipe[1]);
		if (chdir("/tmp") != 0) _exit(2);
		int fd = open(open_file, O_RDWR | O_CREAT, 0600);
		if (fd < 0) _exit(3);
		char ok = '1';
		if (write(ready_pipe[1], &ok, 1) != 1) _exit(4);
		close(ready_pipe[1]);
		char buf = 0;
		ssize_t rrc = read(stop_pipe[0], &buf, 1);
		(void)rrc;
		close(fd);
		close(stop_pipe[0]);
		_exit(0);
	}
	close(ready_pipe[1]);
	close(stop_pipe[0]);
	char ready = 0;
	CHECK_EQ(read(ready_pipe[0], &ready, 1), 1);
	close(ready_pipe[0]);
	CHECK_EQ(utime(live_fd_dir, &old_ts), 0);

	// Run prune with TTL=0 and empty live_names: both live dirs must survive, abandoned must be removed.
	size_t pruned = hw_ci_prune_stale_work_dirs(work_root, NULL, 0, 0);
	CHECK_EQ(pruned, (size_t)1);

	struct stat st;
	CHECK(stat(live_fd_dir, &st) == 0, "open-fd live build dir survived TTL=0 prune");
	CHECK(stat(leased_dir, &st) == 0, "leased live build dir survived TTL=0 prune");
	CHECK(stat(abandoned_dir, &st) != 0, "abandoned dir with dead lease was removed");

	// Releasing the lease allows a TTL=0 prune to reclaim leased_dir.
	hw_ci_release_dir_lease(leased_dir, "live-run-1");
	size_t pruned2 = hw_ci_prune_stale_work_dirs(work_root, NULL, 0, 0);
	CHECK_EQ(pruned2, (size_t)1);
	CHECK(stat(leased_dir, &st) != 0, "released dir reclaimed on TTL=0 prune");

	// Clean up child and remaining dir.
	close(stop_pipe[1]);
	int wstatus = 0;
	(void)waitpid(child, &wstatus, 0);
	unlink(open_file);
	rmdir(live_fd_dir);
	rmdir(work_root);
}

static void test_reclaim_warm_git_worktrees_and_report_unfreed(void) {
	char root_tmpl[] = "/tmp/hw-ci-wt-XXXXXX";
	char *root = mkdtemp(root_tmpl);
	CHECK(root != NULL, "mkdtemp root for worktree reclaim test succeeded");

	char origin_dir[256], main_dir[256], work_dir[256];
	char clean_wt[320], dirty_wt[320], unpushed_wt[320];
	snprintf(origin_dir, sizeof(origin_dir), "%s/origin.git", root);
	snprintf(main_dir, sizeof(main_dir), "%s/main", root);
	snprintf(work_dir, sizeof(work_dir), "%s/work", root);
	snprintf(clean_wt, sizeof(clean_wt), "%s/warm-demo-clean", work_dir);
	snprintf(dirty_wt, sizeof(dirty_wt), "%s/warm-demo-dirty", work_dir);
	snprintf(unpushed_wt, sizeof(unpushed_wt), "%s/warm-demo-unpushed", work_dir);
	CHECK_EQ(mkdir(work_dir, 0700), 0);

	char cmd[8192];
	snprintf(cmd, sizeof(cmd),
	         "git init --bare -q '%s' && "
	         "git clone -q '%s' '%s' && "
	         "git -C '%s' config user.name test && "
	         "git -C '%s' config user.email test@example.com && "
	         "printf 'base\\n' > '%s/hello.txt' && "
	         "git -C '%s' add hello.txt && "
	         "git -C '%s' commit -q -m init && "
	         "git -C '%s' push -q -u origin HEAD && "
	         "git -C '%s' worktree add -q --detach '%s' HEAD && "
	         "git -C '%s' worktree add -q --detach '%s' HEAD && "
	         "git -C '%s' worktree add -q -b local-wip '%s' HEAD",
	         origin_dir, origin_dir, main_dir, main_dir, main_dir, main_dir, main_dir, main_dir, main_dir, main_dir,
	         clean_wt, main_dir, dirty_wt, main_dir, unpushed_wt);
	CHECK_EQ(system(cmd), 0);

	// Place a dead lease inside clean_wt; it must not block reclamation.
	char dead_lease[600];
	snprintf(dead_lease, sizeof(dead_lease), "%s/.hw-ci-lease.4194303.dead-run", clean_wt);
	FILE *dl = fopen(dead_lease, "w");
	CHECK(dl != NULL, "dead lease file created in clean_wt");
	if (dl) {
		fputs("4194303 dead-run\n", dl);
		fclose(dl);
	}

	// Add uncommitted 4096-byte file in dirty_wt.
	char payload[4096];
	memset(payload, 'A', sizeof(payload));
	char dirty_file[600];
	snprintf(dirty_file, sizeof(dirty_file), "%s/wip.bin", dirty_wt);
	FILE *df = fopen(dirty_file, "wb");
	CHECK(df != NULL, "dirty wip.bin created");
	if (df) {
		CHECK_EQ(fwrite(payload, 1, sizeof(payload), df), sizeof(payload));
		fclose(df);
	}

	// Add an unpushed 4096-byte commit in unpushed_wt.
	char unpushed_file[600];
	snprintf(unpushed_file, sizeof(unpushed_file), "%s/local.bin", unpushed_wt);
	FILE *uf = fopen(unpushed_file, "wb");
	CHECK(uf != NULL, "unpushed local.bin created");
	if (uf) {
		CHECK_EQ(fwrite(payload, 1, sizeof(payload), uf), sizeof(payload));
		fclose(uf);
	}
	snprintf(cmd, sizeof(cmd),
	         "git -C '%s' config user.name test && "
	         "git -C '%s' config user.email test@example.com && "
	         "git -C '%s' add local.bin && "
	         "git -C '%s' commit -q -m local",
	         unpushed_wt, unpushed_wt, unpushed_wt, unpushed_wt);
	CHECK_EQ(system(cmd), 0);

	// Under disk pressure (impossible min_mb), preflight must reclaim the fresh clean worktree
	// with a dead lease, preserve dirty and unpushed worktrees, and report unfreed bytes.
	size_t pruned = 0;
	char err[512] = "";
	int rc = hw_ci_preflight_disk_space(work_dir, "/var/tmp", NULL, NULL, 0, 1000000000UL, 1800, &pruned, err,
	                                    sizeof(err));
	CHECK_EQ(rc, -1);
	CHECK_EQ(pruned, (size_t)1);

	struct stat st;
	CHECK(stat(clean_wt, &st) != 0, "clean warm git worktree with dead lease was reclaimed");
	CHECK(stat(dirty_wt, &st) == 0, "dirty warm git worktree was preserved");
	CHECK(stat(unpushed_wt, &st) == 0, "unpushed warm git worktree was preserved");
	const char *marker = strstr(err, "reclaimable bytes not freed: ");
	CHECK(marker != NULL, "floor error reports reclaimable bytes not freed");
	if (marker) {
		unsigned long long unfreed = strtoull(marker + strlen("reclaimable bytes not freed: "), NULL, 10);
		CHECK(unfreed >= 8192ULL, "unfreed bytes reflects preserved worktrees");
	}

	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	int rm_rc = system(cmd);
	CHECK_EQ(rm_rc, 0);
}

static void test_work_max_keep_lru_and_startup_sweep(void) {
	const char *orig_keep = getenv("HW_CI_WORK_MAX_KEEP");
	char saved_keep[64] = "";
	if (orig_keep) snprintf(saved_keep, sizeof(saved_keep), "%s", orig_keep);
	const char *orig_ttl = getenv("HW_CI_WORK_TTL_MIN");
	char saved_ttl[64] = "";
	if (orig_ttl) snprintf(saved_ttl, sizeof(saved_ttl), "%s", orig_ttl);
	const char *orig_tmp = getenv("HW_CI_TMP_ROOT");
	char saved_tmp[512] = "";
	if (orig_tmp) snprintf(saved_tmp, sizeof(saved_tmp), "%s", orig_tmp);

	unsetenv("HW_CI_WORK_MAX_KEEP");
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)4);
	setenv("HW_CI_WORK_MAX_KEEP", "0", 1);
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)0);
	setenv("HW_CI_WORK_MAX_KEEP", "2", 1);
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)2);
	setenv("HW_CI_WORK_MAX_KEEP", "9999", 1);
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)256);
	setenv("HW_CI_WORK_MAX_KEEP", "-1", 1);
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)4);
	setenv("HW_CI_WORK_MAX_KEEP", "abc", 1);
	CHECK_EQ(hw_ci_work_max_keep(), (size_t)4);

	char root_tmpl[] = "/tmp/hw-ci-lru-XXXXXX";
	char *tmp_root = mkdtemp(root_tmpl);
	CHECK(tmp_root != NULL, "mkdtemp tmp_root for LRU test succeeded");
	char work_dir[512], out_dir[512], wine_dir[512], runs_dir[512];
	snprintf(work_dir, sizeof(work_dir), "%s/work", tmp_root);
	snprintf(out_dir, sizeof(out_dir), "%s/out", tmp_root);
	snprintf(wine_dir, sizeof(wine_dir), "%s/wine", tmp_root);
	snprintf(runs_dir, sizeof(runs_dir), "%s/runs", tmp_root);
	CHECK_EQ(mkdir(work_dir, 0700), 0);
	CHECK_EQ(mkdir(out_dir, 0700), 0);
	CHECK_EQ(mkdir(wine_dir, 0700), 0);
	CHECK_EQ(mkdir(runs_dir, 0700), 0);

	time_t now = time(NULL);
	char d_active_name[600], d_active_lease[600], d_expired[600];
	char d_fresh[6][600];
	snprintf(d_active_name, sizeof(d_active_name), "%s/active-by-name", work_dir);
	snprintf(d_active_lease, sizeof(d_active_lease), "%s/active-by-lease", work_dir);
	snprintf(d_expired, sizeof(d_expired), "%s/expired-old", work_dir);
	CHECK_EQ(mkdir(d_active_name, 0700), 0);
	CHECK_EQ(mkdir(d_active_lease, 0700), 0);
	CHECK_EQ(mkdir(d_expired, 0700), 0);

	struct utimbuf ts;
	ts.actime = ts.modtime = now - 500;
	CHECK_EQ(utime(d_active_name, &ts), 0);
	CHECK_EQ(hw_ci_touch_dir_lease(d_active_lease, "lease-run-1"), 0);
	ts.actime = ts.modtime = now - 600;
	CHECK_EQ(utime(d_active_lease, &ts), 0);
	ts.actime = ts.modtime = now - 7200;
	CHECK_EQ(utime(d_expired, &ts), 0);

	// 6 fresh completed dirs younger than TTL=1800: newest is idx 5 (now), oldest is idx 0 (now - 50).
	for (int i = 0; i < 6; i++) {
		snprintf(d_fresh[i], sizeof(d_fresh[i]), "%s/fresh-%d", work_dir, i);
		CHECK_EQ(mkdir(d_fresh[i], 0700), 0);
		ts.actime = ts.modtime = now - (50 - i * 10);
		CHECK_EQ(utime(d_fresh[i], &ts), 0);
	}

	const char *live[] = {"active-by-name"};
	size_t pruned = hw_ci_prune_work_dirs(work_dir, live, 1, 1800, 2);
	CHECK_EQ(pruned, (size_t)5); // 4 older fresh dirs + 1 expired dir

	struct stat st;
	CHECK(stat(d_active_name, &st) == 0, "active-by-name stayed");
	CHECK(stat(d_active_lease, &st) == 0, "active-by-lease stayed");
	CHECK(stat(d_expired, &st) != 0, "expired-old pruned");
	for (int i = 0; i < 4; i++) {
		CHECK(stat(d_fresh[i], &st) != 0, "older fresh dir %d pruned by LRU cap", i);
	}
	CHECK(stat(d_fresh[4], &st) == 0, "2nd newest fresh dir stayed");
	CHECK(stat(d_fresh[5], &st) == 0, "newest fresh dir stayed");

	// TTL-only expiry still removes dirs even when retained count <= max_keep.
	ts.actime = ts.modtime = now - 7200;
	CHECK_EQ(utime(d_fresh[4], &ts), 0);
	CHECK_EQ(hw_ci_prune_work_dirs(work_dir, live, 1, 1800, 10), (size_t)1);
	CHECK(stat(d_fresh[4], &st) != 0, "expired dir pruned even under max_keep=10");
	CHECK(stat(d_fresh[5], &st) == 0, "fresh newest dir kept under max_keep=10");

	// max_keep=0 deletes remaining completed dirs immediately while keeping active dirs untouched.
	CHECK_EQ(hw_ci_prune_work_dirs(work_dir, live, 1, 1800, 0), (size_t)1);
	CHECK(stat(d_fresh[5], &st) != 0, "fresh dir deleted immediately when max_keep=0");
	CHECK(stat(d_active_name, &st) == 0, "active-by-name stayed under max_keep=0");
	CHECK(stat(d_active_lease, &st) == 0, "active-by-lease stayed under max_keep=0");

	// Startup sweep with HW_CI_TMP_ROOT + HW_CI_WORK_MAX_KEEP=1 + HW_CI_WORK_TTL_MIN=30
	// prunes orphaned work/out/wine dirs while preserving newest 1 work dir and live-leased dir.
	char d_keep_newest[600], d_orphan_excess[600], d_out_stale[600], d_wine_stale[600];
	snprintf(d_keep_newest, sizeof(d_keep_newest), "%s/warm-newest", work_dir);
	snprintf(d_orphan_excess, sizeof(d_orphan_excess), "%s/warm-orphan-excess", work_dir);
	snprintf(d_out_stale, sizeof(d_out_stale), "%s/stale-out-run", out_dir);
	snprintf(d_wine_stale, sizeof(d_wine_stale), "%s/stale-wine-run", wine_dir);
	CHECK_EQ(mkdir(d_keep_newest, 0700), 0);
	CHECK_EQ(mkdir(d_orphan_excess, 0700), 0);
	CHECK_EQ(mkdir(d_out_stale, 0700), 0);
	CHECK_EQ(mkdir(d_wine_stale, 0700), 0);
	ts.actime = ts.modtime = now - 30;
	CHECK_EQ(utime(d_orphan_excess, &ts), 0);
	ts.actime = ts.modtime = now;
	CHECK_EQ(utime(d_keep_newest, &ts), 0);
	ts.actime = ts.modtime = now - 7200;
	CHECK_EQ(utime(d_out_stale, &ts), 0);
	CHECK_EQ(utime(d_wine_stale, &ts), 0);
	// Give active-by-name an old mtime so startup sweep (no live_names) prunes it too.
	CHECK_EQ(utime(d_active_name, &ts), 0);

	setenv("HW_CI_TMP_ROOT", tmp_root, 1);
	setenv("HW_CI_WORK_MAX_KEEP", "1", 1);
	setenv("HW_CI_WORK_TTL_MIN", "30", 1);
	CHECK_EQ(hw_ci_engine_start(1, NULL, runs_dir), 0);

	// Startup sweep runs asynchronously on ci_bg_thread so bind()/listen() is never delayed.
	for (int i = 0; i < 100; i++) {
		if (stat(d_orphan_excess, &st) != 0 && stat(d_active_name, &st) != 0 && stat(d_out_stale, &st) != 0 &&
		    stat(d_wine_stale, &st) != 0) {
			break;
		}
		usleep(50000);
	}
	hw_ci_engine_stop();

	CHECK(stat(d_keep_newest, &st) == 0, "startup sweep kept newest dir within max_keep=1");
	CHECK(stat(d_active_lease, &st) == 0, "startup sweep preserved live-leased dir");
	CHECK(stat(d_orphan_excess, &st) != 0, "startup sweep pruned excess fresh orphan dir");
	CHECK(stat(d_active_name, &st) != 0, "startup sweep pruned unleased stale orphan dir");
	CHECK(stat(d_out_stale, &st) != 0, "startup sweep pruned stale out dir");
	CHECK(stat(d_wine_stale, &st) != 0, "startup sweep pruned stale wine dir");

	hw_ci_release_dir_lease(d_active_lease, "lease-run-1");
	CHECK_EQ(hw_ci_prune_work_dirs(work_dir, NULL, 0, 1800, 0), (size_t)2);

	rmdir(work_dir);
	rmdir(out_dir);
	rmdir(wine_dir);
	rmdir(runs_dir);
	rmdir(tmp_root);

	if (orig_keep)
		setenv("HW_CI_WORK_MAX_KEEP", saved_keep, 1);
	else
		unsetenv("HW_CI_WORK_MAX_KEEP");
	if (orig_ttl)
		setenv("HW_CI_WORK_TTL_MIN", saved_ttl, 1);
	else
		unsetenv("HW_CI_WORK_TTL_MIN");
	if (orig_tmp)
		setenv("HW_CI_TMP_ROOT", saved_tmp, 1);
	else
		unsetenv("HW_CI_TMP_ROOT");
}

static long long test_monotonic_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static int test_pick_ephemeral_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = 0;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t len = sizeof(addr);
	if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
		close(fd);
		return -1;
	}
	int port = (int)ntohs(addr.sin_port);
	close(fd);
	return port;
}

static int test_connect_loopback(int port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int test_http_get_fast(int port, const char *path, char *out, size_t cap, long long *elapsed_ms) {
	long long t0 = test_monotonic_ms();
	int fd = test_connect_loopback(port);
	if (fd < 0) return -1;
	struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	char req[256];
	int rlen = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", path);
	if (rlen <= 0 || send(fd, req, (size_t)rlen, 0) != rlen) {
		close(fd);
		return -1;
	}
	size_t used = 0;
	while (used + 1 < cap) {
		ssize_t n = recv(fd, out + used, cap - 1 - used, 0);
		if (n <= 0) break;
		used += (size_t)n;
	}
	out[used] = '\0';
	close(fd);
	if (elapsed_ms) *elapsed_ms = test_monotonic_ms() - t0;
	return (int)used;
}

static void test_serve_responsive_with_stalled_clients(void) {
	char root_tmpl[] = "/tmp/hw-ci-serve-XXXXXX";
	char *tmp_root = mkdtemp(root_tmpl);
	CHECK(tmp_root != NULL, "mkdtemp tmp_root for serve test succeeded");
	char runs_dir[512], ui_dir[512];
	snprintf(runs_dir, sizeof(runs_dir), "%s/runs", tmp_root);
	snprintf(ui_dir, sizeof(ui_dir), "%s/ui", tmp_root);
	CHECK_EQ(mkdir(runs_dir, 0700), 0);
	CHECK_EQ(mkdir(ui_dir, 0700), 0);

	// Seed an orphaned run file to ensure startup reconcile does not block bind()/listen().
	char orphan_path[640];
	snprintf(orphan_path, sizeof(orphan_path), "%s/startup-orphan.json", runs_dir);
	FILE *of = fopen(orphan_path, "w");
	CHECK(of != NULL, "startup orphan json created");
	if (of) {
		long long old = (long long)time(NULL) - 3600;
		fprintf(of,
		        "{\"id\":\"startup-orphan\",\"repo\":\"x/y\",\"slug\":\"y\",\"branch\":\"main\",\"sha\":\"abc\","
		        "\"event\":\"push\",\"state\":\"running\",\"runner\":\"devbox\",\"workerPid\":4194303,"
		        "\"createdAt\":%lld,\"startedAt\":%lld,\"heartbeatAt\":%lld}\n",
		        old, old, old);
		fclose(of);
	}

	int port = test_pick_ephemeral_port();
	CHECK(port > 0, "picked ephemeral port");
	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%d", port);

	pid_t child = fork();
	CHECK(child >= 0, "fork ci serve child succeeded");
	if (child == 0) {
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0) {
			dup2(dn, STDOUT_FILENO);
			dup2(dn, STDERR_FILENO);
			close(dn);
		}
		setenv("HW_CI_DISABLE_GH_STATUS", "1", 1);
		setenv("HW_CI_BENCH_DISABLED", "1", 1);
		setenv("HW_CI_TMP_ROOT", tmp_root, 1);
		setenv("HW_CI_RUNS_DIR", runs_dir, 1);
		setenv("HW_CI_UI_DIR", ui_dir, 1);
		char *argv[] = {(char *)"holywisp", (char *)"ci",        (char *)"serve",       (char *)"--host",
		                (char *)"127.0.0.1", (char *)"--port",   port_str,              (char *)"--concurrency",
		                (char *)"1",         (char *)"--ui-dir", ui_dir,                NULL};
		_exit(hw_ci_dispatch(11, argv));
	}

	// Wait for listen() to come up (should be well under 2 seconds).
	int probe_fd = -1;
	for (int i = 0; i < 100; i++) {
		probe_fd = test_connect_loopback(port);
		if (probe_fd >= 0) break;
		usleep(20000);
	}
	CHECK(probe_fd >= 0, "ci serve bound and accepted TCP connection");
	if (probe_fd >= 0) close(probe_fd);

	// Hold 8 completely silent (0-byte) clients, 2 partial slowloris clients, and 1 stalled SSE reader.
	int stalled[11];
	for (int i = 0; i < 11; i++) stalled[i] = -1;
	for (int i = 0; i < 8; i++) {
		stalled[i] = test_connect_loopback(port);
		CHECK(stalled[i] >= 0, "stalled 0-byte client %d connected", i);
	}
	for (int i = 8; i < 10; i++) {
		stalled[i] = test_connect_loopback(port);
		CHECK(stalled[i] >= 0, "slowloris client %d connected", i);
		if (stalled[i] >= 0) {
			static const char partial[] = "GET /api/sta";
			ssize_t sw = send(stalled[i], partial, sizeof(partial) - 1, 0);
			(void)sw;
		}
	}
	stalled[10] = test_connect_loopback(port);
	CHECK(stalled[10] >= 0, "stalled SSE client connected");
	if (stalled[10] >= 0) {
		static const char sse_req[] = "GET /api/events HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
		ssize_t sw = send(stalled[10], sse_req, sizeof(sse_req) - 1, 0);
		(void)sw;
	}

	char resp[4096];
	long long status_ms = -1, health_ms = -1;
	int n_status = test_http_get_fast(port, "/api/status", resp, sizeof(resp), &status_ms);
	CHECK(n_status > 0, "/api/status returned response");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "/api/status returned HTTP 200");
	CHECK(strstr(resp, "\"service\":\"holywisp-ci\"") != NULL, "/api/status body valid");
	CHECK(status_ms >= 0 && status_ms < 500, "/api/status responded in < 500ms (got %lldms)", status_ms);

	resp[0] = '\0';
	int n_health = test_http_get_fast(port, "/health", resp, sizeof(resp), &health_ms);
	CHECK(n_health > 0, "/health returned response");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "/health returned HTTP 200");
	CHECK(health_ms >= 0 && health_ms < 500, "/health responded in < 500ms (got %lldms)", health_ms);

	// Async startup reconcile should also transition the orphan run without blocking startup.
	char obuf[4096] = "";
	for (int i = 0; i < 60; i++) {
		obuf[0] = '\0';
		FILE *rf = fopen(orphan_path, "r");
		if (rf) {
			size_t rn = fread(obuf, 1, sizeof(obuf) - 1, rf);
			obuf[rn] = '\0';
			fclose(rf);
		}
		if (strstr(obuf, "\"state\":\"interrupted\"") != NULL) break;
		usleep(50000);
	}
	CHECK(strstr(obuf, "\"state\":\"interrupted\"") != NULL, "async startup reconcile marked orphan interrupted");

	for (int i = 0; i < 11; i++) {
		if (stalled[i] >= 0) close(stalled[i]);
	}
	kill(child, SIGTERM);
	int wstatus = 0;
	(void)waitpid(child, &wstatus, 0);

	char rm_cmd[640];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", tmp_root);
	int rm_rc = system(rm_cmd);
	CHECK_EQ(rm_rc, 0);
}

int main(void) {
	RUN(test_hmac_signature);
	RUN(test_webhook_allowlist_and_fork_rejection);
	RUN(test_targets_repos_and_redaction);
	RUN(test_runner_config_parser);
	RUN(test_approval_and_sha256sums);
	RUN(test_resolve_jobs_bounds_and_env_overrides);
	RUN(test_transient_obj_race_detection);
	RUN(test_work_ttl_and_prune_and_preflight);
	RUN(test_work_max_keep_lru_and_startup_sweep);
	RUN(test_live_build_survives_zero_ttl_prune);
	RUN(test_reclaim_warm_git_worktrees_and_report_unfreed);
	RUN(test_wine_runtime_dir_setup);
	RUN(test_single_run_poll_reconciles_orphans);
	RUN(test_serve_responsive_with_stalled_clients);
	return 0;
}
