/*
 * include/holywisp/env.h - Lightweight shared-kernel development environment runtime for holyWisp.
 *
 * Manages persistent Linux (bubblewrap + fuse-overlayfs on a shared Debian 13 trixie rootfs)
 * and Windows/macOS (vibeOS HTTP session service) development environments with per-env
 * private IP allocation, one-command SSH access, .int.eli.gift + vibeOS URLs, per-device
 * trust bindings, differential upper-layer snapshots, and host-bench-first capacity routing.
 *
 * Pure C11, zero JS/TS, no third-party library dependencies.
 */
#ifndef HOLYWISP_ENV_H
#define HOLYWISP_ENV_H

#include "holywisp/buf.h"
#include "holywisp/ci_bench.h"

#include <stddef.h>
#include <stdint.h>

#define HW_ENV_ID_MAX                64
#define HW_ENV_USER_MAX              64
#define HW_ENV_DEVICE_MAX            64
#define HW_ENV_OS_MAX                16
#define HW_ENV_ARCH_MAX              24
#define HW_ENV_IP_MAX                64
#define HW_ENV_URL_MAX               256
#define HW_ENV_PATH_MAX              512
#define HW_ENV_HOST_MAX              64
#define HW_ENV_SLOT_MIN              2
#define HW_ENV_SLOT_MAX              254
#define HW_ENV_SSH_PORT_0            22100
#define HW_ENV_DEV_PORT_0            23100
#define HW_ENV_MAX_RECORDS           128
#define HW_ENV_MAX_NODES             16
#define HW_ENV_MAX_ARGV              192
#define HW_ENV_MAX_SNAPSHOT          128
#define HW_ENV_REPO_MAX              64
#define HW_ENV_TOOLCHAIN_MAX         64
#define HW_ENV_DEFAULT_VIBE_SESS_URL "http://127.0.0.1:8798"

// Wisp v2 extension and stream identifiers reserved for multi-host env pooling (docs/extensions.md).
#define HW_EXT_ENV_POOL              0xE7
#define HW_STREAM_ENV                0x05
#define HW_ENV_CAP_NATIVE_OVERLAY    (1u << 0)
#define HW_ENV_CAP_CAS_SHA256        (1u << 1)
#define HW_ENV_CAP_ACTION_CACHE      (1u << 2)
#define HW_ENV_CAP_GIT_DELTA         (1u << 3)
#define HW_ENV_HEARTBEAT_INTERVAL_MS 250
#define HW_ENV_SUSPECT_TIMEOUT_MS    750
#define HW_ENV_DEAD_TIMEOUT_MS       2000
#define HW_ENV_THERMAL_SHED_MC       85000
#define HW_ENV_MIN_MEM_AVAIL_MIB     2048

// TLV opcodes carried inside HW_STREAM_ENV (0x05) frames.
#define HW_ENV_OP_AUTH               0x00
#define HW_ENV_OP_HEARTBEAT          0x01
#define HW_ENV_OP_LEASE              0x02
#define HW_ENV_OP_EXEC               0x03
#define HW_ENV_OP_HAVE_COMMIT        0x04
#define HW_ENV_OP_CAS_HAVE           0x10
#define HW_ENV_OP_CAS_PUT            0x11
#define HW_ENV_OP_OUTPUT             0x12

typedef enum hw_env_node_role {
	HW_ENV_ROLE_COORDINATOR = 0,
	HW_ENV_ROLE_BUILDER = 1,
	HW_ENV_ROLE_EDGE = 2,
	HW_ENV_ROLE_LAPTOP = 3,
} hw_env_node_role;

typedef enum hw_env_node_state {
	HW_ENV_NODE_OK = 0,
	HW_ENV_NODE_SUSPECT = 1,
	HW_ENV_NODE_DEAD = 2,
} hw_env_node_state;

typedef struct hw_env_node {
	char node_id[HW_ENV_HOST_MAX];
	char addr[HW_ENV_IP_MAX];
	hw_env_node_role role;
	hw_env_node_state state;
	int nproc;
	double load1;
	double psi_cpu_avg10;
	double psi_mem_avg10;
	uint64_t mem_avail_mib;
	uint64_t disk_free_gib;
	int temp_mc;      // millidegrees Celsius, or -1 if unavailable on host
	int on_ac;        // 1 on AC power / desktop / server, 0 on battery
	int authed;       // 1 after passing 0x02 or HMAC-SHA256 0x00 AUTH
	uint32_t caps;    // HW_ENV_CAP_* bitmask
	int64_t last_seen_ms;
	uint64_t active_epoch;
	uint8_t toolchain_hash[32];
} hw_env_node;

