/*
 * server/worktree_watch.h - Lightweight cross-container worktree & deployment monitor.
 *
 * Watches local directories, Proxmox LXC read-only bind-mounts (zero-overhead kernel inotify on
 * Linux with automatic debounce), or remote container paths over multiplexed SSH (ControlMaster
 * fingerprint check + atomic delta sync via rsync/tar over fork/execvp, never a shell).
 *
 * Designed for 0% idle CPU and zero bloat: one poll() thread serves up to HW_WATCH_MAX_TARGETS
 * worktrees across Fracital, Abstract v2, Next.js apps, and edge sites, triggering atomic reloads
 * (hw_nextjs_reload, HMR broadcast, and custom callbacks) on dev edits or prod deployments.
 */
#ifndef HOLYWISP_SERVER_WORKTREE_WATCH_H
#define HOLYWISP_SERVER_WORKTREE_WATCH_H

#include <stddef.h>
#include <stdint.h>

#define HW_WATCH_MAX_TARGETS 64

enum hw_watch_kind {
	HW_WATCH_LOCAL = 0, // Local path or same-host Proxmox LXC bind-mount (Linux inotify / stat fallback)
	HW_WATCH_SSH = 1    // Remote container over multiplexed SSH (ssh://[user@]host/path)
};

typedef struct hw_watch_target_cfg {
	char name[64]; // Logical site/worktree name
	enum hw_watch_kind kind;
	char source[512];     // Local dir (HW_WATCH_LOCAL) or remote path on SSH host (HW_WATCH_SSH)
	char ssh_host[256];   // "[user@]host" for HW_WATCH_SSH
	uint16_t ssh_port;    // Optional SSH port (0 = default 22)
	char local_dest[512]; // Local mirror dir for HW_WATCH_SSH (empty for HW_WATCH_LOCAL)
	uint32_t debounce_ms; // Burst coalesce window for local inotify (default 150 ms)
	uint32_t interval_ms; // Poll interval for SSH or stat fallback (default 3000 ms)
} hw_watch_target_cfg;

typedef void (*hw_watch_change_cb)(const char *name, const char *local_path, uint64_t rev, void *ud);

typedef struct hw_worktree_watch hw_worktree_watch;
struct hw_nextjs_app;
struct hw_dev_hmr;

// Initialize a target config with safe defaults (debounce 150 ms, interval 3000 ms).
void hw_watch_target_cfg_defaults(hw_watch_target_cfg *cfg);

// Parse a concise target specification:
//   - "/mnt/terp/fracital/dist"             -> HW_WATCH_LOCAL
//   - "ssh://terp/srv/fracital/dist"        -> HW_WATCH_SSH (host="terp", source="/srv/fracital/dist")
//   - "ssh://dev@172.16.5.62:22/srv/app"    -> HW_WATCH_SSH (host="dev@172.16.5.62", port=22, source="/srv/app")
// Returns 0 on success, -1 on invalid input (rejects option injection, control chars, traversal).
int hw_watch_parse_spec(const char *spec, hw_watch_target_cfg *out);

// Strict validators (reject leading '-', whitespace, shell metacharacters, control chars).
int hw_watch_validate_host(const char *host);
int hw_watch_validate_path(const char *path);

// Create / destroy a worktree watcher instance.
hw_worktree_watch *hw_worktree_watch_new(void);
void hw_worktree_watch_free(hw_worktree_watch *w);

// Add a watched worktree. Optional `nextjs`, `hmr`, and `cb` are triggered on every debounced change.
// Returns target index (>= 0) on success, -1 on error.
int hw_worktree_watch_add(hw_worktree_watch *w, const hw_watch_target_cfg *cfg, struct hw_nextjs_app *nextjs,
                          struct hw_dev_hmr *hmr, hw_watch_change_cb cb, void *ud);

// Start / stop the single background watcher thread (idempotent).
int hw_worktree_watch_start(hw_worktree_watch *w);
void hw_worktree_watch_stop(hw_worktree_watch *w);

// Return the number of registered targets and the current revision counter for target `idx`.
int hw_worktree_watch_count(const hw_worktree_watch *w);
uint64_t hw_worktree_watch_rev(const hw_worktree_watch *w, int idx);

// Run one synchronous scan cycle across all targets (useful in unit tests or manual `reload` checks).
// Returns number of targets that changed during this scan.
int hw_worktree_watch_poll_once(hw_worktree_watch *w);

#endif
