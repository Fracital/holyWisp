/*
 * tests/test_ci_ghapp.c - Unit tests for src/mcp/hw_ci_ghapp.c.
 */
#include "holywisp/ci_ghapp.h"
#include "holywisp/sha256.h"

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

static void compute_sig_header(const char *secret, const char *body, char *out, size_t cap) {
	uint8_t digest[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), body, strlen(body), digest);
	int o = snprintf(out, cap, "sha256=");
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		o += snprintf(out + o, cap - (size_t)o, "%02x", digest[i]);
	}
}

static void test_manifest_and_setup_html(void) {
	char json[2048];
	char html[4096];
	int jn = hw_ci_ghapp_manifest_json("holywisp-ci", "https://ci.eli.gift", json, sizeof(json));
	CHECK(jn > 0, "manifest json generated");
	CHECK(strstr(json, "\"checks\":\"write\"") != NULL, "manifest requests checks:write");
	CHECK(strstr(json, "\"statuses\":\"write\"") != NULL, "manifest requests statuses:write");
	CHECK(strstr(json, "\"contents\":\"write\"") != NULL, "manifest requests contents:write");
	CHECK(strstr(json, "\"pull_requests\":\"write\"") != NULL, "manifest requests pull_requests:write");
	CHECK(strstr(json, "\"issues\":\"write\"") != NULL, "manifest requests issues:write");
	CHECK(strstr(json, "\"actions\":\"write\"") != NULL, "manifest requests actions:write");
	CHECK(strstr(json, "\"deployments\":\"write\"") != NULL, "manifest requests deployments:write");
	CHECK(strstr(json, "\"metadata\":\"read\"") != NULL, "manifest requests metadata:read");
	CHECK(strstr(json, "\"hook_attributes\":{\"url\":\"https://ci.eli.gift/webhook/github\"") != NULL,
	      "manifest sets webhook url");
	CHECK(strstr(json, "\"check_run\"") != NULL && strstr(json, "\"check_suite\"") != NULL &&
	          strstr(json, "\"issue_comment\"") != NULL && strstr(json, "\"commit_comment\"") != NULL,
	      "manifest subscribes to check and comment events");

	int hn = hw_ci_ghapp_setup_html("holywisp-ci", "https://ci.eli.gift", html, sizeof(html));
	CHECK(hn > 0, "setup html generated");
	CHECK(strstr(html, "https://github.com/settings/apps/new") != NULL, "setup html posts to github app manifest url");
	CHECK(strstr(html, "&quot;checks&quot;") != NULL, "setup html escapes manifest json");

	int ho = hw_ci_ghapp_setup_html_org("holywisp-ci", "https://ci.eli.gift", "Fracital", html, sizeof(html));
	CHECK(ho > 0, "setup html org generated");
	CHECK(strstr(html, "https://github.com/organizations/Fracital/settings/apps/new") != NULL,
	      "setup html org posts to org manifest url");
	printf("ok manifest_and_setup_html\n");
}

static void test_config_save_load_0600(void) {
	char dir_tmpl[] = "/tmp/hw-ghapp-test-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp succeeded");

	const char *secret = "0123456789abcdef0123456789abcdef";
	const char *pem = "-----BEGIN PRIVATE KEY-----\nTEST\n-----END PRIVATE KEY-----\n";
	hw_ci_ghapp_cfg saved;
	hw_ci_ghapp_cfg loaded;
	CHECK(hw_ci_ghapp_save_manifest_result(dir, 123456ULL, "holywisp-ci", "https://ci.eli.gift", secret, pem, &saved) ==
	          0,
	      "save_manifest_result succeeded");
	CHECK(saved.configured == 1, "saved cfg marked configured");

	struct stat st;
	char env_path[560];
	snprintf(env_path, sizeof(env_path), "%s/ghapp.env", dir);
	CHECK(stat(env_path, &st) == 0 && (st.st_mode & 0777) == 0600, "ghapp.env has mode 0600");
	CHECK(stat(saved.pem_path, &st) == 0 && (st.st_mode & 0777) == 0600, "ghapp.pem has mode 0600");

	CHECK(hw_ci_ghapp_cfg_load(&loaded, dir) == 0, "cfg_load succeeded");
	CHECK(loaded.configured == 1 && loaded.app_id == 123456ULL, "loaded app_id matches");
	CHECK(strcmp(loaded.app_slug, "holywisp-ci") == 0, "loaded slug matches");
	CHECK(strcmp(loaded.webhook_secret, secret) == 0, "loaded secret matches");

	// Short secret must fail closed.
	CHECK(hw_ci_ghapp_save_manifest_result(dir, 123456ULL, "s", "https://ci.eli.gift", "short", pem, NULL) != 0,
	      "save_manifest_result rejects short secret");

	unlink(env_path);
	unlink(saved.pem_path);
	rmdir(dir);
	printf("ok config_save_load_0600\n");
}