typedef struct hw_env_action_key {
	uint8_t tree_hash[32];
	uint8_t untracked_hash[32];
	uint8_t toolchain_hash[32];
	uint8_t envp_hash[32];
	uint8_t cmd_hash[32];
} hw_env_action_key;

typedef struct hw_env_action_entry {
	hw_env_action_key key;
	int exit_code;
	int64_t created_at;
	uint64_t duration_ms;
} hw_env_action_entry;

typedef struct hw_env_pool {
	hw_env_node nodes[HW_ENV_MAX_NODES];
	size_t node_count;
	uint32_t boot_gen;     // persisted atomically in <state>/pool.epoch
	uint32_t next_seq;     // monotonic sequence within boot_gen
	char state_dir[HW_ENV_PATH_MAX];
	uint8_t auth_key[32];
	size_t auth_key_len;
	hw_env_action_entry cache[64];
	size_t cache_count;
} hw_env_pool;

typedef void (*hw_env_stream_cb)(int is_stderr, const uint8_t *data, size_t len, void *ctx);

typedef enum hw_env_os {
	HW_ENV_OS_LINUX = 0,
	HW_ENV_OS_WINDOWS = 1,
	HW_ENV_OS_MACOS = 2,
} hw_env_os;

typedef enum hw_env_work_kind {
	HW_ENV_WORK_INTERACTIVE = 0,
	HW_ENV_WORK_COMPILE = 1,
	HW_ENV_WORK_TEST = 2,
} hw_env_work_kind;

typedef struct hw_env_record {
	char id[HW_ENV_ID_MAX];
	char owner[HW_ENV_USER_MAX];          // e.g. "vida"
	char device[HW_ENV_DEVICE_MAX];       // e.g. "devbox", "desktop", "phone", "laptop", "mac"
	char os[HW_ENV_OS_MAX];               // "linux", "windows", "macos"
	char arch[HW_ENV_ARCH_MAX];           // e.g. "x86_64", "arm64", "x86"
	char preset[64];                      // optional vibeOS preset (e.g. "winxp", "macos-studio")
	char host[HW_ENV_HOST_MAX];           // hosting node ("host-bench", "laptop", "frvr", "devbox")
	char node_id[HW_ENV_HOST_MAX];        // pool node identifier owning this lease
	uint64_t lease_epoch;                 // (boot_gen << 32) | seq fence token
	int slot;                             // deterministic slot [2..254]
	char private_ip[HW_ENV_IP_MAX];       // e.g. "127.0.10.<slot>"
	uint16_t ssh_port;                    // 22100 + slot
	uint16_t dev_port;                    // 23100 + slot
	char int_url[HW_ENV_URL_MAX];         // https://<id>.env.int.eli.gift/
	char vibeos_url[HW_ENV_URL_MAX];      // https://vibeos.fracit.al/env/<id>
	char rootfs_dir[HW_ENV_PATH_MAX];     // shared read-only Debian 13 rootfs
	char upper_dir[HW_ENV_PATH_MAX];      // per-env writable overlay upper dir
	char work_dir[HW_ENV_PATH_MAX];       // per-env overlay work dir
	char merged_dir[HW_ENV_PATH_MAX];     // per-env fuse-overlayfs merged mount
	char snapshots_dir[HW_ENV_PATH_MAX];  // differential upper-layer snapshots
	char remote_session_id[128];          // vibeOS session ID for windows/macos envs
	char repo[HW_ENV_REPO_MAX];           // pinned repo slug (e.g. "holyWisp", "vibeos")
	char repo_path[HW_ENV_PATH_MAX];      // host checkout path (e.g. "/home/dev/src/holyWisp")
	char toolchain[HW_ENV_TOOLCHAIN_MAX]; // e.g. "c11,zig", "rust,node", "ansible"
	char vibe_sess_url[HW_ENV_URL_MAX];   // http://127.0.0.1:8798 (vibe-sess endpoint)
	char agy_host_url[HW_ENV_URL_MAX];    // optional agyHost dev/control hook URL
	char state[32];                       // "created", "running", "stopped", "destroyed"
	int dev_pid;                          // running dev server PGID/PID (0 if stopped)
	int ssh_pid;                          // running per-env sshd PID (0 if stopped)
	int isolated_net;                     // 1 to pass --unshare-net in bwrap
	int64_t created_at;
	int64_t updated_at;
} hw_env_record;

