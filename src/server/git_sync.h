/*
 * server/git_sync.h - zero-rate-limit Git repository sync and auto-updater.
 *
 * Uses `git ls-remote --heads` over smart HTTP/SSH to check the 40-character HEAD commit SHA
 * without touching the GitHub REST API, clones/fetches shallow updates via fork/execvp, verifies
 * GitHub HMAC-SHA256 webhooks in constant time, and invokes `hw_bake_run()` when a manifest is
 * configured. Safe to call from any thread.
 */
#ifndef HOLYWISP_SERVER_GIT_SYNC_H
#define HOLYWISP_SERVER_GIT_SYNC_H

#include <stddef.h>
#include <stdint.h>

#define HW_GIT_SHA_LEN 40

typedef struct hw_git_repo_config {
	char url[512];
	char branch[128];         // default "main"
	char local_dir[512];      // local checkout directory
	char manifest_path[512];  // optional; if non-empty, hw_bake_run() is invoked on update
	uint32_t poll_interval_s; // background poll interval in seconds (default 60)
	uint32_t cmd_timeout_s;   // per-git-command timeout in seconds (default 60)
	char webhook_secret[256]; // optional GitHub webhook HMAC-SHA256 secret
	int auto_bake;            // optional; when 1, builds/stages into <bake_out_dir>/current
	char bake_out_dir[512];   // optional; versioned bake output dir (defaults to <local_dir>/.hw-baked)
	char build_cmd[512]; // optional; override build command (defaults to "npm run build" when package.json has build)
	char env_file[512];  // optional; KEY=VALUE file loaded safely into build environment
} hw_git_repo_config;

enum hw_git_sync_result {
	HW_GIT_SYNC_ERR = -1,
	HW_GIT_SYNC_UNCHANGED = 0,
	HW_GIT_SYNC_UPDATED = 1
};

typedef struct hw_git_sync hw_git_sync;
struct hw_nextjs_app;
struct hw_dev_hmr;
struct hw_asset_cache;

// Optional callback invoked after an atomic git sync + bake completes.
typedef void (*hw_git_sync_update_cb)(const char *local_dir, const char *sha, void *ud);

void hw_git_repo_config_defaults(hw_git_repo_config *cfg);

// Strict input validators rejecting leading '-' option injection, control chars, and whitespace.
// Return 1 if valid, 0 if invalid.
int hw_git_validate_url(const char *url);
int hw_git_validate_branch(const char *branch);
int hw_git_validate_path(const char *path);

// Constant-time GitHub webhook HMAC-SHA256 verifier.
// Checks `sig_header` ("sha256=<64hex>") against HMAC-SHA256(secret, body[0..body_len)).
// Returns 1 if valid, 0 otherwise.
int hw_git_verify_webhook(const char *secret, const void *body, size_t body_len, const char *sig_header);

// Fetch the remote HEAD commit SHA for `branch` via `git ls-remote --heads -- <url> refs/heads/<branch>`.
// Writes the 40-char lowercase hex SHA plus NUL into `sha_out`.
// Returns 0 on success, -1 on error (with message in `err`).
int hw_git_ls_remote(const char *url, const char *branch, uint32_t timeout_s, char sha_out[HW_GIT_SHA_LEN + 1],
                     char *err, size_t err_cap);

// Create/destroy a repo sync controller. Returns NULL if config validation fails or on OOM.
hw_git_sync *hw_git_sync_new(const hw_git_repo_config *cfg);
void hw_git_sync_free(hw_git_sync *s);

// Check remote HEAD and clone/fetch + bake if changed (or if `force` is non-zero).
// Thread-safe. Returns HW_GIT_SYNC_UPDATED (1), HW_GIT_SYNC_UNCHANGED (0), or HW_GIT_SYNC_ERR (-1).
int hw_git_sync_check(hw_git_sync *s, int force, char *err, size_t err_cap);

// Verify a GitHub webhook signature against cfg.webhook_secret and run hw_git_sync_check().
// Returns HW_GIT_SYNC_UPDATED (1), HW_GIT_SYNC_UNCHANGED (0), or HW_GIT_SYNC_ERR (-1).
int hw_git_sync_webhook(hw_git_sync *s, const void *body, size_t body_len, const char *sig_header, char *err,
                        size_t err_cap);

// Start/stop the optional background polling thread, or wake it immediately (non-blocking, safe on epoll loop).
int hw_git_sync_start(hw_git_sync *s);
void hw_git_sync_stop(hw_git_sync *s);
void hw_git_sync_trigger(hw_git_sync *s);

// Copy the last synced 40-char commit SHA (or empty string if none) into `sha_out`. Thread-safe.
void hw_git_sync_last_sha(hw_git_sync *s, char sha_out[HW_GIT_SHA_LEN + 1]);

// Attach CI hot-update targets to a git_sync controller. After each successful update
// (pull/clone + optional bake), triggers hw_nextjs_reload() (if non-NULL), broadcasts a
// full-site HMR reload (if `hmr` is non-NULL), and invokes `cb` (if non-NULL). Thread-safe.
void hw_git_sync_attach_hot_update(hw_git_sync *s, struct hw_nextjs_app *nextjs, struct hw_dev_hmr *hmr,
                                   const char *site_name, hw_git_sync_update_cb cb, void *ud);

// Attach an L1 in-memory asset cache to purge (`hw_asset_cache_purge_site`) on every atomic update.
void hw_git_sync_attach_asset_cache(hw_git_sync *s, struct hw_asset_cache *cache);

#endif
