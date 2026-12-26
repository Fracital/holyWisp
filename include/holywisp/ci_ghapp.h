/*
 * include/holywisp/ci_ghapp.h - GitHub App integration for holywisp ci.
 *
 * Self-contained module providing:
 *   - GitHub App manifest JSON, auto-submit setup HTML, and code conversion
 *   - Persistent 0600 credential storage under ~/.config/holywisp-ci/
 *   - RS256 App JWT signing (optional OpenSSL behind HW_HAVE_OPENSSL)
 *   - Cached per-installation access tokens via runtime-dlopen libcurl
 *   - Constant-time X-Hub-Signature-256 verification with replay-age guard
 *   - Webhook event parsing (ping, push, pull_request, check_run/check_suite rerun)
 *   - Native GitHub Check Run formatting and create/update API calls
 *   - Optional GitHub Deployment status reporting when environment_url is set
 *
 * Thread safety: installation token cache is mutex-protected. All other helpers
 * operate on caller-provided buffers.
 *
 * Repo-level .holywisp-ci.json config (optional "github" object) is parsed by
 * hw_ci_parse_runner_config() in src/mcp/hw_ci.c, not here.
 */
#ifndef HOLYWISP_CI_GHAPP_H
#define HOLYWISP_CI_GHAPP_H

#include <stddef.h>
#include <stdint.h>

#define HW_CI_GHAPP_DEFAULT_NAME       "holywisp-ci"
#define HW_CI_GHAPP_DEFAULT_PUBLIC_URL "https://ci.eli.gift"
#define HW_CI_GHAPP_DEFAULT_MAX_AGE    300
#define HW_CI_GHAPP_TOKEN_REFRESH_SEC  300
#define HW_CI_GHAPP_MIN_SECRET_LEN     16

typedef struct hw_ci_ghapp_cfg {
	int configured;
	uint64_t app_id;
	char app_slug[128];
	char public_url[256];
	char webhook_secret[256];
	char pem_path[512];
	char config_dir[512];
} hw_ci_ghapp_cfg;

typedef enum hw_ci_ghapp_event_kind {
	HW_GHAPP_EVT_IGNORE = 0,
	HW_GHAPP_EVT_PING = 1,
	HW_GHAPP_EVT_PUSH = 2,
	HW_GHAPP_EVT_PR = 3,
	HW_GHAPP_EVT_CHECK_RERUN = 4,
	HW_GHAPP_EVT_INVALID = -400,
} hw_ci_ghapp_event_kind;

typedef struct hw_ci_ghapp_event {
	hw_ci_ghapp_event_kind kind;
	uint64_t installation_id;
	int pr_number;
	int is_fork;
	char repo[256];
	char head_repo[128];
	char branch[128];
	char sha[64];
	char action[64];
	char reason[128];
} hw_ci_ghapp_event;

typedef struct hw_ci_ghapp_check_run_req {
	const char *check_name;      // Defaults to "holywisp-ci" when NULL/empty.
	const char *head_sha;        // 40-char commit SHA.
	const char *external_id;     // holywisp-ci run ID.
	const char *status;          // "queued", "in_progress", or "completed".
	const char *conclusion;      // Required when status == "completed" (e.g. "success").
	const char *details_url;     // e.g. "https://ci.eli.gift/runs/<runId>".
	const char *title;           // Short output title.
	const char *summary;         // Markdown summary (e.g. step-timing table).
	const char *text;            // Optional redacted log tail (markdown).
	const char *environment_url; // Optional; used only for Deployment badge.
} hw_ci_ghapp_check_run_req;

// Initialize cfg with defaults pointing to config_dir (or ~/.config/holywisp-ci).
// Returns 0 on success, -1 on error.
int hw_ci_ghapp_cfg_init(hw_ci_ghapp_cfg *cfg, const char *config_dir);

// Load ghapp.env and verify pem_path under config_dir (or ~/.config/holywisp-ci).
// Sets cfg->configured = 1 when app_id, webhook_secret (>=16 bytes), and pem_path are present.
// Returns 0 if loaded and configured, -1 if missing/incomplete.
int hw_ci_ghapp_cfg_load(hw_ci_ghapp_cfg *cfg, const char *config_dir);

// Persist manifest conversion outputs (app_id, slug, webhook_secret, pem) with mode 0600.
// Returns 0 on success, -1 on error.
int hw_ci_ghapp_save_manifest_result(const char *config_dir, uint64_t app_id, const char *app_slug,
                                     const char *public_url, const char *webhook_secret, const char *pem,
                                     hw_ci_ghapp_cfg *out_cfg);