static void test_webhook_verify_and_replay(void) {
	hw_ci_ghapp_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.webhook_secret, sizeof(cfg.webhook_secret), "super-secret-webhook-key-2026");

	const char *body = "{\"zen\":\"keep it simple\"}";
	char sig[128];
	compute_sig_header(cfg.webhook_secret, body, sig, sizeof(sig));

	CHECK(hw_ci_ghapp_verify_webhook(&cfg, sig, body, strlen(body), 1000, 950, 300) == 1,
	      "valid signature within replay window passes");
	CHECK(hw_ci_ghapp_verify_webhook(&cfg, NULL, body, strlen(body), 1000, 950, 300) == 0,
	      "missing signature rejected");
	CHECK(hw_ci_ghapp_verify_webhook(&cfg, "sha256=deadbeef", body, strlen(body), 1000, 950, 300) == 0,
	      "wrong signature rejected");
	CHECK(hw_ci_ghapp_verify_webhook(&cfg, sig, body, strlen(body), 1000, 500, 300) == 0,
	      "stale delivery timestamp rejected");

	snprintf(cfg.webhook_secret, sizeof(cfg.webhook_secret), "short");
	CHECK(hw_ci_ghapp_verify_webhook(&cfg, sig, body, strlen(body), 1000, 950, 300) == 0,
	      "short webhook secret fails closed");
	printf("ok webhook_verify_and_replay\n");
}