typedef struct hw_env_create_req {
	const char *id;         // optional; generated if NULL/empty
	const char *owner;      // default "vida"
	const char *device;     // default "devbox"
	const char *os;         // "linux" (default), "windows", "macos"
	const char *arch;       // "x86_64" (default for linux), "arm64", "x86", etc.
	const char *preset;     // optional vibeOS preset
	const char *rootfs_dir; // optional override for shared Debian 13 rootfs
	const char *repo;       // optional pinned repo slug (auto-applies profile)
	const char *repo_path;  // optional explicit host checkout path
	const char *toolchain;  // optional toolchain override
	int isolated_net;       // 0 or 1
} hw_env_create_req;

typedef struct hw_env_profile {
	const char *slug;         // canonical slug (e.g. "holyWisp", "vibeos", "infra")
	const char *alias;        // optional lowercase/alt alias or NULL
	const char *rel_src_dir;  // directory under ~/src (e.g. "holyWisp", "Fracital")
	const char *toolchain;    // comma-separated toolchains ("c11,zig", "rust,node", etc.)
	const char *default_os;   // "linux", "windows", "macos"
	const char *default_arch; // "x86_64", "arm64", "x86"
	const char *dev_cmd;      // lightweight dev server command hint
	int uses_vibe_sess;       // 1 if profile binds vibe-sess (127.0.0.1:8798)
	int uses_agy_host;        // 1 if profile binds agyHost hooks
} hw_env_profile;

typedef struct hw_env_exec_result {
	int exit_code;
	char runner_host[HW_ENV_HOST_MAX]; // "devbox", "host-bench", "laptop", "frvr", "vibeos"
	char route_reason[128];
	long duration_ms;
	int truncated;
} hw_env_exec_result;

typedef struct hw_env_capacity_decision {
	char target_host[HW_ENV_HOST_MAX]; // "host-bench" or "devbox"
	hw_ci_bench_state bench_state;
	double bench_load1;
	double bench_mem_avail_gib;
	double bench_disk_free_gib;
	int devbox_saturated;
	int deferred;
	char reason[160];
} hw_env_capacity_decision;

// ---- Project profiles (src/env/env_profile.c) -------------------------------------------------

// Case-insensitive lookup across all 15 pinned-tab repo profiles. Returns NULL if unknown.
const hw_env_profile *hw_env_profile_find(const char *slug);

// Return the static table of all pinned-tab repo profiles.
const hw_env_profile *hw_env_profile_all(size_t *count_out);

// Resolve a profile's host checkout path (under $HOME/src or /home/dev/src).
int hw_env_profile_resolve_path(const hw_env_profile *prof, char *out, size_t cap);

// ---- Registry (src/env/env_registry.c) --------------------------------------------------------

// Resolve state root dir (HOLYWISP_ENV_STATE_DIR or ~/.local/share/holywisp/envs).
void hw_env_state_dir(char *out, size_t cap);

// Resolve shared read-only Debian 13 rootfs dir (HOLYWISP_ENV_ROOTFS_DIR or <state>/rootfs/debian13-trixie).
void hw_env_default_rootfs_dir(char *out, size_t cap);

// Validate an env id, owner, device, os, or arch token (safe ASCII subset, no path traversal).
int hw_env_valid_ident(const char *s, size_t max_len);
int hw_env_parse_os(const char *os, hw_env_os *out);

// Create, save, load, list, and delete persistent env records.
int hw_env_registry_create(const hw_env_create_req *req, hw_env_record *out, char *err, size_t err_cap);
int hw_env_registry_save(const hw_env_record *rec, char *err, size_t err_cap);
int hw_env_registry_load(const char *id, hw_env_record *out, char *err, size_t err_cap);
int hw_env_registry_list(hw_env_record *out, size_t max_out, size_t *count_out);
int hw_env_registry_delete(const char *id, char *err, size_t err_cap);
void hw_env_record_to_json(const hw_env_record *rec, hw_buf *out);

// ---- Network & URL allocation (src/env/env_net.c) ---------------------------------------------

