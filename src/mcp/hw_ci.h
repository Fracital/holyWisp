/*
 * src/mcp/hw_ci.h - Native C11 compartmentalized CI engine and API-only HTTP server.
 *
 * Zero Node.js dependency. Handles:
 *   holywisp ci <serve|status|repos|targets|runs|latest|watch|logs|trigger|release|cancel|hooks>
 *
 * Security boundaries:
 *   - HMAC-SHA256 webhook verification (constant-time, fail-closed when secret < 16 bytes)
 *   - Constant-time Bearer token auth on POST /api/trigger and POST /api/cancel/:id
 *   - Strict pinned-repo allowlist + untrusted fork PR rejection (403)
 *   - Scrubbed envp passed to execve (zero tokens/secrets leaked to builds)
 *   - bubblewrap (bwrap) sandboxing when permitted by the kernel, masking ~/.ssh,
 *     ~/.config/gh, ~/.config/holywisp-ci, and ~/.gnupg with tmpfs
 *   - Ephemeral detached git worktrees under /tmp/holywisp-ci/work/<runId>
 */
#ifndef HW_MCP_CI_H
#define HW_MCP_CI_H

#include "holywisp/ci_bench.h"
#include "holywisp/ci_ghapp.h"

#include <stddef.h>
#include <stdint.h>

#define HW_CI_DEFAULT_HOST       "172.16.5.217"
#define HW_CI_DEFAULT_PORT       8790
#define HW_CI_DEFAULT_PUBLIC_URL "https://ci.eli.gift"
#define HW_CI_DEFAULT_RUNS_DIR   "/var/tmp/holywisp-ci/runs"
#define HW_CI_DEFAULT_CACHE_DIR  "/var/tmp/holywisp-ci/cache"
#define HW_CI_DEFAULT_TMP_ROOT   "/tmp/holywisp-ci"
#define HW_CI_DEFAULT_WORK_DIR   HW_CI_DEFAULT_TMP_ROOT "/work"
#define HW_CI_DEFAULT_OUT_DIR    HW_CI_DEFAULT_TMP_ROOT "/out"
#define HW_CI_DEFAULT_WINE_DIR   HW_CI_DEFAULT_TMP_ROOT "/wine"
#define HW_CI_DEFAULT_UI_DIR     "/home/dev/src/holyWisp/tools/ci-astro/dist"
#define HW_CI_MAX_CONCURRENCY    3

typedef struct hw_ci_repo {
	const char *full_name;
	const char *slug;
	const char *repo_path;
	const char *default_branch;
	const char *default_steps; // comma-separated
	int auto_ship;
} hw_ci_repo;

// Constant-time string comparison. Returns 1 if non-empty and identical, 0 otherwise.
int hw_ci_ct_equal(const char *a, const char *b);

// Constant-time GitHub X-Hub-Signature-256 verification using hw_hmac_sha256.
// Fails closed if secret is NULL or shorter than 16 bytes.
int hw_ci_verify_signature(const char *secret, const void *body, size_t body_len, const char *sig_header);

// Look up a pinned repository by full_name ("Fracital/holyWisp") or slug ("holywisp").
const hw_ci_repo *hw_ci_find_repo(const char *name_or_slug);

// Resolve a pinned repository's local directory path into out (falling back to $HOME/src/... when absent).
const char *hw_ci_resolve_repo_path(const hw_ci_repo *r, char *out, size_t cap);

// Render JSON describing live cross-platform build capabilities (linux-x64, linux-arm64,
// windows-x64, windows-arm64, macos-x64, macos-arm64, ios-arm64, android-arm64, android-x64,
// wine, mingw, bwrap, macos dmg, xnu-metal, holywisp-armd).
int hw_ci_targets_json(char *out, size_t cap);

// Render JSON listing all pinned repositories.
int hw_ci_repos_json(char *out, size_t cap);

// Render JSON for health/status.
int hw_ci_status_json(const char *public_url, int bwrap_ok, int webhook_ok, int api_auth_ok, int active, int queued,
                      char *out, size_t cap);