// Redact webhook_secret and any cached installation tokens inside buf in place.
void hw_ci_ghapp_redact(char *buf, const hw_ci_ghapp_cfg *cfg);

// Format the GitHub App manifest JSON for POST to https://github.com/settings/apps/new.
// Returns bytes written (excluding NUL) or -1 on truncation/error.
int hw_ci_ghapp_manifest_json(const char *app_name, const char *public_url, char *out, size_t cap);

// Format an auto-submitting HTML page that posts the manifest JSON to GitHub.
// Returns bytes written (excluding NUL) or -1 on truncation/error.
int hw_ci_ghapp_setup_html(const char *app_name, const char *public_url, char *out, size_t cap);

// Same as hw_ci_ghapp_setup_html, targeting an organization when org is non-empty and not "personal".
int hw_ci_ghapp_setup_html_org(const char *app_name, const char *public_url, const char *org, char *out, size_t cap);

// Exchange a GitHub App manifest callback code via POST /app-manifests/<code>/conversions
// and persist credentials to config_dir with mode 0600.
// Returns 0 on success, -1 on failure (populates err_buf when provided).
int hw_ci_ghapp_exchange_manifest(const char *code, const char *config_dir, const char *public_url,
                                  hw_ci_ghapp_cfg *out_cfg, char *err_buf, size_t err_cap);

// Sign an RS256 App JWT using an in-memory PEM private key (requires HW_HAVE_OPENSSL).
// Returns 0 on success, -1 if OpenSSL is unavailable or signing fails.
int hw_ci_ghapp_sign_jwt_pem(uint64_t app_id, const char *pem_data, size_t pem_len, long long now_sec, char *out_jwt,
                             size_t out_cap);

// Sign an RS256 App JWT using cfg->pem_path (requires HW_HAVE_OPENSSL).
// Returns 0 on success, -1 if unavailable or signing fails.
int hw_ci_ghapp_sign_jwt(const hw_ci_ghapp_cfg *cfg, long long now_sec, char *out_jwt, size_t out_cap);

// Verify X-Hub-Signature-256 in constant time and reject stale deliveries when
// delivery_ts_sec > 0 and max_age_sec > 0. Fails closed if secret < 16 bytes.
// Returns 1 if valid, 0 if rejected.
int hw_ci_ghapp_verify_webhook(const hw_ci_ghapp_cfg *cfg, const char *sig_header, const void *body, size_t body_len,
                               long long now_sec, long long delivery_ts_sec, long long max_age_sec);

// Parse a GitHub App webhook payload into out.
// Returns out->kind (non-negative event enum, or HW_GHAPP_EVT_INVALID on malformed JSON).
int hw_ci_ghapp_parse_webhook(const char *event, const char *body, hw_ci_ghapp_event *out);

// Return 1 if runtime libcurl.so.4 is available for GitHub API requests, 0 otherwise.
int hw_ci_ghapp_curl_ready(void);

// Fetch (or reuse cached) installation access token for installation_id.
// Returns 0 on success, -1 on failure.
int hw_ci_ghapp_get_install_token(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, long long now_sec,
                                  char *out_token, size_t out_cap);

// Clear the in-memory installation token cache (used by tests and shutdown).
void hw_ci_ghapp_clear_token_cache(void);

// Format the JSON body for POST/PATCH /repos/{owner}/{repo}/check-runs.
// Redacts webhook_secret if cfg is non-NULL. Returns bytes written or -1 on error.
int hw_ci_ghapp_format_check_run_json(const hw_ci_ghapp_cfg *cfg, const hw_ci_ghapp_check_run_req *req, char *out,
                                      size_t cap);

// Create a GitHub Check Run on repo ("owner/name"). Writes the created check_run id
// to out_check_run_id when non-NULL. Returns 0 on success, -1 on failure.
int hw_ci_ghapp_check_run_create(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                                 const hw_ci_ghapp_check_run_req *req, uint64_t *out_check_run_id);

// Update an existing GitHub Check Run by check_run_id. Returns 0 on success, -1 on failure.
int hw_ci_ghapp_check_run_update(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                                 uint64_t check_run_id, const hw_ci_ghapp_check_run_req *req);

// Report a GitHub Deployment + DeploymentStatus when environment_url is non-empty.
// Returns 0 on success (or no-op when environment_url is empty), -1 on API failure.
int hw_ci_ghapp_deploy_status(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                              const char *head_sha, const char *state, const char *environment_url,
                              const char *log_url);

#endif