// Deterministic private IP, ports, and URLs for a slot in [HW_ENV_SLOT_MIN..HW_ENV_SLOT_MAX].
int hw_env_net_assign_slot(int slot, hw_env_record *rec);

// Returns 1 if `ip` is reserved by a Proxmox guest on vmbr1 (172.16.5.0/24), 0 otherwise.
int hw_env_net_is_fleet_guest_ip(const char *ip);

// Format the .int.eli.gift and vibeOS URLs for an env id.
int hw_env_net_format_urls(const char *id, char *int_url, size_t int_cap, char *vibeos_url, size_t vibeos_cap);

// ---- Overlay & differential snapshots (src/env/env_overlay.c) ---------------------------------

// Prepare per-env upper/work/merged/snapshots directories.
int hw_env_overlay_prepare_dirs(const hw_env_record *rec, char *err, size_t err_cap);

// Build argv for fuse-overlayfs (does not exec; useful for testing and running).
// Caller provides `opt_buf` (>= 1024 bytes) for the `-o lowerdir=...,upperdir=...,workdir=...` string.
int hw_env_overlay_build_mount_argv(const hw_env_record *rec, char *opt_buf, size_t opt_cap, const char *argv_out[16]);

// Mount/unmount per-env fuse-overlayfs. Mount is a no-op if already mounted or rootfs missing.
int hw_env_overlay_mount(const hw_env_record *rec, char *err, size_t err_cap);
int hw_env_overlay_unmount(const hw_env_record *rec, char *err, size_t err_cap);

// Create a differential snapshot of upper_dir only (tar --zstd) under snapshots_dir/<snap_name>.tar.zst.
int hw_env_overlay_snapshot_create(const hw_env_record *rec, const char *snap_name, char *snap_path_out,
                                   size_t snap_path_cap, uint64_t *bytes_out, char *err, size_t err_cap);

// Restore a differential snapshot into upper_dir.
int hw_env_overlay_snapshot_restore(const hw_env_record *rec, const char *snap_name, char *err, size_t err_cap);

// Write a portable env-manifest.json (repo, branch, commit, toolchain, ports, URLs).
int hw_env_overlay_write_manifest(const hw_env_record *rec, const char *manifest_path, char *err, size_t err_cap);

// Export a portable cross-host bundle (env-manifest.json + upper/) as a .tar.zst archive.
int hw_env_export_bundle(const hw_env_record *rec, const char *out_tar_zst, uint64_t *bytes_out, char *err,
                         size_t err_cap);

// Import a portable cross-host .tar.zst bundle into a new or specified env ID.
int hw_env_import_bundle(const char *in_tar_zst, const char *override_id, hw_env_record *out, char *err,
                         size_t err_cap);

// ---- Bubblewrap sandbox (src/env/env_sandbox.c) -----------------------------------------------

// Build hardened bubblewrap argv for running `cmd` inside `rec`.
// Enforces --unshare-user --unshare-pid --unshare-ipc --unshare-uts --die-with-parent
// --new-session --disable-userns --cap-drop ALL, read-only rootfs/overlay binding, and
// holywisp + holywisp-mcp tool availability.
int hw_env_sandbox_build_argv(const hw_env_record *rec, const char *cmd, char *str_pool, size_t pool_cap,
                              const char *argv_out[HW_ENV_MAX_ARGV]);

// Execute `cmd` inside `rec`'s bwrap sandbox with scrubbed envp, capturing stdout+stderr into `out`.
int hw_env_sandbox_exec(const hw_env_record *rec, const char *cmd, int timeout_ms, hw_buf *out, hw_env_exec_result *res,
                        char *err, size_t err_cap);

// Emit a structured local build/test failure event to /home/dev/.local/bin/ci-firehose (no-op if absent).
void hw_env_firehose_emit_failure(const hw_env_record *rec, const char *step, int exit_code, const char *summary);

// ---- SSH endpoint & agent entry (src/env/env_ssh.c) -------------------------------------------

// Generate a per-env non-root sshd_config listening on rec->private_ip:rec->ssh_port.
int hw_env_ssh_write_config(const hw_env_record *rec, char *cfg_path_out, size_t cfg_cap, char *err, size_t err_cap);

// Format the one-command SSH invocation (local direct or ProxyJump via devbox 172.16.5.217).
int hw_env_ssh_format_cmd(const hw_env_record *rec, int via_jump, const char *remote_cmd, char *out, size_t cap);