// Validate a GitHub webhook JSON body for an event ("ping", "push", "pull_request").
// Returns: 0 = ignore, 1 = pong, 2 = run (populates out_repo/out_branch/out_sha/out_event),
// -403 = rejected (unknown repo or untrusted fork PR), -400 = malformed.
int hw_ci_evaluate_webhook(const char *event, const char *body, char *out_repo, size_t repo_cap, char *out_branch,
                           size_t branch_cap, char *out_sha, size_t sha_cap, char *out_reason, size_t reason_cap);

// Redact known secrets and GitHub token prefixes (ghp_/gho_/ghu_/ghs_/ghr_/github_pat_) in place.
void hw_ci_redact_secrets(char *buf, const char *secret1, const char *secret2);

// Extract a JSON string value for key from a flat/nested object. Returns 1 on hit.
int hw_ci_json_get_str(const char *json, const char *key, char *out, size_t cap);

#define HW_CI_MAX_STEP_CMDS 16

typedef struct hw_ci_runner_cfg {
	char prefer[16];          // "bench" (default) or "devbox"
	char fallback[16];        // "devbox" (default) or "none"
	int max_jobs;             // default 8
	int memory_high_mb;       // default 5120
	int memory_max_mb;        // default 7168
	int fallback_on_oom;      // default 1
	int approval_required;    // 1 if destructive/apply steps require HW_CI_APPROVAL_TOKEN
	char release_tag[64];     // default release tag ("latest" when unset)
	char pm_package_dir[256]; // optional package directory for pm:publish
	int credential_count;
	char credentials[8][32]; // required credential names (gh_token, signing_cert, aws, approval)
	int required_tool_count;
	char required_tools[8][32];
	int asset_bind_count;
	char asset_binds[8][128];
	// Optional "commands" object from .holywisp-ci.json: step name -> direct command (no npm/npx).
	int cmd_count;
	char cmd_keys[HW_CI_MAX_STEP_CMDS][32];
	char cmd_vals[HW_CI_MAX_STEP_CMDS][512];
	// Optional "github" object from .holywisp-ci.json (parsed by hw_ci_parse_runner_config).
	char gh_check_name[64];
	char gh_env_url[256];
	int gh_required_context_count;
	char gh_required_contexts[8][64];
} hw_ci_runner_cfg;

// Constant-time approval token check. Fails closed if expected token is empty or < 16 bytes.
int hw_ci_check_approval(const char *expected_token, const char *provided_token);

// Compute SHA256SUMS in-process using hw_sha256() for regular files in assets_dir.
// Writes <assets_dir>/SHA256SUMS and copies its path to out_sums_path. Returns file count or -1.
int hw_ci_compute_sha256sums(const char *assets_dir, char *out_sums_path, size_t out_cap);

// Create or update a GitHub Release via pure C11 dlopen(libcurl.so.4) and upload assets
// (including SHA256SUMS). Uses gh_token, HW_CI_GH_TOKEN, or `gh auth token` fallback.
int hw_ci_release_github(const char *repo_full, const char *tag, const char *target_sha, const char *title,
                         const char *notes, const char *assets_dir, int prerelease, int dry_run, const char *gh_token,
                         char *err_buf, size_t err_cap);

// Populate runner config defaults and parse optional "github", "runner", and "commands" objects
// from .holywisp-ci.json content.
void hw_ci_parse_runner_config(const char *json, hw_ci_runner_cfg *out);

// Return the configured command string for `step` from .holywisp-ci.json "commands", or NULL if absent.
const char *hw_ci_runner_cfg_get_cmd(const hw_ci_runner_cfg *cfg, const char *step);

// Return 1 when a compile/link log contains a missing object-file error matching
// "cannot open <path>.o...: No such file or directory" on a single line.
int hw_ci_is_transient_obj_race(const char *log_buf);

// ---- Shared in-process CI engine API (used by src/apps/ci.c and `holywisp ci serve`) -----------

typedef void (*hw_ci_event_cb)(const char *event_name, const char *json_data, void *ud);

