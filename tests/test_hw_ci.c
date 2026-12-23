/*
 * tests/test_hw_ci.c - Unit tests for pure C11 holywisp ci engine.
 */
#include "holywisp/sha256.h"

#include "mcp/hw_ci.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

	CHECK(hw_ci_repos_json(buf, sizeof(buf)) > 0, "repos json generated");
	CHECK(strstr(buf, "Fracital/holyWisp") != NULL, "has holyWisp repo");
	CHECK(strstr(buf, "Fracital/powerMouse") != NULL, "has powerMouse repo");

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

int main(void) {
	RUN(test_hmac_signature);
	RUN(test_webhook_allowlist_and_fork_rejection);
	RUN(test_targets_repos_and_redaction);
	RUN(test_runner_config_parser);
	RUN(test_approval_and_sha256sums);
	RUN(test_resolve_jobs_bounds_and_env_overrides);
	RUN(test_transient_obj_race_detection);
	return 0;
}