static void test_webhook_parse_events(void) {
	hw_ci_ghapp_event ev;

	const char *push_json = "{\"ref\":\"refs/heads/main\",\"after\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
	                        "\"repository\":{\"full_name\":\"aireplacedu/kewl\"},\"installation\":{\"id\":9999}}";
	CHECK(hw_ci_ghapp_parse_webhook("push", push_json, &ev) == HW_GHAPP_EVT_PUSH, "push event parsed");
	CHECK(ev.installation_id == 9999 && strcmp(ev.repo, "aireplacedu/kewl") == 0 && strcmp(ev.branch, "main") == 0,
	      "push fields extracted");

	const char *rerun_json =
	    "{\"action\":\"rerequested\",\"check_run\":{\"head_sha\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
	    "\"check_suite\":{\"head_branch\":\"main\"}},"
	    "\"repository\":{\"full_name\":\"aireplacedu/kewl\"},\"installation\":{\"id\":42}}";
	CHECK(hw_ci_ghapp_parse_webhook("check_run", rerun_json, &ev) == HW_GHAPP_EVT_CHECK_RERUN,
	      "check_run rerequested parsed");
	CHECK(ev.installation_id == 42 && strcmp(ev.sha, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb") == 0,
	      "check_run sha extracted");

	const char *suite_json =
	    "{\"action\":\"rerequested\",\"check_suite\":{\"head_sha\":\"cccccccccccccccccccccccccccccccccccccccc\","
	    "\"head_branch\":\"master\"},\"repository\":{\"full_name\":\"Fracital/holyWisp\"},"
	    "\"installation\":{\"id\":7}}";
	CHECK(hw_ci_ghapp_parse_webhook("check_suite", suite_json, &ev) == HW_GHAPP_EVT_CHECK_RERUN,
	      "check_suite rerequested parsed");
	CHECK(ev.installation_id == 7 && strcmp(ev.branch, "master") == 0, "check_suite fields extracted");

	const char *pr_same_json = "{\"action\":\"opened\",\"number\":42,\"pull_request\":{\"number\":42,"
	                           "\"head\":{\"ref\":\"feat/harden\",\"sha\":\"dddddddddddddddddddddddddddddddddddddddd\","
	                           "\"repo\":{\"full_name\":\"Fracital/holyWisp\"}},"
	                           "\"base\":{\"repo\":{\"full_name\":\"Fracital/holyWisp\"}}},"
	                           "\"repository\":{\"full_name\":\"Fracital/holyWisp\"},\"installation\":{\"id\":11}}";
	CHECK(hw_ci_ghapp_parse_webhook("pull_request", pr_same_json, &ev) == HW_GHAPP_EVT_PR,
	      "same-repo pull_request parsed");
	CHECK(ev.pr_number == 42 && ev.is_fork == 0, "same-repo PR has pr_number=42 and is_fork=0");
	CHECK(strcmp(ev.head_repo, "Fracital/holyWisp") == 0 && strcmp(ev.branch, "feat/harden") == 0,
	      "same-repo PR head_repo and branch extracted");

	const char *pr_fork_json = "{\"action\":\"synchronize\",\"number\":77,\"pull_request\":{"
	                           "\"head\":{\"ref\":\"evil-branch\",\"sha\":\"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee\","
	                           "\"repo\":{\"full_name\":\"attacker/holyWisp\"}},"
	                           "\"base\":{\"repo\":{\"full_name\":\"Fracital/holyWisp\"}}},"
	                           "\"repository\":{\"full_name\":\"Fracital/holyWisp\"},\"installation\":{\"id\":11}}";
	CHECK(hw_ci_ghapp_parse_webhook("pull_request", pr_fork_json, &ev) == HW_GHAPP_EVT_PR, "fork pull_request parsed");
	CHECK(ev.pr_number == 77 && ev.is_fork == 1, "fork PR flagged is_fork=1 with top-level pr_number");
	CHECK(strcmp(ev.head_repo, "attacker/holyWisp") == 0, "fork PR head_repo extracted");

	const char *pr_missing_repo_json =
	    "{\"action\":\"reopened\",\"pull_request\":{\"number\":88,"
	    "\"head\":{\"ref\":\"ghost\",\"sha\":\"ffffffffffffffffffffffffffffffffffffffff\",\"repo\":null},"
	    "\"base\":{\"repo\":{\"full_name\":\"Fracital/holyWisp\"}}},"
	    "\"repository\":{\"full_name\":\"Fracital/holyWisp\"},\"installation\":{\"id\":11}}";
	CHECK(hw_ci_ghapp_parse_webhook("pull_request", pr_missing_repo_json, &ev) == HW_GHAPP_EVT_PR,
	      "pull_request with null head.repo parsed");
	CHECK(ev.pr_number == 88 && ev.is_fork == 1 && ev.head_repo[0] == '\0',
	      "null head.repo flagged is_fork=1 without spilling into base.repo");

	const char *pr_no_repo_key_json =
	    "{\"action\":\"opened\",\"pull_request\":{\"number\":89,"
	    "\"head\":{\"ref\":\"ghost2\",\"sha\":\"1111111111111111111111111111111111111111\"},"
	    "\"base\":{\"repo\":{\"full_name\":\"Fracital/holyWisp\"}}},"
	    "\"repository\":{\"full_name\":\"Fracital/holyWisp\"},\"installation\":{\"id\":11}}";
	CHECK(hw_ci_ghapp_parse_webhook("pull_request", pr_no_repo_key_json, &ev) == HW_GHAPP_EVT_PR,
	      "pull_request without head.repo key parsed");
	CHECK(ev.pr_number == 89 && ev.is_fork == 1 && ev.head_repo[0] == '\0',
	      "missing head.repo key flagged is_fork=1 without spilling into base.repo");

	const char *pr_bad_sha_json = "{\"action\":\"opened\",\"pull_request\":{\"number\":90,"
	                              "\"head\":{\"ref\":\"bad\",\"sha\":\"not-a-valid-sha\","
	                              "\"repo\":{\"full_name\":\"Fracital/holyWisp\"}}},"
	                              "\"repository\":{\"full_name\":\"Fracital/holyWisp\"},\"installation\":{\"id\":11}}";
	CHECK(hw_ci_ghapp_parse_webhook("pull_request", pr_bad_sha_json, &ev) == HW_GHAPP_EVT_INVALID,
	      "malformed PR sha rejected");

	printf("ok webhook_parse_events\n");
}

static void test_check_run_json_and_redaction(void) {
	hw_ci_ghapp_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.webhook_secret, sizeof(cfg.webhook_secret), "my-top-secret-webhook-1234");

	hw_ci_ghapp_check_run_req req;
	memset(&req, 0, sizeof(req));
	req.head_sha = "74e093149c3f66863ee98716a5795011b881df39";
	req.external_id = "6b2ad059-5c3b";
	req.status = "completed";
	req.conclusion = "success";
	req.details_url = "https://ci.eli.gift/runs/6b2ad059-5c3b";
	req.title = "holywisp-ci passed in 25.0s";
	req.summary = "| step | ms |\n|---|---|\n| lint | 883 |";
	req.text = "leaked my-top-secret-webhook-1234 and ghp_1234567890abcdef1234567890";

	char out[4096];
	CHECK(hw_ci_ghapp_format_check_run_json(&cfg, &req, out, sizeof(out)) > 0, "format_check_run_json succeeded");
	CHECK(strstr(out, "\"conclusion\":\"success\"") != NULL, "check run json has conclusion");
	CHECK(strstr(out, "my-top-secret-webhook-1234") == NULL, "webhook secret redacted from check run text");
	CHECK(strstr(out, "ghp_1234567890abcdef1234567890") == NULL, "ghp token redacted from check run text");

	req.conclusion = "bad\"quote";
	CHECK(hw_ci_ghapp_format_check_run_json(&cfg, &req, out, sizeof(out)) > 0,
	      "format_check_run_json escapes conclusion");
	CHECK(strstr(out, "\"conclusion\":\"bad\\\"quote\"") != NULL, "conclusion quote is JSON-escaped");

	CHECK(hw_ci_ghapp_deploy_status(&cfg, 1, "owner/repo", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "success", "",
	                                "https://ci.eli.gift/runs/1") != 0,
	      "deploy_status rejects empty environment_url instead of no-op 0");
	printf("ok check_run_json_and_redaction\n");
}