// Start or retain the shared CI engine (secrets, GitHub App config, worker pool, orphan reconcile).
// Empty/NULL ui_dir or runs_dir falls back to HW_CI_UI_DIR/HW_CI_RUNS_DIR env vars and defaults.
int hw_ci_engine_start(int concurrency, const char *ui_dir, const char *runs_dir);

// Release one engine reference; drains in-flight runs and joins worker threads when the last reference drops.
void hw_ci_engine_stop(void);

// Mark the CI engine as draining so new triggers/webhooks are rejected with 503 and
// workers stop picking up queued runs while any in-flight run finishes cleanly.
void hw_ci_engine_begin_drain(void);

// Returns 1 when the CI engine is draining or stopping, 0 otherwise.
int hw_ci_engine_is_draining(void);

// Reload secrets and GitHub App credentials in place (SIGHUP / app on_reload).
int hw_ci_engine_reload(void);

// Subscribe/unsubscribe a callback to live CI events (run_queued, run_started, run_finished, etc.).
int hw_ci_engine_add_listener(hw_ci_event_cb cb, void *ud);
void hw_ci_engine_remove_listener(int listener_id);

const char *hw_ci_engine_ui_dir(void);
const char *hw_ci_engine_runs_dir(void);

// Returns 1 if a valid API Bearer token (>= 16 bytes) is configured, 0 otherwise.
int hw_ci_engine_has_api_auth(void);

// Returns 1 if GitHub OAuth client_id + client_secret are configured, 0 otherwise.
int hw_ci_engine_has_gh_oauth(void);

// Constant-time check of an HTTP Authorization header ("Bearer <token>") or raw token.
// Returns 1 if api_token is configured (>= 16 bytes) and matches, 0 otherwise.
int hw_ci_engine_check_bearer(const char *auth_hdr_or_token);

// Sign a session cookie value "<login>.<exp>.<hmac-sha256-hex>" using the engine API token key.
// Returns 0 on success, -1 on error (e.g. unconfigured secret or invalid login).
int hw_ci_engine_sign_session_cookie(const char *login, int64_t exp_unix, char *out_val, size_t out_cap);

// Verify an HTTP Cookie header for a valid, non-expired hw_ci_session cookie.
// Returns 1 if valid (and writes login into out_login when non-NULL), 0 otherwise.
int hw_ci_engine_check_cookie(const char *cookie_hdr, char *out_login, size_t login_cap);

// Returns 1 if either Bearer auth or a valid hw_ci_session cookie authenticates the request.
int hw_ci_engine_check_auth(const char *auth_hdr, const char *cookie_hdr);

// Handle GitHub OAuth web login and session endpoints:
//   GET  /api/auth/me
//   GET  /github/login
//   GET  /github/callback
//   POST /api/auth/logout
//   GET  /github/logout
// Returns 1 if handled, 0 if not an OAuth route, -1 on internal error.
// Caller must free(*out_body) when non-NULL.
int hw_ci_engine_handle_oauth(const char *method, const char *path, const char *query, const char *cookie_hdr,
                              const char *auth_hdr, int *out_status, char *out_ct, size_t ct_cap, char *out_location,
                              size_t loc_cap, char out_cookies[3][512], int *out_cookie_count, char **out_body,
                              size_t *out_body_len);

// Cancel a queued or running CI run by ID (sends SIGTERM to active child process groups).
// Returns: 1 = cancelled, 2 = already terminal (409), 0 = not found (404), -1 = invalid id.
int hw_ci_engine_cancel(const char *run_id);

// Build a heap-allocated snapshot JSON matching the /api/events snapshot payload. Caller frees *out_json.
int hw_ci_engine_snapshot_json(char **out_json, size_t *out_len);

