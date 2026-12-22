/*
 * src/mcp/hw_ci.h - Native C11 compartmentalized CI engine and API-only HTTP server.
 *
 * Zero Node.js dependency. Handles:
 *   holywisp ci <serve|status|repos|targets|runs|logs|run|trigger|cancel|hooks>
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

#include <stddef.h>
#include <stdint.h>

#define HW_CI_DEFAULT_HOST       "172.16.5.217"
#define HW_CI_DEFAULT_PORT       8790
#define HW_CI_DEFAULT_PUBLIC_URL "https://ci.eli.gift"
#define HW_CI_DEFAULT_RUNS_DIR   "/var/tmp/holywisp-ci/runs"
#define HW_CI_DEFAULT_CACHE_DIR  "/var/tmp/holywisp-ci/cache"
#define HW_CI_DEFAULT_WORK_DIR   "/tmp/holywisp-ci/work"
#define HW_CI_DEFAULT_UI_DIR     "/home/dev/src/holyWisp/tools/ci-astro/dist"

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

// Render JSON describing live cross-platform build capabilities (linux-x64, windows-x64,
// linux-arm64, macos-x64, macos-arm64, wine, mingw, bwrap, macos dmg, xnu-metal).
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

typedef struct hw_ci_runner_cfg {
	char prefer[16];     // "bench" (default) or "devbox"
	char fallback[16];   // "devbox" (default) or "none"
	int max_jobs;        // default 8
	int memory_high_mb;  // default 5120
	int memory_max_mb;   // default 7168
	int fallback_on_oom; // default 1
	int required_tool_count;
	char required_tools[8][32];
	int asset_bind_count;
	char asset_binds[8][128];
} hw_ci_runner_cfg;

typedef enum hw_ci_bench_state {
	HW_BENCH_DOWN = 0,
	HW_BENCH_BUSY = 1,
	HW_BENCH_OK = 2,
} hw_ci_bench_state;

typedef struct hw_ci_bench_info {
	hw_ci_bench_state state;
	double load1;
	double mem_avail_gib;
	long disk_free_gib;
	long long checked_at;
} hw_ci_bench_info;

// Populate runner config defaults and parse optional "runner" object from .holywisp-ci.json content.
void hw_ci_parse_runner_config(const char *json, hw_ci_runner_cfg *out);

// Main CLI dispatch hook called from src/server/main.c BEFORE hw_hnpm_dispatch.
// Returns >= 0 (process exit code) when handled, or -1 for bare `holywisp ci` (npm ci).
int hw_ci_dispatch(int argc, char **argv);

#endif