#ifdef HW_HAVE_OPENSSL
static void test_rs256_jwt_signing(void) {
	EVP_PKEY *pkey = EVP_RSA_gen(2048);
	CHECK(pkey != NULL, "generated ephemeral RSA key");
	BIO *bio = BIO_new(BIO_s_mem());
	CHECK(bio != NULL && PEM_write_bio_PrivateKey(bio, pkey, NULL, NULL, 0, NULL, NULL) == 1,
	      "serialized private key to PEM");
	char *pem_ptr = NULL;
	long pem_len = BIO_get_mem_data(bio, &pem_ptr);

	char jwt[2048];
	CHECK(hw_ci_ghapp_sign_jwt_pem(555123ULL, pem_ptr, (size_t)pem_len, 1797970000LL, jwt, sizeof(jwt)) == 0,
	      "RS256 JWT signed");
	int dots = 0;
	for (const char *p = jwt; *p; p++) {
		if (*p == '.') dots++;
	}
	CHECK(dots == 2, "JWT has header.payload.signature format");
	BIO_free(bio);
	EVP_PKEY_free(pkey);
	printf("ok rs256_jwt_signing\n");
}
#endif

int main(void) {
	test_manifest_and_setup_html();
	test_config_save_load_0600();
	test_webhook_verify_and_replay();
	test_webhook_parse_events();
	test_check_run_json_and_redaction();
#ifdef HW_HAVE_OPENSSL
	test_rs256_jwt_signing();
#endif
	return 0;
}