// Dispatch a CI HTTP API, webhook, GitHub App, or /runs/<id> validation request.
// Returns:
//   1 = response ready (*out_status, out_ct, optional out_location, *out_body/*out_body_len)
//   2 = valid /runs/<id> page request (caller serves <ui_dir>/runs/index.html)
//   0 = not a dynamic CI route (pass through to static files)
//  -1 = internal error
// Caller must free(*out_body) when non-NULL.
int hw_ci_engine_handle_http(const char *method, const char *path, const char *query, const char *auth_hdr,
                             const char *gh_sig_hdr, const char *gh_event_hdr, const uint8_t *body, size_t body_len,
                             int *out_status, char *out_ct, size_t ct_cap, char *out_location, size_t loc_cap,
                             char **out_body, size_t *out_body_len);

// Extended variant that also accepts Cookie header for GitHub OAuth session auth.
int hw_ci_engine_handle_http_ex(const char *method, const char *path, const char *query, const char *auth_hdr,
                                const char *cookie_hdr, const char *gh_sig_hdr, const char *gh_event_hdr,
                                const uint8_t *body, size_t body_len, int *out_status, char *out_ct, size_t ct_cap,
                                char *out_location, size_t loc_cap, char **out_body, size_t *out_body_len);

// Resolve bounded build/test job parallelism.
// Precedence: CTEST_PARALLEL_LEVEL > HOLYWISP_BUILD_JOBS > min(nproc, 8), clamped to [1, 16].
int hw_ci_resolve_jobs(void);

// Resolve bounded LTO worker parallelism (matches hw_ci_resolve_jobs, clamped to [1, 16]).
int hw_ci_resolve_lto_jobs(void);

// Resolve stale work-directory TTL in seconds from HW_CI_WORK_TTL_MIN (default 30 minutes).
unsigned long hw_ci_work_ttl_sec(void);

// Resolve maximum completed work directories retained under work_dir from HW_CI_WORK_MAX_KEEP
// (default 4; 0 deletes completed work directories immediately after a run finishes).
size_t hw_ci_work_max_keep(void);

// Prune directories directly under `work_dir` whose mtime is older than `ttl_sec`,
// skipping entries listed in `live_names` or referenced by any live process.
// Returns the number of removed directories.
size_t hw_ci_prune_stale_work_dirs(const char *work_dir, const char *const *live_names, size_t n_live,
                                   unsigned long ttl_sec);

// Prune completed directories directly under `work_dir` that exceed `ttl_sec` OR push the
// retained completed count above `max_keep` (newest-first LRU). Never removes entries in
// `live_names`, directories with a live lease, directories referenced by a live process,
// or git worktrees with uncommitted/unpushed work. Returns the number of removed directories.
size_t hw_ci_prune_work_dirs(const char *work_dir, const char *const *live_names, size_t n_live, unsigned long ttl_sec,
                             size_t max_keep);

// Prune stale work directories under `work_dir`, then verify free space >= `min_mb` on
// `work_dir` and on the disk-backed cache paths (`cache_dir` and distinct-fs `ccache_dir`).
// Returns 0 on success, -1 on insufficient space (populating `err_buf`).
int hw_ci_preflight_disk_space(const char *work_dir, const char *cache_dir, const char *ccache_dir,
                               const char *const *live_names, size_t n_live, unsigned long min_mb,
                               unsigned long ttl_sec, size_t *out_pruned, char *err_buf, size_t err_cap);

// Create a per-run XDG_RUNTIME_DIR under `work_dir` with mode 0700 for Wine steps.
// Fails closed and writes an explicit error message to `err_buf` if creation or chmod fails.
int hw_ci_prepare_wine_runtime_dir(const char *work_dir, const char *run_id, char *out_dir, size_t out_cap,
                                   char *err_buf, size_t err_cap);

// Create or refresh a live-process lease file inside `dir` and refresh `dir`'s mtime.
int hw_ci_touch_dir_lease(const char *dir, const char *run_id);

// Remove this process's lease file for `run_id` inside `dir` and refresh `dir`'s mtime.
void hw_ci_release_dir_lease(const char *dir, const char *run_id);

// Main CLI dispatch hook called from src/server/main.c BEFORE hw_hnpm_dispatch.
// Returns >= 0 (process exit code) when handled, or -1 for bare `holywisp ci` (npm ci).
int hw_ci_dispatch(int argc, char **argv);

#endif
