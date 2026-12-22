/*
 * tests/test_hw_ci.c - Unit tests for pure C11 holywisp ci engine.
 */
#include "holywisp/sha256.h"

#include "mcp/hw_ci.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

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
}

int main(void) {
	RUN(test_hmac_signature);
	RUN(test_webhook_allowlist_and_fork_rejection);
	RUN(test_targets_repos_and_redaction);
	RUN(test_runner_config_parser);
	return 0;
}