// Atomically sync ~/.ssh/config.d/20-holywisp-envs.conf (mode 0600, Host hw-env-<id> entries).
int hw_env_ssh_sync_client_config(char *out_path, size_t out_cap, char *err, size_t err_cap);

// ---- Capacity router (src/env/env_capacity.c) -------------------------------------------------

// Decide where to run a workload: interactive stays on local host; compile/test prefers
// host-bench (reusing hw_ci_bench_probe + hw_ci_bench_classify + hw_ci_bench_should_defer),
// falling back to devbox when bench is unavailable/congested.
void hw_env_capacity_route(hw_env_work_kind kind, int force_refresh, hw_env_capacity_decision *out);

// Pure testable routing decision given an explicit bench probe result and devbox saturation flag.
void hw_env_capacity_route_eval(hw_env_work_kind kind, const hw_ci_bench_probe_result *bench, int devbox_saturated,
                                hw_env_capacity_decision *out);

// ---- Multi-host pool & fenced leases (src/env/env_pool.c) -------------------------------------

// Initialize pool state and atomically bump persisted boot_gen in <state_dir>/pool.epoch.
int hw_env_pool_init(hw_env_pool *pool, const char *state_dir, const uint8_t *auth_key, size_t auth_key_len,
                     char *err, size_t err_cap);

// Register or update a worker node (unauthenticated nodes cannot receive leases or heartbeats).
int hw_env_pool_register_node(hw_env_pool *pool, const hw_env_node *node, char *err, size_t err_cap);

// Verify HMAC-SHA256 challenge response for 0xE7 0x00 AUTH and mark node authenticated.
int hw_env_pool_auth_node(hw_env_pool *pool, const char *node_id, const uint8_t *nonce, size_t nonce_len,
                          const uint8_t mac[32]);

// Process a 0x01 HEARTBEAT from an authenticated node at fake/real monotonic timestamp `now_ms`.
int hw_env_pool_heartbeat(hw_env_pool *pool, const hw_env_node *sample, int64_t now_ms);

// Sweep node health: >750ms -> SUSPECT, >2000ms -> DEAD (returns number of nodes marked DEAD).
size_t hw_env_pool_sweep(hw_env_pool *pool, int64_t now_ms);

// Score a node for workload placement (lower is better; negative if ineligible / shed).
double hw_env_pool_score_node(const hw_env_node *node, hw_env_work_kind kind);

// Select best eligible node from pool (respects normalized load1/nproc + psi_cpu_avg10 and shedding).
const hw_env_node *hw_env_pool_select(const hw_env_pool *pool, hw_env_work_kind kind, char *reason, size_t reason_cap);

// Issue a boot_gen-fenced lease epoch: (boot_gen << 32) | seq.
uint64_t hw_env_pool_acquire_lease(hw_env_pool *pool, const char *node_id);

// Validate an incoming EXIT/LEASE frame epoch against boot_gen and node active_epoch.
int hw_env_pool_validate_epoch(const hw_env_pool *pool, const char *node_id, uint64_t epoch);

// Compute a deterministic action-cache key from all 5 inputs and lookup/store results.
int hw_env_pool_cache_lookup(const hw_env_pool *pool, const hw_env_action_key *key, hw_env_action_entry *out);
void hw_env_pool_cache_put(hw_env_pool *pool, const hw_env_action_key *key, int exit_code, int64_t now_s,
                           uint64_t duration_ms);

// Probe local host plus remote SSH hosts from HOLYWISP_ENV_POOL_HOSTS (default "swerble,frvr").
int hw_env_pool_probe_hosts(hw_env_pool *pool, int64_t now_ms, char *err, size_t err_cap);

// ---- Streaming sandbox helper (src/env/env_sandbox.c) -----------------------------------------

// Execute `cmd` inside `rec`'s bwrap sandbox with split stdout/stderr pipes feeding `cb` when non-NULL.
int hw_env_sandbox_exec_stream(const hw_env_record *rec, const char *cmd, int timeout_ms, hw_env_stream_cb cb,
                               void *cb_ctx, hw_buf *out, hw_env_exec_result *res, char *err, size_t err_cap);

// ---- CLI dispatch (src/env/env_cli.c) ---------------------------------------------------------

// Main CLI dispatch hook for `holywisp env <subcmd> ...`. Returns >= 0 when handled, -1 otherwise.
int hw_env_cli_dispatch(int argc, char **argv);

#endif
